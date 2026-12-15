/**
 ******************************************************************************
 * @file    yw_shell_voice_fsm.c
 * @brief   三端外壳共用语音热键状态机实现（纯 C11，0 OS 依赖）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_shell_voice_fsm.h"
#include "yw_shell_voice_text.h"

#include <string.h>

static uint16 yw__fsm_hold_min_ms(dm_in const yw_shell_hk_fsm_st *pstFsm)
{
  return (pstFsm->stHk.u16HoldMinMs >= YW_SHELL_HK_HOLD_MIN_LOW) ? pstFsm->stHk.u16HoldMinMs
                                                                 : (uint16)YW_SHELL_HK_HOLD_DEFAULT;
}

static uint16 yw__fsm_dtap_ms(dm_in const yw_shell_hk_fsm_st *pstFsm)
{
  return (pstFsm->stHk.u16DoubleTapMs >= YW_SHELL_HK_DTAP_MIN_LOW)
             ? pstFsm->stHk.u16DoubleTapMs
             : (uint16)YW_SHELL_HK_DTAP_DEFAULT;
}

static int yw__fsm_match(dm_in const yw_shell_hk_fsm_st *pstFsm, dm_in uint16 u16KeyCode,
                         dm_in uint32 u32Mods, dm_in int bIsUp)
{
  uint32 u32Mask = u32Mods & YW_SHELL_MOD_ALL_MASK;

  if ((NULL == pstFsm) || (0 == pstFsm->bVoiceEnabled) || (0u == u16KeyCode) ||
      (u16KeyCode != pstFsm->stHk.u16Keycode))
  {
    return 0;
  }
  switch (pstFsm->stHk.u8Kind)
  {
  case YW_SHELL_HK_SINGLE_MOD:
    return 1;
  case YW_SHELL_HK_FKEY:
    if (0 != bIsUp)
    {
      return ((0 != pstFsm->bHkDown) || (0u == u32Mask)) ? 1 : 0;
    }
    return (0u == u32Mask) ? 1 : 0;
  case YW_SHELL_HK_COMBO:
    if (0 != bIsUp)
    {
      return ((0 != pstFsm->bHkDown) || (u32Mask == pstFsm->stHk.u32ModMask)) ? 1 : 0;
    }
    return (u32Mask == pstFsm->stHk.u32ModMask) ? 1 : 0;
  default:
    return 0;
  }
}

void yw_shell_hk_fsm_init(dm_out yw_shell_hk_fsm_st *pstFsm, dm_in const yw_shell_hotkey_st *pstHk)
{
  if (NULL == pstFsm)
  {
    return;
  }
  memset(pstFsm, 0, sizeof(*pstFsm));
  pstFsm->bVoiceEnabled = 1;
  if (NULL != pstHk)
  {
    pstFsm->stHk = *pstHk;
  }
  else
  {
    yw_shell_hotkey_init_default(&pstFsm->stHk);
  }
}

void yw_shell_hk_fsm_set_config(dm_io yw_shell_hk_fsm_st *pstFsm, dm_in int bVoiceEnabled,
                                dm_in const yw_shell_hotkey_st *pstHk, dm_in int bRecordingHk)
{
  int bHkChanged = 0;

  if (NULL == pstFsm)
  {
    return;
  }
  pstFsm->bVoiceEnabled = (0 != bVoiceEnabled) ? 1 : 0;
  pstFsm->bRecordingHk = (0 != bRecordingHk) ? 1 : 0;
  if (NULL != pstHk)
  {
    bHkChanged = ((pstFsm->stHk.u8Kind != pstHk->u8Kind) ||
                  (pstFsm->stHk.u16Keycode != pstHk->u16Keycode) ||
                  (pstFsm->stHk.u32ModMask != pstHk->u32ModMask))
                     ? 1
                     : 0;
    pstFsm->stHk = *pstHk;
  }
  if ((0 == pstFsm->bVoiceEnabled) || (0 != pstFsm->bRecordingHk) || (0 != bHkChanged))
  {
    pstFsm->bHkDown = 0;
    pstFsm->bHkDirty = 0;
    pstFsm->bSuppressNextUp = 0;
    pstFsm->bEnterDown = 0;
    pstFsm->u64HkLastUpMs = 0u;
  }
}

void yw_shell_hk_fsm_set_active(dm_io yw_shell_hk_fsm_st *pstFsm, dm_in int bVoiceActive)
{
  if (NULL == pstFsm)
  {
    return;
  }
  pstFsm->bVoiceActive = (0 != bVoiceActive) ? 1 : 0;
  if (0 == pstFsm->bVoiceActive)
  {
    pstFsm->bVoiceLocked = 0;
    pstFsm->bVoiceStopping = 0;
    pstFsm->bEnterDown = 0;
  }
}

void yw_shell_hk_fsm_set_stopping(dm_io yw_shell_hk_fsm_st *pstFsm, dm_in int bVoiceStopping)
{
  if (NULL == pstFsm)
  {
    return;
  }
  pstFsm->bVoiceStopping = (0 != bVoiceStopping) ? 1 : 0;
}

void yw_shell_hk_fsm_set_key_interrupt(dm_io yw_shell_hk_fsm_st *pstFsm, dm_in int bEnable)
{
  if (NULL == pstFsm)
  {
    return;
  }
  pstFsm->bKeyInterrupt = (0 != bEnable) ? 1 : 0;
}

int yw_shell_hk_fsm_on_voice_state(dm_io yw_shell_hk_fsm_st *pstFsm, dm_in uint8 u8VoiceState,
                                   dm_in uint64 u64CurUtterID, dm_in uint64 u64EvUtterID)
{
  if (NULL == pstFsm)
  {
    return 0;
  }
  if ((uint8)YW_SHELL_VST_REC == u8VoiceState)
  {
    if (0 != pstFsm->bVoiceStopping)
    {
      /* 防过期 REC 心跳回冲清零停止态 */
      if ((0u == u64EvUtterID) || (0u == u64CurUtterID) || (u64EvUtterID <= u64CurUtterID))
      {
        return 0;
      }
      pstFsm->bVoiceStopping = 0;
    }
    pstFsm->bVoiceActive = 1;
    return 1;
  }
  if ((uint8)YW_SHELL_VST_ASR == u8VoiceState)
  {
    pstFsm->bVoiceActive = 1;
    pstFsm->bVoiceStopping = 1;
    return 1;
  }
  yw_shell_hk_fsm_set_active(pstFsm, 0);
  return 1;
}

