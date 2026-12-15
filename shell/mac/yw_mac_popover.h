/**
 ******************************************************************************
 * @file    yw_mac_popover.h
 * @brief   macOS 独立宣纸白设置窗与状态同步管理器（单图标模式默认零额外 NSStatusItem）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_MAC_POPOVER_H
#define YW_MAC_POPOVER_H

#import <Cocoa/Cocoa.h>
#import "yw_mac_remote_asr.h"
#import "yw_mac_theme.h"
#import "yw_mac_uds_client.h"

NS_ASSUME_NONNULL_BEGIN

/* 探测 <modelDir>/qwen3-asr-0.6b-int8-yiwei 现役单模型 4 个必备文件是否就绪（支持符号链接） */
BOOL yw_mac_probe_qwen3_asr_ready(NSString *_Nullable modelDir);

/* 探测 <modelDir>/sensevoice-small-yiwei 单模型必备文件是否就绪（model.int8.onnx 或 model.onnx +
 * tokens.txt） */
BOOL yw_mac_probe_sensevoice_asr_ready(NSString *_Nullable modelDir);

/* 单测隔离默认模型根目录（传 nil 恢复 ~/Library/Application Support/Yiwei/models） */
/* YW_TEST_HOOK */
void yw_mac_set_default_model_dir_for_testing(NSString *_Nullable dir);

@interface YWMacStatusPopover
    : NSObject <YWMacUdsClientObserver, NSPopoverDelegate, NSWindowDelegate>

@property(nonatomic, strong, readonly) YWMacUdsClient *client;
@property(nonatomic, strong, readonly) NSPopover *popover;
@property(nonatomic, strong, readonly) NSPanel *settingsWindow;
@property(nonatomic, strong, readonly, nullable) NSPanel *aboutPanel;
@property(nonatomic, strong, readonly, nullable) NSPanel *remoteAsrPanel;
@property(nonatomic, assign, readonly) BOOL isSettingsWindowVisible;
@property(nonatomic, assign, readonly) BOOL hasInstalledStatusItem;
@property(nonatomic, assign, readonly) CGFloat popoverWidth;
@property(nonatomic, assign, readonly) CGFloat settingsWindowWidth;
@property(nonatomic, assign, readonly) BOOL expanded;
@property(nonatomic, assign, readonly) BOOL hasSecurityAlert;
@property(nonatomic, assign, readonly) BOOL hasUpdateAvailable;
@property(nonatomic, assign, readonly) BOOL isRecording;
@property(nonatomic, assign, readonly) yw_mac_badge_state_st currentBadgeState;
@property(nonatomic, strong, readonly) YWMacSettingsSnapshot *snapshot;
@property(nonatomic, strong, readonly) YWMacUpdaterInfo *updaterInfo;
@property(nonatomic, copy, readonly) NSArray<NSString *> *hotwords;
@property(nonatomic, copy, readonly) NSArray<YWMacAudioDevice *> *audioDevices;
@property(nonatomic, assign, readonly) BOOL recordingHotkey;
@property(nonatomic, assign, readonly) BOOL voiceKeyInterruptEnabled;
@property(nonatomic, copy, readonly, nullable) NSString *hotkeyHint;
@property(nonatomic, copy, nullable) void (^onHotkeyStateChanged)(void);
/* 单测可注入删除模型二次确认回调；nil 时使用系统原生 NSAlert 二次确认防误删 */
@property(nonatomic, copy, nullable) BOOL (^confirmModelDeleteHandler)(NSString *modelId);

/* 生产态单图标共享实例（默认 installStatusItem=NO，仅保留系统原生输入法 1 个 6 苇图标） */
+ (instancetype)sharedPopover;

/* 指定 IPC 客户端构造（支持显式 installStatusItem=YES 兼容测试/图标校验） */
- (instancetype)initWithClient:(YWMacUdsClient *)client installStatusItem:(BOOL)installStatusItem;

- (void)installStatusItem;
- (void)refreshFromDaemon;
- (void)refreshAudioDevices;
- (void)refreshAppearance;
- (void)toggleExpanded;
- (void)setExpanded:(BOOL)expanded;
- (void)updateStatusIcon;

/* 独立宣纸白原生设置窗与关于窗控制（供 YiweiInputController 原生菜单直接调用） */
- (void)showSettingsWindow;
- (void)showSettingsWindowExpanded:(BOOL)expanded focusHotwordInput:(BOOL)focusHotword;
- (void)closeSettingsWindow;
- (void)showAboutPanel;
- (void)closeAboutPanel;
- (void)showRemoteAsrPanel;
- (void)closeRemoteAsrPanel;
- (BOOL)isRemoteAsrEnabled;
- (NSString *)remoteAsrSummaryText;

/* 菜单动作同步刷新本地快照与独立设置窗 UI */
- (void)applyLanguageFromMenu:(YWMacLang)lang;
- (void)applyVoiceEnabledFromMenu:(BOOL)enabled;
- (void)applyVoiceLangFromMenu:(YWMacVoiceLang)lang;
- (void)applyVoiceMicFromMenu:(NSString *)deviceName;
- (void)applyAsrModelFromMenu:(NSString *)modelId;
- (void)applyVoiceFloatBtnFromMenu:(BOOL)enabled;

/* 语音热键录制器控制与事件入口（同时供本地事件监听与单测复用） */
- (void)beginRecordingHotkey;
- (void)stopRecordingHotkey;
- (BOOL)handleHotkeyRecordEvent:(NSEvent *)event;

@end

NS_ASSUME_NONNULL_END

#endif /* YW_MAC_POPOVER_H */
