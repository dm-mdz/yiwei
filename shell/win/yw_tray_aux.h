/**
 ******************************************************************************
 * @file    yw_tray_aux.h
 * @brief   托盘辅助模块：组合热键按松录制状态机、本地模型/大词库探测、关于一苇窗与完整托盘右键菜单。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_TRAY_AUX_H
#define YW_TRAY_AUX_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "yw_shell_voice_draft.h"
#include "yw_tray_about.h"
#include "yw_win_common.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* ==================== 托盘右键菜单命令 ID ==================== */
#define YW_TRAY_IDM_OPEN_PANEL 2001u
#define YW_TRAY_IDM_TOGGLE_LANG 2002u
#define YW_TRAY_IDM_CHECK_UPD 2003u
#define YW_TRAY_IDM_OPEN_TOOLS 2004u
#define YW_TRAY_IDM_CAP_SHOT 2005u
#define YW_TRAY_IDM_TOGGLE_VOICE 2006u
#define YW_TRAY_IDM_TOGGLE_FLOAT 2007u
#define YW_TRAY_IDM_OPEN_HOTWORDS 2008u
#define YW_TRAY_IDM_ABOUT 2009u
#define YW_TRAY_IDM_COPY_LAST_DRAFT 2010u
#define YW_TRAY_IDM_CLEAR_DRAFTS 2011u
#define YW_TRAY_IDM_DRAFT_BASE 2020u
#define YW_TRAY_IDM_QUIT 2099u

/* ==================== SET-01 组合语音热键按松录制状态机 ==================== */
typedef enum yw_hk_rec_res
{
  YW_HK_REC_NONE = 0,
  YW_HK_REC_HINT = 1,
  YW_HK_REC_COMMIT = 2,
  YW_HK_REC_CANCEL = 3
} yw_hk_rec_res_et;

typedef struct yw_hk_rec_fsm
{
  int bActive;
  uint16 u16PendingSingleMod;
  uint16 u16PendingForbiddenMod;
  int bPendingDirty;
  uint32 u32HeldMods;
  wchar_t awHint[96];
} yw_hk_rec_fsm_st;

void yw_hk_rec_init(dm_out yw_hk_rec_fsm_st *pstRec);
void yw_hk_rec_begin(dm_io yw_hk_rec_fsm_st *pstRec);
void yw_hk_rec_stop(dm_io yw_hk_rec_fsm_st *pstRec);

/* 喂入按键按下/松开事件：
 * - 单修饰键按下先挂起并给出实时引导，松开且无主键插入才提交 YW_SHELL_HK_SINGLE_MOD；
 * - 修饰键按住期间按主键立即提交 YW_SHELL_HK_COMBO；
 * - 单独按 F1..F24 立即提交 YW_SHELL_HK_FKEY；
 * - 单独按 Esc 取消录制。 */
yw_hk_rec_res_et yw_hk_rec_feed_key(dm_io yw_hk_rec_fsm_st *pstRec, dm_in uint32 u32Vk,
                                    dm_in int bExtended, dm_in int bIsUp, dm_in int bIsRepeat,
                                    dm_in uint32 u32LiveMods, dm_out yw_shell_hotkey_st *pstOut);

/* 统一热键展示格式化（支持单修饰键 / 功能键 / Ctrl+Alt+Shift+Win+主键） */
void yw_tray_format_hotkey(dm_in const yw_shell_hotkey_st *pstHk, dm_out wchar_t *pwOut,
                           dm_in size_t uCap);

/* ==================== SET-02 / IME-01 本地离线资源探测 ==================== */

/* 解析 config.json 中的 asr_model（auto / qwen3* / sensevoice*）并按优先级探测本地就绪模型 */
yw_win_local_asr_kind_et yw_tray_parse_asr_model_pref(dm_in const char *pcPref);
/* YW_TEST_HOOK */
int yw_tray_read_cfg_asr_model_file(dm_in const wchar_t *pwCfgPath, dm_out char *pcOut,
                                    dm_in size_t uCap);
/* YW_TEST_HOOK */
int yw_tray_probe_local_asr_in_dir(dm_in const wchar_t *pwModelRoot, dm_in const char *pcPrefModel,
                                   dm_out yw_win_local_asr_info_st *pstOut);
int yw_tray_probe_local_asr(dm_in const char *pcSnapModelDir,
                            dm_out yw_win_local_asr_info_st *pstOut);

