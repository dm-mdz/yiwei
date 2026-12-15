/**
 ******************************************************************************
 * @file    yw_plat_share_input_mac.m
 * @brief   macOS 纯 CoreGraphics/Carbon 键鼠权限、多屏、CGEventTap 钩子与注入实现（0 AppKit）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.plat.share_in.mac"
#include "yw_plat_share_input.h"
#include <dm.h>
#include <dm/mem.h>
#include <ApplicationServices/ApplicationServices.h>
#include <Carbon/Carbon.h>
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <IOKit/hidsystem/IOLLEvent.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#define YW__MAC_INJ_MAGIC 0x59575348LL

typedef int (*yw__cgs_main_conn_fn)(void);
typedef CGError (*yw__cgs_set_conn_prop_fn)(int iCid, int iTargetCid, CFStringRef pKey,
                                            CFTypeRef pVal);

static pthread_mutex_t g_stMacCurLk = PTHREAD_MUTEX_INITIALIZER;
static bool_t g_bMacCurHidden = DM_FALSE;
static bool_t g_bMacCurAtexit = DM_FALSE;
static bool_t g_bMacBgCurInit = DM_FALSE;
static pthread_mutex_t g_stMacInjLk = PTHREAD_MUTEX_INITIALIZER;
static uint8 g_u8MacInjModMask = 0u;
static bool_t g_bMacInjCapsOn = DM_FALSE;
static CGEventSourceRef g_pMacInjSrc = NULL;

static void yw__mac_enable_bg_cursor(void)
{
  void *pMainSym = NULL;
  void *pPropSym = NULL;
  yw__cgs_main_conn_fn pfMain = NULL;
  yw__cgs_set_conn_prop_fn pfProp = NULL;
  if (DM_TRUE == g_bMacBgCurInit)
  {
    return;
  }
  g_bMacBgCurInit = DM_TRUE;
  pMainSym = dlsym(RTLD_DEFAULT, "CGSMainConnectionID");
  pPropSym = dlsym(RTLD_DEFAULT, "CGSSetConnectionProperty");
  if ((NULL == pMainSym) || (NULL == pPropSym))
  {
    return;
  }
  memcpy(&pfMain, &pMainSym, sizeof(pfMain));
  memcpy(&pfProp, &pPropSym, sizeof(pfProp));
  if ((NULL != pfMain) && (NULL != pfProp))
  {
    int iCid = pfMain();
    (void)pfProp(iCid, iCid, CFSTR("SetsCursorInBackground"), kCFBooleanTrue);
  }
}

static void yw__mac_cursor_atexit(void)
{
  yw_plat_share_input_set_cursor_hidden(DM_FALSE);
}

void yw_plat_share_input_set_cursor_hidden(dm_in bool_t bHidden)
{
  (void)pthread_mutex_lock(&g_stMacCurLk);
  if ((DM_TRUE == bHidden) && (DM_FALSE == g_bMacCurHidden))
  {
    if (DM_FALSE == g_bMacCurAtexit)
    {
      g_bMacCurAtexit = DM_TRUE;
      (void)atexit(yw__mac_cursor_atexit);
    }
    yw__mac_enable_bg_cursor();
    (void)CGAssociateMouseAndMouseCursorPosition((boolean_t)0);
    (void)CGDisplayHideCursor(kCGNullDirectDisplay);
    g_bMacCurHidden = DM_TRUE;
  }
  else if ((DM_FALSE == bHidden) && (DM_TRUE == g_bMacCurHidden))
  {
    (void)CGDisplayShowCursor(kCGNullDirectDisplay);
    (void)CGAssociateMouseAndMouseCursorPosition((boolean_t)1);
    g_bMacCurHidden = DM_FALSE;
  }
  (void)pthread_mutex_unlock(&g_stMacCurLk);
}

bool_t yw_plat_share_input_cursor_hidden(void)
{
  bool_t bHidden = DM_FALSE;
  (void)pthread_mutex_lock(&g_stMacCurLk);
  bHidden = g_bMacCurHidden;
  (void)pthread_mutex_unlock(&g_stMacCurLk);
  return bHidden;
}

int32 yw_plat_share_win_abs_coord(dm_in int32 i32Pos, dm_in int32 i32Origin, dm_in int32 i32Size)
{
  int64 iRel = 0;
  int64 iMax = 0;
  int64 iAbs = 0;
  if (i32Size <= 1)
  {
    return 0;
  }
  iMax = (int64)i32Size - 1LL;
  iRel = (int64)i32Pos - (int64)i32Origin;
  if (iRel <= 0LL)
  {
    return 0;
  }
  if (iRel >= iMax)
  {
    return 65535;
  }
  iAbs = ((iRel * 65536LL) + 32768LL) / (int64)i32Size;
  if (iAbs < 0LL)
  {
    return 0;
  }
  if (iAbs > 65535LL)
  {
    return 65535;
  }
  return (int32)iAbs;
}

typedef struct yw__mac_vk_pair
{
  uint16 u16Mac;
  uint16 u16Vk;
} yw__mac_vk_pair_st;

static const yw__mac_vk_pair_st g_astMacVkMap[] = {{kVK_ANSI_A, 0x41u},
                                                   {kVK_ANSI_B, 0x42u},
                                                   {kVK_ANSI_C, 0x43u},
                                                   {kVK_ANSI_D, 0x44u},
                                                   {kVK_ANSI_E, 0x45u},
                                                   {kVK_ANSI_F, 0x46u},
                                                   {kVK_ANSI_G, 0x47u},
                                                   {kVK_ANSI_H, 0x48u},
                                                   {kVK_ANSI_I, 0x49u},
                                                   {kVK_ANSI_J, 0x4Au},
                                                   {kVK_ANSI_K, 0x4Bu},
                                                   {kVK_ANSI_L, 0x4Cu},
                                                   {kVK_ANSI_M, 0x4Du},
                                                   {kVK_ANSI_N, 0x4Eu},
                                                   {kVK_ANSI_O, 0x4Fu},
                                                   {kVK_ANSI_P, 0x50u},
                                                   {kVK_ANSI_Q, 0x51u},
                                                   {kVK_ANSI_R, 0x52u},
                                                   {kVK_ANSI_S, 0x53u},
                                                   {kVK_ANSI_T, 0x54u},
                                                   {kVK_ANSI_U, 0x55u},
                                                   {kVK_ANSI_V, 0x56u},
                                                   {kVK_ANSI_W, 0x57u},
                                                   {kVK_ANSI_X, 0x58u},
                                                   {kVK_ANSI_Y, 0x59u},
                                                   {kVK_ANSI_Z, 0x5Au},
                                                   {kVK_ANSI_0, 0x30u},
                                                   {kVK_ANSI_1, 0x31u},
                                                   {kVK_ANSI_2, 0x32u},
                                                   {kVK_ANSI_3, 0x33u},
                                                   {kVK_ANSI_4, 0x34u},
                                                   {kVK_ANSI_5, 0x35u},
                                                   {kVK_ANSI_6, 0x36u},
                                                   {kVK_ANSI_7, 0x37u},
                                                   {kVK_ANSI_8, 0x38u},
                                                   {kVK_ANSI_9, 0x39u},
                                                   {kVK_Return, 0x0Du},
                                                   {kVK_Tab, 0x09u},
                                                   {kVK_Space, 0x20u},
                                                   {kVK_Delete, 0x08u},
                                                   {kVK_ForwardDelete, 0x2Eu},
                                                   {kVK_Escape, 0x1Bu},
                                                   {kVK_LeftArrow, 0x25u},
                                                   {kVK_UpArrow, 0x26u},
                                                   {kVK_RightArrow, 0x27u},
                                                   {kVK_DownArrow, 0x28u},
                                                   {kVK_Home, 0x24u},
                                                   {kVK_End, 0x23u},
                                                   {kVK_PageUp, 0x21u},
                                                   {kVK_PageDown, 0x22u},
                                                   {kVK_ANSI_Minus, 0xBDu},
                                                   {kVK_ANSI_Equal, 0xBBu},
                                                   {kVK_ANSI_LeftBracket, 0xDBu},
                                                   {kVK_ANSI_RightBracket, 0xDDu},
                                                   {kVK_ANSI_Backslash, 0xDCu},
                                                   {kVK_ANSI_Semicolon, 0xBAu},
                                                   {kVK_ANSI_Quote, 0xDEu},
                                                   {kVK_ANSI_Grave, 0xC0u},
                                                   {kVK_ANSI_Comma, 0xBCu},
                                                   {kVK_ANSI_Period, 0xBEu},
                                                   {kVK_ANSI_Slash, 0xBFu},
                                                   {kVK_F1, 0x70u},
                                                   {kVK_F2, 0x71u},
                                                   {kVK_F3, 0x72u},
                                                   {kVK_F4, 0x73u},
                                                   {kVK_F5, 0x74u},
                                                   {kVK_F6, 0x75u},
                                                   {kVK_F7, 0x76u},
                                                   {kVK_F8, 0x77u},
                                                   {kVK_F9, 0x78u},
                                                   {kVK_F10, 0x79u},
                                                   {kVK_F11, 0x7Au},
                                                   {kVK_F12, 0x7Bu},
                                                   {kVK_Shift, 0xA0u},
                                                   {kVK_RightShift, 0xA1u},
                                                   {kVK_Control, 0xA2u},
                                                   {kVK_RightControl, 0xA3u},
                                                   {kVK_Option, 0xA4u},
                                                   {kVK_RightOption, 0xA5u},
                                                   {kVK_Command, 0x5Bu},
                                                   {kVK_RightCommand, 0x5Cu},
                                                   {kVK_CapsLock, 0x14u},
                                                   {kVK_ANSI_Keypad0, 0x60u},
                                                   {kVK_ANSI_Keypad1, 0x61u},
                                                   {kVK_ANSI_Keypad2, 0x62u},
                                                   {kVK_ANSI_Keypad3, 0x63u},
                                                   {kVK_ANSI_Keypad4, 0x64u},
                                                   {kVK_ANSI_Keypad5, 0x65u},
                                                   {kVK_ANSI_Keypad6, 0x66u},
                                                   {kVK_ANSI_Keypad7, 0x67u},
                                                   {kVK_ANSI_Keypad8, 0x68u},
                                                   {kVK_ANSI_Keypad9, 0x69u},
                                                   {kVK_ANSI_KeypadDecimal, 0x6Eu},
                                                   {kVK_ANSI_KeypadMultiply, 0x6Au},
                                                   {kVK_ANSI_KeypadPlus, 0x6Bu},
                                                   {kVK_ANSI_KeypadMinus, 0x6Du},
                                                   {kVK_ANSI_KeypadDivide, 0x6Fu},
                                                   {kVK_ANSI_KeypadEnter, 0x0Du},
                                                   {kVK_ANSI_KeypadClear, 0x90u},
                                                   {kVK_F13, 0x7Cu},
                                                   {kVK_F14, 0x7Du},
                                                   {kVK_F15, 0x7Eu},
                                                   {kVK_F16, 0x7Fu},
                                                   {kVK_F17, 0x80u},
                                                   {kVK_F18, 0x81u},
                                                   {kVK_F19, 0x82u},
                                                   {kVK_F20, 0x83u},
                                                   {kVK_Help, 0x2Du}};

static uint32 yw__mac_code_to_vk(uint32 uMac)
{
  size_t uI = 0u;
  for (uI = 0u; uI < (sizeof(g_astMacVkMap) / sizeof(g_astMacVkMap[0])); uI++)
  {
    if (g_astMacVkMap[uI].u16Mac == uMac)
    {
      return g_astMacVkMap[uI].u16Vk;
    }
  }
  return 0u;
}

static bool_t yw__mac_vk_to_code(uint32 uVk, uint16 *puMac)
{
  size_t uI = 0u;
  if (NULL == puMac)
  {
    return DM_FALSE;
  }
  if ((0x10u == uVk) || (0x11u == uVk) || (0x12u == uVk))
  {
    *puMac = (0x10u == uVk) ? (uint16)kVK_Shift
                            : ((0x11u == uVk) ? (uint16)kVK_Control : (uint16)kVK_Option);
    return DM_TRUE;
  }
  for (uI = 0u; uI < (sizeof(g_astMacVkMap) / sizeof(g_astMacVkMap[0])); uI++)
  {
    if (g_astMacVkMap[uI].u16Vk == uVk)
    {
      *puMac = g_astMacVkMap[uI].u16Mac;
      return DM_TRUE;
    }
  }
  return DM_FALSE;
}

#define YW__MAC_MOD_LCTRL ((uint8)(1u << 0))
#define YW__MAC_MOD_RCTRL ((uint8)(1u << 1))
#define YW__MAC_MOD_LSHIFT ((uint8)(1u << 2))
#define YW__MAC_MOD_RSHIFT ((uint8)(1u << 3))
#define YW__MAC_MOD_LOPT ((uint8)(1u << 4))
#define YW__MAC_MOD_ROPT ((uint8)(1u << 5))
#define YW__MAC_MOD_LCMD ((uint8)(1u << 6))
#define YW__MAC_MOD_RCMD ((uint8)(1u << 7))

typedef struct yw__mac_mod_desc
{
  uint16 u16MacCode;
  uint8 u8Bit;
  CGEventFlags uGenMask;
  CGEventFlags uDevMask;
  CGEventFlags uPeerDevMask;
} yw__mac_mod_desc_st;

/* 释放序：L/R Ctrl -> L/R Opt -> L/R Shift -> L/R Cmd */
static const yw__mac_mod_desc_st g_astMacModDesc[] = {
    {kVK_Control, YW__MAC_MOD_LCTRL, kCGEventFlagMaskControl,
     (CGEventFlags)NX_DEVICELCTLKEYMASK, (CGEventFlags)NX_DEVICERCTLKEYMASK},
    {kVK_RightControl, YW__MAC_MOD_RCTRL, kCGEventFlagMaskControl,
     (CGEventFlags)NX_DEVICERCTLKEYMASK, (CGEventFlags)NX_DEVICELCTLKEYMASK},
    {kVK_Option, YW__MAC_MOD_LOPT, kCGEventFlagMaskAlternate,
     (CGEventFlags)NX_DEVICELALTKEYMASK, (CGEventFlags)NX_DEVICERALTKEYMASK},
    {kVK_RightOption, YW__MAC_MOD_ROPT, kCGEventFlagMaskAlternate,
     (CGEventFlags)NX_DEVICERALTKEYMASK, (CGEventFlags)NX_DEVICELALTKEYMASK},
    {kVK_Shift, YW__MAC_MOD_LSHIFT, kCGEventFlagMaskShift,
     (CGEventFlags)NX_DEVICELSHIFTKEYMASK, (CGEventFlags)NX_DEVICERSHIFTKEYMASK},
    {kVK_RightShift, YW__MAC_MOD_RSHIFT, kCGEventFlagMaskShift,
     (CGEventFlags)NX_DEVICERSHIFTKEYMASK, (CGEventFlags)NX_DEVICELSHIFTKEYMASK},
    {kVK_Command, YW__MAC_MOD_LCMD, kCGEventFlagMaskCommand,
     (CGEventFlags)NX_DEVICELCMDKEYMASK, (CGEventFlags)NX_DEVICERCMDKEYMASK},
    {kVK_RightCommand, YW__MAC_MOD_RCMD, kCGEventFlagMaskCommand,
     (CGEventFlags)NX_DEVICERCMDKEYMASK, (CGEventFlags)NX_DEVICELCMDKEYMASK}};

