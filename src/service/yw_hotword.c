/**
 ******************************************************************************
 * @file    yw_hotword.c
 * @brief   专名保护表单真相源实现（UTF-8 码点校验、去重、Top-200 合并与 0600 原子持久化）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.svc.hotword"
#include "yw_hotword.h"
#include "yw_cfg.h"
#include "../common/yw_yyjson_alc.h"
#include <dm.h>
#include <dm/fs_util.h>
#include <dm/log.h>
#include <dm/mem.h>
#include <yyjson.h>

#include <string.h> /* memcpy / memset / strcmp / strlen */

#define YW__HW_PATH_MAX 512u
#define YW__HW_FILE_MAX ((size_t)256u * 1024u)
#define YW__HW_FILE_MODE 0600
#define YW__HW_WORD_BUF_SZ (YW_HOTWORD_WORD_MAX_BYTES + 1u)

struct yw_hotword
{
  char acJsonPath[YW__HW_PATH_MAX];
  uint32 u32Version;
  uint32 u32ManualCnt;
  uint32 u32AutoCnt;
  char aacManual[YW_HOTWORD_MANUAL_MAX][YW__HW_WORD_BUF_SZ];
  char aacAuto[YW_HOTWORD_AUTO_MAX][YW__HW_WORD_BUF_SZ];
};

static int yw__hw_utf8_step(dm_in const uint8 *pu8S, dm_in size_t uLeft, dm_out size_t *puStep)
{
  uint8 u8B0 = pu8S[0];
  uint32 u32Cp = 0u;

  if (u8B0 < 0x80u)
  {
    if ((u8B0 < 0x20u) || (0x7Fu == u8B0))
    {
      return 0;
    }
    *puStep = 1u;
    return 1;
  }
  if ((u8B0 >= 0xC2u) && (u8B0 <= 0xDFu))
  {
    if ((uLeft < 2u) || (0x80u != (pu8S[1] & 0xC0u)))
    {
      return 0;
    }
    *puStep = 2u;
    return 1;
  }
  if ((u8B0 >= 0xE0u) && (u8B0 <= 0xEFu))
  {
    if ((uLeft < 3u) || (0x80u != (pu8S[1] & 0xC0u)) || (0x80u != (pu8S[2] & 0xC0u)))
    {
      return 0;
    }
    u32Cp = ((uint32)(u8B0 & 0x0Fu) << 12u) | ((uint32)(pu8S[1] & 0x3Fu) << 6u) |
            (uint32)(pu8S[2] & 0x3Fu);
    if ((u32Cp < 0x0800u) || ((u32Cp >= 0xD800u) && (u32Cp <= 0xDFFFu)))
    {
      return 0;
    }
    *puStep = 3u;
    return 1;
  }
  if ((u8B0 >= 0xF0u) && (u8B0 <= 0xF4u))
  {
    if ((uLeft < 4u) || (0x80u != (pu8S[1] & 0xC0u)) || (0x80u != (pu8S[2] & 0xC0u)) ||
        (0x80u != (pu8S[3] & 0xC0u)))
    {
      return 0;
    }
    u32Cp = ((uint32)(u8B0 & 0x07u) << 18u) | ((uint32)(pu8S[1] & 0x3Fu) << 12u) |
            ((uint32)(pu8S[2] & 0x3Fu) << 6u) | (uint32)(pu8S[3] & 0x3Fu);
    if ((u32Cp < 0x10000u) || (u32Cp > 0x10FFFFu))
    {
      return 0;
    }
    *puStep = 4u;
    return 1;
  }
  return 0;
}

static int yw__hw_validate_word(dm_in const char *pcWord)
{
  size_t uLen = 0u;
  size_t uPos = 0u;
  uint32 u32Chars = 0u;
  int iHasVisible = 0;

  if ((NULL == pcWord) || ('\0' == pcWord[0]))
  {
    return YW_ERR_HOTWORD_LIMIT;
  }
  uLen = strlen(pcWord);
  if (uLen > YW_HOTWORD_WORD_MAX_BYTES)
  {
    return YW_ERR_HOTWORD_LIMIT;
  }
  while (uPos < uLen)
  {
    size_t uStep = 0u;
    if (!yw__hw_utf8_step((const uint8 *)(pcWord + uPos), uLen - uPos, &uStep))
    {
      return YW_ERR_HOTWORD_LIMIT;
    }
    if (' ' != pcWord[uPos])
    {
      iHasVisible = 1;
    }
    uPos += uStep;
    u32Chars++;
    if (u32Chars > YW_HOTWORD_WORD_MAX_CHARS)
    {
      return YW_ERR_HOTWORD_LIMIT;
    }
  }
  return (0 != iHasVisible) ? DM_SUCCESS : YW_ERR_HOTWORD_LIMIT;
}

