/**
 ******************************************************************************
 * @file    yw_linux_ui_model.c
 * @brief   Linux 外壳视觉色板、7 候选截断与 312px 面板状态机实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_linux_ui_model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void yw_lnx_ui__gpu_status_init(dm_out yw_linux_gpu_status_st *pstGpu);

static void yw_lnx_ui__copy_str(char *pcDst, size_t uCap, const char *pcSrc)
{
  size_t uLen = 0u;
  if ((NULL == pcDst) || (0u == uCap))
  {
    return;
  }
  if (NULL == pcSrc)
  {
    pcDst[0] = '\0';
    return;
  }
  uLen = strlen(pcSrc);
  if (uLen >= uCap)
  {
    uLen = uCap - 1u;
  }
  if (uLen > 0u)
  {
    memcpy(pcDst, pcSrc, uLen);
  }
  pcDst[uLen] = '\0';
}

yw_linux_badge_state_st yw_linux_resolve_badge(dm_in uint8_t bSecurityAlert,
                                               dm_in uint8_t bUpdateAvailable,
                                               dm_in uint8_t bRecording, dm_in uint8_t bDark)
{
  yw_linux_badge_state_st st;
  memset(&st, 0, sizeof(st));
  st.bIsRecording = (0u != bRecording) ? 1u : 0u;

  /* 铁律：安全篡改/严重错误用红点 #C24A32（覆盖蓝点）；普通版本更新永远用蓝点 #2B6EF2，严禁红点 */
  if (0u != bSecurityAlert)
  {
    st.eDotBadge = YW_LNX_BADGE_SECURITY_RED;
    st.u32DotHex = (0u != bDark) ? YW_LNX_COLOR_ALERT_RED_DARK_HEX : YW_LNX_COLOR_ALERT_RED_HEX;
  }
  else if (0u != bUpdateAvailable)
  {
    st.eDotBadge = YW_LNX_BADGE_UPDATE_BLUE;
    st.u32DotHex = (0u != bDark) ? YW_LNX_COLOR_UPDATE_BLUE_DARK_HEX : YW_LNX_COLOR_UPDATE_BLUE_HEX;
  }
  else
  {
    st.eDotBadge = YW_LNX_BADGE_NONE;
    st.u32DotHex = 0u;
  }

  if (0u != bSecurityAlert)
  {
    st.ePrimaryBadge = YW_LNX_BADGE_SECURITY_RED;
  }
  else if (0u != bRecording)
  {
    st.ePrimaryBadge = YW_LNX_BADGE_RECORDING;
  }
  else if (0u != bUpdateAvailable)
  {
    st.ePrimaryBadge = YW_LNX_BADGE_UPDATE_BLUE;
  }
  else
  {
    st.ePrimaryBadge = YW_LNX_BADGE_NONE;
  }
  return st;
}

uint8_t yw_linux_clamp_cand_count(dm_in uint32_t u32RawCount)
{
  return (u32RawCount > YW_IPC_CAND_MAX) ? (uint8_t)YW_IPC_CAND_MAX : (uint8_t)u32RawCount;
}

void yw_linux_panel_init(dm_out yw_linux_panel_model_st *pstPanel)
{
  if (NULL == pstPanel)
  {
    return;
  }
  memset(pstPanel, 0, sizeof(*pstPanel));
  pstPanel->u32WidthPx = YW_LNX_POPOVER_WIDTH_PX;
  pstPanel->stSnap.u8Lang = (uint8_t)YW_LNX_LANG_ZH;
  pstPanel->stSnap.u8DictKind = (uint8_t)YW_LNX_DICT_COMPACT;
  pstPanel->stSnap.u8VoiceEnabled = 1u;
  pstPanel->stSnap.u8VoiceFloatBtn = 1u;
  pstPanel->stSnap.u16IdleMin = 5u;
  yw_shell_hotkey_init_default(&pstPanel->stSnap.stHotkey);
  yw_shell_voice_draft_init(&pstPanel->stDrafts);
  yw_linux_copy_card_init(&pstPanel->stCopyCard);
  yw_linux_share_model_init(&pstPanel->stShare);
  yw_lnx_ui__gpu_status_init(&pstPanel->stGpu);
}

