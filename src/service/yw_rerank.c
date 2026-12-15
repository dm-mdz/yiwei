/**
 ******************************************************************************
 * @file    yw_rerank.c
 * @brief   无全局态词频整句重排实现（Viterbi DP、SLUB 托管、仅小词库启用）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.rerank"
#include "yw_rerank.h"
#include "yw_cfg.h"
#include "../common/yw_dict_tsv.h"
#include <dm.h>
#include <dm/fs_util.h>
#include <dm/log.h>
#include <dm/mem.h>

#include <math.h>   /* log */
#include <string.h> /* memcpy / memset / strcmp / strlen / strncmp */

#define YW__RR_NEG (-1e30f)
#define YW__RR_SLAB_SIZE ((size_t)512u * 1024u)

typedef struct yw_rr_slot
{
  const char *pcKey;
  float fVal;
} yw_rr_slot_st;

typedef struct yw_rr_map
{
  yw_rr_slot_st *pstSlots;
  uint32 u32Mask;
  uint32 u32Count;
} yw_rr_map_st;

typedef struct yw_rr_slab
{
  struct yw_rr_slab *pstNext;
  size_t uCap;
  size_t uUsed;
  char acData[1];
} yw_rr_slab_st;

typedef struct yw_rr_step
{
  float fV;
  int iPrev;
  int iNSyl;
  char acKey[40];
} yw_rr_step_st;

struct yw_rerank_ctx
{
  yw_rr_slab_st *pstSlabs;
  yw_rr_map_st stWords;
  yw_rr_map_st stSyls;
  yw_rr_map_st stTexts;
  const char **ppcTextArr;
  int iTextCount;
};

static uint32 yw__rr_hash(dm_in const char *pcStr, dm_in int iLen)
{
  uint32 u32H = 2166136261u;
  int iI = 0;

  for (iI = 0; iI < iLen; iI++)
  {
    u32H ^= (uint8)pcStr[iI];
    u32H *= 16777619u;
  }
  return u32H;
}

static int yw__rr_map_init(dm_out yw_rr_map_st *pstMap, dm_in uint32 u32Cap)
{
  pstMap->pstSlots =
      (yw_rr_slot_st *)dm_calloc_tag(u32Cap, sizeof(yw_rr_slot_st), YW_MEM_TAG_RERANK);
  if (NULL == pstMap->pstSlots)
  {
    return DM_ALLOC;
  }
  pstMap->u32Mask = u32Cap - 1u;
  pstMap->u32Count = 0u;
  return DM_SUCCESS;
}

static yw_rr_slot_st *yw__rr_map_find(dm_in const yw_rr_map_st *pstMap, dm_in const char *pcKey,
                                      dm_in int iLen)
{
  uint32 u32Idx = yw__rr_hash(pcKey, iLen) & pstMap->u32Mask;
  uint32 u32Step = 0u;

  for (u32Step = 0u; u32Step <= pstMap->u32Mask; u32Step++)
  {
    yw_rr_slot_st *pstE = &pstMap->pstSlots[u32Idx];
    if ((NULL == pstE->pcKey) ||
        ((0 == strncmp(pstE->pcKey, pcKey, (size_t)iLen)) && ('\0' == pstE->pcKey[iLen])))
    {
      return pstE;
    }
    u32Idx = (u32Idx + 1u) & pstMap->u32Mask;
  }
  return NULL;
}

static int yw__rr_map_grow(dm_io yw_rr_map_st *pstMap)
{
  yw_rr_map_st stBig;
  uint32 u32Idx = 0u;

  if (DM_SUCCESS != yw__rr_map_init(&stBig, (pstMap->u32Mask + 1u) * 2u))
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
    *yw__rr_map_find(&stBig, pcK, (int)strlen(pcK)) = pstMap->pstSlots[u32Idx];
  }
  stBig.u32Count = pstMap->u32Count;
  dm_free_tag(pstMap->pstSlots);
  *pstMap = stBig;
  return DM_SUCCESS;
}

static const char *yw__rr_arena_dup(dm_io yw_rerank_ctx_t *pstCtx, dm_in const char *pcS,
                                    dm_in int iLen)
{
  size_t uNeed = (size_t)iLen + 1u;
  yw_rr_slab_st *pstSlab = pstCtx->pstSlabs;
  char *pcDst = NULL;

  if ((NULL == pstSlab) || ((pstSlab->uCap - pstSlab->uUsed) < uNeed))
  {
    size_t uCap = (uNeed > YW__RR_SLAB_SIZE) ? uNeed : YW__RR_SLAB_SIZE;
    pstSlab = (yw_rr_slab_st *)dm_malloc_tag(sizeof(yw_rr_slab_st) + uCap, YW_MEM_TAG_RERANK);
    if (NULL == pstSlab)
    {
      return NULL;
    }
    pstSlab->pstNext = pstCtx->pstSlabs;
    pstSlab->uCap = uCap;
    pstSlab->uUsed = 0u;
    pstCtx->pstSlabs = pstSlab;
  }
  pcDst = pstSlab->acData + pstSlab->uUsed;
  if (iLen > 0)
  {
    memcpy(pcDst, pcS, (size_t)iLen);
  }
  pcDst[iLen] = '\0';
  pstSlab->uUsed += uNeed;
  return pcDst;
}

