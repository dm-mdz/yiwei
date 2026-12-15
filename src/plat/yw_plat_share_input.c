/**
 ******************************************************************************
 * @file    yw_plat_share_input.c
 * @brief   Win32 与 Linux 跨屏键鼠权限、多屏几何与注入适配骨架（零 macOS 依赖）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.plat.share_in"
#include "yw_plat_share_input.h"
#include <dm.h>
#include <dm/mem.h>
#if defined(_WIN32) || defined(__linux__)
int32 yw_plat_share_win_abs_coord(dm_in int32 i32Pos, dm_in int32 i32Origin, dm_in int32 i32Size)
{
  int64 iRel = 0;
  int64 iMax = 0;
  int64 iAbs = 0;
  if (i32Size <= 1)
  {
    return 0;
  }
  iMax = (int64)i32Size - 1LL;
  iRel = (int64)i32Pos - (int64)i32Origin;
  if (iRel <= 0LL)
  {
    return 0;
  }
  if (iRel >= iMax)
  {
    return 65535;
  }
  iAbs = ((iRel * 65536LL) + 32768LL) / (int64)i32Size;
  if (iAbs < 0LL)
  {
    return 0;
  }
  if (iAbs > 65535LL)
  {
    return 65535;
  }
  return (int32)iAbs;
}

bool_t yw_plat_share_key_is_extended(dm_in uint32 u32Vk)
{
  switch (u32Vk)
  {
  case 0x03u: /* VK_CANCEL */
  case 0x21u: /* VK_PRIOR */
  case 0x22u: /* VK_NEXT */
  case 0x23u: /* VK_END */
  case 0x24u: /* VK_HOME */
  case 0x25u: /* VK_LEFT */
  case 0x26u: /* VK_UP */
  case 0x27u: /* VK_RIGHT */
  case 0x28u: /* VK_DOWN */
  case 0x2Cu: /* VK_SNAPSHOT */
  case 0x2Du: /* VK_INSERT */
  case 0x2Eu: /* VK_DELETE */
  case 0x5Bu: /* VK_LWIN */
  case 0x5Cu: /* VK_RWIN */
  case 0x5Du: /* VK_APPS */
  case 0x6Fu: /* VK_DIVIDE */
  case 0x90u: /* VK_NUMLOCK */
  case 0xA3u: /* VK_RCONTROL */
  case 0xA5u: /* VK_RMENU */
    return DM_TRUE;
  default:
    return DM_FALSE;
  }
}

static bool_t yw__share_vk_is_mod(uint32 u32Vk)
{
  switch (u32Vk)
  {
  case 0x10u:
  case 0x11u:
  case 0x12u:
  case 0x5Bu:
  case 0x5Cu:
  case 0xA0u:
  case 0xA1u:
  case 0xA2u:
  case 0xA3u:
  case 0xA4u:
  case 0xA5u:
    return DM_TRUE;
  default:
    return DM_FALSE;
  }
}

uint32 yw_plat_share_order_release_keys(dm_in const uint32 *pu32In, dm_in uint32 u32Cnt,
                                        dm_out uint32 *pu32Out, dm_in uint32 u32Cap)
{
  uint32 uOut = 0u;
  uint32 uI = 0u;
  if ((NULL == pu32In) || (NULL == pu32Out) || (0u == u32Cnt) || (0u == u32Cap))
  {
    return 0u;
  }
  for (uI = 0u; (uI < u32Cnt) && (uOut < u32Cap); uI++)
  {
    if (DM_FALSE == yw__share_vk_is_mod(pu32In[uI]))
    {
      pu32Out[uOut++] = pu32In[uI];
    }
  }
  for (uI = 0u; (uI < u32Cnt) && (uOut < u32Cap); uI++)
  {
    if (DM_TRUE == yw__share_vk_is_mod(pu32In[uI]))
    {
      pu32Out[uOut++] = pu32In[uI];
    }
  }
  return uOut;
}

void yw_plat_share_input_release_mods(void)
{
}
#endif

#if defined(_WIN32)
#include <windows.h>
#include <stdlib.h>
#include <string.h>

#define YW__WIN_INJ_MAGIC ((ULONG_PTR)0x59575348u)

static LONG volatile g_lWinCursorHidden = 0;
static LONG volatile g_lWinCursorGuards = 0;
static LPTOP_LEVEL_EXCEPTION_FILTER volatile g_pfWinPrevExcFilter = NULL;

typedef BOOL(WINAPI *yw_set_proc_dpi_fn)(HANDLE);
typedef HANDLE(WINAPI *yw_set_th_dpi_fn)(HANDLE);

static INIT_ONCE g_stWinDpiOnce = INIT_ONCE_STATIC_INIT;
static yw_set_th_dpi_fn g_pfWinSetThDpi = NULL;

