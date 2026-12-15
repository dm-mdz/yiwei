/**
 ******************************************************************************
 * @file    yw_linux_cap_icons.c
 * @brief   Linux 截图浮层 14 枚 20x20 细线矢量图标、顶部双模式胶囊、宣纸白工具栏、
 *          样式条、选区铬边与 PangoCairo 抗锯齿文字渲染。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#define DM_LOG_MOD "yiwei.cap.lnx.icons"
#include "yw_linux_cap_int.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>

#if defined(YW_HAVE_PANGOCAIRO)
#include <pango/pangocairo.h>
#endif

#define YW__PI 3.14159265358979323846
#define YW__HANDLE_R 4.5
#define YW__TOAST_Y 64

static const uint32 g_au32UiPalette[YW_LNX_COLOR_CNT] = {
    YW_LNX_COL_RED, YW_LNX_COL_GOLD, YW_LNX_COL_GREEN,
    YW_LNX_COL_BLUE, YW_LNX_COL_INK, YW_LNX_COL_PAPER};

static const double g_adUiSizeDotRad[YW_LNX_SIZE_CNT] = {2.0, 4.0, 6.0};

static const yw_lnx_tool_et g_aeUiTbTools[6] = {
    YW_LNX_TOOL_RECT, YW_LNX_TOOL_ELLIPSE, YW_LNX_TOOL_ARROW,
    YW_LNX_TOOL_PEN,  YW_LNX_TOOL_TEXT,    YW_LNX_TOOL_MOSAIC};

static const char *const g_apcUiTbTips[YW_LNX_TB_BTN_CNT] = {
    "矩形",          "椭圆",           "箭头",          "画笔",
    "文字",          "马赛克",         "离线识字 (OCR)", "长截屏",
    "撤销 (Ctrl+Z)", "重做 (Ctrl+Shift+Z)", "贴图",      "保存 (Ctrl+S)",
    "取消 (Esc)",    "完成 (Enter)"};

typedef struct yw__rrect_f
{
  double dX;
  double dY;
  double dW;
  double dH;
  double dR;
} yw__rrect_f_st;

static double yw__c_r(dm_in uint32 u32Rgb)
{
  return (double)((u32Rgb >> 16u) & 0xFFu) / 255.0;
}

static double yw__c_g(dm_in uint32 u32Rgb)
{
  return (double)((u32Rgb >> 8u) & 0xFFu) / 255.0;
}

static double yw__c_b(dm_in uint32 u32Rgb)
{
  return (double)(u32Rgb & 0xFFu) / 255.0;
}

static int32 yw__ui_clamp(dm_in int32 i32V, dm_in int32 i32Lo, dm_in int32 i32Hi)
{
  if (i32V < i32Lo)
  {
    return i32Lo;
  }
  if (i32V > i32Hi)
  {
    return i32Hi;
  }
  return i32V;
}

static void yw__round_rect_f(dm_io cairo_t *pstCr, dm_in const yw__rrect_f_st *pstR)
{
  double dR = pstR->dR;
  double dMaxR = 0.0;

  if ((pstR->dW <= 0.0) || (pstR->dH <= 0.0))
  {
    return;
  }
  dMaxR = ((pstR->dW < pstR->dH) ? pstR->dW : pstR->dH) * 0.5;
  if (dR < 0.0)
  {
    dR = 0.0;
  }
  if (dR > dMaxR)
  {
    dR = dMaxR;
  }
  cairo_new_sub_path(pstCr);
  cairo_arc(pstCr, pstR->dX + pstR->dW - dR, pstR->dY + dR, dR, -YW__PI * 0.5, 0.0);
  cairo_arc(pstCr, pstR->dX + pstR->dW - dR, pstR->dY + pstR->dH - dR, dR, 0.0, YW__PI * 0.5);
  cairo_arc(pstCr, pstR->dX + dR, pstR->dY + pstR->dH - dR, dR, YW__PI * 0.5, YW__PI);
  cairo_arc(pstCr, pstR->dX + dR, pstR->dY + dR, dR, YW__PI, YW__PI * 1.5);
  cairo_close_path(pstCr);
}

static void yw__draw_round_rect(dm_io cairo_t *pstCr, dm_in const yw_lnx_rect_st *pstRc,
                                dm_in double dRad)
{
  yw__rrect_f_st stR;

  if ((NULL == pstCr) || (NULL == pstRc))
  {
    return;
  }
  stR.dX = (double)pstRc->i32X;
  stR.dY = (double)pstRc->i32Y;
  stR.dW = (double)pstRc->i32W;
  stR.dH = (double)pstRc->i32H;
  stR.dR = dRad;
  yw__round_rect_f(pstCr, &stR);
}

static void yw__draw_shadow_rrect(dm_io cairo_t *pstCr, dm_in const yw_lnx_rect_st *pstRc,
                                  dm_in double dRad)
{
  static const double s_adSpreads[4] = {6.0, 4.0, 2.2, 1.0};
  static const double s_adAlphas[4] = {0.035, 0.055, 0.080, 0.100};
  uint32 u32I = 0u;

  if ((NULL == pstCr) || (NULL == pstRc))
  {
    return;
  }
  cairo_save(pstCr);
  for (u32I = 0u; u32I < 4u; u32I++)
  {
    double dS = s_adSpreads[u32I];
    yw__rrect_f_st stR;
    stR.dX = (double)pstRc->i32X - dS;
    stR.dY = (double)pstRc->i32Y - dS + 2.0;
    stR.dW = (double)pstRc->i32W + (dS * 2.0);
    stR.dH = (double)pstRc->i32H + (dS * 2.0);
    stR.dR = dRad + (dS * 0.6);
    yw__round_rect_f(pstCr, &stR);
    cairo_set_source_rgba(pstCr, 0.0, 0.0, 0.0, s_adAlphas[u32I]);
    cairo_fill(pstCr);
  }
  cairo_restore(pstCr);
}

static void yw__seg(dm_io cairo_t *pstCr, dm_in double dX0, dm_in double dY0, dm_in double dX1,
                    dm_in double dY1)
{
  cairo_move_to(pstCr, dX0, dY0);
  cairo_line_to(pstCr, dX1, dY1);
}

static void yw__draw_icon_ocr(dm_io cairo_t *pstCr)
{
  static const double s_adCorners[4][6] = {
      {3.0, 6.0, 3.0, 3.0, 6.0, 3.0},
      {14.0, 3.0, 17.0, 3.0, 17.0, 6.0},
      {17.0, 14.0, 17.0, 17.0, 14.0, 17.0},
      {6.0, 17.0, 3.0, 17.0, 3.0, 14.0}};
  uint32 u32I = 0u;

  for (u32I = 0u; u32I < 4u; u32I++)
  {
    cairo_move_to(pstCr, s_adCorners[u32I][0], s_adCorners[u32I][1]);
    cairo_line_to(pstCr, s_adCorners[u32I][2], s_adCorners[u32I][3]);
    cairo_line_to(pstCr, s_adCorners[u32I][4], s_adCorners[u32I][5]);
  }
  yw__seg(pstCr, 6.5, 8.0, 13.5, 8.0);
  yw__seg(pstCr, 10.0, 6.0, 10.0, 8.0);
  cairo_move_to(pstCr, 7.5, 8.0);
  cairo_curve_to(pstCr, 8.1, 10.6, 9.9, 12.6, 13.0, 13.6);
  cairo_move_to(pstCr, 12.5, 8.0);
  cairo_curve_to(pstCr, 11.9, 10.6, 10.1, 12.6, 7.0, 13.6);
  cairo_stroke(pstCr);
}

static void yw__draw_icon_long(dm_io cairo_t *pstCr)
{
  yw__rrect_f_st stBox = {3.5, 2.5, 13.0, 15.0, 2.0};
  yw__round_rect_f(pstCr, &stBox);
  cairo_stroke(pstCr);
  cairo_move_to(pstCr, 7.5, 7.0);
  cairo_line_to(pstCr, 10.0, 9.5);
  cairo_line_to(pstCr, 12.5, 7.0);
  cairo_move_to(pstCr, 7.5, 11.2);
  cairo_line_to(pstCr, 10.0, 13.7);
  cairo_line_to(pstCr, 12.5, 11.2);
  cairo_stroke(pstCr);
}

static void yw__draw_icon_history_and_actions(dm_io cairo_t *pstCr, dm_in yw_lnx_tb_id_et eId)
{
  if (YW_LNX_TB_UNDO == eId)
  {
    cairo_move_to(pstCr, 7.0, 4.0);
    cairo_line_to(pstCr, 3.0, 8.0);
    cairo_line_to(pstCr, 7.0, 12.0);
    cairo_move_to(pstCr, 3.0, 8.0);
    cairo_line_to(pstCr, 11.0, 8.0);
    cairo_arc(pstCr, 11.0, 13.0, 5.0, -YW__PI * 0.5, YW__PI * 0.5);
    cairo_line_to(pstCr, 9.0, 18.0);
    cairo_stroke(pstCr);
  }
  else if (YW_LNX_TB_REDO == eId)
  {
    cairo_move_to(pstCr, 13.0, 4.0);
    cairo_line_to(pstCr, 17.0, 8.0);
    cairo_line_to(pstCr, 13.0, 12.0);
    cairo_move_to(pstCr, 17.0, 8.0);
    cairo_line_to(pstCr, 9.0, 8.0);
    cairo_arc_negative(pstCr, 9.0, 13.0, 5.0, -YW__PI * 0.5, YW__PI * 0.5);
    cairo_line_to(pstCr, 11.0, 18.0);
    cairo_stroke(pstCr);
  }
  else if (YW_LNX_TB_PIN == eId)
  {
    yw__seg(pstCr, 6.0, 4.0, 14.0, 4.0);
    cairo_move_to(pstCr, 7.5, 4.0);
    cairo_line_to(pstCr, 6.5, 11.0);
    cairo_line_to(pstCr, 13.5, 11.0);
    cairo_line_to(pstCr, 12.5, 4.0);
    yw__seg(pstCr, 10.0, 11.0, 10.0, 17.0);
    cairo_stroke(pstCr);
  }
  else if (YW_LNX_TB_SAVE == eId)
  {
    yw__seg(pstCr, 10.0, 3.0, 10.0, 13.0);
    cairo_move_to(pstCr, 6.0, 9.0);
    cairo_line_to(pstCr, 10.0, 13.0);
    cairo_line_to(pstCr, 14.0, 9.0);
    yw__seg(pstCr, 4.0, 17.0, 16.0, 17.0);
    cairo_stroke(pstCr);
  }
  else if (YW_LNX_TB_CANCEL == eId)
  {
    yw__seg(pstCr, 5.0, 5.0, 15.0, 15.0);
    yw__seg(pstCr, 15.0, 5.0, 5.0, 15.0);
    cairo_stroke(pstCr);
  }
  else if (YW_LNX_TB_DONE == eId)
  {
    cairo_set_line_width(pstCr, 2.0);
    cairo_move_to(pstCr, 4.0, 10.5);
    cairo_line_to(pstCr, 8.0, 14.5);
    cairo_line_to(pstCr, 16.0, 5.5);
    cairo_stroke(pstCr);
  }
}

void yw_lnx_icon_draw_tb(dm_io cairo_t *pstCr, dm_in yw_lnx_tb_id_et eId,
                         dm_in const yw_lnx_rect_st *pstRc, dm_in uint32 u32Rgb)
{
  double dOx = 0.0;
  double dOy = 0.0;
  double dR = 0.0;
  double dG = 0.0;
  double dB = 0.0;

  if ((NULL == pstCr) || (NULL == pstRc))
  {
    return;
  }
  dOx = (double)pstRc->i32X + ((double)pstRc->i32W - 20.0) * 0.5;
  dOy = (double)pstRc->i32Y + ((double)pstRc->i32H - 20.0) * 0.5;
  dR = yw__c_r(u32Rgb);
  dG = yw__c_g(u32Rgb);
  dB = yw__c_b(u32Rgb);

  cairo_save(pstCr);
  cairo_translate(pstCr, dOx, dOy);
  cairo_set_source_rgb(pstCr, dR, dG, dB);
  cairo_set_line_width(pstCr, 1.6);
  cairo_set_line_cap(pstCr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join(pstCr, CAIRO_LINE_JOIN_ROUND);

  if (YW_LNX_TB_RECT == eId)
  {
    yw__rrect_f_st stBox = {3.0, 4.0, 14.0, 12.0, 1.2};
    yw__round_rect_f(pstCr, &stBox);
    cairo_stroke(pstCr);
  }
  else if (YW_LNX_TB_ELLIPSE == eId)
  {
    cairo_save(pstCr);
    cairo_translate(pstCr, 10.0, 10.0);
    cairo_scale(pstCr, 7.0, 6.0);
    cairo_arc(pstCr, 0.0, 0.0, 1.0, 0.0, 2.0 * YW__PI);
    cairo_restore(pstCr);
    cairo_stroke(pstCr);
  }
  else if (YW_LNX_TB_ARROW == eId)
  {
    yw__seg(pstCr, 4.0, 16.0, 16.0, 4.0);
    cairo_move_to(pstCr, 9.0, 4.0);
    cairo_line_to(pstCr, 16.0, 4.0);
    cairo_line_to(pstCr, 16.0, 11.0);
    cairo_stroke(pstCr);
  }
  else if (YW_LNX_TB_PEN == eId)
  {
    cairo_move_to(pstCr, 3.0, 15.0);
    cairo_curve_to(pstCr, 6.0, 8.0, 8.0, 17.0, 10.0, 13.0);
    cairo_curve_to(pstCr, 12.0, 8.0, 13.0, 7.0, 17.0, 6.0);
    cairo_stroke(pstCr);
  }
  else if (YW_LNX_TB_TEXT == eId)
  {
    yw__seg(pstCr, 4.5, 5.0, 15.5, 5.0);
    yw__seg(pstCr, 10.0, 5.0, 10.0, 16.0);
    cairo_stroke(pstCr);
  }
  else if (YW_LNX_TB_MOSAIC == eId)
  {
    cairo_rectangle(pstCr, 3.0, 3.0, 6.5, 6.5);
    cairo_rectangle(pstCr, 10.5, 10.5, 6.5, 6.5);
    cairo_fill(pstCr);
    cairo_set_source_rgba(pstCr, dR, dG, dB, 0.30);
    cairo_rectangle(pstCr, 10.5, 3.0, 6.5, 6.5);
    cairo_rectangle(pstCr, 3.0, 10.5, 6.5, 6.5);
    cairo_fill(pstCr);
  }
  else if (YW_LNX_TB_OCR == eId)
  {
    yw__draw_icon_ocr(pstCr);
  }
  else if (YW_LNX_TB_LONG == eId)
  {
    yw__draw_icon_long(pstCr);
  }
  else
  {
    yw__draw_icon_history_and_actions(pstCr, eId);
  }

  cairo_restore(pstCr);
}

#if defined(YW_HAVE_PANGOCAIRO)
static PangoLayout *yw__make_pango_layout(dm_io cairo_t *pstCr, dm_in const char *pcUtf8,
                                          dm_in const yw_lnx_text_style_st *pstStyle)
{
  PangoLayout *pstLay = pango_cairo_create_layout(pstCr);
  PangoFontDescription *pstDesc = pango_font_description_new();
  int32 i32Px = ((NULL != pstStyle) && (pstStyle->i32FontPx > 4)) ? pstStyle->i32FontPx : 14;
  PangoWeight eW = ((NULL != pstStyle) && (DM_TRUE == pstStyle->bBold)) ? PANGO_WEIGHT_SEMIBOLD
                                                                        : PANGO_WEIGHT_MEDIUM;

  pango_font_description_set_family(pstDesc, "Sans");
  pango_font_description_set_weight(pstDesc, eW);
  pango_font_description_set_absolute_size(pstDesc, (double)i32Px * (double)PANGO_SCALE);
  pango_layout_set_font_description(pstLay, pstDesc);
  pango_layout_set_text(pstLay, pcUtf8, -1);
  pango_font_description_free(pstDesc);
  return pstLay;
}
#endif

static void yw__text_measure(dm_io cairo_t *pstCr, dm_in const char *pcUtf8,
                             dm_in const yw_lnx_text_style_st *pstStyle,
                             dm_out yw_lnx_pt_st *pstSizeOut)
{
  pstSizeOut->i32X = 0;
  pstSizeOut->i32Y = 0;
  if ((NULL == pstCr) || (NULL == pcUtf8) || ('\0' == pcUtf8[0]))
  {
    return;
  }
#if defined(YW_HAVE_PANGOCAIRO)
  {
    PangoLayout *pstLay = yw__make_pango_layout(pstCr, pcUtf8, pstStyle);
    int iW = 0;
    int iH = 0;
    pango_layout_get_pixel_size(pstLay, &iW, &iH);
    pstSizeOut->i32X = (int32)iW;
    pstSizeOut->i32Y = (int32)iH;
    g_object_unref(pstLay);
  }
#else
  {
    cairo_text_extents_t stExt;
    int32 i32Px = ((NULL != pstStyle) && (pstStyle->i32FontPx > 4)) ? pstStyle->i32FontPx : 14;
    cairo_save(pstCr);
    cairo_select_font_face(pstCr, "Sans", CAIRO_FONT_SLANT_NORMAL,
                           ((NULL != pstStyle) && (DM_TRUE == pstStyle->bBold))
                               ? CAIRO_FONT_WEIGHT_BOLD
                               : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(pstCr, (double)i32Px);
    cairo_text_extents(pstCr, pcUtf8, &stExt);
    pstSizeOut->i32X = (int32)ceil(stExt.width);
    pstSizeOut->i32Y = (int32)ceil(stExt.height);
    cairo_restore(pstCr);
  }
#endif
}

void yw_lnx_text_draw(dm_io cairo_t *pstCr, dm_in const yw_lnx_pt_st *pstPos,
                      dm_in const char *pcUtf8, dm_in const yw_lnx_text_style_st *pstStyle)
{
  uint32 u32Rgb = (NULL != pstStyle) ? pstStyle->u32Rgb : YW_LNX_COL_INK;

  if ((NULL == pstCr) || (NULL == pstPos) || (NULL == pcUtf8) || ('\0' == pcUtf8[0]))
  {
    return;
  }
  cairo_save(pstCr);
  cairo_set_source_rgb(pstCr, yw__c_r(u32Rgb), yw__c_g(u32Rgb), yw__c_b(u32Rgb));
#if defined(YW_HAVE_PANGOCAIRO)
  {
    PangoLayout *pstLay = yw__make_pango_layout(pstCr, pcUtf8, pstStyle);
    cairo_move_to(pstCr, (double)pstPos->i32X, (double)pstPos->i32Y);
    pango_cairo_show_layout(pstCr, pstLay);
    g_object_unref(pstLay);
  }
#else
  {
    cairo_text_extents_t stExt;
    int32 i32Px = ((NULL != pstStyle) && (pstStyle->i32FontPx > 4)) ? pstStyle->i32FontPx : 14;
    cairo_select_font_face(pstCr, "Sans", CAIRO_FONT_SLANT_NORMAL,
                           ((NULL != pstStyle) && (DM_TRUE == pstStyle->bBold))
                               ? CAIRO_FONT_WEIGHT_BOLD
                               : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(pstCr, (double)i32Px);
    cairo_text_extents(pstCr, pcUtf8, &stExt);
    cairo_move_to(pstCr, (double)pstPos->i32X - stExt.x_bearing,
                  (double)pstPos->i32Y - stExt.y_bearing);
    cairo_show_text(pstCr, pcUtf8);
  }
#endif
  cairo_restore(pstCr);
}

static void yw__text_draw_centered(dm_io cairo_t *pstCr, dm_in const yw_lnx_rect_st *pstRc,
                                   dm_in const char *pcUtf8,
                                   dm_in const yw_lnx_text_style_st *pstStyle)
{
  yw_lnx_pt_st stSz = {0, 0};
  yw_lnx_pt_st stPos = {0, 0};

  if ((NULL == pstCr) || (NULL == pstRc) || (NULL == pcUtf8) || ('\0' == pcUtf8[0]))
  {
    return;
  }
  yw__text_measure(pstCr, pcUtf8, pstStyle, &stSz);
  stPos.i32X = pstRc->i32X + ((pstRc->i32W - stSz.i32X) / 2);
  stPos.i32Y = pstRc->i32Y + ((pstRc->i32H - stSz.i32Y) / 2);
  yw_lnx_text_draw(pstCr, &stPos, pcUtf8, pstStyle);
}

/* ==================== 顶部双模式胶囊、工具栏、样式条、选区铬边与 Toast ==================== */

