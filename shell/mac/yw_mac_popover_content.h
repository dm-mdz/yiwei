/**
 ******************************************************************************
 * @file    yw_mac_popover_content.h
 * @brief   macOS 宣纸白设置窗浮动面板子类、进度/角标小控件与内容视图控制器内部接口。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_MAC_POPOVER_CONTENT_H
#define YW_MAC_POPOVER_CONTENT_H

#import <Cocoa/Cocoa.h>
#import "yw_mac_popover.h"

NS_ASSUME_NONNULL_BEGIN

/* 允许在 LSBackgroundOnly=true IMKit 进程中作为非激活浮动面板成为 Key 窗口并支持 Esc 关闭 */
@interface YWMacSettingsPanel : NSPanel
@property(nonatomic, copy, nullable) void (^onEscapeClose)(void);
@end

/* 4px 苇金/警示红进度条（1:1 对齐 UI 原型） */
@interface YWMacProgressBar : NSView
@property(nonatomic, assign) double progress;
@property(nonatomic, assign) BOOL isError;
@end

/* 小圆点视图：红点仅限安全篡改/严重错误，蓝点用于版本更新 */
@interface YWMacDotView : NSView
@property(nonatomic, strong, nullable) NSColor *dotColor;
@end

@interface YWMacPopoverContentController : NSViewController
@property(nonatomic, weak) YWMacStatusPopover *owner;
@property(nonatomic, assign) CGFloat contentWidth;
- (void)rebuildUI;
- (NSString *)currentHotwordInputText;
- (void)clearHotwordInput;
- (void)focusHotwordInputInWindow:(nullable NSWindow *)window;
@end

/* YWMacStatusPopover 供内容控制器读取的内部状态接口 */
@interface YWMacStatusPopover (YWPopoverInternal)
@property(nonatomic, strong) YWMacSettingsSnapshot *snapshot;
@property(nonatomic, strong) YWMacUpdaterInfo *updaterInfo;
@property(nonatomic, copy) NSArray<NSString *> *hotwords;
@property(nonatomic, copy) NSArray<YWMacAudioDevice *> *audioDevices;
@property(nonatomic, assign) BOOL hotwordDrawerOpen;
@property(nonatomic, assign) BOOL recordingHotkey;
@property(nonatomic, copy, nullable) NSString *hotkeyHint;
@property(nonatomic, copy, nullable) NSString *tamperWarningText;
- (NSInteger)primaryAsrModelIndex;
- (void)onDownloadModel:(NSButton *)sender;
- (void)onCancelModel:(NSButton *)sender;
- (void)onDeleteModel:(NSButton *)sender;
- (void)onOpenRemoteAsr:(id)sender;
- (void)updateSettingsWindowContentHeight:(CGFloat)contentHeight isDark:(BOOL)isDark;
@end

NS_ASSUME_NONNULL_END

#endif /* YW_MAC_POPOVER_CONTENT_H */