/* YW-038: 本地语音模型删除目标判定、协议模型 ID 映射与白名单安全目录清理 */
const char *yw_tray_local_asr_model_id(dm_in yw_win_local_asr_kind_et eKind);
yw_win_local_asr_kind_et
yw_tray_resolve_delete_model_kind(dm_in const yw_win_local_asr_info_st *pstLocalAsr,
                                  dm_in int bQwenReady, dm_in uint8 u8QwenModelState);
/* YW_TEST_HOOK */
int yw_tray_delete_local_asr_in_dir(dm_in const wchar_t *pwModelRoot,
                                    dm_in yw_win_local_asr_kind_et eKind);
int yw_tray_delete_local_asr(dm_in const char *pcSnapModelDir,
                             dm_in yw_win_local_asr_kind_et eKind);

/* 探测本地大词库文件是否存在（yiwei_ext.dict.yaml 或 >5MB yiwei.dict.yaml） */
int yw_tray_probe_large_dict_ready(void);

/* ==================== 共享 DPI / DWM / GDI 绘图与托盘宿主辅助 ==================== */
int yw_tray_aux_scale(dm_in HWND hwnd, dm_in int iPx);
int yw_tray_aux_apply_dwm_round(dm_in HWND hwnd);
void yw_tray_aux_apply_dwm_chrome(dm_in HWND hwnd, dm_in int bDark);
HFONT yw_tray_aux_font(dm_in HWND hwnd, dm_in int iPx, dm_in int iWeight);
void yw_tray_aux_draw_switch_rect(dm_in HDC hdc, dm_in const RECT *prc, dm_in COLORREF crTrackOff,
                                  dm_in int bOn);
void yw_tray_aux_draw_switch(dm_in HDC hdc, dm_in HWND hwnd, dm_in COLORREF crTrackOff,
                             dm_in int iRight, dm_in int iCy, dm_in int bOn,
                             dm_out RECT *prcOut);
void yw_tray_aux_draw_sep(dm_in HDC hdc, dm_in COLORREF crLine, dm_in int iX1, dm_in int iX2,
                          dm_in int iY);
void yw_tray_aux_draw_btn(dm_in HDC hdc, dm_in HWND hwnd, dm_in RECT rc, dm_in const wchar_t *pwTxt,
                          dm_in COLORREF crBg, dm_in COLORREF crFg, dm_in COLORREF crBd,
                          dm_in HFONT hFont);

int yw_tray_aux_has_tamper(dm_in const yw_shell_p1_snapshot_st *pstSnap);
int yw_tray_aux_parse_cap_hotkey(dm_in const char *pcStr, dm_out UINT *puMods, dm_out UINT *puVk);
void yw_tray_aux_wts_notify(dm_in HWND hwnd, dm_in int bReg);
void yw_tray_aux_enable_dpi_aware(void);

typedef void (*yw_tray_query_mics_fn)(dm_io void *pvUser,
                                      dm_out yw_shell_p1_audio_dev_list_st *pstOut);
typedef void (*yw_tray_select_mic_fn)(dm_io void *pvUser, dm_in const char *pcDevName);
void yw_tray_aux_pick_mic_menu(dm_in HWND hwndOwner, dm_in const char *pcCurMic,
                               dm_in yw_tray_query_mics_fn pfQueryMics,
                               dm_in yw_tray_select_mic_fn pfSelectMic, dm_io void *pvUser);

/* ==================== 托盘断线自动重拉 yiwei_d 节流状态机（纯 C 可单测） ==================== */
#define YW_TRAY_DAEMON_RELAUNCH_COOLDOWN_TICKS 3u /* 3 ticks * 3s = 9s 冷却 */

typedef struct yw_tray_relaunch_fsm
{
  uint32 u32FailTicks;   /* 冷却相位计数（0=可立即拉起，1..N-1=冷却期内） */
  uint32 u32LaunchCount; /* 本轮断线累计触发重拉次数 */
} yw_tray_relaunch_fsm_st;

void yw_tray_relaunch_fsm_reset(dm_out yw_tray_relaunch_fsm_st *pstFsm);
/* 管道断线且重连失败时步进 1 tick：首次立即返回 1 允许拉起，冷却期内返回 0，满 9s 再返回 1 */
int yw_tray_relaunch_fsm_on_fail_tick(dm_io yw_tray_relaunch_fsm_st *pstFsm);

/* ==================== SET-06 完整托盘右键菜单 ==================== */
void yw_tray_show_context_menu(dm_in HWND hwndHost, dm_in const yw_shell_p1_snapshot_st *pstSnap,
                               dm_in const yw_shell_voice_draft_ring_st *pstDrafts,
                               dm_in int bHasTamper);

#ifdef __cplusplus
}
#endif

#endif /* YW_TRAY_AUX_H */
