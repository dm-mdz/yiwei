/**
 ******************************************************************************
 * @file    yw_tray_panel.c
 * @brief   Win11 原生圆角 312px 设置浮窗（滚动视图 + 组合热键录制 + Qwen3真实状态 + 全量热词）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#include "yw_tray_panel.h"
#include "yw_tray_aux.h"
#include "yw_tray_remote_asr.h"
#include "yw_win_res.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define YW__PANEL_CLASS L"YiweiTrayPopover312Class"
#define YW__PANEL_WIDTH_PX 312
#define YW__PANEL_MAX_H_DIP 620
#define YW__PANEL_MAX_ZONES 128u
#define YW__IDC_HW_EDIT 4001
#define YW__EM_SETCUEBANNER 0x1501u
#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0u
#endif
#ifndef MAPVK_VSC_TO_VK_EX
#define MAPVK_VSC_TO_VK_EX 3u
#endif
#ifndef YW_VERSION_WSTR
#ifdef YW_VERSION_STR
#define YW_VERSION_WSTR TEXT(YW_VERSION_STR)
#else
#define YW_VERSION_WSTR L"0.2.0"
#endif
#endif

typedef struct yw_panel_pal
{
  COLORREF crBg;
  COLORREF crSoft;
  COLORREF crHover;
  COLORREF crLine;
  COLORREF crInk;
  COLORREF crSub;
  COLORREF crGold;
  COLORREF crGreen;
  COLORREF crBlue;
  COLORREF crRed;
  COLORREF crRedSoft;
  COLORREF crTrackOff;
  COLORREF crBtnInvBg;
  COLORREF crBtnInvFg;
  COLORREF crScrollTrack;
  COLORREF crScrollThumb;
} yw_panel_pal_st;

typedef enum yw_zone_act
{
  YW_ZA_NONE = 0,
  YW_ZA_TOGGLE_VOICE = 1,
  YW_ZA_RECORD_HK = 2,
  YW_ZA_SET_VLANG = 3,
  YW_ZA_PICK_MIC = 4,
  YW_ZA_TOGGLE_FLOAT = 5,
  YW_ZA_TOGGLE_HW = 6,
  YW_ZA_ADD_HW = 7,
  YW_ZA_DEL_HW = 8,
  YW_ZA_TOGGLE_EXPAND = 9,
  YW_ZA_MODEL_ACT = 10,
  YW_ZA_MODEL_DEL = 11,
  YW_ZA_CYCLE_IDLE = 12,
  YW_ZA_TOGGLE_DICT = 13,
  YW_ZA_TOGGLE_AUTOSTART = 14,
  YW_ZA_CHECK_UPD = 15,
  YW_ZA_DO_UPD = 16,
  YW_ZA_TOGGLE_LANG = 17,
  YW_ZA_QUIT = 18,
  YW_ZA_SWITCH_TAB = 19,
  YW_ZA_SHOW_ABOUT = 20,
  YW_ZA_REMOTE_ASR = 21,
  YW_ZA_TOGGLE_VOICE_KEY_INT = 22
} yw_zone_act_et;

typedef struct yw_hit_zone
{
  RECT rc;
  yw_zone_act_et eAct;
  uint32 u32Param;
  int bRowHighlight;
} yw_hit_zone_st;

struct yw_tray_panel
{
  HINSTANCE hInst;
  HWND hwnd;
  HWND hwndHwEdit;
  WNDPROC pfnOrigEditProc;
  HFONT hEditFont;
  HBRUSH hEditBgBrush;
  HICON hAboutIcon;
  yw_tray_panel_ops_st stOps;
  yw_shell_p1_snapshot_st stSnap;
  yw_shell_p1_hotword_list_st stHw;
  yw_hk_rec_fsm_st stHkRec;
  wchar_t awNotice[128];
  int bVisible;
  int bExpanded;
  int bHwOpen;
  int bRecordingHk;
  int bAutostart;
  int bVoiceKeyInterrupt;
  int bAppsLight;
  int bMenuOpen;
  int bDwmRounded;
  int bDaemonConnected;
  int bQwenReady;
  yw_win_local_asr_info_st stLocalAsr;
  int bLargeDictReady;
  int bTrackLeave;
  int iHoverZone;
  POINT ptAnchor;
  int iContentH;
  int iViewH;
  int iBodyTop;
  int iScrollY;
  int iWheelAccum;

  yw_hit_zone_st astZones[YW__PANEL_MAX_ZONES];
  uint32 u32ZoneCnt;
};

static void yw__p_get_pal(dm_in int bAppsLight, dm_out yw_panel_pal_st *pstPal)
{
  static const yw_panel_pal_st s_stLight = {
      YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_PAPER_HEX),
      YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_WARM_GRAY_HEX),
      RGB(0xF1, 0xF0, 0xEC),
      RGB(0xE3, 0xE3, 0xDE),
      YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_INK_HEX),
      RGB(0x61, 0x64, 0x69),
      RGB(0xD9, 0x9B, 0x00),
      RGB(0x23, 0x86, 0x47),
      YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_UPDATE_BLUE_HEX),
      YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_ALERT_RED_HEX),
      RGB(0xFD, 0xF1, 0xEE),
      RGB(0xCC, 0xCB, 0xC6),
      YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_INK_HEX),
      YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_PAPER_HEX),
      RGB(0xF0, 0xEF, 0xEC),
      RGB(0xC4, 0xC3, 0xBE)};
  static const yw_panel_pal_st s_stDark = {
      RGB(0x26, 0x2C, 0x2F),
      RGB(0x30, 0x37, 0x3B),
      RGB(0x37, 0x40, 0x45),
      RGB(0x40, 0x47, 0x4B),
      RGB(0xF2, 0xF2, 0xF0),
      RGB(0x9D, 0xA4, 0xA9),
      YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_REED_GOLD_HEX),
      RGB(0x4C, 0xC3, 0x7A),
      RGB(0x4C, 0x8B, 0xFA),
      RGB(0xE5, 0x6B, 0x6F),
      RGB(0x3E, 0x24, 0x24),
      RGB(0x52, 0x58, 0x5C),
      YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_REED_GOLD_HEX),
      RGB(0x11, 0x11, 0x11),
      RGB(0x2D, 0x34, 0x38),
      RGB(0x58, 0x62, 0x68)};
  *pstPal = (0 != bAppsLight) ? s_stLight : s_stDark;
  return;
}

static void yw__p_rebuild_edit_theme(dm_io yw_tray_panel_t *pstP)
{
  yw_panel_pal_st stPal;
  HFONT hNewFont = NULL;

  yw__p_get_pal(pstP->bAppsLight, &stPal);
  if (NULL != pstP->hEditBgBrush)
  {
    (void)DeleteObject(pstP->hEditBgBrush);
    pstP->hEditBgBrush = NULL;
  }
  pstP->hEditBgBrush = CreateSolidBrush(stPal.crBg);

  hNewFont = yw_tray_aux_font(pstP->hwnd, 12, FW_NORMAL);
  if ((NULL != hNewFont) && (NULL != pstP->hwndHwEdit))
  {
    (void)SendMessageW(pstP->hwndHwEdit, WM_SETFONT, (WPARAM)hNewFont, TRUE);
    if (NULL != pstP->hEditFont)
    {
      (void)DeleteObject(pstP->hEditFont);
    }
    pstP->hEditFont = hNewFont;
  }
  else if (NULL != hNewFont)
  {
    (void)DeleteObject(hNewFont);
  }
  return;
}

static void yw__p_add_zone(dm_io yw_tray_panel_t *pstP, dm_in RECT rc, dm_in yw_zone_act_et eAct,
                           dm_in uint32 u32Param, dm_in int bRowHighlight)
{
  if (YW_ZA_SWITCH_TAB != eAct)
  {
    if (rc.top < pstP->iBodyTop) rc.top = pstP->iBodyTop;
    if (rc.bottom > pstP->iViewH) rc.bottom = pstP->iViewH;
    if (rc.bottom <= rc.top) return;
  }
  if (pstP->u32ZoneCnt < YW__PANEL_MAX_ZONES)
  {
    pstP->astZones[pstP->u32ZoneCnt].rc = rc;
    pstP->astZones[pstP->u32ZoneCnt].eAct = eAct;
    pstP->astZones[pstP->u32ZoneCnt].u32Param = u32Param;
    pstP->astZones[pstP->u32ZoneCnt].bRowHighlight = bRowHighlight;
    pstP->u32ZoneCnt++;
  }
  return;
}

static int yw__p_is_hovered(dm_in const yw_tray_panel_t *pstP, dm_in yw_zone_act_et eAct,
                            dm_in uint32 u32Param)
{
  return ((pstP->iHoverZone >= 0) && ((uint32)pstP->iHoverZone < pstP->u32ZoneCnt) &&
          (pstP->astZones[pstP->iHoverZone].eAct == eAct) &&
          (pstP->astZones[pstP->iHoverZone].u32Param == u32Param))
             ? 1
             : 0;
}

static void yw__p_draw_hover_bg(dm_in HDC hdc, dm_in HWND hwnd, dm_in RECT rc,
                                dm_in COLORREF crHover)
{
  HBRUSH hBr = CreateSolidBrush(crHover);
  HGDIOBJ hOldB = SelectObject(hdc, hBr);
  HGDIOBJ hOldP = SelectObject(hdc, GetStockObject(NULL_PEN));
  int iRad = yw_tray_aux_scale(hwnd, 6);
  int iPad = yw_tray_aux_scale(hwnd, 4);

  (void)RoundRect(hdc, rc.left - iPad, rc.top, rc.right + iPad, rc.bottom, iRad * 2, iRad * 2);
  (void)SelectObject(hdc, hOldP);
  (void)SelectObject(hdc, hOldB);
  (void)DeleteObject(hBr);
  return;
}

static void yw__p_fill_rect(dm_in HDC hdc, dm_in const RECT *prc, dm_in COLORREF cr)
{
  HBRUSH hBr = CreateSolidBrush(cr);
  if (NULL != hBr)
  {
    (void)FillRect(hdc, prc, hBr);
    (void)DeleteObject(hBr);
  }
  return;
}

static void yw__p_draw_dot(dm_in HDC hdc, dm_in int iCx, dm_in int iCy, dm_in int iR,
                           dm_in COLORREF cr)
{
  HBRUSH hDot = CreateSolidBrush(cr);
  HGDIOBJ hOldB = SelectObject(hdc, hDot);
  HGDIOBJ hOldP = SelectObject(hdc, GetStockObject(NULL_PEN));
  (void)Ellipse(hdc, iCx - iR, iCy - iR, iCx + iR, iCy + iR);
  (void)SelectObject(hdc, hOldP);
  (void)SelectObject(hdc, hOldB);
  (void)DeleteObject(hDot);
  return;
}

static void yw__p_draw_text(dm_in HDC hdc, dm_in HFONT hFont, dm_in COLORREF cr,
                            dm_in const RECT *prc, dm_in const wchar_t *pwText, dm_in UINT uFmt)
{
  RECT rc = *prc;
  if (NULL != hFont)
  {
    (void)SelectObject(hdc, hFont);
  }
  (void)SetTextColor(hdc, cr);
  (void)DrawTextW(hdc, pwText, -1, &rc, uFmt);
  return;
}

static int yw__p_paint_kv_row(dm_io yw_tray_panel_t *pstP, dm_in HDC hdc,
                              dm_in const yw_panel_pal_st *pstPal, dm_in HFONT hFTitle,
                              dm_in HFONT hFSub, dm_in int iPad, dm_in int iRight, dm_in int iY,
                              dm_in int iGapDip, dm_in const wchar_t *pwLeft,
                              dm_in const wchar_t *pwRight, dm_in int iRightOffDip,
                              dm_in yw_zone_act_et eAct)
{
  int iRowH = yw_tray_aux_scale(pstP->hwnd, 28);
  RECT rcRow = {iPad, iY, iRight, iY + iRowH};

  if (0 != yw__p_is_hovered(pstP, eAct, 0u))
  {
    yw__p_draw_hover_bg(hdc, pstP->hwnd, rcRow, pstPal->crHover);
  }
  yw__p_draw_text(hdc, hFTitle, pstPal->crInk, &rcRow, pwLeft, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
  if (NULL != pwRight)
  {
    RECT rcVal = {iPad + yw_tray_aux_scale(pstP->hwnd, iRightOffDip), iY, iRight, iY + iRowH};
    yw__p_draw_text(hdc, hFSub, pstPal->crSub, &rcVal, pwRight,
                    DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
  }
  yw__p_add_zone(pstP, rcRow, eAct, 0u, 1);
  return iY + iRowH + yw_tray_aux_scale(pstP->hwnd, iGapDip);
}

static int yw__p_paint_switch_row(dm_io yw_tray_panel_t *pstP, dm_in HDC hdc,
                                  dm_in const yw_panel_pal_st *pstPal, dm_in HFONT hFTitle,
                                  dm_in int iPad, dm_in int iRight, dm_in int iY,
                                  dm_in const wchar_t *pwLabel, dm_in int bOn,
                                  dm_in yw_zone_act_et eAct)
{
  int iRowH = yw_tray_aux_scale(pstP->hwnd, 28);
  RECT rcRow = {iPad, iY, iRight, iY + iRowH};
  RECT rcLbl = {iPad, iY, iRight - yw_tray_aux_scale(pstP->hwnd, 46), iY + iRowH};
  RECT rcSw;

  if (0 != yw__p_is_hovered(pstP, eAct, 0u))
  {
    yw__p_draw_hover_bg(hdc, pstP->hwnd, rcRow, pstPal->crHover);
  }
  yw__p_draw_text(hdc, hFTitle, pstPal->crInk, &rcLbl, pwLabel, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
  yw_tray_aux_draw_switch(hdc, pstP->hwnd, pstPal->crTrackOff, iRight, iY + iRowH / 2, bOn, &rcSw);
  yw__p_add_zone(pstP, rcRow, eAct, 0u, 1);
  return iY + iRowH + yw_tray_aux_scale(pstP->hwnd, 4);
}

static void yw__p_set_recording_hk(dm_io yw_tray_panel_t *pstP, dm_in int bRec)
{
  int bNorm = (0 != bRec) ? 1 : 0;
  if (0 != bNorm)
  {
    yw_hk_rec_begin(&pstP->stHkRec);
    if (NULL != pstP->hwnd)
    {
      (void)SetFocus(pstP->hwnd);
    }
  }
  else
  {
    yw_hk_rec_stop(&pstP->stHkRec);
  }
  if (pstP->bRecordingHk != bNorm)
  {
    pstP->bRecordingHk = bNorm;
    if (NULL != pstP->stOps.pfOnRecordHkChanged)
    {
      pstP->stOps.pfOnRecordHkChanged(pstP->stOps.pvUser, bNorm);
    }
  }
  return;
}

static int yw__p_has_tamper(dm_in const yw_shell_p1_snapshot_st *pstSnap)
{
  return (0 != yw_tray_aux_has_tamper(pstSnap)) || (YW_ERR_UPD_SIGNATURE == pstSnap->i32UpdErrCode) ||
         (YW_ERR_UPD_DOWNGRADE == pstSnap->i32UpdErrCode);
}

static const yw_shell_p1_model_item_st *
yw__p_find_qwen_model(dm_in const yw_shell_p1_snapshot_st *pstSnap)
{
  uint32 u32I = 0u;

  for (u32I = 0u; u32I < pstSnap->u32ModelCount; u32I++)
  {
    if (NULL != strstr(pstSnap->astModels[u32I].acModelID, "qwen3"))
    {
      return &pstSnap->astModels[u32I];
    }
  }
  return NULL;
}

static uint32 yw__p_hotword_total(dm_in const yw_shell_p1_hotword_list_st *pstHw)
{
  uint32 u32Sum = pstHw->u32ManualCnt + pstHw->u32AutoCnt;
  return (u32Sum >= pstHw->u32WordCount) ? u32Sum : pstHw->u32WordCount;
}

static int yw__p_calc_height(dm_in const yw_tray_panel_t *pstP)
{
  /* 顶页签(38) + 守护健康头(42) + 分割(8) + 语音区(40+42+32+32+32+40+32=250) + 展开(34) + 底区(68) */
  int iH = 466;

  if (L'\0' != pstP->awNotice[0])
  {
    iH += 34;
  }
  if (0 != pstP->bHwOpen)
  {
    iH += 46 + (int)pstP->stHw.u32WordCount * 24;
  }
  if (0 != pstP->bExpanded)
  {
    iH += 256;
    if (0 != yw__p_has_tamper(&pstP->stSnap))
    {
      iH += 36;
    }
  }
  return iH;
}