static const yw__mac_mod_desc_st *yw__mac_find_mod_desc(uint32 uMac)
{
  size_t uI = 0u;
  for (uI = 0u; uI < (sizeof(g_astMacModDesc) / sizeof(g_astMacModDesc[0])); uI++)
  {
    if (g_astMacModDesc[uI].u16MacCode == uMac)
    {
      return &g_astMacModDesc[uI];
    }
  }
  return NULL;
}

static uint8 yw__mac_mod_bit_from_code(uint32 uMac)
{
  const yw__mac_mod_desc_st *pD = yw__mac_find_mod_desc(uMac);
  return (NULL != pD) ? pD->u8Bit : 0u;
}

static CGEventFlags yw__mac_mod_flag_mask(uint32 uMac)
{
  const yw__mac_mod_desc_st *pD = yw__mac_find_mod_desc(uMac);
  if (NULL != pD)
  {
    return pD->uGenMask;
  }
  return (kVK_CapsLock == uMac) ? kCGEventFlagMaskAlphaShift : 0u;
}

static CGEventFlags yw__mac_flags_from_inj_mask(uint8 u8ModMask, bool_t bCapsOn)
{
  CGEventFlags uF = (DM_TRUE == bCapsOn) ? kCGEventFlagMaskAlphaShift : 0u;
  size_t uI = 0u;
  for (uI = 0u; uI < (sizeof(g_astMacModDesc) / sizeof(g_astMacModDesc[0])); uI++)
  {
    if (0u != (u8ModMask & g_astMacModDesc[uI].u8Bit))
    {
      uF |= g_astMacModDesc[uI].uGenMask | g_astMacModDesc[uI].uDevMask;
    }
  }
  return uF;
}

