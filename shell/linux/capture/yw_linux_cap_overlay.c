/**
 ******************************************************************************
 * @file    yw_linux_cap_overlay.c
 * @brief   Linux 全屏 GTK4 + Cairo 选区与标注覆盖层（顶部双模式胶囊、宣纸白 14 图标工具栏、
 *          内联 T 文字标注、离线 OCR 与贴图）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#define DM_LOG_MOD "yiwei.cap.lnx.overlay"
#include "yw_linux_cap_int.h"

#include <dm/log.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define YW__OVL_PILL_W 156
#define YW__OVL_PILL_H 34
#define YW__OVL_PILL_PAD 4
#define YW__OVL_PILL_Y 18

#define YW__OVL_BTN_W 30
#define YW__OVL_BTN_H 28
#define YW__OVL_BAR_PAD 4
#define YW__OVL_BTN_GAP 2
#define YW__OVL_DIV_GAP 11
#define YW__OVL_DIV_H 18
#define YW__OVL_DOT_BOX 24

static const uint32 g_au32Palette[YW_LNX_COLOR_CNT] = {
    YW_LNX_COL_RED, YW_LNX_COL_GOLD, YW_LNX_COL_GREEN,
    YW_LNX_COL_BLUE, YW_LNX_COL_INK, YW_LNX_COL_PAPER};

static const int32 g_ai32StrokePx[YW_LNX_SIZE_CNT] = {2, 3, 6};
static const int32 g_ai32FontPx[YW_LNX_SIZE_CNT] = {14, 18, 28};

static const yw_lnx_tool_et g_aeTbTools[6] = {
    YW_LNX_TOOL_RECT, YW_LNX_TOOL_ELLIPSE, YW_LNX_TOOL_ARROW,
    YW_LNX_TOOL_PEN,  YW_LNX_TOOL_TEXT,    YW_LNX_TOOL_MOSAIC};

struct yw_lnx_overlay
{
  yw_lnx_cap_plat_st *pstPlat;
  GtkWindow *pstWin;
  GtkWidget *pstRoot;
  GtkWidget *pstArea;
  GtkWidget *pstTextEntry;
  GtkCssProvider *pstTextCss;
  yw_lnx_img_st stFrozen;
  cairo_surface_t *pstFrozenSurf;
  double dScaleX;
  double dScaleY;

  bool_t bHasSel;
  bool_t bSelecting;
  bool_t bMovingSel;
  bool_t bResizingSel;
  int32 i32ResizeIdx;
  bool_t bDrawingAnnot;
  bool_t bTextEditing;
  bool_t bTextClosing;
  yw_lnx_pt_st stTextPos;
  yw_lnx_pt_st stDragStart;
  yw_lnx_rect_st stSel;
  yw_lnx_rect_st stSelOrig;

  yw_lnx_annot_stack_st stAnnot;
  yw_lnx_annot_item_st stPreview;
  yw_lnx_bar_view_st stBar;

  uint32 u32OcrGen;
  char acToast[96];
  guint uToastSrc;
};

typedef struct yw__ocr_task
{
  yw_lnx_plat_life_st *pstLife;
  uint32 u32Gen;
  yw_lnx_img_st stCrop;
  int iRc;
  yw_lnx_ocr_res_st stRes;
} yw__ocr_task_st;

static void yw__ovl_commit_text(dm_io yw_lnx_overlay_st *pstOvl, dm_in bool_t bAccept);

static int32 yw__clamp_i32(dm_in int32 i32V, dm_in int32 i32Lo, dm_in int32 i32Hi)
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

static bool_t yw__pt_in_rect(dm_in int32 i32X, dm_in int32 i32Y, dm_in const yw_lnx_rect_st *pstR)
{
  return ((i32X >= pstR->i32X) && (i32X < (pstR->i32X + pstR->i32W)) && (i32Y >= pstR->i32Y) &&
          (i32Y < (pstR->i32Y + pstR->i32H)))
             ? DM_TRUE
             : DM_FALSE;
}

static gboolean yw__ovl_on_toast_timer(gpointer pvUser)
{
  yw_lnx_overlay_st *pstOvl = (yw_lnx_overlay_st *)pvUser;
  if (NULL != pstOvl)
  {
    pstOvl->uToastSrc = 0u;
    pstOvl->acToast[0] = '\0';
    if (NULL != pstOvl->pstArea)
    {
      gtk_widget_queue_draw(pstOvl->pstArea);
    }
  }
  return G_SOURCE_REMOVE;
}

static void yw__ovl_toast(dm_io yw_lnx_overlay_st *pstOvl, dm_in const char *pcMsg, dm_in guint uMs)
{
  if ((NULL == pstOvl) || (NULL == pcMsg))
  {
    return;
  }
  if (0u != pstOvl->uToastSrc)
  {
    g_source_remove(pstOvl->uToastSrc);
    pstOvl->uToastSrc = 0u;
  }
  (void)snprintf(pstOvl->acToast, sizeof(pstOvl->acToast), "%s", pcMsg);
  pstOvl->uToastSrc = g_timeout_add(uMs, yw__ovl_on_toast_timer, pstOvl);
  if (NULL != pstOvl->pstArea)
  {
    gtk_widget_queue_draw(pstOvl->pstArea);
  }
}

static yw_lnx_rect_st yw__ovl_sel_to_img_rect(dm_in const yw_lnx_overlay_st *pstOvl)
{
  yw_lnx_rect_st stOut = {0, 0, 0, 0};
  double dSx = (pstOvl->dScaleX > 0.0) ? pstOvl->dScaleX : 1.0;
  double dSy = (pstOvl->dScaleY > 0.0) ? pstOvl->dScaleY : 1.0;

  stOut.i32X = yw__clamp_i32((int32)llround((double)pstOvl->stSel.i32X * dSx), 0,
                             (int32)pstOvl->stFrozen.u32W);
  stOut.i32Y = yw__clamp_i32((int32)llround((double)pstOvl->stSel.i32Y * dSy), 0,
                             (int32)pstOvl->stFrozen.u32H);
  stOut.i32W = yw__clamp_i32((int32)llround((double)pstOvl->stSel.i32W * dSx), 0,
                             (int32)pstOvl->stFrozen.u32W - stOut.i32X);
  stOut.i32H = yw__clamp_i32((int32)llround((double)pstOvl->stSel.i32H * dSy), 0,
                             (int32)pstOvl->stFrozen.u32H - stOut.i32Y);
  return stOut;
}

static int yw__ovl_compose_selection(dm_in const yw_lnx_overlay_st *pstOvl,
                                     dm_out yw_lnx_img_st *pstOut)
{
  yw_lnx_rect_st stImgRc;
  yw_lnx_annot_stack_st stScaled;
  yw_lnx_pt_st stOff;
  double dSx = 1.0;
  double dSy = 1.0;
  uint32 u32I = 0u;
  uint32 u32P = 0u;
  int iRc = DM_SUCCESS;

  if ((NULL == pstOvl) || (NULL == pstOut) || (DM_FALSE == pstOvl->bHasSel))
  {
    return DM_INVALID;
  }
  stImgRc = yw__ovl_sel_to_img_rect(pstOvl);
  if ((stImgRc.i32W < 2) || (stImgRc.i32H < 2))
  {
    return DM_INVALID;
  }
  iRc = yw_lnx_img_crop(&pstOvl->stFrozen, &stImgRc, pstOut);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  if (0u == pstOvl->stAnnot.u32Count)
  {
    return DM_SUCCESS;
  }
  dSx = (pstOvl->dScaleX > 0.0) ? pstOvl->dScaleX : 1.0;
  dSy = (pstOvl->dScaleY > 0.0) ? pstOvl->dScaleY : 1.0;
  stScaled = pstOvl->stAnnot;
  for (u32I = 0u; u32I < stScaled.u32Count; u32I++)
  {
    yw_lnx_annot_item_st *pstIt = &stScaled.astItems[u32I];
    pstIt->stStart.i32X = (int32)llround((double)pstIt->stStart.i32X * dSx);
    pstIt->stStart.i32Y = (int32)llround((double)pstIt->stStart.i32Y * dSy);
    pstIt->stEnd.i32X = (int32)llround((double)pstIt->stEnd.i32X * dSx);
    pstIt->stEnd.i32Y = (int32)llround((double)pstIt->stEnd.i32Y * dSy);
    pstIt->i32Width = (int32)llround((double)pstIt->i32Width * ((dSx + dSy) * 0.5));
    if (pstIt->i32Width < 1)
    {
      pstIt->i32Width = 1;
    }
    for (u32P = 0u; u32P < pstIt->u32PtCnt; u32P++)
    {
      pstIt->astPts[u32P].i32X = (int32)llround((double)pstIt->astPts[u32P].i32X * dSx);
      pstIt->astPts[u32P].i32Y = (int32)llround((double)pstIt->astPts[u32P].i32Y * dSy);
    }
  }
  stOff.i32X = stImgRc.i32X;
  stOff.i32Y = stImgRc.i32Y;
  iRc = yw_lnx_annot_render_rgba(pstOut, &stOff, &stScaled, NULL);
  if (DM_SUCCESS != iRc)
  {
    yw_lnx_img_free(pstOut);
  }
  return iRc;
}

/* ==================== 内联 T 文字输入框（GTK4 GtkEntry，支持 IBus） ==================== */