static int yw__hw_find_manual(dm_in const yw_hotword_t *pstHw, dm_in const char *pcWord)
{
  uint32 u32I = 0u;

  for (u32I = 0u; u32I < pstHw->u32ManualCnt; u32I++)
  {
    if (0 == strcmp(pstHw->aacManual[u32I], pcWord))
    {
      return (int)u32I;
    }
  }
  return -1;
}

static int yw__hw_find_auto(dm_in const yw_hotword_t *pstHw, dm_in const char *pcWord)
{
  uint32 u32I = 0u;

  for (u32I = 0u; u32I < pstHw->u32AutoCnt; u32I++)
  {
    if (0 == strcmp(pstHw->aacAuto[u32I], pcWord))
    {
      return (int)u32I;
    }
  }
  return -1;
}

static int yw__hw_save(dm_in const yw_hotword_t *pstHw)
{
  yyjson_alc stAlc;
  yyjson_mut_doc *pstDoc = NULL;
  yyjson_mut_val *pstRoot = NULL;
  yyjson_mut_val *pstArr = NULL;
  char *pcJson = NULL;
  size_t uJsonLen = 0u;
  uint32 u32I = 0u;
  int iRc = DM_SUCCESS;

  yw_yyjson_alc_init(&stAlc, YW_MEM_TAG_HOTWORD);
  pstDoc = yyjson_mut_doc_new(&stAlc);
  if (NULL == pstDoc)
  {
    return DM_ALLOC;
  }
  pstRoot = yyjson_mut_obj(pstDoc);
  pstArr = yyjson_mut_arr(pstDoc);
  if ((NULL == pstRoot) || (NULL == pstArr))
  {
    yyjson_mut_doc_free(pstDoc);
    return DM_ALLOC;
  }
  yyjson_mut_doc_set_root(pstDoc, pstRoot);
  (void)yyjson_mut_obj_add_uint(pstDoc, pstRoot, "version", pstHw->u32Version);
  for (u32I = 0u; u32I < pstHw->u32ManualCnt; u32I++)
  {
    (void)yyjson_mut_arr_add_str(pstDoc, pstArr, pstHw->aacManual[u32I]);
  }
  (void)yyjson_mut_obj_add_val(pstDoc, pstRoot, "manual", pstArr);

  pcJson = yyjson_mut_write_opts(pstDoc, YYJSON_WRITE_PRETTY, &stAlc, &uJsonLen, NULL);
  yyjson_mut_doc_free(pstDoc);
  if (NULL == pcJson)
  {
    return DM_ALLOC;
  }
  iRc = dm_fs_write_atomic(pstHw->acJsonPath, pcJson, uJsonLen, YW__HW_FILE_MODE);
  dm_free_tag(pcJson);
  return iRc;
}

static void yw__hw_load_disk(dm_io yw_hotword_t *pstHw)
{
  char *pcRaw = NULL;
  size_t uLen = 0u;
  yyjson_alc stAlc;
  yyjson_doc *pstDoc = NULL;
  yyjson_val *pstRoot = NULL;
  yyjson_val *pstVer = NULL;
  yyjson_val *pstArr = NULL;
  size_t uIdx = 0u;
  size_t uMax = 0u;
  yyjson_val *pstItem = NULL;
  int iRc = DM_SUCCESS;

  iRc = dm_fs_read_file(pstHw->acJsonPath, YW__HW_FILE_MAX, &pcRaw, &uLen);
  if (DM_NOT_FOUND == iRc)
  {
    return;
  }
  if (DM_SUCCESS != iRc)
  {
    DM_LOG_WARN("hotword read failed (%d), falling back to empty table", iRc);
    return;
  }

  yw_yyjson_alc_init(&stAlc, YW_MEM_TAG_HOTWORD);
  pstDoc = yyjson_read_opts(pcRaw, uLen, 0u, &stAlc, NULL);
  dm_free(pcRaw);
  if (NULL == pstDoc)
  {
    DM_LOG_WARN("hotword json corrupt, falling back to empty table");
    return;
  }

  pstRoot = yyjson_doc_get_root(pstDoc);
  if ((NULL == pstRoot) || (!yyjson_is_obj(pstRoot)))
  {
    DM_LOG_WARN("hotword json root invalid, falling back to empty table");
    yyjson_doc_free(pstDoc);
    return;
  }
  pstVer = yyjson_obj_get(pstRoot, "version");
  if ((NULL != pstVer) && yyjson_is_uint(pstVer) && (yyjson_get_uint(pstVer) > 0u))
  {
    pstHw->u32Version = (uint32)yyjson_get_uint(pstVer);
  }
  pstArr = yyjson_obj_get(pstRoot, "manual");
  if ((NULL != pstArr) && yyjson_is_arr(pstArr))
  {
    yyjson_arr_foreach(pstArr, uIdx, uMax, pstItem)
    {
      const char *pcWord = NULL;
      size_t uWordLen = 0u;
      if (pstHw->u32ManualCnt >= YW_HOTWORD_MANUAL_MAX)
      {
        break;
      }
      if (!yyjson_is_str(pstItem))
      {
        continue;
      }
      pcWord = yyjson_get_str(pstItem);
      if ((DM_SUCCESS != yw__hw_validate_word(pcWord)) || (yw__hw_find_manual(pstHw, pcWord) >= 0))
      {
        continue;
      }
      uWordLen = strlen(pcWord);
      memcpy(pstHw->aacManual[pstHw->u32ManualCnt], pcWord, uWordLen + 1u);
      pstHw->u32ManualCnt++;
    }
  }
  yyjson_doc_free(pstDoc);
  return;
}

