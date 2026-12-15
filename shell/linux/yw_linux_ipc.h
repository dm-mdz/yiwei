/**
 ******************************************************************************
 * @file    yw_linux_ipc.h
 * @brief   Linux 外壳非阻塞 UDS 0600 客户端（仅链 yw_shell_ipc -> dm_plug_static，0
 * libdm/libuv/librime；直接复用 shell/common/yw_shell_p1.h 原生 DTO）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_LINUX_IPC_H
#define YW_LINUX_IPC_H

#include <stddef.h>
#include <stdint.h>
#include <dm/errno.h>
#include <dm/type.h>
#include "yw_ipc_proto.h"
#include "yw_shell_ipc.h"
#include "yw_shell_p1.h"
#include "yw_shell_p2.h"
#include "yw_shell_remote_asr.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_LNX_ERR_RANGE DM__RANGE
#define YW_LNX_HOTWORD_RESP_CAP 65536u
#define YW_LNX_SHARE_MANY_MSG "请把文件放进文件夹后直接发送文件夹"

typedef enum yw_linux_lang
{
  YW_LNX_LANG_ZH = 1,
  YW_LNX_LANG_EN = 2
} yw_linux_lang_et;

typedef enum yw_linux_mod_key
{
  YW_LNX_MODK_LSHIFT = 1,
  YW_LNX_MODK_RSHIFT = 2,
  YW_LNX_MODK_CAPSLOCK = 3,
  YW_LNX_MODK_MOUSE_DOWN = 4
} yw_linux_mod_key_et;

typedef enum yw_linux_mod_act
{
  YW_LNX_MODA_DOWN = 1,
  YW_LNX_MODA_UP = 2,
  YW_LNX_MODA_CANCEL = 3
} yw_linux_mod_act_et;

typedef enum yw_linux_dict_kind
{
  YW_LNX_DICT_COMPACT = 1,
  YW_LNX_DICT_LARGE = 2
} yw_linux_dict_kind_et;

typedef enum yw_linux_voice_state
{
  YW_LNX_VST_IDLE = 0,
  YW_LNX_VST_REC = 1,
  YW_LNX_VST_ASR = 2
} yw_linux_voice_state_et;

typedef enum yw_linux_model_state
{
  YW_LNX_MODEL_NONE = 0,
  YW_LNX_MODEL_DOWNLOADING = 1,
  YW_LNX_MODEL_VERIFYING = 2,
  YW_LNX_MODEL_STANDBY = 3,
  YW_LNX_MODEL_LOADED = 4,
  YW_LNX_MODEL_TAMPERED = 5
} yw_linux_model_state_et;

typedef enum yw_linux_upd_state
{
  YW_LNX_UPD_IDLE = 0,
  YW_LNX_UPD_CHECKING = 1,
  YW_LNX_UPD_AVAILABLE = 2,
  YW_LNX_UPD_DOWNLOADING = 3,
  YW_LNX_UPD_VERIFYING = 4,
  YW_LNX_UPD_READY_TO_APPLY = 5,
  YW_LNX_UPD_DRAINING = 6,
  YW_LNX_UPD_ERROR = 7
} yw_linux_upd_state_et;

/* 统一广播通知回调表（由 yw_shell_ipc_pump_notify 在 call 返回后安全派发） */
typedef struct yw_linux_ipc_cbs
{
  void (*pfOnFdChanged)(dm_io void *pvUser, dm_in int iNewFd);
  void (*pfOnLangChanged)(dm_io void *pvUser, dm_in uint8_t u8Lang, dm_in uint64_t u64Seq,
                          dm_in uint8_t bShowCapsule, dm_in uint64_t u64SessionId);
  void (*pfOnVoiceEvent)(dm_io void *pvUser, dm_in const yw_shell_p1_voice_ev_st *pstEv);
  void (*pfOnModelUpdate)(dm_io void *pvUser, dm_in const yw_shell_p1_model_item_st *pstModel);
  void (*pfOnUpdaterUpdate)(dm_io void *pvUser, dm_in const yw_shell_p1_updater_info_st *pstUpd);
  void (*pfOnConfigChanged)(dm_io void *pvUser, dm_in const yw_shell_p1_snapshot_st *pstSnap);
  void (*pfOnHotwordChanged)(dm_io void *pvUser, dm_in uint32_t u32Ver, dm_in uint32_t u32ManualCnt,
                             dm_in uint32_t u32AutoCnt);
  void (*pfOnDictChanged)(dm_io void *pvUser, dm_in uint8_t u8DictKind, dm_in uint8_t bInMaint,
                          dm_in uint32_t u32VocabApprox);
  void *pvUser;
  void (*pfOnP2State)(dm_io void *pvUser, dm_in const yw_shell_p2_state_ev_st *pstEv);
  void (*pfOnShareEvent)(dm_io void *pvUser, dm_in const yw_shell_share_ev_st *pstEv);
  void (*pfOnShareXfer)(dm_io void *pvUser, dm_in const yw_shell_share_xfer_ev_st *pstEv);
} yw_linux_ipc_cbs_st;

