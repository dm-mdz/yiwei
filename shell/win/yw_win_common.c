/**
 ******************************************************************************
 * @file    yw_win_common.c
 * @brief   Windows 外壳公共纯 C 工具实现：VK 映射、角标优先级、单写者仲裁、主题与自启。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_win_common.h"

#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

/* Windows 虚拟键码常量（不依赖 <windows.h>，便于跨平台单测） */
#define YW__VK_BACK 0x08u
#define YW__VK_TAB 0x09u
#define YW__VK_RETURN 0x0Du
#define YW__VK_SHIFT 0x10u
#define YW__VK_CONTROL 0x11u
#define YW__VK_MENU 0x12u
#define YW__VK_CAPITAL 0x14u
#define YW__VK_ESCAPE 0x1Bu
#define YW__VK_SPACE 0x20u
#define YW__VK_PRIOR 0x21u
#define YW__VK_NEXT 0x22u
#define YW__VK_END 0x23u
#define YW__VK_HOME 0x24u
#define YW__VK_LEFT 0x25u
#define YW__VK_UP 0x26u
#define YW__VK_RIGHT 0x27u
#define YW__VK_DOWN 0x28u
#define YW__VK_DELETE 0x2Eu
#define YW__VK_LWIN 0x5Bu
#define YW__VK_RWIN 0x5Cu
#define YW__VK_NUMPAD0 0x60u
#define YW__VK_NUMPAD9 0x69u
#define YW__VK_MULTIPLY 0x6Au
#define YW__VK_ADD 0x6Bu
#define YW__VK_SUBTRACT 0x6Du
#define YW__VK_DECIMAL 0x6Eu
#define YW__VK_DIVIDE 0x6Fu
#define YW__VK_F1 0x70u
#define YW__VK_F24 0x87u
#define YW__VK_LSHIFT 0xA0u
#define YW__VK_RSHIFT 0xA1u
#define YW__VK_LCONTROL 0xA2u
#define YW__VK_RCONTROL 0xA3u
#define YW__VK_LMENU 0xA4u
#define YW__VK_RMENU 0xA5u
#define YW__VK_OEM_1 0xBAu
#define YW__VK_OEM_PLUS 0xBBu
#define YW__VK_OEM_COMMA 0xBCu
#define YW__VK_OEM_MINUS 0xBDu
#define YW__VK_OEM_PERIOD 0xBEu
#define YW__VK_OEM_2 0xBFu
#define YW__VK_OEM_3 0xC0u
#define YW__VK_OEM_4 0xDBu
#define YW__VK_OEM_5 0xDCu
#define YW__VK_OEM_6 0xDDu
#define YW__VK_OEM_7 0xDEu
#define YW__VK_OEM_8 0xDFu
#define YW__VK_OEM_102 0xE2u

