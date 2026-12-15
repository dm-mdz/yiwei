/**
 ******************************************************************************
 * @file    yw_linux_evdev.h
 * @brief   Linux 只读 evdev 进阶语音热键监听（opendir 全量扫描、绝不独占设备、GMainLoop 事件驱动、空载 0 轮询）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_LINUX_EVDEV_H
#define YW_LINUX_EVDEV_H

#include "yw_shell_voice_fsm.h"
#include <dm/type.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_LNX_EVDEV_MAX_DEVS 8u
#define YW_LNX_EVDEV_GUIDANCE_CMD "sudo usermod -aG input $USER"

typedef struct yw_linux_evdev_status
{
  uint8_t bAvailable;
  uint8_t bPermDenied;
  uint8_t au8Pad[2];
  uint32_t u32ScannedNodes;
  uint32_t u32OpenDevs;
  uint32_t u32PermDeniedCount;
  char acGuidanceUtf8[192];
} yw_linux_evdev_status_st;

typedef void (*yw_linux_evdev_action_cb)(dm_io void *pvUser, dm_in yw_shell_hk_act_et eAct);

typedef struct yw_linux_evdev yw_linux_evdev_t;

/* YW_TEST_HOOK: 将 Linux input EV_KEY 扫描码映射为跨端 YW_SHELL_KEY_*（未知返 0） */
uint16_t yw_linux_evdev_map_keycode(dm_in uint16_t u16LinuxCode);

/* YW_TEST_HOOK: 只读扫描指定目录（NULL 默认 "/dev/input"）统计权限与可用键盘数；可用于无硬件单测 */
void yw_linux_evdev_probe_dir(dm_in const char *pcInputDir,
                              dm_out yw_linux_evdev_status_st *pstStatus);

/* YW_TEST_HOOK: 创建并按需挂入 GLib GMainLoop（bAttachLoop=0 仅用于 L1 单测） */
yw_linux_evdev_t *yw_linux_evdev_create_ex(dm_in const char *pcInputDir,
                                           dm_in const yw_shell_hotkey_st *pstHk,
                                           dm_in yw_linux_evdev_action_cb pfOnAction,
                                           dm_io void *pvUser, dm_in uint8_t bAttachLoop);

yw_linux_evdev_t *yw_linux_evdev_create(dm_in const yw_shell_hotkey_st *pstHk,
                                        dm_in yw_linux_evdev_action_cb pfOnAction,
                                        dm_io void *pvUser);

void yw_linux_evdev_destroy(dm_io yw_linux_evdev_t *pstEv);

/* 读取只读探测与权限降级状态（不弹窗） */
void yw_linux_evdev_get_status(dm_in const yw_linux_evdev_t *pstEv,
                               dm_out yw_linux_evdev_status_st *pstOut);

/* 同步语音配置、打断开关与服务端语音状态 */
void yw_linux_evdev_set_config(dm_io yw_linux_evdev_t *pstEv, dm_in int bVoiceEnabled,
                               dm_in const yw_shell_hotkey_st *pstHk, dm_in int bRecordingHk);
void yw_linux_evdev_set_key_interrupt(dm_io yw_linux_evdev_t *pstEv, dm_in int bEnable);
int yw_linux_evdev_on_voice_state(dm_io yw_linux_evdev_t *pstEv, dm_in uint8_t u8VoiceState,
                                  dm_in uint64_t u64CurUtterId, dm_in uint64_t u64EvUtterId);
void yw_linux_evdev_set_stopping(dm_io yw_linux_evdev_t *pstEv, dm_in int bStopping);

/* YW_TEST_HOOK: 纯事件喂入与按住超时推进（供真实读取回调与 L1 单测共用） */
yw_shell_hk_act_et yw_linux_evdev_feed_key(dm_io yw_linux_evdev_t *pstEv, dm_in uint16_t u16LinuxCode,
                                           dm_in int32_t i32Value, dm_in uint64_t u64NowMs);
/* YW_TEST_HOOK */
yw_shell_hk_act_et yw_linux_evdev_poll_hold(dm_io yw_linux_evdev_t *pstEv, dm_in uint64_t u64NowMs);
/* YW_TEST_HOOK */
uint32_t yw_linux_evdev_active_timer_count(dm_in const yw_linux_evdev_t *pstEv);

#ifdef __cplusplus
}
#endif

#endif /* YW_LINUX_EVDEV_H */
