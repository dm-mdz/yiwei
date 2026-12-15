/**
 ******************************************************************************
 * @file    yw_ibus_key.c
 * @brief   IBus 纯 C11 按键/修饰键/Shift 三段/CapsLock/小数点/密码框与语音分段去重实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_ibus_key.h"
#include "yw_shell_voice_text.h"

#include <string.h>

static int yw_ibus__is_modifier_keyval(dm_in uint32_t u32Keyval)
{
  if ((u32Keyval >= YW_IBUS_KEY_SHIFT_L) && (u32Keyval <= YW_IBUS_KEY_HYPER_R))
  {
    return 1;
  }
  if ((YW_IBUS_KEY_NUM_LOCK == u32Keyval) || (YW_IBUS_KEY_SCROLL_LOCK == u32Keyval) ||
      (YW_IBUS_KEY_ISO_LEVEL3_SHIFT == u32Keyval))
  {
    return 1;
  }
  return 0;
}

static int yw_ibus__is_plain_digit_keyval(dm_in uint32_t u32Keyval)
{
  if ((u32Keyval >= (uint32_t)'0') && (u32Keyval <= (uint32_t)'9'))
  {
    return 1;
  }
  if ((u32Keyval >= YW_IBUS_KEY_KP_0) && (u32Keyval <= YW_IBUS_KEY_KP_9))
  {
    return 1;
  }
  return 0;
}

static int yw_ibus__is_printable_punct(dm_in uint32_t u32Keyval)
{
  if ((u32Keyval < 0x21u) || (u32Keyval > 0x7Eu))
  {
    return 0;
  }
  if (((u32Keyval >= (uint32_t)'0') && (u32Keyval <= (uint32_t)'9')) ||
      ((u32Keyval >= (uint32_t)'A') && (u32Keyval <= (uint32_t)'Z')) ||
      ((u32Keyval >= (uint32_t)'a') && (u32Keyval <= (uint32_t)'z')))
  {
    return 0;
  }
  return 1;
}

static int yw_ibus__is_composing_keyval(dm_in uint32_t u32Keyval)
{
  if ((u32Keyval >= 0x20u) && (u32Keyval <= 0x7Eu))
  {
    return 1;
  }
  switch (u32Keyval)
  {
  case YW_IBUS_KEY_BACKSPACE:
  case YW_IBUS_KEY_TAB:
  case YW_IBUS_KEY_ISO_LEFT_TAB:
  case YW_IBUS_KEY_RETURN:
  case YW_IBUS_KEY_ESCAPE:
  case YW_IBUS_KEY_DELETE:
  case YW_IBUS_KEY_HOME:
  case YW_IBUS_KEY_LEFT:
  case YW_IBUS_KEY_UP:
  case YW_IBUS_KEY_RIGHT:
  case YW_IBUS_KEY_DOWN:
  case YW_IBUS_KEY_PAGE_UP:
  case YW_IBUS_KEY_PAGE_DOWN:
  case YW_IBUS_KEY_END:
    return 1;
  default:
    return 0;
  }
}

void yw_ibus_key_ctx_init(dm_out yw_ibus_key_ctx_st *pstCtx)
{
  if (NULL == pstCtx)
  {
    return;
  }
  memset(pstCtx, 0, sizeof(*pstCtx));
  pstCtx->u8Lang = (uint8_t)YW_LNX_LANG_ZH;
}

void yw_ibus_key_ctx_reset_transient(dm_io yw_ibus_key_ctx_st *pstCtx)
{
  if (NULL == pstCtx)
  {
    return;
  }
  pstCtx->bComposing = 0u;
  pstCtx->u8ShiftDownSide = 0u;
  pstCtx->bShiftDirty = 0u;
  pstCtx->bLastKeyWasDigit = 0u;
}

void yw_ibus_key_ctx_on_voice_commit(dm_io yw_ibus_key_ctx_st *pstCtx)
{
  if (NULL == pstCtx)
  {
    return;
  }
  pstCtx->bLastKeyWasDigit = 0u;
}

uint32_t yw_ibus_map_mods(dm_in uint32_t u32IbusState)
{
  uint32_t u32Mods = 0u;

  if (0u != (u32IbusState & YW_IBUS_SHIFT_MASK))
  {
    u32Mods |= YW_SHELL_MOD_SHIFT;
  }
  if (0u != (u32IbusState & YW_IBUS_CONTROL_MASK))
  {
    u32Mods |= YW_SHELL_MOD_CTRL;
  }
  if (0u != (u32IbusState & YW_IBUS_MOD1_MASK))
  {
    u32Mods |= YW_SHELL_MOD_ALT;
  }
  if (0u != (u32IbusState & YW_IBUS_SUPER_MASK))
  {
    u32Mods |= YW_SHELL_MOD_META;
  }
  return u32Mods;
}

static yw_ibus_key_route_et yw_ibus__handle_shift_key(dm_io yw_ibus_key_ctx_st *pstCtx,
                                                      dm_in uint32_t u32Keyval,
                                                      dm_in uint32_t u32IbusState,
                                                      dm_out uint8_t *pu8ModKey,
                                                      dm_out uint8_t *pu8ModAct)
{
  uint8_t u8Side = (YW_IBUS_KEY_SHIFT_R == u32Keyval) ? (uint8_t)YW_LNX_MODK_RSHIFT
                                                      : (uint8_t)YW_LNX_MODK_LSHIFT;
  int bRelease = (0u != (u32IbusState & YW_IBUS_RELEASE_MASK)) ? 1 : 0;

  if (0 == bRelease)
  {
    if (0u == pstCtx->u8ShiftDownSide)
    {
      pstCtx->u8ShiftDownSide = u8Side;
      pstCtx->bShiftDirty = 0u;
      if (NULL != pu8ModKey)
      {
        *pu8ModKey = u8Side;
      }
      if (NULL != pu8ModAct)
      {
        *pu8ModAct = (uint8_t)YW_LNX_MODA_DOWN;
      }
      return YW_IBUS_ROUTE_MOD_RPC;
    }
    if (u8Side != pstCtx->u8ShiftDownSide)
    {
      uint8_t u8PrevSide = pstCtx->u8ShiftDownSide;
      pstCtx->bShiftDirty = 1u;
      if (NULL != pu8ModKey)
      {
        *pu8ModKey = u8PrevSide;
      }
      if (NULL != pu8ModAct)
      {
        *pu8ModAct = (uint8_t)YW_LNX_MODA_CANCEL;
      }
      return YW_IBUS_ROUTE_MOD_RPC;
    }
    return YW_IBUS_ROUTE_PASS;
  }

  pstCtx->u8ShiftDownSide = 0u;
  pstCtx->bShiftDirty = 0u;
  if (NULL != pu8ModKey)
  {
    *pu8ModKey = u8Side;
  }
  if (NULL != pu8ModAct)
  {
    *pu8ModAct = (uint8_t)YW_LNX_MODA_UP;
  }
  return YW_IBUS_ROUTE_MOD_RPC;
}

yw_ibus_key_route_et yw_ibus_key_decide(dm_io yw_ibus_key_ctx_st *pstCtx, dm_in uint32_t u32Keyval,
                                        dm_in uint32_t u32IbusState, dm_out uint32_t *pu32ProtoKey,
                                        dm_out uint32_t *pu32ProtoMods, dm_out uint8_t *pu8ModKey,
                                        dm_out uint8_t *pu8ModAct)
{
  uint32_t u32Mods = 0u;
  uint8_t u8CancelSide = 0u;
  int bNeedCancel = 0;
  int bCapsOn = 0;
  int bWantKeyRpc = 0;

  if (NULL != pu32ProtoKey)
  {
    *pu32ProtoKey = 0u;
  }
  if (NULL != pu32ProtoMods)
  {
    *pu32ProtoMods = 0u;
  }
  if (NULL != pu8ModKey)
  {
    *pu8ModKey = 0u;
  }
  if (NULL != pu8ModAct)
  {
    *pu8ModAct = 0u;
  }
  if (NULL == pstCtx)
  {
    return YW_IBUS_ROUTE_PASS;
  }

  /* 密码框硬拦截：全量直通，不触达 Rime 与修饰状态机 */
  if (0u != pstCtx->bSecureField)
  {
    pstCtx->u8ShiftDownSide = 0u;
    pstCtx->bShiftDirty = 0u;
    pstCtx->bLastKeyWasDigit = 0u;
    return YW_IBUS_ROUTE_PASS;
  }

  /* Shift 左右键三段协议：DOWN / 穿插键 CANCEL / UP */
  if ((YW_IBUS_KEY_SHIFT_L == u32Keyval) || (YW_IBUS_KEY_SHIFT_R == u32Keyval))
  {
    return yw_ibus__handle_shift_key(pstCtx, u32Keyval, u32IbusState, pu8ModKey, pu8ModAct);
  }

  /* 非 Shift 键释放一律直接放行 */
  if (0u != (u32IbusState & YW_IBUS_RELEASE_MASK))
  {
    return YW_IBUS_ROUTE_PASS;
  }

  /* Shift 按下期间收到任意非 Shift 键：置脏并准备 CANCEL */
  if ((0u != pstCtx->u8ShiftDownSide) && (0u == pstCtx->bShiftDirty))
  {
    pstCtx->bShiftDirty = 1u;
    bNeedCancel = 1;
    u8CancelSide = pstCtx->u8ShiftDownSide;
  }

  /* 组合中按 CapsLock：发 MOD_EVENT(CAPSLOCK, DOWN) 同步清 Rime 并提交原拼音串 */
  if (YW_IBUS_KEY_CAPS_LOCK == u32Keyval)
  {
    pstCtx->bLastKeyWasDigit = 0u;
    if (0u != pstCtx->bComposing)
    {
      if (NULL != pu8ModKey)
      {
        *pu8ModKey = (uint8_t)YW_LNX_MODK_CAPSLOCK;
      }
      if (NULL != pu8ModAct)
      {
        *pu8ModAct = (uint8_t)YW_LNX_MODA_DOWN;
      }
      return YW_IBUS_ROUTE_MOD_RPC;
    }
    if (0 != bNeedCancel)
    {
      if (NULL != pu8ModKey)
      {
        *pu8ModKey = u8CancelSide;
      }
      if (NULL != pu8ModAct)
      {
        *pu8ModAct = (uint8_t)YW_LNX_MODA_CANCEL;
      }
      return YW_IBUS_ROUTE_MOD_RPC;
    }
    return YW_IBUS_ROUTE_PASS;
  }

  /* 其余纯修饰键不送 Rime；若打断了 Shift 按下则先发 CANCEL */
  if (0 != yw_ibus__is_modifier_keyval(u32Keyval))
  {
    if (0 != bNeedCancel)
    {
      if (NULL != pu8ModKey)
      {
        *pu8ModKey = u8CancelSide;
      }
      if (NULL != pu8ModAct)
      {
        *pu8ModAct = (uint8_t)YW_LNX_MODA_CANCEL;
      }
      return YW_IBUS_ROUTE_MOD_RPC;
    }
    return YW_IBUS_ROUTE_PASS;
  }

  u32Mods = yw_ibus_map_mods(u32IbusState);
  bCapsOn = (0u != (u32IbusState & YW_IBUS_LOCK_MASK)) ? 1 : 0;

  /* 中文非组合态：数字记位、紧跟数字后的小数点直通半角并复位防 3.. 误放行 */
  if ((YW_LNX_LANG_EN != pstCtx->u8Lang) && (0u == pstCtx->bComposing) && (0 == bCapsOn) &&
      (0u == u32Mods))
  {
    if (0 != yw_ibus__is_plain_digit_keyval(u32Keyval))
    {
      pstCtx->bLastKeyWasDigit = 1u;
      if (0 != bNeedCancel)
      {
        if (NULL != pu8ModKey)
        {
          *pu8ModKey = u8CancelSide;
        }
        if (NULL != pu8ModAct)
        {
          *pu8ModAct = (uint8_t)YW_LNX_MODA_CANCEL;
        }
        return YW_IBUS_ROUTE_MOD_RPC;
      }
      return YW_IBUS_ROUTE_PASS;
    }
    if ((0u != pstCtx->bLastKeyWasDigit) &&
        (((uint32_t)'.' == u32Keyval) || (YW_IBUS_KEY_KP_DECIMAL == u32Keyval)))
    {
      pstCtx->bLastKeyWasDigit = 0u;
      return YW_IBUS_ROUTE_PASS;
    }
  }
  pstCtx->bLastKeyWasDigit = 0u;

  /* 英文态 / Ctrl+Alt+Super 组合键 / CapsLock 开启态：仅在组合中转服务端清场，否则直通 */
  if ((YW_LNX_LANG_EN == pstCtx->u8Lang) ||
      (0u != (u32Mods & (YW_SHELL_MOD_CTRL | YW_SHELL_MOD_ALT | YW_SHELL_MOD_META))) ||
      (0 != bCapsOn))
  {
    bWantKeyRpc = (0u != pstCtx->bComposing) ? 1 : 0;
  }
  else if (0u != pstCtx->bComposing)
  {
    bWantKeyRpc = yw_ibus__is_composing_keyval(u32Keyval);
  }
  else
  {
    int bShiftBack = ((YW_IBUS_KEY_BACKSPACE == u32Keyval) && (YW_SHELL_MOD_SHIFT == u32Mods))
                         ? 1
                         : 0;
    int bLowerAlpha = ((u32Keyval >= (uint32_t)'a') && (u32Keyval <= (uint32_t)'z') &&
                       (0u == u32Mods))
                          ? 1
                          : 0;
    int bPunct = yw_ibus__is_printable_punct(u32Keyval);

    /* Shift+Backspace 保留修饰位遗忘词条（YW-021）、小写字母起拼、可打印标点转中文标点 */
    bWantKeyRpc = ((0 != bShiftBack) || (0 != bLowerAlpha) || (0 != bPunct)) ? 1 : 0;
  }

  if (0 == bWantKeyRpc)
  {
    if (0 != bNeedCancel)
    {
      if (NULL != pu8ModKey)
      {
        *pu8ModKey = u8CancelSide;
      }
      if (NULL != pu8ModAct)
      {
        *pu8ModAct = (uint8_t)YW_LNX_MODA_CANCEL;
      }
      return YW_IBUS_ROUTE_MOD_RPC;
    }
    return YW_IBUS_ROUTE_PASS;
  }

  if (NULL != pu32ProtoKey)
  {
    *pu32ProtoKey = u32Keyval;
  }
  if (NULL != pu32ProtoMods)
  {
    *pu32ProtoMods = u32Mods;
  }
  if (0 != bNeedCancel)
  {
    if (NULL != pu8ModKey)
    {
      *pu8ModKey = u8CancelSide;
    }
    if (NULL != pu8ModAct)
    {
      *pu8ModAct = (uint8_t)YW_LNX_MODA_CANCEL;
    }
    return YW_IBUS_ROUTE_CANCEL_AND_KEY;
  }
  return YW_IBUS_ROUTE_KEY_RPC;
}

