/**
 ******************************************************************************
 * @file    yw_tray_p2_bridge.h
 * @brief   Linux 托盘宿主 P2 总装桥接（剪贴板/KVM/截图回调接线、悬浮球键入注入与原子状态落盘）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_TRAY_P2_BRIDGE_H
#define YW_TRAY_P2_BRIDGE_H

#include "yw_linux_ctl.h"
#include "yw_linux_ipc.h"
#include "yw_shell_voice_fsm.h"
#include "yw_tray_panel_p2.h"
#include <dm/type.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_TRAY_ORB_COPY_TEXT_MAX 4096u
#define YW_TRAY_REM_OK 0
#define YW_TRAY_REM_ERR_IO (-1)
#define YW_TRAY_REM_ERR_NOT_CFG (-2)

typedef struct yw_tray_toolbox_state_in
{
  uint8_t bCapEnabled;
  uint8_t u8VoiceLang;
  uint8_t au8Pad[2];
  const char *pcCapHotkey;
  const char *pcMicDev;
  const char *pcAsrModel;
  const char *pcModelDir;
  const char *pcRemoteJsonPath; /* NULL 时自动解析 XDG_DATA_HOME/yiwei/asr_remote.json */
  const yw_shell_p1_audio_dev_list_st *pstMics;
} yw_tray_toolbox_state_in_st;

typedef struct yw_tray_orb_state
{
  uint8_t bVisible;
  uint8_t u8Lang;
  uint8_t u8VoiceState;
  uint8_t u8AudioLevel;
  uint8_t u8BadgePrimary;
  uint8_t au8Pad[3];
  char acBadgeDotHex[16];
  yw_shell_vbar_vm_st stVbar;
  const char *pcCopyFullText; /* 仅 COPY_PENDING/COPY_COPIED 写出（<=4096B），否则必为空串 */
} yw_tray_orb_state_st;

typedef struct yw_tray_p2_bridge yw_tray_p2_bridge_t;

yw_tray_p2_bridge_t *yw_tray_p2_bridge_create(dm_io yw_linux_ipc_t *pstIpc,
                                              dm_in const char *pcSelfExe);
void yw_tray_p2_bridge_destroy(dm_io yw_tray_p2_bridge_t *pstBr);
void yw_tray_p2_bridge_fill_ext_cbs(dm_io yw_tray_p2_bridge_t *pstBr,
                                    dm_out yw_tray_p2_ext_cbs_st *pstCbs);
void yw_tray_p2_bridge_on_share_event(dm_io yw_tray_p2_bridge_t *pstBr,
                                      dm_in const yw_shell_share_ev_st *pstEv);
void yw_tray_p2_bridge_trigger_capture(dm_io yw_tray_p2_bridge_t *pstBr, dm_in uint8_t u8Mode);
int yw_tray_p2_bridge_inject_orb_cmd(dm_io yw_tray_p2_bridge_t *pstBr,
                                     dm_in yw_linux_ctl_cmd_et eCmd);
int yw_tray_p2_bridge_write_orb_state(dm_in const yw_tray_orb_state_st *pstState);
int yw_tray_p2_bridge_format_toolbox_json(dm_in const yw_tray_toolbox_state_in_st *pstIn,
                                          dm_out char *pcOut, dm_in size_t uCap);
int yw_tray_p2_bridge_set_remote_asr_enabled(dm_in uint8_t bEnabled);

#ifdef __cplusplus
}
#endif

#endif /* YW_TRAY_P2_BRIDGE_H */
