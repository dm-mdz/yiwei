/**
 ******************************************************************************
 * @file    test_voice_pipe.c
 * @brief   W2-B 单模型离线语音三态机、密码框拒收、停顿/长句自动分段、
 *          M-02 已加载模型安全删除与真实 UDS IPC 全链路测试。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "daemon.h"
#include "proto/yw_ipc_proto.h"
#include "scenario/yw_sc_voice.h"
#include "service/yw_asr_svc.h"
#include "service/yw_audio_cap.h"
#include "service/yw_cfg.h"
#include "service/yw_hotword.h"
#include "service/yw_manifest.h"
#include "service/yw_voice_pipe.h"
#include <dm.h>
#include <dm/fs_util.h>
#include <dm/link.h>
#include <dm/mem.h>
#include <dm/sha256.h>
#include <dm/tlv.h>

#include <stdio.h>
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

/* ==================== 可控音频 + 可控 ASR 后端 ==================== */

typedef struct yw_fake_audio_dev
{
  yw_audio_pcm_push_cb pfOnPcm;
  void *pvSink;
  dm_thread_t stThread;
  dm_mutex_t stStopLock;
  int iStop;
} yw_fake_audio_dev_st;

static int yw__fake_audio_should_stop(dm_io yw_fake_audio_dev_st *pstDev)
{
  int iVal = 0;
  dm_mutex_lock(&pstDev->stStopLock);
  iVal = pstDev->iStop;
  dm_mutex_unlock(&pstDev->stStopLock);
  return iVal;
}

static int g_iFakeAudioPauseAfterSpeech = 0;

static void yw__fake_audio_feed(dm_io void *pvArg)
{
  yw_fake_audio_dev_st *pstDev = (yw_fake_audio_dev_st *)pvArg;
  int16 ai16Buf[1600];
  int16 ai16Quiet[1600];
  uint32 u32I = 0u;

  memset(ai16Quiet, 0, sizeof(ai16Quiet));
  for (u32I = 0u; u32I < 1600u; u32I++)
  {
    ai16Buf[u32I] = (0u == ((u32I / 8u) % 2u)) ? 4000 : -4000;
  }
  for (u32I = 0u; (u32I < 8u) && (0 == yw__fake_audio_should_stop(pstDev)); u32I++)
  {
    pstDev->pfOnPcm(ai16Buf, 1600u, pstDev->pvSink);
    dm_sleep(5u);
  }
  if (0 != g_iFakeAudioPauseAfterSpeech)
  {
    /* 先让主循环 80ms 定时器观测到说话高电平，再灌静默触发 560ms 停顿分句落字 */
    dm_sleep(110u);
    for (u32I = 0u; (u32I < 25u) && (0 == yw__fake_audio_should_stop(pstDev)); u32I++)
    {
      pstDev->pfOnPcm(ai16Quiet, 1600u, pstDev->pvSink);
      dm_sleep(40u);
    }
  }
  return;
}

static int yw__fake_audio_open(dm_in uint32 u32Rate, dm_in yw_audio_pcm_push_cb pfOnPcm,
                               dm_io void *pvSink, dm_io void *pvCtx, dm_out void **ppvOut)
{
  yw_fake_audio_dev_st *pstDev = NULL;
  (void)u32Rate;
  (void)pvCtx;
  pstDev = (yw_fake_audio_dev_st *)dm_calloc(1u, sizeof(*pstDev));
  (void)dm_mutex_init(&pstDev->stStopLock);
  pstDev->pfOnPcm = pfOnPcm;
  pstDev->pvSink = pvSink;
  *ppvOut = pstDev;
  return DM_SUCCESS;
}

static int yw__fake_audio_start(dm_io void *pvDev)
{
  yw_fake_audio_dev_st *pstDev = (yw_fake_audio_dev_st *)pvDev;
  return (0 == dm_thread_create(&pstDev->stThread, yw__fake_audio_feed, pstDev)) ? DM_SUCCESS
                                                                                 : DM_FAILD;
}

static void yw__fake_audio_stop(dm_io void *pvDev)
{
  yw_fake_audio_dev_st *pstDev = (yw_fake_audio_dev_st *)pvDev;
  if (NULL == pstDev)
  {
    return;
  }
  dm_mutex_lock(&pstDev->stStopLock);
  pstDev->iStop = 1;
  dm_mutex_unlock(&pstDev->stStopLock);
  (void)dm_thread_join(&pstDev->stThread);
  dm_mutex_destroy(&pstDev->stStopLock);
  dm_free(pstDev);
  return;
}

typedef struct yw_fake_asr_ctx
{
  uint32 u32DelayMs;
  uint32 u32UnloadCnt;
  char acRawOut[256];
  char acLastHotwords[256];
} yw_fake_asr_ctx_st;

static int yw__fake_asr_load(dm_in const yw_verified_model_st *pstVad,
                             dm_in const yw_verified_model_st *pstAsr, dm_io void *pvCtx,
                             dm_out void **ppvEngineOut)
{
  (void)pstVad;
  (void)pstAsr;
  *ppvEngineOut = pvCtx;
  return DM_SUCCESS;
}

static int yw__fake_asr_transcribe(dm_io void *pvEng, dm_in const yw_pcm_buf_st *pstPcm,
                                   dm_in const char *pcHotwords, dm_out char *pcTextOut,
                                   dm_in size_t uCap)
{
  yw_fake_asr_ctx_st *pstCtx = (yw_fake_asr_ctx_st *)pvEng;
  (void)pstPcm;
  if (pstCtx->u32DelayMs > 0u)
  {
    dm_sleep(pstCtx->u32DelayMs);
  }
  if (NULL != pcHotwords)
  {
    (void)snprintf(pstCtx->acLastHotwords, sizeof(pstCtx->acLastHotwords), "%s", pcHotwords);
  }
  (void)snprintf(pcTextOut, uCap, "%s", pstCtx->acRawOut);
  return DM_SUCCESS;
}

static void yw__fake_asr_unload(dm_io void *pvEng, dm_io void *pvCtx)
{
  yw_fake_asr_ctx_st *pstCtx = (yw_fake_asr_ctx_st *)pvCtx;
  (void)pvEng;
  pstCtx->u32UnloadCnt++;
  return;
}

/* ==================== 构造合法已验签模拟模型目录 ==================== */

static void yw__write_file_and_sha(dm_in const char *pcPath, dm_in const uint8 *pu8Data,
                                   dm_in size_t uLen, dm_out char acHexOut[65])
{
  uint8 au8Dig[32];

  YW_CHECK(DM_OK == dm_fs_write_atomic(pcPath, pu8Data, uLen, 0600));
  YW_CHECK(DM_OK == dm_sha256_buf(pu8Data, uLen, au8Dig));
  YW_CHECK(DM_OK == dm_sha256_to_hex(au8Dig, acHexOut, 65u));
  return;
}

static yw_manifest_t *yw__create_verified_manifest(dm_in const char *pcModelDir)
{
  static const uint8 s_au8Onnx[16] = {0x08u, 0x07u, 0x12u, 0x04u, 'y',   'w',   'm',   'd',
                                      0x18u, 0x01u, 0x20u, 0x02u, 0x00u, 0x00u, 0x00u, 0x00u};
  static const uint8 s_au8Tok[12] = {'<', 'b', 'l', 'k', '>', '\n', 'h', 'i', '\n', 'o', 'k', '\n'};
  char acPath[512];
  yw_model_spec_st astSpecs[2];
  yw_manifest_t *pstMf = NULL;

  memset(astSpecs, 0, sizeof(astSpecs));
  (void)snprintf(astSpecs[0].acModelID, sizeof(astSpecs[0].acModelID), "silero-vad");
  (void)snprintf(astSpecs[0].acOrgWhitelist, sizeof(astSpecs[0].acOrgWhitelist), "test");
  astSpecs[0].u8FileCount = 1u;
  (void)snprintf(astSpecs[0].astFiles[0].stFile.acFileName, 96u, "silero_vad.onnx");
  astSpecs[0].astFiles[0].stFile.u64ExpectedBytes = sizeof(s_au8Onnx);
  astSpecs[0].astFiles[0].u8MirrorCount = 1u;
  (void)snprintf(astSpecs[0].astFiles[0].aacMirrorUrls[0], 512u,
                 "https://huggingface.co/test/silero_vad.onnx");

  (void)snprintf(astSpecs[1].acModelID, sizeof(astSpecs[1].acModelID), "%s",
                 YW_ASR_MANIFEST_MODEL_ID);
  (void)snprintf(astSpecs[1].acOrgWhitelist, sizeof(astSpecs[1].acOrgWhitelist), "test");
  astSpecs[1].u8FileCount = 2u;
  (void)snprintf(astSpecs[1].astFiles[0].stFile.acFileName, 96u, "model.int8.onnx");
  astSpecs[1].astFiles[0].stFile.u64ExpectedBytes = sizeof(s_au8Onnx);
  astSpecs[1].astFiles[0].u8MirrorCount = 1u;
  (void)snprintf(astSpecs[1].astFiles[0].aacMirrorUrls[0], 512u,
                 "https://huggingface.co/test/model.int8.onnx");
  (void)snprintf(astSpecs[1].astFiles[1].stFile.acFileName, 96u, "tokens.txt");
  astSpecs[1].astFiles[1].stFile.u64ExpectedBytes = sizeof(s_au8Tok);
  astSpecs[1].astFiles[1].u8MirrorCount = 1u;
  (void)snprintf(astSpecs[1].astFiles[1].aacMirrorUrls[0], 512u,
                 "https://huggingface.co/test/tokens.txt");

  YW_CHECK(DM_OK == dm_fs_mkdir_p(pcModelDir, 0700));
  (void)snprintf(acPath, sizeof(acPath), "%s/silero_vad.onnx", pcModelDir);
  yw__write_file_and_sha(acPath, s_au8Onnx, sizeof(s_au8Onnx),
                         astSpecs[0].astFiles[0].stFile.acSha256Hex);

  (void)snprintf(acPath, sizeof(acPath), "%s/model.int8.onnx", pcModelDir);
  yw__write_file_and_sha(acPath, s_au8Onnx, sizeof(s_au8Onnx),
                         astSpecs[1].astFiles[0].stFile.acSha256Hex);
  (void)snprintf(acPath, sizeof(acPath), "%s/tokens.txt", pcModelDir);
  yw__write_file_and_sha(acPath, s_au8Tok, sizeof(s_au8Tok),
                         astSpecs[1].astFiles[1].stFile.acSha256Hex);

  YW_CHECK(DM_SUCCESS == yw_manifest_create_with_specs(pcModelDir, astSpecs, 2u, &pstMf));
  return pstMf;
}

/* ==================== 管线事件追踪器 ==================== */

typedef struct yw_vp_trace
{
  int iDoneFinal;
  int iGotRec;
  int iGotRecPartial;
  int iGotRecFinal;
  int iGotAsr;
  int32 i32LastWarn;
  char acLastRaw[512];
  char acLastFinal[512];
} yw_vp_trace_st;

static void yw__on_vp_ev(dm_in const yw_voice_ev_st *pstEv, dm_io void *pvUser)
{
  yw_vp_trace_st *pstT = (yw_vp_trace_st *)pvUser;

  if (YW_VST_REC == pstEv->eState)
  {
    pstT->iGotRec = 1;
    if ((NULL != pstEv->pcRawPreview) && ('\0' != pstEv->pcRawPreview[0]))
    {
      pstT->iGotRecPartial = 1;
    }
    if ((NULL != pstEv->pcFinalText) && ('\0' != pstEv->pcFinalText[0]))
    {
      pstT->iGotRecFinal = 1;
    }
  }
  else if (YW_VST_ASR == pstEv->eState)
  {
    pstT->iGotAsr = 1;
  }
  if (0 != pstEv->i32WarnCode)
  {
    pstT->i32LastWarn = pstEv->i32WarnCode;
  }
  if (NULL != pstEv->pcRawPreview)
  {
    (void)snprintf(pstT->acLastRaw, sizeof(pstT->acLastRaw), "%s", pstEv->pcRawPreview);
  }
  if (NULL != pstEv->pcFinalText)
  {
    (void)snprintf(pstT->acLastFinal, sizeof(pstT->acLastFinal), "%s", pstEv->pcFinalText);
  }
  if ((YW_VST_IDLE == pstEv->eState) && ((NULL != pstEv->pcFinalText) || (1 == pstT->iGotRecFinal)))
  {
    pstT->iDoneFinal = 1;
  }
  return;
}

static void yw__spin_flag(dm_in const int *piFlag, dm_in uint32 u32Steps)
{
  uint32 u32I = 0u;
  for (u32I = 0u; (u32I < u32Steps) && (0 == *piFlag); u32I++)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    dm_sleep(10u);
  }
  (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
  return;
}

static int g_iDelDone = 0;
static int g_iDelErr = DM_FAILD;

static void yw__on_del_done(dm_in uint64 u64U, dm_in int iErr, dm_in const char *pcT,
                            dm_io void *pvUser)
{
  (void)u64U;
  (void)pcT;
  (void)pvUser;
  g_iDelErr = iErr;
  g_iDelDone = 1;
  return;
}

