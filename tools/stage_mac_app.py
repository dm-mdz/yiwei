#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# SPDX-License-Identifier: Apache-2.0
"""
Yiwei_C macOS 自包含 Yiwei.app 打包、修正 rpath、签名与原子安装脚本。

用法：
  python3 tools/stage_mac_app.py --build-dir build --sign -
  python3 tools/stage_mac_app.py --build-dir build --sign - --install-user \
      --backup-dir build/backup_legacy_yiwei_app_20261206
"""
from __future__ import annotations
import argparse
import os
import plistlib
import re
import shutil
import stat
import struct
import subprocess
import sys
import time

RIME_DICT_FILES = (
    "yiwei.dict.yaml",
    "yiwei.schema.yaml",
    "default.yaml",
)

TOOLS_HELPER_BINS = (
    "yiwei_share_d",
    "yiwei_capture",
)

FORBIDDEN_IME_TOOLS_BINS = (
    "yiwei_tools_d",
    "yiwei_share_d",
    "yiwei_capture",
)

LIBRIME_DYLIB = "librime.1.dylib"
SHERPA_DYLIBS = (
    "libsherpa-onnx-c-api.dylib",
    "libonnxruntime.dylib",
)
FORBIDDEN_IME_LLAMA_PREFIXES = (
    "libllama",
    "libggml",
    "libmtmd",
)

FORBIDDEN_BUNDLE_EXTS = frozenset((
    ".cer", ".pfx", ".p12", ".pem", ".key", ".sk", ".jks", ".keystore",
    ".mobileprovision", ".env",
    ".onnx", ".gguf", ".pt", ".pth", ".pkl", ".pickle", ".ckpt",
))
FORBIDDEN_BUNDLE_NAMES = frozenset((
    "local.env",
    ".env",
    "yiwei_ext.dict.yaml",
    "pinyin_simp.dict.yaml",
))

_SHA1_HEX_RE = re.compile(r"^[0-9A-Fa-f]{40}$")
_PAREN_TOKEN_RE = re.compile(r"\(([A-Za-z0-9]{4,16})\)")

FW_PREFIX = "@executable_path/../Frameworks/"
LIBRIME_REL_ID = FW_PREFIX + LIBRIME_DYLIB

FORBIDDEN_SHELL_PATTERNS = (
    re.compile(r"\blibdm\b", re.I),
    re.compile(r"\blibuv\b", re.I),
    re.compile(r"\blibrime\b", re.I),
    re.compile(r"\blibsherpa\b", re.I),
    re.compile(r"\blibonnx\b", re.I),
    re.compile(r"\blibllama\b", re.I),
    re.compile(r"\blibggml\b", re.I),
    re.compile(r"\b_?uv_"),
    re.compile(r"\b_?dm_link_"),
    re.compile(r"\b_?Rime[A-Z]"),
    re.compile(r"\b_?SherpaOnnx"),
)


FORBIDDEN_TOOLS_SHELL_PATTERNS = (
    re.compile(r"\blibrime\b", re.I),
    re.compile(r"\blibsherpa\b", re.I),
    re.compile(r"\blibonnx\b", re.I),
    re.compile(r"\blibllama\b", re.I),
    re.compile(r"\blibggml\b", re.I),
    re.compile(r"\b_?Rime[A-Z]"),
    re.compile(r"\b_?SherpaOnnx"),
)


def redact_identity(identity: str | None) -> str:
    """Redact codesigning identity so CN, personal name, or Team ID never appears in logs."""
    if not identity:
        return "(none)"
    val = identity.strip()
    if val == "-":
        return "ad-hoc (-)"
    for prefix in (
        "Developer ID Application:",
        "Developer ID Installer:",
        "Apple Development:",
        "Apple Distribution:",
    ):
        if val.startswith(prefix):
            return f"{prefix[:-1]} (redacted)"
    if _SHA1_HEX_RE.fullmatch(val):
        return "sha1 (redacted)"
    return "custom-identity (redacted)"


def _expand_identity_secrets(identity: str | None) -> tuple[str, ...]:
    """Return sensitive substrings derived from a signing identity for stderr scrubbing."""
    if not identity:
        return ()
    val = identity.strip()
    if not val or val == "-":
        return ()
    items: list[str] = [val]
    if ":" in val:
        tail = val.split(":", 1)[1].strip()
        if len(tail) >= 4:
            items.append(tail)
    for m in _PAREN_TOKEN_RE.finditer(val):
        tok = m.group(1)
        if tok not in items:
            items.append(tok)
    return tuple(sorted(set(items), key=len, reverse=True))


def _scrub_text(text: str, secrets: tuple[str, ...]) -> str:
    out = text
    for sec in secrets:
        if sec and sec in out:
            out = out.replace(sec, "(redacted)")
    return out


def redact_cmd_for_log(cmd: list[str]) -> str:
    """Format a subprocess command safely with signing identities and keychain profiles redacted."""
    redacted: list[str] = []
    redact_next: str | None = None
    for tok in cmd:
        if redact_next == "sign":
            redacted.append(redact_identity(tok))
            redact_next = None
            continue
        if redact_next == "profile":
            redacted.append("keychain-profile (redacted)")
            redact_next = None
            continue
        redacted.append(tok)
        if tok in ("--sign", "-s"):
            redact_next = "sign"
        elif tok == "--keychain-profile":
            redact_next = "profile"
    return " ".join(redacted)


def run_cmd(
    cmd: list[str],
    capture: bool = False,
    redact_secrets: tuple[str, ...] = (),
) -> subprocess.CompletedProcess[str]:
    res = subprocess.run(cmd, text=True, capture_output=capture)
    if res.returncode != 0:
        if capture:
            if res.stdout:
                print(_scrub_text(res.stdout, redact_secrets), file=sys.stderr)
            if res.stderr:
                print(_scrub_text(res.stderr, redact_secrets), file=sys.stderr)
        raise RuntimeError(f"command failed ({res.returncode}): {redact_cmd_for_log(cmd)}")
    return res


def get_rpaths(macho_path: str) -> list[str]:
    out = run_cmd(["otool", "-l", macho_path], capture=True).stdout
    rpaths: list[str] = []
    lines = out.splitlines()
    for idx, line in enumerate(lines):
        if "cmd LC_RPATH" in line:
            for sub in lines[idx + 1 : idx + 6]:
                m = re.search(r"^\s*path\s+(.+?)\s+\(offset\s+\d+\)\s*$", sub)
                if m:
                    val = m.group(1)
                    if val not in rpaths:
                        rpaths.append(val)
                    break
    return rpaths


def get_otool_deps(macho_path: str) -> list[str]:
    out = run_cmd(["otool", "-L", macho_path], capture=True).stdout
    deps: list[str] = []
    for line in out.splitlines():
        if not line.startswith("\t"):
            continue
        dep = line.strip().split(" (", 1)[0].strip()
        if dep and dep not in deps:
            deps.append(dep)
    return deps


def get_macho_archs(macho_path: str) -> list[str]:
    out = run_cmd(["lipo", "-archs", macho_path], capture=True).stdout.strip()
    return [tok for tok in out.split() if tok]


def thin_macho_to_arch(macho_path: str, target_arch: str) -> bool:
    archs = get_macho_archs(macho_path)
    if len(archs) <= 1 or target_arch not in archs:
        return False
    thin_path = f"{macho_path}.thin.{os.getpid()}"
    try:
        run_cmd(["lipo", macho_path, "-thin", target_arch, "-output", thin_path])
        os.chmod(thin_path, 0o755)
        os.replace(thin_path, macho_path)
    finally:
        if os.path.exists(thin_path):
            os.unlink(thin_path)
    return True


