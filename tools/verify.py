#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# SPDX-License-Identifier: Apache-2.0
"""
Yiwei_C 一键工程验证门禁脚本：
  1) 可选上游 DM 22 项静态门禁（需显式 --with-dm-bld 开启）
  2) Apache-2.0 / 反 GPL 词库 / 反 Pickle 门禁（oss/check_gpl.py）
  3) C++20 公共协议头卫生实测（src/proto/yw_ipc_proto.h & yw_err.h）+ 可选 Schema 同源校验 + 禁 dm_main() 检查
  4) 单文件行数红线 + >1800L 存量高危棘轮（只降不涨）+ 单函数 >200L 热点警告扫描
  5) 已淘汰旧轨防回潮门禁（禁 llama-server / yw_llm_svc / Zipformer / Paraformer / qwen3-1.7b）
  6) 生产孤儿 / 未标注假活导出函数门禁（src/**/*.h + shell/**/*.h 非 YW_TEST_HOOK 导出 yw_* 须有真实生产调用）
  7) 自有源码 SPDX-License-Identifier: Apache-2.0 100% 覆盖门禁
  8) CMake Debug (-Wall -Wextra -Werror) 构建 + clang-tidy (src/**/*.c) + CTest 全量测试
"""
from __future__ import annotations
import argparse
import json
import os
import plistlib
import re
import shutil
import subprocess
import sys

REPO_ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

# 分技术栈单文件行数红线 + >1800L 存量高危文件单调只降不涨棘轮 + 单函数 >200L 热点预警
SRC_FILE_LINE_LIMIT = 2200
SHELL_FILE_LINE_LIMIT = 2000
HIGH_RISK_FILE_LINE_THRESHOLD = 1800
FUNC_LINE_WARN_LIMIT = 200
SHELL_STACK_DIRS = ("mac", "win", "linux", "common")
RATCHET_LIMITS: dict[str, int] = {
    "src/service/yw_audio_cap.c": 2126,  # includes +2L SPDX-License-Identifier header
    "shell/win/yw_tray_panel.c": 1918,  # includes +2L SPDX-License-Identifier header
}

# 已淘汰旧轨禁用词（不区分大小写）
LEGACY_BANNED_PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("llama-server", re.compile(r"llama-server", re.I)),
    ("llama_server", re.compile(r"llama_server", re.I)),
    ("yw_llm_svc", re.compile(r"yw_llm_svc", re.I)),
    ("Zipformer", re.compile(r"Zipformer", re.I)),
    ("Paraformer", re.compile(r"Paraformer", re.I)),
    ("qwen3-1.7b", re.compile(r"qwen3-1\.7b", re.I)),
)

# 精准豁免区：仅允许 yw_cfg.c 在静默忽略旧配置字段兼容块内按行标注 /* YW_LEGACY_CFG_COMPAT */
LEGACY_COMPAT_WHITELIST_FILES = {"src/service/yw_cfg.c"}
LEGACY_COMPAT_LINE_TAG = "YW_LEGACY_CFG_COMPAT"


def _is_test_filename(fname: str) -> bool:
    return fname.startswith("test_")


def _blank_comments_preserve_offsets(text: str) -> str:
    """将 /* ... */ 与 // ... 替换为等长空格（保留换行），保持字符偏移与原文 1:1 对齐。"""
    def _repl(match: re.Match[str]) -> str:
        s = match.group(0)
        return "".join("\n" if ch == "\n" else " " for ch in s)

    return re.sub(r"/\*.*?\*/|//[^\n]*", _repl, text, flags=re.S)


def _blank_comments_and_strings_preserve_lines(text: str) -> str:
    """将注释与字符串/字符字面量替换为等长空格（保留换行），供花括号深度扫描防误判。"""
    pattern = re.compile(
        r"/\*.*?\*/|//[^\n]*|\"(?:\\.|[^\"\\])*\"|'(?:\\.|[^'\\])*'",
        re.S,
    )
    return pattern.sub(lambda m: "".join("\n" if ch == "\n" else " " for ch in m.group(0)), text)


def _blank_objc_blocks_preserve_offsets(text: str) -> str:
    """将 Objective-C @interface/@protocol ... @end 块替换为等长空格（保留换行），避免误扫 Obj-C 声明。"""
    def _repl(match: re.Match[str]) -> str:
        s = match.group(0)
        return "".join("\n" if ch == "\n" else " " for ch in s)

    return re.sub(r"^[ \t]*@(?:interface|protocol)\b.*?^[ \t]*@end\b", _repl, text, flags=re.S | re.M)


