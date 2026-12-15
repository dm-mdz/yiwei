/**
 ******************************************************************************
 * @file    yw_share_ctrl.c
 * @brief   1024 槽无锁 SPSC 环（acquire/release）、跨屏状态机与纯 IPC 剪贴板协调实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#define DM_LOG_MOD "yiwei.share.ctrl"
#include "yw_share_ctrl.h"
#include "../proto/yw_ipc_proto.h"
#include <dm.h>
#include <dm/frame.h>
#include <dm/fs_util.h>
#include <dm/mem.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#define YW__RMASK (YW_SHARE_RING_CAP - 1u)
#define YW__DMAX YW_SHARE_KEY_TRACK_MAX

struct yw_share_ring
{
  yw_share_in_ev_st astSlots[YW_SHARE_RING_CAP];
  _Atomic uint32 u32Head, u32Tail;
  yw_share_wake_cb pfWake;
  void *pvUser;
};
int yw_share_ring_create(dm_in yw_share_wake_cb pfW, dm_io void *pU, dm_out yw_share_ring_t **ppO)
{
  yw_share_ring_t *pR =
      ppO ? (yw_share_ring_t *)dm_calloc_tag(1u, sizeof(*pR), YW_MEM_TAG_SHARE) : NULL;
  return pR ? (atomic_init(&pR->u32Head, 0u), atomic_init(&pR->u32Tail, 0u), pR->pfWake = pfW,
               pR->pvUser = pU, *ppO = pR, DM_SUCCESS)
            : (ppO ? DM_ALLOC : DM_INVALID);
}
void yw_share_ring_destroy(dm_io yw_share_ring_t *pR)
{
  dm_free_tag(pR);
}
bool_t yw_share_ring_push(dm_io yw_share_ring_t *pR, dm_in const yw_share_in_ev_st *pEv)
{
  uint32 uH = pR ? atomic_load_explicit(&pR->u32Head, memory_order_relaxed) : 0u;
  uint32 uT = pR ? atomic_load_explicit(&pR->u32Tail, memory_order_acquire) : 0u;
  return (pR && pEv && ((uH - uT) < YW_SHARE_RING_CAP))
             ? (pR->astSlots[uH & YW__RMASK] = *pEv,
                atomic_store_explicit(&pR->u32Head, uH + 1u, memory_order_release),
                (void)((NULL != pR->pfWake) ? (pR->pfWake(pR->pvUser), 0) : 0), DM_TRUE)
             : DM_FALSE;
}
bool_t yw_share_ring_pop(dm_io yw_share_ring_t *pR, dm_out yw_share_in_ev_st *pOut)
{
  uint32 uT = pR ? atomic_load_explicit(&pR->u32Tail, memory_order_relaxed) : 0u;
  uint32 uH = pR ? atomic_load_explicit(&pR->u32Head, memory_order_acquire) : 0u;
  return (pR && pOut && (uT != uH))
             ? (*pOut = pR->astSlots[uT & YW__RMASK],
                atomic_store_explicit(&pR->u32Tail, uT + 1u, memory_order_release), DM_TRUE)
             : DM_FALSE;
}
uint32 yw_share_ring_size(dm_in const yw_share_ring_t *pR)
{
  return pR ? (atomic_load_explicit(&pR->u32Head, memory_order_acquire) -
               atomic_load_explicit(&pR->u32Tail, memory_order_acquire))
            : 0u;
}
struct yw_share_ctrl
{
  char acStageDir[512], aacNbr[5][33], acActivePeer[33];
  yw_share_ctrl_ops_st stOps;
  yw_share_ctrl_mode_et eMode;
  yw_share_edge_et ePushEdge;
  bool_t bKm, bTakeBack, bEdgeGuard, bTrusted, bSecureInput, bRemoteClipApplied;
  int32 i32MinX, i32MinY, i32MaxX, i32MaxY, i32InjX, i32InjY;
  uint64 u64EdgeStartMs, u64LastHbMs, au64EscMs[3];
  uint32 u32EscCnt, u32RemoteMods, au32LocalDown[YW__DMAX], u32LocalDownCnt;
  uint32 au32RemoteDown[YW__DMAX], u32RemoteDownCnt;
  uint32 au32InjDown[YW__DMAX], u32InjDownCnt;
  uint16 u16LocalBtnMask, u16RemoteBtnMask, u16InjBtnMask;
  uint32 u32LocalClipNo, u32RemoteClipNo;
};
int yw_share_ctrl_create(dm_in const char *pDir, dm_in const yw_share_ctrl_ops_st *pO,
                         dm_out yw_share_ctrl_t **ppO)
{
  yw_share_ctrl_t *pC =
      ppO ? (yw_share_ctrl_t *)dm_calloc_tag(1u, sizeof(*pC), YW_MEM_TAG_SHARE) : NULL;
  return pC ? (pC->bKm = pC->bTakeBack = pC->bEdgeGuard = DM_TRUE, pC->i32MaxX = 1920,
               pC->i32MaxY = 1080,
               (void)snprintf(pC->acStageDir, sizeof(pC->acStageDir), "%s", pDir ? pDir : ""),
               (void)(pO ? (pC->stOps = *pO, 0) : 0), *ppO = pC, DM_SUCCESS)
            : (ppO ? DM_ALLOC : DM_INVALID);
}
void yw_share_ctrl_destroy(dm_io yw_share_ctrl_t *pC)
{
  (void)((pC && pC->acStageDir[0]) ? dm_fs_rm_rf(pC->acStageDir) : 0);
  dm_free_tag(pC);
}
void yw_share_ctrl_set_opts(dm_io yw_share_ctrl_t *pC, dm_in bool_t bKm, dm_in bool_t bTb,
                            dm_in bool_t bEg)
{
  (void)(pC ? (pC->bKm = bKm, pC->bTakeBack = bTb, pC->bEdgeGuard = bEg, 0) : 0);
}
void yw_share_ctrl_set_perms(dm_io yw_share_ctrl_t *pC, dm_in bool_t bTr, dm_in bool_t bSec)
{
  (void)(pC ? (pC->bTrusted = bTr, pC->bSecureInput = bSec, 0) : 0);
}
void yw_share_ctrl_set_displays(dm_io yw_share_ctrl_t *pC, dm_in const yw_share_rect_st *pR,
                                dm_in uint32 uCnt)
{
  uint32 i = 0u;
  for (i = 0u; pC && pR && (i < uCnt) && (i < YW_SHARE_DISPLAY_MAX); i++)
  {
    int32 rx = pR[i].i32X + pR[i].i32W;
    int32 ry = pR[i].i32Y + pR[i].i32H;
    pC->i32MinX = ((!i) || (pR[i].i32X < pC->i32MinX)) ? pR[i].i32X : pC->i32MinX;
    pC->i32MinY = ((!i) || (pR[i].i32Y < pC->i32MinY)) ? pR[i].i32Y : pC->i32MinY;
    pC->i32MaxX = ((!i) || (rx > pC->i32MaxX)) ? rx : pC->i32MaxX;
    pC->i32MaxY = ((!i) || (ry > pC->i32MaxY)) ? ry : pC->i32MaxY;
  }
}
void yw_share_ctrl_set_neighbor(dm_io yw_share_ctrl_t *pC, dm_in yw_share_edge_et eE,
                                dm_in const char *pId)
{
  (void)((pC && (eE >= YW_EDGE_LEFT) && (eE <= YW_EDGE_BOTTOM))
             ? snprintf(pC->aacNbr[eE], sizeof(pC->aacNbr[eE]), "%s", pId ? pId : "")
             : 0);
}
yw_share_ctrl_mode_et yw_share_ctrl_mode(dm_in const yw_share_ctrl_t *pC)
{
  return pC ? pC->eMode : YW_CTRL_LOCAL;
}
void yw_share_ctrl_active_peer(dm_in const yw_share_ctrl_t *pC, dm_out char aId[33])
{
  if (NULL == aId)
  {
    return;
  }
  aId[0] = '\0';
  if ((NULL != pC) && (YW_CTRL_LOCAL != pC->eMode))
  {
    (void)snprintf(aId, 33u, "%s", pC->acActivePeer);
  }
}
static int32 yw__clamp_i32(int64 iVal, int32 iLo, int32 iHi)
{
  if (iVal < (int64)iLo)
  {
    return iLo;
  }
  if (iVal > (int64)iHi)
  {
    return iHi;
  }
  return (int32)iVal;
}
void yw_share_ctrl_anchor_pos(dm_in const yw_share_ctrl_t *pC, dm_out int32 *piX, dm_out int32 *piY)
{
  int32 iX = 960;
  int32 iY = 540;
  if (NULL != pC)
  {
    iX = pC->i32MinX + ((pC->i32MaxX - pC->i32MinX) / 2);
    iY = pC->i32MinY + ((pC->i32MaxY - pC->i32MinY) / 2);
  }
  if (NULL != piX)
  {
    *piX = iX;
  }
  if (NULL != piY)
  {
    *piY = iY;
  }
}
void yw_share_ctrl_entry_pos(dm_in const yw_share_ctrl_t *pC, dm_in yw_share_edge_et eFromEdge,
                             dm_in uint16 u16Permille, dm_out int32 *piX, dm_out int32 *piY)
{
  int32 iMinX = pC ? pC->i32MinX : 0;
  int32 iMinY = pC ? pC->i32MinY : 0;
  int32 iMaxX = (pC && (pC->i32MaxX > pC->i32MinX)) ? (pC->i32MaxX - 1) : 1919;
  int32 iMaxY = (pC && (pC->i32MaxY > pC->i32MinY)) ? (pC->i32MaxY - 1) : 1079;
  int32 iW = (iMaxX > iMinX) ? (iMaxX - iMinX) : 1;
  int32 iH = (iMaxY > iMinY) ? (iMaxY - iMinY) : 1;
  uint16 uPm = (u16Permille > 1000u) ? 1000u : u16Permille;
  int32 iX = iMinX + (iW / 2);
  int32 iY = iMinY + (iH / 2);

  if (YW_EDGE_RIGHT == eFromEdge)
  {
    iX = iMinX + ((iW > 2) ? 1 : 0);
    iY = iMinY + (int32)(((int64)iH * (int64)uPm) / 1000);
  }
  else if (YW_EDGE_LEFT == eFromEdge)
  {
    iX = iMaxX - ((iW > 2) ? 1 : 0);
    iY = iMinY + (int32)(((int64)iH * (int64)uPm) / 1000);
  }
  else if (YW_EDGE_BOTTOM == eFromEdge)
  {
    iX = iMinX + (int32)(((int64)iW * (int64)uPm) / 1000);
    iY = iMinY + ((iH > 2) ? 1 : 0);
  }
  else if (YW_EDGE_TOP == eFromEdge)
  {
    iX = iMinX + (int32)(((int64)iW * (int64)uPm) / 1000);
    iY = iMaxY - ((iH > 2) ? 1 : 0);
  }
  if (NULL != piX)
  {
    *piX = yw__clamp_i32(iX, iMinX, iMaxX);
  }
  if (NULL != piY)
  {
    *piY = yw__clamp_i32(iY, iMinY, iMaxY);
  }
}
bool_t yw_share_ctrl_step_remote_pos(dm_io yw_share_ctrl_t *pC, dm_in int32 iDx, dm_in int32 iDy,
                                     dm_out int32 *piX, dm_out int32 *piY)
{
  int32 iMaxX = 0;
  int32 iMaxY = 0;
  int64 iNx = 0;
  int64 iNy = 0;
  yw_share_edge_et eBack = YW_EDGE_NONE;

  if (NULL == pC)
  {
    return DM_FALSE;
  }
  iMaxX = (pC->i32MaxX > pC->i32MinX) ? (pC->i32MaxX - 1) : pC->i32MinX;
  iMaxY = (pC->i32MaxY > pC->i32MinY) ? (pC->i32MaxY - 1) : pC->i32MinY;
  iNx = (int64)pC->i32InjX + (int64)iDx;
  iNy = (int64)pC->i32InjY + (int64)iDy;
  if (iNx < (int64)pC->i32MinX)
  {
    eBack = YW_EDGE_LEFT;
  }
  else if (iNx > (int64)iMaxX)
  {
    eBack = YW_EDGE_RIGHT;
  }
  else if (iNy < (int64)pC->i32MinY)
  {
    eBack = YW_EDGE_TOP;
  }
  else if (iNy > (int64)iMaxY)
  {
    eBack = YW_EDGE_BOTTOM;
  }
  if ((YW_EDGE_NONE != eBack) && ('\0' != pC->acActivePeer[0]) &&
      (0 == strcmp(pC->aacNbr[eBack], pC->acActivePeer)))
  {
    return DM_TRUE;
  }
  pC->i32InjX = yw__clamp_i32(iNx, pC->i32MinX, iMaxX);
  pC->i32InjY = yw__clamp_i32(iNy, pC->i32MinY, iMaxY);
  if (NULL != piX)
  {
    *piX = pC->i32InjX;
  }
  if (NULL != piY)
  {
    *piY = pC->i32InjY;
  }
  return DM_FALSE;
}
void yw_share_ctrl_remote_pos(dm_in const yw_share_ctrl_t *pC, dm_out int32 *piX, dm_out int32 *piY)
{
  if (NULL != piX)
  {
    *piX = pC ? pC->i32InjX : 0;
  }
  if (NULL != piY)
  {
    *piY = pC ? pC->i32InjY : 0;
  }
}
static bool_t yw__keyset_op(uint32 auSet[YW__DMAX], uint32 *puCnt, uint32 uK, bool_t bAdd)
{
  uint32 i = 0u;
  if ((NULL == auSet) || (NULL == puCnt) || (0u == uK))
  {
    return DM_FALSE;
  }
  for (i = 0u; i < *puCnt; i++)
  {
    if (auSet[i] == uK)
    {
      if (DM_FALSE == bAdd)
      {
        auSet[i] = auSet[--(*puCnt)];
      }
      return DM_TRUE;
    }
  }
  if ((DM_TRUE == bAdd) && (*puCnt < YW__DMAX))
  {
    auSet[(*puCnt)++] = uK;
  }
  return DM_FALSE;
}
static bool_t yw__down_op(yw_share_ctrl_t *pC, uint32 uK, bool_t bAdd)
{
  return yw__keyset_op(pC->au32LocalDown, &pC->u32LocalDownCnt, uK, bAdd);
}
static uint32 yw__mod_canon_vk(uint32 uVk)
{
  if ((YW_SHARE_VK_LCONTROL == uVk) || (YW_SHARE_VK_RCONTROL == uVk) ||
      (YW_SHARE_VK_CONTROL == uVk))
  {
    return YW_SHARE_VK_LCONTROL;
  }
  if ((YW_SHARE_VK_LSHIFT == uVk) || (YW_SHARE_VK_RSHIFT == uVk) || (YW_SHARE_VK_SHIFT == uVk))
  {
    return YW_SHARE_VK_LSHIFT;
  }
  if ((YW_SHARE_VK_LMENU == uVk) || (YW_SHARE_VK_RMENU == uVk) || (YW_SHARE_VK_MENU == uVk))
  {
    return YW_SHARE_VK_LMENU;
  }
  if ((YW_SHARE_VK_LWIN == uVk) || (YW_SHARE_VK_RWIN == uVk))
  {
    return YW_SHARE_VK_LWIN;
  }
  return 0u;
}
static uint32 yw__mod_bit_for_vk(uint32 uVk)
{
  uint32 uCanon = yw__mod_canon_vk(uVk);
  if (YW_SHARE_VK_LCONTROL == uCanon)
  {
    return YW_SHARE_MOD_CTRL;
  }
  if (YW_SHARE_VK_LSHIFT == uCanon)
  {
    return YW_SHARE_MOD_SHIFT;
  }
  if (YW_SHARE_VK_LMENU == uCanon)
  {
    return YW_SHARE_MOD_ALT;
  }
  if (YW_SHARE_VK_LWIN == uCanon)
  {
    return YW_SHARE_MOD_META;
  }
  return 0u;
}
static void yw__seed_mod_keys(uint32 auSet[YW__DMAX], uint32 *puCnt, uint32 uMods)
{
  if (0u != (uMods & YW_SHARE_MOD_CTRL))
  {
    (void)yw__keyset_op(auSet, puCnt, YW_SHARE_VK_LCONTROL, DM_TRUE);
  }
  if (0u != (uMods & YW_SHARE_MOD_SHIFT))
  {
    (void)yw__keyset_op(auSet, puCnt, YW_SHARE_VK_LSHIFT, DM_TRUE);
  }
  if (0u != (uMods & YW_SHARE_MOD_ALT))
  {
    (void)yw__keyset_op(auSet, puCnt, YW_SHARE_VK_LMENU, DM_TRUE);
  }
  if (0u != (uMods & YW_SHARE_MOD_META))
  {
    (void)yw__keyset_op(auSet, puCnt, YW_SHARE_VK_LWIN, DM_TRUE);
  }
}
static void yw__drain_set_to_act(uint32 auSet[YW__DMAX], uint32 *puCnt, yw_share_ctrl_act_st *pA)
{
  uint32 uI = 0u;
  uint32 uN = (NULL != puCnt) ? *puCnt : 0u;
  if (uN > YW__DMAX)
  {
    uN = YW__DMAX;
  }
  if (NULL != pA)
  {
    pA->u32ReleaseCnt = uN;
    for (uI = 0u; uI < uN; uI++)
    {
      pA->au32ReleaseKeys[uI] = auSet[uI];
    }
  }
  if (NULL != puCnt)
  {
    *puCnt = 0u;
  }
}
static yw_share_edge_et yw__hit_edge(const yw_share_ctrl_t *pC, int32 x, int32 y, uint16 *pPerm)
{
  int32 w = (pC->i32MaxX > pC->i32MinX) ? (pC->i32MaxX - pC->i32MinX) : 1;
  int32 h = (pC->i32MaxY > pC->i32MinY) ? (pC->i32MaxY - pC->i32MinY) : 1;
  yw_share_edge_et e = YW_EDGE_NONE;
  if (((y - pC->i32MinY) > YW_SHARE_EDGE_CORNER_PX) &&
      ((pC->i32MaxY - 1 - y) > YW_SHARE_EDGE_CORNER_PX) &&
      ((x <= pC->i32MinX) || (x >= (pC->i32MaxX - 1))))
  {
    e = (x <= pC->i32MinX) ? YW_EDGE_LEFT : YW_EDGE_RIGHT;
    *pPerm = (uint16)(((int64)(y - pC->i32MinY) * 1000) / h);
  }
  else if (((x - pC->i32MinX) > YW_SHARE_EDGE_CORNER_PX) &&
           ((pC->i32MaxX - 1 - x) > YW_SHARE_EDGE_CORNER_PX) &&
           ((y <= pC->i32MinY) || (y >= (pC->i32MaxY - 1))))
  {
    e = (y <= pC->i32MinY) ? YW_EDGE_TOP : YW_EDGE_BOTTOM;
    *pPerm = (uint16)(((int64)(x - pC->i32MinX) * 1000) / w);
  }
  return ((YW_EDGE_NONE != e) && pC->aacNbr[e][0]) ? e : YW_EDGE_NONE;
}
static uint16 yw__btn_bit(uint16 u16Btn)
{
  return (u16Btn < YW_SHARE_BTN_MAX) ? (uint16)(1u << u16Btn) : 0u;
}
static void yw__leave(yw_share_ctrl_t *pC, yw_share_ctrl_act_st *pA)
{
  pA->bLeaveRemote = DM_TRUE;
  (void)snprintf(pA->acPeerId, sizeof(pA->acPeerId), "%s", pC->acActivePeer);
  yw__drain_set_to_act(pC->au32RemoteDown, &pC->u32RemoteDownCnt, pA);
  pA->u16ReleaseBtns = pC->u16RemoteBtnMask;
  pC->u16RemoteBtnMask = 0u;
  pC->eMode = YW_CTRL_LOCAL;
  pC->u32RemoteMods = pC->u32EscCnt = 0u;
  pC->acActivePeer[0] = '\0';
}
bool_t yw_share_ctrl_on_local(dm_io yw_share_ctrl_t *pC, dm_in const yw_share_in_ev_st *pEv,
                              dm_out yw_share_ctrl_act_st *pA)
{
  if ((!pC) || (!pEv) || (!pA))
  {
    return DM_FALSE;
  }
  memset(pA, 0, sizeof(*pA));
  if ((!pC->bKm) || (!pC->bTrusted) || pC->bSecureInput)
  {
    (void)((YW_CTRL_CONTROLLING == pC->eMode) ? (yw__leave(pC, pA), 0) : 0);
    return DM_FALSE;
  }
  if ((YW_SHARE_IN_KEY == pEv->u8Kind) &&
      ((0u == pEv->u32Key) || (YW_SHARE_KEY_UNKNOWN == pEv->u32Key)))
  {
    if (YW_CTRL_CONTROLLING == pC->eMode)
    {
      pA->bSwallow = DM_TRUE;
      return DM_TRUE;
    }
    return DM_FALSE;
  }
  if ((YW_SHARE_IN_BTN == pEv->u8Kind) && (pEv->u16Btn >= YW_SHARE_BTN_MAX))
  {
    if (YW_CTRL_CONTROLLING == pC->eMode)
    {
      pA->bSwallow = DM_TRUE;
      return DM_TRUE;
    }
    return DM_FALSE;
  }
  if (YW_CTRL_CONTROLLED == pC->eMode)
  {
    int64 dx = (int64)pEv->i32X - (int64)pC->i32InjX;
    int64 dy = (int64)pEv->i32Y - (int64)pC->i32InjY;
    if ((YW_SHARE_IN_MOVE == pEv->u8Kind) && pC->bTakeBack &&
        (((dx * dx) + (dy * dy)) > (YW_SHARE_TAKEBACK_PX * YW_SHARE_TAKEBACK_PX)))
    {
      pA->bSendTakeBack = DM_TRUE;
      (void)snprintf(pA->acPeerId, sizeof(pA->acPeerId), "%s", pC->acActivePeer);
      yw__drain_set_to_act(pC->au32InjDown, &pC->u32InjDownCnt, pA);
      pA->u16ReleaseBtns = pC->u16InjBtnMask;
      pC->u16InjBtnMask = 0u;
      yw_share_ctrl_on_remote_leave(pC);
    }
    return DM_FALSE;
  }
  if (YW_CTRL_LOCAL == pC->eMode)
  {
    uint16 uPm = 500u;
    yw_share_edge_et eH = (YW_SHARE_IN_MOVE == pEv->u8Kind)
                              ? yw__hit_edge(pC, pEv->i32X, pEv->i32Y, &uPm)
                              : YW_EDGE_NONE;
    if (YW_SHARE_IN_KEY == pEv->u8Kind)
    {
      (void)yw__down_op(pC, pEv->u32Key, (!pEv->u8Up) ? DM_TRUE : DM_FALSE);
    }
    else if (YW_SHARE_IN_BTN == pEv->u8Kind)
    {
      uint16 uBit = yw__btn_bit(pEv->u16Btn);
      pC->u16LocalBtnMask = (0u == pEv->u8Up) ? (uint16)(pC->u16LocalBtnMask | uBit)
                                              : (uint16)(pC->u16LocalBtnMask & (uint16)(~uBit));
    }
    else if (eH != pC->ePushEdge)
    {
      pC->ePushEdge = eH;
      pC->u64EdgeStartMs = pEv->u64MonoMs;
    }
    if ((YW_EDGE_NONE != eH) &&
        ((!pC->bEdgeGuard) || ((pEv->u64MonoMs - pC->u64EdgeStartMs) >= YW_SHARE_EDGE_GUARD_MS)))
    {
      pC->eMode = YW_CTRL_CONTROLLING;
      pC->u64LastHbMs = pEv->u64MonoMs;
      pC->u32EscCnt = 0u;
      pC->u32RemoteDownCnt = 0u;
      pC->u16RemoteBtnMask = 0u;
      pC->u32RemoteMods = pEv->u32Mods & 0x1FFu;
      yw__seed_mod_keys(pC->au32RemoteDown, &pC->u32RemoteDownCnt, pC->u32RemoteMods);
      pC->ePushEdge = YW_EDGE_NONE;
      (void)snprintf(pC->acActivePeer, sizeof(pC->acActivePeer), "%s", pC->aacNbr[eH]);
      pA->bSwallow = pA->bEnterRemote = DM_TRUE;
      pA->eEdge = eH;
      pA->u16Permille = uPm;
      pA->u32RemoteMods = pC->u32RemoteMods;
      (void)snprintf(pA->acPeerId, sizeof(pA->acPeerId), "%s", pC->acActivePeer);
      return DM_TRUE;
    }
    return DM_FALSE;
  }
  if ((YW_SHARE_IN_BTN == pEv->u8Kind) && (0u != pEv->u8Up) &&
      (0u != (pC->u16LocalBtnMask & yw__btn_bit(pEv->u16Btn))))
  {
    pC->u16LocalBtnMask &= (uint16)(~yw__btn_bit(pEv->u16Btn));
    return DM_FALSE;
  }
  if ((YW_SHARE_IN_KEY == pEv->u8Kind) && pEv->u8Up && yw__down_op(pC, pEv->u32Key, DM_FALSE))
  {
    uint32 uCanon = yw__mod_canon_vk(pEv->u32Key);
    bool_t bWasRemote = yw__keyset_op(pC->au32RemoteDown, &pC->u32RemoteDownCnt, pEv->u32Key,
                                      DM_FALSE);
    if ((DM_FALSE == bWasRemote) && (0u != uCanon) && (uCanon != pEv->u32Key) &&
        (0u == (pEv->u32Mods & yw__mod_bit_for_vk(pEv->u32Key))))
    {
      bWasRemote = yw__keyset_op(pC->au32RemoteDown, &pC->u32RemoteDownCnt, uCanon, DM_FALSE);
    }
    if (DM_TRUE == bWasRemote)
    {
      pC->u32RemoteMods = pEv->u32Mods & 0x1FFu;
      pA->bSendInput = DM_TRUE;
      pA->u32RemoteMods = pC->u32RemoteMods;
      (void)snprintf(pA->acPeerId, sizeof(pA->acPeerId), "%s", pC->acActivePeer);
    }
    return DM_FALSE;
  }
  if ((YW_SHARE_IN_KEY == pEv->u8Kind) && (!pEv->u8Up) && (YW_SHARE_KEY_ESC == pEv->u32Key))
  {
    (void)((pC->u32EscCnt < 3u)
               ? (pC->au64EscMs[pC->u32EscCnt++] = pEv->u64MonoMs)
               : (pC->au64EscMs[0] = pC->au64EscMs[1], pC->au64EscMs[1] = pC->au64EscMs[2],
                  pC->au64EscMs[2] = pEv->u64MonoMs));
    if ((3u == pC->u32EscCnt) && ((pC->au64EscMs[2] - pC->au64EscMs[0]) <= YW_SHARE_ESC_WIN_MS))
    {
      yw__leave(pC, pA);
      return (pA->bSwallow = DM_TRUE);
    }
  }
  if (YW_SHARE_IN_KEY == pEv->u8Kind)
  {
    if (0u == pEv->u8Up)
    {
      (void)yw__keyset_op(pC->au32RemoteDown, &pC->u32RemoteDownCnt, pEv->u32Key, DM_TRUE);
    }
    else
    {
      uint32 uCanon = yw__mod_canon_vk(pEv->u32Key);
      (void)yw__keyset_op(pC->au32RemoteDown, &pC->u32RemoteDownCnt, pEv->u32Key, DM_FALSE);
      if ((0u != uCanon) && (uCanon != pEv->u32Key) &&
          (0u == (pEv->u32Mods & yw__mod_bit_for_vk(pEv->u32Key))))
      {
        (void)yw__keyset_op(pC->au32RemoteDown, &pC->u32RemoteDownCnt, uCanon, DM_FALSE);
      }
    }
  }
  else if (YW_SHARE_IN_BTN == pEv->u8Kind)
  {
    uint16 uBit = yw__btn_bit(pEv->u16Btn);
    pC->u16RemoteBtnMask = (0u == pEv->u8Up) ? (uint16)(pC->u16RemoteBtnMask | uBit)
                                             : (uint16)(pC->u16RemoteBtnMask & (uint16)(~uBit));
  }
  pC->u32RemoteMods = pEv->u32Mods & 0x1FFu;
  pA->bSwallow = pA->bSendInput = DM_TRUE;
  pA->u32RemoteMods = pC->u32RemoteMods;
  (void)snprintf(pA->acPeerId, sizeof(pA->acPeerId), "%s", pC->acActivePeer);
  return DM_TRUE;
}
void yw_share_ctrl_force_local(dm_io yw_share_ctrl_t *pC, dm_out yw_share_ctrl_act_st *pA)
{
  if (NULL != pA)
  {
    memset(pA, 0, sizeof(*pA));
  }
  if (NULL == pC)
  {
    return;
  }
  if (YW_CTRL_CONTROLLING == pC->eMode)
  {
    if (NULL != pA)
    {
      yw__leave(pC, pA);
    }
    else
    {
      yw_share_ctrl_act_st stTmp;
      memset(&stTmp, 0, sizeof(stTmp));
      yw__leave(pC, &stTmp);
    }
  }
  else if (YW_CTRL_CONTROLLED == pC->eMode)
  {
    if (NULL != pA)
    {
      (void)snprintf(pA->acPeerId, sizeof(pA->acPeerId), "%s", pC->acActivePeer);
      pA->u16ReleaseBtns = pC->u16InjBtnMask;
    }
    pC->u16InjBtnMask = 0u;
    yw__drain_set_to_act(pC->au32InjDown, &pC->u32InjDownCnt, pA);
    yw_share_ctrl_on_remote_leave(pC);
  }
}
void yw_share_ctrl_on_remote_enter(dm_io yw_share_ctrl_t *pC, dm_in const char *pP, dm_in int32 iX,
                                   dm_in int32 iY)
{
  if (NULL != pC)
  {
    pC->eMode = YW_CTRL_CONTROLLED;
    pC->i32InjX = iX;
    pC->i32InjY = iY;
    pC->u32InjDownCnt = 0u;
    pC->u16InjBtnMask = 0u;
    pC->u64LastHbMs = dm_hrtime() / 1000000ULL;
    (void)snprintf(pC->acActivePeer, sizeof(pC->acActivePeer), "%s", pP ? pP : "");
  }
}
void yw_share_ctrl_on_remote_leave(dm_io yw_share_ctrl_t *pC)
{
  if (pC)
  {
    pC->eMode = YW_CTRL_LOCAL;
    pC->acActivePeer[0] = '\0';
    pC->u64LastHbMs = 0u;
    pC->u32InjDownCnt = 0u;
    pC->u16InjBtnMask = 0u;
    if (pC->bRemoteClipApplied)
    {
      pC->bRemoteClipApplied = DM_FALSE;
      (void)(pC->stOps.pfOnClipRestore ? (pC->stOps.pfOnClipRestore(pC->stOps.pvUser), 0) : 0);
      (void)(pC->acStageDir[0] ? dm_fs_rm_rf(pC->acStageDir) : 0);
    }
  }
}
void yw_share_ctrl_on_remote_hb(dm_io yw_share_ctrl_t *pC, dm_in uint64 uNow)
{
  (void)(pC ? (pC->u64LastHbMs = uNow) : 0u);
}
void yw_share_ctrl_tick(dm_io yw_share_ctrl_t *pC, dm_in uint64 uNow,
                        dm_out yw_share_ctrl_act_st *pA)
{
  if (pC && pA)
  {
    memset(pA, 0, sizeof(*pA));
    if ((YW_CTRL_CONTROLLING == pC->eMode) && (uNow >= pC->u64LastHbMs) &&
        ((uNow - pC->u64LastHbMs) >= YW_SHARE_STALL_MS))
    {
      yw__leave(pC, pA);
      pA->bStalled = DM_TRUE;
    }
    else if ((YW_CTRL_CONTROLLED == pC->eMode) && (0u != pC->u64LastHbMs) &&
             (uNow >= pC->u64LastHbMs) && ((uNow - pC->u64LastHbMs) >= YW_SHARE_STALL_MS))
    {
      (void)snprintf(pA->acPeerId, sizeof(pA->acPeerId), "%s", pC->acActivePeer);
      yw__drain_set_to_act(pC->au32InjDown, &pC->u32InjDownCnt, pA);
      pA->u16ReleaseBtns = pC->u16InjBtnMask;
      pC->u16InjBtnMask = 0u;
      yw_share_ctrl_on_remote_leave(pC);
      pA->bStalled = DM_TRUE;
    }
  }
}
static bool_t yw__os_needs_cmd_ctrl_swap(uint8 u8SrcOs, uint8 u8DstOs)
{
  bool_t bSrcMac = (YW_SHARE_OS_MAC == u8SrcOs) ? DM_TRUE : DM_FALSE;
  bool_t bDstMac = (YW_SHARE_OS_MAC == u8DstOs) ? DM_TRUE : DM_FALSE;
  return ((0u != u8SrcOs) && (0u != u8DstOs) && (bSrcMac != bDstMac)) ? DM_TRUE : DM_FALSE;
}
uint32 yw_share_ctrl_map_vk_os(dm_in uint8 u8SrcOs, dm_in uint8 u8DstOs, dm_in uint32 u32Vk)
{
  if (DM_FALSE == yw__os_needs_cmd_ctrl_swap(u8SrcOs, u8DstOs))
  {
    return u32Vk;
  }
  switch (u32Vk)
  {
  case YW_SHARE_VK_LWIN:
    return YW_SHARE_VK_LCONTROL;
  case YW_SHARE_VK_RWIN:
    return YW_SHARE_VK_RCONTROL;
  case YW_SHARE_VK_LCONTROL:
    return YW_SHARE_VK_LWIN;
  case YW_SHARE_VK_RCONTROL:
    return YW_SHARE_VK_RWIN;
  case YW_SHARE_VK_CONTROL:
    return YW_SHARE_VK_LWIN;
  default:
    return u32Vk;
  }
}
uint32 yw_share_ctrl_map_mods_os(dm_in uint8 u8SrcOs, dm_in uint8 u8DstOs, dm_in uint32 u32Mods)
{
  uint32 uOut = u32Mods;
  bool_t bCtrl = DM_FALSE;
  bool_t bMeta = DM_FALSE;
  if (DM_FALSE == yw__os_needs_cmd_ctrl_swap(u8SrcOs, u8DstOs))
  {
    return u32Mods;
  }
  bCtrl = (0u != (u32Mods & YW_SHARE_MOD_CTRL)) ? DM_TRUE : DM_FALSE;
  bMeta = (0u != (u32Mods & YW_SHARE_MOD_META)) ? DM_TRUE : DM_FALSE;
  uOut &= ~(YW_SHARE_MOD_CTRL | YW_SHARE_MOD_META);
  if (DM_TRUE == bCtrl)
  {
    uOut |= YW_SHARE_MOD_META;
  }
  if (DM_TRUE == bMeta)
  {
    uOut |= YW_SHARE_MOD_CTRL;
  }
  return uOut;
}
void yw_share_ctrl_map_ev_os(dm_in uint8 u8SrcOs, dm_in uint8 u8DstOs,
                             dm_io yw_share_in_ev_st *pstEv)
{
  if (NULL == pstEv)
  {
    return;
  }
  pstEv->u32Mods = yw_share_ctrl_map_mods_os(u8SrcOs, u8DstOs, pstEv->u32Mods);
  if (YW_SHARE_IN_KEY == pstEv->u8Kind)
  {
    pstEv->u32Key = yw_share_ctrl_map_vk_os(u8SrcOs, u8DstOs, pstEv->u32Key);
  }
}
uint32 yw_share_ctrl_sync_enter_mods(dm_io yw_share_ctrl_t *pC, dm_in uint32 u32Mods,
                                     dm_out yw_share_in_ev_st aOutEv[4])
{
  static const uint32 s_auBits[4] = {YW_SHARE_MOD_CTRL, YW_SHARE_MOD_SHIFT, YW_SHARE_MOD_ALT,
                                     YW_SHARE_MOD_META};
  static const uint32 s_auVks[4] = {YW_SHARE_VK_LCONTROL, YW_SHARE_VK_LSHIFT, YW_SHARE_VK_LMENU,
                                    YW_SHARE_VK_LWIN};
  uint32 uCnt = 0u;
  uint32 uAccMods = u32Mods & YW_SHARE_MOD_CAPS;
  uint32 uI = 0u;

  if ((NULL == pC) || (NULL == aOutEv))
  {
    return 0u;
  }
  for (uI = 0u; uI < 4u; uI++)
  {
    if (0u != (u32Mods & s_auBits[uI]))
    {
      uAccMods |= s_auBits[uI];
      memset(&aOutEv[uCnt], 0, sizeof(aOutEv[uCnt]));
      aOutEv[uCnt].u8Kind = (uint8)YW_SHARE_IN_KEY;
      aOutEv[uCnt].u8Up = 0u;
      aOutEv[uCnt].u32Key = s_auVks[uI];
      aOutEv[uCnt].u32Mods = uAccMods;
      (void)yw__keyset_op(pC->au32InjDown, &pC->u32InjDownCnt, s_auVks[uI], DM_TRUE);
      uCnt++;
    }
  }
  return uCnt;
}
uint32 yw_share_ctrl_track_remote_key(dm_io yw_share_ctrl_t *pC, dm_in uint32 u32Key,
                                      dm_in uint8 u8Up, dm_in uint32 u32Mods)
{
  uint32 uExtra = 0u;
  if ((NULL == pC) || (0u == u32Key))
  {
    return 0u;
  }
  if (0u == u8Up)
  {
    (void)yw__keyset_op(pC->au32InjDown, &pC->u32InjDownCnt, u32Key, DM_TRUE);
  }
  else
  {
    uint32 uCanon = yw__mod_canon_vk(u32Key);
    (void)yw__keyset_op(pC->au32InjDown, &pC->u32InjDownCnt, u32Key, DM_FALSE);
    if ((0u != uCanon) && (uCanon != u32Key) && (0u == (u32Mods & yw__mod_bit_for_vk(u32Key))) &&
        (DM_TRUE == yw__keyset_op(pC->au32InjDown, &pC->u32InjDownCnt, uCanon, DM_FALSE)))
    {
      uExtra = uCanon;
    }
  }
  return uExtra;
}
uint32 yw_share_ctrl_drain_injected_keys(dm_io yw_share_ctrl_t *pC,
                                         dm_out uint32 aKeys[YW_SHARE_KEY_TRACK_MAX])
{
  uint32 uN = 0u;
  uint32 uI = 0u;
  if ((NULL == pC) || (NULL == aKeys))
  {
    return 0u;
  }
  uN = (pC->u32InjDownCnt > YW__DMAX) ? YW__DMAX : pC->u32InjDownCnt;
  for (uI = 0u; uI < uN; uI++)
  {
    aKeys[uI] = pC->au32InjDown[uI];
  }
  pC->u32InjDownCnt = 0u;
  return uN;
}
uint16 yw_share_ctrl_track_remote_btn(dm_io yw_share_ctrl_t *pC, dm_in uint16 u16Btn,
                                      dm_in uint8 u8Up)
{
  uint16 uBit = yw__btn_bit(u16Btn);
  if (NULL == pC)
  {
    return 0u;
  }
  if (0u != uBit)
  {
    pC->u16InjBtnMask = (0u == u8Up) ? (uint16)(pC->u16InjBtnMask | uBit)
                                     : (uint16)(pC->u16InjBtnMask & (uint16)(~uBit));
  }
  return pC->u16InjBtnMask;
}
uint16 yw_share_ctrl_drain_injected_btns(dm_io yw_share_ctrl_t *pC)
{
  uint16 uMask = 0u;
  if (NULL == pC)
  {
    return 0u;
  }
  uMask = pC->u16InjBtnMask;
  pC->u16InjBtnMask = 0u;
  return uMask;
}
int yw_share_ctrl_clip_validate(dm_in const yw_share_clip_st *pCl)
{
  static const uint64 s_auMax[4] = {0u, YW_SHARE_CLIP_TEXT_MAX, YW_SHARE_CLIP_IMG_MAX,
                                    YW_SHARE_CLIP_FILES_MAX};
  if ((!pCl) || (pCl->u8Kind < YW_SHARE_CLIP_TEXT) || (pCl->u8Kind > YW_SHARE_CLIP_CLEAR))
  {
    return DM_INVALID;
  }
  return (YW_SHARE_CLIP_CLEAR == pCl->u8Kind) ? DM_SUCCESS
                                              : (((pCl->u64TotalBytes <= s_auMax[pCl->u8Kind]) &&
                                                  ((YW_SHARE_CLIP_FILE_PATHS != pCl->u8Kind) ||
                                                   (pCl->u32FileCnt <= YW_SHARE_CLIP_FILE_CNT_MAX)))
                                                     ? DM_SUCCESS
                                                     : DM_RANGE);
}
int yw_share_ctrl_clip_push_local(dm_io yw_share_ctrl_t *pC, dm_in const yw_share_clip_st *pCl,
                                  dm_out uint32 *pNo)
{
  int rc = yw_share_ctrl_clip_validate(pCl);
  return (pC && (DM_SUCCESS == rc))
             ? (++pC->u32LocalClipNo, (void)(pNo ? (*pNo = pC->u32LocalClipNo) : 0u), DM_SUCCESS)
             : (pC ? rc : DM_INVALID);
}
bool_t yw_share_ctrl_clip_on_remote(dm_io yw_share_ctrl_t *pC, dm_in const yw_share_clip_st *pCl)
{
  return (pC && (DM_SUCCESS == yw_share_ctrl_clip_validate(pCl)) &&
          (pCl->u32No > pC->u32RemoteClipNo))
             ? (pC->u32RemoteClipNo = pCl->u32No, pC->bRemoteClipApplied = DM_TRUE,
                (void)(pC->stOps.pfOnClipApply ? (pC->stOps.pfOnClipApply(pCl, pC->stOps.pvUser), 0)
                                               : 0),
                DM_TRUE)
             : DM_FALSE;
}
uint32 yw_share_wire_enc_enter(dm_out uint8 aOut[7], dm_in uint8 u8Edge, dm_in uint16 u16Permille,
                               dm_in uint32 u32Mods)
{
  if (NULL == aOut)
  {
    return 0u;
  }
  aOut[0] = u8Edge;
  dm_frame_wr16(aOut + 1u, u16Permille);
  dm_frame_wr32(aOut + 3u, u32Mods);
  return YW_SHARE_WIRE_ENTER_LEN;
}
bool_t yw_share_wire_dec_enter(dm_in const uint8 *pB, dm_in uint32 uL, dm_out uint8 *pEdge,
                               dm_out uint16 *pPermille, dm_out uint32 *pMods)
{
  if ((NULL == pB) || (uL < YW_SHARE_WIRE_ENTER_LEN))
  {
    return DM_FALSE;
  }
  if ((pB[0] < (uint8)YW_EDGE_LEFT) || (pB[0] > (uint8)YW_EDGE_BOTTOM))
  {
    return DM_FALSE;
  }
  if (NULL != pEdge)
  {
    *pEdge = pB[0];
  }
  if (NULL != pPermille)
  {
    uint16 uPm = (uint16)dm_frame_rd16(pB + 1u);
    *pPermille = (uPm > 1000u) ? 1000u : uPm;
  }
  if (NULL != pMods)
  {
    *pMods = dm_frame_rd32(pB + 3u);
  }
  return DM_TRUE;
}
uint32 yw_share_wire_enc_input(dm_out uint8 aOut[20], dm_in const yw_share_in_ev_st *pEv)
{
  if ((NULL == aOut) || (NULL == pEv))
  {
    return 0u;
  }
  aOut[0] = pEv->u8Kind;
  aOut[1] = pEv->u8Up;
  dm_frame_wr16(aOut + 2u, pEv->u16Btn);
  dm_frame_wr32(aOut + 4u, (uint32)pEv->i32X);
  dm_frame_wr32(aOut + 8u, (uint32)pEv->i32Y);
  dm_frame_wr32(aOut + 12u, pEv->u32Key);
  dm_frame_wr32(aOut + 16u, pEv->u32Mods);
  return YW_SHARE_WIRE_INPUT_LEN;
}
bool_t yw_share_wire_dec_input(dm_in const uint8 *pB, dm_in uint32 uL,
                               dm_out yw_share_in_ev_st *pEv)
{
  if ((NULL == pB) || (NULL == pEv) || (uL < YW_SHARE_WIRE_INPUT_LEN))
  {
    return DM_FALSE;
  }
  if ((pB[0] < (uint8)YW_SHARE_IN_MOVE) || (pB[0] > (uint8)YW_SHARE_IN_MODS))
  {
    return DM_FALSE;
  }
  memset(pEv, 0, sizeof(*pEv));
  pEv->u8Kind = pB[0];
  pEv->u8Up = pB[1];
  pEv->u16Btn = (uint16)dm_frame_rd16(pB + 2u);
  pEv->i32X = (int32)dm_frame_rd32(pB + 4u);
  pEv->i32Y = (int32)dm_frame_rd32(pB + 8u);
  pEv->u32Key = dm_frame_rd32(pB + 12u);
  pEv->u32Mods = dm_frame_rd32(pB + 16u);
  pEv->u64MonoMs = dm_hrtime() / 1000000ULL;
  return DM_TRUE;
}
int yw_share_wire_enc_clip(dm_in const yw_share_clip_st *pCl, dm_out uint8 *pOut, dm_in uint32 uCap,
                           dm_out uint32 *pLen)
{
  uint32 uNeed = 0u;
  if ((NULL == pCl) || (NULL == pOut) || (NULL == pLen))
  {
    return DM_INVALID;
  }
  if ((pCl->u32DataLen > YW_SHARE_WIRE_CLIP_DATA_MAX) ||
      ((pCl->u32DataLen > 0u) && (NULL == pCl->pu8Data)))
  {
    return DM_RANGE;
  }
  uNeed = YW_SHARE_WIRE_CLIP_HDR + pCl->u32DataLen;
  if (uNeed > uCap)
  {
    return DM_OVERFLOW;
  }
  pOut[0] = pCl->u8Kind;
  pOut[1] = pCl->u8Back;
  dm_frame_wr32(pOut + 2u, pCl->u32No);
  dm_frame_wr32(pOut + 6u, pCl->u32FileCnt);
  dm_frame_wr64(pOut + 10u, pCl->u64TotalBytes);
  dm_frame_wr32(pOut + 18u, pCl->u32DataLen);
  if (pCl->u32DataLen > 0u)
  {
    memcpy(pOut + YW_SHARE_WIRE_CLIP_HDR, pCl->pu8Data, pCl->u32DataLen);
  }
  *pLen = uNeed;
  return DM_SUCCESS;
}
bool_t yw_share_wire_dec_clip(dm_in const uint8 *pB, dm_in uint32 uL, dm_out yw_share_clip_st *pCl)
{
  uint32 uDLen = 0u;
  if ((NULL == pB) || (NULL == pCl) || (uL < YW_SHARE_WIRE_CLIP_HDR))
  {
    return DM_FALSE;
  }
  uDLen = dm_frame_rd32(pB + 18u);
  if ((uDLen > YW_SHARE_WIRE_CLIP_DATA_MAX) || ((YW_SHARE_WIRE_CLIP_HDR + uDLen) != uL))
  {
    return DM_FALSE;
  }
  memset(pCl, 0, sizeof(*pCl));
  pCl->u8Kind = pB[0];
  pCl->u8Back = pB[1];
  pCl->u32No = dm_frame_rd32(pB + 2u);
  pCl->u32FileCnt = dm_frame_rd32(pB + 6u);
  pCl->u64TotalBytes = dm_frame_rd64(pB + 10u);
  pCl->u32DataLen = uDLen;
  pCl->pu8Data = (uDLen > 0u) ? (pB + YW_SHARE_WIRE_CLIP_HDR) : NULL;
  return DM_TRUE;
}
static int32 yw__wheel_clamp_i64(int64 iVal)
{
  if (iVal < -(int64)YW_SHARE_WHEEL_WIN_MAX)
  {
    return -YW_SHARE_WHEEL_WIN_MAX;
  }
  if (iVal > (int64)YW_SHARE_WHEEL_WIN_MAX)
  {
    return YW_SHARE_WHEEL_WIN_MAX;
  }
  return (int32)iVal;
}
static int32 yw__wheel_mac_axis_to_120(bool_t bContinuous, int32 iLine, int32 iPt, bool_t bNegate)
{
  int64 iScalePx = (int64)(YW_SHARE_WHEEL_UNIT / YW_SHARE_WHEEL_MAC_PX_PER_NOTCH);
  int64 iRaw = 0;
  if (DM_TRUE == bContinuous)
  {
    iRaw = (0 != iPt) ? ((int64)iPt * iScalePx) : ((int64)iLine * (int64)YW_SHARE_WHEEL_UNIT);
  }
  else
  {
    iRaw = (0 != iLine) ? ((int64)iLine * (int64)YW_SHARE_WHEEL_UNIT) : ((int64)iPt * iScalePx);
  }
  if (DM_TRUE == bNegate)
  {
    iRaw = -iRaw;
  }
  return yw__wheel_clamp_i64(iRaw);
}
static int32 yw__wheel_120_to_mac_px_axis(int32 iDelta120, bool_t bNegate)
{
  int64 iVal = (DM_TRUE == bNegate) ? -(int64)iDelta120 : (int64)iDelta120;
  int64 iNum = 0;
  int64 iPx = 0;
  if (0LL == iVal)
  {
    return 0;
  }
  iNum = iVal * (int64)YW_SHARE_WHEEL_MAC_PX_PER_NOTCH;
  iPx = (iNum >= 0LL) ? ((iNum + ((int64)YW_SHARE_WHEEL_UNIT / 2LL)) / (int64)YW_SHARE_WHEEL_UNIT)
                      : ((iNum - ((int64)YW_SHARE_WHEEL_UNIT / 2LL)) / (int64)YW_SHARE_WHEEL_UNIT);
  if (0LL == iPx)
  {
    iPx = (iVal > 0LL) ? 1LL : -1LL;
  }
  return yw__wheel_clamp_i64(iPx);
}
void yw_plat_share_wheel_from_mac(dm_in bool_t bContinuous, dm_in int32 i32LineY,
                                  dm_in int32 i32LineX, dm_in int32 i32PtY, dm_in int32 i32PtX,
                                  dm_out int32 *pi32OutX, dm_out int32 *pi32OutY)
{
  if (NULL != pi32OutY)
  {
    *pi32OutY = yw__wheel_mac_axis_to_120(bContinuous, i32LineY, i32PtY, DM_FALSE);
  }
  if (NULL != pi32OutX)
  {
    *pi32OutX = yw__wheel_mac_axis_to_120(bContinuous, i32LineX, i32PtX, DM_TRUE);
  }
}
void yw_plat_share_wheel_to_mac_px(dm_in int32 i32WireX, dm_in int32 i32WireY,
                                   dm_out int32 *pi32MacY, dm_out int32 *pi32MacX)
{
  if (NULL != pi32MacY)
  {
    *pi32MacY = yw__wheel_120_to_mac_px_axis(i32WireY, DM_FALSE);
  }
  if (NULL != pi32MacX)
  {
    *pi32MacX = yw__wheel_120_to_mac_px_axis(i32WireX, DM_TRUE);
  }
}
int32 yw_plat_share_wheel_clamp_win(dm_in int32 i32Delta120)
{
  return yw__wheel_clamp_i64((int64)i32Delta120);
}
void yw_plat_share_caps_step(dm_io bool_t *pbRemoteCaps, dm_io bool_t *pbCapsKeyDown,
                             dm_in bool_t bSwallowing, dm_in bool_t bOsCapsOn,
                             dm_in uint32 u32Vk, dm_in bool_t bUp)
{
  if ((NULL == pbRemoteCaps) || (NULL == pbCapsKeyDown))
  {
    return;
  }
  if (DM_FALSE == bSwallowing)
  {
    *pbRemoteCaps = bOsCapsOn;
    *pbCapsKeyDown = DM_FALSE;
    return;
  }
  if (0x14u == u32Vk)
  {
    if (DM_TRUE == bUp)
    {
      *pbCapsKeyDown = DM_FALSE;
    }
    else if (DM_FALSE == *pbCapsKeyDown)
    {
      *pbCapsKeyDown = DM_TRUE;
      *pbRemoteCaps = (DM_TRUE == *pbRemoteCaps) ? DM_FALSE : DM_TRUE;
    }
  }
}
uint16 yw_plat_share_caps_letter_char(dm_in uint32 u32Vk, dm_in uint32 u32Mods)
{
  bool_t bCaps = (0u != (u32Mods & YW_SHARE_MOD_CAPS)) ? DM_TRUE : DM_FALSE;
  bool_t bShift = (0u != (u32Mods & YW_SHARE_MOD_SHIFT)) ? DM_TRUE : DM_FALSE;
  bool_t bUpper = DM_FALSE;
  if ((u32Vk < 0x41u) || (u32Vk > 0x5Au) || (DM_FALSE == bCaps) ||
      (0u != (u32Mods & (YW_SHARE_MOD_CTRL | YW_SHARE_MOD_ALT | YW_SHARE_MOD_META))))
  {
    return 0u;
  }
  bUpper = (bCaps != bShift) ? DM_TRUE : DM_FALSE;
  return (uint16)((DM_TRUE == bUpper) ? (0x41u + (u32Vk - 0x41u)) : (0x61u + (u32Vk - 0x41u)));
}
