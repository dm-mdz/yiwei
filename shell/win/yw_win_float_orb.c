/**
 ******************************************************************************
 * @file    yw_win_float_orb.c
 * @brief   1:1 Mac 4 技能环悬浮总控球实现（32bpp 抗锯齿分层窗 + 唯一单定时器，收起 0 定时器）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_win_float_orb.h"
#include "yw_win_gfx.h"
#include "yw_win_menu.h"
#include "yw_win_voice_coord.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef TABLET_DISABLE_PRESSANDHOLD
#define TABLET_DISABLE_PRESSANDHOLD 0x00000001u
#endif
#ifndef TABLET_DISABLE_PENTAPFEEDBACK
#define TABLET_DISABLE_PENTAPFEEDBACK 0x00000008u
#endif
#ifndef TABLET_DISABLE_FLICKS
#define TABLET_DISABLE_FLICKS 0x00010000u
#endif
#ifndef TABLET_DISABLE_TOUCHSWITCH
#define TABLET_DISABLE_TOUCHSWITCH 0x00008000u
#endif
#ifndef TABLET_DISABLE_SMOOTHSCROLLING
#define TABLET_DISABLE_SMOOTHSCROLLING 0x00080000u
#endif
#define YW__ORB_TABLET_FLAGS                                                                    \
  (TABLET_DISABLE_PRESSANDHOLD | TABLET_DISABLE_PENTAPFEEDBACK | TABLET_DISABLE_FLICKS |        \
   TABLET_DISABLE_TOUCHSWITCH | TABLET_DISABLE_SMOOTHSCROLLING)
#define YW__ORB_PT_TOUCH 2u
#define YW__ORB_PT_PEN 3u

/* ==================== Win32 触控手势与指针保活纯逻辑 ==================== */

uint32 yw_win_orb_tablet_gesture_flags(void)
{
  return (uint32)YW__ORB_TABLET_FLAGS;
}

int yw_win_orb_is_touch_pointer_type(dm_in uint32 u32PtrType)
{
  return ((YW__ORB_PT_TOUCH == u32PtrType) || (YW__ORB_PT_PEN == u32PtrType)) ? 1 : 0;
}

int yw_win_orb_touch_ptr_alive(dm_in int bTouchActive, dm_in int bInfoOk, dm_in uint32 u32PtrFlags)
{
  if (0 == bTouchActive) return 0;
  if (0 == bInfoOk) return 1;
  return ((0u != (u32PtrFlags & 0x00000004u)) && (0u == (u32PtrFlags & 0x00008000u))) ? 1 : 0;
}

/* ==================== Windows 32bpp 抗锯齿分层渲染与交互 ==================== */
#if defined(_WIN32)

#define YW__ORB_CLASS L"YiweiWinFloatOrbClass"
#define YW__ORB_TIP_CLASS L"YiweiWinFloatOrbTipClass"
#define YW__ORB_MENU_CLASS L"YiweiWinFloatOrbMenuClass"
#define YW__ORB_REG_PATH L"Software\\Yiwei"
#define YW__ORB_REG_X L"OrbX"
#define YW__ORB_REG_Y L"OrbY"
#define YW__ORB_TIMER_ID 1u
#define YW__ORB_HIT_NONE -1
#define YW__ORB_HIT_MAIN 100

#define YW__ORB_IDM_LANG_AUTO 5000u
#define YW__ORB_IDM_LANG_ZH 5001u
#define YW__ORB_IDM_LANG_EN 5002u
#define YW__ORB_IDM_DISABLE 5010u
#define YW__ORB_IDM_MIC_BASE 5100u
#define YW__ORB_IDM_MIC_OFFLINE 5199u

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0u
#endif
#ifndef WM_TABLET_QUERYSYSTEMGESTURESTATUS
#define WM_TABLET_QUERYSYSTEMGESTURESTATUS 0x02CCu
#endif
#ifndef WM_POINTERUPDATE
#define WM_POINTERUPDATE 0x0245u
#endif
#ifndef WM_POINTERDOWN
#define WM_POINTERDOWN 0x0246u
#endif
#ifndef WM_POINTERUP
#define WM_POINTERUP 0x0247u
#endif
#ifndef WM_POINTERACTIVATE
#define WM_POINTERACTIVATE 0x024Bu
#endif
#ifndef WM_POINTERCAPTURECHANGED
#define WM_POINTERCAPTURECHANGED 0x024Cu
#endif
#ifndef GET_POINTERID_WPARAM
#define GET_POINTERID_WPARAM(wParam) (LOWORD(wParam))
#endif
#ifndef IS_POINTER_INCONTACT_WPARAM
#define IS_POINTER_INCONTACT_WPARAM(wParam) (0u != (HIWORD(wParam) & 0x0004u))
#endif
#ifndef IS_POINTER_CANCELED_WPARAM
#define IS_POINTER_CANCELED_WPARAM(wParam) (0u != (HIWORD(wParam) & 0x8000u))
#endif
#ifndef POINTER_FLAG_INCONTACT
#define POINTER_FLAG_INCONTACT 0x00000004u
#endif
#ifndef POINTER_FLAG_CANCELED
#define POINTER_FLAG_CANCELED 0x00008000u
#endif

#define YW__ORB_TABLET_PROP L"MicrosoftTabletPenServiceProperty"
#define YW__ORB_FB_PEN_PRESSANDHOLD 5u
#define YW__ORB_FB_PEN_RIGHTTAP 6u
#define YW__ORB_FB_TOUCH_PRESSANDHOLD 9u
#define YW__ORB_FB_TOUCH_RIGHTTAP 10u
#define YW__ORB_FB_GESTURE_PRESSANDTAP 11u

typedef struct yw__orb_pointer_info
{
  UINT32 pointerType;
  UINT32 pointerId;
  UINT32 frameId;
  UINT32 pointerFlags;
  HANDLE sourceDevice;
  HWND hwndTarget;
  POINT ptPixelLocation;
  POINT ptHimetricLocation;
  POINT ptPixelLocationRaw;
  POINT ptHimetricLocationRaw;
  DWORD dwTime;
  UINT32 historyCount;
  INT32 InputData;
  DWORD dwKeyStates;
  UINT64 PerformanceCount;
  INT32 ButtonChangeType;
} yw__orb_pointer_info_st;

#if defined(MAX_TOUCH_COUNT)
_Static_assert(sizeof(yw__orb_pointer_info_st) == sizeof(POINTER_INFO), "POINTER_INFO ABI mismatch");
#endif

typedef BOOL(WINAPI *yw__orb_set_fb_fn)(HWND, UINT32, DWORD, UINT32, const VOID *);
typedef BOOL(WINAPI *yw__orb_get_ptr_type_fn)(UINT32, UINT32 *);
typedef BOOL(WINAPI *yw__orb_get_ptr_info_fn)(UINT32, yw__orb_pointer_info_st *);

struct yw_win_float_orb
{
  HINSTANCE hInst;
  HWND hwnd;
  HWND hwndTip;
  HWND hwndMenu;
  yw_win_float_orb_ops_st stOps;
  yw_shell_orb_fsm_st stFsm;

  int bVisible;
  int bTipVisible;
  int bTrackLeave;
  POINT ptCenter; /* 主球中心屏幕物理坐标 */
  int iCanvasPx;
  uint32 u32RenderedDpi; /* 最近一次渲染所使用的目标屏真实 DPI */
  double dFanAngleRad;
  int iHover;
  int iPressed;
  int bDragging;
  int bDidDrag;
  int bDidLongCollapse;
  int bRightHoldingDel;
  int bRightDownCollapsed;
  int bTouchActive;
  UINT32 u32TouchPtrId;
  POINT ptTouchClient;
  uint64 u64DownMs;
  POINT ptDragStart;
  POINT ptCenterStart;
  uint8 u8VoiceLang;
  char acMicDev[128];
};

static void yw__orb_disable_touch_feedback(dm_in HWND hwnd)
{
  static const UINT32 s_au32Fb[5] = {YW__ORB_FB_PEN_PRESSANDHOLD, YW__ORB_FB_PEN_RIGHTTAP,
                                     YW__ORB_FB_TOUCH_PRESSANDHOLD, YW__ORB_FB_TOUCH_RIGHTTAP,
                                     YW__ORB_FB_GESTURE_PRESSANDTAP};
  HMODULE hUser = GetModuleHandleW(L"user32.dll");
  FARPROC pfRaw = (NULL != hUser) ? GetProcAddress(hUser, "SetWindowFeedbackSetting") : NULL;
  BOOL bOff = FALSE;
  yw__orb_set_fb_fn pfSetFb = NULL;
  size_t uI = 0u;

  if (NULL == hwnd) return;
  (void)SetPropW(hwnd, YW__ORB_TABLET_PROP, (HANDLE)(ULONG_PTR)yw_win_orb_tablet_gesture_flags());
  if (NULL == pfRaw) return;
  memcpy(&pfSetFb, &pfRaw, sizeof(pfSetFb));
  for (uI = 0u; (NULL != pfSetFb) && (uI < 5u); uI++)
  {
    (void)pfSetFb(hwnd, s_au32Fb[uI], 0u, (UINT32)sizeof(bOff), &bOff);
  }
  return;
}

static int yw__orb_is_touch_ptr(dm_in UINT32 u32PtrId)
{
  HMODULE hUser = GetModuleHandleW(L"user32.dll");
  FARPROC pfRaw = (NULL != hUser) ? GetProcAddress(hUser, "GetPointerType") : NULL;
  yw__orb_get_ptr_type_fn pfGetType = NULL;
  UINT32 u32Type = 0u;

  if (NULL == pfRaw) return 0;
  memcpy(&pfGetType, &pfRaw, sizeof(pfGetType));
  return ((NULL != pfGetType) && pfGetType(u32PtrId, &u32Type) &&
          (0 != yw_win_orb_is_touch_pointer_type(u32Type)))
             ? 1
             : 0;
}

static int yw__orb_is_del_input_down(dm_in const yw_win_float_orb_t *pstOrb)
{
  int bSwap = 0;
  int iPhysVk = VK_LBUTTON;

  if (NULL == pstOrb) return 0;
  if (0 != pstOrb->bTouchActive)
  {
    HMODULE hUser = GetModuleHandleW(L"user32.dll");
    FARPROC pfRaw = (NULL != hUser) ? GetProcAddress(hUser, "GetPointerInfo") : NULL;
    yw__orb_get_ptr_info_fn pfGetInfo = NULL;
    yw__orb_pointer_info_st stPi;
    int bInfoOk = 0;

    memset(&stPi, 0, sizeof(stPi));
    if (NULL != pfRaw)
    {
      memcpy(&pfGetInfo, &pfRaw, sizeof(pfGetInfo));
      bInfoOk = ((NULL != pfGetInfo) && pfGetInfo(pstOrb->u32TouchPtrId, &stPi)) ? 1 : 0;
    }
    return yw_win_orb_touch_ptr_alive(pstOrb->bTouchActive, bInfoOk, stPi.pointerFlags);
  }
  bSwap = (0 != GetSystemMetrics(SM_SWAPBUTTON)) ? 1 : 0;
  iPhysVk = (0 != pstOrb->bRightHoldingDel) ? ((0 != bSwap) ? VK_LBUTTON : VK_RBUTTON)
                                            : ((0 != bSwap) ? VK_RBUTTON : VK_LBUTTON);
  return (0 != (GetAsyncKeyState(iPhysVk) & 0x8000)) ? 1 : 0;
}