void yw_linux_panel_fini(dm_io yw_linux_panel_model_st *pstPanel)
{
  if (NULL == pstPanel)
  {
    return;
  }
  yw_shell_voice_draft_fini(&pstPanel->stDrafts);
  yw_linux_copy_card_hide(&pstPanel->stCopyCard);
}

void yw_linux_panel_apply_snapshot(dm_io yw_linux_panel_model_st *pstPanel,
                                   dm_in const yw_shell_p1_snapshot_st *pstSnap)
{
  if ((NULL == pstPanel) || (NULL == pstSnap))
  {
    return;
  }
  pstPanel->stSnap = *pstSnap;
  pstPanel->stUpd.u8State = pstSnap->u8UpdState;
  yw_lnx_ui__copy_str(pstPanel->stUpd.acRemoteVer, sizeof(pstPanel->stUpd.acRemoteVer),
                      pstSnap->acUpdVer);
  yw_lnx_ui__copy_str(pstPanel->stUpd.acNotes, sizeof(pstPanel->stUpd.acNotes),
                      pstSnap->acUpdNotes);
  pstPanel->stUpd.u64DoneBytes = pstSnap->u64UpdDoneBytes;
  pstPanel->stUpd.u64TotalBytes = pstSnap->u64UpdTotalBytes;
  pstPanel->stUpd.u64LastCheckUnix = pstSnap->u64UpdLastCheck;
  pstPanel->stUpd.i32ErrCode = pstSnap->i32UpdErrCode;
}

void yw_linux_panel_apply_model(dm_io yw_linux_panel_model_st *pstPanel,
                                dm_in const yw_shell_p1_model_item_st *pstModel)
{
  uint32_t u32I = 0u;
  uint32_t u32Cnt = 0u;
  int iFound = 0;

  if ((NULL == pstPanel) || (NULL == pstModel) || ('\0' == pstModel->acModelID[0]))
  {
    return;
  }
  u32Cnt = (pstPanel->stSnap.u32ModelCount <= YW_IPC_MODEL_MAX) ? pstPanel->stSnap.u32ModelCount
                                                                : YW_IPC_MODEL_MAX;
  for (u32I = 0u; u32I < u32Cnt; u32I++)
  {
    if (0 == strcmp(pstPanel->stSnap.astModels[u32I].acModelID, pstModel->acModelID))
    {
      pstPanel->stSnap.astModels[u32I] = *pstModel;
      iFound = 1;
      break;
    }
  }
  if ((0 == iFound) && (u32Cnt < YW_IPC_MODEL_MAX))
  {
    pstPanel->stSnap.astModels[u32Cnt] = *pstModel;
    pstPanel->stSnap.u32ModelCount = u32Cnt + 1u;
  }
  if ((YW_LNX_MODEL_TAMPERED == pstModel->u8State) ||
      (YW_ERR_MODEL_TAMPERED == pstModel->i32ErrCode))
  {
    (void)snprintf(pstPanel->acTamperBanner, sizeof(pstPanel->acTamperBanner),
                   "安全拦截：%s SHA-256 校验失败，已自动删除拒载。", pstModel->acModelID);
  }
}

void yw_linux_panel_apply_updater(dm_io yw_linux_panel_model_st *pstPanel,
                                  dm_in const yw_shell_p1_updater_info_st *pstUpd)
{
  if ((NULL == pstPanel) || (NULL == pstUpd))
  {
    return;
  }
  pstPanel->stUpd = *pstUpd;
  pstPanel->stSnap.u8UpdState = pstUpd->u8State;
  yw_lnx_ui__copy_str(pstPanel->stSnap.acUpdVer, sizeof(pstPanel->stSnap.acUpdVer),
                      pstUpd->acRemoteVer);
  yw_lnx_ui__copy_str(pstPanel->stSnap.acUpdNotes, sizeof(pstPanel->stSnap.acUpdNotes),
                      pstUpd->acNotes);
  pstPanel->stSnap.u64UpdDoneBytes = pstUpd->u64DoneBytes;
  pstPanel->stSnap.u64UpdTotalBytes = pstUpd->u64TotalBytes;
  pstPanel->stSnap.u64UpdLastCheck = pstUpd->u64LastCheckUnix;
  pstPanel->stSnap.i32UpdErrCode = pstUpd->i32ErrCode;
}

