/**
 ******************************************************************************
 * @file    yw_win_voice_coord.c
 * @brief   全局单一 WH_KEYBOARD_LL + bHkDirty 护栏 + IUIAutomation2(80ms) + Q4 三级智能路由。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_win_voice_coord.h"

#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <objbase.h>
#include <oleauto.h>
#include <uiautomation.h>
#endif

#define YW__VC_VK_RETURN 0x0Du
#define YW__VC_VK_ESCAPE 0x1Bu
#define YW__VC_VK_SHIFT 0x10u
#define YW__VC_VK_CAPITAL 0x14u
#define YW__VC_VK_LSHIFT 0xA0u
#define YW__VC_VK_RSHIFT 0xA1u
#define YW__VC_SHIFT_TAP_MAX_MS YW_WIN_SHIFT_TAP_MAX_MS
#define YW__VC_UIA_BUDGET_MS 75u
#define YW__VC_START_CTX_BUDGET_MS 20u

/* ==================== 纯 C Shift 单击 / CapsLock 状态机 ==================== */

void yw_win_shift_fsm_init(dm_out yw_win_shift_fsm_st *pstFsm)
{
  if (NULL != pstFsm)
  {
    memset(pstFsm, 0, sizeof(*pstFsm));
  }
  return;
}

static uint8 yw__shift_resolve_side(dm_in uint32 u32Vk, dm_in uint32 u32Scan)
{
  if ((YW__VC_VK_RSHIFT == u32Vk) || (0x36u == u32Scan))
  {
    return YW_WIN_MODK_RSHIFT;
  }
  if ((YW__VC_VK_LSHIFT == u32Vk) || (0x2Au == u32Scan) || (YW__VC_VK_SHIFT == u32Vk))
  {
    return YW_WIN_MODK_LSHIFT;
  }
  return 0u;
}

yw_win_shift_act_et yw_win_shift_fsm_feed(dm_io yw_win_shift_fsm_st *pstFsm, dm_in uint32 u32Vk,
                                          dm_in uint32 u32Scan, dm_in int bIsUp,
                                          dm_in uint64 u64NowMs, dm_in int bMouseClicked,
                                          dm_out uint32 *pu32DurMsOut)
{
  uint8 u8Side = yw__shift_resolve_side(u32Vk, u32Scan);

  if (NULL != pu32DurMsOut)
  {
    *pu32DurMsOut = 0u;
  }
  if (NULL == pstFsm)
  {
    return YW_SHIFT_ACT_NONE;
  }
  if (0u != u8Side)
  {
    if (0 == bIsUp)
    {
      if (0 == pstFsm->bDown)
      {
        pstFsm->bDown = 1;
        pstFsm->bDirty = 0;
        pstFsm->u8Side = u8Side;
        pstFsm->u64DownMs = u64NowMs;
      }
      else if (u8Side != pstFsm->u8Side)
      {
        pstFsm->bDirty = 1;
      }
      return YW_SHIFT_ACT_NONE;
    }
    if (0 != pstFsm->bDown)
    {
      uint64 u64Dur = (u64NowMs >= pstFsm->u64DownMs) ? (u64NowMs - pstFsm->u64DownMs) : 0u;
      int bClean = ((u8Side == pstFsm->u8Side) && (0 == pstFsm->bDirty) && (0 == bMouseClicked) &&
                    (u64Dur < (uint64)YW__VC_SHIFT_TAP_MAX_MS))
                       ? 1
                       : 0;
      pstFsm->bDown = 0;
      pstFsm->bDirty = 0;
      if (0 != bClean)
      {
        if (NULL != pu32DurMsOut)
        {
          *pu32DurMsOut = (uint32)u64Dur;
        }
        return (YW_WIN_MODK_RSHIFT == u8Side) ? YW_SHIFT_ACT_TAP_R : YW_SHIFT_ACT_TAP_L;
      }
    }
    return YW_SHIFT_ACT_NONE;
  }

  if ((0 == bIsUp) && (0 != pstFsm->bDown))
  {
    pstFsm->bDirty = 1;
  }
  if (YW__VC_VK_CAPITAL == u32Vk)
  {
    if (0 == bIsUp)
    {
      if (0 == pstFsm->bCapsDown)
      {
        pstFsm->bCapsDown = 1;
        return YW_SHIFT_ACT_CAPS_DOWN;
      }
      return YW_SHIFT_ACT_NONE;
    }
    pstFsm->bCapsDown = 0;
  }
  return YW_SHIFT_ACT_NONE;
}

/* ==================== 纯 C 热键状态机（薄适配转调 shell/common/yw_shell_voice_fsm） ==================== */

static uint32 yw__hk_single_mod_bit(dm_in uint16 u16Keycode)
{
  if ((YW_SHELL_KEY_LSHIFT == u16Keycode) || (YW_SHELL_KEY_RSHIFT == u16Keycode))
  {
    return YW_SHELL_MOD_SHIFT;
  }
  if ((YW_SHELL_KEY_LCTRL == u16Keycode) || (YW_SHELL_KEY_RCTRL == u16Keycode))
  {
    return YW_SHELL_MOD_CTRL;
  }
  if ((YW_SHELL_KEY_LALT == u16Keycode) || (YW_SHELL_KEY_RALT == u16Keycode))
  {
    return YW_SHELL_MOD_ALT;
  }
  if ((YW_SHELL_KEY_LMETA == u16Keycode) || (YW_SHELL_KEY_RMETA == u16Keycode))
  {
    return YW_SHELL_MOD_META;
  }
  return 0u;
}

static yw_win_hk_act_et yw__vc_hk_feed_vk(dm_io yw_shell_hk_fsm_st *pstFsm, dm_in uint32 u32Vk,
                                          dm_in int bExtended, dm_in int bIsUp, dm_in int bInjected,
                                          dm_in uint32 u32Mods, dm_in uint64 u64NowMs,
                                          dm_out int *pbConsumeOut)
{
  uint16 u16Code = 0u;
  int bOtherMods = 0;
  int bIsInterrupt = 0;

  if (YW__VC_VK_RETURN == u32Vk)
  {
    u16Code = YW_SHELL_KEY_RETURN;
  }
  else if (YW__VC_VK_ESCAPE == u32Vk)
  {
    u16Code = YW_SHELL_KEY_ESCAPE;
  }
  else
  {
    u16Code = yw_win_vk_to_hotkey_code(u32Vk, bExtended);
  }
  if ((NULL != pstFsm) && (YW_SHELL_HK_SINGLE_MOD == pstFsm->stHk.u8Kind))
  {
    uint32 u32SelfMod = yw__hk_single_mod_bit(pstFsm->stHk.u16Keycode);
    bOtherMods = (0u != ((u32Mods & YW_SHELL_MOD_ALL_MASK) & ~u32SelfMod)) ? 1 : 0;
  }
  bIsInterrupt = yw_win_is_voice_interrupt_key(u32Vk, u32Mods);
  return (yw_win_hk_act_et)yw_shell_hk_fsm_feed(pstFsm, u16Code, bIsUp, bInjected, 0, bOtherMods,
                                                bIsInterrupt, u32Mods, u64NowMs, pbConsumeOut);
}

