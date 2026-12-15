/**
 ******************************************************************************
 * @file    yw_win_voice_bar.h
 * @brief   1:1 Mac 双层语音条：108x38 底药丸（纯 8 柱苇金音浪+白麦标）+ 上方 6px 独立顶气泡。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_WIN_VOICE_BAR_H
#define YW_WIN_VOICE_BAR_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "yw_win_common.h"

#ifdef __cplusplus
extern "C"
{
#endif

typedef struct yw_win_voice_bar_ops
{
  void (*pfSelectVoiceLang)(dm_io void *pvUser, dm_in uint8 u8VoiceLang);
  void (*pfQueryMics)(dm_io void *pvUser, dm_out yw_shell_p1_audio_dev_list_st *pstOut);
  void (*pfSelectMic)(dm_io void *pvUser, dm_in const char *pcDevName);
  void (*pfCancelVoice)(dm_io void *pvUser);
  void (*pfCopyText)(dm_io void *pvUser, dm_in const char *pcUtf8);
  void *pvUser;
  /* YW-024 可选回调（置 NULL 完全向后兼容）：录音态左键单击药丸停止录音并触发转写 */
  void (*pfOnStopVoice)(dm_io void *pvUser);
} yw_win_voice_bar_ops_st;

typedef struct yw_win_voice_bar yw_win_voice_bar_t;

yw_win_voice_bar_t *yw_win_voice_bar_create(dm_in HINSTANCE hInst,
                                            dm_in const yw_win_voice_bar_ops_st *pstOps);
void yw_win_voice_bar_destroy(dm_io yw_win_voice_bar_t *pstBar);

void yw_win_voice_bar_set_prefs(dm_io yw_win_voice_bar_t *pstBar, dm_in uint8 u8VoiceLang,
                                dm_in const char *pcMicDev);
void yw_win_voice_bar_on_theme_change(dm_io yw_win_voice_bar_t *pstBar);

/* 更新实时录音/识别态与电平，显示 i32WarnCode 报错（永不静默吞错） */
void yw_win_voice_bar_update_event(dm_io yw_win_voice_bar_t *pstBar,
                                   dm_in const yw_shell_p1_voice_ev_st *pstEv);

/* YW-066: 双模式语音气泡交付后收敛动作（纯 C 可单测） */
typedef enum yw_win_vbar_dual_act
{
  YW_VBAR_DUAL_NONE = 0,
  YW_VBAR_DUAL_CLEAR_BUBBLE = 1,
  YW_VBAR_DUAL_UPDATE_PREVIEW = 2,
  YW_VBAR_DUAL_SHOW_COPIED = 3
} yw_win_vbar_dual_act_et;

/* 语音胶囊屏内相对位置持久化参数（水平比例 0..1000，默认 500 居中；距工作区底部 DIP 偏移，默认 12） */
#define YW_WIN_VBAR_REL_X_MAX 1000u
#define YW_WIN_VBAR_DEFAULT_REL_X1000 500u
#define YW_WIN_VBAR_DEFAULT_BOT_DIP 12

typedef struct yw_win_vbar_rel_pos
{
  uint32 u32RelX1000;
  int32 i32BotDip;
} yw_win_vbar_rel_pos_st;

/* 纯 C 语音胶囊跨屏/混 DPI 相对位置映射、工作区钳制与反算（供 voice_bar 与 test_win_proto 复用） */
/* YW_TEST_HOOK */
void yw_win_voice_bar_clamp_anchor_in_rect(dm_in const yw_win_rect_i32_st *pstWork, dm_in int iWndW,
                                           dm_in int iWndH, dm_in int iMarginPx,
                                           dm_in int32 i32AnchorX, dm_in int32 i32AnchorY,
                                           dm_out int32 *pi32OutAnchorX,
                                           dm_out int32 *pi32OutAnchorY, dm_out int32 *pi32OutDstX,
                                           dm_out int32 *pi32OutDstY);
/* YW_TEST_HOOK */
void yw_win_voice_bar_map_rel_to_origin(dm_in const yw_win_vbar_rel_pos_st *pstRel,
                                        dm_in const yw_win_rect_i32_st *pstWork,
                                        dm_in uint32 u32Dpi, dm_in int iWndW, dm_in int iWndH,
                                        dm_in int iMarginPx, dm_out int32 *pi32OutAnchorX,
                                        dm_out int32 *pi32OutAnchorY, dm_out int32 *pi32OutDstX,
                                        dm_out int32 *pi32OutDstY);
/* YW_TEST_HOOK */
void yw_win_voice_bar_anchor_to_rel(dm_in int32 i32AnchorX, dm_in int32 i32AnchorY,
                                    dm_in const yw_win_rect_i32_st *pstWork, dm_in uint32 u32Dpi,
                                    dm_out yw_win_vbar_rel_pos_st *pstRelOut);

/* YW-066: 纯 C 语音无框累计拼接、实时预览拼接、截尾与双模式收敛判定（供 tray 与 test_win_proto 复用） */
size_t yw_win_voice_accum_append(dm_io char *pcAccum, dm_in size_t uAccumCap,
                                 dm_in const char *pcSeg);
size_t yw_win_voice_accum_compose_preview(dm_in const char *pcAccum, dm_in const char *pcRaw,
                                          dm_out char *pcOut, dm_in size_t uOutCap);
yw_win_vbar_dual_act_et yw_win_voice_bubble_decide_after_deliver(dm_in int iDeliverRes,
                                                                  dm_in uint8 u8VoiceState,
                                                                  dm_in int bHasCopyAccum);

/* 独立 38px 圆角气泡：无焦点自动复制反馈（尾截 16 字 +「已复制」，2.5s 自动收起）或错误提示 */
void yw_win_voice_bar_clear_bubble(dm_io yw_win_voice_bar_t *pstBar);
void yw_win_voice_bar_set_preview(dm_io yw_win_voice_bar_t *pstBar, dm_in const char *pcUtf8);
void yw_win_voice_bar_show_copied(dm_io yw_win_voice_bar_t *pstBar, dm_in const char *pcCopiedUtf8);
void yw_win_voice_bar_show_toast(dm_io yw_win_voice_bar_t *pstBar, dm_in const wchar_t *pwMsg,
                                 dm_in uint32 u32DurationMs);
void yw_win_voice_bar_hide(dm_io yw_win_voice_bar_t *pstBar);

#ifdef __cplusplus
}
#endif

#endif /* YW_WIN_VOICE_BAR_H */