def is_system_dylib(dep: str) -> bool:
    return dep.startswith("/System/Library/") or dep.startswith("/usr/lib/")


def probe_sdk_root(
    explicit: str | None,
    env_key: str,
    repo_rel: str,
    marker_rel: str,
    extra_dirs: tuple[str, ...] = (),
) -> str | None:
    candidates: list[str] = []
    if explicit:
        candidates.append(explicit)
    env_val = os.environ.get(env_key, "").strip()
    if env_val:
        candidates.append(env_val)
    candidates.append(repo_rel)
    candidates.extend(extra_dirs)
    for cand in candidates:
        if cand and os.path.exists(os.path.join(cand, marker_rel)):
            return os.path.abspath(cand)
    return None


def _read_cmake_cache_var(build_dir: str, var_name: str) -> str | None:
    cache_path = os.path.join(build_dir, "CMakeCache.txt")
    if not os.path.isfile(cache_path):
        return None
    prefix = f"{var_name}:"
    try:
        with open(cache_path, "r", encoding="utf-8", errors="ignore") as fp:
            for line in fp:
                if line.startswith(prefix) and "=" in line:
                    val = line.split("=", 1)[1].strip()
                    if val and val != f"{var_name}-NOTFOUND":
                        return val
    except OSError:
        return None
    return None


def resolve_librime_dylib(
    repo_root: str,
    build_dir: str,
    src_daemon: str,
    rime_root: str | None = None,
) -> str:
    candidates: list[str] = []
    if rime_root:
        candidates.append(os.path.join(rime_root, "lib", LIBRIME_DYLIB))
    env_rime = os.environ.get("YW_RIME_ROOT", "").strip()
    if env_rime:
        candidates.append(os.path.join(env_rime, "lib", LIBRIME_DYLIB))
    cached_lib = _read_cmake_cache_var(build_dir, "YW_RIME_LIBRARY")
    if cached_lib:
        candidates.append(cached_lib)
    cached_root = _read_cmake_cache_var(build_dir, "YW_RIME_ROOT")
    if cached_root:
        candidates.append(os.path.join(cached_root, "lib", LIBRIME_DYLIB))
    candidates.extend([
        os.path.join(repo_root, "public", "third", "librime", "dist", "lib", LIBRIME_DYLIB),
        os.path.join("/opt/homebrew/opt/librime/lib", LIBRIME_DYLIB),
        os.path.join("/usr/local/opt/librime/lib", LIBRIME_DYLIB),
    ])
    for dep in get_otool_deps(src_daemon):
        if os.path.basename(dep).startswith("librime") and os.path.isabs(dep):
            candidates.append(dep)
    for cand in candidates:
        if cand and os.path.exists(cand):
            return os.path.realpath(cand)
    raise FileNotFoundError(
        f"{LIBRIME_DYLIB} not found. Pass --rime-root <dist_dir>, set YW_RIME_ROOT, "
        "or install librime via Homebrew (brew install librime)."
    )


def rewrite_macho_frameworks(macho_path: str, bundled_names: set[str], is_dylib: bool) -> None:
    base_name = os.path.basename(macho_path)
    if is_dylib:
        run_cmd(["install_name_tool", "-id", FW_PREFIX + base_name, macho_path])

    for dep in get_otool_deps(macho_path):
        if is_system_dylib(dep):
            continue
        dep_base = os.path.basename(dep)
        if dep_base in bundled_names:
            target_ref = FW_PREFIX + dep_base
            if dep != target_ref:
                run_cmd(["install_name_tool", "-change", dep, target_ref, macho_path])

    for rp in get_rpaths(macho_path):
        run_cmd(["install_name_tool", "-delete_rpath", rp, macho_path])


def audit_macho_deps(
    label: str,
    macho_path: str,
    bundled_names: set[str],
    leak_prefixes: tuple[str, ...],
) -> list[str]:
    deps = get_otool_deps(macho_path)
    for dep in deps:
        for prefix in leak_prefixes:
            if prefix and prefix in dep:
                raise RuntimeError(f"{label} dependency leaks absolute path: {dep}")
        if is_system_dylib(dep):
            continue
        if not dep.startswith(FW_PREFIX):
            raise RuntimeError(f"{label} has unexpected non-framework dependency: {dep}")
        fw_name = dep[len(FW_PREFIX) :]
        if fw_name not in bundled_names:
            raise RuntimeError(f"{label} references unbundled framework: {dep}")

    rpaths = get_rpaths(macho_path)
    if rpaths:
        raise RuntimeError(f"{label} still contains LC_RPATH entries: {rpaths}")
    return deps


def _read_tiff_tag_values(
    data: bytes,
    endian: str,
    field_type: int,
    count: int,
    val_bytes: bytes,
) -> list[int | float]:
    type_sizes = {1: 1, 2: 1, 3: 2, 4: 4, 5: 8}
    unit_size = type_sizes.get(field_type)
    if unit_size is None or count <= 0:
        return []
    total_bytes = unit_size * count
    if total_bytes <= 4:
        raw = val_bytes[:total_bytes]
    else:
        offset = struct.unpack(endian + "I", val_bytes)[0]
        if offset + total_bytes > len(data):
            raise RuntimeError(f"truncated TIFF tag payload at offset {offset} ({total_bytes}B)")
        raw = data[offset : offset + total_bytes]

    if field_type == 1:
        return list(raw)
    if field_type == 3:
        return list(struct.unpack(endian + f"{count}H", raw))
    if field_type == 4:
        return list(struct.unpack(endian + f"{count}I", raw))
    if field_type == 5:
        out: list[int | float] = []
        for idx in range(count):
            num, den = struct.unpack_from(endian + "II", raw, idx * 8)
            out.append((float(num) / float(den)) if den != 0 else 0.0)
        return out
    return []


