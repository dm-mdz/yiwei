/**
 ******************************************************************************
 * @file    yw_rime_svc.c
 * @brief   librime 引擎封装、流式深翻页、辅助查词与 pinyin_simp 个人词库学习实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.rime"
#include "yw_rime_svc.h"
#include "../daemon.h"
#include "../common/yw_str_util.h"
#include "yw_cfg.h"
#include "../proto/yw_err.h"
#include <dm.h>
#include <dm/fs_util.h>
#include <dm/log.h>
#include <dm/mem.h>
#include <rime_api.h>

#include <stdio.h>  /* snprintf */
#include <stdlib.h> /* strtoul / strtoull */
#include <string.h> /* memset / memcpy / strlen / strncmp / strcmp / strchr */

#define YW__RIME_PATH_MAX 512u
#define YW__RIME_TOP_CAP 256u
#define YW__RIME_FREQ_CAP 4096u
#define YW__RIME_FREQ_FILE_MAX 2097152u
#define YW__RIME_LEARN_MAX_STEPS 32u
#define YW__RIME_LEARN_SCAN_LIMIT 256u
#define YW__RIME_DEL_SCAN_LIMIT 64u
#define YW__RIME_DIR_MODE 0700

typedef struct yw_rime_word_rec
{
  char acWord[64];
  uint32 u32Hits;
} yw_rime_word_rec_st;

typedef struct yw_rime_freq_rec
{
  char acPinyin[YW_PINYIN_HARD_MAX + 1u];
  char acText[128];
  uint32 u32Hits;
  uint64 u64LastSeq;
} yw_rime_freq_rec_st;

struct yw_rime_svc
{
  RimeApi *pstApi;
  RimeSessionId uSid;
  RimeSessionId uHelperSid;
  char acSharedDir[YW__RIME_PATH_MAX];
  char acUserDir[YW__RIME_PATH_MAX];
  char acSchemaID[64];
  char acTopWordsPath[YW__RIME_PATH_MAX];
  char acUserFreqPath[YW__RIME_PATH_MAX];
  yw_rime_word_rec_st *pstTopWords;
  uint32 u32TopCount;
  uint8 u8TopDirty;
  yw_rime_freq_rec_st *pstUserFreqs;
  uint32 *pu32FreqHashes;
  uint32 u32FreqCount;
  uint64 u64FreqSeq;
  uint8 u8FreqDirty;
};

/* librime 的 setup() 按官方文档每进程仅允许调用一次（防 glog 重复初始化断言） */
static uint8 g_u8RimeSetupOnce = 0u;
static uint32 g_u32RimeActiveCnt = 0u;

static void yw__rime_record_word(dm_io yw_rime_svc_t *pstSvc, dm_in const char *pcWord)
{
  uint32 u32Idx = 0u;
  uint32 u32MinIdx = 0u;
  size_t uLen = 0u;

  if ((NULL == pstSvc) || (NULL == pstSvc->pstTopWords) || (NULL == pcWord))
  {
    return;
  }
  uLen = strlen(pcWord);
  if ((uLen < 3u) || (uLen >= sizeof(pstSvc->pstTopWords[0].acWord)) || ((uint8)pcWord[0] < 0x80u))
  {
    return;
  }
  for (u32Idx = 0u; u32Idx < pstSvc->u32TopCount; u32Idx++)
  {
    if (0 == strcmp(pstSvc->pstTopWords[u32Idx].acWord, pcWord))
    {
      if (pstSvc->pstTopWords[u32Idx].u32Hits < 0xFFFFFFFFu)
      {
        pstSvc->pstTopWords[u32Idx].u32Hits++;
      }
      pstSvc->u8TopDirty = 1u;
      return;
    }
    if (pstSvc->pstTopWords[u32Idx].u32Hits < pstSvc->pstTopWords[u32MinIdx].u32Hits)
    {
      u32MinIdx = u32Idx;
    }
  }
  if (pstSvc->u32TopCount < YW__RIME_TOP_CAP)
  {
    u32MinIdx = pstSvc->u32TopCount;
    pstSvc->u32TopCount++;
  }
  yw_str_copy(pstSvc->pstTopWords[u32MinIdx].acWord,
                    sizeof(pstSvc->pstTopWords[u32MinIdx].acWord), pcWord);
  pstSvc->pstTopWords[u32MinIdx].u32Hits = 1u;
  pstSvc->u8TopDirty = 1u;
  return;
}

static void yw__rime_load_top_words(dm_io yw_rime_svc_t *pstSvc)
{
  char *pcBuf = NULL;
  size_t uLen = 0u;
  char *pcCur = NULL;

  if ((NULL == pstSvc) || (NULL == pstSvc->pstTopWords))
  {
    return;
  }
  if (DM_SUCCESS != dm_fs_read_file(pstSvc->acTopWordsPath, 262144u, &pcBuf, &uLen))
  {
    return;
  }
  pcCur = pcBuf;
  while ((NULL != pcCur) && ('\0' != *pcCur) && (pstSvc->u32TopCount < YW__RIME_TOP_CAP))
  {
    char *pcNl = strchr(pcCur, '\n');
    char *pcTab = NULL;
    uint32 u32Hits = 1u;

    if (NULL != pcNl)
    {
      *pcNl = '\0';
    }
    pcTab = strchr(pcCur, '\t');
    if (NULL != pcTab)
    {
      *pcTab = '\0';
      u32Hits = (uint32)strtoul(pcTab + 1, NULL, 10);
      if (0u == u32Hits)
      {
        u32Hits = 1u;
      }
    }
    if ('\0' != pcCur[0])
    {
      yw_str_copy(pstSvc->pstTopWords[pstSvc->u32TopCount].acWord,
                        sizeof(pstSvc->pstTopWords[0].acWord), pcCur);
      pstSvc->pstTopWords[pstSvc->u32TopCount].u32Hits = u32Hits;
      pstSvc->u32TopCount++;
    }
    pcCur = (NULL != pcNl) ? (pcNl + 1) : NULL;
  }
  dm_free(pcBuf);
  return;
}

