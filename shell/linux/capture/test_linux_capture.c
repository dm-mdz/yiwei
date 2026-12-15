/**
 ******************************************************************************
 * @file    test_linux_capture.c
 * @brief   Linux 截图子系统自动化单测（无头可跑：平台创建/销毁、标注像素、PNG 头、长截屏与 OCR）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#define DM_LOG_MOD "yiwei.cap.lnx.test"
#include "yw_linux_cap_int.h"

#include <dm/fs_util.h>
#include <dm/mem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if defined(YW_HAVE_PANGOCAIRO)
#include <pango/pangocairo.h>
#endif

static int g_iPass = 0;
static int g_iFail = 0;

#define YW_CHECK(expr)                                                                             \
  do                                                                                               \
  {                                                                                                \
    (expr) ? (void)(g_iPass++)                                                                     \
           : (void)(g_iFail++, fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr));    \
  } while (0)

static bool_t yw__check_png_magic(const char *pcPath)
{
  static const uint8 s_au8Magic[8] = {0x89u, 0x50u, 0x4Eu, 0x47u, 0x0Du, 0x0Au, 0x1Au, 0x0Au};
  uint8 au8Hdr[8];
  FILE *pstFp = fopen(pcPath, "rb");
  size_t uRd = 0u;

  if (NULL == pstFp)
  {
    return DM_FALSE;
  }
  uRd = fread(au8Hdr, 1u, 8u, pstFp);
  (void)fclose(pstFp);
  return ((8u == uRd) && (0 == memcmp(au8Hdr, s_au8Magic, 8u))) ? DM_TRUE : DM_FALSE;
}

static void yw__fill_solid(yw_lnx_img_st *pstImg, uint8 uR, uint8 uG, uint8 uB, uint8 uA)
{
  uint32 u32Y = 0u;
  uint32 u32X = 0u;
  for (u32Y = 0u; u32Y < pstImg->u32H; u32Y++)
  {
    uint8 *pu8Row = pstImg->pu8Rgba + ((size_t)u32Y * pstImg->u32Stride);
    for (u32X = 0u; u32X < pstImg->u32W; u32X++)
    {
      pu8Row[(size_t)u32X * 4u + 0u] = uR;
      pu8Row[(size_t)u32X * 4u + 1u] = uG;
      pu8Row[(size_t)u32X * 4u + 2u] = uB;
      pu8Row[(size_t)u32X * 4u + 3u] = uA;
    }
  }
}

typedef struct yw__test_life_probe
{
  uint32 u32Fired;
  uint32 u32Freed;
} yw__test_life_probe_st;

static gboolean yw__test_life_cb(gpointer pvUser)
{
  yw__test_life_probe_st *pstP = (yw__test_life_probe_st *)pvUser;
  if (NULL != pstP)
  {
    pstP->u32Fired++;
  }
  return G_SOURCE_REMOVE;
}

static void yw__test_life_destroy(gpointer pvUser)
{
  yw__test_life_probe_st *pstP = (yw__test_life_probe_st *)pvUser;
  if (NULL != pstP)
  {
    pstP->u32Freed++;
  }
}

static void yw__test_plat_lifecycle_and_pins(const char *pcTmpDir)
{
  yw_cap_core_cfg_st stCfg;
  yw_cap_core_t *pstCore = NULL;
  yw_cap_plat_ops_st stOps;
  yw_cap_cmd_st stQuit;
  yw_cap_core_stats_st stStats;
  yw_lnx_cap_plat_st *pstPlat = NULL;
  yw_lnx_plat_life_st *pstLife = NULL;
  yw__test_life_probe_st stProbe;
  uint16 u16Cnt = 0u;
  uint32 u32I = 0u;

  memset(&stCfg, 0, sizeof(stCfg));
  memset(&stOps, 0, sizeof(stOps));
  memset(&stQuit, 0, sizeof(stQuit));
  memset(&stProbe, 0, sizeof(stProbe));
  (void)snprintf(stCfg.acRunDir, sizeof(stCfg.acRunDir), "%.*s/run",
                 (int)(sizeof(stCfg.acRunDir) - 5u), pcTmpDir);
  (void)snprintf(stCfg.acSaveDir, sizeof(stCfg.acSaveDir), "%.*s/save",
                 (int)(sizeof(stCfg.acSaveDir) - 6u), pcTmpDir);
  stCfg.u16Slot = 1u;
  stCfg.u32WarmMs = 5000u;
  stCfg.bStandalone = DM_TRUE;
  stCfg.bSkipSignals = DM_TRUE;

  YW_CHECK(DM_SUCCESS == yw_cap_core_create(&stCfg, NULL, &pstCore));
  YW_CHECK(NULL != pstCore);
  if (NULL == pstCore)
  {
    return;
  }
  YW_CHECK(DM_SUCCESS == yw_cap_plat_create(pstCore, stCfg.acSaveDir, &stOps));
  YW_CHECK((NULL != stOps.pfPostCmd) && (NULL != stOps.pfRunUiLoop) && (NULL != stOps.pvUser));
  YW_CHECK(DM_SUCCESS == yw_cap_core_set_plat_ops(pstCore, &stOps));
  YW_CHECK(DM_SUCCESS == yw_cap_core_start(pstCore));

  /* 验证贴图硬上限 12 张与热池统计 */
  for (u32I = 0u; u32I < YW_CAP_PIN_LIMIT; u32I++)
  {
    YW_CHECK(DM_SUCCESS == yw_cap_core_try_acquire_pin(pstCore, &u16Cnt));
    YW_CHECK((uint16)(u32I + 1u) == u16Cnt);
  }
  YW_CHECK(DM_RANGE == yw_cap_core_try_acquire_pin(pstCore, &u16Cnt));
  for (u32I = 0u; u32I < YW_CAP_PIN_LIMIT; u32I++)
  {
    YW_CHECK(DM_SUCCESS == yw_cap_core_release_pin(pstCore, &u16Cnt));
  }
  yw_cap_core_get_stats(pstCore, &stStats);
  YW_CHECK(0u == stStats.u16PinCnt);

  /* 发送 SHUTDOWN 后验证 UI 循环立即安全退出，并实证 destroy 回收未派发 GSource 与存活令牌 */
  stQuit.eKind = YW_CAP_CMD_SHUTDOWN;
  YW_CHECK(DM_SUCCESS == stOps.pfPostCmd(&stQuit, stOps.pvUser));
  YW_CHECK(DM_SUCCESS == stOps.pfRunUiLoop(stOps.pvUser));

  pstPlat = (yw_lnx_cap_plat_st *)stOps.pvUser;
  pstLife = yw_lnx_life_ref(pstPlat->pstLife);
  YW_CHECK(NULL != pstLife);
  YW_CHECK(DM_TRUE ==
           yw_lnx_life_post_idle(pstLife, yw__test_life_cb, &stProbe, yw__test_life_destroy));

  yw_cap_core_stop(pstCore);
  yw_cap_core_destroy(pstCore);
  yw_cap_plat_destroy(stOps.pvUser);

  /* destroy 后待派发 idle 已被 g_source_destroy 销毁且永不触发，迟到投递被 bDead 拦截 */
  while (TRUE == g_main_context_iteration(g_main_context_default(), FALSE))
  {
    u32I++;
  }
  YW_CHECK(0u == stProbe.u32Fired);
  YW_CHECK(1u == stProbe.u32Freed);
  YW_CHECK(DM_FALSE ==
           yw_lnx_life_post_idle(pstLife, yw__test_life_cb, &stProbe, yw__test_life_destroy));
  yw_lnx_life_unref(pstLife);
}

