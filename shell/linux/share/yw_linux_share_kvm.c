/**
 ******************************************************************************
 * @file    yw_linux_share_kvm.c
 * @brief   Linux 跨机键鼠共享桥接实现（Mutter/Portal RemoteDesktop 注入 + evdev 捕获 + 键码表）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "yw_linux_share_kvm.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <glib.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define YW__KVM_BITS_PER_BYTE 8u
#define YW__KVM_TEST_BIT(arr, bit)                                                                 \
  (((arr)[(size_t)(bit) / YW__KVM_BITS_PER_BYTE] &                                                 \
    (uint8)(1u << ((size_t)(bit) % YW__KVM_BITS_PER_BYTE))) != 0u)

#define YW__KVM_GUIDANCE_CMD "sudo usermod -aG input $USER"
#define YW__KVM_DBUS_TIMEOUT_MS 500
#define YW__KVM_PORTAL_DEV_KBD_PTR 3u /* 1=KEYBOARD | 2=POINTER */

/* ==================== 四端统一键码映射表（evdev <-> Win VK <-> USB HID <-> macOS kVK） ==================== */

typedef struct yw__kvm_key_entry
{
  uint16 u16Evdev;
  uint16 u16WinVk;
  uint16 u16Hid;
  uint16 u16MacVk;
  uint32 u32Keysym;
} yw__kvm_key_entry_st;

static const yw__kvm_key_entry_st g_astKvmKeyMap[] = {
    /* 字母区 A-Z */
    {KEY_A, 0x41u, 0x04u, 0x00u, 0x0061u}, {KEY_B, 0x42u, 0x05u, 0x0Bu, 0x0062u},
    {KEY_C, 0x43u, 0x06u, 0x08u, 0x0063u}, {KEY_D, 0x44u, 0x07u, 0x02u, 0x0064u},
    {KEY_E, 0x45u, 0x08u, 0x0Eu, 0x0065u}, {KEY_F, 0x46u, 0x09u, 0x03u, 0x0066u},
    {KEY_G, 0x47u, 0x0Au, 0x05u, 0x0067u}, {KEY_H, 0x48u, 0x0Bu, 0x04u, 0x0068u},
    {KEY_I, 0x49u, 0x0Cu, 0x22u, 0x0069u}, {KEY_J, 0x4Au, 0x0Du, 0x26u, 0x006Au},
    {KEY_K, 0x4Bu, 0x0Eu, 0x28u, 0x006Bu}, {KEY_L, 0x4Cu, 0x0Fu, 0x25u, 0x006Cu},
    {KEY_M, 0x4Du, 0x10u, 0x2Eu, 0x006Du}, {KEY_N, 0x4Eu, 0x11u, 0x2Du, 0x006Eu},
    {KEY_O, 0x4Fu, 0x12u, 0x1Fu, 0x006Fu}, {KEY_P, 0x50u, 0x13u, 0x23u, 0x0070u},
    {KEY_Q, 0x51u, 0x14u, 0x0Cu, 0x0071u}, {KEY_R, 0x52u, 0x15u, 0x0Fu, 0x0072u},
    {KEY_S, 0x53u, 0x16u, 0x01u, 0x0073u}, {KEY_T, 0x54u, 0x17u, 0x11u, 0x0074u},
    {KEY_U, 0x55u, 0x18u, 0x20u, 0x0075u}, {KEY_V, 0x56u, 0x19u, 0x09u, 0x0076u},
    {KEY_W, 0x57u, 0x1Au, 0x0Du, 0x0077u}, {KEY_X, 0x58u, 0x1Bu, 0x07u, 0x0078u},
    {KEY_Y, 0x59u, 0x1Cu, 0x10u, 0x0079u}, {KEY_Z, 0x5Au, 0x1Du, 0x06u, 0x007Au},
    /* 主数字区 1-9, 0 */
    {KEY_1, 0x31u, 0x1Eu, 0x12u, 0x0031u}, {KEY_2, 0x32u, 0x1Fu, 0x13u, 0x0032u},
    {KEY_3, 0x33u, 0x20u, 0x14u, 0x0033u}, {KEY_4, 0x34u, 0x21u, 0x15u, 0x0034u},
    {KEY_5, 0x35u, 0x22u, 0x17u, 0x0035u}, {KEY_6, 0x36u, 0x23u, 0x16u, 0x0036u},
    {KEY_7, 0x37u, 0x24u, 0x1Au, 0x0037u}, {KEY_8, 0x38u, 0x25u, 0x1Cu, 0x0038u},
    {KEY_9, 0x39u, 0x26u, 0x19u, 0x0039u}, {KEY_0, 0x30u, 0x27u, 0x1Du, 0x0030u},
    /* 常用控制与标点 */
    {KEY_ENTER, 0x0Du, 0x28u, 0x24u, 0xFF0Du}, {KEY_ESC, 0x1Bu, 0x29u, 0x35u, 0xFF1Bu},
    {KEY_BACKSPACE, 0x08u, 0x2Au, 0x33u, 0xFF08u}, {KEY_TAB, 0x09u, 0x2Bu, 0x30u, 0xFF09u},
    {KEY_SPACE, 0x20u, 0x2Cu, 0x31u, 0x0020u}, {KEY_MINUS, 0xBDu, 0x2Du, 0x1Bu, 0x002Du},
    {KEY_EQUAL, 0xBBu, 0x2Eu, 0x18u, 0x003Du}, {KEY_LEFTBRACE, 0xDBu, 0x2Fu, 0x21u, 0x005Bu},
    {KEY_RIGHTBRACE, 0xDDu, 0x30u, 0x1Eu, 0x005Du}, {KEY_BACKSLASH, 0xDCu, 0x31u, 0x2Au, 0x005Cu},
    {KEY_SEMICOLON, 0xBAu, 0x33u, 0x29u, 0x003Bu}, {KEY_APOSTROPHE, 0xDEu, 0x34u, 0x27u, 0x0027u},
    {KEY_GRAVE, 0xC0u, 0x35u, 0x32u, 0x0060u}, {KEY_COMMA, 0xBCu, 0x36u, 0x2Bu, 0x002Cu},
    {KEY_DOT, 0xBEu, 0x37u, 0x2Fu, 0x002Eu}, {KEY_SLASH, 0xBFu, 0x38u, 0x2Cu, 0x002Fu},
    {KEY_CAPSLOCK, 0x14u, 0x39u, 0x39u, 0xFFE5u},
    /* 功能键 F1-F12 */
    {KEY_F1, 0x70u, 0x3Au, 0x7Au, 0xFFBEu}, {KEY_F2, 0x71u, 0x3Bu, 0x78u, 0xFFBFu},
    {KEY_F3, 0x72u, 0x3Cu, 0x63u, 0xFFC0u}, {KEY_F4, 0x73u, 0x3Du, 0x76u, 0xFFC1u},
    {KEY_F5, 0x74u, 0x3Eu, 0x60u, 0xFFC2u}, {KEY_F6, 0x75u, 0x3Fu, 0x61u, 0xFFC3u},
    {KEY_F7, 0x76u, 0x40u, 0x62u, 0xFFC4u}, {KEY_F8, 0x77u, 0x41u, 0x64u, 0xFFC5u},
    {KEY_F9, 0x78u, 0x42u, 0x65u, 0xFFC6u}, {KEY_F10, 0x79u, 0x43u, 0x6Du, 0xFFC7u},
    {KEY_F11, 0x7Au, 0x44u, 0x67u, 0xFFC8u}, {KEY_F12, 0x7Bu, 0x45u, 0x6Fu, 0xFFC9u},
    /* 导航与编辑键 */
    {KEY_SYSRQ, 0x2Cu, 0x46u, YW_LINUX_KVM_MAC_NONE, 0xFF61u},
    {KEY_SCROLLLOCK, 0x91u, 0x47u, YW_LINUX_KVM_MAC_NONE, 0xFF14u},
    {KEY_PAUSE, 0x13u, 0x48u, YW_LINUX_KVM_MAC_NONE, 0xFF13u},
    {KEY_INSERT, 0x2Du, 0x49u, 0x72u, 0xFF63u}, {KEY_HOME, 0x24u, 0x4Au, 0x73u, 0xFF50u},
    {KEY_PAGEUP, 0x21u, 0x4Bu, 0x74u, 0xFF55u}, {KEY_DELETE, 0x2Eu, 0x4Cu, 0x75u, 0xFFFFu},
    {KEY_END, 0x23u, 0x4Du, 0x77u, 0xFF57u}, {KEY_PAGEDOWN, 0x22u, 0x4Eu, 0x79u, 0xFF56u},
    {KEY_RIGHT, 0x27u, 0x4Fu, 0x7Cu, 0xFF53u}, {KEY_LEFT, 0x25u, 0x50u, 0x7Bu, 0xFF51u},
    {KEY_DOWN, 0x28u, 0x51u, 0x7Du, 0xFF54u}, {KEY_UP, 0x26u, 0x52u, 0x7Eu, 0xFF52u},
    /* 小键盘 */
    {KEY_NUMLOCK, 0x90u, 0x53u, 0x47u, 0xFF7Fu}, {KEY_KPSLASH, 0x6Fu, 0x54u, 0x4Bu, 0xFFAFu},
    {KEY_KPASTERISK, 0x6Au, 0x55u, 0x43u, 0xFFAAu}, {KEY_KPMINUS, 0x6Du, 0x56u, 0x4Eu, 0xFFADu},
    {KEY_KPPLUS, 0x6Bu, 0x57u, 0x45u, 0xFFABu}, {KEY_KPENTER, 0x0Du, 0x58u, 0x4Cu, 0xFF8Du},
    {KEY_KP1, 0x61u, 0x59u, 0x53u, 0xFFB1u}, {KEY_KP2, 0x62u, 0x5Au, 0x54u, 0xFFB2u},
    {KEY_KP3, 0x63u, 0x5Bu, 0x55u, 0xFFB3u}, {KEY_KP4, 0x64u, 0x5Cu, 0x56u, 0xFFB4u},
    {KEY_KP5, 0x65u, 0x5Du, 0x57u, 0xFFB5u}, {KEY_KP6, 0x66u, 0x5Eu, 0x58u, 0xFFB6u},
    {KEY_KP7, 0x67u, 0x5Fu, 0x59u, 0xFFB7u}, {KEY_KP8, 0x68u, 0x60u, 0x5Bu, 0xFFB8u},
    {KEY_KP9, 0x69u, 0x61u, 0x5Cu, 0xFFB9u}, {KEY_KP0, 0x60u, 0x62u, 0x52u, 0xFFB0u},
    {KEY_KPDOT, 0x6Eu, 0x63u, 0x41u, 0xFFAEu},
    {KEY_COMPOSE, 0x5Du, 0x65u, YW_LINUX_KVM_MAC_NONE, 0xFF67u},
    /* 扩展功能键 F13-F20 */
    {KEY_F13, 0x7Cu, 0x68u, 0x69u, 0xFFCAu}, {KEY_F14, 0x7Du, 0x69u, 0x6Bu, 0xFFCBu},
    {KEY_F15, 0x7Eu, 0x6Au, 0x71u, 0xFFCCu}, {KEY_F16, 0x7Fu, 0x6Bu, 0x6Au, 0xFFCDu},
    {KEY_F17, 0x80u, 0x6Cu, 0x40u, 0xFFCEu}, {KEY_F18, 0x81u, 0x6Du, 0x4Fu, 0xFFCFu},
    {KEY_F19, 0x82u, 0x6Eu, 0x50u, 0xFFD0u}, {KEY_F20, 0x83u, 0x6Fu, 0x5Au, 0xFFD1u},
    /* 修饰键 */
    {KEY_LEFTCTRL, 0xA2u, 0xE0u, 0x3Bu, 0xFFE3u}, {KEY_LEFTSHIFT, 0xA0u, 0xE1u, 0x38u, 0xFFE1u},
    {KEY_LEFTALT, 0xA4u, 0xE2u, 0x3Au, 0xFFE9u}, {KEY_LEFTMETA, 0x5Bu, 0xE3u, 0x37u, 0xFFEBu},
    {KEY_RIGHTCTRL, 0xA3u, 0xE4u, 0x3Eu, 0xFFE4u}, {KEY_RIGHTSHIFT, 0xA1u, 0xE5u, 0x3Cu, 0xFFE2u},
    {KEY_RIGHTALT, 0xA5u, 0xE6u, 0x3Du, 0xFFEAu}, {KEY_RIGHTMETA, 0x5Cu, 0xE7u, 0x36u, 0xFFECu},
};

#define YW__KVM_KEYMAP_LEN (sizeof(g_astKvmKeyMap) / sizeof(g_astKvmKeyMap[0]))

