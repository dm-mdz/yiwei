/**
 ******************************************************************************
 * @file    yw_audio_cap.c
 * @brief   专用音频控制线程、独立 PCM 缓冲所有权移交与 55s/60s 护栏实现（D-06/R-01，零 OS 宏）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.svc.audio"
#include "yw_audio_cap.h"
#include "../common/yw_str_util.h"
#include "yw_cfg.h"
#include <dm.h>
#include <dm/log.h>
#include <dm/mem.h>

#include <math.h>   /* sqrt */
#include <stdio.h>  /* snprintf */
#include <string.h> /* memcpy / memset / strcmp / strlen / strncmp / strstr */

#if defined(YW_HAVE_MINIAUDIO)
#define MA_NO_ENCODING
#define MA_NO_DECODING
#define MA_NO_GENERATION
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#include <miniaudio.h>
#endif

#define YW__AUDIO_CMD_Q_CAP 32u
#define YW__AUDIO_OUT_Q_CAP 64u
#define YW__AUDIO_INIT_CAP 16000u         /* 初始 1s 缓冲（32 KB），按需倍增并硬封顶 960000 样本 */
#define YW__AUDIO_STANDBY_MS 15000u       /* 快启设备：停录熄灯后 15s 句柄热待命 */
#define YW__AUDIO_SLOW_STANDBY_MS 120000u /* 慢启设备：不断流静默保活 120s（2 分钟），0ms 瞬开 */
#define YW__AUDIO_SLOW_START_MS 150u      /* pfStart 实测耗时 > 150ms 判定为慢启设备（如蓝牙 HFP） */
#define YW__AUDIO_MISS_CACHE_MS 2000u     /* 优先麦缺失极短缓存(2s)，防重复探测又不阻塞热插拔恢复 */
#define YW__AUDIO_PERIOD_MS 10u           /* 10ms 低延迟采集帧周期，缩短首包 PCM 到达耗时 */

typedef enum yw__audio_cmd_kind
{
  YW__AUDIO_CMD_START = 1,
  YW__AUDIO_CMD_STOP = 2,
  YW__AUDIO_CMD_CANCEL = 3,
  YW__AUDIO_CMD_AUTO_STOP = 4,
  YW__AUDIO_CMD_SWITCH_DEV = 5
} yw__audio_cmd_kind_et;

typedef struct yw__audio_cmd
{
  yw__audio_cmd_kind_et eKind;
  uint64 u64UtterID;
  yw_audio_done_cb pfOnDone;
  void *pvUser;
} yw__audio_cmd_st;

typedef enum yw__audio_out_kind
{
  YW__AUDIO_OUT_DONE = 1,
  YW__AUDIO_OUT_WARN = 2
} yw__audio_out_kind_et;

typedef struct yw__audio_out
{
  yw__audio_out_kind_et eKind;
  uint64 u64UtterID;
  int iCode;
  yw_pcm_buf_st *pstOwnedBuf;
  yw_audio_done_cb pfOnDone;
  yw_audio_warn_cb pfOnWarn;
  void *pvUser;
} yw__audio_out_st;

struct yw_audio_cap
{
  yw_audio_backend_st stBackend;
  yw_audio_events_st stEvents;

  dm_thread_t stWorker;
  dm_mutex_t stCtrlLock;
  dm_cond_t stCtrlCond;
  dm_mutex_t stPcmLock;
  dm_async_st *pstDoneAsync;

  yw__audio_cmd_st astCmdQ[YW__AUDIO_CMD_Q_CAP];
  uint32 u32CmdHead;
  uint32 u32CmdTail;
  uint32 u32CmdCnt;

  yw__audio_out_st astOutQ[YW__AUDIO_OUT_Q_CAP];
  uint32 u32OutHead;
  uint32 u32OutTail;
  uint32 u32OutCnt;

  /* 仅音频控制线程读写的设备句柄与自适应保活状态 */
  void *pvActiveDev;
  void *pvStandbyDev;
  void (*pfStandbyClose)(dm_io void *pvDev);
  bool_t (*pfStandbyIsRunning)(dm_io void *pvDev);
  uint64 u64StandbyEnteredNs;
  uint32 u32StandbyEpoch;
  uint8 u8ActiveSlowStart;
  uint8 u8StandbyKeepRunning;
  uint32 u32ActiveDevEpoch;
  uint8 u8OpenStrictPreferred;
  uint8 u8OpenFellBackDefault;
  uint8 u8ActiveFallbackDefault;
  uint64 u64ActiveUtterID;
  int iOpenErr;
#if defined(YW_HAVE_MINIAUDIO)
  ma_context stMaCtx;
  uint8 u8HasMaCtx;
  char acMissingPrefDev[YW_AUDIO_DEV_NAME_CAP];
  uint64 u64MissingUntilNs;
  uint32 u32MissingEpoch;
#endif

  /* 受 stPcmLock 保护的采集缓冲与实时状态 */
  yw_pcm_buf_st *pstActiveBuf;
  uint64 u64TotalSamples;
  uint8 u8AcceptingPcm;
  uint8 u8Level0_100;
  uint8 u8UtterPeakLevel;
  uint8 u8WarnSent;
  uint8 u8MaxReached;

  /* 若满 60s 自动截停但未注册 pfOnAutoStop，暂存待 stop_async 领走 */
  yw_pcm_buf_st *pstAutoStoppedBuf;
  uint64 u64AutoStoppedUtterID;

  /* 正在音频工作线程执行的命令对应的用户上下文，受 stCtrlLock 保护用于防销毁期 UAF */
  void *pvActiveUser;
  uint8 u8ActiveDetached;

  /* 受 stCtrlLock 保护的优先麦克风设备名与热保活控制（空串=自动跟随系统默认） */
  char acPreferredDev[YW_AUDIO_DEV_NAME_CAP];
  uint32 u32DevEpoch;
  uint32 u32StandbyMs;
  uint32 u32SlowThreshMs;
  uint32 u32SlowStandbyMs;
  uint8 u8StandbyDirty;

  uint8 u8CtrlLockInited;
  uint8 u8CtrlCondInited;
  uint8 u8PcmLockInited;
  uint8 u8ThreadStarted;
  uint8 u8Stop;
};

yw_pcm_buf_st *yw_pcm_buf_alloc(dm_in uint64 u64UtterID, dm_in size_t uCapSamples)
{
  yw_pcm_buf_st *pstBuf = NULL;

  if (uCapSamples > YW_AUDIO_MAX_SAMPLES)
  {
    return NULL;
  }
  pstBuf = (yw_pcm_buf_st *)dm_calloc_tag(1u, sizeof(*pstBuf), YW_MEM_TAG_AUDIO);
  if (NULL == pstBuf)
  {
    return NULL;
  }
  pstBuf->u64UtterID = u64UtterID;
  if (uCapSamples > 0u)
  {
    pstBuf->pi16Samples = (int16 *)dm_malloc_tag(uCapSamples * sizeof(int16), YW_MEM_TAG_AUDIO);
    if (NULL == pstBuf->pi16Samples)
    {
      dm_free_tag(pstBuf);
      return NULL;
    }
    pstBuf->uSampleCap = uCapSamples;
  }
  return pstBuf;
}

void yw_pcm_buf_free(dm_io yw_pcm_buf_st *pstBuf)
{
  if (NULL == pstBuf)
  {
    return;
  }
  if (NULL != pstBuf->pi16Samples)
  {
    dm_free_tag(pstBuf->pi16Samples);
    pstBuf->pi16Samples = NULL;
  }
  dm_free_tag(pstBuf);
  return;
}

#if defined(YW_HAVE_MINIAUDIO)
typedef struct yw__ma_dev
{
  ma_device stDev;
  ma_context stOwnedCtx;
  uint8 u8HasOwnedCtx;
  yw_audio_pcm_push_cb pfOnPcm;
  void *pvSink;
} yw__ma_dev_st;

static void yw__ma_data_cb(ma_device *pstDev, void *pvOut, const void *pvIn, ma_uint32 u32Frames)
{
  yw__ma_dev_st *pstWrap = (yw__ma_dev_st *)pstDev->pUserData;

  (void)pvOut;
  if ((NULL != pstWrap) && (NULL != pstWrap->pfOnPcm) && (NULL != pvIn) && (u32Frames > 0u))
  {
    pstWrap->pfOnPcm((const int16 *)pvIn, (size_t)u32Frames, pstWrap->pvSink);
  }
  return;
}

static int yw__ma_err_to_yw(dm_in ma_result eRes)
{
  if (MA_SUCCESS == eRes)
  {
    return DM_SUCCESS;
  }
  if (MA_ACCESS_DENIED == eRes)
  {
    return YW_ERR_MIC_PERM;
  }
  return YW_ERR_MIC_BUSY;
}

static ma_result yw__audio_ensure_ma_ctx(dm_io yw_audio_cap_t *pstCap)
{
  ma_result eRes = MA_SUCCESS;

  if (NULL == pstCap)
  {
    return MA_INVALID_ARGS;
  }
  if (0u != pstCap->u8HasMaCtx)
  {
    return MA_SUCCESS;
  }
  eRes = ma_context_init(NULL, 0u, NULL, &pstCap->stMaCtx);
  if (MA_SUCCESS == eRes)
  {
    pstCap->u8HasMaCtx = 1u;
  }
  return eRes;
}

static ma_result yw__audio_rebuild_ma_ctx(dm_io yw_audio_cap_t *pstCap)
{
  if (NULL == pstCap)
  {
    return MA_INVALID_ARGS;
  }
  if (0u != pstCap->u8HasMaCtx)
  {
    (void)ma_context_uninit(&pstCap->stMaCtx);
    pstCap->u8HasMaCtx = 0u;
  }
  return yw__audio_ensure_ma_ctx(pstCap);
}

