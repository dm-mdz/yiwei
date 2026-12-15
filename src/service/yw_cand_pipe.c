/**
 ******************************************************************************
 * @file    yw_cand_pipe.c
 * @brief   统一 7 项候选分页、R-02 精确游标、PM-06/07/08 精准 Enter 与个人词库学习实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.cand"
#include "yw_cand_pipe.h"
#include "../common/yw_str_util.h"
#include "yw_cfg.h"
#include <dm.h>
#include <dm/log.h>
#include <dm/mem.h>

#include <string.h> /* memcpy / memset / strchr / strcmp / strlen / strncmp */

#define YW__CAND_MAX_PAGES 64u

#define YW__X11_BACKSPACE 0xFF08u
#define YW__X11_TAB 0xFF09u
#define YW__X11_RETURN 0xFF0Du
#define YW__X11_ESCAPE 0xFF1Bu
#define YW__X11_DELETE 0xFFFFu
#define YW__X11_LEFT 0xFF51u
#define YW__X11_UP 0xFF52u
#define YW__X11_RIGHT 0xFF53u
#define YW__X11_DOWN 0xFF54u
#define YW__X11_PAGE_UP 0xFF55u
#define YW__X11_PAGE_DOWN 0xFF56u
#define YW__X11_ISO_LEFT_TAB 0xFE20u
#define YW__X11_SPACE 0x0020u

#define YW__CAND_FORGET_MAX 8u

struct yw_cand_pipe
{
  yw_rime_svc_t *pstRime;
  yw_fix_ctx_t *pstFix;
  yw_rerank_ctx_t *pstRerank;
  yw_dict_kind_et eDictKind;

  uint32 u32PageGen;
  uint32 u32PageIdx;
  uint32 au32PageStartRaw[YW__CAND_MAX_PAGES + 1u];
  bool_t bHasNextPage;
  bool_t bFocusMoved;
  bool_t bLastWasDigit;

  uint8 u8CurCount;
  uint8 u8FocusIdx;
  uint8 u8Page0InjectedCnt;
  uint8 u8ForgottenCnt;
  char acRawCode[YW_PINYIN_HARD_MAX + 1u];
  char acSessionRaw[YW_PINYIN_HARD_MAX + 1u];
  char acForgottenRaw[YW_PINYIN_HARD_MAX + 1u];
  char acPreedit[256];
  char aacPage0Injected[YW_CAND_PAGE_SIZE][128];
  char aacForgotten[YW__CAND_FORGET_MAX][128];
  bool_t abCurFromUserFreq[YW_CAND_PAGE_SIZE];
  yw_cand_item_st astCurItems[YW_CAND_PAGE_SIZE];
};

static bool_t yw__cand_is_dup_item(dm_in const yw_cand_item_st *pstItems, dm_in uint8 u8Cnt,
                                   dm_in const char *pcText)
{
  uint8 u8I = 0u;

  for (u8I = 0u; u8I < u8Cnt; u8I++)
  {
    if (0 == strcmp(pstItems[u8I].acText, pcText))
    {
      return DM_TRUE;
    }
  }
  return DM_FALSE;
}

static void yw__cand_add_page0_injected(dm_io yw_cand_pipe_t *pstP, dm_in const char *pcText)
{
  uint8 u8I = 0u;

  if ((NULL == pcText) || ('\0' == pcText[0]) || (pstP->u8Page0InjectedCnt >= YW_CAND_PAGE_SIZE))
  {
    return;
  }
  for (u8I = 0u; u8I < pstP->u8Page0InjectedCnt; u8I++)
  {
    if (0 == strcmp(pstP->aacPage0Injected[u8I], pcText))
    {
      return;
    }
  }
  yw_str_copy(pstP->aacPage0Injected[pstP->u8Page0InjectedCnt],
                    sizeof(pstP->aacPage0Injected[0]), pcText);
  pstP->u8Page0InjectedCnt++;
  return;
}

static bool_t yw__cand_is_dup_injected(dm_in const yw_cand_pipe_t *pstP, dm_in const char *pcText)
{
  uint8 u8I = 0u;

  for (u8I = 0u; u8I < pstP->u8Page0InjectedCnt; u8I++)
  {
    if (0 == strcmp(pstP->aacPage0Injected[u8I], pcText))
    {
      return DM_TRUE;
    }
  }
  return DM_FALSE;
}

static bool_t yw__cand_is_url_or_email_raw(dm_in const char *pcRaw)
{
  if ((NULL == pcRaw) || ('\0' == pcRaw[0]))
  {
    return DM_FALSE;
  }
  if ((NULL != strchr(pcRaw, ':')) || (NULL != strchr(pcRaw, '@')) ||
      (NULL != strchr(pcRaw, '.')) || (0 == strcmp(pcRaw, "www")) || (0 == strcmp(pcRaw, "http")) ||
      (0 == strcmp(pcRaw, "https")) || (0 == strcmp(pcRaw, "ftp")))
  {
    return DM_TRUE;
  }
  return DM_FALSE;
}

static bool_t yw__cand_is_clean_pinyin_raw(dm_in const char *pcRaw)
{
  size_t uIdx = 0u;
  bool_t bHasAlpha = DM_FALSE;

  if ((NULL == pcRaw) || ('\0' == pcRaw[0]) || (DM_TRUE == yw__cand_is_url_or_email_raw(pcRaw)))
  {
    return DM_FALSE;
  }
  for (uIdx = 0u; '\0' != pcRaw[uIdx]; uIdx++)
  {
    char cCh = pcRaw[uIdx];
    if ((cCh >= 'a') && (cCh <= 'z'))
    {
      bHasAlpha = DM_TRUE;
      continue;
    }
    if ((' ' == cCh) || ('\'' == cCh))
    {
      continue;
    }
    return DM_FALSE;
  }
  return bHasAlpha;
}

