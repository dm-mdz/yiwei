/**
 ******************************************************************************
 * @file    yw_linux_ipc.c
 * @brief   Linux 外壳非阻塞 UDS 0600 传输层与 yw_shell_ipc/yw_shell_p1 直接透传实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_linux_ipc.h"
#include "yw_shell_uds_posix.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define YW_LNX_PANEL_TIMEOUT_MS 500u
#define YW_LNX_AUDIO_DEV_RESP_CAP 8192u

struct yw_linux_ipc
{
  char acEndpoint[512];
  uint8_t u8ClientRole;
  yw_shell_uds_posix_st stUds;
  int bUseFakeClock;
  uint64_t u64FakeNowMs;
  yw_shell_ipc_t *pstIpc;
  yw_linux_ipc_cbs_st stCbs;
};

/* ==================== 公共工具与 X11 键码映射 ==================== */

uint64_t yw_linux_mono_ms(void)
{
  return (uint64_t)yw_shell_uds_mono_ms();
}

static int yw_lnx__default_ipc_endpoint(dm_out char *pcOut, dm_in size_t uCap)
{
  const char *pcXdg = NULL;
  const char *pcHome = NULL;
  int iWr = 0;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return DM_PLUG_ERR_ARG;
  }
  pcXdg = getenv("XDG_DATA_HOME");
  pcHome = getenv("HOME");
  if ((NULL != pcXdg) && ('\0' != pcXdg[0]))
  {
    iWr = snprintf(pcOut, uCap, "%s/yiwei/yiwei.sock", pcXdg);
  }
  else if ((NULL != pcHome) && ('\0' != pcHome[0]))
  {
    iWr = snprintf(pcOut, uCap, "%s/.local/share/yiwei/yiwei.sock", pcHome);
  }
  else
  {
    iWr = snprintf(pcOut, uCap, "/tmp/yiwei.sock");
  }
  if ((iWr <= 0) || ((size_t)iWr >= uCap))
  {
    pcOut[0] = '\0';
    return DM_PLUG_ERR_ARG;
  }
  return DM_PLUG_OK;
}

uint16_t yw_linux_x11_keysym_to_hotkey_code(dm_in uint32_t u32Keysym)
{
  /* X11 XK_F1 (0xFFBE) .. XK_F24 (0xFFD5) 连续映射到 YW_SHELL_KEY_F1..F24 */
  if ((u32Keysym >= 0xFFBEu) && (u32Keysym <= 0xFFD5u))
  {
    return (uint16_t)(YW_SHELL_KEY_F1 + (u32Keysym - 0xFFBEu));
  }
  switch (u32Keysym)
  {
  case 0xFFE9u: /* XK_Alt_L */
    return YW_SHELL_KEY_LALT;
  case 0xFFEAu: /* XK_Alt_R */
    return YW_SHELL_KEY_RALT;
  case 0xFFE3u: /* XK_Control_L */
    return YW_SHELL_KEY_LCTRL;
  case 0xFFE4u: /* XK_Control_R */
    return YW_SHELL_KEY_RCTRL;
  case 0xFFEBu: /* XK_Super_L */
    return YW_SHELL_KEY_LMETA;
  case 0xFFECu: /* XK_Super_R */
    return YW_SHELL_KEY_RMETA;
  case 0x0020u: /* XK_space */
    return YW_SHELL_KEY_SPACE;
  default:
    if ((u32Keysym >= 0x21u) && (u32Keysym <= 0x7Eu))
    {
      uint16_t u16Ch = (uint16_t)u32Keysym;
      if ((u16Ch >= 'a') && (u16Ch <= 'z'))
      {
        u16Ch = (uint16_t)(u16Ch - 'a' + 'A');
      }
      return u16Ch;
    }
    return 0u;
  }
}

/* ==================== POSIX 非阻塞 UDS I/O 适配回调 ==================== */

static uint64 yw_lnx__uds_clock_ms(dm_io void *pvUser)
{
  yw_linux_ipc_t *pstCli = (yw_linux_ipc_t *)pvUser;
  if ((NULL != pstCli) && (0 != pstCli->bUseFakeClock))
  {
    return pstCli->u64FakeNowMs;
  }
  return yw_shell_uds_mono_ms();
}

static void yw_lnx__uds_on_fd(dm_io void *pvUser, dm_in int iFd)
{
  yw_linux_ipc_t *pstCli = (yw_linux_ipc_t *)pvUser;
  if ((NULL != pstCli) && (NULL != pstCli->stCbs.pfOnFdChanged))
  {
    pstCli->stCbs.pfOnFdChanged(pstCli->stCbs.pvUser, iFd);
  }
}

/* ==================== P1 原生快照解码与通知直接派发 ==================== */

static void yw_lnx__decode_snapshot(dm_in const uint8 *pu8Buf, dm_in size_t uLen,
                                    dm_out yw_shell_p1_snapshot_st *pstSnap)
{
  memset(pstSnap, 0, sizeof(*pstSnap));
  pstSnap->u8Lang = (uint8)YW_LNX_LANG_ZH;
  pstSnap->u8DictKind = (uint8)YW_LNX_DICT_COMPACT;
  pstSnap->u8VoiceEnabled = 1u;
  pstSnap->u16IdleMin = 5u;
  yw_shell_hotkey_init_default(&pstSnap->stHotkey);
  (void)yw_shell_p1_decode_snapshot(pu8Buf, uLen, pstSnap);
}

