/**
 ******************************************************************************
 * @file    yw_sc_p2_proxy.c
 * @brief   P2 场景 64 槽有界异步代理表、超时回收与 HELLO 后延迟转发队列实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.sc.p2"
#include "yw_sc_p2_internal.h"
#include <dm/log.h>
#include <dm/mem.h>

#include <string.h> /* memcpy / memset */

static void yw__sc_p2_on_timer(dm_timer_st *pstTimer);

static void yw__sc_p2_on_timer_close(dm_handle_st *pstHandle)
{
  dm_free_tag(pstHandle);
  return;
}

static void *yw__sc_p2_pack_cookie(dm_in uint32 u32Idx, dm_in uint32 u32Gen)
{
  uintptr_t uVal = ((uintptr_t)(u32Gen & YW__P2_GEN_MASK) << 8u) | (uintptr_t)(u32Idx & 0xFFu);
  return (void *)uVal;
}

static void yw__sc_p2_unpack_cookie(dm_in void *pvCookie, dm_out uint32 *pu32Idx,
                                    dm_out uint32 *pu32Gen)
{
  uintptr_t uVal = (uintptr_t)pvCookie;
  *pu32Idx = (uint32)(uVal & 0xFFu);
  *pu32Gen = (uint32)((uVal >> 8u) & YW__P2_GEN_MASK);
  return;
}

static void yw__sc_p2_reschedule_timer(dm_io yw_sc_p2_t *pstSc)
{
  uint64 u64MinNs = 0u;
  uint32 u32I = 0u;

  if ((NULL == pstSc) || (NULL == pstSc->pstTimer) ||
      dm_is_closing((dm_handle_st *)pstSc->pstTimer))
  {
    return;
  }
  for (u32I = 0u; u32I < YW_SC_P2_PROXY_MAX; u32I++)
  {
    const yw_p2_proxy_slot_st *pstSlot = &pstSc->astProxies[u32I];
    if ((DM_TRUE == pstSlot->bUsed) && (pstSlot->u64DeadlineNs > 0u) &&
        ((0u == u64MinNs) || (pstSlot->u64DeadlineNs < u64MinNs)))
    {
      u64MinNs = pstSlot->u64DeadlineNs;
    }
  }
  if (0u == u64MinNs)
  {
    (void)dm_timer_stop(pstSc->pstTimer);
    return;
  }
  {
    uint64 u64NowNs = dm_hrtime();
    uint64 u64DelayMs = 1u;
    if (u64MinNs > u64NowNs)
    {
      u64DelayMs = (u64MinNs - u64NowNs + YW__P2_NS_PER_MS - 1u) / YW__P2_NS_PER_MS;
    }
    (void)dm_timer_start(pstSc->pstTimer, yw__sc_p2_on_timer, u64DelayMs, 0u);
  }
  return;
}

static void yw__sc_p2_slot_clear(dm_io yw_p2_proxy_slot_st *pstSlot)
{
  if (NULL != pstSlot->pu8SavedBody)
  {
    dm_free_tag(pstSlot->pu8SavedBody);
    pstSlot->pu8SavedBody = NULL;
  }
  memset(pstSlot, 0, sizeof(*pstSlot));
  return;
}

static int yw__sc_p2_slot_alloc(dm_io yw_sc_p2_t *pstSc, dm_out uint32 *pu32IdxOut)
{
  uint32 u32I = 0u;

  for (u32I = 0u; u32I < YW_SC_P2_PROXY_MAX; u32I++)
  {
    if (DM_FALSE == pstSc->astProxies[u32I].bUsed)
    {
      yw_p2_proxy_slot_st *pstSlot = &pstSc->astProxies[u32I];
      uint32 u32Gen = ++pstSc->u32NextGen;
      if (0u == (u32Gen & YW__P2_GEN_MASK))
      {
        u32Gen = ++pstSc->u32NextGen;
      }
      memset(pstSlot, 0, sizeof(*pstSlot));
      pstSlot->bUsed = DM_TRUE;
      pstSlot->u32Gen = u32Gen & YW__P2_GEN_MASK;
      *pu32IdxOut = u32I;
      return DM_SUCCESS;
    }
  }
  return DM_BUSY;
}

