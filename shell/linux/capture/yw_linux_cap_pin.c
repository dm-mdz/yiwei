/**
 ******************************************************************************
 * @file    yw_linux_cap_pin.c
 * @brief   Linux GTK4 无边框贴图浮窗（12 张上限、60s 热池联动、滚轮缩放、拖拽与右键菜单）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#define DM_LOG_MOD "yiwei.cap.lnx.pin"
#include "yw_linux_cap_int.h"

#include <dm/log.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define YW__PIN_TOAST_MS 1100u

struct yw_lnx_pin_wnd
{
  yw_lnx_cap_plat_st *pstPlat;
  GtkWindow *pstWin;
  GtkWidget *pstArea;
  GtkWidget *pstPop;
  yw_lnx_img_st stImg;
  cairo_surface_t *pstSurf;
  double dZoom;
  guint uToastSrc;
  char acToast[48];
  bool_t bReleased;
};

static gboolean yw__pin_on_toast_timer(gpointer pvUser)
{
  yw_lnx_pin_wnd_st *pstPin = (yw_lnx_pin_wnd_st *)pvUser;
  if (NULL != pstPin)
  {
    pstPin->uToastSrc = 0u;
    pstPin->acToast[0] = '\0';
    if (NULL != pstPin->pstArea)
    {
      gtk_widget_queue_draw(pstPin->pstArea);
    }
  }
  return G_SOURCE_REMOVE;
}

static void yw__pin_flash(yw_lnx_pin_wnd_st *pstPin, const char *pcMsg)
{
  if ((NULL == pstPin) || (NULL == pcMsg))
  {
    return;
  }
  if (0u != pstPin->uToastSrc)
  {
    g_source_remove(pstPin->uToastSrc);
    pstPin->uToastSrc = 0u;
  }
  (void)snprintf(pstPin->acToast, sizeof(pstPin->acToast), "%s", pcMsg);
  pstPin->uToastSrc = g_timeout_add(YW__PIN_TOAST_MS, yw__pin_on_toast_timer, pstPin);
  if (NULL != pstPin->pstArea)
  {
    gtk_widget_queue_draw(pstPin->pstArea);
  }
}

static void yw__pin_do_copy(yw_lnx_pin_wnd_st *pstPin)
{
  if ((NULL != pstPin) && (DM_SUCCESS == yw_lnx_clip_set_png(&pstPin->stImg)))
  {
    yw__pin_flash(pstPin, "已复制");
  }
}

static void yw__pin_do_save(yw_lnx_pin_wnd_st *pstPin)
{
  char acPath[YW_CAP_PATH_MAX];
  const char *pcDir = NULL;

  if (NULL == pstPin)
  {
    return;
  }
  acPath[0] = '\0';
  pcDir = (NULL != pstPin->pstPlat) ? pstPin->pstPlat->acSaveDir : NULL;
  (void)yw_lnx_clip_set_png(&pstPin->stImg);
  if (DM_SUCCESS == yw_lnx_png_save_file(&pstPin->stImg, pcDir, acPath, sizeof(acPath)))
  {
    yw__pin_flash(pstPin, "已保存");
  }
}

static void yw__pin_draw(GtkDrawingArea *pstArea, cairo_t *pstCr, int iW, int iH, gpointer pvUser)
{
  yw_lnx_pin_wnd_st *pstPin = (yw_lnx_pin_wnd_st *)pvUser;
  (void)pstArea;

  if ((NULL == pstPin) || (NULL == pstPin->pstSurf) || (iW <= 0) || (iH <= 0))
  {
    return;
  }
  cairo_save(pstCr);
  cairo_scale(pstCr, (double)iW / (double)pstPin->stImg.u32W,
              (double)iH / (double)pstPin->stImg.u32H);
  cairo_set_source_surface(pstCr, pstPin->pstSurf, 0.0, 0.0);
  cairo_pattern_set_filter(cairo_get_source(pstCr), CAIRO_FILTER_BILINEAR);
  cairo_paint(pstCr);
  cairo_restore(pstCr);

  /* 品牌苇金 #F2B705 1.5px 边框 */
  cairo_save(pstCr);
  cairo_set_source_rgb(pstCr, 0.949, 0.718, 0.020);
  cairo_set_line_width(pstCr, 1.5);
  cairo_rectangle(pstCr, 0.75, 0.75, (double)iW - 1.5, (double)iH - 1.5);
  cairo_stroke(pstCr);
  cairo_restore(pstCr);

  if ('\0' != pstPin->acToast[0])
  {
    cairo_text_extents_t stExt;
    double dPadX = 14.0;
    double dPadY = 8.0;
    double dBw = 0.0;
    double dBh = 0.0;
    double dBx = 0.0;
    double dBy = 0.0;

    cairo_save(pstCr);
    cairo_select_font_face(pstCr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(pstCr, 13.0);
    cairo_text_extents(pstCr, pstPin->acToast, &stExt);
    dBw = stExt.width + dPadX * 2.0;
    dBh = stExt.height + dPadY * 2.0;
    dBx = ((double)iW - dBw) * 0.5;
    dBy = ((double)iH - dBh) * 0.5;
    cairo_set_source_rgba(pstCr, 0.10, 0.10, 0.10, 0.86);
    cairo_rectangle(pstCr, dBx, dBy, dBw, dBh);
    cairo_fill(pstCr);
    cairo_set_source_rgb(pstCr, 1.0, 1.0, 1.0);
    cairo_move_to(pstCr, dBx + dPadX - stExt.x_bearing, dBy + dPadY - stExt.y_bearing);
    cairo_show_text(pstCr, pstPin->acToast);
    cairo_restore(pstCr);
  }
}

