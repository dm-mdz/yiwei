/**
 ******************************************************************************
 * @file    yw_share_main.c
 * @brief   跨机互联常驻守护进程 yiwei_share_d 主入口（单实例锁 42、IPC 握手与全量路由）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#define DM_LOG_MOD "yiwei.share.main"
#include "yw_share_ctrl.h"
#include "yw_share_net.h"
#include "yw_share_xfer.h"
#include "../plat/yw_plat_path.h"
#include "../plat/yw_plat_proc.h"
#include "../plat/yw_plat_share_input.h"
#include "../proto/yw_err.h"
#include "../proto/yw_ipc_proto.h"
#include <dm.h>
#include <dm/flock.h>
#include <dm/fs_util.h>
#include <dm/link.h>
#include <dm/log.h>
#include <dm/mem.h>
#include <dm/tlv.h>
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define YW__SH_LOCK_EXIT 42
#define YW__SH_PMAX 512u
#define YW__SH_SNAP 65536u
#define YW__SH_CTRL_TICK_MS 500u
#define YW__SH_MANY_MSG "请把文件放进文件夹后直接发送文件夹"

typedef struct yw__sh_app
{
  char acIpc[YW__SH_PMAX], acData[YW__SH_PMAX], acRun[YW__SH_PMAX], acRecv[YW__SH_PMAX];
  char acClipCache[YW__SH_PMAX];
  char acName[YW_SHARE_NAME_MAX + 1u];
  uint8 au8Nonce[YW_IPC_P2_NONCE_LEN];
  uint16 u16Slot, u16Tcp, u16Udp, u16RemoteBtnMask;
  int32 i32AnchorX, i32AnchorY;
  bool_t bStandalone, bHelp, bKm, bTakeBack, bEdgeGuard, bTrusted, bStop, bSigs;
  bool_t bAsyncInit, bTmrInit;
  _Atomic uint8 u8HookSwallow;
  dm_flock_t *pstLock;
  dm_conn_id_t u64Conn;
  yw_share_net_t *pstNet;
  yw_share_xfer_t *pstXfer;
  yw_share_xfer_t *pstClipXfer;
  yw_share_ctrl_t *pstCtrl;
  yw_share_ring_t *pstRing;
  yw_share_input_t *pstInput;
  dm_async_st stRingAsync;
  dm_timer_st stCtrlTmr;
  dm_signal_st astSig[2];
  yw_share_clip_st stLastClip;
  uint8 *pu8LastClip;
  uint32 u32LastClipCap;
  char aacClipTargets[YW_SHARE_MEMBER_MAX][33];
  uint32 u32ClipTargetCnt;
  uint32 u32ClipTargetIdx;
  char acClipTitle[64];
  char *pcClipPathsBuf;
} yw__sh_app_st;

static yw__sh_app_st g_stApp;

static void yw__rep(dm_conn_id_t c, uint32 q, int st, const dm_tlv_wr_st *w)
{
  bool_t ok = w && dm_tlv_wr_ok(w);
  (void)dm_link_response(c, q, w ? (ok ? st : DM_OVERFLOW) : st, ok ? w->pu8Buf : NULL,
                         ok ? (uint32)dm_tlv_wr_len(w) : 0u);
}
static void yw__notify(uint16 uTp, const dm_tlv_wr_st *pW)
{
  (void)(((DM_CONN_ID_INVALID != g_stApp.u64Conn) && dm_tlv_wr_ok(pW))
             ? dm_link_notify(g_stApp.u64Conn, uTp, pW->pu8Buf, (uint32)dm_tlv_wr_len(pW))
             : 0);
}
static bool_t yw__tlv_find(const dm_link_msg_st *pM, uint16 uTag, dm_tlv_item_st *pOut)
{
  dm_tlv_rd_st r;
  dm_tlv_rd_init(&r, pM->pu8Data, pM->u32Len);
  while (1 == dm_tlv_next(&r, pOut))
  {
    if (uTag == pOut->u16Tag)
    {
      return DM_TRUE;
    }
  }
  return DM_FALSE;
}
static void yw__tlv_str(const dm_link_msg_st *pM, uint16 uTag, char *pO, size_t uCap)
{
  dm_tlv_item_st it;
  pO[0] = '\0';
  (void)(yw__tlv_find(pM, uTag, &it) ? dm_tlv_as_cstr(&it, pO, uCap) : 0);
}
static uint64 yw__tlv_int(const dm_link_msg_st *pM, uint16 uTag)
{
  dm_tlv_item_st it;
  uint64 v = 0u;
  uint32 i = 0u;
  if (yw__tlv_find(pM, uTag, &it))
  {
    for (i = 0u; (i < it.u32Len) && (i < 8u); i++)
    {
      v = (v << 8u) | (uint64)it.pu8Val[i];
    }
  }
  return v;
}
static void yw__set_swallow(bool_t bOn)
{
  atomic_store_explicit(&g_stApp.u8HookSwallow, (DM_TRUE == bOn) ? 1u : 0u, memory_order_release);
  if (DM_FALSE == bOn)
  {
    yw_plat_share_input_set_cursor_hidden(DM_FALSE);
  }
}
static uint8 yw__peer_os(const char *pPeerId)
{
  yw_share_member_info_st astM[YW_SHARE_MEMBER_MAX];
  uint32 uCnt = 0u;
  uint32 uI = 0u;
  if ((NULL == g_stApp.pstNet) || (NULL == pPeerId) || ('\0' == pPeerId[0]))
  {
    return 0u;
  }
  uCnt = yw_share_net_members(g_stApp.pstNet, astM, YW_SHARE_MEMBER_MAX);
  for (uI = 0u; uI < uCnt; uI++)
  {
    if (0 == strcmp(astM[uI].acId, pPeerId))
    {
      return astM[uI].u8Os;
    }
  }
  return 0u;
}
static void yw__inject_release_btns(uint16 u16BtnMask)
{
  int32 iX = 0;
  int32 iY = 0;
  uint16 uBtn = 0u;
  yw_share_in_ev_st stEv;

  if (0u == u16BtnMask)
  {
    g_stApp.u16RemoteBtnMask = 0u;
    return;
  }
  yw_share_ctrl_remote_pos(g_stApp.pstCtrl, &iX, &iY);
  for (uBtn = 0u; uBtn < YW_SHARE_BTN_MAX; uBtn++)
  {
    if (0u != (u16BtnMask & (uint16)(1u << uBtn)))
    {
      memset(&stEv, 0, sizeof(stEv));
      stEv.u8Kind = (uint8)YW_SHARE_IN_BTN;
      stEv.u8Up = 1u;
      stEv.u16Btn = uBtn;
      stEv.i32X = iX;
      stEv.i32Y = iY;
      (void)yw_plat_share_input_inject(&stEv);
    }
  }
  g_stApp.u16RemoteBtnMask = 0u;
}
static void yw__release_remote_btns(void)
{
  uint16 uMask =
      (uint16)(g_stApp.u16RemoteBtnMask | yw_share_ctrl_drain_injected_btns(g_stApp.pstCtrl));
  yw__inject_release_btns(uMask);
}
static void yw__send_release_btns(const char *pPeerId, uint16 u16BtnMask)
{
  uint16 uBtn = 0u;
  uint8 aWire[YW_SHARE_WIRE_INPUT_LEN];
  yw_share_in_ev_st stEv;

  if ((NULL == g_stApp.pstNet) || (NULL == pPeerId) || ('\0' == pPeerId[0]) || (0u == u16BtnMask))
  {
    return;
  }
  for (uBtn = 0u; uBtn < YW_SHARE_BTN_MAX; uBtn++)
  {
    if (0u != (u16BtnMask & (uint16)(1u << uBtn)))
    {
      uint32 uLen = 0u;
      memset(&stEv, 0, sizeof(stEv));
      stEv.u8Kind = (uint8)YW_SHARE_IN_BTN;
      stEv.u8Up = 1u;
      stEv.u16Btn = uBtn;
      uLen = yw_share_wire_enc_input(aWire, &stEv);
      (void)yw_share_net_send_app(g_stApp.pstNet, pPeerId, (uint8)YW_SM_CTRL_INPUT, aWire, uLen);
    }
  }
}
static void yw__inject_release_keys(const uint32 *puKeys, uint32 uCnt)
{
  uint32 auOrd[YW_SHARE_KEY_TRACK_MAX];
  uint32 uOrdCnt = 0u;
  uint32 uI = 0u;
  yw_share_in_ev_st stEv;

  if ((NULL != puKeys) && (uCnt > 0u))
  {
    uOrdCnt = yw_plat_share_order_release_keys(puKeys, uCnt, auOrd, YW_SHARE_KEY_TRACK_MAX);
    for (uI = 0u; uI < uOrdCnt; uI++)
    {
      memset(&stEv, 0, sizeof(stEv));
      stEv.u8Kind = (uint8)YW_SHARE_IN_KEY;
      stEv.u8Up = 1u;
      stEv.u32Key = auOrd[uI];
      (void)yw_plat_share_input_inject(&stEv);
    }
  }
  yw_plat_share_input_release_mods();
}
static void yw__release_injected_all(void)
{
  uint32 auKeys[YW_SHARE_KEY_TRACK_MAX];
  uint32 uCnt = yw_share_ctrl_drain_injected_keys(g_stApp.pstCtrl, auKeys);
  yw__inject_release_keys(auKeys, uCnt);
  yw__release_remote_btns();
}
static void yw__send_release_keys(const char *pPeerId, const uint32 *puKeys, uint32 uCnt)
{
  uint32 auOrd[YW_SHARE_KEY_TRACK_MAX];
  uint32 uOrdCnt = 0u;
  uint32 uI = 0u;
  uint8 aWire[YW_SHARE_WIRE_INPUT_LEN];
  yw_share_in_ev_st stEv;

  if ((NULL == g_stApp.pstNet) || (NULL == pPeerId) || ('\0' == pPeerId[0]) || (NULL == puKeys) ||
      (0u == uCnt))
  {
    return;
  }
  uOrdCnt = yw_plat_share_order_release_keys(puKeys, uCnt, auOrd, YW_SHARE_KEY_TRACK_MAX);
  for (uI = 0u; uI < uOrdCnt; uI++)
  {
    uint32 uLen = 0u;
    memset(&stEv, 0, sizeof(stEv));
    stEv.u8Kind = (uint8)YW_SHARE_IN_KEY;
    stEv.u8Up = 1u;
    stEv.u32Key = auOrd[uI];
    uLen = yw_share_wire_enc_input(aWire, &stEv);
    (void)yw_share_net_send_app(g_stApp.pstNet, pPeerId, (uint8)YW_SM_CTRL_INPUT, aWire, uLen);
  }
}
static void yw__emit_stalled(const char *pPeer)
{
  uint8 aB[80];
  dm_tlv_wr_st w;
  dm_tlv_wr_init(&w, aB, sizeof(aB));
  (void)dm_tlv_put_u8(&w, YW_T_SHARE_EV_KIND, (uint8)YW_SHARE_EV_STALLED);
  if ((NULL != pPeer) && ('\0' != pPeer[0]))
  {
    (void)dm_tlv_put_str(&w, YW_T_SHARE_PEER_ID, pPeer);
  }
  yw__notify(YW_TOPIC_SHARE_EVENT, &w);
}
static int yw__send_clip_peer(const char *pPeer, const yw_share_clip_st *pCl)
{
  uint8 aSmall[4096];
  uint8 *pBuf = aSmall;
  uint32 uCap = (uint32)sizeof(aSmall);
  uint32 uLen = 0u;
  int rc = DM_INVALID;

  if ((NULL == g_stApp.pstNet) || (NULL == pPeer) || ('\0' == pPeer[0]) || (NULL == pCl))
  {
    return DM_INVALID;
  }
  if (pCl->u32DataLen > YW_SHARE_WIRE_CLIP_DATA_MAX)
  {
    return DM_RANGE;
  }
  if ((YW_SHARE_WIRE_CLIP_HDR + pCl->u32DataLen) > uCap)
  {
    uCap = YW_SHARE_WIRE_CLIP_HDR + pCl->u32DataLen;
    pBuf = (uint8 *)dm_malloc_tag(uCap, YW_MEM_TAG_SHARE);
    if (NULL == pBuf)
    {
      return DM_ALLOC;
    }
  }
  rc = yw_share_wire_enc_clip(pCl, pBuf, uCap, &uLen);
  if (DM_SUCCESS == rc)
  {
    rc = yw_share_net_send_app(g_stApp.pstNet, pPeer, (uint8)YW_SM_CLIP_DATA, pBuf, uLen);
  }
  if (pBuf != aSmall)
  {
    dm_free_tag(pBuf);
  }
  return rc;
}
static void yw__cache_local_clip(const yw_share_clip_st *pCl)
{
  if ((NULL == pCl) || (0u != pCl->u8Back))
  {
    return;
  }
  if (pCl->u32DataLen > g_stApp.u32LastClipCap)
  {
    uint8 *pNew = (uint8 *)dm_malloc_tag(pCl->u32DataLen, YW_MEM_TAG_SHARE);
    if (NULL == pNew)
    {
      return;
    }
    dm_free_tag(g_stApp.pu8LastClip);
    g_stApp.pu8LastClip = pNew;
    g_stApp.u32LastClipCap = pCl->u32DataLen;
  }
  g_stApp.stLastClip = *pCl;
  if ((pCl->u32DataLen > 0u) && (NULL != pCl->pu8Data) && (NULL != g_stApp.pu8LastClip))
  {
    memcpy(g_stApp.pu8LastClip, pCl->pu8Data, pCl->u32DataLen);
    g_stApp.stLastClip.pu8Data = g_stApp.pu8LastClip;
  }
  else
  {
    g_stApp.stLastClip.pu8Data = NULL;
  }
}
static void yw__sync_layout(void)
{
  yw_share_rect_st astD[YW_SHARE_DISPLAY_MAX];
  yw_share_member_info_st astM[YW_SHARE_MEMBER_MAX];
  char aSelf[33];
  uint32 uDispCnt = 0u;
  uint32 uMemCnt = 0u;
  uint32 uI = 0u;
  int32 iSelfGx = 0;
  int32 iSelfGy = 0;

  if ((NULL == g_stApp.pstCtrl) || (NULL == g_stApp.pstNet))
  {
    return;
  }
  if ((DM_TRUE == g_stApp.bKm) || (YW_CTRL_CONTROLLED == yw_share_ctrl_mode(g_stApp.pstCtrl)))
  {
    if ((DM_SUCCESS == yw_plat_share_input_displays(astD, YW_SHARE_DISPLAY_MAX, &uDispCnt)) &&
        (uDispCnt > 0u))
    {
      yw_share_ctrl_set_displays(g_stApp.pstCtrl, astD, uDispCnt);
    }
  }
  yw_share_ctrl_set_neighbor(g_stApp.pstCtrl, YW_EDGE_LEFT, NULL);
  yw_share_ctrl_set_neighbor(g_stApp.pstCtrl, YW_EDGE_RIGHT, NULL);
  yw_share_ctrl_set_neighbor(g_stApp.pstCtrl, YW_EDGE_TOP, NULL);
  yw_share_ctrl_set_neighbor(g_stApp.pstCtrl, YW_EDGE_BOTTOM, NULL);
  yw_share_net_self_id(g_stApp.pstNet, aSelf);
  uMemCnt = yw_share_net_members(g_stApp.pstNet, astM, YW_SHARE_MEMBER_MAX);
  for (uI = 0u; uI < uMemCnt; uI++)
  {
    if (0 == strcmp(astM[uI].acId, aSelf))
    {
      iSelfGx = astM[uI].i32Gx;
      iSelfGy = astM[uI].i32Gy;
      break;
    }
  }
  for (uI = 0u; uI < uMemCnt; uI++)
  {
    int32 iDx = astM[uI].i32Gx - iSelfGx;
    int32 iDy = astM[uI].i32Gy - iSelfGy;
    if ((DM_FALSE == astM[uI].bOnline) || (0 == strcmp(astM[uI].acId, aSelf)))
    {
      continue;
    }
    if ((-1 == iDx) && (0 == iDy))
    {
      yw_share_ctrl_set_neighbor(g_stApp.pstCtrl, YW_EDGE_LEFT, astM[uI].acId);
    }
    else if ((1 == iDx) && (0 == iDy))
    {
      yw_share_ctrl_set_neighbor(g_stApp.pstCtrl, YW_EDGE_RIGHT, astM[uI].acId);
    }
    else if ((0 == iDx) && (-1 == iDy))
    {
      yw_share_ctrl_set_neighbor(g_stApp.pstCtrl, YW_EDGE_TOP, astM[uI].acId);
    }
    else if ((0 == iDx) && (1 == iDy))
    {
      yw_share_ctrl_set_neighbor(g_stApp.pstCtrl, YW_EDGE_BOTTOM, astM[uI].acId);
    }
  }
}
static bool_t yw__on_plat_input(dm_in const yw_share_in_ev_st *pEv, dm_io void *pU)
{
  bool_t bSwallow =
      (0u != atomic_load_explicit(&g_stApp.u8HookSwallow, memory_order_acquire)) ? DM_TRUE
                                                                                 : DM_FALSE;
  (void)pU;
  if ((NULL != pEv) && (YW_SHARE_IN_KEY == pEv->u8Kind) &&
      ((0u == pEv->u32Key) || (YW_SHARE_KEY_UNKNOWN == pEv->u32Key)))
  {
    return bSwallow;
  }
  if ((NULL != pEv) && (YW_SHARE_IN_BTN == pEv->u8Kind) && (pEv->u16Btn >= YW_SHARE_BTN_MAX))
  {
    return bSwallow;
  }
  if ((NULL != g_stApp.pstRing) && (NULL != pEv))
  {
    (void)yw_share_ring_push(g_stApp.pstRing, pEv);
  }
  return bSwallow;
}
static void yw__on_ring_wake(dm_io void *pU)
{
  (void)pU;
  if ((DM_TRUE == g_stApp.bAsyncInit) && (DM_FALSE == g_stApp.bStop))
  {
    (void)dm_async_send(&g_stApp.stRingAsync);
  }
}
static void yw__handle_local_ev(const yw_share_in_ev_st *pEv)
{
  yw_share_ctrl_act_st stAct;
  uint8 aWire[YW_SHARE_WIRE_INPUT_LEN];
  uint32 uLen = 0u;

  if ((NULL == g_stApp.pstCtrl) || (NULL == g_stApp.pstNet) || (NULL == pEv))
  {
    return;
  }
  (void)yw_share_ctrl_on_local(g_stApp.pstCtrl, pEv, &stAct);
  if (DM_TRUE == stAct.bEnterRemote)
  {
    yw__set_swallow(DM_TRUE);
    yw_share_ctrl_anchor_pos(g_stApp.pstCtrl, &g_stApp.i32AnchorX, &g_stApp.i32AnchorY);
    (void)yw_plat_share_input_warp(g_stApp.i32AnchorX, g_stApp.i32AnchorY);
    yw_plat_share_input_set_cursor_hidden(DM_TRUE);
    uLen =
        yw_share_wire_enc_enter(aWire, (uint8)stAct.eEdge, stAct.u16Permille, stAct.u32RemoteMods);
    (void)yw_share_net_send_app(g_stApp.pstNet, stAct.acPeerId, (uint8)YW_SM_CTRL_ENTER, aWire,
                                uLen);
    if ((YW_SHARE_CLIP_TEXT == g_stApp.stLastClip.u8Kind) ||
        (YW_SHARE_CLIP_CLEAR == g_stApp.stLastClip.u8Kind))
    {
      (void)yw__send_clip_peer(stAct.acPeerId, &g_stApp.stLastClip);
    }
    return;
  }
  if (DM_TRUE == stAct.bLeaveRemote)
  {
    yw__set_swallow(DM_FALSE);
    yw__send_release_keys(stAct.acPeerId, stAct.au32ReleaseKeys, stAct.u32ReleaseCnt);
    yw__send_release_btns(stAct.acPeerId, stAct.u16ReleaseBtns);
    (void)yw_share_net_send_app(g_stApp.pstNet, stAct.acPeerId, (uint8)YW_SM_CTRL_LEAVE, NULL, 0u);
    return;
  }
  if (DM_TRUE == stAct.bSendTakeBack)
  {
    yw__set_swallow(DM_FALSE);
    yw__inject_release_keys(stAct.au32ReleaseKeys, stAct.u32ReleaseCnt);
    yw__inject_release_btns((uint16)(stAct.u16ReleaseBtns | g_stApp.u16RemoteBtnMask));
    (void)yw_share_net_send_app(g_stApp.pstNet, stAct.acPeerId, (uint8)YW_SM_CTRL_TAKE_BACK, NULL,
                                0u);
    return;
  }
  if (DM_TRUE == stAct.bSendInput)
  {
    yw_share_in_ev_st stTx = *pEv;
    if (YW_SHARE_IN_MOVE == stTx.u8Kind)
    {
      bool_t bHasDelta = ((0 != pEv->i32Dx) || (0 != pEv->i32Dy)) ? DM_TRUE : DM_FALSE;
      stTx.i32X = bHasDelta ? pEv->i32Dx : (pEv->i32X - g_stApp.i32AnchorX);
      stTx.i32Y = bHasDelta ? pEv->i32Dy : (pEv->i32Y - g_stApp.i32AnchorY);
      if ((0 == stTx.i32X) && (0 == stTx.i32Y))
      {
        return;
      }
    }
    else if ((YW_SHARE_IN_WHEEL == stTx.u8Kind) && (0 == stTx.i32X) && (0 == stTx.i32Y))
    {
      return;
    }
    uLen = yw_share_wire_enc_input(aWire, &stTx);
    (void)yw_share_net_send_app(g_stApp.pstNet, stAct.acPeerId, (uint8)YW_SM_CTRL_INPUT, aWire,
                                uLen);
  }
}
static void yw__on_ring_async(dm_async_st *pA)
{
  yw_share_in_ev_st stEv;
  (void)pA;
  while ((DM_FALSE == g_stApp.bStop) && (NULL != g_stApp.pstRing) &&
         (DM_TRUE == yw_share_ring_pop(g_stApp.pstRing, &stEv)))
  {
    yw__handle_local_ev(&stEv);
  }
}
static void yw__sync_input_hook(void)
{
  if (NULL == g_stApp.pstCtrl)
  {
    return;
  }
  if (DM_TRUE == g_stApp.bKm)
  {
    g_stApp.bTrusted = yw_plat_share_input_trusted();
    yw_share_ctrl_set_perms(g_stApp.pstCtrl, g_stApp.bTrusted, yw_plat_share_input_secure_input());
    if ((DM_TRUE == g_stApp.bTrusted) && (NULL == g_stApp.pstInput))
    {
      (void)yw_plat_share_input_start(yw__on_plat_input, NULL, &g_stApp.pstInput);
    }
    return;
  }
  if (NULL != g_stApp.pstInput)
  {
    yw_share_ctrl_act_st stAct;
    yw__set_swallow(DM_FALSE);
    yw_plat_share_input_stop(g_stApp.pstInput);
    g_stApp.pstInput = NULL;
    yw_share_ctrl_force_local(g_stApp.pstCtrl, &stAct);
    if ((DM_TRUE == stAct.bLeaveRemote) && (NULL != g_stApp.pstNet) && ('\0' != stAct.acPeerId[0]))
    {
      yw__send_release_keys(stAct.acPeerId, stAct.au32ReleaseKeys, stAct.u32ReleaseCnt);
      yw__send_release_btns(stAct.acPeerId, stAct.u16ReleaseBtns);
      (void)yw_share_net_send_app(g_stApp.pstNet, stAct.acPeerId, (uint8)YW_SM_CTRL_LEAVE, NULL,
                                  0u);
    }
  }
}
static void yw__on_ctrl_timer(dm_timer_st *pT)
{
  yw_share_ctrl_mode_et eMode = YW_CTRL_LOCAL;
  yw_share_ctrl_act_st stAct;
  char aPeer[33];
  uint64 uNow = dm_hrtime() / 1000000ULL;

  (void)pT;
  if ((DM_TRUE == g_stApp.bStop) || (NULL == g_stApp.pstCtrl) || (NULL == g_stApp.pstNet))
  {
    return;
  }
  if ((DM_TRUE == g_stApp.bKm) && (DM_FALSE == g_stApp.bTrusted) &&
      (DM_TRUE == yw_plat_share_input_trusted()))
  {
    uint8 aP[24];
    dm_tlv_wr_st pw;
    yw__sync_layout();
    yw__sync_input_hook();
    dm_tlv_wr_init(&pw, aP, sizeof(aP));
    (void)dm_tlv_put_u8(&pw, YW_T_SHARE_EV_KIND, (uint8)YW_SHARE_EV_PERM_STATE);
    (void)dm_tlv_put_u8(&pw, YW_T_SHARE_KM_TRUSTED, g_stApp.bTrusted ? 1u : 0u);
    yw__notify(YW_TOPIC_SHARE_EVENT, &pw);
  }
  eMode = yw_share_ctrl_mode(g_stApp.pstCtrl);
  if (YW_CTRL_LOCAL == eMode)
  {
    return;
  }
  if (YW_CTRL_CONTROLLING == eMode)
  {
    yw_share_ctrl_active_peer(g_stApp.pstCtrl, aPeer);
    if ('\0' != aPeer[0])
    {
      (void)yw_share_net_send_app(g_stApp.pstNet, aPeer, (uint8)YW_SM_CTRL_HB, NULL, 0u);
    }
    yw_share_ctrl_tick(g_stApp.pstCtrl, uNow, &stAct);
    if (DM_TRUE == stAct.bStalled)
    {
      yw__set_swallow(DM_FALSE);
      if ('\0' != stAct.acPeerId[0])
      {
        yw__send_release_keys(stAct.acPeerId, stAct.au32ReleaseKeys, stAct.u32ReleaseCnt);
        yw__send_release_btns(stAct.acPeerId, stAct.u16ReleaseBtns);
        (void)yw_share_net_send_app(g_stApp.pstNet, stAct.acPeerId, (uint8)YW_SM_CTRL_LEAVE, NULL,
                                    0u);
      }
      yw__emit_stalled(stAct.acPeerId);
    }
    return;
  }
  yw_share_ctrl_tick(g_stApp.pstCtrl, uNow, &stAct);
  if (DM_TRUE == stAct.bStalled)
  {
    yw__inject_release_keys(stAct.au32ReleaseKeys, stAct.u32ReleaseCnt);
    yw__inject_release_btns((uint16)(stAct.u16ReleaseBtns | g_stApp.u16RemoteBtnMask));
    yw__emit_stalled(stAct.acPeerId);
  }
}
static void yw__stop(void)
{
  uint32 i = 0u;
  if (!g_stApp.bStop)
  {
    g_stApp.bStop = DM_TRUE;
    yw__set_swallow(DM_FALSE);
    if ((NULL != g_stApp.pstCtrl) && (YW_CTRL_CONTROLLED == yw_share_ctrl_mode(g_stApp.pstCtrl)))
    {
      yw__release_injected_all();
    }
    if (NULL != g_stApp.pstInput)
    {
      yw_plat_share_input_stop(g_stApp.pstInput);
      g_stApp.pstInput = NULL;
    }
    if (DM_TRUE == g_stApp.bTmrInit)
    {
      (void)dm_timer_stop(&g_stApp.stCtrlTmr);
      dm_close((dm_handle_st *)&g_stApp.stCtrlTmr, NULL);
      g_stApp.bTmrInit = DM_FALSE;
    }
    if (DM_TRUE == g_stApp.bAsyncInit)
    {
      dm_close((dm_handle_st *)&g_stApp.stRingAsync, NULL);
      g_stApp.bAsyncInit = DM_FALSE;
    }
    for (i = 0u; g_stApp.bSigs && (i < 2u); i++)
    {
      (void)dm_signal_stop(&g_stApp.astSig[i]);
      dm_close((dm_handle_st *)&g_stApp.astSig[i], NULL);
    }
    g_stApp.bSigs = DM_FALSE;
    yw_share_ring_destroy(g_stApp.pstRing);
    g_stApp.pstRing = NULL;
    dm_free_tag(g_stApp.pu8LastClip);
    g_stApp.pu8LastClip = NULL;
    g_stApp.u32LastClipCap = 0u;
    dm_free_tag(g_stApp.pcClipPathsBuf);
    g_stApp.pcClipPathsBuf = NULL;
    g_stApp.u32ClipTargetCnt = 0u;
    g_stApp.u32ClipTargetIdx = 0u;
    yw_share_xfer_destroy(g_stApp.pstClipXfer);
    yw_share_xfer_destroy(g_stApp.pstXfer);
    yw_share_ctrl_destroy(g_stApp.pstCtrl);
    yw_share_net_destroy(g_stApp.pstNet);
    g_stApp.pstClipXfer = NULL;
    g_stApp.pstXfer = NULL;
    g_stApp.pstCtrl = NULL;
    g_stApp.pstNet = NULL;
    (void)(g_stApp.acClipCache[0] ? dm_fs_rm_rf(g_stApp.acClipCache) : 0);
    (void)((DM_CONN_ID_INVALID != g_stApp.u64Conn) ? dm_link_close(g_stApp.u64Conn) : 0);
    g_stApp.u64Conn = DM_CONN_ID_INVALID;
    (void)(g_stApp.acIpc[0] ? (dm_link_fini(), 0) : 0);
  }
}
static void yw__on_net_ev(const yw_share_ev_st *pE, void *pU)
{
  uint8 aB[384];
  dm_tlv_wr_st w;
  (void)pU;
  if (pE && ((YW_SHARE_EV_GROUP == pE->u8Kind) || (YW_SHARE_EV_CONN == pE->u8Kind) ||
             (YW_SHARE_EV_DISC == pE->u8Kind) || (YW_SHARE_EV_LAYOUT == pE->u8Kind)))
  {
    yw__sync_layout();
  }
  if (pE && (DM_CONN_ID_INVALID != g_stApp.u64Conn))
  {
    dm_tlv_wr_init(&w, aB, sizeof(aB));
    (void)dm_tlv_put_u8(&w, YW_T_SHARE_EV_KIND, pE->u8Kind);
    (void)(pE->acPeerId[0] ? dm_tlv_put_str(&w, YW_T_SHARE_PEER_ID, pE->acPeerId) : 0);
    (void)(pE->acName[0] ? dm_tlv_put_str(&w, YW_T_SHARE_PEER_NAME, pE->acName) : 0);
    (void)(pE->acIp[0] ? dm_tlv_put_str(&w, YW_T_SHARE_IP, pE->acIp) : 0);
    (void)(pE->acCode[0] ? dm_tlv_put_str(&w, YW_T_SHARE_CODE, pE->acCode) : 0);
    (void)(pE->u16Port ? dm_tlv_put_u16(&w, YW_T_SHARE_PORT, pE->u16Port) : 0);
    (void)(pE->u8Why ? dm_tlv_put_u8(&w, YW_T_SHARE_JOIN_WHY, pE->u8Why) : 0);
    (void)((YW_SHARE_EV_VER_MISMATCH == pE->u8Kind)
               ? (dm_tlv_put_u32(&w, YW_T_SHARE_PROTO_VER, pE->u32SelfVer),
                  dm_tlv_put_u32(&w, YW_T_SHARE_PEER_VER, pE->u32PeerVer))
               : 0);
    yw__notify(YW_TOPIC_SHARE_EVENT, &w);
  }
}
static void yw__on_clip_restore(void *pU);
static void yw__on_ctrl_input_msg(const char *pP, const uint8 *pB, uint32 uL)
{
  yw_share_in_ev_st stEv;
  char aAct[33];
  int32 iX = 0;
  int32 iY = 0;

  if ((YW_CTRL_CONTROLLED != yw_share_ctrl_mode(g_stApp.pstCtrl)) ||
      (DM_FALSE == yw_share_wire_dec_input(pB, uL, &stEv)))
  {
    return;
  }
  yw_share_ctrl_active_peer(g_stApp.pstCtrl, aAct);
  if (0 != strcmp(aAct, pP))
  {
    return;
  }
  yw_share_ctrl_on_remote_hb(g_stApp.pstCtrl, dm_hrtime() / 1000000ULL);
  yw_share_ctrl_map_ev_os(yw__peer_os(pP), yw_plat_share_os_id(), &stEv);
  if (YW_SHARE_IN_MOVE == stEv.u8Kind)
  {
    if (DM_TRUE == yw_share_ctrl_step_remote_pos(g_stApp.pstCtrl, stEv.i32X, stEv.i32Y, &iX, &iY))
    {
      yw__release_injected_all();
      yw_share_ctrl_on_remote_leave(g_stApp.pstCtrl);
      (void)yw_share_net_send_app(g_stApp.pstNet, pP, (uint8)YW_SM_CTRL_TAKE_BACK, NULL, 0u);
      return;
    }
    stEv.i32X = iX;
    stEv.i32Y = iY;
    stEv.u16Btn = g_stApp.u16RemoteBtnMask;
  }
  else if (YW_SHARE_IN_BTN == stEv.u8Kind)
  {
    if (stEv.u16Btn >= YW_SHARE_BTN_MAX)
    {
      return;
    }
    g_stApp.u16RemoteBtnMask =
        yw_share_ctrl_track_remote_btn(g_stApp.pstCtrl, stEv.u16Btn, stEv.u8Up);
    yw_share_ctrl_remote_pos(g_stApp.pstCtrl, &stEv.i32X, &stEv.i32Y);
  }
  else if (YW_SHARE_IN_KEY == stEv.u8Kind)
  {
    uint32 uExtraKey =
        yw_share_ctrl_track_remote_key(g_stApp.pstCtrl, stEv.u32Key, stEv.u8Up, stEv.u32Mods);
    (void)yw_plat_share_input_inject(&stEv);
    if (0u != uExtraKey)
    {
      yw_share_in_ev_st stRel;
      memset(&stRel, 0, sizeof(stRel));
      stRel.u8Kind = (uint8)YW_SHARE_IN_KEY;
      stRel.u8Up = 1u;
      stRel.u32Key = uExtraKey;
      stRel.u32Mods = stEv.u32Mods;
      (void)yw_plat_share_input_inject(&stRel);
    }
    return;
  }
  (void)yw_plat_share_input_inject(&stEv);
}
static void yw__on_ctrl_msg(const char *pP, uint8 uT, const uint8 *pB, uint32 uL)
{
  char aAct[33];
  uint64 uNow = dm_hrtime() / 1000000ULL;

  if ((NULL == g_stApp.pstCtrl) || (NULL == pP))
  {
    return;
  }
  if (YW_SM_CTRL_ENTER == uT)
  {
    uint8 uEdge = 0u;
    uint16 uPm = 500u;
    uint32 uMods = 0u;
    int32 iX = 0;
    int32 iY = 0;
    if (DM_TRUE == yw_share_wire_dec_enter(pB, uL, &uEdge, &uPm, &uMods))
    {
      yw_share_rect_st astD[YW_SHARE_DISPLAY_MAX];
      yw_share_in_ev_st astModEv[4];
      uint32 uDispCnt = 0u;
      uint32 uModCnt = 0u;
      uint32 uI = 0u;
      if ((DM_SUCCESS == yw_plat_share_input_displays(astD, YW_SHARE_DISPLAY_MAX, &uDispCnt)) &&
          (uDispCnt > 0u))
      {
        yw_share_ctrl_set_displays(g_stApp.pstCtrl, astD, uDispCnt);
      }
      yw__set_swallow(DM_FALSE);
      yw__release_injected_all();
      uMods = yw_share_ctrl_map_mods_os(yw__peer_os(pP), yw_plat_share_os_id(), uMods);
      yw_share_ctrl_entry_pos(g_stApp.pstCtrl, (yw_share_edge_et)uEdge, uPm, &iX, &iY);
      yw_share_ctrl_on_remote_enter(g_stApp.pstCtrl, pP, iX, iY);
      (void)yw_plat_share_input_warp(iX, iY);
      uModCnt = yw_share_ctrl_sync_enter_mods(g_stApp.pstCtrl, uMods, astModEv);
      for (uI = 0u; uI < uModCnt; uI++)
      {
        (void)yw_plat_share_input_inject(&astModEv[uI]);
      }
    }
    return;
  }
  if (YW_SM_CTRL_INPUT == uT)
  {
    yw__on_ctrl_input_msg(pP, pB, uL);
    return;
  }
  if (YW_SM_CTRL_LEAVE == uT)
  {
    yw_share_ctrl_active_peer(g_stApp.pstCtrl, aAct);
    if ((YW_CTRL_CONTROLLED == yw_share_ctrl_mode(g_stApp.pstCtrl)) && (0 == strcmp(aAct, pP)))
    {
      yw__release_injected_all();
      yw_share_ctrl_on_remote_leave(g_stApp.pstCtrl);
    }
    return;
  }
  if (YW_SM_CTRL_TAKE_BACK == uT)
  {
    yw_share_ctrl_active_peer(g_stApp.pstCtrl, aAct);
    if ((YW_CTRL_CONTROLLING == yw_share_ctrl_mode(g_stApp.pstCtrl)) && (0 == strcmp(aAct, pP)))
    {
      yw_share_ctrl_act_st stAct;
      yw__set_swallow(DM_FALSE);
      yw_share_ctrl_force_local(g_stApp.pstCtrl, &stAct);
    }
    return;
  }
  if (YW_SM_CTRL_HB == uT)
  {
    yw_share_ctrl_mode_et eMode = yw_share_ctrl_mode(g_stApp.pstCtrl);
    yw_share_ctrl_active_peer(g_stApp.pstCtrl, aAct);
    if ((YW_CTRL_LOCAL != eMode) && (0 == strcmp(aAct, pP)))
    {
      yw_share_ctrl_on_remote_hb(g_stApp.pstCtrl, uNow);
      if ((YW_CTRL_CONTROLLED == eMode) && (NULL != g_stApp.pstNet))
      {
        (void)yw_share_net_send_app(g_stApp.pstNet, pP, (uint8)YW_SM_CTRL_HB, NULL, 0u);
      }
    }
    return;
  }
  if (YW_SM_CLIP_DATA == uT)
  {
    yw_share_clip_st stCl;
    if ((DM_TRUE == yw_share_wire_dec_clip(pB, uL, &stCl)) &&
        ((YW_SHARE_CLIP_TEXT == stCl.u8Kind) || (YW_SHARE_CLIP_CLEAR == stCl.u8Kind)))
    {
      (void)yw_share_ctrl_clip_on_remote(g_stApp.pstCtrl, &stCl);
    }
    return;
  }
  if (YW_SM_CLIP_RESTORE == uT)
  {
    yw__on_clip_restore(NULL);
  }
}
static void yw__on_app_msg(const char *pP, uint8 uT, const uint8 *pB, uint32 uL, void *pU)
{
  (void)pU;
  if ((uT >= YW_SM_XFER_OFFER) && (uT <= YW_SM_XFER_CANCEL))
  {
    yw_share_xfer_on_msg(g_stApp.pstXfer, pP, uT, pB, uL);
  }
  else if ((uT >= YW_SM_CLIP_XFER_OFFER) && (uT <= YW_SM_CLIP_XFER_CANCEL))
  {
    yw_share_xfer_on_msg(g_stApp.pstClipXfer, pP, uT, pB, uL);
  }
  else if ((uT >= YW_SM_CTRL_ENTER) && (uT <= YW_SM_CLIP_RESTORE))
  {
    yw__on_ctrl_msg(pP, uT, pB, uL);
  }
}
static void yw__on_peer_link(const char *pP, bool_t bOn, void *pU)
{
  (void)pU;
  if (DM_FALSE == bOn)
  {
    char aAct[33];
    yw_share_xfer_on_peer_off(g_stApp.pstXfer, pP);
    yw_share_xfer_on_peer_off(g_stApp.pstClipXfer, pP);
    yw_share_ctrl_active_peer(g_stApp.pstCtrl, aAct);
    if ((NULL != pP) && ('\0' != aAct[0]) && (0 == strcmp(aAct, pP)))
    {
      yw_share_ctrl_mode_et eMode = yw_share_ctrl_mode(g_stApp.pstCtrl);
      yw_share_ctrl_act_st stAct;
      yw__set_swallow(DM_FALSE);
      yw_share_ctrl_force_local(g_stApp.pstCtrl, &stAct);
      if (YW_CTRL_CONTROLLED == eMode)
      {
        yw__inject_release_keys(stAct.au32ReleaseKeys, stAct.u32ReleaseCnt);
        yw__inject_release_btns((uint16)(stAct.u16ReleaseBtns | g_stApp.u16RemoteBtnMask));
      }
      else
      {
        g_stApp.u16RemoteBtnMask = 0u;
      }
    }
  }
  yw__sync_layout();
}
static void yw__on_xfer_ev(const yw_share_xfer_ev_st *pE, void *pU)
{
  uint8 aB[512];
  dm_tlv_wr_st w;
  (void)pU;
  if (pE && (DM_CONN_ID_INVALID != g_stApp.u64Conn))
  {
    dm_tlv_wr_init(&w, aB, sizeof(aB));
    (void)dm_tlv_put_u32(&w, YW_T_SHARE_XFER_ID, pE->u32XferId);
    (void)dm_tlv_put_u8(&w, YW_T_SHARE_XFER_IS_SEND, pE->bIsSend ? 1u : 0u);
    (void)dm_tlv_put_u8(&w, YW_T_SHARE_XFER_STATE, pE->u8State);
    (void)dm_tlv_put_i32(&w, YW_T_ERR_CODE, pE->i32Err);
    (void)dm_tlv_put_u32(&w, YW_T_SHARE_XFER_COUNT, pE->u32Count);
    (void)dm_tlv_put_u64(&w, YW_T_DONE_BYTES, pE->u64Done);
    (void)dm_tlv_put_u64(&w, YW_T_TOTAL_BYTES, pE->u64Total);
    (void)dm_tlv_put_str(&w, YW_T_SHARE_PEER_ID, pE->acPeerId);
    (void)dm_tlv_put_str(&w, YW_T_SHARE_XFER_TITLE, pE->acTitle);
    yw__notify(YW_TOPIC_SHARE_XFER, &w);
  }
}
static void yw__on_clip_apply(const yw_share_clip_st *pCl, void *pU)
{
  uint8 *pB = (pCl && (DM_CONN_ID_INVALID != g_stApp.u64Conn))
                  ? (uint8 *)dm_malloc_tag(pCl->u32DataLen + 64u, YW_MEM_TAG_SHARE)
                  : NULL;
  dm_tlv_wr_st w;
  (void)pU;
  if (pB)
  {
    dm_tlv_wr_init(&w, pB, pCl->u32DataLen + 64u);
    (void)dm_tlv_put_u8(&w, YW_T_SHARE_EV_KIND, (uint8)YW_SHARE_EV_CLIP_APPLY);
    (void)dm_tlv_put_u8(&w, YW_T_SHARE_CLIP_KIND, pCl->u8Kind);
    (void)dm_tlv_put_u8(&w, YW_T_SHARE_CLIP_BACK, pCl->u8Back);
    (void)dm_tlv_put_u32(&w, YW_T_SHARE_CLIP_NO, pCl->u32No);
    (void)((pCl->pu8Data && pCl->u32DataLen && (pCl->u32DataLen <= YW_SHARE_CLIP_INLINE_MAX))
               ? dm_tlv_put_bytes(&w, YW_T_SHARE_CLIP_TEXT, pCl->pu8Data, pCl->u32DataLen)
               : 0);
    yw__notify(YW_TOPIC_SHARE_EVENT, &w);
    dm_free_tag(pB);
  }
}
static void yw__on_clip_restore(void *pU)
{
  uint8 aB[16];
  dm_tlv_wr_st w;
  (void)pU;
  dm_tlv_wr_init(&w, aB, sizeof(aB));
  (void)dm_tlv_put_u8(&w, YW_T_SHARE_EV_KIND, (uint8)YW_SHARE_EV_CLIP_RESTORE);
  yw__notify(YW_TOPIC_SHARE_EVENT, &w);
}
static void yw__clip_xfer_send_next(void)
{
  if ((NULL == g_stApp.pstClipXfer) || (NULL == g_stApp.pcClipPathsBuf))
  {
    return;
  }
  while (g_stApp.u32ClipTargetIdx < g_stApp.u32ClipTargetCnt)
  {
    const char *pcPeer = g_stApp.aacClipTargets[g_stApp.u32ClipTargetIdx++];
    size_t uLen = strlen(g_stApp.pcClipPathsBuf);
    char *pcCopy = (char *)dm_malloc_tag(uLen + 1u, YW_MEM_TAG_SHARE);
    const char *apPaths[YW_SHARE_CLIP_XFER_MAX_PATHS];
    uint32 uCnt = 0u;
    int rc = DM_INVALID;

    if (NULL == pcCopy)
    {
      return;
    }
    memcpy(pcCopy, g_stApp.pcClipPathsBuf, uLen + 1u);
    {
      char *pCur = pcCopy;
      while (('\0' != *pCur) && (uCnt < YW_SHARE_CLIP_XFER_MAX_PATHS))
      {
        char *pNl = strchr(pCur, '\n');
        char *pEnd = (NULL != pNl) ? pNl : (pCur + strlen(pCur));
        while ((pEnd > pCur) && ('\r' == *(pEnd - 1)))
        {
          pEnd--;
        }
        *pEnd = '\0';
        if ('\0' != *pCur)
        {
          apPaths[uCnt++] = pCur;
        }
        if (NULL == pNl)
        {
          break;
        }
        pCur = pNl + 1;
      }
    }
    if (uCnt > 0u)
    {
      rc = yw_share_xfer_send_titled(g_stApp.pstClipXfer, pcPeer, apPaths, uCnt,
                                     g_stApp.acClipTitle, NULL);
    }
    dm_free_tag(pcCopy);
    if (DM_SUCCESS == rc)
    {
      return;
    }
  }
}
static void yw__on_clip_xfer_ev(const yw_share_xfer_ev_st *pE, void *pU)
{
  (void)pU;
  if ((NULL != pE) && (DM_TRUE == pE->bIsSend) && ((uint8)YW_SHARE_XFER_ACTIVE != pE->u8State))
  {
    yw__clip_xfer_send_next();
  }
}
static bool_t yw__parse_u32_tok(const char **ppcCur, char chExpect, uint32 *pu32Out)
{
  const char *p = NULL;
  char *pEnd = NULL;
  unsigned long ulVal = 0ul;
  if ((NULL == ppcCur) || (NULL == *ppcCur) || (NULL == pu32Out))
  {
    return DM_FALSE;
  }
  p = *ppcCur;
  if ((*p < '0') || (*p > '9'))
  {
    return DM_FALSE;
  }
  errno = 0;
  ulVal = strtoul(p, &pEnd, 10);
  if ((0 != errno) || (NULL == pEnd) || (pEnd == p) || (*pEnd != chExpect))
  {
    return DM_FALSE;
  }
#if ULONG_MAX > 0xFFFFFFFFUL
  if (ulVal > (unsigned long)UINT32_MAX)
  {
    return DM_FALSE;
  }
#endif
  *pu32Out = (uint32)ulVal;
  *ppcCur = ('\0' == chExpect) ? pEnd : (pEnd + 1);
  return DM_TRUE;
}
static bool_t yw__parse_clip_xfer_title(const char *pcTitle, uint8 *pu8Kind, uint8 *pu8Back,
                                        uint32 *pu32No)
{
  const char *pCur = NULL;
  uint32 u32K = 0u;
  uint32 u32B = 0u;
  uint32 u32N = 0u;
  if ((NULL == pcTitle) || (NULL == pu8Kind) || (NULL == pu8Back) || (NULL == pu32No))
  {
    return DM_FALSE;
  }
  if (('C' != pcTitle[0]) || (':' != pcTitle[1]))
  {
    return DM_FALSE;
  }
  pCur = pcTitle + 2;
  if ((DM_FALSE == yw__parse_u32_tok(&pCur, ':', &u32K)) ||
      (DM_FALSE == yw__parse_u32_tok(&pCur, ':', &u32B)) ||
      (DM_FALSE == yw__parse_u32_tok(&pCur, '\0', &u32N)))
  {
    return DM_FALSE;
  }
  if (((u32K != (uint32)YW_SHARE_CLIP_FILE_PATHS) &&
       (u32K != (uint32)YW_SHARE_CLIP_IMAGE_PATH)) ||
      (0u == u32N))
  {
    return DM_FALSE;
  }
  *pu8Kind = (uint8)u32K;
  *pu8Back = (0u != u32B) ? 1u : 0u;
  *pu32No = u32N;
  return DM_TRUE;
}
static void yw__on_clip_xfer_recv_done(const char *pcPeerId, const char *pcTitle,
                                       const char *pcLocalPathsUtf8, uint32 u32PathCnt,
                                       uint64 u64TotalBytes, void *pU)
{
  uint8 u8Kind = 0u;
  uint8 u8Back = 0u;
  uint32 u32No = 0u;
  size_t uLen = 0u;
  yw_share_clip_st stCl;

  (void)pcPeerId;
  (void)pU;
  if ((NULL == g_stApp.pstCtrl) || (NULL == pcLocalPathsUtf8) || (0u == u32PathCnt) ||
      (DM_FALSE == yw__parse_clip_xfer_title(pcTitle, &u8Kind, &u8Back, &u32No)))
  {
    return;
  }
  uLen = strlen(pcLocalPathsUtf8);
  if ((0u == uLen) || (uLen > YW_SHARE_WIRE_CLIP_DATA_MAX))
  {
    return;
  }
  memset(&stCl, 0, sizeof(stCl));
  stCl.u8Kind = u8Kind;
  stCl.u8Back = u8Back;
  stCl.u32No = u32No;
  stCl.u32FileCnt = u32PathCnt;
  stCl.u32DataLen = (uint32)uLen;
  stCl.u64TotalBytes = (u64TotalBytes > 0u) ? u64TotalBytes : (uint64)uLen;
  stCl.pu8Data = (const uint8 *)pcLocalPathsUtf8;
  (void)yw_share_ctrl_clip_on_remote(g_stApp.pstCtrl, &stCl);
}
static int yw__op_send_files(void *pArg)
{
  dm_link_msg_st *pM = (dm_link_msg_st *)pArg;
  dm_tlv_rd_st r;
  dm_tlv_item_st it;
  char aId[33];
  const char *apP[YW_SHARE_SEND_PATH_MAX];
  char *pPool = (char *)dm_malloc_tag(pM->u32Len + YW_SHARE_SEND_PATH_MAX + 1u, YW_MEM_TAG_SHARE);
  size_t uOff = 0u;
  uint32 uCnt = 0u;
  uint32 uXid = 0u;
  bool_t bMany = DM_FALSE;
  uint8 aR[128];
  dm_tlv_wr_st w;
  int rc = pPool ? DM_RANGE : DM_ALLOC;
  yw__tlv_str(pM, YW_T_SHARE_PEER_ID, aId, sizeof(aId));
  dm_tlv_rd_init(&r, pM->pu8Data, pM->u32Len);
  while (pPool && (1 == dm_tlv_next(&r, &it)))
  {
    if ((YW_T_P2_MANIFEST_PATH == it.u16Tag) ||
        ((YW_T_SHARE_PATH == it.u16Tag) && (uCnt >= YW_SHARE_SEND_PATH_MAX)))
    {
      bMany = DM_TRUE;
    }
    else if (YW_T_SHARE_PATH == it.u16Tag)
    {
      apP[uCnt++] = pPool + uOff;
      (void)dm_tlv_as_cstr(&it, pPool + uOff, it.u32Len + 1u);
      uOff += (size_t)it.u32Len + 1u;
    }
  }
  dm_tlv_wr_init(&w, aR, sizeof(aR));
  if (pPool)
  {
    rc = bMany ? ((void)dm_tlv_put_str(&w, YW_T_ERR_MSG, YW__SH_MANY_MSG), DM_RANGE)
               : yw_share_xfer_send(g_stApp.pstXfer, aId, apP, uCnt, &uXid);
    (void)((DM_SUCCESS == rc) ? dm_tlv_put_u32(&w, YW_T_SHARE_XFER_ID, uXid) : 0);
  }
  dm_free_tag(pPool);
  yw__rep(pM->u64ConnID, pM->u32Seq, rc, &w);
  return DM_SUCCESS;
}
static int yw__op_clip_push(const dm_link_msg_st *pM, const char *pPeerId, dm_tlv_wr_st *pW)
{
  dm_tlv_item_st it;
  uint32 uNo = 0u;
  bool_t bHas = yw__tlv_find(pM, YW_T_SHARE_CLIP_TEXT, &it);
  uint64 uTot = yw__tlv_int(pM, YW_T_TOTAL_BYTES);
  yw_share_clip_st stCl = {.u8Kind = (uint8)yw__tlv_int(pM, YW_T_SHARE_CLIP_KIND),
                           .u8Back = (uint8)yw__tlv_int(pM, YW_T_SHARE_CLIP_BACK),
                           .u32FileCnt = (uint32)yw__tlv_int(pM, YW_T_SHARE_XFER_COUNT),
                           .u32DataLen = bHas ? it.u32Len : 0u,
                           .u64TotalBytes = uTot ? uTot : (bHas ? it.u32Len : 0u),
                           .pu8Data = bHas ? it.pu8Val : NULL};
  char aAct[33];
  int rc = DM_RANGE;

  if (stCl.u32DataLen > YW_SHARE_WIRE_CLIP_DATA_MAX)
  {
    return DM_RANGE;
  }
  if ((YW_SHARE_CLIP_FILE_PATHS == stCl.u8Kind) || (YW_SHARE_CLIP_IMAGE_PATH == stCl.u8Kind))
  {
    if ((NULL == stCl.pu8Data) || (0u == stCl.u32DataLen))
    {
      return DM_INVALID;
    }
    if ((stCl.u64TotalBytes > YW_SHARE_CLIP_XFER_MAX_BYTES) ||
        (stCl.u32FileCnt > YW_SHARE_CLIP_XFER_MAX_PATHS))
    {
      return DM_RANGE;
    }
  }
  rc = yw_share_ctrl_clip_push_local(g_stApp.pstCtrl, &stCl, &uNo);
  if (DM_SUCCESS != rc)
  {
    return rc;
  }
  stCl.u32No = uNo;
  yw_share_ctrl_active_peer(g_stApp.pstCtrl, aAct);
  if ((YW_SHARE_CLIP_FILE_PATHS == stCl.u8Kind) || (YW_SHARE_CLIP_IMAGE_PATH == stCl.u8Kind))
  {
    char *pcBuf = (char *)dm_malloc_tag((size_t)stCl.u32DataLen + 1u, YW_MEM_TAG_SHARE);
    if (NULL == pcBuf)
    {
      return DM_ALLOC;
    }
    memcpy(pcBuf, stCl.pu8Data, stCl.u32DataLen);
    pcBuf[stCl.u32DataLen] = '\0';
    g_stApp.stLastClip.u8Kind = 0u;
    g_stApp.u32ClipTargetCnt = 0u;
    g_stApp.u32ClipTargetIdx = 0u;
    (void)yw_share_xfer_cancel_send(g_stApp.pstClipXfer);
    dm_free_tag(g_stApp.pcClipPathsBuf);
    g_stApp.pcClipPathsBuf = pcBuf;
    (void)snprintf(g_stApp.acClipTitle, sizeof(g_stApp.acClipTitle), "C:%u:%u:%u",
                   (unsigned int)stCl.u8Kind, (unsigned int)stCl.u8Back, (unsigned int)uNo);
    if ((NULL != pPeerId) && ('\0' != pPeerId[0]))
    {
      (void)snprintf(g_stApp.aacClipTargets[0], sizeof(g_stApp.aacClipTargets[0]), "%s", pPeerId);
      g_stApp.u32ClipTargetCnt = 1u;
    }
    else if ('\0' != aAct[0])
    {
      (void)snprintf(g_stApp.aacClipTargets[0], sizeof(g_stApp.aacClipTargets[0]), "%s", aAct);
      g_stApp.u32ClipTargetCnt = 1u;
    }
    else
    {
      yw_share_member_info_st astM[YW_SHARE_MEMBER_MAX];
      uint32 uCnt = yw_share_net_members(g_stApp.pstNet, astM, YW_SHARE_MEMBER_MAX);
      uint32 uI = 0u;
      for (uI = 0u; (uI < uCnt) && (g_stApp.u32ClipTargetCnt < YW_SHARE_MEMBER_MAX); uI++)
      {
        if (DM_TRUE == astM[uI].bOnline)
        {
          (void)snprintf(g_stApp.aacClipTargets[g_stApp.u32ClipTargetCnt],
                         sizeof(g_stApp.aacClipTargets[0]), "%.*s",
                         (int)(sizeof(g_stApp.aacClipTargets[0]) - 1u), astM[uI].acId);
          g_stApp.u32ClipTargetCnt++;
        }
      }
    }
    yw__clip_xfer_send_next();
    (void)dm_tlv_put_u32(pW, YW_T_SHARE_CLIP_NO, uNo);
    return DM_SUCCESS;
  }
  yw__cache_local_clip(&stCl);
  if ((NULL != pPeerId) && ('\0' != pPeerId[0]))
  {
    (void)yw__send_clip_peer(pPeerId, &stCl);
  }
  else if ('\0' != aAct[0])
  {
    (void)yw__send_clip_peer(aAct, &stCl);
  }
  else
  {
    yw_share_member_info_st astM[YW_SHARE_MEMBER_MAX];
    uint32 uCnt = yw_share_net_members(g_stApp.pstNet, astM, YW_SHARE_MEMBER_MAX);
    uint32 uI = 0u;
    for (uI = 0u; uI < uCnt; uI++)
    {
      if (DM_TRUE == astM[uI].bOnline)
      {
        (void)yw__send_clip_peer(astM[uI].acId, &stCl);
      }
    }
  }
  (void)dm_tlv_put_u32(pW, YW_T_SHARE_CLIP_NO, uNo);
  return DM_SUCCESS;
}
static int yw__op_common(void *pArg)
{
  dm_link_msg_st *pM = (dm_link_msg_st *)pArg;
  char aId[33];
  char aIp[64];
  char aCd[16];
  uint8 aR[32];
  dm_tlv_wr_st w;
  int rc = DM_INVALID;
  yw__tlv_str(pM, YW_T_SHARE_PEER_ID, aId, sizeof(aId));
  dm_tlv_wr_init(&w, aR, sizeof(aR));
  switch (pM->u16ID)
  {
  case YW_OP_P2_WORKER_SHUTDOWN:
    yw__rep(pM->u64ConnID, pM->u32Seq, DM_SUCCESS, NULL);
    yw__stop();
    return DM_SUCCESS;
  case YW_OP_SHARE_GET_SNAPSHOT:
  {
    uint8 *pO = (uint8 *)dm_malloc_tag((YW__SH_SNAP * 2u) + 256u, YW_MEM_TAG_SHARE);
    char *pJ = pO ? (char *)(pO + YW__SH_SNAP + 256u) : NULL;
    g_stApp.bTrusted = yw_plat_share_input_trusted();
    rc = pO ? yw_share_net_snapshot_json(g_stApp.pstNet, pJ, YW__SH_SNAP) : DM_ALLOC;
    if (pO)
    {
      yw_share_net_code(g_stApp.pstNet, aCd);
      yw_share_net_local_ip(aIp);
      dm_tlv_wr_init(&w, pO, YW__SH_SNAP + 256u);
      (void)dm_tlv_put_u8(&w, YW_T_SHARE_KM_TRUSTED, g_stApp.bTrusted ? 1u : 0u);
      (void)dm_tlv_put_str(&w, YW_T_SHARE_IP, aIp);
      (void)dm_tlv_put_str(&w, YW_T_SHARE_CODE, aCd);
      (void)((DM_SUCCESS == rc) ? dm_tlv_put_str(&w, YW_T_SHARE_SNAPSHOT_JSON, pJ) : 0);
    }
    yw__rep(pM->u64ConnID, pM->u32Seq, rc, pO ? &w : NULL);
    dm_free_tag(pO);
    return DM_SUCCESS;
  }
  case YW_OP_SHARE_SET_OPT:
  {
    uint8 uK = (uint8)yw__tlv_int(pM, YW_T_P2_OPT_KEY);
    bool_t bV = (0u != yw__tlv_int(pM, YW_T_P2_BOOL_VAL)) ? DM_TRUE : DM_FALSE;
    rc = DM_SUCCESS;
    g_stApp.bKm = (YW_P2_OPT_SHARE_KM == uK) ? bV : g_stApp.bKm;
    g_stApp.bTakeBack = (YW_P2_OPT_SHARE_TAKE_BACK == uK) ? bV : g_stApp.bTakeBack;
    g_stApp.bEdgeGuard = (YW_P2_OPT_SHARE_EDGE_GUARD == uK) ? bV : g_stApp.bEdgeGuard;
    if ((YW_P2_OPT_SHARE_KM == uK) && bV)
    {
      uint8 aP[24];
      dm_tlv_wr_st pw;
      g_stApp.bTrusted = yw_plat_share_input_trusted();
      yw_share_ctrl_set_perms(g_stApp.pstCtrl, g_stApp.bTrusted,
                              yw_plat_share_input_secure_input());
      dm_tlv_wr_init(&pw, aP, sizeof(aP));
      (void)dm_tlv_put_u8(&pw, YW_T_SHARE_EV_KIND, (uint8)YW_SHARE_EV_PERM_STATE);
      (void)dm_tlv_put_u8(&pw, YW_T_SHARE_KM_TRUSTED, g_stApp.bTrusted ? 1u : 0u);
      yw__notify(YW_TOPIC_SHARE_EVENT, &pw);
    }
    (void)((YW_P2_OPT_SHARE_RECV_DIR == uK)
               ? (yw__tlv_str(pM, YW_T_SHARE_PATH, g_stApp.acRecv, sizeof(g_stApp.acRecv)),
                  yw_share_xfer_set_recv_dir(g_stApp.pstXfer, g_stApp.acRecv))
               : 0);
    yw_share_ctrl_set_opts(g_stApp.pstCtrl, g_stApp.bKm, g_stApp.bTakeBack, g_stApp.bEdgeGuard);
    if (YW_P2_OPT_SHARE_KM == uK)
    {
      yw__sync_layout();
      yw__sync_input_hook();
    }
    break;
  }
  case YW_OP_SHARE_JOIN:
    yw__tlv_str(pM, YW_T_SHARE_IP, aIp, sizeof(aIp));
    yw__tlv_str(pM, YW_T_SHARE_CODE, aCd, sizeof(aCd));
    rc = yw_share_net_join(g_stApp.pstNet, aIp, (uint16)yw__tlv_int(pM, YW_T_SHARE_PORT), aCd);
    break;
  case YW_OP_SHARE_CONFIRM:
    rc = yw_share_net_confirm(g_stApp.pstNet, aId,
                              (0u != yw__tlv_int(pM, YW_T_P2_BOOL_VAL)) ? DM_TRUE : DM_FALSE);
    break;
  case YW_OP_SHARE_RENEW_CODE:
    rc = yw_share_net_renew_code(g_stApp.pstNet, aCd);
    (void)((DM_SUCCESS == rc) ? dm_tlv_put_str(&w, YW_T_SHARE_CODE, aCd) : 0);
    break;
  case YW_OP_SHARE_FORGET:
    rc = yw_share_net_forget(g_stApp.pstNet, aId);
    if (DM_SUCCESS == rc)
    {
      yw__sync_layout();
    }
    break;
  case YW_OP_SHARE_PLACE:
    rc = yw_share_net_place(g_stApp.pstNet, aId, (int32)yw__tlv_int(pM, YW_T_SHARE_GRID_X),
                            (int32)yw__tlv_int(pM, YW_T_SHARE_GRID_Y));
    if (DM_SUCCESS == rc)
    {
      yw__sync_layout();
    }
    break;
  case YW_OP_SHARE_CANCEL_XFER:
    rc = yw_share_xfer_cancel(g_stApp.pstXfer, (uint32)yw__tlv_int(pM, YW_T_SHARE_XFER_ID));
    break;
  case YW_OP_SHARE_CLIP_PUSH:
    rc = yw__op_clip_push(pM, aId, &w);
    break;
  default:
    break;
  }
  yw__rep(pM->u64ConnID, pM->u32Seq, rc, &w);
  return DM_SUCCESS;
}
static void yw__on_hello_resp(const dm_link_resp_st *pR, void *pU)
{
  (void)pU;
  (void)(((!pR) || (DM_SUCCESS != pR->i32Status)) ? (yw__stop(), 0) : 0);
}
static void yw__on_ipc_ev(dm_link_conn_ev_et eEv, dm_conn_id_t uC, int iErr, void *pU)
{
  uint8 aB[64];
  dm_tlv_wr_st w;
  dm_link_req_opt_st stO = {.u64ConnID = uC,
                            .u16OpID = (uint16)YW_OP_P2_WORKER_HELLO,
                            .u32TimeoutMs = 3000u,
                            .pvData = aB,
                            .pfOnResp = yw__on_hello_resp};
  (void)iErr;
  (void)pU;
  if (DM_LINK_EV_OPEN != eEv)
  {
    g_stApp.u64Conn = DM_CONN_ID_INVALID;
    yw__stop();
    return;
  }
  g_stApp.u64Conn = uC;
  dm_tlv_wr_init(&w, aB, sizeof(aB));
  (void)dm_tlv_put_u8(&w, YW_T_P2_SLOT, (uint8)g_stApp.u16Slot);
  (void)dm_tlv_put_i64(&w, YW_T_P2_PID, (int64)dm_os_getpid());
  (void)dm_tlv_put_bytes(&w, YW_T_P2_NONCE, g_stApp.au8Nonce, YW_IPC_P2_NONCE_LEN);
  (void)dm_tlv_put_u8(&w, YW_T_CLIENT_ROLE, (uint8)YW_CLIENT_ROLE_SHARE_DAEMON);
  stO.u32Len = (uint32)dm_tlv_wr_len(&w);
  (void)dm_link_request(&stO);
  yw_share_wipe(g_stApp.au8Nonce, sizeof(g_stApp.au8Nonce));
}
static void yw__on_sig(dm_signal_st *pS, int iN)
{
  (void)pS;
  (void)iN;
  yw__stop();
}
static void yw__parse_args(int argc, char **argv)
{
  static const char *const s_apK[8] = {"--ipc",  "--data-dir", "--run-dir",  "--recv-dir",
                                       "--name", "--slot",     "--tcp-port", "--udp-port"};
  char *apD[5] = {g_stApp.acIpc, g_stApp.acData, g_stApp.acRun, g_stApp.acRecv, g_stApp.acName};
  uint16 *apU[3] = {&g_stApp.u16Slot, &g_stApp.u16Tcp, &g_stApp.u16Udp};
  int i = 1;
  g_stApp.u16Tcp = g_stApp.u16Udp = YW_SHARE_PORT_DEFAULT;
  g_stApp.bTakeBack = g_stApp.bEdgeGuard = DM_TRUE;
  (void)snprintf(g_stApp.acName, sizeof(g_stApp.acName), "%s", "Yiwei");
  for (i = 1; (i < argc) && argv && argv[i]; i++)
  {
    uint32 k = 0u;
    g_stApp.bHelp = ((0 == strcmp(argv[i], "--help")) || (0 == strcmp(argv[i], "-h")))
                        ? DM_TRUE
                        : g_stApp.bHelp;
    g_stApp.bStandalone = (0 == strcmp(argv[i], "--standalone")) ? DM_TRUE : g_stApp.bStandalone;
    for (k = 0u; ((i + 1) < argc) && (k < 8u); k++)
    {
      if (0 == strcmp(argv[i], s_apK[k]))
      {
        (void)((k < 5u) ? snprintf(apD[k], (4u == k) ? sizeof(g_stApp.acName) : YW__SH_PMAX, "%s",
                                   argv[++i])
                        : (int)(*apU[k - 5u] = (uint16)strtoul(argv[++i], NULL, 10)));
        break;
      }
    }
  }
}
int main(int argc, char **argv)
{
  static const uint16 s_auOps[] = {
      YW_OP_P2_WORKER_SHUTDOWN, YW_OP_SHARE_GET_SNAPSHOT, YW_OP_SHARE_SET_OPT, YW_OP_SHARE_JOIN,
      YW_OP_SHARE_CONFIRM,      YW_OP_SHARE_RENEW_CODE,   YW_OP_SHARE_FORGET,  YW_OP_SHARE_PLACE,
      YW_OP_SHARE_CANCEL_XFER,  YW_OP_SHARE_CLIP_PUSH};
  static const int s_aiSig[2] = {SIGINT, SIGTERM};
  char aLk[YW__SH_PMAX + 32u];
  char aStg[YW__SH_PMAX + 32u];
  yw_share_net_ops_st stNO = {yw__on_net_ev, yw__on_app_msg, yw__on_peer_link, NULL};
  yw_share_ctrl_ops_st stCO = {yw__on_clip_apply, yw__on_clip_restore, NULL};
  uint32 i = 0u;
  memset(&g_stApp, 0, sizeof(g_stApp));
  g_stApp.u64Conn = DM_CONN_ID_INVALID;
  dm_mem_tag_name(YW_MEM_TAG_SHARE, "yw.share");
  yw__parse_args(argc, argv);
  if (g_stApp.bHelp)
  {
    return 0;
  }
  (void)((!g_stApp.acData[0]) ? yw_plat_user_data_dir(g_stApp.acData, YW__SH_PMAX) : 0);
  (void)((!g_stApp.acRun[0]) ? snprintf(g_stApp.acRun, YW__SH_PMAX, "%.*s/run",
                                        (int)(YW__SH_PMAX - 8u), g_stApp.acData)
                             : 0);
  (void)((!g_stApp.acRecv[0]) ? snprintf(g_stApp.acRecv, YW__SH_PMAX, "%.*s/recv",
                                         (int)(YW__SH_PMAX - 8u), g_stApp.acData)
                              : 0);
  (void)(dm_fs_mkdir_p(g_stApp.acData, 0700), dm_fs_mkdir_p(g_stApp.acRun, 0700),
         dm_fs_mkdir_p(g_stApp.acRecv, 0755));
  (void)snprintf(aLk, sizeof(aLk), "%s/yiwei_share_d.lock", g_stApp.acRun);
  if ((DM_OK != dm_flock_open(aLk, &g_stApp.pstLock)) ||
      (DM_OK != dm_flock_try_lock(g_stApp.pstLock, DM_FLOCK_EXCLUSIVE)))
  {
    dm_flock_close(g_stApp.pstLock);
    return YW__SH_LOCK_EXIT;
  }
  (void)snprintf(aStg, sizeof(aStg), "%s/clip_stage", g_stApp.acRun);
  (void)snprintf(g_stApp.acClipCache, sizeof(g_stApp.acClipCache), "%.*s/clip_cache",
                 (int)(YW__SH_PMAX - 16u), g_stApp.acRun);
  (void)dm_fs_rm_rf(g_stApp.acClipCache);
  (void)dm_fs_mkdir_p(g_stApp.acClipCache, 0700);
  {
    yw_share_xfer_cfg_st stClipXCfg = {.u8MsgBase = (uint8)YW_SM_CLIP_XFER_OFFER,
                                       .u32MaxItems = YW_SHARE_CLIP_XFER_MAX_FILES,
                                       .u64MaxBytes = YW_SHARE_CLIP_XFER_MAX_BYTES,
                                       .bBatchSubdir = DM_TRUE,
                                       .pfOnRecvPaths = yw__on_clip_xfer_recv_done};
    if (((!g_stApp.bStandalone) && g_stApp.acIpc[0] &&
         (DM_SUCCESS != yw_plat_proc_worker_read_nonce_and_arm_watchdog(g_stApp.au8Nonce))) ||
        (DM_SUCCESS !=
         yw_share_net_create(&(yw_share_net_cfg_st){g_stApp.acData, g_stApp.acName, g_stApp.u16Tcp,
                                                    g_stApp.u16Udp, 0u, 0u, 0u},
                             &stNO, &g_stApp.pstNet)) ||
        (DM_SUCCESS != yw_share_xfer_create(g_stApp.pstNet, g_stApp.acRecv, yw__on_xfer_ev, NULL,
                                            &g_stApp.pstXfer)) ||
        (DM_SUCCESS != yw_share_xfer_create_ex(g_stApp.pstNet, g_stApp.acClipCache, &stClipXCfg,
                                               yw__on_clip_xfer_ev, NULL, &g_stApp.pstClipXfer)) ||
        (DM_SUCCESS != yw_share_ctrl_create(aStg, &stCO, &g_stApp.pstCtrl)) ||
        (DM_SUCCESS != yw_share_ring_create(yw__on_ring_wake, NULL, &g_stApp.pstRing)))
    {
      yw__stop();
      dm_flock_close(g_stApp.pstLock);
      return 3;
    }
  }
  atomic_init(&g_stApp.u8HookSwallow, 0u);
  if (0 == dm_async_init(dm_default_loop(), &g_stApp.stRingAsync, yw__on_ring_async))
  {
    g_stApp.bAsyncInit = DM_TRUE;
  }
  if (0 == dm_timer_init(dm_default_loop(), &g_stApp.stCtrlTmr))
  {
    g_stApp.bTmrInit = DM_TRUE;
    (void)dm_timer_start(&g_stApp.stCtrlTmr, yw__on_ctrl_timer, YW__SH_CTRL_TICK_MS,
                         YW__SH_CTRL_TICK_MS);
  }
  yw_share_ctrl_set_opts(g_stApp.pstCtrl, g_stApp.bKm, g_stApp.bTakeBack, g_stApp.bEdgeGuard);
  yw__sync_layout();
  yw__sync_input_hook();
  if ((0 == dm_signal_init(dm_default_loop(), &g_stApp.astSig[0])) &&
      (0 == dm_signal_init(dm_default_loop(), &g_stApp.astSig[1])))
  {
    g_stApp.bSigs = DM_TRUE;
    (void)(dm_signal_start(&g_stApp.astSig[0], yw__on_sig, s_aiSig[0]),
           dm_signal_start(&g_stApp.astSig[1], yw__on_sig, s_aiSig[1]));
  }
  if (g_stApp.acIpc[0])
  {
    (void)dm_link_init();
    dm_link_conn_cb_set(yw__on_ipc_ev, NULL);
    (void)dm_link_request_register(YW_OP_SHARE_SEND_FILES, yw__op_send_files, NULL, NULL);
    for (i = 0u; i < (sizeof(s_auOps) / sizeof(s_auOps[0])); i++)
    {
      (void)dm_link_request_register(s_auOps[i], yw__op_common, NULL, NULL);
    }
    (void)dm_link_dial(DM_LINK_PROTO_IPC, g_stApp.acIpc, 0u, NULL);
  }
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  yw__stop();
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  dm_flock_close(g_stApp.pstLock);
  return 0;
}