static int yw__rr_map_put_max(dm_io yw_rerank_ctx_t *pstCtx, dm_io yw_rr_map_st *pstMap,
                              dm_in const char *pcKey, dm_in int iLen, dm_in float fVal)
{
  yw_rr_slot_st *pstE = yw__rr_map_find(pstMap, pcKey, iLen);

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
  pstE->pcKey = yw__rr_arena_dup(pstCtx, pcKey, iLen);
  if (NULL == pstE->pcKey)
  {
    return DM_ALLOC;
  }
  pstE->fVal = fVal;
  pstMap->u32Count++;
  if ((pstMap->u32Count * 10u) > ((pstMap->u32Mask + 1u) * 6u))
  {
    return yw__rr_map_grow(pstMap);
  }
  return DM_SUCCESS;
}

static int yw__rr_index_entry(dm_io yw_rerank_ctx_t *pstCtx, dm_in const yw_dict_tsv_entry_st *pstE,
                              dm_in double dTotal)
{
  char *apcSyl[8];
  int aiLen[8];
  int iK = 0;
  float fLogP = 0.0f;
  yw_rr_slot_st *pstHad = NULL;
  int iA = 0;

  if (DM_FALSE == yw_dict_tsv_split_syls(pstE->pcCode, apcSyl, aiLen, &iK))
  {
    return DM_SUCCESS;
  }

  fLogP = (float)log(pstE->dWeight / dTotal);
  pstHad = yw__rr_map_find(&pstCtx->stWords, pstE->pcCode, pstE->iLen);
  if ((NULL == pstHad->pcKey) || (fLogP > pstHad->fVal))
  {
    const char *pcTxt = yw__rr_arena_dup(pstCtx, pstE->pcText, pstE->iTextLen);
    yw_rr_slot_st *pstT = NULL;
    if (NULL == pcTxt)
    {
      return DM_ALLOC;
    }
    pstCtx->ppcTextArr[pstCtx->iTextCount] = pcTxt;
    pstT = yw__rr_map_find(&pstCtx->stTexts, pstE->pcCode, pstE->iLen);
    if (NULL != pstT->pcKey)
    {
      pstT->fVal = (float)pstCtx->iTextCount;
    }
    else if (DM_SUCCESS != yw__rr_map_put_max(pstCtx, &pstCtx->stTexts, pstE->pcCode, pstE->iLen,
                                              (float)pstCtx->iTextCount))
    {
      return DM_ALLOC;
    }
    pstCtx->iTextCount++;
  }
  if (DM_SUCCESS != yw__rr_map_put_max(pstCtx, &pstCtx->stWords, pstE->pcCode, pstE->iLen, fLogP))
  {
    return DM_ALLOC;
  }
  for (iA = 0; (iA < iK) && (iA < 8); iA++)
  {
    yw_rr_slot_st *pstSyl = yw__rr_map_find(&pstCtx->stSyls, apcSyl[iA], aiLen[iA]);
    if ((NULL != pstSyl) && (NULL == pstSyl->pcKey))
    {
      int iRc = yw__rr_map_put_max(pstCtx, &pstCtx->stSyls, apcSyl[iA], aiLen[iA], 0.0f);
      if (DM_SUCCESS != iRc)
      {
        return iRc;
      }
    }
  }
  return DM_SUCCESS;
}