static void yw__test_annot_and_png(const char *pcTmpDir)
{
  yw_lnx_img_st stBase;
  yw_lnx_img_st stWork;
  yw_lnx_img_st stLoaded;
  yw_lnx_annot_stack_st stStack;
  yw_lnx_annot_item_st stIt;
  yw_lnx_pt_st stOff = {0, 0};
  char acSaveDir[YW_CAP_PATH_MAX];
  char acOutPath[YW_CAP_PATH_MAX];
  const uint8 *pu8Px = NULL;
  uint32 u32Y = 0u;
  uint32 u32X = 0u;

  memset(&stBase, 0, sizeof(stBase));
  memset(&stWork, 0, sizeof(stWork));
  memset(&stLoaded, 0, sizeof(stLoaded));
  yw_lnx_annot_reset(&stStack);

  YW_CHECK(DM_SUCCESS == yw_lnx_img_alloc(240u, 180u, &stBase));
  yw__fill_solid(&stBase, 255u, 255u, 255u, 255u);
  /* 在右下角铺设高反差黑白棋盘格供马赛克实证 */
  for (u32Y = 120u; u32Y < 160u; u32Y++)
  {
    uint8 *pu8Row = stBase.pu8Rgba + ((size_t)u32Y * stBase.u32Stride);
    for (u32X = 140u; u32X < 200u; u32X++)
    {
      uint8 uVal = (0u == ((u32X + u32Y) & 1u)) ? 0u : 255u;
      pu8Row[(size_t)u32X * 4u + 0u] = uVal;
      pu8Row[(size_t)u32X * 4u + 1u] = uVal;
      pu8Row[(size_t)u32X * 4u + 2u] = uVal;
      pu8Row[(size_t)u32X * 4u + 3u] = 255u;
    }
  }

  /* 1. 苇金矩形 */
  memset(&stIt, 0, sizeof(stIt));
  stIt.eTool = YW_LNX_TOOL_RECT;
  stIt.u32Rgb = YW_LNX_COL_GOLD;
  stIt.i32Width = 4;
  stIt.stStart.i32X = 20;
  stIt.stStart.i32Y = 20;
  stIt.stEnd.i32X = 100;
  stIt.stEnd.i32Y = 80;
  YW_CHECK(DM_SUCCESS == yw_lnx_annot_push(&stStack, &stIt));

  /* 2. 红色椭圆 */
  memset(&stIt, 0, sizeof(stIt));
  stIt.eTool = YW_LNX_TOOL_ELLIPSE;
  stIt.u32Rgb = YW_LNX_COL_RED;
  stIt.i32Width = 4;
  stIt.stStart.i32X = 120;
  stIt.stStart.i32Y = 20;
  stIt.stEnd.i32X = 200;
  stIt.stEnd.i32Y = 80;
  YW_CHECK(DM_SUCCESS == yw_lnx_annot_push(&stStack, &stIt));

  /* 3. 蓝色箭头 */
  memset(&stIt, 0, sizeof(stIt));
  stIt.eTool = YW_LNX_TOOL_ARROW;
  stIt.u32Rgb = YW_LNX_COL_BLUE;
  stIt.i32Width = 4;
  stIt.stStart.i32X = 20;
  stIt.stStart.i32Y = 100;
  stIt.stEnd.i32X = 110;
  stIt.stEnd.i32Y = 100;
  YW_CHECK(DM_SUCCESS == yw_lnx_annot_push(&stStack, &stIt));

  /* 4. 墨黑画笔 */
  memset(&stIt, 0, sizeof(stIt));
  stIt.eTool = YW_LNX_TOOL_PEN;
  stIt.u32Rgb = YW_LNX_COL_INK;
  stIt.i32Width = 4;
  stIt.astPts[0].i32X = 20;
  stIt.astPts[0].i32Y = 140;
  stIt.astPts[1].i32X = 80;
  stIt.astPts[1].i32Y = 140;
  stIt.u32PtCnt = 2u;
  YW_CHECK(DM_SUCCESS == yw_lnx_annot_push(&stStack, &stIt));

  /* 5. 马赛克 */
  memset(&stIt, 0, sizeof(stIt));
  stIt.eTool = YW_LNX_TOOL_MOSAIC;
  stIt.i32Width = 4;
  stIt.stStart.i32X = 140;
  stIt.stStart.i32Y = 120;
  stIt.stEnd.i32X = 200;
  stIt.stEnd.i32Y = 160;
  YW_CHECK(DM_SUCCESS == yw_lnx_annot_push(&stStack, &stIt));
  YW_CHECK(5u == stStack.u32Count);

  /* 克隆渲染并实证像素 */
  YW_CHECK(DM_SUCCESS == yw_lnx_img_clone(&stBase, &stWork));
  YW_CHECK(DM_SUCCESS == yw_lnx_annot_render_rgba(&stWork, &stOff, &stStack, NULL));

  /* 矩形上边线 (60, 20) 应为品牌苇金 #F2B705 (242, 183, 5) */
  pu8Px = stWork.pu8Rgba + ((size_t)20u * stWork.u32Stride) + ((size_t)60u * 4u);
  YW_CHECK((pu8Px[0] >= 235u) && (pu8Px[1] >= 175u) && (pu8Px[1] <= 190u) && (pu8Px[2] <= 15u));

  /* 画笔线段 (50, 140) 应为墨黑 #1A1A1A (26, 26, 26) */
  pu8Px = stWork.pu8Rgba + ((size_t)140u * stWork.u32Stride) + ((size_t)50u * 4u);
  YW_CHECK((pu8Px[0] <= 40u) && (pu8Px[1] <= 40u) && (pu8Px[2] <= 40u));

  /* 马赛克区域内相邻两像素 (150, 130) 与 (151, 130) 均化后应同色（中灰 ~127） */
  pu8Px = stWork.pu8Rgba + ((size_t)130u * stWork.u32Stride) + ((size_t)150u * 4u);
  YW_CHECK((pu8Px[0] >= 110u) && (pu8Px[0] <= 145u) && (pu8Px[0] == pu8Px[4]));

  /* PNG 保存与魔数/回读校验 */
  (void)snprintf(acSaveDir, sizeof(acSaveDir), "%s/png_out", pcTmpDir);
  acOutPath[0] = '\0';
  YW_CHECK(DM_SUCCESS == yw_lnx_png_save_file(&stWork, acSaveDir, acOutPath, sizeof(acOutPath)));
  YW_CHECK('\0' != acOutPath[0]);
  YW_CHECK(DM_TRUE == yw__check_png_magic(acOutPath));
  YW_CHECK(DM_SUCCESS == yw_lnx_png_load_file(acOutPath, &stLoaded));
  YW_CHECK((stLoaded.u32W == stWork.u32W) && (stLoaded.u32H == stWork.u32H));
  if ((stLoaded.u32W == stWork.u32W) && (stLoaded.u32H == stWork.u32H))
  {
    YW_CHECK(0 == memcmp(stLoaded.pu8Rgba, stWork.pu8Rgba,
                         (size_t)stWork.u32W * (size_t)stWork.u32H * 4u));
  }
  yw_lnx_img_free(&stLoaded);
  yw_lnx_img_free(&stWork);

  /* 撤销全部 5 步后应恢复为原始底图 */
  for (u32X = 0u; u32X < 5u; u32X++)
  {
    YW_CHECK(DM_SUCCESS == yw_lnx_annot_undo(&stStack));
  }
  YW_CHECK(0u == stStack.u32Count);
  YW_CHECK(DM_SUCCESS == yw_lnx_img_clone(&stBase, &stWork));
  YW_CHECK(DM_SUCCESS == yw_lnx_annot_render_rgba(&stWork, &stOff, &stStack, NULL));
  pu8Px = stWork.pu8Rgba + ((size_t)20u * stWork.u32Stride) + ((size_t)60u * 4u);
  YW_CHECK((255u == pu8Px[0]) && (255u == pu8Px[1]) && (255u == pu8Px[2]));
  yw_lnx_img_free(&stWork);

  /* 重做 1 步恢复苇金矩形 */
  YW_CHECK(DM_SUCCESS == yw_lnx_annot_redo(&stStack));
  YW_CHECK(1u == stStack.u32Count);
  yw_lnx_img_free(&stBase);
}

