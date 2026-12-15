/**
 ******************************************************************************
 * @file    yw_p2_sup.c
 * @brief   P2 按需工作进程总管实现（堆分配实例防 UAF、单共享定时器、60s 崩溃熔断）。
 *
 * 严格遵循 T-LAYER-01 与 T-RULE-02：0 <dm/link.h>、0 dm_conn_id_t、0 OS 平台宏。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.p2.sup"
#include "service/yw_p2_sup.h"
#include "common/yw_str_util.h"
#include <dm.h>
#include <dm/log.h>
#include <dm/mem.h>
#include "plat/yw_plat_proc.h"
#include "plat/yw_plat_rand.h"

#include <signal.h>
#include <string.h>

#ifndef SIGKILL
#define SIGKILL 9
#endif

#define YW__P2_PATH_MAX 1024u
#define YW__P2_ARG_STR_MAX 256u
#define YW__P2_NS_PER_MS 1000000ULL
#define YW__P2_CRASH_WINDOW_NS ((uint64)YW_P2_CRASH_WINDOW_MS * YW__P2_NS_PER_MS)

typedef struct yw_p2_waiter
{
  yw_p2_ready_cb pfCb;
  void *pvUser;
} yw_p2_waiter_st;

typedef struct yw_p2_inst
{
  dm_process_st stProc;
  dm_pipe_st stWdPipe;
  dm_write_st stNonceReq;
  uint8 au8Nonce[YW_P2_NONCE_LEN];
  yw_p2_sup_t *pstSup;
  yw_p2_slot_et eSlot;
  int64 i64Pid;
  uint64 u64Token;
  uint64 u64StopDeadlineNs;
  uint8 u8LiveHandles;
  bool_t bProcClosing;
  bool_t bPipeClosing;
  bool_t bWritePending;
  bool_t bExpectedStop;
  bool_t bExited;
  struct yw_p2_inst *pstRetireNext;
} yw_p2_inst_st;

typedef struct yw_p2_slot_ctx
{
  yw_p2_state_et eState;
  yw_p2_inst_st *pstActive;
  uint64 u64DeadlineNs;
  char acBinPath[YW__P2_PATH_MAX];
  char acSha256Hex[65];
  char aacExtraArgs[YW_P2_EXTRA_ARGS_MAX][YW__P2_ARG_STR_MAX];
  uint32 u32ExtraArgCnt;
  uint32 u32StartTimeoutMs;
  uint32 u32StopTimeoutMs;
  yw_p2_waiter_st astWaiters[YW_P2_WAITERS_MAX];
  uint32 u32WaiterCnt;
  uint64 au64CrashNs[YW_P2_CRASH_THRESHOLD];
  uint32 u32CrashCnt;
  bool_t bCircuitOpen;
} yw_p2_slot_ctx_st;

struct yw_p2_sup
{
  char acIpcPath[YW__P2_PATH_MAX];
  yw_p2_sup_ops_st stOps;
  dm_timer_st stTimer;
  yw_p2_slot_ctx_st astSlots[YW_P2_SLOT_MAX];
  yw_p2_inst_st *pstRetired;
  bool_t bStoppingAll;
  bool_t bDestroying;
};

static bool_t yw__p2_slot_valid(dm_in yw_p2_slot_et eSlot)
{
  return ((eSlot >= YW_P2_SLOT_SHARE) && (eSlot < YW_P2_SLOT_MAX)) ? DM_TRUE : DM_FALSE;
}

static bool_t yw__p2_const_time_eq(dm_in const uint8 *pu8A, dm_in const uint8 *pu8B,
                                   dm_in size_t uLen)
{
  volatile uint8 u8Diff = 0u;
  size_t uI = 0u;

  for (uI = 0u; uI < uLen; uI++)
  {
    u8Diff |= (uint8)(pu8A[uI] ^ pu8B[uI]);
  }
  return (0u == u8Diff) ? DM_TRUE : DM_FALSE;
}

static void yw__p2_emit_state(dm_io yw_p2_sup_t *pstSup, dm_in yw_p2_slot_et eSlot,
                              dm_in yw_p2_state_et eState, dm_in int32 i32Err)
{
  if ((NULL == pstSup) || (DM_TRUE == pstSup->bDestroying))
  {
    return;
  }
  if (NULL != pstSup->stOps.pfOnStateChanged)
  {
    pstSup->stOps.pfOnStateChanged(eSlot, eState, i32Err, pstSup->stOps.pvUser);
  }
  return;
}

static void yw__p2_flush_waiters(dm_io yw_p2_slot_ctx_st *pstSlot, dm_in int iStatus,
                                 dm_in uint64 u64Token)
{
  yw_p2_waiter_st astCopy[YW_P2_WAITERS_MAX];
  uint32 u32Cnt = pstSlot->u32WaiterCnt;
  uint32 u32I = 0u;

  if (0u == u32Cnt)
  {
    return;
  }
  memcpy(astCopy, pstSlot->astWaiters, (size_t)u32Cnt * sizeof(astCopy[0]));
  pstSlot->u32WaiterCnt = 0u;
  for (u32I = 0u; u32I < u32Cnt; u32I++)
  {
    if (NULL != astCopy[u32I].pfCb)
    {
      astCopy[u32I].pfCb(iStatus, u64Token, astCopy[u32I].pvUser);
    }
  }
  return;
}

static void yw__p2_link_retired(dm_io yw_p2_sup_t *pstSup, dm_io yw_p2_inst_st *pstInst)
{
  yw_p2_inst_st *pstCur = NULL;

  if ((NULL == pstSup) || (NULL == pstInst))
  {
    return;
  }
  for (pstCur = pstSup->pstRetired; NULL != pstCur; pstCur = pstCur->pstRetireNext)
  {
    if (pstCur == pstInst)
    {
      return;
    }
  }
  pstInst->pstRetireNext = pstSup->pstRetired;
  pstSup->pstRetired = pstInst;
  return;
}

static void yw__p2_unlink_retired(dm_io yw_p2_sup_t *pstSup, dm_io yw_p2_inst_st *pstInst)
{
  yw_p2_inst_st **ppstCur = NULL;

  if ((NULL == pstSup) || (NULL == pstInst))
  {
    return;
  }
  ppstCur = &pstSup->pstRetired;
  while (NULL != *ppstCur)
  {
    if (*ppstCur == pstInst)
    {
      *ppstCur = pstInst->pstRetireNext;
      pstInst->pstRetireNext = NULL;
      return;
    }
    ppstCur = &(*ppstCur)->pstRetireNext;
  }
  return;
}

static void yw__p2_inst_try_free(dm_io yw_p2_inst_st *pstInst)
{
  if ((NULL == pstInst) || (0u != pstInst->u8LiveHandles) || (DM_TRUE == pstInst->bWritePending))
  {
    return;
  }
  if (NULL != pstInst->pstSup)
  {
    yw__p2_unlink_retired(pstInst->pstSup, pstInst);
  }
  yw_plat_secure_zero(pstInst->au8Nonce, sizeof(pstInst->au8Nonce));
  dm_free_tag(pstInst);
  return;
}

static void yw__p2_on_handle_close(dm_handle_st *pstHandle)
{
  yw_p2_inst_st *pstInst = (yw_p2_inst_st *)dm_handle_get_data(pstHandle);

  if (NULL == pstInst)
  {
    return;
  }
  if (pstInst->u8LiveHandles > 0u)
  {
    pstInst->u8LiveHandles--;
  }
  yw__p2_inst_try_free(pstInst);
  return;
}

static void yw__p2_inst_close_pipe(dm_io yw_p2_inst_st *pstInst)
{
  if ((NULL == pstInst) || (DM_TRUE == pstInst->bPipeClosing))
  {
    return;
  }
  pstInst->bPipeClosing = DM_TRUE;
  dm_close((dm_handle_st *)&pstInst->stWdPipe, yw__p2_on_handle_close);
  return;
}

static void yw__p2_inst_close_proc(dm_io yw_p2_inst_st *pstInst)
{
  if ((NULL == pstInst) || (DM_TRUE == pstInst->bProcClosing))
  {
    return;
  }
  pstInst->bProcClosing = DM_TRUE;
  dm_close((dm_handle_st *)&pstInst->stProc, yw__p2_on_handle_close);
  return;
}

static void yw__p2_on_nonce_written(dm_write_st *pstReq, int iStatus)
{
  yw_p2_inst_st *pstInst = (yw_p2_inst_st *)pstReq->data;

  if (NULL == pstInst)
  {
    return;
  }
  pstInst->bWritePending = DM_FALSE;
  if (0 != iStatus)
  {
    DM_LOG_WARN("p2 slot=%d nonce pipe write status=%d", (int)pstInst->eSlot, iStatus);
  }
  yw__p2_inst_try_free(pstInst);
  return;
}

static bool_t yw__p2_all_stopped_now(dm_in const yw_p2_sup_t *pstSup)
{
  uint32 u32I = 0u;
  const yw_p2_inst_st *pstCur = NULL;

  for (u32I = 0u; u32I < (uint32)YW_P2_SLOT_MAX; u32I++)
  {
    if (YW_P2_STATE_STOPPED != pstSup->astSlots[u32I].eState)
    {
      return DM_FALSE;
    }
  }
  for (pstCur = pstSup->pstRetired; NULL != pstCur; pstCur = pstCur->pstRetireNext)
  {
    if (DM_FALSE == pstCur->bExited)
    {
      return DM_FALSE;
    }
  }
  return DM_TRUE;
}

static void yw__p2_check_all_stopped(dm_io yw_p2_sup_t *pstSup)
{
  if ((NULL == pstSup) || (DM_TRUE == pstSup->bDestroying) || (DM_FALSE == pstSup->bStoppingAll))
  {
    return;
  }
  if (DM_TRUE == yw__p2_all_stopped_now(pstSup))
  {
    pstSup->bStoppingAll = DM_FALSE;
    if (NULL != pstSup->stOps.pfOnAllStopped)
    {
      pstSup->stOps.pfOnAllStopped(pstSup->stOps.pvUser);
    }
  }
  return;
}

static void yw__p2_on_timer(dm_timer_st *pstTimer);

static void yw__p2_reschedule_timer(dm_io yw_p2_sup_t *pstSup)
{
  uint64 u64MinNs = 0u;
  uint32 u32I = 0u;
  yw_p2_inst_st *pstCur = NULL;

  if ((NULL == pstSup) || (DM_TRUE == pstSup->bDestroying))
  {
    return;
  }
  for (u32I = 0u; u32I < (uint32)YW_P2_SLOT_MAX; u32I++)
  {
    yw_p2_slot_ctx_st *pstSlot = &pstSup->astSlots[u32I];
    bool_t bNeed =
        ((YW_P2_STATE_STARTING == pstSlot->eState) || (YW_P2_STATE_STOPPING == pstSlot->eState))
            ? DM_TRUE
            : DM_FALSE;
    if ((DM_TRUE == bNeed) && (pstSlot->u64DeadlineNs > 0u) &&
        ((0u == u64MinNs) || (pstSlot->u64DeadlineNs < u64MinNs)))
    {
      u64MinNs = pstSlot->u64DeadlineNs;
    }
  }
  for (pstCur = pstSup->pstRetired; NULL != pstCur; pstCur = pstCur->pstRetireNext)
  {
    if ((DM_FALSE == pstCur->bExited) && (pstCur->u64StopDeadlineNs > 0u) &&
        ((0u == u64MinNs) || (pstCur->u64StopDeadlineNs < u64MinNs)))
    {
      u64MinNs = pstCur->u64StopDeadlineNs;
    }
  }
  if (0u == u64MinNs)
  {
    (void)dm_timer_stop(&pstSup->stTimer);
    return;
  }
  {
    uint64 u64NowNs = dm_hrtime();
    uint64 u64DelayMs = 1u;
    if (u64MinNs > u64NowNs)
    {
      u64DelayMs = (u64MinNs - u64NowNs + YW__P2_NS_PER_MS - 1u) / YW__P2_NS_PER_MS;
    }
    (void)dm_timer_start(&pstSup->stTimer, yw__p2_on_timer, u64DelayMs, 0u);
  }
  return;
}

static bool_t yw__p2_record_crash(dm_io yw_p2_slot_ctx_st *pstSlot, dm_in uint64 u64NowNs)
{
  uint64 u64Cutoff = (u64NowNs > YW__P2_CRASH_WINDOW_NS) ? (u64NowNs - YW__P2_CRASH_WINDOW_NS) : 0u;
  uint32 u32Keep = 0u;
  uint32 u32I = 0u;

  for (u32I = 0u; u32I < pstSlot->u32CrashCnt; u32I++)
  {
    if (pstSlot->au64CrashNs[u32I] >= u64Cutoff)
    {
      pstSlot->au64CrashNs[u32Keep] = pstSlot->au64CrashNs[u32I];
      u32Keep++;
    }
  }
  if (u32Keep < YW_P2_CRASH_THRESHOLD)
  {
    pstSlot->au64CrashNs[u32Keep] = u64NowNs;
    u32Keep++;
  }
  else
  {
    pstSlot->au64CrashNs[0] = pstSlot->au64CrashNs[1];
    pstSlot->au64CrashNs[1] = pstSlot->au64CrashNs[2];
    pstSlot->au64CrashNs[2] = u64NowNs;
  }
  pstSlot->u32CrashCnt = u32Keep;
  if (pstSlot->u32CrashCnt >= YW_P2_CRASH_THRESHOLD)
  {
    pstSlot->bCircuitOpen = DM_TRUE;
  }
  return pstSlot->bCircuitOpen;
}

static void yw__p2_retire_active(dm_io yw_p2_sup_t *pstSup, dm_io yw_p2_slot_ctx_st *pstSlot,
                                 dm_in bool_t bForceKillNow)
{
  yw_p2_inst_st *pstInst = pstSlot->pstActive;
  uint64 u64PrevDeadline = pstSlot->u64DeadlineNs;

  if (NULL == pstInst)
  {
    return;
  }
  pstSlot->pstActive = NULL;
  pstSlot->u64DeadlineNs = 0u;
  pstInst->bExpectedStop = DM_TRUE;
  if ((DM_TRUE == bForceKillNow) && (DM_FALSE == pstInst->bExited))
  {
    yw__p2_inst_close_pipe(pstInst);
    if (DM_FALSE == pstInst->bProcClosing)
    {
      (void)dm_process_kill(&pstInst->stProc, SIGKILL);
    }
    pstInst->u64StopDeadlineNs = 0u;
  }
  else if (DM_FALSE == pstInst->bExited)
  {
    if (u64PrevDeadline > 0u)
    {
      pstInst->u64StopDeadlineNs = u64PrevDeadline;
    }
    else
    {
      uint32 u32StopMs =
          (0u == pstSlot->u32StopTimeoutMs) ? YW_P2_STOP_TIMEOUT_MS : pstSlot->u32StopTimeoutMs;
      pstInst->u64StopDeadlineNs = dm_hrtime() + ((uint64)u32StopMs * YW__P2_NS_PER_MS);
    }
  }
  yw__p2_link_retired(pstSup, pstInst);
  return;
}

static void yw__p2_on_timer(dm_timer_st *pstTimer)
{
  yw_p2_sup_t *pstSup = (yw_p2_sup_t *)dm_handle_get_data((dm_handle_st *)pstTimer);
  uint64 u64NowNs = dm_hrtime();
  uint32 u32I = 0u;
  yw_p2_inst_st *pstCur = NULL;

  if ((NULL == pstSup) || (DM_TRUE == pstSup->bDestroying))
  {
    return;
  }
  for (u32I = 0u; u32I < (uint32)YW_P2_SLOT_MAX; u32I++)
  {
    yw_p2_slot_ctx_st *pstSlot = &pstSup->astSlots[u32I];
    if ((0u == pstSlot->u64DeadlineNs) || (u64NowNs < pstSlot->u64DeadlineNs))
    {
      continue;
    }
    if (YW_P2_STATE_STARTING == pstSlot->eState)
    {
      DM_LOG_WARN("p2 slot=%u handshake timeout, killing worker", u32I);
      yw__p2_retire_active(pstSup, pstSlot, DM_TRUE);
      pstSlot->eState = YW_P2_STATE_STOPPED;
      (void)yw__p2_record_crash(pstSlot, u64NowNs);
      yw__p2_emit_state(pstSup, (yw_p2_slot_et)u32I, YW_P2_STATE_STOPPED,
                        YW_ERR_P2_HANDSHAKE_TIMEOUT);
      yw__p2_flush_waiters(pstSlot, YW_ERR_P2_HANDSHAKE_TIMEOUT, 0u);
    }
    else if (YW_P2_STATE_STOPPING == pstSlot->eState)
    {
      pstSlot->u64DeadlineNs = 0u;
      if ((NULL != pstSlot->pstActive) && (DM_FALSE == pstSlot->pstActive->bExited))
      {
        DM_LOG_WARN("p2 slot=%u stop timeout, sending SIGKILL", u32I);
        yw__p2_inst_close_pipe(pstSlot->pstActive);
        if (DM_FALSE == pstSlot->pstActive->bProcClosing)
        {
          (void)dm_process_kill(&pstSlot->pstActive->stProc, SIGKILL);
        }
      }
    }
  }
  for (pstCur = pstSup->pstRetired; NULL != pstCur; pstCur = pstCur->pstRetireNext)
  {
    if ((DM_FALSE == pstCur->bExited) && (pstCur->u64StopDeadlineNs > 0u) &&
        (u64NowNs >= pstCur->u64StopDeadlineNs))
    {
      pstCur->u64StopDeadlineNs = 0u;
      yw__p2_inst_close_pipe(pstCur);
      if (DM_FALSE == pstCur->bProcClosing)
      {
        DM_LOG_WARN("p2 retired slot=%d stop timeout, sending SIGKILL", (int)pstCur->eSlot);
        (void)dm_process_kill(&pstCur->stProc, SIGKILL);
      }
    }
  }
  yw__p2_reschedule_timer(pstSup);
  yw__p2_check_all_stopped(pstSup);
  return;
}

static void yw__p2_on_proc_exit(dm_process_st *pstProc, int64_t i64ExitStatus, int iTermSignal)
{
  yw_p2_inst_st *pstInst = (yw_p2_inst_st *)dm_handle_get_data((dm_handle_st *)pstProc);
  yw_p2_sup_t *pstSup = NULL;
  yw_p2_slot_ctx_st *pstSlot = NULL;
  int32 i32Err = DM_OK;
  int iWaiterRc = YW_ERR_P2_SPAWN_FAIL;

  if (NULL == pstInst)
  {
    return;
  }
  pstInst->bExited = DM_TRUE;
  pstInst->u64StopDeadlineNs = 0u;
  pstSup = pstInst->pstSup;

  if ((NULL == pstSup) || (DM_TRUE == pstSup->bDestroying))
  {
    yw__p2_inst_close_pipe(pstInst);
    yw__p2_inst_close_proc(pstInst);
    return;
  }

  pstSlot = &pstSup->astSlots[pstInst->eSlot];
  if (pstSlot->pstActive != pstInst)
  {
    yw__p2_inst_close_pipe(pstInst);
    yw__p2_inst_close_proc(pstInst);
    yw__p2_reschedule_timer(pstSup);
    yw__p2_check_all_stopped(pstSup);
    return;
  }

  pstSlot->pstActive = NULL;
  pstSlot->u64DeadlineNs = 0u;
  pstSlot->eState = YW_P2_STATE_STOPPED;
  yw__p2_link_retired(pstSup, pstInst);

  if ((DM_TRUE == pstInst->bExpectedStop) || ((0 == i64ExitStatus) && (0 == iTermSignal)))
  {
    i32Err = DM_OK;
    iWaiterRc = YW_ERR_P2_SPAWN_FAIL;
  }
  else if ((YW_P2_EXIT_LOCK_BUSY == i64ExitStatus) && (0 == iTermSignal))
  {
    DM_LOG_WARN("p2 slot=%d exited with LOCK_BUSY(42), not counted as crash", (int)pstInst->eSlot);
    i32Err = DM_BUSY;
    iWaiterRc = DM_BUSY;
  }
  else
  {
    bool_t bTripped = yw__p2_record_crash(pstSlot, dm_hrtime());
    DM_LOG_WARN("p2 slot=%d unexpected exit status=%lld sig=%d crashes=%u", (int)pstInst->eSlot,
                (long long)i64ExitStatus, iTermSignal, pstSlot->u32CrashCnt);
    i32Err = (DM_TRUE == bTripped) ? YW_ERR_P2_CRASH_LIMIT : YW_ERR_P2_SPAWN_FAIL;
    iWaiterRc = i32Err;
  }

  yw__p2_inst_close_pipe(pstInst);
  yw__p2_inst_close_proc(pstInst);
  yw__p2_reschedule_timer(pstSup);
  yw__p2_emit_state(pstSup, pstInst->eSlot, YW_P2_STATE_STOPPED, i32Err);
  yw__p2_flush_waiters(pstSlot, iWaiterRc, 0u);
  yw__p2_check_all_stopped(pstSup);
  return;
}

static int yw__p2_spawn_slot(dm_io yw_p2_sup_t *pstSup, dm_in yw_p2_slot_et eSlot)
{
  yw_p2_slot_ctx_st *pstSlot = &pstSup->astSlots[eSlot];
  yw_p2_inst_st *pstInst = NULL;
  dm_loop_st *pstLoop = dm_default_loop();
  dm_process_options_st stOpt;
  dm_stdio_container_st astStdio[3];
  char *apcArgs[6u + YW_P2_EXTRA_ARGS_MAX];
  char acSlotBuf[4];
  uint32 u32ArgIdx = 0u;
  uint32 u32I = 0u;
  int iRc = DM_SUCCESS;

  if ('\0' == pstSlot->acBinPath[0])
  {
    return YW_ERR_P2_SPAWN_FAIL;
  }
  iRc = yw_plat_proc_verify_binary(pstSlot->acBinPath,
                                   ('\0' != pstSlot->acSha256Hex[0]) ? pstSlot->acSha256Hex : NULL);
  if (DM_SUCCESS != iRc)
  {
    DM_LOG_WARN("p2 slot=%d verify binary failed rc=%d path=%s", (int)eSlot, iRc,
                pstSlot->acBinPath);
    return YW_ERR_P2_SPAWN_FAIL;
  }

  pstInst = (yw_p2_inst_st *)dm_malloc_tag(sizeof(yw_p2_inst_st), YW_MEM_TAG_P2);
  if (NULL == pstInst)
  {
    return DM_ALLOC;
  }
  memset(pstInst, 0, sizeof(*pstInst));
  pstInst->pstSup = pstSup;
  pstInst->eSlot = eSlot;

  iRc = yw_plat_rand_bytes(pstInst->au8Nonce, sizeof(pstInst->au8Nonce));
  if (DM_SUCCESS != iRc)
  {
    dm_free_tag(pstInst);
    return YW_ERR_P2_SPAWN_FAIL;
  }

  if (0 != dm_pipe_init(pstLoop, &pstInst->stWdPipe, 0))
  {
    yw_plat_secure_zero(pstInst->au8Nonce, sizeof(pstInst->au8Nonce));
    dm_free_tag(pstInst);
    return YW_ERR_P2_SPAWN_FAIL;
  }
  dm_handle_set_data((dm_handle_st *)&pstInst->stWdPipe, pstInst);
  pstInst->u8LiveHandles = 1u;

  memset(astStdio, 0, sizeof(astStdio));
  {
    uint32 u32Flags = (uint32)DM_CREATE_PIPE | (uint32)DM_READABLE_PIPE;
    if (DM_TRUE == yw_plat_proc_is_windows())
    {
      u32Flags |= (uint32)DM_OVERLAPPED_PIPE;
    }
    _Static_assert(sizeof(astStdio[0].flags) == sizeof(u32Flags), "stdio flags width");
    memcpy(&astStdio[0].flags, &u32Flags, sizeof(astStdio[0].flags));
  }
  astStdio[0].data.stream = (dm_stream_st *)&pstInst->stWdPipe;
  astStdio[1].flags = DM_IGNORE;
  astStdio[2].flags = DM_IGNORE;

  acSlotBuf[0] = (YW_P2_SLOT_SHARE == eSlot) ? '0' : '1';
  acSlotBuf[1] = '\0';
  apcArgs[u32ArgIdx++] = pstSlot->acBinPath;
  if ('\0' != pstSup->acIpcPath[0])
  {
    apcArgs[u32ArgIdx++] = (char *)(uintptr_t)"--ipc";
    apcArgs[u32ArgIdx++] = pstSup->acIpcPath;
  }
  apcArgs[u32ArgIdx++] = (char *)(uintptr_t)"--slot";
  apcArgs[u32ArgIdx++] = acSlotBuf;
  for (u32I = 0u; u32I < pstSlot->u32ExtraArgCnt; u32I++)
  {
    apcArgs[u32ArgIdx++] = pstSlot->aacExtraArgs[u32I];
  }
  apcArgs[u32ArgIdx] = NULL;

  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.exit_cb = yw__p2_on_proc_exit;
  stOpt.file = pstSlot->acBinPath;
  stOpt.args = apcArgs;
  stOpt.stdio_count = 3;
  stOpt.stdio = astStdio;
  if (DM_TRUE == yw_plat_proc_is_windows())
  {
    stOpt.flags = DM_PROCESS_WINDOWS_HIDE;
  }

  dm_handle_set_data((dm_handle_st *)&pstInst->stProc, pstInst);
  iRc = dm_spawn(pstLoop, &pstInst->stProc, &stOpt);
  if (0 != iRc)
  {
    DM_LOG_WARN("p2 slot=%d dm_spawn failed rc=%d", (int)eSlot, iRc);
    pstInst->pstSup = NULL;
    yw__p2_inst_close_pipe(pstInst);
    return YW_ERR_P2_SPAWN_FAIL;
  }
  pstInst->u8LiveHandles = 2u;
  pstInst->i64Pid = (int64)dm_process_get_pid(&pstInst->stProc);
  if (DM_SUCCESS != yw_plat_proc_bind_kill_on_parent_exit(pstInst->i64Pid))
  {
    DM_LOG_WARN("p2 slot=%d bind kill-on-parent-exit failed pid=%lld", (int)eSlot,
                (long long)pstInst->i64Pid);
  }

  {
    dm_buf_st stBuf =
        dm_buf_init((char *)(uintptr_t)pstInst->au8Nonce, (unsigned int)sizeof(pstInst->au8Nonce));
    pstInst->stNonceReq.data = pstInst;
    pstInst->bWritePending = DM_TRUE;
    if (0 != dm_write(&pstInst->stNonceReq, (dm_stream_st *)&pstInst->stWdPipe, &stBuf, 1u,
                      yw__p2_on_nonce_written))
    {
      DM_LOG_WARN("p2 slot=%d write nonce failed", (int)eSlot);
      pstInst->bWritePending = DM_FALSE;
      pstInst->bExpectedStop = DM_TRUE;
      (void)dm_process_kill(&pstInst->stProc, SIGKILL);
      yw__p2_link_retired(pstSup, pstInst);
      yw__p2_inst_close_pipe(pstInst);
      return YW_ERR_P2_SPAWN_FAIL;
    }
  }

  {
    uint32 u32StartMs =
        (0u == pstSlot->u32StartTimeoutMs) ? YW_P2_START_TIMEOUT_MS : pstSlot->u32StartTimeoutMs;
    pstSlot->pstActive = pstInst;
    pstSlot->eState = YW_P2_STATE_STARTING;
    pstSlot->u64DeadlineNs = dm_hrtime() + ((uint64)u32StartMs * YW__P2_NS_PER_MS);
  }
  yw__p2_reschedule_timer(pstSup);
  yw__p2_emit_state(pstSup, eSlot, YW_P2_STATE_STARTING, DM_OK);
  return DM_SUCCESS;
}

static void yw__p2_sup_timer_close_cb(dm_handle_st *pstHandle)
{
  yw_p2_sup_t *pstSup = (yw_p2_sup_t *)dm_handle_get_data(pstHandle);

  if (NULL != pstSup)
  {
    dm_free_tag(pstSup);
  }
  return;
}

int yw_p2_sup_create(dm_in const char *pcIpcPath, dm_in const yw_p2_sup_ops_st *pstOps,
                     dm_out yw_p2_sup_t **ppstOut)
{
  yw_p2_sup_t *pstSup = NULL;
  int iRc = DM_SUCCESS;

  if (NULL == ppstOut)
  {
    return DM_INVALID;
  }
  *ppstOut = NULL;
  pstSup = (yw_p2_sup_t *)dm_malloc_tag(sizeof(yw_p2_sup_t), YW_MEM_TAG_P2);
  if (NULL == pstSup)
  {
    return DM_ALLOC;
  }
  memset(pstSup, 0, sizeof(*pstSup));
  iRc = yw_str_copy_exact(pstSup->acIpcPath, sizeof(pstSup->acIpcPath), pcIpcPath);
  if (DM_SUCCESS != iRc)
  {
    dm_free_tag(pstSup);
    return iRc;
  }
  if (NULL != pstOps)
  {
    pstSup->stOps = *pstOps;
  }
  if (0 != dm_timer_init(dm_default_loop(), &pstSup->stTimer))
  {
    dm_free_tag(pstSup);
    return DM_IO;
  }
  dm_handle_set_data((dm_handle_st *)&pstSup->stTimer, pstSup);
  *ppstOut = pstSup;
  return DM_SUCCESS;
}

int yw_p2_sup_configure_slot(dm_io yw_p2_sup_t *pstSup, dm_in yw_p2_slot_et eSlot,
                             dm_in const yw_p2_slot_cfg_st *pstCfg)
{
  yw_p2_slot_ctx_st *pstSlot = NULL;
  uint32 u32Cnt = 0u;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSup) || (DM_FALSE == yw__p2_slot_valid(eSlot)) || (NULL == pstCfg) ||
      (NULL == pstCfg->pcBinPath) || ('\0' == pstCfg->pcBinPath[0]))
  {
    return DM_INVALID;
  }
  pstSlot = &pstSup->astSlots[eSlot];
  iRc = yw_str_copy_exact(pstSlot->acBinPath, sizeof(pstSlot->acBinPath), pstCfg->pcBinPath);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  iRc = yw_str_copy_exact(pstSlot->acSha256Hex, sizeof(pstSlot->acSha256Hex),
                        pstCfg->pcExpectedSha256Hex);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  pstSlot->u32ExtraArgCnt = 0u;
  if (NULL != pstCfg->ppcExtraArgs)
  {
    for (u32Cnt = 0u; NULL != pstCfg->ppcExtraArgs[u32Cnt]; u32Cnt++)
    {
      if (u32Cnt >= YW_P2_EXTRA_ARGS_MAX)
      {
        return DM_RANGE;
      }
      iRc = yw_str_copy_exact(pstSlot->aacExtraArgs[u32Cnt], sizeof(pstSlot->aacExtraArgs[u32Cnt]),
                            pstCfg->ppcExtraArgs[u32Cnt]);
      if (DM_SUCCESS != iRc)
      {
        return iRc;
      }
    }
    pstSlot->u32ExtraArgCnt = u32Cnt;
  }
  pstSlot->u32StartTimeoutMs = pstCfg->u32StartTimeoutMs;
  pstSlot->u32StopTimeoutMs = pstCfg->u32StopTimeoutMs;
  return DM_SUCCESS;
}

int yw_p2_sup_set_extra_arg(dm_io yw_p2_sup_t *pstSup, dm_in yw_p2_slot_et eSlot,
                            dm_in const char *pcFlag, dm_in const char *pcVal)
{
  yw_p2_slot_ctx_st *pstSlot = NULL;
  uint32 u32I = 0u;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSup) || (DM_FALSE == yw__p2_slot_valid(eSlot)) || (NULL == pcFlag) ||
      ('\0' == pcFlag[0]) || (NULL == pcVal))
  {
    return DM_INVALID;
  }
  pstSlot = &pstSup->astSlots[eSlot];
  for (u32I = 0u; (u32I + 1u) < pstSlot->u32ExtraArgCnt; u32I++)
  {
    if (0 == strcmp(pstSlot->aacExtraArgs[u32I], pcFlag))
    {
      return yw_str_copy_exact(pstSlot->aacExtraArgs[u32I + 1u],
                             sizeof(pstSlot->aacExtraArgs[u32I + 1u]), pcVal);
    }
  }
  if ((pstSlot->u32ExtraArgCnt + 2u) > YW_P2_EXTRA_ARGS_MAX)
  {
    return DM_RANGE;
  }
  iRc = yw_str_copy_exact(pstSlot->aacExtraArgs[pstSlot->u32ExtraArgCnt],
                        sizeof(pstSlot->aacExtraArgs[pstSlot->u32ExtraArgCnt]), pcFlag);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  iRc = yw_str_copy_exact(pstSlot->aacExtraArgs[pstSlot->u32ExtraArgCnt + 1u],
                        sizeof(pstSlot->aacExtraArgs[pstSlot->u32ExtraArgCnt + 1u]), pcVal);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  pstSlot->u32ExtraArgCnt += 2u;
  return DM_SUCCESS;
}

int yw_p2_sup_ensure(dm_io yw_p2_sup_t *pstSup, dm_in yw_p2_slot_et eSlot,
                     dm_in yw_p2_ready_cb pfCb, dm_io void *pvUser)
{
  yw_p2_slot_ctx_st *pstSlot = NULL;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSup) || (DM_TRUE == pstSup->bDestroying) ||
      (DM_FALSE == yw__p2_slot_valid(eSlot)))
  {
    return DM_INVALID;
  }
  pstSlot = &pstSup->astSlots[eSlot];

  if (YW_P2_STATE_READY == pstSlot->eState)
  {
    uint64 u64Tok = (NULL != pstSlot->pstActive) ? pstSlot->pstActive->u64Token : 0u;
    if (NULL != pfCb)
    {
      pfCb(DM_OK, u64Tok, pvUser);
    }
    return DM_SUCCESS;
  }
  if (DM_TRUE == pstSlot->bCircuitOpen)
  {
    return YW_ERR_P2_CRASH_LIMIT;
  }
  if (pstSlot->u32WaiterCnt >= YW_P2_WAITERS_MAX)
  {
    return DM_BUSY;
  }

  if (YW_P2_STATE_STOPPING == pstSlot->eState)
  {
    /* 将旧实例脱槽并移交异步收尾链表，立即启动全新实例，零 UAF */
    yw__p2_retire_active(pstSup, pstSlot, DM_FALSE);
    pstSlot->eState = YW_P2_STATE_STOPPED;
    iRc = yw__p2_spawn_slot(pstSup, eSlot);
    if (DM_SUCCESS != iRc)
    {
      yw__p2_reschedule_timer(pstSup);
      yw__p2_emit_state(pstSup, eSlot, YW_P2_STATE_STOPPED, iRc);
      return iRc;
    }
  }
  else if (YW_P2_STATE_STOPPED == pstSlot->eState)
  {
    iRc = yw__p2_spawn_slot(pstSup, eSlot);
    if (DM_SUCCESS != iRc)
    {
      return iRc;
    }
  }

  if (NULL != pfCb)
  {
    pstSlot->astWaiters[pstSlot->u32WaiterCnt].pfCb = pfCb;
    pstSlot->astWaiters[pstSlot->u32WaiterCnt].pvUser = pvUser;
    pstSlot->u32WaiterCnt++;
  }
  return DM_SUCCESS;
}