/* ==================== 纯 C 语音微上下文（转调 shell/common/yw_shell_voice_text） ==================== */

size_t yw_win_voice_trim_mid_sentence(dm_io char *pcUtf8, dm_in int bMidSentence)
{
  return yw_shell_voice_trim_mid_sentence(pcUtf8, bMidSentence);
}

static uint32 yw__vc_extract_context_terms(dm_in const wchar_t *pwPreceding, dm_in size_t uLen,
                                           dm_out char aacTerms[YW_VC_CTX_TERM_MAX]
                                                               [YW_VC_CTX_TERM_CAP],
                                           dm_in uint32 u32MaxTerms)
{
  char acUtf8[512];
  size_t uWinStart = 0u;
  size_t uOut = 0u;
  size_t uI = 0u;

  if ((NULL == pwPreceding) || (0u == uLen) || (NULL == aacTerms) || (0u == u32MaxTerms))
  {
    return 0u;
  }
  uWinStart = (uLen > 100u) ? (uLen - 100u) : 0u;
  for (uI = uWinStart; (uI < uLen) && ((uOut + 4u) < sizeof(acUtf8)); uI++)
  {
    uint32 u32Cp = (uint32)pwPreceding[uI];
    if (u32Cp <= 0x7Fu)
    {
      acUtf8[uOut++] = (char)u32Cp;
    }
    else if (u32Cp <= 0x7FFu)
    {
      acUtf8[uOut++] = (char)(0xC0u | (u32Cp >> 6u));
      acUtf8[uOut++] = (char)(0x80u | (u32Cp & 0x3Fu));
    }
    else
    {
      acUtf8[uOut++] = (char)(0xE0u | ((u32Cp >> 12u) & 0x0Fu));
      acUtf8[uOut++] = (char)(0x80u | ((u32Cp >> 6u) & 0x3Fu));
      acUtf8[uOut++] = (char)(0x80u | (u32Cp & 0x3Fu));
    }
  }
  acUtf8[uOut] = '\0';
  return yw_shell_voice_extract_context_terms_utf8(acUtf8, uOut, aacTerms, u32MaxTerms);
}

/* ==================== Windows 实时全局钩子、UIA 与 Q4 路由 ==================== */
#if defined(_WIN32)

struct yw_win_voice_coord
{
  HWND hwndHost;
  HHOOK hKbHook;
  yw_shell_hk_fsm_st stFsm;
  yw_win_shift_fsm_st stShiftFsm;
  yw_win_voice_arb_st stArb;
  int bComInit;
  IUIAutomation *pUia;
  DWORD dwSelfIntegrity;
  /* 供 WH_KEYBOARD_LL O(1) 快路径只读快照（仅主线程写） */
  volatile LONG lHookEnabled;
  volatile LONG lHookRecording;
  volatile LONG lHookVoiceActive;
  volatile LONG lHookKeyInterrupt;
  volatile LONG lHookSingleModDown;
  volatile LONG lHookKeyDown;
  volatile LONG lHookEnterDown;
  volatile LONG lHookEnterSwallowed;
  yw_shell_hotkey_st stHookHk;
};

static yw_win_voice_coord_t *g_pstActiveCoord = NULL;

static DWORD yw__vc_query_process_integrity(dm_in HANDLE hProc)
{
  HANDLE hTok = NULL;
  DWORD dwNeed = 0u;
  TOKEN_MANDATORY_LABEL *pstLbl = NULL;
  DWORD dwRid = SECURITY_MANDATORY_MEDIUM_RID;

  if (!OpenProcessToken(hProc, TOKEN_QUERY, &hTok) || (NULL == hTok))
  {
    return 0xFFFFFFFFu;
  }
  (void)GetTokenInformation(hTok, TokenIntegrityLevel, NULL, 0u, &dwNeed);
  if ((dwNeed > 0u) && (dwNeed < 4096u))
  {
    pstLbl = (TOKEN_MANDATORY_LABEL *)malloc(dwNeed);
    if ((NULL != pstLbl) &&
        GetTokenInformation(hTok, TokenIntegrityLevel, pstLbl, dwNeed, &dwNeed) &&
        (NULL != pstLbl->Label.Sid))
    {
      PUCHAR puCnt = GetSidSubAuthorityCount(pstLbl->Label.Sid);
      if ((NULL != puCnt) && (*puCnt > 0u))
      {
        dwRid = *GetSidSubAuthority(pstLbl->Label.Sid, (DWORD)(*puCnt - 1u));
      }
    }
    free(pstLbl);
  }
  (void)CloseHandle(hTok);
  return dwRid;
}

static uint32 yw__vc_query_async_mods(void)
{
  uint32 u32M = 0u;
  if (0 != (GetAsyncKeyState(VK_SHIFT) & 0x8000))
  {
    u32M |= YW_WIN_MOD_SHIFT;
  }
  if (0 != (GetAsyncKeyState(VK_CONTROL) & 0x8000))
  {
    u32M |= YW_WIN_MOD_CTRL;
  }
  if (0 != (GetAsyncKeyState(VK_MENU) & 0x8000))
  {
    u32M |= YW_WIN_MOD_ALT;
  }
  if ((0 != (GetAsyncKeyState(VK_LWIN) & 0x8000)) || (0 != (GetAsyncKeyState(VK_RWIN) & 0x8000)))
  {
    u32M |= YW_WIN_MOD_META;
  }
  return u32M;
}

