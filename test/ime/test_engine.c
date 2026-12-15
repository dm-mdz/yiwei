/**
 ******************************************************************************
 * @file    test_engine.c
 * @brief   100% 承接旧版 46 项引擎断言 + 56 句整句基准 + TC-L1-04（真实 librime，doubles=none）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "service/yw_cand_pipe.h"
#include "service/yw_cfg.h"
#include "service/yw_fix.h"
#include "service/yw_ime_state.h"
#include "service/yw_rerank.h"
#include "service/yw_rime_svc.h"
#include <dm.h>
#include <dm/fs_util.h>
#include <dm/mem.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_iFails = 0;
static int g_iChecks = 0;
static char g_acGot[1024];

static void test_feed_rime(yw_rime_svc_t *pstRime, const char *pcKeys)
{
  const char *pcP = NULL;
  for (pcP = pcKeys; '\0' != *pcP; pcP++)
  {
    yw_rime_snap_st stSnap;
    (void)yw_rime_svc_process_key(pstRime, (uint32)(uint8)*pcP, 0u, &stSnap);
    if ('\0' != stSnap.acCommit[0])
    {
      size_t uCur = strlen(g_acGot);
      size_t uAdd = strlen(stSnap.acCommit);
      if ((uCur + uAdd + 1u) < sizeof(g_acGot))
      {
        memcpy(g_acGot + uCur, stSnap.acCommit, uAdd + 1u);
      }
    }
  }
}

static void test_expect(yw_rime_svc_t *pstRime, const char *pcName, const char *pcWant)
{
  int iOk = (0 == strcmp(g_acGot, pcWant));
  g_iChecks++;
  printf("%s %-28s 得到「%s」%s%s%s\n", iOk ? "PASS" : "FAIL", pcName, g_acGot,
         iOk ? "" : " 期望「", iOk ? "" : pcWant, iOk ? "" : "」");
  if (!iOk)
  {
    g_iFails++;
  }
  g_acGot[0] = '\0';
  (void)yw_rime_svc_clear(pstRime);
}

static void test_check(const char *pcName, int iOk, const char *pcDetail)
{
  g_iChecks++;
  printf("%s %-28s %s\n", iOk ? "PASS" : "FAIL", pcName, (NULL != pcDetail) ? pcDetail : "");
  if (!iOk)
  {
    g_iFails++;
  }
}

static int run_legacy_fix_check(yw_rime_svc_t *pstRime, yw_fix_ctx_t *pstFix, const char *pcInput,
                                char *pcFixOut, size_t uFixCap, char *pcTextOut, size_t uTextCap)
{
  yw_rime_snap_st stSnap;
  yw_fix_result_st stRes;
  char acLookup[128];
  uint8 u8I = 0u;
  const char *pcP = NULL;

  pcFixOut[0] = '\0';
  pcTextOut[0] = '\0';
  memset(&stSnap, 0, sizeof(stSnap));
  for (pcP = pcInput; '\0' != *pcP; pcP++)
  {
    (void)yw_rime_svc_process_key(pstRime, (uint32)(uint8)*pcP, 0u, &stSnap);
  }
  if ((0 != stSnap.i32SelStart) || (0u != stSnap.u32PageNo) || (0u == stSnap.u8CandCount))
  {
    return 0;
  }
  memset(&stRes, 0, sizeof(stRes));
  (void)yw_fix_suggest(pstFix, stSnap.acRawCode, stSnap.astCands[0].acText, &stRes);
  if (DM_FALSE == stRes.bFound)
  {
    return 0;
  }
  acLookup[0] = '\0';
  if ((DM_SUCCESS ==
       yw_rime_svc_lookup_top1(pstRime, stRes.acFixedPinyin, acLookup, sizeof(acLookup))) &&
      ('\0' != acLookup[0]))
  {
    (void)snprintf(pcTextOut, uTextCap, "%s", acLookup);
  }
  else
  {
    (void)snprintf(pcTextOut, uTextCap, "%s", stRes.acText);
  }
  if ('\0' == pcTextOut[0])
  {
    return 0;
  }
  for (u8I = 0u; (u8I < stSnap.u8CandCount) && (u8I < YW_CAND_PAGE_SIZE); u8I++)
  {
    if (0 == strcmp(stSnap.astCands[u8I].acText, pcTextOut))
    {
      /* 对齐旧版 yw_rime.c:129-130：重复时返回 place=0，保留已解析 pcTextOut 供断言校验 */
      return 0;
    }
  }
  (void)snprintf(pcFixOut, uFixCap, "%s", stRes.acFixedPinyin);
  return 1;
}

