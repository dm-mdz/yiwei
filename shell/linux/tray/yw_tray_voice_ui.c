/**
 ******************************************************************************
 * @file    yw_tray_voice_ui.c
 * @brief   GTK4 无焦点语音浮窗、108x38 8 柱苇金音浪与 Wayland 双态诚实复制卡实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_tray_voice_ui.h"
#include "yw_linux_ipc.h"

#ifdef GDK_WINDOWING_WAYLAND
#include <gdk/wayland/gdkwayland.h>
#endif

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define YW_VOICE_PILL_W ((int)YW_SHELL_VBAR_PILL_W)
#define YW_VOICE_PILL_H ((int)YW_SHELL_VBAR_PILL_H)
#define YW_VOICE_WAVE_MS 33u
#define YW_VOICE_WARN_HIDE_MS YW_SHELL_VBAR_AUTO_HIDE_MS

struct yw_tray_voice_ui
{
  yw_linux_panel_model_st *pstPanel;
  yw_tray_voice_ui_cbs_st stCbs;
  yw_shell_vbar_vm_st stLastVm;
  GtkWidget *pstWin;
  GtkWidget *pstBubbleBox;
  GtkWidget *pstPrimaryLbl;
  GtkWidget *pstHintLbl;
  GtkWidget *pstPillArea;
  GtkWidget *pstPopover;
  guint uWaveTimerId;
  guint uHideTimerId;
  uint8_t u8AudioLevel;
  uint8_t u8VoiceState;
  uint8_t bIsWayland;
  uint8_t bSuppressed;
  uint32_t u32WaveTick;
};

static void yw_tray_voice_ui_hide(dm_io yw_tray_voice_ui_t *pstUi);

static uint8_t yw_vui__detect_wayland(dm_in GtkWidget *pstWin)
{
  GdkDisplay *pstDisp = (NULL != pstWin) ? gtk_widget_get_display(pstWin) : gdk_display_get_default();
  const char *pcEnv = getenv("WAYLAND_DISPLAY");

#ifdef GDK_WINDOWING_WAYLAND
  if ((NULL != pstDisp) && GDK_IS_WAYLAND_DISPLAY(pstDisp))
  {
    return 1u;
  }
#endif
  (void)pstDisp;
  if ((NULL != pcEnv) && ('\0' != pcEnv[0]))
  {
    return 1u;
  }
  return 0u;
}

static void yw_vui__format_warn(dm_in int32_t i32Warn, dm_out char *pcOut, dm_in size_t uCap)
{
  if (YW_ERR_SECURE_FIELD == i32Warn)
  {
    (void)snprintf(pcOut, uCap, "密码框已拦截语音采集");
  }
  else if ((YW_ERR_MIC_PERM == i32Warn) || (YW_ERR_MIC_BUSY == i32Warn))
  {
    (void)snprintf(pcOut, uCap, "未检测到可用麦克风 (BLOCKED_HW)");
  }
  else if (YW_ERR_MODEL_MISSING == i32Warn)
  {
    (void)snprintf(pcOut, uCap, "尚未下载本地语音模型");
  }
  else
  {
    (void)snprintf(pcOut, uCap, "语音提示（错误码 %d）", (int)i32Warn);
  }
}

int yw_tray_voice_ui_should_drop_event(dm_in int iFsmAccepted,
                                       dm_in const yw_shell_p1_voice_ev_st *pstEv)
{
  if (NULL == pstEv)
  {
    return 1;
  }
  if ((0 == iFsmAccepted) && ('\0' == pstEv->acFinalText[0]) && (0u == pstEv->u32SegSeq))
  {
    return 1;
  }
  return 0;
}

void yw_tray_voice_ui_process_event(dm_io yw_linux_panel_model_st *pstPanel,
                                    dm_in const yw_shell_p1_voice_ev_st *pstEv,
                                    dm_in uint8_t bIsWayland, dm_in uint64_t u64NowMs,
                                    dm_out yw_tray_voice_decision_st *pstDecision)
{
  yw_shell_vbar_in_st stIn;
  char acWarn[192];

  if ((NULL == pstPanel) || (NULL == pstEv) || (NULL == pstDecision))
  {
    return;
  }
  memset(pstDecision, 0, sizeof(*pstDecision));
  memset(&stIn, 0, sizeof(stIn));
  acWarn[0] = '\0';
  yw_linux_panel_apply_voice(pstPanel, pstEv);

  if (0 != pstEv->i32WarnCode)
  {
    yw_linux_copy_card_hide(&pstPanel->stCopyCard);
    yw_vui__format_warn(pstEv->i32WarnCode, acWarn, sizeof(acWarn));
    stIn.u8VoiceState = pstEv->u8State;
    stIn.u8AudioLevel = pstEv->u8AudioLevel;
    stIn.pcWarnUtf8 = acWarn;
  }
  else if ('\0' != pstEv->acFinalText[0])
  {
    if (0u != pstEv->u64FocusedSessionID)
    {
      /* 有焦点路径由 ibus-engine-yiwei 直接原生落框；草稿已入环，终态直接隐窗零残留 */
      yw_linux_copy_card_hide(&pstPanel->stCopyCard);
      stIn.u8VoiceState = pstEv->u8State;
      stIn.u8AudioLevel = pstEv->u8AudioLevel;
      stIn.pcPreviewUtf8 = ('\0' != pstEv->acRawText[0]) ? pstEv->acRawText : NULL;
    }
    else
    {
      /* 无焦点路径：Wayland 绝不凭 gdk_clipboard_is_local 虚报已复制，强制进 PENDING_CLICK */
      uint8_t bX11Ok = (0u == bIsWayland) ? 1u : 0u;
      yw_linux_copy_card_on_unfocused(&pstPanel->stCopyCard, pstEv->acFinalText, bIsWayland,
                                      bX11Ok, u64NowMs);
      pstDecision->bNeedX11ImmediateCopy = bX11Ok;
      stIn.u8VoiceState = (uint8)YW_SHELL_VST_IDLE;
      stIn.bHasCopyCard = (YW_LNX_CARD_HIDDEN != pstPanel->stCopyCard.eState) ? 1u : 0u;
      stIn.bCopyVerified = pstPanel->stCopyCard.bClipVerified;
      stIn.pcCopyUtf8 = pstPanel->stCopyCard.acFullText;
    }
  }
  else
  {
    if (YW_LNX_VST_REC == pstEv->u8State)
    {
      yw_linux_copy_card_hide(&pstPanel->stCopyCard);
    }
    stIn.u8VoiceState = pstEv->u8State;
    stIn.u8AudioLevel = pstEv->u8AudioLevel;
    stIn.pcPreviewUtf8 = ('\0' != pstEv->acRawText[0]) ? pstEv->acRawText : NULL;
    if ((YW_LNX_VST_IDLE == stIn.u8VoiceState) &&
        (YW_LNX_CARD_HIDDEN != pstPanel->stCopyCard.eState))
    {
      stIn.bHasCopyCard = 1u;
      stIn.bCopyVerified = pstPanel->stCopyCard.bClipVerified;
      stIn.pcCopyUtf8 = pstPanel->stCopyCard.acFullText;
    }
  }

  yw_shell_vbar_resolve(&stIn, &pstDecision->stVm);
  pstDecision->bShowWindow = pstDecision->stVm.bVisible;
  pstDecision->bHideWindow = (0u == pstDecision->stVm.bVisible) ? 1u : 0u;
  pstDecision->bShowPill = pstDecision->stVm.bShowPill;
  pstDecision->bShowBubble = pstDecision->stVm.bShowBubble;
  pstDecision->bWaveTimerActive = pstDecision->stVm.bWaveActive;
  pstDecision->bShowCopyCard = pstDecision->stVm.bCopyCard;
  pstDecision->bStartHideTimer = pstDecision->stVm.bAutoHide;
  (void)snprintf(pstDecision->acBubblePrimary, sizeof(pstDecision->acBubblePrimary), "%s",
                 pstDecision->stVm.acBubbleText);
  (void)snprintf(pstDecision->acBubbleHint, sizeof(pstDecision->acBubbleHint), "%s",
                 pstDecision->stVm.acActionLabel);
}