void yw_linux_panel_apply_voice(dm_io yw_linux_panel_model_st *pstPanel,
                                dm_in const yw_shell_p1_voice_ev_st *pstVoice)
{
  if ((NULL == pstPanel) || (NULL == pstVoice))
  {
    return;
  }
  pstPanel->stSnap.u8VoiceState = pstVoice->u8State;
  if ('\0' != pstVoice->acFinalText[0])
  {
    yw_shell_voice_draft_append(&pstPanel->stDrafts, pstVoice->u64UtterID, pstVoice->acFinalText);
  }
}

yw_linux_badge_state_st yw_linux_panel_badge(dm_in const yw_linux_panel_model_st *pstPanel)
{
  uint8_t bSec = 0u;
  uint8_t bUpd = 0u;
  uint8_t bRec = 0u;
  uint32_t u32I = 0u;
  uint32_t u32Cnt = 0u;

  if (NULL == pstPanel)
  {
    return yw_linux_resolve_badge(0u, 0u, 0u, 0u);
  }
  if ((YW_LNX_UPD_ERROR == pstPanel->stUpd.u8State) &&
      ((YW_ERR_UPD_SIGNATURE == pstPanel->stUpd.i32ErrCode) ||
       (YW_ERR_UPD_DOWNGRADE == pstPanel->stUpd.i32ErrCode)))
  {
    bSec = 1u;
  }
  u32Cnt = (pstPanel->stSnap.u32ModelCount <= YW_IPC_MODEL_MAX) ? pstPanel->stSnap.u32ModelCount
                                                                : YW_IPC_MODEL_MAX;
  for (u32I = 0u; u32I < u32Cnt; u32I++)
  {
    if ((YW_LNX_MODEL_TAMPERED == pstPanel->stSnap.astModels[u32I].u8State) ||
        (YW_ERR_MODEL_TAMPERED == pstPanel->stSnap.astModels[u32I].i32ErrCode))
    {
      bSec = 1u;
      break;
    }
  }
  if ((YW_LNX_UPD_AVAILABLE == pstPanel->stUpd.u8State) ||
      (YW_LNX_UPD_READY_TO_APPLY == pstPanel->stUpd.u8State))
  {
    bUpd = 1u;
  }
  if (YW_LNX_VST_REC == pstPanel->stSnap.u8VoiceState)
  {
    bRec = 1u;
  }
  return yw_linux_resolve_badge(bSec, bUpd, bRec, pstPanel->bDarkTheme);
}

void yw_linux_panel_clear_drafts(dm_io yw_linux_panel_model_st *pstPanel)
{
  if (NULL != pstPanel)
  {
    yw_shell_voice_draft_clear(&pstPanel->stDrafts);
  }
}

/* ==================== Wayland 双态诚实复制卡状态机 ==================== */

static void yw_lnx_ui__copy_utf8(char *pcDst, size_t uCap, const char *pcSrc)
{
  size_t uLen = 0u;
  if ((NULL == pcDst) || (0u == uCap))
  {
    return;
  }
  if (NULL == pcSrc)
  {
    pcDst[0] = '\0';
    return;
  }
  uLen = strlen(pcSrc);
  if (uLen >= uCap)
  {
    uLen = uCap - 1u;
    while ((uLen > 0u) && (0x80u == (((uint8_t)pcSrc[uLen]) & 0xC0u)))
    {
      uLen--;
    }
  }
  if (uLen > 0u)
  {
    memcpy(pcDst, pcSrc, uLen);
  }
  pcDst[uLen] = '\0';
}

void yw_linux_copy_card_init(dm_out yw_linux_copy_card_st *pstCard)
{
  if (NULL != pstCard)
  {
    memset(pstCard, 0, sizeof(*pstCard));
    pstCard->eState = YW_LNX_CARD_HIDDEN;
  }
}

void yw_linux_copy_card_hide(dm_io yw_linux_copy_card_st *pstCard)
{
  if (NULL != pstCard)
  {
    memset(pstCard, 0, sizeof(*pstCard));
    pstCard->eState = YW_LNX_CARD_HIDDEN;
  }
}

