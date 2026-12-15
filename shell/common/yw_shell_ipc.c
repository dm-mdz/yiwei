/**
 ******************************************************************************
 * @file    yw_shell_ipc.c
 * @brief   三端极薄外壳共用短超时 IPC 状态机实现（纯 libc + dm_plug_static，0 线程）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_shell_ipc.h"

#include <stdlib.h> /* calloc / malloc / free */
#include <string.h> /* memcpy / memset / strlen */

#define YW_SHELL_ENDPOINT_MAX 512u
#define YW_SHELL_NOTIFY_QUEUE_MAX 64u
#define YW_SHELL_NOTIFY_INLINE_MAX 256u
#define YW_SHELL_HEAP_READ_CHUNK_MAX 65536u
#define YW_SHELL_PUMP_READ_ROUNDS_MAX 16u

/* 有界环形通知队列条目（小载荷走内联零堆分配，大载荷走堆拷贝并在派发后释放） */
typedef struct yw__notify_item
{
  uint16 u16TopicID;
  uint16 u16SubID;
  uint32 u32Seq;
  size_t uLen;
  int bHeap;
  uint8 *pu8Heap;
  uint8 au8Inline[YW_SHELL_NOTIFY_INLINE_MAX];
} yw__notify_item_st;

/* 同步请求栈上等待上下文（任何退出分支前必摘槽或完成，杜绝野栈 UAF） */
typedef struct yw__sync_wait
{
  yw_shell_rpc_io_st *pstRpc;
  int bDone;
  int iLocalErr;
} yw__sync_wait_st;

struct yw_shell_ipc
{
  char acEndpoint[YW_SHELL_ENDPOINT_MAX];
  uint8 u8ClientOs;
  uint8 u8ClientRole;
  yw_shell_io_ops_st stIo;
  dm_plug_notify_cb pfOnNotify;
  void *pvNotifyUser;
  dm_plug_t *pstPlug;

  yw_shell_ipc_state_et eState;
  int bTransportOpen;
  int bProbingReconnect;
  int bInCall;
  int bInPump;
  uint32 u32ConsecFail;
  uint32 u32BackoffMs;
  uint64 u64FailOpenSinceMs;

  /* 当前在途同步请求的共享截止时间上下文 */
  uint64 u64CallStartMs;
  uint32 u32CallTimeoutMs;
  int iLastWriteErr;
  int iWireErr;

  /* 有界环形在途 NOTIFY 暂存队列 */
  yw__notify_item_st astNotifyQ[YW_SHELL_NOTIFY_QUEUE_MAX];
  uint32 u32NotifyHead;
  uint32 u32NotifyCount;
  uint32 u32NotifyDrops;
};

/* ---- 内部工具：单调剩余时间、队列管理与连接清理 ---- */

static uint32 yw__ipc_rem_ms(dm_in const yw_shell_ipc_t *pstIpc, dm_in uint64 u64StartMs,
                             dm_in uint32 u32TimeoutMs)
{
  uint64 u64NowMs = pstIpc->stIo.pfMonoMs(pstIpc->stIo.pvOs);
  uint64 u64Elapsed = u64NowMs - u64StartMs;

  if (u64Elapsed >= (uint64)u32TimeoutMs)
  {
    return 0u;
  }
  return (uint32)((uint64)u32TimeoutMs - u64Elapsed);
}

static void yw__notify_item_free(dm_io yw__notify_item_st *pstItem)
{
  if ((0 != pstItem->bHeap) && (NULL != pstItem->pu8Heap))
  {
    free(pstItem->pu8Heap);
  }
  memset(pstItem, 0, sizeof(*pstItem));
  return;
}

static void yw__notify_queue_clear(dm_io yw_shell_ipc_t *pstIpc)
{
  uint32 u32Idx = 0u;

  for (u32Idx = 0u; u32Idx < pstIpc->u32NotifyCount; u32Idx++)
  {
    uint32 u32Slot = (pstIpc->u32NotifyHead + u32Idx) % YW_SHELL_NOTIFY_QUEUE_MAX;
    yw__notify_item_free(&pstIpc->astNotifyQ[u32Slot]);
  }
  pstIpc->u32NotifyHead = 0u;
  pstIpc->u32NotifyCount = 0u;
  return;
}

