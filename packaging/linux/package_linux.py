#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# SPDX-License-Identifier: Apache-2.0
"""
Yiwei_C Linux release tarball packager.

Builds a deterministic, anonymous, source-tree-independent release archive:
  Yiwei-<ver>-Linux-<arch>.tar.gz

Usage:
  python3 packaging/linux/package_linux.py \
    --build-dir build \
    [--out-dir build/release] \
    [--sherpa-root /path/to/sherpa-onnx] \
    [--require-capture] \
    [--arch x86_64] \
    [--dry-run]
"""
from __future__ import annotations

import argparse
import gzip
import hashlib
import json
import os
import re
import shutil
import stat
import struct
import subprocess
import sys
import tarfile
import tempfile
from dataclasses import dataclass
from typing import Iterable

REPO_ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))

GNOME_EXT_UUID = "yiwei-candidate-style@yiwei.im"
GNOME_EXT_FILES = (
    "metadata.json",
    "extension.js",
    "ctl.js",
    "tray.js",
    "voicebar.js",
    "orb.js",
    "toolboxMenu.js",
    "stylesheet.css",
)
ICON_FILES = (
    "yiwei-tray-dark.svg",
    "yiwei-tray-light.svg",
    "yiwei-tray-symbolic.svg",
)
RIME_CORE_FILES = (
    "default.yaml",
    "yiwei.dict.yaml",
    "yiwei.schema.yaml",
)
ROOT_DOCS = (
    "LICENSE",
    "NOTICE",
    "README.md",
    "PRIVACY.md",
)
TEMPLATE_FILES = (
    "yiwei.xml.in",
    "yiwei-tray.desktop.in",
    "yiwei-daemon.service.in",
)

EXPECTED_RPATH = "$ORIGIN/../lib/yiwei"
ALLOWED_RPATH_ENTRIES = frozenset((EXPECTED_RPATH, "$ORIGIN"))
FORBIDDEN_HOST_PREFIXES = ("/home/", "/Users/", "/Volumes/", "/root/")

ARCH_TO_ELF_MACHINE: dict[str, int] = {
    "x86_64": 62,   # EM_X86_64
    "aarch64": 183, # EM_AARCH64
    "riscv64": 243, # EM_RISCV
}

ELF_MACHINE_TO_NAME: dict[int, str] = {v: k for k, v in ARCH_TO_ELF_MACHINE.items()}

# Defense-in-depth denylist for staged files
FORBIDDEN_EXTS = frozenset((
    ".cer", ".pfx", ".p12", ".pem", ".key", ".sk", ".jks", ".keystore",
    ".mobileprovision", ".env", ".pt", ".pth", ".pkl", ".pickle", ".ckpt",
    ".onnx", ".gguf", ".pdb",
))
FORBIDDEN_BASENAMES = frozenset((
    "local.env",
    "yiwei_ext.dict.yaml",
    "pinyin_simp.dict.yaml",
    "libsherpa-onnx-cxx-api.so",
))

TRAY_ASSETS_LEAK_RE = re.compile(
    rb"(?:/home/|/Users/|/Volumes/|/root/)[^\x00\r\n]{0,240}"
    rb"(?:shell/linux/tray/\.\./assets|shell/linux/assets)"
)


class PackError(RuntimeError):
    """Structured packaging gate failure."""


@dataclass(frozen=True)
class ElfDynamicInfo:
    needed: tuple[str, ...]
    rpaths: tuple[str, ...]
    runpaths: tuple[str, ...]


def normalize_arch(raw: str) -> str:
    val = raw.strip().lower()
    if val in ("amd64", "x64"):
        return "x86_64"
    if val in ("arm64",):
        return "aarch64"
    if val not in ARCH_TO_ELF_MACHINE:
        supported = ", ".join(sorted(ARCH_TO_ELF_MACHINE))
        raise PackError(f"Unsupported --arch '{raw}' (supported: {supported})")
    return val


def parse_cmake_version(repo_root: str) -> str:
    cmake_path = os.path.join(repo_root, "CMakeLists.txt")
    if not os.path.isfile(cmake_path):
        raise PackError(f"Missing CMakeLists.txt at {cmake_path}")
    with open(cmake_path, "r", encoding="utf-8") as fp:
        content = fp.read()
    match = re.search(
        r"project\s*\(\s*Yiwei_C\b[^)]*\bVERSION\s+([0-9]+\.[0-9]+\.[0-9]+)",
        content,
        re.S,
    )
    if not match:
        raise PackError(f"Failed to parse project(Yiwei_C VERSION X.Y.Z) from {cmake_path}")
    version = match.group(1)

    ibus_xml = os.path.join(repo_root, "packaging", "linux", "yiwei.xml.in")
    if os.path.isfile(ibus_xml):
        with open(ibus_xml, "r", encoding="utf-8") as fp:
            xml_text = fp.read()
        xml_match = re.search(r"<version>\s*([^<\s]+)\s*</version>", xml_text)
        if xml_match and xml_match.group(1) != version:
            raise PackError(
                f"Version drift: CMakeLists.txt has '{version}', "
                f"but packaging/linux/yiwei.xml.in has '{xml_match.group(1)}'"
            )
    return version