uint32 yw_linux_kvm_evdev_to_vk(dm_in uint16 u16Evdev)
{
  size_t uI = 0u;
  for (uI = 0u; uI < YW__KVM_KEYMAP_LEN; uI++)
  {
    if (g_astKvmKeyMap[uI].u16Evdev == u16Evdev) { return (uint32)g_astKvmKeyMap[uI].u16WinVk; }
  }
  return 0u;
}

uint16 yw_linux_kvm_vk_to_evdev(dm_in uint32 u32Vk)
{
  size_t uI = 0u;
  if (0x10u == u32Vk) { return (uint16)KEY_LEFTSHIFT; }
  if (0x11u == u32Vk) { return (uint16)KEY_LEFTCTRL; }
  if (0x12u == u32Vk) { return (uint16)KEY_LEFTALT; }
  for (uI = 0u; uI < YW__KVM_KEYMAP_LEN; uI++)
  {
    if ((uint32)g_astKvmKeyMap[uI].u16WinVk == u32Vk) { return g_astKvmKeyMap[uI].u16Evdev; }
  }
  return 0u;
}

uint16 yw_linux_kvm_evdev_to_hid(dm_in uint16 u16Evdev)
{
  size_t uI = 0u;
  for (uI = 0u; uI < YW__KVM_KEYMAP_LEN; uI++)
  {
    if (g_astKvmKeyMap[uI].u16Evdev == u16Evdev) { return g_astKvmKeyMap[uI].u16Hid; }
  }
  return 0u;
}

uint16 yw_linux_kvm_hid_to_evdev(dm_in uint16 u16Hid)
{
  size_t uI = 0u;
  for (uI = 0u; uI < YW__KVM_KEYMAP_LEN; uI++)
  {
    if (g_astKvmKeyMap[uI].u16Hid == u16Hid) { return g_astKvmKeyMap[uI].u16Evdev; }
  }
  return 0u;
}

uint16 yw_linux_kvm_evdev_to_mac(dm_in uint16 u16Evdev)
{
  size_t uI = 0u;
  for (uI = 0u; uI < YW__KVM_KEYMAP_LEN; uI++)
  {
    if (g_astKvmKeyMap[uI].u16Evdev == u16Evdev) { return g_astKvmKeyMap[uI].u16MacVk; }
  }
  return YW_LINUX_KVM_MAC_NONE;
}

uint16 yw_linux_kvm_mac_to_evdev(dm_in uint16 u16MacVk)
{
  size_t uI = 0u;
  if (YW_LINUX_KVM_MAC_NONE == u16MacVk) { return 0u; }
  for (uI = 0u; uI < YW__KVM_KEYMAP_LEN; uI++)
  {
    if (g_astKvmKeyMap[uI].u16MacVk == u16MacVk) { return g_astKvmKeyMap[uI].u16Evdev; }
  }
  return 0u;
}

uint32 yw_linux_kvm_vk_to_keysym(dm_in uint32 u32Vk, dm_in uint32 u32Mods)
{
  size_t uI = 0u;
  if ((u32Vk >= 0x41u) && (u32Vk <= 0x5Au))
  {
    bool_t bShift = (0u != (u32Mods & YW_LINUX_KVM_MOD_SHIFT)) ? DM_TRUE : DM_FALSE;
    bool_t bCaps = (0u != (u32Mods & YW_LINUX_KVM_MOD_CAPS)) ? DM_TRUE : DM_FALSE;
    return (bShift != bCaps) ? u32Vk : (u32Vk + 0x20u);
  }
  for (uI = 0u; uI < YW__KVM_KEYMAP_LEN; uI++)
  {
    if ((uint32)g_astKvmKeyMap[uI].u16WinVk == u32Vk) { return g_astKvmKeyMap[uI].u32Keysym; }
  }
  return 0u;
}

uint32 yw_linux_kvm_btn_to_evdev(dm_in uint16 u16ShareBtn)
{
  switch (u16ShareBtn)
  {
  case YW_LINUX_KVM_BTN_LEFT: return (uint32)BTN_LEFT;
  case YW_LINUX_KVM_BTN_RIGHT: return (uint32)BTN_RIGHT;
  case YW_LINUX_KVM_BTN_MIDDLE: return (uint32)BTN_MIDDLE;
  case YW_LINUX_KVM_BTN_X1: return (uint32)BTN_SIDE;
  case YW_LINUX_KVM_BTN_X2: return (uint32)BTN_EXTRA;
  default: return 0u;
  }
}

uint16 yw_linux_kvm_evdev_to_btn(dm_in uint16 u16EvdevBtn)
{
  switch (u16EvdevBtn)
  {
  case BTN_LEFT: return (uint16)YW_LINUX_KVM_BTN_LEFT;
  case BTN_RIGHT: return (uint16)YW_LINUX_KVM_BTN_RIGHT;
  case BTN_MIDDLE: return (uint16)YW_LINUX_KVM_BTN_MIDDLE;
  case BTN_SIDE: return (uint16)YW_LINUX_KVM_BTN_X1;
  case BTN_EXTRA: return (uint16)YW_LINUX_KVM_BTN_X2;
  default: return (uint16)YW_LINUX_KVM_BTN_NONE;
  }
}

/* ==================== CapsLock 状态同步 ==================== */

void yw_linux_kvm_caps_init(dm_out yw_linux_kvm_caps_st *pstCaps, dm_in bool_t bInitialLocalOn)
{
  if (NULL == pstCaps) { return; }
  memset(pstCaps, 0, sizeof(*pstCaps));
  pstCaps->bLocalCapsOn = (DM_TRUE == bInitialLocalOn) ? DM_TRUE : DM_FALSE;
  pstCaps->bRemoteCapsOn = pstCaps->bLocalCapsOn;
}

void yw_linux_kvm_caps_sync_enter(dm_io yw_linux_kvm_caps_st *pstCaps, dm_in uint32 u32RemoteMods,
                                  dm_out bool_t *pbNeedToggleOut)
{
  bool_t bWantOn = (0u != (u32RemoteMods & YW_LINUX_KVM_MOD_CAPS)) ? DM_TRUE : DM_FALSE;
  if (NULL != pbNeedToggleOut) { *pbNeedToggleOut = DM_FALSE; }
  if (NULL == pstCaps) { return; }
  pstCaps->bRemoteCapsOn = bWantOn;
  if (pstCaps->bLocalCapsOn != bWantOn)
  {
    pstCaps->bLocalCapsOn = bWantOn;
    if (NULL != pbNeedToggleOut) { *pbNeedToggleOut = DM_TRUE; }
  }
}

void yw_linux_kvm_caps_on_key(dm_io yw_linux_kvm_caps_st *pstCaps, dm_in uint16 u16Evdev,
                              dm_in bool_t bUp, dm_in bool_t bControlling)
{
  if ((NULL == pstCaps) || ((uint16)KEY_CAPSLOCK != u16Evdev)) { return; }
  if (DM_TRUE == bUp) { pstCaps->bCapsKeyDown = DM_FALSE; return; }
  if (DM_FALSE == pstCaps->bCapsKeyDown)
  {
    pstCaps->bCapsKeyDown = DM_TRUE;
    if (DM_TRUE == bControlling)
    {
      pstCaps->bRemoteCapsOn = (DM_TRUE == pstCaps->bRemoteCapsOn) ? DM_FALSE : DM_TRUE;
    }
    else
    {
      pstCaps->bLocalCapsOn = (DM_TRUE == pstCaps->bLocalCapsOn) ? DM_FALSE : DM_TRUE;
      pstCaps->bRemoteCapsOn = pstCaps->bLocalCapsOn;
    }
  }
}

/* ==================== 越边 / 80ms 防误触 / 3xEsc / 请回状态机 ==================== */

static int32 yw__kvm_clamp(dm_in int64 i64Val, dm_in int32 i32Lo, dm_in int32 i32Hi)
{
  if (i64Val < (int64)i32Lo) { return i32Lo; }
  if (i64Val > (int64)i32Hi) { return i32Hi; }
  return (int32)i64Val;
}

static void yw__kvm_keyset_op(dm_io uint32 au32Set[YW_LINUX_KVM_KEY_TRACK_MAX],
                              dm_io uint32 *pu32Cnt, dm_in uint32 u32Vk, dm_in bool_t bAdd)
{
  uint32 uI = 0u;
  if ((NULL == au32Set) || (NULL == pu32Cnt) || (0u == u32Vk)) { return; }
  for (uI = 0u; uI < *pu32Cnt; uI++)
  {
    if (au32Set[uI] == u32Vk)
    {
      if (DM_FALSE == bAdd) { au32Set[uI] = au32Set[--(*pu32Cnt)]; }
      return;
    }
  }
  if ((DM_TRUE == bAdd) && (*pu32Cnt < YW_LINUX_KVM_KEY_TRACK_MAX))
  {
    au32Set[(*pu32Cnt)++] = u32Vk;
  }
}

static void yw__kvm_drain_keys(dm_io uint32 au32Set[YW_LINUX_KVM_KEY_TRACK_MAX],
                               dm_io uint32 *pu32Cnt, dm_io yw_linux_kvm_act_st *pstAct)
{
  uint32 uN = (NULL != pu32Cnt) ? *pu32Cnt : 0u;
  uint32 uI = 0u;
  if (uN > YW_LINUX_KVM_KEY_TRACK_MAX) { uN = YW_LINUX_KVM_KEY_TRACK_MAX; }
  if (NULL != pstAct)
  {
    pstAct->u32ReleaseCnt = uN;
    for (uI = 0u; uI < uN; uI++) { pstAct->au32ReleaseVks[uI] = au32Set[uI]; }
  }
  if (NULL != pu32Cnt) { *pu32Cnt = 0u; }
}

static uint32 yw__kvm_mod_bit_for_vk(dm_in uint32 u32Vk)
{
  switch (u32Vk)
  {
  case 0x11u:
  case 0xA2u:
  case 0xA3u: return YW_LINUX_KVM_MOD_CTRL;
  case 0x10u:
  case 0xA0u:
  case 0xA1u: return YW_LINUX_KVM_MOD_SHIFT;
  case 0x12u:
  case 0xA4u:
  case 0xA5u: return YW_LINUX_KVM_MOD_ALT;
  case 0x5Bu:
  case 0x5Cu: return YW_LINUX_KVM_MOD_META;
  default: return 0u;
  }
}

static yw_linux_kvm_edge_et yw__kvm_hit_edge(dm_in const yw_linux_kvm_fsm_st *pstFsm,
                                             dm_in int32 i32X, dm_in int32 i32Y,
                                             dm_out uint16 *pu16Permille)
{
  int32 iW = (pstFsm->stDisp.i32MaxX > pstFsm->stDisp.i32MinX)
                 ? (pstFsm->stDisp.i32MaxX - pstFsm->stDisp.i32MinX)
                 : 1;
  int32 iH = (pstFsm->stDisp.i32MaxY > pstFsm->stDisp.i32MinY)
                 ? (pstFsm->stDisp.i32MaxY - pstFsm->stDisp.i32MinY)
                 : 1;
  yw_linux_kvm_edge_et eHit = YW_LINUX_KVM_EDGE_NONE;

  *pu16Permille = 500u;
  if (((i32Y - pstFsm->stDisp.i32MinY) > YW_LINUX_KVM_EDGE_CORNER_PX) &&
      ((pstFsm->stDisp.i32MaxY - 1 - i32Y) > YW_LINUX_KVM_EDGE_CORNER_PX) &&
      ((i32X <= pstFsm->stDisp.i32MinX) || (i32X >= (pstFsm->stDisp.i32MaxX - 1))))
  {
    eHit = (i32X <= pstFsm->stDisp.i32MinX) ? YW_LINUX_KVM_EDGE_LEFT : YW_LINUX_KVM_EDGE_RIGHT;
    *pu16Permille = (uint16)(((int64)(i32Y - pstFsm->stDisp.i32MinY) * 1000LL) / (int64)iH);
  }
  else if (((i32X - pstFsm->stDisp.i32MinX) > YW_LINUX_KVM_EDGE_CORNER_PX) &&
           ((pstFsm->stDisp.i32MaxX - 1 - i32X) > YW_LINUX_KVM_EDGE_CORNER_PX) &&
           ((i32Y <= pstFsm->stDisp.i32MinY) || (i32Y >= (pstFsm->stDisp.i32MaxY - 1))))
  {
    eHit = (i32Y <= pstFsm->stDisp.i32MinY) ? YW_LINUX_KVM_EDGE_TOP : YW_LINUX_KVM_EDGE_BOTTOM;
    *pu16Permille = (uint16)(((int64)(i32X - pstFsm->stDisp.i32MinX) * 1000LL) / (int64)iW);
  }
  if ((YW_LINUX_KVM_EDGE_NONE != eHit) && ('\0' != pstFsm->aacNeighbors[eHit][0]))
  {
    return eHit;
  }
  return YW_LINUX_KVM_EDGE_NONE;
}

