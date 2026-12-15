/**
 ******************************************************************************
 * @file    yw_cap_win_annot.c
 * @brief   Windows 原生截图动态 GDI+ 抗锯齿矢量引擎、6 工具标注、马赛克、
 *          14 枚矢量图标、WIC PNG 编码与剪贴板写入实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>

#include "yw_cap_win_annot.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ==================== 动态 GDI+ Flat C API 装载 ==================== */

typedef struct yw_gp_startup_in
{
  UINT32 u32Version;
  void *pvDebugCb;
  BOOL bSuppressBgThread;
  BOOL bSuppressExtCodecs;
} yw_gp_startup_in_st;

typedef struct yw_gp_ptf
{
  float x;
  float y;
} yw_gp_ptf_st;

typedef int(WINAPI *yw_gp_startup_fn)(ULONG_PTR *, const yw_gp_startup_in_st *, void *);
typedef void(WINAPI *yw_gp_shutdown_fn)(ULONG_PTR);
typedef int(WINAPI *yw_gp_from_hdc_fn)(HDC, void **);
typedef int(WINAPI *yw_gp_del_gfx_fn)(void *);
typedef int(WINAPI *yw_gp_set_mode_fn)(void *, int);
typedef int(WINAPI *yw_gp_mk_brush_fn)(DWORD, void **);
typedef int(WINAPI *yw_gp_del_brush_fn)(void *);
typedef int(WINAPI *yw_gp_mk_pen_fn)(DWORD, float, int, void **);
typedef int(WINAPI *yw_gp_set_pen_cap_fn)(void *, int);
typedef int(WINAPI *yw_gp_del_pen_fn)(void *);
typedef int(WINAPI *yw_gp_mk_path_fn)(int, void **);
typedef int(WINAPI *yw_gp_del_path_fn)(void *);
typedef int(WINAPI *yw_gp_path_fig_fn)(void *);
typedef int(WINAPI *yw_gp_path_line_fn)(void *, float, float, float, float);
typedef int(WINAPI *yw_gp_path_arc_fn)(void *, float, float, float, float, float, float);
typedef int(WINAPI *yw_gp_path_bez_fn)(void *, float, float, float, float, float, float, float, float);
typedef int(WINAPI *yw_gp_path_rect_fn)(void *, float, float, float, float);
typedef int(WINAPI *yw_gp_fill_path_fn)(void *, void *, void *);
typedef int(WINAPI *yw_gp_draw_path_fn)(void *, void *, void *);
typedef int(WINAPI *yw_gp_fill_rect_fn)(void *, void *, float, float, float, float);
typedef int(WINAPI *yw_gp_draw_rect_fn)(void *, void *, float, float, float, float);
typedef int(WINAPI *yw_gp_fill_ell_fn)(void *, void *, float, float, float, float);
typedef int(WINAPI *yw_gp_draw_ell_fn)(void *, void *, float, float, float, float);
typedef int(WINAPI *yw_gp_draw_line_fn)(void *, void *, float, float, float, float);
typedef int(WINAPI *yw_gp_draw_lines_fn)(void *, void *, const yw_gp_ptf_st *, int);
typedef int(WINAPI *yw_gp_fill_poly_fn)(void *, void *, const yw_gp_ptf_st *, int, int);

typedef struct yw_gp_api
{
  HMODULE hDll;
  ULONG_PTR uToken;
  int bReady;
  yw_gp_startup_fn pfStartup;
  yw_gp_shutdown_fn pfShutdown;
  yw_gp_from_hdc_fn pfFromHdc;
  yw_gp_del_gfx_fn pfDelGfx;
  yw_gp_set_mode_fn pfSetSmooth;
  yw_gp_set_mode_fn pfSetPixOff;
  yw_gp_mk_brush_fn pfMkBrush;
  yw_gp_del_brush_fn pfDelBrush;
  yw_gp_mk_pen_fn pfMkPen;
  yw_gp_set_pen_cap_fn pfSetStartCap;
  yw_gp_set_pen_cap_fn pfSetEndCap;
  yw_gp_set_pen_cap_fn pfSetJoin;
  yw_gp_del_pen_fn pfDelPen;
  yw_gp_mk_path_fn pfMkPath;
  yw_gp_del_path_fn pfDelPath;
  yw_gp_path_fig_fn pfStartFig;
  yw_gp_path_fig_fn pfCloseFig;
  yw_gp_path_line_fn pfAddLine;
  yw_gp_path_arc_fn pfAddArc;
  yw_gp_path_bez_fn pfAddBez;
  yw_gp_path_rect_fn pfAddRect;
  yw_gp_fill_path_fn pfFillPath;
  yw_gp_draw_path_fn pfDrawPath;
  yw_gp_fill_rect_fn pfFillRect;
  yw_gp_draw_rect_fn pfDrawRect;
  yw_gp_fill_ell_fn pfFillEll;
  yw_gp_draw_ell_fn pfDrawEll;
  yw_gp_draw_line_fn pfDrawLine;
  yw_gp_draw_lines_fn pfDrawLines;
  yw_gp_fill_poly_fn pfFillPoly;
} yw_gp_api_st;

static yw_gp_api_st g_stGp = {0};

#define YW__GP_LOAD(field, type, name)                                     \
  do                                                                       \
  {                                                                        \
    g_stGp.field = (type)(void *)GetProcAddress(g_stGp.hDll, (name));      \
    if (NULL == g_stGp.field) bAllOk = 0;                                  \
  } while (0)

void yw_cap_gfx_init(void)
{
  int bAllOk = 1;
  yw_gp_startup_in_st stIn;
  if (0 != g_stGp.bReady)
  {
    return;
  }
  if (NULL == g_stGp.hDll)
  {
    g_stGp.hDll = LoadLibraryW(L"gdiplus.dll");
  }
  if (NULL == g_stGp.hDll)
  {
    return;
  }
  YW__GP_LOAD(pfStartup, yw_gp_startup_fn, "GdiplusStartup");
  YW__GP_LOAD(pfShutdown, yw_gp_shutdown_fn, "GdiplusShutdown");
  YW__GP_LOAD(pfFromHdc, yw_gp_from_hdc_fn, "GdipCreateFromHDC");
  YW__GP_LOAD(pfDelGfx, yw_gp_del_gfx_fn, "GdipDeleteGraphics");
  YW__GP_LOAD(pfSetSmooth, yw_gp_set_mode_fn, "GdipSetSmoothingMode");
  YW__GP_LOAD(pfSetPixOff, yw_gp_set_mode_fn, "GdipSetPixelOffsetMode");
  YW__GP_LOAD(pfMkBrush, yw_gp_mk_brush_fn, "GdipCreateSolidFill");
  YW__GP_LOAD(pfDelBrush, yw_gp_del_brush_fn, "GdipDeleteBrush");
  YW__GP_LOAD(pfMkPen, yw_gp_mk_pen_fn, "GdipCreatePen1");
  YW__GP_LOAD(pfSetStartCap, yw_gp_set_pen_cap_fn, "GdipSetPenStartCap");
  YW__GP_LOAD(pfSetEndCap, yw_gp_set_pen_cap_fn, "GdipSetPenEndCap");
  YW__GP_LOAD(pfSetJoin, yw_gp_set_pen_cap_fn, "GdipSetPenLineJoin");
  YW__GP_LOAD(pfDelPen, yw_gp_del_pen_fn, "GdipDeletePen");
  YW__GP_LOAD(pfMkPath, yw_gp_mk_path_fn, "GdipCreatePath");
  YW__GP_LOAD(pfDelPath, yw_gp_del_path_fn, "GdipDeletePath");
  YW__GP_LOAD(pfStartFig, yw_gp_path_fig_fn, "GdipStartPathFigure");
  YW__GP_LOAD(pfCloseFig, yw_gp_path_fig_fn, "GdipClosePathFigure");
  YW__GP_LOAD(pfAddLine, yw_gp_path_line_fn, "GdipAddPathLine");
  YW__GP_LOAD(pfAddArc, yw_gp_path_arc_fn, "GdipAddPathArc");
  YW__GP_LOAD(pfAddBez, yw_gp_path_bez_fn, "GdipAddPathBezier");
  YW__GP_LOAD(pfAddRect, yw_gp_path_rect_fn, "GdipAddPathRectangle");
  YW__GP_LOAD(pfFillPath, yw_gp_fill_path_fn, "GdipFillPath");
  YW__GP_LOAD(pfDrawPath, yw_gp_draw_path_fn, "GdipDrawPath");
  YW__GP_LOAD(pfFillRect, yw_gp_fill_rect_fn, "GdipFillRectangle");
  YW__GP_LOAD(pfDrawRect, yw_gp_draw_rect_fn, "GdipDrawRectangle");
  YW__GP_LOAD(pfFillEll, yw_gp_fill_ell_fn, "GdipFillEllipse");
  YW__GP_LOAD(pfDrawEll, yw_gp_draw_ell_fn, "GdipDrawEllipse");
  YW__GP_LOAD(pfDrawLine, yw_gp_draw_line_fn, "GdipDrawLine");
  YW__GP_LOAD(pfDrawLines, yw_gp_draw_lines_fn, "GdipDrawLines");
  YW__GP_LOAD(pfFillPoly, yw_gp_fill_poly_fn, "GdipFillPolygon");
  if (0 == bAllOk)
  {
    (void)FreeLibrary(g_stGp.hDll);
    memset(&g_stGp, 0, sizeof(g_stGp));
    return;
  }
  memset(&stIn, 0, sizeof(stIn));
  stIn.u32Version = 1u;
  if (0 == g_stGp.pfStartup(&g_stGp.uToken, &stIn, NULL))
  {
    g_stGp.bReady = 1;
  }
  else
  {
    (void)FreeLibrary(g_stGp.hDll);
    memset(&g_stGp, 0, sizeof(g_stGp));
  }
}