static void yw__rime_save_top_words(dm_io yw_rime_svc_t *pstSvc)
{
  char *pcOut = NULL;
  size_t uCap = (size_t)YW__RIME_TOP_CAP * 80u;
  size_t uPos = 0u;
  uint32 u32Idx = 0u;

  if ((NULL == pstSvc) || (NULL == pstSvc->pstTopWords) || (0u == pstSvc->u8TopDirty))
  {
    return;
  }
  pcOut = (char *)dm_malloc_tag(uCap, YW_MEM_TAG_RIME);
  if (NULL == pcOut)
  {
    return;
  }
  for (u32Idx = 0u; u32Idx < pstSvc->u32TopCount; u32Idx++)
  {
    int iWr = snprintf(pcOut + uPos, uCap - uPos, "%s\t%u\n", pstSvc->pstTopWords[u32Idx].acWord,
                       pstSvc->pstTopWords[u32Idx].u32Hits);
    if ((iWr <= 0) || ((size_t)iWr >= (uCap - uPos)))
    {
      break;
    }
    uPos += (size_t)iWr;
  }
  (void)dm_fs_write_atomic(pstSvc->acTopWordsPath, pcOut, uPos, 0600);
  dm_free_tag(pcOut);
  pstSvc->u8TopDirty = 0u;
  return;
}

static size_t yw__rime_strip_pinyin(dm_in const char *pcSrc, dm_out char *pcDst, dm_in size_t uCap)
{
  size_t uOut = 0u;
  size_t uIdx = 0u;

  for (uIdx = 0u; ('\0' != pcSrc[uIdx]) && ((uOut + 1u) < uCap); uIdx++)
  {
    char cCh = pcSrc[uIdx];
    if ((cCh >= 'a') && (cCh <= 'z'))
    {
      pcDst[uOut++] = cCh;
    }
  }
  pcDst[uOut] = '\0';
  return uOut;
}

static uint32 yw__rime_fnv1a(dm_in const char *pcStr)
{
  uint32 u32Hash = 2166136261u;
  const uint8 *pu8P = (const uint8 *)pcStr;

  while ('\0' != *pu8P)
  {
    u32Hash ^= (uint32)(*pu8P);
    u32Hash *= 16777619u;
    pu8P++;
  }
  return u32Hash;
}

static bool_t yw__rime_text_is_valid_freq(dm_in const char *pcText)
{
  size_t uIdx = 0u;
  bool_t bHasNonAscii = DM_FALSE;

  if ((NULL == pcText) || ('\0' == pcText[0]))
  {
    return DM_FALSE;
  }
  for (uIdx = 0u; '\0' != pcText[uIdx]; uIdx++)
  {
    uint8 u8Ch = (uint8)pcText[uIdx];
    if (('\t' == pcText[uIdx]) || ('\n' == pcText[uIdx]) || ('\r' == pcText[uIdx]))
    {
      return DM_FALSE;
    }
    if (u8Ch >= 0x80u)
    {
      bHasNonAscii = DM_TRUE;
    }
    if (uIdx >= 126u)
    {
      return DM_FALSE;
    }
  }
  return bHasNonAscii;
}

static bool_t yw__rime_freq_is_better(dm_in uint32 u32HitsA, dm_in uint64 u64SeqA,
                                      dm_in uint32 u32HitsB, dm_in uint64 u64SeqB)
{
  if (u32HitsA != u32HitsB)
  {
    return (u32HitsA > u32HitsB) ? DM_TRUE : DM_FALSE;
  }
  return (u64SeqA > u64SeqB) ? DM_TRUE : DM_FALSE;
}

static void yw__rime_insert_loaded_freq(dm_io yw_rime_svc_t *pstSvc, dm_in const char *pcPy,
                                        dm_in const char *pcText, dm_in uint32 u32Hits,
                                        dm_in uint64 u64Seq)
{
  uint32 u32Hash = yw__rime_fnv1a(pcPy);
  uint32 u32Idx = 0u;

  for (u32Idx = 0u; u32Idx < pstSvc->u32FreqCount; u32Idx++)
  {
    if ((pstSvc->pu32FreqHashes[u32Idx] == u32Hash) &&
        (0 == strcmp(pstSvc->pstUserFreqs[u32Idx].acPinyin, pcPy)) &&
        (0 == strcmp(pstSvc->pstUserFreqs[u32Idx].acText, pcText)))
    {
      if (u32Hits > pstSvc->pstUserFreqs[u32Idx].u32Hits)
      {
        pstSvc->pstUserFreqs[u32Idx].u32Hits = u32Hits;
      }
      if (u64Seq > pstSvc->pstUserFreqs[u32Idx].u64LastSeq)
      {
        pstSvc->pstUserFreqs[u32Idx].u64LastSeq = u64Seq;
      }
      return;
    }
  }
  if (pstSvc->u32FreqCount >= YW__RIME_FREQ_CAP)
  {
    return;
  }
  u32Idx = pstSvc->u32FreqCount;
  yw_str_copy(pstSvc->pstUserFreqs[u32Idx].acPinyin, sizeof(pstSvc->pstUserFreqs[0].acPinyin),
                    pcPy);
  yw_str_copy(pstSvc->pstUserFreqs[u32Idx].acText, sizeof(pstSvc->pstUserFreqs[0].acText),
                    pcText);
  pstSvc->pstUserFreqs[u32Idx].u32Hits = u32Hits;
  pstSvc->pstUserFreqs[u32Idx].u64LastSeq = u64Seq;
  pstSvc->pu32FreqHashes[u32Idx] = u32Hash;
  pstSvc->u32FreqCount++;
  return;
}

static void yw__rime_parse_freq_line(dm_io yw_rime_svc_t *pstSvc, dm_io char *pcLine)
{
  char *pcT1 = NULL;
  char *pcT2 = NULL;
  char *pcT3 = NULL;
  char acClean[YW_PINYIN_HARD_MAX + 1u];
  uint32 u32Hits = 0u;
  uint64 u64Seq = 0u;

  pcT1 = strchr(pcLine, '\t');
  if (NULL == pcT1)
  {
    return;
  }
  *pcT1 = '\0';
  pcT2 = strchr(pcT1 + 1, '\t');
  if (NULL == pcT2)
  {
    return;
  }
  *pcT2 = '\0';
  pcT3 = strchr(pcT2 + 1, '\t');
  if (NULL == pcT3)
  {
    return;
  }
  *pcT3 = '\0';

  if (0u == yw__rime_strip_pinyin(pcLine, acClean, sizeof(acClean)))
  {
    return;
  }
  if (DM_FALSE == yw__rime_text_is_valid_freq(pcT1 + 1))
  {
    return;
  }
  u32Hits = (uint32)strtoul(pcT2 + 1, NULL, 10);
  if (0u == u32Hits)
  {
    u32Hits = 1u;
  }
  u64Seq = (uint64)strtoull(pcT3 + 1, NULL, 10);
  if (u64Seq > pstSvc->u64FreqSeq)
  {
    pstSvc->u64FreqSeq = u64Seq;
  }
  yw__rime_insert_loaded_freq(pstSvc, acClean, pcT1 + 1, u32Hits, u64Seq);
  return;
}