static void run_sentences_benchmark(yw_rime_svc_t *pstRime, yw_rerank_ctx_t *pstRerank,
                                    const char *pcTsvPath)
{
  FILE *pstFp = fopen(pcTsvPath, "rb");
  char acLine[512];
  int iTotal = 0;
  int iEngOk = 0;
  int iOurOk = 0;
  int iFixed = 0;
  int iBroken = 0;

  if (NULL == pstFp)
  {
    test_check("sentences.tsv 打开", 0, pcTsvPath);
    return;
  }
  while (NULL != fgets(acLine, (int)sizeof(acLine), pstFp))
  {
    char *pcTab = NULL;
    const char *pcWant = NULL;
    const char *pcP = NULL;
    yw_rime_snap_st stSnap;
    yw_rerank_result_st stRR;
    const char *pcEng = "";
    const char *pcFinal = "";
    int iE = 0;
    int iO = 0;

    acLine[strcspn(acLine, "\r\n")] = '\0';
    pcTab = strchr(acLine, '\t');
    if (NULL == pcTab)
    {
      continue;
    }
    *pcTab = '\0';
    pcWant = pcTab + 1;

    memset(&stSnap, 0, sizeof(stSnap));
    for (pcP = acLine; '\0' != *pcP; pcP++)
    {
      (void)yw_rime_svc_process_key(pstRime, (uint32)(uint8)*pcP, 0u, &stSnap);
    }
    if (stSnap.u8CandCount > 0u)
    {
      pcEng = stSnap.astCands[0].acText;
    }
    memset(&stRR, 0, sizeof(stRR));
    if ((0 == stSnap.i32SelStart) && (0u == stSnap.u32PageNo) && (stSnap.u8CandCount > 0u))
    {
      (void)yw_rerank_build(pstRerank, stSnap.acRawCode, &stSnap, &stRR);
    }
    pcFinal = (DM_TRUE == stRR.bFound) ? stRR.acSentence : pcEng;
    iE = (0 == strcmp(pcEng, pcWant));
    iO = (0 == strcmp(pcFinal, pcWant));
    iTotal++;
    iEngOk += iE;
    iOurOk += iO;
    if (!iE && iO)
    {
      iFixed++;
    }
    if (iE && !iO)
    {
      iBroken++;
    }
    (void)yw_rime_svc_clear(pstRime);
  }
  (void)fclose(pstFp);

  printf("[sentences] 共 %d 句：引擎首选对 %d，词频整句重排后对 %d（改对 %d，改错 %d）\n", iTotal,
         iEngOk, iOurOk, iFixed, iBroken);
  test_check("sentences.tsv 56 句完整加载", 56 == iTotal, "");
  test_check("sentences.tsv 零改错且显著提升", (0 == iBroken) && (iOurOk > iEngOk), "");
}

