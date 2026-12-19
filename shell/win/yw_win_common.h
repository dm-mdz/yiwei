/**
 ******************************************************************************
 * @file    yw_win_common.h
 * @brief   Windows 外壳公共纯 C 工具契约：VK 映射、角标优先级、单写者多段仲裁、主题与自启。
 *
 * ADR-W04：全部 P1 DTO 与编解码统一复用 shell/common/yw_shell_p1.h，零重复定义。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_WIN_COMMON_H
#define YW_WIN_COMMON_H

#include "yw_ipc_proto.h"
#include "yw_shell_brand.h"
#include "yw_shell_p1.h"
#include <dm/type.h>
#include <stddef.h>
#if defined(_WIN32)
#include <wchar.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#ifdef __cplusplus
extern "C"
{
#endif

/* ==================== Windows 外壳业务常量（与服务端同源） ==================== */
#define YW_WIN_LANG_ZH 1u
#define YW_WIN_LANG_EN 2u

#define YW_WIN_VOICE_LANG_AUTO 0u
#define YW_WIN_VOICE_LANG_ZH 1u
#define YW_WIN_VOICE_LANG_EN 2u

#define YW_WIN_MOD_SHIFT YW_SHELL_MOD_SHIFT
#define YW_WIN_MOD_CTRL YW_SHELL_MOD_CTRL
#define YW_WIN_MOD_ALT YW_SHELL_MOD_ALT
#define YW_WIN_MOD_META YW_SHELL_MOD_META
#define YW_WIN_MOD_ALL_MASK YW_SHELL_MOD_ALL_MASK

#define YW_WIN_MODK_LSHIFT 1u
#define YW_WIN_MODK_RSHIFT 2u
#define YW_WIN_MODK_CAPSLOCK 3u
#define YW_WIN_MODK_MOUSE_DOWN 4u

#define YW_WIN_MODA_DOWN 1u
#define YW_WIN_MODA_UP 2u
#define YW_WIN_MODA_CANCEL 3u
#define YW_WIN_MODA_TAP 4u

/* Shift 单击中英切换最大按下时长（与守护端 500ms 窗口同源） */
#define YW_WIN_SHIFT_TAP_MAX_MS 500u

/* yiwei_tray.exe 宿主窗口类名（TSF 探测单钩子宿主是否在线，避免 Shift 双切） */
#define YW_WIN_TRAY_HOST_CLASS L"YiweiTrayHostWndClass"

/* X11 规范控制键码（与服务端 yw_cand_pipe.c 精确一致） */
#define YW_WIN_X11_BACKSPACE 0xFF08u
#define YW_WIN_X11_TAB 0xFF09u
#define YW_WIN_X11_RETURN 0xFF0Du
#define YW_WIN_X11_ESCAPE 0xFF1Bu
#define YW_WIN_X11_HOME 0xFF50u
#define YW_WIN_X11_LEFT 0xFF51u
#define YW_WIN_X11_UP 0xFF52u
#define YW_WIN_X11_RIGHT 0xFF53u
#define YW_WIN_X11_DOWN 0xFF54u
#define YW_WIN_X11_PAGE_UP 0xFF55u
#define YW_WIN_X11_PAGE_DOWN 0xFF56u
#define YW_WIN_X11_END 0xFF57u
#define YW_WIN_X11_DELETE 0xFFFFu

typedef enum yw_win_voice_state
{
  YW_WIN_VST_IDLE = 0,
  YW_WIN_VST_REC = 1,
  YW_WIN_VST_ASR = 2
} yw_win_voice_state_et;

typedef enum yw_win_dict_kind
{
  YW_WIN_DICT_COMPACT = 1,
  YW_WIN_DICT_LARGE = 2
} yw_win_dict_kind_et;

typedef enum yw_win_model_state
{
  YW_WIN_MODEL_NONE = 0,
  YW_WIN_MODEL_DOWNLOADING = 1,
  YW_WIN_MODEL_VERIFYING = 2,
  YW_WIN_MODEL_STANDBY = 3,
  YW_WIN_MODEL_LOADED = 4,
  YW_WIN_MODEL_TAMPERED = 5
} yw_win_model_state_et;

typedef enum yw_win_local_asr_kind
{
  YW_WIN_LOCAL_ASR_NONE = 0,
  YW_WIN_LOCAL_ASR_QWEN3 = 1,
  YW_WIN_LOCAL_ASR_SENSEVOICE = 2
} yw_win_local_asr_kind_et;