static uint32 yw__orb_dpi_u32(dm_in const yw_win_float_orb_t *pstOrb)
{
  if (NULL != pstOrb)
  {
    HMONITOR hMon = MonitorFromPoint(pstOrb->ptCenter, MONITOR_DEFAULTTONEAREST);
    if (NULL != hMon)
    {
      return yw_win_monitor_dpi_u32(hMon);
    }
    if (NULL != pstOrb->hwnd)
    {
      return yw_win_dpi_u32(pstOrb->hwnd);
    }
  }
  return 96u;
}

static float yw__orb_dpi_f(dm_in const yw_win_float_orb_t *pstOrb)
{
  return (float)yw__orb_dpi_u32(pstOrb) / 96.0f;
}

static void yw__orb_clamp_center(dm_io yw_win_float_orb_t *pstOrb)
{
  HMONITOR hMon = NULL;
  MONITORINFO stMi;
  uint32 u32Dpi = 96u;
  int32 i32X = 0;
  int32 i32Y = 0;

  if (NULL == pstOrb) return;
  hMon = MonitorFromPoint(pstOrb->ptCenter, MONITOR_DEFAULTTONEAREST);
  memset(&stMi, 0, sizeof(stMi));
  stMi.cbSize = (DWORD)sizeof(stMi);
  if (((NULL == hMon) || !GetMonitorInfoW(hMon, &stMi)) &&
      !SystemParametersInfoW(SPI_GETWORKAREA, 0u, &stMi.rcWork, 0u))
  {
    return;
  }
  u32Dpi = (NULL != hMon) ? yw_win_monitor_dpi_u32(hMon) : yw_win_dpi_u32(pstOrb->hwnd);
  i32X = (int32)pstOrb->ptCenter.x;
  i32Y = (int32)pstOrb->ptCenter.y;
  yw_shell_orb_clamp_center_i32((int32)stMi.rcWork.left, (int32)stMi.rcWork.top,
                                (int32)stMi.rcWork.right, (int32)stMi.rcWork.bottom,
                                (int32)yw_win_scale_dip(YW_SHELL_ORB_CLAMP_PAD_DIP, u32Dpi),
                                &i32X, &i32Y);
  pstOrb->ptCenter.x = (LONG)i32X;
  pstOrb->ptCenter.y = (LONG)i32Y;
  return;
}

static int yw__orb_load_pos_reg(dm_io yw_win_float_orb_t *pstOrb)
{
  if ((NULL == pstOrb) ||
      (0 == yw_win_reg_load_xy(YW__ORB_REG_PATH, YW__ORB_REG_X, YW__ORB_REG_Y, &pstOrb->ptCenter)))
  {
    return 0;
  }
  yw__orb_clamp_center(pstOrb);
  return 1;
}

static void yw__orb_save_pos_reg(dm_in const yw_win_float_orb_t *pstOrb)
{
  if (NULL != pstOrb)
  {
    yw_win_reg_save_xy(YW__ORB_REG_PATH, YW__ORB_REG_X, YW__ORB_REG_Y, pstOrb->ptCenter);
  }
  return;
}

static void yw__orb_stroke_arc_lower(dm_io uint8 *pu8Buf, dm_in int iW, dm_in int iH,
                                     dm_in float fCx, dm_in float fCy, dm_in float fRad,
                                     dm_in float fThick, dm_in yw_gfx_rgb_st stCol,
                                     dm_in float fAlpha)
{
  int iK = 0;
  for (iK = 0; iK < 12; iK++)
  {
    float fA0 = (float)(YW_SHELL_ORB_PI * (double)iK / 12.0);
    float fA1 = (float)(YW_SHELL_ORB_PI * (double)(iK + 1) / 12.0);
    yw_gfx_stroke_seg(pu8Buf, iW, iH, fCx + cosf(fA0) * fRad, fCy + sinf(fA0) * fRad,
                      fCx + cosf(fA1) * fRad, fCy + sinf(fA1) * fRad, fThick, stCol, fAlpha);
  }
  return;
}

static void yw__orb_draw_mic(dm_io uint8 *pu8Buf, dm_in int iW, dm_in int iH, dm_in float fCx,
                             dm_in float fCy, dm_in float fBox, dm_in float fStroke,
                             dm_in yw_gfx_rgb_st stCol)
{
  float fS = fBox / 24.0f;
  float fOx = fCx - fBox * 0.5f;
  float fOy = fCy - fBox * 0.5f;
  int iK = 0;
  /* 线性胶囊头 + 下半 U 型托架弧 + 竖杆（永不变 X/胶囊） */
  yw_gfx_stroke_seg(pu8Buf, iW, iH, fOx + 9.0f * fS, fOy + 6.0f * fS, fOx + 9.0f * fS,
                    fOy + 11.0f * fS, fStroke, stCol, 1.0f);
  yw_gfx_stroke_seg(pu8Buf, iW, iH, fOx + 15.0f * fS, fOy + 6.0f * fS, fOx + 15.0f * fS,
                    fOy + 11.0f * fS, fStroke, stCol, 1.0f);
  yw__orb_stroke_arc_lower(pu8Buf, iW, iH, fOx + 12.0f * fS, fOy + 11.0f * fS, 3.0f * fS, fStroke,
                           stCol, 1.0f);
  for (iK = 0; iK < 8; iK++)
  {
    float fA0 = (float)(YW_SHELL_ORB_PI + YW_SHELL_ORB_PI * (double)iK / 8.0);
    float fA1 = (float)(YW_SHELL_ORB_PI + YW_SHELL_ORB_PI * (double)(iK + 1) / 8.0);
    yw_gfx_stroke_seg(pu8Buf, iW, iH, fOx + (12.0f + 3.0f * cosf(fA0)) * fS,
                      fOy + (6.0f + 3.0f * sinf(fA0)) * fS,
                      fOx + (12.0f + 3.0f * cosf(fA1)) * fS,
                      fOy + (6.0f + 3.0f * sinf(fA1)) * fS, fStroke, stCol, 1.0f);
  }
  yw__orb_stroke_arc_lower(pu8Buf, iW, iH, fOx + 12.0f * fS, fOy + 10.0f * fS, 7.0f * fS, fStroke,
                           stCol, 1.0f);
  yw_gfx_stroke_seg(pu8Buf, iW, iH, fOx + 12.0f * fS, fOy + 17.0f * fS, fOx + 12.0f * fS,
                    fOy + 21.0f * fS, fStroke, stCol, 1.0f);
  return;
}

static void yw__orb_stroke_rrect_rot(dm_io uint8 *pu8Buf, dm_in int iW, dm_in int iH,
                                     dm_in float fCx, dm_in float fCy, dm_in float fW,
                                     dm_in float fH, dm_in float fRad, dm_in float fAngleRad,
                                     dm_in float fThick, dm_in yw_gfx_rgb_st stCol)
{
  float afX[16];
  float afY[16];
  float fHw = fW * 0.5f;
  float fHh = fH * 0.5f;
  float fR = fRad;
  float fCos = cosf(fAngleRad);
  float fSin = sinf(fAngleRad);
  float afCornerX[4];
  float afCornerY[4];
  int iC = 0;
  int iK = 0;
  int iN = 0;

  if (fR > fHw) fR = fHw;
  if (fR > fHh) fR = fHh;
  if (fR < 0.0f) fR = 0.0f;

  afCornerX[0] = fHw - fR;
  afCornerY[0] = fHh - fR;
  afCornerX[1] = -fHw + fR;
  afCornerY[1] = fHh - fR;
  afCornerX[2] = -fHw + fR;
  afCornerY[2] = -fHh + fR;
  afCornerX[3] = fHw - fR;
  afCornerY[3] = -fHh + fR;

  for (iC = 0; iC < 4; iC++)
  {
    double dBase = (YW_SHELL_ORB_PI * 0.5) * (double)iC;
    for (iK = 0; iK < 4; iK++)
    {
      double dAng = dBase + ((YW_SHELL_ORB_PI * 0.5) * (double)iK / 3.0);
      float fLx = afCornerX[iC] + (float)cos(dAng) * fR;
      float fLy = afCornerY[iC] + (float)sin(dAng) * fR;
      afX[iN] = (fLx * fCos) - (fLy * fSin) + fCx;
      afY[iN] = (fLx * fSin) + (fLy * fCos) + fCy;
      iN++;
    }
  }
  for (iK = 0; iK < 16; iK++)
  {
    int iNext = (iK + 1) & 15;
    yw_gfx_stroke_seg(pu8Buf, iW, iH, afX[iK], afY[iK], afX[iNext], afY[iNext], fThick, stCol,
                      1.0f);
  }
  return;
}