uint8 yw_plat_share_mac_flags_is_up(dm_in uint32 u32MacCode, dm_in uint64 u64CgFlags)
{
  CGEventFlags uF = (CGEventFlags)u64CgFlags;
  const yw__mac_mod_desc_st *pD = yw__mac_find_mod_desc(u32MacCode);
  if (NULL != pD)
  {
    /* 优先用精确左右设备位判按下/抬起，避免左右同类修饰键重叠先松其一时误判 u8Up=0；
     * 仅当无设备位合成事件（通用位非 0 且对侧设备位为 0）时回退通用位 */
    if (0u != (uF & pD->uDevMask))
    {
      return 0u;
    }
    if ((0u != (uF & pD->uGenMask)) && (0u == (uF & pD->uPeerDevMask)))
    {
      return 0u;
    }
    return 1u;
  }
  if (kVK_CapsLock == u32MacCode)
  {
    return (0u != (uF & kCGEventFlagMaskAlphaShift)) ? 0u : 1u;
  }
  return 0u;
}

static CGEventFlags yw__mac_inj_step_core(uint8 *pu8ModMask, bool_t *pbCapsOn,
                                          const yw_share_in_ev_st *pE, uint8 *pu8ModBit)
{
  bool_t bCaps = DM_FALSE;
  uint8 u8Bit = 0u;
  if (NULL != pu8ModBit)
  {
    *pu8ModBit = 0u;
  }
  if ((NULL == pu8ModMask) || (NULL == pbCapsOn) || (NULL == pE))
  {
    return 0u;
  }
  bCaps = (0u != (pE->u32Mods & YW_SHARE_MOD_CAPS)) ? DM_TRUE : DM_FALSE;
  if (YW_SHARE_IN_KEY == pE->u8Kind)
  {
    uint16 uMac = 0u;
    if ((0u != pE->u32Key) && (YW_SHARE_KEY_UNKNOWN != pE->u32Key) &&
        (DM_TRUE == yw__mac_vk_to_code(pE->u32Key, &uMac)))
    {
      u8Bit = yw__mac_mod_bit_from_code(uMac);
      if (0u != u8Bit)
      {
        if (0u == pE->u8Up)
        {
          *pu8ModMask = (uint8)(*pu8ModMask | u8Bit);
        }
        else
        {
          *pu8ModMask = (uint8)(*pu8ModMask & (uint8)(~u8Bit));
        }
        *pbCapsOn = bCaps;
        if (NULL != pu8ModBit)
        {
          *pu8ModBit = u8Bit;
        }
        return yw__mac_flags_from_inj_mask(*pu8ModMask, *pbCapsOn);
      }
    }
  }
  return yw__mac_flags_from_inj_mask(*pu8ModMask, bCaps);
}

