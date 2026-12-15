#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# SPDX-License-Identifier: Apache-2.0
"""
Yiwei_C 跨平台发布成品离线终检器（L4 零泄密 / 零 GPL / 零未签 uiAccess 门禁）。

纯 Python 3 标准库实现，支持审查：
  - Windows: .exe（配合可选 --stage-dir）、.zip（含 PE RT_MANIFEST 纯 Python 解析）
  - macOS:   .dmg（只读挂载 + codesign --verify --deep --strict + otool -L/-l）、.app、.zip
  - Linux:   .tar.gz / .tgz（tar header 匿名性 uid=0/gid=0/uname=""/gname="" + ELF RPATH/路径审计）
  - 任意 staging 目录

用法：
  python3 packaging/audit_artifact.py <artifact> [--stage-dir <dir>] [--require-authenticode] [--allow-adhoc] [--json]
"""
from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import zipfile
from typing import Any

FORBIDDEN_EXTS = frozenset((
    ".cer", ".pfx", ".p12", ".pem", ".key", ".sk",
    ".jks", ".keystore", ".mobileprovision",
    ".env",
    ".pt", ".pth", ".pkl", ".pickle", ".ckpt",
    ".onnx", ".gguf", ".pdb",
))

FORBIDDEN_EXACT_NAMES = frozenset((
    "local.env",
    ".env",
    "yiwei_ext.dict.yaml",
    "pinyin_simp.dict.yaml",
    "sherpa-onnx-cxx-api.dll",
))

FORBIDDEN_NAME_RIME_ICE_RE = re.compile(r"rime[-_]?ice", re.I)
FORBIDDEN_OLD_RESIDUAL_RE = re.compile(r"\.old\.", re.I)

TEXT_EXTS = frozenset((
    ".txt", ".md", ".yaml", ".yml", ".json", ".xml", ".plist", ".manifest",
    ".sh", ".ps1", ".bat", ".cmd", ".nsi", ".nsh", ".desktop", ".service",
    ".ini", ".cfg", ".toml", ".js", ".css", ".html", ".py",
))

MAX_TEXT_AUDIT_BYTES = 4 * 1024 * 1024

# GPL & secret patterns (constructed without literal PEM markers)
GPL_STRICT_RE = re.compile(
    r"GNU\s+GENERAL\s+PUBLIC\s+LICENSE"
    r"|GNU\s+LESSER\s+GENERAL\s+PUBLIC\s+LICENSE"
    r"|GNU\s+AFFERO\s+GENERAL\s+PUBLIC\s+LICENSE"
    r"|SPDX-License-Identifier\s*:\s*(?:A|L)?GPL",
    re.I,
)
RIME_ICE_TOKEN_RE = re.compile(r"\brime[-_]ice\b", re.I)
GPL_TOKEN_RE = re.compile(
    r"\bGPL[-_ ]?v?[23](?:\.0)?\b"
    r"|\bLGPL(?:[-_ ]?v?[23](?:\.[01])?)?\b"
    r"|\bAGPL(?:[-_ ]?v?[23](?:\.0)?)?\b",
    re.I,
)
GPLV3_ONLY_RE = re.compile(r"\bGPL[-_ ]?v?3(?:\.0)?\b", re.I)
COMPLIANCE_DOC_NAMES = frozenset(("NOTICE", "PRIVACY.md", "SECURITY.md", "README.md"))
COMPLIANCE_ZERO_GPL_RE = re.compile(
    r"(?:\b(?:zero|no|non[- ]?|without|anti[- ]?)\s+(?:(?:A|L)?GPL|copyleft)|零\s*(?:A|L)?GPL)",
    re.I,
)
README_EXTERNAL_ISOLATION_RE = re.compile(
    r"(?:"
    r"\b(?:external|third[- ]party|user[- ]installed|user[- ]managed|separately|independently"
    r"|not\s+bundled|never\s+bundled|outside\s+(?:this\s+repo|yiwei))\b"
    r"|外部|第三方|自行|按需|独立发行|独立|不打包|绝不打包|物理隔离"
    r")",
    re.I,
)

PEM_PRIVATE_KEY_RE = re.compile(r"-{5}BEGIN\s+(?:[A-Z0-9 ]*\s+)?PRIVATE\s+KEY-{5}")
PEM_CERT_RE = re.compile(r"-{5}BEGIN\s+CERTIFICATE-{5}")
APPLE_SIGN_ID_RE = re.compile(
    r"Developer\s+ID\s+(?:Application|Installer)\s*:\s*[^\"'\r\n<>]+\([A-Z0-9]{10}\)"
)
SECRET_ENV_ASSIGN_RE = re.compile(
    r"(?:^|[\s;\"'`])(?:export\s+|set\s+)?(YIWEI_NOTARY_PROFILE|YIWEI_SIGN_ID|YW_SIGN_PFX_PASSWORD)\s*=\s*([^\r\n]+)"
)
SECRET_PLACEHOLDER_RE = re.compile(
    r"^(?:\$|%|\{|<|os\.environ|os\.getenv|None\b|YOUR_|EXAMPLE|REPLACE|REDACTED|NONE\b|EMPTY\b)",
    re.I,
)

