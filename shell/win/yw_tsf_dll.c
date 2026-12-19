/**
 ******************************************************************************
 * @file    yw_tsf_dll.c
 * @brief   一苇 Windows 10+ TSF 极薄 COM DLL 核心实现（纯 libc、0 线程、80ms Fail-Open）。
 *
 * LLD-01 §1 契约：
 *   - 剥离全部语音热键与旧语音条，消除右 Alt WM_SYSKEYDOWN 菜单陷阱与双抢；
 *   - yw__tsf_refresh_focused_ctx() 根治 #478 首次激活 pFocusedCtx==NULL（GetTop 不重复 AddRef）；
 *   - (u64UtterID, u32SegSeq) + u64FocusedSessionID 单写者仲裁原生上屏；
 *   - 集成 ITfLangBarItemButton 原生中/英语言栏。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_tsf_internal.h"

#include <oleauto.h>
#include <stdlib.h>
#include <string.h>

HINSTANCE g_hTsfInst = NULL;
LONG g_lTsfDllRef = 0;

#ifndef TF_CONVERSIONMODE_NATIVE
#define TF_CONVERSIONMODE_NATIVE 0x0001
#endif
#ifndef TF_CONVERSIONMODE_SYMBOL
#define TF_CONVERSIONMODE_SYMBOL 0x0400
#endif
#ifndef MAPVK_VSC_TO_VK_EX
#define MAPVK_VSC_TO_VK_EX 3u
#endif

/* ==================== 内部辅助 ==================== */

static uint32 yw__tsf_query_mods(void)
{
  uint32 u32Mods = 0u;

  if (0 != (GetKeyState(VK_SHIFT) & 0x8000))
  {
    u32Mods |= YW_WIN_MOD_SHIFT;
  }
  if (0 != (GetKeyState(VK_CONTROL) & 0x8000))
  {
    u32Mods |= YW_WIN_MOD_CTRL;
  }
  if (0 != (GetKeyState(VK_MENU) & 0x8000))
  {
    u32Mods |= YW_WIN_MOD_ALT;
  }
  if ((0 != (GetKeyState(VK_LWIN) & 0x8000)) || (0 != (GetKeyState(VK_RWIN) & 0x8000)))
  {
    u32Mods |= YW_WIN_MOD_META;
  }
  return u32Mods;
}

static POINT yw__tsf_fallback_caret_pt(void)
{
  GUITHREADINFO stGui;
  POINT pt;

  pt.x = 200;
  pt.y = 200;
  memset(&stGui, 0, sizeof(stGui));
  stGui.cbSize = (DWORD)sizeof(stGui);
  if (GetGUIThreadInfo(GetCurrentThreadId(), &stGui))
  {
    if (NULL != stGui.hwndCaret)
    {
      pt.x = stGui.rcCaret.left;
      pt.y = stGui.rcCaret.bottom;
      (void)ClientToScreen(stGui.hwndCaret, &pt);
      return pt;
    }
    if (NULL != stGui.hwndFocus)
    {
      RECT rc;
      if (GetWindowRect(stGui.hwndFocus, &rc))
      {
        pt.x = rc.left + 24;
        pt.y = rc.top + 48;
        return pt;
      }
    }
  }
  return pt;
}

static int yw__tsf_check_compartment_bool(dm_in ITfContext *pCtx, dm_in REFGUID rguid)
{
  ITfCompartmentMgr *pMgr = NULL;
  ITfCompartment *pComp = NULL;
  VARIANT stVar;
  int bVal = 0;

  if (NULL == pCtx)
  {
    return 0;
  }
  if (FAILED(ITfContext_QueryInterface(pCtx, &IID_ITfCompartmentMgr, (void **)&pMgr)) ||
      (NULL == pMgr))
  {
    return 0;
  }
  if (SUCCEEDED(ITfCompartmentMgr_GetCompartment(pMgr, rguid, &pComp)) && (NULL != pComp))
  {
    VariantInit(&stVar);
    if (SUCCEEDED(ITfCompartment_GetValue(pComp, &stVar)) && (VT_I4 == stVar.vt))
    {
      bVal = (0 != stVar.lVal) ? 1 : 0;
    }
    (void)VariantClear(&stVar);
    (void)ITfCompartment_Release(pComp);
  }
  (void)ITfCompartmentMgr_Release(pMgr);
  return bVal;
}

static int yw__tsf_detect_password(dm_in const yw_tsf_svc_st *pstSvc)
{
  GUITHREADINFO stGui;

  if (NULL == pstSvc) return 1;
  if (0u != (pstSvc->dwActivateFlags & TF_TMAE_SECUREMODE)) return 1;
  memset(&stGui, 0, sizeof(stGui));
  stGui.cbSize = (DWORD)sizeof(stGui);
  if (GetGUIThreadInfo(GetCurrentThreadId(), &stGui) && (NULL != stGui.hwndFocus) &&
      (0 != (GetWindowLongPtrW(stGui.hwndFocus, GWL_STYLE) & ES_PASSWORD)))
  {
    return 1;
  }
  return 0;
}

static int yw__tsf_detect_ime_disabled(dm_in const yw_tsf_svc_st *pstSvc, dm_in ITfContext *pCtx)
{
  if (NULL == pstSvc) return 1;
  if (0u != (pstSvc->dwActivateFlags & TF_TMAE_NOACTIVATETIP)) return 1;
  if ((NULL != pCtx) &&
      ((0 != yw__tsf_check_compartment_bool(pCtx, &GUID_COMPARTMENT_KEYBOARD_DISABLED)) ||
       (0 != yw__tsf_check_compartment_bool(pCtx, &GUID_COMPARTMENT_EMPTYCONTEXT))))
  {
    return 1;
  }
  return yw__tsf_detect_password(pstSvc);
}

static void yw__tsf_set_compartment_i4(dm_in ITfCompartmentMgr *pMgr, dm_in TfClientId uClientId,
                                       dm_in REFGUID rguid, dm_in LONG lVal)
{
  ITfCompartment *pComp = NULL;
  VARIANT stVar;

  if ((NULL == pMgr) || (TF_CLIENTID_NULL == uClientId))
  {
    return;
  }
  if (SUCCEEDED(ITfCompartmentMgr_GetCompartment(pMgr, rguid, &pComp)) && (NULL != pComp))
  {
    VariantInit(&stVar);
    stVar.vt = VT_I4;
    stVar.lVal = lVal;
    (void)ITfCompartment_SetValue(pComp, uClientId, &stVar);
    (void)ITfCompartment_Release(pComp);
  }
  return;
}

static void yw__tsf_sync_compartments(dm_io yw_tsf_svc_st *pstSvc)
{
  ITfCompartmentMgr *pMgr = NULL;
  LONG lConv = 0;

  if ((NULL == pstSvc) || (NULL == pstSvc->pThreadMgr) ||
      (TF_CLIENTID_NULL == pstSvc->uClientId))
  {
    return;
  }
  if (FAILED(ITfThreadMgr_QueryInterface(pstSvc->pThreadMgr, &IID_ITfCompartmentMgr,
                                         (void **)&pMgr)) ||
      (NULL == pMgr))
  {
    return;
  }
  /* 严格单向写入（yiwei_d -> TSF），绝不监听宿主反向篡改（根治 Win11 记事本切焦点覆盖全局 EN） */
  lConv = (YW_WIN_LANG_EN == pstSvc->u8Lang)
              ? 0
              : (LONG)(TF_CONVERSIONMODE_NATIVE | TF_CONVERSIONMODE_SYMBOL);
  yw__tsf_set_compartment_i4(pMgr, pstSvc->uClientId, &GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, 1);
  yw__tsf_set_compartment_i4(pMgr, pstSvc->uClientId,
                             &GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION, lConv);
  (void)ITfCompartmentMgr_Release(pMgr);
  return;
}

static void yw__tsf_set_lang_local(dm_io yw_tsf_svc_st *pstSvc, dm_in uint8 u8Lang)
{
  if ((NULL == pstSvc) || (0u == u8Lang))
  {
    return;
  }
  pstSvc->u8Lang = u8Lang;
  pstSvc->bLastKeyWasDigit = 0;
  yw__tsf_sync_compartments(pstSvc);
  if (NULL != pstSvc->pstLangBar)
  {
    yw_tsf_langbar_set_lang(pstSvc->pstLangBar, u8Lang);
  }
  return;
}

/* ==================== IPC 辅助、焦点刷新与通知处理 ==================== */

static void yw__tsf_arm_if_focused(dm_io yw_tsf_svc_st *pstSvc)
{
  if ((NULL != pstSvc) && (0 != pstSvc->bFocused) && (0 == pstSvc->bSecureField) &&
      (0 != yw_win_pipe_is_open(&pstSvc->stPipe)))
  {
    yw_win_pipe_arm_wait(&pstSvc->stPipe);
  }
  return;
}

static int yw__tsf_ipc_call(dm_io yw_tsf_svc_st *pstSvc, dm_in uint16 u16OpID,
                            dm_in const uint8 *pu8Req, dm_in size_t uReqLen, dm_out uint8 *pu8Resp,
                            dm_in size_t uRespCap, dm_out size_t *puRespLen,
                            dm_out int32 *pi32Status)
{
  yw_shell_rpc_io_st stRpc;
  int iRc = DM_PLUG_ERR_NOT_CON;

  if ((NULL == pstSvc) || (NULL == pstSvc->pstIpc))
  {
    return DM_PLUG_ERR_NOT_CON;
  }
  yw_win_pipe_disarm_wait(&pstSvc->stPipe);

  memset(&stRpc, 0, sizeof(stRpc));
  stRpc.u16OpID = u16OpID;
  stRpc.pu8Req = pu8Req;
  stRpc.uReqLen = uReqLen;
  stRpc.pu8RespBuf = pu8Resp;
  stRpc.uRespCap = uRespCap;
  stRpc.u32TimeoutMs = YW_SHELL_IPC_TIMEOUT_MS;

  iRc = yw_shell_ipc_call(pstSvc->pstIpc, &stRpc);
  if (NULL != puRespLen)
  {
    *puRespLen = stRpc.uRespLen;
  }
  if (NULL != pi32Status)
  {
    *pi32Status = stRpc.i32RespStatus;
  }
  (void)yw_shell_ipc_pump_notify(pstSvc->pstIpc);
  if (0 == yw_win_pipe_is_open(&pstSvc->stPipe))
  {
    pstSvc->bConnSynced = 0;
    pstSvc->bFocusSynced = 0;
  }
  yw__tsf_arm_if_focused(pstSvc);
  return iRc;
}