typedef struct yw_linux_ipc yw_linux_ipc_t;

typedef struct yw_linux_ipc_opt
{
  const char *pcEndpoint; /* NULL 时自动解析 XDG_DATA_HOME/yiwei/yiwei.sock */
  uint8_t u8ClientRole;   /* YW_CLIENT_ROLE_IME_SHELL 或 YW_CLIENT_ROLE_TRAY_PANEL */
  yw_linux_ipc_cbs_st stCbs;
} yw_linux_ipc_opt_st;

/* 工具函数 */
uint64_t yw_linux_mono_ms(void);
/* YW_TEST_HOOK */
uint16_t yw_linux_x11_keysym_to_hotkey_code(dm_in uint32_t u32Keysym);

/* 生命周期与事件循环集成 */
yw_linux_ipc_t *yw_linux_ipc_create(dm_in const yw_linux_ipc_opt_st *pstOpt);
void yw_linux_ipc_destroy(dm_io yw_linux_ipc_t *pstCli);
/* YW_TEST_HOOK */
int yw_linux_ipc_fd(dm_in const yw_linux_ipc_t *pstCli);
yw_shell_ipc_state_et yw_linux_ipc_state(dm_in const yw_linux_ipc_t *pstCli);
yw_shell_ipc_t *yw_linux_ipc_raw(dm_io yw_linux_ipc_t *pstCli);
int yw_linux_ipc_pump_notify(dm_io yw_linux_ipc_t *pstCli);

/* YW_TEST_HOOK: 仅供确定性单测：注入单调时间推进以校验 0.5->1->2->4->5s 退避（生产态不调用） */
void yw_linux_ipc_set_fake_clock(dm_io yw_linux_ipc_t *pstCli, dm_in int bEnable,
                                 dm_in uint64_t u64NowMs);

/* IME 域 RPC */
int yw_linux_ipc_sync_snapshot(dm_io yw_linux_ipc_t *pstCli, dm_in uint64_t u64Sid,
                               dm_in uint32_t u32TimeoutMs,
                               dm_out yw_shell_p1_snapshot_st *pstSnap);
int yw_linux_ipc_key_event(dm_io yw_linux_ipc_t *pstCli, dm_in uint64_t u64Sid,
                           dm_in uint32_t u32Keycode, dm_in uint32_t u32Mods, dm_in uint8_t u8Flags,
                           dm_out yw_shell_p1_cand_page_st *pstOut);
int yw_linux_ipc_mod_event(dm_io yw_linux_ipc_t *pstCli, dm_in uint64_t u64Sid,
                           dm_in uint8_t u8ModKey, dm_in uint8_t u8ModAct, dm_in uint64_t u64MonoMs,
                           dm_out yw_shell_p1_mod_resp_st *pstOut);
int yw_linux_ipc_select_cand(dm_io yw_linux_ipc_t *pstCli, dm_in uint64_t u64Sid,
                             dm_in uint8_t u8Idx, dm_in uint32_t u32PageGen,
                             dm_out yw_shell_p1_cand_page_st *pstOut);
int yw_linux_ipc_focus_changed(dm_io yw_linux_ipc_t *pstCli, dm_in uint64_t u64Sid,
                               dm_in uint8_t bGain, dm_in uint8_t bSecure,
                               dm_out uint8_t *pu8LangOut);
