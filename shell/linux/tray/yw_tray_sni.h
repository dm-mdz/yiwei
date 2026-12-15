/**
 ******************************************************************************
 * @file    yw_tray_sni.h
 * @brief   Linux GIO 原生 GDBus StatusNotifierItem 与 com.canonical.dbusmenu 托盘模块。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_TRAY_SNI_H
#define YW_TRAY_SNI_H

#include "yw_linux_ui_model.h"
#include <dm/type.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

typedef enum yw_tray_sni_menu_id
{
  YW_SNI_ID_ROOT = 0,
  YW_SNI_ID_TOGGLE_LANG = 1,
  YW_SNI_ID_TOGGLE_VOICE = 2,
  YW_SNI_ID_SEP_1 = 3,
  YW_SNI_ID_COPY_LAST = 4,
  YW_SNI_ID_DRAFTS_SUB = 5,
  YW_SNI_ID_SEP_2 = 6,
  YW_SNI_ID_OPEN_PANEL = 7,
  YW_SNI_ID_OPEN_SHARE = 8,
  YW_SNI_ID_AUTOSTART = 9,
  YW_SNI_ID_CHECK_UPDATE = 10,
  YW_SNI_ID_SEP_3 = 11,
  YW_SNI_ID_QUIT = 12,
  YW_SNI_ID_DRAFT_BASE = 100,
  YW_SNI_ID_DRAFT_SEP = 109,
  YW_SNI_ID_DRAFT_CLEAR = 110
} yw_tray_sni_menu_id_et;

typedef struct yw_tray_sni_menu_snapshot
{
  char acLangLabel[48];
  char acVoiceLabel[48];
  char acDraftSubLabel[64];
  uint8_t bCanCopyLast;
  uint8_t bAutostart;
  uint8_t u8DraftCount;
  uint8_t u8Pad;
  char aacDraftLabels[YW_SHELL_VOICE_DRAFT_MAX_ITEMS][160];
} yw_tray_sni_menu_snapshot_st;

typedef struct yw_tray_sni_cbs
{
  void (*pfOnActivate)(dm_io void *pvUser, dm_in uint8_t u8Tab);
  void (*pfOnToggleLang)(dm_io void *pvUser);
  void (*pfOnToggleVoice)(dm_io void *pvUser);
  void (*pfOnCopyDraft)(dm_io void *pvUser, dm_in uint32_t u32DraftIdx);
  void (*pfOnClearDrafts)(dm_io void *pvUser);
  void (*pfOnToggleAutostart)(dm_io void *pvUser);
  void (*pfOnCheckUpdate)(dm_io void *pvUser);
  void (*pfOnThemeChanged)(dm_io void *pvUser, dm_in uint8_t bDark);
  void (*pfOnQuit)(dm_io void *pvUser);
  void *pvUser;
} yw_tray_sni_cbs_st;

typedef struct yw_tray_sni yw_tray_sni_t;

/* YW_TEST_HOOK: 纯逻辑辅助（无需 D-Bus 会话，供 L1 单测直接校验） */
const char *yw_tray_sni_icon_name(dm_in uint8_t bDarkTheme);
/* YW_TEST_HOOK */
void yw_tray_sni_build_menu_snapshot(dm_in const yw_linux_panel_model_st *pstPanel,
                                     dm_in uint8_t bAutostart,
                                     dm_out yw_tray_sni_menu_snapshot_st *pstOut);
/* YW_TEST_HOOK */
int yw_tray_sni_resolve_icon_dir(dm_out char *pcOut, dm_in size_t uCap);
/* YW_TEST_HOOK */
int yw_tray_sni_build_icon_pixmap_data(dm_in const char *pcAssetDir, dm_in int iSize,
                                       dm_out uint8_t *pu8ArgbOut, dm_in size_t uCap);
/* GNOME 扩展活跃标记路径解析与校验（拒 symlink / 非本 UID / 宽松权限 / 死 PID / 非 gnome-shell） */
int yw_tray_sni_gnome_ext_active_path(dm_out char *pcOut, dm_in size_t uCap);
int yw_tray_sni_probe_gnome_ext_active(dm_in const char *pcActivePath);
/* YW_TEST_HOOK */
int yw_tray_sni_probe_gnome_ext_active_ex(dm_in const char *pcActivePath,
                                          dm_in const char *pcExpectedComm);
/* YW_TEST_HOOK */
int yw_tray_sni_format_bus_name(dm_in unsigned long ulPid, dm_in uint32_t u32Seq,
                                dm_out char *pcOut, dm_in size_t uCap);
/* YW_TEST_HOOK */
uint8_t yw_tray_sni_is_registered(dm_in const yw_tray_sni_t *pstSni);
/* YW_TEST_HOOK */
uint32_t yw_tray_sni_bus_seq(dm_in const yw_tray_sni_t *pstSni);
/* YW_TEST_HOOK */
const char *yw_tray_sni_bus_name(dm_in const yw_tray_sni_t *pstSni);
/* YW_TEST_HOOK: 纯内存离线实例（不连 D-Bus 会话，供 L1 状态机单测） */
yw_tray_sni_t *yw_tray_sni_create_offline(dm_in const yw_tray_sni_cbs_st *pstCbs);

/* D-Bus SNI + dbusmenu 生命周期 */
yw_tray_sni_t *yw_tray_sni_create(dm_in const yw_tray_sni_cbs_st *pstCbs,
                                  dm_in const char *pcIconThemePath);
void yw_tray_sni_destroy(dm_io yw_tray_sni_t *pstSni);
void yw_tray_sni_set_registered(dm_io yw_tray_sni_t *pstSni, dm_in uint8_t bRegistered);
void yw_tray_sni_update(dm_io yw_tray_sni_t *pstSni, dm_in const yw_linux_panel_model_st *pstPanel,
                        dm_in uint8_t bAutostart);
uint8_t yw_tray_sni_is_watcher_online(dm_in const yw_tray_sni_t *pstSni);

#ifdef __cplusplus
}
#endif

#endif /* YW_TRAY_SNI_H */
