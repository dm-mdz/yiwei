/**
 ******************************************************************************
 * @file    tools_svc.c
 * @brief   一苇工具箱（P2 截图/键鼠共享）核心服务实现（独立配置隔离 + dm_thread 内嵌事件循环）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.tools_svc"
#include "tools_svc.h"
#include "plat/yw_plat_path.h"
#include "plat/yw_plat_proc.h"
#include "proto/yw_ipc_proto.h"
#include "scenario/yw_sc_p2.h"
#include "service/yw_cfg.h"
#include "service/yw_p2_sup.h"
#include <dm.h>
#include <dm/flock.h>
#include <dm/fs_util.h>
#include <dm/link.h>
#include <dm/link_ipc.h>
#include <dm/log.h>
#include <dm/mem.h>
#include <dm/tlv.h>

#include <signal.h>
#include <stdio.h>
#include <string.h>

#ifndef YW_VERSION_STR
#define YW_VERSION_STR "0.2.0"
#endif
#define YW__TOOLS_VER YW_VERSION_STR
#define YW__TOOLS_PATH_MAX 512u
#define YW__TOOLS_DIR_MODE 0700

struct yw_tools_svc
{
  char acDataDir[YW__TOOLS_PATH_MAX];
  char acCfgPath[YW__TOOLS_PATH_MAX + 32u];
  char acLegacyCfgPath[YW__TOOLS_PATH_MAX + 32u];
  char acRunDir[YW__TOOLS_PATH_MAX + 32u];
  char acLockPath[YW__TOOLS_PATH_MAX + 32u];
  char acIpcPath[YW__TOOLS_PATH_MAX + 32u];
  dm_flock_t *pstLock;
  yw_cfg_st stCfg;
  yw_p2_sup_t *pstP2Sup;
  yw_sc_p2_t *pstScP2;
  dm_async_st stStopAsync;
  dm_timer_st stDrainTimer;
  dm_signal_st stSigInt;
  dm_signal_st stSigTerm;
  dm_thread_t stThread;
  dm_sem_t stReadySem;
  int iStartRc;
  bool_t bInstallSignals;
  bool_t bApplyAutostart;
  uint8 u8AsyncMode;
  uint8 u8AsyncInited;
  uint8 u8LinkReady;
  uint8 u8Draining;
  uint8 u8WaitingStop;
  uint8 u8DrainDone;
  uint8 u8TimerInited;
  uint8 u8SigIntInited;
  uint8 u8SigTermInited;
};

static void yw__tools_finish_drain(dm_io yw_tools_svc_t *pstT)
{
  if ((NULL == pstT) || (0u != pstT->u8DrainDone))
  {
    return;
  }
  pstT->u8DrainDone = 1u;
  if (NULL != pstT->pstScP2)
  {
    yw_sc_p2_destroy(pstT->pstScP2);
    pstT->pstScP2 = NULL;
  }
  if (NULL != pstT->pstP2Sup)
  {
    yw_p2_sup_destroy(pstT->pstP2Sup);
    pstT->pstP2Sup = NULL;
  }
  if (0u != pstT->u8LinkReady)
  {
    dm_link_fini();
    pstT->u8LinkReady = 0u;
  }
  if ((0u != pstT->u8SigIntInited) && (!dm_is_closing((dm_handle_st *)&pstT->stSigInt)))
  {
    (void)dm_signal_stop(&pstT->stSigInt);
    dm_close((dm_handle_st *)&pstT->stSigInt, NULL);
  }
  if ((0u != pstT->u8SigTermInited) && (!dm_is_closing((dm_handle_st *)&pstT->stSigTerm)))
  {
    (void)dm_signal_stop(&pstT->stSigTerm);
    dm_close((dm_handle_st *)&pstT->stSigTerm, NULL);
  }
  if ((0u != pstT->u8TimerInited) && (!dm_is_closing((dm_handle_st *)&pstT->stDrainTimer)))
  {
    (void)dm_timer_stop(&pstT->stDrainTimer);
    dm_close((dm_handle_st *)&pstT->stDrainTimer, NULL);
  }
  if ((0u != pstT->u8AsyncInited) && (!dm_is_closing((dm_handle_st *)&pstT->stStopAsync)))
  {
    dm_close((dm_handle_st *)&pstT->stStopAsync, NULL);
  }
  return;
}

static void yw__tools_on_drain_timer(dm_io dm_timer_st *pstTimer)
{
  yw__tools_finish_drain((yw_tools_svc_t *)pstTimer->data);
  return;
}

static void yw__tools_begin_drain(dm_io yw_tools_svc_t *pstT)
{
  if ((NULL == pstT) || (0u != pstT->u8Draining))
  {
    return;
  }
  pstT->u8Draining = 1u;
  if ((NULL != pstT->pstP2Sup) && (DM_TRUE == yw_p2_sup_has_active(pstT->pstP2Sup)))
  {
    pstT->u8WaitingStop = 1u;
    (void)dm_timer_start(&pstT->stDrainTimer, yw__tools_on_drain_timer,
                         (uint64)(YW_P2_STOP_TIMEOUT_MS + 500u), 0u);
    yw_p2_sup_stop_all(pstT->pstP2Sup);
    return;
  }
  (void)dm_timer_start(&pstT->stDrainTimer, yw__tools_on_drain_timer, 5u, 0u);
  return;
}

static void yw__tools_on_signal(dm_io dm_signal_st *pstSig, dm_in int iSignum)
{
  (void)iSignum;
  yw__tools_begin_drain((yw_tools_svc_t *)pstSig->data);
  return;
}

static void yw__tools_on_stop_async(dm_io dm_async_st *pstAsync)
{
  yw__tools_begin_drain((yw_tools_svc_t *)pstAsync->data);
  return;
}

static void yw__tools_on_send_shutdown(dm_in yw_p2_slot_et eSlot, dm_in uint64 u64Token,
                                       dm_io void *pvUser)
{
  yw_tools_svc_t *pstT = (yw_tools_svc_t *)pvUser;

  if ((NULL != pstT) && (NULL != pstT->pstScP2))
  {
    yw_sc_p2_send_shutdown(pstT->pstScP2, eSlot, u64Token);
  }
  return;
}

static void yw__tools_on_state_changed(dm_in yw_p2_slot_et eSlot, dm_in yw_p2_state_et eState,
                                       dm_in int32 i32Err, dm_io void *pvUser)
{
  yw_tools_svc_t *pstT = (yw_tools_svc_t *)pvUser;

  if ((NULL != pstT) && (NULL != pstT->pstScP2))
  {
    yw_sc_p2_on_sup_state(pstT->pstScP2, eSlot, eState, i32Err);
  }
  return;
}

static void yw__tools_on_all_stopped(dm_io void *pvUser)
{
  yw_tools_svc_t *pstT = (yw_tools_svc_t *)pvUser;

  if ((NULL == pstT) || (0u == pstT->u8WaitingStop) || (0u != pstT->u8DrainDone))
  {
    return;
  }
  pstT->u8WaitingStop = 0u;
  (void)dm_timer_start(&pstT->stDrainTimer, yw__tools_on_drain_timer, 1u, 0u);
  return;
}

static void yw__tools_on_conn_ev(dm_in dm_link_conn_ev_et eEv, dm_in dm_conn_id_t u64ConnID,
                                 dm_in int iErr, dm_io void *pvUser)
{
  yw_tools_svc_t *pstT = (yw_tools_svc_t *)pvUser;

  (void)iErr;
  if ((DM_LINK_EV_CLOSE != eEv) || (NULL == pstT))
  {
    return;
  }
  if (NULL != pstT->pstScP2)
  {
    yw_sc_p2_on_conn_close(pstT->pstScP2, u64ConnID);
  }
  if (NULL != pstT->pstP2Sup)
  {
    yw_p2_sup_on_disconnect(pstT->pstP2Sup, u64ConnID);
  }
  return;
}

static int yw__tools_on_sync_snapshot(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  uint8 u8Role = (uint8)YW_CLIENT_ROLE_TRAY_PANEL;

  if (NULL == pstMsg)
  {
    return DM_INVALID;
  }
  dm_tlv_rd_init(&stRd, pstMsg->pu8Data, (size_t)pstMsg->u32Len);
  while (1 == dm_tlv_next(&stRd, &stItem))
  {
    if (YW_T_CLIENT_ROLE == stItem.u16Tag)
    {
      (void)dm_tlv_as_u8(&stItem, &u8Role);
    }
  }
  if ((uint8)YW_CLIENT_ROLE_TRAY_PANEL == u8Role)
  {
    (void)dm_link_sub(pstMsg->u64ConnID, YW_TOPIC_P2_STATE);
    (void)dm_link_sub(pstMsg->u64ConnID, YW_TOPIC_SHARE_EVENT);
    (void)dm_link_sub(pstMsg->u64ConnID, YW_TOPIC_SHARE_XFER);
    (void)dm_link_sub(pstMsg->u64ConnID, YW_TOPIC_CAPTURE_EVENT);
  }
  (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_SUCCESS, NULL, 0u);
  return DM_SUCCESS;
}

static bool_t yw__tools_probe_bin(dm_in const char *pcBin, dm_out char *pcOut, dm_in size_t uCap)
{
  char acDir[YW__TOOLS_PATH_MAX];
  dm_fs_st stReq;
  const char *pcExt = (DM_TRUE == yw_plat_is_windows()) ? ".exe" : "";
  int iWr = 0;

  pcOut[0] = '\0';
  if (DM_SUCCESS != yw_plat_app_bin_dir(acDir, sizeof(acDir)))
  {
    return DM_FALSE;
  }
  iWr = snprintf(pcOut, uCap, "%s/%s%s", acDir, pcBin, pcExt);
  if ((iWr <= 0) || ((size_t)iWr >= uCap))
  {
    pcOut[0] = '\0';
    return DM_FALSE;
  }
  memset(&stReq, 0, sizeof(stReq));
  if (0 == dm_fs_stat(NULL, &stReq, pcOut, NULL))
  {
    dm_fs_req_cleanup(&stReq);
    return DM_TRUE;
  }
  dm_fs_req_cleanup(&stReq);
  pcOut[0] = '\0';
  return DM_FALSE;
}

static void yw__tools_config_slots(dm_io yw_tools_svc_t *pstT)
{
  char acBin[YW__TOOLS_PATH_MAX];

  if (DM_TRUE == yw__tools_probe_bin("yiwei_share_d", acBin, sizeof(acBin)))
  {
    const char *apcArgs[7];
    uint32 u32N = 0u;
    yw_p2_slot_cfg_st stCfg;

    memset(&stCfg, 0, sizeof(stCfg));
    apcArgs[u32N++] = "--data-dir";
    apcArgs[u32N++] = pstT->acDataDir;
    apcArgs[u32N++] = "--run-dir";
    apcArgs[u32N++] = pstT->acRunDir;
    if ('\0' != pstT->stCfg.acShareRecvDir[0])
    {
      apcArgs[u32N++] = "--recv-dir";
      apcArgs[u32N++] = pstT->stCfg.acShareRecvDir;
    }
    apcArgs[u32N] = NULL;
    stCfg.pcBinPath = acBin;
    stCfg.ppcExtraArgs = apcArgs;
    (void)yw_p2_sup_configure_slot(pstT->pstP2Sup, YW_P2_SLOT_SHARE, &stCfg);
  }
  if (DM_TRUE == yw__tools_probe_bin("yiwei_capture", acBin, sizeof(acBin)))
  {
    const char *apcArgs[5];
    uint32 u32N = 0u;
    yw_p2_slot_cfg_st stCfg;

    memset(&stCfg, 0, sizeof(stCfg));
    apcArgs[u32N++] = "--run-dir";
    apcArgs[u32N++] = pstT->acRunDir;
    if ('\0' != pstT->stCfg.acCapSaveDir[0])
    {
      apcArgs[u32N++] = "--save-dir";
      apcArgs[u32N++] = pstT->stCfg.acCapSaveDir;
    }
    apcArgs[u32N] = NULL;
    stCfg.pcBinPath = acBin;
    stCfg.ppcExtraArgs = apcArgs;
    (void)yw_p2_sup_configure_slot(pstT->pstP2Sup, YW_P2_SLOT_CAPTURE, &stCfg);
  }
  return;
}

static int yw__tools_resolve_paths(dm_io yw_tools_svc_t *pstT,
                                   dm_in const yw_tools_svc_opt_st *pstOpt)
{
  const char *pcDataDir = (NULL != pstOpt) ? pstOpt->pcDataDir : NULL;
  const char *pcIpcPath = (NULL != pstOpt) ? pstOpt->pcIpcPath : NULL;
  const char *pcLockPath = (NULL != pstOpt) ? pstOpt->pcLockPath : NULL;

  if ((NULL != pcDataDir) && ('\0' != pcDataDir[0]))
  {
    (void)snprintf(pstT->acDataDir, sizeof(pstT->acDataDir), "%s", pcDataDir);
  }
  else if (DM_SUCCESS != yw_plat_user_data_dir(pstT->acDataDir, sizeof(pstT->acDataDir)))
  {
    return DM_IO;
  }
  (void)snprintf(pstT->acCfgPath, sizeof(pstT->acCfgPath), "%s/tools_config.json", pstT->acDataDir);
  (void)snprintf(pstT->acLegacyCfgPath, sizeof(pstT->acLegacyCfgPath), "%s/config.json",
                 pstT->acDataDir);
  (void)snprintf(pstT->acRunDir, sizeof(pstT->acRunDir), "%s/run", pstT->acDataDir);
  (void)snprintf(pstT->acLockPath, sizeof(pstT->acLockPath), "%s",
                 (NULL != pcLockPath) ? pcLockPath : "");
  if ('\0' == pstT->acLockPath[0])
  {
    (void)snprintf(pstT->acLockPath, sizeof(pstT->acLockPath), "%s/tools.lock", pstT->acDataDir);
  }
  if ((NULL != pcIpcPath) && ('\0' != pcIpcPath[0]))
  {
    (void)snprintf(pstT->acIpcPath, sizeof(pstT->acIpcPath), "%s", pcIpcPath);
  }
  else if (DM_TRUE == yw_plat_is_windows())
  {
    if ((NULL != pcDataDir) && ('\0' != pcDataDir[0]))
    {
      uint32 u32Hash = 2166136261u;
      const char *pcP = pstT->acDataDir;
      while ('\0' != *pcP)
      {
        u32Hash ^= (uint8)(*pcP);
        u32Hash *= 16777619u;
        pcP++;
      }
      (void)snprintf(pstT->acIpcPath, sizeof(pstT->acIpcPath), "\\\\.\\pipe\\yiwei_tools_%08x",
                     u32Hash);
    }
    else
    {
      (void)snprintf(pstT->acIpcPath, sizeof(pstT->acIpcPath), "\\\\.\\pipe\\yiwei_tools");
    }
  }
  else
  {
    (void)snprintf(pstT->acIpcPath, sizeof(pstT->acIpcPath), "%s/tools.sock", pstT->acDataDir);
  }
  if (NULL != pstOpt)
  {
    pstT->bInstallSignals = pstOpt->bInstallSignals;
    pstT->bApplyAutostart = pstOpt->bApplyAutostart;
  }
  return DM_SUCCESS;
}

static int yw__tools_acquire_lock(dm_io yw_tools_svc_t *pstT)
{
  char acLockInfo[64];
  int iRc = DM_SUCCESS;

  iRc = dm_fs_mkdir_p(pstT->acDataDir, YW__TOOLS_DIR_MODE);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  (void)dm_fs_mkdir_p(pstT->acRunDir, YW__TOOLS_DIR_MODE);
  iRc = dm_flock_open(pstT->acLockPath, &pstT->pstLock);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  iRc = dm_flock_try_lock(pstT->pstLock, DM_FLOCK_EXCLUSIVE);
  if (DM_SUCCESS != iRc)
  {
    dm_flock_close(pstT->pstLock);
    pstT->pstLock = NULL;
    return iRc;
  }
  (void)snprintf(acLockInfo, sizeof(acLockInfo), "pid %d\n", (int)dm_os_getpid());
  (void)dm_flock_write_info(pstT->pstLock, acLockInfo);
  return DM_SUCCESS;
}

static int yw__tools_setup(dm_io yw_tools_svc_t *pstT)
{
  char acModelDir[YW__TOOLS_PATH_MAX + 16u];
  dm_link_ipc_opts_st stIpcOpts;
  yw_p2_sup_ops_st stSupOps;
  yw_sc_p2_opt_st stP2Opt;
  int iRc = DM_SUCCESS;

  if (NULL == pstT->pstLock)
  {
    iRc = yw__tools_acquire_lock(pstT);
    if (DM_SUCCESS != iRc)
    {
      return iRc;
    }
  }

  (void)snprintf(acModelDir, sizeof(acModelDir), "%s/models", pstT->acDataDir);
  iRc = yw_cfg_load_tools(pstT->acCfgPath, pstT->acLegacyCfgPath, acModelDir, &pstT->stCfg);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }

  iRc = dm_link_init();
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  pstT->u8LinkReady = 1u;
  memset(&stIpcOpts, 0, sizeof(stIpcOpts));
  stIpcOpts.eAcl = DM_IPC_ACL_OWNER_ONLY;
  stIpcOpts.u32UnixMode = 0600u;
  stIpcOpts.bRejectRemote = (DM_TRUE == yw_plat_is_windows()) ? 1u : 0u;
  (void)dm_link_ipc_config_set(&stIpcOpts);
  dm_link_conn_cb_set(yw__tools_on_conn_ev, pstT);
  iRc = dm_link_listen(DM_LINK_PROTO_IPC, pstT->acIpcPath, 0u);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  (void)dm_link_request_register(YW_OP_IME_SYNC_SNAPSHOT, yw__tools_on_sync_snapshot, NULL, NULL);

  memset(&stSupOps, 0, sizeof(stSupOps));
  stSupOps.pfOnSendShutdown = yw__tools_on_send_shutdown;
  stSupOps.pfOnStateChanged = yw__tools_on_state_changed;
  stSupOps.pfOnAllStopped = yw__tools_on_all_stopped;
  stSupOps.pvUser = pstT;
  iRc = yw_p2_sup_create(pstT->acIpcPath, &stSupOps, &pstT->pstP2Sup);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }

  memset(&stP2Opt, 0, sizeof(stP2Opt));
  stP2Opt.pcCfgPath = pstT->acCfgPath;
  stP2Opt.pcRunDir = pstT->acRunDir;
  stP2Opt.pstCfg = &pstT->stCfg;
  stP2Opt.pstSup = pstT->pstP2Sup;
  stP2Opt.bToolsOnlyCfg = DM_TRUE;
  stP2Opt.bApplyAutostart = pstT->bApplyAutostart;
  iRc = yw_sc_p2_create(&stP2Opt, &pstT->pstScP2);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  yw__tools_config_slots(pstT);
  if (DM_TRUE == pstT->stCfg.bSysCapsNoDelay)
  {
    (void)yw_plat_proc_set_caps_no_delay(DM_TRUE);
  }
  if ((DM_TRUE == pstT->bApplyAutostart) && (DM_TRUE == pstT->stCfg.bSysAutostart))
  {
    (void)yw_plat_proc_set_tools_autostart(DM_TRUE, NULL);
  }
  if (DM_TRUE == pstT->stCfg.bShareEnabled)
  {
    (void)yw_p2_sup_ensure(pstT->pstP2Sup, YW_P2_SLOT_SHARE, NULL, NULL);
  }

  (void)dm_timer_init(dm_default_loop(), &pstT->stDrainTimer);
  pstT->stDrainTimer.data = pstT;
  pstT->u8TimerInited = 1u;
  if (0 == dm_async_init(dm_default_loop(), &pstT->stStopAsync, yw__tools_on_stop_async))
  {
    pstT->stStopAsync.data = pstT;
    pstT->u8AsyncInited = 1u;
  }
  if (DM_TRUE == pstT->bInstallSignals)
  {
    (void)dm_signal_init(dm_default_loop(), &pstT->stSigInt);
    pstT->stSigInt.data = pstT;
    pstT->u8SigIntInited = 1u;
    (void)dm_signal_start(&pstT->stSigInt, yw__tools_on_signal, SIGINT);
    (void)dm_signal_init(dm_default_loop(), &pstT->stSigTerm);
    pstT->stSigTerm.data = pstT;
    pstT->u8SigTermInited = 1u;
    (void)dm_signal_start(&pstT->stSigTerm, yw__tools_on_signal, SIGTERM);
  }
  return DM_SUCCESS;
}

static void yw__tools_teardown_on_loop(dm_io yw_tools_svc_t *pstT)
{
  bool_t bUsedLoop = DM_FALSE;

  if (NULL == pstT)
  {
    return;
  }
  if ((0u != pstT->u8LinkReady) || (0u != pstT->u8TimerInited) || (0u != pstT->u8AsyncInited) ||
      (0u != pstT->u8SigIntInited) || (0u != pstT->u8SigTermInited) || (NULL != pstT->pstScP2) ||
      (NULL != pstT->pstP2Sup))
  {
    bUsedLoop = DM_TRUE;
  }
  yw__tools_finish_drain(pstT);
  if (DM_TRUE == bUsedLoop)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  }
  if (NULL != pstT->pstLock)
  {
    dm_flock_close(pstT->pstLock);
    pstT->pstLock = NULL;
  }
  yw_cfg_wipe(&pstT->stCfg);
  return;
}

static void yw__tools_thread_entry(dm_io void *pvArg)
{
  yw_tools_svc_t *pstT = (yw_tools_svc_t *)pvArg;
  int iRc = DM_SUCCESS;

  if (NULL == pstT)
  {
    return;
  }
  iRc = yw__tools_setup(pstT);
  pstT->iStartRc = iRc;
  dm_sem_post(&pstT->stReadySem);
  if (DM_SUCCESS != iRc)
  {
    DM_LOG_ERROR("yiwei tools embedded svc start failed: %d (%s)", iRc, dm_errno_str(iRc));
    yw__tools_teardown_on_loop(pstT);
    return;
  }
  DM_LOG_INFO("yiwei tools embedded svc %s listening on ipc=%s", YW__TOOLS_VER, pstT->acIpcPath);
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  yw__tools_teardown_on_loop(pstT);
  return;
}

static void yw__tools_init_mem_tags(void)
{
  dm_mem_tag_init();
  dm_mem_tag_name(YW_MEM_TAG_CFG, "yw.cfg");
  dm_mem_tag_name(YW_MEM_TAG_PLAT, "yw.plat");
  dm_mem_tag_name(YW_MEM_TAG_P2, "yw.p2");
  return;
}

int yw_tools_svc_create(dm_in const yw_tools_svc_opt_st *pstOpt, dm_out yw_tools_svc_t **ppstOut)
{
  yw_tools_svc_t *pstT = NULL;
  int iRc = DM_SUCCESS;

  if (NULL == ppstOut)
  {
    return DM_INVALID;
  }
  *ppstOut = NULL;
  yw__tools_init_mem_tags();
  pstT = (yw_tools_svc_t *)dm_calloc_tag(1u, sizeof(yw_tools_svc_t), YW_MEM_TAG_P2);
  if (NULL == pstT)
  {
    return DM_ALLOC;
  }
  iRc = yw__tools_resolve_paths(pstT, pstOpt);
  if (DM_SUCCESS != iRc)
  {
    dm_free_tag(pstT);
    return iRc;
  }
  iRc = yw__tools_setup(pstT);
  if (DM_SUCCESS != iRc)
  {
    DM_LOG_ERROR("yiwei_tools_d start failed: %d (%s)", iRc, dm_errno_str(iRc));
    yw__tools_teardown_on_loop(pstT);
    dm_free_tag(pstT);
    dm_mem_trim();
    return iRc;
  }
  DM_LOG_INFO("yiwei_tools_d %s listening on ipc=%s", YW__TOOLS_VER, pstT->acIpcPath);
  *ppstOut = pstT;
  return DM_SUCCESS;
}

int yw_tools_svc_run_blocking(dm_io yw_tools_svc_t *pstSvc)
{
  if (NULL == pstSvc)
  {
    return DM_INVALID;
  }
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  return DM_SUCCESS;
}

int yw_tools_svc_start_async(dm_in const yw_tools_svc_opt_st *pstOpt,
                             dm_out yw_tools_svc_t **ppstOut)
{
  yw_tools_svc_t *pstT = NULL;
  int iRc = DM_SUCCESS;

  if (NULL == ppstOut)
  {
    return DM_INVALID;
  }
  *ppstOut = NULL;
  yw__tools_init_mem_tags();
  pstT = (yw_tools_svc_t *)dm_calloc_tag(1u, sizeof(yw_tools_svc_t), YW_MEM_TAG_P2);
  if (NULL == pstT)
  {
    return DM_ALLOC;
  }
  iRc = yw__tools_resolve_paths(pstT, pstOpt);
  if (DM_SUCCESS != iRc)
  {
    dm_free_tag(pstT);
    return iRc;
  }
  iRc = yw__tools_acquire_lock(pstT);
  if (DM_SUCCESS != iRc)
  {
    dm_free_tag(pstT);
    return iRc;
  }
  pstT->bInstallSignals = DM_FALSE;
  pstT->u8AsyncMode = 1u;
  if (0 != dm_sem_init(&pstT->stReadySem, 0u))
  {
    dm_flock_close(pstT->pstLock);
    dm_free_tag(pstT);
    return DM_ALLOC;
  }
  if (0 != dm_thread_create(&pstT->stThread, yw__tools_thread_entry, pstT))
  {
    dm_sem_destroy(&pstT->stReadySem);
    dm_flock_close(pstT->pstLock);
    dm_free_tag(pstT);
    return DM_IO;
  }
  dm_sem_wait(&pstT->stReadySem);
  if (DM_SUCCESS != pstT->iStartRc)
  {
    iRc = pstT->iStartRc;
    (void)dm_thread_join(&pstT->stThread);
    dm_sem_destroy(&pstT->stReadySem);
    dm_free_tag(pstT);
    dm_mem_trim();
    return iRc;
  }
  *ppstOut = pstT;
  return DM_SUCCESS;
}

void yw_tools_svc_stop_and_destroy(dm_io yw_tools_svc_t *pstSvc)
{
  if (NULL == pstSvc)
  {
    return;
  }
  if (0u != pstSvc->u8AsyncMode)
  {
    if (0u != pstSvc->u8AsyncInited)
    {
      (void)dm_async_send(&pstSvc->stStopAsync);
    }
    (void)dm_thread_join(&pstSvc->stThread);
    dm_sem_destroy(&pstSvc->stReadySem);
  }
  else
  {
    yw__tools_teardown_on_loop(pstSvc);
  }
  dm_free_tag(pstSvc);
  dm_mem_trim();
  return;
}
