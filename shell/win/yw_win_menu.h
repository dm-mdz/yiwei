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

#include "yw_shell_p1.h"
#include <dm/type.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* ==================== YW-106 悬浮球「快捷小工具与语音设置」分组菜单命令 ID ==================== */
#define YW_WIN_IDM_TB_CAPTURE 5200u
#define YW_WIN_IDM_TB_MODEL_AUTO 5210u
#define YW_WIN_IDM_TB_MODEL_QWEN3 5211u
#define YW_WIN_IDM_TB_MODEL_SENSEVOICE 5212u
#define YW_WIN_IDM_TB_MODEL_REMOTE 5213u
#define YW_WIN_IDM_TB_MODEL_REMOTE_CFG 5214u
#define YW_WIN_IDM_TB_MODEL_MANAGE 5215u
#define YW_WIN_IDM_TB_LANG_AUTO 5220u
#define YW_WIN_IDM_TB_LANG_ZH 5221u
#define YW_WIN_IDM_TB_LANG_EN 5222u
#define YW_WIN_IDM_TB_MIC_BASE 5300u
#define YW_WIN_IDM_TB_MIC_OFFLINE 5399u

typedef struct yw_win_menu_mic_item
{
  const char *pcName;
  uint8 u8IsDefault;
} yw_win_menu_mic_item_st;

typedef struct yw_win_toolbox_menu_state
{
  char acCapHotkey[64];
  int bCapEnabled;
  uint8 u8VoiceLang;
  char acMicDev[128];
  yw_shell_p1_audio_dev_list_st stMics;
  yw_shell_asr_model_pref_et eLocalPref;
  int bQwen3Ready;
  int bSenseVoiceReady;
  int bRemoteConfigured;
  int bRemoteEnabled;
  char acRemoteLabel[96]; /* 来自 yw_shell_remote_asr_format_menu_label() */
} yw_win_toolbox_menu_state_st;

/* KB135788 防卡死弹出菜单（SetForegroundWindow + TrackPopupMenu + PostMessage(WM_NULL) +
 * 可选原前台窗恢复）。uFlags 含 TPM_RETURNCMD 时返回选中命令 ID，否则返回 TrackPopupMenu 原值。 */
UINT yw_win_menu_track(dm_in HWND hwndOwner, dm_in HMENU hMenu, dm_in UINT uFlags, dm_in POINT pt,
                       dm_in int bRestorePrevFg);

/* 构建麦克风子菜单：自动（跟随系统）+ 设备列表（标「（默认）」）+ 离线当前设备（标「（未连接）」） */
HMENU yw_win_menu_build_mics_items(dm_in const char *pcCurMic,
                                   dm_in const yw_win_menu_mic_item_st *pstItems,
                                   dm_in uint32 u32Count, dm_in UINT uIdBase, dm_in UINT uIdOffline,
                                   dm_in int bGrayOffline);

/* 将原始截图快捷键（如 "shift+ctrl+a"）规范化为 Windows 展示文案（如 L"Ctrl+Shift+A"） */
/* YW_TEST_HOOK */
void yw_win_menu_format_cap_hotkey(dm_in const char *pcRaw, dm_out wchar_t *pwOut,
                                   dm_in size_t uCap);

/* 构建悬浮球第 3 键「快捷小工具与语音设置」Win32 原生分组菜单（快捷工具 / 语音设置二级级联） */
HMENU yw_win_menu_build_toolbox(dm_in const yw_win_toolbox_menu_state_st *pstSt);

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
