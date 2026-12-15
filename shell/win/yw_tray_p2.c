/**
 ******************************************************************************
 * @file    yw_tray_p2.c
 * @brief   Windows 托盘 P2 截图与键鼠互联子系统桥接实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_tray_p2.h"
#include "yw_ipc_proto.h"
#include "yw_tray_aux.h"
#include "yw_win_common.h"

#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void yw__p2_rearm_pipe(dm_io yw_tray_p2_st *pstP2)
{
  if ((NULL != pstP2) && (NULL != pstP2->stHostOps.pfRearmPipe))
  {
    pstP2->stHostOps.pfRearmPipe(pstP2->stHostOps.pvUser);
  }
  return;
}

static void yw__p2_sync_autostart_flag(dm_io yw_tray_p2_st *pstP2)
{
  if (0 != pstP2->bAutostart)
  {
    pstP2->stState.u8Flags |= (uint8)YW_P2_CFG_FLAG_SYS_AUTOSTART;
  }
  else
  {
    pstP2->stState.u8Flags =
        (uint8)((uint32)pstP2->stState.u8Flags & (~(uint32)YW_P2_CFG_FLAG_SYS_AUTOSTART));
  }
  return;
}

static int yw__p2_apply_cap_hotkey(dm_io yw_tray_p2_st *pstP2, dm_in const char *pcHk,
                                   dm_in int bEnabled)
{
  UINT uM = 0u;
  UINT uV = 0u;

  if ((NULL == pstP2) || (NULL == pstP2->hwndHost))
  {
    return 0;
  }
  if (0 == bEnabled)
  {
    if (0 != pstP2->bCapHotkeyReg)
    {
      (void)UnregisterHotKey(pstP2->hwndHost, pstP2->iCapHotkeyId);
      pstP2->bCapHotkeyReg = 0;
    }
    return 1;
  }
  if (0 == yw_tray_aux_parse_cap_hotkey(pcHk, &uM, &uV))
  {
    return 0;
  }
  if ((0 != pstP2->bCapHotkeyReg) && (uM == pstP2->uCapHkMods) && (uV == pstP2->uCapHkVk))
  {
    return 1;
  }
  if (0 != pstP2->bCapHotkeyReg)
  {
    (void)UnregisterHotKey(pstP2->hwndHost, pstP2->iCapHotkeyId);
    pstP2->bCapHotkeyReg = 0;
  }
  if (0 != RegisterHotKey(pstP2->hwndHost, pstP2->iCapHotkeyId, uM | MOD_NOREPEAT, uV))
  {
    pstP2->bCapHotkeyReg = 1;
    pstP2->uCapHkMods = uM;
    pstP2->uCapHkVk = uV;
    (void)snprintf(pstP2->acLastCapHotkey, sizeof(pstP2->acLastCapHotkey), "%s",
                   (NULL != pcHk) ? pcHk : "shift+ctrl+a");
    return 1;
  }
  if (('\0' != pstP2->acLastCapHotkey[0]) &&
      (0 != yw_tray_aux_parse_cap_hotkey(pstP2->acLastCapHotkey, &uM, &uV)) &&
      (0 != RegisterHotKey(pstP2->hwndHost, pstP2->iCapHotkeyId, uM | MOD_NOREPEAT, uV)))
  {
    pstP2->bCapHotkeyReg = 1;
    pstP2->uCapHkMods = uM;
    pstP2->uCapHkVk = uV;
  }
  return 0;
}

static void yw__p2_show_recv_balloon(dm_io yw_tray_p2_st *pstP2, dm_in const char *pcTitle)
{
  NOTIFYICONDATAW stNid;
  wchar_t awFile[128] = {0};

  memset(&stNid, 0, sizeof(stNid));
  stNid.cbSize = (DWORD)sizeof(stNid);
  stNid.hWnd = pstP2->hwndHost;
  stNid.uID = pstP2->uTrayUid;
  stNid.uFlags = NIF_INFO;
  stNid.dwInfoFlags = NIIF_INFO;
  (void)lstrcpynW(stNid.szInfoTitle, L"\x4E00\x82C7 \x00B7 \x6536\x5230\x6587\x4EF6", 64);
  if ((NULL != pcTitle) && ('\0' != pcTitle[0]))
  {
    (void)yw_win_utf8_to_wide(pcTitle, awFile, 128u);
  }
  (void)_snwprintf(
      stNid.szInfo, 256,
      L"\x5DF2\x6536\x5230\x6587\x4EF6 %ls\xFF08\x70B9\x51FB\x6253\x5F00\x4FDD\x5B58\x76EE\x5F55\xFF09",
      awFile);
  stNid.szInfo[255] = L'\0';
  (void)Shell_NotifyIconW(NIM_MODIFY, &stNid);
  return;
}

static void yw__p2_on_clip_push_ex(dm_io void *pvUser, dm_in uint8 u8Kind, dm_in uint8 u8Back,
                                   dm_in uint32 u32FileCnt, dm_in const uint8 *pu8Data,
                                   dm_in uint32 u32Len, dm_in uint64 u64TotalBytes)
{
  yw_tray_p2_st *pstP2 = (yw_tray_p2_st *)pvUser;
  int32 i32St = 0;

  if ((NULL == pstP2) || (NULL == pstP2->pstIpc) || (NULL == pstP2->pstPipe) ||
      (0 == yw_win_pipe_is_open(pstP2->pstPipe)))
  {
    return;
  }
  yw_win_pipe_disarm_wait(pstP2->pstPipe);
  (void)yw_shell_p2_share_clip_push(pstP2->pstIpc, u8Kind, u8Back, u32FileCnt, pu8Data, u32Len,
                                    u64TotalBytes, NULL, &i32St, 400u);
  yw__p2_rearm_pipe(pstP2);
  return;
}

/* ==================== P2 截图与互联面板回调桥接 ==================== */