int yw_hotword_create(dm_in const char *pcJsonPath, dm_out yw_hotword_t **ppstOut)
{
  yw_hotword_t *pstHw = NULL;
  size_t uPathLen = 0u;

  if ((NULL == pcJsonPath) || ('\0' == pcJsonPath[0]) || (NULL == ppstOut))
  {
    return DM_INVALID;
  }
  *ppstOut = NULL;
  uPathLen = strlen(pcJsonPath);
  if (uPathLen >= YW__HW_PATH_MAX)
  {
    return DM_RANGE;
  }
  pstHw = (yw_hotword_t *)dm_calloc_tag(1u, sizeof(*pstHw), YW_MEM_TAG_HOTWORD);
  if (NULL == pstHw)
  {
    return DM_ALLOC;
  }
  memcpy(pstHw->acJsonPath, pcJsonPath, uPathLen + 1u);
  pstHw->u32Version = 1u;
  yw__hw_load_disk(pstHw);
  *ppstOut = pstHw;
  return DM_SUCCESS;
}

void yw_hotword_destroy(dm_io yw_hotword_t *pstHw)
{
  if (NULL == pstHw)
  {
    return;
  }
  dm_free_tag(pstHw);
  return;
}

int yw_hotword_upsert(dm_io yw_hotword_t *pstHw, dm_in const char *pcWord,
                      dm_out uint32 *pu32VerOut)
{
  size_t uWordLen = 0u;
  int iRc = DM_SUCCESS;

  if (NULL == pstHw)
  {
    return DM_INVALID;
  }
  iRc = yw__hw_validate_word(pcWord);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  if (yw__hw_find_manual(pstHw, pcWord) >= 0)
  {
    if (NULL != pu32VerOut)
    {
      *pu32VerOut = pstHw->u32Version;
    }
    return DM_SUCCESS;
  }
  if (pstHw->u32ManualCnt >= YW_HOTWORD_MANUAL_MAX)
  {
    return YW_ERR_HOTWORD_LIMIT;
  }
  uWordLen = strlen(pcWord);
  memcpy(pstHw->aacManual[pstHw->u32ManualCnt], pcWord, uWordLen + 1u);
  pstHw->u32ManualCnt++;
  pstHw->u32Version++;

  iRc = yw__hw_save(pstHw);
  if (DM_SUCCESS != iRc)
  {
    pstHw->u32ManualCnt--;
    pstHw->aacManual[pstHw->u32ManualCnt][0] = '\0';
    pstHw->u32Version--;
    return iRc;
  }
  if (NULL != pu32VerOut)
  {
    *pu32VerOut = pstHw->u32Version;
  }
  return DM_SUCCESS;
}

int yw_hotword_delete(dm_io yw_hotword_t *pstHw, dm_in const char *pcWord,
                      dm_out uint32 *pu32VerOut)
{
  int iFound = -1;
  uint32 u32Idx = 0u;
  char acBackup[YW__HW_WORD_BUF_SZ];
  int iRc = DM_SUCCESS;

  if ((NULL == pstHw) || (NULL == pcWord) || ('\0' == pcWord[0]))
  {
    return DM_INVALID;
  }
  iFound = yw__hw_find_manual(pstHw, pcWord);
  if (iFound < 0)
  {
    return DM_NOT_FOUND;
  }
  u32Idx = (uint32)iFound;
  memcpy(acBackup, pstHw->aacManual[u32Idx], sizeof(acBackup));
  if ((u32Idx + 1u) < pstHw->u32ManualCnt)
  {
    memmove(pstHw->aacManual[u32Idx], pstHw->aacManual[u32Idx + 1u],
            (size_t)(pstHw->u32ManualCnt - u32Idx - 1u) * sizeof(pstHw->aacManual[0]));
  }
  pstHw->u32ManualCnt--;
  pstHw->aacManual[pstHw->u32ManualCnt][0] = '\0';
  pstHw->u32Version++;

  iRc = yw__hw_save(pstHw);
  if (DM_SUCCESS != iRc)
  {
    if (u32Idx < pstHw->u32ManualCnt)
    {
      memmove(pstHw->aacManual[u32Idx + 1u], pstHw->aacManual[u32Idx],
              (size_t)(pstHw->u32ManualCnt - u32Idx) * sizeof(pstHw->aacManual[0]));
    }
    memcpy(pstHw->aacManual[u32Idx], acBackup, sizeof(acBackup));
    pstHw->u32ManualCnt++;
    pstHw->u32Version--;
    return iRc;
  }
  if (NULL != pu32VerOut)
  {
    *pu32VerOut = pstHw->u32Version;
  }
  return DM_SUCCESS;
}

