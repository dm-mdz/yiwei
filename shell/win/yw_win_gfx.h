/**
 ******************************************************************************
 * @file    yw_win_gfx.h
 * @brief   Windows 32bpp 预乘 BGRA 软件抗锯齿绘制原语与分层窗辅助（纯 user32/gdi32，0 外部依赖）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_WIN_GFX_H
#define YW_WIN_GFX_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "yw_shell_brand.h"
#include <dm/type.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

typedef struct yw_gfx_rgb
{
  uint8 u8R;
  uint8 u8G;
  uint8 u8B;
} yw_gfx_rgb_st;

typedef struct yw_gfx_surface
{
  HDC hDc;
  HBITMAP hBmp;
  uint8 *pu8Bits;
  int iW;
  int iH;
} yw_gfx_surface_st;

#define YW_GFX_RGB_INIT_HEX(hex)                                                                   \
  {YW_SHELL_HEX_R(hex), YW_SHELL_HEX_G(hex), YW_SHELL_HEX_B(hex)}

static inline yw_gfx_rgb_st yw_gfx_rgb(dm_in uint8 u8R, dm_in uint8 u8G, dm_in uint8 u8B)
{
  yw_gfx_rgb_st stC;
  stC.u8R = u8R;
  stC.u8G = u8G;
  stC.u8B = u8B;
  return stC;
}

static inline yw_gfx_rgb_st yw_gfx_rgb_hex(dm_in uint32 u32Hex)
{
  return yw_gfx_rgb(YW_SHELL_HEX_R(u32Hex), YW_SHELL_HEX_G(u32Hex), YW_SHELL_HEX_B(u32Hex));
}

/* 32bpp top-down DIB 画布创建（清零像素）、释放与 UpdateLayeredWindow 提交 */
int yw_gfx_surface_init(dm_out yw_gfx_surface_st *pstSurf, dm_in HDC hScreen, dm_in int iW,
                        dm_in int iH);
void yw_gfx_surface_fini(dm_io yw_gfx_surface_st *pstSurf);
void yw_gfx_present_layered(dm_in HWND hwnd, dm_in HDC hScreen,
                            dm_in const yw_gfx_surface_st *pstSurf, dm_in POINT ptDst);

/* 32bpp 预乘 BGRA 像素混合（AC_SRC_ALPHA 契约，自动钳制通道 <= outA） */
void yw_gfx_blend_px(dm_io uint8 *pu8Buf, dm_in int iW, dm_in int iH, dm_in int iX, dm_in int iY,
                     dm_in yw_gfx_rgb_st stCol, dm_in float fAlpha);

/* 抗锯齿填充圆角矩形（可选 1px 描边） */
void yw_gfx_fill_rrect(dm_io uint8 *pu8Buf, dm_in int iW, dm_in int iH, dm_in RECT rc,
                       dm_in float fRad, dm_in yw_gfx_rgb_st stFill, dm_in float fAlpha,
                       dm_in int bBorder, dm_in yw_gfx_rgb_st stBorder, dm_in float fBorderA);

/* 抗锯齿实心圆、圆环与线段 */
void yw_gfx_fill_circle(dm_io uint8 *pu8Buf, dm_in int iW, dm_in int iH, dm_in float fCx,
                        dm_in float fCy, dm_in float fRad, dm_in yw_gfx_rgb_st stCol,
                        dm_in float fAlpha);
void yw_gfx_stroke_ring(dm_io uint8 *pu8Buf, dm_in int iW, dm_in int iH, dm_in float fCx,
                        dm_in float fCy, dm_in float fRad, dm_in float fThick,
                        dm_in yw_gfx_rgb_st stCol, dm_in float fAlpha);
void yw_gfx_stroke_seg(dm_io uint8 *pu8Buf, dm_in int iW, dm_in int iH, dm_in float fX0,
                       dm_in float fY0, dm_in float fX1, dm_in float fY1, dm_in float fThick,
                       dm_in yw_gfx_rgb_st stCol, dm_in float fAlpha);

/* 柔和圆角投影 */
void yw_gfx_draw_shadow(dm_io uint8 *pu8Buf, dm_in int iW, dm_in int iH, dm_in RECT rcBox,
                        dm_in float fRad, dm_in float fOffY, dm_in float fBlur,
                        dm_in float fMaxAlpha);

/* Microsoft YaHei UI 抗锯齿字体、文本测量与 32bpp 预乘文字渲染 */
HFONT yw_gfx_create_font(dm_in int iPx, dm_in int iWeight);
SIZE yw_gfx_measure_text(dm_in HDC hScreen, dm_in const wchar_t *pwText, dm_in int iPx,
                         dm_in int iWeight);
void yw_gfx_draw_text_aa(dm_io yw_gfx_surface_st *pstScratch, dm_io uint8 *pu8Dst, dm_in int iDstW,
                         dm_in int iDstH, dm_in int iDstX, dm_in int iDstY, dm_in int iBoxW,
                         dm_in int iBoxH, dm_in HFONT hFont, dm_in const wchar_t *pwText,
                         dm_in int iTextLen, dm_in yw_gfx_rgb_st stCol, dm_in float fAlpha,
                         dm_in UINT uFmt);
void yw_gfx_draw_text_aa_once(dm_in HDC hScreen, dm_io uint8 *pu8Dst, dm_in int iDstW,
                              dm_in int iDstH, dm_in RECT rc, dm_in const wchar_t *pwText,
                              dm_in int iPx, dm_in int iWeight, dm_in yw_gfx_rgb_st stCol,
                              dm_in float fAlpha, dm_in UINT uFmt);

#ifdef __cplusplus
}
#endif

#endif /* YW_WIN_GFX_H */
