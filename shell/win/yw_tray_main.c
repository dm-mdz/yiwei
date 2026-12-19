/**
 ******************************************************************************
 * @file    yw_tray_main.c
 * @brief   一苇 Windows 统一单托盘宿主 yiwei_tray.exe（双页签 312px 浮窗 + 语音 + 浮球 + 截图/互联）。
 *
 * Q2-Revised=A 契约：
 *   - 经单一 yiwei_d 命名管道统一承载「输入与语音 | 截图与互联」双页签与 P2 事件；
 *   - 管道已连立即 KillTimer(YW__TIMER_RECONNECT_ID)，保证空闲 0 定时器 (< 1% CPU)；
 *   - WM_SETTINGCHANGE 动态无框单色托盘反色（0 轮询），剪贴板监听仅在 share+km 开启时启用。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <commctrl.h>
#include <ole2.h>
#include <shellapi.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "yw_ipc_proto.h"
#include "yw_shell_ipc.h"
#include "yw_shell_p1.h"
#include "yw_shell_voice_draft.h"
#include "yw_tray_aux.h"
#include "yw_tray_p2.h"
#include "yw_tray_panel.h"
#include "yw_tray_remote_asr.h"
#include "yw_tray_upgrade.h"
#include "yw_win_common.h"
#include "yw_win_float_orb.h"
#include "yw_win_menu.h"
#include "yw_win_icon.h"
#include "yw_win_pipe.h"
#include "yw_win_res.h"
#include "yw_win_voice_bar.h"
#include "yw_win_voice_coord.h"

#define YW__TRAY_HOST_CLASS YW_WIN_TRAY_HOST_CLASS
#define YW__TRAY_MUTEX_NAME L"Local\\YiweiTraySingleInstance"
#define YW__TRAY_UID 1u
#define YW__TRAY_CAP_HK_ID 101

#define WM_YW_TRAY_ICON (WM_APP + 0x20u)
#define WM_YW_TRAY_IPC_WAKE (WM_APP + 0x21u)
#define WM_YW_TRAY_RESYNC (WM_APP + 0x22u)

#define YW__TIMER_RECONNECT_ID 10u
#define YW__TIMER_RECONNECT_MS 3000u

#ifndef WM_WTSSESSION_CHANGE
#define WM_WTSSESSION_CHANGE 0x02B1u
#endif
#ifndef WTS_CONSOLE_CONNECT
#define WTS_CONSOLE_CONNECT 0x1u
#endif
#ifndef WTS_REMOTE_CONNECT
#define WTS_REMOTE_CONNECT 0x3u
#endif
#ifndef WTS_SESSION_LOCK
#define WTS_SESSION_LOCK 0x7u
#endif
#ifndef WTS_SESSION_UNLOCK
#define WTS_SESSION_UNLOCK 0x8u
#endif
#ifndef WM_POWERBROADCAST
#define WM_POWERBROADCAST 0x0218u
#endif
#ifndef PBT_APMSUSPEND
#define PBT_APMSUSPEND 0x0004u
#endif
#ifndef PBT_APMRESUMESUSPEND
#define PBT_APMRESUMESUSPEND 0x0007u
#endif
#ifndef PBT_APMRESUMEAUTOMATIC
#define PBT_APMRESUMEAUTOMATIC 0x0012u
#endif

typedef struct yw_tray_app
{
  HINSTANCE hInst;
  HWND hwndHost;
  UINT uMsgTaskbarCreated;
  HICON hCurIcon;
  yw_win_tray_badge_et eCurBadge;
  int bCurTaskbarLight;
  int bReconnTimerOn;
  int bResyncPending;
  yw_tray_relaunch_fsm_st stDaemonRelaunch;
  int bRecordingHk;
  int bAutostart;
  int bVoiceKeyInterrupt;
  int bQwenReady;
  yw_win_local_asr_info_st stLocalAsr;
  int bLargeDictReady;
  int bCurUtterMidSentence;
  uint64 u64CurUtterID;
  char *pcLastPartial;
  size_t uLastPartialCap;
  char *pcCopyAccum;
  size_t uCopyAccumCap;

  yw_win_pipe_st stPipe;
  yw_shell_io_ops_st stIoOps;
  yw_shell_ipc_t *pstIpc;
  yw_tray_panel_t *pstPanel;
  yw_tray_about_t *pstAbout;
  yw_tray_p2_st stP2;
  yw_win_voice_coord_t *pstVoiceCoord;
  yw_win_voice_bar_t *pstVoiceBar;
  yw_win_float_orb_t *pstFloatOrb;
  yw_shell_voice_draft_ring_st stDrafts;

  yw_shell_p1_snapshot_st stSnap;
  yw_shell_p1_hotword_list_st stHw;
  int iActiveTab;
  POINT ptLastAnchor;
  wchar_t awNotice[128];
} yw_tray_app_st;

/* 锁屏会话取消用：REC 录音态或 ASR 转写态均需随锁屏安全终止 */
static int yw__tray_is_voice_active(dm_in uint8 u8VoiceState)
{
  return (((uint8)YW_WIN_VST_REC == u8VoiceState) || ((uint8)YW_WIN_VST_ASR == u8VoiceState)) ? 1
                                                                                              : 0;
}

static void yw__tray_clear_copy_accum(dm_io yw_tray_app_st *pstApp)
{
  if ((NULL != pstApp) && (NULL != pstApp->pcCopyAccum))
  {
    pstApp->pcCopyAccum[0] = '\0';
  }
  return;
}

static int yw__tray_is_voice_stopping(dm_in const yw_tray_app_st *pstApp)
{
  if (NULL == pstApp)
  {
    return 0;
  }
  if ((uint8)YW_WIN_VST_ASR == pstApp->stSnap.u8VoiceState)
  {
    return 1;
  }
  if ((NULL != pstApp->pstVoiceCoord) &&
      (0 != yw_win_voice_coord_is_stopping(pstApp->pstVoiceCoord)))
  {
    return 1;
  }
  return 0;
}

static void yw__tray_sync_reconnect_timer(dm_io yw_tray_app_st *pstApp)
{
  int bOpen = yw_win_pipe_is_open(&pstApp->stPipe);
  if (0 != bOpen)
  {
    yw_tray_relaunch_fsm_reset(&pstApp->stDaemonRelaunch);
    if (0 != pstApp->bReconnTimerOn)
    {
      /* G-idle-cpu-1pct：已建连立刻 KillTimer，确保空闲 0 定时器 */
      (void)KillTimer(pstApp->hwndHost, YW__TIMER_RECONNECT_ID);
      pstApp->bReconnTimerOn = 0;
    }
  }
  else if (0 == pstApp->bReconnTimerOn)
  {
    (void)SetTimer(pstApp->hwndHost, YW__TIMER_RECONNECT_ID, YW__TIMER_RECONNECT_MS, NULL);
    pstApp->bReconnTimerOn = 1;
  }
  return;
}

static void yw__tray_update_icon(dm_io yw_tray_app_st *pstApp, dm_in int bForce)
{
  NOTIFYICONDATAW stNid;
  yw_win_tray_badge_et eBadge =
      yw_win_tray_badge_compute(pstApp->stSnap.u8VoiceState, yw_tray_aux_has_tamper(&pstApp->stSnap),
                                pstApp->stSnap.u8UpdState, pstApp->stSnap.i32UpdErrCode);
  int bLight = yw_win_is_taskbar_light();
  int iIconSz = GetSystemMetrics(SM_CXSMICON);
  HICON hNew = NULL;
  const wchar_t *pwTip = L"\x4E00\x82C7";

  if (iIconSz < 16) iIconSz = 16;
  if ((0 == bForce) && (eBadge == pstApp->eCurBadge) && (bLight == pstApp->bCurTaskbarLight) &&
      (NULL != pstApp->hCurIcon))
  {
    return;
  }
  hNew = yw_win_icon_create_tray_badged_ex(pstApp->hInst, IDI_YW_TRAY_MONO_LIGHT,
                                           IDI_YW_TRAY_MONO_DARK, bLight, eBadge, iIconSz);
  if (NULL == hNew) return;

  memset(&stNid, 0, sizeof(stNid));
  stNid.cbSize = (DWORD)sizeof(stNid);
  stNid.hWnd = pstApp->hwndHost;
  stNid.uID = YW__TRAY_UID;
  stNid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
  stNid.uCallbackMessage = WM_YW_TRAY_ICON;
  stNid.hIcon = hNew;

  if (YW_WIN_BADGE_RED == eBadge)
    pwTip = L"\x4E00\x82C7 \x00B7 \x68C0\x6D4B\x5230\x5B89\x5168\x6821\x9A8C\x5F02\x5E38";
  else if (YW_WIN_BADGE_GOLD == eBadge)
    pwTip = L"\x4E00\x82C7 \x00B7 \x8BED\x97F3\x5F55\x97F3\x4E2D";
  else if (YW_WIN_BADGE_BLUE == eBadge)
    pwTip = L"\x4E00\x82C7 \x00B7 \x53D1\x73B0\x65B0\x7248\x672C";
  (void)lstrcpynW(stNid.szTip, pwTip, 128);

  (void)Shell_NotifyIconW((0 != bForce && NULL == pstApp->hCurIcon) ? NIM_ADD : NIM_MODIFY, &stNid);
  if (NULL != pstApp->hCurIcon) (void)DestroyIcon(pstApp->hCurIcon);
  pstApp->hCurIcon = hNew;
  pstApp->eCurBadge = eBadge;
  pstApp->bCurTaskbarLight = bLight;
  return;
}

static void yw__tray_probe_disk_cache(dm_io yw_tray_app_st *pstApp)
{
  (void)yw_tray_probe_local_asr(pstApp->stSnap.acModelDir, &pstApp->stLocalAsr);
  pstApp->bQwenReady = (YW_WIN_LOCAL_ASR_QWEN3 == pstApp->stLocalAsr.eReadyKind) ? 1 : 0;
  pstApp->bLargeDictReady = yw_tray_probe_large_dict_ready();
}

