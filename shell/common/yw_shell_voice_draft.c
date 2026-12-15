/**
 ******************************************************************************
 * @file    yw_shell_voice_draft.c
 * @brief   三端外壳共用纯内存 5 条防丢语音草稿环实现（纯 C11，0 <windows.h>，volatile 擦零）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "yw_shell_voice_draft.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void yw__sdraft_zero_mem(dm_io void *pvBuf, dm_in size_t uLen)
{
  volatile uint8 *pu8P = (volatile uint8 *)pvBuf;
  size_t uI = 0u;

  if ((NULL == pu8P) || (0u == uLen)) return;
  for (uI = 0u; uI < uLen; uI++) pu8P[uI] = 0u;
}

static size_t yw__sdraft_utf8_cap_len(dm_in const char *pcSrc, dm_in size_t uSrcLen,
                                      dm_in size_t uMaxBytes)
{
  size_t uKeep = (uSrcLen <= uMaxBytes) ? uSrcLen : uMaxBytes;

  if ((NULL == pcSrc) || (0u == uKeep)) return 0u;
  if (uKeep < uSrcLen)
  {
    while ((uKeep > 0u) && (0x80u == ((uint8)pcSrc[uKeep] & 0xC0u))) uKeep--;
  }
  if (uKeep > 0u)
  {
    size_t uPos = uKeep - 1u, uCont = 0u, uNeed = 1u;
    uint8 u8Lead = 0u;
    while ((uPos > 0u) && (0x80u == ((uint8)pcSrc[uPos] & 0xC0u)))
    {
      uPos--;
      uCont++;
    }
    if (0x80u == ((uint8)pcSrc[uPos] & 0xC0u)) return 0u;
    u8Lead = (uint8)pcSrc[uPos];
    if (0xC0u == (u8Lead & 0xE0u)) uNeed = 2u;
    else if (0xE0u == (u8Lead & 0xF0u)) uNeed = 3u;
    else if (0xF0u == (u8Lead & 0xF8u)) uNeed = 4u;
    if ((uCont + 1u) < uNeed) uKeep = uPos;
  }
  return uKeep;
}

static void yw__sdraft_now_hhmm(dm_out char acOut[8])
{
  time_t tNow = time(NULL);
  struct tm stTm;

  memset(&stTm, 0, sizeof(stTm));
#if defined(_WIN32)
  (void)localtime_s(&stTm, &tNow);
#else
  (void)localtime_r(&tNow, &stTm);
#endif
  (void)snprintf(acOut, 8u, "%02d:%02d", stTm.tm_hour, stTm.tm_min);
  acOut[7] = '\0';
}

static void yw__sdraft_free_entry(dm_io yw_shell_voice_draft_entry_st *pstEntry)
{
  if (NULL == pstEntry)
  {
    return;
  }
  if (NULL != pstEntry->pcText)
  {
    yw__sdraft_zero_mem(pstEntry->pcText, pstEntry->uLen + 1u);
    free(pstEntry->pcText);
    pstEntry->pcText = NULL;
  }
  yw__sdraft_zero_mem(pstEntry, sizeof(*pstEntry));
}

void yw_shell_voice_draft_init(dm_out yw_shell_voice_draft_ring_st *pstRing)
{
  if (NULL != pstRing)
  {
    memset(pstRing, 0, sizeof(*pstRing));
  }
}

void yw_shell_voice_draft_clear(dm_io yw_shell_voice_draft_ring_st *pstRing)
{
  uint32 u32I = 0u;

  if (NULL == pstRing)
  {
    return;
  }
  for (u32I = 0u; u32I < YW_SHELL_VOICE_DRAFT_MAX_ITEMS; u32I++)
  {
    yw__sdraft_free_entry(&pstRing->astEntries[u32I]);
  }
  pstRing->u32Count = 0u;
}

void yw_shell_voice_draft_fini(dm_io yw_shell_voice_draft_ring_st *pstRing)
{
  yw_shell_voice_draft_clear(pstRing);
  if (NULL != pstRing)
  {
    yw__sdraft_zero_mem(pstRing, sizeof(*pstRing));
  }
}

static int yw__sdraft_is_blank(dm_in const char *pcUtf8)
{
  const uint8 *pu8P = (const uint8 *)pcUtf8;

  if (NULL == pu8P)
  {
    return 1;
  }
  while (0u != *pu8P)
  {
    char cCh = (char)(*pu8P);
    if ((' ' != cCh) && ('\t' != cCh) && ('\r' != cCh) && ('\n' != cCh))
    {
      return 0;
    }
    pu8P++;
  }
  return 1;
}

static int yw__sdraft_find_utter(dm_in const yw_shell_voice_draft_ring_st *pstRing,
                                 dm_in uint64 u64UtterID)
{
  uint32 u32I = 0u;

  if ((NULL == pstRing) || (0u == u64UtterID))
  {
    return -1;
  }
  for (u32I = 0u; u32I < pstRing->u32Count; u32I++)
  {
    if (pstRing->astEntries[u32I].u64UtterID == u64UtterID)
    {
      return (int)u32I;
    }
  }
  return -1;
}

static int yw__sdraft_equals_latest(dm_in const yw_shell_voice_draft_ring_st *pstRing,
                                    dm_in const char *pcUtf8, dm_in size_t uLen)
{
  if ((NULL == pstRing) || (0u == pstRing->u32Count) || (NULL == pcUtf8))
  {
    return 0;
  }
  if ((NULL != pstRing->astEntries[0].pcText) && (pstRing->astEntries[0].uLen == uLen) &&
      (0 == memcmp(pstRing->astEntries[0].pcText, pcUtf8, uLen)))
  {
    return 1;
  }
  return 0;
}

static void yw__sdraft_insert_top(dm_io yw_shell_voice_draft_ring_st *pstRing,
                                  dm_in uint64 u64UtterID, dm_in const char *pcUtf8,
                                  dm_in size_t uLen)
{
  size_t uKeep = yw__sdraft_utf8_cap_len(pcUtf8, uLen, YW_SHELL_VOICE_DRAFT_MAX_BYTES);
  char *pcCopy = NULL;

  if (0u == uKeep)
  {
    return;
  }
  pcCopy = (char *)malloc(uKeep + 1u);
  if (NULL == pcCopy)
  {
    return;
  }
  memcpy(pcCopy, pcUtf8, uKeep);
  pcCopy[uKeep] = '\0';

  if (pstRing->u32Count >= YW_SHELL_VOICE_DRAFT_MAX_ITEMS)
  {
    yw__sdraft_free_entry(&pstRing->astEntries[YW_SHELL_VOICE_DRAFT_MAX_ITEMS - 1u]);
    pstRing->u32Count = YW_SHELL_VOICE_DRAFT_MAX_ITEMS - 1u;
  }
  if (pstRing->u32Count > 0u)
  {
    memmove(&pstRing->astEntries[1], &pstRing->astEntries[0],
            (size_t)pstRing->u32Count * sizeof(pstRing->astEntries[0]));
  }
  memset(&pstRing->astEntries[0], 0, sizeof(pstRing->astEntries[0]));
  pstRing->astEntries[0].u64UtterID = u64UtterID;
  yw__sdraft_now_hhmm(pstRing->astEntries[0].acTimeHHMM);
  pstRing->astEntries[0].pcText = pcCopy;
  pstRing->astEntries[0].uLen = uKeep;
  pstRing->u32Count++;
}

static void yw__sdraft_replace_slot(dm_io yw_shell_voice_draft_ring_st *pstRing, dm_in int iSlot,
                                    dm_in const char *pcUtf8, dm_in size_t uLen,
                                    dm_in int bRefreshTime)
{
  yw_shell_voice_draft_entry_st stEnt;
  size_t uKeep = 0u;
  char *pcFinal = NULL;

  if ((NULL == pstRing) || (iSlot < 0) || ((uint32)iSlot >= pstRing->u32Count))
  {
    return;
  }
  uKeep = yw__sdraft_utf8_cap_len(pcUtf8, uLen, YW_SHELL_VOICE_DRAFT_MAX_BYTES);
  if (0u == uKeep)
  {
    return;
  }
  pcFinal = (char *)malloc(uKeep + 1u);
  if (NULL == pcFinal)
  {
    return;
  }
  memcpy(pcFinal, pcUtf8, uKeep);
  pcFinal[uKeep] = '\0';

  stEnt = pstRing->astEntries[iSlot];
  if (NULL != stEnt.pcText)
  {
    yw__sdraft_zero_mem(stEnt.pcText, stEnt.uLen + 1u);
    free(stEnt.pcText);
  }
  stEnt.pcText = pcFinal;
  stEnt.uLen = uKeep;
  if (0 != bRefreshTime)
  {
    yw__sdraft_now_hhmm(stEnt.acTimeHHMM);
  }
  if (iSlot > 0)
  {
    memmove(&pstRing->astEntries[1], &pstRing->astEntries[0],
            (size_t)iSlot * sizeof(pstRing->astEntries[0]));
  }
  pstRing->astEntries[0] = stEnt;
}

void yw_shell_voice_draft_append(dm_io yw_shell_voice_draft_ring_st *pstRing,
                                 dm_in uint64 u64UtterID, dm_in const char *pcSegUtf8)
{
  size_t uSegLen = 0u;
  int iFound = -1;

  if ((NULL == pstRing) || (NULL == pcSegUtf8) || ('\0' == pcSegUtf8[0]))
  {
    return;
  }
  uSegLen = strlen(pcSegUtf8);
  iFound = yw__sdraft_find_utter(pstRing, u64UtterID);
  if (iFound >= 0)
  {
    yw_shell_voice_draft_entry_st stEnt = pstRing->astEntries[iFound];
    size_t uOldLen = 0u;
    size_t uComb = 0u;
    char *pcTmp = NULL;

    if ((NULL != stEnt.pcText) && (stEnt.uLen == uSegLen) &&
        (0 == memcmp(stEnt.pcText, pcSegUtf8, uSegLen)))
    {
      return;
    }
    uOldLen = (NULL != stEnt.pcText) ? stEnt.uLen : 0u;
    uComb = uOldLen + uSegLen;
    pcTmp = (char *)malloc(uComb + 1u);
    if (NULL == pcTmp)
    {
      return;
    }
    if (uOldLen > 0u)
    {
      memcpy(pcTmp, stEnt.pcText, uOldLen);
    }
    memcpy(pcTmp + uOldLen, pcSegUtf8, uSegLen);
    pcTmp[uComb] = '\0';
    yw__sdraft_replace_slot(pstRing, iFound, pcTmp, uComb, 0);
    yw__sdraft_zero_mem(pcTmp, uComb + 1u);
    free(pcTmp);
    return;
  }

  if ((0u == u64UtterID) && (0 != yw__sdraft_equals_latest(pstRing, pcSegUtf8, uSegLen)))
  {
    return;
  }
  yw__sdraft_insert_top(pstRing, u64UtterID, pcSegUtf8, uSegLen);
}

void yw_shell_voice_draft_record_partial(dm_io yw_shell_voice_draft_ring_st *pstRing,
                                         dm_in uint64 u64UtterID, dm_in const char *pcPartialUtf8)
{
  size_t uPartLen = 0u;
  int iFound = -1;

  if ((NULL == pstRing) || (0 != yw__sdraft_is_blank(pcPartialUtf8)))
  {
    return;
  }
  uPartLen = strlen(pcPartialUtf8);
  if (0 != yw__sdraft_equals_latest(pstRing, pcPartialUtf8, uPartLen))
  {
    return;
  }
  iFound = yw__sdraft_find_utter(pstRing, u64UtterID);
  if (iFound >= 0)
  {
    if ((NULL != pstRing->astEntries[iFound].pcText) &&
        (pstRing->astEntries[iFound].uLen >= uPartLen))
    {
      return;
    }
    yw__sdraft_replace_slot(pstRing, iFound, pcPartialUtf8, uPartLen, 1);
    return;
  }
  yw__sdraft_insert_top(pstRing, u64UtterID, pcPartialUtf8, uPartLen);
}

void yw_shell_voice_draft_replace_full(dm_io yw_shell_voice_draft_ring_st *pstRing,
                                       dm_in uint64 u64UtterID, dm_in const char *pcFullUtf8)
{
  size_t uLen = 0u;
  int iFound = -1;

  if ((NULL == pstRing) || (NULL == pcFullUtf8) || ('\0' == pcFullUtf8[0]))
  {
    return;
  }
  uLen = strlen(pcFullUtf8);
  iFound = yw__sdraft_find_utter(pstRing, u64UtterID);
  if (iFound >= 0)
  {
    /* 同 utterId 无条件覆盖（允许更短文本且不刷时间戳）并置顶 */
    yw__sdraft_replace_slot(pstRing, iFound, pcFullUtf8, uLen, 0);
    return;
  }
  yw_shell_voice_draft_append(pstRing, u64UtterID, pcFullUtf8);
}