static void yw_lnx_ui__copy_card_on_text(dm_io yw_linux_copy_card_st *pstCard,
                                         dm_in const char *pcFullUtf8, dm_in uint8_t bClipVerified,
                                         dm_in uint64_t u64NowMs)
{
  if (NULL == pstCard)
  {
    return;
  }
  if ((NULL == pcFullUtf8) || ('\0' == pcFullUtf8[0]))
  {
    yw_linux_copy_card_hide(pstCard);
    return;
  }
  yw_lnx_ui__copy_utf8(pstCard->acFullText, sizeof(pstCard->acFullText), pcFullUtf8);
  (void)yw_shell_voice_tail_clamp_utf8(pcFullUtf8, YW_LNX_COPY_CARD_TAIL_CP, pstCard->acTailPreview,
                                       sizeof(pstCard->acTailPreview));
  if (0u != bClipVerified)
  {
    pstCard->eState = YW_LNX_CARD_COPIED_2500MS;
    pstCard->bClipVerified = 1u;
    pstCard->u64HideAtMs = u64NowMs + (uint64_t)YW_LNX_COPY_CARD_HIDE_MS;
    yw_lnx_ui__copy_str(pstCard->acHintText, sizeof(pstCard->acHintText), "已复制 · Ctrl+V 粘贴");
  }
  else
  {
    pstCard->eState = YW_LNX_CARD_PENDING_CLICK;
    pstCard->bClipVerified = 0u;
    pstCard->u64HideAtMs = 0u;
    yw_lnx_ui__copy_str(pstCard->acHintText, sizeof(pstCard->acHintText), "点按复制");
  }
}

void yw_linux_copy_card_on_unfocused(dm_io yw_linux_copy_card_st *pstCard,
                                     dm_in const char *pcFullUtf8, dm_in uint8_t bIsWayland,
                                     dm_in uint8_t bX11ClipOk, dm_in uint64_t u64NowMs)
{
  /* Wayland 无聚焦表面强制 bClipVerified = 0，绝不凭 gdk_clipboard_is_local 虚报 */
  uint8_t bVerified = (0u != bIsWayland) ? 0u : ((0u != bX11ClipOk) ? 1u : 0u);
  yw_lnx_ui__copy_card_on_text(pstCard, pcFullUtf8, bVerified, u64NowMs);
}

void yw_linux_copy_card_on_click(dm_io yw_linux_copy_card_st *pstCard,
                                 dm_in uint8_t bClipNowVerified, dm_in uint64_t u64NowMs)
{
  if ((NULL == pstCard) || (YW_LNX_CARD_HIDDEN == pstCard->eState))
  {
    return;
  }
  if (0u != bClipNowVerified)
  {
    pstCard->eState = YW_LNX_CARD_COPIED_2500MS;
    pstCard->bClipVerified = 1u;
    pstCard->u64HideAtMs = u64NowMs + (uint64_t)YW_LNX_COPY_CARD_HIDE_MS;
    yw_lnx_ui__copy_str(pstCard->acHintText, sizeof(pstCard->acHintText), "已复制 · Ctrl+V 粘贴");
  }
  else
  {
    pstCard->eState = YW_LNX_CARD_PENDING_CLICK;
    pstCard->bClipVerified = 0u;
    pstCard->u64HideAtMs = 0u;
    yw_lnx_ui__copy_str(pstCard->acHintText, sizeof(pstCard->acHintText), "点按复制");
  }
}

uint8_t yw_linux_copy_card_tick(dm_io yw_linux_copy_card_st *pstCard, dm_in uint64_t u64NowMs)
{
  if ((NULL == pstCard) || (YW_LNX_CARD_HIDDEN == pstCard->eState))
  {
    return 0u;
  }
  if (YW_LNX_CARD_PENDING_CLICK == pstCard->eState)
  {
    return 1u;
  }
  if (u64NowMs >= pstCard->u64HideAtMs)
  {
    yw_linux_copy_card_hide(pstCard);
    return 0u;
  }
  return 1u;
}

/* ==================== P2 文件互传视图模型 ==================== */

void yw_linux_share_model_init(dm_out yw_linux_share_model_st *pstShare)
{
  if (NULL != pstShare)
  {
    memset(pstShare, 0, sizeof(*pstShare));
    pstShare->u8ActiveTab = YW_LNX_TAB_IME_VOICE;
  }
}

