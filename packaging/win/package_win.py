#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# SPDX-License-Identifier: Apache-2.0
"""
Yiwei Windows x64 formal release packager (pure Python 3 stdlib + NSIS).

Builds:
  - Yiwei-<ver>-Win64-Setup.exe            (NSIS MUI2 transactional installer)
  - Yiwei-<ver>-Win64-Setup.exe.sha256.json (sanitized provenance report)
  - Yiwei-<ver>-Win64-Portable.zip         (optional, via --with-portable)

Security and hygiene invariants:
  - Never reads dirty dist_win directories; stages strictly from CMake build
    outputs and explicit SDK whitelists.
  - Parses PE32/PE32+ import tables and embedded RT_MANIFEST in pure Python.
  - Hard-blocks uiAccess="true" without verified non-dev Authenticode
    signature (PACK_E_UIACCESS_UNSIGNED).
  - Bundles only the 3 Apache-2.0 compact Rime files; rejects model weights,
    certificate/key artifacts, PDBs, and unused sherpa-onnx-cxx-api.dll.
  - Never prints or logs signing credentials or local user paths.
"""
from __future__ import annotations

import argparse
import glob
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
import zipfile
from dataclasses import dataclass, field
from pathlib import Path
from typing import Iterable

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent.parent

MACHINE_AMD64 = 0x8664
MACHINE_NAMES = {
    0x014C: "x86",
    0x8664: "x64",
    0xAA64: "arm64",
}

CORE_BINARIES: tuple[tuple[str, tuple[str, ...]], ...] = (
    ("yiwei_d.exe", ("src", ".")),
    ("yiwei_tray.exe", ("shell/win", ".")),
    ("yiwei_tsf.dll", ("shell/win", ".")),
    ("yiwei_share_d.exe", ("src", ".")),
    ("yiwei_capture.exe", ("src", "shell/win", ".")),
)

ALLOWED_RIME_FILES: tuple[str, ...] = (
    "default.yaml",
    "yiwei.dict.yaml",
    "yiwei.schema.yaml",
)

VC_CRT_DLLS: tuple[str, ...] = (
    "vcruntime140.dll",
    "vcruntime140_1.dll",
    "msvcp140.dll",
    "msvcp140_1.dll",
)

TSF_FORBIDDEN_CRT_IMPORTS = frozenset(
    (
        "vcruntime140.dll",
        "vcruntime140_1.dll",
        "msvcp140.dll",
        "msvcp140_1.dll",
        "vcruntime140d.dll",
        "msvcp140d.dll",
    )
)

REQUIRED_ROOT_DOCS: tuple[str, ...] = ("LICENSE", "NOTICE")
OPTIONAL_ROOT_DOCS: tuple[str, ...] = ("README.md", "PRIVACY.md")

FORBIDDEN_STAGE_EXTS = frozenset(
    (
        ".cer",
        ".pfx",
        ".p12",
        ".pem",
        ".key",
        ".sk",
        ".jks",
        ".keystore",
        ".mobileprovision",
        ".env",
        ".onnx",
        ".gguf",
        ".pt",
        ".pth",
        ".pkl",
        ".pickle",
        ".ckpt",
        ".pdb",
    )
)

FORBIDDEN_STAGE_NAMES = frozenset(
    (
        "yiwei_ext.dict.yaml",
        "pinyin_simp.dict.yaml",
        "sherpa-onnx-cxx-api.dll",
        "local.env",
        ".env",
        "install_yiwei_win.bat",
        "uninstall_yiwei_win.bat",
        "update_win_latest.ps1",
    )
)

DEV_CERT_MARKER = "Yiwei Local Dev Code Signing"


class PackageError(RuntimeError):
    def __init__(self, code: str, message: str) -> None:
        super().__init__(f"{code}: {message}")
        self.code = code
        self.message = message


@dataclass
class PEInfo:
    path: Path
    machine: int
    arch: str
    is_pe64: bool
    imports: list[str] = field(default_factory=list)
    manifest_xml: str | None = None
    execution_level: str | None = None
    ui_access: bool | None = None
    has_authenticode: bool = False
    has_dev_cert_marker: bool = False


def sha256_file(path: Path, upper: bool = False) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fp:
        for chunk in iter(lambda: fp.read(65536), b""):
            h.update(chunk)
    digest = h.hexdigest()
    return digest.upper() if upper else digest.lower()


def _rva_to_offset(
    rva: int,
    sections: list[tuple[int, int, int, int]],
    file_size: int,
) -> int | None:
    if rva <= 0:
        return None
    for vaddr, vsize, raw_ptr, raw_size in sections:
        span = max(vsize, raw_size)
        if vaddr <= rva < vaddr + span:
            delta = rva - vaddr
            if delta >= raw_size:
                return None
            off = raw_ptr + delta
            if 0 <= off < file_size:
                return off
    return None


def _read_cstr(data: bytes, offset: int, limit: int = 260) -> str:
    end = data.find(b"\x00", offset, min(len(data), offset + limit))
    if end < 0:
        return ""
    return data[offset:end].decode("ascii", errors="replace")


def _parse_manifest_attrs(xml_text: str) -> tuple[str | None, bool | None]:
    cleaned = xml_text.lstrip("\ufeff").strip()
    if not cleaned:
        return None, None
    try:
        root = ET.fromstring(cleaned)
        for elem in root.iter():
            tag = elem.tag.split("}", 1)[-1]
            if tag == "requestedExecutionLevel":
                level = elem.attrib.get("level")
                raw_ui = elem.attrib.get("uiAccess")
                ui_val: bool | None = None
                if raw_ui is not None:
                    ui_val = raw_ui.strip().lower() == "true"
                return level, ui_val
    except ET.ParseError:
        pass

    # Regex fallback for malformed/namespaced manifests
    m_lvl = re.search(r'\blevel\s*=\s*["\']([^"\']+)["\']', cleaned, re.I)
    m_ui = re.search(r'\buiAccess\s*=\s*["\'](true|false)["\']', cleaned, re.I)
    level = m_lvl.group(1) if m_lvl else None
    ui_val = (m_ui.group(1).lower() == "true") if m_ui else None
    return level, ui_val