uint64 yw_plat_share_mac_inj_step_flags(dm_io uint8 *pu8ModMask, dm_io bool_t *pbCapsOn,
                                        dm_in const yw_share_in_ev_st *pstEv)
{
  return (uint64)yw__mac_inj_step_core(pu8ModMask, pbCapsOn, pstEv, NULL);
}

uint8 yw_plat_share_mac_inj_mod_mask(void)
{
  uint8 u8Mask = 0u;
  (void)pthread_mutex_lock(&g_stMacInjLk);
  u8Mask = g_u8MacInjModMask;
  (void)pthread_mutex_unlock(&g_stMacInjLk);
  return u8Mask;
}

struct yw_share_input
{
  yw_share_in_cb pfCb;
  void *pvUser;
  dm_thread_t tTh;
  dm_mutex_t stLk;
  dm_cond_t stCv;
  CFRunLoopRef pLoop;
  CFRunLoopSourceRef pWake;
  CFMachPortRef pTap;
  bool_t bRun;
  bool_t bReady;
  bool_t bStop;
};

uint8 yw_plat_share_os_id(void)
{
  return 1u;
}
bool_t yw_plat_share_input_trusted(void)
{
  return AXIsProcessTrusted() ? DM_TRUE : DM_FALSE;
}
bool_t yw_plat_share_input_secure_input(void)
{
  return IsSecureEventInputEnabled() ? DM_TRUE : DM_FALSE;
}

int yw_plat_share_input_displays(dm_out yw_share_rect_st *pO, dm_in uint32 uM, dm_out uint32 *pC)
{
  CGDirectDisplayID aIds[YW_SHARE_DISPLAY_MAX];
  uint32_t uGot = 0u;
  uint32 uLim = (uM > YW_SHARE_DISPLAY_MAX) ? YW_SHARE_DISPLAY_MAX : uM;
  uint32 uI = 0u;
  if ((NULL == pO) || (NULL == pC) || (0u == uLim) ||
      (kCGErrorSuccess != CGGetActiveDisplayList(uLim, aIds, &uGot)))
  {
    return DM_INVALID;
  }
  for (uI = 0u; uI < uGot; uI++)
  {
    CGRect r = CGDisplayBounds(aIds[uI]);
    pO[uI] = (yw_share_rect_st){(int32)r.origin.x, (int32)r.origin.y, (int32)r.size.width,
                                (int32)r.size.height};
  }
  *pC = uGot;
  return DM_SUCCESS;
}

