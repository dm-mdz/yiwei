/**
 ******************************************************************************
 * @file    yw_voice_pipe.c
 * @brief   单模型语音状态机、代次栅栏、分段直出与空闲卸载实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.svc.voice"
#include "yw_voice_pipe.h"
#include "../common/yw_str_util.h"
#include <dm.h>
#include <dm/log.h>
#include <dm/mem.h>

#include <string.h> /* memcpy / memset / strlen */

#define YW__VP_RAW_MAX 8192u
#define YW__VP_HOTWORD_BUF 4096u
#define YW__VP_HEARTBEAT_MS 33u /* 30fps 丝滑音浪推送 */
#define YW__VP_RAW_LEVEL_THRESH 8u
#define YW__VP_RAW_SEG_LONG_TICKS 90u    /* 90 * 33ms ≈ 2.97s (~3.0s) 短段/中长段分界 */
#define YW__VP_RAW_QUIET_SHORT_TICKS 27u /* 短段(<3.0s): 27 * 33ms ≈ 0.89s，保护起句思考停顿 */
#define YW__VP_RAW_QUIET_LONG_TICKS 23u  /* 中长段(>=3.0s): 23 * 33ms ≈ 0.76s，提速定稿 */
#define YW__VP_RAW_MAX_SEG_TICKS 666u    /* 666 * 33ms ≈ 22.0s 强制切段（严守 Qwen3-ASR 512 窗口） */
#define YW__VP_RAW_PREVIEW_TICKS 36u     /* 36 * 33ms ≈ 1.19s 非阻塞预览刷新周期 */
#define YW__VP_EPHEMERAL_HW_CAP 512u
#define YW__VP_RAW_MAX_SEG_SAMPLES ((size_t)22u * (size_t)YW_AUDIO_SAMPLE_RATE)
#define YW__VP_RAW_MIN_SEG_SAMPLES ((size_t)YW_AUDIO_SAMPLE_RATE / 4u)
#define YW__VP_LEAD_PREROLL_SAMPLES ((size_t)4800u) /* 0.30s @ 16kHz 预卷，裁剪死静音不吞首字声母 */
#define YW__VP_STREAM_FEED_TICKS 4u      /* 4 * 33ms = 132ms 增量流式喂入周期 */
#define YW__VP_STREAM_MIN_SAMPLES 1600u  /* 100ms @ 16kHz */
#define YW__VP_STREAM_MAX_SAMPLES 16000u /* 单次最多喂入 1s */
#define YW__VP_AUTO_SEG_QUIET_LVL 10u    /* 音量 < 10 计入自然停顿 */
#define YW__VP_AUTO_SEG_MAX_CP 80u       /* 连续满 80 字强制分段整理不断麦 */

struct yw_voice_pipe
{
  yw_audio_cap_t *pstAudio;
  yw_asr_svc_t *pstAsr;
  yw_hotword_t *pstHotword;

  bool_t bVoiceEnabled;
  uint16 u16IdleUnloadMin;
  uint32 u32IdleUnloadMs;
  uint32 u32SilenceStopMs;

  yw_voice_state_et eState;
  uint64 u64CurSessionID;
  uint64 u64CurUtterID;
  uint32 u32SegSeq;
  uint64 u64LastSpeechMs;
  uint64 u64SegStartMs;
  uint64 u64SecureSessionID;
  bool_t bSecureActive;

  char acCurRawText[YW__VP_RAW_MAX];
  char acAutoSegRaw[YW__VP_RAW_MAX];
  char acEphemeralHotwords[YW__VP_EPHEMERAL_HW_CAP];
  size_t uCommitSampleOff;
  uint32 u32QuietTicks;
  uint32 u32SegTicks;
  uint32 u32PreviewTicks;
  uint32 u32StreamTicks;
  uint8 u8LastLevel;
  bool_t bPartialBusy;
  bool_t bSegSpoken;
  bool_t bUtterSpoken;
  bool_t bPendingPauseCut;
  bool_t bPendingMaxCut;
  bool_t bRawCommittedAny;
  bool_t bUseStreaming;
  bool_t bAutoSegCommitted;
  bool_t bInList;
  uint8 u8LastListOrd;
  dm_timer_st *pstIdleTimer;
  dm_timer_st *pstPartialTimer;

  yw_voice_ev_cb pfOnEv;
  void *pvUser;
};

static void yw__vp_on_timer_close(dm_io dm_handle_st *pstHandle)
{
  dm_free_tag(pstHandle);
  return;
}

static int yw__vp_utf8_eq3(dm_in const char *pcS, dm_in uint8 u8A, dm_in uint8 u8B, dm_in uint8 u8C)
{
  return (((uint8)pcS[0] == u8A) && ((uint8)pcS[1] == u8B) && ((uint8)pcS[2] == u8C)) ? 1 : 0;
}

static int yw__vp_is_list_sep(dm_in const char *pcP)
{
  char c = pcP[0];

  if (('\0' == c) || (',' == c) || (':' == c) || ('.' == c) || (' ' == c) || ('\t' == c) ||
      ('\r' == c) || ('\n' == c))
  {
    return 1;
  }
  if ((0 != pcP[0]) && (0 != pcP[1]) && (0 != pcP[2]))
  {
    /* ，(EF BC 8C) 、(E3 80 81) ：(EF BC 9A) 。(E3 80 82) ；(EF BC 9B) ！(EF BC 81) ？(EF BC 9F) */
    if ((0 != yw__vp_utf8_eq3(pcP, 0xEFu, 0xBCu, 0x8Cu)) ||
        (0 != yw__vp_utf8_eq3(pcP, 0xE3u, 0x80u, 0x81u)) ||
        (0 != yw__vp_utf8_eq3(pcP, 0xEFu, 0xBCu, 0x9Au)) ||
        (0 != yw__vp_utf8_eq3(pcP, 0xE3u, 0x80u, 0x82u)) ||
        (0 != yw__vp_utf8_eq3(pcP, 0xEFu, 0xBCu, 0x9Bu)) ||
        (0 != yw__vp_utf8_eq3(pcP, 0xEFu, 0xBCu, 0x81u)) ||
        (0 != yw__vp_utf8_eq3(pcP, 0xEFu, 0xBCu, 0x9Fu)))
    {
      return 1;
    }
  }
  return 0;
}

static int yw__vp_prev_is_boundary(dm_in const char *pcStart, dm_in size_t uPos)
{
  char c = '\0';

  if (0u == uPos)
  {
    return 1;
  }
  c = pcStart[uPos - 1u];
  if (('\n' == c) || ('\r' == c) || (' ' == c) || ('\t' == c) || ('.' == c) || (',' == c) ||
      (';' == c) || ('!' == c) || ('?' == c) || (':' == c))
  {
    return 1;
  }
  if (uPos >= 3u)
  {
    const char *pcPrev = pcStart + uPos - 3u;
    if ((0 != yw__vp_utf8_eq3(pcPrev, 0xE3u, 0x80u, 0x82u)) ||
        (0 != yw__vp_utf8_eq3(pcPrev, 0xEFu, 0xBCu, 0x81u)) ||
        (0 != yw__vp_utf8_eq3(pcPrev, 0xEFu, 0xBCu, 0x9Fu)) ||
        (0 != yw__vp_utf8_eq3(pcPrev, 0xEFu, 0xBCu, 0x9Bu)) ||
        (0 != yw__vp_utf8_eq3(pcPrev, 0xEFu, 0xBCu, 0x8Cu)) ||
        (0 != yw__vp_utf8_eq3(pcPrev, 0xEFu, 0xBCu, 0x9Au)))
    {
      return 1;
    }
  }
  return 0;
}

static uint8 yw__vp_match_cn_digit(dm_in const char *pcP)
{
  static const uint8 s_au8Dig[10][3] = {
      {0xE4u, 0xB8u, 0x80u}, /* 一 */
      {0xE4u, 0xBAu, 0x8Cu}, /* 二 */
      {0xE4u, 0xB8u, 0x89u}, /* 三 */
      {0xE5u, 0x9Bu, 0x9Bu}, /* 四 */
      {0xE4u, 0xBAu, 0x94u}, /* 五 */
      {0xE5u, 0x85u, 0xADu}, /* 六 */
      {0xE4u, 0xB8u, 0x83u}, /* 七 */
      {0xE5u, 0x85u, 0xABu}, /* 八 */
      {0xE4u, 0xB9u, 0x9Du}, /* 九 */
      {0xE5u, 0x8Du, 0x81u}, /* 十 */
  };
  uint32 uI = 0u;

  for (uI = 0u; uI < 10u; uI++)
  {
    if (0 != yw__vp_utf8_eq3(pcP, s_au8Dig[uI][0], s_au8Dig[uI][1], s_au8Dig[uI][2]))
    {
      return (uint8)(uI + 1u);
    }
  }
  return 0u;
}