UIACCESS_TRUE_RE = re.compile(r'uiAccess\s*=\s*["\']true["\']', re.I)
PERSONAL_PATH_BYTES_RE = re.compile(
    rb"/Users/(?!user\b|demo\b|tester\b|nobody\b|example\b|mac\b|Shared\b)[A-Za-z0-9._-]+/"
    rb"|/Volumes/[A-Za-z0-9._-]+/"
    rb"|/home/(?!user\b|demo\b|tester\b|nobody\b|example\b)[A-Za-z0-9._-]+/"
)

MACHO_MAGICS = frozenset((
    b"\xfe\xed\xfa\xce", b"\xce\xfa\xed\xfe",
    b"\xfe\xed\xfa\xcf", b"\xcf\xfa\xed\xfe",
    b"\xca\xfe\xba\xbe", b"\xbe\xba\xfe\xca",
))

ALLOWED_LINUX_RPATHS = frozenset(("$ORIGIN/../lib/yiwei", "$ORIGIN"))


def _check_member_name(rel_path: str) -> list[str]:
    issues: list[str] = []
    norm = rel_path.replace("\\", "/").strip("/")
    if not norm:
        return issues
    parts = [p for p in norm.split("/") if p]
    fname = parts[-1]
    fname_low = fname.lower()
    ext = os.path.splitext(fname_low)[1]

    if ext in FORBIDDEN_EXTS:
        issues.append(f"{norm}: forbidden file extension ({ext})")
    if fname_low in FORBIDDEN_EXACT_NAMES or fname_low.startswith(".env."):
        issues.append(f"{norm}: forbidden artifact/secret/dictionary filename")
    if FORBIDDEN_NAME_RIME_ICE_RE.search(norm):
        issues.append(f"{norm}: forbidden rime-ice path")
    if FORBIDDEN_OLD_RESIDUAL_RE.search(fname):
        issues.append(f"{norm}: forbidden .old. residual file")
    return issues


def _is_text_member(rel_path: str) -> bool:
    fname = os.path.basename(rel_path)
    ext = os.path.splitext(fname.lower())[1]
    if ext in TEXT_EXTS:
        return True
    if fname.upper().startswith(("LICENSE", "COPYING", "NOTICE")):
        return True
    return False


def _audit_text_bytes(rel_path: str, raw: bytes, require_authenticode: bool) -> list[str]:
    issues: list[str] = []
    if len(raw) > MAX_TEXT_AUDIT_BYTES:
        return issues
    text = raw.decode("utf-8", errors="ignore")
    fname = os.path.basename(rel_path)
    ext = os.path.splitext(fname.lower())[1]

    gpl_hit = False
    sec_hit = False
    for no, line in enumerate(text.splitlines(), 1):
        if not gpl_hit:
            if GPL_STRICT_RE.search(line):
                issues.append(f"{rel_path}:{no}: forbidden GPL license header/SPDX token")
                gpl_hit = True
            else:
                is_readme_ext = fname == "README.md" and bool(README_EXTERNAL_ISOLATION_RE.search(line))
                if RIME_ICE_TOKEN_RE.search(line) and not is_readme_ext:
                    issues.append(f"{rel_path}:{no}: forbidden rime-ice reference")
                    gpl_hit = True
                else:
                    gpl_matches = list(GPL_TOKEN_RE.finditer(line))
                    if gpl_matches:
                        ok_comp = fname in COMPLIANCE_DOC_NAMES and bool(COMPLIANCE_ZERO_GPL_RE.search(line))
                        ok_readme = is_readme_ext and all(
                            GPLV3_ONLY_RE.fullmatch(m.group(0)) for m in gpl_matches
                        )
                        if not (ok_comp or ok_readme):
                            issues.append(f"{rel_path}:{no}: forbidden GPL/LGPL/AGPL token")
                            gpl_hit = True

        if not sec_hit:
            if PEM_PRIVATE_KEY_RE.search(line):
                issues.append(f"{rel_path}:{no}: forbidden PEM private key [REDACTED]")
                sec_hit = True
            elif PEM_CERT_RE.search(line):
                issues.append(f"{rel_path}:{no}: forbidden PEM certificate [REDACTED]")
                sec_hit = True
            elif APPLE_SIGN_ID_RE.search(line):
                issues.append(f"{rel_path}:{no}: forbidden hardcoded Apple Developer ID [REDACTED]")
                sec_hit = True
            else:
                m_env = SECRET_ENV_ASSIGN_RE.search(line)
                if m_env:
                    rhs = m_env.group(2).strip()
                    if rhs and not rhs.startswith("#"):
                        if rhs[0] in ("'", '"'):
                            q = rhs[0]
                            end_q = rhs.find(q, 1)
                            val = rhs[1:end_q] if end_q != -1 else rhs[1:]
                        else:
                            val = rhs.split("#", 1)[0].split(";", 1)[0].strip()
                        if val and not SECRET_PLACEHOLDER_RE.match(val):
                            issues.append(
                                f"{rel_path}:{no}: forbidden non-empty {m_env.group(1)} [REDACTED]"
                            )
                            sec_hit = True

        if gpl_hit and sec_hit:
            break

    if ext == ".manifest" and UIACCESS_TRUE_RE.search(text) and not require_authenticode:
        issues.append(
            f"{rel_path}: PACK_E_UIACCESS_UNSIGNED (manifest declares uiAccess=true without --require-authenticode)"
        )
    return issues


