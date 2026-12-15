/**
 ******************************************************************************
 * @file    yw_fix.c
 * @brief   无全局态统计拼音纠错实现（全量 DM SLUB 托管、0 泄漏、≤3ms 预算）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.fix"
#include "yw_fix.h"
#include "yw_cfg.h"
#include "../common/yw_dict_tsv.h"
#include <dm.h>
#include <dm/fs_util.h>
#include <dm/log.h>
#include <dm/mem.h>

#include <math.h>   /* log */
#include <stdlib.h> /* qsort */
#include <string.h> /* memcpy / memset / strcmp / strlen / strncmp */

#define YW__FIX_NEG (-1e30f)
#define YW__FIX_ABBR_COST 1.0f
#define YW__FIX_SLAB_SIZE ((size_t)1024u * 1024u)
#define YW__FIX_BUDGET_NS ((uint64)YW_FIX_BUDGET_US * 1000u)

typedef struct yw_fix_slot
{
  const char *pcKey;
  float fVal;
} yw_fix_slot_st;

typedef struct yw_fix_map
{
  yw_fix_slot_st *pstSlots;
  uint32 u32Mask;
  uint32 u32Count;
} yw_fix_map_st;

typedef struct yw_fix_slab
{
  struct yw_fix_slab *pstNext;
  size_t uCap;
  size_t uUsed;
  char acData[1];
} yw_fix_slab_st;

typedef struct yw_fix_joined
{
  const char *pcJoined;
  float fVal;
} yw_fix_joined_st;

typedef struct yw_fix_pick
{
  float fBest;
  char acText[YW_FIX_BYPASS_LEN + 8u];
} yw_fix_pick_st;

typedef struct yw_fix_dp_arg
{
  const yw_fix_ctx_t *pstCtx;
  const char *pcStr;
  int iLen;
  int iStart;
  float *pfDp;
  int *piCnt;
  bool_t bAbbr;
} yw_fix_dp_arg_st;

struct yw_fix_ctx
{
  yw_fix_slab_st *pstSlabs;
  yw_fix_map_st stWords;
  yw_fix_map_st stAbbrs;
  yw_fix_map_st stSyls;
  yw_fix_map_st stPrefixes;
  yw_fix_map_st stTexts;
  const char **ppcTextArr;
  int iTextCount;
  yw_fix_joined_st *pstJoined;
  int iJoinedCount;
  float afBest1[26];
  float afBest2[26 * 26];
};

static const char *const s_apcFixNeighbors[26] = {
    "qwsz",   "vghn",  "xdfv", "serfcx", "wsdr", "drtgvc", "ftyhbv", "gyujnb", "ujko",
    "huikmn", "jiolm", "kop",  "njk",    "bhjm", "iklp",   "ol",     "wa",     "edft",
    "awedxz", "rfgy",  "yhji", "cfgb",   "qase", "zsdc",   "tghu",   "asx"};

static uint32 yw__fix_hash(dm_in const char *pcStr, dm_in int iLen)
{
  uint32 u32H = 2166136261u;
  int iIdx = 0;

  for (iIdx = 0; iIdx < iLen; iIdx++)
  {
    u32H ^= (uint8)pcStr[iIdx];
    u32H *= 16777619u;
  }
  return u32H;
}

static int yw__fix_map_init(dm_out yw_fix_map_st *pstMap, dm_in uint32 u32Cap)
{
  pstMap->pstSlots =
      (yw_fix_slot_st *)dm_calloc_tag(u32Cap, sizeof(yw_fix_slot_st), YW_MEM_TAG_FIX);
  if (NULL == pstMap->pstSlots)
  {
    return DM_ALLOC;
  }
  pstMap->u32Mask = u32Cap - 1u;
  pstMap->u32Count = 0u;
  return DM_SUCCESS;
}

static yw_fix_slot_st *yw__fix_map_find(dm_in const yw_fix_map_st *pstMap, dm_in const char *pcKey,
                                        dm_in int iLen)
{
  uint32 u32Idx = yw__fix_hash(pcKey, iLen) & pstMap->u32Mask;
  uint32 u32Step = 0u;

  for (u32Step = 0u; u32Step <= pstMap->u32Mask; u32Step++)
  {
    yw_fix_slot_st *pstE = &pstMap->pstSlots[u32Idx];
    if ((NULL == pstE->pcKey) ||
        ((0 == strncmp(pstE->pcKey, pcKey, (size_t)iLen)) && ('\0' == pstE->pcKey[iLen])))
    {
      return pstE;
    }
    u32Idx = (u32Idx + 1u) & pstMap->u32Mask;
  }
  return NULL;
}

static int yw__fix_map_grow(dm_io yw_fix_map_st *pstMap)
{
  yw_fix_map_st stBig;
  uint32 u32Idx = 0u;

  if (DM_SUCCESS != yw__fix_map_init(&stBig, (pstMap->u32Mask + 1u) * 2u))
  {
    return DM_ALLOC;
  }
  for (u32Idx = 0u; u32Idx <= pstMap->u32Mask; u32Idx++)
  {
    const char *pcK = pstMap->pstSlots[u32Idx].pcKey;
    if (NULL == pcK)
    {
      continue;
    }
    *yw__fix_map_find(&stBig, pcK, (int)strlen(pcK)) = pstMap->pstSlots[u32Idx];
  }
  stBig.u32Count = pstMap->u32Count;
  dm_free_tag(pstMap->pstSlots);
  *pstMap = stBig;
  return DM_SUCCESS;
}

