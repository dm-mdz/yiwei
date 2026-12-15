/**
 ******************************************************************************
 * @file    yw_tray_panel_p2.h
 * @brief   GTK4 312px 工具箱页签（截图区、可视化拓扑摆位图、键鼠共享开关、加密传文件与进度）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_TRAY_PANEL_P2_H
#define YW_TRAY_PANEL_P2_H

#include "yw_tray_panel.h"
#include <dm/type.h>
#include <gtk/gtk.h>

#ifdef __cplusplus
extern "C"
{
#endif

typedef struct yw_tray_panel_p2 yw_tray_panel_p2_t;

typedef void (*yw_tray_p2_show_tab_cb)(dm_io void *pvUser);

/* Wave 2 一行接线扩展回调（缺省时面板仍直接走 yw_shell_p2_* IPC RPC） */
typedef struct yw_tray_p2_ext_cbs
{
  void (*pfOnCaptureTrigger)(dm_io void *pvUser, dm_in uint8_t u8Mode);
  void (*pfOnCaptureEnabledChanged)(dm_io void *pvUser, dm_in uint8_t bEnabled);
  void (*pfOnCaptureDirChanged)(dm_io void *pvUser, dm_in const char *pcDirUtf8);
  void (*pfOnKvmOptsChanged)(dm_io void *pvUser, dm_in uint8_t bShareOn, dm_in uint8_t bKm,
                             dm_in uint8_t bTakeBack, dm_in uint8_t bEdgeGuard);
  void (*pfOnPeerPlaced)(dm_io void *pvUser, dm_in const char *pcPeerId, dm_in int32_t i32Gx,
                         dm_in int32_t i32Gy);
  void *pvUser;
} yw_tray_p2_ext_cbs_st;

yw_tray_panel_p2_t *yw_tray_panel_p2_create(dm_io GtkApplication *pstApp,
                                            dm_io GtkWindow *pstParentWin,
                                            dm_io yw_linux_ipc_t *pstIpc,
                                            dm_io yw_linux_panel_model_st *pstModel,
                                            dm_io GCancellable *pstCancel,
                                            dm_in yw_tray_p2_show_tab_cb pfShowTab,
                                            dm_io void *pvUser);
void yw_tray_panel_p2_set_ext_cbs(dm_io yw_tray_panel_p2_t *pstP2,
                                  dm_in const yw_tray_p2_ext_cbs_st *pstCbs);
void yw_tray_panel_p2_destroy(dm_io yw_tray_panel_p2_t *pstP2);
GtkWidget *yw_tray_panel_p2_widget(dm_io yw_tray_panel_p2_t *pstP2);
void yw_tray_panel_p2_refresh(dm_io yw_tray_panel_p2_t *pstP2);
void yw_tray_panel_p2_on_share_event(dm_io yw_tray_panel_p2_t *pstP2,
                                     dm_in const yw_shell_share_ev_st *pstEv);
void yw_tray_panel_p2_on_share_xfer(dm_io yw_tray_panel_p2_t *pstP2,
                                    dm_in const yw_shell_share_xfer_ev_st *pstEv);
void yw_tray_panel_p2_sync(dm_io yw_tray_panel_p2_t *pstP2);

#ifdef __cplusplus
}
#endif

#endif /* YW_TRAY_PANEL_P2_H */