static void yw__p2_call_and_sync(dm_io yw_tray_p2_st *pstP2, dm_in uint16 u16Op, dm_in uint8 u8Key,
                                 dm_in uint8 u8Val, dm_in const char *pcStr)
{
  int32 iSt = 0;

  if ((NULL == pstP2) || (NULL == pstP2->pstPipe))
  {
    return;
  }
  yw_win_pipe_disarm_wait(pstP2->pstPipe);
  (void)yw_shell_p2_set_opt(pstP2->pstIpc, u16Op, u8Key, u8Val, pcStr, NULL, &iSt, 1200u);
  yw_tray_p2_sync(pstP2, pstP2->bAutostart);
  return;
}

#define YW__P2_RUN(pvU_, bSync_, expr_)                      \
  do                                                         \
  {                                                          \
    yw_tray_p2_st *pP2 = (yw_tray_p2_st *)(pvU_);            \
    int32 iSt = 0;                                           \
    if ((NULL != pP2) && (NULL != pP2->pstPipe))             \
    {                                                        \
      yw_win_pipe_disarm_wait(pP2->pstPipe);                 \
      (void)(expr_);                                         \
      if (0 != (bSync_))                                     \
      {                                                      \
        yw_tray_p2_sync(pP2, pP2->bAutostart);               \
      }                                                      \
      else                                                   \
      {                                                      \
        yw__p2_rearm_pipe(pP2);                              \
      }                                                      \
    }                                                        \
  } while (0)

static void yw__p2_set_cap_enabled(dm_io void *pvU, dm_in int bOn)
{
  yw__p2_call_and_sync((yw_tray_p2_st *)pvU, (uint16)YW_OP_CAPTURE_SET_OPT,
                       (uint8)YW_P2_OPT_CAP_ENABLED, bOn ? 1u : 0u, NULL);
}

static int yw__p2_set_cap_hotkey(dm_io void *pvU, dm_in const char *pcHk, dm_out wchar_t *pwErr,
                                 dm_in size_t uCap)
{
  yw_tray_p2_st *pstP2 = (yw_tray_p2_st *)pvU;

  if (0 == yw__p2_apply_cap_hotkey(pstP2, pcHk, 1))
  {
    if ((NULL != pwErr) && (uCap > 0u))
    {
      (void)lstrcpynW(pwErr, L"\x5FEB\x6377\x952E\x5DF2\x88AB\x5360\x7528\xFF0C\x5DF2\x56DE\x6EDA",
                      (int)uCap);
    }
    return 0;
  }
  yw__p2_call_and_sync(pstP2, (uint16)YW_OP_CAPTURE_SET_OPT, (uint8)YW_P2_OPT_CAP_HOTKEY, 0u,
                       pcHk);
  return 1;
}