static void yw__rime_load_user_freq(dm_io yw_rime_svc_t *pstSvc)
{
  char *pcBuf = NULL;
  size_t uLen = 0u;
  char *pcCur = NULL;

  if ((NULL == pstSvc) || (NULL == pstSvc->pstUserFreqs) || (NULL == pstSvc->pu32FreqHashes))
  {
    return;
  }
  if (DM_SUCCESS != dm_fs_read_file(pstSvc->acUserFreqPath, YW__RIME_FREQ_FILE_MAX, &pcBuf, &uLen))
  {
    return;
  }
  pcCur = pcBuf;
  while ((NULL != pcCur) && ('\0' != *pcCur) && (pstSvc->u32FreqCount < YW__RIME_FREQ_CAP))
  {
    char *pcNl = strchr(pcCur, '\n');
    size_t uLineLen = 0u;
    if (NULL != pcNl)
    {
      *pcNl = '\0';
    }
    uLineLen = strlen(pcCur);
    if ((uLineLen > 0u) && ('\r' == pcCur[uLineLen - 1u]))
    {
      pcCur[uLineLen - 1u] = '\0';
    }
    if ('\0' != pcCur[0])
    {
      yw__rime_parse_freq_line(pstSvc, pcCur);
    }
    pcCur = (NULL != pcNl) ? (pcNl + 1) : NULL;
  }
  dm_free(pcBuf);
  return;
}

static void yw__rime_save_user_freq(dm_io yw_rime_svc_t *pstSvc)
{
  char *pcOut = NULL;
  size_t uCap = (size_t)YW__RIME_FREQ_CAP * 240u;
  size_t uPos = 0u;
  uint32 u32Idx = 0u;

  if ((NULL == pstSvc) || (NULL == pstSvc->pstUserFreqs) || (0u == pstSvc->u8FreqDirty))
  {
    return;
  }
  pcOut = (char *)dm_malloc_tag(uCap, YW_MEM_TAG_RIME);
  if (NULL == pcOut)
  {
    return;
  }
  for (u32Idx = 0u; u32Idx < pstSvc->u32FreqCount; u32Idx++)
  {
    const yw_rime_freq_rec_st *pstRec = &pstSvc->pstUserFreqs[u32Idx];
    int iWr = snprintf(pcOut + uPos, uCap - uPos, "%s\t%s\t%u\t%llu\n", pstRec->acPinyin,
                       pstRec->acText, pstRec->u32Hits, (unsigned long long)pstRec->u64LastSeq);
    if ((iWr <= 0) || ((size_t)iWr >= (uCap - uPos)))
    {
      break;
    }
    uPos += (size_t)iWr;
  }
  if (DM_SUCCESS == dm_fs_write_atomic(pstSvc->acUserFreqPath, pcOut, uPos, 0600))
  {
    pstSvc->u8FreqDirty = 0u;
  }
  else
  {
    DM_LOG_WARN("persist user freq failed, keeping dirty flag: %s", pstSvc->acUserFreqPath);
  }
  dm_free_tag(pcOut);
  return;
}

static void yw__rime_fill_meta(dm_io yw_rime_svc_t *pstSvc, dm_in bool_t bReadCommit,
                               dm_io yw_rime_snap_st *pstSnap)
{
  RimeCommit stCommit;
  RimeStatus stStatus;
  RimeContext stCtx;
  const char *pcRaw = NULL;

  if (DM_TRUE == bReadCommit)
  {
    memset(&stCommit, 0, sizeof(stCommit));
    RIME_STRUCT_INIT(RimeCommit, stCommit);
    if (pstSvc->pstApi->get_commit(pstSvc->uSid, &stCommit))
    {
      if (NULL != stCommit.text)
      {
        yw_str_copy(pstSnap->acCommit, sizeof(pstSnap->acCommit), stCommit.text);
        yw__rime_record_word(pstSvc, stCommit.text);
      }
      (void)pstSvc->pstApi->free_commit(&stCommit);
    }
  }

  memset(&stStatus, 0, sizeof(stStatus));
  RIME_STRUCT_INIT(RimeStatus, stStatus);
  if (pstSvc->pstApi->get_status(pstSvc->uSid, &stStatus))
  {
    pstSnap->bComposing = (0 != stStatus.is_composing) ? DM_TRUE : DM_FALSE;
    pstSnap->bAsciiMode = (0 != stStatus.is_ascii_mode) ? DM_TRUE : DM_FALSE;
    (void)pstSvc->pstApi->free_status(&stStatus);
  }

  pcRaw = pstSvc->pstApi->get_input(pstSvc->uSid);
  if (NULL != pcRaw)
  {
    yw_str_copy(pstSnap->acRawCode, sizeof(pstSnap->acRawCode), pcRaw);
  }

  memset(&stCtx, 0, sizeof(stCtx));
  RIME_STRUCT_INIT(RimeContext, stCtx);
  if (pstSvc->pstApi->get_context(pstSvc->uSid, &stCtx))
  {
    if ((stCtx.composition.length > 0) && (NULL != stCtx.composition.preedit))
    {
      yw_str_copy(pstSnap->acPreedit, sizeof(pstSnap->acPreedit), stCtx.composition.preedit);
    }
    pstSnap->i32SelStart = (int32)stCtx.composition.sel_start;
    pstSnap->u32PageNo = (uint32)((stCtx.menu.page_no > 0) ? stCtx.menu.page_no : 0);
    pstSnap->u32Highlighted = (uint32)((stCtx.menu.highlighted_candidate_index > 0)
                                           ? stCtx.menu.highlighted_candidate_index
                                           : 0);
    (void)pstSvc->pstApi->free_context(&stCtx);
  }
  return;
}