yw_shell_hk_act_et yw_shell_hk_fsm_poll_hold(dm_io yw_shell_hk_fsm_st *pstFsm, dm_in uint64 u64NowMs)
{
  uint16 u16HoldMin = 0u;

  if ((NULL == pstFsm) || (0 == pstFsm->bVoiceEnabled) || (0 != pstFsm->bRecordingHk))
  {
    return YW_SHELL_HK_ACT_NONE;
  }
  u16HoldMin = yw__fsm_hold_min_ms(pstFsm);
  if ((YW_SHELL_HK_SINGLE_MOD == pstFsm->stHk.u8Kind) && (0 != pstFsm->bHkDown) &&
      (0 == pstFsm->bHkDirty) && (0 == pstFsm->bVoiceActive) && (0 == pstFsm->bVoiceLocked) &&
      (0 == pstFsm->bVoiceStopping) && (0 == pstFsm->bSuppressNextUp) &&
      (u64NowMs >= pstFsm->u64HkDownMs) && ((u64NowMs - pstFsm->u64HkDownMs) >= (uint64)u16HoldMin))
  {
    pstFsm->bVoiceActive = 1;
    pstFsm->u64HkLastUpMs = 0u;
    return YW_SHELL_HK_ACT_START_HOLD;
  }
  return YW_SHELL_HK_ACT_NONE;
}

