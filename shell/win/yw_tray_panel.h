/**
 ******************************************************************************
 * @file    yw_tray_panel.h
 * @brief   Win11 原生圆角 312px 设置浮窗契约（深浅色/滚动/热键录制/Qwen3状态/热词/更新）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_TRAY_PANEL_H
#define YW_TRAY_PANEL_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "yw_win_common.h"

#ifdef __cplusplus
extern "C"
{
#endif

typedef struct yw_tray_panel_ops
{
  void (*pfToggleLang)(dm_io void *pvUser);
  void (*pfToggleVoice)(dm_io void *pvUser);
  void (*pfSetHotkey)(dm_io void *pvUser, dm_in const yw_shell_hotkey_st *pstHk);
  void (*pfOnRecordHkChanged)(dm_io void *pvUser, dm_in int bRecording);
  void (*pfSetVoiceLang)(dm_io void *pvUser, dm_in uint8 u8VoiceLang);
  void (*pfQueryMics)(dm_io void *pvUser, dm_out yw_shell_p1_audio_dev_list_st *pstOut);
  void (*pfSelectMic)(dm_io void *pvUser, dm_in const char *pcDevName);
  void (*pfToggleFloatBtn)(dm_io void *pvUser);
  void (*pfAddHotword)(dm_io void *pvUser, dm_in const char *pcWord);
  void (*pfDelHotword)(dm_io void *pvUser, dm_in const char *pcWord);
  void (*pfModelDownload)(dm_io void *pvUser, dm_in const char *pcModelID);
  void (*pfModelCancel)(dm_io void *pvUser, dm_in const char *pcModelID);
  void (*pfModelDelete)(dm_io void *pvUser, dm_in const char *pcModelID);
  void (*pfCycleIdleMin)(dm_io void *pvUser);
  void (*pfToggleDict)(dm_io void *pvUser);
  void (*pfToggleAutostart)(dm_io void *pvUser);
  void (*pfCheckUpdate)(dm_io void *pvUser);
  void (*pfDownloadUpdate)(dm_io void *pvUser);
  void (*pfApplyUpdate)(dm_io void *pvUser);
  void (*pfSwitchTab)(dm_io void *pvUser, dm_in int iTab);
  void (*pfQuit)(dm_io void *pvUser);
  void *pvUser;
  /* YW-022 可选回调（置 NULL 完全向后兼容）：打开独立「关于一苇」窗 */
  void (*pfShowAbout)(dm_io void *pvUser);
  /* YW-039 可选回调（置 NULL 完全向后兼容）：切换「按键打断语音」开关 */
  void (*pfToggleVoiceKeyInterrupt)(dm_io void *pvUser);
} yw_tray_panel_ops_st;

typedef struct yw_tray_panel yw_tray_panel_t;

yw_tray_panel_t *yw_tray_panel_create(dm_in HINSTANCE hInst,
                                      dm_in const yw_tray_panel_ops_st *pstOps);
void yw_tray_panel_destroy(dm_io yw_tray_panel_t *pstPanel);

void yw_tray_panel_show(dm_io yw_tray_panel_t *pstPanel, dm_in POINT ptAnchor);
void yw_tray_panel_open_hotwords(dm_io yw_tray_panel_t *pstPanel, dm_in POINT ptAnchor);
void yw_tray_panel_hide(dm_io yw_tray_panel_t *pstPanel);
int yw_tray_panel_is_visible(dm_in const yw_tray_panel_t *pstPanel);
void yw_tray_panel_on_theme_change(dm_io yw_tray_panel_t *pstPanel);

void yw_tray_panel_set_runtime_status(dm_io yw_tray_panel_t *pstPanel, dm_in int bDaemonConnected,
                                      dm_in int bQwenReady, dm_in int bLargeDictReady);
void yw_tray_panel_set_local_asr_status(dm_io yw_tray_panel_t *pstPanel,
                                        dm_in const yw_win_local_asr_info_st *pstInfo);
void yw_tray_panel_set_voice_key_interrupt(dm_io yw_tray_panel_t *pstPanel, dm_in int bEnable);

void yw_tray_panel_update_state(dm_io yw_tray_panel_t *pstPanel,
                                dm_in const yw_shell_p1_snapshot_st *pstSnap,
                                dm_in const yw_shell_p1_hotword_list_st *pstHw,
                                dm_in int bAutostart, dm_in const wchar_t *pwNotice);

#ifdef __cplusplus
}
#endif

#endif /* YW_TRAY_PANEL_H */