int yw_win_vk_to_proto_key(dm_in uint32 u32Vk, dm_in uint32 u32Mods, dm_out uint32 *pu32KeyOut)
{
  static const char s_acShiftDigits[11] = ")!@#$%^&*(";
  int bShift = (0u != (u32Mods & YW_WIN_MOD_SHIFT)) ? 1 : 0;

  if (NULL == pu32KeyOut)
  {
    return 0;
  }
  *pu32KeyOut = 0u;

  switch (u32Vk)
  {
  case YW__VK_BACK:
    *pu32KeyOut = YW_WIN_X11_BACKSPACE;
    return 1;
  case YW__VK_TAB:
    *pu32KeyOut = YW_WIN_X11_TAB;
    return 1;
  case YW__VK_RETURN:
    /* 主键盘 Enter 与小键盘 Keypad Enter 在 Windows 均映射为 VK_RETURN (0x0D) */
    *pu32KeyOut = YW_WIN_X11_RETURN;
    return 1;
  case YW__VK_ESCAPE:
    *pu32KeyOut = YW_WIN_X11_ESCAPE;
    return 1;
  case YW__VK_SPACE:
    *pu32KeyOut = YW_SHELL_KEY_SPACE;
    return 1;
  case YW__VK_PRIOR:
    *pu32KeyOut = YW_WIN_X11_PAGE_UP;
    return 1;
  case YW__VK_NEXT:
    *pu32KeyOut = YW_WIN_X11_PAGE_DOWN;
    return 1;
  case YW__VK_END:
    *pu32KeyOut = YW_WIN_X11_END;
    return 1;
  case YW__VK_HOME:
    *pu32KeyOut = YW_WIN_X11_HOME;
    return 1;
  case YW__VK_LEFT:
    *pu32KeyOut = YW_WIN_X11_LEFT;
    return 1;
  case YW__VK_UP:
    *pu32KeyOut = YW_WIN_X11_UP;
    return 1;
  case YW__VK_RIGHT:
    *pu32KeyOut = YW_WIN_X11_RIGHT;
    return 1;
  case YW__VK_DOWN:
    *pu32KeyOut = YW_WIN_X11_DOWN;
    return 1;
  case YW__VK_DELETE:
    *pu32KeyOut = YW_WIN_X11_DELETE;
    return 1;
  case YW__VK_OEM_1:
    *pu32KeyOut = bShift ? (uint32)':' : (uint32)';';
    return 1;
  case YW__VK_OEM_PLUS:
    *pu32KeyOut = bShift ? (uint32)'+' : (uint32)'=';
    return 1;
  case YW__VK_OEM_COMMA:
    *pu32KeyOut = bShift ? (uint32)'<' : (uint32)',';
    return 1;
  case YW__VK_OEM_MINUS:
    *pu32KeyOut = bShift ? (uint32)'_' : (uint32)'-';
    return 1;
  case YW__VK_OEM_PERIOD:
    *pu32KeyOut = bShift ? (uint32)'>' : (uint32)'.';
    return 1;
  case YW__VK_OEM_2:
    *pu32KeyOut = bShift ? (uint32)'?' : (uint32)'/';
    return 1;
  case YW__VK_OEM_3:
    *pu32KeyOut = bShift ? (uint32)'~' : (uint32)'`';
    return 1;
  case YW__VK_OEM_4:
    *pu32KeyOut = bShift ? (uint32)'{' : (uint32)'[';
    return 1;
  case YW__VK_OEM_5:
    *pu32KeyOut = bShift ? (uint32)'|' : (uint32)'\\';
    return 1;
  case YW__VK_OEM_6:
    *pu32KeyOut = bShift ? (uint32)'}' : (uint32)']';
    return 1;
  case YW__VK_OEM_7:
    *pu32KeyOut = bShift ? (uint32)'"' : (uint32)'\'';
    return 1;
  default:
    break;
  }

  if ((u32Vk >= (uint32)'A') && (u32Vk <= (uint32)'Z'))
  {
    *pu32KeyOut = bShift ? u32Vk : (u32Vk + 32u);
    return 1;
  }
  if ((u32Vk >= (uint32)'0') && (u32Vk <= (uint32)'9'))
  {
    *pu32KeyOut = bShift ? (uint32)(uint8)s_acShiftDigits[u32Vk - (uint32)'0'] : u32Vk;
    return 1;
  }
  return 0;
}

static int yw__win_is_printable_punct(dm_in uint32 u32ProtoKey)
{
  if ((u32ProtoKey < 0x21u) || (u32ProtoKey > 0x7Eu))
  {
    return 0;
  }
  if (((u32ProtoKey >= (uint32)'0') && (u32ProtoKey <= (uint32)'9')) ||
      ((u32ProtoKey >= (uint32)'A') && (u32ProtoKey <= (uint32)'Z')) ||
      ((u32ProtoKey >= (uint32)'a') && (u32ProtoKey <= (uint32)'z')))
  {
    return 0;
  }
  return 1;
}

int yw_win_tsf_should_eat_key(dm_in uint8 u8Lang, dm_in int bCapsLockOn, dm_in int bHasPreedit,
                              dm_in uint32 u32Vk, dm_in uint32 u32Mods,
                              dm_in uint32 u32ProtoKey)
{
  if (YW_WIN_LANG_EN == u8Lang)
  {
    return 0;
  }
  if (0u != (u32Mods & (YW_WIN_MOD_CTRL | YW_WIN_MOD_ALT | YW_WIN_MOD_META)))
  {
    return 0;
  }
  if (0 != bCapsLockOn)
  {
    /* CapsLock 开启且仍有残余预编辑时，吃下首字母键在 OnKeyDown 中同步合入原码+字母防吞字 */
    if ((0 != bHasPreedit) && (u32Vk >= (uint32)'A') && (u32Vk <= (uint32)'Z'))
    {
      return 1;
    }
    return 0;
  }
  if ((0 == bHasPreedit) && (0u != (u32Mods & YW_WIN_MOD_SHIFT)) && (u32Vk >= (uint32)'A') &&
      (u32Vk <= (uint32)'Z'))
  {
    return 0;
  }
  /* 无预编辑态纯 Shift+Backspace 放行给 yiwei_d 遗忘上一上屏词条（1:1 对齐 macOS） */
  if ((0 == bHasPreedit) && (YW__VK_BACK == u32Vk) &&
      (YW_WIN_MOD_SHIFT == (u32Mods & YW_WIN_MOD_ALL_MASK)))
  {
    return 1;
  }
  /* 预编辑态下同时吃下 Delete/Shift+Delete/Home/End 等编辑键送交 Rime 处理 */
  if ((0 != bHasPreedit) || ((u32Vk >= (uint32)'A') && (u32Vk <= (uint32)'Z')) ||
      (0 != yw__win_is_printable_punct(u32ProtoKey)))
  {
    return 1;
  }
  return 0;
}

