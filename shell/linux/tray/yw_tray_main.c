/**
 ******************************************************************************
 * @file    yw_tray_main.c
 * @brief   一苇 Linux GTK4 统一托盘宿主 yiwei_tray 入口（单实例 flock、事件驱动 0 轮询、安全擦零退出）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_linux_autostart.h"
#include "yw_linux_ctl.h"
#include "yw_linux_evdev.h"
#include "yw_linux_ipc.h"
#include "yw_linux_ui_model.h"
#include "yw_tray_p2_bridge.h"
#include "yw_tray_panel.h"
#include "yw_tray_sni.h"
#include "yw_tray_voice_ui.h"

#include <errno.h>
#include <fcntl.h>
#include <glib-unix.h>
#include <gtk/gtk.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>

#define YW_TRAY_APP_ID "com.yiwei.inputmethod.tray"
#define YW_TRAY_RELEASES_URL "https://github.com/dm-mdz/yiwei/releases"
#define YW_TRAY_SYNC_RETRY_MS 500u
#define YW_TRAY_SYNC_RETRY_MAX 5u
#define YW_TRAY_ORB_LEVEL_THROTTLE_MS 33u

typedef struct yw_tray_app
{
  GtkApplication *pstGtkApp;
  GtkCssProvider *pstCssProvider;
  GSettings *pstThemeSettings;
  gulong ulThemeSigId;
  GFileMonitor *pstExtActiveMon;
  gulong ulExtMonSigId;
  GDBusConnection *pstSessionBus;
  guint uExtStatusSubId;
  yw_linux_panel_model_st *pstModel;
  yw_linux_ipc_t *pstIpc;
  yw_linux_ctl_srv_t *pstCtl;
  yw_linux_evdev_t *pstEvdev;
  yw_tray_sni_t *pstSni;
  yw_tray_panel_t *pstPanel;
  yw_tray_voice_ui_t *pstVoiceUi;
  yw_tray_p2_bridge_t *pstP2Bridge;
  int iLockFd;
  guint uIpcWatchId;
  guint uCtlWatchId;
  guint uRetryTimerId;
  guint uSigIntId;
  guint uSigTermId;
  uint64_t u64UtterId;
  uint64_t u64LastOrbLevelWriteMs;
  uint32_t u32CtxCount;
  char aacCtxTerms[YW_LNX_CTL_CTX_MAX][YW_LNX_CTL_CTX_TERM_CAP];
  char acSelfExe[512];
  char acLastOrbBubble[192];
  char acLastOrbAction[48];
  yw_shell_vbar_mode_et eLastOrbVbarMode;
  uint8_t bAutostart;
  uint8_t bShowPanelOnStart;
  uint8_t bShowToolboxOnStart;
  uint8_t u8LastAudioLevel;
  uint8_t bHeld;
  uint8_t bQuitRequested;
  uint8_t bRestartRequested;
  uint8_t bGnomeExtActive;
  uint8_t u8SyncRetries;
  uint8_t u8LastOrbVisible;
  uint8_t u8LastOrbLang;
  uint8_t u8LastOrbVoiceState;
  uint8_t u8LastOrbBadgePrimary;
  uint8_t u8LastOrbCopyVerified;
} yw_tray_app_st;

static uint8_t yw_tray__detect_initial_dark(void)
{
  GDBusConnection *pstConn = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
  if (NULL != pstConn)
  {
    GVariant *pstRet = g_dbus_connection_call_sync(
        pstConn, "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
        "org.freedesktop.portal.Settings", "Read",
        g_variant_new("(ss)", "org.freedesktop.appearance", "color-scheme"), G_VARIANT_TYPE("(v)"),
        G_DBUS_CALL_FLAGS_NONE, 500, NULL, NULL);
    g_object_unref(pstConn);
    if (NULL != pstRet)
    {
      GVariant *pstOuter = NULL;
      GVariant *pstInner = NULL;
      uint8_t bFound = 0u;
      uint8_t bDark = 0u;
      g_variant_get(pstRet, "(v)", &pstOuter);
      if (NULL != pstOuter)
      {
        pstInner = g_variant_is_of_type(pstOuter, G_VARIANT_TYPE_VARIANT)
                       ? g_variant_get_variant(pstOuter)
                       : g_variant_ref(pstOuter);
        if ((NULL != pstInner) && g_variant_is_of_type(pstInner, G_VARIANT_TYPE_UINT32))
        {
          bDark = (1u == g_variant_get_uint32(pstInner)) ? 1u : 0u;
          bFound = 1u;
        }
        if (NULL != pstInner)
        {
          g_variant_unref(pstInner);
        }
        g_variant_unref(pstOuter);
      }
      g_variant_unref(pstRet);
      if (0u != bFound)
      {
        return bDark;
      }
    }
  }

  {
    GSettingsSchemaSource *pstSrc = g_settings_schema_source_get_default();
    GSettingsSchema *pstSchema =
        (NULL != pstSrc)
            ? g_settings_schema_source_lookup(pstSrc, "org.gnome.desktop.interface", TRUE)
            : NULL;
    if (NULL != pstSchema)
    {
      uint8_t bDark = 0u;
      if (g_settings_schema_has_key(pstSchema, "color-scheme"))
      {
        GSettings *pstGs = g_settings_new("org.gnome.desktop.interface");
        gchar *pcScheme = g_settings_get_string(pstGs, "color-scheme");
        if ((NULL != pcScheme) && (0 == strcmp(pcScheme, "prefer-dark")))
        {
          bDark = 1u;
        }
        g_free(pcScheme);
        g_object_unref(pstGs);
      }
      g_settings_schema_unref(pstSchema);
      return bDark;
    }
  }
  return 0u;
}

static void yw_tray__apply_theme(dm_io yw_tray_app_st *pstApp, dm_in uint8_t bDark)
{
  GtkSettings *pstSet = NULL;
  uint8_t bNorm = (0u != bDark) ? 1u : 0u;

  if (NULL == pstApp)
  {
    return;
  }
  if (NULL != pstApp->pstModel)
  {
    pstApp->pstModel->bDarkTheme = bNorm;
  }
  pstSet = gtk_settings_get_default();
  if (NULL != pstSet)
  {
    g_object_set(pstSet, "gtk-application-prefer-dark-theme", (0u != bNorm) ? TRUE : FALSE, NULL);
  }
  if (NULL != pstApp->pstCssProvider)
  {
    gtk_css_provider_load_from_string(pstApp->pstCssProvider, yw_tray_panel_theme_css(bNorm));
  }
}

static void yw_tray__refresh_all(dm_io yw_tray_app_st *pstApp);
static void yw_tray__request_quit(dm_io void *pvUser);
static void yw_tray__sni_toggle_lang(dm_io void *pvUser);
static void yw_tray__sync_orb_state(dm_io yw_tray_app_st *pstApp, dm_in uint8_t bForce);

static void yw_tray__on_gsettings_theme(dm_io GSettings *pstGs, dm_in const gchar *pcKey,
                                        dm_io gpointer pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  gchar *pcScheme = NULL;
  uint8_t bDark = 0u;

  (void)pcKey;
  if ((NULL == pstGs) || (NULL == pstApp))
  {
    return;
  }
  pcScheme = g_settings_get_string(pstGs, "color-scheme");
  if ((NULL != pcScheme) && (0 == strcmp(pcScheme, "prefer-dark")))
  {
    bDark = 1u;
  }
  g_free(pcScheme);
  yw_tray__apply_theme(pstApp, bDark);
  yw_tray__sync_orb_state(pstApp, 1u);
  yw_tray__refresh_all(pstApp);
}

static void yw_tray__sync_orb_state(dm_io yw_tray_app_st *pstApp, dm_in uint8_t bForce)
{
  yw_tray_orb_state_st stOrb;
  yw_linux_badge_state_st stBadge;
  int bStateChanged = 0;

  if ((NULL == pstApp) || (NULL == pstApp->pstModel))
  {
    return;
  }
  memset(&stOrb, 0, sizeof(stOrb));
  stOrb.bVisible = (0u != pstApp->pstModel->stSnap.u8VoiceFloatBtn) ? 1u : 0u;
  stOrb.u8Lang = pstApp->pstModel->stSnap.u8Lang;
  stOrb.u8VoiceState = pstApp->pstModel->stSnap.u8VoiceState;
  stOrb.u8AudioLevel = (YW_LNX_VST_REC == stOrb.u8VoiceState) ? pstApp->u8LastAudioLevel : 0u;

  stBadge = yw_linux_panel_badge(pstApp->pstModel);
  stOrb.u8BadgePrimary = (uint8_t)stBadge.ePrimaryBadge;
  if ((YW_LNX_BADGE_NONE != stBadge.eDotBadge) && (0u != stBadge.u32DotHex))
  {
    (void)snprintf(stOrb.acBadgeDotHex, sizeof(stOrb.acBadgeDotHex), "#%06X",
                   (unsigned int)(stBadge.u32DotHex & 0xFFFFFFu));
  }

  if (NULL != pstApp->pstVoiceUi)
  {
    yw_tray_voice_ui_get_vm(pstApp->pstVoiceUi, &stOrb.stVbar);
  }
  if ((YW_LNX_VST_REC == stOrb.u8VoiceState) &&
      (YW_SHELL_VBAR_MODE_REC_PILL != stOrb.stVbar.eMode) &&
      (YW_SHELL_VBAR_MODE_REC_BUBBLE != stOrb.stVbar.eMode))
  {
    yw_shell_vbar_in_st stIn;
    memset(&stIn, 0, sizeof(stIn));
    stIn.u8VoiceState = (uint8)YW_SHELL_VST_REC;
    stIn.u8AudioLevel = stOrb.u8AudioLevel;
    yw_shell_vbar_resolve(&stIn, &stOrb.stVbar);
    stOrb.pcCopyFullText = "";
  }
  if ((YW_SHELL_VBAR_MODE_COPY_PENDING == stOrb.stVbar.eMode) ||
      (YW_SHELL_VBAR_MODE_COPY_COPIED == stOrb.stVbar.eMode))
  {
    stOrb.pcCopyFullText = pstApp->pstModel->stCopyCard.acFullText;
  }
  else
  {
    stOrb.pcCopyFullText = "";
  }

  bStateChanged =
      ((stOrb.bVisible != pstApp->u8LastOrbVisible) || (stOrb.u8Lang != pstApp->u8LastOrbLang) ||
       (stOrb.u8VoiceState != pstApp->u8LastOrbVoiceState) ||
       (stOrb.u8BadgePrimary != pstApp->u8LastOrbBadgePrimary) ||
       (stOrb.stVbar.eMode != pstApp->eLastOrbVbarMode) ||
       (stOrb.stVbar.bCopyVerified != pstApp->u8LastOrbCopyVerified) ||
       (0 != strcmp(stOrb.stVbar.acBubbleText, pstApp->acLastOrbBubble)) ||
       (0 != strcmp(stOrb.stVbar.acActionLabel, pstApp->acLastOrbAction)))
          ? 1
          : 0;

  if ((0u == bForce) && (0 == bStateChanged) && (YW_LNX_VST_REC == stOrb.u8VoiceState))
  {
    uint64_t u64Now = yw_linux_mono_ms();
    if ((0u != pstApp->u64LastOrbLevelWriteMs) && (u64Now >= pstApp->u64LastOrbLevelWriteMs) &&
        ((u64Now - pstApp->u64LastOrbLevelWriteMs) < (uint64_t)YW_TRAY_ORB_LEVEL_THROTTLE_MS))
    {
      return;
    }
  }

  if (0 == yw_tray_p2_bridge_write_orb_state(&stOrb))
  {
    pstApp->u64LastOrbLevelWriteMs = yw_linux_mono_ms();
    pstApp->u8LastOrbVisible = stOrb.bVisible;
    pstApp->u8LastOrbLang = stOrb.u8Lang;
    pstApp->u8LastOrbVoiceState = stOrb.u8VoiceState;
    pstApp->u8LastOrbBadgePrimary = stOrb.u8BadgePrimary;
    pstApp->u8LastOrbCopyVerified = stOrb.stVbar.bCopyVerified;
    pstApp->eLastOrbVbarMode = stOrb.stVbar.eMode;
    (void)snprintf(pstApp->acLastOrbBubble, sizeof(pstApp->acLastOrbBubble), "%s",
                   stOrb.stVbar.acBubbleText);
    (void)snprintf(pstApp->acLastOrbAction, sizeof(pstApp->acLastOrbAction), "%s",
                   stOrb.stVbar.acActionLabel);
  }
}

static void yw_tray__refresh_gnome_ext_takeover(dm_io yw_tray_app_st *pstApp)
{
  uint8_t bActive = 0u;

  if (NULL == pstApp)
  {
    return;
  }
  bActive = (0 != yw_tray_sni_probe_gnome_ext_active(NULL)) ? 1u : 0u;
  pstApp->bGnomeExtActive = bActive;
  if (NULL != pstApp->pstSni)
  {
    yw_tray_sni_set_registered(pstApp->pstSni, (0u != bActive) ? 0u : 1u);
  }
  if (NULL != pstApp->pstVoiceUi)
  {
    yw_tray_voice_ui_set_suppressed(pstApp->pstVoiceUi, bActive);
  }
}

static void yw_tray__on_ext_active_changed(dm_io GFileMonitor *pstMon, dm_io GFile *pstFile,
                                           dm_io GFile *pstOther, dm_in GFileMonitorEvent eEv,
                                           dm_io gpointer pvUser)
{
  (void)pstMon;
  (void)pstFile;
  (void)pstOther;
  (void)eEv;
  yw_tray__refresh_gnome_ext_takeover((yw_tray_app_st *)pvUser);
}

static void yw_tray__on_ext_status_changed(dm_io GDBusConnection *pstConn,
                                           dm_in const gchar *pcSender,
                                           dm_in const gchar *pcObjPath,
                                           dm_in const gchar *pcIface,
                                           dm_in const gchar *pcSignal, dm_in GVariant *pstParams,
                                           dm_io gpointer pvUser)
{
  (void)pstConn;
  (void)pcSender;
  (void)pcObjPath;
  (void)pcIface;
  (void)pcSignal;
  (void)pstParams;
  yw_tray__refresh_gnome_ext_takeover((yw_tray_app_st *)pvUser);
}

static void yw_tray__setup_ext_monitors(dm_io yw_tray_app_st *pstApp)
{
  char acActivePath[512];

  if (NULL == pstApp)
  {
    return;
  }
  yw_tray__refresh_gnome_ext_takeover(pstApp);
  if (0 == yw_tray_sni_gnome_ext_active_path(acActivePath, sizeof(acActivePath)))
  {
    GFile *pstFile = g_file_new_for_path(acActivePath);
    if (NULL != pstFile)
    {
      pstApp->pstExtActiveMon = g_file_monitor_file(pstFile, G_FILE_MONITOR_NONE, NULL, NULL);
      g_object_unref(pstFile);
      if (NULL != pstApp->pstExtActiveMon)
      {
        pstApp->ulExtMonSigId =
            g_signal_connect(pstApp->pstExtActiveMon, "changed",
                             G_CALLBACK(yw_tray__on_ext_active_changed), pstApp);
      }
    }
  }
  pstApp->pstSessionBus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
  if (NULL != pstApp->pstSessionBus)
  {
    pstApp->uExtStatusSubId = g_dbus_connection_signal_subscribe(
        pstApp->pstSessionBus, "org.gnome.Shell", "org.gnome.Shell.Extensions",
        "ExtensionStatusChanged", "/org/gnome/Shell", NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        yw_tray__on_ext_status_changed, pstApp, NULL);
  }
}

static void yw_tray__refresh_all(dm_io yw_tray_app_st *pstApp)
{
  yw_linux_evdev_status_st stEv;

  if ((NULL == pstApp) || (NULL == pstApp->pstModel))
  {
    return;
  }
  memset(&stEv, 0, sizeof(stEv));
  if (NULL != pstApp->pstEvdev)
  {
    yw_linux_evdev_get_status(pstApp->pstEvdev, &stEv);
  }
  if (NULL != pstApp->pstPanel)
  {
    yw_tray_panel_refresh(pstApp->pstPanel, &stEv, pstApp->bAutostart);
  }
  if (NULL != pstApp->pstSni)
  {
    yw_tray_sni_update(pstApp->pstSni, pstApp->pstModel, pstApp->bAutostart);
  }
}

static void yw_tray__start_voice(dm_io yw_tray_app_st *pstApp, dm_in uint8_t u8TriggerMode)
{
  const char *apcTerms[YW_LNX_CTL_CTX_MAX];
  uint32_t uI = 0u;
  uint64_t u64Uid = 0u;

  if ((NULL == pstApp) || (NULL == pstApp->pstIpc))
  {
    return;
  }
  for (uI = 0u; (uI < pstApp->u32CtxCount) && (uI < YW_LNX_CTL_CTX_MAX); uI++)
  {
    apcTerms[uI] = pstApp->aacCtxTerms[uI];
  }
  if (DM_PLUG_OK == yw_linux_ipc_voice_start_ctx(pstApp->pstIpc, 0u, u8TriggerMode, 0u,
                                                 (pstApp->u32CtxCount > 0u) ? apcTerms : NULL,
                                                 (size_t)pstApp->u32CtxCount, &u64Uid))
  {
    pstApp->u64UtterId = u64Uid;
    pstApp->u8LastAudioLevel = 0u;
    if (NULL != pstApp->pstModel)
    {
      pstApp->pstModel->stSnap.u8VoiceState = (uint8_t)YW_LNX_VST_REC;
      yw_linux_copy_card_hide(&pstApp->pstModel->stCopyCard);
    }
    if (NULL != pstApp->pstVoiceUi)
    {
      yw_tray_voice_ui_on_rec_start(pstApp->pstVoiceUi);
    }
    if (NULL != pstApp->pstEvdev)
    {
      (void)yw_linux_evdev_on_voice_state(pstApp->pstEvdev, (uint8_t)YW_LNX_VST_REC,
                                          pstApp->u64UtterId, u64Uid);
    }
    yw_tray__sync_orb_state(pstApp, 1u);
  }
}

static void yw_tray__cancel_voice(dm_io yw_tray_app_st *pstApp)
{
  if (NULL == pstApp)
  {
    return;
  }
  if (NULL != pstApp->pstIpc)
  {
    (void)yw_linux_ipc_voice_cancel(pstApp->pstIpc, 0u, pstApp->u64UtterId);
  }
  pstApp->u8LastAudioLevel = 0u;
  if (NULL != pstApp->pstModel)
  {
    pstApp->pstModel->stSnap.u8VoiceState = (uint8_t)YW_LNX_VST_IDLE;
  }
  if (NULL != pstApp->pstEvdev)
  {
    (void)yw_linux_evdev_on_voice_state(pstApp->pstEvdev, (uint8_t)YW_LNX_VST_IDLE,
                                        pstApp->u64UtterId, pstApp->u64UtterId);
  }
  if (NULL != pstApp->pstVoiceUi)
  {
    yw_tray_voice_ui_dismiss(pstApp->pstVoiceUi);
  }
  yw_tray__sync_orb_state(pstApp, 1u);
  yw_tray__refresh_all(pstApp);
}

static void yw_tray__stop_voice(dm_io yw_tray_app_st *pstApp)
{
  uint8_t u8StateOut = (uint8_t)YW_LNX_VST_IDLE;

  if ((NULL == pstApp) || (NULL == pstApp->pstIpc))
  {
    return;
  }
  if (NULL != pstApp->pstEvdev)
  {
    yw_linux_evdev_set_stopping(pstApp->pstEvdev, 1);
  }
  if (DM_PLUG_OK == yw_linux_ipc_voice_stop_ex(pstApp->pstIpc, 0u, pstApp->u64UtterId, &u8StateOut))
  {
    if (YW_LNX_VST_IDLE == u8StateOut)
    {
      /* 空录 0ms 瞬关：绝不闪 1 帧 ASR，不碰剪贴板与草稿 */
      pstApp->pstModel->stSnap.u8VoiceState = (uint8_t)YW_LNX_VST_IDLE;
      pstApp->u8LastAudioLevel = 0u;
      if (NULL != pstApp->pstEvdev)
      {
        (void)yw_linux_evdev_on_voice_state(pstApp->pstEvdev, (uint8_t)YW_LNX_VST_IDLE,
                                            pstApp->u64UtterId, pstApp->u64UtterId);
      }
      if (NULL != pstApp->pstVoiceUi)
      {
        yw_tray_voice_ui_on_empty_stop(pstApp->pstVoiceUi);
      }
      yw_tray__sync_orb_state(pstApp, 1u);
      yw_tray__refresh_all(pstApp);
    }
  }
}