/* 严格 O(1) 快路径（<10us）：禁止在此调任何 COM / UIA / IPC */
static LRESULT CALLBACK yw__vc_ll_kb_proc(int nCode, WPARAM wParam, LPARAM lParam)
{
  yw_win_voice_coord_t *pstC = g_pstActiveCoord;

  if ((HC_ACTION == nCode) && (NULL != pstC))
  {
    const KBDLLHOOKSTRUCT *pstKb = (const KBDLLHOOKSTRUCT *)lParam;
    int bIsUp = ((WM_KEYUP == wParam) || (WM_SYSKEYUP == wParam)) ? 1 : 0;
    int bIsDown = ((WM_KEYDOWN == wParam) || (WM_SYSKEYDOWN == wParam)) ? 1 : 0;

    if ((NULL != pstKb) && (0 != (bIsDown || bIsUp)))
    {
      /* 1. 全局 Shift 单击与 CapsLock 监测（不消费、不跳过 LLKHF_INJECTED，兼容 Edge/Notepad） */
      if (0 == pstC->lHookRecording)
      {
        int bWasShiftDown = pstC->stShiftFsm.bDown;
        int bMouseClicked = 0;
        uint32 u32ShiftDur = 0u;
        yw_win_shift_act_et eShiftAct = YW_SHIFT_ACT_NONE;

        if ((0 != bIsUp) && (0 != bWasShiftDown) &&
            ((VK_LSHIFT == pstKb->vkCode) || (VK_RSHIFT == pstKb->vkCode) ||
             (VK_SHIFT == pstKb->vkCode)))
        {
          bMouseClicked =
              (0 != ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON) |
                      GetAsyncKeyState(VK_MBUTTON)) &
                     0x8001))
                  ? 1
                  : 0;
        }
        eShiftAct = yw_win_shift_fsm_feed(&pstC->stShiftFsm, pstKb->vkCode, pstKb->scanCode, bIsUp,
                                          GetTickCount64(), bMouseClicked, &u32ShiftDur);
        if ((0 == bWasShiftDown) && (0 != pstC->stShiftFsm.bDown))
        {
          (void)GetAsyncKeyState(VK_LBUTTON);
          (void)GetAsyncKeyState(VK_RBUTTON);
          (void)GetAsyncKeyState(VK_MBUTTON);
        }
        if ((YW_SHIFT_ACT_TAP_L == eShiftAct) || (YW_SHIFT_ACT_TAP_R == eShiftAct))
        {
          WPARAM u8Side =
              (YW_SHIFT_ACT_TAP_R == eShiftAct) ? (WPARAM)YW_WIN_MODK_RSHIFT : (WPARAM)YW_WIN_MODK_LSHIFT;
          (void)PostMessageW(pstC->hwndHost, WM_YW_VC_SHIFT_TAP, u8Side, (LPARAM)u32ShiftDur);
        }
        else if (YW_SHIFT_ACT_CAPS_DOWN == eShiftAct)
        {
          (void)PostMessageW(pstC->hwndHost, WM_YW_VC_CAPS_DOWN, 0u, 0);
        }
      }

      /* 2. 语音热键拦截快路径（仍过滤 LLKHF_INJECTED） */
      if ((0 != pstC->lHookEnabled) && (0u == (pstKb->flags & LLKHF_INJECTED)))
      {
        int bExt = (0u != (pstKb->flags & LLKHF_EXTENDED)) ? 1 : 0;
        uint16 u16Code = yw_win_vk_to_hotkey_code(pstKb->vkCode, bExt);
        uint32 u32Mods = 0u;
        int bModsQueried = 0;
        int bNotify = 0;
        int bConsume = 0;

        if ((0 != bIsUp) && (VK_RETURN == pstKb->vkCode) && (0 != pstC->lHookEnterDown))
        {
          pstC->lHookEnterDown = 0;
          bNotify = 1;
          if (0 != pstC->lHookEnterSwallowed)
          {
            pstC->lHookEnterSwallowed = 0;
            bConsume = 1;
          }
        }
        else if ((0 != pstC->lHookVoiceActive) && (0 != bIsDown) && (VK_ESCAPE == pstKb->vkCode))
        {
          bNotify = 1;
          bConsume = 1;
        }
        else if ((0 != pstC->lHookVoiceActive) && (0 != bIsDown) && (VK_RETURN == pstKb->vkCode))
        {
          u32Mods = yw__vc_query_async_mods();
          bModsQueried = 1;
          if (0u == (u32Mods & YW_WIN_MOD_ALL_MASK))
          {
            if (0 == pstC->lHookEnterDown)
            {
              pstC->lHookEnterDown = 1;
              pstC->lHookEnterSwallowed = 1;
              bNotify = 1;
            }
            bConsume = 1;
          }
          else if ((YW_SHELL_HK_SINGLE_MOD == pstC->stHookHk.u8Kind) &&
                   (0 != pstC->lHookSingleModDown))
          {
            bNotify = 1;
            bConsume = 0;
          }
        }
        else if (YW_SHELL_HK_SINGLE_MOD == pstC->stHookHk.u8Kind)
        {
          if (u16Code == pstC->stHookHk.u16Keycode)
          {
            if ((0 != bIsDown) && (0 != pstC->lHookSingleModDown))
            {
              /* 抑制按住单修饰键产生的系统自动连发，避免重置长按计时 */
              bNotify = 0;
              bConsume = 1;
            }
            else
            {
              pstC->lHookSingleModDown = (0 != bIsDown) ? 1 : 0;
              bNotify = 1;
              /* 拦截单修饰语音热键（含右 Alt WM_SYSKEYDOWN/UP），彻底防止激活目标菜单栏 */
              bConsume = 1;
            }
          }
          else if ((0 != pstC->lHookSingleModDown) && (0 != bIsDown))
          {
            /* 组合键其他键（如 Alt+Tab）：异步通知主线程置 bHkDirty，并 100% 放行 */
            bNotify = 1;
            bConsume = 0;
          }
          else if ((0 != pstC->lHookVoiceActive) && (0 != pstC->lHookKeyInterrupt) &&
                   (0 != bIsDown))
          {
            u32Mods = yw__vc_query_async_mods();
            bModsQueried = 1;
            if (0 != yw_win_is_voice_interrupt_key(pstKb->vkCode, u32Mods))
            {
              bNotify = 1;
              bConsume = 0;
            }
          }
        }
        else if (u16Code == pstC->stHookHk.u16Keycode)
        {
          u32Mods = yw__vc_query_async_mods();
          bModsQueried = 1;
          if (YW_SHELL_HK_FKEY == pstC->stHookHk.u8Kind)
          {
            if ((0 != bIsDown) && (0u == u32Mods))
            {
              pstC->lHookKeyDown = 1;
              bNotify = 1;
              bConsume = 1;
            }
            else if ((0 != bIsUp) && (0 != pstC->lHookKeyDown))
            {
              pstC->lHookKeyDown = 0;
              bNotify = 1;
              bConsume = 1;
            }
          }
          else if (YW_SHELL_HK_COMBO == pstC->stHookHk.u8Kind)
          {
            if ((0 != bIsDown) && (u32Mods == pstC->stHookHk.u32ModMask))
            {
              pstC->lHookKeyDown = 1;
              bNotify = 1;
              bConsume = 1;
            }
            else if ((0 != bIsUp) && (0 != pstC->lHookKeyDown))
            {
              pstC->lHookKeyDown = 0;
              bNotify = 1;
              bConsume = 1;
            }
          }
          if ((0 == bNotify) && (0 != pstC->lHookVoiceActive) && (0 != pstC->lHookKeyInterrupt) &&
              (0 != bIsDown) && (0 != yw_win_is_voice_interrupt_key(pstKb->vkCode, u32Mods)))
          {
            bNotify = 1;
            bConsume = 0;
          }
        }
        else if ((0 != pstC->lHookVoiceActive) && (0 != pstC->lHookKeyInterrupt) && (0 != bIsDown))
        {
          u32Mods = yw__vc_query_async_mods();
          bModsQueried = 1;
          if (0 != yw_win_is_voice_interrupt_key(pstKb->vkCode, u32Mods))
          {
            bNotify = 1;
            bConsume = 0;
          }
        }

        if (0 != bNotify)
        {
          if (0 == bModsQueried)
          {
            u32Mods = yw__vc_query_async_mods();
          }
          WPARAM wp = (WPARAM)((pstKb->vkCode & 0xFFFFu) | (bExt ? 0x10000u : 0u) |
                               (bIsUp ? 0x20000u : 0u) | ((u32Mods & 0xFu) << 20u));
          (void)PostMessageW(pstC->hwndHost, WM_YW_VOICE_HK, wp, (LPARAM)pstKb->time);
        }
        if (0 != bConsume)
        {
          return 1;
        }
      }
    }
  }
  return CallNextHookEx(NULL, nCode, wParam, lParam);
}