static void yw__p2_set_cap_dir(dm_io void *pvU, dm_in const char *pcDir)
{
  yw__p2_call_and_sync((yw_tray_p2_st *)pvU, (uint16)YW_OP_CAPTURE_SET_OPT,
                       (uint8)YW_P2_OPT_CAP_DIR, 0u, pcDir);
}

static void yw__p2_set_share_opt_bool(dm_io void *pvU, dm_in uint8 u8Key, dm_in int bVal)
{
  yw__p2_call_and_sync((yw_tray_p2_st *)pvU, (uint16)YW_OP_SHARE_SET_OPT, u8Key, bVal ? 1u : 0u,
                       NULL);
}

static void yw__p2_set_share_recv_dir(dm_io void *pvU, dm_in const char *pcDir)
{
  yw__p2_call_and_sync((yw_tray_p2_st *)pvU, (uint16)YW_OP_SHARE_SET_OPT,
                       (uint8)YW_P2_OPT_SHARE_RECV_DIR, 0u, pcDir);
}

static void yw__p2_cb_trigger_cap(dm_io void *pvU, dm_in uint8 u8Mode)
{
  YW__P2_RUN(pvU, 0, yw_shell_p2_cap_trigger(pP2->pstIpc, u8Mode, &iSt, 4000u));
}

static void yw__p2_set_share_enabled(dm_io void *pvU, dm_in int bOn)
{
  YW__P2_RUN(pvU, 1,
             yw_shell_p2_set_bool_op(pP2->pstIpc, (uint16)YW_OP_SHARE_SET_ENABLED, bOn ? 1u : 0u,
                                     NULL, NULL, &iSt, 2500u));
}

static void yw__p2_renew_code(dm_io void *pvU)
{
  char acNew[24];
  YW__P2_RUN(pvU, 1, yw_shell_p2_share_renew_code(pP2->pstIpc, acNew, sizeof(acNew), &iSt, 1200u));
}

static void yw__p2_join_peer(dm_io void *pvU, dm_in const char *pcIp, dm_in uint16 u16Port,
                             dm_in const char *pcCode)
{
  YW__P2_RUN(pvU, 1, yw_shell_p2_share_join(pP2->pstIpc, pcIp, u16Port, pcCode, &iSt, 1500u));
}

static void yw__p2_confirm_ask(dm_io void *pvU, dm_in const char *pcId, dm_in int bAllow)
{
  YW__P2_RUN(pvU, 1,
             yw_shell_p2_share_confirm(pP2->pstIpc, pcId, bAllow ? 1u : 0u, &iSt, 1200u));
}

static void yw__p2_forget_peer(dm_io void *pvU, dm_in const char *pcId)
{
  YW__P2_RUN(pvU, 1, yw_shell_p2_share_forget(pP2->pstIpc, pcId, &iSt, 1200u));
}

static void yw__p2_move_peer(dm_io void *pvU, dm_in const char *pcId, dm_in int32 iGx,
                             dm_in int32 iGy)
{
  YW__P2_RUN(pvU, 1, yw_shell_p2_share_place(pP2->pstIpc, pcId, iGx, iGy, &iSt, 1200u));
}

static void yw__p2_send_files(dm_io void *pvU, dm_in const char *pcId,
                              dm_in const char *const *ppcPaths, dm_in uint32 uCnt)
{
  char acErr[YW_SHELL_P2_ERR_MAX];
  uint32 uXid = 0u;
  YW__P2_RUN(pvU, 0,
             yw_shell_p2_share_send_files(pP2->pstIpc, pcId, ppcPaths, uCnt, &uXid, acErr,
                                          sizeof(acErr), &iSt, 2500u));
}

static void yw__p2_cancel_xfer(dm_io void *pvU, dm_in uint32 uXid)
{
  YW__P2_RUN(pvU, 0, yw_shell_p2_share_cancel_xfer(pP2->pstIpc, uXid, &iSt, 1200u));
}

static void yw__p2_cb_set_autostart(dm_io void *pvU, dm_in int bEnabled)
{
  yw_tray_p2_st *pstP2 = (yw_tray_p2_st *)pvU;
  if ((NULL != pstP2) && (NULL != pstP2->stHostOps.pfSetAutostart))
  {
    pstP2->stHostOps.pfSetAutostart(pstP2->stHostOps.pvUser, bEnabled);
  }
}

