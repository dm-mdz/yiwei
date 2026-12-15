/**
 ******************************************************************************
 * @file    yw_shell_voice_fsm.h
 * @brief   三端外壳共用语音热键状态机（纯 C11，0 OS 依赖）。
 *
 * 跨端统一语义：
 *   - 支持单修饰键（按住说/双击免提锁/脏键护栏/其他修饰键防误触）、FKey 与组合键；
 *   - 支持 bIsRepeat（兼容无 KeyUp 平台连发去重）与 bOtherModsHeld；
 *   - set_active(0) 与 on_voice_state(IDLE) 同步清零 bEnterDown，防无 KeyUp 平台 Enter 锁死；
 *   - 单修饰未起录松手统一归 NONE；双击进入 START_LOCK 置 bSuppressNextUp=1；
 *   - on_voice_state 承接防过期 REC 心跳回冲仲裁。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_SHELL_VOICE_FSM_H
#define YW_SHELL_VOICE_FSM_H

#include "yw_shell_p1.h"
#include <dm/type.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_SHELL_KEY_RETURN 0x000Du
#define YW_SHELL_KEY_ESCAPE 0x001Bu

#define YW_SHELL_VST_IDLE 0u
#define YW_SHELL_VST_REC 1u
#define YW_SHELL_VST_ASR 2u

typedef enum yw_shell_hk_act
{
  YW_SHELL_HK_ACT_NONE = 0,
  YW_SHELL_HK_ACT_START_HOLD = 1,
  YW_SHELL_HK_ACT_START_LOCK = 2,
  YW_SHELL_HK_ACT_STOP = 3,
  YW_SHELL_HK_ACT_CANCEL = 4,
  YW_SHELL_HK_ACT_KEEP_PARTIAL = 5,
  YW_SHELL_HK_ACT_KEEP_PARTIAL_ENTER = 6
} yw_shell_hk_act_et;

typedef struct yw_shell_hk_fsm
{
  yw_shell_hotkey_st stHk;
  int bVoiceEnabled;
  int bRecordingHk;
  int bHkDown;
  int bHkDirty;
  int bVoiceActive;
  int bVoiceLocked;
  uint64 u64HkDownMs;
  uint64 u64HkLastUpMs;
  int bVoiceStopping;
  int bSuppressNextUp;
  int bKeyInterrupt;
  int bEnterDown;
} yw_shell_hk_fsm_st;

void yw_shell_hk_fsm_init(dm_out yw_shell_hk_fsm_st *pstFsm, dm_in const yw_shell_hotkey_st *pstHk);
void yw_shell_hk_fsm_set_config(dm_io yw_shell_hk_fsm_st *pstFsm, dm_in int bVoiceEnabled,
                                dm_in const yw_shell_hotkey_st *pstHk, dm_in int bRecordingHk);
void yw_shell_hk_fsm_set_active(dm_io yw_shell_hk_fsm_st *pstFsm, dm_in int bVoiceActive);
void yw_shell_hk_fsm_set_stopping(dm_io yw_shell_hk_fsm_st *pstFsm, dm_in int bVoiceStopping);
void yw_shell_hk_fsm_set_key_interrupt(dm_io yw_shell_hk_fsm_st *pstFsm, dm_in int bEnable);

/* 服务端语音状态仲裁：停止态收到同轮/旧 utter_id 过期 REC 心跳返回 0（绝不回冲） */
int yw_shell_hk_fsm_on_voice_state(dm_io yw_shell_hk_fsm_st *pstFsm, dm_in uint8 u8VoiceState,
                                   dm_in uint64 u64CurUtterID, dm_in uint64 u64EvUtterID);

/* 喂入标准化键码事件，返回动作并输出是否消费当前按键 */
yw_shell_hk_act_et yw_shell_hk_fsm_feed(dm_io yw_shell_hk_fsm_st *pstFsm, dm_in uint16 u16KeyCode,
                                        dm_in int bIsUp, dm_in int bInjected, dm_in int bIsRepeat,
                                        dm_in int bOtherModsHeld, dm_in int bIsInterruptKey,
                                        dm_in uint32 u32Mods, dm_in uint64 u64NowMs,
                                        dm_out int *pbConsumeOut);

/* 单修饰热键按住超时轮询（满 u16HoldMinMs 且无脏标记时触发按住说） */
yw_shell_hk_act_et yw_shell_hk_fsm_poll_hold(dm_io yw_shell_hk_fsm_st *pstFsm, dm_in uint64 u64NowMs);

/* ==================== 三端唯一语音条 ViewModel ==================== */
#define YW_SHELL_VBAR_PILL_W 108u
#define YW_SHELL_VBAR_PILL_H 38u
#define YW_SHELL_VBAR_BUBBLE_H_WITH_PILL 34u
#define YW_SHELL_VBAR_BUBBLE_H_SOLO 38u
#define YW_SHELL_VBAR_BUBBLE_GAP 6u
#define YW_SHELL_VBAR_WAVE_BARS 8u
#define YW_SHELL_VBAR_TAIL_MAX_CP 16u
#define YW_SHELL_VBAR_BOTTOM_INSET 12u
#define YW_SHELL_VBAR_AUTO_HIDE_MS 2500u

typedef enum yw_shell_vbar_mode
{
  YW_SHELL_VBAR_MODE_HIDDEN = 0,
  YW_SHELL_VBAR_MODE_REC_PILL = 1,
  YW_SHELL_VBAR_MODE_ASR = 2,
  YW_SHELL_VBAR_MODE_WARN_TOAST = 3,
  YW_SHELL_VBAR_MODE_COPY_PENDING = 4,
  YW_SHELL_VBAR_MODE_COPY_COPIED = 5,
  YW_SHELL_VBAR_MODE_REC_BUBBLE = 6
} yw_shell_vbar_mode_et;

typedef struct yw_shell_vbar_in
{
  uint8 u8VoiceState;        /* YW_SHELL_VST_IDLE / REC / ASR */
  uint8 u8AudioLevel;        /* 0..100 */
  uint8 bHasCopyCard;        /* 1 = 无焦点复制兜底卡活跃 */
  uint8 bCopyVerified;       /* 1 = 剪贴板已确认写入 (COPIED); 0 = 待点按 (PENDING) */
  const char *pcPreviewUtf8; /* 实时识别预览文本（可 NULL/空串） */
  const char *pcWarnUtf8;    /* 告警/拦截文案（可 NULL/空串，高于预览优先级） */
  const char *pcCopyUtf8;    /* 无焦点复制卡正文（可 NULL/空串） */
} yw_shell_vbar_in_st;

typedef struct yw_shell_vbar_vm
{
  yw_shell_vbar_mode_et eMode;
  uint8 bVisible;
  uint8 bShowPill;
  uint8 bShowBubble;
  uint8 bWaveActive;
  uint8 bCopyCard;
  uint8 bCopyVerified;
  uint8 bAutoHide;
  uint8 u8AudioLevel;
  uint32 u32AutoHideMs;
  char acPillText[32];
  char acBubbleText[192];
  char acActionLabel[48];
} yw_shell_vbar_vm_st;

/* 7 态纯 C ViewModel 裁决：纯聆听 REC 与无文本 ASR 严格 bShowBubble=0（0 白框） */
void yw_shell_vbar_resolve(dm_in const yw_shell_vbar_in_st *pstIn,
                           dm_out yw_shell_vbar_vm_st *pstVm);

#ifdef __cplusplus
}
#endif

#endif /* YW_SHELL_VOICE_FSM_H */
