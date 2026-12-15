/**
 ******************************************************************************
 * @file    test_audio_asr.c
 * @brief   W2-A 非阻塞音频采集、R-01 PCM 所有权、55s/60s 护栏与串行 ASR 防 UAF 全量单测
 *          (D-03 / D-06 / R-01 / M-02 / TC-E2E-01..03,05 / TC-SEC-10)。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "plat/yw_plat_proc.h"
#include "service/yw_asr_svc.h"
#include "service/yw_audio_cap.h"
#include "service/yw_cfg.h"
#include "service/yw_manifest.h"
#include <dm.h>
#include <dm/fs_util.h>
#include <dm/mem.h>
#include <dm/sha256.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_iPass = 0;
static int g_iFail = 0;

#define YW_CHECK(expr)                                                                             \
  do                                                                                               \
  {                                                                                                \
    if (expr)                                                                                      \
    {                                                                                              \
      g_iPass++;                                                                                   \
    }                                                                                              \
    else                                                                                           \
    {                                                                                              \
      g_iFail++;                                                                                   \
      (void)fprintf(stderr, "FAIL %d: %s\n", __LINE__, #expr);                                     \
    }                                                                                              \
  } while (0)

static void yw__make_tmp_dir(dm_in const char *pcTag, dm_out char *pcOut, dm_in size_t uCap)
{
  char acTmp[256] = {0};
  size_t uLen = sizeof(acTmp);

  YW_CHECK(0 == dm_os_tmpdir(acTmp, &uLen));
  (void)snprintf(pcOut, uCap, "%s/yiwei_w2a_%s_%d", acTmp, pcTag, (int)dm_os_getpid());
  (void)dm_fs_rm_rf(pcOut);
  YW_CHECK(DM_OK == dm_fs_mkdir_p(pcOut, 0700));
  return;
}

static void yw__fill_tone(dm_out int16 *pi16Buf, dm_in size_t uCount, dm_in int16 i16Amp)
{
  size_t uI = 0u;
  int16 i16Neg = (int16)(-(int32)i16Amp);

  for (uI = 0u; uI < uCount; uI++)
  {
    if (0u == ((uI / 8u) % 2u))
    {
      pi16Buf[uI] = i16Amp;
    }
    else
    {
      pi16Buf[uI] = i16Neg;
    }
  }
  return;
}

/* ==================== 可控音频采集后端（支持慢开麦 + 实时帧推送 + 62s 灌流） ====================
 */
typedef struct yw_test_audio_dev
{
  yw_audio_pcm_push_cb pfOnPcm;
  void *pvSink;
  dm_thread_t stFeedThread;
  dm_mutex_t stStopLock;
  int iStop;
  uint32 u32ChunksToPush;
  size_t uChunkSamples;
  int16 i16Amp;
  uint32 u32SleepMsPerChunk;
} yw_test_audio_dev_st;

typedef struct yw_test_audio_cfg
{
  uint32 u32OpenDelayMs;
  uint32 u32ChunksToPush;
  size_t uChunkSamples;
  int16 i16Amp;
  uint32 u32SleepMsPerChunk;
} yw_test_audio_cfg_st;

static int yw__test_audio_should_stop(dm_io yw_test_audio_dev_st *pstDev)
{
  int iVal = 0;
  dm_mutex_lock(&pstDev->stStopLock);
  iVal = pstDev->iStop;
  dm_mutex_unlock(&pstDev->stStopLock);
  return iVal;
}

static void yw__test_audio_feeder(dm_io void *pvArg)
{
  yw_test_audio_dev_st *pstDev = (yw_test_audio_dev_st *)pvArg;
  int16 *pi16Chunk = (int16 *)dm_malloc(pstDev->uChunkSamples * sizeof(int16));
  uint32 u32I = 0u;

  if (NULL == pi16Chunk)
  {
    return;
  }
  yw__fill_tone(pi16Chunk, pstDev->uChunkSamples, pstDev->i16Amp);
  for (u32I = 0u; (u32I < pstDev->u32ChunksToPush) && (0 == yw__test_audio_should_stop(pstDev));
       u32I++)
  {
    pstDev->pfOnPcm(pi16Chunk, pstDev->uChunkSamples, pstDev->pvSink);
    if (pstDev->u32SleepMsPerChunk > 0u)
    {
      dm_sleep(pstDev->u32SleepMsPerChunk);
    }
  }
  dm_free(pi16Chunk);
  return;
}

static int yw__test_audio_open(dm_in uint32 u32SampleRate, dm_in yw_audio_pcm_push_cb pfOnPcm,
                               dm_io void *pvSink, dm_io void *pvCtx, dm_out void **ppvDevOut)
{
  yw_test_audio_cfg_st *pstCfg = (yw_test_audio_cfg_st *)pvCtx;
  yw_test_audio_dev_st *pstDev = NULL;

  (void)u32SampleRate;
  if (pstCfg->u32OpenDelayMs > 0u)
  {
    dm_sleep(pstCfg->u32OpenDelayMs);
  }
  pstDev = (yw_test_audio_dev_st *)dm_calloc(1u, sizeof(*pstDev));
  if (NULL == pstDev)
  {
    return DM_ALLOC;
  }
  (void)dm_mutex_init(&pstDev->stStopLock);
  pstDev->pfOnPcm = pfOnPcm;
  pstDev->pvSink = pvSink;
  pstDev->u32ChunksToPush = pstCfg->u32ChunksToPush;
  pstDev->uChunkSamples = pstCfg->uChunkSamples;
  pstDev->i16Amp = pstCfg->i16Amp;
  pstDev->u32SleepMsPerChunk = pstCfg->u32SleepMsPerChunk;
  *ppvDevOut = pstDev;
  return DM_SUCCESS;
}

static int yw__test_audio_start(dm_io void *pvDev)
{
  yw_test_audio_dev_st *pstDev = (yw_test_audio_dev_st *)pvDev;

  return (0 == dm_thread_create(&pstDev->stFeedThread, yw__test_audio_feeder, pstDev)) ? DM_SUCCESS
                                                                                       : DM_FAILD;
}

static void yw__test_audio_stop_close(dm_io void *pvDev)
{
  yw_test_audio_dev_st *pstDev = (yw_test_audio_dev_st *)pvDev;

  if (NULL == pstDev)
  {
    return;
  }
  dm_mutex_lock(&pstDev->stStopLock);
  pstDev->iStop = 1;
  dm_mutex_unlock(&pstDev->stStopLock);
  (void)dm_thread_join(&pstDev->stFeedThread);
  dm_mutex_destroy(&pstDev->stStopLock);
  dm_free(pstDev);
  return;
}

typedef struct yw_audio_wait
{
  int iGotDone;
  int iErr;
  yw_pcm_buf_st *pstBuf;
  int iGotWarn;
  int iWarnCode;
  uint64 u64WarnUtter;
} yw_audio_wait_st;

static void yw__on_audio_done(dm_in int iErr, dm_io yw_pcm_buf_st *pstOwnedBuf, dm_io void *pvUser)
{
  yw_audio_wait_st *pstW = (yw_audio_wait_st *)pvUser;

  pstW->iErr = iErr;
  pstW->pstBuf = pstOwnedBuf;
  pstW->iGotDone = 1;
  return;
}

static void yw__on_audio_warn(dm_in uint64 u64UtterID, dm_in int iWarnCode, dm_io void *pvUser)
{
  yw_audio_wait_st *pstW = (yw_audio_wait_st *)pvUser;

  pstW->u64WarnUtter = u64UtterID;
  pstW->iWarnCode = iWarnCode;
  pstW->iGotWarn = 1;
  return;
}

static void yw__spin_audio(dm_io yw_audio_wait_st *pstW)
{
  uint32 u32I = 0u;

  for (u32I = 0u; (u32I < 400u) && (0 == pstW->iGotDone); u32I++)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    dm_sleep(5u);
  }
  (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
  return;
}

static void yw__test_audio_capture(void)
{
  yw_audio_cap_t *pstCap = NULL;
  yw_test_audio_cfg_st stCfg;
  yw_audio_backend_st stBe;
  yw_audio_events_st stEv;
  yw_audio_wait_st stWait;
  uint64 u64T0 = 0u;
  uint64 u64ElapsedMs = 0u;
  uint8 u8PeakLevel = 0u;
  uint32 u32I = 0u;
  dm_mem_tag_stat_st stStat;

  YW_CHECK(DM_SUCCESS == yw_audio_cap_create(&pstCap));

  /* 1) 验证慢开麦（60ms 蓝牙唤醒模拟）不阻塞主线程 + 16kHz 采集与电平 0..100 */
  memset(&stCfg, 0, sizeof(stCfg));
  stCfg.u32OpenDelayMs = 60u;
  stCfg.u32ChunksToPush = 25u;
  stCfg.uChunkSamples = 640u; /* 25 * 640 = 16000 样本 (1.0s) */
  stCfg.i16Amp = 8000;
  stCfg.u32SleepMsPerChunk = 2u;

  memset(&stBe, 0, sizeof(stBe));
  stBe.pfOpen = yw__test_audio_open;
  stBe.pfStart = yw__test_audio_start;
  stBe.pfStopClose = yw__test_audio_stop_close;
  stBe.pvBackendCtx = &stCfg;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_backend(pstCap, &stBe));

  u64T0 = dm_hrtime();
  YW_CHECK(DM_SUCCESS == yw_audio_cap_start_async(pstCap, 101u));
  u64ElapsedMs = (dm_hrtime() - u64T0) / 1000000u;
  YW_CHECK(u64ElapsedMs < 20u); /* 0ms 非阻塞返回主循环 */

  for (u32I = 0u; u32I < 40u; u32I++)
  {
    uint8 u8Lvl = yw_audio_cap_level_get(pstCap);
    if (u8Lvl > u8PeakLevel)
    {
      u8PeakLevel = u8Lvl;
    }
    dm_sleep(5u);
  }
  YW_CHECK((u8PeakLevel > 10u) && (u8PeakLevel <= 100u));

  memset(&stWait, 0, sizeof(stWait));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_stop_async(pstCap, 101u, yw__on_audio_done, &stWait));
  yw__spin_audio(&stWait);
  YW_CHECK(1 == stWait.iGotDone);
  YW_CHECK(DM_SUCCESS == stWait.iErr);
  YW_CHECK(NULL != stWait.pstBuf);
  if (NULL != stWait.pstBuf)
  {
    YW_CHECK(101u == stWait.pstBuf->u64UtterID);
    YW_CHECK(16000u == stWait.pstBuf->uSampleCount);
    YW_CHECK(1000u == stWait.pstBuf->u32DurationMs);
    /* 经 85Hz 高通 + 动态近场软门限 DSP 后，1kHz 稳态幅值应保持无损（~7700..8000） */
    YW_CHECK(abs((int)stWait.pstBuf->pi16Samples[320]) >= 6500);
    yw_pcm_buf_free(stWait.pstBuf);
  }

  /* 1b) -45..-16 dBFS + pow(0.65) 感知电平验证：-53dBFS 静默归 0、-34dBFS 轻人声 >= 45、-20dBFS
   * 说话 >= 80 */
  memset(&stCfg, 0, sizeof(stCfg));
  stCfg.u32ChunksToPush = 8u;
  stCfg.uChunkSamples = 640u;
  stCfg.i16Amp = 73; /* 约 -53 dBFS */
  stCfg.u32SleepMsPerChunk = 2u;
  u8PeakLevel = 0u;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_start_async(pstCap, 1011u));
  for (u32I = 0u; u32I < 20u; u32I++)
  {
    uint8 u8Lvl = yw_audio_cap_level_get(pstCap);
    if (u8Lvl > u8PeakLevel)
    {
      u8PeakLevel = u8Lvl;
    }
    dm_sleep(5u);
  }
  YW_CHECK(0u == u8PeakLevel);
  YW_CHECK(DM_SUCCESS == yw_audio_cap_cancel_async(pstCap, 1011u));
  dm_sleep(10u);

  memset(&stCfg, 0, sizeof(stCfg));
  stCfg.u32ChunksToPush = 8u;
  stCfg.uChunkSamples = 640u;
  stCfg.i16Amp = 654; /* 约 -34 dBFS 轻人声 */
  stCfg.u32SleepMsPerChunk = 2u;
  u8PeakLevel = 0u;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_start_async(pstCap, 1012u));
  for (u32I = 0u; u32I < 20u; u32I++)
  {
    uint8 u8Lvl = yw_audio_cap_level_get(pstCap);
    if (u8Lvl > u8PeakLevel)
    {
      u8PeakLevel = u8Lvl;
    }
    dm_sleep(5u);
  }
  YW_CHECK((u8PeakLevel >= 45u) && (u8PeakLevel <= 100u));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_cancel_async(pstCap, 1012u));
  dm_sleep(10u);

  memset(&stCfg, 0, sizeof(stCfg));
  stCfg.u32ChunksToPush = 12u;
  stCfg.uChunkSamples = 640u;
  stCfg.i16Amp = 3277; /* 约 -20 dBFS 正常说话 */
  stCfg.u32SleepMsPerChunk = 2u;
  u8PeakLevel = 0u;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_start_async(pstCap, 102u));
  for (u32I = 0u; u32I < 30u; u32I++)
  {
    uint8 u8Lvl = yw_audio_cap_level_get(pstCap);
    if (u8Lvl > u8PeakLevel)
    {
      u8PeakLevel = u8Lvl;
    }
    dm_sleep(5u);
  }
  YW_CHECK((u8PeakLevel >= 80u) && (u8PeakLevel <= 100u));
  {
    size_t uOff = 0u;
    yw_pcm_buf_st *pstSl = NULL;
    YW_CHECK(DM_SUCCESS == yw_audio_cap_slice_pcm(pstCap, 102u, &uOff, 3200u, &pstSl));
    YW_CHECK((NULL != pstSl) && (pstSl->uSampleCount <= 3200u) && (uOff == pstSl->uSampleCount));
    yw_pcm_buf_free(pstSl);
  }
  YW_CHECK(DM_SUCCESS == yw_audio_cap_cancel_async(pstCap, 102u));
  dm_sleep(15u);
  YW_CHECK(0u == yw_audio_cap_level_get(pstCap));

  /* 2) 长语音不硬截断 + 分段清缓冲严控 <= 1.92 MB：连续灌流 65s 不触发 60s 截停且内存始终 <= 1.92
   * MB */
  memset(&stCfg, 0, sizeof(stCfg));
  stCfg.u32OpenDelayMs = 0u;
  stCfg.u32ChunksToPush = 65u;
  stCfg.uChunkSamples = 16000u; /* 65s > 原 60s 硬上限 */
  stCfg.i16Amp = 4000;
  stCfg.u32SleepMsPerChunk = 1u;

  memset(&stWait, 0, sizeof(stWait));
  memset(&stEv, 0, sizeof(stEv));
  stEv.pfOnWarn = yw__on_audio_warn;
  stEv.pfOnAutoStop = yw__on_audio_done;
  stEv.pvUser = &stWait;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_events(pstCap, &stEv));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_start_async(pstCap, 202u));
  for (u32I = 0u; u32I < 80u; u32I++)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    dm_sleep(2u);
  }
  /* 65s 期间绝不触发 60s 硬截停或 55s 预警 */
  YW_CHECK(0 == stWait.iGotWarn);
  YW_CHECK(0 == stWait.iGotDone);

  /* 验证 yw_audio_cap_drain_pcm 原子弹出并清空头部 + yw_audio_cap_reset_pcm 不断麦清缓冲 */
  {
    yw_pcm_buf_st *pstDrained = NULL;
    YW_CHECK(DM_SUCCESS == yw_audio_cap_drain_pcm(pstCap, 202u, 1600u, 16000u, &pstDrained));
    YW_CHECK((NULL != pstDrained) && (pstDrained->uSampleCount == 16000u));
    yw_pcm_buf_free(pstDrained);
  }
  YW_CHECK(DM_SUCCESS == yw_audio_cap_stop_async(pstCap, 202u, yw__on_audio_done, &stWait));
  yw__spin_audio(&stWait);
  YW_CHECK(1 == stWait.iGotDone);
  YW_CHECK(DM_SUCCESS == stWait.iErr);
  YW_CHECK(NULL != stWait.pstBuf);
  if (NULL != stWait.pstBuf)
  {
    YW_CHECK(stWait.pstBuf->uSampleCount <= YW_AUDIO_MAX_SAMPLES);
    YW_CHECK((stWait.pstBuf->uSampleCap * sizeof(int16)) <= 1920000u);
    yw_pcm_buf_free(stWait.pstBuf);
  }

  /* 3) TC-E2E-05：高速取消 + 重录 25 轮 0 UAF / 0 泄漏 */
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_events(pstCap, NULL));
  stCfg.u32ChunksToPush = 10u;
  stCfg.uChunkSamples = 3200u;
  stCfg.u32SleepMsPerChunk = 1u;
  for (u32I = 0u; u32I < 25u; u32I++)
  {
    uint64 u64Id = 300u + (uint64)u32I;
    YW_CHECK(DM_SUCCESS == yw_audio_cap_start_async(pstCap, u64Id));
    dm_sleep(2u);
    YW_CHECK(DM_SUCCESS == yw_audio_cap_cancel_async(pstCap, u64Id));
  }

  yw_audio_cap_destroy(pstCap);
  (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);

  memset(&stStat, 0, sizeof(stStat));
  dm_mem_tag_stat(YW_MEM_TAG_AUDIO, &stStat);
  YW_CHECK(0u == stStat.u64LiveBlocks);
  return;
}

/* ==================== 可控串行 ASR 引擎后端（带并发重入/UAF 哨兵） ==================== */
typedef struct yw_mock_asr_ctx
{
  uint32 u32LoadCalls;
  uint32 u32UnloadCalls;
  uint32 u32TranscribeCalls;
  uint32 u32ConcurrentViolation;
  uint32 u32InvariantErrors;
  int iInTranscribe;
  int iReturnNoSpeech;
  uint32 u32TranscribeDelayMs;
  char acLastHotwords[256];
} yw_mock_asr_ctx_st;

typedef struct yw_mock_asr_eng2
{
  uint32 u32Magic;
  yw_mock_asr_ctx_st *pstCtx;
} yw_mock_asr_eng2_st;

