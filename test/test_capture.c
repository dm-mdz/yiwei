/**
 ******************************************************************************
 * @file    test_capture.c
 * @brief   P2-W3 单元测试：纯 C11 长截屏拼接（TC-P2-023..025）与双循环热池贴图（TC-P2-026）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#include "capture/yw_cap_core.h"
#include "capture/yw_stitch.h"
#include <dm.h>
#include <dm/fs_util.h>
#include <dm/mem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_iPass = 0;
static int g_iFail = 0;

#define YW_CHECK(expr)                                                                             \
  do                                                                                               \
  {                                                                                                \
    (expr) ? (void)(g_iPass++)                                                                     \
           : (void)(g_iFail++, fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr));    \
  } while (0)

typedef struct yw_img
{
  uint8 *pu8Buf;
  uint32 u32W;
  uint32 u32H;
} yw_img_st;

static uint32 yw__rng(uint64 *pu64Seed, uint32 u32Mod)
{
  *pu64Seed = (*pu64Seed * 6364136223846793005ULL) + 1442695040888963407ULL;
  return (uint32)((*pu64Seed >> 33u) % (uint64)u32Mod);
}

static void yw__fill_rect(yw_img_st *pImg, uint32 x0, uint32 y0, uint32 rw, uint32 rh, uint8 r,
                          uint8 g, uint8 b)
{
  uint32 y = 0u, x = 0u;
  uint32 y1 = ((y0 + rh) > pImg->u32H) ? pImg->u32H : (y0 + rh);
  uint32 x1 = ((x0 + rw) > pImg->u32W) ? pImg->u32W : (x0 + rw);
  for (y = y0; y < y1; y++)
  {
    uint8 *pRow = pImg->pu8Buf + ((size_t)y * pImg->u32W * 4u);
    for (x = x0; x < x1; x++)
    {
      pRow[(x * 4u) + 0u] = r;
      pRow[(x * 4u) + 1u] = g;
      pRow[(x * 4u) + 2u] = b;
      pRow[(x * 4u) + 3u] = 255u;
    }
  }
}

static yw_img_st yw__make_page(uint32 u32W, uint32 u32H, uint32 u32BlankTop, uint32 u32BlankBot)
{
  yw_img_st st = {NULL, u32W, u32H};
  uint64 u64Seed = 20261208ULL;
  uint32 i = 0u;
  st.pu8Buf = (uint8 *)dm_malloc_tag((size_t)u32W * u32H * 4u, YW_MEM_TAG_CAP);
  if (NULL != st.pu8Buf)
  {
    memset(st.pu8Buf, 255, (size_t)u32W * u32H * 4u);
    for (i = 0u; i < 360u; i++)
    {
      uint32 uYRange = (u32H > (u32BlankTop + u32BlankBot + 32u))
                           ? (u32H - u32BlankTop - u32BlankBot - 32u)
                           : 1u;
      uint32 rx = yw__rng(&u64Seed, (u32W > 120u) ? (u32W - 100u) : 1u);
      uint32 ry = u32BlankTop + yw__rng(&u64Seed, uYRange);
      uint32 rw = 36u + yw__rng(&u64Seed, (u32W > 200u) ? 320u : 40u);
      uint32 rh = 8u + yw__rng(&u64Seed, 24u);
      yw__fill_rect(&st, rx, ry, rw, rh, (uint8)yw__rng(&u64Seed, 190u),
                    (uint8)yw__rng(&u64Seed, 190u), (uint8)yw__rng(&u64Seed, 190u));
    }
  }
  return st;
}

static void yw__overlay_bars(yw_img_st *pImg, uint32 u32Hdr, uint32 u32Ftr)
{
  uint32 i = 0u;
  if (u32Hdr > 0u)
  {
    yw__fill_rect(pImg, 0u, 0u, pImg->u32W, u32Hdr, 50u, 62u, 76u);
    for (i = 0u; i < 6u; i++)
    {
      yw__fill_rect(pImg, 40u + (i * 80u), u32Hdr / 3u, 48u, u32Hdr / 3u, 235u, 235u, 235u);
    }
  }
  if (u32Ftr > 0u)
  {
    uint32 y0 = pImg->u32H - u32Ftr;
    yw__fill_rect(pImg, 0u, y0, pImg->u32W, u32Ftr, 242u, 204u, 76u);
    yw__fill_rect(pImg, 48u, y0 + (u32Ftr / 3u), 240u, u32Ftr / 3u, 26u, 26u, 26u);
  }
}

static void yw__overlay_sides(yw_img_st *pImg, uint32 u32SideL, uint32 u32SideR)
{
  uint32 i = 0u;
  yw__fill_rect(pImg, 0u, 0u, u32SideL, pImg->u32H, 244u, 244u, 244u);
  yw__fill_rect(pImg, pImg->u32W - u32SideR, 0u, u32SideR, pImg->u32H, 244u, 244u, 244u);
  for (i = 0u; i < 10u; i++)
  {
    yw__fill_rect(pImg, 16u, 36u + (i * 64u), 130u, 18u, 90u, 90u, 90u);
  }
  yw__fill_rect(pImg, u32SideL - 1u, 0u, 1u, pImg->u32H, 120u, 120u, 120u);
  yw__fill_rect(pImg, pImg->u32W - u32SideR, 0u, 1u, pImg->u32H, 120u, 120u, 120u);
}

typedef struct yw_collect_ctx
{
  uint8 *pu8Out;
  uint32 u32W;
  uint32 u32MaxH;
  uint32 u32Rows;
} yw_collect_ctx_st;

static int yw__collect_row(dm_in uint32 u32Y, dm_in const uint8 *pu8Row, dm_in uint32 u32W,
                           dm_io void *pvUser)
{
  yw_collect_ctx_st *pC = (yw_collect_ctx_st *)pvUser;
  if ((u32W != pC->u32W) || (u32Y >= pC->u32MaxH))
  {
    return DM_RANGE;
  }
  memcpy(pC->pu8Out + ((size_t)u32Y * u32W * 4u), pu8Row, (size_t)u32W * 4u);
  pC->u32Rows++;
  return 0;
}

static void yw__run_stitch_round(uint32 u32Hdr, uint32 u32Ftr, uint32 u32SideL, uint32 u32SideR,
                                 bool_t bWhiteMargins)
{
  uint32 uW = 640u, uTotal = 3200u, uFH = 720u;
  yw_img_st stTall =
      yw__make_page(uW, uTotal, bWhiteMargins ? 160u : 0u, bWhiteMargins ? 160u : 0u);
  yw_img_st stFrame = {(uint8 *)dm_malloc_tag((size_t)uW * uFH * 4u, YW_MEM_TAG_CAP), uW, uFH};
  yw_stitch_t *pstSt = NULL;
  yw_stitch_info_st stInfo;
  uint64 uSeed = 13579ULL + (uint64)u32Hdr + (uint64)u32SideL;
  uint32 uOff = 0u, uStep = 0u, uFrames = 0u, uDelta = 0u;

  YW_CHECK((NULL != stTall.pu8Buf) && (NULL != stFrame.pu8Buf) &&
           (DM_SUCCESS == yw_stitch_create(&pstSt)));
  for (;;)
  {
    yw_stitch_frame_st stFr = {stFrame.pu8Buf, uW, uFH, uW * 4u};
    yw_stitch_step_et eStep;
    memcpy(stFrame.pu8Buf, stTall.pu8Buf + ((size_t)uOff * uW * 4u), (size_t)uW * uFH * 4u);
    yw__overlay_bars(&stFrame, u32Hdr, u32Ftr);
    if ((u32SideL > 0u) || (u32SideR > 0u))
    {
      yw__overlay_sides(&stFrame, u32SideL, u32SideR);
    }
    eStep = yw_stitch_add_frame(pstSt, &stFr, &uDelta);
    if (0u == uFrames)
    {
      YW_CHECK(YW_STITCH_FIRST == eStep);
    }
    else
    {
      YW_CHECK((YW_STITCH_ADDED == eStep) && (uDelta == uStep));
    }
    if (2u == uFrames)
    {
      YW_CHECK(YW_STITCH_SAME == yw_stitch_add_frame(pstSt, &stFr, &uDelta));
    }
    uFrames++;
    uStep = 70u + yw__rng(&uSeed, 240u);
    if ((uOff + uStep + uFH) > uTotal)
    {
      break;
    }
    uOff += uStep;
  }

  yw_stitch_get_info(pstSt, &stInfo);
  {
    uint32 uWantH = uOff + uFH;
    uint32 uWantW = uW - u32SideL - u32SideR;
    uint8 *pu8Got = (uint8 *)dm_malloc_tag((size_t)uWantW * uWantH * 4u, YW_MEM_TAG_CAP);
    yw_img_st stExp = {(uint8 *)dm_malloc_tag((size_t)uW * uWantH * 4u, YW_MEM_TAG_CAP), uW,
                       uWantH};
    yw_collect_ctx_st stCol = {pu8Got, uWantW, uWantH, 0u};
    bool_t bEq = DM_TRUE;
    uint32 y = 0u;

    YW_CHECK((stInfo.u32TotalHeight == uWantH) && (stInfo.u32Width == uWantW));
    if (bWhiteMargins)
    {
      YW_CHECK((0u == stInfo.u32HeaderH) && (0u == stInfo.u32FooterH));
    }
    else if ((u32Hdr > 0u) && (u32Ftr > 0u))
    {
      YW_CHECK((stInfo.u32HeaderH == u32Hdr) && (stInfo.u32FooterH == u32Ftr));
    }
    if ((u32SideL > 0u) || (u32SideR > 0u))
    {
      YW_CHECK(DM_TRUE == stInfo.bNarrowed);
    }
    YW_CHECK((NULL != pu8Got) && (NULL != stExp.pu8Buf) &&
             (DM_SUCCESS == yw_stitch_export_rows(pstSt, yw__collect_row, &stCol)) &&
             (stCol.u32Rows == uWantH));
    memcpy(stExp.pu8Buf, stTall.pu8Buf, (size_t)uW * uWantH * 4u);
    yw__overlay_bars(&stExp, u32Hdr, u32Ftr);
    for (y = 0u; y < uWantH; y++)
    {
      const uint8 *pA = pu8Got + ((size_t)y * uWantW * 4u);
      const uint8 *pB = stExp.pu8Buf + ((size_t)y * uW * 4u) + ((size_t)u32SideL * 4u);
      if (0 != memcmp(pA, pB, (size_t)uWantW * 4u))
      {
        bEq = DM_FALSE;
        break;
      }
    }
    YW_CHECK(DM_TRUE == bEq);
    dm_free_tag(pu8Got);
    dm_free_tag(stExp.pu8Buf);
  }
  yw_stitch_destroy(pstSt);
  dm_free_tag(stFrame.pu8Buf);
  dm_free_tag(stTall.pu8Buf);
}

static void test_stitch_lost_above_and_48m_budget(void)
{
  /* 1) 断片 LOST 回滚恢复 + ABOVE 检测 */
  uint32 uW = 480u, uFH = 600u, uDelta = 0u;
  yw_img_st stTall = yw__make_page(uW, 3000u, 0u, 0u);
  yw_stitch_t *pstSt = NULL;
  yw_stitch_frame_st stFr = {NULL, uW, uFH, uW * 4u};
  yw_stitch_info_st stInfo;

  YW_CHECK((NULL != stTall.pu8Buf) && (DM_SUCCESS == yw_stitch_create(&pstSt)));
  stFr.pu8Rgba = stTall.pu8Buf;
  YW_CHECK(YW_STITCH_FIRST == yw_stitch_add_frame(pstSt, &stFr, &uDelta));
  stFr.pu8Rgba = stTall.pu8Buf + ((size_t)180u * uW * 4u);
  YW_CHECK((YW_STITCH_ADDED == yw_stitch_add_frame(pstSt, &stFr, &uDelta)) && (180u == uDelta));
  /* 往回滚到断点上方 -> ABOVE */
  stFr.pu8Rgba = stTall.pu8Buf + ((size_t)60u * uW * 4u);
  YW_CHECK(YW_STITCH_ABOVE == yw_stitch_add_frame(pstSt, &stFr, &uDelta));
  /* 滚太快超过最大重叠 -> LOST，不破坏断点状态 */
  stFr.pu8Rgba = stTall.pu8Buf + ((size_t)1200u * uW * 4u);
  YW_CHECK(YW_STITCH_LOST == yw_stitch_add_frame(pstSt, &stFr, &uDelta));
  /* 回到断点附近重新向下滚 +140 -> 精准恢复 ADDED */
  stFr.pu8Rgba = stTall.pu8Buf + ((size_t)320u * uW * 4u);
  YW_CHECK((YW_STITCH_ADDED == yw_stitch_add_frame(pstSt, &stFr, &uDelta)) && (140u == uDelta));
  yw_stitch_get_info(pstSt, &stInfo);
  YW_CHECK((920u == stInfo.u32TotalHeight) && (1u == stInfo.u32StripeCount));
  yw_stitch_destroy(pstSt);
  dm_free_tag(stTall.pu8Buf);

  /* 2) 超 48M px 像素预算安全封顶：5K 宽度 4800px -> 允许最大高度 = 10000px (< 20000) */
  {
    uint32 u5kW = 4800u, u5kH = 800u;
    uint32 uStep = 300u;
    yw_img_st stWide = yw__make_page(u5kW, 11000u, 0u, 0u);
    yw_stitch_t *pstWide = NULL;
    uint32 uOff = 0u;
    bool_t bHitFull = DM_FALSE;

    YW_CHECK((NULL != stWide.pu8Buf) && (DM_SUCCESS == yw_stitch_create(&pstWide)));
    while ((uOff + u5kH) <= 11000u)
    {
      yw_stitch_frame_st stWF = {stWide.pu8Buf + ((size_t)uOff * u5kW * 4u), u5kW, u5kH, u5kW * 4u};
      yw_stitch_step_et eS = yw_stitch_add_frame(pstWide, &stWF, &uDelta);
      if (YW_STITCH_FULL == eS)
      {
        bHitFull = DM_TRUE;
        break;
      }
      uOff += uStep;
    }
    yw_stitch_get_info(pstWide, &stInfo);
    YW_CHECK((DM_TRUE == bHitFull) && (10000u == stInfo.u32MaxAllowedHeight) &&
             (((uint64)stInfo.u32Width * (uint64)stInfo.u32TotalHeight) <= YW_STITCH_MAX_PIXELS));
    yw_stitch_destroy(pstWide);
    dm_free_tag(stWide.pu8Buf);
  }
}

