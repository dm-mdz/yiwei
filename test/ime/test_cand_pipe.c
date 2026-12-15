/**
 ******************************************************************************
 * @file    test_cand_pipe.c
 * @brief   覆盖 PM-06/PM-07/PM-08、R-02 深翻页无重复、TC-L1-06 64B 上限与 SLUB 零泄漏。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "service/yw_cand_pipe.h"
#include "service/yw_cfg.h"
#include "service/yw_fix.h"
#include "service/yw_rerank.h"
#include "service/yw_rime_svc.h"
#include <dm.h>
#include <dm/fs_util.h>
#include <dm/mem.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_iPass = 0;
static int g_iFail = 0;

static void check_cond(const char *pcName, int iOk, const char *pcDetail)
{
  if (iOk)
  {
    g_iPass++;
  }
  else
  {
    g_iFail++;
    fprintf(stderr, "FAIL: %s (%s)\n", pcName, (NULL != pcDetail) ? pcDetail : "");
  }
}

static int cmp_u64(const void *pvA, const void *pvB)
{
  uint64 u64A = *(const uint64 *)pvA;
  uint64 u64B = *(const uint64 *)pvB;
  if (u64A < u64B)
  {
    return -1;
  }
  if (u64A > u64B)
  {
    return 1;
  }
  return 0;
}

static void feed_pipe(yw_cand_pipe_t *pstPipe, const char *pcKeys, yw_cand_page_st *pstPage)
{
  const char *pcP = NULL;
  for (pcP = pcKeys; '\0' != *pcP; pcP++)
  {
    (void)yw_cand_pipe_on_key(pstPipe, (uint32)(uint8)*pcP, 0u, pstPage);
  }
}

static int find_item_idx_on_page(const yw_cand_page_st *pstPage, const char *pcText)
{
  uint8 u8I = 0u;
  for (u8I = 0u; u8I < pstPage->u8Count; u8I++)
  {
    if (0 == strcmp(pstPage->astItems[u8I].acText, pcText))
    {
      return (int)u8I;
    }
  }
  return -1;
}

static void compose_step_phrase(yw_cand_pipe_t *pstPipe, const char *pcPinyin, uint8 u8FirstChoice,
                                char *pcCommitOut, size_t uCap)
{
  yw_cand_page_st stPage;
  uint32 u32Guard = 0u;

  pcCommitOut[0] = '\0';
  feed_pipe(pstPipe, pcPinyin, &stPage);
  if (stPage.u8Count > 0u)
  {
    uint8 u8Pick = (u8FirstChoice < stPage.u8Count) ? u8FirstChoice : 0u;
    (void)yw_cand_pipe_select(pstPipe, u8Pick, stPage.u32PageGen, &stPage);
  }
  while ((u32Guard < 16u) && ('\0' == stPage.acCommit[0]) && (stPage.u8Count > 0u))
  {
    (void)yw_cand_pipe_select(pstPipe, 0u, stPage.u32PageGen, &stPage);
    u32Guard++;
  }
  if ('\0' != stPage.acCommit[0])
  {
    size_t uLen = strlen(stPage.acCommit);
    if (uLen >= uCap)
    {
      uLen = uCap - 1u;
    }
    if (uLen > 0u)
    {
      memcpy(pcCommitOut, stPage.acCommit, uLen);
    }
    pcCommitOut[uLen] = '\0';
  }
}

static void test_pm06_fix_no_leak(const char *pcFreqDict)
{
  yw_fix_ctx_t *pstFix = NULL;
  yw_fix_result_st stRes;
  static uint64 s_au64Ns[10000];
  const char *apcInputs[4] = {"shurfua", "shurifa", "shuurufa", "migtian"};
  const char *apcExpectPy[4] = {"shurufa", "shurufa", "shurufa", "mingtian"};
  uint32 u32I = 0u;
  uint64 u64P99Us = 0u;
  dm_mem_tag_stat_st stStat;

  check_cond("pm06: yw_fix_create", DM_SUCCESS == yw_fix_create(pcFreqDict, &pstFix), "");
  if (NULL == pstFix)
  {
    return;
  }

  /* 4 类拼错全命中：换位 / 邻键替换 / 叠字删除 / 漏键插入 */
  for (u32I = 0u; u32I < 4u; u32I++)
  {
    (void)yw_fix_suggest(pstFix, apcInputs[u32I], "", &stRes);
    check_cond(apcInputs[u32I],
               (DM_TRUE == stRes.bFound) && (0 == strcmp(stRes.acFixedPinyin, apcExpectPy[u32I])),
               stRes.acFixedPinyin);
  }

  /* 10,000 次压测 P99 < 3000 us */
  for (u32I = 0u; u32I < 10000u; u32I++)
  {
    uint64 u64T0 = dm_hrtime();
    (void)yw_fix_suggest(pstFix, apcInputs[u32I & 3u], "", &stRes);
    s_au64Ns[u32I] = dm_hrtime() - u64T0;
  }
  qsort(s_au64Ns, 10000u, sizeof(uint64), cmp_u64);
  u64P99Us = s_au64Ns[9900] / 1000u;
  printf("[test_pm06] 10,000 iters P99 = %llu us (limit < 3000 us)\n",
         (unsigned long long)u64P99Us);
  check_cond("pm06: P99 < 3000 us", u64P99Us < 3000u, "");

  /* >40B 旁路 */
  (void)yw_fix_suggest(pstFix, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "", &stRes);
  check_cond("pm06: >40B bypass", DM_FALSE == stRes.bFound, "");

  yw_fix_destroy(pstFix);
  dm_mem_tag_stat(YW_MEM_TAG_FIX, &stStat);
  check_cond("pm06: YW_MEM_TAG_FIX u64LiveBlocks == 0", 0u == stStat.u64LiveBlocks, "");
}