static void yw__test_voice_pipeline_full(void)
{
  char acTmp[256] = {0};
  char acRoot[512] = {0};
  char acModelDir[576] = {0};
  char acHwPath[576] = {0};
  size_t uTmpLen = sizeof(acTmp);
  yw_manifest_t *pstMf = NULL;
  yw_audio_cap_t *pstAudio = NULL;
  yw_asr_svc_t *pstAsr = NULL;
  yw_hotword_t *pstHw = NULL;
  yw_voice_pipe_t *pstPipe = NULL;
  yw_audio_backend_st stAudBe;
  yw_asr_backend_st stAsrBe;
  yw_fake_asr_ctx_st stAsrCtx;
  yw_voice_pipe_opt_st stOpt;
  yw_vp_trace_st stTrace;
  uint64 u64Utter = 0u;
  uint32 u32Utf16 = 0u;
  uint32 u32Cp = 0u;
  uint32 u32I = 0u;

  YW_CHECK(0 == dm_os_tmpdir(acTmp, &uTmpLen));
  (void)snprintf(acRoot, sizeof(acRoot), "%s/yiwei_w2b_vp_%d", acTmp, (int)dm_os_getpid());
  (void)dm_fs_rm_rf(acRoot);
  YW_CHECK(DM_OK == dm_fs_mkdir_p(acRoot, 0700));
  (void)snprintf(acModelDir, sizeof(acModelDir), "%s/models", acRoot);
  (void)snprintf(acHwPath, sizeof(acHwPath), "%s/hotwords.json", acRoot);

  /* 0) 精确 UTF-16 代理对与 Unicode 码点计数（TC-E2E-07） */
  yw_voice_pipe_count_text("你好🚀A", &u32Utf16, &u32Cp);
  YW_CHECK(5u == u32Utf16);
  YW_CHECK(4u == u32Cp);

  /* 1) 初始化纯单模型语音管线组件 */
  pstMf = yw__create_verified_manifest(acModelDir);
  YW_CHECK(DM_SUCCESS == yw_hotword_create(acHwPath, &pstHw));
  YW_CHECK(DM_SUCCESS == yw_hotword_upsert(pstHw, "一苇", NULL));

  YW_CHECK(DM_SUCCESS == yw_audio_cap_create(&pstAudio));
  memset(&stAudBe, 0, sizeof(stAudBe));
  stAudBe.pfOpen = yw__fake_audio_open;
  stAudBe.pfStart = yw__fake_audio_start;
  stAudBe.pfStopClose = yw__fake_audio_stop;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_backend(pstAudio, &stAudBe));

  YW_CHECK(DM_SUCCESS == yw_asr_svc_create(pstMf, &pstAsr));
  memset(&stAsrCtx, 0, sizeof(stAsrCtx));
  (void)snprintf(stAsrCtx.acRawOut, sizeof(stAsrCtx.acRawOut), "嗯那个你好火箭A");
  memset(&stAsrBe, 0, sizeof(stAsrBe));
  stAsrBe.pfLoad = yw__fake_asr_load;
  stAsrBe.pfTranscribe = yw__fake_asr_transcribe;
  stAsrBe.pfUnload = yw__fake_asr_unload;
  stAsrBe.pvBackendCtx = &stAsrCtx;
  YW_CHECK(DM_SUCCESS == yw_asr_svc_set_backend(pstAsr, &stAsrBe));

  memset(&stTrace, 0, sizeof(stTrace));
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pstAudio = pstAudio;
  stOpt.pstAsr = pstAsr;
  stOpt.pstHotword = pstHw;
  stOpt.bVoiceEnabled = DM_TRUE;
  stOpt.pfOnEv = yw__on_vp_ev;
  stOpt.pvUser = &stTrace;
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_create(&stOpt, &pstPipe));

  /* 2) M-02：密码框硬拒返 YW_ERR_SECURE_FIELD */
  YW_CHECK(YW_ERR_SECURE_FIELD ==
           yw_voice_pipe_start_checked(pstPipe, 42u, 1u, DM_TRUE, &u64Utter));
  YW_CHECK(YW_VST_IDLE == yw_voice_pipe_state_get(pstPipe));
  yw_voice_pipe_set_session_secure(pstPipe, 42u, DM_TRUE);
  YW_CHECK(YW_ERR_SECURE_FIELD == yw_voice_pipe_start(pstPipe, 42u, 1u, &u64Utter));
  yw_voice_pipe_set_session_secure(pstPipe, 42u, DM_FALSE);

  /* 3) 完整三态全链路：IDLE -> REC -> ASR -> IDLE 原文直出，含热词透传 */
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_start(pstPipe, 42u, 1u, &u64Utter));
  YW_CHECK(YW_VST_REC == yw_voice_pipe_state_get(pstPipe));
  dm_sleep(80u);
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_stop(pstPipe, u64Utter));
  yw__spin_flag(&stTrace.iDoneFinal, 300u);
  YW_CHECK(1 == stTrace.iGotRec);
  YW_CHECK(1 == stTrace.iGotAsr);
  YW_CHECK(YW_VST_IDLE == yw_voice_pipe_state_get(pstPipe));
  YW_CHECK(0 == strcmp(stTrace.acLastFinal, "嗯那个你好火箭A"));
  YW_CHECK(NULL != strstr(stAsrCtx.acLastHotwords, "一苇"));

  /* 4) P1-9：单模型离线原文直出空闲后自动卸载 ASR */
  {
    YW_CHECK(DM_SUCCESS == yw_voice_pipe_set_idle_unload_ms(pstPipe, 80u));
    memset(&stTrace, 0, sizeof(stTrace));
    YW_CHECK(DM_SUCCESS == yw_voice_pipe_start(pstPipe, 42u, 1u, &u64Utter));
    dm_sleep(80u);
    YW_CHECK(DM_SUCCESS == yw_voice_pipe_stop(pstPipe, u64Utter));
    yw__spin_flag(&stTrace.iDoneFinal, 300u);
    YW_CHECK(1 == stTrace.iDoneFinal);
    YW_CHECK(0 == strcmp(stTrace.acLastFinal, "嗯那个你好火箭A"));
    YW_CHECK(DM_TRUE == yw_asr_svc_is_loaded(pstAsr));
    for (u32I = 0u; (u32I < 80u) && (DM_TRUE == yw_asr_svc_is_loaded(pstAsr)); u32I++)
    {
      (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
      dm_sleep(10u);
    }
    YW_CHECK(DM_FALSE == yw_asr_svc_is_loaded(pstAsr));
    YW_CHECK(DM_SUCCESS == yw_voice_pipe_set_idle_unload_ms(pstPipe, 0u));
  }

  /* 5) 停顿分句直打回归：停顿 560ms 即在 REC 态发出 finalText 真落字，静默停录干净收口不报错 */
  {
    g_iFakeAudioPauseAfterSpeech = 1;
    memset(&stTrace, 0, sizeof(stTrace));
    YW_CHECK(DM_SUCCESS == yw_voice_pipe_start(pstPipe, 99u, 1u, &u64Utter));
    yw__spin_flag(&stTrace.iGotRecFinal, 200u);
    YW_CHECK(1 == stTrace.iGotRecFinal);
    YW_CHECK(0 == strcmp(stTrace.acLastFinal, "嗯那个你好火箭A"));
    YW_CHECK(DM_SUCCESS == yw_voice_pipe_stop(pstPipe, u64Utter));
    yw__spin_flag(&stTrace.iDoneFinal, 300u);
    YW_CHECK(1 == stTrace.iDoneFinal);
    YW_CHECK(0 == stTrace.i32LastWarn);
    g_iFakeAudioPauseAfterSpeech = 0;
  }

  /* 6) P1-10：在途音频/ASR 任务未完成时先销毁 voice_pipe 须解绑回调 0 UAF */
  {
    yw_voice_pipe_t *pstShortLived = NULL;
    yw_voice_pipe_opt_st stOpt2 = stOpt;
    stAsrCtx.u32DelayMs = 40u;
    YW_CHECK(DM_SUCCESS == yw_voice_pipe_create(&stOpt2, &pstShortLived));
    YW_CHECK(DM_SUCCESS == yw_voice_pipe_start(pstShortLived, 101u, 1u, &u64Utter));
    dm_sleep(30u);
    YW_CHECK(DM_SUCCESS == yw_voice_pipe_stop(pstShortLived, u64Utter));
    /* 立即销毁，audio/asr 后台仍在执行且保持存活 */
    yw_voice_pipe_destroy(pstShortLived);
    for (u32I = 0u; u32I < 20u; u32I++)
    {
      (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
      dm_sleep(10u);
    }
    stAsrCtx.u32DelayMs = 0u;
  }

  /* 7) M-02：已加载且正在推理时串行执行 model_delete -> 0 UAF 且安全卸载删文件 */
  {
    yw_voice_pipe_opt_st stOpt3 = stOpt;
    yw_voice_pipe_destroy(pstPipe);
    pstPipe = NULL;
    YW_CHECK(DM_SUCCESS == yw_voice_pipe_create(&stOpt3, &pstPipe));
    memset(&stTrace, 0, sizeof(stTrace));
    YW_CHECK(DM_SUCCESS == yw_voice_pipe_start(pstPipe, 100u, 1u, &u64Utter));
    dm_sleep(60u);
    YW_CHECK(DM_SUCCESS == yw_voice_pipe_stop(pstPipe, u64Utter));
    yw__spin_flag(&stTrace.iDoneFinal, 300u);
  }
  YW_CHECK(DM_TRUE == yw_asr_svc_is_loaded(pstAsr));
  stAsrCtx.u32DelayMs = 60u;
  memset(&stTrace, 0, sizeof(stTrace));
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_start(pstPipe, 100u, 1u, &u64Utter));
  dm_sleep(60u);
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_stop(pstPipe, u64Utter));
  g_iDelDone = 0;
  g_iDelErr = DM_FAILD;
  YW_CHECK(DM_SUCCESS == yw_asr_svc_on_model_delete_async(pstAsr, YW_ASR_MANIFEST_MODEL_ID,
                                                          yw__on_del_done, NULL));
  yw__spin_flag(&g_iDelDone, 400u);
  YW_CHECK(1 == g_iDelDone);
  YW_CHECK(DM_SUCCESS == g_iDelErr);
  YW_CHECK(DM_FALSE == yw_asr_svc_is_loaded(pstAsr));
  YW_CHECK(stAsrCtx.u32UnloadCnt >= 1u);

  yw_voice_pipe_destroy(pstPipe);
  yw_asr_svc_destroy(pstAsr);
  yw_audio_cap_destroy(pstAudio);
  yw_hotword_destroy(pstHw);
  yw_manifest_destroy(pstMf);
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  (void)dm_fs_rm_rf(acRoot);
  return;
}

/* ==================== 真实 UDS IPC 场景端到端校验（密码框拒收 + 模型列表 + 删除）
 * ==================== */

typedef struct yw_vp_ipc_ctx
{
  yw_daemon_t *pstDaemon;
  dm_conn_id_t u64Conn;
  bool_t bHasIme;
  int iFocusSecureOk;
  int iSecureOk;
  int iOooFocusPreservedOk;
  int iSelfBlurPreservedOk;
  int iSecureCancelOk;
  int iVerifyAsyncOk;
  int iListOk;
  int iDone;
} yw_vp_ipc_ctx_st;

static void yw__ipc_on_verify_now(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  yw_vp_ipc_ctx_st *pstC = (yw_vp_ipc_ctx_st *)pvUser;

  /* 未下载模型异步验签应返回 YW_ERR_MODEL_MISSING（非主循环同步阻塞） */
  pstC->iVerifyAsyncOk = (YW_ERR_MODEL_MISSING == pstResp->i32Status) ? 1 : 0;
  pstC->iDone = 1;
  yw_daemon_request_drain(pstC->pstDaemon, 0, 500u);
  return;
}

static void yw__ipc_on_model_list(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser);

static void yw__ipc_on_secure_cancel_done(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  yw_vp_ipc_ctx_st *pstC = (yw_vp_ipc_ctx_st *)pvUser;
  yw_voice_pipe_t *pstVp = yw_daemon_voice_pipe(pstC->pstDaemon);
  dm_link_req_opt_st stReq;

  /* 密码框安全底线：切入 secure=1 仍必须立即取消活跃录音 */
  pstC->iSecureCancelOk =
      ((DM_SUCCESS == pstResp->i32Status) && (YW_VST_IDLE == yw_voice_pipe_state_get(pstVp))) ? 1
                                                                                              : 0;
  memset(&stReq, 0, sizeof(stReq));
  stReq.u64ConnID = pstC->u64Conn;
  stReq.u16OpID = YW_OP_MODEL_LIST;
  stReq.u32TimeoutMs = 3000u;
  stReq.pfOnResp = yw__ipc_on_model_list;
  stReq.pvUser = pstC;
  (void)dm_link_request(&stReq);
  return;
}

static void yw__ipc_on_self_blur_done(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  yw_vp_ipc_ctx_st *pstC = (yw_vp_ipc_ctx_st *)pvUser;
  yw_voice_pipe_t *pstVp = yw_daemon_voice_pipe(pstC->pstDaemon);
  uint8 au8Buf[64];
  dm_tlv_wr_st stWr;
  dm_link_req_opt_st stReq;

  /* P0 跨窗续录回归核验：活跃录音会话 102 本人发 FOCUS_CHANGED(gain=0, secure=0) 后必须保持
   * YW_VST_REC */
  pstC->iSelfBlurPreservedOk =
      ((DM_SUCCESS == pstResp->i32Status) && (YW_VST_REC == yw_voice_pipe_state_get(pstVp)) &&
       (102u == yw_voice_pipe_active_session_get(pstVp)))
          ? 1
          : 0;

  /* 随后模拟切入密码框 (secure=1) 验证安全输入仍立即取消录音 */
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 102u);
  (void)dm_tlv_put_u8(&stWr, YW_T_FOCUS_GAIN, 1u);
  (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, 1u);
  memset(&stReq, 0, sizeof(stReq));
  stReq.u64ConnID = pstC->u64Conn;
  stReq.u16OpID = YW_OP_IME_FOCUS_CHANGED;
  stReq.u32TimeoutMs = 3000u;
  stReq.pvData = au8Buf;
  stReq.u32Len = (uint32)dm_tlv_wr_len(&stWr);
  stReq.pfOnResp = yw__ipc_on_secure_cancel_done;
  stReq.pvUser = pstC;
  (void)dm_link_request(&stReq);
  return;
}

static void yw__ipc_on_ooo_stale_blur(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  yw_vp_ipc_ctx_st *pstC = (yw_vp_ipc_ctx_st *)pvUser;
  yw_voice_pipe_t *pstVp = yw_daemon_voice_pipe(pstC->pstDaemon);
  uint8 au8Buf[64];
  dm_tlv_wr_st stWr;
  dm_link_req_opt_st stReq;

  /* P0-1 核验：旧会话 101 迟到失焦后，会话 102 的录音状态与活跃会话号必须完好无损 */
  pstC->iOooFocusPreservedOk =
      ((DM_SUCCESS == pstResp->i32Status) && (YW_VST_REC == yw_voice_pipe_state_get(pstVp)) &&
       (102u == yw_voice_pipe_active_session_get(pstVp)))
          ? 1
          : 0;

  /* 紧接着由活跃会话 102 本人发送普通失焦 (gain=0, secure=0)，验证跨窗/点空白绝不杀录音管线 */
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 102u);
  (void)dm_tlv_put_u8(&stWr, YW_T_FOCUS_GAIN, 0u);
  (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, 0u);
  memset(&stReq, 0, sizeof(stReq));
  stReq.u64ConnID = pstC->u64Conn;
  stReq.u16OpID = YW_OP_IME_FOCUS_CHANGED;
  stReq.u32TimeoutMs = 3000u;
  stReq.pvData = au8Buf;
  stReq.u32Len = (uint32)dm_tlv_wr_len(&stWr);
  stReq.pfOnResp = yw__ipc_on_self_blur_done;
  stReq.pvUser = pstC;
  (void)dm_link_request(&stReq);
  return;
}

static void yw__ipc_on_ooo_voice_start(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  yw_vp_ipc_ctx_st *pstC = (yw_vp_ipc_ctx_st *)pvUser;
  uint8 au8Buf[64];
  dm_tlv_wr_st stWr;
  dm_link_req_opt_st stReq;

  if (DM_SUCCESS != pstResp->i32Status)
  {
    pstC->iOooFocusPreservedOk = 0;
    yw_daemon_request_drain(pstC->pstDaemon, 0, 500u);
    return;
  }
  /* 模拟旧 IMK 控制器 (sid=101) 乱序迟到发送 gain=0 */
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 101u);
  (void)dm_tlv_put_u8(&stWr, YW_T_FOCUS_GAIN, 0u);
  (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, 0u);
  memset(&stReq, 0, sizeof(stReq));
  stReq.u64ConnID = pstC->u64Conn;
  stReq.u16OpID = YW_OP_IME_FOCUS_CHANGED;
  stReq.u32TimeoutMs = 3000u;
  stReq.pvData = au8Buf;
  stReq.u32Len = (uint32)dm_tlv_wr_len(&stWr);
  stReq.pfOnResp = yw__ipc_on_ooo_stale_blur;
  stReq.pvUser = pstC;
  (void)dm_link_request(&stReq);
  return;
}

static void yw__ipc_on_ooo_focus_gain(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  yw_vp_ipc_ctx_st *pstC = (yw_vp_ipc_ctx_st *)pvUser;
  uint8 au8Buf[64];
  dm_tlv_wr_st stWr;
  dm_link_req_opt_st stReq;

  (void)pstResp;
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 102u);
  (void)dm_tlv_put_u8(&stWr, YW_T_TRIGGER_MODE, 1u);
  (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, 0u);
  memset(&stReq, 0, sizeof(stReq));
  stReq.u64ConnID = pstC->u64Conn;
  stReq.u16OpID = YW_OP_VOICE_START;
  stReq.u32TimeoutMs = 3000u;
  stReq.pvData = au8Buf;
  stReq.u32Len = (uint32)dm_tlv_wr_len(&stWr);
  stReq.pfOnResp = yw__ipc_on_ooo_voice_start;
  stReq.pvUser = pstC;
  (void)dm_link_request(&stReq);
  return;
}

static void yw__ipc_on_model_list(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  yw_vp_ipc_ctx_st *pstC = (yw_vp_ipc_ctx_st *)pvUser;
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  uint32 u32Ids = 0u;
  uint8 au8Buf[96];
  dm_tlv_wr_st stWr;
  dm_link_req_opt_st stReq;

  if (DM_SUCCESS == pstResp->i32Status)
  {
    dm_tlv_rd_init(&stRd, pstResp->pu8Data, (size_t)pstResp->u32Len);
    while (1 == dm_tlv_next(&stRd, &stItem))
    {
      if (YW_T_MODEL_ID == stItem.u16Tag)
      {
        u32Ids++;
      }
    }
  }
  pstC->iListOk = (1u == u32Ids) ? 1 : 0;

  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_str(&stWr, YW_T_MODEL_ID, "silero-vad");
  memset(&stReq, 0, sizeof(stReq));
  stReq.u64ConnID = pstC->u64Conn;
  stReq.u16OpID = YW_OP_MODEL_VERIFY_NOW;
  stReq.u32TimeoutMs = 3000u;
  stReq.pvData = au8Buf;
  stReq.u32Len = (uint32)dm_tlv_wr_len(&stWr);
  stReq.pfOnResp = yw__ipc_on_verify_now;
  stReq.pvUser = pstC;
  (void)dm_link_request(&stReq);
  return;
}

static void yw__ipc_on_voice_secure(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  yw_vp_ipc_ctx_st *pstC = (yw_vp_ipc_ctx_st *)pvUser;
  uint8 au8Buf[64];
  dm_tlv_wr_st stWr;
  dm_link_req_opt_st stReq;

  pstC->iSecureOk = (YW_ERR_SECURE_FIELD == pstResp->i32Status) ? 1 : 0;
  if (DM_TRUE == pstC->bHasIme)
  {
    /* 先由会话 102 获焦并起录，随后注入会话 101 乱序失焦校验 P0-1 不误杀录音 */
    dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 102u);
    (void)dm_tlv_put_u8(&stWr, YW_T_FOCUS_GAIN, 1u);
    (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, 0u);
    memset(&stReq, 0, sizeof(stReq));
    stReq.u64ConnID = pstC->u64Conn;
    stReq.u16OpID = YW_OP_IME_FOCUS_CHANGED;
    stReq.u32TimeoutMs = 3000u;
    stReq.pvData = au8Buf;
    stReq.u32Len = (uint32)dm_tlv_wr_len(&stWr);
    stReq.pfOnResp = yw__ipc_on_ooo_focus_gain;
    stReq.pvUser = pstC;
    (void)dm_link_request(&stReq);
    return;
  }

  pstC->iOooFocusPreservedOk = 1;
  pstC->iSelfBlurPreservedOk = 1;
  pstC->iSecureCancelOk = 1;
  memset(&stReq, 0, sizeof(stReq));
  stReq.u64ConnID = pstC->u64Conn;
  stReq.u16OpID = YW_OP_MODEL_LIST;
  stReq.u32TimeoutMs = 3000u;
  stReq.pfOnResp = yw__ipc_on_model_list;
  stReq.pvUser = pstC;
  (void)dm_link_request(&stReq);
  return;
}

static void yw__ipc_on_focus_done(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  yw_vp_ipc_ctx_st *pstC = (yw_vp_ipc_ctx_st *)pvUser;
  uint8 au8Buf[64];
  dm_tlv_wr_st stWr;
  dm_link_req_opt_st stReq;

  pstC->iFocusSecureOk = (DM_SUCCESS == pstResp->i32Status) ? 1 : 0;

  /* P0-2：不带 YW_T_SECURE_FIELD（或显式传 0），仅靠 FOCUS_CHANGED(secure=1) 联动仍必返
   * YW_ERR_SECURE_FIELD */
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 77u);
  (void)dm_tlv_put_u8(&stWr, YW_T_TRIGGER_MODE, 1u);
  (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, 0u);

  memset(&stReq, 0, sizeof(stReq));
  stReq.u64ConnID = pstC->u64Conn;
  stReq.u16OpID = YW_OP_VOICE_START;
  stReq.u32TimeoutMs = 3000u;
  stReq.pvData = au8Buf;
  stReq.u32Len = (uint32)dm_tlv_wr_len(&stWr);
  stReq.pfOnResp = yw__ipc_on_voice_secure;
  stReq.pvUser = pstC;
  (void)dm_link_request(&stReq);
  return;
}