def check_file_size_redlines(repo_root: str = REPO_ROOT) -> list[str]:
    """门禁 1：分技术栈单文件行数红线 + >1800L 存量高危文件单调棘轮。"""
    print(
        f"[yiwei] === File-size redlines (src <= {SRC_FILE_LINE_LIMIT}, "
        f"shell <= {SHELL_FILE_LINE_LIMIT}, high-risk ratchet > {HIGH_RISK_FILE_LINE_THRESHOLD}L) ==="
    )
    violations: list[str] = []
    high_risk_warns: list[str] = []
    src_checked = 0
    src_max = (0, "")
    shell_checked = 0
    shell_max = (0, "")

    src_dir = os.path.join(repo_root, "src")
    if os.path.isdir(src_dir):
        for dirpath, dirnames, files in os.walk(src_dir):
            dirnames[:] = [d for d in dirnames if not d.startswith("build")]
            for fname in sorted(files):
                if not fname.endswith((".c", ".h")) or _is_test_filename(fname):
                    continue
                full = os.path.join(dirpath, fname)
                rpath = os.path.relpath(full, repo_root).replace("\\", "/")
                with open(full, "r", encoding="utf-8", errors="ignore") as fp:
                    nlines = sum(1 for _ in fp)
                src_checked += 1
                if nlines > src_max[0]:
                    src_max = (nlines, rpath)
                limit = RATCHET_LIMITS.get(rpath, SRC_FILE_LINE_LIMIT)
                if nlines > limit:
                    tag = "ratchet ceiling" if rpath in RATCHET_LIMITS else "limit"
                    violations.append(f"{rpath}: {nlines} lines > {tag} {limit}")
                elif nlines > HIGH_RISK_FILE_LINE_THRESHOLD and rpath not in RATCHET_LIMITS:
                    high_risk_warns.append(f"{rpath}: {nlines}L (> {HIGH_RISK_FILE_LINE_THRESHOLD}L)")

    for sub in SHELL_STACK_DIRS:
        sub_dir = os.path.join(repo_root, "shell", sub)
        if not os.path.isdir(sub_dir):
            continue
        for dirpath, dirnames, files in os.walk(sub_dir):
            dirnames[:] = [d for d in dirnames if not d.startswith("build")]
            for fname in sorted(files):
                if not fname.endswith((".c", ".h", ".m", ".mm", ".cpp")) or _is_test_filename(fname):
                    continue
                full = os.path.join(dirpath, fname)
                rpath = os.path.relpath(full, repo_root).replace("\\", "/")
                with open(full, "r", encoding="utf-8", errors="ignore") as fp:
                    nlines = sum(1 for _ in fp)
                shell_checked += 1
                if nlines > shell_max[0]:
                    shell_max = (nlines, rpath)
                limit = RATCHET_LIMITS.get(rpath, SHELL_FILE_LINE_LIMIT)
                if nlines > limit:
                    tag = "ratchet ceiling" if rpath in RATCHET_LIMITS else "limit"
                    violations.append(f"{rpath}: {nlines} lines > {tag} {limit}")
                elif nlines > HIGH_RISK_FILE_LINE_THRESHOLD and rpath not in RATCHET_LIMITS:
                    high_risk_warns.append(f"{rpath}: {nlines}L (> {HIGH_RISK_FILE_LINE_THRESHOLD}L)")

    if violations:
        print("[yiwei] FAIL: file-size redlines / monotonic ratchet exceeded:", file=sys.stderr)
        for item in violations:
            print("      " + item, file=sys.stderr)
        return violations

    print(
        f"PASS  file-size redlines: src {src_checked} files (max {src_max[0]}L {src_max[1]} <= {SRC_FILE_LINE_LIMIT}), "
        f"shell {shell_checked} files (max {shell_max[0]}L {shell_max[1]} <= {SHELL_FILE_LINE_LIMIT}), "
        f"ratchet entries={len(RATCHET_LIMITS)}"
    )
    if high_risk_warns:
        print(f"WARN  new high-risk files (> {HIGH_RISK_FILE_LINE_THRESHOLD}L, consider splitting or ratcheting):")
        for item in high_risk_warns:
            print("      " + item)
    return []


def check_long_functions_warn(repo_root: str = REPO_ROOT, limit: int = FUNC_LINE_WARN_LIMIT, top_n: int = 15) -> list[tuple[int, str, int, str]]:
    """热点扫描（仅警告不阻断）：扫描 src/ + shell/ 生产源码中超过 limit 行的超长单函数并输出 TOP 清单。"""
    print(f"[yiwei] === Long-function hotspot scan (> {limit}L, warn-only) ===")
    results: list[tuple[int, str, int, str]] = []
    files_scanned = 0
    for sub, exts in (("src", (".c",)), ("shell", (".c", ".m", ".mm", ".cpp"))):
        base = os.path.join(repo_root, sub)
        if not os.path.isdir(base):
            continue
        for dirpath, dirnames, files in os.walk(base):
            dirnames[:] = [d for d in dirnames if not d.startswith("build")]
            for fname in sorted(files):
                if not fname.endswith(exts) or _is_test_filename(fname):
                    continue
                full = os.path.join(dirpath, fname)
                rpath = os.path.relpath(full, repo_root).replace("\\", "/")
                with open(full, "r", encoding="utf-8", errors="ignore") as fp:
                    raw = fp.read()
                clean = _blank_comments_and_strings_preserve_lines(raw)
                lines = clean.splitlines()
                files_scanned += 1
                depth = 0
                in_fn = False
                fn_start = 0
                fn_name = ""
                extern_c_depths: set[int] = set()
                for idx, line in enumerate(lines, 1):
                    if line.lstrip().startswith("#"):
                        continue
                    if "{" not in line and "}" not in line:
                        continue
                    for ch in line:
                        if ch == "{":
                            if depth == 0 or (depth == 1 and 0 in extern_c_depths):
                                hdr_parts: list[str] = []
                                k = idx - 1
                                while k >= 0 and len(hdr_parts) < 8:
                                    ltxt = lines[k].strip()
                                    if k < idx - 1:
                                        if not ltxt or ltxt.startswith("#") or ltxt.endswith((";", "}", "{")):
                                            break
                                    hdr_parts.append(ltxt)
                                    if ltxt.startswith(("-", "+")):
                                        break
                                    k -= 1
                                hdr = " ".join(reversed(hdr_parts))
                                hdr_pre = hdr.split("{", 1)[0].strip()
                                if re.match(r"^extern\b", hdr_pre) and "(" not in hdr_pre:
                                    extern_c_depths.add(depth)
                                elif (
                                    "=" not in hdr_pre
                                    and not re.match(
                                        r"^(typedef\s+)?(struct|union|enum|@interface|@implementation|@protocol|namespace)\b",
                                        hdr_pre,
                                    )
                                    and ("(" in hdr_pre and ")" in hdr_pre)
                                ):
                                    in_fn = True
                                    fn_start = k + 2 if k >= 0 else 1
                                    if hdr_pre.startswith(("-", "+")):
                                        m_obj = re.match(r"^([+-])\s*\([^)]*\)\s*([A-Za-z_][A-Za-z0-9_:]*)", hdr_pre)
                                        fn_name = f"{m_obj.group(1)}[{m_obj.group(2)}]" if m_obj else hdr_pre[:48]
                                    else:
                                        m_c = re.search(
                                            r"\b([A-Za-z_][A-Za-z0-9_:~]*)\s*\([^()]*\)\s*(?:const\s*)?(?:noexcept\s*)?$",
                                            hdr_pre,
                                        )
                                        if not m_c:
                                            p_idx = hdr_pre.find("(")
                                            m_c = (
                                                re.search(r"\b([A-Za-z_][A-Za-z0-9_:~]*)\s*$", hdr_pre[:p_idx])
                                                if p_idx > 0
                                                else None
                                            )
                                        fn_name = m_c.group(1) if m_c else hdr_pre[:48]
                            depth += 1
                        elif ch == "}":
                            depth = max(0, depth - 1)
                            if depth in extern_c_depths:
                                extern_c_depths.discard(depth)
                            base_depth = 1 if 0 in extern_c_depths else 0
                            if in_fn and depth == base_depth:
                                length = idx - fn_start + 1
                                if length > limit:
                                    results.append((length, rpath, fn_start, fn_name))
                                in_fn = False

    results.sort(reverse=True)
    if results:
        print(f"WARN  long functions (> {limit}L): {len(results)} found across {files_scanned} files (TOP {min(top_n, len(results))}):")
        for length, rpath, start, name in results[:top_n]:
            print(f"      {length:4d}L  {rpath}:{start}  {name}")
    else:
        print(f"PASS  long functions (> {limit}L): {files_scanned} files scanned, 0 functions > {limit}L")
    return results