static const char *yw__fix_arena_dup(dm_io yw_fix_ctx_t *pstCtx, dm_in const char *pcStr,
                                     dm_in int iLen)
{
  size_t uNeed = 0u;
  yw_fix_slab_st *pstSlab = NULL;
  char *pcDst = NULL;

  if ((NULL == pstCtx) || (iLen < 0))
  {
    return NULL;
  }
  uNeed = (size_t)iLen + 1u;
  pstSlab = pstCtx->pstSlabs;

  if ((NULL == pstSlab) || ((pstSlab->uCap - pstSlab->uUsed) < uNeed))
  {
    size_t uSlabCap = (uNeed > YW__FIX_SLAB_SIZE) ? uNeed : YW__FIX_SLAB_SIZE;
    pstSlab = (yw_fix_slab_st *)dm_malloc_tag(sizeof(yw_fix_slab_st) + uSlabCap, YW_MEM_TAG_FIX);
    if (NULL == pstSlab)
    {
      return NULL;
    }
    pstSlab->pstNext = pstCtx->pstSlabs;
    pstSlab->uCap = uSlabCap;
    pstSlab->uUsed = 0u;
    pstCtx->pstSlabs = pstSlab;
  }
  pcDst = pstSlab->acData + pstSlab->uUsed;
  if (iLen > 0)
  {
    memcpy(pcDst, pcStr, (size_t)iLen);
  }
  pcDst[iLen] = '\0';
  pstSlab->uUsed += uNeed;
  return pcDst;
}

static int yw__fix_map_put_max(dm_io yw_fix_ctx_t *pstCtx, dm_io yw_fix_map_st *pstMap,
                               dm_in const char *pcKey, dm_in int iLen, dm_in float fVal)
{
  yw_fix_slot_st *pstE = yw__fix_map_find(pstMap, pcKey, iLen);

  if (NULL == pstE)
  {
    return DM_OVERFLOW;
  }
  if (NULL != pstE->pcKey)
  {
    if (fVal > pstE->fVal)
    {
      pstE->fVal = fVal;
    }
    return DM_SUCCESS;
  }
  pstE->pcKey = yw__fix_arena_dup(pstCtx, pcKey, iLen);
  if (NULL == pstE->pcKey)
  {
    return DM_ALLOC;
  }
  pstE->fVal = fVal;
  pstMap->u32Count++;
  if ((pstMap->u32Count * 10u) > ((pstMap->u32Mask + 1u) * 6u))
  {
    return yw__fix_map_grow(pstMap);
  }
  return DM_SUCCESS;
}

static bool_t yw__fix_is_syl(dm_in const yw_fix_ctx_t *pstCtx, dm_in const char *pcS, dm_in int iL)
{
  yw_fix_slot_st *pstE = yw__fix_map_find(&pstCtx->stSyls, pcS, iL);
  return ((NULL != pstE) && (NULL != pstE->pcKey)) ? DM_TRUE : DM_FALSE;
}

static bool_t yw__fix_is_prefix(dm_in const yw_fix_ctx_t *pstCtx, dm_in const char *pcS,
                                dm_in int iL)
{
  yw_fix_slot_st *pstE = yw__fix_map_find(&pstCtx->stPrefixes, pcS, iL);
  return ((NULL != pstE) && (NULL != pstE->pcKey)) ? DM_TRUE : DM_FALSE;
}

static bool_t yw__fix_is_zcs_h(dm_in const char *pcS)
{
  return ((('z' == pcS[0]) || ('c' == pcS[0]) || ('s' == pcS[0])) && ('h' == pcS[1])) ? DM_TRUE
                                                                                      : DM_FALSE;
}

static int yw__fix_cmp_joined(dm_in const void *pvA, dm_in const void *pvB)
{
  const yw_fix_joined_st *pstA = (const yw_fix_joined_st *)pvA;
  const yw_fix_joined_st *pstB = (const yw_fix_joined_st *)pvB;
  return strcmp(pstA->pcJoined, pstB->pcJoined);
}

static float yw__fix_best_prefix(dm_in const yw_fix_ctx_t *pstCtx, dm_in const char *pcT,
                                 dm_in int iLen)
{
  int iLo = 0;
  int iHi = pstCtx->iJoinedCount;
  float fBest = YW__FIX_NEG;
  int iIdx = 0;

  if (1 == iLen)
  {
    return pstCtx->afBest1[pcT[0] - 'a'];
  }
  if (2 == iLen)
  {
    return pstCtx->afBest2[(pcT[0] - 'a') * 26 + (pcT[1] - 'a')];
  }
  while (iLo < iHi)
  {
    int iMid = (iLo + iHi) / 2;
    if (strncmp(pstCtx->pstJoined[iMid].pcJoined, pcT, (size_t)iLen) < 0)
    {
      iLo = iMid + 1;
    }
    else
    {
      iHi = iMid;
    }
  }
  for (iIdx = iLo; (iIdx < pstCtx->iJoinedCount) &&
                   (0 == strncmp(pstCtx->pstJoined[iIdx].pcJoined, pcT, (size_t)iLen));
       iIdx++)
  {
    if (pstCtx->pstJoined[iIdx].fVal > fBest)
    {
      fBest = pstCtx->pstJoined[iIdx].fVal;
    }
  }
  return fBest;
}