static void yw__rime_fill_window_cands(dm_io yw_rime_svc_t *pstSvc, dm_in uint32 u32Offset,
                                       dm_in uint8 u8Limit, dm_io yw_rime_snap_st *pstSnap)
{
  RimeCandidateListIterator stIter;
  Bool bOk = False;
  uint8 u8Cap = u8Limit;

  if (u8Cap > YW_RIME_WINDOW_MAX)
  {
    u8Cap = YW_RIME_WINDOW_MAX;
  }
  if (0u == u8Cap)
  {
    return;
  }

  memset(&stIter, 0, sizeof(stIter));
  if ((0u == u32Offset) && (NULL != pstSvc->pstApi->candidate_list_begin))
  {
    bOk = pstSvc->pstApi->candidate_list_begin(pstSvc->uSid, &stIter);
  }
  else if (NULL != pstSvc->pstApi->candidate_list_from_index)
  {
    bOk = pstSvc->pstApi->candidate_list_from_index(pstSvc->uSid, &stIter, (int)u32Offset);
  }
  if (!bOk)
  {
    return;
  }

  while ((pstSnap->u8CandCount < u8Cap) && pstSvc->pstApi->candidate_list_next(&stIter))
  {
    yw_rime_cand_st *pstC = &pstSnap->astCands[pstSnap->u8CandCount];
    pstC->u32GlobalIdx = (uint32)((stIter.index >= 0) ? stIter.index : 0);
    yw_str_copy(pstC->acText, sizeof(pstC->acText),
                      (NULL != stIter.candidate.text) ? stIter.candidate.text : "");
    pstSnap->u8CandCount++;
  }
  if (pstSvc->pstApi->candidate_list_next(&stIter))
  {
    pstSnap->bHasMore = DM_TRUE;
  }
  pstSvc->pstApi->candidate_list_end(&stIter);
  return;
}

int yw_rime_svc_open(dm_in const yw_rime_opt_st *pstOpt, dm_out yw_rime_svc_t **ppstOut)
{
  yw_rime_svc_t *pstSvc = NULL;
  RimeApi *pstApi = NULL;
  RimeTraits stTraits;
  int iWr = 0;

  if ((NULL == pstOpt) || (NULL == ppstOut) || (NULL == pstOpt->pcSharedDataDir) ||
      ('\0' == pstOpt->pcSharedDataDir[0]) || (NULL == pstOpt->pcUserDataDir) ||
      ('\0' == pstOpt->pcUserDataDir[0]))
  {
    return DM_INVALID;
  }
  *ppstOut = NULL;

  pstApi = rime_get_api();
  if (NULL == pstApi)
  {
    return DM_UNSUPPORTED;
  }
  if (DM_SUCCESS != dm_fs_mkdir_p(pstOpt->pcUserDataDir, YW__RIME_DIR_MODE))
  {
    return DM_IO;
  }

  pstSvc = (yw_rime_svc_t *)dm_calloc_tag(1u, sizeof(yw_rime_svc_t), YW_MEM_TAG_RIME);
  if (NULL == pstSvc)
  {
    return DM_ALLOC;
  }
  pstSvc->pstApi = pstApi;
  yw_str_copy(pstSvc->acSharedDir, sizeof(pstSvc->acSharedDir), pstOpt->pcSharedDataDir);
  yw_str_copy(pstSvc->acUserDir, sizeof(pstSvc->acUserDir), pstOpt->pcUserDataDir);
  yw_str_copy(pstSvc->acSchemaID, sizeof(pstSvc->acSchemaID),
                    (NULL != pstOpt->pcSchemaID) ? pstOpt->pcSchemaID : "yiwei");
  iWr = snprintf(pstSvc->acTopWordsPath, sizeof(pstSvc->acTopWordsPath), "%s/yiwei_top_words.tsv",
                 pstSvc->acUserDir);
  if ((iWr < 0) || ((size_t)iWr >= sizeof(pstSvc->acTopWordsPath)))
  {
    dm_free_tag(pstSvc);
    return DM_RANGE;
  }
  iWr = snprintf(pstSvc->acUserFreqPath, sizeof(pstSvc->acUserFreqPath), "%s/yw_user_freq.tsv",
                 pstSvc->acUserDir);
  if ((iWr < 0) || ((size_t)iWr >= sizeof(pstSvc->acUserFreqPath)))
  {
    dm_free_tag(pstSvc);
    return DM_RANGE;
  }

  pstSvc->pstTopWords = (yw_rime_word_rec_st *)dm_calloc_tag(
      YW__RIME_TOP_CAP, sizeof(yw_rime_word_rec_st), YW_MEM_TAG_RIME);
  pstSvc->pstUserFreqs = (yw_rime_freq_rec_st *)dm_calloc_tag(
      YW__RIME_FREQ_CAP, sizeof(yw_rime_freq_rec_st), YW_MEM_TAG_RIME);
  pstSvc->pu32FreqHashes =
      (uint32 *)dm_calloc_tag(YW__RIME_FREQ_CAP, sizeof(uint32), YW_MEM_TAG_RIME);
  if ((NULL == pstSvc->pstTopWords) || (NULL == pstSvc->pstUserFreqs) ||
      (NULL == pstSvc->pu32FreqHashes))
  {
    if (NULL != pstSvc->pu32FreqHashes)
    {
      dm_free_tag(pstSvc->pu32FreqHashes);
    }
    if (NULL != pstSvc->pstUserFreqs)
    {
      dm_free_tag(pstSvc->pstUserFreqs);
    }
    if (NULL != pstSvc->pstTopWords)
    {
      dm_free_tag(pstSvc->pstTopWords);
    }
    dm_free_tag(pstSvc);
    return DM_ALLOC;
  }
  yw__rime_load_top_words(pstSvc);
  yw__rime_load_user_freq(pstSvc);

  memset(&stTraits, 0, sizeof(stTraits));
  RIME_STRUCT_INIT(RimeTraits, stTraits);
  stTraits.shared_data_dir = pstSvc->acSharedDir;
  stTraits.user_data_dir = pstSvc->acUserDir;
  stTraits.distribution_name = "Yiwei";
  stTraits.distribution_code_name = "yiwei";
  stTraits.distribution_version = YW_DAEMON_VERSION;
  stTraits.app_name = "rime.yiwei";
  stTraits.min_log_level = 2;
  stTraits.log_dir = "";

  if (0u == g_u8RimeSetupOnce)
  {
    pstApi->setup(&stTraits);
    g_u8RimeSetupOnce = 1u;
  }
  if (0u == g_u32RimeActiveCnt)
  {
    pstApi->initialize(&stTraits);
    (void)pstApi->start_maintenance(False);
    pstApi->join_maintenance_thread();
  }
  g_u32RimeActiveCnt++;

  pstSvc->uSid = pstApi->create_session();
  if (0u == pstSvc->uSid)
  {
    yw_rime_svc_close(pstSvc);
    return DM_FAILD;
  }
  pstApi->set_option(pstSvc->uSid, "_horizontal", True);
  (void)pstApi->select_schema(pstSvc->uSid, pstSvc->acSchemaID);

  pstSvc->uHelperSid = pstApi->create_session();
  if (0u != pstSvc->uHelperSid)
  {
    pstApi->set_option(pstSvc->uHelperSid, "_horizontal", True);
    (void)pstApi->select_schema(pstSvc->uHelperSid, pstSvc->acSchemaID);
  }

  *ppstOut = pstSvc;
  return DM_SUCCESS;
}