static void yw_vui__stop_wave_timer(dm_io yw_tray_voice_ui_t *pstUi)
{
  if ((NULL != pstUi) && (0u != pstUi->uWaveTimerId))
  {
    (void)g_source_remove(pstUi->uWaveTimerId);
    pstUi->uWaveTimerId = 0u;
  }
}

static void yw_vui__stop_hide_timer(dm_io yw_tray_voice_ui_t *pstUi)
{
  if ((NULL != pstUi) && (0u != pstUi->uHideTimerId))
  {
    (void)g_source_remove(pstUi->uHideTimerId);
    pstUi->uHideTimerId = 0u;
  }
}

static gboolean yw_vui__on_wave_tick(dm_io gpointer pvData)
{
  yw_tray_voice_ui_t *pstUi = (yw_tray_voice_ui_t *)pvData;
  if ((NULL == pstUi) || (YW_LNX_VST_REC != pstUi->u8VoiceState))
  {
    if (NULL != pstUi)
    {
      pstUi->uWaveTimerId = 0u;
    }
    return G_SOURCE_REMOVE;
  }
  pstUi->u32WaveTick++;
  if (NULL != pstUi->pstPillArea)
  {
    gtk_widget_queue_draw(pstUi->pstPillArea);
  }
  return G_SOURCE_CONTINUE;
}