static void yw__orb_draw_skill_icon(dm_io uint8 *pu8Buf, dm_in int iW, dm_in int iH, dm_in int iIdx,
                                    dm_in float fCx, dm_in float fCy, dm_in float fScale,
                                    dm_in yw_gfx_rgb_st stCol)
{
  float fBox = ((2 == iIdx) ? 15.0f : 14.0f) * fScale;
  float fS = fBox / 24.0f;
  float fOx = fCx - fBox * 0.5f;
  float fOy = fCy - fBox * 0.5f;
  float fW = 1.55f * fScale;

  if (0 == iIdx) /* Delete ⌫ */
  {
    yw_gfx_stroke_seg(pu8Buf, iW, iH, fOx + 21.0f * fS, fOy + 5.0f * fS, fOx + 8.5f * fS,
                      fOy + 5.0f * fS, fW, stCol, 1.0f);
    yw_gfx_stroke_seg(pu8Buf, iW, iH, fOx + 8.5f * fS, fOy + 5.0f * fS, fOx + 2.0f * fS,
                      fOy + 12.0f * fS, fW, stCol, 1.0f);
    yw_gfx_stroke_seg(pu8Buf, iW, iH, fOx + 2.0f * fS, fOy + 12.0f * fS, fOx + 8.5f * fS,
                      fOy + 19.0f * fS, fW, stCol, 1.0f);
    yw_gfx_stroke_seg(pu8Buf, iW, iH, fOx + 8.5f * fS, fOy + 19.0f * fS, fOx + 21.0f * fS,
                      fOy + 19.0f * fS, fW, stCol, 1.0f);
    yw_gfx_stroke_seg(pu8Buf, iW, iH, fOx + 21.0f * fS, fOy + 5.0f * fS, fOx + 21.0f * fS,
                      fOy + 19.0f * fS, fW, stCol, 1.0f);
    yw_gfx_stroke_seg(pu8Buf, iW, iH, fOx + 12.5f * fS, fOy + 9.2f * fS, fOx + 17.8f * fS,
                      fOy + 14.8f * fS, fW, stCol, 1.0f);
    yw_gfx_stroke_seg(pu8Buf, iW, iH, fOx + 17.8f * fS, fOy + 9.2f * fS, fOx + 12.5f * fS,
                      fOy + 14.8f * fS, fW, stCol, 1.0f);
  }
  else if (1 == iIdx) /* Undo ↩ */
  {
    yw_gfx_stroke_seg(pu8Buf, iW, iH, fOx + 9.0f * fS, fOy + 4.0f * fS, fOx + 4.0f * fS,
                      fOy + 9.0f * fS, fW, stCol, 1.0f);
    yw_gfx_stroke_seg(pu8Buf, iW, iH, fOx + 4.0f * fS, fOy + 9.0f * fS, fOx + 9.0f * fS,
                      fOy + 14.0f * fS, fW, stCol, 1.0f);
    yw_gfx_stroke_seg(pu8Buf, iW, iH, fOx + 4.0f * fS, fOy + 9.0f * fS, fOx + 17.5f * fS,
                      fOy + 9.0f * fS, fW, stCol, 1.0f);
    yw_gfx_stroke_seg(pu8Buf, iW, iH, fOx + 17.5f * fS, fOy + 9.0f * fS, fOx + 20.0f * fS,
                      fOy + 12.5f * fS, fW, stCol, 1.0f);
    yw_gfx_stroke_seg(pu8Buf, iW, iH, fOx + 20.0f * fS, fOy + 12.5f * fS, fOx + 20.0f * fS,
                      fOy + 20.0f * fS, fW, stCol, 1.0f);
  }
  else if (2 == iIdx) /* grid2x2 快捷小工具与语音设置（16x16 视图框，右上格 +14°） */
  {
    float fS16 = fBox / 16.0f;
    float fSt16 = 1.45f * fScale;
    yw__orb_stroke_rrect_rot(pu8Buf, iW, iH, fOx + 4.5f * fS16, fOy + 4.5f * fS16, 4.6f * fS16,
                             4.6f * fS16, 1.2f * fS16, 0.0f, fSt16, stCol);
    yw__orb_stroke_rrect_rot(pu8Buf, iW, iH, fOx + 4.5f * fS16, fOy + 11.5f * fS16, 4.6f * fS16,
                             4.6f * fS16, 1.2f * fS16, 0.0f, fSt16, stCol);
    yw__orb_stroke_rrect_rot(pu8Buf, iW, iH, fOx + 11.5f * fS16, fOy + 11.5f * fS16, 4.6f * fS16,
                             4.6f * fS16, 1.2f * fS16, 0.0f, fSt16, stCol);
    yw__orb_stroke_rrect_rot(pu8Buf, iW, iH, fOx + 11.8f * fS16, fOy + 4.2f * fS16, 4.4f * fS16,
                             4.4f * fS16, 1.1f * fS16, 0.2443461f, fSt16, stCol);
  }
  else /* Enter ↵ */
  {
    yw_gfx_stroke_seg(pu8Buf, iW, iH, fOx + 9.0f * fS, fOy + 10.0f * fS, fOx + 4.0f * fS,
                      fOy + 15.0f * fS, fW, stCol, 1.0f);
    yw_gfx_stroke_seg(pu8Buf, iW, iH, fOx + 4.0f * fS, fOy + 15.0f * fS, fOx + 9.0f * fS,
                      fOy + 20.0f * fS, fW, stCol, 1.0f);
    yw_gfx_stroke_seg(pu8Buf, iW, iH, fOx + 4.0f * fS, fOy + 15.0f * fS, fOx + 17.5f * fS,
                      fOy + 15.0f * fS, fW, stCol, 1.0f);
    yw_gfx_stroke_seg(pu8Buf, iW, iH, fOx + 17.5f * fS, fOy + 15.0f * fS, fOx + 20.0f * fS,
                      fOy + 11.5f * fS, fW, stCol, 1.0f);
    yw_gfx_stroke_seg(pu8Buf, iW, iH, fOx + 20.0f * fS, fOy + 11.5f * fS, fOx + 20.0f * fS,
                      fOy + 4.0f * fS, fW, stCol, 1.0f);
  }
  return;
}

static void yw__orb_sync_timer(dm_io yw_win_float_orb_t *pstOrb)
{
  if ((NULL == pstOrb) || (NULL == pstOrb->hwnd))
  {
    return;
  }
  (void)KillTimer(pstOrb->hwnd, YW__ORB_TIMER_ID);
  if ((0 != pstOrb->stFsm.bTimerActive) && (pstOrb->stFsm.u32TimerMs > 0u))
  {
    (void)SetTimer(pstOrb->hwnd, YW__ORB_TIMER_ID, pstOrb->stFsm.u32TimerMs, NULL);
  }
  return;
}

static void yw__orb_skill_center(dm_in const yw_win_float_orb_t *pstOrb, dm_in float fScale,
                                 dm_in int iCanvasPx, dm_in int iIdx, dm_out float *pfX,
                                 dm_out float *pfY)
{
  float fCx = (float)iCanvasPx * 0.5f;
  double dFrac = ((double)iIdx / (double)(YW_SHELL_ORB_SKILL_COUNT - 1)) - 0.5;
  double dSpan = (double)YW_SHELL_ORB_SKILL_SPAN_DEG * YW_SHELL_ORB_PI / 180.0;
  double dRad = pstOrb->dFanAngleRad + dFrac * dSpan;
  float fR = (float)YW_SHELL_ORB_SKILL_RADIUS * fScale;

  *pfX = fCx + (float)cos(dRad) * fR;
  *pfY = fCx + (float)sin(dRad) * fR;
  return;
}

static void yw__orb_update_fan_angle(dm_io yw_win_float_orb_t *pstOrb)
{
  HMONITOR hMon = NULL;
  MONITORINFO stMi;

  if (NULL == pstOrb) return;
  hMon = MonitorFromPoint(pstOrb->ptCenter, MONITOR_DEFAULTTONEAREST);
  memset(&stMi, 0, sizeof(stMi));
  stMi.cbSize = (DWORD)sizeof(stMi);
  if ((NULL != hMon) && GetMonitorInfoW(hMon, &stMi))
  {
    yw_shell_orb_rect_f64_st stWork = {(double)stMi.rcWork.left, (double)stMi.rcWork.top,
                                       (double)stMi.rcWork.right, (double)stMi.rcWork.bottom};
    double dMargin = (double)lroundf((float)YW_SHELL_ORB_EDGE_FLIP_DIP * yw__orb_dpi_f(pstOrb));
    pstOrb->dFanAngleRad = yw_shell_orb_fan_angle_for_center(
        (double)pstOrb->ptCenter.x, (double)pstOrb->ptCenter.y, &stWork, dMargin, 0);
  }
  else
  {
    pstOrb->dFanAngleRad = yw_shell_orb_fan_angle_for_edges(0, 0);
  }
  return;
}

/* ==================== 零依赖分层悬停 Tooltip（仅 user32 + gdi32） ==================== */

static const wchar_t *yw__orb_tooltip_text(dm_in const yw_win_float_orb_t *pstOrb, dm_in int iHit)
{
  switch (iHit)
  {
  case 0:
    return L"\x9000\x683C\x5220\x5B57\xFF08\x957F\x6309\x8FDE\x5220\xFF09";
  case 1:
    return L"\x64A4\x9500 (Ctrl+Z)";
  case 2:
    return L"\x5FEB\x6377\x5C0F\x5DE5\x5177\x4E0E\x8BED\x97F3\x8BBE\x7F6E";
  case 3:
    return L"\x56DE\x8F66\x53D1\x9001 / \x6362\x884C";
  case YW__ORB_HIT_MAIN:
    if (0 != pstOrb->stFsm.bVoiceAsr)
    {
      return L"\x70B9\x51FB\x4FDD\x5E95\x843D\x5B57\x5E76\x7ED3\x675F \x00B7 \x62D6\x52A8\x53EF\x6362\x4F4D";
    }
    if (0 != pstOrb->stFsm.bRecording)
    {
      return L"\x70B9\x51FB\x505C\x6B62\x8BF4\x8BDD \x00B7 \x62D6\x52A8\x53EF\x6362\x4F4D";
    }
    if (0 != pstOrb->stFsm.bRingOpen)
    {
      return L"\x70B9\x51FB\x5F00\x59CB\x8BF4\x8BDD \x00B7 \x957F\x6309\x6216\x53F3\x952E\x6536\x8D77";
    }
    return L"\x70B9\x51FB\x5C55\x5F00\x5E76\x5F00\x59CB\x8BF4\x8BDD \x00B7 \x62D6\x52A8\x53EF\x6362\x4F4D";
  default:
    return NULL;
  }
}

static void yw__orb_hide_tip(dm_io yw_win_float_orb_t *pstOrb)
{
  if ((NULL == pstOrb) || (NULL == pstOrb->hwndTip))
  {
    return;
  }
  if (0 != pstOrb->bTipVisible)
  {
    (void)ShowWindow(pstOrb->hwndTip, SW_HIDE);
    pstOrb->bTipVisible = 0;
  }
  return;
}

