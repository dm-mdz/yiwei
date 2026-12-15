/**
 ******************************************************************************
 * @file    yw_shell_orb_fsm.c
 * @brief   Win/Mac 外壳共用悬浮球状态机与 4 象限几何算法实现（纯 C11，0 OS 依赖）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_shell_orb_fsm.h"

#include <math.h>
#include <string.h>

static uint32 yw__orb_fsm_auto_ms(dm_in const yw_shell_orb_fsm_st *pstFsm)
{
  return ((NULL != pstFsm) && (pstFsm->u32AutoCollapseMs > 0u)) ? pstFsm->u32AutoCollapseMs
                                                                : YW_SHELL_ORB_AUTO_COLLAPSE_MS;
}

static int yw__orb_scale_dip(dm_in int iDip, dm_in uint32 u32Dpi)
{
  uint32 u32SafeDpi = (u32Dpi >= 96u) ? u32Dpi : 96u;
  if (iDip <= 0)
  {
    return 0;
  }
  return (int)(((uint64)(uint32)iDip * (uint64)u32SafeDpi + 48u) / 96u);
}

static int yw__orb_fsm_is_hold_mode(dm_in yw_shell_orb_timer_mode_et eMode)
{
  return ((YW_SHELL_ORB_TMR_LONG_PRESS == eMode) || (YW_SHELL_ORB_TMR_DEL_HOLD == eMode) ||
          (YW_SHELL_ORB_TMR_DEL_REPEAT == eMode))
             ? 1
             : 0;
}

static void yw__orb_fsm_refresh_auto(dm_io yw_shell_orb_fsm_st *pstFsm)
{
  /* YW-065: 展开态长按主球或连删期间禁止被外部状态刷新冲掉为 AutoCollapse */
  if ((0 != pstFsm->bRingOpen) && (0 != yw__orb_fsm_is_hold_mode(pstFsm->eTimerMode)))
  {
    return;
  }
  if ((0 == pstFsm->bRingOpen) || (0 != pstFsm->bRecording) || (0 != pstFsm->bVoiceAsr) ||
      (0 != pstFsm->bMenuShowing))
  {
    if ((0 == pstFsm->bRingOpen) || (YW_SHELL_ORB_TMR_AUTO_COLLAPSE == pstFsm->eTimerMode))
    {
      pstFsm->eTimerMode = YW_SHELL_ORB_TMR_NONE;
      pstFsm->bTimerActive = 0;
      pstFsm->u32TimerMs = 0u;
    }
    return;
  }
  pstFsm->eTimerMode = YW_SHELL_ORB_TMR_AUTO_COLLAPSE;
  pstFsm->bTimerActive = 1;
  pstFsm->u32TimerMs = yw__orb_fsm_auto_ms(pstFsm);
  pstFsm->u32AutoResetSeq++;
  return;
}

static void yw__orb_fsm_arm_hold(dm_io yw_shell_orb_fsm_st *pstFsm,
                                 dm_in yw_shell_orb_timer_mode_et eMode, dm_in uint32 u32Ms,
                                 dm_in int bRightDel)
{
  if ((NULL == pstFsm) || (0 == pstFsm->bRingOpen))
  {
    return;
  }
  pstFsm->eTimerMode = eMode;
  pstFsm->bTimerActive = 1;
  pstFsm->u32TimerMs = u32Ms;
  pstFsm->bRightDelHold = (0 != bRightDel) ? 1 : 0;
  pstFsm->bRightDelRepeatFired = 0;
  return;
}

static int32 yw__orb_clamp_i32(dm_in int32 i32Val, dm_in int32 i32Lo, dm_in int32 i32Hi)
{
  if (i32Hi < i32Lo)
  {
    i32Hi = i32Lo;
  }
  if (i32Val < i32Lo)
  {
    return i32Lo;
  }
  return (i32Val > i32Hi) ? i32Hi : i32Val;
}

static double yw__orb_clamp_f64(dm_in double dVal, dm_in double dLo, dm_in double dHi)
{
  if (dHi < dLo)
  {
    dHi = dLo;
  }
  if (dVal < dLo)
  {
    return dLo;
  }
  return (dVal > dHi) ? dHi : dVal;
}