static BOOL CALLBACK yw__win_dpi_init_cb(PINIT_ONCE pstOnce, PVOID pvParam, PVOID *ppvCtx)
{
  HMODULE hU32 = GetModuleHandleW(L"user32.dll");
  (void)pstOnce;
  (void)pvParam;
  (void)ppvCtx;
  if (NULL != hU32)
  {
    yw_set_proc_dpi_fn pfProc = NULL;
    FARPROC pProcSym = GetProcAddress(hU32, "SetProcessDpiAwarenessContext");
    FARPROC pThSym = GetProcAddress(hU32, "SetThreadDpiAwarenessContext");
    memcpy(&pfProc, &pProcSym, sizeof(pfProc));
    memcpy(&g_pfWinSetThDpi, &pThSym, sizeof(g_pfWinSetThDpi));
    if (NULL != pfProc)
    {
      (void)pfProc((HANDLE)(intptr_t)-4);
    }
  }
  return TRUE;
}

static void yw__win_ensure_proc_dpi_once(void)
{
  (void)InitOnceExecuteOnce(&g_stWinDpiOnce, yw__win_dpi_init_cb, NULL, NULL);
}

static HANDLE yw__win_enter_pmv2(void)
{
  yw__win_ensure_proc_dpi_once();
  if (NULL != g_pfWinSetThDpi)
  {
    return g_pfWinSetThDpi((HANDLE)(intptr_t)-4);
  }
  return NULL;
}

static void yw__win_leave_pmv2(HANDLE hPrev)
{
  if ((NULL != hPrev) && (NULL != g_pfWinSetThDpi))
  {
    (void)g_pfWinSetThDpi(hPrev);
  }
}

static void yw__win_cursor_restore_now(void)
{
  if (1 == InterlockedCompareExchange(&g_lWinCursorHidden, 0, 1))
  {
    (void)SystemParametersInfoW(SPI_SETCURSORS, 0u, NULL, 0u);
  }
}

static void yw__win_cursor_atexit(void)
{
  yw__win_cursor_restore_now();
}

static BOOL WINAPI yw__win_cursor_ctrl_handler(DWORD dwCtrlType)
{
  (void)dwCtrlType;
  yw__win_cursor_restore_now();
  return FALSE;
}

static LONG WINAPI yw__win_cursor_exc_filter(struct _EXCEPTION_POINTERS *pstInfo)
{
  LPTOP_LEVEL_EXCEPTION_FILTER pfPrev = g_pfWinPrevExcFilter;
  yw__win_cursor_restore_now();
  if (NULL != pfPrev)
  {
    return pfPrev(pstInfo);
  }
  return EXCEPTION_CONTINUE_SEARCH;
}

static void yw__win_cursor_register_guards_once(void)
{
  if (0 == InterlockedCompareExchange(&g_lWinCursorGuards, 1, 0))
  {
    LPTOP_LEVEL_EXCEPTION_FILTER pfPrev = NULL;
    (void)atexit(yw__win_cursor_atexit);
    (void)SetConsoleCtrlHandler(yw__win_cursor_ctrl_handler, TRUE);
    pfPrev = SetUnhandledExceptionFilter(yw__win_cursor_exc_filter);
    if (yw__win_cursor_exc_filter != pfPrev)
    {
      g_pfWinPrevExcFilter = pfPrev;
      MemoryBarrier();
    }
  }
}

static bool_t yw__win_hide_system_cursors(void)
{
  static const DWORD s_adwOcr[] = {32512u, 32513u, 32514u, 32515u, 32516u, 32642u, 32643u,
                                   32644u, 32645u, 32646u, 32648u, 32649u, 32650u, 32651u};
  uint8 au8And[2048];
  uint8 au8Xor[2048];
  HINSTANCE hInst = GetModuleHandleW(NULL);
  int iW = GetSystemMetrics(SM_CXCURSOR);
  int iH = GetSystemMetrics(SM_CYCURSOR);
  uint32 uI = 0u;
  bool_t bAny = DM_FALSE;

  if ((iW <= 0) || (iW > 128) || (0 != (iW & 15)))
  {
    iW = 32;
  }
  if ((iH <= 0) || (iH > 128))
  {
    iH = 32;
  }
  memset(au8And, 0xFF, sizeof(au8And));
  memset(au8Xor, 0x00, sizeof(au8Xor));
  for (uI = 0u; uI < (uint32)(sizeof(s_adwOcr) / sizeof(s_adwOcr[0])); uI++)
  {
    HCURSOR hCur = CreateCursor(hInst, 0, 0, iW, iH, au8And, au8Xor);
    if (NULL != hCur)
    {
      if (SetSystemCursor(hCur, s_adwOcr[uI]))
      {
        bAny = DM_TRUE;
      }
      else
      {
        (void)DestroyCursor(hCur);
      }
    }
  }
  return bAny;
}