static void yw__vc_init_uia(dm_io yw_win_voice_coord_t *pstC)
{
  IUIAutomation2 *pUia2 = NULL;
  HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

  if (SUCCEEDED(hr) || (S_FALSE == hr))
  {
    pstC->bComInit = 1;
  }
  hr = CoCreateInstance(&CLSID_CUIAutomation8, NULL, CLSCTX_INPROC_SERVER, &IID_IUIAutomation2,
                        (void **)&pUia2);
  if (SUCCEEDED(hr) && (NULL != pUia2))
  {
    (void)IUIAutomation2_put_TransactionTimeout(pUia2, 80u);
    (void)IUIAutomation2_put_ConnectionTimeout(pUia2, 80u);
    (void)IUIAutomation2_QueryInterface(pUia2, &IID_IUIAutomation, (void **)&pstC->pUia);
    (void)IUIAutomation2_Release(pUia2);
    return;
  }
  (void)CoCreateInstance(&CLSID_CUIAutomation, NULL, CLSCTX_INPROC_SERVER, &IID_IUIAutomation,
                         (void **)&pstC->pUia);
  return;
}

yw_win_voice_coord_t *yw_win_voice_coord_create(dm_in HWND hwndHost)
{
  yw_win_voice_coord_t *pstC = (yw_win_voice_coord_t *)calloc(1u, sizeof(*pstC));

  if (NULL == pstC)
  {
    return NULL;
  }
  pstC->hwndHost = hwndHost;
  yw_shell_hk_fsm_init(&pstC->stFsm, NULL);
  yw_win_shift_fsm_init(&pstC->stShiftFsm);
  yw_win_voice_arb_reset(&pstC->stArb);
  yw_win_voice_coord_set_key_interrupt(pstC, yw_win_voice_key_interrupt_get());
  pstC->stHookHk = pstC->stFsm.stHk;
  pstC->dwSelfIntegrity = yw__vc_query_process_integrity(GetCurrentProcess());
  yw__vc_init_uia(pstC);
  g_pstActiveCoord = pstC;
  pstC->hKbHook = SetWindowsHookExW(WH_KEYBOARD_LL, yw__vc_ll_kb_proc, NULL, 0u);
  return pstC;
}

void yw_win_voice_coord_destroy(dm_io yw_win_voice_coord_t *pstCoord)
{
  if (NULL == pstCoord)
  {
    return;
  }
  if (NULL != pstCoord->hwndHost)
  {
    (void)KillTimer(pstCoord->hwndHost, YW_VOICE_HOLD_TIMER_ID);
  }
  pstCoord->lHookEnabled = 0;
  if (NULL != pstCoord->hKbHook)
  {
    (void)UnhookWindowsHookEx(pstCoord->hKbHook);
    pstCoord->hKbHook = NULL;
  }
  if (g_pstActiveCoord == pstCoord)
  {
    g_pstActiveCoord = NULL;
  }
  if (NULL != pstCoord->pUia)
  {
    (void)IUIAutomation_Release(pstCoord->pUia);
    pstCoord->pUia = NULL;
  }
  if (0 != pstCoord->bComInit)
  {
    CoUninitialize();
    pstCoord->bComInit = 0;
  }
  free(pstCoord);
  return;
}

void yw_win_voice_coord_sync_config(dm_io yw_win_voice_coord_t *pstCoord, dm_in int bVoiceEnabled,
                                    dm_in const yw_shell_hotkey_st *pstHk, dm_in int bRecordingHk)
{
  int bWantVoice = ((0 != bVoiceEnabled) && (0 == bRecordingHk)) ? 1 : 0;
  int bHkChanged = 0;

  if (NULL == pstCoord)
  {
    return;
  }
  yw_shell_hk_fsm_set_config(&pstCoord->stFsm, bVoiceEnabled, pstHk, bRecordingHk);
  bHkChanged = ((pstCoord->stHookHk.u8Kind != pstCoord->stFsm.stHk.u8Kind) ||
                (pstCoord->stHookHk.u16Keycode != pstCoord->stFsm.stHk.u16Keycode) ||
                (pstCoord->stHookHk.u32ModMask != pstCoord->stFsm.stHk.u32ModMask))
                   ? 1
                   : 0;
  pstCoord->stHookHk = pstCoord->stFsm.stHk;
  pstCoord->lHookEnabled = bWantVoice;
  pstCoord->lHookRecording = (0 != bRecordingHk) ? 1 : 0;
  if (0 != bRecordingHk)
  {
    yw_win_shift_fsm_init(&pstCoord->stShiftFsm);
  }
  if ((0 == bWantVoice) || (0 != bHkChanged))
  {
    pstCoord->lHookSingleModDown = 0;
    pstCoord->lHookKeyDown = 0;
  }
  if (0 == bWantVoice)
  {
    pstCoord->lHookEnterDown = 0;
    pstCoord->lHookEnterSwallowed = 0;
    if (NULL != pstCoord->hwndHost)
    {
      (void)KillTimer(pstCoord->hwndHost, YW_VOICE_HOLD_TIMER_ID);
    }
  }
  if (NULL == pstCoord->hKbHook)
  {
    pstCoord->hKbHook = SetWindowsHookExW(WH_KEYBOARD_LL, yw__vc_ll_kb_proc, NULL, 0u);
  }
  return;
}

void yw_win_voice_coord_set_active(dm_io yw_win_voice_coord_t *pstCoord, dm_in int bVoiceActive)
{
  if (NULL == pstCoord)
  {
    return;
  }
  yw_shell_hk_fsm_set_active(&pstCoord->stFsm, bVoiceActive);
  pstCoord->lHookVoiceActive =
      ((0 != pstCoord->stFsm.bVoiceActive) || (0 != pstCoord->stFsm.bVoiceStopping)) ? 1 : 0;
  return;
}

void yw_win_voice_coord_set_stopping(dm_io yw_win_voice_coord_t *pstCoord,
                                     dm_in int bVoiceStopping)
{
  if (NULL == pstCoord)
  {
    return;
  }
  yw_shell_hk_fsm_set_stopping(&pstCoord->stFsm, bVoiceStopping);
  pstCoord->lHookVoiceActive =
      ((0 != pstCoord->stFsm.bVoiceActive) || (0 != pstCoord->stFsm.bVoiceStopping)) ? 1 : 0;
  return;
}

int yw_win_voice_coord_is_stopping(dm_in const yw_win_voice_coord_t *pstCoord)
{
  return ((NULL != pstCoord) && (0 != pstCoord->stFsm.bVoiceStopping)) ? 1 : 0;
}

void yw_win_voice_coord_set_key_interrupt(dm_io yw_win_voice_coord_t *pstCoord, dm_in int bEnable)
{
  if (NULL == pstCoord)
  {
    return;
  }
  yw_shell_hk_fsm_set_key_interrupt(&pstCoord->stFsm, bEnable);
  pstCoord->lHookKeyInterrupt = (0 != pstCoord->stFsm.bKeyInterrupt) ? 1 : 0;
  return;
}