static ma_result yw__audio_try_open_pref_on_ctx(dm_io ma_context *pstCtx,
                                                dm_io yw__ma_dev_st *pstWrap,
                                                dm_in const char *pcPrefName,
                                                dm_io ma_device_config *pstCfg,
                                                dm_out uint32 *pu32DevCntOut,
                                                dm_out char *pcMatchedOut, dm_in size_t uMatchedCap)
{
  ma_device_info *pstCapDevs = NULL;
  ma_uint32 u32CapCnt = 0u;
  yw_audio_dev_info_st astDevs[YW_AUDIO_DEV_MAX];
  uint32 u32Cnt = 0u;
  uint32 u32I = 0u;
  int iMatch = -1;

  if (NULL != pu32DevCntOut)
  {
    *pu32DevCntOut = 0u;
  }
  if ((NULL != pcMatchedOut) && (uMatchedCap > 0u))
  {
    pcMatchedOut[0] = '\0';
  }
  if (MA_SUCCESS != ma_context_get_devices(pstCtx, NULL, NULL, &pstCapDevs, &u32CapCnt))
  {
    return MA_ERROR;
  }
  u32Cnt = (u32CapCnt > YW_AUDIO_DEV_MAX) ? YW_AUDIO_DEV_MAX : (uint32)u32CapCnt;
  if (NULL != pu32DevCntOut)
  {
    *pu32DevCntOut = u32Cnt;
  }
  memset(astDevs, 0, sizeof(astDevs));
  for (u32I = 0u; u32I < u32Cnt; u32I++)
  {
    yw_str_copy(astDevs[u32I].acName, sizeof(astDevs[u32I].acName), pstCapDevs[u32I].name);
    astDevs[u32I].bIsDefault = (MA_FALSE != pstCapDevs[u32I].isDefault) ? DM_TRUE : DM_FALSE;
  }
  iMatch = yw_audio_cap_match_device(astDevs, u32Cnt, pcPrefName);
  if (iMatch < 0)
  {
    return MA_DEVICE_NOT_INITIALIZED;
  }
  if ((NULL != pcMatchedOut) && (uMatchedCap > 0u))
  {
    yw_str_copy(pcMatchedOut, uMatchedCap, astDevs[iMatch].acName);
  }
  pstCfg->capture.pDeviceID = &pstCapDevs[iMatch].id;
  return ma_device_init(pstCtx, pstCfg, &pstWrap->stDev);
}

static ma_result yw__audio_open_preferred_ma(dm_io yw_audio_cap_t *pstCap,
                                             dm_io yw__ma_dev_st *pstWrap,
                                             dm_in const char *pcPrefName,
                                             dm_in uint32 u32CurEpoch,
                                             dm_io ma_device_config *pstCfg)
{
  char acMatched[YW_AUDIO_DEV_NAME_CAP];
  uint32 u32Cnt = 0u;
  ma_result eRes = MA_ERROR;
  uint64 u64NowNs = dm_hrtime();

  acMatched[0] = '\0';
  if ((u32CurEpoch == pstCap->u32MissingEpoch) && (u64NowNs < pstCap->u64MissingUntilNs) &&
      (0 == strcmp(pstCap->acMissingPrefDev, pcPrefName)))
  {
    return MA_DEVICE_NOT_INITIALIZED;
  }
  eRes = yw__audio_try_open_pref_on_ctx(&pstCap->stMaCtx, pstWrap, pcPrefName, pstCfg, &u32Cnt,
                                        acMatched, sizeof(acMatched));
  if (MA_SUCCESS != eRes)
  {
    /* YW-064: 热插拔后缓存的 ma_context 可能陈旧，重建一次上下文重试匹配与打开 */
    if ((NULL == pstCap->pvActiveDev) && (NULL == pstCap->pvStandbyDev))
    {
      if (MA_SUCCESS == yw__audio_rebuild_ma_ctx(pstCap))
      {
        eRes = yw__audio_try_open_pref_on_ctx(&pstCap->stMaCtx, pstWrap, pcPrefName, pstCfg,
                                              &u32Cnt, acMatched, sizeof(acMatched));
      }
    }
    else if (MA_SUCCESS == ma_context_init(NULL, 0u, NULL, &pstWrap->stOwnedCtx))
    {
      pstWrap->u8HasOwnedCtx = 1u;
      eRes = yw__audio_try_open_pref_on_ctx(&pstWrap->stOwnedCtx, pstWrap, pcPrefName, pstCfg,
                                            &u32Cnt, acMatched, sizeof(acMatched));
      if (MA_SUCCESS != eRes)
      {
        (void)ma_context_uninit(&pstWrap->stOwnedCtx);
        pstWrap->u8HasOwnedCtx = 0u;
      }
    }
  }
  if (MA_SUCCESS == eRes)
  {
    pstCap->acMissingPrefDev[0] = '\0';
    pstCap->u64MissingUntilNs = 0u;
    return MA_SUCCESS;
  }
  if ('\0' == acMatched[0])
  {
    DM_LOG_WARN("preferred mic '%s' not found among %u devices after ctx refresh", pcPrefName,
                (unsigned)u32Cnt);
  }
  else
  {
    DM_LOG_WARN("preferred mic '%s' open failed after ctx refresh (ma_result=%d)", acMatched,
                (int)eRes);
  }
  yw_str_copy(pstCap->acMissingPrefDev, sizeof(pstCap->acMissingPrefDev), pcPrefName);
  pstCap->u32MissingEpoch = u32CurEpoch;
  pstCap->u64MissingUntilNs = dm_hrtime() + (uint64)YW__AUDIO_MISS_CACHE_MS * 1000000ULL;
  return eRes;
}

static int yw__audio_default_open(dm_in uint32 u32SampleRate, dm_in yw_audio_pcm_push_cb pfOnPcm,
                                  dm_io void *pvSink, dm_io void *pvBackendCtx,
                                  dm_out void **ppvDevOut)
{
  yw_audio_cap_t *pstCap = (yw_audio_cap_t *)pvBackendCtx;
  yw__ma_dev_st *pstWrap = NULL;
  ma_device_config stCfg;
  char acPref[YW_AUDIO_DEV_NAME_CAP];
  uint32 u32CurEpoch = 0u;
  ma_result eRes = MA_ERROR;

  acPref[0] = '\0';
  if (NULL != pstCap)
  {
    dm_mutex_lock(&pstCap->stCtrlLock);
    yw_str_copy(acPref, sizeof(acPref), pstCap->acPreferredDev);
    u32CurEpoch = pstCap->u32DevEpoch;
    dm_mutex_unlock(&pstCap->stCtrlLock);
  }
  pstWrap = (yw__ma_dev_st *)dm_calloc_tag(1u, sizeof(*pstWrap), YW_MEM_TAG_AUDIO);
  if (NULL == pstWrap)
  {
    return DM_ALLOC;
  }
  pstWrap->pfOnPcm = pfOnPcm;
  pstWrap->pvSink = pvSink;

  stCfg = ma_device_config_init(ma_device_type_capture);
  stCfg.capture.format = ma_format_s16;
  stCfg.capture.channels = YW_AUDIO_CHANNELS;
  stCfg.sampleRate = u32SampleRate;
  stCfg.periodSizeInMilliseconds = YW__AUDIO_PERIOD_MS;
  stCfg.wasapi.noHardwareOffloading = MA_TRUE;
  stCfg.dataCallback = yw__ma_data_cb;
  stCfg.pUserData = pstWrap;

  if ((NULL != pstCap) && (MA_SUCCESS == yw__audio_ensure_ma_ctx(pstCap)))
  {
    if ('\0' != acPref[0])
    {
      eRes = yw__audio_open_preferred_ma(pstCap, pstWrap, acPref, u32CurEpoch, &stCfg);
      if (MA_SUCCESS != eRes)
      {
        if (0u != pstCap->u8OpenStrictPreferred)
        {
          dm_free_tag(pstWrap);
          return yw__ma_err_to_yw(eRes);
        }
        stCfg.capture.pDeviceID = NULL;
        eRes = (0u != pstCap->u8HasMaCtx) ? ma_device_init(&pstCap->stMaCtx, &stCfg, &pstWrap->stDev)
                                          : ma_device_init(NULL, &stCfg, &pstWrap->stDev);
        if (MA_SUCCESS == eRes)
        {
          pstCap->u8OpenFellBackDefault = 1u;
        }
      }
    }
    else
    {
      eRes = ma_device_init(&pstCap->stMaCtx, &stCfg, &pstWrap->stDev);
    }
  }
  else
  {
    eRes = ma_device_init(NULL, &stCfg, &pstWrap->stDev);
  }
  if (MA_SUCCESS != eRes)
  {
    DM_LOG_WARN("miniaudio capture open failed (ma_result=%d)", (int)eRes);
    if (0u != pstWrap->u8HasOwnedCtx)
    {
      (void)ma_context_uninit(&pstWrap->stOwnedCtx);
      pstWrap->u8HasOwnedCtx = 0u;
    }
    dm_free_tag(pstWrap);
    return yw__ma_err_to_yw(eRes);
  }
  *ppvDevOut = pstWrap;
  return DM_SUCCESS;
}

static int yw__audio_default_start(dm_io void *pvDev)
{
  yw__ma_dev_st *pstWrap = (yw__ma_dev_st *)pvDev;
  ma_result eRes = MA_SUCCESS;

  if (NULL == pstWrap)
  {
    return DM_INVALID;
  }
  eRes = ma_device_start(&pstWrap->stDev);
  if (MA_SUCCESS != eRes)
  {
    DM_LOG_WARN("miniaudio capture start failed (ma_result=%d)", (int)eRes);
    return yw__ma_err_to_yw(eRes);
  }
  return DM_SUCCESS;
}

static int yw__audio_default_stop_standby(dm_io void *pvDev)
{
  yw__ma_dev_st *pstWrap = (yw__ma_dev_st *)pvDev;
  ma_result eRes = MA_SUCCESS;

  if (NULL == pstWrap)
  {
    return DM_INVALID;
  }
  eRes = ma_device_stop(&pstWrap->stDev);
  if (MA_SUCCESS != eRes)
  {
    DM_LOG_WARN("miniaudio capture stop-standby failed (ma_result=%d), releasing device",
                (int)eRes);
    return yw__ma_err_to_yw(eRes);
  }
  return DM_SUCCESS;
}

static bool_t yw__audio_default_is_running(dm_io void *pvDev)
{
  const yw__ma_dev_st *pstWrap = (const yw__ma_dev_st *)pvDev;

  if (NULL == pstWrap)
  {
    return DM_FALSE;
  }
  return (MA_FALSE != ma_device_is_started(&pstWrap->stDev)) ? DM_TRUE : DM_FALSE;
}

static void yw__audio_default_stop_close(dm_io void *pvDev)
{
  yw__ma_dev_st *pstWrap = (yw__ma_dev_st *)pvDev;

  if (NULL == pstWrap)
  {
    return;
  }
  ma_device_uninit(&pstWrap->stDev);
  if (0u != pstWrap->u8HasOwnedCtx)
  {
    (void)ma_context_uninit(&pstWrap->stOwnedCtx);
    pstWrap->u8HasOwnedCtx = 0u;
  }
  dm_free_tag(pstWrap);
  return;
}
#else
static int yw__audio_default_open(dm_in uint32 u32SampleRate, dm_in yw_audio_pcm_push_cb pfOnPcm,
                                  dm_io void *pvSink, dm_io void *pvBackendCtx,
                                  dm_out void **ppvDevOut)
{
  (void)u32SampleRate;
  (void)pfOnPcm;
  (void)pvSink;
  (void)pvBackendCtx;
  *ppvDevOut = (void *)(uintptr_t)1u;
  return DM_SUCCESS;
}

static int yw__audio_default_start(dm_io void *pvDev)
{
  (void)pvDev;
  return DM_SUCCESS;
}

static int yw__audio_default_stop_standby(dm_io void *pvDev)
{
  (void)pvDev;
  return DM_SUCCESS;
}

static bool_t yw__audio_default_is_running(dm_io void *pvDev)
{
  (void)pvDev;
  return DM_TRUE;
}