static void yw__sc_p2_on_worker_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  yw_sc_p2_t *pstSc = g_pstYwScP2Active;
  uint32 u32Idx = 0u;
  uint32 u32Gen = 0u;
  yw_p2_proxy_slot_st *pstSlot = NULL;
  yw_p2_proxy_kind_et eKind = YW_P2_PROXY_RAW;
  dm_conn_id_t u64PanelConn = DM_CONN_ID_INVALID;
  uint32 u32PanelReq = 0u;
  int32 i32Status = DM_SUCCESS;

  if ((NULL == pstSc) || (NULL == pstResp))
  {
    return;
  }
  yw__sc_p2_unpack_cookie(pvUser, &u32Idx, &u32Gen);
  if (u32Idx >= YW_SC_P2_PROXY_MAX)
  {
    return;
  }
  pstSlot = &pstSc->astProxies[u32Idx];
  if ((DM_FALSE == pstSlot->bUsed) || (pstSlot->u32Gen != u32Gen) ||
      (pstSlot->u32WorkerReqID != pstResp->u32ReqID))
  {
    return;
  }

  eKind = pstSlot->eKind;
  u64PanelConn = pstSlot->u64PanelConnID;
  u32PanelReq = pstSlot->u32PanelReqID;
  i32Status = pstResp->i32Status;
  if (DM_LINK_ERR_STATE == i32Status)
  {
    i32Status = YW_ERR_SHARE_NOT_RUNNING;
  }

  yw__sc_p2_slot_clear(pstSlot);
  yw__sc_p2_reschedule_timer(pstSc);

  if ((YW_P2_PROXY_FIRE_FORGET == eKind) || (DM_CONN_ID_INVALID == u64PanelConn))
  {
    return;
  }
  if (YW_P2_PROXY_GET_STATE == eKind)
  {
    if (DM_SUCCESS == i32Status)
    {
      yw__sc_p2_update_mirror(pstSc, YW_TOPIC_SHARE_EVENT, pstResp->pu8Data, pstResp->u32Len);
      yw__sc_p2_reply_state(pstSc, u64PanelConn, u32PanelReq, pstResp->pu8Data, pstResp->u32Len);
    }
    else
    {
      (void)dm_link_response(u64PanelConn, u32PanelReq, i32Status, NULL, 0u);
    }
    return;
  }
  (void)dm_link_response(u64PanelConn, u32PanelReq, i32Status, pstResp->pu8Data, pstResp->u32Len);
  return;
}

static void yw__sc_p2_on_timer(dm_timer_st *pstTimer)
{
  yw_sc_p2_t *pstSc = (yw_sc_p2_t *)pstTimer->data;
  uint64 u64NowNs = 0u;
  uint32 u32I = 0u;

  if ((NULL == pstSc) || (pstSc != g_pstYwScP2Active))
  {
    return;
  }
  u64NowNs = dm_hrtime();
  for (u32I = 0u; u32I < YW_SC_P2_PROXY_MAX; u32I++)
  {
    yw_p2_proxy_slot_st *pstSlot = &pstSc->astProxies[u32I];
    if ((DM_TRUE == pstSlot->bUsed) && (pstSlot->u64DeadlineNs > 0u) &&
        (u64NowNs >= pstSlot->u64DeadlineNs))
    {
      dm_conn_id_t u64PanelConn = pstSlot->u64PanelConnID;
      uint32 u32PanelReq = pstSlot->u32PanelReqID;
      uint32 u32WorkerReq = pstSlot->u32WorkerReqID;
      yw_p2_proxy_kind_et eKind = pstSlot->eKind;

      yw__sc_p2_slot_clear(pstSlot);
      if (0u != u32WorkerReq)
      {
        (void)dm_link_request_cancel(u32WorkerReq);
      }
      if ((YW_P2_PROXY_FIRE_FORGET != eKind) && (DM_CONN_ID_INVALID != u64PanelConn))
      {
        (void)dm_link_response(u64PanelConn, u32PanelReq, DM_TIMEOUT, NULL, 0u);
      }
    }
  }
  yw__sc_p2_reschedule_timer(pstSc);
  return;
}