void yw_rime_svc_close(dm_io yw_rime_svc_t *pstSvc)
{
  if (NULL == pstSvc)
  {
    return;
  }
  yw__rime_save_top_words(pstSvc);
  yw__rime_save_user_freq(pstSvc);
  if (NULL != pstSvc->pstApi)
  {
    if (0u != pstSvc->uHelperSid)
    {
      (void)pstSvc->pstApi->destroy_session(pstSvc->uHelperSid);
      pstSvc->uHelperSid = 0u;
    }
    if (0u != pstSvc->uSid)
    {
      (void)pstSvc->pstApi->destroy_session(pstSvc->uSid);
      pstSvc->uSid = 0u;
    }
    if (g_u32RimeActiveCnt > 0u)
    {
      g_u32RimeActiveCnt--;
      if (0u == g_u32RimeActiveCnt)
      {
        pstSvc->pstApi->finalize();
      }
    }
  }
  if (NULL != pstSvc->pu32FreqHashes)
  {
    dm_free_tag(pstSvc->pu32FreqHashes);
    pstSvc->pu32FreqHashes = NULL;
  }
  if (NULL != pstSvc->pstUserFreqs)
  {
    dm_free_tag(pstSvc->pstUserFreqs);
    pstSvc->pstUserFreqs = NULL;
  }
  if (NULL != pstSvc->pstTopWords)
  {
    dm_free_tag(pstSvc->pstTopWords);
    pstSvc->pstTopWords = NULL;
  }
  dm_free_tag(pstSvc);
  return;
}

bool_t yw_rime_svc_in_maint(dm_in const yw_rime_svc_t *pstSvc)
{
  if ((NULL == pstSvc) || (NULL == pstSvc->pstApi))
  {
    return DM_FALSE;
  }
  return (0 != pstSvc->pstApi->is_maintenance_mode()) ? DM_TRUE : DM_FALSE;
}

int yw_rime_svc_process_key(dm_io yw_rime_svc_t *pstSvc, dm_in uint32 u32Keycode,
                            dm_in uint32 u32Mods, dm_out yw_rime_snap_st *pstSnap)
{
  const char *pcCur = NULL;
  Bool bRet = False;

  if ((NULL == pstSvc) || (NULL == pstSnap) || (NULL == pstSvc->pstApi) || (0u == pstSvc->uSid))
  {
    return DM_INVALID;
  }
  memset(pstSnap, 0, sizeof(*pstSnap));
  if (DM_TRUE == yw_rime_svc_in_maint(pstSvc))
  {
    return YW_ERR_MAINT;
  }

  /* 单次连续拼音 64B 硬上限（防组合爆炸与 OOM） */
  if ((0u == u32Mods) && (u32Keycode >= (uint32)'a') && (u32Keycode <= (uint32)'z') &&
      (!pstSvc->pstApi->get_option(pstSvc->uSid, "ascii_mode")))
  {
    pcCur = pstSvc->pstApi->get_input(pstSvc->uSid);
    if ((NULL != pcCur) && (strlen(pcCur) >= YW_PINYIN_HARD_MAX))
    {
      return YW_ERR_PINYIN_LIMIT;
    }
  }

  bRet = pstSvc->pstApi->process_key(pstSvc->uSid, (int)u32Keycode, (int)u32Mods);
  pstSnap->bHandled = (0 != bRet) ? DM_TRUE : DM_FALSE;
  yw__rime_fill_meta(pstSvc, DM_TRUE, pstSnap);
  if (DM_TRUE == pstSnap->bComposing)
  {
    uint8 u8Limit = (strlen(pstSnap->acRawCode) > 40u) ? 7u : 9u;
    yw__rime_fill_window_cands(pstSvc, 0u, u8Limit, pstSnap);
  }
  return DM_SUCCESS;
}

int yw_rime_svc_fetch_window(dm_io yw_rime_svc_t *pstSvc, dm_in uint32 u32Offset,
                             dm_in uint8 u8Limit, dm_out yw_rime_snap_st *pstSnap)
{
  if ((NULL == pstSvc) || (NULL == pstSnap) || (NULL == pstSvc->pstApi) || (0u == pstSvc->uSid))
  {
    return DM_INVALID;
  }
  memset(pstSnap, 0, sizeof(*pstSnap));
  if (DM_TRUE == yw_rime_svc_in_maint(pstSvc))
  {
    return YW_ERR_MAINT;
  }
  yw__rime_fill_meta(pstSvc, DM_FALSE, pstSnap);
  yw__rime_fill_window_cands(pstSvc, u32Offset, u8Limit, pstSnap);
  pstSnap->bHandled = (pstSnap->u8CandCount > 0u) ? DM_TRUE : DM_FALSE;
  return DM_SUCCESS;
}

int yw_rime_svc_select_global(dm_io yw_rime_svc_t *pstSvc, dm_in uint32 u32GlobalIdx,
                              dm_out yw_rime_snap_st *pstSnap)
{
  Bool bRet = False;

  if ((NULL == pstSvc) || (NULL == pstSnap) || (NULL == pstSvc->pstApi) || (0u == pstSvc->uSid))
  {
    return DM_INVALID;
  }
  memset(pstSnap, 0, sizeof(*pstSnap));
  if (DM_TRUE == yw_rime_svc_in_maint(pstSvc))
  {
    return YW_ERR_MAINT;
  }
  bRet = pstSvc->pstApi->select_candidate(pstSvc->uSid, (size_t)u32GlobalIdx);
  pstSnap->bHandled = (0 != bRet) ? DM_TRUE : DM_FALSE;
  yw__rime_fill_meta(pstSvc, DM_TRUE, pstSnap);
  if (DM_TRUE == pstSnap->bComposing)
  {
    yw__rime_fill_window_cands(pstSvc, 0u, YW_RIME_WINDOW_MAX, pstSnap);
  }
  return DM_SUCCESS;
}

int yw_rime_svc_clear(dm_io yw_rime_svc_t *pstSvc)
{
  RimeCommit stCommit;

  if ((NULL == pstSvc) || (NULL == pstSvc->pstApi) || (0u == pstSvc->uSid))
  {
    return DM_INVALID;
  }
  /* 先发 Esc 再调 clear_composition，确保部分平台 librime（如 Windows）同步复位全部 processor 与
   * input 缓冲 */
  (void)pstSvc->pstApi->process_key(pstSvc->uSid, 0xFF1B, 0);
  pstSvc->pstApi->clear_composition(pstSvc->uSid);
  memset(&stCommit, 0, sizeof(stCommit));
  RIME_STRUCT_INIT(RimeCommit, stCommit);
  if (pstSvc->pstApi->get_commit(pstSvc->uSid, &stCommit))
  {
    (void)pstSvc->pstApi->free_commit(&stCommit);
  }
  return DM_SUCCESS;
}