static int yw__vp_is_cn_classifier(dm_in const char *pcP)
{
  /* 个(E4 B8 AA) 点(E7 82 B9) 步(E6 AD A5) 条(E6 9D A1) 项(E9 A1 B9) 种(E7 A7 8D) */
  if ((0 != yw__vp_utf8_eq3(pcP, 0xE4u, 0xB8u, 0xAAu)) ||
      (0 != yw__vp_utf8_eq3(pcP, 0xE7u, 0x82u, 0xB9u)) ||
      (0 != yw__vp_utf8_eq3(pcP, 0xE6u, 0xADu, 0xA5u)) ||
      (0 != yw__vp_utf8_eq3(pcP, 0xE6u, 0x9Du, 0xA1u)) ||
      (0 != yw__vp_utf8_eq3(pcP, 0xE9u, 0xA1u, 0xB9u)) ||
      (0 != yw__vp_utf8_eq3(pcP, 0xE7u, 0xA7u, 0x8Du)))
  {
    return 1;
  }
  return 0;
}

static uint8 yw__vp_match_list_marker(dm_in const char *pcStart, dm_in size_t uPos,
                                      dm_in size_t uLen, dm_out size_t *puAdvanceOut)
{
  const char *pcP = pcStart + uPos;
  size_t uRem = uLen - uPos;

  *puAdvanceOut = 0u;
  if (0 == yw__vp_prev_is_boundary(pcStart, uPos))
  {
    return 0u;
  }
  /* 1) 第 + 一..十 + [个/点/步/条/项/种] + 分点分隔符（拒收第一名/第二天等） */
  if ((uRem >= 6u) && (0 != yw__vp_utf8_eq3(pcP, 0xE7u, 0xACu, 0xACu)))
  {
    uint8 u8Ord = yw__vp_match_cn_digit(pcP + 3u);
    if (u8Ord > 0u)
    {
      size_t uAdv = 6u;
      if (((uRem - uAdv) >= 3u) && (0 != yw__vp_is_cn_classifier(pcP + uAdv)))
      {
        uAdv += 3u;
      }
      if (0 != yw__vp_is_list_sep(pcP + uAdv))
      {
        *puAdvanceOut = uAdv;
        return u8Ord;
      }
    }
  }
  /* 2) 首先 / 其次 / 最后 + 分点分隔符 */
  if (uRem >= 6u)
  {
    uint8 u8Disc = 0u;
    if ((0 != yw__vp_utf8_eq3(pcP, 0xE9u, 0xA6u, 0x96u)) &&
        (0 != yw__vp_utf8_eq3(pcP + 3u, 0xE5u, 0x85u, 0x88u)))
    {
      u8Disc = 1u;
    }
    else if ((0 != yw__vp_utf8_eq3(pcP, 0xE5u, 0x85u, 0xB6u)) &&
             (0 != yw__vp_utf8_eq3(pcP + 3u, 0xE6u, 0xACu, 0xA1u)))
    {
      u8Disc = 2u;
    }
    else if ((0 != yw__vp_utf8_eq3(pcP, 0xE6u, 0x9Cu, 0x80u)) &&
             (0 != yw__vp_utf8_eq3(pcP + 3u, 0xE5u, 0x90u, 0x8Eu)))
    {
      u8Disc = 3u;
    }
    if ((u8Disc > 0u) && (0 != yw__vp_is_list_sep(pcP + 6u)))
    {
      *puAdvanceOut = 6u;
      return u8Disc;
    }
  }
  /* 3) 阿拉伯序号：1. / 2. / 1、/ 2、/ 1)（排除 1.8 小数） */
  if ((uRem >= 2u) && (pcP[0] >= '1') && (pcP[0] <= '9'))
  {
    size_t uNumLen = 1u;
    uint8 u8Num = (uint8)(pcP[0] - '0');
    if (('1' == pcP[0]) && ('0' == pcP[1]) && (uRem >= 3u))
    {
      uNumLen = 2u;
      u8Num = 10u;
    }
    if (('.' == pcP[uNumLen]) &&
        (((uPos + uNumLen + 1u) >= uLen) || (pcP[uNumLen + 1u] < '0') || (pcP[uNumLen + 1u] > '9')))
    {
      *puAdvanceOut = uNumLen + 1u;
      return u8Num;
    }
    if ((')' == pcP[uNumLen]) ||
        (((uRem - uNumLen) >= 3u) && ((0 != yw__vp_utf8_eq3(pcP + uNumLen, 0xE3u, 0x80u, 0x81u)) ||
                                      (0 != yw__vp_utf8_eq3(pcP + uNumLen, 0xEFu, 0xBCu, 0x89u)))))
    {
      *puAdvanceOut = uNumLen + ((')' == pcP[uNumLen]) ? 1u : 3u);
      return u8Num;
    }
  }
  return 0u;
}

int yw_voice_pipe_format_list_newlines(dm_in const char *pcIn, dm_io bool_t *pbInList,
                                       dm_io uint8 *pu8LastOrd, dm_out char *pcOut,
                                       dm_in size_t uCap)
{
  size_t uInLen = 0u;
  size_t uPos = 0u;
  size_t uOut = 0u;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return DM_INVALID;
  }
  pcOut[0] = '\0';
  if ((NULL == pcIn) || ('\0' == pcIn[0]))
  {
    return DM_SUCCESS;
  }
  uInLen = strlen(pcIn);
  while ((uPos < uInLen) && ((uOut + 1u) < uCap))
  {
    size_t uAdv = 0u;
    uint8 u8Ord = yw__vp_match_list_marker(pcIn, uPos, uInLen, &uAdv);
    if ((u8Ord > 0u) && (uAdv > 0u))
    {
      bool_t bNeedNl = DM_FALSE;
      if (1u == u8Ord)
      {
        if (NULL != pbInList)
        {
          *pbInList = DM_TRUE;
        }
        if (NULL != pu8LastOrd)
        {
          *pu8LastOrd = 1u;
        }
      }
      else if ((NULL != pbInList) && (DM_TRUE == *pbInList))
      {
        bNeedNl = ((0u == uOut) || ('\n' != pcOut[uOut - 1u])) ? DM_TRUE : DM_FALSE;
        if (NULL != pu8LastOrd)
        {
          *pu8LastOrd = u8Ord;
        }
      }
      if ((DM_TRUE == bNeedNl) && ((uOut + 1u) < uCap))
      {
        if ((uOut > 0u) && (' ' == pcOut[uOut - 1u]))
        {
          uOut--;
        }
        pcOut[uOut++] = '\n';
      }
      if ((uOut + uAdv) >= uCap)
      {
        uAdv = (uCap - 1u) - uOut;
      }
      memcpy(pcOut + uOut, pcIn + uPos, uAdv);
      uOut += uAdv;
      uPos += uAdv;
      continue;
    }
    pcOut[uOut++] = pcIn[uPos++];
  }
  pcOut[uOut] = '\0';
  return DM_SUCCESS;
}

static void yw__vp_emit_utter(dm_io yw_voice_pipe_t *pstPipe, dm_in uint64 u64UtterID,
                              dm_in yw_voice_state_et eState, dm_in int32 i32WarnCode,
                              dm_in const char *pcRaw, dm_in const char *pcFinal)
{
  yw_voice_ev_st stEv;

  if ((NULL == pstPipe) || (NULL == pstPipe->pfOnEv))
  {
    return;
  }
  memset(&stEv, 0, sizeof(stEv));
  stEv.u64UtteranceID = u64UtterID;
  if ((NULL != pcFinal) && ('\0' != pcFinal[0]))
  {
    pstPipe->u32SegSeq++;
    stEv.u32SegSeq = pstPipe->u32SegSeq;
  }
  stEv.eState = eState;
  stEv.u8Level0_100 = (NULL != pstPipe->pstAudio) ? yw_audio_cap_level_get(pstPipe->pstAudio) : 0u;
  stEv.i32WarnCode = i32WarnCode;
  stEv.pcRawPreview = pcRaw;
  stEv.pcFinalText = pcFinal;
  pstPipe->pfOnEv(&stEv, pstPipe->pvUser);
  return;
}

static void yw__vp_emit(dm_io yw_voice_pipe_t *pstPipe, dm_in yw_voice_state_et eState,
                        dm_in int32 i32WarnCode, dm_in const char *pcRaw, dm_in const char *pcFinal)
{
  if (NULL == pstPipe)
  {
    return;
  }
  yw__vp_emit_utter(pstPipe, pstPipe->u64CurUtterID, eState, i32WarnCode, pcRaw, pcFinal);
  return;
}

