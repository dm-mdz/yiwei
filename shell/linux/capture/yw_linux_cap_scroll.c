/**
 ******************************************************************************
 * @file    yw_linux_cap_scroll.c
 * @brief   Linux 滚动长截屏控制器（100% 复用纯 C11 yw_stitch 条带拼接引擎与 PNG 导出）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#define DM_LOG_MOD "yiwei.cap.lnx.scroll"
#include "yw_linux_cap_int.h"

#include <dm/log.h>
#include <stdio.h>
#include <string.h>

#define YW__SCROLL_TICK_MS 350u

struct yw_lnx_scroll
{
  yw_lnx_cap_plat_st *pstPlat;
  yw_stitch_t *pstStitch;
  yw_lnx_rect_st stSel;
  GtkWindow *pstWin;
  GtkWidget *pstLblHud;
  GtkWidget *pstLblHint;
  GtkWidget *pstPreview;
  GtkWidget *pstBtnAuto;
  cairo_surface_t *pstTailSurf;
  uint32 u32TailW;
  uint32 u32TailH;
  guint uTimerSrc;
  uint32 u32Gen;
  bool_t bAutoCapture;
  bool_t bGrabInFlight;
  bool_t bFinished;
};

typedef struct yw__scroll_grab_task
{
  yw_lnx_plat_life_st *pstLife;
  uint32 u32Gen;
  yw_lnx_rect_st stSel;
  yw_lnx_img_st stFrame;
  int iRc;
} yw__scroll_grab_task_st;

typedef struct yw__stitch_row_ctx
{
  yw_lnx_img_st *pstImg;
  uint32 u32MaxH;
} yw__stitch_row_ctx_st;

static int yw__stitch_copy_row(dm_in uint32 u32RowY, dm_in const uint8 *pu8RgbaRow,
                               dm_in uint32 u32Width, dm_io void *pvUser)
{
  yw__stitch_row_ctx_st *pstCtx = (yw__stitch_row_ctx_st *)pvUser;

  if ((NULL == pstCtx) || (NULL == pstCtx->pstImg) || (NULL == pu8RgbaRow) ||
      (u32RowY >= pstCtx->u32MaxH) || (u32Width != pstCtx->pstImg->u32W))
  {
    return DM_RANGE;
  }
  memcpy(pstCtx->pstImg->pu8Rgba + ((size_t)u32RowY * pstCtx->pstImg->u32Stride), pu8RgbaRow,
         (size_t)u32Width * 4u);
  return DM_SUCCESS;
}

int yw_lnx_scroll_export_rgba(dm_in const yw_stitch_t *pstSt, dm_out yw_lnx_img_st *pstOut)
{
  yw_stitch_info_st stInfo;
  yw__stitch_row_ctx_st stCtx;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSt) || (NULL == pstOut))
  {
    return DM_INVALID;
  }
  memset(&stInfo, 0, sizeof(stInfo));
  memset(pstOut, 0, sizeof(*pstOut));
  yw_stitch_get_info(pstSt, &stInfo);
  if ((0u == stInfo.u32Width) || (0u == stInfo.u32TotalHeight))
  {
    return DM_INVALID;
  }
  iRc = yw_lnx_img_alloc(stInfo.u32Width, stInfo.u32TotalHeight, pstOut);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  stCtx.pstImg = pstOut;
  stCtx.u32MaxH = stInfo.u32TotalHeight;
  iRc = yw_stitch_export_rows(pstSt, yw__stitch_copy_row, &stCtx);
  if (DM_SUCCESS != iRc)
  {
    yw_lnx_img_free(pstOut);
  }
  return iRc;
}

int yw_lnx_scroll_export_png(dm_in const yw_stitch_t *pstSt, dm_in const char *pcSaveDir,
                             dm_out char *pcOutPath, dm_in size_t uOutCap)
{
  yw_lnx_img_st stImg;
  int iRc = DM_SUCCESS;

  memset(&stImg, 0, sizeof(stImg));
  iRc = yw_lnx_scroll_export_rgba(pstSt, &stImg);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  iRc = yw_lnx_png_save_file(&stImg, pcSaveDir, pcOutPath, uOutCap);
  yw_lnx_img_free(&stImg);
  return iRc;
}

static void yw__scroll_refresh_tail(yw_lnx_scroll_st *pstSc)
{
  yw_stitch_info_st stInfo;
  uint32 u32Rows = 0u;
  yw_lnx_img_st stTail;
  yw__stitch_row_ctx_st stCtx;

  if ((NULL == pstSc) || (NULL == pstSc->pstStitch))
  {
    return;
  }
  memset(&stInfo, 0, sizeof(stInfo));
  memset(&stTail, 0, sizeof(stTail));
  yw_stitch_get_info(pstSc->pstStitch, &stInfo);
  if ((0u == stInfo.u32Width) || (0u == stInfo.u32TotalHeight))
  {
    return;
  }
  u32Rows = (stInfo.u32TotalHeight > 320u) ? 320u : stInfo.u32TotalHeight;
  if (DM_SUCCESS != yw_lnx_img_alloc(stInfo.u32Width, u32Rows, &stTail))
  {
    return;
  }
  stCtx.pstImg = &stTail;
  stCtx.u32MaxH = u32Rows;
  if (DM_SUCCESS == yw_stitch_export_tail(pstSc->pstStitch, u32Rows, yw__stitch_copy_row, &stCtx))
  {
    cairo_surface_t *pstSurf = yw_lnx_img_to_cairo(&stTail);
    if (NULL != pstSurf)
    {
      if (NULL != pstSc->pstTailSurf)
      {
        cairo_surface_destroy(pstSc->pstTailSurf);
      }
      pstSc->pstTailSurf = pstSurf;
      pstSc->u32TailW = stTail.u32W;
      pstSc->u32TailH = stTail.u32H;
    }
  }
  yw_lnx_img_free(&stTail);
  if (NULL != pstSc->pstPreview)
  {
    gtk_widget_queue_draw(pstSc->pstPreview);
  }
}

static void yw__scroll_update_hud(yw_lnx_scroll_st *pstSc, const char *pcHint)
{
  yw_stitch_info_st stInfo;
  char acBuf[128];

  if ((NULL == pstSc) || (NULL == pstSc->pstStitch))
  {
    return;
  }
  memset(&stInfo, 0, sizeof(stInfo));
  yw_stitch_get_info(pstSc->pstStitch, &stInfo);
  (void)snprintf(acBuf, sizeof(acBuf), "长截屏 %u × %u px（上限 %u px）",
                 (unsigned int)stInfo.u32Width, (unsigned int)stInfo.u32TotalHeight,
                 (unsigned int)stInfo.u32MaxAllowedHeight);
  if (NULL != pstSc->pstLblHud)
  {
    gtk_label_set_text(GTK_LABEL(pstSc->pstLblHud), acBuf);
  }
  if ((NULL != pstSc->pstLblHint) && (NULL != pcHint))
  {
    gtk_label_set_text(GTK_LABEL(pstSc->pstLblHint), pcHint);
  }
}

static void yw__scroll_stop_timer(yw_lnx_scroll_st *pstSc)
{
  if ((NULL != pstSc) && (0u != pstSc->uTimerSrc))
  {
    g_source_remove(pstSc->uTimerSrc);
    pstSc->uTimerSrc = 0u;
  }
}

static gboolean yw__scroll_on_timer(gpointer pvUser);

static void yw__scroll_start_timer(yw_lnx_scroll_st *pstSc)
{
  if ((NULL != pstSc) && (0u == pstSc->uTimerSrc) && (DM_FALSE == pstSc->bFinished))
  {
    pstSc->uTimerSrc = g_timeout_add(YW__SCROLL_TICK_MS, yw__scroll_on_timer, pstSc);
  }
}

static void yw__scroll_grab_task_free(gpointer pvUser)
{
  yw__scroll_grab_task_st *pstTask = (yw__scroll_grab_task_st *)pvUser;

  if (NULL == pstTask)
  {
    return;
  }
  yw_lnx_img_free(&pstTask->stFrame);
  if (NULL != pstTask->pstLife)
  {
    yw_lnx_life_unref(pstTask->pstLife);
    pstTask->pstLife = NULL;
  }
  dm_free_tag(pstTask);
}

static void yw__scroll_apply_frame(yw_lnx_scroll_st *pstSc, const yw_lnx_img_st *pstFrame)
{
  yw_stitch_frame_st stIn;
  uint32 u32Delta = 0u;
  yw_stitch_step_et eStep = YW_STITCH_SAME;

  if ((NULL == pstSc) || (NULL == pstSc->pstStitch) || (DM_TRUE == pstSc->bFinished) ||
      (NULL == pstFrame) || (NULL == pstFrame->pu8Rgba))
  {
    return;
  }
  stIn.pu8Rgba = pstFrame->pu8Rgba;
  stIn.u32Width = pstFrame->u32W;
  stIn.u32Height = pstFrame->u32H;
  stIn.u32Stride = pstFrame->u32Stride;
  eStep = yw_stitch_add_frame(pstSc->pstStitch, &stIn, &u32Delta);

  if (YW_STITCH_ADDED == eStep)
  {
    yw__scroll_refresh_tail(pstSc);
    yw__scroll_update_hud(pstSc, "已自动续接新内容，继续向下滚动或点“完成”");
  }
  else if (YW_STITCH_ABOVE == eStep)
  {
    yw__scroll_update_hud(pstSc, "滚回断点上方，继续向下滚即可续接");
  }
  else if (YW_STITCH_LOST == eStep)
  {
    yw__scroll_update_hud(pstSc, "滚动过快未对上，请稍回滚一点再继续");
  }
  else if (YW_STITCH_FULL == eStep)
  {
    pstSc->bAutoCapture = DM_FALSE;
    yw__scroll_stop_timer(pstSc);
    if (NULL != pstSc->pstBtnAuto)
    {
      gtk_button_set_label(GTK_BUTTON(pstSc->pstBtnAuto), "继续采帧");
    }
    yw__scroll_update_hud(pstSc, "已达最大拼接高度，请点击“完成”或“保存”");
  }
}

static gboolean yw__scroll_on_grab_done_main(gpointer pvUser)
{
  yw__scroll_grab_task_st *pstTask = (yw__scroll_grab_task_st *)pvUser;
  yw_lnx_cap_plat_st *pstPlat = NULL;

  if (NULL == pstTask)
  {
    return G_SOURCE_REMOVE;
  }
  if ((DM_TRUE == yw_lnx_life_claim_idle(pstTask->pstLife, &pstPlat)) && (NULL != pstPlat) &&
      (NULL != pstPlat->pstScroll) && (pstPlat->u32ScrollGen == pstTask->u32Gen) &&
      (pstPlat->pstScroll->u32Gen == pstTask->u32Gen))
  {
    yw_lnx_scroll_st *pstSc = pstPlat->pstScroll;
    pstSc->bGrabInFlight = DM_FALSE;
    if ((DM_FALSE == pstSc->bFinished) && (NULL != pstSc->pstStitch))
    {
      if (DM_SUCCESS != pstTask->iRc)
      {
        pstSc->bAutoCapture = DM_FALSE;
        yw__scroll_stop_timer(pstSc);
        if (NULL != pstSc->pstBtnAuto)
        {
          gtk_button_set_label(GTK_BUTTON(pstSc->pstBtnAuto), "继续采帧");
        }
        yw__scroll_update_hud(
            pstSc, "当前桌面不支持后台直连连拍，已停止自动采帧，可点“完成/保存”或按 Esc 取消");
      }
      else
      {
        yw__scroll_apply_frame(pstSc, &pstTask->stFrame);
      }
    }
  }
  return G_SOURCE_REMOVE;
}

static gpointer yw__scroll_grab_worker(gpointer pvUser)
{
  yw__scroll_grab_task_st *pstTask = (yw__scroll_grab_task_st *)pvUser;

  if (NULL != pstTask)
  {
    pstTask->iRc = yw_lnx_grab_area(&pstTask->stSel, &pstTask->stFrame);
    if (DM_FALSE == yw_lnx_life_post_idle(pstTask->pstLife, yw__scroll_on_grab_done_main, pstTask,
                                          yw__scroll_grab_task_free))
    {
      yw__scroll_grab_task_free(pstTask);
    }
  }
  return NULL;
}

static void yw__scroll_request_grab(yw_lnx_scroll_st *pstSc)
{
  yw__scroll_grab_task_st *pstTask = NULL;
  GThread *pstThr = NULL;

  if ((NULL == pstSc) || (NULL == pstSc->pstPlat) || (NULL == pstSc->pstPlat->pstLife) ||
      (NULL == pstSc->pstStitch) || (DM_TRUE == pstSc->bFinished) ||
      (DM_TRUE == pstSc->bGrabInFlight))
  {
    return;
  }
  pstTask = (yw__scroll_grab_task_st *)dm_calloc_tag(1u, sizeof(*pstTask), YW_MEM_TAG_CAP);
  if (NULL == pstTask)
  {
    return;
  }
  pstTask->pstLife = yw_lnx_life_ref(pstSc->pstPlat->pstLife);
  pstTask->u32Gen = pstSc->u32Gen;
  pstTask->stSel = pstSc->stSel;
  pstTask->iRc = DM_IO;
  pstSc->bGrabInFlight = DM_TRUE;

  pstThr = g_thread_try_new("yw-scroll-grab", yw__scroll_grab_worker, pstTask, NULL);
  if (NULL != pstThr)
  {
    g_thread_unref(pstThr);
  }
  else
  {
    pstSc->bGrabInFlight = DM_FALSE;
    yw__scroll_grab_task_free(pstTask);
  }
}

static gboolean yw__scroll_on_timer(gpointer pvUser)
{
  yw_lnx_scroll_st *pstSc = (yw_lnx_scroll_st *)pvUser;
  if ((NULL == pstSc) || (DM_TRUE == pstSc->bFinished))
  {
    if (NULL != pstSc)
    {
      pstSc->uTimerSrc = 0u;
    }
    return G_SOURCE_REMOVE;
  }
  if (DM_FALSE == pstSc->bAutoCapture)
  {
    pstSc->uTimerSrc = 0u;
    return G_SOURCE_REMOVE;
  }
  if (DM_FALSE == pstSc->bGrabInFlight)
  {
    yw__scroll_request_grab(pstSc);
  }
  return G_SOURCE_CONTINUE;
}

static void yw__scroll_draw_preview(GtkDrawingArea *pstArea, cairo_t *pstCr, int iW, int iH,
                                    gpointer pvUser)
{
  yw_lnx_scroll_st *pstSc = (yw_lnx_scroll_st *)pvUser;
  (void)pstArea;

  cairo_set_source_rgb(pstCr, 0.96, 0.95, 0.93);
  cairo_paint(pstCr);

  if ((NULL != pstSc) && (NULL != pstSc->pstTailSurf) && (pstSc->u32TailW > 0u) &&
      (pstSc->u32TailH > 0u) && (iW > 4) && (iH > 4))
  {
    double dSx = (double)(iW - 4) / (double)pstSc->u32TailW;
    double dSy = (double)(iH - 4) / (double)pstSc->u32TailH;
    double dS = (dSx < dSy) ? dSx : dSy;
    double dDw = (double)pstSc->u32TailW * dS;
    double dDh = (double)pstSc->u32TailH * dS;
    double dOx = ((double)iW - dDw) * 0.5;
    double dOy = ((double)iH - dDh) * 0.5;
    cairo_save(pstCr);
    cairo_translate(pstCr, dOx, dOy);
    cairo_scale(pstCr, dS, dS);
    cairo_set_source_surface(pstCr, pstSc->pstTailSurf, 0.0, 0.0);
    cairo_pattern_set_filter(cairo_get_source(pstCr), CAIRO_FILTER_BILINEAR);
    cairo_paint(pstCr);
    cairo_restore(pstCr);
  }

  cairo_set_source_rgb(pstCr, 0.949, 0.718, 0.020);
  cairo_set_line_width(pstCr, 1.0);
  cairo_rectangle(pstCr, 0.5, 0.5, (double)iW - 1.0, (double)iH - 1.0);
  cairo_stroke(pstCr);
}

static int yw__scroll_finish(yw_lnx_scroll_st *pstSc, bool_t bSave)
{
  yw_lnx_cap_plat_st *pstPlat = NULL;
  yw_lnx_img_st stImg;
  char acPath[YW_CAP_PATH_MAX];
  uint8 u8Kind = (uint8)YW_CAP_EV_COPIED;
  int iRc = DM_SUCCESS;
  int iClipRc = DM_SUCCESS;

  if ((NULL == pstSc) || (DM_TRUE == pstSc->bFinished))
  {
    return DM_INVALID;
  }
  pstPlat = pstSc->pstPlat;
  acPath[0] = '\0';
  memset(&stImg, 0, sizeof(stImg));

  iRc = yw_lnx_scroll_export_rgba(pstSc->pstStitch, &stImg);
  if (DM_SUCCESS != iRc)
  {
    DM_LOG_WARN("scroll export rgba failed: rc=%d", iRc);
    yw__scroll_update_hud(pstSc, "长截屏合成导出失败，请重试或点击“取消”");
    return iRc;
  }

  iClipRc = yw_lnx_clip_set_png(&stImg);
  if (DM_TRUE == bSave)
  {
    iRc = yw_lnx_png_save_file(&stImg, (NULL != pstPlat) ? pstPlat->acSaveDir : NULL, acPath,
                               sizeof(acPath));
    if (DM_SUCCESS != iRc)
    {
      DM_LOG_WARN("scroll save png failed: rc=%d", iRc);
      yw_lnx_img_free(&stImg);
      yw__scroll_update_hud(pstSc, "长截屏保存失败，请检查保存目录后重试或点击“取消”");
      return iRc;
    }
    u8Kind = (uint8)YW_CAP_EV_SAVED;
  }
  else if (DM_SUCCESS != iClipRc)
  {
    DM_LOG_WARN("scroll clipboard copy failed: rc=%d", iClipRc);
    yw_lnx_img_free(&stImg);
    yw__scroll_update_hud(pstSc, "长截屏复制到剪贴板失败，请重试或点击“保存”");
    return iClipRc;
  }

  pstSc->bFinished = DM_TRUE;
  yw_lnx_img_free(&stImg);
  yw_lnx_scroll_abort(pstPlat, DM_FALSE);
  yw_lnx_cap_emit_ev(pstPlat, u8Kind, DM_TRUE, 0, acPath);
  return DM_SUCCESS;
}

static void yw__scroll_on_toggle_auto(GtkButton *pstBtn, gpointer pvUser)
{
  yw_lnx_scroll_st *pstSc = (yw_lnx_scroll_st *)pvUser;
  if ((NULL == pstSc) || (DM_TRUE == pstSc->bFinished))
  {
    return;
  }
  pstSc->bAutoCapture = (DM_TRUE == pstSc->bAutoCapture) ? DM_FALSE : DM_TRUE;
  gtk_button_set_label(pstBtn, (DM_TRUE == pstSc->bAutoCapture) ? "暂停采帧" : "继续采帧");
  if (DM_TRUE == pstSc->bAutoCapture)
  {
    yw__scroll_start_timer(pstSc);
    yw__scroll_update_hud(pstSc, "请向下滚动目标窗口，自动实时拼接");
  }
  else
  {
    yw__scroll_stop_timer(pstSc);
    yw__scroll_update_hud(pstSc, "已暂停自动采帧，可点“采一帧”或“完成/保存”");
  }
}

static void yw__scroll_on_step_btn(GtkButton *pstBtn, gpointer pvUser)
{
  (void)pstBtn;
  yw__scroll_request_grab((yw_lnx_scroll_st *)pvUser);
}

static void yw__scroll_on_save_btn(GtkButton *pstBtn, gpointer pvUser)
{
  (void)pstBtn;
  (void)yw__scroll_finish((yw_lnx_scroll_st *)pvUser, DM_TRUE);
}

static void yw__scroll_on_done_btn(GtkButton *pstBtn, gpointer pvUser)
{
  (void)pstBtn;
  (void)yw__scroll_finish((yw_lnx_scroll_st *)pvUser, DM_FALSE);
}

static void yw__scroll_on_cancel_btn(GtkButton *pstBtn, gpointer pvUser)
{
  yw_lnx_scroll_st *pstSc = (yw_lnx_scroll_st *)pvUser;
  (void)pstBtn;
  if (NULL != pstSc)
  {
    yw_lnx_scroll_abort(pstSc->pstPlat, DM_TRUE);
  }
}

static gboolean yw__scroll_on_key(GtkEventControllerKey *pstCtrl, guint uKeyval, guint uKeycode,
                                  GdkModifierType eState, gpointer pvUser)
{
  yw_lnx_scroll_st *pstSc = (yw_lnx_scroll_st *)pvUser;
  (void)pstCtrl;
  (void)uKeycode;
  (void)eState;
  if (NULL == pstSc)
  {
    return FALSE;
  }
  if (GDK_KEY_Escape == uKeyval)
  {
    yw_lnx_scroll_abort(pstSc->pstPlat, DM_TRUE);
    return TRUE;
  }
  if ((GDK_KEY_Return == uKeyval) || (GDK_KEY_KP_Enter == uKeyval))
  {
    (void)yw__scroll_finish(pstSc, DM_FALSE);
    return TRUE;
  }
  return FALSE;
}

static void yw__scroll_on_destroy(GtkWidget *pstW, gpointer pvUser)
{
  yw_lnx_scroll_st *pstSc = (yw_lnx_scroll_st *)pvUser;
  (void)pstW;
  if (NULL == pstSc)
  {
    return;
  }
  yw__scroll_stop_timer(pstSc);
  if (NULL != pstSc->pstTailSurf)
  {
    cairo_surface_destroy(pstSc->pstTailSurf);
    pstSc->pstTailSurf = NULL;
  }
  if (NULL != pstSc->pstStitch)
  {
    yw_stitch_destroy(pstSc->pstStitch);
    pstSc->pstStitch = NULL;
  }
  if ((NULL != pstSc->pstPlat) && (pstSc->pstPlat->pstScroll == pstSc))
  {
    pstSc->pstPlat->pstScroll = NULL;
  }
  dm_free_tag(pstSc);
}

void yw_lnx_scroll_abort(dm_io yw_lnx_cap_plat_st *pstPlat, dm_in bool_t bEmitSessionEnd)
{
  if ((NULL != pstPlat) && (NULL != pstPlat->pstScroll))
  {
    yw_lnx_scroll_st *pstSc = pstPlat->pstScroll;
    pstPlat->pstScroll = NULL;
    pstSc->bFinished = DM_TRUE;
    yw__scroll_stop_timer(pstSc);
    if (NULL != pstSc->pstWin)
    {
      GtkWindow *pstWin = pstSc->pstWin;
      pstSc->pstWin = NULL;
      gtk_window_destroy(pstWin);
    }
    else
    {
      yw__scroll_on_destroy(NULL, pstSc);
    }
  }
  if (DM_TRUE == bEmitSessionEnd)
  {
    yw_lnx_cap_emit_ev(pstPlat, 0u, DM_TRUE, 0, NULL);
  }
}

int yw_lnx_scroll_start(dm_io yw_lnx_cap_plat_st *pstPlat, dm_in const yw_lnx_rect_st *pstSel,
                        dm_in const yw_lnx_img_st *pstFirstFrame)
{
  yw_lnx_scroll_st *pstSc = NULL;
  yw_stitch_frame_st stIn;
  uint32 u32Delta = 0u;
  GtkWidget *pstWin = NULL;
  GtkWidget *pstRoot = NULL;
  GtkWidget *pstRow = NULL;
  GtkWidget *pstBtnStep = NULL;
  GtkWidget *pstBtnSave = NULL;
  GtkWidget *pstBtnDone = NULL;
  GtkWidget *pstBtnCancel = NULL;
  GtkEventController *pstKey = NULL;

  if ((NULL == pstPlat) || (NULL == pstSel) || (NULL == pstFirstFrame) ||
      (NULL == pstFirstFrame->pu8Rgba) || (DM_FALSE == pstPlat->bGtkReady))
  {
    return DM_INVALID;
  }
  yw_lnx_scroll_abort(pstPlat, DM_FALSE);
  yw_lnx_cap_ensure_css(pstPlat);

  pstSc = (yw_lnx_scroll_st *)dm_calloc_tag(1u, sizeof(*pstSc), YW_MEM_TAG_CAP);
  if (NULL == pstSc)
  {
    return DM_ALLOC;
  }
  if (DM_SUCCESS != yw_stitch_create(&pstSc->pstStitch))
  {
    dm_free_tag(pstSc);
    return DM_ALLOC;
  }

  pstPlat->u32ScrollGen++;
  if (0u == pstPlat->u32ScrollGen)
  {
    pstPlat->u32ScrollGen = 1u;
  }
  pstSc->pstPlat = pstPlat;
  pstSc->stSel = *pstSel;
  pstSc->u32Gen = pstPlat->u32ScrollGen;
  pstSc->bAutoCapture = DM_TRUE;

  stIn.pu8Rgba = pstFirstFrame->pu8Rgba;
  stIn.u32Width = pstFirstFrame->u32W;
  stIn.u32Height = pstFirstFrame->u32H;
  stIn.u32Stride = pstFirstFrame->u32Stride;
  (void)yw_stitch_add_frame(pstSc->pstStitch, &stIn, &u32Delta);

  pstWin = gtk_window_new();
  gtk_window_set_title(GTK_WINDOW(pstWin), "一苇长截屏");
  gtk_window_set_decorated(GTK_WINDOW(pstWin), FALSE);
  gtk_window_set_resizable(GTK_WINDOW(pstWin), FALSE);
  gtk_window_set_default_size(GTK_WINDOW(pstWin), 300, 320);
  gtk_widget_add_css_class(pstWin, "yw-cap-card");

  pstRoot = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_set_margin_start(pstRoot, 12);
  gtk_widget_set_margin_end(pstRoot, 12);
  gtk_widget_set_margin_top(pstRoot, 10);
  gtk_widget_set_margin_bottom(pstRoot, 10);

  pstSc->pstLblHud = gtk_label_new("长截屏准备就绪");
  gtk_widget_add_css_class(pstSc->pstLblHud, "yw-cap-title");
  gtk_widget_set_halign(pstSc->pstLblHud, GTK_ALIGN_START);

  pstSc->pstLblHint = gtk_label_new("请向下滚动目标窗口，自动实时拼接");
  gtk_widget_add_css_class(pstSc->pstLblHint, "yw-cap-sub");
  gtk_widget_set_halign(pstSc->pstLblHint, GTK_ALIGN_START);

  pstSc->pstPreview = gtk_drawing_area_new();
  gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(pstSc->pstPreview), 276);
  gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(pstSc->pstPreview), 180);
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(pstSc->pstPreview), yw__scroll_draw_preview,
                                 pstSc, NULL);

  pstRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  pstSc->pstBtnAuto = gtk_button_new_with_label("暂停采帧");
  gtk_widget_add_css_class(pstSc->pstBtnAuto, "yw-cap-btn-plain");
  pstBtnStep = gtk_button_new_with_label("采一帧");
  gtk_widget_add_css_class(pstBtnStep, "yw-cap-btn-plain");
  pstBtnSave = gtk_button_new_with_label("保存");
  gtk_widget_add_css_class(pstBtnSave, "yw-cap-btn-plain");
  pstBtnCancel = gtk_button_new_with_label("取消");
  gtk_widget_add_css_class(pstBtnCancel, "yw-cap-btn-plain");
  pstBtnDone = gtk_button_new_with_label("完成");
  gtk_widget_add_css_class(pstBtnDone, "yw-cap-btn-gold");

  gtk_box_append(GTK_BOX(pstRow), pstSc->pstBtnAuto);
  gtk_box_append(GTK_BOX(pstRow), pstBtnStep);
  gtk_box_append(GTK_BOX(pstRow), pstBtnSave);
  gtk_box_append(GTK_BOX(pstRow), pstBtnCancel);
  gtk_box_append(GTK_BOX(pstRow), pstBtnDone);

  gtk_box_append(GTK_BOX(pstRoot), pstSc->pstLblHud);
  gtk_box_append(GTK_BOX(pstRoot), pstSc->pstLblHint);
  gtk_box_append(GTK_BOX(pstRoot), pstSc->pstPreview);
  gtk_box_append(GTK_BOX(pstRoot), pstRow);
  gtk_window_set_child(GTK_WINDOW(pstWin), pstRoot);

  pstSc->pstWin = GTK_WINDOW(pstWin);
  pstPlat->pstScroll = pstSc;

  g_signal_connect(pstSc->pstBtnAuto, "clicked", G_CALLBACK(yw__scroll_on_toggle_auto), pstSc);
  g_signal_connect(pstBtnStep, "clicked", G_CALLBACK(yw__scroll_on_step_btn), pstSc);
  g_signal_connect(pstBtnSave, "clicked", G_CALLBACK(yw__scroll_on_save_btn), pstSc);
  g_signal_connect(pstBtnDone, "clicked", G_CALLBACK(yw__scroll_on_done_btn), pstSc);
  g_signal_connect(pstBtnCancel, "clicked", G_CALLBACK(yw__scroll_on_cancel_btn), pstSc);
  g_signal_connect(pstWin, "destroy", G_CALLBACK(yw__scroll_on_destroy), pstSc);

  pstKey = gtk_event_controller_key_new();
  g_signal_connect(pstKey, "key-pressed", G_CALLBACK(yw__scroll_on_key), pstSc);
  gtk_widget_add_controller(pstWin, pstKey);

  yw__scroll_refresh_tail(pstSc);
  yw__scroll_update_hud(pstSc, "请向下滚动目标窗口，自动实时拼接");
  yw__scroll_start_timer(pstSc);
  gtk_window_present(GTK_WINDOW(pstWin));
  return DM_SUCCESS;
}
