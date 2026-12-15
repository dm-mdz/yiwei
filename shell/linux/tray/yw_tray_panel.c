/**
 ******************************************************************************
 * @file    yw_tray_panel.c
 * @brief   GTK4 312px 双页签面板宿主与页签 1（语音与输入、GPU 探测、500 热词、异步 libsecret 与 GTask 测速）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_tray_panel.h"
#include "yw_linux_autostart.h"
#include "yw_shell_brand.h"
#include "yw_tray_panel_p2.h"

#ifdef YW_HAVE_LIBSECRET
#include <libsecret/secret.h>
#endif

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define YW_PAN_PROBE_TIMEOUT_MS 2500

typedef struct yw_pan_probe_arg
{
  char acUrl[YW_SHELL_REMOTE_ASR_URL_MAX];
} yw_pan_probe_arg_st;

typedef struct yw_pan_probe_res
{
  int iOk;
  uint32_t u32RttMs;
  char acMsg[320];
} yw_pan_probe_res_st;

typedef struct yw_pan_secret_ctx
{
  yw_tray_panel_t *pstPan;
  yw_shell_remote_asr_cfg_st stCfg;
  char acJsonPath[512];
} yw_pan_secret_ctx_st;

struct yw_tray_panel
{
  GtkApplication *pstApp;
  yw_linux_ipc_t *pstIpc;
  yw_linux_panel_model_st *pstModel;
  yw_tray_panel_cbs_st stCbs;
  GCancellable *pstCancel;
  yw_tray_panel_p2_t *pstP2;
  char acSelfExe[512];
  yw_shell_p1_audio_dev_list_st stAudioDevs;
  uint8_t bRefreshing;
  uint8_t bKeyInterrupt;
  uint8_t bAutostart;
  uint8_t u8Pad;
  GtkWidget *pstWin;
  GtkWidget *pstBtnTab1;
  GtkWidget *pstBtnTab2;
  GtkWidget *pstStack;
  GtkWidget *pstBtnLang;
  GtkWidget *pstBtnDict;
  GtkWidget *pstSwVoice;
  GtkWidget *pstSwFloatBtn;
  GtkWidget *pstSwKeyInt;
  GtkWidget *pstLblHotkey;
  GtkWidget *pstLblEvdev;
  GtkWidget *apstBtnVoiceLang[3];
  GtkWidget *pstDdMic;
  GtkWidget *pstLblGpu;
  GtkWidget *pstDdIdleMin;
  GtkWidget *pstLblTamper;
  GtkWidget *pstBoxModels;
  GtkWidget *pstEntryHw;
  GtkWidget *pstLblHwCount;
  GtkWidget *pstBoxHotwords;
  GtkWidget *pstExpRem;
  GtkWidget *pstSwRemoteEn;
  GtkWidget *pstEntryRemUrl;
  GtkWidget *pstEntryRemModel;
  GtkWidget *pstEntryRemPartial;
  GtkWidget *pstEntryRemTimeout;
  GtkWidget *pstSwRemFallback;
  GtkWidget *pstEntryRemKey;
  GtkWidget *pstLblRemStatus;
  GtkWidget *pstSwAutostart;
};

static const char s_acTrayCssLight[] =
    "window.yw-panel-win, window.yw-panel-win:backdrop { background-color: " YW_SHELL_CSS_PAPER "; "
    "color: " YW_SHELL_CSS_INK "; }"
    "window.yw-panel-win.csd { border-radius: 12px; border: 1px solid " YW_SHELL_CSS_LIGHT_BORDER "; }"
    "window.yw-panel-win .titlebar, window.yw-panel-win .titlebar:backdrop, "
    "window.yw-panel-win .yw-topbar, window.yw-panel-win .yw-topbar:backdrop { "
    "background-color: " YW_SHELL_CSS_PAPER "; background-image: none; border: none; box-shadow: none; "
    "min-height: 0; padding: 10px 10px 4px 10px; }"
    "window.yw-panel-win .yw-tab-bar { background-color: " YW_SHELL_CSS_WARM_GRAY "; border: 1px solid " YW_SHELL_CSS_LIGHT_BORDER "; "
    "border-radius: 9px; padding: 2px; }"
    "window.yw-panel-win button.yw-tab-btn { background-image: none; background-color: transparent; "
    "color: " YW_SHELL_CSS_LIGHT_MUTED "; border: none; border-radius: 7px; padding: 5px 8px; min-height: 24px; "
    "font-size: 12.5px; font-weight: 500; box-shadow: none; outline: none; }"
    "window.yw-panel-win button.yw-tab-btn label { color: " YW_SHELL_CSS_LIGHT_MUTED "; }"
    "window.yw-panel-win button.yw-tab-btn:hover { background-color: " YW_SHELL_CSS_LIGHT_HOVER "; color: " YW_SHELL_CSS_INK "; }"
    "window.yw-panel-win button.yw-tab-btn:hover label { color: " YW_SHELL_CSS_INK "; }"
    "window.yw-panel-win button.yw-tab-btn.yw-tab-active, "
    "window.yw-panel-win button.yw-tab-btn.yw-tab-active:hover { background-color: " YW_SHELL_CSS_INK "; "
    "color: " YW_SHELL_CSS_PAPER "; font-weight: 600; }"
    "window.yw-panel-win button.yw-tab-btn.yw-tab-active label { color: " YW_SHELL_CSS_PAPER "; }"
    "window.yw-panel-win button.yw-close-btn { background-image: none; background-color: transparent; "
    "color: " YW_SHELL_CSS_LIGHT_MUTED "; border: none; border-radius: 7px; min-width: 26px; min-height: 26px; "
    "padding: 0; font-size: 14px; font-weight: 500; box-shadow: none; outline: none; }"
    "window.yw-panel-win button.yw-close-btn:hover { background-color: " YW_SHELL_CSS_LIGHT_HOVER "; color: " YW_SHELL_CSS_INK "; }"
    "window.yw-panel-win label { color: " YW_SHELL_CSS_INK "; font-size: 13px; }"
    "window.yw-panel-win label.yw-section-title { color: " YW_SHELL_CSS_LIGHT_MUTED "; font-size: 11px; "
    "font-weight: 600; }"
    "window.yw-panel-win label.yw-row-title { color: " YW_SHELL_CSS_INK "; font-size: 13px; font-weight: 500; }"
    "window.yw-panel-win label.yw-muted { color: " YW_SHELL_CSS_LIGHT_MUTED "; font-size: 11.5px; }"
    "window.yw-panel-win label.yw-mono { font-family: monospace; font-size: 12.5px; "
    "font-weight: 600; color: " YW_SHELL_CSS_INK "; }"
    "window.yw-panel-win .yw-card { background-color: " YW_SHELL_CSS_WARM_GRAY "; border: 1px solid " YW_SHELL_CSS_LIGHT_BORDER "; "
    "border-radius: 10px; padding: 10px 11px; }"
    "window.yw-panel-win separator.yw-sep { min-height: 1px; background-color: " YW_SHELL_CSS_LIGHT_BORDER "; "
    "margin: 2px 0; }"
    "window.yw-panel-win .yw-seg-group { background-color: " YW_SHELL_CSS_PAPER "; border: 1px solid " YW_SHELL_CSS_LIGHT_BORDER "; "
    "border-radius: 7px; padding: 2px; }"
    "window.yw-panel-win button.yw-seg-btn { background-image: none; background-color: transparent; "
    "color: " YW_SHELL_CSS_INK "; border: none; border-radius: 5px; min-width: 40px; min-height: 22px; "
    "padding: 2px 8px; font-size: 12px; font-weight: 500; box-shadow: none; outline: none; }"
    "window.yw-panel-win button.yw-seg-btn:hover { background-color: " YW_SHELL_CSS_LIGHT_HOVER "; }"
    "window.yw-panel-win button.yw-seg-btn.yw-seg-active, "
    "window.yw-panel-win button.yw-seg-btn.yw-seg-active:hover { background-color: " YW_SHELL_CSS_INK "; "
    "color: " YW_SHELL_CSS_PAPER "; font-weight: 600; }"
    "window.yw-panel-win button.yw-seg-btn.yw-seg-active label { color: " YW_SHELL_CSS_PAPER "; }"
    "window.yw-panel-win switch, window.yw-panel-win switch:backdrop { min-width: 36px; "
    "min-height: 20px; padding: 2px; margin: 0; border: none; border-radius: 10px; "
    "background-image: none; background-color: #CCCBC6; box-shadow: none; outline: none; "
    "color: transparent; transition: background-color 140ms ease; }"
    "window.yw-panel-win switch:checked, window.yw-panel-win switch:checked:backdrop { "
    "background-image: none; background-color: " YW_SHELL_CSS_REED_GOLD "; box-shadow: none; }"
    "window.yw-panel-win switch:focus, window.yw-panel-win switch:focus-visible { "
    "outline: none; outline-width: 0; box-shadow: none; }"
    "window.yw-panel-win switch > slider, window.yw-panel-win switch:checked > slider, "
    "window.yw-panel-win switch:backdrop > slider { min-width: 16px; min-height: 16px; "
    "margin: 0; padding: 0; border: none; border-radius: 999px; background-image: none; "
    "background-color: " YW_SHELL_CSS_PAPER "; box-shadow: 0 1px 2px rgba(0, 0, 0, 0.18); }"
    "window.yw-panel-win switch > image { opacity: 0; min-width: 0; min-height: 0; "
    "color: transparent; }"
    "window.yw-panel-win button { background-image: none; background-color: " YW_SHELL_CSS_PAPER "; "
    "color: " YW_SHELL_CSS_INK "; border: 1px solid " YW_SHELL_CSS_LIGHT_BORDER "; border-radius: 7px; padding: 4px 10px; "
    "min-height: 26px; font-size: 12.5px; box-shadow: none; outline: none; }"
    "window.yw-panel-win button:hover { background-color: " YW_SHELL_CSS_LIGHT_HOVER "; }"
    "window.yw-panel-win button:active { background-color: #E8E7E1; }"
    "window.yw-panel-win button:focus, window.yw-panel-win button:focus-visible { "
    "outline: none; outline-width: 0; box-shadow: none; }"
    "window.yw-panel-win button:disabled { background-color: " YW_SHELL_CSS_WARM_GRAY "; color: #9A9B9E; "
    "border-color: " YW_SHELL_CSS_LIGHT_BORDER "; }"
    "window.yw-panel-win button:disabled label { color: #9A9B9E; }"
    "window.yw-panel-win button.yw-btn-primary { background-color: " YW_SHELL_CSS_INK "; color: " YW_SHELL_CSS_PAPER "; "
    "border-color: " YW_SHELL_CSS_INK "; font-weight: 600; }"
    "window.yw-panel-win button.yw-btn-primary label { color: " YW_SHELL_CSS_PAPER "; }"
    "window.yw-panel-win button.yw-btn-primary:hover { background-color: #303030; }"
    "window.yw-panel-win button.yw-btn-danger { color: " YW_SHELL_CSS_DANGER "; }"
    "window.yw-panel-win button.yw-btn-danger label { color: " YW_SHELL_CSS_DANGER "; }"
    "window.yw-panel-win button.yw-btn-danger:hover { background-color: #FDF1EE; "
    "border-color: #E8C4BC; }"
    "window.yw-panel-win entry, window.yw-panel-win passwordentry { background-image: none; "
    "background-color: " YW_SHELL_CSS_PAPER "; color: " YW_SHELL_CSS_INK "; border: 1px solid " YW_SHELL_CSS_LIGHT_BORDER "; border-radius: 7px; "
    "padding: 3px 8px; min-height: 28px; caret-color: " YW_SHELL_CSS_INK "; box-shadow: none; outline: none; }"
    "window.yw-panel-win entry:focus-within, window.yw-panel-win passwordentry:focus-within { "
    "border-color: " YW_SHELL_CSS_INK "; box-shadow: none; outline: none; }"
    "window.yw-panel-win entry text, window.yw-panel-win passwordentry text { "
    "background: transparent; border: none; color: " YW_SHELL_CSS_INK "; }"
    "window.yw-panel-win entry selection, window.yw-panel-win passwordentry selection { "
    "background-color: " YW_SHELL_CSS_INK "; color: " YW_SHELL_CSS_PAPER "; }"
    "window.yw-panel-win dropdown > button { background-image: none; background-color: " YW_SHELL_CSS_PAPER "; "
    "color: " YW_SHELL_CSS_INK "; border: 1px solid " YW_SHELL_CSS_LIGHT_BORDER "; border-radius: 7px; padding: 3px 8px; "
    "min-height: 26px; box-shadow: none; outline: none; }"
    "window.yw-panel-win dropdown > button:hover { background-color: " YW_SHELL_CSS_LIGHT_HOVER "; }"
    "window.yw-panel-win popover > contents { background-color: " YW_SHELL_CSS_PAPER "; color: " YW_SHELL_CSS_INK "; "
    "border: 1px solid " YW_SHELL_CSS_LIGHT_BORDER "; border-radius: 8px; box-shadow: 0 4px 14px rgba(0, 0, 0, 0.12); }"
    "window.yw-panel-win popover label { color: " YW_SHELL_CSS_INK "; }"
    "window.yw-panel-win popover listview { background-color: " YW_SHELL_CSS_PAPER "; color: " YW_SHELL_CSS_INK "; }"
    "window.yw-panel-win popover listview > row { color: " YW_SHELL_CSS_INK "; border-radius: 5px; }"
    "window.yw-panel-win popover listview > row:hover { background-color: " YW_SHELL_CSS_LIGHT_HOVER "; }"
    "window.yw-panel-win popover listview > row:selected { background-color: " YW_SHELL_CSS_INK "; "
    "color: " YW_SHELL_CSS_PAPER "; }"
    "window.yw-panel-win popover listview > row:selected label { color: " YW_SHELL_CSS_PAPER "; }"
    "window.yw-panel-win expander > title { color: " YW_SHELL_CSS_INK "; font-weight: 600; font-size: 12.5px; "
    "border-radius: 6px; padding: 3px 4px; outline: none; }"
    "window.yw-panel-win expander > title:hover { background-color: " YW_SHELL_CSS_LIGHT_HOVER "; }"
    "window.yw-panel-win expander > title label { color: " YW_SHELL_CSS_INK "; font-weight: 600; }"
    "window.yw-panel-win scrolledwindow { background-color: transparent; }"
    "window.yw-panel-win scrollbar trough { background-color: transparent; border: none; }"
    "window.yw-panel-win scrollbar slider { background-color: #CCCBC6; border-radius: 999px; "
    "min-width: 4px; min-height: 24px; }"
    "window.yw-panel-win label.yw-alert-banner, .yw-alert-banner { background-color: " YW_SHELL_CSS_DANGER "; "
    "color: " YW_SHELL_CSS_PAPER "; padding: 6px 8px; border-radius: 6px; }"
    ".yw-gold-progress progress { background-color: " YW_SHELL_CSS_REED_GOLD "; min-height: 4px; border-radius: 2px; }"
    ".yw-gold-progress trough { background-color: " YW_SHELL_CSS_LIGHT_BORDER "; min-height: 4px; border-radius: 2px; }"
    "window.yw-voice-win { background-color: transparent; }"
    ".yw-voice-card { background-color: " YW_SHELL_CSS_PAPER "; color: " YW_SHELL_CSS_INK "; border: 1px solid " YW_SHELL_CSS_LIGHT_BORDER "; "
    "border-radius: 10px; padding: 6px 10px; }"
    ".yw-voice-text { color: " YW_SHELL_CSS_INK "; font-weight: 600; }"
    ".yw-voice-hint { color: " YW_SHELL_CSS_LIGHT_MUTED "; font-size: 11px; }";

static const char s_acTrayCssDark[] =
    "window.yw-panel-win, window.yw-panel-win:backdrop { background-color: " YW_SHELL_CSS_DARK_BG "; "
    "color: " YW_SHELL_CSS_DARK_TEXT "; }"
    "window.yw-panel-win.csd { border-radius: 12px; border: 1px solid " YW_SHELL_CSS_DARK_BORDER "; }"
    "window.yw-panel-win .titlebar, window.yw-panel-win .titlebar:backdrop, "
    "window.yw-panel-win .yw-topbar, window.yw-panel-win .yw-topbar:backdrop { "
    "background-color: " YW_SHELL_CSS_DARK_BG "; background-image: none; border: none; box-shadow: none; "
    "min-height: 0; padding: 10px 10px 4px 10px; }"
    "window.yw-panel-win .yw-tab-bar { background-color: " YW_SHELL_CSS_DARK_CARD "; border: 1px solid " YW_SHELL_CSS_DARK_BORDER "; "
    "border-radius: 9px; padding: 2px; }"
    "window.yw-panel-win button.yw-tab-btn { background-image: none; background-color: transparent; "
    "color: " YW_SHELL_CSS_DARK_MUTED "; border: none; border-radius: 7px; padding: 5px 8px; min-height: 24px; "
    "font-size: 12.5px; font-weight: 500; box-shadow: none; outline: none; }"
    "window.yw-panel-win button.yw-tab-btn label { color: " YW_SHELL_CSS_DARK_MUTED "; }"
    "window.yw-panel-win button.yw-tab-btn:hover { background-color: " YW_SHELL_CSS_DARK_HOVER "; color: " YW_SHELL_CSS_DARK_TEXT "; }"
    "window.yw-panel-win button.yw-tab-btn:hover label { color: " YW_SHELL_CSS_DARK_TEXT "; }"
    "window.yw-panel-win button.yw-tab-btn.yw-tab-active, "
    "window.yw-panel-win button.yw-tab-btn.yw-tab-active:hover { background-color: " YW_SHELL_CSS_REED_GOLD "; "
    "color: " YW_SHELL_CSS_DARK_ON_GOLD "; font-weight: 600; }"
    "window.yw-panel-win button.yw-tab-btn.yw-tab-active label { color: " YW_SHELL_CSS_DARK_ON_GOLD "; }"
    "window.yw-panel-win button.yw-close-btn { background-image: none; background-color: transparent; "
    "color: " YW_SHELL_CSS_DARK_MUTED "; border: none; border-radius: 7px; min-width: 26px; min-height: 26px; "
    "padding: 0; font-size: 14px; font-weight: 500; box-shadow: none; outline: none; }"
    "window.yw-panel-win button.yw-close-btn:hover { background-color: " YW_SHELL_CSS_DARK_HOVER "; color: " YW_SHELL_CSS_DARK_TEXT "; }"
    "window.yw-panel-win label { color: " YW_SHELL_CSS_DARK_TEXT "; font-size: 13px; }"
    "window.yw-panel-win label.yw-section-title { color: " YW_SHELL_CSS_DARK_MUTED "; font-size: 11px; "
    "font-weight: 600; }"
    "window.yw-panel-win label.yw-row-title { color: " YW_SHELL_CSS_DARK_TEXT "; font-size: 13px; font-weight: 500; }"
    "window.yw-panel-win label.yw-muted { color: " YW_SHELL_CSS_DARK_MUTED "; font-size: 11.5px; }"
    "window.yw-panel-win label.yw-mono { font-family: monospace; font-size: 12.5px; "
    "font-weight: 600; color: " YW_SHELL_CSS_DARK_TEXT "; }"
    "window.yw-panel-win .yw-card { background-color: " YW_SHELL_CSS_DARK_CARD "; border: 1px solid " YW_SHELL_CSS_DARK_BORDER "; "
    "border-radius: 10px; padding: 10px 11px; }"
    "window.yw-panel-win separator.yw-sep { min-height: 1px; background-color: " YW_SHELL_CSS_DARK_BORDER "; "
    "margin: 2px 0; }"
    "window.yw-panel-win .yw-seg-group { background-color: " YW_SHELL_CSS_DARK_BG "; border: 1px solid " YW_SHELL_CSS_DARK_BORDER "; "
    "border-radius: 7px; padding: 2px; }"
    "window.yw-panel-win button.yw-seg-btn { background-image: none; background-color: transparent; "
    "color: " YW_SHELL_CSS_DARK_TEXT "; border: none; border-radius: 5px; min-width: 40px; min-height: 22px; "
    "padding: 2px 8px; font-size: 12px; font-weight: 500; box-shadow: none; outline: none; }"
    "window.yw-panel-win button.yw-seg-btn:hover { background-color: " YW_SHELL_CSS_DARK_HOVER "; }"
    "window.yw-panel-win button.yw-seg-btn.yw-seg-active, "
    "window.yw-panel-win button.yw-seg-btn.yw-seg-active:hover { background-color: " YW_SHELL_CSS_REED_GOLD "; "
    "color: " YW_SHELL_CSS_DARK_ON_GOLD "; font-weight: 600; }"
    "window.yw-panel-win button.yw-seg-btn.yw-seg-active label { color: " YW_SHELL_CSS_DARK_ON_GOLD "; }"
    "window.yw-panel-win switch, window.yw-panel-win switch:backdrop { min-width: 36px; "
    "min-height: 20px; padding: 2px; margin: 0; border: none; border-radius: 10px; "
    "background-image: none; background-color: #52585C; box-shadow: none; outline: none; "
    "color: transparent; transition: background-color 140ms ease; }"
    "window.yw-panel-win switch:checked, window.yw-panel-win switch:checked:backdrop { "
    "background-image: none; background-color: " YW_SHELL_CSS_REED_GOLD "; box-shadow: none; }"
    "window.yw-panel-win switch:focus, window.yw-panel-win switch:focus-visible { "
    "outline: none; outline-width: 0; box-shadow: none; }"
    "window.yw-panel-win switch > slider, window.yw-panel-win switch:checked > slider, "
    "window.yw-panel-win switch:backdrop > slider { min-width: 16px; min-height: 16px; "
    "margin: 0; padding: 0; border: none; border-radius: 999px; background-image: none; "
    "background-color: " YW_SHELL_CSS_PAPER "; box-shadow: 0 1px 2px rgba(0, 0, 0, 0.28); }"
    "window.yw-panel-win switch > image { opacity: 0; min-width: 0; min-height: 0; "
    "color: transparent; }"
    "window.yw-panel-win button { background-image: none; background-color: " YW_SHELL_CSS_DARK_BG "; "
    "color: " YW_SHELL_CSS_DARK_TEXT "; border: 1px solid " YW_SHELL_CSS_DARK_BORDER "; border-radius: 7px; padding: 4px 10px; "
    "min-height: 26px; font-size: 12.5px; box-shadow: none; outline: none; }"
    "window.yw-panel-win button:hover { background-color: " YW_SHELL_CSS_DARK_HOVER "; }"
    "window.yw-panel-win button:active { background-color: #404A50; }"
    "window.yw-panel-win button:focus, window.yw-panel-win button:focus-visible { "
    "outline: none; outline-width: 0; box-shadow: none; }"
    "window.yw-panel-win button:disabled { background-color: #2B3135; color: #757D82; "
    "border-color: #383F43; }"
    "window.yw-panel-win button:disabled label { color: #757D82; }"
    "window.yw-panel-win button.yw-btn-primary { background-color: " YW_SHELL_CSS_REED_GOLD "; color: " YW_SHELL_CSS_DARK_ON_GOLD "; "
    "border-color: " YW_SHELL_CSS_REED_GOLD "; font-weight: 600; }"
    "window.yw-panel-win button.yw-btn-primary label { color: " YW_SHELL_CSS_DARK_ON_GOLD "; }"
    "window.yw-panel-win button.yw-btn-primary:hover { background-color: #E0A804; }"
    "window.yw-panel-win button.yw-btn-danger { color: " YW_SHELL_CSS_DANGER_DARK "; }"
    "window.yw-panel-win button.yw-btn-danger label { color: " YW_SHELL_CSS_DANGER_DARK "; }"
    "window.yw-panel-win button.yw-btn-danger:hover { background-color: #3E2727; "
    "border-color: #6B3C3A; }"
    "window.yw-panel-win entry, window.yw-panel-win passwordentry { background-image: none; "
    "background-color: " YW_SHELL_CSS_DARK_BG "; color: " YW_SHELL_CSS_DARK_TEXT "; border: 1px solid " YW_SHELL_CSS_DARK_BORDER "; border-radius: 7px; "
    "padding: 3px 8px; min-height: 28px; caret-color: " YW_SHELL_CSS_DARK_TEXT "; box-shadow: none; outline: none; }"
    "window.yw-panel-win entry:focus-within, window.yw-panel-win passwordentry:focus-within { "
    "border-color: " YW_SHELL_CSS_REED_GOLD "; box-shadow: none; outline: none; }"
    "window.yw-panel-win entry text, window.yw-panel-win passwordentry text { "
    "background: transparent; border: none; color: " YW_SHELL_CSS_DARK_TEXT "; }"
    "window.yw-panel-win entry selection, window.yw-panel-win passwordentry selection { "
    "background-color: " YW_SHELL_CSS_REED_GOLD "; color: " YW_SHELL_CSS_DARK_ON_GOLD "; }"
    "window.yw-panel-win dropdown > button { background-image: none; background-color: " YW_SHELL_CSS_DARK_BG "; "
    "color: " YW_SHELL_CSS_DARK_TEXT "; border: 1px solid " YW_SHELL_CSS_DARK_BORDER "; border-radius: 7px; padding: 3px 8px; "
    "min-height: 26px; box-shadow: none; outline: none; }"
    "window.yw-panel-win dropdown > button:hover { background-color: " YW_SHELL_CSS_DARK_HOVER "; }"
    "window.yw-panel-win popover > contents { background-color: " YW_SHELL_CSS_DARK_CARD "; color: " YW_SHELL_CSS_DARK_TEXT "; "
    "border: 1px solid " YW_SHELL_CSS_DARK_BORDER "; border-radius: 8px; box-shadow: 0 4px 16px rgba(0, 0, 0, 0.36); }"
    "window.yw-panel-win popover label { color: " YW_SHELL_CSS_DARK_TEXT "; }"
    "window.yw-panel-win popover listview { background-color: " YW_SHELL_CSS_DARK_CARD "; color: " YW_SHELL_CSS_DARK_TEXT "; }"
    "window.yw-panel-win popover listview > row { color: " YW_SHELL_CSS_DARK_TEXT "; border-radius: 5px; }"
    "window.yw-panel-win popover listview > row:hover { background-color: " YW_SHELL_CSS_DARK_HOVER "; }"
    "window.yw-panel-win popover listview > row:selected { background-color: " YW_SHELL_CSS_REED_GOLD "; "
    "color: " YW_SHELL_CSS_DARK_ON_GOLD "; }"
    "window.yw-panel-win popover listview > row:selected label { color: " YW_SHELL_CSS_DARK_ON_GOLD "; }"
    "window.yw-panel-win expander > title { color: " YW_SHELL_CSS_DARK_TEXT "; font-weight: 600; font-size: 12.5px; "
    "border-radius: 6px; padding: 3px 4px; outline: none; }"
    "window.yw-panel-win expander > title:hover { background-color: " YW_SHELL_CSS_DARK_HOVER "; }"
    "window.yw-panel-win expander > title label { color: " YW_SHELL_CSS_DARK_TEXT "; font-weight: 600; }"
    "window.yw-panel-win scrolledwindow { background-color: transparent; }"
    "window.yw-panel-win scrollbar trough { background-color: transparent; border: none; }"
    "window.yw-panel-win scrollbar slider { background-color: #52585C; border-radius: 999px; "
    "min-width: 4px; min-height: 24px; }"
    "window.yw-panel-win label.yw-alert-banner, .yw-alert-banner { background-color: " YW_SHELL_CSS_DANGER "; "
    "color: " YW_SHELL_CSS_PAPER "; padding: 6px 8px; border-radius: 6px; }"
    ".yw-gold-progress progress { background-color: " YW_SHELL_CSS_REED_GOLD "; min-height: 4px; border-radius: 2px; }"
    ".yw-gold-progress trough { background-color: " YW_SHELL_CSS_DARK_BORDER "; min-height: 4px; border-radius: 2px; }"
    "window.yw-voice-win { background-color: transparent; }"
    ".yw-voice-card { background-color: " YW_SHELL_CSS_DARK_BG "; color: " YW_SHELL_CSS_DARK_TEXT "; border: 1px solid " YW_SHELL_CSS_DARK_BORDER "; "
    "border-radius: 10px; padding: 6px 10px; }"
    ".yw-voice-text { color: " YW_SHELL_CSS_DARK_TEXT "; font-weight: 600; }"
    ".yw-voice-hint { color: " YW_SHELL_CSS_DARK_MUTED "; font-size: 11px; }";

const char *yw_tray_panel_theme_css(dm_in uint8_t bDark)
{
  return (0u != bDark) ? s_acTrayCssDark : s_acTrayCssLight;
}

uint8_t yw_tray_panel_normalize_voice_lang(dm_in uint8_t u8RawLang)
{
  return (u8RawLang <= 2u) ? u8RawLang : 0u;
}

const char *yw_tray_panel_voice_lang_label(dm_in uint8_t u8Lang)
{
  static const char *const s_apcLabels[3] = {"自动", "中文", "英文"};
  return s_apcLabels[yw_tray_panel_normalize_voice_lang(u8Lang)];
}

const char *yw_tray_panel_tab_label(dm_in uint8_t u8Tab)
{
  return (YW_LNX_TAB_FILE_SHARE == u8Tab) ? "工具箱" : "输入与语音";
}

static void yw_pan__copy_str(dm_out char *pcDst, dm_in size_t uCap, dm_in const char *pcSrc)
{
  if ((NULL != pcDst) && (uCap > 0u))
  {
    (void)snprintf(pcDst, uCap, "%s", (NULL != pcSrc) ? pcSrc : "");
  }
}

/* ==================== GIO 异步 libsecret 与 GTask 延迟测速 ==================== */

