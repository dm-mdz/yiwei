/**
 ******************************************************************************
 * @file    yw_tools_panel.h
 * @brief   一苇工具 312px Win11 原生圆角浮窗、三态配对窗与文件拖放面板契约。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_TOOLS_PANEL_H
#define YW_TOOLS_PANEL_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <dm/type.h>
#include "yw_shell_p2.h"
#include "yw_tools_topo.h"

#ifdef __cplusplus
extern "C"
{
#endif

typedef struct yw_tools_panel yw_tools_panel_t;

typedef struct yw_tools_panel_ops
{
  void (*pfOnSetCapEnabled)(dm_io void *pvUser, dm_in int bEnabled);
  int (*pfOnSetCapHotkey)(dm_io void *pvUser, dm_in const char *pcHotkey, dm_out wchar_t *pwErrOut,
                          dm_in size_t uErrCap);
  void (*pfOnSetCapDir)(dm_io void *pvUser, dm_in const char *pcDirUtf8);
  void (*pfOnTriggerCapture)(dm_io void *pvUser, dm_in uint8 u8Mode);
  void (*pfOnSetShareEnabled)(dm_io void *pvUser, dm_in int bEnabled);
  void (*pfOnSetShareOptBool)(dm_io void *pvUser, dm_in uint8 u8OptKey, dm_in int bVal);
  void (*pfOnSetShareRecvDir)(dm_io void *pvUser, dm_in const char *pcDirUtf8);
  void (*pfOnRenewCode)(dm_io void *pvUser);
  void (*pfOnJoinPeer)(dm_io void *pvUser, dm_in const char *pcIp, dm_in uint16 u16Port,
                       dm_in const char *pcCode);
  void (*pfOnConfirmAsk)(dm_io void *pvUser, dm_in const char *pcPeerId, dm_in int bAllow);
  void (*pfOnForgetPeer)(dm_io void *pvUser, dm_in const char *pcPeerId);
  void (*pfOnMovePeer)(dm_io void *pvUser, dm_in const char *pcPeerId, dm_in int32 i32Gx,
                       dm_in int32 i32Gy);
  void (*pfOnSendFiles)(dm_io void *pvUser, dm_in const char *pcPeerId,
                        dm_in const char *const *ppcPaths, dm_in uint32 u32Cnt);
  void (*pfOnCancelXfer)(dm_io void *pvUser, dm_in uint32 u32XferId);
  void (*pfOnSetAutostart)(dm_io void *pvUser, dm_in int bEnabled);
  void (*pfSwitchTab)(dm_io void *pvUser, dm_in int iTab);
  void (*pfOnQuit)(dm_io void *pvUser);
  void *pvUser;
} yw_tools_panel_ops_st;

yw_tools_panel_t *yw_tools_panel_create(dm_in HINSTANCE hInst, dm_in HWND hwndOwner,
                                        dm_in const yw_tools_panel_ops_st *pstOps);
void yw_tools_panel_destroy(dm_io yw_tools_panel_t *pstPanel);

void yw_tools_panel_show_at(dm_io yw_tools_panel_t *pstPanel, dm_in POINT ptAnchor);
void yw_tools_panel_hide(dm_io yw_tools_panel_t *pstPanel);
int yw_tools_panel_is_visible(dm_in const yw_tools_panel_t *pstPanel);

void yw_tools_panel_update_state(dm_io yw_tools_panel_t *pstPanel,
                                 dm_in const yw_shell_p2_state_st *pstState,
                                 dm_in const char *pcSnapJson);
void yw_tools_panel_add_found(dm_io yw_tools_panel_t *pstPanel,
                              dm_in const yw_shell_share_ev_st *pstEv);
void yw_tools_panel_update_xfer(dm_io yw_tools_panel_t *pstPanel,
                                dm_in const yw_shell_share_xfer_ev_st *pstXfer);
void yw_tools_panel_set_notice(dm_io yw_tools_panel_t *pstPanel, dm_in const wchar_t *pwMsg,
                               dm_in int bIsError);
void yw_tools_panel_show_ask(dm_io yw_tools_panel_t *pstPanel, dm_in const char *pcPeerId,
                             dm_in const char *pcPeerName, dm_in const char *pcCode);
void yw_tools_panel_cancel_ask(dm_io yw_tools_panel_t *pstPanel, dm_in const char *pcPeerId);
void yw_tools_panel_refresh_theme(dm_io yw_tools_panel_t *pstPanel);

#ifdef __cplusplus
}
#endif

#endif /* YW_TOOLS_PANEL_H */