static void yw__ipc_on_conn(dm_in dm_link_conn_ev_et eEv, dm_in dm_conn_id_t u64Cid, dm_in int iErr,
                            dm_io void *pvUser)
{
  yw_vp_ipc_ctx_st *pstC = (yw_vp_ipc_ctx_st *)pvUser;
  uint8 au8Buf[64];
  dm_tlv_wr_st stWr;
  dm_link_req_opt_st stReq;

  (void)iErr;
  if ((DM_LINK_EV_OPEN != eEv) || (dm_link_conn_user_get(u64Cid) != (void *)7))
  {
    return;
  }
  pstC->u64Conn = u64Cid;
  if (DM_TRUE == pstC->bHasIme)
  {
    dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 77u);
    (void)dm_tlv_put_u8(&stWr, YW_T_FOCUS_GAIN, 1u);
    (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, 1u);

    memset(&stReq, 0, sizeof(stReq));
    stReq.u64ConnID = u64Cid;
    stReq.u16OpID = YW_OP_IME_FOCUS_CHANGED;
    stReq.u32TimeoutMs = 3000u;
    stReq.pvData = au8Buf;
    stReq.u32Len = (uint32)dm_tlv_wr_len(&stWr);
    stReq.pfOnResp = yw__ipc_on_focus_done;
    stReq.pvUser = pstC;
    (void)dm_link_request(&stReq);
    return;
  }

  pstC->iFocusSecureOk = 1;
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 77u);
  (void)dm_tlv_put_u8(&stWr, YW_T_TRIGGER_MODE, 1u);
  (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, 1u);

  memset(&stReq, 0, sizeof(stReq));
  stReq.u64ConnID = u64Cid;
  stReq.u16OpID = YW_OP_VOICE_START;
  stReq.u32TimeoutMs = 3000u;
  stReq.pvData = au8Buf;
  stReq.u32Len = (uint32)dm_tlv_wr_len(&stWr);
  stReq.pfOnResp = yw__ipc_on_voice_secure;
  stReq.pvUser = pstC;
  (void)dm_link_request(&stReq);
  return;
}

static void yw__test_voice_ipc_daemon(dm_in const char *pcRimeDir)
{
  char acTmp[256] = {0};
  char acDir[512] = {0};
  char acSock[576] = {0};
  size_t uLen = sizeof(acTmp);
  yw_daemon_opt_st stOpt;
  yw_vp_ipc_ctx_st stCtx;

  YW_CHECK(0 == dm_os_tmpdir(acTmp, &uLen));
  (void)snprintf(acDir, sizeof(acDir), "%s/yiwei_w2b_vp_ipc_%d", acTmp, (int)dm_os_getpid());
  (void)dm_fs_rm_rf(acDir);
#if defined(_WIN32)
  (void)snprintf(acSock, sizeof(acSock), "\\\\.\\pipe\\yiwei_vp_ipc_%d", (int)dm_os_getpid());
#else
  (void)snprintf(acSock, sizeof(acSock), "%s/yiwei.sock", acDir);
#endif

  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pcDataDir = acDir;
  stOpt.pcIpcPath = acSock;
  stOpt.pcRimeSharedDir = pcRimeDir;
  stOpt.bInstallSignals = DM_FALSE;
  stOpt.bStartUpdaterSchedule = DM_FALSE;

  memset(&stCtx, 0, sizeof(stCtx));
  stCtx.bHasIme = ((NULL != pcRimeDir) && ('\0' != pcRimeDir[0])) ? DM_TRUE : DM_FALSE;
  YW_CHECK(DM_SUCCESS == yw_daemon_start(&stOpt, &stCtx.pstDaemon));
  {
    yw_audio_backend_st stBe;
    memset(&stBe, 0, sizeof(stBe));
    stBe.pfOpen = yw__fake_audio_open;
    stBe.pfStart = yw__fake_audio_start;
    stBe.pfStopClose = yw__fake_audio_stop;
    (void)yw_audio_cap_set_backend(yw_daemon_audio_cap(stCtx.pstDaemon), &stBe);
  }
  dm_link_conn_cb_set(yw__ipc_on_conn, &stCtx);
#if defined(_WIN32)
  dm_sleep(25u);
#endif
  YW_CHECK(DM_SUCCESS == dm_link_dial(DM_LINK_PROTO_IPC, acSock, 0u, (void *)7));
  YW_CHECK(0 == yw_daemon_run(stCtx.pstDaemon));
  yw_daemon_destroy(stCtx.pstDaemon);

  YW_CHECK(1 == stCtx.iFocusSecureOk);
  YW_CHECK(1 == stCtx.iSecureOk);
  YW_CHECK(1 == stCtx.iOooFocusPreservedOk);
  YW_CHECK(1 == stCtx.iSelfBlurPreservedOk);
  YW_CHECK(1 == stCtx.iSecureCancelOk);
  YW_CHECK(1 == stCtx.iListOk);
  YW_CHECK(1 == stCtx.iVerifyAsyncOk);
  (void)dm_fs_rm_rf(acDir);
  return;
}

typedef struct yw_stream_auto_ctx
{
  uint32 u32ResetCnt;
  uint32 u32FeedCnt;
  const char *pcSeg1;
  const char *pcSeg2;
} yw_stream_auto_ctx_st;

static int yw__stream_auto_feed(dm_in const yw_asr_stream_chunk_st *pstChunk, dm_out char *pcOut,
                                dm_in size_t uCap, dm_io void *pvCtx)
{
  yw_stream_auto_ctx_st *pstC = (yw_stream_auto_ctx_st *)pvCtx;

  (void)pstChunk;
  pstC->u32FeedCnt++;
  if (0u == pstC->u32ResetCnt)
  {
    (void)snprintf(pcOut, uCap, "%s", (NULL != pstC->pcSeg1) ? pstC->pcSeg1 : "");
  }
  else
  {
    (void)snprintf(pcOut, uCap, "%s", (NULL != pstC->pcSeg2) ? pstC->pcSeg2 : "");
  }
  return DM_SUCCESS;
}

static void yw__stream_auto_reset(dm_in uint64 u64UtterID, dm_io void *pvCtx)
{
  yw_stream_auto_ctx_st *pstC = (yw_stream_auto_ctx_st *)pvCtx;

  (void)u64UtterID;
  pstC->u32ResetCnt++;
  return;
}

typedef struct yw_stream_trace
{
  uint32 u32RecFinalCnt;
  uint32 u32RecPreviewCnt;
  int iDone;
  int32 i32FinalWarn;
  char acFirstRecFinal[512];
  char acLastRecFinal[512];
  char acLastRecPreview[512];
  char acEndFinal[512];
} yw_stream_trace_st;

static void yw__on_stream_trace(dm_in const yw_voice_ev_st *pstEv, dm_io void *pvUser)
{
  yw_stream_trace_st *pstT = (yw_stream_trace_st *)pvUser;

  if (YW_VST_REC == pstEv->eState)
  {
    if ((NULL != pstEv->pcFinalText) && ('\0' != pstEv->pcFinalText[0]))
    {
      pstT->u32RecFinalCnt++;
      if (1u == pstT->u32RecFinalCnt)
      {
        (void)snprintf(pstT->acFirstRecFinal, sizeof(pstT->acFirstRecFinal), "%s",
                       pstEv->pcFinalText);
      }
      (void)snprintf(pstT->acLastRecFinal, sizeof(pstT->acLastRecFinal), "%s", pstEv->pcFinalText);
    }
    else if ((NULL != pstEv->pcRawPreview) && ('\0' != pstEv->pcRawPreview[0]))
    {
      pstT->u32RecPreviewCnt++;
      (void)snprintf(pstT->acLastRecPreview, sizeof(pstT->acLastRecPreview), "%s",
                     pstEv->pcRawPreview);
    }
  }
  else if (YW_VST_IDLE == pstEv->eState)
  {
    pstT->i32FinalWarn = pstEv->i32WarnCode;
    (void)snprintf(pstT->acEndFinal, sizeof(pstT->acEndFinal), "%s",
                   (NULL != pstEv->pcFinalText) ? pstEv->pcFinalText : "");
    pstT->iDone = 1;
  }
  return;
}

static void yw__test_streaming_auto_segment(void)
{
  char acRoot[512] = {0};
  char acModelDir[576] = {0};
  yw_manifest_t *pstMf = NULL;
  yw_audio_cap_t *pstAudio = NULL;
  yw_asr_svc_t *pstAsr = NULL;
  yw_voice_pipe_t *pstPipe = NULL;
  yw_audio_backend_st stAudioBe;
  yw_asr_backend_st stAsrBe;
  yw_stream_auto_ctx_st stStreamCtx;
  yw_voice_pipe_opt_st stOpt;
  yw_stream_trace_st stTrace;
  uint64 u64Utter = 0u;
  uint32 u32I = 0u;
  /* 超过 80 个中文字符触发连续说话自动分段直出 */
  const char *pcLongSeg =
      "一二三四五六七八九十一二三四五六七八九十一二三四五六七八九十一二三四五六七八九十"
      "一二三四五六七八九十一二三四五六七八九十一二三四五六七八九十一二三四五六七八九十甲乙";

  {
    char acTmp[256] = {0};
    size_t uTmpLen = sizeof(acTmp);
    YW_CHECK(0 == dm_os_tmpdir(acTmp, &uTmpLen));
    (void)snprintf(acRoot, sizeof(acRoot), "%s/yiwei_vp_stream_%d", acTmp, (int)dm_os_getpid());
    (void)dm_fs_rm_rf(acRoot);
    YW_CHECK(DM_OK == dm_fs_mkdir_p(acRoot, 0700));
  }
  (void)snprintf(acModelDir, sizeof(acModelDir), "%s/models", acRoot);
  YW_CHECK(DM_OK == dm_fs_mkdir_p(acModelDir, 0700));
  pstMf = yw__create_verified_manifest(acModelDir);

  YW_CHECK(DM_SUCCESS == yw_audio_cap_create(&pstAudio));
  memset(&stAudioBe, 0, sizeof(stAudioBe));
  stAudioBe.pfOpen = yw__fake_audio_open;
  stAudioBe.pfStart = yw__fake_audio_start;
  stAudioBe.pfStopClose = yw__fake_audio_stop;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_backend(pstAudio, &stAudioBe));

  YW_CHECK(DM_SUCCESS == yw_asr_svc_create(pstMf, &pstAsr));
  memset(&stStreamCtx, 0, sizeof(stStreamCtx));
  stStreamCtx.pcSeg1 = pcLongSeg;
  stStreamCtx.pcSeg2 = "后续新段尾句";
  memset(&stAsrBe, 0, sizeof(stAsrBe));
  stAsrBe.pfLoad = yw__fake_asr_load;
  stAsrBe.pfTranscribe = yw__fake_asr_transcribe;
  stAsrBe.pfUnload = yw__fake_asr_unload;
  stAsrBe.pfStreamFeed = yw__stream_auto_feed;
  stAsrBe.pfStreamReset = yw__stream_auto_reset;
  stAsrBe.pvBackendCtx = &stStreamCtx;
  YW_CHECK(DM_SUCCESS == yw_asr_svc_set_backend(pstAsr, &stAsrBe));
  YW_CHECK(DM_TRUE == yw_asr_svc_has_streaming(pstAsr));

  memset(&stTrace, 0, sizeof(stTrace));
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pstAudio = pstAudio;
  stOpt.pstAsr = pstAsr;
  stOpt.bVoiceEnabled = DM_TRUE;
  stOpt.pfOnEv = yw__on_stream_trace;
  stOpt.pvUser = &stTrace;
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_create(&stOpt, &pstPipe));

  /* 1) >= 80 字连续说话：不断麦自动切段，REC 态持续在线并吐出第一段原文 */
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_start(pstPipe, 200u, 1u, &u64Utter));
  for (u32I = 0u; (u32I < 120u) && (0u == stTrace.u32RecFinalCnt); u32I++)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    dm_sleep(10u);
  }
  YW_CHECK(YW_VST_REC == yw_voice_pipe_state_get(pstPipe));
  YW_CHECK(stTrace.u32RecFinalCnt >= 1u);
  YW_CHECK(stStreamCtx.u32ResetCnt >= 1u);
  YW_CHECK(0 == strcmp(stTrace.acFirstRecFinal, pcLongSeg));

  /* 2) 停录收尾：输出第二段尾句并回到 IDLE */
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_stop(pstPipe, u64Utter));
  yw__spin_flag(&stTrace.iDone, 300u);
  YW_CHECK(1 == stTrace.iDone);
  YW_CHECK(0 == stTrace.i32FinalWarn);
  YW_CHECK(0 == strcmp(stTrace.acEndFinal, "后续新段尾句"));

  yw_voice_pipe_destroy(pstPipe);
  yw_asr_svc_destroy(pstAsr);
  yw_audio_cap_destroy(pstAudio);
  yw_manifest_destroy(pstMf);
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  (void)dm_fs_rm_rf(acRoot);
  return;
}

static int g_iSilenceTestMute = 0;

static void yw__silence_audio_feed(dm_io void *pvArg)
{
  yw_fake_audio_dev_st *pstDev = (yw_fake_audio_dev_st *)pvArg;
  int16 ai16Buf[1600];
  int iMute = g_iSilenceTestMute;
  uint32 u32I = 0u;

  memset(ai16Buf, 0, sizeof(ai16Buf));
  if (0 == iMute)
  {
    for (u32I = 0u; u32I < 1600u; u32I++)
    {
      ai16Buf[u32I] = (0u == ((u32I / 8u) % 2u)) ? 4000 : -4000;
    }
    /* 若非静音模式，先高速灌流 65s 语音验证超过 60s 绝不硬截断，再持续喂帧直到 stop/cancel */
    for (u32I = 0u; (u32I < 650u) && (0 == yw__fake_audio_should_stop(pstDev)); u32I++)
    {
      pstDev->pfOnPcm(ai16Buf, 1600u, pstDev->pvSink);
      if (0u == ((u32I + 1u) % 64u))
      {
        dm_sleep(1u);
      }
    }
    while (0 == yw__fake_audio_should_stop(pstDev))
    {
      pstDev->pfOnPcm(ai16Buf, 1600u, pstDev->pvSink);
      dm_sleep(10u);
    }
  }
  else
  {
    while (0 == yw__fake_audio_should_stop(pstDev))
    {
      pstDev->pfOnPcm(ai16Buf, 1600u, pstDev->pvSink);
      dm_sleep(10u);
    }
  }
  return;
}

static int yw__silence_audio_start(dm_io void *pvDev)
{
  yw_fake_audio_dev_st *pstDev = (yw_fake_audio_dev_st *)pvDev;
  return (0 == dm_thread_create(&pstDev->stThread, yw__silence_audio_feed, pstDev)) ? DM_SUCCESS
                                                                                    : DM_FAILD;
}