#ifdef YW_HAVE_LIBSECRET
static const SecretSchema s_stPanSecretSchema = {
    .name = YW_SHELL_REMOTE_ASR_KEYCHAIN_SVC,
    .flags = SECRET_SCHEMA_NONE,
    .attributes =
        {
            {"service", SECRET_SCHEMA_ATTRIBUTE_STRING},
            {"account", SECRET_SCHEMA_ATTRIBUTE_STRING},
            {NULL, SECRET_SCHEMA_ATTRIBUTE_STRING},
        },
};

static void yw_pan__finish_remote_save(dm_io yw_pan_secret_ctx_st *pstCtx, dm_in GError *pstErr)
{
  char acErr[192];

  if (NULL == pstCtx)
  {
    return;
  }
  if (NULL != pstErr)
  {
    if (!g_error_matches(pstErr, G_IO_ERROR, G_IO_ERROR_CANCELLED) && (NULL != pstCtx->pstPan) &&
        (NULL != pstCtx->pstPan->pstLblRemStatus))
    {
      if (g_error_matches(pstErr, SECRET_ERROR, SECRET_ERROR_IS_LOCKED) ||
          g_error_matches(pstErr, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED))
      {
        gtk_label_set_text(GTK_LABEL(pstCtx->pstPan->pstLblRemStatus),
                           "钥匙串已锁定，请解锁 GNOME Keyring 后重试（已中止保存）");
      }
      else
      {
        (void)snprintf(acErr, sizeof(acErr), "凭据写入失败：%s（已中止保存）", pstErr->message);
        gtk_label_set_text(GTK_LABEL(pstCtx->pstPan->pstLblRemStatus), acErr);
      }
    }
    free(pstCtx);
    return;
  }
  acErr[0] = '\0';
  if (DM_PLUG_OK ==
      yw_linux_ipc_remote_asr_save_file(pstCtx->acJsonPath, &pstCtx->stCfg, acErr, sizeof(acErr)))
  {
    if ((NULL != pstCtx->pstPan) && (NULL != pstCtx->pstPan->pstLblRemStatus))
    {
      gtk_label_set_text(GTK_LABEL(pstCtx->pstPan->pstLblRemStatus),
                         "已保存远端配置（密钥已安全存入 GNOME Keyring）");
    }
  }
  else if ((NULL != pstCtx->pstPan) && (NULL != pstCtx->pstPan->pstLblRemStatus))
  {
    gtk_label_set_text(GTK_LABEL(pstCtx->pstPan->pstLblRemStatus),
                       ('\0' != acErr[0]) ? acErr : "写入 asr_remote.json 失败");
  }
  free(pstCtx);
}