def check_legacy_regressions(repo_root: str = REPO_ROOT) -> list[str]:
    """门禁 2：已淘汰旧轨（llama-server / yw_llm_svc / Zipformer / Paraformer / qwen3-1.7b）防回潮。"""
    print("[yiwei] === Legacy-track regression ban (src/ + shell/) ===")
    violations: list[str] = []
    scanned = 0
    roots = (
        (os.path.join(repo_root, "src"), (".c", ".h")),
        (os.path.join(repo_root, "shell"), (".c", ".h", ".m", ".mm", ".cpp")),
    )
    for base_dir, exts in roots:
        if not os.path.isdir(base_dir):
            continue
        for dirpath, dirnames, files in os.walk(base_dir):
            dirnames[:] = [d for d in dirnames if not d.startswith("build")]
            for fname in sorted(files):
                if not fname.endswith(exts) or _is_test_filename(fname):
                    continue
                full = os.path.join(dirpath, fname)
                rpath = os.path.relpath(full, repo_root).replace("\\", "/")
                scanned += 1
                with open(full, "r", encoding="utf-8", errors="ignore") as fp:
                    for lineno, line in enumerate(fp, 1):
                        if rpath in LEGACY_COMPAT_WHITELIST_FILES and LEGACY_COMPAT_LINE_TAG in line:
                            continue
                        for label, pat in LEGACY_BANNED_PATTERNS:
                            if pat.search(line):
                                violations.append(f"{rpath}:{lineno}: banned legacy token '{label}'")
    if violations:
        print("[yiwei] FAIL: legacy-track regression detected:", file=sys.stderr)
        for item in violations[:40]:
            print("      " + item, file=sys.stderr)
        return violations

    print(f"PASS  legacy-track ban: {scanned} production files scanned, 0 banned legacy references")
    return []


def _extract_inline_callees(raw_h: str, sym_tok_re: re.Pattern[str]) -> dict[str, set[str]]:
    """提取头文件中 static inline 函数定义及其函数体内的 yw_* 调用符号集合。"""
    clean = _blank_objc_blocks_preserve_offsets(_blank_comments_and_strings_preserve_lines(raw_h))
    inline_re = re.compile(
        r"(?m)^[ \t]*(?:static[ \t]+(?:__)?inline|(?:__)?inline[ \t]+static)\b[^;{]*?"
        r"\b([A-Za-z_][A-Za-z0-9_]*)[ \t]*\([^;{}]*\)[ \t\r\n]*\{",
        re.S,
    )
    callees: dict[str, set[str]] = {}
    n = len(clean)
    for m in inline_re.finditer(clean):
        fn_name = m.group(1)
        pos = m.end() - 1  # opening '{'
        depth = 0
        end_pos = n
        while pos < n:
            ch = clean[pos]
            if ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
                if depth == 0:
                    end_pos = pos + 1
                    break
            pos += 1
        body = clean[m.end():end_pos]
        callees.setdefault(fn_name, set()).update(sym_tok_re.findall(body))
    return callees