void yw_cap_gfx_shutdown(void)
{
  if (0 != g_stGp.bReady)
  {
    g_stGp.pfShutdown(g_stGp.uToken);
  }
  if (NULL != g_stGp.hDll)
  {
    (void)FreeLibrary(g_stGp.hDll);
  }
  memset(&g_stGp, 0, sizeof(g_stGp));
}

static void *yw__gp_begin(dm_io HDC hdc)
{
  void *pGfx = NULL;
  if (0 == g_stGp.bReady)
  {
    yw_cap_gfx_init();
  }
  if ((0 == g_stGp.bReady) || (NULL == hdc))
  {
    return NULL;
  }
  if ((0 != g_stGp.pfFromHdc(hdc, &pGfx)) || (NULL == pGfx))
  {
    return NULL;
  }
  (void)g_stGp.pfSetSmooth(pGfx, 4); /* SmoothingModeAntiAlias */
  (void)g_stGp.pfSetPixOff(pGfx, 4); /* PixelOffsetModeHalf */
  return pGfx;
}

static void *yw__gp_make_round_pen(dm_in DWORD dwArgb, dm_in float fW)
{
  void *pPen = NULL;
  if ((0 != g_stGp.pfMkPen(dwArgb, (fW > 0.5f) ? fW : 1.0f, 2, &pPen)) || (NULL == pPen))
  {
    return NULL;
  }
  (void)g_stGp.pfSetStartCap(pPen, 2); /* LineCapRound */
  (void)g_stGp.pfSetEndCap(pPen, 2);   /* LineCapRound */
  (void)g_stGp.pfSetJoin(pPen, 2);     /* LineJoinRound */
  return pPen;
}

static void *yw__gp_make_rrect_path(dm_in float fX, dm_in float fY, dm_in float fW, dm_in float fH,
                                    dm_in float fRad)
{
  void *pPath = NULL;
  float fD = 0.0f;
  if ((fW <= 0.0f) || (fH <= 0.0f))
  {
    return NULL;
  }
  if ((0 != g_stGp.pfMkPath(0, &pPath)) || (NULL == pPath))
  {
    return NULL;
  }
  if (fRad < 0.5f)
  {
    (void)g_stGp.pfAddRect(pPath, fX, fY, fW, fH);
    return pPath;
  }
  fD = fRad * 2.0f;
  if (fD > fW) fD = fW;
  if (fD > fH) fD = fH;
  (void)g_stGp.pfStartFig(pPath);
  (void)g_stGp.pfAddArc(pPath, fX, fY, fD, fD, 180.0f, 90.0f);
  (void)g_stGp.pfAddArc(pPath, fX + fW - fD, fY, fD, fD, 270.0f, 90.0f);
  (void)g_stGp.pfAddArc(pPath, fX + fW - fD, fY + fH - fD, fD, fD, 0.0f, 90.0f);
  (void)g_stGp.pfAddArc(pPath, fX, fY + fH - fD, fD, fD, 90.0f, 90.0f);
  (void)g_stGp.pfCloseFig(pPath);
  return pPath;
}

static COLORREF yw__argb_to_cr(dm_in DWORD dwArgb)
{
  return RGB((dwArgb >> 16) & 0xFFu, (dwArgb >> 8) & 0xFFu, dwArgb & 0xFFu);
}

void yw_cap_gfx_fill_rrect(dm_io HDC hdc, dm_in const RECT *prc, dm_in float fRad,
                           dm_in DWORD dwArgb)
{
  void *pGfx = NULL;
  if ((NULL == hdc) || (NULL == prc) || (prc->right <= prc->left) || (prc->bottom <= prc->top))
  {
    return;
  }
  pGfx = yw__gp_begin(hdc);
  if (NULL != pGfx)
  {
    void *pPath = yw__gp_make_rrect_path((float)prc->left, (float)prc->top,
                                         (float)(prc->right - prc->left),
                                         (float)(prc->bottom - prc->top), fRad);
    void *pBr = NULL;
    if ((NULL != pPath) && (0 == g_stGp.pfMkBrush(dwArgb, &pBr)) && (NULL != pBr))
    {
      (void)g_stGp.pfFillPath(pGfx, pBr, pPath);
      (void)g_stGp.pfDelBrush(pBr);
    }
    if (NULL != pPath) (void)g_stGp.pfDelPath(pPath);
    (void)g_stGp.pfDelGfx(pGfx);
    return;
  }
  {
    HBRUSH hBr = CreateSolidBrush(yw__argb_to_cr(dwArgb));
    HPEN hPen = CreatePen(PS_NULL, 0, 0);
    HGDIOBJ hOB = SelectObject(hdc, hBr);
    HGDIOBJ hOP = SelectObject(hdc, hPen);
    int iR = (int)(fRad * 2.0f + 0.5f);
    (void)RoundRect(hdc, prc->left, prc->top, prc->right, prc->bottom, iR, iR);
    (void)SelectObject(hdc, hOP);
    (void)SelectObject(hdc, hOB);
    (void)DeleteObject(hPen);
    (void)DeleteObject(hBr);
  }
}

void yw_cap_gfx_stroke_rrect(dm_io HDC hdc, dm_in const RECT *prc, dm_in float fRad,
                             dm_in float fWidth, dm_in DWORD dwArgb)
{
  void *pGfx = NULL;
  if ((NULL == hdc) || (NULL == prc) || (prc->right <= prc->left) || (prc->bottom <= prc->top))
  {
    return;
  }
  pGfx = yw__gp_begin(hdc);
  if (NULL != pGfx)
  {
    void *pPath = yw__gp_make_rrect_path((float)prc->left, (float)prc->top,
                                         (float)(prc->right - prc->left),
                                         (float)(prc->bottom - prc->top), fRad);
    void *pPen = yw__gp_make_round_pen(dwArgb, fWidth);
    if ((NULL != pPath) && (NULL != pPen))
    {
      (void)g_stGp.pfDrawPath(pGfx, pPen, pPath);
    }
    if (NULL != pPen) (void)g_stGp.pfDelPen(pPen);
    if (NULL != pPath) (void)g_stGp.pfDelPath(pPath);
    (void)g_stGp.pfDelGfx(pGfx);
    return;
  }
  {
    HPEN hPen = CreatePen(PS_SOLID, (fWidth >= 1.5f) ? (int)(fWidth + 0.5f) : 1,
                          yw__argb_to_cr(dwArgb));
    HGDIOBJ hOP = SelectObject(hdc, hPen);
    HGDIOBJ hOB = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    int iR = (int)(fRad * 2.0f + 0.5f);
    (void)RoundRect(hdc, prc->left, prc->top, prc->right, prc->bottom, iR, iR);
    (void)SelectObject(hdc, hOB);
    (void)SelectObject(hdc, hOP);
    (void)DeleteObject(hPen);
  }
}

void yw_cap_gfx_draw_shadow_rrect(dm_io HDC hdc, dm_in const RECT *prc, dm_in float fRad,
                                  dm_in float fScale)
{
  void *pGfx = yw__gp_begin(hdc);
  static const float kSpreads[4] = {6.0f, 4.0f, 2.2f, 1.0f};
  static const uint8 kAlphas[4] = {9u, 14u, 20u, 26u};
  int i = 0;
  if ((NULL == pGfx) || (NULL == prc))
  {
    if (NULL != pGfx) (void)g_stGp.pfDelGfx(pGfx);
    return;
  }
  for (i = 0; i < 4; i++)
  {
    float fS = kSpreads[i] * fScale;
    float fDy = 2.0f * fScale;
    void *pPath = yw__gp_make_rrect_path((float)prc->left - fS, (float)prc->top - fS + fDy,
                                         (float)(prc->right - prc->left) + (fS * 2.0f),
                                         (float)(prc->bottom - prc->top) + (fS * 2.0f),
                                         fRad + fS * 0.6f);
    void *pBr = NULL;
    if ((NULL != pPath) && (0 == g_stGp.pfMkBrush(YW_ARGB(kAlphas[i], 0, 0, 0), &pBr)) &&
        (NULL != pBr))
    {
      (void)g_stGp.pfFillPath(pGfx, pBr, pPath);
      (void)g_stGp.pfDelBrush(pBr);
    }
    if (NULL != pPath) (void)g_stGp.pfDelPath(pPath);
  }
  (void)g_stGp.pfDelGfx(pGfx);
}

