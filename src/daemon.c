/**
 ******************************************************************************
 * @file    daemon.c
 * @brief   一苇守护进程自主最小主循环实现（单实例锁、唯一本地 IPC、场景装配与优雅排空）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.daemon"
#include "daemon.h"
#include "common/yw_str_util.h"
#include "plat/yw_plat_path.h"
#include "plat/yw_plat_proc.h"
#include "plat/yw_plat_rand.h"
#include "proto/yw_ipc_proto.h"
#include "scenario/yw_sc_ctrl.h"
#include "scenario/yw_sc_ime.h"
#include "scenario/yw_sc_p2.h"
#include "scenario/yw_sc_voice.h"
#include "service/yw_cand_pipe.h"
#include "service/yw_fix.h"
#include "service/yw_rerank.h"
#include "service/yw_rime_svc.h"
#include <dm.h>
#include <dm/flock.h>
#include <dm/fs_util.h>
#include <dm/link.h>
#include <dm/link_ipc.h>
#include <dm/log.h>
#include <dm/mem.h>
#include <dm/sys_proto.h>

#include <signal.h> /* SIGINT / SIGTERM */
#include <stdio.h>  /* fputs / snprintf / stderr */
#include <string.h> /* memset / strcmp */

#define YW__DAEMON_PATH_MAX 512u
#define YW__DAEMON_DIR_MODE 0700

struct yw_daemon
{
  char acDataDir[YW__DAEMON_PATH_MAX];
  char acCfgPath[YW__DAEMON_PATH_MAX];
  char acDictMetaPath[YW__DAEMON_PATH_MAX];
  char acLockPath[YW__DAEMON_PATH_MAX];
  char acIpcPath[YW__DAEMON_PATH_MAX];
  char acRimeSharedDir[YW__DAEMON_PATH_MAX];
  char acRimeUserDir[YW__DAEMON_PATH_MAX];
  char acHotwordPath[YW__DAEMON_PATH_MAX];
  char acAsrRemotePath[YW__DAEMON_PATH_MAX];
  char acRunDir[YW__DAEMON_PATH_MAX];
  char acUpdateDir[YW__DAEMON_PATH_MAX];
  dm_flock_t *pstLock;
  yw_cfg_st stCfg;
  yw_dict_meta_st stDictMeta;
  yw_ime_state_t *pstImeState;
  yw_hotword_t *pstHotword;
  yw_manifest_t *pstManifest;
  yw_audio_cap_t *pstAudio;
  yw_asr_svc_t *pstAsr;
  yw_voice_pipe_t *pstVoicePipe;
  yw_updater_t *pstUpdater;
  yw_p2_sup_t *pstP2Sup;
  yw_sc_ime_t *pstScIme;
  yw_sc_ctrl_t *pstScCtrl;
  yw_sc_voice_t *pstScVoice;
  yw_sc_p2_t *pstScP2;
  dm_timer_st stDrainTimer;
  dm_signal_st stSigInt;
  dm_signal_st stSigTerm;
  int iExitCode;
  uint32 u32DrainMs;
  uint8 u8LinkReady;
  uint8 u8Draining;
  uint8 u8WaitingP2Stop;
  uint8 u8DrainDone;
  uint8 u8TimerInited;
  uint8 u8SigIntInited;
  uint8 u8SigTermInited;
  uint8 u8DisableP2;
};

static void yw__daemon_register_mem_tags(void)
{
  dm_mem_tag_name(YW_MEM_TAG_IME_STATE, "yw.ime_state");
  dm_mem_tag_name(YW_MEM_TAG_RIME, "yw.rime");
  dm_mem_tag_name(YW_MEM_TAG_FIX, "yw.fix");
  dm_mem_tag_name(YW_MEM_TAG_RERANK, "yw.rerank");
  dm_mem_tag_name(YW_MEM_TAG_CAND, "yw.cand");
  dm_mem_tag_name(YW_MEM_TAG_CFG, "yw.cfg");
  dm_mem_tag_name(YW_MEM_TAG_PLAT, "yw.plat");
  dm_mem_tag_name(YW_MEM_TAG_DAEMON, "yw.daemon");
  dm_mem_tag_name(YW_MEM_TAG_AUDIO, "yw.audio");
  dm_mem_tag_name(YW_MEM_TAG_ASR, "yw.asr");
  dm_mem_tag_name(YW_MEM_TAG_HOTWORD, "yw.hotword");
  dm_mem_tag_name(YW_MEM_TAG_MANIFEST, "yw.manifest");
  dm_mem_tag_name(YW_MEM_TAG_VOICE, "yw.voice");
  dm_mem_tag_name(YW_MEM_TAG_UPDATER, "yw.updater");
  dm_mem_tag_name(YW_MEM_TAG_P2, "yw.p2");
  return;
}

static bool_t yw__daemon_file_exists(dm_in const char *pcPath)
{
  dm_fs_st stReq;
  int iRc = 0;

  if ((NULL == pcPath) || ('\0' == pcPath[0]))
  {
    return DM_FALSE;
  }
  memset(&stReq, 0, sizeof(stReq));
  iRc = dm_fs_stat(NULL, &stReq, pcPath, NULL);
  dm_fs_req_cleanup(&stReq);
  return (0 == iRc) ? DM_TRUE : DM_FALSE;
}

static bool_t yw__daemon_probe_p2_bin(dm_in const char *pcBinName, dm_out char *pcOut,
                                      dm_in size_t uCap)
{
  char acExeDir[YW__DAEMON_PATH_MAX];
  const char *pcExt = (DM_TRUE == yw_plat_is_windows()) ? ".exe" : "";
  uint32 u32I = 0u;

  pcOut[0] = '\0';
  if (DM_SUCCESS != yw_plat_app_bin_dir(acExeDir, sizeof(acExeDir)))
  {
    return DM_FALSE;
  }
  for (u32I = 0u; u32I < 2u; u32I++)
  {
    int iWr = 0;
    if (0u == u32I)
    {
      iWr = snprintf(pcOut, uCap, "%s/%s%s", acExeDir, pcBinName, pcExt);
    }
    else
    {
      iWr = snprintf(pcOut, uCap, "%s/../src/%s%s", acExeDir, pcBinName, pcExt);
    }
    if ((iWr > 0) && ((size_t)iWr < uCap) && (DM_TRUE == yw__daemon_file_exists(pcOut)))
    {
      return DM_TRUE;
    }
  }
  pcOut[0] = '\0';
  return DM_FALSE;
}

