/**
 ******************************************************************************
 * @file    yw_cap_win_internal.h
 * @brief   Windows 截图子系统内部共享结构与跨单元声明（overlay / long / pin）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#ifndef YW_CAP_WIN_INTERNAL_H
#define YW_CAP_WIN_INTERNAL_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>

#include "capture/yw_cap_plat.h"
#include "capture/yw_stitch.h"
#include "yw_cap_win_annot.h"
#include "yw_cap_win_ocr.h"

#include <dm/errno.h>
#include <dm/mem.h>

#define YW__CAP_HOST_CLS L"YiweiCapHostCls"
#define YW__CAP_OVL_CLS L"YiweiCapOverlayCls"
#define YW__CAP_PIN_CLS L"YiweiCapPinCls"
#define YW__CAP_LONG_FRAME_CLS L"YiweiCapLongFrameCls"
#define YW__CAP_LONG_PANEL_CLS L"YiweiCapLongPanelCls"

#define WM_YW_CAP_CMD (WM_APP + 0x30u)
#define WM_YW_CAP_OCR_DONE (WM_APP + 0x31u)
#define YW__CAP_LONG_TIMER_ID 31u
#define YW__CAP_TIP_TIMER_ID 32u
#define YW__CAP_TOAST_TIMER_ID 33u
#define YW__CAP_PIN_TOAST_TIMER_ID 34u

#define YW__CAP_LONG_TICK_MS 120u
#define YW__CAP_TIP_DELAY_MS 250u
#define YW__CAP_TOAST_MS 1100u
#define YW__CAP_CMD_Q_CAP 32u
#define YW__CAP_TB_BTN_CNT 14u
#define YW__CAP_COLOR_CNT 6u
#define YW__CAP_SIZE_CNT 3u

#define YW__IDM_PIN_COPY 6101u
#define YW__IDM_PIN_SAVE 6102u
#define YW__IDM_PIN_CLOSE 6103u
#define YW__IDC_TEXT_EDIT 6201
#define YW__LONG_HK_ESC 6301
#define YW__WDA_EXCLUDEFROMCAPTURE 0x00000011u
#define YW__DWMWA_CORNER_PREF 33u
#define YW__DWMWCP_ROUND 2u

typedef struct yw_cap_pin_wnd yw_cap_pin_wnd_st;
typedef struct yw_cap_win_plat yw_cap_win_plat_st;

typedef enum yw_cap_long_drive
{
  YW_LDRIVE_MANUAL = 0,
  YW_LDRIVE_AUTO = 1,
  YW_LDRIVE_SEEK = 2
} yw_cap_long_drive_et;

enum
{
  YW__TB_RECT = 0,
  YW__TB_ELLIPSE,
  YW__TB_ARROW,
  YW__TB_PEN,
  YW__TB_TEXT,
  YW__TB_MOSAIC,
  YW__TB_OCR,
  YW__TB_LONG,
  YW__TB_UNDO,
  YW__TB_REDO,
  YW__TB_PIN,
  YW__TB_SAVE,
  YW__TB_CANCEL,
  YW__TB_DONE
};

struct yw_cap_pin_wnd
{
  yw_cap_win_plat_st *pstPlat;
  HWND hwnd;
  HBITMAP hbm;
  uint8 *pu8Bits;
  int32 i32SrcW, i32SrcH;
  double dZoom;
  int bDragging;
  POINT stDragOff;
  wchar_t awToast[32];
};

typedef struct yw_cap_ocr_job
{
  HWND hwndTarget;
  uint32 u32Gen;
  uint8 *pu8Bgra;
  int32 i32W, i32H;
  int iRc;
  yw_win_ocr_result_st stRes;
} yw_cap_ocr_job_st;

typedef struct yw_cap_tb_btn
{
  yw_cap_icon_id_et eIcon;
  const wchar_t *pwTip;
  RECT rc;
} yw_cap_tb_btn_st;

struct yw_cap_win_plat
{
  yw_cap_core_t *pstCore;
  HINSTANCE hInst;
  HWND hwndHost, hwndOverlay, hwndTextEdit, hwndPrevFg, hwndLongFrame, hwndLongPanel;
  WNDPROC pfEditOldProc;
  HFONT hEditFont;
  char acSaveDir[YW_CAP_PATH_MAX];

  CRITICAL_SECTION stCmdCs;
  yw_cap_cmd_st astCmdQ[YW__CAP_CMD_Q_CAP];
  uint32 u32CmdHead, u32CmdTail;
  int bQuitPosted;

  int32 i32VirtX, i32VirtY, i32VirtW, i32VirtH;
  HBITMAP hbmFrozen, hbmDim, hbmBack;
  uint8 *pu8FrozenBits, *pu8DimBits, *pu8BackBits;

  uint8 u8Mode;
  int bHasSel, bSelecting, bMovingSel, bResizingSel, bHasHoverWnd, bDrawingAnnot;
  int32 i32ResizeIdx, i32CurDpi, i32SelDpi;
  POINT stDragStart;
  RECT rcSel, rcSelOrig, rcHoverWnd, rcCurMon, rcSelMon;

  yw_cap_annot_tool_et eTool;
  int32 i32SizeIdx, i32ColorIdx;
  COLORREF crDrawColor;
  yw_cap_annot_stack_st stAnnot;
  yw_cap_annot_item_st stPreview;
  POINT stEditOrigin;
  RECT rcEditLast;

  uint32 u32OcrGen;
  int bOcrBusy, bOcrActive, bOcrPicking, bOcrHasPick;
  POINT stOcrPress;
  int32 i32OcrAnchor, i32OcrFocus;
  int32 *pi32OcrRows;
  yw_win_ocr_result_st stOcrRes;

  int32 i32HoverTb, i32TipTb, bTipVisible, i32HoverOcrBtn;
  wchar_t awToast[128];

  RECT rcModePill, rcTabShot, rcTabLong, rcToolbar, rcStyleBar, rcOcrBar;
  RECT rcTbDiv1, rcTbDiv2, rcStyleDiv;
  RECT arcSizeDots[YW__CAP_SIZE_CNT], arcColorDots[YW__CAP_COLOR_CNT];
  RECT rcOcrLabel, rcOcrAllBtn, rcOcrCopyBtn;
  yw_cap_tb_btn_st astTbBtns[YW__CAP_TB_BTN_CNT];

  int bLongRunning, bLongLost, bLongEscReg, bLongEscDown;
  yw_stitch_t *pstStitch;
  yw_cap_long_drive_et eLongDrive;
  int32 i32LongScrollDir, i32LongDpi, i32LongHoverBtn, i32LongTailW, i32LongTailH;
  uint32 u32LongIdleTicks, u32LongWrongTicks, u32LongSeekTicks;
  RECT rcLongSelScr, rcLongMonScr, rcLongPreview, rcLongStatus;
  RECT rcLongAutoBtn, rcLongBackBtn, rcLongCancelBtn, rcLongSaveBtn, rcLongDoneBtn;
  HBITMAP hbmLongTail;
  wchar_t awLongStatus[128];

  yw_cap_pin_wnd_st *apstPins[YW_CAP_PIN_LIMIT];
};

/* yw_cap_plat_win.c 共享辅助 */
int32 yw_cap_win_scale(dm_in int32 i32Px, dm_in int32 i32Dpi);
void yw_cap_win_mon_for_client_pt(dm_in const yw_cap_win_plat_st *pP, dm_in POINT ptClient,
                                  dm_out RECT *prcClientMon, dm_out int32 *pi32Dpi);