int yw_rime_svc_lookup_top1(dm_io yw_rime_svc_t *pstSvc, dm_in const char *pcPinyin,
                            dm_out char *pcTextOut, dm_in size_t uCap)
{
  RimeContext stCtx;

  if ((NULL == pstSvc) || (NULL == pcPinyin) || (NULL == pcTextOut) || (0u == uCap))
  {
    return DM_INVALID;
  }
  pcTextOut[0] = '\0';
  if ((NULL == pstSvc->pstApi) || ('\0' == pcPinyin[0]))
  {
    return DM_NOT_FOUND;
  }
  if ((0u == pstSvc->uHelperSid) || (!pstSvc->pstApi->find_session(pstSvc->uHelperSid)))
  {
    pstSvc->uHelperSid = pstSvc->pstApi->create_session();
    if (0u != pstSvc->uHelperSid)
    {
      pstSvc->pstApi->set_option(pstSvc->uHelperSid, "_horizontal", True);
      (void)pstSvc->pstApi->select_schema(pstSvc->uHelperSid, pstSvc->acSchemaID);
    }
  }
  if (0u == pstSvc->uHelperSid)
  {
    return DM_FAILD;
  }

  pstSvc->pstApi->set_option(pstSvc->uHelperSid, "ascii_mode", False);
  pstSvc->pstApi->clear_composition(pstSvc->uHelperSid);
  if (pstSvc->pstApi->set_input(pstSvc->uHelperSid, pcPinyin))
  {
    memset(&stCtx, 0, sizeof(stCtx));
    RIME_STRUCT_INIT(RimeContext, stCtx);
    if (pstSvc->pstApi->get_context(pstSvc->uHelperSid, &stCtx))
    {
      if ((stCtx.menu.num_candidates > 0) && (NULL != stCtx.menu.candidates[0].text))
      {
        yw_str_copy(pcTextOut, uCap, stCtx.menu.candidates[0].text);
      }
      (void)pstSvc->pstApi->free_context(&stCtx);
    }
  }
  pstSvc->pstApi->clear_composition(pstSvc->uHelperSid);
  return ('\0' != pcTextOut[0]) ? DM_SUCCESS : DM_NOT_FOUND;
}

int yw_rime_svc_raw_input(dm_in const yw_rime_svc_t *pstSvc, dm_out char *pcOut, dm_in size_t uCap)
{
  const char *pcRaw = NULL;

  if ((NULL == pstSvc) || (NULL == pcOut) || (0u == uCap))
  {
    return DM_INVALID;
  }
  pcOut[0] = '\0';
  if ((NULL == pstSvc->pstApi) || (0u == pstSvc->uSid))
  {
    return DM_INVALID;
  }
  pcRaw = pstSvc->pstApi->get_input(pstSvc->uSid);
  if (NULL != pcRaw)
  {
    yw_str_copy(pcOut, uCap, pcRaw);
  }
  return DM_SUCCESS;
}

int yw_rime_svc_set_ascii(dm_io yw_rime_svc_t *pstSvc, dm_in bool_t bAscii)
{
  if ((NULL == pstSvc) || (NULL == pstSvc->pstApi) || (0u == pstSvc->uSid))
  {
    return DM_INVALID;
  }
  pstSvc->pstApi->set_option(pstSvc->uSid, "ascii_mode", (DM_TRUE == bAscii) ? True : False);
  return DM_SUCCESS;
}

bool_t yw_rime_svc_get_ascii(dm_in const yw_rime_svc_t *pstSvc)
{
  if ((NULL == pstSvc) || (NULL == pstSvc->pstApi) || (0u == pstSvc->uSid))
  {
    return DM_FALSE;
  }
  return (0 != pstSvc->pstApi->get_option(pstSvc->uSid, "ascii_mode")) ? DM_TRUE : DM_FALSE;
}

static int yw__rime_find_best_prefix(dm_io RimeApi *pstApi, dm_in RimeSessionId uSid,
                                     dm_in const char *pcRemain, dm_out size_t *puBestLen)
{
  RimeCandidateListIterator stIter;
  int iBestIdx = -1;
  size_t uBestLen = 0u;
  uint32 u32Scan = 0u;

  *puBestLen = 0u;
  memset(&stIter, 0, sizeof(stIter));
  if (!pstApi->candidate_list_begin(uSid, &stIter))
  {
    return -1;
  }
  while ((u32Scan < YW__RIME_LEARN_SCAN_LIMIT) && pstApi->candidate_list_next(&stIter))
  {
    u32Scan++;
    if (NULL == stIter.candidate.text)
    {
      continue;
    }
    size_t uCLen = strlen(stIter.candidate.text);
    if ((uCLen > uBestLen) && (0 == strncmp(pcRemain, stIter.candidate.text, uCLen)))
    {
      uBestLen = uCLen;
      iBestIdx = stIter.index;
      if ('\0' == pcRemain[uCLen])
      {
        break;
      }
    }
  }
  pstApi->candidate_list_end(&stIter);
  *puBestLen = uBestLen;
  return iBestIdx;
}