static void yw__vp_stop_idle_timer(dm_io yw_voice_pipe_t *pstPipe)
{
  if ((NULL != pstPipe) && (NULL != pstPipe->pstIdleTimer) &&
      (!dm_is_closing((dm_handle_st *)pstPipe->pstIdleTimer)))
  {
    (void)dm_timer_stop(pstPipe->pstIdleTimer);
  }
  return;
}

static void yw__vp_on_idle_timeout(dm_io dm_timer_st *pstTimer)
{
  yw_voice_pipe_t *pstPipe = (yw_voice_pipe_t *)pstTimer->data;

  if (NULL == pstPipe)
  {
    return;
  }
  if ((YW_VST_REC == pstPipe->eState) || (YW_VST_ASR == pstPipe->eState))
  {
    return;
  }
  DM_LOG_INFO("voice pipe idle timeout (%u ms): unloading ASR", pstPipe->u32IdleUnloadMs);
  if (NULL != pstPipe->pstAsr)
  {
    (void)yw_asr_svc_unload_async(pstPipe->pstAsr);
  }
  return;
}

static void yw__vp_compose_hotwords(dm_in const yw_voice_pipe_t *pstPipe, dm_out char *pcOut,
                                    dm_in size_t uCap)
{
  char acCfg[YW__VP_HOTWORD_BUF] = {0};
  char acMerged[YW__VP_HOTWORD_BUF] = {0};

  if ((NULL == pcOut) || (0u == uCap))
  {
    return;
  }
  pcOut[0] = '\0';
  if (NULL == pstPipe)
  {
    return;
  }
  if (NULL != pstPipe->pstHotword)
  {
    (void)yw_hotword_format_prompt_list(pstPipe->pstHotword, acCfg, sizeof(acCfg), NULL);
  }
  if ('\0' == pstPipe->acEphemeralHotwords[0])
  {
    yw_str_copy(pcOut, uCap, acCfg);
    return;
  }
  yw_str_copy(acMerged, sizeof(acMerged), pstPipe->acEphemeralHotwords);
  if ('\0' != acCfg[0])
  {
    yw_str_append(acMerged, sizeof(acMerged), ",");
    yw_str_append(acMerged, sizeof(acMerged), acCfg);
  }
  (void)yw_asr_format_qwen3_hotwords(acMerged, pcOut, uCap, NULL);
  return;
}

static void yw__vp_arm_idle_timer(dm_io yw_voice_pipe_t *pstPipe)
{
  if (NULL != pstPipe)
  {
    pstPipe->acEphemeralHotwords[0] = '\0';
  }
  if ((NULL == pstPipe) || (NULL == pstPipe->pstIdleTimer) ||
      (dm_is_closing((dm_handle_st *)pstPipe->pstIdleTimer)))
  {
    return;
  }
  (void)dm_timer_stop(pstPipe->pstIdleTimer);
  if (pstPipe->u32IdleUnloadMs > 0u)
  {
    (void)dm_timer_start(pstPipe->pstIdleTimer, yw__vp_on_idle_timeout,
                         (uint64)pstPipe->u32IdleUnloadMs, 0u);
  }
  return;
}

void yw_voice_pipe_count_text(dm_in const char *pcUtf8, dm_out uint32 *pu32Utf16Out,
                              dm_out uint32 *pu32CpOut)
{
  const uint8 *pu8P = (const uint8 *)pcUtf8;
  uint32 u32Utf16 = 0u;
  uint32 u32Cp = 0u;

  if (NULL != pu32Utf16Out)
  {
    *pu32Utf16Out = 0u;
  }
  if (NULL != pu32CpOut)
  {
    *pu32CpOut = 0u;
  }
  if (NULL == pcUtf8)
  {
    return;
  }
  while (0u != *pu8P)
  {
    uint8 u8Lead = *pu8P;
    if ((u8Lead >= 0xC2u) && (u8Lead <= 0xDFu) && (0x80u == (pu8P[1] & 0xC0u)))
    {
      u32Cp++;
      u32Utf16++;
      pu8P += 2;
    }
    else if ((u8Lead >= 0xE0u) && (u8Lead <= 0xEFu) && (0x80u == (pu8P[1] & 0xC0u)) &&
             (0x80u == (pu8P[2] & 0xC0u)))
    {
      u32Cp++;
      u32Utf16++;
      pu8P += 3;
    }
    else if ((u8Lead >= 0xF0u) && (u8Lead <= 0xF4u) && (0x80u == (pu8P[1] & 0xC0u)) &&
             (0x80u == (pu8P[2] & 0xC0u)) && (0x80u == (pu8P[3] & 0xC0u)))
    {
      /* U+10000..U+10FFFF (如 emoji)：1 Unicode 码点，2 个 UTF-16 代理对码元 */
      u32Cp++;
      u32Utf16 += 2u;
      pu8P += 4;
    }
    else
    {
      /* ASCII (<0x80) 与非法孤立字节容错按 1 计推进，杜绝死循环 */
      u32Cp++;
      u32Utf16++;
      pu8P += 1;
    }
  }
  if (NULL != pu32Utf16Out)
  {
    *pu32Utf16Out = u32Utf16;
  }
  if (NULL != pu32CpOut)
  {
    *pu32CpOut = u32Cp;
  }
  return;
}

static void yw__vp_on_asr_done(dm_in uint64 u64UtterID, dm_in int iErr, dm_in const char *pcRawText,
                               dm_io void *pvUser)
{
  yw_voice_pipe_t *pstPipe = (yw_voice_pipe_t *)pvUser;
  const char *pcTailText = NULL;
  bool_t bHasTail = DM_FALSE;

  if ((NULL == pstPipe) || (u64UtterID != pstPipe->u64CurUtterID) ||
      (YW_VST_ASR != pstPipe->eState))
  {
    return;
  }
  bHasTail =
      ((DM_SUCCESS == iErr) && (NULL != pcRawText) && ('\0' != pcRawText[0])) ? DM_TRUE : DM_FALSE;
  if (DM_TRUE == pstPipe->bUseStreaming)
  {
    if (DM_TRUE == bHasTail)
    {
      /* 流式模式返回完整累计句：严格覆盖 acCurRawText，绝不重复拼接 */
      yw_str_copy(pstPipe->acCurRawText, sizeof(pstPipe->acCurRawText), pcRawText);
    }
    if ('\0' == pstPipe->acCurRawText[0])
    {
      int32 i32Code = (DM_TRUE == pstPipe->bAutoSegCommitted)
                          ? 0
                          : ((DM_SUCCESS != iErr) ? (int32)iErr : (int32)YW_ERR_VOICE_EMPTY);
      pstPipe->eState = YW_VST_IDLE;
      yw__vp_arm_idle_timer(pstPipe);
      yw__vp_emit(pstPipe, YW_VST_IDLE, i32Code, NULL, NULL);
      return;
    }
    pstPipe->eState = YW_VST_IDLE;
    yw__vp_arm_idle_timer(pstPipe);
    yw__vp_emit(pstPipe, YW_VST_IDLE, 0, pstPipe->acCurRawText, pstPipe->acCurRawText);
    return;
  }
  else
  {
    char acNormTail[YW__VP_RAW_MAX];
    acNormTail[0] = '\0';
    if (DM_TRUE == bHasTail)
    {
      (void)yw_voice_pipe_format_list_newlines(
          pcRawText, &pstPipe->bInList, &pstPipe->u8LastListOrd, acNormTail, sizeof(acNormTail));
      pcTailText = acNormTail;
      yw_str_append(pstPipe->acCurRawText, sizeof(pstPipe->acCurRawText), pcTailText);
    }
    if ((DM_FALSE == bHasTail) && (DM_FALSE == pstPipe->bRawCommittedAny))
    {
      int32 i32Code = (DM_SUCCESS != iErr) ? (int32)iErr : (int32)YW_ERR_VOICE_EMPTY;
      pstPipe->eState = YW_VST_IDLE;
      yw__vp_arm_idle_timer(pstPipe);
      yw__vp_emit(pstPipe, YW_VST_IDLE, i32Code, NULL, NULL);
      return;
    }
    pstPipe->eState = YW_VST_IDLE;
    yw__vp_arm_idle_timer(pstPipe);
    yw__vp_emit(pstPipe, YW_VST_IDLE, 0, pcTailText, pcTailText);
    return;
  }
}