static CGEventRef yw__mac_tap_cb(CGEventTapProxy pP, CGEventType eT, CGEventRef pEv, void *pvRef)
{
  yw_share_input_t *pIn = (yw_share_input_t *)pvRef;
  yw_share_in_ev_st stE = {0};
  CGEventFlags uF = 0u;
  CGPoint stP;
  (void)pP;
  if ((NULL == pIn) || (NULL == pIn->pfCb))
  {
    return pEv;
  }
  if ((kCGEventTapDisabledByTimeout == eT) || (kCGEventTapDisabledByUserInput == eT))
  {
    CGEventTapEnable(pIn->pTap, true);
    return pEv;
  }
  if (YW__MAC_INJ_MAGIC == CGEventGetIntegerValueField(pEv, kCGEventSourceUserData))
  {
    return pEv;
  }
  stE.u64MonoMs = dm_hrtime() / 1000000ULL;
  uF = CGEventGetFlags(pEv);
  stE.u32Mods = ((0u != (uF & kCGEventFlagMaskControl)) ? 1u : 0u) |
                ((0u != (uF & kCGEventFlagMaskShift)) ? 2u : 0u) |
                ((0u != (uF & kCGEventFlagMaskAlternate)) ? 4u : 0u) |
                ((0u != (uF & kCGEventFlagMaskCommand)) ? 8u : 0u) |
                ((0u != (uF & kCGEventFlagMaskAlphaShift)) ? 0x100u : 0u);
  stP = CGEventGetLocation(pEv);
  stE.i32X = (int32)stP.x;
  stE.i32Y = (int32)stP.y;
  if ((kCGEventMouseMoved == eT) || (kCGEventLeftMouseDragged == eT) ||
      (kCGEventRightMouseDragged == eT) || (kCGEventOtherMouseDragged == eT))
  {
    stE.u8Kind = (uint8)YW_SHARE_IN_MOVE;
    stE.i32Dx = (int32)CGEventGetIntegerValueField(pEv, kCGMouseEventDeltaX);
    stE.i32Dy = (int32)CGEventGetIntegerValueField(pEv, kCGMouseEventDeltaY);
    if (kCGEventLeftMouseDragged == eT)
    {
      stE.u16Btn = (uint16)(1u << YW_SHARE_BTN_LEFT);
    }
    else if (kCGEventRightMouseDragged == eT)
    {
      stE.u16Btn = (uint16)(1u << YW_SHARE_BTN_RIGHT);
    }
    else if (kCGEventOtherMouseDragged == eT)
    {
      int64_t iBtn = CGEventGetIntegerValueField(pEv, kCGMouseEventButtonNumber);
      if ((iBtn >= (int64_t)YW_SHARE_BTN_MIDDLE) && (iBtn < (int64_t)YW_SHARE_BTN_MAX))
      {
        stE.u16Btn = (uint16)(1u << (uint32)iBtn);
      }
    }
  }
  else if ((kCGEventLeftMouseDown == eT) || (kCGEventLeftMouseUp == eT) ||
           (kCGEventRightMouseDown == eT) || (kCGEventRightMouseUp == eT))
  {
    stE.u8Kind = (uint8)YW_SHARE_IN_BTN;
    stE.u16Btn = ((kCGEventRightMouseDown == eT) || (kCGEventRightMouseUp == eT))
                     ? (uint16)YW_SHARE_BTN_RIGHT
                     : (uint16)YW_SHARE_BTN_LEFT;
    stE.u8Up = ((kCGEventLeftMouseUp == eT) || (kCGEventRightMouseUp == eT)) ? 1u : 0u;
  }
  else if ((kCGEventOtherMouseDown == eT) || (kCGEventOtherMouseUp == eT))
  {
    int64_t iBtn = CGEventGetIntegerValueField(pEv, kCGMouseEventButtonNumber);
    stE.u8Kind = (uint8)YW_SHARE_IN_BTN;
    stE.u16Btn = ((iBtn >= (int64_t)YW_SHARE_BTN_MIDDLE) && (iBtn < (int64_t)YW_SHARE_BTN_MAX))
                     ? (uint16)iBtn
                     : (uint16)YW_SHARE_BTN_MAX;
    stE.u8Up = (kCGEventOtherMouseUp == eT) ? 1u : 0u;
  }
  else if (kCGEventScrollWheel == eT)
  {
    bool_t bCont = (0 != CGEventGetIntegerValueField(pEv, kCGScrollWheelEventIsContinuous))
                       ? DM_TRUE
                       : DM_FALSE;
    int32 iLineY = (int32)CGEventGetIntegerValueField(pEv, kCGScrollWheelEventDeltaAxis1);
    int32 iLineX = (int32)CGEventGetIntegerValueField(pEv, kCGScrollWheelEventDeltaAxis2);
    int32 iPtY = (int32)CGEventGetIntegerValueField(pEv, kCGScrollWheelEventPointDeltaAxis1);
    int32 iPtX = (int32)CGEventGetIntegerValueField(pEv, kCGScrollWheelEventPointDeltaAxis2);
    stE.u8Kind = (uint8)YW_SHARE_IN_WHEEL;
    yw_plat_share_wheel_from_mac(bCont, iLineY, iLineX, iPtY, iPtX, &stE.i32X, &stE.i32Y);
  }
  else if ((kCGEventKeyDown == eT) || (kCGEventKeyUp == eT))
  {
    stE.u8Kind = (uint8)YW_SHARE_IN_KEY;
    stE.u8Up = (kCGEventKeyUp == eT) ? 1u : 0u;
    stE.u32Key =
        yw__mac_code_to_vk((uint32)CGEventGetIntegerValueField(pEv, kCGKeyboardEventKeycode));
    if (0u == stE.u32Key)
    {
      stE.u32Key = YW_SHARE_KEY_UNKNOWN;
    }
  }
  else if (kCGEventFlagsChanged == eT)
  {
    uint32 uMac = (uint32)CGEventGetIntegerValueField(pEv, kCGKeyboardEventKeycode);
    CGEventFlags uBit = yw__mac_mod_flag_mask(uMac);
    uint32 uVk = yw__mac_code_to_vk(uMac);
    stE.u8Kind = (uint8)YW_SHARE_IN_KEY;
    if ((0u == uBit) || (0u == uVk))
    {
      stE.u32Key = YW_SHARE_KEY_UNKNOWN;
      stE.u8Up = 0u;
    }
    else
    {
      stE.u32Key = uVk;
      stE.u8Up = yw_plat_share_mac_flags_is_up(uMac, (uint64)uF);
    }
  }
  else
  {
    return pEv;
  }
  return (DM_TRUE == pIn->pfCb(&stE, pIn->pvUser)) ? NULL : pEv;
}

static void yw__mac_wake_cb(void *pvInfo)
{
  (void)pvInfo;
  CFRunLoopStop(CFRunLoopGetCurrent());
}

static void yw__mac_tap_th(void *pvArg)
{
  yw_share_input_t *pIn = (yw_share_input_t *)pvArg;
  CFRunLoopSourceRef pS = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, pIn->pTap, 0);
  CFRunLoopSourceContext stCtx = {0};
  CFRunLoopSourceRef pW = NULL;
  bool_t bGo = DM_FALSE;
  stCtx.perform = yw__mac_wake_cb;
  pW = CFRunLoopSourceCreate(kCFAllocatorDefault, 0, &stCtx);
  dm_mutex_lock(&pIn->stLk);
  if ((NULL != pS) && (NULL != pW) && (DM_FALSE == pIn->bStop))
  {
    pIn->pLoop = CFRunLoopGetCurrent();
    pIn->pWake = pW;
    CFRunLoopAddSource(pIn->pLoop, pS, kCFRunLoopCommonModes);
    CFRunLoopAddSource(pIn->pLoop, pW, kCFRunLoopCommonModes);
    CGEventTapEnable(pIn->pTap, true);
    bGo = DM_TRUE;
  }
  pIn->bReady = DM_TRUE;
  dm_cond_signal(&pIn->stCv);
  dm_mutex_unlock(&pIn->stLk);
  if (DM_TRUE == bGo)
  {
    CFRunLoopRun();
    dm_mutex_lock(&pIn->stLk);
    CFRunLoopRemoveSource(pIn->pLoop, pW, kCFRunLoopCommonModes);
    CFRunLoopRemoveSource(pIn->pLoop, pS, kCFRunLoopCommonModes);
    pIn->pLoop = NULL;
    pIn->pWake = NULL;
    dm_mutex_unlock(&pIn->stLk);
  }
  if (NULL != pW)
  {
    CFRelease(pW);
  }
  if (NULL != pS)
  {
    CFRelease(pS);
  }
}