int yw_win_tsf_is_plain_digit_vk(dm_in uint32 u32Vk, dm_in uint32 u32Mods)
{
  if (0u != (u32Mods & YW_WIN_MOD_ALL_MASK))
  {
    return 0;
  }
  if (((u32Vk >= (uint32)'0') && (u32Vk <= (uint32)'9')) ||
      ((u32Vk >= YW__VK_NUMPAD0) && (u32Vk <= YW__VK_NUMPAD9)))
  {
    return 1;
  }
  return 0;
}

int yw_win_tsf_eval_key_eat(dm_io int *pbLastKeyWasDigit, dm_in uint8 u8Lang, dm_in int bCapsLockOn,
                            dm_in int bHasPreedit, dm_in uint32 u32Vk, dm_in uint32 u32Mods,
                            dm_in uint32 u32ProtoKey)
{
  int bPrevDigit = ((NULL != pbLastKeyWasDigit) && (0 != *pbLastKeyWasDigit)) ? 1 : 0;

  if ((YW_WIN_LANG_EN == u8Lang) || (0 != bCapsLockOn) || (0 != bHasPreedit))
  {
    if (NULL != pbLastKeyWasDigit)
    {
      *pbLastKeyWasDigit = 0;
    }
    return yw_win_tsf_should_eat_key(u8Lang, bCapsLockOn, bHasPreedit, u32Vk, u32Mods, u32ProtoKey);
  }

  if (0 != yw_win_tsf_is_plain_digit_vk(u32Vk, u32Mods))
  {
    if (NULL != pbLastKeyWasDigit)
    {
      *pbLastKeyWasDigit = 1;
    }
    return 0;
  }

  if ((0 != bPrevDigit) && (YW__VK_OEM_PERIOD == u32Vk) && (0u == (u32Mods & YW_WIN_MOD_ALL_MASK)))
  {
    /* YW-046: 中文非组合态紧跟数字后的无修饰小数点直接放行，并清零防连按 3.. 误放行 */
    if (NULL != pbLastKeyWasDigit)
    {
      *pbLastKeyWasDigit = 0;
    }
    return 0;
  }

  if (NULL != pbLastKeyWasDigit)
  {
    *pbLastKeyWasDigit = 0;
  }
  return yw_win_tsf_should_eat_key(u8Lang, bCapsLockOn, bHasPreedit, u32Vk, u32Mods, u32ProtoKey);
}

int yw_win_is_voice_interrupt_key(dm_in uint32 u32Vk, dm_in uint32 u32Mods)
{
  /* 任何带 Ctrl / Alt / Win 修饰的快捷键绝不打断语音 */
  if (0u != (u32Mods & (YW_WIN_MOD_CTRL | YW_WIN_MOD_ALT | YW_WIN_MOD_META)))
  {
    return 0;
  }
  if ((YW__VK_BACK == u32Vk) || (YW__VK_SPACE == u32Vk))
  {
    return 1;
  }
  if (((u32Vk >= (uint32)'0') && (u32Vk <= (uint32)'9')) ||
      ((u32Vk >= (uint32)'A') && (u32Vk <= (uint32)'Z')) ||
      ((u32Vk >= YW__VK_NUMPAD0) && (u32Vk <= YW__VK_NUMPAD9)))
  {
    return 1;
  }
  if ((YW__VK_MULTIPLY == u32Vk) || (YW__VK_ADD == u32Vk) || (YW__VK_SUBTRACT == u32Vk) ||
      (YW__VK_DECIMAL == u32Vk) || (YW__VK_DIVIDE == u32Vk))
  {
    return 1;
  }
  if (((u32Vk >= YW__VK_OEM_1) && (u32Vk <= YW__VK_OEM_3)) ||
      ((u32Vk >= YW__VK_OEM_4) && (u32Vk <= YW__VK_OEM_8)) || (YW__VK_OEM_102 == u32Vk))
  {
    return 1;
  }
  return 0;
}