def _extract_rt_manifest(
    data: bytes,
    res_rva: int,
    sections: list[tuple[int, int, int, int]],
) -> str | None:
    res_base = _rva_to_offset(res_rva, sections, len(data))
    if res_base is None:
        return None

    def iter_dir(dir_off: int) -> list[tuple[int, int]]:
        if dir_off < 0 or dir_off + 16 > len(data):
            return []
        _, _, _, _, n_named, n_id = struct.unpack_from("<IIHHHH", data, dir_off)
        total = n_named + n_id
        entries: list[tuple[int, int]] = []
        pos = dir_off + 16
        for _ in range(total):
            if pos + 8 > len(data):
                break
            name_or_id, off_to_data = struct.unpack_from("<II", data, pos)
            entries.append((name_or_id, off_to_data))
            pos += 8
        return entries

    # Level 1: Resource Type == 24 (RT_MANIFEST)
    for type_id, type_off in iter_dir(res_base):
        if (type_id & 0x80000000) != 0 or type_id != 24:
            continue
        if (type_off & 0x80000000) == 0:
            continue
        # Level 2: Resource Name/ID (prefer ID 1, accept first manifest entry)
        name_entries = iter_dir(res_base + (type_off & 0x7FFFFFFF))
        name_entries.sort(key=lambda item: (0 if item[0] == 1 else 1, item[0]))
        for _, name_off in name_entries:
            if (name_off & 0x80000000) == 0:
                continue
            # Level 3: Language -> IMAGE_RESOURCE_DATA_ENTRY
            for _, lang_off in iter_dir(res_base + (name_off & 0x7FFFFFFF)):
                if (lang_off & 0x80000000) != 0:
                    continue
                entry_off = res_base + lang_off
                if entry_off + 16 > len(data):
                    continue
                data_rva, data_size, _, _ = struct.unpack_from("<IIII", data, entry_off)
                raw_off = _rva_to_offset(data_rva, sections, len(data))
                if raw_off is None or raw_off + data_size > len(data):
                    continue
                raw_bytes = data[raw_off : raw_off + data_size]
                return raw_bytes.decode("utf-8", errors="replace")
    return None


def inspect_pe(path: Path) -> PEInfo:
    data = path.read_bytes()
    if len(data) < 0x40 or data[:2] != b"MZ":
        raise PackageError("PACK_E_INVALID_PE", f"{path.name} is not a valid PE file (missing MZ)")
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    if e_lfanew + 24 > len(data) or data[e_lfanew : e_lfanew + 4] != b"PE\x00\x00":
        raise PackageError("PACK_E_INVALID_PE", f"{path.name} is not a valid PE file (missing PE header)")

    machine, num_sections, _, _, _, opt_size, _ = struct.unpack_from(
        "<HHIIIHH", data, e_lfanew + 4
    )
    opt_off = e_lfanew + 24
    if opt_off + opt_size > len(data) or opt_size < 24:
        raise PackageError("PACK_E_INVALID_PE", f"{path.name} has truncated optional header")

    magic = struct.unpack_from("<H", data, opt_off)[0]
    if magic == 0x010B:
        is_pe64 = False
        dd_count_off = opt_off + 92
        dd_off = opt_off + 96
    elif magic == 0x020B:
        is_pe64 = True
        dd_count_off = opt_off + 108
        dd_off = opt_off + 112
    else:
        raise PackageError("PACK_E_INVALID_PE", f"{path.name} has unknown PE optional magic 0x{magic:04x}")

    num_rvas = struct.unpack_from("<I", data, dd_count_off)[0] if dd_count_off + 4 <= opt_off + opt_size else 0

    def get_dd(index: int) -> tuple[int, int]:
        pos = dd_off + index * 8
        if index >= num_rvas or pos + 8 > opt_off + opt_size:
            return 0, 0
        return struct.unpack_from("<II", data, pos)

    sec_off = opt_off + opt_size
    sections: list[tuple[int, int, int, int]] = []
    for i in range(num_sections):
        pos = sec_off + i * 40
        if pos + 40 > len(data):
            break
        vsize, vaddr, raw_size, raw_ptr = struct.unpack_from("<IIII", data, pos + 8)
        sections.append((vaddr, vsize, raw_ptr, raw_size))

    # Import Table (DataDirectory[1])
    imports_set: dict[str, str] = {}
    imp_rva, _ = get_dd(1)
    imp_off = _rva_to_offset(imp_rva, sections, len(data))
    if imp_off is not None:
        pos = imp_off
        while pos + 20 <= len(data):
            oft, tds, fwd, name_rva, ft = struct.unpack_from("<IIIII", data, pos)
            if oft == 0 and tds == 0 and fwd == 0 and name_rva == 0 and ft == 0:
                break
            name_off = _rva_to_offset(name_rva, sections, len(data))
            if name_off is not None:
                dll = _read_cstr(data, name_off)
                if dll:
                    imports_set.setdefault(dll.lower(), dll)
            pos += 20

    # Delay Import Table (DataDirectory[13])
    dimp_rva, _ = get_dd(13)
    dimp_off = _rva_to_offset(dimp_rva, sections, len(data))
    if dimp_off is not None:
        pos = dimp_off
        while pos + 32 <= len(data):
            attrs, dll_rva, _, _, _, _, _, _ = struct.unpack_from("<IIIIIIII", data, pos)
            if attrs == 0 and dll_rva == 0:
                break
            if (attrs & 1) != 0:
                name_off = _rva_to_offset(dll_rva, sections, len(data))
                if name_off is not None:
                    dll = _read_cstr(data, name_off)
                    if dll:
                        imports_set.setdefault(dll.lower(), dll)
            pos += 32

    # Resource Table (DataDirectory[2]) -> RT_MANIFEST
    res_rva, _ = get_dd(2)
    manifest_xml = _extract_rt_manifest(data, res_rva, sections) if res_rva else None
    exec_level, ui_access = _parse_manifest_attrs(manifest_xml) if manifest_xml else (None, None)

    # Certificate Table (DataDirectory[4]): uses raw file offset, not RVA
    cert_off, cert_size = get_dd(4)
    has_authenticode = cert_off > 0 and cert_size > 0 and (cert_off + cert_size <= len(data))
    has_dev_marker = False
    if has_authenticode:
        cert_blob = data[cert_off : cert_off + cert_size]
        marker_ascii = DEV_CERT_MARKER.encode("ascii")
        marker_utf16 = DEV_CERT_MARKER.encode("utf-16le")
        has_dev_marker = (marker_ascii in cert_blob) or (marker_utf16 in cert_blob)

    return PEInfo(
        path=path,
        machine=machine,
        arch=MACHINE_NAMES.get(machine, f"0x{machine:04x}"),
        is_pe64=is_pe64,
        imports=[imports_set[k] for k in sorted(imports_set)],
        manifest_xml=manifest_xml,
        execution_level=exec_level,
        ui_access=ui_access,
        has_authenticode=has_authenticode,
        has_dev_cert_marker=has_dev_marker,
    )