static int yw__mock_asr_load2(dm_in const yw_verified_model_st *pstVad,
                              dm_in const yw_verified_model_st *pstAsr, dm_io void *pvCtx,
                              dm_out void **ppvOut)
{
  yw_mock_asr_ctx_st *pstC = (yw_mock_asr_ctx_st *)pvCtx;
  yw_mock_asr_eng2_st *pstEng = NULL;

  if ((1u != pstVad->u8FileCount) || (2u != pstAsr->u8FileCount))
  {
    pstC->u32InvariantErrors++;
  }
  pstEng = (yw_mock_asr_eng2_st *)dm_malloc(sizeof(*pstEng));
  if (NULL == pstEng)
  {
    return DM_ALLOC;
  }
  pstEng->u32Magic = 0x59574153u;
  pstEng->pstCtx = pstC;
  pstC->u32LoadCalls++;
  *ppvOut = pstEng;
  return DM_SUCCESS;
}

static int yw__mock_asr_transcribe2(dm_io void *pvEng, dm_in const yw_pcm_buf_st *pstPcm,
                                    dm_in const char *pcHotwords, dm_out char *pcTextOut,
                                    dm_in size_t uTextCap)
{
  yw_mock_asr_eng2_st *pstEng = (yw_mock_asr_eng2_st *)pvEng;
  yw_mock_asr_ctx_st *pstC = pstEng->pstCtx;

  (void)pstPcm;
  if (0 != pstC->iInTranscribe)
  {
    pstC->u32ConcurrentViolation++;
  }
  pstC->iInTranscribe = 1;
  if (0x59574153u != pstEng->u32Magic)
  {
    pstC->u32InvariantErrors++;
  }
  if (pstC->u32TranscribeDelayMs > 0u)
  {
    dm_sleep(pstC->u32TranscribeDelayMs);
  }
  pstC->u32TranscribeCalls++;
  if (NULL != pcHotwords)
  {
    (void)snprintf(pstC->acLastHotwords, sizeof(pstC->acLastHotwords), "%s", pcHotwords);
  }
  if (0 != pstC->iReturnNoSpeech)
  {
    (void)snprintf(pcTextOut, uTextCap, "<|zh|><|nospeech|>");
  }
  else
  {
    (void)snprintf(pcTextOut, uTextCap, "<|zh|><|NEUTRAL|><|Speech|><|withitn|>你好，一苇");
  }
  pstC->iInTranscribe = 0;
  return DM_SUCCESS;
}

static void yw__mock_asr_unload2(dm_io void *pvEng, dm_io void *pvCtx)
{
  yw_mock_asr_eng2_st *pstEng = (yw_mock_asr_eng2_st *)pvEng;
  yw_mock_asr_ctx_st *pstC = (yw_mock_asr_ctx_st *)pvCtx;

  if (0 != pstC->iInTranscribe)
  {
    pstC->u32ConcurrentViolation++;
  }
  if (NULL == pstEng)
  {
    pstC->u32InvariantErrors++;
    return;
  }
  if (0x59574153u != pstEng->u32Magic)
  {
    pstC->u32InvariantErrors++;
  }
  pstEng->u32Magic = 0xDEADDEADu;
  pstC->u32UnloadCalls++;
  dm_free(pstEng);
  return;
}

typedef struct yw_asr_wait
{
  uint32 u32DoneCnt;
  uint32 u32OkCnt;
  uint32 u32MissingCnt;
  int iLastErr;
  uint64 u64LastUtter;
  char acLastText[256];
} yw_asr_wait_st;

static void yw__on_asr_done(dm_in uint64 u64UtterID, dm_in int iErr, dm_in const char *pcRawText,
                            dm_io void *pvUser)
{
  yw_asr_wait_st *pstW = (yw_asr_wait_st *)pvUser;

  pstW->u32DoneCnt++;
  pstW->u64LastUtter = u64UtterID;
  pstW->iLastErr = iErr;
  if (DM_SUCCESS == iErr)
  {
    pstW->u32OkCnt++;
  }
  else if (YW_ERR_MODEL_MISSING == iErr)
  {
    pstW->u32MissingCnt++;
  }
  (void)snprintf(pstW->acLastText, sizeof(pstW->acLastText), "%s",
                 (NULL != pcRawText) ? pcRawText : "");
  return;
}

static void yw__spin_asr_max(dm_io yw_asr_wait_st *pstW, dm_in uint32 u32TargetCnt,
                             dm_in uint32 u32MaxSteps)
{
  uint32 u32I = 0u;

  for (u32I = 0u; (u32I < u32MaxSteps) && (pstW->u32DoneCnt < u32TargetCnt); u32I++)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    dm_sleep(5u);
  }
  (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
  return;
}

static void yw__spin_asr(dm_io yw_asr_wait_st *pstW, dm_in uint32 u32TargetCnt)
{
  yw__spin_asr_max(pstW, u32TargetCnt, 600u);
  return;
}

static yw_pcm_buf_st *yw__make_pcm(dm_in uint64 u64Id, dm_in size_t uSamples, dm_in int16 i16Amp)
{
  yw_pcm_buf_st *pstBuf = yw_pcm_buf_alloc(u64Id, uSamples);

  YW_CHECK(NULL != pstBuf);
  if (NULL != pstBuf)
  {
    pstBuf->uSampleCount = uSamples;
    pstBuf->u32DurationMs = (uint32)((uSamples * 1000u) / YW_AUDIO_SAMPLE_RATE);
    if (0 == i16Amp)
    {
      memset(pstBuf->pi16Samples, 0, uSamples * sizeof(int16));
    }
    else
    {
      yw__fill_tone(pstBuf->pi16Samples, uSamples, i16Amp);
    }
  }
  return pstBuf;
}

static void yw__test_asr_serial_and_m02(void)
{
  char acDir[512] = {0};
  char acVadPath[576] = {0};
  char acAsrPath[576] = {0};
  char acTokPath[576] = {0};
  uint8 au8Vad[64];
  uint8 au8Asr[64];
  const char *pcTok = "<blk> 0\n一 1\n苇 2\n";
  uint8 au8Dig[DM_SHA256_DIGEST_SIZE];
  yw_model_spec_st astSpecs[2];
  yw_manifest_t *pstMf = NULL;
  yw_asr_svc_t *pstAsr = NULL;
  yw_mock_asr_ctx_st stMock;
  yw_asr_backend_st stBe;
  yw_asr_job_st stJob;
  yw_asr_wait_st stWait;
  yw_asr_wait_st stDelWait;
  uint32 u32I = 0u;
  dm_mem_tag_stat_st stAudioStat;
  dm_mem_tag_stat_st stAsrStat;
  dm_mem_tag_stat_st stMfStat;

  yw__make_tmp_dir("asr", acDir, sizeof(acDir));
  memset(au8Vad, 0x11, sizeof(au8Vad));
  au8Vad[0] = 0x08u; /* valid protobuf field 1 varint */
  memset(au8Asr, 0x22, sizeof(au8Asr));
  au8Asr[0] = 0x08u;

  memset(astSpecs, 0, sizeof(astSpecs));
  (void)snprintf(astSpecs[0].acModelID, sizeof(astSpecs[0].acModelID), "silero-vad");
  astSpecs[0].u8FileCount = 1u;
  (void)snprintf(astSpecs[0].astFiles[0].stFile.acFileName,
                 sizeof(astSpecs[0].astFiles[0].stFile.acFileName), "silero_vad.onnx");
  (void)dm_sha256_buf(au8Vad, sizeof(au8Vad), au8Dig);
  (void)dm_sha256_to_hex(au8Dig, astSpecs[0].astFiles[0].stFile.acSha256Hex, 65u);
  astSpecs[0].astFiles[0].stFile.u64ExpectedBytes = (uint64)sizeof(au8Vad);

  (void)snprintf(astSpecs[1].acModelID, sizeof(astSpecs[1].acModelID), "%s",
                 YW_ASR_MANIFEST_MODEL_ID);
  astSpecs[1].u8FileCount = 2u;
  (void)snprintf(astSpecs[1].astFiles[0].stFile.acFileName,
                 sizeof(astSpecs[1].astFiles[0].stFile.acFileName), "model.int8.onnx");
  (void)dm_sha256_buf(au8Asr, sizeof(au8Asr), au8Dig);
  (void)dm_sha256_to_hex(au8Dig, astSpecs[1].astFiles[0].stFile.acSha256Hex, 65u);
  astSpecs[1].astFiles[0].stFile.u64ExpectedBytes = (uint64)sizeof(au8Asr);

  (void)snprintf(astSpecs[1].astFiles[1].stFile.acFileName,
                 sizeof(astSpecs[1].astFiles[1].stFile.acFileName), "tokens.txt");
  (void)dm_sha256_buf(pcTok, strlen(pcTok), au8Dig);
  (void)dm_sha256_to_hex(au8Dig, astSpecs[1].astFiles[1].stFile.acSha256Hex, 65u);
  astSpecs[1].astFiles[1].stFile.u64ExpectedBytes = (uint64)strlen(pcTok);

  YW_CHECK(DM_SUCCESS == yw_manifest_create_with_specs(acDir, astSpecs, 2u, &pstMf));
  YW_CHECK(DM_SUCCESS == yw_asr_svc_create(pstMf, &pstAsr));

  memset(&stMock, 0, sizeof(stMock));
  memset(&stBe, 0, sizeof(stBe));
  stBe.pfLoad = yw__mock_asr_load2;
  stBe.pfTranscribe = yw__mock_asr_transcribe2;
  stBe.pfUnload = yw__mock_asr_unload2;
  stBe.pvBackendCtx = &stMock;
  YW_CHECK(DM_SUCCESS == yw_asr_svc_set_backend(pstAsr, &stBe));

  /* 1) 模型缺失时拒绝加载 */
  memset(&stWait, 0, sizeof(stWait));
  memset(&stJob, 0, sizeof(stJob));
  stJob.u64UtterID = 1u;
  stJob.pstOwnedPcm = yw__make_pcm(1u, 16000u, 5000);
  YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_done, &stWait));
  yw__spin_asr(&stWait, 1u);
  YW_CHECK(YW_ERR_MODEL_MISSING == stWait.iLastErr);
  YW_CHECK(DM_FALSE == yw_asr_svc_is_loaded(pstAsr));
  YW_CHECK(0u == stMock.u32LoadCalls);

  /* 2) TC-E2E-01：< 300ms (200ms) 与 2s 纯静音短路返回 YW_ERR_VOICE_EMPTY，0 引擎调用 */
  memset(&stWait, 0, sizeof(stWait));
  stJob.u64UtterID = 2u;
  stJob.pstOwnedPcm = yw__make_pcm(2u, 3200u, 5000); /* 200ms */
  YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_done, &stWait));
  yw__spin_asr(&stWait, 1u);
  YW_CHECK(YW_ERR_VOICE_EMPTY == stWait.iLastErr);

  memset(&stWait, 0, sizeof(stWait));
  stJob.u64UtterID = 3u;
  stJob.pstOwnedPcm = yw__make_pcm(3u, 32000u, 0); /* 2s 纯静音 */
  YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_done, &stWait));
  yw__spin_asr(&stWait, 1u);
  YW_CHECK(YW_ERR_VOICE_EMPTY == stWait.iLastErr);
  YW_CHECK(0u == stMock.u32LoadCalls);

  /* 写入合法模型文件 */
  (void)snprintf(acVadPath, sizeof(acVadPath), "%s/silero_vad.onnx", acDir);
  (void)snprintf(acAsrPath, sizeof(acAsrPath), "%s/model.int8.onnx", acDir);
  (void)snprintf(acTokPath, sizeof(acTokPath), "%s/tokens.txt", acDir);
  YW_CHECK(DM_OK == dm_fs_write_atomic(acVadPath, au8Vad, sizeof(au8Vad), 0600));
  YW_CHECK(DM_OK == dm_fs_write_atomic(acAsrPath, au8Asr, sizeof(au8Asr), 0600));
  YW_CHECK(DM_OK == dm_fs_write_atomic(acTokPath, pcTok, strlen(pcTok), 0600));

  /* 3) 正常转写 + SenseVoice 标签清洗 + 专名透传 */
  memset(&stWait, 0, sizeof(stWait));
  stJob.u64UtterID = 4u;
  stJob.pstOwnedPcm = yw__make_pcm(4u, 16000u, 5000);
  stJob.pcHotwords = "一苇, DM_simple";
  YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_done, &stWait));
  yw__spin_asr(&stWait, 1u);
  YW_CHECK(DM_SUCCESS == stWait.iLastErr);
  YW_CHECK(0 == strcmp(stWait.acLastText, "你好，一苇"));
  YW_CHECK(0 == strcmp(stMock.acLastHotwords, "一苇, DM_simple"));
  YW_CHECK(DM_TRUE == yw_asr_svc_is_loaded(pstAsr));
  YW_CHECK((1u == stMock.u32LoadCalls) && (0u == stMock.u32UnloadCalls));

  /* 3b) YW-025 回归：连续变更 pcHotwords 不得触发引擎重建/重载 */
  memset(&stWait, 0, sizeof(stWait));
  stJob.u64UtterID = 41u;
  stJob.pstOwnedPcm = yw__make_pcm(41u, 16000u, 5000);
  stJob.pcHotwords = "Antigravity, Chromium, Electron";
  YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_done, &stWait));
  yw__spin_asr(&stWait, 1u);
  YW_CHECK(DM_SUCCESS == stWait.iLastErr);
  YW_CHECK(0 == strcmp(stMock.acLastHotwords, "Antigravity, Chromium, Electron"));
  YW_CHECK((1u == stMock.u32LoadCalls) && (0u == stMock.u32UnloadCalls));

  /* 4) TC-E2E-03：<|nospeech|> 返回 YW_ERR_VOICE_NOISE */
  stMock.iReturnNoSpeech = 1;
  memset(&stWait, 0, sizeof(stWait));
  stJob.u64UtterID = 5u;
  stJob.pstOwnedPcm = yw__make_pcm(5u, 16000u, 5000);
  stJob.pcHotwords = NULL;
  YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_done, &stWait));
  yw__spin_asr(&stWait, 1u);
  YW_CHECK(YW_ERR_VOICE_NOISE == stWait.iLastErr);
  stMock.iReturnNoSpeech = 0;

  /* 5) M-02 / D-03：已加载推理中途并发发 model_delete -> 严守单线程串行卸载 0 UAF */
  stMock.u32TranscribeDelayMs = 8u;
  memset(&stWait, 0, sizeof(stWait));
  memset(&stDelWait, 0, sizeof(stDelWait));
  for (u32I = 0u; u32I < 6u; u32I++)
  {
    stJob.u64UtterID = 100u + (uint64)u32I;
    stJob.pstOwnedPcm = yw__make_pcm(stJob.u64UtterID, 16000u, 5000);
    stJob.pcHotwords = "一苇";
    YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_done, &stWait));
  }
  YW_CHECK(DM_SUCCESS == yw_asr_svc_on_model_delete_async(pstAsr, YW_ASR_MANIFEST_MODEL_ID,
                                                          yw__on_asr_done, &stDelWait));
  for (u32I = 0u; u32I < 3u; u32I++)
  {
    stJob.u64UtterID = 200u + (uint64)u32I;
    stJob.pstOwnedPcm = yw__make_pcm(stJob.u64UtterID, 16000u, 5000);
    stJob.pcHotwords = NULL;
    YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_done, &stWait));
  }
  yw__spin_asr(&stWait, 9u);
  yw__spin_asr(&stDelWait, 1u);
  YW_CHECK(6u == stWait.u32OkCnt);
  YW_CHECK(3u == stWait.u32MissingCnt);
  YW_CHECK(DM_SUCCESS == stDelWait.iLastErr);
  YW_CHECK(0u == stMock.u32ConcurrentViolation);
  YW_CHECK(DM_FALSE == yw_asr_svc_is_loaded(pstAsr));
  YW_CHECK(stMock.u32UnloadCalls >= 1u);

  /* 6) 队列饱和（>16 条在途）返回 DM_BUSY 且 pstOwnedPcm 仍被自动释放 0 泄漏 */
  stMock.u32TranscribeDelayMs = 30u;
  YW_CHECK(DM_OK == dm_fs_write_atomic(acAsrPath, au8Asr, sizeof(au8Asr), 0600));
  YW_CHECK(DM_OK == dm_fs_write_atomic(acTokPath, pcTok, strlen(pcTok), 0600));
  memset(&stWait, 0, sizeof(stWait));
  {
    uint32 u32Enqueued = 0u;
    uint32 u32Busy = 0u;
    for (u32I = 0u; u32I < 24u; u32I++)
    {
      int iRc = DM_SUCCESS;
      stJob.u64UtterID = 300u + (uint64)u32I;
      stJob.pstOwnedPcm = yw__make_pcm(stJob.u64UtterID, 16000u, 5000);
      stJob.pcHotwords = NULL;
      iRc = yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_done, &stWait);
      if (DM_SUCCESS == iRc)
      {
        u32Enqueued++;
      }
      else if (DM_BUSY == iRc)
      {
        u32Busy++;
      }
    }
    YW_CHECK(u32Enqueued > 0u);
    YW_CHECK(u32Busy > 0u);
    yw__spin_asr(&stWait, u32Enqueued);
  }

  /* 7) 最终停录任务（bPartial=DM_FALSE）入队时立即清空队列中积压的过期增量任务（bPartial=DM_TRUE）
   */
  stMock.u32TranscribeDelayMs = 45u;
  {
    uint32 u32CallsBefore = stMock.u32TranscribeCalls;
    yw_asr_wait_st stPartialWait;
    yw_asr_wait_st stFinalWait;
    memset(&stPartialWait, 0, sizeof(stPartialWait));
    memset(&stFinalWait, 0, sizeof(stFinalWait));

    /* 先塞 1 个在途慢任务占住 worker，再塞 4 个排队的 bPartial=DM_TRUE 增量任务 */
    memset(&stJob, 0, sizeof(stJob));
    stJob.u64UtterID = 400u;
    stJob.pstOwnedPcm = yw__make_pcm(400u, 16000u, 5000);
    stJob.bPartial = DM_TRUE;
    YW_CHECK(DM_SUCCESS ==
             yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_done, &stPartialWait));
    dm_sleep(10u); /* 等 worker 取出第 1 个任务进入慢推理 */

    for (u32I = 0u; u32I < 4u; u32I++)
    {
      stJob.u64UtterID = 401u + (uint64)u32I;
      stJob.pstOwnedPcm = yw__make_pcm(stJob.u64UtterID, 16000u, 5000);
      stJob.bPartial = DM_TRUE;
      YW_CHECK(DM_SUCCESS ==
               yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_done, &stPartialWait));
    }

    /* 提交最终停录任务：立即清理队列里那 4 条积压增量任务并立刻执行 */
    stJob.u64UtterID = 499u;
    stJob.pstOwnedPcm = yw__make_pcm(499u, 16000u, 5000);
    stJob.bPartial = DM_FALSE;
    YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_done, &stFinalWait));

    yw__spin_asr(&stFinalWait, 1u);
    YW_CHECK(DM_SUCCESS == stFinalWait.iLastErr);
    YW_CHECK(499u == stFinalWait.u64LastUtter);
    /* 最多只执行了第 1 个在途任务 + 最终停录任务，绝不会把 4 条积压增量全跑完 */
    YW_CHECK((stMock.u32TranscribeCalls - u32CallsBefore) <= 2u);
  }

  /* 8) 语音语言三档切换（0=自动, 1=中文, 2=英文，非法值拒收；已加载态切换自动异步卸载待重载） */
  YW_CHECK(YW_VOICE_LANG_AUTO == yw_asr_svc_language_get(pstAsr));
  YW_CHECK(DM_INVALID == yw_asr_svc_set_language(pstAsr, 3u));
  YW_CHECK(DM_SUCCESS == yw_asr_svc_set_language(pstAsr, YW_VOICE_LANG_ZH));
  YW_CHECK(YW_VOICE_LANG_ZH == yw_asr_svc_language_get(pstAsr));
  for (u32I = 0u; (u32I < 80u) && (DM_TRUE == yw_asr_svc_is_loaded(pstAsr)); u32I++)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    dm_sleep(5u);
  }
  YW_CHECK(DM_FALSE == yw_asr_svc_is_loaded(pstAsr));
  YW_CHECK(DM_SUCCESS == yw_asr_svc_set_language(pstAsr, YW_VOICE_LANG_EN));
  YW_CHECK(YW_VOICE_LANG_EN == yw_asr_svc_language_get(pstAsr));

  /* 9) 流式 Zipformer 能力探测与安全重置/缺模型拒载（0 内存泄漏） */
  YW_CHECK(DM_FALSE == yw_asr_svc_has_streaming(pstAsr));
  YW_CHECK(DM_SUCCESS == yw_asr_svc_stream_reset_async(pstAsr, 777u));
  {
    yw_asr_stream_chunk_st stStreamChunk;
    yw_asr_wait_st stStreamWait;
    memset(&stStreamChunk, 0, sizeof(stStreamChunk));
    memset(&stStreamWait, 0, sizeof(stStreamWait));
    stStreamChunk.u64UtterID = 778u;
    stStreamChunk.pstOwnedChunk = yw__make_pcm(778u, 1600u, 3000);
    stStreamChunk.bFinal = DM_TRUE;
    YW_CHECK(DM_SUCCESS ==
             yw_asr_svc_stream_feed_async(pstAsr, &stStreamChunk, yw__on_asr_done, &stStreamWait));
    yw__spin_asr(&stStreamWait, 1u);
    YW_CHECK(DM_SUCCESS != stStreamWait.iLastErr);
  }

  yw_asr_svc_destroy(pstAsr);
  YW_CHECK(0u == stMock.u32InvariantErrors);
  YW_CHECK(0u == stMock.u32ConcurrentViolation);
  yw_manifest_destroy(pstMf);
  (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
  (void)dm_fs_rm_rf(acDir);

  memset(&stAudioStat, 0, sizeof(stAudioStat));
  memset(&stAsrStat, 0, sizeof(stAsrStat));
  memset(&stMfStat, 0, sizeof(stMfStat));
  dm_mem_tag_stat(YW_MEM_TAG_AUDIO, &stAudioStat);
  dm_mem_tag_stat(YW_MEM_TAG_ASR, &stAsrStat);
  dm_mem_tag_stat(YW_MEM_TAG_MANIFEST, &stMfStat);
  YW_CHECK(0u == stAudioStat.u64LiveBlocks);
  YW_CHECK(0u == stAsrStat.u64LiveBlocks);
  YW_CHECK(0u == stMfStat.u64LiveBlocks);
  YW_CHECK(0u == dm_mem_bad_free_count());
  return;
}