int yw_p2_sup_on_hello(dm_io yw_p2_sup_t *pstSup, dm_in yw_p2_slot_et eSlot, dm_in int64 i64Pid,
                       dm_in const uint8 au8Nonce[YW_P2_NONCE_LEN], dm_in uint64 u64Token)
{
  yw_p2_slot_ctx_st *pstSlot = NULL;
  yw_p2_inst_st *pstInst = NULL;

  if ((NULL == pstSup) || (DM_TRUE == pstSup->bDestroying) ||
      (DM_FALSE == yw__p2_slot_valid(eSlot)) || (NULL == au8Nonce) || (0u == u64Token))
  {
    return DM_INVALID;
  }
  pstSlot = &pstSup->astSlots[eSlot];
  pstInst = pstSlot->pstActive;
  if ((YW_P2_STATE_STARTING != pstSlot->eState) || (NULL == pstInst))
  {
    return DM_PERM;
  }
  if ((i64Pid != pstInst->i64Pid) ||
      (DM_FALSE == yw__p2_const_time_eq(pstInst->au8Nonce, au8Nonce, YW_P2_NONCE_LEN)))
  {
    DM_LOG_WARN("p2 slot=%d hello auth failed pid=%lld expected=%lld", (int)eSlot,
                (long long)i64Pid, (long long)pstInst->i64Pid);
    return DM_PERM;
  }

  pstInst->u64Token = u64Token;
  pstSlot->eState = YW_P2_STATE_READY;
  pstSlot->u64DeadlineNs = 0u;
  yw__p2_reschedule_timer(pstSup);
  yw__p2_emit_state(pstSup, eSlot, YW_P2_STATE_READY, DM_OK);
  yw__p2_flush_waiters(pstSlot, DM_OK, u64Token);
  return DM_SUCCESS;
}

