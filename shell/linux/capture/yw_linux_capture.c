/**
 ******************************************************************************
 * @file    yw_linux_capture.c
 * @brief   Linux 截图平台适配器主入口（Wayland/GNOME 抓屏、Portal 降级与 GTK4 事件主循环）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#define DM_LOG_MOD "yiwei.cap.lnx.main"
#include "yw_linux_cap_int.h"

#include <dm/log.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define YW__PORTAL_TIMEOUT_MS 15000u

static const char g_acCapCss[] =
    ".yw-cap-card { background: #FFFFFF; color: #1A1A1A; border: 1.5px solid #F2B705; "
    "border-radius: 10px; }\n"
    ".yw-cap-title { color: #1A1A1A; font-weight: 700; font-size: 14px; }\n"
    ".yw-cap-sub { color: #666666; font-size: 12px; }\n"
    ".yw-cap-ocr-text { background: #FAF9F6; color: #1A1A1A; font-size: 13px; padding: 6px; }\n"
    ".yw-cap-btn-gold { background: #F2B705; color: #1A1A1A; font-weight: 700; "
    "border-radius: 6px; padding: 4px 10px; border: none; }\n"
    ".yw-cap-btn-plain { background: #F2F1ED; color: #1A1A1A; border-radius: 6px; "
    "padding: 4px 10px; border: 1px solid #DFDDD6; }\n"
    "entry.yw-cap-text-edit { background: rgba(255, 255, 255, 0.14); "
    "border: 1px dashed #F2B705; border-radius: 3px; box-shadow: none; outline: none; "
    "padding: 1px 4px; min-height: 0; min-width: 48px; }\n";

yw_lnx_plat_life_st *yw_lnx_life_ref(dm_io yw_lnx_plat_life_st *pstLife)
{
  if (NULL == pstLife)
  {
    return NULL;
  }
  dm_mutex_lock(&pstLife->stLock);
  pstLife->u32Ref++;
  dm_mutex_unlock(&pstLife->stLock);
  return pstLife;
}

void yw_lnx_life_unref(dm_io yw_lnx_plat_life_st *pstLife)
{
  bool_t bFree = DM_FALSE;

  if (NULL == pstLife)
  {
    return;
  }
  dm_mutex_lock(&pstLife->stLock);
  if (pstLife->u32Ref > 0u)
  {
    pstLife->u32Ref--;
  }
  bFree = (0u == pstLife->u32Ref) ? DM_TRUE : DM_FALSE;
  dm_mutex_unlock(&pstLife->stLock);
  if (DM_TRUE == bFree)
  {
    dm_mutex_destroy(&pstLife->stLock);
    dm_free_tag(pstLife);
  }
}

static void yw__life_destroy_notify(gpointer pvUser)
{
  yw_lnx_life_unref((yw_lnx_plat_life_st *)pvUser);
}

bool_t yw_lnx_life_post_idle(dm_io yw_lnx_plat_life_st *pstLife, dm_in GSourceFunc pfCb,
                             dm_io void *pvData, dm_in GDestroyNotify pfDestroy)
{
  GSource *pstSrc = NULL;

  if ((NULL == pstLife) || (NULL == pfCb))
  {
    return DM_FALSE;
  }
  dm_mutex_lock(&pstLife->stLock);
  if ((DM_TRUE == pstLife->bDead) || (NULL == pstLife->pstPlat) ||
      (NULL == pstLife->pstPlat->pstMainCtx))
  {
    dm_mutex_unlock(&pstLife->stLock);
    return DM_FALSE;
  }
  pstSrc = g_idle_source_new();
  g_source_set_callback(pstSrc, pfCb, pvData, pfDestroy);
  pstLife->pstPendingIdles = g_slist_prepend(pstLife->pstPendingIdles, pstSrc);
  (void)g_source_attach(pstSrc, pstLife->pstPlat->pstMainCtx);
  dm_mutex_unlock(&pstLife->stLock);
  return DM_TRUE;
}

bool_t yw_lnx_life_claim_idle(dm_io yw_lnx_plat_life_st *pstLife,
                              dm_out yw_lnx_cap_plat_st **ppstPlatOut)
{
  GSource *pstCur = NULL;
  GSource *pstOwned = NULL;
  bool_t bAlive = DM_FALSE;

  if (NULL != ppstPlatOut)
  {
    *ppstPlatOut = NULL;
  }
  if (NULL == pstLife)
  {
    return DM_FALSE;
  }
  pstCur = g_main_current_source();
  dm_mutex_lock(&pstLife->stLock);
  if (NULL != pstCur)
  {
    GSList *pstNode = g_slist_find(pstLife->pstPendingIdles, pstCur);
    if (NULL != pstNode)
    {
      pstOwned = (GSource *)pstNode->data;
      pstLife->pstPendingIdles = g_slist_delete_link(pstLife->pstPendingIdles, pstNode);
    }
  }
  if ((DM_FALSE == pstLife->bDead) && (NULL != pstLife->pstPlat))
  {
    bAlive = DM_TRUE;
    if (NULL != ppstPlatOut)
    {
      *ppstPlatOut = pstLife->pstPlat;
    }
  }
  dm_mutex_unlock(&pstLife->stLock);
  if (NULL != pstOwned)
  {
    g_source_unref(pstOwned);
  }
  return bAlive;
}

void yw_lnx_cap_ensure_css(dm_io yw_lnx_cap_plat_st *pstPlat)
{
  GdkDisplay *pstDpy = NULL;
  GtkCssProvider *pstProv = NULL;

  if ((NULL == pstPlat) || (DM_FALSE == pstPlat->bGtkReady) || (DM_TRUE == pstPlat->bCssLoaded))
  {
    return;
  }
  pstDpy = gdk_display_get_default();
  if (NULL == pstDpy)
  {
    return;
  }
  pstProv = gtk_css_provider_new();
#if GTK_CHECK_VERSION(4, 12, 0)
  gtk_css_provider_load_from_string(pstProv, g_acCapCss);
#else
  gtk_css_provider_load_from_data(pstProv, g_acCapCss, -1);
#endif
  gtk_style_context_add_provider_for_display(pstDpy, GTK_STYLE_PROVIDER(pstProv),
                                             GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_object_unref(pstProv);
  pstPlat->bCssLoaded = DM_TRUE;
}

void yw_lnx_cap_emit_ev(dm_io yw_lnx_cap_plat_st *pstPlat, dm_in uint8 u8Kind,
                        dm_in bool_t bSessionEnd, dm_in int32 i32Err, dm_in const char *pcPath)
{
  yw_cap_ui_ev_st stEv;

  if ((NULL == pstPlat) || (NULL == pstPlat->pstCore))
  {
    return;
  }
  memset(&stEv, 0, sizeof(stEv));
  stEv.u8Kind = u8Kind;
  stEv.u8SessionEnd = (DM_TRUE == bSessionEnd) ? 1u : 0u;
  stEv.i32Err = i32Err;
  if ((NULL != pcPath) && ('\0' != pcPath[0]))
  {
    (void)snprintf(stEv.acPath, sizeof(stEv.acPath), "%s", pcPath);
  }
  (void)yw_cap_core_push_ui_ev(pstPlat->pstCore, &stEv);
}

static int yw__make_tmp_png_dir(char *pcDirOut, size_t uDirCap, char *pcPngOut, size_t uPngCap)
{
  const char *pcRt = getenv("XDG_RUNTIME_DIR");
  const char *pcBase = ((NULL != pcRt) && ('\0' != pcRt[0])) ? pcRt : "/tmp";
  char acTmpl[YW_CAP_PATH_MAX];

  (void)snprintf(acTmpl, sizeof(acTmpl), "%s/yw_cap_XXXXXX", pcBase);
  if (NULL == mkdtemp(acTmpl))
  {
    return DM_IO;
  }
  (void)snprintf(pcDirOut, uDirCap, "%s", acTmpl);
  (void)snprintf(pcPngOut, uPngCap, "%s/shot.png", acTmpl);
  return DM_SUCCESS;
}

static int yw__grab_gnome_shell(const yw_lnx_rect_st *pstArea, yw_lnx_img_st *pstOut)
{
  GError *pstErr = NULL;
  GDBusConnection *pstBus = NULL;
  GVariant *pstRet = NULL;
  char acTmpDir[YW_CAP_PATH_MAX];
  char acTmp[YW_CAP_PATH_MAX + 16u];
  gboolean bOk = FALSE;
  const gchar *pcUsed = NULL;
  int iRc = DM_IO;

  if (DM_SUCCESS != yw__make_tmp_png_dir(acTmpDir, sizeof(acTmpDir), acTmp, sizeof(acTmp)))
  {
    return DM_IO;
  }
  pstBus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &pstErr);
  if (NULL == pstBus)
  {
    g_clear_error(&pstErr);
    (void)rmdir(acTmpDir);
    return DM_IO;
  }
  if (NULL == pstArea)
  {
    pstRet = g_dbus_connection_call_sync(
        pstBus, "org.gnome.Shell.Screenshot", "/org/gnome/Shell/Screenshot",
        "org.gnome.Shell.Screenshot", "Screenshot", g_variant_new("(bbs)", FALSE, FALSE, acTmp),
        G_VARIANT_TYPE("(bs)"), G_DBUS_CALL_FLAGS_NONE, 4000, NULL, &pstErr);
  }
  else
  {
    pstRet = g_dbus_connection_call_sync(
        pstBus, "org.gnome.Shell.Screenshot", "/org/gnome/Shell/Screenshot",
        "org.gnome.Shell.Screenshot", "ScreenshotArea",
        g_variant_new("(iiiibs)", (gint32)pstArea->i32X, (gint32)pstArea->i32Y,
                      (gint32)pstArea->i32W, (gint32)pstArea->i32H, FALSE, acTmp),
        G_VARIANT_TYPE("(bs)"), G_DBUS_CALL_FLAGS_NONE, 4000, NULL, &pstErr);
  }
  g_object_unref(pstBus);
  if (NULL == pstRet)
  {
    g_clear_error(&pstErr);
    (void)unlink(acTmp);
    (void)rmdir(acTmpDir);
    return DM_IO;
  }
  g_variant_get(pstRet, "(b&s)", &bOk, &pcUsed);
  if ((TRUE == bOk) && (NULL != pcUsed) && ('\0' != pcUsed[0]))
  {
    iRc = yw_lnx_png_load_file(pcUsed, pstOut);
    if (0 != strcmp(pcUsed, acTmp))
    {
      (void)unlink(pcUsed);
    }
  }
  g_variant_unref(pstRet);
  (void)unlink(acTmp);
  (void)rmdir(acTmpDir);
  return iRc;
}

typedef struct yw__portal_wait
{
  GMainLoop *pstLoop;
  bool_t bDone;
  guint32 u32Resp;
  char acUri[YW_CAP_PATH_MAX + 64u];
} yw__portal_wait_st;

static void yw__portal_on_response(GDBusConnection *pstConn, const gchar *pcSender,
                                   const gchar *pcObjPath, const gchar *pcIface,
                                   const gchar *pcSignal, GVariant *pstParams, gpointer pvUser)
{
  yw__portal_wait_st *pstW = (yw__portal_wait_st *)pvUser;
  guint32 u32Resp = 2u;
  GVariant *pstDict = NULL;
  const gchar *pcUri = NULL;
  (void)pstConn;
  (void)pcSender;
  (void)pcObjPath;
  (void)pcIface;
  (void)pcSignal;

  if ((NULL == pstW) || (NULL == pstParams))
  {
    return;
  }
  g_variant_get(pstParams, "(u@a{sv})", &u32Resp, &pstDict);
  pstW->u32Resp = u32Resp;
  if ((0u == u32Resp) && (NULL != pstDict))
  {
    if (TRUE == g_variant_lookup(pstDict, "uri", "&s", &pcUri) && (NULL != pcUri))
    {
      (void)snprintf(pstW->acUri, sizeof(pstW->acUri), "%s", pcUri);
    }
  }
  if (NULL != pstDict)
  {
    g_variant_unref(pstDict);
  }
  pstW->bDone = DM_TRUE;
  if (NULL != pstW->pstLoop)
  {
    g_main_loop_quit(pstW->pstLoop);
  }
}

static gboolean yw__portal_on_timeout(gpointer pvUser)
{
  yw__portal_wait_st *pstW = (yw__portal_wait_st *)pvUser;
  if ((NULL != pstW) && (NULL != pstW->pstLoop))
  {
    g_main_loop_quit(pstW->pstLoop);
  }
  return G_SOURCE_REMOVE;
}

static void yw__sanitize_dbus_sender(const char *pcUnique, char *pcOut, size_t uCap)
{
  size_t uI = 0u;
  size_t uOut = 0u;
  const char *pcSrc = ((NULL != pcUnique) && (':' == pcUnique[0])) ? (pcUnique + 1) : pcUnique;

  if ((NULL == pcSrc) || (NULL == pcOut) || (0u == uCap))
  {
    return;
  }
  for (uI = 0u; ('\0' != pcSrc[uI]) && ((uOut + 1u) < uCap); uI++)
  {
    if ('.' == pcSrc[uI])
    {
      pcOut[uOut++] = '_';
    }
    else
    {
      pcOut[uOut++] = pcSrc[uI];
    }
  }
  pcOut[uOut] = '\0';
}

static int yw__grab_portal_screenshot(yw_lnx_img_st *pstOut)
{
  static uint32 s_u32Seq = 0u;
  GError *pstErr = NULL;
  GDBusConnection *pstBus = NULL;
  GMainContext *pstCtx = NULL;
  GMainLoop *pstLoop = NULL;
  yw__portal_wait_st stWait;
  char acSender[128];
  char acToken[64];
  char acReqPath[256];
  guint uSubId = 0u;
  GSource *pstTimer = NULL;
  GVariantBuilder stOpts;
  GVariant *pstRet = NULL;
  gchar *pcLocalPath = NULL;
  int iRc = (int)YW_ERR_CAPTURE_NO_PERM;

  memset(&stWait, 0, sizeof(stWait));
  pstBus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &pstErr);
  if (NULL == pstBus)
  {
    g_clear_error(&pstErr);
    return (int)YW_ERR_CAPTURE_NO_PERM;
  }
  s_u32Seq++;
  yw__sanitize_dbus_sender(g_dbus_connection_get_unique_name(pstBus), acSender, sizeof(acSender));
  (void)snprintf(acToken, sizeof(acToken), "yiwei_cap_%u_%u", (unsigned int)getpid(),
                 (unsigned int)s_u32Seq);
  (void)snprintf(acReqPath, sizeof(acReqPath), "/org/freedesktop/portal/desktop/request/%s/%s",
                 acSender, acToken);

  pstCtx = g_main_context_new();
  pstLoop = g_main_loop_new(pstCtx, FALSE);
  g_main_context_push_thread_default(pstCtx);
  stWait.pstLoop = pstLoop;

  uSubId = g_dbus_connection_signal_subscribe(
      pstBus, "org.freedesktop.portal.Desktop", "org.freedesktop.portal.Request", "Response",
      acReqPath, NULL, G_DBUS_SIGNAL_FLAGS_NO_MATCH_RULE, yw__portal_on_response, &stWait, NULL);

  g_variant_builder_init(&stOpts, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add(&stOpts, "{sv}", "handle_token", g_variant_new_string(acToken));
  g_variant_builder_add(&stOpts, "{sv}", "modal", g_variant_new_boolean(FALSE));
  g_variant_builder_add(&stOpts, "{sv}", "interactive", g_variant_new_boolean(FALSE));

  pstRet = g_dbus_connection_call_sync(
      pstBus, "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
      "org.freedesktop.portal.Screenshot", "Screenshot", g_variant_new("(sa{sv})", "", &stOpts),
      G_VARIANT_TYPE("(o)"), G_DBUS_CALL_FLAGS_NONE, 4000, NULL, &pstErr);
  if (NULL != pstRet)
  {
    g_variant_unref(pstRet);
    pstTimer = g_timeout_source_new(YW__PORTAL_TIMEOUT_MS);
    g_source_set_callback(pstTimer, yw__portal_on_timeout, &stWait, NULL);
    g_source_attach(pstTimer, pstCtx);
    g_main_loop_run(pstLoop);
    g_source_destroy(pstTimer);
    g_source_unref(pstTimer);
  }
  else
  {
    g_clear_error(&pstErr);
  }

  g_dbus_connection_signal_unsubscribe(pstBus, uSubId);
  g_main_context_pop_thread_default(pstCtx);
  g_main_loop_unref(pstLoop);
  g_main_context_unref(pstCtx);
  g_object_unref(pstBus);

  if ((DM_TRUE == stWait.bDone) && (0u == stWait.u32Resp) && ('\0' != stWait.acUri[0]))
  {
    pcLocalPath = g_filename_from_uri(stWait.acUri, NULL, &pstErr);
    if (NULL != pcLocalPath)
    {
      iRc = yw_lnx_png_load_file(pcLocalPath, pstOut);
      (void)unlink(pcLocalPath);
      g_free(pcLocalPath);
    }
    else
    {
      g_clear_error(&pstErr);
    }
  }
  return iRc;
}

int yw_lnx_grab_screen(dm_out yw_lnx_img_st *pstOut)
{
  const char *pcTestPng = getenv("YW_CAP_TEST_IMAGE");
  int iRc = DM_SUCCESS;

  if (NULL == pstOut)
  {
    return DM_INVALID;
  }
  memset(pstOut, 0, sizeof(*pstOut));
  if ((NULL != pcTestPng) && ('\0' != pcTestPng[0]))
  {
    return yw_lnx_png_load_file(pcTestPng, pstOut);
  }
  iRc = yw__grab_gnome_shell(NULL, pstOut);
  if (DM_SUCCESS == iRc)
  {
    return DM_SUCCESS;
  }
  iRc = yw__grab_portal_screenshot(pstOut);
  return (DM_SUCCESS == iRc) ? DM_SUCCESS : (int)YW_ERR_CAPTURE_NO_PERM;
}

int yw_lnx_grab_area(dm_in const yw_lnx_rect_st *pstRect, dm_out yw_lnx_img_st *pstOut)
{
  const char *pcTestPng = getenv("YW_CAP_TEST_IMAGE");
  yw_lnx_img_st stFull;
  int iRc = DM_SUCCESS;

  if ((NULL == pstRect) || (NULL == pstOut) || (pstRect->i32W <= 0) || (pstRect->i32H <= 0))
  {
    return DM_INVALID;
  }
  memset(pstOut, 0, sizeof(*pstOut));
  if ((NULL != pcTestPng) && ('\0' != pcTestPng[0]))
  {
    memset(&stFull, 0, sizeof(stFull));
    iRc = yw_lnx_png_load_file(pcTestPng, &stFull);
    if (DM_SUCCESS != iRc)
    {
      return iRc;
    }
    iRc = yw_lnx_img_crop(&stFull, pstRect, pstOut);
    yw_lnx_img_free(&stFull);
    return iRc;
  }
  /* 长截屏连续采帧仅走直连无交互区域抓屏，绝不回退拉起交互式 Portal 截图弹窗 */
  iRc = yw__grab_gnome_shell(pstRect, pstOut);
  return (DM_SUCCESS == iRc) ? DM_SUCCESS : (int)YW_ERR_CAPTURE_NO_PERM;
}