static void yw__tsf_sync_snapshot(dm_io yw_tsf_svc_st *pstSvc)
{
  uint8 au8Req[64];
  uint8 au8Resp[2048];
  size_t uReqLen = 0u;
  size_t uRespLen = 0u;
  int32 i32St = 0;

  uReqLen = yw_shell_p1_enc_sync_snapshot(au8Req, sizeof(au8Req), (uint8)YW_CLIENT_OS_WINDOWS,
                                          (uint8)YW_CLIENT_ROLE_IME_SHELL, pstSvc->u64SessionID);
  if ((DM_PLUG_OK == yw__tsf_ipc_call(pstSvc, (uint16)YW_OP_IME_SYNC_SNAPSHOT, au8Req, uReqLen,
                                      au8Resp, sizeof(au8Resp), &uRespLen, &i32St)) &&
      (0 == i32St))
  {
    yw_shell_p1_snapshot_st stSnap;
    memset(&stSnap, 0, sizeof(stSnap));
    stSnap.u8Lang = pstSvc->u8Lang;
    if (0 == yw_shell_p1_decode_snapshot(au8Resp, uRespLen, &stSnap))
    {
      pstSvc->bConnSynced = 1;
      yw__tsf_set_lang_local(pstSvc, stSnap.u8Lang);
      pstSvc->u8VoiceState = stSnap.u8VoiceState;
      pstSvc->bVoiceRecActive = (((uint8)YW_WIN_VST_REC == stSnap.u8VoiceState) ||
                                 ((uint8)YW_WIN_VST_ASR == stSnap.u8VoiceState))
                                    ? 1
                                    : 0;
    }
  }
  return;
}

static void yw__tsf_send_focus(dm_io yw_tsf_svc_st *pstSvc, dm_in uint8 u8Gain)
{
  uint8 au8Req[64];
  uint8 au8Resp[128];
  size_t uReqLen = 0u;
  size_t uRespLen = 0u;
  int32 i32St = 0;
  int bGain = (0u != u8Gain) ? 1 : 0;
  int bSec = ((0 != bGain) && (0 != pstSvc->bSecureField)) ? 1 : 0;

  if (0 == bGain)
  {
    yw_win_pipe_disarm_wait(&pstSvc->stPipe);
  }
  uReqLen = yw_shell_p1_enc_focus_changed(au8Req, sizeof(au8Req), pstSvc->u64SessionID,
                                          (0 != bGain) ? 1u : 0u, (0 != bSec) ? 1u : 0u);
  if ((DM_PLUG_OK == yw__tsf_ipc_call(pstSvc, (uint16)YW_OP_IME_FOCUS_CHANGED, au8Req, uReqLen,
                                      au8Resp, sizeof(au8Resp), &uRespLen, &i32St)) &&
      (0 == i32St))
  {
    yw_shell_p1_mod_resp_st stMr;
    pstSvc->bFocusSynced = 1;
    pstSvc->bSyncedFocusGain = bGain;
    pstSvc->bSyncedSecure = bSec;
    if ((0 == yw_shell_p1_decode_mod_resp(au8Resp, uRespLen, &stMr)) && (0u != stMr.u8Lang))
    {
      yw__tsf_set_lang_local(pstSvc, stMr.u8Lang);
    }
    else if (0 != bGain)
    {
      yw__tsf_sync_compartments(pstSvc);
    }
  }
  else
  {
    pstSvc->bFocusSynced = 0;
    if (0 != bGain)
    {
      yw__tsf_sync_compartments(pstSvc);
    }
  }
  if (0 == bGain)
  {
    yw_win_pipe_disarm_wait(&pstSvc->stPipe);
  }
  return;
}

static void yw__tsf_set_last_preedit(dm_io yw_tsf_svc_st *pstSvc, dm_in const char *pcPreedit)
{
  size_t uLen = 0u;

  if (NULL == pstSvc)
  {
    return;
  }
  if ((NULL == pcPreedit) || ('\0' == pcPreedit[0]))
  {
    pstSvc->acLastPreedit[0] = '\0';
    return;
  }
  uLen = strlen(pcPreedit);
  if (uLen >= sizeof(pstSvc->acLastPreedit))
  {
    uLen = sizeof(pstSvc->acLastPreedit) - 1u;
  }
  memcpy(pstSvc->acLastPreedit, pcPreedit, uLen);
  pstSvc->acLastPreedit[uLen] = '\0';
  return;
}

static void yw__tsf_flush_preedit_on_blur(dm_io yw_tsf_svc_st *pstSvc, dm_in ITfContext *pTargetCtx)
{
  ITfContext *pCtx = NULL;
  ITfComposition *pComp = NULL;
  char acCommit[256];
  char acRpcCommit[256];

  if (NULL == pstSvc)
  {
    return;
  }
  if (NULL != pstSvc->pstCandWnd)
  {
    yw_win_cand_wnd_hide(pstSvc->pstCandWnd);
  }
  if ((0 == pstSvc->bHasPreedit) && (NULL == pstSvc->pComposition) &&
      ('\0' == pstSvc->acLastPreedit[0]))
  {
    return;
  }

  pCtx = (NULL != pTargetCtx) ? pTargetCtx : pstSvc->pFocusedCtx;
  acCommit[0] = '\0';
  acRpcCommit[0] = '\0';

  /* YW-047: 失焦存在活跃预编辑时先向守护进程请求显式原码提交（与 Mac commitComposition 0xFF0D 同源） */
  if ((0 != pstSvc->bHasPreedit) && (NULL != pstSvc->pstIpc) &&
      (YW_IPC_ST_FAIL_OPEN != yw_shell_ipc_state_get(pstSvc->pstIpc)))
  {
    uint8 au8Req[64];
    uint8 au8Resp[4096];
    size_t uReqLen = yw_shell_p1_enc_key_event(au8Req, sizeof(au8Req), pstSvc->u64SessionID,
                                               YW_WIN_X11_RETURN, 0u, 0u, 0u);
    size_t uRespLen = 0u;
    int32 i32St = 0;

    if ((DM_PLUG_OK == yw__tsf_ipc_call(pstSvc, (uint16)YW_OP_IME_KEY_EVENT, au8Req, uReqLen,
                                        au8Resp, sizeof(au8Resp), &uRespLen, &i32St)) &&
        ((0 == i32St) || (YW_ERR_PINYIN_LIMIT == i32St)))
    {
      yw_shell_p1_cand_page_st stPage;
      if ((0 == yw_shell_p1_decode_cand_page(au8Resp, uRespLen, &stPage)) &&
          ('\0' != stPage.acCommit[0]))
      {
        size_t uLen = strlen(stPage.acCommit);
        if (uLen >= sizeof(acRpcCommit))
        {
          uLen = sizeof(acRpcCommit) - 1u;
        }
        memcpy(acRpcCommit, stPage.acCommit, uLen);
        acRpcCommit[uLen] = '\0';
      }
    }
    yw_win_pipe_disarm_wait(&pstSvc->stPipe);
  }

  (void)yw_win_tsf_pick_blur_commit(acRpcCommit, pstSvc->acLastPreedit, acCommit, sizeof(acCommit));

  /* 先接管并清空本地组合态，防止同步 EndComposition 回调 OnCompositionTerminated 产生重入双释 */
  pComp = pstSvc->pComposition;
  pstSvc->pComposition = NULL;
  pstSvc->bHasPreedit = 0;
  pstSvc->acLastPreedit[0] = '\0';
  pstSvc->bLastKeyWasDigit = 0;

  if ((NULL != pCtx) && ((NULL != pComp) || ('\0' != acCommit[0])))
  {
    yw_tsf_finalize_composition(pstSvc, pCtx, pComp, acCommit);
  }
  else if (NULL != pComp)
  {
    (void)ITfComposition_Release(pComp);
  }
  return;
}

static int yw__tsf_try_recover_ipc(dm_io yw_tsf_svc_st *pstSvc, dm_in int bRefreshFocus);

static void yw__tsf_sync_live_field_state(dm_io yw_tsf_svc_st *pstSvc, dm_in ITfContext *pCtx,
                                          dm_in int bForceSend)
{
  int bNewSec = 0;
  int bNewDis = 0;
  int bNewFoc = 0;
  int bWantGain = 0;
  int bWantSec = 0;
  int bNeedSend = 0;

  if (NULL == pstSvc)
  {
    return;
  }
  if (NULL == pCtx)
  {
    pstSvc->bFocused = 0;
    pstSvc->bSecureField = 0;
    pstSvc->bImeDisabled = 0;
    if ((0 != bForceSend) || (0 == pstSvc->bFocusSynced) || (0 != pstSvc->bSyncedFocusGain) ||
        (0 != pstSvc->bSyncedSecure))
    {
      yw__tsf_send_focus(pstSvc, 0u);
    }
    return;
  }
  if (NULL == pstSvc->pFocusedCtx)
  {
    pstSvc->pFocusedCtx = pCtx;
    (void)ITfContext_AddRef(pCtx);
    bNeedSend = 1;
  }
  bNewSec = yw__tsf_detect_password(pstSvc);
  bNewDis = yw__tsf_detect_ime_disabled(pstSvc, pCtx);
  bNewFoc = (0 == bNewDis) ? 1 : 0;
  bWantGain = ((0 != bNewFoc) || (0 != bNewSec)) ? 1 : 0;
  bWantSec = ((0 != bWantGain) && (0 != bNewSec)) ? 1 : 0;

  if ((pstSvc->bSecureField != bNewSec) || (pstSvc->bImeDisabled != bNewDis) ||
      (pstSvc->bFocused != bNewFoc))
  {
    bNeedSend = 1;
  }
  pstSvc->bSecureField = bNewSec;
  pstSvc->bImeDisabled = bNewDis;
  pstSvc->bFocused = bNewFoc;
  if ((0 == bNewFoc) || (0 != bNewSec))
  {
    yw_win_pipe_disarm_wait(&pstSvc->stPipe);
  }
  if ((0 != bForceSend) || (0 != bNeedSend) || (0 == pstSvc->bFocusSynced) ||
      (pstSvc->bSyncedFocusGain != bWantGain) || (pstSvc->bSyncedSecure != bWantSec))
  {
    if (0 != bWantGain)
    {
      (void)yw__tsf_try_recover_ipc(pstSvc, 0);
    }
    yw__tsf_send_focus(pstSvc, (0 != bWantGain) ? 1u : 0u);
  }
  yw__tsf_arm_if_focused(pstSvc);
  return;
}