static void yw__p2_cb_switch_tab(dm_io void *pvU, dm_in int iTab)
{
  yw_tray_p2_st *pstP2 = (yw_tray_p2_st *)pvU;
  if ((NULL != pstP2) && (NULL != pstP2->stHostOps.pfSwitchTab))
  {
    pstP2->stHostOps.pfSwitchTab(pstP2->stHostOps.pvUser, iTab);
  }
}

static void yw__p2_cb_quit(dm_io void *pvU)
{
  yw_tray_p2_st *pstP2 = (yw_tray_p2_st *)pvU;
  if ((NULL != pstP2) && (NULL != pstP2->stHostOps.pfQuit))
  {
    pstP2->stHostOps.pfQuit(pstP2->stHostOps.pvUser);
  }
}

/* ==================== 公共生命周期与事件接口 ==================== */

void yw_tray_p2_init(dm_out yw_tray_p2_st *pstP2, dm_in UINT uTrayUid, dm_in int iCapHotkeyId,
                     dm_in int bAutostart)
{
  if (NULL == pstP2)
  {
    return;
  }
  memset(pstP2, 0, sizeof(*pstP2));
  pstP2->uTrayUid = uTrayUid;
  pstP2->iCapHotkeyId = iCapHotkeyId;
  pstP2->bAutostart = (0 != bAutostart) ? 1 : 0;
  yw_tools_clip_init(&pstP2->stClip);
  pstP2->uSnapCap = 65536u;
  pstP2->pcSnapJson = (char *)calloc(1u, pstP2->uSnapCap);
  return;
}

void yw_tray_p2_create_panel(dm_io yw_tray_p2_st *pstP2, dm_in HINSTANCE hInst, dm_in HWND hwndHost,
                             dm_io yw_win_pipe_st *pstPipe,
                             dm_in const yw_tray_p2_host_ops_st *pstHostOps)
{
  yw_tools_panel_ops_st stToolsOps = {
      .pfOnSetCapEnabled = yw__p2_set_cap_enabled,
      .pfOnSetCapHotkey = yw__p2_set_cap_hotkey,
      .pfOnSetCapDir = yw__p2_set_cap_dir,
      .pfOnTriggerCapture = yw__p2_cb_trigger_cap,
      .pfOnSetShareEnabled = yw__p2_set_share_enabled,
      .pfOnSetShareOptBool = yw__p2_set_share_opt_bool,
      .pfOnSetShareRecvDir = yw__p2_set_share_recv_dir,
      .pfOnRenewCode = yw__p2_renew_code,
      .pfOnJoinPeer = yw__p2_join_peer,
      .pfOnConfirmAsk = yw__p2_confirm_ask,
      .pfOnForgetPeer = yw__p2_forget_peer,
      .pfOnMovePeer = yw__p2_move_peer,
      .pfOnSendFiles = yw__p2_send_files,
      .pfOnCancelXfer = yw__p2_cancel_xfer,
      .pfOnSetAutostart = yw__p2_cb_set_autostart,
      .pfSwitchTab = yw__p2_cb_switch_tab,
      .pfOnQuit = yw__p2_cb_quit,
      .pvUser = pstP2};

  if (NULL == pstP2)
  {
    return;
  }
  pstP2->hwndHost = hwndHost;
  pstP2->pstPipe = pstPipe;
  if (NULL != pstHostOps)
  {
    pstP2->stHostOps = *pstHostOps;
  }
  pstP2->pstToolsPanel = yw_tools_panel_create(hInst, hwndHost, &stToolsOps);
  yw_tools_clip_set_push_ex(&pstP2->stClip, yw__p2_on_clip_push_ex, pstP2);
  return;
}

void yw_tray_p2_bind_ipc(dm_io yw_tray_p2_st *pstP2, dm_io yw_shell_ipc_t *pstIpc)
{
  if (NULL != pstP2)
  {
    pstP2->pstIpc = pstIpc;
  }
  return;
}