static void yw__notify_queue_push(dm_io yw_shell_ipc_t *pstIpc,
                                  dm_in const dm_plug_notify_st *pstNote)
{
  uint32 u32Tail = 0u;
  yw__notify_item_st *pstSlot = NULL;

  if ((NULL == pstIpc->pfOnNotify) || (NULL == pstNote))
  {
    return;
  }
  if (pstNote->uLen > (size_t)DM_PLUG_FRAME_MAX)
  {
    return;
  }
  /* 队列满时丢弃最旧条目，确保有界内存并保留最新状态推送 */
  if (pstIpc->u32NotifyCount >= YW_SHELL_NOTIFY_QUEUE_MAX)
  {
    yw__notify_item_free(&pstIpc->astNotifyQ[pstIpc->u32NotifyHead]);
    pstIpc->u32NotifyHead = (pstIpc->u32NotifyHead + 1u) % YW_SHELL_NOTIFY_QUEUE_MAX;
    pstIpc->u32NotifyCount--;
    pstIpc->u32NotifyDrops++;
  }

  u32Tail = (pstIpc->u32NotifyHead + pstIpc->u32NotifyCount) % YW_SHELL_NOTIFY_QUEUE_MAX;
  pstSlot = &pstIpc->astNotifyQ[u32Tail];
  memset(pstSlot, 0, sizeof(*pstSlot));
  pstSlot->u16TopicID = pstNote->u16TopicID;
  pstSlot->u16SubID = pstNote->u16SubID;
  pstSlot->u32Seq = pstNote->u32Seq;
  pstSlot->uLen = pstNote->uLen;

  if ((pstNote->uLen > 0u) && (NULL != pstNote->pu8Data))
  {
    if (pstNote->uLen <= YW_SHELL_NOTIFY_INLINE_MAX)
    {
      memcpy(pstSlot->au8Inline, pstNote->pu8Data, pstNote->uLen);
      pstSlot->bHeap = 0;
    }
    else
    {
      uint8 *pu8Copy = (uint8 *)malloc(pstNote->uLen);
      if (NULL == pu8Copy)
      {
        pstIpc->u32NotifyDrops++;
        return;
      }
      memcpy(pu8Copy, pstNote->pu8Data, pstNote->uLen);
      pstSlot->pu8Heap = pu8Copy;
      pstSlot->bHeap = 1;
    }
  }
  pstIpc->u32NotifyCount++;
  return;
}

static void yw__ipc_close_transport(dm_io yw_shell_ipc_t *pstIpc)
{
  if (0 != pstIpc->bTransportOpen)
  {
    pstIpc->stIo.pfClose(pstIpc->stIo.pvOs);
    pstIpc->bTransportOpen = 0;
  }
  if (NULL != pstIpc->pstPlug)
  {
    dm_plug_on_disconnected(pstIpc->pstPlug);
  }
  return;
}

static void yw__ipc_enter_fail_open(dm_io yw_shell_ipc_t *pstIpc, dm_in int bEscalateBackoff)
{
  uint64 u64NowMs = pstIpc->stIo.pfMonoMs(pstIpc->stIo.pvOs);

  yw__ipc_close_transport(pstIpc);
  if (0 != bEscalateBackoff)
  {
    uint32 u32Next = pstIpc->u32BackoffMs;
    if (u32Next < YW_SHELL_BACKOFF_MIN_MS)
    {
      u32Next = YW_SHELL_BACKOFF_MIN_MS;
    }
    else if (u32Next >= YW_SHELL_BACKOFF_MAX_MS)
    {
      u32Next = YW_SHELL_BACKOFF_MAX_MS;
    }
    else
    {
      u32Next *= 2u;
      if (u32Next > YW_SHELL_BACKOFF_MAX_MS)
      {
        u32Next = YW_SHELL_BACKOFF_MAX_MS;
      }
    }
    pstIpc->u32BackoffMs = u32Next;
  }
  else
  {
    pstIpc->u32BackoffMs = YW_SHELL_BACKOFF_MIN_MS;
  }
  pstIpc->u64FailOpenSinceMs = u64NowMs;
  pstIpc->bProbingReconnect = 0;
  pstIpc->eState = YW_IPC_ST_FAIL_OPEN;
  return;
}