static void yw_tray__toggle_voice(dm_io yw_tray_app_st *pstApp)
{
  if ((NULL == pstApp) || (NULL == pstApp->pstModel))
  {
    return;
  }
  if (YW_LNX_VST_REC == pstApp->pstModel->stSnap.u8VoiceState)
  {
    yw_tray__stop_voice(pstApp);
  }
  else
  {
    yw_tray__start_voice(pstApp, 2u);
  }
}

/* ==================== IPC / CTL / EVDEV / SNI 回调 ==================== */

static gboolean yw_tray__on_ipc_fd_ready(dm_in gint iFd, dm_in GIOCondition eCond,
                                         dm_io gpointer pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  (void)iFd;
  (void)eCond;
  if ((NULL != pstApp) && (NULL != pstApp->pstIpc))
  {
    (void)yw_linux_ipc_pump_notify(pstApp->pstIpc);
  }
  return G_SOURCE_CONTINUE;
}

static void yw_tray__on_ipc_fd_changed(dm_io void *pvUser, dm_in int iNewFd)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if (NULL == pstApp)
  {
    return;
  }
  if (0u != pstApp->uIpcWatchId)
  {
    (void)g_source_remove(pstApp->uIpcWatchId);
    pstApp->uIpcWatchId = 0u;
  }
  if (iNewFd >= 0)
  {
    GIOCondition eCond =
        (GIOCondition)(G_IO_IN | G_IO_HUP | G_IO_ERR); /* NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange) */
    pstApp->uIpcWatchId = g_unix_fd_add(iNewFd, eCond, yw_tray__on_ipc_fd_ready, pstApp);
  }
}