void yw_cap_gfx_fill_rect_alpha(dm_io HDC hdc, dm_in const RECT *prc, dm_in DWORD dwArgb)
{
  void *pGfx = NULL;
  if ((NULL == hdc) || (NULL == prc) || (prc->right <= prc->left) || (prc->bottom <= prc->top))
  {
    return;
  }
  pGfx = yw__gp_begin(hdc);
  if (NULL != pGfx)
  {
    void *pBr = NULL;
    if ((0 == g_stGp.pfMkBrush(dwArgb, &pBr)) && (NULL != pBr))
    {
      (void)g_stGp.pfFillRect(pGfx, pBr, (float)prc->left, (float)prc->top,
                              (float)(prc->right - prc->left), (float)(prc->bottom - prc->top));
      (void)g_stGp.pfDelBrush(pBr);
    }
    (void)g_stGp.pfDelGfx(pGfx);
    return;
  }
  {
    HPEN hPen = CreatePen(PS_SOLID, 1, yw__argb_to_cr(dwArgb));
    HGDIOBJ hOP = SelectObject(hdc, hPen);
    HGDIOBJ hOB = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    (void)Rectangle(hdc, prc->left, prc->top, prc->right, prc->bottom);
    (void)SelectObject(hdc, hOB);
    (void)SelectObject(hdc, hOP);
    (void)DeleteObject(hPen);
  }
}

void yw_cap_gfx_draw_circle(dm_io HDC hdc, dm_in float fCx, dm_in float fCy, dm_in float fDiam,
                            dm_in DWORD dwFillArgb, dm_in DWORD dwStrokeArgb, dm_in float fStrokeW)
{
  void *pGfx = yw__gp_begin(hdc);
  float fX = fCx - (fDiam * 0.5f);
  float fY = fCy - (fDiam * 0.5f);
  if (NULL != pGfx)
  {
    if (0u != (dwFillArgb >> 24))
    {
      void *pBr = NULL;
      if ((0 == g_stGp.pfMkBrush(dwFillArgb, &pBr)) && (NULL != pBr))
      {
        (void)g_stGp.pfFillEll(pGfx, pBr, fX, fY, fDiam, fDiam);
        (void)g_stGp.pfDelBrush(pBr);
      }
    }
    if ((0u != (dwStrokeArgb >> 24)) && (fStrokeW > 0.1f))
    {
      void *pPen = yw__gp_make_round_pen(dwStrokeArgb, fStrokeW);
      if (NULL != pPen)
      {
        (void)g_stGp.pfDrawEll(pGfx, pPen, fX, fY, fDiam, fDiam);
        (void)g_stGp.pfDelPen(pPen);
      }
    }
    (void)g_stGp.pfDelGfx(pGfx);
    return;
  }
  {
    HBRUSH hBr = (0u != (dwFillArgb >> 24)) ? CreateSolidBrush(yw__argb_to_cr(dwFillArgb))
                                            : (HBRUSH)GetStockObject(NULL_BRUSH);
    HPEN hPen = ((0u != (dwStrokeArgb >> 24)) && (fStrokeW > 0.1f))
                    ? CreatePen(PS_SOLID, (int)(fStrokeW + 0.5f), yw__argb_to_cr(dwStrokeArgb))
                    : CreatePen(PS_NULL, 0, 0);
    HGDIOBJ hOB = SelectObject(hdc, hBr);
    HGDIOBJ hOP = SelectObject(hdc, hPen);
    (void)Ellipse(hdc, (int)floorf(fX), (int)floorf(fY), (int)ceilf(fX + fDiam),
                  (int)ceilf(fY + fDiam));
    (void)SelectObject(hdc, hOP);
    (void)SelectObject(hdc, hOB);
    (void)DeleteObject(hPen);
    if (0u != (dwFillArgb >> 24)) (void)DeleteObject(hBr);
  }
}

/* ==================== 14 枚 1:1 矢量图标（对应 macOS ywToolIcon 20x20 坐标系） ==================== */

static void yw__gp_seg(dm_io void *pPath, dm_in float ox, dm_in float oy, dm_in float sc,
                       dm_in float x0, dm_in float y0, dm_in float x1, dm_in float y1)
{
  (void)g_stGp.pfStartFig(pPath);
  (void)g_stGp.pfAddLine(pPath, ox + x0 * sc, oy + y0 * sc, ox + x1 * sc, oy + y1 * sc);
}