static void yw__vp_submit_pcm(dm_io yw_voice_pipe_t *pstPipe, dm_in int iErr,
                              dm_io yw_pcm_buf_st *pstOwnedBuf)
{
  char acHotwords[YW__VP_HOTWORD_BUF];
  yw_asr_job_st stJob;
  int iRc = DM_SUCCESS;

  if (NULL == pstPipe)
  {
    yw_pcm_buf_free(pstOwnedBuf);
    return;
  }
  if ((NULL != pstOwnedBuf) && (pstOwnedBuf->u64UtterID != pstPipe->u64CurUtterID))
  {
    yw_pcm_buf_free(pstOwnedBuf);
    return;
  }
  if ((YW_VST_REC != pstPipe->eState) && (YW_VST_ASR != pstPipe->eState))
  {
    yw_pcm_buf_free(pstOwnedBuf);
    return;
  }
  if ((DM_SUCCESS != iErr) || (NULL == pstOwnedBuf))
  {
    yw_pcm_buf_free(pstOwnedBuf);
    pstPipe->eState = YW_VST_IDLE;
    yw__vp_arm_idle_timer(pstPipe);
    yw__vp_emit(pstPipe, YW_VST_IDLE, (DM_SUCCESS != iErr) ? (int32)iErr : (int32)DM_IO, NULL,
                NULL);
    return;
  }
  if (NULL == pstPipe->pstAsr)
  {
    yw_pcm_buf_free(pstOwnedBuf);
    pstPipe->eState = YW_VST_IDLE;
    yw__vp_arm_idle_timer(pstPipe);
    yw__vp_emit(pstPipe, YW_VST_IDLE, YW_ERR_MODEL_MISSING, NULL, NULL);
    return;
  }

  /* 统一三档体验：只要前面已分句落过字，停录仅保留尚未落字的尾段 PCM */
  if (pstPipe->uCommitSampleOff > 0u)
  {
    if (pstOwnedBuf->uSampleCount > pstPipe->uCommitSampleOff)
    {
      size_t uTail = pstOwnedBuf->uSampleCount - pstPipe->uCommitSampleOff;
      memmove(pstOwnedBuf->pi16Samples, pstOwnedBuf->pi16Samples + pstPipe->uCommitSampleOff,
              uTail * sizeof(int16));
      pstOwnedBuf->uSampleCount = uTail;
      pstOwnedBuf->u32DurationMs = (uint32)((uTail * 1000u) / YW_AUDIO_SAMPLE_RATE);
    }
    else
    {
      pstOwnedBuf->uSampleCount = 0u;
      pstOwnedBuf->u32DurationMs = 0u;
    }
  }

  pstPipe->eState = YW_VST_ASR;
  yw__vp_emit(pstPipe, YW_VST_ASR, 0, NULL, NULL);

  if (DM_TRUE == pstPipe->bUseStreaming)
  {
    yw_asr_stream_chunk_st stChunk;
    memset(&stChunk, 0, sizeof(stChunk));
    stChunk.u64UtterID = pstPipe->u64CurUtterID;
    stChunk.pstOwnedChunk = pstOwnedBuf;
    stChunk.bFinal = DM_TRUE;
    iRc = yw_asr_svc_stream_feed_async(pstPipe->pstAsr, &stChunk, yw__vp_on_asr_done, pstPipe);
  }
  else
  {
    yw__vp_compose_hotwords(pstPipe, acHotwords, sizeof(acHotwords));
    memset(&stJob, 0, sizeof(stJob));
    stJob.u64UtterID = pstPipe->u64CurUtterID;
    stJob.pstOwnedPcm = pstOwnedBuf;
    stJob.pcHotwords = ('\0' != acHotwords[0]) ? acHotwords : NULL;

    /* pstOwnedBuf 所有权无条件移交 yw_asr_svc */
    iRc = yw_asr_svc_submit_async(pstPipe->pstAsr, &stJob, yw__vp_on_asr_done, pstPipe);
  }
  if (DM_SUCCESS != iRc)
  {
    pstPipe->eState = YW_VST_IDLE;
    yw__vp_arm_idle_timer(pstPipe);
    yw__vp_emit(pstPipe, YW_VST_IDLE, (int32)iRc, NULL, NULL);
  }
  return;
}

static void yw__vp_stop_partial_timer(dm_io yw_voice_pipe_t *pstPipe)
{
  if ((NULL != pstPipe) && (NULL != pstPipe->pstPartialTimer) &&
      (!dm_is_closing((dm_handle_st *)pstPipe->pstPartialTimer)))
  {
    (void)dm_timer_stop(pstPipe->pstPartialTimer);
  }
  if (NULL != pstPipe)
  {
    pstPipe->bPartialBusy = DM_FALSE;
    pstPipe->bPendingPauseCut = DM_FALSE;
    pstPipe->bPendingMaxCut = DM_FALSE;
  }
  return;
}

static uint32 yw__vp_raw_quiet_thresh(dm_in uint32 u32SegTicks)
{
  return (u32SegTicks >= YW__VP_RAW_SEG_LONG_TICKS) ? YW__VP_RAW_QUIET_LONG_TICKS
                                                    : YW__VP_RAW_QUIET_SHORT_TICKS;
}

static void yw__vp_commit_raw_segment(dm_io yw_voice_pipe_t *pstPipe, dm_in bool_t bMaxCut);

static void yw__vp_on_preview_done(dm_in uint64 u64UtterID, dm_in int iErr,
                                   dm_in const char *pcRawText, dm_io void *pvUser)
{
  yw_voice_pipe_t *pstPipe = (yw_voice_pipe_t *)pvUser;
  bool_t bNeedCut = DM_FALSE;
  bool_t bUseMaxCut = DM_FALSE;

  if ((NULL == pstPipe) || (u64UtterID != pstPipe->u64CurUtterID))
  {
    return;
  }
  pstPipe->bPartialBusy = DM_FALSE;
  if (YW_VST_REC != pstPipe->eState)
  {
    return;
  }
  if ((DM_SUCCESS == iErr) && (NULL != pcRawText) && ('\0' != pcRawText[0]))
  {
    yw__vp_emit(pstPipe, YW_VST_REC, 0, pcRawText, NULL);
  }
  if ((YW_VST_REC != pstPipe->eState) || (u64UtterID != pstPipe->u64CurUtterID))
  {
    return;
  }
  bNeedCut = ((DM_TRUE == pstPipe->bPendingPauseCut) || (DM_TRUE == pstPipe->bPendingMaxCut))
                 ? DM_TRUE
                 : DM_FALSE;
  bUseMaxCut = pstPipe->bPendingMaxCut;
  pstPipe->bPendingPauseCut = DM_FALSE;
  pstPipe->bPendingMaxCut = DM_FALSE;
  if ((DM_TRUE == bNeedCut) && (DM_TRUE == pstPipe->bSegSpoken))
  {
    yw__vp_commit_raw_segment(pstPipe, bUseMaxCut);
  }
  return;
}

static void yw__vp_on_raw_seg_done(dm_in uint64 u64UtterID, dm_in int iErr,
                                   dm_in const char *pcRawText, dm_io void *pvUser)
{
  yw_voice_pipe_t *pstPipe = (yw_voice_pipe_t *)pvUser;

  if ((NULL == pstPipe) || (u64UtterID != pstPipe->u64CurUtterID))
  {
    return;
  }
  pstPipe->bPartialBusy = DM_FALSE;
  if (((YW_VST_REC == pstPipe->eState) || (YW_VST_ASR == pstPipe->eState)) &&
      (DM_SUCCESS == iErr) && (NULL != pcRawText) && ('\0' != pcRawText[0]))
  {
    char acNormSeg[YW__VP_RAW_MAX];
    acNormSeg[0] = '\0';
    (void)yw_voice_pipe_format_list_newlines(pcRawText, &pstPipe->bInList, &pstPipe->u8LastListOrd,
                                             acNormSeg, sizeof(acNormSeg));
    pstPipe->bRawCommittedAny = DM_TRUE;
    yw_str_append(pstPipe->acCurRawText, sizeof(pstPipe->acCurRawText), acNormSeg);
    yw__vp_emit(pstPipe, YW_VST_REC, 0, NULL, acNormSeg);
  }
  if ((YW_VST_REC == pstPipe->eState) && (u64UtterID == pstPipe->u64CurUtterID) &&
      ((DM_TRUE == pstPipe->bPendingPauseCut) || (DM_TRUE == pstPipe->bPendingMaxCut)))
  {
    bool_t bUseMaxCut = pstPipe->bPendingMaxCut;
    pstPipe->bPendingPauseCut = DM_FALSE;
    pstPipe->bPendingMaxCut = DM_FALSE;
    if (DM_TRUE == pstPipe->bSegSpoken)
    {
      yw__vp_commit_raw_segment(pstPipe, bUseMaxCut);
    }
  }
  return;
}

