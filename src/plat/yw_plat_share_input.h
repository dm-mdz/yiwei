/**
 ******************************************************************************
 * @file    yw_plat_share_input.h
 * @brief   跨平台键鼠权限探测、多屏几何、低层事件钩子与合成注入抽象（0 OS/AppKit 头泄露）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_PLAT_SHARE_INPUT_H
#define YW_PLAT_SHARE_INPUT_H
#include <stddef.h>
#include <dm/type.h>
#ifdef __cplusplus
extern "C"
{
#endif
#ifndef YW_MEM_TAG_SHARE
#define YW_MEM_TAG_SHARE 446
#endif
#define YW_SHARE_DISPLAY_MAX 8u
#define YW_SHARE_OS_MAC 1u
#define YW_SHARE_OS_WIN 2u
#define YW_SHARE_OS_LINUX 3u
#define YW_SHARE_MOD_CTRL 1u
#define YW_SHARE_MOD_SHIFT 2u
#define YW_SHARE_MOD_ALT 4u
#define YW_SHARE_MOD_META 8u
#define YW_SHARE_MOD_CAPS 0x100u
#define YW_SHARE_KEY_UNKNOWN 0xFFFFFFFFu
#define YW_SHARE_BTN_LEFT 0u
#define YW_SHARE_BTN_RIGHT 1u
#define YW_SHARE_BTN_MIDDLE 2u
#define YW_SHARE_BTN_X1 3u
#define YW_SHARE_BTN_X2 4u
#define YW_SHARE_BTN_MAX 5u
#define YW_SHARE_WHEEL_UNIT 120
#define YW_SHARE_WHEEL_MAC_PX_PER_NOTCH 30
#define YW_SHARE_WHEEL_WIN_MAX 32760
typedef enum yw_share_in_kind
{
  YW_SHARE_IN_MOVE = 1,
  YW_SHARE_IN_BTN = 2,
  YW_SHARE_IN_WHEEL = 3,
  YW_SHARE_IN_KEY = 4,
  YW_SHARE_IN_MODS = 5
} yw_share_in_kind_et;
typedef struct yw_share_rect
{
  int32 i32X;
  int32 i32Y;
  int32 i32W;
  int32 i32H;
} yw_share_rect_st;
typedef struct yw_share_in_ev
{
  uint8 u8Kind;
  uint8 u8Up;
  uint16 u16Btn;
  int32 i32X;
  int32 i32Y;
  int32 i32Dx;
  int32 i32Dy;
  uint32 u32Key;
  uint32 u32Mods;
  uint64 u64MonoMs;
} yw_share_in_ev_st;
typedef bool_t (*yw_share_in_cb)(dm_in const yw_share_in_ev_st *pstEv, dm_io void *pvUser);
typedef struct yw_share_input yw_share_input_t;
uint8 yw_plat_share_os_id(void);
bool_t yw_plat_share_input_trusted(void);
bool_t yw_plat_share_input_secure_input(void);
int yw_plat_share_input_displays(dm_out yw_share_rect_st *pstOut, dm_in uint32 u32Max,
                                 dm_out uint32 *pu32Cnt);
int yw_plat_share_input_start(dm_in yw_share_in_cb pfCb, dm_io void *pvUser,
                              dm_out yw_share_input_t **ppstOut);
void yw_plat_share_input_stop(dm_io yw_share_input_t *pstIn);
int yw_plat_share_input_inject(dm_in const yw_share_in_ev_st *pstEv);
void yw_plat_share_input_release_mods(void);
uint32 yw_plat_share_order_release_keys(dm_in const uint32 *pu32In, dm_in uint32 u32Cnt,
                                        dm_out uint32 *pu32Out, dm_in uint32 u32Cap);
int yw_plat_share_input_warp(dm_in int32 i32X, dm_in int32 i32Y);
void yw_plat_share_input_set_cursor_hidden(dm_in bool_t bHidden);
/* YW_TEST_HOOK */
bool_t yw_plat_share_input_cursor_hidden(void);
/* YW_TEST_HOOK */
int32 yw_plat_share_win_abs_coord(dm_in int32 i32Pos, dm_in int32 i32Origin, dm_in int32 i32Size);
void yw_plat_share_wheel_from_mac(dm_in bool_t bContinuous, dm_in int32 i32LineY,
                                  dm_in int32 i32LineX, dm_in int32 i32PtY, dm_in int32 i32PtX,
                                  dm_out int32 *pi32OutX, dm_out int32 *pi32OutY);
void yw_plat_share_wheel_to_mac_px(dm_in int32 i32WireX, dm_in int32 i32WireY,
                                   dm_out int32 *pi32MacY, dm_out int32 *pi32MacX);
int32 yw_plat_share_wheel_clamp_win(dm_in int32 i32Delta120);
/* YW_TEST_HOOK */
bool_t yw_plat_share_key_is_extended(dm_in uint32 u32Vk);
/* YW_TEST_HOOK */
uint16 yw_plat_share_key_scan_code(dm_in uint32 u32Vk);
/* YW_TEST_HOOK */
void yw_plat_share_caps_step(dm_io bool_t *pbRemoteCaps, dm_io bool_t *pbCapsKeyDown,
                             dm_in bool_t bSwallowing, dm_in bool_t bOsCapsOn,
                             dm_in uint32 u32Vk, dm_in bool_t bUp);
/* YW_TEST_HOOK */
uint16 yw_plat_share_caps_letter_char(dm_in uint32 u32Vk, dm_in uint32 u32Mods);
#if defined(__APPLE__)
/* YW_TEST_HOOK */
uint8 yw_plat_share_mac_flags_is_up(dm_in uint32 u32MacCode, dm_in uint64 u64CgFlags);
/* YW_TEST_HOOK */
uint64 yw_plat_share_mac_inj_step_flags(dm_io uint8 *pu8ModMask, dm_io bool_t *pbCapsOn,
                                        dm_in const yw_share_in_ev_st *pstEv);
/* YW_TEST_HOOK */
uint8 yw_plat_share_mac_inj_mod_mask(void);
#endif
#ifdef __cplusplus
}
#endif
#endif /* YW_PLAT_SHARE_INPUT_H */