static void yw__test_long_speech_and_silence_autostop(void)
{
  char acRoot[320] = {0};
  char acModelDir[384] = {0};
  yw_manifest_t *pstMf = NULL;
  yw_audio_cap_t *pstAudio = NULL;
  yw_asr_svc_t *pstAsr = NULL;
  yw_voice_pipe_t *pstPipe = NULL;
  yw_audio_backend_st stAudioBe;
  yw_asr_backend_st stAsrBe;
  yw_fake_asr_ctx_st stAsrCtx;
  yw_voice_pipe_opt_st stOpt;
  yw_stream_trace_st stTrace;
  uint64 u64Utter = 0u;
  uint32 u32I = 0u;

  /* 契约常量核验：30 分钟兜底、120s 连续静音自动停麦 */
  YW_CHECK(1800u == YW_VOICE_MAX_SEC);
  YW_CHECK(120000u == YW_VOICE_SILENCE_STOP_MS);

  {
    char acTmp[256] = {0};
    size_t uTmpLen = sizeof(acTmp);
    YW_CHECK(0 == dm_os_tmpdir(acTmp, &uTmpLen));
    (void)snprintf(acRoot, sizeof(acRoot), "%s/yiwei_vp_sil_%d", acTmp, (int)dm_os_getpid());
    (void)dm_fs_rm_rf(acRoot);
    YW_CHECK(DM_OK == dm_fs_mkdir_p(acRoot, 0700));
  }
  (void)snprintf(acModelDir, sizeof(acModelDir), "%s/models", acRoot);
  YW_CHECK(DM_OK == dm_fs_mkdir_p(acModelDir, 0700));
  pstMf = yw__create_verified_manifest(acModelDir);

  YW_CHECK(DM_SUCCESS == yw_audio_cap_create(&pstAudio));
  memset(&stAudioBe, 0, sizeof(stAudioBe));
  stAudioBe.pfOpen = yw__fake_audio_open;
  stAudioBe.pfStart = yw__silence_audio_start;
  stAudioBe.pfStopClose = yw__fake_audio_stop;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_backend(pstAudio, &stAudioBe));

  YW_CHECK(DM_SUCCESS == yw_asr_svc_create(pstMf, &pstAsr));
  memset(&stAsrCtx, 0, sizeof(stAsrCtx));
  (void)snprintf(stAsrCtx.acRawOut, sizeof(stAsrCtx.acRawOut), "长语音不断麦测试");
  memset(&stAsrBe, 0, sizeof(stAsrBe));
  stAsrBe.pfLoad = yw__fake_asr_load;
  stAsrBe.pfTranscribe = yw__fake_asr_transcribe;
  stAsrBe.pfUnload = yw__fake_asr_unload;
  stAsrBe.pvBackendCtx = &stAsrCtx;
  YW_CHECK(DM_SUCCESS == yw_asr_svc_set_backend(pstAsr, &stAsrBe));

  memset(&stTrace, 0, sizeof(stTrace));
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pstAudio = pstAudio;
  stOpt.pstAsr = pstAsr;
  stOpt.bVoiceEnabled = DM_TRUE;
  stOpt.u32SilenceStopMs = 200u; /* 缩时验证连续静音自动收麦 */
  stOpt.pfOnEv = yw__on_stream_trace;
  stOpt.pvUser = &stTrace;
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_create(&stOpt, &pstPipe));

  /* 1) 持续有声灌流超 60s（65s 样本）：绝不硬截断，状态机保持 REC 且不误触发静音收麦 */
  g_iSilenceTestMute = 0;
  dm_update_time(dm_default_loop());
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_start(pstPipe, 300u, 1u, &u64Utter));
  for (u32I = 0u; u32I < 35u; u32I++)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    dm_sleep(10u);
  }
  YW_CHECK(YW_VST_REC == yw_voice_pipe_state_get(pstPipe));
  YW_CHECK(0 == stTrace.iDone);
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_cancel(pstPipe, u64Utter));

  /* 2) 忘关麦连续静音 >= u32SilenceStopMs（200ms 模拟 60s）：自动触发停麦并归位 IDLE */
  memset(&stTrace, 0, sizeof(stTrace));
  g_iSilenceTestMute = 1;
  dm_update_time(dm_default_loop());
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_start(pstPipe, 301u, 1u, &u64Utter));
  for (u32I = 0u; (u32I < 80u) && (0 == stTrace.iDone); u32I++)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    dm_sleep(10u);
  }
  YW_CHECK(1 == stTrace.iDone);
  YW_CHECK(YW_VST_IDLE == yw_voice_pipe_state_get(pstPipe));

  yw_voice_pipe_destroy(pstPipe);
  yw_asr_svc_destroy(pstAsr);
  yw_audio_cap_destroy(pstAudio);
  yw_manifest_destroy(pstMf);
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  (void)dm_fs_rm_rf(acRoot);
  return;
}

static void yw__test_preview_period_and_ephemeral_hotwords(void)
{
  char acRoot[320];
  char acModelDir[384];
  char acHwPath[384];
  yw_manifest_t *pstMf = NULL;
  yw_audio_cap_t *pstAudio = NULL;
  yw_asr_svc_t *pstAsr = NULL;
  yw_hotword_t *pstHw = NULL;
  yw_voice_pipe_t *pstPipe = NULL;
  yw_audio_backend_st stAudioBe;
  yw_asr_backend_st stAsrBe;
  yw_fake_asr_ctx_st stAsrCtx;
  yw_voice_pipe_opt_st stOpt;
  yw_stream_trace_st stTrace;
  uint64 u64Utter = 0u;
  uint32 u32I = 0u;
  uint32 u32CommaCnt = 0u;
  const char *pcP = NULL;
  static const char *const s_apcBaseHw[12] = {"Base1", "Base2",  "Base3",  "Base4",
                                              "Base5", "Base6",  "Base7",  "Base8",
                                              "Base9", "Base10", "Base11", "Base12"};

  /* 1) 验证预览周期为 ~1.2s (36 ticks)，两段式静音停顿切段为短段 890ms / 中长段 760ms */
  YW_CHECK(1200u == YW_VOICE_PREVIEW_MS);
  YW_CHECK(890u == YW_VOICE_SEG_PAUSE_MS);
  YW_CHECK(760u == YW_VOICE_SEG_PAUSE_LONG_MS);

  {
    char acTmp[256] = {0};
    size_t uTmpLen = sizeof(acTmp);
    YW_CHECK(0 == dm_os_tmpdir(acTmp, &uTmpLen));
    (void)snprintf(acRoot, sizeof(acRoot), "%s/yiwei_vp_hw_%d", acTmp, (int)dm_os_getpid());
    (void)dm_fs_rm_rf(acRoot);
    YW_CHECK(DM_OK == dm_fs_mkdir_p(acRoot, 0700));
  }
  (void)snprintf(acModelDir, sizeof(acModelDir), "%s/models", acRoot);
  (void)snprintf(acHwPath, sizeof(acHwPath), "%s/hotwords.json", acRoot);
  YW_CHECK(DM_OK == dm_fs_mkdir_p(acModelDir, 0700));
  pstMf = yw__create_verified_manifest(acModelDir);

  YW_CHECK(DM_SUCCESS == yw_hotword_create(acHwPath, &pstHw));
  for (u32I = 0u; u32I < 12u; u32I++)
  {
    YW_CHECK(DM_SUCCESS == yw_hotword_upsert(pstHw, s_apcBaseHw[u32I], NULL));
  }

  YW_CHECK(DM_SUCCESS == yw_audio_cap_create(&pstAudio));
  memset(&stAudioBe, 0, sizeof(stAudioBe));
  stAudioBe.pfOpen = yw__fake_audio_open;
  stAudioBe.pfStart = yw__fake_audio_start;
  stAudioBe.pfStopClose = yw__fake_audio_stop;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_backend(pstAudio, &stAudioBe));

  YW_CHECK(DM_SUCCESS == yw_asr_svc_create(pstMf, &pstAsr));
  memset(&stAsrCtx, 0, sizeof(stAsrCtx));
  (void)snprintf(stAsrCtx.acRawOut, sizeof(stAsrCtx.acRawOut), "%s", "测试上下文热词");
  memset(&stAsrBe, 0, sizeof(stAsrBe));
  stAsrBe.pfLoad = yw__fake_asr_load;
  stAsrBe.pfTranscribe = yw__fake_asr_transcribe;
  stAsrBe.pfUnload = yw__fake_asr_unload;
  stAsrBe.pvBackendCtx = &stAsrCtx;
  YW_CHECK(DM_SUCCESS == yw_asr_svc_set_backend(pstAsr, &stAsrBe));

  memset(&stTrace, 0, sizeof(stTrace));
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pstAudio = pstAudio;
  stOpt.pstAsr = pstAsr;
  stOpt.pstHotword = pstHw;
  stOpt.bVoiceEnabled = DM_TRUE;
  stOpt.pfOnEv = yw__on_stream_trace;
  stOpt.pvUser = &stTrace;
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_create(&stOpt, &pstPipe));

  /* 2) 临时借词 8 个 + 持久化热词 12 个 -> 合并去重总词数硬限 <= 15 且包含临时词 */
  g_iFakeAudioPauseAfterSpeech = 0;
  yw_voice_pipe_set_ephemeral_hotwords(pstPipe,
                                       "F20,BotFlow,kqueue,DM_simple,Qwen3-ASR,Ctx6,Ctx7,Ctx8");
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_start(pstPipe, 400u, 1u, &u64Utter));
  dm_sleep(80u);
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_stop(pstPipe, u64Utter));
  for (u32I = 0u; (u32I < 100u) && (0 == stTrace.iDone); u32I++)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    dm_sleep(10u);
  }
  YW_CHECK(1 == stTrace.iDone);
  YW_CHECK(NULL != strstr(stAsrCtx.acLastHotwords, "F20"));
  YW_CHECK(NULL != strstr(stAsrCtx.acLastHotwords, "BotFlow"));
  YW_CHECK(NULL != strstr(stAsrCtx.acLastHotwords, "Qwen3-ASR"));
  for (pcP = stAsrCtx.acLastHotwords; '\0' != *pcP; pcP++)
  {
    if (',' == *pcP)
    {
      u32CommaCnt++;
    }
  }
  YW_CHECK((u32CommaCnt + 1u) <= YW_ASR_HOTWORD_MAX_ITEMS);

  /* 3) 说完即忘：下一句未传临时热词时，绝不残留上一句的临时词（也不写入持久化热词表） */
  memset(&stTrace, 0, sizeof(stTrace));
  stAsrCtx.acLastHotwords[0] = '\0';
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_start(pstPipe, 400u, 1u, &u64Utter));
  dm_sleep(80u);
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_stop(pstPipe, u64Utter));
  for (u32I = 0u; (u32I < 100u) && (0 == stTrace.iDone); u32I++)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    dm_sleep(10u);
  }
  YW_CHECK(1 == stTrace.iDone);
  YW_CHECK(NULL == strstr(stAsrCtx.acLastHotwords, "BotFlow"));
  YW_CHECK(NULL != strstr(stAsrCtx.acLastHotwords, "Base1"));

  yw_voice_pipe_destroy(pstPipe);
  yw_asr_svc_destroy(pstAsr);
  yw_audio_cap_destroy(pstAudio);
  yw_hotword_destroy(pstHw);
  yw_manifest_destroy(pstMf);
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  (void)dm_fs_rm_rf(acRoot);
  return;
}

static void yw__test_list_newline_normalization(void)
{
  char acOut[512];
  bool_t bInList = DM_FALSE;
  uint8 u8LastOrd = 0u;

  /* 1) 单段内：第一个…第二个… 自动插 \n */
  memset(acOut, 0, sizeof(acOut));
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_format_list_newlines("第一个，嗯，换行不好使。第二个。",
                                                            &bInList, &u8LastOrd, acOut,
                                                            sizeof(acOut)));
  YW_CHECK(DM_TRUE == bInList);
  YW_CHECK(2u == u8LastOrd);
  YW_CHECK(0 == strcmp(acOut, "第一个，嗯，换行不好使。\n第二个。"));

  /* 2) 单段内：首先/其次/最后 连续分点自动换行 */
  bInList = DM_FALSE;
  u8LastOrd = 0u;
  YW_CHECK(DM_SUCCESS ==
           yw_voice_pipe_format_list_newlines("首先，查日志。其次，改代码。最后，跑测试。",
                                              &bInList, &u8LastOrd, acOut, sizeof(acOut)));
  YW_CHECK(0 == strcmp(acOut, "首先，查日志。\n其次，改代码。\n最后，跑测试。"));

  /* 3) 跨分段连续状态：第 1 段「第一个…」，停顿 >1.2s 后第 2 段「第二个。」段首自动补 \n */
  bInList = DM_FALSE;
  u8LastOrd = 0u;
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_format_list_newlines("第一个，嗯，换行不好使。", &bInList,
                                                            &u8LastOrd, acOut, sizeof(acOut)));
  YW_CHECK(0 == strcmp(acOut, "第一个，嗯，换行不好使。"));
  YW_CHECK((DM_TRUE == bInList) && (1u == u8LastOrd));
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_format_list_newlines("第二个。", &bInList, &u8LastOrd, acOut,
                                                            sizeof(acOut)));
  YW_CHECK(0 == strcmp(acOut, "\n第二个。"));
  YW_CHECK(2u == u8LastOrd);
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_format_list_newlines("第三点：收尾。", &bInList, &u8LastOrd,
                                                            acOut, sizeof(acOut)));
  YW_CHECK(0 == strcmp(acOut, "\n第三点：收尾。"));

  /* 4) 跨分段阿拉伯序号 1. -> 2. 及已有换行防双空行 */
  bInList = DM_FALSE;
  u8LastOrd = 0u;
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_format_list_newlines("1. 打开终端。", &bInList, &u8LastOrd,
                                                            acOut, sizeof(acOut)));
  YW_CHECK(0 == strcmp(acOut, "1. 打开终端。"));
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_format_list_newlines("2. 运行门禁。", &bInList, &u8LastOrd,
                                                            acOut, sizeof(acOut)));
  YW_CHECK(0 == strcmp(acOut, "\n2. 运行门禁。"));

  bInList = DM_FALSE;
  u8LastOrd = 0u;
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_format_list_newlines("第一，打开。\n第二，关闭。", &bInList,
                                                            &u8LastOrd, acOut, sizeof(acOut)));
  YW_CHECK(0 == strcmp(acOut, "第一，打开。\n第二，关闭。"));

  /* 5) 防误伤正常句：第一名 / 第二天 / 小数 1.8 / 孤立「最后」绝不乱换行 */
  bInList = DM_FALSE;
  u8LastOrd = 0u;
  YW_CHECK(DM_SUCCESS ==
           yw_voice_pipe_format_list_newlines("我是第一名，明天第二天见，耗时 1.8 秒，最后回家。",
                                              &bInList, &u8LastOrd, acOut, sizeof(acOut)));
  YW_CHECK(DM_FALSE == bInList);
  YW_CHECK(0 == strcmp(acOut, "我是第一名，明天第二天见，耗时 1.8 秒，最后回家。"));
  return;
}

typedef struct yw_seg_seq_trace
{
  uint32 u32NonFinalWithSeq;
  uint32 u32FinalCnt;
  uint32 au32FinalSeqs[8];
  int iDone;
} yw_seg_seq_trace_st;

static void yw__on_seg_seq_ev(dm_in const yw_voice_ev_st *pstEv, dm_io void *pvUser)
{
  yw_seg_seq_trace_st *pstT = (yw_seg_seq_trace_st *)pvUser;

  if ((NULL != pstEv->pcFinalText) && ('\0' != pstEv->pcFinalText[0]))
  {
    if (pstT->u32FinalCnt < 8u)
    {
      pstT->au32FinalSeqs[pstT->u32FinalCnt] = pstEv->u32SegSeq;
    }
    pstT->u32FinalCnt++;
  }
  else if (0u != pstEv->u32SegSeq)
  {
    pstT->u32NonFinalWithSeq++;
  }
  if (YW_VST_IDLE == pstEv->eState)
  {
    pstT->iDone = 1;
  }
  return;
}

typedef struct yw_multi_seg_ctx
{
  uint32 u32ResetCnt;
  const char *apcSegs[3];
} yw_multi_seg_ctx_st;

static int yw__multi_seg_feed(dm_in const yw_asr_stream_chunk_st *pstChunk, dm_out char *pcOut,
                              dm_in size_t uCap, dm_io void *pvCtx)
{
  yw_multi_seg_ctx_st *pstC = (yw_multi_seg_ctx_st *)pvCtx;
  uint32 u32Idx = (pstC->u32ResetCnt < 3u) ? pstC->u32ResetCnt : 2u;

  (void)pstChunk;
  (void)snprintf(pcOut, uCap, "%s", pstC->apcSegs[u32Idx]);
  return DM_SUCCESS;
}

static void yw__multi_seg_reset(dm_in uint64 u64UtterID, dm_io void *pvCtx)
{
  yw_multi_seg_ctx_st *pstC = (yw_multi_seg_ctx_st *)pvCtx;

  (void)u64UtterID;
  pstC->u32ResetCnt++;
  return;
}