void yw_p2_sup_on_disconnect(dm_io yw_p2_sup_t *pstSup, dm_in uint64 u64Token)
{
  uint32 u32I = 0u;

  if ((NULL == pstSup) || (DM_TRUE == pstSup->bDestroying) || (0u == u64Token))
  {
    return;
  }
  for (u32I = 0u; u32I < (uint32)YW_P2_SLOT_MAX; u32I++)
  {
    yw_p2_slot_ctx_st *pstSlot = &pstSup->astSlots[u32I];
    yw_p2_inst_st *pstInst = pstSlot->pstActive;
    if ((NULL != pstInst) && (pstInst->u64Token == u64Token))
    {
      pstInst->u64Token = 0u;
      if (YW_P2_STATE_READY == pstSlot->eState)
      {
        uint32 u32StopMs =
            (0u == pstSlot->u32StopTimeoutMs) ? YW_P2_STOP_TIMEOUT_MS : pstSlot->u32StopTimeoutMs;
        pstSlot->eState = YW_P2_STATE_STOPPING;
        pstSlot->u64DeadlineNs = dm_hrtime() + ((uint64)u32StopMs * YW__P2_NS_PER_MS);
        /* 保持 stWdPipe 打开，允许正常 exit(0) 的热池进程完成退出，超时再强杀 */
        yw__p2_reschedule_timer(pstSup);
        yw__p2_emit_state(pstSup, (yw_p2_slot_et)u32I, YW_P2_STATE_STOPPING, DM_IO);
      }
      return;
    }
  }
  return;
}