static void yw__ovl_apply_text_css(dm_io yw_lnx_overlay_st *pstOvl)
{
  char acCss[256];
  uint32 u32Rgb = 0u;
  int32 i32FontPx = 18;

  if ((NULL == pstOvl) || (NULL == pstOvl->pstTextCss))
  {
    return;
  }
  u32Rgb = g_au32Palette[pstOvl->stBar.i32ColorIdx];
  i32FontPx = g_ai32FontPx[pstOvl->stBar.i32SizeIdx];
  (void)snprintf(acCss, sizeof(acCss),
                 "entry.yw-cap-text-live { color: #%06X; caret-color: #%06X; "
                 "font-size: %dpx; font-weight: 500; font-family: Sans; }\n",
                 (unsigned int)(u32Rgb & 0xFFFFFFu), (unsigned int)(u32Rgb & 0xFFFFFFu),
                 (int)i32FontPx);
#if GTK_CHECK_VERSION(4, 12, 0)
  gtk_css_provider_load_from_string(pstOvl->pstTextCss, acCss);
#else
  gtk_css_provider_load_from_data(pstOvl->pstTextCss, acCss, -1);
#endif
}

static void yw__ovl_fit_text_entry(dm_io yw_lnx_overlay_st *pstOvl)
{
  const char *pcTxt = NULL;
  int32 i32FontPx = 18;
  int32 i32MaxW = 120;
  int32 i32NeedW = 72;
  int32 i32Chars = 0;

  if ((NULL == pstOvl) || (NULL == pstOvl->pstTextEntry))
  {
    return;
  }
  i32FontPx = g_ai32FontPx[pstOvl->stBar.i32SizeIdx];
  pcTxt = gtk_editable_get_text(GTK_EDITABLE(pstOvl->pstTextEntry));
  if ((NULL != pcTxt) && ('\0' != pcTxt[0]))
  {
    i32Chars = (int32)g_utf8_strlen(pcTxt, -1);
  }
  i32NeedW = (i32Chars * i32FontPx) + (i32FontPx * 3);
  if (i32NeedW < 72)
  {
    i32NeedW = 72;
  }
  i32MaxW = (pstOvl->stSel.i32X + pstOvl->stSel.i32W) - pstOvl->stTextPos.i32X - 4;
  if (i32MaxW < 56)
  {
    i32MaxW = 56;
  }
  if (i32NeedW > i32MaxW)
  {
    i32NeedW = i32MaxW;
  }
  gtk_widget_set_size_request(pstOvl->pstTextEntry, (int)i32NeedW, (int)(i32FontPx + 10));
}

static void yw__ovl_commit_text(dm_io yw_lnx_overlay_st *pstOvl, dm_in bool_t bAccept)
{
  GtkWidget *pstEd = NULL;

  if ((NULL == pstOvl) || (DM_FALSE == pstOvl->bTextEditing) || (DM_TRUE == pstOvl->bTextClosing))
  {
    return;
  }
  pstOvl->bTextClosing = DM_TRUE;
  pstEd = pstOvl->pstTextEntry;
  pstOvl->pstTextEntry = NULL;
  pstOvl->bTextEditing = DM_FALSE;

  if ((DM_TRUE == bAccept) && (NULL != pstEd))
  {
    const char *pcTxt = gtk_editable_get_text(GTK_EDITABLE(pstEd));
    if ((NULL != pcTxt) && ('\0' != pcTxt[0]))
    {
      yw_lnx_annot_item_st stIt;
      memset(&stIt, 0, sizeof(stIt));
      stIt.eTool = YW_LNX_TOOL_TEXT;
      stIt.u32Rgb = g_au32Palette[pstOvl->stBar.i32ColorIdx];
      stIt.i32Width = g_ai32FontPx[pstOvl->stBar.i32SizeIdx];
      stIt.stStart = pstOvl->stTextPos;
      stIt.stEnd = pstOvl->stTextPos;
      yw_lnx_utf8_copy_trunc(stIt.acText, sizeof(stIt.acText), pcTxt);
      if ('\0' != stIt.acText[0])
      {
        (void)yw_lnx_annot_push(&pstOvl->stAnnot, &stIt);
      }
    }
  }
  if ((NULL != pstEd) && (NULL != pstOvl->pstRoot))
  {
    gtk_overlay_remove_overlay(GTK_OVERLAY(pstOvl->pstRoot), pstEd);
  }
  pstOvl->bTextClosing = DM_FALSE;
  if (NULL != pstOvl->pstArea)
  {
    gtk_widget_queue_draw(pstOvl->pstArea);
  }
}

static void yw__ovl_on_text_activate(GtkEntry *pstEntry, gpointer pvUser)
{
  yw_lnx_overlay_st *pstOvl = (yw_lnx_overlay_st *)pvUser;
  (void)pstEntry;
  yw__ovl_commit_text(pstOvl, DM_TRUE);
}

static void yw__ovl_on_text_changed(GtkEditable *pstEd, gpointer pvUser)
{
  yw_lnx_overlay_st *pstOvl = (yw_lnx_overlay_st *)pvUser;
  (void)pstEd;
  yw__ovl_fit_text_entry(pstOvl);
}

static void yw__ovl_on_text_focus_leave(GtkEventControllerFocus *pstFocus, gpointer pvUser)
{
  yw_lnx_overlay_st *pstOvl = (yw_lnx_overlay_st *)pvUser;
  (void)pstFocus;
  if ((NULL == pstOvl) || (NULL == pstOvl->pstWin) ||
      (TRUE == gtk_widget_in_destruction(GTK_WIDGET(pstOvl->pstWin))))
  {
    return;
  }
  if ((DM_TRUE == pstOvl->bTextEditing) && (DM_FALSE == pstOvl->bTextClosing))
  {
    yw__ovl_commit_text(pstOvl, DM_TRUE);
  }
}

static gboolean yw__ovl_on_text_key(GtkEventControllerKey *pstCtrl, guint uKeyval, guint uKeycode,
                                    GdkModifierType eState, gpointer pvUser)
{
  yw_lnx_overlay_st *pstOvl = (yw_lnx_overlay_st *)pvUser;
  (void)pstCtrl;
  (void)uKeycode;
  (void)eState;
  if ((NULL != pstOvl) && (GDK_KEY_Escape == uKeyval))
  {
    yw__ovl_commit_text(pstOvl, DM_FALSE);
    return TRUE;
  }
  return FALSE;
}

static void yw__ovl_begin_text_at(dm_io yw_lnx_overlay_st *pstOvl, dm_in int32 i32X, dm_in int32 i32Y)
{
  GtkWidget *pstEd = NULL;
  GtkEventController *pstKey = NULL;
  GtkEventController *pstFocus = NULL;
  int32 i32FontPx = 18;
  int32 i32MinX = 0;
  int32 i32MinY = 0;
  int32 i32MaxX = 0;
  int32 i32MaxY = 0;

  if ((NULL == pstOvl) || (NULL == pstOvl->pstRoot) || (DM_FALSE == pstOvl->bHasSel))
  {
    return;
  }
  yw__ovl_commit_text(pstOvl, DM_TRUE);

  i32FontPx = g_ai32FontPx[pstOvl->stBar.i32SizeIdx];
  i32MinX = pstOvl->stSel.i32X + 2;
  i32MinY = pstOvl->stSel.i32Y + 2;
  i32MaxX = pstOvl->stSel.i32X + pstOvl->stSel.i32W - 56;
  if (i32MaxX < i32MinX)
  {
    i32MaxX = i32MinX;
  }
  i32MaxY = pstOvl->stSel.i32Y + pstOvl->stSel.i32H - (i32FontPx + 10);
  if (i32MaxY < i32MinY)
  {
    i32MaxY = i32MinY;
  }
  pstOvl->stTextPos.i32X = yw__clamp_i32(i32X, i32MinX, i32MaxX);
  pstOvl->stTextPos.i32Y = yw__clamp_i32(i32Y - (i32FontPx / 2), i32MinY, i32MaxY);

  pstEd = gtk_entry_new();
  gtk_entry_set_has_frame(GTK_ENTRY(pstEd), FALSE);
  gtk_entry_set_max_length(GTK_ENTRY(pstEd), (int)(YW_LNX_TEXT_MAX - 1u));
  gtk_widget_add_css_class(pstEd, "yw-cap-text-edit");
  gtk_widget_add_css_class(pstEd, "yw-cap-text-live");
  gtk_widget_set_halign(pstEd, GTK_ALIGN_START);
  gtk_widget_set_valign(pstEd, GTK_ALIGN_START);
  gtk_widget_set_margin_start(pstEd, (int)pstOvl->stTextPos.i32X);
  gtk_widget_set_margin_top(pstEd, (int)pstOvl->stTextPos.i32Y);

  g_signal_connect(pstEd, "activate", G_CALLBACK(yw__ovl_on_text_activate), pstOvl);
  g_signal_connect(pstEd, "changed", G_CALLBACK(yw__ovl_on_text_changed), pstOvl);

  pstFocus = gtk_event_controller_focus_new();
  g_signal_connect(pstFocus, "leave", G_CALLBACK(yw__ovl_on_text_focus_leave), pstOvl);
  gtk_widget_add_controller(pstEd, pstFocus);

  pstKey = gtk_event_controller_key_new();
  gtk_event_controller_set_propagation_phase(pstKey, GTK_PHASE_CAPTURE);
  g_signal_connect(pstKey, "key-pressed", G_CALLBACK(yw__ovl_on_text_key), pstOvl);
  gtk_widget_add_controller(pstEd, pstKey);

  pstOvl->pstTextEntry = pstEd;
  pstOvl->bTextEditing = DM_TRUE;
  yw__ovl_apply_text_css(pstOvl);
  yw__ovl_fit_text_entry(pstOvl);
  gtk_overlay_add_overlay(GTK_OVERLAY(pstOvl->pstRoot), pstEd);
  gtk_widget_grab_focus(pstEd);
}