def check_prod_orphans(repo_root: str = REPO_ROOT) -> list[str]:
    """门禁 3：扫描 src/**/*.h + shell/**/*.h 非 static / 非 YW_TEST_HOOK 导出的 yw_* 函数，须在生产代码至少有 1 处外部调用。"""
    print("[yiwei] === Production orphan / untagged test-only export gate (src/ + shell/) ===")
    src_dir = os.path.join(repo_root, "src")
    shell_dir = os.path.join(repo_root, "shell")
    prod_texts: dict[str, str] = {}
    prod_syms: dict[str, set[str]] = {}
    target_headers: list[str] = []
    sym_tok_re = re.compile(r"\byw_[A-Za-z0-9_]+\b")

    for base_dir, exts in ((src_dir, (".c", ".h")), (shell_dir, (".c", ".h", ".m", ".mm", ".cpp"))):
        if not os.path.isdir(base_dir):
            continue
        for dirpath, dirnames, files in os.walk(base_dir):
            dirnames[:] = [d for d in dirnames if not d.startswith("build")]
            for fname in sorted(files):
                if not fname.endswith(exts) or _is_test_filename(fname):
                    continue
                full = os.path.join(dirpath, fname)
                rpath = os.path.relpath(full, repo_root).replace("\\", "/")
                with open(full, "r", encoding="utf-8", errors="ignore") as fp:
                    raw = fp.read()
                clean = _blank_comments_preserve_offsets(raw)
                prod_texts[rpath] = clean
                prod_syms[rpath] = set(sym_tok_re.findall(clean))
                if (rpath.startswith("src/") or rpath.startswith("shell/")) and fname.endswith(".h"):
                    target_headers.append(rpath)

    # 收集全仓 G_DEFINE_TYPE(..., <prefix>, ...) 生成的 *_get_type 符号集合
    g_define_re = re.compile(r"\bG_DEFINE_TYPE(?:_WITH_CODE|_EXTENDED)?\s*\([^,]+,\s*(yw_[A-Za-z0-9_]+)\s*,")
    gobject_generated: set[str] = set()
    for txt in prod_texts.values():
        for gm in g_define_re.finditer(txt):
            gobject_generated.add(gm.group(1) + "_get_type")

    # 返回类型限定在同行（不跨换行，避免回溯），支持多行参数列表
    fn_decl_re = re.compile(
        r"(?m)^[ \t]*(?:extern[ \t]+)?[A-Za-z_][A-Za-z0-9_ \t\*]*\b(yw_[A-Za-z0-9_]+)[ \t]*\([^;{}]*\)[ \t]*;",
        re.S,
    )

    total_exports = 0
    tagged_hooks = 0
    gtype_skips = 0
    orphans: list[str] = []

    for rel_h in sorted(target_headers):
        full_h = os.path.join(repo_root, rel_h)
        with open(full_h, "r", encoding="utf-8", errors="ignore") as fp:
            raw_h = fp.read()
        clean_h = _blank_objc_blocks_preserve_offsets(prod_texts[rel_h])
        stem = rel_h[:-2]
        own_set = {rel_h, stem + ".c", stem + ".m", stem + ".mm", stem + ".cpp"}
        seen_in_hdr: set[str] = set()

        # 识别同头文件中被生产代码实际调用的 static inline 函数所调用的导出符号
        inline_callees = _extract_inline_callees(raw_h, sym_tok_re)
        inline_called_syms: set[str] = set()
        if inline_callees:
            live_inlines: set[str] = set()
            for inl_name in inline_callees:
                if inl_name.startswith("yw_"):
                    is_live = any(
                        inl_name in syms for rpath, syms in prod_syms.items() if rpath not in own_set
                    )
                else:
                    pat = re.compile(rf"\b{re.escape(inl_name)}\b")
                    is_live = any(
                        pat.search(txt) is not None for rpath, txt in prod_texts.items() if rpath not in own_set
                    )
                if is_live:
                    live_inlines.add(inl_name)
            queue = list(live_inlines)
            while queue:
                cur = queue.pop()
                for callee in inline_callees.get(cur, ()):
                    inline_called_syms.add(callee)
                    if callee in inline_callees and callee not in live_inlines:
                        live_inlines.add(callee)
                        queue.append(callee)

        for m in fn_decl_re.finditer(clean_h):
            decl = m.group(0).strip()
            if re.search(r"\b(typedef|static|return)\b", decl):
                continue
            sym = m.group(1)
            if sym in seen_in_hdr:
                continue
            seen_in_hdr.add(sym)
            total_exports += 1

            # GObject / IBus G_DEFINE_TYPE 生成的 *_get_type 符号自动放行
            if sym.endswith("_get_type") or sym in gobject_generated:
                gtype_skips += 1
                continue

            # 检查紧邻前文注释（自上一条 ; / { / } 之后至声明结束）是否显式标注 YW_TEST_HOOK
            prev_boundary = max(
                clean_h.rfind(";", 0, m.start()),
                clean_h.rfind("{", 0, m.start()),
                clean_h.rfind("}", 0, m.start()),
            )
            prefix_raw = raw_h[(prev_boundary + 1 if prev_boundary >= 0 else 0): m.end()]
            if "YW_TEST_HOOK" in prefix_raw:
                tagged_hooks += 1
                continue

            has_prod_caller = (
                sym in inline_called_syms
                or any(sym in syms for rpath, syms in prod_syms.items() if rpath not in own_set)
            )
            if not has_prod_caller:
                orphans.append(f"{rel_h}: {sym}")

    if orphans:
        print("[yiwei] FAIL: unreferenced or untagged test-only exported symbols detected:", file=sys.stderr)
        for item in orphans:
            print("      " + item + " (delete dead API or annotate with /* YW_TEST_HOOK */)", file=sys.stderr)
        return orphans

    print(
        f"PASS  prod-orphan gate: {total_exports} exported yw_* APIs in src/**/*.h + shell/**/*.h "
        f"({total_exports - tagged_hooks - gtype_skips} prod-referenced, "
        f"{tagged_hooks} explicit YW_TEST_HOOK, {gtype_skips} GObject/G_DEFINE_TYPE, 0 orphans)"
    )
    return []


def find_dm_root(explicit: str | None) -> tuple[str | None, str | None]:
    """定位 DM v3.5.0+ 根目录与可选的 check_bld.py；缺失时返回 None 而非崩溃。"""
    candidates: list[str] = []
    if explicit:
        candidates.append(explicit)
    env_dm = os.environ.get("DM_ROOT", "").strip()
    if env_dm:
        candidates.append(env_dm)
    for sibling in ("DM", "dm", "DM_simple"):
        candidates.append(os.path.normpath(os.path.join(REPO_ROOT, "..", sibling)))

    header_only_root: str | None = None
    for cand in candidates:
        abs_cand = os.path.abspath(cand)
        check_bld = os.path.join(abs_cand, "test", "bld", "check_bld.py")
        if os.path.isfile(check_bld):
            return abs_cand, check_bld
        dm_inc = os.path.join(abs_cand, "public", "core", "dm", "include")
        if header_only_root is None and os.path.isdir(dm_inc):
            header_only_root = abs_cand
    return header_only_root, None


def run_step(title: str, cmd: list[str], cwd: str = REPO_ROOT) -> None:
    print(f"[yiwei] === {title} ===")
    res = subprocess.run(cmd, cwd=cwd)
    if res.returncode != 0:
        print(f"[yiwei] FAIL: {title} (exit {res.returncode})", file=sys.stderr)
        sys.exit(res.returncode)