/* TC-L1-01: 多段语音 u32SegSeq 单调递增 (1,2,3) 与跨句复位 + 非落字事件恒为 0 */
static void yw__test_seg_seq_monotonic(void)
{
  char acTmp[256] = {0};
  char acRoot[512] = {0};
  char acModelDir[576] = {0};
  size_t uTmpLen = sizeof(acTmp);
  yw_manifest_t *pstMf = NULL;
  yw_audio_cap_t *pstAudio = NULL;
  yw_asr_svc_t *pstAsr = NULL;
  yw_voice_pipe_t *pstPipe = NULL;
  yw_audio_backend_st stAudioBe;
  yw_asr_backend_st stAsrBe;
  yw_multi_seg_ctx_st stCtx;
  yw_voice_pipe_opt_st stOpt;
  yw_seg_seq_trace_st stTrace;
  uint64 u64Utter1 = 0u;
  uint64 u64Utter2 = 0u;
  uint32 u32I = 0u;
  const char *pcLong1 =
      "甲一二三四五六七八九十甲一二三四五六七八九十甲一二三四五六七八九十甲一二三四五六七八九十"
      "甲一二三四五六七八九十甲一二三四五六七八九十甲一二三四五六七八九十甲一二三四五六七八九十一";
  const char *pcLong2 =
      "乙一二三四五六七八九十乙一二三四五六七八九十乙一二三四五六七八九十乙一二三四五六七八九十"
      "乙一二三四五六七八九十乙一二三四五六七八九十乙一二三四五六七八九十乙一二三四五六七八九十二";

  YW_CHECK(0 == dm_os_tmpdir(acTmp, &uTmpLen));
  (void)snprintf(acRoot, sizeof(acRoot), "%s/yiwei_segseq_%d", acTmp, (int)dm_os_getpid());
  (void)dm_fs_rm_rf(acRoot);
  YW_CHECK(DM_OK == dm_fs_mkdir_p(acRoot, 0700));
  (void)snprintf(acModelDir, sizeof(acModelDir), "%s/models", acRoot);
  pstMf = yw__create_verified_manifest(acModelDir);

  YW_CHECK(DM_SUCCESS == yw_audio_cap_create(&pstAudio));
  memset(&stAudioBe, 0, sizeof(stAudioBe));
  stAudioBe.pfOpen = yw__fake_audio_open;
  stAudioBe.pfStart = yw__silence_audio_start;
  stAudioBe.pfStopClose = yw__fake_audio_stop;
  g_iSilenceTestMute = 0;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_backend(pstAudio, &stAudioBe));

  YW_CHECK(DM_SUCCESS == yw_asr_svc_create(pstMf, &pstAsr));
  memset(&stCtx, 0, sizeof(stCtx));
  stCtx.apcSegs[0] = pcLong1;
  stCtx.apcSegs[1] = pcLong2;
  stCtx.apcSegs[2] = "第三尾段";
  memset(&stAsrBe, 0, sizeof(stAsrBe));
  stAsrBe.pfLoad = yw__fake_asr_load;
  stAsrBe.pfTranscribe = yw__fake_asr_transcribe;
  stAsrBe.pfUnload = yw__fake_asr_unload;
  stAsrBe.pfStreamFeed = yw__multi_seg_feed;
  stAsrBe.pfStreamReset = yw__multi_seg_reset;
  stAsrBe.pvBackendCtx = &stCtx;
  YW_CHECK(DM_SUCCESS == yw_asr_svc_set_backend(pstAsr, &stAsrBe));

  memset(&stTrace, 0, sizeof(stTrace));
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pstAudio = pstAudio;
  stOpt.pstAsr = pstAsr;
  stOpt.bVoiceEnabled = DM_TRUE;
  stOpt.pfOnEv = yw__on_seg_seq_ev;
  stOpt.pvUser = &stTrace;
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_create(&stOpt, &pstPipe));

  /* 同一句产出 2 次自动切段 + 1 次停录尾段 -> u32SegSeq 严格为 1, 2, 3 */
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_start(pstPipe, 501u, 1u, &u64Utter1));
  for (u32I = 0u; (u32I < 200u) && (stTrace.u32FinalCnt < 2u); u32I++)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    dm_sleep(10u);
  }
  YW_CHECK(stTrace.u32FinalCnt >= 2u);
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_stop(pstPipe, u64Utter1));
  yw__spin_flag(&stTrace.iDone, 300u);
  YW_CHECK(1 == stTrace.iDone);
  YW_CHECK(0u == stTrace.u32NonFinalWithSeq);
  YW_CHECK(stTrace.u32FinalCnt >= 3u);
  YW_CHECK((1u == stTrace.au32FinalSeqs[0]) && (2u == stTrace.au32FinalSeqs[1]) &&
           (3u == stTrace.au32FinalSeqs[2]));

  /* 开启新句 u64Utter2：u32SegSeq 复位并从 1 重新计数 */
  memset(&stTrace, 0, sizeof(stTrace));
  stCtx.u32ResetCnt = 2u;
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_start(pstPipe, 501u, 1u, &u64Utter2));
  YW_CHECK(u64Utter2 == (u64Utter1 + 1u));
  dm_sleep(60u);
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_stop(pstPipe, u64Utter2));
  yw__spin_flag(&stTrace.iDone, 300u);
  YW_CHECK(1 == stTrace.iDone);
  YW_CHECK(0u == stTrace.u32NonFinalWithSeq);
  YW_CHECK((1u == stTrace.u32FinalCnt) && (1u == stTrace.au32FinalSeqs[0]));

  yw_voice_pipe_destroy(pstPipe);
  yw_asr_svc_destroy(pstAsr);
  yw_audio_cap_destroy(pstAudio);
  yw_manifest_destroy(pstMf);
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  (void)dm_fs_rm_rf(acRoot);
  return;
}

/* TC-L1-02 / TC-L1-03: 跨进程单写者 YW_T_SESSION_ID 仲裁、YW_T_STATE_SEQ 编码与跨会话密码框硬拒 */
typedef struct yw_sw_ipc_ctx
{
  yw_daemon_t *pstDaemon;
  dm_conn_id_t u64ImeConn;
  dm_conn_id_t u64TrayConn;
  int iImeSnapOk;
  int iTraySnapOk;
  int iCrossSecureRejected;
  int iVoiceStartFocusedOk;
  int iVoiceSidFocusedOk;
  int iVoiceSidBlurOk;
  int iVoiceSidDiscOk;
  int iSegSeqWireOk;
  int iStep;
  int iDone;
  uint64 u64LastUtter;
  uint64 u64LastVoiceSid;
  uint64 u64LastVoiceSegSeq;
  uint32 u32VoiceEvCnt;
  dm_timer_st stWaitTimer;
  uint8 u8WaitTimerInited;
} yw_sw_ipc_ctx_st;

static yw_sw_ipc_ctx_st *g_pstSwCtx = NULL;

static int yw__sw_on_voice_notify(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sw_ipc_ctx_st *pstC = g_pstSwCtx;
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  uint64 u64Sid = 9999u;
  uint64 u64Seq = 0u;
  int iHasSid = 0;

  if ((NULL == pstC) || (NULL == pstMsg) || (pstMsg->u64ConnID != pstC->u64TrayConn))
  {
    return DM_SUCCESS;
  }
  dm_tlv_rd_init(&stRd, pstMsg->pu8Data, (size_t)pstMsg->u32Len);
  while (1 == dm_tlv_next(&stRd, &stItem))
  {
    if (YW_T_SESSION_ID == stItem.u16Tag)
    {
      if (1 == dm_tlv_as_u64(&stItem, &u64Sid))
      {
        iHasSid = 1;
      }
    }
    else if (YW_T_STATE_SEQ == stItem.u16Tag)
    {
      (void)dm_tlv_as_u64(&stItem, &u64Seq);
    }
  }
  if (0 != iHasSid)
  {
    pstC->u64LastVoiceSid = u64Sid;
    pstC->u64LastVoiceSegSeq = u64Seq;
    pstC->u32VoiceEvCnt++;
  }
  return DM_SUCCESS;
}

static void yw__sw_send_focus(dm_in dm_conn_id_t u64Cid, dm_in uint64 u64Sid, dm_in uint8 u8Gain,
                              dm_in uint8 u8Secure, dm_in dm_link_resp_cb pfCb, dm_io void *pvU)
{
  uint8 au8Buf[64];
  dm_tlv_wr_st stWr;
  dm_link_req_opt_st stReq;

  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, u64Sid);
  (void)dm_tlv_put_u8(&stWr, YW_T_FOCUS_GAIN, u8Gain);
  (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, u8Secure);
  memset(&stReq, 0, sizeof(stReq));
  stReq.u64ConnID = u64Cid;
  stReq.u16OpID = YW_OP_IME_FOCUS_CHANGED;
  stReq.u32TimeoutMs = 3000u;
  stReq.pvData = au8Buf;
  stReq.u32Len = (uint32)dm_tlv_wr_len(&stWr);
  stReq.pfOnResp = pfCb;
  stReq.pvUser = pvU;
  (void)dm_link_request(&stReq);
  return;
}

static void yw__sw_send_voice_start(dm_in dm_conn_id_t u64Cid, dm_in uint64 u64Sid,
                                    dm_in dm_link_resp_cb pfCb, dm_io void *pvU)
{
  uint8 au8Buf[64];
  dm_tlv_wr_st stWr;
  dm_link_req_opt_st stReq;

  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, u64Sid);
  (void)dm_tlv_put_u8(&stWr, YW_T_TRIGGER_MODE, 1u);
  (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, 0u);
  memset(&stReq, 0, sizeof(stReq));
  stReq.u64ConnID = u64Cid;
  stReq.u16OpID = YW_OP_VOICE_START;
  stReq.u32TimeoutMs = 3000u;
  stReq.pvData = au8Buf;
  stReq.u32Len = (uint32)dm_tlv_wr_len(&stWr);
  stReq.pfOnResp = pfCb;
  stReq.pvUser = pvU;
  (void)dm_link_request(&stReq);
  return;
}

static void yw__sw_send_voice_cancel(dm_in dm_conn_id_t u64Cid, dm_in uint64 u64Sid,
                                     dm_in uint64 u64Utter, dm_in dm_link_resp_cb pfCb,
                                     dm_io void *pvU)
{
  uint8 au8Buf[64];
  dm_tlv_wr_st stWr;
  dm_link_req_opt_st stReq;

  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, u64Sid);
  (void)dm_tlv_put_u64(&stWr, YW_T_UTTER_ID, u64Utter);
  memset(&stReq, 0, sizeof(stReq));
  stReq.u64ConnID = u64Cid;
  stReq.u16OpID = YW_OP_VOICE_CANCEL;
  stReq.u32TimeoutMs = 3000u;
  stReq.pvData = au8Buf;
  stReq.u32Len = (uint32)dm_tlv_wr_len(&stWr);
  stReq.pfOnResp = pfCb;
  stReq.pvUser = pvU;
  (void)dm_link_request(&stReq);
  return;
}

static void yw__sw_on_step(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser);

static void yw__sw_on_disc_timer(dm_io dm_timer_st *pstT)
{
  yw_sw_ipc_ctx_st *pstC = (yw_sw_ipc_ctx_st *)pstT->data;

  if (NULL == pstC)
  {
    return;
  }
  pstC->u64LastVoiceSid = 9999u;
  pstC->iStep = 9;
  yw__sw_send_voice_start(pstC->u64TrayConn, 201u, yw__sw_on_step, pstC);
  return;
}

static void yw__sw_on_step(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  yw_sw_ipc_ctx_st *pstC = (yw_sw_ipc_ctx_st *)pvUser;
  yw_voice_pipe_t *pstVp = yw_daemon_voice_pipe(pstC->pstDaemon);

  if (0 == pstC->iStep)
  {
    pstC->iImeSnapOk = (DM_SUCCESS == pstResp->i32Status) ? 1 : 0;
    if ((1 == pstC->iImeSnapOk) && (1 == pstC->iTraySnapOk))
    {
      pstC->iStep = 1;
      yw__sw_send_focus(pstC->u64ImeConn, 101u, 1u, 1u, yw__sw_on_step, pstC);
    }
    return;
  }
  if (1 == pstC->iStep)
  {
    /* TC-L1-03: IME(101) 处于密码框 -> TRAY(201, secure=0) 发起语音必须被 YW_ERR_SECURE_FIELD 硬拒 */
    pstC->iStep = 2;
    yw__sw_send_voice_start(pstC->u64TrayConn, 201u, yw__sw_on_step, pstC);
    return;
  }
  if (2 == pstC->iStep)
  {
    pstC->iCrossSecureRejected =
        ((YW_ERR_SECURE_FIELD == pstResp->i32Status) && (YW_VST_IDLE == yw_voice_pipe_state_get(pstVp)))
            ? 1
            : 0;
    pstC->iStep = 3;
    yw__sw_send_focus(pstC->u64ImeConn, 101u, 1u, 0u, yw__sw_on_step, pstC);
    return;
  }
  if (3 == pstC->iStep)
  {
    /* TC-L1-02 ①: 切回非密码框 -> TRAY(201) 起录放行且广播 YW_T_SESSION_ID == 101 */
    pstC->u64LastVoiceSid = 9999u;
    pstC->u64LastVoiceSegSeq = 9999u;
    pstC->iStep = 4;
    yw__sw_send_voice_start(pstC->u64TrayConn, 201u, yw__sw_on_step, pstC);
    return;
  }
  if (4 == pstC->iStep)
  {
    pstC->iVoiceStartFocusedOk = (DM_SUCCESS == pstResp->i32Status) ? 1 : 0;
    pstC->iVoiceSidFocusedOk = (101u == pstC->u64LastVoiceSid) ? 1 : 0;
    pstC->iSegSeqWireOk = (0u == pstC->u64LastVoiceSegSeq) ? 1 : 0;
    pstC->iStep = 5;
    yw__sw_send_voice_cancel(pstC->u64TrayConn, 201u, 0u, yw__sw_on_step, pstC);
    return;
  }
  if (5 == pstC->iStep)
  {
    /* TC-L1-02 ②: IME(101) 失焦 gain=0 -> 广播 YW_T_SESSION_ID == 0 */
    pstC->iStep = 6;
    yw__sw_send_focus(pstC->u64ImeConn, 101u, 0u, 0u, yw__sw_on_step, pstC);
    return;
  }
  if (6 == pstC->iStep)
  {
    pstC->u64LastVoiceSid = 9999u;
    pstC->iStep = 7;
    yw__sw_send_voice_start(pstC->u64TrayConn, 201u, yw__sw_on_step, pstC);
    return;
  }
  if (7 == pstC->iStep)
  {
    pstC->iVoiceSidBlurOk =
        ((DM_SUCCESS == pstResp->i32Status) && (0u == pstC->u64LastVoiceSid)) ? 1 : 0;
    pstC->iStep = 8;
    yw__sw_send_voice_cancel(pstC->u64TrayConn, 201u, 0u, yw__sw_on_step, pstC);
    return;
  }
  if (8 == pstC->iStep)
  {
    /* TC-L1-02 ③: IME(101) 重新获焦后断开连接 -> 广播 YW_T_SESSION_ID == 0 */
    pstC->iStep = 81;
    yw__sw_send_focus(pstC->u64ImeConn, 101u, 1u, 0u, yw__sw_on_step, pstC);
    return;
  }
  if (81 == pstC->iStep)
  {
    dm_link_close(pstC->u64ImeConn);
    pstC->u64ImeConn = DM_CONN_ID_INVALID;
    if (0u != pstC->u8WaitTimerInited)
    {
      (void)dm_timer_start(&pstC->stWaitTimer, yw__sw_on_disc_timer, 60u, 0u);
    }
    return;
  }
  if (9 == pstC->iStep)
  {
    pstC->iVoiceSidDiscOk =
        ((DM_SUCCESS == pstResp->i32Status) && (0u == pstC->u64LastVoiceSid)) ? 1 : 0;
    pstC->iStep = 10;
    yw__sw_send_voice_cancel(pstC->u64TrayConn, 201u, 0u, yw__sw_on_step, pstC);
    return;
  }
  if (10 == pstC->iStep)
  {
    pstC->iDone = 1;
    if ((0u != pstC->u8WaitTimerInited) && (!dm_is_closing((dm_handle_st *)&pstC->stWaitTimer)))
    {
      (void)dm_timer_stop(&pstC->stWaitTimer);
      dm_close((dm_handle_st *)&pstC->stWaitTimer, NULL);
      pstC->u8WaitTimerInited = 0u;
    }
    yw_daemon_request_drain(pstC->pstDaemon, 0, 500u);
  }
  return;
}

static void yw__sw_on_tray_snap(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  yw_sw_ipc_ctx_st *pstC = (yw_sw_ipc_ctx_st *)pvUser;

  pstC->iTraySnapOk = (DM_SUCCESS == pstResp->i32Status) ? 1 : 0;
  if ((1 == pstC->iImeSnapOk) && (1 == pstC->iTraySnapOk) && (0 == pstC->iStep))
  {
    pstC->iStep = 1;
    yw__sw_send_focus(pstC->u64ImeConn, 101u, 1u, 1u, yw__sw_on_step, pstC);
  }
  return;
}

static void yw__sw_on_conn(dm_in dm_link_conn_ev_et eEv, dm_in dm_conn_id_t u64Cid, dm_in int iErr,
                           dm_io void *pvUser)
{
  yw_sw_ipc_ctx_st *pstC = (yw_sw_ipc_ctx_st *)pvUser;
  void *pvTag = dm_link_conn_user_get(u64Cid);
  uint8 au8Buf[64];
  dm_tlv_wr_st stWr;
  dm_link_req_opt_st stReq;

  (void)iErr;
  if ((DM_LINK_EV_CLOSE == eEv) && (NULL == pvTag))
  {
    yw_daemon_on_conn_close(pstC->pstDaemon, u64Cid);
    return;
  }
  if (DM_LINK_EV_OPEN != eEv)
  {
    return;
  }
  if ((void *)11 == pvTag)
  {
    pstC->u64ImeConn = u64Cid;
    dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
    (void)dm_tlv_put_u8(&stWr, YW_T_CLIENT_ROLE, (uint8)YW_CLIENT_ROLE_IME_SHELL);
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 101u);
    memset(&stReq, 0, sizeof(stReq));
    stReq.u64ConnID = u64Cid;
    stReq.u16OpID = YW_OP_IME_SYNC_SNAPSHOT;
    stReq.u32TimeoutMs = 3000u;
    stReq.pvData = au8Buf;
    stReq.u32Len = (uint32)dm_tlv_wr_len(&stWr);
    stReq.pfOnResp = yw__sw_on_step;
    stReq.pvUser = pstC;
    (void)dm_link_request(&stReq);
  }
  else if ((void *)12 == pvTag)
  {
    pstC->u64TrayConn = u64Cid;
    dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
    (void)dm_tlv_put_u8(&stWr, YW_T_CLIENT_ROLE, (uint8)YW_CLIENT_ROLE_TRAY_PANEL);
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 201u);
    memset(&stReq, 0, sizeof(stReq));
    stReq.u64ConnID = u64Cid;
    stReq.u16OpID = YW_OP_IME_SYNC_SNAPSHOT;
    stReq.u32TimeoutMs = 3000u;
    stReq.pvData = au8Buf;
    stReq.u32Len = (uint32)dm_tlv_wr_len(&stWr);
    stReq.pfOnResp = yw__sw_on_tray_snap;
    stReq.pvUser = pstC;
    (void)dm_link_request(&stReq);
  }
  return;
}