void yw_linux_share_model_set_tab(dm_io yw_linux_share_model_st *pstShare, dm_in uint8_t u8Tab)
{
  if (NULL != pstShare)
  {
    pstShare->u8ActiveTab =
        (YW_LNX_TAB_FILE_SHARE == u8Tab) ? YW_LNX_TAB_FILE_SHARE : YW_LNX_TAB_IME_VOICE;
  }
}

void yw_linux_share_model_apply_state(dm_io yw_linux_share_model_st *pstShare,
                                      dm_in const yw_shell_p2_state_st *pstP2)
{
  if ((NULL == pstShare) || (NULL == pstP2))
  {
    return;
  }
  pstShare->bEnabled = (0u != (pstP2->u8Flags & YW_P2_CFG_FLAG_SHARE_ENABLED)) ? 1u : 0u;
  yw_lnx_ui__copy_str(pstShare->acSelfCode, sizeof(pstShare->acSelfCode), pstP2->acShareCode);
  yw_lnx_ui__copy_str(pstShare->acRecvDir, sizeof(pstShare->acRecvDir), pstP2->acShareRecvDir);
}

void yw_linux_share_model_upsert_xfer(dm_io yw_linux_share_model_st *pstShare,
                                      dm_in const yw_shell_share_xfer_ev_st *pstEv)
{
  uint32_t u32I = 0u;
  uint32_t u32Cnt = 0u;

  if ((NULL == pstShare) || (NULL == pstEv) || (0u == pstEv->u32XferId))
  {
    return;
  }
  u32Cnt = (pstShare->u32XferCount <= YW_LNX_SHARE_XFER_MAX) ? pstShare->u32XferCount
                                                             : YW_LNX_SHARE_XFER_MAX;
  for (u32I = 0u; u32I < u32Cnt; u32I++)
  {
    if (pstShare->astXfers[u32I].u32XferId == pstEv->u32XferId)
    {
      pstShare->astXfers[u32I] = *pstEv;
      return;
    }
  }
  if (u32Cnt < YW_LNX_SHARE_XFER_MAX)
  {
    pstShare->astXfers[u32Cnt] = *pstEv;
    pstShare->u32XferCount = u32Cnt + 1u;
    return;
  }
  for (u32I = 1u; u32I < YW_LNX_SHARE_XFER_MAX; u32I++)
  {
    pstShare->astXfers[u32I - 1u] = pstShare->astXfers[u32I];
  }
  pstShare->astXfers[YW_LNX_SHARE_XFER_MAX - 1u] = *pstEv;
  pstShare->u32XferCount = YW_LNX_SHARE_XFER_MAX;
}

int yw_linux_share_check_send_count(dm_io yw_linux_share_model_st *pstShare,
                                    dm_in uint32_t u32PathCnt, dm_out char *pcHintOut,
                                    dm_in size_t uHintCap)
{
  if ((NULL != pcHintOut) && (uHintCap > 0u))
  {
    pcHintOut[0] = '\0';
  }
  if (0u == u32PathCnt)
  {
    return DM_PLUG_ERR_ARG;
  }
  if (u32PathCnt > YW_IPC_SHARE_PATH_MAX)
  {
    if (NULL != pstShare)
    {
      yw_lnx_ui__copy_str(pstShare->acLastHint, sizeof(pstShare->acLastHint),
                          YW_LNX_SHARE_MANY_MSG);
    }
    if ((NULL != pcHintOut) && (uHintCap > 0u))
    {
      yw_lnx_ui__copy_str(pcHintOut, uHintCap, YW_LNX_SHARE_MANY_MSG);
    }
    return YW_LNX_ERR_RANGE;
  }
  if (NULL != pstShare)
  {
    pstShare->acLastHint[0] = '\0';
  }
  return DM_PLUG_OK;
}

/* ==================== 诚实 GPU 偏好与本地 CUDA 运行库探测 ==================== */

