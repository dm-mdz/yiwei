/**
 ******************************************************************************
 * @file    yw_mac_voice_inject.m
 * @brief   macOS 语音协调器系统底层辅助实现：Carbon/CG 键码转换、AX 焦点/密码框探测、
 *          合成按键与 AX 权限引导节流、剪贴板保护式粘贴注入。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#import "yw_mac_voice_inject.h"
#import "yw_mac_cand_window.h"
#import "yw_mac_global_voice_coord.h"
#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>
#import <IOKit/hidsystem/IOLLEvent.h>
#include <stdatomic.h>

static const int64_t kYWSyntheticEventUserData = 0x595753594E544831LL; /* 'YWSYNTH1' */
static const uint64_t kYWAxPromptThrottleMs = 30000u;
static const CGEventTapLocation kYWSynthKeyPostTap = kCGSessionEventTap;
static const int64_t kYWSynthModHidRecheckMs = 15;
static const int64_t kYWSynthModInFlightGraceMs = 40; /* 15ms 二次复检 + 25ms 尾部保护 */

static _Atomic int32_t g_synthModInFlightCount = 0;
static _Atomic int32_t g_synthModHoldCount[4] = {0, 0, 0, 0};
static YWMacSynthCgEmitBlock g_synthCgEmitterForTesting = nil;
static NSNumber *g_physModMaskOverrideForTesting = nil;
static NSNumber *g_axTrustedOverrideForTesting = nil;

int64_t yw_mac_synthetic_event_user_data_tag(void)
{
  return kYWSyntheticEventUserData;
}

BOOL yw_mac_is_synthetic_tap_event(CGEventRef _Nullable event)
{
  if (event == NULL)
  {
    return NO;
  }
  return (CGEventGetIntegerValueField(event, kCGEventSourceUserData) == kYWSyntheticEventUserData)
             ? YES
             : NO;
}

/* ==================== Carbon / CG 键码与修饰键转换 ==================== */

static BOOL yw_mac_carbon_vk_from_key(uint16_t key, UInt32 *outVk)
{
  static const struct
  {
    uint16_t key;
    UInt32 vk;
  } s_map[] = {
      {YW_MAC_KEY_F1, kVK_F1},   {YW_MAC_KEY_F2, kVK_F2},   {YW_MAC_KEY_F3, kVK_F3},
      {YW_MAC_KEY_F4, kVK_F4},   {YW_MAC_KEY_F5, kVK_F5},   {YW_MAC_KEY_F6, kVK_F6},
      {YW_MAC_KEY_F7, kVK_F7},   {YW_MAC_KEY_F8, kVK_F8},   {YW_MAC_KEY_F9, kVK_F9},
      {YW_MAC_KEY_F10, kVK_F10}, {YW_MAC_KEY_F11, kVK_F11}, {YW_MAC_KEY_F12, kVK_F12},
      {YW_MAC_KEY_F13, kVK_F13}, {YW_MAC_KEY_F14, kVK_F14}, {YW_MAC_KEY_F15, kVK_F15},
      {YW_MAC_KEY_F16, kVK_F16}, {YW_MAC_KEY_F17, kVK_F17}, {YW_MAC_KEY_F18, kVK_F18},
      {YW_MAC_KEY_F19, kVK_F19}, {YW_MAC_KEY_F20, kVK_F20}, {YW_MAC_KEY_SPACE, kVK_Space},
      {'A', kVK_ANSI_A},         {'B', kVK_ANSI_B},         {'C', kVK_ANSI_C},
      {'D', kVK_ANSI_D},         {'E', kVK_ANSI_E},         {'F', kVK_ANSI_F},
      {'G', kVK_ANSI_G},         {'H', kVK_ANSI_H},         {'I', kVK_ANSI_I},
      {'J', kVK_ANSI_J},         {'K', kVK_ANSI_K},         {'L', kVK_ANSI_L},
      {'M', kVK_ANSI_M},         {'N', kVK_ANSI_N},         {'O', kVK_ANSI_O},
      {'P', kVK_ANSI_P},         {'Q', kVK_ANSI_Q},         {'R', kVK_ANSI_R},
      {'S', kVK_ANSI_S},         {'T', kVK_ANSI_T},         {'U', kVK_ANSI_U},
      {'V', kVK_ANSI_V},         {'W', kVK_ANSI_W},         {'X', kVK_ANSI_X},
      {'Y', kVK_ANSI_Y},         {'Z', kVK_ANSI_Z},         {'0', kVK_ANSI_0},
      {'1', kVK_ANSI_1},         {'2', kVK_ANSI_2},         {'3', kVK_ANSI_3},
      {'4', kVK_ANSI_4},         {'5', kVK_ANSI_5},         {'6', kVK_ANSI_6},
      {'7', kVK_ANSI_7},         {'8', kVK_ANSI_8},         {'9', kVK_ANSI_9},
  };
  uint16_t norm = (key >= 'a' && key <= 'z') ? (uint16_t)(key - 'a' + 'A') : key;
  for (size_t i = 0; i < sizeof(s_map) / sizeof(s_map[0]); i++)
  {
    if (s_map[i].key == norm)
    {
      *outVk = s_map[i].vk;
      return YES;
    }
  }
  return NO;
}