static void yw_pan__on_secret_store_done(dm_io GObject *pstSrc, dm_io GAsyncResult *pstRes,
                                         dm_io gpointer pvUser)
{
  GError *pstErr = NULL;
  (void)pstSrc;
  (void)secret_password_store_finish(pstRes, &pstErr);
  yw_pan__finish_remote_save((yw_pan_secret_ctx_st *)pvUser, pstErr);
  if (NULL != pstErr)
  {
    g_error_free(pstErr);
  }
}

static void yw_pan__on_secret_clear_done(dm_io GObject *pstSrc, dm_io GAsyncResult *pstRes,
                                         dm_io gpointer pvUser)
{
  GError *pstErr = NULL;
  (void)pstSrc;
  (void)secret_password_clear_finish(pstRes, &pstErr);
  yw_pan__finish_remote_save((yw_pan_secret_ctx_st *)pvUser, pstErr);
  if (NULL != pstErr)
  {
    g_error_free(pstErr);
  }
}
#endif

static void yw_pan__probe_thread(dm_io GTask *pstTask, dm_io gpointer pvSrc, dm_io gpointer pvData,
                                 dm_io GCancellable *pstCancel)
{
  yw_pan_probe_arg_st *pstArg = (yw_pan_probe_arg_st *)pvData;
  yw_pan_probe_res_st *pstRes = (yw_pan_probe_res_st *)calloc(1u, sizeof(*pstRes));
  yw_shell_remote_asr_origin_st stOrig;
  char acPort[16];
  struct addrinfo stHint;
  struct addrinfo *pstAi = NULL;
  uint64_t u64T0 = yw_linux_mono_ms();
  int iFd = -1;

  (void)pvSrc;
  (void)pstCancel;
  if (NULL == pstRes)
  {
    g_task_return_pointer(pstTask, NULL, NULL);
    return;
  }
  if ((NULL == pstArg) ||
      (0 == yw_shell_remote_asr_parse_url(pstArg->acUrl, &stOrig, pstRes->acMsg,
                                          sizeof(pstRes->acMsg))))
  {
    g_task_return_pointer(pstTask, pstRes, free);
    return;
  }
  memset(&stHint, 0, sizeof(stHint));
  stHint.ai_socktype = SOCK_STREAM;
  (void)snprintf(acPort, sizeof(acPort), "%u", (unsigned int)stOrig.u16Port);
  if ((0 != getaddrinfo(stOrig.acHostLow, acPort, &stHint, &pstAi)) || (NULL == pstAi))
  {
    (void)snprintf(pstRes->acMsg, sizeof(pstRes->acMsg), "域名解析失败：%s", stOrig.acHostLow);
    g_task_return_pointer(pstTask, pstRes, free);
    return;
  }
  iFd = socket(pstAi->ai_family, pstAi->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC,
               pstAi->ai_protocol);
  if (iFd >= 0)
  {
    int iCr = connect(iFd, pstAi->ai_addr, pstAi->ai_addrlen);
    if ((0 == iCr) || (EINPROGRESS == errno))
    {
      struct pollfd stPfd;
      stPfd.fd = iFd;
      stPfd.events = POLLOUT;
      stPfd.revents = 0;
      if ((0 == iCr) || (poll(&stPfd, 1, YW_PAN_PROBE_TIMEOUT_MS) > 0))
      {
        int iSoErr = 0;
        socklen_t uLen = (socklen_t)sizeof(iSoErr);
        if ((0 == getsockopt(iFd, SOL_SOCKET, SO_ERROR, &iSoErr, &uLen)) && (0 == iSoErr))
        {
          pstRes->iOk = 1;
          pstRes->u32RttMs = (uint32_t)(yw_linux_mono_ms() - u64T0);
          (void)snprintf(pstRes->acMsg, sizeof(pstRes->acMsg), "连接可达：%s:%u（%u ms）",
                         stOrig.acHostLow, (unsigned int)stOrig.u16Port,
                         (unsigned int)pstRes->u32RttMs);
        }
        else
        {
          (void)snprintf(pstRes->acMsg, sizeof(pstRes->acMsg), "远端拒绝连接（errno=%d）", iSoErr);
        }
      }
      else
      {
        (void)snprintf(pstRes->acMsg, sizeof(pstRes->acMsg), "连接超时（>%d ms）",
                       YW_PAN_PROBE_TIMEOUT_MS);
      }
    }
    else
    {
      (void)snprintf(pstRes->acMsg, sizeof(pstRes->acMsg), "连接失败（errno=%d）", errno);
    }
    (void)close(iFd);
  }
  freeaddrinfo(pstAi);
  g_task_return_pointer(pstTask, pstRes, free);
}

static void yw_pan__on_probe_done(dm_io GObject *pstSrc, dm_io GAsyncResult *pstRes,
                                  dm_io gpointer pvUser)
{
  yw_tray_panel_t *pstPan = (yw_tray_panel_t *)pvUser;
  GError *pstErr = NULL;
  yw_pan_probe_res_st *pstOut =
      (yw_pan_probe_res_st *)g_task_propagate_pointer(G_TASK(pstRes), &pstErr);
  (void)pstSrc;

  if (NULL != pstErr)
  {
    g_error_free(pstErr);
  }
  if ((NULL != pstOut) && (NULL != pstPan) && (NULL != pstPan->pstLblRemStatus))
  {
    gtk_label_set_text(GTK_LABEL(pstPan->pstLblRemStatus), pstOut->acMsg);
  }
  free(pstOut);
}