static void yw_lnx__on_notify(dm_io void *pvUser, dm_in const dm_plug_notify_st *pstNote)
{
  yw_linux_ipc_t *pstCli = (yw_linux_ipc_t *)pvUser;

  if ((NULL == pstCli) || (NULL == pstNote))
  {
    return;
  }

  if ((YW_TOPIC_IME_LANG_CHANGED == pstNote->u16TopicID) && (NULL != pstCli->stCbs.pfOnLangChanged))
  {
    yw_shell_p1_lang_ev_st stEv;
    (void)yw_shell_p1_decode_lang_ev(pstNote->pu8Data, pstNote->uLen, &stEv);
    pstCli->stCbs.pfOnLangChanged(pstCli->stCbs.pvUser, stEv.u8Lang, stEv.u64StateSeq,
                                  stEv.u8ShowCapsule, stEv.u64SessionID);
    return;
  }

  if ((YW_TOPIC_VOICE_STATE == pstNote->u16TopicID) && (NULL != pstCli->stCbs.pfOnVoiceEvent))
  {
    yw_shell_p1_voice_ev_st *pstEv = (yw_shell_p1_voice_ev_st *)calloc(1u, sizeof(*pstEv));
    if (NULL != pstEv)
    {
      (void)yw_shell_p1_decode_voice_ev(pstNote->pu8Data, pstNote->uLen, pstEv);
      pstCli->stCbs.pfOnVoiceEvent(pstCli->stCbs.pvUser, pstEv);
      free(pstEv);
    }
    return;
  }

  if (((YW_TOPIC_MODEL_PROGRESS == pstNote->u16TopicID) ||
       (YW_TOPIC_MODEL_STATE == pstNote->u16TopicID)) &&
      (NULL != pstCli->stCbs.pfOnModelUpdate))
  {
    yw_shell_p1_model_item_st stM;
    (void)yw_shell_p1_decode_model_ev(pstNote->pu8Data, pstNote->uLen, &stM);
    pstCli->stCbs.pfOnModelUpdate(pstCli->stCbs.pvUser, &stM);
    return;
  }

  if ((YW_TOPIC_UPDATER_STATE == pstNote->u16TopicID) && (NULL != pstCli->stCbs.pfOnUpdaterUpdate))
  {
    yw_shell_p1_updater_info_st stU;
    (void)yw_shell_p1_decode_updater_info(pstNote->pu8Data, pstNote->uLen, &stU);
    pstCli->stCbs.pfOnUpdaterUpdate(pstCli->stCbs.pvUser, &stU);
    return;
  }

  if ((YW_TOPIC_CONFIG_CHANGED == pstNote->u16TopicID) && (NULL != pstCli->stCbs.pfOnConfigChanged))
  {
    yw_shell_p1_snapshot_st stSnap;
    yw_lnx__decode_snapshot(pstNote->pu8Data, pstNote->uLen, &stSnap);
    pstCli->stCbs.pfOnConfigChanged(pstCli->stCbs.pvUser, &stSnap);
    return;
  }

  if ((YW_TOPIC_HOTWORD_CHANGED == pstNote->u16TopicID) &&
      (NULL != pstCli->stCbs.pfOnHotwordChanged))
  {
    yw_shell_p1_hotword_ev_st stEv;
    (void)yw_shell_p1_decode_hotword_ev(pstNote->pu8Data, pstNote->uLen, &stEv);
    pstCli->stCbs.pfOnHotwordChanged(pstCli->stCbs.pvUser, stEv.u32Ver, stEv.u32ManualCnt,
                                     stEv.u32AutoCnt);
    return;
  }

  if ((YW_TOPIC_DICT_MODE_CHANGED == pstNote->u16TopicID) &&
      (NULL != pstCli->stCbs.pfOnDictChanged))
  {
    yw_shell_p1_dict_ev_st stEv;
    (void)yw_shell_p1_decode_dict_ev(pstNote->pu8Data, pstNote->uLen, &stEv);
    pstCli->stCbs.pfOnDictChanged(pstCli->stCbs.pvUser, stEv.u8DictKind, stEv.u8InMaint,
                                  stEv.u32VocabApprox);
    return;
  }

  if ((YW_TOPIC_P2_STATE == pstNote->u16TopicID) && (NULL != pstCli->stCbs.pfOnP2State))
  {
    yw_shell_p2_state_ev_st stEv;
    (void)yw_shell_p2_decode_state_ev(pstNote->pu8Data, pstNote->uLen, &stEv);
    pstCli->stCbs.pfOnP2State(pstCli->stCbs.pvUser, &stEv);
    return;
  }

  if ((YW_TOPIC_SHARE_EVENT == pstNote->u16TopicID) && (NULL != pstCli->stCbs.pfOnShareEvent))
  {
    yw_shell_share_ev_st stEv;
    (void)yw_shell_p2_decode_share_ev(pstNote->pu8Data, pstNote->uLen, &stEv);
    pstCli->stCbs.pfOnShareEvent(pstCli->stCbs.pvUser, &stEv);
    return;
  }

  if ((YW_TOPIC_SHARE_XFER == pstNote->u16TopicID) && (NULL != pstCli->stCbs.pfOnShareXfer))
  {
    yw_shell_share_xfer_ev_st stEv;
    (void)yw_shell_p2_decode_share_xfer(pstNote->pu8Data, pstNote->uLen, &stEv);
    pstCli->stCbs.pfOnShareXfer(pstCli->stCbs.pvUser, &stEv);
  }
}

/* ==================== 对外 API 实现 ==================== */

