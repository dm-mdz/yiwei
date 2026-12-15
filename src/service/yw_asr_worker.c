/**
 ******************************************************************************
 * @file    yw_asr_worker.c
 * @brief   --voice-worker 独立推理引擎、Qwen3-ASR 模型探测与热词/标签清洗实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.svc.asr"
#include "yw_asr_internal.h"
#include "../plat/yw_plat_proc.h"
#include "../proto/yw_err.h"
#include "yw_cfg.h"
#include <dm.h>
#include <dm/log.h>
#include <dm/mem.h>

#include <stdio.h>  /* fopen / fseek / ftell / fclose / snprintf */
#include <stdlib.h> /* getenv */
#include <string.h> /* memcpy / memmove / memset / strcmp / strlen / strstr */

#if defined(YW_HAVE_SHERPA_ONNX)
#include <sherpa-onnx/c-api/c-api.h>
#endif

/* ==================== 能量检测与热词/文本清洗工具 ==================== */

int yw__asr_has_voice_energy(dm_in const yw_pcm_buf_st *pstPcm)
{
  uint64 u64SumAbs = 0u;
  int32 i32Peak = 0;
  size_t uI = 0u;

  if ((NULL == pstPcm) || (NULL == pstPcm->pi16Samples) || (0u == pstPcm->uSampleCount))
  {
    return 0;
  }
  for (uI = 0u; uI < pstPcm->uSampleCount; uI++)
  {
    int32 i32S = (int32)pstPcm->pi16Samples[uI];
    int32 i32A = (i32S < 0) ? (-i32S) : i32S;
    if (i32A > i32Peak)
    {
      i32Peak = i32A;
    }
    u64SumAbs += (uint64)i32A;
  }
  if ((i32Peak < 300) || ((u64SumAbs / (uint64)pstPcm->uSampleCount) < 35u))
  {
    return 0;
  }
  return 1;
}

static int yw__asr_is_ws(dm_in uint8 u8Ch)
{
  return ((' ' == (char)u8Ch) || ('\t' == (char)u8Ch) || ('\r' == (char)u8Ch) ||
          ('\n' == (char)u8Ch))
             ? 1
             : 0;
}

static int yw__asr_is_hw_delim(dm_in const char *pcP, dm_out size_t *puStepOut)
{
  const uint8 *pu8P = (const uint8 *)pcP;

  if ((',' == pcP[0]) || (';' == pcP[0]) || ('\n' == pcP[0]) || ('\r' == pcP[0]))
  {
    *puStepOut = 1u;
    return 1;
  }
  if ((0xEFu == pu8P[0]) && (0xBCu == pu8P[1]) && (0x8Cu == pu8P[2]))
  {
    *puStepOut = 3u;
    return 1;
  }
  if ((0xE3u == pu8P[0]) && (0x80u == pu8P[1]) && (0x81u == pu8P[2]))
  {
    *puStepOut = 3u;
    return 1;
  }
  *puStepOut = 0u;
  return 0;
}

static int yw__asr_hw_dup(dm_in const char (*paacSeen)[96], dm_in uint32 u32Cnt,
                          dm_in const char *pcItem)
{
  uint32 u32I = 0u;

  for (u32I = 0u; u32I < u32Cnt; u32I++)
  {
    if (0 == strcmp(paacSeen[u32I], pcItem))
    {
      return 1;
    }
  }
  return 0;
}

int yw_asr_format_qwen3_hotwords(dm_in const char *pcRaw, dm_out char *pcOut, dm_in size_t uCap,
                                 dm_out uint32 *pu32CountOut)
{
  char aacSeen[YW_ASR_HOTWORD_MAX_ITEMS][96];
  uint32 u32Cnt = 0u;
  size_t uOutLen = 0u;
  const char *pcP = pcRaw;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return DM_INVALID;
  }
  pcOut[0] = '\0';
  if (NULL != pu32CountOut)
  {
    *pu32CountOut = 0u;
  }
  if ((NULL == pcRaw) || ('\0' == pcRaw[0]))
  {
    return DM_SUCCESS;
  }
  memset(aacSeen, 0, sizeof(aacSeen));
  while (('\0' != *pcP) && (u32Cnt < YW_ASR_HOTWORD_MAX_ITEMS))
  {
    const char *pcTokStart = pcP;
    const char *pcTokEnd = NULL;
    size_t uStep = 0u;
    size_t uTokLen = 0u;
    char acItem[96];

    while (('\0' != *pcP) && (0 == yw__asr_is_hw_delim(pcP, &uStep)))
    {
      pcP++;
    }
    pcTokEnd = pcP;
    if (uStep > 0u)
    {
      pcP += uStep;
    }
    while ((pcTokStart < pcTokEnd) && (0 != yw__asr_is_ws((uint8)*pcTokStart)))
    {
      pcTokStart++;
    }
    while ((pcTokEnd > pcTokStart) && (0 != yw__asr_is_ws((uint8) * (pcTokEnd - 1))))
    {
      pcTokEnd--;
    }
    uTokLen = (size_t)(pcTokEnd - pcTokStart);
    if ((0u == uTokLen) || (uTokLen >= sizeof(acItem)))
    {
      continue;
    }
    memcpy(acItem, pcTokStart, uTokLen);
    acItem[uTokLen] = '\0';
    if (0 != yw__asr_hw_dup((const char (*)[96])aacSeen, u32Cnt, acItem))
    {
      continue;
    }
    if ((uOutLen + uTokLen + ((u32Cnt > 0u) ? 1u : 0u) + 1u) > uCap)
    {
      break;
    }
    if (u32Cnt > 0u)
    {
      pcOut[uOutLen++] = ',';
    }
    memcpy(pcOut + uOutLen, acItem, uTokLen);
    uOutLen += uTokLen;
    pcOut[uOutLen] = '\0';
    memcpy(aacSeen[u32Cnt], acItem, uTokLen + 1u);
    u32Cnt++;
  }
  if (NULL != pu32CountOut)
  {
    *pu32CountOut = u32Cnt;
  }
  return DM_SUCCESS;
}