BOOL yw_mac_carbon_hotkey_from_hk(yw_mac_hotkey_st hk, UInt32 *outVk, UInt32 *outMods)
{
  if (hk.u8Kind != YWMacHotkeyKindFKey && hk.u8Kind != YWMacHotkeyKindCombo)
  {
    return NO;
  }
  UInt32 vk = 0u;
  if (!yw_mac_carbon_vk_from_key(hk.u16Keycode, &vk))
  {
    return NO;
  }
  UInt32 mods = 0u;
  if (hk.u8Kind == YWMacHotkeyKindCombo)
  {
    if ((hk.u32ModMask & YW_MAC_MOD_SHIFT) != 0u)
    {
      mods |= shiftKey;
    }
    if ((hk.u32ModMask & YW_MAC_MOD_CTRL) != 0u)
    {
      mods |= controlKey;
    }
    if ((hk.u32ModMask & YW_MAC_MOD_ALT) != 0u)
    {
      mods |= optionKey;
    }
    if ((hk.u32ModMask & YW_MAC_MOD_META) != 0u)
    {
      mods |= cmdKey;
    }
  }
  *outVk = vk;
  *outMods = mods;
  return YES;
}

BOOL yw_mac_vk_flags_match_voice_hotkey(uint16_t vk, NSEventModifierFlags flags,
                                        yw_mac_hotkey_st hk)
{
  if (hk.u8Kind != YWMacHotkeyKindFKey && hk.u8Kind != YWMacHotkeyKindCombo)
  {
    return NO;
  }
  UInt32 hkVk = 0u;
  if (!yw_mac_carbon_vk_from_key(hk.u16Keycode, &hkVk) || (uint16_t)hkVk != vk)
  {
    return NO;
  }
  uint32_t mods = yw_mac_canonical_mods(flags);
  if (hk.u8Kind == YWMacHotkeyKindFKey)
  {
    return (mods == 0u) ? YES : NO;
  }
  return (mods == hk.u32ModMask) ? YES : NO;
}

static NSEventModifierFlags yw_mac_ns_flags_from_cg(CGEventFlags cgFlags)
{
  NSEventModifierFlags out = 0u;
  if ((cgFlags & kCGEventFlagMaskShift) != 0u)
  {
    out |= NSEventModifierFlagShift;
  }
  if ((cgFlags & kCGEventFlagMaskControl) != 0u)
  {
    out |= NSEventModifierFlagControl;
  }
  if ((cgFlags & kCGEventFlagMaskAlternate) != 0u)
  {
    out |= NSEventModifierFlagOption;
  }
  if ((cgFlags & kCGEventFlagMaskCommand) != 0u)
  {
    out |= NSEventModifierFlagCommand;
  }
  if ((cgFlags & kCGEventFlagMaskAlphaShift) != 0u)
  {
    out |= NSEventModifierFlagCapsLock;
  }
  if ((cgFlags & kCGEventFlagMaskSecondaryFn) != 0u)
  {
    out |= NSEventModifierFlagFunction;
  }
  return out;
}

/* ==================== AX 焦点 / 密码框安全探测 ==================== */

static YWMacAxFocusState yw_mac_ax_probe_element(AXUIElementRef el, int depth)
{
  if (el == NULL)
  {
    return YWMacAxFocusNone;
  }
  (void)AXUIElementSetMessagingTimeout(el, 0.08f);
  YWMacAxFocusState res = YWMacAxFocusNone;

  CFTypeRef roleRef = NULL;
  BOOL isContainerRole = NO;
  if (AXUIElementCopyAttributeValue(el, kAXRoleAttribute, &roleRef) == kAXErrorSuccess &&
      roleRef != NULL)
  {
    if (CFGetTypeID(roleRef) == CFStringGetTypeID())
    {
      CFStringRef role = (CFStringRef)roleRef;
      if (CFEqual(role, CFSTR("AXSecureTextField")))
      {
        CFRelease(roleRef);
        return YWMacAxFocusSecure;
      }
      if (CFEqual(role, CFSTR("AXTextField")) || CFEqual(role, CFSTR("AXTextArea")) ||
          CFEqual(role, CFSTR("AXSearchField")) || CFEqual(role, CFSTR("AXComboBox")))
      {
        res = YWMacAxFocusEditable;
      }
      else if (CFEqual(role, CFSTR("AXWebArea")) || CFEqual(role, CFSTR("AXGroup")) ||
               CFEqual(role, CFSTR("AXScrollArea")) || CFEqual(role, CFSTR("AXStaticText")) ||
               CFEqual(role, CFSTR("AXWindow")) || CFEqual(role, CFSTR("AXSplitGroup")) ||
               CFEqual(role, CFSTR("AXLayoutArea")) || CFEqual(role, CFSTR("AXApplication")) ||
               CFEqual(role, CFSTR("AXToolbar")) || CFEqual(role, CFSTR("AXButton")) ||
               CFEqual(role, CFSTR("AXLink")) || CFEqual(role, CFSTR("AXImage")) ||
               CFEqual(role, CFSTR("AXList")) || CFEqual(role, CFSTR("AXTable")))
      {
        isContainerRole = YES;
      }
    }
    CFRelease(roleRef);
  }

  /* 严禁把 AXWebArea / AXGroup / AXScrollArea / AXStaticText / AXWindow 等容器误判为可编辑框；
   * 仅对非容器自定义编辑控件同时满足 AXEditable==YES 且能读出有效 AXSelectedTextRange 时放行 */
  if (res == YWMacAxFocusNone && !isContainerRole)
  {
    CFTypeRef editRef = NULL;
    BOOL explicitEditable = NO;
    if (AXUIElementCopyAttributeValue(el, CFSTR("AXEditable"), &editRef) == kAXErrorSuccess &&
        editRef != NULL)
    {
      if (CFGetTypeID(editRef) == CFBooleanGetTypeID() && CFBooleanGetValue((CFBooleanRef)editRef))
      {
        explicitEditable = YES;
      }
      CFRelease(editRef);
    }
    if (explicitEditable)
    {
      CFTypeRef rangeRef = NULL;
      if (AXUIElementCopyAttributeValue(el, kAXSelectedTextRangeAttribute, &rangeRef) ==
              kAXErrorSuccess &&
          rangeRef != NULL)
      {
        if (CFGetTypeID(rangeRef) == AXValueGetTypeID())
        {
          CFRange selRange = CFRangeMake(-1, 0);
          if (AXValueGetValue((AXValueRef)rangeRef, kAXValueCFRangeType, &selRange) &&
              selRange.location >= 0)
          {
            res = YWMacAxFocusEditable;
          }
        }
        CFRelease(rangeRef);
      }
    }
  }

  if (res == YWMacAxFocusNone && depth < 1)
  {
    CFTypeRef childFocus = NULL;
    if (AXUIElementCopyAttributeValue(el, kAXFocusedUIElementAttribute, &childFocus) ==
            kAXErrorSuccess &&
        childFocus != NULL)
    {
      if (!CFEqual(childFocus, el))
      {
        YWMacAxFocusState childRes = yw_mac_ax_probe_element((AXUIElementRef)childFocus, depth + 1);
        if (childRes != YWMacAxFocusNone)
        {
          res = childRes;
        }
      }
      CFRelease(childFocus);
    }
  }
  if (res == YWMacAxFocusNone && isContainerRole)
  {
    res = YWMacAxFocusExplicitNonEditable;
  }
  return res;
}