yw_linux_ipc_t *yw_linux_ipc_create(dm_in const yw_linux_ipc_opt_st *pstOpt)
{
  yw_linux_ipc_t *pstCli = NULL;
  yw_shell_io_ops_st stOps;
  yw_shell_ipc_opt_st stIpcOpt;

  if (NULL == pstOpt)
  {
    return NULL;
  }
  pstCli = (yw_linux_ipc_t *)calloc(1u, sizeof(*pstCli));
  if (NULL == pstCli)
  {
    return NULL;
  }
  yw_shell_uds_posix_init(&pstCli->stUds, pstCli);
  pstCli->stUds.u8CheckOwnerMode0600 = 1u;
  pstCli->stUds.pfOnFdChanged = yw_lnx__uds_on_fd;
  pstCli->stUds.pfClockMs = yw_lnx__uds_clock_ms;
  pstCli->stCbs = pstOpt->stCbs;

  if ((NULL != pstOpt->pcEndpoint) && ('\0' != pstOpt->pcEndpoint[0]))
  {
    int iWr = snprintf(pstCli->acEndpoint, sizeof(pstCli->acEndpoint), "%s", pstOpt->pcEndpoint);
    if ((iWr <= 0) || ((size_t)iWr >= sizeof(pstCli->acEndpoint)))
    {
      free(pstCli);
      return NULL;
    }
  }
  else if (DM_PLUG_OK !=
           yw_lnx__default_ipc_endpoint(pstCli->acEndpoint, sizeof(pstCli->acEndpoint)))
  {
    free(pstCli);
    return NULL;
  }

  yw_shell_uds_posix_fill_ops(&pstCli->stUds, &stOps);

  memset(&stIpcOpt, 0, sizeof(stIpcOpt));
  stIpcOpt.pcEndpoint = pstCli->acEndpoint;
  stIpcOpt.u8ClientOs = (uint8_t)YW_CLIENT_OS_LINUX;
  pstCli->u8ClientRole =
      (0u != pstOpt->u8ClientRole) ? pstOpt->u8ClientRole : (uint8_t)YW_CLIENT_ROLE_IME_SHELL;
  stIpcOpt.u8ClientRole = pstCli->u8ClientRole;
  stIpcOpt.pstIo = &stOps;
  stIpcOpt.pfOnNotify = yw_lnx__on_notify;
  stIpcOpt.pvNotifyUser = pstCli;

  pstCli->pstIpc = yw_shell_ipc_create(&stIpcOpt);
  if (NULL == pstCli->pstIpc)
  {
    free(pstCli);
    return NULL;
  }
  return pstCli;
}

void yw_linux_ipc_destroy(dm_io yw_linux_ipc_t *pstCli)
{
  if (NULL == pstCli)
  {
    return;
  }
  if (NULL != pstCli->pstIpc)
  {
    yw_shell_ipc_destroy(pstCli->pstIpc);
    pstCli->pstIpc = NULL;
  }
  free(pstCli);
}

int yw_linux_ipc_fd(dm_in const yw_linux_ipc_t *pstCli)
{
  return (NULL != pstCli) ? pstCli->stUds.iFd : -1;
}

yw_shell_ipc_state_et yw_linux_ipc_state(dm_in const yw_linux_ipc_t *pstCli)
{
  return (NULL != pstCli) ? yw_shell_ipc_state_get(pstCli->pstIpc) : YW_IPC_ST_DISCONNECTED;
}

yw_shell_ipc_t *yw_linux_ipc_raw(dm_io yw_linux_ipc_t *pstCli)
{
  return (NULL != pstCli) ? pstCli->pstIpc : NULL;
}

int yw_linux_ipc_pump_notify(dm_io yw_linux_ipc_t *pstCli)
{
  if (NULL == pstCli)
  {
    return DM_PLUG_ERR_ARG;
  }
  return yw_shell_ipc_pump_notify(pstCli->pstIpc);
}

void yw_linux_ipc_set_fake_clock(dm_io yw_linux_ipc_t *pstCli, dm_in int bEnable,
                                 dm_in uint64_t u64NowMs)
{
  if (NULL != pstCli)
  {
    pstCli->bUseFakeClock = (0 != bEnable) ? 1 : 0;
    pstCli->u64FakeNowMs = u64NowMs;
  }
}

static int yw_lnx__call_resp(dm_io yw_linux_ipc_t *pstCli, dm_in uint16_t u16OpId,
                             dm_in const uint8_t *pu8Req, dm_in size_t uReqLen,
                             dm_out uint8_t *pu8Resp, dm_in size_t uRespCap,
                             dm_io yw_shell_rpc_io_st *pstRpcOut)
{
  if (NULL == pstCli)
  {
    return DM_PLUG_ERR_ARG;
  }
  pstRpcOut->u16OpID = u16OpId;
  pstRpcOut->pu8Req = pu8Req;
  pstRpcOut->uReqLen = uReqLen;
  pstRpcOut->pu8RespBuf = pu8Resp;
  pstRpcOut->uRespCap = uRespCap;
  return yw_shell_ipc_call(pstCli->pstIpc, pstRpcOut);
}