static void run_tc_l1_04_special_inputs(yw_cand_pipe_t *pstPipe)
{
  yw_cand_page_st stPage;
  const char *pcP = NULL;
  char acOut[256];
  size_t uPos = 0u;

  /* 1) URL: https://github.com 直通英文 */
  yw_cand_pipe_reset(pstPipe);
  acOut[0] = '\0';
  uPos = 0u;
  for (pcP = "https://github.com"; '\0' != *pcP; pcP++)
  {
    (void)yw_cand_pipe_on_key(pstPipe, (uint32)(uint8)*pcP, 0u, &stPage);
  }
  (void)yw_cand_pipe_on_key(pstPipe, 0xFF0Du, 0u, &stPage);
  test_check("TC-L1-04 URL https://github.com", 0 == strcmp(stPage.acCommit, "https://github.com"),
             stPage.acCommit);

  /* 2) Email: dev@yiwei.org 直通英文 */
  yw_cand_pipe_reset(pstPipe);
  for (pcP = "dev@yiwei.org"; '\0' != *pcP; pcP++)
  {
    (void)yw_cand_pipe_on_key(pstPipe, (uint32)(uint8)*pcP, 0u, &stPage);
  }
  (void)yw_cand_pipe_on_key(pstPipe, 0xFF0Du, 0u, &stPage);
  test_check("TC-L1-04 Email dev@yiwei.org", 0 == strcmp(stPage.acCommit, "dev@yiwei.org"),
             stPage.acCommit);

  /* 3) 小数 3.14 全部直通英文（不输出中文句号） */
  yw_cand_pipe_reset(pstPipe);
  acOut[0] = '\0';
  uPos = 0u;
  for (pcP = "3.14"; '\0' != *pcP; pcP++)
  {
    (void)yw_cand_pipe_on_key(pstPipe, (uint32)(uint8)*pcP, 0u, &stPage);
    if (DM_FALSE == stPage.bHandled)
    {
      acOut[uPos++] = *pcP;
      acOut[uPos] = '\0';
    }
    else if ('\0' != stPage.acCommit[0])
    {
      size_t uL = strlen(stPage.acCommit);
      if ((uPos + uL + 1u) < sizeof(acOut))
      {
        memcpy(acOut + uPos, stPage.acCommit, uL + 1u);
        uPos += uL;
      }
    }
  }
  test_check("TC-L1-04 小数 3.14 直通", 0 == strcmp(acOut, "3.14"), acOut);

  /* 4) jqxy+v: jv -> 居/句等正常汉字 */
  yw_cand_pipe_reset(pstPipe);
  (void)yw_cand_pipe_on_key(pstPipe, 'j', 0u, &stPage);
  (void)yw_cand_pipe_on_key(pstPipe, 'v', 0u, &stPage);
  (void)yw_cand_pipe_on_key(pstPipe, ' ', 0u, &stPage);
  test_check("TC-L1-04 jqxy+v (jv) 正常出字",
             (strlen(stPage.acCommit) >= 3u) && ((uint8)stPage.acCommit[0] >= 0x80u),
             stPage.acCommit);

  /* 5) hm 已剔除（不会作为单独合法声韵音节出“噷/呣”） */
  yw_cand_pipe_reset(pstPipe);
  (void)yw_cand_pipe_on_key(pstPipe, 'h', 0u, &stPage);
  (void)yw_cand_pipe_on_key(pstPipe, 'm', 0u, &stPage);
  /* 简拼 h m 允许双字词，但单字 hm 音节已被 erase/^hm$/ 剔除 */
  test_check("TC-L1-04 hm 剔除不崩且首项非单字噷",
             (stPage.u8Count > 0u) && (0 != strcmp(stPage.astItems[0].acText, "噷")),
             (stPage.u8Count > 0u) ? stPage.astItems[0].acText : "");
  yw_cand_pipe_reset(pstPipe);
}