def validate_elf64_arch(path: str, expected_arch: str) -> None:
    if not os.path.isfile(path):
        raise PackError(f"ELF binary not found: {path}")
    with open(path, "rb") as fp:
        hdr = fp.read(20)
    if len(hdr) < 20 or hdr[:4] != b"\x7fELF":
        raise PackError(f"Not an ELF binary: {path}")
    elf_class = hdr[4]
    if elf_class != 2:
        raise PackError(f"Expected ELF64 (class=2), got class={elf_class}: {path}")
    elf_data = hdr[5]
    if elf_data == 1:
        endian = "<"
    elif elf_data == 2:
        endian = ">"
    else:
        raise PackError(f"Invalid ELF endianness={elf_data}: {path}")
    e_machine = struct.unpack(endian + "H", hdr[18:20])[0]
    expected_machine = ARCH_TO_ELF_MACHINE[expected_arch]
    if e_machine != expected_machine:
        actual = ELF_MACHINE_TO_NAME.get(e_machine, f"e_machine={e_machine}")
        raise PackError(
            f"ELF architecture mismatch for {os.path.basename(path)}: "
            f"expected {expected_arch} ({expected_machine}), got {actual} ({e_machine})"
        )


def _read_cstr(blob: bytes, offset: int) -> str:
    if offset < 0 or offset >= len(blob):
        return ""
    end = blob.find(b"\x00", offset)
    if end == -1:
        end = len(blob)
    return blob[offset:end].decode("utf-8", errors="replace")


def _parse_elf64_sections(path: str) -> tuple[str, list[tuple[str, int, int, int, int, int]]]:
    """Return (endian, [(name, sh_type, sh_offset, sh_size, sh_link, sh_entsize), ...])."""
    with open(path, "rb") as fp:
        data = fp.read()
    if len(data) < 64 or data[:4] != b"\x7fELF" or data[4] != 2:
        return "<", []
    endian = "<" if data[5] == 1 else ">"
    e_shoff = struct.unpack(endian + "Q", data[40:48])[0]
    e_shentsize, e_shnum, e_shstrndx = struct.unpack(endian + "HHH", data[58:64])
    if e_shoff == 0 or e_shnum == 0 or e_shentsize < 64:
        return endian, []
    if e_shoff + e_shnum * e_shentsize > len(data):
        return endian, []

    raw_secs: list[tuple[int, int, int, int, int, int]] = []
    for idx in range(e_shnum):
        off = e_shoff + idx * e_shentsize
        sh_name, sh_type = struct.unpack(endian + "II", data[off:off + 8])
        sh_offset, sh_size = struct.unpack(endian + "QQ", data[off + 24:off + 40])
        sh_link = struct.unpack(endian + "I", data[off + 40:off + 44])[0]
        sh_entsize = struct.unpack(endian + "Q", data[off + 56:off + 64])[0]
        raw_secs.append((sh_name, sh_type, sh_offset, sh_size, sh_link, sh_entsize))

    shstr_blob = b""
    if e_shstrndx < len(raw_secs):
        _, _, str_off, str_size, _, _ = raw_secs[e_shstrndx]
        shstr_blob = data[str_off:str_off + str_size]

    sections: list[tuple[str, int, int, int, int, int]] = []
    for sh_name, sh_type, sh_offset, sh_size, sh_link, sh_entsize in raw_secs:
        name = _read_cstr(shstr_blob, sh_name) if shstr_blob else ""
        sections.append((name, sh_type, sh_offset, sh_size, sh_link, sh_entsize))
    return endian, sections