int yw_p2_sup_stop(dm_io yw_p2_sup_t *pstSup, dm_in yw_p2_slot_et eSlot)
{
  yw_p2_slot_ctx_st *pstSlot = NULL;
  yw_p2_inst_st *pstInst = NULL;
  uint32 u32StopMs = 0u;

  if ((NULL == pstSup) || (DM_TRUE == pstSup->bDestroying) ||
      (DM_FALSE == yw__p2_slot_valid(eSlot)))
  {
    return DM_INVALID;
  }
  pstSlot = &pstSup->astSlots[eSlot];
  if ((YW_P2_STATE_STOPPED == pstSlot->eState) || (NULL == pstSlot->pstActive))
  {
    return DM_SUCCESS;
  }
  if (YW_P2_STATE_STOPPING == pstSlot->eState)
  {
    return DM_SUCCESS;
  }

  {
    bool_t bWasReady = (YW_P2_STATE_READY == pstSlot->eState) ? DM_TRUE : DM_FALSE;
    pstInst = pstSlot->pstActive;
    pstInst->bExpectedStop = DM_TRUE;
    u32StopMs =
        (0u == pstSlot->u32StopTimeoutMs) ? YW_P2_STOP_TIMEOUT_MS : pstSlot->u32StopTimeoutMs;
    pstSlot->eState = YW_P2_STATE_STOPPING;
    pstSlot->u64DeadlineNs = dm_hrtime() + ((uint64)u32StopMs * YW__P2_NS_PER_MS);

    if ((DM_TRUE == bWasReady) && (0u != pstInst->u64Token) &&
        (NULL != pstSup->stOps.pfOnSendShutdown))
    {
      /* READY 态走优雅停机：保留 stWdPipe 心跳至退出或 1500ms 强杀超时，避免看门狗提前秒杀 */
      pstSup->stOps.pfOnSendShutdown(eSlot, pstInst->u64Token, pstSup->stOps.pvUser);
    }
    else
    {
      /* STARTING 态或无停机通道时直接关管触发快速退出，同时保留超时强杀兜底 */
      yw__p2_inst_close_pipe(pstInst);
    }
  }
  yw__p2_reschedule_timer(pstSup);
  yw__p2_emit_state(pstSup, eSlot, YW_P2_STATE_STOPPING, DM_OK);
  yw__p2_flush_waiters(pstSlot, YW_ERR_P2_SPAWN_FAIL, 0u);
  return DM_SUCCESS;
}

