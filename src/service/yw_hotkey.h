/**
 ******************************************************************************
 * @file    yw_hotkey.h
 * @brief   语音自定义热键结构、合法性校验与精确 12B 大端编解码契约（D-15，无状态线程安全）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_HOTKEY_H
#define YW_HOTKEY_H

#include <dm/type.h>
#include "../proto/yw_err.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* ==================== 规范修饰键掩码与键码常量（跨三端一致） ==================== */
#define YW_MOD_SHIFT (1u << 0u)
#define YW_MOD_CTRL (1u << 1u)
#define YW_MOD_ALT (1u << 2u)
#define YW_MOD_META (1u << 3u)
#define YW_MOD_ALL_MASK (YW_MOD_SHIFT | YW_MOD_CTRL | YW_MOD_ALT | YW_MOD_META)

/* 常用控制键与规范虚拟键码 */
#define YW_KEY_BACKSPACE 0x0008u
#define YW_KEY_TAB 0x0009u
#define YW_KEY_ENTER 0x000Du
#define YW_KEY_SPACE 0x0020u

#define YW_KEY_LSHIFT 0xE001u
#define YW_KEY_RSHIFT 0xE002u
#define YW_KEY_CAPSLOCK 0xE003u
#define YW_KEY_LALT 0xE004u /* macOS Left Option / Win-Linux Left Alt */
#define YW_KEY_RALT 0xE005u /* macOS Right Option / Win-Linux Right Alt (默认语音热键) */
#define YW_KEY_LCTRL 0xE006u
#define YW_KEY_RCTRL 0xE007u
#define YW_KEY_LMETA 0xE008u /* macOS Left Cmd / Win Left Meta */
#define YW_KEY_RMETA 0xE009u /* macOS Right Cmd / Win Right Meta */
#define YW_KEY_FN 0xE00Au    /* macOS Fn / Globe */
#define YW_KEY_F1 0xE101u
#define YW_KEY_F2 0xE102u
#define YW_KEY_F3 0xE103u
#define YW_KEY_F4 0xE104u
#define YW_KEY_F5 0xE105u
#define YW_KEY_F6 0xE106u
#define YW_KEY_F7 0xE107u
#define YW_KEY_F8 0xE108u
#define YW_KEY_F9 0xE109u
#define YW_KEY_F10 0xE10Au
#define YW_KEY_F11 0xE10Bu
#define YW_KEY_F12 0xE10Cu
#define YW_KEY_F13 0xE10Du
#define YW_KEY_F14 0xE10Eu
#define YW_KEY_F15 0xE10Fu
#define YW_KEY_F16 0xE110u
#define YW_KEY_F17 0xE111u
#define YW_KEY_F18 0xE112u
#define YW_KEY_F19 0xE113u
#define YW_KEY_F20 0xE114u
#define YW_KEY_F21 0xE115u
#define YW_KEY_F22 0xE116u
#define YW_KEY_F23 0xE117u
#define YW_KEY_F24 0xE118u

/* 热键时长门槛上下限（毫秒） */
#define YW_HK_HOLD_MIN_LOW 150u
#define YW_HK_HOLD_MIN_HIGH 600u
#define YW_HK_HOLD_DEFAULT 250u
#define YW_HK_DTAP_MIN_LOW 200u
#define YW_HK_DTAP_MIN_HIGH 600u
#define YW_HK_DTAP_DEFAULT 350u
#define YW_HK_BLOB_SIZE 12u

/* 语音自定义热键种类 */
typedef enum yw_hotkey_kind
{
  YW_HK_SINGLE_MOD = 1, /* 单修饰键（Opt/Alt/Ctrl/Cmd/Fn，硬拒 Shift/CapsLock） */
  YW_HK_FKEY = 2,       /* 功能键 F1..F24 */
  YW_HK_COMBO = 3       /* 修饰键 + 非修饰主键组合开关 */
} yw_hotkey_kind_et;

/* 固定 12B 语音自定义热键结构（大端序列化至 YW_T_HOTKEY_BLOB） */
typedef struct yw_hotkey
{
  uint8 u8Kind;           /* yw_hotkey_kind_et */
  uint8 u8AllowDoubleTap; /* 1=允许双击免提锁定（默认 1），仅允许 0 或 1 */
  uint16 u16HoldMinMs;    /* 按住防误触下限（默认 250ms，范围 150..600） */
  uint16 u16DoubleTapMs;  /* 双击最大间隔（默认 350ms，范围 200..600） */
  uint16 u16Keycode;      /* 规范键码（修饰键枚举 / F1..F24 / 主键） */
  uint32 u32ModMask;      /* 仅 YW_HK_COMBO 有效，必须非 0 */
} yw_hotkey_st;

#ifdef __cplusplus
static_assert(sizeof(yw_hotkey_st) == YW_HK_BLOB_SIZE, "yw_hotkey_st must be exactly 12 bytes");
#else
_Static_assert(sizeof(yw_hotkey_st) == YW_HK_BLOB_SIZE, "yw_hotkey_st must be exactly 12 bytes");
#endif

/* 填充默认语音热键（右 Option / 右 Alt，按住 >=250ms + 双击 <350ms 免提锁定） */
void yw_hotkey_init_default(dm_out yw_hotkey_st *pstOut);

/* 校验热键合法性（硬拒单 Shift / 单 CapsLock / 单可打印键 / 空组合 / 越界时长） */
int yw_hotkey_validate(dm_in const yw_hotkey_st *pstHk);

/* 校验并序列化 yw_hotkey_st 为 12 字节大端字节串 */
int yw_hotkey_encode(dm_in const yw_hotkey_st *pstHk, dm_out uint8 au8Out[YW_HK_BLOB_SIZE]);

/* 从 12 字节大端字节串反序列化并校验 yw_hotkey_st */
int yw_hotkey_decode(dm_in const uint8 au8In[YW_HK_BLOB_SIZE], dm_out yw_hotkey_st *pstOut);

#ifdef __cplusplus
}
#endif

#endif /* YW_HOTKEY_H */