/* LLD-01 §1.2 + P2-1：根治 #478 首次激活 pFocusedCtx==NULL，严守 GetTop 不重复 AddRef */
static void yw__tsf_refresh_focused_ctx(dm_io yw_tsf_svc_st *pstSvc, dm_in int bForceSendFocus)
{
  ITfDocumentMgr *pDim = NULL;
  ITfContext *pCtx = NULL;
  int bChanged = 0;

  if ((NULL == pstSvc) || (NULL == pstSvc->pThreadMgr))
  {
    return;
  }
  if (SUCCEEDED(ITfThreadMgr_GetFocus(pstSvc->pThreadMgr, &pDim)) && (NULL != pDim))
  {
    (void)ITfDocumentMgr_GetTop(pDim, &pCtx);
    (void)ITfDocumentMgr_Release(pDim);
  }

  if (pCtx == pstSvc->pFocusedCtx)
  {
    if (NULL != pCtx) (void)ITfContext_Release(pCtx);
  }
  else
  {
    if (NULL != pstSvc->pFocusedCtx)
    {
      yw__tsf_flush_preedit_on_blur(pstSvc, pstSvc->pFocusedCtx);
      (void)ITfContext_Release(pstSvc->pFocusedCtx);
    }
    pstSvc->pFocusedCtx = pCtx; /* 直接接管 GetTop 返回的 owning ref，严禁再 AddRef */
    bChanged = 1;
  }
  yw__tsf_sync_live_field_state(pstSvc, pstSvc->pFocusedCtx,
                                ((0 != bChanged) || (0 != bForceSendFocus)) ? 1 : 0);
  return;
}

static int yw__tsf_try_recover_ipc(dm_io yw_tsf_svc_st *pstSvc, dm_in int bRefreshFocus)
{
  yw_shell_ipc_state_et eSt = YW_IPC_ST_DISCONNECTED;

  if ((NULL == pstSvc) || (NULL == pstSvc->pstIpc)) return 0;
  eSt = yw_shell_ipc_state_get(pstSvc->pstIpc);
  if ((YW_IPC_ST_CONNECTED == eSt) && (0 != pstSvc->bConnSynced) &&
      (0 != yw_win_pipe_is_open(&pstSvc->stPipe)))
  {
    return 1;
  }
  yw__tsf_sync_snapshot(pstSvc);
  eSt = yw_shell_ipc_state_get(pstSvc->pstIpc);
  if ((YW_IPC_ST_CONNECTED != eSt) || (0 == pstSvc->bConnSynced)) return 0;
  if (0 != bRefreshFocus) yw__tsf_refresh_focused_ctx(pstSvc, 1);
  return 1;
}

static void yw__tsf_apply_set_lang(dm_io yw_tsf_svc_st *pstSvc, dm_in uint8 u8Target,
                                   dm_in uint8 u8ShowCap)
{
  uint8 au8Req[64];
  uint8 au8Resp[512];
  size_t uReqLen = 0u;
  size_t uRespLen = 0u;
  int32 i32St = 0;
  yw_shell_p1_mod_resp_st stMr;
  uint8 u8Applied = u8Target;

  if ((NULL == pstSvc) || (0u == u8Target))
  {
    return;
  }
  memset(&stMr, 0, sizeof(stMr));
  uReqLen = yw_shell_p1_enc_set_lang(au8Req, sizeof(au8Req), pstSvc->u64SessionID, u8Target,
                                     u8ShowCap);
  if ((DM_PLUG_OK == yw__tsf_ipc_call(pstSvc, (uint16)YW_OP_IME_SET_LANG, au8Req, uReqLen, au8Resp,
                                      sizeof(au8Resp), &uRespLen, &i32St)) &&
      (0 == i32St) && (0 == yw_shell_p1_decode_mod_resp(au8Resp, uRespLen, &stMr)))
  {
    if (0u != stMr.u8Lang)
    {
      u8Applied = stMr.u8Lang;
    }
  }
  yw__tsf_set_lang_local(pstSvc, u8Applied);
  if (('\0' != stMr.acCommit[0]) || ((YW_WIN_LANG_EN == u8Applied) && (0 != pstSvc->bHasPreedit)))
  {
    if (NULL != pstSvc->pFocusedCtx)
    {
      yw_tsf_request_edit(pstSvc, pstSvc->pFocusedCtx, YW_EDIT_UPDATE_COMP, stMr.acCommit, "", 0u);
    }
    pstSvc->bHasPreedit = 0;
    pstSvc->acLastPreedit[0] = '\0';
    if (NULL != pstSvc->pstCandWnd)
    {
      yw_win_cand_wnd_hide(pstSvc->pstCandWnd);
    }
  }
  return;
}

static void yw__tsf_on_langbar_toggle(dm_io void *pvUser)
{
  yw_tsf_svc_st *pstSvc = (yw_tsf_svc_st *)pvUser;
  uint8 u8Next = YW_WIN_LANG_ZH;

  if (NULL == pstSvc)
  {
    return;
  }
  (void)yw__tsf_try_recover_ipc(pstSvc, 0);
  u8Next = (YW_WIN_LANG_EN == pstSvc->u8Lang) ? YW_WIN_LANG_ZH : YW_WIN_LANG_EN;
  yw__tsf_apply_set_lang(pstSvc, u8Next, 1u);
  return;
}

static void yw__tsf_apply_cand_page(dm_io yw_tsf_svc_st *pstSvc, dm_in ITfContext *pCtx,
                                    dm_in const yw_shell_p1_cand_page_st *pstPage)
{
  if ((NULL == pstSvc) || (NULL == pstPage))
  {
    return;
  }
  pstSvc->bHasPreedit = ((pstPage->u8Count > 0u) || ('\0' != pstPage->acPreedit[0])) ? 1 : 0;
  yw__tsf_set_last_preedit(pstSvc, (0 != pstSvc->bHasPreedit) ? pstPage->acPreedit : "");
  if ((0 != pstSvc->bHasPreedit) || ('\0' != pstPage->acCommit[0]))
  {
    pstSvc->bLastKeyWasDigit = 0;
  }
  if ((NULL != pCtx) && (('\0' != pstPage->acCommit[0]) || ('\0' != pstPage->acPreedit[0]) ||
                         (0u != pstPage->u8ClearCand)))
  {
    yw_tsf_request_edit(pstSvc, pCtx, YW_EDIT_UPDATE_COMP, pstPage->acCommit, pstPage->acPreedit,
                         0u);
  }
  if (NULL != pstSvc->pstCandWnd)
  {
    if ((0u != pstPage->u8ClearCand) || (0u == pstPage->u8Count))
    {
      yw_win_cand_wnd_hide(pstSvc->pstCandWnd);
    }
    else
    {
      POINT pt = ((0 != pstSvc->ptLastCaret.x) || (0 != pstSvc->ptLastCaret.y))
                     ? pstSvc->ptLastCaret
                     : yw__tsf_fallback_caret_pt();
      yw_win_cand_wnd_show_page(pstSvc->pstCandWnd, pstPage, pt);
    }
  }
  return;
}

static void yw__tsf_on_notify(dm_io void *pvUser, dm_in const dm_plug_notify_st *pstNote)
{
  yw_tsf_svc_st *pstSvc = (yw_tsf_svc_st *)pvUser;

  if ((NULL == pstSvc) || (NULL == pstNote))
  {
    return;
  }
  if ((uint16)YW_TOPIC_IME_LANG_CHANGED == pstNote->u16TopicID)
  {
    yw_shell_p1_mod_resp_st stMr;
    if (0 == yw_shell_p1_decode_mod_resp(pstNote->pu8Data, pstNote->uLen, &stMr))
    {
      if (0u != stMr.u8Lang)
      {
        yw__tsf_set_lang_local(pstSvc, stMr.u8Lang);
      }
      if ((0 != pstSvc->bFocused) &&
          (('\0' != stMr.acCommit[0]) || (0u != stMr.u8CandClear) ||
           ((YW_WIN_LANG_EN == stMr.u8Lang) && (0 != pstSvc->bHasPreedit))))
      {
        if ((NULL != pstSvc->pFocusedCtx) &&
            (('\0' != stMr.acCommit[0]) || (0 != pstSvc->bHasPreedit) ||
             (NULL != pstSvc->pComposition)))
        {
          yw_tsf_request_edit(pstSvc, pstSvc->pFocusedCtx, YW_EDIT_UPDATE_COMP, stMr.acCommit, "",
                               0u);
        }
        pstSvc->bHasPreedit = 0;
        pstSvc->acLastPreedit[0] = '\0';
        if (NULL != pstSvc->pstCandWnd)
        {
          yw_win_cand_wnd_hide(pstSvc->pstCandWnd);
        }
      }
      if ((0u != stMr.u8ShowCapsule) && (0 != pstSvc->bFocused) && (NULL != pstSvc->pstCandWnd))
      {
        POINT pt = ((0 != pstSvc->ptLastCaret.x) || (0 != pstSvc->ptLastCaret.y))
                       ? pstSvc->ptLastCaret
                       : yw__tsf_fallback_caret_pt();
        yw_win_cand_wnd_show_capsule(pstSvc->pstCandWnd, pstSvc->u8Lang, pt);
      }
    }
  }
  else if ((uint16)YW_TOPIC_VOICE_STATE == pstNote->u16TopicID)
  {
    yw_shell_p1_voice_ev_st *pstEv = (yw_shell_p1_voice_ev_st *)calloc(1u, sizeof(*pstEv));
    if (NULL == pstEv) return;
    if (0 == yw_shell_p1_decode_voice_ev(pstNote->pu8Data, pstNote->uLen, pstEv))
    {
      pstSvc->u8VoiceState = pstEv->u8State;
      pstSvc->bVoiceRecActive = (((uint8)YW_WIN_VST_REC == pstEv->u8State) ||
                                 ((uint8)YW_WIN_VST_ASR == pstEv->u8State))
                                    ? 1
                                    : 0;
      pstSvc->u64VoiceUtterID = (0 != pstSvc->bVoiceRecActive) ? pstEv->u64UtterID : 0u;
      if ((0 != pstSvc->bFocused) && (0 == pstSvc->bSecureField) &&
          (0 != yw_win_voice_arb_should_tsf_commit(&pstSvc->stVoiceArb, pstEv,
                                                   pstSvc->u64SessionID,
                                                   (NULL != pstSvc->pFocusedCtx),
                                                   pstSvc->bSecureField)))
      {
        yw_tsf_request_edit(pstSvc, pstSvc->pFocusedCtx, YW_EDIT_COMMIT_VOICE, pstEv->acFinalText,
                             NULL, 0u);
        pstSvc->bLastKeyWasDigit = 0;
      }
    }
    free(pstEv);
  }
  return;
}

