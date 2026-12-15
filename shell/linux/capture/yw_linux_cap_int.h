/**
 ******************************************************************************
 * @file    yw_linux_cap_int.h
 * @brief   Linux 截图子系统内部共享结构与跨单元声明（Wayland/GTK4/Cairo/OCR/长截屏/贴图）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_LINUX_CAP_INT_H
#define YW_LINUX_CAP_INT_H

#include "capture/yw_cap_plat.h"
#include "capture/yw_stitch.h"

#include <cairo/cairo.h>
#include <dm/adapter.h>
#include <dm/errno.h>
#include <dm/mem.h>
#include <gio/gio.h>
#include <gtk/gtk.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_LNX_CAP_CMD_Q_CAP 32u
#define YW_LNX_ANNOT_MAX 128u
#define YW_LNX_PEN_PTS_MAX 512u
#define YW_LNX_TEXT_MAX 256u
#define YW_LNX_COLOR_CNT 6u
#define YW_LNX_SIZE_CNT 3u
#define YW_LNX_TB_BTN_CNT 14u

/* 品牌主视觉色板（0xRRGGBB）：宣纸白 / 墨黑 / 品牌苇金 / 警示红 / 分隔线 */
#define YW_LNX_COL_PAPER 0xFFFFFFu
#define YW_LNX_COL_WARM_PAPER 0xFAF9F6u
#define YW_LNX_COL_INK 0x1A1A1Au
#define YW_LNX_COL_GOLD 0xF2B705u
#define YW_LNX_COL_RED 0xE03A2Eu
#define YW_LNX_COL_GREEN 0x2EB85Cu
#define YW_LNX_COL_BLUE 0x2B6EF2u
#define YW_LNX_COL_DANGER 0xC24A32u
#define YW_LNX_COL_DIV 0xE3E3DEu

typedef struct yw_lnx_pt
{
  int32 i32X;
  int32 i32Y;
} yw_lnx_pt_st;

typedef struct yw_lnx_rect
{
  int32 i32X;
  int32 i32Y;
  int32 i32W;
  int32 i32H;
} yw_lnx_rect_st;

/* 直线非预乘 RGBA8888 图像缓冲（与 yw_stitch / libpng / Tesseract 统一格式） */
typedef struct yw_lnx_img
{
  uint8 *pu8Rgba;
  uint32 u32W;
  uint32 u32H;
  uint32 u32Stride;
} yw_lnx_img_st;

typedef struct yw_lnx_buf
{
  uint8 *pu8Data;
  size_t uLen;
  size_t uCap;
} yw_lnx_buf_st;

typedef enum yw_lnx_tool
{
  YW_LNX_TOOL_NONE = 0,
  YW_LNX_TOOL_RECT = 1,
  YW_LNX_TOOL_ELLIPSE = 2,
  YW_LNX_TOOL_ARROW = 3,
  YW_LNX_TOOL_PEN = 4,
  YW_LNX_TOOL_TEXT = 5,
  YW_LNX_TOOL_MOSAIC = 6
} yw_lnx_tool_et;

typedef enum yw_lnx_tb_id
{
  YW_LNX_TB_RECT = 0,
  YW_LNX_TB_ELLIPSE = 1,
  YW_LNX_TB_ARROW = 2,
  YW_LNX_TB_PEN = 3,
  YW_LNX_TB_TEXT = 4,
  YW_LNX_TB_MOSAIC = 5,
  YW_LNX_TB_OCR = 6,
  YW_LNX_TB_LONG = 7,
  YW_LNX_TB_UNDO = 8,
  YW_LNX_TB_REDO = 9,
  YW_LNX_TB_PIN = 10,
  YW_LNX_TB_SAVE = 11,
  YW_LNX_TB_CANCEL = 12,
  YW_LNX_TB_DONE = 13
} yw_lnx_tb_id_et;

typedef struct yw_lnx_text_style
{
  int32 i32FontPx;
  uint32 u32Rgb;
  bool_t bBold;
} yw_lnx_text_style_st;