static char yw__asr_ascii_lower(dm_in char cCh)
{
  if ((cCh >= 'A') && (cCh <= 'Z'))
  {
    return (char)(cCh + ('a' - 'A'));
  }
  return cCh;
}

static int yw__asr_str_ieq(dm_in const char *pcA, dm_in const char *pcB)
{
  size_t uI = 0u;

  if ((NULL == pcA) || (NULL == pcB))
  {
    return 0;
  }
  while (('\0' != pcA[uI]) && ('\0' != pcB[uI]))
  {
    if (yw__asr_ascii_lower(pcA[uI]) != yw__asr_ascii_lower(pcB[uI]))
    {
      return 0;
    }
    uI++;
  }
  return (pcA[uI] == pcB[uI]) ? 1 : 0;
}

static int yw__asr_is_ascii_alnum(dm_in uint8 u8Ch)
{
  return (((u8Ch >= (uint8)'A') && (u8Ch <= (uint8)'Z')) ||
          ((u8Ch >= (uint8)'a') && (u8Ch <= (uint8)'z')) ||
          ((u8Ch >= (uint8)'0') && (u8Ch <= (uint8)'9')))
             ? 1
             : 0;
}

static int yw__asr_is_ascii_space(dm_in uint8 u8Ch)
{
  return ((' ' == (char)u8Ch) || ('\t' == (char)u8Ch) || ('\r' == (char)u8Ch) ||
          ('\n' == (char)u8Ch))
             ? 1
             : 0;
}

static void yw__asr_norm_ascii_case(dm_io char *pcBuf, dm_in size_t uLen)
{
  size_t uI = 0u;

  while (uI < uLen)
  {
    size_t uStart = uI;
    size_t uLetters = 0u;
    size_t uUpper = 0u;

    while ((uI < uLen) && ((0 != yw__asr_is_ascii_alnum((uint8)pcBuf[uI])) || ('\'' == pcBuf[uI])))
    {
      uint8 u8C = (uint8)pcBuf[uI];
      if ((u8C >= (uint8)'A') && (u8C <= (uint8)'Z'))
      {
        uLetters++;
        uUpper++;
      }
      else if ((u8C >= (uint8)'a') && (u8C <= (uint8)'z'))
      {
        uLetters++;
      }
      uI++;
    }
    if ((uLetters >= 1u) && (uUpper == uLetters))
    {
      size_t uJ = 0u;
      for (uJ = uStart; uJ < uI; uJ++)
      {
        if ((pcBuf[uJ] >= 'A') && (pcBuf[uJ] <= 'Z'))
        {
          pcBuf[uJ] = (char)(pcBuf[uJ] + ('a' - 'A'));
        }
      }
    }
    if (uI == uStart)
    {
      uI++;
    }
  }
  return;
}

int yw_asr_clean_stream_text(dm_in const char *pcRaw, dm_out char *pcClean, dm_in size_t uCap)
{
  size_t uInLen = 0u;
  size_t uI = 0u;
  size_t uOut = 0u;

  if ((NULL == pcClean) || (0u == uCap))
  {
    return DM_INVALID;
  }
  pcClean[0] = '\0';
  if ((NULL == pcRaw) || ('\0' == pcRaw[0]))
  {
    return YW_ERR_VOICE_EMPTY;
  }
  uInLen = strlen(pcRaw);
  while ((uI < uInLen) && (0 != yw__asr_is_ascii_space((uint8)pcRaw[uI])))
  {
    uI++;
  }
  while ((uI < uInLen) && ((uOut + 1u) < uCap))
  {
    if (0 != yw__asr_is_ascii_space((uint8)pcRaw[uI]))
    {
      size_t uNext = uI;
      while ((uNext < uInLen) && (0 != yw__asr_is_ascii_space((uint8)pcRaw[uNext])))
      {
        uNext++;
      }
      if ((uOut > 0u) && (uNext < uInLen) &&
          (0 != yw__asr_is_ascii_alnum((uint8)pcClean[uOut - 1u])) &&
          (0 != yw__asr_is_ascii_alnum((uint8)pcRaw[uNext])))
      {
        pcClean[uOut++] = ' ';
      }
      uI = uNext;
      continue;
    }
    pcClean[uOut++] = pcRaw[uI++];
  }
  pcClean[uOut] = '\0';
  if (0u == uOut)
  {
    return YW_ERR_VOICE_EMPTY;
  }
  yw__asr_norm_ascii_case(pcClean, uOut);
  return DM_SUCCESS;
}

int yw__asr_strip_special_tags(dm_io char *pcText)
{
  size_t uRead = 0u;
  size_t uWrite = 0u;

  if (NULL == pcText)
  {
    return YW_ERR_VOICE_EMPTY;
  }
  if (NULL != strstr(pcText, "<|nospeech|>"))
  {
    pcText[0] = '\0';
    return YW_ERR_VOICE_NOISE;
  }
  while ('\0' != pcText[uRead])
  {
    if (('<' == pcText[uRead]) && ('|' == pcText[uRead + 1u]))
    {
      const char *pcEnd = strstr(pcText + uRead + 2u, "|>");
      if (NULL != pcEnd)
      {
        uRead = (size_t)((pcEnd + 2) - pcText);
        continue;
      }
    }
    pcText[uWrite++] = pcText[uRead++];
  }
  pcText[uWrite] = '\0';
  {
    size_t uLead = 0u;
    while ((uLead < uWrite) && (0 != yw__asr_is_ws((uint8)pcText[uLead])))
    {
      uLead++;
    }
    while ((uWrite > uLead) && (0 != yw__asr_is_ws((uint8)pcText[uWrite - 1u])))
    {
      uWrite--;
    }
    if (uLead > 0u)
    {
      memmove(pcText, pcText + uLead, uWrite - uLead);
    }
    pcText[uWrite - uLead] = '\0';
  }
  return ('\0' != pcText[0]) ? DM_SUCCESS : YW_ERR_VOICE_EMPTY;
}