/* ---- dm_plug 传输回调桥接 ---- */

static int yw__ipc_plug_send(dm_in void *pvUserdata, dm_in const void *pvHead,
                             dm_in size_t uHeadLen, dm_in const void *pvBody, dm_in size_t uBodyLen)
{
  yw_shell_ipc_t *pstIpc = (yw_shell_ipc_t *)pvUserdata;
  yw_shell_write_io_st stWrite;
  uint32 u32RemMs = 0u;
  int iRc = DM_PLUG_ERR_NOT_CON;

  if (NULL == pstIpc)
  {
    return DM_PLUG_ERR_ARG;
  }
  u32RemMs = yw__ipc_rem_ms(pstIpc, pstIpc->u64CallStartMs, pstIpc->u32CallTimeoutMs);
  if (0u == u32RemMs)
  {
    pstIpc->iLastWriteErr = DM_PLUG_ERR_TIMEOUT;
    return DM_PLUG_ERR_TIMEOUT;
  }
  memset(&stWrite, 0, sizeof(stWrite));
  stWrite.pvHead = pvHead;
  stWrite.uHeadLen = uHeadLen;
  stWrite.pvBody = pvBody;
  stWrite.uBodyLen = uBodyLen;
  stWrite.u32TimeoutMs = u32RemMs;

  iRc = pstIpc->stIo.pfWriteAll(pstIpc->stIo.pvOs, &stWrite);
  pstIpc->iLastWriteErr = iRc;
  return iRc;
}

static void yw__ipc_on_wire_error(dm_io void *pvUserdata, dm_in int iErr)
{
  yw_shell_ipc_t *pstIpc = (yw_shell_ipc_t *)pvUserdata;

  if (NULL != pstIpc)
  {
    pstIpc->iWireErr = (0 != iErr) ? iErr : DM_PLUG_ERR_WIRE;
  }
  return;
}

static void yw__ipc_on_notify(dm_io void *pvUserdata, dm_in const dm_plug_notify_st *pstNote)
{
  yw_shell_ipc_t *pstIpc = (yw_shell_ipc_t *)pvUserdata;

  if (NULL != pstIpc)
  {
    /* 统一先入有界队列，绝不在 dm_plug_on_bytes / yw_shell_ipc_call 调用栈内直接重入 UI */
    yw__notify_queue_push(pstIpc, pstNote);
  }
  return;
}

static void yw__ipc_on_resp(dm_io void *pvUserdata, dm_in int iStatus, dm_in const uint8 *pu8Body,
                            dm_in size_t uBodyLen)
{
  yw__sync_wait_st *pstWait = (yw__sync_wait_st *)pvUserdata;

  if ((NULL == pstWait) || (NULL == pstWait->pstRpc))
  {
    return;
  }
  pstWait->pstRpc->i32RespStatus = (int32)iStatus;
  pstWait->pstRpc->uRespLen = uBodyLen;
  if (uBodyLen > pstWait->pstRpc->uRespCap)
  {
    pstWait->iLocalErr = DM_PLUG_ERR_QUEUE;
    pstWait->bDone = 1;
    return;
  }
  if ((uBodyLen > 0u) && (NULL != pu8Body) && (NULL != pstWait->pstRpc->pu8RespBuf))
  {
    memcpy(pstWait->pstRpc->pu8RespBuf, pu8Body, uBodyLen);
  }
  pstWait->iLocalErr = DM_PLUG_OK;
  pstWait->bDone = 1;
  return;
}

/* ---- 连接保障、退避检查与响应等待循环 ---- */