static void yw__tsf_on_cand_select(dm_in uint8 u8Idx, dm_in uint32 u32PageGen, dm_io void *pvUser)
{
  yw_tsf_svc_st *pstSvc = (yw_tsf_svc_st *)pvUser;
  uint8 au8Req[64];
  uint8 au8Resp[4096];
  size_t uReqLen = 0u;
  size_t uRespLen = 0u;
  int32 i32St = 0;

  if ((NULL == pstSvc) || (NULL == pstSvc->pFocusedCtx))
  {
    return;
  }
  uReqLen =
      yw_shell_p1_enc_select_cand(au8Req, sizeof(au8Req), pstSvc->u64SessionID, u8Idx, u32PageGen);
  if ((DM_PLUG_OK == yw__tsf_ipc_call(pstSvc, (uint16)YW_OP_IME_SELECT_CAND, au8Req, uReqLen,
                                      au8Resp, sizeof(au8Resp), &uRespLen, &i32St)) &&
      (0 == i32St))
  {
    yw_shell_p1_cand_page_st stPage;
    if (0 == yw_shell_p1_decode_cand_page(au8Resp, uRespLen, &stPage))
    {
      yw__tsf_apply_cand_page(pstSvc, pstSvc->pFocusedCtx, &stPage);
    }
  }
  return;
}

static void yw__tsf_on_ipc_wake(dm_io void *pvUser)
{
  yw_tsf_svc_st *pstSvc = (yw_tsf_svc_st *)pvUser;

  if ((NULL == pstSvc) || (NULL == pstSvc->pstIpc))
  {
    return;
  }
  yw_win_pipe_disarm_wait(&pstSvc->stPipe);
  (void)yw_shell_ipc_pump_notify(pstSvc->pstIpc);
  if (0 == yw_win_pipe_is_open(&pstSvc->stPipe))
  {
    pstSvc->bConnSynced = 0;
    pstSvc->bFocusSynced = 0;
  }
  yw__tsf_arm_if_focused(pstSvc);
  return;
}

static void yw__tsf_voice_clear(dm_io yw_tsf_svc_st *pstSvc)
{
  pstSvc->bVoiceRecActive = 0;
  pstSvc->u8VoiceState = (uint8)YW_WIN_VST_IDLE;
  pstSvc->u64VoiceUtterID = 0u;
}

static void yw__tsf_send_voice_ctrl(dm_io yw_tsf_svc_st *pstSvc, dm_in uint16 u16Op)
{
  uint8 au8Req[64];
  uint8 au8Resp[128];
  size_t uReqLen = 0u;
  if ((NULL == pstSvc) || (NULL == pstSvc->pstIpc)) return;
  uReqLen = yw_shell_p1_enc_voice_utter(au8Req, sizeof(au8Req), pstSvc->u64SessionID,
                                        pstSvc->u64VoiceUtterID);
  (void)yw__tsf_ipc_call(pstSvc, u16Op, au8Req, uReqLen, au8Resp, sizeof(au8Resp), NULL, NULL);
}

/* ==================== COM IUnknown 共享分发 ==================== */

HRESULT yw_tsf_qi_impl(dm_io yw_tsf_svc_st *pstSvc, dm_in REFIID riid, dm_out void **ppv)
{
  if (NULL == ppv) return E_INVALIDARG;
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_ITfTextInputProcessor) ||
      IsEqualIID(riid, &YW_IID_ITfTextInputProcessorEx))
    *ppv = &pstSvc->stTip;
  else if (IsEqualIID(riid, &IID_ITfKeyEventSink))
    *ppv = &pstSvc->stKeySink;
  else if (IsEqualIID(riid, &IID_ITfThreadMgrEventSink))
    *ppv = &pstSvc->stTmSink;
  else if (IsEqualIID(riid, &IID_ITfThreadFocusSink))
    *ppv = &pstSvc->stTfSink;
  else if (IsEqualIID(riid, &IID_ITfCompositionSink))
    *ppv = &pstSvc->stCompSink;
  else if (IsEqualIID(riid, &IID_ITfDisplayAttributeProvider))
    *ppv = &pstSvc->stDispAttrProv;
  else
  {
    *ppv = NULL;
    return E_NOINTERFACE;
  }
  (void)InterlockedIncrement(&pstSvc->lRef);
  return S_OK;
}

ULONG yw_tsf_addref_impl(dm_io yw_tsf_svc_st *pstSvc)
{ return (ULONG)InterlockedIncrement(&pstSvc->lRef); }

ULONG yw_tsf_release_impl(dm_io yw_tsf_svc_st *pstSvc)
{
  LONG lVal = InterlockedDecrement(&pstSvc->lRef);
  if (0 == lVal)
  {
    if (NULL != pstSvc->pstLangBar) { yw_tsf_langbar_detach(pstSvc->pstLangBar, pstSvc->pThreadMgr); pstSvc->pstLangBar = NULL; }
    if (NULL != pstSvc->pComposition) { (void)ITfComposition_Release(pstSvc->pComposition); pstSvc->pComposition = NULL; }
    if (NULL != pstSvc->pFocusedCtx) { (void)ITfContext_Release(pstSvc->pFocusedCtx); pstSvc->pFocusedCtx = NULL; }
    if (NULL != pstSvc->pThreadMgr) { (void)ITfThreadMgr_Release(pstSvc->pThreadMgr); pstSvc->pThreadMgr = NULL; }
    yw_win_pipe_disarm_wait(&pstSvc->stPipe);
    yw_shell_ipc_destroy(pstSvc->pstIpc);
    yw_win_pipe_fini(&pstSvc->stPipe);
    yw_win_cand_wnd_destroy(pstSvc->pstCandWnd);
    free(pstSvc);
    (void)InterlockedDecrement(&g_lTsfDllRef);
  }
  return (ULONG)lVal;
}

/* ==================== ITfTextInputProcessorEx ==================== */

static HRESULT STDMETHODCALLTYPE yw__tip_qi(ITfTextInputProcessorEx *pThis, REFIID riid, void **ppv)
{ return yw_tsf_qi_impl(YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stTip), riid, ppv); }

static ULONG STDMETHODCALLTYPE yw__tip_addref(ITfTextInputProcessorEx *pThis)
{ return yw_tsf_addref_impl(YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stTip)); }

static ULONG STDMETHODCALLTYPE yw__tip_release(ITfTextInputProcessorEx *pThis)
{ return yw_tsf_release_impl(YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stTip)); }