int yw_win_voice_coord_on_voice_state(dm_io yw_win_voice_coord_t *pstCoord, dm_in uint8 u8VoiceState,
                                      dm_in uint64 u64CurUtterID, dm_in uint64 u64EvUtterID)
{
  int bAccepted = 0;

  if (NULL == pstCoord)
  {
    return 0;
  }
  bAccepted =
      yw_shell_hk_fsm_on_voice_state(&pstCoord->stFsm, u8VoiceState, u64CurUtterID, u64EvUtterID);
  pstCoord->lHookVoiceActive =
      ((0 != pstCoord->stFsm.bVoiceActive) || (0 != pstCoord->stFsm.bVoiceStopping)) ? 1 : 0;
  return bAccepted;
}

yw_win_hk_act_et yw_win_voice_coord_on_msg(dm_io yw_win_voice_coord_t *pstCoord, dm_in WPARAM wParam,
                                           dm_in LPARAM lParam)
{
  uint32 u32Vk = (uint32)(wParam & 0xFFFFu);
  int bExt = (0u != (wParam & 0x10000u)) ? 1 : 0;
  int bIsUp = (0u != (wParam & 0x20000u)) ? 1 : 0;
  uint32 u32Mods = (uint32)((wParam >> 20u) & 0xFu);
  uint64 u64NowMs = GetTickCount64();
  int bConsume = 0;
  int bWasHkDown = 0;
  yw_win_hk_act_et eAct = YW_HK_ACT_NONE;

  (void)lParam;
  if (NULL == pstCoord)
  {
    return YW_HK_ACT_NONE;
  }
  bWasHkDown = pstCoord->stFsm.bHkDown;
  eAct = yw__vc_hk_feed_vk(&pstCoord->stFsm, u32Vk, bExt, bIsUp, 0, u32Mods, u64NowMs, &bConsume);
  pstCoord->lHookVoiceActive =
      ((0 != pstCoord->stFsm.bVoiceActive) || (0 != pstCoord->stFsm.bVoiceStopping)) ? 1 : 0;

  if (YW_SHELL_HK_SINGLE_MOD == pstCoord->stFsm.stHk.u8Kind)
  {
    if ((0 != pstCoord->stFsm.bHkDown) && (0 == pstCoord->stFsm.bHkDirty) &&
        (0 == pstCoord->stFsm.bVoiceActive) && (0 == pstCoord->stFsm.bVoiceLocked) &&
        (0 == pstCoord->stFsm.bVoiceStopping) && (0 == pstCoord->stFsm.bSuppressNextUp))
    {
      if ((0 == bWasHkDown) && (0 == bIsUp))
      {
        (void)SetTimer(pstCoord->hwndHost, YW_VOICE_HOLD_TIMER_ID,
                       pstCoord->stFsm.stHk.u16HoldMinMs, NULL);
      }
    }
    else
    {
      (void)KillTimer(pstCoord->hwndHost, YW_VOICE_HOLD_TIMER_ID);
    }
  }
  return eAct;
}

yw_win_hk_act_et yw_win_voice_coord_on_hold_timer(dm_io yw_win_voice_coord_t *pstCoord)
{
  yw_win_hk_act_et eAct = YW_HK_ACT_NONE;

  if (NULL == pstCoord)
  {
    return YW_HK_ACT_NONE;
  }
  (void)KillTimer(pstCoord->hwndHost, YW_VOICE_HOLD_TIMER_ID);
  eAct = (yw_win_hk_act_et)yw_shell_hk_fsm_poll_hold(&pstCoord->stFsm, GetTickCount64());
  pstCoord->lHookVoiceActive =
      ((0 != pstCoord->stFsm.bVoiceActive) || (0 != pstCoord->stFsm.bVoiceStopping)) ? 1 : 0;
  return eAct;
}

static int yw__vc_is_foreground_uipi_blocked(dm_in const yw_win_voice_coord_t *pstCoord)
{
  HWND hwndFg = GetForegroundWindow();
  DWORD dwPid = 0u;
  HANDLE hProc = NULL;
  DWORD dwTargetIl = 0u;

  if (NULL == hwndFg)
  {
    return 0;
  }
  (void)GetWindowThreadProcessId(hwndFg, &dwPid);
  if ((0u == dwPid) || (dwPid == GetCurrentProcessId()))
  {
    return 0;
  }
  hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, dwPid);
  if (NULL == hProc)
  {
    return (ERROR_ACCESS_DENIED == GetLastError()) ? 1 : 0;
  }
  dwTargetIl = yw__vc_query_process_integrity(hProc);
  (void)CloseHandle(hProc);
  return (dwTargetIl > pstCoord->dwSelfIntegrity) ? 1 : 0;
}

static int yw__vc_within_budget_ms(dm_in uint64 u64StartMs, dm_in uint32 u32BudgetMs)
{
  uint64 u64Now = GetTickCount64();
  return ((u64Now >= u64StartMs) && ((u64Now - u64StartMs) < (uint64)u32BudgetMs)) ? 1 : 0;
}

static int yw__vc_within_budget(dm_in uint64 u64StartMs)
{
  return yw__vc_within_budget_ms(u64StartMs, YW__VC_UIA_BUDGET_MS);
}

static int yw__vc_win32_is_password_focus(void)
{
  GUITHREADINFO stGti;

  memset(&stGti, 0, sizeof(stGti));
  stGti.cbSize = (DWORD)sizeof(stGti);
  if ((0 != GetGUIThreadInfo(0u, &stGti)) && (NULL != stGti.hwndFocus))
  {
    wchar_t awCls[32];
    memset(awCls, 0, sizeof(awCls));
    if (GetClassNameW(stGti.hwndFocus, awCls, 32) > 0)
    {
      if ((0 == lstrcmpiW(awCls, L"Edit")) || (0 == lstrcmpiW(awCls, L"RICHEDIT50W")) ||
          (0 == lstrcmpiW(awCls, L"RichEdit20W")))
      {
        LONG_PTR lStyle = GetWindowLongPtrW(stGti.hwndFocus, GWL_STYLE);
        if (0 != (lStyle & (LONG_PTR)ES_PASSWORD))
        {
          return 1;
        }
      }
    }
  }
  return 0;
}