static yw_shell_hk_act_et yw__fsm_feed_single_mod(dm_io yw_shell_hk_fsm_st *pstFsm,
                                                  dm_in int bMatched, dm_in int bIsUp,
                                                  dm_in int bOtherModsHeld, dm_in uint64 u64NowMs,
                                                  dm_out int *pbConsumeOut)
{
  uint16 u16HoldMin = yw__fsm_hold_min_ms(pstFsm);
  uint16 u16DtapMs = yw__fsm_dtap_ms(pstFsm);

  if (0 != bMatched)
  {
    if (NULL != pbConsumeOut)
    {
      *pbConsumeOut = 1;
    }
    if (0 == bIsUp)
    {
      if (0 == pstFsm->bHkDown)
      {
        pstFsm->bHkDown = 1;
        pstFsm->u64HkDownMs = u64NowMs;
        if (0 != bOtherModsHeld)
        {
          pstFsm->bHkDirty = 1;
          pstFsm->u64HkLastUpMs = 0u;
          return YW_SHELL_HK_ACT_NONE;
        }
        pstFsm->bHkDirty = 0;
        if (0 != pstFsm->bVoiceStopping)
        {
          pstFsm->bVoiceStopping = 0;
          pstFsm->bVoiceActive = 0;
          pstFsm->bVoiceLocked = 0;
          pstFsm->u64HkLastUpMs = 0u;
          pstFsm->bSuppressNextUp = 1;
          return YW_SHELL_HK_ACT_KEEP_PARTIAL;
        }
        if (0 != pstFsm->bVoiceLocked)
        {
          pstFsm->bVoiceLocked = 0;
          pstFsm->bVoiceActive = 0;
          pstFsm->u64HkLastUpMs = 0u;
          pstFsm->bSuppressNextUp = 1;
          return YW_SHELL_HK_ACT_STOP;
        }
        if ((0 == pstFsm->bVoiceActive) && (0u != pstFsm->stHk.u8AllowDoubleTap) &&
            (pstFsm->u64HkLastUpMs > 0u) && (u64NowMs >= pstFsm->u64HkLastUpMs) &&
            ((u64NowMs - pstFsm->u64HkLastUpMs) <= (uint64)u16DtapMs))
        {
          pstFsm->bVoiceLocked = 1;
          pstFsm->bVoiceActive = 1;
          pstFsm->u64HkLastUpMs = 0u;
          pstFsm->bSuppressNextUp = 1;
          return YW_SHELL_HK_ACT_START_LOCK;
        }
      }
      return YW_SHELL_HK_ACT_NONE;
    }
    /* Key UP */
    {
      uint64 u64Held = (u64NowMs >= pstFsm->u64HkDownMs) ? (u64NowMs - pstFsm->u64HkDownMs) : 0u;
      int bWasDown = pstFsm->bHkDown;
      int bWasDirty = pstFsm->bHkDirty;
      pstFsm->bHkDown = 0;
      pstFsm->bHkDirty = 0;
      if (0 != pstFsm->bSuppressNextUp)
      {
        pstFsm->bSuppressNextUp = 0;
        pstFsm->u64HkLastUpMs = 0u;
        return YW_SHELL_HK_ACT_NONE;
      }
      if (0 != bWasDirty)
      {
        pstFsm->u64HkLastUpMs = 0u;
        if ((0 != pstFsm->bVoiceActive) && (0 == pstFsm->bVoiceLocked))
        {
          pstFsm->bVoiceActive = 0;
          return YW_SHELL_HK_ACT_CANCEL;
        }
        return YW_SHELL_HK_ACT_NONE;
      }
      if (0 != pstFsm->bVoiceLocked)
      {
        return YW_SHELL_HK_ACT_NONE;
      }
      if (0 != pstFsm->bVoiceActive)
      {
        pstFsm->bVoiceActive = 0;
        pstFsm->u64HkLastUpMs = 0u;
        return (u64Held >= (uint64)u16HoldMin) ? YW_SHELL_HK_ACT_STOP : YW_SHELL_HK_ACT_CANCEL;
      }
      if ((0 != pstFsm->bVoiceStopping) || (0 == bWasDown) || (u64Held >= (uint64)u16HoldMin))
      {
        pstFsm->u64HkLastUpMs = 0u;
        return YW_SHELL_HK_ACT_NONE;
      }
      pstFsm->u64HkLastUpMs = u64NowMs;
      return YW_SHELL_HK_ACT_NONE;
    }
  }

  /* 按住单修饰热键期间按下任意其他键：置脏并取消按住说 */
  if ((0 != pstFsm->bHkDown) && (0 == bIsUp))
  {
    pstFsm->bHkDirty = 1;
    pstFsm->u64HkLastUpMs = 0u;
    if ((0 != pstFsm->bVoiceActive) && (0 == pstFsm->bVoiceLocked))
    {
      pstFsm->bVoiceActive = 0;
      return YW_SHELL_HK_ACT_CANCEL;
    }
  }
  return YW_SHELL_HK_ACT_NONE;
}

