#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# SPDX-License-Identifier: Apache-2.0
"""
Yiwei_C 发布校验和与离线 Ed25519 签名生成工具。

功能：
  1) 收集发布目录内的全部成品安装包（.exe/.zip/.dmg/.tar.gz/.tgz）；
  2) 强制逐包调用 packaging/audit_artifact.py 终检，任意 1 包失败即拒绝产出 SHA256SUMS；
  3) 按 src/service/yw_updater.c 契约生成首行 `# version=<X.Y.Z>` 的 SHA256SUMS；
  4) 可选 --sign-key-file 进行纯标准库 RFC 8032 Ed25519 离线签名（支持 32B/64B raw、hex 及 PKCS#8 PEM/DER），
     私钥永不入仓、永不回显。

用法：
  python3 packaging/release_checksums.py --version 0.2.0 --dir release_0.2.0 [--out release_0.2.0/SHA256SUMS]
  python3 packaging/release_checksums.py --version 0.2.0 --dir release_0.2.0 --sign-key-file /offline/ed25519.key
"""
from __future__ import annotations

import argparse
import base64
import hashlib
import os
import re
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

import audit_artifact  # noqa: E402

SEMVER_RE = re.compile(r"^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$")
RELEASE_EXTS = (".exe", ".zip", ".dmg", ".tar.gz", ".tgz")

# ---- Pure-Python RFC 8032 Ed25519 (zero external dependencies) ----