static void yw__tray_refresh_ui(dm_io yw_tray_app_st *pstApp)
{
  yw__tray_update_icon(pstApp, 0);
  if (NULL != pstApp->pstPanel)
  {
    yw_tray_panel_set_runtime_status(pstApp->pstPanel, yw_win_pipe_is_open(&pstApp->stPipe),
                                     pstApp->bQwenReady, pstApp->bLargeDictReady);
    yw_tray_panel_set_local_asr_status(pstApp->pstPanel, &pstApp->stLocalAsr);
    yw_tray_panel_set_voice_key_interrupt(pstApp->pstPanel, pstApp->bVoiceKeyInterrupt);
    yw_tray_panel_update_state(pstApp->pstPanel, &pstApp->stSnap, &pstApp->stHw, pstApp->bAutostart,
                               pstApp->awNotice);
  }
  if (NULL != pstApp->pstVoiceCoord)
  {
    yw_win_voice_coord_set_key_interrupt(pstApp->pstVoiceCoord, pstApp->bVoiceKeyInterrupt);
    yw_win_voice_coord_sync_config(pstApp->pstVoiceCoord, (0u != pstApp->stSnap.u8VoiceEnabled),
                                   &pstApp->stSnap.stHotkey, pstApp->bRecordingHk);
  }
  if (NULL != pstApp->pstVoiceBar)
  {
    yw_win_voice_bar_set_prefs(pstApp->pstVoiceBar, pstApp->stSnap.u8VoiceLang,
                               pstApp->stSnap.acVoiceMicDev);
  }
  if (NULL != pstApp->pstFloatOrb)
  {
    uint8 u8OrbVoiceState = (0 != yw__tray_is_voice_stopping(pstApp)) ? (uint8)YW_WIN_VST_ASR
                                                                      : pstApp->stSnap.u8VoiceState;
    yw_win_float_orb_set_voice_lang(pstApp->pstFloatOrb, pstApp->stSnap.u8VoiceLang);
    yw_win_float_orb_set_mic_dev(pstApp->pstFloatOrb, pstApp->stSnap.acVoiceMicDev);
    yw_win_float_orb_set_visible(pstApp->pstFloatOrb, (0u != pstApp->stSnap.u8VoiceFloatBtn));
    yw_win_float_orb_set_voice_state(pstApp->pstFloatOrb, u8OrbVoiceState);
  }
  return;
}

static void yw__tray_rearm_pipe(dm_io yw_tray_app_st *pstApp)
{
  if ((NULL == pstApp) || (NULL == pstApp->pstIpc)) return;
  (void)yw_shell_ipc_pump_notify(pstApp->pstIpc);
  if (0 != yw_win_pipe_is_open(&pstApp->stPipe)) yw_win_pipe_arm_wait(&pstApp->stPipe);
  yw__tray_sync_reconnect_timer(pstApp);
}

static int yw__tray_rpc_ex(dm_io yw_tray_app_st *pstApp, dm_in uint16 u16Op, dm_in uint16 u16SubOp,
                           dm_in const uint8 *pu8Req, dm_in size_t uReqLen, dm_out uint8 *pu8Resp,
                           dm_in size_t uRespCap, dm_out size_t *puRespLen,
                           dm_out int32 *pi32Status, dm_in uint32 u32TimeoutMs)
{
  yw_shell_rpc_io_st stRpc;
  int iRc = DM_PLUG_ERR_NOT_CON;
  int bWasOpen = 0;

  if ((NULL == pstApp) || (NULL == pstApp->pstIpc)) return DM_PLUG_ERR_NOT_CON;
  bWasOpen = yw_win_pipe_is_open(&pstApp->stPipe);
  yw_win_pipe_disarm_wait(&pstApp->stPipe);
  memset(&stRpc, 0, sizeof(stRpc));
  stRpc.u16OpID = u16Op;
  stRpc.u16SubOp = u16SubOp;
  stRpc.pu8Req = pu8Req;
  stRpc.uReqLen = uReqLen;
  stRpc.pu8RespBuf = pu8Resp;
  stRpc.uRespCap = uRespCap;
  stRpc.u32TimeoutMs = (u32TimeoutMs > 0u) ? u32TimeoutMs : 200u;

  iRc = yw_shell_ipc_call(pstApp->pstIpc, &stRpc);
  if (NULL != puRespLen) *puRespLen = stRpc.uRespLen;
  if (NULL != pi32Status) *pi32Status = stRpc.i32RespStatus;
  if ((0 == bWasOpen) && (DM_PLUG_OK == iRc) && (0 != yw_win_pipe_is_open(&pstApp->stPipe)) &&
      ((uint16)YW_OP_IME_SYNC_SNAPSHOT != u16Op) && (0 == pstApp->bResyncPending) &&
      (NULL != pstApp->hwndHost))
  {
    pstApp->bResyncPending = 1;
    (void)PostMessageW(pstApp->hwndHost, WM_YW_TRAY_RESYNC, 0u, 0);
  }
  yw__tray_rearm_pipe(pstApp);
  return iRc;
}

static int yw__tray_rpc(dm_io yw_tray_app_st *pstApp, dm_in uint16 u16Op, dm_in uint16 u16SubOp,
                        dm_in const uint8 *pu8Req, dm_in size_t uReqLen, dm_out uint8 *pu8Resp,
                        dm_in size_t uRespCap, dm_out size_t *puRespLen, dm_out int32 *pi32Status)
{
  return yw__tray_rpc_ex(pstApp, u16Op, u16SubOp, pu8Req, uReqLen, pu8Resp, uRespCap, puRespLen,
                         pi32Status, 200u);
}

static void yw__tray_rearm_pipe_cb(dm_io void *pvUser)
{
  yw__tray_rearm_pipe((yw_tray_app_st *)pvUser);
}

static void yw__tray_fetch_hotwords(dm_io yw_tray_app_st *pstApp, dm_io uint8 *pu8Buf,
                                    dm_in size_t uBufCap)
{
  uint8 *pu8Tmp = ((NULL == pu8Buf) || (uBufCap < 65536u)) ? (uint8 *)malloc(65536u) : NULL;
  uint8 *pu8Use = (NULL != pu8Tmp) ? pu8Tmp : pu8Buf;
  size_t uCap = (NULL != pu8Tmp) ? 65536u : uBufCap;
  size_t uRespLen = 0u;
  int32 i32St = 0;

  if (NULL == pu8Use) return;
  if ((DM_PLUG_OK == yw__tray_rpc(pstApp, (uint16)YW_OP_HOTWORD_LIST, 0u, NULL, 0u, pu8Use, uCap,
                                  &uRespLen, &i32St)) &&
      (0 == i32St))
  {
    (void)yw_shell_p1_decode_hotword_list(pu8Use, uRespLen, &pstApp->stHw);
  }
  free(pu8Tmp);
}

static void yw__tray_sync_all(dm_io yw_tray_app_st *pstApp)
{
  uint8 au8Req[64];
  uint8 *pu8Resp = (uint8 *)malloc(65536u);
  size_t uReqLen = 0u;
  size_t uRespLen = 0u;
  int32 i32St = 0;

  if (NULL == pu8Resp) return;
  pstApp->bResyncPending = 0;
  uReqLen = yw_shell_p1_enc_sync_snapshot(au8Req, sizeof(au8Req), (uint8)YW_CLIENT_OS_WINDOWS,
                                          (uint8)YW_CLIENT_ROLE_TRAY_PANEL,
                                          (uint64)GetCurrentProcessId());
  if ((DM_PLUG_OK == yw__tray_rpc(pstApp, (uint16)YW_OP_IME_SYNC_SNAPSHOT, 0u, au8Req, uReqLen,
                                  pu8Resp, 65536u, &uRespLen, &i32St)) &&
      (0 == i32St))
    (void)yw_shell_p1_decode_snapshot(pu8Resp, uRespLen, &pstApp->stSnap);
  if ((DM_PLUG_OK == yw__tray_rpc(pstApp, (uint16)YW_OP_MODEL_LIST, 0u, NULL, 0u, pu8Resp, 65536u,
                                  &uRespLen, &i32St)) &&
      (0 == i32St))
    (void)yw_shell_p1_decode_snapshot(pu8Resp, uRespLen, &pstApp->stSnap);
  yw__tray_fetch_hotwords(pstApp, pu8Resp, 65536u);
  if ((DM_PLUG_OK == yw__tray_rpc(pstApp, (uint16)YW_OP_UPDATER_GET_STATE, 0u, NULL, 0u, pu8Resp,
                                  65536u, &uRespLen, &i32St)) &&
      (0 == i32St))
    (void)yw_shell_p1_decode_snapshot(pu8Resp, uRespLen, &pstApp->stSnap);
  free(pu8Resp);
  pstApp->bAutostart = yw_win_autostart_get();
  pstApp->bVoiceKeyInterrupt = yw_win_voice_key_interrupt_get();
  yw__tray_probe_disk_cache(pstApp);
  yw_tray_p2_sync(&pstApp->stP2, pstApp->bAutostart);
  yw__tray_refresh_ui(pstApp);
}

static void yw__tray_voice_start(dm_io yw_tray_app_st *pstApp, dm_in uint8 u8Mode)
{
  uint8 au8Req[512];
  uint8 au8Resp[256];
  yw_vc_micro_ctx_st stCtx;
  const char *apcTerms[YW_VC_CTX_TERM_MAX];
  uint32 u32I = 0u;
  size_t uReqLen = 0u;
  size_t uRespLen = 0u;
  int32 i32St = 0;

  if (0u == pstApp->stSnap.u8VoiceEnabled) return;
  memset(&stCtx, 0, sizeof(stCtx));
  /* YW-032: 合并起录前密码框硬拒与紧预算(20ms)上下文提取为单次轻探测，杜绝双次 UIA 阻塞吞首字 */
  if ((NULL != pstApp->pstVoiceCoord) &&
      (YW_VC_FOCUS_PASSWORD == yw_win_voice_coord_prepare_start(pstApp->pstVoiceCoord, &stCtx)))
  {
    yw_win_voice_coord_set_active(pstApp->pstVoiceCoord, 0);
    yw_win_voice_bar_show_toast(
        pstApp->pstVoiceBar,
        L"\x5BC6\x7801\x6846\x5185\x5DF2\x7981\x7528\x8BED\x97F3\x8F93\x5165", 2500u);
    return;
  }
  pstApp->bCurUtterMidSentence = stCtx.bMidSentence;
  if (NULL != pstApp->pcLastPartial) pstApp->pcLastPartial[0] = '\0';
  yw__tray_clear_copy_accum(pstApp);
  for (u32I = 0u; (u32I < stCtx.u32TermCount) && (u32I < YW_VC_CTX_TERM_MAX); u32I++)
    apcTerms[u32I] = stCtx.aacTerms[u32I];
  yw_win_voice_coord_set_stopping(pstApp->pstVoiceCoord, 0);
  uReqLen = yw_shell_p1_enc_voice_start_ctx(au8Req, sizeof(au8Req), (uint64)GetCurrentProcessId(),
                                            u8Mode, 0u, apcTerms, (size_t)u32I);
  if (DM_PLUG_OK == yw__tray_rpc(pstApp, (uint16)YW_OP_VOICE_START, 0u, au8Req, uReqLen, au8Resp,
                                 sizeof(au8Resp), &uRespLen, &i32St))
  {
    yw_shell_p1_voice_ev_st *pstEv = (yw_shell_p1_voice_ev_st *)calloc(1u, sizeof(*pstEv));
    if (0 == i32St)
    {
      if ((NULL != pstEv) && (0 == yw_shell_p1_decode_voice_ev(au8Resp, uRespLen, pstEv)))
      {
        pstApp->u64CurUtterID = pstEv->u64UtterID;
        pstApp->stSnap.u8VoiceState = (uint8)YW_WIN_VST_REC;
        yw_win_voice_coord_set_stopping(pstApp->pstVoiceCoord, 0);
        yw_win_voice_coord_set_active(pstApp->pstVoiceCoord, 1);
        yw_win_voice_bar_update_event(pstApp->pstVoiceBar, pstEv);
        yw__tray_refresh_ui(pstApp);
      }
    }
    else
    {
      /* 服务端返回错误（如跨会话密码框 YW_ERR_SECURE_FIELD / 缺模型 / 无麦）显性提示 */
      yw_win_voice_coord_set_stopping(pstApp->pstVoiceCoord, 0);
      yw_win_voice_coord_set_active(pstApp->pstVoiceCoord, 0);
      if (NULL != pstEv)
      {
        pstEv->u8State = (uint8)YW_WIN_VST_IDLE;
        pstEv->i32WarnCode = i32St;
        yw_win_voice_bar_update_event(pstApp->pstVoiceBar, pstEv);
      }
    }
    free(pstEv);
  }
}

