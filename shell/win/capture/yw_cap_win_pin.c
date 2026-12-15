/**
 ******************************************************************************
 * @file    yw_cap_win_pin.c
 * @brief   Windows 置顶贴图浮窗（1:1 芦苇金边 + 阴影 + KB135788 右键菜单 + 中心缩放）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_cap_win_internal.h"
#include "../yw_win_menu.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static void yw__cap_pin_destroy_one(dm_io yw_cap_pin_wnd_st *pPin, dm_in int bReleaseCore)
{
  yw_cap_win_plat_st *pP = pPin->pstPlat;
  uint32 i = 0u;
  uint16 u16Rem = 0u;
  for (i = 0u; (NULL != pP) && (i < YW_CAP_PIN_LIMIT); i++)
  {
    if (pP->apstPins[i] == pPin)
    {
      pP->apstPins[i] = NULL;
      break;
    }
  }
  if (NULL != pPin->hbm)
  {
    (void)DeleteObject(pPin->hbm);
    pPin->hbm = NULL;
  }
  if ((0 != bReleaseCore) && (NULL != pP) && (NULL != pP->pstCore))
  {
    (void)yw_cap_core_release_pin(pP->pstCore, &u16Rem);
  }
  free(pPin);
}

static void yw__cap_pin_flash(dm_io yw_cap_pin_wnd_st *pPin, dm_in const wchar_t *pwMsg)
{
  (void)lstrcpynW(pPin->awToast, pwMsg, 32);
  (void)SetTimer(pPin->hwnd, YW__CAP_PIN_TOAST_TIMER_ID, YW__CAP_TOAST_MS, NULL);
  (void)InvalidateRect(pPin->hwnd, NULL, FALSE);
}

static void yw__cap_pin_copy(dm_io yw_cap_pin_wnd_st *pPin)
{
  if (0 != yw_cap_copy_bgra_clipboard(pPin->hwnd, pPin->pu8Bits, pPin->i32SrcW, pPin->i32SrcH))
  {
    yw__cap_pin_flash(pPin, L"已复制");
  }
}

static void yw__cap_pin_save(dm_io yw_cap_pin_wnd_st *pPin)
{
  char acPath[YW_CAP_PATH_MAX] = {0};
  const char *pcDir = (NULL != pPin->pstPlat) ? pPin->pstPlat->acSaveDir : NULL;
  (void)yw_cap_copy_bgra_clipboard(pPin->hwnd, pPin->pu8Bits, pPin->i32SrcW, pPin->i32SrcH);
  if (0 != yw_cap_save_bgra_png(pPin->pu8Bits, pPin->i32SrcW, pPin->i32SrcH, pcDir, acPath,
                                sizeof(acPath)))
  {
    yw__cap_pin_flash(pPin, L"已保存");
  }
}

LRESULT CALLBACK yw_cap_pin_wnd_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  yw_cap_pin_wnd_st *pPin = (yw_cap_pin_wnd_st *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
  if (WM_NCCREATE == uMsg)
  {
    (void)SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW *)lParam)->lpCreateParams);
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
  }
  if (NULL == pPin) return DefWindowProcW(hwnd, uMsg, wParam, lParam);
  switch (uMsg)
  {
  case WM_PAINT:
  {
    PAINTSTRUCT stPs;
    HDC hdc = BeginPaint(hwnd, &stPs), hMem = CreateCompatibleDC(hdc);
    RECT rc, rcBd;
    HGDIOBJ hOld = SelectObject(hMem, pPin->hbm);
    (void)GetClientRect(hwnd, &rc);
    (void)SetStretchBltMode(hdc, HALFTONE);
    (void)SetBrushOrgEx(hdc, 0, 0, NULL);
    (void)StretchBlt(hdc, 0, 0, rc.right, rc.bottom, hMem, 0, 0, pPin->i32SrcW, pPin->i32SrcH,
                     SRCCOPY);
    SetRect(&rcBd, 1, 1, rc.right - 1, rc.bottom - 1);
    yw_cap_gfx_stroke_rrect(hdc, &rcBd, 0.0f, 1.5f, YW_ARGB(255u, 0xF2u, 0xB7u, 0x05u));
    if (L'\0' != pPin->awToast[0])
    {
      RECT rcT = {(rc.right - 76) / 2, (rc.bottom - 28) / 2, (rc.right + 76) / 2,
                  (rc.bottom + 28) / 2};
      yw_cap_gfx_draw_badge(hdc, pPin->awToast, &rcT, 7.0f, 13, 1);
    }
    (void)SelectObject(hMem, hOld);
    (void)DeleteDC(hMem);
    (void)EndPaint(hwnd, &stPs);
    return 0;
  }
  case WM_TIMER:
    if (YW__CAP_PIN_TOAST_TIMER_ID == wParam)
    {
      (void)KillTimer(hwnd, YW__CAP_PIN_TOAST_TIMER_ID);
      pPin->awToast[0] = L'\0';
      (void)InvalidateRect(hwnd, NULL, FALSE);
    }
    return 0;
  case WM_LBUTTONDOWN:
    (void)SetFocus(hwnd);
    pPin->bDragging = 1;
    pPin->stDragOff.x = GET_X_LPARAM(lParam);
    pPin->stDragOff.y = GET_Y_LPARAM(lParam);
    (void)SetCapture(hwnd);
    return 0;
  case WM_MOUSEMOVE:
    if (0 != pPin->bDragging)
    {
      POINT pt;
      (void)GetCursorPos(&pt);
      (void)SetWindowPos(hwnd, HWND_TOPMOST, pt.x - pPin->stDragOff.x, pt.y - pPin->stDragOff.y, 0,
                         0, SWP_NOSIZE | SWP_NOACTIVATE);
    }
    return 0;
  case WM_LBUTTONUP:
    if (0 != pPin->bDragging)
    {
      pPin->bDragging = 0;
      (void)ReleaseCapture();
    }
    return 0;
  case WM_CAPTURECHANGED:
    pPin->bDragging = 0;
    return 0;
  case WM_LBUTTONDBLCLK:
    if (0 != pPin->bDragging)
    {
      pPin->bDragging = 0;
      (void)ReleaseCapture();
    }
    yw__cap_pin_copy(pPin);
    return 0;
  case WM_RBUTTONUP:
  {
    HMENU hMenu = CreatePopupMenu();
    POINT pt;
    UINT uCmd = 0u;
    if (NULL == hMenu) return 0;
    (void)AppendMenuW(hMenu, MF_STRING, YW__IDM_PIN_COPY, L"复制图片");
    (void)AppendMenuW(hMenu, MF_STRING, YW__IDM_PIN_SAVE, L"保存图片");
    (void)AppendMenuW(hMenu, MF_SEPARATOR, 0u, NULL);
    (void)AppendMenuW(hMenu, MF_STRING, YW__IDM_PIN_CLOSE, L"关闭贴图");
    (void)GetCursorPos(&pt);
    uCmd = yw_win_menu_track(hwnd, hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt, 0);
    (void)DestroyMenu(hMenu);
    if (YW__IDM_PIN_COPY == uCmd) yw__cap_pin_copy(pPin);
    else if (YW__IDM_PIN_SAVE == uCmd) yw__cap_pin_save(pPin);
    else if (YW__IDM_PIN_CLOSE == uCmd) (void)DestroyWindow(hwnd);
    return 0;
  }
  case WM_MOUSEWHEEL:
  {
    double dNew = pPin->dZoom * ((GET_WHEEL_DELTA_WPARAM(wParam) > 0) ? 1.08 : 0.92);
    RECT rcCur;
    int32 iW = 0, iH = 0, iCx = 0, iCy = 0;
    if (dNew < 0.25) dNew = 0.25;
    if (dNew > 3.0) dNew = 3.0;
    pPin->dZoom = dNew;
    iW = (int32)llround((double)pPin->i32SrcW * dNew);
    iH = (int32)llround((double)pPin->i32SrcH * dNew);
    if (iW < 36) iW = 36;
    if (iH < 36) iH = 36;
    (void)GetWindowRect(hwnd, &rcCur);
    iCx = (rcCur.left + rcCur.right) / 2;
    iCy = (rcCur.top + rcCur.bottom) / 2;
    (void)SetWindowPos(hwnd, HWND_TOPMOST, iCx - (iW / 2), iCy - (iH / 2), iW, iH, SWP_NOACTIVATE);
    (void)InvalidateRect(hwnd, NULL, FALSE);
    return 0;
  }
  case WM_KEYDOWN:
    if (VK_ESCAPE == wParam) { (void)DestroyWindow(hwnd); return 0; }
    if (0 != (GetKeyState(VK_CONTROL) & 0x8000))
    {
      if ('W' == wParam) { (void)DestroyWindow(hwnd); return 0; }
      if ('C' == wParam) { yw__cap_pin_copy(pPin); return 0; }
      if ('S' == wParam) { yw__cap_pin_save(pPin); return 0; }
    }
    break;
  case WM_NCDESTROY:
    (void)KillTimer(hwnd, YW__CAP_PIN_TOAST_TIMER_ID);
    (void)SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    yw__cap_pin_destroy_one(pPin, 1);
    return 0;
  default:
    break;
  }
  return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

int yw_cap_pin_create_from_bgra(dm_io yw_cap_win_plat_st *pP, dm_in const uint8 *pu8Bgra,
                                dm_in int32 i32W, dm_in int32 i32H, dm_in int32 i32ScrX,
                                dm_in int32 i32ScrY)
{
  uint16 u16PinCnt = 0u;
  uint32 iSlot = YW_CAP_PIN_LIMIT, i = 0u;
  yw_cap_pin_wnd_st *pPin = NULL;
  if (DM_SUCCESS != yw_cap_core_try_acquire_pin(pP->pstCore, &u16PinCnt))
  {
    yw_cap_win_show_toast(pP, L"最多同时保留 12 张贴图，请先关闭旧贴图", 1800u);
    return 0;
  }
  for (i = 0u; i < YW_CAP_PIN_LIMIT; i++)
  {
    if (NULL == pP->apstPins[i])
    {
      iSlot = i;
      break;
    }
  }
  pPin = (iSlot < YW_CAP_PIN_LIMIT) ? (yw_cap_pin_wnd_st *)calloc(1u, sizeof(*pPin)) : NULL;
  if (NULL == pPin)
  {
    (void)yw_cap_core_release_pin(pP->pstCore, &u16PinCnt);
    return 0;
  }
  pPin->pstPlat = pP;
  pPin->i32SrcW = i32W;
  pPin->i32SrcH = i32H;
  pPin->dZoom = 1.0;
  pPin->hbm = yw_cap_create_dib32(i32W, i32H, &pPin->pu8Bits);
  if ((NULL == pPin->hbm) || (NULL == pPin->pu8Bits))
  {
    free(pPin);
    (void)yw_cap_core_release_pin(pP->pstCore, &u16PinCnt);
    return 0;
  }
  memcpy(pPin->pu8Bits, pu8Bgra, (size_t)i32W * (size_t)i32H * 4u);
  pP->apstPins[iSlot] = pPin;
  pPin->hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, YW__CAP_PIN_CLS, L"YiweiPin",
                               WS_POPUP | WS_VISIBLE, i32ScrX, i32ScrY, i32W, i32H, NULL, NULL,
                               pP->hInst, pPin);
  if (NULL == pPin->hwnd)
  {
    yw__cap_pin_destroy_one(pPin, 1);
    return 0;
  }
  return 1;
}
