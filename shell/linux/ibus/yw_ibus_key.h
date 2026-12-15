/**
 ******************************************************************************
 * @file    yw_ibus_key.h
 * @brief   IBus 纯 C11 按键/修饰键/Shift 三段/CapsLock/小数点/密码框与语音分段去重状态机
 *          （0 IBus 头文件依赖，供单元测试与 ibus-engine-yiwei 共用）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_IBUS_KEY_H
#define YW_IBUS_KEY_H

#include <dm/type.h>
#include <stddef.h>
#include <stdint.h>
#include "yw_linux_ipc.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* ==================== 与 IBusModifierType 逐位一致的掩码常量 ==================== */
#define YW_IBUS_SHIFT_MASK (1u << 0u)
#define YW_IBUS_LOCK_MASK (1u << 1u)
#define YW_IBUS_CONTROL_MASK (1u << 2u)
#define YW_IBUS_MOD1_MASK (1u << 3u)
#define YW_IBUS_SUPER_MASK (1u << 26u)
#define YW_IBUS_RELEASE_MASK (1u << 30u)

/* ==================== 与 X11 / IBus Keysym 一致的常用键码常量 ==================== */
#define YW_IBUS_KEY_BACKSPACE 0xFF08u
#define YW_IBUS_KEY_TAB 0xFF09u
#define YW_IBUS_KEY_RETURN 0xFF0Du
#define YW_IBUS_KEY_SCROLL_LOCK 0xFF14u
#define YW_IBUS_KEY_ESCAPE 0xFF1Bu
#define YW_IBUS_KEY_HOME 0xFF50u
#define YW_IBUS_KEY_LEFT 0xFF51u
#define YW_IBUS_KEY_UP 0xFF52u
#define YW_IBUS_KEY_RIGHT 0xFF53u
#define YW_IBUS_KEY_DOWN 0xFF54u
#define YW_IBUS_KEY_PAGE_UP 0xFF55u
#define YW_IBUS_KEY_PAGE_DOWN 0xFF56u
#define YW_IBUS_KEY_END 0xFF57u
#define YW_IBUS_KEY_NUM_LOCK 0xFF7Fu
#define YW_IBUS_KEY_KP_DECIMAL 0xFFAEu
#define YW_IBUS_KEY_KP_0 0xFFB0u
#define YW_IBUS_KEY_KP_9 0xFFB9u
#define YW_IBUS_KEY_SHIFT_L 0xFFE1u
#define YW_IBUS_KEY_SHIFT_R 0xFFE2u
#define YW_IBUS_KEY_CONTROL_L 0xFFE3u
#define YW_IBUS_KEY_CONTROL_R 0xFFE4u
#define YW_IBUS_KEY_CAPS_LOCK 0xFFE5u
#define YW_IBUS_KEY_SHIFT_LOCK 0xFFE6u
#define YW_IBUS_KEY_META_L 0xFFE7u
#define YW_IBUS_KEY_META_R 0xFFE8u
#define YW_IBUS_KEY_ALT_L 0xFFE9u
#define YW_IBUS_KEY_ALT_R 0xFFEAu
#define YW_IBUS_KEY_SUPER_L 0xFFEBu
#define YW_IBUS_KEY_SUPER_R 0xFFECu
#define YW_IBUS_KEY_HYPER_L 0xFFEDu
#define YW_IBUS_KEY_HYPER_R 0xFFEEu
#define YW_IBUS_KEY_DELETE 0xFFFFu
#define YW_IBUS_KEY_ISO_LEVEL3_SHIFT 0xFE03u
#define YW_IBUS_KEY_ISO_LEFT_TAB 0xFE20u
#define YW_IBUS_KEY_SPACE 0x0020u

typedef enum yw_ibus_key_route
{
  YW_IBUS_ROUTE_PASS = 0,          /* 不拦截，原样放行给宿主应用 */
  YW_IBUS_ROUTE_KEY_RPC = 1,       /* 发 YW_OP_IME_KEY_EVENT */
  YW_IBUS_ROUTE_MOD_RPC = 2,       /* 发 YW_OP_IME_MOD_EVENT（Shift DOWN/UP/CANCEL / CapsLock DOWN） */
  YW_IBUS_ROUTE_CANCEL_AND_KEY = 3 /* Shift 按下被其他键打断：先发 MOD_EVENT(CANCEL) 再走 KEY_RPC */
} yw_ibus_key_route_et;

typedef struct yw_ibus_key_ctx
{
  uint8_t u8Lang;
  uint8_t bSecureField;
  uint8_t bComposing;
  uint8_t u8ShiftDownSide;
  uint8_t bShiftDirty;
  uint8_t bLastKeyWasDigit;
  uint8_t bVoiceActive;
} yw_ibus_key_ctx_st;

typedef struct yw_ibus_voice_dedup
{
  uint64_t u64LastUtterID;
  uint32_t u32LastSegSeq;
  uint8_t u8IdleDone;
  uint8_t au8Pad[3];
} yw_ibus_voice_dedup_st;

/* 初始化与状态复位 */
void yw_ibus_key_ctx_init(dm_out yw_ibus_key_ctx_st *pstCtx);
void yw_ibus_key_ctx_reset_transient(dm_io yw_ibus_key_ctx_st *pstCtx);
void yw_ibus_key_ctx_on_voice_commit(dm_io yw_ibus_key_ctx_st *pstCtx);

/* YW_TEST_HOOK: IBusModifierType -> YW_SHELL_MOD_* 精确逐位映射 */
uint32_t yw_ibus_map_mods(dm_in uint32_t u32IbusState);

/* 按键与修饰键纯 C 路由裁决（严格对齐 src/service/yw_ime_state.c 契约） */
yw_ibus_key_route_et yw_ibus_key_decide(dm_io yw_ibus_key_ctx_st *pstCtx, dm_in uint32_t u32Keyval,
                                        dm_in uint32_t u32IbusState, dm_out uint32_t *pu32ProtoKey,
                                        dm_out uint32_t *pu32ProtoMods, dm_out uint8_t *pu8ModKey,
                                        dm_out uint8_t *pu8ModAct);

/* 聚焦语音 (u64UtterID, u32SegSeq) 分段去重与句中去末尾句号格式化 */
void yw_ibus_voice_dedup_reset(dm_out yw_ibus_voice_dedup_st *pstDedup);
int yw_ibus_voice_should_commit(dm_io yw_ibus_voice_dedup_st *pstDedup,
                                dm_in const yw_shell_p1_voice_ev_st *pstEv,
                                dm_in uint64_t u64MySessionID, dm_in int bFocused,
                                dm_in int bSecureField);
size_t yw_ibus_format_voice_commit(dm_in const char *pcFinalText, dm_in uint32_t u32CharAfterCursor,
                                   dm_out char *pcOut, dm_in size_t uCap);

#ifdef __cplusplus
}
#endif

#endif /* YW_IBUS_KEY_H */