static void yw_tray__on_lang_changed(dm_io void *pvUser, dm_in uint8_t u8Lang, dm_in uint64_t u64Seq,
                                     dm_in uint8_t bShowCapsule, dm_in uint64_t u64Sid)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  (void)bShowCapsule;
  (void)u64Sid;
  if ((NULL != pstApp) && (NULL != pstApp->pstModel) &&
      (u64Seq >= pstApp->pstModel->stSnap.u64StateSeq))
  {
    pstApp->pstModel->stSnap.u64StateSeq = u64Seq;
    pstApp->pstModel->stSnap.u8Lang = u8Lang;
    yw_tray__sync_orb_state(pstApp, 1u);
    yw_tray__refresh_all(pstApp);
  }
}

static void yw_tray__on_voice_event(dm_io void *pvUser, dm_in const yw_shell_p1_voice_ev_st *pstEv)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if ((NULL == pstApp) || (NULL == pstEv))
  {
    return;
  }
  if ((NULL != pstApp->pstEvdev) &&
      (0 != yw_tray_voice_ui_should_drop_event(
                yw_linux_evdev_on_voice_state(pstApp->pstEvdev, pstEv->u8State, pstApp->u64UtterId,
                                              pstEv->u64UtterID),
                pstEv)))
  {
    return; /* 仅拦截不携带终态文本的过期 REC 心跳回冲 */
  }
  if (0u != pstEv->u64UtterID)
  {
    pstApp->u64UtterId = pstEv->u64UtterID;
  }
  pstApp->u8LastAudioLevel = (YW_LNX_VST_REC == pstEv->u8State) ? pstEv->u8AudioLevel : 0u;
  if (NULL != pstApp->pstVoiceUi)
  {
    yw_tray_voice_ui_on_event(pstApp->pstVoiceUi, pstEv);
  }
  else
  {
    yw_linux_panel_apply_voice(pstApp->pstModel, pstEv);
  }
  yw_tray__sync_orb_state(pstApp, 0u);
  yw_tray__refresh_all(pstApp);
}

static void yw_tray__on_model_update(dm_io void *pvUser,
                                     dm_in const yw_shell_p1_model_item_st *pstM)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if ((NULL != pstApp) && (NULL != pstApp->pstModel))
  {
    yw_linux_panel_apply_model(pstApp->pstModel, pstM);
    yw_tray__sync_orb_state(pstApp, 1u);
    yw_tray__refresh_all(pstApp);
  }
}

static void yw_tray__on_updater_update(dm_io void *pvUser,
                                       dm_in const yw_shell_p1_updater_info_st *pstU)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if ((NULL != pstApp) && (NULL != pstApp->pstModel))
  {
    yw_linux_panel_apply_updater(pstApp->pstModel, pstU);
    yw_tray__sync_orb_state(pstApp, 1u);
    yw_tray__refresh_all(pstApp);
  }
}

static void yw_tray__on_config_changed(dm_io void *pvUser,
                                       dm_in const yw_shell_p1_snapshot_st *pstSnap)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if ((NULL != pstApp) && (NULL != pstApp->pstModel))
  {
    yw_linux_panel_apply_snapshot(pstApp->pstModel, pstSnap);
    if (NULL != pstApp->pstEvdev)
    {
      yw_linux_evdev_set_config(pstApp->pstEvdev, 0u != pstSnap->u8VoiceEnabled, &pstSnap->stHotkey,
                                0);
    }
    yw_tray__sync_orb_state(pstApp, 1u);
    yw_tray__refresh_all(pstApp);
  }
}

static void yw_tray__on_dict_changed(dm_io void *pvUser, dm_in uint8_t u8Dict, dm_in uint8_t bMaint,
                                     dm_in uint32_t u32Vocab)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if ((NULL != pstApp) && (NULL != pstApp->pstModel))
  {
    pstApp->pstModel->stSnap.u8DictKind = u8Dict;
    pstApp->pstModel->stSnap.u8InMaint = bMaint;
    pstApp->pstModel->stSnap.u32VocabApprox = u32Vocab;
    yw_tray__refresh_all(pstApp);
  }
}

static void yw_tray__on_p2_state(dm_io void *pvUser, dm_in const yw_shell_p2_state_ev_st *pstEv)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  (void)pstEv;
  if ((NULL != pstApp) && (NULL != pstApp->pstPanel))
  {
    yw_tray_panel_sync_p2(pstApp->pstPanel);
  }
}

static void yw_tray__on_share_event(dm_io void *pvUser, dm_in const yw_shell_share_ev_st *pstEv)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if (NULL == pstApp)
  {
    return;
  }
  if (NULL != pstApp->pstP2Bridge)
  {
    yw_tray_p2_bridge_on_share_event(pstApp->pstP2Bridge, pstEv);
  }
  if (NULL != pstApp->pstPanel)
  {
    yw_tray_panel_on_share_event(pstApp->pstPanel, pstEv);
  }
}