void yw_cap_gfx_draw_icon(dm_io HDC hdc, dm_in yw_cap_icon_id_et eIcon, dm_in const RECT *prc,
                          dm_in float fScale, dm_in DWORD dwArgb)
{
  void *pGfx = NULL;
  void *pPath = NULL;
  void *pPen = NULL;
  float sc = (fScale > 0.5f) ? fScale : 1.0f;
  float fBox = 20.0f * sc;
  float ox = 0.0f;
  float oy = 0.0f;
  float fStrokeW = (YW_ICON_DONE == eIcon) ? (2.0f * sc) : (1.6f * sc);

  if ((NULL == hdc) || (NULL == prc))
  {
    return;
  }
  ox = ((float)(prc->left + prc->right) - fBox) * 0.5f;
  oy = ((float)(prc->top + prc->bottom) - fBox) * 0.5f;
  pGfx = yw__gp_begin(hdc);
  if (NULL == pGfx)
  {
    return;
  }
  if (YW_ICON_MOSAIC == eIcon)
  {
    void *pBrFull = NULL;
    void *pBrDim = NULL;
    uint8 uA = (uint8)((dwArgb >> 24) & 0xFFu);
    DWORD dwDim = (dwArgb & 0x00FFFFFFu) | ((DWORD)((uA * 30u) / 100u) << 24);
    if ((0 == g_stGp.pfMkBrush(dwArgb, &pBrFull)) && (NULL != pBrFull))
    {
      (void)g_stGp.pfFillRect(pGfx, pBrFull, ox + 3.0f * sc, oy + 3.0f * sc, 6.5f * sc, 6.5f * sc);
      (void)g_stGp.pfFillRect(pGfx, pBrFull, ox + 10.5f * sc, oy + 10.5f * sc, 6.5f * sc, 6.5f * sc);
      (void)g_stGp.pfDelBrush(pBrFull);
    }
    if ((0 == g_stGp.pfMkBrush(dwDim, &pBrDim)) && (NULL != pBrDim))
    {
      (void)g_stGp.pfFillRect(pGfx, pBrDim, ox + 10.5f * sc, oy + 3.0f * sc, 6.5f * sc, 6.5f * sc);
      (void)g_stGp.pfFillRect(pGfx, pBrDim, ox + 3.0f * sc, oy + 10.5f * sc, 6.5f * sc, 6.5f * sc);
      (void)g_stGp.pfDelBrush(pBrDim);
    }
    (void)g_stGp.pfDelGfx(pGfx);
    return;
  }
  pPen = yw__gp_make_round_pen(dwArgb, fStrokeW);
  if ((NULL == pPen) || (0 != g_stGp.pfMkPath(0, &pPath)) || (NULL == pPath))
  {
    if (NULL != pPen) (void)g_stGp.pfDelPen(pPen);
    if (NULL != pPath) (void)g_stGp.pfDelPath(pPath);
    (void)g_stGp.pfDelGfx(pGfx);
    return;
  }
  if (YW_ICON_RECT == eIcon)
  {
    void *pRr = yw__gp_make_rrect_path(ox + 3.0f * sc, oy + 4.0f * sc, 14.0f * sc, 12.0f * sc, 1.2f * sc);
    if (NULL != pRr) { (void)g_stGp.pfDrawPath(pGfx, pPen, pRr); (void)g_stGp.pfDelPath(pRr); }
  }
  else if (YW_ICON_ELLIPSE == eIcon)
  {
    (void)g_stGp.pfDrawEll(pGfx, pPen, ox + 3.0f * sc, oy + 4.0f * sc, 14.0f * sc, 12.0f * sc);
  }
  else if (YW_ICON_ARROW == eIcon)
  {
    yw__gp_seg(pPath, ox, oy, sc, 4.0f, 16.0f, 16.0f, 4.0f);
    yw__gp_seg(pPath, ox, oy, sc, 9.0f, 4.0f, 16.0f, 4.0f);
    (void)g_stGp.pfAddLine(pPath, ox + 16.0f * sc, oy + 4.0f * sc, ox + 16.0f * sc, oy + 11.0f * sc);
    (void)g_stGp.pfDrawPath(pGfx, pPen, pPath);
  }
  else if (YW_ICON_PEN == eIcon)
  {
    (void)g_stGp.pfStartFig(pPath);
    (void)g_stGp.pfAddBez(pPath, ox + 3.0f * sc, oy + 15.0f * sc, ox + 6.0f * sc, oy + 8.0f * sc,
                          ox + 8.0f * sc, oy + 17.0f * sc, ox + 10.0f * sc, oy + 13.0f * sc);
    (void)g_stGp.pfAddBez(pPath, ox + 10.0f * sc, oy + 13.0f * sc, ox + 12.0f * sc, oy + 8.0f * sc,
                          ox + 13.0f * sc, oy + 7.0f * sc, ox + 17.0f * sc, oy + 6.0f * sc);
    (void)g_stGp.pfDrawPath(pGfx, pPen, pPath);
  }
  else if (YW_ICON_TEXT == eIcon)
  {
    yw__gp_seg(pPath, ox, oy, sc, 4.5f, 5.0f, 15.5f, 5.0f);
    yw__gp_seg(pPath, ox, oy, sc, 10.0f, 5.0f, 10.0f, 16.0f);
    (void)g_stGp.pfDrawPath(pGfx, pPen, pPath);
  }
  else if (YW_ICON_OCR == eIcon)
  {
    static const float kCs[4][6] = {
        {3.0f, 6.0f, 3.0f, 3.0f, 6.0f, 3.0f},
        {14.0f, 3.0f, 17.0f, 3.0f, 17.0f, 6.0f},
        {17.0f, 14.0f, 17.0f, 17.0f, 14.0f, 17.0f},
        {6.0f, 17.0f, 3.0f, 17.0f, 3.0f, 14.0f}};
    int i = 0;
    for (i = 0; i < 4; i++)
    {
      yw__gp_seg(pPath, ox, oy, sc, kCs[i][0], kCs[i][1], kCs[i][2], kCs[i][3]);
      (void)g_stGp.pfAddLine(pPath, ox + kCs[i][2] * sc, oy + kCs[i][3] * sc,
                             ox + kCs[i][4] * sc, oy + kCs[i][5] * sc);
    }
    yw__gp_seg(pPath, ox, oy, sc, 6.5f, 8.0f, 13.5f, 8.0f);
    yw__gp_seg(pPath, ox, oy, sc, 10.0f, 6.0f, 10.0f, 8.0f);
    (void)g_stGp.pfStartFig(pPath);
    (void)g_stGp.pfAddBez(pPath, ox + 7.5f * sc, oy + 8.0f * sc, ox + 8.1f * sc, oy + 10.6f * sc,
                          ox + 9.9f * sc, oy + 12.6f * sc, ox + 13.0f * sc, oy + 13.6f * sc);
    (void)g_stGp.pfStartFig(pPath);
    (void)g_stGp.pfAddBez(pPath, ox + 12.5f * sc, oy + 8.0f * sc, ox + 11.9f * sc, oy + 10.6f * sc,
                          ox + 10.1f * sc, oy + 12.6f * sc, ox + 7.0f * sc, oy + 13.6f * sc);
    (void)g_stGp.pfDrawPath(pGfx, pPen, pPath);
  }
  else if (YW_ICON_LONG == eIcon)
  {
    void *pRr = yw__gp_make_rrect_path(ox + 3.5f * sc, oy + 2.5f * sc, 13.0f * sc, 15.0f * sc, 2.0f * sc);
    if (NULL != pRr) { (void)g_stGp.pfDrawPath(pGfx, pPen, pRr); (void)g_stGp.pfDelPath(pRr); }
    yw__gp_seg(pPath, ox, oy, sc, 7.5f, 7.0f, 10.0f, 9.5f);
    (void)g_stGp.pfAddLine(pPath, ox + 10.0f * sc, oy + 9.5f * sc, ox + 12.5f * sc, oy + 7.0f * sc);
    yw__gp_seg(pPath, ox, oy, sc, 7.5f, 11.2f, 10.0f, 13.7f);
    (void)g_stGp.pfAddLine(pPath, ox + 10.0f * sc, oy + 13.7f * sc, ox + 12.5f * sc, oy + 11.2f * sc);
    (void)g_stGp.pfDrawPath(pGfx, pPen, pPath);
  }
  else if (YW_ICON_UNDO == eIcon)
  {
    yw__gp_seg(pPath, ox, oy, sc, 7.0f, 4.0f, 3.0f, 8.0f);
    (void)g_stGp.pfAddLine(pPath, ox + 3.0f * sc, oy + 8.0f * sc, ox + 7.0f * sc, oy + 12.0f * sc);
    yw__gp_seg(pPath, ox, oy, sc, 3.0f, 8.0f, 11.0f, 8.0f);
    (void)g_stGp.pfAddArc(pPath, ox + 6.0f * sc, oy + 8.0f * sc, 10.0f * sc, 10.0f * sc, 270.0f, 180.0f);
    (void)g_stGp.pfAddLine(pPath, ox + 11.0f * sc, oy + 18.0f * sc, ox + 9.0f * sc, oy + 18.0f * sc);
    (void)g_stGp.pfDrawPath(pGfx, pPen, pPath);
  }
  else if (YW_ICON_REDO == eIcon)
  {
    yw__gp_seg(pPath, ox, oy, sc, 13.0f, 4.0f, 17.0f, 8.0f);
    (void)g_stGp.pfAddLine(pPath, ox + 17.0f * sc, oy + 8.0f * sc, ox + 13.0f * sc, oy + 12.0f * sc);
    yw__gp_seg(pPath, ox, oy, sc, 17.0f, 8.0f, 9.0f, 8.0f);
    (void)g_stGp.pfAddArc(pPath, ox + 4.0f * sc, oy + 8.0f * sc, 10.0f * sc, 10.0f * sc, 270.0f, -180.0f);
    (void)g_stGp.pfAddLine(pPath, ox + 9.0f * sc, oy + 18.0f * sc, ox + 11.0f * sc, oy + 18.0f * sc);
    (void)g_stGp.pfDrawPath(pGfx, pPen, pPath);
  }
  else if (YW_ICON_PIN == eIcon)
  {
    yw__gp_seg(pPath, ox, oy, sc, 6.0f, 4.0f, 14.0f, 4.0f);
    yw__gp_seg(pPath, ox, oy, sc, 7.5f, 4.0f, 6.5f, 11.0f);
    (void)g_stGp.pfAddLine(pPath, ox + 6.5f * sc, oy + 11.0f * sc, ox + 13.5f * sc, oy + 11.0f * sc);
    (void)g_stGp.pfAddLine(pPath, ox + 13.5f * sc, oy + 11.0f * sc, ox + 12.5f * sc, oy + 4.0f * sc);
    yw__gp_seg(pPath, ox, oy, sc, 10.0f, 11.0f, 10.0f, 17.0f);
    (void)g_stGp.pfDrawPath(pGfx, pPen, pPath);
  }
  else if (YW_ICON_SAVE == eIcon)
  {
    yw__gp_seg(pPath, ox, oy, sc, 10.0f, 3.0f, 10.0f, 13.0f);
    yw__gp_seg(pPath, ox, oy, sc, 6.0f, 9.0f, 10.0f, 13.0f);
    (void)g_stGp.pfAddLine(pPath, ox + 10.0f * sc, oy + 13.0f * sc, ox + 14.0f * sc, oy + 9.0f * sc);
    yw__gp_seg(pPath, ox, oy, sc, 4.0f, 17.0f, 16.0f, 17.0f);
    (void)g_stGp.pfDrawPath(pGfx, pPen, pPath);
  }
  else if (YW_ICON_CANCEL == eIcon)
  {
    yw__gp_seg(pPath, ox, oy, sc, 5.0f, 5.0f, 15.0f, 15.0f);
    yw__gp_seg(pPath, ox, oy, sc, 15.0f, 5.0f, 5.0f, 15.0f);
    (void)g_stGp.pfDrawPath(pGfx, pPen, pPath);
  }
  else if (YW_ICON_DONE == eIcon)
  {
    yw__gp_seg(pPath, ox, oy, sc, 4.0f, 10.5f, 8.0f, 14.5f);
    (void)g_stGp.pfAddLine(pPath, ox + 8.0f * sc, oy + 14.5f * sc, ox + 16.0f * sc, oy + 5.5f * sc);
    (void)g_stGp.pfDrawPath(pGfx, pPen, pPath);
  }
  (void)g_stGp.pfDelPath(pPath);
  (void)g_stGp.pfDelPen(pPen);
  (void)g_stGp.pfDelGfx(pGfx);
}