void yw_lnx_ui_draw_mode_pill(dm_io cairo_t *pstCr, dm_in const yw_lnx_bar_view_st *pstBar)
{
  bool_t bLongOn = DM_FALSE;
  yw_lnx_text_style_st stShotStyle;
  yw_lnx_text_style_st stLongStyle;

  if ((NULL == pstCr) || (NULL == pstBar))
  {
    return;
  }
  bLongOn = ((uint8)YW_CAP_MODE_LONG == pstBar->u8Mode) ? DM_TRUE : DM_FALSE;
  cairo_save(pstCr);
  yw__draw_shadow_rrect(pstCr, &pstBar->stModePill, 17.0);
  yw__draw_round_rect(pstCr, &pstBar->stModePill, 17.0);
  cairo_set_source_rgba(pstCr, 0.102, 0.102, 0.102, 0.92);
  cairo_fill(pstCr);

  if ((0 == pstBar->i32HoverTab) && (DM_TRUE == bLongOn))
  {
    yw__draw_round_rect(pstCr, &pstBar->stTabShot, 13.0);
    cairo_set_source_rgba(pstCr, 1.0, 1.0, 1.0, 0.12);
    cairo_fill(pstCr);
  }
  else if ((1 == pstBar->i32HoverTab) && (DM_FALSE == bLongOn))
  {
    yw__draw_round_rect(pstCr, &pstBar->stTabLong, 13.0);
    cairo_set_source_rgba(pstCr, 1.0, 1.0, 1.0, 0.12);
    cairo_fill(pstCr);
  }

  yw__draw_round_rect(pstCr, (DM_TRUE == bLongOn) ? &pstBar->stTabLong : &pstBar->stTabShot, 13.0);
  cairo_set_source_rgb(pstCr, 0.949, 0.718, 0.020);
  cairo_fill(pstCr);

  stShotStyle.i32FontPx = 13;
  stShotStyle.u32Rgb = (DM_TRUE == bLongOn) ? YW_LNX_COL_PAPER : YW_LNX_COL_INK;
  stShotStyle.bBold = DM_FALSE;
  yw__text_draw_centered(pstCr, &pstBar->stTabShot, "截图", &stShotStyle);

  stLongStyle.i32FontPx = 13;
  stLongStyle.u32Rgb = (DM_TRUE == bLongOn) ? YW_LNX_COL_INK : YW_LNX_COL_PAPER;
  stLongStyle.bBold = DM_FALSE;
  yw__text_draw_centered(pstCr, &pstBar->stTabLong, "长截屏", &stLongStyle);
  cairo_restore(pstCr);
}