static void yw__daemon_configure_p2_slots(dm_io yw_daemon_t *pstD)
{
  char acBin[YW__DAEMON_PATH_MAX];

  if ((NULL == pstD) || (NULL == pstD->pstP2Sup))
  {
    return;
  }
  if (DM_TRUE == yw__daemon_probe_p2_bin("yiwei_share_d", acBin, sizeof(acBin)))
  {
    const char *apcArgs[7];
    uint32 u32Arg = 0u;
    yw_p2_slot_cfg_st stCfg;

    memset(&stCfg, 0, sizeof(stCfg));
    apcArgs[u32Arg++] = "--data-dir";
    apcArgs[u32Arg++] = pstD->acDataDir;
    apcArgs[u32Arg++] = "--run-dir";
    apcArgs[u32Arg++] = pstD->acRunDir;
    if ('\0' != pstD->stCfg.acShareRecvDir[0])
    {
      apcArgs[u32Arg++] = "--recv-dir";
      apcArgs[u32Arg++] = pstD->stCfg.acShareRecvDir;
    }
    apcArgs[u32Arg] = NULL;
    stCfg.pcBinPath = acBin;
    stCfg.ppcExtraArgs = apcArgs;
    (void)yw_p2_sup_configure_slot(pstD->pstP2Sup, YW_P2_SLOT_SHARE, &stCfg);
  }
  if (DM_TRUE == yw__daemon_probe_p2_bin("yiwei_capture", acBin, sizeof(acBin)))
  {
    const char *apcArgs[5];
    uint32 u32Arg = 0u;
    yw_p2_slot_cfg_st stCfg;

    memset(&stCfg, 0, sizeof(stCfg));
    apcArgs[u32Arg++] = "--run-dir";
    apcArgs[u32Arg++] = pstD->acRunDir;
    if ('\0' != pstD->stCfg.acCapSaveDir[0])
    {
      apcArgs[u32Arg++] = "--save-dir";
      apcArgs[u32Arg++] = pstD->stCfg.acCapSaveDir;
    }
    apcArgs[u32Arg] = NULL;
    stCfg.pcBinPath = acBin;
    stCfg.ppcExtraArgs = apcArgs;
    (void)yw_p2_sup_configure_slot(pstD->pstP2Sup, YW_P2_SLOT_CAPTURE, &stCfg);
  }
  return;
}

static bool_t yw__daemon_has_schema(dm_in const char *pcDir)
{
  char acProbe[YW__DAEMON_PATH_MAX + 64u];
  dm_fs_st stReq;
  int iWr = 0;
  int iRc = 0;

  if ((NULL == pcDir) || ('\0' == pcDir[0]))
  {
    return DM_FALSE;
  }
  iWr = snprintf(acProbe, sizeof(acProbe), "%s/yiwei.schema.yaml", pcDir);
  if ((iWr <= 0) || ((size_t)iWr >= sizeof(acProbe)))
  {
    return DM_FALSE;
  }
  memset(&stReq, 0, sizeof(stReq));
  iRc = dm_fs_stat(NULL, &stReq, acProbe, NULL);
  dm_fs_req_cleanup(&stReq);
  return (0 == iRc) ? DM_TRUE : DM_FALSE;
}

static void yw__daemon_probe_rime_shared(dm_in const yw_daemon_opt_st *pstOpt,
                                         dm_in const char *pcDataDir, dm_out char *pcOut,
                                         dm_in size_t uCap)
{
  static const char *const s_apcExeRel[] = {
      "/../share/yiwei/rime",
      "/../data/rime",
      "/../../data/rime",
      "/data/rime",
  };
  static const char *const s_apcDataRel[] = {
      "/rime",
      "/rime_shared",
  };
  char acExeDir[YW__DAEMON_PATH_MAX];
  char acCand[YW__DAEMON_PATH_MAX + 32u];
  size_t uIdx = 0u;

  pcOut[0] = '\0';
  if ((NULL != pstOpt) && (NULL != pstOpt->pcRimeSharedDir) && ('\0' != pstOpt->pcRimeSharedDir[0]))
  {
    yw_str_copy(pcOut, uCap, pstOpt->pcRimeSharedDir);
    return;
  }
  if (DM_SUCCESS == yw_plat_app_bin_dir(acExeDir, sizeof(acExeDir)))
  {
    for (uIdx = 0u; uIdx < (sizeof(s_apcExeRel) / sizeof(s_apcExeRel[0])); uIdx++)
    {
      int iWr = snprintf(acCand, sizeof(acCand), "%s%s", acExeDir, s_apcExeRel[uIdx]);
      if ((iWr > 0) && ((size_t)iWr < sizeof(acCand)) && (DM_TRUE == yw__daemon_has_schema(acCand)))
      {
        yw_str_copy(pcOut, uCap, acCand);
        return;
      }
    }
  }
  if ((NULL != pcDataDir) && ('\0' != pcDataDir[0]))
  {
    for (uIdx = 0u; uIdx < (sizeof(s_apcDataRel) / sizeof(s_apcDataRel[0])); uIdx++)
    {
      int iWr = snprintf(acCand, sizeof(acCand), "%s%s", pcDataDir, s_apcDataRel[uIdx]);
      if ((iWr > 0) && ((size_t)iWr < sizeof(acCand)) && (DM_TRUE == yw__daemon_has_schema(acCand)))
      {
        yw_str_copy(pcOut, uCap, acCand);
        return;
      }
    }
  }
  return;
}

static void yw__daemon_probe_bundled_models(dm_io yw_daemon_t *pstD)
{
  char acProbe[YW__DAEMON_PATH_MAX + 64u];
  char acExeDir[YW__DAEMON_PATH_MAX];
  char acExeModels[YW__DAEMON_PATH_MAX + 16u];
  int iWr = 0;

  if (NULL == pstD)
  {
    return;
  }
  if (DM_SUCCESS == yw_asr_resolve_local_model(pstD->stCfg.acModelDir, pstD->stCfg.acAsrModel,
                                               NULL, acProbe, sizeof(acProbe)))
  {
    return;
  }
  if (DM_SUCCESS != yw_plat_app_bin_dir(acExeDir, sizeof(acExeDir)))
  {
    return;
  }
  iWr = snprintf(acExeModels, sizeof(acExeModels), "%s/models", acExeDir);
  if ((iWr <= 0) || ((size_t)iWr >= sizeof(acExeModels)) ||
      ((size_t)iWr >= sizeof(pstD->stCfg.acModelDir)))
  {
    return;
  }
  if (DM_SUCCESS == yw_asr_resolve_local_model(acExeModels, pstD->stCfg.acAsrModel, NULL, acProbe,
                                               sizeof(acProbe)))
  {
    yw_str_copy(pstD->stCfg.acModelDir, sizeof(pstD->stCfg.acModelDir), acExeModels);
    DM_LOG_INFO("using bundled models dir: %s", pstD->stCfg.acModelDir);
  }
  return;
}