/* ==================== 布局：顶部双模式胶囊、14 图标主栏与样式条 ==================== */

static void yw__ovl_layout_mode_pill(dm_io yw_lnx_overlay_st *pstOvl)
{
  yw_lnx_bar_view_st *pstB = NULL;
  int32 i32Px = 0;
  int32 i32Tw = (YW__OVL_PILL_W - (YW__OVL_PILL_PAD * 3)) / 2;

  if ((NULL == pstOvl) || (pstOvl->stBar.i32ViewW <= 0))
  {
    return;
  }
  pstB = &pstOvl->stBar;
  i32Px = (pstB->i32ViewW - YW__OVL_PILL_W) / 2;
  pstB->stModePill.i32X = i32Px;
  pstB->stModePill.i32Y = YW__OVL_PILL_Y;
  pstB->stModePill.i32W = YW__OVL_PILL_W;
  pstB->stModePill.i32H = YW__OVL_PILL_H;

  pstB->stTabShot.i32X = i32Px + YW__OVL_PILL_PAD;
  pstB->stTabShot.i32Y = YW__OVL_PILL_Y + YW__OVL_PILL_PAD;
  pstB->stTabShot.i32W = i32Tw;
  pstB->stTabShot.i32H = YW__OVL_PILL_H - (YW__OVL_PILL_PAD * 2);

  pstB->stTabLong.i32X = pstB->stTabShot.i32X + i32Tw + YW__OVL_PILL_PAD;
  pstB->stTabLong.i32Y = pstB->stTabShot.i32Y;
  pstB->stTabLong.i32W = YW__OVL_PILL_W - (YW__OVL_PILL_PAD * 3) - i32Tw;
  pstB->stTabLong.i32H = pstB->stTabShot.i32H;
}

static bool_t yw__ovl_show_style_bar(dm_in const yw_lnx_overlay_st *pstOvl)
{
  return ((NULL != pstOvl) && (YW_LNX_TOOL_NONE != pstOvl->stBar.eTool) &&
          (YW_LNX_TOOL_MOSAIC != pstOvl->stBar.eTool))
             ? DM_TRUE
             : DM_FALSE;
}

static void yw__ovl_layout_bars(dm_io yw_lnx_overlay_st *pstOvl)
{
  yw_lnx_bar_view_st *pstB = NULL;
  int32 i32BarW = (YW__OVL_BAR_PAD * 2) + ((int32)YW_LNX_TB_BTN_CNT * YW__OVL_BTN_W) +
                  (((int32)YW_LNX_TB_BTN_CNT - 3) * YW__OVL_BTN_GAP) + (2 * YW__OVL_DIV_GAP);
  int32 i32BarH = YW__OVL_BTN_H + (YW__OVL_BAR_PAD * 2);
  int32 i32TbX = 0;
  int32 i32TbY = 0;
  int32 i32Cx = 0;
  bool_t bBelow = DM_TRUE;
  uint32 u32I = 0u;

  if ((NULL == pstOvl) || (DM_FALSE == pstOvl->bHasSel))
  {
    return;
  }
  pstB = &pstOvl->stBar;
  i32TbX = pstOvl->stSel.i32X + pstOvl->stSel.i32W - i32BarW;
  i32TbX = yw__clamp_i32(i32TbX, 8,
                         (pstB->i32ViewW > (i32BarW + 8)) ? (pstB->i32ViewW - i32BarW - 8) : 8);
  i32TbY = pstOvl->stSel.i32Y + pstOvl->stSel.i32H + 8;
  if ((i32TbY + i32BarH + 8) > pstB->i32ViewH)
  {
    i32TbY = pstOvl->stSel.i32Y - i32BarH - 8;
    bBelow = DM_FALSE;
  }
  if (i32TbY < 8)
  {
    i32TbY = yw__clamp_i32(pstOvl->stSel.i32Y + 8, 8, pstB->i32ViewH - i32BarH - 8);
    bBelow = DM_FALSE;
  }

  pstB->stTbRect.i32X = i32TbX;
  pstB->stTbRect.i32Y = i32TbY;
  pstB->stTbRect.i32W = i32BarW;
  pstB->stTbRect.i32H = i32BarH;

  i32Cx = i32TbX + YW__OVL_BAR_PAD;
  for (u32I = 0u; u32I < YW_LNX_TB_BTN_CNT; u32I++)
  {
    pstB->astTbBtns[u32I].i32X = i32Cx;
    pstB->astTbBtns[u32I].i32Y = i32TbY + YW__OVL_BAR_PAD;
    pstB->astTbBtns[u32I].i32W = YW__OVL_BTN_W;
    pstB->astTbBtns[u32I].i32H = YW__OVL_BTN_H;
    i32Cx += YW__OVL_BTN_W;
    if ((YW_LNX_TB_LONG == u32I) || (YW_LNX_TB_REDO == u32I))
    {
      yw_lnx_rect_st *pstDiv = (YW_LNX_TB_LONG == u32I) ? &pstB->stTbDiv1 : &pstB->stTbDiv2;
      pstDiv->i32X = i32Cx + (YW__OVL_DIV_GAP / 2);
      pstDiv->i32Y = i32TbY + ((i32BarH - YW__OVL_DIV_H) / 2);
      pstDiv->i32W = 1;
      pstDiv->i32H = YW__OVL_DIV_H;
      i32Cx += YW__OVL_DIV_GAP;
    }
    else if ((u32I + 1u) < YW_LNX_TB_BTN_CNT)
    {
      i32Cx += YW__OVL_BTN_GAP;
    }
  }

  if (DM_TRUE == yw__ovl_show_style_bar(pstOvl))
  {
    int32 i32Sw = (YW__OVL_BAR_PAD * 2) + (9 * YW__OVL_DOT_BOX) + (7 * YW__OVL_BTN_GAP) +
                  YW__OVL_DIV_GAP;
    int32 i32Sh = YW__OVL_DOT_BOX + (YW__OVL_BAR_PAD * 2);
    int32 i32Sx = yw__clamp_i32(i32TbX + i32BarW - i32Sw, 8,
                                (pstB->i32ViewW > (i32Sw + 8)) ? (pstB->i32ViewW - i32Sw - 8) : 8);
    int32 i32Sy = (DM_TRUE == bBelow) ? (i32TbY + i32BarH + 6) : (i32TbY - i32Sh - 6);
    if ((i32Sy + i32Sh + 4) > pstB->i32ViewH)
    {
      i32Sy = i32TbY - i32Sh - 6;
    }
    if (i32Sy < 4)
    {
      i32Sy = i32TbY + i32BarH + 6;
    }
    pstB->stStyleRect.i32X = i32Sx;
    pstB->stStyleRect.i32Y = i32Sy;
    pstB->stStyleRect.i32W = i32Sw;
    pstB->stStyleRect.i32H = i32Sh;

    i32Cx = i32Sx + YW__OVL_BAR_PAD;
    for (u32I = 0u; u32I < YW_LNX_SIZE_CNT; u32I++)
    {
      pstB->astSizeDots[u32I].i32X = i32Cx;
      pstB->astSizeDots[u32I].i32Y = i32Sy + YW__OVL_BAR_PAD;
      pstB->astSizeDots[u32I].i32W = YW__OVL_DOT_BOX;
      pstB->astSizeDots[u32I].i32H = YW__OVL_DOT_BOX;
      i32Cx += YW__OVL_DOT_BOX + (((u32I + 1u) < YW_LNX_SIZE_CNT) ? YW__OVL_BTN_GAP : 0);
    }
    pstB->stStyleDiv.i32X = i32Cx + (YW__OVL_DIV_GAP / 2);
    pstB->stStyleDiv.i32Y = i32Sy + ((i32Sh - YW__OVL_DIV_H) / 2);
    pstB->stStyleDiv.i32W = 1;
    pstB->stStyleDiv.i32H = YW__OVL_DIV_H;
    i32Cx += YW__OVL_DIV_GAP;
    for (u32I = 0u; u32I < YW_LNX_COLOR_CNT; u32I++)
    {
      pstB->astColDots[u32I].i32X = i32Cx;
      pstB->astColDots[u32I].i32Y = i32Sy + YW__OVL_BAR_PAD;
      pstB->astColDots[u32I].i32W = YW__OVL_DOT_BOX;
      pstB->astColDots[u32I].i32H = YW__OVL_DOT_BOX;
      i32Cx += YW__OVL_DOT_BOX + YW__OVL_BTN_GAP;
    }
  }
  else
  {
    memset(&pstB->stStyleRect, 0, sizeof(pstB->stStyleRect));
  }
}