typedef struct yw_win_local_asr_info
{
  yw_win_local_asr_kind_et eReadyKind;
  yw_win_local_asr_kind_et ePrefKind;
} yw_win_local_asr_info_st;

typedef enum yw_win_upd_state
{
  YW_WIN_UPD_IDLE = 0,
  YW_WIN_UPD_CHECKING = 1,
  YW_WIN_UPD_AVAILABLE = 2,
  YW_WIN_UPD_DOWNLOADING = 3,
  YW_WIN_UPD_VERIFYING = 4,
  YW_WIN_UPD_READY_TO_APPLY = 5,
  YW_WIN_UPD_DRAINING = 6,
  YW_WIN_UPD_ERROR = 7
} yw_win_upd_state_et;

/* 托盘图标角标优先级（红点 #C24A32 > 录音苇金 #F2B705 > 更新蓝点 #2B6EF2 > 无） */
typedef enum yw_win_tray_badge
{
  YW_WIN_BADGE_NONE = 0,
  YW_WIN_BADGE_BLUE = 1,
  YW_WIN_BADGE_UPDATE = 1,
  YW_WIN_BADGE_GOLD = 2,
  YW_WIN_BADGE_VOICE = 2,
  YW_WIN_BADGE_RED = 3,
  YW_WIN_BADGE_ERROR = 3
} yw_win_tray_badge_et;

/* 多段长语音 (u64UtterID, u32SegSeq) 去重与单写者仲裁状态 */
typedef struct yw_win_voice_arb
{
  uint64 u64LastCommitUtterID;
  uint32 u32LastCommitSegSeq;
  uint8 u8LastCommitIdleDone;
} yw_win_voice_arb_st;

/* ==================== 纯 C 工具接口 ==================== */

int yw_win_vk_to_proto_key(dm_in uint32 u32Vk, dm_in uint32 u32Mods, dm_out uint32 *pu32KeyOut);
/* YW_TEST_HOOK */
int yw_win_tsf_should_eat_key(dm_in uint8 u8Lang, dm_in int bCapsLockOn, dm_in int bHasPreedit,
                              dm_in uint32 u32Vk, dm_in uint32 u32Mods,
                              dm_in uint32 u32ProtoKey);
/* YW-046: 非组合中文态数字后小数点放行判定与数字上下文状态机（纯 C 可单测） */
/* YW_TEST_HOOK */
int yw_win_tsf_is_plain_digit_vk(dm_in uint32 u32Vk, dm_in uint32 u32Mods);
int yw_win_tsf_eval_key_eat(dm_io int *pbLastKeyWasDigit, dm_in uint8 u8Lang, dm_in int bCapsLockOn,
                            dm_in int bHasPreedit, dm_in uint32 u32Vk, dm_in uint32 u32Mods,
                            dm_in uint32 u32ProtoKey);
/* YW-039: 判定按键是否为可打断语音的普通输入键（排除修饰快捷键/纯修饰键/Esc/Enter） */
int yw_win_is_voice_interrupt_key(dm_in uint32 u32Vk, dm_in uint32 u32Mods);
/* YW-047: 失焦/切窗提交预编辑原码选词决策（优先服务端原码，离线回退本地预编辑缓存） */
int yw_win_tsf_pick_blur_commit(dm_in const char *pcRpcCommit, dm_in const char *pcCachedPreedit,
                                dm_out char *pcOut, dm_in size_t uCap);
/* YW-047: OnPopContext 归属判定（禁止非焦点上下文误毁当前焦点上下文预编辑） */
typedef enum yw_win_tsf_pop_act
{
  YW_WIN_TSF_POP_IGNORE = 0,
  YW_WIN_TSF_POP_FLUSH_ORPHAN = 1,
  YW_WIN_TSF_POP_FLUSH_AND_BLUR = 2
} yw_win_tsf_pop_act_et;
yw_win_tsf_pop_act_et yw_win_tsf_pop_ctx_decide(dm_in const void *pvPopCtx,
                                                dm_in const void *pvFocusedCtx,
                                                dm_in int bCompOwnedByPop);
uint16 yw_win_vk_to_hotkey_code(dm_in uint32 u32Vk, dm_in int bExtended);
/* YW_TEST_HOOK */
uint32 yw_win_utf8_to_utf16_units(dm_in const char *pcUtf8);