static gboolean yw_vui__on_hide_timeout(dm_io gpointer pvData)
{
  yw_tray_voice_ui_t *pstUi = (yw_tray_voice_ui_t *)pvData;
  if (NULL == pstUi)
  {
    return G_SOURCE_REMOVE;
  }
  pstUi->uHideTimerId = 0u;
  if ((NULL != pstUi->pstPanel) && (YW_LNX_CARD_COPIED_2500MS == pstUi->pstPanel->stCopyCard.eState))
  {
    (void)yw_linux_copy_card_tick(&pstUi->pstPanel->stCopyCard, yw_linux_mono_ms());
  }
  if (YW_LNX_VST_IDLE == pstUi->u8VoiceState)
  {
    yw_tray_voice_ui_hide(pstUi);
    if (NULL != pstUi->stCbs.pfOnStateUpdated)
    {
      pstUi->stCbs.pfOnStateUpdated(pstUi->stCbs.pvUser);
    }
  }
  return G_SOURCE_REMOVE;
}

static void yw_vui__arm_hide_timer(dm_io yw_tray_voice_ui_t *pstUi, dm_in guint uMs)
{
  yw_vui__stop_hide_timer(pstUi);
  pstUi->uHideTimerId = g_timeout_add(uMs, yw_vui__on_hide_timeout, pstUi);
}

static void yw_vui__draw_pill(dm_io GtkDrawingArea *pstArea, dm_io cairo_t *pstCr, dm_in int iW,
                              dm_in int iH, dm_io gpointer pvData)
{
  yw_tray_voice_ui_t *pstUi = (yw_tray_voice_ui_t *)pvData;
  double dR = (double)iH * 0.5;
  double dW = (double)iW;
  double dH = (double)iH;
  double dLevel = 0.25;
  double dGoldR = (double)YW_SHELL_HEX_R(YW_SHELL_COLOR_REED_GOLD_HEX) / 255.0;
  double dGoldG = (double)YW_SHELL_HEX_G(YW_SHELL_COLOR_REED_GOLD_HEX) / 255.0;
  double dGoldB = (double)YW_SHELL_HEX_B(YW_SHELL_COLOR_REED_GOLD_HEX) / 255.0;
  int iB = 0;

  if (NULL != pstUi)
  {
    uint8_t u8Clamped = (pstUi->u8AudioLevel > 100u) ? 100u : pstUi->u8AudioLevel;
    dLevel = 0.22 + ((double)u8Clamped / 100.0) * 0.78;
  }

  /* 墨黑 #1A1A1A 圆角药丸背景 */
  cairo_new_sub_path(pstCr);
  cairo_arc(pstCr, dW - dR, dR, dR, -G_PI_2, G_PI_2);
  cairo_arc(pstCr, dR, dR, dR, G_PI_2, 3.0 * G_PI_2);
  cairo_close_path(pstCr);
  cairo_set_source_rgba(pstCr, 0.102, 0.102, 0.102, 0.94);
  cairo_fill(pstCr);

  /* 1px 暗墨描边：REC 苇金 #F2B705@0.55，ASR 白边 #FFFFFF@0.16（对齐扩展与 Win/macOS） */
  {
    double dInR = (dH - 1.0) * 0.5;
    cairo_new_sub_path(pstCr);
    cairo_arc(pstCr, dW - 0.5 - dInR, 0.5 + dInR, dInR, -G_PI_2, G_PI_2);
    cairo_arc(pstCr, 0.5 + dInR, 0.5 + dInR, dInR, G_PI_2, 3.0 * G_PI_2);
    cairo_close_path(pstCr);
    if ((NULL != pstUi) && (YW_LNX_VST_ASR == pstUi->u8VoiceState))
    {
      cairo_set_source_rgba(pstCr, 1.0, 1.0, 1.0, 0.16);
    }
    else
    {
      cairo_set_source_rgba(pstCr, dGoldR, dGoldG, dGoldB, 0.55);
    }
    cairo_set_line_width(pstCr, 1.0);
    cairo_stroke(pstCr);
  }

  /* ASR 态：居中 6x6 苇金点 + 「转写中…」 */
  if ((NULL != pstUi) && (YW_LNX_VST_ASR == pstUi->u8VoiceState))
  {
    const char *pcText =
        ('\0' != pstUi->stLastVm.acPillText[0]) ? pstUi->stLastVm.acPillText : "转写中…";
    PangoLayout *pstLay = gtk_widget_create_pango_layout(GTK_WIDGET(pstArea), pcText);
    int iTw = 0;
    int iTh = 0;
    double dStartX = 0.0;

    if (NULL != pstLay)
    {
      PangoFontDescription *pstDesc = pango_font_description_from_string("Sans 10");
      if (NULL != pstDesc)
      {
        pango_layout_set_font_description(pstLay, pstDesc);
        pango_font_description_free(pstDesc);
      }
      pango_layout_get_pixel_size(pstLay, &iTw, &iTh);
    }
    dStartX = (dW - (6.0 + 6.0 + (double)iTw)) * 0.5;
    if (dStartX < 10.0)
    {
      dStartX = 10.0;
    }
    cairo_set_source_rgb(pstCr, dGoldR, dGoldG, dGoldB);
    cairo_arc(pstCr, dStartX + 3.0, dH * 0.5, 3.0, 0.0, 2.0 * G_PI);
    cairo_fill(pstCr);
    if (NULL != pstLay)
    {
      cairo_set_source_rgb(pstCr, 0.96, 0.96, 0.95);
      cairo_move_to(pstCr, dStartX + 12.0, (dH - (double)iTh) * 0.5);
      pango_cairo_show_layout(pstCr, pstLay);
      g_object_unref(pstLay);
    }
    return;
  }

  /* REC 态：8 柱对称苇金 #F2B705 波柱（0..100 归一化） */
  cairo_set_source_rgb(pstCr, dGoldR, dGoldG, dGoldB);
  for (iB = 0; iB < (int)YW_SHELL_VBAR_WAVE_BARS; iB++)
  {
    int iSide = (iB < 4) ? -1 : 1;
    int iDist = (iB < 4) ? (4 - iB) : (iB - 3);
    double dX = (dW * 0.5) + (double)iSide * (10.0 + (double)iDist * 7.5);
    double dPhase = (NULL != pstUi) ? ((double)pstUi->u32WaveTick * 0.35 + (double)iDist * 0.9) : 0.0;
    double dWave = ((NULL != pstUi) && (YW_LNX_VST_REC == pstUi->u8VoiceState))
                       ? (0.45 + 0.55 * fabs(sin(dPhase)))
                       : 0.25;
    double dBarH = 5.0 + 18.0 * dLevel * dWave * (1.12 - (double)iDist * 0.14);
    double dY = (dH - dBarH) * 0.5;
    cairo_rectangle(pstCr, dX - 1.5, dY, 3.0, dBarH);
    cairo_fill(pstCr);
  }

  /* 居中纯白线性麦克风图标 */
  cairo_set_source_rgb(pstCr, 1.0, 1.0, 1.0);
  cairo_set_line_width(pstCr, 1.5);
  cairo_arc(pstCr, dW * 0.5, dH * 0.5 - 3.5, 2.6, G_PI, 0.0);
  cairo_line_to(pstCr, dW * 0.5 + 2.6, dH * 0.5 + 1.0);
  cairo_arc(pstCr, dW * 0.5, dH * 0.5 + 1.0, 2.6, 0.0, G_PI);
  cairo_close_path(pstCr);
  cairo_stroke(pstCr);

  cairo_arc(pstCr, dW * 0.5, dH * 0.5 + 1.0, 5.2, 0.15, G_PI - 0.15);
  cairo_stroke(pstCr);
  cairo_move_to(pstCr, dW * 0.5, dH * 0.5 + 6.2);
  cairo_line_to(pstCr, dW * 0.5, dH * 0.5 + 9.2);
  cairo_stroke(pstCr);
}