void yw_plat_share_input_set_cursor_hidden(dm_in bool_t bHidden)
{
  if (DM_TRUE == bHidden)
  {
    if (0 == InterlockedCompareExchange(&g_lWinCursorHidden, 1, 0))
    {
      yw__win_cursor_register_guards_once();
      if (DM_FALSE == yw__win_hide_system_cursors())
      {
        (void)InterlockedExchange(&g_lWinCursorHidden, 0);
      }
    }
    return;
  }
  yw__win_cursor_restore_now();
}

bool_t yw_plat_share_input_cursor_hidden(void)
{
  return (0 != InterlockedCompareExchange(&g_lWinCursorHidden, 0, 0)) ? DM_TRUE : DM_FALSE;
}

struct yw_share_input
{
  yw_share_in_cb pfCb;
  void *pvUser;
  dm_thread_t tTh;
  dm_mutex_t stLk;
  dm_cond_t stCv;
  DWORD dwTid;
  HHOOK hMouse;
  HHOOK hKbd;
  uint32 u32HookModBits;
  bool_t bLastSwallow;
  bool_t bRemoteCaps;
  bool_t bCapsKeyDown;
  bool_t bRun;
  bool_t bReady;
  bool_t bStop;
};

static yw_share_input_t *g_pstWinInput = NULL;

typedef struct yw__wmon
{
  yw_share_rect_st *pO;
  uint32 uM;
  uint32 uC;
} yw__wmon_st;

static uint32 yw__win_async_mod_bits(void)
{
  uint32 uB = 0u;
  uB |= (0 != (GetAsyncKeyState(VK_LCONTROL) & 0x8000)) ? 0x01u : 0u;
  uB |= (0 != (GetAsyncKeyState(VK_RCONTROL) & 0x8000)) ? 0x02u : 0u;
  uB |= (0 != (GetAsyncKeyState(VK_LSHIFT) & 0x8000)) ? 0x04u : 0u;
  uB |= (0 != (GetAsyncKeyState(VK_RSHIFT) & 0x8000)) ? 0x08u : 0u;
  uB |= (0 != (GetAsyncKeyState(VK_LMENU) & 0x8000)) ? 0x10u : 0u;
  uB |= (0 != (GetAsyncKeyState(VK_RMENU) & 0x8000)) ? 0x20u : 0u;
  uB |= (0 != (GetAsyncKeyState(VK_LWIN) & 0x8000)) ? 0x40u : 0u;
  uB |= (0 != (GetAsyncKeyState(VK_RWIN) & 0x8000)) ? 0x80u : 0u;
  return uB;
}

static void yw__win_update_mod_bits(yw_share_input_t *pI, uint32 uVk, bool_t bUp)
{
  uint32 uBit = 0u;
  if (NULL == pI)
  {
    return;
  }
  switch (uVk)
  {
  case VK_LCONTROL:
    uBit = 0x01u;
    break;
  case VK_RCONTROL:
    uBit = 0x02u;
    break;
  case VK_CONTROL:
    uBit = bUp ? 0x03u : 0x01u;
    break;
  case VK_LSHIFT:
    uBit = 0x04u;
    break;
  case VK_RSHIFT:
    uBit = 0x08u;
    break;
  case VK_SHIFT:
    uBit = bUp ? 0x0Cu : 0x04u;
    break;
  case VK_LMENU:
    uBit = 0x10u;
    break;
  case VK_RMENU:
    uBit = 0x20u;
    break;
  case VK_MENU:
    uBit = bUp ? 0x30u : 0x10u;
    break;
  case VK_LWIN:
    uBit = 0x40u;
    break;
  case VK_RWIN:
    uBit = 0x80u;
    break;
  default:
    return;
  }
  if (DM_TRUE == bUp)
  {
    pI->u32HookModBits &= ~uBit;
  }
  else
  {
    pI->u32HookModBits |= uBit;
  }
}

static uint32 yw__win_mods_now(yw_share_input_t *pI)
{
  uint32 uB = (NULL != pI) ? pI->u32HookModBits : yw__win_async_mod_bits();
  bool_t bCaps = (NULL != pI) ? pI->bRemoteCaps
                              : ((0 != (GetKeyState(VK_CAPITAL) & 1)) ? DM_TRUE : DM_FALSE);
  uint32 uM = 0u;
  uM |= (0u != (uB & 0x03u)) ? YW_SHARE_MOD_CTRL : 0u;
  uM |= (0u != (uB & 0x0Cu)) ? YW_SHARE_MOD_SHIFT : 0u;
  uM |= (0u != (uB & 0x30u)) ? YW_SHARE_MOD_ALT : 0u;
  uM |= (0u != (uB & 0xC0u)) ? YW_SHARE_MOD_META : 0u;
  uM |= (DM_TRUE == bCaps) ? YW_SHARE_MOD_CAPS : 0u;
  return uM;
}