uint32 yw_shell_voice_draft_count(dm_in const yw_shell_voice_draft_ring_st *pstRing)
{
  return (NULL != pstRing) ? pstRing->u32Count : 0u;
}

const yw_shell_voice_draft_entry_st *
yw_shell_voice_draft_get(dm_in const yw_shell_voice_draft_ring_st *pstRing, dm_in uint32 u32Idx)
{
  if ((NULL == pstRing) || (u32Idx >= pstRing->u32Count))
  {
    return NULL;
  }
  return &pstRing->astEntries[u32Idx];
}

size_t yw_shell_voice_draft_char_count(dm_in const char *pcUtf8)
{
  const uint8 *pu8P = (const uint8 *)pcUtf8;
  size_t uChars = 0u;

  if (NULL == pu8P)
  {
    return 0u;
  }
  while (0u != *pu8P)
  {
    if (0x80u != (*pu8P & 0xC0u))
    {
      uChars++;
    }
    pu8P++;
  }
  return uChars;
}

static int yw__sdraft_is_ws_byte(dm_in uint8 u8Ch)
{
  return ((' ' == (char)u8Ch) || ('\t' == (char)u8Ch) || ('\r' == (char)u8Ch) ||
          ('\n' == (char)u8Ch))
             ? 1
             : 0;
}

