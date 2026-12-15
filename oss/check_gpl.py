#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# SPDX-License-Identifier: Apache-2.0
"""
Yiwei_C Apache-2.0 合规、反 GPL/rime-ice 与反 Pickle 模型制品硬门禁。

用法：
  python3 oss/check_gpl.py [--root <repo_dir>] [--extra-deny-file <patterns.txt>]
  python3 oss/check_gpl.py --staging <oss_export_dir> [--extra-deny-file <patterns.txt>]
"""
from __future__ import annotations
import argparse
import os
import re
import sys

FORBIDDEN_EXTS = frozenset((".pt", ".pth", ".pkl", ".pickle", ".ckpt"))
FORBIDDEN_NAME_RE = re.compile(r"rime[-_]?ice", re.I)

# Always forbidden regardless of file or context (never allowlisted, even in README.md)
GPL_STRICT_RE = re.compile(
    r"GNU\s+GENERAL\s+PUBLIC\s+LICENSE"
    r"|GNU\s+LESSER\s+GENERAL\s+PUBLIC\s+LICENSE"
    r"|GNU\s+AFFERO\s+GENERAL\s+PUBLIC\s+LICENSE"
    r"|SPDX-License-Identifier\s*:\s*(?:A|L)?GPL",
    re.I,
)

# Forbidden third-party copyleft dictionary reference across all code/assets/filenames
RIME_ICE_TOKEN_RE = re.compile(r"\brime[-_]ice\b", re.I)

# Bare copyleft license tokens (GPLv2/GPL-2.0/GPLv3/GPL-3.0/LGPL/AGPL)
GPL_TOKEN_RE = re.compile(
    r"\bGPL[-_ ]?v?[23](?:\.0)?\b"
    r"|\bLGPL(?:[-_ ]?v?[23](?:\.[01])?)?\b"
    r"|\bAGPL(?:[-_ ]?v?[23](?:\.0)?)?\b",
    re.I,
)
GPLV3_ONLY_RE = re.compile(r"\bGPL[-_ ]?v?3(?:\.0)?\b", re.I)

# Narrow compliance-statement allowlist for top-level governance docs only
COMPLIANCE_DOC_PATHS = frozenset(("NOTICE", "PRIVACY.md", "SECURITY.md", "README.md"))
COMPLIANCE_ZERO_GPL_RE = re.compile(
    r"(?:\b(?:zero|no|non[- ]?|without|anti[- ]?)\s+(?:(?:A|L)?GPL|copyleft)|零\s*(?:A|L)?GPL)",
    re.I,
)
# Narrow root README.md-only allowlist for lines explicitly stating external/user-installed
# isolation of optional third-party Rime schemas (never bundled in source or releases).
README_EXTERNAL_ISOLATION_RE = re.compile(
    r"(?:"
    r"\b(?:external|third[- ]party|user[- ]installed|user[- ]managed|separately|independently"
    r"|not\s+bundled|never\s+bundled|outside\s+(?:this\s+repo|yiwei))\b"
    r"|外部|第三方|自行|按需|独立发行|独立|不打包|绝不打包|物理隔离"
    r")",
    re.I,
)

# Staging-only neutral leak detection (zero hardcoded personal paths, usernames, LAN subnets, or orgs):
# - Local user/volume absolute paths (allowing standard placeholder/system names)
# - Non-example 192.168.x.y LAN addresses (allowing standard 192.168.0.x and 192.168.1.x examples)
STAGING_LEAK_RE = re.compile(
    r"/Users/(?!user\b|demo\b|tester\b|nobody\b|example\b|mac\b|Shared\b)[A-Za-z0-9._-]+(?=/|[\"'\s]|$)"
    r"|/Volumes/[A-Za-z0-9._-]+(?=/|[\"'\s]|$)"
    r"|/home/(?!user\b|demo\b|tester\b|nobody\b|example\b)[A-Za-z0-9._-]+(?=/|[\"'\s]|$)"
    r"|(?i:[C-Z]:[\\/]+Users[\\/]+(?!user\b|demo\b|tester\b|nobody\b|example\b|Public\b|Default\b)[A-Za-z0-9._-]+)"
    r"|\b192\.168\.(?!0\.|1\.)\d{1,3}\.\d{1,3}\b"
)

TEXT_EXTS = frozenset((
    ".c", ".h", ".cc", ".cpp", ".hpp", ".m", ".mm", ".swift",
    ".py", ".sh", ".cmake", ".txt", ".yaml", ".yml", ".json",
    ".toml", ".ini", ".cfg", ".in", ".js", ".css",
    ".md", ".html", ".xml", ".ps1", ".plist", ".rc",
))

SKIP_DIRS_DEV = frozenset((".git", "build", "build_win", "__pycache__", "doc", "docx"))
SKIP_DIRS_STAGING = frozenset(("__pycache__",))


def load_extra_deny_patterns(path: str) -> list[re.Pattern[str]]:
    patterns: list[re.Pattern[str]] = []
    with open(path, "r", encoding="utf-8") as fp:
        for lineno, raw in enumerate(fp, 1):
            line = raw.strip()
            if not line or line.startswith("#"):
                continue
            try:
                patterns.append(re.compile(line, re.I))
            except re.error as exc:
                raise ValueError(f"{path}:{lineno}: invalid regex {line!r}: {exc}") from exc
    return patterns