static void yw__kvm_leave_controlling(dm_io yw_linux_kvm_fsm_st *pstFsm,
                                      dm_io yw_linux_kvm_act_st *pstAct)
{
  pstAct->bLeaveRemote = DM_TRUE;
  (void)snprintf(pstAct->acPeerId, sizeof(pstAct->acPeerId), "%s", pstFsm->acActivePeer);
  yw__kvm_drain_keys(pstFsm->au32RemoteDown, &pstFsm->u32RemoteDownCnt, pstAct);
  pstAct->u16ReleaseBtns = pstFsm->u16RemoteBtnMask;
  pstFsm->u16RemoteBtnMask = 0u;
  pstFsm->eMode = YW_LINUX_KVM_MODE_LOCAL;
  pstFsm->u32EscCnt = 0u;
  pstFsm->acActivePeer[0] = '\0';
}

void yw_linux_kvm_fsm_init(dm_out yw_linux_kvm_fsm_st *pstFsm,
                           dm_in const yw_linux_kvm_rect_st *pstDisp)
{
  if (NULL == pstFsm) { return; }
  memset(pstFsm, 0, sizeof(*pstFsm));
  pstFsm->bKmEnabled = DM_FALSE;
  pstFsm->bTakeBack = DM_TRUE;
  pstFsm->bEdgeGuard = DM_TRUE;
  if (NULL != pstDisp) { pstFsm->stDisp = *pstDisp; }
  else
  {
    pstFsm->stDisp.i32MinX = 0;
    pstFsm->stDisp.i32MinY = 0;
    pstFsm->stDisp.i32MaxX = 1920;
    pstFsm->stDisp.i32MaxY = 1080;
  }
  pstFsm->i32CurX = (pstFsm->stDisp.i32MinX + pstFsm->stDisp.i32MaxX) / 2;
  pstFsm->i32CurY = (pstFsm->stDisp.i32MinY + pstFsm->stDisp.i32MaxY) / 2;
  yw_linux_kvm_caps_init(&pstFsm->stCaps, DM_FALSE);
}

void yw_linux_kvm_fsm_set_opts(dm_io yw_linux_kvm_fsm_st *pstFsm, dm_in bool_t bKm,
                               dm_in bool_t bTakeBack, dm_in bool_t bEdgeGuard)
{
  if (NULL == pstFsm) { return; }
  pstFsm->bKmEnabled = bKm;
  pstFsm->bTakeBack = bTakeBack;
  pstFsm->bEdgeGuard = bEdgeGuard;
}

void yw_linux_kvm_fsm_set_neighbor(dm_io yw_linux_kvm_fsm_st *pstFsm,
                                   dm_in yw_linux_kvm_edge_et eEdge, dm_in const char *pcPeerId)
{
  if ((NULL == pstFsm) || (eEdge < YW_LINUX_KVM_EDGE_LEFT) || (eEdge > YW_LINUX_KVM_EDGE_BOTTOM))
  {
    return;
  }
  (void)snprintf(pstFsm->aacNeighbors[eEdge], sizeof(pstFsm->aacNeighbors[eEdge]), "%s",
                 (NULL != pcPeerId) ? pcPeerId : "");
}

void yw_linux_kvm_resolve_neighbors(dm_in const yw_linux_kvm_topo_node_st *pstNodes,
                                    dm_in size_t uNodeCnt,
                                    dm_out char aacEdgesOut[5][YW_LINUX_KVM_PEER_ID_CAP])
{
  int32 iSelfGx = 0;
  int32 iSelfGy = 0;
  size_t uI = 0u;

  if (NULL == aacEdgesOut) { return; }
  memset(aacEdgesOut, 0, sizeof(char) * 5u * YW_LINUX_KVM_PEER_ID_CAP);
  if ((NULL == pstNodes) || (0u == uNodeCnt)) { return; }
  for (uI = 0u; uI < uNodeCnt; uI++)
  {
    if (DM_TRUE == pstNodes[uI].bIsSelf)
    {
      iSelfGx = pstNodes[uI].i32Gx;
      iSelfGy = pstNodes[uI].i32Gy;
      break;
    }
  }
  for (uI = 0u; uI < uNodeCnt; uI++)
  {
    int32 iDx = 0;
    int32 iDy = 0;
    yw_linux_kvm_edge_et eEdge = YW_LINUX_KVM_EDGE_NONE;

    if ((DM_TRUE == pstNodes[uI].bIsSelf) || (DM_FALSE == pstNodes[uI].bOnline) ||
        ('\0' == pstNodes[uI].acPeerId[0])) { continue; }
    iDx = pstNodes[uI].i32Gx - iSelfGx;
    iDy = pstNodes[uI].i32Gy - iSelfGy;
    if ((-1 == iDx) && (0 == iDy)) { eEdge = YW_LINUX_KVM_EDGE_LEFT; }
    else if ((1 == iDx) && (0 == iDy)) { eEdge = YW_LINUX_KVM_EDGE_RIGHT; }
    else if ((0 == iDx) && (-1 == iDy)) { eEdge = YW_LINUX_KVM_EDGE_TOP; }
    else if ((0 == iDx) && (1 == iDy)) { eEdge = YW_LINUX_KVM_EDGE_BOTTOM; }
    if (YW_LINUX_KVM_EDGE_NONE != eEdge)
    {
      (void)snprintf(aacEdgesOut[eEdge], YW_LINUX_KVM_PEER_ID_CAP, "%s", pstNodes[uI].acPeerId);
    }
  }
}

void yw_linux_kvm_fsm_sync_topo(dm_io yw_linux_kvm_fsm_st *pstFsm,
                                dm_in const yw_linux_kvm_topo_node_st *pstNodes,
                                dm_in size_t uNodeCnt)
{
  char aacEdges[5][YW_LINUX_KVM_PEER_ID_CAP];
  if (NULL == pstFsm) { return; }
  yw_linux_kvm_resolve_neighbors(pstNodes, uNodeCnt, aacEdges);
  yw_linux_kvm_fsm_set_neighbor(pstFsm, YW_LINUX_KVM_EDGE_LEFT, aacEdges[YW_LINUX_KVM_EDGE_LEFT]);
  yw_linux_kvm_fsm_set_neighbor(pstFsm, YW_LINUX_KVM_EDGE_RIGHT, aacEdges[YW_LINUX_KVM_EDGE_RIGHT]);
  yw_linux_kvm_fsm_set_neighbor(pstFsm, YW_LINUX_KVM_EDGE_TOP, aacEdges[YW_LINUX_KVM_EDGE_TOP]);
  yw_linux_kvm_fsm_set_neighbor(pstFsm, YW_LINUX_KVM_EDGE_BOTTOM, aacEdges[YW_LINUX_KVM_EDGE_BOTTOM]);
}

void yw_linux_kvm_fsm_set_cursor(dm_io yw_linux_kvm_fsm_st *pstFsm, dm_in int32 i32X,
                                 dm_in int32 i32Y)
{
  if (NULL == pstFsm) { return; }
  pstFsm->i32CurX = yw__kvm_clamp(i32X, pstFsm->stDisp.i32MinX, pstFsm->stDisp.i32MaxX - 1);
  pstFsm->i32CurY = yw__kvm_clamp(i32Y, pstFsm->stDisp.i32MinY, pstFsm->stDisp.i32MaxY - 1);
}

static void yw__kvm_update_mods(dm_io yw_linux_kvm_fsm_st *pstFsm, dm_in uint32 u32Vk,
                                dm_in uint16 u16Evdev, dm_in bool_t bUp)
{
  uint32 uBit = yw__kvm_mod_bit_for_vk(u32Vk);
  if (0u != uBit)
  {
    if (DM_TRUE == bUp) { pstFsm->u32Mods &= ~uBit; }
    else { pstFsm->u32Mods |= uBit; }
  }
  yw_linux_kvm_caps_on_key(&pstFsm->stCaps, u16Evdev, bUp,
                           (YW_LINUX_KVM_MODE_CONTROLLING == pstFsm->eMode) ? DM_TRUE : DM_FALSE);
  if (DM_TRUE == ((YW_LINUX_KVM_MODE_CONTROLLING == pstFsm->eMode) ? pstFsm->stCaps.bRemoteCapsOn
                                                                   : pstFsm->stCaps.bLocalCapsOn))
  {
    pstFsm->u32Mods |= YW_LINUX_KVM_MOD_CAPS;
  }
  else { pstFsm->u32Mods &= ~YW_LINUX_KVM_MOD_CAPS; }
}