YWMacAxFocusState yw_mac_ax_focused_editable_state(void)
{
  if (yw_mac_secure_input_override() != nil)
  {
    if (yw_mac_secure_input_override().boolValue)
    {
      return YWMacAxFocusSecure;
    }
  }
  else if (IsSecureEventInputEnabled())
  {
    return YWMacAxFocusSecure;
  }

  if (!AXIsProcessTrusted())
  {
    static BOOL s_promptedAxOnce = NO;
    if (!s_promptedAxOnce)
    {
      s_promptedAxOnce = YES;
      NSDictionary *opts = @{(__bridge id)kAXTrustedCheckOptionPrompt : @YES};
      (void)AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)opts);
    }
    return YWMacAxFocusNone;
  }

  YWMacAxFocusState res = YWMacAxFocusNone;
  AXUIElementRef sysWide = AXUIElementCreateSystemWide();
  if (sysWide != NULL)
  {
    (void)AXUIElementSetMessagingTimeout(sysWide, 0.08f);
    CFTypeRef focusedRef = NULL;
    AXError err = AXUIElementCopyAttributeValue(sysWide, kAXFocusedUIElementAttribute, &focusedRef);
    CFRelease(sysWide);
    if (err == kAXErrorSuccess && focusedRef != NULL)
    {
      res = yw_mac_ax_probe_element((AXUIElementRef)focusedRef, 0);
      CFRelease(focusedRef);
    }
  }

  /* Electron/Chromium 默认惰性构建 AX 树：若 sysWide 未检出可编辑焦点，
   * 对前台进程设置 AXManualAccessibility=true 唤醒后二次探测其焦点元素 */
  if (res == YWMacAxFocusNone || res == YWMacAxFocusExplicitNonEditable)
  {
    NSRunningApplication *frontApp = [[NSWorkspace sharedWorkspace] frontmostApplication];
    pid_t pid = (frontApp != nil) ? frontApp.processIdentifier : 0;
    if (pid > 0)
    {
      AXUIElementRef appEl = AXUIElementCreateApplication(pid);
      if (appEl != NULL)
      {
        (void)AXUIElementSetMessagingTimeout(appEl, 0.08f);
        (void)AXUIElementSetAttributeValue(appEl, CFSTR("AXManualAccessibility"), kCFBooleanTrue);
        CFTypeRef appFoc = NULL;
        if (AXUIElementCopyAttributeValue(appEl, kAXFocusedUIElementAttribute, &appFoc) ==
                kAXErrorSuccess &&
            appFoc != NULL)
        {
          YWMacAxFocusState appRes = yw_mac_ax_probe_element((AXUIElementRef)appFoc, 0);
          if (appRes != YWMacAxFocusNone)
          {
            res = appRes;
          }
          CFRelease(appFoc);
        }
        CFRelease(appEl);
      }
    }
  }
  return res;
}

/* ==================== 合成按键与 AX 权限引导 ==================== */

typedef struct
{
  CGEventFlags reqBit;
  uint8_t leftBit;
  uint8_t pairMask;
  uint16_t leftVk;
} yw_mac_mod_class_desc_st;

static const yw_mac_mod_class_desc_st kYWModClasses[4] = {
    {kCGEventFlagMaskControl, YWMacPhysModLCtrl, (uint8_t)(YWMacPhysModLCtrl | YWMacPhysModRCtrl),
     kVK_Control},
    {kCGEventFlagMaskAlternate, YWMacPhysModLOpt, (uint8_t)(YWMacPhysModLOpt | YWMacPhysModROpt),
     kVK_Option},
    {kCGEventFlagMaskShift, YWMacPhysModLShift, (uint8_t)(YWMacPhysModLShift | YWMacPhysModRShift),
     kVK_Shift},
    {kCGEventFlagMaskCommand, YWMacPhysModLCmd, (uint8_t)(YWMacPhysModLCmd | YWMacPhysModRCmd),
     kVK_Command},
};

static const CGEventFlags kYWReqModFlagsMask =
    (kCGEventFlagMaskControl | kCGEventFlagMaskAlternate | kCGEventFlagMaskShift |
     kCGEventFlagMaskCommand);

static uint8_t yw_mac_read_hid_phys_mod_mask(void)
{
  if (g_physModMaskOverrideForTesting != nil)
  {
    return (uint8_t)(g_physModMaskOverrideForTesting.unsignedIntValue & 0xFFu);
  }
  static const struct
  {
    uint16_t vk;
    uint8_t bit;
  } kKeys[8] = {
      {kVK_Control, YWMacPhysModLCtrl},      {kVK_RightControl, YWMacPhysModRCtrl},
      {kVK_Shift, YWMacPhysModLShift},       {kVK_RightShift, YWMacPhysModRShift},
      {kVK_Option, YWMacPhysModLOpt},        {kVK_RightOption, YWMacPhysModROpt},
      {kVK_Command, YWMacPhysModLCmd},       {kVK_RightCommand, YWMacPhysModRCmd},
  };
  uint8_t mask = YWMacPhysModNone;
  for (size_t i = 0u; i < 8u; i++)
  {
    if (CGEventSourceKeyState(kCGEventSourceStateHIDSystemState, (CGKeyCode)kKeys[i].vk))
    {
      mask |= kKeys[i].bit;
    }
  }
  return mask;
}