/* ==================== 单模型探测、参数解析与 Worker 侧引擎 ==================== */

static int yw__asr_file_exists_nonempty(dm_in const char *pcPath)
{
  FILE *fp = NULL;
  long lSz = 0;

  if ((NULL == pcPath) || ('\0' == pcPath[0]))
  {
    return 0;
  }
  fp = fopen(pcPath, "rb");
  if (NULL == fp)
  {
    return 0;
  }
  if (0 == fseek(fp, 0, SEEK_END))
  {
    lSz = ftell(fp);
  }
  (void)fclose(fp);
  return (lSz > 0) ? 1 : 0;
}

int yw_asr_resolve_qwen3_dir(dm_in const char *pcModelDir, dm_out char *pcDirOut, dm_in size_t uCap)
{
  char acCand[YW__ASR_PATH_CAP];
  char acFile[YW__ASR_PATH_CAP + 64u];
  static const char *const s_apcReqFiles[] = {
      "conv_frontend.onnx",
      "encoder.int8.onnx",
      "decoder.int8.onnx",
      "tokenizer/vocab.json",
  };
  size_t uI = 0u;

  if ((NULL == pcModelDir) || ('\0' == pcModelDir[0]) || (NULL == pcDirOut) || (0u == uCap))
  {
    return DM_INVALID;
  }
  pcDirOut[0] = '\0';
  (void)snprintf(acCand, sizeof(acCand), "%s/%s", pcModelDir, YW_ASR_QWEN3_DIR_NAME);
  for (uI = 0u; uI < (sizeof(s_apcReqFiles) / sizeof(s_apcReqFiles[0])); uI++)
  {
    (void)snprintf(acFile, sizeof(acFile), "%s/%s", acCand, s_apcReqFiles[uI]);
    if (0 == yw__asr_file_exists_nonempty(acFile))
    {
      return YW_ERR_MODEL_MISSING;
    }
  }
  (void)snprintf(pcDirOut, uCap, "%s", acCand);
  return DM_SUCCESS;
}

int yw_asr_resolve_sensevoice_dir(dm_in const char *pcModelDir, dm_out char *pcDirOut,
                                  dm_in size_t uCap, dm_out char *pcModelFileOut,
                                  dm_in size_t uModelFileCap)
{
  char acCand[YW__ASR_PATH_CAP];
  char acTok[YW__ASR_PATH_CAP + 64u];
  char acModel[YW__ASR_PATH_CAP + 64u];

  if ((NULL == pcModelDir) || ('\0' == pcModelDir[0]) || (NULL == pcDirOut) || (0u == uCap))
  {
    return DM_INVALID;
  }
  pcDirOut[0] = '\0';
  if ((NULL != pcModelFileOut) && (uModelFileCap > 0u))
  {
    pcModelFileOut[0] = '\0';
  }
  (void)snprintf(acCand, sizeof(acCand), "%s/%s", pcModelDir, YW_ASR_SENSEVOICE_DIR_NAME);
  (void)snprintf(acTok, sizeof(acTok), "%s/tokens.txt", acCand);
  if (0 == yw__asr_file_exists_nonempty(acTok))
  {
    return YW_ERR_MODEL_MISSING;
  }
  (void)snprintf(acModel, sizeof(acModel), "%s/model.int8.onnx", acCand);
  if (0 == yw__asr_file_exists_nonempty(acModel))
  {
    (void)snprintf(acModel, sizeof(acModel), "%s/model.onnx", acCand);
    if (0 == yw__asr_file_exists_nonempty(acModel))
    {
      return YW_ERR_MODEL_MISSING;
    }
  }
  (void)snprintf(pcDirOut, uCap, "%s", acCand);
  if ((NULL != pcModelFileOut) && (uModelFileCap > 0u))
  {
    (void)snprintf(pcModelFileOut, uModelFileCap, "%s", acModel);
  }
  return DM_SUCCESS;
}

static int yw__asr_parse_model_pref(dm_in const char *pcPref)
{
  if ((NULL == pcPref) || ('\0' == pcPref[0]) || (0 != yw__asr_str_ieq(pcPref, "auto")))
  {
    return 0; /* auto: Qwen3 优先，缺省回退 SenseVoice */
  }
  if ((0 != yw__asr_str_ieq(pcPref, "qwen3")) || (0 != yw__asr_str_ieq(pcPref, "qwen3-asr")) ||
      (0 != yw__asr_str_ieq(pcPref, YW_ASR_MANIFEST_MODEL_ID)) ||
      (0 != yw__asr_str_ieq(pcPref, YW_ASR_QWEN3_DIR_NAME)))
  {
    return 1; /* 显式指定 Qwen3-ASR */
  }
  if ((0 != yw__asr_str_ieq(pcPref, "sensevoice")) ||
      (0 != yw__asr_str_ieq(pcPref, "sensevoice-small")) ||
      (0 != yw__asr_str_ieq(pcPref, YW_ASR_SENSEVOICE_DIR_NAME)))
  {
    return 2; /* 显式指定 SenseVoice */
  }
  DM_LOG_WARN("unknown local ASR model preference '%s', falling back to auto", pcPref);
  return 0;
}