static void yw__test_stream_text_clean_case(void)
{
  char acOut[256] = {0};

  YW_CHECK(DM_SUCCESS == yw_asr_clean_stream_text("EXCUSE ME", acOut, sizeof(acOut)));
  YW_CHECK(0 == strcmp(acOut, "excuse me"));

  YW_CHECK(DM_SUCCESS == yw_asr_clean_stream_text("COME UP TO", acOut, sizeof(acOut)));
  YW_CHECK(0 == strcmp(acOut, "come up to"));

  YW_CHECK(DM_SUCCESS == yw_asr_clean_stream_text("你 好  HELLO  WORLD", acOut, sizeof(acOut)));
  YW_CHECK(0 == strcmp(acOut, "你好hello world"));

  YW_CHECK(DM_SUCCESS == yw_asr_clean_stream_text("  测试  A  UP TO  ME  ", acOut, sizeof(acOut)));
  YW_CHECK(0 == strcmp(acOut, "测试a up to me"));

  YW_CHECK(DM_SUCCESS == yw_asr_clean_stream_text("DON'T STOP", acOut, sizeof(acOut)));
  YW_CHECK(0 == strcmp(acOut, "don't stop"));

  YW_CHECK(DM_SUCCESS == yw_asr_clean_stream_text("GitHub macOS", acOut, sizeof(acOut)));
  YW_CHECK(0 == strcmp(acOut, "GitHub macOS"));

  YW_CHECK(YW_ERR_VOICE_EMPTY == yw_asr_clean_stream_text("   \t\r\n", acOut, sizeof(acOut)));
  return;
}

static void yw__test_mic_device_select_and_cfg(void)
{
  yw_audio_dev_info_st astMock[3];
  yw_audio_dev_info_st astReal[YW_AUDIO_DEV_MAX];
  uint32 u32RealCnt = 0u;
  yw_audio_cap_t *pstCap = NULL;
  char acBuf[YW_AUDIO_DEV_NAME_CAP];
  yw_cfg_st stCfg;
  yw_cfg_st stLoaded;
  char acDir[256] = {0};
  char acPath[320] = {0};
  dm_mem_tag_stat_st stAudioStat;
  dm_mem_tag_stat_st stCfgStat;

  memset(astMock, 0, sizeof(astMock));
  (void)snprintf(astMock[0].acName, sizeof(astMock[0].acName), "%s", "Mac mini Microphone");
  astMock[0].bIsDefault = DM_TRUE;
  (void)snprintf(astMock[1].acName, sizeof(astMock[1].acName), "%s", "DJI Mic Mini RX");
  astMock[1].bIsDefault = DM_FALSE;
  (void)snprintf(astMock[2].acName, sizeof(astMock[2].acName), "%s", "USB Audio Codec");
  astMock[2].bIsDefault = DM_FALSE;

  /* 1. 精确 / 前缀 / 子串匹配与拔掉离线回退 (-1) */
  YW_CHECK(-1 == yw_audio_cap_match_device(astMock, 3u, ""));
  YW_CHECK(-1 == yw_audio_cap_match_device(astMock, 3u, NULL));
  YW_CHECK(1 == yw_audio_cap_match_device(astMock, 3u, "DJI Mic Mini RX"));
  YW_CHECK(1 == yw_audio_cap_match_device(astMock, 3u, "DJI Mic"));
  YW_CHECK(2 == yw_audio_cap_match_device(astMock, 3u, "Audio Codec"));
  YW_CHECK(-1 == yw_audio_cap_match_device(astMock, 3u, "Unplugged Headset"));

  /* 2. 采集器优先设备名存取与真实硬件枚举不崩溃/0泄漏 */
  YW_CHECK(DM_SUCCESS == yw_audio_cap_create(&pstCap));
  yw_audio_cap_device_get(pstCap, acBuf, sizeof(acBuf));
  YW_CHECK('\0' == acBuf[0]);
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_device(pstCap, "DJI Mic Mini RX"));
  yw_audio_cap_device_get(pstCap, acBuf, sizeof(acBuf));
  YW_CHECK(0 == strcmp(acBuf, "DJI Mic Mini RX"));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_device(pstCap, ""));
  yw_audio_cap_device_get(pstCap, acBuf, sizeof(acBuf));
  YW_CHECK('\0' == acBuf[0]);
  yw_audio_cap_destroy(pstCap);
  (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);

  YW_CHECK(DM_SUCCESS == yw_audio_cap_list_devices(astReal, YW_AUDIO_DEV_MAX, &u32RealCnt));
  YW_CHECK(u32RealCnt <= YW_AUDIO_DEV_MAX);

  /* 3. config.json 持久化 voice_mic_device 与 voice_float_btn 往返一致 */
  (void)snprintf(acDir, sizeof(acDir), "/tmp/yw_test_mic_cfg_%llu",
                 (unsigned long long)dm_hrtime());
  (void)dm_fs_mkdir_p(acDir, 0700);
  (void)snprintf(acPath, sizeof(acPath), "%s/config.json", acDir);

  yw_cfg_init_defaults(&stCfg, acDir);
  YW_CHECK(('\0' == stCfg.acVoiceMicDevice[0]) && (DM_TRUE == stCfg.bVoiceFloatBtn));
  (void)snprintf(stCfg.acVoiceMicDevice, sizeof(stCfg.acVoiceMicDevice), "%s", "DJI Mic Mini RX");
  stCfg.bVoiceFloatBtn = DM_FALSE;
  YW_CHECK(DM_SUCCESS == yw_cfg_save(acPath, &stCfg));
  YW_CHECK(DM_SUCCESS == yw_cfg_load(acPath, acDir, &stLoaded));
  YW_CHECK(0 == strcmp(stLoaded.acVoiceMicDevice, "DJI Mic Mini RX"));
  YW_CHECK(DM_FALSE == stLoaded.bVoiceFloatBtn);
  yw_cfg_wipe(&stCfg);
  yw_cfg_wipe(&stLoaded);
  (void)dm_fs_rm_rf(acDir);

  memset(&stAudioStat, 0, sizeof(stAudioStat));
  dm_mem_tag_stat(YW_MEM_TAG_AUDIO, &stAudioStat);
  YW_CHECK(0u == stAudioStat.u64LiveBlocks);
  memset(&stCfgStat, 0, sizeof(stCfgStat));
  dm_mem_tag_stat(YW_MEM_TAG_CFG, &stCfgStat);
  YW_CHECK(0u == stCfgStat.u64LiveBlocks);
  return;
}

static int yw__find_worker_exe(dm_out char *pcOut, dm_in size_t uCap)
{
  char acSelf[1024] = {0};
  size_t uLen = sizeof(acSelf);
  char *pcSlash = NULL;
  char *pcParent = NULL;

  if (0 != dm_exepath(acSelf, &uLen))
  {
    return DM_NOT_FOUND;
  }
  pcSlash = strrchr(acSelf, '/');
  if (NULL == pcSlash)
  {
    pcSlash = strrchr(acSelf, '\\');
  }
  if (NULL == pcSlash)
  {
    return DM_NOT_FOUND;
  }
  *pcSlash = '\0';
  pcParent = strrchr(acSelf, '/');
  if (NULL == pcParent)
  {
    pcParent = strrchr(acSelf, '\\');
  }
  if (NULL == pcParent)
  {
    return DM_NOT_FOUND;
  }
  *pcParent = '\0';
#if defined(_WIN32)
  (void)snprintf(pcOut, uCap, "%s/src/yiwei_d.exe", acSelf);
#else
  (void)snprintf(pcOut, uCap, "%s/src/yiwei_d", acSelf);
#endif
  {
    FILE *fp = fopen(pcOut, "rb");
    if (NULL == fp)
    {
      return DM_NOT_FOUND;
    }
    (void)fclose(fp);
  }
  return DM_SUCCESS;
}

static void yw__write_dummy_file(dm_in const char *pcPath)
{
  FILE *fp = fopen(pcPath, "wb");
  if (NULL != fp)
  {
    (void)fwrite("yw", 1u, 2u, fp);
    (void)fclose(fp);
  }
  return;
}

typedef struct yw_test_worker_done
{
  bool_t bDone;
  int iErr;
} yw_test_worker_done_st;

static void yw__test_worker_done_cb(dm_in uint64 u64UtterID, dm_in int iErr,
                                    dm_in const char *pcRawText, dm_io void *pvUser)
{
  yw_test_worker_done_st *pst = (yw_test_worker_done_st *)pvUser;

  (void)u64UtterID;
  (void)pcRawText;
  if (NULL != pst)
  {
    pst->iErr = iErr;
    pst->bDone = DM_TRUE;
  }
  return;
}

static void yw__test_qwen3_hotwords_and_overlap(void)
{
  char acOut[512] = {0};
  uint32 u32Cnt = 0u;
  char acTmpDir[256] = {0};
  char acQwenDir[320] = {0};
  char acTokDir[360] = {0};
  char acFile[400] = {0};
  char acResolved[320] = {0};
  const char *pcRawHw = "F20, 全局截了，Antigravity、Yiwei\n"
                        "F20, K8s, Docker, CMake, Clang, SQLite, "
                        "Qwen3, Sherpa, ONNX, MacOS, Swift, ObjC, "
                        "Rust, Python, GoLang, Extra16, Extra17";
  yw_audio_cap_t *pstCap = NULL;
  yw_test_audio_cfg_st stCfg = {0u, 20u, 800u, 1800, 1u};
  yw_audio_backend_st stBe;
  yw_audio_drain_opt_st stOpt;
  yw_pcm_buf_st *pstChunk = NULL;
  yw_pcm_buf_st *pstTail = NULL;
  int i = 0;

  memset(&stBe, 0, sizeof(stBe));
  stBe.pfOpen = yw__test_audio_open;
  stBe.pfStart = yw__test_audio_start;
  stBe.pfStopClose = yw__test_audio_stop_close;
  stBe.pvBackendCtx = &stCfg;

  /* 1. 热词格式归一化、去重与硬上限 <= 15 词 */
  YW_CHECK(DM_SUCCESS == yw_asr_format_qwen3_hotwords(pcRawHw, acOut, sizeof(acOut), &u32Cnt));
  YW_CHECK(YW_ASR_HOTWORD_MAX_ITEMS == u32Cnt);
  YW_CHECK(NULL != strstr(acOut, "F20"));
  YW_CHECK(NULL != strstr(acOut, "全局截了"));
  YW_CHECK(NULL == strstr(acOut, "Extra16"));
  YW_CHECK(NULL == strstr(acOut, "Extra17"));
  YW_CHECK(DM_SUCCESS == yw_asr_format_qwen3_hotwords("", acOut, sizeof(acOut), &u32Cnt));
  YW_CHECK((0u == u32Cnt) && ('\0' == acOut[0]));

  /* 2. Qwen3 模型目录探测（缺文件 -> YW_ERR_MODEL_MISSING，齐备 -> DM_SUCCESS） */
  yw__make_tmp_dir("qwen3_dir", acTmpDir, sizeof(acTmpDir));
  YW_CHECK(YW_ERR_MODEL_MISSING ==
           yw_asr_resolve_qwen3_dir(acTmpDir, acResolved, sizeof(acResolved)));
  (void)snprintf(acQwenDir, sizeof(acQwenDir), "%s/%s", acTmpDir, YW_ASR_QWEN3_DIR_NAME);
  (void)snprintf(acTokDir, sizeof(acTokDir), "%s/tokenizer", acQwenDir);
  YW_CHECK(DM_OK == dm_fs_mkdir_p(acTokDir, 0700));
  (void)snprintf(acFile, sizeof(acFile), "%s/conv_frontend.onnx", acQwenDir);
  yw__write_dummy_file(acFile);
  (void)snprintf(acFile, sizeof(acFile), "%s/encoder.int8.onnx", acQwenDir);
  yw__write_dummy_file(acFile);
  (void)snprintf(acFile, sizeof(acFile), "%s/decoder.int8.onnx", acQwenDir);
  yw__write_dummy_file(acFile);
  YW_CHECK(YW_ERR_MODEL_MISSING ==
           yw_asr_resolve_qwen3_dir(acTmpDir, acResolved, sizeof(acResolved)));
  (void)snprintf(acFile, sizeof(acFile), "%s/vocab.json", acTokDir);
  yw__write_dummy_file(acFile);
  YW_CHECK(DM_SUCCESS == yw_asr_resolve_qwen3_dir(acTmpDir, acResolved, sizeof(acResolved)));
  YW_CHECK(0 == strcmp(acResolved, acQwenDir));
  (void)dm_fs_rm_rf(acTmpDir);

  /* 3. 带 0.35s (5600 采样点) 重叠保留的分段弹出 */
  YW_CHECK(DM_SUCCESS == yw_audio_cap_create(&pstCap));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_backend(pstCap, &stBe));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_start_async(pstCap, 77u));
  for (i = 0; i < 60; i++)
  {
    memset(&stOpt, 0, sizeof(stOpt));
    stOpt.u64UtterID = 77u;
    stOpt.uMinSamples = 16000u;
    stOpt.uMaxSamples = 16000u;
    stOpt.uKeepTailSamples = 5600u;
    if (DM_SUCCESS == yw_audio_cap_drain_opt(pstCap, &stOpt, &pstChunk))
    {
      break;
    }
    dm_sleep(5u);
  }
  YW_CHECK((NULL != pstChunk) && (16000u == pstChunk->uSampleCount));
  yw_pcm_buf_free(pstChunk);
  YW_CHECK(DM_SUCCESS == yw_audio_cap_drain_pcm(pstCap, 77u, 5600u, 5600u, &pstTail));
  YW_CHECK((NULL != pstTail) && (5600u == pstTail->uSampleCount));
  yw_pcm_buf_free(pstTail);
  YW_CHECK(DM_SUCCESS == yw_audio_cap_cancel_async(pstCap, 77u));
  yw_audio_cap_destroy(pstCap);
  (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
  return;
}