def check_cpp20_proto(
    dm_root: str | None,
    skipped_warns: list[str] | None = None,
    schema_json: str | None = None,
) -> list[str]:
    print("[yiwei] === C++20 proto header hygiene & schema parity ===")
    failures: list[str] = []
    src_root = os.path.join(REPO_ROOT, "src")
    proto_dir = os.path.join(src_root, "proto")

    dm_inc = os.path.join(dm_root, "public", "core", "dm", "include") if dm_root else ""
    uv_inc = os.path.join(dm_root, "public", "core", "libuv", "include") if dm_root else ""
    if not dm_root or not os.path.isdir(dm_inc):
        msg = f"C++20 header syntax probe skipped (DM headers not found: {dm_inc or '../DM'})"
        print(f"WARN  skip C++20 header hygiene ({msg})")
        if skipped_warns is not None:
            skipped_warns.append(msg)
    else:
        cxx = shutil.which(os.environ.get("CXX", "").strip() or "clang++") or shutil.which("g++")
        if not cxx:
            print("[yiwei] FAIL: no C++20 compiler found", file=sys.stderr)
            failures.append("C++20 hygiene: no C++20 compiler found")
        else:
            hdr_list = []
            for dirpath, _dirs, files in os.walk(src_root):
                for fname in sorted(files):
                    if fname.endswith(".h"):
                        hdr_list.append(os.path.relpath(os.path.join(dirpath, fname), src_root).replace("\\", "/"))
            extra_inc: list[str] = []
            if os.path.isdir(uv_inc):
                extra_inc.append(f"-I{uv_inc}")
            yyjson_dm_inc = os.path.join(dm_root, "public", "ext", "third_party", "yyjson", "src")
            if os.path.isdir(yyjson_dm_inc):
                extra_inc.extend(["-isystem", yyjson_dm_inc])
            for hdr in sorted(hdr_list):
                probe = f'#include "{hdr}"\nint yw_probe() {{ int in = 1, out = 2, io = 3; return in + out + io; }}\n'
                cmd = [
                    cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror",
                    f"-I{dm_inc}", *extra_inc, f"-I{src_root}", f"-I{proto_dir}",
                    "-fsyntax-only", "-x", "c++", "-",
                ]
                res = subprocess.run(cmd, input=probe, text=True, capture_output=True)
                if res.returncode != 0:
                    print(res.stderr or res.stdout, file=sys.stderr)
                    print(f"[yiwei] FAIL: C++20 hygiene failed on src/{hdr}", file=sys.stderr)
                    failures.append(f"C++20 hygiene failed on src/{hdr}")
                    break
                print(f"PASS  C++20 hygiene: src/{hdr}")

    # Guard D-01: no file under src/ may call dm_main() or reference DM_SYS_OP_MOD
    src_dir = os.path.join(REPO_ROOT, "src")
    d01_bad = []
    for dirpath, _dirs, files in os.walk(src_dir):
        for fname in sorted(files):
            if not fname.endswith((".c", ".h")):
                continue
            full = os.path.join(dirpath, fname)
            rpath = os.path.relpath(full, REPO_ROOT).replace("\\", "/")
            with open(full, "r", encoding="utf-8", errors="ignore") as fp:
                txt = fp.read()
            clean = re.sub(r"/\*.*?\*/|//[^\n]*", "", txt, flags=re.S)
            if re.search(r"\bdm_main\s*\(", clean):
                d01_bad.append(f"{rpath}: forbidden dm_main() call")
            if re.search(r"\bDM_SYS_OP_MOD\b", clean):
                d01_bad.append(f"{rpath}: forbidden DM_SYS_OP_MOD reference")
    if d01_bad:
        print("[yiwei] FAIL: D-01 security guard failed:", file=sys.stderr)
        for item in d01_bad:
            print("      " + item, file=sys.stderr)
        failures.append(f"D-01 guard ({len(d01_bad)} violations)")
    else:
        print("PASS  D-01 guard: src/** has zero dm_main() calls and zero DM_SYS_OP_MOD references")

    # Verify JSON schema bidirectional parity when an IPC schema JSON path is explicitly provided
    schema_path = schema_json or os.environ.get("YW_IPC_SCHEMA_JSON", "").strip()
    if schema_path and os.path.isfile(schema_path):
        with open(schema_path, "r", encoding="utf-8") as fp:
            schema = json.load(fp)
        hdr_text = ""
        for hdr in ("yw_err.h", "yw_ipc_proto.h"):
            with open(os.path.join(proto_dir, hdr), "r", encoding="utf-8") as fp:
                hdr_text += fp.read() + "\n"
        clean_hdr = re.sub(r"/\*.*?\*/|//[^\n]*", "", hdr_text, flags=re.S)

        def parse_int_val(raw: str) -> int:
            return int(raw.rstrip("uU"), 0)

        # Build canonical maps from schema JSON
        json_ops = {op["name"]: parse_int_val(op["id"]) for op in schema["ops"]}
        json_topics = {tp["name"]: parse_int_val(tp["id"]) for tp in schema["topics"]}
        json_tags = {k: parse_int_val(v["id"]) for k, v in schema["tags"].items()}
        json_errs = {k: int(v) for k, v in schema["errors"].items()}
        json_subops: dict[str, int] = {}
        drift: list[str] = []
        for op in schema["ops"]:
            for t in op.get("req_tags", []) + op.get("resp_tags", []):
                if t not in json_tags:
                    drift.append(f"schema op {op['name']} references undefined tag {t}")
            if "sub_ops" in op:
                # e.g. YW_OP_SETTINGS_UPDATE -> prefix YW_SUBOP_SETTINGS_
                parts = op["name"].split("_")
                domain = parts[2] if len(parts) >= 3 else ""
                for sub_k, sub_v in op["sub_ops"].items():
                    json_subops[f"YW_SUBOP_{domain}_{sub_k}"] = int(sub_v)
        for tp in schema["topics"]:
            for t in tp.get("tags", []):
                if t not in json_tags:
                    drift.append(f"schema topic {tp['name']} references undefined tag {t}")

        # Parse all enum definitions from headers (reverse scan)
        hdr_ops = {
            m.group(1): parse_int_val(m.group(2))
            for m in re.finditer(r"\b(YW_OP_[A-Z0-9_]+)\s*=\s*(0x[0-9A-Fa-f]+|[0-9]+)u?\b", clean_hdr)
        }
        hdr_topics = {
            m.group(1): parse_int_val(m.group(2))
            for m in re.finditer(r"\b(YW_TOPIC_[A-Z0-9_]+)\s*=\s*(0x[0-9A-Fa-f]+|[0-9]+)u?\b", clean_hdr)
        }
        hdr_tags = {
            m.group(1): parse_int_val(m.group(2))
            for m in re.finditer(r"\b(YW_T_[A-Z0-9_]+)\s*=\s*(0x[0-9A-Fa-f]+|[0-9]+)u?\b", clean_hdr)
        }
        hdr_subops = {
            m.group(1): parse_int_val(m.group(2))
            for m in re.finditer(r"\b(YW_SUBOP_[A-Z0-9_]+)\s*=\s*(0x[0-9A-Fa-f]+|[0-9]+)u?\b", clean_hdr)
        }
        hdr_errs = {
            m.group(1): int(m.group(2))
            for m in re.finditer(r"\b(YW_ERR_[A-Z0-9_]+)\s*=\s*(-?[0-9]+)\b", clean_hdr)
        }

        def compare_maps(kind: str, jmap: dict[str, int], hmap: dict[str, int]) -> None:
            for name, jval in sorted(jmap.items()):
                if name not in hmap:
                    drift.append(f"{kind} missing in header: {name}={jval}")
                elif hmap[name] != jval:
                    drift.append(f"{kind} value mismatch: {name} json={jval} hdr={hmap[name]}")
            for name, hval in sorted(hmap.items()):
                if name not in jmap:
                    drift.append(f"{kind} missing in schema JSON: {name}={hval}")

        compare_maps("op", json_ops, hdr_ops)
        compare_maps("subop", json_subops, hdr_subops)
        compare_maps("topic", json_topics, hdr_topics)
        compare_maps("tag", json_tags, hdr_tags)
        compare_maps("err", json_errs, hdr_errs)

        if drift:
            print("[yiwei] FAIL: bidirectional schema parity drifted:", file=sys.stderr)
            for item in drift[:30]:
                print("      " + item, file=sys.stderr)
            failures.append(f"bidirectional schema parity ({len(drift)} drifted items)")
        else:
            print(
                f"PASS  schema parity (bidirectional): {len(json_ops)} ops, {len(json_subops)} sub_ops, "
                f"{len(json_topics)} topics, {len(json_tags)} tags, {len(json_errs)} errors"
            )
    return failures