def parse_tiff_frames(tiff_path: str) -> list[dict[str, object]]:
    """Parse multi-page TIFF IFDs and inspect uncompressed 8-bit alpha/monochrome pixels."""
    if (not os.path.isfile(tiff_path)) or os.path.getsize(tiff_path) < 128:
        raise RuntimeError(f"missing or invalid ime_icon.tiff: {tiff_path}")
    with open(tiff_path, "rb") as fp:
        data = fp.read()

    if len(data) < 8:
        raise RuntimeError(f"ime_icon.tiff too small: {tiff_path}")
    order = data[:2]
    if order == b"II":
        endian = "<"
    elif order == b"MM":
        endian = ">"
    else:
        raise RuntimeError(f"ime_icon.tiff has invalid TIFF byte-order header: {tiff_path}")

    magic = struct.unpack_from(endian + "H", data, 2)[0]
    if magic != 42:
        raise RuntimeError(f"ime_icon.tiff has invalid TIFF magic ({magic}): {tiff_path}")

    ifd_offset = struct.unpack_from(endian + "I", data, 4)[0]
    frames: list[dict[str, object]] = []
    visited: set[int] = set()

    while ifd_offset != 0:
        if ifd_offset in visited or len(frames) >= 16:
            raise RuntimeError(f"ime_icon.tiff has cyclic or excessive IFD chain: {tiff_path}")
        visited.add(ifd_offset)
        if ifd_offset + 2 > len(data):
            raise RuntimeError(f"ime_icon.tiff truncated at IFD offset {ifd_offset}: {tiff_path}")

        num_entries = struct.unpack_from(endian + "H", data, ifd_offset)[0]
        entries_end = ifd_offset + 2 + num_entries * 12
        if entries_end + 4 > len(data):
            raise RuntimeError(f"ime_icon.tiff truncated IFD entries at {ifd_offset}: {tiff_path}")

        tags: dict[int, list[int | float]] = {}
        for idx in range(num_entries):
            e_off = ifd_offset + 2 + idx * 12
            tag, field_type, count = struct.unpack_from(endian + "HHI", data, e_off)
            val_bytes = data[e_off + 8 : e_off + 12]
            tags[tag] = _read_tiff_tag_values(data, endian, field_type, count, val_bytes)

        width = int(tags.get(256, [0])[0])
        height = int(tags.get(257, [0])[0])
        bps = [int(v) for v in tags.get(258, [])]
        compression = int(tags.get(259, [1])[0])
        strip_offsets = [int(v) for v in tags.get(273, [])]
        spp = int(tags.get(277, [1])[0])
        strip_counts = [int(v) for v in tags.get(279, [])]
        x_dpi = float(tags.get(282, [0.0])[0])
        y_dpi = float(tags.get(283, [0.0])[0])
        res_unit = int(tags.get(296, [2])[0])
        extra_samples = [int(v) for v in tags.get(338, [])]

        frame: dict[str, object] = {
            "width": width,
            "height": height,
            "bits_per_sample": bps,
            "compression": compression,
            "samples_per_pixel": spp,
            "x_dpi": x_dpi,
            "y_dpi": y_dpi,
            "res_unit": res_unit,
            "extra_samples": extra_samples,
            "pixels_checked": False,
            "corners_transparent": False,
            "monochrome_black": False,
            "ink_pixels": 0,
        }

        if (
            compression == 1
            and width > 0
            and height > 0
            and spp in (2, 4)
            and bps == [8] * spp
            and strip_offsets
            and len(strip_offsets) == len(strip_counts)
        ):
            chunks: list[bytes] = []
            for s_off, s_cnt in zip(strip_offsets, strip_counts):
                if s_off < 0 or s_cnt < 0 or s_off + s_cnt > len(data):
                    raise RuntimeError(
                        f"ime_icon.tiff strip out of range ({s_off}+{s_cnt}): {tiff_path}"
                    )
                chunks.append(data[s_off : s_off + s_cnt])
            pixels = b"".join(chunks)
            need_bytes = width * height * spp
            if len(pixels) < need_bytes:
                raise RuntimeError(
                    f"ime_icon.tiff pixel buffer too short ({len(pixels)} < {need_bytes}): {tiff_path}"
                )

            corners = ((0, 0), (width - 1, 0), (0, height - 1), (width - 1, height - 1))
            corners_ok = True
            for cx, cy in corners:
                alpha = pixels[(cy * width + cx) * spp + (spp - 1)]
                if alpha > 2:
                    corners_ok = False
                    break

            ink_px = 0
            mono_ok = True
            for p_idx in range(width * height):
                base = p_idx * spp
                alpha = pixels[base + spp - 1]
                if alpha > 128:
                    ink_px += 1
                if alpha > 12:
                    if spp == 4:
                        if pixels[base] > 5 or pixels[base + 1] > 5 or pixels[base + 2] > 5:
                            mono_ok = False
                    elif spp == 2:
                        if pixels[base] > 5:
                            mono_ok = False

            frame["pixels_checked"] = True
            frame["corners_transparent"] = corners_ok
            frame["monochrome_black"] = mono_ok
            frame["ink_pixels"] = ink_px

        frames.append(frame)
        ifd_offset = struct.unpack_from(endian + "I", data, entries_end)[0]

    return frames


def audit_ime_icon_tiff(tiff_path: str) -> list[dict[str, object]]:
    """Verify ime_icon.tiff contains multi-resolution @1x (18px) + @2x (>=36px) template reps."""
    frames = parse_tiff_frames(tiff_path)
    if len(frames) < 2:
        raise RuntimeError(
            f"ime_icon.tiff must contain multi-resolution @1x and @2x frames (found {len(frames)}): {tiff_path}"
        )

    rep_1x: dict[str, object] | None = None
    rep_2x: dict[str, object] | None = None
    for frame in frames:
        w = int(frame["width"])  # type: ignore[arg-type]
        h = int(frame["height"])  # type: ignore[arg-type]
        if w == 18 and h == 18 and rep_1x is None:
            rep_1x = frame
        elif w >= 36 and h >= 36 and rep_2x is None:
            rep_2x = frame

    if rep_1x is None:
        raise RuntimeError(f"ime_icon.tiff missing 18x18 @1x representation: {tiff_path}")
    if rep_2x is None:
        raise RuntimeError(f"ime_icon.tiff missing >=36x36 @2x representation: {tiff_path}")

    for label, frame, min_ink in (("@1x", rep_1x, 25), ("@2x", rep_2x, 100)):
        w = int(frame["width"])  # type: ignore[arg-type]
        h = int(frame["height"])  # type: ignore[arg-type]
        spp = int(frame["samples_per_pixel"])  # type: ignore[arg-type]
        extra = frame["extra_samples"]
        res_unit = int(frame["res_unit"])  # type: ignore[arg-type]
        x_dpi = float(frame["x_dpi"])  # type: ignore[arg-type]
        y_dpi = float(frame["y_dpi"])  # type: ignore[arg-type]

        if spp not in (2, 4) or not extra:
            raise RuntimeError(
                f"ime_icon.tiff {label} frame lacks alpha channel (spp={spp}, extra={extra}): {tiff_path}"
            )
        if res_unit != 2 or x_dpi <= 0.0 or y_dpi <= 0.0:
            raise RuntimeError(
                f"ime_icon.tiff {label} frame missing valid inch DPI ({x_dpi}x{y_dpi}, unit={res_unit}): {tiff_path}"
            )
        pt_w = w * 72.0 / x_dpi
        pt_h = h * 72.0 / y_dpi
        if abs(pt_w - 18.0) > 0.5 or abs(pt_h - 18.0) > 0.5:
            raise RuntimeError(
                f"ime_icon.tiff {label} logical size {pt_w:.2f}x{pt_h:.2f}pt != 18x18pt: {tiff_path}"
            )
        if frame["pixels_checked"]:
            if not frame["corners_transparent"]:
                raise RuntimeError(
                    f"ime_icon.tiff {label} frame corners are not transparent: {tiff_path}"
                )
            if not frame["monochrome_black"]:
                raise RuntimeError(
                    f"ime_icon.tiff {label} frame is not pure monochrome black template: {tiff_path}"
                )
            ink = int(frame["ink_pixels"])  # type: ignore[arg-type]
            if ink < min_ink:
                raise RuntimeError(
                    f"ime_icon.tiff {label} frame ink pixels too low ({ink} < {min_ink}): {tiff_path}"
                )

    return frames


def audit_bundle_forbidden_files(out_app: str) -> None:
    """Verify staged .app contains zero certificates, private keys, env files, or model weights."""
    for dirpath, _dirnames, files in os.walk(out_app):
        for fname in sorted(files):
            low = fname.lower()
            rel = os.path.relpath(os.path.join(dirpath, fname), out_app)
            if low in FORBIDDEN_BUNDLE_NAMES or low.startswith(".env."):
                raise RuntimeError(f"forbidden file must NOT be bundled: {rel}")
            _, ext = os.path.splitext(low)
            if ext in FORBIDDEN_BUNDLE_EXTS:
                raise RuntimeError(f"forbidden file extension '{ext}' must NOT be bundled: {rel}")