static void yw_vui__on_card_click(dm_io GtkGestureClick *pstGest, dm_in gint iNPress,
                                  dm_in gdouble dX, dm_in gdouble dY, dm_io gpointer pvData)
{
  yw_tray_voice_ui_t *pstUi = (yw_tray_voice_ui_t *)pvData;
  GdkDisplay *pstDisp = NULL;
  GdkClipboard *pstClip = NULL;

  (void)pstGest;
  (void)iNPress;
  (void)dX;
  (void)dY;
  if ((NULL == pstUi) || (NULL == pstUi->pstPanel) ||
      (YW_LNX_CARD_HIDDEN == pstUi->pstPanel->stCopyCard.eState) ||
      ('\0' == pstUi->pstPanel->stCopyCard.acFullText[0]))
  {
    return;
  }
  /* 用户点按卡片时 GTK4 持有有效 Wayland pointer serial，此时写入剪贴板 100% 诚实生效 */
  pstDisp = gtk_widget_get_display(pstUi->pstWin);
  pstClip = (NULL != pstDisp) ? gdk_display_get_clipboard(pstDisp) : NULL;
  if (NULL != pstClip)
  {
    gdk_clipboard_set_text(pstClip, pstUi->pstPanel->stCopyCard.acFullText);
    yw_tray_voice_ui_mark_copied(pstUi);
  }
}

static void yw_vui__on_ctx_lang_auto(dm_io GtkButton *pstBtn, dm_io gpointer pvData)
{
  yw_tray_voice_ui_t *pstUi = (yw_tray_voice_ui_t *)pvData;
  (void)pstBtn;
  if (NULL != pstUi)
  {
    gtk_popover_popdown(GTK_POPOVER(pstUi->pstPopover));
    if (NULL != pstUi->stCbs.pfOnSetVoiceLang)
    {
      pstUi->stCbs.pfOnSetVoiceLang(pstUi->stCbs.pvUser, 0u);
    }
  }
}

static void yw_vui__on_ctx_lang_zh(dm_io GtkButton *pstBtn, dm_io gpointer pvData)
{
  yw_tray_voice_ui_t *pstUi = (yw_tray_voice_ui_t *)pvData;
  (void)pstBtn;
  if (NULL != pstUi)
  {
    gtk_popover_popdown(GTK_POPOVER(pstUi->pstPopover));
    if (NULL != pstUi->stCbs.pfOnSetVoiceLang)
    {
      pstUi->stCbs.pfOnSetVoiceLang(pstUi->stCbs.pvUser, 1u);
    }
  }
}

