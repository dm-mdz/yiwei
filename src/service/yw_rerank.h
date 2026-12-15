/**
 ******************************************************************************
 * @file    yw_rerank.h
 * @brief   小词库词频整句重排模块（仅 YW_DICT_COMPACT 启用，大词库零开销旁路）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_RERANK_H
#define YW_RERANK_H

#include <dm/type.h>
#include "yw_rime_svc.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_RERANK_BYPASS_LEN 40u /* 超过 40B 自动旁路 */

/* 不透明整句重排上下文（零静态可变状态） */
typedef struct yw_rerank_ctx yw_rerank_ctx_t;

/* 整句重排输出 */
typedef struct yw_rerank_result
{
  bool_t bFound;
  char acSentence[128];                   /* 重排后的最优整句 */
  char acPinyin[YW_PINYIN_HARD_MAX + 1u]; /* 对应规范拼音（选中时入个人库） */
  int32 i32Score;
} yw_rerank_result_st;

/* 从词频词库加载整句重排索引 */
int yw_rerank_create(dm_in const char *pcFreqDictPath, dm_out yw_rerank_ctx_t **ppstOut);

/* 销毁整句重排索引并释放所有 YW_MEM_TAG_RERANK 内存块（允许 NULL） */
void yw_rerank_destroy(dm_io yw_rerank_ctx_t *pstCtx);

/* 计算最优词频整句（仅 ≥3 音节且与 Rime 首选不同时返回 bFound=DM_TRUE） */
int yw_rerank_build(dm_io yw_rerank_ctx_t *pstCtx, dm_in const char *pcRawCode,
                    dm_in const yw_rime_snap_st *pstRimeSnap, dm_out yw_rerank_result_st *pstOut);

#ifdef __cplusplus
}
#endif

#endif /* YW_RERANK_H */