static void yw__vp_submit_single_model_seg(dm_io yw_voice_pipe_t *pstPipe,
                                           dm_io yw_pcm_buf_st *pstSnap, dm_in bool_t bPreview)
{
  char acHotwords[YW__VP_HOTWORD_BUF];
  yw_asr_job_st stJob;
  int iRc = DM_SUCCESS;

  yw__vp_compose_hotwords(pstPipe, acHotwords, sizeof(acHotwords));
  memset(&stJob, 0, sizeof(stJob));
  stJob.u64UtterID = pstPipe->u64CurUtterID;
  stJob.pstOwnedPcm = pstSnap;
  stJob.pcHotwords = ('\0' != acHotwords[0]) ? acHotwords : NULL;
  stJob.bPartial = bPreview;
  pstPipe->bPartialBusy = DM_TRUE;

  iRc = yw_asr_svc_submit_async(
      pstPipe->pstAsr, &stJob,
      (DM_TRUE == bPreview) ? yw__vp_on_preview_done : yw__vp_on_raw_seg_done, pstPipe);
  if (DM_SUCCESS != iRc)
  {
    pstPipe->bPartialBusy = DM_FALSE;
  }
  return;
}

static void yw__vp_commit_raw_segment(dm_io yw_voice_pipe_t *pstPipe, dm_in bool_t bMaxCut)
{
  yw_pcm_buf_st *pstSnap = NULL;
  yw_audio_drain_opt_st stDrain;
  int iRc = DM_SUCCESS;

  if ((NULL == pstPipe) || (NULL == pstPipe->pstAudio) || (NULL == pstPipe->pstAsr) ||
      (YW_VST_REC != pstPipe->eState) || (DM_FALSE == pstPipe->bSegSpoken))
  {
    return;
  }

  memset(&stDrain, 0, sizeof(stDrain));
  stDrain.u64UtterID = pstPipe->u64CurUtterID;
  stDrain.uMinSamples = YW__VP_RAW_MIN_SEG_SAMPLES;
  stDrain.uMaxSamples = YW__VP_RAW_MAX_SEG_SAMPLES;
  /* 强制 22s 切段保留 0.35s 重叠缓冲，静音切段保留 0.10s 短尾，彻底防边界丢字 */
  stDrain.uKeepTailSamples =
      (DM_TRUE == bMaxCut) ? YW_VOICE_SEG_OVERLAP_SAMPLES : YW_VOICE_SEG_TAIL_SAMPLES;
  iRc = yw_audio_cap_drain_opt(pstPipe->pstAudio, &stDrain, &pstSnap);
  if (DM_SUCCESS != iRc)
  {
    return;
  }
  pstPipe->bSegSpoken = DM_FALSE;
  pstPipe->bPendingPauseCut = DM_FALSE;
  pstPipe->bPendingMaxCut = DM_FALSE;
  pstPipe->u32QuietTicks = 0u;
  pstPipe->u32SegTicks = 0u;
  pstPipe->u32PreviewTicks = 0u;
  yw__vp_submit_single_model_seg(pstPipe, pstSnap, DM_FALSE);
  return;
}

static void yw__vp_tick_raw_segment(dm_io yw_voice_pipe_t *pstPipe, dm_in uint8 u8Lvl)
{
  yw_pcm_buf_st *pstSnap = NULL;
  uint32 u32QuietThresh = 0u;
  bool_t bPauseCut = DM_FALSE;
  bool_t bMaxCut = DM_FALSE;
  int iRc = DM_SUCCESS;

  if (u8Lvl >= YW__VP_RAW_LEVEL_THRESH)
  {
    pstPipe->bSegSpoken = DM_TRUE;
    pstPipe->bUtterSpoken = DM_TRUE;
    pstPipe->u32QuietTicks = 0u;
    pstPipe->bPendingPauseCut = DM_FALSE;
  }
  else if (DM_TRUE == pstPipe->bSegSpoken)
  {
    pstPipe->u32QuietTicks++;
  }

  /* YW-063: 静音空窗期不累加 u32SegTicks，并持续裁剪前导死静音仅留 0.30s 预卷 */
  if (DM_FALSE == pstPipe->bSegSpoken)
  {
    pstPipe->u32SegTicks = 0u;
    pstPipe->u32QuietTicks = 0u;
    pstPipe->u32PreviewTicks = 0u;
    if (NULL != pstPipe->pstAudio)
    {
      (void)yw_audio_cap_trim_leading_pcm(pstPipe->pstAudio, pstPipe->u64CurUtterID,
                                          YW__VP_LEAD_PREROLL_SAMPLES);
    }
    return;
  }

  pstPipe->u32SegTicks++;

  if ((NULL == pstPipe->pstAsr) || (NULL == pstPipe->pstAudio))
  {
    return;
  }

  u32QuietThresh = yw__vp_raw_quiet_thresh(pstPipe->u32SegTicks);
  bPauseCut = (pstPipe->u32QuietTicks >= u32QuietThresh) ? DM_TRUE : DM_FALSE;
  bMaxCut = (pstPipe->u32SegTicks >= YW__VP_RAW_MAX_SEG_TICKS) ? DM_TRUE : DM_FALSE;

  if (DM_TRUE == pstPipe->bPartialBusy)
  {
    if (DM_TRUE == bPauseCut)
    {
      pstPipe->bPendingPauseCut = DM_TRUE;
    }
    if (DM_TRUE == bMaxCut)
    {
      pstPipe->bPendingMaxCut = DM_TRUE;
    }
    return;
  }

  pstPipe->u32PreviewTicks++;

  if ((DM_TRUE == bPauseCut) || (DM_TRUE == bMaxCut) || (DM_TRUE == pstPipe->bPendingPauseCut) ||
      (DM_TRUE == pstPipe->bPendingMaxCut))
  {
    bool_t bUseMaxCut =
        ((DM_TRUE == bMaxCut) || (DM_TRUE == pstPipe->bPendingMaxCut)) ? DM_TRUE : DM_FALSE;
    pstPipe->bPendingPauseCut = DM_FALSE;
    pstPipe->bPendingMaxCut = DM_FALSE;
    yw__vp_commit_raw_segment(pstPipe, bUseMaxCut);
    return;
  }

  /* 反重力式分片预览：每隔 ~1.19s 对当前段拍快照做非阻塞预览，不清空缓冲 */
  if (pstPipe->u32PreviewTicks >= YW__VP_RAW_PREVIEW_TICKS)
  {
    size_t uOff = 0u;
    pstPipe->u32PreviewTicks = 0u;
    iRc = yw_audio_cap_slice_pcm(pstPipe->pstAudio, pstPipe->u64CurUtterID, &uOff,
                                 YW__VP_RAW_MAX_SEG_SAMPLES, &pstSnap);
    if ((DM_SUCCESS == iRc) && (NULL != pstSnap))
    {
      if (pstSnap->uSampleCount >= YW__VP_RAW_MIN_SEG_SAMPLES)
      {
        yw__vp_submit_single_model_seg(pstPipe, pstSnap, DM_TRUE);
      }
      else
      {
        yw_pcm_buf_free(pstSnap);
      }
    }
  }
  return;
}

static void yw__vp_maybe_trigger_auto_seg(dm_io yw_voice_pipe_t *pstPipe)
{
  uint32 u32Utf16 = 0u;
  uint32 u32Cp = 0u;
  uint64 u64Now = 0u;
  bool_t bPauseCut = DM_FALSE;
  bool_t bDurCut = DM_FALSE;
  bool_t bLenCut = DM_FALSE;

  if ((NULL == pstPipe) || (DM_TRUE == pstPipe->bPartialBusy) || ('\0' == pstPipe->acCurRawText[0]))
  {
    return;
  }
  u64Now = dm_now(dm_default_loop());
  yw_voice_pipe_count_text(pstPipe->acCurRawText, &u32Utf16, &u32Cp);
  bPauseCut = ((u64Now >= pstPipe->u64LastSpeechMs) &&
               ((u64Now - pstPipe->u64LastSpeechMs) >= (uint64)YW_VOICE_AUTO_SEG_PAUSE_MS))
                  ? DM_TRUE
                  : DM_FALSE;
  bDurCut = ((u64Now >= pstPipe->u64SegStartMs) &&
             ((u64Now - pstPipe->u64SegStartMs) >= (uint64)YW_VOICE_AUTO_SEG_MAX_MS))
                ? DM_TRUE
                : DM_FALSE;
  bLenCut = (u32Cp >= YW__VP_AUTO_SEG_MAX_CP) ? DM_TRUE : DM_FALSE;
  if ((DM_FALSE == bPauseCut) && (DM_FALSE == bDurCut) && (DM_FALSE == bLenCut))
  {
    return;
  }

  yw_str_copy(pstPipe->acAutoSegRaw, sizeof(pstPipe->acAutoSegRaw), pstPipe->acCurRawText);
  pstPipe->acCurRawText[0] = '\0';
  pstPipe->u32QuietTicks = 0u;
  pstPipe->u64SegStartMs = u64Now;
  if (NULL != pstPipe->pstAsr)
  {
    (void)yw_asr_svc_stream_reset_async(pstPipe->pstAsr, pstPipe->u64CurUtterID);
  }
  if (NULL != pstPipe->pstAudio)
  {
    (void)yw_audio_cap_reset_pcm(pstPipe->pstAudio, pstPipe->u64CurUtterID);
  }

  /* 分段直接落字并清空本段缓冲，麦克风保持不断麦 */
  pstPipe->bAutoSegCommitted = DM_TRUE;
  yw__vp_emit(pstPipe, YW_VST_REC, 0, NULL, pstPipe->acAutoSegRaw);
  pstPipe->acAutoSegRaw[0] = '\0';
  return;
}

