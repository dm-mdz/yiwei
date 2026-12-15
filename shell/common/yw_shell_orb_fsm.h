/**
 ******************************************************************************
 * @file    yw_shell_orb_fsm.h
 * @brief   Win/Mac 外壳共用悬浮球状态机与 4 象限几何算法（纯 C11，0 OS 依赖）。
 *
 * 跨端唯一真相源：
 *   - 4 象限离散扇形展开角（常规左上 -3π/4，仅贴左/上边 95 DIP 时离散翻转）；
 *   - 工作区中心回拉钳制（支持 Win Y 向下整数矩形与 Mac Cocoa Y 向上浮点矩形）；
 *   - 唯一单定时器槽位状态机（展开 60s 自动收起 / 350ms 长按折叠 / 左键 320ms+65ms 连删 /
 *     YW-087 右键 120ms 脉冲删词与 65ms 连删 / REC 态光晕判定 / 8 DIP 欧氏拖拽阈值）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_SHELL_ORB_FSM_H
#define YW_SHELL_ORB_FSM_H

#include <dm/type.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_SHELL_ORB_COLLAPSED_DIA 40
#define YW_SHELL_ORB_EXPANDED_DIA 46
#define YW_SHELL_ORB_SKILL_DIA 32
#define YW_SHELL_ORB_SKILL_RADIUS 52
#define YW_SHELL_ORB_SKILL_SPAN_DEG 132
#define YW_SHELL_ORB_SKILL_COUNT 4
#define YW_SHELL_ORB_COLLAPSED_CANVAS 66
#define YW_SHELL_ORB_EXPANDED_CANVAS 164
#define YW_SHELL_ORB_LONG_PRESS_MS 350u
#define YW_SHELL_ORB_DEL_HOLD_MS 320u
#define YW_SHELL_ORB_RIGHT_DEL_HOLD_MS 120u
#define YW_SHELL_ORB_DEL_REPEAT_MS 65u
#define YW_SHELL_ORB_AUTO_COLLAPSE_MS 60000u
#define YW_SHELL_ORB_DRAG_THRESH_DIP 8
#define YW_SHELL_ORB_CLAMP_PAD_DIP 26
#define YW_SHELL_ORB_EDGE_FLIP_DIP 95
#define YW_SHELL_ORB_PI 3.14159265358979323846

#define YW_SHELL_ORB_VST_IDLE 0u
#define YW_SHELL_ORB_VST_REC 1u
#define YW_SHELL_ORB_VST_ASR 2u

typedef enum yw_shell_orb_timer_mode
{
  YW_SHELL_ORB_TMR_NONE = 0,
  YW_SHELL_ORB_TMR_LONG_PRESS = 1,
  YW_SHELL_ORB_TMR_DEL_HOLD = 2,
  YW_SHELL_ORB_TMR_DEL_REPEAT = 3,
  YW_SHELL_ORB_TMR_AUTO_COLLAPSE = 4
} yw_shell_orb_timer_mode_et;

typedef enum yw_shell_orb_act
{
  YW_SHELL_ORB_ACT_NONE = 0,
  YW_SHELL_ORB_ACT_EXPANDED = 1,
  YW_SHELL_ORB_ACT_COLLAPSED = 2,
  YW_SHELL_ORB_ACT_VOICE_START = 3,
  YW_SHELL_ORB_ACT_VOICE_STOP = 4,
  YW_SHELL_ORB_ACT_DEL_CHAR = 5,
  YW_SHELL_ORB_ACT_VOICE_KEEP_PARTIAL = 6,
  YW_SHELL_ORB_ACT_SEND_RETURN = 7,
  YW_SHELL_ORB_ACT_KEEP_PARTIAL_ENTER = 8
} yw_shell_orb_act_et;

typedef enum yw_shell_orb_del_tick_res
{
  YW_SHELL_ORB_DEL_TICK_STOP = 0,
  YW_SHELL_ORB_DEL_TICK_PAUSE = 1,
  YW_SHELL_ORB_DEL_TICK_FIRE = 2
} yw_shell_orb_del_tick_res_et;

typedef enum yw_shell_orb_right_del_act
{
  YW_SHELL_ORB_RDEL_ACT_NONE = 0,
  YW_SHELL_ORB_RDEL_ACT_DEL_WORD = 1,
  YW_SHELL_ORB_RDEL_ACT_DEL_CHAR = 2
} yw_shell_orb_right_del_act_et;

typedef struct yw_shell_orb_rect_f64
{
  double dMinX;
  double dMinY;
  double dMaxX;
  double dMaxY;
} yw_shell_orb_rect_f64_st;

typedef struct yw_shell_orb_fsm
{
  int bRingOpen;
  int bRecording;
  int bMenuShowing;
  yw_shell_orb_timer_mode_et eTimerMode;
  int bTimerActive;
  uint32 u32TimerMs;
  int bVoiceAsr;
  uint32 u32AutoResetSeq;
  uint32 u32AutoCollapseMs; /* 0 使用默认 60000ms，支持测试注入缩时 */
  int bRightDelHold;        /* YW-087: 右键 / Afar-iPad 120ms 延迟持按标记 */
  int bRightDelRepeatFired; /* YW-087: 右键持按是否已触发 65ms 连删 */
} yw_shell_orb_fsm_st;