static void yw__audio_default_stop_close(dm_io void *pvDev)
{
  (void)pvDev;
  return;
}
#endif

static void yw__audio_on_async_close(dm_io dm_handle_st *pstHandle)
{
  dm_free_tag(pstHandle);
  return;
}

static uint8 yw__audio_calc_level(dm_in const int16 *pi16Samples, dm_in size_t uCount)
{
  double dSumSq = 0.0;
  double dRms = 0.0;
  double dDb = 0.0;
  double dLin = 0.0;
  double dNorm = 0.0;
  size_t uI = 0u;

  if ((NULL == pi16Samples) || (0u == uCount))
  {
    return 0u;
  }
  for (uI = 0u; uI < uCount; uI++)
  {
    double dVal = (double)pi16Samples[uI];
    dSumSq += dVal * dVal;
  }
  if (dSumSq <= 0.0)
  {
    return 0u;
  }
  dRms = sqrt(dSumSq / (double)uCount);
  if (dRms <= 1e-6)
  {
    return 0u;
  }
  /* 对数 + 感知幂曲线：-50 dBFS -> 0，-20 dBFS -> 100，pow(0.55) 推满桌面麦正常人声至 70..100 */
  dDb = 20.0 * log10(dRms / 32768.0);
  dLin = (dDb + 50.0) / 30.0;
  if (dLin <= 0.0)
  {
    return 0u;
  }
  if (dLin >= 1.0)
  {
    return 100u;
  }
  dNorm = pow(dLin, 0.55) * 100.0;
  if (dNorm >= 100.0)
  {
    return 100u;
  }
  return (uint8)(dNorm + 0.5);
}

static int yw__audio_push_out_locked(dm_io yw_audio_cap_t *pstCap,
                                     dm_in const yw__audio_out_st *pstItem)
{
  if (pstCap->u32OutCnt >= YW__AUDIO_OUT_Q_CAP)
  {
    return DM_BUSY;
  }
  pstCap->astOutQ[pstCap->u32OutTail] = *pstItem;
  pstCap->u32OutTail = (pstCap->u32OutTail + 1u) % YW__AUDIO_OUT_Q_CAP;
  pstCap->u32OutCnt++;
  if (NULL != pstCap->pstDoneAsync)
  {
    (void)dm_async_send(pstCap->pstDoneAsync);
  }
  return DM_SUCCESS;
}

static void yw__audio_emit_warn(dm_io yw_audio_cap_t *pstCap, dm_in uint64 u64UtterID,
                                dm_in int iWarnCode)
{
  yw__audio_out_st stWarn;

  if ((NULL == pstCap) || (0u == u64UtterID) || (0 == iWarnCode))
  {
    return;
  }
  memset(&stWarn, 0, sizeof(stWarn));
  stWarn.eKind = YW__AUDIO_OUT_WARN;
  stWarn.u64UtterID = u64UtterID;
  stWarn.iCode = iWarnCode;
  dm_mutex_lock(&pstCap->stCtrlLock);
  stWarn.pfOnWarn = pstCap->stEvents.pfOnWarn;
  stWarn.pvUser = pstCap->stEvents.pvUser;
  if (NULL != stWarn.pfOnWarn)
  {
    (void)yw__audio_push_out_locked(pstCap, &stWarn);
  }
  dm_mutex_unlock(&pstCap->stCtrlLock);
  return;
}

static int yw__audio_enqueue_cmd(dm_io yw_audio_cap_t *pstCap, dm_in const yw__audio_cmd_st *pstCmd)
{
  dm_mutex_lock(&pstCap->stCtrlLock);
  if (0u != pstCap->u8Stop)
  {
    dm_mutex_unlock(&pstCap->stCtrlLock);
    return DM_INVALID;
  }
  if (pstCap->u32CmdCnt >= YW__AUDIO_CMD_Q_CAP)
  {
    dm_mutex_unlock(&pstCap->stCtrlLock);
    return DM_BUSY;
  }
  pstCap->astCmdQ[pstCap->u32CmdTail] = *pstCmd;
  pstCap->u32CmdTail = (pstCap->u32CmdTail + 1u) % YW__AUDIO_CMD_Q_CAP;
  pstCap->u32CmdCnt++;
  dm_cond_signal(&pstCap->stCtrlCond);
  dm_mutex_unlock(&pstCap->stCtrlLock);
  return DM_SUCCESS;
}

static int yw__audio_grow_buf(dm_io yw_pcm_buf_st *pstBuf, dm_in size_t uNeed)
{
  size_t uNewCap = 0u;
  int16 *pi16New = NULL;

  if (uNeed <= pstBuf->uSampleCap)
  {
    return DM_SUCCESS;
  }
  if (uNeed > YW_AUDIO_MAX_SAMPLES)
  {
    uNeed = YW_AUDIO_MAX_SAMPLES;
  }
  uNewCap = (0u == pstBuf->uSampleCap) ? YW__AUDIO_INIT_CAP : pstBuf->uSampleCap;
  while (uNewCap < uNeed)
  {
    if (uNewCap > (YW_AUDIO_MAX_SAMPLES / 2u))
    {
      uNewCap = YW_AUDIO_MAX_SAMPLES;
      break;
    }
    uNewCap *= 2u;
  }
  if (NULL == pstBuf->pi16Samples)
  {
    pi16New = (int16 *)dm_malloc_tag(uNewCap * sizeof(int16), YW_MEM_TAG_AUDIO);
  }
  else
  {
    pi16New = (int16 *)dm_realloc_tag(pstBuf->pi16Samples, uNewCap * sizeof(int16));
  }
  if (NULL == pi16New)
  {
    return DM_ALLOC;
  }
  pstBuf->pi16Samples = pi16New;
  pstBuf->uSampleCap = uNewCap;
  return DM_SUCCESS;
}

static void yw__audio_append_ring_locked(dm_io yw_pcm_buf_st *pstBuf,
                                         dm_in const int16 *pi16Samples, dm_in size_t uCopy)
{
  const int16 *pi16Src = pi16Samples;
  size_t uSrcCnt = uCopy;

  if ((NULL == pstBuf) || (NULL == pi16Src) || (0u == uSrcCnt))
  {
    return;
  }
  if (uSrcCnt >= YW_AUDIO_MAX_SAMPLES)
  {
    pi16Src += (uSrcCnt - YW_AUDIO_MAX_SAMPLES);
    uSrcCnt = YW_AUDIO_MAX_SAMPLES;
    pstBuf->uSampleCount = 0u;
  }
  else if ((pstBuf->uSampleCount + uSrcCnt) > YW_AUDIO_MAX_SAMPLES)
  {
    size_t uDrop = (pstBuf->uSampleCount + uSrcCnt) - YW_AUDIO_MAX_SAMPLES;
    size_t uKeep = pstBuf->uSampleCount - uDrop;
    if (uKeep > 0u)
    {
      memmove(pstBuf->pi16Samples, pstBuf->pi16Samples + uDrop, uKeep * sizeof(int16));
    }
    pstBuf->uSampleCount = uKeep;
  }
  if (DM_SUCCESS == yw__audio_grow_buf(pstBuf, pstBuf->uSampleCount + uSrcCnt))
  {
    memcpy(pstBuf->pi16Samples + pstBuf->uSampleCount, pi16Src, uSrcCnt * sizeof(int16));
    pstBuf->uSampleCount += uSrcCnt;
    pstBuf->u32DurationMs = (uint32)((pstBuf->uSampleCount * 1000u) / YW_AUDIO_SAMPLE_RATE);
  }
  return;
}

static void yw__audio_on_pcm_push(dm_in const int16 *pi16Samples, dm_in size_t uCount,
                                  dm_io void *pvSink)
{
  yw_audio_cap_t *pstCap = (yw_audio_cap_t *)pvSink;
  uint64 u64LeftTotal = 0u;
  size_t uCopy = 0u;
  uint8 u8TriggerWarn = 0u;
  uint8 u8TriggerMax = 0u;
  uint64 u64UtterID = 0u;

  if ((NULL == pstCap) || (NULL == pi16Samples) || (0u == uCount))
  {
    return;
  }
  dm_mutex_lock(&pstCap->stPcmLock);
  if ((0u == pstCap->u8AcceptingPcm) || (NULL == pstCap->pstActiveBuf))
  {
    dm_mutex_unlock(&pstCap->stPcmLock);
    return;
  }
  u64LeftTotal = (pstCap->u64TotalSamples < YW_AUDIO_MAX_TOTAL_SAMPLES)
                     ? (YW_AUDIO_MAX_TOTAL_SAMPLES - pstCap->u64TotalSamples)
                     : 0u;
  uCopy = ((uint64)uCount < u64LeftTotal) ? uCount : (size_t)u64LeftTotal;
  if (uCopy > 0u)
  {
    uint8 u8Lvl = 0u;
    yw__audio_append_ring_locked(pstCap->pstActiveBuf, pi16Samples, uCopy);
    u8Lvl = yw__audio_calc_level(pi16Samples, uCopy);
    pstCap->u8Level0_100 = u8Lvl;
    if (u8Lvl > pstCap->u8UtterPeakLevel)
    {
      pstCap->u8UtterPeakLevel = u8Lvl;
    }
    pstCap->u64TotalSamples += (uint64)uCopy;
  }
  u64UtterID = pstCap->pstActiveBuf->u64UtterID;
  if ((pstCap->u64TotalSamples >= YW_AUDIO_WARN_SAMPLES) && (0u == pstCap->u8WarnSent))
  {
    pstCap->u8WarnSent = 1u;
    u8TriggerWarn = 1u;
  }
  if ((pstCap->u64TotalSamples >= YW_AUDIO_MAX_TOTAL_SAMPLES) && (0u == pstCap->u8MaxReached))
  {
    pstCap->u8MaxReached = 1u;
    pstCap->u8AcceptingPcm = 0u;
    u8TriggerMax = 1u;
  }
  dm_mutex_unlock(&pstCap->stPcmLock);

  if (0u != u8TriggerWarn)
  {
    yw__audio_emit_warn(pstCap, u64UtterID, YW_ERR_VOICE_TIME_WARN);
  }
  if (0u != u8TriggerMax)
  {
    yw__audio_cmd_st stAuto;
    memset(&stAuto, 0, sizeof(stAuto));
    stAuto.eKind = YW__AUDIO_CMD_AUTO_STOP;
    stAuto.u64UtterID = u64UtterID;
    (void)yw__audio_enqueue_cmd(pstCap, &stAuto);
  }
  return;
}

static void yw__audio_close_standby_dev(dm_io yw_audio_cap_t *pstCap)
{
  void *pvDev = NULL;
  void (*pfClose)(dm_io void *pvDev) = NULL;

  if ((NULL == pstCap) || (NULL == pstCap->pvStandbyDev))
  {
    return;
  }
  pvDev = pstCap->pvStandbyDev;
  pfClose = pstCap->pfStandbyClose;
  pstCap->pvStandbyDev = NULL;
  pstCap->pfStandbyClose = NULL;
  pstCap->pfStandbyIsRunning = NULL;
  pstCap->u64StandbyEnteredNs = 0u;
  pstCap->u8StandbyKeepRunning = 0u;
  if (NULL != pfClose)
  {
    pfClose(pvDev);
  }
  return;
}