static uint32 yw__cand_find_in_rime_win(dm_in const yw_rime_snap_st *pstW, dm_in const char *pcText)
{
  uint8 u8I = 0u;

  for (u8I = 0u; u8I < pstW->u8CandCount; u8I++)
  {
    if (0 == strcmp(pstW->astCands[u8I].acText, pcText))
    {
      return pstW->astCands[u8I].u32GlobalIdx;
    }
  }
  return YW_RIME_IDX_INVALID;
}

static void yw__cand_mark_forgotten(dm_io yw_cand_pipe_t *pstP, dm_in const char *pcRaw,
                                    dm_in const char *pcText)
{
  uint8 u8I = 0u;

  if ((NULL == pcRaw) || ('\0' == pcRaw[0]) || (NULL == pcText) || ('\0' == pcText[0]))
  {
    return;
  }
  if (0 != strcmp(pstP->acForgottenRaw, pcRaw))
  {
    yw_str_copy(pstP->acForgottenRaw, sizeof(pstP->acForgottenRaw), pcRaw);
    pstP->u8ForgottenCnt = 0u;
    memset(pstP->aacForgotten, 0, sizeof(pstP->aacForgotten));
  }
  for (u8I = 0u; u8I < pstP->u8ForgottenCnt; u8I++)
  {
    if (0 == strcmp(pstP->aacForgotten[u8I], pcText))
    {
      return;
    }
  }
  if (pstP->u8ForgottenCnt < YW__CAND_FORGET_MAX)
  {
    yw_str_copy(pstP->aacForgotten[pstP->u8ForgottenCnt], sizeof(pstP->aacForgotten[0]),
                      pcText);
    pstP->u8ForgottenCnt++;
  }
  return;
}

static bool_t yw__cand_is_forgotten(dm_in const yw_cand_pipe_t *pstP, dm_in const char *pcRaw,
                                    dm_in const char *pcText)
{
  uint8 u8I = 0u;

  if ((0u == pstP->u8ForgottenCnt) || (NULL == pcRaw) || (NULL == pcText) ||
      (0 != strcmp(pstP->acForgottenRaw, pcRaw)))
  {
    return DM_FALSE;
  }
  for (u8I = 0u; u8I < pstP->u8ForgottenCnt; u8I++)
  {
    if (0 == strcmp(pstP->aacForgotten[u8I], pcText))
    {
      return DM_TRUE;
    }
  }
  return DM_FALSE;
}

static void yw__cand_clear_state(dm_io yw_cand_pipe_t *pstP)
{
  pstP->u32PageIdx = 0u;
  pstP->au32PageStartRaw[0] = 0u;
  pstP->au32PageStartRaw[1] = 0u;
  pstP->bHasNextPage = DM_FALSE;
  pstP->bFocusMoved = DM_FALSE;
  pstP->u8CurCount = 0u;
  pstP->u8FocusIdx = 0u;
  pstP->u8Page0InjectedCnt = 0u;
  pstP->u8ForgottenCnt = 0u;
  pstP->acRawCode[0] = '\0';
  pstP->acSessionRaw[0] = '\0';
  pstP->acForgottenRaw[0] = '\0';
  pstP->acPreedit[0] = '\0';
  memset(pstP->aacPage0Injected, 0, sizeof(pstP->aacPage0Injected));
  memset(pstP->aacForgotten, 0, sizeof(pstP->aacForgotten));
  memset(pstP->abCurFromUserFreq, 0, sizeof(pstP->abCurFromUserFreq));
  memset(pstP->astCurItems, 0, sizeof(pstP->astCurItems));
  return;
}

static void yw__cand_emit_page(dm_in const yw_cand_pipe_t *pstP, dm_in bool_t bHandled,
                               dm_in const char *pcCommit, dm_out yw_cand_page_st *pstOut)
{
  memset(pstOut, 0, sizeof(*pstOut));
  pstOut->bHandled = bHandled;
  pstOut->u32PageGen = pstP->u32PageGen;
  pstOut->u8Count = pstP->u8CurCount;
  pstOut->u8FocusIdx = (pstP->u8CurCount > 0u) ? pstP->u8FocusIdx : 0u;
  pstOut->bClearCand =
      ((0u == pstP->u8CurCount) && ('\0' == pstP->acPreedit[0])) ? DM_TRUE : DM_FALSE;
  if (NULL != pcCommit)
  {
    yw_str_copy(pstOut->acCommit, sizeof(pstOut->acCommit), pcCommit);
  }
  yw_str_copy(pstOut->acPreedit, sizeof(pstOut->acPreedit), pstP->acPreedit);
  if (pstP->u8CurCount > 0u)
  {
    memcpy(pstOut->astItems, pstP->astCurItems, (size_t)pstP->u8CurCount * sizeof(yw_cand_item_st));
  }
  return;
}

