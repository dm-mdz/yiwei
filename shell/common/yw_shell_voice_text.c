/**
 ******************************************************************************
 * @file    yw_shell_voice_text.c
 * @brief   三端外壳共用 UTF-8 / Unicode 语音文本算法实现（纯 C11，0 OS 依赖）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_shell_voice_text.h"

#include <string.h>

int yw_shell_voice_is_mid_sentence_char(dm_in uint32 u32Cp)
{
  if (((u32Cp >= 0x4E00u) && (u32Cp <= 0x9FFFu)) || ((u32Cp >= 0x3400u) && (u32Cp <= 0x4DBFu)) ||
      ((u32Cp >= 0xF900u) && (u32Cp <= 0xFAFFu)))
  {
    return 1;
  }
  if (((u32Cp >= (uint32)'A') && (u32Cp <= (uint32)'Z')) ||
      ((u32Cp >= (uint32)'a') && (u32Cp <= (uint32)'z')) ||
      ((u32Cp >= (uint32)'0') && (u32Cp <= (uint32)'9')))
  {
    return 1;
  }
  if (((uint32)',' == u32Cp) || (0xFF0Cu == u32Cp) || (0x3001u == u32Cp) ||
      ((uint32)';' == u32Cp) || (0xFF1Bu == u32Cp))
  {
    return 1;
  }
  return 0;
}

size_t yw_shell_voice_trim_mid_sentence(dm_io char *pcUtf8, dm_in int bMidSentence)
{
  size_t uLen = 0u;

  if (NULL == pcUtf8)
  {
    return 0u;
  }
  uLen = strlen(pcUtf8);
  if ((0 != bMidSentence) && (uLen >= 3u) && (0xE3u == (uint8)pcUtf8[uLen - 3u]) &&
      (0x80u == (uint8)pcUtf8[uLen - 2u]) && (0x82u == (uint8)pcUtf8[uLen - 1u]))
  {
    uLen -= 3u;
    pcUtf8[uLen] = '\0';
  }
  return uLen;
}

static int yw__svtxt_is_term_byte(dm_in uint8 u8Ch)
{
  return (((u8Ch >= (uint8)'A') && (u8Ch <= (uint8)'Z')) ||
          ((u8Ch >= (uint8)'a') && (u8Ch <= (uint8)'z')) ||
          ((u8Ch >= (uint8)'0') && (u8Ch <= (uint8)'9')) || ((uint8)'_' == u8Ch) ||
          ((uint8)'-' == u8Ch) || ((uint8)'.' == u8Ch))
             ? 1
             : 0;
}

static size_t yw__svtxt_utf8_tail_window_start(dm_in const char *pcUtf8, dm_in size_t uByteLen,
                                               dm_in size_t uMaxCodepoints)
{
  size_t uPos = uByteLen;
  size_t uCount = 0u;

  while ((uPos > 0u) && (uCount < uMaxCodepoints))
  {
    uPos--;
    if (0x80u != ((uint8)pcUtf8[uPos] & 0xC0u))
    {
      uCount++;
    }
  }
  return uPos;
}

uint32 yw_shell_voice_extract_context_terms_utf8(
    dm_in const char *pcPrecedingUtf8, dm_in size_t uByteLen,
    dm_out char aacTerms[YW_SHELL_VOICE_CTX_TERM_MAX][YW_SHELL_VOICE_CTX_TERM_CAP],
    dm_in uint32 u32MaxTerms)
{
  typedef struct yw__svtxt_span
  {
    size_t uStart;
    size_t uTokLen;
  } yw__svtxt_span_st;

  yw__svtxt_span_st astSpans[64];
  size_t uSpanCnt = 0u;
  size_t uWinStart = 0u;
  size_t uI = 0u;
  uint32 u32Limit =
      (u32MaxTerms > YW_SHELL_VOICE_CTX_TERM_MAX) ? YW_SHELL_VOICE_CTX_TERM_MAX : u32MaxTerms;
  uint32 u32Picked = 0u;

  if ((NULL == pcPrecedingUtf8) || (0u == uByteLen) || (NULL == aacTerms) || (0u == u32Limit))
  {
    return 0u;
  }
  uWinStart = yw__svtxt_utf8_tail_window_start(pcPrecedingUtf8, uByteLen, 100u);
  uI = uWinStart;
  while ((uI < uByteLen) && (uSpanCnt < 64u))
  {
    size_t uStart = 0u;
    while ((uI < uByteLen) && (0 == yw__svtxt_is_term_byte((uint8)pcPrecedingUtf8[uI])))
    {
      uI++;
    }
    uStart = uI;
    while ((uI < uByteLen) && (0 != yw__svtxt_is_term_byte((uint8)pcPrecedingUtf8[uI])))
    {
      uI++;
    }
    if (uI > uStart)
    {
      size_t uA = uStart;
      size_t uB = uI;
      while ((uA < uB) && (('.' == pcPrecedingUtf8[uA]) || ('-' == pcPrecedingUtf8[uA])))
      {
        uA++;
      }
      while ((uB > uA) &&
             (('.' == pcPrecedingUtf8[uB - 1u]) || ('-' == pcPrecedingUtf8[uB - 1u])))
      {
        uB--;
      }
      if (((uB - uA) >= 2u) && ((uB - uA) <= 24u))
      {
        int bHasLetter = 0;
        size_t uK = 0u;
        for (uK = uA; uK < uB; uK++)
        {
          char cCh = pcPrecedingUtf8[uK];
          if (((cCh >= 'A') && (cCh <= 'Z')) || ((cCh >= 'a') && (cCh <= 'z')))
          {
            bHasLetter = 1;
            break;
          }
        }
        if (0 != bHasLetter)
        {
          astSpans[uSpanCnt].uStart = uA;
          astSpans[uSpanCnt].uTokLen = uB - uA;
          uSpanCnt++;
        }
      }
    }
  }

  /* 从最靠近光标的词往前去重取最多 u32Limit 个术语 */
  {
    size_t uRev = uSpanCnt;
    while ((uRev > 0u) && (u32Picked < u32Limit))
    {
      char acCand[YW_SHELL_VOICE_CTX_TERM_CAP];
      uint32 u32D = 0u;
      int bDup = 0;

      uRev--;
      if (astSpans[uRev].uTokLen >= YW_SHELL_VOICE_CTX_TERM_CAP)
      {
        continue;
      }
      memcpy(acCand, pcPrecedingUtf8 + astSpans[uRev].uStart, astSpans[uRev].uTokLen);
      acCand[astSpans[uRev].uTokLen] = '\0';
      for (u32D = 0u; u32D < u32Picked; u32D++)
      {
        if (0 == strcmp(aacTerms[u32D], acCand))
        {
          bDup = 1;
          break;
        }
      }
      if (0 == bDup)
      {
        memcpy(aacTerms[u32Picked], acCand, astSpans[uRev].uTokLen + 1u);
        u32Picked++;
      }
    }
  }
  return u32Picked;
}