static int yw__ipc_ensure_connected(dm_io yw_shell_ipc_t *pstIpc, dm_in uint64 u64StartMs,
                                    dm_in uint32 u32TimeoutMs)
{
  int bFromFailOpen = 0;
  uint32 u32RemMs = 0u;
  int iRc = DM_PLUG_OK;

  if (0 != pstIpc->bTransportOpen)
  {
    return DM_PLUG_OK;
  }
  if (YW_IPC_ST_FAIL_OPEN == pstIpc->eState)
  {
    uint64 u64NowMs = pstIpc->stIo.pfMonoMs(pstIpc->stIo.pvOs);
    uint64 u64Waited = u64NowMs - pstIpc->u64FailOpenSinceMs;
    if (u64Waited < (uint64)pstIpc->u32BackoffMs)
    {
      /* 退避窗内 O(1) 直接降级，零 I/O 零卡顿 */
      return DM_PLUG_ERR_NOT_CON;
    }
    bFromFailOpen = 1;
  }

  u32RemMs = yw__ipc_rem_ms(pstIpc, u64StartMs, u32TimeoutMs);
  if (0u == u32RemMs)
  {
    yw__ipc_enter_fail_open(pstIpc, bFromFailOpen);
    return DM_PLUG_ERR_TIMEOUT;
  }

  pstIpc->eState = YW_IPC_ST_RECONNECTING;
  iRc = pstIpc->stIo.pfConnect(pstIpc->stIo.pvOs, pstIpc->acEndpoint, u32RemMs);
  if (DM_PLUG_OK != iRc)
  {
    yw__ipc_enter_fail_open(pstIpc, bFromFailOpen);
    return (DM_PLUG_ERR_TIMEOUT == iRc) ? DM_PLUG_ERR_TIMEOUT : DM_PLUG_ERR_NOT_CON;
  }

  pstIpc->bTransportOpen = 1;
  pstIpc->bProbingReconnect = bFromFailOpen;
  (void)dm_plug_on_connected(pstIpc->pstPlug);
  /* 注意：不在此处提前清零 u32ConsecFail / u32BackoffMs，待本次 RESP 完整往返成功后再重置 */
  if (0 == pstIpc->u32ConsecFail)
  {
    pstIpc->eState = YW_IPC_ST_CONNECTED;
  }
  else
  {
    pstIpc->eState = YW_IPC_ST_DEGRADED;
  }
  return DM_PLUG_OK;
}

static int yw__ipc_wait_loop(dm_io yw_shell_ipc_t *pstIpc, dm_io yw__sync_wait_st *pstWait,
                             dm_out uint8 *pu8ReadBuf, dm_in size_t uReadCap)
{
  int iRc = DM_PLUG_OK;

  while (0 == pstWait->bDone)
  {
    uint32 u32RemMs = yw__ipc_rem_ms(pstIpc, pstIpc->u64CallStartMs, pstIpc->u32CallTimeoutMs);
    size_t uRead = 0u;

    if (0u == u32RemMs)
    {
      iRc = DM_PLUG_ERR_TIMEOUT;
      break;
    }
    iRc = pstIpc->stIo.pfPollRead(pstIpc->stIo.pvOs, pu8ReadBuf, uReadCap, u32RemMs, &uRead);
    if (DM_PLUG_OK != iRc)
    {
      break;
    }
    if (0u == uRead)
    {
      iRc = DM_PLUG_ERR_NOT_CON;
      break;
    }
    (void)dm_plug_on_bytes(pstIpc->pstPlug, pu8ReadBuf, uRead);
    if (0 != pstIpc->iWireErr)
    {
      iRc = pstIpc->iWireErr;
      break;
    }
  }
  return iRc;
}

static int yw__ipc_wait_stack(dm_io yw_shell_ipc_t *pstIpc, dm_io yw__sync_wait_st *pstWait)
{
  uint8 au8StackBuf[YW_SHELL_STACK_BUF_MAX];

  return yw__ipc_wait_loop(pstIpc, pstWait, au8StackBuf, sizeof(au8StackBuf));
}