static yw_pcm_buf_st *yw__audio_close_active_dev(dm_io yw_audio_cap_t *pstCap, dm_in uint8 u8ForceClose)
{
  yw_pcm_buf_st *pstBuf = NULL;
  yw_audio_backend_st stBe;
  uint32 u32StandbyMs = 0u;
  uint32 u32SlowStandbyMs = 0u;
  uint32 u32CurEpoch = 0u;
  uint8 u8Dirty = 0u;
  uint8 u8WasSlow = 0u;

  dm_mutex_lock(&pstCap->stPcmLock);
  pstCap->u8AcceptingPcm = 0u;
  pstCap->u8Level0_100 = 0u;
  pstCap->u8UtterPeakLevel = 0u;
  dm_mutex_unlock(&pstCap->stPcmLock);

  if (NULL != pstCap->pvActiveDev)
  {
    void *pvDev = pstCap->pvActiveDev;
    uint32 u32ActiveEpoch = pstCap->u32ActiveDevEpoch;
    uint8 u8Force = u8ForceClose;
    pstCap->pvActiveDev = NULL;
    u8WasSlow = pstCap->u8ActiveSlowStart;
    pstCap->u8ActiveSlowStart = 0u;
    if (0u != pstCap->u8ActiveFallbackDefault)
    {
      u8Force = 1u;
      pstCap->u8ActiveFallbackDefault = 0u;
    }
    pstCap->u32ActiveDevEpoch = 0u;
    dm_mutex_lock(&pstCap->stCtrlLock);
    stBe = pstCap->stBackend;
    u32StandbyMs = pstCap->u32StandbyMs;
    u32SlowStandbyMs = pstCap->u32SlowStandbyMs;
    u32CurEpoch = pstCap->u32DevEpoch;
    u8Dirty = pstCap->u8StandbyDirty;
    dm_mutex_unlock(&pstCap->stCtrlLock);

    /* YW-064: 若热切失败等导致活跃设备代次落后于当前首选麦代次，强制释放旧麦禁止入 standby */
    if (u32ActiveEpoch != u32CurEpoch)
    {
      u8Force = 1u;
    }

    /* YW-033: 慢启设备(pfStart>150ms)跳过 stop 不断流静默保活 120s，下次 0ms 瞬开 */
    if ((0u == u8Force) && (0u == u8Dirty) && (0u != u8WasSlow) && (u32SlowStandbyMs > 0u) &&
        (NULL != stBe.pfStopStandby))
    {
      yw__audio_close_standby_dev(pstCap);
      pstCap->pvStandbyDev = pvDev;
      pstCap->pfStandbyClose = stBe.pfStopClose;
      pstCap->pfStandbyIsRunning = stBe.pfIsRunning;
      pstCap->u8StandbyKeepRunning = 1u;
      pstCap->u32StandbyEpoch = u32CurEpoch;
      pstCap->u64StandbyEnteredNs = dm_hrtime();
    }
    else if ((0u == u8Force) && (0u == u8Dirty) && (u32StandbyMs > 0u) &&
             (NULL != stBe.pfStopStandby) && (DM_SUCCESS == stBe.pfStopStandby(pvDev)))
    {
      yw__audio_close_standby_dev(pstCap);
      pstCap->pvStandbyDev = pvDev;
      pstCap->pfStandbyClose = stBe.pfStopClose;
      pstCap->pfStandbyIsRunning = stBe.pfIsRunning;
      pstCap->u8StandbyKeepRunning = 0u;
      pstCap->u32StandbyEpoch = u32CurEpoch;
      pstCap->u64StandbyEnteredNs = dm_hrtime();
    }
    else if (NULL != stBe.pfStopClose)
    {
      stBe.pfStopClose(pvDev);
    }
  }

  dm_mutex_lock(&pstCap->stPcmLock);
  pstBuf = pstCap->pstActiveBuf;
  pstCap->pstActiveBuf = NULL;
  pstCap->u64TotalSamples = 0u;
  pstCap->u8WarnSent = 0u;
  pstCap->u8MaxReached = 0u;
  dm_mutex_unlock(&pstCap->stPcmLock);
  return pstBuf;
}

static void yw__audio_emit_done(dm_io yw_audio_cap_t *pstCap, dm_in uint64 u64UtterID,
                                dm_in int iErr, dm_io yw_pcm_buf_st *pstBuf,
                                dm_in yw_audio_done_cb pfOnDone, dm_io void *pvUser);

static void yw__audio_arm_active_buf(dm_io yw_audio_cap_t *pstCap, dm_io yw_pcm_buf_st *pstNew)
{
  dm_mutex_lock(&pstCap->stPcmLock);
  pstCap->pstActiveBuf = pstNew;
  pstCap->u64TotalSamples = 0u;
  pstCap->u8AcceptingPcm = 1u;
  pstCap->u8Level0_100 = 0u;
  pstCap->u8UtterPeakLevel = 0u;
  pstCap->u8WarnSent = 0u;
  pstCap->u8MaxReached = 0u;
  dm_mutex_unlock(&pstCap->stPcmLock);
  return;
}

static void yw__audio_handle_start(dm_io yw_audio_cap_t *pstCap, dm_in uint64 u64UtterID)
{
  yw_pcm_buf_st *pstOld = NULL;
  yw_pcm_buf_st *pstNew = NULL;
  yw_audio_backend_st stBe;
  void *pvDev = NULL;
  uint32 u32CurEpoch = 0u;
  uint32 u32SlowThreshMs = 0u;
  uint8 u8Dirty = 0u;
  uint8 u8SlowDetected = 0u;
  int bCanReuse = 0;
  int iRc = DM_SUCCESS;

  pstOld = yw__audio_close_active_dev(pstCap, 1u);
  yw_pcm_buf_free(pstOld);
  if (NULL != pstCap->pstAutoStoppedBuf)
  {
    yw_pcm_buf_free(pstCap->pstAutoStoppedBuf);
    pstCap->pstAutoStoppedBuf = NULL;
    pstCap->u64AutoStoppedUtterID = 0u;
  }

  pstNew = yw_pcm_buf_alloc(u64UtterID, YW__AUDIO_INIT_CAP);
  if (NULL == pstNew)
  {
    pstCap->u64ActiveUtterID = u64UtterID;
    pstCap->iOpenErr = DM_ALLOC;
    return;
  }
  dm_mutex_lock(&pstCap->stCtrlLock);
  stBe = pstCap->stBackend;
  u32CurEpoch = pstCap->u32DevEpoch;
  u32SlowThreshMs = pstCap->u32SlowThreshMs;
  u8Dirty = pstCap->u8StandbyDirty;
  pstCap->u8StandbyDirty = 0u;
  dm_mutex_unlock(&pstCap->stCtrlLock);

  bCanReuse = ((NULL != pstCap->pvStandbyDev) && (NULL != stBe.pfStopStandby) && (0u == u8Dirty) &&
               (pstCap->u32StandbyEpoch == u32CurEpoch) &&
               (pstCap->pfStandbyClose == stBe.pfStopClose))
                  ? 1
                  : 0;

  if ((0 != bCanReuse) && (0u != pstCap->u8StandbyKeepRunning))
  {
    /* YW-033: 慢启设备不断流保活命中 -> 健康检查通过后跳过 pfOpen 与 pfStart，0ms 瞬开 */
    bool_t bRunning = (NULL != pstCap->pfStandbyIsRunning)
                          ? pstCap->pfStandbyIsRunning(pstCap->pvStandbyDev)
                          : DM_TRUE;
    if (DM_TRUE == bRunning)
    {
      pvDev = pstCap->pvStandbyDev;
      pstCap->pvStandbyDev = NULL;
      pstCap->pfStandbyClose = NULL;
      pstCap->pfStandbyIsRunning = NULL;
      pstCap->u64StandbyEnteredNs = 0u;
      pstCap->u8StandbyKeepRunning = 0u;
      u8SlowDetected = 1u;
      yw__audio_arm_active_buf(pstCap, pstNew);
    }
    else
    {
      yw__audio_close_standby_dev(pstCap);
      yw__audio_arm_active_buf(pstCap, pstNew);
    }
  }
  else if (0 != bCanReuse)
  {
    /* 快启设备 15s 热待命命中 -> 跳过 pfOpen 直接 pfStart（~15ms 首包） */
    void *pvWarm = pstCap->pvStandbyDev;
    void (*pfWarmClose)(dm_io void *pvDev) = pstCap->pfStandbyClose;
    uint64 u64StartT0 = 0u;
    uint64 u64StartMs = 0u;
    pstCap->pvStandbyDev = NULL;
    pstCap->pfStandbyClose = NULL;
    pstCap->pfStandbyIsRunning = NULL;
    pstCap->u64StandbyEnteredNs = 0u;
    pstCap->u8StandbyKeepRunning = 0u;
    yw__audio_arm_active_buf(pstCap, pstNew);
    u64StartT0 = dm_hrtime();
    iRc = stBe.pfStart(pvWarm);
    u64StartMs = (dm_hrtime() - u64StartT0) / 1000000ULL;
    if (DM_SUCCESS == iRc)
    {
      pvDev = pvWarm;
      u8SlowDetected = ((u32SlowThreshMs > 0u) && (u64StartMs > (uint64)u32SlowThreshMs)) ? 1u : 0u;
    }
    else if (NULL != pfWarmClose)
    {
      /* 热待命期间设备被拔出或句柄失效 -> 释放旧句柄并自动回退冷开麦 */
      pfWarmClose(pvWarm);
    }
  }
  else
  {
    /* 先释放旧待命设备再开启新缓冲，防止换麦时旧麦残留帧串入新句 */
    yw__audio_close_standby_dev(pstCap);
    yw__audio_arm_active_buf(pstCap, pstNew);
  }

  pstCap->u8OpenFellBackDefault = 0u;
  pstCap->u8OpenStrictPreferred = 0u;
  if (NULL == pvDev)
  {
    iRc = stBe.pfOpen(YW_AUDIO_SAMPLE_RATE, yw__audio_on_pcm_push, pstCap, stBe.pvBackendCtx,
                      &pvDev);
    if (DM_SUCCESS == iRc)
    {
      uint64 u64StartT0 = dm_hrtime();
      uint64 u64StartMs = 0u;
      iRc = stBe.pfStart(pvDev);
      u64StartMs = (dm_hrtime() - u64StartT0) / 1000000ULL;
      if (DM_SUCCESS != iRc)
      {
        stBe.pfStopClose(pvDev);
        pvDev = NULL;
      }
      else
      {
        u8SlowDetected =
            ((u32SlowThreshMs > 0u) && (u64StartMs > (uint64)u32SlowThreshMs)) ? 1u : 0u;
        if (0u != u8SlowDetected)
        {
          DM_LOG_INFO("slow-start audio device detected (%llu ms > %u ms): using keep-running standby",
                      (unsigned long long)u64StartMs, (unsigned)u32SlowThreshMs);
        }
      }
    }
  }
  if (DM_SUCCESS != iRc)
  {
    yw_audio_events_st stEv;

    pstCap->u8OpenFellBackDefault = 0u;
    dm_mutex_lock(&pstCap->stPcmLock);
    pstCap->u8AcceptingPcm = 0u;
    pstNew = pstCap->pstActiveBuf;
    pstCap->pstActiveBuf = NULL;
    dm_mutex_unlock(&pstCap->stPcmLock);
    yw_pcm_buf_free(pstNew);
    pstCap->pvActiveDev = NULL;
    pstCap->u32ActiveDevEpoch = 0u;

    dm_mutex_lock(&pstCap->stCtrlLock);
    stEv = pstCap->stEvents;
    dm_mutex_unlock(&pstCap->stCtrlLock);

    if (NULL != stEv.pfOnAutoStop)
    {
      /* 打开/启动音频失败时立即主动回传失败，避免语音管线永久卡在 REC 返回 DM_BUSY */
      pstCap->u64ActiveUtterID = 0u;
      pstCap->iOpenErr = DM_SUCCESS;
      yw__audio_emit_done(pstCap, u64UtterID, iRc, NULL, stEv.pfOnAutoStop, stEv.pvUser);
    }
    else
    {
      pstCap->u64ActiveUtterID = u64UtterID;
      pstCap->iOpenErr = iRc;
    }
    return;
  }
  pstCap->pvActiveDev = pvDev;
  pstCap->u8ActiveSlowStart = u8SlowDetected;
  pstCap->u8ActiveFallbackDefault = pstCap->u8OpenFellBackDefault;
  pstCap->u8OpenFellBackDefault = 0u;
  pstCap->u32ActiveDevEpoch = u32CurEpoch;
  pstCap->u64ActiveUtterID = u64UtterID;
  pstCap->iOpenErr = DM_SUCCESS;
  if (0u != pstCap->u8ActiveFallbackDefault)
  {
    yw__audio_emit_warn(pstCap, u64UtterID, YW_ERR_MIC_BUSY);
  }
  return;
}