static void yw__cand_resolve_fix_text(dm_io yw_cand_pipe_t *pstP, dm_in const yw_rime_snap_st *pstW,
                                      dm_io yw_fix_result_st *pstFix)
{
  char acLookup[128];
  uint8 u8I = 0u;

  if (DM_FALSE == pstFix->bFound)
  {
    return;
  }
  acLookup[0] = '\0';
  if ((DM_SUCCESS ==
       yw_rime_svc_lookup_top1(pstP->pstRime, pstFix->acFixedPinyin, acLookup, sizeof(acLookup))) &&
      ('\0' != acLookup[0]))
  {
    yw_str_copy(pstFix->acText, sizeof(pstFix->acText), acLookup);
  }
  if ('\0' == pstFix->acText[0])
  {
    pstFix->bFound = DM_FALSE;
    return;
  }
  /* 与 Rime 首屏 7 项去重（对齐旧版 yw_rime.c:129-130，避免重复项） */
  for (u8I = 0u; (u8I < pstW->u8CandCount) && (u8I < YW_CAND_PAGE_SIZE); u8I++)
  {
    if (0 == strcmp(pstW->astCands[u8I].acText, pstFix->acText))
    {
      pstFix->bFound = DM_FALSE;
      return;
    }
  }
  return;
}

static void yw__cand_push_user_freq(dm_io yw_cand_pipe_t *pstP, dm_in const yw_rime_snap_st *pstW,
                                    dm_in const char *pcText, dm_io uint8 *pu8Cnt)
{
  uint8 u8Slot = *pu8Cnt;

  if ((u8Slot >= YW_CAND_PAGE_SIZE) ||
      (DM_TRUE == yw__cand_is_dup_item(pstP->astCurItems, u8Slot, pcText)))
  {
    return;
  }
  pstP->astCurItems[u8Slot].eKind = YW_CAND_KIND_RIME;
  pstP->astCurItems[u8Slot].u32RawGlobalIdx = yw__cand_find_in_rime_win(pstW, pcText);
  yw_str_copy(pstP->astCurItems[u8Slot].acText, sizeof(pstP->astCurItems[0].acText), pcText);
  yw_str_copy(pstP->astCurItems[u8Slot].acPinyin, sizeof(pstP->astCurItems[0].acPinyin),
                    pstW->acRawCode);
  pstP->abCurFromUserFreq[u8Slot] = DM_TRUE;
  yw__cand_add_page0_injected(pstP, pcText);
  *pu8Cnt = (uint8)(u8Slot + 1u);
  return;
}