# ---- Pure-Python PE RT_MANIFEST & Security Directory parser ----

def _decode_manifest_bytes(blob: bytes) -> str:
    if blob.startswith(b"\xff\xfe"):
        return blob.decode("utf-16-le", errors="ignore")
    if blob.startswith(b"\xfe\xff"):
        return blob.decode("utf-16-be", errors="ignore")
    if blob.startswith(b"\xef\xbb\xbf"):
        return blob[3:].decode("utf-8", errors="ignore")
    if b"\x00<\x00" in blob[:32] or b"<\x00?" in blob[:32]:
        return blob.decode("utf-16-le", errors="ignore")
    return blob.decode("utf-8", errors="ignore")


def parse_pe_info(data: bytes) -> dict[str, Any] | None:
    """Parse PE32/PE32+ RT_MANIFEST (#24) XMLs and Security Directory (Authenticode) blob."""
    if len(data) < 0x40 or data[:2] != b"MZ":
        return None
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    if e_lfanew + 24 > len(data) or data[e_lfanew:e_lfanew + 4] != b"PE\x00\x00":
        return None

    machine, num_sections, _, _, _, opt_size, _ = struct.unpack_from("<HHIIIHH", data, e_lfanew + 4)
    opt_off = e_lfanew + 24
    if opt_off + opt_size > len(data) or opt_size < 2:
        return None

    magic = struct.unpack_from("<H", data, opt_off)[0]
    if magic == 0x10B:  # PE32
        dd_off = opt_off + 96
        num_dd_off = opt_off + 92
    elif magic == 0x20B:  # PE32+
        dd_off = opt_off + 112
        num_dd_off = opt_off + 108
    else:
        return None

    num_dd = struct.unpack_from("<I", data, num_dd_off)[0] if num_dd_off + 4 <= opt_off + opt_size else 0

    res_rva = res_size = 0
    if num_dd > 2 and dd_off + 3 * 8 <= opt_off + opt_size:
        res_rva, res_size = struct.unpack_from("<II", data, dd_off + 2 * 8)

    sec_file_off = sec_size = 0
    if num_dd > 4 and dd_off + 5 * 8 <= opt_off + opt_size:
        sec_file_off, sec_size = struct.unpack_from("<II", data, dd_off + 4 * 8)

    sec_table_off = opt_off + opt_size
    sections: list[tuple[int, int, int, int]] = []
    for i in range(num_sections):
        soff = sec_table_off + i * 40
        if soff + 40 > len(data):
            break
        vsize, vaddr, rsize, rptr = struct.unpack_from("<IIII", data, soff + 8)
        sections.append((vaddr, max(vsize, rsize), rptr, rsize))

    def rva_to_off(rva: int) -> int | None:
        for vaddr, span, rptr, rsize in sections:
            if vaddr <= rva < vaddr + span:
                delta = rva - vaddr
                if delta < rsize:
                    return rptr + delta
        return None

    manifests: list[str] = []
    if res_rva and res_size:
        res_base = rva_to_off(res_rva)
        if res_base is not None:
            def _walk_dir(dir_rel: int, depth: int, is_manifest_branch: bool) -> None:
                off = res_base + dir_rel
                if off + 16 > len(data):
                    return
                _, _, _, _, n_named, n_id = struct.unpack_from("<IIHHHH", data, off)
                total = n_named + n_id
                ent_base = off + 16
                for idx in range(total):
                    eoff = ent_base + idx * 8
                    if eoff + 8 > len(data):
                        break
                    name_or_id, data_or_sub = struct.unpack_from("<II", data, eoff)
                    is_subdir = bool(data_or_sub & 0x80000000)
                    child_rel = data_or_sub & 0x7FFFFFFF
                    branch = is_manifest_branch
                    if depth == 0:
                        is_named = bool(name_or_id & 0x80000000)
                        branch = (not is_named) and (name_or_id == 24)  # RT_MANIFEST
                    if not branch:
                        continue
                    if is_subdir and depth < 3:
                        _walk_dir(child_rel, depth + 1, True)
                    elif not is_subdir:
                        leaf_off = res_base + child_rel
                        if leaf_off + 16 <= len(data):
                            data_rva, data_sz, _, _ = struct.unpack_from("<IIII", data, leaf_off)
                            raw_off = rva_to_off(data_rva)
                            if raw_off is not None and raw_off + data_sz <= len(data):
                                manifests.append(_decode_manifest_bytes(data[raw_off:raw_off + data_sz]))

            _walk_dir(0, 0, False)

    sec_blob = b""
    if sec_file_off and sec_size and sec_file_off + sec_size <= len(data):
        sec_blob = data[sec_file_off:sec_file_off + sec_size]

    return {
        "machine": machine,
        "manifests": manifests,
        "has_authenticode": bool(sec_blob),
        "security_blob": sec_blob,
    }


