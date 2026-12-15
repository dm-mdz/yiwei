/**
 ******************************************************************************
 * @file    yw_asr_svc.c
 * @brief   单模型 Qwen3-ASR-0.6B-int8 推理引擎、--voice-worker 5 分钟热池与热词上限实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.svc.asr"
#include "yw_asr_internal.h"
#include "yw_asr_remote.h"
#include "../plat/yw_plat_proc.h"
#include "../proto/yw_err.h"
#include "yw_cfg.h"
#include <dm.h>
#include <dm/log.h>
#include <dm/mem.h>

#include <stdio.h>  /* snprintf */
#include <string.h> /* memcpy / memset / strlen */

#define YW__ASR_Q_CAP 16u
#define YW__ASR_OUT_CAP 32u
#define YW__ASR_MODEL_ID_CAP 64u

typedef enum yw__asr_op
{
  YW__ASR_OP_PREWARM = 1,
  YW__ASR_OP_TRANSCRIBE = 2,
  YW__ASR_OP_UNLOAD = 3,
  YW__ASR_OP_DELETE_MODEL = 4,
  YW__ASR_OP_STREAM_FEED = 5,
  YW__ASR_OP_STREAM_RESET = 6
} yw__asr_op_et;

typedef struct yw__asr_task
{
  uint64 u64UtterID;
  yw_pcm_buf_st *pstOwnedPcm;
  char *pcHotwords;
  yw_asr_done_cb pfOnDone;
  void *pvUser;
  yw__asr_op_et eKind;
  bool_t bPartial;
  bool_t bStreamFinal;
  char acModelID[YW__ASR_MODEL_ID_CAP];
} yw__asr_task_st;

typedef struct yw__asr_done
{
  uint64 u64UtterID;
  int iErr;
  char acText[YW_ASR_TEXT_MAX];
  yw_asr_done_cb pfOnDone;
  void *pvUser;
} yw__asr_done_st;

struct yw_asr_svc
{
  yw_manifest_t *pstManifest;
  yw_asr_backend_st stBackend;
  void *pvEngine;
  yw_plat_pipe_proc_t *pstWorkerProc;
  int64 i64WorkerPid;
  uint8 u8Loaded;
  uint8 u8VoiceLang;
  char acModelDir[YW__ASR_PATH_CAP];
  char acLocalModel[64];
  char acAsrProvider[32];
  uint32 u32AsrThreads;
  char acWorkerExe[YW__ASR_PATH_CAP];
  char acRemoteCfgPath[YW__ASR_PATH_CAP];
  uint8 u8RemotePathDirty;
  dm_mutex_t stCfgLock;
  yw_asr_remote_cache_st stRemoteCache;

  dm_thread_t stWorker;
  dm_thread_t stPartialWorker;
  dm_mutex_t stLock;
  dm_cond_t stCond;
  dm_cond_t stPartialCond;
  dm_async_st *pstDoneAsync;

  yw__asr_task_st astInQ[YW__ASR_Q_CAP];
  uint32 u32InHead;
  uint32 u32InTail;
  uint32 u32InCnt;

  yw__asr_task_st stPartialPending;
  uint8 u8HasPartialPending;
  uint64 u64FinalGen;

  yw__asr_done_st astOutQ[YW__ASR_OUT_CAP];
  uint32 u32OutHead;
  uint32 u32OutTail;
  uint32 u32OutCnt;

  const void *pvActiveUser;
  uint8 u8ActiveDetached;
  const void *pvPartialActiveUser;
  uint8 u8PartialActiveDetached;
  uint8 u8Stop;
};

/* ==================== 父进程侧 --voice-worker 热池通讯与管理 ==================== */

static void yw__asr_on_async_close(dm_io dm_handle_st *pstHandle)
{
  dm_free_tag(pstHandle);
  return;
}

static int yw__asr_worker_rpc(dm_io yw_plat_pipe_proc_t *pstProc, dm_in uint32 u32Op,
                              dm_in uint32 u32Flags, dm_in const char *pcHw,
                              dm_in const yw_pcm_buf_st *pstPcm, dm_out int *piErrOut,
                              dm_out char *pcTextOut, dm_in size_t uTextCap)
{
  uint8 au8Req[YW__ASR_VW_REQ_HDR_LEN];
  uint8 au8Resp[YW__ASR_VW_RESP_HDR_LEN];
  uint32 u32HwLen = (NULL != pcHw) ? (uint32)strlen(pcHw) : 0u;
  uint32 u32Samples = (NULL != pstPcm) ? (uint32)pstPcm->uSampleCount : 0u;
  uint32 u32Magic = 0u;
  uint32 u32TextLen = 0u;

  *piErrOut = DM_IO;
  if ((NULL != pcTextOut) && (uTextCap > 0u))
  {
    pcTextOut[0] = '\0';
  }
  yw__asr_put_u32(au8Req, YW__ASR_VW_MAGIC);
  yw__asr_put_u32(au8Req + 4u, u32Op);
  yw__asr_put_u32(au8Req + 8u, u32Flags);
  yw__asr_put_u32(au8Req + 12u, u32HwLen);
  yw__asr_put_u32(au8Req + 16u, u32Samples);
  if (DM_SUCCESS != yw_plat_pipe_proc_write(pstProc, au8Req, sizeof(au8Req)))
  {
    return DM_IO;
  }
  if ((u32HwLen > 0u) && (DM_SUCCESS != yw_plat_pipe_proc_write(pstProc, pcHw, (size_t)u32HwLen)))
  {
    return DM_IO;
  }
  if ((u32Samples > 0u) &&
      (DM_SUCCESS !=
       yw_plat_pipe_proc_write(pstProc, pstPcm->pi16Samples, (size_t)u32Samples * sizeof(int16))))
  {
    return DM_IO;
  }
  if (DM_SUCCESS != yw_plat_pipe_proc_read(pstProc, au8Resp, sizeof(au8Resp)))
  {
    return DM_IO;
  }
  u32Magic = yw__asr_get_u32(au8Resp);
  *piErrOut = (int)(int32)yw__asr_get_u32(au8Resp + 4u);
  u32TextLen = yw__asr_get_u32(au8Resp + 8u);
  if ((YW__ASR_VW_MAGIC != u32Magic) || (u32TextLen >= YW__ASR_VW_MAX_TEXT_BYTES))
  {
    return DM_IO;
  }
  if (u32TextLen > 0u)
  {
    if ((NULL != pcTextOut) && ((size_t)u32TextLen < uTextCap))
    {
      if (DM_SUCCESS != yw_plat_pipe_proc_read(pstProc, pcTextOut, (size_t)u32TextLen))
      {
        return DM_IO;
      }
      pcTextOut[u32TextLen] = '\0';
    }
    else
    {
      char *pcSink = (char *)dm_malloc_tag((size_t)u32TextLen, YW_MEM_TAG_ASR);
      if ((NULL == pcSink) ||
          (DM_SUCCESS != yw_plat_pipe_proc_read(pstProc, pcSink, (size_t)u32TextLen)))
      {
        dm_free_tag(pcSink);
        return DM_IO;
      }
      dm_free_tag(pcSink);
    }
  }
  return DM_SUCCESS;
}

static void yw__asr_stop_worker_proc(dm_io yw_asr_svc_t *pstSvc)
{
  yw_plat_pipe_proc_t *pstProc = NULL;

  dm_mutex_lock(&pstSvc->stLock);
  pstProc = pstSvc->pstWorkerProc;
  pstSvc->pstWorkerProc = NULL;
  pstSvc->i64WorkerPid = 0;
  pstSvc->u8Loaded = 0u;
  dm_mutex_unlock(&pstSvc->stLock);

  if (NULL != pstProc)
  {
    int iDummyErr = DM_SUCCESS;
    (void)yw__asr_worker_rpc(pstProc, YW__ASR_VW_OP_SHUTDOWN, 0u, NULL, NULL, &iDummyErr, NULL, 0u);
    yw_plat_pipe_proc_destroy(pstProc);
  }
  return;
}