static void yw__test_voice_worker_pool_lifecycle(void)
{
  char acExe[1024] = {0};
  char acEmptyDir[256] = {0};
  const char *apcArgs[5] = {NULL, NULL, NULL, NULL, NULL};
  yw_plat_proc_opt_st stProcOpt;
  yw_plat_pipe_proc_t *pstProc = NULL;
  uint8 au8Req[20] = {0};
  uint8 au8Rep[12] = {0};
  bool_t bAlive = DM_FALSE;
  yw_manifest_t *pstMf = NULL;
  yw_asr_svc_t *pstAsr = NULL;
  yw_pcm_buf_st *pstPcm = NULL;
  yw_asr_job_st stJob;
  yw_test_worker_done_st stDone;
  int64 i64Pid = -1;
  dm_mem_tag_stat_st stPlatStat;
  dm_mem_tag_stat_st stAsrStat;
  int i = 0;

  yw__make_tmp_dir("worker_pool", acEmptyDir, sizeof(acEmptyDir));

  /* 1. 直接拉起 yiwei_d --voice-worker 验证二进制帧 SHUTDOWN 与干净退出 */
  if (DM_SUCCESS == yw__find_worker_exe(acExe, sizeof(acExe)))
  {
    apcArgs[0] = acExe;
    apcArgs[1] = "--voice-worker";
    apcArgs[2] = "--model-dir";
    apcArgs[3] = acEmptyDir;
    apcArgs[4] = NULL;
    memset(&stProcOpt, 0, sizeof(stProcOpt));
    stProcOpt.pcExePath = acExe;
    stProcOpt.ppcArgv = apcArgs;
    stProcOpt.bKillWithParent = DM_TRUE;
    stProcOpt.bRedirectNull = DM_TRUE;
    YW_CHECK(DM_SUCCESS == yw_plat_pipe_proc_spawn(&stProcOpt, &pstProc));
    YW_CHECK((NULL != pstProc) && (DM_SUCCESS == yw_plat_pipe_proc_pid(pstProc, &i64Pid)) &&
             (i64Pid > 0));
    YW_CHECK((DM_SUCCESS == yw_plat_pipe_proc_is_alive(pstProc, &bAlive)) && (DM_TRUE == bAlive));

    /* magic=0x59575657 (LE: 57 56 57 59), op=3 (SHUTDOWN), flags/hw/samples=0 */
    au8Req[0] = 0x57u;
    au8Req[1] = 0x56u;
    au8Req[2] = 0x57u;
    au8Req[3] = 0x59u;
    au8Req[4] = 3u;
    YW_CHECK(DM_SUCCESS == yw_plat_pipe_proc_write(pstProc, au8Req, sizeof(au8Req)));
    YW_CHECK(DM_SUCCESS == yw_plat_pipe_proc_read(pstProc, au8Rep, sizeof(au8Rep)));
    YW_CHECK((0x57u == au8Rep[0]) && (0x56u == au8Rep[1]) && (0x57u == au8Rep[2]) &&
             (0x59u == au8Rep[3]) && (0u == au8Rep[4]) && (0u == au8Rep[8]));
    yw_plat_pipe_proc_destroy(pstProc);
    pstProc = NULL;
    i64Pid = -1;

    /* 2. 通过 yw_asr_svc 默认热池提交任务（缺模型干净返回 YW_ERR_MODEL_MISSING，再卸载退出） */
    YW_CHECK(DM_SUCCESS == yw_manifest_create(acEmptyDir, &pstMf));
    YW_CHECK(DM_SUCCESS == yw_asr_svc_create(pstMf, &pstAsr));
    YW_CHECK(DM_SUCCESS == yw_asr_svc_set_worker_exe(pstAsr, acExe));
    YW_CHECK(DM_SUCCESS == yw_asr_svc_set_model_dir(pstAsr, acEmptyDir));
    YW_CHECK(DM_FALSE == yw_asr_svc_has_streaming(pstAsr));

    pstPcm = yw_pcm_buf_alloc(88u, 8000u);
    YW_CHECK(NULL != pstPcm);
    yw__fill_tone(pstPcm->pi16Samples, 8000u, 1500);
    pstPcm->uSampleCount = 8000u;
    pstPcm->u32DurationMs = 500u;

    memset(&stJob, 0, sizeof(stJob));
    stJob.u64UtterID = 88u;
    stJob.pstOwnedPcm = pstPcm;
    stJob.pcHotwords = "F20,全局截了";
    stJob.bPartial = DM_FALSE;
    memset(&stDone, 0, sizeof(stDone));
    YW_CHECK(DM_SUCCESS ==
             yw_asr_svc_submit_async(pstAsr, &stJob, yw__test_worker_done_cb, &stDone));
    for (i = 0; (i < 200) && (DM_FALSE == stDone.bDone); i++)
    {
      (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
      dm_sleep(10u);
    }
    YW_CHECK(DM_TRUE == stDone.bDone);
    YW_CHECK(YW_ERR_MODEL_MISSING == stDone.iErr);

    YW_CHECK(DM_SUCCESS == yw_asr_svc_unload_async(pstAsr));
    for (i = 0; i < 60; i++)
    {
      (void)yw_asr_svc_worker_pid(pstAsr, &i64Pid);
      if (0 == i64Pid)
      {
        break;
      }
      dm_sleep(10u);
    }
    YW_CHECK(0 == i64Pid);
    YW_CHECK(DM_FALSE == yw_asr_svc_is_loaded(pstAsr));

    yw_asr_svc_destroy(pstAsr);
    yw_manifest_destroy(pstMf);
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
  }

  (void)dm_fs_rm_rf(acEmptyDir);
  memset(&stPlatStat, 0, sizeof(stPlatStat));
  dm_mem_tag_stat(YW_MEM_TAG_PLAT, &stPlatStat);
  YW_CHECK(0u == stPlatStat.u64LiveBlocks);
  memset(&stAsrStat, 0, sizeof(stAsrStat));
  dm_mem_tag_stat(YW_MEM_TAG_ASR, &stAsrStat);
  YW_CHECK(0u == stAsrStat.u64LiveBlocks);
  return;
}

static double yw__calc_rms(dm_in const int16 *pi16Buf, dm_in size_t uStart, dm_in size_t uCount)
{
  double dSum = 0.0;
  size_t uI = 0u;

  if ((NULL == pi16Buf) || (0u == uCount))
  {
    return 0.0;
  }
  for (uI = 0u; uI < uCount; uI++)
  {
    double dV = (double)pi16Buf[uStart + uI];
    dSum += dV * dV;
  }
  return sqrt(dSum / (double)uCount);
}

static void yw__fill_sine(dm_out int16 *pi16Buf, dm_in size_t uCount, dm_in double dFreqHz,
                          dm_in double dAmp)
{
  size_t uI = 0u;
  const double dTwoPi = 6.28318530717958647692;

  for (uI = 0u; uI < uCount; uI++)
  {
    double dV = dAmp * sin((dTwoPi * dFreqHz * (double)uI) / (double)YW_AUDIO_SAMPLE_RATE);
    pi16Buf[uI] = (int16)((dV >= 0.0) ? (dV + 0.5) : (dV - 0.5));
  }
  return;
}

typedef struct yw_pass_be_ctx
{
  const int16 *pi16Samples;
  size_t uCount;
  yw_audio_pcm_push_cb pfOnPcm;
  void *pvSink;
  uint8 u8LevelDuring;
} yw_pass_be_ctx_st;

static int yw__pass_be_open(dm_in uint32 u32SampleRate, dm_in yw_audio_pcm_push_cb pfOnPcm,
                            dm_io void *pvSink, dm_io void *pvCtx, dm_out void **ppvDevOut)
{
  yw_pass_be_ctx_st *pstCtx = (yw_pass_be_ctx_st *)pvCtx;
  (void)u32SampleRate;
  pstCtx->pfOnPcm = pfOnPcm;
  pstCtx->pvSink = pvSink;
  *ppvDevOut = pstCtx;
  return DM_SUCCESS;
}

static int yw__pass_be_start(dm_io void *pvDev)
{
  yw_pass_be_ctx_st *pstCtx = (yw_pass_be_ctx_st *)pvDev;
  size_t uOff = 0u;

  while (uOff < pstCtx->uCount)
  {
    size_t uStep = ((pstCtx->uCount - uOff) < 320u) ? (pstCtx->uCount - uOff) : 320u;
    pstCtx->pfOnPcm(pstCtx->pi16Samples + uOff, uStep, pstCtx->pvSink);
    uOff += uStep;
  }
  pstCtx->u8LevelDuring = yw_audio_cap_level_get((const yw_audio_cap_t *)pstCtx->pvSink);
  return DM_SUCCESS;
}

static void yw__pass_be_stop_close(dm_io void *pvDev)
{
  (void)pvDev;
  return;
}

static void yw__test_audio_lossless_passthrough(void)
{
  static int16 s_ai16Quiet[8000];
  static int16 s_ai16Normal[4000];
  yw_audio_cap_t *pstCap = NULL;
  yw_pass_be_ctx_st stBeCtx;
  yw_audio_backend_st stBe;
  yw_audio_wait_st stRec;
  dm_mem_tag_stat_st stAudioStat;
  double dInRms = 0.0;
  double dOutRms = 0.0;

  /* 1) 小声说话（-42 dBFS：1kHz 峰幅 368 / RMS≈260）+ 低频 30Hz 同样 0 衰减原样直通 */
  yw__fill_sine(s_ai16Quiet, 4000u, 1000.0, 368.0);
  yw__fill_sine(s_ai16Quiet + 4000u, 4000u, 30.0, 368.0);

  YW_CHECK(DM_SUCCESS == yw_audio_cap_create(&pstCap));
  memset(&stBeCtx, 0, sizeof(stBeCtx));
  stBeCtx.pi16Samples = s_ai16Quiet;
  stBeCtx.uCount = 8000u;
  memset(&stBe, 0, sizeof(stBe));
  stBe.pfOpen = yw__pass_be_open;
  stBe.pfStart = yw__pass_be_start;
  stBe.pfStopClose = yw__pass_be_stop_close;
  stBe.pvBackendCtx = &stBeCtx;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_backend(pstCap, &stBe));

  memset(&stRec, 0, sizeof(stRec));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_start_async(pstCap, 901u));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_stop_async(pstCap, 901u, yw__on_audio_done, &stRec));
  yw__spin_audio(&stRec);
  YW_CHECK((1 == stRec.iGotDone) && (DM_SUCCESS == stRec.iErr) && (NULL != stRec.pstBuf));
  if (NULL != stRec.pstBuf)
  {
    YW_CHECK(8000u == stRec.pstBuf->uSampleCount);
    YW_CHECK(0 == memcmp(stRec.pstBuf->pi16Samples, s_ai16Quiet, 8000u * sizeof(int16)));
    dInRms = yw__calc_rms(s_ai16Quiet, 0u, 8000u);
    dOutRms = yw__calc_rms(stRec.pstBuf->pi16Samples, 0u, 8000u);
    YW_CHECK((dInRms > 200.0) && (fabs(dOutRms - dInRms) < 1e-6));
    YW_CHECK(stBeCtx.u8LevelDuring > 0u);
    yw_pcm_buf_free(stRec.pstBuf);
    stRec.pstBuf = NULL;
  }

  /* 2) 正常说话电平（-18 dBFS：1kHz 峰幅 5800）同样逐样本原样无失真直通 */
  yw__fill_sine(s_ai16Normal, 4000u, 1000.0, 5800.0);
  stBeCtx.pi16Samples = s_ai16Normal;
  stBeCtx.uCount = 4000u;
  stBeCtx.u8LevelDuring = 0u;
  memset(&stRec, 0, sizeof(stRec));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_start_async(pstCap, 902u));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_stop_async(pstCap, 902u, yw__on_audio_done, &stRec));
  yw__spin_audio(&stRec);
  YW_CHECK((1 == stRec.iGotDone) && (DM_SUCCESS == stRec.iErr) && (NULL != stRec.pstBuf));
  if (NULL != stRec.pstBuf)
  {
    YW_CHECK(4000u == stRec.pstBuf->uSampleCount);
    YW_CHECK(0 == memcmp(stRec.pstBuf->pi16Samples, s_ai16Normal, 4000u * sizeof(int16)));
    YW_CHECK(stBeCtx.u8LevelDuring >= 80u);
    yw_pcm_buf_free(stRec.pstBuf);
    stRec.pstBuf = NULL;
  }

  yw_audio_cap_destroy(pstCap);
  (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
  memset(&stAudioStat, 0, sizeof(stAudioStat));
  dm_mem_tag_stat(YW_MEM_TAG_AUDIO, &stAudioStat);
  YW_CHECK(0u == stAudioStat.u64LiveBlocks);
  return;
}

static void yw__spy_put_u32(dm_out uint8 *pu8Dst, dm_in uint32 u32Val)
{
  pu8Dst[0] = (uint8)(u32Val & 0xFFu);
  pu8Dst[1] = (uint8)((u32Val >> 8u) & 0xFFu);
  pu8Dst[2] = (uint8)((u32Val >> 16u) & 0xFFu);
  pu8Dst[3] = (uint8)((u32Val >> 24u) & 0xFFu);
  return;
}

static uint32 yw__spy_get_u32(dm_in const uint8 *pu8Src)
{
  return ((uint32)pu8Src[0]) | ((uint32)pu8Src[1] << 8u) | ((uint32)pu8Src[2] << 16u) |
         ((uint32)pu8Src[3] << 24u);
}

static int yw__spy_send_resp(dm_in int iErr, dm_in const char *pcText)
{
  uint8 au8Hdr[12];
  uint32 u32Len = (NULL != pcText) ? (uint32)strlen(pcText) : 0u;

  yw__spy_put_u32(au8Hdr, 0x59575657u);
  yw__spy_put_u32(au8Hdr + 4u, (uint32)(int32)iErr);
  yw__spy_put_u32(au8Hdr + 8u, u32Len);
  if (DM_SUCCESS != yw_plat_proc_std_write(au8Hdr, sizeof(au8Hdr)))
  {
    return DM_IO;
  }
  if ((u32Len > 0u) && (DM_SUCCESS != yw_plat_proc_std_write(pcText, (size_t)u32Len)))
  {
    return DM_IO;
  }
  return DM_SUCCESS;
}

static int yw__spy_worker_main(void)
{
  uint8 au8Hdr[20];

  (void)yw_plat_proc_arm_parent_death_guard();
  for (;;)
  {
    uint32 u32Magic = 0u;
    uint32 u32Op = 0u;
    uint32 u32Flags = 0u;
    uint32 u32HwLen = 0u;
    uint32 u32Samples = 0u;

    if (DM_SUCCESS != yw_plat_proc_std_read(au8Hdr, sizeof(au8Hdr)))
    {
      break;
    }
    u32Magic = yw__spy_get_u32(au8Hdr);
    u32Op = yw__spy_get_u32(au8Hdr + 4u);
    u32Flags = yw__spy_get_u32(au8Hdr + 8u);
    u32HwLen = yw__spy_get_u32(au8Hdr + 12u);
    u32Samples = yw__spy_get_u32(au8Hdr + 16u);
    if (0x59575657u != u32Magic)
    {
      break;
    }
    if (3u == u32Op)
    {
      (void)yw__spy_send_resp(DM_SUCCESS, "");
      break;
    }
    if (1u == u32Op)
    {
      if (DM_SUCCESS != yw__spy_send_resp(DM_SUCCESS, ""))
      {
        break;
      }
      continue;
    }
    if (2u == u32Op)
    {
      size_t uPcmBytes = (size_t)u32Samples * sizeof(int16);
      uint8 au8Sink[1024];
      char acHw[256];
      char acOut[320];

      acHw[0] = '\0';
      if (u32HwLen > 0u)
      {
        size_t uReadHw = (u32HwLen < (sizeof(acHw) - 1u)) ? (size_t)u32HwLen : (sizeof(acHw) - 1u);
        size_t uRemHw = (size_t)u32HwLen - uReadHw;
        if (DM_SUCCESS != yw_plat_proc_std_read(acHw, uReadHw))
        {
          return 1;
        }
        acHw[uReadHw] = '\0';
        while (uRemHw > 0u)
        {
          size_t uStep = (uRemHw > sizeof(au8Sink)) ? sizeof(au8Sink) : uRemHw;
          if (DM_SUCCESS != yw_plat_proc_std_read(au8Sink, uStep))
          {
            return 1;
          }
          uRemHw -= uStep;
        }
      }
      while (uPcmBytes > 0u)
      {
        size_t uStep = (uPcmBytes > sizeof(au8Sink)) ? sizeof(au8Sink) : uPcmBytes;
        if (DM_SUCCESS != yw_plat_proc_std_read(au8Sink, uStep))
        {
          return 1;
        }
        uPcmBytes -= uStep;
      }
      if ('\0' != acHw[0])
      {
        (void)snprintf(acOut, sizeof(acOut), "flags=0x%02x|hw=%s", (unsigned int)u32Flags, acHw);
      }
      else
      {
        (void)snprintf(acOut, sizeof(acOut), "flags=0x%02x", (unsigned int)u32Flags);
      }
      if (DM_SUCCESS != yw__spy_send_resp(DM_SUCCESS, acOut))
      {
        break;
      }
      continue;
    }
    break;
  }
  return 0;
}

