/**
 ******************************************************************************
 * @file    yw_tray_voice_ui.h
 * @brief   GTK4 无焦点语音提示浮窗与 Wayland 双态诚实复制卡（108x38 苇金音浪、0 虚报已复制）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_TRAY_VOICE_UI_H
#define YW_TRAY_VOICE_UI_H

#include "yw_linux_ui_model.h"
#include "yw_shell_voice_fsm.h"
#include <dm/type.h>
#include <gtk/gtk.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

typedef struct yw_tray_voice_decision
{
  uint8_t bShowWindow;
  uint8_t bHideWindow;
  uint8_t bShowPill;
  uint8_t bShowBubble;
  uint8_t bWaveTimerActive;
  uint8_t bShowCopyCard;
  uint8_t bNeedX11ImmediateCopy;
  uint8_t bStartHideTimer;
  yw_shell_vbar_vm_st stVm;
  char acBubblePrimary[192];
  char acBubbleHint[96];
} yw_tray_voice_decision_st;

typedef struct yw_tray_voice_ui_cbs
{
  void (*pfOnSetVoiceLang)(dm_io void *pvUser, dm_in uint8_t u8VoiceLang);
  void (*pfOnCancelVoice)(dm_io void *pvUser);
  void (*pfOnStateUpdated)(dm_io void *pvUser);
  void *pvUser;
} yw_tray_voice_ui_cbs_st;

typedef struct yw_tray_voice_ui yw_tray_voice_ui_t;

/* 过滤过期 REC 心跳回冲：仅拦截 FSM 拒绝且不携带终态文本/段序号的纯心跳包 */
int yw_tray_voice_ui_should_drop_event(dm_in int iFsmAccepted,
                                       dm_in const yw_shell_p1_voice_ev_st *pstEv);

/* YW_TEST_HOOK: 纯状态机裁决逻辑（无需 GTK 显示连接，供 L1 单测直接断言） */
void yw_tray_voice_ui_process_event(dm_io yw_linux_panel_model_st *pstPanel,
                                    dm_in const yw_shell_p1_voice_ev_st *pstEv,
                                    dm_in uint8_t bIsWayland, dm_in uint64_t u64NowMs,
                                    dm_out yw_tray_voice_decision_st *pstDecision);

/* GTK4 无焦点浮窗生命周期 */
yw_tray_voice_ui_t *yw_tray_voice_ui_create(dm_io GtkApplication *pstApp,
                                            dm_io yw_linux_panel_model_st *pstPanel,
                                            dm_in const yw_tray_voice_ui_cbs_st *pstCbs);
void yw_tray_voice_ui_destroy(dm_io yw_tray_voice_ui_t *pstUi);
void yw_tray_voice_ui_on_event(dm_io yw_tray_voice_ui_t *pstUi,
                               dm_in const yw_shell_p1_voice_ev_st *pstEv);
void yw_tray_voice_ui_on_empty_stop(dm_io yw_tray_voice_ui_t *pstUi);
void yw_tray_voice_ui_on_rec_start(dm_io yw_tray_voice_ui_t *pstUi);
void yw_tray_voice_ui_show_copy_text(dm_io yw_tray_voice_ui_t *pstUi, dm_in const char *pcFullUtf8);
void yw_tray_voice_ui_set_suppressed(dm_io yw_tray_voice_ui_t *pstUi, dm_in uint8_t bSuppressed);
void yw_tray_voice_ui_mark_copied(dm_io yw_tray_voice_ui_t *pstUi);
void yw_tray_voice_ui_dismiss(dm_io yw_tray_voice_ui_t *pstUi);
void yw_tray_voice_ui_get_vm(dm_in const yw_tray_voice_ui_t *pstUi,
                             dm_out yw_shell_vbar_vm_st *pstOut);

#ifdef __cplusplus
}
#endif

#endif /* YW_TRAY_VOICE_UI_H */