static int yw__asr_ensure_worker_proc(dm_io yw_asr_svc_t *pstSvc)
{
  char acModelDir[YW__ASR_PATH_CAP];
  char acResolvedDir[YW__ASR_PATH_CAP];
  char acExe[YW__ASR_PATH_CAP];
  char acLocalModel[64];
  char acProvider[32];
  char acThreads[16];
  const char *apcArgv[12];
  uint32 u32Argc = 0u;
  uint32 u32Threads = 0u;
  uint8 u8VoiceLang = 0u;
  yw_asr_local_model_et eKind = YW_ASR_LOCAL_NONE;
  yw_plat_proc_opt_st stOpt;
  yw_plat_pipe_proc_t *pstProc = NULL;
  bool_t bAlive = DM_FALSE;
  int64 i64Pid = 0;
  int iRc = DM_SUCCESS;
  int iWorkerErr = DM_SUCCESS;

  dm_mutex_lock(&pstSvc->stLock);
  pstProc = pstSvc->pstWorkerProc;
  (void)snprintf(acModelDir, sizeof(acModelDir), "%s", pstSvc->acModelDir);
  (void)snprintf(acExe, sizeof(acExe), "%s", pstSvc->acWorkerExe);
  (void)snprintf(acLocalModel, sizeof(acLocalModel), "%s", pstSvc->acLocalModel);
  (void)snprintf(acProvider, sizeof(acProvider), "%s", pstSvc->acAsrProvider);
  u32Threads = pstSvc->u32AsrThreads;
  u8VoiceLang = pstSvc->u8VoiceLang;
  dm_mutex_unlock(&pstSvc->stLock);

  if (NULL != pstProc)
  {
    if ((DM_SUCCESS == yw_plat_pipe_proc_is_alive(pstProc, &bAlive)) && (DM_TRUE == bAlive))
    {
      return DM_SUCCESS;
    }
    yw__asr_stop_worker_proc(pstSvc);
  }
  if (('\0' == acModelDir[0]) && (NULL != pstSvc->pstManifest))
  {
    (void)yw_manifest_dir_get(pstSvc->pstManifest, acModelDir, sizeof(acModelDir));
  }
  iRc = yw_asr_resolve_local_model(acModelDir, acLocalModel, &eKind, acResolvedDir,
                                   sizeof(acResolvedDir));
  if (DM_SUCCESS != iRc)
  {
    DM_LOG_WARN("local ASR model missing under '%s' (pref='%s')", acModelDir, acLocalModel);
    return iRc;
  }
  if ('\0' == acExe[0])
  {
    iRc = yw_plat_proc_exe_path(acExe, sizeof(acExe));
    if (DM_SUCCESS != iRc)
    {
      return iRc;
    }
  }
  apcArgv[u32Argc++] = acExe;
  apcArgv[u32Argc++] = "--voice-worker";
  apcArgv[u32Argc++] = "--model-dir";
  apcArgv[u32Argc++] = acModelDir;
  if ('\0' != acLocalModel[0])
  {
    apcArgv[u32Argc++] = "--local-model";
    apcArgv[u32Argc++] = acLocalModel;
  }
  if ('\0' != acProvider[0])
  {
    apcArgv[u32Argc++] = "--asr-provider";
    apcArgv[u32Argc++] = acProvider;
  }
  if (u32Threads > 0u)
  {
    (void)snprintf(acThreads, sizeof(acThreads), "%u", u32Threads);
    apcArgv[u32Argc++] = "--asr-threads";
    apcArgv[u32Argc++] = acThreads;
  }
  apcArgv[u32Argc] = NULL;
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pcExePath = acExe;
  stOpt.ppcArgv = apcArgv;
  stOpt.bKillWithParent = DM_TRUE;
  stOpt.bRedirectNull = DM_TRUE;

  iRc = yw_plat_pipe_proc_spawn(&stOpt, &pstProc);
  if (DM_SUCCESS != iRc)
  {
    DM_LOG_ERROR("spawn --voice-worker failed: %d", iRc);
    return iRc;
  }
  iRc = yw__asr_worker_rpc(pstProc, YW__ASR_VW_OP_PREWARM,
                           yw__asr_vw_pack_flags(DM_FALSE, u8VoiceLang), NULL, NULL, &iWorkerErr,
                           NULL, 0u);
  if ((DM_SUCCESS != iRc) || (DM_SUCCESS != iWorkerErr))
  {
    DM_LOG_ERROR("--voice-worker prewarm failed (rpc=%d worker=%d)", iRc, iWorkerErr);
    yw_plat_pipe_proc_destroy(pstProc);
    return (DM_SUCCESS != iWorkerErr) ? iWorkerErr : iRc;
  }
  (void)yw_plat_pipe_proc_pid(pstProc, &i64Pid);
  dm_mutex_lock(&pstSvc->stLock);
  pstSvc->pstWorkerProc = pstProc;
  pstSvc->i64WorkerPid = i64Pid;
  pstSvc->u8Loaded = 1u;
  dm_mutex_unlock(&pstSvc->stLock);
  DM_LOG_INFO("voice-worker warm pool ready (pid=%lld, kind=%s, model=%s)", (long long)i64Pid,
              (YW_ASR_LOCAL_SENSEVOICE == eKind) ? "sensevoice" : "qwen3", acResolvedDir);
  return DM_SUCCESS;
}

static int yw__asr_ensure_loaded(dm_io yw_asr_svc_t *pstSvc)
{
  yw_asr_backend_st stBe;
  yw_verified_model_st stVad;
  yw_verified_model_st stAsr;
  void *pvEng = NULL;
  int iRc = DM_SUCCESS;

  dm_mutex_lock(&pstSvc->stLock);
  stBe = pstSvc->stBackend;
  dm_mutex_unlock(&pstSvc->stLock);

  if (NULL == stBe.pfLoad)
  {
    return yw__asr_ensure_worker_proc(pstSvc);
  }
  if (NULL != pstSvc->pvEngine)
  {
    return DM_SUCCESS;
  }
  if (NULL == pstSvc->pstManifest)
  {
    return YW_ERR_MODEL_MISSING;
  }
  memset(&stVad, 0, sizeof(stVad));
  memset(&stAsr, 0, sizeof(stAsr));
  iRc = yw_manifest_verify_model(pstSvc->pstManifest, "silero-vad", &stVad);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  iRc = yw_manifest_verify_model(pstSvc->pstManifest, YW_ASR_MANIFEST_MODEL_ID, &stAsr);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  iRc = stBe.pfLoad(&stVad, &stAsr, stBe.pvBackendCtx, &pvEng);
  if ((DM_SUCCESS != iRc) || (NULL == pvEng))
  {
    return (DM_SUCCESS == iRc) ? DM_FAILD : iRc;
  }
  dm_mutex_lock(&pstSvc->stLock);
  pstSvc->pvEngine = pvEng;
  pstSvc->u8Loaded = 1u;
  dm_mutex_unlock(&pstSvc->stLock);
  (void)yw_manifest_set_loaded(pstSvc->pstManifest, "silero-vad", DM_TRUE);
  (void)yw_manifest_set_loaded(pstSvc->pstManifest, YW_ASR_MANIFEST_MODEL_ID, DM_TRUE);
  return DM_SUCCESS;
}