static void yw__tray_voice_stop_ex(dm_io yw_tray_app_st *pstApp, dm_in uint16 u16Op,
                                   dm_in int bKeepVoiceBar)
{
  uint8 au8Req[64];
  uint8 au8Resp[64];
  size_t uRespLen = 0u;
  int32 i32St = 0;
  int iRc = DM_PLUG_ERR_NOT_CON;
  size_t uReqLen = yw_shell_p1_enc_voice_utter(au8Req, sizeof(au8Req),
                                               (uint64)GetCurrentProcessId(), pstApp->u64CurUtterID);
  if ((uint16)YW_OP_VOICE_STOP == u16Op) yw_win_voice_coord_set_stopping(pstApp->pstVoiceCoord, 1);
  iRc = yw__tray_rpc(pstApp, u16Op, 0u, au8Req, uReqLen, au8Resp, sizeof(au8Resp), &uRespLen,
                     &i32St);
  if (((uint16)YW_OP_VOICE_CANCEL == u16Op) || (DM_PLUG_OK != iRc) || (0 != i32St))
  {
    if ((NULL != pstApp->pcLastPartial) && ('\0' != pstApp->pcLastPartial[0]))
    {
      yw_shell_voice_draft_record_partial(&pstApp->stDrafts, pstApp->u64CurUtterID,
                                          pstApp->pcLastPartial);
      pstApp->pcLastPartial[0] = '\0';
    }
    yw__tray_clear_copy_accum(pstApp);
    pstApp->bCurUtterMidSentence = 0;
    pstApp->stSnap.u8VoiceState = (uint8)YW_WIN_VST_IDLE;
    yw_win_voice_coord_set_stopping(pstApp->pstVoiceCoord, 0);
    yw_win_voice_coord_set_active(pstApp->pstVoiceCoord, 0);
    if (0 == bKeepVoiceBar) yw_win_voice_bar_hide(pstApp->pstVoiceBar);
    yw__tray_refresh_ui(pstApp);
  }
  else if (((uint16)YW_OP_VOICE_STOP == u16Op) && (uRespLen > 0u))
  {
    yw_shell_p1_voice_ev_st *pstRespEv = (yw_shell_p1_voice_ev_st *)calloc(1u, sizeof(*pstRespEv));
    if ((NULL != pstRespEv) && (0 == yw_shell_p1_decode_voice_ev(au8Resp, uRespLen, pstRespEv)))
    {
      if (((uint8)YW_WIN_VST_IDLE == pstRespEv->u8State) &&
          ((uint8)YW_WIN_VST_IDLE != pstApp->stSnap.u8VoiceState))
      {
        pstApp->bCurUtterMidSentence = 0;
        pstApp->stSnap.u8VoiceState = (uint8)YW_WIN_VST_IDLE;
        yw_win_voice_coord_set_stopping(pstApp->pstVoiceCoord, 0);
        yw_win_voice_coord_set_active(pstApp->pstVoiceCoord, 0);
        if ((NULL != pstApp->pcCopyAccum) && ('\0' != pstApp->pcCopyAccum[0]))
        {
          (void)yw_win_clipboard_set_utf8(pstApp->hwndHost, pstApp->pcCopyAccum);
          yw_win_voice_bar_show_copied(pstApp->pstVoiceBar, pstApp->pcCopyAccum);
          yw__tray_clear_copy_accum(pstApp);
        }
        else
        {
          yw_win_voice_bar_hide(pstApp->pstVoiceBar);
        }
        yw__tray_refresh_ui(pstApp);
      }
      else if ((uint8)YW_WIN_VST_ASR == pstRespEv->u8State)
      {
        pstApp->stSnap.u8VoiceState = (uint8)YW_WIN_VST_ASR;
        if (NULL != pstApp->pstVoiceCoord)
        {
          (void)yw_win_voice_coord_on_voice_state(pstApp->pstVoiceCoord, (uint8)YW_WIN_VST_ASR,
                                                  pstApp->u64CurUtterID, pstRespEv->u64UtterID);
        }
        yw_win_voice_bar_update_event(pstApp->pstVoiceBar, pstRespEv);
        yw__tray_refresh_ui(pstApp);
      }
    }
    free(pstRespEv);
  }
  else if ((uint16)YW_OP_VOICE_STOP == u16Op)
  {
    /* YW-053: 同步响应无 body 时也立刻同步悬浮球到 ASR 态（熄灭录音光晕，保留保底落字） */
    yw__tray_refresh_ui(pstApp);
  }
}

static void yw__tray_voice_stop(dm_io yw_tray_app_st *pstApp, dm_in uint16 u16Op)
{
  yw__tray_voice_stop_ex(pstApp, u16Op, 0);
}

static yw_vc_deliver_res_et yw__tray_deliver_voice_text(dm_io yw_tray_app_st *pstApp,
                                                        dm_io yw_shell_p1_voice_ev_st *pstEv,
                                                        dm_in int bPartial)
{
  yw_vc_deliver_res_et eRes = YW_VC_DELIVER_NONE;
  yw_win_vbar_dual_act_et eBubAct = YW_VBAR_DUAL_NONE;
  int bHasAccum = 0;

  if (0 != pstApp->bCurUtterMidSentence) (void)yw_win_voice_trim_mid_sentence(pstEv->acFinalText, 1);
  if (0 != bPartial)
    yw_shell_voice_draft_record_partial(&pstApp->stDrafts, pstEv->u64UtterID, pstEv->acFinalText);
  else
    yw_shell_voice_draft_append(&pstApp->stDrafts, pstEv->u64UtterID, pstEv->acFinalText);
  eRes = yw_win_voice_coord_deliver(pstApp->pstVoiceCoord, pstEv);

  /* YW-066: 双模式语音气泡收敛（模式一有框落字即清预览；模式二无框多段累计写剪贴板、停录才弹已复制） */
  if (YW_VC_DELIVER_COPIED == eRes)
  {
    if ((NULL != pstApp->pcCopyAccum) && (pstApp->uCopyAccumCap > 0u))
    {
      (void)yw_win_voice_accum_append(pstApp->pcCopyAccum, pstApp->uCopyAccumCap,
                                      pstEv->acFinalText);
      (void)yw_win_clipboard_set_utf8(pstApp->hwndHost, pstApp->pcCopyAccum);
    }
  }
  else if ((YW_VC_DELIVER_TSF == eRes) || (YW_VC_DELIVER_SENDINPUT == eRes))
  {
    yw__tray_clear_copy_accum(pstApp);
  }

  bHasAccum = ((NULL != pstApp->pcCopyAccum) && ('\0' != pstApp->pcCopyAccum[0])) ? 1 : 0;
  eBubAct = yw_win_voice_bubble_decide_after_deliver((int)eRes, pstEv->u8State, bHasAccum);
  if (YW_VBAR_DUAL_CLEAR_BUBBLE == eBubAct)
  {
    yw_win_voice_bar_clear_bubble(pstApp->pstVoiceBar);
  }
  else if (YW_VBAR_DUAL_UPDATE_PREVIEW == eBubAct)
  {
    const char *pcPrev = (0 != bHasAccum) ? pstApp->pcCopyAccum : pstEv->acFinalText;
    yw_win_voice_bar_set_preview(pstApp->pstVoiceBar, pcPrev);
  }
  else if (YW_VBAR_DUAL_SHOW_COPIED == eBubAct)
  {
    const char *pcFull = (0 != bHasAccum) ? pstApp->pcCopyAccum : pstEv->acFinalText;
    if (0 != bHasAccum)
    {
      (void)yw_win_clipboard_set_utf8(pstApp->hwndHost, pcFull);
    }
    yw_win_voice_bar_show_copied(pstApp->pstVoiceBar, pcFull);
    yw__tray_clear_copy_accum(pstApp);
  }

  if (NULL != pstApp->pcLastPartial) pstApp->pcLastPartial[0] = '\0';
  return eRes;
}

static yw_vc_deliver_res_et yw__tray_keep_partial_and_cancel(dm_io yw_tray_app_st *pstApp)
{
  yw_vc_deliver_res_et eRes = YW_VC_DELIVER_NONE;
  int bHadAccum = ((NULL != pstApp->pcCopyAccum) && ('\0' != pstApp->pcCopyAccum[0])) ? 1 : 0;
  int bKeepBar = 0;

  if ((NULL != pstApp->pcLastPartial) && ('\0' != pstApp->pcLastPartial[0]))
  {
    yw_shell_p1_voice_ev_st *pstEv = (yw_shell_p1_voice_ev_st *)calloc(1u, sizeof(*pstEv));
    if (NULL != pstEv)
    {
      pstEv->u64UtterID = pstApp->u64CurUtterID;
      pstEv->u8State = (uint8)YW_WIN_VST_IDLE;
      (void)snprintf(pstEv->acFinalText, sizeof(pstEv->acFinalText), "%s", pstApp->pcLastPartial);
      eRes = yw__tray_deliver_voice_text(pstApp, pstEv, 1);
      free(pstEv);
      if ((YW_VC_DELIVER_COPIED == eRes) || ((0 != bHadAccum) && (YW_VC_DELIVER_NONE == eRes)))
      {
        bKeepBar = 1;
      }
    }
    else
    {
      pstApp->pcLastPartial[0] = '\0';
    }
  }
  else if (0 != bHadAccum)
  {
    /* YW-066: 仅有无框前段累计而无尾段流式词时，完整累计写入剪贴板并弹已复制不丢前段 */
    (void)yw_win_clipboard_set_utf8(pstApp->hwndHost, pstApp->pcCopyAccum);
    yw_win_voice_bar_show_copied(pstApp->pstVoiceBar, pstApp->pcCopyAccum);
    yw__tray_clear_copy_accum(pstApp);
    eRes = YW_VC_DELIVER_COPIED;
    bKeepBar = 1;
  }
  yw__tray_voice_stop_ex(pstApp, (uint16)YW_OP_VOICE_CANCEL, bKeepBar);
  return eRes;
}

static void yw__tray_keep_partial_and_send_enter(dm_io yw_tray_app_st *pstApp)
{
  if (NULL == pstApp)
  {
    return;
  }
  (void)yw__tray_keep_partial_and_cancel(pstApp);
  /* YW-040 / YW-052: 先保底落字/复制并清零语音状态，再经 SendInput（自带 LLKHF_INJECTED 防自激）补发回车 */
  yw_win_send_vkey(VK_RETURN, 0);
  return;
}