static int yw__fix_add_abbrs(dm_io yw_fix_ctx_t *pstCtx, dm_in char **ppcSyl,
                             dm_in const int *piLen, dm_in int iTotal, dm_in int iIdx,
                             dm_io char *pcKey, dm_in int iKLen, dm_in int iNAbbr,
                             dm_in float fLogP)
{
  int iBase = iKLen;
  int iRc = DM_SUCCESS;

  if (iIdx == iTotal)
  {
    if (iNAbbr > 0)
    {
      return yw__fix_map_put_max(pstCtx, &pstCtx->stAbbrs, pcKey, iKLen,
                                 fLogP - (YW__FIX_ABBR_COST * (float)iNAbbr));
    }
    return DM_SUCCESS;
  }
  if (iIdx > 0)
  {
    pcKey[iBase++] = ' ';
  }
  memcpy(pcKey + iBase, ppcSyl[iIdx], (size_t)piLen[iIdx]);
  iRc = yw__fix_add_abbrs(pstCtx, ppcSyl, piLen, iTotal, iIdx + 1, pcKey, iBase + piLen[iIdx],
                          iNAbbr, fLogP);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  if (piLen[iIdx] > 1)
  {
    iRc = yw__fix_add_abbrs(pstCtx, ppcSyl, piLen, iTotal, iIdx + 1, pcKey, iBase + 1, iNAbbr + 1,
                            fLogP);
    if (DM_SUCCESS != iRc)
    {
      return iRc;
    }
  }
  if ((piLen[iIdx] > 2) && (DM_TRUE == yw__fix_is_zcs_h(ppcSyl[iIdx])))
  {
    return yw__fix_add_abbrs(pstCtx, ppcSyl, piLen, iTotal, iIdx + 1, pcKey, iBase + 2, iNAbbr + 1,
                             fLogP);
  }
  return DM_SUCCESS;
}

static int yw__fix_index_entry(dm_io yw_fix_ctx_t *pstCtx, dm_in const yw_dict_tsv_entry_st *pstE,
                               dm_in double dTotal)
{
  char *apcSyl[8];
  int aiSLen[8];
  int iK = 0;
  float fLogP = 0.0f;
  yw_fix_slot_st *pstHad = NULL;
  char acJoined[64];
  char acKey[64];
  int iJLen = 0;
  const char *pcC = NULL;
  int iA = 0;

  if (DM_FALSE == yw_dict_tsv_split_syls(pstE->pcCode, apcSyl, aiSLen, &iK))
  {
    return DM_SUCCESS;
  }
  fLogP = (float)log(pstE->dWeight / dTotal);
  pstHad = yw__fix_map_find(&pstCtx->stWords, pstE->pcCode, pstE->iLen);
  if ((NULL == pstHad->pcKey) || (fLogP > pstHad->fVal))
  {
    const char *pcTxt = yw__fix_arena_dup(pstCtx, pstE->pcText, pstE->iTextLen);
    yw_fix_slot_st *pstT = NULL;
    if (NULL == pcTxt)
    {
      return DM_ALLOC;
    }
    pstCtx->ppcTextArr[pstCtx->iTextCount] = pcTxt;
    pstT = yw__fix_map_find(&pstCtx->stTexts, pstE->pcCode, pstE->iLen);
    if (NULL != pstT->pcKey)
    {
      pstT->fVal = (float)pstCtx->iTextCount;
    }
    else if (DM_SUCCESS != yw__fix_map_put_max(pstCtx, &pstCtx->stTexts, pstE->pcCode, pstE->iLen,
                                               (float)pstCtx->iTextCount))
    {
      return DM_ALLOC;
    }
    pstCtx->iTextCount++;
  }
  if (DM_SUCCESS != yw__fix_map_put_max(pstCtx, &pstCtx->stWords, pstE->pcCode, pstE->iLen, fLogP))
  {
    return DM_ALLOC;
  }

  memset(acJoined, 0, sizeof(acJoined));
  for (pcC = pstE->pcCode; ('\0' != *pcC) && (iJLen < 60); pcC++)
  {
    if (' ' != *pcC)
    {
      acJoined[iJLen++] = *pcC;
    }
  }
  pstCtx->pstJoined[pstCtx->iJoinedCount].pcJoined = yw__fix_arena_dup(pstCtx, acJoined, iJLen);
  if (NULL == pstCtx->pstJoined[pstCtx->iJoinedCount].pcJoined)
  {
    return DM_ALLOC;
  }
  pstCtx->pstJoined[pstCtx->iJoinedCount].fVal = fLogP;
  pstCtx->iJoinedCount++;
  if ((iJLen >= 1) && (fLogP > pstCtx->afBest1[acJoined[0] - 'a']))
  {
    pstCtx->afBest1[acJoined[0] - 'a'] = fLogP;
  }
  if ((iJLen >= 2) && (fLogP > pstCtx->afBest2[(acJoined[0] - 'a') * 26 + (acJoined[1] - 'a')]))
  {
    pstCtx->afBest2[(acJoined[0] - 'a') * 26 + (acJoined[1] - 'a')] = fLogP;
  }
  if (iK <= 4)
  {
    int iRc = yw__fix_add_abbrs(pstCtx, apcSyl, aiSLen, iK, 0, acKey, 0, 0, fLogP);
    if (DM_SUCCESS != iRc)
    {
      return iRc;
    }
  }
  for (iA = 0; (iA < iK) && (iA < 8); iA++)
  {
    int iB = 0;
    int iRc = DM_SUCCESS;
    if (DM_TRUE == yw__fix_is_syl(pstCtx, apcSyl[iA], aiSLen[iA]))
    {
      continue;
    }
    iRc = yw__fix_map_put_max(pstCtx, &pstCtx->stSyls, apcSyl[iA], aiSLen[iA], 0.0f);
    if (DM_SUCCESS != iRc)
    {
      return iRc;
    }
    for (iB = 1; iB < aiSLen[iA]; iB++)
    {
      iRc = yw__fix_map_put_max(pstCtx, &pstCtx->stPrefixes, apcSyl[iA], iB, 0.0f);
      if (DM_SUCCESS != iRc)
      {
        return iRc;
      }
    }
  }
  return DM_SUCCESS;
}