def find_clang_tidy() -> str:
    env_tidy = os.environ.get("CLANG_TIDY", "").strip()
    if env_tidy:
        found = shutil.which(env_tidy) or (env_tidy if os.path.isfile(env_tidy) else "")
        if not found:
            print(f"[yiwei] FAIL: CLANG_TIDY='{env_tidy}' not found", file=sys.stderr)
            sys.exit(1)
        return found
    dev_bin_tidy = os.path.normpath(os.path.join(REPO_ROOT, "..", "..", "bin", "clang-tidy"))
    for cand in (
        shutil.which("clang-tidy"),
        dev_bin_tidy,
        "/opt/homebrew/opt/llvm/bin/clang-tidy",
        "/usr/local/opt/llvm/bin/clang-tidy",
    ):
        if cand and os.path.isfile(cand):
            return cand
    print("[yiwei] FAIL: clang-tidy not found (install LLVM clang-tidy or set CLANG_TIDY)", file=sys.stderr)
    sys.exit(1)


def run_clang_tidy(build_dir: str) -> None:
    print("[yiwei] === clang-tidy static analysis (src/**/*.c) ===")
    tidy = find_clang_tidy()
    compdb = os.path.join(build_dir, "compile_commands.json")
    if not os.path.isfile(compdb):
        print(f"[yiwei] FAIL: compile_commands.json not found at {compdb}", file=sys.stderr)
        sys.exit(1)
    src_root = os.path.join(REPO_ROOT, "src")
    c_files: list[str] = []
    for dirpath, _dirs, files in os.walk(src_root):
        for fname in sorted(files):
            if fname.endswith(".c"):
                c_files.append(os.path.join(dirpath, fname))
    c_files.sort()
    if not c_files:
        print("[yiwei] FAIL: no C source files found under src/", file=sys.stderr)
        sys.exit(1)
    print(f"[yiwei] lint: {tidy} -p {build_dir} ({len(c_files)} files)")
    passed = 0
    failed = 0
    for fpath in c_files:
        rel_p = os.path.relpath(fpath, REPO_ROOT).replace("\\", "/")
        res = subprocess.run(
            [tidy, "--quiet", "-p", build_dir, "--warnings-as-errors=*", fpath],
            cwd=REPO_ROOT,
            text=True,
            capture_output=True,
        )
        if res.returncode == 0:
            passed += 1
            print(f"PASS  {rel_p}")
        else:
            failed += 1
            print(f"FAIL  {rel_p}", file=sys.stderr)
            if res.stdout.strip():
                print(res.stdout.rstrip(), file=sys.stderr)
            if res.stderr.strip():
                print(res.stderr.rstrip(), file=sys.stderr)
    print(f"==== clang-tidy: {passed} passed, {failed} failed ====")
    if failed != 0:
        sys.exit(1)


SPDX_SCAN_DIRS = ("src", "shell", "test", "tools", "oss", "packaging")
SPDX_SCAN_EXTS = (".c", ".h", ".cpp", ".hpp", ".m", ".mm", ".js", ".css", ".py", ".sh", ".ps1", ".nsi", ".nsh")
SPDX_REQUIRED_TAG = "SPDX-License-Identifier: Apache-2.0"