static void yw__daemon_on_conn_ev(dm_in dm_link_conn_ev_et eEv, dm_in dm_conn_id_t u64ConnID,
                                  dm_in int iErr, dm_io void *pvUser)
{
  yw_daemon_t *pstD = (yw_daemon_t *)pvUser;
  (void)iErr;
  if ((DM_LINK_EV_CLOSE == eEv) && (NULL != pstD))
  {
    yw_daemon_on_conn_close(pstD, u64ConnID);
  }
  return;
}

static void yw__daemon_on_dict_changed(dm_in yw_dict_kind_et eKind, dm_io void *pvUser)
{
  yw_daemon_t *pstD = (yw_daemon_t *)pvUser;

  if ((NULL != pstD) && (NULL != pstD->pstScIme))
  {
    (void)yw_sc_ime_notify_dict_kind(pstD->pstScIme, eKind);
  }
  return;
}

static void yw__daemon_on_cfg_changed(dm_in uint16 u16SubOp, dm_in const yw_cfg_st *pstCfg,
                                      dm_io void *pvUser)
{
  yw_daemon_t *pstD = (yw_daemon_t *)pvUser;

  if ((NULL == pstD) || (NULL == pstCfg))
  {
    return;
  }
  if ((YW_SUBOP_SETTINGS_VOICE_ENABLED == u16SubOp) && (NULL != pstD->pstVoicePipe))
  {
    yw_voice_pipe_set_enabled(pstD->pstVoicePipe, pstCfg->bVoiceEnabled);
  }
  else if ((YW_SUBOP_SETTINGS_IDLE_MIN == u16SubOp) && (NULL != pstD->pstVoicePipe))
  {
    yw_voice_pipe_set_idle_min(pstD->pstVoicePipe, pstCfg->u16IdleUnloadMin);
  }
  else if ((YW_SUBOP_SETTINGS_MODEL_DIR == u16SubOp) && (NULL != pstD->pstManifest))
  {
    (void)yw_manifest_set_dir(pstD->pstManifest, pstCfg->acModelDir);
    if (NULL != pstD->pstAsr)
    {
      (void)yw_asr_svc_set_model_dir(pstD->pstAsr, pstCfg->acModelDir);
    }
  }
  else if ((YW_SUBOP_SETTINGS_VOICE_LANG == u16SubOp) && (NULL != pstD->pstAsr))
  {
    (void)yw_asr_svc_set_language(pstD->pstAsr, pstCfg->u8VoiceLang);
  }
  else if ((YW_SUBOP_SETTINGS_VOICE_MIC == u16SubOp) && (NULL != pstD->pstAudio))
  {
    (void)yw_audio_cap_set_device(pstD->pstAudio, pstCfg->acVoiceMicDevice);
  }
  else if ((YW_SUBOP_SETTINGS_ASR_MODEL == u16SubOp) && (NULL != pstD->pstAsr))
  {
    (void)yw_asr_svc_set_local_opt(pstD->pstAsr, pstCfg->acAsrModel, pstCfg->acAsrProvider,
                                   (uint32)pstCfg->u16AsrThreads);
  }
  return;
}

static void yw__daemon_on_ime_focus(dm_in uint64 u64SessionID, dm_in bool_t bGain,
                                    dm_in bool_t bSecure, dm_io void *pvUser)
{
  yw_daemon_t *pstD = (yw_daemon_t *)pvUser;

  (void)bGain;
  if ((NULL == pstD) || (NULL == pstD->pstVoicePipe))
  {
    return;
  }
  yw_voice_pipe_set_session_secure(pstD->pstVoicePipe, u64SessionID, bSecure);
  /* 仅切入密码框/安全输入（bSecure==DM_TRUE）时强停在途语音；
   * 普通失焦（点空白区或切往其他窗口）绝不杀录音管线，由前台完成跨窗体无缝续录与气泡移交。 */
  if (DM_TRUE == bSecure)
  {
    yw_voice_state_et eSt = yw_voice_pipe_state_get(pstD->pstVoicePipe);
    if ((YW_VST_REC == eSt) || (YW_VST_ASR == eSt))
    {
      (void)yw_voice_pipe_cancel(pstD->pstVoicePipe, 0u);
    }
  }
  return;
}

static void yw__daemon_on_voice_ev(dm_in const yw_voice_ev_st *pstEv, dm_io void *pvUser)
{
  yw_daemon_t *pstD = (yw_daemon_t *)pvUser;

  if ((NULL != pstD) && (NULL != pstD->pstScVoice))
  {
    yw_sc_voice_emit_ev(pstD->pstScVoice, pstEv);
  }
  return;
}

static void yw__daemon_query_ime_focus(dm_out uint64 *pu64FocusedSid,
                                       dm_out bool_t *pbFocusedSecure, dm_io void *pvUser)
{
  const yw_daemon_t *pstD = (const yw_daemon_t *)pvUser;

  yw_sc_ime_focused_state((NULL != pstD) ? pstD->pstScIme : NULL, pu64FocusedSid, pbFocusedSecure);
  return;
}

static void yw__daemon_on_upd_state(dm_in const yw_upd_info_st *pstInfo, dm_io void *pvUser)
{
  yw_daemon_t *pstD = (yw_daemon_t *)pvUser;

  if ((NULL != pstD) && (NULL != pstD->pstScCtrl))
  {
    yw_sc_ctrl_emit_updater_state(pstD->pstScCtrl, pstInfo);
  }
  return;
}

static void yw__daemon_on_upd_drain(dm_in int iExitCode, dm_in uint32 u32DrainMs,
                                    dm_io void *pvUser)
{
  yw_daemon_t *pstD = (yw_daemon_t *)pvUser;

  if (NULL != pstD)
  {
    yw_daemon_request_drain(pstD, iExitCode, u32DrainMs);
  }
  return;
}

static void yw__daemon_on_drain_timer(dm_io dm_timer_st *pstTimer);
static void yw__daemon_finish_drain(dm_io yw_daemon_t *pstD);

static void yw__daemon_on_p2_send_shutdown(dm_in yw_p2_slot_et eSlot, dm_in uint64 u64Token,
                                           dm_io void *pvUser)
{
  yw_daemon_t *pstD = (yw_daemon_t *)pvUser;

  if ((NULL != pstD) && (NULL != pstD->pstScP2))
  {
    yw_sc_p2_send_shutdown(pstD->pstScP2, eSlot, u64Token);
  }
  return;
}

static void yw__daemon_on_p2_state_changed(dm_in yw_p2_slot_et eSlot, dm_in yw_p2_state_et eState,
                                           dm_in int32 i32Err, dm_io void *pvUser)
{
  yw_daemon_t *pstD = (yw_daemon_t *)pvUser;

  if ((NULL != pstD) && (NULL != pstD->pstScP2))
  {
    yw_sc_p2_on_sup_state(pstD->pstScP2, eSlot, eState, i32Err);
  }
  return;
}