int yw_asr_resolve_local_model(dm_in const char *pcModelDir, dm_in const char *pcPrefModel,
                               dm_out yw_asr_local_model_et *peKindOut, dm_out char *pcDirOut,
                               dm_in size_t uCap)
{
  const char *pcEnv = getenv("YIWEI_LOCAL_MODEL");
  const char *pcUsePref = NULL;
  int iPref = 0;

  if (NULL != peKindOut)
  {
    *peKindOut = YW_ASR_LOCAL_NONE;
  }
  if ((NULL == pcModelDir) || ('\0' == pcModelDir[0]) || (NULL == pcDirOut) || (0u == uCap))
  {
    return DM_INVALID;
  }
  pcDirOut[0] = '\0';
  if ((NULL == pcEnv) || ('\0' == pcEnv[0]))
  {
    pcEnv = getenv("YIWEI_ASR_MODEL");
  }
  pcUsePref = ((NULL != pcEnv) && ('\0' != pcEnv[0])) ? pcEnv : pcPrefModel;
  iPref = yw__asr_parse_model_pref(pcUsePref);

  if (1 == iPref)
  {
    if (DM_SUCCESS == yw_asr_resolve_qwen3_dir(pcModelDir, pcDirOut, uCap))
    {
      if (NULL != peKindOut)
      {
        *peKindOut = YW_ASR_LOCAL_QWEN3;
      }
      return DM_SUCCESS;
    }
    return YW_ERR_MODEL_MISSING;
  }
  if (2 == iPref)
  {
    if (DM_SUCCESS == yw_asr_resolve_sensevoice_dir(pcModelDir, pcDirOut, uCap, NULL, 0u))
    {
      if (NULL != peKindOut)
      {
        *peKindOut = YW_ASR_LOCAL_SENSEVOICE;
      }
      return DM_SUCCESS;
    }
    return YW_ERR_MODEL_MISSING;
  }

  /* auto 选型：优先 Qwen3-ASR 保持既有 Windows/Mac 零破坏兼容，仅存 SenseVoice 时自动启用 */
  if (DM_SUCCESS == yw_asr_resolve_qwen3_dir(pcModelDir, pcDirOut, uCap))
  {
    if (NULL != peKindOut)
    {
      *peKindOut = YW_ASR_LOCAL_QWEN3;
    }
    return DM_SUCCESS;
  }
  if (DM_SUCCESS == yw_asr_resolve_sensevoice_dir(pcModelDir, pcDirOut, uCap, NULL, 0u))
  {
    if (NULL != peKindOut)
    {
      *peKindOut = YW_ASR_LOCAL_SENSEVOICE;
    }
    return DM_SUCCESS;
  }
  return YW_ERR_MODEL_MISSING;
}

const char *yw_asr_sensevoice_lang_str(dm_in uint8 u8VoiceLang)
{
  if (YW_VOICE_LANG_ZH == u8VoiceLang)
  {
    return "zh";
  }
  if (YW_VOICE_LANG_EN == u8VoiceLang)
  {
    return "en";
  }
  return "auto";
}

const char *yw_asr_resolve_provider(dm_in const char *pcPrefProvider)
{
  const char *pcEnv = getenv("YIWEI_ASR_PROVIDER");
  const char *pcUse = ((NULL != pcEnv) && ('\0' != pcEnv[0])) ? pcEnv : pcPrefProvider;

  if ((NULL == pcUse) || ('\0' == pcUse[0]) || (0 != yw__asr_str_ieq(pcUse, "cpu")))
  {
    return "cpu";
  }
  if (0 != yw__asr_str_ieq(pcUse, "coreml"))
  {
    return (DM_TRUE == yw_plat_proc_is_macos()) ? "coreml" : "cpu";
  }
  if (0 != yw__asr_str_ieq(pcUse, "directml"))
  {
    return (DM_TRUE == yw_plat_proc_is_windows()) ? "directml" : "cpu";
  }
  if (0 != yw__asr_str_ieq(pcUse, "cuda"))
  {
    return "cuda";
  }
  if (0 != yw__asr_str_ieq(pcUse, "xnnpack"))
  {
    return "xnnpack";
  }
  return "cpu";
}

static uint32 yw__asr_parse_u32_pos(dm_in const char *pcStr)
{
  uint32 u32Val = 0u;
  size_t uI = 0u;

  if ((NULL == pcStr) || ('\0' == pcStr[0]))
  {
    return 0u;
  }
  for (uI = 0u; '\0' != pcStr[uI]; uI++)
  {
    if ((pcStr[uI] < '0') || (pcStr[uI] > '9'))
    {
      return 0u;
    }
    if (u32Val > 1000u)
    {
      return YW_ASR_THREADS_MAX;
    }
    u32Val = (u32Val * 10u) + (uint32)(pcStr[uI] - '0');
  }
  return u32Val;
}

uint32 yw_asr_resolve_threads(dm_in uint32 u32CfgThreads)
{
  const char *pcEnv = getenv("YIWEI_ASR_THREADS");
  uint32 u32Use = 0u;

  if ((NULL != pcEnv) && ('\0' != pcEnv[0]))
  {
    u32Use = yw__asr_parse_u32_pos(pcEnv);
  }
  if (0u == u32Use)
  {
    u32Use = u32CfgThreads;
  }
  if (0u == u32Use)
  {
    u32Use = yw_plat_proc_llm_threads();
  }
  if (u32Use < 1u)
  {
    return 1u;
  }
  if (u32Use > YW_ASR_THREADS_MAX)
  {
    return YW_ASR_THREADS_MAX;
  }
  return u32Use;
}