static void yw__cand_build_page0(dm_io yw_cand_pipe_t *pstP, dm_in const yw_rime_snap_st *pstW)
{
  yw_rerank_result_st stSent;
  yw_fix_result_st stFix;
  yw_rime_freq_hit_st astFreqHits[YW_CAND_PAGE_SIZE];
  uint8 u8FreqCnt = 0u;
  uint8 u8FreqIdx = 0u;
  uint8 u8Cnt = 0u;
  uint8 u8RawIdx = 0u;
  uint32 u32NextRaw = 0u;

  memset(&stSent, 0, sizeof(stSent));
  memset(&stFix, 0, sizeof(stFix));
  memset(astFreqHits, 0, sizeof(astFreqHits));
  pstP->u32PageIdx = 0u;
  pstP->au32PageStartRaw[0] = 0u;
  pstP->u8FocusIdx = 0u;
  pstP->bFocusMoved = DM_FALSE;
  pstP->u8Page0InjectedCnt = 0u;
  memset(pstP->aacPage0Injected, 0, sizeof(pstP->aacPage0Injected));
  memset(pstP->abCurFromUserFreq, 0, sizeof(pstP->abCurFromUserFreq));
  yw_str_copy(pstP->acRawCode, sizeof(pstP->acRawCode), pstW->acRawCode);
  yw_str_copy(pstP->acPreedit, sizeof(pstP->acPreedit), pstW->acPreedit);

  if ('\0' != pstW->acRawCode[0])
  {
    if (DM_TRUE == yw__cand_is_clean_pinyin_raw(pstW->acRawCode))
    {
      yw_str_copy(pstP->acSessionRaw, sizeof(pstP->acSessionRaw), pstW->acRawCode);
    }
    else
    {
      pstP->acSessionRaw[0] = '\0';
    }
  }

  if ((0 == pstW->i32SelStart) && (pstW->u8CandCount > 0u) && ('\0' != pstW->acRawCode[0]))
  {
    if (DM_TRUE == yw__cand_is_clean_pinyin_raw(pstW->acRawCode))
    {
      (void)yw_rime_svc_freq_query(pstP->pstRime, pstW->acRawCode, astFreqHits, YW_CAND_PAGE_SIZE,
                                   &u8FreqCnt);
    }
    /* 有个人词频匹配时不让静态整句 stSent 反客为主；无个人记录时保持原 COMPACT 行为 */
    if ((0u == u8FreqCnt) && (YW_DICT_COMPACT == pstP->eDictKind) && (NULL != pstP->pstRerank))
    {
      (void)yw_rerank_build(pstP->pstRerank, pstW->acRawCode, pstW, &stSent);
    }
    if (NULL != pstP->pstFix)
    {
      (void)yw_fix_suggest(pstP->pstFix, pstW->acRawCode, pstW->astCands[0].acText, &stFix);
      yw__cand_resolve_fix_text(pstP, pstW, &stFix);
    }
  }

  /* 槽 0：个人高频词优先（hits DESC, last_seq DESC）；否则小词库整句；否则 Rime[0] */
  if (u8FreqCnt > 0u)
  {
    yw__cand_push_user_freq(pstP, pstW, astFreqHits[0].acText, &u8Cnt);
    u8FreqIdx = 1u;
  }
  else if (DM_TRUE == stSent.bFound)
  {
    pstP->astCurItems[u8Cnt].eKind = YW_CAND_KIND_SENT;
    pstP->astCurItems[u8Cnt].u32RawGlobalIdx = YW_RIME_IDX_INVALID;
    yw_str_copy(pstP->astCurItems[u8Cnt].acText, sizeof(pstP->astCurItems[0].acText),
                      stSent.acSentence);
    yw_str_copy(pstP->astCurItems[u8Cnt].acPinyin, sizeof(pstP->astCurItems[0].acPinyin),
                      stSent.acPinyin);
    yw__cand_add_page0_injected(pstP, stSent.acSentence);
    u8Cnt++;
  }
  else if (pstW->u8CandCount > 0u)
  {
    while (u8RawIdx < pstW->u8CandCount)
    {
      const yw_rime_cand_st *pstC = &pstW->astCands[u8RawIdx];
      u32NextRaw = pstC->u32GlobalIdx + 1u;
      u8RawIdx++;
      if (DM_TRUE == yw__cand_is_forgotten(pstP, pstP->acRawCode, pstC->acText))
      {
        continue;
      }
      pstP->astCurItems[u8Cnt].eKind = YW_CAND_KIND_RIME;
      pstP->astCurItems[u8Cnt].u32RawGlobalIdx = pstC->u32GlobalIdx;
      yw_str_copy(pstP->astCurItems[u8Cnt].acText, sizeof(pstP->astCurItems[0].acText),
                        pstC->acText);
      pstP->astCurItems[u8Cnt].acPinyin[0] = '\0';
      u8Cnt++;
      break;
    }
  }

  /* 槽 1：高置信纠错插第 2 位，永不抢首位 */
  if ((DM_TRUE == stFix.bFound) && (u8Cnt < YW_CAND_PAGE_SIZE) &&
      (DM_FALSE == yw__cand_is_dup_item(pstP->astCurItems, u8Cnt, stFix.acText)))
  {
    pstP->astCurItems[u8Cnt].eKind = YW_CAND_KIND_FIX;
    pstP->astCurItems[u8Cnt].u32RawGlobalIdx = YW_RIME_IDX_INVALID;
    yw_str_copy(pstP->astCurItems[u8Cnt].acText, sizeof(pstP->astCurItems[0].acText),
                      stFix.acText);
    yw_str_copy(pstP->astCurItems[u8Cnt].acPinyin, sizeof(pstP->astCurItems[0].acPinyin),
                      stFix.acFixedPinyin);
    yw__cand_add_page0_injected(pstP, stFix.acText);
    u8Cnt++;
  }

  /* 其余个人高频词按序紧随其后 */
  while ((u8Cnt < YW_CAND_PAGE_SIZE) && (u8FreqIdx < u8FreqCnt))
  {
    yw__cand_push_user_freq(pstP, pstW, astFreqHits[u8FreqIdx].acText, &u8Cnt);
    u8FreqIdx++;
  }

  /* 其余槽位：按序填满 7 项，同步推进 R-02 精确原始游标 u32NextRaw */
  while ((u8Cnt < YW_CAND_PAGE_SIZE) && (u8RawIdx < pstW->u8CandCount))
  {
    const yw_rime_cand_st *pstC = &pstW->astCands[u8RawIdx];
    u32NextRaw = pstC->u32GlobalIdx + 1u;
    u8RawIdx++;
    if ((DM_TRUE == yw__cand_is_forgotten(pstP, pstP->acRawCode, pstC->acText)) ||
        (DM_TRUE == yw__cand_is_dup_item(pstP->astCurItems, u8Cnt, pstC->acText)))
    {
      continue;
    }
    pstP->astCurItems[u8Cnt].eKind = YW_CAND_KIND_RIME;
    pstP->astCurItems[u8Cnt].u32RawGlobalIdx = pstC->u32GlobalIdx;
    yw_str_copy(pstP->astCurItems[u8Cnt].acText, sizeof(pstP->astCurItems[0].acText),
                      pstC->acText);
    pstP->astCurItems[u8Cnt].acPinyin[0] = '\0';
    pstP->abCurFromUserFreq[u8Cnt] = DM_FALSE;
    u8Cnt++;
  }

  pstP->u8CurCount = u8Cnt;
  pstP->au32PageStartRaw[1] = u32NextRaw;
  pstP->bHasNextPage =
      ((u8RawIdx < pstW->u8CandCount) || (DM_TRUE == pstW->bHasMore)) ? DM_TRUE : DM_FALSE;
  pstP->u32PageGen++;
  return;
}