int yw_rime_svc_learn_phrase(dm_io yw_rime_svc_t *pstSvc, dm_in const char *pcText,
                             dm_in const char *pcPinyin)
{
  char acClean[YW_PINYIN_HARD_MAX + 1u];
  size_t uTextLen = 0u;
  size_t uPos = 0u;
  uint32 u32Step = 0u;
  RimeCommit stCommit;

  if ((NULL == pstSvc) || (NULL == pcText) || (NULL == pcPinyin) || ('\0' == pcText[0]) ||
      ('\0' == pcPinyin[0]))
  {
    return DM_INVALID;
  }
  if ((NULL == pstSvc->pstApi) || (0u == yw__rime_strip_pinyin(pcPinyin, acClean, sizeof(acClean))))
  {
    return DM_INVALID;
  }
  if ((0u == pstSvc->uHelperSid) || (!pstSvc->pstApi->find_session(pstSvc->uHelperSid)))
  {
    pstSvc->uHelperSid = pstSvc->pstApi->create_session();
    if (0u != pstSvc->uHelperSid)
    {
      pstSvc->pstApi->set_option(pstSvc->uHelperSid, "_horizontal", True);
      (void)pstSvc->pstApi->select_schema(pstSvc->uHelperSid, pstSvc->acSchemaID);
    }
  }
  if (0u == pstSvc->uHelperSid)
  {
    return DM_FAILD;
  }

  /* 逐前缀匹配选中整句/纠错词各段，触发 librime 原生 Memory::Memorize() 写入 pinyin_simp.userdb */
  pstSvc->pstApi->set_option(pstSvc->uHelperSid, "ascii_mode", False);
  pstSvc->pstApi->clear_composition(pstSvc->uHelperSid);
  if (!pstSvc->pstApi->set_input(pstSvc->uHelperSid, acClean))
  {
    return DM_FAILD;
  }

  uTextLen = strlen(pcText);
  while ((uPos < uTextLen) && (u32Step < YW__RIME_LEARN_MAX_STEPS))
  {
    size_t uBestLen = 0u;
    int iBestIdx =
        yw__rime_find_best_prefix(pstSvc->pstApi, pstSvc->uHelperSid, pcText + uPos, &uBestLen);
    if ((iBestIdx < 0) || (0u == uBestLen))
    {
      break;
    }
    if (!pstSvc->pstApi->select_candidate(pstSvc->uHelperSid, (size_t)iBestIdx))
    {
      break;
    }
    uPos += uBestLen;
    u32Step++;
  }

  memset(&stCommit, 0, sizeof(stCommit));
  RIME_STRUCT_INIT(RimeCommit, stCommit);
  if (pstSvc->pstApi->get_commit(pstSvc->uHelperSid, &stCommit))
  {
    (void)pstSvc->pstApi->free_commit(&stCommit);
  }
  pstSvc->pstApi->clear_composition(pstSvc->uHelperSid);
  yw__rime_record_word(pstSvc, pcText);
  return DM_SUCCESS;
}

int yw_rime_svc_freq_record(dm_io yw_rime_svc_t *pstSvc, dm_in const char *pcPinyin,
                            dm_in const char *pcText)
{
  char acClean[YW_PINYIN_HARD_MAX + 1u];
  uint32 u32Hash = 0u;
  uint32 u32Idx = 0u;
  uint32 u32Evict = 0u;

  if ((NULL == pstSvc) || (NULL == pstSvc->pstUserFreqs) || (NULL == pstSvc->pu32FreqHashes) ||
      (NULL == pcPinyin) || (NULL == pcText))
  {
    return DM_INVALID;
  }
  if ((0u == yw__rime_strip_pinyin(pcPinyin, acClean, sizeof(acClean))) ||
      (DM_FALSE == yw__rime_text_is_valid_freq(pcText)))
  {
    return DM_INVALID;
  }

  u32Hash = yw__rime_fnv1a(acClean);
  pstSvc->u64FreqSeq++;
  for (u32Idx = 0u; u32Idx < pstSvc->u32FreqCount; u32Idx++)
  {
    if ((pstSvc->pu32FreqHashes[u32Idx] == u32Hash) &&
        (0 == strcmp(pstSvc->pstUserFreqs[u32Idx].acPinyin, acClean)) &&
        (0 == strcmp(pstSvc->pstUserFreqs[u32Idx].acText, pcText)))
    {
      if (pstSvc->pstUserFreqs[u32Idx].u32Hits < 0xFFFFFFFFu)
      {
        pstSvc->pstUserFreqs[u32Idx].u32Hits++;
      }
      pstSvc->pstUserFreqs[u32Idx].u64LastSeq = pstSvc->u64FreqSeq;
      pstSvc->u8FreqDirty = 1u;
      yw__rime_record_word(pstSvc, pcText);
      return DM_SUCCESS;
    }
    if ((pstSvc->pstUserFreqs[u32Idx].u32Hits < pstSvc->pstUserFreqs[u32Evict].u32Hits) ||
        ((pstSvc->pstUserFreqs[u32Idx].u32Hits == pstSvc->pstUserFreqs[u32Evict].u32Hits) &&
         (pstSvc->pstUserFreqs[u32Idx].u64LastSeq < pstSvc->pstUserFreqs[u32Evict].u64LastSeq)))
    {
      u32Evict = u32Idx;
    }
  }

  if (pstSvc->u32FreqCount < YW__RIME_FREQ_CAP)
  {
    u32Evict = pstSvc->u32FreqCount;
    pstSvc->u32FreqCount++;
  }
  yw_str_copy(pstSvc->pstUserFreqs[u32Evict].acPinyin,
                    sizeof(pstSvc->pstUserFreqs[0].acPinyin), acClean);
  yw_str_copy(pstSvc->pstUserFreqs[u32Evict].acText, sizeof(pstSvc->pstUserFreqs[0].acText),
                    pcText);
  pstSvc->pstUserFreqs[u32Evict].u32Hits = 1u;
  pstSvc->pstUserFreqs[u32Evict].u64LastSeq = pstSvc->u64FreqSeq;
  pstSvc->pu32FreqHashes[u32Evict] = u32Hash;
  pstSvc->u8FreqDirty = 1u;
  yw__rime_record_word(pstSvc, pcText);
  return DM_SUCCESS;
}

static void yw__rime_insert_hit_sorted(dm_io yw_rime_freq_hit_st *pstHits, dm_in uint8 u8MaxHits,
                                       dm_io uint8 *pu8Cnt, dm_in const yw_rime_freq_rec_st *pstRec)
{
  uint8 u8Pos = *pu8Cnt;

  if ((u8Pos == u8MaxHits) &&
      (DM_FALSE == yw__rime_freq_is_better(pstRec->u32Hits, pstRec->u64LastSeq,
                                           pstHits[u8MaxHits - 1u].u32Hits,
                                           pstHits[u8MaxHits - 1u].u64LastSeq)))
  {
    return;
  }
  if (u8Pos < u8MaxHits)
  {
    (*pu8Cnt)++;
  }
  else
  {
    u8Pos = u8MaxHits - 1u;
  }
  while ((u8Pos > 0u) && (DM_TRUE == yw__rime_freq_is_better(pstRec->u32Hits, pstRec->u64LastSeq,
                                                             pstHits[u8Pos - 1u].u32Hits,
                                                             pstHits[u8Pos - 1u].u64LastSeq)))
  {
    pstHits[u8Pos] = pstHits[u8Pos - 1u];
    u8Pos--;
  }
  yw_str_copy(pstHits[u8Pos].acText, sizeof(pstHits[0].acText), pstRec->acText);
  pstHits[u8Pos].u32Hits = pstRec->u32Hits;
  pstHits[u8Pos].u64LastSeq = pstRec->u64LastSeq;
  return;
}