/* ==================== 页签 1 回调与热词/模型渲染 ==================== */

static void yw_pan__clear_box(dm_io GtkWidget *pstBox)
{
  GtkWidget *pstChild = NULL;
  while ((NULL != pstBox) && (NULL != (pstChild = gtk_widget_get_first_child(pstBox))))
  {
    gtk_box_remove(GTK_BOX(pstBox), pstChild);
  }
}

static void yw_pan__rebuild_hotwords(dm_io yw_tray_panel_t *pstPan);

static void yw_pan__on_hw_del_clicked(dm_io GtkButton *pstBtn, dm_io gpointer pvUser)
{
  yw_tray_panel_t *pstPan = (yw_tray_panel_t *)pvUser;
  const char *pcWord = (const char *)g_object_get_data(G_OBJECT(pstBtn), "yw-word");
  if ((NULL != pstPan) && (NULL != pcWord) && ('\0' != pcWord[0]) &&
      (DM_PLUG_OK == yw_linux_ipc_hotword_delete(pstPan->pstIpc, pcWord)))
  {
    (void)yw_linux_ipc_hotword_list(pstPan->pstIpc, &pstPan->pstModel->stHotwords);
    yw_pan__rebuild_hotwords(pstPan);
  }
}

static void yw_pan__rebuild_hotwords(dm_io yw_tray_panel_t *pstPan)
{
  char acCnt[64];
  uint32_t uI = 0u;
  uint32_t uCnt = 0u;

  if ((NULL == pstPan) || (NULL == pstPan->pstModel))
  {
    return;
  }
  yw_pan__clear_box(pstPan->pstBoxHotwords);
  uCnt = (pstPan->pstModel->stHotwords.u32WordCount <= YW_SHELL_P1_HOTWORD_MAX)
             ? pstPan->pstModel->stHotwords.u32WordCount
             : YW_SHELL_P1_HOTWORD_MAX;
  (void)snprintf(acCnt, sizeof(acCnt), "已保存 %u / %u 条", (unsigned int)uCnt,
                 (unsigned int)YW_SHELL_P1_HOTWORD_MAX);
  gtk_label_set_text(GTK_LABEL(pstPan->pstLblHwCount), acCnt);

  for (uI = 0u; uI < uCnt; uI++)
  {
    const char *pcW = pstPan->pstModel->stHotwords.aacWords[uI];
    GtkWidget *pstRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *pstLbl = gtk_label_new(pcW);
    GtkWidget *pstDel = gtk_button_new_with_label("删");
    gtk_widget_add_css_class(pstDel, "yw-btn-danger");
    gtk_widget_set_hexpand(pstLbl, TRUE);
    gtk_label_set_xalign(GTK_LABEL(pstLbl), 0.0f);
    g_object_set_data_full(G_OBJECT(pstDel), "yw-word", g_strdup(pcW), g_free);
    (void)g_signal_connect(pstDel, "clicked", G_CALLBACK(yw_pan__on_hw_del_clicked), pstPan);
    gtk_box_append(GTK_BOX(pstRow), pstLbl);
    gtk_box_append(GTK_BOX(pstRow), pstDel);
    gtk_box_append(GTK_BOX(pstPan->pstBoxHotwords), pstRow);
  }
}

static void yw_pan__on_model_btn(dm_io GtkButton *pstBtn, dm_io gpointer pvUser)
{
  yw_tray_panel_t *pstPan = (yw_tray_panel_t *)pvUser;
  const char *pcMid = (const char *)g_object_get_data(G_OBJECT(pstBtn), "yw-mid");
  uint16_t u16Op = (uint16_t)GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(pstBtn), "yw-op"));
  if ((NULL != pstPan) && (NULL != pcMid))
  {
    (void)yw_linux_ipc_model_action(pstPan->pstIpc, u16Op, pcMid, 0u);
  }
}

static void yw_pan__rebuild_models(dm_io yw_tray_panel_t *pstPan)
{
  uint32_t uI = 0u;
  uint32_t uCnt = 0u;

  if ((NULL == pstPan) || (NULL == pstPan->pstModel))
  {
    return;
  }
  yw_pan__clear_box(pstPan->pstBoxModels);
  uCnt = (pstPan->pstModel->stSnap.u32ModelCount <= YW_IPC_MODEL_MAX)
             ? pstPan->pstModel->stSnap.u32ModelCount
             : YW_IPC_MODEL_MAX;
  for (uI = 0u; uI < uCnt; uI++)
  {
    const yw_shell_p1_model_item_st *pstM = &pstPan->pstModel->stSnap.astModels[uI];
    char acTxt[128];
    const char *pcAct = "下载";
    uint16_t u16Op = (uint16_t)YW_OP_MODEL_DOWNLOAD;
    GtkWidget *pstRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *pstLbl = NULL;
    GtkWidget *pstBtn = NULL;

    if (YW_LNX_MODEL_DOWNLOADING == pstM->u8State)
    {
      unsigned int uPct = (pstM->u64TotalBytes > 0u)
                              ? (unsigned int)((pstM->u64DoneBytes * 100u) / pstM->u64TotalBytes)
                              : 0u;
      (void)snprintf(acTxt, sizeof(acTxt), "%s（下载 %u%%）", pstM->acModelID, uPct);
      pcAct = "取消";
      u16Op = (uint16_t)YW_OP_MODEL_CANCEL;
    }
    else if ((YW_LNX_MODEL_STANDBY == pstM->u8State) || (YW_LNX_MODEL_LOADED == pstM->u8State))
    {
      (void)snprintf(acTxt, sizeof(acTxt), "%s（%s）", pstM->acModelID,
                     (YW_LNX_MODEL_LOADED == pstM->u8State) ? "已加载" : "就绪");
      pcAct = "删除";
      u16Op = (uint16_t)YW_OP_MODEL_DELETE;
    }
    else
    {
      (void)snprintf(acTxt, sizeof(acTxt), "%s（未下载）", pstM->acModelID);
    }
    pstLbl = gtk_label_new(acTxt);
    gtk_widget_set_hexpand(pstLbl, TRUE);
    gtk_label_set_xalign(GTK_LABEL(pstLbl), 0.0f);
    pstBtn = gtk_button_new_with_label(pcAct);
    if ((uint16_t)YW_OP_MODEL_DELETE == u16Op)
    {
      gtk_widget_add_css_class(pstBtn, "yw-btn-danger");
    }
    else if ((uint16_t)YW_OP_MODEL_DOWNLOAD == u16Op)
    {
      gtk_widget_add_css_class(pstBtn, "yw-btn-primary");
    }
    g_object_set_data_full(G_OBJECT(pstBtn), "yw-mid", g_strdup(pstM->acModelID), g_free);
    g_object_set_data(G_OBJECT(pstBtn), "yw-op", GUINT_TO_POINTER((guint)u16Op));
    (void)g_signal_connect(pstBtn, "clicked", G_CALLBACK(yw_pan__on_model_btn), pstPan);
    gtk_box_append(GTK_BOX(pstRow), pstLbl);
    gtk_box_append(GTK_BOX(pstRow), pstBtn);
    gtk_box_append(GTK_BOX(pstPan->pstBoxModels), pstRow);
  }
  gtk_widget_set_visible(pstPan->pstBoxModels, uCnt > 0u);
}

static void yw_pan__on_toggle_lang(dm_io GtkButton *pstBtn, dm_io gpointer pvUser)
{
  yw_tray_panel_t *pstPan = (yw_tray_panel_t *)pvUser;
  (void)pstBtn;
  if ((NULL != pstPan) && (NULL != pstPan->pstModel))
  {
    uint8_t u8Next = (YW_LNX_LANG_EN == pstPan->pstModel->stSnap.u8Lang) ? (uint8_t)YW_LNX_LANG_ZH
                                                                         : (uint8_t)YW_LNX_LANG_EN;
    if (DM_PLUG_OK == yw_linux_ipc_set_lang(pstPan->pstIpc, 0u, u8Next, 1u))
    {
      pstPan->pstModel->stSnap.u8Lang = u8Next;
      if (NULL != pstPan->stCbs.pfOnModelUpdated)
      {
        pstPan->stCbs.pfOnModelUpdated(pstPan->stCbs.pvUser);
      }
      else if (NULL != pstPan->pstBtnLang)
      {
        gtk_button_set_label(GTK_BUTTON(pstPan->pstBtnLang),
                             (YW_LNX_LANG_EN == u8Next) ? "当前：英文" : "当前：中文");
      }
    }
  }
}

static void yw_pan__on_toggle_dict(dm_io GtkButton *pstBtn, dm_io gpointer pvUser)
{
  yw_tray_panel_t *pstPan = (yw_tray_panel_t *)pvUser;
  (void)pstBtn;
  if ((NULL != pstPan) && (NULL != pstPan->pstModel) && (0u == pstPan->pstModel->stSnap.u8InMaint))
  {
    uint8_t u8Next = (YW_LNX_DICT_LARGE == pstPan->pstModel->stSnap.u8DictKind)
                         ? (uint8_t)YW_LNX_DICT_COMPACT
                         : (uint8_t)YW_LNX_DICT_LARGE;
    (void)yw_linux_ipc_settings_u8(pstPan->pstIpc, (uint16_t)YW_SUBOP_SETTINGS_DICT_MODE,
                                   (uint16_t)YW_T_DICT_KIND, u8Next);
  }
}

static gboolean yw_pan__on_voice_sw(dm_io GtkSwitch *pstSw, dm_in gboolean bState,
                                    dm_io gpointer pvUser)
{
  yw_tray_panel_t *pstPan = (yw_tray_panel_t *)pvUser;
  (void)pstSw;
  if ((NULL != pstPan) && (0u == pstPan->bRefreshing))
  {
    (void)yw_linux_ipc_settings_u8(pstPan->pstIpc, (uint16_t)YW_SUBOP_SETTINGS_VOICE_ENABLED,
                                   (uint16_t)YW_T_VOICE_ENABLED, bState ? 1u : 0u);
  }
  return FALSE;
}

static gboolean yw_pan__on_float_btn_sw(dm_io GtkSwitch *pstSw, dm_in gboolean bState,
                                        dm_io gpointer pvUser)
{
  yw_tray_panel_t *pstPan = (yw_tray_panel_t *)pvUser;
  uint8_t u8Val = bState ? 1u : 0u;
  (void)pstSw;
  if ((NULL != pstPan) && (0u == pstPan->bRefreshing))
  {
    if (DM_PLUG_OK == yw_linux_ipc_settings_u8(pstPan->pstIpc,
                                               (uint16_t)YW_SUBOP_SETTINGS_VOICE_FLOAT_BTN,
                                               (uint16_t)YW_T_VOICE_FLOAT_BTN, u8Val))
    {
      if (NULL != pstPan->pstModel)
      {
        pstPan->pstModel->stSnap.u8VoiceFloatBtn = u8Val;
      }
      if (NULL != pstPan->stCbs.pfOnModelUpdated)
      {
        pstPan->stCbs.pfOnModelUpdated(pstPan->stCbs.pvUser);
      }
    }
  }
  return FALSE;
}

static gboolean yw_pan__on_keyint_sw(dm_io GtkSwitch *pstSw, dm_in gboolean bState,
                                     dm_io gpointer pvUser)
{
  yw_tray_panel_t *pstPan = (yw_tray_panel_t *)pvUser;
  (void)pstSw;
  if ((NULL != pstPan) && (0u == pstPan->bRefreshing))
  {
    pstPan->bKeyInterrupt = bState ? 1u : 0u;
    if (NULL != pstPan->stCbs.pfOnKeyInterruptChanged)
    {
      pstPan->stCbs.pfOnKeyInterruptChanged(pstPan->stCbs.pvUser, pstPan->bKeyInterrupt);
    }
  }
  return FALSE;
}

static void yw_pan__update_voice_lang_btns(dm_io yw_tray_panel_t *pstPan, dm_in uint8_t u8Lang)
{
  uint8_t u8Norm = yw_tray_panel_normalize_voice_lang(u8Lang);
  uint32_t uI = 0u;

  if (NULL == pstPan)
  {
    return;
  }
  for (uI = 0u; uI < 3u; uI++)
  {
    if (NULL != pstPan->apstBtnVoiceLang[uI])
    {
      if (uI == (uint32_t)u8Norm)
      {
        gtk_widget_add_css_class(pstPan->apstBtnVoiceLang[uI], "yw-seg-active");
      }
      else
      {
        gtk_widget_remove_css_class(pstPan->apstBtnVoiceLang[uI], "yw-seg-active");
      }
    }
  }
}