static CGEventFlags yw_mac_cg_flags_from_mod_mask(uint8_t mask)
{
  CGEventFlags flags = 0u;
  if ((mask & YWMacPhysModLCtrl) != 0u)
  {
    flags |= (kCGEventFlagMaskControl | (CGEventFlags)NX_DEVICELCTLKEYMASK);
  }
  if ((mask & YWMacPhysModRCtrl) != 0u)
  {
    flags |= (kCGEventFlagMaskControl | (CGEventFlags)NX_DEVICERCTLKEYMASK);
  }
  if ((mask & YWMacPhysModLShift) != 0u)
  {
    flags |= (kCGEventFlagMaskShift | (CGEventFlags)NX_DEVICELSHIFTKEYMASK);
  }
  if ((mask & YWMacPhysModRShift) != 0u)
  {
    flags |= (kCGEventFlagMaskShift | (CGEventFlags)NX_DEVICERSHIFTKEYMASK);
  }
  if ((mask & YWMacPhysModLOpt) != 0u)
  {
    flags |= (kCGEventFlagMaskAlternate | (CGEventFlags)NX_DEVICELALTKEYMASK);
  }
  if ((mask & YWMacPhysModROpt) != 0u)
  {
    flags |= (kCGEventFlagMaskAlternate | (CGEventFlags)NX_DEVICERALTKEYMASK);
  }
  if ((mask & YWMacPhysModLCmd) != 0u)
  {
    flags |= (kCGEventFlagMaskCommand | (CGEventFlags)NX_DEVICELCMDKEYMASK);
  }
  if ((mask & YWMacPhysModRCmd) != 0u)
  {
    flags |= (kCGEventFlagMaskCommand | (CGEventFlags)NX_DEVICERCMDKEYMASK);
  }
  return flags;
}

static uint8_t yw_mac_active_req_mod_mask(CGEventFlags normReq, uint8_t physMaskBefore,
                                          uint8_t addedMask)
{
  uint8_t activeReqMask = 0u;
  for (size_t i = 0u; i < 4u; i++)
  {
    if ((normReq & kYWModClasses[i].reqBit) == 0u)
    {
      continue;
    }
    uint8_t physPair = (uint8_t)(physMaskBefore & kYWModClasses[i].pairMask);
    if (physPair != 0u)
    {
      activeReqMask |= physPair;
    }
    else if ((addedMask & kYWModClasses[i].leftBit) != 0u)
    {
      activeReqMask |= kYWModClasses[i].leftBit;
    }
  }
  return activeReqMask;
}

size_t yw_mac_plan_synthetic_key_down_steps(uint16_t vk, CGEventFlags reqFlags,
                                            uint8_t physMaskBefore,
                                            yw_mac_synth_event_step_st outSteps[_Nullable 6],
                                            uint8_t *_Nullable outAddedMask)
{
  size_t count = 0u;
  uint8_t addedMask = YWMacPhysModNone;
  uint8_t runningMask = physMaskBefore;
  CGEventFlags normReq = reqFlags & kYWReqModFlagsMask;

  if (normReq != 0u)
  {
    for (size_t i = 0u; i < 4u; i++)
    {
      if ((normReq & kYWModClasses[i].reqBit) == 0u)
      {
        continue;
      }
      if ((physMaskBefore & kYWModClasses[i].pairMask) != 0u)
      {
        continue;
      }
      addedMask |= kYWModClasses[i].leftBit;
      runningMask |= kYWModClasses[i].leftBit;
      if (outSteps != NULL && count < 6u)
      {
        outSteps[count].type = kCGEventFlagsChanged;
        outSteps[count].vk = kYWModClasses[i].leftVk;
        outSteps[count].keyDown = YES;
        outSteps[count].flags = yw_mac_cg_flags_from_mod_mask(runningMask);
      }
      count++;
    }
  }

  CGEventFlags keyFlags = 0u;
  if (normReq != 0u)
  {
    uint8_t activeReqMask = yw_mac_active_req_mod_mask(normReq, physMaskBefore, addedMask);
    keyFlags = yw_mac_cg_flags_from_mod_mask(activeReqMask);
  }
  if (outSteps != NULL && count < 6u)
  {
    outSteps[count].type = kCGEventKeyDown;
    outSteps[count].vk = vk;
    outSteps[count].keyDown = YES;
    outSteps[count].flags = keyFlags;
  }
  count++;

  if (outAddedMask != NULL)
  {
    *outAddedMask = addedMask;
  }
  return count;
}