typedef struct yw_lnx_annot_item
{
  yw_lnx_tool_et eTool;
  uint32 u32Rgb;
  int32 i32Width;
  yw_lnx_pt_st stStart;
  yw_lnx_pt_st stEnd;
  yw_lnx_pt_st astPts[YW_LNX_PEN_PTS_MAX];
  uint32 u32PtCnt;
  char acText[YW_LNX_TEXT_MAX];
} yw_lnx_annot_item_st;

typedef struct yw_lnx_annot_stack
{
  yw_lnx_annot_item_st astItems[YW_LNX_ANNOT_MAX];
  uint32 u32Count;
  uint32 u32RedoTop;
} yw_lnx_annot_stack_st;

typedef enum yw_lnx_ocr_rc
{
  YW_LNX_OCR_OK = 0,
  YW_LNX_OCR_ERR_INVALID = -1,
  YW_LNX_OCR_ERR_UNAVAILABLE = -2,
  YW_LNX_OCR_ERR_NO_LANG = -3,
  YW_LNX_OCR_ERR_FAILED = -4
} yw_lnx_ocr_rc_et;

typedef struct yw_lnx_ocr_res
{
  char *pcText;
  uint32 u32Len;
  bool_t bHasChiSim;
  bool_t bHasEng;
  char acLangUsed[32];
} yw_lnx_ocr_res_st;

typedef struct yw_lnx_annot_xform
{
  int32 i32OffX;
  int32 i32OffY;
  double dBaseScaleX;
  double dBaseScaleY;
} yw_lnx_annot_xform_st;

typedef struct yw_lnx_pin_wnd yw_lnx_pin_wnd_st;
typedef struct yw_lnx_overlay yw_lnx_overlay_st;
typedef struct yw_lnx_scroll yw_lnx_scroll_st;
typedef struct yw_lnx_cap_plat yw_lnx_cap_plat_st;

/* 跨线程/跨 GSource 共享存活态令牌：后台线程与 idle 回调仅持令牌引用，destroy 时置 bDead 并销毁待派发源 */
typedef struct yw_lnx_plat_life
{
  dm_mutex_t stLock;
  uint32 u32Ref;
  bool_t bDead;
  yw_lnx_cap_plat_st *pstPlat;
  GSource *pstCmdIdle;
  GSList *pstPendingIdles;
} yw_lnx_plat_life_st;

struct yw_lnx_cap_plat
{
  yw_cap_core_t *pstCore;
  char acSaveDir[YW_CAP_PATH_MAX];
  GMainContext *pstMainCtx;
  GMainLoop *pstLoop;
  GMutex stCmdLock;
  yw_cap_cmd_st astCmdQ[YW_LNX_CAP_CMD_Q_CAP];
  uint32 u32CmdHead;
  uint32 u32CmdTail;
  bool_t bUiStarted;
  bool_t bGtkReady;
  bool_t bCssLoaded;
  bool_t bQuitRequested;
  uint32 u32OcrGen;
  uint32 u32ScrollGen;
  yw_lnx_plat_life_st *pstLife;
  yw_lnx_overlay_st *pstOverlay;
  yw_lnx_scroll_st *pstScroll;
  yw_lnx_pin_wnd_st *apstPins[YW_CAP_PIN_LIMIT];
  GtkWindow *pstOcrWin;
};

/* ==================== 图像、标注与 PNG/剪贴板工具（yw_linux_cap_annot.c） ==================== */
int yw_lnx_img_alloc(dm_in uint32 u32W, dm_in uint32 u32H, dm_out yw_lnx_img_st *pstOut);
void yw_lnx_img_free(dm_io yw_lnx_img_st *pstImg);
int yw_lnx_img_clone(dm_in const yw_lnx_img_st *pstSrc, dm_out yw_lnx_img_st *pstOut);
int yw_lnx_img_crop(dm_in const yw_lnx_img_st *pstSrc, dm_in const yw_lnx_rect_st *pstRect,
                    dm_out yw_lnx_img_st *pstOut);

cairo_surface_t *yw_lnx_img_to_cairo(dm_in const yw_lnx_img_st *pstImg);
int yw_lnx_cairo_to_img(dm_io cairo_surface_t *pstSurf, dm_out yw_lnx_img_st *pstOut);