static void yw__draw_style_bar(dm_io cairo_t *pstCr, dm_in const yw_lnx_bar_view_st *pstBar)
{
  uint32 u32I = 0u;

  if (pstBar->stStyleRect.i32W <= 0)
  {
    return;
  }
  yw__draw_shadow_rrect(pstCr, &pstBar->stStyleRect, 9.0);
  yw__draw_round_rect(pstCr, &pstBar->stStyleRect, 9.0);
  cairo_set_source_rgb(pstCr, 0.980, 0.976, 0.965);
  cairo_fill_preserve(pstCr);
  cairo_set_source_rgba(pstCr, 0.102, 0.102, 0.102, 0.12);
  cairo_set_line_width(pstCr, 1.0);
  cairo_stroke(pstCr);

  cairo_set_source_rgb(pstCr, 0.890, 0.890, 0.871);
  cairo_rectangle(pstCr, (double)pstBar->stStyleDiv.i32X, (double)pstBar->stStyleDiv.i32Y,
                  (double)pstBar->stStyleDiv.i32W, (double)pstBar->stStyleDiv.i32H);
  cairo_fill(pstCr);

  for (u32I = 0u; u32I < YW_LNX_SIZE_CNT; u32I++)
  {
    const yw_lnx_rect_st *pstD = &pstBar->astSizeDots[u32I];
    double dCx = (double)pstD->i32X + ((double)pstD->i32W * 0.5);
    double dCy = (double)pstD->i32Y + ((double)pstD->i32H * 0.5);
    double dRad = g_adUiSizeDotRad[u32I];
    cairo_set_source_rgb(pstCr, 0.25, 0.25, 0.25);
    cairo_arc(pstCr, dCx, dCy, dRad, 0.0, 2.0 * YW__PI);
    cairo_fill(pstCr);
    if ((int32)u32I == pstBar->i32SizeIdx)
    {
      cairo_set_source_rgb(pstCr, 0.949, 0.718, 0.020);
      cairo_set_line_width(pstCr, 2.0);
      cairo_arc(pstCr, dCx, dCy, dRad + 3.0, 0.0, 2.0 * YW__PI);
      cairo_stroke(pstCr);
    }
  }

  for (u32I = 0u; u32I < YW_LNX_COLOR_CNT; u32I++)
  {
    const yw_lnx_rect_st *pstC = &pstBar->astColDots[u32I];
    double dCx = (double)pstC->i32X + ((double)pstC->i32W * 0.5);
    double dCy = (double)pstC->i32Y + ((double)pstC->i32H * 0.5);
    uint32 uRgb = g_au32UiPalette[u32I];
    cairo_set_source_rgb(pstCr, yw__c_r(uRgb), yw__c_g(uRgb), yw__c_b(uRgb));
    cairo_arc(pstCr, dCx, dCy, 7.0, 0.0, 2.0 * YW__PI);
    cairo_fill_preserve(pstCr);
    cairo_set_source_rgba(pstCr, 0.0, 0.0, 0.0, 0.25);
    cairo_set_line_width(pstCr, 0.75);
    cairo_stroke(pstCr);
    if ((int32)u32I == pstBar->i32ColorIdx)
    {
      cairo_set_source_rgb(pstCr, 0.949, 0.718, 0.020);
      cairo_set_line_width(pstCr, 2.0);
      cairo_arc(pstCr, dCx, dCy, 10.0, 0.0, 2.0 * YW__PI);
      cairo_stroke(pstCr);
    }
  }
}