int yw_rerank_create(dm_in const char *pcFreqDictPath, dm_out yw_rerank_ctx_t **ppstOut)
{
  yw_rerank_ctx_t *pstCtx = NULL;
  char *pcRaw = NULL;
  size_t uRawLen = 0u;
  char *pcBody = NULL;
  yw_dict_tsv_entry_st *pstEntries = NULL;
  int iCount = 0;
  double dTotal = 0.0;
  int iI = 0;
  int iRc = DM_SUCCESS;

  if ((NULL == pcFreqDictPath) || ('\0' == pcFreqDictPath[0]) || (NULL == ppstOut))
  {
    return DM_INVALID;
  }
  *ppstOut = NULL;

  iRc = dm_fs_read_file(pcFreqDictPath, (size_t)32u * 1024u * 1024u, &pcRaw, &uRawLen);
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

  pstCtx = (yw_rerank_ctx_t *)dm_calloc_tag(1u, sizeof(yw_rerank_ctx_t), YW_MEM_TAG_RERANK);
  if (NULL == pstCtx)
  {
    dm_free(pcRaw);
    return DM_ALLOC;
  }
  iRc = yw_dict_tsv_parse_entries(pcBody, YW_MEM_TAG_RERANK, &pstEntries, &iCount, &dTotal);
  if (DM_SUCCESS != iRc)
  {
    dm_free(pcRaw);
    yw_rerank_destroy(pstCtx);
    return iRc;
  }

  if ((DM_SUCCESS != yw__rr_map_init(&pstCtx->stWords, 1u << 17u)) ||
      (DM_SUCCESS != yw__rr_map_init(&pstCtx->stSyls, 2048u)) ||
      (DM_SUCCESS != yw__rr_map_init(&pstCtx->stTexts, 1u << 17u)))
  {
    dm_free_tag(pstEntries);
    dm_free(pcRaw);
    yw_rerank_destroy(pstCtx);
    return DM_ALLOC;
  }
  pstCtx->ppcTextArr =
      (const char **)dm_calloc_tag((size_t)iCount + 1u, sizeof(const char *), YW_MEM_TAG_RERANK);
  if (NULL == pstCtx->ppcTextArr)
  {
    dm_free_tag(pstEntries);
    dm_free(pcRaw);
    yw_rerank_destroy(pstCtx);
    return DM_ALLOC;
  }
  for (iI = 0; iI < iCount; iI++)
  {
    if (DM_SUCCESS != yw__rr_index_entry(pstCtx, &pstEntries[iI], dTotal))
    {
      dm_free_tag(pstEntries);
      dm_free(pcRaw);
      yw_rerank_destroy(pstCtx);
      return DM_ALLOC;
    }
  }
  dm_free_tag(pstEntries);
  dm_free(pcRaw);

  if (0u == pstCtx->stSyls.u32Count)
  {
    yw_rerank_destroy(pstCtx);
    return DM_INVALID;
  }
  *ppstOut = pstCtx;
  return DM_SUCCESS;
}

void yw_rerank_destroy(dm_io yw_rerank_ctx_t *pstCtx)
{
  yw_rr_slab_st *pstCur = NULL;

  if (NULL == pstCtx)
  {
    return;
  }
  if (NULL != pstCtx->stWords.pstSlots)
  {
    dm_free_tag(pstCtx->stWords.pstSlots);
  }
  if (NULL != pstCtx->stSyls.pstSlots)
  {
    dm_free_tag(pstCtx->stSyls.pstSlots);
  }
  if (NULL != pstCtx->stTexts.pstSlots)
  {
    dm_free_tag(pstCtx->stTexts.pstSlots);
  }
  if (NULL != pstCtx->ppcTextArr)
  {
    dm_free_tag((void *)pstCtx->ppcTextArr);
  }
  pstCur = pstCtx->pstSlabs;
  while (NULL != pstCur)
  {
    yw_rr_slab_st *pstNext = pstCur->pstNext;
    dm_free_tag(pstCur);
    pstCur = pstNext;
  }
  dm_free_tag(pstCtx);
  return;
}

static void yw__rr_walk(dm_in const yw_rerank_ctx_t *pstCtx, dm_in const char *pcS, dm_in int iN,
                        dm_in int iStart, dm_in int iPos, dm_in int iK, dm_io char *pcKey,
                        dm_in int iKLen, dm_io yw_rr_step_st *pstSt)
{
  int iL = 1;

  for (iL = 1; (iL <= 6) && ((iPos + iL) <= iN); iL++)
  {
    int iKl = iKLen;
    yw_rr_slot_st *pstW = NULL;
    yw_rr_slot_st *pstSyl = yw__rr_map_find(&pstCtx->stSyls, pcS + iPos, iL);
    if ((NULL == pstSyl) || (NULL == pstSyl->pcKey))
    {
      continue;
    }
    if (iK > 0)
    {
      pcKey[iKl++] = ' ';
    }
    memcpy(pcKey + iKl, pcS + iPos, (size_t)iL);
    iKl += iL;
    pstW = yw__rr_map_find(&pstCtx->stWords, pcKey, iKl);
    if ((NULL != pstW) && (NULL != pstW->pcKey) &&
        ((pstSt[iStart].fV + pstW->fVal) > pstSt[iPos + iL].fV) &&
        (iKl < (int)sizeof(pstSt[0].acKey)))
    {
      pstSt[iPos + iL].fV = pstSt[iStart].fV + pstW->fVal;
      pstSt[iPos + iL].iPrev = iStart;
      pstSt[iPos + iL].iNSyl = pstSt[iStart].iNSyl + iK + 1;
      memcpy(pstSt[iPos + iL].acKey, pcKey, (size_t)iKl);
      pstSt[iPos + iL].acKey[iKl] = '\0';
    }
    if ((iK + 1) < 4)
    {
      yw__rr_walk(pstCtx, pcS, iN, iStart, iPos + iL, iK + 1, pcKey, iKl, pstSt);
    }
  }
  return;
}

