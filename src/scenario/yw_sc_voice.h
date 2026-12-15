/**
 ******************************************************************************
 * @file    yw_sc_voice.h
 * @brief   语音 IPC 场景装配契约（0x0201..0x0204 与 YW_TOPIC_VOICE_STATE 0x8201）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_SC_VOICE_H
#define YW_SC_VOICE_H

#include <dm/type.h>
#include "../service/yw_voice_pipe.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* 不透明 Voice 场景实例句柄 */
typedef struct yw_sc_voice yw_sc_voice_t;

/* 查询当前权威获焦 IME 会话状态回调（由 daemon.c 桥接至 yw_sc_ime，严禁跨场景直引头文件） */
typedef void (*yw_voice_focus_cb)(dm_out uint64 *pu64FocusedSid, dm_out bool_t *pbFocusedSecure,
                                  dm_io void *pvUser);

/* Voice 场景装配参数 */
typedef struct yw_sc_voice_opt
{
  yw_voice_pipe_t *pstPipe;      /* 借用：一体化语音五态管线（主线程持有） */
  yw_voice_focus_cb pfQueryFocus; /* 可选：查询当前权威获焦 IME 会话与密码框标志 */
  void *pvFocusUser;             /* 上述回调透传上下文 */
} yw_sc_voice_opt_st;

/* 创建 Voice 场景并注册 0x0201..0x0204 IPC 路由 */
int yw_sc_voice_create(dm_in const yw_sc_voice_opt_st *pstOpt, dm_out yw_sc_voice_t **ppstOut);

/* 销毁 Voice 场景（允许 NULL） */
void yw_sc_voice_destroy(dm_io yw_sc_voice_t *pstSc);

/* 编码并广播 YW_TOPIC_VOICE_STATE（供 daemon 桥接 yw_voice_pipe 事件回调） */
void yw_sc_voice_emit_ev(dm_io yw_sc_voice_t *pstSc, dm_in const yw_voice_ev_st *pstEv);

#ifdef __cplusplus
}
#endif

#endif /* YW_SC_VOICE_H */