int yw_win_tsf_pick_blur_commit(dm_in const char *pcRpcCommit, dm_in const char *pcCachedPreedit,
                                dm_out char *pcOut, dm_in size_t uCap)
{
  const char *pcSrc = NULL;
  size_t uLen = 0u;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return 0;
  }
  pcOut[0] = '\0';
  if ((NULL != pcRpcCommit) && ('\0' != pcRpcCommit[0]))
  {
    pcSrc = pcRpcCommit;
  }
  else if ((NULL != pcCachedPreedit) && ('\0' != pcCachedPreedit[0]))
  {
    pcSrc = pcCachedPreedit;
  }
  else
  {
    return 0;
  }
  uLen = strlen(pcSrc);
  if (uLen >= uCap)
  {
    uLen = uCap - 1u;
  }
  if (uLen > 0u)
  {
    memcpy(pcOut, pcSrc, uLen);
  }
  pcOut[uLen] = '\0';
  return (uLen > 0u) ? 1 : 0;
}

yw_win_tsf_pop_act_et yw_win_tsf_pop_ctx_decide(dm_in const void *pvPopCtx,
                                                dm_in const void *pvFocusedCtx,
                                                dm_in int bCompOwnedByPop)
{
  if (NULL == pvPopCtx)
  {
    return YW_WIN_TSF_POP_IGNORE;
  }
  if (pvPopCtx == pvFocusedCtx)
  {
    return YW_WIN_TSF_POP_FLUSH_AND_BLUR;
  }
  if (NULL != pvFocusedCtx)
  {
    return YW_WIN_TSF_POP_IGNORE;
  }
  return (0 != bCompOwnedByPop) ? YW_WIN_TSF_POP_FLUSH_ORPHAN : YW_WIN_TSF_POP_IGNORE;
}

uint16 yw_win_vk_to_hotkey_code(dm_in uint32 u32Vk, dm_in int bExtended)
{
  if ((YW__VK_F1 <= u32Vk) && (u32Vk <= YW__VK_F24))
  {
    return (uint16)(YW_SHELL_KEY_F1 + (u32Vk - YW__VK_F1));
  }
  switch (u32Vk)
  {
  case YW__VK_LSHIFT:
    return YW_SHELL_KEY_LSHIFT;
  case YW__VK_RSHIFT:
    return YW_SHELL_KEY_RSHIFT;
  case YW__VK_SHIFT:
    return bExtended ? YW_SHELL_KEY_RSHIFT : YW_SHELL_KEY_LSHIFT;
  case YW__VK_CAPITAL:
    return YW_SHELL_KEY_CAPSLOCK;
  case YW__VK_LMENU:
    return YW_SHELL_KEY_LALT;
  case YW__VK_RMENU:
    return YW_SHELL_KEY_RALT;
  case YW__VK_MENU:
    return bExtended ? YW_SHELL_KEY_RALT : YW_SHELL_KEY_LALT;
  case YW__VK_LCONTROL:
    return YW_SHELL_KEY_LCTRL;
  case YW__VK_RCONTROL:
    return YW_SHELL_KEY_RCTRL;
  case YW__VK_CONTROL:
    return bExtended ? YW_SHELL_KEY_RCTRL : YW_SHELL_KEY_LCTRL;
  case YW__VK_LWIN:
    return YW_SHELL_KEY_LMETA;
  case YW__VK_RWIN:
    return YW_SHELL_KEY_RMETA;
  case YW__VK_SPACE:
    return YW_SHELL_KEY_SPACE;
  default:
    if ((u32Vk >= (uint32)'A') && (u32Vk <= (uint32)'Z'))
    {
      return (uint16)(u32Vk + 32u);
    }
    if ((u32Vk >= (uint32)'0') && (u32Vk <= (uint32)'9'))
    {
      return (uint16)u32Vk;
    }
    return 0u;
  }
}

uint32 yw_win_utf8_to_utf16_units(dm_in const char *pcUtf8)
{
  const uint8 *pu8P = (const uint8 *)pcUtf8;
  uint32 u32Units = 0u;

  if (NULL == pu8P)
  {
    return 0u;
  }
  while (0u != *pu8P)
  {
    uint8 u8Lead = *pu8P;
    if (u8Lead < 0x80u)
    {
      u32Units += 1u;
      pu8P += 1u;
    }
    else if (0xC0u == (u8Lead & 0xE0u))
    {
      if (0u == pu8P[1])
      {
        break;
      }
      u32Units += 1u;
      pu8P += 2u;
    }
    else if (0xE0u == (u8Lead & 0xF0u))
    {
      if ((0u == pu8P[1]) || (0u == pu8P[2]))
      {
        break;
      }
      u32Units += 1u;
      pu8P += 3u;
    }
    else if (0xF0u == (u8Lead & 0xF8u))
    {
      if ((0u == pu8P[1]) || (0u == pu8P[2]) || (0u == pu8P[3]))
      {
        break;
      }
      u32Units += 2u;
      pu8P += 4u;
    }
    else
    {
      pu8P += 1u;
    }
  }
  return u32Units;
}