void yw_linux_kvm_fsm_on_local(dm_io yw_linux_kvm_fsm_st *pstFsm,
                               dm_in const yw_linux_kvm_ev_st *pstEv,
                               dm_out yw_linux_kvm_act_st *pstAct)
{
  uint32 u32Vk = 0u;
  uint16 u16Evdev = 0u;

  if ((NULL == pstFsm) || (NULL == pstEv) || (NULL == pstAct))
  {
    return;
  }
  memset(pstAct, 0, sizeof(*pstAct));

  if (DM_FALSE == pstFsm->bKmEnabled)
  {
    if (YW_LINUX_KVM_MODE_CONTROLLING == pstFsm->eMode)
    {
      yw__kvm_leave_controlling(pstFsm, pstAct);
    }
    return;
  }

  if (YW_LINUX_KVM_EV_KEY == pstEv->u8Kind)
  {
    u16Evdev = (0u != pstEv->u16Evdev) ? pstEv->u16Evdev : yw_linux_kvm_vk_to_evdev(pstEv->u32Vk);
    u32Vk = (0u != pstEv->u32Vk) ? pstEv->u32Vk : yw_linux_kvm_evdev_to_vk(u16Evdev);
    yw__kvm_update_mods(pstFsm, u32Vk, u16Evdev, (0u != pstEv->u8Up) ? DM_TRUE : DM_FALSE);
  }

  if (YW_LINUX_KVM_MODE_CONTROLLED == pstFsm->eMode)
  {
    if ((DM_TRUE == pstFsm->bTakeBack) &&
        ((YW_LINUX_KVM_EV_MOVE_REL == pstEv->u8Kind) ||
         (YW_LINUX_KVM_EV_MOVE_ABS == pstEv->u8Kind)))
    {
      int64 iDx = (YW_LINUX_KVM_EV_MOVE_REL == pstEv->u8Kind)
                      ? (int64)pstEv->i32Dx
                      : ((int64)pstEv->i32X - (int64)pstFsm->i32InjX);
      int64 iDy = (YW_LINUX_KVM_EV_MOVE_REL == pstEv->u8Kind)
                      ? (int64)pstEv->i32Dy
                      : ((int64)pstEv->i32Y - (int64)pstFsm->i32InjY);
      if (((iDx * iDx) + (iDy * iDy)) >
          ((int64)YW_LINUX_KVM_TAKEBACK_PX * (int64)YW_LINUX_KVM_TAKEBACK_PX))
      {
        pstAct->bTakeBack = DM_TRUE;
        (void)snprintf(pstAct->acPeerId, sizeof(pstAct->acPeerId), "%s", pstFsm->acActivePeer);
        yw__kvm_drain_keys(pstFsm->au32InjDown, &pstFsm->u32InjDownCnt, pstAct);
        pstAct->u16ReleaseBtns = pstFsm->u16InjBtnMask;
        pstFsm->u16InjBtnMask = 0u;
        pstFsm->eMode = YW_LINUX_KVM_MODE_LOCAL;
        pstFsm->acActivePeer[0] = '\0';
      }
    }
    return;
  }

  if (YW_LINUX_KVM_MODE_LOCAL == pstFsm->eMode)
  {
    yw_linux_kvm_edge_et eHit = YW_LINUX_KVM_EDGE_NONE;
    uint16 u16Pm = 500u;

    if (YW_LINUX_KVM_EV_MOVE_REL == pstEv->u8Kind)
    {
      pstFsm->i32CurX = yw__kvm_clamp((int64)pstFsm->i32CurX + (int64)pstEv->i32Dx,
                                      pstFsm->stDisp.i32MinX, pstFsm->stDisp.i32MaxX - 1);
      pstFsm->i32CurY = yw__kvm_clamp((int64)pstFsm->i32CurY + (int64)pstEv->i32Dy,
                                      pstFsm->stDisp.i32MinY, pstFsm->stDisp.i32MaxY - 1);
      eHit = yw__kvm_hit_edge(pstFsm, pstFsm->i32CurX, pstFsm->i32CurY, &u16Pm);
    }
    else if (YW_LINUX_KVM_EV_MOVE_ABS == pstEv->u8Kind)
    {
      pstFsm->i32CurX =
          yw__kvm_clamp(pstEv->i32X, pstFsm->stDisp.i32MinX, pstFsm->stDisp.i32MaxX - 1);
      pstFsm->i32CurY =
          yw__kvm_clamp(pstEv->i32Y, pstFsm->stDisp.i32MinY, pstFsm->stDisp.i32MaxY - 1);
      eHit = yw__kvm_hit_edge(pstFsm, pstFsm->i32CurX, pstFsm->i32CurY, &u16Pm);
    }
    else
    {
      return;
    }

    if (eHit != pstFsm->ePushEdge)
    {
      pstFsm->ePushEdge = eHit;
      pstFsm->u64EdgeStartMs = pstEv->u64MonoMs;
    }
    if ((YW_LINUX_KVM_EDGE_NONE != eHit) &&
        ((DM_FALSE == pstFsm->bEdgeGuard) ||
         ((pstEv->u64MonoMs >= pstFsm->u64EdgeStartMs) &&
          ((pstEv->u64MonoMs - pstFsm->u64EdgeStartMs) >= YW_LINUX_KVM_EDGE_GUARD_MS))))
    {
      pstFsm->eMode = YW_LINUX_KVM_MODE_CONTROLLING;
      pstFsm->ePushEdge = YW_LINUX_KVM_EDGE_NONE;
      pstFsm->u32EscCnt = 0u;
      pstFsm->u32RemoteDownCnt = 0u;
      pstFsm->u16RemoteBtnMask = 0u;
      (void)snprintf(pstFsm->acActivePeer, sizeof(pstFsm->acActivePeer), "%s",
                     pstFsm->aacNeighbors[eHit]);
      pstAct->bEnterRemote = DM_TRUE;
      pstAct->eEdge = eHit;
      pstAct->u16Permille = u16Pm;
      pstAct->u32Mods = pstFsm->u32Mods;
      (void)snprintf(pstAct->acPeerId, sizeof(pstAct->acPeerId), "%s", pstFsm->acActivePeer);
    }
    return;
  }

  /* CONTROLLING 模式：先检 3xEsc 紧急脱离 */
  if ((YW_LINUX_KVM_EV_KEY == pstEv->u8Kind) && (0u == pstEv->u8Up) &&
      (YW_LINUX_KVM_VK_ESCAPE == u32Vk))
  {
    if (pstFsm->u32EscCnt < 3u)
    {
      pstFsm->au64EscMs[pstFsm->u32EscCnt++] = pstEv->u64MonoMs;
    }
    else
    {
      pstFsm->au64EscMs[0] = pstFsm->au64EscMs[1];
      pstFsm->au64EscMs[1] = pstFsm->au64EscMs[2];
      pstFsm->au64EscMs[2] = pstEv->u64MonoMs;
    }
    if ((3u == pstFsm->u32EscCnt) && (pstFsm->au64EscMs[2] >= pstFsm->au64EscMs[0]) &&
        ((pstFsm->au64EscMs[2] - pstFsm->au64EscMs[0]) <= YW_LINUX_KVM_ESC_WIN_MS))
    {
      yw__kvm_leave_controlling(pstFsm, pstAct);
      return;
    }
  }

  /* 追踪远端按下的键和鼠标键，供紧急脱离/断连时全量释放 */
  if ((YW_LINUX_KVM_EV_KEY == pstEv->u8Kind) && (0u != u32Vk))
  {
    yw__kvm_keyset_op(pstFsm->au32RemoteDown, &pstFsm->u32RemoteDownCnt, u32Vk,
                      (0u == pstEv->u8Up) ? DM_TRUE : DM_FALSE);
  }
  else if ((YW_LINUX_KVM_EV_BTN == pstEv->u8Kind) && (pstEv->u16Btn < YW_LINUX_KVM_BTN_MAX))
  {
    uint16 uBit = (uint16)(1u << pstEv->u16Btn);
    pstFsm->u16RemoteBtnMask = (0u == pstEv->u8Up)
                                   ? (uint16)(pstFsm->u16RemoteBtnMask | uBit)
                                   : (uint16)(pstFsm->u16RemoteBtnMask & (uint16)(~uBit));
  }

  pstAct->bForwardInput = DM_TRUE;
  pstAct->u32Mods = pstFsm->u32Mods;
  (void)snprintf(pstAct->acPeerId, sizeof(pstAct->acPeerId), "%s", pstFsm->acActivePeer);
  pstAct->stFwdEv = *pstEv;
  if (YW_LINUX_KVM_EV_KEY == pstEv->u8Kind)
  {
    pstAct->stFwdEv.u32Vk = u32Vk;
    pstAct->stFwdEv.u16Evdev = u16Evdev;
  }
  pstAct->stFwdEv.u32Mods = pstFsm->u32Mods;
}

void yw_linux_kvm_fsm_on_remote_enter(dm_io yw_linux_kvm_fsm_st *pstFsm, dm_in const char *pcPeerId,
                                      dm_in int32 i32X, dm_in int32 i32Y)
{
  if (NULL == pstFsm)
  {
    return;
  }
  pstFsm->eMode = YW_LINUX_KVM_MODE_CONTROLLED;
  pstFsm->i32InjX = i32X;
  pstFsm->i32InjY = i32Y;
  pstFsm->u32InjDownCnt = 0u;
  pstFsm->u16InjBtnMask = 0u;
  (void)snprintf(pstFsm->acActivePeer, sizeof(pstFsm->acActivePeer), "%s",
                 (NULL != pcPeerId) ? pcPeerId : "");
}

void yw_linux_kvm_fsm_on_remote_leave(dm_io yw_linux_kvm_fsm_st *pstFsm,
                                      dm_out yw_linux_kvm_act_st *pstAct)
{
  if (NULL != pstAct)
  {
    memset(pstAct, 0, sizeof(*pstAct));
  }
  if (NULL == pstFsm)
  {
    return;
  }
  if (NULL != pstAct)
  {
    (void)snprintf(pstAct->acPeerId, sizeof(pstAct->acPeerId), "%s", pstFsm->acActivePeer);
    pstAct->u16ReleaseBtns = pstFsm->u16InjBtnMask;
  }
  yw__kvm_drain_keys(pstFsm->au32InjDown, &pstFsm->u32InjDownCnt, pstAct);
  pstFsm->u16InjBtnMask = 0u;
  pstFsm->eMode = YW_LINUX_KVM_MODE_LOCAL;
  pstFsm->acActivePeer[0] = '\0';
}

void yw_linux_kvm_fsm_track_inj_key(dm_io yw_linux_kvm_fsm_st *pstFsm, dm_in uint32 u32Vk,
                                    dm_in bool_t bUp)
{
  if ((NULL != pstFsm) && (0u != u32Vk))
  {
    yw__kvm_keyset_op(pstFsm->au32InjDown, &pstFsm->u32InjDownCnt, u32Vk,
                      (DM_FALSE == bUp) ? DM_TRUE : DM_FALSE);
  }
}

void yw_linux_kvm_fsm_track_inj_btn(dm_io yw_linux_kvm_fsm_st *pstFsm, dm_in uint16 u16Btn,
                                    dm_in bool_t bUp)
{
  if ((NULL != pstFsm) && (u16Btn < YW_LINUX_KVM_BTN_MAX))
  {
    uint16 uBit = (uint16)(1u << u16Btn);
    pstFsm->u16InjBtnMask = (DM_FALSE == bUp) ? (uint16)(pstFsm->u16InjBtnMask | uBit)
                                              : (uint16)(pstFsm->u16InjBtnMask & (uint16)(~uBit));
  }
}

/* ==================== evdev 设备探测 + Mutter/Portal 注入完整桥接 ==================== */

typedef struct yw__kvm_evdev_slot
{
  int iFd;
  guint uWatchId;
  bool_t bIsMouse;
  uint8 au8Pad[3];
} yw__kvm_evdev_slot_st;

typedef struct yw__kvm_box
{
  uint32 u32Ref;
  bool_t bDead;
  uint8 au8Pad[3];
  yw_linux_kvm_t *pstOwner;
} yw__kvm_box_st;

typedef struct yw__kvm_call_ctx
{
  yw__kvm_box_st *pstBox;
  uint32 u32Gen;
  uint8 u8Step;
  uint8 au8Pad[3];
} yw__kvm_call_ctx_st;

struct yw_linux_kvm
{
  yw_linux_kvm_ops_st stOps;
  yw_linux_kvm_fsm_st stFsm;
  yw_linux_kvm_status_st stStatus;
  char acInputDir[256];
  bool_t bAttachLoop;
  bool_t bOptsApplied;
  bool_t bOpenInFlight;
  bool_t bPortalSessCreated;
  bool_t bPendingCapsSync;
  uint8 au8Pad[3];
  uint32 u32PendingRemoteMods;
  uint32 u32OpenGen;
  yw__kvm_box_st *pstBox;
  GDBusConnection *pstBus;
  GCancellable *pstBusCancel;
  guint uPortalRespSubId;
  char acSessionPath[256];
  yw__kvm_evdev_slot_st astDevs[YW_LINUX_KVM_MAX_DEVS];
};

static yw__kvm_box_st *yw__kvm_box_new(dm_io yw_linux_kvm_t *pstOwner)
{
  yw__kvm_box_st *pstBox = (yw__kvm_box_st *)calloc(1u, sizeof(*pstBox));
  if (NULL != pstBox) { pstBox->u32Ref = 1u; pstBox->pstOwner = pstOwner; }
  return pstBox;
}

static yw__kvm_box_st *yw__kvm_box_ref(dm_io yw__kvm_box_st *pstBox)
{
  if (NULL != pstBox) { pstBox->u32Ref++; }
  return pstBox;
}

static void yw__kvm_box_unref(dm_io yw__kvm_box_st *pstBox)
{
  if (NULL == pstBox) { return; }
  if (pstBox->u32Ref > 1u) { pstBox->u32Ref--; return; }
  free(pstBox);
}

static yw__kvm_call_ctx_st *yw__kvm_ctx_new(dm_io yw_linux_kvm_t *pstKvm, dm_in uint8 u8Step)
{
  yw__kvm_call_ctx_st *pstCtx = (yw__kvm_call_ctx_st *)calloc(1u, sizeof(*pstCtx));
  if ((NULL != pstCtx) && (NULL != pstKvm))
  {
    pstCtx->pstBox = yw__kvm_box_ref(pstKvm->pstBox);
    pstCtx->u32Gen = pstKvm->u32OpenGen;
    pstCtx->u8Step = u8Step;
  }
  return pstCtx;
}

static void yw__kvm_ctx_free(dm_io gpointer pvData)
{
  yw__kvm_call_ctx_st *pstCtx = (yw__kvm_call_ctx_st *)pvData;
  if (NULL == pstCtx) { return; }
  yw__kvm_box_unref(pstCtx->pstBox);
  free(pstCtx);
}

static yw_linux_kvm_t *yw__kvm_ctx_live(dm_in const yw__kvm_call_ctx_st *pstCtx)
{
  if ((NULL == pstCtx) || (NULL == pstCtx->pstBox) || (DM_TRUE == pstCtx->pstBox->bDead) ||
      (NULL == pstCtx->pstBox->pstOwner) || (pstCtx->pstBox->pstOwner->u32OpenGen != pstCtx->u32Gen))
  {
    return NULL;
  }
  return pstCtx->pstBox->pstOwner;
}

static uint64 yw__kvm_mono_ms(void)
{
  struct timespec stTs;
  if (0 == clock_gettime(CLOCK_MONOTONIC, &stTs))
  {
    return ((uint64)stTs.tv_sec * 1000ULL) + ((uint64)stTs.tv_nsec / 1000000ULL);
  }
  return 0u;
}

static bool_t yw__kvm_is_event_name(dm_in const char *pcName)
{
  size_t uI = 5u;
  if ((NULL == pcName) || (0 != strncmp(pcName, "event", 5u)) || ('\0' == pcName[5]))
  {
    return DM_FALSE;
  }
  while ('\0' != pcName[uI])
  {
    if ((pcName[uI] < '0') || (pcName[uI] > '9')) { return DM_FALSE; }
    uI++;
  }
  return DM_TRUE;
}