static int yw__sc_p2_dispatch_slot(dm_io yw_sc_p2_t *pstSc, dm_in uint32 u32Idx,
                                   dm_in dm_conn_id_t u64WorkerConn, dm_in const uint8 *pu8Body,
                                   dm_in uint32 u32Len)
{
  yw_p2_proxy_slot_st *pstSlot = &pstSc->astProxies[u32Idx];
  dm_link_req_opt_st stOpt;
  uint32 u32TimeoutMs = (YW_P2_PROXY_FIRE_FORGET == pstSlot->eKind) ? YW_P2_STOP_TIMEOUT_MS
                                                                    : YW_SC_P2_PROXY_TIMEOUT_MS;
  int iRc = DM_SUCCESS;

  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.u64ConnID = u64WorkerConn;
  stOpt.u16OpID = pstSlot->u16OpID;
  stOpt.u32TimeoutMs = u32TimeoutMs;
  stOpt.pvData = pu8Body;
  stOpt.u32Len = u32Len;
  stOpt.pfOnResp = yw__sc_p2_on_worker_resp;
  stOpt.pvUser = yw__sc_p2_pack_cookie(u32Idx, pstSlot->u32Gen);
  stOpt.pu32ReqIDOut = &pstSlot->u32WorkerReqID;

  pstSlot->u64WorkerConnID = u64WorkerConn;
  pstSlot->bWaitingEnsure = DM_FALSE;
  pstSlot->u64DeadlineNs = dm_hrtime() + ((uint64)u32TimeoutMs * YW__P2_NS_PER_MS);

  iRc = dm_link_request(&stOpt);
  if (DM_SUCCESS != iRc)
  {
    yw__sc_p2_slot_clear(pstSlot);
    yw__sc_p2_reschedule_timer(pstSc);
    return (DM_LINK_ERR_STATE == iRc) ? YW_ERR_SHARE_NOT_RUNNING : iRc;
  }
  yw__sc_p2_reschedule_timer(pstSc);
  return DM_SUCCESS;
}

static void yw__sc_p2_on_ensure_ready(dm_in int iStatus, dm_in uint64 u64Token, dm_io void *pvUser)
{
  yw_sc_p2_t *pstSc = g_pstYwScP2Active;
  uint32 u32Idx = 0u;
  uint32 u32Gen = 0u;
  yw_p2_proxy_slot_st *pstSlot = NULL;
  dm_conn_id_t u64PanelConn = DM_CONN_ID_INVALID;
  uint32 u32PanelReq = 0u;
  int iRc = DM_SUCCESS;

  if (NULL == pstSc)
  {
    return;
  }
  yw__sc_p2_unpack_cookie(pvUser, &u32Idx, &u32Gen);
  if (u32Idx >= YW_SC_P2_PROXY_MAX)
  {
    return;
  }
  pstSlot = &pstSc->astProxies[u32Idx];
  if ((DM_FALSE == pstSlot->bUsed) || (pstSlot->u32Gen != u32Gen) ||
      (DM_FALSE == pstSlot->bWaitingEnsure))
  {
    return;
  }
  u64PanelConn = pstSlot->u64PanelConnID;
  u32PanelReq = pstSlot->u32PanelReqID;

  if ((DM_OK != iStatus) || (DM_CONN_ID_INVALID == u64Token))
  {
    yw__sc_p2_slot_clear(pstSlot);
    yw__sc_p2_reschedule_timer(pstSc);
    if (DM_CONN_ID_INVALID != u64PanelConn)
    {
      (void)dm_link_response(u64PanelConn, u32PanelReq,
                             (DM_OK != iStatus) ? iStatus : YW_ERR_P2_SPAWN_FAIL, NULL, 0u);
    }
    return;
  }
  if (DM_TRUE == pstSc->bInHello)
  {
    /* 延迟至 HELLO 响应发出后再统一派发，杜绝线协议业务请求先于 HELLO 响应到达 */
    pstSlot->bWaitingEnsure = DM_FALSE;
    pstSlot->bDeferredDispatch = DM_TRUE;
    pstSlot->u64WorkerConnID = (dm_conn_id_t)u64Token;
    return;
  }
  iRc = yw__sc_p2_dispatch_slot(pstSc, u32Idx, (dm_conn_id_t)u64Token, pstSlot->pu8SavedBody,
                                pstSlot->u32SavedLen);
  if ((DM_SUCCESS != iRc) && (DM_CONN_ID_INVALID != u64PanelConn))
  {
    (void)dm_link_response(u64PanelConn, u32PanelReq, iRc, NULL, 0u);
  }
  return;
}