static size_t yw__svtxt_next_unit(dm_in const uint8 *pu8P, dm_out int *pbIsNewline)
{
  uint8 u8Lead = *pu8P;
  size_t uStep = 1u;

  if (NULL != pbIsNewline)
  {
    *pbIsNewline = 0;
  }
  if ('\r' == (char)u8Lead)
  {
    if (NULL != pbIsNewline)
    {
      *pbIsNewline = 1;
    }
    return ('\n' == (char)pu8P[1]) ? 2u : 1u;
  }
  if ('\n' == (char)u8Lead)
  {
    if (NULL != pbIsNewline)
    {
      *pbIsNewline = 1;
    }
    return 1u;
  }
  if (0xC0u == (u8Lead & 0xE0u))
  {
    uStep = 2u;
  }
  else if (0xE0u == (u8Lead & 0xF0u))
  {
    uStep = 3u;
  }
  else if (0xF0u == (u8Lead & 0xF8u))
  {
    uStep = 4u;
  }
  {
    size_t uK = 0u;
    for (uK = 1u; uK < uStep; uK++)
    {
      if (0u == pu8P[uK])
      {
        return uK;
      }
    }
  }
  return uStep;
}

size_t yw_shell_voice_tail_clamp_utf8(dm_in const char *pcUtf8, dm_in size_t uMaxChars,
                                      dm_out char *pcOut, dm_in size_t uCap)
{
  const uint8 *pu8Scan = (const uint8 *)pcUtf8;
  size_t uTotal = 0u;
  size_t uSkip = 0u;
  size_t uSkipped = 0u;
  size_t uOut = 0u;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return 0u;
  }
  pcOut[0] = '\0';
  if ((NULL == pu8Scan) || (0u == *pu8Scan) || (0u == uMaxChars))
  {
    return 0u;
  }

  while (0u != *pu8Scan)
  {
    pu8Scan += yw__svtxt_next_unit(pu8Scan, NULL);
    uTotal++;
  }

  pu8Scan = (const uint8 *)pcUtf8;
  if (uTotal > uMaxChars)
  {
    uSkip = uTotal - uMaxChars;
    while ((0u != *pu8Scan) && (uSkipped < uSkip))
    {
      pu8Scan += yw__svtxt_next_unit(pu8Scan, NULL);
      uSkipped++;
    }
    if ((uOut + 3u) < uCap)
    {
      memcpy(pcOut + uOut, "\xE2\x80\xA6", 3u);
      uOut += 3u;
    }
  }

  while (0u != *pu8Scan)
  {
    int bNl = 0;
    size_t uStep = yw__svtxt_next_unit(pu8Scan, &bNl);
    if (0 != bNl)
    {
      if ((uOut + 1u) >= uCap)
      {
        break;
      }
      pcOut[uOut++] = ' ';
    }
    else
    {
      if ((uOut + uStep) >= uCap)
      {
        break;
      }
      memcpy(pcOut + uOut, pu8Scan, uStep);
      uOut += uStep;
    }
    pu8Scan += uStep;
  }
  pcOut[uOut] = '\0';
  return uOut;
}