int yw_linux_ipc_sync_snapshot(dm_io yw_linux_ipc_t *pstCli, dm_in uint64_t u64Sid,
                               dm_in uint32_t u32TimeoutMs,
                               dm_out yw_shell_p1_snapshot_st *pstSnap)
{
  uint8_t au8Req[64];
  uint8_t au8Resp[4096];
  yw_shell_rpc_io_st stRpc;
  size_t uReqLen = 0u;
  int iRc = DM_PLUG_OK;

  if (NULL == pstCli)
  {
    return DM_PLUG_ERR_ARG;
  }
  memset(&stRpc, 0, sizeof(stRpc));
  stRpc.u32TimeoutMs = u32TimeoutMs;
  uReqLen = yw_shell_p1_enc_sync_snapshot(au8Req, sizeof(au8Req), (uint8_t)YW_CLIENT_OS_LINUX,
                                          pstCli->u8ClientRole, u64Sid);
  iRc = yw_lnx__call_resp(pstCli, YW_OP_IME_SYNC_SNAPSHOT, au8Req, uReqLen, au8Resp,
                          sizeof(au8Resp), &stRpc);
  if ((DM_PLUG_OK == iRc) && (0 == stRpc.i32RespStatus) && (NULL != pstSnap))
  {
    yw_lnx__decode_snapshot(au8Resp, stRpc.uRespLen, pstSnap);
  }
  return (DM_PLUG_OK == iRc) ? stRpc.i32RespStatus : iRc;
}

int yw_linux_ipc_key_event(dm_io yw_linux_ipc_t *pstCli, dm_in uint64_t u64Sid,
                           dm_in uint32_t u32Keycode, dm_in uint32_t u32Mods, dm_in uint8_t u8Flags,
                           dm_out yw_shell_p1_cand_page_st *pstOut)
{
  uint8_t au8Req[128];
  uint8_t au8Resp[4096];
  yw_shell_rpc_io_st stRpc;
  size_t uReqLen = 0u;
  int iRc = DM_PLUG_OK;

  if (NULL != pstOut)
  {
    memset(pstOut, 0, sizeof(*pstOut));
  }
  memset(&stRpc, 0, sizeof(stRpc)); /* 强制默认 80ms Fail-Open 写+读共享超时 */
  uReqLen = yw_shell_p1_enc_key_event(au8Req, sizeof(au8Req), u64Sid, u32Keycode, u32Mods,
                                      (0u != (u8Flags & 1u)) ? 1u : 0u,
                                      (0u != (u8Flags & 2u)) ? 1u : 0u);
  iRc = yw_lnx__call_resp(pstCli, YW_OP_IME_KEY_EVENT, au8Req, uReqLen, au8Resp, sizeof(au8Resp),
                          &stRpc);
  if ((DM_PLUG_OK == iRc) && (NULL != pstOut))
  {
    (void)yw_shell_p1_decode_cand_page(au8Resp, stRpc.uRespLen, pstOut);
  }
  return (DM_PLUG_OK == iRc) ? stRpc.i32RespStatus : iRc;
}

int yw_linux_ipc_mod_event(dm_io yw_linux_ipc_t *pstCli, dm_in uint64_t u64Sid,
                           dm_in uint8_t u8ModKey, dm_in uint8_t u8ModAct, dm_in uint64_t u64MonoMs,
                           dm_out yw_shell_p1_mod_resp_st *pstOut)
{
  uint8_t au8Req[96];
  uint8_t au8Resp[1024];
  yw_shell_rpc_io_st stRpc;
  size_t uReqLen = 0u;
  int iRc = DM_PLUG_OK;

  if (NULL != pstOut)
  {
    memset(pstOut, 0, sizeof(*pstOut));
  }
  memset(&stRpc, 0, sizeof(stRpc));
  uReqLen = yw_shell_p1_enc_mod_event(au8Req, sizeof(au8Req), u64Sid, u8ModKey, u8ModAct, u64MonoMs);
  iRc = yw_lnx__call_resp(pstCli, YW_OP_IME_MOD_EVENT, au8Req, uReqLen, au8Resp, sizeof(au8Resp),
                          &stRpc);
  if ((DM_PLUG_OK == iRc) && (0 == stRpc.i32RespStatus) && (NULL != pstOut))
  {
    (void)yw_shell_p1_decode_mod_resp(au8Resp, stRpc.uRespLen, pstOut);
  }
  return (DM_PLUG_OK == iRc) ? stRpc.i32RespStatus : iRc;
}

int yw_linux_ipc_select_cand(dm_io yw_linux_ipc_t *pstCli, dm_in uint64_t u64Sid,
                             dm_in uint8_t u8Idx, dm_in uint32_t u32PageGen,
                             dm_out yw_shell_p1_cand_page_st *pstOut)
{
  uint8_t au8Req[64];
  uint8_t au8Resp[4096];
  yw_shell_rpc_io_st stRpc;
  size_t uReqLen = 0u;
  int iRc = DM_PLUG_OK;

  if (NULL != pstOut)
  {
    memset(pstOut, 0, sizeof(*pstOut));
  }
  memset(&stRpc, 0, sizeof(stRpc));
  uReqLen = yw_shell_p1_enc_select_cand(au8Req, sizeof(au8Req), u64Sid, u8Idx, u32PageGen);
  iRc = yw_lnx__call_resp(pstCli, YW_OP_IME_SELECT_CAND, au8Req, uReqLen, au8Resp, sizeof(au8Resp),
                          &stRpc);
  if ((DM_PLUG_OK == iRc) && (NULL != pstOut))
  {
    (void)yw_shell_p1_decode_cand_page(au8Resp, stRpc.uRespLen, pstOut);
  }
  return (DM_PLUG_OK == iRc) ? stRpc.i32RespStatus : iRc;
}