static void test_pm07_sentence_learn(const char *pcSharedDir, const char *pcUserDir,
                                     const char *pcFreqDict)
{
  yw_rime_opt_st stROpt;
  yw_cand_pipe_opt_st stPOpt;
  yw_rime_svc_t *pstRime = NULL;
  yw_fix_ctx_t *pstFix = NULL;
  yw_rerank_ctx_t *pstRerank = NULL;
  yw_cand_pipe_t *pstPipe = NULL;
  yw_cand_page_st stPage;
  yw_rime_snap_st stSnap;

  memset(&stROpt, 0, sizeof(stROpt));
  stROpt.pcSharedDataDir = pcSharedDir;
  stROpt.pcUserDataDir = pcUserDir;
  stROpt.pcSchemaID = "yiwei";

  check_cond("pm07: open rime #1", DM_SUCCESS == yw_rime_svc_open(&stROpt, &pstRime), "");
  check_cond("pm07: create fix", DM_SUCCESS == yw_fix_create(pcFreqDict, &pstFix), "");
  check_cond("pm07: create rerank", DM_SUCCESS == yw_rerank_create(pcFreqDict, &pstRerank), "");

  memset(&stPOpt, 0, sizeof(stPOpt));
  stPOpt.pstRime = pstRime;
  stPOpt.pstFix = pstFix;
  stPOpt.pstRerank = pstRerank;
  stPOpt.eDictKind = YW_DICT_COMPACT;
  check_cond("pm07: create pipe", DM_SUCCESS == yw_cand_pipe_create(&stPOpt, &pstPipe), "");

  /* 小词库模式：输入 haikeyiba，槽 0 为整句「还可以吧」，空格选中写入 pinyin_simp.userdb */
  feed_pipe(pstPipe, "haikeyiba", &stPage);
  check_cond("pm07: compact slot0 is SENT",
             (stPage.u8Count > 0u) && (YW_CAND_KIND_SENT == stPage.astItems[0].eKind) &&
                 (0 == strcmp(stPage.astItems[0].acText, "还可以吧")),
             (stPage.u8Count > 0u) ? stPage.astItems[0].acText : "");

  (void)yw_cand_pipe_on_key(pstPipe, ' ', 0u, &stPage);
  check_cond("pm07: commit sentence", 0 == strcmp(stPage.acCommit, "还可以吧"), stPage.acCommit);

  /* 完全重启 Rime 引擎并切至 YW_DICT_LARGE（彻底旁路 yw_rerank） */
  yw_cand_pipe_destroy(pstPipe);
  yw_rerank_destroy(pstRerank);
  yw_fix_destroy(pstFix);
  yw_rime_svc_close(pstRime);
  pstPipe = NULL;
  pstRerank = NULL;
  pstFix = NULL;
  pstRime = NULL;

  check_cond("pm07: reopen rime #2", DM_SUCCESS == yw_rime_svc_open(&stROpt, &pstRime), "");
  check_cond("pm07: create rerank #2", DM_SUCCESS == yw_rerank_create(pcFreqDict, &pstRerank), "");
  stPOpt.pstRime = pstRime;
  stPOpt.pstFix = NULL;
  stPOpt.pstRerank = pstRerank;
  stPOpt.eDictKind = YW_DICT_LARGE;
  check_cond("pm07: create pipe LARGE", DM_SUCCESS == yw_cand_pipe_create(&stPOpt, &pstPipe), "");

  /* 重敲 haikeyiba：YW_DICT_LARGE 严禁触发 YW_CAND_KIND_SENT，且 Rime 个人库已将其置顶为槽 0 */
  feed_pipe(pstPipe, "haikeyiba", &stPage);
  check_cond("pm07: LARGE bypasses yw_rerank",
             (stPage.u8Count > 0u) && (YW_CAND_KIND_RIME == stPage.astItems[0].eKind), "");
  check_cond("pm07: persisted in pinyin_simp.userdb as top1",
             (stPage.u8Count > 0u) && (0 == strcmp(stPage.astItems[0].acText, "还可以吧")),
             (stPage.u8Count > 0u) ? stPage.astItems[0].acText : "");

  /* 顺验 Rime 原始快照同样直接给出「还可以吧」 */
  (void)yw_rime_svc_fetch_window(pstRime, 0u, 4u, &stSnap);
  check_cond("pm07: raw Rime top1 recalled",
             (stSnap.u8CandCount > 0u) && (0 == strcmp(stSnap.astCands[0].acText, "还可以吧")),
             (stSnap.u8CandCount > 0u) ? stSnap.astCands[0].acText : "");

  yw_cand_pipe_destroy(pstPipe);
  yw_rerank_destroy(pstRerank);
  yw_rime_svc_close(pstRime);
}