static gboolean yw__pin_on_scroll(GtkEventControllerScroll *pstCtrl, double dDx, double dDy,
                                  gpointer pvUser)
{
  yw_lnx_pin_wnd_st *pstPin = (yw_lnx_pin_wnd_st *)pvUser;
  double dNewZoom = 1.0;
  int iW = 0;
  int iH = 0;
  (void)pstCtrl;
  (void)dDx;

  if ((NULL == pstPin) || (NULL == pstPin->pstWin))
  {
    return FALSE;
  }
  dNewZoom = pstPin->dZoom * ((dDy < 0.0) ? 1.08 : 0.92);
  if (dNewZoom < 0.25)
  {
    dNewZoom = 0.25;
  }
  if (dNewZoom > 3.0)
  {
    dNewZoom = 3.0;
  }
  pstPin->dZoom = dNewZoom;
  iW = (int)llround((double)pstPin->stImg.u32W * dNewZoom);
  iH = (int)llround((double)pstPin->stImg.u32H * dNewZoom);
  if (iW < 48)
  {
    iW = 48;
  }
  if (iH < 48)
  {
    iH = 48;
  }
  gtk_window_set_default_size(pstPin->pstWin, iW, iH);
  gtk_widget_set_size_request(pstPin->pstArea, iW, iH);
  gtk_widget_queue_draw(pstPin->pstArea);
  return TRUE;
}

static void yw__pin_on_left_press(GtkGestureClick *pstGest, int iPress, double dX, double dY,
                                  gpointer pvUser)
{
  yw_lnx_pin_wnd_st *pstPin = (yw_lnx_pin_wnd_st *)pvUser;
  GdkSurface *pstSurf = NULL;
  GdkEvent *pstEv = NULL;
  GdkDevice *pstDev = NULL;
  guint32 u32Ts = GDK_CURRENT_TIME;

  if ((NULL == pstPin) || (NULL == pstPin->pstWin))
  {
    return;
  }
  if (iPress >= 2)
  {
    yw__pin_do_copy(pstPin);
    return;
  }
  pstSurf = gtk_native_get_surface(GTK_NATIVE(pstPin->pstWin));
  pstEv = gtk_gesture_get_last_event(GTK_GESTURE(pstGest),
                                     gtk_gesture_single_get_current_sequence(
                                         GTK_GESTURE_SINGLE(pstGest)));
  if (NULL != pstEv)
  {
    pstDev = gdk_event_get_device(pstEv);
    u32Ts = gdk_event_get_time(pstEv);
  }
  if ((NULL != pstSurf) && GDK_IS_TOPLEVEL(pstSurf) && (NULL != pstDev))
  {
    gdk_toplevel_begin_move(GDK_TOPLEVEL(pstSurf), pstDev, GDK_BUTTON_PRIMARY, dX, dY, u32Ts);
  }
}