#if defined(YW_HAVE_SHERPA_ONNX)
typedef struct yw__asr_worker_eng
{
  const SherpaOnnxOfflineRecognizer *pstRec;
  const SherpaOnnxVoiceActivityDetector *pstVad;
  yw_asr_local_model_et eModelKind;
  uint8 u8LoadedLang;
  char acModelRoot[YW__ASR_PATH_CAP];
  char acModelDir[YW__ASR_PATH_CAP];
  char acModelFile[YW__ASR_PATH_CAP + 64u];
  char acLocalModelPref[64];
  char acProviderPref[32];
  uint32 u32ThreadsPref;
} yw__asr_worker_eng_st;

static void yw__asr_worker_unload(dm_io yw__asr_worker_eng_st *pstEng)
{
  if (NULL == pstEng)
  {
    return;
  }
  if (NULL != pstEng->pstRec)
  {
    SherpaOnnxDestroyOfflineRecognizer(pstEng->pstRec);
    pstEng->pstRec = NULL;
  }
  if (NULL != pstEng->pstVad)
  {
    SherpaOnnxDestroyVoiceActivityDetector(pstEng->pstVad);
    pstEng->pstVad = NULL;
  }
  pstEng->eModelKind = YW_ASR_LOCAL_NONE;
  pstEng->u8LoadedLang = 0u;
  return;
}

static int yw__asr_worker_ensure_rec(dm_io yw__asr_worker_eng_st *pstEng, dm_in uint8 u8VoiceLang)
{
  char acConv[YW__ASR_PATH_CAP + 64u];
  char acEnc[YW__ASR_PATH_CAP + 64u];
  char acDec[YW__ASR_PATH_CAP + 64u];
  char acTok[YW__ASR_PATH_CAP + 64u];
  char acVad[YW__ASR_PATH_CAP + 64u];
  yw_asr_local_model_et eKind = YW_ASR_LOCAL_NONE;
  const char *pcProvider = NULL;
  uint32 u32Threads = 1u;
  SherpaOnnxOfflineRecognizerConfig stCfg;
  int iRc = DM_SUCCESS;

  if (NULL != pstEng->pstRec)
  {
    if ((YW_ASR_LOCAL_SENSEVOICE == pstEng->eModelKind) && (pstEng->u8LoadedLang != u8VoiceLang))
    {
      /* SenseVoice 语言模式绑定在识别器配置上：仅重建 recognizer（复用 VAD 与子进程 PID） */
      DM_LOG_INFO("reloading sensevoice recognizer for language=%s",
                  yw_asr_sensevoice_lang_str(u8VoiceLang));
      SherpaOnnxDestroyOfflineRecognizer(pstEng->pstRec);
      pstEng->pstRec = NULL;
    }
    else
    {
      return DM_SUCCESS;
    }
  }

  iRc = yw_asr_resolve_local_model(pstEng->acModelRoot, pstEng->acLocalModelPref, &eKind,
                                   pstEng->acModelDir, sizeof(pstEng->acModelDir));
  if (DM_SUCCESS != iRc)
  {
    DM_LOG_WARN("local ASR model missing under %s (pref=%s)", pstEng->acModelRoot,
                pstEng->acLocalModelPref);
    return iRc;
  }

  pcProvider = yw_asr_resolve_provider(pstEng->acProviderPref);
  u32Threads = yw_asr_resolve_threads(pstEng->u32ThreadsPref);

  memset(&stCfg, 0, sizeof(stCfg));
  stCfg.feat_config.sample_rate = (int32_t)YW_AUDIO_SAMPLE_RATE;
  stCfg.feat_config.feature_dim = 80;
  stCfg.model_config.num_threads = (int32_t)u32Threads;
  stCfg.model_config.provider = pcProvider;
  stCfg.decoding_method = "greedy_search";

  if (YW_ASR_LOCAL_SENSEVOICE == eKind)
  {
    iRc = yw_asr_resolve_sensevoice_dir(pstEng->acModelRoot, pstEng->acModelDir,
                                        sizeof(pstEng->acModelDir), pstEng->acModelFile,
                                        sizeof(pstEng->acModelFile));
    if (DM_SUCCESS != iRc)
    {
      return iRc;
    }
    (void)snprintf(acTok, sizeof(acTok), "%s/tokens.txt", pstEng->acModelDir);
    stCfg.model_config.sense_voice.model = pstEng->acModelFile;
    stCfg.model_config.sense_voice.language = yw_asr_sensevoice_lang_str(u8VoiceLang);
    stCfg.model_config.sense_voice.use_itn = 1;
    stCfg.model_config.tokens = acTok;
  }
  else
  {
    (void)snprintf(acConv, sizeof(acConv), "%s/conv_frontend.onnx", pstEng->acModelDir);
    (void)snprintf(acEnc, sizeof(acEnc), "%s/encoder.int8.onnx", pstEng->acModelDir);
    (void)snprintf(acDec, sizeof(acDec), "%s/decoder.int8.onnx", pstEng->acModelDir);
    (void)snprintf(acTok, sizeof(acTok), "%s/tokenizer", pstEng->acModelDir);

    stCfg.model_config.qwen3_asr.conv_frontend = acConv;
    stCfg.model_config.qwen3_asr.encoder = acEnc;
    stCfg.model_config.qwen3_asr.decoder = acDec;
    stCfg.model_config.qwen3_asr.tokenizer = acTok;
    stCfg.model_config.qwen3_asr.max_total_len = 512;
    stCfg.model_config.qwen3_asr.max_new_tokens = 256;
    stCfg.model_config.qwen3_asr.temperature = 0.0f;
    stCfg.model_config.qwen3_asr.top_p = 1.0f;
    stCfg.model_config.qwen3_asr.seed = 42;
    stCfg.model_config.qwen3_asr.hotwords = NULL;
  }

  pstEng->pstRec = SherpaOnnxCreateOfflineRecognizer(&stCfg);
  if ((NULL == pstEng->pstRec) && (0 != strcmp(pcProvider, "cpu")))
  {
    DM_LOG_WARN("SherpaOnnxCreateOfflineRecognizer(kind=%d, provider=%s) failed, fallback to cpu",
                (int)eKind, pcProvider);
    pcProvider = "cpu";
    stCfg.model_config.provider = pcProvider;
    pstEng->pstRec = SherpaOnnxCreateOfflineRecognizer(&stCfg);
  }
  if (NULL == pstEng->pstRec)
  {
    DM_LOG_ERROR("SherpaOnnxCreateOfflineRecognizer(kind=%d) failed", (int)eKind);
    return DM_FAILD;
  }
  pstEng->eModelKind = eKind;
  pstEng->u8LoadedLang = u8VoiceLang;
  DM_LOG_INFO("local ASR recognizer ready (kind=%s, provider=%s, threads=%u, lang=%s)",
              (YW_ASR_LOCAL_SENSEVOICE == eKind) ? "sensevoice" : "qwen3", pcProvider, u32Threads,
              yw_asr_sensevoice_lang_str(u8VoiceLang));

  if (NULL == pstEng->pstVad)
  {
    (void)snprintf(acVad, sizeof(acVad), "%s/silero_vad.onnx", pstEng->acModelRoot);
    if (0 != yw__asr_file_exists_nonempty(acVad))
    {
      SherpaOnnxVadModelConfig stVadCfg;
      memset(&stVadCfg, 0, sizeof(stVadCfg));
      stVadCfg.silero_vad.model = acVad;
      stVadCfg.silero_vad.threshold = 0.40f;
      stVadCfg.silero_vad.min_silence_duration = 0.35f;
      stVadCfg.silero_vad.min_speech_duration = 0.12f;
      stVadCfg.silero_vad.window_size = 512;
      stVadCfg.silero_vad.max_speech_duration = 25.0f;
      stVadCfg.sample_rate = (int32_t)YW_AUDIO_SAMPLE_RATE;
      stVadCfg.num_threads = 1;
      stVadCfg.provider = "cpu";
      pstEng->pstVad = SherpaOnnxCreateVoiceActivityDetector(&stVadCfg, 30.0f);
    }
  }
  return DM_SUCCESS;
}