size_t yw_mac_plan_synthetic_key_up_steps(uint16_t vk, CGEventFlags reqFlags,
                                          uint8_t physMaskBefore, uint8_t addedMask,
                                          uint8_t physMaskAtRelease,
                                          yw_mac_synth_event_step_st outSteps[_Nullable 6])
{
  size_t count = 0u;
  CGEventFlags normReq = reqFlags & kYWReqModFlagsMask;
  CGEventFlags keyFlags = 0u;
  if (normReq != 0u)
  {
    uint8_t activeReqMask = yw_mac_active_req_mod_mask(normReq, physMaskBefore, addedMask);
    keyFlags = yw_mac_cg_flags_from_mod_mask(activeReqMask);
  }
  if (outSteps != NULL && count < 6u)
  {
    outSteps[count].type = kCGEventKeyUp;
    outSteps[count].vk = vk;
    outSteps[count].keyDown = NO;
    outSteps[count].flags = keyFlags;
  }
  count++;

  /* YW-107：对 addedMask 内所有由一苇按下的左修饰键 100% 无条件逆序成对释放，
   * 严禁因 HIDSystemState 被跨进程事件升格污染而跳过释放；
   * releaseMask 以 (physMaskAtRelease | addedMask) 起算，每步清除对应 bit，
   * 最终收敛为 (physMaskAtRelease & ~addedMask)，同步保留窗口内用户新按的其他物理修饰键。 */
  uint8_t releaseMask = (uint8_t)(physMaskAtRelease | addedMask);
  for (int i = 3; i >= 0; i--)
  {
    uint8_t bit = kYWModClasses[i].leftBit;
    if ((addedMask & bit) == 0u)
    {
      continue;
    }
    releaseMask = (uint8_t)(releaseMask & (uint8_t)(~bit));
    if (outSteps != NULL && count < 6u)
    {
      outSteps[count].type = kCGEventFlagsChanged;
      outSteps[count].vk = kYWModClasses[i].leftVk;
      outSteps[count].keyDown = NO;
      outSteps[count].flags = yw_mac_cg_flags_from_mod_mask(releaseMask);
    }
    count++;
  }
  return count;
}

size_t yw_mac_plan_synthetic_hid_cleanup_steps(uint8_t physMaskBefore, uint8_t addedMask,
                                               uint8_t hidMaskAfterRelease,
                                               yw_mac_synth_event_step_st outSteps[_Nullable 4])
{
  /* 仅针对：原本物理未按 (~physMaskBefore) + 本次由一苇按下 (addedMask) +
   * 释放时仍在 HIDSystemState 残留 (hidMaskAfterRelease) 的修饰键生成逆序清理步骤。 */
  uint8_t escalatedMask =
      (uint8_t)(addedMask & (uint8_t)(~physMaskBefore) & hidMaskAfterRelease);
  if (escalatedMask == YWMacPhysModNone)
  {
    return 0u;
  }

  size_t count = 0u;
  uint8_t cleanMask = hidMaskAfterRelease;
  for (int i = 3; i >= 0; i--)
  {
    uint8_t bit = kYWModClasses[i].leftBit;
    if ((escalatedMask & bit) == 0u)
    {
      continue;
    }
    cleanMask = (uint8_t)(cleanMask & (uint8_t)(~bit));
    if (outSteps != NULL && count < 4u)
    {
      outSteps[count].type = kCGEventFlagsChanged;
      outSteps[count].vk = kYWModClasses[i].leftVk;
      outSteps[count].keyDown = NO;
      outSteps[count].flags = yw_mac_cg_flags_from_mod_mask(cleanMask);
    }
    count++;
  }
  return count;
}

static void yw_mac_synth_mod_hold_retain(uint8_t addedMask)
{
  for (size_t i = 0u; i < 4u; i++)
  {
    if ((addedMask & kYWModClasses[i].leftBit) != 0u)
    {
      atomic_fetch_add(&g_synthModHoldCount[i], 1);
    }
  }
}

static void yw_mac_synth_mod_hold_release(uint8_t addedMask)
{
  for (size_t i = 0u; i < 4u; i++)
  {
    if ((addedMask & kYWModClasses[i].leftBit) != 0u)
    {
      int32_t prev = atomic_fetch_sub(&g_synthModHoldCount[i], 1);
      if (prev <= 0)
      {
        atomic_store(&g_synthModHoldCount[i], 0);
      }
    }
  }
}

static uint8_t yw_mac_synth_mod_currently_held_mask(void)
{
  uint8_t mask = YWMacPhysModNone;
  for (size_t i = 0u; i < 4u; i++)
  {
    if (atomic_load(&g_synthModHoldCount[i]) > 0)
    {
      mask |= kYWModClasses[i].leftBit;
    }
  }
  return mask;
}

BOOL yw_mac_is_synthetic_key_in_flight(void)
{
  return (atomic_load(&g_synthModInFlightCount) > 0) ? YES : NO;
}

void yw_mac_set_synthetic_cg_emitter_for_testing(YWMacSynthCgEmitBlock _Nullable emitter,
                                                 NSNumber *_Nullable physModMaskOverride,
                                                 NSNumber *_Nullable axTrustedOverride)
{
  g_synthCgEmitterForTesting = [emitter copy];
  g_physModMaskOverrideForTesting = physModMaskOverride;
  g_axTrustedOverrideForTesting = axTrustedOverride;
}

static void yw_mac_emit_synth_steps(CGEventSourceRef _Nullable src, CGEventTapLocation tap,
                                    const yw_mac_synth_event_step_st *steps, size_t count)
{
  YWMacSynthCgEmitBlock emitter = g_synthCgEmitterForTesting;
  for (size_t i = 0u; i < count; i++)
  {
    CGEventRef ev =
        CGEventCreateKeyboardEvent(src, (CGKeyCode)steps[i].vk, steps[i].keyDown ? true : false);
    if (ev == NULL)
    {
      continue;
    }
    CGEventSetType(ev, steps[i].type);
    CGEventSetIntegerValueField(ev, kCGEventSourceUserData, kYWSyntheticEventUserData);
    CGEventSetFlags(ev, steps[i].flags);
    if (emitter != nil)
    {
      emitter(tap, ev);
    }
    else
    {
      CGEventPost(tap, ev);
    }
    CFRelease(ev);
  }
}

static void yw_mac_request_ax_prompt_system(void)
{
  if (yw_mac_has_ime_client_override())
  {
    return;
  }
  NSDictionary *opts = @{(__bridge id)kAXTrustedCheckOptionPrompt : @YES};
  (void)AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)opts);
  yw_mac_voice_trace("[orb] requested AXIsProcessTrustedWithOptions(Prompt=YES) auto-register");
}