def _verify_win_signtool(exe_path: str) -> tuple[bool, str]:
    signtool = shutil.which("signtool") or shutil.which("signtool.exe")
    if not signtool:
        return False, "signtool not found"
    res = subprocess.run(
        [signtool, "verify", "/pa", "/v", exe_path],
        capture_output=True,
        text=True,
        check=False,
    )
    combined = (res.stdout or "") + "\n" + (res.stderr or "")
    if "Yiwei Local Dev Code Signing" in combined:
        return False, "signed with self-signed Yiwei Local Dev Code Signing cert"
    if res.returncode != 0:
        return False, f"signtool verify /pa exited {res.returncode}"
    return True, "signtool verify /pa passed"


def _audit_pe_bytes(
    label: str,
    data: bytes,
    require_authenticode: bool,
    disk_path: str | None = None,
) -> list[str]:
    issues: list[str] = []
    info = parse_pe_info(data)
    if info is None:
        return issues

    uiaccess_true = any(UIACCESS_TRUE_RE.search(m) for m in info["manifests"])
    if not uiaccess_true:
        return issues

    sec_blob: bytes = info["security_blob"]
    if not info["has_authenticode"]:
        issues.append(
            f"{label}: PACK_E_UIACCESS_UNSIGNED (PE RT_MANIFEST declares uiAccess=true but binary has no Authenticode signature)"
        )
        return issues

    if (
        b"Yiwei Local Dev Code Signing" in sec_blob
        or "Yiwei Local Dev Code Signing".encode("utf-16-le") in sec_blob
    ):
        issues.append(
            f"{label}: PACK_E_UIACCESS_DEV_CERT (PE signed by forbidden self-signed dev certificate)"
        )
        return issues

    if sys.platform == "win32" and disk_path:
        ok, detail = _verify_win_signtool(disk_path)
        if not ok:
            issues.append(f"{label}: PACK_E_UIACCESS_UNSIGNED ({detail})")
    elif not require_authenticode:
        issues.append(
            f"{label}: PACK_E_UIACCESS_UNSIGNED (uiAccess=true requires --require-authenticode with verified trusted signature)"
        )
    return issues


# ---- Pure-Python ELF64 DT_RPATH / DT_RUNPATH parser + optional readelf ----

