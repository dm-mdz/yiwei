/**
 ******************************************************************************
 * @file    yw_cap_win_annot.h
 * @brief   Windows 原生截图矢量标注、动态 GDI+ 抗锯齿绘图标/圆角引擎、
 *          Undo/Redo/偏移、BGRA/RGBA 互换与 PNG/剪贴板导出契约。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_CAP_WIN_ANNOT_H
#define YW_CAP_WIN_ANNOT_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <dm/type.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_CAP_ANNOT_MAX 128u
#define YW_CAP_PEN_PTS_MAX 512u
#define YW_CAP_TEXT_MAX 256u

#define YW_ARGB(a, r, g, b) \
  (((DWORD)(uint8)(a) << 24) | ((DWORD)(uint8)(r) << 16) | ((DWORD)(uint8)(g) << 8) | (DWORD)(uint8)(b))

#define YW_CR_ARGB(a, cr) \
  YW_ARGB((a), GetRValue(cr), GetGValue(cr), GetBValue(cr))

typedef enum yw_cap_annot_tool
{
  YW_ANNOT_NONE = 0,
  YW_ANNOT_RECT = 1,
  YW_ANNOT_ELLIPSE = 2,
  YW_ANNOT_ARROW = 3,
  YW_ANNOT_PEN = 4,
  YW_ANNOT_MOSAIC = 5,
  YW_ANNOT_TEXT = 6
} yw_cap_annot_tool_et;

typedef enum yw_cap_icon_id
{
  YW_ICON_RECT = 0,
  YW_ICON_ELLIPSE = 1,
  YW_ICON_ARROW = 2,
  YW_ICON_PEN = 3,
  YW_ICON_TEXT = 4,
  YW_ICON_MOSAIC = 5,
  YW_ICON_OCR = 6,
  YW_ICON_LONG = 7,
  YW_ICON_UNDO = 8,
  YW_ICON_REDO = 9,
  YW_ICON_PIN = 10,
  YW_ICON_SAVE = 11,
  YW_ICON_CANCEL = 12,
  YW_ICON_DONE = 13
} yw_cap_icon_id_et;

typedef struct yw_cap_annot_item
{
  yw_cap_annot_tool_et eTool;
  COLORREF crColor;
  int32 i32Width; /* 线宽像素；YW_ANNOT_TEXT 时存放字号像素 */
  RECT rcBounds;  /* 相对虚拟桌面像素坐标 */
  POINT stStart;
  POINT stEnd;
  POINT astPts[YW_CAP_PEN_PTS_MAX];
  uint32 u32PtCnt;
  wchar_t awText[YW_CAP_TEXT_MAX];
} yw_cap_annot_item_st;

typedef struct yw_cap_annot_stack
{
  yw_cap_annot_item_st astItems[YW_CAP_ANNOT_MAX];
  uint32 u32Count;
  uint32 u32RedoTop;
} yw_cap_annot_stack_st;

/* 标注栈操作：清空 / 压栈 / 撤销 / 重做 / 平移（含 Redo 栈） */
void yw_cap_annot_reset(dm_out yw_cap_annot_stack_st *pstSt);
int yw_cap_annot_push(dm_io yw_cap_annot_stack_st *pstSt, dm_in const yw_cap_annot_item_st *pstItem);
int yw_cap_annot_undo(dm_io yw_cap_annot_stack_st *pstSt);
int yw_cap_annot_redo(dm_io yw_cap_annot_stack_st *pstSt);
void yw_cap_annot_offset(dm_io yw_cap_annot_stack_st *pstSt, dm_in int32 i32Dx, dm_in int32 i32Dy);

/* 在目标 32bpp BGRA 位图与 HDC 上绘制全部已提交标注（以及可选正在拖拽的预览项） */
void yw_cap_annot_render(dm_io HDC hdc, dm_io uint8 *pu8Bgra, dm_in int32 i32BufW,
                         dm_in int32 i32BufH, dm_in int32 i32OffX, dm_in int32 i32OffY,
                         dm_in const yw_cap_annot_stack_st *pstSt,
                         dm_in const yw_cap_annot_item_st *pstPreview);