static int yw__ipc_wait_heap(dm_io yw_shell_ipc_t *pstIpc, dm_io yw__sync_wait_st *pstWait)
{
  size_t uWant = pstWait->pstRpc->uRespCap + 64u;
  uint8 *pu8HeapBuf = NULL;
  int iRc = DM_PLUG_OK;

  if ((uWant < pstWait->pstRpc->uRespCap) || (uWant > YW_SHELL_HEAP_READ_CHUNK_MAX))
  {
    uWant = YW_SHELL_HEAP_READ_CHUNK_MAX;
  }
  pu8HeapBuf = (uint8 *)malloc(uWant);
  if (NULL == pu8HeapBuf)
  {
    return DM_PLUG_ERR_QUEUE;
  }
  iRc = yw__ipc_wait_loop(pstIpc, pstWait, pu8HeapBuf, uWant);
  free(pu8HeapBuf);
  pu8HeapBuf = NULL;
  return iRc;
}

static int yw__ipc_wait_resp(dm_io yw_shell_ipc_t *pstIpc, dm_io yw__sync_wait_st *pstWait)
{
  /* <=4 KB 热路径走栈零分配；>4 KB 大包走有界堆块，不占宿主线程栈 */
  if (pstWait->pstRpc->uRespCap > YW_SHELL_STACK_BUF_MAX)
  {
    return yw__ipc_wait_heap(pstIpc, pstWait);
  }
  return yw__ipc_wait_stack(pstIpc, pstWait);
}

static void yw__ipc_record_failure(dm_io yw_shell_ipc_t *pstIpc, dm_in int iErr,
                                   dm_in int bCloseOnTimeout)
{
  int bEscalate = (0 != pstIpc->bProbingReconnect) ? 1 : 0;

  if (DM_PLUG_ERR_TIMEOUT == iErr)
  {
    pstIpc->u32ConsecFail++;
    if ((0 != bEscalate) || (pstIpc->u32ConsecFail >= YW_SHELL_IPC_FAIL_THRESHOLD))
    {
      yw__ipc_enter_fail_open(pstIpc, bEscalate);
      return;
    }
    if (0 != bCloseOnTimeout)
    {
      yw__ipc_close_transport(pstIpc);
    }
    pstIpc->eState = YW_IPC_ST_DEGRADED;
    return;
  }
  /* 连接断开或线协议损坏立即熔断进 Fail-Open */
  yw__ipc_enter_fail_open(pstIpc, bEscalate);
  return;
}

/* ---- 对外公开 API ---- */

yw_shell_ipc_t *yw_shell_ipc_create(dm_in const yw_shell_ipc_opt_st *pstOpt)
{
  yw_shell_ipc_t *pstIpc = NULL;
  dm_plug_transport_st stTransport;
  size_t uEndLen = 0u;

  if ((NULL == pstOpt) || (NULL == pstOpt->pcEndpoint) || ('\0' == pstOpt->pcEndpoint[0]) ||
      (NULL == pstOpt->pstIo))
  {
    return NULL;
  }
  if ((NULL == pstOpt->pstIo->pfConnect) || (NULL == pstOpt->pstIo->pfClose) ||
      (NULL == pstOpt->pstIo->pfWriteAll) || (NULL == pstOpt->pstIo->pfPollRead) ||
      (NULL == pstOpt->pstIo->pfMonoMs))
  {
    return NULL;
  }
  uEndLen = strlen(pstOpt->pcEndpoint);
  if (uEndLen >= YW_SHELL_ENDPOINT_MAX)
  {
    return NULL;
  }

  pstIpc = (yw_shell_ipc_t *)calloc(1u, sizeof(*pstIpc));
  if (NULL == pstIpc)
  {
    return NULL;
  }
  memcpy(pstIpc->acEndpoint, pstOpt->pcEndpoint, uEndLen + 1u);
  pstIpc->u8ClientOs = pstOpt->u8ClientOs;
  pstIpc->u8ClientRole = pstOpt->u8ClientRole;
  pstIpc->stIo = *pstOpt->pstIo;
  pstIpc->pfOnNotify = pstOpt->pfOnNotify;
  pstIpc->pvNotifyUser = pstOpt->pvNotifyUser;
  pstIpc->eState = YW_IPC_ST_DISCONNECTED;
  pstIpc->u32BackoffMs = YW_SHELL_BACKOFF_MIN_MS;

  memset(&stTransport, 0, sizeof(stTransport));
  stTransport.pfSend = yw__ipc_plug_send;
  stTransport.pfOnWireError = yw__ipc_on_wire_error;
  stTransport.pfOnNotify = yw__ipc_on_notify;
  stTransport.pvUserdata = pstIpc;

  pstIpc->pstPlug = dm_plug_create(&stTransport);
  if (NULL == pstIpc->pstPlug)
  {
    free(pstIpc);
    return NULL;
  }
  return pstIpc;
}