int yw_linux_ipc_set_lang(dm_io yw_linux_ipc_t *pstCli, dm_in uint64_t u64Sid, dm_in uint8_t u8Lang,
                          dm_in uint8_t bShowCapsule);

/* Voice 域 RPC */
int yw_linux_ipc_voice_start_ctx(dm_io yw_linux_ipc_t *pstCli, dm_in uint64_t u64Sid,
                                 dm_in uint8_t u8TriggerMode, dm_in uint8_t bSecure,
                                 dm_in const char *const *ppcTerms, dm_in size_t uTermCnt,
                                 dm_out uint64_t *pu64UtterId);
int yw_linux_ipc_voice_stop_ex(dm_io yw_linux_ipc_t *pstCli, dm_in uint64_t u64Sid,
                               dm_in uint64_t u64UtterId, dm_out uint8_t *pu8StateOut);
int yw_linux_ipc_voice_cancel(dm_io yw_linux_ipc_t *pstCli, dm_in uint64_t u64Sid,
                              dm_in uint64_t u64UtterId);

/* Settings / Hotword / Audio 域 RPC */
int yw_linux_ipc_settings_u8(dm_io yw_linux_ipc_t *pstCli, dm_in uint16_t u16SubOp,
                             dm_in uint16_t u16Tag, dm_in uint8_t u8Val);
int yw_linux_ipc_settings_u16(dm_io yw_linux_ipc_t *pstCli, dm_in uint16_t u16SubOp,
                              dm_in uint16_t u16Tag, dm_in uint16_t u16Val);
int yw_linux_ipc_settings_str(dm_io yw_linux_ipc_t *pstCli, dm_in uint16_t u16SubOp,
                              dm_in uint16_t u16Tag, dm_in const char *pcVal);
/* YW_TEST_HOOK */
int yw_linux_ipc_settings_hotkey(dm_io yw_linux_ipc_t *pstCli,
                                 dm_in const yw_shell_hotkey_st *pstHk);
int yw_linux_ipc_audio_list_devs(dm_io yw_linux_ipc_t *pstCli,
                                 dm_out yw_shell_p1_audio_dev_list_st *pstOut);
int yw_linux_ipc_hotword_list(dm_io yw_linux_ipc_t *pstCli,
                              dm_out yw_shell_p1_hotword_list_st *pstOut);
int yw_linux_ipc_hotword_upsert(dm_io yw_linux_ipc_t *pstCli, dm_in const char *pcWord);
int yw_linux_ipc_hotword_delete(dm_io yw_linux_ipc_t *pstCli, dm_in const char *pcWord);

/* P2 文件互传（含 >256 项前置拦截）与远端 ASR 原子配置读写 */
int yw_linux_ipc_share_send_files(dm_io yw_linux_ipc_t *pstCli, dm_in const char *pcPeerId,
                                  dm_in const char *const *ppcPaths, dm_in uint32_t u32PathCnt,
                                  dm_out uint32_t *pu32XferIdOut, dm_out char *pcErrMsg,
                                  dm_in size_t uErrCap);
int yw_linux_ipc_remote_asr_load_file(dm_in const char *pcPath,
                                      dm_out yw_shell_remote_asr_cfg_st *pstCfg);
int yw_linux_ipc_remote_asr_save_file(dm_in const char *pcPath,
                                      dm_in const yw_shell_remote_asr_cfg_st *pstCfg,
                                      dm_out char *pcErrUtf8, dm_in size_t uErrCap);

/* Model / Updater 域 RPC */
int yw_linux_ipc_model_action(dm_io yw_linux_ipc_t *pstCli, dm_in uint16_t u16OpId,
                              dm_in const char *pcModelId, dm_in uint8_t u8MirrorIdx);
int yw_linux_ipc_updater_cmd(dm_io yw_linux_ipc_t *pstCli, dm_in uint16_t u16OpId,
                             dm_out yw_shell_p1_updater_info_st *pstOut);

#ifdef __cplusplus
}
#endif

#endif /* YW_LINUX_IPC_H */