static void yw__p_clamp_scroll(dm_io yw_tray_panel_t *pstP)
{
  int iMaxScroll = (pstP->iContentH > pstP->iViewH) ? (pstP->iContentH - pstP->iViewH) : 0;
  if (pstP->iScrollY <= 0)
  {
    pstP->iScrollY = 0;
    if (pstP->iWheelAccum > 0) pstP->iWheelAccum = 0;
  }
  else if (pstP->iScrollY >= iMaxScroll)
  {
    pstP->iScrollY = iMaxScroll;
    if (pstP->iWheelAccum < 0) pstP->iWheelAccum = 0;
  }
  return;
}

static void yw__p_reposition(dm_io yw_tray_panel_t *pstP)
{
  HMONITOR hMon = MonitorFromPoint(pstP->ptAnchor, MONITOR_DEFAULTTONEAREST);
  MONITORINFO stMi;
  RECT rcWork;
  uint32 u32Dpi = 96u;
  int bHasWork = 0;
  int iW = 0;
  int iContentH = 0;
  int iMaxDipH = 0;
  int iMinH = 0;
  int iEdge = 0;
  int iViewH = 0;
  int iX = 0;
  int iY = 0;

  if ((NULL == pstP) || (NULL == pstP->hwnd))
  {
    return;
  }
  u32Dpi = (NULL != hMon) ? yw_win_monitor_dpi_u32(hMon) : yw_win_dpi_u32(pstP->hwnd);
  iW = yw_win_scale_dip(YW__PANEL_WIDTH_PX, u32Dpi);
  iContentH = yw_win_scale_dip(yw__p_calc_height(pstP), u32Dpi);
  iMaxDipH = yw_win_scale_dip(YW__PANEL_MAX_H_DIP, u32Dpi);
  iMinH = yw_win_scale_dip(260, u32Dpi);
  iEdge = yw_win_scale_dip(8, u32Dpi);
  iViewH = iContentH;

  memset(&stMi, 0, sizeof(stMi));
  stMi.cbSize = (DWORD)sizeof(stMi);
  memset(&rcWork, 0, sizeof(rcWork));
  if ((NULL != hMon) && GetMonitorInfoW(hMon, &stMi))
  {
    rcWork = stMi.rcWork;
    bHasWork = 1;
  }
  else if (SystemParametersInfoW(SPI_GETWORKAREA, 0u, &rcWork, 0u))
  {
    bHasWork = 1;
  }

  if (0 != bHasWork)
  {
    int iWorkH = rcWork.bottom - rcWork.top;
    int iWorkHardCap = iWorkH - (iEdge * 2);
    int iWorkSoftCap = iWorkH - yw_win_scale_dip(48, u32Dpi);
    int iCap = (iWorkSoftCap < iMaxDipH) ? iWorkSoftCap : iMaxDipH;
    if (iWorkHardCap < 120) iWorkHardCap = (iWorkH > 0) ? iWorkH : 120;
    if (iCap < iMinH) iCap = iMinH;
    if (iCap > iWorkHardCap) iCap = iWorkHardCap;
    if (iViewH > iCap) iViewH = iCap;
  }
  else if (iViewH > iMaxDipH)
  {
    iViewH = iMaxDipH;
  }

  pstP->iContentH = iContentH;
  pstP->iViewH = iViewH;
  yw__p_clamp_scroll(pstP);

  iX = pstP->ptAnchor.x - iW + yw_win_scale_dip(24, u32Dpi);
  iY = pstP->ptAnchor.y - iViewH - iEdge;

  if (0 != bHasWork)
  {
    if ((iX + iW) > (rcWork.right - iEdge)) iX = rcWork.right - iW - iEdge;
    if (iX < (rcWork.left + iEdge)) iX = rcWork.left + iEdge;
    if (iY < (rcWork.top + iEdge)) iY = pstP->ptAnchor.y + iEdge;
    if ((iY + iViewH) > (rcWork.bottom - iEdge)) iY = rcWork.bottom - iViewH - iEdge;
    if (iY < (rcWork.top + iEdge)) iY = rcWork.top + iEdge;
  }

  if (0 == pstP->bDwmRounded)
  {
    int iRad = yw_win_scale_dip(10, u32Dpi);
    HRGN hRgn = CreateRoundRectRgn(0, 0, iW + 1, iViewH + 1, iRad * 2, iRad * 2);
    if ((NULL != hRgn) && (0 == SetWindowRgn(pstP->hwnd, hRgn, TRUE)))
    {
      (void)DeleteObject(hRgn);
    }
  }
  (void)SetWindowPos(pstP->hwnd, HWND_TOPMOST, iX, iY, iW, iViewH,
                     (0 != pstP->bVisible) ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
  return;
}

static int yw__p_paint_header(dm_io yw_tray_panel_t *pstP, dm_in HDC hdc,
                              dm_in const yw_panel_pal_st *pstPal, dm_in HFONT hFTitle,
                              dm_in HFONT hFSub, dm_in int iPad, dm_in int iRight, dm_in int iY)
{
  /* SET-04: Tab 1 守护健康指示 + 切中/英文药丸按钮 */
  int iRowH = yw_tray_aux_scale(pstP->hwnd, 36);
  int iPillW = yw_tray_aux_scale(pstP->hwnd, 54);
  int iPillH = yw_tray_aux_scale(pstP->hwnd, 24);
  int iDotR = yw_tray_aux_scale(pstP->hwnd, 3);
  int iDotCx = iPad + iDotR + 1;
  int iDotCy = iY + iRowH / 2 + iRowH / 4;
  RECT rcLbl = {iPad, iY, iRight - iPillW - yw_tray_aux_scale(pstP->hwnd, 8), iY + iRowH / 2};
  RECT rcSub = {iPad + iDotR * 2 + yw_tray_aux_scale(pstP->hwnd, 6), iY + iRowH / 2,
                iRight - iPillW - yw_tray_aux_scale(pstP->hwnd, 8), iY + iRowH};
  RECT rcPill = {iRight - iPillW, iY + (iRowH - iPillH) / 2, iRight,
                 iY + (iRowH - iPillH) / 2 + iPillH};
  const wchar_t *pwLang = (YW_WIN_LANG_EN == pstP->stSnap.u8Lang) ? L"英文" : L"中文";
  const wchar_t *pwConn =
      (0 != pstP->bDaemonConnected) ? L"yiwei_d 已连接" : L"直通模式 (Fail-Open)";
  const wchar_t *pwPill = (YW_WIN_LANG_EN == pstP->stSnap.u8Lang) ? L"切中文" : L"切英文";
  wchar_t awStatus[64];
  int bHovPill = yw__p_is_hovered(pstP, YW_ZA_TOGGLE_LANG, 1u);

  yw__p_draw_text(hdc, hFTitle, pstPal->crInk, &rcLbl, L"一苇输入法",
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE);
  yw__p_draw_dot(hdc, iDotCx, iDotCy, iDotR,
                 (0 != pstP->bDaemonConnected) ? pstPal->crGreen : pstPal->crRed);

  (void)_snwprintf(awStatus, 64u, L"%ls · %ls", pwLang, pwConn);
  awStatus[63] = L'\0';
  yw__p_draw_text(hdc, hFSub, (0 != pstP->bDaemonConnected) ? pstPal->crSub : pstPal->crRed, &rcSub,
                  awStatus, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

  yw_tray_aux_draw_btn(hdc, pstP->hwnd, rcPill, pwPill,
                       (0 != bHovPill) ? pstPal->crHover : pstPal->crSoft, pstPal->crInk,
                       pstPal->crLine, hFSub);
  yw__p_add_zone(pstP, rcPill, YW_ZA_TOGGLE_LANG, 1u, 0);

  iY += iRowH + yw_tray_aux_scale(pstP->hwnd, 6);
  yw_tray_aux_draw_sep(hdc, pstPal->crLine, iPad, iRight, iY);
  return iY + yw_tray_aux_scale(pstP->hwnd, 6);
}

static int yw__p_paint_voice_section(dm_io yw_tray_panel_t *pstP, dm_in HDC hdc,
                                     dm_in const yw_panel_pal_st *pstPal, dm_in HFONT hFTitle,
                                     dm_in HFONT hFSub, dm_in int iPad, dm_in int iRight,
                                     dm_in int iY)
{
  /* 1. 语音输入开关 + SET-08 动态空闲卸载分钟副标题 */
  {
    int iRowH = yw_tray_aux_scale(pstP->hwnd, 36);
    RECT rcRow = {iPad, iY, iRight, iY + iRowH};
    RECT rcLbl = {iPad, iY, iRight - yw_tray_aux_scale(pstP->hwnd, 46), iY + iRowH / 2};
    RECT rcSub = {iPad, iY + iRowH / 2, iRight - yw_tray_aux_scale(pstP->hwnd, 46), iY + iRowH};
    RECT rcSw;
    uint16 u16Min = (pstP->stSnap.u16IdleMin > 0u) ? pstP->stSnap.u16IdleMin : 5u;
    wchar_t awSub[64];

    if (0 != yw__p_is_hovered(pstP, YW_ZA_TOGGLE_VOICE, 0u))
    {
      yw__p_draw_hover_bg(hdc, pstP->hwnd, rcRow, pstPal->crHover);
    }
    (void)_snwprintf(awSub, 64u, L"空闲 %u 分钟自动卸载", (unsigned)u16Min);
    awSub[63] = L'\0';
    yw__p_draw_text(hdc, hFTitle, pstPal->crInk, &rcLbl, L"语音输入",
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    yw__p_draw_text(hdc, hFSub, pstPal->crSub, &rcSub, awSub,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    yw_tray_aux_draw_switch(hdc, pstP->hwnd, pstPal->crTrackOff, iRight, iY + iRowH / 2,
                            (0u != pstP->stSnap.u8VoiceEnabled), &rcSw);
    yw__p_add_zone(pstP, rcRow, YW_ZA_TOGGLE_VOICE, 0u, 1);
    iY += iRowH + yw_tray_aux_scale(pstP->hwnd, 4);
  }

  /* 2. SET-01 语音热键按松组合录制行 */
  {
    int iRowH = yw_tray_aux_scale(pstP->hwnd, 38);
    int iBtnW = yw_tray_aux_scale(pstP->hwnd, 92);
    int iBtnH = yw_tray_aux_scale(pstP->hwnd, 24);
    RECT rcRow = {iPad, iY, iRight, iY + iRowH};
    RECT rcLbl = {iPad, iY, iRight - iBtnW - yw_tray_aux_scale(pstP->hwnd, 6), iY + iRowH / 2};
    RECT rcSub = {iPad, iY + iRowH / 2, iRight - iBtnW - yw_tray_aux_scale(pstP->hwnd, 6),
                  iY + iRowH};
    RECT rcBtn = {iRight - iBtnW, iY + (iRowH - iBtnH) / 2, iRight,
                  iY + (iRowH - iBtnH) / 2 + iBtnH};
    wchar_t awHk[48];
    const wchar_t *pwHint = L"支持单修饰键 / 功能键 / 组合键";

    if (0 != yw__p_is_hovered(pstP, YW_ZA_RECORD_HK, 0u))
    {
      yw__p_draw_hover_bg(hdc, pstP->hwnd, rcRow, pstPal->crHover);
    }
    if (0 != pstP->bRecordingHk)
    {
      (void)lstrcpynW(awHk, L"录入中…", 48);
      pwHint = (L'\0' != pstP->stHkRec.awHint[0]) ? pstP->stHkRec.awHint
                                                  : L"请按下新热键（Esc 取消）";
    }
    else
    {
      yw_tray_format_hotkey(&pstP->stSnap.stHotkey, awHk, 48u);
    }
    yw__p_draw_text(hdc, hFTitle, pstPal->crInk, &rcLbl, L"语音热键",
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    yw__p_draw_text(hdc, hFSub, (0 != pstP->bRecordingHk) ? pstPal->crGold : pstPal->crSub, &rcSub,
                    pwHint, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    yw_tray_aux_draw_btn(hdc, pstP->hwnd, rcBtn, awHk,
                         (0 != pstP->bRecordingHk) ? pstPal->crBtnInvBg : pstPal->crSoft,
                         (0 != pstP->bRecordingHk) ? pstPal->crBtnInvFg : pstPal->crInk,
                         pstPal->crLine, hFSub);
    yw__p_add_zone(pstP, rcRow, YW_ZA_RECORD_HK, 0u, 1);
    iY += iRowH + yw_tray_aux_scale(pstP->hwnd, 4);
  }

  /* 3. SET-09 语音语言三段控（标签对齐 Mac "语音语言"） */
  {
    static const wchar_t *const s_apwLangs[3] = {L"自动", L"中文", L"英文"};
    int iRowH = yw_tray_aux_scale(pstP->hwnd, 28);
    int iSegW = yw_tray_aux_scale(pstP->hwnd, 44);
    int iSegH = yw_tray_aux_scale(pstP->hwnd, 22);
    int iSegGap = yw_tray_aux_scale(pstP->hwnd, 4);
    int iSegX0 = iRight - iSegW * 3 - iSegGap * 2;
    RECT rcLbl = {iPad, iY, iSegX0 - 6, iY + iRowH};
    uint32 u32K = 0u;

    yw__p_draw_text(hdc, hFTitle, pstPal->crInk, &rcLbl, L"语音语言",
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    for (u32K = 0u; u32K < 3u; u32K++)
    {
      int bOn = (pstP->stSnap.u8VoiceLang == (uint8)u32K) ? 1 : 0;
      int bHov = yw__p_is_hovered(pstP, YW_ZA_SET_VLANG, u32K);
      RECT rcSeg = {iSegX0 + (int)u32K * (iSegW + iSegGap), iY + (iRowH - iSegH) / 2,
                    iSegX0 + (int)u32K * (iSegW + iSegGap) + iSegW,
                    iY + (iRowH - iSegH) / 2 + iSegH};
      COLORREF crBg = (0 != bOn) ? pstPal->crBtnInvBg
                                 : ((0 != bHov) ? pstPal->crHover : pstPal->crSoft);
      yw_tray_aux_draw_btn(hdc, pstP->hwnd, rcSeg, s_apwLangs[u32K], crBg,
                           (0 != bOn) ? pstPal->crBtnInvFg : pstPal->crInk, pstPal->crLine, hFSub);
      yw__p_add_zone(pstP, rcSeg, YW_ZA_SET_VLANG, u32K, 0);
    }
    iY += iRowH + yw_tray_aux_scale(pstP->hwnd, 4);
  }

  /* 4. SET-09 硬件麦克风选择行 */
  {
    wchar_t awMic[96];
    if ('\0' != pstP->stSnap.acVoiceMicDev[0])
    {
      wchar_t awRaw[84];
      (void)yw_win_utf8_to_wide(pstP->stSnap.acVoiceMicDev, awRaw, 84u);
      (void)_snwprintf(awMic, 96u, L"%ls ▾", awRaw);
      awMic[95] = L'\0';
    }
    else
    {
      (void)lstrcpynW(awMic, L"自动（跟随系统） ▾", 96);
    }
    iY = yw__p_paint_kv_row(pstP, hdc, pstPal, hFTitle, hFSub, iPad, iRight, iY, 4, L"麦克风",
                            awMic, 76, YW_ZA_PICK_MIC);
  }

  /* 5. 桌面悬浮语音钮开关 */
  iY = yw__p_paint_switch_row(pstP, hdc, pstPal, hFTitle, iPad, iRight, iY, L"桌面悬浮语音钮",
                              (0u != pstP->stSnap.u8VoiceFloatBtn), YW_ZA_TOGGLE_FLOAT);

  /* 6. YW-039 按键打断语音开关（默认关闭；开启则打字自动保稿结束语音） */
  {
    int iRowH = yw_tray_aux_scale(pstP->hwnd, 36);
    RECT rcRow = {iPad, iY, iRight, iY + iRowH};
    RECT rcLbl = {iPad, iY, iRight - yw_tray_aux_scale(pstP->hwnd, 46), iY + iRowH / 2};
    RECT rcSub = {iPad, iY + iRowH / 2, iRight - yw_tray_aux_scale(pstP->hwnd, 46), iY + iRowH};
    RECT rcSw;
    const wchar_t *pwSub =
        (0 != pstP->bVoiceKeyInterrupt) ? L"开启：打字自动结束语音" : L"关闭：按键不打断";

    if (0 != yw__p_is_hovered(pstP, YW_ZA_TOGGLE_VOICE_KEY_INT, 0u))
    {
      yw__p_draw_hover_bg(hdc, pstP->hwnd, rcRow, pstPal->crHover);
    }
    yw__p_draw_text(hdc, hFTitle, pstPal->crInk, &rcLbl, L"按键打断语音",
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    yw__p_draw_text(hdc, hFSub, pstPal->crSub, &rcSub, pwSub,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    yw_tray_aux_draw_switch(hdc, pstP->hwnd, pstPal->crTrackOff, iRight, iY + iRowH / 2,
                            pstP->bVoiceKeyInterrupt, &rcSw);
    yw__p_add_zone(pstP, rcRow, YW_ZA_TOGGLE_VOICE_KEY_INT, 0u, 1);
    iY += iRowH + yw_tray_aux_scale(pstP->hwnd, 4);
  }

  /* 7. SET-05 专名保护表行 + 全量滚动列表 */
  {
    wchar_t awCnt[48];
    uint32 u32Total = yw__p_hotword_total(&pstP->stHw);

    (void)_snwprintf(awCnt, 48u, L"已保护 %u 词 %ls", (unsigned)u32Total,
                     (0 != pstP->bHwOpen) ? L"▾" : L"›");
    awCnt[47] = L'\0';
    iY = yw__p_paint_kv_row(pstP, hdc, pstPal, hFTitle, hFSub, iPad, iRight, iY, 4, L"专名保护表",
                            awCnt, 0, YW_ZA_TOGGLE_HW);

    if (0 != pstP->bHwOpen)
    {
      int iEditH = yw_tray_aux_scale(pstP->hwnd, 24);
      int iAddW = yw_tray_aux_scale(pstP->hwnd, 48);
      int iPadIn = yw_tray_aux_scale(pstP->hwnd, 6);
      int iShowCnt = (int)pstP->stHw.u32WordCount;
      int iWellH = yw_tray_aux_scale(pstP->hwnd, 38 + iShowCnt * 24);
      RECT rcWell = {iPad, iY, iRight, iY + iWellH};
      RECT rcAdd = {iRight - iPadIn - iAddW, iY + iPadIn, iRight - iPadIn, iY + iPadIn + iEditH};
      int iEditY = iY + iPadIn;
      int iW = 0;

      yw__p_fill_rect(hdc, &rcWell, pstPal->crSoft);

      if (NULL != pstP->hwndHwEdit)
      {
        if ((iEditY >= pstP->iBodyTop) && ((iEditY + iEditH) <= pstP->iViewH))
        {
          (void)MoveWindow(pstP->hwndHwEdit, iPad + iPadIn, iEditY,
                           rcAdd.left - (iPad + iPadIn * 2), iEditH, TRUE);
          (void)ShowWindow(pstP->hwndHwEdit, SW_SHOW);
        }
        else
        {
          (void)ShowWindow(pstP->hwndHwEdit, SW_HIDE);
        }
      }
      yw_tray_aux_draw_btn(hdc, pstP->hwnd, rcAdd, L"添加", pstPal->crBtnInvBg, pstPal->crBtnInvFg,
                           pstPal->crLine, hFSub);
      yw__p_add_zone(pstP, rcAdd, YW_ZA_ADD_HW, 0u, 0);

      for (iW = 0; iW < iShowCnt; iW++)
      {
        wchar_t awWord[64];
        RECT rcW = {iPad + yw_tray_aux_scale(pstP->hwnd, 8),
                    iY + yw_tray_aux_scale(pstP->hwnd, 36 + iW * 24),
                    iRight - yw_tray_aux_scale(pstP->hwnd, 42),
                    iY + yw_tray_aux_scale(pstP->hwnd, 58 + iW * 24)};
        RECT rcDel = {iRight - yw_tray_aux_scale(pstP->hwnd, 36), rcW.top,
                      iRight - yw_tray_aux_scale(pstP->hwnd, 8), rcW.bottom};
        if (0 != yw__p_is_hovered(pstP, YW_ZA_DEL_HW, (uint32)iW))
        {
          yw__p_draw_hover_bg(hdc, pstP->hwnd, rcDel, pstPal->crRedSoft);
        }
        (void)yw_win_utf8_to_wide(pstP->stHw.aacWords[iW], awWord, 64u);
        yw__p_draw_text(hdc, hFSub, pstPal->crInk, &rcW, awWord,
                        DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        yw__p_draw_text(hdc, NULL, pstPal->crRed, &rcDel, L"删除",
                        DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        yw__p_add_zone(pstP, rcDel, YW_ZA_DEL_HW, (uint32)iW, 0);
      }
      iY += iWellH + yw_tray_aux_scale(pstP->hwnd, 6);
    }
    else if (NULL != pstP->hwndHwEdit)
    {
      (void)ShowWindow(pstP->hwndHwEdit, SW_HIDE);
    }
  }
  return iY;
}

static int yw__p_paint_models(dm_io yw_tray_panel_t *pstP, dm_in HDC hdc,
                              dm_in const yw_panel_pal_st *pstPal, dm_in HFONT hFSub, dm_in int iPad,
                              dm_in int iRight, dm_in int iY)
{
  /* SET-02 / YW-036 / YW-038: 真实本地模型状态（兼容 SenseVoice-Small 228MB 与 Qwen3-ASR-0.6B 941MB） */
  const yw_shell_p1_model_item_st *pstQwen = yw__p_find_qwen_model(&pstP->stSnap);
  uint8 u8QwenSt = (NULL != pstQwen) ? pstQwen->u8State : (uint8)YW_WIN_MODEL_NONE;
  int bDownloading = ((uint8)YW_WIN_MODEL_DOWNLOADING == u8QwenSt) ? 1 : 0;
  yw_win_local_asr_kind_et eReadyKind =
      yw_tray_resolve_delete_model_kind(&pstP->stLocalAsr, pstP->bQwenReady, u8QwenSt);
  int bSvReady = (YW_WIN_LOCAL_ASR_SENSEVOICE == eReadyKind) ? 1 : 0;
  int bPrefSv = (YW_WIN_LOCAL_ASR_SENSEVOICE == pstP->stLocalAsr.ePrefKind) ? 1 : 0;
  int bShowSv = ((0 != bSvReady) || ((0 != bPrefSv) && (0 == bDownloading))) ? 1 : 0;
  int bReady = (YW_WIN_LOCAL_ASR_NONE != eReadyKind) ? 1 : 0;
  int bTamper = yw__p_has_tamper(&pstP->stSnap);
  const wchar_t *pwTitle = (0 != bShowSv) ? L"端到端离线语音（SenseVoice-Small INT8）"
                                          : L"端到端离线语音（Qwen3-ASR-0.6B INT8）";
  const wchar_t *pwReadySub = (0 != bShowSv) ? L"已就绪 · 228 MB" : L"已就绪 · 941 MB";
  const wchar_t *pwMissSub = (0 != bShowSv) ? L"未下载 · 228 MB" : L"未下载 · 941 MB";
  int iWellH = yw_tray_aux_scale(pstP->hwnd, 68);
  int iP8 = yw_tray_aux_scale(pstP->hwnd, 8);
  RECT rcWell = {iPad, iY, iRight, iY + iWellH};
  RECT rcHdr = {iPad + iP8, iY + yw_tray_aux_scale(pstP->hwnd, 4), iRight - iP8,
                iY + yw_tray_aux_scale(pstP->hwnd, 20)};
  RECT rcTitle = {iPad + iP8, iY + yw_tray_aux_scale(pstP->hwnd, 22),
                  iRight - yw_tray_aux_scale(pstP->hwnd, 64),
                  iY + yw_tray_aux_scale(pstP->hwnd, 40)};
  RECT rcSub = {iPad + iP8, iY + yw_tray_aux_scale(pstP->hwnd, 40),
                iRight - yw_tray_aux_scale(pstP->hwnd, 64), iY + yw_tray_aux_scale(pstP->hwnd, 56)};
  RECT rcAct = {iRight - yw_tray_aux_scale(pstP->hwnd, 58), iY + yw_tray_aux_scale(pstP->hwnd, 26),
                iRight - iP8, iY + yw_tray_aux_scale(pstP->hwnd, 48)};
  RECT rcProg = {iPad + iP8, iY + yw_tray_aux_scale(pstP->hwnd, 60), iRight - iP8,
                 iY + yw_tray_aux_scale(pstP->hwnd, 63)};

  yw__p_fill_rect(hdc, &rcWell, pstPal->crSoft);
  yw__p_draw_text(hdc, hFSub, pstPal->crSub, &rcHdr, L"模型安全管理（仅 .onnx + SHA-256）",
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE);
  yw__p_draw_text(hdc, NULL, (0 != bTamper) ? pstPal->crRed : pstPal->crInk, &rcTitle, pwTitle,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

  if (0 != bDownloading)
  {
    wchar_t awDl[64];
    uint64 u64Done = pstQwen->u64DoneBytes;
    uint64 u64Tot = pstQwen->u64TotalBytes;
    uint64 u64Pct = ((u64Tot > 0u) && (u64Done > 0u))
                        ? ((u64Done >= u64Tot) ? 100u : ((u64Done * 100u) / u64Tot))
                        : 0u;
    (void)_snwprintf(awDl, 64u, L"正在下载 · %u%%", (unsigned)u64Pct);
    awDl[63] = L'\0';
    yw__p_draw_text(hdc, NULL, pstPal->crGold, &rcSub, awDl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    yw_tray_aux_draw_btn(hdc, pstP->hwnd, rcAct, L"取消", pstPal->crBg, pstPal->crSub,
                         pstPal->crLine, hFSub);
    yw__p_add_zone(pstP, rcAct, YW_ZA_MODEL_ACT, 0u, 0);
  }
  else if (0 != bReady)
  {
    int bHovDel = yw__p_is_hovered(pstP, YW_ZA_MODEL_DEL, 0u);
    yw__p_draw_text(hdc, NULL, pstPal->crGreen, &rcSub, pwReadySub,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    yw_tray_aux_draw_btn(hdc, pstP->hwnd, rcAct, L"删除",
                         (0 != bHovDel) ? pstPal->crRedSoft : pstPal->crBg, pstPal->crRed,
                         pstPal->crLine, hFSub);
    yw__p_add_zone(pstP, rcAct, YW_ZA_MODEL_DEL, 0u, 0);
  }
  else
  {
    yw__p_draw_text(hdc, NULL, pstPal->crSub, &rcSub, pwMissSub,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    if (0 != bShowSv)
    {
      yw__p_draw_text(hdc, NULL, pstPal->crSub, &rcAct, L"待就位",
                      DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }
    else
    {
      yw_tray_aux_draw_btn(hdc, pstP->hwnd, rcAct, L"下载", pstPal->crBtnInvBg, pstPal->crBtnInvFg,
                           pstPal->crLine, hFSub);
      yw__p_add_zone(pstP, rcAct, YW_ZA_MODEL_ACT, 0u, 0);
    }
  }

  yw__p_fill_rect(hdc, &rcProg, pstPal->crLine);
  if ((0 != bTamper) || (0 != bReady) ||
      ((0 != bDownloading) && (pstQwen->u64TotalBytes > 0u) && (pstQwen->u64DoneBytes > 0u)))
  {
    RECT rcFill = rcProg;
    COLORREF crFill =
        (0 != bTamper) ? pstPal->crRed : ((0 != bReady) ? pstPal->crGreen : pstPal->crGold);
    if ((0 == bTamper) && (0 == bReady))
    {
      uint64 u64Pct = (pstQwen->u64DoneBytes >= pstQwen->u64TotalBytes)
                          ? 100u
                          : ((pstQwen->u64DoneBytes * 100u) / pstQwen->u64TotalBytes);
      rcFill.right = rcFill.left + (int)((uint64)(rcProg.right - rcProg.left) * u64Pct / 100u);
    }
    yw__p_fill_rect(hdc, &rcFill, crFill);
  }
  iY += iWellH + yw_tray_aux_scale(pstP->hwnd, 6);

  if (0 != bTamper)
  {
    RECT rcWarn = {iPad, iY, iRight, iY + yw_tray_aux_scale(pstP->hwnd, 30)};
    yw__p_fill_rect(hdc, &rcWarn, pstPal->crRedSoft);
    rcWarn.left += yw_tray_aux_scale(pstP->hwnd, 6);
    yw__p_draw_text(hdc, hFSub, pstPal->crRed, &rcWarn, L"校验失败已删文件拒载，请重新下载",
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    iY += yw_tray_aux_scale(pstP->hwnd, 36);
  }
  return iY;
}

static int yw__p_paint_expanded(dm_io yw_tray_panel_t *pstP, dm_in HDC hdc,
                                dm_in const yw_panel_pal_st *pstPal, dm_in HFONT hFTitle,
                                dm_in HFONT hFSub, dm_in HFONT hFBtn, dm_in int iPad,
                                dm_in int iRight, dm_in int iY)
{
  iY = yw__p_paint_models(pstP, hdc, pstPal, hFSub, iPad, iRight, iY);

  /* YW-026 语音识别引擎（本地离线 / 远端 OpenAI 兼容） */
  {
    int iRowH = yw_tray_aux_scale(pstP->hwnd, 36);
    int iBtnW = yw_tray_aux_scale(pstP->hwnd, 46);
    int iBtnH = yw_tray_aux_scale(pstP->hwnd, 22);
    RECT rcRow = {iPad, iY, iRight, iY + iRowH};
    RECT rcLbl = {iPad, iY, iRight - iBtnW - yw_tray_aux_scale(pstP->hwnd, 6), iY + iRowH / 2};
    RECT rcSub = {iPad, iY + iRowH / 2, rcLbl.right, iY + iRowH};
    RECT rcBtn = {iRight - iBtnW, iY + (iRowH - iBtnH) / 2, iRight,
                  iY + (iRowH - iBtnH) / 2 + iBtnH};
    wchar_t awEng[96];
    int bRem = yw_tray_remote_asr_get_summary(awEng, 96u);
    int bHov = yw__p_is_hovered(pstP, YW_ZA_REMOTE_ASR, 0u);
    if (0 != bHov) yw__p_draw_hover_bg(hdc, pstP->hwnd, rcRow, pstPal->crHover);
    yw__p_draw_text(hdc, hFTitle, pstPal->crInk, &rcLbl, L"语音识别引擎",
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    yw__p_draw_text(hdc, hFSub, (0 != bRem) ? pstPal->crGreen : pstPal->crSub, &rcSub, awEng,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    yw_tray_aux_draw_btn(hdc, pstP->hwnd, rcBtn, L"配置",
                         (0 != bHov) ? pstPal->crHover : pstPal->crSoft, pstPal->crInk,
                         pstPal->crLine, hFSub);
    yw__p_add_zone(pstP, rcRow, YW_ZA_REMOTE_ASR, 0u, 1);
    iY += iRowH + yw_tray_aux_scale(pstP->hwnd, 4);
  }

  /* 空闲卸载分钟 */
  {
    wchar_t awMin[32];
    uint16 u16Min = (pstP->stSnap.u16IdleMin > 0u) ? pstP->stSnap.u16IdleMin : 5u;
    (void)_snwprintf(awMin, 32u, L"%u 分钟", (unsigned)u16Min);
    awMin[31] = L'\0';
    iY = yw__p_paint_kv_row(pstP, hdc, pstPal, hFTitle, hFSub, iPad, iRight, iY, 2,
                            L"空闲自动卸载", awMin, 0, YW_ZA_CYCLE_IDLE);
  }

  /* IME-01 真实词库模式展示 */
  {
    wchar_t awDict[48];
    if ((uint8)YW_WIN_DICT_LARGE == pstP->stSnap.u8DictKind)
    {
      if (pstP->stSnap.u32VocabApprox >= 10000u)
      {
        (void)_snwprintf(awDict, 48u, L"大词库 · %u万词",
                         (unsigned)(pstP->stSnap.u32VocabApprox / 10000u));
        awDict[47] = L'\0';
      }
      else
      {
        (void)lstrcpynW(awDict, L"大词库 · 188万词", 48);
      }
    }
    else
    {
      (void)lstrcpynW(awDict, L"内置小词库 · 6.5万词", 48);
    }
    iY = yw__p_paint_kv_row(pstP, hdc, pstPal, hFTitle, hFSub, iPad, iRight, iY, 2, L"词库模式",
                            awDict, 0, YW_ZA_TOGGLE_DICT);
  }

  /* 开机自启开关（HKCU\...\Run\YiweiTray） */
  iY = yw__p_paint_switch_row(pstP, hdc, pstPal, hFTitle, iPad, iRight, iY, L"开机自启",
                              pstP->bAutostart, YW_ZA_TOGGLE_AUTOSTART);

  /* 关于与更新卡片（左侧可点开「关于一苇」窗，右侧检查/下载/应用更新） */
  {
    int iRowH = yw_tray_aux_scale(pstP->hwnd, 36);
    int iIconSz = yw_tray_aux_scale(pstP->hwnd, 24);
    int iBtnSz = yw_tray_aux_scale(pstP->hwnd, 26);
    int iTxtX = iPad + iIconSz + yw_tray_aux_scale(pstP->hwnd, 8);
    RECT rcRef = {iRight - iBtnSz, iY + 5, iRight, iY + 5 + iBtnSz};
    RECT rcUpd = {rcRef.left - yw_tray_aux_scale(pstP->hwnd, 66), iY + 5, rcRef.left - 6,
                  iY + 5 + iBtnSz};
    int bCanAct = ((uint8)YW_WIN_UPD_AVAILABLE == pstP->stSnap.u8UpdState) ||
                  ((uint8)YW_WIN_UPD_READY_TO_APPLY == pstP->stSnap.u8UpdState);
    int iAboutRight = (0 != bCanAct) ? (rcUpd.left - 4) : (rcRef.left - 6);
    RECT rcAbout = {iPad, iY, iAboutRight, iY + iRowH};
    RECT rcLbl = {iTxtX, iY, iAboutRight, iY + iRowH / 2};
    RECT rcSub = {iTxtX, iY + iRowH / 2, iAboutRight, iY + iRowH};

    if (0 != yw__p_is_hovered(pstP, YW_ZA_SHOW_ABOUT, 0u))
    {
      yw__p_draw_hover_bg(hdc, pstP->hwnd, rcAbout, pstPal->crHover);
    }
    if (NULL != pstP->hAboutIcon)
    {
      (void)DrawIconEx(hdc, iPad, iY + (iRowH - iIconSz) / 2, pstP->hAboutIcon, iIconSz, iIconSz,
                       0u, NULL, DI_NORMAL);
    }
    yw__p_draw_text(hdc, hFTitle, pstPal->crInk, &rcLbl, L"关于与更新",
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    if (bCanAct && ('\0' != pstP->stSnap.acUpdVer[0]))
    {
      wchar_t awV[64];
      wchar_t awVerU[32];
      (void)yw_win_utf8_to_wide(pstP->stSnap.acUpdVer, awVerU, 32u);
      (void)_snwprintf(awV, 64u, L"发现 v%ls", awVerU);
      awV[63] = L'\0';
      yw__p_draw_text(hdc, hFSub, pstPal->crBlue, &rcSub, awV, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }
    else
    {
      yw__p_draw_text(hdc, hFSub, bCanAct ? pstPal->crBlue : pstPal->crSub, &rcSub,
                      L"Yiwei v" YW_VERSION_WSTR L" · Apache-2.0", DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }
    yw__p_add_zone(pstP, rcAbout, YW_ZA_SHOW_ABOUT, 0u, 1);

    if (0 != bCanAct)
    {
      const wchar_t *pwAct =
          ((uint8)YW_WIN_UPD_READY_TO_APPLY == pstP->stSnap.u8UpdState) ? L"立即更新" : L"下载更新";
      yw_tray_aux_draw_btn(hdc, pstP->hwnd, rcUpd, pwAct, pstPal->crBlue, RGB(0xFF, 0xFF, 0xFF),
                           pstPal->crBlue, hFSub);
      yw__p_add_zone(pstP, rcUpd, YW_ZA_DO_UPD, 0u, 0);
    }
    yw_tray_aux_draw_btn(
        hdc, pstP->hwnd, rcRef, L"↻",
        yw__p_is_hovered(pstP, YW_ZA_CHECK_UPD, 0u) ? pstPal->crHover : pstPal->crSoft,
        pstPal->crInk, pstPal->crLine, hFBtn);
    yw__p_add_zone(pstP, rcRef, YW_ZA_CHECK_UPD, 0u, 0);
    iY += iRowH + yw_tray_aux_scale(pstP->hwnd, 6);
  }
  return iY;
}

static void yw__p_paint_body_scrollbar(dm_in const yw_tray_panel_t *pstP, dm_in HDC hdc,
                                       dm_in RECT rcClient, dm_in COLORREF crTrack,
                                       dm_in COLORREF crThumb)
{
  int iMaxScroll = pstP->iContentH - pstP->iViewH;
  int iBodyContentH = pstP->iContentH - pstP->iBodyTop;
  int iBodyViewH = pstP->iViewH - pstP->iBodyTop;
  int iTrackW = yw_tray_aux_scale(pstP->hwnd, 4);
  int iMargin = yw_tray_aux_scale(pstP->hwnd, 6);
  int iTrackTop = pstP->iBodyTop;
  int iTrackBot = rcClient.bottom - iMargin;
  int iTrackH = iTrackBot - iTrackTop;
  int iThumbH = 0;
  int iThumbY = 0;
  RECT rcTrack;
  RECT rcThumb;
  HBRUSH hTr = NULL;
  HBRUSH hTh = NULL;
  HGDIOBJ hOldB = NULL;
  HGDIOBJ hOldP = NULL;

  if ((iMaxScroll <= 0) || (iTrackH <= 12) || (iBodyContentH <= 0) || (iBodyViewH <= 0))
  {
    return;
  }
  iThumbH = MulDiv(iTrackH, iBodyViewH, iBodyContentH);
  if (iThumbH < yw_tray_aux_scale(pstP->hwnd, 24))
  {
    iThumbH = yw_tray_aux_scale(pstP->hwnd, 24);
  }
  if (iThumbH > iTrackH)
  {
    iThumbH = iTrackH;
  }
  iThumbY = iTrackTop + MulDiv(iTrackH - iThumbH, pstP->iScrollY, iMaxScroll);

  rcTrack.left = rcClient.right - iTrackW - yw_tray_aux_scale(pstP->hwnd, 2);
  rcTrack.right = rcClient.right - yw_tray_aux_scale(pstP->hwnd, 2);
  rcTrack.top = iTrackTop;
  rcTrack.bottom = iTrackBot;

  rcThumb = rcTrack;
  rcThumb.top = iThumbY;
  rcThumb.bottom = iThumbY + iThumbH;

  hTr = CreateSolidBrush(crTrack);
  hTh = CreateSolidBrush(crThumb);
  hOldB = SelectObject(hdc, hTr);
  hOldP = SelectObject(hdc, GetStockObject(NULL_PEN));
  (void)RoundRect(hdc, rcTrack.left, rcTrack.top, rcTrack.right, rcTrack.bottom, iTrackW, iTrackW);
  (void)SelectObject(hdc, hTh);
  (void)RoundRect(hdc, rcThumb.left, rcThumb.top, rcThumb.right, rcThumb.bottom, iTrackW, iTrackW);
  (void)SelectObject(hdc, hOldP);
  (void)SelectObject(hdc, hOldB);
  (void)DeleteObject(hTh);
  (void)DeleteObject(hTr);
  return;
}

static void yw__p_paint(dm_io yw_tray_panel_t *pstP, dm_in HDC hdc)
{
  RECT rcClient;
  yw_panel_pal_st stPal;
  HBRUSH hBg = NULL;
  HPEN hBd = NULL;
  HFONT hFTitle = yw_tray_aux_font(pstP->hwnd, 13, FW_SEMIBOLD);
  HFONT hFSub = yw_tray_aux_font(pstP->hwnd, 11, FW_NORMAL);
  HFONT hFBtn = yw_tray_aux_font(pstP->hwnd, 12, FW_MEDIUM);
  HGDIOBJ hOldBrush = NULL;
  HGDIOBJ hOldPen = NULL;
  HGDIOBJ hOldFont = NULL;
  int iPad = yw_tray_aux_scale(pstP->hwnd, 12);
  int iTopPad = yw_tray_aux_scale(pstP->hwnd, 10);
  int iY = iTopPad;
  int iRight = 0;
  int iSaved = 0;

  yw__p_get_pal(pstP->bAppsLight, &stPal);
  hBg = CreateSolidBrush(stPal.crBg);
  hBd = CreatePen(PS_SOLID, 1, stPal.crLine);

  pstP->u32ZoneCnt = 0u;
  (void)GetClientRect(pstP->hwnd, &rcClient);
  iRight = rcClient.right - iPad -
           ((pstP->iContentH > pstP->iViewH) ? yw_tray_aux_scale(pstP->hwnd, 4) : 0);

  hOldBrush = SelectObject(hdc, hBg);
  hOldPen = SelectObject(hdc, hBd);
  hOldFont = SelectObject(hdc, hFTitle);
  if (0 != pstP->bDwmRounded)
  {
    (void)FillRect(hdc, &rcClient, hBg);
  }
  else
  {
    int iRad = yw_tray_aux_scale(pstP->hwnd, 10);
    (void)RoundRect(hdc, 0, 0, rcClient.right, rcClient.bottom, iRad * 2, iRad * 2);
  }
  (void)SetBkMode(hdc, TRANSPARENT);

  /* 顶部双页签分段切换栏（固定置顶，滚轮滚动时不离屏） */
  {
    int iTabH = yw_tray_aux_scale(pstP->hwnd, 30);
    int iInPad = yw_tray_aux_scale(pstP->hwnd, 3);
    int iMid = (iPad + iRight) / 2;
    RECT rcBar = {iPad, iY, iRight, iY + iTabH};
    RECT rcTab0 = {rcBar.left + iInPad, rcBar.top + iInPad, iMid - 1, rcBar.bottom - iInPad};
    RECT rcTab1 = {iMid + 1, rcBar.top + iInPad, rcBar.right - iInPad, rcBar.bottom - iInPad};
    COLORREF crTrackBg = (0 != pstP->bAppsLight) ? RGB(0xF0, 0xEF, 0xEC) : RGB(0x1E, 0x23, 0x26);
    COLORREF crActBg = (0 != pstP->bAppsLight) ? RGB(0xFF, 0xFF, 0xFF) : RGB(0x3B, 0x43, 0x48);
    COLORREF crActBd = (0 != pstP->bAppsLight) ? RGB(0xD8, 0xD7, 0xD2) : RGB(0x50, 0x58, 0x5E);
    HBRUSH hBarBr = CreateSolidBrush(crTrackBg);
    HPEN hBarPen = CreatePen(PS_SOLID, 1, stPal.crLine);
    int iRad = yw_tray_aux_scale(pstP->hwnd, 7);
    HGDIOBJ hOldB2 = SelectObject(hdc, hBarBr);
    HGDIOBJ hOldP2 = SelectObject(hdc, hBarPen);
    (void)RoundRect(hdc, rcBar.left, rcBar.top, rcBar.right, rcBar.bottom, iRad * 2, iRad * 2);
    (void)SelectObject(hdc, hOldP2);
    (void)SelectObject(hdc, hOldB2);
    (void)DeleteObject(hBarPen);
    (void)DeleteObject(hBarBr);

    yw_tray_aux_draw_btn(hdc, pstP->hwnd, rcTab0, L"输入与语音", crActBg, stPal.crInk, crActBd,
                         hFTitle);
    if (0 != yw__p_is_hovered(pstP, YW_ZA_SWITCH_TAB, 1u))
    {
      yw_tray_aux_draw_btn(hdc, pstP->hwnd, rcTab1, L"截图与互联", stPal.crHover, stPal.crInk,
                           crTrackBg, hFBtn);
    }
    else
    {
      yw__p_draw_text(hdc, hFBtn, stPal.crSub, &rcTab1, L"截图与互联",
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    yw__p_add_zone(pstP, rcTab1, YW_ZA_SWITCH_TAB, 1u, 0);
    pstP->iBodyTop = iY + iTabH + yw_tray_aux_scale(pstP->hwnd, 8);
    if (pstP->iScrollY > 0)
    {
      yw_tray_aux_draw_sep(hdc, stPal.crLine, iPad, iRight,
                           pstP->iBodyTop - yw_tray_aux_scale(pstP->hwnd, 3));
    }
  }

  iSaved = SaveDC(hdc);
  (void)IntersectClipRect(hdc, (0 != pstP->bDwmRounded) ? 0 : 1, pstP->iBodyTop,
                          (0 != pstP->bDwmRounded) ? rcClient.right : (rcClient.right - 1),
                          (0 != pstP->bDwmRounded) ? rcClient.bottom : (rcClient.bottom - 1));
  iY = pstP->iBodyTop - pstP->iScrollY;

  /* SET-04: Tab 1 头部守护健康指示与切中/英快捷按钮 */
  iY = yw__p_paint_header(pstP, hdc, &stPal, hFTitle, hFSub, iPad, iRight, iY);

  if (L'\0' != pstP->awNotice[0])
  {
    RECT rcN = {iPad, iY, iRight, iY + yw_tray_aux_scale(pstP->hwnd, 26)};
    yw__p_fill_rect(hdc, &rcN, stPal.crSoft);
    rcN.left += yw_tray_aux_scale(pstP->hwnd, 6);
    yw__p_draw_text(hdc, hFSub, stPal.crInk, &rcN, pstP->awNotice,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    iY += yw_tray_aux_scale(pstP->hwnd, 32);
  }

  iY = yw__p_paint_voice_section(pstP, hdc, &stPal, hFTitle, hFSub, iPad, iRight, iY);
  yw_tray_aux_draw_sep(hdc, stPal.crLine, iPad, iRight, iY);
  iY += yw_tray_aux_scale(pstP->hwnd, 6);

  /* SET-08: 「展开 / 收起进阶」行（动态切换 ▾ / ▴ + 安全/更新角标点） */
  {
    int iRowH = yw_tray_aux_scale(pstP->hwnd, 28);
    RECT rcRow = {iPad, iY, iRight, iY + iRowH};
    int bTamper = yw__p_has_tamper(&pstP->stSnap);
    int bUpd = ((uint8)YW_WIN_UPD_AVAILABLE == pstP->stSnap.u8UpdState) ||
               ((uint8)YW_WIN_UPD_READY_TO_APPLY == pstP->stSnap.u8UpdState);

    if (0 != yw__p_is_hovered(pstP, YW_ZA_TOGGLE_EXPAND, 0u))
    {
      yw__p_draw_hover_bg(hdc, pstP->hwnd, rcRow, stPal.crHover);
    }
    yw__p_draw_text(hdc, hFTitle, stPal.crInk, &rcRow, (0 != pstP->bExpanded) ? L"收起进阶" : L"展开",
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    if ((0 != bTamper) || (0 != bUpd))
    {
      yw__p_draw_dot(hdc, iPad + yw_tray_aux_scale(pstP->hwnd, (0 != pstP->bExpanded) ? 62 : 34),
                     iY + iRowH / 2, yw_tray_aux_scale(pstP->hwnd, 3),
                     (0 != bTamper) ? stPal.crRed : stPal.crBlue);
    }
    yw__p_draw_text(hdc, hFSub, stPal.crSub, &rcRow,
                    (0 != pstP->bExpanded) ? L"收起 ▴" : L"模型管理与更新 ▾",
                    DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    yw__p_add_zone(pstP, rcRow, YW_ZA_TOGGLE_EXPAND, 0u, 1);
    iY += iRowH + yw_tray_aux_scale(pstP->hwnd, 4);
  }

  if (0 != pstP->bExpanded)
  {
    iY = yw__p_paint_expanded(pstP, hdc, &stPal, hFTitle, hFSub, hFBtn, iPad, iRight, iY);
  }

  yw_tray_aux_draw_sep(hdc, stPal.crLine, iPad, iRight, iY);
  iY += yw_tray_aux_scale(pstP->hwnd, 6);

  /* 输入状态行与退出一苇行 */
  iY = yw__p_paint_kv_row(
      pstP, hdc, &stPal, hFTitle, hFSub, iPad, iRight, iY, 2, L"输入状态",
      (YW_WIN_LANG_EN == pstP->stSnap.u8Lang) ? L"英文（Shift 切换）" : L"中文（Shift 切换）", 0,
      YW_ZA_TOGGLE_LANG);
  (void)yw__p_paint_kv_row(pstP, hdc, &stPal, hFTitle, hFSub, iPad, iRight, iY, 0, L"退出一苇",
                           NULL, 0, YW_ZA_QUIT);

  if (0 != iSaved)
  {
    (void)RestoreDC(hdc, iSaved);
  }

  /* SET-03: 柔和垂直滚动条（对齐滚动正文区） */
  yw__p_paint_body_scrollbar(pstP, hdc, rcClient, stPal.crScrollTrack, stPal.crScrollThumb);

  (void)SelectObject(hdc, hOldFont);
  (void)SelectObject(hdc, hOldPen);
  (void)SelectObject(hdc, hOldBrush);
  (void)DeleteObject(hFBtn);
  (void)DeleteObject(hFSub);
  (void)DeleteObject(hFTitle);
  (void)DeleteObject(hBd);
  (void)DeleteObject(hBg);
  return;
}

static void yw__p_submit_hotword(dm_io yw_tray_panel_t *pstP)
{
  wchar_t awWord[64];
  char acUtf8[128];

  if ((NULL == pstP) || (NULL == pstP->hwndHwEdit) || (NULL == pstP->stOps.pfAddHotword))
  {
    return;
  }
  if ((GetWindowTextW(pstP->hwndHwEdit, awWord, 64) > 0) &&
      (yw_win_wide_to_utf8(awWord, acUtf8, sizeof(acUtf8)) > 0))
  {
    pstP->stOps.pfAddHotword(pstP->stOps.pvUser, acUtf8);
    (void)SetWindowTextW(pstP->hwndHwEdit, L"");
  }
  return;
}

static void yw__p_pick_mic_menu(dm_io yw_tray_panel_t *pstP)
{
  pstP->bMenuOpen = 1;
  yw_tray_aux_pick_mic_menu(pstP->hwnd, pstP->stSnap.acVoiceMicDev, pstP->stOps.pfQueryMics,
                            pstP->stOps.pfSelectMic, pstP->stOps.pvUser);
  pstP->bMenuOpen = 0;
  return;
}

static void yw__p_on_remote_asr_changed(dm_io void *pvUser)
{
  yw_tray_panel_t *pstP = (yw_tray_panel_t *)pvUser;
  if ((NULL != pstP) && (NULL != pstP->hwnd) && (0 != pstP->bVisible))
    (void)InvalidateRect(pstP->hwnd, NULL, FALSE);
}

static void yw__p_on_click(dm_io yw_tray_panel_t *pstP, dm_in POINT pt)
{
  uint32 u32I = 0u;
  void *pvU = pstP->stOps.pvUser;

  for (u32I = 0u; u32I < pstP->u32ZoneCnt; u32I++)
  {
    if (!PtInRect(&pstP->astZones[u32I].rc, pt))
    {
      continue;
    }
    switch (pstP->astZones[u32I].eAct)
    {
    case YW_ZA_TOGGLE_VOICE:
      if (NULL != pstP->stOps.pfToggleVoice) pstP->stOps.pfToggleVoice(pvU);
      break;
    case YW_ZA_RECORD_HK:
      yw__p_set_recording_hk(pstP, (0 != pstP->bRecordingHk) ? 0 : 1);
      (void)InvalidateRect(pstP->hwnd, NULL, FALSE);
      break;
    case YW_ZA_SET_VLANG:
      if (NULL != pstP->stOps.pfSetVoiceLang)
        pstP->stOps.pfSetVoiceLang(pvU, (uint8)pstP->astZones[u32I].u32Param);
      break;
    case YW_ZA_PICK_MIC:
      yw__p_pick_mic_menu(pstP);
      break;
    case YW_ZA_TOGGLE_FLOAT:
      if (NULL != pstP->stOps.pfToggleFloatBtn) pstP->stOps.pfToggleFloatBtn(pvU);
      break;
    case YW_ZA_TOGGLE_VOICE_KEY_INT:
      if (NULL != pstP->stOps.pfToggleVoiceKeyInterrupt)
      {
        pstP->stOps.pfToggleVoiceKeyInterrupt(pvU);
      }
      break;
    case YW_ZA_TOGGLE_HW:
      pstP->bHwOpen = (0 != pstP->bHwOpen) ? 0 : 1;
      yw__p_reposition(pstP);
      (void)InvalidateRect(pstP->hwnd, NULL, FALSE);
      break;
    case YW_ZA_ADD_HW:
      yw__p_submit_hotword(pstP);
      break;
    case YW_ZA_DEL_HW:
      if ((pstP->astZones[u32I].u32Param < pstP->stHw.u32WordCount) &&
          (NULL != pstP->stOps.pfDelHotword))
        pstP->stOps.pfDelHotword(pvU, pstP->stHw.aacWords[pstP->astZones[u32I].u32Param]);
      break;
    case YW_ZA_TOGGLE_EXPAND:
      pstP->bExpanded = (0 != pstP->bExpanded) ? 0 : 1;
      yw__p_reposition(pstP);
      (void)InvalidateRect(pstP->hwnd, NULL, FALSE);
      break;
    case YW_ZA_MODEL_ACT:
    {
      const yw_shell_p1_model_item_st *pstQwen = yw__p_find_qwen_model(&pstP->stSnap);
      const char *pcId = (NULL != pstQwen) ? pstQwen->acModelID : YW_SHELL_MODEL_ID_QWEN3;
      uint8 u8MSt = (NULL != pstQwen) ? pstQwen->u8State : (uint8)YW_WIN_MODEL_NONE;
      if ((uint8)YW_WIN_MODEL_DOWNLOADING == u8MSt)
      {
        if (NULL != pstP->stOps.pfModelCancel) pstP->stOps.pfModelCancel(pvU, pcId);
      }
      else if (NULL != pstP->stOps.pfModelDownload)
      {
        pstP->stOps.pfModelDownload(pvU, pcId);
      }
      break;
    }
    case YW_ZA_MODEL_DEL:
    {
      const yw_shell_p1_model_item_st *pstQwen = yw__p_find_qwen_model(&pstP->stSnap);
      uint8 u8MSt = (NULL != pstQwen) ? pstQwen->u8State : (uint8)YW_WIN_MODEL_NONE;
      yw_win_local_asr_kind_et eTarget =
          yw_tray_resolve_delete_model_kind(&pstP->stLocalAsr, pstP->bQwenReady, u8MSt);
      const char *pcId = NULL;
      const wchar_t *pwMsg = NULL;
      int iAns = IDCANCEL;

      if ((YW_WIN_LOCAL_ASR_NONE == eTarget) || (NULL == pstP->stOps.pfModelDelete))
      {
        break;
      }
      if (YW_WIN_LOCAL_ASR_SENSEVOICE == eTarget)
      {
        pcId = yw_tray_local_asr_model_id(eTarget);
        pwMsg = L"确认删除本地离线语音模型（SenseVoice-Small INT8，约 228 MB）以释放空间吗？\n"
                L"删除后可随时重新配置或改用远端识别引擎。";
      }
      else
      {
        pcId = ((NULL != pstQwen) && ('\0' != pstQwen->acModelID[0]))
                   ? pstQwen->acModelID
                   : yw_tray_local_asr_model_id(eTarget);
        pwMsg = L"确认删除本地离线语音模型（Qwen3-ASR-0.6B INT8，约 941 MB）以释放空间吗？\n"
                L"删除后可随时重新下载或改用远端识别引擎。";
      }
      if (NULL == pcId)
      {
        break;
      }
      pstP->bMenuOpen = 1;
      iAns = MessageBoxW(pstP->hwnd, pwMsg, L"删除本地语音模型",
                         MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2 | MB_TOPMOST);
      pstP->bMenuOpen = 0;
      if (IDOK == iAns)
      {
        pstP->stOps.pfModelDelete(pvU, pcId);
      }
      break;
    }
    case YW_ZA_CYCLE_IDLE:
      if (NULL != pstP->stOps.pfCycleIdleMin) pstP->stOps.pfCycleIdleMin(pvU);
      break;
    case YW_ZA_TOGGLE_DICT:
      if (NULL != pstP->stOps.pfToggleDict) pstP->stOps.pfToggleDict(pvU);
      break;
    case YW_ZA_TOGGLE_AUTOSTART:
      if (NULL != pstP->stOps.pfToggleAutostart) pstP->stOps.pfToggleAutostart(pvU);
      break;
    case YW_ZA_CHECK_UPD:
      if (NULL != pstP->stOps.pfCheckUpdate) pstP->stOps.pfCheckUpdate(pvU);
      break;
    case YW_ZA_DO_UPD:
      if ((uint8)YW_WIN_UPD_READY_TO_APPLY == pstP->stSnap.u8UpdState)
      {
        if (NULL != pstP->stOps.pfApplyUpdate) pstP->stOps.pfApplyUpdate(pvU);
      }
      else if (NULL != pstP->stOps.pfDownloadUpdate)
      {
        pstP->stOps.pfDownloadUpdate(pvU);
      }
      break;
    case YW_ZA_TOGGLE_LANG:
      if (NULL != pstP->stOps.pfToggleLang) pstP->stOps.pfToggleLang(pvU);
      break;
    case YW_ZA_SWITCH_TAB:
      if (NULL != pstP->stOps.pfSwitchTab)
        pstP->stOps.pfSwitchTab(pvU, (int)pstP->astZones[u32I].u32Param);
      break;
    case YW_ZA_SHOW_ABOUT:
      if (NULL != pstP->stOps.pfShowAbout) pstP->stOps.pfShowAbout(pvU);
      break;
    case YW_ZA_REMOTE_ASR:
      yw_tray_remote_asr_show_dialog(pstP->hInst, pstP->hwnd, yw__p_on_remote_asr_changed, pstP);
      break;
    case YW_ZA_QUIT:
      if (NULL != pstP->stOps.pfQuit) pstP->stOps.pfQuit(pvU);
      break;
    default:
      break;
    }
    break;
  }
  return;
}

static void yw__p_handle_record_key(dm_io yw_tray_panel_t *pstP, dm_in WPARAM wParam,
                                    dm_in LPARAM lParam, dm_in int bIsUp)
{
  uint32 u32Vk = (uint32)wParam;
  int bExt = (0 != ((lParam >> 24) & 1)) ? 1 : 0;
  int bRepeat = ((0 == bIsUp) && (0 != ((lParam >> 30) & 1))) ? 1 : 0;
  uint32 u32Mods = 0u;
  yw_shell_hotkey_st stHk;
  yw_hk_rec_res_et eRes = YW_HK_REC_NONE;

  if (VK_SHIFT == u32Vk)
  {
    UINT uScan = (UINT)((lParam >> 16) & 0xFFu);
    UINT uMapped = MapVirtualKeyW(uScan, MAPVK_VSC_TO_VK_EX);
    if ((VK_LSHIFT == uMapped) || (VK_RSHIFT == uMapped))
    {
      u32Vk = (uint32)uMapped;
    }
  }
  if (0 != (GetKeyState(VK_SHIFT) & 0x8000)) u32Mods |= YW_WIN_MOD_SHIFT;
  if (0 != (GetKeyState(VK_CONTROL) & 0x8000)) u32Mods |= YW_WIN_MOD_CTRL;
  if (0 != (GetKeyState(VK_MENU) & 0x8000)) u32Mods |= YW_WIN_MOD_ALT;
  if ((0 != (GetKeyState(VK_LWIN) & 0x8000)) || (0 != (GetKeyState(VK_RWIN) & 0x8000)))
    u32Mods |= YW_WIN_MOD_META;

  yw_shell_hotkey_init_default(&stHk);
  eRes = yw_hk_rec_feed_key(&pstP->stHkRec, u32Vk, bExt, bIsUp, bRepeat, u32Mods, &stHk);
  if (YW_HK_REC_COMMIT == eRes)
  {
    yw__p_set_recording_hk(pstP, 0);
    pstP->awNotice[0] = L'\0';
    if (NULL != pstP->stOps.pfSetHotkey) pstP->stOps.pfSetHotkey(pstP->stOps.pvUser, &stHk);
    (void)InvalidateRect(pstP->hwnd, NULL, FALSE);
  }
  else if ((YW_HK_REC_CANCEL == eRes) || (YW_HK_REC_HINT == eRes))
  {
    if (YW_HK_REC_CANCEL == eRes) yw__p_set_recording_hk(pstP, 0);
    (void)InvalidateRect(pstP->hwnd, NULL, FALSE);
  }
  return;
}

static LRESULT CALLBACK yw__p_edit_subproc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  yw_tray_panel_t *pstP = (yw_tray_panel_t *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

  if (NULL != pstP)
  {
    if ((WM_SETFOCUS == uMsg) && (0 != pstP->bRecordingHk))
    {
      yw__p_set_recording_hk(pstP, 0);
      if (NULL != pstP->hwnd) (void)InvalidateRect(pstP->hwnd, NULL, FALSE);
    }
    if ((WM_KEYDOWN == uMsg) && (VK_RETURN == wParam))
    {
      yw__p_submit_hotword(pstP);
      return 0;
    }
    if ((WM_CHAR == uMsg) && ((L'\r' == wParam) || (L'\n' == wParam))) return 0;
    if ((WM_KEYDOWN == uMsg) && (VK_ESCAPE == wParam))
    {
      if (0 != pstP->bRecordingHk)
      {
        yw__p_set_recording_hk(pstP, 0);
        if (NULL != pstP->hwnd) (void)InvalidateRect(pstP->hwnd, NULL, FALSE);
      }
      else
      {
        yw_tray_panel_hide(pstP);
      }
      return 0;
    }
    if ((WM_MOUSEWHEEL == uMsg) && (NULL != pstP->hwnd))
      return SendMessageW(pstP->hwnd, uMsg, wParam, lParam);
    if (NULL != pstP->pfnOrigEditProc)
      return CallWindowProcW(pstP->pfnOrigEditProc, hwnd, uMsg, wParam, lParam);
  }
  return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static LRESULT CALLBACK yw__p_wnd_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  yw_tray_panel_t *pstP = (yw_tray_panel_t *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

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
    if ((LOWORD(wParam) == WA_INACTIVE) && (NULL != pstP) && (0 == pstP->bRecordingHk) &&
        (0 == pstP->bMenuOpen) && (0 == yw_tray_remote_asr_is_open()))
    {
      HWND hwndNew = (HWND)lParam;
      if ((hwndNew != pstP->hwndHwEdit) && (hwndNew != pstP->hwnd))
      {
        yw_tray_panel_hide(pstP);
      }
    }
    return 0;
  case WM_DPICHANGED:
    if ((NULL != pstP) && (0 != pstP->bVisible))
    {
      yw__p_rebuild_edit_theme(pstP);
      yw__p_reposition(pstP);
      (void)InvalidateRect(hwnd, NULL, FALSE);
    }
    return 0;
  case WM_CTLCOLOREDIT:
    if ((NULL != pstP) && ((HWND)lParam == pstP->hwndHwEdit))
    {
      yw_panel_pal_st stPal;
      HDC hdcEdit = (HDC)wParam;
      yw__p_get_pal(pstP->bAppsLight, &stPal);
      (void)SetTextColor(hdcEdit, stPal.crInk);
      (void)SetBkColor(hdcEdit, stPal.crBg);
      return (LRESULT)pstP->hEditBgBrush;
    }
    break;
  case WM_MOUSEWHEEL:
    if (NULL != pstP)
    {
      int iDelta = GET_WHEEL_DELTA_WPARAM(wParam);
      int iStep = yw_tray_aux_scale(hwnd, 36);
      int iOldY = pstP->iScrollY;
      int iMove = 0;
      pstP->iWheelAccum += iDelta * iStep;
      iMove = pstP->iWheelAccum / 120;
      pstP->iWheelAccum -= iMove * 120;
      pstP->iScrollY -= iMove;
      yw__p_clamp_scroll(pstP);
      if (pstP->iScrollY != iOldY)
      {
        pstP->iHoverZone = -1;
        (void)InvalidateRect(hwnd, NULL, FALSE);
      }
    }
    return 0;
  case WM_MOUSEMOVE:
    if (NULL != pstP)
    {
      POINT pt = {(int)(short)LOWORD(lParam), (int)(short)HIWORD(lParam)};
      int iNewHover = -1;
      uint32 u32I = 0u;
      if (0 == pstP->bTrackLeave)
      {
        TRACKMOUSEEVENT stTme;
        memset(&stTme, 0, sizeof(stTme));
        stTme.cbSize = (DWORD)sizeof(stTme);
        stTme.dwFlags = TME_LEAVE;
        stTme.hwndTrack = hwnd;
        if (TrackMouseEvent(&stTme))
        {
          pstP->bTrackLeave = 1;
        }
      }
      for (u32I = 0u; u32I < pstP->u32ZoneCnt; u32I++)
      {
        if (PtInRect(&pstP->astZones[u32I].rc, pt))
        {
          iNewHover = (int)u32I;
          break;
        }
      }
      if (iNewHover != pstP->iHoverZone)
      {
        pstP->iHoverZone = iNewHover;
        (void)InvalidateRect(hwnd, NULL, FALSE);
      }
    }
    return 0;
  case WM_MOUSELEAVE:
    if (NULL != pstP)
    {
      pstP->bTrackLeave = 0;
      if (pstP->iHoverZone >= 0)
      {
        pstP->iHoverZone = -1;
        (void)InvalidateRect(hwnd, NULL, FALSE);
      }
    }
    return 0;
  case WM_SETCURSOR:
    if ((NULL != pstP) && (HTCLIENT == LOWORD(lParam)) && (pstP->iHoverZone >= 0))
    {
      (void)SetCursor(LoadCursorW(NULL, IDC_HAND));
      return TRUE;
    }
    break;
  case WM_KEYDOWN:
  case WM_SYSKEYDOWN:
    if (NULL != pstP)
    {
      if (0 != pstP->bRecordingHk)
      {
        yw__p_handle_record_key(pstP, wParam, lParam, 0);
        return 0;
      }
      if (VK_ESCAPE == wParam)
      {
        yw_tray_panel_hide(pstP);
        return 0;
      }
    }
    break;
  case WM_KEYUP:
  case WM_SYSKEYUP:
    if ((NULL != pstP) && (0 != pstP->bRecordingHk))
    {
      yw__p_handle_record_key(pstP, wParam, lParam, 1);
      return 0;
    }
    break;
  case WM_LBUTTONUP:
    if (NULL != pstP)
    {
      POINT pt = {(int)(short)LOWORD(lParam), (int)(short)HIWORD(lParam)};
      yw__p_on_click(pstP, pt);
    }
    return 0;
  case WM_ERASEBKGND:
    return 1;
  case WM_PAINT:
  {
    PAINTSTRUCT stPs;
    HDC hdc = BeginPaint(hwnd, &stPs);
    if ((NULL != pstP) && (NULL != hdc))
    {
      RECT rc;
      (void)GetClientRect(hwnd, &rc);
      if ((rc.right > 0) && (rc.bottom > 0))
      {
        HDC hMem = CreateCompatibleDC(hdc);
        HBITMAP hBmp = (NULL != hMem) ? CreateCompatibleBitmap(hdc, rc.right, rc.bottom) : NULL;
        if ((NULL != hMem) && (NULL != hBmp))
        {
          HGDIOBJ hOldBmp = SelectObject(hMem, hBmp);
          yw__p_paint(pstP, hMem);
          (void)BitBlt(hdc, 0, 0, rc.right, rc.bottom, hMem, 0, 0, SRCCOPY);
          (void)SelectObject(hMem, hOldBmp);
          (void)DeleteObject(hBmp);
          (void)DeleteDC(hMem);
        }
        else
        {
          if (NULL != hBmp) (void)DeleteObject(hBmp);
          if (NULL != hMem) (void)DeleteDC(hMem);
          yw__p_paint(pstP, hdc);
        }
      }
    }
    (void)EndPaint(hwnd, &stPs);
    return 0;
  }
  default:
    break;
  }
  return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

yw_tray_panel_t *yw_tray_panel_create(dm_in HINSTANCE hInst,
                                      dm_in const yw_tray_panel_ops_st *pstOps)
{
  yw_tray_panel_t *pstP = (yw_tray_panel_t *)calloc(1u, sizeof(*pstP));
  WNDCLASSEXW stWc;

  if ((NULL == pstP) || (NULL == pstOps))
  {
    free(pstP);
    return NULL;
  }
  pstP->hInst = hInst;
  pstP->stOps = *pstOps;
  pstP->bAppsLight = yw_win_is_apps_light();
  pstP->bVoiceKeyInterrupt = yw_win_voice_key_interrupt_get();
  pstP->iHoverZone = -1;
  pstP->stSnap.u8Lang = YW_WIN_LANG_ZH;
  pstP->stSnap.u8VoiceEnabled = 1u;
  pstP->stSnap.u16IdleMin = 5u;
  pstP->stSnap.u8DictKind = (uint8)YW_WIN_DICT_COMPACT;
  yw_shell_hotkey_init_default(&pstP->stSnap.stHotkey);
  yw_hk_rec_init(&pstP->stHkRec);
  pstP->hAboutIcon = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(IDI_YW_APP_COLOR), IMAGE_ICON, 32,
                                       32, LR_DEFAULTCOLOR);

  memset(&stWc, 0, sizeof(stWc));
  stWc.cbSize = (UINT)sizeof(stWc);
  stWc.style = CS_HREDRAW | CS_VREDRAW | CS_DROPSHADOW;
  stWc.lpfnWndProc = yw__p_wnd_proc;
  stWc.hInstance = hInst;
  stWc.hCursor = LoadCursorW(NULL, IDC_ARROW);
  stWc.lpszClassName = YW__PANEL_CLASS;
  (void)RegisterClassExW(&stWc);

  pstP->hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, YW__PANEL_CLASS, L"Yiwei",
                               WS_POPUP | WS_CLIPCHILDREN, 0, 0, YW__PANEL_WIDTH_PX, 380, NULL,
                               NULL, hInst, pstP);
  if (NULL == pstP->hwnd)
  {
    if (NULL != pstP->hAboutIcon)
    {
      (void)DestroyIcon(pstP->hAboutIcon);
    }
    free(pstP);
    return NULL;
  }
  pstP->bDwmRounded = yw_tray_aux_apply_dwm_round(pstP->hwnd);
  pstP->hwndHwEdit =
      CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL, 0, 0, 120, 22,
                      pstP->hwnd, (HMENU)(INT_PTR)YW__IDC_HW_EDIT, hInst, NULL);
  if (NULL != pstP->hwndHwEdit)
  {
    (void)SetWindowLongPtrW(pstP->hwndHwEdit, GWLP_USERDATA, (LONG_PTR)pstP);
    pstP->pfnOrigEditProc = (WNDPROC)(LONG_PTR)SetWindowLongPtrW(
        pstP->hwndHwEdit, GWLP_WNDPROC, (LONG_PTR)yw__p_edit_subproc);
    (void)SendMessageW(pstP->hwndHwEdit, YW__EM_SETCUEBANNER, TRUE,
                       (LPARAM)L"输入专名（如 Yiwei_C）");
  }
  yw__p_rebuild_edit_theme(pstP);
  return pstP;
}

void yw_tray_panel_destroy(dm_io yw_tray_panel_t *pstPanel)
{
  if (NULL == pstPanel) return;
  yw_tray_remote_asr_close_dialog();
  if (NULL != pstPanel->hwnd) (void)DestroyWindow(pstPanel->hwnd);
  if (NULL != pstPanel->hEditFont) (void)DeleteObject(pstPanel->hEditFont);
  if (NULL != pstPanel->hEditBgBrush) (void)DeleteObject(pstPanel->hEditBgBrush);
  if (NULL != pstPanel->hAboutIcon) (void)DestroyIcon(pstPanel->hAboutIcon);
  free(pstPanel);
  return;
}

void yw_tray_panel_show(dm_io yw_tray_panel_t *pstPanel, dm_in POINT ptAnchor)
{
  if (NULL == pstPanel)
  {
    return;
  }
  pstPanel->bAppsLight = yw_win_is_apps_light();
  pstPanel->bVoiceKeyInterrupt = yw_win_voice_key_interrupt_get();
  yw_tray_remote_asr_refresh_summary();
  yw__p_rebuild_edit_theme(pstPanel);
  pstPanel->ptAnchor = ptAnchor;
  pstPanel->bVisible = 1;
  pstPanel->iHoverZone = -1;
  pstPanel->iScrollY = 0;
  pstPanel->iWheelAccum = 0;
  yw__p_set_recording_hk(pstPanel, 0);
  yw__p_reposition(pstPanel);
  (void)SetForegroundWindow(pstPanel->hwnd);
  (void)InvalidateRect(pstPanel->hwnd, NULL, FALSE);
  return;
}

void yw_tray_panel_open_hotwords(dm_io yw_tray_panel_t *pstPanel, dm_in POINT ptAnchor)
{
  if (NULL == pstPanel)
  {
    return;
  }
  pstPanel->bHwOpen = 1;
  yw_tray_panel_show(pstPanel, ptAnchor);
  (void)UpdateWindow(pstPanel->hwnd);
  if (NULL != pstPanel->hwndHwEdit)
  {
    (void)SetFocus(pstPanel->hwndHwEdit);
  }
  return;
}

void yw_tray_panel_hide(dm_io yw_tray_panel_t *pstPanel)
{
  if (NULL == pstPanel)
  {
    return;
  }
  pstPanel->bVisible = 0;
  pstPanel->iHoverZone = -1;
  yw__p_set_recording_hk(pstPanel, 0);
  (void)ShowWindow(pstPanel->hwnd, SW_HIDE);
  return;
}

int yw_tray_panel_is_visible(dm_in const yw_tray_panel_t *pstPanel)
{
  return ((NULL != pstPanel) && (0 != pstPanel->bVisible)) ? 1 : 0;
}

void yw_tray_panel_on_theme_change(dm_io yw_tray_panel_t *pstPanel)
{
  if (NULL == pstPanel)
  {
    return;
  }
  pstPanel->bAppsLight = yw_win_is_apps_light();
  yw_tray_remote_asr_on_theme_change();
  yw__p_rebuild_edit_theme(pstPanel);
  if (0 != pstPanel->bVisible)
  {
    (void)InvalidateRect(pstPanel->hwnd, NULL, FALSE);
  }
  return;
}

void yw_tray_panel_set_runtime_status(dm_io yw_tray_panel_t *pstPanel, dm_in int bDaemonConnected,
                                      dm_in int bQwenReady, dm_in int bLargeDictReady)
{
  if (NULL == pstPanel)
  {
    return;
  }
  pstPanel->bDaemonConnected = (0 != bDaemonConnected) ? 1 : 0;
  pstPanel->bQwenReady = (0 != bQwenReady) ? 1 : 0;
  pstPanel->bLargeDictReady = (0 != bLargeDictReady) ? 1 : 0;
  if (0 != pstPanel->bVisible)
  {
    (void)InvalidateRect(pstPanel->hwnd, NULL, FALSE);
  }
  return;
}

void yw_tray_panel_set_local_asr_status(dm_io yw_tray_panel_t *pstPanel,
                                        dm_in const yw_win_local_asr_info_st *pstInfo)
{
  if ((NULL == pstPanel) || (NULL == pstInfo))
  {
    return;
  }
  pstPanel->stLocalAsr = *pstInfo;
  if (0 != pstPanel->bVisible)
  {
    (void)InvalidateRect(pstPanel->hwnd, NULL, FALSE);
  }
  return;
}

void yw_tray_panel_set_voice_key_interrupt(dm_io yw_tray_panel_t *pstPanel, dm_in int bEnable)
{
  if (NULL == pstPanel)
  {
    return;
  }
  pstPanel->bVoiceKeyInterrupt = (0 != bEnable) ? 1 : 0;
  if (0 != pstPanel->bVisible)
  {
    (void)InvalidateRect(pstPanel->hwnd, NULL, FALSE);
  }
  return;
}

void yw_tray_panel_update_state(dm_io yw_tray_panel_t *pstPanel,
                                dm_in const yw_shell_p1_snapshot_st *pstSnap,
                                dm_in const yw_shell_p1_hotword_list_st *pstHw,
                                dm_in int bAutostart, dm_in const wchar_t *pwNotice)
{
  if (NULL == pstPanel)
  {
    return;
  }
  if (NULL != pstSnap)
  {
    pstPanel->stSnap = *pstSnap;
  }
  if (NULL != pstHw)
  {
    pstPanel->stHw = *pstHw;
  }
  pstPanel->bAutostart = (0 != bAutostart) ? 1 : 0;
  if (NULL != pwNotice)
  {
    (void)lstrcpynW(pstPanel->awNotice, pwNotice, 128);
  }
  if (0 != pstPanel->bVisible)
  {
    yw__p_reposition(pstPanel);
    (void)InvalidateRect(pstPanel->hwnd, NULL, FALSE);
  }
}