static void yw__daemon_on_p2_all_stopped(dm_io void *pvUser)
{
  yw_daemon_t *pstD = (yw_daemon_t *)pvUser;

  if ((NULL == pstD) || (0u == pstD->u8WaitingP2Stop) || (0u != pstD->u8DrainDone))
  {
    return;
  }
  pstD->u8WaitingP2Stop = 0u;
  if ((0u != pstD->u8TimerInited) && (!dm_is_closing((dm_handle_st *)&pstD->stDrainTimer)))
  {
    /* 1ms 异步切回主循环收尾，避免在 yw_p2_sup 回调栈内重入销毁 yw_p2_sup */
    (void)dm_timer_start(&pstD->stDrainTimer, yw__daemon_on_drain_timer, 1u, 0u);
    return;
  }
  yw__daemon_finish_drain(pstD);
  return;
}

static bool_t yw__daemon_has_active_p2(dm_in const yw_daemon_t *pstD)
{
  if ((NULL == pstD) || (NULL == pstD->pstP2Sup))
  {
    return DM_FALSE;
  }
  return yw_p2_sup_has_active(pstD->pstP2Sup);
}

static void yw__daemon_close_handles(dm_io yw_daemon_t *pstD)
{
  if ((0u != pstD->u8SigIntInited) && (!dm_is_closing((dm_handle_st *)&pstD->stSigInt)))
  {
    (void)dm_signal_stop(&pstD->stSigInt);
    dm_close((dm_handle_st *)&pstD->stSigInt, NULL);
  }
  if ((0u != pstD->u8SigTermInited) && (!dm_is_closing((dm_handle_st *)&pstD->stSigTerm)))
  {
    (void)dm_signal_stop(&pstD->stSigTerm);
    dm_close((dm_handle_st *)&pstD->stSigTerm, NULL);
  }
  if ((0u != pstD->u8TimerInited) && (!dm_is_closing((dm_handle_st *)&pstD->stDrainTimer)))
  {
    (void)dm_timer_stop(&pstD->stDrainTimer);
    dm_close((dm_handle_st *)&pstD->stDrainTimer, NULL);
  }
  return;
}

static void yw__daemon_teardown_scenarios(dm_io yw_daemon_t *pstD)
{
  if (NULL != pstD->pstScP2)
  {
    yw_sc_p2_destroy(pstD->pstScP2);
    pstD->pstScP2 = NULL;
  }
  if (NULL != pstD->pstP2Sup)
  {
    yw_p2_sup_destroy(pstD->pstP2Sup);
    pstD->pstP2Sup = NULL;
  }
  if (NULL != pstD->pstScVoice)
  {
    yw_sc_voice_destroy(pstD->pstScVoice);
    pstD->pstScVoice = NULL;
  }
  if (NULL != pstD->pstScCtrl)
  {
    yw_sc_ctrl_destroy(pstD->pstScCtrl);
    pstD->pstScCtrl = NULL;
  }
  if (NULL != pstD->pstScIme)
  {
    yw_sc_ime_destroy(pstD->pstScIme);
    pstD->pstScIme = NULL;
  }
  if (NULL != pstD->pstUpdater)
  {
    yw_updater_destroy(pstD->pstUpdater);
    pstD->pstUpdater = NULL;
  }
  if (NULL != pstD->pstVoicePipe)
  {
    yw_voice_pipe_destroy(pstD->pstVoicePipe);
    pstD->pstVoicePipe = NULL;
  }
  if (NULL != pstD->pstAsr)
  {
    yw_asr_svc_destroy(pstD->pstAsr);
    pstD->pstAsr = NULL;
  }
  if (NULL != pstD->pstAudio)
  {
    yw_audio_cap_destroy(pstD->pstAudio);
    pstD->pstAudio = NULL;
  }
  if (NULL != pstD->pstManifest)
  {
    yw_manifest_destroy(pstD->pstManifest);
    pstD->pstManifest = NULL;
  }
  if (NULL != pstD->pstHotword)
  {
    yw_hotword_destroy(pstD->pstHotword);
    pstD->pstHotword = NULL;
  }
  return;
}

static void yw__daemon_finish_drain(dm_io yw_daemon_t *pstD)
{
  if ((NULL == pstD) || (0u != pstD->u8DrainDone))
  {
    return;
  }
  pstD->u8DrainDone = 1u;
  /* 排空顺序：先停场景排空在途 IME 任务与刷盘 userdb -> 持久化配置 -> 关 link -> 关主循环句柄 */
  yw__daemon_teardown_scenarios(pstD);
  (void)yw_cfg_save(pstD->acCfgPath, &pstD->stCfg);
  (void)yw_dict_meta_save(pstD->acDictMetaPath, &pstD->stDictMeta);
  if (0u != pstD->u8LinkReady)
  {
    dm_link_fini();
    pstD->u8LinkReady = 0u;
  }
  yw__daemon_close_handles(pstD);
  DM_LOG_INFO("yiwei_d drain complete (exit_code=%d, budget_ms=%u)", pstD->iExitCode,
              pstD->u32DrainMs);
  return;
}

static void yw__daemon_on_drain_timer(dm_io dm_timer_st *pstTimer)
{
  yw_daemon_t *pstD = (yw_daemon_t *)pstTimer->data;
  yw__daemon_finish_drain(pstD);
  return;
}

static void yw__daemon_on_signal(dm_io dm_signal_st *pstSig, dm_in int iSignum)
{
  yw_daemon_t *pstD = (yw_daemon_t *)pstSig->data;
  DM_LOG_INFO("yiwei_d received signal %d, starting graceful drain", iSignum);
  yw_daemon_request_drain(pstD, 0, YW_DAEMON_DRAIN_DEFAULT_MS);
  return;
}