static void yw__kvm_classify_fd(dm_in int iFd, dm_out bool_t *pbKbd, dm_out bool_t *pbMouse)
{
  uint8 au8Ev[(EV_MAX / YW__KVM_BITS_PER_BYTE) + 1u];
  uint8 au8Key[(KEY_MAX / YW__KVM_BITS_PER_BYTE) + 1u];
  uint8 au8Rel[(REL_MAX / YW__KVM_BITS_PER_BYTE) + 1u];

  *pbKbd = DM_FALSE;
  *pbMouse = DM_FALSE;
  memset(au8Ev, 0, sizeof(au8Ev));
  memset(au8Key, 0, sizeof(au8Key));
  memset(au8Rel, 0, sizeof(au8Rel));
  if (ioctl(iFd, EVIOCGBIT(0, sizeof(au8Ev)), au8Ev) < 0) { return; }
  if (YW__KVM_TEST_BIT(au8Ev, EV_KEY) &&
      (ioctl(iFd, EVIOCGBIT(EV_KEY, sizeof(au8Key)), au8Key) >= 0))
  {
    if (YW__KVM_TEST_BIT(au8Key, KEY_ESC) && YW__KVM_TEST_BIT(au8Key, KEY_A)) { *pbKbd = DM_TRUE; }
    if (YW__KVM_TEST_BIT(au8Key, BTN_LEFT)) { *pbMouse = DM_TRUE; }
  }
  if (YW__KVM_TEST_BIT(au8Ev, EV_REL) &&
      (ioctl(iFd, EVIOCGBIT(EV_REL, sizeof(au8Rel)), au8Rel) >= 0))
  {
    if (YW__KVM_TEST_BIT(au8Rel, REL_X) && YW__KVM_TEST_BIT(au8Rel, REL_Y)) { *pbMouse = DM_TRUE; }
  }
}

static void yw__kvm_format_guidance(dm_io yw_linux_kvm_status_st *pstSt)
{
  if (NULL == pstSt) { return; }
  if ((DM_TRUE == pstSt->bCaptureReady) && (DM_TRUE == pstSt->bInjectReady))
  {
    (void)snprintf(pstSt->acGuidanceUtf8, sizeof(pstSt->acGuidanceUtf8),
                   "跨屏键鼠已就绪（注入：%s，捕获：键盘 %u / 鼠标 %u）",
                   (YW_LINUX_KVM_BACKEND_MUTTER == pstSt->eInjectBackend) ? "Mutter RemoteDesktop"
                                                                          : "Portal RemoteDesktop",
                   (unsigned int)pstSt->u32OpenKbdDevs, (unsigned int)pstSt->u32OpenMouseDevs);
  }
  else if (DM_TRUE == pstSt->bCapturePermDenied)
  {
    (void)snprintf(pstSt->acGuidanceUtf8, sizeof(pstSt->acGuidanceUtf8),
                   "未加入 input 组，本机主控越边已安全降级；执行 %s 并重新登录后生效",
                   YW__KVM_GUIDANCE_CMD);
  }
  else if (DM_FALSE == pstSt->bInjectReady)
  {
    (void)snprintf(pstSt->acGuidanceUtf8, sizeof(pstSt->acGuidanceUtf8),
                   "GNOME RemoteDesktop 会话未建立，被控端注入已安全降级");
  }
  else
  {
    (void)snprintf(pstSt->acGuidanceUtf8, sizeof(pstSt->acGuidanceUtf8),
                   "未检测到可读物理键鼠设备，跨屏主控捕获暂不可用");
  }
}