void yw__sc_p2_flush_deferred(dm_io yw_sc_p2_t *pstSc, dm_in yw_p2_slot_et eSlot,
                              dm_in dm_conn_id_t u64WorkerConn)
{
  uint32 u32I = 0u;

  for (u32I = 0u; u32I < YW_SC_P2_PROXY_MAX; u32I++)
  {
    yw_p2_proxy_slot_st *pstSlot = &pstSc->astProxies[u32I];
    dm_conn_id_t u64PanelConn = DM_CONN_ID_INVALID;
    uint32 u32PanelReq = 0u;
    int iRc = DM_SUCCESS;

    if ((DM_FALSE == pstSlot->bUsed) || (DM_FALSE == pstSlot->bDeferredDispatch) ||
        (eSlot != pstSlot->eSlot))
    {
      continue;
    }
    pstSlot->bDeferredDispatch = DM_FALSE;
    u64PanelConn = pstSlot->u64PanelConnID;
    u32PanelReq = pstSlot->u32PanelReqID;
    if ((DM_CONN_ID_INVALID == u64WorkerConn) || (pstSc->au64WorkerConn[eSlot] != u64WorkerConn))
    {
      yw__sc_p2_slot_clear(pstSlot);
      if (DM_CONN_ID_INVALID != u64PanelConn)
      {
        (void)dm_link_response(u64PanelConn, u32PanelReq, YW_ERR_SHARE_NOT_RUNNING, NULL, 0u);
      }
      continue;
    }
    iRc = yw__sc_p2_dispatch_slot(pstSc, u32I, u64WorkerConn, pstSlot->pu8SavedBody,
                                  pstSlot->u32SavedLen);
    if ((DM_SUCCESS != iRc) && (DM_CONN_ID_INVALID != u64PanelConn))
    {
      (void)dm_link_response(u64PanelConn, u32PanelReq, iRc, NULL, 0u);
    }
  }
  yw__sc_p2_reschedule_timer(pstSc);
  return;
}

int yw__sc_p2_forward_req(dm_io yw_sc_p2_t *pstSc, dm_in const dm_link_msg_st *pstMsg,
                          dm_in yw_p2_slot_et eSlot, dm_in yw_p2_proxy_kind_et eKind)
{
  yw_p2_state_et eState = YW_P2_STATE_STOPPED;
  dm_conn_id_t u64WorkerConn = pstSc->au64WorkerConn[eSlot];
  uint32 u32Idx = 0u;
  int iRc = DM_SUCCESS;

  if (NULL != pstSc->pstSup)
  {
    (void)yw_p2_sup_get_state(pstSc->pstSup, eSlot, &eState, NULL, NULL);
  }
  if ((YW_P2_STATE_READY != eState) || (DM_CONN_ID_INVALID == u64WorkerConn))
  {
    if (YW_P2_PROXY_FIRE_FORGET != eKind)
    {
      (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, YW_ERR_SHARE_NOT_RUNNING, NULL, 0u);
    }
    return DM_SUCCESS;
  }
  iRc = yw__sc_p2_slot_alloc(pstSc, &u32Idx);
  if (DM_SUCCESS != iRc)
  {
    if (YW_P2_PROXY_FIRE_FORGET != eKind)
    {
      (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, iRc, NULL, 0u);
    }
    return DM_SUCCESS;
  }
  pstSc->astProxies[u32Idx].eKind = eKind;
  pstSc->astProxies[u32Idx].eSlot = eSlot;
  pstSc->astProxies[u32Idx].u64PanelConnID =
      (YW_P2_PROXY_FIRE_FORGET == eKind) ? DM_CONN_ID_INVALID : pstMsg->u64ConnID;
  pstSc->astProxies[u32Idx].u32PanelReqID =
      (YW_P2_PROXY_FIRE_FORGET == eKind) ? 0u : pstMsg->u32Seq;
  pstSc->astProxies[u32Idx].u16OpID =
      (YW_P2_PROXY_GET_STATE == eKind) ? (uint16)YW_OP_SHARE_GET_SNAPSHOT : pstMsg->u16ID;

  iRc = yw__sc_p2_dispatch_slot(pstSc, u32Idx, u64WorkerConn,
                                (YW_P2_PROXY_GET_STATE == eKind) ? NULL : pstMsg->pu8Data,
                                (YW_P2_PROXY_GET_STATE == eKind) ? 0u : pstMsg->u32Len);
  if ((DM_SUCCESS != iRc) && (YW_P2_PROXY_FIRE_FORGET != eKind))
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, iRc, NULL, 0u);
  }
  return DM_SUCCESS;
}