def audit_staged_bundle(
    out_app: str,
    repo_root: str,
    build_dir: str,
    sherpa_root: str | None = None,
) -> None:
    shell_bin = os.path.join(out_app, "Contents", "MacOS", "Yiwei")
    daemon_bin = os.path.join(out_app, "Contents", "MacOS", "yiwei_d")
    llama_bin = os.path.join(out_app, "Contents", "MacOS", "llama-server")
    fw_dir = os.path.join(out_app, "Contents", "Frameworks")
    rime_dir = os.path.join(out_app, "Contents", "Resources", "rime")
    icon_pdf = os.path.join(out_app, "Contents", "Resources", "ime_icon.pdf")
    icon_tiff = os.path.join(out_app, "Contents", "Resources", "ime_icon.tiff")
    app_icns = os.path.join(out_app, "Contents", "Resources", "Yiwei.icns")

    bundled_names = {
        fname for fname in os.listdir(fw_dir) if fname.endswith(".dylib") and os.path.isfile(os.path.join(fw_dir, fname))
    }
    if LIBRIME_DYLIB not in bundled_names:
        raise RuntimeError(f"missing staged {LIBRIME_DYLIB} in {fw_dir}")

    leak_prefixes = tuple(
        p for p in (repo_root, build_dir, sherpa_root, "/Volumes/", "/Users/") if p
    )

    # 1. 审计极薄外壳 Yiwei：仅系统框架，零 libdm/libuv/librime/libsherpa/libonnx/libllama/libggml
    shell_deps = get_otool_deps(shell_bin)
    bad_shell_deps = [d for d in shell_deps if not is_system_dylib(d)]
    if bad_shell_deps:
        raise RuntimeError(f"Yiwei shell links non-system libraries: {bad_shell_deps}")

    nm_out = run_cmd(["nm", "-u", shell_bin], capture=True).stdout
    for line in nm_out.splitlines():
        for pat in FORBIDDEN_SHELL_PATTERNS:
            if pat.search(line):
                raise RuntimeError(f"Yiwei shell references forbidden symbol: {line.strip()}")

    # 1b. 防链接器死裁剪：Yiwei 必须实际导出 Info.plist 声明的 IMK 控制器类
    nm_def = run_cmd(["nm", shell_bin], capture=True).stdout
    if "OBJC_CLASS_$_YiweiInputController" not in nm_def:
        raise RuntimeError("Yiwei shell binary missing OBJC_CLASS_$_YiweiInputController (dead-stripped!)")

    # 1c. 审计菜单栏矢量源 ime_icon.pdf、Retina 多分辨率模板 ime_icon.tiff 与应用图标 Yiwei.icns
    if (not os.path.isfile(icon_pdf)) or os.path.getsize(icon_pdf) < 128:
        raise RuntimeError(f"missing or invalid ime_icon.pdf: {icon_pdf}")
    with open(icon_pdf, "rb") as fp:
        if fp.read(5) != b"%PDF-":
            raise RuntimeError(f"ime_icon.pdf has invalid PDF header: {icon_pdf}")
    audit_ime_icon_tiff(icon_tiff)
    if (not os.path.isfile(app_icns)) or os.path.getsize(app_icns) < 1024:
        raise RuntimeError(f"missing or invalid Yiwei.icns: {app_icns}")

    # 2. 审计守护进程 yiwei_d：仅系统库 + @executable_path/../Frameworks/<name>，零 LC_RPATH
    daemon_deps = audit_macho_deps("yiwei_d", daemon_bin, bundled_names, leak_prefixes)
    if LIBRIME_REL_ID not in daemon_deps:
        raise RuntimeError(f"yiwei_d missing expected librime relative dep: {daemon_deps}")

    # 3. 严禁装入任何已淘汰的 llama-server / libllama* / libggml* / libmtmd* 残留
    if os.path.exists(llama_bin):
        raise RuntimeError(f"Yiwei.app must NOT bundle legacy llama-server: {llama_bin}")
    for fname in sorted(bundled_names):
        if fname.startswith(FORBIDDEN_IME_LLAMA_PREFIXES):
            raise RuntimeError(f"Yiwei.app must NOT bundle legacy llama/ggml/mtmd dylib: {fname}")

    # 4. 逐个审计 Contents/Frameworks/*.dylib：仅系统库或同目录 @executable_path/../Frameworks/*，零 LC_RPATH
    shell_archs = get_macho_archs(shell_bin)
    for fname in sorted(bundled_names):
        fpath = os.path.join(fw_dir, fname)
        if os.path.islink(fpath):
            raise RuntimeError(f"staged framework must be a real file, not symlink: {fpath}")
        audit_macho_deps(f"Frameworks/{fname}", fpath, bundled_names, leak_prefixes)
    if len(shell_archs) == 1:
        librime_archs = get_macho_archs(os.path.join(fw_dir, LIBRIME_DYLIB))
        if librime_archs != shell_archs:
            raise RuntimeError(
                f"{LIBRIME_DYLIB} archs {librime_archs} do not match thinned target {shell_archs}"
            )

    # 5. 审计 3 份 Apache-2.0 词典文件齐全且非空，且不打包任何多余/重复词典（如 pinyin_simp / yiwei_ext）
    for fname in RIME_DICT_FILES:
        fpath = os.path.join(rime_dir, fname)
        if (not os.path.isfile(fpath)) or os.path.getsize(fpath) == 0:
            raise RuntimeError(f"missing or empty staged Rime dictionary file: {fpath}")
    actual_rime_files = sorted(os.listdir(rime_dir))
    expected_rime_files = sorted(RIME_DICT_FILES)
    if actual_rime_files != expected_rime_files:
        extra = [f for f in actual_rime_files if f not in RIME_DICT_FILES]
        raise RuntimeError(
            f"unexpected file(s) in staged Resources/rime (only {expected_rime_files} allowed): {extra}"
        )
    audit_bundle_forbidden_files(out_app)

    # 6. 审计纯输入法+语音物理隔离：禁止包含 Helpers/ 或任何 P2 工具二进制，且 Info.plist 不申请录屏/本地网络权限
    helpers_dir = os.path.join(out_app, "Contents", "Helpers")
    if os.path.exists(helpers_dir):
        raise RuntimeError(f"forbidden legacy Helpers directory present: {helpers_dir}")
    for forbidden_bin in FORBIDDEN_IME_TOOLS_BINS:
        fpath = os.path.join(out_app, "Contents", "MacOS", forbidden_bin)
        if os.path.exists(fpath):
            raise RuntimeError(f"Yiwei.app must NOT bundle tools binary: {fpath}")
    plist_path = os.path.join(out_app, "Contents", "Info.plist")
    with open(plist_path, "rb") as fp:
        plist = plistlib.load(fp)
    if plist.get("tsInputMethodIconFileKey") != "ime_icon.tiff":
        raise RuntimeError(
            "Yiwei.app Info.plist tsInputMethodIconFileKey must be 'ime_icon.tiff', "
            f"got {plist.get('tsInputMethodIconFileKey')!r}"
        )
    if "NSMicrophoneUsageDescription" not in plist:
        raise RuntimeError("Yiwei.app Info.plist missing NSMicrophoneUsageDescription")
    for forbidden_key in ("NSScreenCaptureUsageDescription", "NSLocalNetworkUsageDescription"):
        if forbidden_key in plist:
            raise RuntimeError(f"Yiwei.app Info.plist must NOT declare {forbidden_key}")