static yw_vc_focus_kind_et yw__vc_probe_focus(dm_io yw_win_voice_coord_t *pstCoord)
{
  IUIAutomationElement *pEl = NULL;
  BOOL bPwd = FALSE;
  BOOL bEnabled = TRUE;
  BOOL bFocusable = TRUE;
  CONTROLTYPEID lCtrlType = 0;
  yw_vc_focus_kind_et eRes = YW_VC_FOCUS_NONE;
  uint64 u64T0 = GetTickCount64();
  int bDecided = 0;

  if (NULL == pstCoord)
  {
    return YW_VC_FOCUS_NONE;
  }
  if (0 != yw__vc_is_foreground_uipi_blocked(pstCoord))
  {
    return YW_VC_FOCUS_UIPI_BLOCKED;
  }
  if (NULL == pstCoord->pUia)
  {
    return YW_VC_FOCUS_NONE;
  }
  if (FAILED(IUIAutomation_GetFocusedElement(pstCoord->pUia, &pEl)) || (NULL == pEl))
  {
    return YW_VC_FOCUS_NONE;
  }

  if (SUCCEEDED(IUIAutomationElement_get_CurrentIsPassword(pEl, &bPwd)) && (FALSE != bPwd))
  {
    (void)IUIAutomationElement_Release(pEl);
    return YW_VC_FOCUS_PASSWORD;
  }
  if ((0 != yw__vc_within_budget(u64T0)) &&
      SUCCEEDED(IUIAutomationElement_get_CurrentIsEnabled(pEl, &bEnabled)) && (FALSE == bEnabled))
  {
    (void)IUIAutomationElement_Release(pEl);
    return YW_VC_FOCUS_NONE;
  }
  if ((0 != yw__vc_within_budget(u64T0)) &&
      SUCCEEDED(IUIAutomationElement_get_CurrentIsKeyboardFocusable(pEl, &bFocusable)) &&
      (FALSE == bFocusable))
  {
    (void)IUIAutomationElement_Release(pEl);
    return YW_VC_FOCUS_NONE;
  }

  /* 1. ValuePattern 优先判真/假焦点（覆盖 Chromium/Electron/WinUI/ComboBox 只读 vs 可写） */
  if (0 != yw__vc_within_budget(u64T0))
  {
    IUIAutomationValuePattern *pVal = NULL;
    if (SUCCEEDED(IUIAutomationElement_GetCurrentPatternAs(pEl, UIA_ValuePatternId,
                                                           &IID_IUIAutomationValuePattern,
                                                           (void **)&pVal)) &&
        (NULL != pVal))
    {
      BOOL bRo = TRUE;
      if (SUCCEEDED(IUIAutomationValuePattern_get_CurrentIsReadOnly(pVal, &bRo)))
      {
        eRes = (FALSE == bRo) ? YW_VC_FOCUS_EDITABLE : YW_VC_FOCUS_NONE;
        bDecided = 1;
      }
      (void)IUIAutomationValuePattern_Release(pVal);
    }
  }

  /* 2. 未由 ValuePattern 决断时，区分 Edit / TextEditPattern / 含活跃光标的 Document */
  if ((0 == bDecided) && (0 != yw__vc_within_budget(u64T0)))
  {
    if (SUCCEEDED(IUIAutomationElement_get_CurrentControlType(pEl, &lCtrlType)) &&
        (UIA_EditControlTypeId == lCtrlType))
    {
      eRes = YW_VC_FOCUS_EDITABLE;
      bDecided = 1;
    }
  }
  if ((0 == bDecided) && (0 != yw__vc_within_budget(u64T0)))
  {
    IUnknown *pTextEdit = NULL;
    if (SUCCEEDED(IUIAutomationElement_GetCurrentPattern(pEl, UIA_TextEditPatternId, &pTextEdit)) &&
        (NULL != pTextEdit))
    {
      eRes = YW_VC_FOCUS_EDITABLE;
      bDecided = 1;
      (void)IUnknown_Release(pTextEdit);
    }
  }
  if ((0 == bDecided) && (UIA_DocumentControlTypeId == lCtrlType) &&
      (0 != yw__vc_within_budget(u64T0)))
  {
    IUIAutomationTextPattern2 *pTp2 = NULL;
    if (SUCCEEDED(IUIAutomationElement_GetCurrentPatternAs(pEl, UIA_TextPattern2Id,
                                                           &IID_IUIAutomationTextPattern2,
                                                           (void **)&pTp2)) &&
        (NULL != pTp2))
    {
      BOOL bActive = FALSE;
      IUIAutomationTextRange *pCaret = NULL;
      if (SUCCEEDED(IUIAutomationTextPattern2_GetCaretRange(pTp2, &bActive, &pCaret)))
      {
        if ((FALSE != bActive) && (NULL != pCaret))
        {
          eRes = YW_VC_FOCUS_EDITABLE;
        }
        if (NULL != pCaret)
        {
          (void)IUIAutomationTextRange_Release(pCaret);
        }
      }
      (void)IUIAutomationTextPattern2_Release(pTp2);
    }
  }

  (void)IUIAutomationElement_Release(pEl);
  return eRes;
}

static int yw__vc_capture_from_range(dm_io IUIAutomationTextRange *pSel, dm_in uint64 u64T0,
                                     dm_in uint32 u32BudgetMs,
                                     dm_io yw_vc_micro_ctx_st *pstCtxOut)
{
  IUIAutomationTextRange *pBefore = NULL;
  IUIAutomationTextRange *pAfter = NULL;
  int bCaptured = 0;

  if ((NULL == pSel) || (NULL == pstCtxOut))
  {
    return 0;
  }
  if ((0 != yw__vc_within_budget_ms(u64T0, u32BudgetMs)) &&
      SUCCEEDED(IUIAutomationTextRange_Clone(pSel, &pBefore)) && (NULL != pBefore))
  {
    int iMoved = 0;
    BSTR bstrPre = NULL;
    (void)IUIAutomationTextRange_MoveEndpointByRange(pBefore, TextPatternRangeEndpoint_End, pSel,
                                                     TextPatternRangeEndpoint_Start);
    (void)IUIAutomationTextRange_MoveEndpointByUnit(pBefore, TextPatternRangeEndpoint_Start,
                                                    TextUnit_Character, -100, &iMoved);
    if (SUCCEEDED(IUIAutomationTextRange_GetText(pBefore, 128, &bstrPre)) && (NULL != bstrPre))
    {
      UINT uPreLen = SysStringLen(bstrPre);
      if (uPreLen > 0u)
      {
        pstCtxOut->u32TermCount = yw__vc_extract_context_terms(
            bstrPre, (size_t)uPreLen, pstCtxOut->aacTerms, YW_VC_CTX_TERM_MAX);
      }
      bCaptured = 1;
      SysFreeString(bstrPre);
    }
    (void)IUIAutomationTextRange_Release(pBefore);
  }
  if ((0 != yw__vc_within_budget_ms(u64T0, u32BudgetMs)) &&
      SUCCEEDED(IUIAutomationTextRange_Clone(pSel, &pAfter)) && (NULL != pAfter))
  {
    int iMoved = 0;
    BSTR bstrPost = NULL;
    (void)IUIAutomationTextRange_MoveEndpointByRange(pAfter, TextPatternRangeEndpoint_Start, pSel,
                                                     TextPatternRangeEndpoint_End);
    (void)IUIAutomationTextRange_MoveEndpointByUnit(pAfter, TextPatternRangeEndpoint_End,
                                                    TextUnit_Character, 1, &iMoved);
    if (SUCCEEDED(IUIAutomationTextRange_GetText(pAfter, 4, &bstrPost)) && (NULL != bstrPost))
    {
      if (SysStringLen(bstrPost) >= 1u)
      {
        pstCtxOut->bMidSentence = yw_shell_voice_is_mid_sentence_char((uint32)bstrPost[0]);
      }
      bCaptured = 1;
      SysFreeString(bstrPost);
    }
    (void)IUIAutomationTextRange_Release(pAfter);
  }
  return bCaptured;
}

