/**
 ******************************************************************************
 * @file    yw_dict_tsv.h
 * @brief   Rime 拼音词表 TSV 正文定位、条目解析与音节切分公共辅助（yw_fix / yw_rerank 共用）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_DICT_TSV_H
#define YW_DICT_TSV_H

#include <dm/type.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* 词表单行就地解析视图（指针指向原始 TSV 缓冲，pcCode 已原地补 '\0'） */
typedef struct yw_dict_tsv_entry
{
  char *pcCode;
  int iLen;
  double dWeight;
  char *pcText;
  int iTextLen;
} yw_dict_tsv_entry_st;

/* 定位 YAML 头结束标记（\n...\n 或 \r\n...\r\n）之后的 TSV 正文起点；未找到返回 NULL */
char *yw_dict_tsv_find_body(dm_io char *pcRaw);

/* 就地解析词表 TSV 正文，按 iMemTag 分配条目数组（调用方须用 dm_free_tag 释放） */
int yw_dict_tsv_parse_entries(dm_io char *pcBody, dm_in int iMemTag,
                              dm_out yw_dict_tsv_entry_st **ppstEntries, dm_out int *piCount,
                              dm_out double *pdTotal);

/* 按空格切分拼音串至最多 8 个音节并过滤非法音节；至少 1 个合法音节返回 DM_TRUE */
bool_t yw_dict_tsv_split_syls(dm_in char *pcCode, dm_out char *apcSyl[8], dm_out int aiLen[8],
                              dm_out int *piCount);

#ifdef __cplusplus
}
#endif

#endif /* YW_DICT_TSV_H */