static uint8_t yw_lnx_ui__has_lib_in_dir(dm_in const char *pcDir, dm_in const char *const *ppcNames,
                                         dm_in size_t uNameCnt)
{
  char acPath[640];
  size_t uI = 0u;
  int iWr = 0;

  if ((NULL == pcDir) || ('\0' == pcDir[0]))
  {
    return 0u;
  }
  for (uI = 0u; uI < uNameCnt; uI++)
  {
    iWr = snprintf(acPath, sizeof(acPath), "%s/%s", pcDir, ppcNames[uI]);
    if ((iWr > 0) && ((size_t)iWr < sizeof(acPath)) && (0 == access(acPath, R_OK)))
    {
      return 1u;
    }
  }
  return 0u;
}

static void yw_lnx_ui__gpu_status_init(dm_out yw_linux_gpu_status_st *pstGpu)
{
  if (NULL != pstGpu)
  {
    memset(pstGpu, 0, sizeof(*pstGpu));
    yw_lnx_ui__copy_str(pstGpu->acPrefProvider, sizeof(pstGpu->acPrefProvider), "auto");
  }
}

void yw_linux_gpu_status_probe(dm_io yw_linux_gpu_status_st *pstGpu, dm_in const char *pcPrefModel,
                               dm_in const char *pcPrefProvider, dm_in const char *pcLibDir)
{
  static const char *const s_apcOrtCuda[] = {"libonnxruntime_providers_cuda.so"};
  static const char *const s_apcCudart[] = {"libcudart.so", "libcudart.so.12", "libcudart.so.11"};
  static const char *const s_apcSysDirs[] = {"/usr/local/cuda/lib64", "/usr/lib/x86_64-linux-gnu",
                                             "/usr/lib64"};
  char acUserLib[512];
  const char *pcHome = NULL;
  size_t uI = 0u;
  uint8_t bOrt = 0u;
  uint8_t bCuda = 0u;

  if (NULL == pstGpu)
  {
    return;
  }
  yw_lnx_ui__gpu_status_init(pstGpu);
  yw_lnx_ui__copy_str(pstGpu->acPrefModel, sizeof(pstGpu->acPrefModel),
                      ((NULL != pcPrefModel) && ('\0' != pcPrefModel[0])) ? pcPrefModel : "default");
  yw_lnx_ui__copy_str(pstGpu->acPrefProvider, sizeof(pstGpu->acPrefProvider),
                      ((NULL != pcPrefProvider) && ('\0' != pcPrefProvider[0])) ? pcPrefProvider
                                                                                : "auto");

  if ((NULL != pcLibDir) && ('\0' != pcLibDir[0]))
  {
    bOrt = yw_lnx_ui__has_lib_in_dir(pcLibDir, s_apcOrtCuda, 1u);
    bCuda = yw_lnx_ui__has_lib_in_dir(pcLibDir, s_apcCudart, 3u);
  }
  else
  {
    pcHome = getenv("HOME");
    if ((NULL != pcHome) && ('\0' != pcHome[0]))
    {
      int iWr = snprintf(acUserLib, sizeof(acUserLib), "%s/.local/lib/yiwei", pcHome);
      if ((iWr > 0) && ((size_t)iWr < sizeof(acUserLib)))
      {
        bOrt = yw_lnx_ui__has_lib_in_dir(acUserLib, s_apcOrtCuda, 1u);
        bCuda = yw_lnx_ui__has_lib_in_dir(acUserLib, s_apcCudart, 3u);
      }
    }
    for (uI = 0u; uI < (sizeof(s_apcSysDirs) / sizeof(s_apcSysDirs[0])); uI++)
    {
      if (0u == bOrt)
      {
        bOrt = yw_lnx_ui__has_lib_in_dir(s_apcSysDirs[uI], s_apcOrtCuda, 1u);
      }
      if (0u == bCuda)
      {
        bCuda = yw_lnx_ui__has_lib_in_dir(s_apcSysDirs[uI], s_apcCudart, 3u);
      }
    }
  }
  pstGpu->bHasOrtCudaSo = bOrt;
  pstGpu->bHasCudartSo = bCuda;
  pstGpu->bProbeDone = 1u;
  (void)snprintf(pstGpu->acSummaryUtf8, sizeof(pstGpu->acSummaryUtf8),
                 "偏好 %s / CUDA库%s（实际运行时回退以 yiwei_d 日志为准）",
                 pstGpu->acPrefProvider,
                 ((0u != bOrt) && (0u != bCuda)) ? "已就绪" : "未完整探测到");
}