static void yw__vp_on_stream_partial_done(dm_in uint64 u64UtterID, dm_in int iErr,
                                          dm_in const char *pcRawText, dm_io void *pvUser)
{
  yw_voice_pipe_t *pstPipe = (yw_voice_pipe_t *)pvUser;

  if (NULL == pstPipe)
  {
    return;
  }
  pstPipe->bPartialBusy = DM_FALSE;
  if ((u64UtterID != pstPipe->u64CurUtterID) || (YW_VST_REC != pstPipe->eState) ||
      (DM_SUCCESS != iErr) || (NULL == pcRawText) || ('\0' == pcRawText[0]))
  {
    return;
  }
  if (0 == strcmp(pstPipe->acCurRawText, pcRawText))
  {
    return;
  }
  {
    uint64 u64Now = dm_now(dm_default_loop());
    if ('\0' == pstPipe->acCurRawText[0])
    {
      pstPipe->u64SegStartMs = u64Now;
    }
    pstPipe->u64LastSpeechMs = u64Now;
  }
  yw_str_copy(pstPipe->acCurRawText, sizeof(pstPipe->acCurRawText), pcRawText);
  yw__vp_emit(pstPipe, YW_VST_REC, 0, pstPipe->acCurRawText, NULL);
  return;
}

static void yw__vp_tick_stream_feed(dm_io yw_voice_pipe_t *pstPipe, dm_in uint8 u8Lvl)
{
  yw_pcm_buf_st *pstChunk = NULL;
  yw_asr_stream_chunk_st stReq;
  int iRc = DM_SUCCESS;

  if (u8Lvl < YW__VP_AUTO_SEG_QUIET_LVL)
  {
    pstPipe->u32QuietTicks++;
  }
  else
  {
    pstPipe->u32QuietTicks = 0u;
  }
  yw__vp_maybe_trigger_auto_seg(pstPipe);

  pstPipe->u32StreamTicks++;
  if ((pstPipe->u32StreamTicks < YW__VP_STREAM_FEED_TICKS) || (DM_TRUE == pstPipe->bPartialBusy) ||
      (NULL == pstPipe->pstAsr) || (NULL == pstPipe->pstAudio))
  {
    return;
  }
  pstPipe->u32StreamTicks = 0u;
  /* 原子从缓冲头部弹出已消耗 PCM，单段缓冲始终保持 <= 32KB..1.92MB，支持 30 分钟长语音不断麦 */
  iRc = yw_audio_cap_drain_pcm(pstPipe->pstAudio, pstPipe->u64CurUtterID, YW__VP_STREAM_MIN_SAMPLES,
                               YW__VP_STREAM_MAX_SAMPLES, &pstChunk);
  if (DM_SUCCESS != iRc)
  {
    return;
  }
  pstPipe->bPartialBusy = DM_TRUE;

  memset(&stReq, 0, sizeof(stReq));
  stReq.u64UtterID = pstPipe->u64CurUtterID;
  stReq.pstOwnedChunk = pstChunk;
  stReq.bFinal = DM_FALSE;
  iRc =
      yw_asr_svc_stream_feed_async(pstPipe->pstAsr, &stReq, yw__vp_on_stream_partial_done, pstPipe);
  if (DM_SUCCESS != iRc)
  {
    pstPipe->bPartialBusy = DM_FALSE;
  }
  return;
}

static void yw__vp_on_partial_timer(dm_io dm_timer_st *pstTimer)
{
  yw_voice_pipe_t *pstPipe = (yw_voice_pipe_t *)pstTimer->data;
  uint8 u8Lvl = 0u;
  uint64 u64Now = 0u;

  if ((NULL == pstPipe) || (YW_VST_REC != pstPipe->eState))
  {
    yw__vp_stop_partial_timer(pstPipe);
    return;
  }
  u64Now = dm_now(dm_default_loop());
  if (NULL != pstPipe->pstAudio)
  {
    u8Lvl = yw_audio_cap_level_get(pstPipe->pstAudio);
    if (u8Lvl >= YW__VP_RAW_LEVEL_THRESH)
    {
      pstPipe->u64LastSpeechMs = u64Now;
      pstPipe->bUtterSpoken = DM_TRUE;
    }
    /* 录音期复用既有 33ms 节拍持续推送电平心跳（驱动胶囊平滑回落与微律动；停录后即停，0 唤醒） */
    pstPipe->u8LastLevel = u8Lvl;
    yw__vp_emit(pstPipe, YW_VST_REC, 0, NULL, NULL);
  }
  /* 忘关麦保护：仅连续 120s (2 分钟) 无任何有效语音能量且无流式出字时自动结束收麦 */
  if ((pstPipe->u32SilenceStopMs > 0u) && (u64Now >= pstPipe->u64LastSpeechMs) &&
      ((u64Now - pstPipe->u64LastSpeechMs) >= (uint64)pstPipe->u32SilenceStopMs))
  {
    DM_LOG_INFO("voice pipe continuous silence %u ms: auto-stopping mic",
                pstPipe->u32SilenceStopMs);
    (void)yw_voice_pipe_stop(pstPipe, pstPipe->u64CurUtterID);
    return;
  }
  if (DM_TRUE == pstPipe->bUseStreaming)
  {
    yw__vp_tick_stream_feed(pstPipe, u8Lvl);
  }
  else
  {
    /* 单模型分段分支：两段式自适应静音（短段 ~0.89s / 中长段 ~0.76s）或 22s 强制切段定稿不断麦 */
    yw__vp_tick_raw_segment(pstPipe, u8Lvl);
  }
  return;
}

static void yw__vp_on_audio_done(dm_in int iErr, dm_io yw_pcm_buf_st *pstOwnedBuf,
                                 dm_io void *pvUser)
{
  yw__vp_stop_partial_timer((yw_voice_pipe_t *)pvUser);
  yw__vp_submit_pcm((yw_voice_pipe_t *)pvUser, iErr, pstOwnedBuf);
  return;
}

static void yw__vp_on_audio_warn(dm_in uint64 u64UtterID, dm_in int iWarnCode, dm_io void *pvUser)
{
  yw_voice_pipe_t *pstPipe = (yw_voice_pipe_t *)pvUser;

  if ((NULL == pstPipe) || (u64UtterID != pstPipe->u64CurUtterID) ||
      (YW_VST_REC != pstPipe->eState))
  {
    return;
  }
  yw__vp_emit(pstPipe, YW_VST_REC, (int32)iWarnCode, NULL, NULL);
  return;
}

