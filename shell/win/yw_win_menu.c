/**
 ******************************************************************************
 * @file    yw_win_menu.c
 * @brief   Windows KB135788 防卡死弹出菜单与麦克风子菜单构建器实现（纯 Win32，0 外部依赖）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_win_menu.h"
#include "yw_win_common.h"

#include <stdio.h>
#include <string.h>
#include <wchar.h>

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

static void yw__menu_wbuf_append(dm_io wchar_t *pwOut, dm_in size_t uCap, dm_io size_t *puPos,
                                 dm_in const wchar_t *pwSrc)
{
  size_t uPos = 0u;

  if ((NULL == pwOut) || (0u == uCap) || (NULL == puPos) || (NULL == pwSrc))
  {
    return;
  }
  uPos = *puPos;
  if (uPos >= uCap)
  {
    return;
  }
  while ((L'\0' != *pwSrc) && ((uPos + 1u) < uCap))
  {
    pwOut[uPos++] = *pwSrc++;
  }
  pwOut[uPos] = L'\0';
  *puPos = uPos;
  return;
}

static void yw__menu_format_key_tok(dm_in const char *pcLow, dm_in size_t uLen,
                                    dm_out wchar_t *pwKey, dm_in size_t uKeyCap)
{
  size_t uI = 0u;

  if ((NULL == pcLow) || (0u == uLen) || (NULL == pwKey) || (uKeyCap < 2u))
  {
    return;
  }
  pwKey[0] = L'\0';
  if ((1u == uLen) && (pcLow[0] >= 'a') && (pcLow[0] <= 'z'))
  {
    pwKey[0] = (wchar_t)(L'A' + (pcLow[0] - 'a'));
    pwKey[1] = L'\0';
    return;
  }
  if ((1u == uLen) && (pcLow[0] >= '0') && (pcLow[0] <= '9'))
  {
    pwKey[0] = (wchar_t)pcLow[0];
    pwKey[1] = L'\0';
    return;
  }
  if (('f' == pcLow[0]) && (uLen >= 2u) && (uLen <= 3u))
  {
    int iNum = 0;
    int bAllDig = 1;
    for (uI = 1u; uI < uLen; uI++)
    {
      if ((pcLow[uI] < '0') || (pcLow[uI] > '9'))
      {
        bAllDig = 0;
        break;
      }
      iNum = (iNum * 10) + (int)(pcLow[uI] - '0');
    }
    if ((0 != bAllDig) && (iNum >= 1) && (iNum <= 24))
    {
      (void)_snwprintf(pwKey, uKeyCap, L"F%d", iNum);
      pwKey[uKeyCap - 1u] = L'\0';
      return;
    }
  }
  if (0 == strcmp(pcLow, "space")) (void)lstrcpynW(pwKey, L"Space", (int)uKeyCap);
  else if ((0 == strcmp(pcLow, "esc")) || (0 == strcmp(pcLow, "escape")))
    (void)lstrcpynW(pwKey, L"Esc", (int)uKeyCap);
  else if (0 == strcmp(pcLow, "tab")) (void)lstrcpynW(pwKey, L"Tab", (int)uKeyCap);
  else if ((0 == strcmp(pcLow, "enter")) || (0 == strcmp(pcLow, "return")))
    (void)lstrcpynW(pwKey, L"Enter", (int)uKeyCap);
  else if (0 == strcmp(pcLow, "backspace")) (void)lstrcpynW(pwKey, L"Backspace", (int)uKeyCap);
  else if ((0 == strcmp(pcLow, "delete")) || (0 == strcmp(pcLow, "del")))
    (void)lstrcpynW(pwKey, L"Del", (int)uKeyCap);
  else if ((0 == strcmp(pcLow, "insert")) || (0 == strcmp(pcLow, "ins")))
    (void)lstrcpynW(pwKey, L"Ins", (int)uKeyCap);
  else if (0 == strcmp(pcLow, "home")) (void)lstrcpynW(pwKey, L"Home", (int)uKeyCap);
  else if (0 == strcmp(pcLow, "end")) (void)lstrcpynW(pwKey, L"End", (int)uKeyCap);
  else if ((0 == strcmp(pcLow, "pageup")) || (0 == strcmp(pcLow, "pgup")))
    (void)lstrcpynW(pwKey, L"PgUp", (int)uKeyCap);
  else if ((0 == strcmp(pcLow, "pagedown")) || (0 == strcmp(pcLow, "pgdn")))
    (void)lstrcpynW(pwKey, L"PgDn", (int)uKeyCap);
  else if ((0 == strcmp(pcLow, "printscreen")) || (0 == strcmp(pcLow, "prtsc")) ||
           (0 == strcmp(pcLow, "print")))
    (void)lstrcpynW(pwKey, L"PrtSc", (int)uKeyCap);
  else if (0 == strcmp(pcLow, "up")) (void)lstrcpynW(pwKey, L"Up", (int)uKeyCap);
  else if (0 == strcmp(pcLow, "down")) (void)lstrcpynW(pwKey, L"Down", (int)uKeyCap);
  else if (0 == strcmp(pcLow, "left")) (void)lstrcpynW(pwKey, L"Left", (int)uKeyCap);
  else if (0 == strcmp(pcLow, "right")) (void)lstrcpynW(pwKey, L"Right", (int)uKeyCap);
  else
  {
    size_t uOut = 0u;
    for (uI = 0u; (uI < uLen) && ((uOut + 1u) < uKeyCap); uI++)
    {
      unsigned char u8Ch = (unsigned char)pcLow[uI];
      if ((u8Ch < 0x20u) || (u8Ch > 0x7Eu)) continue;
      if ((0u == uOut) && (u8Ch >= (unsigned char)'a') && (u8Ch <= (unsigned char)'z'))
      {
        pwKey[uOut++] = (wchar_t)(L'A' + (u8Ch - (unsigned char)'a'));
      }
      else
      {
        pwKey[uOut++] = (wchar_t)u8Ch;
      }
    }
    pwKey[uOut] = L'\0';
  }
  return;
}

void yw_win_menu_format_cap_hotkey(dm_in const char *pcRaw, dm_out wchar_t *pwOut,
                                   dm_in size_t uCap)
{
  const char *p = pcRaw;
  int bCtrl = 0;
  int bAlt = 0;
  int bShift = 0;
  int bWin = 0;
  wchar_t awKey[32] = {0};
  size_t uPos = 0u;

  if ((NULL == pwOut) || (0u == uCap))
  {
    return;
  }
  pwOut[0] = L'\0';
  if ((NULL == pcRaw) || ('\0' == pcRaw[0]))
  {
    yw__menu_wbuf_append(pwOut, uCap, &uPos, L"Ctrl+Shift+A");
    return;
  }

  while ('\0' != *p)
  {
    char acTok[32];
    size_t uLen = 0u;
    while (('\0' != *p) && ((' ' == *p) || ('\t' == *p) || ('\r' == *p) || ('\n' == *p)))
    {
      p++;
    }
    while (('\0' != *p) && ('+' != *p))
    {
      char c = *p++;
      if ((uLen + 1u) < sizeof(acTok))
      {
        acTok[uLen++] = ((c >= 'A') && (c <= 'Z')) ? (char)(c + ('a' - 'A')) : c;
      }
    }
    if ('+' == *p)
    {
      p++;
    }
    while ((uLen > 0u) && ((' ' == acTok[uLen - 1u]) || ('\t' == acTok[uLen - 1u]) ||
                           ('\r' == acTok[uLen - 1u]) || ('\n' == acTok[uLen - 1u])))
    {
      uLen--;
    }
    acTok[uLen] = '\0';
    if (0u == uLen)
    {
      continue;
    }
    if ((0 == strcmp(acTok, "ctrl")) || (0 == strcmp(acTok, "control")))
    {
      bCtrl = 1;
    }
    else if ((0 == strcmp(acTok, "alt")) || (0 == strcmp(acTok, "option")))
    {
      bAlt = 1;
    }
    else if (0 == strcmp(acTok, "shift"))
    {
      bShift = 1;
    }
    else if ((0 == strcmp(acTok, "win")) || (0 == strcmp(acTok, "super")) ||
             (0 == strcmp(acTok, "meta")) || (0 == strcmp(acTok, "cmd")))
    {
      bWin = 1;
    }
    else
    {
      yw__menu_format_key_tok(acTok, uLen, awKey, sizeof(awKey) / sizeof(awKey[0]));
    }
  }

  if ((0 == bCtrl) && (0 == bAlt) && (0 == bShift) && (0 == bWin) && (L'\0' == awKey[0]))
  {
    yw__menu_wbuf_append(pwOut, uCap, &uPos, L"Ctrl+Shift+A");
    return;
  }
  if (0 != bCtrl)
  {
    yw__menu_wbuf_append(pwOut, uCap, &uPos, L"Ctrl");
  }
  if (0 != bAlt)
  {
    if (uPos > 0u) yw__menu_wbuf_append(pwOut, uCap, &uPos, L"+");
    yw__menu_wbuf_append(pwOut, uCap, &uPos, L"Alt");
  }
  if (0 != bShift)
  {
    if (uPos > 0u) yw__menu_wbuf_append(pwOut, uCap, &uPos, L"+");
    yw__menu_wbuf_append(pwOut, uCap, &uPos, L"Shift");
  }
  if (0 != bWin)
  {
    if (uPos > 0u) yw__menu_wbuf_append(pwOut, uCap, &uPos, L"+");
    yw__menu_wbuf_append(pwOut, uCap, &uPos, L"Win");
  }
  if (L'\0' != awKey[0])
  {
    if (uPos > 0u) yw__menu_wbuf_append(pwOut, uCap, &uPos, L"+");
    yw__menu_wbuf_append(pwOut, uCap, &uPos, awKey);
  }
  return;
}

static HMENU yw__menu_build_models_sub(dm_in const yw_win_toolbox_menu_state_st *pstSt)
{
  HMENU hSub = CreatePopupMenu();
  int bRemoteOn = 0;
  UINT uFlAuto = MF_STRING;
  UINT uFlQwen = MF_STRING;
  UINT uFlSv = MF_STRING;

  if (NULL == hSub)
  {
    return NULL;
  }
  bRemoteOn = ((0 != pstSt->bRemoteConfigured) && (0 != pstSt->bRemoteEnabled)) ? 1 : 0;

  /* 段一：本地离线模型 */
  (void)AppendMenuW(hSub, MF_STRING | MF_DISABLED | MF_GRAYED, 0u, L"本地离线模型");
  if ((0 == bRemoteOn) && (YW_SHELL_ASR_PREF_AUTO == pstSt->eLocalPref))
  {
    uFlAuto |= MF_CHECKED;
  }
  (void)AppendMenuW(hSub, uFlAuto, YW_WIN_IDM_TB_MODEL_AUTO, L"自动（默认偏好）");

  if ((0 == bRemoteOn) && (YW_SHELL_ASR_PREF_QWEN3 == pstSt->eLocalPref))
  {
    uFlQwen |= MF_CHECKED;
  }
  if (0 == pstSt->bQwen3Ready)
  {
    uFlQwen |= (MF_DISABLED | MF_GRAYED);
  }
  (void)AppendMenuW(hSub, uFlQwen, YW_WIN_IDM_TB_MODEL_QWEN3,
                    (0 != pstSt->bQwen3Ready) ? L"Qwen3-ASR（高精度）" : L"Qwen3-ASR（未下载）");

  if ((0 == bRemoteOn) && (YW_SHELL_ASR_PREF_SENSEVOICE == pstSt->eLocalPref))
  {
    uFlSv |= MF_CHECKED;
  }
  if (0 == pstSt->bSenseVoiceReady)
  {
    uFlSv |= (MF_DISABLED | MF_GRAYED);
  }
  (void)AppendMenuW(hSub, uFlSv, YW_WIN_IDM_TB_MODEL_SENSEVOICE,
                    (0 != pstSt->bSenseVoiceReady) ? L"SenseVoice v2（快速轻量）"
                                                   : L"SenseVoice v2（未下载）");

  /* 段二：远端 / 局域网语音服务 */
  (void)AppendMenuW(hSub, MF_SEPARATOR, 0u, NULL);
  (void)AppendMenuW(hSub, MF_STRING | MF_DISABLED | MF_GRAYED, 0u, L"远端 / 局域网语音服务");
  if (0 != pstSt->bRemoteConfigured)
  {
    wchar_t awRemote[128] = {0};
    UINT uFlRem = (0 != bRemoteOn) ? (MF_STRING | MF_CHECKED) : MF_STRING;
    if ('\0' != pstSt->acRemoteLabel[0])
    {
      (void)MultiByteToWideChar(CP_UTF8, 0u, pstSt->acRemoteLabel, -1, awRemote,
                                (int)(sizeof(awRemote) / sizeof(awRemote[0])) - 1);
      awRemote[(sizeof(awRemote) / sizeof(awRemote[0])) - 1u] = L'\0';
    }
    if (L'\0' == awRemote[0])
    {
      (void)lstrcpynW(awRemote, L"远端语音服务", (int)(sizeof(awRemote) / sizeof(awRemote[0])));
    }
    (void)AppendMenuW(hSub, uFlRem, YW_WIN_IDM_TB_MODEL_REMOTE, awRemote);
  }
  else
  {
    (void)AppendMenuW(hSub, MF_STRING, YW_WIN_IDM_TB_MODEL_REMOTE_CFG, L"配置远端语音服务…");
  }

  /* 段三：管理入口 */
  (void)AppendMenuW(hSub, MF_SEPARATOR, 0u, NULL);
  (void)AppendMenuW(hSub, MF_STRING, YW_WIN_IDM_TB_MODEL_MANAGE, L"管理模型与远端配置…");
  return hSub;
}