yw_win_tray_badge_et yw_win_tray_badge_compute(dm_in uint8 u8VoiceState, dm_in int bHasTamper,
                                               dm_in uint8 u8UpdState, dm_in int32 i32UpdErr)
{
  int bSecErr = (0 != bHasTamper) || (YW_ERR_UPD_SIGNATURE == i32UpdErr) ||
                (YW_ERR_UPD_DOWNGRADE == i32UpdErr) || (YW_ERR_MODEL_TAMPERED == i32UpdErr);
  int bUpdateReady = ((uint8)YW_WIN_UPD_AVAILABLE == u8UpdState) ||
                     ((uint8)YW_WIN_UPD_READY_TO_APPLY == u8UpdState);

  if (0 != bSecErr)
  {
    return YW_WIN_BADGE_RED;
  }
  if (((uint8)YW_WIN_VST_REC == u8VoiceState) || ((uint8)YW_WIN_VST_ASR == u8VoiceState))
  {
    return YW_WIN_BADGE_GOLD;
  }
  if (0 != bUpdateReady)
  {
    return YW_WIN_BADGE_BLUE;
  }
  return YW_WIN_BADGE_NONE;
}

void yw_win_voice_arb_reset(dm_out yw_win_voice_arb_st *pstArb)
{
  if (NULL != pstArb)
  {
    memset(pstArb, 0, sizeof(*pstArb));
  }
  return;
}

static int yw__voice_arb_check_seg(dm_io yw_win_voice_arb_st *pstArb,
                                   dm_in const yw_shell_p1_voice_ev_st *pstEv)
{
  if (pstEv->u64UtterID != pstArb->u64LastCommitUtterID)
  {
    pstArb->u64LastCommitUtterID = pstEv->u64UtterID;
    pstArb->u32LastCommitSegSeq = 0u;
    pstArb->u8LastCommitIdleDone = 0u;
  }
  if (pstEv->u32SegSeq > 0u)
  {
    if (pstEv->u32SegSeq > pstArb->u32LastCommitSegSeq)
    {
      pstArb->u32LastCommitSegSeq = pstEv->u32SegSeq;
      return 1;
    }
    return 0;
  }
  if ((uint8)YW_WIN_VST_IDLE != pstEv->u8State)
  {
    return 1;
  }
  if (0u == pstArb->u8LastCommitIdleDone)
  {
    pstArb->u8LastCommitIdleDone = 1u;
    return 1;
  }
  return 0;
}

int yw_win_voice_arb_should_tsf_commit(dm_io yw_win_voice_arb_st *pstArb,
                                       dm_in const yw_shell_p1_voice_ev_st *pstEv,
                                       dm_in uint64 u64MySessionID, dm_in int bHasFocusedCtx,
                                       dm_in int bSecureField)
{
  if ((NULL == pstArb) || (NULL == pstEv) || ('\0' == pstEv->acFinalText[0]))
  {
    return 0;
  }
  if ((0u == u64MySessionID) || (pstEv->u64FocusedSessionID != u64MySessionID) ||
      (0 == bHasFocusedCtx) || (0 != bSecureField))
  {
    return 0;
  }
  return yw__voice_arb_check_seg(pstArb, pstEv);
}

int yw_win_voice_arb_should_tray_fallback(dm_io yw_win_voice_arb_st *pstArb,
                                          dm_in const yw_shell_p1_voice_ev_st *pstEv)
{
  if ((NULL == pstArb) || (NULL == pstEv) || ('\0' == pstEv->acFinalText[0]))
  {
    return 0;
  }
  if (0u != pstEv->u64FocusedSessionID)
  {
    return 0;
  }
  return yw__voice_arb_check_seg(pstArb, pstEv);
}

#if defined(_WIN32)
static int yw__win_read_personalize_bool(dm_in const wchar_t *pwValueName)
{
  DWORD dwVal = 1u;
  DWORD dwSz = (DWORD)sizeof(dwVal);
  LONG lRc = RegGetValueW(HKEY_CURRENT_USER,
                          L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                          pwValueName, RRF_RT_REG_DWORD, NULL, &dwVal, &dwSz);
  if (ERROR_SUCCESS == lRc)
  {
    return (0u != dwVal) ? 1 : 0;
  }
  return 1;
}
#endif

int yw_win_is_taskbar_light(void)
{
#if defined(_WIN32)
  return yw__win_read_personalize_bool(L"SystemUsesLightTheme");
#else
  return 1;
#endif
}

int yw_win_is_apps_light(void)
{
#if defined(_WIN32)
  return yw__win_read_personalize_bool(L"AppsUseLightTheme");
#else
  return 1;
#endif
}