static void yw__fill_checker(yw_lnx_img_st *pstImg, uint32 u32X0, uint32 u32Y0, uint32 u32X1,
                             uint32 u32Y1)
{
  uint32 u32Y = 0u;
  uint32 u32X = 0u;

  for (u32Y = u32Y0; (u32Y < u32Y1) && (u32Y < pstImg->u32H); u32Y++)
  {
    uint8 *pu8Row = pstImg->pu8Rgba + ((size_t)u32Y * pstImg->u32Stride);
    for (u32X = u32X0; (u32X < u32X1) && (u32X < pstImg->u32W); u32X++)
    {
      uint8 uVal = (0u == ((u32X + u32Y) & 1u)) ? 0u : 255u;
      pu8Row[(size_t)u32X * 4u + 0u] = uVal;
      pu8Row[(size_t)u32X * 4u + 1u] = uVal;
      pu8Row[(size_t)u32X * 4u + 2u] = uVal;
      pu8Row[(size_t)u32X * 4u + 3u] = 255u;
    }
  }
}

static void yw__test_mosaic_non_origin_and_hidpi(void)
{
  yw_lnx_img_st stFull;
  yw_lnx_img_st stCrop;
  yw_lnx_annot_stack_st stStack;
  yw_lnx_annot_item_st stIt;
  yw_lnx_rect_st stSel;
  yw_lnx_pt_st stOff;
  const uint8 *pu8Px = NULL;

  memset(&stFull, 0, sizeof(stFull));
  memset(&stCrop, 0, sizeof(stCrop));

  /* 场景 A：非原点选区裁剪 (x=60, y=50, w=100, h=80) + 全图坐标马赛克导出 */
  YW_CHECK(DM_SUCCESS == yw_lnx_img_alloc(240u, 180u, &stFull));
  yw__fill_solid(&stFull, 255u, 255u, 255u, 255u);
  yw__fill_checker(&stFull, 70u, 60u, 140u, 110u);
  yw__fill_checker(&stFull, 140u, 110u, 200u, 150u);

  stSel.i32X = 60;
  stSel.i32Y = 50;
  stSel.i32W = 100;
  stSel.i32H = 80;
  YW_CHECK(DM_SUCCESS == yw_lnx_img_crop(&stFull, &stSel, &stCrop));

  yw_lnx_annot_reset(&stStack);
  memset(&stIt, 0, sizeof(stIt));
  stIt.eTool = YW_LNX_TOOL_MOSAIC;
  stIt.i32Width = 4;
  stIt.stStart.i32X = 70;
  stIt.stStart.i32Y = 60;
  stIt.stEnd.i32X = 140;
  stIt.stEnd.i32Y = 110;
  YW_CHECK(DM_SUCCESS == yw_lnx_annot_push(&stStack, &stIt));

  stOff.i32X = stSel.i32X;
  stOff.i32Y = stSel.i32Y;
  YW_CHECK(DM_SUCCESS == yw_lnx_annot_render_rgba(&stCrop, &stOff, &stStack, NULL));

  /* 裁剪图局部 (20, 20) 与 (21, 20) 对应全图 (80, 70)，马赛克均化后应为中灰且同色 */
  pu8Px = stCrop.pu8Rgba + ((size_t)20u * stCrop.u32Stride) + ((size_t)20u * 4u);
  YW_CHECK((pu8Px[0] >= 110u) && (pu8Px[0] <= 145u) && (pu8Px[0] == pu8Px[4]));
  /* 裁剪图局部 (2, 2) 在马赛克区外，应保持原始纯白 */
  pu8Px = stCrop.pu8Rgba + ((size_t)2u * stCrop.u32Stride) + ((size_t)2u * 4u);
  YW_CHECK((255u == pu8Px[0]) && (255u == pu8Px[1]) && (255u == pu8Px[2]));
  yw_lnx_img_free(&stCrop);

  /* 场景 B：远偏移裁剪 (x=130, y=100, w=80, h=60)，offX > cropW 时马赛克绝不静默消失 */
  stSel.i32X = 130;
  stSel.i32Y = 100;
  stSel.i32W = 80;
  stSel.i32H = 60;
  YW_CHECK(DM_SUCCESS == yw_lnx_img_crop(&stFull, &stSel, &stCrop));

  yw_lnx_annot_reset(&stStack);
  memset(&stIt, 0, sizeof(stIt));
  stIt.eTool = YW_LNX_TOOL_MOSAIC;
  stIt.i32Width = 4;
  stIt.stStart.i32X = 140;
  stIt.stStart.i32Y = 110;
  stIt.stEnd.i32X = 200;
  stIt.stEnd.i32Y = 150;
  YW_CHECK(DM_SUCCESS == yw_lnx_annot_push(&stStack, &stIt));

  stOff.i32X = stSel.i32X;
  stOff.i32Y = stSel.i32Y;
  YW_CHECK(DM_SUCCESS == yw_lnx_annot_render_rgba(&stCrop, &stOff, &stStack, NULL));

  pu8Px = stCrop.pu8Rgba + ((size_t)20u * stCrop.u32Stride) + ((size_t)20u * 4u);
  YW_CHECK((pu8Px[0] >= 110u) && (pu8Px[0] <= 145u) && (pu8Px[0] == pu8Px[4]));
  yw_lnx_img_free(&stCrop);
  yw_lnx_img_free(&stFull);

  /* 场景 C：HiDPI 2x 预览按比例采样物理 stFrozen（棋盘格位于物理 80..120, 60..100） */
  {
    yw_lnx_img_st stPhys;
    yw_lnx_img_st stView;
    cairo_surface_t *pstSurf = NULL;
    cairo_t *pstCr = NULL;
    yw_lnx_annot_xform_st stXf = {0, 0, 2.0, 2.0};

    memset(&stPhys, 0, sizeof(stPhys));
    memset(&stView, 0, sizeof(stView));
    YW_CHECK(DM_SUCCESS == yw_lnx_img_alloc(160u, 120u, &stPhys));
    yw__fill_solid(&stPhys, 255u, 255u, 255u, 255u);
    yw__fill_checker(&stPhys, 80u, 60u, 120u, 100u);

    yw_lnx_annot_reset(&stStack);
    memset(&stIt, 0, sizeof(stIt));
    stIt.eTool = YW_LNX_TOOL_MOSAIC;
    stIt.i32Width = 2;
    stIt.stStart.i32X = 40;
    stIt.stStart.i32Y = 30;
    stIt.stEnd.i32X = 60;
    stIt.stEnd.i32Y = 50;
    YW_CHECK(DM_SUCCESS == yw_lnx_annot_push(&stStack, &stIt));

    pstSurf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 80, 60);
    YW_CHECK(NULL != pstSurf);
    if (NULL != pstSurf)
    {
      pstCr = cairo_create(pstSurf);
      cairo_set_source_rgb(pstCr, 1.0, 1.0, 1.0);
      cairo_paint(pstCr);
      yw_lnx_annot_render_cairo(pstCr, &stPhys, &stXf, &stStack, NULL);
      cairo_destroy(pstCr);
      YW_CHECK(DM_SUCCESS == yw_lnx_cairo_to_img(pstSurf, &stView));
      cairo_surface_destroy(pstSurf);

      pu8Px = stView.pu8Rgba + ((size_t)32u * stView.u32Stride) + ((size_t)42u * 4u);
      YW_CHECK((pu8Px[0] >= 110u) && (pu8Px[0] <= 145u) && (pu8Px[0] == pu8Px[4]));
      yw_lnx_img_free(&stView);
    }
    yw_lnx_img_free(&stPhys);
  }
}

