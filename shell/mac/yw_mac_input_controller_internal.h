/**
 ******************************************************************************
 * @file    yw_mac_input_controller_internal.h
 * @brief   YiweiInputController 与 YWMacGlobalVoiceCoordinator 之间共享的内部接口与状态。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_MAC_INPUT_CONTROLLER_INTERNAL_H
#define YW_MAC_INPUT_CONTROLLER_INTERNAL_H

#import "yw_mac_input_controller.h"

NS_ASSUME_NONNULL_BEGIN

static const NSRange kYWNotFoundRange = {NSNotFound, NSNotFound};

typedef NS_ENUM(NSInteger, YWMacAxFocusState) {
  YWMacAxFocusNone = 0,               /* 未知：AX 未授权或读不到焦点元素 */
  YWMacAxFocusEditable = 1,           /* 真实可编辑文本控件 */
  YWMacAxFocusSecure = 2,             /* 密码框 / 安全输入 */
  YWMacAxFocusExplicitNonEditable = 4 /* AX 明确读出非编辑容器/控件（如 Electron 空白区） */
};

/* 跨文件共享内部辅助函数 */
YWMacAxFocusState yw_mac_ax_focused_editable_state(void);
void yw_mac_voice_trace(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
NSString *yw_mac_voice_warn_message(int32_t code);
uint64_t yw_mac_ctrl_mono_ms(void);
void yw_mac_run_on_main(void (^block)(void));
BOOL yw_mac_ensure_mic_permission(NSRect caret);
void yw_mac_probe_ax_micro_context(BOOL *_Nullable outMidSentence,
                                   NSArray<NSString *> *_Nullable *_Nullable outTerms);
BOOL yw_event_matches_key_voice_hotkey(NSEvent *event, yw_mac_hotkey_st hk, BOOL isKeyUp);
BOOL yw_mac_single_mod_match(uint16_t vk, NSEventModifierFlags flags, yw_mac_hotkey_st hk,
                             BOOL *_Nullable outDown, BOOL *_Nullable outOtherModsHeld);
BOOL yw_mac_is_modifier_vk(uint16_t vk);
void yw_mac_trace_voice_ui_if_changed(BOOL bubble, NSString *_Nullable preview,
                                      YWMacVoiceState state);

BOOL yw_mac_has_ime_client_override(void);
NSNumber *_Nullable yw_mac_secure_input_override(void);
NSNumber *_Nullable yw_mac_mic_auth_status_override(void);
YiweiInputController *_Nullable yw_mac_active_focused_controller(void);
YWMacGlobalVoiceCoordinator *_Nullable yw_mac_active_global_voice_coord(void);
void yw_mac_set_active_global_voice_coord(YWMacGlobalVoiceCoordinator *_Nullable coord);

@interface YWMacGlobalVoiceCoordinator (YWInternalFakeFocus)
- (BOOL)canPostSyntheticShiftReturnForVoice;
- (BOOL)postSyntheticShiftReturnForVoice;
- (void)noteVoiceHotkeyTriggerAtMs:(uint64_t)tsMs;
- (void)preserveUncommittedFramelessTextBeforeReset;
- (void)copyFallbackTextSilently:(NSString *)text;
- (void)copyFallbackTextWithToast:(NSString *)text;
- (void)adoptLiveRecordingUtterId:(uint64_t)utterId
                        accumText:(nullable NSString *)accumText
                      previewText:(nullable NSString *)previewText;
- (BOOL)claimLiveRecordingUtterId:(uint64_t *)outUtterId
                     outAccumText:(NSString *_Nullable *_Nullable)outAccum
                   outPreviewText:(NSString *_Nullable *_Nullable)outPreview;
- (void)adoptPendingFakeFocusUtterId:(uint64_t)utterId
                           accumText:(nullable NSString *)accumText
                         previewText:(nullable NSString *)previewText;
- (void)dismissFramelessUtterId:(uint64_t)utterId;
@end

@interface YiweiInputController ()
{
@package
  uint64_t _sessionId;
  uint32_t _currentPageGen;
  BOOL _hasPreedit;
  BOOL _isVoiceActive;
  YWMacUdsClient *_ipc;
  NSEventModifierFlags _lastFlags;
  uint64_t _shiftDownMs;
  BOOL _shiftArmed;
  YWMacModKey _shiftSide;
  BOOL _didSyncOnce;
  BOOL _voiceEnabled;
  YWMacVoiceLang _voiceLang;
  yw_mac_hotkey_st _voiceHotkey;
  uint64_t _voiceHkDownMs;
  uint64_t _voiceLastTapMs;
  uint64_t _lastVoiceKeyTriggerMs;
  BOOL _voiceHandsFree;
  BOOL _voiceStopping;
  BOOL _voiceKeyDownActive;
  BOOL _suppressNextVoiceKeyUp;
  BOOL _voiceSingleModDown;
  BOOL _voiceSingleModDirty;
  uint64_t _voiceSingleModTimerGen;
  uint64_t _activeUtterId;
  uint64_t _dismissedUtterId;
  uint64_t _dismissedUtterRing[4];
  NSUInteger _dismissedRingIdx;
  uint64_t _stoppingUtterId;
  NSUInteger _lastCommittedVoiceLen;
  BOOL _voiceFakeFocusMode;
  BOOL _voiceMidSentenceInsert;
  NSMutableString *_voiceFakeFocusAccum;
  NSString *_voiceFakeFocusLastPreview;
  BOOL _hasCachedCaret;
  NSRect _cachedCaretRect;
  YWMacVoiceState _lastVoiceWindowState;
  NSString *_lastImePreedit;
  NSString *_lastVoicePreedit;
  BOOL _isFocused;
  __weak id _lastTextClient;
}
/* 核心 IMKit 内部方法（yw_mac_input_controller.m） */
- (BOOL)isSecureInputActive;
- (NSRect)caretRectForClient:(nullable id<IMKTextInput>)client;
- (NSRect)cachedCaretRectForClient:(nullable id<IMKTextInput>)client
                      forceRefresh:(BOOL)forceRefresh;
- (void)refreshPopoverIfFailOpen;
- (void)ensureSyncedSnapshot;
- (void)clearPreeditOnClient:(nullable id<IMKTextInput>)client;
- (void)applyCandPage:(YWMacCandPage *)page toClient:(id<IMKTextInput>)client;
- (void)recordDismissedUtterId:(uint64_t)uid;
- (void)clearDismissedUtterId:(uint64_t)uid;
- (BOOL)isDismissedUtterId:(uint64_t)uid;
- (void)markUnfocusedBySwitch;
- (void)handoffLiveRecordingOnSwitch;
@end

@interface YiweiInputController (YWMacVoiceInternal)
- (void)clearPreeditForVoiceWakeOnClient:(nullable id<IMKTextInput>)client;
- (void)probeMicroContextForClient:(nullable id<IMKTextInput>)client
                    outMidSentence:(BOOL *)outMidSentence
                          outTerms:(NSArray<NSString *> *_Nullable *_Nullable)outTerms;
- (BOOL)isClientRealEditableForVoice:(nullable id<IMKTextInput>)client;
- (BOOL)isClientRealEditableForVoice:(nullable id<IMKTextInput>)client
                          outAxState:(nullable YWMacAxFocusState *)outAxState;
- (void)syncFakeFocusClipboardSilently:(NSString *)text;
- (void)copyFakeFocusResultWithToast:(NSString *)text;
- (void)showVoiceWindowForEvent:(YWMacVoiceEvent *)event
                         client:(nullable id<IMKTextInput>)textClient;
- (void)stopActiveVoiceShowAsr:(BOOL)showAsr client:(nullable id<IMKTextInput>)client;
- (void)cancelActiveVoiceKeepPreedit:(BOOL)keepPreedit client:(nullable id<IMKTextInput>)client;
- (void)handleVoiceHotkeyDown:(BOOL)isDown
                  secureField:(BOOL)secure
                       client:(nullable id<IMKTextInput>)client;
- (void)startVoiceRecordingHandsFree:(BOOL)handsFree
                         secureField:(BOOL)secure
                              client:(nullable id<IMKTextInput>)client;
- (void)markSingleModTaintedWithClient:(nullable id<IMKTextInput>)client;
- (void)resetSingleModHoldState;
- (void)insertVoiceText:(NSString *)text
       replacementRange:(NSRange)repRange
                 client:(id<IMKTextInput>)textClient;
@end

NS_ASSUME_NONNULL_END

#endif /* YW_MAC_INPUT_CONTROLLER_INTERNAL_H */
