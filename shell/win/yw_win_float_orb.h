/**
 ******************************************************************************
 * @file    yw_win_float_orb.h
 * @brief   1:1 对齐 Mac 现役 4 技能环悬浮总控球（40/46px 线性麦标 + 52px 132° 4 键 + 唯一单定时器）。
 *
 * 状态机与 4 象限几何算法统一由 shell/common/yw_shell_orb_fsm.h 提供，本头仅声明 Win32 触控判定与分层窗接口。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_WIN_FLOAT_ORB_H
#define YW_WIN_FLOAT_ORB_H

#include "yw_shell_orb_fsm.h"
#include "yw_win_common.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* YW-075: Win32 禁用系统触控长按方框手势位掩码与原生触控指针判定（纯 C 可单测） */
/* YW_TEST_HOOK */
uint32 yw_win_orb_tablet_gesture_flags(void);
/* YW_TEST_HOOK */
int yw_win_orb_is_touch_pointer_type(dm_in uint32 u32PtrType);
/* YW_TEST_HOOK */
int yw_win_orb_touch_ptr_alive(dm_in int bTouchActive, dm_in int bInfoOk, dm_in uint32 u32PtrFlags);

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "yw_win_menu.h"

typedef struct yw_win_float_orb_ops
{
  void (*pfToggleVoice)(dm_io void *pvUser);
  void (*pfQueryMics)(dm_io void *pvUser, dm_out yw_shell_p1_audio_dev_list_st *pstOut);
  void (*pfSelectMic)(dm_io void *pvUser, dm_in const char *pcDevName);
  void *pvUser;
  /* YW-024 可选回调（置 NULL 完全向后兼容）：右键菜单切换语音语种与隐藏桌面悬浮钮 */
  void (*pfSelectVoiceLang)(dm_io void *pvUser, dm_in uint8 u8VoiceLang);
  void (*pfDisableOrb)(dm_io void *pvUser);
  /* YW-043 可选回调（置 NULL 完全向后兼容）：ASR 转写态点主球保底落字并取消 */
  void (*pfKeepPartial)(dm_io void *pvUser);
  /* YW-052 可选回调（置 NULL 完全向后兼容）：点回车技能键（ASR 态先保底落字再发回车） */
  void (*pfSendReturn)(dm_io void *pvUser);
  /* YW-106 可选回调（置 NULL 完全向后兼容）：第 3 颗技能键「快捷小工具与语音设置」分组菜单 */
  void (*pfQueryToolbox)(dm_io void *pvUser, dm_out yw_win_toolbox_menu_state_st *pstOut);
  void (*pfTriggerCapture)(dm_io void *pvUser);
  void (*pfSelectLocalAsrModel)(dm_io void *pvUser, dm_in const char *pcModelToken);
  void (*pfSelectRemoteAsr)(dm_io void *pvUser);
  void (*pfOpenRemoteAsrConfig)(dm_io void *pvUser);
  void (*pfOpenSettings)(dm_io void *pvUser);
} yw_win_float_orb_ops_st;

typedef struct yw_win_float_orb yw_win_float_orb_t;

yw_win_float_orb_t *yw_win_float_orb_create(dm_in HINSTANCE hInst,
                                            dm_in const yw_win_float_orb_ops_st *pstOps);
void yw_win_float_orb_destroy(dm_io yw_win_float_orb_t *pstOrb);
void yw_win_float_orb_set_visible(dm_io yw_win_float_orb_t *pstOrb, dm_in int bVisible);
void yw_win_float_orb_set_voice_state(dm_io yw_win_float_orb_t *pstOrb, dm_in uint8 u8VoiceState);
void yw_win_float_orb_set_mic_dev(dm_io yw_win_float_orb_t *pstOrb, dm_in const char *pcMicDev);
void yw_win_float_orb_set_voice_lang(dm_io yw_win_float_orb_t *pstOrb, dm_in uint8 u8VoiceLang);
#endif

#ifdef __cplusplus
}
#endif

#endif /* YW_WIN_FLOAT_ORB_H */