void yw_shell_orb_fsm_init(dm_out yw_shell_orb_fsm_st *pstFsm)
{
  if (NULL != pstFsm)
  {
    memset(pstFsm, 0, sizeof(*pstFsm));
  }
  return;
}

void yw_shell_orb_fsm_set_auto_collapse_ms(dm_io yw_shell_orb_fsm_st *pstFsm, dm_in uint32 u32AutoMs)
{
  if (NULL == pstFsm)
  {
    return;
  }
  pstFsm->u32AutoCollapseMs = u32AutoMs;
  if ((0 != pstFsm->bTimerActive) && (YW_SHELL_ORB_TMR_AUTO_COLLAPSE == pstFsm->eTimerMode))
  {
    pstFsm->u32TimerMs = yw__orb_fsm_auto_ms(pstFsm);
  }
  return;
}

void yw_shell_orb_fsm_set_ring_open(dm_io yw_shell_orb_fsm_st *pstFsm, dm_in int bRingOpen)
{
  if (NULL == pstFsm)
  {
    return;
  }
  if (0 == bRingOpen)
  {
    (void)yw_shell_orb_fsm_collapse(pstFsm);
    return;
  }
  pstFsm->bRingOpen = 1;
  yw__orb_fsm_refresh_auto(pstFsm);
  return;
}

yw_shell_orb_act_et yw_shell_orb_fsm_click_main(dm_io yw_shell_orb_fsm_st *pstFsm)
{
  if (NULL == pstFsm)
  {
    return YW_SHELL_ORB_ACT_NONE;
  }
  if (0 != pstFsm->bVoiceAsr)
  {
    pstFsm->bVoiceAsr = 0;
    pstFsm->bRecording = 0;
    yw__orb_fsm_refresh_auto(pstFsm);
    return YW_SHELL_ORB_ACT_VOICE_KEEP_PARTIAL;
  }
  if (0 == pstFsm->bRingOpen)
  {
    pstFsm->bRingOpen = 1;
    if (0 == pstFsm->bRecording)
    {
      pstFsm->bRecording = 1;
      yw__orb_fsm_refresh_auto(pstFsm);
      return YW_SHELL_ORB_ACT_VOICE_START;
    }
    yw__orb_fsm_refresh_auto(pstFsm);
    return YW_SHELL_ORB_ACT_EXPANDED;
  }
  if (0 != pstFsm->bRecording)
  {
    pstFsm->bRecording = 0;
    yw__orb_fsm_refresh_auto(pstFsm);
    return YW_SHELL_ORB_ACT_VOICE_STOP;
  }
  pstFsm->bRecording = 1;
  yw__orb_fsm_refresh_auto(pstFsm);
  return YW_SHELL_ORB_ACT_VOICE_START;
}

yw_shell_orb_act_et yw_shell_orb_fsm_click_enter(dm_io yw_shell_orb_fsm_st *pstFsm)
{
  if (NULL == pstFsm)
  {
    return YW_SHELL_ORB_ACT_NONE;
  }
  if (0 != pstFsm->bVoiceAsr)
  {
    pstFsm->bVoiceAsr = 0;
    pstFsm->bRecording = 0;
    yw__orb_fsm_refresh_auto(pstFsm);
    return YW_SHELL_ORB_ACT_KEEP_PARTIAL_ENTER;
  }
  yw_shell_orb_fsm_touch_activity(pstFsm);
  return YW_SHELL_ORB_ACT_SEND_RETURN;
}

void yw_shell_orb_fsm_set_recording(dm_io yw_shell_orb_fsm_st *pstFsm, dm_in int bRecording)
{
  if (NULL == pstFsm)
  {
    return;
  }
  pstFsm->bRecording = (0 != bRecording) ? 1 : 0;
  pstFsm->bVoiceAsr = 0;
  yw__orb_fsm_refresh_auto(pstFsm);
  return;
}

void yw_shell_orb_fsm_set_voice_state(dm_io yw_shell_orb_fsm_st *pstFsm, dm_in uint8 u8VoiceState)
{
  if (NULL == pstFsm)
  {
    return;
  }
  pstFsm->bRecording = ((uint8)YW_SHELL_ORB_VST_REC == u8VoiceState) ? 1 : 0;
  pstFsm->bVoiceAsr = ((uint8)YW_SHELL_ORB_VST_ASR == u8VoiceState) ? 1 : 0;
  yw__orb_fsm_refresh_auto(pstFsm);
  return;
}