static void yw_vui__on_ctx_lang_en(dm_io GtkButton *pstBtn, dm_io gpointer pvData)
{
  yw_tray_voice_ui_t *pstUi = (yw_tray_voice_ui_t *)pvData;
  (void)pstBtn;
  if (NULL != pstUi)
  {
    gtk_popover_popdown(GTK_POPOVER(pstUi->pstPopover));
    if (NULL != pstUi->stCbs.pfOnSetVoiceLang)
    {
      pstUi->stCbs.pfOnSetVoiceLang(pstUi->stCbs.pvUser, 2u);
    }
  }
}

static void yw_vui__on_ctx_cancel(dm_io GtkButton *pstBtn, dm_io gpointer pvData)
{
  yw_tray_voice_ui_t *pstUi = (yw_tray_voice_ui_t *)pvData;
  (void)pstBtn;
  if (NULL != pstUi)
  {
    gtk_popover_popdown(GTK_POPOVER(pstUi->pstPopover));
    if (NULL != pstUi->stCbs.pfOnCancelVoice)
    {
      pstUi->stCbs.pfOnCancelVoice(pstUi->stCbs.pvUser);
    }
    yw_tray_voice_ui_hide(pstUi);
  }
}

static void yw_vui__on_ctx_close(dm_io GtkButton *pstBtn, dm_io gpointer pvData)
{
  yw_tray_voice_ui_t *pstUi = (yw_tray_voice_ui_t *)pvData;
  (void)pstBtn;
  if (NULL != pstUi)
  {
    gtk_popover_popdown(GTK_POPOVER(pstUi->pstPopover));
    yw_tray_voice_ui_hide(pstUi);
  }
}

static void yw_vui__on_right_click(dm_io GtkGestureClick *pstGest, dm_in gint iNPress,
                                   dm_in gdouble dX, dm_in gdouble dY, dm_io gpointer pvData)
{
  yw_tray_voice_ui_t *pstUi = (yw_tray_voice_ui_t *)pvData;
  (void)pstGest;
  (void)iNPress;
  (void)dX;
  (void)dY;
  if ((NULL != pstUi) && (NULL != pstUi->pstPopover))
  {
    gtk_popover_popup(GTK_POPOVER(pstUi->pstPopover));
  }
}