int yw_hotword_sync_auto_top(dm_io yw_hotword_t *pstHw, dm_in const char (*paacWords)[64],
                             dm_in uint32 u32Count)
{
  uint32 u32I = 0u;

  if ((NULL == pstHw) || ((u32Count > 0u) && (NULL == paacWords)))
  {
    return DM_INVALID;
  }
  pstHw->u32AutoCnt = 0u;
  for (u32I = 0u; (u32I < u32Count) && (pstHw->u32AutoCnt < YW_HOTWORD_AUTO_MAX); u32I++)
  {
    char acTmp[65];
    size_t uLen = 0u;

    memcpy(acTmp, paacWords[u32I], 64u);
    acTmp[64] = '\0';
    if (DM_SUCCESS != yw__hw_validate_word(acTmp))
    {
      continue;
    }
    if (yw__hw_find_auto(pstHw, acTmp) >= 0)
    {
      continue;
    }
    uLen = strlen(acTmp);
    memcpy(pstHw->aacAuto[pstHw->u32AutoCnt], acTmp, uLen + 1u);
    pstHw->u32AutoCnt++;
  }
  return DM_SUCCESS;
}

static void yw__hw_append_token(dm_io char *pcBuf, dm_in size_t uCap, dm_io size_t *puOff,
                                dm_in const char *pcWord)
{
  size_t uWordLen = strlen(pcWord);
  size_t uSepLen = (*puOff > 0u) ? 2u : 0u;
  size_t uNeed = uSepLen + uWordLen;

  if ((*puOff >= uCap) || (uNeed >= (uCap - *puOff)))
  {
    return;
  }
  if (uSepLen > 0u)
  {
    pcBuf[*puOff] = ',';
    pcBuf[*puOff + 1u] = ' ';
    *puOff += 2u;
  }
  memcpy(pcBuf + *puOff, pcWord, uWordLen);
  *puOff += uWordLen;
  pcBuf[*puOff] = '\0';
  return;
}

int yw_hotword_format_prompt_list(dm_in const yw_hotword_t *pstHw, dm_out char *pcBuf,
                                  dm_in size_t uCap, dm_out uint32 *pu32VerOut)
{
  size_t uOff = 0u;
  uint32 u32I = 0u;

  if ((NULL == pstHw) || (NULL == pcBuf) || (0u == uCap))
  {
    return DM_INVALID;
  }
  pcBuf[0] = '\0';
  for (u32I = 0u; u32I < pstHw->u32ManualCnt; u32I++)
  {
    yw__hw_append_token(pcBuf, uCap, &uOff, pstHw->aacManual[u32I]);
  }
  for (u32I = 0u; u32I < pstHw->u32AutoCnt; u32I++)
  {
    if (yw__hw_find_manual(pstHw, pstHw->aacAuto[u32I]) >= 0)
    {
      continue;
    }
    yw__hw_append_token(pcBuf, uCap, &uOff, pstHw->aacAuto[u32I]);
  }
  if (NULL != pu32VerOut)
  {
    *pu32VerOut = pstHw->u32Version;
  }
  return DM_SUCCESS;
}

uint32 yw_hotword_manual_count(dm_in const yw_hotword_t *pstHw)
{
  return (NULL != pstHw) ? pstHw->u32ManualCnt : 0u;
}

uint32 yw_hotword_auto_count(dm_in const yw_hotword_t *pstHw)
{
  return (NULL != pstHw) ? pstHw->u32AutoCnt : 0u;
}

const char *yw_hotword_manual_at(dm_in const yw_hotword_t *pstHw, dm_in uint32 u32Idx)
{
  if ((NULL == pstHw) || (u32Idx >= pstHw->u32ManualCnt))
  {
    return NULL;
  }
  return pstHw->aacManual[u32Idx];
}

uint32 yw_hotword_version(dm_in const yw_hotword_t *pstHw)
{
  return (NULL != pstHw) ? pstHw->u32Version : 0u;
}
