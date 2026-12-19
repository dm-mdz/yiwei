/**
 ******************************************************************************
 * @file    yw_mac_voice_inject.h
 * @brief   macOS 语音协调器系统底层辅助（Carbon/CG 键码转换、AX 焦点探测、合成键与保护式剪贴板粘贴注入）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_MAC_VOICE_INJECT_H
#define YW_MAC_VOICE_INJECT_H

#import <Cocoa/Cocoa.h>
#import <CoreGraphics/CoreGraphics.h>
#import "yw_mac_input_controller_internal.h"
#import "yw_mac_uds_client.h"

NS_ASSUME_NONNULL_BEGIN

/* Carbon / CG 键码与修饰键转换 */
BOOL yw_mac_carbon_hotkey_from_hk(yw_mac_hotkey_st hk, UInt32 *outVk, UInt32 *outMods);
BOOL yw_mac_vk_flags_match_voice_hotkey(uint16_t vk, NSEventModifierFlags flags,
                                        yw_mac_hotkey_st hk);

/* 8 个物理修饰键精确位图（低层合成快捷键差集规划与保护物理按键） */
typedef NS_OPTIONS(uint8_t, YWMacPhysModMask) {
  YWMacPhysModNone = 0u,
  YWMacPhysModLCtrl = 1u << 0,  /* kVK_Control (59),      devBit=0x00000001 */
  YWMacPhysModRCtrl = 1u << 1,  /* kVK_RightControl (62), devBit=0x00002000 */
  YWMacPhysModLShift = 1u << 2, /* kVK_Shift (56),        devBit=0x00000002 */
  YWMacPhysModRShift = 1u << 3, /* kVK_RightShift (60),   devBit=0x00000004 */
  YWMacPhysModLOpt = 1u << 4,   /* kVK_Option (58),       devBit=0x00000020 */
  YWMacPhysModROpt = 1u << 5,   /* kVK_RightOption (61),  devBit=0x00000040 */
  YWMacPhysModLCmd = 1u << 6,   /* kVK_Command (55),      devBit=0x00000008 */
  YWMacPhysModRCmd = 1u << 7,   /* kVK_RightCommand (54), devBit=0x00000010 */
};

/* 闭合合成快捷键事件步骤描述 */
typedef struct
{
  CGEventType type;
  uint16_t vk;
  BOOL keyDown;
  CGEventFlags flags;
} yw_mac_synth_event_step_st;

/* 合成按键注入 */
BOOL yw_mac_post_synthetic_key_hold(uint16_t vk, CGEventFlags flags, int64_t upDelayMs,
                                    void (^_Nullable testHandler)(uint16_t, uint64_t));
BOOL yw_mac_post_synthetic_key(uint16_t vk, CGEventFlags flags,
                               void (^_Nullable testHandler)(uint16_t, uint64_t));
BOOL yw_mac_is_synthetic_key_in_flight(void);

/* 纯函数计划器：供单测离线验证不同物理修饰态下的精确事件序列 */
/* YW_TEST_HOOK */
size_t yw_mac_plan_synthetic_key_down_steps(uint16_t vk, CGEventFlags reqFlags,
                                            uint8_t physMaskBefore,
                                            yw_mac_synth_event_step_st outSteps[_Nullable 6],
                                            uint8_t *_Nullable outAddedMask);
/* YW_TEST_HOOK */
size_t yw_mac_plan_synthetic_key_up_steps(uint16_t vk, CGEventFlags reqFlags,
                                          uint8_t physMaskBefore, uint8_t addedMask,
                                          uint8_t physMaskAtRelease,
                                          yw_mac_synth_event_step_st outSteps[_Nullable 6]);
/* YW_TEST_HOOK */
size_t yw_mac_plan_synthetic_hid_cleanup_steps(uint8_t physMaskBefore, uint8_t addedMask,
                                               uint8_t hidMaskAfterRelease,
                                               yw_mac_synth_event_step_st outSteps[_Nullable 4]);

/* 低层 CGEvent 发射器钩子（仅测试注入，nil 时走真实 CGEventPost(kCGSessionEventTap, ev)） */
typedef void (^YWMacSynthCgEmitBlock)(CGEventTapLocation tap, CGEventRef ev);
/* YW_TEST_HOOK */
void yw_mac_set_synthetic_cg_emitter_for_testing(YWMacSynthCgEmitBlock _Nullable emitter,
                                                 NSNumber *_Nullable physModMaskOverride,
                                                 NSNumber *_Nullable axTrustedOverride);

/* 剪贴板保护式粘贴注入、全局按键监听(CGEventTap/NSEvent)与 AX 引导节流器 */
@interface YWMacVoiceInjector : NSObject

@property(nonatomic, assign, readonly) BOOL isKeyMonitorActive;

- (CGEventRef _Nullable)handleTapType:(CGEventType)type event:(CGEventRef _Nullable)event;

- (void)installGlobalKeyMonitorWithAxOverride:(nullable NSNumber *)axOverride
                                       hotkey:(yw_mac_hotkey_st)hotkey
                                    onKeyDown:(BOOL (^)(uint16_t vk, NSEventModifierFlags flags,
                                                        BOOL isRepeat, BOOL canSwallow))onKeyDown;
- (void)removeGlobalKeyMonitor;
- (void)promptAccessibilityIfNeededWithCanPost:(BOOL)canPost
                                   testHandler:(nullable void (^)(void))testHandler;
- (void)hintAccessibilityOnceIfNeededWithCanPost:(BOOL)canPost
                                     testHandler:(nullable void (^)(void))testHandler;
- (void)injectTextViaPaste:(NSString *)text
                   delayMs:(int64_t)delayMs
                pasteboard:(nullable NSPasteboard *)pasteboard
               testHandler:(nullable void (^)(NSString *text))testHandler;

@end

NS_ASSUME_NONNULL_END

#endif /* YW_MAC_VOICE_INJECT_H */
