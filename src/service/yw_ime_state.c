/**
 ******************************************************************************
 * @file    yw_ime_state.c
 * @brief   全局中英态、单击 Shift 防误触、CapsLock 与安全输入态状态机实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.svc.ime_state"
#include "yw_ime_state.h"
#include "yw_cfg.h"
#include "../proto/yw_err.h"
#include <dm.h>
#include <dm/mem.h>

#include <string.h> /* memset */

#define YW_SHIFT_STUCK_RESET_MS 2000u

struct yw_ime_state
{
  yw_lang_et eLang;
  uint64 u64StateSeq;
  bool_t bShiftArmed;
  yw_mod_key_et eArmedSide;
  uint64 u64ShiftDownMs;
  uint64 u64ShiftLastDownMs;
  uint64 u64ArmedSession;
  uint64 u64FocusSession;
  bool_t bFocusSecure;
};

int yw_ime_state_create(dm_in yw_lang_et eInitLang, dm_out yw_ime_state_t **ppstOut)
{
  yw_ime_state_t *pstSt = NULL;

  if ((NULL == ppstOut) || ((YW_LANG_ZH != eInitLang) && (YW_LANG_EN != eInitLang)))
  {
    return DM_INVALID;
  }
  *ppstOut = NULL;
  pstSt = (yw_ime_state_t *)dm_malloc_tag(sizeof(yw_ime_state_t), YW_MEM_TAG_IME_STATE);
  if (NULL == pstSt)
  {
    return DM_ALLOC;
  }
  memset(pstSt, 0, sizeof(*pstSt));
  pstSt->eLang = eInitLang;
  pstSt->u64StateSeq = 1u;
  *ppstOut = pstSt;
  return DM_SUCCESS;
}

void yw_ime_state_destroy(dm_io yw_ime_state_t *pstSt)
{
  if (NULL == pstSt)
  {
    return;
  }
  dm_free_tag(pstSt);
  return;
}

static void yw__ime_toggle_lang_from_shift(dm_io yw_ime_state_t *pstSt, dm_in bool_t bHasPreedit,
                                           dm_io yw_mod_res_st *pstRes)
{
  yw_lang_et eOld = pstSt->eLang;

  pstSt->eLang = (YW_LANG_ZH == eOld) ? YW_LANG_EN : YW_LANG_ZH;
  pstSt->u64StateSeq++;
  pstRes->bLangChanged = DM_TRUE;
  pstRes->eNewLang = pstSt->eLang;
  pstRes->u64StateSeq = pstSt->u64StateSeq;
  pstRes->bShowCapsule = DM_TRUE;
  if ((YW_LANG_ZH == eOld) && (DM_TRUE == bHasPreedit))
  {
    pstRes->bCommitRawCode = DM_TRUE;
  }
  return;
}

static void yw__ime_handle_shift(dm_io yw_ime_state_t *pstSt, dm_in const yw_mod_ev_st *pstEv,
                                 dm_io yw_mod_res_st *pstRes)
{
  if (YW_MODA_TAP == pstEv->eAct)
  {
    yw__ime_toggle_lang_from_shift(pstSt, pstEv->bHasPreedit, pstRes);
    pstSt->bShiftArmed = DM_FALSE;
    pstSt->u64ShiftLastDownMs = 0u;
    return;
  }
  if (YW_MODA_DOWN == pstEv->eAct)
  {
    if (DM_TRUE == pstSt->bShiftArmed)
    {
      /* 左右 Shift 重叠按下时立即取消单击武装，避免释放其中一侧误切中英 */
      if (pstSt->eArmedSide != pstEv->eKey)
      {
        pstSt->bShiftArmed = DM_FALSE;
        pstSt->u64ShiftLastDownMs = 0u;
        return;
      }
      /* 同侧 Shift 再次 DOWN：仅时钟回拨或距上次 DOWN > 2000ms 判定前次 UP 丢失并重武装；否则视为长按连发保原起点 */
      if ((pstEv->u64MonoMs < pstSt->u64ShiftLastDownMs) ||
          ((pstEv->u64MonoMs - pstSt->u64ShiftLastDownMs) > (uint64)YW_SHIFT_STUCK_RESET_MS))
      {
        pstSt->u64ShiftDownMs = pstEv->u64MonoMs;
        pstSt->u64ShiftLastDownMs = pstEv->u64MonoMs;
        pstSt->u64ArmedSession = pstEv->u64SessionID;
      }
      else
      {
        pstSt->u64ShiftLastDownMs = pstEv->u64MonoMs;
      }
      return;
    }
    pstSt->bShiftArmed = DM_TRUE;
    pstSt->eArmedSide = pstEv->eKey;
    pstSt->u64ShiftDownMs = pstEv->u64MonoMs;
    pstSt->u64ShiftLastDownMs = pstEv->u64MonoMs;
    pstSt->u64ArmedSession = pstEv->u64SessionID;
    return;
  }
  if (YW_MODA_CANCEL == pstEv->eAct)
  {
    pstSt->bShiftArmed = DM_FALSE;
    pstSt->u64ShiftLastDownMs = 0u;
    return;
  }
  if (YW_MODA_UP == pstEv->eAct)
  {
    bool_t bSameSide = (pstSt->eArmedSide == pstEv->eKey) ? DM_TRUE : DM_FALSE;
    bool_t bSameSess = (pstSt->u64ArmedSession == pstEv->u64SessionID) ? DM_TRUE : DM_FALSE;
    bool_t bValidDur = ((pstEv->u64MonoMs >= pstSt->u64ShiftDownMs) &&
                        ((pstEv->u64MonoMs - pstSt->u64ShiftDownMs) < (uint64)YW_SHIFT_TAP_MAX_MS))
                           ? DM_TRUE
                           : DM_FALSE;

    if ((DM_TRUE == pstSt->bShiftArmed) && (DM_TRUE == bSameSide) && (DM_TRUE == bSameSess) &&
        (DM_TRUE == bValidDur))
    {
      yw__ime_toggle_lang_from_shift(pstSt, pstEv->bHasPreedit, pstRes);
    }
    pstSt->bShiftArmed = DM_FALSE;
    pstSt->u64ShiftLastDownMs = 0u;
  }
  return;
}

