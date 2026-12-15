/**
 ******************************************************************************
 * @file    yw_tray_panel.h
 * @brief   GTK4 312px 双页签统一设置面板（页签1：语音与输入；页签2：局域网传文件；0 悬浮球/截屏/KVM 假开关）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_TRAY_PANEL_H
#define YW_TRAY_PANEL_H

#include "yw_linux_evdev.h"
#include "yw_linux_ipc.h"
#include "yw_linux_ui_model.h"
#include <dm/type.h>
#include <gtk/gtk.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_TRAY_SHARE_PEER_MAX 16u
#define YW_TRAY_SHARE_DEFAULT_PORT 47800u

typedef struct yw_tray_share_peer
{
  char acId[40];
  char acName[72];
  char acIp[64];
  uint16_t u16Port;
  uint8_t u8Os;
  uint8_t bOnline;
} yw_tray_share_peer_st;

typedef struct yw_tray_panel_cbs
{
  void (*pfOnKeyInterruptChanged)(dm_io void *pvUser, dm_in uint8_t bEnable);
  void (*pfOnAutostartChanged)(dm_io void *pvUser, dm_in uint8_t bEnable);
  void (*pfOnModelUpdated)(dm_io void *pvUser);
  void *pvUser;
} yw_tray_panel_cbs_st;

typedef struct yw_tray_panel yw_tray_panel_t;
struct yw_tray_p2_ext_cbs;

/* 纯逻辑辅助（无需 GTK 显示连接，供 L1 单测直接断言） */
const char *yw_tray_panel_theme_css(dm_in uint8_t bDark);
/* YW_TEST_HOOK */
uint8_t yw_tray_panel_normalize_voice_lang(dm_in uint8_t u8RawLang);
/* YW_TEST_HOOK */
const char *yw_tray_panel_voice_lang_label(dm_in uint8_t u8Lang);
/* YW_TEST_HOOK */
const char *yw_tray_panel_tab_label(dm_in uint8_t u8Tab);
int yw_tray_panel_parse_host_port(dm_in const char *pcInput, dm_out char *pcHostOut,
                                  dm_in size_t uHostCap, dm_out uint16_t *pu16PortOut);
size_t yw_tray_panel_parse_share_snapshot(dm_in const char *pcJson,
                                          dm_out yw_tray_share_peer_st *pstPeers, dm_in size_t uCap);
void yw_tray_panel_read_gpu_prefs(dm_in const char *pcCfgPath, dm_out char *pcModelOut,
                                  dm_in size_t uModelCap, dm_out char *pcProvOut,
                                  dm_in size_t uProvCap);
int yw_tray_panel_data_file_path(dm_in const char *pcFilename, dm_out char *pcOut,
                                 dm_in size_t uCap);

/* GTK4 312px 双页签面板生命周期 */
yw_tray_panel_t *yw_tray_panel_create(dm_io GtkApplication *pstApp, dm_io yw_linux_ipc_t *pstIpc,
                                      dm_io yw_linux_panel_model_st *pstModel,
                                      dm_in const char *pcSelfExePath,
                                      dm_in const yw_tray_panel_cbs_st *pstCbs);
void yw_tray_panel_destroy(dm_io yw_tray_panel_t *pstPan);
void yw_tray_panel_show_tab(dm_io yw_tray_panel_t *pstPan, dm_in uint8_t u8Tab,
                            dm_in uint8_t bToggleIfVisible);
void yw_tray_panel_open_remote_asr(dm_io yw_tray_panel_t *pstPan);
void yw_tray_panel_refresh(dm_io yw_tray_panel_t *pstPan,
                           dm_in const yw_linux_evdev_status_st *pstEvStatus,
                           dm_in uint8_t bAutostart);
void yw_tray_panel_on_share_event(dm_io yw_tray_panel_t *pstPan,
                                  dm_in const yw_shell_share_ev_st *pstEv);
void yw_tray_panel_on_share_xfer(dm_io yw_tray_panel_t *pstPan,
                                 dm_in const yw_shell_share_xfer_ev_st *pstEv);
void yw_tray_panel_sync_p2(dm_io yw_tray_panel_t *pstPan);
void yw_tray_panel_set_p2_ext_cbs(dm_io yw_tray_panel_t *pstPan,
                                  dm_in const struct yw_tray_p2_ext_cbs *pstCbs);

#ifdef __cplusplus
}
#endif

#endif /* YW_TRAY_PANEL_H */