static void yw__draw_tooltip(dm_io cairo_t *pstCr, dm_in const yw_lnx_bar_view_st *pstBar)
{
  const char *pcTip = NULL;
  yw_lnx_text_style_st stStyle = {12, YW_LNX_COL_PAPER, DM_FALSE};
  yw_lnx_pt_st stSz = {0, 0};
  yw_lnx_rect_st stTip;
  const yw_lnx_rect_st *pstB = NULL;

  if ((pstBar->i32HoverTb < 0) || ((uint32)pstBar->i32HoverTb >= YW_LNX_TB_BTN_CNT))
  {
    return;
  }
  pcTip = g_apcUiTbTips[pstBar->i32HoverTb];
  pstB = &pstBar->astTbBtns[pstBar->i32HoverTb];
  yw__text_measure(pstCr, pcTip, &stStyle, &stSz);
  stTip.i32W = stSz.i32X + 14;
  stTip.i32H = stSz.i32Y + 8;
  stTip.i32X = yw__ui_clamp(pstB->i32X + ((pstB->i32W - stTip.i32W) / 2), 4,
                            pstBar->i32ViewW - stTip.i32W - 4);
  stTip.i32Y = pstBar->stTbRect.i32Y - stTip.i32H - 6;
  if (stTip.i32Y < 4)
  {
    stTip.i32Y = pstBar->stTbRect.i32Y + pstBar->stTbRect.i32H + 6;
  }
  yw__draw_round_rect(pstCr, &stTip, 5.0);
  cairo_set_source_rgba(pstCr, 0.08, 0.08, 0.08, 0.90);
  cairo_fill(pstCr);
  yw__text_draw_centered(pstCr, &stTip, pcTip, &stStyle);
}