static LRESULT CALLBACK yw__win_mouse_proc(int iCode, WPARAM wParam, LPARAM lParam)
{
  yw_share_input_t *pI = g_pstWinInput;
  const MSLLHOOKSTRUCT *pMs = (const MSLLHOOKSTRUCT *)lParam;
  yw_share_in_ev_st stE;
  POINT stCur;
  bool_t bOsCaps = DM_FALSE;

  if ((iCode < 0) || (NULL == pI) || (NULL == pI->pfCb) || (NULL == pMs) ||
      (YW__WIN_INJ_MAGIC == pMs->dwExtraInfo))
  {
    return CallNextHookEx(NULL, iCode, wParam, lParam);
  }
  memset(&stE, 0, sizeof(stE));
  bOsCaps = (0 != (GetKeyState(VK_CAPITAL) & 1)) ? DM_TRUE : DM_FALSE;
  if (DM_FALSE == pI->bLastSwallow)
  {
    pI->u32HookModBits = yw__win_async_mod_bits();
    yw_plat_share_caps_step(&pI->bRemoteCaps, &pI->bCapsKeyDown, DM_FALSE, bOsCaps, 0u, DM_FALSE);
  }
  stE.u64MonoMs = dm_hrtime() / 1000000ULL;
  stE.u32Mods = yw__win_mods_now(pI);
  stE.i32X = (int32)pMs->pt.x;
  stE.i32Y = (int32)pMs->pt.y;
  if (WM_MOUSEMOVE == wParam)
  {
    stE.u8Kind = (uint8)YW_SHARE_IN_MOVE;
    if (GetCursorPos(&stCur))
    {
      stE.i32Dx = (int32)(pMs->pt.x - stCur.x);
      stE.i32Dy = (int32)(pMs->pt.y - stCur.y);
    }
  }
  else if ((WM_LBUTTONDOWN == wParam) || (WM_LBUTTONUP == wParam) || (WM_RBUTTONDOWN == wParam) ||
           (WM_RBUTTONUP == wParam) || (WM_MBUTTONDOWN == wParam) || (WM_MBUTTONUP == wParam))
  {
    stE.u8Kind = (uint8)YW_SHARE_IN_BTN;
    stE.u16Btn = ((WM_RBUTTONDOWN == wParam) || (WM_RBUTTONUP == wParam))
                     ? (uint16)YW_SHARE_BTN_RIGHT
                     : (((WM_MBUTTONDOWN == wParam) || (WM_MBUTTONUP == wParam))
                            ? (uint16)YW_SHARE_BTN_MIDDLE
                            : (uint16)YW_SHARE_BTN_LEFT);
    stE.u8Up = ((WM_LBUTTONUP == wParam) || (WM_RBUTTONUP == wParam) || (WM_MBUTTONUP == wParam))
                   ? 1u
                   : 0u;
  }
  else if ((WM_XBUTTONDOWN == wParam) || (WM_XBUTTONUP == wParam))
  {
    WORD uXbtn = HIWORD(pMs->mouseData);
    if (XBUTTON1 == uXbtn)
    {
      stE.u16Btn = (uint16)YW_SHARE_BTN_X1;
    }
    else if (XBUTTON2 == uXbtn)
    {
      stE.u16Btn = (uint16)YW_SHARE_BTN_X2;
    }
    else
    {
      stE.u16Btn = (uint16)YW_SHARE_BTN_MAX;
    }
    stE.u8Kind = (uint8)YW_SHARE_IN_BTN;
    stE.u8Up = (WM_XBUTTONUP == wParam) ? 1u : 0u;
  }
  else if ((WM_MOUSEWHEEL == wParam) || (WM_MOUSEHWHEEL == wParam))
  {
    int32 iDelta = (int32)GET_WHEEL_DELTA_WPARAM(pMs->mouseData);
    stE.u8Kind = (uint8)YW_SHARE_IN_WHEEL;
    stE.i32X = (WM_MOUSEHWHEEL == wParam) ? iDelta : 0;
    stE.i32Y = (WM_MOUSEWHEEL == wParam) ? iDelta : 0;
  }
  else
  {
    return CallNextHookEx(NULL, iCode, wParam, lParam);
  }
  if (DM_TRUE == pI->pfCb(&stE, pI->pvUser))
  {
    pI->bLastSwallow = DM_TRUE;
    return 1;
  }
  pI->bLastSwallow = DM_FALSE;
  yw_plat_share_caps_step(&pI->bRemoteCaps, &pI->bCapsKeyDown, DM_FALSE, bOsCaps, 0u, DM_FALSE);
  return CallNextHookEx(NULL, iCode, wParam, lParam);
}