static void test_pm08_r02_and_64b(const char *pcSharedDir, const char *pcUserDir,
                                  const char *pcFreqDict)
{
  yw_rime_opt_st stROpt;
  yw_cand_pipe_opt_st stPOpt;
  yw_rime_svc_t *pstRime = NULL;
  yw_fix_ctx_t *pstFix = NULL;
  yw_rerank_ctx_t *pstRerank = NULL;
  yw_cand_pipe_t *pstPipe = NULL;
  yw_cand_page_st stPage;
  uint32 u32OldGen = 0u;

  memset(&stROpt, 0, sizeof(stROpt));
  stROpt.pcSharedDataDir = pcSharedDir;
  stROpt.pcUserDataDir = pcUserDir;
  stROpt.pcSchemaID = "yiwei";

  check_cond("pm08: open rime", DM_SUCCESS == yw_rime_svc_open(&stROpt, &pstRime), "");
  check_cond("pm08: create fix", DM_SUCCESS == yw_fix_create(pcFreqDict, &pstFix), "");
  check_cond("pm08: create rerank", DM_SUCCESS == yw_rerank_create(pcFreqDict, &pstRerank), "");

  memset(&stPOpt, 0, sizeof(stPOpt));
  stPOpt.pstRime = pstRime;
  stPOpt.pstFix = pstFix;
  stPOpt.pstRerank = pstRerank;
  stPOpt.eDictKind = YW_DICT_COMPACT;
  check_cond("pm08: create pipe", DM_SUCCESS == yw_cand_pipe_create(&stPOpt, &pstPipe), "");

  /* 1) PM-08: shurfua 页 0 <= 7 项，槽 1 为 FIX「输入法」，未移高亮按 Enter 上屏英文 shurfua */
  feed_pipe(pstPipe, "shurfua", &stPage);
  check_cond("pm08: page0 <= 7", (stPage.u8Count > 0u) && (stPage.u8Count <= YW_CAND_PAGE_SIZE),
             "");
  check_cond("pm08: shurfua slot1 is FIX 输入法",
             (stPage.u8Count >= 2u) && (YW_CAND_KIND_FIX == stPage.astItems[1].eKind) &&
                 (0 == strcmp(stPage.astItems[1].acText, "输入法")),
             (stPage.u8Count >= 2u) ? stPage.astItems[1].acText : "");
  u32OldGen = stPage.u32PageGen;

  (void)yw_cand_pipe_on_key(pstPipe, 0xFF0Du, 0u, &stPage);
  check_cond("pm08: unmoved Enter commits raw shurfua", 0 == strcmp(stPage.acCommit, "shurfua"),
             stPage.acCommit);

  /* 2) PM-08: shurfua 右键移至槽 1 纠错后按 Enter 上屏「输入法」 */
  feed_pipe(pstPipe, "shurfua", &stPage);
  (void)yw_cand_pipe_on_key(pstPipe, 0xFF53u, 0u, &stPage);
  check_cond("pm08: focus moved to 1", 1u == stPage.u8FocusIdx, "");
  (void)yw_cand_pipe_on_key(pstPipe, 0xFF0Du, 0u, &stPage);
  check_cond("pm08: moved Enter commits 输入法", 0 == strcmp(stPage.acCommit, "输入法"),
             stPage.acCommit);

  /* 3) PM-08: 整句槽 0 (wozhidaole -> 我知道了) 未移高亮按 Enter 仍上屏英文，移回后 Enter 上屏中文
   */
  feed_pipe(pstPipe, "wozhidaole", &stPage);
  check_cond("pm08: wozhidaole slot0 SENT",
             (stPage.u8Count > 0u) && (YW_CAND_KIND_SENT == stPage.astItems[0].eKind), "");
  (void)yw_cand_pipe_on_key(pstPipe, 0xFF0Du, 0u, &stPage);
  check_cond("pm08: unmoved SENT Enter commits raw", 0 == strcmp(stPage.acCommit, "wozhidaole"),
             stPage.acCommit);

  feed_pipe(pstPipe, "wozhidaole", &stPage);
  (void)yw_cand_pipe_on_key(pstPipe, 0xFF53u, 0u, &stPage);
  (void)yw_cand_pipe_on_key(pstPipe, 0xFF51u, 0u, &stPage);
  (void)yw_cand_pipe_on_key(pstPipe, 0xFF0Du, 0u, &stPage);
  check_cond("pm08: moved back to slot0 Enter commits 我知道了",
             0 == strcmp(stPage.acCommit, "我知道了"), stPage.acCommit);

  /* 4) 过时代次点击返回 YW_ERR_STALE_PAGE */
  feed_pipe(pstPipe, "nihao", &stPage);
  check_cond("pm08: stale u32PageGen rejected",
             YW_ERR_STALE_PAGE == yw_cand_pipe_select(pstPipe, 0u, u32OldGen, &stPage), "");
  yw_cand_pipe_reset(pstPipe);

  /* 5) R-02 & TC-L1-10: yi 深翻至第 4 页（第 22..28 项），0 跨页重复，精准选中第 25 项 */
  {
    char aacSeen[28][128];
    uint32 u32Seen = 0u;
    uint32 u32P = 0u;
    int iDup = 0;
    char acItem25[128];

    memset(aacSeen, 0, sizeof(aacSeen));
    acItem25[0] = '\0';
    feed_pipe(pstPipe, "yi", &stPage);
    for (u32P = 0u; u32P < 4u; u32P++)
    {
      uint8 u8I = 0u;
      if (u32P > 0u)
      {
        (void)yw_cand_pipe_on_key(pstPipe, '=', 0u, &stPage);
      }
      check_cond("r02: page has 7 items", 7u == stPage.u8Count, "");
      check_cond("r02: page_no matches", u32P == yw_cand_pipe_page_no(pstPipe), "");
      for (u8I = 0u; u8I < stPage.u8Count; u8I++)
      {
        uint32 u32J = 0u;
        for (u32J = 0u; u32J < u32Seen; u32J++)
        {
          if (0 == strcmp(aacSeen[u32J], stPage.astItems[u8I].acText))
          {
            iDup++;
          }
        }
        if (u32Seen < 28u)
        {
          (void)snprintf(aacSeen[u32Seen], sizeof(aacSeen[0]), "%s", stPage.astItems[u8I].acText);
          u32Seen++;
        }
      }
    }
    check_cond("r02: zero duplicates across pages 0..3", 0 == iDup, "");
    (void)snprintf(acItem25, sizeof(acItem25), "%s", stPage.astItems[3].acText);
    check_cond("r02: select 25th candidate on page 4",
               (DM_SUCCESS == yw_cand_pipe_select(pstPipe, 3u, stPage.u32PageGen, &stPage)) &&
                   (0 == strcmp(stPage.acCommit, acItem25)),
               stPage.acCommit);
    yw_cand_pipe_reset(pstPipe);
  }

  /* 6) TC-L1-06: 连续喂入 70 个 'a'，第 41..64B <5ms 旁路，第 65..70B 返 YW_ERR_PINYIN_LIMIT */
  {
    uint32 u32I = 0u;
    int iLimitHits = 0;
    uint64 u64MaxUs = 0u;
    for (u32I = 1u; u32I <= 70u; u32I++)
    {
      uint64 u64T0 = dm_hrtime();
      int iRc = yw_cand_pipe_on_key(pstPipe, 'a', 0u, &stPage);
      uint64 u64Us = (dm_hrtime() - u64T0) / 1000u;
      if ((u32I > 40u) && (u64Us > u64MaxUs))
      {
        u64MaxUs = u64Us;
      }
      if (u32I <= 64u)
      {
        check_cond("tc-l1-06: <=64B ok", DM_SUCCESS == iRc, "");
      }
      else if (YW_ERR_PINYIN_LIMIT == iRc)
      {
        iLimitHits++;
      }
    }
    {
      uint64 u64LimitUs = 5000u;
#if defined(__SANITIZE_ADDRESS__)
      u64LimitUs = 25000u;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
      u64LimitUs = 25000u;
#endif
#endif
      printf("[test_64b] >40B max key latency = %llu us (limit < %llu us)\n",
             (unsigned long long)u64MaxUs, (unsigned long long)u64LimitUs);
      check_cond("tc-l1-06: 65..70B return YW_ERR_PINYIN_LIMIT", 6 == iLimitHits, "");
      check_cond("tc-l1-06: >40B bypass fast (<5ms)", u64MaxUs < u64LimitUs, "");
    }
    yw_cand_pipe_reset(pstPipe);
  }

  /* 7) P2-4: "3.." 仅首个 '.' 透传为小数点，第二个 '.' 须由 Rime 接管上屏全角句号 */
  {
    yw_cand_pipe_reset(pstPipe);
    check_cond("p2-4: digit '3' unhandled",
               (DM_SUCCESS == yw_cand_pipe_on_key(pstPipe, '3', 0u, &stPage)) &&
                   (DM_FALSE == stPage.bHandled),
               "");
    check_cond("p2-4: first '.' after '3' unhandled (decimal)",
               (DM_SUCCESS == yw_cand_pipe_on_key(pstPipe, '.', 0u, &stPage)) &&
                   (DM_FALSE == stPage.bHandled),
               "");
    check_cond("p2-4: second '.' in '3..' handled as fullwidth period",
               (DM_SUCCESS == yw_cand_pipe_on_key(pstPipe, '.', 0u, &stPage)) &&
                   (DM_TRUE == stPage.bHandled) && (0 == strcmp(stPage.acCommit, "。")),
               stPage.acCommit);
    yw_cand_pipe_reset(pstPipe);
  }

  /* 8) P2-1: yw_rerank_build 精确 40B 不旁路，41B 旁路 */
  {
    yw_rerank_result_st stRRes;
    const char *pcExact40 = "nihaonihaonihaonihaonihaonihaonihaonihao";
    const char *pcOver41 = "nihaonihaonihaonihaonihaonihaonihaonihaoa";
    check_cond("p2-1: 40B exact length check", 40u == strlen(pcExact40), "");
    check_cond("p2-1: 40B NOT bypassed",
               (DM_SUCCESS == yw_rerank_build(pstRerank, pcExact40, NULL, &stRRes)) &&
                   (DM_TRUE == stRRes.bFound),
               stRRes.acSentence);
    check_cond("p2-1: 41B bypassed",
               (DM_SUCCESS == yw_rerank_build(pstRerank, pcOver41, NULL, &stRRes)) &&
                   (DM_FALSE == stRRes.bFound),
               "");
  }

  yw_cand_pipe_destroy(pstPipe);
  yw_rerank_destroy(pstRerank);
  yw_fix_destroy(pstFix);
  yw_rime_svc_close(pstRime);
}

