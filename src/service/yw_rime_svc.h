/**
 ******************************************************************************
 * @file    yw_rime_svc.h
 * @brief   librime 引擎封装、流式候选分页与 pinyin_simp 个人词库管理（仅专用 IME 线程调用）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_RIME_SVC_H
#define YW_RIME_SVC_H

#include <stddef.h>
#include <dm/type.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_PINYIN_HARD_MAX 64u          /* 单次连续拼音硬上限（防组合爆炸与 OOM） */
#define YW_RIME_WINDOW_MAX 16u          /* 单次窗口查询最大返回条数（支持任意 u32Offset 翻页） */
#define YW_RIME_IDX_INVALID 0xFFFFFFFFu /* 非 Rime 窗口条目哨兵全局索引 */

/* Rime 引擎初始化配置 */
typedef struct yw_rime_opt
{
  const char *pcSharedDataDir; /* 内置 data/rime 只读路径 */
  const char *pcUserDataDir;   /* 用户数据目录（含 pinyin_simp.userdb） */
  const char *pcSchemaID;      /* 固定 "yiwei" */
} yw_rime_opt_st;

/* 原始 Rime 候选条目（携带全局索引以支持深翻页精准选词） */
typedef struct yw_rime_cand
{
  uint32 u32GlobalIdx; /* 传给 RimeSelectCandidate 的全局索引 */
  char acText[128];
} yw_rime_cand_st;

/* 单次 Rime 操作/窗口查询快照 */
typedef struct yw_rime_snap
{
  bool_t bHandled;
  bool_t bHasMore; /* 当前窗口之后是否仍有更多候选页 */
  bool_t bComposing;
  bool_t bAsciiMode;
  int32 i32SelStart;
  uint32 u32PageNo;
  uint32 u32Highlighted;
  char acCommit[256];
  char acRawCode[YW_PINYIN_HARD_MAX + 1u];
  char acPreedit[256];
  uint8 u8CandCount;
  yw_rime_cand_st astCands[YW_RIME_WINDOW_MAX];
} yw_rime_snap_st;

/* 不透明 Rime 引擎服务句柄 */
typedef struct yw_rime_svc yw_rime_svc_t;

/* 打开并初始化 Rime 引擎与主/辅会话 */
int yw_rime_svc_open(dm_in const yw_rime_opt_st *pstOpt, dm_out yw_rime_svc_t **ppstOut);

/* 落盘个人词库并关闭 Rime 引擎（允许 NULL） */
void yw_rime_svc_close(dm_io yw_rime_svc_t *pstSvc);

/* 查询当前是否处于词库编译/部署维护态 */
bool_t yw_rime_svc_in_maint(dm_in const yw_rime_svc_t *pstSvc);

/* 处理单个按键并返回最新快照（连续拼音超 64B 返回 YW_ERR_PINYIN_LIMIT） */
int yw_rime_svc_process_key(dm_io yw_rime_svc_t *pstSvc, dm_in uint32 u32Keycode,
                            dm_in uint32 u32Mods, dm_out yw_rime_snap_st *pstSnap);

/* 按任意全局偏移流式拉取候选窗口（支持第 3/4/N 页深翻页） */
int yw_rime_svc_fetch_window(dm_io yw_rime_svc_t *pstSvc, dm_in uint32 u32Offset,
                             dm_in uint8 u8Limit, dm_out yw_rime_snap_st *pstSnap);

/* 按全局索引选中候选并回填最新提交/预编辑快照 */
int yw_rime_svc_select_global(dm_io yw_rime_svc_t *pstSvc, dm_in uint32 u32GlobalIdx,
                              dm_out yw_rime_snap_st *pstSnap);

/* 清空当前组合态 */
int yw_rime_svc_clear(dm_io yw_rime_svc_t *pstSvc);

/* 通过辅助会话查询指定拼音的首选汉字（用于纠错候选解析，不干扰主会话） */
int yw_rime_svc_lookup_top1(dm_io yw_rime_svc_t *pstSvc, dm_in const char *pcPinyin,
                            dm_out char *pcTextOut, dm_in size_t uCap);

/* 读取当前原始拼音输入串 */
int yw_rime_svc_raw_input(dm_in const yw_rime_svc_t *pstSvc, dm_out char *pcOut, dm_in size_t uCap);

/* YW_TEST_HOOK: 设置会话 ASCII 模式（兼容旧版 Shift 回归用例） */
int yw_rime_svc_set_ascii(dm_io yw_rime_svc_t *pstSvc, dm_in bool_t bAscii);

/* YW_TEST_HOOK: 读取会话 ASCII 模式（兼容旧版 Shift 回归用例） */
bool_t yw_rime_svc_get_ascii(dm_in const yw_rime_svc_t *pstSvc);

/* 个人词频单条命中结果（按 u32Hits 降序、同次数按 u64LastSeq 降序） */
typedef struct yw_rime_freq_hit
{
  char acText[128];
  uint32 u32Hits;
  uint64 u64LastSeq;
} yw_rime_freq_hit_st;

/* 根治 PM-07：将纠错或整句选中的中文词组与规范拼音写入 pinyin_simp.userdb */
int yw_rime_svc_learn_phrase(dm_io yw_rime_svc_t *pstSvc, dm_in const char *pcText,
                             dm_in const char *pcPinyin);

/* 记录一次完整拼音提交：(clean_raw_pinyin, text) 累加 u32Hits 并更新全局 u64LastSeq */
int yw_rime_svc_freq_record(dm_io yw_rime_svc_t *pstSvc, dm_in const char *pcPinyin,
                            dm_in const char *pcText);

/* 查询指定拼音在个人词频表中的 Top-K 匹配（u32Hits 降序，同次数按 u64LastSeq 降序） */
int yw_rime_svc_freq_query(dm_in const yw_rime_svc_t *pstSvc, dm_in const char *pcPinyin,
                           dm_out yw_rime_freq_hit_st *pstHits, dm_in uint8 u8MaxHits,
                           dm_out uint8 *pu8CountOut);

/* 从个人词频表删除指定 (pinyin, text) 记录（未命中返回 DM_NOT_FOUND） */
int yw_rime_svc_freq_delete(dm_io yw_rime_svc_t *pstSvc, dm_in const char *pcPinyin,
                            dm_in const char *pcText);

/* 尝试从 librime 当前主会话删除指定全局索引或同文本候选的个人记忆权重 */
int yw_rime_svc_delete_candidate(dm_io yw_rime_svc_t *pstSvc, dm_in uint32 u32GlobalIdx,
                                 dm_in const char *pcText);

/* 主动刷盘个人词库与高频词镜像 */
int yw_rime_svc_sync(dm_io yw_rime_svc_t *pstSvc);

#ifdef __cplusplus
}
#endif

#endif /* YW_RIME_SVC_H */