int yw_linux_ipc_focus_changed(dm_io yw_linux_ipc_t *pstCli, dm_in uint64_t u64Sid,
                               dm_in uint8_t bGain, dm_in uint8_t bSecure,
                               dm_out uint8_t *pu8LangOut)
{
  uint8_t au8Req[64];
  uint8_t au8Resp[256];
  yw_shell_rpc_io_st stRpc;
  size_t uReqLen = 0u;
  int iRc = DM_PLUG_OK;

  memset(&stRpc, 0, sizeof(stRpc));
  uReqLen = yw_shell_p1_enc_focus_changed(au8Req, sizeof(au8Req), u64Sid,
                                          (0u != bGain) ? 1u : 0u, (0u != bSecure) ? 1u : 0u);
  iRc = yw_lnx__call_resp(pstCli, YW_OP_IME_FOCUS_CHANGED, au8Req, uReqLen, au8Resp,
                          sizeof(au8Resp), &stRpc);
  if ((DM_PLUG_OK == iRc) && (0 == stRpc.i32RespStatus) && (NULL != pu8LangOut))
  {
    (void)yw_shell_p1_find_u8(au8Resp, stRpc.uRespLen, YW_T_LANG, pu8LangOut);
  }
  return (DM_PLUG_OK == iRc) ? stRpc.i32RespStatus : iRc;
}

static int yw_lnx__simple_call(dm_io yw_linux_ipc_t *pstCli, dm_in uint16_t u16OpId,
                               dm_in uint16_t u16SubOp, dm_in const uint8_t *pu8Req,
                               dm_in size_t uReqLen, dm_in uint32_t u32TimeoutMs)
{
  uint8_t au8Resp[256];
  yw_shell_rpc_io_st stRpc;
  int iRc = DM_PLUG_OK;

  if (NULL == pstCli)
  {
    return DM_PLUG_ERR_ARG;
  }
  memset(&stRpc, 0, sizeof(stRpc));
  stRpc.u16OpID = u16OpId;
  stRpc.u16SubOp = u16SubOp;
  stRpc.pu8Req = pu8Req;
  stRpc.uReqLen = uReqLen;
  stRpc.pu8RespBuf = au8Resp;
  stRpc.uRespCap = sizeof(au8Resp);
  stRpc.u32TimeoutMs = u32TimeoutMs;

  iRc = yw_shell_ipc_call(pstCli->pstIpc, &stRpc);
  return (DM_PLUG_OK == iRc) ? stRpc.i32RespStatus : iRc;
}

int yw_linux_ipc_set_lang(dm_io yw_linux_ipc_t *pstCli, dm_in uint64_t u64Sid, dm_in uint8_t u8Lang,
                          dm_in uint8_t bShowCapsule)
{
  uint8_t au8Req[64];
  size_t uLen = yw_shell_p1_enc_set_lang(au8Req, sizeof(au8Req), u64Sid, u8Lang,
                                         (0u != bShowCapsule) ? 1u : 0u);
  return yw_lnx__simple_call(pstCli, YW_OP_IME_SET_LANG, 0u, au8Req, uLen, 0u);
}

int yw_linux_ipc_voice_start_ctx(dm_io yw_linux_ipc_t *pstCli, dm_in uint64_t u64Sid,
                                 dm_in uint8_t u8TriggerMode, dm_in uint8_t bSecure,
                                 dm_in const char *const *ppcTerms, dm_in size_t uTermCnt,
                                 dm_out uint64_t *pu64UtterId)
{
  uint8_t au8Req[512];
  uint8_t au8Resp[256];
  yw_shell_rpc_io_st stRpc;
  size_t uReqLen = 0u;
  int iRc = DM_PLUG_OK;

  memset(&stRpc, 0, sizeof(stRpc));
  stRpc.u32TimeoutMs = YW_LNX_PANEL_TIMEOUT_MS;
  uReqLen = yw_shell_p1_enc_voice_start_ctx(au8Req, sizeof(au8Req), u64Sid, u8TriggerMode,
                                            (0u != bSecure) ? 1u : 0u, ppcTerms, uTermCnt);
  iRc = yw_lnx__call_resp(pstCli, YW_OP_VOICE_START, au8Req, uReqLen, au8Resp, sizeof(au8Resp),
                          &stRpc);
  if ((DM_PLUG_OK == iRc) && (0 == stRpc.i32RespStatus) && (NULL != pu64UtterId))
  {
    (void)yw_shell_p1_find_u64(au8Resp, stRpc.uRespLen, YW_T_UTTER_ID, pu64UtterId);
  }
  return (DM_PLUG_OK == iRc) ? stRpc.i32RespStatus : iRc;
}

int yw_linux_ipc_voice_stop_ex(dm_io yw_linux_ipc_t *pstCli, dm_in uint64_t u64Sid,
                               dm_in uint64_t u64UtterId, dm_out uint8_t *pu8StateOut)
{
  uint8_t au8Req[64];
  uint8_t au8Resp[128];
  yw_shell_rpc_io_st stRpc;
  size_t uReqLen = 0u;
  int iRc = DM_PLUG_OK;

  if (NULL != pu8StateOut)
  {
    *pu8StateOut = (uint8_t)YW_LNX_VST_IDLE;
  }
  memset(&stRpc, 0, sizeof(stRpc));
  stRpc.u32TimeoutMs = YW_LNX_PANEL_TIMEOUT_MS;
  uReqLen = yw_shell_p1_enc_voice_utter(au8Req, sizeof(au8Req), u64Sid, u64UtterId);
  iRc = yw_lnx__call_resp(pstCli, YW_OP_VOICE_STOP, au8Req, uReqLen, au8Resp, sizeof(au8Resp),
                          &stRpc);
  if ((DM_PLUG_OK == iRc) && (stRpc.uRespLen > 0u) && (NULL != pu8StateOut))
  {
    (void)yw_shell_p1_find_u8(au8Resp, stRpc.uRespLen, YW_T_VOICE_STATE, pu8StateOut);
  }
  return (DM_PLUG_OK == iRc) ? stRpc.i32RespStatus : iRc;
}