yw_tray_voice_ui_t *yw_tray_voice_ui_create(dm_io GtkApplication *pstApp,
                                            dm_io yw_linux_panel_model_st *pstPanel,
                                            dm_in const yw_tray_voice_ui_cbs_st *pstCbs)
{
  yw_tray_voice_ui_t *pstUi = NULL;
  GtkWidget *pstRoot = NULL;
  GtkWidget *pstPopBox = NULL;
  GtkGesture *pstLeftClick = NULL;
  GtkGesture *pstRightClick = NULL;

  pstUi = (yw_tray_voice_ui_t *)calloc(1u, sizeof(*pstUi));
  if (NULL == pstUi)
  {
    return NULL;
  }
  pstUi->pstPanel = pstPanel;
  if (NULL != pstCbs)
  {
    pstUi->stCbs = *pstCbs;
  }

  pstUi->pstWin = gtk_application_window_new(pstApp);
  gtk_window_set_title(GTK_WINDOW(pstUi->pstWin), "一苇语音");
  gtk_window_set_decorated(GTK_WINDOW(pstUi->pstWin), FALSE);
  gtk_window_set_resizable(GTK_WINDOW(pstUi->pstWin), FALSE);
  gtk_widget_set_focusable(pstUi->pstWin, FALSE);
  gtk_widget_set_can_focus(pstUi->pstWin, FALSE);
  gtk_widget_add_css_class(pstUi->pstWin, "yw-voice-win");
  pstUi->bIsWayland = yw_vui__detect_wayland(pstUi->pstWin);

  pstRoot = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_set_margin_top(pstRoot, 6);
  gtk_widget_set_margin_bottom(pstRoot, 6);
  gtk_widget_set_margin_start(pstRoot, 8);
  gtk_widget_set_margin_end(pstRoot, 8);
  gtk_window_set_child(GTK_WINDOW(pstUi->pstWin), pstRoot);

  pstUi->pstBubbleBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
  gtk_widget_add_css_class(pstUi->pstBubbleBox, "yw-voice-card");
  pstUi->pstPrimaryLbl = gtk_label_new("");
  gtk_label_set_xalign(GTK_LABEL(pstUi->pstPrimaryLbl), 0.0f);
  gtk_label_set_max_width_chars(GTK_LABEL(pstUi->pstPrimaryLbl), 24);
  gtk_label_set_ellipsize(GTK_LABEL(pstUi->pstPrimaryLbl), PANGO_ELLIPSIZE_START);
  gtk_widget_add_css_class(pstUi->pstPrimaryLbl, "yw-voice-text");

  pstUi->pstHintLbl = gtk_label_new("");
  gtk_label_set_xalign(GTK_LABEL(pstUi->pstHintLbl), 0.0f);
  gtk_widget_add_css_class(pstUi->pstHintLbl, "yw-voice-hint");
  gtk_box_append(GTK_BOX(pstUi->pstBubbleBox), pstUi->pstPrimaryLbl);
  gtk_box_append(GTK_BOX(pstUi->pstBubbleBox), pstUi->pstHintLbl);
  gtk_box_append(GTK_BOX(pstRoot), pstUi->pstBubbleBox);

  pstUi->pstPillArea = gtk_drawing_area_new();
  gtk_widget_set_size_request(pstUi->pstPillArea, YW_VOICE_PILL_W, YW_VOICE_PILL_H);
  gtk_widget_set_halign(pstUi->pstPillArea, GTK_ALIGN_CENTER);
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(pstUi->pstPillArea), yw_vui__draw_pill, pstUi,
                                 NULL);
  gtk_box_append(GTK_BOX(pstRoot), pstUi->pstPillArea);

  pstLeftClick = gtk_gesture_click_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(pstLeftClick), 1u);
  (void)g_signal_connect(pstLeftClick, "pressed", G_CALLBACK(yw_vui__on_card_click), pstUi);
  gtk_widget_add_controller(pstUi->pstBubbleBox, GTK_EVENT_CONTROLLER(pstLeftClick));

  pstRightClick = gtk_gesture_click_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(pstRightClick), 3u);
  (void)g_signal_connect(pstRightClick, "pressed", G_CALLBACK(yw_vui__on_right_click), pstUi);
  gtk_widget_add_controller(pstRoot, GTK_EVENT_CONTROLLER(pstRightClick));

  pstUi->pstPopover = gtk_popover_new();
  gtk_widget_set_parent(pstUi->pstPopover, pstRoot);
  pstPopBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
  gtk_popover_set_child(GTK_POPOVER(pstUi->pstPopover), pstPopBox);
  {
    GtkWidget *pstBAuto = gtk_button_new_with_label("语种：自动");
    GtkWidget *pstBZh = gtk_button_new_with_label("语种：中文");
    GtkWidget *pstBEn = gtk_button_new_with_label("语种：英文");
    GtkWidget *pstBCancel = gtk_button_new_with_label("取消本次录音");
    GtkWidget *pstBClose = gtk_button_new_with_label("关闭提示窗");
    (void)g_signal_connect(pstBAuto, "clicked", G_CALLBACK(yw_vui__on_ctx_lang_auto), pstUi);
    (void)g_signal_connect(pstBZh, "clicked", G_CALLBACK(yw_vui__on_ctx_lang_zh), pstUi);
    (void)g_signal_connect(pstBEn, "clicked", G_CALLBACK(yw_vui__on_ctx_lang_en), pstUi);
    (void)g_signal_connect(pstBCancel, "clicked", G_CALLBACK(yw_vui__on_ctx_cancel), pstUi);
    (void)g_signal_connect(pstBClose, "clicked", G_CALLBACK(yw_vui__on_ctx_close), pstUi);
    gtk_box_append(GTK_BOX(pstPopBox), pstBAuto);
    gtk_box_append(GTK_BOX(pstPopBox), pstBZh);
    gtk_box_append(GTK_BOX(pstPopBox), pstBEn);
    gtk_box_append(GTK_BOX(pstPopBox), pstBCancel);
    gtk_box_append(GTK_BOX(pstPopBox), pstBClose);
  }
  return pstUi;
}

void yw_tray_voice_ui_destroy(dm_io yw_tray_voice_ui_t *pstUi)
{
  if (NULL == pstUi)
  {
    return;
  }
  yw_vui__stop_wave_timer(pstUi);
  yw_vui__stop_hide_timer(pstUi);
  if (NULL != pstUi->pstPopover)
  {
    gtk_widget_unparent(pstUi->pstPopover);
    pstUi->pstPopover = NULL;
  }
  if (NULL != pstUi->pstWin)
  {
    gtk_window_destroy(GTK_WINDOW(pstUi->pstWin));
    pstUi->pstWin = NULL;
  }
  free(pstUi);
}