def _parse_elf64_dynamic_python(path: str) -> ElfDynamicInfo:
    """Pure-Python ELF64 SHT_DYNAMIC parser (fallback when readelf is unavailable)."""
    with open(path, "rb") as fp:
        data = fp.read()
    endian, sections = _parse_elf64_sections(path)
    needed: list[str] = []
    rpaths: list[str] = []
    runpaths: list[str] = []

    for _name, sh_type, sh_offset, sh_size, sh_link, sh_entsize in sections:
        if sh_type != 6:  # SHT_DYNAMIC
            continue
        if sh_link >= len(sections):
            continue
        _, _, str_off, str_size, _, _ = sections[sh_link]
        dynstr = data[str_off:str_off + str_size]
        entsize = sh_entsize if sh_entsize >= 16 else 16
        pos = sh_offset
        end = min(sh_offset + sh_size, len(data))
        while pos + 16 <= end:
            d_tag, d_val = struct.unpack(endian + "qQ", data[pos:pos + 16])
            pos += entsize
            if d_tag == 0:  # DT_NULL
                break
            elif d_tag == 1:  # DT_NEEDED
                needed.append(_read_cstr(dynstr, d_val))
            elif d_tag == 15:  # DT_RPATH
                rpaths.append(_read_cstr(dynstr, d_val))
            elif d_tag == 29:  # DT_RUNPATH
                runpaths.append(_read_cstr(dynstr, d_val))

    return ElfDynamicInfo(
        needed=tuple(needed),
        rpaths=tuple(rpaths),
        runpaths=tuple(runpaths),
    )


def inspect_elf_dynamic(path: str) -> ElfDynamicInfo:
    """Inspect DT_NEEDED / DT_RPATH / DT_RUNPATH via readelf -d (with ELF64 fallback)."""
    readelf_bin = shutil.which("readelf") or shutil.which("llvm-readelf")
    if not readelf_bin:
        return _parse_elf64_dynamic_python(path)

    env = os.environ.copy()
    env["LC_ALL"] = "C"
    proc = subprocess.run(
        [readelf_bin, "-d", path],
        capture_output=True,
        text=True,
        env=env,
        check=False,
    )
    if proc.returncode != 0:
        raise PackError(f"{readelf_bin} -d failed on {path}: {proc.stderr.strip()}")

    needed: list[str] = []
    rpaths: list[str] = []
    runpaths: list[str] = []
    for line in proc.stdout.splitlines():
        m_need = re.search(r"\(NEEDED\)\s+Shared library:\s+\[([^\]]+)\]", line)
        if m_need:
            needed.append(m_need.group(1))
            continue
        m_rpath = re.search(r"\(RPATH\)\s+Library rpath:\s+\[([^\]]*)\]", line)
        if m_rpath:
            rpaths.append(m_rpath.group(1))
            continue
        m_runpath = re.search(r"\(RUNPATH\)\s+Library runpath:\s+\[([^\]]*)\]", line)
        if m_runpath:
            runpaths.append(m_runpath.group(1))
            continue

    return ElfDynamicInfo(
        needed=tuple(needed),
        rpaths=tuple(rpaths),
        runpaths=tuple(runpaths),
    )


def find_built_binary(build_dir: str, name: str, rel_candidates: Iterable[str], required: bool) -> str | None:
    for rel in rel_candidates:
        cand = os.path.join(build_dir, rel)
        if os.path.isfile(cand) and os.access(cand, os.X_OK):
            return cand
    if required:
        tried = ", ".join(rel_candidates)
        raise PackError(f"Required built binary '{name}' not found under {build_dir} (checked: {tried})")
    return None


def parse_cmake_cache_var(build_dir: str, var_name: str) -> str | None:
    cache_path = os.path.join(build_dir, "CMakeCache.txt")
    if not os.path.isfile(cache_path):
        return None
    prefix = f"{var_name}:"
    with open(cache_path, "r", encoding="utf-8", errors="ignore") as fp:
        for line in fp:
            if line.startswith(prefix):
                _, _, val = line.partition("=")
                val = val.strip()
                return val or None
    return None


def resolve_sherpa_lib_dir(cli_root: str | None, build_dir: str) -> str:
    candidates: list[str] = []
    if cli_root:
        candidates.append(cli_root)
    cache_root = parse_cmake_cache_var(build_dir, "YW_SHERPA_ROOT")
    if cache_root:
        candidates.append(cache_root)
    env_root = os.environ.get("YW_SHERPA_ROOT", "").strip()
    if env_root:
        candidates.append(env_root)

    for root in candidates:
        abs_root = os.path.abspath(root)
        for sub in ("lib", "lib64", ""):
            lib_dir = os.path.join(abs_root, sub) if sub else abs_root
            if os.path.isfile(os.path.join(lib_dir, "libsherpa-onnx-c-api.so")):
                return lib_dir

    raise PackError(
        "yiwei_d links libsherpa-onnx-c-api.so, but sherpa-onnx SDK lib directory was not found. "
        "Pass --sherpa-root <path-to-sherpa-onnx> containing lib/libsherpa-onnx-c-api.so and lib/libonnxruntime.so."
    )


