/**
 ******************************************************************************
 * @file    yw_cap_core.c
 * @brief   按需截图进程后台控制核心实现（dm_flock 42、独占 dm_default_loop、60s 热池与贴图联动）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#define DM_LOG_MOD "yiwei.cap.core"
#include "yw_cap_core.h"
#include "../plat/yw_plat_proc.h"
#include "../plat/yw_plat_rand.h"
#include <dm.h>
#include <dm/flock.h>
#include <dm/fs_util.h>
#include <dm/link.h>
#include <dm/log.h>
#include <dm/mem.h>
#include <dm/tlv.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>

#define YW__CAP_Q_MASK (YW_CAP_UI_Q_CAP - 1u)

typedef struct yw__cap_q_item
{
  bool_t bIsTrigger;
  yw_cap_mode_et eMode;
  yw_cap_ui_ev_st stEv;
} yw__cap_q_item_st;

struct yw_cap_core
{
  yw_cap_core_cfg_st stCfg;
  yw_cap_plat_ops_st stOps;
  dm_flock_t *pstLock;
  dm_thread_t stThread;
  dm_mutex_t stLock;
  dm_cond_t stReadyCond;
  dm_async_st stUiAsync;
  dm_timer_st stWarmTimer;
  dm_signal_st astSig[2];
  dm_conn_id_t u64Conn;
  uint8 au8Nonce[YW_IPC_P2_NONCE_LEN];
  yw__cap_q_item_st astUiQ[YW_CAP_UI_Q_CAP];
  uint32 u32QHead, u32QTail;
  uint16 u16PinCnt;
  bool_t bSessionActive, bWarmTimerActive, bWarmExited, bWantStop, bStopping;
  bool_t bThreadStarted, bLoopReady, bSigsInited, bAsyncInited, bTimerInited, bLinkInited;
  int iStartRc;
};

static yw_cap_core_t *g_pstCapCore = NULL;

static void yw__cap_post_cmd(yw_cap_core_t *pC, const yw_cap_cmd_st *pCmd)
{
  (void)((pC && pC->stOps.pfPostCmd) ? pC->stOps.pfPostCmd(pCmd, pC->stOps.pvUser) : 0);
}

static void yw__cap_rep(dm_conn_id_t c, uint32 q, int st, const dm_tlv_wr_st *w)
{
  bool_t ok = (w && dm_tlv_wr_ok(w)) ? DM_TRUE : DM_FALSE;
  (void)dm_link_response(c, q, w ? (ok ? st : DM_OVERFLOW) : st, ok ? w->pu8Buf : NULL,
                         ok ? (uint32)dm_tlv_wr_len(w) : 0u);
}

static void yw__cap_notify(yw_cap_core_t *pC, uint8 uKind, int32 iErr, const char *pPath)
{
  uint8 aB[640];
  dm_tlv_wr_st w;
  uint16 uPin = 0u;
  uint16 uSec = 0u;
  if ((!pC) || (DM_CONN_ID_INVALID == pC->u64Conn) || (0u == uKind))
  {
    return;
  }
  dm_mutex_lock(&pC->stLock);
  uPin = pC->u16PinCnt;
  uSec = pC->bWarmTimerActive ? (uint16)((pC->stCfg.u32WarmMs + 999u) / 1000u) : 0u;
  dm_mutex_unlock(&pC->stLock);
  dm_tlv_wr_init(&w, aB, sizeof(aB));
  (void)dm_tlv_put_u8(&w, YW_T_CAP_EV_KIND, uKind);
  (void)dm_tlv_put_u16(&w, YW_T_CAP_PIN_CNT, uPin);
  (void)dm_tlv_put_u16(&w, YW_T_P2_WARM_SEC, uSec);
  (void)((0 != iErr) ? dm_tlv_put_i32(&w, YW_T_ERR_CODE, iErr) : 0);
  (void)((pPath && pPath[0]) ? dm_tlv_put_str(&w, YW_T_SHARE_PATH, pPath) : 0);
  (void)(dm_tlv_wr_ok(&w) ? dm_link_notify(pC->u64Conn, (uint16)YW_TOPIC_CAPTURE_EVENT, w.pu8Buf,
                                           (uint32)dm_tlv_wr_len(&w))
                          : 0);
}

static void yw__cap_stop_in_loop(yw_cap_core_t *pC)
{
  uint32 i = 0u;
  yw_cap_cmd_st stCmd = {.eKind = YW_CAP_CMD_SHUTDOWN};
  if ((!pC) || pC->bStopping)
  {
    return;
  }
  dm_mutex_lock(&pC->stLock);
  pC->bStopping = DM_TRUE;
  pC->bWarmTimerActive = DM_FALSE;
  dm_mutex_unlock(&pC->stLock);
  if (pC->bTimerInited)
  {
    (void)dm_timer_stop(&pC->stWarmTimer);
    dm_close((dm_handle_st *)&pC->stWarmTimer, NULL);
    pC->bTimerInited = DM_FALSE;
  }
  if (pC->bAsyncInited)
  {
    dm_close((dm_handle_st *)&pC->stUiAsync, NULL);
    pC->bAsyncInited = DM_FALSE;
  }
  for (i = 0u; pC->bSigsInited && (i < 2u); i++)
  {
    (void)dm_signal_stop(&pC->astSig[i]);
    dm_close((dm_handle_st *)&pC->astSig[i], NULL);
  }
  pC->bSigsInited = DM_FALSE;
  (void)((DM_CONN_ID_INVALID != pC->u64Conn) ? dm_link_close(pC->u64Conn) : 0);
  pC->u64Conn = DM_CONN_ID_INVALID;
  (void)(pC->bLinkInited ? (dm_link_fini(), pC->bLinkInited = DM_FALSE) : DM_FALSE);
  yw__cap_post_cmd(pC, &stCmd);
}

static void yw__cap_on_warm_timer(dm_timer_st *pT)
{
  yw_cap_core_t *pC = (yw_cap_core_t *)dm_handle_get_data((dm_handle_st *)pT);
  bool_t bExit = DM_FALSE;
  if (!pC)
  {
    return;
  }
  dm_mutex_lock(&pC->stLock);
  pC->bWarmTimerActive = DM_FALSE;
  bExit = ((!pC->bSessionActive) && (0u == pC->u16PinCnt) && (!pC->bStopping))
              ? (pC->bWarmExited = DM_TRUE)
              : DM_FALSE;
  dm_mutex_unlock(&pC->stLock);
  if (bExit)
  {
    DM_LOG_INFO("capture warm pool expired (0 pins), exiting cleanly");
    yw__cap_notify(pC, (uint8)YW_CAP_EV_WARM_EXIT, 0, NULL);
    yw__cap_stop_in_loop(pC);
  }
}

static void yw__cap_eval_warm(yw_cap_core_t *pC)
{
  bool_t bArm = DM_FALSE;
  uint32 uMs = YW_CAP_WARM_MS_DEFAULT;
  if ((!pC) || (!pC->bTimerInited))
  {
    return;
  }
  dm_mutex_lock(&pC->stLock);
  bArm = ((!pC->bStopping) && (!pC->bSessionActive) && (0u == pC->u16PinCnt)) ? DM_TRUE : DM_FALSE;
  pC->bWarmTimerActive = bArm;
  uMs = pC->stCfg.u32WarmMs;
  dm_mutex_unlock(&pC->stLock);
  (void)dm_timer_stop(&pC->stWarmTimer);
  (void)(bArm ? dm_timer_start(&pC->stWarmTimer, yw__cap_on_warm_timer, (uint64)uMs, 0u) : 0);
}

static int yw__cap_start_session(yw_cap_core_t *pC, yw_cap_mode_et eMode)
{
  yw_cap_cmd_st stCmd = {.eKind = YW_CAP_CMD_TRIGGER, .u8Mode = (uint8)eMode};
  dm_mutex_lock(&pC->stLock);
  if (pC->bStopping || pC->bSessionActive)
  {
    dm_mutex_unlock(&pC->stLock);
    return YW_ERR_CAPTURE_BUSY;
  }
  pC->bSessionActive = DM_TRUE;
  pC->bWarmTimerActive = DM_FALSE;
  dm_mutex_unlock(&pC->stLock);
  (void)(pC->bTimerInited ? dm_timer_stop(&pC->stWarmTimer) : 0);
  (void)snprintf(stCmd.acStr, sizeof(stCmd.acStr), "%s", pC->stCfg.acSaveDir);
  yw__cap_post_cmd(pC, &stCmd);
  return DM_SUCCESS;
}

static void yw__cap_on_ui_async(dm_async_st *pA)
{
  yw_cap_core_t *pC = (yw_cap_core_t *)dm_handle_get_data((dm_handle_st *)pA);
  while (NULL != pC)
  {
    yw__cap_q_item_st stIt;
    bool_t bHas = DM_FALSE;
    bool_t bStop = DM_FALSE;
    memset(&stIt, 0, sizeof(stIt));
    dm_mutex_lock(&pC->stLock);
    bStop = pC->bWantStop;
    if (pC->u32QTail != pC->u32QHead)
    {
      stIt = pC->astUiQ[pC->u32QTail++ & YW__CAP_Q_MASK];
      bHas = DM_TRUE;
    }
    dm_mutex_unlock(&pC->stLock);
    if (bStop)
    {
      yw__cap_stop_in_loop(pC);
      return;
    }
    if (!bHas)
    {
      break;
    }
    if (stIt.bIsTrigger)
    {
      (void)yw__cap_start_session(pC, stIt.eMode);
      continue;
    }
    if (0u != stIt.stEv.u8SessionEnd)
    {
      dm_mutex_lock(&pC->stLock);
      pC->bSessionActive = DM_FALSE;
      dm_mutex_unlock(&pC->stLock);
    }
    yw__cap_eval_warm(pC);
    yw__cap_notify(pC, stIt.stEv.u8Kind, stIt.stEv.i32Err, stIt.stEv.acPath);
  }
}

static int yw__cap_op_handler(void *pvArg)
{
  dm_link_msg_st *pM = (dm_link_msg_st *)pvArg;
  yw_cap_core_t *pC = g_pstCapCore;
  uint8 aR[32];
  dm_tlv_wr_st w;
  dm_tlv_rd_st r;
  dm_tlv_item_st it;
  uint16 uPins = 0u;
  int rc = DM_INVALID;
  if ((!pC) || (!pM))
  {
    return DM_INVALID;
  }
  dm_tlv_wr_init(&w, aR, sizeof(aR));
  if (YW_OP_P2_WORKER_SHUTDOWN == pM->u16ID)
  {
    yw__cap_rep(pM->u64ConnID, pM->u32Seq, DM_SUCCESS, NULL);
    yw__cap_stop_in_loop(pC);
    return DM_SUCCESS;
  }
  if (YW_OP_CAPTURE_TRIGGER == pM->u16ID)
  {
    uint8 uMode = (uint8)YW_CAP_MODE_SHOT;
    dm_tlv_rd_init(&r, pM->pu8Data, pM->u32Len);
    while (1 == dm_tlv_next(&r, &it))
    {
      (void)((YW_T_CAP_MODE == it.u16Tag) ? dm_tlv_as_u8(&it, &uMode) : 0);
    }
    rc = ((uMode >= (uint8)YW_CAP_MODE_SHOT) && (uMode <= (uint8)YW_CAP_MODE_OCR))
             ? yw__cap_start_session(pC, (yw_cap_mode_et)uMode)
             : DM_INVALID;
  }
  else if (YW_OP_CAPTURE_ABORT == pM->u16ID)
  {
    yw_cap_cmd_st stCmd = {.eKind = YW_CAP_CMD_ABORT};
    yw__cap_post_cmd(pC, &stCmd);
    rc = DM_SUCCESS;
  }
  else if (YW_OP_CAPTURE_SET_OPT == pM->u16ID)
  {
    yw_cap_cmd_st stCmd = {.eKind = YW_CAP_CMD_SET_OPT};
    dm_tlv_rd_init(&r, pM->pu8Data, pM->u32Len);
    while (1 == dm_tlv_next(&r, &it))
    {
      (void)((YW_T_P2_OPT_KEY == it.u16Tag)
                 ? dm_tlv_as_u8(&it, &stCmd.u8OptKey)
                 : ((YW_T_P2_BOOL_VAL == it.u16Tag)
                        ? dm_tlv_as_u8(&it, &stCmd.u8BoolVal)
                        : (((YW_T_SHARE_PATH == it.u16Tag) || (YW_T_CAP_HOTKEY_STR == it.u16Tag))
                               ? dm_tlv_as_cstr(&it, stCmd.acStr, sizeof(stCmd.acStr))
                               : 0)));
    }
    (void)(((YW_P2_OPT_CAP_DIR == stCmd.u8OptKey) && stCmd.acStr[0])
               ? snprintf(pC->stCfg.acSaveDir, sizeof(pC->stCfg.acSaveDir), "%s", stCmd.acStr)
               : 0);
    yw__cap_post_cmd(pC, &stCmd);
    rc = DM_SUCCESS;
  }
  dm_mutex_lock(&pC->stLock);
  uPins = pC->u16PinCnt;
  dm_mutex_unlock(&pC->stLock);
  (void)dm_tlv_put_u16(&w, YW_T_CAP_PIN_CNT, uPins);
  yw__cap_rep(pM->u64ConnID, pM->u32Seq, rc, &w);
  return DM_SUCCESS;
}

static void yw__cap_on_hello(const dm_link_resp_st *pR, void *pU)
{
  (void)(((!pR) || (DM_SUCCESS != pR->i32Status)) ? (yw__cap_stop_in_loop((yw_cap_core_t *)pU), 0)
                                                  : 0);
}

static void yw__cap_on_ipc_ev(dm_link_conn_ev_et eEv, dm_conn_id_t uC, int iErr, void *pU)
{
  yw_cap_core_t *pC = (yw_cap_core_t *)pU;
  uint8 aB[64];
  dm_tlv_wr_st w;
  dm_link_req_opt_st stO = {.u64ConnID = uC,
                            .u16OpID = (uint16)YW_OP_P2_WORKER_HELLO,
                            .u32TimeoutMs = 3000u,
                            .pvData = aB,
                            .pfOnResp = yw__cap_on_hello,
                            .pvUser = pC};
  (void)iErr;
  if ((!pC) || (DM_LINK_EV_OPEN != eEv))
  {
    (void)(pC ? (pC->u64Conn = DM_CONN_ID_INVALID, yw__cap_stop_in_loop(pC), 0) : 0);
    return;
  }
  pC->u64Conn = uC;
  dm_tlv_wr_init(&w, aB, sizeof(aB));
  (void)dm_tlv_put_u8(&w, YW_T_P2_SLOT, (uint8)pC->stCfg.u16Slot);
  (void)dm_tlv_put_i64(&w, YW_T_P2_PID, (int64)dm_os_getpid());
  (void)dm_tlv_put_bytes(&w, YW_T_P2_NONCE, pC->au8Nonce, YW_IPC_P2_NONCE_LEN);
  (void)dm_tlv_put_u8(&w, YW_T_CLIENT_ROLE, (uint8)YW_CLIENT_ROLE_CAPTURE_WORKER);
  stO.u32Len = (uint32)dm_tlv_wr_len(&w);
  (void)dm_link_request(&stO);
  yw_plat_secure_zero(pC->au8Nonce, sizeof(pC->au8Nonce));
}

static void yw__cap_on_sig(dm_signal_st *pS, int iN)
{
  (void)iN;
  yw__cap_stop_in_loop((yw_cap_core_t *)dm_handle_get_data((dm_handle_st *)pS));
}

static void yw__cap_loop_thread(void *pvArg)
{
  static const uint16 s_auOps[4] = {YW_OP_P2_WORKER_SHUTDOWN, YW_OP_CAPTURE_TRIGGER,
                                    YW_OP_CAPTURE_ABORT, YW_OP_CAPTURE_SET_OPT};
  static const int s_aiSig[2] = {SIGINT, SIGTERM};
  yw_cap_core_t *pC = (yw_cap_core_t *)pvArg;
  dm_loop_st *pL = dm_default_loop();
  uint32 i = 0u;
  int rc = ((!pC->stCfg.bStandalone) && pC->stCfg.acIpcPath[0])
               ? yw_plat_proc_worker_read_nonce_and_arm_watchdog(pC->au8Nonce)
               : DM_SUCCESS;

  g_pstCapCore = pC;
  if ((DM_SUCCESS == rc) && (0 == dm_async_init(pL, &pC->stUiAsync, yw__cap_on_ui_async)) &&
      (0 == dm_timer_init(pL, &pC->stWarmTimer)))
  {
    dm_handle_set_data((dm_handle_st *)&pC->stUiAsync, pC);
    dm_handle_set_data((dm_handle_st *)&pC->stWarmTimer, pC);
    pC->bAsyncInited = pC->bTimerInited = DM_TRUE;
  }
  else
  {
    rc = (DM_SUCCESS == rc) ? DM_IO : rc;
  }
  if ((DM_SUCCESS == rc) && (!pC->stCfg.bSkipSignals) &&
      (0 == dm_signal_init(pL, &pC->astSig[0])) && (0 == dm_signal_init(pL, &pC->astSig[1])))
  {
    pC->bSigsInited = DM_TRUE;
    for (i = 0u; i < 2u; i++)
    {
      dm_handle_set_data((dm_handle_st *)&pC->astSig[i], pC);
      (void)dm_signal_start(&pC->astSig[i], yw__cap_on_sig, s_aiSig[i]);
    }
  }
  if ((DM_SUCCESS == rc) && pC->stCfg.acIpcPath[0])
  {
    (void)dm_link_init();
    pC->bLinkInited = DM_TRUE;
    dm_link_conn_cb_set(yw__cap_on_ipc_ev, pC);
    for (i = 0u; i < 4u; i++)
    {
      (void)dm_link_request_register(s_auOps[i], yw__cap_op_handler, NULL, NULL);
    }
    (void)dm_link_dial(DM_LINK_PROTO_IPC, pC->stCfg.acIpcPath, 0u, NULL);
  }
  (void)((DM_SUCCESS == rc) ? (yw__cap_eval_warm(pC), 0) : 0);
  dm_mutex_lock(&pC->stLock);
  pC->iStartRc = rc;
  pC->bLoopReady = DM_TRUE;
  dm_cond_signal(&pC->stReadyCond);
  dm_mutex_unlock(&pC->stLock);
  (void)((DM_SUCCESS == rc) ? dm_run(pL, DM_RUN_DEFAULT) : 0);
  yw__cap_stop_in_loop(pC);
  (void)dm_run(pL, DM_RUN_DEFAULT);
  g_pstCapCore = NULL;
}

static int yw__cap_enqueue(yw_cap_core_t *pC, const yw__cap_q_item_st *pIt)
{
  bool_t bWake = DM_FALSE;
  dm_mutex_lock(&pC->stLock);
  if ((pC->u32QHead - pC->u32QTail) >= YW_CAP_UI_Q_CAP)
  {
    dm_mutex_unlock(&pC->stLock);
    return DM_BUSY;
  }
  pC->astUiQ[pC->u32QHead++ & YW__CAP_Q_MASK] = *pIt;
  bWake = (pC->bAsyncInited && (!pC->bStopping)) ? DM_TRUE : DM_FALSE;
  dm_mutex_unlock(&pC->stLock);
  (void)(bWake ? dm_async_send(&pC->stUiAsync) : 0);
  return DM_SUCCESS;
}

int yw_cap_core_create(dm_in const yw_cap_core_cfg_st *pCfg, dm_in const yw_cap_plat_ops_st *pOps,
                       dm_out yw_cap_core_t **ppOut)
{
  yw_cap_core_t *pC = NULL;
  char aLk[YW_CAP_PATH_MAX + 32u];
  if ((!pCfg) || (!ppOut) || (!pCfg->acRunDir[0]))
  {
    return DM_INVALID;
  }
  *ppOut = NULL;
  (void)dm_fs_mkdir_p(pCfg->acRunDir, 0700);
  pC = (yw_cap_core_t *)dm_calloc_tag(1u, sizeof(*pC), YW_MEM_TAG_CAP);
  if (!pC)
  {
    return DM_ALLOC;
  }
  pC->stCfg = *pCfg;
  pC->stCfg.u32WarmMs = pC->stCfg.u32WarmMs ? pC->stCfg.u32WarmMs : YW_CAP_WARM_MS_DEFAULT;
  pC->stCfg.u16Slot = pC->stCfg.u16Slot ? pC->stCfg.u16Slot : 1u;
  (void)(pOps ? (pC->stOps = *pOps, 0) : 0);
  pC->u64Conn = DM_CONN_ID_INVALID;
  (void)snprintf(aLk, sizeof(aLk), "%s/yiwei_capture.lock", pC->stCfg.acRunDir);
  if ((DM_OK != dm_flock_open(aLk, &pC->pstLock)) ||
      (DM_OK != dm_flock_try_lock(pC->pstLock, DM_FLOCK_EXCLUSIVE)))
  {
    dm_flock_close(pC->pstLock);
    dm_free_tag(pC);
    return DM_BUSY;
  }
  if ((0 != dm_mutex_init(&pC->stLock)) || (0 != dm_cond_init(&pC->stReadyCond)))
  {
    dm_flock_close(pC->pstLock);
    dm_free_tag(pC);
    return DM_IO;
  }
  *ppOut = pC;
  return DM_SUCCESS;
}

int yw_cap_core_set_plat_ops(dm_io yw_cap_core_t *pC, dm_in const yw_cap_plat_ops_st *pOps)
{
  return (pC && pOps && (!pC->bThreadStarted)) ? (pC->stOps = *pOps, DM_SUCCESS) : DM_INVALID;
}

int yw_cap_core_start(dm_io yw_cap_core_t *pC)
{
  int rc = DM_SUCCESS;
  if ((!pC) || pC->bThreadStarted ||
      (0 != dm_thread_create(&pC->stThread, yw__cap_loop_thread, pC)))
  {
    return (!pC || pC->bThreadStarted) ? DM_INVALID : DM_IO;
  }
  pC->bThreadStarted = DM_TRUE;
  dm_mutex_lock(&pC->stLock);
  while (!pC->bLoopReady)
  {
    dm_cond_wait(&pC->stReadyCond, &pC->stLock);
  }
  rc = pC->iStartRc;
  dm_mutex_unlock(&pC->stLock);
  (void)((DM_SUCCESS != rc) ? (yw_cap_core_stop(pC), 0) : 0);
  return rc;
}

int yw_cap_core_push_ui_ev(dm_io yw_cap_core_t *pC, dm_in const yw_cap_ui_ev_st *pEv)
{
  yw__cap_q_item_st stIt = {.eMode = YW_CAP_MODE_SHOT};
  return (pC && pEv) ? (stIt.stEv = *pEv, yw__cap_enqueue(pC, &stIt)) : DM_INVALID;
}

int yw_cap_core_trigger_local(dm_io yw_cap_core_t *pC, dm_in yw_cap_mode_et eMode)
{
  yw__cap_q_item_st stIt = {.bIsTrigger = DM_TRUE, .eMode = eMode};
  bool_t bBusy = DM_FALSE;
  if ((!pC) || (eMode < YW_CAP_MODE_SHOT) || (eMode > YW_CAP_MODE_OCR))
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pC->stLock);
  bBusy = pC->bSessionActive;
  dm_mutex_unlock(&pC->stLock);
  return bBusy ? YW_ERR_CAPTURE_BUSY : yw__cap_enqueue(pC, &stIt);
}

static int yw__cap_pin_op(yw_cap_core_t *pC, bool_t bAdd, uint16 *pOut)
{
  yw_cap_ui_ev_st stEv = {.u8Kind = (uint8)YW_CAP_EV_PIN_COUNT};
  uint16 uN = 0u;
  if (!pC)
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pC->stLock);
  if (bAdd && (pC->u16PinCnt >= YW_CAP_PIN_LIMIT))
  {
    uN = pC->u16PinCnt;
    dm_mutex_unlock(&pC->stLock);
    (void)(pOut ? (*pOut = uN) : 0u);
    return DM_RANGE;
  }
  pC->u16PinCnt = bAdd ? (uint16)(pC->u16PinCnt + 1u)
                       : ((pC->u16PinCnt > 0u) ? (uint16)(pC->u16PinCnt - 1u) : 0u);
  uN = pC->u16PinCnt;
  dm_mutex_unlock(&pC->stLock);
  (void)(pOut ? (*pOut = uN) : 0u);
  stEv.u16PinCnt = uN;
  (void)yw_cap_core_push_ui_ev(pC, &stEv);
  return DM_SUCCESS;
}

int yw_cap_core_try_acquire_pin(dm_io yw_cap_core_t *pC, dm_out uint16 *pOut)
{
  return yw__cap_pin_op(pC, DM_TRUE, pOut);
}

int yw_cap_core_release_pin(dm_io yw_cap_core_t *pC, dm_out uint16 *pOut)
{
  return yw__cap_pin_op(pC, DM_FALSE, pOut);
}

void yw_cap_core_get_stats(dm_io yw_cap_core_t *pC, dm_out yw_cap_core_stats_st *pOut)
{
  if (pOut)
  {
    memset(pOut, 0, sizeof(*pOut));
    if (pC)
    {
      dm_mutex_lock(&pC->stLock);
      pOut->bSessionActive = pC->bSessionActive;
      pOut->bWarmTimerActive = pC->bWarmTimerActive;
      pOut->bWarmExited = pC->bWarmExited;
      pOut->bStopping = pC->bStopping;
      pOut->u16PinCnt = pC->u16PinCnt;
      pOut->u16WarmSec = pC->bWarmTimerActive ? (uint16)((pC->stCfg.u32WarmMs + 999u) / 1000u) : 0u;
      dm_mutex_unlock(&pC->stLock);
    }
  }
}

void yw_cap_core_stop(dm_io yw_cap_core_t *pC)
{
  bool_t bWake = DM_FALSE;
  if ((!pC) || (!pC->bThreadStarted))
  {
    return;
  }
  dm_mutex_lock(&pC->stLock);
  pC->bWantStop = DM_TRUE;
  bWake = (pC->bAsyncInited && (!pC->bStopping)) ? DM_TRUE : DM_FALSE;
  dm_mutex_unlock(&pC->stLock);
  (void)(bWake ? dm_async_send(&pC->stUiAsync) : 0);
  (void)dm_thread_join(&pC->stThread);
  pC->bThreadStarted = DM_FALSE;
}

void yw_cap_core_destroy(dm_io yw_cap_core_t *pC)
{
  if (pC)
  {
    yw_cap_core_stop(pC);
    dm_cond_destroy(&pC->stReadyCond);
    dm_mutex_destroy(&pC->stLock);
    dm_flock_close(pC->pstLock);
    yw_plat_secure_zero(pC->au8Nonce, sizeof(pC->au8Nonce));
    dm_free_tag(pC);
  }
}
