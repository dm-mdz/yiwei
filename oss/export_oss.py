#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# SPDX-License-Identifier: Apache-2.0
"""
Yiwei_C 开源白名单导出脚本（严禁导出 docx/、STATE.md、.git/、build/ 及敏感/二进制产物）。

用法：
  python3 oss/export_oss.py --dest /tmp/yiwei_oss_export
"""
from __future__ import annotations
import argparse
import os
import shutil
import subprocess
import sys

REQUIRED_ROOT_FILES = (
    "LICENSE",
    "NOTICE",
    "README.md",
    "SECURITY.md",
    "PRIVACY.md",
    "CMakeLists.txt",
)

OPTIONAL_ROOT_FILES = (
    ".clang-format",
    ".clang-tidy",
    ".gitattributes",
    ".gitignore",
)

WHITELIST_FILES = REQUIRED_ROOT_FILES + OPTIONAL_ROOT_FILES

WHITELIST_DIRS = (
    "src",
    "shell",
    "test",
    "tools",
    "oss",
    "public",
    "data",
    "packaging",
)

IGNORE_NAMES = frozenset((
    ".git",
    ".DS_Store",
    "__pycache__",
    "Thumbs.db",
    "sherpa-onnx",
    "llama-cpp",
    "local.env",
    ".env",
    "yiwei_ext.dict.yaml",
))

FORBIDDEN_EXPORT_EXTS = (
    ".pyc", ".pyo", ".o", ".a", ".exe",
    ".onnx", ".gguf", ".pt", ".pth", ".pkl", ".pickle", ".ckpt",
    ".pem", ".key", ".sk", ".cer", ".pfx", ".p12",
    ".jks", ".keystore", ".mobileprovision",
    ".dylib", ".so", ".dll", ".lib", ".pdb",
    ".bin", ".dat", ".env",
    ".dmg", ".msi", ".app", ".pkg", ".deb", ".rpm",
    ".zip", ".tgz", ".gz", ".7z",
)


def _is_forbidden_name(name: str) -> bool:
    low = name.lower()
    if name in IGNORE_NAMES or low in ("local.env", ".env") or low.startswith(".env."):
        return True
    return low.endswith(FORBIDDEN_EXPORT_EXTS)


def _is_forbidden_relpath(rel_posix: str) -> bool:
    return any(_is_forbidden_name(part) for part in rel_posix.split("/") if part)


def _ignore_filter(_src_dir: str, names: list[str]) -> list[str]:
    return [n for n in names if _is_forbidden_name(n)]


def _copy_entry_preserve_symlink(src_path: str, dst_path: str) -> None:
    os.makedirs(os.path.dirname(dst_path), exist_ok=True)
    if os.path.islink(src_path):
        os.symlink(os.readlink(src_path), dst_path)
    else:
        shutil.copy2(src_path, dst_path)


def _git_tracked_files(repo_root: str) -> list[str] | None:
    try:
        chk = subprocess.run(
            ["git", "-C", repo_root, "rev-parse", "--is-inside-work-tree"],
            capture_output=True,
            text=True,
            check=False,
        )
        if chk.returncode != 0 or chk.stdout.strip().lower() != "true":
            return None
        res = subprocess.run(
            ["git", "-C", repo_root, "ls-files", "-z"],
            capture_output=True,
            check=False,
        )
        if res.returncode != 0:
            return None
        raw = res.stdout.decode("utf-8", errors="surrogateescape")
        return [p for p in raw.split("\0") if p]
    except OSError:
        return None