def stage_sherpa_libs(
    yiwei_d_needed: tuple[str, ...],
    sherpa_lib_dir: str,
    stage_lib_dir: str,
    expected_arch: str,
) -> list[str]:
    """Copy strictly whitelisted private sherpa-onnx C API + onnxruntime libs into lib/yiwei/."""
    os.makedirs(stage_lib_dir, exist_ok=True)
    staged_names: list[str] = []

    def copy_or_link_lib(soname: str, required: bool) -> str | None:
        if soname.startswith("libsherpa-onnx-cxx-api.so"):
            raise PackError(f"Refusing to bundle forbidden C++ wrapper library: {soname}")
        src = os.path.join(sherpa_lib_dir, soname)
        if not os.path.exists(src):
            if required:
                raise PackError(f"Missing required private SDK library: {src}")
            return None

        real_src = os.path.realpath(src)
        real_base = os.path.basename(real_src)
        if real_base.startswith("libsherpa-onnx-cxx-api.so"):
            raise PackError(f"Refusing to bundle forbidden C++ wrapper library: {real_base}")
        validate_elf64_arch(real_src, expected_arch)

        # If src is a symlink to another file inside the same lib dir (e.g. libonnxruntime.so -> libonnxruntime.so.1.17.1),
        # keep the real target once and recreate a clean relative symlink to avoid duplicating large .so blobs.
        if os.path.islink(src) and os.path.dirname(real_src) == os.path.realpath(sherpa_lib_dir) and real_base != soname:
            dst_real = os.path.join(stage_lib_dir, real_base)
            if not os.path.exists(dst_real):
                shutil.copy2(real_src, dst_real)
                os.chmod(dst_real, 0o755)
                staged_names.append(real_base)
            dst_link = os.path.join(stage_lib_dir, soname)
            if not os.path.lexists(dst_link):
                os.symlink(real_base, dst_link)
                staged_names.append(soname)
            return dst_real

        dst = os.path.join(stage_lib_dir, soname)
        if not os.path.exists(dst):
            shutil.copy2(real_src, dst)
            os.chmod(dst, 0o755)
            staged_names.append(soname)
        return dst

    # 1. Required: libsherpa-onnx-c-api.so (plus versioned SONAME if yiwei_d explicitly needs one)
    sherpa_c_real = copy_or_link_lib("libsherpa-onnx-c-api.so", required=True)
    for dep in yiwei_d_needed:
        if dep.startswith("libsherpa-onnx-c-api.so.") and dep != "libsherpa-onnx-c-api.so":
            copy_or_link_lib(dep, required=True)

    # 2. Required: libonnxruntime.so (plus any versioned libonnxruntime.so.* referenced by sherpa C API)
    copy_or_link_lib("libonnxruntime.so", required=True)
    assert sherpa_c_real is not None
    sherpa_dyn = inspect_elf_dynamic(sherpa_c_real)
    for dep in sherpa_dyn.needed:
        if dep.startswith("libonnxruntime.so.") and dep != "libonnxruntime.so":
            copy_or_link_lib(dep, required=True)

    # 3. Optional: libonnxruntime_providers_shared.so
    copy_or_link_lib("libonnxruntime_providers_shared.so", required=False)

    return sorted(set(staged_names))


def sanitize_and_verify_rpath(staged_elfs: list[tuple[str, str]]) -> None:
    """Sanitize RPATH via patchelf (when present) and enforce zero build-host RPATH leaks."""
    patchelf_bin = shutil.which("patchelf")

    for rel_path, abs_path in staged_elfs:
        if os.path.islink(abs_path):
            continue
        is_rpath_consumer = rel_path == "bin/yiwei_d" or rel_path.startswith("lib/yiwei/")
        dyn = inspect_elf_dynamic(abs_path)
        all_entries = [
            entry
            for raw in (*dyn.rpaths, *dyn.runpaths)
            for entry in raw.split(":")
            if entry
        ]

        if patchelf_bin:
            if is_rpath_consumer:
                proc = subprocess.run(
                    [patchelf_bin, "--set-rpath", EXPECTED_RPATH, abs_path],
                    capture_output=True,
                    text=True,
                    check=False,
                )
                if proc.returncode != 0:
                    raise PackError(f"patchelf --set-rpath failed on {rel_path}: {proc.stderr.strip()}")
            elif all_entries:
                proc = subprocess.run(
                    [patchelf_bin, "--remove-rpath", abs_path],
                    capture_output=True,
                    text=True,
                    check=False,
                )
                if proc.returncode != 0:
                    raise PackError(f"patchelf --remove-rpath failed on {rel_path}: {proc.stderr.strip()}")

        # Mandatory post-check via readelf -d (or ELF64 fallback)
        after = inspect_elf_dynamic(abs_path)
        after_entries = [
            entry
            for raw in (*after.rpaths, *after.runpaths)
            for entry in raw.split(":")
            if entry
        ]
        for entry in after_entries:
            has_host_prefix = any(prefix in entry for prefix in FORBIDDEN_HOST_PREFIXES)
            allowed = (entry in ALLOWED_RPATH_ENTRIES) if is_rpath_consumer else False
            if has_host_prefix or not allowed:
                hint = (
                    "Install 'patchelf' or reconfigure CMake with -DCMAKE_BUILD_WITH_INSTALL_RPATH=ON."
                    if not patchelf_bin
                    else "Verify patchelf cleaned both RPATH and RUNPATH."
                )
                raise PackError(
                    f"Forbidden RPATH/RUNPATH entry '{entry}' detected in {rel_path}. {hint}"
                )