static void yw__test_long_stitch_png(const char *pcTmpDir)
{
  const uint32 u32W = 240u;
  const uint32 u32DocH = 600u;
  const uint32 u32WinH = 240u;
  yw_lnx_img_st stDoc;
  yw_lnx_img_st stLoaded;
  yw_stitch_t *pstSt = NULL;
  yw_stitch_frame_st stFr;
  yw_stitch_info_st stInfo;
  uint32 u32Delta = 0u;
  uint32 u32Y = 0u;
  uint32 u32X = 0u;
  char acSaveDir[YW_CAP_PATH_MAX];
  char acPngPath[YW_CAP_PATH_MAX];

  memset(&stDoc, 0, sizeof(stDoc));
  memset(&stLoaded, 0, sizeof(stLoaded));
  memset(&stInfo, 0, sizeof(stInfo));

  /* 生成每行高度特征唯一的合成长图，确保 yw_stitch 精确配准位移 */
  YW_CHECK(DM_SUCCESS == yw_lnx_img_alloc(u32W, u32DocH, &stDoc));
  for (u32Y = 0u; u32Y < u32DocH; u32Y++)
  {
    uint8 *pu8Row = stDoc.pu8Rgba + ((size_t)u32Y * stDoc.u32Stride);
    uint32 uBand = u32Y / 17u;
    for (u32X = 0u; u32X < u32W; u32X++)
    {
      uint32 uHash = ((u32Y * 37u) ^ (u32X * 13u) ^ (uBand * 97u));
      uint8 uR = (uint8)(40u + ((uHash + u32Y) % 190u));
      uint8 uG = (uint8)(30u + (((uHash >> 3u) + u32X) % 190u));
      uint8 uB = (uint8)(50u + (((uHash >> 5u) + uBand * 19u) % 180u));
      pu8Row[(size_t)u32X * 4u + 0u] = uR;
      pu8Row[(size_t)u32X * 4u + 1u] = uG;
      pu8Row[(size_t)u32X * 4u + 2u] = uB;
      pu8Row[(size_t)u32X * 4u + 3u] = 255u;
    }
  }

  YW_CHECK(DM_SUCCESS == yw_stitch_create(&pstSt));
  YW_CHECK(NULL != pstSt);
  if (NULL != pstSt)
  {
    stFr.u32Width = u32W;
    stFr.u32Height = u32WinH;
    stFr.u32Stride = stDoc.u32Stride;

    stFr.pu8Rgba = stDoc.pu8Rgba + ((size_t)0u * stDoc.u32Stride);
    YW_CHECK(YW_STITCH_FIRST == yw_stitch_add_frame(pstSt, &stFr, &u32Delta));

    stFr.pu8Rgba = stDoc.pu8Rgba + ((size_t)100u * stDoc.u32Stride);
    YW_CHECK(YW_STITCH_ADDED == yw_stitch_add_frame(pstSt, &stFr, &u32Delta));
    YW_CHECK(100u == u32Delta);

    stFr.pu8Rgba = stDoc.pu8Rgba + ((size_t)200u * stDoc.u32Stride);
    YW_CHECK(YW_STITCH_ADDED == yw_stitch_add_frame(pstSt, &stFr, &u32Delta));
    YW_CHECK(100u == u32Delta);

    yw_stitch_get_info(pstSt, &stInfo);
    YW_CHECK((u32W == stInfo.u32Width) && (440u == stInfo.u32TotalHeight));

    (void)snprintf(acSaveDir, sizeof(acSaveDir), "%.*s/long_out",
                   (int)(sizeof(acSaveDir) - 10u), pcTmpDir);
    acPngPath[0] = '\0';
    YW_CHECK(DM_SUCCESS == yw_lnx_scroll_export_png(pstSt, acSaveDir, acPngPath, sizeof(acPngPath)));
    YW_CHECK(DM_TRUE == yw__check_png_magic(acPngPath));
    YW_CHECK(DM_SUCCESS == yw_lnx_png_load_file(acPngPath, &stLoaded));
    YW_CHECK((u32W == stLoaded.u32W) && (440u == stLoaded.u32H));
    yw_lnx_img_free(&stLoaded);
    yw_stitch_destroy(pstSt);
  }
  yw_lnx_img_free(&stDoc);
}

