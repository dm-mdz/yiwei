/**
 ******************************************************************************
 * @file    yw_win_voice_coord.h
 * @brief   全局单一 WH_KEYBOARD_LL 语音热键协调、IUIAutomation2(80ms) 焦点探测与 Q4 三级路由。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_WIN_VOICE_COORD_H
#define YW_WIN_VOICE_COORD_H

#include "yw_shell_voice_fsm.h"
#include "yw_shell_voice_text.h"
#include "yw_win_common.h"
#include <wchar.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* ==================== 纯 C 热键状态机（可供 test_win_proto 无 GUI 单测） ==================== */

#define YW_VC_CTX_TERM_MAX YW_SHELL_VOICE_CTX_TERM_MAX
#define YW_VC_CTX_TERM_CAP YW_SHELL_VOICE_CTX_TERM_CAP

typedef enum yw_win_hk_act
{
  YW_HK_ACT_NONE = YW_SHELL_HK_ACT_NONE,
  YW_HK_ACT_START_HOLD = YW_SHELL_HK_ACT_START_HOLD,
  YW_HK_ACT_START_LOCK = YW_SHELL_HK_ACT_START_LOCK,
  YW_HK_ACT_STOP = YW_SHELL_HK_ACT_STOP,
  YW_HK_ACT_CANCEL = YW_SHELL_HK_ACT_CANCEL,
  YW_HK_ACT_KEEP_PARTIAL = YW_SHELL_HK_ACT_KEEP_PARTIAL,
  YW_HK_ACT_KEEP_PARTIAL_ENTER = YW_SHELL_HK_ACT_KEEP_PARTIAL_ENTER
} yw_win_hk_act_et;

typedef struct yw_vc_micro_ctx
{
  int bMidSentence;
  uint32 u32TermCount;
  char aacTerms[YW_VC_CTX_TERM_MAX][YW_VC_CTX_TERM_CAP];
} yw_vc_micro_ctx_st;

/* ==================== 纯 C 语音微上下文（句中插话去句号） ==================== */

size_t yw_win_voice_trim_mid_sentence(dm_io char *pcUtf8, dm_in int bMidSentence);

/* ==================== 纯 C 全局 Shift 单击 / CapsLock 状态机 ==================== */

typedef enum yw_win_shift_act
{
  YW_SHIFT_ACT_NONE = 0,
  YW_SHIFT_ACT_TAP_L = 1,
  YW_SHIFT_ACT_TAP_R = 2,
  YW_SHIFT_ACT_CAPS_DOWN = 3
} yw_win_shift_act_et;

typedef struct yw_win_vc_hook_cfg
{
  uint8 bEnabled;
  uint8 bRecording;
  uint8 bVoiceActive;
  uint8 bKeyInterrupt;
  uint8 u8HkKind;
  uint8 u8HkModMask;
  uint16 u16HkKeycode;
  uint32 u32ResetGen;
} yw_win_vc_hook_cfg_st;

/* YW_TEST_HOOK */
uint64 yw_win_vc_hook_cfg_pack(dm_in const yw_win_vc_hook_cfg_st *pstCfg);
/* YW_TEST_HOOK */
void yw_win_vc_hook_cfg_unpack(dm_in uint64 u64Word, dm_out yw_win_vc_hook_cfg_st *pstOut);

typedef struct yw_win_shift_fsm
{
  int bDown;
  int bDirty;
  int bCapsDown;
  uint8 u8Side;
  uint64 u64DownMs;
  uint64 u64LastDownMs;
  uint64 u64LastCapsDownMs;
} yw_win_shift_fsm_st;

/* YW_TEST_HOOK */
void yw_win_shift_fsm_init(dm_out yw_win_shift_fsm_st *pstFsm);
/* YW_TEST_HOOK */
yw_win_shift_act_et yw_win_shift_fsm_feed(dm_io yw_win_shift_fsm_st *pstFsm, dm_in uint32 u32Vk,
                                          dm_in uint32 u32Scan, dm_in int bIsUp,
                                          dm_in uint64 u64NowMs, dm_in int bMouseClicked,
                                          dm_out uint32 *pu32DurMsOut);

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#define WM_YW_VOICE_HK (WM_APP + 0x31u)
#define WM_YW_VC_SHIFT_TAP (WM_APP + 0x32u)
#define WM_YW_VC_CAPS_DOWN (WM_APP + 0x33u)
#define WM_YW_VC_REHOOK (WM_APP + 0x34u)
#define WM_YW_VC_RESET (WM_APP + 0x35u)
#define WM_YW_VC_REHOOK_RES (WM_APP + 0x36u)
#define YW_VOICE_HOLD_TIMER_ID 21u
#define YW_VOICE_REHOOK_TIMER_ID 22u