static LRESULT CALLBACK yw__win_kbd_proc(int iCode, WPARAM wParam, LPARAM lParam)
{
  yw_share_input_t *pI = g_pstWinInput;
  const KBDLLHOOKSTRUCT *pKb = (const KBDLLHOOKSTRUCT *)lParam;
  yw_share_in_ev_st stE;
  bool_t bWasSwallow = DM_FALSE;
  bool_t bOsCaps = DM_FALSE;
  bool_t bUp = DM_FALSE;

  if ((iCode < 0) || (NULL == pI) || (NULL == pI->pfCb) || (NULL == pKb) ||
      (YW__WIN_INJ_MAGIC == pKb->dwExtraInfo))
  {
    return CallNextHookEx(NULL, iCode, wParam, lParam);
  }
  if ((WM_KEYDOWN != wParam) && (WM_SYSKEYDOWN != wParam) && (WM_KEYUP != wParam) &&
      (WM_SYSKEYUP != wParam))
  {
    return CallNextHookEx(NULL, iCode, wParam, lParam);
  }
  memset(&stE, 0, sizeof(stE));
  bWasSwallow = pI->bLastSwallow;
  bOsCaps = (0 != (GetKeyState(VK_CAPITAL) & 1)) ? DM_TRUE : DM_FALSE;
  bUp = ((WM_KEYUP == wParam) || (WM_SYSKEYUP == wParam)) ? DM_TRUE : DM_FALSE;
  if (DM_FALSE == bWasSwallow)
  {
    pI->u32HookModBits = yw__win_async_mod_bits();
  }
  stE.u8Kind = (uint8)YW_SHARE_IN_KEY;
  stE.u8Up = (DM_TRUE == bUp) ? 1u : 0u;
  stE.u32Key = (uint32)pKb->vkCode;
  yw__win_update_mod_bits(pI, stE.u32Key, bUp);
  yw_plat_share_caps_step(&pI->bRemoteCaps, &pI->bCapsKeyDown, bWasSwallow, bOsCaps, stE.u32Key,
                          bUp);
  stE.u32Mods = yw__win_mods_now(pI);
  stE.u64MonoMs = dm_hrtime() / 1000000ULL;
  if (DM_TRUE == pI->pfCb(&stE, pI->pvUser))
  {
    if (DM_FALSE == bWasSwallow)
    {
      yw_plat_share_caps_step(&pI->bRemoteCaps, &pI->bCapsKeyDown, DM_TRUE, bOsCaps, stE.u32Key,
                              bUp);
    }
    pI->bLastSwallow = DM_TRUE;
    return 1;
  }
  pI->bLastSwallow = DM_FALSE;
  yw_plat_share_caps_step(&pI->bRemoteCaps, &pI->bCapsKeyDown, DM_FALSE, bOsCaps, 0u, DM_FALSE);
  return CallNextHookEx(NULL, iCode, wParam, lParam);
}

static void yw__win_hook_th(void *pvArg)
{
  yw_share_input_t *pI = (yw_share_input_t *)pvArg;
  MSG stMsg;
  bool_t bGo = DM_FALSE;

  (void)yw__win_enter_pmv2();
  (void)PeekMessageW(&stMsg, NULL, WM_USER, WM_USER, PM_NOREMOVE);
  dm_mutex_lock(&pI->stLk);
  pI->dwTid = GetCurrentThreadId();
  if (DM_FALSE == pI->bStop)
  {
    g_pstWinInput = pI;
    pI->u32HookModBits = yw__win_async_mod_bits();
    pI->bRemoteCaps = (0 != (GetKeyState(VK_CAPITAL) & 1)) ? DM_TRUE : DM_FALSE;
    pI->bCapsKeyDown = DM_FALSE;
    pI->hMouse = SetWindowsHookExW(WH_MOUSE_LL, yw__win_mouse_proc, NULL, 0u);
    pI->hKbd = SetWindowsHookExW(WH_KEYBOARD_LL, yw__win_kbd_proc, NULL, 0u);
    bGo = ((NULL != pI->hMouse) && (NULL != pI->hKbd)) ? DM_TRUE : DM_FALSE;
  }
  pI->bReady = DM_TRUE;
  dm_cond_signal(&pI->stCv);
  dm_mutex_unlock(&pI->stLk);

  while ((DM_TRUE == bGo) && (GetMessageW(&stMsg, NULL, 0u, 0u) > 0))
  {
    (void)TranslateMessage(&stMsg);
    (void)DispatchMessageW(&stMsg);
  }
  if (NULL != pI->hKbd)
  {
    (void)UnhookWindowsHookEx(pI->hKbd);
    pI->hKbd = NULL;
  }
  if (NULL != pI->hMouse)
  {
    (void)UnhookWindowsHookEx(pI->hMouse);
    pI->hMouse = NULL;
  }
  if (g_pstWinInput == pI)
  {
    g_pstWinInput = NULL;
  }
}