def export_oss(repo_root: str, dest: str) -> int:
    repo_root = os.path.abspath(repo_root)
    dest = os.path.abspath(dest)

    if dest == repo_root or dest.startswith(repo_root + os.sep):
        if not dest.startswith(os.path.join(repo_root, "build") + os.sep):
            print("FAIL  export_oss: --dest must be outside repo root (or under build/)", file=sys.stderr)
            return 2

    # Hard-fail if any mandatory root governance/build file is missing
    missing_req = [f for f in REQUIRED_ROOT_FILES if not os.path.isfile(os.path.join(repo_root, f))]
    if missing_req:
        print(
            f"FAIL  export_oss: missing required root file(s): {', '.join(missing_req)}",
            file=sys.stderr,
        )
        return 1

    if os.path.exists(dest):
        shutil.rmtree(dest)
    os.makedirs(dest, exist_ok=True)

    copied_files = 0
    for rel_file in WHITELIST_FILES:
        src_path = os.path.join(repo_root, rel_file)
        if os.path.lexists(src_path):
            _copy_entry_preserve_symlink(src_path, os.path.join(dest, rel_file))
            copied_files += 1

    tracked = _git_tracked_files(repo_root)
    copied_dirs = 0
    if tracked is not None:
        exported_dir_set: set[str] = set()
        whitelist_dir_set = set(WHITELIST_DIRS)
        for rel_posix in tracked:
            top = rel_posix.split("/", 1)[0]
            if top not in whitelist_dir_set or "/" not in rel_posix:
                continue
            if _is_forbidden_relpath(rel_posix):
                continue
            src_path = os.path.join(repo_root, *rel_posix.split("/"))
            if not os.path.lexists(src_path) or (os.path.isdir(src_path) and not os.path.islink(src_path)):
                continue
            dst_path = os.path.join(dest, *rel_posix.split("/"))
            _copy_entry_preserve_symlink(src_path, dst_path)
            exported_dir_set.add(top)
        copied_dirs = len(exported_dir_set)
    else:
        for rel_dir in WHITELIST_DIRS:
            src_dir = os.path.join(repo_root, rel_dir)
            if os.path.isdir(src_dir):
                shutil.copytree(
                    src_dir,
                    os.path.join(dest, rel_dir),
                    symlinks=True,
                    ignore=_ignore_filter,
                )
                copied_dirs += 1

    # Post-export sanity check: guarantee zero internal docs, binaries, models or secrets leaked
    for forbidden in ("docx", "doc", "STATE.md", ".git", "build", "build_win"):
        if os.path.lexists(os.path.join(dest, forbidden)):
            print(f"FAIL  export_oss: leaked forbidden path in export: {forbidden}", file=sys.stderr)
            return 1
    for dirpath, dirnames, filenames in os.walk(dest, followlinks=False):
        for d in dirnames:
            if _is_forbidden_name(d):
                print(f"FAIL  export_oss: leaked forbidden dir: {os.path.join(dirpath, d)}", file=sys.stderr)
                return 1
        for f in filenames:
            if _is_forbidden_name(f):
                print(f"FAIL  export_oss: leaked forbidden artifact: {os.path.join(dirpath, f)}", file=sys.stderr)
                return 1

    check_gpl = os.path.join(os.path.dirname(os.path.abspath(__file__)), "check_gpl.py")
    res = subprocess.run([sys.executable, check_gpl, "--staging", dest])
    if res.returncode != 0:
        print("FAIL  export_oss: post-export check_gpl --staging failed", file=sys.stderr)
        return res.returncode

    mode = "git-tracked" if tracked is not None else "walk-fallback"
    print(f"PASS  export_oss ({mode}) -> {dest} ({copied_files} root files, {copied_dirs} dirs; 0 docx, 0 STATE.md)")
    return 0


def main(argv=None) -> int:
    repo_default = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
    parser = argparse.ArgumentParser(description="Yiwei_C Apache-2.0 whitelist OSS exporter")
    parser.add_argument("--root", default=repo_default, help="Source Yiwei_C repo root")
    parser.add_argument("--dest", required=True, help="Destination OSS staging directory")
    args = parser.parse_args(argv)
    return export_oss(args.root, args.dest)


if __name__ == "__main__":
    sys.exit(main())