static void yw__pin_on_right_click(GtkGestureClick *pstGest, int iPress, double dX, double dY,
                                   gpointer pvUser)
{
  yw_lnx_pin_wnd_st *pstPin = (yw_lnx_pin_wnd_st *)pvUser;
  GdkRectangle stRect;
  (void)pstGest;
  (void)iPress;

  if ((NULL == pstPin) || (NULL == pstPin->pstPop))
  {
    return;
  }
  stRect.x = (int)llround(dX);
  stRect.y = (int)llround(dY);
  stRect.width = 1;
  stRect.height = 1;
  gtk_popover_set_pointing_to(GTK_POPOVER(pstPin->pstPop), &stRect);
  gtk_popover_popup(GTK_POPOVER(pstPin->pstPop));
}

static gboolean yw__pin_on_key(GtkEventControllerKey *pstCtrl, guint uKeyval, guint uKeycode,
                               GdkModifierType eState, gpointer pvUser)
{
  yw_lnx_pin_wnd_st *pstPin = (yw_lnx_pin_wnd_st *)pvUser;
  (void)pstCtrl;
  (void)uKeycode;

  if ((NULL == pstPin) || (NULL == pstPin->pstWin))
  {
    return FALSE;
  }
  if (GDK_KEY_Escape == uKeyval)
  {
    gtk_window_destroy(pstPin->pstWin);
    return TRUE;
  }
  if (0u != (eState & GDK_CONTROL_MASK))
  {
    if ((GDK_KEY_w == uKeyval) || (GDK_KEY_W == uKeyval))
    {
      gtk_window_destroy(pstPin->pstWin);
      return TRUE;
    }
    if ((GDK_KEY_c == uKeyval) || (GDK_KEY_C == uKeyval))
    {
      yw__pin_do_copy(pstPin);
      return TRUE;
    }
    if ((GDK_KEY_s == uKeyval) || (GDK_KEY_S == uKeyval))
    {
      yw__pin_do_save(pstPin);
      return TRUE;
    }
  }
  return FALSE;
}

static void yw__pin_act_copy(GSimpleAction *pstAct, GVariant *pstParam, gpointer pvUser)
{
  (void)pstAct;
  (void)pstParam;
  yw__pin_do_copy((yw_lnx_pin_wnd_st *)pvUser);
}

static void yw__pin_act_save(GSimpleAction *pstAct, GVariant *pstParam, gpointer pvUser)
{
  (void)pstAct;
  (void)pstParam;
  yw__pin_do_save((yw_lnx_pin_wnd_st *)pvUser);
}

static void yw__pin_act_close(GSimpleAction *pstAct, GVariant *pstParam, gpointer pvUser)
{
  yw_lnx_pin_wnd_st *pstPin = (yw_lnx_pin_wnd_st *)pvUser;
  (void)pstAct;
  (void)pstParam;
  if ((NULL != pstPin) && (NULL != pstPin->pstWin))
  {
    gtk_window_destroy(pstPin->pstWin);
  }
}