static void yw_tray__on_share_xfer(dm_io void *pvUser, dm_in const yw_shell_share_xfer_ev_st *pstEv)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if ((NULL != pstApp) && (NULL != pstApp->pstPanel))
  {
    yw_tray_panel_on_share_xfer(pstApp->pstPanel, pstEv);
  }
}

static int yw_tray__on_ctl_toolbox_cmd(dm_io yw_tray_app_st *pstApp,
                                       dm_in const yw_linux_ctl_req_st *pstReq,
                                       dm_out char *pcReply, dm_in size_t uReplyCap)
{
  if (YW_LNX_CTL_CMD_ORB_TOOLBOX_STATE == pstReq->eCmd)
  {
    yw_shell_p1_audio_dev_list_st stMics;
    yw_shell_p2_state_st stP2;
    yw_tray_toolbox_state_in_st stIn;
    int32 i32P2St = -1;
    uint8_t bCapEn = 1u;
    const char *pcCapHk = "ctrl+shift+a";

    memset(&stMics, 0, sizeof(stMics));
    memset(&stP2, 0, sizeof(stP2));
    memset(&stIn, 0, sizeof(stIn));
    if (NULL != pstApp->pstIpc)
    {
      (void)yw_linux_ipc_audio_list_devs(pstApp->pstIpc, &stMics);
      if ((DM_PLUG_OK == yw_shell_p2_get_state(yw_linux_ipc_raw(pstApp->pstIpc),
                                               (uint8)YW_CLIENT_ROLE_TRAY_PANEL, &stP2, NULL, 0u,
                                               &i32P2St, 250u)) &&
          (0 == i32P2St))
      {
        bCapEn = (0u != (stP2.u8Flags & YW_P2_CFG_FLAG_CAP_ENABLED)) ? 1u : 0u;
        if ('\0' != stP2.acCapHotkey[0])
        {
          pcCapHk = stP2.acCapHotkey;
        }
      }
    }
    stIn.bCapEnabled = bCapEn;
    stIn.u8VoiceLang = (NULL != pstApp->pstModel) ? pstApp->pstModel->stSnap.u8VoiceLang : 0u;
    stIn.pcCapHotkey = pcCapHk;
    stIn.pcMicDev = (NULL != pstApp->pstModel) ? pstApp->pstModel->stSnap.acVoiceMicDev : "";
    stIn.pcAsrModel = (NULL != pstApp->pstModel) ? pstApp->pstModel->stSnap.acAsrModel : "";
    stIn.pcModelDir = (NULL != pstApp->pstModel) ? pstApp->pstModel->stSnap.acModelDir : "";
    stIn.pcRemoteJsonPath = NULL;
    stIn.pstMics = &stMics;
    if (0 != yw_tray_p2_bridge_format_toolbox_json(&stIn, pcReply, uReplyCap))
    {
      (void)snprintf(pcReply, uReplyCap, "ERR format");
    }
    return 1;
  }
  if (YW_LNX_CTL_CMD_SET_VOICE_LANG == pstReq->eCmd)
  {
    uint8_t u8Lang = (uint8_t)(pstReq->acArg[0] - '0');
    if ((u8Lang <= 2u) &&
        (DM_PLUG_OK == yw_linux_ipc_settings_u8(pstApp->pstIpc,
                                                (uint16_t)YW_SUBOP_SETTINGS_VOICE_LANG,
                                                (uint16_t)YW_T_VOICE_LANG, u8Lang)))
    {
      if (NULL != pstApp->pstModel)
      {
        pstApp->pstModel->stSnap.u8VoiceLang = u8Lang;
      }
      yw_tray__sync_orb_state(pstApp, 1u);
      yw_tray__refresh_all(pstApp);
      (void)snprintf(pcReply, uReplyCap, "OK voice_lang=%u", (unsigned int)u8Lang);
    }
    else
    {
      (void)snprintf(pcReply, uReplyCap, "ERR voice_lang");
    }
    return 1;
  }
  if (YW_LNX_CTL_CMD_SET_VOICE_MIC == pstReq->eCmd)
  {
    if (DM_PLUG_OK == yw_linux_ipc_settings_str(pstApp->pstIpc,
                                                (uint16_t)YW_SUBOP_SETTINGS_VOICE_MIC,
                                                (uint16_t)YW_T_VOICE_MIC_DEV, pstReq->acArg))
    {
      if (NULL != pstApp->pstModel)
      {
        (void)snprintf(pstApp->pstModel->stSnap.acVoiceMicDev,
                       sizeof(pstApp->pstModel->stSnap.acVoiceMicDev), "%s", pstReq->acArg);
      }
      yw_tray__refresh_all(pstApp);
      (void)snprintf(pcReply, uReplyCap, "OK voice_mic");
    }
    else
    {
      (void)snprintf(pcReply, uReplyCap, "ERR voice_mic");
    }
    return 1;
  }
  if (YW_LNX_CTL_CMD_SET_ASR_MODEL == pstReq->eCmd)
  {
    if (0 == strcmp(pstReq->acArg, "remote"))
    {
      int iRemRc = yw_tray_p2_bridge_set_remote_asr_enabled(1u);
      if (YW_TRAY_REM_OK == iRemRc)
      {
        yw_tray__refresh_all(pstApp);
        (void)snprintf(pcReply, uReplyCap, "OK asr_model=remote");
      }
      else if (YW_TRAY_REM_ERR_NOT_CFG == iRemRc)
      {
        (void)snprintf(pcReply, uReplyCap, "ERR not-configured");
      }
      else
      {
        (void)snprintf(pcReply, uReplyCap, "ERR remote-save");
      }
    }
    else
    {
      const char *pcNorm = (0 == strcmp(pstReq->acArg, "auto")) ? "" : pstReq->acArg;
      if (YW_TRAY_REM_OK != yw_tray_p2_bridge_set_remote_asr_enabled(0u))
      {
        (void)snprintf(pcReply, uReplyCap, "ERR remote-save");
      }
      else if (DM_PLUG_OK == yw_linux_ipc_settings_str(pstApp->pstIpc,
                                                       (uint16_t)YW_SUBOP_SETTINGS_ASR_MODEL,
                                                       (uint16_t)YW_T_ASR_MODEL, pcNorm))
      {
        if (NULL != pstApp->pstModel)
        {
          (void)snprintf(pstApp->pstModel->stSnap.acAsrModel,
                         sizeof(pstApp->pstModel->stSnap.acAsrModel), "%.*s",
                         (int)(sizeof(pstApp->pstModel->stSnap.acAsrModel) - 1u), pcNorm);
        }
        yw_tray__refresh_all(pstApp);
        (void)snprintf(pcReply, uReplyCap, "OK asr_model=%s", pstReq->acArg);
      }
      else
      {
        (void)snprintf(pcReply, uReplyCap, "ERR asr_model");
      }
    }
    return 1;
  }
  if (YW_LNX_CTL_CMD_PANEL_REMOTE_ASR == pstReq->eCmd)
  {
    if (NULL != pstApp->pstPanel)
    {
      yw_tray_panel_open_remote_asr(pstApp->pstPanel);
    }
    (void)snprintf(pcReply, uReplyCap, "OK panel-remote-asr");
    return 1;
  }
  return 0;
}