static void yw__plat_exec_cmd(yw_lnx_cap_plat_st *pstPlat, const yw_cap_cmd_st *pstCmd)
{
  if ((NULL == pstPlat) || (NULL == pstCmd))
  {
    return;
  }
  if (YW_CAP_CMD_SHUTDOWN == pstCmd->eKind)
  {
    pstPlat->bQuitRequested = DM_TRUE;
    yw_lnx_overlay_close(pstPlat, DM_FALSE);
    yw_lnx_scroll_abort(pstPlat, DM_FALSE);
    yw_lnx_ocr_close_popup(pstPlat);
    yw_lnx_pin_close_all(pstPlat);
    if ((NULL != pstPlat->pstLoop) && g_main_loop_is_running(pstPlat->pstLoop))
    {
      g_main_loop_quit(pstPlat->pstLoop);
    }
    return;
  }
  if (YW_CAP_CMD_ABORT == pstCmd->eKind)
  {
    yw_lnx_overlay_close(pstPlat, DM_FALSE);
    yw_lnx_scroll_abort(pstPlat, DM_FALSE);
    yw_lnx_cap_emit_ev(pstPlat, 0u, DM_TRUE, 0, NULL);
    return;
  }
  if (YW_CAP_CMD_SET_OPT == pstCmd->eKind)
  {
    if ((YW_P2_OPT_CAP_DIR == pstCmd->u8OptKey) && ('\0' != pstCmd->acStr[0]))
    {
      (void)snprintf(pstPlat->acSaveDir, sizeof(pstPlat->acSaveDir), "%s", pstCmd->acStr);
    }
    return;
  }
  if (YW_CAP_CMD_TRIGGER == pstCmd->eKind)
  {
    yw_lnx_img_st stFrozen;
    int iRc = DM_SUCCESS;

    if ('\0' != pstCmd->acStr[0])
    {
      (void)snprintf(pstPlat->acSaveDir, sizeof(pstPlat->acSaveDir), "%s", pstCmd->acStr);
    }
    if (DM_FALSE == pstPlat->bGtkReady)
    {
      yw_lnx_cap_emit_ev(pstPlat, (uint8)YW_CAP_EV_PERM_MISSING, DM_TRUE,
                         (int32)YW_ERR_CAPTURE_NO_PERM, NULL);
      return;
    }
    memset(&stFrozen, 0, sizeof(stFrozen));
    iRc = yw_lnx_grab_screen(&stFrozen);
    if (DM_SUCCESS != iRc)
    {
      yw_lnx_cap_emit_ev(pstPlat, (uint8)YW_CAP_EV_PERM_MISSING, DM_TRUE,
                         (int32)YW_ERR_CAPTURE_NO_PERM, NULL);
      return;
    }
    iRc = yw_lnx_overlay_open(pstPlat, pstCmd->u8Mode, &stFrozen);
    yw_lnx_img_free(&stFrozen);
    if (DM_SUCCESS != iRc)
    {
      yw_lnx_cap_emit_ev(pstPlat, (uint8)YW_CAP_EV_PERM_MISSING, DM_TRUE,
                         (int32)YW_ERR_CAPTURE_NO_PERM, NULL);
    }
  }
}