/* TC-L1-04 & TC-L1-05: 20B 帧头 u32Flags 语种位透传 + --voice-worker 切语种零卸载 */
static void yw__test_vw_lang_flags_and_zero_unload(void)
{
  char acSelf[1024] = {0};
  size_t uSelfLen = sizeof(acSelf);
  char acDir[512] = {0};
  char acQwenDir[560] = {0};
  char acTokDir[600] = {0};
  char acFile[640] = {0};
  yw_manifest_t *pstMf = NULL;
  yw_asr_svc_t *pstAsr = NULL;
  yw_asr_wait_st stWait;
  yw_asr_job_st stJob;
  int64 i64Pid0 = 0;
  int64 i64PidNow = 0;
  uint8 u8Lang = 0u;
  int iPart = 0;
  uint32 u32I = 0u;
  dm_mem_tag_stat_st stAsrStat;

  YW_CHECK(0 == dm_exepath(acSelf, &uSelfLen));
  yw__make_tmp_dir("vw_lang", acDir, sizeof(acDir));
  (void)snprintf(acQwenDir, sizeof(acQwenDir), "%s/%s", acDir, YW_ASR_QWEN3_DIR_NAME);
  (void)snprintf(acTokDir, sizeof(acTokDir), "%s/tokenizer", acQwenDir);
  YW_CHECK(DM_OK == dm_fs_mkdir_p(acTokDir, 0700));
  (void)snprintf(acFile, sizeof(acFile), "%s/conv_frontend.onnx", acQwenDir);
  yw__write_dummy_file(acFile);
  (void)snprintf(acFile, sizeof(acFile), "%s/encoder.int8.onnx", acQwenDir);
  yw__write_dummy_file(acFile);
  (void)snprintf(acFile, sizeof(acFile), "%s/decoder.int8.onnx", acQwenDir);
  yw__write_dummy_file(acFile);
  (void)snprintf(acFile, sizeof(acFile), "%s/vocab.json", acTokDir);
  yw__write_dummy_file(acFile);

  YW_CHECK(DM_SUCCESS == yw_manifest_create(acDir, &pstMf));
  YW_CHECK(DM_SUCCESS == yw_asr_svc_create(pstMf, &pstAsr));
  YW_CHECK(DM_SUCCESS == yw_asr_svc_set_worker_exe(pstAsr, acSelf));
  YW_CHECK(DM_SUCCESS == yw_asr_svc_set_model_dir(pstAsr, acDir));

  /* 预热拉起 --voice-worker，记录初始 PID */
  YW_CHECK(DM_SUCCESS == yw_asr_svc_prewarm_async(pstAsr));
  for (u32I = 0u; (u32I < 200u) && (DM_FALSE == yw_asr_svc_is_loaded(pstAsr)); u32I++)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    dm_sleep(10u);
  }
  YW_CHECK(DM_TRUE == yw_asr_svc_is_loaded(pstAsr));
  YW_CHECK((DM_SUCCESS == yw_asr_svc_worker_pid(pstAsr, &i64Pid0)) && (i64Pid0 > 0));

  /* 非法语种值 3 / 255 拒收且不破坏已加载热池 */
  YW_CHECK(DM_INVALID == yw_asr_svc_set_language(pstAsr, 3u));
  YW_CHECK(DM_INVALID == yw_asr_svc_set_language(pstAsr, 255u));
  YW_CHECK(DM_TRUE == yw_asr_svc_is_loaded(pstAsr));

  /* 遍历 bPartial ∈ {0,1} × u8VoiceLang ∈ {0=Auto,1=ZH,2=EN}：
   * 1) 切语种零卸载（u8Loaded 保持 DM_TRUE，PID 恒定不变）
   * 2) 20B 帧头 u32Flags bit 0 = PARTIAL，bit 1..2 = u8VoiceLang 精确透传 */
  for (u8Lang = 0u; u8Lang <= 2u; u8Lang++)
  {
    YW_CHECK(DM_SUCCESS == yw_asr_svc_set_language(pstAsr, u8Lang));
    YW_CHECK(u8Lang == yw_asr_svc_language_get(pstAsr));
    dm_sleep(20u);
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    YW_CHECK(DM_TRUE == yw_asr_svc_is_loaded(pstAsr));
    YW_CHECK((DM_SUCCESS == yw_asr_svc_worker_pid(pstAsr, &i64PidNow)) && (i64PidNow == i64Pid0));

    for (iPart = 0; iPart <= 1; iPart++)
    {
      char acExp[32];
      uint32 u32ExpFlags = ((0 != iPart) ? 0x01u : 0u) | (((uint32)u8Lang << 1u) & 0x06u);

      memset(&stWait, 0, sizeof(stWait));
      memset(&stJob, 0, sizeof(stJob));
      stJob.u64UtterID = (uint64)600u + ((uint64)u8Lang * 2u) + (uint64)(uint32)iPart;
      stJob.pstOwnedPcm = yw__make_pcm(stJob.u64UtterID, 8000u, 3000);
      stJob.bPartial = (0 != iPart) ? DM_TRUE : DM_FALSE;
      YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_done, &stWait));
      yw__spin_asr(&stWait, 1u);
      (void)snprintf(acExp, sizeof(acExp), "flags=0x%02x", (unsigned int)u32ExpFlags);
      YW_CHECK(DM_SUCCESS == stWait.iLastErr);
      YW_CHECK(0 == strcmp(stWait.acLastText, acExp));
      YW_CHECK((DM_SUCCESS == yw_asr_svc_worker_pid(pstAsr, &i64PidNow)) && (i64PidNow == i64Pid0));
    }
  }

  /* YW-025 回归：--voice-worker 连续变更不同 pcHotwords 保持同 PID 零重载且热词归一化透传 */
  {
    static const char *const s_apcRawHw[2] = {"F20, 全局截了，Antigravity、Yiwei\nF20",
                                              "一苇, Chromium, Electron"};
    static const char *const s_apcExpOut[2] = {"flags=0x04|hw=F20,全局截了,Antigravity,Yiwei",
                                               "flags=0x04|hw=一苇,Chromium,Electron"};
    uint32 u32H = 0u;

    for (u32H = 0u; u32H < 2u; u32H++)
    {
      memset(&stWait, 0, sizeof(stWait));
      memset(&stJob, 0, sizeof(stJob));
      stJob.u64UtterID = 700u + (uint64)u32H;
      stJob.pstOwnedPcm = yw__make_pcm(stJob.u64UtterID, 8000u, 3000);
      stJob.pcHotwords = s_apcRawHw[u32H];
      stJob.bPartial = DM_FALSE;
      YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_done, &stWait));
      yw__spin_asr(&stWait, 1u);
      YW_CHECK(DM_SUCCESS == stWait.iLastErr);
      YW_CHECK(0 == strcmp(stWait.acLastText, s_apcExpOut[u32H]));
      YW_CHECK((DM_SUCCESS == yw_asr_svc_worker_pid(pstAsr, &i64PidNow)) && (i64PidNow == i64Pid0));
    }
  }

  yw_asr_svc_destroy(pstAsr);
  yw_manifest_destroy(pstMf);
  (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
  (void)dm_fs_rm_rf(acDir);

  memset(&stAsrStat, 0, sizeof(stAsrStat));
  dm_mem_tag_stat(YW_MEM_TAG_ASR, &stAsrStat);
  YW_CHECK(0u == stAsrStat.u64LiveBlocks);
  return;
}

static yw_pcm_buf_st *yw__load_wav_pcm16(dm_in const char *pcPath, dm_in uint64 u64Utter)
{
  FILE *fp = NULL;
  uint8 au8Hdr[12];
  uint8 au8Ck[8];

  if ((NULL == pcPath) || ('\0' == pcPath[0]))
  {
    return NULL;
  }
  fp = fopen(pcPath, "rb");
  if (NULL == fp)
  {
    return NULL;
  }
  if ((12u != fread(au8Hdr, 1u, 12u, fp)) || (0 != memcmp(au8Hdr, "RIFF", 4u)) ||
      (0 != memcmp(au8Hdr + 8u, "WAVE", 4u)))
  {
    (void)fclose(fp);
    return NULL;
  }
  while (8u == fread(au8Ck, 1u, 8u, fp))
  {
    uint32 u32Sz = yw__spy_get_u32(au8Ck + 4u);
    if (0 == memcmp(au8Ck, "data", 4u))
    {
      size_t uSamples = (size_t)(u32Sz / 2u);
      yw_pcm_buf_st *pstBuf = yw_pcm_buf_alloc(u64Utter, uSamples);
      if (NULL != pstBuf)
      {
        size_t uRd = fread(pstBuf->pi16Samples, sizeof(int16), uSamples, fp);
        pstBuf->uSampleCount = uRd;
        pstBuf->u32DurationMs = (uint32)((uRd * 1000u) / YW_AUDIO_SAMPLE_RATE);
      }
      (void)fclose(fp);
      return pstBuf;
    }
    if (0 != fseek(fp, (long)u32Sz, SEEK_CUR))
    {
      break;
    }
  }
  (void)fclose(fp);
  return NULL;
}

static int yw__has_ascii_alpha(dm_in const char *pcS)
{
  size_t uI = 0u;

  for (uI = 0u; (NULL != pcS) && ('\0' != pcS[uI]); uI++)
  {
    if (((pcS[uI] >= 'A') && (pcS[uI] <= 'Z')) || ((pcS[uI] >= 'a') && (pcS[uI] <= 'z')))
    {
      return 1;
    }
  }
  return 0;
}

static int yw__has_cjk_utf8(dm_in const char *pcS)
{
  const uint8 *pu8 = (const uint8 *)pcS;
  size_t uI = 0u;

  for (uI = 0u; (NULL != pu8) && (0u != pu8[uI]); uI++)
  {
    if ((pu8[uI] >= 0xE4u) && (pu8[uI] <= 0xE9u) && (0u != pu8[uI + 1u]) && (0u != pu8[uI + 2u]))
    {
      return 1;
    }
  }
  return 0;
}

/* TC-L1-06: 真实 sherpa-onnx-c-api.dll + 真实 Qwen3-ASR 模型语种透传探针 (受 YW_TEST_ASR_MODEL_DIR 驱动) */
static void yw__test_asr_lang_probe(void)
{
  const char *pcEnvDir = getenv("YW_TEST_ASR_MODEL_DIR");
  const char *pcEnWav = getenv("YW_TEST_ASR_EN_WAV");
  const char *pcZhWav = getenv("YW_TEST_ASR_ZH_WAV");
  char acModelRoot[512] = {0};
  char acResolved[512] = {0};
  char acExe[1024] = {0};
  yw_manifest_t *pstMf = NULL;
  yw_asr_svc_t *pstAsr = NULL;
  yw_asr_wait_st stWait;
  yw_asr_job_st stJob;
  int64 i64Pid0 = 0;
  int64 i64PidNow = 0;
  uint32 u32I = 0u;

  if ((NULL == pcEnvDir) || ('\0' == pcEnvDir[0]))
  {
    return;
  }
  if (DM_SUCCESS == yw_asr_resolve_qwen3_dir(pcEnvDir, acResolved, sizeof(acResolved)))
  {
    (void)snprintf(acModelRoot, sizeof(acModelRoot), "%s", pcEnvDir);
  }
  else
  {
    char *pcSlash = NULL;
    (void)snprintf(acModelRoot, sizeof(acModelRoot), "%s", pcEnvDir);
    pcSlash = strrchr(acModelRoot, '/');
    if (NULL == pcSlash)
    {
      pcSlash = strrchr(acModelRoot, '\\');
    }
    if (NULL != pcSlash)
    {
      *pcSlash = '\0';
    }
    YW_CHECK(DM_SUCCESS == yw_asr_resolve_qwen3_dir(acModelRoot, acResolved, sizeof(acResolved)));
  }
  YW_CHECK(DM_SUCCESS == yw__find_worker_exe(acExe, sizeof(acExe)));
  YW_CHECK(DM_SUCCESS == yw_manifest_create(acModelRoot, &pstMf));
  YW_CHECK(DM_SUCCESS == yw_asr_svc_create(pstMf, &pstAsr));
  YW_CHECK(DM_SUCCESS == yw_asr_svc_set_worker_exe(pstAsr, acExe));
  YW_CHECK(DM_SUCCESS == yw_asr_svc_set_model_dir(pstAsr, acModelRoot));

  YW_CHECK(DM_SUCCESS == yw_asr_svc_prewarm_async(pstAsr));
  for (u32I = 0u; (u32I < 2000u) && (DM_FALSE == yw_asr_svc_is_loaded(pstAsr)); u32I++)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    dm_sleep(10u);
  }
  YW_CHECK(DM_TRUE == yw_asr_svc_is_loaded(pstAsr));
  YW_CHECK((DM_SUCCESS == yw_asr_svc_worker_pid(pstAsr, &i64Pid0)) && (i64Pid0 > 0));

  /* 1) 切英文 (EN=2) 零卸载 + 真实推理 */
  YW_CHECK(DM_SUCCESS == yw_asr_svc_set_language(pstAsr, YW_VOICE_LANG_EN));
  YW_CHECK((DM_SUCCESS == yw_asr_svc_worker_pid(pstAsr, &i64PidNow)) && (i64PidNow == i64Pid0));
  memset(&stWait, 0, sizeof(stWait));
  memset(&stJob, 0, sizeof(stJob));
  stJob.u64UtterID = 9001u;
  stJob.pstOwnedPcm = yw__load_wav_pcm16(pcEnWav, 9001u);
  if (NULL == stJob.pstOwnedPcm)
  {
    stJob.pstOwnedPcm = yw__make_pcm(9001u, 16000u, 3000);
  }
  stJob.bPartial = DM_TRUE;
  YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_done, &stWait));
  yw__spin_asr_max(&stWait, 1u, 4000u);
  YW_CHECK(1u == stWait.u32DoneCnt);
  YW_CHECK((DM_SUCCESS == stWait.iLastErr) || (YW_ERR_VOICE_EMPTY == stWait.iLastErr));
  if ((NULL != pcEnWav) && ('\0' != pcEnWav[0]))
  {
    (void)fprintf(stderr, "[test_asr_lang_probe] EN -> err=%d text='%s'\n", stWait.iLastErr,
                  stWait.acLastText);
    YW_CHECK((DM_SUCCESS == stWait.iLastErr) && (0 != yw__has_ascii_alpha(stWait.acLastText)));
  }

  /* 2) 切中文 (ZH=1) 零卸载 + 连续两次不同热词真实推理 (验证 YW-025 per-stream hotwords 0 重载) */
  YW_CHECK(DM_SUCCESS == yw_asr_svc_set_language(pstAsr, YW_VOICE_LANG_ZH));
  YW_CHECK((DM_SUCCESS == yw_asr_svc_worker_pid(pstAsr, &i64PidNow)) && (i64PidNow == i64Pid0));
  memset(&stWait, 0, sizeof(stWait));
  memset(&stJob, 0, sizeof(stJob));
  stJob.u64UtterID = 9002u;
  stJob.pcHotwords = "一苇,Antigravity";
  stJob.pstOwnedPcm = yw__load_wav_pcm16(pcZhWav, 9002u);
  if (NULL == stJob.pstOwnedPcm)
  {
    stJob.pstOwnedPcm = yw__make_pcm(9002u, 16000u, 3000);
  }
  stJob.bPartial = DM_TRUE;
  YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_done, &stWait));
  yw__spin_asr_max(&stWait, 1u, 4000u);
  YW_CHECK(1u == stWait.u32DoneCnt);
  YW_CHECK((DM_SUCCESS == stWait.iLastErr) || (YW_ERR_VOICE_EMPTY == stWait.iLastErr));
  if ((NULL != pcZhWav) && ('\0' != pcZhWav[0]))
  {
    (void)fprintf(stderr, "[test_asr_lang_probe] ZH(hw1) -> err=%d text='%s'\n", stWait.iLastErr,
                  stWait.acLastText);
    YW_CHECK((DM_SUCCESS == stWait.iLastErr) && (0 != yw__has_cjk_utf8(stWait.acLastText)));
  }
  memset(&stWait, 0, sizeof(stWait));
  memset(&stJob, 0, sizeof(stJob));
  stJob.u64UtterID = 9003u;
  stJob.pcHotwords = "一苇,Chromium";
  stJob.pstOwnedPcm = yw__load_wav_pcm16(pcZhWav, 9003u);
  if (NULL == stJob.pstOwnedPcm)
  {
    stJob.pstOwnedPcm = yw__make_pcm(9003u, 16000u, 3000);
  }
  stJob.bPartial = DM_TRUE;
  YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_done, &stWait));
  yw__spin_asr_max(&stWait, 1u, 4000u);
  YW_CHECK(1u == stWait.u32DoneCnt);
  YW_CHECK((DM_SUCCESS == stWait.iLastErr) || (YW_ERR_VOICE_EMPTY == stWait.iLastErr));
  YW_CHECK((DM_SUCCESS == yw_asr_svc_worker_pid(pstAsr, &i64PidNow)) && (i64PidNow == i64Pid0));
  if ((NULL != pcZhWav) && ('\0' != pcZhWav[0]))
  {
    (void)fprintf(stderr, "[test_asr_lang_probe] ZH(hw2) -> err=%d text='%s'\n", stWait.iLastErr,
                  stWait.acLastText);
    YW_CHECK((DM_SUCCESS == stWait.iLastErr) && (0 != yw__has_cjk_utf8(stWait.acLastText)));
  }

  /* 3) 切回自动 (AUTO=0) 零卸载 */
  YW_CHECK(DM_SUCCESS == yw_asr_svc_set_language(pstAsr, YW_VOICE_LANG_AUTO));
  YW_CHECK((DM_SUCCESS == yw_asr_svc_worker_pid(pstAsr, &i64PidNow)) && (i64PidNow == i64Pid0));
  YW_CHECK(DM_TRUE == yw_asr_svc_is_loaded(pstAsr));
  (void)fprintf(stderr, "[test_asr_lang_probe] PASS pid=%lld (0 unload across EN/ZH/AUTO)\n",
                (long long)i64Pid0);

  yw_asr_svc_destroy(pstAsr);
  yw_manifest_destroy(pstMf);
  (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
  return;
}

static void yw__test_set_env(dm_in const char *pcKey, dm_in const char *pcVal)
{
#if defined(_WIN32)
  (void)_putenv_s(pcKey, (NULL != pcVal) ? pcVal : "");
#else
  if ((NULL == pcVal) || ('\0' == pcVal[0]))
  {
    (void)unsetenv(pcKey);
  }
  else
  {
    (void)setenv(pcKey, pcVal, 1);
  }
#endif
  return;
}