static int yw__daemon_resolve_paths(dm_io yw_daemon_t *pstD, dm_in const yw_daemon_opt_st *pstOpt)
{
  int iRc = DM_SUCCESS;
  int iWritten = 0;

  if ((NULL != pstOpt) && (NULL != pstOpt->pcDataDir) && ('\0' != pstOpt->pcDataDir[0]))
  {
    iWritten = snprintf(pstD->acDataDir, sizeof(pstD->acDataDir), "%s", pstOpt->pcDataDir);
    if ((iWritten < 0) || ((size_t)iWritten >= sizeof(pstD->acDataDir)))
    {
      return DM_RANGE;
    }
  }
  else
  {
    iRc = yw_plat_user_data_dir(pstD->acDataDir, sizeof(pstD->acDataDir));
    if (DM_SUCCESS != iRc)
    {
      return iRc;
    }
  }

  iWritten = snprintf(pstD->acCfgPath, sizeof(pstD->acCfgPath), "%s/config.json", pstD->acDataDir);
  if ((iWritten < 0) || ((size_t)iWritten >= sizeof(pstD->acCfgPath)))
  {
    return DM_RANGE;
  }
  iWritten = snprintf(pstD->acDictMetaPath, sizeof(pstD->acDictMetaPath), "%s/dict_meta.json",
                      pstD->acDataDir);
  if ((iWritten < 0) || ((size_t)iWritten >= sizeof(pstD->acDictMetaPath)))
  {
    return DM_RANGE;
  }
  iWritten =
      snprintf(pstD->acRimeUserDir, sizeof(pstD->acRimeUserDir), "%s/rime_user", pstD->acDataDir);
  if ((iWritten < 0) || ((size_t)iWritten >= sizeof(pstD->acRimeUserDir)))
  {
    return DM_RANGE;
  }
  iWritten = snprintf(pstD->acHotwordPath, sizeof(pstD->acHotwordPath), "%s/hotwords.json",
                      pstD->acDataDir);
  if ((iWritten < 0) || ((size_t)iWritten >= sizeof(pstD->acHotwordPath)))
  {
    return DM_RANGE;
  }
  iWritten = snprintf(pstD->acAsrRemotePath, sizeof(pstD->acAsrRemotePath), "%s/asr_remote.json",
                      pstD->acDataDir);
  if ((iWritten < 0) || ((size_t)iWritten >= sizeof(pstD->acAsrRemotePath)))
  {
    return DM_RANGE;
  }
  iWritten = snprintf(pstD->acRunDir, sizeof(pstD->acRunDir), "%s/run", pstD->acDataDir);
  if ((iWritten < 0) || ((size_t)iWritten >= sizeof(pstD->acRunDir)))
  {
    return DM_RANGE;
  }
  iWritten = snprintf(pstD->acUpdateDir, sizeof(pstD->acUpdateDir), "%s/updates", pstD->acDataDir);
  if ((iWritten < 0) || ((size_t)iWritten >= sizeof(pstD->acUpdateDir)))
  {
    return DM_RANGE;
  }

  if ((NULL != pstOpt) && (NULL != pstOpt->pcLockPath) && ('\0' != pstOpt->pcLockPath[0]))
  {
    iWritten = snprintf(pstD->acLockPath, sizeof(pstD->acLockPath), "%s", pstOpt->pcLockPath);
  }
  else
  {
    iWritten =
        snprintf(pstD->acLockPath, sizeof(pstD->acLockPath), "%s/yiwei.lock", pstD->acDataDir);
  }
  if ((iWritten < 0) || ((size_t)iWritten >= sizeof(pstD->acLockPath)))
  {
    return DM_RANGE;
  }

  if ((NULL != pstOpt) && (NULL != pstOpt->pcIpcPath) && ('\0' != pstOpt->pcIpcPath[0]))
  {
    iWritten = snprintf(pstD->acIpcPath, sizeof(pstD->acIpcPath), "%s", pstOpt->pcIpcPath);
    if ((iWritten < 0) || ((size_t)iWritten >= sizeof(pstD->acIpcPath)))
    {
      return DM_RANGE;
    }
  }
  else
  {
    iRc = yw_plat_ipc_endpoint(pstD->acDataDir, pstD->acIpcPath, sizeof(pstD->acIpcPath));
    if (DM_SUCCESS != iRc)
    {
      return iRc;
    }
  }

  yw__daemon_probe_rime_shared(pstOpt, pstD->acDataDir, pstD->acRimeSharedDir,
                               sizeof(pstD->acRimeSharedDir));
  return DM_SUCCESS;
}

static int yw__daemon_setup_ipc(dm_io yw_daemon_t *pstD, dm_in bool_t bAppContainer)
{
  dm_link_ipc_opts_st stIpcOpts;
  int iRc = DM_SUCCESS;

  iRc = dm_link_init();
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  pstD->u8LinkReady = 1u;

  memset(&stIpcOpts, 0, sizeof(stIpcOpts));
  if ((DM_TRUE == bAppContainer) && (DM_TRUE == yw_plat_is_windows()))
  {
    stIpcOpts.eAcl = DM_IPC_ACL_APPCONTAINER;
    stIpcOpts.u32UnixMode = 0u;
    stIpcOpts.bRejectRemote = 1u;
  }
  else
  {
    stIpcOpts.eAcl = DM_IPC_ACL_OWNER_ONLY;
    stIpcOpts.u32UnixMode = 0600u;
    stIpcOpts.bRejectRemote = (DM_TRUE == yw_plat_is_windows()) ? 1u : 0u;
  }
  iRc = dm_link_ipc_config_set(&stIpcOpts);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  dm_link_conn_cb_set(yw__daemon_on_conn_ev, pstD);
  return dm_link_listen(DM_LINK_PROTO_IPC, pstD->acIpcPath, 0u);
}

static int yw__daemon_setup_w2_services(dm_io yw_daemon_t *pstD, dm_in bool_t bStartUpdSched)
{
  yw_voice_pipe_opt_st stVpOpt;
  yw_upd_opt_st stUpdOpt;
  int iRc = DM_SUCCESS;

  iRc = yw_hotword_create(pstD->acHotwordPath, &pstD->pstHotword);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  iRc = yw_manifest_create(pstD->stCfg.acModelDir, &pstD->pstManifest);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  iRc = yw_audio_cap_create(&pstD->pstAudio);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  iRc = yw_asr_svc_create(pstD->pstManifest, &pstD->pstAsr);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  (void)yw_audio_cap_set_device(pstD->pstAudio, pstD->stCfg.acVoiceMicDevice);
  (void)yw_asr_svc_set_model_dir(pstD->pstAsr, pstD->stCfg.acModelDir);
  (void)yw_asr_svc_set_local_opt(pstD->pstAsr, pstD->stCfg.acAsrModel, pstD->stCfg.acAsrProvider,
                                 (uint32)pstD->stCfg.u16AsrThreads);
  (void)yw_asr_svc_set_remote_cfg_path(pstD->pstAsr, pstD->acAsrRemotePath);
  (void)yw_asr_svc_set_language(pstD->pstAsr, pstD->stCfg.u8VoiceLang);

  memset(&stVpOpt, 0, sizeof(stVpOpt));
  stVpOpt.pstAudio = pstD->pstAudio;
  stVpOpt.pstAsr = pstD->pstAsr;
  stVpOpt.pstHotword = pstD->pstHotword;
  stVpOpt.bVoiceEnabled = pstD->stCfg.bVoiceEnabled;
  stVpOpt.u16IdleUnloadMin = pstD->stCfg.u16IdleUnloadMin;
  stVpOpt.pfOnEv = yw__daemon_on_voice_ev;
  stVpOpt.pvUser = pstD;
  iRc = yw_voice_pipe_create(&stVpOpt, &pstD->pstVoicePipe);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }

  memset(&stUpdOpt, 0, sizeof(stUpdOpt));
  stUpdOpt.pcLocalVer = YW_DAEMON_VERSION;
  stUpdOpt.pcRepoSlug = "dm-mdz/yiwei";
  stUpdOpt.pcUpdateDir = pstD->acUpdateDir;
  stUpdOpt.pfOnState = yw__daemon_on_upd_state;
  stUpdOpt.pfOnDrain = yw__daemon_on_upd_drain;
  stUpdOpt.pvUser = pstD;
  iRc = yw_updater_create(&stUpdOpt, &pstD->pstUpdater);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  if (DM_TRUE == bStartUpdSched)
  {
    (void)yw_updater_start_schedule(pstD->pstUpdater);
  }
  return DM_SUCCESS;
}