int yw_voice_pipe_create(dm_in const yw_voice_pipe_opt_st *pstOpt, dm_out yw_voice_pipe_t **ppstOut)
{
  yw_voice_pipe_t *pstPipe = NULL;
  yw_audio_events_st stEv;
  int iRc = DM_SUCCESS;

  if ((NULL == pstOpt) || (NULL == ppstOut))
  {
    return DM_INVALID;
  }
  *ppstOut = NULL;

  pstPipe = (yw_voice_pipe_t *)dm_calloc_tag(1u, sizeof(yw_voice_pipe_t), YW_MEM_TAG_VOICE);
  if (NULL == pstPipe)
  {
    return DM_ALLOC;
  }
  pstPipe->pstAudio = pstOpt->pstAudio;
  pstPipe->pstAsr = pstOpt->pstAsr;
  pstPipe->pstHotword = pstOpt->pstHotword;
  pstPipe->bVoiceEnabled = pstOpt->bVoiceEnabled;
  pstPipe->u16IdleUnloadMin =
      (0u == pstOpt->u16IdleUnloadMin) ? YW_CFG_IDLE_MIN_DEFAULT : pstOpt->u16IdleUnloadMin;
  pstPipe->u32IdleUnloadMs = (uint32)pstPipe->u16IdleUnloadMin * 60000u;
  pstPipe->u32SilenceStopMs =
      (0u == pstOpt->u32SilenceStopMs) ? YW_VOICE_SILENCE_STOP_MS : pstOpt->u32SilenceStopMs;
  pstPipe->eState = YW_VST_IDLE;
  pstPipe->pfOnEv = pstOpt->pfOnEv;
  pstPipe->pvUser = pstOpt->pvUser;

  pstPipe->pstIdleTimer = (dm_timer_st *)dm_calloc_tag(1u, sizeof(dm_timer_st), YW_MEM_TAG_VOICE);
  if (NULL == pstPipe->pstIdleTimer)
  {
    dm_free_tag(pstPipe);
    return DM_ALLOC;
  }
  iRc = dm_timer_init(dm_default_loop(), pstPipe->pstIdleTimer);
  if (DM_SUCCESS != iRc)
  {
    dm_free_tag(pstPipe->pstIdleTimer);
    dm_free_tag(pstPipe);
    return iRc;
  }
  pstPipe->pstIdleTimer->data = pstPipe;

  pstPipe->pstPartialTimer =
      (dm_timer_st *)dm_calloc_tag(1u, sizeof(dm_timer_st), YW_MEM_TAG_VOICE);
  if (NULL == pstPipe->pstPartialTimer)
  {
    yw_voice_pipe_destroy(pstPipe);
    return DM_ALLOC;
  }
  iRc = dm_timer_init(dm_default_loop(), pstPipe->pstPartialTimer);
  if (DM_SUCCESS != iRc)
  {
    dm_free_tag(pstPipe->pstPartialTimer);
    pstPipe->pstPartialTimer = NULL;
    yw_voice_pipe_destroy(pstPipe);
    return iRc;
  }
  pstPipe->pstPartialTimer->data = pstPipe;

  if (NULL != pstPipe->pstAudio)
  {
    memset(&stEv, 0, sizeof(stEv));
    stEv.pfOnWarn = yw__vp_on_audio_warn;
    stEv.pfOnAutoStop = yw__vp_on_audio_done;
    stEv.pvUser = pstPipe;
    (void)yw_audio_cap_set_events(pstPipe->pstAudio, &stEv);
  }

  *ppstOut = pstPipe;
  return DM_SUCCESS;
}

void yw_voice_pipe_destroy(dm_io yw_voice_pipe_t *pstPipe)
{
  if (NULL == pstPipe)
  {
    return;
  }
  pstPipe->u64CurUtterID++;
  if (NULL != pstPipe->pstAudio)
  {
    yw_audio_cap_detach_user(pstPipe->pstAudio, pstPipe);
    (void)yw_audio_cap_cancel_async(pstPipe->pstAudio, 0u);
  }
  if (NULL != pstPipe->pstAsr)
  {
    yw_asr_svc_detach_user(pstPipe->pstAsr, pstPipe);
  }
  if (NULL != pstPipe->pstPartialTimer)
  {
    dm_timer_st *pstPart = pstPipe->pstPartialTimer;
    pstPipe->pstPartialTimer = NULL;
    pstPart->data = NULL;
    if (!dm_is_closing((dm_handle_st *)pstPart))
    {
      (void)dm_timer_stop(pstPart);
      dm_close((dm_handle_st *)pstPart, yw__vp_on_timer_close);
    }
  }
  if (NULL != pstPipe->pstIdleTimer)
  {
    dm_timer_st *pstIdle = pstPipe->pstIdleTimer;
    pstPipe->pstIdleTimer = NULL;
    pstIdle->data = NULL;
    if (!dm_is_closing((dm_handle_st *)pstIdle))
    {
      (void)dm_timer_stop(pstIdle);
      dm_close((dm_handle_st *)pstIdle, yw__vp_on_timer_close);
    }
  }
  dm_free_tag(pstPipe);
  return;
}

void yw_voice_pipe_set_session_secure(dm_io yw_voice_pipe_t *pstPipe, dm_in uint64 u64SessionID,
                                      dm_in bool_t bSecure)
{
  if (NULL == pstPipe)
  {
    return;
  }
  pstPipe->u64SecureSessionID = u64SessionID;
  pstPipe->bSecureActive = bSecure;
  return;
}

int yw_voice_pipe_start_checked(dm_io yw_voice_pipe_t *pstPipe, dm_in uint64 u64SessionID,
                                dm_in uint8 u8TriggerMode, dm_in bool_t bSecureField,
                                dm_out uint64 *pu64UtterIDOut)
{
  int iRc = DM_SUCCESS;

  (void)u8TriggerMode;
  if ((NULL == pstPipe) || (NULL == pu64UtterIDOut))
  {
    return DM_INVALID;
  }
  *pu64UtterIDOut = 0u;

  /* M-02：密码框/安全输入态硬拒收，零录音、零状态污染 */
  if ((DM_TRUE == bSecureField) ||
      ((DM_TRUE == pstPipe->bSecureActive) && (pstPipe->u64SecureSessionID == u64SessionID)))
  {
    return YW_ERR_SECURE_FIELD;
  }
  if (DM_FALSE == pstPipe->bVoiceEnabled)
  {
    return DM_PERM;
  }
  if (YW_VST_IDLE != pstPipe->eState)
  {
    return DM_BUSY;
  }
  if (NULL == pstPipe->pstAudio)
  {
    return YW_ERR_MIC_BUSY;
  }

  yw__vp_stop_idle_timer(pstPipe);
  pstPipe->u64CurUtterID++;
  pstPipe->u32SegSeq = 0u;
  pstPipe->u64CurSessionID = u64SessionID;
  pstPipe->u64LastSpeechMs = dm_now(dm_default_loop());
  pstPipe->u64SegStartMs = pstPipe->u64LastSpeechMs;
  pstPipe->acCurRawText[0] = '\0';
  pstPipe->acAutoSegRaw[0] = '\0';
  pstPipe->uCommitSampleOff = 0u;
  pstPipe->u32QuietTicks = 0u;
  pstPipe->u32SegTicks = 0u;
  pstPipe->u32PreviewTicks = 0u;
  pstPipe->u32StreamTicks = 0u;
  pstPipe->u8LastLevel = 0u;
  pstPipe->bPartialBusy = DM_FALSE;
  pstPipe->bSegSpoken = DM_FALSE;
  pstPipe->bUtterSpoken = DM_FALSE;
  pstPipe->bPendingPauseCut = DM_FALSE;
  pstPipe->bPendingMaxCut = DM_FALSE;
  pstPipe->bRawCommittedAny = DM_FALSE;
  pstPipe->bAutoSegCommitted = DM_FALSE;
  pstPipe->bInList = DM_FALSE;
  pstPipe->u8LastListOrd = 0u;

  pstPipe->bUseStreaming =
      ((NULL != pstPipe->pstAsr) && (DM_TRUE == yw_asr_svc_has_streaming(pstPipe->pstAsr)))
          ? DM_TRUE
          : DM_FALSE;

  iRc = yw_audio_cap_start_async(pstPipe->pstAudio, pstPipe->u64CurUtterID);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }

  pstPipe->eState = YW_VST_REC;
  *pu64UtterIDOut = pstPipe->u64CurUtterID;
  if ((NULL != pstPipe->pstPartialTimer) &&
      (!dm_is_closing((dm_handle_st *)pstPipe->pstPartialTimer)))
  {
    (void)dm_timer_start(pstPipe->pstPartialTimer, yw__vp_on_partial_timer, YW__VP_HEARTBEAT_MS,
                         YW__VP_HEARTBEAT_MS);
  }
  if (NULL != pstPipe->pstAsr)
  {
    (void)yw_asr_svc_prewarm_async(pstPipe->pstAsr);
  }
  yw__vp_emit(pstPipe, YW_VST_REC, 0, NULL, NULL);
  return DM_SUCCESS;
}

void yw_voice_pipe_set_ephemeral_hotwords(dm_io yw_voice_pipe_t *pstPipe,
                                          dm_in const char *pcHotwords)
{
  if (NULL == pstPipe)
  {
    return;
  }
  if ((NULL == pcHotwords) || ('\0' == pcHotwords[0]))
  {
    pstPipe->acEphemeralHotwords[0] = '\0';
    return;
  }
  (void)yw_asr_format_qwen3_hotwords(pcHotwords, pstPipe->acEphemeralHotwords,
                                     sizeof(pstPipe->acEphemeralHotwords), NULL);
  return;
}

int yw_voice_pipe_start(dm_io yw_voice_pipe_t *pstPipe, dm_in uint64 u64SessionID,
                        dm_in uint8 u8TriggerMode, dm_out uint64 *pu64UtterIDOut)
{
  return yw_voice_pipe_start_checked(pstPipe, u64SessionID, u8TriggerMode, DM_FALSE,
                                     pu64UtterIDOut);
}