int yw_plat_share_input_start(dm_in yw_share_in_cb pfCb, dm_io void *pvUser,
                              dm_out yw_share_input_t **ppOut)
{
  yw_share_input_t *pIn = NULL;
  CGEventMask uM = CGEventMaskBit(kCGEventMouseMoved) | CGEventMaskBit(kCGEventLeftMouseDragged) |
                   CGEventMaskBit(kCGEventRightMouseDragged) |
                   CGEventMaskBit(kCGEventOtherMouseDragged) |
                   CGEventMaskBit(kCGEventLeftMouseDown) | CGEventMaskBit(kCGEventLeftMouseUp) |
                   CGEventMaskBit(kCGEventRightMouseDown) | CGEventMaskBit(kCGEventRightMouseUp) |
                   CGEventMaskBit(kCGEventOtherMouseDown) | CGEventMaskBit(kCGEventOtherMouseUp) |
                   CGEventMaskBit(kCGEventScrollWheel) | CGEventMaskBit(kCGEventKeyDown) |
                   CGEventMaskBit(kCGEventKeyUp) | CGEventMaskBit(kCGEventFlagsChanged);
  if ((NULL == pfCb) || (NULL == ppOut))
  {
    return DM_INVALID;
  }
  *ppOut = NULL;
  if (!AXIsProcessTrusted())
  {
    return DM_PERM;
  }
  pIn = (yw_share_input_t *)dm_calloc_tag(1u, sizeof(*pIn), YW_MEM_TAG_SHARE);
  if (NULL == pIn)
  {
    return DM_ALLOC;
  }
  if (0 != dm_mutex_init(&pIn->stLk))
  {
    dm_free_tag(pIn);
    return DM_ALLOC;
  }
  if (0 != dm_cond_init(&pIn->stCv))
  {
    dm_mutex_destroy(&pIn->stLk);
    dm_free_tag(pIn);
    return DM_ALLOC;
  }
  pIn->pfCb = pfCb;
  pIn->pvUser = pvUser;
  pIn->pTap = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault,
                               uM, yw__mac_tap_cb, pIn);
  if ((NULL == pIn->pTap) || (0 != dm_thread_create(&pIn->tTh, yw__mac_tap_th, pIn)))
  {
    if (NULL != pIn->pTap)
    {
      CFRelease(pIn->pTap);
    }
    dm_cond_destroy(&pIn->stCv);
    dm_mutex_destroy(&pIn->stLk);
    dm_free_tag(pIn);
    return DM_PERM;
  }
  pIn->bRun = DM_TRUE;
  *ppOut = pIn;
  return DM_SUCCESS;
}

void yw_plat_share_input_stop(dm_io yw_share_input_t *pIn)
{
  if (NULL == pIn)
  {
    return;
  }
  dm_mutex_lock(&pIn->stLk);
  pIn->bStop = DM_TRUE;
  while ((DM_TRUE == pIn->bRun) && (DM_FALSE == pIn->bReady))
  {
    dm_cond_wait(&pIn->stCv, &pIn->stLk);
  }
  if (NULL != pIn->pWake)
  {
    CFRunLoopSourceSignal(pIn->pWake);
  }
  if (NULL != pIn->pLoop)
  {
    CFRunLoopWakeUp(pIn->pLoop);
    CFRunLoopStop(pIn->pLoop);
  }
  if (NULL != pIn->pTap)
  {
    CFMachPortInvalidate(pIn->pTap);
  }
  dm_mutex_unlock(&pIn->stLk);
  if (DM_TRUE == pIn->bRun)
  {
    (void)dm_thread_join(&pIn->tTh);
  }
  if (NULL != pIn->pTap)
  {
    CFRelease(pIn->pTap);
  }
  dm_cond_destroy(&pIn->stCv);
  dm_mutex_destroy(&pIn->stLk);
  yw_plat_share_input_release_mods();
  yw_plat_share_input_set_cursor_hidden(DM_FALSE);
  dm_free_tag(pIn);
}

static CGEventSourceRef yw__mac_inj_src_locked(void)
{
  if (NULL == g_pMacInjSrc)
  {
    g_pMacInjSrc = CGEventSourceCreate(kCGEventSourceStatePrivate);
    if (NULL != g_pMacInjSrc)
    {
      CGEventSourceSetUserData(g_pMacInjSrc, YW__MAC_INJ_MAGIC);
    }
  }
  return g_pMacInjSrc;
}

static void yw__mac_post_mod_keyup_fallback(CGEventSourceRef pSrc, uint16 u16MacCode,
                                            CGEventFlags uCgFlags)
{
  CGEventRef pKeyUp = CGEventCreateKeyboardEvent(pSrc, (CGKeyCode)u16MacCode, false);
  if (NULL != pKeyUp)
  {
    CGEventSetType(pKeyUp, kCGEventKeyUp);
    CGEventSetFlags(pKeyUp, uCgFlags);
    CGEventSetIntegerValueField(pKeyUp, kCGEventSourceUserData, YW__MAC_INJ_MAGIC);
    CGEventPost(kCGHIDEventTap, pKeyUp);
    CFRelease(pKeyUp);
  }
}