void yw_p2_sup_stop_all(dm_io yw_p2_sup_t *pstSup)
{
  uint32 u32I = 0u;

  if ((NULL == pstSup) || (DM_TRUE == pstSup->bDestroying))
  {
    return;
  }
  pstSup->bStoppingAll = DM_TRUE;
  for (u32I = 0u; u32I < (uint32)YW_P2_SLOT_MAX; u32I++)
  {
    (void)yw_p2_sup_stop(pstSup, (yw_p2_slot_et)u32I);
  }
  yw__p2_check_all_stopped(pstSup);
  return;
}

int yw_p2_sup_get_state(dm_in const yw_p2_sup_t *pstSup, dm_in yw_p2_slot_et eSlot,
                        dm_out yw_p2_state_et *peStateOut, dm_out int64 *pi64PidOut,
                        dm_out uint64 *pu64TokenOut)
{
  const yw_p2_slot_ctx_st *pstSlot = NULL;

  if ((NULL == pstSup) || (DM_FALSE == yw__p2_slot_valid(eSlot)))
  {
    return DM_INVALID;
  }
  pstSlot = &pstSup->astSlots[eSlot];
  if (NULL != peStateOut)
  {
    *peStateOut = pstSlot->eState;
  }
  if (NULL != pi64PidOut)
  {
    *pi64PidOut = (NULL != pstSlot->pstActive) ? pstSlot->pstActive->i64Pid : 0;
  }
  if (NULL != pu64TokenOut)
  {
    *pu64TokenOut = (NULL != pstSlot->pstActive) ? pstSlot->pstActive->u64Token : 0u;
  }
  return DM_SUCCESS;
}