static void yw__audio_handle_switch_dev(dm_io yw_audio_cap_t *pstCap, dm_in uint64 u64UtterID)
{
  yw_audio_backend_st stBe;
  char acPref[YW_AUDIO_DEV_NAME_CAP];
  uint32 u32CurEpoch = 0u;
  uint32 u32SlowThreshMs = 0u;
  void *pvNewDev = NULL;
  void *pvOldDev = NULL;
  uint8 u8SlowDetected = 0u;
  int iRc = DM_SUCCESS;

  yw__audio_close_standby_dev(pstCap);

  acPref[0] = '\0';
  dm_mutex_lock(&pstCap->stCtrlLock);
  stBe = pstCap->stBackend;
  yw_str_copy(acPref, sizeof(acPref), pstCap->acPreferredDev);
  u32CurEpoch = pstCap->u32DevEpoch;
  u32SlowThreshMs = pstCap->u32SlowThreshMs;
  pstCap->u8StandbyDirty = 0u;
  dm_mutex_unlock(&pstCap->stCtrlLock);

  if ((0u == pstCap->u64ActiveUtterID) || (NULL == pstCap->pvActiveDev))
  {
    return;
  }
  if ((0u != u64UtterID) && (pstCap->u64ActiveUtterID != u64UtterID))
  {
    return;
  }
  if (pstCap->u32ActiveDevEpoch == u32CurEpoch)
  {
    return;
  }

  /* YW-064: 录音中途安全热切：先开并启新麦，成功后再平滑替换并关闭旧麦；失败则保留原麦继续录 */
  pstCap->u8OpenFellBackDefault = 0u;
  pstCap->u8OpenStrictPreferred = ('\0' != acPref[0]) ? 1u : 0u;
  iRc = stBe.pfOpen(YW_AUDIO_SAMPLE_RATE, yw__audio_on_pcm_push, pstCap, stBe.pvBackendCtx,
                    &pvNewDev);
  pstCap->u8OpenStrictPreferred = 0u;
  if (DM_SUCCESS == iRc)
  {
    uint64 u64StartT0 = dm_hrtime();
    uint64 u64StartMs = 0u;
    iRc = stBe.pfStart(pvNewDev);
    u64StartMs = (dm_hrtime() - u64StartT0) / 1000000ULL;
    if (DM_SUCCESS != iRc)
    {
      if (NULL != stBe.pfStopClose)
      {
        stBe.pfStopClose(pvNewDev);
      }
      pvNewDev = NULL;
    }
    else
    {
      u8SlowDetected = ((u32SlowThreshMs > 0u) && (u64StartMs > (uint64)u32SlowThreshMs)) ? 1u : 0u;
    }
  }
  if ((DM_SUCCESS == iRc) && (NULL != pvNewDev))
  {
    pvOldDev = pstCap->pvActiveDev;
    pstCap->pvActiveDev = pvNewDev;
    pstCap->u8ActiveSlowStart = u8SlowDetected;
    pstCap->u8ActiveFallbackDefault = 0u;
    pstCap->u32ActiveDevEpoch = u32CurEpoch;
    if ((NULL != pvOldDev) && (NULL != stBe.pfStopClose))
    {
      stBe.pfStopClose(pvOldDev);
    }
    DM_LOG_INFO("live hot-switched audio capture device to '%s'",
                ('\0' != acPref[0]) ? acPref : "system default");
    return;
  }

  DM_LOG_WARN("live hot-switch to mic '%s' failed (err=%d); keeping current active mic",
              ('\0' != acPref[0]) ? acPref : "system default", iRc);
  if ('\0' != acPref[0])
  {
    yw__audio_emit_warn(pstCap, pstCap->u64ActiveUtterID, YW_ERR_MIC_BUSY);
  }
  return;
}

static void yw__audio_emit_done(dm_io yw_audio_cap_t *pstCap, dm_in uint64 u64UtterID,
                                dm_in int iErr, dm_io yw_pcm_buf_st *pstBuf,
                                dm_in yw_audio_done_cb pfOnDone, dm_io void *pvUser)
{
  yw__audio_out_st stOut;
  int iRc = DM_SUCCESS;

  if (NULL == pfOnDone)
  {
    yw_pcm_buf_free(pstBuf);
    return;
  }
  memset(&stOut, 0, sizeof(stOut));
  stOut.eKind = YW__AUDIO_OUT_DONE;
  stOut.u64UtterID = u64UtterID;
  stOut.iCode = iErr;
  stOut.pstOwnedBuf = pstBuf;
  stOut.pfOnDone = pfOnDone;
  stOut.pvUser = pvUser;

  dm_mutex_lock(&pstCap->stCtrlLock);
  if ((0u != pstCap->u8ActiveDetached) && (pstCap->pvActiveUser == pvUser))
  {
    dm_mutex_unlock(&pstCap->stCtrlLock);
    yw_pcm_buf_free(pstBuf);
    return;
  }
  iRc = yw__audio_push_out_locked(pstCap, &stOut);
  dm_mutex_unlock(&pstCap->stCtrlLock);
  if (DM_SUCCESS != iRc)
  {
    yw_pcm_buf_free(pstBuf);
  }
  return;
}

static void yw__audio_handle_cmd(dm_io yw_audio_cap_t *pstCap, dm_in const yw__audio_cmd_st *pstCmd)
{
  yw_pcm_buf_st *pstBuf = NULL;

  switch (pstCmd->eKind)
  {
  case YW__AUDIO_CMD_START:
    yw__audio_handle_start(pstCap, pstCmd->u64UtterID);
    return;

  case YW__AUDIO_CMD_STOP:
    if ((NULL != pstCap->pstAutoStoppedBuf) &&
        (pstCap->u64AutoStoppedUtterID == pstCmd->u64UtterID))
    {
      pstBuf = pstCap->pstAutoStoppedBuf;
      pstCap->pstAutoStoppedBuf = NULL;
      pstCap->u64AutoStoppedUtterID = 0u;
      yw__audio_emit_done(pstCap, pstCmd->u64UtterID, DM_SUCCESS, pstBuf, pstCmd->pfOnDone,
                          pstCmd->pvUser);
      return;
    }
    if (pstCap->u64ActiveUtterID != pstCmd->u64UtterID)
    {
      yw__audio_emit_done(pstCap, pstCmd->u64UtterID, DM_NOT_FOUND, NULL, pstCmd->pfOnDone,
                          pstCmd->pvUser);
      return;
    }
    pstBuf = yw__audio_close_active_dev(pstCap, (DM_SUCCESS != pstCap->iOpenErr) ? 1u : 0u);
    pstCap->u64ActiveUtterID = 0u;
    if (DM_SUCCESS != pstCap->iOpenErr)
    {
      int iErr = pstCap->iOpenErr;
      pstCap->iOpenErr = DM_SUCCESS;
      yw_pcm_buf_free(pstBuf);
      yw__audio_emit_done(pstCap, pstCmd->u64UtterID, iErr, NULL, pstCmd->pfOnDone, pstCmd->pvUser);
      return;
    }
    yw__audio_emit_done(pstCap, pstCmd->u64UtterID, DM_SUCCESS, pstBuf, pstCmd->pfOnDone,
                        pstCmd->pvUser);
    return;

  case YW__AUDIO_CMD_CANCEL:
    if ((0u != pstCap->u64ActiveUtterID) &&
        ((0u == pstCmd->u64UtterID) || (pstCap->u64ActiveUtterID == pstCmd->u64UtterID)))
    {
      pstBuf = yw__audio_close_active_dev(pstCap, (DM_SUCCESS != pstCap->iOpenErr) ? 1u : 0u);
      yw_pcm_buf_free(pstBuf);
      pstCap->u64ActiveUtterID = 0u;
      pstCap->iOpenErr = DM_SUCCESS;
    }
    if ((NULL != pstCap->pstAutoStoppedBuf) &&
        ((0u == pstCmd->u64UtterID) || (pstCap->u64AutoStoppedUtterID == pstCmd->u64UtterID)))
    {
      yw_pcm_buf_free(pstCap->pstAutoStoppedBuf);
      pstCap->pstAutoStoppedBuf = NULL;
      pstCap->u64AutoStoppedUtterID = 0u;
    }
    return;

  case YW__AUDIO_CMD_AUTO_STOP:
    if (pstCap->u64ActiveUtterID != pstCmd->u64UtterID)
    {
      return;
    }
    pstBuf = yw__audio_close_active_dev(pstCap, 0u);
    pstCap->u64ActiveUtterID = 0u;
    {
      yw_audio_done_cb pfAuto = NULL;
      void *pvUser = NULL;
      dm_mutex_lock(&pstCap->stCtrlLock);
      pfAuto = pstCap->stEvents.pfOnAutoStop;
      pvUser = pstCap->stEvents.pvUser;
      dm_mutex_unlock(&pstCap->stCtrlLock);
      if (NULL != pfAuto)
      {
        yw__audio_emit_done(pstCap, pstCmd->u64UtterID, DM_SUCCESS, pstBuf, pfAuto, pvUser);
      }
      else
      {
        pstCap->pstAutoStoppedBuf = pstBuf;
        pstCap->u64AutoStoppedUtterID = pstCmd->u64UtterID;
      }
    }
    return;

  case YW__AUDIO_CMD_SWITCH_DEV:
    yw__audio_handle_switch_dev(pstCap, pstCmd->u64UtterID);
    return;

  default:
    return;
  }
}

