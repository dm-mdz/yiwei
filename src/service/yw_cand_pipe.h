/**
 ******************************************************************************
 * @file    yw_cand_pipe.h
 * @brief   统一 7 项候选分页、代次防陈旧点击与统一提交管线（仅专用 IME 线程调用）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_CAND_PIPE_H
#define YW_CAND_PIPE_H

#include <stddef.h>
#include <dm/type.h>
#include "../proto/yw_ipc_proto.h"
#include "yw_dict_meta.h"
#include "yw_rime_svc.h"
#include "yw_fix.h"
#include "yw_rerank.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_CAND_PAGE_SIZE 7u /* 全平台固定每页 7 项纯净候选（无 acComment） */

/* 兼容 LLD-02 简写常量别名（底层枚举复用 yw_ipc_proto.h 冻结契约） */
#define YW_CAND_RIME YW_CAND_KIND_RIME
#define YW_CAND_FIX YW_CAND_KIND_FIX
#define YW_CAND_SENT YW_CAND_KIND_SENT

/* 统一候选条目 */
typedef struct yw_cand_item
{
  yw_cand_kind_et eKind;
  uint32 u32RawGlobalIdx; /* 仅 YW_CAND_KIND_RIME 有效，支持第 3+ 页精准选词 */
  char acText[128];
  char acPinyin[YW_PINYIN_HARD_MAX + 1u];
} yw_cand_item_st;

/* 统一候选页快照（严格 0..7 项） */
typedef struct yw_cand_page
{
  bool_t bHandled;
  bool_t bClearCand;
  uint32 u32PageGen;
  uint8 u8Count;    /* 严格 0..7 */
  uint8 u8FocusIdx; /* 严格 0..(u8Count-1) */
  char acCommit[256];
  char acPreedit[256];
  yw_cand_item_st astItems[YW_CAND_PAGE_SIZE];
} yw_cand_page_st;

/* 不透明候选管线上下文 */
typedef struct yw_cand_pipe yw_cand_pipe_t;

/* 候选管线装配选项（服务实例均为借用指针） */
typedef struct yw_cand_pipe_opt
{
  yw_rime_svc_t *pstRime;     /* 必填：Rime 引擎服务 */
  yw_fix_ctx_t *pstFix;       /* 可选：无全局态统计纠错 */
  yw_rerank_ctx_t *pstRerank; /* 可选：小词库整句重排 */
  yw_dict_kind_et eDictKind;  /* 仅 YW_DICT_COMPACT 启用整句重排 */
} yw_cand_pipe_opt_st;

/* 创建统一 7 候选管线 */
int yw_cand_pipe_create(dm_in const yw_cand_pipe_opt_st *pstOpt, dm_out yw_cand_pipe_t **ppstOut);

/* 销毁统一候选管线（允许 NULL；不释放借用的子服务） */
void yw_cand_pipe_destroy(dm_io yw_cand_pipe_t *pstPipe);

/* 热切换词库模式（YW_DICT_COMPACT 开启整句重排；YW_DICT_LARGE 零开销旁路） */
void yw_cand_pipe_set_dict_kind(dm_io yw_cand_pipe_t *pstPipe, dm_in yw_dict_kind_et eKind);

/* 处理单个按键并产出统一 7 项候选页或提交结果 */
int yw_cand_pipe_on_key(dm_io yw_cand_pipe_t *pstPipe, dm_in uint32 u32Keycode,
                        dm_in uint32 u32Mods, dm_out yw_cand_page_st *pstOut);

/* 按当前页索引与代次直接选词（过时代次返回 YW_ERR_STALE_PAGE） */
int yw_cand_pipe_select(dm_io yw_cand_pipe_t *pstPipe, dm_in uint8 u8Idx, dm_in uint32 u32PageGen,
                        dm_out yw_cand_page_st *pstOut);

/* 提交当前原始拼音并清空预编辑串（用于单击 Shift 切英文 / CapsLock / 未移焦点按 Enter） */
int yw_cand_pipe_commit_raw_and_clear(dm_io yw_cand_pipe_t *pstPipe, dm_out char *pcCommitOut,
                                      dm_in size_t uCap);

/* 重置分页与组合态 */
void yw_cand_pipe_reset(dm_io yw_cand_pipe_t *pstPipe);

/* 查询当前是否存在未完预编辑串 */
bool_t yw_cand_pipe_has_preedit(dm_in const yw_cand_pipe_t *pstPipe);

/* YW_TEST_HOOK: 查询当前页序号（0 起始，供单测核验深翻页） */
uint32 yw_cand_pipe_page_no(dm_in const yw_cand_pipe_t *pstPipe);

#ifdef __cplusplus
}
#endif

#endif /* YW_CAND_PIPE_H */