void yw_tray_p2_fini(dm_io yw_tray_p2_st *pstP2)
{
  if (NULL == pstP2)
  {
    return;
  }
  if ((0 != pstP2->bCapHotkeyReg) && (NULL != pstP2->hwndHost))
  {
    (void)UnregisterHotKey(pstP2->hwndHost, pstP2->iCapHotkeyId);
    pstP2->bCapHotkeyReg = 0;
  }
  if (NULL != pstP2->hwndHost)
  {
    yw_tools_clip_fini(&pstP2->stClip, pstP2->hwndHost);
  }
  if (NULL != pstP2->pstToolsPanel)
  {
    yw_tools_panel_destroy(pstP2->pstToolsPanel);
    pstP2->pstToolsPanel = NULL;
  }
  free(pstP2->pcSnapJson);
  pstP2->pcSnapJson = NULL;
  pstP2->uSnapCap = 0u;
  pstP2->pstIpc = NULL;
  pstP2->pstPipe = NULL;
  return;
}

void yw_tray_p2_sync(dm_io yw_tray_p2_st *pstP2, dm_in int bAutostart)
{
  int32 i32St = 0;
  int iRc = DM_PLUG_ERR_NOT_CON;

  if (NULL == pstP2)
  {
    return;
  }
  pstP2->bAutostart = (0 != bAutostart) ? 1 : 0;
  if ((NULL == pstP2->pstIpc) || (NULL == pstP2->pstPipe) || (NULL == pstP2->pcSnapJson) ||
      (0 != pstP2->bSyncing))
  {
    return;
  }
  pstP2->bSyncing = 1;
  yw_win_pipe_disarm_wait(pstP2->pstPipe);
  iRc = yw_shell_p2_get_state(pstP2->pstIpc, (uint8)YW_CLIENT_ROLE_TRAY_PANEL, &pstP2->stState,
                              pstP2->pcSnapJson, pstP2->uSnapCap, &i32St, 1200u);
  if ((DM_PLUG_OK == iRc) && (0 == i32St))
  {
    int bShareOn = (0u != (pstP2->stState.u8Flags & YW_P2_CFG_FLAG_SHARE_ENABLED)) ? 1 : 0;
    int bKmOn = (0u != (pstP2->stState.u8Flags & YW_P2_CFG_FLAG_SHARE_KM)) ? 1 : 0;
    if (0 != bShareOn)
    {
      int32 i32SnapSt = 0;
      (void)yw_shell_p2_share_get_snapshot(
          pstP2->pstIpc, &pstP2->stState.u8ShareKmTrusted, pstP2->stState.acShareCode,
          sizeof(pstP2->stState.acShareCode), pstP2->pcSnapJson, pstP2->uSnapCap, &i32SnapSt,
          1200u);
    }
    yw__p2_sync_autostart_flag(pstP2);
    yw_tools_clip_set_enabled(&pstP2->stClip, pstP2->hwndHost,
                              ((0 != bShareOn) && (0 != bKmOn)) ? 1 : 0);
    (void)yw__p2_apply_cap_hotkey(pstP2, pstP2->stState.acCapHotkey,
                                  (0u != (pstP2->stState.u8Flags & YW_P2_CFG_FLAG_CAP_ENABLED)));
    if (NULL != pstP2->pstToolsPanel)
    {
      yw_tools_panel_update_state(pstP2->pstToolsPanel, &pstP2->stState, pstP2->pcSnapJson);
    }
  }
  pstP2->bSyncing = 0;
  yw__p2_rearm_pipe(pstP2);
  return;
}

