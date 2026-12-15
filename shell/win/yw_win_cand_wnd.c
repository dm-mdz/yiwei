/**
 ******************************************************************************
 * @file    yw_win_cand_wnd.c
 * @brief   TSF 纯 7 候选条 + 0.8s 独立中/英小块实现（Per-Pixel Alpha 抗锯齿 + 柔和阴影 + 锚点锁稳）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_win_cand_wnd.h"
#include "yw_win_gfx.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define YW__CAND_WND_CLASS L"YiweiTsfCandWndClass"
#define YW__CAP_WND_CLASS L"YiweiTsfCapsuleWndClass"

#define YW__CAP_TIMER_ID 1u
#define YW__CAP_DURATION_MS 800u

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0u
#endif

struct yw_win_cand_wnd
{
  HINSTANCE hInst;
  HWND hwndCand;
  HWND hwndCapsule;
  yw_win_cand_select_cb pfOnSelect;
  yw_win_ipc_wake_cb pfOnWake;
  void *pvUser;

  yw_shell_p1_cand_page_st stPage;
  RECT astItemRects[YW_IPC_CAND_MAX];
  int iHoverIdx;
  int bTrackingMouse;
  int bAppsLight;

  int bHasAnchor;
  POINT ptAnchor;
  POINT ptLastCaret;
  int bCandVisible;

  int iCardW;
  int iCardH;
  int iMargin;
  int iCandWinX;
  int iCandWinY;

  uint8 u8CapLang;
  POINT ptCapCaret;
  int bCapVisible;
};

static int yw__cw_sc(dm_in float fScale, dm_in float fDip)
{
  return (int)lroundf(fDip * fScale);
}

static void yw__cw_clamp_card_to_monitor(dm_in POINT ptCaret, dm_in float fScale, dm_in int iCardW,
                                         dm_in int iCardH, dm_out int *piCardX, dm_out int *piCardY)
{
  HMONITOR hMon = MonitorFromPoint(ptCaret, MONITOR_DEFAULTTONEAREST);
  MONITORINFO stMi;
  int iGapY = yw__cw_sc(fScale, 6.0f);
  int iEdgePad = yw__cw_sc(fScale, 4.0f);
  int iFlipOff = yw__cw_sc(fScale, 26.0f);
  int iX = ptCaret.x;
  int iY = ptCaret.y + iGapY;

  memset(&stMi, 0, sizeof(stMi));
  stMi.cbSize = (DWORD)sizeof(stMi);
  if (GetMonitorInfoW(hMon, &stMi))
  {
    if ((iX + iCardW) > (stMi.rcWork.right - iEdgePad)) iX = stMi.rcWork.right - iCardW - iEdgePad;
    if (iX < (stMi.rcWork.left + iEdgePad)) iX = stMi.rcWork.left + iEdgePad;
    if ((iY + iCardH) > (stMi.rcWork.bottom - iEdgePad)) iY = ptCaret.y - iCardH - iFlipOff;
    if (iY < (stMi.rcWork.top + iEdgePad)) iY = stMi.rcWork.top + iEdgePad;
  }
  *piCardX = iX;
  *piCardY = iY;
  return;
}

static void yw__cand_render_layered(dm_io yw_win_cand_wnd_t *pstWnd, dm_in int bRelayout)
{
  float fScale = yw_win_dpi_f(pstWnd->hwndCand);
  int iMargin = yw__cw_sc(fScale, 10.0f);
  int iPadX = yw__cw_sc(fScale, 8.0f);
  int iPadY = yw__cw_sc(fScale, 6.0f);
  int iGap = yw__cw_sc(fScale, 6.0f);
  int iItemPadX = yw__cw_sc(fScale, 7.0f);
  int iItemPadY = yw__cw_sc(fScale, 3.0f);
  int iNumGap = yw__cw_sc(fScale, 3.0f);
  HDC hScreen = NULL;
  HFONT hFontMain = NULL;
  HFONT hFontNum = NULL;
  yw_gfx_surface_st stSurf;
  int iWndW = 0;
  int iWndH = 0;
  uint8 u8I = 0u;

  if ((NULL == pstWnd->hwndCand) || (0u == pstWnd->stPage.u8Count))
  {
    return;
  }

  hScreen = GetDC(NULL);
  if (NULL == hScreen)
  {
    return;
  }
  hFontMain = yw_gfx_create_font(yw__cw_sc(fScale, 16.0f), FW_NORMAL);
  hFontNum = yw_gfx_create_font(yw__cw_sc(fScale, 10.0f), FW_NORMAL);

  if ((0 != bRelayout) || (pstWnd->iCardW <= 0) || (pstWnd->iCardH <= 0))
  {
    int iCurX = iMargin + iPadX;
    int iMaxH = yw__cw_sc(fScale, 24.0f);
    int iCardX = 0;
    int iCardY = 0;
    POINT ptRef = (0 != pstWnd->bHasAnchor) ? pstWnd->ptAnchor : pstWnd->ptLastCaret;

    for (u8I = 0u; (u8I < pstWnd->stPage.u8Count) && (u8I < YW_IPC_CAND_MAX); u8I++)
    {
      wchar_t awNum[4];
      wchar_t awText[128];
      SIZE szNum;
      SIZE szTxt;
      HGDIOBJ hOldF = NULL;
      int iTextLen = 0;
      int iItemW = 0;
      int iItemH = 0;

      awNum[0] = (wchar_t)(L'1' + u8I);
      awNum[1] = L'\0';
      iTextLen = yw_win_utf8_to_wide(pstWnd->stPage.aacCand[u8I], awText, 128u);

      memset(&szNum, 0, sizeof(szNum));
      memset(&szTxt, 0, sizeof(szTxt));
      hOldF = SelectObject(hScreen, hFontNum);
      (void)GetTextExtentPoint32W(hScreen, awNum, 1, &szNum);
      (void)SelectObject(hScreen, hFontMain);
      if (iTextLen > 0)
      {
        (void)GetTextExtentPoint32W(hScreen, awText, iTextLen, &szTxt);
      }
      (void)SelectObject(hScreen, hOldF);

      iItemW = iItemPadX * 2 + szNum.cx + iNumGap + szTxt.cx;
      iItemH = szTxt.cy + iItemPadY * 2;
      if (iItemH > iMaxH)
      {
        iMaxH = iItemH;
      }
      pstWnd->astItemRects[u8I].left = iCurX;
      pstWnd->astItemRects[u8I].top = iMargin + iPadY;
      pstWnd->astItemRects[u8I].right = iCurX + iItemW;
      pstWnd->astItemRects[u8I].bottom = iMargin + iPadY + iMaxH;
      iCurX += iItemW + iGap;
    }

    for (u8I = 0u; (u8I < pstWnd->stPage.u8Count) && (u8I < YW_IPC_CAND_MAX); u8I++)
    {
      pstWnd->astItemRects[u8I].bottom = iMargin + iPadY + iMaxH;
    }

    pstWnd->iMargin = iMargin;
    pstWnd->iCardW = (iCurX - iMargin) - iGap + iPadX;
    pstWnd->iCardH = iPadY * 2 + iMaxH;
    yw__cw_clamp_card_to_monitor(ptRef, fScale, pstWnd->iCardW, pstWnd->iCardH, &iCardX, &iCardY);
    pstWnd->iCandWinX = iCardX - iMargin;
    pstWnd->iCandWinY = iCardY - iMargin;
  }

  iWndW = pstWnd->iCardW + pstWnd->iMargin * 2;
  iWndH = pstWnd->iCardH + pstWnd->iMargin * 2;

  if (0 != yw_gfx_surface_init(&stSurf, hScreen, iWndW, iWndH))
  {
    uint8 *pu8Px = stSurf.pu8Bits;
    int bDark = (0 == pstWnd->bAppsLight) ? 1 : 0;
    yw_gfx_rgb_st stBg =
        bDark ? yw_gfx_rgb(0x25u, 0x27u, 0x2Bu) : yw_gfx_rgb_hex(YW_SHELL_COLOR_PAPER_HEX);
    yw_gfx_rgb_st stBd =
        bDark ? yw_gfx_rgb_hex(YW_SHELL_COLOR_PAPER_HEX) : yw_gfx_rgb(0x00u, 0x00u, 0x00u);
    yw_gfx_rgb_st stFg = bDark ? yw_gfx_rgb(0xF0u, 0xF3u, 0xF2u) : yw_gfx_rgb(0x11u, 0x11u, 0x11u);
    yw_gfx_rgb_st stHiBg = bDark ? yw_gfx_rgb_hex(YW_SHELL_COLOR_REED_GOLD_HEX)
                                 : yw_gfx_rgb_hex(YW_SHELL_COLOR_INK_HEX);
    yw_gfx_rgb_st stHiFg =
        bDark ? yw_gfx_rgb(0x11u, 0x11u, 0x11u) : yw_gfx_rgb_hex(YW_SHELL_COLOR_PAPER_HEX);
    yw_gfx_rgb_st stHovBg =
        bDark ? yw_gfx_rgb(0x33u, 0x36u, 0x3Cu) : yw_gfx_rgb(0xF5u, 0xF5u, 0xF3u);
    yw_gfx_rgb_st stZero = yw_gfx_rgb(0u, 0u, 0u);
    RECT rcCard = {pstWnd->iMargin, pstWnd->iMargin, pstWnd->iMargin + pstWnd->iCardW,
                   pstWnd->iMargin + pstWnd->iCardH};
    float fCardRad = 9.0f * fScale;
    float fItemRad = 5.0f * fScale;
    yw_gfx_surface_st stSc;
    POINT ptDst = {pstWnd->iCandWinX, pstWnd->iCandWinY};

    yw_gfx_draw_shadow(pu8Px, iWndW, iWndH, rcCard, fCardRad, 2.0f * fScale, 8.0f * fScale,
                       bDark ? 0.38f : 0.22f);
    yw_gfx_fill_rrect(pu8Px, iWndW, iWndH, rcCard, fCardRad, stBg, 1.0f, 1, stBd, 0.12f);

    if (0 != yw_gfx_surface_init(&stSc, hScreen, pstWnd->iCardW, pstWnd->iCardH))
    {
      for (u8I = 0u; (u8I < pstWnd->stPage.u8Count) && (u8I < YW_IPC_CAND_MAX); u8I++)
      {
        RECT rcItem = pstWnd->astItemRects[u8I];
        int bFocused = (u8I == pstWnd->stPage.u8FocusIdx) ? 1 : 0;
        int bHover = ((int)u8I == pstWnd->iHoverIdx) ? 1 : 0;
        yw_gfx_rgb_st stCol = (0 != bFocused) ? stHiFg : stFg;
        wchar_t awNum[4];
        wchar_t awText[128];
        SIZE szNum;
        SIZE szTxt;
        HGDIOBJ hOldF = NULL;
        int iTextLen = 0;
        int iItemH = rcItem.bottom - rcItem.top;
        int iBaseX = rcItem.left + iItemPadX;
        int iTxtY = rcItem.top;
        int iNumY = rcItem.top;

        if ((0 != bFocused) || (0 != bHover))
        {
          yw_gfx_fill_rrect(pu8Px, iWndW, iWndH, rcItem, fItemRad,
                            (0 != bFocused) ? stHiBg : stHovBg, 1.0f, 0, stZero, 0.0f);
        }

        awNum[0] = (wchar_t)(L'1' + u8I);
        awNum[1] = L'\0';
        iTextLen = yw_win_utf8_to_wide(pstWnd->stPage.aacCand[u8I], awText, 128u);

        memset(&szNum, 0, sizeof(szNum));
        memset(&szTxt, 0, sizeof(szTxt));
        hOldF = SelectObject(hScreen, hFontNum);
        (void)GetTextExtentPoint32W(hScreen, awNum, 1, &szNum);
        (void)SelectObject(hScreen, hFontMain);
        if (iTextLen > 0)
        {
          (void)GetTextExtentPoint32W(hScreen, awText, iTextLen, &szTxt);
        }
        (void)SelectObject(hScreen, hOldF);

        iTxtY = rcItem.top + (iItemH - szTxt.cy) / 2;
        iNumY = rcItem.top + (iItemH - szNum.cy) / 2 + yw__cw_sc(fScale, 1.0f);

        /* 序号采用 10pt + 0.55 前景混合，与 Mac yw_mac_cand_window.m:181-190 1:1 对齐 */
        yw_gfx_draw_text_aa(&stSc, pu8Px, iWndW, iWndH, iBaseX, iNumY, szNum.cx + 4, szNum.cy + 2,
                            hFontNum, awNum, 1, stCol, 0.55f, DT_LEFT | DT_TOP);
        if (iTextLen > 0)
        {
          yw_gfx_draw_text_aa(&stSc, pu8Px, iWndW, iWndH, iBaseX + szNum.cx + iNumGap, iTxtY,
                              szTxt.cx + 4, szTxt.cy + 2, hFontMain, awText, iTextLen, stCol, 1.0f,
                              DT_LEFT | DT_TOP);
        }
      }
      yw_gfx_surface_fini(&stSc);
    }

    yw_gfx_present_layered(pstWnd->hwndCand, hScreen, &stSurf, ptDst);
    if (0 == pstWnd->bCandVisible)
    {
      pstWnd->bCandVisible = 1;
      (void)SetWindowPos(pstWnd->hwndCand, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    yw_gfx_surface_fini(&stSurf);
  }

  if (NULL != hFontMain) (void)DeleteObject(hFontMain);
  if (NULL != hFontNum) (void)DeleteObject(hFontNum);
  (void)ReleaseDC(NULL, hScreen);
  return;
}