void yw_shell_orb_fsm_set_menu(dm_io yw_shell_orb_fsm_st *pstFsm, dm_in int bMenuShowing)
{
  if (NULL == pstFsm)
  {
    return;
  }
  pstFsm->bMenuShowing = (0 != bMenuShowing) ? 1 : 0;
  yw__orb_fsm_refresh_auto(pstFsm);
  return;
}

void yw_shell_orb_fsm_begin_long_press(dm_io yw_shell_orb_fsm_st *pstFsm)
{
  yw__orb_fsm_arm_hold(pstFsm, YW_SHELL_ORB_TMR_LONG_PRESS, YW_SHELL_ORB_LONG_PRESS_MS, 0);
  return;
}

void yw_shell_orb_fsm_begin_del_hold(dm_io yw_shell_orb_fsm_st *pstFsm)
{
  yw__orb_fsm_arm_hold(pstFsm, YW_SHELL_ORB_TMR_DEL_HOLD, YW_SHELL_ORB_DEL_HOLD_MS, 0);
  return;
}

void yw_shell_orb_fsm_begin_right_del_hold(dm_io yw_shell_orb_fsm_st *pstFsm)
{
  yw__orb_fsm_arm_hold(pstFsm, YW_SHELL_ORB_TMR_DEL_HOLD, YW_SHELL_ORB_RIGHT_DEL_HOLD_MS, 1);
  return;
}

void yw_shell_orb_fsm_begin_del_repeat(dm_io yw_shell_orb_fsm_st *pstFsm)
{
  yw__orb_fsm_arm_hold(pstFsm, YW_SHELL_ORB_TMR_DEL_REPEAT, YW_SHELL_ORB_DEL_REPEAT_MS, 0);
  return;
}

void yw_shell_orb_fsm_end_hold(dm_io yw_shell_orb_fsm_st *pstFsm)
{
  if (NULL == pstFsm)
  {
    return;
  }
  pstFsm->bRightDelHold = 0;
  pstFsm->bRightDelRepeatFired = 0;
  if (0 != yw__orb_fsm_is_hold_mode(pstFsm->eTimerMode))
  {
    pstFsm->eTimerMode = YW_SHELL_ORB_TMR_NONE;
    pstFsm->bTimerActive = 0;
    pstFsm->u32TimerMs = 0u;
    yw__orb_fsm_refresh_auto(pstFsm);
  }
  return;
}

yw_shell_orb_right_del_act_et yw_shell_orb_fsm_end_right_del_hold(dm_io yw_shell_orb_fsm_st *pstFsm,
                                                                  dm_in uint64 u64HeldMs)
{
  int bRepeatFired = 0;

  if ((NULL == pstFsm) || (0 == pstFsm->bRightDelHold))
  {
    return YW_SHELL_ORB_RDEL_ACT_NONE;
  }
  bRepeatFired = pstFsm->bRightDelRepeatFired;
  yw_shell_orb_fsm_end_hold(pstFsm);
  if (0 != bRepeatFired)
  {
    return YW_SHELL_ORB_RDEL_ACT_NONE;
  }
  return (u64HeldMs < (uint64)YW_SHELL_ORB_RIGHT_DEL_HOLD_MS) ? YW_SHELL_ORB_RDEL_ACT_DEL_WORD
                                                              : YW_SHELL_ORB_RDEL_ACT_DEL_CHAR;
}

void yw_shell_orb_fsm_touch_activity(dm_io yw_shell_orb_fsm_st *pstFsm)
{
  if (NULL == pstFsm)
  {
    return;
  }
  if ((YW_SHELL_ORB_TMR_NONE == pstFsm->eTimerMode) ||
      (YW_SHELL_ORB_TMR_AUTO_COLLAPSE == pstFsm->eTimerMode))
  {
    yw__orb_fsm_refresh_auto(pstFsm);
  }
  return;
}