int yw_fix_create(dm_in const char *pcDictPath, dm_out yw_fix_ctx_t **ppstOut)
{
  yw_fix_ctx_t *pstCtx = NULL;
  char *pcRaw = NULL;
  size_t uRawLen = 0u;
  char *pcBody = NULL;
  yw_dict_tsv_entry_st *pstEntries = NULL;
  int iCount = 0;
  double dTotal = 0.0;
  int iIdx = 0;
  int iRc = DM_SUCCESS;

  if ((NULL == pcDictPath) || ('\0' == pcDictPath[0]) || (NULL == ppstOut))
  {
    return DM_INVALID;
  }
  *ppstOut = NULL;

  iRc = dm_fs_read_file(pcDictPath, (size_t)32u * 1024u * 1024u, &pcRaw, &uRawLen);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  pcBody = yw_dict_tsv_find_body(pcRaw);
  if (NULL == pcBody)
  {
    dm_free(pcRaw);
    return DM_INVALID;
  }

  pstCtx = (yw_fix_ctx_t *)dm_calloc_tag(1u, sizeof(yw_fix_ctx_t), YW_MEM_TAG_FIX);
  if (NULL == pstCtx)
  {
    dm_free(pcRaw);
    return DM_ALLOC;
  }
  iRc = yw_dict_tsv_parse_entries(pcBody, YW_MEM_TAG_FIX, &pstEntries, &iCount, &dTotal);
  if (DM_SUCCESS != iRc)
  {
    dm_free(pcRaw);
    yw_fix_destroy(pstCtx);
    return iRc;
  }

  if ((DM_SUCCESS != yw__fix_map_init(&pstCtx->stWords, 1u << 17u)) ||
      (DM_SUCCESS != yw__fix_map_init(&pstCtx->stAbbrs, 1u << 18u)) ||
      (DM_SUCCESS != yw__fix_map_init(&pstCtx->stSyls, 2048u)) ||
      (DM_SUCCESS != yw__fix_map_init(&pstCtx->stPrefixes, 4096u)) ||
      (DM_SUCCESS != yw__fix_map_init(&pstCtx->stTexts, 1u << 17u)))
  {
    dm_free_tag(pstEntries);
    dm_free(pcRaw);
    yw_fix_destroy(pstCtx);
    return DM_ALLOC;
  }
  pstCtx->ppcTextArr =
      (const char **)dm_calloc_tag((size_t)iCount + 1u, sizeof(const char *), YW_MEM_TAG_FIX);
  pstCtx->pstJoined = (yw_fix_joined_st *)dm_calloc_tag((size_t)iCount + 1u,
                                                        sizeof(yw_fix_joined_st), YW_MEM_TAG_FIX);
  if ((NULL == pstCtx->ppcTextArr) || (NULL == pstCtx->pstJoined))
  {
    dm_free_tag(pstEntries);
    dm_free(pcRaw);
    yw_fix_destroy(pstCtx);
    return DM_ALLOC;
  }
  for (iIdx = 0; iIdx < 26; iIdx++)
  {
    pstCtx->afBest1[iIdx] = YW__FIX_NEG;
  }
  for (iIdx = 0; iIdx < (26 * 26); iIdx++)
  {
    pstCtx->afBest2[iIdx] = YW__FIX_NEG;
  }
  for (iIdx = 0; iIdx < iCount; iIdx++)
  {
    if (DM_SUCCESS != yw__fix_index_entry(pstCtx, &pstEntries[iIdx], dTotal))
    {
      dm_free_tag(pstEntries);
      dm_free(pcRaw);
      yw_fix_destroy(pstCtx);
      return DM_ALLOC;
    }
  }
  dm_free_tag(pstEntries);
  dm_free(pcRaw);

  if (0u == pstCtx->stSyls.u32Count)
  {
    yw_fix_destroy(pstCtx);
    return DM_INVALID;
  }
  qsort(pstCtx->pstJoined, (size_t)pstCtx->iJoinedCount, sizeof(yw_fix_joined_st),
        yw__fix_cmp_joined);
  *ppstOut = pstCtx;
  return DM_SUCCESS;
}