static void yw__cap_render_layered(dm_io yw_win_cand_wnd_t *pstWnd)
{
  float fScale = yw_win_dpi_f(pstWnd->hwndCapsule);
  int iMargin = yw__cw_sc(fScale, 10.0f);
  int iItemPadX = yw__cw_sc(fScale, 7.0f);
  int iItemPadY = yw__cw_sc(fScale, 3.0f);
  const wchar_t *pwLbl = (YW_WIN_LANG_EN == pstWnd->u8CapLang) ? L"\x82F1" : L"\x4E2D";
  HDC hScreen = NULL;
  yw_gfx_surface_st stSurf;
  SIZE szTxt;
  int iFontPx = yw__cw_sc(fScale, 16.0f);
  int iPillW = 0;
  int iPillH = 0;
  int iWndW = 0;
  int iWndH = 0;
  int iPillX = 0;
  int iPillY = 0;

  if (NULL == pstWnd->hwndCapsule)
  {
    return;
  }
  hScreen = GetDC(NULL);
  if (NULL == hScreen)
  {
    return;
  }

  szTxt = yw_gfx_measure_text(hScreen, pwLbl, iFontPx, FW_NORMAL);
  iPillW = szTxt.cx + iItemPadX * 2;
  iPillH = szTxt.cy + iItemPadY * 2;
  if (iPillW < yw__cw_sc(fScale, 28.0f)) iPillW = yw__cw_sc(fScale, 28.0f);
  if (iPillH < yw__cw_sc(fScale, 26.0f)) iPillH = yw__cw_sc(fScale, 26.0f);
  iWndW = iPillW + iMargin * 2;
  iWndH = iPillH + iMargin * 2;
  yw__cw_clamp_card_to_monitor(pstWnd->ptCapCaret, fScale, iPillW, iPillH, &iPillX, &iPillY);

  if (0 != yw_gfx_surface_init(&stSurf, hScreen, iWndW, iWndH))
  {
    uint8 *pu8Px = stSurf.pu8Bits;
    int bDark = (0 == pstWnd->bAppsLight) ? 1 : 0;
    yw_gfx_rgb_st stBg = bDark ? yw_gfx_rgb_hex(YW_SHELL_COLOR_REED_GOLD_HEX)
                               : yw_gfx_rgb_hex(YW_SHELL_COLOR_INK_HEX);
    yw_gfx_rgb_st stFg =
        bDark ? yw_gfx_rgb(0x11u, 0x11u, 0x11u) : yw_gfx_rgb_hex(YW_SHELL_COLOR_PAPER_HEX);
    yw_gfx_rgb_st stZero = yw_gfx_rgb(0u, 0u, 0u);
    RECT rcPill = {iMargin, iMargin, iMargin + iPillW, iMargin + iPillH};
    POINT ptDst = {iPillX - iMargin, iPillY - iMargin};

    yw_gfx_draw_shadow(pu8Px, iWndW, iWndH, rcPill, 5.0f * fScale, 1.5f * fScale, 6.0f * fScale,
                       0.25f);
    yw_gfx_fill_rrect(pu8Px, iWndW, iWndH, rcPill, 5.0f * fScale, stBg, 1.0f, 0, stZero, 0.0f);
    yw_gfx_draw_text_aa_once(hScreen, pu8Px, iWndW, iWndH, rcPill, pwLbl, iFontPx, FW_NORMAL, stFg,
                             1.0f, DT_CENTER | DT_VCENTER);

    yw_gfx_present_layered(pstWnd->hwndCapsule, hScreen, &stSurf, ptDst);
    if (0 == pstWnd->bCapVisible)
    {
      pstWnd->bCapVisible = 1;
      (void)SetWindowPos(pstWnd->hwndCapsule, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    yw_gfx_surface_fini(&stSurf);
  }
  (void)ReleaseDC(NULL, hScreen);
  return;
}

static LRESULT CALLBACK yw__cand_wnd_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  yw_win_cand_wnd_t *pstWnd = (yw_win_cand_wnd_t *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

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
  case WM_MOUSEACTIVATE:
    return MA_NOACTIVATE;
  case WM_YW_WIN_IPC_WAKE:
    if ((NULL != pstWnd) && (NULL != pstWnd->pfOnWake))
    {
      pstWnd->pfOnWake(pstWnd->pvUser);
    }
    return 0;
  case WM_SETTINGCHANGE:
    if ((NULL != pstWnd) &&
        ((0 == lParam) || (0 == lstrcmpiW((LPCWSTR)lParam, L"ImmersiveColorSet"))))
    {
      pstWnd->bAppsLight = yw_win_is_apps_light();
      if (0 != pstWnd->bCandVisible)
      {
        yw__cand_render_layered(pstWnd, 0);
      }
      if (0 != pstWnd->bCapVisible)
      {
        yw__cap_render_layered(pstWnd);
      }
    }
    return 0;
  case WM_DPICHANGED:
    if ((NULL != pstWnd) && (pstWnd->stPage.u8Count > 0u) && (0 != pstWnd->bCandVisible))
    {
      yw__cand_render_layered(pstWnd, 1);
    }
    return 0;
  case WM_MOUSEMOVE:
    if (NULL != pstWnd)
    {
      POINT pt;
      int iNewHover = -1;
      uint8 u8I = 0u;
      if (0 == pstWnd->bTrackingMouse)
      {
        TRACKMOUSEEVENT stTme;
        memset(&stTme, 0, sizeof(stTme));
        stTme.cbSize = (DWORD)sizeof(stTme);
        stTme.dwFlags = TME_LEAVE;
        stTme.hwndTrack = hwnd;
        if (TrackMouseEvent(&stTme))
        {
          pstWnd->bTrackingMouse = 1;
        }
      }
      pt.x = (int)(short)LOWORD(lParam);
      pt.y = (int)(short)HIWORD(lParam);
      for (u8I = 0u; (u8I < pstWnd->stPage.u8Count) && (u8I < YW_IPC_CAND_MAX); u8I++)
      {
        if (PtInRect(&pstWnd->astItemRects[u8I], pt))
        {
          iNewHover = (int)u8I;
          break;
        }
      }
      if (iNewHover != pstWnd->iHoverIdx)
      {
        pstWnd->iHoverIdx = iNewHover;
        if (0 != pstWnd->bCandVisible)
        {
          yw__cand_render_layered(pstWnd, 0);
        }
      }
    }
    return 0;
  case WM_MOUSELEAVE:
    if (NULL != pstWnd)
    {
      pstWnd->bTrackingMouse = 0;
      if (-1 != pstWnd->iHoverIdx)
      {
        pstWnd->iHoverIdx = -1;
        if (0 != pstWnd->bCandVisible)
        {
          yw__cand_render_layered(pstWnd, 0);
        }
      }
    }
    return 0;
  case WM_LBUTTONDOWN:
    if ((NULL != pstWnd) && (NULL != pstWnd->pfOnSelect))
    {
      POINT pt;
      uint8 u8I = 0u;
      pt.x = (int)(short)LOWORD(lParam);
      pt.y = (int)(short)HIWORD(lParam);
      for (u8I = 0u; (u8I < pstWnd->stPage.u8Count) && (u8I < YW_IPC_CAND_MAX); u8I++)
      {
        if (PtInRect(&pstWnd->astItemRects[u8I], pt))
        {
          pstWnd->pfOnSelect(u8I, pstWnd->stPage.u32PageGen, pstWnd->pvUser);
          break;
        }
      }
    }
    return 0;
  default:
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
  }
}

static LRESULT CALLBACK yw__cap_wnd_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  yw_win_cand_wnd_t *pstWnd = (yw_win_cand_wnd_t *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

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
  case WM_MOUSEACTIVATE:
    return MA_NOACTIVATE;
  case WM_SETTINGCHANGE:
    if ((NULL != pstWnd) &&
        ((0 == lParam) || (0 == lstrcmpiW((LPCWSTR)lParam, L"ImmersiveColorSet"))))
    {
      pstWnd->bAppsLight = yw_win_is_apps_light();
      if (0 != pstWnd->bCapVisible)
      {
        yw__cap_render_layered(pstWnd);
      }
    }
    return 0;
  case WM_DPICHANGED:
    if ((NULL != pstWnd) && (0 != pstWnd->bCapVisible))
    {
      yw__cap_render_layered(pstWnd);
    }
    return 0;
  case WM_TIMER:
    if (YW__CAP_TIMER_ID == wParam)
    {
      (void)KillTimer(hwnd, YW__CAP_TIMER_ID);
      if (NULL != pstWnd)
      {
        pstWnd->bCapVisible = 0;
      }
      (void)ShowWindow(hwnd, SW_HIDE);
    }
    return 0;
  default:
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
  }
}