static void yw_tray__on_ctl_cmd(dm_io void *pvUser, dm_in const yw_linux_ctl_req_st *pstReq,
                                dm_out char *pcReply, dm_in size_t uReplyCap)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if ((NULL == pstApp) || (NULL == pstReq))
  {
    return;
  }
  if (0 != yw_tray__on_ctl_toolbox_cmd(pstApp, pstReq, pcReply, uReplyCap))
  {
    return;
  }
  if (YW_LNX_CTL_CMD_VOICE_TOGGLE == pstReq->eCmd)
  {
    yw_tray__toggle_voice(pstApp);
    (void)snprintf(pcReply, uReplyCap, "OK voice");
  }
  else if (YW_LNX_CTL_CMD_PANEL == pstReq->eCmd)
  {
    if (NULL != pstApp->pstPanel)
    {
      yw_tray_panel_show_tab(pstApp->pstPanel, YW_LNX_TAB_IME_VOICE, 1u);
    }
    (void)snprintf(pcReply, uReplyCap, "OK panel");
  }
  else if (YW_LNX_CTL_CMD_CTX == pstReq->eCmd)
  {
    uint32_t uI = 0u;
    pstApp->u32CtxCount = (pstReq->u32TermCount <= YW_LNX_CTL_CTX_MAX) ? pstReq->u32TermCount
                                                                       : YW_LNX_CTL_CTX_MAX;
    for (uI = 0u; uI < pstApp->u32CtxCount; uI++)
    {
      (void)snprintf(pstApp->aacCtxTerms[uI], sizeof(pstApp->aacCtxTerms[uI]), "%s",
                     pstReq->aacTerms[uI]);
    }
    (void)snprintf(pcReply, uReplyCap, "OK ctx=%u", (unsigned int)pstApp->u32CtxCount);
  }
  else if (YW_LNX_CTL_CMD_STATUS == pstReq->eCmd)
  {
    yw_linux_evdev_status_st stEv;
    yw_linux_ctl_status_st stSt;
    memset(&stEv, 0, sizeof(stEv));
    memset(&stSt, 0, sizeof(stSt));
    if (NULL != pstApp->pstEvdev)
    {
      yw_linux_evdev_get_status(pstApp->pstEvdev, &stEv);
    }
    stSt.u8Lang = pstApp->pstModel->stSnap.u8Lang;
    stSt.u8VoiceState = pstApp->pstModel->stSnap.u8VoiceState;
    stSt.bEvdevAvail = (0 != stEv.bAvailable) ? 1u : 0u;
    stSt.bSniOnline = (0 != yw_tray_sni_is_watcher_online(pstApp->pstSni)) ? 1u : 0u;
    stSt.u8VoiceLang = pstApp->pstModel->stSnap.u8VoiceLang;
    stSt.bDarkTheme = pstApp->pstModel->bDarkTheme;
    stSt.bFloatBtn = pstApp->pstModel->stSnap.u8VoiceFloatBtn;
    (void)yw_linux_ctl_format_status(&stSt, pcReply, uReplyCap);
  }
  else if ((YW_LNX_CTL_CMD_ORB_DEL == pstReq->eCmd) ||
           (YW_LNX_CTL_CMD_ORB_DEL_WORD == pstReq->eCmd) ||
           (YW_LNX_CTL_CMD_ORB_UNDO == pstReq->eCmd) ||
           (YW_LNX_CTL_CMD_ORB_ENTER == pstReq->eCmd))
  {
    int iInj = yw_tray_p2_bridge_inject_orb_cmd(pstApp->pstP2Bridge, pstReq->eCmd);
    (void)snprintf(pcReply, uReplyCap, (0 == iInj) ? "OK orb-key" : "OK orb-key-noop");
  }
  else if ((YW_LNX_CTL_CMD_ORB_HIDE == pstReq->eCmd) ||
           (YW_LNX_CTL_CMD_ORB_TOGGLE == pstReq->eCmd))
  {
    uint8_t u8Next = (YW_LNX_CTL_CMD_ORB_HIDE == pstReq->eCmd)
                         ? 0u
                         : ((0u != pstApp->pstModel->stSnap.u8VoiceFloatBtn) ? 0u : 1u);
    pstApp->pstModel->stSnap.u8VoiceFloatBtn = u8Next;
    (void)yw_linux_ipc_settings_u8(pstApp->pstIpc, (uint16_t)YW_SUBOP_SETTINGS_VOICE_FLOAT_BTN,
                                   (uint16_t)YW_T_VOICE_FLOAT_BTN, u8Next);
    yw_tray__sync_orb_state(pstApp, 1u);
    yw_tray__refresh_all(pstApp);
    (void)snprintf(pcReply, uReplyCap, "OK float_btn=%u", (unsigned int)u8Next);
  }
  else if (YW_LNX_CTL_CMD_ORB_STATE == pstReq->eCmd)
  {
    yw_tray__sync_orb_state(pstApp, 1u);
    (void)snprintf(pcReply, uReplyCap, "OK visible=%u voice=%u level=%u",
                   (unsigned int)((0u != pstApp->pstModel->stSnap.u8VoiceFloatBtn) ? 1u : 0u),
                   (unsigned int)pstApp->pstModel->stSnap.u8VoiceState,
                   (unsigned int)pstApp->u8LastAudioLevel);
  }
  else if ((YW_LNX_CTL_CMD_CAPTURE == pstReq->eCmd) ||
           (YW_LNX_CTL_CMD_CAPTURE_LONG == pstReq->eCmd))
  {
    uint8_t u8Mode = (YW_LNX_CTL_CMD_CAPTURE_LONG == pstReq->eCmd) ? (uint8_t)YW_CAP_MODE_LONG
                                                                   : (uint8_t)YW_CAP_MODE_SHOT;
    yw_tray_p2_bridge_trigger_capture(pstApp->pstP2Bridge, u8Mode);
    (void)snprintf(pcReply, uReplyCap, "OK capture mode=%u", (unsigned int)u8Mode);
  }
  else if (YW_LNX_CTL_CMD_TOGGLE_LANG == pstReq->eCmd)
  {
    yw_tray__sni_toggle_lang(pstApp);
    (void)snprintf(pcReply, uReplyCap, "OK lang=%u",
                   (unsigned int)pstApp->pstModel->stSnap.u8Lang);
  }
  else if (YW_LNX_CTL_CMD_PANEL_SETTINGS == pstReq->eCmd)
  {
    if (NULL != pstApp->pstPanel)
    {
      yw_tray_panel_show_tab(pstApp->pstPanel, YW_LNX_TAB_IME_VOICE, 0u);
    }
    (void)snprintf(pcReply, uReplyCap, "OK panel-settings");
  }
  else if (YW_LNX_CTL_CMD_PANEL_TOOLBOX == pstReq->eCmd)
  {
    if (NULL != pstApp->pstPanel)
    {
      yw_tray_panel_show_tab(pstApp->pstPanel, YW_LNX_TAB_FILE_SHARE, 0u);
    }
    (void)snprintf(pcReply, uReplyCap, "OK panel-toolbox");
  }
  else if (YW_LNX_CTL_CMD_VOICE_CANCEL == pstReq->eCmd)
  {
    yw_tray__cancel_voice(pstApp);
    (void)snprintf(pcReply, uReplyCap, "OK voice-cancel");
  }
  else if (YW_LNX_CTL_CMD_VOICE_COPY_DONE == pstReq->eCmd)
  {
    if (NULL != pstApp->pstVoiceUi)
    {
      yw_tray_voice_ui_mark_copied(pstApp->pstVoiceUi);
    }
    yw_tray__sync_orb_state(pstApp, 1u);
    (void)snprintf(pcReply, uReplyCap, "OK voice-copy-done");
  }
  else if (YW_LNX_CTL_CMD_VOICE_DISMISS == pstReq->eCmd)
  {
    if (NULL != pstApp->pstVoiceUi)
    {
      yw_tray_voice_ui_dismiss(pstApp->pstVoiceUi);
    }
    yw_tray__sync_orb_state(pstApp, 1u);
    (void)snprintf(pcReply, uReplyCap, "OK voice-dismiss");
  }
  else if (YW_LNX_CTL_CMD_RESTART == pstReq->eCmd)
  {
    pstApp->bRestartRequested = 1u;
    (void)snprintf(pcReply, uReplyCap, "OK restart");
    yw_tray__request_quit(pstApp);
  }
  else if (YW_LNX_CTL_CMD_QUIT == pstReq->eCmd)
  {
    (void)snprintf(pcReply, uReplyCap, "OK quit");
    yw_tray__request_quit(pstApp);
  }
}

static gboolean yw_tray__on_ctl_fd_ready(dm_in gint iFd, dm_in GIOCondition eCond,
                                         dm_io gpointer pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  (void)iFd;
  (void)eCond;
  if ((NULL != pstApp) && (NULL != pstApp->pstCtl))
  {
    (void)yw_linux_ctl_srv_poll(pstApp->pstCtl);
  }
  return G_SOURCE_CONTINUE;
}

static void yw_tray__on_evdev_action(dm_io void *pvUser, dm_in yw_shell_hk_act_et eAct)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if (NULL == pstApp)
  {
    return;
  }
  if (YW_SHELL_HK_ACT_START_HOLD == eAct)
  {
    yw_tray__start_voice(pstApp, 1u);
  }
  else if (YW_SHELL_HK_ACT_START_LOCK == eAct)
  {
    yw_tray__start_voice(pstApp, 2u);
  }
  else if ((YW_SHELL_HK_ACT_STOP == eAct) || (YW_SHELL_HK_ACT_KEEP_PARTIAL == eAct) ||
           (YW_SHELL_HK_ACT_KEEP_PARTIAL_ENTER == eAct))
  {
    yw_tray__stop_voice(pstApp);
  }
  else if (YW_SHELL_HK_ACT_CANCEL == eAct)
  {
    yw_tray__cancel_voice(pstApp);
  }
}

static void yw_tray__request_quit(dm_io void *pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if ((NULL == pstApp) || (0u != pstApp->bQuitRequested))
  {
    return;
  }
  pstApp->bQuitRequested = 1u;
  if ((0u != pstApp->bHeld) && (NULL != pstApp->pstGtkApp))
  {
    g_application_release(G_APPLICATION(pstApp->pstGtkApp));
    pstApp->bHeld = 0u;
  }
  if (NULL != pstApp->pstGtkApp)
  {
    g_application_quit(G_APPLICATION(pstApp->pstGtkApp));
  }
}

static gboolean yw_tray__on_sigint(dm_io gpointer pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if (NULL != pstApp)
  {
    pstApp->uSigIntId = 0u;
  }
  yw_tray__request_quit(pvUser);
  return G_SOURCE_REMOVE;
}