void yw_lnx_utf8_copy_trunc(dm_out char *pcDst, dm_in size_t uDstCap, dm_in const char *pcSrc);
void yw_lnx_annot_reset(dm_out yw_lnx_annot_stack_st *pstSt);
int yw_lnx_annot_push(dm_io yw_lnx_annot_stack_st *pstSt,
                      dm_in const yw_lnx_annot_item_st *pstItem);
int yw_lnx_annot_undo(dm_io yw_lnx_annot_stack_st *pstSt);
int yw_lnx_annot_redo(dm_io yw_lnx_annot_stack_st *pstSt);

void yw_lnx_annot_render_cairo(dm_io cairo_t *pstCr, dm_in const yw_lnx_img_st *pstBase,
                               dm_in const yw_lnx_annot_xform_st *pstXf,
                               dm_in const yw_lnx_annot_stack_st *pstSt,
                               dm_in const yw_lnx_annot_item_st *pstPreview);
int yw_lnx_annot_render_rgba(dm_io yw_lnx_img_st *pstImg, dm_in const yw_lnx_pt_st *pstOff,
                             dm_in const yw_lnx_annot_stack_st *pstSt,
                             dm_in const yw_lnx_annot_item_st *pstPreview);

void yw_lnx_buf_free(dm_io yw_lnx_buf_st *pstBuf);
int yw_lnx_png_encode_mem(dm_in const yw_lnx_img_st *pstImg, dm_out yw_lnx_buf_st *pstOut);
int yw_lnx_png_save_file(dm_in const yw_lnx_img_st *pstImg, dm_in const char *pcSaveDir,
                         dm_out char *pcOutPath, dm_in size_t uOutCap);
int yw_lnx_png_load_file(dm_in const char *pcPath, dm_out yw_lnx_img_st *pstOut);

int yw_lnx_clip_set_png(dm_in const yw_lnx_img_st *pstImg);
int yw_lnx_clip_set_text(dm_in const char *pcUtf8);

/* ==================== Wayland / GNOME 抓屏、存活令牌与事件上报（yw_linux_capture.c） ==================== */
yw_lnx_plat_life_st *yw_lnx_life_ref(dm_io yw_lnx_plat_life_st *pstLife);
void yw_lnx_life_unref(dm_io yw_lnx_plat_life_st *pstLife);
bool_t yw_lnx_life_post_idle(dm_io yw_lnx_plat_life_st *pstLife, dm_in GSourceFunc pfCb,
                             dm_io void *pvData, dm_in GDestroyNotify pfDestroy);
bool_t yw_lnx_life_claim_idle(dm_io yw_lnx_plat_life_st *pstLife,
                              dm_out yw_lnx_cap_plat_st **ppstPlatOut);
int yw_lnx_grab_screen(dm_out yw_lnx_img_st *pstOut);
int yw_lnx_grab_area(dm_in const yw_lnx_rect_st *pstRect, dm_out yw_lnx_img_st *pstOut);
void yw_lnx_cap_emit_ev(dm_io yw_lnx_cap_plat_st *pstPlat, dm_in uint8 u8Kind,
                        dm_in bool_t bSessionEnd, dm_in int32 i32Err, dm_in const char *pcPath);
void yw_lnx_cap_ensure_css(dm_io yw_lnx_cap_plat_st *pstPlat);

typedef struct yw_lnx_bar_view
{
  int32 i32ViewW;
  int32 i32ViewH;
  uint8 u8Mode;
  yw_lnx_tool_et eTool;
  bool_t bOcrBusy;
  int32 i32ColorIdx;
  int32 i32SizeIdx;
  int32 i32HoverTab;
  int32 i32HoverTb;
  yw_lnx_rect_st stModePill;
  yw_lnx_rect_st stTabShot;
  yw_lnx_rect_st stTabLong;
  yw_lnx_rect_st stTbRect;
  yw_lnx_rect_st stTbDiv1;
  yw_lnx_rect_st stTbDiv2;
  yw_lnx_rect_st astTbBtns[YW_LNX_TB_BTN_CNT];
  yw_lnx_rect_st stStyleRect;
  yw_lnx_rect_st stStyleDiv;
  yw_lnx_rect_st astSizeDots[YW_LNX_SIZE_CNT];
  yw_lnx_rect_st astColDots[YW_LNX_COLOR_CNT];
} yw_lnx_bar_view_st;