static void test_user_freq_2char(yw_rime_svc_t *pstRime, yw_cand_pipe_t *pstPipe, char *pcWordBOut,
                                 size_t uCap)
{
  yw_cand_page_st stPage;
  yw_rime_freq_hit_st astHits[4];
  uint8 u8HitsCnt = 0u;
  char acWordA[128];
  char acWordB[128];
  int iIdx = -1;

  acWordA[0] = '\0';
  acWordB[0] = '\0';
  pcWordBOut[0] = '\0';

  /* 取 ceshi 默认 2 字词作为正确词 B（「测试」），再组出一个不同的 2 字错词 A */
  feed_pipe(pstPipe, "ceshi", &stPage);
  check_cond("uf-2c: ceshi has cands", stPage.u8Count >= 3u, "");
  if (stPage.u8Count < 3u)
  {
    yw_cand_pipe_reset(pstPipe);
    return;
  }
  (void)snprintf(acWordB, sizeof(acWordB), "%s", stPage.astItems[0].acText);
  (void)snprintf(pcWordBOut, uCap, "%s", acWordB);
  yw_cand_pipe_reset(pstPipe);

  /* 1) 打错词 A 1 次（选槽 2 首字再补尾字成 2 字错词） -> 下次输入 ceshi，A 排第 1 */
  compose_step_phrase(pstPipe, "ceshi", 2u, acWordA, sizeof(acWordA));
  check_cond("uf-2c: commit wrong A #1 (2-char != B)",
             (6u == strlen(acWordA)) && (0 != strcmp(acWordA, acWordB)), acWordA);

  feed_pipe(pstPipe, "ceshi", &stPage);
  check_cond("uf-2c: A promoted to slot0 after 1 hit",
             (stPage.u8Count > 0u) && (0 == strcmp(stPage.astItems[0].acText, acWordA)),
             (stPage.u8Count > 0u) ? stPage.astItems[0].acText : "");

  /* 2) 打正确词 B 1 次 -> 同频 (A=1, B=1) 因 LastSeq 更新近，B 排第 1 */
  iIdx = find_item_idx_on_page(&stPage, acWordB);
  check_cond("uf-2c: find B on page0", iIdx >= 0, acWordB);
  if (iIdx >= 0)
  {
    (void)yw_cand_pipe_select(pstPipe, (uint8)iIdx, stPage.u32PageGen, &stPage);
    check_cond("uf-2c: commit B #1", 0 == strcmp(stPage.acCommit, acWordB), stPage.acCommit);
  }

  feed_pipe(pstPipe, "ceshi", &stPage);
  check_cond("uf-2c: tie (1 vs 1) newer B ranks slot0",
             (stPage.u8Count >= 2u) && (0 == strcmp(stPage.astItems[0].acText, acWordB)) &&
                 (0 == strcmp(stPage.astItems[1].acText, acWordA)),
             (stPage.u8Count > 0u) ? stPage.astItems[0].acText : "");

  /* 3) 连续再打 B 2 次累计到 3 次，随后误触 A 1 次 (A=2, B=3) -> B 仍稳居第 1 */
  (void)yw_cand_pipe_on_key(pstPipe, ' ', 0u, &stPage);
  check_cond("uf-2c: commit B #2 via space", 0 == strcmp(stPage.acCommit, acWordB),
             stPage.acCommit);

  feed_pipe(pstPipe, "ceshi", &stPage);
  (void)yw_cand_pipe_on_key(pstPipe, ' ', 0u, &stPage);
  check_cond("uf-2c: commit B #3 via space", 0 == strcmp(stPage.acCommit, acWordB),
             stPage.acCommit);

  feed_pipe(pstPipe, "ceshi", &stPage);
  iIdx = find_item_idx_on_page(&stPage, acWordA);
  check_cond("uf-2c: A at slot1 before misclick", 1 == iIdx, "");
  (void)yw_cand_pipe_select(pstPipe, 1u, stPage.u32PageGen, &stPage);
  check_cond("uf-2c: misclick A #2", 0 == strcmp(stPage.acCommit, acWordA), stPage.acCommit);

  feed_pipe(pstPipe, "ceshi", &stPage);
  check_cond("uf-2c: hits B(3) > A(2) keeps B at slot0",
             (stPage.u8Count >= 2u) && (0 == strcmp(stPage.astItems[0].acText, acWordB)) &&
                 (0 == strcmp(stPage.astItems[1].acText, acWordA)),
             (stPage.u8Count > 0u) ? stPage.astItems[0].acText : "");

  /* 4) Shift+Backspace 删除槽 1 误记词 A -> 立即刷新且不清空拼音 */
  (void)yw_cand_pipe_on_key(pstPipe, 0xFF53u, 0u, &stPage);
  check_cond("uf-2c: focus moved to A (slot1)", 1u == stPage.u8FocusIdx, "");
  (void)yw_cand_pipe_on_key(pstPipe, 0xFF08u, YW_MOD_SHIFT, &stPage);
  check_cond("uf-2c: Shift+Backspace keeps preedit",
             (DM_TRUE == stPage.bHandled) && ('\0' != stPage.acPreedit[0]) && (stPage.u8Count > 0u),
             stPage.acPreedit);
  check_cond("uf-2c: B stays slot0 after forgetting A",
             (stPage.u8Count > 0u) && (0 == strcmp(stPage.astItems[0].acText, acWordB)),
             (stPage.u8Count > 0u) ? stPage.astItems[0].acText : "");
  (void)yw_rime_svc_freq_query(pstRime, "ceshi", astHits, 4u, &u8HitsCnt);
  check_cond("uf-2c: A removed from user_freq table",
             (1u == u8HitsCnt) && (0 == strcmp(astHits[0].acText, acWordB)), "");
  yw_cand_pipe_reset(pstPipe);
}