def stage_app(
    repo_root: str,
    build_dir: str,
    out_app: str,
    sherpa_root: str | None = None,
    rime_root: str | None = None,
) -> None:
    src_app = os.path.join(build_dir, "shell", "mac", "Yiwei.app")
    src_daemon = os.path.join(build_dir, "src", "yiwei_d")
    src_rime_dir = os.path.join(build_dir, "data", "rime")

    if not os.path.isfile(os.path.join(src_app, "Contents", "MacOS", "Yiwei")):
        raise FileNotFoundError(f"built Yiwei.app not found: {src_app}")
    if not os.path.isfile(src_daemon):
        raise FileNotFoundError(f"built yiwei_d not found: {src_daemon}")
    src_librime = resolve_librime_dylib(repo_root, build_dir, src_daemon, rime_root=rime_root)

    for fname in RIME_DICT_FILES:
        fpath = os.path.join(src_rime_dir, fname)
        if not os.path.isfile(fpath):
            raise FileNotFoundError(f"Rime dictionary file not found: {fpath}")

    cached_sherpa = _read_cmake_cache_var(build_dir, "YW_SHERPA_ROOT")
    resolved_sherpa = probe_sdk_root(
        sherpa_root,
        "YW_SHERPA_ROOT",
        os.path.join(repo_root, "public", "third", "sherpa-onnx"),
        os.path.join("lib", "libsherpa-onnx-c-api.dylib"),
        extra_dirs=((cached_sherpa,) if cached_sherpa else ()),
    )

    if not out_app.rstrip(os.sep).endswith(".app"):
        raise ValueError(f"--out-app must end with '.app': {out_app}")
    if os.path.exists(out_app):
        shutil.rmtree(out_app)
    os.makedirs(os.path.dirname(os.path.abspath(out_app)), exist_ok=True)

    # 1. 复制 CMake 生成的极薄外壳 Yiwei.app
    shutil.copytree(src_app, out_app, symlinks=True)

    # 1b. 若输入法图标 ime_icon.tiff 尚未落位且构建目录存在派生工具，自动从 ime_icon.pdf 补齐
    dst_res_dir = os.path.join(out_app, "Contents", "Resources")
    dst_icon_pdf = os.path.join(dst_res_dir, "ime_icon.pdf")
    dst_icon_tiff = os.path.join(dst_res_dir, "ime_icon.tiff")
    gen_tiff_bin = os.path.join(build_dir, "shell", "mac", "yw_mac_gen_ime_tiff")
    if (not os.path.isfile(dst_icon_tiff)) and os.path.isfile(gen_tiff_bin) and os.path.isfile(dst_icon_pdf):
        run_cmd([gen_tiff_bin, dst_icon_pdf, dst_icon_tiff])

    # 2. 复制 yiwei_d 与真实实体 librime.1.dylib
    dst_macos_dir = os.path.join(out_app, "Contents", "MacOS")
    dst_fw_dir = os.path.join(out_app, "Contents", "Frameworks")
    dst_daemon = os.path.join(dst_macos_dir, "yiwei_d")
    dst_librime = os.path.join(dst_fw_dir, LIBRIME_DYLIB)
    os.makedirs(dst_fw_dir, exist_ok=True)
    shutil.copy2(src_daemon, dst_daemon)
    os.chmod(dst_daemon, os.stat(dst_daemon).st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)

    shutil.copy2(src_librime, dst_librime)
    os.chmod(dst_librime, 0o755)
    shell_archs = get_macho_archs(os.path.join(dst_macos_dir, "Yiwei"))
    if len(shell_archs) == 1:
        thin_macho_to_arch(dst_librime, shell_archs[0])
    bundled_names: set[str] = {LIBRIME_DYLIB}

    # 3. 装入 sherpa-onnx 动态库（libsherpa-onnx-c-api.dylib + libonnxruntime.dylib）
    daemon_orig_deps = get_otool_deps(dst_daemon)
    need_sherpa = any("libsherpa-onnx" in d for d in daemon_orig_deps)
    if resolved_sherpa:
        for dylib_name in SHERPA_DYLIBS:
            src_lib = os.path.join(resolved_sherpa, "lib", dylib_name)
            if not os.path.exists(src_lib):
                raise FileNotFoundError(f"sherpa-onnx dylib not found: {src_lib}")
            dst_lib = os.path.join(dst_fw_dir, dylib_name)
            shutil.copy2(os.path.realpath(src_lib), dst_lib)
            os.chmod(dst_lib, 0o755)
            bundled_names.add(dylib_name)
    elif need_sherpa:
        raise FileNotFoundError(
            "yiwei_d links libsherpa-onnx-c-api.dylib but --sherpa-root was not found"
        )

    # 4. 统一改写全部 Frameworks/*.dylib 与 yiwei_d 的 install_name 并清空 LC_RPATH
    for dylib_name in sorted(bundled_names):
        rewrite_macho_frameworks(os.path.join(dst_fw_dir, dylib_name), bundled_names, is_dylib=True)
    rewrite_macho_frameworks(dst_daemon, bundled_names, is_dylib=False)

    # 5. 装入 3 份 Apache-2.0 词典至 Contents/Resources/rime/（yiwei.dict.yaml 已含全部词条）
    dst_rime_dir = os.path.join(out_app, "Contents", "Resources", "rime")
    os.makedirs(dst_rime_dir, exist_ok=True)
    for fname in RIME_DICT_FILES:
        shutil.copy2(os.path.join(src_rime_dir, fname), os.path.join(dst_rime_dir, fname))

    # 6. 全量边界审计（纯输入法+单模型语音外壳，零 llama/ggml/mtmd、零 P2 二进制、零绝对路径泄露、零 LC_RPATH）
    audit_staged_bundle(out_app, repo_root, build_dir, resolved_sherpa)
    print(
        f"PASS  staged self-contained IME bundle: {out_app} "
        f"(frameworks={len(bundled_names)}, sherpa={'yes' if resolved_sherpa else 'no'})"
    )