typedef struct yw_mock_ui
{
  dm_mutex_t stMu;
  uint32 u32Triggers;
  uint32 u32Shutdowns;
  uint8 u8LastMode;
} yw_mock_ui_st;

static int yw__mock_post_cmd(dm_in const yw_cap_cmd_st *pstCmd, dm_io void *pvUser)
{
  yw_mock_ui_st *pM = (yw_mock_ui_st *)pvUser;
  dm_mutex_lock(&pM->stMu);
  if (YW_CAP_CMD_TRIGGER == pstCmd->eKind)
  {
    pM->u32Triggers++;
    pM->u8LastMode = pstCmd->u8Mode;
  }
  else if (YW_CAP_CMD_SHUTDOWN == pstCmd->eKind)
  {
    pM->u32Shutdowns++;
  }
  dm_mutex_unlock(&pM->stMu);
  return DM_SUCCESS;
}

static bool_t yw__wait_u32(yw_mock_ui_st *pM, const uint32 *pField, uint32 uWant, uint32 uMaxMs)
{
  uint32 uElapsed = 0u;
  while (uElapsed < uMaxMs)
  {
    uint32 uCur = 0u;
    dm_mutex_lock(&pM->stMu);
    uCur = *pField;
    dm_mutex_unlock(&pM->stMu);
    if (uCur >= uWant)
    {
      return DM_TRUE;
    }
    dm_sleep(10u);
    uElapsed += 10u;
  }
  return DM_FALSE;
}