int yw_tray_p2_on_notify(dm_io yw_tray_p2_st *pstP2, dm_in const dm_plug_notify_st *pstNote)
{
  if ((NULL == pstP2) || (NULL == pstNote))
  {
    return 0;
  }
  switch (pstNote->u16TopicID)
  {
  case YW_TOPIC_P2_STATE:
    yw_tray_p2_sync(pstP2, pstP2->bAutostart);
    return 1;
  case YW_TOPIC_SHARE_EVENT:
  {
    yw_shell_share_ev_st stEv;
    if (DM_PLUG_OK != yw_shell_p2_decode_share_ev(pstNote->pu8Data, pstNote->uLen, &stEv))
    {
      return 1;
    }
    switch (stEv.u8Kind)
    {
    case YW_SHARE_EV_CLIP_APPLY:
      yw_tools_clip_on_apply(&pstP2->stClip, pstP2->hwndHost, &stEv);
      break;
    case YW_SHARE_EV_CLIP_RESTORE:
      yw_tools_clip_on_restore_ex(&pstP2->stClip, pstP2->hwndHost, yw__p2_on_clip_push_ex, pstP2);
      break;
    case YW_SHARE_EV_ASK:
      yw_tools_panel_show_ask(pstP2->pstToolsPanel, stEv.acPeerId, stEv.acPeerName, stEv.acCode);
      break;
    case YW_SHARE_EV_ASK_CANCEL:
      yw_tools_panel_cancel_ask(pstP2->pstToolsPanel, stEv.acPeerId);
      break;
    case YW_SHARE_EV_FOUND:
      yw_tools_panel_add_found(pstP2->pstToolsPanel, &stEv);
      break;
    case YW_SHARE_EV_JOIN_FAIL:
    {
      const wchar_t *pwMsg = L"\x52A0\x5165\x5931\x8D25\xFF0C\x8BF7\x91CD\x8BD5";
      if ((uint8)YW_SHARE_JOIN_WHY_BAD_CODE == stEv.u8Why)
      {
        pwMsg = L"\x6821\x9A8C\x7801\x9519\x8BEF\xFF0C\x8BF7\x6838\x5BF9\x540E\x91CD\x8BD5";
      }
      else if ((uint8)YW_SHARE_JOIN_WHY_DENIED == stEv.u8Why)
      {
        pwMsg = L"\x5BF9\x65B9\x5DF2\x62D2\x7EDD\x5165\x7EC4\x8BF7\x6C42";
      }
      else if ((uint8)YW_SHARE_JOIN_WHY_LOCKED == stEv.u8Why)
      {
        pwMsg = L"\x5C1D\x8BD5\x6B21\x6570\x8FC7\x591A\xFF0C\x8BF7\x7A0D\x540E\x91CD\x8BD5";
      }
      else if ((uint8)YW_SHARE_JOIN_WHY_TIMEOUT == stEv.u8Why)
      {
        pwMsg = L"\x8FDE\x63A5\x8D85\x65F6\xFF0C\x8BF7\x68C0\x67E5\x5C40\x57DF\x7F51\x540E\x91CD\x8BD5";
      }
      yw_tools_panel_set_notice(pstP2->pstToolsPanel, pwMsg, 1);
      yw_tray_p2_sync(pstP2, pstP2->bAutostart);
      break;
    }
    case YW_SHARE_EV_VER_MISMATCH:
      yw_tools_panel_set_notice(pstP2->pstToolsPanel,
                                L"\x8BBE\x5907\x7248\x672C\x4E0D\x4E00\x81F4\xFF0C\x8BF7\x66F4\x65B0",
                                1);
      yw_tray_p2_sync(pstP2, pstP2->bAutostart);
      break;
    case YW_SHARE_EV_STALLED:
      yw_tools_panel_set_notice(
          pstP2->pstToolsPanel,
          L"\x5BF9\x7AEF\x957F\x65F6\x95F4\x65E0\x54CD\x5E94\xFF0C\x8FDE\x63A5\x5DF2\x4E2D\x65AD", 1);
      yw_tray_p2_sync(pstP2, pstP2->bAutostart);
      break;
    default:
      yw_tray_p2_sync(pstP2, pstP2->bAutostart);
      break;
    }
    return 1;
  }
  case YW_TOPIC_SHARE_XFER:
  {
    yw_shell_share_xfer_ev_st stX;
    if (DM_PLUG_OK == yw_shell_p2_decode_share_xfer(pstNote->pu8Data, pstNote->uLen, &stX))
    {
      yw_tools_panel_update_xfer(pstP2->pstToolsPanel, &stX);
      if ((0u == stX.u8IsSend) && ((uint8)YW_SHARE_XFER_DONE == stX.u8State))
      {
        yw__p2_show_recv_balloon(pstP2, stX.acTitle);
      }
    }
    return 1;
  }
  case YW_TOPIC_CAPTURE_EVENT:
  {
    yw_shell_cap_ev_st stCap;
    if (DM_PLUG_OK == yw_shell_p2_decode_cap_ev(pstNote->pu8Data, pstNote->uLen, &stCap))
    {
      pstP2->stState.u16CapPinCnt = stCap.u16PinCnt;
      pstP2->stState.u16CapWarmSec = stCap.u16WarmSec;
      if ((uint8)YW_CAP_EV_SAVED == stCap.u8Kind)
      {
        yw_tools_panel_set_notice(pstP2->pstToolsPanel, L"\x622A\x56FE\x5DF2\x4FDD\x5B58", 0);
      }
      else if ((uint8)YW_CAP_EV_COPIED == stCap.u8Kind)
      {
        yw_tools_panel_set_notice(pstP2->pstToolsPanel,
                                  L"\x622A\x56FE\x5DF2\x590D\x5236\x5230\x526A\x8D34\x677F", 0);
      }
      else if ((uint8)YW_CAP_EV_OCR_DONE == stCap.u8Kind)
      {
        yw_tools_panel_set_notice(pstP2->pstToolsPanel,
                                  L"\x6587\x5B57\x5DF2\x8BC6\x522B\x5E76\x590D\x5236", 0);
      }
    }
    return 1;
  }
  default:
    return 0;
  }
}