static void yw__pin_on_destroy(GtkWidget *pstW, gpointer pvUser)
{
  yw_lnx_pin_wnd_st *pstPin = (yw_lnx_pin_wnd_st *)pvUser;
  uint32 u32I = 0u;
  uint16 u16Rem = 0u;
  (void)pstW;

  if (NULL == pstPin)
  {
    return;
  }
  if (0u != pstPin->uToastSrc)
  {
    g_source_remove(pstPin->uToastSrc);
    pstPin->uToastSrc = 0u;
  }
  if (NULL != pstPin->pstPop)
  {
    gtk_widget_unparent(pstPin->pstPop);
    pstPin->pstPop = NULL;
  }
  if (NULL != pstPin->pstPlat)
  {
    for (u32I = 0u; u32I < YW_CAP_PIN_LIMIT; u32I++)
    {
      if (pstPin->pstPlat->apstPins[u32I] == pstPin)
      {
        pstPin->pstPlat->apstPins[u32I] = NULL;
        break;
      }
    }
    if ((DM_FALSE == pstPin->bReleased) && (NULL != pstPin->pstPlat->pstCore))
    {
      pstPin->bReleased = DM_TRUE;
      (void)yw_cap_core_release_pin(pstPin->pstPlat->pstCore, &u16Rem);
    }
  }
  if (NULL != pstPin->pstSurf)
  {
    cairo_surface_destroy(pstPin->pstSurf);
    pstPin->pstSurf = NULL;
  }
  yw_lnx_img_free(&pstPin->stImg);
  dm_free_tag(pstPin);
}