static void yw__test_single_writer_and_cross_session_secure(dm_in const char *pcRimeDir)
{
  char acTmp[256] = {0};
  char acDir[512] = {0};
  char acSock[576] = {0};
  size_t uLen = sizeof(acTmp);
  yw_daemon_opt_st stOpt;
  yw_sw_ipc_ctx_st stCtx;
  yw_audio_backend_st stBe;

  if ((NULL == pcRimeDir) || ('\0' == pcRimeDir[0]))
  {
    return;
  }
  YW_CHECK(0 == dm_os_tmpdir(acTmp, &uLen));
  (void)snprintf(acDir, sizeof(acDir), "%s/yiwei_sw_ipc_%d", acTmp, (int)dm_os_getpid());
  (void)dm_fs_rm_rf(acDir);
#if defined(_WIN32)
  (void)snprintf(acSock, sizeof(acSock), "\\\\.\\pipe\\yiwei_sw_ipc_%d", (int)dm_os_getpid());
#else
  (void)snprintf(acSock, sizeof(acSock), "%s/yiwei.sock", acDir);
#endif

  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pcDataDir = acDir;
  stOpt.pcIpcPath = acSock;
  stOpt.pcRimeSharedDir = pcRimeDir;
  stOpt.bInstallSignals = DM_FALSE;
  stOpt.bStartUpdaterSchedule = DM_FALSE;
  stOpt.bDisableP2 = DM_TRUE;

  memset(&stCtx, 0, sizeof(stCtx));
  g_pstSwCtx = &stCtx;
  YW_CHECK(DM_SUCCESS == yw_daemon_start(&stOpt, &stCtx.pstDaemon));
  if (0 == dm_timer_init(dm_default_loop(), &stCtx.stWaitTimer))
  {
    stCtx.stWaitTimer.data = &stCtx;
    stCtx.u8WaitTimerInited = 1u;
  }
  memset(&stBe, 0, sizeof(stBe));
  stBe.pfOpen = yw__fake_audio_open;
  stBe.pfStart = yw__fake_audio_start;
  stBe.pfStopClose = yw__fake_audio_stop;
  (void)yw_audio_cap_set_backend(yw_daemon_audio_cap(stCtx.pstDaemon), &stBe);
  (void)dm_link_notify_register(YW_TOPIC_VOICE_STATE, yw__sw_on_voice_notify, NULL, NULL);
  dm_link_conn_cb_set(yw__sw_on_conn, &stCtx);
#if defined(_WIN32)
  dm_sleep(25u);
#endif
  YW_CHECK(DM_SUCCESS == dm_link_dial(DM_LINK_PROTO_IPC, acSock, 0u, (void *)11));
  YW_CHECK(DM_SUCCESS == dm_link_dial(DM_LINK_PROTO_IPC, acSock, 0u, (void *)12));
  YW_CHECK(0 == yw_daemon_run(stCtx.pstDaemon));
  yw_daemon_destroy(stCtx.pstDaemon);
  g_pstSwCtx = NULL;

  YW_CHECK(1 == stCtx.iImeSnapOk);
  YW_CHECK(1 == stCtx.iTraySnapOk);
  YW_CHECK(1 == stCtx.iCrossSecureRejected);
  YW_CHECK(1 == stCtx.iVoiceStartFocusedOk);
  YW_CHECK(1 == stCtx.iVoiceSidFocusedOk);
  YW_CHECK(1 == stCtx.iSegSeqWireOk);
  YW_CHECK(1 == stCtx.iVoiceSidBlurOk);
  YW_CHECK(1 == stCtx.iVoiceSidDiscOk);
  YW_CHECK(1 == stCtx.iDone);
  (void)dm_fs_rm_rf(acDir);
  return;
}

typedef struct yw_wire_seq_ctx
{
  uint64 u64FocusSid;
  bool_t bFocusSecure;
  dm_conn_id_t u64SrvConn;
  uint32 u32GotCnt;
  uint64 au64GotSeq[4];
  uint64 au64GotSid[4];
} yw_wire_seq_ctx_st;

static yw_wire_seq_ctx_st *g_pstWireSeq = NULL;

static void yw__wire_query_focus(dm_out uint64 *pu64Sid, dm_out bool_t *pbSec, dm_io void *pvU)
{
  const yw_wire_seq_ctx_st *pstC = (const yw_wire_seq_ctx_st *)pvU;

  if (NULL != pu64Sid)
  {
    *pu64Sid = pstC->u64FocusSid;
  }
  if (NULL != pbSec)
  {
    *pbSec = pstC->bFocusSecure;
  }
  return;
}

static void yw__wire_on_conn(dm_in dm_link_conn_ev_et eEv, dm_in dm_conn_id_t u64Cid, dm_in int iErr,
                             dm_io void *pvU)
{
  yw_wire_seq_ctx_st *pstC = (yw_wire_seq_ctx_st *)pvU;

  (void)iErr;
  if ((DM_LINK_EV_OPEN == eEv) && (NULL == dm_link_conn_user_get(u64Cid)))
  {
    pstC->u64SrvConn = u64Cid;
    (void)dm_link_sub(u64Cid, YW_TOPIC_VOICE_STATE);
  }
  return;
}

static int yw__wire_on_voice_ev(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_wire_seq_ctx_st *pstC = g_pstWireSeq;
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  uint64 u64Seq = 0u;
  uint64 u64Sid = 0u;

  if ((NULL == pstC) || (NULL == pstMsg))
  {
    return DM_SUCCESS;
  }
  dm_tlv_rd_init(&stRd, pstMsg->pu8Data, (size_t)pstMsg->u32Len);
  while (1 == dm_tlv_next(&stRd, &stItem))
  {
    if (YW_T_STATE_SEQ == stItem.u16Tag)
    {
      (void)dm_tlv_as_u64(&stItem, &u64Seq);
    }
    else if (YW_T_SESSION_ID == stItem.u16Tag)
    {
      (void)dm_tlv_as_u64(&stItem, &u64Sid);
    }
  }
  if (pstC->u32GotCnt < 4u)
  {
    pstC->au64GotSeq[pstC->u32GotCnt] = u64Seq;
    pstC->au64GotSid[pstC->u32GotCnt] = u64Sid;
  }
  pstC->u32GotCnt++;
  return DM_SUCCESS;
}

/* TC-L1-01/02 wire: 校验 yw_sc_voice_emit_ev 在 YW_TOPIC_VOICE_STATE 帧内精确编码 YW_T_STATE_SEQ 与 YW_T_SESSION_ID */
static void yw__test_sc_voice_seg_seq_wire(void)
{
  char acTmp[256] = {0};
  char acSock[512] = {0};
  size_t uLen = sizeof(acTmp);
  yw_voice_pipe_t *pstPipe = NULL;
  yw_voice_pipe_opt_st stVpOpt;
  yw_sc_voice_t *pstSc = NULL;
  yw_sc_voice_opt_st stScOpt;
  yw_wire_seq_ctx_st stCtx;
  yw_voice_ev_st stEv;
  uint32 u32I = 0u;

  YW_CHECK(0 == dm_os_tmpdir(acTmp, &uLen));
#if defined(_WIN32)
  (void)snprintf(acSock, sizeof(acSock), "\\\\.\\pipe\\yiwei_wire_seq_%d", (int)dm_os_getpid());
#else
  (void)snprintf(acSock, sizeof(acSock), "%s/yiwei_wire_seq_%d.sock", acTmp, (int)dm_os_getpid());
#endif

  memset(&stCtx, 0, sizeof(stCtx));
  stCtx.u64FocusSid = 101u;
  stCtx.bFocusSecure = DM_FALSE;
  g_pstWireSeq = &stCtx;

  memset(&stVpOpt, 0, sizeof(stVpOpt));
  stVpOpt.bVoiceEnabled = DM_TRUE;
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_create(&stVpOpt, &pstPipe));
  YW_CHECK(DM_SUCCESS == dm_link_init());
  dm_link_conn_cb_set(yw__wire_on_conn, &stCtx);
  YW_CHECK(DM_SUCCESS == dm_link_notify_register(YW_TOPIC_VOICE_STATE, yw__wire_on_voice_ev, NULL, NULL));
  YW_CHECK(DM_SUCCESS == dm_link_listen(DM_LINK_PROTO_IPC, acSock, 0u));

  memset(&stScOpt, 0, sizeof(stScOpt));
  stScOpt.pstPipe = pstPipe;
  stScOpt.pfQueryFocus = yw__wire_query_focus;
  stScOpt.pvFocusUser = &stCtx;
  YW_CHECK(DM_SUCCESS == yw_sc_voice_create(&stScOpt, &pstSc));
#if defined(_WIN32)
  dm_sleep(20u);
#endif
  YW_CHECK(DM_SUCCESS == dm_link_dial(DM_LINK_PROTO_IPC, acSock, 0u, (void *)19));
  for (u32I = 0u; (u32I < 100u) && (DM_CONN_ID_INVALID == stCtx.u64SrvConn); u32I++)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    dm_sleep(5u);
  }
  YW_CHECK(DM_CONN_ID_INVALID != stCtx.u64SrvConn);

  /* 1) seg=0 (非落字) -> YW_T_STATE_SEQ 缺省(0), YW_T_SESSION_ID=101 */
  memset(&stEv, 0, sizeof(stEv));
  stEv.u64UtteranceID = 55u;
  stEv.eState = YW_VST_REC;
  stEv.u32SegSeq = 0u;
  yw_sc_voice_emit_ev(pstSc, &stEv);

  /* 2) seg=1 / seg=2 (非空落字) -> YW_T_STATE_SEQ=1, 2, YW_T_SESSION_ID=101 */
  stEv.u32SegSeq = 1u;
  stEv.pcFinalText = "第一段";
  yw_sc_voice_emit_ev(pstSc, &stEv);
  stEv.u32SegSeq = 2u;
  stEv.pcFinalText = "第二段";
  yw_sc_voice_emit_ev(pstSc, &stEv);

  /* 3) bFocusSecure=DM_TRUE -> YW_T_SESSION_ID 强制归零 (0) */
  stCtx.bFocusSecure = DM_TRUE;
  stEv.u32SegSeq = 3u;
  stEv.pcFinalText = "安全屏蔽段";
  yw_sc_voice_emit_ev(pstSc, &stEv);

  for (u32I = 0u; (u32I < 100u) && (stCtx.u32GotCnt < 4u); u32I++)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    dm_sleep(5u);
  }
  YW_CHECK(4u == stCtx.u32GotCnt);
  YW_CHECK((0u == stCtx.au64GotSeq[0]) && (101u == stCtx.au64GotSid[0]));
  YW_CHECK((1u == stCtx.au64GotSeq[1]) && (101u == stCtx.au64GotSid[1]));
  YW_CHECK((2u == stCtx.au64GotSeq[2]) && (101u == stCtx.au64GotSid[2]));
  YW_CHECK((3u == stCtx.au64GotSeq[3]) && (0u == stCtx.au64GotSid[3]));

  yw_sc_voice_destroy(pstSc);
  dm_link_fini();
  yw_voice_pipe_destroy(pstPipe);
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  g_pstWireSeq = NULL;
  return;
}

typedef struct yw_gated_asr_ctx
{
  dm_mutex_t stLock;
  dm_cond_t stCond;
  bool_t bHoldNext;
  bool_t bInHold;
  uint32 u32StartedCnt;
  uint32 u32CompletedCnt;
  size_t uLastPcmSamples;
  char acOutText[128];
} yw_gated_asr_ctx_st;

static void yw__gated_audio_feed(dm_io void *pvArg)
{
  yw_fake_audio_dev_st *pstDev = (yw_fake_audio_dev_st *)pvArg;
  int16 ai16Buf[1600];
  uint32 u32I = 0u;

  for (u32I = 0u; u32I < 1600u; u32I++)
  {
    ai16Buf[u32I] = (0u == ((u32I / 8u) % 2u)) ? 4000 : -4000;
  }
  for (u32I = 0u; (u32I < 20u) && (0 == yw__fake_audio_should_stop(pstDev)); u32I++)
  {
    pstDev->pfOnPcm(ai16Buf, 1600u, pstDev->pvSink);
  }
  while (0 == yw__fake_audio_should_stop(pstDev))
  {
    pstDev->pfOnPcm(ai16Buf, 1600u, pstDev->pvSink);
    dm_sleep(10u);
  }
  return;
}

static int yw__gated_audio_start(dm_io void *pvDev)
{
  yw_fake_audio_dev_st *pstDev = (yw_fake_audio_dev_st *)pvDev;
  return (0 == dm_thread_create(&pstDev->stThread, yw__gated_audio_feed, pstDev)) ? DM_SUCCESS
                                                                                  : DM_FAILD;
}

static int yw__gated_asr_transcribe(dm_io void *pvEng, dm_in const yw_pcm_buf_st *pstPcm,
                                    dm_in const char *pcHotwords, dm_out char *pcTextOut,
                                    dm_in size_t uCap)
{
  yw_gated_asr_ctx_st *pstC = (yw_gated_asr_ctx_st *)pvEng;

  (void)pcHotwords;
  dm_mutex_lock(&pstC->stLock);
  pstC->u32StartedCnt++;
  pstC->uLastPcmSamples = (NULL != pstPcm) ? pstPcm->uSampleCount : 0u;
  if (DM_TRUE == pstC->bHoldNext)
  {
    pstC->bInHold = DM_TRUE;
    dm_cond_signal(&pstC->stCond);
    while (DM_TRUE == pstC->bHoldNext)
    {
      dm_cond_wait(&pstC->stCond, &pstC->stLock);
    }
    pstC->bInHold = DM_FALSE;
  }
  (void)snprintf(pcTextOut, uCap, "%s", pstC->acOutText);
  pstC->u32CompletedCnt++;
  dm_mutex_unlock(&pstC->stLock);
  return DM_SUCCESS;
}

static void yw__gated_asr_unload(dm_io void *pvEng, dm_io void *pvCtx)
{
  (void)pvEng;
  (void)pvCtx;
  return;
}

static void yw__gated_asr_set_hold(dm_io yw_gated_asr_ctx_st *pstC, dm_in bool_t bHold)
{
  dm_mutex_lock(&pstC->stLock);
  pstC->bHoldNext = bHold;
  dm_cond_signal(&pstC->stCond);
  dm_mutex_unlock(&pstC->stLock);
  return;
}

static bool_t yw__gated_asr_wait_hold(dm_io yw_gated_asr_ctx_st *pstC, dm_in uint32 u32Steps)
{
  uint32 u32I = 0u;
  bool_t bHeld = DM_FALSE;

  for (u32I = 0u; u32I < u32Steps; u32I++)
  {
    dm_mutex_lock(&pstC->stLock);
    bHeld = pstC->bInHold;
    dm_mutex_unlock(&pstC->stLock);
    if (DM_TRUE == bHeld)
    {
      return DM_TRUE;
    }
    dm_sleep(5u);
  }
  return DM_FALSE;
}

static uint32 yw__gated_asr_started_get(dm_io yw_gated_asr_ctx_st *pstC)
{
  uint32 u32Val = 0u;
  dm_mutex_lock(&pstC->stLock);
  u32Val = pstC->u32StartedCnt;
  dm_mutex_unlock(&pstC->stLock);
  return u32Val;
}

static uint32 yw__gated_asr_completed_get(dm_io yw_gated_asr_ctx_st *pstC)
{
  uint32 u32Val = 0u;
  dm_mutex_lock(&pstC->stLock);
  u32Val = pstC->u32CompletedCnt;
  dm_mutex_unlock(&pstC->stLock);
  return u32Val;
}

static void yw__gated_asr_reset_counts(dm_io yw_gated_asr_ctx_st *pstC)
{
  dm_mutex_lock(&pstC->stLock);
  pstC->bHoldNext = DM_FALSE;
  pstC->bInHold = DM_FALSE;
  pstC->u32StartedCnt = 0u;
  pstC->u32CompletedCnt = 0u;
  dm_mutex_unlock(&pstC->stLock);
  return;
}

static void yw__spin_u32_ge(dm_in const uint32 *pu32Val, dm_in uint32 u32Target,
                            dm_in uint32 u32Steps)
{
  uint32 u32I = 0u;
  for (u32I = 0u; (u32I < u32Steps) && (*pu32Val < u32Target); u32I++)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    dm_sleep(5u);
  }
  (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
  return;
}

static void yw__spin_drain(dm_in uint32 u32Steps)
{
  uint32 u32I = 0u;
  for (u32I = 0u; u32I < u32Steps; u32I++)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    dm_sleep(5u);
  }
  return;
}

static void yw__tick_raw_n(dm_io yw_voice_pipe_t *pstPipe, dm_in uint8 u8Lvl, dm_in uint32 u32Count)
{
  uint32 u32I = 0u;
  for (u32I = 0u; u32I < u32Count; u32I++)
  {
    yw_voice_pipe_debug_tick_raw(pstPipe, u8Lvl);
  }
  return;
}

