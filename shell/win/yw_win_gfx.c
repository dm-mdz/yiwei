/**
 ******************************************************************************
 * @file    yw_win_gfx.c
 * @brief   Windows 32bpp 预乘 BGRA 软件抗锯齿绘制原语实现（纯 user32/gdi32）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_win_gfx.h"

#include <math.h>
#include <string.h>
#include <wchar.h>

static uint8 yw__gfx_clamp_u8(dm_in float fVal, dm_in uint8 u8Max)
{
  int iV = (int)(fVal + 0.5f);
  if (iV < 0)
  {
    return 0u;
  }
  if (iV > (int)u8Max)
  {
    return u8Max;
  }
  return (uint8)iV;
}

int yw_gfx_surface_init(dm_out yw_gfx_surface_st *pstSurf, dm_in HDC hScreen, dm_in int iW,
                        dm_in int iH)
{
  BITMAPINFO stBi;
  void *pvBits = NULL;

  if (NULL == pstSurf)
  {
    return 0;
  }
  memset(pstSurf, 0, sizeof(*pstSurf));
  if ((NULL == hScreen) || (iW <= 0) || (iH <= 0))
  {
    return 0;
  }
  memset(&stBi, 0, sizeof(stBi));
  stBi.bmiHeader.biSize = (DWORD)sizeof(BITMAPINFOHEADER);
  stBi.bmiHeader.biWidth = iW;
  stBi.bmiHeader.biHeight = -iH;
  stBi.bmiHeader.biPlanes = 1u;
  stBi.bmiHeader.biBitCount = 32u;
  stBi.bmiHeader.biCompression = BI_RGB;

  pstSurf->hDc = CreateCompatibleDC(hScreen);
  pstSurf->hBmp = CreateDIBSection(hScreen, &stBi, DIB_RGB_COLORS, &pvBits, NULL, 0u);
  if ((NULL == pstSurf->hDc) || (NULL == pstSurf->hBmp) || (NULL == pvBits))
  {
    yw_gfx_surface_fini(pstSurf);
    return 0;
  }
  pstSurf->pu8Bits = (uint8 *)pvBits;
  pstSurf->iW = iW;
  pstSurf->iH = iH;
  memset(pstSurf->pu8Bits, 0, (size_t)iW * (size_t)iH * 4u);
  return 1;
}

void yw_gfx_surface_fini(dm_io yw_gfx_surface_st *pstSurf)
{
  if (NULL == pstSurf)
  {
    return;
  }
  if (NULL != pstSurf->hBmp)
  {
    (void)DeleteObject(pstSurf->hBmp);
  }
  if (NULL != pstSurf->hDc)
  {
    (void)DeleteDC(pstSurf->hDc);
  }
  memset(pstSurf, 0, sizeof(*pstSurf));
  return;
}

void yw_gfx_present_layered(dm_in HWND hwnd, dm_in HDC hScreen,
                            dm_in const yw_gfx_surface_st *pstSurf, dm_in POINT ptDst)
{
  POINT ptSrc = {0, 0};
  SIZE szWnd;
  BLENDFUNCTION stBf;
  HGDIOBJ hOld = NULL;

  if ((NULL == hwnd) || (NULL == hScreen) || (NULL == pstSurf) || (NULL == pstSurf->hDc) ||
      (NULL == pstSurf->hBmp))
  {
    return;
  }
  szWnd.cx = pstSurf->iW;
  szWnd.cy = pstSurf->iH;
  memset(&stBf, 0, sizeof(stBf));
  stBf.BlendOp = AC_SRC_OVER;
  stBf.SourceConstantAlpha = 255u;
  stBf.AlphaFormat = AC_SRC_ALPHA;
  hOld = SelectObject(pstSurf->hDc, pstSurf->hBmp);
  (void)UpdateLayeredWindow(hwnd, hScreen, &ptDst, &szWnd, pstSurf->hDc, &ptSrc, 0u, &stBf,
                            ULW_ALPHA);
  (void)SelectObject(pstSurf->hDc, hOld);
  return;
}

void yw_gfx_blend_px(dm_io uint8 *pu8Buf, dm_in int iW, dm_in int iH, dm_in int iX, dm_in int iY,
                     dm_in yw_gfx_rgb_st stCol, dm_in float fAlpha)
{
  uint8 *p = NULL;
  float fA = fAlpha;
  float fInv = 0.0f;
  uint8 u8OutA = 0u;

  if ((NULL == pu8Buf) || (iX < 0) || (iY < 0) || (iX >= iW) || (iY >= iH) || (fA <= 0.002f))
  {
    return;
  }
  if (fA > 1.0f)
  {
    fA = 1.0f;
  }
  p = pu8Buf + ((size_t)iY * (size_t)iW + (size_t)iX) * 4u;
  fInv = 1.0f - fA;
  u8OutA = yw__gfx_clamp_u8((fA + ((float)p[3] / 255.0f) * fInv) * 255.0f, 255u);
  p[0] = yw__gfx_clamp_u8((float)stCol.u8B * fA + (float)p[0] * fInv, u8OutA);
  p[1] = yw__gfx_clamp_u8((float)stCol.u8G * fA + (float)p[1] * fInv, u8OutA);
  p[2] = yw__gfx_clamp_u8((float)stCol.u8R * fA + (float)p[2] * fInv, u8OutA);
  p[3] = u8OutA;
  return;
}

static float yw__gfx_rrect_sdf(dm_in float fPx, dm_in float fPy, dm_in float fL, dm_in float fT,
                               dm_in float fR, dm_in float fB, dm_in float fRad)
{
  float fCx = 0.5f * (fL + fR);
  float fCy = 0.5f * (fT + fB);
  float fHx = 0.5f * (fR - fL) - fRad;
  float fHy = 0.5f * (fB - fT) - fRad;
  float fDx = fabsf(fPx - fCx) - fHx;
  float fDy = fabsf(fPy - fCy) - fHy;
  float fOx = (fDx > 0.0f) ? fDx : 0.0f;
  float fOy = (fDy > 0.0f) ? fDy : 0.0f;
  float fIn = (fDx > fDy) ? fDx : fDy;
  return hypotf(fOx, fOy) + ((fIn < 0.0f) ? fIn : 0.0f) - fRad;
}

void yw_gfx_fill_rrect(dm_io uint8 *pu8Buf, dm_in int iW, dm_in int iH, dm_in RECT rc,
                       dm_in float fRad, dm_in yw_gfx_rgb_st stFill, dm_in float fAlpha,
                       dm_in int bBorder, dm_in yw_gfx_rgb_st stBorder, dm_in float fBorderA)
{
  int iY0 = rc.top - 1;
  int iY1 = rc.bottom + 1;
  int iX0 = rc.left - 1;
  int iX1 = rc.right + 1;
  int iY = 0;
  int iX = 0;

  if (iY0 < 0) iY0 = 0;
  if (iX0 < 0) iX0 = 0;
  if (iY1 >= iH) iY1 = iH - 1;
  if (iX1 >= iW) iX1 = iW - 1;

  for (iY = iY0; iY <= iY1; iY++)
  {
    float fPy = (float)iY + 0.5f;
    for (iX = iX0; iX <= iX1; iX++)
    {
      float fD = yw__gfx_rrect_sdf((float)iX + 0.5f, fPy, (float)rc.left, (float)rc.top,
                                   (float)rc.right, (float)rc.bottom, fRad);
      if (fD < 0.5f)
      {
        float fCov = 0.5f - fD;
        if (fCov > 1.0f) fCov = 1.0f;
        yw_gfx_blend_px(pu8Buf, iW, iH, iX, iY, stFill, fAlpha * fCov);
      }
      if ((0 != bBorder) && (fabsf(fD + 0.5f) < 1.0f))
      {
        float fBc = 1.0f - fabsf(fD + 0.5f);
        yw_gfx_blend_px(pu8Buf, iW, iH, iX, iY, stBorder, fBorderA * fBc);
      }
    }
  }
  return;
}

void yw_gfx_fill_circle(dm_io uint8 *pu8Buf, dm_in int iW, dm_in int iH, dm_in float fCx,
                        dm_in float fCy, dm_in float fRad, dm_in yw_gfx_rgb_st stCol,
                        dm_in float fAlpha)
{
  int iX0 = (int)floorf(fCx - fRad - 1.5f);
  int iX1 = (int)ceilf(fCx + fRad + 1.5f);
  int iY0 = (int)floorf(fCy - fRad - 1.5f);
  int iY1 = (int)ceilf(fCy + fRad + 1.5f);
  int iY = 0;
  int iX = 0;

  for (iY = iY0; iY <= iY1; iY++)
  {
    for (iX = iX0; iX <= iX1; iX++)
    {
      float fCov = fRad + 0.5f - hypotf((float)iX + 0.5f - fCx, (float)iY + 0.5f - fCy);
      if (fCov > 0.0f)
      {
        if (fCov > 1.0f) fCov = 1.0f;
        yw_gfx_blend_px(pu8Buf, iW, iH, iX, iY, stCol, fAlpha * fCov);
      }
    }
  }
  return;
}

void yw_gfx_stroke_ring(dm_io uint8 *pu8Buf, dm_in int iW, dm_in int iH, dm_in float fCx,
                        dm_in float fCy, dm_in float fRad, dm_in float fThick,
                        dm_in yw_gfx_rgb_st stCol, dm_in float fAlpha)
{
  float fHalf = fThick * 0.5f;
  int iX0 = (int)floorf(fCx - fRad - fHalf - 1.5f);
  int iX1 = (int)ceilf(fCx + fRad + fHalf + 1.5f);
  int iY0 = (int)floorf(fCy - fRad - fHalf - 1.5f);
  int iY1 = (int)ceilf(fCy + fRad + fHalf + 1.5f);
  int iY = 0;
  int iX = 0;

  for (iY = iY0; iY <= iY1; iY++)
  {
    for (iX = iX0; iX <= iX1; iX++)
    {
      float fD = fabsf(hypotf((float)iX + 0.5f - fCx, (float)iY + 0.5f - fCy) - fRad);
      float fCov = fHalf + 0.5f - fD;
      if (fCov > 0.0f)
      {
        if (fCov > 1.0f) fCov = 1.0f;
        yw_gfx_blend_px(pu8Buf, iW, iH, iX, iY, stCol, fAlpha * fCov);
      }
    }
  }
  return;
}

void yw_gfx_stroke_seg(dm_io uint8 *pu8Buf, dm_in int iW, dm_in int iH, dm_in float fX0,
                       dm_in float fY0, dm_in float fX1, dm_in float fY1, dm_in float fThick,
                       dm_in yw_gfx_rgb_st stCol, dm_in float fAlpha)
{
  float fHalf = fThick * 0.5f;
  float fDx = fX1 - fX0;
  float fDy = fY1 - fY0;
  float fLen2 = fDx * fDx + fDy * fDy;
  int iMinX = (int)floorf(((fX0 < fX1) ? fX0 : fX1) - fHalf - 1.5f);
  int iMaxX = (int)ceilf(((fX0 > fX1) ? fX0 : fX1) + fHalf + 1.5f);
  int iMinY = (int)floorf(((fY0 < fY1) ? fY0 : fY1) - fHalf - 1.5f);
  int iMaxY = (int)ceilf(((fY0 > fY1) ? fY0 : fY1) + fHalf + 1.5f);
  int iY = 0;
  int iX = 0;

  for (iY = iMinY; iY <= iMaxY; iY++)
  {
    for (iX = iMinX; iX <= iMaxX; iX++)
    {
      float fPx = (float)iX + 0.5f - fX0;
      float fPy = (float)iY + 0.5f - fY0;
      float fT = (fLen2 > 1e-4f) ? ((fPx * fDx + fPy * fDy) / fLen2) : 0.0f;
      float fCov = 0.0f;
      if (fT < 0.0f)
      {
        fT = 0.0f;
      }
      else if (fT > 1.0f)
      {
        fT = 1.0f;
      }
      fCov = fHalf + 0.5f - hypotf(fPx - fT * fDx, fPy - fT * fDy);
      if (fCov > 0.0f)
      {
        if (fCov > 1.0f) fCov = 1.0f;
        yw_gfx_blend_px(pu8Buf, iW, iH, iX, iY, stCol, fAlpha * fCov);
      }
    }
  }
  return;
}

void yw_gfx_draw_shadow(dm_io uint8 *pu8Buf, dm_in int iW, dm_in int iH, dm_in RECT rcBox,
                        dm_in float fRad, dm_in float fOffY, dm_in float fBlur,
                        dm_in float fMaxAlpha)
{
  static const yw_gfx_rgb_st s_stBlack = {0u, 0u, 0u};
  int iPad = (int)ceilf(fBlur) + 1;
  int iY0 = rcBox.top + (int)floorf(fOffY) - iPad;
  int iY1 = rcBox.bottom + (int)ceilf(fOffY) + iPad;
  int iX0 = rcBox.left - iPad;
  int iX1 = rcBox.right + iPad;
  int iY = 0;
  int iX = 0;

  if (fBlur <= 0.5f)
  {
    return;
  }
  if (iY0 < 0) iY0 = 0;
  if (iX0 < 0) iX0 = 0;
  if (iY1 >= iH) iY1 = iH - 1;
  if (iX1 >= iW) iX1 = iW - 1;

  for (iY = iY0; iY <= iY1; iY++)
  {
    float fPy = (float)iY + 0.5f;
    for (iX = iX0; iX <= iX1; iX++)
    {
      float fD = yw__gfx_rrect_sdf((float)iX + 0.5f, fPy, (float)rcBox.left,
                                   (float)rcBox.top + fOffY, (float)rcBox.right,
                                   (float)rcBox.bottom + fOffY, fRad);
      if (fD < fBlur)
      {
        float fA = fMaxAlpha;
        if (fD > 0.0f)
        {
          float fT = 1.0f - (fD / fBlur);
          fA = fMaxAlpha * fT * fT * fT;
        }
        yw_gfx_blend_px(pu8Buf, iW, iH, iX, iY, s_stBlack, fA);
      }
    }
  }
  return;
}

HFONT yw_gfx_create_font(dm_in int iPx, dm_in int iWeight)
{
  int iH = (iPx >= 8) ? iPx : 8;
  return CreateFontW(-iH, 0, 0, 0, iWeight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                     OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                     DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
}

SIZE yw_gfx_measure_text(dm_in HDC hScreen, dm_in const wchar_t *pwText, dm_in int iPx,
                         dm_in int iWeight)
{
  SIZE szOut = {0, 0};
  HFONT hFont = NULL;

  if ((NULL == hScreen) || (NULL == pwText) || (L'\0' == pwText[0]))
  {
    return szOut;
  }
  hFont = yw_gfx_create_font(iPx, iWeight);
  if (NULL != hFont)
  {
    HGDIOBJ hOldF = SelectObject(hScreen, hFont);
    (void)GetTextExtentPoint32W(hScreen, pwText, (int)wcslen(pwText), &szOut);
    (void)SelectObject(hScreen, hOldF);
    (void)DeleteObject(hFont);
  }
  return szOut;
}

void yw_gfx_draw_text_aa(dm_io yw_gfx_surface_st *pstScratch, dm_io uint8 *pu8Dst, dm_in int iDstW,
                         dm_in int iDstH, dm_in int iDstX, dm_in int iDstY, dm_in int iBoxW,
                         dm_in int iBoxH, dm_in HFONT hFont, dm_in const wchar_t *pwText,
                         dm_in int iTextLen, dm_in yw_gfx_rgb_st stCol, dm_in float fAlpha,
                         dm_in UINT uFmt)
{
  RECT rcLoc;
  HGDIOBJ hOldB = NULL;
  HGDIOBJ hOldF = NULL;
  int iY = 0;
  int iX = 0;
  int iScanW = iBoxW;
  int iScanH = iBoxH;

  if ((NULL == pstScratch) || (NULL == pstScratch->pu8Bits) || (NULL == hFont) ||
      (NULL == pwText) || (0 == iTextLen) || (iBoxW <= 0) || (iBoxH <= 0))
  {
    return;
  }
  if (iScanW > pstScratch->iW) iScanW = pstScratch->iW;
  if (iScanH > pstScratch->iH) iScanH = pstScratch->iH;

  for (iY = 0; iY < iScanH; iY++)
  {
    memset(pstScratch->pu8Bits + ((size_t)iY * (size_t)pstScratch->iW) * 4u, 0,
           (size_t)iScanW * 4u);
  }
  rcLoc.left = 0;
  rcLoc.top = 0;
  rcLoc.right = iScanW;
  rcLoc.bottom = iScanH;

  hOldB = SelectObject(pstScratch->hDc, pstScratch->hBmp);
  hOldF = SelectObject(pstScratch->hDc, hFont);
  (void)SetBkMode(pstScratch->hDc, TRANSPARENT);
  (void)SetTextColor(pstScratch->hDc, RGB(255, 255, 255));
  (void)DrawTextW(pstScratch->hDc, pwText, iTextLen, &rcLoc, uFmt | DT_SINGLELINE | DT_NOPREFIX);
  (void)SelectObject(pstScratch->hDc, hOldF);
  (void)SelectObject(pstScratch->hDc, hOldB);

  for (iY = 0; iY < iScanH; iY++)
  {
    const uint8 *pu8Row = pstScratch->pu8Bits + ((size_t)iY * (size_t)pstScratch->iW) * 4u;
    for (iX = 0; iX < iScanW; iX++)
    {
      uint8 u8Cov = pu8Row[(size_t)iX * 4u + 1u];
      if (u8Cov > 0u)
      {
        yw_gfx_blend_px(pu8Dst, iDstW, iDstH, iDstX + iX, iDstY + iY, stCol,
                        fAlpha * ((float)u8Cov / 255.0f));
      }
    }
  }
  return;
}

void yw_gfx_draw_text_aa_once(dm_in HDC hScreen, dm_io uint8 *pu8Dst, dm_in int iDstW,
                              dm_in int iDstH, dm_in RECT rc, dm_in const wchar_t *pwText,
                              dm_in int iPx, dm_in int iWeight, dm_in yw_gfx_rgb_st stCol,
                              dm_in float fAlpha, dm_in UINT uFmt)
{
  int iTw = rc.right - rc.left;
  int iTh = rc.bottom - rc.top;
  yw_gfx_surface_st stScratch;
  HFONT hFont = NULL;

  if ((iTw <= 0) || (iTh <= 0) || (NULL == pwText) || (L'\0' == pwText[0]))
  {
    return;
  }
  if (0 == yw_gfx_surface_init(&stScratch, hScreen, iTw, iTh))
  {
    return;
  }
  hFont = yw_gfx_create_font(iPx, iWeight);
  if (NULL != hFont)
  {
    yw_gfx_draw_text_aa(&stScratch, pu8Dst, iDstW, iDstH, rc.left, rc.top, iTw, iTh, hFont, pwText,
                        -1, stCol, fAlpha, uFmt);
    (void)DeleteObject(hFont);
  }
  yw_gfx_surface_fini(&stScratch);
  return;
}
