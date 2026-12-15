/**
 ******************************************************************************
 * @file    yw_tray_p2_bridge.c
 * @brief   Linux 托盘宿主 P2 总装桥接实现（剪贴板/KVM/截图联动、悬浮球键入与 orb_state.json）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "yw_tray_p2_bridge.h"
#include "yw_linux_share_clip.h"
#include "yw_linux_share_kvm.h"
#include "yw_linux_ui_model.h"
#include "yw_shell_p2.h"
#include "yw_tray_panel.h"

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define YW_BRIDGE_VK_BACKSPACE 0x08u
#define YW_BRIDGE_VK_RETURN 0x0Du
#define YW_BRIDGE_VK_Z 0x5Au
#define YW_BRIDGE_VK_LCTRL 0xA2u

struct yw_tray_p2_bridge
{
  yw_linux_ipc_t *pstIpc;
  yw_linux_share_clip_t *pstClip;
  yw_linux_kvm_t *pstKvm;
  char acSelfExe[512];
  char acCapDir[512];
  char acActiveRemotePeer[YW_LINUX_KVM_PEER_ID_CAP];
  uint32_t u32KvmEnterCnt;
  uint32_t u32KvmLeaveCnt;
  uint32_t u32KvmTakeBackCnt;
  uint32_t u32KvmFwdCnt;
  uint8_t bCapEnabled;
  uint8_t bShareOn;
  uint8_t bKmOn;
  uint8_t bActiveKm;
  uint8_t bTakeBack;
  uint8_t bEdgeGuard;
  uint8_t bKvmOptsInit;
  uint8_t bKvmControlling;
};

static void yw_br__copy_str(dm_out char *pcDst, dm_in size_t uCap, dm_in const char *pcSrc)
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

static void yw_br__sync_display_rect(dm_io yw_tray_p2_bridge_t *pstBr)
{
  GdkDisplay *pstDpy = NULL;
  GListModel *pstMons = NULL;
  GdkMonitor *pstMon = NULL;
  GdkRectangle stGeo;
  yw_linux_kvm_rect_st stRect;

  if ((NULL == pstBr) || (NULL == pstBr->pstKvm))
  {
    return;
  }
  stRect.i32MinX = 0;
  stRect.i32MinY = 0;
  stRect.i32MaxX = 1920;
  stRect.i32MaxY = 1080;

  pstDpy = gdk_display_get_default();
  if (NULL != pstDpy)
  {
    pstMons = gdk_display_get_monitors(pstDpy);
    if ((NULL != pstMons) && (g_list_model_get_n_items(pstMons) > 0u))
    {
      pstMon = GDK_MONITOR(g_list_model_get_item(pstMons, 0u));
      if (NULL != pstMon)
      {
        gdk_monitor_get_geometry(pstMon, &stGeo);
        if ((stGeo.width > 0) && (stGeo.height > 0))
        {
          stRect.i32MinX = (int32)stGeo.x;
          stRect.i32MinY = (int32)stGeo.y;
          stRect.i32MaxX = (int32)(stGeo.x + stGeo.width);
          stRect.i32MaxY = (int32)(stGeo.y + stGeo.height);
        }
        g_object_unref(pstMon);
      }
    }
  }
  yw_linux_kvm_set_display(pstBr->pstKvm, &stRect);
}

static void yw_br__spawn_capture_standalone(dm_in const yw_tray_p2_bridge_t *pstBr,
                                            dm_in uint8_t u8Mode)
{
  char acDir[512];
  char acBin[576];
  char *pcSlash = NULL;
  const char *pcMode = "shot";
  const char *apcArgv[7];
  int iArg = 0;
  GSpawnFlags eFlags = G_SPAWN_SEARCH_PATH;

  if (NULL == pstBr)
  {
    return;
  }
  if ((uint8_t)YW_CAP_MODE_LONG == u8Mode)
  {
    pcMode = "long";
  }
  else if ((uint8_t)YW_CAP_MODE_OCR == u8Mode)
  {
    pcMode = "ocr";
  }

  apcArgv[iArg++] = "yiwei_capture";
  if ('\0' != pstBr->acSelfExe[0])
  {
    yw_br__copy_str(acDir, sizeof(acDir), pstBr->acSelfExe);
    pcSlash = strrchr(acDir, '/');
    if (NULL != pcSlash)
    {
      *pcSlash = '\0';
      (void)snprintf(acBin, sizeof(acBin), "%s/yiwei_capture", acDir);
      if (0 == access(acBin, X_OK))
      {
        apcArgv[0] = acBin;
        eFlags = G_SPAWN_DEFAULT;
      }
    }
  }
  apcArgv[iArg++] = "--standalone";
  apcArgv[iArg++] = "--mode";
  apcArgv[iArg++] = pcMode;
  if ('\0' != pstBr->acCapDir[0])
  {
    apcArgv[iArg++] = "--save-dir";
    apcArgv[iArg++] = pstBr->acCapDir;
  }
  apcArgv[iArg] = NULL;
  (void)g_spawn_async(NULL, (gchar **)(uintptr_t)apcArgv, NULL, eFlags, NULL, NULL, NULL, NULL);
}

static void yw_br__on_capture_trigger(dm_io void *pvUser, dm_in uint8_t u8Mode)
{
  yw_tray_p2_bridge_trigger_capture((yw_tray_p2_bridge_t *)pvUser, u8Mode);
}

static void yw_br__on_capture_enabled(dm_io void *pvUser, dm_in uint8_t bEnabled)
{
  yw_tray_p2_bridge_t *pstBr = (yw_tray_p2_bridge_t *)pvUser;
  if (NULL != pstBr)
  {
    pstBr->bCapEnabled = (0u != bEnabled) ? 1u : 0u;
  }
}

static void yw_br__on_capture_dir(dm_io void *pvUser, dm_in const char *pcDirUtf8)
{
  yw_tray_p2_bridge_t *pstBr = (yw_tray_p2_bridge_t *)pvUser;
  if ((NULL != pstBr) && (NULL != pcDirUtf8))
  {
    yw_br__copy_str(pstBr->acCapDir, sizeof(pstBr->acCapDir), pcDirUtf8);
  }
}

static void yw_br__on_kvm_opts(dm_io void *pvUser, dm_in uint8_t bShareOn, dm_in uint8_t bKm,
                               dm_in uint8_t bTakeBack, dm_in uint8_t bEdgeGuard)
{
  yw_tray_p2_bridge_t *pstBr = (yw_tray_p2_bridge_t *)pvUser;
  bool_t bShare = (0u != bShareOn) ? DM_TRUE : DM_FALSE;
  bool_t bKmOn = (0u != bKm) ? DM_TRUE : DM_FALSE;
  bool_t bActiveKm = ((DM_TRUE == bShare) && (DM_TRUE == bKmOn)) ? DM_TRUE : DM_FALSE;
  uint8_t u8NextActiveKm = (DM_TRUE == bActiveKm) ? 1u : 0u;
  uint8_t u8NextTakeBack = (0u != bTakeBack) ? 1u : 0u;
  uint8_t u8NextEdgeGuard = (0u != bEdgeGuard) ? 1u : 0u;
  bool_t bKvmChanged = DM_FALSE;
  yw_linux_kvm_status_st stKvmSt;

  if (NULL == pstBr)
  {
    return;
  }
  bKvmChanged = ((0u == pstBr->bKvmOptsInit) || (pstBr->bActiveKm != u8NextActiveKm) ||
                 (pstBr->bTakeBack != u8NextTakeBack) || (pstBr->bEdgeGuard != u8NextEdgeGuard))
                    ? DM_TRUE
                    : DM_FALSE;
  pstBr->bShareOn = (DM_TRUE == bShare) ? 1u : 0u;
  pstBr->bKmOn = (DM_TRUE == bKmOn) ? 1u : 0u;
  pstBr->bActiveKm = u8NextActiveKm;
  pstBr->bTakeBack = u8NextTakeBack;
  pstBr->bEdgeGuard = u8NextEdgeGuard;
  pstBr->bKvmOptsInit = 1u;

  if (NULL != pstBr->pstClip)
  {
    yw_linux_share_clip_set_enabled(pstBr->pstClip, bShare, bKmOn);
    (void)yw_linux_share_clip_is_enabled(pstBr->pstClip);
  }
  if ((NULL != pstBr->pstKvm) && (DM_TRUE == bKvmChanged))
  {
    yw_br__sync_display_rect(pstBr);
    yw_linux_kvm_set_opts(pstBr->pstKvm, bActiveKm, (0u != u8NextTakeBack) ? DM_TRUE : DM_FALSE,
                          (0u != u8NextEdgeGuard) ? DM_TRUE : DM_FALSE);
    if (DM_FALSE == bActiveKm)
    {
      yw_linux_kvm_close_inject_session(pstBr->pstKvm);
    }
    memset(&stKvmSt, 0, sizeof(stKvmSt));
    yw_linux_kvm_get_status(pstBr->pstKvm, &stKvmSt);
  }
}

static void yw_br__on_peer_placed(dm_io void *pvUser, dm_in const char *pcPeerId,
                                  dm_in int32_t i32Gx, dm_in int32_t i32Gy)
{
  yw_tray_p2_bridge_t *pstBr = (yw_tray_p2_bridge_t *)pvUser;
  yw_linux_kvm_edge_et eEdge = YW_LINUX_KVM_EDGE_NONE;

  if ((NULL == pstBr) || (NULL == pstBr->pstKvm))
  {
    return;
  }
  if ((-1 == i32Gx) && (0 == i32Gy))
  {
    eEdge = YW_LINUX_KVM_EDGE_LEFT;
  }
  else if ((1 == i32Gx) && (0 == i32Gy))
  {
    eEdge = YW_LINUX_KVM_EDGE_RIGHT;
  }
  else if ((0 == i32Gx) && (-1 == i32Gy))
  {
    eEdge = YW_LINUX_KVM_EDGE_TOP;
  }
  else if ((0 == i32Gx) && (1 == i32Gy))
  {
    eEdge = YW_LINUX_KVM_EDGE_BOTTOM;
  }
  if (YW_LINUX_KVM_EDGE_NONE != eEdge)
  {
    yw_linux_kvm_set_neighbor(pstBr->pstKvm, eEdge, (NULL != pcPeerId) ? pcPeerId : "");
  }
}

static void yw_br__kvm_on_enter_remote(dm_io void *pvUser, dm_in const char *pcPeerId,
                                       dm_in yw_linux_kvm_edge_et eEdge, dm_in uint16 u16Permille,
                                       dm_in uint32 u32Mods)
{
  yw_tray_p2_bridge_t *pstBr = (yw_tray_p2_bridge_t *)pvUser;

  if (NULL == pstBr)
  {
    return;
  }
  pstBr->bKvmControlling = 1u;
  pstBr->u32KvmEnterCnt++;
  yw_br__copy_str(pstBr->acActiveRemotePeer, sizeof(pstBr->acActiveRemotePeer),
                  (NULL != pcPeerId) ? pcPeerId : "");
  (void)fprintf(stderr, "yiwei_tray: kvm enter peer=%s edge=%d permille=%u mods=0x%x cnt=%u\n",
                pstBr->acActiveRemotePeer, (int)eEdge, (unsigned int)u16Permille,
                (unsigned int)u32Mods, (unsigned int)pstBr->u32KvmEnterCnt);
}

static void yw_br__kvm_on_leave_remote(dm_io void *pvUser, dm_in const char *pcPeerId,
                                       dm_in const yw_linux_kvm_act_st *pstAct)
{
  yw_tray_p2_bridge_t *pstBr = (yw_tray_p2_bridge_t *)pvUser;
  uint32 u32RelKeys = (NULL != pstAct) ? pstAct->u32ReleaseCnt : 0u;
  uint16 u16RelBtns = (NULL != pstAct) ? pstAct->u16ReleaseBtns : 0u;

  if (NULL == pstBr)
  {
    return;
  }
  pstBr->bKvmControlling = 0u;
  pstBr->acActiveRemotePeer[0] = '\0';
  pstBr->u32KvmLeaveCnt++;
  (void)fprintf(stderr, "yiwei_tray: kvm leave peer=%s rel_keys=%u rel_btns=0x%x cnt=%u\n",
                (NULL != pcPeerId) ? pcPeerId : "", (unsigned int)u32RelKeys,
                (unsigned int)u16RelBtns, (unsigned int)pstBr->u32KvmLeaveCnt);
}

static void yw_br__kvm_on_forward_input(dm_io void *pvUser, dm_in const char *pcPeerId,
                                        dm_in const yw_linux_kvm_ev_st *pstEv)
{
  yw_tray_p2_bridge_t *pstBr = (yw_tray_p2_bridge_t *)pvUser;

  if ((NULL == pstBr) || (NULL == pstEv))
  {
    return;
  }
  pstBr->u32KvmFwdCnt++;
  if (((uint8)YW_LINUX_KVM_EV_KEY == pstEv->u8Kind) ||
      ((uint8)YW_LINUX_KVM_EV_BTN == pstEv->u8Kind) ||
      ((uint8)YW_LINUX_KVM_EV_WHEEL == pstEv->u8Kind) || (1u == (pstBr->u32KvmFwdCnt & 63u)))
  {
    (void)fprintf(stderr,
                  "yiwei_tray: kvm fwd peer=%s kind=%u up=%u vk=0x%x btn=%u dx=%d dy=%d cnt=%u\n",
                  (NULL != pcPeerId) ? pcPeerId : "", (unsigned int)pstEv->u8Kind,
                  (unsigned int)pstEv->u8Up, (unsigned int)pstEv->u32Vk,
                  (unsigned int)pstEv->u16Btn, (int)pstEv->i32Dx, (int)pstEv->i32Dy,
                  (unsigned int)pstBr->u32KvmFwdCnt);
  }
}

static void yw_br__kvm_on_take_back(dm_io void *pvUser, dm_in const char *pcPeerId)
{
  yw_tray_p2_bridge_t *pstBr = (yw_tray_p2_bridge_t *)pvUser;

  if (NULL == pstBr)
  {
    return;
  }
  pstBr->bKvmControlling = 0u;
  pstBr->acActiveRemotePeer[0] = '\0';
  pstBr->u32KvmTakeBackCnt++;
  (void)fprintf(stderr, "yiwei_tray: kvm take-back peer=%s cnt=%u\n",
                (NULL != pcPeerId) ? pcPeerId : "", (unsigned int)pstBr->u32KvmTakeBackCnt);
}

static int yw_br__inject_key(dm_io yw_linux_kvm_t *pstKvm, dm_in uint32_t u32Vk, dm_in uint8_t u8Up)
{
  yw_linux_kvm_ev_st stEv;

  memset(&stEv, 0, sizeof(stEv));
  stEv.u8Kind = (uint8)YW_LINUX_KVM_EV_KEY;
  stEv.u8Up = u8Up;
  stEv.u32Vk = u32Vk;
  return yw_linux_kvm_inject_event(pstKvm, &stEv);
}

static int yw_br__inject_tap(dm_io yw_linux_kvm_t *pstKvm, dm_in uint32_t u32Vk)
{
  int iRc1 = yw_br__inject_key(pstKvm, u32Vk, 0u);
  int iRc2 = yw_br__inject_key(pstKvm, u32Vk, 1u);
  return ((0 == iRc1) && (0 == iRc2)) ? 0 : -1;
}

static int yw_br__inject_ctrl_combo(dm_io yw_linux_kvm_t *pstKvm, dm_in uint32_t u32Vk)
{
  int iRc0 = yw_br__inject_key(pstKvm, YW_BRIDGE_VK_LCTRL, 0u);
  int iRc1 = yw_br__inject_key(pstKvm, u32Vk, 0u);
  int iRc2 = yw_br__inject_key(pstKvm, u32Vk, 1u);
  int iRc3 = yw_br__inject_key(pstKvm, YW_BRIDGE_VK_LCTRL, 1u);
  return ((0 == iRc0) && (0 == iRc1) && (0 == iRc2) && (0 == iRc3)) ? 0 : -1;
}

static int yw_br__write_all_fd(dm_in int iFd, dm_in const char *pcBuf, dm_in size_t uLen)
{
  size_t uOff = 0u;

  while (uOff < uLen)
  {
    ssize_t nWr = write(iFd, pcBuf + uOff, uLen - uOff);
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
      return -1;
    }
  }
  return 0;
}

yw_tray_p2_bridge_t *yw_tray_p2_bridge_create(dm_io yw_linux_ipc_t *pstIpc,
                                              dm_in const char *pcSelfExe)
{
  yw_tray_p2_bridge_t *pstBr = (yw_tray_p2_bridge_t *)calloc(1u, sizeof(*pstBr));
  yw_linux_kvm_ops_st stKvmOps;

  if (NULL == pstBr)
  {
    return NULL;
  }
  pstBr->pstIpc = pstIpc;
  yw_br__copy_str(pstBr->acSelfExe, sizeof(pstBr->acSelfExe), pcSelfExe);
  pstBr->pstClip = yw_linux_share_clip_create(pstIpc, NULL);
  memset(&stKvmOps, 0, sizeof(stKvmOps));
  stKvmOps.pfOnEnterRemote = yw_br__kvm_on_enter_remote;
  stKvmOps.pfOnLeaveRemote = yw_br__kvm_on_leave_remote;
  stKvmOps.pfOnForwardInput = yw_br__kvm_on_forward_input;
  stKvmOps.pfOnTakeBack = yw_br__kvm_on_take_back;
  stKvmOps.pvUser = pstBr;
  pstBr->pstKvm = yw_linux_kvm_create(&stKvmOps, NULL, DM_TRUE);
  yw_br__sync_display_rect(pstBr);
  return pstBr;
}

void yw_tray_p2_bridge_destroy(dm_io yw_tray_p2_bridge_t *pstBr)
{
  if (NULL == pstBr)
  {
    return;
  }
  yw_linux_share_clip_destroy(pstBr->pstClip);
  pstBr->pstClip = NULL;
  yw_linux_kvm_destroy(pstBr->pstKvm);
  pstBr->pstKvm = NULL;
  free(pstBr);
}

void yw_tray_p2_bridge_fill_ext_cbs(dm_io yw_tray_p2_bridge_t *pstBr,
                                    dm_out yw_tray_p2_ext_cbs_st *pstCbs)
{
  if (NULL == pstCbs)
  {
    return;
  }
  memset(pstCbs, 0, sizeof(*pstCbs));
  if (NULL == pstBr)
  {
    return;
  }
  pstCbs->pfOnCaptureTrigger = yw_br__on_capture_trigger;
  pstCbs->pfOnCaptureEnabledChanged = yw_br__on_capture_enabled;
  pstCbs->pfOnCaptureDirChanged = yw_br__on_capture_dir;
  pstCbs->pfOnKvmOptsChanged = yw_br__on_kvm_opts;
  pstCbs->pfOnPeerPlaced = yw_br__on_peer_placed;
  pstCbs->pvUser = pstBr;
}

void yw_tray_p2_bridge_on_share_event(dm_io yw_tray_p2_bridge_t *pstBr,
                                      dm_in const yw_shell_share_ev_st *pstEv)
{
  if ((NULL == pstBr) || (NULL == pstEv))
  {
    return;
  }
  if (((uint8)YW_SHARE_EV_CLIP_APPLY == pstEv->u8Kind) ||
      ((uint8)YW_SHARE_EV_CLIP_RESTORE == pstEv->u8Kind))
  {
    if (NULL != pstBr->pstClip)
    {
      yw_linux_share_clip_on_share_event(pstBr->pstClip, pstEv);
    }
  }
  else if (((uint8)YW_SHARE_EV_DISC == pstEv->u8Kind) ||
           ((uint8)YW_SHARE_EV_STALLED == pstEv->u8Kind))
  {
    if (((uint8)YW_SHARE_EV_DISC == pstEv->u8Kind) && (NULL != pstBr->pstClip))
    {
      yw_linux_share_clip_on_share_event(pstBr->pstClip, pstEv);
    }
    if (NULL != pstBr->pstKvm)
    {
      yw_linux_kvm_on_remote_leave(pstBr->pstKvm);
    }
    if ((0u != pstBr->bKvmControlling) &&
        (('\0' == pstEv->acPeerId[0]) || (0 == strcmp(pstBr->acActiveRemotePeer, pstEv->acPeerId))))
    {
      pstBr->bKvmControlling = 0u;
      pstBr->acActiveRemotePeer[0] = '\0';
      (void)fprintf(stderr, "yiwei_tray: kvm remote session cleared on ev=%u peer=%s\n",
                    (unsigned int)pstEv->u8Kind, pstEv->acPeerId);
    }
  }
  else if (((uint8)YW_SHARE_EV_CONN == pstEv->u8Kind) ||
           ((uint8)YW_SHARE_EV_GROUP == pstEv->u8Kind) ||
           ((uint8)YW_SHARE_EV_LAYOUT == pstEv->u8Kind))
  {
    yw_br__sync_display_rect(pstBr);
    if (((uint8)YW_SHARE_EV_CONN == pstEv->u8Kind) && (0u != pstBr->bActiveKm) &&
        (NULL != pstBr->pstKvm))
    {
      (void)yw_linux_kvm_open_inject_session(pstBr->pstKvm);
    }
  }
  else if ((uint8)YW_SHARE_EV_PERM_STATE == pstEv->u8Kind)
  {
    if (NULL != pstBr->pstKvm)
    {
      if (0u == pstEv->u8KmTrusted)
      {
        yw_linux_kvm_on_remote_leave(pstBr->pstKvm);
        yw_linux_kvm_close_inject_session(pstBr->pstKvm);
      }
      else if (0u != pstBr->bActiveKm)
      {
        (void)yw_linux_kvm_open_inject_session(pstBr->pstKvm);
      }
    }
    (void)fprintf(stderr, "yiwei_tray: kvm perm state trusted=%u\n",
                  (unsigned int)pstEv->u8KmTrusted);
  }
}

void yw_tray_p2_bridge_trigger_capture(dm_io yw_tray_p2_bridge_t *pstBr, dm_in uint8_t u8Mode)
{
  int32 i32St = -1;
  int iRc = -1;

  if ((NULL == pstBr) || (0u == u8Mode))
  {
    return;
  }
  if (NULL != pstBr->pstIpc)
  {
    iRc = yw_shell_p2_cap_trigger(yw_linux_ipc_raw(pstBr->pstIpc), u8Mode, &i32St,
                                  YW_SHELL_P2_TIMEOUT_MS);
  }
  if ((DM_PLUG_OK != iRc) || (0 != i32St))
  {
    yw_br__spawn_capture_standalone(pstBr, u8Mode);
  }
}

int yw_tray_p2_bridge_inject_orb_cmd(dm_io yw_tray_p2_bridge_t *pstBr,
                                     dm_in yw_linux_ctl_cmd_et eCmd)
{
  if ((NULL == pstBr) || (NULL == pstBr->pstKvm))
  {
    return -1;
  }
  if (0 != yw_linux_kvm_open_inject_session(pstBr->pstKvm))
  {
    (void)fprintf(stderr, "yiwei_tray: orb key inject skipped (no RemoteDesktop session)\n");
    return -1;
  }
  if (YW_LNX_CTL_CMD_ORB_DEL == eCmd)
  {
    return yw_br__inject_tap(pstBr->pstKvm, YW_BRIDGE_VK_BACKSPACE);
  }
  if (YW_LNX_CTL_CMD_ORB_DEL_WORD == eCmd)
  {
    return yw_br__inject_ctrl_combo(pstBr->pstKvm, YW_BRIDGE_VK_BACKSPACE);
  }
  if (YW_LNX_CTL_CMD_ORB_UNDO == eCmd)
  {
    return yw_br__inject_ctrl_combo(pstBr->pstKvm, YW_BRIDGE_VK_Z);
  }
  if (YW_LNX_CTL_CMD_ORB_ENTER == eCmd)
  {
    return yw_br__inject_tap(pstBr->pstKvm, YW_BRIDGE_VK_RETURN);
  }
  return -1;
}

typedef struct yw_br_json_buf
{
  char *pcBuf;
  size_t uCap;
  size_t uPos;
  int iErr;
} yw_br_json_buf_st;

static void yw_br__jbuf_put_raw(dm_io yw_br_json_buf_st *pstJ, dm_in const char *pcData,
                                dm_in size_t uLen)
{
  if ((NULL == pstJ) || (0 != pstJ->iErr))
  {
    return;
  }
  if ((uLen + 1u) > (pstJ->uCap - pstJ->uPos))
  {
    pstJ->iErr = -1;
    return;
  }
  if (uLen > 0u)
  {
    memcpy(pstJ->pcBuf + pstJ->uPos, pcData, uLen);
    pstJ->uPos += uLen;
  }
  pstJ->pcBuf[pstJ->uPos] = '\0';
}

static void yw_br__jbuf_puts(dm_io yw_br_json_buf_st *pstJ, dm_in const char *pcLit)
{
  if (NULL != pcLit)
  {
    yw_br__jbuf_put_raw(pstJ, pcLit, strlen(pcLit));
  }
}

static void yw_br__jbuf_put_bool(dm_io yw_br_json_buf_st *pstJ, dm_in uint8_t bVal)
{
  yw_br__jbuf_puts(pstJ, (0u != bVal) ? "true" : "false");
}

static void yw_br__jbuf_put_u32(dm_io yw_br_json_buf_st *pstJ, dm_in uint32_t u32Val)
{
  char acNum[16];
  int iWr = snprintf(acNum, sizeof(acNum), "%u", (unsigned int)u32Val);
  if (iWr > 0)
  {
    yw_br__jbuf_put_raw(pstJ, acNum, (size_t)iWr);
  }
}

static void yw_br__jbuf_put_str(dm_io yw_br_json_buf_st *pstJ, dm_in const char *pcSrc,
                                dm_in size_t uMaxSrcBytes)
{
  size_t uLen = 0u;
  size_t uI = 0u;

  yw_br__jbuf_put_raw(pstJ, "\"", 1u);
  if ((NULL != pcSrc) && ('\0' != pcSrc[0]))
  {
    uLen = strlen(pcSrc);
    if ((uMaxSrcBytes > 0u) && (uLen > uMaxSrcBytes))
    {
      uLen = uMaxSrcBytes;
      while ((uLen > 0u) && (0x80u == (((uint8_t)pcSrc[uLen]) & 0xC0u)))
      {
        uLen--;
      }
    }
    for (uI = 0u; (uI < uLen) && (0 == pstJ->iErr); uI++)
    {
      unsigned char u8Ch = (unsigned char)pcSrc[uI];
      if ('"' == u8Ch)
      {
        yw_br__jbuf_put_raw(pstJ, "\\\"", 2u);
      }
      else if ('\\' == u8Ch)
      {
        yw_br__jbuf_put_raw(pstJ, "\\\\", 2u);
      }
      else if ('\b' == u8Ch)
      {
        yw_br__jbuf_put_raw(pstJ, "\\b", 2u);
      }
      else if ('\f' == u8Ch)
      {
        yw_br__jbuf_put_raw(pstJ, "\\f", 2u);
      }
      else if ('\n' == u8Ch)
      {
        yw_br__jbuf_put_raw(pstJ, "\\n", 2u);
      }
      else if ('\r' == u8Ch)
      {
        yw_br__jbuf_put_raw(pstJ, "\\r", 2u);
      }
      else if ('\t' == u8Ch)
      {
        yw_br__jbuf_put_raw(pstJ, "\\t", 2u);
      }
      else if (u8Ch < 0x20u)
      {
        char acEsc[8];
        int iWr = snprintf(acEsc, sizeof(acEsc), "\\u%04x", (unsigned int)u8Ch);
        if (iWr > 0)
        {
          yw_br__jbuf_put_raw(pstJ, acEsc, (size_t)iWr);
        }
      }
      else
      {
        char cRaw = (char)u8Ch;
        yw_br__jbuf_put_raw(pstJ, &cRaw, 1u);
      }
    }
  }
  yw_br__jbuf_put_raw(pstJ, "\"", 1u);
}

int yw_tray_p2_bridge_write_orb_state(dm_in const yw_tray_orb_state_st *pstState)
{
  char acFinal[512];
  char acDir[512];
  char acTmp[560];
  char *pcSlash = NULL;
  char *pcJsonBuf = NULL;
  yw_br_json_buf_st stJ;
  uint8_t u8Vst = 0u;
  uint8_t u8Lvl = 0u;
  const char *pcCopyFull = "";
  int iFd = -1;

  if (NULL == pstState)
  {
    return -1;
  }
  if (0 != yw_tray_panel_data_file_path("orb_state.json", acFinal, sizeof(acFinal)))
  {
    return -1;
  }
  yw_br__copy_str(acDir, sizeof(acDir), acFinal);
  pcSlash = strrchr(acDir, '/');
  if ((NULL != pcSlash) && (pcSlash != acDir))
  {
    *pcSlash = '\0';
    (void)g_mkdir_with_parents(acDir, 0700);
  }
  if ((uint8_t)YW_LNX_VST_REC == pstState->u8VoiceState)
  {
    u8Vst = 1u;
  }
  else if ((uint8_t)YW_LNX_VST_ASR == pstState->u8VoiceState)
  {
    u8Vst = 2u;
  }
  u8Lvl = (pstState->u8AudioLevel > 100u) ? 100u : pstState->u8AudioLevel;
  if (((YW_SHELL_VBAR_MODE_COPY_PENDING == pstState->stVbar.eMode) ||
       (YW_SHELL_VBAR_MODE_COPY_COPIED == pstState->stVbar.eMode)) &&
      (NULL != pstState->pcCopyFullText))
  {
    pcCopyFull = pstState->pcCopyFullText;
  }

  pcJsonBuf = (char *)calloc(1u, 32768u);
  if (NULL == pcJsonBuf)
  {
    return -1;
  }
  stJ.pcBuf = pcJsonBuf;
  stJ.uCap = 32768u;
  stJ.uPos = 0u;
  stJ.iErr = 0;

  yw_br__jbuf_puts(&stJ, "{\"visible\":");
  yw_br__jbuf_put_bool(&stJ, pstState->bVisible);
  yw_br__jbuf_puts(&stJ, ",\"lang\":");
  yw_br__jbuf_put_u32(&stJ, (uint32_t)pstState->u8Lang);
  yw_br__jbuf_puts(&stJ, ",\"voice_state\":");
  yw_br__jbuf_put_u32(&stJ, (uint32_t)u8Vst);
  yw_br__jbuf_puts(&stJ, ",\"audio_level\":");
  yw_br__jbuf_put_u32(&stJ, (uint32_t)u8Lvl);
  yw_br__jbuf_puts(&stJ, ",\"recording\":");
  yw_br__jbuf_put_bool(&stJ, (1u == u8Vst) ? 1u : 0u);
  yw_br__jbuf_puts(&stJ, ",\"asr\":");
  yw_br__jbuf_put_bool(&stJ, (2u == u8Vst) ? 1u : 0u);
  yw_br__jbuf_puts(&stJ, ",\"badge_primary\":");
  yw_br__jbuf_put_u32(&stJ, (uint32_t)pstState->u8BadgePrimary);
  yw_br__jbuf_puts(&stJ, ",\"badge_dot_hex\":");
  yw_br__jbuf_put_str(&stJ, pstState->acBadgeDotHex, sizeof(pstState->acBadgeDotHex) - 1u);
  yw_br__jbuf_puts(&stJ, ",\"vbar\":{\"mode\":");
  yw_br__jbuf_put_u32(&stJ, (uint32_t)pstState->stVbar.eMode);
  yw_br__jbuf_puts(&stJ, ",\"show_pill\":");
  yw_br__jbuf_put_bool(&stJ, pstState->stVbar.bShowPill);
  yw_br__jbuf_puts(&stJ, ",\"show_bubble\":");
  yw_br__jbuf_put_bool(&stJ, pstState->stVbar.bShowBubble);
  yw_br__jbuf_puts(&stJ, ",\"pill_text\":");
  yw_br__jbuf_put_str(&stJ, pstState->stVbar.acPillText, sizeof(pstState->stVbar.acPillText) - 1u);
  yw_br__jbuf_puts(&stJ, ",\"bubble_text\":");
  yw_br__jbuf_put_str(&stJ, pstState->stVbar.acBubbleText,
                      sizeof(pstState->stVbar.acBubbleText) - 1u);
  yw_br__jbuf_puts(&stJ, ",\"action_label\":");
  yw_br__jbuf_put_str(&stJ, pstState->stVbar.acActionLabel,
                      sizeof(pstState->stVbar.acActionLabel) - 1u);
  yw_br__jbuf_puts(&stJ, ",\"copy_verified\":");
  yw_br__jbuf_put_bool(&stJ, pstState->stVbar.bCopyVerified);
  yw_br__jbuf_puts(&stJ, ",\"auto_hide_ms\":");
  yw_br__jbuf_put_u32(&stJ, pstState->stVbar.u32AutoHideMs);
  yw_br__jbuf_puts(&stJ, ",\"copy_full_text\":");
  yw_br__jbuf_put_str(&stJ, pcCopyFull, YW_TRAY_ORB_COPY_TEXT_MAX);
  yw_br__jbuf_puts(&stJ, "}}\n");

  if ((0 != stJ.iErr) ||
      (snprintf(acTmp, sizeof(acTmp), "%s.tmp.%lu", acFinal, (unsigned long)getpid()) >=
       (int)sizeof(acTmp)))
  {
    free(pcJsonBuf);
    return -1;
  }
  iFd = open(acTmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
  if (iFd < 0)
  {
    free(pcJsonBuf);
    return -1;
  }
  if ((0 != fchmod(iFd, 0600)) || (0 != yw_br__write_all_fd(iFd, stJ.pcBuf, stJ.uPos)))
  {
    (void)close(iFd);
    (void)unlink(acTmp);
    free(pcJsonBuf);
    return -1;
  }
  (void)close(iFd);
  free(pcJsonBuf);
  if (0 != rename(acTmp, acFinal))
  {
    (void)unlink(acTmp);
    return -1;
  }
  return 0;
}

static int yw_br__file_nonempty(dm_in const char *pcPath)
{
  struct stat st;

  if ((NULL == pcPath) || ('\0' == pcPath[0]))
  {
    return 0;
  }
  return ((0 == stat(pcPath, &st)) && S_ISREG(st.st_mode) && (st.st_size > 0)) ? 1 : 0;
}

static uint8_t yw_br__probe_qwen3_ready(dm_in const char *pcModelDir)
{
  static const char *const s_apcReqFiles[] = {
      "conv_frontend.onnx",
      "encoder.int8.onnx",
      "decoder.int8.onnx",
      "tokenizer/vocab.json",
  };
  char acPath[640];
  size_t uI = 0u;

  if ((NULL == pcModelDir) || ('\0' == pcModelDir[0]))
  {
    return 0u;
  }
  for (uI = 0u; uI < (sizeof(s_apcReqFiles) / sizeof(s_apcReqFiles[0])); uI++)
  {
    int iWr = snprintf(acPath, sizeof(acPath), "%s/%s/%s", pcModelDir, YW_SHELL_MODEL_DIR_QWEN3,
                       s_apcReqFiles[uI]);
    if ((iWr <= 0) || ((size_t)iWr >= sizeof(acPath)) || (0 == yw_br__file_nonempty(acPath)))
    {
      return 0u;
    }
  }
  return 1u;
}

static uint8_t yw_br__probe_sensevoice_ready(dm_in const char *pcModelDir)
{
  char acPath[640];
  int iWr = 0;

  if ((NULL == pcModelDir) || ('\0' == pcModelDir[0]))
  {
    return 0u;
  }
  iWr = snprintf(acPath, sizeof(acPath), "%s/%s/tokens.txt", pcModelDir,
                 YW_SHELL_MODEL_DIR_SENSEVOICE);
  if ((iWr <= 0) || ((size_t)iWr >= sizeof(acPath)) || (0 == yw_br__file_nonempty(acPath)))
  {
    return 0u;
  }
  iWr = snprintf(acPath, sizeof(acPath), "%s/%s/model.int8.onnx", pcModelDir,
                 YW_SHELL_MODEL_DIR_SENSEVOICE);
  if ((iWr > 0) && ((size_t)iWr < sizeof(acPath)) && (0 != yw_br__file_nonempty(acPath)))
  {
    return 1u;
  }
  iWr = snprintf(acPath, sizeof(acPath), "%s/%s/model.onnx", pcModelDir,
                 YW_SHELL_MODEL_DIR_SENSEVOICE);
  if ((iWr > 0) && ((size_t)iWr < sizeof(acPath)) && (0 != yw_br__file_nonempty(acPath)))
  {
    return 1u;
  }
  return 0u;
}

int yw_tray_p2_bridge_format_toolbox_json(dm_in const yw_tray_toolbox_state_in_st *pstIn,
                                          dm_out char *pcOut, dm_in size_t uCap)
{
  yw_br_json_buf_st stJ;
  char acDefModelDir[512];
  char acRemPath[512];
  char acRemLabel[128];
  const char *pcModelDir = NULL;
  const char *pcRemPath = NULL;
  const char *pcCapHk = "ctrl+shift+a";
  const char *pcAsrTok = "auto";
  yw_shell_asr_model_pref_et ePref = YW_SHELL_ASR_PREF_AUTO;
  yw_shell_remote_asr_cfg_st stRem;
  uint8_t bQwen3Ready = 0u;
  uint8_t bSvReady = 0u;
  uint8_t bRemConfigured = 0u;
  uint8_t bRemEnabled = 0u;
  uint8_t u8Lang = 0u;
  uint32_t uI = 0u;
  uint32_t uAddedMics = 0u;

  if ((NULL == pstIn) || (NULL == pcOut) || (uCap < 256u))
  {
    return -1;
  }
  pcOut[0] = '\0';
  acDefModelDir[0] = '\0';
  acRemPath[0] = '\0';
  acRemLabel[0] = '\0';

  if ((NULL != pstIn->pcCapHotkey) && ('\0' != pstIn->pcCapHotkey[0]))
  {
    pcCapHk = pstIn->pcCapHotkey;
  }
  u8Lang = (pstIn->u8VoiceLang <= 2u) ? pstIn->u8VoiceLang : 0u;
  ePref = yw_shell_p1_parse_asr_model_pref(pstIn->pcAsrModel);
  if (YW_SHELL_ASR_PREF_QWEN3 == ePref)
  {
    pcAsrTok = "qwen3";
  }
  else if (YW_SHELL_ASR_PREF_SENSEVOICE == ePref)
  {
    pcAsrTok = "sensevoice";
  }

  if ((NULL != pstIn->pcModelDir) && ('\0' != pstIn->pcModelDir[0]))
  {
    pcModelDir = pstIn->pcModelDir;
  }
  else if (0 == yw_tray_panel_data_file_path("models", acDefModelDir, sizeof(acDefModelDir)))
  {
    pcModelDir = acDefModelDir;
  }
  bQwen3Ready = yw_br__probe_qwen3_ready(pcModelDir);
  bSvReady = yw_br__probe_sensevoice_ready(pcModelDir);

  if ((NULL != pstIn->pcRemoteJsonPath) && ('\0' != pstIn->pcRemoteJsonPath[0]))
  {
    pcRemPath = pstIn->pcRemoteJsonPath;
  }
  else if (0 == yw_tray_panel_data_file_path("asr_remote.json", acRemPath, sizeof(acRemPath)))
  {
    pcRemPath = acRemPath;
  }
  if ((NULL != pcRemPath) && (DM_PLUG_OK == yw_linux_ipc_remote_asr_load_file(pcRemPath, &stRem)))
  {
    int bIsLan = 0;
    if (0 != yw_shell_remote_asr_format_menu_label(&stRem, &bIsLan, acRemLabel, sizeof(acRemLabel)))
    {
      bRemConfigured = 1u;
      bRemEnabled = (0 != stRem.bEnabled) ? 1u : 0u;
    }
  }

  stJ.pcBuf = pcOut;
  stJ.uCap = uCap;
  stJ.uPos = 0u;
  stJ.iErr = 0;

  yw_br__jbuf_puts(&stJ, "{\"cap_enabled\":");
  yw_br__jbuf_put_bool(&stJ, pstIn->bCapEnabled);
  yw_br__jbuf_puts(&stJ, ",\"cap_hotkey\":");
  yw_br__jbuf_put_str(&stJ, pcCapHk, 63u);
  yw_br__jbuf_puts(&stJ, ",\"voice_lang\":");
  yw_br__jbuf_put_u32(&stJ, (uint32_t)u8Lang);
  yw_br__jbuf_puts(&stJ, ",\"mic_dev\":");
  yw_br__jbuf_put_str(&stJ, (NULL != pstIn->pcMicDev) ? pstIn->pcMicDev : "", 127u);
  yw_br__jbuf_puts(&stJ, ",\"mics\":[");
  if (NULL != pstIn->pstMics)
  {
    uint32_t uCnt = (pstIn->pstMics->u32Count <= YW_IPC_AUDIO_DEV_MAX) ? pstIn->pstMics->u32Count
                                                                       : YW_IPC_AUDIO_DEV_MAX;
    for (uI = 0u; (uI < uCnt) && (0 == stJ.iErr); uI++)
    {
      const yw_shell_p1_audio_dev_st *pstDev = &pstIn->pstMics->astDevs[uI];
      if ('\0' == pstDev->acName[0])
      {
        continue;
      }
      if ((stJ.uCap - stJ.uPos) < 512u)
      {
        break;
      }
      if (uAddedMics > 0u)
      {
        yw_br__jbuf_put_raw(&stJ, ",", 1u);
      }
      yw_br__jbuf_puts(&stJ, "{\"name\":");
      yw_br__jbuf_put_str(&stJ, pstDev->acName, sizeof(pstDev->acName) - 1u);
      yw_br__jbuf_puts(&stJ, ",\"default\":");
      yw_br__jbuf_put_bool(&stJ, pstDev->u8IsDefault);
      yw_br__jbuf_put_raw(&stJ, "}", 1u);
      uAddedMics++;
    }
  }
  yw_br__jbuf_puts(&stJ, "],\"asr_model\":");
  yw_br__jbuf_put_str(&stJ, pcAsrTok, 31u);
  yw_br__jbuf_puts(&stJ, ",\"qwen3_ready\":");
  yw_br__jbuf_put_bool(&stJ, bQwen3Ready);
  yw_br__jbuf_puts(&stJ, ",\"sensevoice_ready\":");
  yw_br__jbuf_put_bool(&stJ, bSvReady);
  yw_br__jbuf_puts(&stJ, ",\"remote_configured\":");
  yw_br__jbuf_put_bool(&stJ, bRemConfigured);
  yw_br__jbuf_puts(&stJ, ",\"remote_enabled\":");
  yw_br__jbuf_put_bool(&stJ, bRemEnabled);
  yw_br__jbuf_puts(&stJ, ",\"remote_label\":");
  yw_br__jbuf_put_str(&stJ, acRemLabel, sizeof(acRemLabel) - 1u);
  yw_br__jbuf_put_raw(&stJ, "}", 1u);

  if (0 != stJ.iErr)
  {
    pcOut[0] = '\0';
    return -1;
  }
  return 0;
}

int yw_tray_p2_bridge_set_remote_asr_enabled(dm_in uint8_t bEnabled)
{
  char acPath[512];
  char acErr[192];
  yw_shell_remote_asr_cfg_st stCfg;
  int iLoadRc = 0;
  int iWant = (0u != bEnabled) ? 1 : 0;

  if (0 != yw_tray_panel_data_file_path("asr_remote.json", acPath, sizeof(acPath)))
  {
    return YW_TRAY_REM_ERR_IO;
  }
  iLoadRc = yw_linux_ipc_remote_asr_load_file(acPath, &stCfg);
  if (DM_PLUG_OK != iLoadRc)
  {
    return (0 == iWant) ? YW_TRAY_REM_OK : YW_TRAY_REM_ERR_NOT_CFG;
  }
  if (0 != iWant)
  {
    acErr[0] = '\0';
    if (('\0' == stCfg.acEndpointUrl[0]) ||
        (0 == yw_shell_remote_asr_validate_url(stCfg.acEndpointUrl, acErr, sizeof(acErr))))
    {
      return YW_TRAY_REM_ERR_NOT_CFG;
    }
  }
  if (((0 != stCfg.bEnabled) ? 1 : 0) == iWant)
  {
    return YW_TRAY_REM_OK;
  }
  stCfg.bEnabled = iWant;
  acErr[0] = '\0';
  if (DM_PLUG_OK != yw_linux_ipc_remote_asr_save_file(acPath, &stCfg, acErr, sizeof(acErr)))
  {
    return YW_TRAY_REM_ERR_IO;
  }
  return YW_TRAY_REM_OK;
}