void yw_cap_gfx_draw_badge(dm_io HDC hdc, dm_in const wchar_t *pwText, dm_in const RECT *prc,
                           dm_in float fRad, dm_in int32 i32FontPx, dm_in int bMedium)
{
  HFONT hFont = NULL;
  HGDIOBJ hOldF = NULL;
  int iOldBk = 0;
  COLORREF crOld = 0;
  RECT rcDraw;

  if ((NULL == hdc) || (NULL == pwText) || (L'\0' == pwText[0]) || (NULL == prc))
  {
    return;
  }
  yw_cap_gfx_fill_rrect(hdc, prc, fRad, YW_ARGB(230u, 20u, 20u, 20u));
  hFont = CreateFontW(-((i32FontPx > 8) ? i32FontPx : 12), 0, 0, 0,
                      (0 != bMedium) ? FW_MEDIUM : FW_NORMAL, FALSE, FALSE, FALSE,
                      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                      DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
  hOldF = SelectObject(hdc, hFont);
  iOldBk = SetBkMode(hdc, TRANSPARENT);
  crOld = SetTextColor(hdc, RGB(0xFF, 0xFF, 0xFF));
  rcDraw = *prc;
  (void)DrawTextW(hdc, pwText, -1, &rcDraw, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
  (void)SetTextColor(hdc, crOld);
  (void)SetBkMode(hdc, iOldBk);
  (void)SelectObject(hdc, hOldF);
  (void)DeleteObject(hFont);
}

HBITMAP yw_cap_create_dib32(dm_in int32 i32W, dm_in int32 i32H, dm_out uint8 **ppu8Bits)
{
  BITMAPINFO stBi;
  void *pvBits = NULL;
  HDC hScr = GetDC(NULL);
  HBITMAP hbm = NULL;
  memset(&stBi, 0, sizeof(stBi));
  stBi.bmiHeader.biSize = (DWORD)sizeof(BITMAPINFOHEADER);
  stBi.bmiHeader.biWidth = i32W;
  stBi.bmiHeader.biHeight = -i32H;
  stBi.bmiHeader.biPlanes = 1u;
  stBi.bmiHeader.biBitCount = 32u;
  stBi.bmiHeader.biCompression = BI_RGB;
  hbm = CreateDIBSection(hScr, &stBi, DIB_RGB_COLORS, &pvBits, NULL, 0u);
  if (NULL != hScr) (void)ReleaseDC(NULL, hScr);
  if (NULL != ppu8Bits) *ppu8Bits = (uint8 *)pvBits;
  return hbm;
}

HFONT yw_cap_gfx_font(dm_in int32 i32Px, dm_in int iWeight)
{
  return CreateFontW(-((i32Px > 8) ? i32Px : 10), 0, 0, 0, iWeight, FALSE, FALSE, FALSE,
                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                     DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
}

void yw_cap_gfx_measure_text(dm_io HDC hdc, dm_in const wchar_t *pwTxt, dm_in int32 i32Px,
                             dm_in int iWeight, dm_out SIZE *pstSz)
{
  HFONT hF = yw_cap_gfx_font(i32Px, iWeight);
  HGDIOBJ hOF = SelectObject(hdc, hF);
  pstSz->cx = 0;
  pstSz->cy = 0;
  if ((NULL != pwTxt) && (L'\0' != pwTxt[0]))
  {
    (void)GetTextExtentPoint32W(hdc, pwTxt, (int)wcslen(pwTxt), pstSz);
  }
  (void)SelectObject(hdc, hOF);
  (void)DeleteObject(hF);
}

void yw_cap_gfx_draw_panel_btn(dm_io HDC hdc, dm_in const RECT *prc, dm_in const wchar_t *pwTxt,
                               dm_in int bGold, dm_in int bHover, dm_in float fRad)
{
  DWORD dwBg = (0 != bGold)
                   ? ((0 != bHover) ? YW_ARGB(255u, 0xE2u, 0xAAu, 0x04u)
                                    : YW_ARGB(255u, 0xF2u, 0xB7u, 0x05u))
                   : ((0 != bHover) ? YW_ARGB(255u, 0xE2u, 0xE2u, 0xE2u)
                                    : YW_ARGB(255u, 0xEEu, 0xEDu, 0xEAu));
  RECT rcT = *prc;
  yw_cap_gfx_fill_rrect(hdc, prc, fRad, dwBg);
  if (0 == bGold) yw_cap_gfx_stroke_rrect(hdc, prc, fRad, 1.0f, YW_ARGB(255u, 0xDCu, 0xDBu, 0xD7u));
  (void)SetTextColor(hdc, RGB(0x1A, 0x1A, 0x1A));
  (void)DrawTextW(hdc, pwTxt, -1, &rcT, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

void yw_cap_gfx_update_long_cutout(dm_io HWND hwndFrame, dm_in const RECT *prcMonScr,
                                   dm_in const RECT *prcSelScr, dm_in int32 i32BorderPx)
{
  int32 iW = 0, iH = 0, hx0 = 0, hy0 = 0, hx1 = 0, hy1 = 0, iBd = 0, y = 0, x = 0;
  uint8 *pu8Bits = NULL;
  HBITMAP hbm = NULL;
  HDC hScr = NULL, hMem = NULL;
  HGDIOBJ hOld = NULL;
  POINT ptDst, ptSrc = {0, 0};
  SIZE stSz;
  BLENDFUNCTION stBf = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};

  if ((NULL == hwndFrame) || (NULL == prcMonScr) || (NULL == prcSelScr)) return;
  iW = prcMonScr->right - prcMonScr->left;
  iH = prcMonScr->bottom - prcMonScr->top;
  if ((iW <= 0) || (iH <= 0)) return;
  hx0 = prcSelScr->left - prcMonScr->left;
  hy0 = prcSelScr->top - prcMonScr->top;
  hx1 = prcSelScr->right - prcMonScr->left;
  hy1 = prcSelScr->bottom - prcMonScr->top;
  iBd = (i32BorderPx >= 2) ? i32BorderPx : 2;
  hbm = yw_cap_create_dib32(iW, iH, &pu8Bits);
  if ((NULL == hbm) || (NULL == pu8Bits)) return;
  for (y = 0; y < iH; y++)
  {
    uint8 *pRow = pu8Bits + ((size_t)y * (size_t)iW * 4u);
    int bInY = (y >= hy0) && (y < hy1);
    int bOutY = (y >= (hy0 - iBd)) && (y < (hy1 + iBd));
    for (x = 0; x < iW; x++)
    {
      if (bInY && (x >= hx0) && (x < hx1))
      {
        pRow[x * 4] = 0u; pRow[x * 4 + 1] = 0u; pRow[x * 4 + 2] = 0u; pRow[x * 4 + 3] = 0u;
      }
      else if (bOutY && (x >= (hx0 - iBd)) && (x < (hx1 + iBd)))
      {
        pRow[x * 4] = 0x05u; pRow[x * 4 + 1] = 0xB7u; pRow[x * 4 + 2] = 0xF2u; pRow[x * 4 + 3] = 0xFFu;
      }
      else
      {
        pRow[x * 4] = 0u; pRow[x * 4 + 1] = 0u; pRow[x * 4 + 2] = 0u; pRow[x * 4 + 3] = 90u;
      }
    }
  }
  ptDst.x = prcMonScr->left;
  ptDst.y = prcMonScr->top;
  stSz.cx = iW;
  stSz.cy = iH;
  hScr = GetDC(NULL);
  hMem = CreateCompatibleDC(hScr);
  hOld = SelectObject(hMem, hbm);
  (void)UpdateLayeredWindow(hwndFrame, hScr, &ptDst, &stSz, hMem, &ptSrc, 0u, &stBf, ULW_ALPHA);
  (void)SelectObject(hMem, hOld);
  (void)DeleteDC(hMem);
  if (NULL != hScr) (void)ReleaseDC(NULL, hScr);
  (void)DeleteObject(hbm);
}

/* ==================== 标注栈管理 ==================== */

void yw_cap_annot_reset(dm_out yw_cap_annot_stack_st *pstSt)
{
  if (NULL != pstSt)
  {
    memset(pstSt, 0, sizeof(*pstSt));
  }
}

int yw_cap_annot_push(dm_io yw_cap_annot_stack_st *pstSt, dm_in const yw_cap_annot_item_st *pstItem)
{
  if ((NULL == pstSt) || (NULL == pstItem) || (pstSt->u32Count >= YW_CAP_ANNOT_MAX))
  {
    return 0;
  }
  pstSt->astItems[pstSt->u32Count] = *pstItem;
  pstSt->u32Count++;
  pstSt->u32RedoTop = pstSt->u32Count;
  return 1;
}

int yw_cap_annot_undo(dm_io yw_cap_annot_stack_st *pstSt)
{
  if ((NULL == pstSt) || (0u == pstSt->u32Count))
  {
    return 0;
  }
  pstSt->u32Count--;
  return 1;
}

int yw_cap_annot_redo(dm_io yw_cap_annot_stack_st *pstSt)
{
  if ((NULL == pstSt) || (pstSt->u32Count >= pstSt->u32RedoTop))
  {
    return 0;
  }
  pstSt->u32Count++;
  return 1;
}

void yw_cap_annot_offset(dm_io yw_cap_annot_stack_st *pstSt, dm_in int32 i32Dx, dm_in int32 i32Dy)
{
  uint32 i = 0u;
  uint32 uLim = 0u;
  if ((NULL == pstSt) || ((0 == i32Dx) && (0 == i32Dy)))
  {
    return;
  }
  uLim = (pstSt->u32RedoTop > pstSt->u32Count) ? pstSt->u32RedoTop : pstSt->u32Count;
  if (uLim > YW_CAP_ANNOT_MAX)
  {
    uLim = YW_CAP_ANNOT_MAX;
  }
  for (i = 0u; i < uLim; i++)
  {
    yw_cap_annot_item_st *pIt = &pstSt->astItems[i];
    uint32 j = 0u;
    (void)OffsetRect(&pIt->rcBounds, i32Dx, i32Dy);
    pIt->stStart.x += i32Dx;
    pIt->stStart.y += i32Dy;
    pIt->stEnd.x += i32Dx;
    pIt->stEnd.y += i32Dy;
    for (j = 0u; (j < pIt->u32PtCnt) && (j < YW_CAP_PEN_PTS_MAX); j++)
    {
      pIt->astPts[j].x += i32Dx;
      pIt->astPts[j].y += i32Dy;
    }
  }
}

/* ==================== BGRA / RGBA 通道互换 ==================== */

void yw_cap_bgra_to_rgba(dm_in const uint8 *pu8Bgra, dm_in uint32 u32W, dm_in uint32 u32H,
                         dm_in uint32 u32BgraStride, dm_out uint8 *pu8RgbaOut)
{
  uint32 y = 0u;
  uint32 x = 0u;
  if ((NULL == pu8Bgra) || (NULL == pu8RgbaOut) || (0u == u32W) || (0u == u32H))
  {
    return;
  }
  for (y = 0u; y < u32H; y++)
  {
    const uint8 *pSrc = pu8Bgra + ((size_t)y * (size_t)u32BgraStride);
    uint8 *pDst = pu8RgbaOut + ((size_t)y * (size_t)u32W * 4u);
    for (x = 0u; x < u32W; x++)
    {
      pDst[(x * 4u) + 0u] = pSrc[(x * 4u) + 2u];
      pDst[(x * 4u) + 1u] = pSrc[(x * 4u) + 1u];
      pDst[(x * 4u) + 2u] = pSrc[(x * 4u) + 0u];
      pDst[(x * 4u) + 3u] = 0xFFu;
    }
  }
}

void yw_cap_rgba_to_bgra(dm_in const uint8 *pu8Rgba, dm_in uint32 u32W, dm_in uint32 u32H,
                         dm_in uint32 u32RgbaStride, dm_out uint8 *pu8BgraOut)
{
  uint32 y = 0u;
  uint32 x = 0u;
  if ((NULL == pu8Rgba) || (NULL == pu8BgraOut) || (0u == u32W) || (0u == u32H))
  {
    return;
  }
  for (y = 0u; y < u32H; y++)
  {
    const uint8 *pSrc = pu8Rgba + ((size_t)y * (size_t)u32RgbaStride);
    uint8 *pDst = pu8BgraOut + ((size_t)y * (size_t)u32W * 4u);
    for (x = 0u; x < u32W; x++)
    {
      pDst[(x * 4u) + 0u] = pSrc[(x * 4u) + 2u];
      pDst[(x * 4u) + 1u] = pSrc[(x * 4u) + 1u];
      pDst[(x * 4u) + 2u] = pSrc[(x * 4u) + 0u];
      pDst[(x * 4u) + 3u] = 0xFFu;
    }
  }
}

/* ==================== 6 工具抗锯齿矢量标注渲染 ==================== */

static void yw__annot_apply_mosaic(dm_io uint8 *pu8Bgra, dm_in int32 i32BufW, dm_in int32 i32BufH,
                                   dm_in int32 i32OffX, dm_in int32 i32OffY,
                                   dm_in const RECT *prc)
{
  const int32 iBlock = 10;
  int32 x0 = prc->left - i32OffX;
  int32 y0 = prc->top - i32OffY;
  int32 x1 = prc->right - i32OffX;
  int32 y1 = prc->bottom - i32OffY;
  int32 by = 0;
  int32 bx = 0;

  if ((NULL == pu8Bgra) || (i32BufW <= 0) || (i32BufH <= 0))
  {
    return;
  }
  if (x0 > x1) { int32 t = x0; x0 = x1; x1 = t; }
  if (y0 > y1) { int32 t = y0; y0 = y1; y1 = t; }
  if (x0 < 0) x0 = 0;
  if (y0 < 0) y0 = 0;
  if (x1 > i32BufW) x1 = i32BufW;
  if (y1 > i32BufH) y1 = i32BufH;
  for (by = y0; by < y1; by += iBlock)
  {
    int32 byEnd = ((by + iBlock) < y1) ? (by + iBlock) : y1;
    for (bx = x0; bx < x1; bx += iBlock)
    {
      int32 bxEnd = ((bx + iBlock) < x1) ? (bx + iBlock) : x1;
      uint32 uSumB = 0u, uSumG = 0u, uSumR = 0u, uCnt = 0u;
      int32 y = 0, x = 0;
      for (y = by; y < byEnd; y++)
      {
        const uint8 *pRow = pu8Bgra + ((size_t)y * (size_t)i32BufW * 4u);
        for (x = bx; x < bxEnd; x++)
        {
          uSumB += pRow[(x * 4) + 0];
          uSumG += pRow[(x * 4) + 1];
          uSumR += pRow[(x * 4) + 2];
          uCnt++;
        }
      }
      if (uCnt > 0u)
      {
        uint8 uB = (uint8)(uSumB / uCnt);
        uint8 uG = (uint8)(uSumG / uCnt);
        uint8 uR = (uint8)(uSumR / uCnt);
        for (y = by; y < byEnd; y++)
        {
          uint8 *pRow = pu8Bgra + ((size_t)y * (size_t)i32BufW * 4u);
          for (x = bx; x < bxEnd; x++)
          {
            pRow[(x * 4) + 0] = uB;
            pRow[(x * 4) + 1] = uG;
            pRow[(x * 4) + 2] = uR;
            pRow[(x * 4) + 3] = 0xFFu;
          }
        }
      }
    }
  }
}

static void yw__annot_draw_arrow(dm_io HDC hdc, dm_in POINT stA, dm_in POINT stB,
                                 dm_in COLORREF cr, dm_in int32 i32W)
{
  double dx = (double)(stB.x - stA.x);
  double dy = (double)(stB.y - stA.y);
  double len = sqrt((dx * dx) + (dy * dy));
  double w = (i32W > 0) ? (double)i32W : 3.0;
  double hd = (w * 4.5 > 12.0) ? (w * 4.5) : 12.0;
  double ux = 0.0, uy = 0.0;
  double bx = 0.0, by = 0.0;
  double sx = 0.0, sy = 0.0;
  void *pGfx = NULL;

  if (len <= 2.0)
  {
    return;
  }
  if (hd > len * 0.85)
  {
    hd = len * 0.85;
  }
  ux = dx / len;
  uy = dy / len;
  bx = (double)stB.x - (ux * hd);
  by = (double)stB.y - (uy * hd);
  /* 箭杆止于箭头底边（微内缩 0.5px 衔接，永不刺穿箭尖） */
  sx = (double)stB.x - (ux * (hd * 0.92));
  sy = (double)stB.y - (uy * (hd * 0.92));

  pGfx = yw__gp_begin(hdc);
  if (NULL != pGfx)
  {
    DWORD dwCol = YW_CR_ARGB(255u, cr);
    void *pPen = NULL;
    void *pBr = NULL;
    yw_gp_ptf_st aTri[3];
    if ((0 == g_stGp.pfMkPen(dwCol, (float)w, 2, &pPen)) && (NULL != pPen))
    {
      (void)g_stGp.pfSetStartCap(pPen, 2); /* Round */
      (void)g_stGp.pfSetEndCap(pPen, 0);   /* Flat: clean join at arrowhead base */
      (void)g_stGp.pfDrawLine(pGfx, pPen, (float)stA.x, (float)stA.y, (float)sx, (float)sy);
      (void)g_stGp.pfDelPen(pPen);
    }
    aTri[0].x = (float)stB.x;
    aTri[0].y = (float)stB.y;
    aTri[1].x = (float)(bx - (uy * hd * 0.5));
    aTri[1].y = (float)(by + (ux * hd * 0.5));
    aTri[2].x = (float)(bx + (uy * hd * 0.5));
    aTri[2].y = (float)(by - (ux * hd * 0.5));
    if ((0 == g_stGp.pfMkBrush(dwCol, &pBr)) && (NULL != pBr))
    {
      (void)g_stGp.pfFillPoly(pGfx, pBr, aTri, 3, 0);
      (void)g_stGp.pfDelBrush(pBr);
    }
    (void)g_stGp.pfDelGfx(pGfx);
    return;
  }
  {
    HPEN hPen = CreatePen(PS_SOLID, (int)(w + 0.5), cr);
    HBRUSH hBr = CreateSolidBrush(cr);
    HGDIOBJ hOldP = SelectObject(hdc, hPen);
    HGDIOBJ hOldB = SelectObject(hdc, hBr);
    POINT aTri[3];
    (void)MoveToEx(hdc, stA.x, stA.y, NULL);
    (void)LineTo(hdc, (int)llround(bx), (int)llround(by));
    aTri[0] = stB;
    aTri[1].x = (LONG)llround(bx - (uy * hd * 0.5));
    aTri[1].y = (LONG)llround(by + (ux * hd * 0.5));
    aTri[2].x = (LONG)llround(bx + (uy * hd * 0.5));
    aTri[2].y = (LONG)llround(by - (ux * hd * 0.5));
    (void)Polygon(hdc, aTri, 3);
    (void)SelectObject(hdc, hOldB);
    (void)SelectObject(hdc, hOldP);
    (void)DeleteObject(hBr);
    (void)DeleteObject(hPen);
  }
}

static void yw__annot_draw_one(dm_io HDC hdc, dm_io uint8 *pu8Bgra, dm_in int32 i32BufW,
                               dm_in int32 i32BufH, dm_in int32 i32OffX, dm_in int32 i32OffY,
                               dm_in const yw_cap_annot_item_st *pIt)
{
  float fW = (pIt->i32Width > 0) ? (float)pIt->i32Width : 3.0f;

  if (YW_ANNOT_MOSAIC == pIt->eTool)
  {
    yw__annot_apply_mosaic(pu8Bgra, i32BufW, i32BufH, i32OffX, i32OffY, &pIt->rcBounds);
    return;
  }
  if (YW_ANNOT_ARROW == pIt->eTool)
  {
    POINT stA = {pIt->stStart.x - i32OffX, pIt->stStart.y - i32OffY};
    POINT stB = {pIt->stEnd.x - i32OffX, pIt->stEnd.y - i32OffY};
    yw__annot_draw_arrow(hdc, stA, stB, pIt->crColor, pIt->i32Width);
    return;
  }
  if ((YW_ANNOT_RECT == pIt->eTool) || (YW_ANNOT_ELLIPSE == pIt->eTool))
  {
    int l = pIt->rcBounds.left - i32OffX;
    int t = pIt->rcBounds.top - i32OffY;
    int r = pIt->rcBounds.right - i32OffX;
    int b = pIt->rcBounds.bottom - i32OffY;
    void *pGfx = NULL;
    if ((r <= l) || (b <= t))
    {
      return;
    }
    pGfx = yw__gp_begin(hdc);
    if (NULL != pGfx)
    {
      void *pPen = yw__gp_make_round_pen(YW_CR_ARGB(255u, pIt->crColor), fW);
      if (NULL != pPen)
      {
        if (YW_ANNOT_RECT == pIt->eTool)
        {
          (void)g_stGp.pfDrawRect(pGfx, pPen, (float)l, (float)t, (float)(r - l), (float)(b - t));
        }
        else
        {
          (void)g_stGp.pfDrawEll(pGfx, pPen, (float)l, (float)t, (float)(r - l), (float)(b - t));
        }
        (void)g_stGp.pfDelPen(pPen);
      }
      (void)g_stGp.pfDelGfx(pGfx);
      return;
    }
    {
      HPEN hPen = CreatePen(PS_SOLID, (pIt->i32Width > 0) ? pIt->i32Width : 3, pIt->crColor);
      HGDIOBJ hOldP = SelectObject(hdc, hPen);
      HGDIOBJ hOldB = SelectObject(hdc, GetStockObject(NULL_BRUSH));
      if (YW_ANNOT_RECT == pIt->eTool) (void)Rectangle(hdc, l, t, r, b);
      else (void)Ellipse(hdc, l, t, r, b);
      (void)SelectObject(hdc, hOldB);
      (void)SelectObject(hdc, hOldP);
      (void)DeleteObject(hPen);
    }
    return;
  }
  if ((YW_ANNOT_PEN == pIt->eTool) && (pIt->u32PtCnt >= 2u))
  {
    uint32 uCnt = (pIt->u32PtCnt < YW_CAP_PEN_PTS_MAX) ? pIt->u32PtCnt : YW_CAP_PEN_PTS_MAX;
    uint32 i = 0u;
    void *pGfx = yw__gp_begin(hdc);
    if (NULL != pGfx)
    {
      yw_gp_ptf_st aPts[YW_CAP_PEN_PTS_MAX];
      void *pPen = yw__gp_make_round_pen(YW_CR_ARGB(255u, pIt->crColor), fW);
      for (i = 0u; i < uCnt; i++)
      {
        aPts[i].x = (float)(pIt->astPts[i].x - i32OffX);
        aPts[i].y = (float)(pIt->astPts[i].y - i32OffY);
      }
      if (NULL != pPen)
      {
        (void)g_stGp.pfDrawLines(pGfx, pPen, aPts, (int)uCnt);
        (void)g_stGp.pfDelPen(pPen);
      }
      (void)g_stGp.pfDelGfx(pGfx);
      return;
    }
    {
      POINT aPts[YW_CAP_PEN_PTS_MAX];
      HPEN hPen = CreatePen(PS_SOLID, (pIt->i32Width > 0) ? pIt->i32Width : 3, pIt->crColor);
      HGDIOBJ hOldP = SelectObject(hdc, hPen);
      for (i = 0u; i < uCnt; i++)
      {
        aPts[i].x = pIt->astPts[i].x - i32OffX;
        aPts[i].y = pIt->astPts[i].y - i32OffY;
      }
      (void)Polyline(hdc, aPts, (int)uCnt);
      (void)SelectObject(hdc, hOldP);
      (void)DeleteObject(hPen);
    }
    return;
  }
  if ((YW_ANNOT_TEXT == pIt->eTool) && (L'\0' != pIt->awText[0]))
  {
    int32 iFontH = (pIt->i32Width >= 10) ? pIt->i32Width : 18;
    HFONT hFont = CreateFontW(-iFontH, 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                              DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
    HGDIOBJ hOldF = SelectObject(hdc, hFont);
    int iOldBk = SetBkMode(hdc, TRANSPARENT);
    COLORREF crOld = SetTextColor(hdc, pIt->crColor);
    (void)TextOutW(hdc, pIt->stStart.x - i32OffX, pIt->stStart.y - i32OffY, pIt->awText,
                   (int)wcslen(pIt->awText));
    (void)SetTextColor(hdc, crOld);
    (void)SetBkMode(hdc, iOldBk);
    (void)SelectObject(hdc, hOldF);
    (void)DeleteObject(hFont);
  }
}

void yw_cap_annot_render(dm_io HDC hdc, dm_io uint8 *pu8Bgra, dm_in int32 i32BufW,
                         dm_in int32 i32BufH, dm_in int32 i32OffX, dm_in int32 i32OffY,
                         dm_in const yw_cap_annot_stack_st *pstSt,
                         dm_in const yw_cap_annot_item_st *pstPreview)
{
  uint32 i = 0u;
  if (NULL != pstSt)
  {
    for (i = 0u; i < pstSt->u32Count; i++)
    {
      yw__annot_draw_one(hdc, pu8Bgra, i32BufW, i32BufH, i32OffX, i32OffY, &pstSt->astItems[i]);
    }
  }
  if ((NULL != pstPreview) && (YW_ANNOT_NONE != pstPreview->eTool))
  {
    yw__annot_draw_one(hdc, pu8Bgra, i32BufW, i32BufH, i32OffX, i32OffY, pstPreview);
  }
}

/* ==================== WIC PNG 编码、递归建目录与剪贴板 ==================== */

static int yw__wic_encode_png_to_stream(dm_in const uint8 *pu8Bgra, dm_in int32 i32W,
                                        dm_in int32 i32H, dm_io IStream *pStream)
{
  HRESULT hrInit = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
  int bUninit = SUCCEEDED(hrInit);
  IWICImagingFactory *pFac = NULL;
  IWICBitmapEncoder *pEnc = NULL;
  IWICBitmapFrameEncode *pFrame = NULL;
  WICPixelFormatGUID guidFmt = GUID_WICPixelFormat32bppBGRA;
  int iOk = 0;

  if (SUCCEEDED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
                                 &IID_IWICImagingFactory, (void **)&pFac)) &&
      (NULL != pFac))
  {
    if (SUCCEEDED(IWICImagingFactory_CreateEncoder(pFac, &GUID_ContainerFormatPng, NULL, &pEnc)) &&
        (NULL != pEnc))
    {
      if (SUCCEEDED(IWICBitmapEncoder_Initialize(pEnc, pStream, WICBitmapEncoderNoCache)) &&
          SUCCEEDED(IWICBitmapEncoder_CreateNewFrame(pEnc, &pFrame, NULL)) && (NULL != pFrame))
      {
        UINT uStride = (UINT)i32W * 4u;
        UINT uBufSz = uStride * (UINT)i32H;
        if (SUCCEEDED(IWICBitmapFrameEncode_Initialize(pFrame, NULL)) &&
            SUCCEEDED(IWICBitmapFrameEncode_SetSize(pFrame, (UINT)i32W, (UINT)i32H)) &&
            SUCCEEDED(IWICBitmapFrameEncode_SetPixelFormat(pFrame, &guidFmt)) &&
            SUCCEEDED(IWICBitmapFrameEncode_WritePixels(pFrame, (UINT)i32H, uStride, uBufSz,
                                                        (BYTE *)pu8Bgra)) &&
            SUCCEEDED(IWICBitmapFrameEncode_Commit(pFrame)) &&
            SUCCEEDED(IWICBitmapEncoder_Commit(pEnc)))
        {
          iOk = 1;
        }
        IWICBitmapFrameEncode_Release(pFrame);
      }
      IWICBitmapEncoder_Release(pEnc);
    }
    IWICImagingFactory_Release(pFac);
  }
  if (bUninit)
  {
    CoUninitialize();
  }
  return iOk;
}

static void yw__resolve_save_dir_w(dm_in const char *pcDirUtf8, dm_out wchar_t *pwOut,
                                   dm_in size_t uCap)
{
  wchar_t awHome[MAX_PATH];
  size_t i = 0u;
  awHome[0] = L'\0';
  if ((NULL == pcDirUtf8) || ('\0' == pcDirUtf8[0]) || ('~' == pcDirUtf8[0]))
  {
    DWORD dwN = GetEnvironmentVariableW(L"USERPROFILE", awHome, MAX_PATH);
    if ((0u == dwN) || (dwN >= MAX_PATH))
    {
      (void)lstrcpynW(awHome, L".", MAX_PATH);
    }
    if ((NULL != pcDirUtf8) && ('~' == pcDirUtf8[0]) && ('\0' != pcDirUtf8[1]))
    {
      wchar_t awSub[MAX_PATH];
      int iW = MultiByteToWideChar(CP_UTF8, 0u, pcDirUtf8 + 1, -1, awSub, MAX_PATH);
      if (iW > 0)
      {
        (void)_snwprintf(pwOut, uCap, L"%ls%ls", awHome, awSub);
        pwOut[uCap - 1u] = L'\0';
      }
      else
      {
        (void)_snwprintf(pwOut, uCap, L"%ls\\Desktop", awHome);
        pwOut[uCap - 1u] = L'\0';
      }
    }
    else
    {
      (void)_snwprintf(pwOut, uCap, L"%ls\\Desktop", awHome);
      pwOut[uCap - 1u] = L'\0';
    }
  }
  else
  {
    if (0 == MultiByteToWideChar(CP_UTF8, 0u, pcDirUtf8, -1, pwOut, (int)uCap))
    {
      (void)lstrcpynW(pwOut, L".", (int)uCap);
    }
    pwOut[uCap - 1u] = L'\0';
  }
  for (i = 0u; (i < uCap) && (L'\0' != pwOut[i]); i++)
  {
    if (L'/' == pwOut[i]) pwOut[i] = L'\\';
  }
  while ((i > 1u) && (L'\\' == pwOut[i - 1u]) && !((3u == i) && (L':' == pwOut[1])))
  {
    pwOut[--i] = L'\0';
  }
}

static void yw__ensure_dir_recursive_w(dm_in const wchar_t *pwDir)
{
  wchar_t awTmp[MAX_PATH];
  size_t uLen = 0u;
  size_t i = 0u;
  if ((NULL == pwDir) || (L'\0' == pwDir[0]))
  {
    return;
  }
  (void)lstrcpynW(awTmp, pwDir, MAX_PATH);
  uLen = wcslen(awTmp);
  if ((uLen >= 2u) && (L':' == awTmp[1]))
  {
    i = 3u;
  }
  else if ((uLen >= 2u) && (L'\\' == awTmp[0]) && (L'\\' == awTmp[1]))
  {
    i = 2u;
    while ((i < uLen) && (L'\\' != awTmp[i])) i++;
    if (i < uLen) i++;
    while ((i < uLen) && (L'\\' != awTmp[i])) i++;
    if (i < uLen) i++;
  }
  for (; i < uLen; i++)
  {
    if (L'\\' == awTmp[i])
    {
      awTmp[i] = L'\0';
      (void)CreateDirectoryW(awTmp, NULL);
      awTmp[i] = L'\\';
    }
  }
  (void)CreateDirectoryW(awTmp, NULL);
}

int yw_cap_save_bgra_png(dm_in const uint8 *pu8Bgra, dm_in int32 i32W, dm_in int32 i32H,
                         dm_in const char *pcSaveDirUtf8, dm_out char *pcOutPathUtf8,
                         dm_in size_t uOutCap)
{
  wchar_t awDir[MAX_PATH];
  wchar_t awFull[MAX_PATH];
  SYSTEMTIME stNow;
  IStream *pMemStream = NULL;
  HGLOBAL hMem = NULL;
  STATSTG stStat;
  int iOk = 0;

  if ((NULL == pu8Bgra) || (i32W <= 0) || (i32H <= 0))
  {
    return 0;
  }
  yw__resolve_save_dir_w(pcSaveDirUtf8, awDir, MAX_PATH);
  yw__ensure_dir_recursive_w(awDir);
  GetLocalTime(&stNow);
  (void)_snwprintf(awFull, MAX_PATH, L"%ls\\一苇截图 %04u-%02u-%02u %02u.%02u.%02u.png", awDir,
                   (unsigned int)stNow.wYear, (unsigned int)stNow.wMonth, (unsigned int)stNow.wDay,
                   (unsigned int)stNow.wHour, (unsigned int)stNow.wMinute,
                   (unsigned int)stNow.wSecond);
  awFull[MAX_PATH - 1] = L'\0';

  if (SUCCEEDED(CreateStreamOnHGlobal(NULL, TRUE, &pMemStream)) && (NULL != pMemStream))
  {
    if ((0 != yw__wic_encode_png_to_stream(pu8Bgra, i32W, i32H, pMemStream)) &&
        SUCCEEDED(IStream_Stat(pMemStream, &stStat, STATFLAG_NONAME)) &&
        SUCCEEDED(GetHGlobalFromStream(pMemStream, &hMem)) && (NULL != hMem))
    {
      const void *pvData = GlobalLock(hMem);
      DWORD dwLen = (DWORD)stStat.cbSize.QuadPart;
      if ((NULL != pvData) && (dwLen > 0u))
      {
        HANDLE hFile = CreateFileW(awFull, GENERIC_WRITE, 0u, NULL, CREATE_ALWAYS,
                                   FILE_ATTRIBUTE_NORMAL, NULL);
        if (INVALID_HANDLE_VALUE != hFile)
        {
          DWORD dwWritten = 0u;
          if ((0 != WriteFile(hFile, pvData, dwLen, &dwWritten, NULL)) && (dwWritten == dwLen))
          {
            iOk = 1;
          }
          (void)CloseHandle(hFile);
        }
      }
      if (NULL != pvData)
      {
        (void)GlobalUnlock(hMem);
      }
    }
    IStream_Release(pMemStream);
  }
  if ((0 != iOk) && (NULL != pcOutPathUtf8) && (uOutCap > 0u))
  {
    int iN = WideCharToMultiByte(CP_UTF8, 0u, awFull, -1, pcOutPathUtf8, (int)uOutCap, NULL, NULL);
    if (iN <= 0)
    {
      pcOutPathUtf8[0] = '\0';
    }
  }
  return iOk;
}

int yw_cap_copy_bgra_clipboard(dm_in HWND hwnd, dm_in const uint8 *pu8Bgra, dm_in int32 i32W,
                               dm_in int32 i32H)
{
  size_t uStride = (size_t)i32W * 4u;
  size_t uImgBytes = uStride * (size_t)i32H;
  HGLOBAL hDib = NULL;
  HGLOBAL hPng = NULL;
  IStream *pStream = NULL;
  UINT uPngFmt = RegisterClipboardFormatW(L"PNG");
  int iOk = 0;

  if ((NULL == pu8Bgra) || (i32W <= 0) || (i32H <= 0))
  {
    return 0;
  }
  hDib = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + uImgBytes);
  if (NULL == hDib)
  {
    return 0;
  }
  {
    uint8 *pDst = (uint8 *)GlobalLock(hDib);
    if (NULL != pDst)
    {
      BITMAPINFOHEADER *pHdr = (BITMAPINFOHEADER *)(void *)pDst;
      uint8 *pPix = pDst + sizeof(BITMAPINFOHEADER);
      int32 y = 0;
      memset(pHdr, 0, sizeof(*pHdr));
      pHdr->biSize = (DWORD)sizeof(BITMAPINFOHEADER);
      pHdr->biWidth = i32W;
      pHdr->biHeight = i32H;
      pHdr->biPlanes = 1u;
      pHdr->biBitCount = 32u;
      pHdr->biCompression = BI_RGB;
      pHdr->biSizeImage = (DWORD)uImgBytes;
      for (y = 0; y < i32H; y++)
      {
        memcpy(pPix + ((size_t)(i32H - 1 - y) * uStride), pu8Bgra + ((size_t)y * uStride), uStride);
      }
      (void)GlobalUnlock(hDib);
    }
  }

  if ((0u != uPngFmt) && SUCCEEDED(CreateStreamOnHGlobal(NULL, FALSE, &pStream)) &&
      (NULL != pStream))
  {
    if (0 != yw__wic_encode_png_to_stream(pu8Bgra, i32W, i32H, pStream))
    {
      (void)GetHGlobalFromStream(pStream, &hPng);
    }
    IStream_Release(pStream);
  }

  if (OpenClipboard(hwnd))
  {
    (void)EmptyClipboard();
    if (NULL != SetClipboardData(CF_DIB, hDib))
    {
      hDib = NULL;
      iOk = 1;
    }
    if ((NULL != hPng) && (0u != uPngFmt) && (NULL != SetClipboardData(uPngFmt, hPng)))
    {
      hPng = NULL;
    }
    (void)CloseClipboard();
  }
  if (NULL != hDib) (void)GlobalFree(hDib);
  if (NULL != hPng) (void)GlobalFree(hPng);
  return iOk;
}

int yw_cap_copy_utf8_clipboard(dm_in HWND hwnd, dm_in const char *pcUtf8)
{
  int iW = 0;
  HGLOBAL hMem = NULL;
  wchar_t *pwDst = NULL;
  int iOk = 0;

  if ((NULL == pcUtf8) || ('\0' == pcUtf8[0]))
  {
    return 0;
  }
  iW = MultiByteToWideChar(CP_UTF8, 0u, pcUtf8, -1, NULL, 0);
  if (iW <= 1)
  {
    return 0;
  }
  hMem = GlobalAlloc(GMEM_MOVEABLE, (size_t)iW * sizeof(wchar_t));
  if (NULL == hMem)
  {
    return 0;
  }
  pwDst = (wchar_t *)GlobalLock(hMem);
  if (NULL != pwDst)
  {
    (void)MultiByteToWideChar(CP_UTF8, 0u, pcUtf8, -1, pwDst, iW);
    (void)GlobalUnlock(hMem);
    if (OpenClipboard(hwnd))
    {
      (void)EmptyClipboard();
      if (NULL != SetClipboardData(CF_UNICODETEXT, hMem))
      {
        hMem = NULL;
        iOk = 1;
      }
      (void)CloseClipboard();
    }
  }
  if (NULL != hMem)
  {
    (void)GlobalFree(hMem);
  }
  return iOk;
}