static void yw__orb_show_tip(dm_io yw_win_float_orb_t *pstOrb, dm_in int iHit)
{
  const wchar_t *pwTip = NULL;
  float fScale = 1.0f;
  int iFontPx = 12;
  HDC hScreen = NULL;
  yw_gfx_surface_st stSurf;
  SIZE szTxt = {0, 0};
  int iW = 0;
  int iH = 0;
  int iPadX = 0;
  int iAnchorX = 0;
  int iAnchorTopY = 0;
  int iAnchorBotY = 0;

  if ((NULL == pstOrb) || (NULL == pstOrb->hwndTip) || (0 == pstOrb->bVisible) ||
      (0 != pstOrb->bDragging) || (0 != pstOrb->stFsm.bMenuShowing))
  {
    yw__orb_hide_tip(pstOrb);
    return;
  }
  pwTip = yw__orb_tooltip_text(pstOrb, iHit);
  if ((NULL == pwTip) || (L'\0' == pwTip[0]))
  {
    yw__orb_hide_tip(pstOrb);
    return;
  }

  fScale = yw__orb_dpi_f(pstOrb);
  iFontPx = (int)lroundf(11.5f * fScale);
  iPadX = (int)lroundf(9.0f * fScale);
  hScreen = GetDC(NULL);
  if (NULL == hScreen)
  {
    return;
  }
  szTxt = yw_gfx_measure_text(hScreen, pwTip, iFontPx, FW_NORMAL);
  iW = szTxt.cx + iPadX * 2;
  iH = (int)lroundf(26.0f * fScale);
  if (iW < (int)lroundf(48.0f * fScale)) iW = (int)lroundf(48.0f * fScale);

  /* 锚点：悬停在主球或对应技能按钮上方（贴顶则自动翻到下方） */
  if (YW__ORB_HIT_MAIN == iHit)
  {
    int iR = (int)lroundf(((0 != pstOrb->stFsm.bRingOpen) ? 23.0f : 20.0f) * fScale);
    iAnchorX = pstOrb->ptCenter.x;
    iAnchorTopY = pstOrb->ptCenter.y - iR;
    iAnchorBotY = pstOrb->ptCenter.y + iR;
  }
  else
  {
    float fSx = 0.0f;
    float fSy = 0.0f;
    int iSz = (pstOrb->iCanvasPx > 0)
                  ? pstOrb->iCanvasPx
                  : (int)lroundf((float)YW_SHELL_ORB_EXPANDED_CANVAS * fScale);
    int iR = (int)lroundf(16.0f * fScale);
    yw__orb_skill_center(pstOrb, fScale, iSz, iHit, &fSx, &fSy);
    iAnchorX = pstOrb->ptCenter.x - iSz / 2 + (int)lroundf(fSx);
    iAnchorTopY = pstOrb->ptCenter.y - iSz / 2 + (int)lroundf(fSy) - iR;
    iAnchorBotY = pstOrb->ptCenter.y - iSz / 2 + (int)lroundf(fSy) + iR;
  }

  if (0 != yw_gfx_surface_init(&stSurf, hScreen, iW, iH))
  {
    RECT rcAll = {0, 0, iW, iH};
    HMONITOR hMon = MonitorFromPoint(pstOrb->ptCenter, MONITOR_DEFAULTTONEAREST);
    MONITORINFO stMi;
    int iGap = (int)lroundf(8.0f * fScale);
    POINT ptDst = {iAnchorX - iW / 2, iAnchorTopY - iGap - iH};

    yw_gfx_fill_rrect(stSurf.pu8Bits, iW, iH, rcAll, 6.0f * fScale, yw_gfx_rgb(24u, 26u, 33u),
                      0.94f, 1, yw_gfx_rgb_hex(YW_SHELL_COLOR_CHAMPAGNE_GOLD_HEX), 0.45f);
    yw_gfx_draw_text_aa_once(hScreen, stSurf.pu8Bits, iW, iH, rcAll, pwTip, iFontPx, FW_NORMAL,
                             yw_gfx_rgb(0xF3u, 0xF4u, 0xF7u), 1.0f, DT_CENTER | DT_VCENTER);

    memset(&stMi, 0, sizeof(stMi));
    stMi.cbSize = (DWORD)sizeof(stMi);
    if ((NULL != hMon) && GetMonitorInfoW(hMon, &stMi))
    {
      if (ptDst.y < stMi.rcWork.top + 4) ptDst.y = iAnchorBotY + iGap;
      if (ptDst.x < stMi.rcWork.left + 4) ptDst.x = stMi.rcWork.left + 4;
      else if ((ptDst.x + iW) > (stMi.rcWork.right - 4)) ptDst.x = stMi.rcWork.right - 4 - iW;
      if ((ptDst.y + iH) > (stMi.rcWork.bottom - 4)) ptDst.y = stMi.rcWork.bottom - 4 - iH;
    }

    yw_gfx_present_layered(pstOrb->hwndTip, hScreen, &stSurf, ptDst);
    (void)ShowWindow(pstOrb->hwndTip, SW_SHOWNOACTIVATE);
    pstOrb->bTipVisible = 1;
    yw_gfx_surface_fini(&stSurf);
  }
  (void)ReleaseDC(NULL, hScreen);
  return;
}

static void yw__orb_render(dm_io yw_win_float_orb_t *pstOrb)
{
  static const yw_gfx_rgb_st s_stGold = YW_GFX_RGB_INIT_HEX(YW_SHELL_COLOR_CHAMPAGNE_GOLD_HEX);
  uint32 u32Dpi = yw__orb_dpi_u32(pstOrb);
  float fScale = (float)u32Dpi / 96.0f;
  int iCanvasDip =
      (0 != pstOrb->stFsm.bRingOpen) ? YW_SHELL_ORB_EXPANDED_CANVAS : YW_SHELL_ORB_COLLAPSED_CANVAS;
  int iSz = (int)lroundf((float)iCanvasDip * fScale);
  float fCx = (float)iSz * 0.5f;
  float fMainRad = ((0 != pstOrb->stFsm.bRingOpen) ? 23.0f : 20.0f) * fScale;
  HDC hScreen = NULL;
  yw_gfx_surface_st stSurf;

  if ((NULL == pstOrb->hwnd) || (0 == pstOrb->bVisible))
  {
    return;
  }
  pstOrb->iCanvasPx = iSz;
  hScreen = GetDC(NULL);
  if (NULL == hScreen)
  {
    return;
  }
  if (0 != yw_gfx_surface_init(&stSurf, hScreen, iSz, iSz))
  {
    uint8 *pu8Px = stSurf.pu8Bits;
    POINT ptDst = {pstOrb->ptCenter.x - iSz / 2, pstOrb->ptCenter.y - iSz / 2};

    /* 1. 展开态绘制 4 枚 32x32 环绕技能键（52px / 132°） */
    if (0 != pstOrb->stFsm.bRingOpen)
    {
      int iI = 0;
      float fSkRad = 16.0f * fScale;
      for (iI = 0; iI < YW_SHELL_ORB_SKILL_COUNT; iI++)
      {
        float fSx = 0.0f;
        float fSy = 0.0f;
        int bHov = (pstOrb->iHover == iI) ? 1 : 0;
        yw_gfx_rgb_st stFill =
            (0 != bHov) ? yw_gfx_rgb(0x2Bu, 0x31u, 0x40u) : yw_gfx_rgb(0x1Cu, 0x20u, 0x2Au);
        yw__orb_skill_center(pstOrb, fScale, iSz, iI, &fSx, &fSy);
        yw_gfx_fill_circle(pu8Px, iSz, iSz, fSx, fSy, fSkRad, stFill, (0 != bHov) ? 0.98f : 0.96f);
        if (0 != bHov)
        {
          yw_gfx_stroke_ring(pu8Px, iSz, iSz, fSx, fSy, fSkRad - 0.5f, 1.1f * fScale, s_stGold,
                             0.90f);
          yw__orb_draw_skill_icon(pu8Px, iSz, iSz, iI, fSx, fSy, fScale, s_stGold);
        }
        else
        {
          yw_gfx_stroke_ring(pu8Px, iSz, iSz, fSx, fSy, fSkRad - 0.5f, 1.0f * fScale,
                             yw_gfx_rgb(0xFFu, 0xFFu, 0xFFu), 0.16f);
          yw__orb_draw_skill_icon(pu8Px, iSz, iSz, iI, fSx, fSy, fScale,
                                  yw_gfx_rgb(0xEEu, 0xF1u, 0xF6u));
        }
      }
    }

    /* 2. 主球光晕 + 深墨底 + 香槟金 #D6B26E 边框 + 线性麦标（17->19px）；YW-053 仅 REC 态亮录音光晕 */
    {
      int bRecGlow = yw_shell_orb_fsm_is_rec_glow(&pstOrb->stFsm);
      if (0 != bRecGlow)
      {
        yw_gfx_fill_circle(pu8Px, iSz, iSz, fCx, fCx, fMainRad + 4.5f * fScale, s_stGold, 0.22f);
      }
      else if (0 != pstOrb->stFsm.bRingOpen)
      {
        yw_gfx_fill_circle(pu8Px, iSz, iSz, fCx, fCx, fMainRad + 3.0f * fScale, s_stGold, 0.14f);
      }
      if (0 != bRecGlow)
      {
        yw_gfx_fill_circle(pu8Px, iSz, iSz, fCx, fCx, fMainRad, yw_gfx_rgb(43u, 34u, 20u), 0.96f);
        yw_gfx_stroke_ring(pu8Px, iSz, iSz, fCx, fCx, fMainRad - 0.75f * fScale, 1.5f * fScale,
                           s_stGold, 1.0f);
      }
      else if (0 != pstOrb->stFsm.bRingOpen)
      {
        yw_gfx_fill_circle(pu8Px, iSz, iSz, fCx, fCx, fMainRad, yw_gfx_rgb(24u, 26u, 32u), 0.96f);
        yw_gfx_stroke_ring(pu8Px, iSz, iSz, fCx, fCx, fMainRad - 0.75f * fScale, 1.5f * fScale,
                           s_stGold, 0.82f);
      }
      else
      {
        yw_gfx_fill_circle(pu8Px, iSz, iSz, fCx, fCx, fMainRad, yw_gfx_rgb(24u, 26u, 32u), 0.90f);
        yw_gfx_stroke_ring(pu8Px, iSz, iSz, fCx, fCx, fMainRad - 0.75f * fScale, 1.5f * fScale,
                           s_stGold, 0.42f);
      }
    }
    yw__orb_draw_mic(pu8Px, iSz, iSz, fCx, fCx,
                     ((0 != pstOrb->stFsm.bRingOpen) ? 19.0f : 17.0f) * fScale, 1.65f * fScale,
                     s_stGold);

    pstOrb->u32RenderedDpi = u32Dpi;
    yw_gfx_present_layered(pstOrb->hwnd, hScreen, &stSurf, ptDst);
    yw_gfx_surface_fini(&stSurf);
  }
  (void)ReleaseDC(NULL, hScreen);
  return;
}

static int yw__orb_hit_test(dm_in const yw_win_float_orb_t *pstOrb, dm_in int iX, dm_in int iY)
{
  float fScale = yw__orb_dpi_f(pstOrb);
  int iSz = (int)lroundf((float)((0 != pstOrb->stFsm.bRingOpen) ? YW_SHELL_ORB_EXPANDED_CANVAS
                                                                : YW_SHELL_ORB_COLLAPSED_CANVAS) *
                         fScale);
  float fCx = (float)iSz * 0.5f;
  float fMainR = ((0 != pstOrb->stFsm.bRingOpen) ? 25.0f : 22.0f) * fScale;

  if (hypotf((float)iX - fCx, (float)iY - fCx) <= fMainR)
  {
    return YW__ORB_HIT_MAIN;
  }
  if (0 != pstOrb->stFsm.bRingOpen)
  {
    int iI = 0;
    float fSkR = 18.0f * fScale;
    for (iI = 0; iI < YW_SHELL_ORB_SKILL_COUNT; iI++)
    {
      float fSx = 0.0f;
      float fSy = 0.0f;
      yw__orb_skill_center(pstOrb, fScale, iSz, iI, &fSx, &fSy);
      if (hypotf((float)iX - fSx, (float)iY - fSy) <= fSkR)
      {
        return iI;
      }
    }
  }
  return YW__ORB_HIT_NONE;
}

static void yw__orb_apply_mic_cmd(dm_io yw_win_float_orb_t *pstOrb,
                                  dm_in const yw_shell_p1_audio_dev_list_st *pstList,
                                  dm_in UINT uCmd, dm_in UINT uIdBase, dm_in UINT uIdOffline)
{
  if (NULL == pstOrb->stOps.pfSelectMic)
  {
    return;
  }
  if (uIdOffline == uCmd)
  {
    if ('\0' != pstOrb->acMicDev[0])
    {
      pstOrb->stOps.pfSelectMic(pstOrb->stOps.pvUser, pstOrb->acMicDev);
    }
    return;
  }
  if (uIdBase == uCmd)
  {
    pstOrb->acMicDev[0] = '\0';
    pstOrb->stOps.pfSelectMic(pstOrb->stOps.pvUser, "");
    return;
  }
  if ((uCmd > uIdBase) && ((uCmd - uIdBase - 1u) < pstList->u32Count))
  {
    const char *pcSel = pstList->astDevs[uCmd - uIdBase - 1u].acName;
    (void)snprintf(pstOrb->acMicDev, sizeof(pstOrb->acMicDev), "%s", pcSel);
    pstOrb->stOps.pfSelectMic(pstOrb->stOps.pvUser, pcSel);
  }
  return;
}

