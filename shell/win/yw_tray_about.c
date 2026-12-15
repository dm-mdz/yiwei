/**
 ******************************************************************************
 * @file    yw_tray_about.c
 * @brief   SET-06 独立「关于一苇」浮窗实现（支持深浅色跟随、Per-Monitor DPI 与 DWM 圆角）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_tray_about.h"
#include "yw_tray_aux.h"
#include "yw_win_res.h"

#include <stdlib.h>
#include <string.h>

#define YW__ABOUT_CLASS L"YiweiAboutPanelClass"
#define YW__ABOUT_W_DIP 300
#define YW__ABOUT_H_DIP 218

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0u
#endif
#ifndef YW_VERSION_WSTR
#ifdef YW_VERSION_STR
#define YW__ABOUT_WSTR2(s) L##s
#define YW__ABOUT_WSTR(s) YW__ABOUT_WSTR2(s)
#define YW_VERSION_WSTR YW__ABOUT_WSTR(YW_VERSION_STR)
#else
#define YW_VERSION_WSTR L"0.2.0"
#endif
#endif

struct yw_tray_about
{
  HINSTANCE hInst;
  HWND hwnd;
  HICON hColorIcon;
  int bVisible;
  int bAppsLight;
  int bDwmRounded;
  int bHoverClose;
  int bTrackLeave;
  RECT rcCloseBtn;
};

static void yw__about_hide(dm_io yw_tray_about_t *pstAbout)
{
  if ((NULL == pstAbout) || (NULL == pstAbout->hwnd))
  {
    return;
  }
  pstAbout->bVisible = 0;
  pstAbout->bHoverClose = 0;
  (void)ShowWindow(pstAbout->hwnd, SW_HIDE);
  return;
}

static void yw__about_reposition(dm_io yw_tray_about_t *pstA)
{
  int iW = yw_tray_aux_scale(pstA->hwnd, YW__ABOUT_W_DIP);
  int iH = yw_tray_aux_scale(pstA->hwnd, YW__ABOUT_H_DIP);
  POINT ptCur = {0, 0};
  HMONITOR hMon = NULL;
  MONITORINFO stMi;
  int iX = 100;
  int iY = 100;

  (void)GetCursorPos(&ptCur);
  hMon = MonitorFromPoint(ptCur, MONITOR_DEFAULTTONEAREST);
  memset(&stMi, 0, sizeof(stMi));
  stMi.cbSize = (DWORD)sizeof(stMi);
  if (GetMonitorInfoW(hMon, &stMi))
  {
    iX = stMi.rcWork.left + ((stMi.rcWork.right - stMi.rcWork.left) - iW) / 2;
    iY = stMi.rcWork.top + ((stMi.rcWork.bottom - stMi.rcWork.top) - iH) / 2;
  }
  if (0 == pstA->bDwmRounded)
  {
    int iRad = yw_tray_aux_scale(pstA->hwnd, 10);
    HRGN hRgn = CreateRoundRectRgn(0, 0, iW + 1, iH + 1, iRad * 2, iRad * 2);
    if (NULL != hRgn)
    {
      if (0 == SetWindowRgn(pstA->hwnd, hRgn, TRUE))
      {
        (void)DeleteObject(hRgn);
      }
    }
  }
  (void)SetWindowPos(pstA->hwnd, HWND_TOPMOST, iX, iY, iW, iH,
                     (0 != pstA->bVisible) ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
  return;
}

static void yw__about_paint(dm_io yw_tray_about_t *pstA, dm_in HDC hdc)
{
  RECT rc;
  COLORREF crBg = (0 != pstA->bAppsLight) ? YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_PAPER_HEX)
                                          : RGB(0x26, 0x2C, 0x2F);
  COLORREF crLine = (0 != pstA->bAppsLight) ? RGB(0xE3, 0xE3, 0xDE) : RGB(0x40, 0x47, 0x4B);
  COLORREF crInk = (0 != pstA->bAppsLight) ? YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_INK_HEX)
                                           : RGB(0xF2, 0xF2, 0xF0);
  COLORREF crSub = (0 != pstA->bAppsLight) ? RGB(0x61, 0x64, 0x69) : RGB(0x9D, 0xA4, 0xA9);
  COLORREF crBtnBg = (0 != pstA->bHoverClose)
                         ? ((0 != pstA->bAppsLight) ? RGB(0xEB, 0xEA, 0xE6) : RGB(0x3D, 0x46, 0x4B))
                         : ((0 != pstA->bAppsLight) ? RGB(0xF5, 0xF5, 0xF2) : RGB(0x30, 0x37, 0x3B));
  HBRUSH hBg = CreateSolidBrush(crBg);
  HPEN hBd = CreatePen(PS_SOLID, 1, crLine);
  HFONT hFTitle = yw_tray_aux_font(pstA->hwnd, 16, FW_SEMIBOLD);
  HFONT hFVer = yw_tray_aux_font(pstA->hwnd, 12, FW_MEDIUM);
  HFONT hFDesc = yw_tray_aux_font(pstA->hwnd, 12, FW_NORMAL);
  HGDIOBJ hOldB = NULL;
  HGDIOBJ hOldP = NULL;
  HGDIOBJ hOldF = NULL;
  int iW = 0;
  int iIconSz = yw_tray_aux_scale(pstA->hwnd, 42);
  int iY = yw_tray_aux_scale(pstA->hwnd, 20);
  int iBtnW = yw_tray_aux_scale(pstA->hwnd, 88);
  int iBtnH = yw_tray_aux_scale(pstA->hwnd, 28);

  (void)GetClientRect(pstA->hwnd, &rc);
  iW = rc.right - rc.left;
  hOldB = SelectObject(hdc, hBg);
  hOldP = SelectObject(hdc, hBd);
  hOldF = SelectObject(hdc, hFTitle);
  (void)SetBkMode(hdc, TRANSPARENT);

  if (0 != pstA->bDwmRounded)
  {
    (void)FillRect(hdc, &rc, hBg);
  }
  else
  {
    int iRad = yw_tray_aux_scale(pstA->hwnd, 10);
    (void)RoundRect(hdc, 0, 0, rc.right, rc.bottom, iRad * 2, iRad * 2);
  }

  if (NULL != pstA->hColorIcon)
  {
    (void)DrawIconEx(hdc, (iW - iIconSz) / 2, iY, pstA->hColorIcon, iIconSz, iIconSz, 0u, NULL,
                     DI_NORMAL);
  }
  iY += iIconSz + yw_tray_aux_scale(pstA->hwnd, 12);

  {
    RECT rcT = {yw_tray_aux_scale(pstA->hwnd, 16), iY, iW - yw_tray_aux_scale(pstA->hwnd, 16),
                iY + yw_tray_aux_scale(pstA->hwnd, 24)};
    (void)SelectObject(hdc, hFTitle);
    (void)SetTextColor(hdc, crInk);
    (void)DrawTextW(hdc, L"一苇输入法", -1, &rcT, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    iY += yw_tray_aux_scale(pstA->hwnd, 26);
  }
  {
    RECT rcV = {yw_tray_aux_scale(pstA->hwnd, 16), iY, iW - yw_tray_aux_scale(pstA->hwnd, 16),
                iY + yw_tray_aux_scale(pstA->hwnd, 20)};
    (void)SelectObject(hdc, hFVer);
    (void)SetTextColor(hdc, crSub);
    (void)DrawTextW(hdc, L"版本 " YW_VERSION_WSTR L" · Apache-2.0", -1, &rcV,
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    iY += yw_tray_aux_scale(pstA->hwnd, 22);
  }
  {
    RECT rcD = {yw_tray_aux_scale(pstA->hwnd, 16), iY, iW - yw_tray_aux_scale(pstA->hwnd, 16),
                iY + yw_tray_aux_scale(pstA->hwnd, 20)};
    (void)SelectObject(hdc, hFDesc);
    (void)SetTextColor(hdc, crSub);
    (void)DrawTextW(hdc, L"100% 本地离线拼音与语音整理", -1, &rcD,
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    iY += yw_tray_aux_scale(pstA->hwnd, 32);
  }

  pstA->rcCloseBtn.left = (iW - iBtnW) / 2;
  pstA->rcCloseBtn.top = iY;
  pstA->rcCloseBtn.right = pstA->rcCloseBtn.left + iBtnW;
  pstA->rcCloseBtn.bottom = iY + iBtnH;
  yw_tray_aux_draw_btn(hdc, pstA->hwnd, pstA->rcCloseBtn, L"关闭", crBtnBg, crInk, crLine, hFVer);

  (void)SelectObject(hdc, hOldF);
  (void)SelectObject(hdc, hOldP);
  (void)SelectObject(hdc, hOldB);
  (void)DeleteObject(hFDesc);
  (void)DeleteObject(hFVer);
  (void)DeleteObject(hFTitle);
  (void)DeleteObject(hBd);
  (void)DeleteObject(hBg);
  return;
}

static LRESULT CALLBACK yw__about_wnd_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  yw_tray_about_t *pstA = (yw_tray_about_t *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

  switch (uMsg)
  {
  case WM_CREATE:
  {
    CREATESTRUCTW *pstCs = (CREATESTRUCTW *)lParam;
    if (NULL != pstCs)
    {
      (void)SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)pstCs->lpCreateParams);
    }
    return 0;
  }
  case WM_ACTIVATE:
    if ((LOWORD(wParam) == WA_INACTIVE) && (NULL != pstA))
    {
      yw__about_hide(pstA);
    }
    return 0;
  case WM_KEYDOWN:
    if ((NULL != pstA) && ((VK_ESCAPE == wParam) || (VK_RETURN == wParam)))
    {
      yw__about_hide(pstA);
      return 0;
    }
    break;
  case WM_MOUSEMOVE:
    if (NULL != pstA)
    {
      POINT pt = {(int)(short)LOWORD(lParam), (int)(short)HIWORD(lParam)};
      int bHov = PtInRect(&pstA->rcCloseBtn, pt) ? 1 : 0;
      if (0 == pstA->bTrackLeave)
      {
        TRACKMOUSEEVENT stTme;
        memset(&stTme, 0, sizeof(stTme));
        stTme.cbSize = (DWORD)sizeof(stTme);
        stTme.dwFlags = TME_LEAVE;
        stTme.hwndTrack = hwnd;
        if (TrackMouseEvent(&stTme))
        {
          pstA->bTrackLeave = 1;
        }
      }
      if (bHov != pstA->bHoverClose)
      {
        pstA->bHoverClose = bHov;
        (void)InvalidateRect(hwnd, NULL, FALSE);
      }
    }
    return 0;
  case WM_MOUSELEAVE:
    if (NULL != pstA)
    {
      pstA->bTrackLeave = 0;
      if (0 != pstA->bHoverClose)
      {
        pstA->bHoverClose = 0;
        (void)InvalidateRect(hwnd, NULL, FALSE);
      }
    }
    return 0;
  case WM_SETCURSOR:
    if ((NULL != pstA) && (HTCLIENT == LOWORD(lParam)) && (0 != pstA->bHoverClose))
    {
      (void)SetCursor(LoadCursorW(NULL, IDC_HAND));
      return TRUE;
    }
    break;
  case WM_LBUTTONUP:
    if (NULL != pstA)
    {
      POINT pt = {(int)(short)LOWORD(lParam), (int)(short)HIWORD(lParam)};
      if (PtInRect(&pstA->rcCloseBtn, pt))
      {
        yw__about_hide(pstA);
      }
    }
    return 0;
  case WM_DPICHANGED:
    if ((NULL != pstA) && (0 != pstA->bVisible))
    {
      yw__about_reposition(pstA);
      (void)InvalidateRect(hwnd, NULL, TRUE);
    }
    return 0;
  case WM_PAINT:
  {
    PAINTSTRUCT stPs;
    HDC hdc = BeginPaint(hwnd, &stPs);
    if ((NULL != pstA) && (NULL != hdc))
    {
      yw__about_paint(pstA, hdc);
    }
    (void)EndPaint(hwnd, &stPs);
    return 0;
  }
  default:
    break;
  }
  return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

yw_tray_about_t *yw_tray_about_create(dm_in HINSTANCE hInst)
{
  yw_tray_about_t *pstA = (yw_tray_about_t *)calloc(1u, sizeof(*pstA));
  WNDCLASSEXW stWc;

  if (NULL == pstA)
  {
    return NULL;
  }
  pstA->hInst = hInst;
  pstA->bAppsLight = yw_win_is_apps_light();
  pstA->hColorIcon = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(IDI_YW_APP_COLOR), IMAGE_ICON, 48,
                                       48, LR_DEFAULTCOLOR);

  memset(&stWc, 0, sizeof(stWc));
  stWc.cbSize = (UINT)sizeof(stWc);
  stWc.style = CS_HREDRAW | CS_VREDRAW | CS_DROPSHADOW;
  stWc.lpfnWndProc = yw__about_wnd_proc;
  stWc.hInstance = hInst;
  stWc.hCursor = LoadCursorW(NULL, IDC_ARROW);
  stWc.lpszClassName = YW__ABOUT_CLASS;
  (void)RegisterClassExW(&stWc);

  pstA->hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, YW__ABOUT_CLASS, L"关于一苇",
                               WS_POPUP, 0, 0, YW__ABOUT_W_DIP, YW__ABOUT_H_DIP, NULL, NULL, hInst,
                               pstA);
  if (NULL == pstA->hwnd)
  {
    if (NULL != pstA->hColorIcon)
    {
      (void)DestroyIcon(pstA->hColorIcon);
    }
    free(pstA);
    return NULL;
  }
  pstA->bDwmRounded = yw_tray_aux_apply_dwm_round(pstA->hwnd);
  return pstA;
}

void yw_tray_about_destroy(dm_io yw_tray_about_t *pstAbout)
{
  if (NULL == pstAbout)
  {
    return;
  }
  if (NULL != pstAbout->hwnd)
  {
    (void)DestroyWindow(pstAbout->hwnd);
    pstAbout->hwnd = NULL;
  }
  if (NULL != pstAbout->hColorIcon)
  {
    (void)DestroyIcon(pstAbout->hColorIcon);
    pstAbout->hColorIcon = NULL;
  }
  free(pstAbout);
  return;
}

void yw_tray_about_show(dm_io yw_tray_about_t *pstAbout)
{
  if ((NULL == pstAbout) || (NULL == pstAbout->hwnd))
  {
    return;
  }
  pstAbout->bAppsLight = yw_win_is_apps_light();
  pstAbout->bHoverClose = 0;
  pstAbout->bVisible = 1;
  yw__about_reposition(pstAbout);
  (void)SetForegroundWindow(pstAbout->hwnd);
  (void)InvalidateRect(pstAbout->hwnd, NULL, TRUE);
  return;
}

void yw_tray_about_on_theme_change(dm_io yw_tray_about_t *pstAbout)
{
  if (NULL == pstAbout)
  {
    return;
  }
  pstAbout->bAppsLight = yw_win_is_apps_light();
  if ((0 != pstAbout->bVisible) && (NULL != pstAbout->hwnd))
  {
    (void)InvalidateRect(pstAbout->hwnd, NULL, TRUE);
  }
  return;
}