int yw_win_autostart_get(void)
{
#if defined(_WIN32)
  wchar_t awBuf[1024];
  DWORD dwSz = (DWORD)sizeof(awBuf);
  LONG lRc = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                          L"YiweiTray", RRF_RT_REG_SZ, NULL, awBuf, &dwSz);
  return ((ERROR_SUCCESS == lRc) && (L'\0' != awBuf[0])) ? 1 : 0;
#else
  return 0;
#endif
}

int yw_win_autostart_set(dm_in int bEnable, dm_in const char *pcExeUtf8)
{
#if defined(_WIN32)
  static const wchar_t s_awRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
  static const wchar_t s_awValName[] = L"YiweiTray";
  HKEY hKey = NULL;
  LONG lRc = ERROR_SUCCESS;

  if (0 == bEnable)
  {
    lRc = RegOpenKeyExW(HKEY_CURRENT_USER, s_awRunKey, 0u, KEY_SET_VALUE, &hKey);
    if (ERROR_FILE_NOT_FOUND == lRc)
    {
      return 0;
    }
    if (ERROR_SUCCESS != lRc)
    {
      return -1;
    }
    lRc = RegDeleteValueW(hKey, s_awValName);
    (void)RegCloseKey(hKey);
    return ((ERROR_SUCCESS == lRc) || (ERROR_FILE_NOT_FOUND == lRc)) ? 0 : -1;
  }

  {
    wchar_t awPath[1024];
    wchar_t awVal[1030];
    size_t uLen = 0u;

    if ((NULL != pcExeUtf8) && ('\0' != pcExeUtf8[0]))
    {
      int iW = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, pcExeUtf8, -1, awPath, 1024);
      if (iW <= 1)
      {
        return -1;
      }
      uLen = (size_t)(iW - 1);
    }
    else
    {
      DWORD dwLen = GetModuleFileNameW(NULL, awPath, 1024u);
      if ((0u == dwLen) || (dwLen >= 1024u))
      {
        return -1;
      }
      uLen = (size_t)dwLen;
    }
    awVal[0] = L'"';
    memcpy(awVal + 1, awPath, uLen * sizeof(wchar_t));
    awVal[uLen + 1u] = L'"';
    awVal[uLen + 2u] = L'\0';

    lRc = RegCreateKeyExW(HKEY_CURRENT_USER, s_awRunKey, 0u, NULL, 0u, KEY_SET_VALUE, NULL, &hKey,
                          NULL);
    if (ERROR_SUCCESS != lRc)
    {
      return -1;
    }
    lRc = RegSetValueExW(hKey, s_awValName, 0u, REG_SZ, (const BYTE *)awVal,
                         (DWORD)((uLen + 3u) * sizeof(wchar_t)));
    (void)RegCloseKey(hKey);
    return (ERROR_SUCCESS == lRc) ? 0 : -1;
  }
#else
  (void)bEnable;
  (void)pcExeUtf8;
  return 0;
#endif
}

int yw_win_voice_key_interrupt_get(void)
{
#if defined(_WIN32)
  DWORD dwVal = 0u;
  DWORD dwSz = (DWORD)sizeof(dwVal);
  LONG lRc = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Yiwei", L"VoiceKeyInterrupt",
                          RRF_RT_REG_DWORD, NULL, &dwVal, &dwSz);
  if (ERROR_SUCCESS == lRc)
  {
    return (0u != dwVal) ? 1 : 0;
  }
#endif
  return 0;
}

int yw_win_voice_key_interrupt_set(dm_in int bEnable)
{
#if defined(_WIN32)
  HKEY hKey = NULL;
  DWORD dwVal = (0 != bEnable) ? 1u : 0u;
  LONG lRc = RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Yiwei", 0u, NULL, 0u, KEY_SET_VALUE,
                             NULL, &hKey, NULL);
  if (ERROR_SUCCESS != lRc)
  {
    return -1;
  }
  lRc = RegSetValueExW(hKey, L"VoiceKeyInterrupt", 0u, REG_DWORD, (const BYTE *)&dwVal,
                       (DWORD)sizeof(dwVal));
  (void)RegCloseKey(hKey);
  return (ERROR_SUCCESS == lRc) ? 0 : -1;
#else
  (void)bEnable;
  return 0;
#endif
}

int yw_win_scale_dip(dm_in int iDip, dm_in uint32 u32Dpi)
{
  uint32 u32SafeDpi = (u32Dpi >= 96u) ? u32Dpi : 96u;
  if (iDip <= 0)
  {
    return 0;
  }
  return (int)(((uint64)(uint32)iDip * (uint64)u32SafeDpi + 48u) / 96u);
}