static HRESULT STDMETHODCALLTYPE yw__tip_deactivate(ITfTextInputProcessorEx *pThis)
{
  yw_tsf_svc_st *pstSvc = YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stTip);

  pstSvc->bFocused = 0;
  pstSvc->bConnSynced = 0;
  pstSvc->bFocusSynced = 0;
  pstSvc->bShiftDown = 0;
  pstSvc->bLastKeyWasDigit = 0;
  yw__tsf_voice_clear(pstSvc);
  yw_win_pipe_disarm_wait(&pstSvc->stPipe);
  yw__tsf_flush_preedit_on_blur(pstSvc, pstSvc->pFocusedCtx);
  pstSvc->uInputAttrAtom = TF_INVALID_GUIDATOM;
  if (NULL != pstSvc->pstIpc) yw__tsf_send_focus(pstSvc, 0u);
  if (NULL != pstSvc->pstLangBar) { yw_tsf_langbar_detach(pstSvc->pstLangBar, pstSvc->pThreadMgr); pstSvc->pstLangBar = NULL; }
  if (NULL != pstSvc->pComposition) { (void)ITfComposition_Release(pstSvc->pComposition); pstSvc->pComposition = NULL; }
  if (NULL != pstSvc->pFocusedCtx) { (void)ITfContext_Release(pstSvc->pFocusedCtx); pstSvc->pFocusedCtx = NULL; }
  if (NULL != pstSvc->pThreadMgr)
  {
    ITfKeystrokeMgr *pKm = NULL;
    ITfSource *pSrc = NULL;
    if (SUCCEEDED(
            ITfThreadMgr_QueryInterface(pstSvc->pThreadMgr, &IID_ITfKeystrokeMgr, (void **)&pKm)) &&
        (NULL != pKm))
    {
      (void)ITfKeystrokeMgr_UnadviseKeyEventSink(pKm, pstSvc->uClientId);
      (void)ITfKeystrokeMgr_Release(pKm);
    }
    if (((TF_INVALID_COOKIE != pstSvc->dwTmSinkCookie) ||
         (TF_INVALID_COOKIE != pstSvc->dwTfSinkCookie)) &&
        SUCCEEDED(
            ITfThreadMgr_QueryInterface(pstSvc->pThreadMgr, &IID_ITfSource, (void **)&pSrc)) &&
        (NULL != pSrc))
    {
      if (TF_INVALID_COOKIE != pstSvc->dwTmSinkCookie)
      {
        (void)ITfSource_UnadviseSink(pSrc, pstSvc->dwTmSinkCookie);
      }
      if (TF_INVALID_COOKIE != pstSvc->dwTfSinkCookie)
      {
        (void)ITfSource_UnadviseSink(pSrc, pstSvc->dwTfSinkCookie);
      }
      (void)ITfSource_Release(pSrc);
    }
    pstSvc->dwTmSinkCookie = TF_INVALID_COOKIE;
    pstSvc->dwTfSinkCookie = TF_INVALID_COOKIE;
    (void)ITfThreadMgr_Release(pstSvc->pThreadMgr);
    pstSvc->pThreadMgr = NULL;
  }
  if (NULL != pstSvc->pstCandWnd)
  {
    yw_win_pipe_set_wake_target(&pstSvc->stPipe, NULL, 0u);
    yw_win_cand_wnd_destroy(pstSvc->pstCandWnd);
    pstSvc->pstCandWnd = NULL;
  }
  if (NULL != pstSvc->pstIpc) { yw_shell_ipc_destroy(pstSvc->pstIpc); pstSvc->pstIpc = NULL; }
  yw_win_pipe_fini(&pstSvc->stPipe);
  pstSvc->uClientId = TF_CLIENTID_NULL;
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE yw__tip_activate_ex(ITfTextInputProcessorEx *pThis,
                                                     ITfThreadMgr *ptim, TfClientId tid,
                                                     DWORD dwFlags)
{
  yw_tsf_svc_st *pstSvc = YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stTip);
  ITfKeystrokeMgr *pKm = NULL;
  ITfSource *pSrc = NULL;
  char acEndpoint[256];
  yw_shell_ipc_opt_st stOpt;
  HRESULT hr = S_OK;

  if (NULL == ptim)
  {
    return E_INVALIDARG;
  }
  pstSvc->pThreadMgr = ptim;
  (void)ITfThreadMgr_AddRef(ptim);
  pstSvc->uClientId = tid;
  pstSvc->dwActivateFlags = dwFlags;
  pstSvc->bSecureField = (0u != (dwFlags & TF_TMAE_SECUREMODE)) ? 1 : 0;
  pstSvc->bImeDisabled = (0u != (dwFlags & (TF_TMAE_NOACTIVATETIP | TF_TMAE_SECUREMODE))) ? 1 : 0;
  pstSvc->u64SessionID = ((uint64)GetCurrentProcessId() << 32u) | (uint64)(uint32)(uintptr_t)pstSvc;
  pstSvc->uInputAttrAtom = TF_INVALID_GUIDATOM;
  yw_win_voice_arb_reset(&pstSvc->stVoiceArb);
  {
    ITfCategoryMgr *pCat = NULL;
    if (SUCCEEDED(CoCreateInstance(&CLSID_TF_CategoryMgr, NULL, CLSCTX_INPROC_SERVER,
                                   &IID_ITfCategoryMgr, (void **)&pCat)) &&
        (NULL != pCat))
    {
      (void)ITfCategoryMgr_RegisterGUID(pCat, &g_stYwGuidDispAttrInput, &pstSvc->uInputAttrAtom);
      (void)ITfCategoryMgr_Release(pCat);
    }
  }

  if (0u != (dwFlags & TF_TMAE_NOACTIVATETIP))
  {
    return S_OK;
  }

  pstSvc->pstCandWnd =
      yw_win_cand_wnd_create(g_hTsfInst, yw__tsf_on_cand_select, yw__tsf_on_ipc_wake, pstSvc);

  if ((0 == yw_win_pipe_default_endpoint(acEndpoint, sizeof(acEndpoint))) &&
      (0 == yw_win_pipe_init(&pstSvc->stPipe, &pstSvc->stIoOps)))
  {
    if (NULL != pstSvc->pstCandWnd)
    {
      yw_win_pipe_set_wake_target(&pstSvc->stPipe, yw_win_cand_wnd_wake_hwnd(pstSvc->pstCandWnd),
                                  WM_YW_WIN_IPC_WAKE);
    }
    memset(&stOpt, 0, sizeof(stOpt));
    stOpt.pcEndpoint = acEndpoint;
    stOpt.u8ClientOs = (uint8)YW_CLIENT_OS_WINDOWS;
    stOpt.u8ClientRole = (uint8)YW_CLIENT_ROLE_IME_SHELL;
    stOpt.pstIo = &pstSvc->stIoOps;
    stOpt.pfOnNotify = yw__tsf_on_notify;
    stOpt.pvNotifyUser = pstSvc;
    pstSvc->pstIpc = yw_shell_ipc_create(&stOpt);
  }

  hr = ITfThreadMgr_QueryInterface(ptim, &IID_ITfKeystrokeMgr, (void **)&pKm);
  if (SUCCEEDED(hr) && (NULL != pKm))
  {
    hr = ITfKeystrokeMgr_AdviseKeyEventSink(pKm, tid, &pstSvc->stKeySink, TRUE);
    (void)ITfKeystrokeMgr_Release(pKm);
  }
  if (SUCCEEDED(hr))
  {
    hr = ITfThreadMgr_QueryInterface(ptim, &IID_ITfSource, (void **)&pSrc);
    if (SUCCEEDED(hr) && (NULL != pSrc))
    {
      hr = ITfSource_AdviseSink(pSrc, &IID_ITfThreadMgrEventSink, (IUnknown *)&pstSvc->stTmSink,
                                &pstSvc->dwTmSinkCookie);
      if (SUCCEEDED(hr))
      {
        (void)ITfSource_AdviseSink(pSrc, &IID_ITfThreadFocusSink, (IUnknown *)&pstSvc->stTfSink,
                                   &pstSvc->dwTfSinkCookie);
      }
      (void)ITfSource_Release(pSrc);
    }
  }
  if (FAILED(hr))
  {
    (void)yw__tip_deactivate(pThis);
    return hr;
  }

  pstSvc->pstLangBar =
      yw_tsf_langbar_attach(ptim, pstSvc->u8Lang, yw__tsf_on_langbar_toggle, pstSvc);
  yw__tsf_sync_snapshot(pstSvc);
  yw__tsf_sync_compartments(pstSvc);
  yw__tsf_refresh_focused_ctx(pstSvc, 1);
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE yw__tip_activate(ITfTextInputProcessorEx *pThis,
                                                  ITfThreadMgr *ptim, TfClientId tid)
{ return yw__tip_activate_ex(pThis, ptim, tid, 0u); }

static CONST_VTBL ITfTextInputProcessorExVtbl g_stTipVtbl = {
    yw__tip_qi,       yw__tip_addref,     yw__tip_release,
    yw__tip_activate, yw__tip_deactivate, yw__tip_activate_ex,
};

/* ==================== ITfKeyEventSink ==================== */

static HRESULT STDMETHODCALLTYPE yw__ks_qi(ITfKeyEventSink *pThis, REFIID riid, void **ppv)
{ return yw_tsf_qi_impl(YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stKeySink), riid, ppv); }

static ULONG STDMETHODCALLTYPE yw__ks_addref(ITfKeyEventSink *pThis)
{ return yw_tsf_addref_impl(YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stKeySink)); }

static ULONG STDMETHODCALLTYPE yw__ks_release(ITfKeyEventSink *pThis)
{ return yw_tsf_release_impl(YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stKeySink)); }

static HRESULT STDMETHODCALLTYPE yw__ks_on_set_focus(ITfKeyEventSink *pThis, BOOL fForeground)
{
  yw_tsf_svc_st *pstSvc = YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stKeySink);
  if (FALSE == fForeground)
  {
    pstSvc->bFocused = 0;
    pstSvc->bSecureField = 0;
    pstSvc->bImeDisabled = 0;
    pstSvc->bShiftDown = 0;
    pstSvc->bLastKeyWasDigit = 0;
    yw__tsf_voice_clear(pstSvc);
    yw_win_pipe_disarm_wait(&pstSvc->stPipe);
    yw__tsf_flush_preedit_on_blur(pstSvc, pstSvc->pFocusedCtx);
    yw__tsf_send_focus(pstSvc, 0u);
  }
  else
  {
    (void)yw__tsf_try_recover_ipc(pstSvc, 0);
    yw__tsf_refresh_focused_ctx(pstSvc, 1);
  }
  return S_OK;
}

static int yw__tsf_is_shift_key(dm_in WPARAM wParam)
{ return ((VK_SHIFT == wParam) || (VK_LSHIFT == wParam) || (VK_RSHIFT == wParam)) ? 1 : 0; }

static int yw__tsf_is_shift_or_caps(dm_in WPARAM wParam)
{ return ((0 != yw__tsf_is_shift_key(wParam)) || (VK_CAPITAL == wParam)) ? 1 : 0; }

static int yw__tsf_is_caps_lock_on(void)
{ return (0 != (GetKeyState(VK_CAPITAL) & 1)) ? 1 : 0; }

static uint8 yw__tsf_resolve_shift_side(dm_in WPARAM wParam, dm_in LPARAM lParam)
{
  UINT uSc = (UINT)(((uintptr_t)lParam >> 16u) & 0xFFu);
  UINT uVkEx = (0u != uSc) ? MapVirtualKeyW(uSc, MAPVK_VSC_TO_VK_EX) : 0u;
  if ((VK_RSHIFT == wParam) || (VK_RSHIFT == uVkEx) || (0x36u == uSc)) return YW_WIN_MODK_RSHIFT;
  if ((VK_LSHIFT == wParam) || (VK_LSHIFT == uVkEx) || (0x2Au == uSc)) return YW_WIN_MODK_LSHIFT;
  return 0u;
}