static int yw__qwen3_extract_vad(dm_in const SherpaOnnxVoiceActivityDetector *pstVad,
                                 dm_in const float *pfIn, dm_in size_t uInCnt,
                                 dm_out float **ppfOut, dm_out size_t *puOutCnt)
{
  size_t uOff = 0u;
  float *pfSpeech = NULL;
  size_t uCap = 0u;
  size_t uLen = 0u;

  *ppfOut = NULL;
  *puOutCnt = 0u;
  SherpaOnnxVoiceActivityDetectorReset(pstVad);
  while (uOff < uInCnt)
  {
    size_t uStep = ((uInCnt - uOff) >= 512u) ? 512u : (uInCnt - uOff);
    SherpaOnnxVoiceActivityDetectorAcceptWaveform(pstVad, pfIn + uOff, (int32_t)uStep);
    uOff += uStep;
  }
  SherpaOnnxVoiceActivityDetectorFlush(pstVad);
  while (0 == SherpaOnnxVoiceActivityDetectorEmpty(pstVad))
  {
    const SherpaOnnxSpeechSegment *pstSeg = SherpaOnnxVoiceActivityDetectorFront(pstVad);
    if ((NULL != pstSeg) && (pstSeg->n > 0) && (NULL != pstSeg->samples))
    {
      size_t uNeed = uLen + (size_t)pstSeg->n;
      if (uNeed > uCap)
      {
        size_t uNewCap = (uCap > 0u) ? uCap : 16000u;
        float *pfNew = NULL;
        while (uNewCap < uNeed)
        {
          uNewCap *= 2u;
        }
        pfNew = (NULL == pfSpeech) ? (float *)dm_malloc_tag(uNewCap * sizeof(float), YW_MEM_TAG_ASR)
                                   : (float *)dm_realloc_tag(pfSpeech, uNewCap * sizeof(float));
        if (NULL == pfNew)
        {
          dm_free_tag(pfSpeech);
          SherpaOnnxDestroySpeechSegment(pstSeg);
          return DM_ALLOC;
        }
        pfSpeech = pfNew;
        uCap = uNewCap;
      }
      memcpy(pfSpeech + uLen, pstSeg->samples, (size_t)pstSeg->n * sizeof(float));
      uLen += (size_t)pstSeg->n;
    }
    if (NULL != pstSeg)
    {
      SherpaOnnxDestroySpeechSegment(pstSeg);
    }
    SherpaOnnxVoiceActivityDetectorPop(pstVad);
  }
  *ppfOut = pfSpeech;
  *puOutCnt = uLen;
  return DM_SUCCESS;
}

static const char *yw__qwen3_lang_option(dm_in uint8 u8VoiceLang)
{
  if (YW_VOICE_LANG_ZH == u8VoiceLang)
  {
    return "Chinese";
  }
  if (YW_VOICE_LANG_EN == u8VoiceLang)
  {
    return "English";
  }
  return NULL;
}