void yw_cap_win_show_toast(dm_io yw_cap_win_plat_st *pP, dm_in const wchar_t *pwMsg, dm_in UINT uMs);
void yw_cap_win_close_overlay(dm_io yw_cap_win_plat_st *pP, dm_in uint8 u8EvKind,
                              dm_in int32 i32Err, dm_in const char *pcPath);
void yw_cap_win_commit_text_edit(dm_io yw_cap_win_plat_st *pP, dm_in int bAccept);
void yw_cap_win_ocr_off(dm_io yw_cap_win_plat_st *pP);

/* yw_cap_win_pin.c */
LRESULT CALLBACK yw_cap_pin_wnd_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
int yw_cap_pin_create_from_bgra(dm_io yw_cap_win_plat_st *pP, dm_in const uint8 *pu8Bgra,
                                dm_in int32 i32W, dm_in int32 i32H, dm_in int32 i32ScrX,
                                dm_in int32 i32ScrY);

/* yw_cap_win_long.c */
void yw_cap_long_destroy_windows(dm_io yw_cap_win_plat_st *pP);
void yw_cap_long_start(dm_io yw_cap_win_plat_st *pP);
LRESULT CALLBACK yw_cap_long_frame_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
LRESULT CALLBACK yw_cap_long_panel_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

#endif /* YW_CAP_WIN_INTERNAL_H */