static void yw__plat_drain_cmds_now(yw_lnx_cap_plat_st *pstPlat)
{
  if (NULL == pstPlat)
  {
    return;
  }
  for (;;)
  {
    yw_cap_cmd_st stCmd;
    bool_t bHas = DM_FALSE;

    g_mutex_lock(&pstPlat->stCmdLock);
    if ((DM_TRUE == pstPlat->bUiStarted) && (pstPlat->u32CmdTail != pstPlat->u32CmdHead))
    {
      stCmd = pstPlat->astCmdQ[pstPlat->u32CmdTail & (YW_LNX_CAP_CMD_Q_CAP - 1u)];
      pstPlat->u32CmdTail++;
      bHas = DM_TRUE;
    }
    g_mutex_unlock(&pstPlat->stCmdLock);
    if (DM_FALSE == bHas)
    {
      break;
    }
    yw__plat_exec_cmd(pstPlat, &stCmd);
  }
}

static gboolean yw__plat_drain_cmds(gpointer pvUser)
{
  yw_lnx_plat_life_st *pstLife = (yw_lnx_plat_life_st *)pvUser;
  yw_lnx_cap_plat_st *pstPlat = NULL;
  GSource *pstCur = NULL;
  GSource *pstOwned = NULL;

  if (NULL == pstLife)
  {
    return G_SOURCE_REMOVE;
  }
  pstCur = g_main_current_source();
  dm_mutex_lock(&pstLife->stLock);
  if ((NULL != pstLife->pstCmdIdle) && ((NULL == pstCur) || (pstLife->pstCmdIdle == pstCur)))
  {
    pstOwned = pstLife->pstCmdIdle;
    pstLife->pstCmdIdle = NULL;
  }
  if ((DM_FALSE == pstLife->bDead) && (NULL != pstLife->pstPlat))
  {
    pstPlat = pstLife->pstPlat;
  }
  dm_mutex_unlock(&pstLife->stLock);
  if (NULL != pstOwned)
  {
    g_source_unref(pstOwned);
  }
  if (NULL != pstPlat)
  {
    yw__plat_drain_cmds_now(pstPlat);
  }
  return G_SOURCE_REMOVE;
}