static int yw__vc_capture_from_element(dm_io IUIAutomationElement *pEl, dm_in uint64 u64T0,
                                       dm_in uint32 u32BudgetMs,
                                       dm_io yw_vc_micro_ctx_st *pstCtxOut)
{
  int bCaptured = 0;

  if ((NULL == pEl) || (NULL == pstCtxOut))
  {
    return 0;
  }
  /* 路径 A：优先经 TextPattern / TextPattern2 读取光标前后约 100 字与后置 1 字符 */
  if (0 != yw__vc_within_budget_ms(u64T0, u32BudgetMs))
  {
    IUIAutomationTextRange *pSel = NULL;
    IUIAutomationTextPattern *pTp = NULL;
    if (SUCCEEDED(IUIAutomationElement_GetCurrentPatternAs(pEl, UIA_TextPatternId,
                                                           &IID_IUIAutomationTextPattern,
                                                           (void **)&pTp)) &&
        (NULL != pTp))
    {
      IUIAutomationTextRangeArray *pArr = NULL;
      if (SUCCEEDED(IUIAutomationTextPattern_GetSelection(pTp, &pArr)) && (NULL != pArr))
      {
        int iArrLen = 0;
        if (SUCCEEDED(IUIAutomationTextRangeArray_get_Length(pArr, &iArrLen)) && (iArrLen > 0))
        {
          (void)IUIAutomationTextRangeArray_GetElement(pArr, 0, &pSel);
        }
        (void)IUIAutomationTextRangeArray_Release(pArr);
      }
      (void)IUIAutomationTextPattern_Release(pTp);
    }
    if ((NULL == pSel) && (0 != yw__vc_within_budget_ms(u64T0, u32BudgetMs)))
    {
      IUIAutomationTextPattern2 *pTp2 = NULL;
      if (SUCCEEDED(IUIAutomationElement_GetCurrentPatternAs(pEl, UIA_TextPattern2Id,
                                                             &IID_IUIAutomationTextPattern2,
                                                             (void **)&pTp2)) &&
          (NULL != pTp2))
      {
        BOOL bActive = FALSE;
        IUIAutomationTextRange *pCaret = NULL;
        if (SUCCEEDED(IUIAutomationTextPattern2_GetCaretRange(pTp2, &bActive, &pCaret)))
        {
          if (FALSE != bActive)
          {
            pSel = pCaret;
          }
          else if (NULL != pCaret)
          {
            (void)IUIAutomationTextRange_Release(pCaret);
          }
        }
        (void)IUIAutomationTextPattern2_Release(pTp2);
      }
    }
    if (NULL != pSel)
    {
      bCaptured = yw__vc_capture_from_range(pSel, u64T0, u32BudgetMs, pstCtxOut);
      (void)IUIAutomationTextRange_Release(pSel);
    }
  }

  /* 路径 B：单行经典控件退化至 ValuePattern 读取末尾约 200 字提取术语 */
  if ((0 == bCaptured) && (0 != yw__vc_within_budget_ms(u64T0, u32BudgetMs)))
  {
    IUIAutomationValuePattern *pVal = NULL;
    if (SUCCEEDED(IUIAutomationElement_GetCurrentPatternAs(pEl, UIA_ValuePatternId,
                                                           &IID_IUIAutomationValuePattern,
                                                           (void **)&pVal)) &&
        (NULL != pVal))
    {
      BSTR bstrVal = NULL;
      if (SUCCEEDED(IUIAutomationValuePattern_get_CurrentValue(pVal, &bstrVal)) &&
          (NULL != bstrVal))
      {
        UINT uValLen = SysStringLen(bstrVal);
        if (uValLen > 0u)
        {
          UINT uOff = (uValLen > 200u) ? (uValLen - 200u) : 0u;
          pstCtxOut->u32TermCount = yw__vc_extract_context_terms(
              bstrVal + uOff, (size_t)(uValLen - uOff), pstCtxOut->aacTerms, YW_VC_CTX_TERM_MAX);
          bCaptured = 1;
        }
        SysFreeString(bstrVal);
      }
      (void)IUIAutomationValuePattern_Release(pVal);
    }
  }
  return bCaptured;
}

yw_vc_focus_kind_et yw_win_voice_coord_prepare_start(dm_io yw_win_voice_coord_t *pstCoord,
                                                     dm_out yw_vc_micro_ctx_st *pstCtxOut)
{
  IUIAutomationElement *pEl = NULL;
  BOOL bPwd = FALSE;
  uint64 u64T0 = GetTickCount64();

  if (NULL != pstCtxOut)
  {
    memset(pstCtxOut, 0, sizeof(*pstCtxOut));
  }
  if (NULL == pstCoord)
  {
    return YW_VC_FOCUS_NONE;
  }
  /* 0.01ms Win32 原生密码框快判，零 COM 往返 */
  if (0 != yw__vc_win32_is_password_focus())
  {
    return YW_VC_FOCUS_PASSWORD;
  }
  if (0 != yw__vc_is_foreground_uipi_blocked(pstCoord))
  {
    return YW_VC_FOCUS_UIPI_BLOCKED;
  }
  if (NULL == pstCoord->pUia)
  {
    return YW_VC_FOCUS_NONE;
  }
  if (FAILED(IUIAutomation_GetFocusedElement(pstCoord->pUia, &pEl)) || (NULL == pEl))
  {
    return YW_VC_FOCUS_NONE;
  }
  /* 单次 UIA 密码框校验（跳过 probe_focus 的 7 次冗余可编辑性 COM RPC），守住 M-02 硬红线 */
  if (SUCCEEDED(IUIAutomationElement_get_CurrentIsPassword(pEl, &bPwd)) && (FALSE != bPwd))
  {
    (void)IUIAutomationElement_Release(pEl);
    return YW_VC_FOCUS_PASSWORD;
  }
  /* 紧预算(20ms)复用同一 pEl 提取微上下文，超时立即让路起录，绝不挡首包开麦 */
  if ((NULL != pstCtxOut) && (0 != yw__vc_within_budget_ms(u64T0, YW__VC_START_CTX_BUDGET_MS)))
  {
    (void)yw__vc_capture_from_element(pEl, u64T0, YW__VC_START_CTX_BUDGET_MS, pstCtxOut);
  }
  (void)IUIAutomationElement_Release(pEl);
  return YW_VC_FOCUS_NONE;
}