static void yw__asr_unload_engine(dm_io yw_asr_svc_t *pstSvc)
{
  yw_asr_backend_st stBe;
  void *pvEng = NULL;

  yw__asr_stop_worker_proc(pstSvc);

  dm_mutex_lock(&pstSvc->stLock);
  stBe = pstSvc->stBackend;
  pvEng = pstSvc->pvEngine;
  pstSvc->pvEngine = NULL;
  pstSvc->u8Loaded = 0u;
  dm_mutex_unlock(&pstSvc->stLock);

  if ((NULL != pvEng) && (NULL != stBe.pfUnload))
  {
    stBe.pfUnload(pvEng, stBe.pvBackendCtx);
  }
  if (NULL != pstSvc->pstManifest)
  {
    (void)yw_manifest_set_loaded(pstSvc->pstManifest, "silero-vad", DM_FALSE);
    (void)yw_manifest_set_loaded(pstSvc->pstManifest, YW_ASR_MANIFEST_MODEL_ID, DM_FALSE);
  }
  return;
}

static void yw__asr_finish_task(dm_io yw_asr_svc_t *pstSvc, dm_in const yw__asr_task_st *pstTask,
                                dm_in int iErr, dm_in const char *pcText,
                                dm_in bool_t bPartialWorker)
{
  bool_t bDrop = DM_FALSE;
  uint8 u8Detached = 0u;

  if (NULL == pstTask->pfOnDone)
  {
    return;
  }
  dm_mutex_lock(&pstSvc->stLock);
  u8Detached =
      (DM_TRUE == bPartialWorker) ? pstSvc->u8PartialActiveDetached : pstSvc->u8ActiveDetached;
  bDrop = ((0u != pstSvc->u8Stop) || (0u != u8Detached)) ? DM_TRUE : DM_FALSE;
  if ((DM_FALSE == bDrop) && (pstSvc->u32OutCnt < YW__ASR_OUT_CAP))
  {
    yw__asr_done_st *pstD = &pstSvc->astOutQ[pstSvc->u32OutTail];
    pstD->u64UtterID = pstTask->u64UtterID;
    pstD->iErr = iErr;
    pstD->pfOnDone = pstTask->pfOnDone;
    pstD->pvUser = pstTask->pvUser;
    if ((NULL != pcText) && ('\0' != pcText[0]))
    {
      (void)snprintf(pstD->acText, sizeof(pstD->acText), "%s", pcText);
    }
    else
    {
      pstD->acText[0] = '\0';
    }
    pstSvc->u32OutTail = (pstSvc->u32OutTail + 1u) % YW__ASR_OUT_CAP;
    pstSvc->u32OutCnt++;
    if (NULL != pstSvc->pstDoneAsync)
    {
      (void)dm_async_send(pstSvc->pstDoneAsync);
    }
  }
  dm_mutex_unlock(&pstSvc->stLock);
  return;
}

static bool_t yw__asr_snapshot_remote_cfg(dm_io yw_asr_svc_t *pstSvc,
                                          dm_out yw_asr_remote_cfg_st *pstCfgOut)
{
  char acPath[YW__ASR_PATH_CAP];
  bool_t bDirty = DM_FALSE;
  bool_t bActive = DM_FALSE;

  if (NULL != pstCfgOut)
  {
    yw_asr_remote_cfg_init_defaults(pstCfgOut);
  }
  dm_mutex_lock(&pstSvc->stLock);
  if (0u != pstSvc->u8RemotePathDirty)
  {
    (void)snprintf(acPath, sizeof(acPath), "%s", pstSvc->acRemoteCfgPath);
    pstSvc->u8RemotePathDirty = 0u;
    bDirty = DM_TRUE;
  }
  dm_mutex_unlock(&pstSvc->stLock);

  dm_mutex_lock(&pstSvc->stCfgLock);
  if (DM_TRUE == bDirty)
  {
    yw_asr_remote_cache_set_path(&pstSvc->stRemoteCache, acPath);
  }
  if ('\0' != pstSvc->stRemoteCache.acPath[0])
  {
    (void)yw_asr_remote_cache_refresh(&pstSvc->stRemoteCache);
    bActive = yw_asr_remote_is_active(&pstSvc->stRemoteCache.stCfg);
    if ((DM_TRUE == bActive) && (NULL != pstCfgOut))
    {
      *pstCfgOut = pstSvc->stRemoteCache.stCfg;
    }
  }
  dm_mutex_unlock(&pstSvc->stCfgLock);
  return bActive;
}

static void yw__asr_exec_transcribe(dm_io yw_asr_svc_t *pstSvc, dm_io yw__asr_task_st *pstTask)
{
  yw_asr_backend_st stBe;
  yw_asr_remote_cfg_st stRemoteCfg;
  char *pcText = NULL;
  uint8 u8VoiceLang = 0u;
  bool_t bRunLocal = DM_TRUE;
  int iRc = DM_SUCCESS;

  if ((NULL == pstTask->pstOwnedPcm) ||
      ((DM_FALSE == pstTask->bPartial) &&
       (pstTask->pstOwnedPcm->u32DurationMs < YW_ASR_MIN_DURATION_MS)) ||
      (0u == pstTask->pstOwnedPcm->uSampleCount) ||
      (0 == yw__asr_has_voice_energy(pstTask->pstOwnedPcm)))
  {
    yw_pcm_buf_free(pstTask->pstOwnedPcm);
    dm_free_tag(pstTask->pcHotwords);
    yw__asr_finish_task(pstSvc, pstTask, YW_ERR_VOICE_EMPTY, "", DM_FALSE);
    return;
  }
  pcText = (char *)dm_calloc_tag(1u, YW_ASR_TEXT_MAX, YW_MEM_TAG_ASR);
  if (NULL == pcText)
  {
    yw_pcm_buf_free(pstTask->pstOwnedPcm);
    dm_free_tag(pstTask->pcHotwords);
    yw__asr_finish_task(pstSvc, pstTask, DM_ALLOC, "", DM_FALSE);
    return;
  }

  dm_mutex_lock(&pstSvc->stLock);
  stBe = pstSvc->stBackend;
  u8VoiceLang = pstSvc->u8VoiceLang;
  dm_mutex_unlock(&pstSvc->stLock);

  if (DM_TRUE == yw__asr_snapshot_remote_cfg(pstSvc, &stRemoteCfg))
  {
    char acRemoteHw[YW__ASR_HW_CAP];
    const char *pcPrompt = NULL;
    bool_t bFallback = stRemoteCfg.bFallbackLocal;

    acRemoteHw[0] = '\0';
    if ((NULL != pstTask->pcHotwords) && ('\0' != pstTask->pcHotwords[0]))
    {
      (void)yw_asr_format_qwen3_hotwords(pstTask->pcHotwords, acRemoteHw, sizeof(acRemoteHw), NULL);
      pcPrompt = ('\0' != acRemoteHw[0]) ? acRemoteHw : NULL;
    }
    iRc = yw_asr_remote_transcribe_ex(&stRemoteCfg, pstTask->pstOwnedPcm, u8VoiceLang, pcPrompt,
                                      pstTask->bPartial, 0u, pcText, YW_ASR_TEXT_MAX);
    yw_asr_remote_cfg_wipe(&stRemoteCfg);
    if (DM_SUCCESS == iRc)
    {
      iRc = yw__asr_strip_special_tags(pcText);
      bRunLocal = DM_FALSE;
    }
    else if ((YW_ERR_VOICE_EMPTY == iRc) || (YW_ERR_VOICE_NOISE == iRc))
    {
      bRunLocal = DM_FALSE;
    }
    else if (DM_TRUE == bFallback)
    {
      DM_LOG_WARN("remote ASR failed (err=%d), falling back to local ASR", iRc);
      pcText[0] = '\0';
      bRunLocal = DM_TRUE;
    }
    else
    {
      DM_LOG_WARN("remote ASR failed (err=%d) and fallback_local=false", iRc);
      bRunLocal = DM_FALSE;
    }
  }

  if (DM_TRUE == bRunLocal)
  {
    if (NULL != stBe.pfTranscribe)
    {
      iRc = yw__asr_ensure_loaded(pstSvc);
      if (DM_SUCCESS == iRc)
      {
        iRc = stBe.pfTranscribe(pstSvc->pvEngine, pstTask->pstOwnedPcm, pstTask->pcHotwords, pcText,
                                YW_ASR_TEXT_MAX);
        if (DM_SUCCESS == iRc)
        {
          iRc = yw__asr_strip_special_tags(pcText);
        }
      }
    }
    else
    {
      char acFmtHw[YW__ASR_HW_CAP];
      const char *pcWorkerHw = NULL;
      uint32 u32Flags = yw__asr_vw_pack_flags(pstTask->bPartial, u8VoiceLang);
      int iWorkerErr = DM_SUCCESS;
      int iAttempt = 0;

      acFmtHw[0] = '\0';
      if ((NULL != pstTask->pcHotwords) && ('\0' != pstTask->pcHotwords[0]))
      {
        (void)yw_asr_format_qwen3_hotwords(pstTask->pcHotwords, acFmtHw, sizeof(acFmtHw), NULL);
        pcWorkerHw = ('\0' != acFmtHw[0]) ? acFmtHw : NULL;
      }
      for (iAttempt = 0; iAttempt < 2; iAttempt++)
      {
        iRc = yw__asr_ensure_worker_proc(pstSvc);
        if (DM_SUCCESS != iRc)
        {
          break;
        }
        iRc =
            yw__asr_worker_rpc(pstSvc->pstWorkerProc, YW__ASR_VW_OP_TRANSCRIBE, u32Flags,
                               pcWorkerHw, pstTask->pstOwnedPcm, &iWorkerErr, pcText,
                               YW_ASR_TEXT_MAX);
        if (DM_SUCCESS == iRc)
        {
          iRc = iWorkerErr;
          break;
        }
        DM_LOG_WARN("voice-worker pipe broken (attempt=%d), respawning", iAttempt + 1);
        yw__asr_stop_worker_proc(pstSvc);
      }
      if (DM_SUCCESS == iRc)
      {
        iRc = yw__asr_strip_special_tags(pcText);
      }
    }
  }

  yw_pcm_buf_free(pstTask->pstOwnedPcm);
  dm_free_tag(pstTask->pcHotwords);
  yw__asr_finish_task(pstSvc, pstTask, iRc, (DM_SUCCESS == iRc) ? pcText : "", DM_FALSE);
  dm_free_tag(pcText);
  return;
}