void yw_shell_orb_fsm_init(dm_out yw_shell_orb_fsm_st *pstFsm);
void yw_shell_orb_fsm_set_auto_collapse_ms(dm_io yw_shell_orb_fsm_st *pstFsm,
                                           dm_in uint32 u32AutoMs);
/* YW_TEST_HOOK: 供单测直接设置展开态 */
void yw_shell_orb_fsm_set_ring_open(dm_io yw_shell_orb_fsm_st *pstFsm, dm_in int bRingOpen);
yw_shell_orb_act_et yw_shell_orb_fsm_click_main(dm_io yw_shell_orb_fsm_st *pstFsm);
yw_shell_orb_act_et yw_shell_orb_fsm_click_enter(dm_io yw_shell_orb_fsm_st *pstFsm);
/* YW_TEST_HOOK: 供单测直接切换录音态 */
void yw_shell_orb_fsm_set_recording(dm_io yw_shell_orb_fsm_st *pstFsm, dm_in int bRecording);
void yw_shell_orb_fsm_set_voice_state(dm_io yw_shell_orb_fsm_st *pstFsm, dm_in uint8 u8VoiceState);
void yw_shell_orb_fsm_set_menu(dm_io yw_shell_orb_fsm_st *pstFsm, dm_in int bMenuShowing);
void yw_shell_orb_fsm_begin_long_press(dm_io yw_shell_orb_fsm_st *pstFsm);
void yw_shell_orb_fsm_begin_del_hold(dm_io yw_shell_orb_fsm_st *pstFsm);
void yw_shell_orb_fsm_begin_right_del_hold(dm_io yw_shell_orb_fsm_st *pstFsm);
void yw_shell_orb_fsm_begin_del_repeat(dm_io yw_shell_orb_fsm_st *pstFsm);
void yw_shell_orb_fsm_end_hold(dm_io yw_shell_orb_fsm_st *pstFsm);
yw_shell_orb_right_del_act_et yw_shell_orb_fsm_end_right_del_hold(dm_io yw_shell_orb_fsm_st *pstFsm,
                                                                  dm_in uint64 u64HeldMs);
void yw_shell_orb_fsm_touch_activity(dm_io yw_shell_orb_fsm_st *pstFsm);
yw_shell_orb_act_et yw_shell_orb_fsm_on_timer(dm_io yw_shell_orb_fsm_st *pstFsm);
yw_shell_orb_act_et yw_shell_orb_fsm_collapse(dm_io yw_shell_orb_fsm_st *pstFsm);
int yw_shell_orb_fsm_is_rec_glow(dm_in const yw_shell_orb_fsm_st *pstFsm);
int yw_shell_orb_fsm_is_del_holding(dm_in const yw_shell_orb_fsm_st *pstFsm);
int yw_shell_orb_should_keep_del_on_capture_lost(dm_in const yw_shell_orb_fsm_st *pstFsm,
                                                 dm_in int bPhysBtnDown);
yw_shell_orb_del_tick_res_et yw_shell_orb_fsm_step_del_timer(dm_io yw_shell_orb_fsm_st *pstFsm,
                                                             dm_in int bInputDown,
                                                             dm_in int bOnDel);

int yw_shell_orb_skill_should_fire(dm_in int iPressedHit, dm_in int iReleaseHit);
/* YW_TEST_HOOK: 供单测校验不同 DPI 下的欧氏拖拽像素阈值 */
int yw_shell_orb_drag_thresh_px(dm_in uint32 u32Dpi);
int yw_shell_orb_exceeds_drag_px(dm_in int iDx, dm_in int iDy, dm_in uint32 u32Dpi);
int yw_shell_orb_exceeds_drag_f64(dm_in double dDx, dm_in double dDy, dm_in double dThresh);

/* 离散 4 象限扇形展开角：常规左上 -3π/4，贴左/上边 margin 离散翻转 */
double yw_shell_orb_fan_angle_for_edges(dm_in int bNearLeft, dm_in int bNearTop);
double yw_shell_orb_fan_angle_for_center(dm_in double dCenterX, dm_in double dCenterY,
                                         dm_in const yw_shell_orb_rect_f64_st *pstWork,
                                         dm_in double dEdgeMargin, dm_in int bYAxisUp);

/* 工作区中心坐标钳制（多屏拓扑变化自动拉回可见工作区） */
void yw_shell_orb_clamp_center_i32(dm_in int32 i32Left, dm_in int32 i32Top, dm_in int32 i32Right,
                                   dm_in int32 i32Bottom, dm_in int32 i32Pad, dm_io int32 *pi32X,
                                   dm_io int32 *pi32Y);
void yw_shell_orb_clamp_center_f64(dm_in const yw_shell_orb_rect_f64_st *pstWork, dm_in double dPad,
                                   dm_io double *pdX, dm_io double *pdY);

#ifdef __cplusplus
}
#endif

#endif /* YW_SHELL_ORB_FSM_H */