/* YW-030: 预览雪崩修复 + 忙碌期静音定稿延迟触发/重新开口清除 + 短段27/中长段23自适应停顿阈值 */
static void yw__test_yw030_preview_avalanche_and_adaptive_pause(void)
{
  char acTmp[256] = {0};
  char acRoot[512] = {0};
  char acModelDir[576] = {0};
  size_t uTmpLen = sizeof(acTmp);
  yw_manifest_t *pstMf = NULL;
  yw_audio_cap_t *pstAudio = NULL;
  yw_asr_svc_t *pstAsr = NULL;
  yw_voice_pipe_t *pstPipe = NULL;
  yw_audio_backend_st stAudBe;
  yw_asr_backend_st stAsrBe;
  yw_gated_asr_ctx_st stAsrCtx;
  yw_voice_pipe_opt_st stOpt;
  yw_stream_trace_st stTrace;
  uint64 u64Utter = 0u;

  YW_CHECK(0 == dm_os_tmpdir(acTmp, &uTmpLen));
  (void)snprintf(acRoot, sizeof(acRoot), "%s/yiwei_yw030_%d", acTmp, (int)dm_os_getpid());
  (void)dm_fs_rm_rf(acRoot);
  YW_CHECK(DM_OK == dm_fs_mkdir_p(acRoot, 0700));
  (void)snprintf(acModelDir, sizeof(acModelDir), "%s/models", acRoot);
  pstMf = yw__create_verified_manifest(acModelDir);

  YW_CHECK(DM_SUCCESS == yw_audio_cap_create(&pstAudio));
  memset(&stAudBe, 0, sizeof(stAudBe));
  stAudBe.pfOpen = yw__fake_audio_open;
  stAudBe.pfStart = yw__gated_audio_start;
  stAudBe.pfStopClose = yw__fake_audio_stop;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_backend(pstAudio, &stAudBe));

  memset(&stAsrCtx, 0, sizeof(stAsrCtx));
  YW_CHECK(0 == dm_mutex_init(&stAsrCtx.stLock));
  YW_CHECK(0 == dm_cond_init(&stAsrCtx.stCond));
  (void)snprintf(stAsrCtx.acOutText, sizeof(stAsrCtx.acOutText), "%s", "自适应静音与防雪崩测试");

  YW_CHECK(DM_SUCCESS == yw_asr_svc_create(pstMf, &pstAsr));
  memset(&stAsrBe, 0, sizeof(stAsrBe));
  stAsrBe.pfLoad = yw__fake_asr_load;
  stAsrBe.pfTranscribe = yw__gated_asr_transcribe;
  stAsrBe.pfUnload = yw__gated_asr_unload;
  stAsrBe.pvBackendCtx = &stAsrCtx;
  YW_CHECK(DM_SUCCESS == yw_asr_svc_set_backend(pstAsr, &stAsrBe));

  memset(&stTrace, 0, sizeof(stTrace));
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pstAudio = pstAudio;
  stOpt.pstAsr = pstAsr;
  stOpt.bVoiceEnabled = DM_TRUE;
  stOpt.pfOnEv = yw__on_stream_trace;
  stOpt.pvUser = &stTrace;
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_create(&stOpt, &pstPipe));

  /* 场景 ①：预览忙碌期间达到静音停顿 -> on_preview_done 立即触发定稿切段且不雪崩重发预览 */
  yw__gated_asr_reset_counts(&stAsrCtx);
  memset(&stTrace, 0, sizeof(stTrace));
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_start(pstPipe, 601u, 1u, &u64Utter));
  dm_sleep(40u);
  yw__gated_asr_set_hold(&stAsrCtx, DM_TRUE);
  yw__tick_raw_n(pstPipe, 60u, 35u);
  yw__spin_drain(4u);
  YW_CHECK(0u == yw__gated_asr_started_get(&stAsrCtx));
  yw__tick_raw_n(pstPipe, 60u, 1u);
  YW_CHECK(DM_TRUE == yw__gated_asr_wait_hold(&stAsrCtx, 200u));
  YW_CHECK(1u == yw__gated_asr_started_get(&stAsrCtx));
  /* 忙碌期静音 50 ticks（同时超过 27 静音阈值与 36 预览周期） */
  yw__tick_raw_n(pstPipe, 0u, 50u);
  YW_CHECK(1u == yw__gated_asr_started_get(&stAsrCtx));
  /* 放行预览回调 -> on_preview_done 立即提交定稿切段，零额外 tick、零雪崩预览 */
  yw__gated_asr_set_hold(&stAsrCtx, DM_FALSE);
  yw__spin_u32_ge(&stTrace.u32RecFinalCnt, 1u, 200u);
  YW_CHECK(1u == stTrace.u32RecPreviewCnt);
  YW_CHECK(1u == stTrace.u32RecFinalCnt);
  YW_CHECK(2u == yw__gated_asr_completed_get(&stAsrCtx));
  yw__tick_raw_n(pstPipe, 60u, 10u);
  yw__spin_drain(6u);
  YW_CHECK(2u == yw__gated_asr_started_get(&stAsrCtx));
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_cancel(pstPipe, u64Utter));

  /* 场景 ②：预览忙碌期间先静音后重新开口 -> 清除 bPendingPauseCut，且返回后须重新计满 36 ticks 才发下次预览 */
  yw__gated_asr_reset_counts(&stAsrCtx);
  memset(&stTrace, 0, sizeof(stTrace));
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_start(pstPipe, 602u, 1u, &u64Utter));
  dm_sleep(40u);
  yw__gated_asr_set_hold(&stAsrCtx, DM_TRUE);
  yw__tick_raw_n(pstPipe, 60u, 36u);
  YW_CHECK(DM_TRUE == yw__gated_asr_wait_hold(&stAsrCtx, 200u));
  /* 先静音 30 ticks 置位 bPendingPauseCut，再重新开口 10 ticks 清除之（忙碌期累计 40 ticks > 36） */
  yw__tick_raw_n(pstPipe, 0u, 30u);
  yw__tick_raw_n(pstPipe, 60u, 10u);
  yw__gated_asr_set_hold(&stAsrCtx, DM_FALSE);
  yw__spin_u32_ge(&stTrace.u32RecPreviewCnt, 1u, 200u);
  yw__spin_drain(8u);
  YW_CHECK(1u == stTrace.u32RecPreviewCnt);
  YW_CHECK(0u == stTrace.u32RecFinalCnt);
  YW_CHECK(1u == yw__gated_asr_started_get(&stAsrCtx));
  /* 预览返回后 35 个非忙碌 tick 仍不触发预览（证明忙碌期 40 ticks 未累加 u32PreviewTicks），第 36 tick 精准触发 */
  yw__tick_raw_n(pstPipe, 60u, 35u);
  yw__spin_drain(6u);
  YW_CHECK(1u == yw__gated_asr_started_get(&stAsrCtx));
  yw__tick_raw_n(pstPipe, 60u, 1u);
  yw__spin_u32_ge(&stTrace.u32RecPreviewCnt, 2u, 200u);
  YW_CHECK(2u == stTrace.u32RecPreviewCnt);
  YW_CHECK(0u == stTrace.u32RecFinalCnt);
  YW_CHECK(2u == yw__gated_asr_started_get(&stAsrCtx));
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_cancel(pstPipe, u64Utter));

  /* 场景 ③a：短段 (< 3.0s / u32SegTicks < 90) 精确 27 ticks 静音切段（26 不切、27 必切） */
  yw__gated_asr_reset_counts(&stAsrCtx);
  memset(&stTrace, 0, sizeof(stTrace));
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_start(pstPipe, 603u, 1u, &u64Utter));
  dm_sleep(40u);
  yw__tick_raw_n(pstPipe, 60u, 5u);
  yw__tick_raw_n(pstPipe, 0u, 26u);
  yw__spin_drain(6u);
  YW_CHECK(0u == yw__gated_asr_started_get(&stAsrCtx));
  YW_CHECK(0u == stTrace.u32RecFinalCnt);
  yw__tick_raw_n(pstPipe, 0u, 1u);
  yw__spin_u32_ge(&stTrace.u32RecFinalCnt, 1u, 200u);
  YW_CHECK(1u == stTrace.u32RecFinalCnt);
  YW_CHECK(1u == yw__gated_asr_started_get(&stAsrCtx));
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_cancel(pstPipe, u64Utter));

  /* 场景 ③b：中长段 (>= 3.0s / u32SegTicks >= 90) 精确 23 ticks 静音切段（22 不切、23 必切） */
  yw__gated_asr_reset_counts(&stAsrCtx);
  memset(&stTrace, 0, sizeof(stTrace));
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_start(pstPipe, 604u, 1u, &u64Utter));
  dm_sleep(40u);
  yw__tick_raw_n(pstPipe, 60u, 36u);
  yw__spin_u32_ge(&stTrace.u32RecPreviewCnt, 1u, 200u);
  yw__tick_raw_n(pstPipe, 60u, 36u);
  yw__spin_u32_ge(&stTrace.u32RecPreviewCnt, 2u, 200u);
  /* 此时 u32SegTicks=72, u32PreviewTicks=0；静默 22 ticks -> u32SegTicks=94 >= 90, u32QuietTicks=22 < 23 */
  yw__tick_raw_n(pstPipe, 0u, 22u);
  yw__spin_drain(6u);
  YW_CHECK(0u == stTrace.u32RecFinalCnt);
  YW_CHECK(2u == yw__gated_asr_started_get(&stAsrCtx));
  /* 第 23 个静音 tick -> 立即切段定稿 */
  yw__tick_raw_n(pstPipe, 0u, 1u);
  yw__spin_u32_ge(&stTrace.u32RecFinalCnt, 1u, 200u);
  YW_CHECK(1u == stTrace.u32RecFinalCnt);
  YW_CHECK(3u == yw__gated_asr_started_get(&stAsrCtx));
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_cancel(pstPipe, u64Utter));

  /* 场景 ③c：精确分界点校验（u32SegTicks=89 且 quiet=23 仍属短段不切；下一 tick u32SegTicks=90 切至 23 阈值立切） */
  yw__gated_asr_reset_counts(&stAsrCtx);
  memset(&stTrace, 0, sizeof(stTrace));
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_start(pstPipe, 605u, 1u, &u64Utter));
  dm_sleep(40u);
  yw__tick_raw_n(pstPipe, 60u, 36u);
  yw__spin_u32_ge(&stTrace.u32RecPreviewCnt, 1u, 200u);
  yw__tick_raw_n(pstPipe, 60u, 30u);
  yw__tick_raw_n(pstPipe, 0u, 6u);
  yw__spin_u32_ge(&stTrace.u32RecPreviewCnt, 2u, 200u);
  /* 此时 u32SegTicks=72, u32QuietTicks=6；再静音 17 ticks -> u32SegTicks=89 < 90, u32QuietTicks=23 < 27 */
  yw__tick_raw_n(pstPipe, 0u, 17u);
  yw__spin_drain(6u);
  YW_CHECK(0u == stTrace.u32RecFinalCnt);
  YW_CHECK(2u == yw__gated_asr_started_get(&stAsrCtx));
  /* 第 90 tick：u32SegTicks=90 >= 90 且 u32QuietTicks=24 >= 23 -> 立切 */
  yw__tick_raw_n(pstPipe, 0u, 1u);
  yw__spin_u32_ge(&stTrace.u32RecFinalCnt, 1u, 200u);
  YW_CHECK(1u == stTrace.u32RecFinalCnt);
  YW_CHECK(3u == yw__gated_asr_started_get(&stAsrCtx));
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_cancel(pstPipe, u64Utter));

  yw_voice_pipe_destroy(pstPipe);
  yw_asr_svc_destroy(pstAsr);
  yw_audio_cap_destroy(pstAudio);
  yw_manifest_destroy(pstMf);
  dm_cond_destroy(&stAsrCtx.stCond);
  dm_mutex_destroy(&stAsrCtx.stLock);
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  (void)dm_fs_rm_rf(acRoot);
  return;
}

typedef struct yw_yw032_trace
{
  int iGotAsr;
  int iGotIdle;
  int32 i32IdleWarn;
  uint64 u64IdleUtterID;
  uint32 u32RecFinalCnt;
  char acLastFinal[256];
} yw_yw032_trace_st;

static void yw__on_yw032_ev(dm_in const yw_voice_ev_st *pstEv, dm_io void *pvUser)
{
  yw_yw032_trace_st *pstT = (yw_yw032_trace_st *)pvUser;

  if (YW_VST_ASR == pstEv->eState)
  {
    pstT->iGotAsr = 1;
  }
  else if (YW_VST_REC == pstEv->eState)
  {
    if ((NULL != pstEv->pcFinalText) && ('\0' != pstEv->pcFinalText[0]))
    {
      pstT->u32RecFinalCnt++;
      (void)snprintf(pstT->acLastFinal, sizeof(pstT->acLastFinal), "%s", pstEv->pcFinalText);
    }
  }
  else if (YW_VST_IDLE == pstEv->eState)
  {
    pstT->iGotIdle = 1;
    pstT->i32IdleWarn = pstEv->i32WarnCode;
    pstT->u64IdleUtterID = pstEv->u64UtteranceID;
    if ((NULL != pstEv->pcFinalText) && ('\0' != pstEv->pcFinalText[0]))
    {
      (void)snprintf(pstT->acLastFinal, sizeof(pstT->acLastFinal), "%s", pstEv->pcFinalText);
    }
  }
  return;
}

/* YW-032: 未说话直接 stop 0ms 静默归 IDLE（0 ASR、warn=0）+ 有声正常走 ASR + 在途分句不误吞 */
static void yw__test_yw032_silent_stop_and_spoken_asr(void)
{
  char acTmp[256] = {0};
  char acRoot[512] = {0};
  char acModelDir[576] = {0};
  size_t uTmpLen = sizeof(acTmp);
  yw_manifest_t *pstMf = NULL;
  yw_audio_cap_t *pstAudio = NULL;
  yw_asr_svc_t *pstAsr = NULL;
  yw_voice_pipe_t *pstPipe = NULL;
  yw_audio_backend_st stAudBe;
  yw_asr_backend_st stAsrBe;
  yw_gated_asr_ctx_st stAsrCtx;
  yw_voice_pipe_opt_st stOpt;
  yw_yw032_trace_st stTrace;
  uint64 u64Utter = 0u;

  YW_CHECK(0 == dm_os_tmpdir(acTmp, &uTmpLen));
  (void)snprintf(acRoot, sizeof(acRoot), "%s/yiwei_yw032_%d", acTmp, (int)dm_os_getpid());
  (void)dm_fs_rm_rf(acRoot);
  YW_CHECK(DM_OK == dm_fs_mkdir_p(acRoot, 0700));
  (void)snprintf(acModelDir, sizeof(acModelDir), "%s/models", acRoot);
  pstMf = yw__create_verified_manifest(acModelDir);

  YW_CHECK(DM_SUCCESS == yw_audio_cap_create(&pstAudio));
  memset(&stAudBe, 0, sizeof(stAudBe));
  stAudBe.pfOpen = yw__fake_audio_open;
  stAudBe.pfStart = yw__silence_audio_start;
  stAudBe.pfStopClose = yw__fake_audio_stop;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_backend(pstAudio, &stAudBe));

  memset(&stAsrCtx, 0, sizeof(stAsrCtx));
  YW_CHECK(0 == dm_mutex_init(&stAsrCtx.stLock));
  YW_CHECK(0 == dm_cond_init(&stAsrCtx.stCond));
  (void)snprintf(stAsrCtx.acOutText, sizeof(stAsrCtx.acOutText), "%s", "有声正常转写");

  YW_CHECK(DM_SUCCESS == yw_asr_svc_create(pstMf, &pstAsr));
  memset(&stAsrBe, 0, sizeof(stAsrBe));
  stAsrBe.pfLoad = yw__fake_asr_load;
  stAsrBe.pfTranscribe = yw__gated_asr_transcribe;
  stAsrBe.pfUnload = yw__gated_asr_unload;
  stAsrBe.pvBackendCtx = &stAsrCtx;
  YW_CHECK(DM_SUCCESS == yw_asr_svc_set_backend(pstAsr, &stAsrBe));

  memset(&stTrace, 0, sizeof(stTrace));
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pstAudio = pstAudio;
  stOpt.pstAsr = pstAsr;
  stOpt.bVoiceEnabled = DM_TRUE;
  stOpt.pfOnEv = yw__on_yw032_ev;
  stOpt.pvUser = &stTrace;
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_create(&stOpt, &pstPipe));

  /* ① 未说话直接 stop（经历若干静音心跳后停录）：同步归 IDLE、warn=0、0 次 ASR 调用 */
  g_iSilenceTestMute = 1;
  yw__gated_asr_reset_counts(&stAsrCtx);
  memset(&stTrace, 0, sizeof(stTrace));
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_start(pstPipe, 701u, 1u, &u64Utter));
  yw__tick_raw_n(pstPipe, 0u, 10u);
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_stop(pstPipe, u64Utter));
  YW_CHECK(YW_VST_IDLE == yw_voice_pipe_state_get(pstPipe));
  YW_CHECK(1 == stTrace.iGotIdle);
  YW_CHECK(0 == stTrace.iGotAsr);
  YW_CHECK(0 == stTrace.i32IdleWarn);
  YW_CHECK(u64Utter == stTrace.u64IdleUtterID);
  yw__spin_drain(12u);
  YW_CHECK(0u == yw__gated_asr_started_get(&stAsrCtx));

  /* ①b 未说话瞬间秒停（未经历任何心跳）：同样 0ms 静默归 IDLE、warn=0、0 次 ASR */
  yw__gated_asr_reset_counts(&stAsrCtx);
  memset(&stTrace, 0, sizeof(stTrace));
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_start(pstPipe, 702u, 1u, &u64Utter));
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_stop(pstPipe, u64Utter));
  YW_CHECK(YW_VST_IDLE == yw_voice_pipe_state_get(pstPipe));
  YW_CHECK(1 == stTrace.iGotIdle);
  YW_CHECK(0 == stTrace.iGotAsr);
  YW_CHECK(0 == stTrace.i32IdleWarn);
  YW_CHECK(u64Utter == stTrace.u64IdleUtterID);
  yw__spin_drain(12u);
  YW_CHECK(0u == yw__gated_asr_started_get(&stAsrCtx));

  /* ② 有说话后 stop：正常走 YW_VST_ASR 并上屏最终文本 */
  g_iSilenceTestMute = 0;
  yw__gated_asr_reset_counts(&stAsrCtx);
  memset(&stTrace, 0, sizeof(stTrace));
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_start(pstPipe, 703u, 1u, &u64Utter));
  dm_sleep(40u);
  yw__tick_raw_n(pstPipe, 60u, 5u);
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_stop(pstPipe, u64Utter));
  YW_CHECK(YW_VST_ASR == yw_voice_pipe_state_get(pstPipe));
  yw__spin_flag(&stTrace.iGotIdle, 300u);
  YW_CHECK(1 == stTrace.iGotAsr);
  YW_CHECK(1 == stTrace.iGotIdle);
  YW_CHECK(0 == stTrace.i32IdleWarn);
  YW_CHECK(1u == yw__gated_asr_started_get(&stAsrCtx));
  YW_CHECK(0 == strcmp(stTrace.acLastFinal, "有声正常转写"));

  /* ③ 有说话但 ASR 识别返回空串：仍保留 YW_ERR_VOICE_EMPTY 提示 */
  stAsrCtx.acOutText[0] = '\0';
  yw__gated_asr_reset_counts(&stAsrCtx);
  memset(&stTrace, 0, sizeof(stTrace));
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_start(pstPipe, 704u, 1u, &u64Utter));
  dm_sleep(40u);
  yw__tick_raw_n(pstPipe, 60u, 5u);
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_stop(pstPipe, u64Utter));
  yw__spin_flag(&stTrace.iGotIdle, 300u);
  YW_CHECK(1 == stTrace.iGotAsr);
  YW_CHECK(1 == stTrace.iGotIdle);
  YW_CHECK(YW_ERR_VOICE_EMPTY == stTrace.i32IdleWarn);
  YW_CHECK(1u == yw__gated_asr_started_get(&stAsrCtx));

  /* ④ 已说首段触发切段在途（bSegSpoken 已归零且尚未落字）时立刻 stop：绝不误走静默取消吞字 */
  (void)snprintf(stAsrCtx.acOutText, sizeof(stAsrCtx.acOutText), "%s", "在途分句不丢字");
  yw__gated_asr_reset_counts(&stAsrCtx);
  memset(&stTrace, 0, sizeof(stTrace));
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_start(pstPipe, 705u, 1u, &u64Utter));
  dm_sleep(40u);
  yw__gated_asr_set_hold(&stAsrCtx, DM_TRUE);
  yw__tick_raw_n(pstPipe, 60u, 5u);
  yw__tick_raw_n(pstPipe, 0u, 27u);
  YW_CHECK(DM_TRUE == yw__gated_asr_wait_hold(&stAsrCtx, 200u));
  YW_CHECK(0u == stTrace.u32RecFinalCnt);
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_stop(pstPipe, u64Utter));
  YW_CHECK(YW_VST_ASR == yw_voice_pipe_state_get(pstPipe));
  yw__gated_asr_set_hold(&stAsrCtx, DM_FALSE);
  yw__spin_flag(&stTrace.iGotIdle, 300u);
  YW_CHECK(1 == stTrace.iGotIdle);
  YW_CHECK(0 == stTrace.i32IdleWarn);
  YW_CHECK(stTrace.u32RecFinalCnt >= 1u);
  YW_CHECK(0 == strcmp(stTrace.acLastFinal, "在途分句不丢字"));

  yw_voice_pipe_destroy(pstPipe);
  yw_asr_svc_destroy(pstAsr);
  yw_audio_cap_destroy(pstAudio);
  yw_manifest_destroy(pstMf);
  dm_cond_destroy(&stAsrCtx.stCond);
  dm_mutex_destroy(&stAsrCtx.stLock);
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  (void)dm_fs_rm_rf(acRoot);
  return;
}

