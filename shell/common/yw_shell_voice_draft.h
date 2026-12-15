/**
 ******************************************************************************
 * @file    yw_shell_voice_draft.h
 * @brief   三端外壳共用纯内存 5 条防丢语音草稿环（纯 C11，单条 <= 32KB，0 落盘，退出擦零）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_SHELL_VOICE_DRAFT_H
#define YW_SHELL_VOICE_DRAFT_H

#include <dm/type.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_SHELL_VOICE_DRAFT_MAX_ITEMS 5u
#define YW_SHELL_VOICE_DRAFT_MAX_BYTES 32768u

typedef struct yw_shell_voice_draft_entry
{
  uint64 u64UtterID;
  char acTimeHHMM[8];
  char *pcText;
  size_t uLen;
} yw_shell_voice_draft_entry_st;

typedef struct yw_shell_voice_draft_ring
{
  yw_shell_voice_draft_entry_st astEntries[YW_SHELL_VOICE_DRAFT_MAX_ITEMS];
  uint32 u32Count;
} yw_shell_voice_draft_ring_st;

void yw_shell_voice_draft_init(dm_out yw_shell_voice_draft_ring_st *pstRing);
void yw_shell_voice_draft_fini(dm_io yw_shell_voice_draft_ring_st *pstRing);
void yw_shell_voice_draft_clear(dm_io yw_shell_voice_draft_ring_st *pstRing);

/* 追加一段语音最终文本（同 u64UtterID 自动归并至同一槽并置顶，按 UTF-8 码点安全截断 <= 32KB） */
void yw_shell_voice_draft_append(dm_io yw_shell_voice_draft_ring_st *pstRing,
                                 dm_in uint64 u64UtterID, dm_in const char *pcSegUtf8);

/* 记录非空部分/取消语音草稿（过滤纯空白，与最新条目去重，同 u64UtterID 不覆盖更长终稿） */
void yw_shell_voice_draft_record_partial(dm_io yw_shell_voice_draft_ring_st *pstRing,
                                         dm_in uint64 u64UtterID, dm_in const char *pcPartialUtf8);

/* 整句覆盖指定 u64UtterID（允许更短文本且不刷时间戳并置顶；不存在则新建条目） */
void yw_shell_voice_draft_replace_full(dm_io yw_shell_voice_draft_ring_st *pstRing,
                                       dm_in uint64 u64UtterID, dm_in const char *pcFullUtf8);

uint32 yw_shell_voice_draft_count(dm_in const yw_shell_voice_draft_ring_st *pstRing);
const yw_shell_voice_draft_entry_st *
yw_shell_voice_draft_get(dm_in const yw_shell_voice_draft_ring_st *pstRing, dm_in uint32 u32Idx);

/* 统计 UTF-8 文本字符（Unicode 码点）数，供菜单展示「共 N 字」 */
size_t yw_shell_voice_draft_char_count(dm_in const char *pcUtf8);

/* 生成单行菜单预览摘要（换行压平为空格，bTrimEdges!=0 时裁剪首尾空白，按完整码点截断并补省略号） */
void yw_shell_voice_draft_preview(dm_in const char *pcUtf8, dm_out char *pcOut, dm_in size_t uCap,
                                  dm_in size_t uMaxChars, dm_in int bTrimEdges);

#ifdef __cplusplus
}
#endif

#endif /* YW_SHELL_VOICE_DRAFT_H */