def _check_gpl_line(rpath: str, line: str) -> str | None:
    if GPL_STRICT_RE.search(line):
        return "forbidden GPL license header/SPDX token"
    is_readme_ext = rpath == "README.md" and bool(README_EXTERNAL_ISOLATION_RE.search(line))
    if RIME_ICE_TOKEN_RE.search(line) and not is_readme_ext:
        return "forbidden rime-ice token"
    gpl_matches = list(GPL_TOKEN_RE.finditer(line))
    if gpl_matches:
        if rpath in COMPLIANCE_DOC_PATHS and COMPLIANCE_ZERO_GPL_RE.search(line):
            return None
        if is_readme_ext and all(GPLV3_ONLY_RE.fullmatch(m.group(0)) for m in gpl_matches):
            return None
        return "forbidden GPL/LGPL/AGPL token"
    return None


def scan_tree(
    root: str,
    staging: bool,
    extra_deny_patterns: list[re.Pattern[str]] | None = None,
) -> list[str]:
    findings: list[str] = []
    root = os.path.abspath(root)
    extra_pats = extra_deny_patterns or []

    if staging:
        for forbidden_top in ("docx", "doc", "STATE.md", ".git", "build", "build_win"):
            p = os.path.join(root, forbidden_top)
            if os.path.exists(p):
                findings.append(f"staging contains forbidden internal path: {forbidden_top}")

    skip_dirs = SKIP_DIRS_STAGING if staging else SKIP_DIRS_DEV

    for dirpath, dirnames, filenames in os.walk(root):
        rel_dir = os.path.relpath(dirpath, root).replace("\\", "/")
        if rel_dir == ".":
            rel_dir = ""

        # Check directory names for rime-ice or forbidden staging paths
        kept_dirs = []
        for d in sorted(dirnames):
            rpath = f"{rel_dir}/{d}" if rel_dir else d
            if FORBIDDEN_NAME_RE.search(d):
                findings.append(f"{rpath}: forbidden rime-ice directory")
            if d in skip_dirs:
                continue
            kept_dirs.append(d)
        dirnames[:] = kept_dirs

        for fname in sorted(filenames):
            full = os.path.join(dirpath, fname)
            rpath = f"{rel_dir}/{fname}" if rel_dir else fname
            ext = os.path.splitext(fname)[1].lower()

            if ext in FORBIDDEN_EXTS:
                findings.append(f"{rpath}: forbidden pickle/PyTorch artifact ({ext})")
                continue
            if FORBIDDEN_NAME_RE.search(fname):
                findings.append(f"{rpath}: forbidden rime-ice filename")

            is_license_file = fname.upper().startswith(("LICENSE", "COPYING", "NOTICE"))
            is_cmake = fname == "CMakeLists.txt"
            if not (is_license_file or is_cmake or ext in TEXT_EXTS):
                continue

            try:
                with open(full, "r", encoding="utf-8", errors="ignore") as fp:
                    text = fp.read()
            except OSError:
                continue

            # Only exempt this gate script from its own GPL token regex definitions;
            # NEVER exempt it from STAGING_LEAK_RE or --extra-deny-file scans.
            gpl_flagged = rpath == "oss/check_gpl.py"
            leak_flagged = False
            extra_flagged = False
            for no, line in enumerate(text.splitlines(), 1):
                if not gpl_flagged:
                    gpl_reason = _check_gpl_line(rpath, line)
                    if gpl_reason is not None:
                        findings.append(f"{rpath}:{no}: {gpl_reason} -> {line.strip()[:100]}")
                        gpl_flagged = True
                if staging and not leak_flagged:
                    m_leak = STAGING_LEAK_RE.search(line)
                    if m_leak:
                        findings.append(
                            f"{rpath}:{no}: staging forbidden local/LAN leak ({m_leak.group(0)}) -> {line.strip()[:100]}"
                        )
                        leak_flagged = True
                if extra_pats and not extra_flagged:
                    for pat in extra_pats:
                        m_extra = pat.search(line)
                        if m_extra:
                            findings.append(
                                f"{rpath}:{no}: extra-deny match ({m_extra.group(0)}) -> {line.strip()[:100]}"
                            )
                            extra_flagged = True
                            break
                if gpl_flagged and (not staging or leak_flagged) and (not extra_pats or extra_flagged):
                    break

    return findings


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description="Yiwei_C GPL / rime-ice / pickle / OSS staging gate")
    parser.add_argument("--root", default=None, help="Repository root to scan (dev mode)")
    parser.add_argument("--staging", default=None, help="OSS export staging directory to audit strictly")
    parser.add_argument(
        "--extra-deny-file",
        default=None,
        help="Optional external file (outside repo) containing extra deny regexes, one per line",
    )
    args = parser.parse_args(argv)

    if args.staging:
        target = args.staging
        staging = True
    else:
        target = args.root or os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
        staging = False

    if not os.path.isdir(target):
        print(f"FAIL  check_gpl: directory not found: {target}", file=sys.stderr)
        return 2

    extra_patterns: list[re.Pattern[str]] = []
    if args.extra_deny_file:
        if not os.path.isfile(args.extra_deny_file):
            print(f"FAIL  check_gpl: extra deny file not found: {args.extra_deny_file}", file=sys.stderr)
            return 2
        try:
            extra_patterns = load_extra_deny_patterns(args.extra_deny_file)
        except ValueError as exc:
            print(f"FAIL  check_gpl: {exc}", file=sys.stderr)
            return 2

    findings = scan_tree(target, staging=staging, extra_deny_patterns=extra_patterns)
    mode = "staging" if staging else "repo"
    if findings:
        print(f"FAIL  check_gpl ({mode}, {len(findings)} findings):")
        for item in findings[:50]:
            print("      " + item)
        return 1

    print(f"PASS  check_gpl ({mode}: {target}) -> 0 findings")
    return 0


if __name__ == "__main__":
    sys.exit(main())