static void test_cap_core_warm_pool_and_pins(const char *pcTmpDir)
{
  yw_cap_core_cfg_st stCfg;
  yw_mock_ui_st stUi;
  yw_cap_plat_ops_st stOps = {yw__mock_post_cmd, NULL, &stUi};
  yw_cap_core_t *pstCore = NULL;
  yw_cap_core_t *pstDup = NULL;
  yw_cap_core_stats_st stStats;
  yw_cap_ui_ev_st stEv;
  uint16 u16Pin = 0u;
  uint32 i = 0u;

  memset(&stUi, 0, sizeof(stUi));
  (void)dm_mutex_init(&stUi.stMu);
  memset(&stCfg, 0, sizeof(stCfg));
  (void)snprintf(stCfg.acRunDir, sizeof(stCfg.acRunDir), "%s/run1", pcTmpDir);
  (void)snprintf(stCfg.acSaveDir, sizeof(stCfg.acSaveDir), "%s/out", pcTmpDir);
  stCfg.u32WarmMs = 120u;
  stCfg.bStandalone = DM_TRUE;
  stCfg.bSkipSignals = DM_TRUE;

  /* 1) 单实例锁抢占（冲突返回 DM_BUSY，对应退码 42）+ 无贴图热池自动退出 */
  YW_CHECK(DM_SUCCESS == yw_cap_core_create(&stCfg, &stOps, &pstCore));
  YW_CHECK(DM_BUSY == yw_cap_core_create(&stCfg, &stOps, &pstDup));
  YW_CHECK(DM_SUCCESS == yw_cap_core_start(pstCore));
  YW_CHECK(DM_TRUE == yw__wait_u32(&stUi, &stUi.u32Shutdowns, 1u, 1500u));
  yw_cap_core_get_stats(pstCore, &stStats);
  YW_CHECK(DM_TRUE == stStats.bWarmExited);
  yw_cap_core_destroy(pstCore);

  /* 2) 有贴图暂缓退出 + 12 张硬上限拦截第 13 张 + 最后一张关闭后自动退出 */
  stUi.u32Triggers = 0u;
  stUi.u32Shutdowns = 0u;
  (void)snprintf(stCfg.acRunDir, sizeof(stCfg.acRunDir), "%s/run2", pcTmpDir);
  YW_CHECK((DM_SUCCESS == yw_cap_core_create(&stCfg, &stOps, &pstCore)) &&
           (DM_SUCCESS == yw_cap_core_start(pstCore)));
  YW_CHECK(DM_SUCCESS == yw_cap_core_trigger_local(pstCore, YW_CAP_MODE_SHOT));
  YW_CHECK(DM_TRUE == yw__wait_u32(&stUi, &stUi.u32Triggers, 1u, 1000u));
  YW_CHECK(YW_ERR_CAPTURE_BUSY == yw_cap_core_trigger_local(pstCore, YW_CAP_MODE_OCR));

  /* 创建第 1 张贴图并结束截图会话 -> 等待 280ms (> 2x warm_ms) 不应退出 */
  YW_CHECK((DM_SUCCESS == yw_cap_core_try_acquire_pin(pstCore, &u16Pin)) && (1u == u16Pin));
  memset(&stEv, 0, sizeof(stEv));
  stEv.u8SessionEnd = 1u;
  YW_CHECK(DM_SUCCESS == yw_cap_core_push_ui_ev(pstCore, &stEv));
  dm_sleep(280u);
  yw_cap_core_get_stats(pstCore, &stStats);
  YW_CHECK((DM_FALSE == stStats.bWarmExited) && (DM_FALSE == stStats.bStopping) &&
           (1u == stStats.u16PinCnt) && (0u == stUi.u32Shutdowns));

  /* 贴满 12 张，第 13 张必须拦截 */
  for (i = 2u; i <= YW_CAP_PIN_LIMIT; i++)
  {
    YW_CHECK((DM_SUCCESS == yw_cap_core_try_acquire_pin(pstCore, &u16Pin)) && (i == u16Pin));
  }
  YW_CHECK((DM_RANGE == yw_cap_core_try_acquire_pin(pstCore, &u16Pin)) &&
           (YW_CAP_PIN_LIMIT == u16Pin));

  /* 逐一关闭全部 12 张贴图 -> 最后一张关闭后自动触发热池退出 */
  for (i = YW_CAP_PIN_LIMIT; i > 0u; i--)
  {
    YW_CHECK((DM_SUCCESS == yw_cap_core_release_pin(pstCore, &u16Pin)) && ((i - 1u) == u16Pin));
  }
  YW_CHECK(DM_TRUE == yw__wait_u32(&stUi, &stUi.u32Shutdowns, 1u, 1500u));
  yw_cap_core_get_stats(pstCore, &stStats);
  YW_CHECK((DM_TRUE == stStats.bWarmExited) && (0u == stStats.u16PinCnt));
  yw_cap_core_destroy(pstCore);
  dm_mutex_destroy(&stUi.stMu);
}