static void yw__asr_exec_remote_partial(dm_io yw_asr_svc_t *pstSvc, dm_io yw__asr_task_st *pstTask,
                                        dm_in uint64 u64StartGen)
{
  yw_asr_remote_cfg_st stRemoteCfg;
  char *pcText = NULL;
  uint8 u8VoiceLang = 0u;
  bool_t bStale = DM_FALSE;
  int iRc = YW_ERR_VOICE_EMPTY;

  if ((NULL == pstTask->pstOwnedPcm) || (0u == pstTask->pstOwnedPcm->uSampleCount) ||
      (0 == yw__asr_has_voice_energy(pstTask->pstOwnedPcm)))
  {
    yw_pcm_buf_free(pstTask->pstOwnedPcm);
    dm_free_tag(pstTask->pcHotwords);
    yw__asr_finish_task(pstSvc, pstTask, YW_ERR_VOICE_EMPTY, "", DM_TRUE);
    return;
  }
  pcText = (char *)dm_calloc_tag(1u, YW_ASR_TEXT_MAX, YW_MEM_TAG_ASR);
  if (NULL == pcText)
  {
    yw_pcm_buf_free(pstTask->pstOwnedPcm);
    dm_free_tag(pstTask->pcHotwords);
    yw__asr_finish_task(pstSvc, pstTask, DM_ALLOC, "", DM_TRUE);
    return;
  }

  dm_mutex_lock(&pstSvc->stLock);
  u8VoiceLang = pstSvc->u8VoiceLang;
  dm_mutex_unlock(&pstSvc->stLock);

  if (DM_TRUE == yw__asr_snapshot_remote_cfg(pstSvc, &stRemoteCfg))
  {
    char acRemoteHw[YW__ASR_HW_CAP];
    const char *pcPrompt = NULL;

    acRemoteHw[0] = '\0';
    if ((NULL != pstTask->pcHotwords) && ('\0' != pstTask->pcHotwords[0]))
    {
      (void)yw_asr_format_qwen3_hotwords(pstTask->pcHotwords, acRemoteHw, sizeof(acRemoteHw), NULL);
      pcPrompt = ('\0' != acRemoteHw[0]) ? acRemoteHw : NULL;
    }
    iRc = yw_asr_remote_transcribe_ex(&stRemoteCfg, pstTask->pstOwnedPcm, u8VoiceLang, pcPrompt,
                                      DM_TRUE, YW_ASR_REMOTE_PARTIAL_TIMEOUT_MAX_MS, pcText,
                                      YW_ASR_TEXT_MAX);
    yw_asr_remote_cfg_wipe(&stRemoteCfg);
    if (DM_SUCCESS == iRc)
    {
      iRc = yw__asr_strip_special_tags(pcText);
    }
  }

  dm_mutex_lock(&pstSvc->stLock);
  if (pstSvc->u64FinalGen != u64StartGen)
  {
    bStale = DM_TRUE;
  }
  dm_mutex_unlock(&pstSvc->stLock);
  if (DM_TRUE == bStale)
  {
    iRc = YW_ERR_VOICE_EMPTY;
    pcText[0] = '\0';
  }

  yw_pcm_buf_free(pstTask->pstOwnedPcm);
  dm_free_tag(pstTask->pcHotwords);
  yw__asr_finish_task(pstSvc, pstTask, iRc, (DM_SUCCESS == iRc) ? pcText : "", DM_TRUE);
  dm_free_tag(pcText);
  return;
}

static void yw__asr_partial_worker_entry(dm_io void *pvArg)
{
  yw_asr_svc_t *pstSvc = (yw_asr_svc_t *)pvArg;

  for (;;)
  {
    yw__asr_task_st stTask;
    uint64 u64Gen = 0u;
    uint8 u8StopNow = 0u;

    dm_mutex_lock(&pstSvc->stLock);
    while ((0u == pstSvc->u8HasPartialPending) && (0u == pstSvc->u8Stop))
    {
      dm_cond_wait(&pstSvc->stPartialCond, &pstSvc->stLock);
    }
    if ((0u != pstSvc->u8Stop) && (0u == pstSvc->u8HasPartialPending))
    {
      dm_mutex_unlock(&pstSvc->stLock);
      break;
    }
    stTask = pstSvc->stPartialPending;
    memset(&pstSvc->stPartialPending, 0, sizeof(pstSvc->stPartialPending));
    pstSvc->u8HasPartialPending = 0u;
    u8StopNow = pstSvc->u8Stop;
    u64Gen = pstSvc->u64FinalGen;
    pstSvc->pvPartialActiveUser = stTask.pvUser;
    pstSvc->u8PartialActiveDetached = 0u;
    dm_mutex_unlock(&pstSvc->stLock);

    if (0u != u8StopNow)
    {
      yw_pcm_buf_free(stTask.pstOwnedPcm);
      dm_free_tag(stTask.pcHotwords);
    }
    else
    {
      yw__asr_exec_remote_partial(pstSvc, &stTask, u64Gen);
    }

    dm_mutex_lock(&pstSvc->stLock);
    pstSvc->pvPartialActiveUser = NULL;
    pstSvc->u8PartialActiveDetached = 0u;
    dm_mutex_unlock(&pstSvc->stLock);
  }
  return;
}