void yw_shell_ipc_destroy(dm_io yw_shell_ipc_t *pstIpc)
{
  if (NULL == pstIpc)
  {
    return;
  }
  yw__ipc_close_transport(pstIpc);
  yw__notify_queue_clear(pstIpc);
  if (NULL != pstIpc->pstPlug)
  {
    dm_plug_destroy(pstIpc->pstPlug);
    pstIpc->pstPlug = NULL;
  }
  free(pstIpc);
  return;
}

int yw_shell_ipc_call(dm_io yw_shell_ipc_t *pstIpc, dm_io yw_shell_rpc_io_st *pstRpc)
{
  yw__sync_wait_st stWait;
  dm_plug_req_opt_st stReq;
  uint64 u64StartMs = 0u;
  uint32 u32TimeoutMs = YW_SHELL_IPC_TIMEOUT_MS;
  uint32 u32ReqID = 0u;
  int iRc = DM_PLUG_OK;

  if ((NULL == pstIpc) || (NULL == pstRpc) || (0u == pstRpc->u16OpID))
  {
    return DM_PLUG_ERR_ARG;
  }
  if (((pstRpc->uReqLen > 0u) && (NULL == pstRpc->pu8Req)) ||
      (pstRpc->uReqLen > (size_t)DM_PLUG_FRAME_MAX) ||
      ((pstRpc->uRespCap > 0u) && (NULL == pstRpc->pu8RespBuf)))
  {
    return DM_PLUG_ERR_ARG;
  }
  if (0 != pstIpc->bInCall)
  {
    return DM_PLUG_ERR_BUSY;
  }

  pstRpc->uRespLen = 0u;
  pstRpc->i32RespStatus = 0;
  u32TimeoutMs = (0u == pstRpc->u32TimeoutMs) ? YW_SHELL_IPC_TIMEOUT_MS : pstRpc->u32TimeoutMs;
  u64StartMs = pstIpc->stIo.pfMonoMs(pstIpc->stIo.pvOs);

  pstIpc->bInCall = 1;
  pstIpc->u64CallStartMs = u64StartMs;
  pstIpc->u32CallTimeoutMs = u32TimeoutMs;
  pstIpc->iLastWriteErr = DM_PLUG_OK;
  pstIpc->iWireErr = 0;

  iRc = yw__ipc_ensure_connected(pstIpc, u64StartMs, u32TimeoutMs);
  if (DM_PLUG_OK != iRc)
  {
    pstIpc->bInCall = 0;
    return iRc;
  }

  memset(&stWait, 0, sizeof(stWait));
  stWait.pstRpc = pstRpc;

  memset(&stReq, 0, sizeof(stReq));
  stReq.u16OpID = pstRpc->u16OpID;
  stReq.u16SubOp = pstRpc->u16SubOp;
  stReq.pvBody = pstRpc->pu8Req;
  stReq.uBodyLen = pstRpc->uReqLen;
  stReq.u32TimeoutMs = u32TimeoutMs;
  stReq.pfOnResp = yw__ipc_on_resp;
  stReq.pvUserdata = &stWait;

  iRc = dm_plug_request(pstIpc->pstPlug, &stReq, &u32ReqID);
  if (DM_PLUG_OK != iRc)
  {
    int iRealErr = (DM_PLUG_OK != pstIpc->iLastWriteErr) ? pstIpc->iLastWriteErr : iRc;
    /* 写阶段超时可能已写出半帧，关闭流防止帧错位；仍按超时计数推进状态机 */
    yw__ipc_record_failure(pstIpc, iRealErr, 1);
    pstIpc->bInCall = 0;
    return iRealErr;
  }

  iRc = yw__ipc_wait_resp(pstIpc, &stWait);
  if ((DM_PLUG_OK != iRc) || (0 == stWait.bDone))
  {
    /* 强制先摘除栈回调上下文，杜绝迟到回包写野栈或错配下一次按键 */
    if (0u != u32ReqID)
    {
      (void)dm_plug_request_cancel(pstIpc->pstPlug, u32ReqID);
    }
    yw__ipc_record_failure(pstIpc, (DM_PLUG_OK != iRc) ? iRc : DM_PLUG_ERR_TIMEOUT, 0);
    pstIpc->bInCall = 0;
    return (DM_PLUG_OK != iRc) ? iRc : DM_PLUG_ERR_TIMEOUT;
  }

  pstIpc->u32ConsecFail = 0u;
  pstIpc->u32BackoffMs = YW_SHELL_BACKOFF_MIN_MS;
  pstIpc->bProbingReconnect = 0;
  pstIpc->eState = YW_IPC_ST_CONNECTED;
  pstIpc->bInCall = 0;
  return stWait.iLocalErr;
}