def verify_tray_no_source_path_leak(tray_path: str, repo_root: str, build_dir: str) -> None:
    """Verify yiwei_tray does not embed build-host source paths (e.g. YW_LINUX_ASSETS_DIR)."""
    with open(tray_path, "rb") as fp:
        raw = fp.read()

    m_assets = TRAY_ASSETS_LEAK_RE.search(raw)
    if m_assets:
        raise PackError(
            "Build-host assets path leaked into yiwei_tray (likely YW_LINUX_ASSETS_DIR from a non-Release build). "
            "Rebuild with -DCMAKE_BUILD_TYPE=Release."
        )

    # Check .rodata section specifically for repo_root/build_dir absolute path leakage
    _, sections = _parse_elf64_sections(tray_path)
    rodata_chunks: list[bytes] = []
    has_debug_sections = False
    for name, _sh_type, sh_offset, sh_size, _sh_link, _sh_entsize in sections:
        if name.startswith(".debug"):
            has_debug_sections = True
        if name == ".rodata" and sh_size > 0 and sh_offset + sh_size <= len(raw):
            rodata_chunks.append(raw[sh_offset:sh_offset + sh_size])

    scan_targets = rodata_chunks if rodata_chunks else ([] if has_debug_sections else [raw])
    repo_bytes = os.path.normpath(repo_root).encode("utf-8")
    build_bytes = os.path.normpath(build_dir).encode("utf-8")
    check_build = any(os.path.normpath(build_dir).startswith(p) for p in FORBIDDEN_HOST_PREFIXES)

    for chunk in scan_targets:
        if repo_bytes and repo_bytes in chunk:
            raise PackError(
                "Build-host repository path leaked into yiwei_tray .rodata. "
                "Rebuild with -DCMAKE_BUILD_TYPE=Release and disable dev source path macros."
            )
        if check_build and build_bytes and build_bytes in chunk:
            raise PackError(
                "Build-host build directory path leaked into yiwei_tray .rodata. "
                "Rebuild with -DCMAKE_BUILD_TYPE=Release."
            )


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as fp:
        while True:
            buf = fp.read(65536)
            if not buf:
                break
            h.update(buf)
    return h.hexdigest()


def verify_staged_hygiene(stage_root: str) -> None:
    """Defense-in-depth check: zero forbidden extensions/files inside staged payload."""
    for dirpath, _dirnames, filenames in os.walk(stage_root):
        for fname in sorted(filenames):
            rel = os.path.relpath(os.path.join(dirpath, fname), stage_root).replace("\\", "/")
            ext = os.path.splitext(fname)[1].lower()
            if ext in FORBIDDEN_EXTS:
                raise PackError(f"Forbidden file extension in staged payload: {rel}")
            if fname.lower() in FORBIDDEN_BASENAMES or fname.startswith("libsherpa-onnx-cxx-api.so"):
                raise PackError(f"Forbidden file in staged payload: {rel}")


def is_executable_relpath(rel_path: str) -> bool:
    return (
        rel_path in ("install.sh", "uninstall.sh")
        or rel_path.startswith("bin/")
        or rel_path.startswith("libexec/")
        or rel_path.startswith("lib/yiwei/")
    )


