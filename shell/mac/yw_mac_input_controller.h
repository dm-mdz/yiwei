/**
 ******************************************************************************
 * @file    yw_mac_input_controller.h
 * @brief   macOS 14+ IMKit 极薄输入控制器（按键/光标/焦点/密码框/80ms
 * Fail-Open/语音上屏与8s回退）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_MAC_INPUT_CONTROLLER_H
#define YW_MAC_INPUT_CONTROLLER_H

#import <Cocoa/Cocoa.h>
#import <InputMethodKit/InputMethodKit.h>
#import "yw_mac_global_voice_coord.h"
#import "yw_mac_uds_client.h"

NS_ASSUME_NONNULL_BEGIN

/* 规范修饰键转换辅助 */
uint32_t yw_mac_canonical_mods(NSEventModifierFlags flags);

/* 微上下文感知纯逻辑辅助（句中插字尾句号剥离 + 光标前 100 字内邻近英文/技术词提取） */
/* YW_TEST_HOOK */
BOOL yw_mac_is_mid_sentence_following_char(unichar ch);
NSString *yw_mac_apply_mid_sentence_trim(NSString *text, BOOL midSentenceInsert);
/* YW_TEST_HOOK */
NSArray<NSString *> *yw_mac_extract_context_terms(NSString *_Nullable precedingText,
                                                  NSUInteger maxTerms);

/* YW-039: 录音/转写期间按普通键是否打断语音（NSUserDefaults 本地偏好，默认 YES） */
extern NSString *const YWMacVoiceKeyInterruptDefaultsKey;
BOOL yw_mac_voice_key_interrupt_enabled(void);
void yw_mac_set_voice_key_interrupt_enabled(BOOL enabled);

@class YWMacStatusPopover;

@interface YiweiInputController : IMKInputController <YWMacUdsClientObserver>

@property(nonatomic, assign, readonly) uint64_t sessionId;
@property(nonatomic, assign, readonly) uint32_t currentPageGen;
@property(nonatomic, assign, readonly) BOOL hasPreedit;
@property(nonatomic, assign, readonly) BOOL isVoiceActive;
@property(nonatomic, assign, readonly) BOOL isVoiceHandsFree;
@property(nonatomic, assign, readonly) BOOL isVoiceStopping;
@property(nonatomic, assign, readonly) NSUInteger lastCommittedVoiceLen;

/* 允许测试覆盖底层 IPC 客户端、设置窗、安全输入态与单调时钟（生产态自动使用真实系统实现） */
+ (YWMacUdsClient *)sharedImeClient;
+ (void)setSharedImeClientForTesting:(nullable YWMacUdsClient *)client;
+ (YWMacStatusPopover *)sharedStatusPopover;
+ (void)setSharedStatusPopoverForTesting:(nullable YWMacStatusPopover *)popover;
+ (void)setSecureInputOverrideForTesting:(nullable NSNumber *)overrideValue;
+ (void)setMicAuthStatusOverrideForTesting:(nullable NSNumber *)overrideStatus;
+ (void)setMonoClockOverrideForTesting:(nullable uint64_t (^)(void))clockBlock;

@end

@interface YiweiInputController (YWMacMenu)
/* 系统原生输入法单图标下拉菜单（0 阻塞动态构建） */
- (NSMenu *)menu;
@end

@interface YiweiInputController (YWMacVoicePublic)
/* 接收 Carbon 全局语音热键转发（带 60ms 防重触发去重，支持按下与松开） */
- (void)handleGlobalVoiceHotkeyPressed;
- (void)handleGlobalVoiceHotkeyReleased;
/* 接收悬浮球主球轻点切换（REC 停录 / ASR 保底落字 / IDLE 免提开录） */
- (void)handleFloatingVoiceToggle;
/* 单修饰键延迟起录到点检查（防短按闪烁，供主队列定时器与单测复用） */
- (BOOL)pollSingleModHoldIfDue;

/* 悬浮控台球快捷文本操作（聚焦 IMKit 框回退通道） */
- (BOOL)performOrbDeleteChar;
- (BOOL)performOrbDeleteWord;
- (BOOL)performOrbSendReturn;
@end

NS_ASSUME_NONNULL_END

#endif /* YW_MAC_INPUT_CONTROLLER_H */