void yw_plat_share_input_release_mods(void)
{
  uint8 u8Mask = 0u;
  uint8 u8Rem = 0u;
  CGEventSourceRef pSrc = NULL;
  size_t uI = 0u;
  bool_t bStillStuck = DM_FALSE;
  CGEventFlags uOtherPhysMask = 0u;
  CGEventFlags uHidFlags = 0u;

  (void)pthread_mutex_lock(&g_stMacInjLk);
  u8Mask = g_u8MacInjModMask;
  g_u8MacInjModMask = 0u;
  g_bMacInjCapsOn = DM_FALSE;
  if (0u == u8Mask)
  {
    (void)pthread_mutex_unlock(&g_stMacInjLk);
    return;
  }
  pSrc = yw__mac_inj_src_locked();
  u8Rem = u8Mask;
  for (uI = 0u; uI < (sizeof(g_astMacModDesc) / sizeof(g_astMacModDesc[0])); uI++)
  {
    if (0u != (u8Rem & g_astMacModDesc[uI].u8Bit))
    {
      CGEventFlags uCgFlags = 0u;
      CGEventRef pEv = NULL;
      u8Rem = (uint8)(u8Rem & (uint8)(~g_astMacModDesc[uI].u8Bit));
      uCgFlags = yw__mac_flags_from_inj_mask(u8Rem, DM_FALSE);
      pEv = CGEventCreateKeyboardEvent(pSrc, (CGKeyCode)g_astMacModDesc[uI].u16MacCode, false);
      if (NULL != pEv)
      {
        CGEventSetFlags(pEv, uCgFlags);
        CGEventSetIntegerValueField(pEv, kCGEventSourceUserData, YW__MAC_INJ_MAGIC);
        CGEventPost(kCGHIDEventTap, pEv);
        CFRelease(pEv);
      }
      yw__mac_post_mod_keyup_fallback(pSrc, g_astMacModDesc[uI].u16MacCode, uCgFlags);
    }
  }
  /* 仅检查本次确实注入并释放过的键位是否残留，绝不误杀未注入的本地物理键 */
  uHidFlags = CGEventSourceFlagsState(kCGEventSourceStateHIDSystemState);
  for (uI = 0u; uI < (sizeof(g_astMacModDesc) / sizeof(g_astMacModDesc[0])); uI++)
  {
    if (0u != (u8Mask & g_astMacModDesc[uI].u8Bit))
    {
      if (CGEventSourceKeyState(kCGEventSourceStateHIDSystemState,
                                (CGKeyCode)g_astMacModDesc[uI].u16MacCode) ||
          (0u != (uHidFlags & g_astMacModDesc[uI].uDevMask)))
      {
        bStillStuck = DM_TRUE;
      }
    }
    else if (CGEventSourceKeyState(kCGEventSourceStateHIDSystemState,
                                   (CGKeyCode)g_astMacModDesc[uI].u16MacCode))
    {
      uOtherPhysMask |= g_astMacModDesc[uI].uGenMask | g_astMacModDesc[uI].uDevMask;
    }
  }
  if ((DM_TRUE == bStillStuck) && (0u == uOtherPhysMask))
  {
    CGEventRef pFlush = CGEventCreateKeyboardEvent(pSrc, (CGKeyCode)kVK_Command, false);
    if (NULL != pFlush)
    {
      CGEventSetFlags(pFlush, 0u);
      CGEventSetIntegerValueField(pFlush, kCGEventSourceUserData, YW__MAC_INJ_MAGIC);
      CGEventPost(kCGHIDEventTap, pFlush);
      CFRelease(pFlush);
    }
  }
  (void)pthread_mutex_unlock(&g_stMacInjLk);
}

