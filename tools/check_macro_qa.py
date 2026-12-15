#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
Yiwei_C 宏观 QA 代码体量与重复度黑盒审计脚本（对齐 fa-code-macro-qa-audit）。
不看实现细节，只看 4 项宏观工程红灯指标：
  1) 模块代码量 vs 预期预算（> 1.5x 红灯打回）
  2) 跨端外壳 TLV/协议编解码重复（2+ 端各 >= 60 处 TLV 报警）
  3) 测试代码 / 业务代码比例（> 0.60 报警）
  4) 单文件过胖预警（> 1500 行提示复盘）
用法：python3 tools/check_macro_qa.py [--strict]
"""
import argparse
import pathlib
import re
import sys

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent

# 模块预算表：(显示名, 路径列表, 预期合理上限行数, 是否为在研/现行红线模块)
BUDGETS = [
    ("P2 调度底座 (yw_p2_sup+yw_sc_p2)", ["src/service/yw_p2_sup.c", "src/service/yw_p2_sup.h",
                                           "src/scenario/yw_sc_p2.c", "src/scenario/yw_sc_p2.h"], 1200, False),
    ("P2 跨机互联 (src/share)", ["src/share"], 2800, True),
    ("P2 按需截图 (src/capture)", ["src/capture"], 2000, True),
    ("P1 语音与模型 (src/service 语音域)", ["src/service/yw_manifest.c",
                                           "src/service/yw_updater.c", "src/service/yw_asr_svc.c",
                                           "src/service/yw_audio_cap.c", "src/service/yw_voice_pipe.c"], 4500, False),
]

CODE_EXTS = {".c", ".h", ".m", ".mm", ".cpp"}


def collect_files(rel_paths):
    out = []
    for rp in rel_paths:
        p = REPO_ROOT / rp
        if p.is_file():
            out.append(p)
        elif p.is_dir():
            out.extend(sorted(f for f in p.rglob("*") if f.is_file() and f.suffix in CODE_EXTS))
    return out


def count_lines(files):
    total = 0
    for f in files:
        total += len(f.read_text(encoding="utf-8", errors="ignore").splitlines())
    return total


def main():
    ap = argparse.ArgumentParser(description="Yiwei_C 宏观 QA 度量审计")
    ap.add_argument("--strict", action="store_true", help="对 P2 红线模块超 1.5x 返回非 0 退出码")
    args = ap.parse_args()

    print("=== Yiwei_C 宏观 QA 工程度量审计 ===")
    hard_fail = False

    # 1. 模块体量预算核查
    print("\n[1] 模块代码量 vs 预算（>1.5x 红灯打回）")
    for name, paths, budget, enforce in BUDGETS:
        fs = collect_files(paths)
        if not fs:
            print(f"  - {name:34s} : 未创建 (预算 <= {budget})")
            continue
        loc = count_lines(fs)
        ratio = loc / budget
        flag = "RED (>1.5x)" if ratio > 1.5 else ("WARN (>1.0x)" if ratio > 1.0 else "OK")
        print(f"  - {name:34s} : {loc:5d} / {budget:5d} ({ratio:.2f}x)  [{flag}]")
        if enforce and ratio > 1.5:
            hard_fail = True

    # 2. 跨端外壳重复 TLV 编解码检测
    print("\n[2] 跨端外壳协议编解码重复度（排查重复造轮子）")
    shell_tlv = {}
    for plat in ("common", "mac", "win", "linux"):
        fs = [f for f in collect_files([f"shell/{plat}"]) if "test_" not in f.name]
        refs = sum(len(re.findall(r"\b(?:dm_tlv_|tlv_)", f.read_text(encoding="utf-8", errors="ignore"))) for f in fs)
        loc = count_lines(fs)
        shell_tlv[plat] = refs
        print(f"  - shell/{plat:6s} : {loc:5d} 行 | TLV 调用 {refs:3d} 处")
    dup_plats = [p for p in ("mac", "win", "linux") if shell_tlv[p] >= 60]
    if len(dup_plats) >= 2:
        print(f"  !! RED 跨端重复造轮子：{dup_plats} 各自手写 >=60 处 TLV，应沉入 shell/common/")

    # 3. 测试 / 业务代码比例
    print("\n[3] 测试代码 / 业务代码比例（警戒线 0.60）")
    prod_files = collect_files(["src"]) + [f for f in collect_files(["shell"]) if "test_" not in f.name]
    test_files = collect_files(["test"]) + [f for f in collect_files(["shell"]) if "test_" in f.name]
    prod_loc, test_loc = count_lines(prod_files), count_lines(test_files)
    t_ratio = test_loc / max(1, prod_loc)
    t_flag = "WARN (>0.60)" if t_ratio > 0.60 else "OK"
    print(f"  - 业务源码: {prod_loc} 行 | 测试代码: {test_loc} 行 | 比例: {t_ratio:.2f}  [{t_flag}]")

    # 4. 超 1500 行单文件 Top 提示
    big = []
    for f in prod_files:
        n = len(f.read_text(encoding="utf-8", errors="ignore").splitlines())
        if n > 1500:
            big.append((n, str(f.relative_to(REPO_ROOT))))
    if big:
        print("\n[4] 单文件 > 1500 行提示（复盘是否揉入 1% 特例）")
        for n, rel in sorted(big, reverse=True):
            print(f"  - {rel:42s} : {n} 行")

    if args.strict and hard_fail:
        print("\n[MACRO QA] FAIL: P2 红线模块超出 1.5x 预算！")
        return 1
    print("\n[MACRO QA] DONE")
    return 0


if __name__ == "__main__":
    sys.exit(main())