static int yw__render_ocr_sample(yw_lnx_img_st *pstOut)
{
  const int iW = 640;
  const int iH = 140;
  cairo_surface_t *pstSurf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, iW, iH);
  cairo_t *pstCr = NULL;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSurf) || (CAIRO_STATUS_SUCCESS != cairo_surface_status(pstSurf)))
  {
    if (NULL != pstSurf)
    {
      cairo_surface_destroy(pstSurf);
    }
    return DM_ALLOC;
  }
  pstCr = cairo_create(pstSurf);
  cairo_set_source_rgb(pstCr, 1.0, 1.0, 1.0);
  cairo_paint(pstCr);
  cairo_set_source_rgb(pstCr, 0.0, 0.0, 0.0);

#if defined(YW_HAVE_PANGOCAIRO)
  {
    PangoLayout *pstLay = pango_cairo_create_layout(pstCr);
    PangoFontDescription *pstDesc = pango_font_description_from_string("Sans Bold 34");
    pango_layout_set_font_description(pstLay, pstDesc);
    pango_layout_set_text(pstLay, "一苇测试 Hello 2026", -1);
    cairo_move_to(pstCr, 36.0, 40.0);
    pango_cairo_show_layout(pstCr, pstLay);
    pango_font_description_free(pstDesc);
    g_object_unref(pstLay);
  }