static yw_shell_hk_act_et yw__fsm_feed_fkey_combo(dm_io yw_shell_hk_fsm_st *pstFsm, dm_in int bIsUp,
                                                  dm_in int bIsRepeat, dm_in uint64 u64NowMs,
                                                  dm_out int *pbConsumeOut)
{
  if (NULL != pbConsumeOut)
  {
    *pbConsumeOut = 1;
  }
  if (0 == bIsUp)
  {
    if ((0 != pstFsm->bHkDown) || (0 != bIsRepeat))
    {
      return YW_SHELL_HK_ACT_NONE;
    }
    pstFsm->bHkDown = 1;
    if (0 != pstFsm->bVoiceStopping)
    {
      pstFsm->bVoiceStopping = 0;
      pstFsm->bVoiceActive = 0;
      pstFsm->bVoiceLocked = 0;
      pstFsm->bSuppressNextUp = 1;
      return YW_SHELL_HK_ACT_KEEP_PARTIAL;
    }
    if (0 != pstFsm->bVoiceActive)
    {
      pstFsm->bVoiceActive = 0;
      pstFsm->bVoiceLocked = 0;
      pstFsm->bSuppressNextUp = 1;
      return YW_SHELL_HK_ACT_STOP;
    }
    pstFsm->bVoiceActive = 1;
    pstFsm->bVoiceLocked = 0;
    pstFsm->u64HkDownMs = u64NowMs;
    return YW_SHELL_HK_ACT_START_HOLD;
  }
  pstFsm->bHkDown = 0;
  if (0 != pstFsm->bSuppressNextUp)
  {
    pstFsm->bSuppressNextUp = 0;
    return YW_SHELL_HK_ACT_NONE;
  }
  if ((0 != pstFsm->bVoiceStopping) || (0 == pstFsm->bVoiceActive))
  {
    return YW_SHELL_HK_ACT_NONE;
  }
  {
    uint64 u64Held = (u64NowMs >= pstFsm->u64HkDownMs) ? (u64NowMs - pstFsm->u64HkDownMs) : 0u;
    uint16 u16KeyHoldMin = (pstFsm->stHk.u16HoldMinMs > 350u) ? pstFsm->stHk.u16HoldMinMs : 350u;
    if (u64Held < (uint64)u16KeyHoldMin)
    {
      pstFsm->bVoiceLocked = 1;
      return YW_SHELL_HK_ACT_NONE;
    }
    if (0 == pstFsm->bVoiceLocked)
    {
      pstFsm->bVoiceActive = 0;
      pstFsm->bVoiceLocked = 0;
      return YW_SHELL_HK_ACT_STOP;
    }
  }
  return YW_SHELL_HK_ACT_NONE;
}