static void test_user_freq_3plus_compact(yw_rime_svc_t *pstRime, yw_cand_pipe_t *pstPipe,
                                         char *pcPhraseBOut, size_t uCap)
{
  yw_cand_page_st stPage;
  yw_rime_freq_hit_st astHits[4];
  uint8 u8HitsCnt = 0u;
  char acPhraseA[128];
  char acPhraseB[128];
  char acWrongWo[128];

  acPhraseA[0] = '\0';
  acPhraseB[0] = '\0';
  acWrongWo[0] = '\0';
  pcPhraseBOut[0] = '\0';

  /* A) yiweiciku 在 COMPACT 模式下分步组词：先打错词 A，再分步组正确词 B */
  compose_step_phrase(pstPipe, "yiweiciku", 1u, acPhraseA, sizeof(acPhraseA));
  check_cond("uf-3c: step-compose yiweiciku A", strlen(acPhraseA) >= 9u, acPhraseA);

  feed_pipe(pstPipe, "yiweiciku", &stPage);
  check_cond("uf-3c: A beats static SENT in COMPACT",
             (stPage.u8Count > 0u) && (0 == strcmp(stPage.astItems[0].acText, acPhraseA)),
             (stPage.u8Count > 0u) ? stPage.astItems[0].acText : "");
  yw_cand_pipe_reset(pstPipe);

  /* 分步组出不同于 A 的正确词 B（首段选槽 2，后段自动补齐） */
  compose_step_phrase(pstPipe, "yiweiciku", 2u, acPhraseB, sizeof(acPhraseB));
  check_cond("uf-3c: step-compose yiweiciku B != A",
             (strlen(acPhraseB) >= 9u) && (0 != strcmp(acPhraseA, acPhraseB)), acPhraseB);
  (void)snprintf(pcPhraseBOut, uCap, "%s", acPhraseB);

  /* 同频 (A=1, B=1) -> B 因 LastSeq 更新近排第 1 */
  feed_pipe(pstPipe, "yiweiciku", &stPage);
  check_cond("uf-3c: tie (1 vs 1) newer B ranks slot0",
             (stPage.u8Count >= 2u) && (0 == strcmp(stPage.astItems[0].acText, acPhraseB)) &&
                 (0 == strcmp(stPage.astItems[1].acText, acPhraseA)),
             (stPage.u8Count > 0u) ? stPage.astItems[0].acText : "");

  /* 再打 B 2 次累计到 3 次，随后误触 A 1 次 (A=2, B=3) -> B 稳居第 1 */
  (void)yw_cand_pipe_on_key(pstPipe, ' ', 0u, &stPage);
  check_cond("uf-3c: commit B #2", 0 == strcmp(stPage.acCommit, acPhraseB), stPage.acCommit);
  feed_pipe(pstPipe, "yiweiciku", &stPage);
  (void)yw_cand_pipe_on_key(pstPipe, ' ', 0u, &stPage);
  check_cond("uf-3c: commit B #3", 0 == strcmp(stPage.acCommit, acPhraseB), stPage.acCommit);

  feed_pipe(pstPipe, "yiweiciku", &stPage);
  (void)yw_cand_pipe_select(pstPipe, 1u, stPage.u32PageGen, &stPage);
  check_cond("uf-3c: misclick A #2", 0 == strcmp(stPage.acCommit, acPhraseA), stPage.acCommit);

  feed_pipe(pstPipe, "yiweiciku", &stPage);
  check_cond("uf-3c: hits B(3) > A(2) keeps B at slot0",
             (stPage.u8Count >= 2u) && (0 == strcmp(stPage.astItems[0].acText, acPhraseB)) &&
                 (0 == strcmp(stPage.astItems[1].acText, acPhraseA)),
             (stPage.u8Count > 0u) ? stPage.astItems[0].acText : "");

  /* Shift+Delete 删除槽 1 误记词 A -> 原地刷新，B 仍居首位，A 消失 */
  (void)yw_cand_pipe_on_key(pstPipe, 0xFF53u, 0u, &stPage);
  (void)yw_cand_pipe_on_key(pstPipe, 0xFFFFu, YW_MOD_SHIFT, &stPage);
  check_cond("uf-3c: Shift+Delete refreshes without clearing preedit",
             (DM_TRUE == stPage.bHandled) && ('\0' != stPage.acPreedit[0]) &&
                 (stPage.u8Count > 0u) && (0 == strcmp(stPage.astItems[0].acText, acPhraseB)),
             (stPage.u8Count > 0u) ? stPage.astItems[0].acText : "");
  check_cond("uf-3c: forgotten A not in slot1",
             (stPage.u8Count < 2u) || (0 != strcmp(stPage.astItems[1].acText, acPhraseA)),
             (stPage.u8Count >= 2u) ? stPage.astItems[1].acText : "");
  (void)yw_rime_svc_freq_query(pstRime, "yiweiciku", astHits, 4u, &u8HitsCnt);
  check_cond("uf-3c: A removed from user_freq table",
             (1u == u8HitsCnt) && (0 == strcmp(astHits[0].acText, acPhraseB)), "");
  yw_cand_pipe_reset(pstPipe);

  /* B) wozhidaole 在 COMPACT 模式下：用户自打词压过静态 SENT，Shift+Delete 后恢复 SENT */
  feed_pipe(pstPipe, "wozhidaole", &stPage);
  check_cond("uf-3c: wozhidaole baseline slot0 SENT",
             (stPage.u8Count > 0u) && (YW_CAND_KIND_SENT == stPage.astItems[0].eKind) &&
                 (0 == strcmp(stPage.astItems[0].acText, "我知道了")),
             (stPage.u8Count > 0u) ? stPage.astItems[0].acText : "");
  yw_cand_pipe_reset(pstPipe);

  compose_step_phrase(pstPipe, "wozhidaole", 2u, acWrongWo, sizeof(acWrongWo));
  check_cond("uf-3c: step-compose custom wozhidaole",
             ('\0' != acWrongWo[0]) && (0 != strcmp(acWrongWo, "我知道了")), acWrongWo);

  feed_pipe(pstPipe, "wozhidaole", &stPage);
  check_cond("uf-3c: custom wozhidaole beats static SENT",
             (stPage.u8Count > 0u) && (0 == strcmp(stPage.astItems[0].acText, acWrongWo)),
             (stPage.u8Count > 0u) ? stPage.astItems[0].acText : "");

  (void)yw_cand_pipe_on_key(pstPipe, 0xFFFFu, YW_MOD_SHIFT, &stPage);
  check_cond("uf-3c: Shift+Delete restores static SENT 我知道了",
             (stPage.u8Count > 0u) && (0 == strcmp(stPage.astItems[0].acText, "我知道了")),
             (stPage.u8Count > 0u) ? stPage.astItems[0].acText : "");
  yw_cand_pipe_reset(pstPipe);
}