int yw__sc_p2_proxy_ensure_forward(dm_io yw_sc_p2_t *pstSc, dm_in const dm_link_msg_st *pstMsg,
                                   dm_in yw_p2_slot_et eSlot)
{
  uint32 u32Idx = 0u;
  int iRc = DM_SUCCESS;

  iRc = yw__sc_p2_slot_alloc(pstSc, &u32Idx);
  if (DM_SUCCESS != iRc)
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, iRc, NULL, 0u);
    return DM_SUCCESS;
  }
  pstSc->astProxies[u32Idx].eKind = YW_P2_PROXY_RAW;
  pstSc->astProxies[u32Idx].eSlot = eSlot;
  pstSc->astProxies[u32Idx].u64PanelConnID = pstMsg->u64ConnID;
  pstSc->astProxies[u32Idx].u32PanelReqID = pstMsg->u32Seq;
  pstSc->astProxies[u32Idx].u16OpID = pstMsg->u16ID;
  pstSc->astProxies[u32Idx].bWaitingEnsure = DM_TRUE;
  pstSc->astProxies[u32Idx].u64DeadlineNs =
      dm_hrtime() + ((uint64)YW_SC_P2_PROXY_TIMEOUT_MS * YW__P2_NS_PER_MS);
  if (pstMsg->u32Len > 0u)
  {
    pstSc->astProxies[u32Idx].pu8SavedBody = (uint8 *)dm_malloc_tag(pstMsg->u32Len, YW_MEM_TAG_P2);
    if (NULL == pstSc->astProxies[u32Idx].pu8SavedBody)
    {
      yw__sc_p2_slot_clear(&pstSc->astProxies[u32Idx]);
      (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_ALLOC, NULL, 0u);
      return DM_SUCCESS;
    }
    memcpy(pstSc->astProxies[u32Idx].pu8SavedBody, pstMsg->pu8Data, pstMsg->u32Len);
    pstSc->astProxies[u32Idx].u32SavedLen = pstMsg->u32Len;
  }

  (void)yw_p2_sup_reset_crash_limit(pstSc->pstSup, eSlot);
  yw__sc_p2_reschedule_timer(pstSc);
  iRc = yw_p2_sup_ensure(pstSc->pstSup, eSlot, yw__sc_p2_on_ensure_ready,
                         yw__sc_p2_pack_cookie(u32Idx, pstSc->astProxies[u32Idx].u32Gen));
  if (DM_SUCCESS != iRc)
  {
    yw__sc_p2_slot_clear(&pstSc->astProxies[u32Idx]);
    yw__sc_p2_reschedule_timer(pstSc);
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, iRc, NULL, 0u);
  }
  return DM_SUCCESS;
}

int yw__sc_p2_proxy_init(dm_io yw_sc_p2_t *pstSc)
{
  int iRc = DM_SUCCESS;

  pstSc->pstTimer = (dm_timer_st *)dm_calloc_tag(1u, sizeof(dm_timer_st), YW_MEM_TAG_P2);
  if (NULL == pstSc->pstTimer)
  {
    return DM_ALLOC;
  }
  iRc = dm_timer_init(dm_default_loop(), pstSc->pstTimer);
  if (DM_SUCCESS != iRc)
  {
    dm_free_tag(pstSc->pstTimer);
    pstSc->pstTimer = NULL;
    return iRc;
  }
  pstSc->pstTimer->data = pstSc;
  return DM_SUCCESS;
}