int yw_rerank_build(dm_io yw_rerank_ctx_t *pstCtx, dm_in const char *pcRawCode,
                    dm_in const yw_rime_snap_st *pstRimeSnap, dm_out yw_rerank_result_st *pstOut)
{
  yw_rr_step_st astSt[YW_RERANK_BYPASS_LEN + 2u];
  const char *apcParts[YW_RERANK_BYPASS_LEN + 2u];
  const char *apcPys[YW_RERANK_BYPASS_LEN + 2u];
  char acKey[48];
  size_t uLen = 0u;
  int iN = 0;
  int iI = 0;
  int iNP = 0;
  size_t uUsed = 0u;
  size_t uPyUsed = 0u;

  if ((NULL == pstCtx) || (NULL == pcRawCode) || (NULL == pstOut))
  {
    return DM_INVALID;
  }
  memset(pstOut, 0, sizeof(*pstOut));

  uLen = strlen(pcRawCode);
  if ((uLen < 2u) || (uLen > YW_RERANK_BYPASS_LEN))
  {
    return DM_SUCCESS;
  }
  iN = (int)uLen;
  for (iI = 0; iI < iN; iI++)
  {
    if ((pcRawCode[iI] < 'a') || (pcRawCode[iI] > 'z'))
    {
      return DM_SUCCESS;
    }
  }

  for (iI = 0; iI <= iN; iI++)
  {
    astSt[iI].fV = YW__RR_NEG;
    astSt[iI].iPrev = -1;
    astSt[iI].iNSyl = 0;
    astSt[iI].acKey[0] = '\0';
  }
  astSt[0].fV = 0.0f;

  for (iI = 0; iI < iN; iI++)
  {
    if (astSt[iI].fV > (YW__RR_NEG / 2.0f))
    {
      yw__rr_walk(pstCtx, pcRawCode, iN, iI, iI, 0, acKey, 0, astSt);
    }
  }
  if ((astSt[iN].fV < (YW__RR_NEG / 2.0f)) || (astSt[iN].iNSyl < 3))
  {
    return DM_SUCCESS;
  }

  for (iI = iN; (iI > 0) && (iNP < (int)YW_RERANK_BYPASS_LEN); iI = astSt[iI].iPrev)
  {
    yw_rr_slot_st *pstT =
        yw__rr_map_find(&pstCtx->stTexts, astSt[iI].acKey, (int)strlen(astSt[iI].acKey));
    if ((NULL == pstT) || (NULL == pstT->pcKey))
    {
      return DM_SUCCESS;
    }
    apcParts[iNP] = pstCtx->ppcTextArr[(int)pstT->fVal];
    apcPys[iNP] = astSt[iI].acKey;
    iNP++;
  }
  for (iI = iNP - 1; iI >= 0; iI--)
  {
    size_t uPLen = strlen(apcParts[iI]);
    size_t uPyLen = strlen(apcPys[iI]);
    if ((uUsed + uPLen + 1u) > sizeof(pstOut->acSentence))
    {
      return DM_SUCCESS;
    }
    memcpy(pstOut->acSentence + uUsed, apcParts[iI], uPLen);
    uUsed += uPLen;
    pstOut->acSentence[uUsed] = '\0';

    if ((uPyUsed > 0u) && ((uPyUsed + 1u) < sizeof(pstOut->acPinyin)))
    {
      pstOut->acPinyin[uPyUsed++] = ' ';
    }
    if ((uPyUsed + uPyLen + 1u) <= sizeof(pstOut->acPinyin))
    {
      memcpy(pstOut->acPinyin + uPyUsed, apcPys[iI], uPyLen);
      uPyUsed += uPyLen;
      pstOut->acPinyin[uPyUsed] = '\0';
    }
  }

  if ((NULL != pstRimeSnap) && (pstRimeSnap->u8CandCount > 0u) &&
      (0 == strcmp(pstRimeSnap->astCands[0].acText, pstOut->acSentence)))
  {
    memset(pstOut, 0, sizeof(*pstOut));
    return DM_SUCCESS;
  }
  pstOut->bFound = DM_TRUE;
  pstOut->i32Score = (int32)(astSt[iN].fV * 100.0f);
  return DM_SUCCESS;
}