int yw_linux_ipc_voice_cancel(dm_io yw_linux_ipc_t *pstCli, dm_in uint64_t u64Sid,
                              dm_in uint64_t u64UtterId)
{
  uint8_t au8Req[64];
  size_t uLen = yw_shell_p1_enc_voice_utter(au8Req, sizeof(au8Req), u64Sid, u64UtterId);
  return yw_lnx__simple_call(pstCli, YW_OP_VOICE_CANCEL, 0u, au8Req, uLen, YW_LNX_PANEL_TIMEOUT_MS);
}

int yw_linux_ipc_model_action(dm_io yw_linux_ipc_t *pstCli, dm_in uint16_t u16OpId,
                              dm_in const char *pcModelId, dm_in uint8_t u8MirrorIdx)
{
  uint8_t au8Req[128];
  size_t uLen = 0u;

  if ((NULL == pstCli) || (NULL == pcModelId))
  {
    return DM_PLUG_ERR_ARG;
  }
  uLen = yw_shell_p1_enc_model_id(au8Req, sizeof(au8Req), pcModelId,
                                  (YW_OP_MODEL_DOWNLOAD == u16OpId) ? 1 : 0, u8MirrorIdx);
  return yw_lnx__simple_call(pstCli, u16OpId, 0u, au8Req, uLen, YW_LNX_PANEL_TIMEOUT_MS);
}

int yw_linux_ipc_updater_cmd(dm_io yw_linux_ipc_t *pstCli, dm_in uint16_t u16OpId,
                             dm_out yw_shell_p1_updater_info_st *pstOut)
{
  uint8_t au8Resp[4096];
  yw_shell_rpc_io_st stRpc;
  int iRc = DM_PLUG_OK;

  if (NULL != pstOut)
  {
    memset(pstOut, 0, sizeof(*pstOut));
  }
  memset(&stRpc, 0, sizeof(stRpc));
  stRpc.u32TimeoutMs = YW_LNX_PANEL_TIMEOUT_MS;
  iRc = yw_lnx__call_resp(pstCli, u16OpId, NULL, 0u, au8Resp, sizeof(au8Resp), &stRpc);
  if ((DM_PLUG_OK == iRc) && (0 == stRpc.i32RespStatus) && (NULL != pstOut))
  {
    (void)yw_shell_p1_decode_updater_info(au8Resp, stRpc.uRespLen, pstOut);
  }
  return (DM_PLUG_OK == iRc) ? stRpc.i32RespStatus : iRc;
}

/* ==================== Settings / Hotword / Audio 域 RPC ==================== */

int yw_linux_ipc_settings_u8(dm_io yw_linux_ipc_t *pstCli, dm_in uint16_t u16SubOp,
                             dm_in uint16_t u16Tag, dm_in uint8_t u8Val)
{
  uint8_t au8Req[32];
  size_t uLen = yw_shell_p1_enc_tlv_u8(au8Req, sizeof(au8Req), u16Tag, u8Val);
  return (0u == uLen) ? DM_PLUG_ERR_ARG
                      : yw_lnx__simple_call(pstCli, YW_OP_SETTINGS_UPDATE, u16SubOp, au8Req, uLen,
                                            YW_LNX_PANEL_TIMEOUT_MS);
}

int yw_linux_ipc_settings_u16(dm_io yw_linux_ipc_t *pstCli, dm_in uint16_t u16SubOp,
                              dm_in uint16_t u16Tag, dm_in uint16_t u16Val)
{
  uint8_t au8Req[32];
  size_t uLen = yw_shell_p1_enc_tlv_u16(au8Req, sizeof(au8Req), u16Tag, u16Val);
  return (0u == uLen) ? DM_PLUG_ERR_ARG
                      : yw_lnx__simple_call(pstCli, YW_OP_SETTINGS_UPDATE, u16SubOp, au8Req, uLen,
                                            YW_LNX_PANEL_TIMEOUT_MS);
}

int yw_linux_ipc_settings_str(dm_io yw_linux_ipc_t *pstCli, dm_in uint16_t u16SubOp,
                              dm_in uint16_t u16Tag, dm_in const char *pcVal)
{
  uint8_t au8Req[640];
  size_t uLen = yw_shell_p1_enc_tlv_str(au8Req, sizeof(au8Req), u16Tag, pcVal);
  return (0u == uLen) ? DM_PLUG_ERR_ARG
                      : yw_lnx__simple_call(pstCli, YW_OP_SETTINGS_UPDATE, u16SubOp, au8Req, uLen,
                                            YW_LNX_PANEL_TIMEOUT_MS);
}