static void yw__audio_worker_entry(dm_io void *pvArg)
{
  yw_audio_cap_t *pstCap = (yw_audio_cap_t *)pvArg;

  for (;;)
  {
    yw__audio_cmd_st stCmd;
    uint8 u8StopNow = 0u;
    uint8 u8CloseStandby = 0u;

    dm_mutex_lock(&pstCap->stCtrlLock);
    while ((0u == pstCap->u32CmdCnt) && (0u == pstCap->u8Stop))
    {
      if (NULL != pstCap->pvStandbyDev)
      {
        uint32 u32WaitMs =
            (0u != pstCap->u8StandbyKeepRunning) ? pstCap->u32SlowStandbyMs : pstCap->u32StandbyMs;
        uint64 u64NowNs = dm_hrtime();
        uint64 u64DeadlineNs = pstCap->u64StandbyEnteredNs + (uint64)u32WaitMs * 1000000ULL;
        if ((0u != pstCap->u8StandbyDirty) || (0u == u32WaitMs) || (u64NowNs >= u64DeadlineNs))
        {
          u8CloseStandby = 1u;
          pstCap->u8StandbyDirty = 0u;
          break;
        }
        (void)dm_cond_timedwait(&pstCap->stCtrlCond, &pstCap->stCtrlLock,
                                u64DeadlineNs - u64NowNs);
      }
      else
      {
        dm_cond_wait(&pstCap->stCtrlCond, &pstCap->stCtrlLock);
      }
    }
    if (0u != u8CloseStandby)
    {
      dm_mutex_unlock(&pstCap->stCtrlLock);
      yw__audio_close_standby_dev(pstCap);
      continue;
    }
    if ((0u != pstCap->u8Stop) && (0u == pstCap->u32CmdCnt))
    {
      dm_mutex_unlock(&pstCap->stCtrlLock);
      break;
    }
    stCmd = pstCap->astCmdQ[pstCap->u32CmdHead];
    pstCap->u32CmdHead = (pstCap->u32CmdHead + 1u) % YW__AUDIO_CMD_Q_CAP;
    pstCap->u32CmdCnt--;
    u8StopNow = pstCap->u8Stop;
    pstCap->pvActiveUser = stCmd.pvUser;
    pstCap->u8ActiveDetached = 0u;
    dm_mutex_unlock(&pstCap->stCtrlLock);

    if (0u == u8StopNow)
    {
      yw__audio_handle_cmd(pstCap, &stCmd);
    }
    dm_mutex_lock(&pstCap->stCtrlLock);
    pstCap->pvActiveUser = NULL;
    pstCap->u8ActiveDetached = 0u;
    dm_mutex_unlock(&pstCap->stCtrlLock);
  }
  yw_pcm_buf_free(yw__audio_close_active_dev(pstCap, 1u));
  yw__audio_close_standby_dev(pstCap);
#if defined(YW_HAVE_MINIAUDIO)
  if (0u != pstCap->u8HasMaCtx)
  {
    (void)ma_context_uninit(&pstCap->stMaCtx);
    pstCap->u8HasMaCtx = 0u;
  }
#endif
  if (NULL != pstCap->pstAutoStoppedBuf)
  {
    yw_pcm_buf_free(pstCap->pstAutoStoppedBuf);
    pstCap->pstAutoStoppedBuf = NULL;
  }
  return;
}

static void yw__audio_drain_outq(dm_io yw_audio_cap_t *pstCap, dm_in bool_t bDiscard)
{
  for (;;)
  {
    yw__audio_out_st stOut;

    dm_mutex_lock(&pstCap->stCtrlLock);
    if (0u == pstCap->u32OutCnt)
    {
      dm_mutex_unlock(&pstCap->stCtrlLock);
      break;
    }
    stOut = pstCap->astOutQ[pstCap->u32OutHead];
    pstCap->u32OutHead = (pstCap->u32OutHead + 1u) % YW__AUDIO_OUT_Q_CAP;
    pstCap->u32OutCnt--;
    dm_mutex_unlock(&pstCap->stCtrlLock);

    if (DM_TRUE == bDiscard)
    {
      yw_pcm_buf_free(stOut.pstOwnedBuf);
      continue;
    }
    if (YW__AUDIO_OUT_DONE == stOut.eKind)
    {
      if (NULL != stOut.pfOnDone)
      {
        stOut.pfOnDone(stOut.iCode, stOut.pstOwnedBuf, stOut.pvUser);
      }
      else
      {
        yw_pcm_buf_free(stOut.pstOwnedBuf);
      }
    }
    else if ((YW__AUDIO_OUT_WARN == stOut.eKind) && (NULL != stOut.pfOnWarn))
    {
      stOut.pfOnWarn(stOut.u64UtterID, stOut.iCode, stOut.pvUser);
    }
  }
  return;
}

static void yw__audio_on_done_async(dm_io dm_async_st *pstAsync)
{
  yw_audio_cap_t *pstCap = (yw_audio_cap_t *)pstAsync->data;

  if (NULL == pstCap)
  {
    return;
  }
  yw__audio_drain_outq(pstCap, DM_FALSE);
  return;
}

int yw_audio_cap_create(dm_out yw_audio_cap_t **ppstOut)
{
  yw_audio_cap_t *pstCap = NULL;
  int iRc = DM_SUCCESS;

  if (NULL == ppstOut)
  {
    return DM_INVALID;
  }
  *ppstOut = NULL;
  pstCap = (yw_audio_cap_t *)dm_calloc_tag(1u, sizeof(*pstCap), YW_MEM_TAG_AUDIO);
  if (NULL == pstCap)
  {
    return DM_ALLOC;
  }
  pstCap->stBackend.pfOpen = yw__audio_default_open;
  pstCap->stBackend.pfStart = yw__audio_default_start;
  pstCap->stBackend.pfStopClose = yw__audio_default_stop_close;
  pstCap->stBackend.pfStopStandby = yw__audio_default_stop_standby;
  pstCap->stBackend.pfIsRunning = yw__audio_default_is_running;
  pstCap->stBackend.pvBackendCtx = pstCap;
  pstCap->u32StandbyMs = YW__AUDIO_STANDBY_MS;
  pstCap->u32SlowThreshMs = YW__AUDIO_SLOW_START_MS;
  pstCap->u32SlowStandbyMs = YW__AUDIO_SLOW_STANDBY_MS;

  if (0 != dm_mutex_init(&pstCap->stCtrlLock))
  {
    iRc = DM_ALLOC;
    goto cleanup;
  }
  pstCap->u8CtrlLockInited = 1u;
  if (0 != dm_cond_init(&pstCap->stCtrlCond))
  {
    iRc = DM_ALLOC;
    goto cleanup;
  }
  pstCap->u8CtrlCondInited = 1u;
  if (0 != dm_mutex_init(&pstCap->stPcmLock))
  {
    iRc = DM_ALLOC;
    goto cleanup;
  }
  pstCap->u8PcmLockInited = 1u;

  pstCap->pstDoneAsync = (dm_async_st *)dm_malloc_tag(sizeof(dm_async_st), YW_MEM_TAG_AUDIO);
  if (NULL == pstCap->pstDoneAsync)
  {
    iRc = DM_ALLOC;
    goto cleanup;
  }
  if (0 != dm_async_init(dm_default_loop(), pstCap->pstDoneAsync, yw__audio_on_done_async))
  {
    dm_free_tag(pstCap->pstDoneAsync);
    pstCap->pstDoneAsync = NULL;
    iRc = DM_FAILD;
    goto cleanup;
  }
  pstCap->pstDoneAsync->data = pstCap;

  if (0 != dm_thread_create(&pstCap->stWorker, yw__audio_worker_entry, pstCap))
  {
    iRc = DM_FAILD;
    goto cleanup;
  }
  pstCap->u8ThreadStarted = 1u;
  *ppstOut = pstCap;
  return DM_SUCCESS;

cleanup:
  yw_audio_cap_destroy(pstCap);
  return iRc;
}

void yw_audio_cap_destroy(dm_io yw_audio_cap_t *pstCap)
{
  dm_async_st *pstAsync = NULL;

  if (NULL == pstCap)
  {
    return;
  }
  if (0u != pstCap->u8ThreadStarted)
  {
    dm_mutex_lock(&pstCap->stCtrlLock);
    pstCap->u8Stop = 1u;
    dm_cond_broadcast(&pstCap->stCtrlCond);
    dm_mutex_unlock(&pstCap->stCtrlLock);
    (void)dm_thread_join(&pstCap->stWorker);
    pstCap->u8ThreadStarted = 0u;
  }
  yw__audio_drain_outq(pstCap, DM_TRUE);
  if (NULL != pstCap->pstDoneAsync)
  {
    pstAsync = pstCap->pstDoneAsync;
    pstCap->pstDoneAsync = NULL;
    pstAsync->data = NULL;
    if (!dm_is_closing((dm_handle_st *)pstAsync))
    {
      dm_close((dm_handle_st *)pstAsync, yw__audio_on_async_close);
    }
  }
  if (0u != pstCap->u8PcmLockInited)
  {
    dm_mutex_destroy(&pstCap->stPcmLock);
    pstCap->u8PcmLockInited = 0u;
  }
  if (0u != pstCap->u8CtrlCondInited)
  {
    dm_cond_destroy(&pstCap->stCtrlCond);
    pstCap->u8CtrlCondInited = 0u;
  }
  if (0u != pstCap->u8CtrlLockInited)
  {
    dm_mutex_destroy(&pstCap->stCtrlLock);
    pstCap->u8CtrlLockInited = 0u;
  }
  dm_free_tag(pstCap);
  return;
}