/* ==================== 异步离线 OCR、保存、贴图、长截屏 ==================== */

static void yw__ocr_task_free(gpointer pvUser)
{
  yw__ocr_task_st *pstTask = (yw__ocr_task_st *)pvUser;

  if (NULL == pstTask)
  {
    return;
  }
  yw_lnx_ocr_res_free(&pstTask->stRes);
  yw_lnx_img_free(&pstTask->stCrop);
  if (NULL != pstTask->pstLife)
  {
    yw_lnx_life_unref(pstTask->pstLife);
    pstTask->pstLife = NULL;
  }
  dm_free_tag(pstTask);
}

static gboolean yw__ocr_on_done_main(gpointer pvUser)
{
  yw__ocr_task_st *pstTask = (yw__ocr_task_st *)pvUser;
  yw_lnx_cap_plat_st *pstPlat = NULL;

  if (NULL == pstTask)
  {
    return G_SOURCE_REMOVE;
  }
  if ((DM_TRUE == yw_lnx_life_claim_idle(pstTask->pstLife, &pstPlat)) && (NULL != pstPlat) &&
      (NULL != pstPlat->pstOverlay) && (pstPlat->u32OcrGen == pstTask->u32Gen) &&
      (pstPlat->pstOverlay->u32OcrGen == pstTask->u32Gen))
  {
    yw_lnx_overlay_st *pstOvl = pstPlat->pstOverlay;
    pstOvl->stBar.bOcrBusy = DM_FALSE;
    if (YW_LNX_OCR_OK == pstTask->iRc)
    {
      const char *pcTxt = ((NULL != pstTask->stRes.pcText) && ('\0' != pstTask->stRes.pcText[0]))
                              ? pstTask->stRes.pcText
                              : "未识别到文字";
      yw_lnx_overlay_close(pstPlat, DM_FALSE);
      yw_lnx_ocr_show_popup(pstPlat, pcTxt, "离线文字识别结果");
      yw_lnx_cap_emit_ev(pstPlat, (uint8)YW_CAP_EV_OCR_DONE, DM_TRUE, 0, NULL);
    }
    else if (YW_LNX_OCR_ERR_NO_LANG == pstTask->iRc)
    {
      yw__ovl_toast(pstOvl, "未找到 Tesseract 语言包（请安装 tesseract-ocr-chi-sim / eng）", 2200u);
    }
    else if (YW_LNX_OCR_ERR_UNAVAILABLE == pstTask->iRc)
    {
      yw__ovl_toast(pstOvl, "当前构建未启用 Tesseract 离线 OCR 引擎", 2200u);
    }
    else
    {
      yw__ovl_toast(pstOvl, "离线文字识别失败，请重试", 1800u);
    }
  }
  return G_SOURCE_REMOVE;
}

static gpointer yw__ocr_worker(gpointer pvUser)
{
  yw__ocr_task_st *pstTask = (yw__ocr_task_st *)pvUser;
  if (NULL != pstTask)
  {
    pstTask->iRc = yw_lnx_ocr_recognize_rgba(&pstTask->stCrop, &pstTask->stRes);
    if (DM_FALSE == yw_lnx_life_post_idle(pstTask->pstLife, yw__ocr_on_done_main, pstTask,
                                          yw__ocr_task_free))
    {
      yw__ocr_task_free(pstTask);
    }
  }
  return NULL;
}

static void yw__ovl_trigger_ocr(dm_io yw_lnx_overlay_st *pstOvl)
{
  yw_lnx_cap_plat_st *pstPlat = NULL;
  yw__ocr_task_st *pstTask = NULL;
  GThread *pstThr = NULL;

  yw__ovl_commit_text(pstOvl, DM_TRUE);
  if ((NULL == pstOvl) || (NULL == pstOvl->pstPlat) || (NULL == pstOvl->pstPlat->pstLife) ||
      (DM_FALSE == pstOvl->bHasSel) || (DM_TRUE == pstOvl->stBar.bOcrBusy))
  {
    return;
  }
  pstPlat = pstOvl->pstPlat;
  pstTask = (yw__ocr_task_st *)dm_calloc_tag(1u, sizeof(*pstTask), YW_MEM_TAG_CAP);
  if (NULL == pstTask)
  {
    return;
  }
  if (DM_SUCCESS != yw__ovl_compose_selection(pstOvl, &pstTask->stCrop))
  {
    dm_free_tag(pstTask);
    return;
  }
  pstOvl->stBar.eTool = YW_LNX_TOOL_NONE;
  pstOvl->stBar.bOcrBusy = DM_TRUE;
  pstPlat->u32OcrGen++;
  if (0u == pstPlat->u32OcrGen)
  {
    pstPlat->u32OcrGen = 1u;
  }
  pstOvl->u32OcrGen = pstPlat->u32OcrGen;
  pstTask->pstLife = yw_lnx_life_ref(pstPlat->pstLife);
  pstTask->u32Gen = pstPlat->u32OcrGen;
  yw__ovl_toast(pstOvl, "正在离线识别文字…", 5000u);
  pstThr = g_thread_try_new("yw-ocr", yw__ocr_worker, pstTask, NULL);
  if (NULL != pstThr)
  {
    g_thread_unref(pstThr);
  }
  else
  {
    pstOvl->stBar.bOcrBusy = DM_FALSE;
    yw__ocr_task_free(pstTask);
  }
}

static void yw__ovl_finish_copy_or_save(dm_io yw_lnx_overlay_st *pstOvl, dm_in bool_t bSave)
{
  yw_lnx_cap_plat_st *pstPlat = NULL;
  yw_lnx_img_st stOut;
  char acPath[YW_CAP_PATH_MAX];
  uint8 u8Kind = (uint8)YW_CAP_EV_COPIED;

  yw__ovl_commit_text(pstOvl, DM_TRUE);
  if ((NULL == pstOvl) || (DM_FALSE == pstOvl->bHasSel))
  {
    return;
  }
  pstPlat = pstOvl->pstPlat;
  acPath[0] = '\0';
  memset(&stOut, 0, sizeof(stOut));
  if (DM_SUCCESS != yw__ovl_compose_selection(pstOvl, &stOut))
  {
    return;
  }
  (void)yw_lnx_clip_set_png(&stOut);
  if (DM_TRUE == bSave)
  {
    if (DM_SUCCESS ==
        yw_lnx_png_save_file(&stOut, (NULL != pstPlat) ? pstPlat->acSaveDir : NULL, acPath,
                             sizeof(acPath)))
    {
      u8Kind = (uint8)YW_CAP_EV_SAVED;
    }
  }
  yw_lnx_img_free(&stOut);
  yw_lnx_overlay_close(pstPlat, DM_FALSE);
  yw_lnx_cap_emit_ev(pstPlat, u8Kind, DM_TRUE, 0, acPath);
}

static void yw__ovl_trigger_pin(dm_io yw_lnx_overlay_st *pstOvl)
{
  yw_lnx_cap_plat_st *pstPlat = NULL;
  yw_lnx_img_st stOut;
  int iRc = DM_SUCCESS;

  yw__ovl_commit_text(pstOvl, DM_TRUE);
  if ((NULL == pstOvl) || (DM_FALSE == pstOvl->bHasSel))
  {
    return;
  }
  pstPlat = pstOvl->pstPlat;
  memset(&stOut, 0, sizeof(stOut));
  if (DM_SUCCESS != yw__ovl_compose_selection(pstOvl, &stOut))
  {
    return;
  }
  iRc = yw_lnx_pin_create(pstPlat, &stOut);
  yw_lnx_img_free(&stOut);
  if (DM_RANGE == iRc)
  {
    yw__ovl_toast(pstOvl, "最多同时保留 12 张贴图，请先关闭旧贴图", 1800u);
    return;
  }
  if (DM_SUCCESS == iRc)
  {
    yw_lnx_overlay_close(pstPlat, DM_TRUE);
  }
}