static void yw__tray_dispatch_hk_act(dm_io yw_tray_app_st *pstApp, dm_in yw_win_hk_act_et eAct)
{
  if (YW_HK_ACT_START_HOLD == eAct)
    yw__tray_voice_start(pstApp, 1u);
  else if (YW_HK_ACT_START_LOCK == eAct)
    yw__tray_voice_start(pstApp, 2u);
  else if (YW_HK_ACT_STOP == eAct)
    yw__tray_voice_stop(pstApp, (uint16)YW_OP_VOICE_STOP);
  else if (YW_HK_ACT_KEEP_PARTIAL == eAct)
    (void)yw__tray_keep_partial_and_cancel(pstApp);
  else if (YW_HK_ACT_KEEP_PARTIAL_ENTER == eAct)
    yw__tray_keep_partial_and_send_enter(pstApp);
  else if (YW_HK_ACT_CANCEL == eAct)
    yw__tray_voice_stop(pstApp, (uint16)YW_OP_VOICE_CANCEL);
}

static void yw__tray_on_voice_notify(dm_io yw_tray_app_st *pstApp, dm_in const uint8 *pu8Data,
                                     dm_in size_t uLen)
{
  yw_shell_p1_voice_ev_st *pstEv = (yw_shell_p1_voice_ev_st *)calloc(1u, sizeof(*pstEv));
  if (NULL == pstEv) return;
  if (0 == yw_shell_p1_decode_voice_ev(pu8Data, uLen, pstEv))
  {
    uint8 u8PrevState = pstApp->stSnap.u8VoiceState;
    int bAcceptState = 1;
    if (NULL != pstApp->pstVoiceCoord)
    {
      bAcceptState = yw_win_voice_coord_on_voice_state(pstApp->pstVoiceCoord, pstEv->u8State,
                                                       pstApp->u64CurUtterID, pstEv->u64UtterID);
    }
    if (0 != bAcceptState)
    {
      pstApp->stSnap.u8VoiceState = pstEv->u8State;
      if (0u != pstEv->u64UtterID) pstApp->u64CurUtterID = pstEv->u64UtterID;
      yw_win_voice_bar_update_event(pstApp->pstVoiceBar, pstEv);
    }

    if (('\0' != pstEv->acRawText[0]) && (NULL != pstApp->pcLastPartial) &&
        (pstApp->uLastPartialCap > 0u))
      (void)snprintf(pstApp->pcLastPartial, pstApp->uLastPartialCap, "%s", pstEv->acRawText);

    /* YW-066: 无框多段累计态收到新段流式预览，拼成 pcCopyAccum + acRawText 保留前段上下文 */
    if ((0 != bAcceptState) && (0 == pstEv->i32WarnCode) && ('\0' == pstEv->acFinalText[0]) &&
        (0 != yw__tray_is_voice_active(pstEv->u8State)) && (NULL != pstApp->pcCopyAccum) &&
        ('\0' != pstApp->pcCopyAccum[0]) && ('\0' != pstEv->acRawText[0]))
    {
      char acCombined[1024];
      (void)yw_win_voice_accum_compose_preview(pstApp->pcCopyAccum, pstEv->acRawText, acCombined,
                                               sizeof(acCombined));
      yw_win_voice_bar_set_preview(pstApp->pstVoiceBar, acCombined);
    }

    if ('\0' != pstEv->acFinalText[0])
      (void)yw__tray_deliver_voice_text(pstApp, pstEv, 0);
    else if ((0 != bAcceptState) && ((uint8)YW_WIN_VST_IDLE == pstEv->u8State))
    {
      if ((NULL != pstApp->pcLastPartial) && ('\0' != pstApp->pcLastPartial[0]))
      {
        yw_shell_voice_draft_record_partial(&pstApp->stDrafts, pstEv->u64UtterID,
                                            pstApp->pcLastPartial);
        pstApp->pcLastPartial[0] = '\0';
      }
      if ((NULL != pstApp->pcCopyAccum) && ('\0' != pstApp->pcCopyAccum[0]))
      {
        (void)yw_win_clipboard_set_utf8(pstApp->hwndHost, pstApp->pcCopyAccum);
        yw_win_voice_bar_show_copied(pstApp->pstVoiceBar, pstApp->pcCopyAccum);
        yw__tray_clear_copy_accum(pstApp);
      }
    }
    if ((0 != bAcceptState) && ((uint8)YW_WIN_VST_IDLE == pstEv->u8State))
    {
      pstApp->bCurUtterMidSentence = 0;
      yw__tray_clear_copy_accum(pstApp);
    }
    if ((0 != bAcceptState) && (u8PrevState != pstEv->u8State)) yw__tray_refresh_ui(pstApp);
  }
  free(pstEv);
}

static void yw__tray_on_notify(dm_io void *pvUser, dm_in const dm_plug_notify_st *pstNote)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;

  if ((NULL == pstApp) || (NULL == pstNote))
  {
    return;
  }
  switch (pstNote->u16TopicID)
  {
  case YW_TOPIC_VOICE_STATE:
    yw__tray_on_voice_notify(pstApp, pstNote->pu8Data, pstNote->uLen);
    break;
  case YW_TOPIC_DICT_MODE_CHANGED:
  case YW_TOPIC_MODEL_STATE:
  case YW_TOPIC_CONFIG_CHANGED:
    (void)yw_shell_p1_decode_snapshot(pstNote->pu8Data, pstNote->uLen, &pstApp->stSnap);
    yw__tray_probe_disk_cache(pstApp);
    yw__tray_refresh_ui(pstApp);
    break;
  case YW_TOPIC_IME_LANG_CHANGED:
  case YW_TOPIC_MODEL_PROGRESS:
  case YW_TOPIC_UPDATER_STATE:
    (void)yw_shell_p1_decode_snapshot(pstNote->pu8Data, pstNote->uLen, &pstApp->stSnap);
    yw__tray_refresh_ui(pstApp);
    break;
  case YW_TOPIC_HOTWORD_CHANGED:
    yw__tray_fetch_hotwords(pstApp, NULL, 0u);
    yw__tray_refresh_ui(pstApp);
    break;
  default:
    (void)yw_tray_p2_on_notify(&pstApp->stP2, pstNote);
    break;
  }
  return;
}

/* ==================== 面板 / 浮球 / 语音条共享回调 ==================== */

static void yw__act_toggle_lang(dm_io void *pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  uint8 u8Next = (YW_WIN_LANG_EN == pstApp->stSnap.u8Lang) ? YW_WIN_LANG_ZH : YW_WIN_LANG_EN;
  uint8 au8Req[64];
  uint8 au8Resp[64];
  size_t uReqLen = yw_shell_p1_enc_set_lang(au8Req, sizeof(au8Req), 0u, u8Next, 1u);

  if (DM_PLUG_OK == yw__tray_rpc(pstApp, (uint16)YW_OP_IME_SET_LANG, 0u, au8Req, uReqLen, au8Resp,
                                 sizeof(au8Resp), NULL, NULL))
  {
    pstApp->stSnap.u8Lang = u8Next;
    yw__tray_refresh_ui(pstApp);
  }
  return;
}

static void yw__act_set_u8_opt(dm_io yw_tray_app_st *pstApp, dm_in uint16 u16SubOp,
                               dm_in uint16 u16Tag, dm_in uint8 u8Val, dm_io uint8 *pu8Dst)
{
  uint8 au8Req[32];
  uint8 au8Resp[32];
  size_t uReqLen = yw_shell_p1_enc_tlv_u8(au8Req, sizeof(au8Req), u16Tag, u8Val);

  if (DM_PLUG_OK == yw__tray_rpc(pstApp, (uint16)YW_OP_SETTINGS_UPDATE, u16SubOp, au8Req, uReqLen,
                                 au8Resp, sizeof(au8Resp), NULL, NULL))
  {
    *pu8Dst = u8Val;
    yw__tray_refresh_ui(pstApp);
  }
  return;
}

static void yw__act_toggle_voice(dm_io void *pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  yw__act_set_u8_opt(pstApp, (uint16)YW_SUBOP_SETTINGS_VOICE_ENABLED, YW_T_VOICE_ENABLED,
                     (0u != pstApp->stSnap.u8VoiceEnabled) ? 0u : 1u,
                     &pstApp->stSnap.u8VoiceEnabled);
}

static void yw__act_set_hotkey(dm_io void *pvUser, dm_in const yw_shell_hotkey_st *pstHk)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  uint8 au8Blob[12];
  uint8 au8Req[32];
  uint8 au8Resp[32];
  size_t uReqLen = 0u;

  if (YW_ERR_OK != yw_shell_hotkey_encode(pstHk, au8Blob)) return;
  uReqLen = yw_shell_p1_enc_tlv_bytes(au8Req, sizeof(au8Req), YW_T_HOTKEY_BLOB, au8Blob, 12u);
  if (DM_PLUG_OK == yw__tray_rpc(pstApp, (uint16)YW_OP_SETTINGS_UPDATE,
                                 (uint16)YW_SUBOP_SETTINGS_HOTKEY, au8Req, uReqLen, au8Resp,
                                 sizeof(au8Resp), NULL, NULL))
  {
    pstApp->stSnap.stHotkey = *pstHk;
    yw__tray_refresh_ui(pstApp);
  }
  return;
}

static void yw__act_record_hk_changed(dm_io void *pvUser, dm_in int bRecording)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  pstApp->bRecordingHk = (0 != bRecording) ? 1 : 0;
  if (NULL != pstApp->pstVoiceCoord)
  {
    yw_win_voice_coord_sync_config(pstApp->pstVoiceCoord, (0u != pstApp->stSnap.u8VoiceEnabled),
                                   &pstApp->stSnap.stHotkey, pstApp->bRecordingHk);
  }
  return;
}

static void yw__act_set_voice_lang(dm_io void *pvUser, dm_in uint8 u8VoiceLang)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  yw__act_set_u8_opt(pstApp, (uint16)YW_SUBOP_SETTINGS_VOICE_LANG, YW_T_VOICE_LANG, u8VoiceLang,
                     &pstApp->stSnap.u8VoiceLang);
}

static void yw__act_query_mics(dm_io void *pvUser, dm_out yw_shell_p1_audio_dev_list_st *pstOut)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  uint8 au8Resp[8192];
  size_t uRespLen = 0u;
  int32 i32St = 0;

  if (NULL != pstOut) memset(pstOut, 0, sizeof(*pstOut));
  if ((DM_PLUG_OK == yw__tray_rpc(pstApp, (uint16)YW_OP_AUDIO_LIST_DEVICES, 0u, NULL, 0u, au8Resp,
                                  sizeof(au8Resp), &uRespLen, &i32St)) &&
      (0 == i32St) && (NULL != pstOut))
  {
    (void)yw_shell_p1_decode_audio_devs(au8Resp, uRespLen, pstOut);
  }
  return;
}