static void yw_vui__apply_vm_widgets(dm_io yw_tray_voice_ui_t *pstUi)
{
  if ((NULL == pstUi) || (NULL == pstUi->pstWin))
  {
    return;
  }
  if ((0u != pstUi->bSuppressed) || (0u == pstUi->stLastVm.bVisible))
  {
    yw_vui__stop_wave_timer(pstUi);
    gtk_widget_set_visible(pstUi->pstWin, FALSE);
    return;
  }
  if (0u != pstUi->stLastVm.bWaveActive)
  {
    if (0u == pstUi->uWaveTimerId)
    {
      pstUi->uWaveTimerId = g_timeout_add(YW_VOICE_WAVE_MS, yw_vui__on_wave_tick, pstUi);
    }
  }
  else
  {
    yw_vui__stop_wave_timer(pstUi);
  }
  gtk_label_set_text(GTK_LABEL(pstUi->pstPrimaryLbl), pstUi->stLastVm.acBubbleText);
  gtk_label_set_text(GTK_LABEL(pstUi->pstHintLbl), pstUi->stLastVm.acActionLabel);
  gtk_widget_set_visible(pstUi->pstHintLbl, '\0' != pstUi->stLastVm.acActionLabel[0]);
  gtk_widget_set_visible(pstUi->pstBubbleBox, 0u != pstUi->stLastVm.bShowBubble);
  gtk_widget_set_visible(pstUi->pstPillArea, 0u != pstUi->stLastVm.bShowPill);
  if (0u != pstUi->stLastVm.bShowPill)
  {
    gtk_widget_queue_draw(pstUi->pstPillArea);
  }
  gtk_widget_set_visible(pstUi->pstWin, TRUE);
}

void yw_tray_voice_ui_on_event(dm_io yw_tray_voice_ui_t *pstUi,
                               dm_in const yw_shell_p1_voice_ev_st *pstEv)
{
  yw_tray_voice_decision_st stDec;

  if ((NULL == pstUi) || (NULL == pstUi->pstPanel) || (NULL == pstEv))
  {
    return;
  }
  pstUi->u8AudioLevel = pstEv->u8AudioLevel;
  pstUi->u8VoiceState = pstEv->u8State;
  yw_tray_voice_ui_process_event(pstUi->pstPanel, pstEv, pstUi->bIsWayland, yw_linux_mono_ms(),
                                 &stDec);
  pstUi->stLastVm = stDec.stVm;

  if (0u != stDec.bNeedX11ImmediateCopy)
  {
    GdkDisplay *pstDisp = gtk_widget_get_display(pstUi->pstWin);
    GdkClipboard *pstClip = (NULL != pstDisp) ? gdk_display_get_clipboard(pstDisp) : NULL;
    if ((NULL != pstClip) && ('\0' != pstUi->pstPanel->stCopyCard.acFullText[0]))
    {
      gdk_clipboard_set_text(pstClip, pstUi->pstPanel->stCopyCard.acFullText);
    }
  }

  if (0u != stDec.bHideWindow)
  {
    yw_tray_voice_ui_hide(pstUi);
    return;
  }
  if (0u != stDec.bStartHideTimer)
  {
    guint uMs = (stDec.stVm.u32AutoHideMs > 0u) ? (guint)stDec.stVm.u32AutoHideMs
                                               : (guint)YW_VOICE_WARN_HIDE_MS;
    yw_vui__arm_hide_timer(pstUi, uMs);
  }
  else
  {
    yw_vui__stop_hide_timer(pstUi);
  }
  yw_vui__apply_vm_widgets(pstUi);
}

void yw_tray_voice_ui_on_empty_stop(dm_io yw_tray_voice_ui_t *pstUi)
{
  if (NULL == pstUi)
  {
    return;
  }
  pstUi->u8VoiceState = (uint8_t)YW_LNX_VST_IDLE;
  memset(&pstUi->stLastVm, 0, sizeof(pstUi->stLastVm));
  pstUi->stLastVm.eMode = YW_SHELL_VBAR_MODE_HIDDEN;
  yw_vui__stop_wave_timer(pstUi);
  yw_vui__stop_hide_timer(pstUi);
  if (NULL != pstUi->pstWin)
  {
    gtk_widget_set_visible(pstUi->pstWin, FALSE);
  }
}

void yw_tray_voice_ui_on_rec_start(dm_io yw_tray_voice_ui_t *pstUi)
{
  yw_shell_vbar_in_st stIn;

  if (NULL == pstUi)
  {
    return;
  }
  yw_vui__stop_hide_timer(pstUi);
  if (NULL != pstUi->pstPanel)
  {
    yw_linux_copy_card_hide(&pstUi->pstPanel->stCopyCard);
  }
  pstUi->u8VoiceState = (uint8_t)YW_LNX_VST_REC;
  pstUi->u8AudioLevel = 0u;
  memset(&stIn, 0, sizeof(stIn));
  stIn.u8VoiceState = (uint8)YW_SHELL_VST_REC;
  stIn.u8AudioLevel = 0u;
  yw_shell_vbar_resolve(&stIn, &pstUi->stLastVm);
  yw_vui__apply_vm_widgets(pstUi);
}