int yw_rime_svc_freq_query(dm_in const yw_rime_svc_t *pstSvc, dm_in const char *pcPinyin,
                           dm_out yw_rime_freq_hit_st *pstHits, dm_in uint8 u8MaxHits,
                           dm_out uint8 *pu8CountOut)
{
  char acClean[YW_PINYIN_HARD_MAX + 1u];
  uint32 u32Hash = 0u;
  uint32 u32Idx = 0u;
  uint8 u8Found = 0u;

  if ((NULL == pstSvc) || (NULL == pcPinyin) || (NULL == pu8CountOut))
  {
    return DM_INVALID;
  }
  *pu8CountOut = 0u;
  if ((NULL == pstHits) || (0u == u8MaxHits) || (NULL == pstSvc->pstUserFreqs) ||
      (NULL == pstSvc->pu32FreqHashes) || (0u == pstSvc->u32FreqCount))
  {
    return DM_SUCCESS;
  }
  if (0u == yw__rime_strip_pinyin(pcPinyin, acClean, sizeof(acClean)))
  {
    return DM_SUCCESS;
  }

  u32Hash = yw__rime_fnv1a(acClean);
  for (u32Idx = 0u; u32Idx < pstSvc->u32FreqCount; u32Idx++)
  {
    if (pstSvc->pu32FreqHashes[u32Idx] != u32Hash)
    {
      continue;
    }
    if (0 != strcmp(pstSvc->pstUserFreqs[u32Idx].acPinyin, acClean))
    {
      continue;
    }
    yw__rime_insert_hit_sorted(pstHits, u8MaxHits, &u8Found, &pstSvc->pstUserFreqs[u32Idx]);
  }
  *pu8CountOut = u8Found;
  return DM_SUCCESS;
}

int yw_rime_svc_freq_delete(dm_io yw_rime_svc_t *pstSvc, dm_in const char *pcPinyin,
                            dm_in const char *pcText)
{
  char acClean[YW_PINYIN_HARD_MAX + 1u];
  uint32 u32Hash = 0u;
  uint32 u32Idx = 0u;

  if ((NULL == pstSvc) || (NULL == pstSvc->pstUserFreqs) || (NULL == pstSvc->pu32FreqHashes) ||
      (NULL == pcPinyin) || (NULL == pcText) || ('\0' == pcText[0]))
  {
    return DM_INVALID;
  }
  if (0u == yw__rime_strip_pinyin(pcPinyin, acClean, sizeof(acClean)))
  {
    return DM_NOT_FOUND;
  }

  u32Hash = yw__rime_fnv1a(acClean);
  for (u32Idx = 0u; u32Idx < pstSvc->u32FreqCount; u32Idx++)
  {
    if ((pstSvc->pu32FreqHashes[u32Idx] == u32Hash) &&
        (0 == strcmp(pstSvc->pstUserFreqs[u32Idx].acPinyin, acClean)) &&
        (0 == strcmp(pstSvc->pstUserFreqs[u32Idx].acText, pcText)))
    {
      uint32 u32Last = pstSvc->u32FreqCount - 1u;
      if (u32Idx != u32Last)
      {
        pstSvc->pstUserFreqs[u32Idx] = pstSvc->pstUserFreqs[u32Last];
        pstSvc->pu32FreqHashes[u32Idx] = pstSvc->pu32FreqHashes[u32Last];
      }
      memset(&pstSvc->pstUserFreqs[u32Last], 0, sizeof(pstSvc->pstUserFreqs[0]));
      pstSvc->pu32FreqHashes[u32Last] = 0u;
      pstSvc->u32FreqCount--;
      pstSvc->u8FreqDirty = 1u;
      return DM_SUCCESS;
    }
  }
  return DM_NOT_FOUND;
}

int yw_rime_svc_delete_candidate(dm_io yw_rime_svc_t *pstSvc, dm_in uint32 u32GlobalIdx,
                                 dm_in const char *pcText)
{
  RimeCandidateListIterator stIter;
  int iTarget = -1;
  uint32 u32Scan = 0u;

  if ((NULL == pstSvc) || (NULL == pstSvc->pstApi) || (0u == pstSvc->uSid) || (NULL == pcText) ||
      ('\0' == pcText[0]))
  {
    return DM_INVALID;
  }

  if ((YW_RIME_IDX_INVALID != u32GlobalIdx) && (NULL != pstSvc->pstApi->candidate_list_from_index))
  {
    memset(&stIter, 0, sizeof(stIter));
    if (pstSvc->pstApi->candidate_list_from_index(pstSvc->uSid, &stIter, (int)u32GlobalIdx))
    {
      if (pstSvc->pstApi->candidate_list_next(&stIter) && (NULL != stIter.candidate.text) &&
          (0 == strcmp(stIter.candidate.text, pcText)))
      {
        iTarget = stIter.index;
      }
      pstSvc->pstApi->candidate_list_end(&stIter);
    }
  }

  if ((iTarget < 0) && (NULL != pstSvc->pstApi->candidate_list_begin))
  {
    memset(&stIter, 0, sizeof(stIter));
    if (pstSvc->pstApi->candidate_list_begin(pstSvc->uSid, &stIter))
    {
      while ((u32Scan < YW__RIME_DEL_SCAN_LIMIT) && pstSvc->pstApi->candidate_list_next(&stIter))
      {
        u32Scan++;
        if ((NULL != stIter.candidate.text) && (0 == strcmp(stIter.candidate.text, pcText)))
        {
          iTarget = stIter.index;
          break;
        }
      }
      pstSvc->pstApi->candidate_list_end(&stIter);
    }
  }

  if (iTarget < 0)
  {
    return DM_NOT_FOUND;
  }
  if (RIME_API_AVAILABLE(pstSvc->pstApi, delete_candidate))
  {
    return pstSvc->pstApi->delete_candidate(pstSvc->uSid, (size_t)iTarget) ? DM_SUCCESS : DM_FAILD;
  }
  /* librime <= 1.10（如 Ubuntu 24.04 apt 源）无 delete_candidate API：先高亮目标槽再发 Shift+Delete
   */
  if (RIME_API_AVAILABLE(pstSvc->pstApi, highlight_candidate))
  {
    (void)pstSvc->pstApi->highlight_candidate(pstSvc->uSid, (size_t)iTarget);
  }
  return pstSvc->pstApi->process_key(pstSvc->uSid, 0xFFFF, 1) ? DM_SUCCESS : DM_UNSUPPORTED;
}

int yw_rime_svc_sync(dm_io yw_rime_svc_t *pstSvc)
{
  if (NULL == pstSvc)
  {
    return DM_INVALID;
  }
  yw__rime_save_top_words(pstSvc);
  yw__rime_save_user_freq(pstSvc);
  return DM_SUCCESS;
}