static void yw__ovl_trigger_long(dm_io yw_lnx_overlay_st *pstOvl)
{
  yw_lnx_cap_plat_st *pstPlat = NULL;
  yw_lnx_rect_st stImgRc;
  yw_lnx_img_st stFirst;

  yw__ovl_commit_text(pstOvl, DM_TRUE);
  if ((NULL == pstOvl) || (DM_FALSE == pstOvl->bHasSel))
  {
    return;
  }
  pstPlat = pstOvl->pstPlat;
  stImgRc = yw__ovl_sel_to_img_rect(pstOvl);
  if ((stImgRc.i32W < 32) || (stImgRc.i32H < 32))
  {
    yw__ovl_toast(pstOvl, "长截屏选区过小，请重新框选", 1500u);
    return;
  }
  memset(&stFirst, 0, sizeof(stFirst));
  if (DM_SUCCESS != yw_lnx_img_crop(&pstOvl->stFrozen, &stImgRc, &stFirst))
  {
    return;
  }
  yw_lnx_overlay_close(pstPlat, DM_FALSE);
  if (DM_SUCCESS != yw_lnx_scroll_start(pstPlat, &stImgRc, &stFirst))
  {
    yw_lnx_cap_emit_ev(pstPlat, 0u, DM_TRUE, 0, NULL);
  }
  yw_lnx_img_free(&stFirst);
}

static void yw__ovl_handle_tb_click(dm_io yw_lnx_overlay_st *pstOvl, dm_in uint32 u32Idx)
{
  yw__ovl_commit_text(pstOvl, DM_TRUE);
  if (u32Idx < 6u)
  {
    yw_lnx_tool_et eNext = g_aeTbTools[u32Idx];
    pstOvl->stBar.eTool = (pstOvl->stBar.eTool == eNext) ? YW_LNX_TOOL_NONE : eNext;
    yw__ovl_layout_bars(pstOvl);
    gtk_widget_queue_draw(pstOvl->pstArea);
    return;
  }
  if (YW_LNX_TB_OCR == u32Idx)
  {
    yw__ovl_trigger_ocr(pstOvl);
  }
  else if (YW_LNX_TB_LONG == u32Idx)
  {
    pstOvl->stBar.u8Mode = (uint8)YW_CAP_MODE_LONG;
    yw__ovl_trigger_long(pstOvl);
  }
  else if (YW_LNX_TB_UNDO == u32Idx)
  {
    (void)yw_lnx_annot_undo(&pstOvl->stAnnot);
    gtk_widget_queue_draw(pstOvl->pstArea);
  }
  else if (YW_LNX_TB_REDO == u32Idx)
  {
    (void)yw_lnx_annot_redo(&pstOvl->stAnnot);
    gtk_widget_queue_draw(pstOvl->pstArea);
  }
  else if (YW_LNX_TB_PIN == u32Idx)
  {
    yw__ovl_trigger_pin(pstOvl);
  }
  else if (YW_LNX_TB_SAVE == u32Idx)
  {
    yw__ovl_finish_copy_or_save(pstOvl, DM_TRUE);
  }
  else if (YW_LNX_TB_CANCEL == u32Idx)
  {
    yw_lnx_overlay_close(pstOvl->pstPlat, DM_TRUE);
  }
  else if (YW_LNX_TB_DONE == u32Idx)
  {
    yw__ovl_finish_copy_or_save(pstOvl, DM_FALSE);
  }
}

static int32 yw__ovl_hit_handle(dm_in const yw_lnx_overlay_st *pstOvl, dm_in int32 i32X,
                                dm_in int32 i32Y)
{
  int32 aiHx[8];
  int32 aiHy[8];
  int32 i32L = pstOvl->stSel.i32X;
  int32 i32T = pstOvl->stSel.i32Y;
  int32 i32R = i32L + pstOvl->stSel.i32W;
  int32 i32B = i32T + pstOvl->stSel.i32H;
  int32 i32Mx = (i32L + i32R) / 2;
  int32 i32My = (i32T + i32B) / 2;
  int32 i32I = 0;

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
    if ((abs(i32X - aiHx[i32I]) <= 9) && (abs(i32Y - aiHy[i32I]) <= 9))
    {
      return i32I;
    }
  }
  return -1;
}

/* ==================== 浮层主绘制入口 ==================== */

static void yw__ovl_draw(GtkDrawingArea *pstArea, cairo_t *pstCr, int iW, int iH, gpointer pvUser)
{
  yw_lnx_overlay_st *pstOvl = (yw_lnx_overlay_st *)pvUser;
  (void)pstArea;

  if ((NULL == pstOvl) || (NULL == pstOvl->pstFrozenSurf) || (iW <= 0) || (iH <= 0))
  {
    return;
  }
  pstOvl->stBar.i32ViewW = iW;
  pstOvl->stBar.i32ViewH = iH;
  pstOvl->dScaleX = (double)pstOvl->stFrozen.u32W / (double)iW;
  pstOvl->dScaleY = (double)pstOvl->stFrozen.u32H / (double)iH;
  yw__ovl_layout_mode_pill(pstOvl);

  /* 1. 绘制冻结全屏桌面 */
  cairo_save(pstCr);
  cairo_scale(pstCr, (double)iW / (double)pstOvl->stFrozen.u32W,
              (double)iH / (double)pstOvl->stFrozen.u32H);
  cairo_set_source_surface(pstCr, pstOvl->pstFrozenSurf, 0.0, 0.0);
  cairo_paint(pstCr);
  cairo_restore(pstCr);

  /* 2. 绘制半透明暗幕（挖空选区） */
  cairo_save(pstCr);
  cairo_set_source_rgba(pstCr, 0.0, 0.0, 0.0, 0.42);
  if (DM_FALSE == pstOvl->bHasSel)
  {
    cairo_rectangle(pstCr, 0.0, 0.0, (double)iW, (double)iH);
    cairo_fill(pstCr);
  }
  else
  {
    cairo_set_fill_rule(pstCr, CAIRO_FILL_RULE_EVEN_ODD);
    cairo_rectangle(pstCr, 0.0, 0.0, (double)iW, (double)iH);
    cairo_rectangle(pstCr, (double)pstOvl->stSel.i32X, (double)pstOvl->stSel.i32Y,
                    (double)pstOvl->stSel.i32W, (double)pstOvl->stSel.i32H);
    cairo_fill(pstCr);
  }
  cairo_restore(pstCr);

  /* 3. 绘制选区内标注 + 品牌苇金框 + 8 手柄 + HUD + 工具栏 */
  if (DM_TRUE == pstOvl->bHasSel)
  {
    yw_lnx_annot_xform_st stXf = {0, 0, pstOvl->dScaleX, pstOvl->dScaleY};
    yw_lnx_rect_st stImgRc = yw__ovl_sel_to_img_rect(pstOvl);

    cairo_save(pstCr);
    cairo_rectangle(pstCr, (double)pstOvl->stSel.i32X, (double)pstOvl->stSel.i32Y,
                    (double)pstOvl->stSel.i32W, (double)pstOvl->stSel.i32H);
    cairo_clip(pstCr);
    yw_lnx_annot_render_cairo(pstCr, &pstOvl->stFrozen, &stXf, &pstOvl->stAnnot,
                              (DM_TRUE == pstOvl->bDrawingAnnot) ? &pstOvl->stPreview : NULL);
    cairo_restore(pstCr);

    yw_lnx_ui_draw_sel_chrome(pstCr, &pstOvl->stSel, &stImgRc);
    if ((DM_FALSE == pstOvl->bSelecting) && (DM_FALSE == pstOvl->bMovingSel) &&
        (DM_FALSE == pstOvl->bResizingSel) && (DM_FALSE == pstOvl->bDrawingAnnot))
    {
      yw__ovl_layout_bars(pstOvl);
      yw_lnx_ui_draw_toolbar(pstCr, &pstOvl->stBar);
    }
  }

  /* 4. 顶部居中双模式胶囊 [截图 | 长截屏] 与 Toast */
  yw_lnx_ui_draw_mode_pill(pstCr, &pstOvl->stBar);
  yw_lnx_ui_draw_toast(pstCr, iW, pstOvl->acToast);
}

/* ==================== 鼠标与键盘交互 ==================== */