static int yw__asr_worker_infer(dm_io yw__asr_worker_eng_st *pstEng, dm_in const int16 *pi16Pcm,
                                dm_in uint32 u32Samples, dm_in const char *pcHotwords,
                                dm_in bool_t bPartial, dm_in uint8 u8VoiceLang,
                                dm_out char *pcTextOut, dm_in size_t uCap)
{
  yw_pcm_buf_st stView;
  float *pfAll = NULL;
  float *pfSpeech = NULL;
  const float *pfUse = NULL;
  char acCleanHw[YW__ASR_HW_CAP];
  size_t uUseCnt = 0u;
  const SherpaOnnxOfflineStream *pstStream = NULL;
  const SherpaOnnxOfflineRecognizerResult *pstRes = NULL;
  uint32 u32I = 0u;
  int iRc = YW_ERR_VOICE_EMPTY;

  pcTextOut[0] = '\0';
  if ((NULL == pi16Pcm) || (0u == u32Samples))
  {
    return YW_ERR_VOICE_EMPTY;
  }
  memset(&stView, 0, sizeof(stView));
  stView.pi16Samples = (int16 *)(uintptr_t)pi16Pcm;
  stView.uSampleCount = (size_t)u32Samples;
  if (0 == yw__asr_has_voice_energy(&stView))
  {
    return YW_ERR_VOICE_EMPTY;
  }
  iRc = yw__asr_worker_ensure_rec(pstEng, u8VoiceLang);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  acCleanHw[0] = '\0';
  if (YW_ASR_LOCAL_QWEN3 == pstEng->eModelKind)
  {
    (void)yw_asr_format_qwen3_hotwords(pcHotwords, acCleanHw, sizeof(acCleanHw), NULL);
  }
  pfAll = (float *)dm_malloc_tag((size_t)u32Samples * sizeof(float), YW_MEM_TAG_ASR);
  if (NULL == pfAll)
  {
    return DM_ALLOC;
  }
  for (u32I = 0u; u32I < u32Samples; u32I++)
  {
    pfAll[u32I] = (float)pi16Pcm[u32I] / 32768.0f;
  }
  pfUse = pfAll;
  uUseCnt = (size_t)u32Samples;
  if ((DM_FALSE == bPartial) && (NULL != pstEng->pstVad))
  {
    size_t uVadCnt = 0u;
    if ((DM_SUCCESS ==
         yw__qwen3_extract_vad(pstEng->pstVad, pfAll, uUseCnt, &pfSpeech, &uVadCnt)) &&
        (uVadCnt >= 1600u))
    {
      pfUse = pfSpeech;
      uUseCnt = uVadCnt;
    }
  }
  pstStream = SherpaOnnxCreateOfflineStream(pstEng->pstRec);
  if (NULL == pstStream)
  {
    dm_free_tag(pfSpeech);
    dm_free_tag(pfAll);
    return DM_ALLOC;
  }
  if (YW_ASR_LOCAL_QWEN3 == pstEng->eModelKind)
  {
    const char *pcLangOpt = yw__qwen3_lang_option(u8VoiceLang);
    if (NULL != pcLangOpt)
    {
      SherpaOnnxOfflineStreamSetOption(pstStream, "language", pcLangOpt);
    }
    if ('\0' != acCleanHw[0])
    {
      SherpaOnnxOfflineStreamSetOption(pstStream, "hotwords", acCleanHw);
    }
  }
  SherpaOnnxAcceptWaveformOffline(pstStream, (int32_t)YW_AUDIO_SAMPLE_RATE, pfUse,
                                  (int32_t)uUseCnt);
  SherpaOnnxDecodeOfflineStream(pstEng->pstRec, pstStream);
  pstRes = SherpaOnnxGetOfflineStreamResult(pstStream);
  iRc = YW_ERR_VOICE_EMPTY;
  if ((NULL != pstRes) && (NULL != pstRes->text))
  {
    (void)snprintf(pcTextOut, uCap, "%s", pstRes->text);
    iRc = yw__asr_strip_special_tags(pcTextOut);
  }
  if (NULL != pstRes)
  {
    SherpaOnnxDestroyOfflineRecognizerResult(pstRes);
  }
  SherpaOnnxDestroyOfflineStream(pstStream);
  dm_free_tag(pfSpeech);
  dm_free_tag(pfAll);
  return iRc;
}
#endif

static int yw__vw_send_resp(dm_in int iErr, dm_in const char *pcText)
{
  uint8 au8Hdr[YW__ASR_VW_RESP_HDR_LEN];
  uint32 u32TextLen = (NULL != pcText) ? (uint32)strlen(pcText) : 0u;

  if (u32TextLen >= YW__ASR_VW_MAX_TEXT_BYTES)
  {
    u32TextLen = YW__ASR_VW_MAX_TEXT_BYTES - 1u;
  }
  yw__asr_put_u32(au8Hdr, YW__ASR_VW_MAGIC);
  yw__asr_put_u32(au8Hdr + 4u, (uint32)(int32)iErr);
  yw__asr_put_u32(au8Hdr + 8u, u32TextLen);
  if (DM_SUCCESS != yw_plat_proc_std_write(au8Hdr, sizeof(au8Hdr)))
  {
    return DM_IO;
  }
  if ((u32TextLen > 0u) && (DM_SUCCESS != yw_plat_proc_std_write(pcText, (size_t)u32TextLen)))
  {
    return DM_IO;
  }
  return DM_SUCCESS;
}

