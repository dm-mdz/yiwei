/**
 ******************************************************************************
 * @file    yw_fix.h
 * @brief   无全局态统计拼音纠错模块（SLUB 托管、≤3ms 预算、插于首选后不抢首位）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_FIX_H
#define YW_FIX_H

#include <dm/type.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_FIX_BYPASS_LEN 40u  /* 超过 40B 连续拼音自动旁路纠错 */
#define YW_FIX_BUDGET_US 3000u /* 单次纠错最大时间预算 3ms */

/* 不透明统计纠错上下文（零静态可变状态） */
typedef struct yw_fix_ctx yw_fix_ctx_t;

/* 纠错建议输出 */
typedef struct yw_fix_result
{
  bool_t bFound;
  char acFixedPinyin[YW_FIX_BYPASS_LEN + 8u]; /* 纠正后的规范拼音（用于入个人词库） */
  char acText[128];                           /* 纠错产出的默认高频中文候选 */
  int32 i32Score;                             /* 置信度得分 */
} yw_fix_result_st;

/* 从 pinyin_simp.dict.yaml 加载无全局态纠错索引 */
int yw_fix_create(dm_in const char *pcDictPath, dm_out yw_fix_ctx_t **ppstOut);

/* 销毁纠错索引并彻底释放所有 YW_MEM_TAG_FIX 内存块（允许 NULL） */
void yw_fix_destroy(dm_io yw_fix_ctx_t *pstCtx);

/* 为输入拼音计算单处手误纠正建议（<3B 或 >40B 自动旁路，单次 ≤3ms） */
int yw_fix_suggest(dm_io yw_fix_ctx_t *pstCtx, dm_in const char *pcRawCode,
                   dm_in const char *pcRimeTop1, dm_out yw_fix_result_st *pstOut);

#ifdef __cplusplus
}
#endif

#endif /* YW_FIX_H */