void yw_lnx_ui_draw_toolbar(dm_io cairo_t *pstCr, dm_in const yw_lnx_bar_view_st *pstBar)
{
  uint32 u32I = 0u;

  if ((NULL == pstCr) || (NULL == pstBar))
  {
    return;
  }
  cairo_save(pstCr);
  yw__draw_shadow_rrect(pstCr, &pstBar->stTbRect, 9.0);
  yw__draw_round_rect(pstCr, &pstBar->stTbRect, 9.0);
  cairo_set_source_rgb(pstCr, 0.980, 0.976, 0.965);
  cairo_fill_preserve(pstCr);
  cairo_set_source_rgba(pstCr, 0.102, 0.102, 0.102, 0.12);
  cairo_set_line_width(pstCr, 1.0);
  cairo_stroke(pstCr);

  /* 组间分隔细线 #E3E3DE */
  cairo_set_source_rgb(pstCr, 0.890, 0.890, 0.871);
  cairo_rectangle(pstCr, (double)pstBar->stTbDiv1.i32X, (double)pstBar->stTbDiv1.i32Y,
                  (double)pstBar->stTbDiv1.i32W, (double)pstBar->stTbDiv1.i32H);
  cairo_rectangle(pstCr, (double)pstBar->stTbDiv2.i32X, (double)pstBar->stTbDiv2.i32Y,
                  (double)pstBar->stTbDiv2.i32W, (double)pstBar->stTbDiv2.i32H);
  cairo_fill(pstCr);

  for (u32I = 0u; u32I < YW_LNX_TB_BTN_CNT; u32I++)
  {
    const yw_lnx_rect_st *pstB = &pstBar->astTbBtns[u32I];
    bool_t bActive = (((u32I < 6u) && (pstBar->eTool == g_aeUiTbTools[u32I])) ||
                      ((YW_LNX_TB_OCR == u32I) && (DM_TRUE == pstBar->bOcrBusy)))
                         ? DM_TRUE
                         : DM_FALSE;
    bool_t bHover = ((int32)u32I == pstBar->i32HoverTb) ? DM_TRUE : DM_FALSE;
    uint32 u32IconCol = (YW_LNX_TB_CANCEL == u32I) ? YW_LNX_COL_DANGER : YW_LNX_COL_INK;

    if (DM_TRUE == bActive)
    {
      yw__draw_round_rect(pstCr, pstB, 6.0);
      cairo_set_source_rgb(pstCr, 0.102, 0.102, 0.102);
      cairo_fill(pstCr);
      u32IconCol = YW_LNX_COL_PAPER;
    }
    else if (YW_LNX_TB_DONE == u32I)
    {
      yw__draw_round_rect(pstCr, pstB, 6.0);
      if (DM_TRUE == bHover)
      {
        cairo_set_source_rgb(pstCr, 0.886, 0.667, 0.016);
      }
      else
      {
        cairo_set_source_rgb(pstCr, 0.949, 0.718, 0.020);
      }
      cairo_fill(pstCr);
      u32IconCol = YW_LNX_COL_INK;
    }
    else if (DM_TRUE == bHover)
    {
      yw__draw_round_rect(pstCr, pstB, 6.0);
      cairo_set_source_rgba(pstCr, 0.102, 0.102, 0.102, 0.09);
      cairo_fill(pstCr);
    }
    yw_lnx_icon_draw_tb(pstCr, (yw_lnx_tb_id_et)u32I, pstB, u32IconCol);
  }

  yw__draw_style_bar(pstCr, pstBar);
  yw__draw_tooltip(pstCr, pstBar);
  cairo_restore(pstCr);
}