static void yw__act_select_mic(dm_io void *pvUser, dm_in const char *pcDevName)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  uint8 au8Req[192];
  uint8 au8Resp[32];
  const char *pcSafe = (NULL != pcDevName) ? pcDevName : "";
  size_t uReqLen = yw_shell_p1_enc_tlv_str(au8Req, sizeof(au8Req), YW_T_VOICE_MIC_DEV, pcSafe);

  if (DM_PLUG_OK == yw__tray_rpc(pstApp, (uint16)YW_OP_SETTINGS_UPDATE,
                                 (uint16)YW_SUBOP_SETTINGS_VOICE_MIC, au8Req, uReqLen, au8Resp,
                                 sizeof(au8Resp), NULL, NULL))
  {
    (void)snprintf(pstApp->stSnap.acVoiceMicDev, sizeof(pstApp->stSnap.acVoiceMicDev), "%s",
                   pcSafe);
    yw__tray_refresh_ui(pstApp);
  }
  return;
}

static void yw__act_toggle_float_btn(dm_io void *pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  yw__act_set_u8_opt(pstApp, (uint16)YW_SUBOP_SETTINGS_VOICE_FLOAT_BTN, YW_T_VOICE_FLOAT_BTN,
                     (0u != pstApp->stSnap.u8VoiceFloatBtn) ? 0u : 1u,
                     &pstApp->stSnap.u8VoiceFloatBtn);
}

static void yw__act_toggle_voice_key_interrupt(dm_io void *pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  int bNext = (0 != pstApp->bVoiceKeyInterrupt) ? 0 : 1;

  if (0 == yw_win_voice_key_interrupt_set(bNext))
  {
    pstApp->bVoiceKeyInterrupt = bNext;
    if (NULL != pstApp->pstVoiceCoord)
    {
      yw_win_voice_coord_set_key_interrupt(pstApp->pstVoiceCoord, bNext);
    }
    yw__tray_refresh_ui(pstApp);
  }
  return;
}

static void yw__act_orb_toggle_voice(dm_io void *pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if (0 != yw__tray_is_voice_stopping(pstApp))
    (void)yw__tray_keep_partial_and_cancel(pstApp);
  else if ((uint8)YW_WIN_VST_REC == pstApp->stSnap.u8VoiceState)
    yw__tray_voice_stop(pstApp, (uint16)YW_OP_VOICE_STOP);
  else
    yw__tray_voice_start(pstApp, 2u);
}

static void yw__act_orb_keep_partial(dm_io void *pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if (NULL != pstApp)
  {
    (void)yw__tray_keep_partial_and_cancel(pstApp);
  }
}

static void yw__act_orb_send_return(dm_io void *pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if (NULL == pstApp)
  {
    return;
  }
  /* YW-052: ASR 转写态点悬浮球「回车发送 ↵」先保底落字/无焦点复制再发 VK_RETURN（带防自激） */
  if (0 != yw__tray_is_voice_stopping(pstApp))
  {
    yw__tray_keep_partial_and_send_enter(pstApp);
  }
  else
  {
    yw_win_send_vkey(VK_RETURN, 0);
  }
  return;
}

static void yw__tray_show_tab(dm_io yw_tray_app_st *pstApp, dm_in int iTab, dm_in POINT ptAnchor);

static int yw__tray_probe_local_model_ready(dm_in const char *pcSnapModelDir,
                                            dm_in const char *pcModelToken)
{
  yw_win_local_asr_info_st stInfo;
  wchar_t awRoot[MAX_PATH * 2];

  if ((NULL != pcSnapModelDir) && ('\0' != pcSnapModelDir[0]) &&
      (yw_win_utf8_to_wide(pcSnapModelDir, awRoot, MAX_PATH * 2u) > 0) &&
      (0 != yw_tray_probe_local_asr_in_dir(awRoot, pcModelToken, &stInfo)))
  {
    return 1;
  }
  {
    wchar_t awExe[MAX_PATH];
    DWORD dwN = GetModuleFileNameW(NULL, awExe, (DWORD)MAX_PATH);
    if ((dwN > 0u) && (dwN < (DWORD)MAX_PATH))
    {
      wchar_t *pwSlash = wcsrchr(awExe, L'\\');
      if (NULL == pwSlash) pwSlash = wcsrchr(awExe, L'/');
      if (NULL != pwSlash)
      {
        *pwSlash = L'\0';
        (void)_snwprintf(awRoot, MAX_PATH * 2u, L"%ls\\models", awExe);
        awRoot[MAX_PATH * 2u - 1u] = L'\0';
        if (0 != yw_tray_probe_local_asr_in_dir(awRoot, pcModelToken, &stInfo)) return 1;
      }
    }
  }
  {
    wchar_t awLocal[MAX_PATH];
    DWORD dwN = GetEnvironmentVariableW(L"LOCALAPPDATA", awLocal, (DWORD)MAX_PATH);
    if ((dwN > 0u) && (dwN < (DWORD)MAX_PATH))
    {
      (void)_snwprintf(awRoot, MAX_PATH * 2u, L"%ls\\Yiwei\\models", awLocal);
      awRoot[MAX_PATH * 2u - 1u] = L'\0';
      if (0 != yw_tray_probe_local_asr_in_dir(awRoot, pcModelToken, &stInfo)) return 1;
    }
  }
  return 0;
}

static void yw__act_orb_query_toolbox(dm_io void *pvUser,
                                      dm_out yw_win_toolbox_menu_state_st *pstOut)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;

  if ((NULL == pstApp) || (NULL == pstOut)) return;
  memset(pstOut, 0, sizeof(*pstOut));
  (void)snprintf(pstOut->acCapHotkey, sizeof(pstOut->acCapHotkey), "%s",
                 ('\0' != pstApp->stP2.stState.acCapHotkey[0]) ? pstApp->stP2.stState.acCapHotkey
                                                               : "shift+ctrl+a");
  pstOut->bCapEnabled =
      (0u != (pstApp->stP2.stState.u8Flags & YW_P2_CFG_FLAG_CAP_ENABLED)) ? 1 : 0;
  pstOut->u8VoiceLang = pstApp->stSnap.u8VoiceLang;
  (void)snprintf(pstOut->acMicDev, sizeof(pstOut->acMicDev), "%s", pstApp->stSnap.acVoiceMicDev);
  yw__act_query_mics(pstApp, &pstOut->stMics);
  pstOut->eLocalPref = yw_shell_p1_parse_asr_model_pref(pstApp->stSnap.acAsrModel);
  pstOut->bQwen3Ready = yw__tray_probe_local_model_ready(pstApp->stSnap.acModelDir, "qwen3");
  pstOut->bSenseVoiceReady =
      yw__tray_probe_local_model_ready(pstApp->stSnap.acModelDir, "sensevoice");
  (void)yw_tray_remote_asr_get_menu_info(&pstOut->bRemoteConfigured, &pstOut->bRemoteEnabled,
                                         pstOut->acRemoteLabel, sizeof(pstOut->acRemoteLabel));
  return;
}

static void yw__act_orb_trigger_capture(dm_io void *pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if (NULL != pstApp) yw_tray_p2_trigger_cap(&pstApp->stP2, (uint8)YW_CAP_MODE_SHOT);
  return;
}

static void yw__act_orb_select_local_asr_model(dm_io void *pvUser, dm_in const char *pcModelToken)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  uint8 au8Req[96];
  uint8 au8Resp[64];
  const char *pcSafe = (NULL != pcModelToken) ? pcModelToken : "";
  size_t uReqLen = 0u;
  int32 i32St = 0;
  int bRemoteOn = 0;

  if (NULL == pstApp) return;
  (void)yw_tray_remote_asr_get_menu_info(NULL, &bRemoteOn, NULL, 0u);
  if (0 != bRemoteOn) (void)yw_tray_remote_asr_set_enabled(0);
  uReqLen = yw_shell_p1_enc_tlv_str(au8Req, sizeof(au8Req), YW_T_ASR_MODEL, pcSafe);
  if ((DM_PLUG_OK == yw__tray_rpc(pstApp, (uint16)YW_OP_SETTINGS_UPDATE,
                                  (uint16)YW_SUBOP_SETTINGS_ASR_MODEL, au8Req, uReqLen, au8Resp,
                                  sizeof(au8Resp), NULL, &i32St)) &&
      (0 == i32St))
  {
    (void)snprintf(pstApp->stSnap.acAsrModel, sizeof(pstApp->stSnap.acAsrModel), "%s", pcSafe);
  }
  yw__tray_sync_all(pstApp);
  return;
}

static void yw__act_orb_select_remote_asr(dm_io void *pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if ((NULL != pstApp) && (0 != yw_tray_remote_asr_set_enabled(1))) yw__tray_sync_all(pstApp);
  return;
}

static void yw__act_on_remote_asr_changed(dm_io void *pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  yw_tray_remote_asr_refresh_summary();
  if (NULL != pstApp) yw__tray_sync_all(pstApp);
  return;
}

static void yw__act_orb_open_remote_asr_config(dm_io void *pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if (NULL != pstApp)
    yw_tray_remote_asr_show_dialog(pstApp->hInst, pstApp->hwndHost, yw__act_on_remote_asr_changed,
                                   pstApp);
  return;
}

static void yw__act_orb_open_settings(dm_io void *pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  POINT pt = {0, 0};
  if (NULL == pstApp) return;
  (void)GetCursorPos(&pt);
  yw__tray_sync_all(pstApp);
  yw__tray_show_tab(pstApp, 0, pt);
  return;
}

static void yw__act_disable_float_btn(dm_io void *pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  yw__act_set_u8_opt(pstApp, (uint16)YW_SUBOP_SETTINGS_VOICE_FLOAT_BTN, YW_T_VOICE_FLOAT_BTN, 0u,
                     &pstApp->stSnap.u8VoiceFloatBtn);
}

static void yw__act_vbar_stop(dm_io void *pvUser)
{
  yw__tray_voice_stop((yw_tray_app_st *)pvUser, (uint16)YW_OP_VOICE_STOP);
}

static void yw__act_vbar_cancel(dm_io void *pvUser)
{
  yw__tray_voice_stop((yw_tray_app_st *)pvUser, (uint16)YW_OP_VOICE_CANCEL);
}

static void yw__act_vbar_copy(dm_io void *pvUser, dm_in const char *pcUtf8)
{
  (void)yw_win_clipboard_set_utf8(((yw_tray_app_st *)pvUser)->hwndHost, pcUtf8);
}

static void yw__act_word_op(dm_io yw_tray_app_st *pstApp, dm_in uint16 u16Op,
                            dm_in const char *pcWord)
{
  uint8 au8Req[256];
  uint8 au8Resp[64];
  size_t uReqLen = yw_shell_p1_enc_word(au8Req, sizeof(au8Req), pcWord);
  if (uReqLen > 0u)
  {
    (void)yw__tray_rpc(pstApp, u16Op, 0u, au8Req, uReqLen, au8Resp, sizeof(au8Resp), NULL, NULL);
    yw__tray_sync_all(pstApp);
  }
}

static void yw__act_add_hotword(dm_io void *pvUser, dm_in const char *pcWord)
{
  yw__act_word_op((yw_tray_app_st *)pvUser, (uint16)YW_OP_HOTWORD_UPSERT, pcWord);
}