static void yw__asr_exec_custom_stream_feed(dm_io yw_asr_svc_t *pstSvc,
                                            dm_io yw__asr_task_st *pstTask)
{
  yw_asr_backend_st stBe;
  yw_asr_stream_chunk_st stChunk;
  char *pcText = NULL;
  int iRc = DM_UNSUPPORTED;

  dm_mutex_lock(&pstSvc->stLock);
  stBe = pstSvc->stBackend;
  dm_mutex_unlock(&pstSvc->stLock);

  pcText = (char *)dm_calloc_tag(1u, YW_ASR_TEXT_MAX, YW_MEM_TAG_ASR);
  if ((NULL != stBe.pfStreamFeed) && (NULL != pcText))
  {
    memset(&stChunk, 0, sizeof(stChunk));
    stChunk.u64UtterID = pstTask->u64UtterID;
    stChunk.pstOwnedChunk = pstTask->pstOwnedPcm;
    stChunk.bFinal = pstTask->bStreamFinal;
    iRc = stBe.pfStreamFeed(&stChunk, pcText, YW_ASR_TEXT_MAX, stBe.pvBackendCtx);
  }
  yw_pcm_buf_free(pstTask->pstOwnedPcm);
  yw__asr_finish_task(pstSvc, pstTask, iRc,
                      ((DM_SUCCESS == iRc) && (NULL != pcText)) ? pcText : "", DM_FALSE);
  dm_free_tag(pcText);
  return;
}

static void yw__asr_worker_entry(dm_io void *pvArg)
{
  yw_asr_svc_t *pstSvc = (yw_asr_svc_t *)pvArg;

  for (;;)
  {
    yw__asr_task_st stTask;
    uint8 u8StopNow = 0u;
    int iRc = DM_SUCCESS;

    dm_mutex_lock(&pstSvc->stLock);
    while ((0u == pstSvc->u32InCnt) && (0u == pstSvc->u8Stop))
    {
      dm_cond_wait(&pstSvc->stCond, &pstSvc->stLock);
    }
    if ((0u != pstSvc->u8Stop) && (0u == pstSvc->u32InCnt))
    {
      dm_mutex_unlock(&pstSvc->stLock);
      break;
    }
    stTask = pstSvc->astInQ[pstSvc->u32InHead];
    pstSvc->u32InHead = (pstSvc->u32InHead + 1u) % YW__ASR_Q_CAP;
    pstSvc->u32InCnt--;
    u8StopNow = pstSvc->u8Stop;
    pstSvc->pvActiveUser = stTask.pvUser;
    pstSvc->u8ActiveDetached = 0u;
    dm_mutex_unlock(&pstSvc->stLock);

    if (0u != u8StopNow)
    {
      yw_pcm_buf_free(stTask.pstOwnedPcm);
      dm_free_tag(stTask.pcHotwords);
      dm_mutex_lock(&pstSvc->stLock);
      pstSvc->pvActiveUser = NULL;
      pstSvc->u8ActiveDetached = 0u;
      dm_mutex_unlock(&pstSvc->stLock);
      continue;
    }
    switch (stTask.eKind)
    {
    case YW__ASR_OP_PREWARM:
      if (DM_TRUE == yw__asr_snapshot_remote_cfg(pstSvc, NULL))
      {
        /* 远端 ASR 启用且地址合法时，预热绝不拉起 --voice-worker（本机语音内存 0 MB） */
        if ((NULL != pstSvc->pstWorkerProc) || (NULL != pstSvc->pvEngine))
        {
          yw__asr_unload_engine(pstSvc);
        }
        DM_LOG_INFO("remote ASR active, skipping local prewarm (0 MB local voice memory)");
        iRc = DM_SUCCESS;
      }
      else
      {
        iRc = yw__asr_ensure_loaded(pstSvc);
      }
      yw__asr_finish_task(pstSvc, &stTask, iRc, "", DM_FALSE);
      break;
    case YW__ASR_OP_TRANSCRIBE:
      yw__asr_exec_transcribe(pstSvc, &stTask);
      break;
    case YW__ASR_OP_STREAM_FEED:
      yw__asr_exec_custom_stream_feed(pstSvc, &stTask);
      break;
    case YW__ASR_OP_STREAM_RESET:
    {
      yw_asr_backend_st stBe;
      dm_mutex_lock(&pstSvc->stLock);
      stBe = pstSvc->stBackend;
      dm_mutex_unlock(&pstSvc->stLock);
      if (NULL != stBe.pfStreamReset)
      {
        stBe.pfStreamReset(stTask.u64UtterID, stBe.pvBackendCtx);
      }
      yw__asr_finish_task(pstSvc, &stTask, DM_SUCCESS, "", DM_FALSE);
      break;
    }
    case YW__ASR_OP_UNLOAD:
      yw__asr_unload_engine(pstSvc);
      yw__asr_finish_task(pstSvc, &stTask, DM_SUCCESS, "", DM_FALSE);
      break;
    case YW__ASR_OP_DELETE_MODEL:
      yw__asr_unload_engine(pstSvc);
      iRc = (NULL != pstSvc->pstManifest)
                ? yw_manifest_delete(pstSvc->pstManifest, stTask.acModelID)
                : DM_INVALID;
      yw__asr_finish_task(pstSvc, &stTask, iRc, "", DM_FALSE);
      break;
    default:
      break;
    }
    dm_mutex_lock(&pstSvc->stLock);
    pstSvc->pvActiveUser = NULL;
    pstSvc->u8ActiveDetached = 0u;
    dm_mutex_unlock(&pstSvc->stLock);
  }

  yw__asr_unload_engine(pstSvc);
  return;
}

static void yw__asr_drain_outq(dm_io yw_asr_svc_t *pstSvc, dm_in bool_t bDiscard)
{
  for (;;)
  {
    yw__asr_done_st stDone;

    dm_mutex_lock(&pstSvc->stLock);
    if (0u == pstSvc->u32OutCnt)
    {
      dm_mutex_unlock(&pstSvc->stLock);
      break;
    }
    stDone = pstSvc->astOutQ[pstSvc->u32OutHead];
    pstSvc->u32OutHead = (pstSvc->u32OutHead + 1u) % YW__ASR_OUT_CAP;
    pstSvc->u32OutCnt--;
    dm_mutex_unlock(&pstSvc->stLock);

    if ((DM_FALSE == bDiscard) && (NULL != stDone.pfOnDone))
    {
      stDone.pfOnDone(stDone.u64UtterID, stDone.iErr, stDone.acText, stDone.pvUser);
    }
  }
  return;
}

static void yw__asr_on_done_async(dm_io dm_async_st *pstAsync)
{
  yw_asr_svc_t *pstSvc = (yw_asr_svc_t *)pstAsync->data;

  if (NULL == pstSvc)
  {
    return;
  }
  yw__asr_drain_outq(pstSvc, DM_FALSE);
  return;
}

static void yw__asr_purge_partials_locked(dm_io yw_asr_svc_t *pstSvc)
{
  yw__asr_task_st astKeep[YW__ASR_Q_CAP];
  uint32 u32Keep = 0u;
  uint32 u32I = 0u;

  for (u32I = 0u; u32I < pstSvc->u32InCnt; u32I++)
  {
    uint32 u32Idx = (pstSvc->u32InHead + u32I) % YW__ASR_Q_CAP;
    yw__asr_task_st *pstT = &pstSvc->astInQ[u32Idx];
    if ((YW__ASR_OP_TRANSCRIBE == pstT->eKind) && (DM_TRUE == pstT->bPartial))
    {
      yw_pcm_buf_free(pstT->pstOwnedPcm);
      dm_free_tag(pstT->pcHotwords);
      continue;
    }
    astKeep[u32Keep++] = *pstT;
  }
  for (u32I = 0u; u32I < u32Keep; u32I++)
  {
    pstSvc->astInQ[u32I] = astKeep[u32I];
  }
  pstSvc->u32InHead = 0u;
  pstSvc->u32InTail = u32Keep % YW__ASR_Q_CAP;
  pstSvc->u32InCnt = u32Keep;
  return;
}