/* ==================== 14 枚 20x20 矢量图标、浮层 UI 与 PangoCairo 文字（yw_linux_cap_icons.c） ==================== */
void yw_lnx_icon_draw_tb(dm_io cairo_t *pstCr, dm_in yw_lnx_tb_id_et eId,
                         dm_in const yw_lnx_rect_st *pstRc, dm_in uint32 u32Rgb);
void yw_lnx_text_draw(dm_io cairo_t *pstCr, dm_in const yw_lnx_pt_st *pstPos,
                      dm_in const char *pcUtf8, dm_in const yw_lnx_text_style_st *pstStyle);
void yw_lnx_ui_draw_mode_pill(dm_io cairo_t *pstCr, dm_in const yw_lnx_bar_view_st *pstBar);
void yw_lnx_ui_draw_toolbar(dm_io cairo_t *pstCr, dm_in const yw_lnx_bar_view_st *pstBar);
void yw_lnx_ui_draw_sel_chrome(dm_io cairo_t *pstCr, dm_in const yw_lnx_rect_st *pstSel,
                               dm_in const yw_lnx_rect_st *pstImgRc);
void yw_lnx_ui_draw_toast(dm_io cairo_t *pstCr, dm_in int32 i32ViewW, dm_in const char *pcToast);

/* ==================== 交互选区与标注覆盖层（yw_linux_cap_overlay.c） ==================== */
int yw_lnx_overlay_open(dm_io yw_lnx_cap_plat_st *pstPlat, dm_in uint8 u8Mode,
                        dm_io yw_lnx_img_st *pstFrozen);
void yw_lnx_overlay_close(dm_io yw_lnx_cap_plat_st *pstPlat, dm_in bool_t bEmitSessionEnd);

/* ==================== 贴图浮窗（yw_linux_cap_pin.c） ==================== */
int yw_lnx_pin_create(dm_io yw_lnx_cap_plat_st *pstPlat, dm_in const yw_lnx_img_st *pstImg);
void yw_lnx_pin_close_all(dm_io yw_lnx_cap_plat_st *pstPlat);

/* ==================== 离线 OCR（yw_linux_cap_ocr.c） ==================== */
int yw_lnx_ocr_probe_lang(dm_out char *pcDirOut, dm_in size_t uDirCap, dm_out char *pcLangOut,
                          dm_in size_t uLangCap);
int yw_lnx_ocr_recognize_rgba(dm_in const yw_lnx_img_st *pstImg, dm_out yw_lnx_ocr_res_st *pstOut);
void yw_lnx_ocr_res_free(dm_io yw_lnx_ocr_res_st *pstRes);
void yw_lnx_ocr_show_popup(dm_io yw_lnx_cap_plat_st *pstPlat, dm_in const char *pcText,
                           dm_in const char *pcTitle);
void yw_lnx_ocr_close_popup(dm_io yw_lnx_cap_plat_st *pstPlat);

/* ==================== 滚动长截屏（yw_linux_cap_scroll.c） ==================== */
int yw_lnx_scroll_export_rgba(dm_in const yw_stitch_t *pstSt, dm_out yw_lnx_img_st *pstOut);
int yw_lnx_scroll_export_png(dm_in const yw_stitch_t *pstSt, dm_in const char *pcSaveDir,
                             dm_out char *pcOutPath, dm_in size_t uOutCap);
int yw_lnx_scroll_start(dm_io yw_lnx_cap_plat_st *pstPlat, dm_in const yw_lnx_rect_st *pstSel,
                        dm_in const yw_lnx_img_st *pstFirstFrame);
void yw_lnx_scroll_abort(dm_io yw_lnx_cap_plat_st *pstPlat, dm_in bool_t bEmitSessionEnd);

#ifdef __cplusplus
}
#endif

#endif /* YW_LINUX_CAP_INT_H */