yw_win_tray_badge_et yw_win_tray_badge_compute(dm_in uint8 u8VoiceState, dm_in int bHasTamper,
                                               dm_in uint8 u8UpdState, dm_in int32 i32UpdErr);

/* 通道 A（TSF）单写者与多段去重判定（返回 1 表示允许原生上屏） */
void yw_win_voice_arb_reset(dm_out yw_win_voice_arb_st *pstArb);
int yw_win_voice_arb_should_tsf_commit(dm_io yw_win_voice_arb_st *pstArb,
                                       dm_in const yw_shell_p1_voice_ev_st *pstEv,
                                       dm_in uint64 u64MySessionID, dm_in int bHasFocusedCtx,
                                       dm_in int bSecureField);

/* 通道 B/C（Tray 兜底）单写者与多段去重判定（仅当 u64FocusedSessionID == 0 放行） */
int yw_win_voice_arb_should_tray_fallback(dm_io yw_win_voice_arb_st *pstArb,
                                          dm_in const yw_shell_p1_voice_ev_st *pstEv);

/* Windows 主题实时查询（1=浅色，0=深色） */
int yw_win_is_taskbar_light(void);
int yw_win_is_apps_light(void);

/* Windows 开机自启 HKCU\...\Run\YiweiTray 查询与设置（pcExeUtf8==NULL 时取当前进程 exe） */
int yw_win_autostart_get(void);
int yw_win_autostart_set(dm_in int bEnable, dm_in const char *pcExeUtf8);

/* YW-039: 「按键打断语音」开关 HKCU\Software\Yiwei\VoiceKeyInterrupt (DWORD，默认 0) */
int yw_win_voice_key_interrupt_get(void);
int yw_win_voice_key_interrupt_set(dm_in int bEnable);

/* YW-044: DPI 缩放通用辅助与语音胶囊 5 DIP 拖拽阈值判定（纯 C 可单测） */
#define YW_WIN_VBAR_DRAG_THRESH_DIP 5

typedef struct yw_win_rect_i32
{
  int32 i32Left;
  int32 i32Top;
  int32 i32Right;
  int32 i32Bottom;
} yw_win_rect_i32_st;

int yw_win_scale_dip(dm_in int iDip, dm_in uint32 u32Dpi);
/* YW_TEST_HOOK */
int yw_win_voice_bar_drag_thresh_px(dm_in uint32 u32Dpi);
int yw_win_voice_bar_exceeds_drag(dm_in int iDx, dm_in int iDy, dm_in uint32 u32Dpi);

#if defined(_WIN32)
/* 品牌 24-bit RGB 十六进制转 Win32 COLORREF（复用 shell/common/yw_shell_brand.h） */
#define YW_WIN_COLORREF_HEX(hex)                                                                   \
  RGB(YW_SHELL_HEX_R(hex), YW_SHELL_HEX_G(hex), YW_SHELL_HEX_B(hex))

/* 动态查询窗口/目标显示器 DPI（>=96）与缩放系数（>=1.0f） */
uint32 yw_win_dpi_u32(dm_in HWND hwnd);
float yw_win_dpi_f(dm_in HWND hwnd);
uint32 yw_win_monitor_dpi_u32(dm_in HMONITOR hMon);

/* UTF-8 <-> UTF-16 安全转换（总是写 NUL；返回写入字符/字节数，不含 NUL，失败返回 0） */
int yw_win_utf8_to_wide(dm_in const char *pcUtf8, dm_out wchar_t *pwOut, dm_in size_t uCap);
wchar_t *yw_win_utf8_to_wide_alloc(dm_in const char *pcUtf8);
int yw_win_wide_to_utf8(dm_in const wchar_t *pwWide, dm_out char *pcOut, dm_in size_t uCap);
char *yw_win_wide_to_utf8_alloc(dm_in const wchar_t *pwWide);

/* HKCU 窗口坐标 (X, Y) 注册表读写（REG_DWORD，int32 存储） */
int yw_win_reg_load_xy(dm_in const wchar_t *pwSubKey, dm_in const wchar_t *pwValX,
                       dm_in const wchar_t *pwValY, dm_out POINT *pptOut);
void yw_win_reg_save_xy(dm_in const wchar_t *pwSubKey, dm_in const wchar_t *pwValX,
                        dm_in const wchar_t *pwValY, dm_in POINT pt);
#endif

#ifdef __cplusplus
}
#endif

#endif /* YW_WIN_COMMON_H */