BOOL yw_mac_post_synthetic_key_hold(uint16_t vk, CGEventFlags flags, int64_t upDelayMs,
                                    void (^_Nullable testHandler)(uint16_t, uint64_t))
{
  if (testHandler != nil)
  {
    testHandler(vk, (uint64_t)flags);
    return YES;
  }
  BOOL ax = (g_axTrustedOverrideForTesting != nil) ? g_axTrustedOverrideForTesting.boolValue
                                                   : (AXIsProcessTrusted() ? YES : NO);
  yw_mac_voice_trace("[orb] postKey vk=0x%x flags=0x%llx upMs=%lld ax=%d", (unsigned)vk,
                     (unsigned long long)flags, (long long)upDelayMs, ax ? 1 : 0);
  if (!ax)
  {
    static BOOL s_hasKeyPrompted = NO;
    static uint64_t s_lastKeyPromptMs = 0u;
    uint64_t now = yw_mac_ctrl_mono_ms();
    if (!s_hasKeyPrompted ||
        (now >= s_lastKeyPromptMs && (now - s_lastKeyPromptMs) >= kYWAxPromptThrottleMs))
    {
      s_hasKeyPrompted = YES;
      s_lastKeyPromptMs = now;
      yw_mac_request_ax_prompt_system();
    }
    return NO;
  }

  uint8_t physBefore = yw_mac_read_hid_phys_mod_mask();
  yw_mac_synth_event_step_st downSteps[6];
  uint8_t addedMask = YWMacPhysModNone;
  size_t downCount =
      yw_mac_plan_synthetic_key_down_steps(vk, flags, physBefore, downSteps, &addedMask);

  if (addedMask != YWMacPhysModNone)
  {
    atomic_fetch_add(&g_synthModInFlightCount, 1);
    yw_mac_synth_mod_hold_retain(addedMask);
  }

  CGEventSourceRef src = CGEventSourceCreate(kCGEventSourceStatePrivate);
  if (src != NULL)
  {
    CGEventSourceSetUserData(src, kYWSyntheticEventUserData);
  }
  yw_mac_emit_synth_steps(src, kYWSynthKeyPostTap, downSteps, downCount);

  int64_t holdMs = (upDelayMs > 0) ? upDelayMs : 12;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, holdMs * (int64_t)NSEC_PER_MSEC),
                 dispatch_get_main_queue(), ^{
                   uint8_t physAtRelease = yw_mac_read_hid_phys_mod_mask();
                   if (addedMask != YWMacPhysModNone)
                   {
                     yw_mac_synth_mod_hold_release(addedMask);
                   }
                   yw_mac_synth_event_step_st upSteps[6];
                   size_t upCount = yw_mac_plan_synthetic_key_up_steps(
                       vk, flags, physBefore, addedMask, physAtRelease, upSteps);
                   yw_mac_emit_synth_steps(src, kYWSynthKeyPostTap, upSteps, upCount);

                   /* YW-107 策略 2（阶段 1）：若 hold 窗内发生跨进程 HID 升格，立刻向
                    * kCGHIDEventTap 补发带 userData 标记的 FlagsChanged(up) 清零 HIDSystemState */
                   if (addedMask != YWMacPhysModNone)
                   {
                     uint8_t activeOtherHold = yw_mac_synth_mod_currently_held_mask();
                     uint8_t eligibleMask = (uint8_t)(addedMask & (uint8_t)(~activeOtherHold));
                     yw_mac_synth_event_step_st hidSteps[4];
                     size_t hidCount = yw_mac_plan_synthetic_hid_cleanup_steps(
                         physBefore, eligibleMask, physAtRelease, hidSteps);
                     if (hidCount > 0u)
                     {
                       yw_mac_voice_trace(
                           "[orb] synth mod HID escalation cleanup phase=1 added=0x%x hid=0x%x "
                           "steps=%zu",
                           (unsigned)eligibleMask, (unsigned)physAtRelease, hidCount);
                       yw_mac_emit_synth_steps(src, kCGHIDEventTap, hidSteps, hidCount);
                     }
                   }

                   if (src != NULL)
                   {
                     CFRelease(src);
                   }

                   if (addedMask != YWMacPhysModNone)
                   {
                     /* YW-107 策略 2（阶段 2）：+15ms 二次复检封死 IPC 晚到升格竞态，
                      * 剩余 25ms 后递减 inFlight（总宽限严格保持 40ms，且全程屏蔽 IMKit 重入） */
                     int64_t tailGraceMs = kYWSynthModInFlightGraceMs - kYWSynthModHidRecheckMs;
                     dispatch_after(
                         dispatch_time(DISPATCH_TIME_NOW,
                                       kYWSynthModHidRecheckMs * (int64_t)NSEC_PER_MSEC),
                         dispatch_get_main_queue(), ^{
                           uint8_t activeHold = yw_mac_synth_mod_currently_held_mask();
                           uint8_t recheckMask = (uint8_t)(addedMask & (uint8_t)(~activeHold));
                           uint8_t hidNow = yw_mac_read_hid_phys_mod_mask();
                           yw_mac_synth_event_step_st recheckSteps[4];
                           size_t recheckCount = yw_mac_plan_synthetic_hid_cleanup_steps(
                               physBefore, recheckMask, hidNow, recheckSteps);
                           if (recheckCount > 0u)
                           {
                             yw_mac_voice_trace(
                                 "[orb] synth mod HID escalation cleanup phase=2 added=0x%x "
                                 "hid=0x%x steps=%zu",
                                 (unsigned)recheckMask, (unsigned)hidNow, recheckCount);
                             CGEventSourceRef cleanSrc =
                                 CGEventSourceCreate(kCGEventSourceStatePrivate);
                             if (cleanSrc != NULL)
                             {
                               CGEventSourceSetUserData(cleanSrc, kYWSyntheticEventUserData);
                             }
                             yw_mac_emit_synth_steps(cleanSrc, kCGHIDEventTap, recheckSteps,
                                                     recheckCount);
                             if (cleanSrc != NULL)
                             {
                               CFRelease(cleanSrc);
                             }
                           }

                           dispatch_after(
                               dispatch_time(DISPATCH_TIME_NOW,
                                             tailGraceMs * (int64_t)NSEC_PER_MSEC),
                               dispatch_get_main_queue(), ^{
                                 int32_t prev = atomic_fetch_sub(&g_synthModInFlightCount, 1);
                                 if (prev <= 0)
                                 {
                                   atomic_store(&g_synthModInFlightCount, 0);
                                 }
                               });
                         });
                   }
                 });
  return YES;
}

