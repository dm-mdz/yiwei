/**
 ******************************************************************************
 * @file    yw_mac_voice_window.h
 * @brief   macOS 一体化语音单行紧凑浮条视图、窗口与多屏相对锚点辅助。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_MAC_VOICE_WINDOW_H
#define YW_MAC_VOICE_WINDOW_H

#import <Cocoa/Cocoa.h>
#import "yw_mac_theme.h"
#import "yw_mac_uds_client.h"

NS_ASSUME_NONNULL_BEGIN

/* YW-042: 按 Unicode 组合字符序列（字素）安全截取末 maxChars 字预览，压平换行，绝不劈半多字节/代理对 */
/* YW_TEST_HOOK */
NSString *yw_mac_tail_preview_text(NSString *_Nullable text, NSUInteger maxChars);

/* 语音胶囊多屏相对锚点纯逻辑辅助（relX in [0,1]，bottomInset 为距 visibleFrame 底边 pt） */
/* YW_TEST_HOOK */
void yw_mac_voice_anchor_to_relative(NSPoint anchorMidBottom, NSRect visibleFrame,
                                     CGFloat *_Nullable outRelX,
                                     CGFloat *_Nullable outBottomInset);
/* YW_TEST_HOOK */
NSRect yw_mac_voice_frame_for_relative_anchor(CGFloat relX, CGFloat bottomInset,
                                              NSSize panelSize, NSRect visibleFrame);

/* ==================== 语音单行紧凑浮条（同款 9px 圆角与纸白/深岩灰材质） ==================== */

@interface YWMacVoiceBarView : NSView

@property(nonatomic, assign) YWMacVoiceState voiceState;
@property(nonatomic, assign) uint8_t audioLevel;
@property(nonatomic, assign) YWMacVoiceLang voiceLang;
@property(nonatomic, copy, nullable) NSString *voiceMicDevice;
@property(nonatomic, copy, nullable) NSString *previewText;
@property(nonatomic, copy, nullable) NSString *warnText;
@property(nonatomic, copy, nullable) NSString *pillToastText;
@property(nonatomic, copy, nullable) NSString *copyableText;
@property(nonatomic, copy, nullable) NSString *copiedFeedbackLabel;
@property(nonatomic, assign) BOOL copiedFeedback;
@property(nonatomic, assign) BOOL showLivePreviewInRec;
@property(nonatomic, assign, readonly) NSRect modeCapsuleRect;
@property(nonatomic, copy, nullable) void (^onCancel)(void);
@property(nonatomic, copy, nullable) void (^onStop)(void);
@property(nonatomic, copy, nullable) void (^onCopy)(NSString *fullText);
@property(nonatomic, copy, nullable) void (^onDismiss)(void);
@property(nonatomic, copy, nullable) void (^onSelectVoiceLang)(YWMacVoiceLang lang);
@property(nonatomic, copy, nullable) NSArray<YWMacAudioDevice *> * (^onFetchAudioDevices)(void);
@property(nonatomic, copy, nullable) void (^onSelectMicDevice)(NSString *deviceName);
@property(nonatomic, copy, nullable) void (^onDragMoved)(NSRect newFrame);
@property(nonatomic, copy, nullable) void (^onDragEnded)(NSRect finalFrame);
@property(nonatomic, strong, nullable) NSNumber *forcedDarkAppearance;
@property(nonatomic, assign, readonly) CGFloat smoothedEnvelope;

- (NSSize)measureFittingSize;
- (NSString *)renderedBubbleText;
- (void)resetLevelHistory;
- (CGFloat)barHeightAtIndex:(NSUInteger)index;
- (BOOL)showsModeCapsule;
- (NSString *)modeCapsuleLabel;
- (BOOL)shouldDismissOnRightClick;

@end

@interface YWMacVoiceWindow : NSObject

@property(nonatomic, assign, readonly) BOOL isVisible;
@property(nonatomic, assign, readonly) BOOL isCopyableMode;
@property(nonatomic, assign, readonly) YWMacVoiceState currentState;
@property(nonatomic, assign, readonly) NSTimeInterval pendingAutoHideDurationSec;
@property(nonatomic, assign, readonly) NSRect panelFrame;
@property(nonatomic, assign, readonly) CGFloat anchorRelX;
@property(nonatomic, assign, readonly) CGFloat anchorBottomInset;
@property(nonatomic, assign, readonly) NSPoint anchorMidBottom;
@property(nonatomic, strong, readonly) NSPanel *panel;
@property(nonatomic, strong, readonly) YWMacVoiceBarView *voiceView;

+ (instancetype)sharedWindow;
+ (void)setPersistAnchorForTesting:(BOOL)persist;
- (void)resetAnchorForTesting;
- (void)setAnchorMidBottomForTesting:(NSPoint)anchor;
- (void)setRelativeAnchorForTestingRelX:(CGFloat)relX bottomInset:(CGFloat)bottomInset;

- (void)updateWithVoiceEvent:(YWMacVoiceEvent *)event
                       caret:(NSRect)caret
                    onCancel:(void (^_Nullable)(void))onCancel;

/* 同步浮条语种胶囊显示与点击切换回调 */
- (void)syncVoiceLang:(YWMacVoiceLang)voiceLang
         onSelectLang:(void (^_Nullable)(YWMacVoiceLang lang))onSelectLang;

/* 同步右键菜单麦克风选择子菜单回调与当前锁定麦名称 */
- (void)syncMicDevice:(nullable NSString *)micDevice
         fetchDevices:(NSArray<YWMacAudioDevice *> * (^_Nullable)(void))fetchDevices
          onSelectMic:(void (^_Nullable)(NSString *deviceName))onSelectMic;

/* 无输入框场景终态：展示整理稿预览 + 「复制」按钮，点浮条任意处即复制并在 1s 后收起 */
- (void)showCopyableResult:(NSString *)fullText
                     caret:(NSRect)caret
                pasteboard:(nullable NSPasteboard *)pasteboard
                    onCopy:(void (^_Nullable)(NSString *copiedText))onCopy;

- (void)showCopyableResult:(NSString *)fullText
                     caret:(NSRect)caret
               copiedLabel:(nullable NSString *)copiedLabel
                pasteboard:(nullable NSPasteboard *)pasteboard
                    onCopy:(void (^_Nullable)(NSString *copiedText))onCopy;

/* 底部小药丸原地轻提示（不弹系统弹窗、不抢焦点，1.5s 自动淡出隐藏；新录音立即打断） */
- (void)showPillToast:(NSString *)message caret:(NSRect)caret durationSec:(NSTimeInterval)sec;

/* 在 Idle 态短暂弹出麦克风/语音错误提示（避免静默失效） */
- (void)showTemporaryWarning:(NSString *)message
                       caret:(NSRect)caret
                 durationSec:(NSTimeInterval)sec;

- (void)hide;

@end

NS_ASSUME_NONNULL_END

#endif /* YW_MAC_VOICE_WINDOW_H */