void yw_lnx_ui_draw_sel_chrome(dm_io cairo_t *pstCr, dm_in const yw_lnx_rect_st *pstSel,
                               dm_in const yw_lnx_rect_st *pstImgRc)
{
  yw_lnx_text_style_st stHudStyle = {11, YW_LNX_COL_PAPER, DM_FALSE};
  yw_lnx_pt_st stHudSz = {0, 0};
  yw_lnx_rect_st stHudRc;
  char acHud[48];
  int32 aiHx[8];
  int32 aiHy[8];
  int32 i32L = 0;
  int32 i32T = 0;
  int32 i32R = 0;
  int32 i32B = 0;
  int32 i32Mx = 0;
  int32 i32My = 0;
  int32 i32I = 0;

  if ((NULL == pstCr) || (NULL == pstSel) || (NULL == pstImgRc))
  {
    return;
  }
  i32L = pstSel->i32X;
  i32T = pstSel->i32Y;
  i32R = i32L + pstSel->i32W;
  i32B = i32T + pstSel->i32H;
  i32Mx = (i32L + i32R) / 2;
  i32My = (i32T + i32B) / 2;

  cairo_save(pstCr);
  cairo_set_source_rgb(pstCr, 0.949, 0.718, 0.020);
  cairo_set_line_width(pstCr, 1.5);
  cairo_rectangle(pstCr, (double)i32L + 0.5, (double)i32T + 0.5, (double)pstSel->i32W - 1.0,
                  (double)pstSel->i32H - 1.0);
  cairo_stroke(pstCr);

  aiHx[0] = i32L; aiHy[0] = i32T;
  aiHx[1] = i32Mx; aiHy[1] = i32T;
  aiHx[2] = i32R; aiHy[2] = i32T;
  aiHx[3] = i32R; aiHy[3] = i32My;
  aiHx[4] = i32R; aiHy[4] = i32B;
  aiHx[5] = i32Mx; aiHy[5] = i32B;
  aiHx[6] = i32L; aiHy[6] = i32B;
  aiHx[7] = i32L; aiHy[7] = i32My;
  for (i32I = 0; i32I < 8; i32I++)
  {
    cairo_set_source_rgb(pstCr, 1.0, 1.0, 1.0);
    cairo_arc(pstCr, (double)aiHx[i32I], (double)aiHy[i32I], YW__HANDLE_R, 0.0, 2.0 * YW__PI);
    cairo_fill_preserve(pstCr);
    cairo_set_source_rgb(pstCr, 0.949, 0.718, 0.020);
    cairo_set_line_width(pstCr, 1.5);
    cairo_stroke(pstCr);
  }

  (void)snprintf(acHud, sizeof(acHud), "%d × %d", (int)pstImgRc->i32W, (int)pstImgRc->i32H);
  yw__text_measure(pstCr, acHud, &stHudStyle, &stHudSz);
  stHudRc.i32X = i32L;
  stHudRc.i32W = stHudSz.i32X + 12;
  stHudRc.i32H = stHudSz.i32Y + 6;
  stHudRc.i32Y = (i32T > (stHudRc.i32H + 6)) ? (i32T - stHudRc.i32H - 5) : (i32T + 5);
  yw__draw_round_rect(pstCr, &stHudRc, 4.0);
  cairo_set_source_rgba(pstCr, 0.08, 0.08, 0.08, 0.90);
  cairo_fill(pstCr);
  yw__text_draw_centered(pstCr, &stHudRc, acHud, &stHudStyle);
  cairo_restore(pstCr);
}

void yw_lnx_ui_draw_toast(dm_io cairo_t *pstCr, dm_in int32 i32ViewW, dm_in const char *pcToast)
{
  yw_lnx_text_style_st stTStyle = {13, YW_LNX_COL_PAPER, DM_FALSE};
  yw_lnx_pt_st stSz = {0, 0};
  yw_lnx_rect_st stTr;

  if ((NULL == pstCr) || (NULL == pcToast) || ('\0' == pcToast[0]))
  {
    return;
  }
  cairo_save(pstCr);
  yw__text_measure(pstCr, pcToast, &stTStyle, &stSz);
  stTr.i32W = stSz.i32X + 28;
  stTr.i32H = stSz.i32Y + 12;
  stTr.i32X = (i32ViewW - stTr.i32W) / 2;
  stTr.i32Y = YW__TOAST_Y;
  yw__draw_round_rect(pstCr, &stTr, 8.0);
  cairo_set_source_rgba(pstCr, 0.08, 0.08, 0.08, 0.90);
  cairo_fill(pstCr);
  yw__text_draw_centered(pstCr, &stTr, pcToast, &stTStyle);
  cairo_restore(pstCr);
}