static int yw__vc_send_unicode_utf8(dm_in const char *pcUtf8)
{
  int iWLen = 0;
  wchar_t *pwBuf = NULL;
  INPUT *pstIn = NULL;
  UINT uCnt = 0u;
  int iI = 0;
  int bOk = 0;

  if ((NULL == pcUtf8) || ('\0' == pcUtf8[0]))
  {
    return 0;
  }
  iWLen = MultiByteToWideChar(CP_UTF8, 0u, pcUtf8, -1, NULL, 0);
  if (iWLen <= 1)
  {
    return 0;
  }
  pwBuf = (wchar_t *)calloc((size_t)iWLen, sizeof(wchar_t));
  pstIn = (INPUT *)calloc((size_t)(iWLen - 1) * 4u, sizeof(INPUT));
  if ((NULL == pwBuf) || (NULL == pstIn))
  {
    free(pwBuf);
    free(pstIn);
    return 0;
  }
  if (MultiByteToWideChar(CP_UTF8, 0u, pcUtf8, -1, pwBuf, iWLen) > 1)
  {
    for (iI = 0; iI < (iWLen - 1); iI++)
    {
      wchar_t wc = pwBuf[iI];
      if ((L'\r' == wc) && (L'\n' == pwBuf[iI + 1]))
      {
        continue;
      }
      if ((L'\n' == wc) || (L'\r' == wc))
      {
        /* 多行语音注入 Shift+Enter 防止聊天窗口误发送 */
        pstIn[uCnt].type = INPUT_KEYBOARD;
        pstIn[uCnt++].ki.wVk = VK_SHIFT;
        pstIn[uCnt].type = INPUT_KEYBOARD;
        pstIn[uCnt++].ki.wVk = VK_RETURN;
        pstIn[uCnt].type = INPUT_KEYBOARD;
        pstIn[uCnt].ki.wVk = VK_RETURN;
        pstIn[uCnt++].ki.dwFlags = KEYEVENTF_KEYUP;
        pstIn[uCnt].type = INPUT_KEYBOARD;
        pstIn[uCnt].ki.wVk = VK_SHIFT;
        pstIn[uCnt++].ki.dwFlags = KEYEVENTF_KEYUP;
      }
      else
      {
        pstIn[uCnt].type = INPUT_KEYBOARD;
        pstIn[uCnt].ki.wScan = (WORD)wc;
        pstIn[uCnt++].ki.dwFlags = KEYEVENTF_UNICODE;
        pstIn[uCnt].type = INPUT_KEYBOARD;
        pstIn[uCnt].ki.wScan = (WORD)wc;
        pstIn[uCnt++].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
      }
    }
    if (uCnt > 0u)
    {
      bOk = (SendInput(uCnt, pstIn, (int)sizeof(INPUT)) == uCnt) ? 1 : 0;
    }
  }
  free(pstIn);
  free(pwBuf);
  return bOk;
}

int yw_win_clipboard_set_utf8(dm_in HWND hwndOwner, dm_in const char *pcUtf8)
{
  int iW = 0;
  HGLOBAL hMem = NULL;
  wchar_t *pwDst = NULL;

  if ((NULL == pcUtf8) || ('\0' == pcUtf8[0]))
  {
    return 0;
  }
  iW = MultiByteToWideChar(CP_UTF8, 0u, pcUtf8, -1, NULL, 0);
  if (iW <= 0)
  {
    return 0;
  }
  if (!OpenClipboard(hwndOwner))
  {
    return 0;
  }
  (void)EmptyClipboard();
  hMem = GlobalAlloc(GMEM_MOVEABLE, (size_t)iW * sizeof(wchar_t));
  if (NULL == hMem)
  {
    (void)CloseClipboard();
    return 0;
  }
  pwDst = (wchar_t *)GlobalLock(hMem);
  if (NULL == pwDst)
  {
    (void)GlobalFree(hMem);
    (void)CloseClipboard();
    return 0;
  }
  (void)MultiByteToWideChar(CP_UTF8, 0u, pcUtf8, -1, pwDst, iW);
  (void)GlobalUnlock(hMem);
  if (NULL == SetClipboardData(CF_UNICODETEXT, hMem))
  {
    (void)GlobalFree(hMem);
    (void)CloseClipboard();
    return 0;
  }
  (void)CloseClipboard();
  return 1;
}

yw_vc_deliver_res_et yw_win_voice_coord_deliver(dm_io yw_win_voice_coord_t *pstCoord,
                                                dm_in const yw_shell_p1_voice_ev_st *pstEv)
{
  yw_vc_focus_kind_et eFocus = YW_VC_FOCUS_NONE;

  if ((NULL == pstCoord) || (NULL == pstEv) || ('\0' == pstEv->acFinalText[0]))
  {
    return YW_VC_DELIVER_NONE;
  }
  /* 通道 A：服务端权威获焦 TSF 独占上屏，Tray 绝不 SendInput 且绝不覆盖剪贴板 */
  if (0u != pstEv->u64FocusedSessionID)
  {
    return YW_VC_DELIVER_TSF;
  }
  if (0 == yw_win_voice_arb_should_tray_fallback(&pstCoord->stArb, pstEv))
  {
    return YW_VC_DELIVER_NONE;
  }
  eFocus = yw__vc_probe_focus(pstCoord);
  if (YW_VC_FOCUS_PASSWORD == eFocus)
  {
    return YW_VC_DELIVER_NONE;
  }
  /* 通道 B：非 TSF 可编辑控件且无 UIPI 阻挡 -> SendInput Unicode */
  if ((YW_VC_FOCUS_EDITABLE == eFocus) && (0 != yw__vc_send_unicode_utf8(pstEv->acFinalText)))
  {
    return YW_VC_DELIVER_SENDINPUT;
  }
  /* 通道 C：无焦点/桌面/UIPI 提权窗 -> 自动复制剪贴板 */
  if (0 != yw_win_clipboard_set_utf8(pstCoord->hwndHost, pstEv->acFinalText))
  {
    return YW_VC_DELIVER_COPIED;
  }
  return YW_VC_DELIVER_NONE;
}

void yw_win_send_vkey(dm_in WORD wVk, dm_in int bWithCtrl)
{
  INPUT astIn[4];
  UINT uN = 0u;
  WORD wScanKey = (WORD)MapVirtualKeyW((UINT)wVk, MAPVK_VK_TO_VSC);
  WORD wScanCtrl = 0u;

  memset(astIn, 0, sizeof(astIn));
  if (0 != bWithCtrl)
  {
    wScanCtrl = (WORD)MapVirtualKeyW((UINT)VK_LCONTROL, MAPVK_VK_TO_VSC);
    astIn[uN].type = INPUT_KEYBOARD;
    astIn[uN].ki.wVk = VK_LCONTROL;
    astIn[uN++].ki.wScan = wScanCtrl;
  }
  astIn[uN].type = INPUT_KEYBOARD;
  astIn[uN].ki.wVk = wVk;
  astIn[uN++].ki.wScan = wScanKey;
  astIn[uN].type = INPUT_KEYBOARD;
  astIn[uN].ki.wVk = wVk;
  astIn[uN].ki.wScan = wScanKey;
  astIn[uN++].ki.dwFlags = KEYEVENTF_KEYUP;
  if (0 != bWithCtrl)
  {
    astIn[uN].type = INPUT_KEYBOARD;
    astIn[uN].ki.wVk = VK_LCONTROL;
    astIn[uN].ki.wScan = wScanCtrl;
    astIn[uN++].ki.dwFlags = KEYEVENTF_KEYUP;
  }
  (void)SendInput(uN, astIn, (int)sizeof(INPUT));
  return;
}
#endif