def parse_cmake_version(repo_root: Path) -> str:
    cmake_file = repo_root / "CMakeLists.txt"
    text = cmake_file.read_text(encoding="utf-8")
    m = re.search(r"project\s*\(\s*Yiwei_C\b[^)]*\bVERSION\s+([0-9]+\.[0-9]+\.[0-9]+)", text, re.S)
    if not m:
        raise PackageError("PACK_E_VERSION", "Failed to parse project(Yiwei_C VERSION X.Y.Z) from CMakeLists.txt")
    return m.group(1)


def parse_cmake_cache_var(build_dir: Path, var_name: str) -> str:
    cache = build_dir / "CMakeCache.txt"
    if not cache.is_file():
        return ""
    prefix = f"{var_name}:"
    for line in cache.read_text(encoding="utf-8", errors="ignore").splitlines():
        if line.startswith(prefix) and "=" in line:
            return line.split("=", 1)[1].strip()
    return ""


def find_built_binary(build_dir: Path, config: str, filename: str, subdirs: Iterable[str]) -> Path:
    candidates: list[Path] = []
    for sub in subdirs:
        base = build_dir if sub == "." else build_dir / sub
        candidates.append(base / config / filename)
        candidates.append(base / filename)
    for cand in candidates:
        if cand.is_file():
            return cand
    searched = ", ".join(str(p.relative_to(build_dir)) for p in candidates)
    raise PackageError("PACK_E_MISSING_BINARY", f"Required binary '{filename}' not found under build-dir ({searched})")


def find_sdk_dll(root: Path | None, dll_name: str, extra_dirs: Iterable[Path] = ()) -> Path | None:
    candidates: list[Path] = []
    if root is not None:
        for rel in ("bin", "lib", "."):
            candidates.append(root / rel / dll_name)
    for extra in extra_dirs:
        candidates.append(extra / dll_name)
    for cand in candidates:
        if cand.is_file():
            return cand
    return None


def probe_vc_redist_dir(explicit: str) -> Path | None:
    if explicit:
        p = Path(explicit)
        if not p.is_dir():
            raise PackageError("PACK_E_VC_CRT", f"Specified --vc-redist-dir does not exist: {explicit}")
        return p

    candidates: list[Path] = []
    env_redist = os.environ.get("VCToolsRedistDir", "").strip()
    if env_redist:
        for crt in ("Microsoft.VC143.CRT", "Microsoft.VC142.CRT"):
            candidates.append(Path(env_redist) / "x64" / crt)

    if os.name == "nt":
        vs_roots = [
            r"C:\Program Files\Microsoft Visual Studio\2022",
            r"C:\Program Files (x86)\Microsoft Visual Studio\2022",
            r"C:\Program Files\Microsoft Visual Studio\2019",
            r"C:\Program Files (x86)\Microsoft Visual Studio\2019",
        ]
        for vs_root in vs_roots:
            for edition in ("Enterprise", "Professional", "Community", "BuildTools"):
                pattern = os.path.join(vs_root, edition, "VC", "Redist", "MSVC", "*", "x64", "Microsoft.VC14*.CRT")
                for hit in sorted(glob.glob(pattern), reverse=True):
                    candidates.append(Path(hit))

    for cand in candidates:
        if cand.is_dir() and all((cand / dll).is_file() for dll in VC_CRT_DLLS):
            return cand
    return None


