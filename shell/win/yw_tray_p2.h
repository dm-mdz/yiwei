/**
 ******************************************************************************
 * @file    yw_tray_p2.h
 * @brief   Windows 托盘 P2 截图与键鼠互联子系统桥接（状态同步、通知分发、热键、剪贴板与回调）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_TRAY_P2_H
#define YW_TRAY_P2_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "yw_shell_ipc.h"
#include "yw_shell_p2.h"
#include "yw_tools_clip.h"
#include "yw_tools_panel.h"
#include "yw_win_pipe.h"

#ifdef __cplusplus
extern "C"
{
#endif

typedef struct yw_tray_p2_host_ops
{
  void (*pfRearmPipe)(dm_io void *pvUser);
  void (*pfSetAutostart)(dm_io void *pvUser, dm_in int bEnabled);
  void (*pfSwitchTab)(dm_io void *pvUser, dm_in int iTab);
  void (*pfQuit)(dm_io void *pvUser);
  void *pvUser;
} yw_tray_p2_host_ops_st;

typedef struct yw_tray_p2
{
  HWND hwndHost;
  UINT uTrayUid;
  int iCapHotkeyId;
  yw_win_pipe_st *pstPipe;
  yw_shell_ipc_t *pstIpc;
  yw_tray_p2_host_ops_st stHostOps;
  yw_tools_panel_t *pstToolsPanel;
  yw_tools_clip_st stClip;
  yw_shell_p2_state_st stState;
  char *pcSnapJson;
  size_t uSnapCap;
  int bSyncing;
  int bAutostart;
  int bCapHotkeyReg;
  UINT uCapHkMods;
  UINT uCapHkVk;
  char acLastCapHotkey[64];
} yw_tray_p2_st;

void yw_tray_p2_init(dm_out yw_tray_p2_st *pstP2, dm_in UINT uTrayUid, dm_in int iCapHotkeyId,
                     dm_in int bAutostart);
void yw_tray_p2_create_panel(dm_io yw_tray_p2_st *pstP2, dm_in HINSTANCE hInst, dm_in HWND hwndHost,
                             dm_io yw_win_pipe_st *pstPipe,
                             dm_in const yw_tray_p2_host_ops_st *pstHostOps);
void yw_tray_p2_bind_ipc(dm_io yw_tray_p2_st *pstP2, dm_io yw_shell_ipc_t *pstIpc);
void yw_tray_p2_fini(dm_io yw_tray_p2_st *pstP2);

void yw_tray_p2_sync(dm_io yw_tray_p2_st *pstP2, dm_in int bAutostart);
int yw_tray_p2_on_notify(dm_io yw_tray_p2_st *pstP2, dm_in const dm_plug_notify_st *pstNote);
void yw_tray_p2_on_autostart_changed(dm_io yw_tray_p2_st *pstP2, dm_in int bEnabled);
void yw_tray_p2_trigger_cap(dm_io yw_tray_p2_st *pstP2, dm_in uint8 u8Mode);
void yw_tray_p2_on_clipboard_update(dm_io yw_tray_p2_st *pstP2, dm_in HWND hwnd);
void yw_tray_p2_open_recv_dir(dm_in const yw_tray_p2_st *pstP2);

void yw_tray_p2_refresh_theme(dm_io yw_tray_p2_st *pstP2);
int yw_tray_p2_is_visible(dm_in const yw_tray_p2_st *pstP2);
void yw_tray_p2_show_at(dm_io yw_tray_p2_st *pstP2, dm_in POINT ptAnchor);
void yw_tray_p2_hide(dm_io yw_tray_p2_st *pstP2);

#ifdef __cplusplus
}
#endif

#endif /* YW_TRAY_P2_H */