int yw_audio_cap_set_backend(dm_io yw_audio_cap_t *pstCap,
                             dm_in const yw_audio_backend_st *pstBackend)
{
  if (NULL == pstCap)
  {
    return DM_INVALID;
  }
  if ((NULL != pstBackend) && ((NULL == pstBackend->pfOpen) || (NULL == pstBackend->pfStart) ||
                               (NULL == pstBackend->pfStopClose)))
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstCap->stCtrlLock);
  dm_mutex_lock(&pstCap->stPcmLock);
  if ((pstCap->u32CmdCnt > 0u) || (NULL != pstCap->pstActiveBuf))
  {
    dm_mutex_unlock(&pstCap->stPcmLock);
    dm_mutex_unlock(&pstCap->stCtrlLock);
    return DM_BUSY;
  }
  dm_mutex_unlock(&pstCap->stPcmLock);
  if (NULL == pstBackend)
  {
    pstCap->stBackend.pfOpen = yw__audio_default_open;
    pstCap->stBackend.pfStart = yw__audio_default_start;
    pstCap->stBackend.pfStopClose = yw__audio_default_stop_close;
    pstCap->stBackend.pfStopStandby = yw__audio_default_stop_standby;
    pstCap->stBackend.pfIsRunning = yw__audio_default_is_running;
    pstCap->stBackend.pvBackendCtx = pstCap;
  }
  else
  {
    pstCap->stBackend = *pstBackend;
  }
  pstCap->u32DevEpoch++;
  pstCap->u8StandbyDirty = 1u;
  dm_cond_signal(&pstCap->stCtrlCond);
  dm_mutex_unlock(&pstCap->stCtrlLock);
  return DM_SUCCESS;
}

int yw_audio_cap_set_standby_ms(dm_io yw_audio_cap_t *pstCap, dm_in uint32 u32StandbyMs)
{
  if (NULL == pstCap)
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstCap->stCtrlLock);
  pstCap->u32StandbyMs = u32StandbyMs;
  if (0u == u32StandbyMs)
  {
    pstCap->u8StandbyDirty = 1u;
  }
  dm_cond_signal(&pstCap->stCtrlCond);
  dm_mutex_unlock(&pstCap->stCtrlLock);
  return DM_SUCCESS;
}

int yw_audio_cap_set_slow_standby_opt(dm_io yw_audio_cap_t *pstCap, dm_in uint32 u32SlowThreshMs,
                                      dm_in uint32 u32SlowStandbyMs)
{
  if (NULL == pstCap)
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstCap->stCtrlLock);
  pstCap->u32SlowThreshMs = u32SlowThreshMs;
  pstCap->u32SlowStandbyMs = u32SlowStandbyMs;
  if (0u == u32SlowStandbyMs)
  {
    pstCap->u8StandbyDirty = 1u;
  }
  dm_cond_signal(&pstCap->stCtrlCond);
  dm_mutex_unlock(&pstCap->stCtrlLock);
  return DM_SUCCESS;
}

int yw_audio_cap_list_devices(dm_out yw_audio_dev_info_st *pastOut, dm_in uint32 u32Cap,
                              dm_out uint32 *pu32CountOut)
{
  if (NULL == pu32CountOut)
  {
    return DM_INVALID;
  }
  *pu32CountOut = 0u;
  if ((u32Cap > 0u) && (NULL == pastOut))
  {
    return DM_INVALID;
  }
#if defined(YW_HAVE_MINIAUDIO)
  {
    ma_context stCtx;
    ma_device_info *pstCapDevs = NULL;
    ma_uint32 u32CapCnt = 0u;
    uint32 u32Lim = 0u;
    uint32 u32I = 0u;

    if (MA_SUCCESS != ma_context_init(NULL, 0u, NULL, &stCtx))
    {
      return DM_IO;
    }
    if (MA_SUCCESS != ma_context_get_devices(&stCtx, NULL, NULL, &pstCapDevs, &u32CapCnt))
    {
      (void)ma_context_uninit(&stCtx);
      return DM_IO;
    }
    u32Lim = (u32CapCnt > u32Cap) ? u32Cap : (uint32)u32CapCnt;
    for (u32I = 0u; u32I < u32Lim; u32I++)
    {
      memset(&pastOut[u32I], 0, sizeof(pastOut[u32I]));
      yw_str_copy(pastOut[u32I].acName, sizeof(pastOut[u32I].acName), pstCapDevs[u32I].name);
      pastOut[u32I].bIsDefault = (MA_FALSE != pstCapDevs[u32I].isDefault) ? DM_TRUE : DM_FALSE;
    }
    (void)ma_context_uninit(&stCtx);
    *pu32CountOut = u32Lim;
    return DM_SUCCESS;
  }
#else
  (void)pastOut;
  (void)u32Cap;
  return DM_SUCCESS;
#endif
}

int yw_audio_cap_match_device(dm_in const yw_audio_dev_info_st *pastDevs, dm_in uint32 u32Count,
                              dm_in const char *pcPreferredName)
{
  size_t uPrefLen = 0u;
  uint32 u32I = 0u;

  if ((NULL == pastDevs) || (0u == u32Count) || (NULL == pcPreferredName) ||
      ('\0' == pcPreferredName[0]))
  {
    return -1;
  }
  uPrefLen = strlen(pcPreferredName);
  /* 1. 精确匹配优先 */
  for (u32I = 0u; u32I < u32Count; u32I++)
  {
    if (0 == strcmp(pastDevs[u32I].acName, pcPreferredName))
    {
      return (int)u32I;
    }
  }
  /* 2. 前缀匹配 */
  for (u32I = 0u; u32I < u32Count; u32I++)
  {
    if (0 == strncmp(pastDevs[u32I].acName, pcPreferredName, uPrefLen))
    {
      return (int)u32I;
    }
  }
  /* 3. 子串匹配（兼容 USB/蓝牙麦拔插后编号后缀微调） */
  for (u32I = 0u; u32I < u32Count; u32I++)
  {
    if (NULL != strstr(pastDevs[u32I].acName, pcPreferredName))
    {
      return (int)u32I;
    }
  }
  return -1;
}

int yw_audio_cap_set_device(dm_io yw_audio_cap_t *pstCap, dm_in const char *pcDeviceName)
{
  uint64 u64LiveUtterID = 0u;

  if (NULL == pstCap)
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstCap->stCtrlLock);
  if ((NULL == pcDeviceName) || ('\0' == pcDeviceName[0]))
  {
    pstCap->acPreferredDev[0] = '\0';
  }
  else
  {
    (void)snprintf(pstCap->acPreferredDev, sizeof(pstCap->acPreferredDev), "%s", pcDeviceName);
  }
  pstCap->u32DevEpoch++;
  pstCap->u8StandbyDirty = 1u;
  /* 若当前正在录音，入队安全热切命令；空闲态仅标记 u8StandbyDirty 唤醒回收热待命句柄 */
  dm_mutex_lock(&pstCap->stPcmLock);
  if ((0u != pstCap->u8AcceptingPcm) && (NULL != pstCap->pstActiveBuf))
  {
    u64LiveUtterID = pstCap->pstActiveBuf->u64UtterID;
  }
  dm_mutex_unlock(&pstCap->stPcmLock);
  if ((0u != u64LiveUtterID) && (0u == pstCap->u8Stop) && (pstCap->u32CmdCnt < YW__AUDIO_CMD_Q_CAP))
  {
    yw__audio_cmd_st stCmd;
    memset(&stCmd, 0, sizeof(stCmd));
    stCmd.eKind = YW__AUDIO_CMD_SWITCH_DEV;
    stCmd.u64UtterID = u64LiveUtterID;
    pstCap->astCmdQ[pstCap->u32CmdTail] = stCmd;
    pstCap->u32CmdTail = (pstCap->u32CmdTail + 1u) % YW__AUDIO_CMD_Q_CAP;
    pstCap->u32CmdCnt++;
  }
  dm_cond_signal(&pstCap->stCtrlCond);
  dm_mutex_unlock(&pstCap->stCtrlLock);
  return DM_SUCCESS;
}

void yw_audio_cap_device_get(dm_in const yw_audio_cap_t *pstCap, dm_out char *pcOut,
                             dm_in size_t uCap)
{
  yw_audio_cap_t *pstMut = (yw_audio_cap_t *)pstCap;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return;
  }
  pcOut[0] = '\0';
  if (NULL == pstMut)
  {
    return;
  }
  dm_mutex_lock(&pstMut->stCtrlLock);
  (void)snprintf(pcOut, uCap, "%s", pstMut->acPreferredDev);
  dm_mutex_unlock(&pstMut->stCtrlLock);
  return;
}

int yw_audio_cap_set_events(dm_io yw_audio_cap_t *pstCap, dm_in const yw_audio_events_st *pstEvents)
{
  if (NULL == pstCap)
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstCap->stCtrlLock);
  if (NULL == pstEvents)
  {
    memset(&pstCap->stEvents, 0, sizeof(pstCap->stEvents));
  }
  else
  {
    pstCap->stEvents = *pstEvents;
  }
  dm_mutex_unlock(&pstCap->stCtrlLock);
  return DM_SUCCESS;
}

int yw_audio_cap_start_async(dm_io yw_audio_cap_t *pstCap, dm_in uint64 u64UtterID)
{
  yw__audio_cmd_st stCmd;

  if ((NULL == pstCap) || (0u == u64UtterID))
  {
    return DM_INVALID;
  }
  memset(&stCmd, 0, sizeof(stCmd));
  stCmd.eKind = YW__AUDIO_CMD_START;
  stCmd.u64UtterID = u64UtterID;
  return yw__audio_enqueue_cmd(pstCap, &stCmd);
}

int yw_audio_cap_stop_async(dm_io yw_audio_cap_t *pstCap, dm_in uint64 u64UtterID,
                            dm_in yw_audio_done_cb pfOnDone, dm_io void *pvUser)
{
  yw__audio_cmd_st stCmd;

  if ((NULL == pstCap) || (0u == u64UtterID))
  {
    return DM_INVALID;
  }
  memset(&stCmd, 0, sizeof(stCmd));
  stCmd.eKind = YW__AUDIO_CMD_STOP;
  stCmd.u64UtterID = u64UtterID;
  stCmd.pfOnDone = pfOnDone;
  stCmd.pvUser = pvUser;
  return yw__audio_enqueue_cmd(pstCap, &stCmd);
}

int yw_audio_cap_cancel_async(dm_io yw_audio_cap_t *pstCap, dm_in uint64 u64UtterID)
{
  yw__audio_cmd_st stCmd;

  if (NULL == pstCap)
  {
    return DM_INVALID;
  }
  memset(&stCmd, 0, sizeof(stCmd));
  stCmd.eKind = YW__AUDIO_CMD_CANCEL;
  stCmd.u64UtterID = u64UtterID;
  return yw__audio_enqueue_cmd(pstCap, &stCmd);
}