static bool_t yw__ovl_handle_style_click(dm_io yw_lnx_overlay_st *pstOvl, dm_in int32 i32X,
                                         dm_in int32 i32Y)
{
  yw_lnx_bar_view_st *pstB = &pstOvl->stBar;
  uint32 u32I = 0u;

  if ((pstB->stStyleRect.i32W <= 0) ||
      (DM_FALSE == yw__pt_in_rect(i32X, i32Y, &pstB->stStyleRect)))
  {
    return DM_FALSE;
  }
  for (u32I = 0u; u32I < YW_LNX_SIZE_CNT; u32I++)
  {
    if (DM_TRUE == yw__pt_in_rect(i32X, i32Y, &pstB->astSizeDots[u32I]))
    {
      pstB->i32SizeIdx = (int32)u32I;
      if (DM_TRUE == pstOvl->bTextEditing)
      {
        yw__ovl_apply_text_css(pstOvl);
        yw__ovl_fit_text_entry(pstOvl);
      }
      gtk_widget_queue_draw(pstOvl->pstArea);
      return DM_TRUE;
    }
  }
  for (u32I = 0u; u32I < YW_LNX_COLOR_CNT; u32I++)
  {
    if (DM_TRUE == yw__pt_in_rect(i32X, i32Y, &pstB->astColDots[u32I]))
    {
      pstB->i32ColorIdx = (int32)u32I;
      if (DM_TRUE == pstOvl->bTextEditing)
      {
        yw__ovl_apply_text_css(pstOvl);
      }
      gtk_widget_queue_draw(pstOvl->pstArea);
      return DM_TRUE;
    }
  }
  return DM_TRUE;
}

static bool_t yw__ovl_handle_mode_pill_click(dm_io yw_lnx_overlay_st *pstOvl, dm_in int32 i32X,
                                             dm_in int32 i32Y)
{
  yw_lnx_bar_view_st *pstB = &pstOvl->stBar;

  if (DM_FALSE == yw__pt_in_rect(i32X, i32Y, &pstB->stModePill))
  {
    return DM_FALSE;
  }
  yw__ovl_commit_text(pstOvl, DM_TRUE);
  if (DM_TRUE == yw__pt_in_rect(i32X, i32Y, &pstB->stTabShot))
  {
    pstB->u8Mode = (uint8)YW_CAP_MODE_SHOT;
    gtk_widget_queue_draw(pstOvl->pstArea);
  }
  else if (DM_TRUE == yw__pt_in_rect(i32X, i32Y, &pstB->stTabLong))
  {
    pstB->u8Mode = (uint8)YW_CAP_MODE_LONG;
    if (DM_TRUE == pstOvl->bHasSel)
    {
      yw__ovl_trigger_long(pstOvl);
    }
    else
    {
      gtk_widget_queue_draw(pstOvl->pstArea);
    }
  }
  return DM_TRUE;
}

static void yw__ovl_on_press(GtkGestureClick *pstGest, int iPress, double dX, double dY,
                             gpointer pvUser)
{
  yw_lnx_overlay_st *pstOvl = (yw_lnx_overlay_st *)pvUser;
  int32 i32X = (int32)llround(dX);
  int32 i32Y = (int32)llround(dY);
  uint32 u32I = 0u;
  (void)pstGest;

  if (NULL == pstOvl)
  {
    return;
  }
  if (DM_TRUE == yw__ovl_handle_mode_pill_click(pstOvl, i32X, i32Y))
  {
    return;
  }
  if ((DM_TRUE == pstOvl->bHasSel) && (DM_FALSE == pstOvl->bSelecting))
  {
    if (DM_TRUE == yw__ovl_handle_style_click(pstOvl, i32X, i32Y))
    {
      return;
    }
    if (DM_TRUE == yw__pt_in_rect(i32X, i32Y, &pstOvl->stBar.stTbRect))
    {
      for (u32I = 0u; u32I < YW_LNX_TB_BTN_CNT; u32I++)
      {
        if (DM_TRUE == yw__pt_in_rect(i32X, i32Y, &pstOvl->stBar.astTbBtns[u32I]))
        {
          yw__ovl_handle_tb_click(pstOvl, u32I);
          return;
        }
      }
      return;
    }
    yw__ovl_commit_text(pstOvl, DM_TRUE);

    if ((iPress >= 2) && (YW_LNX_TOOL_NONE == pstOvl->stBar.eTool) &&
        (DM_TRUE == yw__pt_in_rect(i32X, i32Y, &pstOvl->stSel)))
    {
      yw__ovl_finish_copy_or_save(pstOvl, DM_FALSE);
      return;
    }
    if ((YW_LNX_TOOL_TEXT == pstOvl->stBar.eTool) &&
        (DM_TRUE == yw__pt_in_rect(i32X, i32Y, &pstOvl->stSel)))
    {
      yw__ovl_begin_text_at(pstOvl, i32X, i32Y);
      return;
    }
    if ((YW_LNX_TOOL_NONE != pstOvl->stBar.eTool) &&
        (DM_TRUE == yw__pt_in_rect(i32X, i32Y, &pstOvl->stSel)))
    {
      memset(&pstOvl->stPreview, 0, sizeof(pstOvl->stPreview));
      pstOvl->stPreview.eTool = pstOvl->stBar.eTool;
      pstOvl->stPreview.u32Rgb = g_au32Palette[pstOvl->stBar.i32ColorIdx];
      pstOvl->stPreview.i32Width = g_ai32StrokePx[pstOvl->stBar.i32SizeIdx];
      pstOvl->stPreview.stStart.i32X = i32X;
      pstOvl->stPreview.stStart.i32Y = i32Y;
      pstOvl->stPreview.stEnd.i32X = i32X;
      pstOvl->stPreview.stEnd.i32Y = i32Y;
      if (YW_LNX_TOOL_PEN == pstOvl->stBar.eTool)
      {
        pstOvl->stPreview.astPts[0] = pstOvl->stPreview.stStart;
        pstOvl->stPreview.u32PtCnt = 1u;
      }
      pstOvl->bDrawingAnnot = DM_TRUE;
      gtk_widget_queue_draw(pstOvl->pstArea);
      return;
    }
    pstOvl->i32ResizeIdx = yw__ovl_hit_handle(pstOvl, i32X, i32Y);
    if (pstOvl->i32ResizeIdx >= 0)
    {
      pstOvl->bResizingSel = DM_TRUE;
      pstOvl->stDragStart.i32X = i32X;
      pstOvl->stDragStart.i32Y = i32Y;
      pstOvl->stSelOrig = pstOvl->stSel;
      return;
    }
    if (DM_TRUE == yw__pt_in_rect(i32X, i32Y, &pstOvl->stSel))
    {
      pstOvl->bMovingSel = DM_TRUE;
      pstOvl->stDragStart.i32X = i32X;
      pstOvl->stDragStart.i32Y = i32Y;
      pstOvl->stSelOrig = pstOvl->stSel;
      return;
    }
  }

  yw__ovl_commit_text(pstOvl, DM_FALSE);
  pstOvl->bHasSel = DM_TRUE;
  pstOvl->bSelecting = DM_TRUE;
  pstOvl->stBar.eTool = YW_LNX_TOOL_NONE;
  yw_lnx_annot_reset(&pstOvl->stAnnot);
  pstOvl->stDragStart.i32X = i32X;
  pstOvl->stDragStart.i32Y = i32Y;
  pstOvl->stSel.i32X = i32X;
  pstOvl->stSel.i32Y = i32Y;
  pstOvl->stSel.i32W = 1;
  pstOvl->stSel.i32H = 1;
  gtk_widget_queue_draw(pstOvl->pstArea);
}

static void yw__ovl_update_hover(dm_io yw_lnx_overlay_st *pstOvl, dm_in int32 i32X,
                                 dm_in int32 i32Y)
{
  yw_lnx_bar_view_st *pstB = &pstOvl->stBar;
  int32 i32Tab = -1;
  int32 i32Hit = -1;
  uint32 u32I = 0u;
  bool_t bDirty = DM_FALSE;

  if (DM_TRUE == yw__pt_in_rect(i32X, i32Y, &pstB->stTabShot))
  {
    i32Tab = 0;
  }
  else if (DM_TRUE == yw__pt_in_rect(i32X, i32Y, &pstB->stTabLong))
  {
    i32Tab = 1;
  }
  if (i32Tab != pstB->i32HoverTab)
  {
    pstB->i32HoverTab = i32Tab;
    bDirty = DM_TRUE;
  }
  if (DM_TRUE == pstOvl->bHasSel)
  {
    for (u32I = 0u; u32I < YW_LNX_TB_BTN_CNT; u32I++)
    {
      if (DM_TRUE == yw__pt_in_rect(i32X, i32Y, &pstB->astTbBtns[u32I]))
      {
        i32Hit = (int32)u32I;
        break;
      }
    }
    if (i32Hit != pstB->i32HoverTb)
    {
      pstB->i32HoverTb = i32Hit;
      bDirty = DM_TRUE;
    }
  }
  if (DM_TRUE == bDirty)
  {
    gtk_widget_queue_draw(pstOvl->pstArea);
  }
}