int yw_win_voice_bar_drag_thresh_px(dm_in uint32 u32Dpi)
{
  return yw_win_scale_dip(YW_WIN_VBAR_DRAG_THRESH_DIP, u32Dpi);
}

int yw_win_voice_bar_exceeds_drag(dm_in int iDx, dm_in int iDy, dm_in uint32 u32Dpi)
{
  int iThresh = yw_win_voice_bar_drag_thresh_px(u32Dpi);
  int64 i64AbsDx = (iDx < 0) ? -(int64)iDx : (int64)iDx;
  int64 i64AbsDy = (iDy < 0) ? -(int64)iDy : (int64)iDy;
  return ((i64AbsDx >= (int64)iThresh) || (i64AbsDy >= (int64)iThresh)) ? 1 : 0;
}

#if defined(_WIN32)
#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800u
#endif
typedef UINT(WINAPI *yw__common_get_dpi_fn)(HWND);
typedef HRESULT(WINAPI *yw__common_get_mon_dpi_fn)(HMONITOR, int, UINT *, UINT *);

static INIT_ONCE s_stMonDpiOnce = INIT_ONCE_STATIC_INIT;
static yw__common_get_mon_dpi_fn s_pfGetMonDpi = NULL;

static BOOL CALLBACK yw__common_init_mon_dpi(PINIT_ONCE pstOnce, PVOID pvParam, PVOID *ppvCtx)
{
  HMODULE hShcore = LoadLibraryExW(L"shcore.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
  (void)pstOnce;
  (void)pvParam;
  (void)ppvCtx;
  if (NULL != hShcore)
  {
    FARPROC pfRaw = GetProcAddress(hShcore, "GetDpiForMonitor");
    if (NULL != pfRaw)
    {
      memcpy(&s_pfGetMonDpi, &pfRaw, sizeof(s_pfGetMonDpi));
    }
    else
    {
      (void)FreeLibrary(hShcore);
    }
  }
  return TRUE;
}

uint32 yw_win_dpi_u32(dm_in HWND hwnd)
{
  HMODULE hUser = GetModuleHandleW(L"user32.dll");
  UINT uDpi = 96u;

  if ((NULL != hUser) && (NULL != hwnd))
  {
    FARPROC pfRaw = GetProcAddress(hUser, "GetDpiForWindow");
    if (NULL != pfRaw)
    {
      yw__common_get_dpi_fn pfDpi = NULL;
      memcpy(&pfDpi, &pfRaw, sizeof(pfDpi));
      if (NULL != pfDpi)
      {
        uDpi = pfDpi(hwnd);
      }
    }
  }
  return ((uDpi >= 96u) && (uDpi <= 960u)) ? (uint32)uDpi : 96u;
}

float yw_win_dpi_f(dm_in HWND hwnd)
{
  return (float)yw_win_dpi_u32(hwnd) / 96.0f;
}

uint32 yw_win_monitor_dpi_u32(dm_in HMONITOR hMon)
{
  UINT uDpiX = 96u;
  UINT uDpiY = 96u;

  if (NULL == hMon)
  {
    return 96u;
  }
  (void)InitOnceExecuteOnce(&s_stMonDpiOnce, yw__common_init_mon_dpi, NULL, NULL);
  if ((NULL != s_pfGetMonDpi) && SUCCEEDED(s_pfGetMonDpi(hMon, 0, &uDpiX, &uDpiY)) &&
      (uDpiX >= 96u) && (uDpiX <= 960u))
  {
    return (uint32)uDpiX;
  }
  return 96u;
}

int yw_win_utf8_to_wide(dm_in const char *pcUtf8, dm_out wchar_t *pwOut, dm_in size_t uCap)
{
  int iLen = 0;

  if ((NULL == pwOut) || (0u == uCap))
  {
    return 0;
  }
  pwOut[0] = L'\0';
  if ((NULL == pcUtf8) || ('\0' == pcUtf8[0]))
  {
    return 0;
  }
  iLen = MultiByteToWideChar(CP_UTF8, 0u, pcUtf8, -1, pwOut, (int)uCap);
  if (iLen <= 0)
  {
    pwOut[uCap - 1u] = L'\0';
    return 0;
  }
  pwOut[uCap - 1u] = L'\0';
  return iLen - 1;
}

wchar_t *yw_win_utf8_to_wide_alloc(dm_in const char *pcUtf8)
{
  int iNeed = 0;
  wchar_t *pwBuf = NULL;

  if ((NULL == pcUtf8) || ('\0' == pcUtf8[0]))
  {
    return NULL;
  }
  iNeed = MultiByteToWideChar(CP_UTF8, 0u, pcUtf8, -1, NULL, 0);
  if (iNeed <= 0)
  {
    return NULL;
  }
  pwBuf = (wchar_t *)calloc((size_t)iNeed, sizeof(wchar_t));
  if (NULL == pwBuf)
  {
    return NULL;
  }
  if (MultiByteToWideChar(CP_UTF8, 0u, pcUtf8, -1, pwBuf, iNeed) <= 0)
  {
    free(pwBuf);
    return NULL;
  }
  return pwBuf;
}

int yw_win_wide_to_utf8(dm_in const wchar_t *pwWide, dm_out char *pcOut, dm_in size_t uCap)
{
  int iLen = 0;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return 0;
  }
  pcOut[0] = '\0';
  if ((NULL == pwWide) || (L'\0' == pwWide[0]))
  {
    return 0;
  }
  iLen = WideCharToMultiByte(CP_UTF8, 0u, pwWide, -1, pcOut, (int)uCap, NULL, NULL);
  if (iLen <= 0)
  {
    pcOut[uCap - 1u] = '\0';
    return 0;
  }
  pcOut[uCap - 1u] = '\0';
  return iLen - 1;
}