static UINT yw__orb_track_menu_flags(dm_io yw_win_float_orb_t *pstOrb, dm_in HMENU hMenu,
                                     dm_in POINT pt, dm_in UINT uAlignFlags)
{
  HWND hwndOwner = (NULL != pstOrb->hwndMenu) ? pstOrb->hwndMenu : pstOrb->hwnd;
  return yw_win_menu_track(hwndOwner, hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON | uAlignFlags, pt, 1);
}

static UINT yw__orb_track_menu(dm_io yw_win_float_orb_t *pstOrb, dm_in HMENU hMenu, dm_in POINT pt)
{
  return yw__orb_track_menu_flags(pstOrb, hMenu, pt, 0u);
}

static void yw__orb_show_toolbox_menu(dm_io yw_win_float_orb_t *pstOrb, dm_in const POINT *pptAnchor)
{
  yw_win_toolbox_menu_state_st stTb;
  HMENU hMenu = NULL;
  POINT pt;
  UINT uAlign = TPM_BOTTOMALIGN | TPM_CENTERALIGN;
  UINT uCmd = 0u;
  float fScale = yw__orb_dpi_f(pstOrb);
  int iSz = (pstOrb->iCanvasPx > 0) ? pstOrb->iCanvasPx
                                    : (int)lroundf((float)YW_SHELL_ORB_EXPANDED_CANVAS * fScale);
  float fSx = 0.0f;
  float fSy = 0.0f;
  MONITORINFO stMi;
  HMONITOR hMon = NULL;
  int bLegacyMic = (NULL == pstOrb->stOps.pfQueryToolbox) ? 1 : 0;

  memset(&stTb, 0, sizeof(stTb));
  if (0 != bLegacyMic)
  {
    if (NULL != pstOrb->stOps.pfQueryMics)
    {
      pstOrb->stOps.pfQueryMics(pstOrb->stOps.pvUser, &stTb.stMics);
    }
    hMenu = yw_win_menu_build_mics(pstOrb->acMicDev, &stTb.stMics, YW__ORB_IDM_MIC_BASE,
                                   YW__ORB_IDM_MIC_OFFLINE, 0);
  }
  else
  {
    stTb.u8VoiceLang = pstOrb->u8VoiceLang;
    (void)snprintf(stTb.acMicDev, sizeof(stTb.acMicDev), "%s", pstOrb->acMicDev);
    pstOrb->stOps.pfQueryToolbox(pstOrb->stOps.pvUser, &stTb);
    hMenu = yw_win_menu_build_toolbox(&stTb);
  }
  if (NULL == hMenu)
  {
    return;
  }

  yw__orb_hide_tip(pstOrb);
  yw_shell_orb_fsm_set_menu(&pstOrb->stFsm, 1);
  yw__orb_sync_timer(pstOrb);
  yw__orb_skill_center(pstOrb, fScale, iSz, 2, &fSx, &fSy);
  pt.x = (NULL != pptAnchor) ? pptAnchor->x : (pstOrb->ptCenter.x - iSz / 2 + (int)lroundf(fSx));
  pt.y = pstOrb->ptCenter.y - iSz / 2 + (int)lroundf(fSy) - (int)lroundf(24.0f * fScale);
  memset(&stMi, 0, sizeof(stMi));
  stMi.cbSize = (DWORD)sizeof(stMi);
  hMon = MonitorFromPoint(pstOrb->ptCenter, MONITOR_DEFAULTTONEAREST);
  if ((NULL != hMon) && GetMonitorInfoW(hMon, &stMi) &&
      ((pt.y - stMi.rcWork.top) < (LONG)lroundf(220.0f * fScale)))
  {
    pt.y = pstOrb->ptCenter.y + (LONG)lroundf(33.0f * fScale);
    uAlign = TPM_TOPALIGN | TPM_CENTERALIGN;
  }
  uCmd = yw__orb_track_menu_flags(pstOrb, hMenu, pt, uAlign);
  (void)DestroyMenu(hMenu);
  yw_shell_orb_fsm_set_menu(&pstOrb->stFsm, 0);
  yw__orb_sync_timer(pstOrb);

  if (0 != bLegacyMic)
  {
    if (uCmd >= YW__ORB_IDM_MIC_BASE)
    {
      yw__orb_apply_mic_cmd(pstOrb, &stTb.stMics, uCmd, YW__ORB_IDM_MIC_BASE,
                            YW__ORB_IDM_MIC_OFFLINE);
    }
    return;
  }

  if (YW_WIN_IDM_TB_CAPTURE == uCmd)
  {
    if (0 != pstOrb->stFsm.bRingOpen)
    {
      pstOrb->iHover = YW__ORB_HIT_NONE;
      (void)yw_shell_orb_fsm_collapse(&pstOrb->stFsm);
      yw__orb_sync_timer(pstOrb);
      yw__orb_render(pstOrb);
    }
    if (NULL != pstOrb->stOps.pfTriggerCapture) pstOrb->stOps.pfTriggerCapture(pstOrb->stOps.pvUser);
  }
  else if (YW_WIN_IDM_TB_MODEL_AUTO == uCmd)
  {
    if (NULL != pstOrb->stOps.pfSelectLocalAsrModel)
      pstOrb->stOps.pfSelectLocalAsrModel(pstOrb->stOps.pvUser, "");
  }
  else if (YW_WIN_IDM_TB_MODEL_QWEN3 == uCmd)
  {
    if (NULL != pstOrb->stOps.pfSelectLocalAsrModel)
      pstOrb->stOps.pfSelectLocalAsrModel(pstOrb->stOps.pvUser, "qwen3");
  }
  else if (YW_WIN_IDM_TB_MODEL_SENSEVOICE == uCmd)
  {
    if (NULL != pstOrb->stOps.pfSelectLocalAsrModel)
      pstOrb->stOps.pfSelectLocalAsrModel(pstOrb->stOps.pvUser, "sensevoice");
  }
  else if (YW_WIN_IDM_TB_MODEL_REMOTE == uCmd)
  {
    if (NULL != pstOrb->stOps.pfSelectRemoteAsr)
      pstOrb->stOps.pfSelectRemoteAsr(pstOrb->stOps.pvUser);
  }
  else if (YW_WIN_IDM_TB_MODEL_REMOTE_CFG == uCmd)
  {
    if (NULL != pstOrb->stOps.pfOpenRemoteAsrConfig)
      pstOrb->stOps.pfOpenRemoteAsrConfig(pstOrb->stOps.pvUser);
  }
  else if (YW_WIN_IDM_TB_MODEL_MANAGE == uCmd)
  {
    if (NULL != pstOrb->stOps.pfOpenSettings) pstOrb->stOps.pfOpenSettings(pstOrb->stOps.pvUser);
  }
  else if ((YW_WIN_IDM_TB_LANG_AUTO == uCmd) || (YW_WIN_IDM_TB_LANG_ZH == uCmd) ||
           (YW_WIN_IDM_TB_LANG_EN == uCmd))
  {
    uint8 u8Lang = (uint8)(uCmd - YW_WIN_IDM_TB_LANG_AUTO);
    pstOrb->u8VoiceLang = u8Lang;
    if (NULL != pstOrb->stOps.pfSelectVoiceLang)
      pstOrb->stOps.pfSelectVoiceLang(pstOrb->stOps.pvUser, u8Lang);
  }
  else if ((uCmd >= YW_WIN_IDM_TB_MIC_BASE) && (uCmd <= YW_WIN_IDM_TB_MIC_OFFLINE))
  {
    yw__orb_apply_mic_cmd(pstOrb, &stTb.stMics, uCmd, YW_WIN_IDM_TB_MIC_BASE,
                          YW_WIN_IDM_TB_MIC_OFFLINE);
  }
  return;
}

static void yw__orb_show_context_menu(dm_io yw_win_float_orb_t *pstOrb)
{
  yw_shell_p1_audio_dev_list_st stList;
  HMENU hMenu = CreatePopupMenu();
  HMENU hMicSub = NULL;
  POINT pt;
  UINT uCmd = 0u;

  if (NULL == hMenu)
  {
    return;
  }
  /* VOI-06: 折叠主球右键菜单：语种切换 + 麦克风级联子菜单 + 隐藏桌面悬浮钮 */
  (void)AppendMenuW(hMenu,
                    (YW_WIN_VOICE_LANG_AUTO == pstOrb->u8VoiceLang) ? (MF_STRING | MF_CHECKED)
                                                                    : MF_STRING,
                    YW__ORB_IDM_LANG_AUTO, L"\x4E2D\x82F1\x81EA\x52A8");
  (void)AppendMenuW(hMenu,
                    (YW_WIN_VOICE_LANG_ZH == pstOrb->u8VoiceLang) ? (MF_STRING | MF_CHECKED)
                                                                  : MF_STRING,
                    YW__ORB_IDM_LANG_ZH, L"\x4EC5\x4E2D\x6587");
  (void)AppendMenuW(hMenu,
                    (YW_WIN_VOICE_LANG_EN == pstOrb->u8VoiceLang) ? (MF_STRING | MF_CHECKED)
                                                                  : MF_STRING,
                    YW__ORB_IDM_LANG_EN, L"\x4EC5\x82F1\x6587");

  memset(&stList, 0, sizeof(stList));
  if (NULL != pstOrb->stOps.pfQueryMics)
  {
    pstOrb->stOps.pfQueryMics(pstOrb->stOps.pvUser, &stList);
  }
  hMicSub = yw_win_menu_build_mics(pstOrb->acMicDev, &stList, YW__ORB_IDM_MIC_BASE,
                                   YW__ORB_IDM_MIC_OFFLINE, 0);
  if (NULL != hMicSub)
  {
    (void)AppendMenuW(hMenu, MF_SEPARATOR, 0u, NULL);
    (void)AppendMenuW(hMenu, MF_POPUP, (UINT_PTR)hMicSub, L"\x9EA6\x514B\x98CE");
  }

  if (NULL != pstOrb->stOps.pfDisableOrb)
  {
    (void)AppendMenuW(hMenu, MF_SEPARATOR, 0u, NULL);
    (void)AppendMenuW(hMenu, MF_STRING, YW__ORB_IDM_DISABLE,
                      L"\x9690\x85CF\x684C\x9762\x60AC\x6D6E\x94AE");
  }

  yw__orb_hide_tip(pstOrb);
  yw_shell_orb_fsm_set_menu(&pstOrb->stFsm, 1);
  yw__orb_sync_timer(pstOrb);
  (void)GetCursorPos(&pt);
  uCmd = yw__orb_track_menu(pstOrb, hMenu, pt);
  (void)DestroyMenu(hMenu);
  yw_shell_orb_fsm_set_menu(&pstOrb->stFsm, 0);
  yw__orb_sync_timer(pstOrb);

  if ((YW__ORB_IDM_LANG_AUTO == uCmd) || (YW__ORB_IDM_LANG_ZH == uCmd) ||
      (YW__ORB_IDM_LANG_EN == uCmd))
  {
    uint8 u8Lang = (uint8)(uCmd - YW__ORB_IDM_LANG_AUTO);
    pstOrb->u8VoiceLang = u8Lang;
    if (NULL != pstOrb->stOps.pfSelectVoiceLang)
    {
      pstOrb->stOps.pfSelectVoiceLang(pstOrb->stOps.pvUser, u8Lang);
    }
  }
  else if (YW__ORB_IDM_DISABLE == uCmd)
  {
    if (NULL != pstOrb->stOps.pfDisableOrb)
    {
      pstOrb->stOps.pfDisableOrb(pstOrb->stOps.pvUser);
    }
  }
  else if (uCmd >= YW__ORB_IDM_MIC_BASE)
  {
    yw__orb_apply_mic_cmd(pstOrb, &stList, uCmd, YW__ORB_IDM_MIC_BASE, YW__ORB_IDM_MIC_OFFLINE);
  }
  return;
}