static int yw__plat_post_cmd(dm_in const yw_cap_cmd_st *pstCmd, dm_io void *pvUser)
{
  yw_lnx_cap_plat_st *pstPlat = (yw_lnx_cap_plat_st *)pvUser;
  yw_lnx_plat_life_st *pstLife = NULL;

  if ((NULL == pstCmd) || (NULL == pstPlat))
  {
    return DM_INVALID;
  }
  g_mutex_lock(&pstPlat->stCmdLock);
  if ((pstPlat->u32CmdHead - pstPlat->u32CmdTail) >= YW_LNX_CAP_CMD_Q_CAP)
  {
    g_mutex_unlock(&pstPlat->stCmdLock);
    return DM_BUSY;
  }
  pstPlat->astCmdQ[pstPlat->u32CmdHead & (YW_LNX_CAP_CMD_Q_CAP - 1u)] = *pstCmd;
  pstPlat->u32CmdHead++;
  g_mutex_unlock(&pstPlat->stCmdLock);

  pstLife = pstPlat->pstLife;
  if (NULL != pstLife)
  {
    dm_mutex_lock(&pstLife->stLock);
    if ((DM_FALSE == pstLife->bDead) && (NULL != pstLife->pstPlat) &&
        (NULL != pstLife->pstPlat->pstMainCtx) && (NULL == pstLife->pstCmdIdle))
    {
      GSource *pstIdle = g_idle_source_new();
      pstLife->u32Ref++;
      g_source_set_callback(pstIdle, yw__plat_drain_cmds, pstLife, yw__life_destroy_notify);
      pstLife->pstCmdIdle = pstIdle;
      (void)g_source_attach(pstIdle, pstLife->pstPlat->pstMainCtx);
    }
    dm_mutex_unlock(&pstLife->stLock);
  }
  return DM_SUCCESS;
}