def audit_tools_bundle(out_app: str, repo_root: str, build_dir: str) -> None:
    shell_bin = os.path.join(out_app, "Contents", "MacOS", "YiweiTools")
    icon_pdf = os.path.join(out_app, "Contents", "Resources", "ime_icon.pdf")
    app_icns = os.path.join(out_app, "Contents", "Resources", "Yiwei.icns")
    plist_path = os.path.join(out_app, "Contents", "Info.plist")

    if not os.path.isfile(shell_bin) or not os.access(shell_bin, os.X_OK):
        raise RuntimeError(f"missing or non-executable YiweiTools binary: {shell_bin}")
    if (not os.path.isfile(icon_pdf)) or os.path.getsize(icon_pdf) < 128:
        raise RuntimeError(f"missing or invalid ime_icon.pdf: {icon_pdf}")
    with open(icon_pdf, "rb") as fp:
        if fp.read(5) != b"%PDF-":
            raise RuntimeError(f"ime_icon.pdf has invalid PDF header: {icon_pdf}")
    if (not os.path.isfile(app_icns)) or os.path.getsize(app_icns) < 1024:
        raise RuntimeError(f"missing or invalid Yiwei.icns: {app_icns}")

    leak_prefixes = tuple(p for p in (repo_root, build_dir, "/Volumes/", "/Users/") if p)

    # 1. 审计内嵌 P2 服务的 YiweiTools：仅系统动态库、0 LC_RPATH、0 librime/语音符号，且不再打包冗余 yiwei_tools_d
    shell_deps = get_otool_deps(shell_bin)
    bad_shell_deps = [d for d in shell_deps if not is_system_dylib(d)]
    if bad_shell_deps:
        raise RuntimeError(f"YiweiTools links non-system libraries: {bad_shell_deps}")
    nm_out = run_cmd(["nm", "-u", shell_bin], capture=True).stdout
    for line in nm_out.splitlines():
        for pat in FORBIDDEN_TOOLS_SHELL_PATTERNS:
            if pat.search(line):
                raise RuntimeError(f"YiweiTools references forbidden IME/voice symbol: {line.strip()}")
    if get_rpaths(shell_bin):
        raise RuntimeError(f"YiweiTools still contains LC_RPATH entries: {get_rpaths(shell_bin)}")
    legacy_tools_d = os.path.join(out_app, "Contents", "MacOS", "yiwei_tools_d")
    if os.path.exists(legacy_tools_d):
        raise RuntimeError(f"YiweiTools.app must NOT bundle redundant yiwei_tools_d: {legacy_tools_d}")

    # 2. 审计全部按需工作进程（yiwei_share_d / yiwei_capture）：仅系统库、0 LC_RPATH、0 绝对路径
    for bin_name in TOOLS_HELPER_BINS:
        wbin = os.path.join(out_app, "Contents", "MacOS", bin_name)
        if not os.path.isfile(wbin) or not os.access(wbin, os.X_OK):
            raise RuntimeError(f"missing or non-executable tools helper binary: {wbin}")
        for dep in get_otool_deps(wbin):
            for prefix in leak_prefixes:
                if prefix and prefix in dep:
                    raise RuntimeError(f"{bin_name} leaks absolute path: {dep}")
            if not is_system_dylib(dep):
                raise RuntimeError(f"{bin_name} links non-system library: {dep}")
        wrpaths = get_rpaths(wbin)
        if wrpaths:
            raise RuntimeError(f"{bin_name} still contains LC_RPATH entries: {wrpaths}")

    # 3. 审计 Info.plist：LSUIElement=True、含录屏与本地网络声明、不含麦克风声明
    with open(plist_path, "rb") as fp:
        plist = plistlib.load(fp)
    if plist.get("LSUIElement") is not True:
        raise RuntimeError("YiweiTools.app Info.plist must set LSUIElement=true")
    for req_key in ("NSScreenCaptureUsageDescription", "NSLocalNetworkUsageDescription"):
        if req_key not in plist:
            raise RuntimeError(f"YiweiTools.app Info.plist missing {req_key}")
    if "NSMicrophoneUsageDescription" in plist:
        raise RuntimeError("YiweiTools.app Info.plist must NOT declare NSMicrophoneUsageDescription")
    audit_bundle_forbidden_files(out_app)


def stage_tools_app(repo_root: str, build_dir: str, out_app: str) -> None:
    src_app = os.path.join(build_dir, "shell", "mac", "YiweiTools.app")
    if not os.path.isfile(os.path.join(src_app, "Contents", "MacOS", "YiweiTools")):
        raise FileNotFoundError(f"built YiweiTools.app not found: {src_app}")
    if not out_app.rstrip(os.sep).endswith(".app"):
        raise ValueError(f"--out-tools-app must end with '.app': {out_app}")
    if os.path.exists(out_app):
        shutil.rmtree(out_app)
    os.makedirs(os.path.dirname(os.path.abspath(out_app)), exist_ok=True)

    shutil.copytree(src_app, out_app, symlinks=True)
    dst_macos_dir = os.path.join(out_app, "Contents", "MacOS")
    for bin_name in TOOLS_HELPER_BINS:
        src_wbin = os.path.join(build_dir, "src", bin_name)
        if not os.path.isfile(src_wbin):
            raise FileNotFoundError(f"built tools helper binary not found: {src_wbin}")
        dst_wbin = os.path.join(dst_macos_dir, bin_name)
        shutil.copy2(src_wbin, dst_wbin)
        os.chmod(dst_wbin, 0o755)
        for rp in get_rpaths(dst_wbin):
            run_cmd(["install_name_tool", "-delete_rpath", rp, dst_wbin])

    audit_tools_bundle(out_app, repo_root, build_dir)
    print(f"PASS  staged self-contained Tools bundle: {out_app} (helpers={len(TOOLS_HELPER_BINS)})")


def detect_default_signing_identity() -> str:
    """Query valid codesigning identities without touching keychain passwords/unlock.

    Preference order: first 'Developer ID Application: ...', then 'Apple Development: ...', else '-'.
    If multiple valid certificates share the same CN, return the 40-hex SHA-1 fingerprint to avoid
    ambiguous codesign errors.
    """
    try:
        res = subprocess.run(
            ["security", "find-identity", "-v", "-p", "codesigning"],
            text=True,
            capture_output=True,
            check=False,
        )
    except OSError:
        return "-"
    if res.returncode != 0 or not res.stdout:
        return "-"

    ident_re = re.compile(r'^\s*\d+\)\s+([0-9A-Fa-f]{40})\s+"([^"]+)"\s*$')
    entries: list[tuple[str, str]] = []
    name_counts: dict[str, int] = {}
    for line in res.stdout.splitlines():
        m = ident_re.match(line)
        if not m:
            continue
        sha1 = m.group(1).upper()
        name = m.group(2).strip()
        entries.append((sha1, name))
        name_counts[name] = name_counts.get(name, 0) + 1

    dev_pick: tuple[str, str] | None = None
    apple_pick: tuple[str, str] | None = None
    for sha1, name in entries:
        if dev_pick is None and name.startswith("Developer ID Application:"):
            dev_pick = (sha1, name)
        elif apple_pick is None and name.startswith("Apple Development:"):
            apple_pick = (sha1, name)

    chosen = dev_pick or apple_pick
    if chosen is None:
        return "-"
    sha1, name = chosen
    return sha1 if name_counts.get(name, 0) >= 2 else name


def should_enable_hardened_runtime(
    identity: str,
    use_timestamp: bool,
    hardened_runtime: bool = False,
) -> bool:
    """Enable Hardened Runtime when explicitly requested or when formal signing uses --timestamp."""
    return bool(hardened_runtime or (identity != "-" and use_timestamp))


def codesign_item(
    identity: str,
    path: str,
    use_timestamp: bool,
    hardened_runtime: bool = False,
    entitlements: str | None = None,
) -> None:
    effective_hr = should_enable_hardened_runtime(identity, use_timestamp, hardened_runtime)
    cmd = ["codesign", "--force"]
    if identity != "-":
        if use_timestamp:
            cmd.append("--timestamp")
        else:
            cmd.append("--timestamp=none")
    if effective_hr:
        cmd.extend(["--options", "runtime"])
    if entitlements:
        if not os.path.isfile(entitlements):
            raise FileNotFoundError(f"entitlements plist not found: {entitlements}")
        cmd.extend(["--entitlements", entitlements])
    cmd.extend(["--sign", identity, path])
    run_cmd(cmd, capture=True, redact_secrets=_expand_identity_secrets(identity))