static LRESULT CALLBACK yw__orb_tip_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  if (WM_MOUSEACTIVATE == uMsg)
  {
    return MA_NOACTIVATE;
  }
  if (WM_NCHITTEST == uMsg)
  {
    return HTTRANSPARENT;
  }
  return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static void yw__orb_handle_down(dm_io yw_win_float_orb_t *pstOrb, dm_in HWND hwnd, dm_in int iX,
                                dm_in int iY, dm_in POINT ptScr, dm_in int bIsTouch,
                                dm_in UINT32 u32PtrId)
{
  int iHit = yw__orb_hit_test(pstOrb, iX, iY);

  yw__orb_hide_tip(pstOrb);
  if (0 != bIsTouch)
  {
    pstOrb->bTouchActive = 1;
    pstOrb->u32TouchPtrId = u32PtrId;
    pstOrb->ptTouchClient.x = iX;
    pstOrb->ptTouchClient.y = iY;
    if (pstOrb->iHover != iHit)
    {
      pstOrb->iHover = iHit;
      yw__orb_render(pstOrb);
    }
  }
  pstOrb->iPressed = iHit;
  pstOrb->bDidDrag = 0;
  pstOrb->bDidLongCollapse = 0;
  pstOrb->u64DownMs = GetTickCount64();
  if (YW__ORB_HIT_MAIN == iHit)
  {
    pstOrb->bDragging = 1;
    pstOrb->ptDragStart = ptScr;
    pstOrb->ptCenterStart = pstOrb->ptCenter;
    if (0 == bIsTouch) (void)SetCapture(hwnd);
    if (0 != pstOrb->stFsm.bRingOpen)
    {
      yw_shell_orb_fsm_begin_long_press(&pstOrb->stFsm);
      yw__orb_sync_timer(pstOrb);
    }
  }
  else if (0 == iHit)
  {
    /* YW-066 / YW-075: 先装填 FSM 与长按定时器，鼠标走 SetCapture、触控靠 WM_POINTER 保活，最后发首字 Backspace */
    pstOrb->bRightHoldingDel = 0;
    yw_shell_orb_fsm_begin_del_hold(&pstOrb->stFsm);
    yw__orb_sync_timer(pstOrb);
    if (0 == bIsTouch) (void)SetCapture(hwnd);
    yw_win_send_vkey(VK_BACK, 0);
  }
  else if ((iHit >= 1) && (iHit < YW_SHELL_ORB_SKILL_COUNT) && (0 == bIsTouch))
  {
    (void)SetCapture(hwnd);
  }
  return;
}