static int yw__cand_load_page_n(dm_io yw_cand_pipe_t *pstP, dm_in uint32 u32PageIdx)
{
  yw_rime_snap_st stW;
  uint32 u32Start = 0u;
  uint8 u8Cnt = 0u;
  uint8 u8RawIdx = 0u;
  uint32 u32NextRaw = 0u;
  int iRc = DM_SUCCESS;

  if (0u == u32PageIdx)
  {
    iRc = yw_rime_svc_fetch_window(pstP->pstRime, 0u, YW_RIME_WINDOW_MAX, &stW);
    if (DM_SUCCESS != iRc)
    {
      return iRc;
    }
    yw__cand_build_page0(pstP, &stW);
    return DM_SUCCESS;
  }
  if (u32PageIdx >= YW__CAND_MAX_PAGES)
  {
    return DM_RANGE;
  }

  u32Start = pstP->au32PageStartRaw[u32PageIdx];
  iRc = yw_rime_svc_fetch_window(pstP->pstRime, u32Start, YW_RIME_WINDOW_MAX, &stW);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  u32NextRaw = u32Start;

  while ((u8Cnt < YW_CAND_PAGE_SIZE) && (u8RawIdx < stW.u8CandCount))
  {
    const yw_rime_cand_st *pstC = &stW.astCands[u8RawIdx];
    u32NextRaw = pstC->u32GlobalIdx + 1u;
    u8RawIdx++;
    if ((DM_TRUE == yw__cand_is_forgotten(pstP, pstP->acRawCode, pstC->acText)) ||
        (DM_TRUE == yw__cand_is_dup_injected(pstP, pstC->acText)) ||
        (DM_TRUE == yw__cand_is_dup_item(pstP->astCurItems, u8Cnt, pstC->acText)))
    {
      continue;
    }
    pstP->astCurItems[u8Cnt].eKind = YW_CAND_KIND_RIME;
    pstP->astCurItems[u8Cnt].u32RawGlobalIdx = pstC->u32GlobalIdx;
    yw_str_copy(pstP->astCurItems[u8Cnt].acText, sizeof(pstP->astCurItems[0].acText),
                      pstC->acText);
    pstP->astCurItems[u8Cnt].acPinyin[0] = '\0';
    u8Cnt++;
  }
  if (0u == u8Cnt)
  {
    return DM_NOT_FOUND;
  }

  pstP->u32PageIdx = u32PageIdx;
  pstP->u8CurCount = u8Cnt;
  pstP->u8FocusIdx = 0u;
  pstP->bFocusMoved = DM_FALSE;
  memset(pstP->abCurFromUserFreq, 0, sizeof(pstP->abCurFromUserFreq));
  pstP->au32PageStartRaw[u32PageIdx + 1u] = u32NextRaw;
  pstP->bHasNextPage =
      ((u8RawIdx < stW.u8CandCount) || (DM_TRUE == stW.bHasMore)) ? DM_TRUE : DM_FALSE;
  pstP->u32PageGen++;
  return DM_SUCCESS;
}

static int yw__cand_commit_item(dm_io yw_cand_pipe_t *pstP, dm_in uint8 u8Idx,
                                dm_out yw_cand_page_st *pstOut)
{
  yw_cand_item_st stItem;
  yw_rime_snap_st stSnap;
  char acSessPy[YW_PINYIN_HARD_MAX + 1u];
  bool_t bFromUserFreq = DM_FALSE;
  const char *pcLearnPy = NULL;
  int iRc = DM_SUCCESS;

  if (u8Idx >= pstP->u8CurCount)
  {
    return DM_RANGE;
  }
  stItem = pstP->astCurItems[u8Idx];
  bFromUserFreq = pstP->abCurFromUserFreq[u8Idx];
  yw_str_copy(acSessPy, sizeof(acSessPy), pstP->acSessionRaw);

  /* 个人词频提权候选：若同文本在 Rime 窗口则先走原生选词同步更新 userdb，否则直出并学习 */
  if (DM_TRUE == bFromUserFreq)
  {
    pcLearnPy = ('\0' != acSessPy[0]) ? acSessPy : stItem.acPinyin;
    if (YW_RIME_IDX_INVALID != stItem.u32RawGlobalIdx)
    {
      iRc = yw_rime_svc_select_global(pstP->pstRime, stItem.u32RawGlobalIdx, &stSnap);
      if ((DM_SUCCESS == iRc) && (DM_FALSE == stSnap.bComposing) &&
          (0 == strcmp(stSnap.acCommit, stItem.acText)))
      {
        (void)yw_rime_svc_freq_record(pstP->pstRime, pcLearnPy, stSnap.acCommit);
        yw__cand_clear_state(pstP);
        pstP->u32PageGen++;
        yw__cand_emit_page(pstP, DM_TRUE, stSnap.acCommit, pstOut);
        return DM_SUCCESS;
      }
    }
    (void)yw_rime_svc_learn_phrase(pstP->pstRime, stItem.acText, pcLearnPy);
    (void)yw_rime_svc_freq_record(pstP->pstRime, pcLearnPy, stItem.acText);
    (void)yw_rime_svc_clear(pstP->pstRime);
    yw__cand_clear_state(pstP);
    pstP->u32PageGen++;
    yw__cand_emit_page(pstP, DM_TRUE, stItem.acText, pstOut);
    return DM_SUCCESS;
  }

  if (YW_CAND_KIND_RIME == stItem.eKind)
  {
    iRc = yw_rime_svc_select_global(pstP->pstRime, stItem.u32RawGlobalIdx, &stSnap);
    if (DM_SUCCESS != iRc)
    {
      return iRc;
    }
    if (DM_TRUE == stSnap.bComposing)
    {
      yw__cand_build_page0(pstP, &stSnap);
      if (('\0' == pstP->acSessionRaw[0]) && ('\0' != acSessPy[0]))
      {
        yw_str_copy(pstP->acSessionRaw, sizeof(pstP->acSessionRaw), acSessPy);
      }
    }
    else
    {
      if (('\0' != acSessPy[0]) && ('\0' != stSnap.acCommit[0]))
      {
        (void)yw_rime_svc_freq_record(pstP->pstRime, acSessPy, stSnap.acCommit);
      }
      yw__cand_clear_state(pstP);
      pstP->u32PageGen++;
    }
    yw__cand_emit_page(pstP, DM_TRUE, stSnap.acCommit, pstOut);
    return DM_SUCCESS;
  }

  /* 统一学习路径（根治 PM-07）：YW_CAND_KIND_FIX 与 YW_CAND_KIND_SENT 全部入库并记频 */
  (void)yw_rime_svc_learn_phrase(pstP->pstRime, stItem.acText, stItem.acPinyin);
  if (YW_CAND_KIND_FIX == stItem.eKind)
  {
    pcLearnPy = stItem.acPinyin;
  }
  else
  {
    pcLearnPy = ('\0' != acSessPy[0]) ? acSessPy : stItem.acPinyin;
  }
  if ('\0' != pcLearnPy[0])
  {
    (void)yw_rime_svc_freq_record(pstP->pstRime, pcLearnPy, stItem.acText);
  }
  (void)yw_rime_svc_clear(pstP->pstRime);
  yw__cand_clear_state(pstP);
  pstP->u32PageGen++;
  yw__cand_emit_page(pstP, DM_TRUE, stItem.acText, pstOut);
  return DM_SUCCESS;
}