static bool_t yw__has_display_env(void)
{
  const char *pcWl = getenv("WAYLAND_DISPLAY");
  const char *pcX11 = getenv("DISPLAY");
  return (((NULL != pcWl) && ('\0' != pcWl[0])) || ((NULL != pcX11) && ('\0' != pcX11[0])))
             ? DM_TRUE
             : DM_FALSE;
}

static int yw__plat_run_ui_loop(dm_io void *pvUser)
{
  yw_lnx_cap_plat_st *pstPlat = (yw_lnx_cap_plat_st *)pvUser;

  if (NULL == pstPlat)
  {
    return DM_INVALID;
  }
  if (DM_TRUE == yw__has_display_env())
  {
    pstPlat->bGtkReady = (TRUE == gtk_init_check()) ? DM_TRUE : DM_FALSE;
  }
  else
  {
    pstPlat->bGtkReady = DM_FALSE;
  }
  g_mutex_lock(&pstPlat->stCmdLock);
  pstPlat->bUiStarted = DM_TRUE;
  g_mutex_unlock(&pstPlat->stCmdLock);
  yw__plat_drain_cmds_now(pstPlat);
  if ((DM_FALSE == pstPlat->bQuitRequested) && (NULL != pstPlat->pstLoop))
  {
    g_main_loop_run(pstPlat->pstLoop);
  }
  yw_lnx_overlay_close(pstPlat, DM_FALSE);
  yw_lnx_scroll_abort(pstPlat, DM_FALSE);
  yw_lnx_ocr_close_popup(pstPlat);
  yw_lnx_pin_close_all(pstPlat);
  return DM_SUCCESS;
}