static void yw__win_register_classes(dm_in HINSTANCE hInst)
{
  WNDCLASSEXW stWc;

  memset(&stWc, 0, sizeof(stWc));
  stWc.cbSize = (UINT)sizeof(stWc);
  stWc.style = CS_HREDRAW | CS_VREDRAW;
  stWc.hInstance = hInst;
  stWc.hCursor = LoadCursorW(NULL, IDC_ARROW);

  stWc.lpfnWndProc = yw__cand_wnd_proc;
  stWc.lpszClassName = YW__CAND_WND_CLASS;
  (void)RegisterClassExW(&stWc);

  stWc.lpfnWndProc = yw__cap_wnd_proc;
  stWc.lpszClassName = YW__CAP_WND_CLASS;
  (void)RegisterClassExW(&stWc);
  return;
}

yw_win_cand_wnd_t *yw_win_cand_wnd_create(dm_in HINSTANCE hInst,
                                          dm_in yw_win_cand_select_cb pfOnSelect,
                                          dm_in yw_win_ipc_wake_cb pfOnWake, dm_io void *pvUser)
{
  yw_win_cand_wnd_t *pstWnd = (yw_win_cand_wnd_t *)calloc(1u, sizeof(*pstWnd));
  DWORD dwEx = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED;

  if (NULL == pstWnd)
  {
    return NULL;
  }
  pstWnd->hInst = hInst;
  pstWnd->pfOnSelect = pfOnSelect;
  pstWnd->pfOnWake = pfOnWake;
  pstWnd->pvUser = pvUser;
  pstWnd->iHoverIdx = -1;
  pstWnd->bAppsLight = yw_win_is_apps_light();

  yw__win_register_classes(hInst);

  pstWnd->hwndCand = CreateWindowExW(dwEx, YW__CAND_WND_CLASS, L"", WS_POPUP, 0, 0, 1, 1, NULL,
                                     NULL, hInst, pstWnd);
  pstWnd->hwndCapsule = CreateWindowExW(dwEx | WS_EX_TRANSPARENT, YW__CAP_WND_CLASS, L"", WS_POPUP,
                                        0, 0, 1, 1, NULL, NULL, hInst, pstWnd);
  if (NULL == pstWnd->hwndCand)
  {
    yw_win_cand_wnd_destroy(pstWnd);
    return NULL;
  }
  return pstWnd;
}