static int yw__cand_forget_highlighted(dm_io yw_cand_pipe_t *pstP, dm_out yw_cand_page_st *pstOut)
{
  yw_cand_item_st stItem;
  char acDelPy[YW_PINYIN_HARD_MAX + 1u];
  uint32 u32OldPage = pstP->u32PageIdx;
  uint8 u8OldFocus = pstP->u8FocusIdx;
  uint32 u32P = 0u;

  if (pstP->u8FocusIdx >= pstP->u8CurCount)
  {
    yw__cand_emit_page(pstP, DM_TRUE, "", pstOut);
    return DM_SUCCESS;
  }
  stItem = pstP->astCurItems[pstP->u8FocusIdx];
  yw_str_copy(acDelPy, sizeof(acDelPy), pstP->acRawCode);

  if ('\0' != acDelPy[0])
  {
    (void)yw_rime_svc_freq_delete(pstP->pstRime, acDelPy, stItem.acText);
  }
  if (('\0' != stItem.acPinyin[0]) && (0 != strcmp(stItem.acPinyin, acDelPy)))
  {
    (void)yw_rime_svc_freq_delete(pstP->pstRime, stItem.acPinyin, stItem.acText);
  }
  (void)yw_rime_svc_delete_candidate(pstP->pstRime, stItem.u32RawGlobalIdx, stItem.acText);
  yw__cand_mark_forgotten(pstP, acDelPy, stItem.acText);

  if (DM_SUCCESS == yw__cand_load_page_n(pstP, 0u))
  {
    for (u32P = 1u; u32P <= u32OldPage; u32P++)
    {
      if ((DM_FALSE == pstP->bHasNextPage) || (DM_SUCCESS != yw__cand_load_page_n(pstP, u32P)))
      {
        break;
      }
    }
    if (pstP->u8CurCount > 0u)
    {
      pstP->u8FocusIdx =
          (u8OldFocus < pstP->u8CurCount) ? u8OldFocus : (uint8)(pstP->u8CurCount - 1u);
      pstP->bFocusMoved = (pstP->u8FocusIdx > 0u) ? DM_TRUE : DM_FALSE;
    }
  }
  yw__cand_emit_page(pstP, DM_TRUE, "", pstOut);
  return DM_SUCCESS;
}