typedef struct yw_manual_audio_ctx
{
  dm_mutex_t stLock;
  yw_audio_pcm_push_cb pfOnPcm;
  void *pvSink;
  bool_t bStarted;
} yw_manual_audio_ctx_st;

static int yw__manual_audio_open(dm_in uint32 u32Rate, dm_in yw_audio_pcm_push_cb pfOnPcm,
                                 dm_io void *pvSink, dm_io void *pvCtx, dm_out void **ppvOut)
{
  yw_manual_audio_ctx_st *pstC = (yw_manual_audio_ctx_st *)pvCtx;

  (void)u32Rate;
  dm_mutex_lock(&pstC->stLock);
  pstC->pfOnPcm = pfOnPcm;
  pstC->pvSink = pvSink;
  dm_mutex_unlock(&pstC->stLock);
  *ppvOut = pstC;
  return DM_SUCCESS;
}

static int yw__manual_audio_start(dm_io void *pvDev)
{
  yw_manual_audio_ctx_st *pstC = (yw_manual_audio_ctx_st *)pvDev;

  dm_mutex_lock(&pstC->stLock);
  pstC->bStarted = DM_TRUE;
  dm_mutex_unlock(&pstC->stLock);
  return DM_SUCCESS;
}

static void yw__manual_audio_close(dm_io void *pvDev)
{
  yw_manual_audio_ctx_st *pstC = (yw_manual_audio_ctx_st *)pvDev;

  if (NULL == pstC)
  {
    return;
  }
  dm_mutex_lock(&pstC->stLock);
  pstC->bStarted = DM_FALSE;
  pstC->pfOnPcm = NULL;
  pstC->pvSink = NULL;
  dm_mutex_unlock(&pstC->stLock);
  return;
}

static bool_t yw__manual_audio_wait_started(dm_io yw_manual_audio_ctx_st *pstC, dm_in uint32 u32Steps)
{
  uint32 u32I = 0u;

  for (u32I = 0u; u32I < u32Steps; u32I++)
  {
    bool_t bReady = DM_FALSE;
    dm_mutex_lock(&pstC->stLock);
    bReady = pstC->bStarted;
    dm_mutex_unlock(&pstC->stLock);
    if (DM_TRUE == bReady)
    {
      return DM_TRUE;
    }
    dm_sleep(5u);
  }
  return DM_FALSE;
}

static void yw__manual_audio_push(dm_io yw_manual_audio_ctx_st *pstC, dm_in const int16 *pi16Buf,
                                  dm_in size_t uCount)
{
  yw_audio_pcm_push_cb pfOnPcm = NULL;
  void *pvSink = NULL;

  dm_mutex_lock(&pstC->stLock);
  pfOnPcm = pstC->pfOnPcm;
  pvSink = pstC->pvSink;
  dm_mutex_unlock(&pstC->stLock);
  if (NULL != pfOnPcm)
  {
    pfOnPcm(pi16Buf, uCount, pvSink);
  }
  return;
}

/* YW-063: 停顿 30s 静音期持续裁剪前导死静音(<=0.30s)且不空转 u32SegTicks，开口第二句不误触发
 * bMaxCut 且正常预览落字 */
static void yw__test_yw063_pause_silence_trim_and_second_sentence(void)
{
  char acTmp[256] = {0};
  char acRoot[512] = {0};
  char acModelDir[576] = {0};
  size_t uTmpLen = sizeof(acTmp);
  yw_manifest_t *pstMf = NULL;
  yw_audio_cap_t *pstAudio = NULL;
  yw_asr_svc_t *pstAsr = NULL;
  yw_voice_pipe_t *pstPipe = NULL;
  yw_audio_backend_st stAudBe;
  yw_manual_audio_ctx_st stAudCtx;
  yw_asr_backend_st stAsrBe;
  yw_gated_asr_ctx_st stAsrCtx;
  yw_voice_pipe_opt_st stOpt;
  yw_stream_trace_st stTrace;
  int16 ai16Tone[1600];
  int16 ai16Quiet[1600];
  uint64 u64Utter = 0u;
  uint32 u32I = 0u;
  size_t uOff = 0u;
  yw_pcm_buf_st *pstSlice = NULL;
  size_t uSecondSamples = 0u;

  memset(ai16Quiet, 0, sizeof(ai16Quiet));
  for (u32I = 0u; u32I < 1600u; u32I++)
  {
    ai16Tone[u32I] = (0u == ((u32I / 8u) % 2u)) ? 5000 : -5000;
  }

  YW_CHECK(0 == dm_os_tmpdir(acTmp, &uTmpLen));
  (void)snprintf(acRoot, sizeof(acRoot), "%s/yiwei_yw063_%d", acTmp, (int)dm_os_getpid());
  (void)dm_fs_rm_rf(acRoot);
  YW_CHECK(DM_OK == dm_fs_mkdir_p(acRoot, 0700));
  (void)snprintf(acModelDir, sizeof(acModelDir), "%s/models", acRoot);
  pstMf = yw__create_verified_manifest(acModelDir);

  memset(&stAudCtx, 0, sizeof(stAudCtx));
  YW_CHECK(0 == dm_mutex_init(&stAudCtx.stLock));
  YW_CHECK(DM_SUCCESS == yw_audio_cap_create(&pstAudio));
  memset(&stAudBe, 0, sizeof(stAudBe));
  stAudBe.pfOpen = yw__manual_audio_open;
  stAudBe.pfStart = yw__manual_audio_start;
  stAudBe.pfStopClose = yw__manual_audio_close;
  stAudBe.pvBackendCtx = &stAudCtx;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_set_backend(pstAudio, &stAudBe));

  memset(&stAsrCtx, 0, sizeof(stAsrCtx));
  YW_CHECK(0 == dm_mutex_init(&stAsrCtx.stLock));
  YW_CHECK(0 == dm_cond_init(&stAsrCtx.stCond));
  (void)snprintf(stAsrCtx.acOutText, sizeof(stAsrCtx.acOutText), "%s", "第一句落字");

  YW_CHECK(DM_SUCCESS == yw_asr_svc_create(pstMf, &pstAsr));
  memset(&stAsrBe, 0, sizeof(stAsrBe));
  stAsrBe.pfLoad = yw__fake_asr_load;
  stAsrBe.pfTranscribe = yw__gated_asr_transcribe;
  stAsrBe.pfUnload = yw__gated_asr_unload;
  stAsrBe.pvBackendCtx = &stAsrCtx;
  YW_CHECK(DM_SUCCESS == yw_asr_svc_set_backend(pstAsr, &stAsrBe));

  memset(&stTrace, 0, sizeof(stTrace));
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pstAudio = pstAudio;
  stOpt.pstAsr = pstAsr;
  stOpt.bVoiceEnabled = DM_TRUE;
  stOpt.pfOnEv = yw__on_stream_trace;
  stOpt.pvUser = &stTrace;
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_create(&stOpt, &pstPipe));

  /* 1) 说第一句并停顿 27 ticks 触发定稿落字（5+27=32 < 36 预览周期，直接定稿） */
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_start(pstPipe, 801u, 1u, &u64Utter));
  YW_CHECK(DM_TRUE == yw__manual_audio_wait_started(&stAudCtx, 200u));
  for (u32I = 0u; u32I < 10u; u32I++)
  {
    yw__manual_audio_push(&stAudCtx, ai16Tone, 1600u);
  }
  yw__tick_raw_n(pstPipe, 60u, 5u);
  yw__tick_raw_n(pstPipe, 0u, 27u);
  yw__spin_u32_ge(&stTrace.u32RecFinalCnt, 1u, 200u);
  YW_CHECK(1u == stTrace.u32RecFinalCnt);
  YW_CHECK(1u == yw__gated_asr_started_get(&stAsrCtx));
  YW_CHECK(0 == strcmp(stTrace.acLastRecFinal, "第一句落字"));

  /* 2) 第一句落字后持续静音 30 秒（> 22s 强制切段阈值）：推入 30s 静音 PCM + 900 次 0 电平 tick */
  for (u32I = 0u; u32I < 300u; u32I++)
  {
    yw__manual_audio_push(&stAudCtx, ai16Quiet, 1600u); /* 300 * 1600 = 480000 样本 (30s) */
    yw__tick_raw_n(pstPipe, 0u, 3u);                    /* 300 * 3 = 900 ticks (~30s) */
  }
  yw__spin_drain(6u);
  uOff = 0u;
  pstSlice = NULL;
  YW_CHECK(DM_SUCCESS == yw_audio_cap_slice_pcm(pstAudio, u64Utter, &uOff, 0u, &pstSlice));
  YW_CHECK(NULL != pstSlice);
  if (NULL != pstSlice)
  {
    /* 缓冲持续被裁剪，严格保持 <= 0.30s (4800 样本) 预卷 */
    YW_CHECK(pstSlice->uSampleCount <= 4800u);
    yw_pcm_buf_free(pstSlice);
    pstSlice = NULL;
  }
  YW_CHECK(1u == yw__gated_asr_started_get(&stAsrCtx));
  YW_CHECK(1u == stTrace.u32RecFinalCnt);
  YW_CHECK(0u == stTrace.u32RecPreviewCnt);

  /* 3) 随后开口说第二句：绝不因 900 次静音 tick 误触发 bMaxCut，而是正常预览并精准转写第二句 */
  dm_mutex_lock(&stAsrCtx.stLock);
  (void)snprintf(stAsrCtx.acOutText, sizeof(stAsrCtx.acOutText), "%s", "第二句精准转写");
  dm_mutex_unlock(&stAsrCtx.stLock);

  for (u32I = 0u; u32I < 10u; u32I++)
  {
    yw__manual_audio_push(&stAudCtx, ai16Tone, 1600u); /* 1.0s 第二句人声 */
  }
  yw__tick_raw_n(pstPipe, 60u, 10u);
  yw__spin_drain(6u);
  /* 仅开口 10 ticks：若 u32SegTicks 曾空转至 900 >= 666，此处必瞬间误触发 bMaxCut；正确应保持 0 切段 */
  YW_CHECK(1u == yw__gated_asr_started_get(&stAsrCtx));
  YW_CHECK(1u == stTrace.u32RecFinalCnt);
  YW_CHECK(0u == stTrace.u32RecPreviewCnt);

  /* 续说至 36 ticks 触发正常预览 */
  yw__tick_raw_n(pstPipe, 60u, 26u);
  yw__spin_u32_ge(&stTrace.u32RecPreviewCnt, 1u, 200u);
  YW_CHECK(1u == stTrace.u32RecPreviewCnt);
  YW_CHECK(1u == stTrace.u32RecFinalCnt);
  YW_CHECK(0 == strcmp(stTrace.acLastRecPreview, "第二句精准转写"));

  /* 停顿 27 ticks 正常定稿第二句，且送入 ASR 的 PCM 长度仅含 <=0.30s 预卷 + 1.0s 人声，无 30s 死静音 */
  yw__tick_raw_n(pstPipe, 0u, 27u);
  yw__spin_u32_ge(&stTrace.u32RecFinalCnt, 2u, 200u);
  YW_CHECK(2u == stTrace.u32RecFinalCnt);
  YW_CHECK(0 == strcmp(stTrace.acLastRecFinal, "第二句精准转写"));
  dm_mutex_lock(&stAsrCtx.stLock);
  uSecondSamples = stAsrCtx.uLastPcmSamples;
  dm_mutex_unlock(&stAsrCtx.stLock);
  YW_CHECK((uSecondSamples >= 16000u) && (uSecondSamples <= (16000u + 4800u)));

  /* 4) 第二句落字后再静默片刻直接停录：干净归 IDLE、无报错 */
  yw__manual_audio_push(&stAudCtx, ai16Quiet, 1600u);
  yw__tick_raw_n(pstPipe, 0u, 10u);
  YW_CHECK(DM_SUCCESS == yw_voice_pipe_stop(pstPipe, u64Utter));
  yw__spin_flag(&stTrace.iDone, 300u);
  YW_CHECK(1 == stTrace.iDone);
  YW_CHECK(0 == stTrace.i32FinalWarn);
  YW_CHECK(YW_VST_IDLE == yw_voice_pipe_state_get(pstPipe));

  yw_voice_pipe_destroy(pstPipe);
  yw_asr_svc_destroy(pstAsr);
  yw_audio_cap_destroy(pstAudio);
  yw_manifest_destroy(pstMf);
  dm_cond_destroy(&stAsrCtx.stCond);
  dm_mutex_destroy(&stAsrCtx.stLock);
  dm_mutex_destroy(&stAudCtx.stLock);
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  (void)dm_fs_rm_rf(acRoot);
  return;
}

int main(int iArgc, char **ppcArgv)
{
  dm_mem_tag_stat_st stStat;
  const char *pcRimeDir = (iArgc > 1) ? ppcArgv[1] : NULL;

  dm_mem_tag_init();
  yw__test_voice_pipeline_full();
  yw__test_streaming_auto_segment();
  yw__test_seg_seq_monotonic();
  yw__test_long_speech_and_silence_autostop();
  yw__test_preview_period_and_ephemeral_hotwords();
  yw__test_yw030_preview_avalanche_and_adaptive_pause();
  yw__test_yw032_silent_stop_and_spoken_asr();
  yw__test_yw063_pause_silence_trim_and_second_sentence();
  yw__test_list_newline_normalization();
  yw__test_voice_ipc_daemon(pcRimeDir);
  yw__test_single_writer_and_cross_session_secure(pcRimeDir);
  yw__test_sc_voice_seg_seq_wire();

  dm_mem_tag_stat(YW_MEM_TAG_VOICE, &stStat);
  YW_CHECK(0u == stStat.u64LiveBlocks);
  dm_mem_tag_stat(YW_MEM_TAG_ASR, &stStat);
  YW_CHECK(0u == stStat.u64LiveBlocks);
  dm_mem_tag_stat(YW_MEM_TAG_AUDIO, &stStat);
  YW_CHECK(0u == stStat.u64LiveBlocks);
  dm_mem_tag_stat(YW_MEM_TAG_HOTWORD, &stStat);
  YW_CHECK(0u == stStat.u64LiveBlocks);
  dm_mem_tag_stat(YW_MEM_TAG_MANIFEST, &stStat);
  YW_CHECK(0u == stStat.u64LiveBlocks);
  dm_mem_tag_stat(DM_MEM_TAG_SCENARIO, &stStat);
  YW_CHECK(0u == stStat.u64LiveBlocks);
  YW_CHECK(0u == dm_mem_bad_free_count());

  printf("[test_voice_pipe] passed=%d failed=%d\n", g_iPass, g_iFail);
  return (0 == g_iFail) ? 0 : 1;
}
