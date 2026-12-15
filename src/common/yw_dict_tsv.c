/**
 ******************************************************************************
 * @file    yw_dict_tsv.c
 * @brief   Rime 拼音词表 TSV 正文定位、条目解析与音节切分公共实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.dict.tsv"
#include "yw_dict_tsv.h"
#include <dm.h>
#include <dm/mem.h>

#include <stdlib.h> /* strtod */
#include <string.h> /* memchr / strchr / strlen / strncmp / strstr */

#define YW__DICT_TSV_INIT_CAP 70000

static bool_t yw__dict_tsv_valid_code(dm_in const char *pcCode, dm_in const char *pcEnd)
{
  const char *pcC = NULL;

  if ((pcEnd <= pcCode) || (' ' == *pcCode) || (' ' == pcEnd[-1]))
  {
    return DM_FALSE;
  }
  for (pcC = pcCode; pcC < pcEnd; pcC++)
  {
    bool_t bLower = ((*pcC >= 'a') && (*pcC <= 'z')) ? DM_TRUE : DM_FALSE;
    bool_t bSp = ((' ' == *pcC) && (' ' != pcC[1])) ? DM_TRUE : DM_FALSE;
    if ((DM_FALSE == bLower) && (DM_FALSE == bSp))
    {
      return DM_FALSE;
    }
  }
  return DM_TRUE;
}

char *yw_dict_tsv_find_body(dm_io char *pcRaw)
{
  char *pcBody = NULL;

  if (NULL == pcRaw)
  {
    return NULL;
  }
  pcBody = strstr(pcRaw, "\n...\n");
  if (NULL != pcBody)
  {
    return pcBody + 5;
  }
  pcBody = strstr(pcRaw, "\r\n...\r\n");
  if (NULL != pcBody)
  {
    return pcBody + 7;
  }
  return NULL;
}

int yw_dict_tsv_parse_entries(dm_io char *pcBody, dm_in int iMemTag,
                              dm_out yw_dict_tsv_entry_st **ppstEntries, dm_out int *piCount,
                              dm_out double *pdTotal)
{
  int iCap = YW__DICT_TSV_INIT_CAP;
  int iCnt = 0;
  double dSum = 0.0;
  char *pcP = pcBody;
  yw_dict_tsv_entry_st *pstArr = NULL;

  if ((NULL == pcBody) || (NULL == ppstEntries) || (NULL == piCount) || (NULL == pdTotal))
  {
    return DM_INVALID;
  }
  *ppstEntries = NULL;
  *piCount = 0;
  *pdTotal = 0.0;

  pstArr = (yw_dict_tsv_entry_st *)dm_malloc_tag((size_t)iCap * sizeof(yw_dict_tsv_entry_st),
                                                 iMemTag);
  if (NULL == pstArr)
  {
    return DM_ALLOC;
  }
  while ('\0' != *pcP)
  {
    char *pcEol = strchr(pcP, '\n');
    char *pcT1 = NULL;
    char *pcCode = NULL;
    char *pcT2 = NULL;
    char *pcEnd = NULL;
    double dW = 0.0;

    if (NULL == pcEol)
    {
      break;
    }
    if ((pcEol > pcP) && ('\r' == pcEol[-1]))
    {
      pcEol[-1] = '\0';
    }
    pcT1 = (char *)memchr(pcP, '\t', (size_t)(pcEol - pcP));
    if ((NULL == pcT1) || ('#' == *pcP))
    {
      pcP = pcEol + 1;
      continue;
    }
    pcCode = pcT1 + 1;
    pcT2 = (char *)memchr(pcCode, '\t', (size_t)(pcEol - pcCode));
    pcEnd = (NULL != pcT2) ? pcT2 : pcEol;
    dW = (NULL != pcT2) ? strtod(pcT2 + 1, NULL) : 0.0;
    if (DM_FALSE == yw__dict_tsv_valid_code(pcCode, pcEnd))
    {
      pcP = pcEol + 1;
      continue;
    }
    if (iCnt == iCap)
    {
      yw_dict_tsv_entry_st *pstGrow = NULL;
      iCap *= 2;
      pstGrow = (yw_dict_tsv_entry_st *)dm_realloc_tag(
          pstArr, (size_t)iCap * sizeof(yw_dict_tsv_entry_st));
      if (NULL == pstGrow)
      {
        dm_free_tag(pstArr);
        return DM_ALLOC;
      }
      pstArr = pstGrow;
    }
    *pcEnd = '\0';
    pstArr[iCnt].pcCode = pcCode;
    pstArr[iCnt].iLen = (int)(pcEnd - pcCode);
    pstArr[iCnt].dWeight = dW + 1.0;
    pstArr[iCnt].pcText = pcP;
    pstArr[iCnt].iTextLen = (int)(pcT1 - pcP);
    iCnt++;
    dSum += dW + 1.0;
    pcP = pcEol + 1;
  }
  *ppstEntries = pstArr;
  *piCount = iCnt;
  *pdTotal = dSum;
  return DM_SUCCESS;
}

bool_t yw_dict_tsv_split_syls(dm_in char *pcCode, dm_out char *apcSyl[8], dm_out int aiLen[8],
                              dm_out int *piCount)
{
  char *pcS = pcCode;
  int iK = 0;

  if ((NULL == pcCode) || (NULL == apcSyl) || (NULL == aiLen) || (NULL == piCount))
  {
    return DM_FALSE;
  }
  while ('\0' != *pcS)
  {
    char *pcE = strchr(pcS, ' ');
    int iL = (NULL != pcE) ? (int)(pcE - pcS) : (int)strlen(pcS);

    if ((iL > 6) || ((1 == iL) && (('m' == *pcS) || ('n' == *pcS))) ||
        ((2 == iL) && ((0 == strncmp(pcS, "hm", 2u)) || (0 == strncmp(pcS, "ng", 2u)))))
    {
      return DM_FALSE;
    }
    if (iK < 8)
    {
      apcSyl[iK] = pcS;
      aiLen[iK] = iL;
    }
    iK++;
    pcS += iL;
    if (' ' == *pcS)
    {
      pcS++;
    }
  }
  *piCount = iK;
  return (iK > 0) ? DM_TRUE : DM_FALSE;
}