static gboolean yw_tray__on_sigterm(dm_io gpointer pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if (NULL != pstApp)
  {
    pstApp->uSigTermId = 0u;
  }
  yw_tray__request_quit(pvUser);
  return G_SOURCE_REMOVE;
}

static void yw_tray__sni_activate(dm_io void *pvUser, dm_in uint8_t u8Tab)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if ((NULL != pstApp) && (NULL != pstApp->pstPanel))
  {
    yw_tray_panel_show_tab(pstApp->pstPanel, u8Tab, 1u);
  }
}

static void yw_tray__sni_toggle_lang(dm_io void *pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if ((NULL != pstApp) && (NULL != pstApp->pstModel))
  {
    uint8_t u8Next = (YW_LNX_LANG_EN == pstApp->pstModel->stSnap.u8Lang) ? (uint8_t)YW_LNX_LANG_ZH
                                                                         : (uint8_t)YW_LNX_LANG_EN;
    if (DM_PLUG_OK == yw_linux_ipc_set_lang(pstApp->pstIpc, 0u, u8Next, 1u))
    {
      pstApp->pstModel->stSnap.u8Lang = u8Next;
      yw_tray__sync_orb_state(pstApp, 1u);
      yw_tray__refresh_all(pstApp);
    }
  }
}

static void yw_tray__sni_toggle_voice(dm_io void *pvUser)
{
  yw_tray__toggle_voice((yw_tray_app_st *)pvUser);
}

static void yw_tray__sni_copy_draft(dm_io void *pvUser, dm_in uint32_t u32Idx)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  const yw_shell_voice_draft_entry_st *pstEnt = NULL;
  if ((NULL == pstApp) || (NULL == pstApp->pstModel))
  {
    return;
  }
  pstEnt = yw_shell_voice_draft_get(&pstApp->pstModel->stDrafts, u32Idx);
  if ((NULL != pstEnt) && (NULL != pstEnt->pcText) && (NULL != pstApp->pstVoiceUi))
  {
    yw_tray_voice_ui_show_copy_text(pstApp->pstVoiceUi, pstEnt->pcText);
  }
}

static void yw_tray__sni_clear_drafts(dm_io void *pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if ((NULL != pstApp) && (NULL != pstApp->pstModel))
  {
    yw_linux_panel_clear_drafts(pstApp->pstModel);
    yw_tray__refresh_all(pstApp);
  }
}

static void yw_tray__sni_toggle_autostart(dm_io void *pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  uint8_t bNext = 0u;
  if (NULL == pstApp)
  {
    return;
  }
  bNext = (0u != pstApp->bAutostart) ? 0u : 1u;
  if (YW_LNX_AUTOSTART_OK == yw_linux_autostart_set(NULL, bNext, pstApp->acSelfExe))
  {
    int32 i32St = 0;
    pstApp->bAutostart = bNext;
    (void)yw_shell_p2_set_bool_op(yw_linux_ipc_raw(pstApp->pstIpc), (uint16)YW_OP_SYS_SET_AUTOSTART,
                                  bNext, NULL, NULL, &i32St, YW_SHELL_P2_TIMEOUT_MS);
    yw_tray__refresh_all(pstApp);
  }
}

static void yw_tray__sni_check_update(dm_io void *pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  const char *apcArgv[] = {"xdg-open", YW_TRAY_RELEASES_URL, NULL};
  if (NULL != pstApp)
  {
    yw_shell_p1_updater_info_st stUpd;
    (void)yw_linux_ipc_updater_cmd(pstApp->pstIpc, (uint16_t)YW_OP_UPDATER_CHECK, &stUpd);
    (void)g_spawn_async(NULL, (gchar **)(uintptr_t)apcArgv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL,
                        NULL, NULL);
  }
}

static void yw_tray__sni_theme_changed(dm_io void *pvUser, dm_in uint8_t bDark)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if (NULL != pstApp)
  {
    yw_tray__apply_theme(pstApp, bDark);
    yw_tray__sync_orb_state(pstApp, 1u);
    yw_tray__refresh_all(pstApp);
  }
}

static void yw_tray__vui_set_lang(dm_io void *pvUser, dm_in uint8_t u8Lang)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if (NULL != pstApp)
  {
    (void)yw_linux_ipc_settings_u8(pstApp->pstIpc, (uint16_t)YW_SUBOP_SETTINGS_VOICE_LANG,
                                   (uint16_t)YW_T_VOICE_LANG, u8Lang);
  }
}

static void yw_tray__vui_cancel(dm_io void *pvUser)
{
  yw_tray__cancel_voice((yw_tray_app_st *)pvUser);
}

static void yw_tray__vui_state_updated(dm_io void *pvUser)
{
  yw_tray__sync_orb_state((yw_tray_app_st *)pvUser, 1u);
}

static void yw_tray__panel_keyint(dm_io void *pvUser, dm_in uint8_t bEn)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if ((NULL != pstApp) && (NULL != pstApp->pstEvdev))
  {
    yw_linux_evdev_set_key_interrupt(pstApp->pstEvdev, 0u != bEn);
  }
}

static void yw_tray__panel_autostart(dm_io void *pvUser, dm_in uint8_t bEn)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if (NULL != pstApp)
  {
    pstApp->bAutostart = bEn;
    yw_tray__refresh_all(pstApp);
  }
}

static void yw_tray__panel_model_updated(dm_io void *pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  yw_tray__sync_orb_state(pstApp, 1u);
  yw_tray__refresh_all(pstApp);
}

/* ==================== 启动同步与守护拉起 ==================== */

static int yw_tray__dir_has_rime_schema(dm_in const char *pcDir)
{
  char acProbe[600];
  int iWr = 0;

  if ((NULL == pcDir) || ('\0' == pcDir[0]))
  {
    return 0;
  }
  iWr = snprintf(acProbe, sizeof(acProbe), "%s/yiwei.schema.yaml", pcDir);
  if ((iWr <= 0) || ((size_t)iWr >= sizeof(acProbe)))
  {
    return 0;
  }
  return (0 == access(acProbe, R_OK)) ? 1 : 0;
}

static int yw_tray__probe_rime_dir(dm_in const char *pcExeDir, dm_out char *pcOut,
                                   dm_in size_t uCap)
{
  const char *pcXdg = getenv("XDG_DATA_HOME");
  const char *pcHome = getenv("HOME");
  char acCand[576];
  int iWr = 0;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return 0;
  }
  pcOut[0] = '\0';
  if ((NULL != pcExeDir) && ('\0' != pcExeDir[0]))
  {
    iWr = snprintf(acCand, sizeof(acCand), "%s/../share/yiwei/rime", pcExeDir);
    if ((iWr > 0) && ((size_t)iWr < sizeof(acCand)) && (0 != yw_tray__dir_has_rime_schema(acCand)))
    {
      (void)snprintf(pcOut, uCap, "%s", acCand);
      return 1;
    }
  }
  if ((NULL != pcXdg) && ('/' == pcXdg[0]))
  {
    iWr = snprintf(acCand, sizeof(acCand), "%s/yiwei/rime", pcXdg);
    if ((iWr > 0) && ((size_t)iWr < sizeof(acCand)) && (0 != yw_tray__dir_has_rime_schema(acCand)))
    {
      (void)snprintf(pcOut, uCap, "%s", acCand);
      return 1;
    }
  }
  if ((NULL != pcHome) && ('/' == pcHome[0]))
  {
    iWr = snprintf(acCand, sizeof(acCand), "%s/.local/share/yiwei/rime", pcHome);
    if ((iWr > 0) && ((size_t)iWr < sizeof(acCand)) && (0 != yw_tray__dir_has_rime_schema(acCand)))
    {
      (void)snprintf(pcOut, uCap, "%s", acCand);
      return 1;
    }
  }
  return 0;
}

static void yw_tray__try_spawn_daemon(dm_in const yw_tray_app_st *pstApp)
{
  char acDir[512];
  char acDaemon[576];
  char acRimeDir[576];
  char *pcSlash = NULL;
  const char *apcArgv[4];
  GSpawnFlags eFlags = G_SPAWN_SEARCH_PATH;
  int bHasRime = 0;

  if ((NULL == pstApp) || ('\0' == pstApp->acSelfExe[0]))
  {
    return;
  }
  acDir[0] = '\0';
  (void)snprintf(acDir, sizeof(acDir), "%s", pstApp->acSelfExe);
  pcSlash = strrchr(acDir, '/');
  apcArgv[0] = "yiwei_d";
  if (NULL != pcSlash)
  {
    *pcSlash = '\0';
    (void)snprintf(acDaemon, sizeof(acDaemon), "%s/yiwei_d", acDir);
    if (0 == access(acDaemon, X_OK))
    {
      apcArgv[0] = acDaemon;
      eFlags = G_SPAWN_DEFAULT;
    }
    bHasRime = yw_tray__probe_rime_dir(acDir, acRimeDir, sizeof(acRimeDir));
  }
  else
  {
    bHasRime = yw_tray__probe_rime_dir(NULL, acRimeDir, sizeof(acRimeDir));
  }
  if (0 != bHasRime)
  {
    apcArgv[1] = "--rime-dir";
    apcArgv[2] = acRimeDir;
    apcArgv[3] = NULL;
  }
  else
  {
    apcArgv[1] = NULL;
  }
  (void)g_spawn_async(NULL, (gchar **)(uintptr_t)apcArgv, NULL, eFlags, NULL, NULL, NULL, NULL);
}