int yw_cap_plat_create(dm_io yw_cap_core_t *pstCore, dm_in const char *pcSaveDir,
                       dm_out yw_cap_plat_ops_st *pstOpsOut)
{
  yw_lnx_cap_plat_st *pstPlat = NULL;
  yw_lnx_plat_life_st *pstLife = NULL;

  if ((NULL == pstCore) || (NULL == pstOpsOut))
  {
    return DM_INVALID;
  }
  pstPlat = (yw_lnx_cap_plat_st *)dm_calloc_tag(1u, sizeof(*pstPlat), YW_MEM_TAG_CAP);
  if (NULL == pstPlat)
  {
    return DM_ALLOC;
  }
  pstLife = (yw_lnx_plat_life_st *)dm_calloc_tag(1u, sizeof(*pstLife), YW_MEM_TAG_CAP);
  if (NULL == pstLife)
  {
    dm_free_tag(pstPlat);
    return DM_ALLOC;
  }
  if (0 != dm_mutex_init(&pstLife->stLock))
  {
    dm_free_tag(pstLife);
    dm_free_tag(pstPlat);
    return DM_ALLOC;
  }
  pstLife->u32Ref = 1u;
  pstLife->bDead = DM_FALSE;
  pstLife->pstPlat = pstPlat;

  pstPlat->pstCore = pstCore;
  pstPlat->pstLife = pstLife;
  (void)snprintf(pstPlat->acSaveDir, sizeof(pstPlat->acSaveDir), "%s",
                 ((NULL != pcSaveDir) && ('\0' != pcSaveDir[0])) ? pcSaveDir : "~/Desktop");
  g_mutex_init(&pstPlat->stCmdLock);
  pstPlat->pstMainCtx = g_main_context_default();
  pstPlat->pstLoop = g_main_loop_new(pstPlat->pstMainCtx, FALSE);
  if (NULL == pstPlat->pstLoop)
  {
    g_mutex_clear(&pstPlat->stCmdLock);
    dm_mutex_destroy(&pstLife->stLock);
    dm_free_tag(pstLife);
    dm_free_tag(pstPlat);
    return DM_ALLOC;
  }

  pstOpsOut->pfPostCmd = yw__plat_post_cmd;
  pstOpsOut->pfRunUiLoop = yw__plat_run_ui_loop;
  pstOpsOut->pvUser = pstPlat;
  return DM_SUCCESS;
}