void yw_tray_voice_ui_show_copy_text(dm_io yw_tray_voice_ui_t *pstUi, dm_in const char *pcFullUtf8)
{
  yw_shell_vbar_in_st stIn;
  uint8_t bX11Ok = 0u;

  if ((NULL == pstUi) || (NULL == pstUi->pstPanel) || (NULL == pcFullUtf8) ||
      ('\0' == pcFullUtf8[0]))
  {
    return;
  }
  bX11Ok = (0u == pstUi->bIsWayland) ? 1u : 0u;
  if (0u != bX11Ok)
  {
    GdkDisplay *pstDisp = gtk_widget_get_display(pstUi->pstWin);
    GdkClipboard *pstClip = (NULL != pstDisp) ? gdk_display_get_clipboard(pstDisp) : NULL;
    if (NULL != pstClip)
    {
      gdk_clipboard_set_text(pstClip, pcFullUtf8);
    }
  }
  yw_linux_copy_card_on_unfocused(&pstUi->pstPanel->stCopyCard, pcFullUtf8, pstUi->bIsWayland,
                                  bX11Ok, yw_linux_mono_ms());
  memset(&stIn, 0, sizeof(stIn));
  stIn.u8VoiceState = (uint8)YW_SHELL_VST_IDLE;
  stIn.bHasCopyCard = 1u;
  stIn.bCopyVerified = pstUi->pstPanel->stCopyCard.bClipVerified;
  stIn.pcCopyUtf8 = pstUi->pstPanel->stCopyCard.acFullText;
  yw_shell_vbar_resolve(&stIn, &pstUi->stLastVm);
  if (0u != pstUi->stLastVm.bAutoHide)
  {
    yw_vui__arm_hide_timer(pstUi, (guint)YW_SHELL_VBAR_AUTO_HIDE_MS);
  }
  else
  {
    yw_vui__stop_hide_timer(pstUi);
  }
  yw_vui__apply_vm_widgets(pstUi);
  if (NULL != pstUi->stCbs.pfOnStateUpdated)
  {
    pstUi->stCbs.pfOnStateUpdated(pstUi->stCbs.pvUser);
  }
}

void yw_tray_voice_ui_set_suppressed(dm_io yw_tray_voice_ui_t *pstUi, dm_in uint8_t bSuppressed)
{
  if (NULL == pstUi)
  {
    return;
  }
  pstUi->bSuppressed = (0u != bSuppressed) ? 1u : 0u;
  yw_vui__apply_vm_widgets(pstUi);
}

void yw_tray_voice_ui_mark_copied(dm_io yw_tray_voice_ui_t *pstUi)
{
  yw_shell_vbar_in_st stIn;

  if ((NULL == pstUi) || (NULL == pstUi->pstPanel) ||
      (YW_LNX_CARD_HIDDEN == pstUi->pstPanel->stCopyCard.eState))
  {
    return;
  }
  yw_linux_copy_card_on_click(&pstUi->pstPanel->stCopyCard, 1u, yw_linux_mono_ms());
  memset(&stIn, 0, sizeof(stIn));
  stIn.u8VoiceState = (uint8)YW_SHELL_VST_IDLE;
  stIn.bHasCopyCard = 1u;
  stIn.bCopyVerified = 1u;
  stIn.pcCopyUtf8 = pstUi->pstPanel->stCopyCard.acFullText;
  yw_shell_vbar_resolve(&stIn, &pstUi->stLastVm);
  yw_vui__arm_hide_timer(pstUi, (guint)YW_SHELL_VBAR_AUTO_HIDE_MS);
  yw_vui__apply_vm_widgets(pstUi);
  if (NULL != pstUi->stCbs.pfOnStateUpdated)
  {
    pstUi->stCbs.pfOnStateUpdated(pstUi->stCbs.pvUser);
  }
}

void yw_tray_voice_ui_dismiss(dm_io yw_tray_voice_ui_t *pstUi)
{
  if (NULL == pstUi)
  {
    return;
  }
  pstUi->u8VoiceState = (uint8_t)YW_LNX_VST_IDLE;
  yw_tray_voice_ui_hide(pstUi);
  if (NULL != pstUi->stCbs.pfOnStateUpdated)
  {
    pstUi->stCbs.pfOnStateUpdated(pstUi->stCbs.pvUser);
  }
}

void yw_tray_voice_ui_get_vm(dm_in const yw_tray_voice_ui_t *pstUi,
                             dm_out yw_shell_vbar_vm_st *pstOut)
{
  if (NULL == pstOut)
  {
    return;
  }
  if (NULL == pstUi)
  {
    memset(pstOut, 0, sizeof(*pstOut));
    pstOut->eMode = YW_SHELL_VBAR_MODE_HIDDEN;
    return;
  }
  *pstOut = pstUi->stLastVm;
}

static void yw_tray_voice_ui_hide(dm_io yw_tray_voice_ui_t *pstUi)
{
  if (NULL == pstUi)
  {
    return;
  }
  memset(&pstUi->stLastVm, 0, sizeof(pstUi->stLastVm));
  pstUi->stLastVm.eMode = YW_SHELL_VBAR_MODE_HIDDEN;
  yw_vui__stop_wave_timer(pstUi);
  yw_vui__stop_hide_timer(pstUi);
  if (NULL != pstUi->pstPanel)
  {
    yw_linux_copy_card_hide(&pstUi->pstPanel->stCopyCard);
  }
  if (NULL != pstUi->pstWin)
  {
    gtk_widget_set_visible(pstUi->pstWin, FALSE);
  }
}