static int yw_tray__sync_initial(dm_io yw_tray_app_st *pstApp)
{
  yw_shell_p1_snapshot_st stSnap;
  if ((NULL == pstApp) || (NULL == pstApp->pstIpc))
  {
    return -1;
  }
  memset(&stSnap, 0, sizeof(stSnap));
  if (DM_PLUG_OK == yw_linux_ipc_sync_snapshot(pstApp->pstIpc, 0u, 300u, &stSnap))
  {
    yw_linux_panel_apply_snapshot(pstApp->pstModel, &stSnap);
    if (NULL != pstApp->pstEvdev)
    {
      yw_linux_evdev_set_config(pstApp->pstEvdev, 0u != stSnap.u8VoiceEnabled, &stSnap.stHotkey, 0);
    }
    yw_tray__sync_orb_state(pstApp, 1u);
    yw_tray__refresh_all(pstApp);
    return 0;
  }
  return -1;
}

static gboolean yw_tray__on_retry_sync(dm_io gpointer pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  if (NULL == pstApp)
  {
    return G_SOURCE_REMOVE;
  }
  if (0 == yw_tray__sync_initial(pstApp))
  {
    pstApp->uRetryTimerId = 0u;
    pstApp->u8SyncRetries = 0u;
    return G_SOURCE_REMOVE;
  }
  pstApp->u8SyncRetries++;
  if (pstApp->u8SyncRetries >= YW_TRAY_SYNC_RETRY_MAX)
  {
    pstApp->uRetryTimerId = 0u;
    return G_SOURCE_REMOVE;
  }
  return G_SOURCE_CONTINUE;
}