typedef enum yw_vc_focus_kind
{
  YW_VC_FOCUS_NONE = 0,
  YW_VC_FOCUS_EDITABLE = 1,
  YW_VC_FOCUS_PASSWORD = 2,
  YW_VC_FOCUS_UIPI_BLOCKED = 3
} yw_vc_focus_kind_et;

typedef enum yw_vc_deliver_res
{
  YW_VC_DELIVER_NONE = 0,
  YW_VC_DELIVER_TSF = 1,
  YW_VC_DELIVER_SENDINPUT = 2,
  YW_VC_DELIVER_COPIED = 3
} yw_vc_deliver_res_et;

typedef struct yw_win_voice_coord yw_win_voice_coord_t;

yw_win_voice_coord_t *yw_win_voice_coord_create(dm_in HWND hwndHost);
void yw_win_voice_coord_destroy(dm_io yw_win_voice_coord_t *pstCoord);

/* 同步语音开关/热键/面板录制态（关闭或录制态自动摘钩，零冗余挂钩） */
void yw_win_voice_coord_sync_config(dm_io yw_win_voice_coord_t *pstCoord, dm_in int bVoiceEnabled,
                                    dm_in const yw_shell_hotkey_st *pstHk, dm_in int bRecordingHk);
void yw_win_voice_coord_set_active(dm_io yw_win_voice_coord_t *pstCoord, dm_in int bVoiceActive);
void yw_win_voice_coord_set_stopping(dm_io yw_win_voice_coord_t *pstCoord,
                                     dm_in int bVoiceStopping);
int yw_win_voice_coord_is_stopping(dm_in const yw_win_voice_coord_t *pstCoord);
void yw_win_voice_coord_set_key_interrupt(dm_io yw_win_voice_coord_t *pstCoord, dm_in int bEnable);
int yw_win_voice_coord_on_voice_state(dm_io yw_win_voice_coord_t *pstCoord, dm_in uint8 u8VoiceState,
                                      dm_in uint64 u64CurUtterID, dm_in uint64 u64EvUtterID);
void yw_win_voice_coord_reset_input_state(dm_io yw_win_voice_coord_t *pstCoord);
void yw_win_voice_coord_rehook(dm_io yw_win_voice_coord_t *pstCoord);
void yw_win_voice_coord_on_rehook_result(dm_io yw_win_voice_coord_t *pstCoord, dm_in int bOk);
void yw_win_voice_coord_on_rehook_timer(dm_io yw_win_voice_coord_t *pstCoord);
/* YW_TEST_HOOK */
uint8 yw_win_voice_coord_rehook_retries_get(dm_in const yw_win_voice_coord_t *pstCoord);
/* YW_TEST_HOOK */
int yw_win_voice_coord_rehook_timer_active(dm_in const yw_win_voice_coord_t *pstCoord);

/* 主线程处理 WM_YW_VOICE_HK 与按住定时触发 */
yw_win_hk_act_et yw_win_voice_coord_on_msg(dm_io yw_win_voice_coord_t *pstCoord, dm_in WPARAM wParam,
                                           dm_in LPARAM lParam);
yw_win_hk_act_et yw_win_voice_coord_on_hold_timer(dm_io yw_win_voice_coord_t *pstCoord);

/* 起录前单次轻探测：0.01ms Win32 ES_PASSWORD 快判 + 单次 UIA 密码框硬拒 + 紧预算(20ms)上下文抓取 */
yw_vc_focus_kind_et yw_win_voice_coord_prepare_start(dm_io yw_win_voice_coord_t *pstCoord,
                                                     dm_out yw_vc_micro_ctx_st *pstCtxOut);

/* Q4 三级智能上屏路由（通道 A 交由 TSF；通道 B SendInput；通道 C 自动复制） */
yw_vc_deliver_res_et yw_win_voice_coord_deliver(dm_io yw_win_voice_coord_t *pstCoord,
                                                dm_in const yw_shell_p1_voice_ev_st *pstEv);

/* 写入 UTF-8 文本到系统剪贴板（CF_UNICODETEXT） */
int yw_win_clipboard_set_utf8(dm_in HWND hwndOwner, dm_in const char *pcUtf8);

/* 模拟功能键注入（供悬浮球删字/撤销/回车复用，绝不抢前台焦点） */
void yw_win_send_vkey(dm_in WORD wVk, dm_in int bWithCtrl);
#endif

#ifdef __cplusplus
}
#endif

#endif /* YW_WIN_VOICE_COORD_H */