int yw_linux_ipc_settings_hotkey(dm_io yw_linux_ipc_t *pstCli,
                                 dm_in const yw_shell_hotkey_st *pstHk)
{
  uint8_t au8Blob[YW_IPC_HOTKEY_BLOB_LEN];
  uint8_t au8Req[32];
  size_t uLen = 0u;
  int iRc = YW_ERR_OK;

  if ((NULL == pstCli) || (NULL == pstHk))
  {
    return DM_PLUG_ERR_ARG;
  }
  iRc = yw_shell_hotkey_encode(pstHk, au8Blob);
  if (YW_ERR_OK != iRc)
  {
    return iRc;
  }
  uLen = yw_shell_p1_enc_tlv_bytes(au8Req, sizeof(au8Req), YW_T_HOTKEY_BLOB, au8Blob,
                                   sizeof(au8Blob));
  return yw_lnx__simple_call(pstCli, YW_OP_SETTINGS_UPDATE, (uint16_t)YW_SUBOP_SETTINGS_HOTKEY,
                             au8Req, uLen, YW_LNX_PANEL_TIMEOUT_MS);
}

static int yw_lnx__heap_resp_call(dm_io yw_linux_ipc_t *pstCli, dm_in uint16_t u16OpId,
                                  dm_in size_t uRespCap, dm_out uint8_t **ppu8BufOut,
                                  dm_out size_t *puLenOut)
{
  uint8_t *pu8Resp = NULL;
  yw_shell_rpc_io_st stRpc;
  int iRc = DM_PLUG_OK;

  *ppu8BufOut = NULL;
  *puLenOut = 0u;
  pu8Resp = (uint8_t *)malloc(uRespCap);
  if (NULL == pu8Resp)
  {
    return DM_PLUG_ERR_QUEUE;
  }
  memset(&stRpc, 0, sizeof(stRpc));
  stRpc.u16OpID = u16OpId;
  stRpc.pu8RespBuf = pu8Resp;
  stRpc.uRespCap = uRespCap;
  stRpc.u32TimeoutMs = YW_LNX_PANEL_TIMEOUT_MS;

  iRc = yw_shell_ipc_call(pstCli->pstIpc, &stRpc);
  if ((DM_PLUG_OK == iRc) && (0 == stRpc.i32RespStatus))
  {
    *ppu8BufOut = pu8Resp;
    *puLenOut = stRpc.uRespLen;
    return DM_PLUG_OK;
  }
  free(pu8Resp);
  return (DM_PLUG_OK == iRc) ? stRpc.i32RespStatus : iRc;
}

int yw_linux_ipc_audio_list_devs(dm_io yw_linux_ipc_t *pstCli,
                                 dm_out yw_shell_p1_audio_dev_list_st *pstOut)
{
  uint8_t *pu8Resp = NULL;
  size_t uLen = 0u;
  int iRc = DM_PLUG_OK;

  if ((NULL == pstCli) || (NULL == pstOut))
  {
    return DM_PLUG_ERR_ARG;
  }
  memset(pstOut, 0, sizeof(*pstOut));
  iRc = yw_lnx__heap_resp_call(pstCli, YW_OP_AUDIO_LIST_DEVICES, YW_LNX_AUDIO_DEV_RESP_CAP,
                               &pu8Resp, &uLen);
  if (DM_PLUG_OK == iRc)
  {
    (void)yw_shell_p1_decode_audio_devs(pu8Resp, uLen, pstOut);
    free(pu8Resp);
  }
  return iRc;
}

int yw_linux_ipc_hotword_list(dm_io yw_linux_ipc_t *pstCli,
                              dm_out yw_shell_p1_hotword_list_st *pstOut)
{
  uint8_t *pu8Resp = NULL;
  size_t uLen = 0u;
  int iRc = DM_PLUG_OK;

  if ((NULL == pstCli) || (NULL == pstOut))
  {
    return DM_PLUG_ERR_ARG;
  }
  memset(pstOut, 0, sizeof(*pstOut));
  iRc = yw_lnx__heap_resp_call(pstCli, YW_OP_HOTWORD_LIST, YW_LNX_HOTWORD_RESP_CAP, &pu8Resp,
                               &uLen);
  if (DM_PLUG_OK == iRc)
  {
    (void)yw_shell_p1_decode_hotword_list(pu8Resp, uLen, pstOut);
    free(pu8Resp);
  }
  return iRc;
}

static int yw_lnx__hotword_word_cmd(dm_io yw_linux_ipc_t *pstCli, dm_in uint16_t u16OpId,
                                    dm_in const char *pcWord)
{
  uint8_t au8Req[192];
  size_t uLen = 0u;

  if ((NULL == pstCli) || (NULL == pcWord) || ('\0' == pcWord[0]))
  {
    return DM_PLUG_ERR_ARG;
  }
  uLen = yw_shell_p1_enc_word(au8Req, sizeof(au8Req), pcWord);
  return yw_lnx__simple_call(pstCli, u16OpId, 0u, au8Req, uLen, YW_LNX_PANEL_TIMEOUT_MS);
}

int yw_linux_ipc_hotword_upsert(dm_io yw_linux_ipc_t *pstCli, dm_in const char *pcWord)
{
  return yw_lnx__hotword_word_cmd(pstCli, YW_OP_HOTWORD_UPSERT, pcWord);
}

int yw_linux_ipc_hotword_delete(dm_io yw_linux_ipc_t *pstCli, dm_in const char *pcWord)
{
  return yw_lnx__hotword_word_cmd(pstCli, YW_OP_HOTWORD_DELETE, pcWord);
}

/* ==================== P2 传文件(>256 项前置拦截)与远端 ASR 文件 ==================== */