int yw_lnx_pin_create(dm_io yw_lnx_cap_plat_st *pstPlat, dm_in const yw_lnx_img_st *pstImg)
{
  uint16 u16PinCnt = 0u;
  uint32 u32Slot = YW_CAP_PIN_LIMIT;
  uint32 u32I = 0u;
  yw_lnx_pin_wnd_st *pstPin = NULL;
  GtkWidget *pstWin = NULL;
  GtkWidget *pstArea = NULL;
  GtkEventController *pstScroll = NULL;
  GtkEventController *pstKey = NULL;
  GtkGesture *pstLeft = NULL;
  GtkGesture *pstRight = NULL;
  GSimpleActionGroup *pstGrp = NULL;
  GMenu *pstMenu = NULL;
  static const GActionEntry s_astActs[] = {
      {"copy", yw__pin_act_copy, NULL, NULL, NULL, {0}},
      {"save", yw__pin_act_save, NULL, NULL, NULL, {0}},
      {"close", yw__pin_act_close, NULL, NULL, NULL, {0}},
  };

  if ((NULL == pstPlat) || (NULL == pstPlat->pstCore) || (NULL == pstImg) ||
      (NULL == pstImg->pu8Rgba) || (DM_FALSE == pstPlat->bGtkReady))
  {
    return DM_INVALID;
  }
  if (DM_SUCCESS != yw_cap_core_try_acquire_pin(pstPlat->pstCore, &u16PinCnt))
  {
    return DM_RANGE;
  }
  for (u32I = 0u; u32I < YW_CAP_PIN_LIMIT; u32I++)
  {
    if (NULL == pstPlat->apstPins[u32I])
    {
      u32Slot = u32I;
      break;
    }
  }
  if (u32Slot >= YW_CAP_PIN_LIMIT)
  {
    (void)yw_cap_core_release_pin(pstPlat->pstCore, &u16PinCnt);
    return DM_RANGE;
  }
  pstPin = (yw_lnx_pin_wnd_st *)dm_calloc_tag(1u, sizeof(*pstPin), YW_MEM_TAG_CAP);
  if (NULL == pstPin)
  {
    (void)yw_cap_core_release_pin(pstPlat->pstCore, &u16PinCnt);
    return DM_ALLOC;
  }
  if (DM_SUCCESS != yw_lnx_img_clone(pstImg, &pstPin->stImg))
  {
    dm_free_tag(pstPin);
    (void)yw_cap_core_release_pin(pstPlat->pstCore, &u16PinCnt);
    return DM_ALLOC;
  }
  pstPin->pstSurf = yw_lnx_img_to_cairo(&pstPin->stImg);
  if (NULL == pstPin->pstSurf)
  {
    yw_lnx_img_free(&pstPin->stImg);
    dm_free_tag(pstPin);
    (void)yw_cap_core_release_pin(pstPlat->pstCore, &u16PinCnt);
    return DM_ALLOC;
  }

  pstPin->pstPlat = pstPlat;
  pstPin->dZoom = 1.0;

  pstWin = gtk_window_new();
  gtk_window_set_title(GTK_WINDOW(pstWin), "一苇贴图");
  gtk_window_set_decorated(GTK_WINDOW(pstWin), FALSE);
  gtk_window_set_resizable(GTK_WINDOW(pstWin), FALSE);
  gtk_window_set_default_size(GTK_WINDOW(pstWin), (int)pstImg->u32W, (int)pstImg->u32H);

  pstArea = gtk_drawing_area_new();
  gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(pstArea), (int)pstImg->u32W);
  gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(pstArea), (int)pstImg->u32H);
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(pstArea), yw__pin_draw, pstPin, NULL);
  gtk_window_set_child(GTK_WINDOW(pstWin), pstArea);

  pstGrp = g_simple_action_group_new();
  g_action_map_add_action_entries(G_ACTION_MAP(pstGrp), s_astActs, G_N_ELEMENTS(s_astActs),
                                  pstPin);
  gtk_widget_insert_action_group(pstWin, "pin", G_ACTION_GROUP(pstGrp));
  g_object_unref(pstGrp);

  pstMenu = g_menu_new();
  g_menu_append(pstMenu, "复制图片", "pin.copy");
  g_menu_append(pstMenu, "保存图片", "pin.save");
  g_menu_append(pstMenu, "关闭贴图", "pin.close");
  pstPin->pstPop = gtk_popover_menu_new_from_model(G_MENU_MODEL(pstMenu));
  g_object_unref(pstMenu);
  gtk_widget_set_parent(pstPin->pstPop, pstArea);
  gtk_popover_set_has_arrow(GTK_POPOVER(pstPin->pstPop), FALSE);

  pstScroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
  g_signal_connect(pstScroll, "scroll", G_CALLBACK(yw__pin_on_scroll), pstPin);
  gtk_widget_add_controller(pstArea, pstScroll);

  pstLeft = gtk_gesture_click_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(pstLeft), GDK_BUTTON_PRIMARY);
  g_signal_connect(pstLeft, "pressed", G_CALLBACK(yw__pin_on_left_press), pstPin);
  gtk_widget_add_controller(pstArea, GTK_EVENT_CONTROLLER(pstLeft));

  pstRight = gtk_gesture_click_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(pstRight), GDK_BUTTON_SECONDARY);
  g_signal_connect(pstRight, "pressed", G_CALLBACK(yw__pin_on_right_click), pstPin);
  gtk_widget_add_controller(pstArea, GTK_EVENT_CONTROLLER(pstRight));

  pstKey = gtk_event_controller_key_new();
  g_signal_connect(pstKey, "key-pressed", G_CALLBACK(yw__pin_on_key), pstPin);
  gtk_widget_add_controller(pstWin, pstKey);

  pstPin->pstWin = GTK_WINDOW(pstWin);
  pstPin->pstArea = pstArea;
  pstPlat->apstPins[u32Slot] = pstPin;
  g_signal_connect(pstWin, "destroy", G_CALLBACK(yw__pin_on_destroy), pstPin);

  gtk_window_present(GTK_WINDOW(pstWin));
  return DM_SUCCESS;
}

void yw_lnx_pin_close_all(dm_io yw_lnx_cap_plat_st *pstPlat)
{
  uint32 u32I = 0u;

  if (NULL == pstPlat)
  {
    return;
  }
  for (u32I = 0u; u32I < YW_CAP_PIN_LIMIT; u32I++)
  {
    yw_lnx_pin_wnd_st *pstPin = pstPlat->apstPins[u32I];
    if (NULL != pstPin)
    {
      pstPin->bReleased = DM_TRUE;
      if (NULL != pstPin->pstWin)
      {
        gtk_window_destroy(pstPin->pstWin);
      }
      pstPlat->apstPins[u32I] = NULL;
    }
  }
}