def parse_elf_rpaths(data: bytes) -> list[str] | None:
    """Return list of RPATH/RUNPATH strings from an ELF binary, or None if not ELF."""
    if len(data) < 64 or data[:4] != b"\x7fELF":
        return None
    ei_class = data[4]  # 1=32bit, 2=64bit
    ei_data = data[5]   # 1=LE, 2=BE
    if ei_class != 2 or ei_data not in (1, 2):
        return []
    endian = "<" if ei_data == 1 else ">"

    e_shoff = struct.unpack_from(endian + "Q", data, 40)[0]
    e_shentsize, e_shnum = struct.unpack_from(endian + "HH", data, 58)
    if not e_shoff or not e_shnum or e_shentsize < 64:
        return []

    sections: list[tuple[int, int, int, int, int]] = []
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        if off + 64 > len(data):
            break
        sh_type = struct.unpack_from(endian + "I", data, off + 4)[0]
        sh_offset, sh_size = struct.unpack_from(endian + "QQ", data, off + 24)
        sh_link = struct.unpack_from(endian + "I", data, off + 40)[0]
        sh_entsize = struct.unpack_from(endian + "Q", data, off + 56)[0]
        sections.append((sh_type, sh_offset, sh_size, sh_link, sh_entsize))

    rpaths: list[str] = []
    for sh_type, sh_offset, sh_size, sh_link, sh_entsize in sections:
        if sh_type != 6:  # SHT_DYNAMIC
            continue
        if sh_link >= len(sections):
            continue
        _, str_off, str_size, _, _ = sections[sh_link]
        if str_off + str_size > len(data):
            continue
        dynstr = data[str_off:str_off + str_size]
        entsize = sh_entsize if sh_entsize >= 16 else 16
        pos = sh_offset
        end = min(sh_offset + sh_size, len(data))
        while pos + 16 <= end:
            d_tag, d_val = struct.unpack_from(endian + "qQ", data, pos)
            pos += entsize
            if d_tag == 0:
                break
            if d_tag in (15, 29):  # DT_RPATH=15, DT_RUNPATH=29
                if d_val < len(dynstr):
                    nul = dynstr.find(b"\x00", d_val)
                    raw_s = dynstr[d_val:nul if nul != -1 else len(dynstr)]
                    val = raw_s.decode("utf-8", errors="ignore")
                    if val:
                        rpaths.append(val)
    return rpaths


def _get_elf_rpaths(data: bytes, tmp_hint_name: str = "bin") -> list[str]:
    readelf = shutil.which("readelf")
    if readelf:
        fd, tmp_path = tempfile.mkstemp(prefix="yw_elf_", suffix="_" + os.path.basename(tmp_hint_name))
        try:
            with os.fdopen(fd, "wb") as fp:
                fp.write(data)
            res = subprocess.run([readelf, "-d", tmp_path], capture_output=True, text=True, check=False)
            if res.returncode == 0:
                found: list[str] = []
                for line in res.stdout.splitlines():
                    if "(RPATH)" in line or "(RUNPATH)" in line:
                        m = re.search(r"\[([^\]]*)\]", line)
                        if m and m.group(1):
                            found.append(m.group(1))
                return found
        finally:
            try:
                os.unlink(tmp_path)
            except OSError:
                pass
    parsed = parse_elf_rpaths(data)
    return parsed if parsed is not None else []


def _audit_elf_bytes(rel_path: str, data: bytes) -> list[str]:
    issues: list[str] = []
    if len(data) < 4 or data[:4] != b"\x7fELF":
        return issues
    for rp_entry in _get_elf_rpaths(data, rel_path):
        for seg in rp_entry.split(":"):
            seg = seg.strip()
            if not seg:
                continue
            if seg not in ALLOWED_LINUX_RPATHS:
                issues.append(f"{rel_path}: forbidden ELF RPATH/RUNPATH entry [REDACTED]")
                break
    if PERSONAL_PATH_BYTES_RE.search(data):
        issues.append(f"{rel_path}: ELF binary contains personal build-machine path [REDACTED]")
    return issues


# ---- macOS .app / Mach-O audit ----

def _is_macho_file(path: str) -> bool:
    try:
        with open(path, "rb") as fp:
            head = fp.read(4)
        return head in MACHO_MAGICS
    except OSError:
        return False


def _audit_macos_app(app_path: str, rel_label: str, allow_adhoc: bool) -> list[str]:
    issues: list[str] = []
    if sys.platform != "darwin":
        return issues

    cs = subprocess.run(
        ["codesign", "--verify", "--deep", "--strict", app_path],
        capture_output=True,
        text=True,
        check=False,
    )
    if cs.returncode != 0:
        issues.append(f"{rel_label}: codesign --verify --deep --strict failed (rc={cs.returncode})")

    if not allow_adhoc:
        dv = subprocess.run(
            ["codesign", "-dv", app_path],
            capture_output=True,
            text=True,
            check=False,
        )
        dv_out = (dv.stdout or "") + "\n" + (dv.stderr or "")
        if "Signature=adhoc" in dv_out:
            issues.append(f"{rel_label}: ad-hoc signature not allowed in release mode (pass --allow-adhoc for dev)")

    for dirpath, _dirnames, filenames in os.walk(app_path, followlinks=False):
        for fname in sorted(filenames):
            full = os.path.join(dirpath, fname)
            if os.path.islink(full) or not os.path.isfile(full):
                continue
            if not _is_macho_file(full):
                continue
            rel = os.path.relpath(full, app_path).replace("\\", "/")
            ot_l = subprocess.run(["otool", "-L", full], capture_output=True, text=True, check=False)
            if ot_l.returncode == 0:
                lines = ot_l.stdout.splitlines()[1:]  # skip header line
                for line in lines:
                    dep = line.strip().split(" (", 1)[0].strip()
                    if not dep:
                        continue
                    if dep.startswith(("/Users/", "/Volumes/", "/home/", "/opt/homebrew/", "/usr/local/")):
                        issues.append(f"{rel_label}/{rel}: forbidden Mach-O dylib dependency [REDACTED]")
                        break
            ot_hdr = subprocess.run(["otool", "-l", full], capture_output=True, text=True, check=False)
            if ot_hdr.returncode == 0 and "cmd LC_RPATH" in ot_hdr.stdout:
                issues.append(f"{rel_label}/{rel}: forbidden non-empty LC_RPATH in Mach-O")
    return issues