int yw_plat_share_input_inject(dm_in const yw_share_in_ev_st *pE)
{
  CGEventSourceRef pSrc = NULL;
  CGEventRef pEv = NULL;
  CGEventFlags uCgFlags = 0u;
  CGPoint stP;
  int32 iMacY = 0;
  int32 iMacX = 0;
  uint16 uMac = 0u;
  uint8 u8ModBit = 0u;

  if (NULL == pE)
  {
    return DM_INVALID;
  }
  if (YW_SHARE_IN_WHEEL == pE->u8Kind)
  {
    yw_plat_share_wheel_to_mac_px(pE->i32X, pE->i32Y, &iMacY, &iMacX);
    if ((0 == iMacY) && (0 == iMacX))
    {
      return DM_SUCCESS;
    }
  }
  else if (YW_SHARE_IN_KEY == pE->u8Kind)
  {
    if ((0u == pE->u32Key) || (YW_SHARE_KEY_UNKNOWN == pE->u32Key) ||
        (DM_FALSE == yw__mac_vk_to_code(pE->u32Key, &uMac)))
    {
      return DM_INVALID;
    }
  }
  stP = CGPointMake((CGFloat)pE->i32X, (CGFloat)pE->i32Y);
  (void)pthread_mutex_lock(&g_stMacInjLk);
  pSrc = yw__mac_inj_src_locked();
  if (YW_SHARE_IN_MOVE == pE->u8Kind)
  {
    CGEventType eMove = kCGEventMouseMoved;
    CGMouseButton eBtn = kCGMouseButtonLeft;
    int64_t iOtherBtn = -1;
    if (0u != (pE->u16Btn & (1u << YW_SHARE_BTN_LEFT)))
    {
      eMove = kCGEventLeftMouseDragged;
      eBtn = kCGMouseButtonLeft;
    }
    else if (0u != (pE->u16Btn & (1u << YW_SHARE_BTN_RIGHT)))
    {
      eMove = kCGEventRightMouseDragged;
      eBtn = kCGMouseButtonRight;
    }
    else if (0u != (pE->u16Btn & (1u << YW_SHARE_BTN_MIDDLE)))
    {
      eMove = kCGEventOtherMouseDragged;
      eBtn = kCGMouseButtonCenter;
      iOtherBtn = (int64_t)YW_SHARE_BTN_MIDDLE;
    }
    else if (0u != (pE->u16Btn & (1u << YW_SHARE_BTN_X1)))
    {
      eMove = kCGEventOtherMouseDragged;
      eBtn = (CGMouseButton)YW_SHARE_BTN_X1;
      iOtherBtn = (int64_t)YW_SHARE_BTN_X1;
    }
    else if (0u != (pE->u16Btn & (1u << YW_SHARE_BTN_X2)))
    {
      eMove = kCGEventOtherMouseDragged;
      eBtn = (CGMouseButton)YW_SHARE_BTN_X2;
      iOtherBtn = (int64_t)YW_SHARE_BTN_X2;
    }
    pEv = CGEventCreateMouseEvent(pSrc, eMove, stP, eBtn);
    if ((NULL != pEv) && (iOtherBtn >= 0))
    {
      CGEventSetIntegerValueField(pEv, kCGMouseEventButtonNumber, iOtherBtn);
    }
  }
  else if (YW_SHARE_IN_BTN == pE->u8Kind)
  {
    if (YW_SHARE_BTN_LEFT == pE->u16Btn)
    {
      CGEventType eT = (0u != pE->u8Up) ? kCGEventLeftMouseUp : kCGEventLeftMouseDown;
      pEv = CGEventCreateMouseEvent(pSrc, eT, stP, kCGMouseButtonLeft);
    }
    else if (YW_SHARE_BTN_RIGHT == pE->u16Btn)
    {
      CGEventType eT = (0u != pE->u8Up) ? kCGEventRightMouseUp : kCGEventRightMouseDown;
      pEv = CGEventCreateMouseEvent(pSrc, eT, stP, kCGMouseButtonRight);
    }
    else if ((pE->u16Btn >= YW_SHARE_BTN_MIDDLE) && (pE->u16Btn < YW_SHARE_BTN_MAX))
    {
      CGEventType eT = (0u != pE->u8Up) ? kCGEventOtherMouseUp : kCGEventOtherMouseDown;
      pEv = CGEventCreateMouseEvent(pSrc, eT, stP, (CGMouseButton)pE->u16Btn);
      if (NULL != pEv)
      {
        CGEventSetIntegerValueField(pEv, kCGMouseEventButtonNumber, (int64_t)pE->u16Btn);
      }
    }
  }
  else if (YW_SHARE_IN_WHEEL == pE->u8Kind)
  {
    pEv = CGEventCreateScrollWheelEvent(pSrc, kCGScrollEventUnitPixel, 2u, (int32_t)iMacY,
                                        (int32_t)iMacX);
  }
  else if (YW_SHARE_IN_KEY == pE->u8Kind)
  {
    pEv = CGEventCreateKeyboardEvent(pSrc, (CGKeyCode)uMac, (0u == pE->u8Up));
  }
  if (NULL == pEv)
  {
    (void)pthread_mutex_unlock(&g_stMacInjLk);
    return DM_INVALID;
  }
  uCgFlags = yw__mac_inj_step_core(&g_u8MacInjModMask, &g_bMacInjCapsOn, pE, &u8ModBit);
  CGEventSetFlags(pEv, uCgFlags);
  if (YW_SHARE_IN_KEY == pE->u8Kind)
  {
    uint16 uCh16 = yw_plat_share_caps_letter_char(pE->u32Key, pE->u32Mods);
    if (0u != uCh16)
    {
      UniChar uCh = (UniChar)uCh16;
      CGEventKeyboardSetUnicodeString(pEv, 1u, &uCh);
    }
  }
  CGEventSetIntegerValueField(pEv, kCGEventSourceUserData, YW__MAC_INJ_MAGIC);
  CGEventPost(kCGHIDEventTap, pEv);
  CFRelease(pEv);
  if ((YW_SHARE_IN_KEY == pE->u8Kind) && (0u != u8ModBit) && (0u != pE->u8Up))
  {
    yw__mac_post_mod_keyup_fallback(pSrc, uMac, uCgFlags);
  }
  (void)pthread_mutex_unlock(&g_stMacInjLk);
  return DM_SUCCESS;
}

int yw_plat_share_input_warp(dm_in int32 iX, dm_in int32 iY)
{
  return (kCGErrorSuccess == CGWarpMouseCursorPosition(CGPointMake((CGFloat)iX, (CGFloat)iY)))
             ? DM_SUCCESS
             : DM_IO;
}

bool_t yw_plat_share_key_is_extended(dm_in uint32 u32Vk)
{
  switch (u32Vk)
  {
  case 0x03u:
  case 0x21u:
  case 0x22u:
  case 0x23u:
  case 0x24u:
  case 0x25u:
  case 0x26u:
  case 0x27u:
  case 0x28u:
  case 0x2Cu:
  case 0x2Du:
  case 0x2Eu:
  case 0x5Bu:
  case 0x5Cu:
  case 0x5Du:
  case 0x6Fu:
  case 0x90u:
  case 0xA3u:
  case 0xA5u:
    return DM_TRUE;
  default:
    return DM_FALSE;
  }
}

uint16 yw_plat_share_key_scan_code(dm_in uint32 u32Vk)
{
  (void)u32Vk;
  return 0u;
}

static bool_t yw__share_vk_is_mod(uint32 u32Vk)
{
  switch (u32Vk)
  {
  case 0x10u:
  case 0x11u:
  case 0x12u:
  case 0x5Bu:
  case 0x5Cu:
  case 0xA0u:
  case 0xA1u:
  case 0xA2u:
  case 0xA3u:
  case 0xA4u:
  case 0xA5u:
    return DM_TRUE;
  default:
    return DM_FALSE;
  }
}

uint32 yw_plat_share_order_release_keys(dm_in const uint32 *pu32In, dm_in uint32 u32Cnt,
                                        dm_out uint32 *pu32Out, dm_in uint32 u32Cap)
{
  uint32 uOut = 0u;
  uint32 uI = 0u;
  if ((NULL == pu32In) || (NULL == pu32Out) || (0u == u32Cnt) || (0u == u32Cap))
  {
    return 0u;
  }
  for (uI = 0u; (uI < u32Cnt) && (uOut < u32Cap); uI++)
  {
    if (DM_FALSE == yw__share_vk_is_mod(pu32In[uI]))
    {
      pu32Out[uOut++] = pu32In[uI];
    }
  }
  for (uI = 0u; (uI < u32Cnt) && (uOut < u32Cap); uI++)
  {
    if (DM_TRUE == yw__share_vk_is_mod(pu32In[uI]))
    {
      pu32Out[uOut++] = pu32In[uI];
    }
  }
  return uOut;
}