yw_shell_hk_act_et yw_shell_hk_fsm_feed(dm_io yw_shell_hk_fsm_st *pstFsm, dm_in uint16 u16KeyCode,
                                        dm_in int bIsUp, dm_in int bInjected, dm_in int bIsRepeat,
                                        dm_in int bOtherModsHeld, dm_in int bIsInterruptKey,
                                        dm_in uint32 u32Mods, dm_in uint64 u64NowMs,
                                        dm_out int *pbConsumeOut)
{
  int bMatched = 0;

  if (NULL != pbConsumeOut)
  {
    *pbConsumeOut = 0;
  }
  if ((NULL == pstFsm) || (0 != bInjected) || (0 == pstFsm->bVoiceEnabled) ||
      (0 != pstFsm->bRecordingHk))
  {
    return YW_SHELL_HK_ACT_NONE;
  }

  /* 追踪被消费回车的抬起事件 */
  if ((0 != bIsUp) && (YW_SHELL_KEY_RETURN == u16KeyCode))
  {
    if (0 != pstFsm->bEnterDown)
    {
      pstFsm->bEnterDown = 0;
      if (NULL != pbConsumeOut)
      {
        *pbConsumeOut = 1;
      }
    }
    return YW_SHELL_HK_ACT_NONE;
  }

  /* 录音/转写态按 Esc 立即取消 */
  if ((0 == bIsUp) && (YW_SHELL_KEY_ESCAPE == u16KeyCode) &&
      ((0 != pstFsm->bVoiceActive) || (0 != pstFsm->bVoiceStopping)))
  {
    pstFsm->bVoiceActive = 0;
    pstFsm->bVoiceLocked = 0;
    pstFsm->bVoiceStopping = 0;
    pstFsm->bSuppressNextUp = 0;
    pstFsm->bEnterDown = 0;
    if (NULL != pbConsumeOut)
    {
      *pbConsumeOut = 1;
    }
    return YW_SHELL_HK_ACT_CANCEL;
  }

  /* 录音/转写态无修饰 Enter 统一语义（含 bIsRepeat + bEnterDown 双重防连发） */
  if ((0 == bIsUp) && (YW_SHELL_KEY_RETURN == u16KeyCode) &&
      (0u == (u32Mods & YW_SHELL_MOD_ALL_MASK)) &&
      ((0 != pstFsm->bVoiceActive) || (0 != pstFsm->bVoiceStopping)))
  {
    if (NULL != pbConsumeOut)
    {
      *pbConsumeOut = 1;
    }
    if ((0 != pstFsm->bEnterDown) || (0 != bIsRepeat))
    {
      return YW_SHELL_HK_ACT_NONE;
    }
    pstFsm->bEnterDown = 1;
    if (0 != pstFsm->bHkDown)
    {
      pstFsm->bSuppressNextUp = 1;
    }
    pstFsm->u64HkLastUpMs = 0u;
    if (0 != pstFsm->bVoiceStopping)
    {
      pstFsm->bVoiceActive = 0;
      pstFsm->bVoiceLocked = 0;
      pstFsm->bVoiceStopping = 0;
      return YW_SHELL_HK_ACT_KEEP_PARTIAL_ENTER;
    }
    pstFsm->bVoiceActive = 0;
    pstFsm->bVoiceLocked = 0;
    pstFsm->bVoiceStopping = 1;
    return YW_SHELL_HK_ACT_STOP;
  }

  bMatched = yw__fsm_match(pstFsm, u16KeyCode, u32Mods, bIsUp);

  if (YW_SHELL_HK_SINGLE_MOD == pstFsm->stHk.u8Kind)
  {
    yw_shell_hk_act_et eAct = yw__fsm_feed_single_mod(pstFsm, bMatched, bIsUp, bOtherModsHeld,
                                                      u64NowMs, pbConsumeOut);
    if ((0 != bMatched) || (YW_SHELL_HK_ACT_NONE != eAct) || (0 != pstFsm->bHkDown))
    {
      return eAct;
    }
  }
  else if (((YW_SHELL_HK_FKEY == pstFsm->stHk.u8Kind) ||
            (YW_SHELL_HK_COMBO == pstFsm->stHk.u8Kind)) &&
           (0 != bMatched))
  {
    return yw__fsm_feed_fkey_combo(pstFsm, bIsUp, bIsRepeat, u64NowMs, pbConsumeOut);
  }

  /* 按键打断语音开关开启时，REC/ASR 态按下普通输入键 -> 先保稿收尾并放行当前按键 */
  if ((0 == bIsUp) && (0 != pstFsm->bKeyInterrupt) && (0 != bIsInterruptKey) &&
      ((0 != pstFsm->bVoiceActive) || (0 != pstFsm->bVoiceStopping)))
  {
    pstFsm->bVoiceActive = 0;
    pstFsm->bVoiceLocked = 0;
    pstFsm->bVoiceStopping = 0;
    pstFsm->u64HkLastUpMs = 0u;
    if (0 != pstFsm->bHkDown)
    {
      pstFsm->bSuppressNextUp = 1;
    }
    return YW_SHELL_HK_ACT_KEEP_PARTIAL;
  }
  return YW_SHELL_HK_ACT_NONE;
}