# ---- Container auditors ----

def _audit_directory(
    root_dir: str,
    prefix_label: str,
    require_authenticode: bool,
    allow_adhoc: bool,
) -> tuple[int, list[str]]:
    issues: list[str] = []
    scanned = 0
    app_bundles: list[tuple[str, str]] = []

    for dirpath, dirnames, filenames in os.walk(root_dir, followlinks=False):
        rel_dir = os.path.relpath(dirpath, root_dir).replace("\\", "/")
        if rel_dir == ".":
            rel_dir = ""

        # Skip Apple DMG volume metadata dirs
        kept_dirs: list[str] = []
        for d in sorted(dirnames):
            if d in (".Trashes", ".fseventsd", ".Spotlight-V100", "__MACOSX"):
                continue
            full_d = os.path.join(dirpath, d)
            rel_d = f"{rel_dir}/{d}" if rel_dir else d
            if FORBIDDEN_NAME_RIME_ICE_RE.search(d):
                issues.append(f"{prefix_label}/{rel_d}: forbidden rime-ice directory")
            if d.endswith(".app") and not os.path.islink(full_d):
                app_bundles.append((full_d, f"{prefix_label}/{rel_d}"))
            if not os.path.islink(full_d):
                kept_dirs.append(d)
        dirnames[:] = kept_dirs

        for fname in sorted(filenames):
            if fname in (".DS_Store", "Thumbs.db"):
                continue
            full = os.path.join(dirpath, fname)
            rel = f"{rel_dir}/{fname}" if rel_dir else fname
            label = f"{prefix_label}/{rel}" if prefix_label else rel
            scanned += 1
            issues.extend(_check_member_name(rel))
            if os.path.islink(full) or not os.path.isfile(full):
                continue
            low = fname.lower()
            if low.endswith(".exe"):
                try:
                    with open(full, "rb") as fp:
                        pe_bytes = fp.read()
                    issues.extend(_audit_pe_bytes(label, pe_bytes, require_authenticode, disk_path=full))
                except OSError as exc:
                    issues.append(f"{label}: failed to read PE ({exc})")
            elif _is_text_member(rel):
                try:
                    with open(full, "rb") as fp:
                        raw = fp.read(MAX_TEXT_AUDIT_BYTES + 1)
                    issues.extend(_audit_text_bytes(label, raw, require_authenticode))
                except OSError:
                    pass
            else:
                try:
                    with open(full, "rb") as fp:
                        head = fp.read(4)
                    if head == b"\x7fELF":
                        with open(full, "rb") as fp:
                            elf_bytes = fp.read()
                        issues.extend(_audit_elf_bytes(label, elf_bytes))
                except OSError:
                    pass

    for app_path, app_label in app_bundles:
        issues.extend(_audit_macos_app(app_path, app_label, allow_adhoc=allow_adhoc))

    return scanned, issues