def probe_makensis(explicit: str) -> Path | None:
    if explicit:
        p = Path(explicit)
        if p.is_file():
            return p
        raise PackageError("PACK_E_MAKENSIS", f"Specified --makensis not found: {explicit}")

    env_bin = os.environ.get("MAKENSIS_BIN", "").strip()
    if env_bin and Path(env_bin).is_file():
        return Path(env_bin)

    for std in (
        Path(r"C:\Program Files (x86)\NSIS\makensis.exe"),
        Path(r"C:\Program Files\NSIS\makensis.exe"),
    ):
        if std.is_file():
            return std

    found = shutil.which("makensis") or shutil.which("makensis.exe")
    return Path(found) if found else None


def probe_signtool(explicit: str) -> Path | None:
    if explicit:
        p = Path(explicit)
        if p.is_file():
            return p
        raise PackageError("PACK_E_SIGNTOOL", f"Specified --signtool not found: {explicit}")

    found = shutil.which("signtool.exe") or shutil.which("signtool")
    if found:
        return Path(found)

    if os.name == "nt":
        roots = [
            os.environ.get("WindowsSdkDir", ""),
            r"C:\Program Files (x86)\Windows Kits\10\bin",
            r"C:\Program Files\Windows Kits\10\bin",
        ]
        for root in roots:
            if not root:
                continue
            base = os.path.join(root, "bin") if os.path.isdir(os.path.join(root, "bin")) else root
            hits = sorted(glob.glob(os.path.join(base, "*", "x64", "signtool.exe")), reverse=True)
            if hits:
                return Path(hits[0])
    return None


