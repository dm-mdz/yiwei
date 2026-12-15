/**
 ******************************************************************************
 * @file    yw_sc_ime.h
 * @brief   IME 场景装配契约（D-03 专用单消费者工作线程 + 64 槽有界 FIFO + dm_async 汇聚）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_SC_IME_H
#define YW_SC_IME_H

#include <dm/type.h>
#include "../service/yw_cfg.h"
#include "../service/yw_dict_meta.h"
#include "../service/yw_ime_state.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_IME_QUEUE_CAP 64u /* 专用单消费者 IME 工作线程有界 FIFO 槽位数（满返 DM_BUSY） */

/* 不透明 IME 场景实例句柄 */
typedef struct yw_sc_ime yw_sc_ime_t;

/* 焦点变更跨场景联动回调（由 daemon.c 接线至语音管线，严禁跨场景直引头文件） */
typedef void (*yw_ime_focus_cb)(dm_in uint64 u64SessionID, dm_in bool_t bGain, dm_in bool_t bSecure,
                                dm_io void *pvUser);

/* 键盘输入跨场景联动回调（用于作废同会话 8s 原文回退单槽） */
typedef void (*yw_ime_key_cb)(dm_in uint64 u64SessionID, dm_io void *pvUser);

/* IME 场景装配参数 */
typedef struct yw_sc_ime_opt
{
  const char *pcRimeSharedDir;  /* 只读 data/rime 路径（含 yiwei.schema.yaml / pinyin_simp） */
  const char *pcRimeUserDir;    /* 用户 Rime 数据目录（含 pinyin_simp.userdb） */
  const char *pcSchemaID;       /* 方案 ID（默认 "yiwei"） */
  yw_cfg_st *pstCfg;            /* 借用：全局配置（主线程只读快照） */
  yw_dict_meta_st *pstDictMeta; /* 借用：词库元数据（主线程只读） */
  yw_ime_state_t *pstImeState;  /* 借用：全局中英与修饰键状态机 */
  yw_ime_focus_cb pfOnFocus;    /* 可选：FOCUS_CHANGED 联动语音安全态与回退作废 */
  yw_ime_key_cb pfOnKey;        /* 可选：KEY_EVENT 联动 8s 原文回退单槽作废 */
  void *pvVoiceUser;            /* 上述回调透传上下文 */
} yw_sc_ime_opt_st;

/* 启动专用单消费者 IME 工作线程并注册 0x0101..0x0106 IPC 路由 */
int yw_sc_ime_create(dm_in const yw_sc_ime_opt_st *pstOpt, dm_out yw_sc_ime_t **ppstOut);

/* 优雅停止 IME 工作线程（刷盘 pinyin_simp.userdb）并释放资源（允许 NULL） */
void yw_sc_ime_destroy(dm_io yw_sc_ime_t *pstSc);

/* 通知专用 IME 线程热切换词库模式（异步入队，不阻塞主线程） */
int yw_sc_ime_notify_dict_kind(dm_io yw_sc_ime_t *pstSc, dm_in yw_dict_kind_et eKind);

/* 通知专用线程同步一次词库（常用于优雅排空前） */
int yw_sc_ime_request_sync(dm_io yw_sc_ime_t *pstSc);

/* 连接断开通知（由 daemon.c 在 DM_LINK_EV_CLOSE 调用，立即回收角色表槽位） */
void yw_sc_ime_on_conn_close(dm_io yw_sc_ime_t *pstSc, dm_in uint64 u64ConnID);

/* 查询当前权威获焦 IME 会话 ID 与安全密码框标志（无获焦/失焦/断连时输出 0 与 DM_FALSE） */
void yw_sc_ime_focused_state(dm_in const yw_sc_ime_t *pstIme, dm_out uint64 *pu64FocusedSid,
                             dm_out bool_t *pbFocusedSecure);

#ifdef __cplusplus
}
#endif

#endif /* YW_SC_IME_H */