BOOL yw_mac_post_synthetic_key(uint16_t vk, CGEventFlags flags,
                               void (^_Nullable testHandler)(uint16_t, uint64_t))
{
  return yw_mac_post_synthetic_key_hold(vk, flags, 12, testHandler);
}

/* ==================== YWMacVoiceInjector（全局按键监听 + 剪贴板保护式粘贴 + AX 节流引导） ==================== */

static CGEventRef _Nullable yw_mac_injector_key_tap_cb(CGEventTapProxy proxy, CGEventType type,
                                                       CGEventRef event, void *userInfo)
{
  (void)proxy;
  YWMacVoiceInjector *inj = (__bridge YWMacVoiceInjector *)userInfo;
  if (inj == nil)
  {
    return event;
  }
  return [inj handleTapType:type event:event];
}

@implementation YWMacVoiceInjector
{
  CFMachPortRef _keyEventTap;
  CFRunLoopSourceRef _keyEventTapSource;
  id _globalKeyMonitor;
  BOOL (^_onKeyDown)(uint16_t vk, NSEventModifierFlags flags, BOOL isRepeat, BOOL canSwallow);
  NSArray<NSDictionary<NSPasteboardType, NSData *> *> *_savedClipSnapshot;
  NSUInteger _pasteInjectGen;
  NSInteger _lastInjectedChangeCount;
  BOOL _didHintAxForOrb;
  BOOL _hasAxPrompted;
  uint64_t _lastAxPromptMs;
}

- (void)dealloc
{
  [self removeGlobalKeyMonitor];
}

- (BOOL)isKeyMonitorActive
{
  return (_keyEventTap != NULL || _globalKeyMonitor != nil);
}

- (CGEventRef _Nullable)handleTapType:(CGEventType)type event:(CGEventRef _Nullable)event
{
  if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput)
  {
    if (_keyEventTap != NULL)
    {
      CGEventTapEnable(_keyEventTap, true);
    }
    return event;
  }
  if (type != kCGEventKeyDown || event == NULL)
  {
    return event;
  }
  /* 跳过自发合成按键（如 90ms 延迟补发 Return / ⌘V），杜绝速启新无框录音被自己误停 */
  if (yw_mac_is_synthetic_tap_event(event))
  {
    return event;
  }
  uint16_t vk = (uint16_t)CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode);
  BOOL isRepeat = (CGEventGetIntegerValueField(event, kCGKeyboardEventAutorepeat) != 0);
  NSEventModifierFlags nsFlags = yw_mac_ns_flags_from_cg(CGEventGetFlags(event));
  BOOL swallow = (_onKeyDown != nil) ? _onKeyDown(vk, nsFlags, isRepeat, YES) : NO;
  return swallow ? NULL : event;
}

- (void)removeGlobalKeyMonitor
{
  _onKeyDown = nil;
  if (_keyEventTap != NULL)
  {
    CGEventTapEnable(_keyEventTap, false);
    if (_keyEventTapSource != NULL)
    {
      CFRunLoopRemoveSource(CFRunLoopGetMain(), _keyEventTapSource, kCFRunLoopCommonModes);
      CFRelease(_keyEventTapSource);
      _keyEventTapSource = NULL;
    }
    CFMachPortInvalidate(_keyEventTap);
    CFRelease(_keyEventTap);
    _keyEventTap = NULL;
  }
  if (_globalKeyMonitor != nil)
  {
    [NSEvent removeMonitor:_globalKeyMonitor];
    _globalKeyMonitor = nil;
  }
}

- (void)installGlobalKeyMonitorWithAxOverride:(nullable NSNumber *)axOverride
                                       hotkey:(yw_mac_hotkey_st)hotkey
                                    onKeyDown:(BOOL (^)(uint16_t vk, NSEventModifierFlags flags,
                                                        BOOL isRepeat, BOOL canSwallow))onKeyDown
{
  if (_keyEventTap != NULL || _globalKeyMonitor != nil)
  {
    return;
  }
  _onKeyDown = [onKeyDown copy];
  /* YW-040: 仅在无框语音活跃期间按需挂载轻型 CGEventTap（空闲 0 监听）；
   * 有辅助功能权限时可同步吞掉 REC 态 Return，无权限或创建失败则安全降级为只读 NSEvent 监听。 */
  if (axOverride == nil && AXIsProcessTrusted())
  {
    CGEventMask mask = CGEventMaskBit(kCGEventKeyDown);
    CFMachPortRef tap = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap,
                                         kCGEventTapOptionDefault, mask,
                                         yw_mac_injector_key_tap_cb, (__bridge void *)self);
    if (tap != NULL)
    {
      CFRunLoopSourceRef src = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, tap, 0);
      if (src != NULL)
      {
        _keyEventTap = tap;
        _keyEventTapSource = src;
        CFRunLoopAddSource(CFRunLoopGetMain(), _keyEventTapSource, kCFRunLoopCommonModes);
        CGEventTapEnable(_keyEventTap, true);
        yw_mac_voice_trace("Frameless CGEventTap installed (active voice)");
        return;
      }
      CFMachPortInvalidate(tap);
      CFRelease(tap);
    }
    yw_mac_voice_trace("Frameless CGEventTap unavailable -> fallback to NSEvent monitor");
  }
  __weak YWMacVoiceInjector *weakSelf = self;
  _globalKeyMonitor = [NSEvent
      addGlobalMonitorForEventsMatchingMask:NSEventMaskKeyDown
                                    handler:^(NSEvent *ev) {
                                      YWMacVoiceInjector *s = weakSelf;
                                      if (s == nil || ev == nil ||
                                          yw_mac_is_synthetic_tap_event(ev.CGEvent))
                                      {
                                        return;
                                      }
                                      if (yw_event_matches_key_voice_hotkey(ev, hotkey, NO))
                                      {
                                        return;
                                      }
                                      if (s->_onKeyDown != nil)
                                      {
                                        (void)s->_onKeyDown(ev.keyCode, ev.modifierFlags,
                                                            ev.isARepeat, NO);
                                      }
                                    }];
}