static int yw__cand_handle_composing_key(dm_io yw_cand_pipe_t *pstP, dm_in uint32 u32Key,
                                         dm_in uint32 u32Mods, dm_out yw_cand_page_st *pstOut,
                                         dm_out bool_t *pbIntercepted)
{
  bool_t bShift = (0u != (u32Mods & YW_MOD_SHIFT)) ? DM_TRUE : DM_FALSE;
  bool_t bNoMod = (0u == u32Mods) ? DM_TRUE : DM_FALSE;
  char acRaw[YW_PINYIN_HARD_MAX + 1u];

  *pbIntercepted = DM_FALSE;
  if ((0u == pstP->u8CurCount) && ('\0' == pstP->acPreedit[0]))
  {
    return DM_SUCCESS;
  }

  /* Enter 精确规则（PM-08）：未移高亮上屏原始英文拼音；移过高亮按统一路径上屏中文并入个人库 */
  if ((YW__X11_RETURN == u32Key) && (DM_TRUE == bNoMod))
  {
    *pbIntercepted = DM_TRUE;
    if ((0u == pstP->u8FocusIdx) && (DM_FALSE == pstP->bFocusMoved))
    {
      (void)yw_cand_pipe_commit_raw_and_clear(pstP, acRaw, sizeof(acRaw));
      yw__cand_emit_page(pstP, DM_TRUE, acRaw, pstOut);
      return DM_SUCCESS;
    }
    if (pstP->u8CurCount > 0u)
    {
      return yw__cand_commit_item(pstP, pstP->u8FocusIdx, pstOut);
    }
    (void)yw_cand_pipe_commit_raw_and_clear(pstP, acRaw, sizeof(acRaw));
    yw__cand_emit_page(pstP, DM_TRUE, acRaw, pstOut);
    return DM_SUCCESS;
  }

  if ((YW__X11_ESCAPE == u32Key) && (DM_TRUE == bNoMod))
  {
    *pbIntercepted = DM_TRUE;
    (void)yw_rime_svc_clear(pstP->pstRime);
    yw__cand_clear_state(pstP);
    pstP->u32PageGen++;
    yw__cand_emit_page(pstP, DM_TRUE, "", pstOut);
    return DM_SUCCESS;
  }

  if (0u == pstP->u8CurCount)
  {
    return DM_SUCCESS;
  }

  /* Shift+Backspace / Shift+Delete：删除当前高亮误记词并原地刷新候选，不清空拼音 */
  if ((YW_MOD_SHIFT == u32Mods) && ((YW__X11_BACKSPACE == u32Key) || (YW__X11_DELETE == u32Key)))
  {
    *pbIntercepted = DM_TRUE;
    return yw__cand_forget_highlighted(pstP, pstOut);
  }

  if ((YW__X11_SPACE == u32Key) && (DM_TRUE == bNoMod))
  {
    *pbIntercepted = DM_TRUE;
    return yw__cand_commit_item(pstP, pstP->u8FocusIdx, pstOut);
  }
  if ((DM_TRUE == bNoMod) && (u32Key >= (uint32)'1') && (u32Key <= (uint32)'7'))
  {
    uint8 u8Idx = (uint8)(u32Key - (uint32)'1');
    if (u8Idx < pstP->u8CurCount)
    {
      *pbIntercepted = DM_TRUE;
      return yw__cand_commit_item(pstP, u8Idx, pstOut);
    }
  }
  if (((YW__X11_RIGHT == u32Key) && (DM_TRUE == bNoMod)) ||
      ((YW__X11_TAB == u32Key) && (DM_FALSE == bShift)))
  {
    *pbIntercepted = DM_TRUE;
    if ((pstP->u8FocusIdx + 1u) < pstP->u8CurCount)
    {
      pstP->u8FocusIdx++;
    }
    pstP->bFocusMoved = DM_TRUE;
    pstP->u32PageGen++;
    yw__cand_emit_page(pstP, DM_TRUE, "", pstOut);
    return DM_SUCCESS;
  }
  if (((YW__X11_LEFT == u32Key) && (DM_TRUE == bNoMod)) || (YW__X11_ISO_LEFT_TAB == u32Key) ||
      ((YW__X11_TAB == u32Key) && (DM_TRUE == bShift)))
  {
    *pbIntercepted = DM_TRUE;
    if (pstP->u8FocusIdx > 0u)
    {
      pstP->u8FocusIdx--;
    }
    pstP->bFocusMoved = DM_TRUE;
    pstP->u32PageGen++;
    yw__cand_emit_page(pstP, DM_TRUE, "", pstOut);
    return DM_SUCCESS;
  }

  /* 向下翻页 */
  if ((DM_TRUE == bNoMod) &&
      ((YW__X11_PAGE_DOWN == u32Key) || (YW__X11_DOWN == u32Key) || ((uint32)'=' == u32Key) ||
       ((uint32)']' == u32Key) ||
       (((uint32)'.' == u32Key) && (DM_FALSE == yw__cand_is_url_or_email_raw(pstP->acRawCode)))))
  {
    *pbIntercepted = DM_TRUE;
    if (DM_TRUE == pstP->bHasNextPage)
    {
      (void)yw__cand_load_page_n(pstP, pstP->u32PageIdx + 1u);
    }
    yw__cand_emit_page(pstP, DM_TRUE, "", pstOut);
    return DM_SUCCESS;
  }

  /* 向上翻页（逗号仅在 paging 态翻页；第 0 页逗号保留顶字上屏） */
  if ((DM_TRUE == bNoMod) &&
      ((YW__X11_PAGE_UP == u32Key) || (YW__X11_UP == u32Key) ||
       ((pstP->u32PageIdx > 0u) &&
        (((uint32)'-' == u32Key) || ((uint32)'[' == u32Key) || ((uint32)',' == u32Key)))))
  {
    *pbIntercepted = DM_TRUE;
    if (pstP->u32PageIdx > 0u)
    {
      (void)yw__cand_load_page_n(pstP, pstP->u32PageIdx - 1u);
    }
    yw__cand_emit_page(pstP, DM_TRUE, "", pstOut);
    return DM_SUCCESS;
  }

  /* 第 0 页逗号顶字上屏：若槽 0 为整句或个人高频提权词，则提交槽 0 并附加中文逗号 */
  if ((DM_TRUE == bNoMod) && ((uint32)',' == u32Key) && (0u == pstP->u32PageIdx) &&
      ((YW_CAND_KIND_SENT == pstP->astCurItems[0].eKind) ||
       (DM_TRUE == pstP->abCurFromUserFreq[0])))
  {
    size_t uCLen = 0u;
    *pbIntercepted = DM_TRUE;
    if (DM_SUCCESS != yw__cand_commit_item(pstP, 0u, pstOut))
    {
      return DM_FAILD;
    }
    uCLen = strlen(pstOut->acCommit);
    if ((uCLen + 4u) < sizeof(pstOut->acCommit))
    {
      memcpy(pstOut->acCommit + uCLen, "，", 4u);
    }
    return DM_SUCCESS;
  }
  return DM_SUCCESS;
}

int yw_cand_pipe_create(dm_in const yw_cand_pipe_opt_st *pstOpt, dm_out yw_cand_pipe_t **ppstOut)
{
  yw_cand_pipe_t *pstP = NULL;

  if ((NULL == pstOpt) || (NULL == pstOpt->pstRime) || (NULL == ppstOut))
  {
    return DM_INVALID;
  }
  *ppstOut = NULL;
  pstP = (yw_cand_pipe_t *)dm_calloc_tag(1u, sizeof(yw_cand_pipe_t), YW_MEM_TAG_CAND);
  if (NULL == pstP)
  {
    return DM_ALLOC;
  }
  pstP->pstRime = pstOpt->pstRime;
  pstP->pstFix = pstOpt->pstFix;
  pstP->pstRerank = pstOpt->pstRerank;
  pstP->eDictKind = (YW_DICT_LARGE == pstOpt->eDictKind) ? YW_DICT_LARGE : YW_DICT_COMPACT;
  pstP->u32PageGen = 1u;
  *ppstOut = pstP;
  return DM_SUCCESS;
}

void yw_cand_pipe_destroy(dm_io yw_cand_pipe_t *pstPipe)
{
  if (NULL == pstPipe)
  {
    return;
  }
  dm_free_tag(pstPipe);
  return;
}