def check_version_parity(repo_root: str = REPO_ROOT) -> list[str]:
    """门禁：校验根 CMakeLists.txt 单真相源版本号与全仓关键构建/清单/资源文件严格一致。"""
    print("[yiwei] === Version single-source-of-truth parity gate ===")
    drifts: list[str] = []

    root_cmake = os.path.join(repo_root, "CMakeLists.txt")
    try:
        with open(root_cmake, "r", encoding="utf-8") as fp:
            cmake_txt = fp.read()
    except OSError as exc:
        msg = f"CMakeLists.txt: read error ({exc})"
        print(f"[yiwei] FAIL: {msg}", file=sys.stderr)
        return [msg]

    m_ver = re.search(
        r"project\s*\(\s*Yiwei_C\b[^)]*\bVERSION\s+([0-9]+\.[0-9]+\.[0-9]+)\b",
        cmake_txt,
        flags=re.S,
    )
    if not m_ver:
        msg = "CMakeLists.txt: failed to parse project(Yiwei_C VERSION X.Y.Z)"
        print(f"[yiwei] FAIL: {msg}", file=sys.stderr)
        return [msg]

    ver = m_ver.group(1)
    ver4 = f"{ver}.0"
    v_major, v_minor, v_patch = ver.split(".")

    def _read(rel: str) -> str | None:
        full = os.path.join(repo_root, *rel.split("/"))
        if not os.path.isfile(full):
            drifts.append(f"{rel}: missing file")
            return None
        with open(full, "r", encoding="utf-8", errors="ignore") as fp:
            return fp.read()

    # 1) shell/win/CMakeLists.txt (standalone VERSION)
    win_cmake = _read("shell/win/CMakeLists.txt")
    if win_cmake is not None:
        m = re.search(
            r"project\s*\(\s*YiweiWinShell\b[^)]*\bVERSION\s+([0-9]+\.[0-9]+\.[0-9]+)\b",
            win_cmake,
            flags=re.S,
        )
        if not m or m.group(1) != ver:
            drifts.append(
                f"shell/win/CMakeLists.txt: VERSION={m.group(1) if m else 'MISSING'} != {ver}"
            )

    # 2) src/daemon.h (fallback YW_VERSION_STR / YW_DAEMON_VERSION)
    daemon_h = _read("src/daemon.h")
    if daemon_h is not None:
        m = re.search(r'#define\s+YW_VERSION_STR\s+"([0-9]+\.[0-9]+\.[0-9]+)"', daemon_h)
        if not m:
            m = re.search(r'#define\s+YW_DAEMON_VERSION\s+"([0-9]+\.[0-9]+\.[0-9]+)"', daemon_h)
        if not m or m.group(1) != ver:
            drifts.append(f"src/daemon.h: fallback version={m.group(1) if m else 'MISSING'} != {ver}")

    # 3) shell/win/yiwei_tray*.manifest (version="X.Y.Z.0")
    for mf_rel in ("shell/win/yiwei_tray.manifest", "shell/win/yiwei_tray_uiaccess.manifest"):
        mf_txt = _read(mf_rel)
        if mf_txt is not None:
            m = re.search(
                r'<assemblyIdentity[^>]*name="Yiwei\.Tray"[^>]*version="([0-9]+\.[0-9]+\.[0-9]+\.[0-9]+)"',
                mf_txt,
                flags=re.S,
            )
            if not m or m.group(1) != ver4:
                drifts.append(f"{mf_rel}: version={m.group(1) if m else 'MISSING'} != {ver4}")

    # 4) shell/win/yw_win_res.rc & shell/win/yw_tsf_res.rc (VS_VERSION_INFO + YW_VERSION_* fallbacks)
    for rc_rel in ("shell/win/yw_win_res.rc", "shell/win/yw_tsf_res.rc"):
        rc_txt = _read(rc_rel)
        if rc_txt is not None:
            if "VS_VERSION_INFO" not in rc_txt or "FILEVERSION" not in rc_txt or "PRODUCTVERSION" not in rc_txt:
                drifts.append(f"{rc_rel}: missing VS_VERSION_INFO / FILEVERSION / PRODUCTVERSION")
            else:
                m_maj = re.search(r"#define\s+YW_VERSION_MAJOR\s+([0-9]+)", rc_txt)
                m_min = re.search(r"#define\s+YW_VERSION_MINOR\s+([0-9]+)", rc_txt)
                m_pat = re.search(r"#define\s+YW_VERSION_PATCH\s+([0-9]+)", rc_txt)
                m_str = re.search(r'#define\s+YW_VERSION_STR\s+"([0-9]+\.[0-9]+\.[0-9]+)"', rc_txt)
                got_tuple = (
                    m_maj.group(1) if m_maj else "?",
                    m_min.group(1) if m_min else "?",
                    m_pat.group(1) if m_pat else "?",
                )
                if got_tuple != (v_major, v_minor, v_patch):
                    drifts.append(
                        f"{rc_rel}: YW_VERSION_{{MAJOR,MINOR,PATCH}}={'.'.join(got_tuple)} != {ver}"
                    )
                if not m_str or m_str.group(1) != ver:
                    drifts.append(
                        f"{rc_rel}: YW_VERSION_STR={m_str.group(1) if m_str else 'MISSING'} != {ver}"
                    )

    # 5) shell/mac/Info.plist & shell/mac/Info-Tools.plist
    for pl_rel in ("shell/mac/Info.plist", "shell/mac/Info-Tools.plist"):
        pl_full = os.path.join(repo_root, *pl_rel.split("/"))
        if not os.path.isfile(pl_full):
            drifts.append(f"{pl_rel}: missing file")
            continue
        try:
            with open(pl_full, "rb") as fp:
                pl_data = plistlib.load(fp)
            got = str(pl_data.get("CFBundleShortVersionString", ""))
            if got != ver:
                drifts.append(f"{pl_rel}: CFBundleShortVersionString={got!r} != {ver!r}")
        except Exception as exc:
            drifts.append(f"{pl_rel}: plist parse error ({exc})")

    # 6) packaging/linux/yiwei.xml.in
    xml_txt = _read("packaging/linux/yiwei.xml.in")
    if xml_txt is not None:
        m = re.search(r"<version>\s*([0-9]+\.[0-9]+\.[0-9]+)\s*</version>", xml_txt)
        if not m or m.group(1) != ver:
            drifts.append(
                f"packaging/linux/yiwei.xml.in: <version>={m.group(1) if m else 'MISSING'} != {ver}"
            )

    if drifts:
        print(f"[yiwei] FAIL: version parity gate failed (truth={ver}, {len(drifts)} drift(s)):", file=sys.stderr)
        for item in drifts:
            print("      " + item, file=sys.stderr)
        return drifts

    print(f"PASS  version parity gate: 9/9 version anchors aligned with CMakeLists.txt ({ver})")
    return []