void yw_shell_voice_draft_preview(dm_in const char *pcUtf8, dm_out char *pcOut, dm_in size_t uCap,
                                  dm_in size_t uMaxChars, dm_in int bTrimEdges)
{
  size_t uOut = 0u;
  size_t uChars = 0u;
  const uint8 *pu8Start = (const uint8 *)pcUtf8;
  const uint8 *pu8End = NULL;
  const uint8 *pu8P = NULL;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return;
  }
  pcOut[0] = '\0';
  if ((NULL == pu8Start) || (0u == uMaxChars))
  {
    return;
  }
  pu8End = pu8Start + strlen(pcUtf8);
  if (0 != bTrimEdges)
  {
    while ((pu8Start < pu8End) && (0 != yw__sdraft_is_ws_byte(*pu8Start)))
    {
      pu8Start++;
    }
    while ((pu8End > pu8Start) && (0 != yw__sdraft_is_ws_byte(*(pu8End - 1))))
    {
      pu8End--;
    }
  }

  pu8P = pu8Start;
  while ((pu8P < pu8End) && (uOut + 5u < uCap))
  {
    uint8 u8Lead = *pu8P;
    size_t uStep = 1u;

    if (('\r' == (char)u8Lead) || ('\n' == (char)u8Lead))
    {
      if (('\r' == (char)u8Lead) && ((pu8P + 1) < pu8End) && ('\n' == (char)pu8P[1]))
      {
        pu8P++;
      }
      if ((uOut > 0u) && (' ' != pcOut[uOut - 1u]))
      {
        if (uChars >= uMaxChars)
        {
          memcpy(pcOut + uOut, "\xE2\x80\xA6", 3u);
          uOut += 3u;
          break;
        }
        pcOut[uOut++] = ' ';
        uChars++;
      }
      pu8P++;
      continue;
    }
    if (0xC0u == (u8Lead & 0xE0u)) uStep = 2u;
    else if (0xE0u == (u8Lead & 0xF0u)) uStep = 3u;
    else if (0xF0u == (u8Lead & 0xF8u)) uStep = 4u;
    if (uChars >= uMaxChars)
    {
      memcpy(pcOut + uOut, "\xE2\x80\xA6", 3u);
      uOut += 3u;
      break;
    }
    if ((uOut + uStep) >= uCap) break;
    {
      size_t uK = 0u;
      for (uK = 0u; (uK < uStep) && ((pu8P + uK) < pu8End); uK++)
      {
        pcOut[uOut++] = (char)pu8P[uK];
      }
      pu8P += uK;
    }
    uChars++;
  }
  pcOut[uOut] = '\0';
}