static int yw__daemon_setup_scenarios(dm_io yw_daemon_t *pstD)
{
  yw_sc_ctrl_opt_st stCtrlOpt;
  yw_sc_ime_opt_st stImeOpt;
  yw_sc_voice_opt_st stVoiceOpt;
  int iRc = DM_SUCCESS;

  memset(&stCtrlOpt, 0, sizeof(stCtrlOpt));
  stCtrlOpt.pcCfgPath = pstD->acCfgPath;
  stCtrlOpt.pcDictMetaPath = pstD->acDictMetaPath;
  stCtrlOpt.pstCfg = &pstD->stCfg;
  stCtrlOpt.pstDictMeta = &pstD->stDictMeta;
  stCtrlOpt.pstHotword = pstD->pstHotword;
  stCtrlOpt.pfOnDictChanged = yw__daemon_on_dict_changed;
  stCtrlOpt.pvDictUser = pstD;
  stCtrlOpt.pfOnCfgChanged = yw__daemon_on_cfg_changed;
  stCtrlOpt.pvCfgUser = pstD;
  stCtrlOpt.pstManifest = pstD->pstManifest;
  stCtrlOpt.pstAsr = pstD->pstAsr;
  stCtrlOpt.pstUpdater = pstD->pstUpdater;

  iRc = yw_sc_ctrl_create(&stCtrlOpt, &pstD->pstScCtrl);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }

  if (DM_TRUE == yw__daemon_has_schema(pstD->acRimeSharedDir))
  {
    memset(&stImeOpt, 0, sizeof(stImeOpt));
    stImeOpt.pcRimeSharedDir = pstD->acRimeSharedDir;
    stImeOpt.pcRimeUserDir = pstD->acRimeUserDir;
    stImeOpt.pcSchemaID = pstD->stDictMeta.acSchemaID;
    stImeOpt.pstCfg = &pstD->stCfg;
    stImeOpt.pstDictMeta = &pstD->stDictMeta;
    stImeOpt.pstImeState = pstD->pstImeState;
    stImeOpt.pfOnFocus = yw__daemon_on_ime_focus;
    stImeOpt.pfOnKey = NULL;
    stImeOpt.pvVoiceUser = pstD;
    iRc = yw_sc_ime_create(&stImeOpt, &pstD->pstScIme);
    if (DM_SUCCESS != iRc)
    {
      return iRc;
    }
  }
  else
  {
    DM_LOG_WARN("rime schema not found (shared_dir=%s, data_dir=%s); IME scenario disabled",
                ('\0' != pstD->acRimeSharedDir[0]) ? pstD->acRimeSharedDir : "(empty)",
                pstD->acDataDir);
  }

  memset(&stVoiceOpt, 0, sizeof(stVoiceOpt));
  stVoiceOpt.pstPipe = pstD->pstVoicePipe;
  stVoiceOpt.pfQueryFocus = yw__daemon_query_ime_focus;
  stVoiceOpt.pvFocusUser = pstD;
  iRc = yw_sc_voice_create(&stVoiceOpt, &pstD->pstScVoice);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }

  if (0u == pstD->u8DisableP2)
  {
    yw_p2_sup_ops_st stSupOps;
    yw_sc_p2_opt_st stP2Opt;

    memset(&stSupOps, 0, sizeof(stSupOps));
    stSupOps.pfOnSendShutdown = yw__daemon_on_p2_send_shutdown;
    stSupOps.pfOnStateChanged = yw__daemon_on_p2_state_changed;
    stSupOps.pfOnAllStopped = yw__daemon_on_p2_all_stopped;
    stSupOps.pvUser = pstD;
    iRc = yw_p2_sup_create(pstD->acIpcPath, &stSupOps, &pstD->pstP2Sup);
    if (DM_SUCCESS != iRc)
    {
      return iRc;
    }

    memset(&stP2Opt, 0, sizeof(stP2Opt));
    stP2Opt.pcCfgPath = pstD->acCfgPath;
    stP2Opt.pcRunDir = pstD->acRunDir;
    stP2Opt.pstCfg = &pstD->stCfg;
    stP2Opt.pstSup = pstD->pstP2Sup;
    iRc = yw_sc_p2_create(&stP2Opt, &pstD->pstScP2);
    if (DM_SUCCESS == iRc)
    {
      yw__daemon_configure_p2_slots(pstD);
      if (DM_TRUE == pstD->stCfg.bSysCapsNoDelay)
      {
        (void)yw_plat_proc_set_caps_no_delay(DM_TRUE);
      }
      if (DM_TRUE == pstD->stCfg.bShareEnabled)
      {
        (void)yw_p2_sup_ensure(pstD->pstP2Sup, YW_P2_SLOT_SHARE, NULL, NULL);
      }
    }
  }
  return iRc;
}

static int yw__daemon_setup_signals(dm_io yw_daemon_t *pstD, dm_in bool_t bInstall)
{
  int iRc = dm_timer_init(dm_default_loop(), &pstD->stDrainTimer);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  pstD->stDrainTimer.data = pstD;
  pstD->u8TimerInited = 1u;

  if (DM_TRUE != bInstall)
  {
    return DM_SUCCESS;
  }
  iRc = dm_signal_init(dm_default_loop(), &pstD->stSigInt);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  pstD->stSigInt.data = pstD;
  pstD->u8SigIntInited = 1u;
  (void)dm_signal_start(&pstD->stSigInt, yw__daemon_on_signal, SIGINT);

  iRc = dm_signal_init(dm_default_loop(), &pstD->stSigTerm);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  pstD->stSigTerm.data = pstD;
  pstD->u8SigTermInited = 1u;
  (void)dm_signal_start(&pstD->stSigTerm, yw__daemon_on_signal, SIGTERM);
  return DM_SUCCESS;
}