static void yw__test_sensevoice_selection_and_cfg(void)
{
  char acTmpDir[256] = {0};
  char acSvDir[320] = {0};
  char acQwenDir[320] = {0};
  char acTokDir[360] = {0};
  char acFile[400] = {0};
  char acResolved[320] = {0};
  char acModelFile[400] = {0};
  char acCfgPath[320] = {0};
  char acSelf[1024] = {0};
  size_t uSelfLen = sizeof(acSelf);
  yw_asr_local_model_et eKind = YW_ASR_LOCAL_NONE;
  yw_cfg_st stCfg;
  yw_cfg_st stLoaded;
  yw_manifest_t *pstMf = NULL;
  yw_asr_svc_t *pstAsr = NULL;
  yw_asr_wait_st stWait;
  yw_asr_job_st stJob;
  int64 i64Pid0 = 0;
  int64 i64PidNow = 0;
  uint32 u32I = 0u;
  dm_mem_tag_stat_st stAsrStat;
  dm_mem_tag_stat_st stCfgStat;

  yw__test_set_env("YIWEI_LOCAL_MODEL", NULL);
  yw__test_set_env("YIWEI_ASR_MODEL", NULL);
  yw__test_set_env("YIWEI_ASR_PROVIDER", NULL);
  yw__test_set_env("YIWEI_ASR_THREADS", NULL);

  /* 1) SenseVoice 语种映射（0=auto, 1=zh, 2=en, 越界安全回落 auto） */
  YW_CHECK(0 == strcmp(yw_asr_sensevoice_lang_str(YW_VOICE_LANG_AUTO), "auto"));
  YW_CHECK(0 == strcmp(yw_asr_sensevoice_lang_str(YW_VOICE_LANG_ZH), "zh"));
  YW_CHECK(0 == strcmp(yw_asr_sensevoice_lang_str(YW_VOICE_LANG_EN), "en"));
  YW_CHECK(0 == strcmp(yw_asr_sensevoice_lang_str(99u), "auto"));

  /* 2) provider 与线程数解析（含环境变量覆盖、macOS CoreML 识别与 1..16 钳位） */
  YW_CHECK(0 == strcmp(yw_asr_resolve_provider(NULL), "cpu"));
  YW_CHECK(0 == strcmp(yw_asr_resolve_provider(""), "cpu"));
  YW_CHECK(0 == strcmp(yw_asr_resolve_provider("unknown_ep"), "cpu"));
  if (DM_TRUE == yw_plat_proc_is_macos())
  {
    YW_CHECK(0 == strcmp(yw_asr_resolve_provider("coreml"), "coreml"));
    yw__test_set_env("YIWEI_ASR_PROVIDER", "COREML");
    YW_CHECK(0 == strcmp(yw_asr_resolve_provider("cpu"), "coreml"));
  }
  else
  {
    YW_CHECK(0 == strcmp(yw_asr_resolve_provider("coreml"), "cpu"));
    yw__test_set_env("YIWEI_ASR_PROVIDER", "xnnpack");
    YW_CHECK(0 == strcmp(yw_asr_resolve_provider("cpu"), "xnnpack"));
  }
  yw__test_set_env("YIWEI_ASR_PROVIDER", NULL);

  YW_CHECK(yw_asr_resolve_threads(0u) == yw_plat_proc_llm_threads());
  YW_CHECK(6u == yw_asr_resolve_threads(6u));
  YW_CHECK(YW_ASR_THREADS_MAX == yw_asr_resolve_threads(99u));
  yw__test_set_env("YIWEI_ASR_THREADS", "8");
  YW_CHECK(8u == yw_asr_resolve_threads(2u));
  yw__test_set_env("YIWEI_ASR_THREADS", "999");
  YW_CHECK(YW_ASR_THREADS_MAX == yw_asr_resolve_threads(2u));
  yw__test_set_env("YIWEI_ASR_THREADS", NULL);

  /* 3) SenseVoice 目录探测（优先 model.int8.onnx，回退 model.onnx + tokens.txt） */
  yw__make_tmp_dir("sv_dir", acTmpDir, sizeof(acTmpDir));
  YW_CHECK(YW_ERR_MODEL_MISSING == yw_asr_resolve_sensevoice_dir(acTmpDir, acResolved,
                                                                 sizeof(acResolved), acModelFile,
                                                                 sizeof(acModelFile)));
  YW_CHECK(YW_ERR_MODEL_MISSING ==
           yw_asr_resolve_local_model(acTmpDir, NULL, &eKind, acResolved, sizeof(acResolved)));
  YW_CHECK(YW_ASR_LOCAL_NONE == eKind);

  (void)snprintf(acSvDir, sizeof(acSvDir), "%s/%s", acTmpDir, YW_ASR_SENSEVOICE_DIR_NAME);
  YW_CHECK(DM_OK == dm_fs_mkdir_p(acSvDir, 0700));
  (void)snprintf(acFile, sizeof(acFile), "%s/tokens.txt", acSvDir);
  yw__write_dummy_file(acFile);
  YW_CHECK(YW_ERR_MODEL_MISSING == yw_asr_resolve_sensevoice_dir(acTmpDir, acResolved,
                                                                 sizeof(acResolved), acModelFile,
                                                                 sizeof(acModelFile)));

  (void)snprintf(acFile, sizeof(acFile), "%s/model.onnx", acSvDir);
  yw__write_dummy_file(acFile);
  YW_CHECK(DM_SUCCESS == yw_asr_resolve_sensevoice_dir(acTmpDir, acResolved, sizeof(acResolved),
                                                       acModelFile, sizeof(acModelFile)));
  YW_CHECK(0 == strcmp(acResolved, acSvDir));
  YW_CHECK(NULL != strstr(acModelFile, "model.onnx"));

  (void)snprintf(acFile, sizeof(acFile), "%s/model.int8.onnx", acSvDir);
  yw__write_dummy_file(acFile);
  YW_CHECK(DM_SUCCESS == yw_asr_resolve_sensevoice_dir(acTmpDir, acResolved, sizeof(acResolved),
                                                       acModelFile, sizeof(acModelFile)));
  YW_CHECK(NULL != strstr(acModelFile, "model.int8.onnx"));

  /* 4) 单模型选型：仅存 SenseVoice 时 auto 自动命中；显式要求 qwen3 时拒收 */
  YW_CHECK(DM_SUCCESS ==
           yw_asr_resolve_local_model(acTmpDir, NULL, &eKind, acResolved, sizeof(acResolved)));
  YW_CHECK((YW_ASR_LOCAL_SENSEVOICE == eKind) && (0 == strcmp(acResolved, acSvDir)));
  YW_CHECK(YW_ERR_MODEL_MISSING ==
           yw_asr_resolve_local_model(acTmpDir, "qwen3", &eKind, acResolved, sizeof(acResolved)));

  /* 5) 双目录共存：无配置/auto 保持 Qwen3 优先（零破坏既有 Windows 回归），显式配置或 env 可切 SenseVoice */
  (void)snprintf(acQwenDir, sizeof(acQwenDir), "%s/%s", acTmpDir, YW_ASR_QWEN3_DIR_NAME);
  (void)snprintf(acTokDir, sizeof(acTokDir), "%s/tokenizer", acQwenDir);
  YW_CHECK(DM_OK == dm_fs_mkdir_p(acTokDir, 0700));
  (void)snprintf(acFile, sizeof(acFile), "%s/conv_frontend.onnx", acQwenDir);
  yw__write_dummy_file(acFile);
  (void)snprintf(acFile, sizeof(acFile), "%s/encoder.int8.onnx", acQwenDir);
  yw__write_dummy_file(acFile);
  (void)snprintf(acFile, sizeof(acFile), "%s/decoder.int8.onnx", acQwenDir);
  yw__write_dummy_file(acFile);
  (void)snprintf(acFile, sizeof(acFile), "%s/vocab.json", acTokDir);
  yw__write_dummy_file(acFile);

  YW_CHECK(DM_SUCCESS ==
           yw_asr_resolve_local_model(acTmpDir, "", &eKind, acResolved, sizeof(acResolved)));
  YW_CHECK((YW_ASR_LOCAL_QWEN3 == eKind) && (0 == strcmp(acResolved, acQwenDir)));

  YW_CHECK(DM_SUCCESS == yw_asr_resolve_local_model(acTmpDir, "sensevoice-small-yiwei", &eKind,
                                                    acResolved, sizeof(acResolved)));
  YW_CHECK((YW_ASR_LOCAL_SENSEVOICE == eKind) && (0 == strcmp(acResolved, acSvDir)));

  yw__test_set_env("YIWEI_LOCAL_MODEL", "sensevoice");
  YW_CHECK(DM_SUCCESS ==
           yw_asr_resolve_local_model(acTmpDir, "qwen3", &eKind, acResolved, sizeof(acResolved)));
  YW_CHECK((YW_ASR_LOCAL_SENSEVOICE == eKind) && (0 == strcmp(acResolved, acSvDir)));
  yw__test_set_env("YIWEI_LOCAL_MODEL", NULL);

  /* 6) config.json 可选字段兼容性（旧 JSON 零破坏 + 新字段往返 + 非法值拒收） */
  (void)snprintf(acCfgPath, sizeof(acCfgPath), "%s/config.json", acTmpDir);
  {
    const char *pcLegacyJson = "{\"version\":1,\"init_lang\":1,\"voice_lang\":0}";
    YW_CHECK(DM_OK == dm_fs_write_atomic(acCfgPath, pcLegacyJson, strlen(pcLegacyJson), 0600));
    YW_CHECK(DM_SUCCESS == yw_cfg_load(acCfgPath, acTmpDir, &stLoaded));
    YW_CHECK(('\0' == stLoaded.acAsrModel[0]) && ('\0' == stLoaded.acAsrProvider[0]) &&
             (0u == stLoaded.u16AsrThreads));
    yw_cfg_wipe(&stLoaded);
  }
  yw_cfg_init_defaults(&stCfg, acTmpDir);
  (void)snprintf(stCfg.acAsrModel, sizeof(stCfg.acAsrModel), "%s", YW_ASR_SENSEVOICE_DIR_NAME);
  (void)snprintf(stCfg.acAsrProvider, sizeof(stCfg.acAsrProvider), "coreml");
  stCfg.u16AsrThreads = 4u;
  YW_CHECK(DM_SUCCESS == yw_cfg_save(acCfgPath, &stCfg));
  YW_CHECK(DM_SUCCESS == yw_cfg_load(acCfgPath, acTmpDir, &stLoaded));
  YW_CHECK(0 == strcmp(stLoaded.acAsrModel, YW_ASR_SENSEVOICE_DIR_NAME));
  YW_CHECK(0 == strcmp(stLoaded.acAsrProvider, "coreml"));
  YW_CHECK(4u == stLoaded.u16AsrThreads);
  yw_cfg_wipe(&stLoaded);

  (void)snprintf(stCfg.acAsrModel, sizeof(stCfg.acAsrModel), "../escape");
  YW_CHECK(DM_INVALID == yw_cfg_validate(&stCfg));
  (void)snprintf(stCfg.acAsrModel, sizeof(stCfg.acAsrModel), "sensevoice");
  stCfg.u16AsrThreads = 99u;
  YW_CHECK(DM_RANGE == yw_cfg_validate(&stCfg));
  yw_cfg_wipe(&stCfg);

  /* 7) 仅存 SenseVoice 目录下的 --voice-worker 热池启停（预热 -> 识别 -> 空闲卸载归 0 PID） */
  (void)dm_fs_rm_rf(acQwenDir);
  YW_CHECK(0 == dm_exepath(acSelf, &uSelfLen));
  YW_CHECK(DM_SUCCESS == yw_manifest_create(acTmpDir, &pstMf));
  YW_CHECK(DM_SUCCESS == yw_asr_svc_create(pstMf, &pstAsr));
  YW_CHECK(DM_SUCCESS == yw_asr_svc_set_worker_exe(pstAsr, acSelf));
  YW_CHECK(DM_SUCCESS == yw_asr_svc_set_model_dir(pstAsr, acTmpDir));
  YW_CHECK(DM_SUCCESS == yw_asr_svc_set_local_opt(pstAsr, YW_ASR_SENSEVOICE_DIR_NAME, "cpu", 4u));
  YW_CHECK(DM_SUCCESS == yw_asr_svc_prewarm_async(pstAsr));
  for (u32I = 0u; (u32I < 200u) && (DM_FALSE == yw_asr_svc_is_loaded(pstAsr)); u32I++)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    dm_sleep(10u);
  }
  YW_CHECK(DM_TRUE == yw_asr_svc_is_loaded(pstAsr));
  YW_CHECK((DM_SUCCESS == yw_asr_svc_worker_pid(pstAsr, &i64Pid0)) && (i64Pid0 > 0));

  memset(&stWait, 0, sizeof(stWait));
  memset(&stJob, 0, sizeof(stJob));
  stJob.u64UtterID = 810u;
  stJob.pstOwnedPcm = yw__make_pcm(810u, 8000u, 3000);
  YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_done, &stWait));
  yw__spin_asr(&stWait, 1u);
  YW_CHECK((DM_SUCCESS == stWait.iLastErr) && (0 == strcmp(stWait.acLastText, "flags=0x00")));

  YW_CHECK(DM_SUCCESS == yw_asr_svc_unload_async(pstAsr));
  for (u32I = 0u; u32I < 100u; u32I++)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    (void)yw_asr_svc_worker_pid(pstAsr, &i64PidNow);
    if ((0 == i64PidNow) && (DM_FALSE == yw_asr_svc_is_loaded(pstAsr)))
    {
      break;
    }
    dm_sleep(10u);
  }
  YW_CHECK((0 == i64PidNow) && (DM_FALSE == yw_asr_svc_is_loaded(pstAsr)));

  yw_asr_svc_destroy(pstAsr);
  yw_manifest_destroy(pstMf);
  (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
  (void)dm_fs_rm_rf(acTmpDir);

  memset(&stAsrStat, 0, sizeof(stAsrStat));
  dm_mem_tag_stat(YW_MEM_TAG_ASR, &stAsrStat);
  YW_CHECK(0u == stAsrStat.u64LiveBlocks);
  memset(&stCfgStat, 0, sizeof(stCfgStat));
  dm_mem_tag_stat(YW_MEM_TAG_CFG, &stCfgStat);
  YW_CHECK(0u == stCfgStat.u64LiveBlocks);
  return;
}

typedef struct yw_standby_mock_ctx
{
  dm_mutex_t stLock;
  uint32 u32OpenCnt;
  uint32 u32StartCnt;
  uint32 u32StandbyCnt;
  uint32 u32CloseCnt;
  int iFailNextStart;
} yw_standby_mock_ctx_st;

typedef struct yw_standby_mock_dev
{
  yw_standby_mock_ctx_st *pstCtx;
  yw_audio_pcm_push_cb pfOnPcm;
  void *pvSink;
} yw_standby_mock_dev_st;

static int yw__standby_mock_open(dm_in uint32 u32Rate, dm_in yw_audio_pcm_push_cb pfOnPcm,
                                 dm_io void *pvSink, dm_io void *pvCtx, dm_out void **ppvOut)
{
  yw_standby_mock_ctx_st *pstC = (yw_standby_mock_ctx_st *)pvCtx;
  yw_standby_mock_dev_st *pstDev = (yw_standby_mock_dev_st *)dm_calloc(1u, sizeof(*pstDev));

  (void)u32Rate;
  if (NULL == pstDev)
  {
    return DM_ALLOC;
  }
  pstDev->pstCtx = pstC;
  pstDev->pfOnPcm = pfOnPcm;
  pstDev->pvSink = pvSink;
  dm_mutex_lock(&pstC->stLock);
  pstC->u32OpenCnt++;
  dm_mutex_unlock(&pstC->stLock);
  *ppvOut = pstDev;
  return DM_SUCCESS;
}

static int yw__standby_mock_start(dm_io void *pvDev)
{
  yw_standby_mock_dev_st *pstDev = (yw_standby_mock_dev_st *)pvDev;
  yw_standby_mock_ctx_st *pstC = pstDev->pstCtx;
  int16 ai16Pcm[320];
  int iFail = 0;

  dm_mutex_lock(&pstC->stLock);
  pstC->u32StartCnt++;
  if (0 != pstC->iFailNextStart)
  {
    pstC->iFailNextStart = 0;
    iFail = 1;
  }
  dm_mutex_unlock(&pstC->stLock);
  if (0 != iFail)
  {
    return YW_ERR_MIC_BUSY;
  }
  yw__fill_tone(ai16Pcm, 320u, 5000);
  pstDev->pfOnPcm(ai16Pcm, 320u, pstDev->pvSink);
  return DM_SUCCESS;
}

static int yw__standby_mock_stop_standby(dm_io void *pvDev)
{
  yw_standby_mock_dev_st *pstDev = (yw_standby_mock_dev_st *)pvDev;
  yw_standby_mock_ctx_st *pstC = pstDev->pstCtx;

  dm_mutex_lock(&pstC->stLock);
  pstC->u32StandbyCnt++;
  dm_mutex_unlock(&pstC->stLock);
  return DM_SUCCESS;
}

static void yw__standby_mock_close(dm_io void *pvDev)
{
  yw_standby_mock_dev_st *pstDev = (yw_standby_mock_dev_st *)pvDev;
  yw_standby_mock_ctx_st *pstC = pstDev->pstCtx;

  if (NULL == pstDev)
  {
    return;
  }
  dm_mutex_lock(&pstC->stLock);
  pstC->u32CloseCnt++;
  dm_mutex_unlock(&pstC->stLock);
  dm_free(pstDev);
  return;
}

static uint32 yw__standby_close_cnt_get(dm_io yw_standby_mock_ctx_st *pstC)
{
  uint32 u32Val = 0u;
  dm_mutex_lock(&pstC->stLock);
  u32Val = pstC->u32CloseCnt;
  dm_mutex_unlock(&pstC->stLock);
  return u32Val;
}