static void yw_tray__on_activate(dm_io GApplication *pstGApp, dm_io gpointer pvUser)
{
  yw_tray_app_st *pstApp = (yw_tray_app_st *)pvUser;
  GdkDisplay *pstDisp = NULL;
  yw_linux_ipc_opt_st stIpcOpt;
  yw_tray_sni_cbs_st stSniCbs;
  yw_tray_panel_cbs_st stPanCbs;
  yw_tray_voice_ui_cbs_st stVuiCbs;

  if ((NULL == pstApp) || (NULL != pstApp->pstPanel))
  {
    return;
  }
  g_application_hold(pstGApp);
  pstApp->bHeld = 1u;

  pstDisp = gdk_display_get_default();
  if (NULL != pstDisp)
  {
    pstApp->pstCssProvider = gtk_css_provider_new();
    gtk_style_context_add_provider_for_display(pstDisp, GTK_STYLE_PROVIDER(pstApp->pstCssProvider),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  }
  yw_tray__apply_theme(pstApp, yw_tray__detect_initial_dark());
  {
    GSettingsSchemaSource *pstSrc = g_settings_schema_source_get_default();
    GSettingsSchema *pstSchema =
        (NULL != pstSrc)
            ? g_settings_schema_source_lookup(pstSrc, "org.gnome.desktop.interface", TRUE)
            : NULL;
    if (NULL != pstSchema)
    {
      if (g_settings_schema_has_key(pstSchema, "color-scheme"))
      {
        pstApp->pstThemeSettings = g_settings_new("org.gnome.desktop.interface");
        if (NULL != pstApp->pstThemeSettings)
        {
          pstApp->ulThemeSigId =
              g_signal_connect(pstApp->pstThemeSettings, "changed::color-scheme",
                               G_CALLBACK(yw_tray__on_gsettings_theme), pstApp);
        }
      }
      g_settings_schema_unref(pstSchema);
    }
  }

  pstApp->bAutostart = (0 != yw_linux_autostart_is_enabled(NULL)) ? 1u : 0u;
  memset(&stIpcOpt, 0, sizeof(stIpcOpt));
  stIpcOpt.u8ClientRole = (uint8_t)YW_CLIENT_ROLE_TRAY_PANEL;
  stIpcOpt.stCbs.pfOnFdChanged = yw_tray__on_ipc_fd_changed;
  stIpcOpt.stCbs.pfOnLangChanged = yw_tray__on_lang_changed;
  stIpcOpt.stCbs.pfOnVoiceEvent = yw_tray__on_voice_event;
  stIpcOpt.stCbs.pfOnModelUpdate = yw_tray__on_model_update;
  stIpcOpt.stCbs.pfOnUpdaterUpdate = yw_tray__on_updater_update;
  stIpcOpt.stCbs.pfOnConfigChanged = yw_tray__on_config_changed;
  stIpcOpt.stCbs.pfOnDictChanged = yw_tray__on_dict_changed;
  stIpcOpt.stCbs.pfOnP2State = yw_tray__on_p2_state;
  stIpcOpt.stCbs.pfOnShareEvent = yw_tray__on_share_event;
  stIpcOpt.stCbs.pfOnShareXfer = yw_tray__on_share_xfer;
  stIpcOpt.stCbs.pvUser = pstApp;
  pstApp->pstIpc = yw_linux_ipc_create(&stIpcOpt);

  pstApp->pstCtl = yw_linux_ctl_srv_create(NULL, yw_tray__on_ctl_cmd, pstApp);
  if ((NULL != pstApp->pstCtl) && (yw_linux_ctl_srv_fd(pstApp->pstCtl) >= 0))
  {
    GIOCondition eCond =
        (GIOCondition)(G_IO_IN | G_IO_ERR); /* NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange) */
    pstApp->uCtlWatchId =
        g_unix_fd_add(yw_linux_ctl_srv_fd(pstApp->pstCtl), eCond, yw_tray__on_ctl_fd_ready, pstApp);
  }

  pstApp->pstEvdev = yw_linux_evdev_create(&pstApp->pstModel->stSnap.stHotkey,
                                           yw_tray__on_evdev_action, pstApp);

  memset(&stPanCbs, 0, sizeof(stPanCbs));
  stPanCbs.pfOnKeyInterruptChanged = yw_tray__panel_keyint;
  stPanCbs.pfOnAutostartChanged = yw_tray__panel_autostart;
  stPanCbs.pfOnModelUpdated = yw_tray__panel_model_updated;
  stPanCbs.pvUser = pstApp;
  pstApp->pstPanel = yw_tray_panel_create(pstApp->pstGtkApp, pstApp->pstIpc, pstApp->pstModel,
                                          pstApp->acSelfExe, &stPanCbs);

  pstApp->pstP2Bridge = yw_tray_p2_bridge_create(pstApp->pstIpc, pstApp->acSelfExe);
  if ((NULL != pstApp->pstPanel) && (NULL != pstApp->pstP2Bridge))
  {
    yw_tray_p2_ext_cbs_st stP2ExtCbs;
    yw_tray_p2_bridge_fill_ext_cbs(pstApp->pstP2Bridge, &stP2ExtCbs);
    yw_tray_panel_set_p2_ext_cbs(pstApp->pstPanel, &stP2ExtCbs);
  }

  memset(&stVuiCbs, 0, sizeof(stVuiCbs));
  stVuiCbs.pfOnSetVoiceLang = yw_tray__vui_set_lang;
  stVuiCbs.pfOnCancelVoice = yw_tray__vui_cancel;
  stVuiCbs.pfOnStateUpdated = yw_tray__vui_state_updated;
  stVuiCbs.pvUser = pstApp;
  pstApp->pstVoiceUi = yw_tray_voice_ui_create(pstApp->pstGtkApp, pstApp->pstModel, &stVuiCbs);

  memset(&stSniCbs, 0, sizeof(stSniCbs));
  stSniCbs.pfOnActivate = yw_tray__sni_activate;
  stSniCbs.pfOnToggleLang = yw_tray__sni_toggle_lang;
  stSniCbs.pfOnToggleVoice = yw_tray__sni_toggle_voice;
  stSniCbs.pfOnCopyDraft = yw_tray__sni_copy_draft;
  stSniCbs.pfOnClearDrafts = yw_tray__sni_clear_drafts;
  stSniCbs.pfOnToggleAutostart = yw_tray__sni_toggle_autostart;
  stSniCbs.pfOnCheckUpdate = yw_tray__sni_check_update;
  stSniCbs.pfOnThemeChanged = yw_tray__sni_theme_changed;
  stSniCbs.pfOnQuit = yw_tray__request_quit;
  stSniCbs.pvUser = pstApp;
  pstApp->pstSni = yw_tray_sni_create(&stSniCbs, NULL);
  yw_tray__setup_ext_monitors(pstApp);

  pstApp->uSigIntId = g_unix_signal_add(SIGINT, yw_tray__on_sigint, pstApp);
  pstApp->uSigTermId = g_unix_signal_add(SIGTERM, yw_tray__on_sigterm, pstApp);

  if (0 != yw_tray__sync_initial(pstApp))
  {
    yw_tray__try_spawn_daemon(pstApp);
    pstApp->u8SyncRetries = 0u;
    pstApp->uRetryTimerId = g_timeout_add(YW_TRAY_SYNC_RETRY_MS, yw_tray__on_retry_sync, pstApp);
  }
  yw_tray__refresh_all(pstApp);
  if (0u != pstApp->bShowToolboxOnStart)
  {
    yw_tray_panel_show_tab(pstApp->pstPanel, YW_LNX_TAB_FILE_SHARE, 0u);
  }
  else if (0u != pstApp->bShowPanelOnStart)
  {
    yw_tray_panel_show_tab(pstApp->pstPanel, YW_LNX_TAB_IME_VOICE, 0u);
  }
}

static void yw_tray__cleanup(dm_io yw_tray_app_st *pstApp)
{
  if (NULL == pstApp)
  {
    return;
  }
  if (0u != pstApp->uRetryTimerId)
  {
    (void)g_source_remove(pstApp->uRetryTimerId);
    pstApp->uRetryTimerId = 0u;
  }
  if (0u != pstApp->uSigIntId)
  {
    (void)g_source_remove(pstApp->uSigIntId);
    pstApp->uSigIntId = 0u;
  }
  if (0u != pstApp->uSigTermId)
  {
    (void)g_source_remove(pstApp->uSigTermId);
    pstApp->uSigTermId = 0u;
  }
  if (0u != pstApp->uIpcWatchId)
  {
    (void)g_source_remove(pstApp->uIpcWatchId);
    pstApp->uIpcWatchId = 0u;
  }
  if (0u != pstApp->uCtlWatchId)
  {
    (void)g_source_remove(pstApp->uCtlWatchId);
    pstApp->uCtlWatchId = 0u;
  }
  if (NULL != pstApp->pstExtActiveMon)
  {
    if (0u != pstApp->ulExtMonSigId)
    {
      g_signal_handler_disconnect(pstApp->pstExtActiveMon, pstApp->ulExtMonSigId);
      pstApp->ulExtMonSigId = 0u;
    }
    (void)g_file_monitor_cancel(pstApp->pstExtActiveMon);
    g_object_unref(pstApp->pstExtActiveMon);
    pstApp->pstExtActiveMon = NULL;
  }
  if (NULL != pstApp->pstSessionBus)
  {
    if (0u != pstApp->uExtStatusSubId)
    {
      g_dbus_connection_signal_unsubscribe(pstApp->pstSessionBus, pstApp->uExtStatusSubId);
      pstApp->uExtStatusSubId = 0u;
    }
    g_object_unref(pstApp->pstSessionBus);
    pstApp->pstSessionBus = NULL;
  }
  {
    /* 退出前擦空 copy_full_text 并落盘 visible:false，避免敏感草稿残留在磁盘 */
    yw_tray_orb_state_st stExitOrb;
    memset(&stExitOrb, 0, sizeof(stExitOrb));
    stExitOrb.bVisible = 0u;
    stExitOrb.pcCopyFullText = "";
    (void)yw_tray_p2_bridge_write_orb_state(&stExitOrb);
  }
  yw_linux_evdev_destroy(pstApp->pstEvdev);
  pstApp->pstEvdev = NULL;
  yw_tray_sni_destroy(pstApp->pstSni);
  pstApp->pstSni = NULL;
  yw_tray_voice_ui_destroy(pstApp->pstVoiceUi);
  pstApp->pstVoiceUi = NULL;
  yw_tray_panel_destroy(pstApp->pstPanel);
  pstApp->pstPanel = NULL;
  yw_tray_p2_bridge_destroy(pstApp->pstP2Bridge);
  pstApp->pstP2Bridge = NULL;
  yw_linux_ctl_srv_destroy(pstApp->pstCtl);
  pstApp->pstCtl = NULL;
  yw_linux_ipc_destroy(pstApp->pstIpc);
  pstApp->pstIpc = NULL;
  if (NULL != pstApp->pstThemeSettings)
  {
    if (0u != pstApp->ulThemeSigId)
    {
      g_signal_handler_disconnect(pstApp->pstThemeSettings, pstApp->ulThemeSigId);
      pstApp->ulThemeSigId = 0u;
    }
    g_object_unref(pstApp->pstThemeSettings);
    pstApp->pstThemeSettings = NULL;
  }
  if (NULL != pstApp->pstCssProvider)
  {
    GdkDisplay *pstDisp = gdk_display_get_default();
    if (NULL != pstDisp)
    {
      gtk_style_context_remove_provider_for_display(pstDisp,
                                                    GTK_STYLE_PROVIDER(pstApp->pstCssProvider));
    }
    g_object_unref(pstApp->pstCssProvider);
    pstApp->pstCssProvider = NULL;
  }
  if (NULL != pstApp->pstModel)
  {
    yw_linux_panel_fini(pstApp->pstModel); /* 安全擦零 5 条内存防丢语音草稿 */
    free(pstApp->pstModel);
    pstApp->pstModel = NULL;
  }
  if (pstApp->iLockFd >= 0)
  {
    (void)flock(pstApp->iLockFd, LOCK_UN);
    (void)close(pstApp->iLockFd);
    pstApp->iLockFd = -1;
  }
}

static int yw_tray__acquire_lock(dm_out int *piFdOut)
{
  const char *pcRun = getenv("XDG_RUNTIME_DIR");
  char acLock[256];
  int iFd = -1;

  *piFdOut = -1;
  if ((NULL != pcRun) && ('/' == pcRun[0]))
  {
    (void)snprintf(acLock, sizeof(acLock), "%s/yiwei-tray.lock", pcRun);
  }
  else
  {
    (void)snprintf(acLock, sizeof(acLock), "/tmp/yiwei-tray-%lu.lock", (unsigned long)geteuid());
  }
  iFd = open(acLock, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
  if (iFd < 0)
  {
    return -1;
  }
  if (0 != flock(iFd, LOCK_EX | LOCK_NB))
  {
    (void)close(iFd);
    return 1; /* 已有单实例在运行 */
  }
  *piFdOut = iFd;
  return 0;
}

int main(dm_in int iArgc, dm_in char **ppcArgv)
{
  yw_tray_app_st *pstApp = NULL;
  int iLockRc = 0;
  int iRc = 0;
  int iIdx = 1;
  ssize_t nExe = 0;

  pstApp = (yw_tray_app_st *)calloc(1u, sizeof(*pstApp));
  if (NULL == pstApp)
  {
    return 1;
  }
  pstApp->iLockFd = -1;
  for (iIdx = 1; iIdx < iArgc; iIdx++)
  {
    if (0 == strcmp(ppcArgv[iIdx], "--show-panel"))
    {
      pstApp->bShowPanelOnStart = 1u;
    }
    else if (0 == strcmp(ppcArgv[iIdx], "--show-toolbox"))
    {
      pstApp->bShowToolboxOnStart = 1u;
    }
  }

  iLockRc = yw_tray__acquire_lock(&pstApp->iLockFd);
  if (1 == iLockRc)
  {
    char acReply[64];
    (void)yw_linux_ctl_send_cmd(NULL, "panel", acReply, sizeof(acReply),
                                YW_LNX_CTL_DEFAULT_TIMEOUT_MS);
    free(pstApp);
    return 0;
  }
  if (0 != iLockRc)
  {
    free(pstApp);
    return 1;
  }

  nExe = readlink("/proc/self/exe", pstApp->acSelfExe, sizeof(pstApp->acSelfExe) - 1u);
  if (nExe > 0)
  {
    pstApp->acSelfExe[nExe] = '\0';
  }
  pstApp->pstModel = (yw_linux_panel_model_st *)calloc(1u, sizeof(*pstApp->pstModel));
  if (NULL == pstApp->pstModel)
  {
    yw_tray__cleanup(pstApp);
    free(pstApp);
    return 1;
  }
  yw_linux_panel_init(pstApp->pstModel);

  pstApp->pstGtkApp = gtk_application_new(YW_TRAY_APP_ID, G_APPLICATION_NON_UNIQUE);
  (void)g_signal_connect(pstApp->pstGtkApp, "activate", G_CALLBACK(yw_tray__on_activate), pstApp);
  iRc = g_application_run(G_APPLICATION(pstApp->pstGtkApp), 0, NULL);

  {
    uint8_t bRestart = pstApp->bRestartRequested;
    char acRestartExe[512];
    (void)snprintf(acRestartExe, sizeof(acRestartExe), "%s", pstApp->acSelfExe);
    yw_tray__cleanup(pstApp);
    g_object_unref(pstApp->pstGtkApp);
    free(pstApp);
    if ((0u != bRestart) && ('\0' != acRestartExe[0]))
    {
      char *apcRestartArgv[2];
      apcRestartArgv[0] = acRestartExe;
      apcRestartArgv[1] = NULL;
      (void)execv(acRestartExe, apcRestartArgv);
    }
  }
  return iRc;
}