yw_shell_orb_act_et yw_shell_orb_fsm_on_timer(dm_io yw_shell_orb_fsm_st *pstFsm)
{
  if ((NULL == pstFsm) || (0 == pstFsm->bTimerActive))
  {
    return YW_SHELL_ORB_ACT_NONE;
  }
  if ((YW_SHELL_ORB_TMR_LONG_PRESS == pstFsm->eTimerMode) ||
      (YW_SHELL_ORB_TMR_AUTO_COLLAPSE == pstFsm->eTimerMode))
  {
    return yw_shell_orb_fsm_collapse(pstFsm);
  }
  if (YW_SHELL_ORB_TMR_DEL_HOLD == pstFsm->eTimerMode)
  {
    if (0 != pstFsm->bRightDelHold)
    {
      pstFsm->bRightDelRepeatFired = 1;
    }
    pstFsm->eTimerMode = YW_SHELL_ORB_TMR_DEL_REPEAT;
    pstFsm->bTimerActive = 1;
    pstFsm->u32TimerMs = YW_SHELL_ORB_DEL_REPEAT_MS;
    return YW_SHELL_ORB_ACT_DEL_CHAR;
  }
  return (YW_SHELL_ORB_TMR_DEL_REPEAT == pstFsm->eTimerMode) ? YW_SHELL_ORB_ACT_DEL_CHAR
                                                             : YW_SHELL_ORB_ACT_NONE;
}

yw_shell_orb_act_et yw_shell_orb_fsm_collapse(dm_io yw_shell_orb_fsm_st *pstFsm)
{
  if (NULL == pstFsm)
  {
    return YW_SHELL_ORB_ACT_NONE;
  }
  pstFsm->bRingOpen = 0;
  pstFsm->eTimerMode = YW_SHELL_ORB_TMR_NONE;
  pstFsm->bTimerActive = 0;
  pstFsm->u32TimerMs = 0u;
  pstFsm->bRightDelHold = 0;
  pstFsm->bRightDelRepeatFired = 0;
  return YW_SHELL_ORB_ACT_COLLAPSED;
}

int yw_shell_orb_fsm_is_rec_glow(dm_in const yw_shell_orb_fsm_st *pstFsm)
{
  return ((NULL != pstFsm) && (0 != pstFsm->bRecording) && (0 == pstFsm->bVoiceAsr)) ? 1 : 0;
}

int yw_shell_orb_fsm_is_del_holding(dm_in const yw_shell_orb_fsm_st *pstFsm)
{
  if ((NULL == pstFsm) || (0 == pstFsm->bRingOpen) || (0 == pstFsm->bTimerActive))
  {
    return 0;
  }
  return ((YW_SHELL_ORB_TMR_DEL_HOLD == pstFsm->eTimerMode) ||
          (YW_SHELL_ORB_TMR_DEL_REPEAT == pstFsm->eTimerMode))
             ? 1
             : 0;
}

int yw_shell_orb_should_keep_del_on_capture_lost(dm_in const yw_shell_orb_fsm_st *pstFsm,
                                                 dm_in int bPhysBtnDown)
{
  return ((0 != bPhysBtnDown) && (0 != yw_shell_orb_fsm_is_del_holding(pstFsm))) ? 1 : 0;
}

yw_shell_orb_del_tick_res_et yw_shell_orb_fsm_step_del_timer(dm_io yw_shell_orb_fsm_st *pstFsm,
                                                             dm_in int bInputDown, dm_in int bOnDel)
{
  yw_shell_orb_act_et eAct = YW_SHELL_ORB_ACT_NONE;

  if ((NULL == pstFsm) || (0 == yw_shell_orb_fsm_is_del_holding(pstFsm)) || (0 == bInputDown))
  {
    yw_shell_orb_fsm_end_hold(pstFsm);
    return YW_SHELL_ORB_DEL_TICK_STOP;
  }
  eAct = yw_shell_orb_fsm_on_timer(pstFsm);
  return ((YW_SHELL_ORB_ACT_DEL_CHAR == eAct) && (0 != bOnDel)) ? YW_SHELL_ORB_DEL_TICK_FIRE
                                                                : YW_SHELL_ORB_DEL_TICK_PAUSE;
}

int yw_shell_orb_skill_should_fire(dm_in int iPressedHit, dm_in int iReleaseHit)
{
  return ((iPressedHit >= 1) && (iPressedHit < YW_SHELL_ORB_SKILL_COUNT) &&
          (iReleaseHit == iPressedHit))
             ? 1
             : 0;
}