/* YW-032: 15s 短热保活命中复用 + 失效回退冷开麦 + 换麦立即驱逐 + 超时自动释放 */
static void yw__test_audio_hot_standby(void)
{
  yw_audio_cap_t *pstCap = NULL;
  yw_audio_backend_st stBe;
  yw_standby_mock_ctx_st stCtx;
  yw_audio_wait_st stWait;
  dm_mem_tag_stat_st stStat;
  uint32 u32I = 0u;

  memset(&stCtx, 0, sizeof(stCtx));
  YW_CHECK(0 == dm_mutex_init(&stCtx.stLock));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_create(&pstCap));

  memset(&stBe, 0, sizeof(stBe));
  stBe.pfOpen = yw__standby_mock_open;
  stBe.pfStart = yw__standby_mock_start;
  stBe.pfStopClose = yw__standby_mock_close;
  stBe.pfStopStandby = yw__standby_mock_stop_standby;
  stBe.pvBackendCtx = &stCtx;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_backend(pstCap, &stBe));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_standby_ms(pstCap, 5000u));

  /* 1) 第 1 次冷开 -> stop 进热待命 -> 第 2 次命中热复用跳过 pfOpen */
  memset(&stWait, 0, sizeof(stWait));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_start_async(pstCap, 901u));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_stop_async(pstCap, 901u, yw__on_audio_done, &stWait));
  yw__spin_audio(&stWait);
  YW_CHECK((1 == stWait.iGotDone) && (DM_SUCCESS == stWait.iErr) && (NULL != stWait.pstBuf));
  if (NULL != stWait.pstBuf)
  {
    YW_CHECK(320u == stWait.pstBuf->uSampleCount);
    yw_pcm_buf_free(stWait.pstBuf);
  }
  YW_CHECK((1u == stCtx.u32OpenCnt) && (1u == stCtx.u32StartCnt) && (1u == stCtx.u32StandbyCnt) &&
           (0u == stCtx.u32CloseCnt));

  memset(&stWait, 0, sizeof(stWait));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_start_async(pstCap, 902u));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_stop_async(pstCap, 902u, yw__on_audio_done, &stWait));
  yw__spin_audio(&stWait);
  YW_CHECK((1 == stWait.iGotDone) && (DM_SUCCESS == stWait.iErr) && (NULL != stWait.pstBuf));
  if (NULL != stWait.pstBuf)
  {
    YW_CHECK(320u == stWait.pstBuf->uSampleCount);
    yw_pcm_buf_free(stWait.pstBuf);
  }
  YW_CHECK((1u == stCtx.u32OpenCnt) && (2u == stCtx.u32StartCnt) && (2u == stCtx.u32StandbyCnt) &&
           (0u == stCtx.u32CloseCnt));

  /* 2) 热待命期间句柄失效 -> 自动关闭旧句柄并回退冷开麦成功收包 */
  dm_mutex_lock(&stCtx.stLock);
  stCtx.iFailNextStart = 1;
  dm_mutex_unlock(&stCtx.stLock);
  memset(&stWait, 0, sizeof(stWait));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_start_async(pstCap, 903u));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_stop_async(pstCap, 903u, yw__on_audio_done, &stWait));
  yw__spin_audio(&stWait);
  YW_CHECK((1 == stWait.iGotDone) && (DM_SUCCESS == stWait.iErr) && (NULL != stWait.pstBuf));
  if (NULL != stWait.pstBuf)
  {
    YW_CHECK(320u == stWait.pstBuf->uSampleCount);
    yw_pcm_buf_free(stWait.pstBuf);
  }
  YW_CHECK((2u == stCtx.u32OpenCnt) && (4u == stCtx.u32StartCnt) && (1u == stCtx.u32CloseCnt));

  /* 3) 换麦立即驱逐热待命，无需等待超时 */
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_device(pstCap, "USB Studio Mic"));
  for (u32I = 0u; (u32I < 40u) && (yw__standby_close_cnt_get(&stCtx) < 2u); u32I++)
  {
    dm_sleep(5u);
  }
  YW_CHECK(2u == yw__standby_close_cnt_get(&stCtx));

  /* 4) 短保活超时自动释放设备句柄（模拟 15s 超时熄灯清零） */
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_standby_ms(pstCap, 60u));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_start_async(pstCap, 904u));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_cancel_async(pstCap, 904u));
  for (u32I = 0u; (u32I < 60u) && (yw__standby_close_cnt_get(&stCtx) < 3u); u32I++)
  {
    dm_sleep(5u);
  }
  YW_CHECK(3u == yw__standby_close_cnt_get(&stCtx));

  yw_audio_cap_destroy(pstCap);
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  dm_mutex_destroy(&stCtx.stLock);

  memset(&stStat, 0, sizeof(stStat));
  dm_mem_tag_stat(YW_MEM_TAG_AUDIO, &stStat);
  YW_CHECK(0u == stStat.u64LiveBlocks);
  return;
}

typedef struct yw_slow_mock_ctx
{
  dm_mutex_t stLock;
  uint32 u32StartDelayMs;
  uint32 u32OpenCnt;
  uint32 u32StartCnt;
  uint32 u32StandbyCnt;
  uint32 u32CloseCnt;
  bool_t bRunning;
  bool_t bPushQuietAfterTone;
} yw_slow_mock_ctx_st;

typedef struct yw_slow_mock_dev
{
  yw_slow_mock_ctx_st *pstCtx;
  yw_audio_pcm_push_cb pfOnPcm;
  void *pvSink;
  dm_thread_t stThread;
  dm_mutex_t stStopLock;
  int iStop;
  int iThreadStarted;
} yw_slow_mock_dev_st;

static int yw__slow_mock_should_stop(dm_io yw_slow_mock_dev_st *pstDev)
{
  int iStop = 0;
  dm_mutex_lock(&pstDev->stStopLock);
  iStop = pstDev->iStop;
  dm_mutex_unlock(&pstDev->stStopLock);
  return iStop;
}

static void yw__slow_mock_feeder(dm_io void *pvArg)
{
  yw_slow_mock_dev_st *pstDev = (yw_slow_mock_dev_st *)pvArg;
  int16 ai16Tone[160];
  int16 ai16Quiet[160];
  uint32 u32Tick = 0u;

  yw__fill_tone(ai16Tone, 160u, 6000);
  memset(ai16Quiet, 0, sizeof(ai16Quiet));
  while (0 == yw__slow_mock_should_stop(pstDev))
  {
    bool_t bQuietMode = DM_FALSE;
    dm_mutex_lock(&pstDev->pstCtx->stLock);
    bQuietMode = pstDev->pstCtx->bPushQuietAfterTone;
    dm_mutex_unlock(&pstDev->pstCtx->stLock);
    if ((DM_TRUE == bQuietMode) && (u32Tick > 0u))
    {
      pstDev->pfOnPcm(ai16Quiet, 160u, pstDev->pvSink);
    }
    else
    {
      pstDev->pfOnPcm(ai16Tone, 160u, pstDev->pvSink);
    }
    u32Tick++;
    dm_sleep(5u);
  }
  return;
}

static int yw__slow_mock_open(dm_in uint32 u32Rate, dm_in yw_audio_pcm_push_cb pfOnPcm,
                              dm_io void *pvSink, dm_io void *pvCtx, dm_out void **ppvOut)
{
  yw_slow_mock_ctx_st *pstC = (yw_slow_mock_ctx_st *)pvCtx;
  yw_slow_mock_dev_st *pstDev = (yw_slow_mock_dev_st *)dm_calloc(1u, sizeof(*pstDev));

  (void)u32Rate;
  if (NULL == pstDev)
  {
    return DM_ALLOC;
  }
  (void)dm_mutex_init(&pstDev->stStopLock);
  pstDev->pstCtx = pstC;
  pstDev->pfOnPcm = pfOnPcm;
  pstDev->pvSink = pvSink;
  dm_mutex_lock(&pstC->stLock);
  pstC->u32OpenCnt++;
  dm_mutex_unlock(&pstC->stLock);
  *ppvOut = pstDev;
  return DM_SUCCESS;
}

static int yw__slow_mock_start(dm_io void *pvDev)
{
  yw_slow_mock_dev_st *pstDev = (yw_slow_mock_dev_st *)pvDev;
  yw_slow_mock_ctx_st *pstC = pstDev->pstCtx;
  uint32 u32Delay = 0u;

  dm_mutex_lock(&pstC->stLock);
  pstC->u32StartCnt++;
  u32Delay = pstC->u32StartDelayMs;
  pstC->bRunning = DM_TRUE;
  dm_mutex_unlock(&pstC->stLock);
  if (u32Delay > 0u)
  {
    dm_sleep(u32Delay);
  }
  if (0 == pstDev->iThreadStarted)
  {
    pstDev->iThreadStarted = 1;
    (void)dm_thread_create(&pstDev->stThread, yw__slow_mock_feeder, pstDev);
  }
  return DM_SUCCESS;
}

static int yw__slow_mock_stop_standby(dm_io void *pvDev)
{
  yw_slow_mock_dev_st *pstDev = (yw_slow_mock_dev_st *)pvDev;
  yw_slow_mock_ctx_st *pstC = pstDev->pstCtx;

  dm_mutex_lock(&pstC->stLock);
  pstC->u32StandbyCnt++;
  pstC->bRunning = DM_FALSE;
  dm_mutex_unlock(&pstC->stLock);
  return DM_SUCCESS;
}

static bool_t yw__slow_mock_is_running(dm_io void *pvDev)
{
  yw_slow_mock_dev_st *pstDev = (yw_slow_mock_dev_st *)pvDev;
  bool_t bRun = DM_FALSE;

  dm_mutex_lock(&pstDev->pstCtx->stLock);
  bRun = pstDev->pstCtx->bRunning;
  dm_mutex_unlock(&pstDev->pstCtx->stLock);
  return bRun;
}

static void yw__slow_mock_close(dm_io void *pvDev)
{
  yw_slow_mock_dev_st *pstDev = (yw_slow_mock_dev_st *)pvDev;
  yw_slow_mock_ctx_st *pstC = NULL;

  if (NULL == pstDev)
  {
    return;
  }
  pstC = pstDev->pstCtx;
  dm_mutex_lock(&pstDev->stStopLock);
  pstDev->iStop = 1;
  dm_mutex_unlock(&pstDev->stStopLock);
  if (0 != pstDev->iThreadStarted)
  {
    (void)dm_thread_join(&pstDev->stThread);
    pstDev->iThreadStarted = 0;
  }
  dm_mutex_destroy(&pstDev->stStopLock);
  dm_mutex_lock(&pstC->stLock);
  pstC->u32CloseCnt++;
  pstC->bRunning = DM_FALSE;
  dm_mutex_unlock(&pstC->stLock);
  dm_free(pstDev);
  return;
}

static uint32 yw__slow_close_cnt_get(dm_io yw_slow_mock_ctx_st *pstC)
{
  uint32 u32Val = 0u;
  dm_mutex_lock(&pstC->stLock);
  u32Val = pstC->u32CloseCnt;
  dm_mutex_unlock(&pstC->stLock);
  return u32Val;
}

/* YW-033: 按 pfStart 耗时自动分流（慢启设备不断流 120s 保活 0ms 瞬开 + 断流自愈 + 换麦/超时释放 + 峰值电平） */
static void yw__test_audio_slow_keep_running_standby(void)
{
  yw_audio_cap_t *pstCap = NULL;
  yw_audio_backend_st stBe;
  yw_slow_mock_ctx_st stCtx;
  yw_audio_wait_st stWait;
  dm_mem_tag_stat_st stStat;
  uint64 u64T0 = 0u;
  uint64 u64ElapsedMs = 0u;
  uint32 u32I = 0u;

  memset(&stCtx, 0, sizeof(stCtx));
  YW_CHECK(0 == dm_mutex_init(&stCtx.stLock));
  stCtx.u32StartDelayMs = 45u; /* 模拟慢启设备（> 20ms 阈值） */
  YW_CHECK(DM_SUCCESS == yw_audio_cap_create(&pstCap));

  memset(&stBe, 0, sizeof(stBe));
  stBe.pfOpen = yw__slow_mock_open;
  stBe.pfStart = yw__slow_mock_start;
  stBe.pfStopClose = yw__slow_mock_close;
  stBe.pfStopStandby = yw__slow_mock_stop_standby;
  stBe.pfIsRunning = yw__slow_mock_is_running;
  stBe.pvBackendCtx = &stCtx;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_backend(pstCap, &stBe));
  /* 缩时测试：阈值 20ms，慢启不断流保活 5000ms（线上默认 150ms / 120000ms） */
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_standby_ms(pstCap, 5000u));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_slow_standby_opt(pstCap, 20u, 5000u));

  /* 1) 第 1 次冷启 pfStart=45ms > 20ms -> 判定慢启 -> stop 跳过 pfStopStandby 保持不断流 */
  memset(&stWait, 0, sizeof(stWait));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_start_async(pstCap, 951u));
  dm_sleep(75u);
  YW_CHECK(DM_SUCCESS == yw_audio_cap_stop_async(pstCap, 951u, yw__on_audio_done, &stWait));
  yw__spin_audio(&stWait);
  YW_CHECK((1 == stWait.iGotDone) && (DM_SUCCESS == stWait.iErr) && (NULL != stWait.pstBuf));
  if (NULL != stWait.pstBuf)
  {
    YW_CHECK(stWait.pstBuf->uSampleCount >= 160u);
    yw_pcm_buf_free(stWait.pstBuf);
  }
  YW_CHECK((1u == stCtx.u32OpenCnt) && (1u == stCtx.u32StartCnt) && (0u == stCtx.u32StandbyCnt) &&
           (0u == stCtx.u32CloseCnt));

  /* 2) 第 2 次起录命中不断流保活 -> 跳过 pfOpen 与 pfStart，0ms 瞬开直接收帧 */
  dm_sleep(20u);
  u64T0 = dm_hrtime();
  memset(&stWait, 0, sizeof(stWait));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_start_async(pstCap, 952u));
  for (u32I = 0u; u32I < 100u; u32I++)
  {
    size_t uOff = 0u;
    yw_pcm_buf_st *pstSl = NULL;
    if (DM_SUCCESS == yw_audio_cap_slice_pcm(pstCap, 952u, &uOff, 160u, &pstSl))
    {
      yw_pcm_buf_free(pstSl);
      break;
    }
    dm_sleep(2u);
  }
  u64ElapsedMs = (dm_hrtime() - u64T0) / 1000000ULL;
  YW_CHECK(u64ElapsedMs < 35u); /* 远小于 45ms pfStart 耗时，证实跳过 pfStart 瞬开 */
  YW_CHECK(DM_SUCCESS == yw_audio_cap_stop_async(pstCap, 952u, yw__on_audio_done, &stWait));
  yw__spin_audio(&stWait);
  YW_CHECK((1 == stWait.iGotDone) && (DM_SUCCESS == stWait.iErr) && (NULL != stWait.pstBuf));
  if (NULL != stWait.pstBuf)
  {
    YW_CHECK(stWait.pstBuf->uSampleCount >= 160u);
    yw_pcm_buf_free(stWait.pstBuf);
  }
  YW_CHECK((1u == stCtx.u32OpenCnt) && (1u == stCtx.u32StartCnt) && (0u == stCtx.u32StandbyCnt) &&
           (0u == stCtx.u32CloseCnt));

  /* 3) 不断流保活期间流意外断开 (pfIsRunning=DM_FALSE) -> 自动释放旧句柄并回退冷开麦 */
  dm_mutex_lock(&stCtx.stLock);
  stCtx.bRunning = DM_FALSE;
  dm_mutex_unlock(&stCtx.stLock);
  memset(&stWait, 0, sizeof(stWait));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_start_async(pstCap, 953u));
  dm_sleep(75u);
  YW_CHECK(DM_SUCCESS == yw_audio_cap_stop_async(pstCap, 953u, yw__on_audio_done, &stWait));
  yw__spin_audio(&stWait);
  YW_CHECK((1 == stWait.iGotDone) && (DM_SUCCESS == stWait.iErr) && (NULL != stWait.pstBuf));
  if (NULL != stWait.pstBuf)
  {
    YW_CHECK(stWait.pstBuf->uSampleCount >= 160u);
    yw_pcm_buf_free(stWait.pstBuf);
  }
  YW_CHECK((2u == stCtx.u32OpenCnt) && (2u == stCtx.u32StartCnt) && (0u == stCtx.u32StandbyCnt) &&
           (1u == stCtx.u32CloseCnt));

  /* 4) 换麦立即驱逐不断流句柄，无需等 120s */
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_device(pstCap, "OtherMic"));
  for (u32I = 0u; (u32I < 40u) && (yw__slow_close_cnt_get(&stCtx) < 2u); u32I++)
  {
    dm_sleep(5u);
  }
  YW_CHECK(2u == yw__slow_close_cnt_get(&stCtx));

  /* 5) 慢保活超时（缩时 80ms 模拟 120s）自动断电释放 + P2-1 峰值电平捕获短音不丢 */
  dm_mutex_lock(&stCtx.stLock);
  stCtx.bPushQuietAfterTone = DM_TRUE;
  dm_mutex_unlock(&stCtx.stLock);
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_slow_standby_opt(pstCap, 20u, 80u));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_start_async(pstCap, 954u));
  dm_sleep(75u);
  YW_CHECK(0u == yw_audio_cap_level_get(pstCap));
  YW_CHECK(yw_audio_cap_peak_level_get(pstCap) >= 50u);
  YW_CHECK(DM_SUCCESS == yw_audio_cap_cancel_async(pstCap, 954u));
  for (u32I = 0u; (u32I < 60u) && (yw__slow_close_cnt_get(&stCtx) < 3u); u32I++)
  {
    dm_sleep(5u);
  }
  YW_CHECK(3u == yw__slow_close_cnt_get(&stCtx));

  yw_audio_cap_destroy(pstCap);
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  dm_mutex_destroy(&stCtx.stLock);

  memset(&stStat, 0, sizeof(stStat));
  dm_mem_tag_stat(YW_MEM_TAG_AUDIO, &stStat);
  YW_CHECK(0u == stStat.u64LiveBlocks);
  return;
}

typedef struct yw_hotswitch_mock_dev yw_hotswitch_mock_dev_st;

typedef struct yw_hotswitch_mock_ctx
{
  dm_mutex_t stLock;
  uint32 u32OpenCnt;
  uint32 u32StartCnt;
  uint32 u32StandbyCnt;
  uint32 u32CloseCnt;
  int iFailNextOpen;
  int iFailNextStart;
  yw_hotswitch_mock_dev_st *pstLastStartedDev;
} yw_hotswitch_mock_ctx_st;

struct yw_hotswitch_mock_dev
{
  yw_hotswitch_mock_ctx_st *pstCtx;
  yw_audio_pcm_push_cb pfOnPcm;
  void *pvSink;
  uint32 u32DevID;
  int16 i16TagSample;
};

static int yw__hotswitch_mock_open(dm_in uint32 u32Rate, dm_in yw_audio_pcm_push_cb pfOnPcm,
                                   dm_io void *pvSink, dm_io void *pvCtx, dm_out void **ppvOut)
{
  yw_hotswitch_mock_ctx_st *pstC = (yw_hotswitch_mock_ctx_st *)pvCtx;
  yw_hotswitch_mock_dev_st *pstDev = NULL;
  uint32 u32Id = 0u;
  int iFail = 0;

  (void)u32Rate;
  dm_mutex_lock(&pstC->stLock);
  pstC->u32OpenCnt++;
  u32Id = pstC->u32OpenCnt;
  if (0 != pstC->iFailNextOpen)
  {
    pstC->iFailNextOpen = 0;
    iFail = 1;
  }
  dm_mutex_unlock(&pstC->stLock);
  if (0 != iFail)
  {
    return YW_ERR_MIC_BUSY;
  }
  pstDev = (yw_hotswitch_mock_dev_st *)dm_calloc(1u, sizeof(*pstDev));
  if (NULL == pstDev)
  {
    return DM_ALLOC;
  }
  pstDev->pstCtx = pstC;
  pstDev->pfOnPcm = pfOnPcm;
  pstDev->pvSink = pvSink;
  pstDev->u32DevID = u32Id;
  pstDev->i16TagSample = (int16)(1000 * (int)u32Id);
  *ppvOut = pstDev;
  return DM_SUCCESS;
}

