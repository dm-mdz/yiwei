/**
 ******************************************************************************
 * @file    yw_win_menu.c
 * @brief   Windows KB135788 防卡死弹出菜单与麦克风子菜单构建器实现（纯 Win32，0 外部依赖）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_win_menu.h"

#include <stdio.h>
#include <string.h>

UINT yw_win_menu_track(dm_in HWND hwndOwner, dm_in HMENU hMenu, dm_in UINT uFlags, dm_in POINT pt,
                       dm_in int bRestorePrevFg)
{
  HWND hwndPrevFg = (0 != bRestorePrevFg) ? GetForegroundWindow() : NULL;
  UINT uCmd = 0u;

  if ((NULL == hwndOwner) || (NULL == hMenu))
  {
    return 0u;
  }
  (void)SetForegroundWindow(hwndOwner);
  uCmd = (UINT)TrackPopupMenu(hMenu, uFlags, pt.x, pt.y, 0, hwndOwner, NULL);
  (void)PostMessageW(hwndOwner, WM_NULL, 0, 0);
  if ((0 != bRestorePrevFg) && (GetForegroundWindow() == hwndOwner) && (NULL != hwndPrevFg) &&
      (hwndPrevFg != hwndOwner) && IsWindow(hwndPrevFg))
  {
    (void)SetForegroundWindow(hwndPrevFg);
  }
  return uCmd;
}

HMENU yw_win_menu_build_mics_items(dm_in const char *pcCurMic,
                                   dm_in const yw_win_menu_mic_item_st *pstItems,
                                   dm_in uint32 u32Count, dm_in UINT uIdBase, dm_in UINT uIdOffline,
                                   dm_in int bGrayOffline)
{
  const char *pcCur = (NULL != pcCurMic) ? pcCurMic : "";
  HMENU hSub = CreatePopupMenu();
  uint32 u32I = 0u;
  int bFoundCur = ('\0' == pcCur[0]) ? 1 : 0;

  if (NULL == hSub)
  {
    return NULL;
  }
  /* 自动（跟随系统） */
  (void)AppendMenuW(hSub, ('\0' == pcCur[0]) ? (MF_STRING | MF_CHECKED) : MF_STRING, uIdBase,
                    L"\x81EA\x52A8\xFF08\x8DDF\x968F\x7CFB\x7EDF\xFF09");
  for (u32I = 0u; (NULL != pstItems) && (u32I < u32Count); u32I++)
  {
    const char *pcName = pstItems[u32I].pcName;
    wchar_t awName[160];
    wchar_t awItem[192];
    int bIsCur = 0;
    UINT uFl = MF_STRING;

    if ((NULL == pcName) || ('\0' == pcName[0]))
    {
      continue;
    }
    bIsCur = (0 == strcmp(pcCur, pcName)) ? 1 : 0;
    if (0 != bIsCur)
    {
      bFoundCur = 1;
      uFl = MF_STRING | MF_CHECKED;
    }
    awName[0] = L'\0';
    (void)MultiByteToWideChar(CP_UTF8, 0u, pcName, -1, awName, 160);
    awName[159] = L'\0';
    if (0u != pstItems[u32I].u8IsDefault)
    {
      (void)_snwprintf(awItem, 192u, L"%ls\xFF08\x9ED8\x8BA4\xFF09", awName);
      awItem[191] = L'\0';
      (void)AppendMenuW(hSub, uFl, uIdBase + 1u + u32I, awItem);
    }
    else
    {
      (void)AppendMenuW(hSub, uFl, uIdBase + 1u + u32I, awName);
    }
  }
  if ((0 == bFoundCur) && ('\0' != pcCur[0]))
  {
    wchar_t awCur[160];
    wchar_t awOff[192];
    UINT uOffFl = (0 != bGrayOffline) ? (MF_STRING | MF_CHECKED | MF_GRAYED)
                                      : (MF_STRING | MF_CHECKED);
    awCur[0] = L'\0';
    (void)MultiByteToWideChar(CP_UTF8, 0u, pcCur, -1, awCur, 160);
    awCur[159] = L'\0';
    (void)_snwprintf(awOff, 192u, L"%ls\xFF08\x672A\x8FDE\x63A5\xFF09", awCur);
    awOff[191] = L'\0';
    (void)AppendMenuW(hSub, uOffFl, uIdOffline, awOff);
  }
  return hSub;
}