def _audit_zip(path: str, require_authenticode: bool, allow_adhoc: bool) -> tuple[int, list[str]]:
    issues: list[str] = []
    scanned = 0
    has_mac_app = False

    try:
        zf = zipfile.ZipFile(path, "r")
    except (zipfile.BadZipFile, OSError) as exc:
        return 0, [f"{os.path.basename(path)}: invalid zip archive ({exc})"]

    with zf:
        for info in zf.infolist():
            name = info.filename
            if name.endswith("/"):
                if ".app/" in name or name.endswith(".app/"):
                    has_mac_app = True
                if FORBIDDEN_NAME_RIME_ICE_RE.search(name):
                    issues.append(f"{name}: forbidden rime-ice directory")
                continue
            if os.path.basename(name) in (".DS_Store", "Thumbs.db") or name.startswith("__MACOSX/"):
                continue
            if ".app/" in name:
                has_mac_app = True
            scanned += 1
            issues.extend(_check_member_name(name))
            low = name.lower()
            if low.endswith(".exe"):
                pe_bytes = zf.read(info)
                issues.extend(_audit_pe_bytes(name, pe_bytes, require_authenticode))
            elif _is_text_member(name) and info.file_size <= MAX_TEXT_AUDIT_BYTES:
                issues.extend(_audit_text_bytes(name, zf.read(info), require_authenticode))

    if has_mac_app and sys.platform == "darwin":
        tmp_dir = tempfile.mkdtemp(prefix="yw_audit_zip_")
        try:
            res = subprocess.run(["ditto", "-x", "-k", path, tmp_dir], capture_output=True, text=True, check=False)
            if res.returncode != 0:
                issues.append(f"{os.path.basename(path)}: ditto -x -k failed (rc={res.returncode})")
            else:
                for entry in sorted(os.listdir(tmp_dir)):
                    full = os.path.join(tmp_dir, entry)
                    if entry.endswith(".app") and os.path.isdir(full):
                        issues.extend(_audit_macos_app(full, entry, allow_adhoc=allow_adhoc))
        finally:
            shutil.rmtree(tmp_dir, ignore_errors=True)

    return scanned, issues


def _audit_tar(path: str, require_authenticode: bool) -> tuple[int, list[str]]:
    issues: list[str] = []
    scanned = 0
    header_leaks = 0

    try:
        tf = tarfile.open(path, "r:*")
    except (tarfile.TarError, OSError) as exc:
        return 0, [f"{os.path.basename(path)}: invalid tar archive ({exc})"]

    with tf:
        for member in tf.getmembers():
            name = member.name.lstrip("./")
            if not name:
                continue
            if member.uid != 0 or member.gid != 0 or member.uname != "" or member.gname != "":
                header_leaks += 1
                if header_leaks <= 10:
                    issues.append(
                        f"{name}: tar header not anonymized "
                        f"(expected uid=0,gid=0,uname='',gname='' [REDACTED])"
                    )
            if member.isdir():
                if FORBIDDEN_NAME_RIME_ICE_RE.search(name):
                    issues.append(f"{name}: forbidden rime-ice directory")
                continue
            scanned += 1
            issues.extend(_check_member_name(name))
            if not member.isfile():
                continue
            fp = tf.extractfile(member)
            if fp is None:
                continue
            if _is_text_member(name) and member.size <= MAX_TEXT_AUDIT_BYTES:
                issues.extend(_audit_text_bytes(name, fp.read(), require_authenticode))
            else:
                head = fp.read(4)
                if head == b"\x7fELF":
                    rest = fp.read()
                    issues.extend(_audit_elf_bytes(name, head + rest))
    if header_leaks > 10:
        issues.append(f"... and {header_leaks - 10} more tar header anonymity violations [REDACTED]")
    return scanned, issues


def _audit_dmg(path: str, require_authenticode: bool, allow_adhoc: bool) -> tuple[int, list[str]]:
    if sys.platform != "darwin":
        return 0, [f"{os.path.basename(path)}: .dmg mount audit requires macOS host (hdiutil)"]

    mnt_dir = tempfile.mkdtemp(prefix="yw_audit_dmg_")
    attached = False
    try:
        res = subprocess.run(
            ["hdiutil", "attach", "-nobrowse", "-readonly", "-noverify", "-mountpoint", mnt_dir, path],
            capture_output=True,
            text=True,
            check=False,
        )
        if res.returncode != 0:
            return 0, [f"{os.path.basename(path)}: hdiutil attach failed (rc={res.returncode})"]
        attached = True
        return _audit_directory(
            mnt_dir,
            os.path.basename(path),
            require_authenticode=require_authenticode,
            allow_adhoc=allow_adhoc,
        )
    finally:
        if attached:
            subprocess.run(["hdiutil", "detach", "-force", mnt_dir], capture_output=True, check=False)
        shutil.rmtree(mnt_dir, ignore_errors=True)


