/**
 ******************************************************************************
 * @file    yw_hotword.h
 * @brief   专名保护表单真相源（手动 500 条 + 个人词库 Top-200 合并，0600 原子落盘，主线程访问）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_HOTWORD_H
#define YW_HOTWORD_H

#include <stddef.h>
#include <dm/type.h>
#include "../proto/yw_err.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_HOTWORD_MANUAL_MAX 500u
#define YW_HOTWORD_AUTO_MAX 200u
#define YW_HOTWORD_WORD_MAX_CHARS 32u
#define YW_HOTWORD_WORD_MAX_BYTES 128u

/* 专名保护表不透明句柄 */
typedef struct yw_hotword yw_hotword_t;

/* 创建专名保护表并从 pcJsonPath 加载（文件缺失或损坏时安全回落空表） */
int yw_hotword_create(dm_in const char *pcJsonPath, dm_out yw_hotword_t **ppstOut);

/* 销毁专名保护表并释放全部 YW_MEM_TAG_HOTWORD 托管内存 */
void yw_hotword_destroy(dm_io yw_hotword_t *pstHw);

/* 新增或去重更新单条手动专名（<=32 UTF-8 码点、禁控制字符、上限 500 条），0600 原子落盘 */
int yw_hotword_upsert(dm_io yw_hotword_t *pstHw, dm_in const char *pcWord,
                      dm_out uint32 *pu32VerOut);

/* 删除指定手动专名并 0600 原子落盘（不存在返回 DM_NOT_FOUND） */
int yw_hotword_delete(dm_io yw_hotword_t *pstHw, dm_in const char *pcWord,
                      dm_out uint32 *pu32VerOut);

/* YW_TEST_HOOK: 同步个人词库 Top-200 自动专名（仅驻留内存与手动表合并去重） */
int yw_hotword_sync_auto_top(dm_io yw_hotword_t *pstHw, dm_in const char (*paacWords)[64],
                             dm_in uint32 u32Count);

/* 合并手动表与自动 Top-200 去重输出逗号分隔提示词列表，并返回单调版本号 */
int yw_hotword_format_prompt_list(dm_in const yw_hotword_t *pstHw, dm_out char *pcBuf,
                                  dm_in size_t uCap, dm_out uint32 *pu32VerOut);

/* 查询当前手动专名条数 */
uint32 yw_hotword_manual_count(dm_in const yw_hotword_t *pstHw);

/* 查询当前自动 Top-200 条数 */
uint32 yw_hotword_auto_count(dm_in const yw_hotword_t *pstHw);

/* 按下标读取手动专名（只读借用指针，越界返回 NULL） */
const char *yw_hotword_manual_at(dm_in const yw_hotword_t *pstHw, dm_in uint32 u32Idx);

/* 查询当前专名表单调版本号 */
uint32 yw_hotword_version(dm_in const yw_hotword_t *pstHw);

#ifdef __cplusplus
}
#endif

#endif /* YW_HOTWORD_H */