def check_spdx_headers(repo_root: str = REPO_ROOT) -> list[str]:
    """门禁：自有代码文件 100% 携带 SPDX-License-Identifier: Apache-2.0 头。"""
    print("[yiwei] === SPDX-License-Identifier: Apache-2.0 header gate ===")
    checked = 0
    missing: list[str] = []
    for top in SPDX_SCAN_DIRS:
        top_dir = os.path.join(repo_root, top)
        if not os.path.isdir(top_dir):
            continue
        for dirpath, dirnames, files in os.walk(top_dir):
            dirnames[:] = sorted(d for d in dirnames if not d.startswith("build") and d != "__pycache__")
            for fname in sorted(files):
                if not fname.endswith(SPDX_SCAN_EXTS):
                    continue
                full = os.path.join(dirpath, fname)
                rpath = os.path.relpath(full, repo_root).replace("\\", "/")
                checked += 1
                try:
                    with open(full, "r", encoding="utf-8", errors="ignore") as fp:
                        head = "".join(fp.readline() for _ in range(30))
                except OSError as exc:
                    missing.append(f"{rpath} (read error: {exc})")
                    continue
                if SPDX_REQUIRED_TAG not in head:
                    missing.append(rpath)

    if missing:
        print(
            f"[yiwei] FAIL: SPDX header gate failed ({len(missing)}/{checked} missing '{SPDX_REQUIRED_TAG}'):",
            file=sys.stderr,
        )
        for item in missing[:50]:
            print("      " + item, file=sys.stderr)
        return missing

    print(f"PASS  SPDX header gate: {checked}/{checked} (100%) own source files carry '{SPDX_REQUIRED_TAG}'")
    return []


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description="Yiwei_C full verification pipeline")
    parser.add_argument("--dm-root", default=None, help="Path to DM v3.5.0+ root")
    parser.add_argument(
        "--with-dm-bld",
        action="store_true",
        help="Opt-in: also run upstream DM test/bld/check_bld.py static gates",
    )
    parser.add_argument("--schema-json", default=None, help="Optional IPC schema JSON for bidirectional parity check")
    parser.add_argument("--check-only", action="store_true", help="Run static + GPL + header + SPDX gates only")
    parser.add_argument("--build-dir", default=os.path.join(REPO_ROOT, "build"), help="CMake build directory")
    args = parser.parse_args(argv)

    dm_root, check_bld = find_dm_root(args.dm_root)
    skipped_warns: list[str] = []

    # 1) Optional upstream DM 22 static gates (explicit opt-in via --with-dm-bld)
    if args.with_dm_bld:
        if check_bld and os.path.isfile(check_bld):
            run_step("DM 22 static gates (check_bld.py --root)", [sys.executable, check_bld, "--root", REPO_ROOT])
        else:
            expected_bld = (
                os.path.join(dm_root, "test", "bld", "check_bld.py")
                if dm_root
                else os.path.normpath(os.path.join(REPO_ROOT, "..", "DM", "test", "bld", "check_bld.py"))
            )
            print(f"[yiwei] FAIL: --with-dm-bld requested but check_bld.py not found: {expected_bld}", file=sys.stderr)
            return 1

    # 2) Apache-2.0 / anti-GPL / anti-pickle gate
    run_step("OSS/GPL/Pickle gate (oss/check_gpl.py)", [sys.executable, os.path.join(REPO_ROOT, "oss", "check_gpl.py"), "--root", REPO_ROOT])

    # 3) C++20 proto hygiene + D-01 + optional schema parity
    gate_failures: list[str] = []
    gate_failures.extend(check_cpp20_proto(dm_root, skipped_warns, schema_json=args.schema_json))

    # 4) File-size redlines + >1800L ratchet + >200L long-function warn + legacy-track ban + production-orphan export gate + SPDX gate
    if check_file_size_redlines(REPO_ROOT):
        gate_failures.append("file-size redlines / ratchet")
    check_long_functions_warn(REPO_ROOT)
    if check_legacy_regressions(REPO_ROOT):
        gate_failures.append("legacy-track regression ban")
    if check_prod_orphans(REPO_ROOT):
        gate_failures.append("production-orphan export gate")
    if check_spdx_headers(REPO_ROOT):
        gate_failures.append("SPDX-License-Identifier header gate")
    if check_version_parity(REPO_ROOT):
        gate_failures.append("version parity gate")

    if gate_failures:
        print(
            f"[yiwei] verify: FAILED ({len(gate_failures)} gate(s): {'; '.join(gate_failures)})",
            file=sys.stderr,
        )
        return 1

    if args.check_only:
        if skipped_warns:
            print(f"[yiwei] verify (--check-only): PASSED WITH {len(skipped_warns)} WARN ({'; '.join(skipped_warns)})")
        else:
            print("[yiwei] verify (--check-only): ALL PASSED")
        return 0

    if not dm_root:
        print("[yiwei] FAIL: DM v3.5.0+ root not found (pass --dm-root or set DM_ROOT)", file=sys.stderr)
        sys.exit(1)

    # 4) CMake Debug -Werror build + CTest
    gen = os.environ.get("GENERATOR") or ("Ninja" if shutil.which("ninja") else "")
    cfg_cmd = [
        "cmake", "-S", REPO_ROOT, "-B", args.build_dir,
        "-DCMAKE_BUILD_TYPE=Debug",
        f"-DDM_ROOT={dm_root}",
    ]
    if gen:
        cfg_cmd += ["-G", gen]
    run_step("CMake Debug configure", cfg_cmd)
    run_step("CMake Debug build (-Wall -Wextra -Werror)", ["cmake", "--build", args.build_dir])
    run_clang_tidy(args.build_dir)
    run_step("CTest suite", ["ctest", "--test-dir", args.build_dir, "--output-on-failure"])

    print("[yiwei] verify: ALL PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