static int yw__vw_handle_transcribe_req(dm_io void *pvEng, dm_in uint32 u32Flags,
                                        dm_in uint32 u32HwLen, dm_in uint32 u32Samples)
{
  char *pcHw = NULL;
  int16 *pi16Pcm = NULL;
  char *pcText = NULL;
  int iErr = DM_SUCCESS;

  if ((u32HwLen > YW__ASR_VW_MAX_HW_BYTES) || (u32Samples > YW__ASR_VW_MAX_SAMPLES))
  {
    return DM_INVALID;
  }
  if (u32HwLen > 0u)
  {
    pcHw = (char *)dm_malloc_tag((size_t)u32HwLen + 1u, YW_MEM_TAG_ASR);
    if ((NULL == pcHw) || (DM_SUCCESS != yw_plat_proc_std_read(pcHw, (size_t)u32HwLen)))
    {
      dm_free_tag(pcHw);
      return DM_IO;
    }
    pcHw[u32HwLen] = '\0';
  }
  if (u32Samples > 0u)
  {
    size_t uPcmBytes = (size_t)u32Samples * sizeof(int16);
    pi16Pcm = (int16 *)dm_malloc_tag(uPcmBytes, YW_MEM_TAG_ASR);
    if ((NULL == pi16Pcm) || (DM_SUCCESS != yw_plat_proc_std_read(pi16Pcm, uPcmBytes)))
    {
      dm_free_tag(pi16Pcm);
      dm_free_tag(pcHw);
      return DM_IO;
    }
  }
  pcText = (char *)dm_calloc_tag(1u, YW_ASR_TEXT_MAX, YW_MEM_TAG_ASR);
  if (NULL == pcText)
  {
    dm_free_tag(pi16Pcm);
    dm_free_tag(pcHw);
    return yw__vw_send_resp(DM_ALLOC, "");
  }
  {
    uint8 u8VoiceLang = yw__asr_vw_unpack_lang(u32Flags);
#if defined(YW_HAVE_SHERPA_ONNX)
    bool_t bPartial = (0u != (u32Flags & YW__ASR_VW_FLAG_PARTIAL)) ? DM_TRUE : DM_FALSE;
    iErr = yw__asr_worker_infer((yw__asr_worker_eng_st *)pvEng, pi16Pcm, u32Samples, pcHw,
                                bPartial, u8VoiceLang, pcText, YW_ASR_TEXT_MAX);
#else
    (void)pvEng;
    (void)u8VoiceLang;
    iErr = DM_UNSUPPORTED;
#endif
  }
  (void)yw__vw_send_resp(iErr, pcText);
  dm_free_tag(pcText);
  dm_free_tag(pi16Pcm);
  dm_free_tag(pcHw);
  return DM_SUCCESS;
}

int yw_asr_worker_main_ex(dm_in const yw_asr_worker_opt_st *pstOpt)
{
  uint8 au8Hdr[YW__ASR_VW_REQ_HDR_LEN];
#if defined(YW_HAVE_SHERPA_ONNX)
  yw__asr_worker_eng_st stEng;
  memset(&stEng, 0, sizeof(stEng));
  if (NULL != pstOpt)
  {
    if (NULL != pstOpt->pcModelDir)
    {
      (void)snprintf(stEng.acModelRoot, sizeof(stEng.acModelRoot), "%s", pstOpt->pcModelDir);
    }
    if (NULL != pstOpt->pcLocalModel)
    {
      (void)snprintf(stEng.acLocalModelPref, sizeof(stEng.acLocalModelPref), "%s",
                     pstOpt->pcLocalModel);
    }
    if (NULL != pstOpt->pcProvider)
    {
      (void)snprintf(stEng.acProviderPref, sizeof(stEng.acProviderPref), "%s", pstOpt->pcProvider);
    }
    stEng.u32ThreadsPref = pstOpt->u32NumThreads;
  }
#else
  (void)pstOpt;
#endif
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
    u32Magic = yw__asr_get_u32(au8Hdr);
    u32Op = yw__asr_get_u32(au8Hdr + 4u);
    u32Flags = yw__asr_get_u32(au8Hdr + 8u);
    u32HwLen = yw__asr_get_u32(au8Hdr + 12u);
    u32Samples = yw__asr_get_u32(au8Hdr + 16u);
    if (YW__ASR_VW_MAGIC != u32Magic)
    {
      break;
    }
    if (YW__ASR_VW_OP_SHUTDOWN == u32Op)
    {
      (void)yw__vw_send_resp(DM_SUCCESS, "");
      break;
    }
    if (YW__ASR_VW_OP_PREWARM == u32Op)
    {
#if defined(YW_HAVE_SHERPA_ONNX)
      uint8 u8Lang = yw__asr_vw_unpack_lang(u32Flags);
      int iRc = yw__asr_worker_ensure_rec(&stEng, u8Lang);
      if (DM_SUCCESS != yw__vw_send_resp(iRc, ""))
      {
        break;
      }
#else
      if (DM_SUCCESS != yw__vw_send_resp(DM_UNSUPPORTED, ""))
      {
        break;
      }
#endif
      continue;
    }
    if (YW__ASR_VW_OP_TRANSCRIBE == u32Op)
    {
#if defined(YW_HAVE_SHERPA_ONNX)
      if (DM_SUCCESS != yw__vw_handle_transcribe_req(&stEng, u32Flags, u32HwLen, u32Samples))
      {
        break;
      }
#else
      if (DM_SUCCESS != yw__vw_handle_transcribe_req(NULL, u32Flags, u32HwLen, u32Samples))
      {
        break;
      }
#endif
      continue;
    }
    break;
  }
#if defined(YW_HAVE_SHERPA_ONNX)
  yw__asr_worker_unload(&stEng);
#endif
  return 0;
}

int yw_asr_worker_main(dm_in const char *pcModelDir)
{
  yw_asr_worker_opt_st stOpt;

  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pcModelDir = pcModelDir;
  return yw_asr_worker_main_ex(&stOpt);
}