def build_release_manifest(
    stage_root: str,
    version: str,
    arch: str,
    archive_name: str,
    sherpa_bundled: bool,
) -> dict[str, object]:
    entries: list[dict[str, object]] = []
    for dirpath, dirnames, filenames in os.walk(stage_root):
        dirnames.sort()
        for fname in sorted(filenames):
            if fname == "RELEASE-MANIFEST.json":
                continue
            full = os.path.join(dirpath, fname)
            rel = os.path.relpath(full, stage_root).replace("\\", "/")
            if os.path.islink(full):
                entries.append({
                    "link_target": os.readlink(full),
                    "mode": "0777",
                    "path": rel,
                    "type": "symlink",
                })
            else:
                mode_str = "0755" if is_executable_relpath(rel) else "0644"
                entries.append({
                    "mode": mode_str,
                    "path": rel,
                    "sha256": sha256_file(full),
                    "size": os.path.getsize(full),
                    "type": "file",
                })

    entries.sort(key=lambda item: str(item["path"]))
    return {
        "arch": arch,
        "archive": archive_name,
        "files": entries,
        "platform": "linux",
        "schema_version": 1,
        "sherpa_bundled": sherpa_bundled,
        "version": version,
    }


def create_deterministic_tarball(stage_root: str, top_dir: str, out_archive: str) -> None:
    os.makedirs(os.path.dirname(os.path.abspath(out_archive)), exist_ok=True)
    tmp_archive = f"{out_archive}.tmp.{os.getpid()}"

    # Collect sorted directory and file relative paths
    rel_dirs: list[str] = [""]
    rel_files: list[str] = []
    for dirpath, dirnames, filenames in os.walk(stage_root):
        dirnames.sort()
        rel_cur = os.path.relpath(dirpath, stage_root).replace("\\", "/")
        for d in dirnames:
            rel_dirs.append(d if rel_cur == "." else f"{rel_cur}/{d}")
        for f in sorted(filenames):
            rel_files.append(f if rel_cur == "." else f"{rel_cur}/{f}")

    rel_dirs = sorted(set(rel_dirs))
    rel_files = sorted(rel_files)

    try:
        with open(tmp_archive, "wb") as raw_fp:
            with gzip.GzipFile(filename="", mode="wb", fileobj=raw_fp, mtime=0) as gz_fp:
                with tarfile.open(fileobj=gz_fp, mode="w", format=tarfile.GNU_FORMAT) as tf:
                    for rel_d in rel_dirs:
                        arcname = top_dir if not rel_d else f"{top_dir}/{rel_d}"
                        ti = tarfile.TarInfo(name=arcname)
                        ti.type = tarfile.DIRTYPE
                        ti.mode = 0o755
                        ti.uid = 0
                        ti.gid = 0
                        ti.uname = ""
                        ti.gname = ""
                        ti.mtime = 0
                        tf.addfile(ti)

                    for rel_f in rel_files:
                        full = os.path.join(stage_root, rel_f)
                        arcname = f"{top_dir}/{rel_f}"
                        ti = tarfile.TarInfo(name=arcname)
                        ti.uid = 0
                        ti.gid = 0
                        ti.uname = ""
                        ti.gname = ""
                        ti.mtime = 0
                        if os.path.islink(full):
                            ti.type = tarfile.SYMTYPE
                            ti.linkname = os.readlink(full)
                            ti.mode = 0o777
                            ti.size = 0
                            tf.addfile(ti)
                        else:
                            ti.type = tarfile.REGTYPE
                            ti.mode = 0o755 if is_executable_relpath(rel_f) else 0o644
                            ti.size = os.path.getsize(full)
                            with open(full, "rb") as src_fp:
                                tf.addfile(ti, src_fp)
        os.replace(tmp_archive, out_archive)
    except Exception:
        if os.path.exists(tmp_archive):
            try:
                os.unlink(tmp_archive)
            except OSError:
                pass
        raise


def copy_required_file(src: str, dst: str, mode: int) -> None:
    if not os.path.isfile(src):
        raise PackError(f"Missing required packaging asset: {src}")
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copy2(src, dst)
    os.chmod(dst, mode)


def run_audit_artifact(archive_path: str) -> None:
    audit_script = os.path.join(REPO_ROOT, "packaging", "audit_artifact.py")
    if not os.path.isfile(audit_script):
        print("[package_linux] NOTE  packaging/audit_artifact.py not present; skipping external final audit")
        return
    print(f"[package_linux] AUDIT running {os.path.relpath(audit_script, REPO_ROOT)}")
    proc = subprocess.run(
        [sys.executable, audit_script, archive_path],
        check=False,
    )
    if proc.returncode != 0:
        raise PackError(f"Final artifact audit failed (exit code {proc.returncode}): {archive_path}")