def sign_bundle(
    out_app: str,
    identity: str,
    use_timestamp: bool = False,
    hardened_runtime: bool = False,
    entitlements: str | None = None,
) -> None:
    fw_dir = os.path.join(out_app, "Contents", "Frameworks")
    macos_dir = os.path.join(out_app, "Contents", "MacOS")
    effective_hr = should_enable_hardened_runtime(identity, use_timestamp, hardened_runtime)

    subprocess.run(["xattr", "-cr", out_app], check=False)

    # 严格由内向外签名（禁用外层 --deep 盲签）：
    # Frameworks/*.dylib (no entitlements) -> MacOS/yiwei_d (+entitlements) -> 主 Yiwei.app (+entitlements)
    if os.path.isdir(fw_dir):
        for fname in sorted(os.listdir(fw_dir)):
            fpath = os.path.join(fw_dir, fname)
            if fname.endswith(".dylib") and os.path.isfile(fpath):
                codesign_item(
                    identity,
                    fpath,
                    use_timestamp,
                    hardened_runtime=effective_hr,
                    entitlements=None,
                )
    daemon_path = os.path.join(macos_dir, "yiwei_d")
    if os.path.isfile(daemon_path):
        codesign_item(
            identity,
            daemon_path,
            use_timestamp,
            hardened_runtime=effective_hr,
            entitlements=entitlements,
        )
    codesign_item(
        identity,
        out_app,
        use_timestamp,
        hardened_runtime=effective_hr,
        entitlements=entitlements,
    )
    run_cmd(
        ["codesign", "--verify", "--deep", "--strict", "--verbose=2", out_app],
        capture=True,
        redact_secrets=_expand_identity_secrets(identity),
    )
    hr_tag = "runtime=on" if effective_hr else "runtime=off"
    print(
        f"PASS  codesign verified (inside-out, --deep --strict, {hr_tag}, "
        f"identity={redact_identity(identity)}): {out_app}"
    )


def sign_tools_bundle(
    out_app: str,
    identity: str,
    use_timestamp: bool = False,
    hardened_runtime: bool = False,
    entitlements: str | None = None,
) -> None:
    fw_dir = os.path.join(out_app, "Contents", "Frameworks")
    macos_dir = os.path.join(out_app, "Contents", "MacOS")
    effective_hr = should_enable_hardened_runtime(identity, use_timestamp, hardened_runtime)
    subprocess.run(["xattr", "-cr", out_app], check=False)

    # 由内向外签名：Frameworks/*.dylib (如有) -> yiwei_share_d / yiwei_capture -> YiweiTools.app
    if os.path.isdir(fw_dir):
        for fname in sorted(os.listdir(fw_dir)):
            fpath = os.path.join(fw_dir, fname)
            if fname.endswith(".dylib") and os.path.isfile(fpath):
                codesign_item(
                    identity,
                    fpath,
                    use_timestamp,
                    hardened_runtime=effective_hr,
                    entitlements=None,
                )
    for bin_name in TOOLS_HELPER_BINS:
        bpath = os.path.join(macos_dir, bin_name)
        if os.path.isfile(bpath):
            codesign_item(
                identity,
                bpath,
                use_timestamp,
                hardened_runtime=effective_hr,
                entitlements=entitlements,
            )
    codesign_item(
        identity,
        out_app,
        use_timestamp,
        hardened_runtime=effective_hr,
        entitlements=entitlements,
    )
    run_cmd(
        ["codesign", "--verify", "--deep", "--strict", "--verbose=2", out_app],
        capture=True,
        redact_secrets=_expand_identity_secrets(identity),
    )
    hr_tag = "runtime=on" if effective_hr else "runtime=off"
    print(
        f"PASS  codesign verified (inside-out, --deep --strict, {hr_tag}, "
        f"identity={redact_identity(identity)}): {out_app}"
    )


def stop_installed_ime_processes(input_methods_dir: str) -> None:
    """Stop only Yiwei.app IME processes (Yiwei / yiwei_d / llama-server); never touch YiweiTools."""
    patterns = (
        os.path.join(input_methods_dir, "Yiwei.app", "Contents", "MacOS") + os.sep,
        os.path.join(input_methods_dir, ".Yiwei.app.old."),
    )
    for pat in patterns:
        subprocess.run(["pkill", "-TERM", "-f", pat], check=False)

    deadline = time.monotonic() + 3.0
    while time.monotonic() < deadline:
        alive = False
        for pat in patterns:
            res = subprocess.run(["pgrep", "-f", pat], capture_output=True, check=False)
            if res.returncode == 0 and res.stdout.strip():
                alive = True
                break
        if not alive:
            return
        time.sleep(0.15)

    for pat in patterns:
        subprocess.run(["pkill", "-KILL", "-f", pat], check=False)
    time.sleep(0.2)


def cleanup_stale_ime_dirs(input_methods_dir: str) -> None:
    """Remove leftover .Yiwei.app.old.* / .Yiwei.app.staging.* directories."""
    for entry in os.listdir(input_methods_dir):
        if entry.startswith(".Yiwei.app.old.") or entry.startswith(".Yiwei.app.staging."):
            stale_path = os.path.join(input_methods_dir, entry)
            shutil.rmtree(stale_path, ignore_errors=True)


def install_user_bundle(out_app: str, backup_dir: str | None, verify_signed: bool) -> str:
    input_methods_dir = os.path.realpath(os.path.expanduser("~/Library/Input Methods"))
    os.makedirs(input_methods_dir, exist_ok=True)
    dest_app = os.path.join(input_methods_dir, "Yiwei.app")

    if backup_dir:
        abs_backup_dir = os.path.realpath(os.path.abspath(os.path.expanduser(backup_dir)))
        if abs_backup_dir == input_methods_dir or abs_backup_dir.startswith(
            input_methods_dir + os.sep
        ):
            raise ValueError(
                f"--backup-dir must not be inside '{input_methods_dir}': {abs_backup_dir}"
            )
        if os.path.exists(dest_app):
            os.makedirs(abs_backup_dir, exist_ok=True)
            backup_target = os.path.join(abs_backup_dir, "Yiwei.app")
            if os.path.exists(backup_target):
                print(f"INFO  backup already exists, preserving intact: {backup_target}")
            else:
                run_cmd(["cp", "-a", dest_app, backup_target])
                if not os.path.isfile(os.path.join(backup_target, "Contents", "MacOS", "Yiwei")):
                    raise RuntimeError(f"backup verification failed: {backup_target}")
                print(f"PASS  backed up legacy bundle -> {backup_target}")

    # 替换前先停净所有旧 Yiwei / yiwei_d / llama-server，避免 rename 留下指向 .Yiwei.app.old.* 的幽灵进程
    stop_installed_ime_processes(input_methods_dir)
    cleanup_stale_ime_dirs(input_methods_dir)

    pid = os.getpid()
    staging_tmp = os.path.join(input_methods_dir, f".Yiwei.app.staging.{pid}")
    old_tmp = os.path.join(input_methods_dir, f".Yiwei.app.old.{pid}")
    for tmp_path in (staging_tmp, old_tmp):
        if os.path.exists(tmp_path):
            shutil.rmtree(tmp_path)

    run_cmd(["cp", "-a", out_app, staging_tmp])
    had_old = os.path.exists(dest_app)
    try:
        if had_old:
            os.rename(dest_app, old_tmp)
        os.rename(staging_tmp, dest_app)
    except Exception:
        if had_old and os.path.exists(old_tmp) and (not os.path.exists(dest_app)):
            os.rename(old_tmp, dest_app)
        if os.path.exists(staging_tmp):
            shutil.rmtree(staging_tmp, ignore_errors=True)
        raise

    if os.path.exists(old_tmp):
        shutil.rmtree(old_tmp, ignore_errors=True)

    # 二次兜底：若替换瞬间有旧进程被系统拉起指向 .Yiwei.app.old.*，立即清除并删净残留目录
    old_pat = os.path.join(input_methods_dir, ".Yiwei.app.old.")
    res = subprocess.run(["pgrep", "-f", old_pat], capture_output=True, check=False)
    if res.returncode == 0 and res.stdout.strip():
        subprocess.run(["pkill", "-KILL", "-f", old_pat], check=False)
        time.sleep(0.15)
    cleanup_stale_ime_dirs(input_methods_dir)

    if verify_signed:
        run_cmd(["codesign", "--verify", "--deep", "--strict", dest_app], capture=True)
    print(f"PASS  atomically installed IME bundle -> {dest_app}")
    return dest_app