_ED_P = (1 << 255) - 19
_ED_L = (1 << 252) + 27742317777372353535851937790883648493
_ED_D = (-121665 * pow(121666, _ED_P - 2, _ED_P)) % _ED_P
_ED_I = pow(2, (_ED_P - 1) // 4, _ED_P)


def _ed_recover_x(y: int, sign: int) -> int:
    x2 = (y * y - 1) * pow(_ED_D * y * y + 1, _ED_P - 2, _ED_P) % _ED_P
    x = pow(x2, (_ED_P + 3) // 8, _ED_P)
    if (x * x - x2) % _ED_P != 0:
        x = (x * _ED_I) % _ED_P
    if (x & 1) != sign:
        x = _ED_P - x
    return x


_ED_BY = (4 * pow(5, _ED_P - 2, _ED_P)) % _ED_P
_ED_BX = _ed_recover_x(_ED_BY, 0)
_ED_B = (_ED_BX, _ED_BY, 1, (_ED_BX * _ED_BY) % _ED_P)


def _ed_point_add(p1: tuple[int, int, int, int], p2: tuple[int, int, int, int]) -> tuple[int, int, int, int]:
    x1, y1, z1, t1 = p1
    x2, y2, z2, t2 = p2
    a = ((y1 - x1) * (y2 - x2)) % _ED_P
    b = ((y1 + x1) * (y2 + x2)) % _ED_P
    c = (2 * t1 * t2 * _ED_D) % _ED_P
    d = (2 * z1 * z2) % _ED_P
    e = (b - a) % _ED_P
    f = (d - c) % _ED_P
    g = (d + c) % _ED_P
    h = (b + a) % _ED_P
    return ((e * f) % _ED_P, (g * h) % _ED_P, (f * g) % _ED_P, (e * h) % _ED_P)


def _ed_point_mul(s: int, p: tuple[int, int, int, int]) -> tuple[int, int, int, int]:
    q = (0, 1, 1, 0)
    cur = p
    while s > 0:
        if s & 1:
            q = _ed_point_add(q, cur)
        cur = _ed_point_add(cur, cur)
        s >>= 1
    return q


def _ed_encode_point(p: tuple[int, int, int, int]) -> bytes:
    x, y, z, _ = p
    zi = pow(z, _ED_P - 2, _ED_P)
    x = (x * zi) % _ED_P
    y = (y * zi) % _ED_P
    return (y | ((x & 1) << 255)).to_bytes(32, "little")


def ed25519_public_key_from_seed(seed32: bytes) -> bytes:
    if len(seed32) != 32:
        raise ValueError("Ed25519 seed must be 32 bytes")
    h = hashlib.sha512(seed32).digest()
    a = int.from_bytes(h[:32], "little")
    a &= (1 << 254) - 8
    a |= 1 << 254
    return _ed_encode_point(_ed_point_mul(a, _ED_B))


def ed25519_sign(seed32: bytes, message: bytes) -> bytes:
    """RFC 8032 pure Ed25519 signature (returns 64 raw bytes)."""
    if len(seed32) != 32:
        raise ValueError("Ed25519 seed must be 32 bytes")
    h = hashlib.sha512(seed32).digest()
    a = int.from_bytes(h[:32], "little")
    a &= (1 << 254) - 8
    a |= 1 << 254
    prefix = h[32:]
    pub = _ed_encode_point(_ed_point_mul(a, _ED_B))

    r = int.from_bytes(hashlib.sha512(prefix + message).digest(), "little") % _ED_L
    r_enc = _ed_encode_point(_ed_point_mul(r, _ED_B))
    k = int.from_bytes(hashlib.sha512(r_enc + pub + message).digest(), "little") % _ED_L
    s = (r + k * a) % _ED_L
    return r_enc + s.to_bytes(32, "little")


def load_ed25519_seed(key_path: str) -> bytes:
    """Load 32-byte Ed25519 seed from raw 32B/64B, hex 64/128-char, or RFC 8410 PKCS#8 PEM/DER."""
    with open(key_path, "rb") as fp:
        raw = fp.read()

    if len(raw) == 32:
        return raw
    if len(raw) == 64:
        # Either 64-byte raw secret key (seed32 || pub32) or 64-char ASCII hex
        stripped = raw.strip()
        if len(stripped) == 64 and re.fullmatch(rb"[0-9a-fA-F]{64}", stripped):
            return bytes.fromhex(stripped.decode("ascii"))
        return raw[:32]

    stripped = raw.strip()
    if re.fullmatch(rb"[0-9a-fA-F]{64}", stripped):
        return bytes.fromhex(stripped.decode("ascii"))
    if re.fullmatch(rb"[0-9a-fA-F]{128}", stripped):
        return bytes.fromhex(stripped[:64].decode("ascii"))

    der = raw
    if b"-----BEGIN" in raw:
        lines = [ln.strip() for ln in raw.splitlines() if ln.strip() and not ln.strip().startswith(b"-----")]
        try:
            der = base64.b64decode(b"".join(lines))
        except Exception as exc:
            raise ValueError("failed to decode PEM private key") from exc

    # RFC 8410 PKCS#8 Ed25519 OID 1.3.101.112 (06 03 2b 65 70) + OCTET STRING(OCTET STRING(32B))
    marker = b"\x06\x03\x2b\x65\x70\x04\x22\x04\x20"
    idx = der.find(marker)
    if idx != -1 and idx + len(marker) + 32 <= len(der):
        return der[idx + len(marker):idx + len(marker) + 32]

    raise ValueError("unsupported Ed25519 private key format (expected 32B/64B raw, hex, or PKCS#8 PEM/DER)")


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as fp:
        while True:
            chunk = fp.read(65536)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest().lower()


def discover_artifacts(release_dir: str, explicit_files: list[str] | None = None) -> list[str]:
    if explicit_files:
        paths: list[str] = []
        for f in explicit_files:
            p = f if os.path.isabs(f) else os.path.join(release_dir, f)
            if not os.path.isfile(p):
                raise FileNotFoundError(f"artifact not found: {p}")
            paths.append(os.path.abspath(p))
        return sorted(paths, key=lambda x: os.path.basename(x))

    found: list[str] = []
    for name in sorted(os.listdir(release_dir)):
        if name.startswith(".") or name in ("SHA256SUMS", "SHA256SUMS.sig"):
            continue
        full = os.path.join(release_dir, name)
        if not os.path.isfile(full):
            continue
        if name.lower().endswith(RELEASE_EXTS):
            found.append(os.path.abspath(full))
    return found


def generate_checksums(
    version: str,
    release_dir: str,
    out_path: str,
    explicit_files: list[str] | None = None,
    sign_key_file: str | None = None,
    sig_out: str | None = None,
    sig_format: str = "raw",
    require_authenticode: bool = False,
    allow_adhoc: bool = False,
) -> int:
    if not SEMVER_RE.fullmatch(version):
        print(f"FAIL  release_checksums: invalid semver version: {version!r}", file=sys.stderr)
        return 2

    if not os.path.isdir(release_dir):
        print(f"FAIL  release_checksums: release directory not found: {release_dir}", file=sys.stderr)
        return 2

    try:
        artifacts = discover_artifacts(release_dir, explicit_files)
    except FileNotFoundError as exc:
        print(f"FAIL  release_checksums: {exc}", file=sys.stderr)
        return 2

    if not artifacts:
        print(f"FAIL  release_checksums: no release artifacts found in {release_dir}", file=sys.stderr)
        return 1

    # Mandatory L4 audit on every artifact before emitting SHA256SUMS
    audit_failed = False
    for art in artifacts:
        report = audit_artifact.audit_path(
            art,
            require_authenticode=require_authenticode,
            allow_adhoc=allow_adhoc,
        )
        if report["status"] != "PASS":
            audit_failed = True
            print(
                f"FAIL  audit_artifact blocked {report['artifact']} ({len(report['failures'])} finding(s)):",
                file=sys.stderr,
            )
            for item in report["failures"][:30]:
                print("      " + item, file=sys.stderr)
        else:
            print(
                f"PASS  audit_artifact: {report['artifact']} ({report['kind']}, {report['scanned']} item(s))"
            )

    if audit_failed:
        print("FAIL  release_checksums: refused to generate SHA256SUMS due to failed artifact audit", file=sys.stderr)
        return 1

    lines = [f"# version={version}"]
    for art in artifacts:
        digest = sha256_file(art)
        lines.append(f"{digest}  {os.path.basename(art)}")
    payload = ("\n".join(lines) + "\n").encode("utf-8")

    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    with open(out_path, "wb") as fp:
        fp.write(payload)
    print(f"PASS  release_checksums: wrote {out_path} ({len(artifacts)} artifact(s), version={version})")

    if sign_key_file:
        if not os.path.isfile(sign_key_file):
            print("FAIL  release_checksums: sign key file not found [REDACTED]", file=sys.stderr)
            return 2
        try:
            seed32 = load_ed25519_seed(sign_key_file)
            sig_raw = ed25519_sign(seed32, payload)
        except Exception as exc:
            print(f"FAIL  release_checksums: Ed25519 signing failed ({exc})", file=sys.stderr)
            return 1

        target_sig = sig_out or (out_path + ".sig")
        os.makedirs(os.path.dirname(os.path.abspath(target_sig)), exist_ok=True)
        with open(target_sig, "wb") as fp:
            if sig_format == "hex":
                fp.write((sig_raw.hex() + "\n").encode("ascii"))
            else:
                fp.write(sig_raw)
        print(f"PASS  release_checksums: wrote Ed25519 signature {target_sig} (format={sig_format})")

    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Yiwei_C release artifact auditor, SHA256SUMS generator, and optional offline Ed25519 signer"
    )
    parser.add_argument("--version", required=True, help="Release semver version (e.g. 0.2.0)")
    parser.add_argument("--dir", required=True, help="Directory containing release artifacts")
    parser.add_argument("--out", default=None, help="Output SHA256SUMS path (default: <dir>/SHA256SUMS)")
    parser.add_argument("--files", nargs="*", default=None, help="Optional explicit list of artifact filenames")
    parser.add_argument(
        "--sign-key-file",
        default=None,
        help="Optional offline Ed25519 private key file (raw 32B/64B, hex, or PKCS#8 PEM/DER)",
    )
    parser.add_argument("--sig-out", default=None, help="Optional signature output path (default: <out>.sig)")
    parser.add_argument(
        "--sig-format",
        choices=("raw", "hex"),
        default="raw",
        help="Signature output format: raw (64B binary, default) or hex (128 lowercase hex chars)",
    )
    parser.add_argument(
        "--require-authenticode",
        action="store_true",
        help="Forward --require-authenticode to audit_artifact.py",
    )
    parser.add_argument(
        "--allow-adhoc",
        action="store_true",
        help="Forward --allow-adhoc to audit_artifact.py (dev/local test only)",
    )
    args = parser.parse_args(argv)

    out_path = args.out or os.path.join(args.dir, "SHA256SUMS")
    return generate_checksums(
        version=args.version,
        release_dir=args.dir,
        out_path=out_path,
        explicit_files=args.files,
        sign_key_file=args.sign_key_file,
        sig_out=args.sig_out,
        sig_format=args.sig_format,
        require_authenticode=args.require_authenticode,
        allow_adhoc=args.allow_adhoc,
    )


if __name__ == "__main__":
    sys.exit(main())