static void yw_pan__on_voice_lang_btn(dm_io GtkButton *pstBtn, dm_io gpointer pvUser)
{
  yw_tray_panel_t *pstPan = (yw_tray_panel_t *)pvUser;
  uint8_t u8Lang = (uint8_t)GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(pstBtn), "yw-vlang"));

  if ((NULL == pstPan) || (0u != pstPan->bRefreshing) || (u8Lang > 2u))
  {
    return;
  }
  if (DM_PLUG_OK == yw_linux_ipc_settings_u8(pstPan->pstIpc, (uint16_t)YW_SUBOP_SETTINGS_VOICE_LANG,
                                             (uint16_t)YW_T_VOICE_LANG, u8Lang))
  {
    if (NULL != pstPan->pstModel)
    {
      pstPan->pstModel->stSnap.u8VoiceLang = u8Lang;
    }
    yw_pan__update_voice_lang_btns(pstPan, u8Lang);
    if (NULL != pstPan->stCbs.pfOnModelUpdated)
    {
      pstPan->stCbs.pfOnModelUpdated(pstPan->stCbs.pvUser);
    }
  }
}

static void yw_pan__refresh_mics(dm_io yw_tray_panel_t *pstPan)
{
  GtkStringList *pstList = NULL;
  uint32_t uI = 0u;
  guint uSel = 0u;

  if ((NULL == pstPan) || (NULL == pstPan->pstDdMic))
  {
    return;
  }
  (void)yw_linux_ipc_audio_list_devs(pstPan->pstIpc, &pstPan->stAudioDevs);
  pstList = gtk_string_list_new(NULL);
  if (0u == pstPan->stAudioDevs.u32Count)
  {
    gtk_string_list_append(pstList, "未检测到可用麦克风 (BLOCKED_HW)");
  }
  else
  {
    gtk_string_list_append(pstList, "跟随系统默认麦克风");
    for (uI = 0u; (uI < pstPan->stAudioDevs.u32Count) && (uI < YW_IPC_AUDIO_DEV_MAX); uI++)
    {
      gtk_string_list_append(pstList, pstPan->stAudioDevs.astDevs[uI].acName);
      if ((NULL != pstPan->pstModel) && ('\0' != pstPan->pstModel->stSnap.acVoiceMicDev[0]) &&
          (0 == strcmp(pstPan->pstModel->stSnap.acVoiceMicDev,
                       pstPan->stAudioDevs.astDevs[uI].acName)))
      {
        uSel = (guint)(uI + 1u);
      }
    }
  }
  pstPan->bRefreshing = 1u;
  gtk_drop_down_set_model(GTK_DROP_DOWN(pstPan->pstDdMic), G_LIST_MODEL(pstList));
  gtk_drop_down_set_selected(GTK_DROP_DOWN(pstPan->pstDdMic), uSel);
  pstPan->bRefreshing = 0u;
  g_object_unref(pstList);
}

static void yw_pan__on_mic_refresh_btn(dm_io GtkButton *pstBtn, dm_io gpointer pvUser)
{
  (void)pstBtn;
  yw_pan__refresh_mics((yw_tray_panel_t *)pvUser);
}

static void yw_pan__on_mic_sel(dm_io GObject *pstObj, dm_io GParamSpec *pstPs,
                               dm_io gpointer pvUser)
{
  yw_tray_panel_t *pstPan = (yw_tray_panel_t *)pvUser;
  guint uSel = gtk_drop_down_get_selected(GTK_DROP_DOWN(pstObj));
  const char *pcDev = "";
  (void)pstPs;
  if ((NULL == pstPan) || (0u != pstPan->bRefreshing) || (0u == pstPan->stAudioDevs.u32Count))
  {
    return;
  }
  if ((uSel > 0u) && ((uSel - 1u) < pstPan->stAudioDevs.u32Count))
  {
    pcDev = pstPan->stAudioDevs.astDevs[uSel - 1u].acName;
  }
  (void)yw_linux_ipc_settings_str(pstPan->pstIpc, (uint16_t)YW_SUBOP_SETTINGS_VOICE_MIC,
                                  (uint16_t)YW_T_VOICE_MIC_DEV, pcDev);
}

static void yw_pan__on_idle_sel(dm_io GObject *pstObj, dm_io GParamSpec *pstPs,
                                dm_io gpointer pvUser)
{
  static const uint16_t s_au16Mins[3] = {3u, 5u, 10u};
  yw_tray_panel_t *pstPan = (yw_tray_panel_t *)pvUser;
  guint uSel = gtk_drop_down_get_selected(GTK_DROP_DOWN(pstObj));
  (void)pstPs;
  if ((NULL != pstPan) && (0u == pstPan->bRefreshing) && (uSel < 3u))
  {
    (void)yw_linux_ipc_settings_u16(pstPan->pstIpc, (uint16_t)YW_SUBOP_SETTINGS_IDLE_MIN,
                                    (uint16_t)YW_T_IDLE_MIN, s_au16Mins[uSel]);
  }
}

static void yw_pan__on_hw_add(dm_io GtkButton *pstBtn, dm_io gpointer pvUser)
{
  yw_tray_panel_t *pstPan = (yw_tray_panel_t *)pvUser;
  const char *pcTxt = NULL;
  (void)pstBtn;
  if ((NULL != pstPan) && (NULL != pstPan->pstEntryHw))
  {
    pcTxt = gtk_editable_get_text(GTK_EDITABLE(pstPan->pstEntryHw));
    if ((NULL != pcTxt) && ('\0' != pcTxt[0]) &&
        (DM_PLUG_OK == yw_linux_ipc_hotword_upsert(pstPan->pstIpc, pcTxt)))
    {
      gtk_editable_set_text(GTK_EDITABLE(pstPan->pstEntryHw), "");
      (void)yw_linux_ipc_hotword_list(pstPan->pstIpc, &pstPan->pstModel->stHotwords);
      yw_pan__rebuild_hotwords(pstPan);
    }
  }
}

static void yw_pan__on_gnome_hk_btn(dm_io GtkButton *pstBtn, dm_io gpointer pvUser)
{
  yw_tray_panel_t *pstPan = (yw_tray_panel_t *)pvUser;
  const char *apcArgv[] = {
      "sh", "-c",
      "P='/org/gnome/settings-daemon/plugins/media-keys/custom-keybindings/yiwei-voice/'; "
      "CUR=$(gsettings get org.gnome.settings-daemon.plugins.media-keys custom-keybindings); "
      "echo \"$CUR\" | grep -q \"$P\" || ("
      "  [ \"$CUR\" = \"@as []\" ] && gsettings set org.gnome.settings-daemon.plugins.media-keys custom-keybindings \"['$P']\" "
      "  || gsettings set org.gnome.settings-daemon.plugins.media-keys custom-keybindings \"${CUR%]*}, '$P']\""
      "); "
      "gsettings set org.gnome.settings-daemon.plugins.media-keys.custom-keybinding:$P name 'Yiwei Voice'; "
      "gsettings set org.gnome.settings-daemon.plugins.media-keys.custom-keybinding:$P command 'yiwei-ctl voice-toggle'; "
      "gsettings set org.gnome.settings-daemon.plugins.media-keys.custom-keybinding:$P binding '<Super><Alt>v'",
      NULL};
  GSubprocess *pstProc = g_subprocess_newv(apcArgv, G_SUBPROCESS_FLAGS_NONE, NULL);
  (void)pstBtn;
  if (NULL != pstProc)
  {
    g_object_unref(pstProc);
  }
  if ((NULL != pstPan) && (NULL != pstPan->pstLblHotkey))
  {
    gtk_label_set_text(GTK_LABEL(pstPan->pstLblHotkey),
                       "主轨已写入 GNOME 快捷键：Super+Alt+V → yiwei-ctl voice-toggle");
  }
}

static void yw_pan__on_rem_save(dm_io GtkButton *pstBtn, dm_io gpointer pvUser)
{
  yw_tray_panel_t *pstPan = (yw_tray_panel_t *)pvUser;
  yw_shell_remote_asr_cfg_st stCfg;
  char acErr[192];
  char acPath[512];
  char acOrigin[320];
  const char *pcKey = NULL;
  (void)pstBtn;

  if (NULL == pstPan)
  {
    return;
  }
  yw_shell_remote_asr_cfg_defaults(&stCfg);
  stCfg.bEnabled = gtk_switch_get_active(GTK_SWITCH(pstPan->pstSwRemoteEn)) ? 1 : 0;
  yw_shell_remote_asr_sanitize_field(gtk_editable_get_text(GTK_EDITABLE(pstPan->pstEntryRemUrl)),
                                     stCfg.acEndpointUrl, sizeof(stCfg.acEndpointUrl));
  yw_shell_remote_asr_sanitize_field(gtk_editable_get_text(GTK_EDITABLE(pstPan->pstEntryRemModel)),
                                     stCfg.acModel, sizeof(stCfg.acModel));
  yw_shell_remote_asr_sanitize_field(
      gtk_editable_get_text(GTK_EDITABLE(pstPan->pstEntryRemPartial)), stCfg.acPartialModel,
      sizeof(stCfg.acPartialModel));
  stCfg.i32TimeoutMs = yw_shell_remote_asr_clamp_timeout_ms(
      (int32)strtol(gtk_editable_get_text(GTK_EDITABLE(pstPan->pstEntryRemTimeout)), NULL, 10));
  stCfg.bFallbackLocal = gtk_switch_get_active(GTK_SWITCH(pstPan->pstSwRemFallback)) ? 1 : 0;
  pcKey = gtk_editable_get_text(GTK_EDITABLE(pstPan->pstEntryRemKey));

  acErr[0] = '\0';
  if (('\0' != stCfg.acEndpointUrl[0]) &&
      (0 == yw_shell_remote_asr_validate_url(stCfg.acEndpointUrl, acErr, sizeof(acErr))))
  {
    gtk_label_set_text(GTK_LABEL(pstPan->pstLblRemStatus), acErr);
    return;
  }
  if ((NULL != pcKey) && (0 == yw_shell_remote_asr_validate_api_key(pcKey, acErr, sizeof(acErr))))
  {
    gtk_label_set_text(GTK_LABEL(pstPan->pstLblRemStatus), acErr);
    return;
  }
  if (0 != yw_tray_panel_data_file_path("asr_remote.json", acPath, sizeof(acPath)))
  {
    gtk_label_set_text(GTK_LABEL(pstPan->pstLblRemStatus), "无法解析配置路径");
    return;
  }

#ifdef YW_HAVE_LIBSECRET
  if (('\0' != stCfg.acEndpointUrl[0]) &&
      (0 != yw_shell_remote_asr_canonical_origin(stCfg.acEndpointUrl, acOrigin, sizeof(acOrigin))))
  {
    yw_pan_secret_ctx_st *pstCtx = (yw_pan_secret_ctx_st *)calloc(1u, sizeof(*pstCtx));
    if (NULL != pstCtx)
    {
      pstCtx->pstPan = pstPan;
      pstCtx->stCfg = stCfg;
      yw_pan__copy_str(pstCtx->acJsonPath, sizeof(pstCtx->acJsonPath), acPath);
      if ((NULL != pcKey) && ('\0' != pcKey[0]))
      {
        gtk_label_set_text(GTK_LABEL(pstPan->pstLblRemStatus), "正在异步写入 GNOME Keyring...");
        secret_password_store(&s_stPanSecretSchema, SECRET_COLLECTION_DEFAULT,
                              "Yiwei Remote ASR API Key", pcKey, pstPan->pstCancel,
                              yw_pan__on_secret_store_done, pstCtx, "service",
                              YW_SHELL_REMOTE_ASR_KEYCHAIN_SVC, "account", acOrigin, NULL);
        return;
      }
      gtk_label_set_text(GTK_LABEL(pstPan->pstLblRemStatus), "正在同步清除钥匙串旧密钥...");
      secret_password_clear(&s_stPanSecretSchema, pstPan->pstCancel, yw_pan__on_secret_clear_done,
                            pstCtx, "service", YW_SHELL_REMOTE_ASR_KEYCHAIN_SVC, "account",
                            acOrigin, NULL);
      return;
    }
  }
#else
  (void)acOrigin;
#endif
  if (DM_PLUG_OK == yw_linux_ipc_remote_asr_save_file(acPath, &stCfg, acErr, sizeof(acErr)))
  {
    gtk_label_set_text(GTK_LABEL(pstPan->pstLblRemStatus), "已保存远端 ASR 配置");
  }
  else
  {
    gtk_label_set_text(GTK_LABEL(pstPan->pstLblRemStatus),
                       ('\0' != acErr[0]) ? acErr : "保存配置失败");
  }
}