int yw_daemon_start(dm_in const yw_daemon_opt_st *pstOpt, dm_out yw_daemon_t **ppstOut)
{
  yw_daemon_t *pstD = NULL;
  char acModelDir[YW__DAEMON_PATH_MAX + 16u];
  char acLockInfo[64];
  bool_t bSignals = (NULL != pstOpt) ? pstOpt->bInstallSignals : DM_TRUE;
  bool_t bAppAcl = (NULL != pstOpt) ? pstOpt->bUseAppContainerAcl : yw_plat_is_windows();
  bool_t bUpdSched = (NULL != pstOpt) ? pstOpt->bStartUpdaterSchedule : DM_FALSE;
  int iRc = DM_SUCCESS;

  if (NULL == ppstOut)
  {
    return DM_INVALID;
  }
  *ppstOut = NULL;
  dm_mem_tag_init();
  yw__daemon_register_mem_tags();

  pstD = (yw_daemon_t *)dm_malloc_tag(sizeof(yw_daemon_t), YW_MEM_TAG_DAEMON);
  if (NULL == pstD)
  {
    return DM_ALLOC;
  }
  memset(pstD, 0, sizeof(*pstD));
  pstD->u8DisableP2 = ((NULL != pstOpt) && (DM_TRUE == pstOpt->bDisableP2)) ? 1u : 0u;

  iRc = yw__daemon_resolve_paths(pstD, pstOpt);
  if (DM_SUCCESS != iRc)
  {
    goto cleanup;
  }
  iRc = dm_fs_mkdir_p(pstD->acDataDir, YW__DAEMON_DIR_MODE);
  if (DM_SUCCESS != iRc)
  {
    goto cleanup;
  }

  /* 抢占单实例排他锁（绝不 unlink 锁文件） */
  iRc = dm_flock_open(pstD->acLockPath, &pstD->pstLock);
  if (DM_SUCCESS != iRc)
  {
    goto cleanup;
  }
  iRc = dm_flock_try_lock(pstD->pstLock, DM_FLOCK_EXCLUSIVE);
  if (DM_SUCCESS != iRc)
  {
    goto cleanup;
  }
  (void)snprintf(acLockInfo, sizeof(acLockInfo), "pid %d\n", (int)dm_os_getpid());
  (void)dm_flock_write_info(pstD->pstLock, acLockInfo);

  (void)snprintf(acModelDir, sizeof(acModelDir), "%s/models", pstD->acDataDir);
  iRc = yw_cfg_load(pstD->acCfgPath, acModelDir, &pstD->stCfg);
  if (DM_SUCCESS != iRc)
  {
    goto cleanup;
  }
  yw__daemon_probe_bundled_models(pstD);
  iRc = yw_dict_meta_load(pstD->acDictMetaPath, &pstD->stDictMeta);
  if (DM_SUCCESS != iRc)
  {
    goto cleanup;
  }
  iRc = yw_ime_state_create((yw_lang_et)pstD->stCfg.u8InitLang, &pstD->pstImeState);
  if (DM_SUCCESS != iRc)
  {
    goto cleanup;
  }
  iRc = yw__daemon_setup_w2_services(pstD, bUpdSched);
  if (DM_SUCCESS != iRc)
  {
    goto cleanup;
  }

  iRc = yw__daemon_setup_ipc(pstD, bAppAcl);
  if (DM_SUCCESS != iRc)
  {
    goto cleanup;
  }
  iRc = yw__daemon_setup_scenarios(pstD);
  if (DM_SUCCESS != iRc)
  {
    goto cleanup;
  }
  iRc = yw__daemon_setup_signals(pstD, bSignals);
  if (DM_SUCCESS != iRc)
  {
    goto cleanup;
  }

  DM_LOG_INFO("yiwei_d %s listening on ipc=%s", YW_DAEMON_VERSION, pstD->acIpcPath);
  *ppstOut = pstD;
  return DM_SUCCESS;

cleanup:
  yw_daemon_destroy(pstD);
  return iRc;
}

int yw_daemon_snapshot(dm_in const yw_daemon_opt_st *pstOpt)
{
  char acDataDir[YW__DAEMON_PATH_MAX];
  char acSharedDir[YW__DAEMON_PATH_MAX];
  char acUserDir[YW__DAEMON_PATH_MAX + 32u];
  char acFreqDict[YW__DAEMON_PATH_MAX + 64u];
  char acLine[512];
  yw_rime_opt_st stROpt;
  yw_cand_pipe_opt_st stPOpt;
  yw_rime_svc_t *pstRime = NULL;
  yw_fix_ctx_t *pstFix = NULL;
  yw_rerank_ctx_t *pstRerank = NULL;
  yw_cand_pipe_t *pstPipe = NULL;
  yw_cand_page_st stPage;
  const char *pcKeys = "nihao ";
  int iRc = DM_SUCCESS;

  dm_mem_tag_init();
  yw__daemon_register_mem_tags();
  acDataDir[0] = '\0';
  if ((NULL != pstOpt) && (NULL != pstOpt->pcDataDir) && ('\0' != pstOpt->pcDataDir[0]))
  {
    (void)snprintf(acDataDir, sizeof(acDataDir), "%s", pstOpt->pcDataDir);
  }
  else if (DM_SUCCESS != yw_plat_user_data_dir(acDataDir, sizeof(acDataDir)))
  {
    return DM_IO;
  }

  yw__daemon_probe_rime_shared(pstOpt, acDataDir, acSharedDir, sizeof(acSharedDir));
  if (DM_FALSE == yw__daemon_has_schema(acSharedDir))
  {
    (void)fputs("yiwei_d snapshot FAIL: rime data dir not found\n", stderr);
    return DM_NOT_FOUND;
  }
  (void)snprintf(acUserDir, sizeof(acUserDir), "%s/rime_snapshot", acDataDir);
  (void)snprintf(acFreqDict, sizeof(acFreqDict), "%s/yiwei.dict.yaml", acSharedDir);

  memset(&stROpt, 0, sizeof(stROpt));
  stROpt.pcSharedDataDir = acSharedDir;
  stROpt.pcUserDataDir = acUserDir;
  stROpt.pcSchemaID = "yiwei";
  iRc = yw_rime_svc_open(&stROpt, &pstRime);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  iRc = yw_fix_create(acFreqDict, &pstFix);
  if (DM_SUCCESS != iRc)
  {
    (void)snprintf(acFreqDict, sizeof(acFreqDict), "%s/pinyin_simp.dict.yaml", acSharedDir);
    iRc = yw_fix_create(acFreqDict, &pstFix);
  }
  if (DM_SUCCESS == iRc)
  {
    iRc = yw_rerank_create(acFreqDict, &pstRerank);
  }
  if (DM_SUCCESS == iRc)
  {
    memset(&stPOpt, 0, sizeof(stPOpt));
    stPOpt.pstRime = pstRime;
    stPOpt.pstFix = pstFix;
    stPOpt.pstRerank = pstRerank;
    stPOpt.eDictKind = YW_DICT_COMPACT;
    iRc = yw_cand_pipe_create(&stPOpt, &pstPipe);
  }
  if (DM_SUCCESS == iRc)
  {
    memset(&stPage, 0, sizeof(stPage));
    for (; '\0' != *pcKeys; pcKeys++)
    {
      iRc = yw_cand_pipe_on_key(pstPipe, (uint32)(uint8)*pcKeys, 0u, &stPage);
      if (DM_SUCCESS != iRc)
      {
        break;
      }
    }
    if ((DM_SUCCESS == iRc) && (0 != strcmp(stPage.acCommit, "你好")))
    {
      iRc = DM_FAILD;
    }
  }

  yw_cand_pipe_destroy(pstPipe);
  yw_rerank_destroy(pstRerank);
  yw_fix_destroy(pstFix);
  yw_rime_svc_close(pstRime);

  if (DM_SUCCESS == iRc)
  {
    (void)snprintf(acLine, sizeof(acLine),
                   "yiwei_d %s snapshot OK (schema=yiwei dict=compact commit=%s)\n",
                   YW_DAEMON_VERSION, stPage.acCommit);
    (void)fputs(acLine, stderr);
  }
  return iRc;
}