static void yw__asr_drop_pending_partial_locked(dm_io yw_asr_svc_t *pstSvc)
{
  if (0u != pstSvc->u8HasPartialPending)
  {
    yw_pcm_buf_free(pstSvc->stPartialPending.pstOwnedPcm);
    dm_free_tag(pstSvc->stPartialPending.pcHotwords);
    memset(&pstSvc->stPartialPending, 0, sizeof(pstSvc->stPartialPending));
    pstSvc->u8HasPartialPending = 0u;
  }
  return;
}

static int yw__asr_enqueue_remote_partial(dm_io yw_asr_svc_t *pstSvc,
                                          dm_in const yw__asr_task_st *pstTask)
{
  dm_mutex_lock(&pstSvc->stLock);
  if (0u != pstSvc->u8Stop)
  {
    dm_mutex_unlock(&pstSvc->stLock);
    return DM_INVALID;
  }
  /* 远端预览走独立单槽快通道（最新覆盖旧未发帧），永不阻塞主工作线程的 final 任务 */
  yw__asr_drop_pending_partial_locked(pstSvc);
  pstSvc->stPartialPending = *pstTask;
  pstSvc->u8HasPartialPending = 1u;
  dm_cond_signal(&pstSvc->stPartialCond);
  dm_mutex_unlock(&pstSvc->stLock);
  return DM_SUCCESS;
}

static int yw__asr_enqueue_task(dm_io yw_asr_svc_t *pstSvc, dm_in const yw__asr_task_st *pstTask)
{
  dm_mutex_lock(&pstSvc->stLock);
  if (0u != pstSvc->u8Stop)
  {
    dm_mutex_unlock(&pstSvc->stLock);
    return DM_INVALID;
  }
  if ((YW__ASR_OP_TRANSCRIBE == pstTask->eKind) && (DM_FALSE == pstTask->bPartial))
  {
    pstSvc->u64FinalGen++;
    yw__asr_drop_pending_partial_locked(pstSvc);
    yw__asr_purge_partials_locked(pstSvc);
  }
  if (pstSvc->u32InCnt >= YW__ASR_Q_CAP)
  {
    dm_mutex_unlock(&pstSvc->stLock);
    return DM_BUSY;
  }
  pstSvc->astInQ[pstSvc->u32InTail] = *pstTask;
  pstSvc->u32InTail = (pstSvc->u32InTail + 1u) % YW__ASR_Q_CAP;
  pstSvc->u32InCnt++;
  dm_cond_signal(&pstSvc->stCond);
  dm_mutex_unlock(&pstSvc->stLock);
  return DM_SUCCESS;
}

/* ==================== 公开 API ==================== */

int yw_asr_svc_create(dm_io yw_manifest_t *pstManifest, dm_out yw_asr_svc_t **ppstOut)
{
  yw_asr_svc_t *pstSvc = NULL;
  int iRc = DM_SUCCESS;

  if (NULL == ppstOut)
  {
    return DM_INVALID;
  }
  *ppstOut = NULL;
  pstSvc = (yw_asr_svc_t *)dm_calloc_tag(1u, sizeof(yw_asr_svc_t), YW_MEM_TAG_ASR);
  if (NULL == pstSvc)
  {
    return DM_ALLOC;
  }
  pstSvc->pstManifest = pstManifest;
  if (NULL != pstManifest)
  {
    (void)yw_manifest_dir_get(pstManifest, pstSvc->acModelDir, sizeof(pstSvc->acModelDir));
  }
  if (0 != dm_mutex_init(&pstSvc->stLock))
  {
    dm_free_tag(pstSvc);
    return DM_FAILD;
  }
  if (0 != dm_mutex_init(&pstSvc->stCfgLock))
  {
    dm_mutex_destroy(&pstSvc->stLock);
    dm_free_tag(pstSvc);
    return DM_FAILD;
  }
  if (0 != dm_cond_init(&pstSvc->stCond))
  {
    dm_mutex_destroy(&pstSvc->stCfgLock);
    dm_mutex_destroy(&pstSvc->stLock);
    dm_free_tag(pstSvc);
    return DM_FAILD;
  }
  if (0 != dm_cond_init(&pstSvc->stPartialCond))
  {
    dm_cond_destroy(&pstSvc->stCond);
    dm_mutex_destroy(&pstSvc->stCfgLock);
    dm_mutex_destroy(&pstSvc->stLock);
    dm_free_tag(pstSvc);
    return DM_FAILD;
  }
  pstSvc->pstDoneAsync = (dm_async_st *)dm_calloc_tag(1u, sizeof(dm_async_st), YW_MEM_TAG_ASR);
  if (NULL == pstSvc->pstDoneAsync)
  {
    dm_cond_destroy(&pstSvc->stPartialCond);
    dm_cond_destroy(&pstSvc->stCond);
    dm_mutex_destroy(&pstSvc->stCfgLock);
    dm_mutex_destroy(&pstSvc->stLock);
    dm_free_tag(pstSvc);
    return DM_ALLOC;
  }
  iRc = dm_async_init(dm_default_loop(), pstSvc->pstDoneAsync, yw__asr_on_done_async);
  if (DM_SUCCESS != iRc)
  {
    dm_free_tag(pstSvc->pstDoneAsync);
    dm_cond_destroy(&pstSvc->stPartialCond);
    dm_cond_destroy(&pstSvc->stCond);
    dm_mutex_destroy(&pstSvc->stCfgLock);
    dm_mutex_destroy(&pstSvc->stLock);
    dm_free_tag(pstSvc);
    return iRc;
  }
  pstSvc->pstDoneAsync->data = pstSvc;
  if (0 != dm_thread_create(&pstSvc->stWorker, yw__asr_worker_entry, pstSvc))
  {
    pstSvc->pstDoneAsync->data = NULL;
    dm_close((dm_handle_st *)pstSvc->pstDoneAsync, yw__asr_on_async_close);
    dm_cond_destroy(&pstSvc->stPartialCond);
    dm_cond_destroy(&pstSvc->stCond);
    dm_mutex_destroy(&pstSvc->stCfgLock);
    dm_mutex_destroy(&pstSvc->stLock);
    dm_free_tag(pstSvc);
    return DM_FAILD;
  }
  if (0 != dm_thread_create(&pstSvc->stPartialWorker, yw__asr_partial_worker_entry, pstSvc))
  {
    dm_mutex_lock(&pstSvc->stLock);
    pstSvc->u8Stop = 1u;
    dm_cond_signal(&pstSvc->stCond);
    dm_mutex_unlock(&pstSvc->stLock);
    (void)dm_thread_join(&pstSvc->stWorker);
    pstSvc->pstDoneAsync->data = NULL;
    dm_close((dm_handle_st *)pstSvc->pstDoneAsync, yw__asr_on_async_close);
    dm_cond_destroy(&pstSvc->stPartialCond);
    dm_cond_destroy(&pstSvc->stCond);
    dm_mutex_destroy(&pstSvc->stCfgLock);
    dm_mutex_destroy(&pstSvc->stLock);
    dm_free_tag(pstSvc);
    return DM_FAILD;
  }
  *ppstOut = pstSvc;
  return DM_SUCCESS;
}