static void yw__ovl_on_motion(GtkEventControllerMotion *pstCtrl, double dX, double dY,
                              gpointer pvUser)
{
  yw_lnx_overlay_st *pstOvl = (yw_lnx_overlay_st *)pvUser;
  int32 i32X = (int32)llround(dX);
  int32 i32Y = (int32)llround(dY);
  (void)pstCtrl;

  if (NULL == pstOvl)
  {
    return;
  }
  if (DM_TRUE == pstOvl->bSelecting)
  {
    int32 i32X0 = (i32X < pstOvl->stDragStart.i32X) ? i32X : pstOvl->stDragStart.i32X;
    int32 i32Y0 = (i32Y < pstOvl->stDragStart.i32Y) ? i32Y : pstOvl->stDragStart.i32Y;
    int32 i32X1 = (i32X > pstOvl->stDragStart.i32X) ? i32X : pstOvl->stDragStart.i32X;
    int32 i32Y1 = (i32Y > pstOvl->stDragStart.i32Y) ? i32Y : pstOvl->stDragStart.i32Y;
    pstOvl->stSel.i32X = yw__clamp_i32(i32X0, 0, pstOvl->stBar.i32ViewW);
    pstOvl->stSel.i32Y = yw__clamp_i32(i32Y0, 0, pstOvl->stBar.i32ViewH);
    pstOvl->stSel.i32W = yw__clamp_i32(i32X1 - pstOvl->stSel.i32X, 1,
                                       pstOvl->stBar.i32ViewW - pstOvl->stSel.i32X);
    pstOvl->stSel.i32H = yw__clamp_i32(i32Y1 - pstOvl->stSel.i32Y, 1,
                                       pstOvl->stBar.i32ViewH - pstOvl->stSel.i32Y);
    gtk_widget_queue_draw(pstOvl->pstArea);
    return;
  }
  if (DM_TRUE == pstOvl->bMovingSel)
  {
    int32 i32Dx = i32X - pstOvl->stDragStart.i32X;
    int32 i32Dy = i32Y - pstOvl->stDragStart.i32Y;
    pstOvl->stSel.i32X = yw__clamp_i32(pstOvl->stSelOrig.i32X + i32Dx, 0,
                                       pstOvl->stBar.i32ViewW - pstOvl->stSelOrig.i32W);
    pstOvl->stSel.i32Y = yw__clamp_i32(pstOvl->stSelOrig.i32Y + i32Dy, 0,
                                       pstOvl->stBar.i32ViewH - pstOvl->stSelOrig.i32H);
    gtk_widget_queue_draw(pstOvl->pstArea);
    return;
  }
  if (DM_TRUE == pstOvl->bResizingSel)
  {
    int32 i32L = pstOvl->stSelOrig.i32X;
    int32 i32T = pstOvl->stSelOrig.i32Y;
    int32 i32R = i32L + pstOvl->stSelOrig.i32W;
    int32 i32B = i32T + pstOvl->stSelOrig.i32H;
    int32 i32Idx = pstOvl->i32ResizeIdx;
    if ((0 == i32Idx) || (6 == i32Idx) || (7 == i32Idx))
    {
      i32L = yw__clamp_i32(i32X, 0, i32R - 8);
    }
    if ((2 == i32Idx) || (3 == i32Idx) || (4 == i32Idx))
    {
      i32R = yw__clamp_i32(i32X, i32L + 8, pstOvl->stBar.i32ViewW);
    }
    if ((0 == i32Idx) || (1 == i32Idx) || (2 == i32Idx))
    {
      i32T = yw__clamp_i32(i32Y, 0, i32B - 8);
    }
    if ((4 == i32Idx) || (5 == i32Idx) || (6 == i32Idx))
    {
      i32B = yw__clamp_i32(i32Y, i32T + 8, pstOvl->stBar.i32ViewH);
    }
    pstOvl->stSel.i32X = i32L;
    pstOvl->stSel.i32Y = i32T;
    pstOvl->stSel.i32W = i32R - i32L;
    pstOvl->stSel.i32H = i32B - i32T;
    gtk_widget_queue_draw(pstOvl->pstArea);
    return;
  }
  if (DM_TRUE == pstOvl->bDrawingAnnot)
  {
    pstOvl->stPreview.stEnd.i32X = i32X;
    pstOvl->stPreview.stEnd.i32Y = i32Y;
    if ((YW_LNX_TOOL_PEN == pstOvl->stPreview.eTool) &&
        (pstOvl->stPreview.u32PtCnt < YW_LNX_PEN_PTS_MAX))
    {
      pstOvl->stPreview.astPts[pstOvl->stPreview.u32PtCnt].i32X = i32X;
      pstOvl->stPreview.astPts[pstOvl->stPreview.u32PtCnt].i32Y = i32Y;
      pstOvl->stPreview.u32PtCnt++;
    }
    gtk_widget_queue_draw(pstOvl->pstArea);
    return;
  }
  yw__ovl_update_hover(pstOvl, i32X, i32Y);
}

static void yw__ovl_on_release(GtkGestureClick *pstGest, int iPress, double dX, double dY,
                               gpointer pvUser)
{
  yw_lnx_overlay_st *pstOvl = (yw_lnx_overlay_st *)pvUser;
  (void)pstGest;
  (void)iPress;
  (void)dX;
  (void)dY;

  if (NULL == pstOvl)
  {
    return;
  }
  if (DM_TRUE == pstOvl->bSelecting)
  {
    pstOvl->bSelecting = DM_FALSE;
    if ((pstOvl->stSel.i32W < 4) || (pstOvl->stSel.i32H < 4))
    {
      pstOvl->bHasSel = DM_FALSE;
      gtk_widget_queue_draw(pstOvl->pstArea);
      return;
    }
    if ((uint8)YW_CAP_MODE_LONG == pstOvl->stBar.u8Mode)
    {
      yw__ovl_trigger_long(pstOvl);
      return;
    }
    if ((uint8)YW_CAP_MODE_OCR == pstOvl->stBar.u8Mode)
    {
      yw__ovl_trigger_ocr(pstOvl);
      return;
    }
    gtk_widget_queue_draw(pstOvl->pstArea);
    return;
  }
  if (DM_TRUE == pstOvl->bDrawingAnnot)
  {
    pstOvl->bDrawingAnnot = DM_FALSE;
    (void)yw_lnx_annot_push(&pstOvl->stAnnot, &pstOvl->stPreview);
    memset(&pstOvl->stPreview, 0, sizeof(pstOvl->stPreview));
    gtk_widget_queue_draw(pstOvl->pstArea);
  }
  if ((DM_TRUE == pstOvl->bMovingSel) || (DM_TRUE == pstOvl->bResizingSel))
  {
    pstOvl->bMovingSel = DM_FALSE;
    pstOvl->bResizingSel = DM_FALSE;
    pstOvl->i32ResizeIdx = -1;
    gtk_widget_queue_draw(pstOvl->pstArea);
  }
}

static void yw__ovl_on_right_press(GtkGestureClick *pstGest, int iPress, double dX, double dY,
                                   gpointer pvUser)
{
  yw_lnx_overlay_st *pstOvl = (yw_lnx_overlay_st *)pvUser;
  (void)pstGest;
  (void)iPress;
  (void)dX;
  (void)dY;
  if (NULL != pstOvl)
  {
    yw__ovl_commit_text(pstOvl, DM_FALSE);
    yw_lnx_overlay_close(pstOvl->pstPlat, DM_TRUE);
  }
}

static gboolean yw__ovl_on_key(GtkEventControllerKey *pstCtrl, guint uKeyval, guint uKeycode,
                               GdkModifierType eState, gpointer pvUser)
{
  yw_lnx_overlay_st *pstOvl = (yw_lnx_overlay_st *)pvUser;
  (void)pstCtrl;
  (void)uKeycode;

  if (NULL == pstOvl)
  {
    return FALSE;
  }
  if (DM_TRUE == pstOvl->bTextEditing)
  {
    if (GDK_KEY_Escape == uKeyval)
    {
      yw__ovl_commit_text(pstOvl, DM_FALSE);
      return TRUE;
    }
    return FALSE;
  }
  if (GDK_KEY_Escape == uKeyval)
  {
    yw_lnx_overlay_close(pstOvl->pstPlat, DM_TRUE);
    return TRUE;
  }
  if ((GDK_KEY_Return == uKeyval) || (GDK_KEY_KP_Enter == uKeyval))
  {
    yw__ovl_finish_copy_or_save(pstOvl, DM_FALSE);
    return TRUE;
  }
  if (0u != (eState & GDK_CONTROL_MASK))
  {
    if ((GDK_KEY_z == uKeyval) || (GDK_KEY_Z == uKeyval))
    {
      if (0u != (eState & GDK_SHIFT_MASK))
      {
        (void)yw_lnx_annot_redo(&pstOvl->stAnnot);
      }
      else
      {
        (void)yw_lnx_annot_undo(&pstOvl->stAnnot);
      }
      gtk_widget_queue_draw(pstOvl->pstArea);
      return TRUE;
    }
    if ((GDK_KEY_y == uKeyval) || (GDK_KEY_Y == uKeyval))
    {
      (void)yw_lnx_annot_redo(&pstOvl->stAnnot);
      gtk_widget_queue_draw(pstOvl->pstArea);
      return TRUE;
    }
    if ((GDK_KEY_s == uKeyval) || (GDK_KEY_S == uKeyval))
    {
      yw__ovl_finish_copy_or_save(pstOvl, DM_TRUE);
      return TRUE;
    }
    if ((GDK_KEY_c == uKeyval) || (GDK_KEY_C == uKeyval))
    {
      yw__ovl_finish_copy_or_save(pstOvl, DM_FALSE);
      return TRUE;
    }
  }
  return FALSE;
}