int yw_linux_ipc_share_send_files(dm_io yw_linux_ipc_t *pstCli, dm_in const char *pcPeerId,
                                  dm_in const char *const *ppcPaths, dm_in uint32_t u32PathCnt,
                                  dm_out uint32_t *pu32XferIdOut, dm_out char *pcErrMsg,
                                  dm_in size_t uErrCap)
{
  int32 i32Status = 0;
  int iRc = DM_PLUG_OK;

  if ((NULL != pcErrMsg) && (uErrCap > 0u))
  {
    pcErrMsg[0] = '\0';
  }
  if ((NULL == pstCli) || (NULL == pcPeerId) || (NULL == ppcPaths) || (0u == u32PathCnt))
  {
    return DM_PLUG_ERR_ARG;
  }
  if (u32PathCnt > YW_IPC_SHARE_PATH_MAX)
  {
    if ((NULL != pcErrMsg) && (uErrCap > 0u))
    {
      (void)snprintf(pcErrMsg, uErrCap, "%s", YW_LNX_SHARE_MANY_MSG);
    }
    return YW_LNX_ERR_RANGE;
  }
  iRc = yw_shell_p2_share_send_files(pstCli->pstIpc, pcPeerId, ppcPaths, u32PathCnt, pu32XferIdOut,
                                     pcErrMsg, uErrCap, &i32Status, YW_SHELL_P2_TIMEOUT_MS);
  return (DM_PLUG_OK == iRc) ? i32Status : iRc;
}

int yw_linux_ipc_remote_asr_load_file(dm_in const char *pcPath,
                                      dm_out yw_shell_remote_asr_cfg_st *pstCfg)
{
  FILE *pstFp = NULL;
  char *pcBuf = NULL;
  size_t uRead = 0u;
  int iOk = 0;

  if ((NULL == pcPath) || ('\0' == pcPath[0]) || (NULL == pstCfg))
  {
    return DM_PLUG_ERR_ARG;
  }
  yw_shell_remote_asr_cfg_defaults(pstCfg);
  pstFp = fopen(pcPath, "rb");
  if (NULL == pstFp)
  {
    return DM_PLUG_ERR_NOT_CON;
  }
  pcBuf = (char *)malloc(YW_SHELL_REMOTE_ASR_JSON_MAX + 1u);
  if (NULL == pcBuf)
  {
    (void)fclose(pstFp);
    return DM_PLUG_ERR_QUEUE;
  }
  uRead = fread(pcBuf, 1u, YW_SHELL_REMOTE_ASR_JSON_MAX, pstFp);
  pcBuf[uRead] = '\0';
  (void)fclose(pstFp);
  iOk = yw_shell_remote_asr_parse_json(pcBuf, uRead, pstCfg);
  free(pcBuf);
  return (0 != iOk) ? DM_PLUG_OK : DM_PLUG_ERR_WIRE;
}

int yw_linux_ipc_remote_asr_save_file(dm_in const char *pcPath,
                                      dm_in const yw_shell_remote_asr_cfg_st *pstCfg,
                                      dm_out char *pcErrUtf8, dm_in size_t uErrCap)
{
  yw_shell_remote_asr_cfg_st stSafe;
  char *pcJson = NULL;
  char acTmp[576];
  int iFd = -1;
  int iWr = 0;
  size_t uLen = 0u;
  size_t uOff = 0u;

  if ((NULL != pcErrUtf8) && (uErrCap > 0u))
  {
    pcErrUtf8[0] = '\0';
  }
  if ((NULL == pcPath) || ('\0' == pcPath[0]) || (NULL == pstCfg))
  {
    return DM_PLUG_ERR_ARG;
  }
  stSafe = *pstCfg;
  stSafe.acApiKeyEnc[0] = '\0'; /* Linux 秘钥走 GNOME Keyring，磁盘绝不落密文或明文 */
  if (('\0' != stSafe.acEndpointUrl[0]) &&
      (0 == yw_shell_remote_asr_validate_url(stSafe.acEndpointUrl, pcErrUtf8, uErrCap)))
  {
    return DM_PLUG_ERR_ARG;
  }
  pcJson = (char *)malloc(YW_SHELL_REMOTE_ASR_JSON_MAX);
  if (NULL == pcJson)
  {
    return DM_PLUG_ERR_QUEUE;
  }
  if (0 == yw_shell_remote_asr_format_json(&stSafe, pcJson, YW_SHELL_REMOTE_ASR_JSON_MAX))
  {
    free(pcJson);
    return DM_PLUG_ERR_WIRE;
  }
  iWr = snprintf(acTmp, sizeof(acTmp), "%s.tmp.%ld", pcPath, (long)getpid());
  if ((iWr <= 0) || ((size_t)iWr >= sizeof(acTmp)))
  {
    free(pcJson);
    return DM_PLUG_ERR_ARG;
  }
  iFd = open(acTmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (iFd < 0)
  {
    free(pcJson);
    return DM_PLUG_ERR_NOT_CON;
  }
  uLen = strlen(pcJson);
  while (uOff < uLen)
  {
    ssize_t nWr = write(iFd, pcJson + uOff, uLen - uOff);
    if (nWr > 0)
    {
      uOff += (size_t)nWr;
    }
    else if ((nWr < 0) && (EINTR == errno))
    {
      continue;
    }
    else
    {
      (void)close(iFd);
      (void)unlink(acTmp);
      free(pcJson);
      return DM_PLUG_ERR_NOT_CON;
    }
  }
  (void)fchmod(iFd, 0600);
  (void)fsync(iFd);
  (void)close(iFd);
  free(pcJson);
  if (0 != rename(acTmp, pcPath))
  {
    (void)unlink(acTmp);
    return DM_PLUG_ERR_NOT_CON;
  }
  return DM_PLUG_OK;
}