static void yw_pan__on_rem_probe(dm_io GtkButton *pstBtn, dm_io gpointer pvUser)
{
  yw_tray_panel_t *pstPan = (yw_tray_panel_t *)pvUser;
  yw_pan_probe_arg_st *pstArg = NULL;
  GTask *pstTask = NULL;
  (void)pstBtn;

  if (NULL == pstPan)
  {
    return;
  }
  pstArg = (yw_pan_probe_arg_st *)calloc(1u, sizeof(*pstArg));
  if (NULL == pstArg)
  {
    return;
  }
  yw_shell_remote_asr_sanitize_field(gtk_editable_get_text(GTK_EDITABLE(pstPan->pstEntryRemUrl)),
                                     pstArg->acUrl, sizeof(pstArg->acUrl));
  gtk_label_set_text(GTK_LABEL(pstPan->pstLblRemStatus), "正在后台测速...");
  pstTask = g_task_new(NULL, pstPan->pstCancel, yw_pan__on_probe_done, pstPan);
  g_task_set_task_data(pstTask, pstArg, free);
  g_task_run_in_thread(pstTask, yw_pan__probe_thread);
  g_object_unref(pstTask);
}

static gboolean yw_pan__on_autostart_sw(dm_io GtkSwitch *pstSw, dm_in gboolean bState,
                                        dm_io gpointer pvUser)
{
  yw_tray_panel_t *pstPan = (yw_tray_panel_t *)pvUser;
  uint8_t bEn = bState ? 1u : 0u;
  (void)pstSw;

  if ((NULL != pstPan) && (0u == pstPan->bRefreshing) &&
      (YW_LNX_AUTOSTART_OK == yw_linux_autostart_set(NULL, bEn, pstPan->acSelfExe)))
  {
    int32 i32St = 0;
    pstPan->bAutostart = bEn;
    (void)yw_shell_p2_set_bool_op(yw_linux_ipc_raw(pstPan->pstIpc),
                                  (uint16)YW_OP_SYS_SET_AUTOSTART, bEn, NULL, NULL, &i32St,
                                  YW_SHELL_P2_TIMEOUT_MS);
    if (NULL != pstPan->stCbs.pfOnAutostartChanged)
    {
      pstPan->stCbs.pfOnAutostartChanged(pstPan->stCbs.pvUser, bEn);
    }
  }
  return FALSE;
}

/* ==================== 面板构建与公共生命周期 ==================== */

static void yw_pan__update_tab_classes(dm_io yw_tray_panel_t *pstPan, dm_in uint8_t u8Tab)
{
  if (NULL == pstPan)
  {
    return;
  }
  if (NULL != pstPan->pstBtnTab1)
  {
    if (YW_LNX_TAB_FILE_SHARE == u8Tab)
    {
      gtk_widget_remove_css_class(pstPan->pstBtnTab1, "yw-tab-active");
    }
    else
    {
      gtk_widget_add_css_class(pstPan->pstBtnTab1, "yw-tab-active");
    }
  }
  if (NULL != pstPan->pstBtnTab2)
  {
    if (YW_LNX_TAB_FILE_SHARE == u8Tab)
    {
      gtk_widget_add_css_class(pstPan->pstBtnTab2, "yw-tab-active");
    }
    else
    {
      gtk_widget_remove_css_class(pstPan->pstBtnTab2, "yw-tab-active");
    }
  }
}

static void yw_pan__on_tab_btn(dm_io GtkButton *pstBtn, dm_io gpointer pvUser)
{
  yw_tray_panel_t *pstPan = (yw_tray_panel_t *)pvUser;
  uint8_t u8Tab = (uint8_t)GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(pstBtn), "yw-tab"));
  if (NULL != pstPan)
  {
    yw_linux_share_model_set_tab(&pstPan->pstModel->stShare, u8Tab);
    yw_pan__update_tab_classes(pstPan, u8Tab);
    gtk_stack_set_visible_child_name(
        GTK_STACK(pstPan->pstStack), (YW_LNX_TAB_FILE_SHARE == u8Tab) ? "tab2" : "tab1");
    if (YW_LNX_TAB_FILE_SHARE == u8Tab)
    {
      yw_tray_panel_sync_p2(pstPan);
    }
  }
}

static void yw_pan__on_p2_show_tab(dm_io void *pvUser)
{
  yw_tray_panel_show_tab((yw_tray_panel_t *)pvUser, YW_LNX_TAB_FILE_SHARE, 0u);
}

static gboolean yw_pan__on_close_req(dm_io GtkWindow *pstWin, dm_io gpointer pvUser)
{
  (void)pvUser;
  gtk_widget_set_visible(GTK_WIDGET(pstWin), FALSE);
  return TRUE;
}

static void yw_pan__on_close_btn(dm_io GtkButton *pstBtn, dm_io gpointer pvUser)
{
  yw_tray_panel_t *pstPan = (yw_tray_panel_t *)pvUser;
  (void)pstBtn;
  if ((NULL != pstPan) && (NULL != pstPan->pstWin))
  {
    gtk_widget_set_visible(pstPan->pstWin, FALSE);
  }
}

static gboolean yw_pan__on_key_pressed(dm_io GtkEventControllerKey *pstCtrl, dm_in guint uKeyVal,
                                       dm_in guint uKeyCode, dm_in GdkModifierType eState,
                                       dm_io gpointer pvUser)
{
  yw_tray_panel_t *pstPan = (yw_tray_panel_t *)pvUser;
  (void)pstCtrl;
  (void)uKeyCode;
  (void)eState;
  if ((GDK_KEY_Escape == uKeyVal) && (NULL != pstPan) && (NULL != pstPan->pstWin))
  {
    gtk_widget_set_visible(pstPan->pstWin, FALSE);
    return TRUE;
  }
  return FALSE;
}

static GtkWidget *yw_pan__new_lbl(dm_in const char *pcTxt, dm_in int bWrap)
{
  GtkWidget *pstLbl = gtk_label_new(pcTxt);
  gtk_label_set_xalign(GTK_LABEL(pstLbl), 0.0f);
  if (0 != bWrap)
  {
    gtk_label_set_wrap(GTK_LABEL(pstLbl), TRUE);
  }
  return pstLbl;
}

static GtkWidget *yw_pan__new_section_lbl(dm_in const char *pcTxt)
{
  GtkWidget *pstLbl = yw_pan__new_lbl(pcTxt, 0);
  gtk_widget_add_css_class(pstLbl, "yw-section-title");
  return pstLbl;
}

static GtkWidget *yw_pan__new_sep(void)
{
  GtkWidget *pstSep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
  gtk_widget_add_css_class(pstSep, "yw-sep");
  return pstSep;
}

static GtkWidget *yw_pan__new_switch(void)
{
  GtkWidget *pstSw = gtk_switch_new();
  gtk_widget_set_valign(pstSw, GTK_ALIGN_CENTER);
  gtk_widget_set_halign(pstSw, GTK_ALIGN_END);
  return pstSw;
}

static GtkWidget *yw_pan__new_entry(dm_in const char *pcPh)
{
  GtkWidget *pstE = gtk_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(pstE), pcPh);
  return pstE;
}

static GtkWidget *yw_pan__make_row(dm_in const char *pcTitle, dm_io GtkWidget *pstRight)
{
  GtkWidget *pstRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *pstLbl = yw_pan__new_lbl(pcTitle, 0);
  gtk_widget_add_css_class(pstLbl, "yw-row-title");
  gtk_widget_set_hexpand(pstLbl, TRUE);
  gtk_widget_set_valign(pstLbl, GTK_ALIGN_CENTER);
  gtk_widget_set_valign(pstRight, GTK_ALIGN_CENTER);
  gtk_box_append(GTK_BOX(pstRow), pstLbl);
  gtk_box_append(GTK_BOX(pstRow), pstRight);
  return pstRow;
}

static GtkWidget *yw_pan__new_card(void)
{
  GtkWidget *pstCard = gtk_box_new(GTK_ORIENTATION_VERTICAL, 7);
  gtk_widget_add_css_class(pstCard, "yw-card");
  return pstCard;
}