static void yw__act_del_hotword(dm_io void *pvUser, dm_in const char *pcWord)
{
  yw__act_word_op((yw_tray_app_st *)pvUser, (uint16)YW_OP_HOTWORD_DELETE, pcWord);
}

static void yw__act_model_op(dm_io yw_tray_app_st *pstApp, dm_in uint16 u16Op,
                             dm_in const char *pcModelID, dm_in int bWithMirror)
{
  uint8 au8Req[128];
  uint8 au8Resp[64];
  size_t uReqLen = yw_shell_p1_enc_model_id(au8Req, sizeof(au8Req), pcModelID, bWithMirror, 0u);
  if (uReqLen > 0u)
  {
    (void)yw__tray_rpc(pstApp, u16Op, 0u, au8Req, uReqLen, au8Resp, sizeof(au8Resp), NULL, NULL);
    yw__tray_sync_all(pstApp);
  }
  return;
}

static void yw__act_model_download(dm_io void *pvUser, dm_in const char *pcModelID)
{
  yw__act_model_op((yw_tray_app_st *)pvUser, (uint16)YW_OP_MODEL_DOWNLOAD, pcModelID, 1);
}

static void yw__act_model_cancel(dm_io void *pvUser, dm_in const char *pcModelID)
{
  yw__act_model_op((yw_tray_app_st *)pvUser, (uint16)YW_OP_MODEL_CANCEL, pcModelID, 0);
}

static void yw__act_model_delete(dm_io void *pvUser, dm_in const char *pcModelID)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  yw_win_local_asr_kind_et eKind = yw_tray_parse_asr_model_pref(pcModelID);
  const char *pcUnloadId = yw_tray_local_asr_model_id(YW_WIN_LOCAL_ASR_QWEN3);
  uint8 au8Req[128];
  uint8 au8Resp[64];
  size_t uReqLen = 0u;
  int iDelRc = 0;

  if (NULL == pstApp)
  {
    return;
  }
  if (YW_WIN_LOCAL_ASR_NONE == eKind)
  {
    eKind = pstApp->stLocalAsr.eReadyKind;
  }
  /* YW-038: 先经 YW_OP_MODEL_DELETE 通知守护进程串行卸载 ASR 引擎释放句柄，再清理本地模型目录 */
  if (NULL != pcUnloadId)
  {
    uReqLen = yw_shell_p1_enc_model_id(au8Req, sizeof(au8Req), pcUnloadId, 0, 0u);
    if (uReqLen > 0u)
    {
      (void)yw__tray_rpc_ex(pstApp, (uint16)YW_OP_MODEL_DELETE, 0u, au8Req, uReqLen, au8Resp,
                            sizeof(au8Resp), NULL, NULL, 1500u);
    }
  }
  if ((NULL != pcModelID) && ('\0' != pcModelID[0]) &&
      ((NULL == pcUnloadId) || (0 != strcmp(pcModelID, pcUnloadId))))
  {
    uReqLen = yw_shell_p1_enc_model_id(au8Req, sizeof(au8Req), pcModelID, 0, 0u);
    if (uReqLen > 0u)
    {
      (void)yw__tray_rpc_ex(pstApp, (uint16)YW_OP_MODEL_DELETE, 0u, au8Req, uReqLen, au8Resp,
                            sizeof(au8Resp), NULL, NULL, 1500u);
    }
  }
  if (YW_WIN_LOCAL_ASR_NONE != eKind)
  {
    iDelRc = yw_tray_delete_local_asr(pstApp->stSnap.acModelDir, eKind);
    if (iDelRc < 0)
    {
      (void)lstrcpynW(pstApp->awNotice,
                      L"\x90E8\x5206\x6A21\x578B\x6587\x4EF6\x88AB\x5360\x7528\xFF0C\x8BF7\x91CD\x8BD5",
                      128);
    }
    else
    {
      pstApp->awNotice[0] = L'\0';
    }
  }
  yw__tray_probe_disk_cache(pstApp);
  yw__tray_refresh_ui(pstApp);
  yw__tray_sync_all(pstApp);
  return;
}

static void yw__act_cycle_idle(dm_io void *pvUser)
{
  static const uint16 s_au16Steps[5] = {1u, 3u, 5u, 10u, 30u};
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  uint16 u16Next = 5u;
  uint8 au8Req[32];
  uint8 au8Resp[32];
  size_t uI = 0u;
  size_t uReqLen = 0u;

  for (uI = 0u; uI < 5u; uI++)
  {
    if (s_au16Steps[uI] == pstApp->stSnap.u16IdleMin)
    {
      u16Next = s_au16Steps[(uI + 1u) % 5u];
      break;
    }
  }
  uReqLen = yw_shell_p1_enc_tlv_u16(au8Req, sizeof(au8Req), YW_T_IDLE_MIN, u16Next);
  if (DM_PLUG_OK == yw__tray_rpc(pstApp, (uint16)YW_OP_SETTINGS_UPDATE,
                                 (uint16)YW_SUBOP_SETTINGS_IDLE_MIN, au8Req, uReqLen, au8Resp,
                                 sizeof(au8Resp), NULL, NULL))
  {
    pstApp->stSnap.u16IdleMin = u16Next;
    yw__tray_refresh_ui(pstApp);
  }
  return;
}

static void yw__act_toggle_dict(dm_io void *pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  uint8 u8Next = ((uint8)YW_WIN_DICT_LARGE == pstApp->stSnap.u8DictKind)
                     ? (uint8)YW_WIN_DICT_COMPACT
                     : (uint8)YW_WIN_DICT_LARGE;

  /* IME-01: 切大词库前实测本地文件，缺失则拒绝假切换并给出明确引导 */
  pstApp->bLargeDictReady = yw_tray_probe_large_dict_ready();
  if (((uint8)YW_WIN_DICT_LARGE == u8Next) && (0 == pstApp->bLargeDictReady))
  {
    (void)lstrcpynW(pstApp->awNotice, L"未检测到本地大词库文件", 128);
    yw__tray_refresh_ui(pstApp);
    return;
  }
  pstApp->awNotice[0] = L'\0';
  yw__act_set_u8_opt(pstApp, (uint16)YW_SUBOP_SETTINGS_DICT_MODE, YW_T_DICT_KIND, u8Next,
                     &pstApp->stSnap.u8DictKind);
}

static void yw__tray_set_autostart(dm_io yw_tray_app_st *pstApp, dm_in int bEnable)
{
  int bNorm = (0 != bEnable) ? 1 : 0;

  if (0 == yw_win_autostart_set(bNorm, NULL))
  {
    pstApp->bAutostart = bNorm;
    yw_tray_p2_on_autostart_changed(&pstApp->stP2, bNorm);
    yw__tray_refresh_ui(pstApp);
  }
}

static void yw__act_toggle_autostart(dm_io void *pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  yw__tray_set_autostart(pstApp, (0 != pstApp->bAutostart) ? 0 : 1);
  return;
}

static void yw__act_p2_set_autostart(dm_io void *pvUser, dm_in int bEnabled)
{
  yw__tray_set_autostart((yw_tray_app_st *)pvUser, bEnabled);
  return;
}

static void yw__tray_show_tab(dm_io yw_tray_app_st *pstApp, dm_in int iTab, dm_in POINT ptAnchor)
{
  if (NULL == pstApp) return;
  pstApp->iActiveTab = (0 != iTab) ? 1 : 0;
  pstApp->ptLastAnchor = ptAnchor;
  if (0 == pstApp->iActiveTab)
  {
    yw_tray_p2_hide(&pstApp->stP2);
    yw_tray_panel_show(pstApp->pstPanel, ptAnchor);
  }
  else
  {
    yw_tray_panel_hide(pstApp->pstPanel);
    yw_tray_p2_show_at(&pstApp->stP2, ptAnchor);
  }
}

static void yw__act_switch_tab(dm_io void *pvUser, dm_in int iTab)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  POINT pt = pstApp->ptLastAnchor;
  if ((0 == pt.x) && (0 == pt.y)) (void)GetCursorPos(&pt);
  yw__tray_show_tab(pstApp, iTab, pt);
}

static void yw__act_check_update(dm_io void *pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  uint8 au8Resp[64];

  (void)lstrcpynW(pstApp->awNotice, L"\x6B63\x5728\x68C0\x67E5\x66F4\x65B0\x2026", 128);
  yw__tray_refresh_ui(pstApp);
  (void)yw__tray_rpc(pstApp, (uint16)YW_OP_UPDATER_CHECK, 0u, NULL, 0u, au8Resp, sizeof(au8Resp),
                     NULL, NULL);
  yw__tray_sync_all(pstApp);
  pstApp->awNotice[0] = L'\0';
  yw__tray_refresh_ui(pstApp);
}

static void yw__act_download_update(dm_io void *pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  uint8 au8Resp[64];
  (void)yw__tray_rpc(pstApp, (uint16)YW_OP_UPDATER_DOWNLOAD, 0u, NULL, 0u, au8Resp, sizeof(au8Resp),
                     NULL, NULL);
  yw__tray_sync_all(pstApp);
}

static void yw__act_apply_update(dm_io void *pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  yw_tray_upg_res_et eRes = YW_UPG_RES_FAILED;
  const wchar_t *pwMsg =
      L"\x5B89\x88C5\x672A\x5B8C\x6210\xFF0C\x5DF2\x91CD\x65B0\x62C9\x8D77\x670D\x52A1";

  yw_win_pipe_disarm_wait(&pstApp->stPipe);
  eRes = yw_tray_apply_offline_update(pstApp->pstIpc, pstApp->stSnap.acUpdVer, pstApp->hwndHost);
  if (YW_UPG_RES_OK == eRes)
  {
    PostQuitMessage(0);
    return;
  }
  if (YW_UPG_RES_CANCELLED == eRes)
    pwMsg = L"\x5DF2\x53D6\x6D88 UAC \x5B89\x88C5\xFF0C\x5DF2\x6062\x590D\x670D\x52A1";
  else if (YW_UPG_RES_VERIFY_ERR == eRes)
  {
    pstApp->stSnap.i32UpdErrCode = YW_ERR_UPD_SIGNATURE;
    pwMsg = L"\x5B89\x88C5\x5305\x7B7E\x540D\x6821\x9A8C\x5931\x8D25\xFF0C\x5DF2\x62D2\x7EDD\x5B89"
            L"\x88C5";
  }
  (void)lstrcpynW(pstApp->awNotice, pwMsg, 128);
  Sleep(300u);
  yw__tray_sync_all(pstApp);
}

static void yw__act_show_about(dm_io void *pvUser)
{
  if (NULL != pvUser) yw_tray_about_show(((yw_tray_app_st *)pvUser)->pstAbout);
}

static void yw__act_quit(dm_io void *pvUser)
{
  (void)pvUser;
  PostQuitMessage(0);
}

static void yw__tray_send_mod_ev(dm_io yw_tray_app_st *pstApp, dm_in uint8 u8Key, dm_in uint8 u8Act,
                                 dm_in uint64 u64TsMs)
{
  uint8 au8Req[64];
  uint8 au8Resp[512];
  size_t uReqLen = yw_shell_p1_enc_mod_event(au8Req, sizeof(au8Req), 0u, u8Key, u8Act, u64TsMs);
  (void)yw__tray_rpc(pstApp, (uint16)YW_OP_IME_MOD_EVENT, 0u, au8Req, uReqLen, au8Resp,
                     sizeof(au8Resp), NULL, NULL);
}