static int yw__hotswitch_mock_start(dm_io void *pvDev)
{
  yw_hotswitch_mock_dev_st *pstDev = (yw_hotswitch_mock_dev_st *)pvDev;
  yw_hotswitch_mock_ctx_st *pstC = pstDev->pstCtx;
  int16 ai16Buf[320];
  size_t uI = 0u;
  int iFail = 0;

  dm_mutex_lock(&pstC->stLock);
  pstC->u32StartCnt++;
  if (0 != pstC->iFailNextStart)
  {
    pstC->iFailNextStart = 0;
    iFail = 1;
  }
  else
  {
    pstC->pstLastStartedDev = pstDev;
  }
  dm_mutex_unlock(&pstC->stLock);
  if (0 != iFail)
  {
    return YW_ERR_MIC_BUSY;
  }
  for (uI = 0u; uI < 320u; uI++)
  {
    ai16Buf[uI] = pstDev->i16TagSample;
  }
  pstDev->pfOnPcm(ai16Buf, 320u, pstDev->pvSink);
  return DM_SUCCESS;
}

static int yw__hotswitch_mock_stop_standby(dm_io void *pvDev)
{
  yw_hotswitch_mock_dev_st *pstDev = (yw_hotswitch_mock_dev_st *)pvDev;
  yw_hotswitch_mock_ctx_st *pstC = pstDev->pstCtx;

  dm_mutex_lock(&pstC->stLock);
  pstC->u32StandbyCnt++;
  dm_mutex_unlock(&pstC->stLock);
  return DM_SUCCESS;
}

static void yw__hotswitch_mock_close(dm_io void *pvDev)
{
  yw_hotswitch_mock_dev_st *pstDev = (yw_hotswitch_mock_dev_st *)pvDev;
  yw_hotswitch_mock_ctx_st *pstC = NULL;

  if (NULL == pstDev)
  {
    return;
  }
  pstC = pstDev->pstCtx;
  dm_mutex_lock(&pstC->stLock);
  pstC->u32CloseCnt++;
  if (pstC->pstLastStartedDev == pstDev)
  {
    pstC->pstLastStartedDev = NULL;
  }
  dm_mutex_unlock(&pstC->stLock);
  dm_free(pstDev);
  return;
}

static void yw__hotswitch_wait_counts(dm_io yw_hotswitch_mock_ctx_st *pstC, dm_in uint32 u32WantOpen,
                                      dm_in uint32 u32WantClose, dm_in uint32 u32Steps)
{
  uint32 u32I = 0u;
  for (u32I = 0u; u32I < u32Steps; u32I++)
  {
    uint32 u32O = 0u;
    uint32 u32Cl = 0u;
    dm_mutex_lock(&pstC->stLock);
    u32O = pstC->u32OpenCnt;
    u32Cl = pstC->u32CloseCnt;
    dm_mutex_unlock(&pstC->stLock);
    if ((u32O >= u32WantOpen) && (u32Cl >= u32WantClose))
    {
      break;
    }
    dm_sleep(5u);
  }
  return;
}

static void yw__hotswitch_push_from_active(dm_io yw_hotswitch_mock_ctx_st *pstC,
                                           dm_in int16 i16Val, dm_in size_t uCount)
{
  yw_audio_pcm_push_cb pfOnPcm = NULL;
  void *pvSink = NULL;
  int16 *pi16Buf = NULL;
  size_t uI = 0u;

  dm_mutex_lock(&pstC->stLock);
  if (NULL != pstC->pstLastStartedDev)
  {
    pfOnPcm = pstC->pstLastStartedDev->pfOnPcm;
    pvSink = pstC->pstLastStartedDev->pvSink;
  }
  dm_mutex_unlock(&pstC->stLock);
  if ((NULL == pfOnPcm) || (0u == uCount))
  {
    return;
  }
  pi16Buf = (int16 *)dm_malloc(uCount * sizeof(int16));
  if (NULL == pi16Buf)
  {
    return;
  }
  for (uI = 0u; uI < uCount; uI++)
  {
    pi16Buf[uI] = i16Val;
  }
  pfOnPcm(pi16Buf, uCount, pvSink);
  dm_free(pi16Buf);
  return;
}

/* YW-064 + YW-063: 录音中途热切麦（成功无断流 + 失败保原麦发 YW_ERR_MIC_BUSY）与前导裁剪边界单测 */
static void yw__test_yw064_live_hot_switch_and_trim_bounds(void)
{
  yw_audio_cap_t *pstCap = NULL;
  yw_audio_backend_st stBe;
  yw_audio_events_st stEv;
  yw_hotswitch_mock_ctx_st stCtx;
  yw_audio_wait_st stWait;
  yw_pcm_buf_st *pstSlice = NULL;
  size_t uOff = 0u;
  uint32 u32I = 0u;
  dm_mem_tag_stat_st stStat;

  memset(&stCtx, 0, sizeof(stCtx));
  YW_CHECK(0 == dm_mutex_init(&stCtx.stLock));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_create(&pstCap));

  memset(&stBe, 0, sizeof(stBe));
  stBe.pfOpen = yw__hotswitch_mock_open;
  stBe.pfStart = yw__hotswitch_mock_start;
  stBe.pfStopClose = yw__hotswitch_mock_close;
  stBe.pvBackendCtx = &stCtx;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_backend(pstCap, &stBe));

  memset(&stWait, 0, sizeof(stWait));
  memset(&stEv, 0, sizeof(stEv));
  stEv.pfOnWarn = yw__on_audio_warn;
  stEv.pvUser = &stWait;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_events(pstCap, &stEv));

  /* 1) 起录 dev#1 -> 推入 320 样本(值 1000) -> 录音中途切麦平滑热切至 dev#2(值 2000) 无断流不丢帧 */
  YW_CHECK(DM_SUCCESS == yw_audio_cap_start_async(pstCap, 960u));
  yw__hotswitch_wait_counts(&stCtx, 1u, 0u, 100u);
  for (u32I = 0u; u32I < 40u; u32I++)
  {
    uOff = 0u;
    if (DM_SUCCESS == yw_audio_cap_slice_pcm(pstCap, 960u, &uOff, 320u, &pstSlice))
    {
      yw_pcm_buf_free(pstSlice);
      pstSlice = NULL;
      break;
    }
    dm_sleep(5u);
  }
  YW_CHECK(320u == uOff);

  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_device(pstCap, "USB Studio Mic"));
  yw__hotswitch_wait_counts(&stCtx, 2u, 1u, 100u);
  (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
  dm_mutex_lock(&stCtx.stLock);
  YW_CHECK((2u == stCtx.u32OpenCnt) && (2u == stCtx.u32StartCnt) && (1u == stCtx.u32CloseCnt));
  dm_mutex_unlock(&stCtx.stLock);
  YW_CHECK(0 == stWait.iGotWarn);

  /* 验证缓冲无清空且两段连续：前 320 为 dev#1(1000)，后 320 为 dev#2(2000) */
  uOff = 0u;
  pstSlice = NULL;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_slice_pcm(pstCap, 960u, &uOff, 0u, &pstSlice));
  YW_CHECK((NULL != pstSlice) && (640u == pstSlice->uSampleCount));
  if ((NULL != pstSlice) && (640u == pstSlice->uSampleCount))
  {
    YW_CHECK(1000 == pstSlice->pi16Samples[0]);
    YW_CHECK(1000 == pstSlice->pi16Samples[319]);
    YW_CHECK(2000 == pstSlice->pi16Samples[320]);
    YW_CHECK(2000 == pstSlice->pi16Samples[639]);
  }
  yw_pcm_buf_free(pstSlice);
  pstSlice = NULL;

  /* 2) 热切打开失败：保留当前 dev#2 继续录并向主线程发出 YW_ERR_MIC_BUSY 非致命预警 */
  dm_mutex_lock(&stCtx.stLock);
  stCtx.iFailNextOpen = 1;
  dm_mutex_unlock(&stCtx.stLock);
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_device(pstCap, "Broken Bluetooth Mic"));
  for (u32I = 0u; (u32I < 100u) && (0 == stWait.iGotWarn); u32I++)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    dm_sleep(5u);
  }
  YW_CHECK(1 == stWait.iGotWarn);
  YW_CHECK(YW_ERR_MIC_BUSY == stWait.iWarnCode);
  YW_CHECK(960u == stWait.u64WarnUtter);
  dm_mutex_lock(&stCtx.stLock);
  YW_CHECK((3u == stCtx.u32OpenCnt) && (2u == stCtx.u32StartCnt) && (1u == stCtx.u32CloseCnt));
  dm_mutex_unlock(&stCtx.stLock);

  /* 2b) 热切启动失败：释放新设备、保留原 dev#2 继续录并再次发出 YW_ERR_MIC_BUSY 预警 */
  stWait.iGotWarn = 0;
  stWait.iWarnCode = 0;
  stWait.u64WarnUtter = 0u;
  dm_mutex_lock(&stCtx.stLock);
  stCtx.iFailNextStart = 1;
  dm_mutex_unlock(&stCtx.stLock);
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_device(pstCap, "Busy Mic"));
  for (u32I = 0u; (u32I < 100u) && (0 == stWait.iGotWarn); u32I++)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    dm_sleep(5u);
  }
  YW_CHECK(1 == stWait.iGotWarn);
  YW_CHECK(YW_ERR_MIC_BUSY == stWait.iWarnCode);
  YW_CHECK(960u == stWait.u64WarnUtter);
  dm_mutex_lock(&stCtx.stLock);
  YW_CHECK((4u == stCtx.u32OpenCnt) && (3u == stCtx.u32StartCnt) && (2u == stCtx.u32CloseCnt));
  YW_CHECK(NULL != stCtx.pstLastStartedDev);
  dm_mutex_unlock(&stCtx.stLock);

  /* 原 dev#2 仍存活，继续推入 320 样本(值 3333) -> 总计 960 样本无中断 */
  yw__hotswitch_push_from_active(&stCtx, 3333, 320u);

  /* 3) yw_audio_cap_trim_leading_pcm 边界校验 */
  YW_CHECK(DM_INVALID == yw_audio_cap_trim_leading_pcm(NULL, 960u, 320u));
  YW_CHECK(DM_INVALID == yw_audio_cap_trim_leading_pcm(pstCap, 0u, 320u));
  /* 代次不匹配：安全无操作 */
  YW_CHECK(DM_SUCCESS == yw_audio_cap_trim_leading_pcm(pstCap, 999u, 100u));
  /* 阈值 >= 当前样本数：O(1) 无操作 */
  YW_CHECK(DM_SUCCESS == yw_audio_cap_trim_leading_pcm(pstCap, 960u, 1000u));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_trim_leading_pcm(pstCap, 960u, 960u));
  uOff = 0u;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_slice_pcm(pstCap, 960u, &uOff, 0u, &pstSlice));
  YW_CHECK((NULL != pstSlice) && (960u == pstSlice->uSampleCount));
  yw_pcm_buf_free(pstSlice);
  pstSlice = NULL;

  /* 裁剪至尾部 320 样本：应精确保留最后一段(值 3333) 且时长更新为 20ms */
  YW_CHECK(DM_SUCCESS == yw_audio_cap_trim_leading_pcm(pstCap, 960u, 320u));
  uOff = 0u;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_slice_pcm(pstCap, 960u, &uOff, 0u, &pstSlice));
  YW_CHECK((NULL != pstSlice) && (320u == pstSlice->uSampleCount) &&
           (20u == pstSlice->u32DurationMs));
  if ((NULL != pstSlice) && (320u == pstSlice->uSampleCount))
  {
    YW_CHECK(3333 == pstSlice->pi16Samples[0]);
    YW_CHECK(3333 == pstSlice->pi16Samples[319]);
  }
  yw_pcm_buf_free(pstSlice);
  pstSlice = NULL;

  /* 裁剪至 0 样本：清空缓冲且不断麦，随后新样本仍可正常写入并停录收口 */
  YW_CHECK(DM_SUCCESS == yw_audio_cap_trim_leading_pcm(pstCap, 960u, 0u));
  uOff = 0u;
  YW_CHECK(DM_NOT_FOUND == yw_audio_cap_slice_pcm(pstCap, 960u, &uOff, 0u, &pstSlice));
  yw__hotswitch_push_from_active(&stCtx, 4444, 640u);

  stWait.iGotDone = 0;
  stWait.pstBuf = NULL;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_stop_async(pstCap, 960u, yw__on_audio_done, &stWait));
  yw__spin_audio(&stWait);
  YW_CHECK((1 == stWait.iGotDone) && (DM_SUCCESS == stWait.iErr) && (NULL != stWait.pstBuf));
  if (NULL != stWait.pstBuf)
  {
    YW_CHECK((640u == stWait.pstBuf->uSampleCount) && (40u == stWait.pstBuf->u32DurationMs));
    YW_CHECK((4444 == stWait.pstBuf->pi16Samples[0]) && (4444 == stWait.pstBuf->pi16Samples[639]));
    yw_pcm_buf_free(stWait.pstBuf);
  }

  yw_audio_cap_destroy(pstCap);
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  dm_mutex_destroy(&stCtx.stLock);

  /* 4) YW-064 P1 回归：热切麦 B 失败后停录须强制释放旧麦 A（禁止入 standby），下次起录重开命中新麦 B */
  memset(&stCtx, 0, sizeof(stCtx));
  YW_CHECK(0 == dm_mutex_init(&stCtx.stLock));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_create(&pstCap));

  memset(&stBe, 0, sizeof(stBe));
  stBe.pfOpen = yw__hotswitch_mock_open;
  stBe.pfStart = yw__hotswitch_mock_start;
  stBe.pfStopStandby = yw__hotswitch_mock_stop_standby;
  stBe.pfStopClose = yw__hotswitch_mock_close;
  stBe.pvBackendCtx = &stCtx;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_backend(pstCap, &stBe));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_standby_ms(pstCap, 5000u));

  memset(&stWait, 0, sizeof(stWait));
  memset(&stEv, 0, sizeof(stEv));
  stEv.pfOnWarn = yw__on_audio_warn;
  stEv.pvUser = &stWait;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_events(pstCap, &stEv));

  /* 4a) 麦 A 起录（dev#1，样本值 1000） */
  YW_CHECK(DM_SUCCESS == yw_audio_cap_start_async(pstCap, 970u));
  yw__hotswitch_wait_counts(&stCtx, 1u, 0u, 100u);
  for (u32I = 0u; u32I < 40u; u32I++)
  {
    uOff = 0u;
    if (DM_SUCCESS == yw_audio_cap_slice_pcm(pstCap, 970u, &uOff, 320u, &pstSlice))
    {
      yw_pcm_buf_free(pstSlice);
      pstSlice = NULL;
      break;
    }
    dm_sleep(5u);
  }
  YW_CHECK(320u == uOff);

  /* 4b) 录音中途热切麦 B 失败 -> 保留麦 A 继续录并触发 YW_ERR_MIC_BUSY */
  dm_mutex_lock(&stCtx.stLock);
  stCtx.iFailNextOpen = 1;
  dm_mutex_unlock(&stCtx.stLock);
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_device(pstCap, "Mic B"));
  for (u32I = 0u; (u32I < 100u) && (0 == stWait.iGotWarn); u32I++)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    dm_sleep(5u);
  }
  YW_CHECK((1 == stWait.iGotWarn) && (YW_ERR_MIC_BUSY == stWait.iWarnCode));

  /* 4c) 停录：旧麦 A 代次落后于当前首选麦 B，必须走 pfStopClose 强制释放，绝不调用 pfStopStandby */
  stWait.iGotDone = 0;
  stWait.pstBuf = NULL;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_stop_async(pstCap, 970u, yw__on_audio_done, &stWait));
  yw__spin_audio(&stWait);
  YW_CHECK((1 == stWait.iGotDone) && (DM_SUCCESS == stWait.iErr) && (NULL != stWait.pstBuf));
  yw_pcm_buf_free(stWait.pstBuf);
  stWait.pstBuf = NULL;
  dm_mutex_lock(&stCtx.stLock);
  YW_CHECK((0u == stCtx.u32StandbyCnt) && (1u == stCtx.u32CloseCnt) && (2u == stCtx.u32OpenCnt));
  dm_mutex_unlock(&stCtx.stLock);

  /* 4d) 麦 B 恢复后再次起录：必须重新 pfOpen 命中新麦 B（dev#3，样本值 3000），而非复用旧麦 A */
  stWait.iGotDone = 0;
  stWait.pstBuf = NULL;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_start_async(pstCap, 971u));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_stop_async(pstCap, 971u, yw__on_audio_done, &stWait));
  yw__spin_audio(&stWait);
  YW_CHECK((1 == stWait.iGotDone) && (DM_SUCCESS == stWait.iErr) && (NULL != stWait.pstBuf));
  if (NULL != stWait.pstBuf)
  {
    YW_CHECK((320u == stWait.pstBuf->uSampleCount) && (3000 == stWait.pstBuf->pi16Samples[0]));
    yw_pcm_buf_free(stWait.pstBuf);
    stWait.pstBuf = NULL;
  }
  dm_mutex_lock(&stCtx.stLock);
  YW_CHECK((3u == stCtx.u32OpenCnt) && (2u == stCtx.u32StartCnt) && (1u == stCtx.u32StandbyCnt) &&
           (1u == stCtx.u32CloseCnt));
  dm_mutex_unlock(&stCtx.stLock);

  yw_audio_cap_destroy(pstCap);
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  dm_mutex_destroy(&stCtx.stLock);

  memset(&stStat, 0, sizeof(stStat));
  dm_mem_tag_stat(YW_MEM_TAG_AUDIO, &stStat);
  YW_CHECK(0u == stStat.u64LiveBlocks);
  return;
}

int main(int argc, char **argv)
{
  if ((argc > 1) && (0 == strcmp(argv[1], "--voice-worker")))
  {
    return yw__spy_worker_main();
  }
  dm_mem_tag_init();
  yw__test_audio_lossless_passthrough();
  yw__test_audio_capture();
  yw__test_audio_hot_standby();
  yw__test_audio_slow_keep_running_standby();
  yw__test_yw064_live_hot_switch_and_trim_bounds();
  yw__test_asr_serial_and_m02();
  yw__test_stream_text_clean_case();
  yw__test_mic_device_select_and_cfg();
  yw__test_qwen3_hotwords_and_overlap();
  yw__test_voice_worker_pool_lifecycle();
  yw__test_vw_lang_flags_and_zero_unload();
  yw__test_sensevoice_selection_and_cfg();
  yw__test_asr_lang_probe();

  (void)fprintf(stderr, "test_audio_asr: pass=%d fail=%d\n", g_iPass, g_iFail);
  return (0 == g_iFail) ? 0 : 1;
}