void yw_audio_cap_detach_user(dm_io yw_audio_cap_t *pstCap, dm_in const void *pvUser)
{
  uint32 u32I = 0u;

  if ((NULL == pstCap) || (NULL == pvUser))
  {
    return;
  }
  dm_mutex_lock(&pstCap->stCtrlLock);
  if (pstCap->stEvents.pvUser == pvUser)
  {
    memset(&pstCap->stEvents, 0, sizeof(pstCap->stEvents));
  }
  if (pstCap->pvActiveUser == pvUser)
  {
    pstCap->u8ActiveDetached = 1u;
  }
  for (u32I = 0u; u32I < pstCap->u32CmdCnt; u32I++)
  {
    uint32 u32Idx = (pstCap->u32CmdHead + u32I) % YW__AUDIO_CMD_Q_CAP;
    if (pstCap->astCmdQ[u32Idx].pvUser == pvUser)
    {
      pstCap->astCmdQ[u32Idx].pfOnDone = NULL;
      pstCap->astCmdQ[u32Idx].pvUser = NULL;
    }
  }
  for (u32I = 0u; u32I < pstCap->u32OutCnt; u32I++)
  {
    uint32 u32Idx = (pstCap->u32OutHead + u32I) % YW__AUDIO_OUT_Q_CAP;
    if (pstCap->astOutQ[u32Idx].pvUser == pvUser)
    {
      pstCap->astOutQ[u32Idx].pfOnDone = NULL;
      pstCap->astOutQ[u32Idx].pfOnWarn = NULL;
      pstCap->astOutQ[u32Idx].pvUser = NULL;
    }
  }
  dm_mutex_unlock(&pstCap->stCtrlLock);
  return;
}

uint8 yw_audio_cap_level_get(dm_in const yw_audio_cap_t *pstCap)
{
  yw_audio_cap_t *pstMut = (yw_audio_cap_t *)pstCap;
  uint8 u8Lvl = 0u;

  if (NULL == pstCap)
  {
    return 0u;
  }
  dm_mutex_lock(&pstMut->stPcmLock);
  u8Lvl = pstMut->u8Level0_100;
  dm_mutex_unlock(&pstMut->stPcmLock);
  return u8Lvl;
}

uint8 yw_audio_cap_peak_level_get(dm_in const yw_audio_cap_t *pstCap)
{
  yw_audio_cap_t *pstMut = (yw_audio_cap_t *)pstCap;
  uint8 u8Peak = 0u;

  if (NULL == pstCap)
  {
    return 0u;
  }
  dm_mutex_lock(&pstMut->stPcmLock);
  u8Peak = pstMut->u8UtterPeakLevel;
  dm_mutex_unlock(&pstMut->stPcmLock);
  return u8Peak;
}

int yw_audio_cap_slice_pcm(dm_io yw_audio_cap_t *pstCap, dm_in uint64 u64UtterID,
                           dm_io size_t *puStartSample, dm_in size_t uMaxSamples,
                           dm_out yw_pcm_buf_st **ppstSliceOut)
{
  yw_pcm_buf_st *pstSlice = NULL;
  size_t uStart = 0u;
  size_t uWant = 0u;
  size_t uCopied = 0u;

  if ((NULL == pstCap) || (0u == u64UtterID) || (NULL == puStartSample) || (NULL == ppstSliceOut))
  {
    return DM_INVALID;
  }
  *ppstSliceOut = NULL;
  uStart = *puStartSample;

  dm_mutex_lock(&pstCap->stPcmLock);
  if ((0u != pstCap->u8AcceptingPcm) && (NULL != pstCap->pstActiveBuf) &&
      (pstCap->pstActiveBuf->u64UtterID == u64UtterID) &&
      (pstCap->pstActiveBuf->uSampleCount > uStart))
  {
    uWant = pstCap->pstActiveBuf->uSampleCount - uStart;
    if ((uMaxSamples > 0u) && (uWant > uMaxSamples))
    {
      uWant = uMaxSamples;
    }
  }
  dm_mutex_unlock(&pstCap->stPcmLock);

  if (0u == uWant)
  {
    return DM_NOT_FOUND;
  }
  pstSlice = yw_pcm_buf_alloc(u64UtterID, uWant);
  if (NULL == pstSlice)
  {
    return DM_ALLOC;
  }

  dm_mutex_lock(&pstCap->stPcmLock);
  if ((0u != pstCap->u8AcceptingPcm) && (NULL != pstCap->pstActiveBuf) &&
      (pstCap->pstActiveBuf->u64UtterID == u64UtterID) &&
      (pstCap->pstActiveBuf->uSampleCount > uStart))
  {
    size_t uAvail = pstCap->pstActiveBuf->uSampleCount - uStart;
    uCopied = (uAvail < uWant) ? uAvail : uWant;
    memcpy(pstSlice->pi16Samples, pstCap->pstActiveBuf->pi16Samples + uStart,
           uCopied * sizeof(int16));
    pstSlice->uSampleCount = uCopied;
    pstSlice->u32DurationMs = (uint32)((uCopied * 1000u) / YW_AUDIO_SAMPLE_RATE);
  }
  dm_mutex_unlock(&pstCap->stPcmLock);

  if (0u == uCopied)
  {
    yw_pcm_buf_free(pstSlice);
    return DM_NOT_FOUND;
  }
  *puStartSample = uStart + uCopied;
  *ppstSliceOut = pstSlice;
  return DM_SUCCESS;
}

int yw_audio_cap_drain_opt(dm_io yw_audio_cap_t *pstCap, dm_in const yw_audio_drain_opt_st *pstOpt,
                           dm_out yw_pcm_buf_st **ppstChunkOut)
{
  yw_pcm_buf_st *pstChunk = NULL;
  size_t uWant = 0u;
  size_t uCopied = 0u;

  if ((NULL == pstCap) || (NULL == pstOpt) || (0u == pstOpt->u64UtterID) || (NULL == ppstChunkOut))
  {
    return DM_INVALID;
  }
  *ppstChunkOut = NULL;

  dm_mutex_lock(&pstCap->stPcmLock);
  if ((0u != pstCap->u8AcceptingPcm) && (NULL != pstCap->pstActiveBuf) &&
      (pstCap->pstActiveBuf->u64UtterID == pstOpt->u64UtterID) &&
      (pstCap->pstActiveBuf->uSampleCount >= pstOpt->uMinSamples) &&
      (pstCap->pstActiveBuf->uSampleCount > 0u))
  {
    uWant = pstCap->pstActiveBuf->uSampleCount;
    if ((pstOpt->uMaxSamples > 0u) && (uWant > pstOpt->uMaxSamples))
    {
      uWant = pstOpt->uMaxSamples;
    }
  }
  dm_mutex_unlock(&pstCap->stPcmLock);

  if (0u == uWant)
  {
    return DM_NOT_FOUND;
  }
  pstChunk = yw_pcm_buf_alloc(pstOpt->u64UtterID, uWant);
  if (NULL == pstChunk)
  {
    return DM_ALLOC;
  }

  dm_mutex_lock(&pstCap->stPcmLock);
  if ((0u != pstCap->u8AcceptingPcm) && (NULL != pstCap->pstActiveBuf) &&
      (pstCap->pstActiveBuf->u64UtterID == pstOpt->u64UtterID) &&
      (pstCap->pstActiveBuf->uSampleCount > 0u))
  {
    size_t uAvail = pstCap->pstActiveBuf->uSampleCount;
    size_t uConsume = 0u;
    size_t uKeep = 0u;
    size_t uRemain = 0u;
    uCopied = (uAvail < uWant) ? uAvail : uWant;
    memcpy(pstChunk->pi16Samples, pstCap->pstActiveBuf->pi16Samples, uCopied * sizeof(int16));
    pstChunk->uSampleCount = uCopied;
    pstChunk->u32DurationMs = (uint32)((uCopied * 1000u) / YW_AUDIO_SAMPLE_RATE);
    uKeep = (pstOpt->uKeepTailSamples < uCopied) ? pstOpt->uKeepTailSamples : 0u;
    uConsume = uCopied - uKeep;
    uRemain = uAvail - uConsume;
    if ((uConsume > 0u) && (uRemain > 0u))
    {
      memmove(pstCap->pstActiveBuf->pi16Samples, pstCap->pstActiveBuf->pi16Samples + uConsume,
              uRemain * sizeof(int16));
    }
    pstCap->pstActiveBuf->uSampleCount = uRemain;
    pstCap->pstActiveBuf->u32DurationMs = (uint32)((uRemain * 1000u) / YW_AUDIO_SAMPLE_RATE);
  }
  dm_mutex_unlock(&pstCap->stPcmLock);

  if (0u == uCopied)
  {
    yw_pcm_buf_free(pstChunk);
    return DM_NOT_FOUND;
  }
  *ppstChunkOut = pstChunk;
  return DM_SUCCESS;
}

int yw_audio_cap_drain_pcm(dm_io yw_audio_cap_t *pstCap, dm_in uint64 u64UtterID,
                           dm_in size_t uMinSamples, dm_in size_t uMaxSamples,
                           dm_out yw_pcm_buf_st **ppstChunkOut)
{
  yw_audio_drain_opt_st stOpt;

  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.u64UtterID = u64UtterID;
  stOpt.uMinSamples = uMinSamples;
  stOpt.uMaxSamples = uMaxSamples;
  stOpt.uKeepTailSamples = 0u;
  return yw_audio_cap_drain_opt(pstCap, &stOpt, ppstChunkOut);
}

int yw_audio_cap_reset_pcm(dm_io yw_audio_cap_t *pstCap, dm_in uint64 u64UtterID)
{
  if (NULL == pstCap)
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstCap->stPcmLock);
  if ((NULL != pstCap->pstActiveBuf) &&
      ((0u == u64UtterID) || (pstCap->pstActiveBuf->u64UtterID == u64UtterID)))
  {
    pstCap->pstActiveBuf->uSampleCount = 0u;
    pstCap->pstActiveBuf->u32DurationMs = 0u;
  }
  dm_mutex_unlock(&pstCap->stPcmLock);
  return DM_SUCCESS;
}

int yw_audio_cap_trim_leading_pcm(dm_io yw_audio_cap_t *pstCap, dm_in uint64 u64UtterID,
                                  dm_in size_t uKeepTailSamples)
{
  if ((NULL == pstCap) || (0u == u64UtterID))
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstCap->stPcmLock);
  if ((0u != pstCap->u8AcceptingPcm) && (NULL != pstCap->pstActiveBuf) &&
      (pstCap->pstActiveBuf->u64UtterID == u64UtterID) &&
      (pstCap->pstActiveBuf->uSampleCount > uKeepTailSamples))
  {
    size_t uDrop = pstCap->pstActiveBuf->uSampleCount - uKeepTailSamples;
    if ((uKeepTailSamples > 0u) && (NULL != pstCap->pstActiveBuf->pi16Samples))
    {
      memmove(pstCap->pstActiveBuf->pi16Samples, pstCap->pstActiveBuf->pi16Samples + uDrop,
              uKeepTailSamples * sizeof(int16));
    }
    pstCap->pstActiveBuf->uSampleCount = uKeepTailSamples;
    pstCap->pstActiveBuf->u32DurationMs =
        (uint32)((uKeepTailSamples * 1000u) / YW_AUDIO_SAMPLE_RATE);
  }
  dm_mutex_unlock(&pstCap->stPcmLock);
  return DM_SUCCESS;
}