void yw_cap_plat_destroy(dm_io void *pvPlat)
{
  yw_lnx_cap_plat_st *pstPlat = (yw_lnx_cap_plat_st *)pvPlat;
  yw_lnx_plat_life_st *pstLife = NULL;
  GSource *pstCmdIdle = NULL;
  GSList *pstIdles = NULL;
  GSList *pstCur = NULL;

  if (NULL == pstPlat)
  {
    return;
  }
  pstLife = pstPlat->pstLife;
  if (NULL != pstLife)
  {
    dm_mutex_lock(&pstLife->stLock);
    pstLife->bDead = DM_TRUE;
    pstLife->pstPlat = NULL;
    pstCmdIdle = pstLife->pstCmdIdle;
    pstLife->pstCmdIdle = NULL;
    pstIdles = pstLife->pstPendingIdles;
    pstLife->pstPendingIdles = NULL;
    dm_mutex_unlock(&pstLife->stLock);

    if (NULL != pstCmdIdle)
    {
      g_source_destroy(pstCmdIdle);
      g_source_unref(pstCmdIdle);
    }
    for (pstCur = pstIdles; NULL != pstCur; pstCur = pstCur->next)
    {
      GSource *pstSrc = (GSource *)pstCur->data;
      if (NULL != pstSrc)
      {
        g_source_destroy(pstSrc);
        g_source_unref(pstSrc);
      }
    }
    g_slist_free(pstIdles);
  }
  yw_lnx_overlay_close(pstPlat, DM_FALSE);
  yw_lnx_scroll_abort(pstPlat, DM_FALSE);
  yw_lnx_ocr_close_popup(pstPlat);
  yw_lnx_pin_close_all(pstPlat);
  if (NULL != pstLife)
  {
    pstPlat->pstLife = NULL;
    yw_lnx_life_unref(pstLife);
  }
  if (NULL != pstPlat->pstLoop)
  {
    g_main_loop_unref(pstPlat->pstLoop);
    pstPlat->pstLoop = NULL;
  }
  g_mutex_clear(&pstPlat->stCmdLock);
  dm_free_tag(pstPlat);
}