#else
  cairo_select_font_face(pstCr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
  cairo_set_font_size(pstCr, 42.0);
  cairo_move_to(pstCr, 40.0, 88.0);
  cairo_show_text(pstCr, "Yiwei OCR 2026");
#endif

  cairo_destroy(pstCr);
  iRc = yw_lnx_cairo_to_img(pstSurf, pstOut);
  cairo_surface_destroy(pstSurf);
  return iRc;
}

static void yw__test_offline_ocr(void)
{
  yw_lnx_ocr_res_st stRes;
  yw_lnx_img_st stSample;
  uint8 au8Tiny[4] = {0u, 0u, 0u, 255u};
  yw_lnx_img_st stTiny = {au8Tiny, 1u, 1u, 4u};
  int iRc = 0;

  memset(&stRes, 0, sizeof(stRes));
  memset(&stSample, 0, sizeof(stSample));

  /* 非法入参安全拒绝 */
  YW_CHECK(YW_LNX_OCR_ERR_INVALID == yw_lnx_ocr_recognize_rgba(NULL, &stRes));
  YW_CHECK(YW_LNX_OCR_ERR_INVALID == yw_lnx_ocr_recognize_rgba(&stTiny, &stRes));
  yw_lnx_ocr_res_free(&stRes);

  /* 高对比度中英文合成图离线 OCR 闭环 */
  YW_CHECK(DM_SUCCESS == yw__render_ocr_sample(&stSample));
  if (NULL != stSample.pu8Rgba)
  {
    iRc = yw_lnx_ocr_recognize_rgba(&stSample, &stRes);
    if (YW_LNX_OCR_OK == iRc)
    {
      bool_t bHit = DM_FALSE;
      YW_CHECK((NULL != stRes.pcText) && (stRes.u32Len > 0u));
      if (NULL != stRes.pcText)
      {
        bHit = ((NULL != strstr(stRes.pcText, "Hello")) || (NULL != strstr(stRes.pcText, "2026")) ||
                (NULL != strstr(stRes.pcText, "Yiwei")) || (NULL != strstr(stRes.pcText, "OCR")) ||
                (NULL != strstr(stRes.pcText, "一")) || (NULL != strstr(stRes.pcText, "测")) ||
                (NULL != strstr(stRes.pcText, "试")))
                   ? DM_TRUE
                   : DM_FALSE;
        (void)fprintf(stdout, "test_linux_capture: OCR lang='%s' text='%s'\n", stRes.acLangUsed,
                      stRes.pcText);
      }
      YW_CHECK(DM_TRUE == bHit);
    }
    else
    {
      YW_CHECK((YW_LNX_OCR_ERR_UNAVAILABLE == iRc) || (YW_LNX_OCR_ERR_NO_LANG == iRc));
      YW_CHECK((NULL == stRes.pcText) && (0u == stRes.u32Len));
      (void)fprintf(stdout, "test_linux_capture: OCR graceful fallback rc=%d\n", iRc);
    }
    yw_lnx_ocr_res_free(&stRes);
    YW_CHECK((NULL == stRes.pcText) && (0u == stRes.u32Len));
    yw_lnx_img_free(&stSample);
  }
}

static uint32 yw__count_red_pixels(const yw_lnx_img_st *pstImg, uint32 u32X0, uint32 u32Y0,
                                   uint32 u32X1, uint32 u32Y1)
{
  uint32 u32Y = 0u;
  uint32 u32X = 0u;
  uint32 u32Cnt = 0u;

  for (u32Y = u32Y0; (u32Y < u32Y1) && (u32Y < pstImg->u32H); u32Y++)
  {
    const uint8 *pu8Row = pstImg->pu8Rgba + ((size_t)u32Y * pstImg->u32Stride);
    for (u32X = u32X0; (u32X < u32X1) && (u32X < pstImg->u32W); u32X++)
    {
      const uint8 *pu8P = pu8Row + ((size_t)u32X * 4u);
      if ((pu8P[0] >= 180u) && (pu8P[1] <= 120u) && (pu8P[2] <= 120u))
      {
        u32Cnt++;
      }
    }
  }
  return u32Cnt;
}