void yw__sc_p2_proxy_cleanup(dm_io yw_sc_p2_t *pstSc)
{
  uint32 u32I = 0u;

  for (u32I = 0u; u32I < YW_SC_P2_PROXY_MAX; u32I++)
  {
    yw_p2_proxy_slot_st *pstSlot = &pstSc->astProxies[u32I];
    if (DM_TRUE == pstSlot->bUsed)
    {
      uint32 u32WorkerReq = pstSlot->u32WorkerReqID;
      yw__sc_p2_slot_clear(pstSlot);
      if (0u != u32WorkerReq)
      {
        (void)dm_link_request_cancel(u32WorkerReq);
      }
    }
  }
  if (NULL != pstSc->pstTimer)
  {
    dm_timer_st *pstTimer = pstSc->pstTimer;
    pstSc->pstTimer = NULL;
    pstTimer->data = NULL;
    (void)dm_timer_stop(pstTimer);
    if (!dm_is_closing((dm_handle_st *)pstTimer))
    {
      dm_close((dm_handle_st *)pstTimer, yw__sc_p2_on_timer_close);
    }
  }
  return;
}

void yw_sc_p2_on_conn_close(dm_io yw_sc_p2_t *pstSc, dm_in uint64 u64ConnID)
{
  uint32 u32I = 0u;

  if ((NULL == pstSc) || (DM_CONN_ID_INVALID == u64ConnID))
  {
    return;
  }
  for (u32I = 0u; u32I < (uint32)YW_P2_SLOT_MAX; u32I++)
  {
    if (pstSc->au64WorkerConn[u32I] == u64ConnID)
    {
      pstSc->au64WorkerConn[u32I] = DM_CONN_ID_INVALID;
    }
  }

  for (u32I = 0u; u32I < YW_SC_P2_PROXY_MAX; u32I++)
  {
    yw_p2_proxy_slot_st *pstSlot = &pstSc->astProxies[u32I];
    if (DM_FALSE == pstSlot->bUsed)
    {
      continue;
    }
    if (pstSlot->u64WorkerConnID == u64ConnID)
    {
      dm_conn_id_t u64PanelConn = pstSlot->u64PanelConnID;
      uint32 u32PanelReq = pstSlot->u32PanelReqID;
      uint32 u32WorkerReq = pstSlot->u32WorkerReqID;
      yw_p2_proxy_kind_et eKind = pstSlot->eKind;

      yw__sc_p2_slot_clear(pstSlot);
      if (0u != u32WorkerReq)
      {
        (void)dm_link_request_cancel(u32WorkerReq);
      }
      if ((YW_P2_PROXY_FIRE_FORGET != eKind) && (DM_CONN_ID_INVALID != u64PanelConn))
      {
        (void)dm_link_response(u64PanelConn, u32PanelReq, YW_ERR_SHARE_NOT_RUNNING, NULL, 0u);
      }
    }
    else if (pstSlot->u64PanelConnID == u64ConnID)
    {
      uint32 u32WorkerReq = pstSlot->u32WorkerReqID;
      yw__sc_p2_slot_clear(pstSlot);
      if (0u != u32WorkerReq)
      {
        (void)dm_link_request_cancel(u32WorkerReq);
      }
    }
  }
  yw__sc_p2_reschedule_timer(pstSc);
  return;
}

uint32 yw_sc_p2_inflight_count(dm_in const yw_sc_p2_t *pstSc)
{
  uint32 u32I = 0u;
  uint32 u32Cnt = 0u;

  if (NULL == pstSc)
  {
    return 0u;
  }
  for (u32I = 0u; u32I < YW_SC_P2_PROXY_MAX; u32I++)
  {
    if (DM_TRUE == pstSc->astProxies[u32I].bUsed)
    {
      u32Cnt++;
    }
  }
  return u32Cnt;
}