- (void)promptAccessibilityIfNeededWithCanPost:(BOOL)canPost
                                   testHandler:(nullable void (^)(void))testHandler
{
  if (canPost)
  {
    return;
  }
  uint64_t now = yw_mac_ctrl_mono_ms();
  if (_hasAxPrompted && now >= _lastAxPromptMs && (now - _lastAxPromptMs) < kYWAxPromptThrottleMs)
  {
    return;
  }
  _hasAxPrompted = YES;
  _lastAxPromptMs = now;
  if (testHandler != nil)
  {
    testHandler();
    return;
  }
  yw_mac_request_ax_prompt_system();
}

- (void)hintAccessibilityOnceIfNeededWithCanPost:(BOOL)canPost
                                     testHandler:(nullable void (^)(void))testHandler
{
  [self promptAccessibilityIfNeededWithCanPost:canPost testHandler:testHandler];
  if (_didHintAxForOrb)
  {
    return;
  }
  _didHintAxForOrb = YES;
  [[YWMacVoiceWindow sharedWindow] showPillToast:@"需在「辅助功能」勾选 Yiwei"
                                           caret:NSZeroRect
                                     durationSec:2.0];
}

- (void)injectTextViaPaste:(NSString *)text
                   delayMs:(int64_t)delayMs
                pasteboard:(nullable NSPasteboard *)pasteboard
               testHandler:(nullable void (^)(NSString *text))testHandler
{
  if (text.length == 0u)
  {
    return;
  }
  if (testHandler != nil)
  {
    testHandler(text);
    return;
  }

  NSPasteboard *pb = pasteboard ?: [NSPasteboard generalPasteboard];
  if (_savedClipSnapshot == nil)
  {
    NSMutableArray<NSDictionary<NSPasteboardType, NSData *> *> *snap = [NSMutableArray array];
    for (NSPasteboardItem *it in pb.pasteboardItems)
    {
      NSMutableDictionary<NSPasteboardType, NSData *> *dict = [NSMutableDictionary dictionary];
      for (NSPasteboardType t in it.types)
      {
        NSData *d = [it dataForType:t];
        if (d != nil)
        {
          dict[t] = d;
        }
      }
      if (dict.count > 0u)
      {
        [snap addObject:dict];
      }
    }
    _savedClipSnapshot = [snap copy];
  }

  [pb clearContents];
  NSPasteboardItem *pasteItem = [[NSPasteboardItem alloc] init];
  [pasteItem setString:text forType:NSPasteboardTypeString];
  [pasteItem setData:[NSData data] forType:@"org.nspasteboard.TransientType"];
  [pasteItem setData:[NSData data] forType:@"org.nspasteboard.AutoGeneratedType"];
  [pb writeObjects:@[ pasteItem ]];
  _lastInjectedChangeCount = pb.changeCount;
  _pasteInjectGen++;
  NSUInteger myGen = _pasteInjectGen;

  /* 写入剪贴板后延迟 delayMs 统一收口到闭合合成快捷键通道投递 ⌘V（holdMs=15） */
  int64_t waitMs = (delayMs >= 30) ? delayMs : 30;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(waitMs * NSEC_PER_MSEC)),
                 dispatch_get_main_queue(), ^{
                   (void)yw_mac_post_synthetic_key_hold((uint16_t)kVK_ANSI_V,
                                                        kCGEventFlagMaskCommand, 15, nil);
                 });

  __weak YWMacVoiceInjector *weakSelf = self;
  NSPasteboard *restorePb = pasteboard;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(650 * NSEC_PER_MSEC)),
                 dispatch_get_main_queue(), ^{
                   YWMacVoiceInjector *s = weakSelf;
                   if (s == nil || s->_pasteInjectGen != myGen || s->_savedClipSnapshot == nil)
                   {
                     return;
                   }
                   NSPasteboard *curPb = restorePb ?: [NSPasteboard generalPasteboard];
                   if (curPb.changeCount == s->_lastInjectedChangeCount)
                   {
                     NSMutableArray<NSPasteboardItem *> *restored = [NSMutableArray array];
                     for (NSDictionary<NSPasteboardType, NSData *> *dict in s->_savedClipSnapshot)
                     {
                       NSPasteboardItem *ri = [[NSPasteboardItem alloc] init];
                       for (NSPasteboardType t in dict)
                       {
                         [ri setData:dict[t] forType:t];
                       }
                       [restored addObject:ri];
                     }
                     [curPb clearContents];
                     if (restored.count > 0u)
                     {
                       [curPb writeObjects:restored];
                     }
                   }
                   s->_savedClipSnapshot = nil;
                 });
}

@end