static void yw__vbar_copy_utf8(dm_out char *pcDst, dm_in size_t uCap, dm_in const char *pcSrc)
{
  size_t uLen = 0u;

  if ((NULL == pcDst) || (0u == uCap))
  {
    return;
  }
  if ((NULL == pcSrc) || ('\0' == pcSrc[0]))
  {
    pcDst[0] = '\0';
    return;
  }
  uLen = strlen(pcSrc);
  if (uLen >= uCap)
  {
    uLen = uCap - 1u;
    while ((uLen > 0u) && (0x80u == (((uint8)pcSrc[uLen]) & 0xC0u)))
    {
      uLen--;
    }
  }
  if (uLen > 0u)
  {
    memcpy(pcDst, pcSrc, uLen);
  }
  pcDst[uLen] = '\0';
}

void yw_shell_vbar_resolve(dm_in const yw_shell_vbar_in_st *pstIn,
                           dm_out yw_shell_vbar_vm_st *pstVm)
{
  int bHasWarn = 0;
  int bHasPreview = 0;
  int bHasCopy = 0;

  if (NULL == pstVm)
  {
    return;
  }
  memset(pstVm, 0, sizeof(*pstVm));
  pstVm->eMode = YW_SHELL_VBAR_MODE_HIDDEN;
  if (NULL == pstIn)
  {
    return;
  }

  bHasWarn = ((NULL != pstIn->pcWarnUtf8) && ('\0' != pstIn->pcWarnUtf8[0])) ? 1 : 0;
  bHasPreview = ((NULL != pstIn->pcPreviewUtf8) && ('\0' != pstIn->pcPreviewUtf8[0])) ? 1 : 0;
  bHasCopy = ((0u != pstIn->bHasCopyCard) && (NULL != pstIn->pcCopyUtf8) &&
              ('\0' != pstIn->pcCopyUtf8[0]))
                 ? 1
                 : 0;

  if ((uint8)YW_SHELL_VST_REC == pstIn->u8VoiceState)
  {
    pstVm->bVisible = 1u;
    pstVm->bShowPill = 1u;
    pstVm->bWaveActive = 1u;
    pstVm->u8AudioLevel = (pstIn->u8AudioLevel > 100u) ? 100u : pstIn->u8AudioLevel;
    pstVm->acPillText[0] = '\0';
    if (0 != bHasWarn)
    {
      yw__vbar_copy_utf8(pstVm->acBubbleText, sizeof(pstVm->acBubbleText), pstIn->pcWarnUtf8);
      pstVm->bShowBubble = ('\0' != pstVm->acBubbleText[0]) ? 1u : 0u;
    }
    else if (0 != bHasPreview)
    {
      (void)yw_shell_voice_tail_clamp_utf8(pstIn->pcPreviewUtf8, YW_SHELL_VBAR_TAIL_MAX_CP,
                                           pstVm->acBubbleText, sizeof(pstVm->acBubbleText));
      pstVm->bShowBubble = ('\0' != pstVm->acBubbleText[0]) ? 1u : 0u;
    }
    pstVm->eMode =
        (0u != pstVm->bShowBubble) ? YW_SHELL_VBAR_MODE_REC_BUBBLE : YW_SHELL_VBAR_MODE_REC_PILL;
    return;
  }

  if ((uint8)YW_SHELL_VST_ASR == pstIn->u8VoiceState)
  {
    pstVm->eMode = YW_SHELL_VBAR_MODE_ASR;
    pstVm->bVisible = 1u;
    pstVm->bShowPill = 1u;
    pstVm->bWaveActive = 0u;
    pstVm->u8AudioLevel = 0u;
    yw__vbar_copy_utf8(pstVm->acPillText, sizeof(pstVm->acPillText), "转写中…");
    if (0 != bHasWarn)
    {
      yw__vbar_copy_utf8(pstVm->acBubbleText, sizeof(pstVm->acBubbleText), pstIn->pcWarnUtf8);
      pstVm->bShowBubble = ('\0' != pstVm->acBubbleText[0]) ? 1u : 0u;
    }
    else if (0 != bHasPreview)
    {
      (void)yw_shell_voice_tail_clamp_utf8(pstIn->pcPreviewUtf8, YW_SHELL_VBAR_TAIL_MAX_CP,
                                           pstVm->acBubbleText, sizeof(pstVm->acBubbleText));
      pstVm->bShowBubble = ('\0' != pstVm->acBubbleText[0]) ? 1u : 0u;
    }
    return;
  }

  if (0 != bHasWarn)
  {
    pstVm->eMode = YW_SHELL_VBAR_MODE_WARN_TOAST;
    pstVm->bVisible = 1u;
    pstVm->bShowPill = 0u;
    pstVm->bShowBubble = 1u;
    pstVm->bAutoHide = 1u;
    pstVm->u32AutoHideMs = YW_SHELL_VBAR_AUTO_HIDE_MS;
    yw__vbar_copy_utf8(pstVm->acBubbleText, sizeof(pstVm->acBubbleText), pstIn->pcWarnUtf8);
    return;
  }

  if (0 != bHasCopy)
  {
    pstVm->bVisible = 1u;
    pstVm->bShowPill = 0u;
    pstVm->bShowBubble = 1u;
    pstVm->bCopyCard = 1u;
    (void)yw_shell_voice_tail_clamp_utf8(pstIn->pcCopyUtf8, YW_SHELL_VBAR_TAIL_MAX_CP,
                                         pstVm->acBubbleText, sizeof(pstVm->acBubbleText));
    if (0u != pstIn->bCopyVerified)
    {
      pstVm->eMode = YW_SHELL_VBAR_MODE_COPY_COPIED;
      pstVm->bCopyVerified = 1u;
      pstVm->bAutoHide = 1u;
      pstVm->u32AutoHideMs = YW_SHELL_VBAR_AUTO_HIDE_MS;
      yw__vbar_copy_utf8(pstVm->acActionLabel, sizeof(pstVm->acActionLabel), "已复制");
    }
    else
    {
      pstVm->eMode = YW_SHELL_VBAR_MODE_COPY_PENDING;
      pstVm->bCopyVerified = 0u;
      pstVm->bAutoHide = 0u;
      pstVm->u32AutoHideMs = 0u;
      yw__vbar_copy_utf8(pstVm->acActionLabel, sizeof(pstVm->acActionLabel), "点按复制");
    }
    return;
  }
}