static void test_p1_user_freq_memory(const char *pcSharedDir, const char *pcUserDir,
                                     const char *pcFreqDict)
{
  yw_rime_opt_st stROpt;
  yw_cand_pipe_opt_st stPOpt;
  yw_rime_svc_t *pstRime = NULL;
  yw_fix_ctx_t *pstFix = NULL;
  yw_rerank_ctx_t *pstRerank = NULL;
  yw_cand_pipe_t *pstPipe = NULL;
  yw_cand_page_st stPage;
  char acWordB[128];
  char acPhraseB[128];
  char acFreqTsv[576];

  memset(&stROpt, 0, sizeof(stROpt));
  stROpt.pcSharedDataDir = pcSharedDir;
  stROpt.pcUserDataDir = pcUserDir;
  stROpt.pcSchemaID = "yiwei";

  check_cond("uf: open rime #1", DM_SUCCESS == yw_rime_svc_open(&stROpt, &pstRime), "");
  check_cond("uf: create fix", DM_SUCCESS == yw_fix_create(pcFreqDict, &pstFix), "");
  check_cond("uf: create rerank", DM_SUCCESS == yw_rerank_create(pcFreqDict, &pstRerank), "");

  memset(&stPOpt, 0, sizeof(stPOpt));
  stPOpt.pstRime = pstRime;
  stPOpt.pstFix = pstFix;
  stPOpt.pstRerank = pstRerank;
  stPOpt.eDictKind = YW_DICT_COMPACT;
  check_cond("uf: create pipe #1", DM_SUCCESS == yw_cand_pipe_create(&stPOpt, &pstPipe), "");

  test_user_freq_2char(pstRime, pstPipe, acWordB, sizeof(acWordB));
  test_user_freq_3plus_compact(pstRime, pstPipe, acPhraseB, sizeof(acPhraseB));

  /* 5) 关闭并重启新实例，验证 <UserDir>/yw_user_freq.tsv 原子落盘与恢复 */
  yw_cand_pipe_destroy(pstPipe);
  yw_rerank_destroy(pstRerank);
  yw_fix_destroy(pstFix);
  yw_rime_svc_close(pstRime);
  pstPipe = NULL;
  pstRerank = NULL;
  pstFix = NULL;
  pstRime = NULL;

  (void)snprintf(acFreqTsv, sizeof(acFreqTsv), "%s/yw_user_freq.tsv", pcUserDir);
  {
    char *pcTsv = NULL;
    size_t uTsvLen = 0u;
    int iReadRc = dm_fs_read_file(acFreqTsv, 262144u, &pcTsv, &uTsvLen);
    check_cond("uf: yw_user_freq.tsv persisted and non-empty",
               (DM_SUCCESS == iReadRc) && (NULL != pcTsv) && (uTsvLen > 0u) &&
                   (NULL != strstr(pcTsv, acWordB)) && (NULL != strstr(pcTsv, acPhraseB)),
               acFreqTsv);
    if (NULL != pcTsv)
    {
      dm_free(pcTsv);
    }
  }

  check_cond("uf: reopen rime #2", DM_SUCCESS == yw_rime_svc_open(&stROpt, &pstRime), "");
  check_cond("uf: create rerank #2", DM_SUCCESS == yw_rerank_create(pcFreqDict, &pstRerank), "");
  stPOpt.pstRime = pstRime;
  stPOpt.pstFix = NULL;
  stPOpt.pstRerank = pstRerank;
  stPOpt.eDictKind = YW_DICT_COMPACT;
  check_cond("uf: create pipe #2", DM_SUCCESS == yw_cand_pipe_create(&stPOpt, &pstPipe), "");

  feed_pipe(pstPipe, "ceshi", &stPage);
  check_cond("uf: persisted 2-char B stays slot0 after restart",
             (stPage.u8Count > 0u) && (0 == strcmp(stPage.astItems[0].acText, acWordB)),
             (stPage.u8Count > 0u) ? stPage.astItems[0].acText : "");
  {
    yw_rime_freq_hit_st astH[2];
    uint8 u8C = 0u;
    (void)yw_rime_svc_freq_query(pstRime, "ceshi", astH, 2u, &u8C);
    check_cond("uf: persisted 2-char B hits==3 after restart",
               (1u == u8C) && (3u == astH[0].u32Hits) && (0 == strcmp(astH[0].acText, acWordB)),
               "");
  }
  yw_cand_pipe_reset(pstPipe);

  feed_pipe(pstPipe, "yiweiciku", &stPage);
  check_cond("uf: persisted 3+ char B stays slot0 after restart",
             (stPage.u8Count > 0u) && (0 == strcmp(stPage.astItems[0].acText, acPhraseB)),
             (stPage.u8Count > 0u) ? stPage.astItems[0].acText : "");
  yw_cand_pipe_reset(pstPipe);

  /* Esc / 未移焦点 Enter / URL 直通均不得污染个人词频表 */
  feed_pipe(pstPipe, "nihao", &stPage);
  (void)yw_cand_pipe_on_key(pstPipe, 0xFF1Bu, 0u, &stPage);
  feed_pipe(pstPipe, "nihao", &stPage);
  (void)yw_cand_pipe_on_key(pstPipe, 0xFF0Du, 0u, &stPage);
  {
    yw_rime_freq_hit_st astNoHit[2];
    uint8 u8NoCnt = 0u;
    (void)yw_rime_svc_freq_query(pstRime, "nihao", astNoHit, 2u, &u8NoCnt);
    check_cond("uf: Esc and unmoved Enter do not pollute user_freq", 0u == u8NoCnt, "");
  }

  /* 满表 4096 条压测：验证单次查询 < 50 us 且满表 LRU-LFU 淘汰不损高频词 */
  {
    yw_rime_opt_st stBenchOpt;
    yw_rime_svc_t *pstBench = NULL;
    char acBenchDir[576];
    yw_rime_freq_hit_st astH[YW_CAND_PAGE_SIZE];
    uint8 u8C = 0u;
    uint32 u32I = 0u;
    uint64 u64T0 = 0u;
    uint64 u64AvgUs = 0u;

    (void)snprintf(acBenchDir, sizeof(acBenchDir), "%s_bench", pcUserDir);
    (void)dm_fs_rm_rf(acBenchDir);
    memset(&stBenchOpt, 0, sizeof(stBenchOpt));
    stBenchOpt.pcSharedDataDir = pcSharedDir;
    stBenchOpt.pcUserDataDir = acBenchDir;
    stBenchOpt.pcSchemaID = "yiwei";
    check_cond("uf-bench: open bench rime", DM_SUCCESS == yw_rime_svc_open(&stBenchOpt, &pstBench),
               "");
    if (NULL != pstBench)
    {
      /* 第 0 条设为高频词 (hits=5)，其余填满至 4096 条 (hits=1)，再插入第 4097 条 */
      for (u32I = 0u; u32I < 5u; u32I++)
      {
        (void)yw_rime_svc_freq_record(pstBench, "gaopinci", "高频词");
      }
      for (u32I = 1u; u32I < 4096u; u32I++)
      {
        char acPy[32];
        char acTx[32];
        uint32 u32V = u32I;
        acPy[0] = 'a';
        acPy[1] = (char)('a' + (u32V % 26u));
        u32V /= 26u;
        acPy[2] = (char)('a' + (u32V % 26u));
        u32V /= 26u;
        acPy[3] = (char)('a' + (u32V % 26u));
        acPy[4] = '\0';
        (void)snprintf(acTx, sizeof(acTx), "词%u", u32I);
        (void)yw_rime_svc_freq_record(pstBench, acPy, acTx);
      }
      /* 插入第 4097 条应淘汰最旧的 hits=1 (u32I=1 -> "abaa")，保留高频 "gaopinci" */
      (void)yw_rime_svc_freq_record(pstBench, "xinci", "新词");

      (void)yw_rime_svc_freq_query(pstBench, "gaopinci", astH, YW_CAND_PAGE_SIZE, &u8C);
      check_cond("uf-bench: high-hit entry survives LRU-LFU eviction",
                 (1u == u8C) && (5u == astH[0].u32Hits) && (0 == strcmp(astH[0].acText, "高频词")),
                 "");
      (void)yw_rime_svc_freq_query(pstBench, "abaa", astH, YW_CAND_PAGE_SIZE, &u8C);
      check_cond("uf-bench: oldest lowest-hit entry evicted", 0u == u8C, "");
      (void)yw_rime_svc_freq_query(pstBench, "xinci", astH, YW_CAND_PAGE_SIZE, &u8C);
      check_cond("uf-bench: new entry inserted after eviction",
                 (1u == u8C) && (0 == strcmp(astH[0].acText, "新词")), "");

      u64T0 = dm_hrtime();
      for (u32I = 0u; u32I < 1000u; u32I++)
      {
        (void)yw_rime_svc_freq_query(pstBench, "xinci", astH, YW_CAND_PAGE_SIZE, &u8C);
      }
      u64AvgUs = ((dm_hrtime() - u64T0) / 1000u) / 1000u;
      printf("[test_user_freq] 4096-full 1000 queries avg = %llu us (limit < 50 us)\n",
             (unsigned long long)u64AvgUs);
      check_cond("uf-bench: 4096-full query latency < 50 us", u64AvgUs < 50u, "");
      yw_rime_svc_close(pstBench);
    }
  }

  yw_cand_pipe_destroy(pstPipe);
  yw_rerank_destroy(pstRerank);
  yw_rime_svc_close(pstRime);
}