static GtkWidget *yw_pan__build_tab1(dm_io yw_tray_panel_t *pstPan)
{
  GtkWidget *pstBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  GtkWidget *pstCardTop = yw_pan__new_card();
  GtkWidget *pstCardVoice = yw_pan__new_card();
  GtkWidget *pstCardModel = yw_pan__new_card();
  GtkWidget *pstCardAdv = yw_pan__new_card();
  GtkWidget *pstCardSys = yw_pan__new_card();
  GtkWidget *pstRowTop = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *pstSegLang = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
  GtkWidget *pstBtnGnomeHk = gtk_button_new_with_label("写入 GNOME 快捷键 (Super+Alt+V)");
  GtkWidget *pstMicRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *pstMicRef = gtk_button_new_with_label("刷新");
  GtkWidget *pstExpHw = gtk_expander_new("专名保护表（最多 500 条）");
  GtkWidget *pstHwWrap = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  GtkWidget *pstHwAddRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *pstHwAddBtn = gtk_button_new_with_label("添加");
  GtkWidget *pstHwScroll = gtk_scrolled_window_new();
  GtkWidget *pstExpRem = gtk_expander_new("远端 / 局域网自定义 ASR");
  GtkWidget *pstRemWrap = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  GtkWidget *pstRemBtns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *pstRemSave = gtk_button_new_with_label("保存并加密密钥");
  GtkWidget *pstRemProbe = gtk_button_new_with_label("测试连接");
  const char *const apcIdles[] = {"3 分钟", "5 分钟", "10 分钟", NULL};
  uint32_t uLangIdx = 0u;

  pstPan->pstBtnLang = gtk_button_new_with_label("当前：中文");
  pstPan->pstBtnDict = gtk_button_new_with_label("精简词库");
  gtk_widget_set_hexpand(pstPan->pstBtnLang, TRUE);
  gtk_widget_set_hexpand(pstPan->pstBtnDict, TRUE);
  (void)g_signal_connect(pstPan->pstBtnLang, "clicked", G_CALLBACK(yw_pan__on_toggle_lang), pstPan);
  (void)g_signal_connect(pstPan->pstBtnDict, "clicked", G_CALLBACK(yw_pan__on_toggle_dict), pstPan);
  gtk_box_append(GTK_BOX(pstRowTop), pstPan->pstBtnLang);
  gtk_box_append(GTK_BOX(pstRowTop), pstPan->pstBtnDict);
  gtk_box_append(GTK_BOX(pstCardTop), yw_pan__new_section_lbl("输入状态"));
  gtk_box_append(GTK_BOX(pstCardTop), pstRowTop);
  gtk_box_append(GTK_BOX(pstBox), pstCardTop);

  pstPan->pstSwVoice = yw_pan__new_switch();
  pstPan->pstSwFloatBtn = yw_pan__new_switch();
  pstPan->pstSwKeyInt = yw_pan__new_switch();
  (void)g_signal_connect(pstPan->pstSwVoice, "state-set", G_CALLBACK(yw_pan__on_voice_sw), pstPan);
  (void)g_signal_connect(pstPan->pstSwFloatBtn, "state-set", G_CALLBACK(yw_pan__on_float_btn_sw),
                         pstPan);
  (void)g_signal_connect(pstPan->pstSwKeyInt, "state-set", G_CALLBACK(yw_pan__on_keyint_sw), pstPan);
  gtk_box_append(GTK_BOX(pstCardVoice), yw_pan__new_section_lbl("语音输入"));
  gtk_box_append(GTK_BOX(pstCardVoice), yw_pan__make_row("启用语音输入", pstPan->pstSwVoice));
  gtk_box_append(GTK_BOX(pstCardVoice), yw_pan__make_row("桌面悬浮语音钮", pstPan->pstSwFloatBtn));
  gtk_box_append(GTK_BOX(pstCardVoice), yw_pan__make_row("打字时自动结束语音", pstPan->pstSwKeyInt));
  gtk_box_append(GTK_BOX(pstCardVoice), yw_pan__new_sep());

  gtk_widget_add_css_class(pstSegLang, "yw-seg-group");
  gtk_box_set_homogeneous(GTK_BOX(pstSegLang), TRUE);
  for (uLangIdx = 0u; uLangIdx < 3u; uLangIdx++)
  {
    GtkWidget *pstSegBtn =
        gtk_button_new_with_label(yw_tray_panel_voice_lang_label((uint8_t)uLangIdx));
    gtk_widget_add_css_class(pstSegBtn, "yw-seg-btn");
    g_object_set_data(G_OBJECT(pstSegBtn), "yw-vlang", GUINT_TO_POINTER((guint)uLangIdx));
    (void)g_signal_connect(pstSegBtn, "clicked", G_CALLBACK(yw_pan__on_voice_lang_btn), pstPan);
    pstPan->apstBtnVoiceLang[uLangIdx] = pstSegBtn;
    gtk_box_append(GTK_BOX(pstSegLang), pstSegBtn);
  }
  yw_pan__update_voice_lang_btns(
      pstPan, (NULL != pstPan->pstModel) ? pstPan->pstModel->stSnap.u8VoiceLang : 0u);
  gtk_box_append(GTK_BOX(pstCardVoice), yw_pan__make_row("语音语言", pstSegLang));

  pstPan->pstDdMic = gtk_drop_down_new(NULL, NULL);
  gtk_widget_set_hexpand(pstPan->pstDdMic, TRUE);
  (void)g_signal_connect(pstPan->pstDdMic, "notify::selected", G_CALLBACK(yw_pan__on_mic_sel),
                         pstPan);
  (void)g_signal_connect(pstMicRef, "clicked", G_CALLBACK(yw_pan__on_mic_refresh_btn), pstPan);
  gtk_box_append(GTK_BOX(pstMicRow), pstPan->pstDdMic);
  gtk_box_append(GTK_BOX(pstMicRow), pstMicRef);
  gtk_box_append(GTK_BOX(pstCardVoice), pstMicRow);
  gtk_box_append(GTK_BOX(pstCardVoice), yw_pan__new_sep());

  pstPan->pstLblHotkey = yw_pan__new_lbl("主轨：GNOME 快捷键 Super+Alt+V", 1);
  gtk_widget_add_css_class(pstPan->pstLblHotkey, "yw-muted");
  pstPan->pstLblEvdev = yw_pan__new_lbl("", 1);
  gtk_widget_add_css_class(pstPan->pstLblEvdev, "yw-muted");
  gtk_label_set_selectable(GTK_LABEL(pstPan->pstLblEvdev), TRUE);
  gtk_widget_set_visible(pstPan->pstLblEvdev, FALSE);
  (void)g_signal_connect(pstBtnGnomeHk, "clicked", G_CALLBACK(yw_pan__on_gnome_hk_btn), pstPan);
  gtk_box_append(GTK_BOX(pstCardVoice), pstPan->pstLblHotkey);
  gtk_box_append(GTK_BOX(pstCardVoice), pstBtnGnomeHk);
  gtk_box_append(GTK_BOX(pstCardVoice), pstPan->pstLblEvdev);
  gtk_box_append(GTK_BOX(pstBox), pstCardVoice);

  pstPan->pstLblGpu = yw_pan__new_lbl("", 1);
  gtk_widget_add_css_class(pstPan->pstLblGpu, "yw-muted");
  pstPan->pstDdIdleMin = gtk_drop_down_new_from_strings(apcIdles);
  (void)g_signal_connect(pstPan->pstDdIdleMin, "notify::selected", G_CALLBACK(yw_pan__on_idle_sel),
                         pstPan);
  pstPan->pstLblTamper = yw_pan__new_lbl("", 1);
  gtk_widget_add_css_class(pstPan->pstLblTamper, "yw-alert-banner");
  gtk_widget_set_visible(pstPan->pstLblTamper, FALSE);
  pstPan->pstBoxModels = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
  gtk_widget_set_visible(pstPan->pstBoxModels, FALSE);
  gtk_box_append(GTK_BOX(pstCardModel), yw_pan__new_section_lbl("模型与显存"));
  gtk_box_append(GTK_BOX(pstCardModel), pstPan->pstLblGpu);
  gtk_box_append(GTK_BOX(pstCardModel), yw_pan__make_row("空闲释放显存/内存", pstPan->pstDdIdleMin));
  gtk_box_append(GTK_BOX(pstCardModel), pstPan->pstLblTamper);
  gtk_box_append(GTK_BOX(pstCardModel), pstPan->pstBoxModels);
  gtk_box_append(GTK_BOX(pstBox), pstCardModel);

  pstPan->pstEntryHw = yw_pan__new_entry("输入专有名词...");
  gtk_widget_set_hexpand(pstPan->pstEntryHw, TRUE);
  gtk_widget_add_css_class(pstHwAddBtn, "yw-btn-primary");
  (void)g_signal_connect(pstHwAddBtn, "clicked", G_CALLBACK(yw_pan__on_hw_add), pstPan);
  gtk_box_append(GTK_BOX(pstHwAddRow), pstPan->pstEntryHw);
  gtk_box_append(GTK_BOX(pstHwAddRow), pstHwAddBtn);
  pstPan->pstLblHwCount = yw_pan__new_lbl("已保存 0 / 500 条", 0);
  gtk_widget_add_css_class(pstPan->pstLblHwCount, "yw-muted");
  pstPan->pstBoxHotwords = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
  gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(pstHwScroll), 120);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(pstHwScroll), TRUE);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(pstHwScroll), pstPan->pstBoxHotwords);
  gtk_box_append(GTK_BOX(pstHwWrap), pstHwAddRow);
  gtk_box_append(GTK_BOX(pstHwWrap), pstPan->pstLblHwCount);
  gtk_box_append(GTK_BOX(pstHwWrap), pstHwScroll);
  gtk_expander_set_child(GTK_EXPANDER(pstExpHw), pstHwWrap);
  gtk_box_append(GTK_BOX(pstCardAdv), pstExpHw);
  gtk_box_append(GTK_BOX(pstCardAdv), yw_pan__new_sep());

  pstPan->pstSwRemoteEn = yw_pan__new_switch();
  pstPan->pstEntryRemUrl = yw_pan__new_entry("https://.../audio/transcriptions");
  pstPan->pstEntryRemModel = yw_pan__new_entry("模型名（如 whisper-1）");
  pstPan->pstEntryRemPartial = yw_pan__new_entry("流式模型（可选）");
  pstPan->pstEntryRemTimeout = yw_pan__new_entry("8000");
  gtk_editable_set_text(GTK_EDITABLE(pstPan->pstEntryRemTimeout), "8000");
  pstPan->pstSwRemFallback = yw_pan__new_switch();
  gtk_switch_set_active(GTK_SWITCH(pstPan->pstSwRemFallback), TRUE);
  pstPan->pstEntryRemKey = gtk_password_entry_new();
  pstPan->pstLblRemStatus = yw_pan__new_lbl("密钥安全存于 GNOME Keyring，不落磁盘", 1);
  gtk_widget_add_css_class(pstPan->pstLblRemStatus, "yw-muted");
  gtk_widget_add_css_class(pstRemSave, "yw-btn-primary");
  gtk_widget_set_hexpand(pstRemSave, TRUE);
  (void)g_signal_connect(pstRemSave, "clicked", G_CALLBACK(yw_pan__on_rem_save), pstPan);
  (void)g_signal_connect(pstRemProbe, "clicked", G_CALLBACK(yw_pan__on_rem_probe), pstPan);
  gtk_box_append(GTK_BOX(pstRemBtns), pstRemSave);
  gtk_box_append(GTK_BOX(pstRemBtns), pstRemProbe);
  gtk_box_append(GTK_BOX(pstRemWrap), yw_pan__make_row("启用远端识别", pstPan->pstSwRemoteEn));
  gtk_box_append(GTK_BOX(pstRemWrap), pstPan->pstEntryRemUrl);
  gtk_box_append(GTK_BOX(pstRemWrap), pstPan->pstEntryRemModel);
  gtk_box_append(GTK_BOX(pstRemWrap), pstPan->pstEntryRemPartial);
  gtk_box_append(GTK_BOX(pstRemWrap), yw_pan__make_row("超时(ms)", pstPan->pstEntryRemTimeout));
  gtk_box_append(GTK_BOX(pstRemWrap), yw_pan__make_row("失败回退本地", pstPan->pstSwRemFallback));
  gtk_box_append(GTK_BOX(pstRemWrap), pstPan->pstEntryRemKey);
  gtk_box_append(GTK_BOX(pstRemWrap), pstRemBtns);
  gtk_box_append(GTK_BOX(pstRemWrap), pstPan->pstLblRemStatus);
  pstPan->pstExpRem = pstExpRem;
  gtk_expander_set_child(GTK_EXPANDER(pstExpRem), pstRemWrap);
  gtk_box_append(GTK_BOX(pstCardAdv), pstExpRem);
  gtk_box_append(GTK_BOX(pstBox), pstCardAdv);

  pstPan->pstSwAutostart = yw_pan__new_switch();
  (void)g_signal_connect(pstPan->pstSwAutostart, "state-set", G_CALLBACK(yw_pan__on_autostart_sw),
                         pstPan);
  gtk_box_append(GTK_BOX(pstCardSys), yw_pan__make_row("开机自动启动", pstPan->pstSwAutostart));
  gtk_box_append(GTK_BOX(pstBox), pstCardSys);
  return pstBox;
}

static void yw_pan__load_initial_remote_and_gpu(dm_io yw_tray_panel_t *pstPan)
{
  char acPath[512];
  char acModel[64];
  char acProv[32];
  yw_shell_remote_asr_cfg_st stRem;

  if (0 == yw_tray_panel_data_file_path("config.json", acPath, sizeof(acPath)))
  {
    yw_tray_panel_read_gpu_prefs(acPath, acModel, sizeof(acModel), acProv, sizeof(acProv));
    yw_linux_gpu_status_probe(&pstPan->pstModel->stGpu, acModel, acProv, NULL);
    gtk_label_set_text(GTK_LABEL(pstPan->pstLblGpu), pstPan->pstModel->stGpu.acSummaryUtf8);
  }
  if ((0 == yw_tray_panel_data_file_path("asr_remote.json", acPath, sizeof(acPath))) &&
      (DM_PLUG_OK == yw_linux_ipc_remote_asr_load_file(acPath, &stRem)))
  {
    char acTo[24];
    gtk_switch_set_active(GTK_SWITCH(pstPan->pstSwRemoteEn), 0 != stRem.bEnabled);
    gtk_editable_set_text(GTK_EDITABLE(pstPan->pstEntryRemUrl), stRem.acEndpointUrl);
    gtk_editable_set_text(GTK_EDITABLE(pstPan->pstEntryRemModel), stRem.acModel);
    gtk_editable_set_text(GTK_EDITABLE(pstPan->pstEntryRemPartial), stRem.acPartialModel);
    (void)snprintf(acTo, sizeof(acTo), "%d", (int)stRem.i32TimeoutMs);
    gtk_editable_set_text(GTK_EDITABLE(pstPan->pstEntryRemTimeout), acTo);
    gtk_switch_set_active(GTK_SWITCH(pstPan->pstSwRemFallback), 0 != stRem.bFallbackLocal);
  }
}