int yw_shell_ipc_pump_notify(dm_io yw_shell_ipc_t *pstIpc)
{
  uint8 au8Buf[YW_SHELL_STACK_BUF_MAX];
  int iDispatched = 0;

  if (NULL == pstIpc)
  {
    return DM_PLUG_ERR_ARG;
  }
  if ((0 != pstIpc->bInCall) || (0 != pstIpc->bInPump))
  {
    return 0;
  }

  pstIpc->bInPump = 1;
  if (0 != pstIpc->bTransportOpen)
  {
    uint32 u32Round = 0u;
    pstIpc->iWireErr = 0;
    for (u32Round = 0u; u32Round < YW_SHELL_PUMP_READ_ROUNDS_MAX; u32Round++)
    {
      size_t uRead = 0u;
      int iRc = pstIpc->stIo.pfPollRead(pstIpc->stIo.pvOs, au8Buf, sizeof(au8Buf), 0u, &uRead);
      if ((DM_PLUG_ERR_TIMEOUT == iRc) || ((DM_PLUG_OK == iRc) && (0u == uRead)))
      {
        break;
      }
      if (DM_PLUG_OK != iRc)
      {
        yw__ipc_enter_fail_open(pstIpc, 0);
        break;
      }
      (void)dm_plug_on_bytes(pstIpc->pstPlug, au8Buf, uRead);
      if (0 != pstIpc->iWireErr)
      {
        yw__ipc_enter_fail_open(pstIpc, 0);
        break;
      }
    }
  }

  while (pstIpc->u32NotifyCount > 0u)
  {
    yw__notify_item_st stItem = pstIpc->astNotifyQ[pstIpc->u32NotifyHead];
    dm_plug_notify_st stNote;

    /* 先出队再回调，防回调内重入破坏队列 */
    memset(&pstIpc->astNotifyQ[pstIpc->u32NotifyHead], 0, sizeof(stItem));
    pstIpc->u32NotifyHead = (pstIpc->u32NotifyHead + 1u) % YW_SHELL_NOTIFY_QUEUE_MAX;
    pstIpc->u32NotifyCount--;

    if (NULL != pstIpc->pfOnNotify)
    {
      memset(&stNote, 0, sizeof(stNote));
      stNote.u16TopicID = stItem.u16TopicID;
      stNote.u16SubID = stItem.u16SubID;
      stNote.u32Seq = stItem.u32Seq;
      stNote.uLen = stItem.uLen;
      if (stItem.uLen > 0u)
      {
        stNote.pu8Data = (0 != stItem.bHeap) ? stItem.pu8Heap : stItem.au8Inline;
      }
      pstIpc->pfOnNotify(pstIpc->pvNotifyUser, &stNote);
      iDispatched++;
    }
    yw__notify_item_free(&stItem);
  }

  pstIpc->bInPump = 0;
  return iDispatched;
}

yw_shell_ipc_state_et yw_shell_ipc_state_get(dm_in const yw_shell_ipc_t *pstIpc)
{
  if (NULL == pstIpc)
  {
    return YW_IPC_ST_DISCONNECTED;
  }
  return pstIpc->eState;
}