bool_t yw_p2_sup_has_active(dm_in const yw_p2_sup_t *pstSup)
{
  if (NULL == pstSup)
  {
    return DM_FALSE;
  }
  return (DM_TRUE == yw__p2_all_stopped_now(pstSup)) ? DM_FALSE : DM_TRUE;
}

int yw_p2_sup_reset_crash_limit(dm_io yw_p2_sup_t *pstSup, dm_in yw_p2_slot_et eSlot)
{
  yw_p2_slot_ctx_st *pstSlot = NULL;

  if ((NULL == pstSup) || (DM_FALSE == yw__p2_slot_valid(eSlot)))
  {
    return DM_INVALID;
  }
  pstSlot = &pstSup->astSlots[eSlot];
  pstSlot->u32CrashCnt = 0u;
  pstSlot->bCircuitOpen = DM_FALSE;
  memset(pstSlot->au64CrashNs, 0, sizeof(pstSlot->au64CrashNs));
  return DM_SUCCESS;
}

static void yw__p2_destroy_inst(dm_io yw_p2_inst_st *pstInst)
{
  if (NULL == pstInst)
  {
    return;
  }
  pstInst->pstSup = NULL;
  pstInst->bExpectedStop = DM_TRUE;
  if ((DM_FALSE == pstInst->bExited) && (DM_FALSE == pstInst->bProcClosing))
  {
    (void)dm_process_kill(&pstInst->stProc, SIGKILL);
  }
  yw__p2_inst_close_pipe(pstInst);
  yw__p2_inst_close_proc(pstInst);
  return;
}