static gboolean yw__ovl_on_close_request(GtkWindow *pstWin, gpointer pvUser)
{
  yw_lnx_overlay_st *pstOvl = (yw_lnx_overlay_st *)pvUser;
  (void)pstWin;
  if (NULL != pstOvl)
  {
    yw__ovl_commit_text(pstOvl, DM_FALSE);
    pstOvl->bTextClosing = DM_TRUE;
  }
  return FALSE;
}

static void yw__ovl_on_destroy(GtkWidget *pstW, gpointer pvUser)
{
  yw_lnx_overlay_st *pstOvl = (yw_lnx_overlay_st *)pvUser;
  (void)pstW;
  if (NULL == pstOvl)
  {
    return;
  }
  pstOvl->bTextClosing = DM_TRUE;
  pstOvl->bTextEditing = DM_FALSE;
  pstOvl->pstTextEntry = NULL;
  if (NULL != pstOvl->pstTextCss)
  {
    GdkDisplay *pstDpy = gdk_display_get_default();
    if (NULL != pstDpy)
    {
      gtk_style_context_remove_provider_for_display(pstDpy,
                                                    GTK_STYLE_PROVIDER(pstOvl->pstTextCss));
    }
    g_object_unref(pstOvl->pstTextCss);
    pstOvl->pstTextCss = NULL;
  }
  if (0u != pstOvl->uToastSrc)
  {
    g_source_remove(pstOvl->uToastSrc);
    pstOvl->uToastSrc = 0u;
  }
  if (NULL != pstOvl->pstFrozenSurf)
  {
    cairo_surface_destroy(pstOvl->pstFrozenSurf);
    pstOvl->pstFrozenSurf = NULL;
  }
  yw_lnx_img_free(&pstOvl->stFrozen);
  if ((NULL != pstOvl->pstPlat) && (pstOvl->pstPlat->pstOverlay == pstOvl))
  {
    pstOvl->pstPlat->pstOverlay = NULL;
  }
  dm_free_tag(pstOvl);
}

void yw_lnx_overlay_close(dm_io yw_lnx_cap_plat_st *pstPlat, dm_in bool_t bEmitSessionEnd)
{
  if ((NULL != pstPlat) && (NULL != pstPlat->pstOverlay))
  {
    yw_lnx_overlay_st *pstOvl = pstPlat->pstOverlay;
    pstPlat->pstOverlay = NULL;
    yw__ovl_commit_text(pstOvl, DM_FALSE);
    pstOvl->bTextClosing = DM_TRUE;
    if (NULL != pstOvl->pstWin)
    {
      GtkWindow *pstWin = pstOvl->pstWin;
      pstOvl->pstWin = NULL;
      gtk_window_destroy(pstWin);
    }
    else
    {
      yw__ovl_on_destroy(NULL, pstOvl);
    }
  }
  if (DM_TRUE == bEmitSessionEnd)
  {
    yw_lnx_cap_emit_ev(pstPlat, 0u, DM_TRUE, 0, NULL);
  }
}

int yw_lnx_overlay_open(dm_io yw_lnx_cap_plat_st *pstPlat, dm_in uint8 u8Mode,
                        dm_io yw_lnx_img_st *pstFrozen)
{
  yw_lnx_overlay_st *pstOvl = NULL;
  GtkWidget *pstWin = NULL;
  GtkWidget *pstRoot = NULL;
  GtkWidget *pstArea = NULL;
  GtkGesture *pstLeft = NULL;
  GtkGesture *pstRight = NULL;
  GtkEventController *pstMotion = NULL;
  GtkEventController *pstKey = NULL;
  GdkDisplay *pstDpy = NULL;

  if ((NULL == pstPlat) || (NULL == pstFrozen) || (NULL == pstFrozen->pu8Rgba) ||
      (DM_FALSE == pstPlat->bGtkReady))
  {
    return DM_INVALID;
  }
  yw_lnx_overlay_close(pstPlat, DM_FALSE);
  yw_lnx_cap_ensure_css(pstPlat);

  pstOvl = (yw_lnx_overlay_st *)dm_calloc_tag(1u, sizeof(*pstOvl), YW_MEM_TAG_CAP);
  if (NULL == pstOvl)
  {
    return DM_ALLOC;
  }
  pstOvl->pstPlat = pstPlat;
  pstOvl->stBar.u8Mode = u8Mode;
  pstOvl->stFrozen = *pstFrozen;
  memset(pstFrozen, 0, sizeof(*pstFrozen));
  pstOvl->pstFrozenSurf = yw_lnx_img_to_cairo(&pstOvl->stFrozen);
  if (NULL == pstOvl->pstFrozenSurf)
  {
    yw_lnx_img_free(&pstOvl->stFrozen);
    dm_free_tag(pstOvl);
    return DM_ALLOC;
  }
  pstOvl->stBar.i32ColorIdx = 0; /* 默认醒目红 */
  pstOvl->stBar.i32SizeIdx = 1;  /* 默认中档 3px / 18px */
  pstOvl->stBar.i32HoverTb = -1;
  pstOvl->stBar.i32HoverTab = -1;
  pstOvl->i32ResizeIdx = -1;

  pstDpy = gdk_display_get_default();
  if (NULL != pstDpy)
  {
    pstOvl->pstTextCss = gtk_css_provider_new();
    gtk_style_context_add_provider_for_display(pstDpy, GTK_STYLE_PROVIDER(pstOvl->pstTextCss),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1u);
  }

  pstWin = gtk_window_new();
  gtk_window_set_title(GTK_WINDOW(pstWin), "一苇截图");
  gtk_window_set_decorated(GTK_WINDOW(pstWin), FALSE);
  gtk_window_set_default_size(GTK_WINDOW(pstWin), (int)pstOvl->stFrozen.u32W,
                              (int)pstOvl->stFrozen.u32H);
  gtk_window_fullscreen(GTK_WINDOW(pstWin));

  pstRoot = gtk_overlay_new();
  pstArea = gtk_drawing_area_new();
  gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(pstArea), (int)pstOvl->stFrozen.u32W);
  gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(pstArea), (int)pstOvl->stFrozen.u32H);
  gtk_widget_set_hexpand(pstArea, TRUE);
  gtk_widget_set_vexpand(pstArea, TRUE);
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(pstArea), yw__ovl_draw, pstOvl, NULL);
  gtk_overlay_set_child(GTK_OVERLAY(pstRoot), pstArea);
  gtk_window_set_child(GTK_WINDOW(pstWin), pstRoot);

  pstLeft = gtk_gesture_click_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(pstLeft), GDK_BUTTON_PRIMARY);
  g_signal_connect(pstLeft, "pressed", G_CALLBACK(yw__ovl_on_press), pstOvl);
  g_signal_connect(pstLeft, "released", G_CALLBACK(yw__ovl_on_release), pstOvl);
  gtk_widget_add_controller(pstArea, GTK_EVENT_CONTROLLER(pstLeft));

  pstRight = gtk_gesture_click_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(pstRight), GDK_BUTTON_SECONDARY);
  g_signal_connect(pstRight, "pressed", G_CALLBACK(yw__ovl_on_right_press), pstOvl);
  gtk_widget_add_controller(pstArea, GTK_EVENT_CONTROLLER(pstRight));

  pstMotion = gtk_event_controller_motion_new();
  g_signal_connect(pstMotion, "motion", G_CALLBACK(yw__ovl_on_motion), pstOvl);
  gtk_widget_add_controller(pstArea, pstMotion);

  pstKey = gtk_event_controller_key_new();
  g_signal_connect(pstKey, "key-pressed", G_CALLBACK(yw__ovl_on_key), pstOvl);
  gtk_widget_add_controller(pstWin, pstKey);

  pstOvl->pstWin = GTK_WINDOW(pstWin);
  pstOvl->pstRoot = pstRoot;
  pstOvl->pstArea = pstArea;
  pstPlat->pstOverlay = pstOvl;
  g_signal_connect(pstWin, "close-request", G_CALLBACK(yw__ovl_on_close_request), pstOvl);
  g_signal_connect(pstWin, "destroy", G_CALLBACK(yw__ovl_on_destroy), pstOvl);

  if ((uint8)YW_CAP_MODE_LONG == u8Mode)
  {
    yw__ovl_toast(pstOvl, "框选要滚动截取的区域（Esc/右键取消）", 2200u);
  }
  else if ((uint8)YW_CAP_MODE_OCR == u8Mode)
  {
    yw__ovl_toast(pstOvl, "框选需要离线识别文字的区域（Esc/右键取消）", 2200u);
  }

  gtk_window_present(GTK_WINDOW(pstWin));
  return DM_SUCCESS;
}