void yw_fix_destroy(dm_io yw_fix_ctx_t *pstCtx)
{
  yw_fix_slab_st *pstCur = NULL;

  if (NULL == pstCtx)
  {
    return;
  }
  if (NULL != pstCtx->stWords.pstSlots)
  {
    dm_free_tag(pstCtx->stWords.pstSlots);
  }
  if (NULL != pstCtx->stAbbrs.pstSlots)
  {
    dm_free_tag(pstCtx->stAbbrs.pstSlots);
  }
  if (NULL != pstCtx->stSyls.pstSlots)
  {
    dm_free_tag(pstCtx->stSyls.pstSlots);
  }
  if (NULL != pstCtx->stPrefixes.pstSlots)
  {
    dm_free_tag(pstCtx->stPrefixes.pstSlots);
  }
  if (NULL != pstCtx->stTexts.pstSlots)
  {
    dm_free_tag(pstCtx->stTexts.pstSlots);
  }
  if (NULL != pstCtx->ppcTextArr)
  {
    dm_free_tag((void *)pstCtx->ppcTextArr);
  }
  if (NULL != pstCtx->pstJoined)
  {
    dm_free_tag(pstCtx->pstJoined);
  }
  pstCur = pstCtx->pstSlabs;
  while (NULL != pstCur)
  {
    yw_fix_slab_st *pstNext = pstCur->pstNext;
    dm_free_tag(pstCur);
    pstCur = pstNext;
  }
  dm_free_tag(pstCtx);
  return;
}

static bool_t yw__fix_segmentable(dm_in const yw_fix_ctx_t *pstCtx, dm_in const char *pcS,
                                  dm_in int iN)
{
  uint8 au8Ok[YW_FIX_BYPASS_LEN + 4u];
  int iI = 0;

  memset(au8Ok, 0, sizeof(au8Ok));
  au8Ok[0] = 1u;
  for (iI = 0; iI < iN; iI++)
  {
    int iL = 1;
    if (0u == au8Ok[iI])
    {
      continue;
    }
    for (iL = 1; (iL <= 6) && ((iI + iL) <= iN); iL++)
    {
      if (DM_TRUE == yw__fix_is_syl(pstCtx, pcS + iI, iL))
      {
        au8Ok[iI + iL] = 1u;
      }
    }
  }
  return (0u != au8Ok[iN]) ? DM_TRUE : DM_FALSE;
}

static void yw__fix_expand(dm_in const yw_fix_dp_arg_st *pstArg, dm_in int iPos, dm_in int iK,
                           dm_io char *pcKey, dm_in int iKLen, dm_in bool_t bAnyAbbr)
{
  int iL = 1;

  for (iL = 1; (iL <= 6) && ((iPos + iL) <= pstArg->iLen); iL++)
  {
    bool_t bFull = yw__fix_is_syl(pstArg->pstCtx, pstArg->pcStr + iPos, iL);
    bool_t bAb = DM_FALSE;
    int iKl = iKLen;
    bool_t bNowAbbr = DM_FALSE;
    float fV = YW__FIX_NEG;

    if (DM_TRUE == pstArg->bAbbr)
    {
      if (((1 == iL) && (NULL == strchr("aeiouv", pstArg->pcStr[iPos]))) ||
          ((2 == iL) && (DM_TRUE == yw__fix_is_zcs_h(pstArg->pcStr + iPos))))
      {
        bAb = DM_TRUE;
      }
    }
    if ((DM_FALSE == bFull) && (DM_FALSE == bAb))
    {
      continue;
    }
    if (iK > 0)
    {
      pcKey[iKl++] = ' ';
    }
    memcpy(pcKey + iKl, pstArg->pcStr + iPos, (size_t)iL);
    iKl += iL;
    bNowAbbr = ((DM_TRUE == bAnyAbbr) || (DM_FALSE == bFull)) ? DM_TRUE : DM_FALSE;
    if (DM_FALSE == bNowAbbr)
    {
      yw_fix_slot_st *pstW = yw__fix_map_find(&pstArg->pstCtx->stWords, pcKey, iKl);
      if ((NULL != pstW) && (NULL != pstW->pcKey))
      {
        fV = pstW->fVal;
      }
    }
    if (DM_TRUE == pstArg->bAbbr)
    {
      yw_fix_slot_st *pstA = yw__fix_map_find(&pstArg->pstCtx->stAbbrs, pcKey, iKl);
      if ((NULL != pstA) && (NULL != pstA->pcKey) && (pstA->fVal > fV))
      {
        fV = pstA->fVal;
      }
    }
    if ((fV > (YW__FIX_NEG / 2.0f)) &&
        ((pstArg->pfDp[pstArg->iStart] + fV) > pstArg->pfDp[iPos + iL]))
    {
      pstArg->pfDp[iPos + iL] = pstArg->pfDp[pstArg->iStart] + fV;
      pstArg->piCnt[iPos + iL] = pstArg->piCnt[pstArg->iStart] + 1;
    }
    if ((iK + 1) < 4)
    {
      yw__fix_expand(pstArg, iPos + iL, iK + 1, pcKey, iKl, bNowAbbr);
    }
  }
  return;
}

static float yw__fix_score_dp(dm_in const yw_fix_ctx_t *pstCtx, dm_in const char *pcS, dm_in int iN,
                              dm_out float *pfDp, dm_in bool_t bAbbr)
{
  int aiCnt[YW_FIX_BYPASS_LEN + 4u];
  char acKey[48];
  yw_fix_dp_arg_st stArg;
  int iI = 0;

  for (iI = 0; iI <= iN; iI++)
  {
    pfDp[iI] = YW__FIX_NEG;
    aiCnt[iI] = 0;
  }
  pfDp[0] = 0.0f;
  stArg.pstCtx = pstCtx;
  stArg.pcStr = pcS;
  stArg.iLen = iN;
  stArg.pfDp = pfDp;
  stArg.piCnt = aiCnt;
  stArg.bAbbr = bAbbr;

  for (iI = 0; iI < iN; iI++)
  {
    if (pfDp[iI] > (YW__FIX_NEG / 2.0f))
    {
      stArg.iStart = iI;
      yw__fix_expand(&stArg, iI, 0, acKey, 0, DM_FALSE);
    }
  }
  return pfDp[iN];
}