def _audit_exe(
    path: str,
    stage_dir: str | None,
    require_authenticode: bool,
    allow_adhoc: bool,
) -> tuple[int, list[str]]:
    issues: list[str] = []
    scanned = 1
    base = os.path.basename(path)
    issues.extend(_check_member_name(base))

    try:
        with open(path, "rb") as fp:
            pe_bytes = fp.read()
        issues.extend(_audit_pe_bytes(base, pe_bytes, require_authenticode, disk_path=path))
    except OSError as exc:
        issues.append(f"{base}: read error ({exc})")

    if stage_dir:
        if not os.path.isdir(stage_dir):
            issues.append(f"--stage-dir not found: {stage_dir}")
        else:
            st_cnt, st_issues = _audit_directory(
                stage_dir,
                "stage",
                require_authenticode=require_authenticode,
                allow_adhoc=allow_adhoc,
            )
            scanned += st_cnt
            issues.extend(st_issues)
    else:
        seven_z = shutil.which("7z") or shutil.which("7zz")
        if seven_z:
            res = subprocess.run([seven_z, "l", "-slt", path], capture_output=True, text=True, check=False)
            if res.returncode == 0:
                for line in res.stdout.splitlines():
                    if line.startswith("Path = "):
                        member = line[len("Path = "):].strip()
                        if member and member != path:
                            scanned += 1
                            issues.extend(_check_member_name(member))
    return scanned, issues


def audit_path(
    artifact: str,
    stage_dir: str | None = None,
    require_authenticode: bool = False,
    allow_adhoc: bool = False,
) -> dict[str, Any]:
    abs_path = os.path.abspath(artifact)
    low = abs_path.lower()
    if not os.path.exists(abs_path):
        return {
            "artifact": os.path.basename(abs_path),
            "kind": "missing",
            "status": "FAIL",
            "scanned": 0,
            "failures": [f"artifact not found: {os.path.basename(abs_path)}"],
        }

    if os.path.isdir(abs_path):
        kind = "app" if low.endswith(".app") else "dir"
        scanned, issues = _audit_directory(
            abs_path,
            os.path.basename(abs_path),
            require_authenticode=require_authenticode,
            allow_adhoc=allow_adhoc,
        )
        if kind == "app":
            issues.extend(_audit_macos_app(abs_path, os.path.basename(abs_path), allow_adhoc=allow_adhoc))
    elif low.endswith(".dmg"):
        kind = "dmg"
        scanned, issues = _audit_dmg(abs_path, require_authenticode=require_authenticode, allow_adhoc=allow_adhoc)
    elif low.endswith(".zip"):
        kind = "zip"
        scanned, issues = _audit_zip(abs_path, require_authenticode=require_authenticode, allow_adhoc=allow_adhoc)
    elif low.endswith((".tar.gz", ".tgz")):
        kind = "tar.gz"
        scanned, issues = _audit_tar(abs_path, require_authenticode=require_authenticode)
    elif low.endswith(".exe"):
        kind = "exe"
        scanned, issues = _audit_exe(
            abs_path,
            stage_dir=stage_dir,
            require_authenticode=require_authenticode,
            allow_adhoc=allow_adhoc,
        )
    else:
        kind = "file"
        scanned = 1
        issues = _check_member_name(os.path.basename(abs_path))
        if _is_text_member(abs_path):
            with open(abs_path, "rb") as fp:
                issues.extend(_audit_text_bytes(os.path.basename(abs_path), fp.read(MAX_TEXT_AUDIT_BYTES + 1), require_authenticode))

    # Deduplicate while preserving order
    deduped = list(dict.fromkeys(issues))
    return {
        "artifact": os.path.basename(abs_path),
        "kind": kind,
        "status": "PASS" if not deduped else "FAIL",
        "scanned": scanned,
        "failures": deduped,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Yiwei_C cross-platform release artifact zero-leak / zero-GPL / manifest auditor"
    )
    parser.add_argument("artifact", help="Path to .dmg, .zip, .tar.gz, .exe, .app, or stage directory")
    parser.add_argument("--stage-dir", default=None, help="Optional Windows stage directory paired with .exe")
    parser.add_argument(
        "--require-authenticode",
        action="store_true",
        help="Allow Windows uiAccess=true only when a valid non-dev Authenticode signature is present",
    )
    parser.add_argument(
        "--allow-adhoc",
        action="store_true",
        help="Allow macOS ad-hoc signatures (dev/local test only)",
    )
    parser.add_argument("--json", action="store_true", help="Output structured JSON report")
    args = parser.parse_args(argv)

    report = audit_path(
        args.artifact,
        stage_dir=args.stage_dir,
        require_authenticode=args.require_authenticode,
        allow_adhoc=args.allow_adhoc,
    )

    if args.json:
        print(json.dumps(report, ensure_ascii=False, indent=2))
    else:
        if report["status"] == "PASS":
            print(
                f"PASS  audit_artifact ({report['kind']}): {report['artifact']} "
                f"({report['scanned']} item(s) audited, 0 findings)"
            )
        else:
            print(
                f"FAIL  audit_artifact ({report['kind']}): {report['artifact']} "
                f"({len(report['failures'])} finding(s)):",
                file=sys.stderr,
            )
            for item in report["failures"][:50]:
                print("      " + item, file=sys.stderr)

    return 0 if report["status"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