void yw_cand_pipe_set_dict_kind(dm_io yw_cand_pipe_t *pstPipe, dm_in yw_dict_kind_et eKind)
{
  if (NULL == pstPipe)
  {
    return;
  }
  pstPipe->eDictKind = (YW_DICT_LARGE == eKind) ? YW_DICT_LARGE : YW_DICT_COMPACT;
  return;
}

int yw_cand_pipe_on_key(dm_io yw_cand_pipe_t *pstPipe, dm_in uint32 u32Keycode,
                        dm_in uint32 u32Mods, dm_out yw_cand_page_st *pstOut)
{
  bool_t bIntercepted = DM_FALSE;
  yw_rime_snap_st stSnap;
  int iRc = DM_SUCCESS;

  if ((NULL == pstPipe) || (NULL == pstOut))
  {
    return DM_INVALID;
  }
  memset(pstOut, 0, sizeof(*pstOut));

  /* 非组合态数字后接小数点直通英文（支持 3.14 等小数输入，TC-L1-04） */
  if ((0u == pstPipe->u8CurCount) && ('\0' == pstPipe->acPreedit[0]) && (0u == u32Mods))
  {
    if ((u32Keycode >= (uint32)'0') && (u32Keycode <= (uint32)'9'))
    {
      pstPipe->bLastWasDigit = DM_TRUE;
      pstOut->bHandled = DM_FALSE;
      pstOut->u32PageGen = pstPipe->u32PageGen;
      return DM_SUCCESS;
    }
    if (((uint32)'.' == u32Keycode) && (DM_TRUE == pstPipe->bLastWasDigit))
    {
      pstPipe->bLastWasDigit = DM_FALSE;
      pstOut->bHandled = DM_FALSE;
      pstOut->u32PageGen = pstPipe->u32PageGen;
      return DM_SUCCESS;
    }
    pstPipe->bLastWasDigit = DM_FALSE;
  }

  iRc = yw__cand_handle_composing_key(pstPipe, u32Keycode, u32Mods, pstOut, &bIntercepted);
  if ((DM_SUCCESS != iRc) || (DM_TRUE == bIntercepted))
  {
    return iRc;
  }

  iRc = yw_rime_svc_process_key(pstPipe->pstRime, u32Keycode, u32Mods, &stSnap);
  if (DM_SUCCESS != iRc)
  {
    if (YW_ERR_PINYIN_LIMIT == iRc)
    {
      yw__cand_emit_page(pstPipe, DM_TRUE, "", pstOut);
    }
    return iRc;
  }

  if (DM_TRUE == stSnap.bComposing)
  {
    yw__cand_build_page0(pstPipe, &stSnap);
  }
  else
  {
    yw__cand_clear_state(pstPipe);
    pstPipe->u32PageGen++;
  }
  yw__cand_emit_page(pstPipe, stSnap.bHandled, stSnap.acCommit, pstOut);
  return DM_SUCCESS;
}

int yw_cand_pipe_select(dm_io yw_cand_pipe_t *pstPipe, dm_in uint8 u8Idx, dm_in uint32 u32PageGen,
                        dm_out yw_cand_page_st *pstOut)
{
  if ((NULL == pstPipe) || (NULL == pstOut))
  {
    return DM_INVALID;
  }
  memset(pstOut, 0, sizeof(*pstOut));
  if (u32PageGen != pstPipe->u32PageGen)
  {
    return YW_ERR_STALE_PAGE;
  }
  return yw__cand_commit_item(pstPipe, u8Idx, pstOut);
}

int yw_cand_pipe_commit_raw_and_clear(dm_io yw_cand_pipe_t *pstPipe, dm_out char *pcCommitOut,
                                      dm_in size_t uCap)
{
  char acRaw[YW_PINYIN_HARD_MAX + 1u];

  if ((NULL == pstPipe) || (NULL == pcCommitOut) || (0u == uCap))
  {
    return DM_INVALID;
  }
  pcCommitOut[0] = '\0';
  acRaw[0] = '\0';
  (void)yw_rime_svc_raw_input(pstPipe->pstRime, acRaw, sizeof(acRaw));
  if ('\0' == acRaw[0])
  {
    yw_str_copy(acRaw, sizeof(acRaw), pstPipe->acRawCode);
  }
  yw_str_copy(pcCommitOut, uCap, acRaw);
  (void)yw_rime_svc_clear(pstPipe->pstRime);
  yw__cand_clear_state(pstPipe);
  pstPipe->u32PageGen++;
  return DM_SUCCESS;
}

void yw_cand_pipe_reset(dm_io yw_cand_pipe_t *pstPipe)
{
  if (NULL == pstPipe)
  {
    return;
  }
  (void)yw_rime_svc_clear(pstPipe->pstRime);
  yw__cand_clear_state(pstPipe);
  pstPipe->bLastWasDigit = DM_FALSE;
  pstPipe->u32PageGen++;
  return;
}

bool_t yw_cand_pipe_has_preedit(dm_in const yw_cand_pipe_t *pstPipe)
{
  if (NULL == pstPipe)
  {
    return DM_FALSE;
  }
  return ((pstPipe->u8CurCount > 0u) || ('\0' != pstPipe->acPreedit[0])) ? DM_TRUE : DM_FALSE;
}

uint32 yw_cand_pipe_page_no(dm_in const yw_cand_pipe_t *pstPipe)
{
  if (NULL == pstPipe)
  {
    return 0u;
  }
  return pstPipe->u32PageIdx;
}
