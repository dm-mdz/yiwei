/**
 ******************************************************************************
 * @file    yw_win_menu.h
 * @brief   Windows KB135788 防卡死弹出菜单与麦克风级联子菜单公共构建器（纯 user32）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_WIN_MENU_H
#define YW_WIN_MENU_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <dm/type.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

typedef struct yw_win_menu_mic_item
{
  const char *pcName;
  uint8 u8IsDefault;
} yw_win_menu_mic_item_st;

/* KB135788 防卡死弹出菜单（SetForegroundWindow + TrackPopupMenu + PostMessage(WM_NULL) +
 * 可选原前台窗恢复）。uFlags 含 TPM_RETURNCMD 时返回选中命令 ID，否则返回 TrackPopupMenu 原值。 */
UINT yw_win_menu_track(dm_in HWND hwndOwner, dm_in HMENU hMenu, dm_in UINT uFlags, dm_in POINT pt,
                       dm_in int bRestorePrevFg);

/* 构建麦克风子菜单：自动（跟随系统）+ 设备列表（标「（默认）」）+ 离线当前设备（标「（未连接）」） */
HMENU yw_win_menu_build_mics_items(dm_in const char *pcCurMic,
                                   dm_in const yw_win_menu_mic_item_st *pstItems,
                                   dm_in uint32 u32Count, dm_in UINT uIdBase, dm_in UINT uIdOffline,
                                   dm_in int bGrayOffline);

#if defined(YW_SHELL_P1_H)
static inline HMENU yw_win_menu_build_mics(dm_in const char *pcCurMic,
                                           dm_in const yw_shell_p1_audio_dev_list_st *pstList,
                                           dm_in UINT uIdBase, dm_in UINT uIdOffline,
                                           dm_in int bGrayOffline)
{
  yw_win_menu_mic_item_st astItems[YW_IPC_AUDIO_DEV_MAX];
  uint32 u32Cnt = (NULL != pstList) ? pstList->u32Count : 0u;
  uint32 u32I = 0u;

  if (u32Cnt > YW_IPC_AUDIO_DEV_MAX)
  {
    u32Cnt = YW_IPC_AUDIO_DEV_MAX;
  }
  for (u32I = 0u; u32I < u32Cnt; u32I++)
  {
    astItems[u32I].pcName = pstList->astDevs[u32I].acName;
    astItems[u32I].u8IsDefault = pstList->astDevs[u32I].u8IsDefault;
  }
  return yw_win_menu_build_mics_items(pcCurMic, astItems, u32Cnt, uIdBase, uIdOffline,
                                      bGrayOffline);
}
#endif

#ifdef __cplusplus
}
#endif

#endif /* YW_WIN_MENU_H */