static LRESULT CALLBACK yw__tray_host_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

  if ((NULL != pstApp) && (0u != pstApp->uMsgTaskbarCreated) &&
      (uMsg == pstApp->uMsgTaskbarCreated))
  {
    if (NULL != pstApp->hCurIcon)
    {
      (void)DestroyIcon(pstApp->hCurIcon);
      pstApp->hCurIcon = NULL;
    }
    yw__tray_update_icon(pstApp, 1);
    if (NULL != pstApp->pstVoiceCoord) yw_win_voice_coord_rehook(pstApp->pstVoiceCoord);
    return 0;
  }

  switch (uMsg)
  {
  case WM_CREATE:
  {
    CREATESTRUCTW *pstCs = (CREATESTRUCTW *)lParam;
    if (NULL != pstCs)
      (void)SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)pstCs->lpCreateParams);
    return 0;
  }
  case WM_SETTINGCHANGE:
    if ((NULL != pstApp) && ((0 == lParam) || (0 == lstrcmpiW((LPCWSTR)lParam, L"ImmersiveColorSet"))))
    {
      yw__tray_update_icon(pstApp, 1);
      yw_tray_panel_on_theme_change(pstApp->pstPanel);
      yw_tray_about_on_theme_change(pstApp->pstAbout);
      yw_tray_p2_refresh_theme(&pstApp->stP2);
      yw_win_voice_bar_on_theme_change(pstApp->pstVoiceBar);
    }
    return 0;
  case WM_HOTKEY:
    if ((NULL != pstApp) && (YW__TRAY_CAP_HK_ID == (int)wParam))
      yw_tray_p2_trigger_cap(&pstApp->stP2, (uint8)YW_CAP_MODE_SHOT);
    return 0;
  case WM_CLIPBOARDUPDATE:
    if (NULL != pstApp) yw_tray_p2_on_clipboard_update(&pstApp->stP2, hwnd);
    return 0;
  case WM_YW_TRAY_ICON:
    if (NULL != pstApp)
    {
      if ((WM_LBUTTONUP == lParam) || (WM_LBUTTONDBLCLK == lParam))
      {
        if ((0 != yw_tray_panel_is_visible(pstApp->pstPanel)) ||
            (0 != yw_tray_p2_is_visible(&pstApp->stP2)))
        {
          yw_tray_panel_hide(pstApp->pstPanel);
          yw_tray_p2_hide(&pstApp->stP2);
        }
        else
        {
          POINT pt;
          (void)GetCursorPos(&pt);
          yw__tray_sync_all(pstApp);
          yw__tray_show_tab(pstApp, pstApp->iActiveTab, pt);
        }
      }
      else if (WM_RBUTTONUP == lParam)
      {
        yw_tray_show_context_menu(pstApp->hwndHost, &pstApp->stSnap, &pstApp->stDrafts,
                                  yw_tray_aux_has_tamper(&pstApp->stSnap));
      }
      else if (NIN_BALLOONUSERCLICK == lParam)
      {
        yw_tray_p2_open_recv_dir(&pstApp->stP2);
      }
    }
    return 0;
  case WM_YW_TRAY_IPC_WAKE:
    if ((NULL != pstApp) && (NULL != pstApp->pstIpc))
    {
      yw_win_pipe_disarm_wait(&pstApp->stPipe);
      yw__tray_rearm_pipe(pstApp);
    }
    return 0;
  case WM_YW_TRAY_RESYNC:
    if (NULL != pstApp)
    {
      pstApp->bResyncPending = 0;
      yw__tray_sync_all(pstApp);
    }
    return 0;
  case WM_YW_VOICE_HK:
    if ((NULL != pstApp) && (NULL != pstApp->pstVoiceCoord))
      yw__tray_dispatch_hk_act(pstApp, yw_win_voice_coord_on_msg(pstApp->pstVoiceCoord, wParam, lParam));
    return 0;
  case WM_YW_VC_SHIFT_TAP:
    if (NULL != pstApp)
    {
      uint8 u8Side = (YW_WIN_MODK_RSHIFT == (uint8)wParam) ? YW_WIN_MODK_RSHIFT : YW_WIN_MODK_LSHIFT;
      yw__tray_send_mod_ev(pstApp, u8Side, YW_WIN_MODA_TAP, GetTickCount64());
    }
    return 0;
  case WM_YW_VC_CAPS_DOWN:
    if (NULL != pstApp)
      yw__tray_send_mod_ev(pstApp, YW_WIN_MODK_CAPSLOCK, YW_WIN_MODA_DOWN, GetTickCount64());
    return 0;
  case WM_YW_VC_REHOOK_RES:
    if ((NULL != pstApp) && (NULL != pstApp->pstVoiceCoord))
      yw_win_voice_coord_on_rehook_result(pstApp->pstVoiceCoord, (0u != wParam) ? 1 : 0);
    return 0;
  case WM_WTSSESSION_CHANGE:
    if (NULL != pstApp)
    {
      if (WTS_SESSION_LOCK == wParam)
      {
        if (0 != yw__tray_is_voice_active(pstApp->stSnap.u8VoiceState))
          yw__tray_voice_stop(pstApp, (uint16)YW_OP_VOICE_CANCEL);
        if (NULL != pstApp->pstVoiceCoord) yw_win_voice_coord_reset_input_state(pstApp->pstVoiceCoord);
      }
      else if ((WTS_SESSION_UNLOCK == wParam) || (WTS_CONSOLE_CONNECT == wParam) ||
               (WTS_REMOTE_CONNECT == wParam))
      {
        if (NULL != pstApp->pstVoiceCoord) yw_win_voice_coord_rehook(pstApp->pstVoiceCoord);
      }
    }
    return 0;
  case WM_POWERBROADCAST:
    if (NULL != pstApp)
    {
      if (PBT_APMSUSPEND == wParam)
      {
        if (0 != yw__tray_is_voice_active(pstApp->stSnap.u8VoiceState))
          yw__tray_voice_stop(pstApp, (uint16)YW_OP_VOICE_CANCEL);
        if (NULL != pstApp->pstVoiceCoord) yw_win_voice_coord_reset_input_state(pstApp->pstVoiceCoord);
      }
      else if ((PBT_APMRESUMEAUTOMATIC == wParam) || (PBT_APMRESUMESUSPEND == wParam))
      {
        if (NULL != pstApp->pstVoiceCoord) yw_win_voice_coord_rehook(pstApp->pstVoiceCoord);
      }
    }
    return TRUE;
  case WM_TIMER:
    if (NULL != pstApp)
    {
      if (YW__TIMER_RECONNECT_ID == wParam)
      {
        if (0 == yw_win_pipe_is_open(&pstApp->stPipe))
        {
          yw__tray_sync_all(pstApp);
          if ((0 == yw_win_pipe_is_open(&pstApp->stPipe)) &&
              (0 != yw_tray_relaunch_fsm_on_fail_tick(&pstApp->stDaemonRelaunch)))
          {
            (void)yw_tray_launch_daemon();
          }
        }
        yw__tray_sync_reconnect_timer(pstApp);
      }
      else if ((YW_VOICE_HOLD_TIMER_ID == wParam) && (NULL != pstApp->pstVoiceCoord))
      {
        yw__tray_dispatch_hk_act(pstApp, yw_win_voice_coord_on_hold_timer(pstApp->pstVoiceCoord));
      }
      else if ((YW_VOICE_REHOOK_TIMER_ID == wParam) && (NULL != pstApp->pstVoiceCoord))
      {
        yw_win_voice_coord_on_rehook_timer(pstApp->pstVoiceCoord);
      }
    }
    return 0;
  case WM_COMMAND:
    if (NULL != pstApp)
    {
      UINT uCmd = LOWORD(wParam);
      switch (uCmd)
      {
      case YW_TRAY_IDM_OPEN_PANEL:
      case YW_TRAY_IDM_OPEN_TOOLS:
      {
        POINT pt;
        (void)GetCursorPos(&pt);
        yw__tray_sync_all(pstApp);
        yw__tray_show_tab(pstApp, (YW_TRAY_IDM_OPEN_TOOLS == uCmd) ? 1 : 0, pt);
        break;
      }
      case YW_TRAY_IDM_CAP_SHOT: yw_tray_p2_trigger_cap(&pstApp->stP2, (uint8)YW_CAP_MODE_SHOT); break;
      case YW_TRAY_IDM_TOGGLE_LANG: yw__act_toggle_lang(pstApp); break;
      case YW_TRAY_IDM_TOGGLE_VOICE: yw__act_toggle_voice(pstApp); break;
      case YW_TRAY_IDM_TOGGLE_FLOAT: yw__act_toggle_float_btn(pstApp); break;
      case YW_TRAY_IDM_OPEN_HOTWORDS:
      {
        POINT pt;
        (void)GetCursorPos(&pt);
        yw__tray_sync_all(pstApp);
        pstApp->iActiveTab = 0;
        pstApp->ptLastAnchor = pt;
        yw_tray_p2_hide(&pstApp->stP2);
        yw_tray_panel_open_hotwords(pstApp->pstPanel, pt);
        break;
      }
      case YW_TRAY_IDM_ABOUT: yw_tray_about_show(pstApp->pstAbout); break;
      case YW_TRAY_IDM_CHECK_UPD: yw__act_check_update(pstApp); break;
      case YW_TRAY_IDM_CLEAR_DRAFTS: yw_shell_voice_draft_clear(&pstApp->stDrafts); break;
      case YW_TRAY_IDM_QUIT: PostQuitMessage(0); break;
      default:
      {
        uint32 u32Idx = (YW_TRAY_IDM_COPY_LAST_DRAFT == uCmd) ? 0u : (uCmd - YW_TRAY_IDM_DRAFT_BASE);
        if ((YW_TRAY_IDM_COPY_LAST_DRAFT == uCmd) ||
            ((uCmd >= YW_TRAY_IDM_DRAFT_BASE) &&
             (uCmd < (YW_TRAY_IDM_DRAFT_BASE + YW_SHELL_VOICE_DRAFT_MAX_ITEMS))))
        {
          const yw_shell_voice_draft_entry_st *pstE =
              yw_shell_voice_draft_get(&pstApp->stDrafts, u32Idx);
          if ((NULL != pstE) && (NULL != pstE->pcText) &&
              (0 != yw_win_clipboard_set_utf8(hwnd, pstE->pcText)))
            yw_win_voice_bar_show_copied(pstApp->pstVoiceBar, pstE->pcText);
        }
        break;
      }
      }
    }
    return 0;
  case WM_DESTROY:
    PostQuitMessage(0);
    return 0;
  default:
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
  }
}