void yw_p2_sup_destroy(dm_io yw_p2_sup_t *pstSup)
{
  uint32 u32I = 0u;
  yw_p2_inst_st *pstCur = NULL;

  if ((NULL == pstSup) || (DM_TRUE == pstSup->bDestroying))
  {
    return;
  }
  pstSup->bDestroying = DM_TRUE;
  pstSup->bStoppingAll = DM_FALSE;

  for (u32I = 0u; u32I < (uint32)YW_P2_SLOT_MAX; u32I++)
  {
    yw_p2_slot_ctx_st *pstSlot = &pstSup->astSlots[u32I];
    yw_p2_inst_st *pstInst = pstSlot->pstActive;
    pstSlot->pstActive = NULL;
    pstSlot->eState = YW_P2_STATE_STOPPED;
    pstSlot->u64DeadlineNs = 0u;
    yw__p2_flush_waiters(pstSlot, DM_FAILD, 0u);
    yw__p2_destroy_inst(pstInst);
  }

  pstCur = pstSup->pstRetired;
  pstSup->pstRetired = NULL;
  while (NULL != pstCur)
  {
    yw_p2_inst_st *pstNext = pstCur->pstRetireNext;
    pstCur->pstRetireNext = NULL;
    yw__p2_destroy_inst(pstCur);
    pstCur = pstNext;
  }

  (void)dm_timer_stop(&pstSup->stTimer);
  dm_close((dm_handle_st *)&pstSup->stTimer, yw__p2_sup_timer_close_cb);
  return;
}