static HMENU yw__menu_build_lang_sub(dm_in uint8 u8VoiceLang)
{
  HMENU hSub = CreatePopupMenu();

  if (NULL == hSub)
  {
    return NULL;
  }
  (void)AppendMenuW(hSub,
                    (YW_WIN_VOICE_LANG_AUTO == u8VoiceLang) ? (MF_STRING | MF_CHECKED) : MF_STRING,
                    YW_WIN_IDM_TB_LANG_AUTO, L"中英自动");
  (void)AppendMenuW(hSub,
                    (YW_WIN_VOICE_LANG_ZH == u8VoiceLang) ? (MF_STRING | MF_CHECKED) : MF_STRING,
                    YW_WIN_IDM_TB_LANG_ZH, L"仅中文");
  (void)AppendMenuW(hSub,
                    (YW_WIN_VOICE_LANG_EN == u8VoiceLang) ? (MF_STRING | MF_CHECKED) : MF_STRING,
                    YW_WIN_IDM_TB_LANG_EN, L"仅英文");
  return hSub;
}

HMENU yw_win_menu_build_toolbox(dm_in const yw_win_toolbox_menu_state_st *pstSt)
{
  HMENU hMenu = NULL;
  HMENU hMicSub = NULL;
  HMENU hModelSub = NULL;
  HMENU hLangSub = NULL;
  wchar_t awHk[64] = {0};
  wchar_t awCap[128] = {0};

  if (NULL == pstSt)
  {
    return NULL;
  }
  hMenu = CreatePopupMenu();
  if (NULL == hMenu)
  {
    return NULL;
  }

  /* 分组一：快捷工具 */
  (void)AppendMenuW(hMenu, MF_STRING | MF_DISABLED | MF_GRAYED, 0u, L"快捷工具");
  yw_win_menu_format_cap_hotkey(pstSt->acCapHotkey, awHk, sizeof(awHk) / sizeof(awHk[0]));
  if (L'\0' != awHk[0])
  {
    (void)_snwprintf(awCap, sizeof(awCap) / sizeof(awCap[0]), L"截图\t%ls", awHk);
    awCap[(sizeof(awCap) / sizeof(awCap[0])) - 1u] = L'\0';
    (void)AppendMenuW(hMenu, MF_STRING, YW_WIN_IDM_TB_CAPTURE, awCap);
  }
  else
  {
    (void)AppendMenuW(hMenu, MF_STRING, YW_WIN_IDM_TB_CAPTURE, L"截图");
  }

  /* 分组二：语音设置 */
  (void)AppendMenuW(hMenu, MF_SEPARATOR, 0u, NULL);
  (void)AppendMenuW(hMenu, MF_STRING | MF_DISABLED | MF_GRAYED, 0u, L"语音设置");

  hMicSub = yw_win_menu_build_mics(pstSt->acMicDev, &pstSt->stMics, YW_WIN_IDM_TB_MIC_BASE,
                                   YW_WIN_IDM_TB_MIC_OFFLINE, 0);
  if (NULL != hMicSub)
  {
    if (!AppendMenuW(hMenu, MF_POPUP, (UINT_PTR)hMicSub, L"输入麦克风"))
    {
      (void)DestroyMenu(hMicSub);
    }
  }

  hModelSub = yw__menu_build_models_sub(pstSt);
  if (NULL != hModelSub)
  {
    if (!AppendMenuW(hMenu, MF_POPUP, (UINT_PTR)hModelSub, L"语音模型"))
    {
      (void)DestroyMenu(hModelSub);
    }
  }

  hLangSub = yw__menu_build_lang_sub(pstSt->u8VoiceLang);
  if (NULL != hLangSub)
  {
    if (!AppendMenuW(hMenu, MF_POPUP, (UINT_PTR)hLangSub, L"识别语种"))
    {
      (void)DestroyMenu(hLangSub);
    }
  }
  return hMenu;
}