def verify_trusted_authenticode(target: Path, signtool: Path | None) -> None:
    """Verify target carries a Windows-trusted non-dev Authenticode signature."""
    pe = inspect_pe(target)
    if not pe.has_authenticode:
        raise PackageError("PACK_E_UIACCESS_UNSIGNED", f"{target.name} has no Authenticode signature")
    if pe.has_dev_cert_marker:
        raise PackageError(
            "PACK_E_UIACCESS_UNSIGNED",
            f"{target.name} is signed with forbidden dev certificate '{DEV_CERT_MARKER}'",
        )
    if os.name != "nt":
        raise PackageError(
            "PACK_E_UIACCESS_UNSIGNED",
            f"Cannot verify Windows trusted Authenticode chain for {target.name} on non-Windows host",
        )
    if signtool is None:
        raise PackageError("PACK_E_UIACCESS_UNSIGNED", "signtool.exe is required to verify Authenticode trust chain")

    res = subprocess.run(
        [str(signtool), "verify", "/pa", "/v", str(target)],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    combined = (res.stdout or "") + "\n" + (res.stderr or "")
    if res.returncode != 0:
        raise PackageError(
            "PACK_E_UIACCESS_UNSIGNED",
            f"signtool verify /pa failed for {target.name} (exit {res.returncode})",
        )
    if DEV_CERT_MARKER.lower() in combined.lower():
        raise PackageError(
            "PACK_E_UIACCESS_UNSIGNED",
            f"{target.name} signer chain contains forbidden dev certificate '{DEV_CERT_MARKER}'",
        )


def sign_binary(
    target: Path,
    sign_mode: str,
    cert_thumbprint: str,
    pfx_path: str,
    timestamp_url: str,
    signtool: Path | None,
    description: str,
) -> None:
    if sign_mode == "none":
        return
    if os.name != "nt" or signtool is None:
        raise PackageError("PACK_E_SIGNTOOL", f"--sign-mode {sign_mode} requires Windows SDK signtool.exe")

    cmd: list[str] = [str(signtool), "sign", "/fd", "SHA256", "/d", description]
    if sign_mode == "thumbprint":
        clean_thumb = re.sub(r"\s+", "", cert_thumbprint).upper()
        if not clean_thumb:
            raise PackageError("PACK_E_SIGN_ARGS", "--sign-mode thumbprint requires --cert-thumbprint")
        cmd.extend(["/sha1", clean_thumb])
    elif sign_mode == "pfx":
        if not pfx_path or not Path(pfx_path).is_file():
            raise PackageError("PACK_E_SIGN_ARGS", "--sign-mode pfx requires an existing --pfx-path")
        cmd.extend(["/f", str(Path(pfx_path).resolve())])
        # Read password strictly from environment; never print or include in error text.
        pwd = os.environ.get("YW_SIGN_PFX_PASSWORD", "")
        if pwd:
            cmd.extend(["/p", pwd])
    else:
        raise PackageError("PACK_E_SIGN_ARGS", f"Unsupported sign mode: {sign_mode}")

    if timestamp_url:
        cmd.extend(["/tr", timestamp_url, "/td", "SHA256"])
    cmd.append(str(target))

    res = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if res.returncode != 0:
        raise PackageError(
            "PACK_E_SIGN_FAILED",
            f"signtool failed for {target.name} (mode={sign_mode}, exit={res.returncode})",
        )
    print(f"[sign] signed {target.name} (mode={sign_mode})")


def audit_staged_tree(stage_dir: Path) -> None:
    """Enforce zero-leak, zero-forbidden-extension, and 3-file Rime whitelist on stage_dir."""
    violations: list[str] = []
    rime_files: list[str] = []

    for dirpath, _, filenames in os.walk(stage_dir):
        for fname in sorted(filenames):
            full = Path(dirpath) / fname
            rel = full.relative_to(stage_dir).as_posix()
            low_name = fname.lower()
            ext = full.suffix.lower()

            if ext in FORBIDDEN_STAGE_EXTS:
                violations.append(f"forbidden extension: {rel}")
            if low_name in FORBIDDEN_STAGE_NAMES:
                violations.append(f"forbidden filename: {rel}")
            if ".old." in low_name:
                violations.append(f"forbidden stale backup file: {rel}")
            if rel.startswith("models/"):
                violations.append(f"forbidden model weights directory: {rel}")
            if rel.startswith("data/rime/"):
                rime_files.append(rel.split("/", 2)[-1])

    if sorted(rime_files) != sorted(ALLOWED_RIME_FILES):
        violations.append(
            f"data/rime/ mismatch: expected {sorted(ALLOWED_RIME_FILES)}, got {sorted(rime_files)}"
        )

    if violations:
        raise PackageError("PACK_E_STAGE_AUDIT", "; ".join(violations))


def write_release_manifest(
    stage_dir: Path,
    version: str,
    vc_crt_bundled: bool,
    sherpa_bundled: bool,
) -> list[dict[str, object]]:
    artifacts: list[dict[str, object]] = []
    for path in sorted(stage_dir.rglob("*")):
        if not path.is_file():
            continue
        rel = path.relative_to(stage_dir).as_posix()
        if rel == "release-manifest.json":
            continue
        artifacts.append(
            {
                "path": rel,
                "size": path.stat().st_size,
                "sha256": sha256_file(path, upper=True),
            }
        )

    manifest = {
        "schemaVersion": 1,
        "product": "Yiwei",
        "productVersion": version,
        "target": "win32-x64",
        "vcCrtBundled": vc_crt_bundled,
        "sherpaBundled": sherpa_bundled,
        "artifacts": artifacts,
    }
    (stage_dir / "release-manifest.json").write_text(
        json.dumps(manifest, indent=2, ensure_ascii=False) + "\n",
        encoding="utf-8",
    )
    return artifacts


def build_portable_zip(stage_dir: Path, out_zip: Path, version: str) -> None:
    prefix = f"Yiwei-{version}-Win64"
    readme_text = (
        f"Yiwei {version} (Win64 Portable)\n"
        "=====================================\n\n"
        "说明：\n"
        "1. 便携版不会自动向系统注册 Windows TSF 输入法（yiwei_tsf.dll）。\n"
        "2. 如需完整安装并启用系统输入法（推荐），请直接下载运行官方安装程序：\n"
        f"   Yiwei-{version}-Win64-Setup.exe\n"
        "3. 若您确需在便携目录手工启用 TSF 输入法，请以管理员身份运行命令提示符并执行：\n"
        "   icacls . /grant \"*S-1-15-2-1:(OI)(CI)(RX)\"\n"
        "   regsvr32 yiwei_tsf.dll\n"
        "   随后直接运行 yiwei_tray.exe（普通用户权限即可）。\n"
        "   卸载手工注册：regsvr32 /u yiwei_tsf.dll\n\n"
        "Note (English):\n"
        "The portable ZIP does not register the Windows TSF IME automatically.\n"
        f"For standard installation, use Yiwei-{version}-Win64-Setup.exe.\n"
        "To register manually as Administrator: regsvr32 yiwei_tsf.dll\n"
    ).encode("utf-8")

    fixed_dt = (2026, 1, 1, 0, 0, 0)
    out_zip.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(out_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        for path in sorted(stage_dir.rglob("*")):
            if not path.is_file():
                continue
            rel = path.relative_to(stage_dir).as_posix()
            zi = zipfile.ZipInfo(f"{prefix}/{rel}", date_time=fixed_dt)
            zi.compress_type = zipfile.ZIP_DEFLATED
            zi.external_attr = 0o644 << 16
            zf.writestr(zi, path.read_bytes())

        zi_readme = zipfile.ZipInfo(f"{prefix}/README-Portable.txt", date_time=fixed_dt)
        zi_readme.compress_type = zipfile.ZIP_DEFLATED
        zi_readme.external_attr = 0o644 << 16
        zf.writestr(zi_readme, readme_text)


def run_external_audit(
    artifact_path: Path,
    stage_dir: Path | None,
    require_authenticode: bool = False,
) -> None:
    audit_script = REPO_ROOT / "packaging" / "audit_artifact.py"
    if not audit_script.is_file():
        print("[audit] packaging/audit_artifact.py not present; built-in stage audit passed.")
        return

    help_res = subprocess.run(
        [sys.executable, str(audit_script), "--help"],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    help_text = (help_res.stdout or "") + "\n" + (help_res.stderr or "")
    cmd = [sys.executable, str(audit_script), str(artifact_path)]
    if stage_dir is not None and stage_dir != artifact_path and "--stage-dir" in help_text:
        cmd.extend(["--stage-dir", str(stage_dir)])
    elif stage_dir is not None and stage_dir != artifact_path and "--manifest" in help_text:
        manifest_path = stage_dir / "release-manifest.json"
        if manifest_path.is_file():
            cmd.extend(["--manifest", str(manifest_path)])
    if require_authenticode and "--require-authenticode" in help_text:
        cmd.append("--require-authenticode")

    print(f"[audit] running packaging/audit_artifact.py on {artifact_path.name}...")
    res = subprocess.run(cmd)
    if res.returncode != 0:
        raise PackageError("PACK_E_AUDIT_FAILED", f"audit_artifact.py rejected {artifact_path.name} (exit {res.returncode})")


def build_arg_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(description="Yiwei Windows x64 NSIS release packager")
    p.add_argument("--build-dir", required=True, help="CMake build directory (must not be dist_win)")
    p.add_argument("--config", default="Release", help="CMake configuration subdirectory (default: Release)")
    p.add_argument("--rime-root", default="", help="librime dist root (bin/ or lib/ containing rime.dll)")
    p.add_argument("--sherpa-root", default="", help="sherpa-onnx SDK root (lib/ or bin/)")
    p.add_argument("--vc-redist-dir", default="", help="Path to VS x64 Microsoft.VC143.CRT directory")
    p.add_argument("--no-vc-crt", action="store_true", help="Do not bundle app-local VC CRT DLLs")
    p.add_argument("--out-dir", default="", help="Output directory (default: <build-dir>/release)")
    p.add_argument("--with-portable", action="store_true", help="Also generate Yiwei-<ver>-Win64-Portable.zip")
    p.add_argument("--sign-mode", choices=("none", "thumbprint", "pfx"), default="none", help="Authenticode signing mode")
    p.add_argument("--cert-thumbprint", default="", help="Certificate SHA-1 thumbprint (for --sign-mode thumbprint)")
    p.add_argument("--pfx-path", default="", help="External PKCS#12 file path (for --sign-mode pfx)")
    p.add_argument("--timestamp-url", default="", help="RFC3161 timestamp server URL")
    p.add_argument(
        "--require-authenticode",
        action="store_true",
        help="Require trusted non-dev Authenticode signature (mandatory when uiAccess=true)",
    )
    p.add_argument("--makensis", default="", help="Explicit path to makensis.exe")
    p.add_argument("--signtool", default="", help="Explicit path to signtool.exe")
    p.add_argument("--version", default="", help="Override version (default: parsed from root CMakeLists.txt)")
    p.add_argument(
        "--allow-dynamic-tsf-crt",
        action="store_true",
        help="Warn instead of failing if yiwei_tsf.dll imports dynamic VC CRT DLLs",
    )
    p.add_argument("--dry-run", action="store_true", help="Run full staging and PE audit without invoking makensis")
    return p


def main(argv: list[str] | None = None) -> int:
    args = build_arg_parser().parse_args(argv)
    build_dir = Path(args.build_dir).resolve()

    if not build_dir.is_dir():
        raise PackageError("PACK_E_BUILD_DIR", f"Build directory does not exist: {build_dir}")
    if build_dir.name.lower() == "dist_win":
        raise PackageError(
            "PACK_E_DIRTY_BUILD_DIR",
            "Refusing to read dirty 'dist_win' directory; pass clean CMake --build-dir",
        )

    version = args.version.strip() or parse_cmake_version(REPO_ROOT)
    if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", version):
        raise PackageError("PACK_E_VERSION", f"Invalid semantic version: {version}")

    out_dir = Path(args.out_dir).resolve() if args.out_dir else (build_dir / "release")
    rime_root_str = (
        args.rime_root.strip()
        or os.environ.get("YW_RIME_ROOT", "").strip()
        or parse_cmake_cache_var(build_dir, "YW_RIME_ROOT")
    )
    rime_root = Path(rime_root_str).resolve() if rime_root_str else (REPO_ROOT / "public" / "third" / "librime" / "dist")
    if not rime_root.is_dir():
        rime_root = None  # type: ignore[assignment]

    sherpa_root_str = (
        args.sherpa_root.strip()
        or os.environ.get("YW_SHERPA_ROOT", "").strip()
        or parse_cmake_cache_var(build_dir, "YW_SHERPA_ROOT")
    )
    sherpa_root = Path(sherpa_root_str).resolve() if sherpa_root_str else (REPO_ROOT / "public" / "third" / "sherpa-onnx")
    if not sherpa_root.is_dir():
        sherpa_root = None  # type: ignore[assignment]

    signtool = probe_signtool(args.signtool)
    makensis = probe_makensis(args.makensis)

    print(f"[pack] Yiwei Win64 packager v{version} (config={args.config}, dry_run={args.dry_run})")

    # 1. Discover and inspect all 5 core PE binaries
    core_paths: dict[str, Path] = {}
    core_pe: dict[str, PEInfo] = {}
    for fname, subdirs in CORE_BINARIES:
        bin_path = find_built_binary(build_dir, args.config, fname, subdirs)
        pe = inspect_pe(bin_path)
        if pe.machine != MACHINE_AMD64 or not pe.is_pe64:
            raise PackageError(
                "PACK_E_WRONG_ARCH",
                f"{fname} must be PE32+ x64 (0x8664), got arch={pe.arch} pe64={pe.is_pe64}",
            )
        core_paths[fname] = bin_path
        core_pe[fname] = pe
        print(f"[pe]   {fname}: arch={pe.arch} imports={len(pe.imports)} authenticode={pe.has_authenticode}")

    # 2. Hard check yiwei_tray.exe embedded RT_MANIFEST (anti-740 / uiAccess gate)
    tray_pe = core_pe["yiwei_tray.exe"]
    if tray_pe.manifest_xml is None:
        raise PackageError("PACK_E_MISSING_MANIFEST", "yiwei_tray.exe has no embedded RT_MANIFEST resource")
    print(
        f"[check] yiwei_tray.exe RT_MANIFEST: level={tray_pe.execution_level} "
        f"uiAccess={str(tray_pe.ui_access).lower()} authenticode={tray_pe.has_authenticode}"
    )
    if tray_pe.has_dev_cert_marker:
        raise PackageError(
            "PACK_E_UIACCESS_UNSIGNED",
            f"yiwei_tray.exe carries forbidden dev certificate '{DEV_CERT_MARKER}'",
        )
    if tray_pe.ui_access is True:
        if not args.require_authenticode:
            raise PackageError(
                "PACK_E_UIACCESS_UNSIGNED",
                "yiwei_tray.exe declares uiAccess=\"true\" without --require-authenticode; "
                "public builds must compile with -DYW_WIN_UIACCESS=OFF to prevent Win32 error 740",
            )
        if args.sign_mode == "none":
            verify_trusted_authenticode(core_paths["yiwei_tray.exe"], signtool)

    # 3. Check yiwei_tsf.dll static CRT hygiene (zero VCRUNTIME140.dll dependency)
    tsf_imports_low = {imp.lower() for imp in core_pe["yiwei_tsf.dll"].imports}
    tsf_bad_crt = sorted(tsf_imports_low & TSF_FORBIDDEN_CRT_IMPORTS)
    if tsf_bad_crt:
        msg = f"yiwei_tsf.dll imports dynamic VC CRT DLLs: {', '.join(tsf_bad_crt)}"
        if args.allow_dynamic_tsf_crt:
            print(f"[warn]  {msg} (allowed via --allow-dynamic-tsf-crt)")
        else:
            raise PackageError("PACK_E_TSF_DYNAMIC_CRT", f"{msg} (expected static /MT CRT)")
    else:
        print("[check] yiwei_tsf.dll CRT check: PASS (zero VCRUNTIME140.dll dependency)")

    # 4. Resolve runtime DLL dependencies from PE import tables
    daemon_imports_low = {imp.lower() for imp in core_pe["yiwei_d.exe"].imports}
    extra_dll_dirs = [core_paths["yiwei_d.exe"].parent, build_dir / args.config]

    staged_dlls: list[Path] = []
    rime_dll = find_sdk_dll(rime_root, "rime.dll", extra_dirs=extra_dll_dirs)
    if rime_dll is None:
        raise PackageError("PACK_E_MISSING_RIME", "rime.dll not found; pass --rime-root <librime-dist>")
    staged_dlls.append(rime_dll)
    print(f"[dep]   rime.dll: OK")

    sherpa_bundled = False
    if "sherpa-onnx-c-api.dll" in daemon_imports_low:
        sherpa_c = find_sdk_dll(sherpa_root, "sherpa-onnx-c-api.dll", extra_dirs=extra_dll_dirs)
        if sherpa_c is None:
            raise PackageError(
                "PACK_E_MISSING_SHERPA",
                "yiwei_d.exe imports sherpa-onnx-c-api.dll but it was not found; pass --sherpa-root",
            )
        onnx_rt = find_sdk_dll(sherpa_root, "onnxruntime.dll", extra_dirs=[sherpa_c.parent, *extra_dll_dirs])
        if onnx_rt is None:
            raise PackageError(
                "PACK_E_MISSING_ONNXRUNTIME",
                "sherpa-onnx-c-api.dll requires onnxruntime.dll but it was not found under --sherpa-root",
            )
        staged_dlls.extend([sherpa_c, onnx_rt])
        providers_shared = find_sdk_dll(
            sherpa_root, "onnxruntime_providers_shared.dll", extra_dirs=[sherpa_c.parent]
        )
        if providers_shared is not None:
            staged_dlls.append(providers_shared)
        sherpa_bundled = True
        print(
            "[dep]   sherpa-onnx runtime: OK "
            f"(sherpa-onnx-c-api.dll + onnxruntime.dll{' + onnxruntime_providers_shared.dll' if providers_shared else ''}; "
            "sherpa-onnx-cxx-api.dll excluded)"
        )
    else:
        print("[dep]   yiwei_d.exe does not import sherpa-onnx-c-api.dll; voice runtime DLLs omitted")

    # Verify all resolved third-party DLLs are x64 PE32+
    for dll_path in staged_dlls:
        dll_pe = inspect_pe(dll_path)
        if dll_pe.machine != MACHINE_AMD64 or not dll_pe.is_pe64:
            raise PackageError("PACK_E_WRONG_ARCH", f"{dll_path.name} is not PE32+ x64 (got {dll_pe.arch})")

    # 5. Resolve app-local VC++ CRT DLLs
    vc_crt_bundled = False
    vc_dll_paths: list[Path] = []
    if args.no_vc_crt:
        print("[dep]   VC++ CRT: omitted (--no-vc-crt; installer will preflight system VC++ Redistributable)")
    else:
        vc_dir = probe_vc_redist_dir(args.vc_redist_dir)
        if vc_dir is None:
            if args.dry_run and os.name != "nt":
                print("[warn]  Microsoft.VC143.CRT not auto-detected on non-Windows dry-run; pass --vc-redist-dir or --no-vc-crt")
            else:
                raise PackageError(
                    "PACK_E_VC_CRT",
                    "Microsoft.VC143.CRT not found. Pass --vc-redist-dir <dir> or --no-vc-crt",
                )
        else:
            for dll_name in VC_CRT_DLLS:
                p = vc_dir / dll_name
                if not p.is_file():
                    raise PackageError("PACK_E_VC_CRT", f"Missing {dll_name} in VC redist directory")
                vc_dll_paths.append(p)
            vc_crt_bundled = True
            print(f"[dep]   VC++ CRT: OK ({len(vc_dll_paths)} app-local DLLs)")

    # 6. Resolve 3 Apache-2.0 compact Rime files
    rime_sources: dict[str, Path] = {}
    for fname in ALLOWED_RIME_FILES:
        cand_build = build_dir / "data" / "rime" / fname
        cand_repo = REPO_ROOT / "data" / "rime" / fname
        if cand_build.is_file() and cand_build.stat().st_size > 0:
            rime_sources[fname] = cand_build
        elif cand_repo.is_file() and cand_repo.stat().st_size > 0:
            rime_sources[fname] = cand_repo
        else:
            raise PackageError(
                "PACK_E_MISSING_RIME_DATA",
                f"Required Apache-2.0 Rime data file missing or empty: data/rime/{fname}",
            )
    print(f"[data]  Rime compact whitelist: OK ({', '.join(ALLOWED_RIME_FILES)})")

    # 7. Stage everything into an isolated temporary directory
    with tempfile.TemporaryDirectory(prefix="yiwei_win_stage_") as tmp_dir:
        stage_dir = Path(tmp_dir) / "stage"
        stage_dir.mkdir(parents=True, exist_ok=True)

        for fname, src in core_paths.items():
            shutil.copy2(src, stage_dir / fname)
        for src in staged_dlls:
            shutil.copy2(src, stage_dir / src.name)
        for src in vc_dll_paths:
            shutil.copy2(src, stage_dir / src.name)

        stage_rime = stage_dir / "data" / "rime"
        stage_rime.mkdir(parents=True, exist_ok=True)
        for fname, src in rime_sources.items():
            shutil.copy2(src, stage_rime / fname)

        for doc in REQUIRED_ROOT_DOCS:
            src = REPO_ROOT / doc
            if not src.is_file():
                raise PackageError("PACK_E_MISSING_DOC", f"Required compliance file missing: {doc}")
            shutil.copy2(src, stage_dir / doc)
        for doc in OPTIONAL_ROOT_DOCS:
            src = REPO_ROOT / doc
            if src.is_file():
                shutil.copy2(src, stage_dir / doc)

        # Optional Authenticode signing of Yiwei binaries before manifest hashing
        if args.sign_mode != "none" and not args.dry_run:
            for fname, _ in CORE_BINARIES:
                sign_binary(
                    stage_dir / fname,
                    args.sign_mode,
                    args.cert_thumbprint,
                    args.pfx_path,
                    args.timestamp_url,
                    signtool,
                    description=f"Yiwei {version} ({fname})",
                )
            if args.require_authenticode or tray_pe.ui_access is True:
                verify_trusted_authenticode(stage_dir / "yiwei_tray.exe", signtool)

        # Strict pre-pack stage audit
        audit_staged_tree(stage_dir)
        artifacts = write_release_manifest(stage_dir, version, vc_crt_bundled, sherpa_bundled)
        print(f"[stage] staged {len(artifacts)} verified files + release-manifest.json")

        setup_name = f"Yiwei-{version}-Win64-Setup.exe"
        portable_name = f"Yiwei-{version}-Win64-Portable.zip"

        if args.dry_run:
            run_external_audit(stage_dir, None, require_authenticode=args.require_authenticode)
            if makensis is None:
                print("[dry-run] makensis not found (install via 'winget install NSIS.NSIS' on Windows)")
            else:
                print(f"[dry-run] makensis detected: {makensis.name}")
            print(f"[dry-run] PASS: ready to build {setup_name}" + (f" + {portable_name}" if args.with_portable else ""))
            return 0

        if makensis is None:
            raise PackageError(
                "PACK_E_MAKENSIS",
                "NSIS makensis.exe not found. Install NSIS (e.g. 'winget install NSIS.NSIS') or pass --makensis",
            )

        out_dir.mkdir(parents=True, exist_ok=True)
        setup_exe = out_dir / setup_name
        installer_nsi = SCRIPT_DIR / "installer.nsi"
        if not installer_nsi.is_file():
            raise PackageError("PACK_E_NSI_MISSING", "packaging/win/installer.nsi not found")

        nsis_cmd = [
            str(makensis),
            "/V3",
            f"/DAPP_VERSION={version}",
            f"/DSTAGE_DIR={stage_dir}",
            f"/DOUT_FILE={setup_exe}",
            f"/DREQUIRE_VC_REDIST={'1' if not vc_crt_bundled else '0'}",
            str(installer_nsi),
        ]
        print(f"[nsis]  building {setup_name}...")
        nsis_res = subprocess.run(nsis_cmd, cwd=str(SCRIPT_DIR))
        if nsis_res.returncode != 0 or not setup_exe.is_file():
            raise PackageError("PACK_E_NSIS_FAILED", f"makensis failed (exit {nsis_res.returncode})")

        if args.sign_mode != "none":
            sign_binary(
                setup_exe,
                args.sign_mode,
                args.cert_thumbprint,
                args.pfx_path,
                args.timestamp_url,
                signtool,
                description=f"Yiwei {version} Setup",
            )
            if args.require_authenticode:
                verify_trusted_authenticode(setup_exe, signtool)

        setup_sha256 = sha256_file(setup_exe, upper=False)
        setup_report = {
            "schemaVersion": 1,
            "product": "Yiwei",
            "version": version,
            "target": "win32-x64",
            "filename": setup_name,
            "size": setup_exe.stat().st_size,
            "sha256": setup_sha256,
            "uiAccess": bool(tray_pe.ui_access),
            "signed": args.sign_mode != "none" or tray_pe.has_authenticode,
            "vcCrtBundled": vc_crt_bundled,
            "sherpaBundled": sherpa_bundled,
            "files": artifacts,
        }
        report_path = out_dir / f"{setup_name}.sha256.json"
        report_path.write_text(
            json.dumps(setup_report, indent=2, ensure_ascii=False) + "\n",
            encoding="utf-8",
        )
        print(f"[out]   {setup_name} ({setup_exe.stat().st_size} bytes, sha256={setup_sha256})")

        run_external_audit(setup_exe, stage_dir, require_authenticode=args.require_authenticode)

        if args.with_portable:
            portable_zip = out_dir / portable_name
            build_portable_zip(stage_dir, portable_zip, version)
            zip_sha = sha256_file(portable_zip, upper=False)
            print(f"[out]   {portable_name} ({portable_zip.stat().st_size} bytes, sha256={zip_sha})")
            run_external_audit(portable_zip, stage_dir, require_authenticode=args.require_authenticode)

    print("[pack]  Windows packaging completed cleanly.")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except PackageError as exc:
        print(f"[pack] ERROR {exc}", file=sys.stderr)
        sys.exit(2)