void yw_asr_svc_destroy(dm_io yw_asr_svc_t *pstSvc)
{
  if (NULL == pstSvc)
  {
    return;
  }
  dm_mutex_lock(&pstSvc->stLock);
  pstSvc->u8Stop = 1u;
  yw__asr_drop_pending_partial_locked(pstSvc);
  dm_cond_signal(&pstSvc->stPartialCond);
  dm_cond_signal(&pstSvc->stCond);
  dm_mutex_unlock(&pstSvc->stLock);

  (void)dm_thread_join(&pstSvc->stPartialWorker);
  (void)dm_thread_join(&pstSvc->stWorker);
  yw_asr_remote_cache_wipe(&pstSvc->stRemoteCache);
  yw__asr_drain_outq(pstSvc, DM_TRUE);

  if (NULL != pstSvc->pstDoneAsync)
  {
    dm_async_st *pstAsync = pstSvc->pstDoneAsync;
    pstSvc->pstDoneAsync = NULL;
    pstAsync->data = NULL;
    if (!dm_is_closing((dm_handle_st *)pstAsync))
    {
      dm_close((dm_handle_st *)pstAsync, yw__asr_on_async_close);
    }
  }
  dm_cond_destroy(&pstSvc->stPartialCond);
  dm_cond_destroy(&pstSvc->stCond);
  dm_mutex_destroy(&pstSvc->stCfgLock);
  dm_mutex_destroy(&pstSvc->stLock);
  dm_free_tag(pstSvc);
  return;
}

int yw_asr_svc_set_model_dir(dm_io yw_asr_svc_t *pstSvc, dm_in const char *pcModelDir)
{
  if ((NULL == pstSvc) || (NULL == pcModelDir))
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstSvc->stLock);
  (void)snprintf(pstSvc->acModelDir, sizeof(pstSvc->acModelDir), "%s", pcModelDir);
  dm_mutex_unlock(&pstSvc->stLock);
  return DM_SUCCESS;
}

int yw_asr_svc_set_local_opt(dm_io yw_asr_svc_t *pstSvc, dm_in const char *pcLocalModel,
                             dm_in const char *pcProvider, dm_in uint32 u32NumThreads)
{
  char acNextModel[64];
  char acNextProv[32];
  uint32 u32NextThreads = (u32NumThreads > YW_ASR_THREADS_MAX) ? YW_ASR_THREADS_MAX : u32NumThreads;
  bool_t bNeedUnload = DM_FALSE;

  if (NULL == pstSvc)
  {
    return DM_INVALID;
  }
  (void)snprintf(acNextModel, sizeof(acNextModel), "%s",
                 (NULL != pcLocalModel) ? pcLocalModel : "");
  (void)snprintf(acNextProv, sizeof(acNextProv), "%s", (NULL != pcProvider) ? pcProvider : "");

  dm_mutex_lock(&pstSvc->stLock);
  if ((0u != pstSvc->u8Loaded) && (NULL == pstSvc->stBackend.pfLoad) &&
      ((0 != strcmp(pstSvc->acLocalModel, acNextModel)) ||
       (0 != strcmp(pstSvc->acAsrProvider, acNextProv)) ||
       (pstSvc->u32AsrThreads != u32NextThreads)))
  {
    bNeedUnload = DM_TRUE;
  }
  (void)snprintf(pstSvc->acLocalModel, sizeof(pstSvc->acLocalModel), "%s", acNextModel);
  (void)snprintf(pstSvc->acAsrProvider, sizeof(pstSvc->acAsrProvider), "%s", acNextProv);
  pstSvc->u32AsrThreads = u32NextThreads;
  dm_mutex_unlock(&pstSvc->stLock);

  if (DM_TRUE == bNeedUnload)
  {
    (void)yw_asr_svc_unload_async(pstSvc);
  }
  return DM_SUCCESS;
}

int yw_asr_svc_set_remote_cfg_path(dm_io yw_asr_svc_t *pstSvc, dm_in const char *pcCfgPath)
{
  if (NULL == pstSvc)
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstSvc->stLock);
  if ((NULL != pcCfgPath) && ('\0' != pcCfgPath[0]))
  {
    (void)snprintf(pstSvc->acRemoteCfgPath, sizeof(pstSvc->acRemoteCfgPath), "%s", pcCfgPath);
  }
  else
  {
    pstSvc->acRemoteCfgPath[0] = '\0';
  }
  pstSvc->u8RemotePathDirty = 1u;
  dm_mutex_unlock(&pstSvc->stLock);
  return DM_SUCCESS;
}

int yw_asr_svc_set_worker_exe(dm_io yw_asr_svc_t *pstSvc, dm_in const char *pcExePath)
{
  if (NULL == pstSvc)
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstSvc->stLock);
  if ((NULL != pcExePath) && ('\0' != pcExePath[0]))
  {
    (void)snprintf(pstSvc->acWorkerExe, sizeof(pstSvc->acWorkerExe), "%s", pcExePath);
  }
  else
  {
    pstSvc->acWorkerExe[0] = '\0';
  }
  dm_mutex_unlock(&pstSvc->stLock);
  return DM_SUCCESS;
}

int yw_asr_svc_worker_pid(dm_in const yw_asr_svc_t *pstSvc, dm_out int64 *pi64PidOut)
{
  yw_asr_svc_t *pstMut = (yw_asr_svc_t *)pstSvc;

  if ((NULL == pstSvc) || (NULL == pi64PidOut))
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstMut->stLock);
  *pi64PidOut = pstMut->i64WorkerPid;
  dm_mutex_unlock(&pstMut->stLock);
  return DM_SUCCESS;
}

int yw_asr_svc_set_backend(dm_io yw_asr_svc_t *pstSvc, dm_in const yw_asr_backend_st *pstBackend)
{
  if (NULL == pstSvc)
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstSvc->stLock);
  if (0u != pstSvc->u8Loaded)
  {
    dm_mutex_unlock(&pstSvc->stLock);
    return DM_BUSY;
  }
  if (NULL == pstBackend)
  {
    memset(&pstSvc->stBackend, 0, sizeof(pstSvc->stBackend));
  }
  else
  {
    pstSvc->stBackend = *pstBackend;
  }
  dm_mutex_unlock(&pstSvc->stLock);
  return DM_SUCCESS;
}

int yw_asr_svc_prewarm_async(dm_io yw_asr_svc_t *pstSvc)
{
  yw__asr_task_st stTask;

  if (NULL == pstSvc)
  {
    return DM_INVALID;
  }
  memset(&stTask, 0, sizeof(stTask));
  stTask.eKind = YW__ASR_OP_PREWARM;
  return yw__asr_enqueue_task(pstSvc, &stTask);
}

int yw_asr_svc_submit_async(dm_io yw_asr_svc_t *pstSvc, dm_in const yw_asr_job_st *pstJob,
                            dm_in yw_asr_done_cb pfOnDone, dm_io void *pvUser)
{
  yw__asr_task_st stTask;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSvc) || (NULL == pstJob))
  {
    if (NULL != pstJob)
    {
      yw_pcm_buf_free(pstJob->pstOwnedPcm);
    }
    return DM_INVALID;
  }
  memset(&stTask, 0, sizeof(stTask));
  stTask.eKind = YW__ASR_OP_TRANSCRIBE;
  stTask.u64UtterID = pstJob->u64UtterID;
  stTask.pstOwnedPcm = pstJob->pstOwnedPcm;
  stTask.bPartial = pstJob->bPartial;
  stTask.pfOnDone = pfOnDone;
  stTask.pvUser = pvUser;
  if ((NULL != pstJob->pcHotwords) && ('\0' != pstJob->pcHotwords[0]))
  {
    size_t uLen = strlen(pstJob->pcHotwords);
    if (uLen >= YW__ASR_HW_CAP)
    {
      uLen = YW__ASR_HW_CAP - 1u;
    }
    stTask.pcHotwords = (char *)dm_malloc_tag(uLen + 1u, YW_MEM_TAG_ASR);
    if (NULL == stTask.pcHotwords)
    {
      yw_pcm_buf_free(stTask.pstOwnedPcm);
      return DM_ALLOC;
    }
    memcpy(stTask.pcHotwords, pstJob->pcHotwords, uLen);
    stTask.pcHotwords[uLen] = '\0';
  }
  if ((DM_TRUE == stTask.bPartial) && (DM_TRUE == yw__asr_snapshot_remote_cfg(pstSvc, NULL)))
  {
    iRc = yw__asr_enqueue_remote_partial(pstSvc, &stTask);
  }
  else
  {
    iRc = yw__asr_enqueue_task(pstSvc, &stTask);
  }
  if (DM_SUCCESS != iRc)
  {
    yw_pcm_buf_free(stTask.pstOwnedPcm);
    dm_free_tag(stTask.pcHotwords);
  }
  return iRc;
}