void yw_win_cand_wnd_destroy(dm_io yw_win_cand_wnd_t *pstWnd)
{
  if (NULL == pstWnd)
  {
    return;
  }
  if (NULL != pstWnd->hwndCapsule)
  {
    (void)KillTimer(pstWnd->hwndCapsule, YW__CAP_TIMER_ID);
    (void)DestroyWindow(pstWnd->hwndCapsule);
    pstWnd->hwndCapsule = NULL;
  }
  if (NULL != pstWnd->hwndCand)
  {
    (void)DestroyWindow(pstWnd->hwndCand);
    pstWnd->hwndCand = NULL;
  }
  free(pstWnd);
  return;
}

HWND yw_win_cand_wnd_wake_hwnd(dm_in const yw_win_cand_wnd_t *pstWnd)
{
  return (NULL != pstWnd) ? pstWnd->hwndCand : NULL;
}

void yw_win_cand_wnd_show_page(dm_io yw_win_cand_wnd_t *pstWnd,
                               dm_in const yw_shell_p1_cand_page_st *pstPage, dm_in POINT ptCaret)
{
  if ((NULL == pstWnd) || (NULL == pstWnd->hwndCand))
  {
    return;
  }
  if ((NULL == pstPage) || (0u != pstPage->u8ClearCand) || (0u == pstPage->u8Count))
  {
    yw_win_cand_wnd_hide(pstWnd);
    return;
  }
  if (0 == pstWnd->bHasAnchor)
  {
    pstWnd->ptAnchor = ptCaret;
    pstWnd->bHasAnchor = 1;
    pstWnd->bAppsLight = yw_win_is_apps_light();
  }
  pstWnd->stPage = *pstPage;
  pstWnd->iHoverIdx = -1;
  pstWnd->ptLastCaret = ptCaret;
  yw__cand_render_layered(pstWnd, 1);
  return;
}

void yw_win_cand_wnd_hide(dm_io yw_win_cand_wnd_t *pstWnd)
{
  if ((NULL == pstWnd) || (NULL == pstWnd->hwndCand))
  {
    return;
  }
  pstWnd->stPage.u8Count = 0u;
  pstWnd->iHoverIdx = -1;
  pstWnd->bTrackingMouse = 0;
  pstWnd->bHasAnchor = 0;
  pstWnd->bCandVisible = 0;
  (void)ShowWindow(pstWnd->hwndCand, SW_HIDE);
  return;
}

void yw_win_cand_wnd_show_capsule(dm_io yw_win_cand_wnd_t *pstWnd, dm_in uint8 u8Lang,
                                  dm_in POINT ptCaret)
{
  if ((NULL == pstWnd) || (NULL == pstWnd->hwndCapsule))
  {
    return;
  }
  pstWnd->u8CapLang = u8Lang;
  pstWnd->ptCapCaret = ptCaret;
  pstWnd->bAppsLight = yw_win_is_apps_light();
  yw__cap_render_layered(pstWnd);
  (void)SetTimer(pstWnd->hwndCapsule, YW__CAP_TIMER_ID, YW__CAP_DURATION_MS, NULL);
  return;
}