static void yw__tsf_report_mod_raw(dm_io yw_tsf_svc_st *pstSvc, dm_in ITfContext *pic,
                                   dm_in uint8 u8ModKey, dm_in uint8 u8Act)
{
  uint8 au8Req[64];
  uint8 au8Resp[512];
  size_t uReqLen = 0u;
  size_t uRespLen = 0u;
  int32 i32St = 0;

  if ((NULL == pstSvc) || (0u == u8ModKey))
  {
    return;
  }
  uReqLen = yw_shell_p1_enc_mod_event(au8Req, sizeof(au8Req), pstSvc->u64SessionID, u8ModKey, u8Act,
                                      GetTickCount64());
  if ((DM_PLUG_OK == yw__tsf_ipc_call(pstSvc, (uint16)YW_OP_IME_MOD_EVENT, au8Req, uReqLen, au8Resp,
                                      sizeof(au8Resp), &uRespLen, &i32St)) &&
      (0 == i32St))
  {
    yw_shell_p1_mod_resp_st stMr;
    if (0 == yw_shell_p1_decode_mod_resp(au8Resp, uRespLen, &stMr))
    {
      if (0u != stMr.u8Lang)
      {
        yw__tsf_set_lang_local(pstSvc, stMr.u8Lang);
      }
      if ('\0' != stMr.acCommit[0])
      {
        yw_tsf_request_edit(pstSvc, pic, YW_EDIT_UPDATE_COMP, stMr.acCommit, "", 0u);
        pstSvc->bHasPreedit = 0;
        pstSvc->acLastPreedit[0] = '\0';
      }
      if ((0u != stMr.u8CandClear) && (NULL != pstSvc->pstCandWnd))
      {
        yw_win_cand_wnd_hide(pstSvc->pstCandWnd);
      }
      if ((0u != stMr.u8ShowCapsule) && (NULL != pstSvc->pstCandWnd))
      {
        POINT pt = ((0 != pstSvc->ptLastCaret.x) || (0 != pstSvc->ptLastCaret.y))
                       ? pstSvc->ptLastCaret
                       : yw__tsf_fallback_caret_pt();
        yw_win_cand_wnd_show_capsule(pstSvc->pstCandWnd, pstSvc->u8Lang, pt);
      }
    }
  }
  return;
}

static HRESULT STDMETHODCALLTYPE yw__ks_test_key_down(ITfKeyEventSink *pThis, ITfContext *pic,
                                                      WPARAM wParam, LPARAM lParam, BOOL *pfEaten)
{
  yw_tsf_svc_st *pstSvc = YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stKeySink);
  uint32 u32Mods = 0u;
  uint32 u32ProtoKey = 0u;
  int bCapsOn = 0;

  if (NULL == pfEaten)
  {
    return E_INVALIDARG;
  }
  *pfEaten = FALSE;
  yw__tsf_sync_live_field_state(pstSvc, pic, 0);
  if (0 != pstSvc->bImeDisabled) return S_OK;
  if (0 == yw__tsf_try_recover_ipc(pstSvc, 1))
  {
    return S_OK;
  }

  if (0 != yw__tsf_is_shift_key(wParam))
  {
    uint8 u8Side = 0u;
    if (NULL != FindWindowW(YW_WIN_TRAY_HOST_CLASS, NULL))
    {
      pstSvc->bShiftDown = 0;
      *pfEaten = FALSE;
      return S_OK;
    }
    u8Side = yw__tsf_resolve_shift_side(wParam, lParam);
    if (0u == u8Side)
    {
      u8Side = YW_WIN_MODK_LSHIFT;
    }
    if (0 != (lParam & 0x40000000))
    {
      *pfEaten = FALSE;
      return S_OK;
    }
    if (0 == pstSvc->bShiftDown)
    {
      pstSvc->bShiftDown = 1;
      pstSvc->u8ShiftModKey = u8Side;
      yw__tsf_report_mod_raw(pstSvc, pic, u8Side, YW_WIN_MODA_DOWN);
    }
    else
    {
      int iOldVk = (YW_WIN_MODK_RSHIFT == pstSvc->u8ShiftModKey) ? VK_RSHIFT : VK_LSHIFT;
      if ((u8Side != pstSvc->u8ShiftModKey) && (0 != (GetAsyncKeyState(iOldVk) & 0x8000)))
      {
        /* 左右 Shift 重叠按下：通知服务端取消单击武装 */
        pstSvc->bShiftDown = 0;
        yw__tsf_report_mod_raw(pstSvc, pic, u8Side, YW_WIN_MODA_DOWN);
      }
      else
      {
        /* 前一次 Shift KeyUp 丢失：先撤销旧武装再重新武装本次 Shift */
        uint8 u8OldSide = pstSvc->u8ShiftModKey;
        yw__tsf_report_mod_raw(pstSvc, pic, u8OldSide, YW_WIN_MODA_CANCEL);
        pstSvc->bShiftDown = 1;
        pstSvc->u8ShiftModKey = u8Side;
        yw__tsf_report_mod_raw(pstSvc, pic, u8Side, YW_WIN_MODA_DOWN);
      }
    }
    *pfEaten = FALSE;
    return S_OK;
  }
  if (0 != pstSvc->bShiftDown)
  {
    uint8 u8CancelKey = pstSvc->u8ShiftModKey;
    pstSvc->bShiftDown = 0;
    yw__tsf_report_mod_raw(pstSvc, pic, u8CancelKey, YW_WIN_MODA_CANCEL);
  }
  if (VK_CAPITAL == wParam)
  {
    /* 严禁在 OnTestKeyDown 发起 RequestEditSession（Chromium TSFTextStore 会丢弃）；
       CapsLock 预编辑提交由全局勾子广播 + OnKeyDown 同步合入兜底完成 */
    pstSvc->bLastKeyWasDigit = 0;
    *pfEaten = FALSE;
    return S_OK;
  }

  bCapsOn = yw__tsf_is_caps_lock_on();
  u32Mods = yw__tsf_query_mods();
  /* YW-039 / YW-040: 托盘宿主在线时，语音态 Enter/Esc/按键打断统一由托盘全局钩子独占仲裁；
     TSF 仅在无托盘兜底态保留 REC 停录/Esc 取消，彻底清除 ASR 态裸 VOICE_CANCEL 丢字分支 */
  if ((0 != pstSvc->bVoiceRecActive) && (NULL == FindWindowW(YW_WIN_TRAY_HOST_CLASS, NULL)) &&
      (0u == (u32Mods & (YW_WIN_MOD_CTRL | YW_WIN_MOD_ALT | YW_WIN_MOD_META))))
  {
    if ((VK_RETURN == wParam) && (0u == (u32Mods & YW_WIN_MOD_SHIFT)) &&
        ((uint8)YW_WIN_VST_REC == pstSvc->u8VoiceState))
    {
      *pfEaten = TRUE;
      return S_OK;
    }
    if (VK_ESCAPE == wParam)
    {
      *pfEaten = TRUE;
      return S_OK;
    }
    if (((uint8)YW_WIN_VST_REC == pstSvc->u8VoiceState) &&
        (0 != yw_win_voice_key_interrupt_get()) &&
        (0 != yw_win_is_voice_interrupt_key((uint32)wParam, u32Mods)))
    {
      yw__tsf_send_voice_ctrl(pstSvc, (uint16)YW_OP_VOICE_CANCEL);
      yw__tsf_voice_clear(pstSvc);
    }
  }
  {
    int bHasProto = yw_win_vk_to_proto_key((uint32)wParam, u32Mods, &u32ProtoKey);
    int bEat = yw_win_tsf_eval_key_eat(&pstSvc->bLastKeyWasDigit, pstSvc->u8Lang, bCapsOn,
                                       pstSvc->bHasPreedit, (uint32)wParam, u32Mods,
                                       (0 != bHasProto) ? u32ProtoKey : 0u);
    if ((0 != bHasProto) && (0 != bEat))
    {
      *pfEaten = TRUE;
    }
  }
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE yw__ks_test_key_up(ITfKeyEventSink *pThis, ITfContext *pic,
                                                    WPARAM wParam, LPARAM lParam, BOOL *pfEaten)
{
  yw_tsf_svc_st *pstSvc = YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stKeySink);

  if (NULL == pfEaten)
  {
    return E_INVALIDARG;
  }
  *pfEaten = FALSE;
  if (0 != pstSvc->bImeDisabled) return S_OK;
  if (YW_IPC_ST_FAIL_OPEN != yw_shell_ipc_state_get(pstSvc->pstIpc))
  {
    if (0 != yw__tsf_is_shift_key(wParam))
    {
      if (NULL != FindWindowW(YW_WIN_TRAY_HOST_CLASS, NULL))
      {
        pstSvc->bShiftDown = 0;
        return S_OK;
      }
      if (0 != pstSvc->bShiftDown)
      {
        uint8 u8UpSide = yw__tsf_resolve_shift_side(wParam, lParam);
        int bAnyShiftHeld = ((0 != (GetAsyncKeyState(VK_LSHIFT) & 0x8000)) ||
                             (0 != (GetAsyncKeyState(VK_RSHIFT) & 0x8000)))
                                ? 1
                                : 0;
        if ((0u == u8UpSide) || (0 == bAnyShiftHeld))
        {
          u8UpSide = pstSvc->u8ShiftModKey;
        }
        pstSvc->bShiftDown = 0;
        yw__tsf_report_mod_raw(pstSvc, pic, u8UpSide, YW_WIN_MODA_UP);
      }
      return S_OK;
    }
  }
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE yw__ks_key_down(ITfKeyEventSink *pThis, ITfContext *pic,
                                                 WPARAM wParam, LPARAM lParam, BOOL *pfEaten)
{
  yw_tsf_svc_st *pstSvc = YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stKeySink);
  uint32 u32Mods = yw__tsf_query_mods();
  uint32 u32ProtoKey = 0u;
  uint8 au8Req[64];
  uint8 au8Resp[4096];
  size_t uReqLen = 0u;
  size_t uRespLen = 0u;
  int32 i32St = 0;
  int iRc = DM_PLUG_OK;

  (void)lParam;
  if (NULL == pfEaten) return E_INVALIDARG;
  *pfEaten = FALSE;
  yw__tsf_sync_live_field_state(pstSvc, pic, 0);
  if ((0 != pstSvc->bImeDisabled) || (0 != yw__tsf_is_shift_or_caps(wParam))) return S_OK;
  if ((0 != pstSvc->bVoiceRecActive) && (NULL == FindWindowW(YW_WIN_TRAY_HOST_CLASS, NULL)) &&
      (0u == (u32Mods & (YW_WIN_MOD_CTRL | YW_WIN_MOD_ALT | YW_WIN_MOD_META))))
  {
    if ((VK_RETURN == wParam) && (0u == (u32Mods & YW_WIN_MOD_SHIFT)) &&
        ((uint8)YW_WIN_VST_REC == pstSvc->u8VoiceState))
    {
      yw__tsf_send_voice_ctrl(pstSvc, (uint16)YW_OP_VOICE_STOP);
      pstSvc->u8VoiceState = (uint8)YW_WIN_VST_ASR;
      *pfEaten = TRUE;
      return S_OK;
    }
    if (VK_ESCAPE == wParam)
    {
      yw__tsf_send_voice_ctrl(pstSvc, (uint16)YW_OP_VOICE_CANCEL);
      yw__tsf_voice_clear(pstSvc);
      *pfEaten = TRUE;
      return S_OK;
    }
  }
  if (YW_WIN_LANG_EN == pstSvc->u8Lang) return S_OK;
  if (0 != yw__tsf_is_caps_lock_on())
  {
    if ((0 != pstSvc->bHasPreedit) && (wParam >= (WPARAM)'A') && (wParam <= (WPARAM)'Z'))
    {
      yw_shell_p1_mod_resp_st stMr;
      char acCombined[300];
      size_t uLen = 0u;
      char cCh = (0u != (u32Mods & YW_WIN_MOD_SHIFT)) ? (char)((uint32)wParam + 32u)
                                                      : (char)(uint32)wParam;

      memset(&stMr, 0, sizeof(stMr));
      uReqLen = yw_shell_p1_enc_mod_event(au8Req, sizeof(au8Req), pstSvc->u64SessionID,
                                          YW_WIN_MODK_CAPSLOCK, YW_WIN_MODA_DOWN, GetTickCount64());
      if ((DM_PLUG_OK == yw__tsf_ipc_call(pstSvc, (uint16)YW_OP_IME_MOD_EVENT, au8Req, uReqLen,
                                          au8Resp, sizeof(au8Resp), &uRespLen, &i32St)) &&
          (0 == i32St))
      {
        (void)yw_shell_p1_decode_mod_resp(au8Resp, uRespLen, &stMr);
      }
      uLen = strlen(stMr.acCommit);
      if (uLen >= (sizeof(acCombined) - 2u))
      {
        uLen = sizeof(acCombined) - 2u;
      }
      if (uLen > 0u)
      {
        memcpy(acCombined, stMr.acCommit, uLen);
      }
      acCombined[uLen] = cCh;
      acCombined[uLen + 1u] = '\0';
      yw_tsf_request_edit(pstSvc, pic, YW_EDIT_UPDATE_COMP, acCombined, "", 0u);
      pstSvc->bHasPreedit = 0;
      pstSvc->acLastPreedit[0] = '\0';
      if (NULL != pstSvc->pstCandWnd)
      {
        yw_win_cand_wnd_hide(pstSvc->pstCandWnd);
      }
      *pfEaten = TRUE;
      return S_OK;
    }
    *pfEaten = FALSE;
    return S_OK;
  }
  if (0 == yw_win_vk_to_proto_key((uint32)wParam, u32Mods, &u32ProtoKey))
  {
    return S_OK;
  }

  uReqLen = yw_shell_p1_enc_key_event(au8Req, sizeof(au8Req), pstSvc->u64SessionID, u32ProtoKey,
                                      u32Mods, 0u, 0u);
  iRc = yw__tsf_ipc_call(pstSvc, (uint16)YW_OP_IME_KEY_EVENT, au8Req, uReqLen, au8Resp,
                         sizeof(au8Resp), &uRespLen, &i32St);
  if (DM_PLUG_OK != iRc)
  {
    if (NULL != pstSvc->pstCandWnd)
    {
      yw_win_cand_wnd_hide(pstSvc->pstCandWnd);
    }
    *pfEaten = FALSE;
    return S_OK;
  }
  if ((0 == i32St) || (YW_ERR_PINYIN_LIMIT == i32St))
  {
    yw_shell_p1_cand_page_st stPage;
    if (0 == yw_shell_p1_decode_cand_page(au8Resp, uRespLen, &stPage))
    {
      if ((0u != stPage.u8Lang) && (stPage.u8Lang != pstSvc->u8Lang))
      {
        yw__tsf_set_lang_local(pstSvc, stPage.u8Lang);
      }
      *pfEaten = (0u != stPage.u8Handled) ? TRUE : FALSE;
      yw__tsf_apply_cand_page(pstSvc, pic, &stPage);
    }
  }
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE yw__ks_key_up(ITfKeyEventSink *pThis, ITfContext *pic,
                                               WPARAM wParam, LPARAM lParam, BOOL *pfEaten)
{
  (void)pThis; (void)pic; (void)wParam; (void)lParam;
  if (NULL == pfEaten) return E_INVALIDARG;
  *pfEaten = FALSE;
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE yw__ks_preserved_key(ITfKeyEventSink *pThis, ITfContext *pic,
                                                      REFGUID rguid, BOOL *pfEaten)
{
  (void)pThis; (void)pic; (void)rguid;
  if (NULL != pfEaten) *pfEaten = FALSE;
  return S_OK;
}

static CONST_VTBL ITfKeyEventSinkVtbl g_stKeySinkVtbl = {
    yw__ks_qi,          yw__ks_addref,   yw__ks_release, yw__ks_on_set_focus,  yw__ks_test_key_down,
    yw__ks_test_key_up, yw__ks_key_down, yw__ks_key_up,  yw__ks_preserved_key,
};

/* ==================== ITfThreadMgrEventSink ==================== */

static HRESULT STDMETHODCALLTYPE yw__tm_qi(ITfThreadMgrEventSink *pThis, REFIID riid, void **ppv)
{ return yw_tsf_qi_impl(YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stTmSink), riid, ppv); }