static BOOL CALLBACK yw__wmon_cb(HMONITOR hM, HDC hD, LPRECT pR, LPARAM lP)
{
  yw__wmon_st *pC = (yw__wmon_st *)lP;
  (void)hM;
  (void)hD;
  if ((NULL != pC) && (NULL != pR) && (pC->uC < pC->uM))
  {
    pC->pO[pC->uC++] =
        (yw_share_rect_st){(int32)pR->left, (int32)pR->top, (int32)(pR->right - pR->left),
                           (int32)(pR->bottom - pR->top)};
  }
  return TRUE;
}
uint8 yw_plat_share_os_id(void)
{
  return 2u;
}
bool_t yw_plat_share_input_trusted(void)
{
  HDESK hD = OpenInputDesktop(0u, FALSE, DESKTOP_READOBJECTS);
  if (NULL != hD)
  {
    (void)CloseDesktop(hD);
  }
  return (NULL != hD) ? DM_TRUE : DM_FALSE;
}
bool_t yw_plat_share_input_secure_input(void)
{
  return (DM_TRUE == yw_plat_share_input_trusted()) ? DM_FALSE : DM_TRUE;
}
int yw_plat_share_input_displays(dm_out yw_share_rect_st *pO, dm_in uint32 uM, dm_out uint32 *pC)
{
  yw__wmon_st stC = {pO, (uM > YW_SHARE_DISPLAY_MAX) ? YW_SHARE_DISPLAY_MAX : uM, 0u};
  HANDLE hPrevDpi = NULL;
  if ((NULL == pO) || (NULL == pC) || (0u == uM))
  {
    return DM_INVALID;
  }
  hPrevDpi = yw__win_enter_pmv2();
  (void)EnumDisplayMonitors(NULL, NULL, yw__wmon_cb, (LPARAM)&stC);
  yw__win_leave_pmv2(hPrevDpi);
  *pC = stC.uC;
  return (stC.uC > 0u) ? DM_SUCCESS : DM_IO;
}
int yw_plat_share_input_start(dm_in yw_share_in_cb pCb, dm_io void *pU,
                              dm_out yw_share_input_t **pO)
{
  yw_share_input_t *pI = ((NULL != pCb) && (NULL != pO))
                             ? (yw_share_input_t *)dm_calloc_tag(1u, sizeof(*pI), YW_MEM_TAG_SHARE)
                             : NULL;
  if (NULL == pI)
  {
    return ((NULL == pCb) || (NULL == pO)) ? DM_INVALID : DM_ALLOC;
  }
  *pO = NULL;
  if (0 != dm_mutex_init(&pI->stLk))
  {
    dm_free_tag(pI);
    return DM_ALLOC;
  }
  if (0 != dm_cond_init(&pI->stCv))
  {
    dm_mutex_destroy(&pI->stLk);
    dm_free_tag(pI);
    return DM_ALLOC;
  }
  pI->pfCb = pCb;
  pI->pvUser = pU;
  if (0 != dm_thread_create(&pI->tTh, yw__win_hook_th, pI))
  {
    dm_cond_destroy(&pI->stCv);
    dm_mutex_destroy(&pI->stLk);
    dm_free_tag(pI);
    return DM_PERM;
  }
  pI->bRun = DM_TRUE;
  *pO = pI;
  return DM_SUCCESS;
}
void yw_plat_share_input_stop(dm_io yw_share_input_t *pI)
{
  if (NULL == pI)
  {
    return;
  }
  dm_mutex_lock(&pI->stLk);
  pI->bStop = DM_TRUE;
  while ((DM_TRUE == pI->bRun) && (DM_FALSE == pI->bReady))
  {
    dm_cond_wait(&pI->stCv, &pI->stLk);
  }
  if (0u != pI->dwTid)
  {
    (void)PostThreadMessageW(pI->dwTid, WM_QUIT, 0u, 0);
  }
  dm_mutex_unlock(&pI->stLk);
  if (DM_TRUE == pI->bRun)
  {
    (void)dm_thread_join(&pI->tTh);
  }
  dm_cond_destroy(&pI->stCv);
  dm_mutex_destroy(&pI->stLk);
  yw_plat_share_input_set_cursor_hidden(DM_FALSE);
  dm_free_tag(pI);
}
int yw_plat_share_input_inject(dm_in const yw_share_in_ev_st *pE)
{
  INPUT stIn;
  if (NULL == pE)
  {
    return DM_INVALID;
  }
  memset(&stIn, 0, sizeof(stIn));
  if (YW_SHARE_IN_MOVE == pE->u8Kind)
  {
    HANDLE hPrevDpi = yw__win_enter_pmv2();
    int32 iVx = (int32)GetSystemMetrics(SM_XVIRTUALSCREEN);
    int32 iVy = (int32)GetSystemMetrics(SM_YVIRTUALSCREEN);
    int32 iVw = (int32)GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int32 iVh = (int32)GetSystemMetrics(SM_CYVIRTUALSCREEN);
    int iRc = DM_IO;
    if ((iVw <= 0) || (iVh <= 0))
    {
      iRc = SetCursorPos((int)pE->i32X, (int)pE->i32Y) ? DM_SUCCESS : DM_IO;
      yw__win_leave_pmv2(hPrevDpi);
      return iRc;
    }
    stIn.type = INPUT_MOUSE;
    stIn.mi.dwExtraInfo = YW__WIN_INJ_MAGIC;
    stIn.mi.dx = (LONG)yw_plat_share_win_abs_coord(pE->i32X, iVx, iVw);
    stIn.mi.dy = (LONG)yw_plat_share_win_abs_coord(pE->i32Y, iVy, iVh);
    stIn.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    iRc = (1u == SendInput(1u, &stIn, (int)sizeof(stIn))) ? DM_SUCCESS : DM_IO;
    yw__win_leave_pmv2(hPrevDpi);
    return iRc;
  }
  if (YW_SHARE_IN_BTN == pE->u8Kind)
  {
    stIn.type = INPUT_MOUSE;
    stIn.mi.dwExtraInfo = YW__WIN_INJ_MAGIC;
    if (YW_SHARE_BTN_LEFT == pE->u16Btn)
    {
      stIn.mi.dwFlags = (0u != pE->u8Up) ? MOUSEEVENTF_LEFTUP : MOUSEEVENTF_LEFTDOWN;
    }
    else if (YW_SHARE_BTN_RIGHT == pE->u16Btn)
    {
      stIn.mi.dwFlags = (0u != pE->u8Up) ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_RIGHTDOWN;
    }
    else if (YW_SHARE_BTN_MIDDLE == pE->u16Btn)
    {
      stIn.mi.dwFlags = (0u != pE->u8Up) ? MOUSEEVENTF_MIDDLEUP : MOUSEEVENTF_MIDDLEDOWN;
    }
    else if (YW_SHARE_BTN_X1 == pE->u16Btn)
    {
      stIn.mi.dwFlags = (0u != pE->u8Up) ? MOUSEEVENTF_XUP : MOUSEEVENTF_XDOWN;
      stIn.mi.mouseData = XBUTTON1;
    }
    else if (YW_SHARE_BTN_X2 == pE->u16Btn)
    {
      stIn.mi.dwFlags = (0u != pE->u8Up) ? MOUSEEVENTF_XUP : MOUSEEVENTF_XDOWN;
      stIn.mi.mouseData = XBUTTON2;
    }
    else
    {
      return DM_INVALID;
    }
  }
  else if (YW_SHARE_IN_WHEEL == pE->u8Kind)
  {
    INPUT astIn[2];
    UINT uCnt = 0u;
    memset(astIn, 0, sizeof(astIn));
    if (0 != pE->i32Y)
    {
      astIn[uCnt].type = INPUT_MOUSE;
      astIn[uCnt].mi.dwExtraInfo = YW__WIN_INJ_MAGIC;
      astIn[uCnt].mi.dwFlags = MOUSEEVENTF_WHEEL;
      astIn[uCnt].mi.mouseData = (DWORD)yw_plat_share_wheel_clamp_win(pE->i32Y);
      uCnt++;
    }
    if (0 != pE->i32X)
    {
      astIn[uCnt].type = INPUT_MOUSE;
      astIn[uCnt].mi.dwExtraInfo = YW__WIN_INJ_MAGIC;
      astIn[uCnt].mi.dwFlags = MOUSEEVENTF_HWHEEL;
      astIn[uCnt].mi.mouseData = (DWORD)yw_plat_share_wheel_clamp_win(pE->i32X);
      uCnt++;
    }
    if (0u == uCnt)
    {
      return DM_SUCCESS;
    }
    return (uCnt == SendInput(uCnt, astIn, (int)sizeof(astIn[0]))) ? DM_SUCCESS : DM_IO;
  }
  else if (YW_SHARE_IN_KEY == pE->u8Kind)
  {
    DWORD dwFlags = (0u != pE->u8Up) ? KEYEVENTF_KEYUP : 0u;
    if ((0u == pE->u32Key) || (YW_SHARE_KEY_UNKNOWN == pE->u32Key))
    {
      return DM_INVALID;
    }
    if (DM_TRUE == yw_plat_share_key_is_extended(pE->u32Key))
    {
      dwFlags |= KEYEVENTF_EXTENDEDKEY;
    }
    stIn.type = INPUT_KEYBOARD;
    stIn.ki.dwExtraInfo = YW__WIN_INJ_MAGIC;
    stIn.ki.wVk = (WORD)pE->u32Key;
    stIn.ki.wScan = (WORD)yw_plat_share_key_scan_code(pE->u32Key);
    stIn.ki.dwFlags = dwFlags;
  }
  else
  {
    return DM_UNSUPPORTED;
  }
  return (1u == SendInput(1u, &stIn, (int)sizeof(stIn))) ? DM_SUCCESS : DM_IO;
}
uint16 yw_plat_share_key_scan_code(dm_in uint32 u32Vk)
{
  if ((0u == u32Vk) || (YW_SHARE_KEY_UNKNOWN == u32Vk))
  {
    return 0u;
  }
  return (uint16)MapVirtualKeyW((UINT)u32Vk, MAPVK_VK_TO_VSC);
}
int yw_plat_share_input_warp(dm_in int32 iX, dm_in int32 iY)
{
  HANDLE hPrevDpi = yw__win_enter_pmv2();
  POINT stCur;
  int32 iDx = 0;
  int32 iDy = 0;
  BOOL bSetOk = SetCursorPos((int)iX, (int)iY);
  if (bSetOk && GetCursorPos(&stCur))
  {
    iDx = (int32)stCur.x - iX;
    iDy = (int32)stCur.y - iY;
    if ((iDx >= -2) && (iDx <= 2) && (iDy >= -2) && (iDy <= 2))
    {
      yw__win_leave_pmv2(hPrevDpi);
      return DM_SUCCESS;
    }
  }
  {
    int32 iVx = (int32)GetSystemMetrics(SM_XVIRTUALSCREEN);
    int32 iVy = (int32)GetSystemMetrics(SM_YVIRTUALSCREEN);
    int32 iVw = (int32)GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int32 iVh = (int32)GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if ((iVw > 0) && (iVh > 0))
    {
      INPUT stIn;
      memset(&stIn, 0, sizeof(stIn));
      stIn.type = INPUT_MOUSE;
      stIn.mi.dwExtraInfo = YW__WIN_INJ_MAGIC;
      stIn.mi.dx = (LONG)yw_plat_share_win_abs_coord(iX, iVx, iVw);
      stIn.mi.dy = (LONG)yw_plat_share_win_abs_coord(iY, iVy, iVh);
      stIn.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
      if (1u == SendInput(1u, &stIn, (int)sizeof(stIn)))
      {
        yw__win_leave_pmv2(hPrevDpi);
        return DM_SUCCESS;
      }
    }
  }
  yw__win_leave_pmv2(hPrevDpi);
  return bSetOk ? DM_SUCCESS : DM_IO;
}
#elif defined(__linux__)
#include <stdlib.h>