static float yw__fix_score_as_typed(dm_in const yw_fix_ctx_t *pstCtx, dm_in const char *pcS,
                                    dm_in int iN)
{
  float afDp[YW_FIX_BYPASS_LEN + 4u];
  float fBest = yw__fix_score_dp(pstCtx, pcS, iN, afDp, DM_TRUE);
  int iK = 0;

  for (iK = 0; iK < iN; iK++)
  {
    if ((afDp[iK] < (YW__FIX_NEG / 2.0f)) || ((iN - iK) > 24))
    {
      continue;
    }
    float fT = yw__fix_best_prefix(pstCtx, pcS + iK, iN - iK);
    if ((fT > (YW__FIX_NEG / 2.0f)) && ((afDp[iK] + fT) > fBest))
    {
      fBest = afDp[iK] + fT;
    }
  }
  return fBest;
}

static bool_t yw__fix_in_progress(dm_in const yw_fix_ctx_t *pstCtx, dm_in const char *pcS,
                                  dm_in int iN)
{
  int iK = 0;

  for (iK = iN - 1; (iK >= 0) && ((iN - iK) <= 5); iK--)
  {
    if ((DM_TRUE == yw__fix_is_prefix(pstCtx, pcS + iK, iN - iK)) &&
        ((0 == iK) || (DM_TRUE == yw__fix_segmentable(pstCtx, pcS, iK))))
    {
      return DM_TRUE;
    }
  }
  return DM_FALSE;
}

static void yw__fix_consider(dm_in const yw_fix_ctx_t *pstCtx, dm_io yw_fix_pick_st *pstPk,
                             dm_in const char *pcV, dm_in int iN, dm_in float fPenalty)
{
  float afDp[YW_FIX_BYPASS_LEN + 4u];
  float fSc = 0.0f;

  if ((iN < 2) || (iN > (int)YW_FIX_BYPASS_LEN) ||
      (DM_FALSE == yw__fix_segmentable(pstCtx, pcV, iN)))
  {
    return;
  }
  fSc = yw__fix_score_dp(pstCtx, pcV, iN, afDp, DM_FALSE);
  if ((fSc > (YW__FIX_NEG / 2.0f)) && ((fSc + fPenalty) > pstPk->fBest))
  {
    pstPk->fBest = fSc + fPenalty;
    memcpy(pstPk->acText, pcV, (size_t)iN);
    pstPk->acText[iN] = '\0';
  }
  return;
}

static void yw__fix_resolve_text(dm_in const yw_fix_ctx_t *pstCtx, dm_in const char *pcFixed,
                                 dm_out char *pcOut, dm_in size_t uCap)
{
  typedef struct yw_fix_step
  {
    float fV;
    int iPrev;
    char acKey[48];
  } yw_fix_step_st;
  yw_fix_step_st astSt[YW_FIX_BYPASS_LEN + 4u];
  const char *apcParts[YW_FIX_BYPASS_LEN + 4u];
  int iN = (int)strlen(pcFixed);
  int iI = 0;
  int iNP = 0;
  size_t uUsed = 0u;

  pcOut[0] = '\0';
  if ((iN <= 0) || (iN > (int)YW_FIX_BYPASS_LEN))
  {
    return;
  }
  for (iI = 0; iI <= iN; iI++)
  {
    astSt[iI].fV = YW__FIX_NEG;
    astSt[iI].iPrev = -1;
    astSt[iI].acKey[0] = '\0';
  }
  astSt[0].fV = 0.0f;

  for (iI = 0; iI < iN; iI++)
  {
    int iL = 1;
    if (astSt[iI].fV < (YW__FIX_NEG / 2.0f))
    {
      continue;
    }
    for (iL = 1; (iL <= 6) && ((iI + iL) <= iN); iL++)
    {
      char acKey[48];
      int iPos;
      int iKl = 0;
      yw_fix_slot_st *pstW = NULL;
      if (DM_FALSE == yw__fix_is_syl(pstCtx, pcFixed + iI, iL))
      {
        continue;
      }
      /* 仅用贪心一阶前瞻供离线展示，完整多音节由 yw_rime_svc_lookup_top1 接管 */
      memcpy(acKey, pcFixed + iI, (size_t)iL);
      iKl = iL;
      iPos = iI + iL;
      pstW = yw__fix_map_find(&pstCtx->stWords, acKey, iKl);
      if ((NULL != pstW) && (NULL != pstW->pcKey) && ((astSt[iI].fV + pstW->fVal) > astSt[iPos].fV))
      {
        astSt[iPos].fV = astSt[iI].fV + pstW->fVal;
        astSt[iPos].iPrev = iI;
        memcpy(astSt[iPos].acKey, acKey, (size_t)iKl);
        astSt[iPos].acKey[iKl] = '\0';
      }
    }
  }
  if (astSt[iN].fV < (YW__FIX_NEG / 2.0f))
  {
    return;
  }
  for (iI = iN; (iI > 0) && (iNP < (int)YW_FIX_BYPASS_LEN); iI = astSt[iI].iPrev)
  {
    yw_fix_slot_st *pstT =
        yw__fix_map_find(&pstCtx->stTexts, astSt[iI].acKey, (int)strlen(astSt[iI].acKey));
    if ((NULL == pstT) || (NULL == pstT->pcKey))
    {
      return;
    }
    apcParts[iNP++] = pstCtx->ppcTextArr[(int)pstT->fVal];
  }
  for (iI = iNP - 1; iI >= 0; iI--)
  {
    size_t uPLen = strlen(apcParts[iI]);
    if ((uUsed + uPLen + 1u) > uCap)
    {
      break;
    }
    memcpy(pcOut + uUsed, apcParts[iI], uPLen);
    uUsed += uPLen;
    pcOut[uUsed] = '\0';
  }
  return;
}