static void yw__test_text_annot_and_icons(const char *pcTmpDir)
{
  yw_lnx_img_st stFull;
  yw_lnx_img_st stCrop;
  yw_lnx_img_st stLoaded;
  yw_lnx_annot_stack_st stStack;
  yw_lnx_annot_item_st stIt;
  yw_lnx_rect_st stSel = {50, 40, 320, 120};
  yw_lnx_pt_st stOff = {50, 40};
  char acSaveDir[YW_CAP_PATH_MAX];
  char acOutPath[YW_CAP_PATH_MAX];
  uint32 u32RedBefore = 0u;
  uint32 u32RedAfterUndo = 0u;
  uint32 u32RedAfterRedo = 0u;
  uint32 u32I = 0u;

  memset(&stFull, 0, sizeof(stFull));
  memset(&stCrop, 0, sizeof(stCrop));
  memset(&stLoaded, 0, sizeof(stLoaded));
  yw_lnx_annot_reset(&stStack);

  /* 空文字标注必须被安全拒绝 */
  memset(&stIt, 0, sizeof(stIt));
  stIt.eTool = YW_LNX_TOOL_TEXT;
  stIt.u32Rgb = YW_LNX_COL_RED;
  stIt.i32Width = 28;
  YW_CHECK(DM_INVALID == yw_lnx_annot_push(&stStack, &stIt));

  /* 超 255 字节中文（3 字节）与 4 字节 UTF-8 截断必须按码点边界收口，绝不产生非法尾字节 */
  {
    char acLongZh[320];
    char acLong4B[320];
    char acOut[YW_LNX_TEXT_MAX];
    size_t uPos = 0u;
    yw_lnx_annot_item_st stCut;

    acLongZh[0] = 'A';
    uPos = 1u;
    while ((uPos + 3u) < sizeof(acLongZh))
    {
      memcpy(acLongZh + uPos, "苇", 3u);
      uPos += 3u;
    }
    acLongZh[uPos] = '\0';
    YW_CHECK(uPos > YW_LNX_TEXT_MAX);

    yw_lnx_utf8_copy_trunc(acOut, sizeof(acOut), acLongZh);
    YW_CHECK(TRUE == g_utf8_validate(acOut, -1, NULL));
    YW_CHECK(253u == strlen(acOut));

    /* 模拟调用方把 301B 中文硬切到 255B 后直接压栈：yw_lnx_annot_push 仍须修正为合法 UTF-8 */
    memset(&stCut, 0, sizeof(stCut));
    stCut.eTool = YW_LNX_TOOL_TEXT;
    stCut.u32Rgb = YW_LNX_COL_RED;
    stCut.i32Width = 18;
    memcpy(stCut.acText, acLongZh, YW_LNX_TEXT_MAX - 1u);
    stCut.acText[YW_LNX_TEXT_MAX - 1u] = '\0';
    YW_CHECK(FALSE == g_utf8_validate(stCut.acText, -1, NULL));
    YW_CHECK(DM_SUCCESS == yw_lnx_annot_push(&stStack, &stCut));
    YW_CHECK(TRUE == g_utf8_validate(stStack.astItems[0].acText, -1, NULL));
    YW_CHECK(253u == strlen(stStack.astItems[0].acText));
    yw_lnx_annot_reset(&stStack);

    acLong4B[0] = 'A';
    acLong4B[1] = 'B';
    uPos = 2u;
    while ((uPos + 4u) < sizeof(acLong4B))
    {
      acLong4B[uPos + 0u] = (char)0xF0;
      acLong4B[uPos + 1u] = (char)0x9F;
      acLong4B[uPos + 2u] = (char)0x9A;
      acLong4B[uPos + 3u] = (char)0x80;
      uPos += 4u;
    }
    acLong4B[uPos] = '\0';
    yw_lnx_utf8_copy_trunc(acOut, sizeof(acOut), acLong4B);
    YW_CHECK(TRUE == g_utf8_validate(acOut, -1, NULL));
    YW_CHECK(254u == strlen(acOut));
  }

  /* 非原点裁剪区 (50, 40, 320x120) 内渲染中英文 T 文字标注并导出 PNG */
  YW_CHECK(DM_SUCCESS == yw_lnx_img_alloc(420u, 220u, &stFull));
  yw__fill_solid(&stFull, 255u, 255u, 255u, 255u);

  stIt.stStart.i32X = 68;
  stIt.stStart.i32Y = 72;
  stIt.stEnd = stIt.stStart;
  (void)snprintf(stIt.acText, sizeof(stIt.acText), "%s", "一苇标注 Yiwei 2026");
  YW_CHECK(DM_SUCCESS == yw_lnx_annot_push(&stStack, &stIt));
  YW_CHECK(1u == stStack.u32Count);

  YW_CHECK(DM_SUCCESS == yw_lnx_img_crop(&stFull, &stSel, &stCrop));
  YW_CHECK(DM_SUCCESS == yw_lnx_annot_render_rgba(&stCrop, &stOff, &stStack, NULL));
  u32RedBefore = yw__count_red_pixels(&stCrop, 10u, 20u, 310u, 90u);
  YW_CHECK(u32RedBefore > 80u);
  /* 文本区域外（左上角 0..10, 0..10）应保持纯白 */
  YW_CHECK(0u == yw__count_red_pixels(&stCrop, 0u, 0u, 10u, 10u));

  (void)snprintf(acSaveDir, sizeof(acSaveDir), "%.*s/text_out",
                 (int)(sizeof(acSaveDir) - 10u), pcTmpDir);
  acOutPath[0] = '\0';
  YW_CHECK(DM_SUCCESS == yw_lnx_png_save_file(&stCrop, acSaveDir, acOutPath, sizeof(acOutPath)));
  YW_CHECK(DM_TRUE == yw__check_png_magic(acOutPath));
  YW_CHECK(DM_SUCCESS == yw_lnx_png_load_file(acOutPath, &stLoaded));
  YW_CHECK((stLoaded.u32W == stCrop.u32W) && (stLoaded.u32H == stCrop.u32H));
  if ((stLoaded.u32W == stCrop.u32W) && (stLoaded.u32H == stCrop.u32H))
  {
    YW_CHECK(0 == memcmp(stLoaded.pu8Rgba, stCrop.pu8Rgba,
                         (size_t)stCrop.u32W * (size_t)stCrop.u32H * 4u));
  }
  yw_lnx_img_free(&stLoaded);
  yw_lnx_img_free(&stCrop);

  /* 撤销后文字像素清零 */
  YW_CHECK(DM_SUCCESS == yw_lnx_annot_undo(&stStack));
  YW_CHECK(0u == stStack.u32Count);
  YW_CHECK(DM_SUCCESS == yw_lnx_img_crop(&stFull, &stSel, &stCrop));
  YW_CHECK(DM_SUCCESS == yw_lnx_annot_render_rgba(&stCrop, &stOff, &stStack, NULL));
  u32RedAfterUndo = yw__count_red_pixels(&stCrop, 0u, 0u, 320u, 120u);
  YW_CHECK(0u == u32RedAfterUndo);
  yw_lnx_img_free(&stCrop);

  /* 重做后文字像素完整恢复 */
  YW_CHECK(DM_SUCCESS == yw_lnx_annot_redo(&stStack));
  YW_CHECK(1u == stStack.u32Count);
  YW_CHECK(DM_SUCCESS == yw_lnx_img_crop(&stFull, &stSel, &stCrop));
  YW_CHECK(DM_SUCCESS == yw_lnx_annot_render_rgba(&stCrop, &stOff, &stStack, NULL));
  u32RedAfterRedo = yw__count_red_pixels(&stCrop, 10u, 20u, 310u, 90u);
  YW_CHECK(u32RedAfterRedo == u32RedBefore);
  yw_lnx_img_free(&stCrop);
  yw_lnx_img_free(&stFull);

  /* 14 枚矢量图标逐一绘制到 30x28 画布均须产生有效笔触像素 */
  YW_CHECK(14u == YW_LNX_TB_BTN_CNT);
  for (u32I = 0u; u32I < YW_LNX_TB_BTN_CNT; u32I++)
  {
    cairo_surface_t *pstSurf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 30, 28);
    cairo_t *pstCr = NULL;
    yw_lnx_img_st stIconImg;
    yw_lnx_rect_st stRc = {0, 0, 30, 28};
    uint32 u32Ink = 0u;
    uint32 u32Y = 0u;
    uint32 u32X = 0u;

    memset(&stIconImg, 0, sizeof(stIconImg));
    YW_CHECK(NULL != pstSurf);
    if (NULL != pstSurf)
    {
      pstCr = cairo_create(pstSurf);
      cairo_set_source_rgb(pstCr, 1.0, 1.0, 1.0);
      cairo_paint(pstCr);
      yw_lnx_icon_draw_tb(pstCr, (yw_lnx_tb_id_et)u32I, &stRc, YW_LNX_COL_INK);
      cairo_destroy(pstCr);
      YW_CHECK(DM_SUCCESS == yw_lnx_cairo_to_img(pstSurf, &stIconImg));
      cairo_surface_destroy(pstSurf);
      for (u32Y = 0u; u32Y < stIconImg.u32H; u32Y++)
      {
        const uint8 *pu8Row = stIconImg.pu8Rgba + ((size_t)u32Y * stIconImg.u32Stride);
        for (u32X = 0u; u32X < stIconImg.u32W; u32X++)
        {
          if (pu8Row[(size_t)u32X * 4u] < 200u)
          {
            u32Ink++;
          }
        }
      }
      YW_CHECK(u32Ink >= 15u);
      yw_lnx_img_free(&stIconImg);
    }
  }
}

int main(void)
{
  char acTmpDir[YW_CAP_PATH_MAX];

  dm_mem_tag_name(YW_MEM_TAG_CAP, "yw.capture.test");
  (void)snprintf(acTmpDir, sizeof(acTmpDir), "/tmp/yw_lnx_cap_test_%d", (int)getpid());
  (void)dm_fs_mkdir_p(acTmpDir, 0700);

  yw__test_plat_lifecycle_and_pins(acTmpDir);
  yw__test_annot_and_png(acTmpDir);
  yw__test_mosaic_non_origin_and_hidpi();
  yw__test_text_annot_and_icons(acTmpDir);
  yw__test_long_stitch_png(acTmpDir);
  yw__test_offline_ocr();

  (void)fprintf(stdout, "test_linux_capture: %d passed, %d failed\n", g_iPass, g_iFail);
  return (0 == g_iFail) ? 0 : 1;
}