uint8 yw_plat_share_os_id(void)
{
  return 3u;
}
bool_t yw_plat_share_input_trusted(void)
{
  const char *p = getenv("WAYLAND_DISPLAY");
  return ((NULL != p) && ('\0' != p[0])) ? DM_FALSE : DM_TRUE;
}
bool_t yw_plat_share_input_secure_input(void)
{
  return DM_FALSE;
}
int yw_plat_share_input_displays(dm_out yw_share_rect_st *pO, dm_in uint32 uM, dm_out uint32 *pC)
{
  if ((NULL == pO) || (NULL == pC) || (0u == uM))
  {
    return DM_INVALID;
  }
  if (DM_FALSE == yw_plat_share_input_trusted())
  {
    *pC = 0u;
    return DM_UNSUPPORTED;
  }
  pO[0] = (yw_share_rect_st){0, 0, 1920, 1080};
  *pC = 1u;
  return DM_SUCCESS;
}
int yw_plat_share_input_start(dm_in yw_share_in_cb pC, dm_io void *pU, dm_out yw_share_input_t **pO)
{
  (void)pC;
  (void)pU;
  if (NULL != pO)
  {
    *pO = NULL;
  }
  return DM_UNSUPPORTED;
}
void yw_plat_share_input_stop(dm_io yw_share_input_t *pI)
{
  (void)pI;
}
int yw_plat_share_input_inject(dm_in const yw_share_in_ev_st *pE)
{
  if (NULL == pE)
  {
    return DM_INVALID;
  }
  if (YW_SHARE_IN_BTN == pE->u8Kind)
  {
    if (pE->u16Btn >= YW_SHARE_BTN_MAX)
    {
      return DM_INVALID;
    }
  }
  else if (YW_SHARE_IN_KEY == pE->u8Kind)
  {
    if ((0u == pE->u32Key) || (YW_SHARE_KEY_UNKNOWN == pE->u32Key))
    {
      return DM_INVALID;
    }
  }
  else if (YW_SHARE_IN_WHEEL == pE->u8Kind)
  {
    if ((0 == pE->i32X) && (0 == pE->i32Y))
    {
      return DM_SUCCESS;
    }
  }
  return DM_UNSUPPORTED;
}
int yw_plat_share_input_warp(dm_in int32 iX, dm_in int32 iY)
{
  (void)iX;
  (void)iY;
  return DM_UNSUPPORTED;
}
void yw_plat_share_input_set_cursor_hidden(dm_in bool_t bHidden)
{
  (void)bHidden;
}
bool_t yw_plat_share_input_cursor_hidden(void)
{
  return DM_FALSE;
}
uint16 yw_plat_share_key_scan_code(dm_in uint32 u32Vk)
{
  (void)u32Vk;
  return 0u;
}
#else
typedef int yw__share_input_mac_stub_t;
#endif
