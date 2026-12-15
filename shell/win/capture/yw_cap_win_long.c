/**
 ******************************************************************************
 * @file    yw_cap_win_long.c
 * @brief   Windows 长截屏子系统（镂空遮罩 + 宣纸白侧栏 + 滚轮自动拼接 + Esc 热键）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_cap_win_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct yw__cap_export_ctx
{
  uint8 *pu8Bgra;
  uint32 u32W, u32MaxH;
} yw__cap_export_ctx_st;

static int yw__cap_stitch_row_to_bgra(dm_in uint32 u32RowY, dm_in const uint8 *pu8RgbaRow,
                                      dm_in uint32 u32W, dm_io void *pvUser)
{
  yw__cap_export_ctx_st *pCtx = (yw__cap_export_ctx_st *)pvUser;
  if ((NULL == pCtx) || (u32RowY >= pCtx->u32MaxH) || (u32W != pCtx->u32W)) return DM_RANGE;
  yw_cap_rgba_to_bgra(pu8RgbaRow, u32W, 1u, u32W * 4u,
                      pCtx->pu8Bgra + ((size_t)u32RowY * (size_t)u32W * 4u));
  return DM_SUCCESS;
}

void yw_cap_long_destroy_windows(dm_io yw_cap_win_plat_st *pP)
{
  if (NULL != pP->hwndLongPanel)
  {
    HWND hPan = pP->hwndLongPanel;
    pP->hwndLongPanel = NULL;
    if (0 != pP->bLongEscReg)
    {
      (void)UnregisterHotKey(hPan, YW__LONG_HK_ESC);
      pP->bLongEscReg = 0;
    }
    (void)KillTimer(hPan, YW__CAP_LONG_TIMER_ID);
    (void)DestroyWindow(hPan);
  }
  if (NULL != pP->hwndLongFrame)
  {
    HWND hFr = pP->hwndLongFrame;
    pP->hwndLongFrame = NULL;
    (void)DestroyWindow(hFr);
  }
  if (NULL != pP->hbmLongTail)
  {
    (void)DeleteObject(pP->hbmLongTail);
    pP->hbmLongTail = NULL;
  }
  pP->i32LongTailW = 0;
  pP->i32LongTailH = 0;
  pP->bLongRunning = 0;
  pP->bLongLost = 0;
  pP->bLongEscReg = 0;
  pP->bLongEscDown = 0;
  pP->eLongDrive = YW_LDRIVE_MANUAL;
  if (NULL != pP->pstStitch)
  {
    yw_stitch_destroy(pP->pstStitch);
    pP->pstStitch = NULL;
  }
}

static void yw__cap_long_refresh_tail(dm_io yw_cap_win_plat_st *pP)
{
  yw_stitch_info_st stInfo;
  uint32 uMaxR = 0u, uRows = 0u;
  uint8 *pu8Bits = NULL;
  HBITMAP hbm = NULL;
  yw__cap_export_ctx_st stCtx;
  if (NULL == pP->pstStitch) return;
  yw_stitch_get_info(pP->pstStitch, &stInfo);
  if ((0u == stInfo.u32Width) || (0u == stInfo.u32TotalHeight)) return;
  uMaxR = (stInfo.u32Width * 2u > 240u) ? (stInfo.u32Width * 2u) : 240u;
  uRows = (stInfo.u32TotalHeight < uMaxR) ? stInfo.u32TotalHeight : uMaxR;
  hbm = yw_cap_create_dib32((int32)stInfo.u32Width, (int32)uRows, &pu8Bits);
  if ((NULL == hbm) || (NULL == pu8Bits)) return;
  stCtx.pu8Bgra = pu8Bits;
  stCtx.u32W = stInfo.u32Width;
  stCtx.u32MaxH = uRows;
  if (DM_SUCCESS == yw_stitch_export_tail(pP->pstStitch, uRows, yw__cap_stitch_row_to_bgra, &stCtx))
  {
    if (NULL != pP->hbmLongTail) (void)DeleteObject(pP->hbmLongTail);
    pP->hbmLongTail = hbm;
    pP->i32LongTailW = (int32)stInfo.u32Width;
    pP->i32LongTailH = (int32)uRows;
  }
  else
  {
    (void)DeleteObject(hbm);
  }
}

static void yw__cap_long_set_drive(dm_io yw_cap_win_plat_st *pP, dm_in yw_cap_long_drive_et eMode)
{
  pP->eLongDrive = eMode;
  pP->u32LongIdleTicks = 0u;
  pP->u32LongWrongTicks = 0u;
  pP->u32LongSeekTicks = 0u;
  if (YW_LDRIVE_MANUAL != eMode) pP->bLongLost = 0;
  if (NULL != pP->hwndLongPanel) (void)InvalidateRect(pP->hwndLongPanel, NULL, FALSE);
}

static void yw__cap_long_wheel(dm_in int32 i32Dir, dm_in int32 i32Clicks)
{
  INPUT stIn;
  memset(&stIn, 0, sizeof(stIn));
  stIn.type = INPUT_MOUSE;
  stIn.mi.dwFlags = MOUSEEVENTF_WHEEL;
  stIn.mi.mouseData = (DWORD)(i32Dir * WHEEL_DELTA * i32Clicks);
  (void)SendInput(1u, &stIn, (int)sizeof(stIn));
}

static void yw__cap_long_finish(dm_io yw_cap_win_plat_st *pP, dm_in int bSave)
{
  yw_stitch_info_st stInfo;
  char acPath[YW_CAP_PATH_MAX] = {0};
  if (NULL == pP->pstStitch)
  {
    yw_cap_win_close_overlay(pP, 0u, 0, NULL);
    return;
  }
  if (NULL != pP->hwndLongPanel)
  {
    if (0 != pP->bLongEscReg)
    {
      (void)UnregisterHotKey(pP->hwndLongPanel, YW__LONG_HK_ESC);
      pP->bLongEscReg = 0;
    }
    (void)KillTimer(pP->hwndLongPanel, YW__CAP_LONG_TIMER_ID);
  }
  yw_stitch_get_info(pP->pstStitch, &stInfo);
  if ((stInfo.u32Width > 0u) && (stInfo.u32TotalHeight > 0u))
  {
    uint8 *pu8Bgra = (uint8 *)malloc((size_t)stInfo.u32Width * (size_t)stInfo.u32TotalHeight * 4u);
    if (NULL != pu8Bgra)
    {
      yw__cap_export_ctx_st stCtx = {pu8Bgra, stInfo.u32Width, stInfo.u32TotalHeight};
      if (DM_SUCCESS == yw_stitch_export_rows(pP->pstStitch, yw__cap_stitch_row_to_bgra, &stCtx))
      {
        if (0 != bSave)
        {
          (void)yw_cap_save_bgra_png(pu8Bgra, (int32)stInfo.u32Width, (int32)stInfo.u32TotalHeight,
                                     pP->acSaveDir, acPath, sizeof(acPath));
        }
        (void)yw_cap_copy_bgra_clipboard(pP->hwndHost, pu8Bgra, (int32)stInfo.u32Width,
                                         (int32)stInfo.u32TotalHeight);
      }
      free(pu8Bgra);
    }
  }
  yw_cap_win_close_overlay(pP, (uint8)((0 != bSave) ? YW_CAP_EV_SAVED : YW_CAP_EV_COPIED), 0,
                           acPath);
}

static void yw__cap_long_step(dm_io yw_cap_win_plat_st *pP)
{
  int32 iW = pP->rcLongSelScr.right - pP->rcLongSelScr.left;
  int32 iH = pP->rcLongSelScr.bottom - pP->rcLongSelScr.top;
  HBITMAP hbm = NULL;
  uint8 *pu8Bgra = NULL, *pu8Rgba = NULL;
  HDC hScr = NULL, hMem = NULL;
  HGDIOBJ hOld = NULL;
  yw_stitch_frame_st stFr;
  yw_stitch_step_et eStep = YW_STITCH_SAME;
  uint32 u32Delta = 0u;
  yw_stitch_info_st stInfo;

  if ((0 == pP->bLongRunning) || (NULL == pP->pstStitch) || (iW < 16) || (iH < 16)) return;
  hbm = yw_cap_create_dib32(iW, iH, &pu8Bgra);
  pu8Rgba = (NULL != hbm) ? (uint8 *)malloc((size_t)iW * (size_t)iH * 4u) : NULL;
  if ((NULL == hbm) || (NULL == pu8Bgra) || (NULL == pu8Rgba))
  {
    free(pu8Rgba);
    if (NULL != hbm) (void)DeleteObject(hbm);
    return;
  }
  hScr = GetDC(NULL);
  hMem = CreateCompatibleDC(hScr);
  hOld = SelectObject(hMem, hbm);
  (void)BitBlt(hMem, 0, 0, iW, iH, hScr, pP->rcLongSelScr.left, pP->rcLongSelScr.top,
               SRCCOPY | CAPTUREBLT);
  (void)SelectObject(hMem, hOld);
  (void)DeleteDC(hMem);
  if (NULL != hScr) (void)ReleaseDC(NULL, hScr);

  yw_cap_bgra_to_rgba(pu8Bgra, (uint32)iW, (uint32)iH, (uint32)iW * 4u, pu8Rgba);
  stFr.pu8Rgba = pu8Rgba;
  stFr.u32Width = (uint32)iW;
  stFr.u32Height = (uint32)iH;
  stFr.u32Stride = (uint32)iW * 4u;
  eStep = yw_stitch_add_frame(pP->pstStitch, &stFr, &u32Delta);
  yw_stitch_get_info(pP->pstStitch, &stInfo);
  free(pu8Rgba);
  (void)DeleteObject(hbm);

  pP->bLongLost = (YW_STITCH_LOST == eStep) ? 1 : 0;
  if (YW_STITCH_FIRST == eStep)
    yw__cap_long_refresh_tail(pP);
  else if (YW_STITCH_ADDED == eStep)
  {
    (void)_snwprintf(pP->awLongStatus, 128, L"已接 %u px（%ls）", (unsigned int)stInfo.u32TotalHeight,
                     (0 != stInfo.bNarrowed) ? L"中间滚栏" : L"滚轮滚动");
    pP->awLongStatus[127] = L'\0';
    yw__cap_long_refresh_tail(pP);
    pP->u32LongIdleTicks = 0u;
    pP->u32LongWrongTicks = 0u;
  }
  else if (YW_STITCH_SAME == eStep)
    pP->u32LongIdleTicks++;
  else if (YW_STITCH_ABOVE == eStep)
  {
    (void)lstrcpynW(pP->awLongStatus, L"已滚回断点上方，继续向下滚即可续接", 128);
    pP->u32LongWrongTicks++;
  }
  else if ((YW_STITCH_LOST == eStep) && (YW_LDRIVE_SEEK != pP->eLongDrive))
    (void)lstrcpynW(pP->awLongStatus, L"滚得太快没对上，可往回滚或点“回到断点”", 128);
  else if (YW_STITCH_FULL == eStep)
  {
    (void)_snwprintf(pP->awLongStatus, 128, L"已达限高 %u px，请点“完成”",
                     (unsigned int)stInfo.u32MaxAllowedHeight);
    pP->awLongStatus[127] = L'\0';
    yw__cap_long_set_drive(pP, YW_LDRIVE_MANUAL);
  }

  if (YW_LDRIVE_MANUAL != pP->eLongDrive)
  {
    POINT ptCur;
    (void)GetCursorPos(&ptCur);
    if (!PtInRect(&pP->rcLongSelScr, ptCur))
    {
      (void)lstrcpynW(pP->awLongStatus, L"鼠标移出选区，已停止自动滚动", 128);
      yw__cap_long_set_drive(pP, YW_LDRIVE_MANUAL);
    }
    else if (YW_LDRIVE_AUTO == pP->eLongDrive)
    {
      if (YW_STITCH_LOST == eStep)
      {
        (void)lstrcpynW(pP->awLongStatus, L"没对上，已停滚，可点“回到断点”", 128);
        yw__cap_long_set_drive(pP, YW_LDRIVE_MANUAL);
        pP->bLongLost = 1;
      }
      else
      {
        if (pP->u32LongWrongTicks >= 3u)
        {
          pP->i32LongScrollDir = -pP->i32LongScrollDir;
          pP->u32LongWrongTicks = 0u;
        }
        if (pP->u32LongIdleTicks >= 8u)
        {
          (void)lstrcpynW(pP->awLongStatus, L"已滚到底，请点“完成”", 128);
          yw__cap_long_set_drive(pP, YW_LDRIVE_MANUAL);
        }
        else
        {
          yw__cap_long_wheel(pP->i32LongScrollDir, 2);
        }
      }
    }
    else if (YW_STITCH_LOST == eStep)
    {
      if (++pP->u32LongSeekTicks > 80u)
      {
        (void)lstrcpynW(pP->awLongStatus, L"未找到断点，请手动往回滚", 128);
        yw__cap_long_set_drive(pP, YW_LDRIVE_MANUAL);
        pP->bLongLost = 1;
      }
      else
      {
        yw__cap_long_wheel(-pP->i32LongScrollDir, 2);
      }
    }
    else
    {
      (void)lstrcpynW(pP->awLongStatus, L"已回到断点，继续向下滚或点“自动滚动”", 128);
      yw__cap_long_set_drive(pP, YW_LDRIVE_MANUAL);
    }
  }
  if (NULL != pP->hwndLongPanel) (void)InvalidateRect(pP->hwndLongPanel, NULL, FALSE);
}

static void yw__cap_long_paint_panel(dm_io HWND hwnd, dm_io yw_cap_win_plat_st *pP)
{
  PAINTSTRUCT stPs;
  HDC hdc = BeginPaint(hwnd, &stPs), hBuf = NULL;
  RECT rc;
  HBITMAP hbm = NULL;
  HGDIOBJ hOldBmp = NULL, hOldF = NULL;
  HFONT hFS = NULL, hFB = NULL;
  int32 iDpi = pP->i32LongDpi, iW = 0, iH = 0;

  (void)GetClientRect(hwnd, &rc);
  iW = rc.right - rc.left;
  iH = rc.bottom - rc.top;
  if ((iW <= 0) || (iH <= 0))
  {
    (void)EndPaint(hwnd, &stPs);
    return;
  }
  hbm = yw_cap_create_dib32(iW, iH, NULL);
  hBuf = CreateCompatibleDC(hdc);
  if ((NULL == hbm) || (NULL == hBuf))
  {
    if (NULL != hbm) (void)DeleteObject(hbm);
    if (NULL != hBuf) (void)DeleteDC(hBuf);
    (void)EndPaint(hwnd, &stPs);
    return;
  }
  hOldBmp = SelectObject(hBuf, hbm);

  {
    HBRUSH hBg = CreateSolidBrush(RGB(0xFA, 0xF9, 0xF6));
    (void)FillRect(hBuf, &rc, hBg);
    (void)DeleteObject(hBg);
  }
  yw_cap_gfx_stroke_rrect(hBuf, &rc, (float)yw_cap_win_scale(10, iDpi), 1.0f,
                          YW_ARGB(255u, 0xDCu, 0xDAu, 0xD4u));
  yw_cap_gfx_fill_rrect(hBuf, &pP->rcLongPreview, (float)yw_cap_win_scale(4, iDpi),
                        YW_ARGB(255u, 0xEDu, 0xEDu, 0xEDu));

  if ((NULL != pP->hbmLongTail) && (pP->i32LongTailW > 0) && (pP->i32LongTailH > 0))
  {
    int32 iPw = pP->rcLongPreview.right - pP->rcLongPreview.left;
    int32 iPh = pP->rcLongPreview.bottom - pP->rcLongPreview.top;
    int32 iScH = (int32)(((int64)pP->i32LongTailH * (int64)iPw) / (int64)pP->i32LongTailW);
    int32 iDrH = (iScH < iPh) ? iScH : iPh;
    int32 iSrcH = (iScH <= iPh)
                      ? pP->i32LongTailH
                      : (int32)(((int64)iPh * (int64)pP->i32LongTailW) / (int64)iPw);
    int32 iSrcY = (pP->i32LongTailH > iSrcH) ? (pP->i32LongTailH - iSrcH) : 0;
    HDC hTDc = CreateCompatibleDC(hBuf);
    HGDIOBJ hOldT = SelectObject(hTDc, pP->hbmLongTail);
    (void)SetStretchBltMode(hBuf, HALFTONE);
    (void)SetBrushOrgEx(hBuf, 0, 0, NULL);
    (void)StretchBlt(hBuf, pP->rcLongPreview.left, pP->rcLongPreview.top, iPw, iDrH, hTDc, 0, iSrcY,
                     pP->i32LongTailW, (iSrcH > 0) ? iSrcH : 1, SRCCOPY);
    (void)SelectObject(hTDc, hOldT);
    (void)DeleteDC(hTDc);
  }

  (void)SetBkMode(hBuf, TRANSPARENT);
  hFS = yw_cap_gfx_font(yw_cap_win_scale(12, iDpi), FW_NORMAL);
  hOldF = SelectObject(hBuf, hFS);
  (void)SetTextColor(hBuf, RGB(0x38, 0x38, 0x38));
  {
    RECT rcS = pP->rcLongStatus;
    (void)DrawTextW(hBuf, pP->awLongStatus, -1, &rcS, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
  }
  (void)SelectObject(hBuf, hOldF);
  (void)DeleteObject(hFS);

  hFB = yw_cap_gfx_font(yw_cap_win_scale(12, iDpi), FW_MEDIUM);
  hOldF = SelectObject(hBuf, hFB);
  {
    float fBtnR = (float)yw_cap_win_scale(6, iDpi);
    yw_cap_gfx_draw_panel_btn(hBuf, &pP->rcLongAutoBtn,
                              (YW_LDRIVE_AUTO == pP->eLongDrive) ? L"停止滚动" : L"自动滚动", 0,
                              (1 == pP->i32LongHoverBtn), fBtnR);
    if ((0 != pP->bLongLost) && (YW_LDRIVE_MANUAL == pP->eLongDrive))
    {
      yw_cap_gfx_draw_panel_btn(hBuf, &pP->rcLongBackBtn, L"回到断点", 0,
                                (2 == pP->i32LongHoverBtn), fBtnR);
    }
    yw_cap_gfx_draw_panel_btn(hBuf, &pP->rcLongCancelBtn, L"取消", 0, (3 == pP->i32LongHoverBtn),
                              fBtnR);
    yw_cap_gfx_draw_panel_btn(hBuf, &pP->rcLongSaveBtn, L"保存", 0, (4 == pP->i32LongHoverBtn),
                              fBtnR);
    yw_cap_gfx_draw_panel_btn(hBuf, &pP->rcLongDoneBtn, L"完成", 1, (5 == pP->i32LongHoverBtn),
                              fBtnR);
  }
  (void)SelectObject(hBuf, hOldF);
  (void)DeleteObject(hFB);

  (void)BitBlt(hdc, 0, 0, iW, iH, hBuf, 0, 0, SRCCOPY);
  (void)SelectObject(hBuf, hOldBmp);
  (void)DeleteDC(hBuf);
  (void)DeleteObject(hbm);
  (void)EndPaint(hwnd, &stPs);
}

static int32 yw__cap_long_hit_btn(dm_in const yw_cap_win_plat_st *pP, dm_in POINT pt)
{
  if (PtInRect(&pP->rcLongAutoBtn, pt)) return 1;
  if ((0 != pP->bLongLost) && (YW_LDRIVE_MANUAL == pP->eLongDrive) &&
      PtInRect(&pP->rcLongBackBtn, pt))
    return 2;
  if (PtInRect(&pP->rcLongCancelBtn, pt)) return 3;
  if (PtInRect(&pP->rcLongSaveBtn, pt)) return 4;
  if (PtInRect(&pP->rcLongDoneBtn, pt)) return 5;
  return 0;
}

LRESULT CALLBACK yw_cap_long_frame_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  if (WM_NCHITTEST == uMsg) return HTTRANSPARENT;
  return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

LRESULT CALLBACK yw_cap_long_panel_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  yw_cap_win_plat_st *pP = (yw_cap_win_plat_st *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
  if (WM_NCCREATE == uMsg)
  {
    (void)SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW *)lParam)->lpCreateParams);
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
  }
  if (NULL == pP) return DefWindowProcW(hwnd, uMsg, wParam, lParam);
  switch (uMsg)
  {
  case WM_PAINT:
    yw__cap_long_paint_panel(hwnd, pP);
    return 0;
  case WM_HOTKEY:
    if (YW__LONG_HK_ESC == (int)wParam) yw_cap_win_close_overlay(pP, 0u, 0, NULL);
    return 0;
  case WM_TIMER:
    if (YW__CAP_LONG_TIMER_ID == wParam)
    {
      int bEsc = (0 != (GetAsyncKeyState(VK_ESCAPE) & 0x8000)) ? 1 : 0;
      if ((0 == pP->bLongEscReg) && (0 != bEsc) && (0 == pP->bLongEscDown))
      {
        yw_cap_win_close_overlay(pP, 0u, 0, NULL);
        return 0;
      }
      pP->bLongEscDown = bEsc;
      yw__cap_long_step(pP);
    }
    return 0;
  case WM_MOUSEMOVE:
  {
    POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    int32 iHit = yw__cap_long_hit_btn(pP, pt);
    if (iHit != pP->i32LongHoverBtn)
    {
      pP->i32LongHoverBtn = iHit;
      (void)InvalidateRect(hwnd, NULL, FALSE);
    }
    return 0;
  }
  case WM_SETCURSOR:
    (void)SetCursor(LoadCursorW(NULL, (pP->i32LongHoverBtn > 0) ? IDC_HAND : IDC_ARROW));
    return TRUE;
  case WM_MOUSEACTIVATE:
    return MA_NOACTIVATE;
  case WM_LBUTTONDOWN:
  {
    POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    int32 iHit = yw__cap_long_hit_btn(pP, pt);
    if (1 == iHit)
    {
      if (YW_LDRIVE_AUTO == pP->eLongDrive)
      {
        (void)lstrcpynW(pP->awLongStatus, L"已停止自动滚动", 128);
        yw__cap_long_set_drive(pP, YW_LDRIVE_MANUAL);
      }
      else
      {
        (void)SetCursorPos((pP->rcLongSelScr.left + pP->rcLongSelScr.right) / 2,
                           (pP->rcLongSelScr.top + pP->rcLongSelScr.bottom) / 2);
        pP->i32LongScrollDir = -1;
        (void)lstrcpynW(pP->awLongStatus, L"正在自动向下滚动…", 128);
        yw__cap_long_set_drive(pP, YW_LDRIVE_AUTO);
      }
    }
    else if (2 == iHit)
    {
      (void)SetCursorPos((pP->rcLongSelScr.left + pP->rcLongSelScr.right) / 2,
                         (pP->rcLongSelScr.top + pP->rcLongSelScr.bottom) / 2);
      (void)lstrcpynW(pP->awLongStatus, L"正在往回寻找断点…", 128);
      yw__cap_long_set_drive(pP, YW_LDRIVE_SEEK);
    }
    else if (3 == iHit) yw_cap_win_close_overlay(pP, 0u, 0, NULL);
    else if (4 == iHit) yw__cap_long_finish(pP, 1);
    else if (5 == iHit) yw__cap_long_finish(pP, 0);
    return 0;
  }
  case WM_KEYDOWN:
    if (VK_ESCAPE == wParam) { yw_cap_win_close_overlay(pP, 0u, 0, NULL); return 0; }
    if (VK_RETURN == wParam) { yw__cap_long_finish(pP, 0); return 0; }
    break;
  case WM_DESTROY:
    if (0 != pP->bLongEscReg)
    {
      (void)UnregisterHotKey(hwnd, YW__LONG_HK_ESC);
      pP->bLongEscReg = 0;
    }
    return 0;
  default:
    break;
  }
  return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

void yw_cap_long_start(dm_io yw_cap_win_plat_st *pP)
{
  POINT ptCenter;
  RECT rcMonClient, rcRawSel;
  int32 iDpi = 96, iPw = 0, iPreH = 0, iPh = 0, iPx = 0, iPy = 0, y1 = 0, y2 = 0, hBtn = 0;
  DWORD dwCorner = YW__DWMWCP_ROUND;
  HRGN hRgn = NULL;

  yw_cap_win_commit_text_edit(pP, 0);
  yw_cap_win_ocr_off(pP);
  if ((0 == pP->bHasSel) || (0 != pP->bLongRunning) || (DM_SUCCESS != yw_stitch_create(&pP->pstStitch)))
    return;
  ptCenter.x = (pP->rcSel.left + pP->rcSel.right) / 2;
  ptCenter.y = (pP->rcSel.top + pP->rcSel.bottom) / 2;
  yw_cap_win_mon_for_client_pt(pP, ptCenter, &rcMonClient, &iDpi);
  pP->i32LongDpi = iDpi;
  SetRect(&rcRawSel, pP->rcSel.left + pP->i32VirtX, pP->rcSel.top + pP->i32VirtY,
          pP->rcSel.right + pP->i32VirtX, pP->rcSel.bottom + pP->i32VirtY);
  SetRect(&pP->rcLongMonScr, rcMonClient.left + pP->i32VirtX, rcMonClient.top + pP->i32VirtY,
          rcMonClient.right + pP->i32VirtX, rcMonClient.bottom + pP->i32VirtY);
  if (!IntersectRect(&pP->rcLongSelScr, &rcRawSel, &pP->rcLongMonScr)) pP->rcLongSelScr = rcRawSel;

  pP->bLongRunning = 1;
  pP->eLongDrive = YW_LDRIVE_MANUAL;
  pP->i32LongScrollDir = -1;
  pP->u32LongIdleTicks = 0u;
  pP->u32LongWrongTicks = 0u;
  pP->u32LongSeekTicks = 0u;
  pP->bLongLost = 0;
  pP->i32LongHoverBtn = 0;
  pP->bLongEscReg = 0;
  pP->bLongEscDown = (0 != (GetAsyncKeyState(VK_ESCAPE) & 0x8000)) ? 1 : 0;
  (void)lstrcpynW(pP->awLongStatus, L"在框内向下滚动页面，自动拼接长图", 128);

  if (NULL != pP->hwndOverlay)
  {
    (void)KillTimer(pP->hwndOverlay, YW__CAP_TIP_TIMER_ID);
    (void)KillTimer(pP->hwndOverlay, YW__CAP_TOAST_TIMER_ID);
    (void)ShowWindow(pP->hwndOverlay, SW_HIDE);
  }
  pP->hwndLongFrame = CreateWindowExW(
      WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
      YW__CAP_LONG_FRAME_CLS, L"YiweiLongFrame", WS_POPUP | WS_VISIBLE, pP->rcLongMonScr.left,
      pP->rcLongMonScr.top, pP->rcLongMonScr.right - pP->rcLongMonScr.left,
      pP->rcLongMonScr.bottom - pP->rcLongMonScr.top, NULL, NULL, pP->hInst, pP);
  if (NULL != pP->hwndLongFrame)
  {
    (void)SetWindowDisplayAffinity(pP->hwndLongFrame, YW__WDA_EXCLUDEFROMCAPTURE);
    yw_cap_gfx_update_long_cutout(pP->hwndLongFrame, &pP->rcLongMonScr, &pP->rcLongSelScr,
                                  yw_cap_win_scale(2, iDpi));
  }

  iPw = yw_cap_win_scale(200, iDpi);
  iPreH = (pP->rcLongSelScr.bottom - pP->rcLongSelScr.top) - yw_cap_win_scale(136, iDpi);
  if (iPreH < yw_cap_win_scale(120, iDpi)) iPreH = yw_cap_win_scale(120, iDpi);
  if (iPreH > yw_cap_win_scale(360, iDpi)) iPreH = yw_cap_win_scale(360, iDpi);
  iPh = iPreH + yw_cap_win_scale(136, iDpi);
  iPx = pP->rcLongSelScr.right + yw_cap_win_scale(12, iDpi);
  if ((iPx + iPw) > (pP->rcLongMonScr.right - yw_cap_win_scale(4, iDpi)))
    iPx = pP->rcLongSelScr.left - yw_cap_win_scale(12, iDpi) - iPw;
  if (iPx < (pP->rcLongMonScr.left + yw_cap_win_scale(4, iDpi)))
    iPx = pP->rcLongSelScr.right - iPw - yw_cap_win_scale(8, iDpi);
  iPy = pP->rcLongSelScr.top;
  if ((iPy + iPh) > (pP->rcLongMonScr.bottom - yw_cap_win_scale(4, iDpi)))
    iPy = pP->rcLongMonScr.bottom - iPh - yw_cap_win_scale(4, iDpi);
  if (iPy < (pP->rcLongMonScr.top + yw_cap_win_scale(4, iDpi)))
    iPy = pP->rcLongMonScr.top + yw_cap_win_scale(4, iDpi);

  SetRect(&pP->rcLongPreview, yw_cap_win_scale(10, iDpi), yw_cap_win_scale(10, iDpi),
          iPw - yw_cap_win_scale(10, iDpi), yw_cap_win_scale(10, iDpi) + iPreH);
  SetRect(&pP->rcLongStatus, yw_cap_win_scale(10, iDpi),
          pP->rcLongPreview.bottom + yw_cap_win_scale(8, iDpi), iPw - yw_cap_win_scale(10, iDpi),
          iPh - yw_cap_win_scale(70, iDpi));
  y1 = iPh - yw_cap_win_scale(66, iDpi);
  y2 = iPh - yw_cap_win_scale(34, iDpi);
  hBtn = yw_cap_win_scale(26, iDpi);
  SetRect(&pP->rcLongAutoBtn, yw_cap_win_scale(8, iDpi), y1, yw_cap_win_scale(96, iDpi), y1 + hBtn);
  SetRect(&pP->rcLongBackBtn, yw_cap_win_scale(104, iDpi), y1, iPw - yw_cap_win_scale(8, iDpi),
          y1 + hBtn);
  SetRect(&pP->rcLongCancelBtn, yw_cap_win_scale(8, iDpi), y2, yw_cap_win_scale(64, iDpi),
          y2 + hBtn);
  SetRect(&pP->rcLongSaveBtn, yw_cap_win_scale(70, iDpi), y2, yw_cap_win_scale(126, iDpi),
          y2 + hBtn);
  SetRect(&pP->rcLongDoneBtn, yw_cap_win_scale(132, iDpi), y2, iPw - yw_cap_win_scale(8, iDpi),
          y2 + hBtn);

  pP->hwndLongPanel = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                      YW__CAP_LONG_PANEL_CLS, L"YiweiLongPanel",
                                      WS_POPUP | WS_VISIBLE, iPx, iPy, iPw, iPh, NULL, NULL,
                                      pP->hInst, pP);
  if (NULL != pP->hwndLongPanel)
  {
    int32 iR2 = yw_cap_win_scale(20, iDpi);
    (void)SetWindowDisplayAffinity(pP->hwndLongPanel, YW__WDA_EXCLUDEFROMCAPTURE);
    (void)DwmSetWindowAttribute(pP->hwndLongPanel, YW__DWMWA_CORNER_PREF, &dwCorner,
                                sizeof(dwCorner));
    hRgn = CreateRoundRectRgn(0, 0, iPw + 1, iPh + 1, iR2, iR2);
    if ((NULL != hRgn) && (0 == SetWindowRgn(pP->hwndLongPanel, hRgn, TRUE)))
    {
      (void)DeleteObject(hRgn);
    }
    pP->bLongEscReg =
        (0 != RegisterHotKey(pP->hwndLongPanel, YW__LONG_HK_ESC, 0u, VK_ESCAPE)) ? 1 : 0;
    if ((NULL != pP->hwndPrevFg) && IsWindow(pP->hwndPrevFg))
      (void)SetForegroundWindow(pP->hwndPrevFg);
    yw__cap_long_step(pP);
    (void)SetTimer(pP->hwndLongPanel, YW__CAP_LONG_TIMER_ID, YW__CAP_LONG_TICK_MS, NULL);
  }
  else
  {
    yw_cap_win_close_overlay(pP, 0u, DM_IO, NULL);
  }
}