static void yw__tray_init_subsystems(dm_io yw_tray_app_st *pstApp)
{
  yw_tray_panel_ops_st stPanelOps = {
      .pfToggleLang = yw__act_toggle_lang,         .pfToggleVoice = yw__act_toggle_voice,
      .pfSetHotkey = yw__act_set_hotkey,           .pfOnRecordHkChanged = yw__act_record_hk_changed,
      .pfSetVoiceLang = yw__act_set_voice_lang,    .pfQueryMics = yw__act_query_mics,
      .pfSelectMic = yw__act_select_mic,           .pfToggleFloatBtn = yw__act_toggle_float_btn,
      .pfAddHotword = yw__act_add_hotword,         .pfDelHotword = yw__act_del_hotword,
      .pfModelDownload = yw__act_model_download,   .pfModelCancel = yw__act_model_cancel,
      .pfModelDelete = yw__act_model_delete,       .pfCycleIdleMin = yw__act_cycle_idle,
      .pfToggleDict = yw__act_toggle_dict,         .pfToggleAutostart = yw__act_toggle_autostart,
      .pfCheckUpdate = yw__act_check_update,       .pfDownloadUpdate = yw__act_download_update,
      .pfApplyUpdate = yw__act_apply_update,       .pfSwitchTab = yw__act_switch_tab,
      .pfQuit = yw__act_quit,                      .pfShowAbout = yw__act_show_about,
      .pfToggleVoiceKeyInterrupt = yw__act_toggle_voice_key_interrupt,
      .pvUser = pstApp};
  yw_tray_p2_host_ops_st stP2Ops = {.pfRearmPipe = yw__tray_rearm_pipe_cb,
                                    .pfSetAutostart = yw__act_p2_set_autostart,
                                    .pfSwitchTab = yw__act_switch_tab,
                                    .pfQuit = yw__act_quit,
                                    .pvUser = pstApp};
  yw_win_voice_bar_ops_st stVbarOps = {
      .pfSelectVoiceLang = yw__act_set_voice_lang, .pfQueryMics = yw__act_query_mics,
      .pfSelectMic = yw__act_select_mic,           .pfCancelVoice = yw__act_vbar_cancel,
      .pfCopyText = yw__act_vbar_copy,             .pfOnStopVoice = yw__act_vbar_stop,
      .pvUser = pstApp};
  yw_win_float_orb_ops_st stOrbOps = {
      .pfToggleVoice = yw__act_orb_toggle_voice,
      .pfQueryMics = yw__act_query_mics,
      .pfSelectMic = yw__act_select_mic,
      .pfSelectVoiceLang = yw__act_set_voice_lang,
      .pfDisableOrb = yw__act_disable_float_btn,
      .pfKeepPartial = yw__act_orb_keep_partial,
      .pfSendReturn = yw__act_orb_send_return,
      .pfQueryToolbox = yw__act_orb_query_toolbox,
      .pfTriggerCapture = yw__act_orb_trigger_capture,
      .pfSelectLocalAsrModel = yw__act_orb_select_local_asr_model,
      .pfSelectRemoteAsr = yw__act_orb_select_remote_asr,
      .pfOpenRemoteAsrConfig = yw__act_orb_open_remote_asr_config,
      .pfOpenSettings = yw__act_orb_open_settings,
      .pvUser = pstApp};
  char acEndpoint[256];

  pstApp->pstPanel = yw_tray_panel_create(pstApp->hInst, &stPanelOps);
  pstApp->pstAbout = yw_tray_about_create(pstApp->hInst);
  yw_tray_p2_create_panel(&pstApp->stP2, pstApp->hInst, pstApp->hwndHost, &pstApp->stPipe,
                          &stP2Ops);
  pstApp->pstVoiceBar = yw_win_voice_bar_create(pstApp->hInst, &stVbarOps);
  pstApp->pstFloatOrb = yw_win_float_orb_create(pstApp->hInst, &stOrbOps);
  pstApp->pstVoiceCoord = yw_win_voice_coord_create(pstApp->hwndHost);
  yw__tray_update_icon(pstApp, 1);

  if ((0 == yw_win_pipe_default_endpoint(acEndpoint, sizeof(acEndpoint))) &&
      (0 == yw_win_pipe_init(&pstApp->stPipe, &pstApp->stIoOps)))
  {
    yw_shell_ipc_opt_st stIpcOpt = {.pcEndpoint = acEndpoint,
                                    .u8ClientOs = (uint8)YW_CLIENT_OS_WINDOWS,
                                    .u8ClientRole = (uint8)YW_CLIENT_ROLE_TRAY_PANEL,
                                    .pstIo = &pstApp->stIoOps,
                                    .pfOnNotify = yw__tray_on_notify,
                                    .pvNotifyUser = pstApp};
    yw_win_pipe_set_wake_target(&pstApp->stPipe, pstApp->hwndHost, WM_YW_TRAY_IPC_WAKE);
    pstApp->pstIpc = yw_shell_ipc_create(&stIpcOpt);
    yw_tray_p2_bind_ipc(&pstApp->stP2, pstApp->pstIpc);
  }
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrev, LPWSTR lpCmdLine, int nShowCmd)
{
  HANDLE hMutex = NULL;
  yw_tray_app_st *pstApp = NULL;
  WNDCLASSEXW stWc;
  NOTIFYICONDATAW stNid;
  MSG stMsg;

  (void)hPrev;
  (void)lpCmdLine;
  (void)nShowCmd;

  yw_tray_aux_enable_dpi_aware();
  {
    INITCOMMONCONTROLSEX stIcc = {(DWORD)sizeof(stIcc), ICC_STANDARD_CLASSES};
    (void)InitCommonControlsEx(&stIcc);
  }
  (void)OleInitialize(NULL);

  hMutex = CreateMutexW(NULL, TRUE, YW__TRAY_MUTEX_NAME);
  if ((NULL == hMutex) || (ERROR_ALREADY_EXISTS == GetLastError()))
  {
    if (NULL != hMutex) (void)CloseHandle(hMutex);
    OleUninitialize();
    return 0;
  }

  pstApp = (yw_tray_app_st *)calloc(1u, sizeof(*pstApp));
  if (NULL == pstApp)
  {
    (void)CloseHandle(hMutex);
    OleUninitialize();
    return 1;
  }
  pstApp->hInst = hInstance;
  pstApp->stSnap.u8Lang = YW_WIN_LANG_ZH;
  pstApp->stSnap.u8VoiceEnabled = 1u;
  pstApp->stSnap.u16IdleMin = 5u;
  pstApp->stSnap.u8DictKind = (uint8)YW_WIN_DICT_COMPACT;
  yw_shell_hotkey_init_default(&pstApp->stSnap.stHotkey);
  yw_shell_voice_draft_init(&pstApp->stDrafts);
  pstApp->bAutostart = yw_win_autostart_get();
  yw_tray_p2_init(&pstApp->stP2, YW__TRAY_UID, YW__TRAY_CAP_HK_ID, pstApp->bAutostart);
  pstApp->uLastPartialCap = YW_SHELL_P1_VOICE_TEXT_CAP;
  pstApp->pcLastPartial = (char *)calloc(1u, pstApp->uLastPartialCap);
  pstApp->uCopyAccumCap = 32768u;
  pstApp->pcCopyAccum = (char *)calloc(1u, pstApp->uCopyAccumCap);
  pstApp->bVoiceKeyInterrupt = yw_win_voice_key_interrupt_get();
  pstApp->uMsgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

  memset(&stWc, 0, sizeof(stWc));
  stWc.cbSize = (UINT)sizeof(stWc);
  stWc.lpfnWndProc = yw__tray_host_proc;
  stWc.hInstance = hInstance;
  stWc.hIcon = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_YW_APP_COLOR), IMAGE_ICON, 48, 48,
                                 LR_DEFAULTCOLOR | LR_SHARED);
  stWc.hIconSm = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_YW_APP_COLOR), IMAGE_ICON, 32,
                                   32, LR_DEFAULTCOLOR | LR_SHARED);
  stWc.lpszClassName = YW__TRAY_HOST_CLASS;
  (void)RegisterClassExW(&stWc);

  pstApp->hwndHost = CreateWindowExW(0u, YW__TRAY_HOST_CLASS, L"YiweiTray", WS_OVERLAPPED, 0, 0, 0,
                                     0, NULL, NULL, hInstance, pstApp);
  if (NULL == pstApp->hwndHost)
  {
    if (NULL != pstApp->pcCopyAccum)
    {
      SecureZeroMemory(pstApp->pcCopyAccum, pstApp->uCopyAccumCap);
      free(pstApp->pcCopyAccum);
    }
    free(pstApp->pcLastPartial);
    yw_tray_p2_fini(&pstApp->stP2);
    free(pstApp);
    (void)CloseHandle(hMutex);
    OleUninitialize();
    return 1;
  }

  yw_tray_aux_wts_notify(pstApp->hwndHost, 1);
  yw__tray_init_subsystems(pstApp);
  yw__tray_sync_all(pstApp);
  if ((0 == yw_win_pipe_is_open(&pstApp->stPipe)) &&
      (0 != yw_tray_relaunch_fsm_on_fail_tick(&pstApp->stDaemonRelaunch)))
  {
    (void)yw_tray_launch_daemon();
  }
  yw__tray_sync_reconnect_timer(pstApp);

  while (GetMessageW(&stMsg, NULL, 0u, 0u) > 0)
  {
    (void)TranslateMessage(&stMsg);
    (void)DispatchMessageW(&stMsg);
  }

  yw_tray_aux_wts_notify(pstApp->hwndHost, 0);
  (void)KillTimer(pstApp->hwndHost, YW__TIMER_RECONNECT_ID);
  yw_win_pipe_disarm_wait(&pstApp->stPipe);
  yw_win_voice_coord_destroy(pstApp->pstVoiceCoord);
  yw_win_float_orb_destroy(pstApp->pstFloatOrb);
  yw_win_voice_bar_destroy(pstApp->pstVoiceBar);
  yw_shell_voice_draft_fini(&pstApp->stDrafts);
  yw_tray_p2_fini(&pstApp->stP2);
  yw_shell_ipc_destroy(pstApp->pstIpc);
  yw_win_pipe_fini(&pstApp->stPipe);
  yw_tray_about_destroy(pstApp->pstAbout);
  yw_tray_panel_destroy(pstApp->pstPanel);
  if (NULL != pstApp->pcCopyAccum)
  {
    SecureZeroMemory(pstApp->pcCopyAccum, pstApp->uCopyAccumCap);
    free(pstApp->pcCopyAccum);
    pstApp->pcCopyAccum = NULL;
  }
  free(pstApp->pcLastPartial);

  memset(&stNid, 0, sizeof(stNid));
  stNid.cbSize = (DWORD)sizeof(stNid);
  stNid.hWnd = pstApp->hwndHost;
  stNid.uID = YW__TRAY_UID;
  (void)Shell_NotifyIconW(NIM_DELETE, &stNid);
  if (NULL != pstApp->hCurIcon) (void)DestroyIcon(pstApp->hCurIcon);
  (void)DestroyWindow(pstApp->hwndHost);
  free(pstApp);
  (void)CloseHandle(hMutex);
  OleUninitialize();
  return 0;
}