static void yw__fix_walk_word(dm_in const yw_fix_ctx_t *pstCtx, dm_in const char *pcS, dm_in int iN,
                              dm_in int iStart, dm_in int iPos, dm_in int iK, dm_io char *pcKey,
                              dm_in int iKl, dm_io float *pfV, dm_io int *piPrev,
                              dm_io char (*paacKey)[48])
{
  int iL = 1;

  for (iL = 1; (iL <= 6) && ((iPos + iL) <= iN); iL++)
  {
    int iNextKl = iKl;
    yw_fix_slot_st *pstW = NULL;
    if (DM_FALSE == yw__fix_is_syl(pstCtx, pcS + iPos, iL))
    {
      continue;
    }
    if (iK > 0)
    {
      pcKey[iNextKl++] = ' ';
    }
    memcpy(pcKey + iNextKl, pcS + iPos, (size_t)iL);
    iNextKl += iL;
    pstW = yw__fix_map_find(&pstCtx->stWords, pcKey, iNextKl);
    if ((NULL != pstW) && (NULL != pstW->pcKey) && ((pfV[iStart] + pstW->fVal) > pfV[iPos + iL]))
    {
      pfV[iPos + iL] = pfV[iStart] + pstW->fVal;
      piPrev[iPos + iL] = iStart;
      memcpy(paacKey[iPos + iL], pcKey, (size_t)iNextKl);
      paacKey[iPos + iL][iNextKl] = '\0';
    }
    if ((iK + 1) < 4)
    {
      yw__fix_walk_word(pstCtx, pcS, iN, iStart, iPos + iL, iK + 1, pcKey, iNextKl, pfV, piPrev,
                        paacKey);
    }
  }
  return;
}

static void yw__fix_best_text(dm_in const yw_fix_ctx_t *pstCtx, dm_in const char *pcFixed,
                              dm_out char *pcOut, dm_in size_t uCap)
{
  float afV[YW_FIX_BYPASS_LEN + 4u];
  int aiPrev[YW_FIX_BYPASS_LEN + 4u];
  char aacKey[YW_FIX_BYPASS_LEN + 4u][48];
  const char *apcParts[YW_FIX_BYPASS_LEN + 4u];
  char acBuf[48];
  int iN = (int)strlen(pcFixed);
  int iI = 0;
  int iNP = 0;
  size_t uUsed = 0u;

  pcOut[0] = '\0';
  if ((iN <= 0) || (iN > (int)YW_FIX_BYPASS_LEN))
  {
    return;
  }
  for (iI = 0; iI <= iN; iI++)
  {
    afV[iI] = YW__FIX_NEG;
    aiPrev[iI] = -1;
    aacKey[iI][0] = '\0';
  }
  afV[0] = 0.0f;
  for (iI = 0; iI < iN; iI++)
  {
    if (afV[iI] > (YW__FIX_NEG / 2.0f))
    {
      yw__fix_walk_word(pstCtx, pcFixed, iN, iI, iI, 0, acBuf, 0, afV, aiPrev, aacKey);
    }
  }
  if (afV[iN] < (YW__FIX_NEG / 2.0f))
  {
    yw__fix_resolve_text(pstCtx, pcFixed, pcOut, uCap);
    return;
  }
  for (iI = iN; (iI > 0) && (iNP < (int)YW_FIX_BYPASS_LEN); iI = aiPrev[iI])
  {
    yw_fix_slot_st *pstT = yw__fix_map_find(&pstCtx->stTexts, aacKey[iI], (int)strlen(aacKey[iI]));
    if ((NULL == pstT) || (NULL == pstT->pcKey))
    {
      return;
    }
    apcParts[iNP++] = pstCtx->ppcTextArr[(int)pstT->fVal];
  }
  for (iI = iNP - 1; iI >= 0; iI--)
  {
    size_t uPLen = strlen(apcParts[iI]);
    if ((uUsed + uPLen + 1u) > uCap)
    {
      break;
    }
    memcpy(pcOut + uUsed, apcParts[iI], uPLen);
    uUsed += uPLen;
    pcOut[uUsed] = '\0';
  }
  return;
}