void yw_ibus_voice_dedup_reset(dm_out yw_ibus_voice_dedup_st *pstDedup)
{
  if (NULL != pstDedup)
  {
    memset(pstDedup, 0, sizeof(*pstDedup));
  }
}

int yw_ibus_voice_should_commit(dm_io yw_ibus_voice_dedup_st *pstDedup,
                                dm_in const yw_shell_p1_voice_ev_st *pstEv,
                                dm_in uint64_t u64MySessionID, dm_in int bFocused,
                                dm_in int bSecureField)
{
  if ((NULL == pstDedup) || (NULL == pstEv) || ('\0' == pstEv->acFinalText[0]))
  {
    return 0;
  }
  if ((0u == u64MySessionID) || (0 == bFocused) || (0 != bSecureField) ||
      (pstEv->u64FocusedSessionID != u64MySessionID))
  {
    return 0;
  }

  if (pstEv->u64UtterID != pstDedup->u64LastUtterID)
  {
    pstDedup->u64LastUtterID = pstEv->u64UtterID;
    pstDedup->u32LastSegSeq = 0u;
    pstDedup->u8IdleDone = 0u;
  }

  if (pstEv->u32SegSeq > 0u)
  {
    if (pstEv->u32SegSeq > pstDedup->u32LastSegSeq)
    {
      pstDedup->u32LastSegSeq = pstEv->u32SegSeq;
      return 1;
    }
    return 0;
  }

  if ((uint8_t)YW_LNX_VST_IDLE != pstEv->u8State)
  {
    return 1;
  }
  if (0u == pstDedup->u8IdleDone)
  {
    pstDedup->u8IdleDone = 1u;
    return 1;
  }
  return 0;
}

size_t yw_ibus_format_voice_commit(dm_in const char *pcFinalText, dm_in uint32_t u32CharAfterCursor,
                                   dm_out char *pcOut, dm_in size_t uCap)
{
  size_t uLen = 0u;
  int bMid = 0;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return 0u;
  }
  pcOut[0] = '\0';
  if ((NULL == pcFinalText) || ('\0' == pcFinalText[0]))
  {
    return 0u;
  }
  uLen = strlen(pcFinalText);
  if (uLen >= uCap)
  {
    uLen = uCap - 1u;
    while ((uLen > 0u) && (0x80u == (((uint8_t)pcFinalText[uLen]) & 0xC0u)))
    {
      uLen--;
    }
  }
  if (uLen > 0u)
  {
    memcpy(pcOut, pcFinalText, uLen);
  }
  pcOut[uLen] = '\0';
  bMid = (0u != u32CharAfterCursor) ? yw_shell_voice_is_mid_sentence_char(u32CharAfterCursor) : 0;
  return yw_shell_voice_trim_mid_sentence(pcOut, bMid);
}