static ULONG STDMETHODCALLTYPE yw__tm_addref(ITfThreadMgrEventSink *pThis)
{ return yw_tsf_addref_impl(YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stTmSink)); }

static ULONG STDMETHODCALLTYPE yw__tm_release(ITfThreadMgrEventSink *pThis)
{ return yw_tsf_release_impl(YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stTmSink)); }

static HRESULT STDMETHODCALLTYPE yw__tm_init_dim(ITfThreadMgrEventSink *pThis, ITfDocumentMgr *pdim)
{ (void)pThis; (void)pdim; return S_OK; }

static HRESULT STDMETHODCALLTYPE yw__tm_uninit_dim(ITfThreadMgrEventSink *pThis, ITfDocumentMgr *pdim)
{ (void)pThis; (void)pdim; return S_OK; }

static HRESULT STDMETHODCALLTYPE yw__tm_on_set_focus(ITfThreadMgrEventSink *pThis,
                                                     ITfDocumentMgr *pdimFocus,
                                                     ITfDocumentMgr *pdimPrevFocus)
{
  yw_tsf_svc_st *pstSvc = YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stTmSink);
  ITfContext *pNewCtx = NULL;
  ITfContext *pPrevCtx = NULL;

  if ((NULL != pdimFocus) && SUCCEEDED(ITfDocumentMgr_GetTop(pdimFocus, &pNewCtx)))
  {
    /* pNewCtx now owns ref from GetTop if non-NULL */
  }
  if ((NULL != pNewCtx) && (pNewCtx == pstSvc->pFocusedCtx))
  {
    (void)ITfContext_Release(pNewCtx);
    yw__tsf_sync_live_field_state(pstSvc, pstSvc->pFocusedCtx, 0);
    return S_OK;
  }

  yw_win_pipe_disarm_wait(&pstSvc->stPipe);
  pstSvc->bShiftDown = 0;
  pstSvc->bLastKeyWasDigit = 0;
  yw__tsf_voice_clear(pstSvc);

  if (NULL != pstSvc->pFocusedCtx)
  {
    yw__tsf_flush_preedit_on_blur(pstSvc, pstSvc->pFocusedCtx);
    (void)ITfContext_Release(pstSvc->pFocusedCtx);
    pstSvc->pFocusedCtx = NULL;
  }
  else
  {
    if ((NULL != pdimPrevFocus) && SUCCEEDED(ITfDocumentMgr_GetTop(pdimPrevFocus, &pPrevCtx)) &&
        (NULL != pPrevCtx))
    {
      yw__tsf_flush_preedit_on_blur(pstSvc, pPrevCtx);
      (void)ITfContext_Release(pPrevCtx);
      pPrevCtx = NULL;
    }
    else
    {
      yw__tsf_flush_preedit_on_blur(pstSvc, NULL);
    }
  }

  if (NULL != pNewCtx)
  {
    pstSvc->pFocusedCtx = pNewCtx;
    pstSvc->bSecureField = yw__tsf_detect_password(pstSvc);
    pstSvc->bImeDisabled = yw__tsf_detect_ime_disabled(pstSvc, pNewCtx);
    pstSvc->bFocused = (0 == pstSvc->bImeDisabled) ? 1 : 0;
    (void)yw__tsf_try_recover_ipc(pstSvc, 0);
    yw__tsf_send_focus(pstSvc, ((0 != pstSvc->bFocused) || (0 != pstSvc->bSecureField)) ? 1u : 0u);
    yw__tsf_arm_if_focused(pstSvc);
  }
  else
  {
    pstSvc->bFocused = 0;
    pstSvc->bSecureField = 0;
    pstSvc->bImeDisabled = 0;
    yw__tsf_send_focus(pstSvc, 0u);
  }
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE yw__tm_push_ctx(ITfThreadMgrEventSink *pThis, ITfContext *pic)
{ (void)pThis; (void)pic; return S_OK; }

static int yw__tsf_comp_belongs_to_ctx(dm_in ITfComposition *pComp, dm_in ITfContext *pCtx)
{
  ITfRange *pRange = NULL;
  ITfContext *pOwnerCtx = NULL;
  int bMatch = 0;

  if ((NULL == pComp) || (NULL == pCtx))
  {
    return 0;
  }
  if (SUCCEEDED(ITfComposition_GetRange(pComp, &pRange)) && (NULL != pRange))
  {
    if (SUCCEEDED(ITfRange_GetContext(pRange, &pOwnerCtx)) && (NULL != pOwnerCtx))
    {
      if (pOwnerCtx == pCtx)
      {
        bMatch = 1;
      }
      else
      {
        IUnknown *pUnkA = NULL;
        IUnknown *pUnkB = NULL;
        if (SUCCEEDED(ITfContext_QueryInterface(pOwnerCtx, &IID_IUnknown, (void **)&pUnkA)) &&
            (NULL != pUnkA))
        {
          if (SUCCEEDED(ITfContext_QueryInterface(pCtx, &IID_IUnknown, (void **)&pUnkB)) &&
              (NULL != pUnkB))
          {
            bMatch = (pUnkA == pUnkB) ? 1 : 0;
            (void)IUnknown_Release(pUnkB);
          }
          (void)IUnknown_Release(pUnkA);
        }
      }
      (void)ITfContext_Release(pOwnerCtx);
    }
    (void)ITfRange_Release(pRange);
  }
  return bMatch;
}