def install_user_tools_bundle(out_app: str, verify_signed: bool) -> str:
    apps_dir = os.path.realpath(os.path.expanduser("~/Applications"))
    os.makedirs(apps_dir, exist_ok=True)
    dest_app = os.path.join(apps_dir, "YiweiTools.app")

    pid = os.getpid()
    staging_tmp = os.path.join(apps_dir, f".YiweiTools.app.staging.{pid}")
    old_tmp = os.path.join(apps_dir, f".YiweiTools.app.old.{pid}")
    for tmp_path in (staging_tmp, old_tmp):
        if os.path.exists(tmp_path):
            shutil.rmtree(tmp_path)

    run_cmd(["cp", "-a", out_app, staging_tmp])
    had_old = os.path.exists(dest_app)
    try:
        if had_old:
            os.rename(dest_app, old_tmp)
        os.rename(staging_tmp, dest_app)
    except Exception:
        if had_old and os.path.exists(old_tmp) and (not os.path.exists(dest_app)):
            os.rename(old_tmp, dest_app)
        if os.path.exists(staging_tmp):
            shutil.rmtree(staging_tmp, ignore_errors=True)
        raise

    if os.path.exists(old_tmp):
        shutil.rmtree(old_tmp, ignore_errors=True)

    if verify_signed:
        run_cmd(["codesign", "--verify", "--deep", "--strict", dest_app], capture=True)
    print(f"PASS  atomically installed Tools bundle -> {dest_app}")
    return dest_app


def main(argv: list[str] | None = None) -> int:
    repo_default = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
    parser = argparse.ArgumentParser(description="Stage, sign and install self-contained Yiwei.app")
    parser.add_argument("--repo-root", default=repo_default, help="Yiwei_C repository root")
    parser.add_argument(
        "--build-dir", default=None, help="CMake build directory (default: <repo-root>/build)"
    )
    parser.add_argument(
        "--target",
        choices=("all", "ime", "tools"),
        default="all",
        help="Which app bundle(s) to stage/sign/install (default: all)",
    )
    parser.add_argument(
        "--out-app",
        default=None,
        help="Output staged Yiwei.app path (default: <build-dir>/dist/Yiwei.app)",
    )
    parser.add_argument(
        "--out-tools-app",
        default=None,
        help="Output staged YiweiTools.app path (default: <build-dir>/dist/YiweiTools.app)",
    )
    parser.add_argument(
        "--rime-root",
        default=None,
        help="Optional librime dist root (auto-probes YW_RIME_ROOT / CMakeCache.txt / Homebrew)",
    )
    parser.add_argument(
        "--sherpa-root",
        default=None,
        help="Optional sherpa-onnx SDK root (auto-probes YW_SHERPA_ROOT / CMakeCache.txt)",
    )
    parser.add_argument(
        "--sign",
        default=None,
        help="codesign identity (e.g. '-' for ad-hoc signing; runs --verify --deep --strict)",
    )
    parser.add_argument(
        "--timestamp",
        action="store_true",
        help="Request Apple online secure timestamp during Developer ID signing (for notarized releases)",
    )
    parser.add_argument(
        "--hardened-runtime",
        action="store_true",
        help="Enable Hardened Runtime (--options runtime); auto-enabled when formal signing uses --timestamp",
    )
    parser.add_argument(
        "--entitlements",
        default=None,
        help="Entitlements plist path for Yiwei.app and yiwei_d (auto-probes packaging/mac/entitlements-ime.plist under Hardened Runtime)",
    )
    parser.add_argument(
        "--tools-entitlements",
        default=None,
        help="Entitlements plist path for YiweiTools.app and its helpers (auto-probes packaging/mac/entitlements-tools.plist under Hardened Runtime)",
    )
    parser.add_argument(
        "--install-user",
        action="store_true",
        help="Atomically replace ~/Library/Input Methods/Yiwei.app",
    )
    parser.add_argument(
        "--backup-dir",
        default=None,
        help="Directory outside ~/Library/Input Methods to cp -a backup legacy Yiwei.app before install",
    )
    args = parser.parse_args(argv)
    if args.install_user and args.sign is None:
        args.sign = detect_default_signing_identity()
        if args.sign != "-":
            print(
                "INFO  --install-user without --sign: auto-selected signing identity "
                f"'{redact_identity(args.sign)}'"
            )
        else:
            print(
                "INFO  --install-user without --sign: no formal codesigning identity found, "
                "falling back to ad-hoc ('-')"
            )

    repo_root = os.path.abspath(args.repo_root)
    build_dir = os.path.abspath(args.build_dir or os.path.join(repo_root, "build"))
    out_app = os.path.abspath(args.out_app or os.path.join(build_dir, "dist", "Yiwei.app"))
    out_tools_app = os.path.abspath(
        args.out_tools_app or os.path.join(build_dir, "dist", "YiweiTools.app")
    )

    ime_entitlements = os.path.abspath(args.entitlements) if args.entitlements else None
    tools_entitlements = os.path.abspath(args.tools_entitlements) if args.tools_entitlements else None
    if args.sign is not None and should_enable_hardened_runtime(
        args.sign, args.timestamp, args.hardened_runtime
    ):
        if ime_entitlements is None:
            default_ime_ent = os.path.join(repo_root, "packaging", "mac", "entitlements-ime.plist")
            if os.path.isfile(default_ime_ent):
                ime_entitlements = default_ime_ent
        if tools_entitlements is None:
            default_tools_ent = os.path.join(repo_root, "packaging", "mac", "entitlements-tools.plist")
            if os.path.isfile(default_tools_ent):
                tools_entitlements = default_tools_ent

    if args.target in ("all", "ime"):
        stage_app(
            repo_root,
            build_dir,
            out_app,
            sherpa_root=args.sherpa_root,
            rime_root=args.rime_root,
        )
        if args.sign is not None:
            sign_bundle(
                out_app,
                args.sign,
                use_timestamp=args.timestamp,
                hardened_runtime=args.hardened_runtime,
                entitlements=ime_entitlements,
            )
        if args.install_user:
            install_user_bundle(out_app, args.backup_dir, verify_signed=(args.sign is not None))

    if args.target in ("all", "tools"):
        stage_tools_app(repo_root, build_dir, out_tools_app)
        if args.sign is not None:
            sign_tools_bundle(
                out_tools_app,
                args.sign,
                use_timestamp=args.timestamp,
                hardened_runtime=args.hardened_runtime,
                entitlements=tools_entitlements,
            )
        if args.install_user:
            install_user_tools_bundle(out_tools_app, verify_signed=(args.sign is not None))
    return 0


if __name__ == "__main__":
    sys.exit(main())