static void yw__fix_search_edits(dm_in const yw_fix_ctx_t *pstCtx, dm_in const char *pcRaw,
                                 dm_in int iN, dm_in bool_t bTyping, dm_in uint64 u64DeadlineNs,
                                 dm_io yw_fix_pick_st *pstPk)
{
  char acV[YW_FIX_BYPASS_LEN + 8u];
  int iLim = (DM_TRUE == bTyping) ? (iN - 1) : iN;
  int iI = 0;

  /* 1) 相邻字母换位 */
  for (iI = 0; (iI + 1) < iN; iI++)
  {
    if (pcRaw[iI] == pcRaw[iI + 1])
    {
      continue;
    }
    memcpy(acV, pcRaw, (size_t)iN);
    acV[iI] = pcRaw[iI + 1];
    acV[iI + 1] = pcRaw[iI];
    yw__fix_consider(pstCtx, pstPk, acV, iN, -3.0f);
  }
  if (dm_hrtime() >= u64DeadlineNs)
  {
    return;
  }
  /* 2) QWERTY 邻键替换 */
  for (iI = 0; iI < iN; iI++)
  {
    const char *pcNb = s_apcFixNeighbors[pcRaw[iI] - 'a'];
    memcpy(acV, pcRaw, (size_t)iN);
    for (; '\0' != *pcNb; pcNb++)
    {
      acV[iI] = *pcNb;
      yw__fix_consider(pstCtx, pstPk, acV, iN, -5.5f);
    }
    if (dm_hrtime() >= u64DeadlineNs)
    {
      return;
    }
  }
  /* 3) 多敲删除（叠字罚分更轻） */
  for (iI = 0; iI < iLim; iI++)
  {
    float fPen = ((iI > 0) && (pcRaw[iI] == pcRaw[iI - 1])) ? -3.0f : -6.5f;
    if (iI > 0)
    {
      memcpy(acV, pcRaw, (size_t)iI);
    }
    if ((iN - iI - 1) > 0)
    {
      memcpy(acV + iI, pcRaw + iI + 1, (size_t)(iN - iI - 1));
    }
    yw__fix_consider(pstCtx, pstPk, acV, iN - 1, fPen);
  }
  if (dm_hrtime() >= u64DeadlineNs)
  {
    return;
  }
  /* 4) 漏键插入 */
  for (iI = 0; iI <= iLim; iI++)
  {
    int iCh = 0;
    if (iI > 0)
    {
      memcpy(acV, pcRaw, (size_t)iI);
    }
    if ((iN - iI) > 0)
    {
      memcpy(acV + iI + 1, pcRaw + iI, (size_t)(iN - iI));
    }
    for (iCh = 'a'; iCh <= 'z'; iCh++)
    {
      acV[iI] = (char)iCh;
      yw__fix_consider(pstCtx, pstPk, acV, iN + 1, -5.0f);
    }
    if (dm_hrtime() >= u64DeadlineNs)
    {
      return;
    }
  }
  return;
}

int yw_fix_suggest(dm_io yw_fix_ctx_t *pstCtx, dm_in const char *pcRawCode,
                   dm_in const char *pcRimeTop1, dm_out yw_fix_result_st *pstOut)
{
  size_t uLen = 0u;
  int iN = 0;
  int iI = 0;
  bool_t bVowel = DM_FALSE;
  bool_t bClean = DM_FALSE;
  bool_t bTyping = DM_FALSE;
  float fRawScore = YW__FIX_NEG;
  uint64 u64Deadline = 0u;
  yw_fix_pick_st stPk;

  if ((NULL == pstCtx) || (NULL == pcRawCode) || (NULL == pstOut))
  {
    return DM_INVALID;
  }
  memset(pstOut, 0, sizeof(*pstOut));

  uLen = strlen(pcRawCode);
  if ((uLen < 3u) || (uLen > YW_FIX_BYPASS_LEN))
  {
    return DM_SUCCESS;
  }
  iN = (int)uLen;
  for (iI = 0; iI < iN; iI++)
  {
    char cCh = pcRawCode[iI];
    if ((cCh < 'a') || (cCh > 'z'))
    {
      return DM_SUCCESS;
    }
    if (NULL != strchr("aeiouv", cCh))
    {
      bVowel = DM_TRUE;
    }
  }
  if (DM_FALSE == bVowel)
  {
    return DM_SUCCESS;
  }

  bClean = yw__fix_segmentable(pstCtx, pcRawCode, iN);
  if ((DM_TRUE == bClean) && (iN < 4))
  {
    return DM_SUCCESS;
  }
  bTyping = ((DM_FALSE == bClean) && (DM_TRUE == yw__fix_in_progress(pstCtx, pcRawCode, iN)))
                ? DM_TRUE
                : DM_FALSE;
  fRawScore = yw__fix_score_as_typed(pstCtx, pcRawCode, iN);

  memset(&stPk, 0, sizeof(stPk));
  stPk.fBest = YW__FIX_NEG;
  u64Deadline = dm_hrtime() + YW__FIX_BUDGET_NS;
  yw__fix_search_edits(pstCtx, pcRawCode, iN, bTyping, u64Deadline, &stPk);

  if ((stPk.fBest < (YW__FIX_NEG / 2.0f)) || (stPk.fBest <= (fRawScore + 1.0f)))
  {
    return DM_SUCCESS;
  }

  yw__fix_best_text(pstCtx, stPk.acText, pstOut->acText, sizeof(pstOut->acText));
  if ((NULL != pcRimeTop1) && ('\0' != pcRimeTop1[0]) && (0 == strcmp(pcRimeTop1, pstOut->acText)))
  {
    pstOut->acText[0] = '\0';
    return DM_SUCCESS;
  }

  pstOut->bFound = DM_TRUE;
  memcpy(pstOut->acFixedPinyin, stPk.acText, strlen(stPk.acText) + 1u);
  pstOut->i32Score = (int32)(stPk.fBest * 100.0f);
  return DM_SUCCESS;
}