int main(int argc, char **argv)
{
  const char *pcSharedDir = (argc >= 2) ? argv[1] : NULL;
  const char *pcUserBase = (argc >= 3) ? argv[2] : NULL;
  char acFreqDict[512];
  char acUserPm07[512];
  char acUserPm08[512];
  char acUserFreq[512];
  dm_mem_tag_stat_st stS;

  if ((NULL == pcSharedDir) || (NULL == pcUserBase))
  {
    fprintf(stderr, "usage: %s <shared_rime_dir> <temp_user_base>\n", argv[0]);
    return 2;
  }

  dm_mem_tag_init();
  (void)dm_fs_rm_rf(pcUserBase);
  (void)snprintf(acFreqDict, sizeof(acFreqDict), "%s/pinyin_simp.dict.yaml", pcSharedDir);
  (void)snprintf(acUserPm07, sizeof(acUserPm07), "%s/u_pm07", pcUserBase);
  (void)snprintf(acUserPm08, sizeof(acUserPm08), "%s/u_pm08", pcUserBase);
  (void)snprintf(acUserFreq, sizeof(acUserFreq), "%s/u_freq", pcUserBase);

  test_pm06_fix_no_leak(acFreqDict);
  test_pm07_sentence_learn(pcSharedDir, acUserPm07, acFreqDict);
  test_pm08_r02_and_64b(pcSharedDir, acUserPm08, acFreqDict);
  test_p1_user_freq_memory(pcSharedDir, acUserFreq, acFreqDict);

  dm_mem_tag_stat(YW_MEM_TAG_RIME, &stS);
  check_cond("final: YW_MEM_TAG_RIME == 0", 0u == stS.u64LiveBlocks, "");
  dm_mem_tag_stat(YW_MEM_TAG_FIX, &stS);
  check_cond("final: YW_MEM_TAG_FIX == 0", 0u == stS.u64LiveBlocks, "");
  dm_mem_tag_stat(YW_MEM_TAG_RERANK, &stS);
  check_cond("final: YW_MEM_TAG_RERANK == 0", 0u == stS.u64LiveBlocks, "");
  dm_mem_tag_stat(YW_MEM_TAG_CAND, &stS);
  check_cond("final: YW_MEM_TAG_CAND == 0", 0u == stS.u64LiveBlocks, "");
  check_cond("final: bad_free == 0", 0u == dm_mem_bad_free_count(), "");

  printf("[test_cand_pipe] passed=%d failed=%d\n", g_iPass, g_iFail);
  return (0 == g_iFail) ? 0 : 1;
}