static void yw__orb_handle_move(dm_io yw_win_float_orb_t *pstOrb, dm_in HWND hwnd, dm_in int iX,
                                dm_in int iY, dm_in POINT ptScr, dm_in int bIsTouch)
{
  if (0 != bIsTouch)
  {
    pstOrb->ptTouchClient.x = iX;
    pstOrb->ptTouchClient.y = iY;
  }
  else if (0 == pstOrb->bTrackLeave)
  {
    TRACKMOUSEEVENT stTme = {(DWORD)sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0u};
    if (TrackMouseEvent(&stTme)) pstOrb->bTrackLeave = 1;
  }
  if (0 != pstOrb->bDragging)
  {
    /* YW-053: 拖拽阈值按当前窗口 DPI 缩放为 8 DIP 欧氏距离，高分屏消除误拖 */
    if ((0 != pstOrb->bDidDrag) ||
        (0 != yw_shell_orb_exceeds_drag_px(ptScr.x - pstOrb->ptDragStart.x,
                                           ptScr.y - pstOrb->ptDragStart.y, yw_win_dpi_u32(hwnd))))
    {
      int iSz = (pstOrb->iCanvasPx > 0) ? pstOrb->iCanvasPx : YW_SHELL_ORB_COLLAPSED_CANVAS;
      if (0 == pstOrb->bDidDrag)
      {
        pstOrb->bDidDrag = 1;
        yw__orb_hide_tip(pstOrb);
        yw_shell_orb_fsm_end_hold(&pstOrb->stFsm);
        yw__orb_sync_timer(pstOrb);
      }
      /* 拖动中锁定扇形展开角，整窗直接平移不重绘、绝不旋转甩飞技能键 */
      pstOrb->ptCenter.x = pstOrb->ptCenterStart.x + (ptScr.x - pstOrb->ptDragStart.x);
      pstOrb->ptCenter.y = pstOrb->ptCenterStart.y + (ptScr.y - pstOrb->ptDragStart.y);
      yw__orb_clamp_center(pstOrb);
      (void)SetWindowPos(hwnd, NULL, pstOrb->ptCenter.x - iSz / 2, pstOrb->ptCenter.y - iSz / 2, 0,
                         0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    return;
  }
  {
    int iHov = yw__orb_hit_test(pstOrb, iX, iY);
    if (YW__ORB_HIT_NONE != pstOrb->iPressed)
    {
      int iVisHov = (iHov == pstOrb->iPressed) ? iHov : YW__ORB_HIT_NONE;
      yw__orb_hide_tip(pstOrb);
      if (iVisHov != pstOrb->iHover)
      {
        pstOrb->iHover = iVisHov;
        yw__orb_render(pstOrb);
      }
    }
    else if ((0 == bIsTouch) && (iHov != pstOrb->iHover))
    {
      pstOrb->iHover = iHov;
      yw__orb_render(pstOrb);
      if (YW__ORB_HIT_NONE != iHov) yw__orb_show_tip(pstOrb, iHov);
      else yw__orb_hide_tip(pstOrb);
    }
  }
  return;
}

static void yw__orb_handle_up(dm_io yw_win_float_orb_t *pstOrb, dm_in HWND hwnd, dm_in int iX,
                              dm_in int iY, dm_in int bIsTouch)
{
  int iPressed = pstOrb->iPressed;
  int iReleaseHit = yw__orb_hit_test(pstOrb, iX, iY);
  int bDrag = pstOrb->bDidDrag;
  int bLongCol = pstOrb->bDidLongCollapse;
  int bClearHov = 0;
  int bRendered = 0;
  uint64 u64Held = GetTickCount64() - pstOrb->u64DownMs;

  pstOrb->bDragging = 0;
  pstOrb->bDidDrag = 0;
  pstOrb->iPressed = YW__ORB_HIT_NONE;
  if ((0 == bIsTouch) && (GetCapture() == hwnd)) (void)ReleaseCapture();
  if ((0 != bIsTouch) && (YW__ORB_HIT_NONE != pstOrb->iHover))
  {
    pstOrb->iHover = YW__ORB_HIT_NONE;
    bClearHov = 1;
  }
  yw_shell_orb_fsm_end_hold(&pstOrb->stFsm);
  yw__orb_sync_timer(pstOrb);

  if (0 != bDrag)
  {
    double dPrevAngle = pstOrb->dFanAngleRad;
    yw__orb_clamp_center(pstOrb);
    yw__orb_update_fan_angle(pstOrb);
    yw__orb_save_pos_reg(pstOrb);
    yw_shell_orb_fsm_touch_activity(&pstOrb->stFsm);
    yw__orb_sync_timer(pstOrb);
    if ((fabs(pstOrb->dFanAngleRad - dPrevAngle) > 0.001) || (0 != bClearHov) ||
        (yw__orb_dpi_u32(pstOrb) != pstOrb->u32RenderedDpi))
    {
      yw__orb_render(pstOrb);
    }
    return;
  }
  if (0 != bLongCol)
  {
    if (0 != bClearHov) yw__orb_render(pstOrb);
    return;
  }
  if (YW__ORB_HIT_MAIN == iPressed)
  {
    if (u64Held >= (uint64)YW_SHELL_ORB_LONG_PRESS_MS)
    {
      if (0 != pstOrb->stFsm.bRingOpen)
      {
        (void)yw_shell_orb_fsm_collapse(&pstOrb->stFsm);
        yw__orb_sync_timer(pstOrb);
        yw__orb_render(pstOrb);
        bRendered = 1;
      }
    }
    else
    {
      yw_shell_orb_act_et eAct = yw_shell_orb_fsm_click_main(&pstOrb->stFsm);
      yw__orb_update_fan_angle(pstOrb);
      yw__orb_sync_timer(pstOrb);
      yw__orb_render(pstOrb);
      bRendered = 1;
      if (YW_SHELL_ORB_ACT_VOICE_KEEP_PARTIAL == eAct)
      {
        if (NULL != pstOrb->stOps.pfKeepPartial) pstOrb->stOps.pfKeepPartial(pstOrb->stOps.pvUser);
        else if (NULL != pstOrb->stOps.pfToggleVoice) pstOrb->stOps.pfToggleVoice(pstOrb->stOps.pvUser);
      }
      else if (((YW_SHELL_ORB_ACT_VOICE_START == eAct) || (YW_SHELL_ORB_ACT_VOICE_STOP == eAct)) &&
               (NULL != pstOrb->stOps.pfToggleVoice))
      {
        pstOrb->stOps.pfToggleVoice(pstOrb->stOps.pvUser);
      }
    }
  }
  else if (0 == iPressed)
  {
    yw_shell_orb_fsm_touch_activity(&pstOrb->stFsm);
    yw__orb_sync_timer(pstOrb);
  }
  else if ((iPressed >= 1) && (iPressed < YW_SHELL_ORB_SKILL_COUNT))
  {
    if (0 != yw_shell_orb_skill_should_fire(iPressed, iReleaseHit))
    {
      if (0 != bClearHov)
      {
        yw__orb_render(pstOrb);
        bRendered = 1;
      }
      if (1 == iPressed)
      {
        yw_win_send_vkey((WORD)'Z', 1);
        yw_shell_orb_fsm_touch_activity(&pstOrb->stFsm);
        yw__orb_sync_timer(pstOrb);
      }
      else if (2 == iPressed)
      {
        POINT ptMenu = {iX, iY};
        if (0 != bIsTouch) (void)ClientToScreen(hwnd, &ptMenu);
        yw__orb_show_toolbox_menu(pstOrb, (0 != bIsTouch) ? &ptMenu : NULL);
      }
      else if (3 == iPressed)
      {
        yw_shell_orb_act_et eAct = yw_shell_orb_fsm_click_enter(&pstOrb->stFsm);
        yw__orb_sync_timer(pstOrb);
        if (YW_SHELL_ORB_ACT_KEEP_PARTIAL_ENTER == eAct) yw__orb_render(pstOrb);
        if (NULL != pstOrb->stOps.pfSendReturn)
        {
          pstOrb->stOps.pfSendReturn(pstOrb->stOps.pvUser);
        }
        else
        {
          if ((YW_SHELL_ORB_ACT_KEEP_PARTIAL_ENTER == eAct) && (NULL != pstOrb->stOps.pfKeepPartial))
          {
            pstOrb->stOps.pfKeepPartial(pstOrb->stOps.pvUser);
          }
          yw_win_send_vkey(VK_RETURN, 0);
        }
      }
    }
    else
    {
      yw_shell_orb_fsm_touch_activity(&pstOrb->stFsm);
      yw__orb_sync_timer(pstOrb);
      if ((0 == bIsTouch) && (pstOrb->iHover != iReleaseHit))
      {
        pstOrb->iHover = iReleaseHit;
        yw__orb_render(pstOrb);
        bRendered = 1;
      }
    }
  }
  if ((0 != bClearHov) && (0 == bRendered)) yw__orb_render(pstOrb);
  return;
}

static void yw__orb_cancel_touch(dm_io yw_win_float_orb_t *pstOrb, dm_in int bRender)
{
  int bWasDrag = (NULL != pstOrb) ? pstOrb->bDidDrag : 0;
  int bClearHov = ((NULL != pstOrb) && (YW__ORB_HIT_NONE != pstOrb->iHover)) ? 1 : 0;

  if (NULL == pstOrb) return;
  pstOrb->bTouchActive = 0;
  pstOrb->u32TouchPtrId = 0u;
  pstOrb->bDragging = 0;
  pstOrb->bDidDrag = 0;
  pstOrb->iPressed = YW__ORB_HIT_NONE;
  pstOrb->iHover = YW__ORB_HIT_NONE;
  yw_shell_orb_fsm_end_hold(&pstOrb->stFsm);
  yw__orb_sync_timer(pstOrb);
  if (0 == bRender) return;
  if (0 != bWasDrag)
  {
    yw__orb_clamp_center(pstOrb);
    yw__orb_update_fan_angle(pstOrb);
    yw__orb_save_pos_reg(pstOrb);
    yw__orb_render(pstOrb);
  }
  else if (0 != bClearHov) yw__orb_render(pstOrb);
  return;
}

static int yw__orb_on_pointer(dm_io yw_win_float_orb_t *pstOrb, dm_in HWND hwnd, dm_in UINT uMsg,
                              dm_in WPARAM wParam, dm_in LPARAM lParam)
{
  UINT32 u32PtrId = (UINT32)GET_POINTERID_WPARAM(wParam);
  POINT ptScr = {(int)(short)LOWORD(lParam), (int)(short)HIWORD(lParam)};
  POINT ptCli = ptScr;

  if (NULL == pstOrb) return 0;
  if (WM_POINTERDOWN == uMsg)
  {
    if (0 == yw__orb_is_touch_ptr(u32PtrId)) return 0;
    if ((0 != IS_POINTER_CANCELED_WPARAM(wParam)) ||
        ((0 != pstOrb->bTouchActive) && (pstOrb->u32TouchPtrId != u32PtrId)))
    {
      return 1;
    }
    (void)ScreenToClient(hwnd, &ptCli);
    yw__orb_handle_down(pstOrb, hwnd, ptCli.x, ptCli.y, ptScr, 1, u32PtrId);
    return 1;
  }
  if ((0 == pstOrb->bTouchActive) || (pstOrb->u32TouchPtrId != u32PtrId))
  {
    return ((WM_POINTERUPDATE == uMsg) || (WM_POINTERUP == uMsg)) ? yw__orb_is_touch_ptr(u32PtrId)
                                                                  : 0;
  }
  if ((WM_POINTERCAPTURECHANGED == uMsg) || (0 != IS_POINTER_CANCELED_WPARAM(wParam)))
  {
    yw__orb_cancel_touch(pstOrb, 1);
    return 1;
  }
  (void)ScreenToClient(hwnd, &ptCli);
  pstOrb->ptTouchClient = ptCli;
  if ((WM_POINTERUP == uMsg) || (!IS_POINTER_INCONTACT_WPARAM(wParam)))
  {
    pstOrb->bTouchActive = 0;
    pstOrb->u32TouchPtrId = 0u;
    yw__orb_handle_up(pstOrb, hwnd, ptCli.x, ptCli.y, 1);
  }
  else yw__orb_handle_move(pstOrb, hwnd, ptCli.x, ptCli.y, ptScr, 1);
  return 1;
}

static void yw__orb_on_timer(dm_io yw_win_float_orb_t *pstOrb, dm_in HWND hwnd)
{
  yw_shell_orb_timer_mode_et ePrevMode = pstOrb->stFsm.eTimerMode;
  yw_shell_orb_act_et eAct = YW_SHELL_ORB_ACT_NONE;

  if (0 != yw_shell_orb_fsm_is_del_holding(&pstOrb->stFsm))
  {
    int bInputDown = yw__orb_is_del_input_down(pstOrb);
    int bOnDel = 0;
    yw_shell_orb_del_tick_res_et eTick = YW_SHELL_ORB_DEL_TICK_STOP;

    if (0 != bInputDown)
    {
      POINT ptCur = pstOrb->ptTouchClient;
      if ((0 != pstOrb->bTouchActive) || (GetCursorPos(&ptCur) && ScreenToClient(hwnd, &ptCur)))
      {
        bOnDel = (0 == yw__orb_hit_test(pstOrb, ptCur.x, ptCur.y)) ? 1 : 0;
      }
    }
    eTick = yw_shell_orb_fsm_step_del_timer(&pstOrb->stFsm, bInputDown, bOnDel);
    if (YW_SHELL_ORB_DEL_TICK_STOP == eTick)
    {
      int bClearHov =
          ((0 != pstOrb->bTouchActive) && (YW__ORB_HIT_NONE != pstOrb->iHover)) ? 1 : 0;
      pstOrb->bTouchActive = 0;
      pstOrb->u32TouchPtrId = 0u;
      pstOrb->iPressed = YW__ORB_HIT_NONE;
      pstOrb->bRightHoldingDel = 0;
      if (0 != bClearHov)
      {
        pstOrb->iHover = YW__ORB_HIT_NONE;
        yw__orb_render(pstOrb);
      }
      yw__orb_sync_timer(pstOrb);
      if (GetCapture() == hwnd) (void)ReleaseCapture();
      return;
    }
    if ((ePrevMode != pstOrb->stFsm.eTimerMode) || (0 == pstOrb->stFsm.bTimerActive))
    {
      yw__orb_sync_timer(pstOrb);
    }
    if (YW_SHELL_ORB_DEL_TICK_FIRE == eTick) yw_win_send_vkey(VK_BACK, 0);
    return;
  }

  eAct = yw_shell_orb_fsm_on_timer(&pstOrb->stFsm);
  yw__orb_sync_timer(pstOrb);
  if (YW_SHELL_ORB_ACT_COLLAPSED == eAct)
  {
    if (YW_SHELL_ORB_TMR_LONG_PRESS == ePrevMode) pstOrb->bDidLongCollapse = 1;
    pstOrb->iHover = YW__ORB_HIT_NONE;
    yw__orb_hide_tip(pstOrb);
    yw__orb_render(pstOrb);
  }
  return;
}

static LRESULT CALLBACK yw__orb_wnd_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  yw_win_float_orb_t *pstOrb =
      (yw_win_float_orb_t *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

  switch (uMsg)
  {
  case WM_CREATE:
  {
    CREATESTRUCTW *pstCs = (CREATESTRUCTW *)lParam;
    if (NULL != pstCs) (void)SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)pstCs->lpCreateParams);
    return 0;
  }
  case WM_MOUSEACTIVATE:
  case WM_POINTERACTIVATE:
    return MA_NOACTIVATE;
  case WM_TABLET_QUERYSYSTEMGESTURESTATUS:
    return (LRESULT)yw_win_orb_tablet_gesture_flags();
  case WM_DPICHANGED:
  case WM_DISPLAYCHANGE:
    if (NULL != pstOrb)
    {
      yw__orb_clamp_center(pstOrb);
      yw__orb_update_fan_angle(pstOrb);
      yw__orb_hide_tip(pstOrb);
      if (0 != pstOrb->bVisible) yw__orb_render(pstOrb);
    }
    return 0;
  case WM_CAPTURECHANGED:
    if (NULL != pstOrb)
    {
      int bWasDrag = pstOrb->bDidDrag;
      int bPhysDown = yw__orb_is_del_input_down(pstOrb);
      pstOrb->bDragging = 0;
      pstOrb->bDidDrag = 0;
      pstOrb->bRightDownCollapsed = 0;
      if (0 == yw_shell_orb_should_keep_del_on_capture_lost(&pstOrb->stFsm, bPhysDown))
      {
        pstOrb->iPressed = YW__ORB_HIT_NONE;
        pstOrb->bRightHoldingDel = 0;
        yw_shell_orb_fsm_end_hold(&pstOrb->stFsm);
        yw__orb_sync_timer(pstOrb);
      }
      if (0 != bWasDrag)
      {
        yw__orb_clamp_center(pstOrb);
        yw__orb_update_fan_angle(pstOrb);
        yw__orb_save_pos_reg(pstOrb);
        yw__orb_render(pstOrb);
      }
    }
    return 0;
  case WM_DESTROY:
    if ((NULL != pstOrb) && (0 != pstOrb->bTouchActive)) yw__orb_cancel_touch(pstOrb, 0);
    return 0;
  case WM_CANCELMODE:
    if (NULL != pstOrb)
    {
      if (0 != pstOrb->bTouchActive)
      {
        yw__orb_cancel_touch(pstOrb, 1);
        return 0;
      }
      if (0 != yw_shell_orb_should_keep_del_on_capture_lost(&pstOrb->stFsm,
                                                            yw__orb_is_del_input_down(pstOrb)))
      {
        return 0;
      }
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
  case WM_POINTERDOWN:
  case WM_POINTERUPDATE:
  case WM_POINTERUP:
  case WM_POINTERCAPTURECHANGED:
    return (0 != yw__orb_on_pointer(pstOrb, hwnd, uMsg, wParam, lParam))
               ? 0
               : DefWindowProcW(hwnd, uMsg, wParam, lParam);
  case WM_TIMER:
    if ((YW__ORB_TIMER_ID == wParam) && (NULL != pstOrb)) yw__orb_on_timer(pstOrb, hwnd);
    return 0;
  case WM_MOUSELEAVE:
    if (NULL != pstOrb)
    {
      pstOrb->bTrackLeave = 0;
      yw__orb_hide_tip(pstOrb);
      if ((0 == pstOrb->bTouchActive) && (YW__ORB_HIT_NONE != pstOrb->iHover))
      {
        pstOrb->iHover = YW__ORB_HIT_NONE;
        yw__orb_render(pstOrb);
      }
    }
    return 0;
  case WM_MOUSEMOVE:
  case WM_LBUTTONDOWN:
    if ((NULL != pstOrb) && (0 == pstOrb->bTouchActive))
    {
      POINT ptScr = {0, 0};
      int iX = (int)(short)LOWORD(lParam);
      int iY = (int)(short)HIWORD(lParam);
      (void)GetCursorPos(&ptScr);
      if (WM_MOUSEMOVE == uMsg) yw__orb_handle_move(pstOrb, hwnd, iX, iY, ptScr, 0);
      else yw__orb_handle_down(pstOrb, hwnd, iX, iY, ptScr, 0, 0u);
    }
    return 0;
  case WM_LBUTTONUP:
    if ((NULL != pstOrb) && (0 == pstOrb->bTouchActive) && (0 == pstOrb->bRightHoldingDel))
    {
      yw__orb_handle_up(pstOrb, hwnd, (int)(short)LOWORD(lParam), (int)(short)HIWORD(lParam), 0);
    }
    return 0;
  case WM_RBUTTONDOWN:
    if ((NULL != pstOrb) && (0 == pstOrb->bTouchActive))
    {
      int iHit = yw__orb_hit_test(pstOrb, (int)(short)LOWORD(lParam), (int)(short)HIWORD(lParam));
      yw__orb_hide_tip(pstOrb);
      pstOrb->bRightHoldingDel = 0;
      pstOrb->bRightDownCollapsed = 0;
      if (0 != pstOrb->stFsm.bRingOpen)
      {
        if ((YW__ORB_HIT_MAIN == iHit) || (YW__ORB_HIT_NONE == iHit))
        {
          pstOrb->iHover = YW__ORB_HIT_NONE;
          (void)yw_shell_orb_fsm_collapse(&pstOrb->stFsm);
          yw__orb_sync_timer(pstOrb);
          yw__orb_render(pstOrb);
        }
        else if (0 == iHit)
        {
          /* YW-065 / YW-066: 展开态右键删字键先装填 FSM 与 65ms 周期定时器，再 SetCapture，最后发首字 Backspace */
          pstOrb->iPressed = 0;
          pstOrb->bRightHoldingDel = 1;
          yw_shell_orb_fsm_begin_del_repeat(&pstOrb->stFsm);
          yw__orb_sync_timer(pstOrb);
          (void)SetCapture(hwnd);
          yw_win_send_vkey(VK_BACK, 0);
        }
      }
      else if (YW__ORB_HIT_MAIN == iHit) pstOrb->bRightDownCollapsed = 1;
    }
    return 0;
  case WM_RBUTTONUP:
    if (NULL != pstOrb)
    {
      if (0 != pstOrb->bRightHoldingDel)
      {
        pstOrb->bRightHoldingDel = 0;
        pstOrb->iPressed = YW__ORB_HIT_NONE;
        if (GetCapture() == hwnd) (void)ReleaseCapture();
        yw_shell_orb_fsm_end_hold(&pstOrb->stFsm);
        yw__orb_sync_timer(pstOrb);
      }
      else if (0 != pstOrb->bRightDownCollapsed)
      {
        pstOrb->bRightDownCollapsed = 0;
        if (0 == pstOrb->stFsm.bRingOpen) yw__orb_show_context_menu(pstOrb);
      }
    }
    return 0;
  default:
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
  }
}

yw_win_float_orb_t *yw_win_float_orb_create(dm_in HINSTANCE hInst,
                                            dm_in const yw_win_float_orb_ops_st *pstOps)
{
  yw_win_float_orb_t *pstOrb = (yw_win_float_orb_t *)calloc(1u, sizeof(*pstOrb));
  WNDCLASSEXW stWc;
  WNDCLASSEXW stTipWc;
  RECT rcWork;

  if ((NULL == pstOrb) || (NULL == pstOps))
  {
    free(pstOrb);
    return NULL;
  }
  pstOrb->hInst = hInst;
  pstOrb->stOps = *pstOps;
  pstOrb->iHover = YW__ORB_HIT_NONE;
  pstOrb->iPressed = YW__ORB_HIT_NONE;
  pstOrb->dFanAngleRad = yw_shell_orb_fan_angle_for_edges(0, 0);
  pstOrb->u8VoiceLang = YW_WIN_VOICE_LANG_AUTO;
  yw_shell_orb_fsm_init(&pstOrb->stFsm);

  memset(&rcWork, 0, sizeof(rcWork));
  if (SystemParametersInfoW(SPI_GETWORKAREA, 0u, &rcWork, 0u))
  {
    pstOrb->ptCenter.x = rcWork.right - 56;
    pstOrb->ptCenter.y = rcWork.bottom - 120;
  }
  else
  {
    pstOrb->ptCenter.x = 800;
    pstOrb->ptCenter.y = 600;
  }

  memset(&stWc, 0, sizeof(stWc));
  stWc.cbSize = (UINT)sizeof(stWc);
  stWc.lpfnWndProc = yw__orb_wnd_proc;
  stWc.hInstance = hInst;
  stWc.hCursor = LoadCursorW(NULL, IDC_HAND);
  stWc.lpszClassName = YW__ORB_CLASS;
  (void)RegisterClassExW(&stWc);

  memset(&stTipWc, 0, sizeof(stTipWc));
  stTipWc.cbSize = (UINT)sizeof(stTipWc);
  stTipWc.lpfnWndProc = yw__orb_tip_proc;
  stTipWc.hInstance = hInst;
  stTipWc.lpszClassName = YW__ORB_TIP_CLASS;
  (void)RegisterClassExW(&stTipWc);
  stTipWc.lpfnWndProc = DefWindowProcW;
  stTipWc.lpszClassName = YW__ORB_MENU_CLASS;
  (void)RegisterClassExW(&stTipWc);

  pstOrb->hwnd = CreateWindowExW(
      WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, YW__ORB_CLASS, L"",
      WS_POPUP, 0, 0, YW_SHELL_ORB_COLLAPSED_CANVAS, YW_SHELL_ORB_COLLAPSED_CANVAS, NULL, NULL,
      hInst, pstOrb);
  if (NULL == pstOrb->hwnd)
  {
    free(pstOrb);
    return NULL;
  }
  yw__orb_disable_touch_feedback(pstOrb->hwnd);
  pstOrb->hwndTip = CreateWindowExW(
      WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
      YW__ORB_TIP_CLASS, L"", WS_POPUP, 0, 0, 64, 24, NULL, NULL, hInst, NULL);
  pstOrb->hwndMenu = CreateWindowExW(WS_EX_TOOLWINDOW, YW__ORB_MENU_CLASS, L"", WS_OVERLAPPED, 0,
                                     0, 0, 0, NULL, NULL, hInst, NULL);

  (void)yw__orb_load_pos_reg(pstOrb);
  yw__orb_clamp_center(pstOrb);
  yw__orb_update_fan_angle(pstOrb);
  return pstOrb;
}

void yw_win_float_orb_destroy(dm_io yw_win_float_orb_t *pstOrb)
{
  if (NULL == pstOrb)
  {
    return;
  }
  if (NULL != pstOrb->hwndMenu)
  {
    (void)DestroyWindow(pstOrb->hwndMenu);
    pstOrb->hwndMenu = NULL;
  }
  if (NULL != pstOrb->hwndTip)
  {
    (void)DestroyWindow(pstOrb->hwndTip);
    pstOrb->hwndTip = NULL;
  }
  if (NULL != pstOrb->hwnd)
  {
    (void)KillTimer(pstOrb->hwnd, YW__ORB_TIMER_ID);
    (void)RemovePropW(pstOrb->hwnd, YW__ORB_TABLET_PROP);
    (void)DestroyWindow(pstOrb->hwnd);
    pstOrb->hwnd = NULL;
  }
  free(pstOrb);
  return;
}

void yw_win_float_orb_set_visible(dm_io yw_win_float_orb_t *pstOrb, dm_in int bVisible)
{
  if ((NULL == pstOrb) || (NULL == pstOrb->hwnd))
  {
    return;
  }
  pstOrb->bVisible = (0 != bVisible) ? 1 : 0;
  if (0 == pstOrb->bVisible)
  {
    yw__orb_hide_tip(pstOrb);
    pstOrb->iHover = YW__ORB_HIT_NONE;
    pstOrb->iPressed = YW__ORB_HIT_NONE;
    pstOrb->bDragging = 0;
    pstOrb->bDidDrag = 0;
    pstOrb->bRightHoldingDel = 0;
    pstOrb->bTouchActive = 0;
    pstOrb->u32TouchPtrId = 0u;
    pstOrb->u32RenderedDpi = 0u;
    (void)yw_shell_orb_fsm_collapse(&pstOrb->stFsm);
    yw__orb_sync_timer(pstOrb);
    (void)ShowWindow(pstOrb->hwnd, SW_HIDE);
  }
  else
  {
    yw__orb_clamp_center(pstOrb);
    yw__orb_update_fan_angle(pstOrb);
    yw__orb_render(pstOrb);
    (void)ShowWindow(pstOrb->hwnd, SW_SHOWNOACTIVATE);
  }
  return;
}

void yw_win_float_orb_set_voice_state(dm_io yw_win_float_orb_t *pstOrb, dm_in uint8 u8VoiceState)
{
  int bPrevRec = 0;
  int bPrevAsr = 0;
  yw_shell_orb_timer_mode_et ePrevMode = YW_SHELL_ORB_TMR_NONE;
  int bPrevActive = 0;
  uint32 u32PrevMs = 0u;
  uint32 u32PrevSeq = 0u;

  if (NULL == pstOrb) return;
  bPrevRec = pstOrb->stFsm.bRecording;
  bPrevAsr = pstOrb->stFsm.bVoiceAsr;
  ePrevMode = pstOrb->stFsm.eTimerMode;
  bPrevActive = pstOrb->stFsm.bTimerActive;
  u32PrevMs = pstOrb->stFsm.u32TimerMs;
  u32PrevSeq = pstOrb->stFsm.u32AutoResetSeq;
  yw_shell_orb_fsm_set_voice_state(&pstOrb->stFsm, u8VoiceState);
  if ((bPrevRec == pstOrb->stFsm.bRecording) && (bPrevAsr == pstOrb->stFsm.bVoiceAsr))
  {
    return;
  }
  if ((ePrevMode != pstOrb->stFsm.eTimerMode) || (bPrevActive != pstOrb->stFsm.bTimerActive) ||
      (u32PrevMs != pstOrb->stFsm.u32TimerMs) || (u32PrevSeq != pstOrb->stFsm.u32AutoResetSeq))
  {
    yw__orb_sync_timer(pstOrb);
  }
  if (0 != pstOrb->bVisible)
  {
    yw__orb_render(pstOrb);
  }
  return;
}

void yw_win_float_orb_set_mic_dev(dm_io yw_win_float_orb_t *pstOrb, dm_in const char *pcMicDev)
{
  if (NULL == pstOrb)
  {
    return;
  }
  (void)snprintf(pstOrb->acMicDev, sizeof(pstOrb->acMicDev), "%s",
                 (NULL != pcMicDev) ? pcMicDev : "");
  return;
}

void yw_win_float_orb_set_voice_lang(dm_io yw_win_float_orb_t *pstOrb, dm_in uint8 u8VoiceLang)
{
  if (NULL == pstOrb)
  {
    return;
  }
  pstOrb->u8VoiceLang = u8VoiceLang;
  return;
}
#endif