static HRESULT STDMETHODCALLTYPE yw__tm_pop_ctx(ITfThreadMgrEventSink *pThis, ITfContext *pic)
{
  yw_tsf_svc_st *pstSvc = YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stTmSink);
  int bCompOwned = 0;
  yw_win_tsf_pop_act_et eAct = YW_WIN_TSF_POP_IGNORE;

  if (NULL == pic)
  {
    return S_OK;
  }
  if ((NULL == pstSvc->pFocusedCtx) && (NULL != pstSvc->pComposition))
  {
    bCompOwned = yw__tsf_comp_belongs_to_ctx(pstSvc->pComposition, pic);
  }
  eAct = yw_win_tsf_pop_ctx_decide(pic, pstSvc->pFocusedCtx, bCompOwned);
  if (YW_WIN_TSF_POP_FLUSH_AND_BLUR == eAct)
  {
    yw__tsf_flush_preedit_on_blur(pstSvc, pic);
    yw_win_pipe_disarm_wait(&pstSvc->stPipe);
    (void)ITfContext_Release(pstSvc->pFocusedCtx);
    pstSvc->pFocusedCtx = NULL;
    pstSvc->bFocused = 0;
    pstSvc->bSecureField = 0;
    pstSvc->bImeDisabled = 0;
    pstSvc->bShiftDown = 0;
    pstSvc->bLastKeyWasDigit = 0;
    yw__tsf_voice_clear(pstSvc);
    yw__tsf_send_focus(pstSvc, 0u);
  }
  else if (YW_WIN_TSF_POP_FLUSH_ORPHAN == eAct)
  {
    yw__tsf_flush_preedit_on_blur(pstSvc, pic);
  }
  return S_OK;
}

static CONST_VTBL ITfThreadMgrEventSinkVtbl g_stTmSinkVtbl = {
    yw__tm_qi,         yw__tm_addref,       yw__tm_release,  yw__tm_init_dim,
    yw__tm_uninit_dim, yw__tm_on_set_focus, yw__tm_push_ctx, yw__tm_pop_ctx,
};

/* ==================== ITfThreadFocusSink ==================== */

static HRESULT STDMETHODCALLTYPE yw__tf_qi(ITfThreadFocusSink *pThis, REFIID riid, void **ppv)
{ return yw_tsf_qi_impl(YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stTfSink), riid, ppv); }

static ULONG STDMETHODCALLTYPE yw__tf_addref(ITfThreadFocusSink *pThis)
{ return yw_tsf_addref_impl(YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stTfSink)); }

static ULONG STDMETHODCALLTYPE yw__tf_release(ITfThreadFocusSink *pThis)
{ return yw_tsf_release_impl(YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stTfSink)); }

static HRESULT STDMETHODCALLTYPE yw__tf_on_set_thread_focus(ITfThreadFocusSink *pThis)
{
  yw_tsf_svc_st *pstSvc = YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stTfSink);
  (void)yw__tsf_try_recover_ipc(pstSvc, 0);
  yw__tsf_refresh_focused_ctx(pstSvc, 1);
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE yw__tf_on_kill_thread_focus(ITfThreadFocusSink *pThis)
{
  yw_tsf_svc_st *pstSvc = YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stTfSink);
  pstSvc->bFocused = 0;
  pstSvc->bSecureField = 0;
  pstSvc->bImeDisabled = 0;
  pstSvc->bShiftDown = 0;
  pstSvc->bLastKeyWasDigit = 0;
  yw__tsf_voice_clear(pstSvc);
  yw_win_pipe_disarm_wait(&pstSvc->stPipe);
  yw__tsf_flush_preedit_on_blur(pstSvc, pstSvc->pFocusedCtx);
  yw__tsf_send_focus(pstSvc, 0u);
  return S_OK;
}

static CONST_VTBL ITfThreadFocusSinkVtbl g_stTfSinkVtbl = {
    yw__tf_qi, yw__tf_addref, yw__tf_release, yw__tf_on_set_thread_focus,
    yw__tf_on_kill_thread_focus,
};

/* ==================== ITfCompositionSink ==================== */

static HRESULT STDMETHODCALLTYPE yw__cs_qi(ITfCompositionSink *pThis, REFIID riid, void **ppv)
{ return yw_tsf_qi_impl(YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stCompSink), riid, ppv); }

static ULONG STDMETHODCALLTYPE yw__cs_addref(ITfCompositionSink *pThis)
{ return yw_tsf_addref_impl(YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stCompSink)); }

static ULONG STDMETHODCALLTYPE yw__cs_release(ITfCompositionSink *pThis)
{ return yw_tsf_release_impl(YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stCompSink)); }

static HRESULT STDMETHODCALLTYPE yw__cs_terminated(ITfCompositionSink *pThis, TfEditCookie ecWrite,
                                                   ITfComposition *pComposition)
{
  yw_tsf_svc_st *pstSvc = YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stCompSink);
  (void)ecWrite;
  if (pstSvc->pComposition == pComposition)
  {
    (void)ITfComposition_Release(pstSvc->pComposition);
    pstSvc->pComposition = NULL;
    pstSvc->bHasPreedit = 0;
    pstSvc->acLastPreedit[0] = '\0';
    pstSvc->bLastKeyWasDigit = 0;
    if (NULL != pstSvc->pstCandWnd) yw_win_cand_wnd_hide(pstSvc->pstCandWnd);
  }
  return S_OK;
}

static CONST_VTBL ITfCompositionSinkVtbl g_stCompSinkVtbl = {
    yw__cs_qi, yw__cs_addref, yw__cs_release, yw__cs_terminated,
};

/* ==================== IClassFactory & DLL 标准入口 ==================== */

static HRESULT STDMETHODCALLTYPE yw__cf_qi(IClassFactory *pThis, REFIID riid, void **ppv)
{
  if (NULL == ppv) return E_INVALIDARG;
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IClassFactory))
  {
    *ppv = pThis;
    (void)InterlockedIncrement(&g_lTsfDllRef);
    return S_OK;
  }
  *ppv = NULL;
  return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE yw__cf_addref(IClassFactory *pThis)
{ (void)pThis; return (ULONG)InterlockedIncrement(&g_lTsfDllRef); }

static ULONG STDMETHODCALLTYPE yw__cf_release(IClassFactory *pThis)
{ (void)pThis; return (ULONG)InterlockedDecrement(&g_lTsfDllRef); }

static HRESULT STDMETHODCALLTYPE yw__cf_create(IClassFactory *pThis, IUnknown *pOuter, REFIID riid,
                                               void **ppv)
{
  yw_tsf_svc_st *pstSvc = NULL;
  HRESULT hr = S_OK;
  (void)pThis;
  if (NULL == ppv) return E_INVALIDARG;
  *ppv = NULL;
  if (NULL != pOuter) return CLASS_E_NOAGGREGATION;
  pstSvc = (yw_tsf_svc_st *)calloc(1u, sizeof(*pstSvc));
  if (NULL == pstSvc) return E_OUTOFMEMORY;
  pstSvc->stTip.lpVtbl = &g_stTipVtbl;
  pstSvc->stKeySink.lpVtbl = &g_stKeySinkVtbl;
  pstSvc->stTmSink.lpVtbl = &g_stTmSinkVtbl;
  pstSvc->stTfSink.lpVtbl = &g_stTfSinkVtbl;
  pstSvc->stCompSink.lpVtbl = &g_stCompSinkVtbl;
  pstSvc->stDispAttrProv.lpVtbl = &g_stYwDispAttrProvVtbl;
  pstSvc->lRef = 1;
  pstSvc->dwTmSinkCookie = TF_INVALID_COOKIE;
  pstSvc->dwTfSinkCookie = TF_INVALID_COOKIE;
  pstSvc->uInputAttrAtom = TF_INVALID_GUIDATOM;
  pstSvc->stPipe.hPipe = INVALID_HANDLE_VALUE;
  pstSvc->u8Lang = YW_WIN_LANG_ZH;
  (void)InterlockedIncrement(&g_lTsfDllRef);
  hr = yw_tsf_qi_impl(pstSvc, riid, ppv);
  (void)yw_tsf_release_impl(pstSvc);
  return hr;
}

static HRESULT STDMETHODCALLTYPE yw__cf_lock(IClassFactory *pThis, BOOL fLock)
{
  (void)pThis;
  if (FALSE != fLock) (void)InterlockedIncrement(&g_lTsfDllRef);
  else (void)InterlockedDecrement(&g_lTsfDllRef);
  return S_OK;
}

static CONST_VTBL IClassFactoryVtbl g_stClassFactoryVtbl = {
    yw__cf_qi, yw__cf_addref, yw__cf_release, yw__cf_create, yw__cf_lock,
};
static IClassFactory g_stClassFactory = {&g_stClassFactoryVtbl};

BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD dwReason, LPVOID pvReserved)
{
  (void)pvReserved;
  if (DLL_PROCESS_ATTACH == dwReason)
  {
    g_hTsfInst = hInstance;
    (void)DisableThreadLibraryCalls(hInstance);
  }
  return TRUE;
}

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID *ppv)
{
  if (NULL == ppv) return E_INVALIDARG;
  *ppv = NULL;
  if (!IsEqualCLSID(rclsid, &YW_CLSID_TEXT_SERVICE)) return CLASS_E_CLASSNOTAVAILABLE;
  return g_stClassFactory.lpVtbl->QueryInterface(&g_stClassFactory, riid, ppv);
}

STDAPI DllCanUnloadNow(void)
{ return (0 == g_lTsfDllRef) ? S_OK : S_FALSE; }