char *yw_win_wide_to_utf8_alloc(dm_in const wchar_t *pwWide)
{
  int iNeed = 0;
  char *pcOut = NULL;

  if ((NULL == pwWide) || (L'\0' == pwWide[0]))
  {
    return NULL;
  }
  iNeed = WideCharToMultiByte(CP_UTF8, 0u, pwWide, -1, NULL, 0, NULL, NULL);
  if (iNeed <= 1)
  {
    return NULL;
  }
  pcOut = (char *)malloc((size_t)iNeed);
  if (NULL == pcOut)
  {
    return NULL;
  }
  if (WideCharToMultiByte(CP_UTF8, 0u, pwWide, -1, pcOut, iNeed, NULL, NULL) <= 0)
  {
    free(pcOut);
    return NULL;
  }
  return pcOut;
}

int yw_win_reg_load_xy(dm_in const wchar_t *pwSubKey, dm_in const wchar_t *pwValX,
                       dm_in const wchar_t *pwValY, dm_out POINT *pptOut)
{
  HKEY hKey = NULL;
  DWORD dwX = 0u;
  DWORD dwY = 0u;
  DWORD dwTypeX = 0u;
  DWORD dwTypeY = 0u;
  DWORD cbX = (DWORD)sizeof(dwX);
  DWORD cbY = (DWORD)sizeof(dwY);
  int bLoaded = 0;

  if ((NULL == pwSubKey) || (NULL == pwValX) || (NULL == pwValY) || (NULL == pptOut))
  {
    return 0;
  }
  if (ERROR_SUCCESS != RegOpenKeyExW(HKEY_CURRENT_USER, pwSubKey, 0u, KEY_READ, &hKey))
  {
    return 0;
  }
  if ((ERROR_SUCCESS == RegQueryValueExW(hKey, pwValX, NULL, &dwTypeX, (LPBYTE)&dwX, &cbX)) &&
      (ERROR_SUCCESS == RegQueryValueExW(hKey, pwValY, NULL, &dwTypeY, (LPBYTE)&dwY, &cbY)) &&
      (REG_DWORD == dwTypeX) && (REG_DWORD == dwTypeY))
  {
    pptOut->x = (LONG)(int32)dwX;
    pptOut->y = (LONG)(int32)dwY;
    bLoaded = 1;
  }
  (void)RegCloseKey(hKey);
  return bLoaded;
}

void yw_win_reg_save_xy(dm_in const wchar_t *pwSubKey, dm_in const wchar_t *pwValX,
                        dm_in const wchar_t *pwValY, dm_in POINT pt)
{
  HKEY hKey = NULL;
  DWORD dwX = (DWORD)(int32)pt.x;
  DWORD dwY = (DWORD)(int32)pt.y;

  if ((NULL == pwSubKey) || (NULL == pwValX) || (NULL == pwValY))
  {
    return;
  }
  if (ERROR_SUCCESS != RegCreateKeyExW(HKEY_CURRENT_USER, pwSubKey, 0u, NULL, 0u, KEY_WRITE, NULL,
                                       &hKey, NULL))
  {
    return;
  }
  (void)RegSetValueExW(hKey, pwValX, 0u, REG_DWORD, (const BYTE *)&dwX, (DWORD)sizeof(dwX));
  (void)RegSetValueExW(hKey, pwValY, 0u, REG_DWORD, (const BYTE *)&dwY, (DWORD)sizeof(dwY));
  (void)RegCloseKey(hKey);
  return;
}
#endif