static bool_t yw__vp_has_any_speech(dm_in const yw_voice_pipe_t *pstPipe)
{
  uint8 u8CurLvl = 0u;

  if (NULL == pstPipe)
  {
    return DM_FALSE;
  }
  if ((DM_TRUE == pstPipe->bUtterSpoken) || (DM_TRUE == pstPipe->bSegSpoken) ||
      (DM_TRUE == pstPipe->bRawCommittedAny) || (DM_TRUE == pstPipe->bAutoSegCommitted) ||
      (DM_TRUE == pstPipe->bPartialBusy) || (DM_TRUE == pstPipe->bPendingPauseCut) ||
      (DM_TRUE == pstPipe->bPendingMaxCut) || (pstPipe->u32SegSeq > 0u) ||
      (pstPipe->uCommitSampleOff > 0u) || ('\0' != pstPipe->acCurRawText[0]) ||
      ('\0' != pstPipe->acAutoSegRaw[0]))
  {
    return DM_TRUE;
  }
  if (NULL != pstPipe->pstAudio)
  {
    u8CurLvl = yw_audio_cap_level_get(pstPipe->pstAudio);
    if ((u8CurLvl >= YW__VP_RAW_LEVEL_THRESH) ||
        (yw_audio_cap_peak_level_get(pstPipe->pstAudio) >= YW__VP_RAW_LEVEL_THRESH))
    {
      return DM_TRUE;
    }
  }
  return DM_FALSE;
}

int yw_voice_pipe_stop(dm_io yw_voice_pipe_t *pstPipe, dm_in uint64 u64UtterID)
{
  int iRc = DM_SUCCESS;

  if (NULL == pstPipe)
  {
    return DM_INVALID;
  }
  if (YW_VST_REC != pstPipe->eState)
  {
    return DM_LINK_ERR_STATE;
  }
  if ((0u != u64UtterID) && (u64UtterID != pstPipe->u64CurUtterID))
  {
    return DM_INVALID;
  }
  if (NULL == pstPipe->pstAudio)
  {
    yw__vp_stop_partial_timer(pstPipe);
    pstPipe->eState = YW_VST_IDLE;
    return YW_ERR_MIC_BUSY;
  }
  /* YW-032: 整段从未触发过有效说话且无在途/已上屏内容 -> 0ms 静默关闭，不调 ASR、不弹空录红字 */
  if (DM_FALSE == yw__vp_has_any_speech(pstPipe))
  {
    uint64 u64Target = pstPipe->u64CurUtterID;
    pstPipe->u64CurUtterID++;
    pstPipe->u32SegSeq = 0u;
    pstPipe->acCurRawText[0] = '\0';
    pstPipe->acAutoSegRaw[0] = '\0';
    pstPipe->acEphemeralHotwords[0] = '\0';
    pstPipe->uCommitSampleOff = 0u;
    pstPipe->u32QuietTicks = 0u;
    pstPipe->u32SegTicks = 0u;
    pstPipe->u32PreviewTicks = 0u;
    pstPipe->u32StreamTicks = 0u;
    pstPipe->u8LastLevel = 0u;
    pstPipe->bSegSpoken = DM_FALSE;
    pstPipe->bUtterSpoken = DM_FALSE;
    pstPipe->bRawCommittedAny = DM_FALSE;
    pstPipe->bAutoSegCommitted = DM_FALSE;
    pstPipe->bInList = DM_FALSE;
    pstPipe->u8LastListOrd = 0u;
    yw__vp_stop_partial_timer(pstPipe);
    (void)yw_audio_cap_cancel_async(pstPipe->pstAudio, u64Target);
    if ((DM_TRUE == pstPipe->bUseStreaming) && (NULL != pstPipe->pstAsr))
    {
      (void)yw_asr_svc_stream_reset_async(pstPipe->pstAsr, u64Target);
    }
    pstPipe->eState = YW_VST_IDLE;
    yw__vp_arm_idle_timer(pstPipe);
    yw__vp_emit_utter(pstPipe, u64Target, YW_VST_IDLE, 0, NULL, NULL);
    return DM_SUCCESS;
  }
  yw__vp_stop_partial_timer(pstPipe);
  iRc = yw_audio_cap_stop_async(pstPipe->pstAudio, pstPipe->u64CurUtterID, yw__vp_on_audio_done,
                                pstPipe);
  if (DM_SUCCESS != iRc)
  {
    pstPipe->eState = YW_VST_IDLE;
    yw__vp_emit(pstPipe, YW_VST_IDLE, (int32)iRc, NULL, NULL);
    return iRc;
  }
  pstPipe->eState = YW_VST_ASR;
  return DM_SUCCESS;
}

int yw_voice_pipe_cancel(dm_io yw_voice_pipe_t *pstPipe, dm_in uint64 u64UtterID)
{
  uint64 u64Target = 0u;

  if (NULL == pstPipe)
  {
    return DM_INVALID;
  }
  if ((0u != u64UtterID) && (u64UtterID != pstPipe->u64CurUtterID))
  {
    return DM_SUCCESS;
  }
  u64Target = pstPipe->u64CurUtterID;
  pstPipe->u64CurUtterID++;
  pstPipe->u32SegSeq = 0u;
  pstPipe->acEphemeralHotwords[0] = '\0';
  yw__vp_stop_partial_timer(pstPipe);

  if (NULL != pstPipe->pstAudio)
  {
    (void)yw_audio_cap_cancel_async(pstPipe->pstAudio, u64Target);
  }
  if ((DM_TRUE == pstPipe->bUseStreaming) && (NULL != pstPipe->pstAsr))
  {
    (void)yw_asr_svc_stream_reset_async(pstPipe->pstAsr, u64Target);
  }
  pstPipe->acAutoSegRaw[0] = '\0';
  pstPipe->eState = YW_VST_IDLE;
  if ((NULL != pstPipe->pstAsr) && (DM_TRUE == yw_asr_svc_is_loaded(pstPipe->pstAsr)))
  {
    yw__vp_arm_idle_timer(pstPipe);
  }
  yw__vp_emit(pstPipe, YW_VST_IDLE, 0, NULL, NULL);
  return DM_SUCCESS;
}

void yw_voice_pipe_set_enabled(dm_io yw_voice_pipe_t *pstPipe, dm_in bool_t bEnabled)
{
  if (NULL == pstPipe)
  {
    return;
  }
  pstPipe->bVoiceEnabled = bEnabled;
  if ((DM_FALSE == bEnabled) && (YW_VST_IDLE != pstPipe->eState))
  {
    (void)yw_voice_pipe_cancel(pstPipe, 0u);
  }
  return;
}

void yw_voice_pipe_set_idle_min(dm_io yw_voice_pipe_t *pstPipe, dm_in uint16 u16IdleMin)
{
  if ((NULL == pstPipe) || (u16IdleMin < YW_CFG_IDLE_MIN_LOW) ||
      (u16IdleMin > YW_CFG_IDLE_MIN_HIGH))
  {
    return;
  }
  pstPipe->u16IdleUnloadMin = u16IdleMin;
  (void)yw_voice_pipe_set_idle_unload_ms(pstPipe, (uint32)u16IdleMin * 60000u);
  return;
}

int yw_voice_pipe_set_idle_unload_ms(dm_io yw_voice_pipe_t *pstPipe, dm_in uint32 u32IdleMs)
{
  if (NULL == pstPipe)
  {
    return DM_INVALID;
  }
  pstPipe->u32IdleUnloadMs = u32IdleMs;
  if ((0u == u32IdleMs) && (NULL != pstPipe->pstIdleTimer))
  {
    yw__vp_stop_idle_timer(pstPipe);
  }
  return DM_SUCCESS;
}

yw_voice_state_et yw_voice_pipe_state_get(dm_in const yw_voice_pipe_t *pstPipe)
{
  if (NULL == pstPipe)
  {
    return YW_VST_IDLE;
  }
  return pstPipe->eState;
}

uint64 yw_voice_pipe_active_session_get(dm_in const yw_voice_pipe_t *pstPipe)
{
  if (NULL == pstPipe)
  {
    return 0u;
  }
  if ((YW_VST_REC == pstPipe->eState) || (YW_VST_ASR == pstPipe->eState))
  {
    return pstPipe->u64CurSessionID;
  }
  return 0u;
}

void yw_voice_pipe_debug_tick_raw(dm_io yw_voice_pipe_t *pstPipe, dm_in uint8 u8Lvl)
{
  if ((NULL == pstPipe) || (YW_VST_REC != pstPipe->eState) || (DM_TRUE == pstPipe->bUseStreaming))
  {
    return;
  }
  if ((NULL != pstPipe->pstPartialTimer) &&
      (!dm_is_closing((dm_handle_st *)pstPipe->pstPartialTimer)))
  {
    (void)dm_timer_stop(pstPipe->pstPartialTimer);
  }
  yw__vp_tick_raw_segment(pstPipe, u8Lvl);
  return;
}