int yw_daemon_run(dm_io yw_daemon_t *pstDaemon)
{
  if (NULL == pstDaemon)
  {
    return 1;
  }
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  return pstDaemon->iExitCode;
}

void yw_daemon_request_drain(dm_io yw_daemon_t *pstDaemon, dm_in int iExitCode,
                             dm_in uint32 u32DrainMs)
{
  uint64 u64DelayMs = 1u;

  if ((NULL == pstDaemon) || (0u != pstDaemon->u8Draining))
  {
    return;
  }
  pstDaemon->u8Draining = 1u;
  pstDaemon->iExitCode = iExitCode;
  pstDaemon->u32DrainMs = (0u == u32DrainMs) ? YW_DAEMON_DRAIN_DEFAULT_MS : u32DrainMs;
  if (NULL != pstDaemon->pstScIme)
  {
    (void)yw_sc_ime_request_sync(pstDaemon->pstScIme);
  }
  /* 存在运行中或启停中的 P2 子进程：先经 yw_p2_sup_stop_all 优雅停机，严禁 5ms 提前销毁 dm_link */
  if (DM_TRUE == yw__daemon_has_active_p2(pstDaemon))
  {
    uint64 u64GuardMs = (uint64)pstDaemon->u32DrainMs;
    if (u64GuardMs < (uint64)(YW_P2_STOP_TIMEOUT_MS + 500u))
    {
      u64GuardMs = (uint64)(YW_P2_STOP_TIMEOUT_MS + 500u);
    }
    pstDaemon->u8WaitingP2Stop = 1u;
    if ((0u != pstDaemon->u8TimerInited) &&
        (!dm_is_closing((dm_handle_st *)&pstDaemon->stDrainTimer)))
    {
      (void)dm_timer_start(&pstDaemon->stDrainTimer, yw__daemon_on_drain_timer, u64GuardMs, 0u);
    }
    yw_p2_sup_stop_all(pstDaemon->pstP2Sup);
    return;
  }
  if ((0u != pstDaemon->u8TimerInited) &&
      (!dm_is_closing((dm_handle_st *)&pstDaemon->stDrainTimer)))
  {
    /* 无 P2 活跃子进程时沿用既有短窗排空，确保在途异步回包回流 */
    u64DelayMs = (pstDaemon->u32DrainMs < 5u) ? (uint64)pstDaemon->u32DrainMs : 5u;
    (void)dm_timer_start(&pstDaemon->stDrainTimer, yw__daemon_on_drain_timer, u64DelayMs, 0u);
    return;
  }
  yw__daemon_finish_drain(pstDaemon);
  return;
}

void yw_daemon_destroy(dm_io yw_daemon_t *pstDaemon)
{
  if (NULL == pstDaemon)
  {
    return;
  }
  if (0u == pstDaemon->u8DrainDone)
  {
    yw__daemon_teardown_scenarios(pstDaemon);
    if (0u != pstDaemon->u8LinkReady)
    {
      dm_link_fini();
      pstDaemon->u8LinkReady = 0u;
    }
    yw__daemon_close_handles(pstDaemon);
    (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
    pstDaemon->u8DrainDone = 1u;
  }
  if (NULL != pstDaemon->pstImeState)
  {
    yw_ime_state_destroy(pstDaemon->pstImeState);
    pstDaemon->pstImeState = NULL;
  }
  if (NULL != pstDaemon->pstLock)
  {
    dm_flock_close(pstDaemon->pstLock);
    pstDaemon->pstLock = NULL;
  }
  yw_cfg_wipe(&pstDaemon->stCfg);
  dm_free_tag(pstDaemon);
  return;
}

const char *yw_daemon_ipc_path(dm_in const yw_daemon_t *pstDaemon)
{
  if (NULL == pstDaemon)
  {
    return NULL;
  }
  return pstDaemon->acIpcPath;
}

yw_voice_pipe_t *yw_daemon_voice_pipe(dm_io yw_daemon_t *pstDaemon)
{
  return (NULL != pstDaemon) ? pstDaemon->pstVoicePipe : NULL;
}

yw_updater_t *yw_daemon_updater(dm_io yw_daemon_t *pstDaemon)
{
  return (NULL != pstDaemon) ? pstDaemon->pstUpdater : NULL;
}

yw_audio_cap_t *yw_daemon_audio_cap(dm_io yw_daemon_t *pstDaemon)
{
  return (NULL != pstDaemon) ? pstDaemon->pstAudio : NULL;
}

yw_p2_sup_t *yw_daemon_p2_sup(dm_io yw_daemon_t *pstDaemon)
{
  return (NULL != pstDaemon) ? pstDaemon->pstP2Sup : NULL;
}

uint32 yw_daemon_p2_inflight(dm_in const yw_daemon_t *pstDaemon)
{
  return ((NULL != pstDaemon) && (NULL != pstDaemon->pstScP2))
             ? yw_sc_p2_inflight_count(pstDaemon->pstScP2)
             : 0u;
}

void yw_daemon_on_conn_close(dm_io yw_daemon_t *pstDaemon, dm_in uint64 u64ConnID)
{
  if (NULL == pstDaemon)
  {
    return;
  }
  if (NULL != pstDaemon->pstScIme)
  {
    yw_sc_ime_on_conn_close(pstDaemon->pstScIme, u64ConnID);
  }
  if (NULL != pstDaemon->pstScP2)
  {
    yw_sc_p2_on_conn_close(pstDaemon->pstScP2, u64ConnID);
  }
  if (NULL != pstDaemon->pstP2Sup)
  {
    yw_p2_sup_on_disconnect(pstDaemon->pstP2Sup, u64ConnID);
  }
  return;
}