def package_linux(args: argparse.Namespace) -> int:
    arch = normalize_arch(args.arch)
    build_dir = os.path.abspath(args.build_dir)
    if not os.path.isdir(build_dir):
        raise PackError(f"Build directory not found: {build_dir}")

    version = parse_cmake_version(REPO_ROOT)
    top_dir = f"Yiwei-{version}-Linux-{arch}"
    archive_name = f"{top_dir}.tar.gz"
    out_dir = os.path.abspath(args.out_dir) if args.out_dir else os.path.join(build_dir, "release")
    out_archive = os.path.join(out_dir, archive_name)

    # 1. Discover required and optional binaries
    bin_specs: list[tuple[str, tuple[str, ...], str, bool]] = [
        ("yiwei_d", ("src/yiwei_d", "yiwei_d"), "bin/yiwei_d", True),
        ("yiwei_tray", ("shell/linux/tray/yiwei_tray", "yiwei_tray"), "bin/yiwei_tray", True),
        ("yiwei-ctl", ("shell/linux/yiwei-ctl", "yiwei-ctl"), "bin/yiwei-ctl", True),
        ("yiwei_share_d", ("src/yiwei_share_d", "yiwei_share_d"), "bin/yiwei_share_d", True),
        ("ibus-engine-yiwei", ("shell/linux/ibus/ibus-engine-yiwei", "ibus-engine-yiwei"), "libexec/ibus-engine-yiwei", True),
        ("yiwei_capture", ("src/yiwei_capture", "yiwei_capture"), "bin/yiwei_capture", bool(args.require_capture)),
    ]

    found_bins: list[tuple[str, str, str]] = []
    for name, cands, stage_rel, required in bin_specs:
        src = find_built_binary(build_dir, name, cands, required=required)
        if src is None:
            print(f"[package_linux] NOTE  optional binary '{name}' not found (skipped)")
            continue
        validate_elf64_arch(src, arch)
        found_bins.append((name, src, stage_rel))

    with tempfile.TemporaryDirectory(prefix="yiwei_linux_stage_") as tmp_dir:
        stage_root = os.path.join(tmp_dir, top_dir)
        os.makedirs(stage_root, exist_ok=True)

        # 2. Stage binaries
        staged_elfs: list[tuple[str, str]] = []
        staged_yiwei_d = ""
        staged_yiwei_tray = ""
        for name, src, stage_rel in found_bins:
            dst = os.path.join(stage_root, stage_rel)
            copy_required_file(src, dst, 0o755)
            staged_elfs.append((stage_rel, dst))
            if name == "yiwei_d":
                staged_yiwei_d = dst
            elif name == "yiwei_tray":
                staged_yiwei_tray = dst

        # 3. Inspect yiwei_d DT_NEEDED for sherpa-onnx C API
        daemon_dyn = inspect_elf_dynamic(staged_yiwei_d)
        needs_sherpa = any(
            dep == "libsherpa-onnx-c-api.so" or dep.startswith("libsherpa-onnx-c-api.so.")
            for dep in daemon_dyn.needed
        )
        sherpa_staged: list[str] = []
        if needs_sherpa:
            sherpa_lib_dir = resolve_sherpa_lib_dir(args.sherpa_root, build_dir)
            stage_lib_dir = os.path.join(stage_root, "lib", "yiwei")
            sherpa_staged = stage_sherpa_libs(daemon_dyn.needed, sherpa_lib_dir, stage_lib_dir, arch)
            for so_name in sherpa_staged:
                staged_elfs.append((f"lib/yiwei/{so_name}", os.path.join(stage_lib_dir, so_name)))
            print(f"[package_linux] LIBS  bundled {len(sherpa_staged)} sherpa/onnxruntime files in lib/yiwei/")
        else:
            print("[package_linux] LIBS  yiwei_d has no libsherpa-onnx-c-api.so dependency; lib/yiwei/ omitted")

        # 4. Sanitize RPATH and enforce zero host-path leakage
        sanitize_and_verify_rpath(staged_elfs)
        verify_tray_no_source_path_leak(staged_yiwei_tray, REPO_ROOT, build_dir)

        # 5. Stage installer scripts, root compliance docs, icons, 3 Apache-2.0 Rime files, GNOME ext, templates
        pkg_linux_dir = os.path.join(REPO_ROOT, "packaging", "linux")
        copy_required_file(os.path.join(pkg_linux_dir, "install.sh"), os.path.join(stage_root, "install.sh"), 0o755)
        copy_required_file(os.path.join(pkg_linux_dir, "uninstall.sh"), os.path.join(stage_root, "uninstall.sh"), 0o755)

        for doc_name in ROOT_DOCS:
            copy_required_file(os.path.join(REPO_ROOT, doc_name), os.path.join(stage_root, doc_name), 0o644)

        assets_dir = os.path.join(REPO_ROOT, "shell", "linux", "assets")
        for svg in ICON_FILES:
            copy_required_file(
                os.path.join(assets_dir, svg),
                os.path.join(stage_root, "share", "yiwei", "icons", svg),
                0o644,
            )

        rime_src_dir = os.path.join(build_dir, "data", "rime")
        for rime_f in RIME_CORE_FILES:
            src_rime = os.path.join(rime_src_dir, rime_f)
            if not os.path.isfile(src_rime) or os.path.getsize(src_rime) == 0:
                raise PackError(
                    f"Missing or empty Apache-2.0 Rime core file: {src_rime}. "
                    "Ensure CMake generated build/data/rime via tools/gen_compact_dict.py."
                )
            copy_required_file(
                src_rime,
                os.path.join(stage_root, "share", "yiwei", "rime", rime_f),
                0o644,
            )

        ext_src_dir = os.path.join(REPO_ROOT, "shell", "linux", "gnome-extension", GNOME_EXT_UUID)
        ext_dst_dir = os.path.join(stage_root, "share", "gnome-shell", "extensions", GNOME_EXT_UUID)
        for ext_f in GNOME_EXT_FILES:
            copy_required_file(os.path.join(ext_src_dir, ext_f), os.path.join(ext_dst_dir, ext_f), 0o644)
        copy_required_file(
            os.path.join(assets_dir, "yiwei-tray-symbolic.svg"),
            os.path.join(ext_dst_dir, "yiwei-tray-symbolic.svg"),
            0o644,
        )

        for tpl_f in TEMPLATE_FILES:
            copy_required_file(
                os.path.join(pkg_linux_dir, tpl_f),
                os.path.join(stage_root, "templates", tpl_f),
                0o644,
            )

        # 6. Hygiene check + RELEASE-MANIFEST.json
        verify_staged_hygiene(stage_root)
        manifest = build_release_manifest(
            stage_root=stage_root,
            version=version,
            arch=arch,
            archive_name=archive_name,
            sherpa_bundled=needs_sherpa,
        )
        manifest_path = os.path.join(stage_root, "RELEASE-MANIFEST.json")
        with open(manifest_path, "w", encoding="utf-8", newline="\n") as fp:
            json.dump(manifest, fp, ensure_ascii=False, indent=2, sort_keys=True)
            fp.write("\n")
        os.chmod(manifest_path, 0o644)

        file_count = len(manifest["files"]) + 1  # include RELEASE-MANIFEST.json
        if args.dry_run:
            print(f"[package_linux] DRY-RUN PASS: {archive_name} ({file_count} files validated, 0 archive written)")
            for item in manifest["files"]:
                print(f"  - {item['mode']}  {item['path']}")
            print("  - 0644  RELEASE-MANIFEST.json")
            return 0

        # 7. Write deterministic anonymous tarball to staged path, audit first, then publish atomically
        staged_archive = os.path.join(tmp_dir, archive_name)
        create_deterministic_tarball(stage_root, top_dir, staged_archive)
        run_audit_artifact(staged_archive)
        os.makedirs(out_dir, exist_ok=True)
        shutil.copy2(staged_archive, out_archive + ".part")
        os.replace(out_archive + ".part", out_archive)

        digest = sha256_file(out_archive)
        size_bytes = os.path.getsize(out_archive)
        print(f"[package_linux] PASS  {out_archive}")
        print(f"  - version : {version}")
        print(f"  - arch    : {arch}")
        print(f"  - files   : {file_count}")
        print(f"  - size    : {size_bytes} bytes")
        print(f"  - sha256  : {digest}")
        return 0


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Build deterministic, source-tree-independent Yiwei Linux release tarball."
    )
    parser.add_argument(
        "--build-dir",
        required=True,
        help="CMake build directory containing compiled Linux binaries and data/rime",
    )
    parser.add_argument(
        "--out-dir",
        default=None,
        help="Output directory for Yiwei-<ver>-Linux-<arch>.tar.gz (default: <build-dir>/release)",
    )
    parser.add_argument(
        "--sherpa-root",
        default=None,
        help="Optional sherpa-onnx SDK root (fallback: CMakeCache YW_SHERPA_ROOT or ENV)",
    )
    parser.add_argument(
        "--require-capture",
        action="store_true",
        help="Fail if yiwei_capture is not present in --build-dir",
    )
    parser.add_argument(
        "--arch",
        default="x86_64",
        help="Target Linux ELF64 architecture (default: x86_64; supported: x86_64, aarch64, riscv64)",
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Validate binaries, ELF/RPATH/hygiene gates, and print manifest without writing .tar.gz",
    )
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    try:
        args = parse_args(argv)
        return package_linux(args)
    except PackError as exc:
        print(f"[package_linux] FAIL  {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