int main(int argc, char **argv)
{
  const char *pcSharedDir = (argc >= 2) ? argv[1] : NULL;
  const char *pcUserDir = (argc >= 3) ? argv[2] : NULL;
  const char *pcTsvPath = (argc >= 4) ? argv[3] : NULL;
  char acFreqDict[512];
  char acExtDict[512];
  yw_rime_opt_st stROpt;
  yw_cand_pipe_opt_st stPOpt;
  yw_rime_svc_t *pstRime = NULL;
  yw_fix_ctx_t *pstFix = NULL;
  yw_rerank_ctx_t *pstRerank = NULL;
  yw_cand_pipe_t *pstPipe = NULL;
  yw_rime_snap_st stSnap;
  FILE *pstExt = NULL;

  if ((NULL == pcSharedDir) || (NULL == pcUserDir) || (NULL == pcTsvPath))
  {
    fprintf(stderr, "usage: %s <shared_rime_dir> <user_rime_dir> <sentences.tsv>\n", argv[0]);
    return 2;
  }

  dm_mem_tag_init();
  (void)dm_fs_rm_rf(pcUserDir);
  (void)snprintf(acFreqDict, sizeof(acFreqDict), "%s/pinyin_simp.dict.yaml", pcSharedDir);

  memset(&stROpt, 0, sizeof(stROpt));
  stROpt.pcSharedDataDir = pcSharedDir;
  stROpt.pcUserDataDir = pcUserDir;
  stROpt.pcSchemaID = "yiwei";
  if (DM_SUCCESS != yw_rime_svc_open(&stROpt, &pstRime))
  {
    fprintf(stderr, "FAIL: yw_rime_svc_open failed\n");
    return 1;
  }
  if ((DM_SUCCESS != yw_fix_create(acFreqDict, &pstFix)) ||
      (DM_SUCCESS != yw_rerank_create(acFreqDict, &pstRerank)))
  {
    fprintf(stderr, "FAIL: yw_fix_create or yw_rerank_create failed\n");
    yw_rerank_destroy(pstRerank);
    yw_fix_destroy(pstFix);
    yw_rime_svc_close(pstRime);
    return 1;
  }

  /* ==================== 旧版 test_engine.c 全部 46 项断言（零削弱） ==================== */
  test_feed_rime(pstRime, "nihao ");
  test_expect(pstRime, "整词 nihao", "你好");
  test_feed_rime(pstRime, "zhongwen ");
  test_expect(pstRime, "整词 zhongwen", "中文");
  test_feed_rime(pstRime, "jintiantianqihenhao ");
  test_expect(pstRime, "整句", "今天天气很好");
  test_feed_rime(pstRime, "nh ");
  test_expect(pstRime, "简拼 nh", "你好");
  test_feed_rime(pstRime, "nihoa ");
  test_expect(pstRime, "纠错：字母敲反 nihoa", "你好");
  test_feed_rime(pstRime, "zhognguo ");
  test_expect(pstRime, "纠错：字母敲反 zhognguo", "中国");
  test_feed_rime(pstRime, "zhogguo ");
  test_expect(pstRime, "纠错：少敲一个 zhogguo", "中国");
  test_feed_rime(pstRime, "keyii ");
  test_expect(pstRime, "纠错：连敲两下 keyii", "可以");
  test_feed_rime(pstRime, "huilai ");
  test_expect(pstRime, "纠错不干扰正常输入", "回来");
  test_feed_rime(pstRime, "ceshi,");
  test_expect(pstRime, "逗号顶字上屏", "测试，");
  test_feed_rime(pstRime, ".");
  test_expect(pstRime, "句号", "。");
  test_feed_rime(pstRime, "?");
  test_expect(pstRime, "问号", "？");
  test_feed_rime(pstRime, "<");
  test_expect(pstRime, "书名号直接上屏", "《");
  test_feed_rime(pstRime, "lue ");
  test_expect(pstRime, "略：lue", "略");
  test_feed_rime(pstRime, "lve ");
  test_expect(pstRime, "略：lve 也行", "略");
  test_feed_rime(pstRime, "nve ");
  test_expect(pstRime, "虐：nve", "虐");

  (void)snprintf(acExtDict, sizeof(acExtDict), "%s/yiwei_ext.dict.yaml", pcSharedDir);
  pstExt = fopen(acExtDict, "rb");
  if (NULL != pstExt)
  {
    (void)fclose(pstExt);
    test_feed_rime(pstRime, "wangzherongyao ");
    test_expect(pstRime, "扩展词库的词", "王者荣耀");
    test_feed_rime(pstRime, "xiazaidouyin ");
    test_expect(pstRime, "腾讯词库的词", "下载抖音");
  }

  test_feed_rime(pstRime, "ni2");
  test_check("数字键选第二个候选", (strlen(g_acGot) > 0u) && (0 != strcmp(g_acGot, "你")), g_acGot);
  g_acGot[0] = '\0';
  (void)yw_rime_svc_clear(pstRime);

  /* 每页 7 个候选（经统一候选管线验证） */
  memset(&stPOpt, 0, sizeof(stPOpt));
  stPOpt.pstRime = pstRime;
  stPOpt.pstFix = pstFix;
  stPOpt.pstRerank = pstRerank;
  stPOpt.eDictKind = YW_DICT_COMPACT;
  (void)yw_cand_pipe_create(&stPOpt, &pstPipe);
  {
    yw_cand_page_st stP;
    (void)yw_cand_pipe_on_key(pstPipe, 'n', 0u, &stP);
    (void)yw_cand_pipe_on_key(pstPipe, 'i', 0u, &stP);
    test_check("每页 7 个候选", (7u == stP.u8Count) && (0 == strcmp(stP.acPreedit, "ni")),
               stP.acPreedit);
    yw_cand_pipe_reset(pstPipe);
  }

  /* 候选横排：右键、Tab 往后移一个，左键往回 */
  {
    yw_cand_page_st stA;
    uint8 u8H1 = 0u;
    uint8 u8H2 = 0u;
    uint8 u8H3 = 0u;
    const char *pcP = NULL;
    for (pcP = "nihao"; '\0' != *pcP; pcP++)
    {
      (void)yw_cand_pipe_on_key(pstPipe, (uint32)(uint8)*pcP, 0u, &stA);
    }
    (void)yw_cand_pipe_on_key(pstPipe, 0xFF53u, 0u, &stA);
    u8H1 = stA.u8FocusIdx;
    (void)yw_cand_pipe_on_key(pstPipe, 0xFF09u, 0u, &stA);
    u8H2 = stA.u8FocusIdx;
    (void)yw_cand_pipe_on_key(pstPipe, 0xFF51u, 0u, &stA);
    u8H3 = stA.u8FocusIdx;
    test_check("左右键和 Tab 在候选间移动", (1u == u8H1) && (2u == u8H2) && (1u == u8H3), "");
    yw_cand_pipe_reset(pstPipe);
  }

  /* 单击 Shift 切换中英、Shift+字母不误切、输入中单击 Shift 上屏原码 */
  (void)yw_rime_svc_process_key(pstRime, 0xFFE1u, 1u, &stSnap);
  (void)yw_rime_svc_process_key(pstRime, 0xFFE1u, 1u << 30u, &stSnap);
  test_check("单击 Shift 切到英文", DM_TRUE == yw_rime_svc_get_ascii(pstRime), "");

  (void)yw_rime_svc_process_key(pstRime, 'a', 0u, &stSnap);
  test_check("英文状态按键直通", DM_FALSE == stSnap.bHandled, "");

  (void)yw_rime_svc_process_key(pstRime, 0xFFE1u, 1u, &stSnap);
  (void)yw_rime_svc_process_key(pstRime, 0xFFE1u, 1u << 30u, &stSnap);
  test_check("再单击 Shift 切回中文", DM_FALSE == yw_rime_svc_get_ascii(pstRime), "");

  (void)yw_rime_svc_process_key(pstRime, 0xFFE1u, 1u, &stSnap);
  (void)yw_rime_svc_process_key(pstRime, 'A', 1u, &stSnap);
  (void)yw_rime_svc_process_key(pstRime, 0xFFE1u, 1u << 30u, &stSnap);
  test_check("Shift+字母不误切换", DM_FALSE == yw_rime_svc_get_ascii(pstRime), "");
  (void)yw_rime_svc_clear(pstRime);
  g_acGot[0] = '\0';

  test_feed_rime(pstRime, "abc");
  (void)yw_rime_svc_process_key(pstRime, 0xFFE1u, 1u, &stSnap);
  (void)yw_rime_svc_process_key(pstRime, 0xFFE1u, 1u << 30u, &stSnap);
  if ('\0' != stSnap.acCommit[0])
  {
    (void)snprintf(g_acGot, sizeof(g_acGot), "%s", stSnap.acCommit);
  }
  test_check("输入中单击 Shift 字母上屏",
             (0 == strcmp(g_acGot, "abc")) && (DM_TRUE == yw_rime_svc_get_ascii(pstRime)), g_acGot);
  g_acGot[0] = '\0';
  (void)yw_rime_svc_set_ascii(pstRime, DM_FALSE);
  (void)yw_rime_svc_clear(pstRime);

  /* 纠错层 14 项原版断言（零削弱） */
  {
    struct fix_case
    {
      const char *pcIn;
      int iPlace;
      const char *pcText;
    } astCases[14] = {{"nohao", 1, "你好"},   {"zhidso", -1, "知道"}, {"shenne", 1, "什么"},
                      {"migtian", 1, "明天"}, {"xiagfa", 1, "想法"},  {"meiyiu", 1, "没有"},
                      {"womrn", 0, "我们"},   {"nihao", 0, ""},       {"wom", 0, ""},
                      {"xianz", 0, ""},       {"nh", 0, ""},          {"youmy", 0, ""},
                      {"zenmy", 0, ""},       {"weishme", 0, ""}};
    int iI = 0;
    for (iI = 0; iI < 14; iI++)
    {
      char acFx[64];
      char acTx[256];
      char acLbl[64];
      int iR = run_legacy_fix_check(pstRime, pstFix, astCases[iI].pcIn, acFx, sizeof(acFx), acTx,
                                    sizeof(acTx));
      int iOk = (astCases[iI].iPlace == -1)
                    ? ((0 == iR) || ((1 == iR) && (0 == strcmp(acTx, astCases[iI].pcText))))
                    : ((iR == astCases[iI].iPlace) && (0 == strcmp(acTx, astCases[iI].pcText)));
      (void)snprintf(acLbl, sizeof(acLbl), "纠错 %s", astCases[iI].pcIn);
      test_check(acLbl, iOk, acTx);
      (void)yw_rime_svc_clear(pstRime);
    }
  }

  /* 选中纠错候选后上屏 */
  {
    yw_cand_page_st stP;
    const char *pcP = NULL;
    memset(&stP, 0, sizeof(stP));
    for (pcP = "nohao"; '\0' != *pcP; pcP++)
    {
      (void)yw_cand_pipe_on_key(pstPipe, (uint32)(uint8)*pcP, 0u, &stP);
    }
    test_check("nohao 纠错位次为槽 1",
               (stP.u8Count >= 2u) && (YW_CAND_KIND_FIX == stP.astItems[1].eKind) &&
                   (0 == strcmp(stP.astItems[1].acText, "你好")),
               (stP.u8Count >= 2u) ? stP.astItems[1].acText : "");
    (void)yw_cand_pipe_select(pstPipe, 1u, stP.u32PageGen, &stP);
    test_check("选中纠错候选后上屏",
               (0 == strcmp(stP.acCommit, "你好")) && ('\0' == stP.acPreedit[0]), stP.acCommit);
    yw_cand_pipe_reset(pstPipe);
  }

  /* 整句 5 项原版断言（零削弱） */
  {
    struct sent_case
    {
      const char *pcIn;
      int iHas;
      const char *pcText;
    } astSC[5] = {{"haikeyiba", 1, "还可以吧"},
                  {"wozhidaole", 1, "我知道了"},
                  {"nikeyibangwoma", 1, "你可以帮我吗"},
                  {"nihao", 0, ""},
                  {"jintiantianqihenhao", 0, ""}};
    int iI = 0;
    for (iI = 0; iI < 5; iI++)
    {
      yw_rerank_result_st stRR;
      const char *pcP = NULL;
      const char *pcFirst = "";
      char acLbl[64];
      int iOk = 0;

      memset(&stSnap, 0, sizeof(stSnap));
      for (pcP = astSC[iI].pcIn; '\0' != *pcP; pcP++)
      {
        (void)yw_rime_svc_process_key(pstRime, (uint32)(uint8)*pcP, 0u, &stSnap);
      }
      memset(&stRR, 0, sizeof(stRR));
      (void)yw_rerank_build(pstRerank, stSnap.acRawCode, &stSnap, &stRR);
      pcFirst = (DM_TRUE == stRR.bFound)
                    ? stRR.acSentence
                    : ((stSnap.u8CandCount > 0u) ? stSnap.astCands[0].acText : "");
      iOk = astSC[iI].iHas ? (0 == strcmp(pcFirst, astSC[iI].pcText)) : (DM_FALSE == stRR.bFound);
      (void)snprintf(acLbl, sizeof(acLbl), "整句 %s", astSC[iI].pcIn);
      test_check(acLbl, iOk, pcFirst);
      (void)yw_rime_svc_clear(pstRime);
    }
  }

  /* TC-L1-04 特殊输入直通与音节规则 */
  run_tc_l1_04_special_inputs(pstPipe);

  /* 56 句整句基准回归 */
  run_sentences_benchmark(pstRime, pstRerank, pcTsvPath);

  yw_cand_pipe_destroy(pstPipe);
  yw_rerank_destroy(pstRerank);
  yw_fix_destroy(pstFix);
  yw_rime_svc_close(pstRime);

  /* SLUB 零泄漏校验 */
  {
    dm_mem_tag_stat_st stS;
    dm_mem_tag_stat(YW_MEM_TAG_RIME, &stS);
    test_check("SLUB YW_MEM_TAG_RIME 0 泄漏", 0u == stS.u64LiveBlocks, "");
    dm_mem_tag_stat(YW_MEM_TAG_FIX, &stS);
    test_check("SLUB YW_MEM_TAG_FIX 0 泄漏", 0u == stS.u64LiveBlocks, "");
    dm_mem_tag_stat(YW_MEM_TAG_RERANK, &stS);
    test_check("SLUB YW_MEM_TAG_RERANK 0 泄漏", 0u == stS.u64LiveBlocks, "");
    dm_mem_tag_stat(YW_MEM_TAG_CAND, &stS);
    test_check("SLUB YW_MEM_TAG_CAND 0 泄漏", 0u == stS.u64LiveBlocks, "");
    test_check("SLUB bad_free == 0", 0u == dm_mem_bad_free_count(), "");
  }

  printf("\n[test_engine] checks=%d fails=%d\n", g_iChecks, g_iFails);
  return (0 == g_iFails) ? 0 : 1;
}