int yw_asr_svc_unload_async(dm_io yw_asr_svc_t *pstSvc)
{
  yw__asr_task_st stTask;

  if (NULL == pstSvc)
  {
    return DM_INVALID;
  }
  memset(&stTask, 0, sizeof(stTask));
  stTask.eKind = YW__ASR_OP_UNLOAD;
  return yw__asr_enqueue_task(pstSvc, &stTask);
}

int yw_asr_svc_on_model_delete_async(dm_io yw_asr_svc_t *pstSvc, dm_in const char *pcModelID,
                                     dm_in yw_asr_done_cb pfOnDone, dm_io void *pvUser)
{
  yw__asr_task_st stTask;

  if ((NULL == pstSvc) || (NULL == pcModelID) || ('\0' == pcModelID[0]))
  {
    return DM_INVALID;
  }
  memset(&stTask, 0, sizeof(stTask));
  stTask.eKind = YW__ASR_OP_DELETE_MODEL;
  (void)snprintf(stTask.acModelID, sizeof(stTask.acModelID), "%s", pcModelID);
  stTask.pfOnDone = pfOnDone;
  stTask.pvUser = pvUser;
  return yw__asr_enqueue_task(pstSvc, &stTask);
}

void yw_asr_svc_detach_user(dm_io yw_asr_svc_t *pstSvc, dm_in const void *pvUser)
{
  uint32 u32I = 0u;

  if ((NULL == pstSvc) || (NULL == pvUser))
  {
    return;
  }
  dm_mutex_lock(&pstSvc->stLock);
  for (u32I = 0u; u32I < pstSvc->u32InCnt; u32I++)
  {
    uint32 u32Idx = (pstSvc->u32InHead + u32I) % YW__ASR_Q_CAP;
    if (pstSvc->astInQ[u32Idx].pvUser == pvUser)
    {
      pstSvc->astInQ[u32Idx].pfOnDone = NULL;
      pstSvc->astInQ[u32Idx].pvUser = NULL;
    }
  }
  for (u32I = 0u; u32I < pstSvc->u32OutCnt; u32I++)
  {
    uint32 u32Idx = (pstSvc->u32OutHead + u32I) % YW__ASR_OUT_CAP;
    if (pstSvc->astOutQ[u32Idx].pvUser == pvUser)
    {
      pstSvc->astOutQ[u32Idx].pfOnDone = NULL;
      pstSvc->astOutQ[u32Idx].pvUser = NULL;
    }
  }
  if ((0u != pstSvc->u8HasPartialPending) && (pstSvc->stPartialPending.pvUser == pvUser))
  {
    pstSvc->stPartialPending.pfOnDone = NULL;
    pstSvc->stPartialPending.pvUser = NULL;
  }
  if (pstSvc->pvActiveUser == pvUser)
  {
    pstSvc->u8ActiveDetached = 1u;
  }
  if (pstSvc->pvPartialActiveUser == pvUser)
  {
    pstSvc->u8PartialActiveDetached = 1u;
  }
  dm_mutex_unlock(&pstSvc->stLock);
  return;
}

bool_t yw_asr_svc_is_loaded(dm_in const yw_asr_svc_t *pstSvc)
{
  yw_asr_svc_t *pstMut = (yw_asr_svc_t *)pstSvc;
  bool_t bLoaded = DM_FALSE;

  if (NULL == pstSvc)
  {
    return DM_FALSE;
  }
  dm_mutex_lock(&pstMut->stLock);
  bLoaded = (0u != pstMut->u8Loaded) ? DM_TRUE : DM_FALSE;
  dm_mutex_unlock(&pstMut->stLock);
  return bLoaded;
}

int yw_asr_svc_set_language(dm_io yw_asr_svc_t *pstSvc, dm_in uint8 u8VoiceLang)
{
  bool_t bNeedUnload = DM_FALSE;

  if ((NULL == pstSvc) || (u8VoiceLang > 2u))
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstSvc->stLock);
  /* 实机 --voice-worker 路径由每流 SherpaOnnxOfflineStreamSetOption 切换语种，0ms 零卸载生效；
   * 仅自定义外部测试/mock 后端（pfLoad != NULL）保留卸载以兼容既有单测契约。 */
  if ((pstSvc->u8VoiceLang != u8VoiceLang) && (0u != pstSvc->u8Loaded) &&
      (NULL != pstSvc->stBackend.pfLoad))
  {
    bNeedUnload = DM_TRUE;
  }
  pstSvc->u8VoiceLang = u8VoiceLang;
  dm_mutex_unlock(&pstSvc->stLock);
  if (DM_TRUE == bNeedUnload)
  {
    (void)yw_asr_svc_unload_async(pstSvc);
  }
  return DM_SUCCESS;
}

uint8 yw_asr_svc_language_get(dm_in const yw_asr_svc_t *pstSvc)
{
  yw_asr_svc_t *pstMut = (yw_asr_svc_t *)pstSvc;
  uint8 u8Lang = 0u;

  if (NULL == pstSvc)
  {
    return 0u;
  }
  dm_mutex_lock(&pstMut->stLock);
  u8Lang = pstMut->u8VoiceLang;
  dm_mutex_unlock(&pstMut->stLock);
  return u8Lang;
}

bool_t yw_asr_svc_has_streaming(dm_in const yw_asr_svc_t *pstSvc)
{
  yw_asr_svc_t *pstMut = (yw_asr_svc_t *)pstSvc;
  bool_t bHas = DM_FALSE;

  if (NULL == pstSvc)
  {
    return DM_FALSE;
  }
  dm_mutex_lock(&pstMut->stLock);
  bHas = (NULL != pstMut->stBackend.pfStreamFeed) ? DM_TRUE : DM_FALSE;
  dm_mutex_unlock(&pstMut->stLock);
  return bHas;
}

int yw_asr_svc_stream_feed_async(dm_io yw_asr_svc_t *pstSvc,
                                 dm_in const yw_asr_stream_chunk_st *pstChunk,
                                 dm_in yw_asr_done_cb pfOnDone, dm_io void *pvUser)
{
  yw__asr_task_st stTask;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSvc) || (NULL == pstChunk))
  {
    if (NULL != pstChunk)
    {
      yw_pcm_buf_free(pstChunk->pstOwnedChunk);
    }
    return DM_INVALID;
  }
  memset(&stTask, 0, sizeof(stTask));
  stTask.eKind = YW__ASR_OP_STREAM_FEED;
  stTask.u64UtterID = pstChunk->u64UtterID;
  stTask.pstOwnedPcm = pstChunk->pstOwnedChunk;
  stTask.bStreamFinal = pstChunk->bFinal;
  stTask.pfOnDone = pfOnDone;
  stTask.pvUser = pvUser;
  iRc = yw__asr_enqueue_task(pstSvc, &stTask);
  if (DM_SUCCESS != iRc)
  {
    yw_pcm_buf_free(stTask.pstOwnedPcm);
  }
  return iRc;
}

int yw_asr_svc_stream_reset_async(dm_io yw_asr_svc_t *pstSvc, dm_in uint64 u64UtterID)
{
  yw__asr_task_st stTask;

  if (NULL == pstSvc)
  {
    return DM_INVALID;
  }
  memset(&stTask, 0, sizeof(stTask));
  stTask.eKind = YW__ASR_OP_STREAM_RESET;
  stTask.u64UtterID = u64UtterID;
  return yw__asr_enqueue_task(pstSvc, &stTask);
}