int yw_shell_orb_drag_thresh_px(dm_in uint32 u32Dpi)
{
  return yw__orb_scale_dip(YW_SHELL_ORB_DRAG_THRESH_DIP, u32Dpi);
}

int yw_shell_orb_exceeds_drag_px(dm_in int iDx, dm_in int iDy, dm_in uint32 u32Dpi)
{
  int64 i64Dx = (int64)iDx;
  int64 i64Dy = (int64)iDy;
  int64 i64Thresh = (int64)yw_shell_orb_drag_thresh_px(u32Dpi);
  return ((i64Dx * i64Dx + i64Dy * i64Dy) >= (i64Thresh * i64Thresh)) ? 1 : 0;
}

int yw_shell_orb_exceeds_drag_f64(dm_in double dDx, dm_in double dDy, dm_in double dThresh)
{
  if ((dThresh <= 0.0) || (!isfinite(dDx)) || (!isfinite(dDy)))
  {
    return 0;
  }
  return ((dDx * dDx + dDy * dDy) >= (dThresh * dThresh)) ? 1 : 0;
}

double yw_shell_orb_fan_angle_for_edges(dm_in int bNearLeft, dm_in int bNearTop)
{
  if ((0 != bNearLeft) && (0 != bNearTop))
  {
    return YW_SHELL_ORB_PI * 0.25;
  }
  if (0 != bNearLeft)
  {
    return -YW_SHELL_ORB_PI * 0.25;
  }
  if (0 != bNearTop)
  {
    return YW_SHELL_ORB_PI * 0.75;
  }
  return -YW_SHELL_ORB_PI * 0.75;
}

double yw_shell_orb_fan_angle_for_center(dm_in double dCenterX, dm_in double dCenterY,
                                         dm_in const yw_shell_orb_rect_f64_st *pstWork,
                                         dm_in double dEdgeMargin, dm_in int bYAxisUp)
{
  int bNearLeft = 0;
  int bNearTop = 0;

  if (NULL == pstWork)
  {
    return yw_shell_orb_fan_angle_for_edges(0, 0);
  }
  bNearLeft = ((dCenterX - pstWork->dMinX) < dEdgeMargin) ? 1 : 0;
  bNearTop = ((0 != bYAxisUp) ? ((pstWork->dMaxY - dCenterY) < dEdgeMargin)
                              : ((dCenterY - pstWork->dMinY) < dEdgeMargin))
                 ? 1
                 : 0;
  return yw_shell_orb_fan_angle_for_edges(bNearLeft, bNearTop);
}

void yw_shell_orb_clamp_center_i32(dm_in int32 i32Left, dm_in int32 i32Top, dm_in int32 i32Right,
                                   dm_in int32 i32Bottom, dm_in int32 i32Pad, dm_io int32 *pi32X,
                                   dm_io int32 *pi32Y)
{
  if ((NULL == pi32X) || (NULL == pi32Y))
  {
    return;
  }
  *pi32X = yw__orb_clamp_i32(*pi32X, i32Left + i32Pad, i32Right - i32Pad);
  *pi32Y = yw__orb_clamp_i32(*pi32Y, i32Top + i32Pad, i32Bottom - i32Pad);
  return;
}

void yw_shell_orb_clamp_center_f64(dm_in const yw_shell_orb_rect_f64_st *pstWork, dm_in double dPad,
                                   dm_io double *pdX, dm_io double *pdY)
{
  double dCx = 0.0;
  double dCy = 0.0;

  if ((NULL == pstWork) || (NULL == pdX) || (NULL == pdY))
  {
    return;
  }
  dCx = isfinite(*pdX) ? *pdX : ((pstWork->dMinX + pstWork->dMaxX) * 0.5);
  dCy = isfinite(*pdY) ? *pdY : ((pstWork->dMinY + pstWork->dMaxY) * 0.5);
  *pdX = round(yw__orb_clamp_f64(dCx, pstWork->dMinX + dPad, pstWork->dMaxX - dPad));
  *pdY = round(yw__orb_clamp_f64(dCy, pstWork->dMinY + dPad, pstWork->dMaxY - dPad));
  return;
}