void yw_tray_p2_on_autostart_changed(dm_io yw_tray_p2_st *pstP2, dm_in int bEnabled)
{
  int bNorm = (0 != bEnabled) ? 1 : 0;
  int32 i32St = 0;

  if (NULL == pstP2)
  {
    return;
  }
  pstP2->bAutostart = bNorm;
  yw__p2_sync_autostart_flag(pstP2);
  if ((NULL != pstP2->pstIpc) && (NULL != pstP2->pstPipe))
  {
    yw_win_pipe_disarm_wait(pstP2->pstPipe);
    (void)yw_shell_p2_set_bool_op(pstP2->pstIpc, (uint16)YW_OP_SYS_SET_AUTOSTART, (uint8)bNorm,
                                  NULL, NULL, &i32St, 1200u);
    yw__p2_rearm_pipe(pstP2);
  }
  if (NULL != pstP2->pstToolsPanel)
  {
    yw_tools_panel_update_state(pstP2->pstToolsPanel, &pstP2->stState, NULL);
  }
  return;
}

void yw_tray_p2_trigger_cap(dm_io yw_tray_p2_st *pstP2, dm_in uint8 u8Mode)
{
  yw__p2_cb_trigger_cap(pstP2, u8Mode);
  return;
}

void yw_tray_p2_on_clipboard_update(dm_io yw_tray_p2_st *pstP2, dm_in HWND hwnd)
{
  if (NULL != pstP2)
  {
    yw_tools_clip_on_update_ex(&pstP2->stClip, hwnd, yw__p2_on_clip_push_ex, pstP2);
  }
  return;
}

void yw_tray_p2_open_recv_dir(dm_in const yw_tray_p2_st *pstP2)
{
  wchar_t awDir[MAX_PATH] = {0};
  const char *pcDir = (NULL != pstP2) ? pstP2->stState.acShareRecvDir : NULL;

  if ((NULL == pcDir) || ('\0' == pcDir[0]) || ('~' == pcDir[0]))
  {
    wchar_t awHome[MAX_PATH];
    DWORD dwN = GetEnvironmentVariableW(L"USERPROFILE", awHome, MAX_PATH);
    if ((dwN > 0u) && (dwN < MAX_PATH))
    {
      (void)_snwprintf(awDir, MAX_PATH, L"%ls\\Downloads\\\x4E00\x82C7", awHome);
      awDir[MAX_PATH - 1] = L'\0';
    }
  }
  else
  {
    (void)yw_win_utf8_to_wide(pcDir, awDir, MAX_PATH);
  }
  if (L'\0' != awDir[0])
  {
    (void)ShellExecuteW(NULL, L"open", awDir, NULL, NULL, SW_SHOWNORMAL);
  }
  return;
}

void yw_tray_p2_refresh_theme(dm_io yw_tray_p2_st *pstP2)
{
  if (NULL != pstP2)
  {
    yw_tools_panel_refresh_theme(pstP2->pstToolsPanel);
  }
  return;
}

int yw_tray_p2_is_visible(dm_in const yw_tray_p2_st *pstP2)
{
  return (NULL != pstP2) ? yw_tools_panel_is_visible(pstP2->pstToolsPanel) : 0;
}

void yw_tray_p2_show_at(dm_io yw_tray_p2_st *pstP2, dm_in POINT ptAnchor)
{
  if (NULL != pstP2)
  {
    yw_tools_panel_show_at(pstP2->pstToolsPanel, ptAnchor);
  }
  return;
}

void yw_tray_p2_hide(dm_io yw_tray_p2_st *pstP2)
{
  if (NULL != pstP2)
  {
    yw_tools_panel_hide(pstP2->pstToolsPanel);
  }
  return;
}
