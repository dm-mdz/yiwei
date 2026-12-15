/**
 ******************************************************************************
 * @file    yw_mac_global_voice_coord.h
 * @brief   macOS 全局语音热键协调器（Carbon RegisterEventHotKey + 无框语音浮条 + 悬浮控台球动作）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_MAC_GLOBAL_VOICE_COORD_H
#define YW_MAC_GLOBAL_VOICE_COORD_H

#import <Cocoa/Cocoa.h>
#import <CoreGraphics/CoreGraphics.h>
#import "yw_mac_uds_client.h"

NS_ASSUME_NONNULL_BEGIN

/* 自发合成事件专用 kCGEventSourceUserData 标记与无框 CGEventTap 跳过判定 */
/* YW_TEST_HOOK */
int64_t yw_mac_synthetic_event_user_data_tag(void);
BOOL yw_mac_is_synthetic_tap_event(CGEventRef _Nullable event);

@class YWMacStatusPopover;

/* 全局语音热键协调器（Carbon RegisterEventHotKey，0 辅助功能权限）：
 * - 有焦点输入框时转发给当前活跃 YiweiInputController；
 * - 无输入框场景（桌面/PDF/阅读区）走无框语音浮条 + 点一下即复制。 */
@interface YWMacGlobalVoiceCoordinator : NSObject <YWMacUdsClientObserver>

@property(nonatomic, assign, readonly) BOOL isHotkeyRegistered;
@property(nonatomic, assign, readonly) BOOL isSingleModMonitorActive;
@property(nonatomic, assign, readonly) BOOL isFramelessActive;
@property(nonatomic, assign, readonly) BOOL isFramelessAwaitingFinal;
@property(nonatomic, assign, readonly) BOOL isFramelessTargetEditable;
@property(nonatomic, assign, readonly) BOOL isKeyMonitorActive;
@property(nonatomic, assign, readonly) uint64_t framelessUtterId;
@property(nonatomic, strong, nullable) NSPasteboard *pasteboardForTesting;
@property(nonatomic, copy, nullable) void (^onCopyForTesting)(NSString *copiedText);
@property(nonatomic, strong, nullable) NSNumber *axEditableOverrideForTesting;
@property(nonatomic, strong, nullable) NSNumber *axTrustedOverrideForTesting;
@property(nonatomic, copy, nullable) void (^pasteInjectHandlerForTesting)(NSString *text);
@property(nonatomic, copy, nullable) void (^orbKeyEventHandlerForTesting)
    (uint16_t vk, uint64_t flags);
@property(nonatomic, copy, nullable) void (^axPromptHandlerForTesting)(void);

+ (instancetype)sharedCoordinator;
- (void)startWithClient:(YWMacUdsClient *)client popover:(nullable YWMacStatusPopover *)popover;
- (void)syncHotkeyFromSnapshot:(nullable YWMacSettingsSnapshot *)snapshot;
- (void)suspendGlobalHotkey;
- (void)resetFramelessState;
- (void)handleGlobalHotkeyTriggered;
- (void)handleGlobalHotkeyReleased;
- (void)handleGlobalFlagsChangedKeyCode:(uint16_t)vk flags:(NSEventModifierFlags)flags;
- (void)handleGlobalSingleModTaintKeyDown;
- (BOOL)pollSingleModHoldIfDue;
- (void)handleFloatingButtonToggle;
- (void)handleOrbDeleteChar;
- (void)handleOrbDeleteWord;
- (void)handleOrbUndoLastSentence;
- (void)handleOrbSendReturn;
- (void)handleGlobalEscapePressed;
- (BOOL)handleFramelessKeyDownKeyCode:(uint16_t)vk
                                flags:(NSEventModifierFlags)flags
                             isRepeat:(BOOL)isRepeat
                           canSwallow:(BOOL)canSwallow;

@end

NS_ASSUME_NONNULL_END

#endif /* YW_MAC_GLOBAL_VOICE_COORD_H */