static void yw__convert_bgra_to_rgba(dm_in const uint8 *pu8Bgra, dm_in uint32 u32W, dm_in uint32 u32H,
                                     dm_out uint8 *pu8Rgba)
{
  uint32 y = 0u;
  uint32 x = 0u;
  for (y = 0u; y < u32H; y++)
  {
    const uint8 *pSrc = pu8Bgra + ((size_t)y * u32W * 4u);
    uint8 *pDst = pu8Rgba + ((size_t)y * u32W * 4u);
    for (x = 0u; x < u32W; x++)
    {
      pDst[(x * 4u) + 0u] = pSrc[(x * 4u) + 2u];
      pDst[(x * 4u) + 1u] = pSrc[(x * 4u) + 1u];
      pDst[(x * 4u) + 2u] = pSrc[(x * 4u) + 0u];
      pDst[(x * 4u) + 3u] = 0xFFu;
    }
  }
}

/* TC-L1-15：长截屏 BGRA->RGBA 通道转换保真、固定顶/底栏去重与 20000px 高度上限验证 */
static void test_stitch_bgra_to_rgba_and_20k_cap(void)
{
  const uint32 uW = 480u;
  const uint32 uFH = 520u;
  const uint32 uHdr = 60u;
  const uint32 uFtr = 64u;
  const uint32 uTotal = 1100u;
  const uint32 auSteps[3] = {0u, 180u, 360u};
  yw_img_st stPage = yw__make_page(uW, uTotal, 0u, 0u);
  uint8 *pu8Bgra = (uint8 *)dm_malloc_tag((size_t)uW * uFH * 4u, YW_MEM_TAG_CAP);
  uint8 *pu8Rgba = (uint8 *)dm_malloc_tag((size_t)uW * uFH * 4u, YW_MEM_TAG_CAP);
  yw_stitch_t *pstSt = NULL;
  yw_stitch_info_st stInfo;
  uint32 uDelta = 0u;
  uint32 fi = 0u;

  /* 注入纯红/纯绿/纯蓝特征条（验证 B/R 互换 0 颠倒） */
  yw__fill_rect(&stPage, 40u, 120u, 120u, 40u, 220u, 20u, 30u);
  yw__fill_rect(&stPage, 180u, 280u, 120u, 40u, 25u, 200u, 40u);
  yw__fill_rect(&stPage, 300u, 520u, 120u, 40u, 30u, 60u, 230u);

  YW_CHECK((NULL != stPage.pu8Buf) && (NULL != pu8Bgra) && (NULL != pu8Rgba) &&
           (DM_SUCCESS == yw_stitch_create(&pstSt)));
  for (fi = 0u; fi < 3u; fi++)
  {
    uint32 y = 0u, x = 0u;
    yw_img_st stTmp = {(uint8 *)dm_malloc_tag((size_t)uW * uFH * 4u, YW_MEM_TAG_CAP), uW, uFH};
    yw_stitch_frame_st stFr = {pu8Rgba, uW, uFH, uW * 4u};
    yw_stitch_step_et eS;
    YW_CHECK(NULL != stTmp.pu8Buf);
    memcpy(stTmp.pu8Buf, stPage.pu8Buf + ((size_t)auSteps[fi] * uW * 4u), (size_t)uW * uFH * 4u);
    yw__overlay_bars(&stTmp, uHdr, uFtr);
    /* 模拟 Win32 BitBlt 产出的 32bpp BGRA 帧（Alpha=0 检验转换后置 0xFF） */
    for (y = 0u; y < uFH; y++)
    {
      const uint8 *pSrc = stTmp.pu8Buf + ((size_t)y * uW * 4u);
      uint8 *pDst = pu8Bgra + ((size_t)y * uW * 4u);
      for (x = 0u; x < uW; x++)
      {
        pDst[(x * 4u) + 0u] = pSrc[(x * 4u) + 2u]; /* B */
        pDst[(x * 4u) + 1u] = pSrc[(x * 4u) + 1u]; /* G */
        pDst[(x * 4u) + 2u] = pSrc[(x * 4u) + 0u]; /* R */
        pDst[(x * 4u) + 3u] = 0x00u;               /* 未设 Alpha */
      }
    }
    dm_free_tag(stTmp.pu8Buf);
    yw__convert_bgra_to_rgba(pu8Bgra, uW, uFH, pu8Rgba);
    eS = yw_stitch_add_frame(pstSt, &stFr, &uDelta);
    if (0u == fi)
    {
      YW_CHECK(YW_STITCH_FIRST == eS);
    }
    else
    {
      YW_CHECK((YW_STITCH_ADDED == eS) && (180u == uDelta));
    }
  }
  yw_stitch_get_info(pstSt, &stInfo);
  YW_CHECK((880u == stInfo.u32TotalHeight) && (uHdr == stInfo.u32HeaderH) &&
           (uFtr == stInfo.u32FooterH));
  {
    uint8 *pu8Out = (uint8 *)dm_malloc_tag((size_t)uW * 880u * 4u, YW_MEM_TAG_CAP);
    yw_collect_ctx_st stCol = {pu8Out, uW, 880u, 0u};
    const uint8 *pRed = NULL;
    const uint8 *pGrn = NULL;
    const uint8 *pBlu = NULL;
    YW_CHECK((NULL != pu8Out) &&
             (DM_SUCCESS == yw_stitch_export_rows(pstSt, yw__collect_row, &stCol)) &&
             (880u == stCol.u32Rows));
    pRed = pu8Out + ((size_t)130u * uW + 60u) * 4u;
    pGrn = pu8Out + ((size_t)290u * uW + 200u) * 4u;
    pBlu = pu8Out + ((size_t)530u * uW + 320u) * 4u;
    YW_CHECK((220u == pRed[0]) && (20u == pRed[1]) && (30u == pRed[2]) && (0xFFu == pRed[3]));
    YW_CHECK((25u == pGrn[0]) && (200u == pGrn[1]) && (40u == pGrn[2]) && (0xFFu == pGrn[3]));
    YW_CHECK((30u == pBlu[0]) && (60u == pBlu[1]) && (230u == pBlu[2]) && (0xFFu == pBlu[3]));
    dm_free_tag(pu8Out);
  }
  yw_stitch_destroy(pstSt);
  dm_free_tag(pu8Rgba);
  dm_free_tag(pu8Bgra);
  dm_free_tag(stPage.pu8Buf);

  /* 超 20000px 高度上限优雅封顶（窄宽 320px，仅受 YW_STITCH_MAX_HEIGHT=20000 约束） */
  {
    const uint32 uNW = 320u;
    const uint32 uNFH = 1000u;
    const uint32 uStep = 400u;
    yw_img_st stLong = yw__make_page(uNW, 21200u, 0u, 0u);
    yw_stitch_t *pstLong = NULL;
    uint32 uOff = 0u;
    bool_t bFull = DM_FALSE;

    YW_CHECK((NULL != stLong.pu8Buf) && (DM_SUCCESS == yw_stitch_create(&pstLong)));
    while ((uOff + uNFH) <= 21200u)
    {
      yw_stitch_frame_st stFr = {stLong.pu8Buf + ((size_t)uOff * uNW * 4u), uNW, uNFH, uNW * 4u};
      if (YW_STITCH_FULL == yw_stitch_add_frame(pstLong, &stFr, &uDelta))
      {
        bFull = DM_TRUE;
        break;
      }
      uOff += uStep;
    }
    yw_stitch_get_info(pstLong, &stInfo);
    YW_CHECK((DM_TRUE == bFull) && (YW_STITCH_MAX_HEIGHT == stInfo.u32MaxAllowedHeight) &&
             (stInfo.u32TotalHeight <= YW_STITCH_MAX_HEIGHT));
    yw_stitch_destroy(pstLong);
    dm_free_tag(stLong.pu8Buf);
  }
}

int main(int argc, char **argv)
{
  char acTmp[256];
  (void)snprintf(acTmp, sizeof(acTmp), "%s", (argc > 1) ? argv[1] : "/tmp/yw_capture_test");
  (void)dm_fs_rm_rf(acTmp);
  (void)dm_fs_mkdir_p(acTmp, 0755);
  dm_mem_tag_name(YW_MEM_TAG_CAP, "yw.capture");

  yw__run_stitch_round(0u, 0u, 0u, 0u, DM_FALSE);
  yw__run_stitch_round(70u, 96u, 0u, 0u, DM_FALSE);
  yw__run_stitch_round(0u, 0u, 0u, 0u, DM_TRUE);
  yw__run_stitch_round(0u, 0u, 180u, 100u, DM_FALSE);
  test_stitch_lost_above_and_48m_budget();
  test_stitch_bgra_to_rgba_and_20k_cap();
  test_cap_core_warm_pool_and_pins(acTmp);

  (void)dm_fs_rm_rf(acTmp);
  (void)fprintf(stdout, "test_capture: %d passed, %d failed\n", g_iPass, g_iFail);
  return (0 == g_iFail) ? 0 : 1;
}