/* 动态 GDI+ Flat C API 抗锯齿渲染引擎（失败自动降级纯 GDI） */
void yw_cap_gfx_init(void);
void yw_cap_gfx_shutdown(void);
void yw_cap_gfx_fill_rrect(dm_io HDC hdc, dm_in const RECT *prc, dm_in float fRad,
                           dm_in DWORD dwArgb);
void yw_cap_gfx_stroke_rrect(dm_io HDC hdc, dm_in const RECT *prc, dm_in float fRad,
                             dm_in float fWidth, dm_in DWORD dwArgb);
void yw_cap_gfx_draw_shadow_rrect(dm_io HDC hdc, dm_in const RECT *prc, dm_in float fRad,
                                  dm_in float fScale);
void yw_cap_gfx_fill_rect_alpha(dm_io HDC hdc, dm_in const RECT *prc, dm_in DWORD dwArgb);
void yw_cap_gfx_draw_circle(dm_io HDC hdc, dm_in float fCx, dm_in float fCy, dm_in float fDiam,
                            dm_in DWORD dwFillArgb, dm_in DWORD dwStrokeArgb,
                            dm_in float fStrokeW);
void yw_cap_gfx_draw_icon(dm_io HDC hdc, dm_in yw_cap_icon_id_et eIcon, dm_in const RECT *prc,
                          dm_in float fScale, dm_in DWORD dwArgb);
void yw_cap_gfx_draw_badge(dm_io HDC hdc, dm_in const wchar_t *pwText, dm_in const RECT *prc,
                           dm_in float fRad, dm_in int32 i32FontPx, dm_in int bMedium);
HBITMAP yw_cap_create_dib32(dm_in int32 i32W, dm_in int32 i32H, dm_out uint8 **ppu8Bits);
HFONT yw_cap_gfx_font(dm_in int32 i32Px, dm_in int iWeight);
void yw_cap_gfx_measure_text(dm_io HDC hdc, dm_in const wchar_t *pwTxt, dm_in int32 i32Px,
                             dm_in int iWeight, dm_out SIZE *pstSz);
void yw_cap_gfx_draw_panel_btn(dm_io HDC hdc, dm_in const RECT *prc, dm_in const wchar_t *pwTxt,
                               dm_in int bGold, dm_in int bHover, dm_in float fRad);
void yw_cap_gfx_update_long_cutout(dm_io HWND hwndFrame, dm_in const RECT *prcMonScr,
                                   dm_in const RECT *prcSelScr, dm_in int32 i32BorderPx);

/* 显式 BGRA -> RGBA（置 Alpha=0xFF）与 RGBA -> BGRA 通道转换 */
void yw_cap_bgra_to_rgba(dm_in const uint8 *pu8Bgra, dm_in uint32 u32W, dm_in uint32 u32H,
                         dm_in uint32 u32BgraStride, dm_out uint8 *pu8RgbaOut);
void yw_cap_rgba_to_bgra(dm_in const uint8 *pu8Rgba, dm_in uint32 u32W, dm_in uint32 u32H,
                         dm_in uint32 u32RgbaStride, dm_out uint8 *pu8BgraOut);

/* 将 32bpp top-down BGRA 位图编码为 PNG 并保存到指定 UTF-8 路径（递归建目录） */
int yw_cap_save_bgra_png(dm_in const uint8 *pu8Bgra, dm_in int32 i32W, dm_in int32 i32H,
                         dm_in const char *pcSaveDirUtf8, dm_out char *pcOutPathUtf8,
                         dm_in size_t uOutCap);

/* 将 32bpp top-down BGRA 位图同时以 CF_DIB + PNG 格式写入系统剪贴板 */
int yw_cap_copy_bgra_clipboard(dm_in HWND hwnd, dm_in const uint8 *pu8Bgra, dm_in int32 i32W,
                               dm_in int32 i32H);

/* 将 UTF-8 文本写入系统剪贴板 (CF_UNICODETEXT) */
int yw_cap_copy_utf8_clipboard(dm_in HWND hwnd, dm_in const char *pcUtf8);

#ifdef __cplusplus
}
#endif

#endif /* YW_CAP_WIN_ANNOT_H */