yw_tray_panel_t *yw_tray_panel_create(dm_io GtkApplication *pstApp, dm_io yw_linux_ipc_t *pstIpc,
                                      dm_io yw_linux_panel_model_st *pstModel,
                                      dm_in const char *pcSelfExePath,
                                      dm_in const yw_tray_panel_cbs_st *pstCbs)
{
  yw_tray_panel_t *pstPan = (yw_tray_panel_t *)calloc(1u, sizeof(*pstPan));
  GtkWidget *pstTopHandle = NULL;
  GtkWidget *pstTopBar = NULL;
  GtkWidget *pstBtnClose = NULL;
  GtkWidget *pstRoot = NULL;
  GtkWidget *pstTabs = NULL;
  GtkWidget *pstB1 = NULL;
  GtkWidget *pstB2 = NULL;
  GtkWidget *pstScroll = NULL;
  GtkEventController *pstKeyCtrl = NULL;

  if (NULL == pstPan)
  {
    return NULL;
  }
  pstPan->pstApp = pstApp;
  pstPan->pstIpc = pstIpc;
  pstPan->pstModel = pstModel;
  pstPan->pstCancel = g_cancellable_new();
  yw_pan__copy_str(pstPan->acSelfExe, sizeof(pstPan->acSelfExe), pcSelfExePath);
  if (NULL != pstCbs)
  {
    pstPan->stCbs = *pstCbs;
  }

  pstPan->pstWin = gtk_application_window_new(pstApp);
  gtk_window_set_title(GTK_WINDOW(pstPan->pstWin), "一苇设置");
  gtk_window_set_resizable(GTK_WINDOW(pstPan->pstWin), FALSE);
  gtk_widget_set_size_request(pstPan->pstWin, (int)YW_LNX_POPOVER_WIDTH_PX, -1);
  gtk_widget_add_css_class(pstPan->pstWin, "yw-panel-win");
  (void)g_signal_connect(pstPan->pstWin, "close-request", G_CALLBACK(yw_pan__on_close_req), pstPan);

  pstKeyCtrl = gtk_event_controller_key_new();
  (void)g_signal_connect(pstKeyCtrl, "key-pressed", G_CALLBACK(yw_pan__on_key_pressed), pstPan);
  gtk_widget_add_controller(pstPan->pstWin, pstKeyCtrl);

  pstTopHandle = gtk_window_handle_new();
  gtk_widget_add_css_class(pstTopHandle, "yw-topbar");
  pstTopBar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_set_valign(pstTopBar, GTK_ALIGN_CENTER);

  pstTabs = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
  gtk_widget_add_css_class(pstTabs, "yw-tab-bar");
  gtk_box_set_homogeneous(GTK_BOX(pstTabs), TRUE);
  gtk_widget_set_hexpand(pstTabs, TRUE);
  pstB1 = gtk_button_new_with_label(yw_tray_panel_tab_label(YW_LNX_TAB_IME_VOICE));
  pstB2 = gtk_button_new_with_label(yw_tray_panel_tab_label(YW_LNX_TAB_FILE_SHARE));
  gtk_widget_add_css_class(pstB1, "yw-tab-btn");
  gtk_widget_add_css_class(pstB2, "yw-tab-btn");
  pstPan->pstBtnTab1 = pstB1;
  pstPan->pstBtnTab2 = pstB2;
  gtk_widget_set_hexpand(pstB1, TRUE);
  gtk_widget_set_hexpand(pstB2, TRUE);
  g_object_set_data(G_OBJECT(pstB1), "yw-tab", GUINT_TO_POINTER((guint)YW_LNX_TAB_IME_VOICE));
  g_object_set_data(G_OBJECT(pstB2), "yw-tab", GUINT_TO_POINTER((guint)YW_LNX_TAB_FILE_SHARE));
  (void)g_signal_connect(pstB1, "clicked", G_CALLBACK(yw_pan__on_tab_btn), pstPan);
  (void)g_signal_connect(pstB2, "clicked", G_CALLBACK(yw_pan__on_tab_btn), pstPan);
  gtk_box_append(GTK_BOX(pstTabs), pstB1);
  gtk_box_append(GTK_BOX(pstTabs), pstB2);
  yw_pan__update_tab_classes(pstPan, YW_LNX_TAB_IME_VOICE);

  pstBtnClose = gtk_button_new_with_label("×");
  gtk_widget_add_css_class(pstBtnClose, "yw-close-btn");
  gtk_widget_set_tooltip_text(pstBtnClose, "关闭面板 (Esc)");
  gtk_widget_set_valign(pstBtnClose, GTK_ALIGN_CENTER);
  (void)g_signal_connect(pstBtnClose, "clicked", G_CALLBACK(yw_pan__on_close_btn), pstPan);

  gtk_box_append(GTK_BOX(pstTopBar), pstTabs);
  gtk_box_append(GTK_BOX(pstTopBar), pstBtnClose);
  gtk_window_handle_set_child(GTK_WINDOW_HANDLE(pstTopHandle), pstTopBar);
  gtk_window_set_titlebar(GTK_WINDOW(pstPan->pstWin), pstTopHandle);

  pstRoot = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_set_margin_top(pstRoot, 4);
  gtk_widget_set_margin_bottom(pstRoot, 10);
  gtk_widget_set_margin_start(pstRoot, 10);
  gtk_widget_set_margin_end(pstRoot, 10);
  gtk_window_set_child(GTK_WINDOW(pstPan->pstWin), pstRoot);

  pstPan->pstStack = gtk_stack_new();
  (void)gtk_stack_add_named(GTK_STACK(pstPan->pstStack), yw_pan__build_tab1(pstPan), "tab1");
  pstPan->pstP2 = yw_tray_panel_p2_create(pstApp, GTK_WINDOW(pstPan->pstWin), pstIpc, pstModel,
                                          pstPan->pstCancel, yw_pan__on_p2_show_tab, pstPan);
  if (NULL != pstPan->pstP2)
  {
    (void)gtk_stack_add_named(GTK_STACK(pstPan->pstStack), yw_tray_panel_p2_widget(pstPan->pstP2),
                              "tab2");
  }

  pstScroll = gtk_scrolled_window_new();
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(pstScroll), GTK_POLICY_NEVER,
                                 GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(pstScroll), 540);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(pstScroll), TRUE);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(pstScroll), pstPan->pstStack);
  gtk_box_append(GTK_BOX(pstRoot), pstScroll);

  yw_pan__load_initial_remote_and_gpu(pstPan);
  return pstPan;
}

void yw_tray_panel_destroy(dm_io yw_tray_panel_t *pstPan)
{
  if (NULL == pstPan)
  {
    return;
  }
  if (NULL != pstPan->pstCancel)
  {
    g_cancellable_cancel(pstPan->pstCancel);
    g_object_unref(pstPan->pstCancel);
    pstPan->pstCancel = NULL;
  }
  yw_tray_panel_p2_destroy(pstPan->pstP2);
  pstPan->pstP2 = NULL;
  if (NULL != pstPan->pstWin)
  {
    gtk_window_destroy(GTK_WINDOW(pstPan->pstWin));
    pstPan->pstWin = NULL;
  }
  free(pstPan);
}

void yw_tray_panel_show_tab(dm_io yw_tray_panel_t *pstPan, dm_in uint8_t u8Tab,
                            dm_in uint8_t bToggleIfVisible)
{
  if ((NULL == pstPan) || (NULL == pstPan->pstWin))
  {
    return;
  }
  if ((0u != bToggleIfVisible) && gtk_widget_get_visible(pstPan->pstWin) &&
      (pstPan->pstModel->stShare.u8ActiveTab == u8Tab))
  {
    gtk_widget_set_visible(pstPan->pstWin, FALSE);
    return;
  }
  yw_linux_share_model_set_tab(&pstPan->pstModel->stShare, u8Tab);
  yw_pan__update_tab_classes(pstPan, u8Tab);
  gtk_stack_set_visible_child_name(
      GTK_STACK(pstPan->pstStack), (YW_LNX_TAB_FILE_SHARE == u8Tab) ? "tab2" : "tab1");
  if (YW_LNX_TAB_FILE_SHARE == u8Tab)
  {
    yw_tray_panel_sync_p2(pstPan);
  }
  else
  {
    yw_pan__refresh_mics(pstPan);
    (void)yw_linux_ipc_hotword_list(pstPan->pstIpc, &pstPan->pstModel->stHotwords);
    yw_pan__rebuild_hotwords(pstPan);
  }
  gtk_window_present(GTK_WINDOW(pstPan->pstWin));
}

void yw_tray_panel_open_remote_asr(dm_io yw_tray_panel_t *pstPan)
{
  if ((NULL == pstPan) || (NULL == pstPan->pstWin))
  {
    return;
  }
  yw_tray_panel_show_tab(pstPan, YW_LNX_TAB_IME_VOICE, 0u);
  yw_pan__load_initial_remote_and_gpu(pstPan);
  if (NULL != pstPan->pstExpRem)
  {
    gtk_expander_set_expanded(GTK_EXPANDER(pstPan->pstExpRem), TRUE);
  }
  if (NULL != pstPan->pstEntryRemUrl)
  {
    (void)gtk_widget_grab_focus(pstPan->pstEntryRemUrl);
  }
}

void yw_tray_panel_refresh(dm_io yw_tray_panel_t *pstPan,
                           dm_in const yw_linux_evdev_status_st *pstEvStatus,
                           dm_in uint8_t bAutostart)
{
  char acHkName[64];
  char acHkLine[160];
  guint uIdleIdx = 1u;

  if ((NULL == pstPan) || (NULL == pstPan->pstModel))
  {
    return;
  }
  pstPan->bRefreshing = 1u;
  pstPan->bAutostart = bAutostart;
  gtk_button_set_label(GTK_BUTTON(pstPan->pstBtnLang),
                       (YW_LNX_LANG_EN == pstPan->pstModel->stSnap.u8Lang) ? "当前：英文"
                                                                           : "当前：中文");
  gtk_button_set_label(GTK_BUTTON(pstPan->pstBtnDict),
                       (0u != pstPan->pstModel->stSnap.u8InMaint)
                           ? "词库维护中..."
                           : ((YW_LNX_DICT_LARGE == pstPan->pstModel->stSnap.u8DictKind)
                                  ? "大词库"
                                  : "精简词库"));
  gtk_widget_set_sensitive(pstPan->pstBtnDict, 0u == pstPan->pstModel->stSnap.u8InMaint);
  gtk_switch_set_active(GTK_SWITCH(pstPan->pstSwVoice),
                        0u != pstPan->pstModel->stSnap.u8VoiceEnabled);
  gtk_switch_set_active(GTK_SWITCH(pstPan->pstSwFloatBtn),
                        0u != pstPan->pstModel->stSnap.u8VoiceFloatBtn);
  gtk_switch_set_active(GTK_SWITCH(pstPan->pstSwKeyInt), 0u != pstPan->bKeyInterrupt);
  gtk_switch_set_active(GTK_SWITCH(pstPan->pstSwAutostart), 0u != bAutostart);

  (void)yw_shell_hotkey_format_utf8(&pstPan->pstModel->stSnap.stHotkey, (uint8)YW_CLIENT_OS_LINUX,
                                    acHkName, sizeof(acHkName));
  (void)snprintf(acHkLine, sizeof(acHkLine), "热键：%s（主轨 Super+Alt+V 点按开停）", acHkName);
  gtk_label_set_text(GTK_LABEL(pstPan->pstLblHotkey), acHkLine);
  if (NULL != pstEvStatus)
  {
    gtk_label_set_text(GTK_LABEL(pstPan->pstLblEvdev), pstEvStatus->acGuidanceUtf8);
    gtk_widget_set_visible(pstPan->pstLblEvdev, '\0' != pstEvStatus->acGuidanceUtf8[0]);
  }
  yw_pan__update_voice_lang_btns(pstPan, pstPan->pstModel->stSnap.u8VoiceLang);
  if (pstPan->pstModel->stSnap.u16IdleMin <= 3u)
  {
    uIdleIdx = 0u;
  }
  else if (pstPan->pstModel->stSnap.u16IdleMin >= 10u)
  {
    uIdleIdx = 2u;
  }
  gtk_drop_down_set_selected(GTK_DROP_DOWN(pstPan->pstDdIdleMin), uIdleIdx);

  if ('\0' != pstPan->pstModel->acTamperBanner[0])
  {
    gtk_label_set_text(GTK_LABEL(pstPan->pstLblTamper), pstPan->pstModel->acTamperBanner);
    gtk_widget_set_visible(pstPan->pstLblTamper, TRUE);
  }
  yw_pan__rebuild_models(pstPan);
  yw_tray_panel_p2_refresh(pstPan->pstP2);
  pstPan->bRefreshing = 0u;
}

void yw_tray_panel_on_share_event(dm_io yw_tray_panel_t *pstPan,
                                  dm_in const yw_shell_share_ev_st *pstEv)
{
  if (NULL != pstPan)
  {
    yw_tray_panel_p2_on_share_event(pstPan->pstP2, pstEv);
  }
}

void yw_tray_panel_on_share_xfer(dm_io yw_tray_panel_t *pstPan,
                                 dm_in const yw_shell_share_xfer_ev_st *pstEv)
{
  if (NULL != pstPan)
  {
    yw_tray_panel_p2_on_share_xfer(pstPan->pstP2, pstEv);
  }
}

void yw_tray_panel_sync_p2(dm_io yw_tray_panel_t *pstPan)
{
  if (NULL != pstPan)
  {
    yw_tray_panel_p2_sync(pstPan->pstP2);
  }
}

void yw_tray_panel_set_p2_ext_cbs(dm_io yw_tray_panel_t *pstPan,
                                  dm_in const struct yw_tray_p2_ext_cbs *pstCbs)
{
  if (NULL != pstPan)
  {
    yw_tray_panel_p2_set_ext_cbs(pstPan->pstP2, pstCbs);
  }
}