static void yw__kvm_scan_evdev(dm_in const char *pcInputDir, dm_io yw_linux_kvm_t *pstKvm,
                               dm_out yw_linux_kvm_status_st *pstStatus)
{
  const char *pcDir =
      ((NULL != pcInputDir) && ('\0' != pcInputDir[0])) ? pcInputDir : "/dev/input";
  DIR *pstDir = NULL;
  struct dirent *pstEnt = NULL;
  uint32 uOpenTotal = 0u;

  if (NULL == pstStatus) { return; }
  pstStatus->bCaptureReady = DM_FALSE;
  pstStatus->bCapturePermDenied = DM_FALSE;
  pstStatus->u32OpenKbdDevs = 0u;
  pstStatus->u32OpenMouseDevs = 0u;

  pstDir = opendir(pcDir);
  if (NULL == pstDir)
  {
    if ((EACCES == errno) || (EPERM == errno)) { pstStatus->bCapturePermDenied = DM_TRUE; }
    yw__kvm_format_guidance(pstStatus);
    return;
  }
  while (NULL != (pstEnt = readdir(pstDir)))
  {
    char acPath[320];
    int iWr = 0;
    int iFd = -1;
    bool_t bKbd = DM_FALSE;
    bool_t bMouse = DM_FALSE;

    if (DM_FALSE == yw__kvm_is_event_name(pstEnt->d_name)) { continue; }
    iWr = snprintf(acPath, sizeof(acPath), "%s/%s", pcDir, pstEnt->d_name);
    if ((iWr <= 0) || ((size_t)iWr >= sizeof(acPath))) { continue; }
    iFd = open(acPath, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (iFd < 0)
    {
      if ((EACCES == errno) || (EPERM == errno)) { pstStatus->bCapturePermDenied = DM_TRUE; }
      continue;
    }
    yw__kvm_classify_fd(iFd, &bKbd, &bMouse);
    if (((DM_FALSE == bKbd) && (DM_FALSE == bMouse)) || (uOpenTotal >= YW_LINUX_KVM_MAX_DEVS))
    {
      (void)close(iFd);
      continue;
    }
    if (DM_TRUE == bKbd) { pstStatus->u32OpenKbdDevs++; }
    if (DM_TRUE == bMouse) { pstStatus->u32OpenMouseDevs++; }
    if (NULL != pstKvm)
    {
      pstKvm->astDevs[uOpenTotal].iFd = iFd;
      pstKvm->astDevs[uOpenTotal].bIsMouse = bMouse;
    }
    else { (void)close(iFd); }
    uOpenTotal++;
  }
  (void)closedir(pstDir);
  pstStatus->bCaptureReady = (uOpenTotal > 0u) ? DM_TRUE : DM_FALSE;
  yw__kvm_format_guidance(pstStatus);
}

void yw_linux_kvm_probe_input_dir(dm_in const char *pcInputDir,
                                  dm_out yw_linux_kvm_status_st *pstStatus)
{
  if (NULL != pstStatus)
  {
    memset(pstStatus, 0, sizeof(*pstStatus));
    yw__kvm_scan_evdev(pcInputDir, NULL, pstStatus);
  }
}

static void yw__kvm_release_injected(dm_io yw_linux_kvm_t *pstKvm,
                                     dm_in const yw_linux_kvm_act_st *pstAct);

static void yw__kvm_dispatch_act(dm_io yw_linux_kvm_t *pstKvm,
                                 dm_in const yw_linux_kvm_act_st *pstAct)
{
  if ((NULL == pstKvm) || (NULL == pstAct)) { return; }
  if ((DM_TRUE == pstAct->bEnterRemote) && (NULL != pstKvm->stOps.pfOnEnterRemote))
  {
    pstKvm->stOps.pfOnEnterRemote(pstKvm->stOps.pvUser, pstAct->acPeerId, pstAct->eEdge,
                                  pstAct->u16Permille, pstAct->u32Mods);
  }
  if ((DM_TRUE == pstAct->bLeaveRemote) && (NULL != pstKvm->stOps.pfOnLeaveRemote))
  {
    pstKvm->stOps.pfOnLeaveRemote(pstKvm->stOps.pvUser, pstAct->acPeerId, pstAct);
  }
  if (DM_TRUE == pstAct->bTakeBack)
  {
    yw__kvm_release_injected(pstKvm, pstAct);
    if (NULL != pstKvm->stOps.pfOnTakeBack)
    {
      pstKvm->stOps.pfOnTakeBack(pstKvm->stOps.pvUser, pstAct->acPeerId);
    }
  }
  if ((DM_TRUE == pstAct->bForwardInput) && (NULL != pstKvm->stOps.pfOnForwardInput))
  {
    pstKvm->stOps.pfOnForwardInput(pstKvm->stOps.pvUser, pstAct->acPeerId, &pstAct->stFwdEv);
  }
}

static gboolean yw__kvm_on_fd_ready(dm_in gint iFd, dm_in GIOCondition eCond, dm_io gpointer pvUser)
{
  yw_linux_kvm_t *pstKvm = (yw_linux_kvm_t *)pvUser;
  struct input_event astBuf[32];
  size_t uI = 0u;

  if (NULL == pstKvm) { return G_SOURCE_REMOVE; }
  if (0 != (eCond & (G_IO_HUP | G_IO_ERR | G_IO_NVAL)))
  {
    for (uI = 0u; uI < YW_LINUX_KVM_MAX_DEVS; uI++)
    {
      if (pstKvm->astDevs[uI].iFd == iFd)
      {
        (void)close(pstKvm->astDevs[uI].iFd);
        pstKvm->astDevs[uI].iFd = -1;
        pstKvm->astDevs[uI].uWatchId = 0u;
        break;
      }
    }
    return G_SOURCE_REMOVE;
  }

  for (;;)
  {
    ssize_t nRd = read(iFd, astBuf, sizeof(astBuf));
    size_t uCnt = 0u;
    if (nRd <= 0)
    {
      if ((nRd < 0) && (EINTR == errno)) { continue; }
      break;
    }
    uCnt = (size_t)nRd / sizeof(struct input_event);
    for (uI = 0u; uI < uCnt; uI++)
    {
      const struct input_event *pstIn = &astBuf[uI];
      yw_linux_kvm_ev_st stEv;
      yw_linux_kvm_act_st stAct;

      memset(&stEv, 0, sizeof(stEv));
      stEv.u64MonoMs = yw__kvm_mono_ms();
      if (EV_REL == pstIn->type)
      {
        if (REL_X == pstIn->code) { stEv.u8Kind = (uint8)YW_LINUX_KVM_EV_MOVE_REL; stEv.i32Dx = (int32)pstIn->value; }
        else if (REL_Y == pstIn->code) { stEv.u8Kind = (uint8)YW_LINUX_KVM_EV_MOVE_REL; stEv.i32Dy = (int32)pstIn->value; }
        else if (REL_WHEEL == pstIn->code) { stEv.u8Kind = (uint8)YW_LINUX_KVM_EV_WHEEL; stEv.i32Y = (int32)pstIn->value * 120; }
        else if (REL_HWHEEL == pstIn->code) { stEv.u8Kind = (uint8)YW_LINUX_KVM_EV_WHEEL; stEv.i32X = (int32)pstIn->value * 120; }
        else { continue; }
      }
      else if (EV_KEY == pstIn->type)
      {
        uint16 u16Btn = yw_linux_kvm_evdev_to_btn(pstIn->code);
        if (YW_LINUX_KVM_BTN_NONE != u16Btn)
        {
          stEv.u8Kind = (uint8)YW_LINUX_KVM_EV_BTN;
          stEv.u16Btn = u16Btn;
          stEv.u8Up = (0 == pstIn->value) ? 1u : 0u;
        }
        else if ((0 == pstIn->value) || (1 == pstIn->value))
        {
          stEv.u8Kind = (uint8)YW_LINUX_KVM_EV_KEY;
          stEv.u16Evdev = pstIn->code;
          stEv.u32Vk = yw_linux_kvm_evdev_to_vk(pstIn->code);
          stEv.u8Up = (0 == pstIn->value) ? 1u : 0u;
        }
        else { continue; }
      }
      else { continue; }
      yw_linux_kvm_fsm_on_local(&pstKvm->stFsm, &stEv, &stAct);
      yw__kvm_dispatch_act(pstKvm, &stAct);
    }
  }
  return G_SOURCE_CONTINUE;
}

static void yw__kvm_close_evdev(dm_io yw_linux_kvm_t *pstKvm)
{
  size_t uI = 0u;
  if (NULL == pstKvm) { return; }
  for (uI = 0u; uI < YW_LINUX_KVM_MAX_DEVS; uI++)
  {
    if (0u != pstKvm->astDevs[uI].uWatchId)
    {
      (void)g_source_remove(pstKvm->astDevs[uI].uWatchId);
      pstKvm->astDevs[uI].uWatchId = 0u;
    }
    if (pstKvm->astDevs[uI].iFd >= 0)
    {
      (void)close(pstKvm->astDevs[uI].iFd);
      pstKvm->astDevs[uI].iFd = -1;
    }
  }
}

static void yw__kvm_open_evdev(dm_io yw_linux_kvm_t *pstKvm)
{
  size_t uI = 0u;
  yw__kvm_close_evdev(pstKvm);
  yw__kvm_scan_evdev(pstKvm->acInputDir, pstKvm, &pstKvm->stStatus);
  if (DM_FALSE == pstKvm->bAttachLoop)
  {
    return;
  }
  for (uI = 0u; uI < YW_LINUX_KVM_MAX_DEVS; uI++)
  {
    if (pstKvm->astDevs[uI].iFd >= 0)
    {
      GIOCondition eCond =
          (GIOCondition)(G_IO_IN | G_IO_HUP | G_IO_ERR); /* NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange) */
      pstKvm->astDevs[uI].uWatchId =
          g_unix_fd_add(pstKvm->astDevs[uI].iFd, eCond, yw__kvm_on_fd_ready, pstKvm);
    }
  }
}

/* ==================== Mutter.RemoteDesktop / Portal 异步被控注入后端 ==================== */

static int yw__kvm_inject_key_evdev(dm_io yw_linux_kvm_t *pstKvm, dm_in uint16 u16Evdev,
                                    dm_in uint32 u32Keysym, dm_in bool_t bPressed);
static void yw__kvm_portal_send_step(dm_io yw_linux_kvm_t *pstKvm, dm_in uint8 u8Step);

static void yw__kvm_unsub_portal(dm_io yw_linux_kvm_t *pstKvm)
{
  if ((NULL != pstKvm) && (NULL != pstKvm->pstBus) && (0u != pstKvm->uPortalRespSubId))
  {
    g_dbus_connection_signal_unsubscribe(pstKvm->pstBus, pstKvm->uPortalRespSubId);
    pstKvm->uPortalRespSubId = 0u;
  }
}

static void yw__kvm_close_portal_path(dm_io GDBusConnection *pstBus, dm_in const char *pcSessPath)
{
  if ((NULL != pstBus) && (NULL != pcSessPath) && ('\0' != pcSessPath[0]))
  {
    g_dbus_connection_call(pstBus, "org.freedesktop.portal.Desktop", pcSessPath,
                           "org.freedesktop.portal.Session", "Close", NULL, NULL,
                           G_DBUS_CALL_FLAGS_NO_AUTO_START, YW__KVM_DBUS_TIMEOUT_MS, NULL, NULL,
                           NULL);
  }
}

static void yw__kvm_abort_open(dm_io yw_linux_kvm_t *pstKvm, dm_in bool_t bClosePortalSess)
{
  if (NULL == pstKvm) { return; }
  yw__kvm_unsub_portal(pstKvm);
  if ((DM_TRUE == bClosePortalSess) && (DM_TRUE == pstKvm->bPortalSessCreated))
  {
    yw__kvm_close_portal_path(pstKvm->pstBus, pstKvm->acSessionPath);
  }
  pstKvm->acSessionPath[0] = '\0';
  pstKvm->bPortalSessCreated = DM_FALSE;
  pstKvm->bOpenInFlight = DM_FALSE;
  pstKvm->stStatus.eInjectBackend = YW_LINUX_KVM_BACKEND_NONE;
  pstKvm->stStatus.bInjectReady = DM_FALSE;
  yw__kvm_format_guidance(&pstKvm->stStatus);
}

static void yw__kvm_finish_open_ok(dm_io yw_linux_kvm_t *pstKvm,
                                   dm_in yw_linux_kvm_backend_et eBackend)
{
  if (NULL == pstKvm) { return; }
  yw__kvm_unsub_portal(pstKvm);
  pstKvm->bOpenInFlight = DM_FALSE;
  pstKvm->stStatus.eInjectBackend = eBackend;
  pstKvm->stStatus.bInjectReady = DM_TRUE;
  yw__kvm_format_guidance(&pstKvm->stStatus);
  if ((DM_TRUE == pstKvm->bPendingCapsSync) &&
      (YW_LINUX_KVM_MODE_CONTROLLED == pstKvm->stFsm.eMode))
  {
    bool_t bNeedToggle = DM_FALSE;
    pstKvm->bPendingCapsSync = DM_FALSE;
    yw_linux_kvm_caps_sync_enter(&pstKvm->stFsm.stCaps, pstKvm->u32PendingRemoteMods, &bNeedToggle);
    if (DM_TRUE == bNeedToggle)
    {
      (void)yw__kvm_inject_key_evdev(pstKvm, (uint16)KEY_CAPSLOCK, 0xFFE5u, DM_TRUE);
      (void)yw__kvm_inject_key_evdev(pstKvm, (uint16)KEY_CAPSLOCK, 0xFFE5u, DM_FALSE);
    }
  }
}

static bool_t yw__kvm_build_portal_req_path(dm_io GDBusConnection *pstBus, dm_in const char *pcTok,
                                            dm_out char *pcOut, dm_in size_t uCap)
{
  const char *pcUnique = (NULL != pstBus) ? g_dbus_connection_get_unique_name(pstBus) : NULL;
  char acSender[128];
  size_t uI = 0u;
  size_t uO = 0u;
  int iWr = 0;

  if ((NULL == pcUnique) || ('\0' == pcUnique[0]) || (NULL == pcTok) || (NULL == pcOut) ||
      (uCap < 64u)) { return DM_FALSE; }
  if (':' == pcUnique[0]) { uI = 1u; }
  while (('\0' != pcUnique[uI]) && ((uO + 1u) < sizeof(acSender)))
  {
    if ('.' == pcUnique[uI]) { acSender[uO++] = '_'; }
    else { acSender[uO++] = pcUnique[uI]; }
    uI++;
  }
  acSender[uO] = '\0';
  iWr = snprintf(pcOut, uCap, "/org/freedesktop/portal/desktop/request/%s/%s", acSender, pcTok);
  return ((iWr > 0) && ((size_t)iWr < uCap)) ? DM_TRUE : DM_FALSE;
}

static void yw__kvm_on_portal_response(dm_io GDBusConnection *pstConn, dm_in const gchar *pcSender,
                                       dm_in const gchar *pcObjPath, dm_in const gchar *pcIface,
                                       dm_in const gchar *pcSig, dm_io GVariant *pstParams,
                                       dm_io gpointer pvUser)
{
  yw__kvm_call_ctx_st *pstCtx = (yw__kvm_call_ctx_st *)pvUser;
  yw_linux_kvm_t *pstKvm = yw__kvm_ctx_live(pstCtx);
  uint8 u8Step = 0u;
  guint32 u32Resp = 1u;
  GVariant *pstDict = NULL;

  (void)pstConn;
  (void)pcSender;
  (void)pcObjPath;
  (void)pcIface;
  (void)pcSig;
  if (NULL == pstKvm) { return; }
  u8Step = pstCtx->u8Step;
  yw__kvm_unsub_portal(pstKvm); /* releases pstCtx via GDestroyNotify */
  if ((NULL == pstParams) || !g_variant_is_of_type(pstParams, G_VARIANT_TYPE("(ua{sv})")))
  {
    yw__kvm_abort_open(pstKvm, DM_TRUE);
    return;
  }
  g_variant_get(pstParams, "(u@a{sv})", &u32Resp, &pstDict);
  if (0u != u32Resp)
  {
    if (NULL != pstDict) { g_variant_unref(pstDict); }
    yw__kvm_abort_open(pstKvm, DM_TRUE);
    return;
  }
  if (1u == u8Step)
  {
    const char *pcSess = NULL;
    if ((NULL != pstDict) &&
        (g_variant_lookup(pstDict, "session_handle", "&s", &pcSess) ||
         g_variant_lookup(pstDict, "session_handle", "&o", &pcSess)) &&
        (NULL != pcSess) && ('\0' != pcSess[0]))
    {
      (void)snprintf(pstKvm->acSessionPath, sizeof(pstKvm->acSessionPath), "%s", pcSess);
      pstKvm->bPortalSessCreated = DM_TRUE;
    }
    if (NULL != pstDict) { g_variant_unref(pstDict); }
    if (DM_FALSE == pstKvm->bPortalSessCreated) { yw__kvm_abort_open(pstKvm, DM_FALSE); return; }
    yw__kvm_portal_send_step(pstKvm, 2u);
    return;
  }
  if (NULL != pstDict) { g_variant_unref(pstDict); }
  if (2u == u8Step) { yw__kvm_portal_send_step(pstKvm, 3u); }
  else if (3u == u8Step) { yw__kvm_finish_open_ok(pstKvm, YW_LINUX_KVM_BACKEND_PORTAL); }
}

static void yw__kvm_on_portal_call_done(dm_io GObject *pstSrc, dm_io GAsyncResult *pstRes,
                                        dm_io gpointer pvUser)
{
  yw__kvm_call_ctx_st *pstCtx = (yw__kvm_call_ctx_st *)pvUser;
  yw_linux_kvm_t *pstKvm = yw__kvm_ctx_live(pstCtx);
  GError *pstErr = NULL;
  GVariant *pstRet = g_dbus_connection_call_finish(G_DBUS_CONNECTION(pstSrc), pstRes, &pstErr);

  if (NULL != pstErr) { g_error_free(pstErr); }
  if (NULL != pstRet) { g_variant_unref(pstRet); }
  if ((NULL != pstKvm) && (NULL == pstRet)) { yw__kvm_abort_open(pstKvm, DM_TRUE); }
  yw__kvm_ctx_free(pstCtx);
}

static void yw__kvm_portal_send_step(dm_io yw_linux_kvm_t *pstKvm, dm_in uint8 u8Step)
{
  char acHandleTok[64];
  char acReqPath[256];
  GVariantBuilder stOpts;
  yw__kvm_call_ctx_st *pstSubCtx = NULL;
  yw__kvm_call_ctx_st *pstCallCtx = NULL;
  const char *pcMethod = NULL;
  GVariant *pstArgs = NULL;

  if ((NULL == pstKvm) || (NULL == pstKvm->pstBus) ||
      ((u8Step > 1u) && ('\0' == pstKvm->acSessionPath[0])))
  {
    yw__kvm_abort_open(pstKvm, (u8Step > 1u) ? DM_TRUE : DM_FALSE);
    return;
  }
  (void)snprintf(acHandleTok, sizeof(acHandleTok), "yw_kvm_%lu_%u_%u", (unsigned long)getpid(),
                 (unsigned int)pstKvm->u32OpenGen, (unsigned int)u8Step);
  if (DM_FALSE ==
      yw__kvm_build_portal_req_path(pstKvm->pstBus, acHandleTok, acReqPath, sizeof(acReqPath)))
  {
    yw__kvm_abort_open(pstKvm, (u8Step > 1u) ? DM_TRUE : DM_FALSE);
    return;
  }
  yw__kvm_unsub_portal(pstKvm);
  pstSubCtx = yw__kvm_ctx_new(pstKvm, u8Step);
  pstCallCtx = yw__kvm_ctx_new(pstKvm, u8Step);
  if ((NULL == pstSubCtx) || (NULL == pstCallCtx))
  {
    yw__kvm_ctx_free(pstSubCtx);
    yw__kvm_ctx_free(pstCallCtx);
    yw__kvm_abort_open(pstKvm, (u8Step > 1u) ? DM_TRUE : DM_FALSE);
    return;
  }
  pstKvm->uPortalRespSubId = g_dbus_connection_signal_subscribe(
      pstKvm->pstBus, "org.freedesktop.portal.Desktop", "org.freedesktop.portal.Request",
      "Response", acReqPath, NULL, G_DBUS_SIGNAL_FLAGS_NONE, yw__kvm_on_portal_response, pstSubCtx,
      yw__kvm_ctx_free);
  if (0u == pstKvm->uPortalRespSubId)
  {
    yw__kvm_ctx_free(pstSubCtx);
    yw__kvm_ctx_free(pstCallCtx);
    yw__kvm_abort_open(pstKvm, (u8Step > 1u) ? DM_TRUE : DM_FALSE);
    return;
  }
  g_variant_builder_init(&stOpts, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add(&stOpts, "{sv}", "handle_token", g_variant_new_string(acHandleTok));
  if (1u == u8Step)
  {
    char acSessTok[64];
    (void)snprintf(acSessTok, sizeof(acSessTok), "yw_kvm_s_%lu_%u", (unsigned long)getpid(),
                   (unsigned int)pstKvm->u32OpenGen);
    g_variant_builder_add(&stOpts, "{sv}", "session_handle_token", g_variant_new_string(acSessTok));
    pcMethod = "CreateSession";
    pstArgs = g_variant_new("(a{sv})", &stOpts);
  }
  else if (2u == u8Step)
  {
    g_variant_builder_add(&stOpts, "{sv}", "types",
                          g_variant_new_uint32(YW__KVM_PORTAL_DEV_KBD_PTR));
    pcMethod = "SelectDevices";
    pstArgs = g_variant_new("(oa{sv})", pstKvm->acSessionPath, &stOpts);
  }
  else
  {
    pcMethod = "Start";
    pstArgs = g_variant_new("(osa{sv})", pstKvm->acSessionPath, "", &stOpts);
  }
  g_dbus_connection_call(pstKvm->pstBus, "org.freedesktop.portal.Desktop",
                         "/org/freedesktop/portal/desktop", "org.freedesktop.portal.RemoteDesktop",
                         pcMethod, pstArgs, G_VARIANT_TYPE("(o)"), G_DBUS_CALL_FLAGS_NO_AUTO_START,
                         YW__KVM_DBUS_TIMEOUT_MS, pstKvm->pstBusCancel, yw__kvm_on_portal_call_done,
                         pstCallCtx);
}

static void yw__kvm_on_mutter_start_done(dm_io GObject *pstSrc, dm_io GAsyncResult *pstRes,
                                         dm_io gpointer pvUser)
{
  yw__kvm_call_ctx_st *pstCtx = (yw__kvm_call_ctx_st *)pvUser;
  yw_linux_kvm_t *pstKvm = yw__kvm_ctx_live(pstCtx);
  GError *pstErr = NULL;
  GVariant *pstRet = g_dbus_connection_call_finish(G_DBUS_CONNECTION(pstSrc), pstRes, &pstErr);

  if (NULL != pstRet) { g_variant_unref(pstRet); }
  if (NULL != pstKvm)
  {
    if (NULL == pstErr) { yw__kvm_finish_open_ok(pstKvm, YW_LINUX_KVM_BACKEND_MUTTER); }
    else
    {
      pstKvm->acSessionPath[0] = '\0';
      yw__kvm_portal_send_step(pstKvm, 1u);
    }
  }
  if (NULL != pstErr) { g_error_free(pstErr); }
  yw__kvm_ctx_free(pstCtx);
}

static void yw__kvm_on_mutter_create_done(dm_io GObject *pstSrc, dm_io GAsyncResult *pstRes,
                                          dm_io gpointer pvUser)
{
  yw__kvm_call_ctx_st *pstCtx = (yw__kvm_call_ctx_st *)pvUser;
  yw_linux_kvm_t *pstKvm = yw__kvm_ctx_live(pstCtx);
  GError *pstErr = NULL;
  GVariant *pstRet = g_dbus_connection_call_finish(G_DBUS_CONNECTION(pstSrc), pstRes, &pstErr);

  if (NULL != pstErr) { g_error_free(pstErr); }
  if (NULL == pstKvm)
  {
    if (NULL != pstRet) { g_variant_unref(pstRet); }
    yw__kvm_ctx_free(pstCtx);
    return;
  }
  if (NULL != pstRet)
  {
    const char *pcPath = NULL;
    g_variant_get(pstRet, "(&o)", &pcPath);
    (void)snprintf(pstKvm->acSessionPath, sizeof(pstKvm->acSessionPath), "%s",
                   (NULL != pcPath) ? pcPath : "");
    g_variant_unref(pstRet);
  }
  if ('\0' != pstKvm->acSessionPath[0])
  {
    yw__kvm_call_ctx_st *pstNext = yw__kvm_ctx_new(pstKvm, 0u);
    if (NULL != pstNext)
    {
      g_dbus_connection_call(pstKvm->pstBus, "org.gnome.Mutter.RemoteDesktop",
                             pstKvm->acSessionPath, "org.gnome.Mutter.RemoteDesktop.Session",
                             "Start", NULL, NULL, G_DBUS_CALL_FLAGS_NO_AUTO_START,
                             YW__KVM_DBUS_TIMEOUT_MS, pstKvm->pstBusCancel,
                             yw__kvm_on_mutter_start_done, pstNext);
      yw__kvm_ctx_free(pstCtx);
      return;
    }
    pstKvm->acSessionPath[0] = '\0';
  }
  yw__kvm_portal_send_step(pstKvm, 1u);
  yw__kvm_ctx_free(pstCtx);
}

static void yw__kvm_begin_mutter_async(dm_io yw_linux_kvm_t *pstKvm)
{
  yw__kvm_call_ctx_st *pstCtx = NULL;

  if ((NULL == pstKvm) || (NULL == pstKvm->pstBus)) { yw__kvm_abort_open(pstKvm, DM_FALSE); return; }
  pstCtx = yw__kvm_ctx_new(pstKvm, 0u);
  if (NULL == pstCtx) { yw__kvm_abort_open(pstKvm, DM_FALSE); return; }
  g_dbus_connection_call(pstKvm->pstBus, "org.gnome.Mutter.RemoteDesktop",
                         "/org/gnome/Mutter/RemoteDesktop", "org.gnome.Mutter.RemoteDesktop",
                         "CreateSession", NULL, G_VARIANT_TYPE("(o)"),
                         G_DBUS_CALL_FLAGS_NO_AUTO_START, YW__KVM_DBUS_TIMEOUT_MS,
                         pstKvm->pstBusCancel, yw__kvm_on_mutter_create_done, pstCtx);
}

static void yw__kvm_on_bus_ready(dm_io GObject *pstSrc, dm_io GAsyncResult *pstRes,
                                 dm_io gpointer pvUser)
{
  yw__kvm_call_ctx_st *pstCtx = (yw__kvm_call_ctx_st *)pvUser;
  yw_linux_kvm_t *pstKvm = yw__kvm_ctx_live(pstCtx);
  GError *pstErr = NULL;
  GDBusConnection *pstBus = g_bus_get_finish(pstRes, &pstErr);

  (void)pstSrc;
  if (NULL != pstErr) { g_error_free(pstErr); }
  if (NULL == pstKvm)
  {
    if (NULL != pstBus) { g_object_unref(pstBus); }
    yw__kvm_ctx_free(pstCtx);
    return;
  }
  if (NULL == pstBus) { yw__kvm_abort_open(pstKvm, DM_FALSE); yw__kvm_ctx_free(pstCtx); return; }
  if (NULL != pstKvm->pstBus) { g_object_unref(pstBus); }
  else { pstKvm->pstBus = pstBus; }
  yw__kvm_begin_mutter_async(pstKvm);
  yw__kvm_ctx_free(pstCtx);
}

int yw_linux_kvm_open_inject_session(dm_io yw_linux_kvm_t *pstKvm)
{
  if (NULL == pstKvm) { return -1; }
  if (DM_TRUE == pstKvm->stStatus.bInjectReady) { return 0; }
  if (DM_TRUE == pstKvm->bOpenInFlight) { return -1; }
  if (NULL == pstKvm->pstBusCancel) { pstKvm->pstBusCancel = g_cancellable_new(); }
  pstKvm->bOpenInFlight = DM_TRUE;
  pstKvm->bPortalSessCreated = DM_FALSE;
  pstKvm->u32OpenGen++;
  if (NULL == pstKvm->pstBus)
  {
    yw__kvm_call_ctx_st *pstCtx = yw__kvm_ctx_new(pstKvm, 0u);
    if (NULL == pstCtx) { pstKvm->bOpenInFlight = DM_FALSE; return -1; }
    g_bus_get(G_BUS_TYPE_SESSION, pstKvm->pstBusCancel, yw__kvm_on_bus_ready, pstCtx);
    return -1;
  }
  yw__kvm_begin_mutter_async(pstKvm);
  return -1;
}

void yw_linux_kvm_close_inject_session(dm_io yw_linux_kvm_t *pstKvm)
{
  if (NULL == pstKvm) { return; }
  pstKvm->u32OpenGen++;
  if (NULL != pstKvm->pstBusCancel)
  {
    g_cancellable_cancel(pstKvm->pstBusCancel);
    g_object_unref(pstKvm->pstBusCancel);
    pstKvm->pstBusCancel = NULL;
  }
  yw__kvm_unsub_portal(pstKvm);
  if ((NULL != pstKvm->pstBus) && ('\0' != pstKvm->acSessionPath[0]))
  {
    if (YW_LINUX_KVM_BACKEND_MUTTER == pstKvm->stStatus.eInjectBackend)
    {
      g_dbus_connection_call(pstKvm->pstBus, "org.gnome.Mutter.RemoteDesktop",
                             pstKvm->acSessionPath, "org.gnome.Mutter.RemoteDesktop.Session",
                             "Stop", NULL, NULL, G_DBUS_CALL_FLAGS_NO_AUTO_START,
                             YW__KVM_DBUS_TIMEOUT_MS, NULL, NULL, NULL);
    }
    else if ((YW_LINUX_KVM_BACKEND_PORTAL == pstKvm->stStatus.eInjectBackend) ||
             (DM_TRUE == pstKvm->bPortalSessCreated))
    {
      yw__kvm_close_portal_path(pstKvm->pstBus, pstKvm->acSessionPath);
    }
  }
  pstKvm->acSessionPath[0] = '\0';
  pstKvm->bOpenInFlight = DM_FALSE;
  pstKvm->bPortalSessCreated = DM_FALSE;
  pstKvm->bPendingCapsSync = DM_FALSE;
  pstKvm->stStatus.eInjectBackend = YW_LINUX_KVM_BACKEND_NONE;
  pstKvm->stStatus.bInjectReady = DM_FALSE;
  yw__kvm_format_guidance(&pstKvm->stStatus);
}

static void yw__kvm_dbus_fire(dm_io yw_linux_kvm_t *pstKvm, dm_in const char *pcMethod,
                              dm_io GVariant *pstParams)
{
  const char *pcBus = (YW_LINUX_KVM_BACKEND_MUTTER == pstKvm->stStatus.eInjectBackend)
                          ? "org.gnome.Mutter.RemoteDesktop"
                          : "org.freedesktop.portal.Desktop";
  const char *pcObj = (YW_LINUX_KVM_BACKEND_MUTTER == pstKvm->stStatus.eInjectBackend)
                          ? pstKvm->acSessionPath
                          : "/org/freedesktop/portal/desktop";
  const char *pcIface = (YW_LINUX_KVM_BACKEND_MUTTER == pstKvm->stStatus.eInjectBackend)
                            ? "org.gnome.Mutter.RemoteDesktop.Session"
                            : "org.freedesktop.portal.RemoteDesktop";

  if ((NULL == pstKvm->pstBus) || (NULL == pstParams)) { return; }
  g_dbus_connection_call(pstKvm->pstBus, pcBus, pcObj, pcIface, pcMethod, pstParams, NULL,
                         G_DBUS_CALL_FLAGS_NO_AUTO_START, 500, NULL, NULL, NULL);
}

static int yw__kvm_inject_key_evdev(dm_io yw_linux_kvm_t *pstKvm, dm_in uint16 u16Evdev,
                                    dm_in uint32 u32Keysym, dm_in bool_t bPressed)
{
  if (YW_LINUX_KVM_BACKEND_MUTTER == pstKvm->stStatus.eInjectBackend)
  {
    if (0u != u16Evdev)
    {
      yw__kvm_dbus_fire(pstKvm, "NotifyKeyboardKeycode",
                        g_variant_new("(ub)", (guint32)u16Evdev, bPressed ? TRUE : FALSE));
      return 0;
    }
    if (0u != u32Keysym)
    {
      yw__kvm_dbus_fire(pstKvm, "NotifyKeyboardKeysym",
                        g_variant_new("(ub)", (guint32)u32Keysym, bPressed ? TRUE : FALSE));
      return 0;
    }
    return -1;
  }
  if (YW_LINUX_KVM_BACKEND_PORTAL == pstKvm->stStatus.eInjectBackend)
  {
    GVariantBuilder stOpts;
    g_variant_builder_init(&stOpts, G_VARIANT_TYPE_VARDICT);
    if (0u != u16Evdev)
    {
      yw__kvm_dbus_fire(pstKvm, "NotifyKeyboardKeycode",
                        g_variant_new("(oa{sv}iu)", pstKvm->acSessionPath, &stOpts,
                                      (gint32)u16Evdev, bPressed ? 1u : 0u));
      return 0;
    }
    if (0u != u32Keysym)
    {
      yw__kvm_dbus_fire(pstKvm, "NotifyKeyboardKeysym",
                        g_variant_new("(oa{sv}iu)", pstKvm->acSessionPath, &stOpts,
                                      (gint32)u32Keysym, bPressed ? 1u : 0u));
      return 0;
    }
    g_variant_builder_clear(&stOpts);
  }
  return -1;
}

static void yw__kvm_inject_axis(dm_io yw_linux_kvm_t *pstKvm, dm_in uint32 u32Axis,
                                dm_in int32 i32Steps)
{
  if (0 == i32Steps) { return; }
  if (YW_LINUX_KVM_BACKEND_MUTTER == pstKvm->stStatus.eInjectBackend)
  {
    yw__kvm_dbus_fire(pstKvm, "NotifyPointerAxisDiscrete",
                      g_variant_new("(ui)", (guint32)u32Axis, (gint32)i32Steps));
  }
  else
  {
    GVariantBuilder stOpts;
    g_variant_builder_init(&stOpts, G_VARIANT_TYPE_VARDICT);
    yw__kvm_dbus_fire(pstKvm, "NotifyPointerAxisDiscrete",
                      g_variant_new("(oa{sv}ui)", pstKvm->acSessionPath, &stOpts, (guint32)u32Axis,
                                    (gint32)i32Steps));
  }
}

int yw_linux_kvm_inject_event(dm_io yw_linux_kvm_t *pstKvm, dm_in const yw_linux_kvm_ev_st *pstEv)
{
  if ((NULL == pstKvm) || (NULL == pstEv) || (DM_FALSE == pstKvm->stStatus.bInjectReady)) { return -1; }
  if ((YW_LINUX_KVM_EV_MOVE_REL == pstEv->u8Kind) || (YW_LINUX_KVM_EV_MOVE_ABS == pstEv->u8Kind))
  {
    double dDx = (YW_LINUX_KVM_EV_MOVE_REL == pstEv->u8Kind)
                     ? (double)pstEv->i32Dx : (double)(pstEv->i32X - pstKvm->stFsm.i32InjX);
    double dDy = (YW_LINUX_KVM_EV_MOVE_REL == pstEv->u8Kind)
                     ? (double)pstEv->i32Dy : (double)(pstEv->i32Y - pstKvm->stFsm.i32InjY);
    if (YW_LINUX_KVM_EV_MOVE_ABS == pstEv->u8Kind) { pstKvm->stFsm.i32InjX = pstEv->i32X; pstKvm->stFsm.i32InjY = pstEv->i32Y; }
    else { pstKvm->stFsm.i32InjX += pstEv->i32Dx; pstKvm->stFsm.i32InjY += pstEv->i32Dy; }
    if (YW_LINUX_KVM_BACKEND_MUTTER == pstKvm->stStatus.eInjectBackend)
    {
      yw__kvm_dbus_fire(pstKvm, "NotifyPointerMotionRelative", g_variant_new("(dd)", dDx, dDy));
    }
    else
    {
      GVariantBuilder stOpts;
      g_variant_builder_init(&stOpts, G_VARIANT_TYPE_VARDICT);
      yw__kvm_dbus_fire(pstKvm, "NotifyPointerMotion",
                        g_variant_new("(oa{sv}dd)", pstKvm->acSessionPath, &stOpts, dDx, dDy));
    }
    return 0;
  }
  if (YW_LINUX_KVM_EV_BTN == pstEv->u8Kind)
  {
    uint32 u32EvBtn = yw_linux_kvm_btn_to_evdev(pstEv->u16Btn);
    bool_t bDown = (0u == pstEv->u8Up) ? DM_TRUE : DM_FALSE;
    if (0u == u32EvBtn) { return -1; }
    yw_linux_kvm_fsm_track_inj_btn(&pstKvm->stFsm, pstEv->u16Btn,
                                   (DM_TRUE == bDown) ? DM_FALSE : DM_TRUE);
    if (YW_LINUX_KVM_BACKEND_MUTTER == pstKvm->stStatus.eInjectBackend)
    {
      yw__kvm_dbus_fire(pstKvm, "NotifyPointerButton",
                        g_variant_new("(ib)", (gint32)u32EvBtn, bDown ? TRUE : FALSE));
    }
    else
    {
      GVariantBuilder stOpts;
      g_variant_builder_init(&stOpts, G_VARIANT_TYPE_VARDICT);
      yw__kvm_dbus_fire(pstKvm, "NotifyPointerButton",
                        g_variant_new("(oa{sv}iu)", pstKvm->acSessionPath, &stOpts,
                                      (gint32)u32EvBtn, bDown ? 1u : 0u));
    }
    return 0;
  }
  if (YW_LINUX_KVM_EV_WHEEL == pstEv->u8Kind)
  {
    int32 iStepsY = (0 != pstEv->i32Y) ? (-(pstEv->i32Y / 120)) : 0;
    int32 iStepsX = (0 != pstEv->i32X) ? (pstEv->i32X / 120) : 0;
    if ((0 == iStepsY) && (0 != pstEv->i32Y)) { iStepsY = (pstEv->i32Y > 0) ? -1 : 1; }
    if ((0 == iStepsX) && (0 != pstEv->i32X)) { iStepsX = (pstEv->i32X > 0) ? 1 : -1; }
    yw__kvm_inject_axis(pstKvm, 0u, iStepsY);
    yw__kvm_inject_axis(pstKvm, 1u, iStepsX);
    return 0;
  }
  if (YW_LINUX_KVM_EV_KEY == pstEv->u8Kind)
  {
    uint16 u16Evdev = (0u != pstEv->u16Evdev) ? pstEv->u16Evdev : yw_linux_kvm_vk_to_evdev(pstEv->u32Vk);
    uint32 u32Vk = (0u != pstEv->u32Vk) ? pstEv->u32Vk : yw_linux_kvm_evdev_to_vk(u16Evdev);
    uint32 u32Sym = yw_linux_kvm_vk_to_keysym(u32Vk, pstEv->u32Mods);
    bool_t bDown = (0u == pstEv->u8Up) ? DM_TRUE : DM_FALSE;

    yw_linux_kvm_fsm_track_inj_key(&pstKvm->stFsm, u32Vk, (DM_TRUE == bDown) ? DM_FALSE : DM_TRUE);
    if ((uint16)KEY_CAPSLOCK == u16Evdev)
    {
      yw_linux_kvm_caps_on_key(&pstKvm->stFsm.stCaps, u16Evdev,
                               (DM_TRUE == bDown) ? DM_FALSE : DM_TRUE, DM_FALSE);
    }
    return yw__kvm_inject_key_evdev(pstKvm, u16Evdev, u32Sym, bDown);
  }
  return -1;
}

static void yw__kvm_release_injected(dm_io yw_linux_kvm_t *pstKvm,
                                     dm_in const yw_linux_kvm_act_st *pstAct)
{
  uint32 uI = 0u;
  uint16 uBtn = 0u;

  if ((NULL == pstKvm) || (NULL == pstAct) || (DM_FALSE == pstKvm->stStatus.bInjectReady)) { return; }
  for (uI = 0u; uI < pstAct->u32ReleaseCnt; uI++)
  {
    uint16 u16Ev = yw_linux_kvm_vk_to_evdev(pstAct->au32ReleaseVks[uI]);
    uint32 u32Sym = yw_linux_kvm_vk_to_keysym(pstAct->au32ReleaseVks[uI], 0u);
    (void)yw__kvm_inject_key_evdev(pstKvm, u16Ev, u32Sym, DM_FALSE);
  }
  for (uBtn = 0u; uBtn < YW_LINUX_KVM_BTN_MAX; uBtn++)
  {
    if (0u != (pstAct->u16ReleaseBtns & (uint16)(1u << uBtn)))
    {
      yw_linux_kvm_ev_st stRel;
      memset(&stRel, 0, sizeof(stRel));
      stRel.u8Kind = (uint8)YW_LINUX_KVM_EV_BTN;
      stRel.u8Up = 1u;
      stRel.u16Btn = uBtn;
      (void)yw_linux_kvm_inject_event(pstKvm, &stRel);
    }
  }
}

yw_linux_kvm_t *yw_linux_kvm_create(dm_in const yw_linux_kvm_ops_st *pstOps,
                                    dm_in const char *pcInputDir, dm_in bool_t bAttachLoop)
{
  yw_linux_kvm_t *pstKvm = (yw_linux_kvm_t *)calloc(1u, sizeof(*pstKvm));
  size_t uI = 0u;

  if (NULL == pstKvm) { return NULL; }
  pstKvm->pstBox = yw__kvm_box_new(pstKvm);
  if (NULL == pstKvm->pstBox) { free(pstKvm); return NULL; }
  if (NULL != pstOps) { pstKvm->stOps = *pstOps; }
  pstKvm->bAttachLoop = bAttachLoop;
  (void)snprintf(pstKvm->acInputDir, sizeof(pstKvm->acInputDir), "%s",
                 ((NULL != pcInputDir) && ('\0' != pcInputDir[0])) ? pcInputDir : "/dev/input");
  for (uI = 0u; uI < YW_LINUX_KVM_MAX_DEVS; uI++) { pstKvm->astDevs[uI].iFd = -1; }
  yw_linux_kvm_fsm_init(&pstKvm->stFsm, NULL);
  yw__kvm_format_guidance(&pstKvm->stStatus);
  return pstKvm;
}

void yw_linux_kvm_destroy(dm_io yw_linux_kvm_t *pstKvm)
{
  if (NULL == pstKvm) { return; }
  if (NULL != pstKvm->pstBox)
  {
    pstKvm->pstBox->bDead = DM_TRUE;
    pstKvm->pstBox->pstOwner = NULL;
  }
  yw_linux_kvm_on_remote_leave(pstKvm);
  yw__kvm_close_evdev(pstKvm);
  yw_linux_kvm_close_inject_session(pstKvm);
  if (NULL != pstKvm->pstBus) { g_object_unref(pstKvm->pstBus); pstKvm->pstBus = NULL; }
  yw__kvm_box_unref(pstKvm->pstBox);
  pstKvm->pstBox = NULL;
  free(pstKvm);
}

void yw_linux_kvm_set_opts(dm_io yw_linux_kvm_t *pstKvm, dm_in bool_t bKm, dm_in bool_t bTakeBack,
                           dm_in bool_t bEdgeGuard)
{
  bool_t bPrevKm = DM_FALSE;
  if (NULL == pstKvm) { return; }
  bPrevKm = pstKvm->stFsm.bKmEnabled;
  yw_linux_kvm_fsm_set_opts(&pstKvm->stFsm, bKm, bTakeBack, bEdgeGuard);
  if ((DM_TRUE == pstKvm->bOptsApplied) && (bPrevKm == bKm)) { return; }
  pstKvm->bOptsApplied = DM_TRUE;
  if (DM_TRUE == bKm) { yw__kvm_open_evdev(pstKvm); }
  else { yw__kvm_close_evdev(pstKvm); yw_linux_kvm_close_inject_session(pstKvm); }
}

void yw_linux_kvm_set_display(dm_io yw_linux_kvm_t *pstKvm,
                              dm_in const yw_linux_kvm_rect_st *pstDisp)
{
  if ((NULL != pstKvm) && (NULL != pstDisp)) { pstKvm->stFsm.stDisp = *pstDisp; }
}

void yw_linux_kvm_set_neighbor(dm_io yw_linux_kvm_t *pstKvm, dm_in yw_linux_kvm_edge_et eEdge,
                               dm_in const char *pcPeerId)
{
  if (NULL != pstKvm) { yw_linux_kvm_fsm_set_neighbor(&pstKvm->stFsm, eEdge, pcPeerId); }
}

void yw_linux_kvm_on_remote_enter(dm_io yw_linux_kvm_t *pstKvm, dm_in const char *pcPeerId,
                                  dm_in int32 i32X, dm_in int32 i32Y, dm_in uint32 u32RemoteMods)
{
  bool_t bNeedCapsToggle = DM_FALSE;
  if (NULL == pstKvm) { return; }
  yw_linux_kvm_fsm_on_remote_enter(&pstKvm->stFsm, pcPeerId, i32X, i32Y);
  if (0 == yw_linux_kvm_open_inject_session(pstKvm))
  {
    pstKvm->bPendingCapsSync = DM_FALSE;
    yw_linux_kvm_caps_sync_enter(&pstKvm->stFsm.stCaps, u32RemoteMods, &bNeedCapsToggle);
    if (DM_TRUE == bNeedCapsToggle)
    {
      (void)yw__kvm_inject_key_evdev(pstKvm, (uint16)KEY_CAPSLOCK, 0xFFE5u, DM_TRUE);
      (void)yw__kvm_inject_key_evdev(pstKvm, (uint16)KEY_CAPSLOCK, 0xFFE5u, DM_FALSE);
    }
  }
  else
  {
    pstKvm->bPendingCapsSync = DM_TRUE;
    pstKvm->u32PendingRemoteMods = u32RemoteMods;
  }
}

void yw_linux_kvm_on_remote_leave(dm_io yw_linux_kvm_t *pstKvm)
{
  yw_linux_kvm_act_st stAct;
  if (NULL == pstKvm) { return; }
  pstKvm->bPendingCapsSync = DM_FALSE;
  yw_linux_kvm_fsm_on_remote_leave(&pstKvm->stFsm, &stAct);
  yw__kvm_release_injected(pstKvm, &stAct);
}

void yw_linux_kvm_get_status(dm_in const yw_linux_kvm_t *pstKvm,
                             dm_out yw_linux_kvm_status_st *pstOut)
{
  if ((NULL != pstKvm) && (NULL != pstOut)) { *pstOut = pstKvm->stStatus; }
}