int yw_ime_state_on_mod(dm_io yw_ime_state_t *pstSt, dm_in const yw_mod_ev_st *pstEv,
                        dm_out yw_mod_res_st *pstRes)
{
  if ((NULL == pstSt) || (NULL == pstEv) || (NULL == pstRes))
  {
    return DM_INVALID;
  }
  if ((YW_MODA_DOWN != pstEv->eAct) && (YW_MODA_UP != pstEv->eAct) &&
      (YW_MODA_CANCEL != pstEv->eAct) && (YW_MODA_TAP != pstEv->eAct))
  {
    return DM_INVALID;
  }
  if ((YW_MODA_TAP == pstEv->eAct) && (YW_MODK_LSHIFT != pstEv->eKey) &&
      (YW_MODK_RSHIFT != pstEv->eKey))
  {
    return DM_INVALID;
  }
  memset(pstRes, 0, sizeof(*pstRes));
  pstRes->eNewLang = pstSt->eLang;
  pstRes->u64StateSeq = pstSt->u64StateSeq;

  switch (pstEv->eKey)
  {
  case YW_MODK_LSHIFT:
  case YW_MODK_RSHIFT:
    yw__ime_handle_shift(pstSt, pstEv, pstRes);
    return DM_SUCCESS;

  case YW_MODK_CAPSLOCK:
    pstSt->bShiftArmed = DM_FALSE;
    if ((YW_MODA_DOWN == pstEv->eAct) && (YW_LANG_ZH == pstSt->eLang) &&
        (DM_TRUE == pstEv->bHasPreedit))
    {
      pstRes->bCommitRawCode = DM_TRUE;
    }
    return DM_SUCCESS;

  case YW_MODK_MOUSE_DOWN:
    pstSt->bShiftArmed = DM_FALSE;
    return DM_SUCCESS;

  default:
    return DM_INVALID;
  }
}

void yw_ime_state_on_any_key(dm_io yw_ime_state_t *pstSt, dm_in uint32 u32Mods)
{
  (void)u32Mods;
  if (NULL == pstSt)
  {
    return;
  }
  pstSt->bShiftArmed = DM_FALSE;
  return;
}

bool_t yw_ime_state_combo_clears_preedit(dm_in uint32 u32Mods, dm_in bool_t bHasPreedit)
{
  uint32 u32ComboMask = YW_MOD_CTRL | YW_MOD_ALT | YW_MOD_META;
  if ((DM_TRUE == bHasPreedit) && (0u != (u32Mods & u32ComboMask)))
  {
    return DM_TRUE;
  }
  return DM_FALSE;
}

int yw_ime_state_set_lang(dm_io yw_ime_state_t *pstSt, dm_in yw_lang_et eLang,
                          dm_out uint64 *pu64SeqOut)
{
  if ((NULL == pstSt) || ((YW_LANG_ZH != eLang) && (YW_LANG_EN != eLang)))
  {
    return DM_INVALID;
  }
  pstSt->bShiftArmed = DM_FALSE;
  if (pstSt->eLang != eLang)
  {
    pstSt->eLang = eLang;
    pstSt->u64StateSeq++;
  }
  if (NULL != pu64SeqOut)
  {
    *pu64SeqOut = pstSt->u64StateSeq;
  }
  return DM_SUCCESS;
}

int yw_ime_state_set_focus(dm_io yw_ime_state_t *pstSt, dm_in uint64 u64SessionID,
                           dm_in bool_t bSecureField)
{
  if (NULL == pstSt)
  {
    return DM_INVALID;
  }
  pstSt->bShiftArmed = DM_FALSE;
  pstSt->u64FocusSession = u64SessionID;
  pstSt->bFocusSecure = (DM_TRUE == bSecureField) ? DM_TRUE : DM_FALSE;
  return DM_SUCCESS;
}

yw_lang_et yw_ime_state_lang_get(dm_in const yw_ime_state_t *pstSt, dm_out uint64 *pu64SeqOut)
{
  if (NULL == pstSt)
  {
    if (NULL != pu64SeqOut)
    {
      *pu64SeqOut = 0u;
    }
    return YW_LANG_ZH;
  }
  if (NULL != pu64SeqOut)
  {
    *pu64SeqOut = pstSt->u64StateSeq;
  }
  return pstSt->eLang;
}

bool_t yw_ime_state_is_secure(dm_in const yw_ime_state_t *pstSt, dm_in uint64 u64SessionID)
{
  if (NULL == pstSt)
  {
    return DM_FALSE;
  }
  if ((pstSt->u64FocusSession == u64SessionID) && (DM_TRUE == pstSt->bFocusSecure))
  {
    return DM_TRUE;
  }
  return DM_FALSE;
}

int yw_ime_state_check_input_allowed(dm_in const yw_ime_state_t *pstSt, dm_in uint64 u64SessionID,
                                     dm_in bool_t bEventSecureFlag)
{
  if ((DM_TRUE == bEventSecureFlag) || (DM_TRUE == yw_ime_state_is_secure(pstSt, u64SessionID)))
  {
    return YW_ERR_SECURE_FIELD;
  }
  return DM_SUCCESS;
}
