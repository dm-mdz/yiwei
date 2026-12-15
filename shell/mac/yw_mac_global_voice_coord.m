/**
 ******************************************************************************
 * @file    yw_mac_global_voice_coord.m
 * @brief   macOS 全局语音热键协调器（Carbon RegisterEventHotKey + 无框语音浮条 + 悬浮控台球）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#import "yw_mac_global_voice_coord.h"
#import "yw_mac_cand_window.h"
#import "yw_mac_float_orb.h"
#import "yw_mac_input_controller_internal.h"
#import "yw_mac_popover.h"
#import "yw_mac_remote_asr.h"
#import "yw_mac_voice_draft.h"
#import "yw_mac_voice_inject.h"
#import "yw_mac_voice_menu.h"
#include "yw_shell_voice_fsm.h"
#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>

/* ==================== 全局语音热键协调器（Carbon RegisterEventHotKey + 无框模式点一下复制）
 * ==================== */

static const OSType kYWGlobalVoiceHkSig = 0x59575647u; /* 'YWVG' */
static const UInt32 kYWGlobalVoiceHkId = 1u;
static const UInt32 kYWGlobalVoiceEscHkId = 2u;
static const uint64_t kYWFramelessVoiceSessionId = UINT64_MAX - 1u;

static yw_shell_hotkey_st yw_mac_to_shell_hotkey(yw_mac_hotkey_st hk)
{
  yw_shell_hotkey_st out;
  out.u8Kind = hk.u8Kind;
  out.u8AllowDoubleTap = hk.u8AllowDoubleTap;
  out.u16HoldMinMs = hk.u16HoldMinMs;
  out.u16DoubleTapMs = hk.u16DoubleTapMs;
  out.u16Keycode = hk.u16Keycode;
  out.u32ModMask = hk.u32ModMask;
  return out;
}

static OSStatus yw_mac_global_voice_hk_cb(EventHandlerCallRef next, EventRef event, void *userData)
{
  (void)next;
  EventHotKeyID hkId;
  memset(&hkId, 0, sizeof(hkId));
  if (GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID, NULL, sizeof(hkId), NULL,
                        &hkId) == noErr &&
      hkId.signature == kYWGlobalVoiceHkSig)
  {
    UInt32 kind = GetEventKind(event);
    YWMacGlobalVoiceCoordinator *coord = (__bridge YWMacGlobalVoiceCoordinator *)userData;
    if (hkId.id == kYWGlobalVoiceEscHkId)
    {
      if (kind == kEventHotKeyPressed)
      {
        dispatch_async(dispatch_get_main_queue(), ^{
          [coord handleGlobalEscapePressed];
        });
      }
      return noErr;
    }
    if (hkId.id == kYWGlobalVoiceHkId)
    {
      dispatch_async(dispatch_get_main_queue(), ^{
        if (kind == kEventHotKeyReleased)
        {
          [coord handleGlobalHotkeyReleased];
        }
        else
        {
          [coord handleGlobalHotkeyTriggered];
        }
      });
    }
  }
  return noErr;
}

@implementation YWMacGlobalVoiceCoordinator
{
  YWMacUdsClient *_client;
  __weak YWMacStatusPopover *_popover;
  YWMacVoiceInjector *_injector;
  EventHandlerRef _handlerRef;
  EventHotKeyRef _hotKeyRef;
  EventHotKeyRef _escHotKeyRef;
  BOOL _voiceEnabled;
  BOOL _voiceFloatBtn;
  NSString *_voiceMicDevice;
  NSString *_asrModel;
  NSString *_modelDir;
  YWMacVoiceLang _voiceLang;
  yw_mac_hotkey_st _hotkey;
  BOOL _framelessActive;
  BOOL _framelessAwaitingFinal;
  BOOL _framelessTargetEditable;
  BOOL _framelessAdoptedFromIMKit;
  BOOL _framelessMidSentenceInsert;
  BOOL _framelessInjectedAny;
  BOOL _framelessHandsFree;
  uint64_t _framelessHkDownMs;
  uint64_t _lastTriggerMs;
  uint64_t _framelessUtterId;
  uint64_t _dismissedUtterId;
  uint64_t _stoppingUtterId;
  id _singleModMonitor;
  yw_shell_hk_fsm_st _singleModFsm;
  uint64_t _singleModTimerGen;
  NSMutableString *_framelessAccumText;
  NSString *_framelessLastPreview;
  NSMutableString *_framelessCommittedSegs;
  NSString *_framelessLastSegFinal;
}

+ (instancetype)sharedCoordinator
{
  static YWMacGlobalVoiceCoordinator *s_shared = nil;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    s_shared = [[YWMacGlobalVoiceCoordinator alloc] init];
  });
  return s_shared;
}

- (instancetype)init
{
  self = [super init];
  if (self != nil)
  {
    _injector = [[YWMacVoiceInjector alloc] init];
    _voiceEnabled = YES;
    _asrModel = @"";
    _voiceLang = YWMacVoiceLangAuto;
    _hotkey = yw_mac_hotkey_default();
    yw_shell_hotkey_st shk = yw_mac_to_shell_hotkey(_hotkey);
    yw_shell_hk_fsm_init(&_singleModFsm, &shk);
    _framelessAccumText = [[NSMutableString alloc] init];
    _framelessCommittedSegs = [[NSMutableString alloc] init];
  }
  return self;
}

- (void)dealloc
{
  [self removeGlobalKeyMonitor];
  [self suspendGlobalHotkey];
  if (_handlerRef != NULL)
  {
    RemoveEventHandler(_handlerRef);
    _handlerRef = NULL;
  }
  [_client removeObserver:self];
}

- (void)unregisterFramelessEscHotkey
{
  if (_escHotKeyRef != NULL)
  {
    UnregisterEventHotKey(_escHotKeyRef);
    _escHotKeyRef = NULL;
  }
}

- (void)registerFramelessEscHotkey
{
  if (_escHotKeyRef != NULL)
  {
    return;
  }
  if (_handlerRef == NULL)
  {
    EventTypeSpec specs[2] = {{kEventClassKeyboard, kEventHotKeyPressed},
                              {kEventClassKeyboard, kEventHotKeyReleased}};
    InstallEventHandler(GetApplicationEventTarget(), yw_mac_global_voice_hk_cb, 2, specs,
                        (__bridge void *)self, &_handlerRef);
  }
  EventHotKeyID escId = {kYWGlobalVoiceHkSig, kYWGlobalVoiceEscHkId};
  RegisterEventHotKey((UInt32)kVK_Escape, 0u, escId, GetApplicationEventTarget(), 0,
                      &_escHotKeyRef);
}

- (void)handleGlobalEscapePressed
{
  if (!_framelessActive && !_framelessAwaitingFinal)
  {
    [self unregisterFramelessEscHotkey];
    return;
  }
  uint64_t uid = _framelessUtterId;
  [_client voiceCancelWithSessionId:kYWFramelessVoiceSessionId utterId:uid];
  _dismissedUtterId = uid;
  [YWMacVoiceWindow sharedWindow].voiceView.previewText = nil;
  [self resetFramelessState];
  [[YWMacVoiceWindow sharedWindow] hide];
}

- (void)removeGlobalKeyMonitor
{
  [_injector removeGlobalKeyMonitor];
}

- (nullable NSString *)pendingUncommittedEditableText
{
  if (_framelessLastPreview.length == 0)
  {
    return nil;
  }
  NSString *cand = [_framelessLastPreview copy];
  if (_framelessCommittedSegs.length > 0 &&
      ([cand isEqualToString:_framelessCommittedSegs] ||
       (_framelessLastSegFinal.length > 0 && [cand isEqualToString:_framelessLastSegFinal])))
  {
    return nil;
  }
  return cand;
}

- (void)cancelFramelessVoiceKeepText:(BOOL)keepText
{
  if (!_framelessActive && !_framelessAwaitingFinal)
  {
    return;
  }
  uint64_t uid = _framelessUtterId;
  BOOL preservedToast = NO;
  if (keepText)
  {
    if (_framelessTargetEditable)
    {
      NSString *pending = [self pendingUncommittedEditableText];
      if (pending.length > 0)
      {
        BOOL stillEditable = ([self probeFocusedEditableState] == YWMacAxFocusEditable);
        [[YWMacVoiceDraftStore sharedStore] appendSegment:pending forUtterId:uid];
        if (stillEditable && ([self canPostSyntheticOrbKey] || _pasteInjectHandlerForTesting != nil))
        {
          [self injectTextViaPaste:pending];
        }
        else
        {
          [self copyFallbackTextWithToast:pending];
          preservedToast = YES;
        }
      }
    }
    else
    {
      NSString *best = (_framelessLastPreview.length > _framelessAccumText.length)
                           ? [_framelessLastPreview copy]
                           : [_framelessAccumText copy];
      if (best.length > 0)
      {
        [[YWMacVoiceDraftStore sharedStore] replaceFullText:best forUtterId:uid];
        [self copyFallbackTextWithToast:best];
        preservedToast = YES;
      }
    }
  }
  [_client voiceCancelWithSessionId:kYWFramelessVoiceSessionId utterId:uid];
  _dismissedUtterId = uid;
  [YWMacVoiceWindow sharedWindow].voiceView.previewText = nil;
  [self resetFramelessState];
  if (!preservedToast)
  {
    [[YWMacVoiceWindow sharedWindow] hide];
  }
}

- (BOOL)finishFramelessAsrOnEnterCanSwallow:(BOOL)canSwallow
{
  uint64_t uid = _framelessUtterId;
  BOOL wasEditable = _framelessTargetEditable;
  NSString *pendingEditable = wasEditable ? [self pendingUncommittedEditableText] : nil;
  NSString *accumCopy = [_framelessAccumText copy];
  NSString *previewCopy = [_framelessLastPreview copy];
  BOOL stillEditable = wasEditable && ([self probeFocusedEditableState] == YWMacAxFocusEditable);

  [_client voiceCancelWithSessionId:kYWFramelessVoiceSessionId utterId:uid];
  _dismissedUtterId = uid;
  [YWMacVoiceWindow sharedWindow].voiceView.previewText = nil;
  [self resetFramelessState];

  if (wasEditable)
  {
    if (stillEditable && pendingEditable.length > 0)
    {
      [[YWMacVoiceDraftStore sharedStore] appendSegment:pendingEditable forUtterId:uid];
      [[YWMacVoiceWindow sharedWindow] hide];
      if (canSwallow && ([self canPostSyntheticOrbKey] || _pasteInjectHandlerForTesting != nil))
      {
        /* YW-040: 先吞原 0ms 回车，完成粘贴落字后再补发 Return，严格保证先落字再发送 */
        [self injectTextViaPaste:pendingEditable];
        if (_pasteInjectHandlerForTesting != nil)
        {
          (void)yw_mac_post_synthetic_key(kVK_Return, 0, _orbKeyEventHandlerForTesting);
        }
        else
        {
          void (^testKeyCb)(uint16_t, uint64_t) = [_orbKeyEventHandlerForTesting copy];
          dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(90 * NSEC_PER_MSEC)),
                         dispatch_get_main_queue(), ^{
                           (void)yw_mac_post_synthetic_key(kVK_Return, 0, testKeyCb);
                         });
        }
        return YES;
      }
      /* 无吞键权限降级路径：无法拦截原回车，先保底写入剪贴板并提示，绝不丢字不崩溃 */
      [self copyFallbackTextWithToast:pendingEditable];
      return NO;
    }
    if (!stillEditable)
    {
      NSString *fallback = (pendingEditable.length > 0) ? pendingEditable : accumCopy;
      if (fallback.length > 0)
      {
        [[YWMacVoiceDraftStore sharedStore] replaceFullText:fallback forUtterId:uid];
        [self copyFallbackTextWithToast:fallback];
        return NO;
      }
    }
    [[YWMacVoiceWindow sharedWindow] hide];
    return NO;
  }

  NSString *best = (previewCopy.length > accumCopy.length) ? previewCopy : accumCopy;
  if (best.length > 0)
  {
    [[YWMacVoiceDraftStore sharedStore] replaceFullText:best forUtterId:uid];
    [self copyFallbackTextWithToast:best];
  }
  else
  {
    [[YWMacVoiceWindow sharedWindow] hide];
  }
  return NO;
}

- (BOOL)handleFramelessKeyDownKeyCode:(uint16_t)vk
                                flags:(NSEventModifierFlags)flags
                             isRepeat:(BOOL)isRepeat
                           canSwallow:(BOOL)canSwallow
{
  if ((!_framelessActive && !_framelessAwaitingFinal) ||
      yw_mac_active_focused_controller() != nil)
  {
    return NO;
  }
  NSEventModifierFlags fl = flags & NSEventModifierFlagDeviceIndependentFlagsMask;
  if (yw_mac_vk_flags_match_voice_hotkey(vk, fl, _hotkey))
  {
    return NO;
  }
  if (vk == kVK_Escape)
  {
    [self handleGlobalEscapePressed];
    return YES;
  }
  /* YW-039: 修饰快捷键（如 ⌘C/⌘V/⌘Tab/⌘Return）与纯修饰键绝不误打断无框语音 */
  if (((fl & (NSEventModifierFlagCommand | NSEventModifierFlagControl |
              NSEventModifierFlagOption)) != 0u) ||
      yw_mac_is_modifier_vk(vk))
  {
    return NO;
  }
  if (vk == kVK_Return || vk == kVK_ANSI_KeypadEnter)
  {
    /* YW-040: 排除 Shift+Return（换行），仅拦截无修饰 Return */
    if ((fl & NSEventModifierFlagShift) != 0u)
    {
      return NO;
    }
    if (_framelessActive)
    {
      if (isRepeat)
      {
        return YES;
      }
      [self stopFramelessRecordingShowAsr:YES];
      return YES;
    }
    if (_framelessAwaitingFinal)
    {
      if (isRepeat)
      {
        return YES;
      }
      return [self finishFramelessAsrOnEnterCanSwallow:canSwallow];
    }
    return NO;
  }
  /* YW-039: 普通打字键按 YWVoiceKeyInterrupt 决定是否打断；
   * 开关开启时先保留已出流式文本再平滑取消收起，并放行该按键继续输入。 */
  if (yw_mac_voice_key_interrupt_enabled())
  {
    [self cancelFramelessVoiceKeepText:YES];
  }
  return NO;
}

- (void)installGlobalKeyMonitor
{
  __weak YWMacGlobalVoiceCoordinator *weakSelf = self;
  [_injector installGlobalKeyMonitorWithAxOverride:_axTrustedOverrideForTesting
                                            hotkey:_hotkey
                                         onKeyDown:^BOOL(uint16_t vk, NSEventModifierFlags flags,
                                                         BOOL isRepeat, BOOL canSwallow) {
                                           YWMacGlobalVoiceCoordinator *s = weakSelf;
                                           if (s == nil)
                                           {
                                             return NO;
                                           }
                                           return [s handleFramelessKeyDownKeyCode:vk
                                                                             flags:flags
                                                                          isRepeat:isRepeat
                                                                        canSwallow:canSwallow];
                                         }];
}

- (void)stopFramelessRecordingShowAsr:(BOOL)showAsr
{
  uint64_t uid = _framelessUtterId;
  _stoppingUtterId = uid;
  YWMacVoiceState stopState = YWMacVoiceStateAsr;
  BOOL stopOk = [_client voiceStopWithSessionId:kYWFramelessVoiceSessionId
                                        utterId:uid
                                  outVoiceState:&stopState];
  [[YWMacFloatOrbWindow sharedWindow] setRecording:NO];
  if (stopOk && stopState == YWMacVoiceStateIdle)
  {
    /* YW-041: 服务端空录 0ms 已同步归 IDLE，直接复位并静默隐藏胶囊，绝不抢画「转写中…」 */
    _dismissedUtterId = uid;
    [YWMacVoiceWindow sharedWindow].voiceView.previewText = nil;
    [self resetFramelessState];
    [[YWMacVoiceWindow sharedWindow] hide];
    return;
  }
  if (stopOk)
  {
    _framelessActive = NO;
    _framelessAwaitingFinal = YES;
    _framelessHandsFree = NO;
    _framelessHkDownMs = 0u;
    if (showAsr)
    {
      YWMacVoiceEvent *asrEv = [[YWMacVoiceEvent alloc] init];
      asrEv.utterId = uid;
      asrEv.state = YWMacVoiceStateAsr;
      if (_framelessLastPreview.length > 0)
      {
        asrEv.rawText = _framelessLastPreview;
      }
      [self showFramelessVoiceBar:asrEv];
    }
    else
    {
      [self removeGlobalKeyMonitor];
      [self unregisterFramelessEscHotkey];
      [[YWMacVoiceWindow sharedWindow] hide];
    }
  }
  else
  {
    [self resetFramelessState];
    [[YWMacVoiceWindow sharedWindow] hide];
  }
}

- (BOOL)isHotkeyRegistered
{
  return (_hotKeyRef != NULL);
}

- (BOOL)isSingleModMonitorActive
{
  return (_singleModMonitor != nil);
}

- (BOOL)isFramelessActive
{
  return _framelessActive;
}

- (BOOL)isFramelessAwaitingFinal
{
  return _framelessAwaitingFinal;
}

- (BOOL)isFramelessTargetEditable
{
  return _framelessTargetEditable;
}

- (BOOL)isKeyMonitorActive
{
  return _injector.isKeyMonitorActive;
}

- (uint64_t)framelessUtterId
{
  return _framelessUtterId;
}

- (void)copyFallbackTextSilently:(NSString *)text
{
  if (text.length == 0)
  {
    return;
  }
  NSPasteboard *pb = _pasteboardForTesting ?: [NSPasteboard generalPasteboard];
  [pb clearContents];
  [pb setString:text forType:NSPasteboardTypeString];
}

- (void)copyFallbackTextWithToast:(NSString *)text
{
  if (text.length == 0)
  {
    return;
  }
  /* YW-042: 无焦点/失焦复制兜底对齐 Win：展示末 16 字预览、可点重复制与 2.5s 自动收起 */
  NSPasteboard *pb = _pasteboardForTesting ?: [NSPasteboard generalPasteboard];
  [[YWMacVoiceWindow sharedWindow] showCopyableResult:text
                                                caret:NSZeroRect
                                           pasteboard:pb
                                               onCopy:_onCopyForTesting];
}

- (void)adoptLiveRecordingUtterId:(uint64_t)utterId
                        accumText:(nullable NSString *)accumText
                      previewText:(nullable NSString *)previewText
{
  if (utterId == 0u)
  {
    return;
  }
  _dismissedUtterId = 0u;
  _stoppingUtterId = 0u;
  _framelessActive = YES;
  _framelessAwaitingFinal = YES;
  _framelessTargetEditable = NO;
  _framelessAdoptedFromIMKit = YES;
  _framelessMidSentenceInsert = NO;
  _framelessInjectedAny = NO;
  _framelessHandsFree = YES;
  _framelessUtterId = utterId;
  _framelessHkDownMs = yw_mac_ctrl_mono_ms();
  [_framelessAccumText setString:(accumText ?: @"")];
  _framelessLastPreview = (previewText.length > 0) ? [previewText copy] : nil;
  [_framelessCommittedSegs setString:@""];
  _framelessLastSegFinal = nil;
  [self installGlobalKeyMonitor];
  [self registerFramelessEscHotkey];
  [[YWMacFloatOrbWindow sharedWindow] setRecording:YES];
  YWMacVoiceEvent *keepEv = [[YWMacVoiceEvent alloc] init];
  keepEv.utterId = utterId;
  keepEv.state = YWMacVoiceStateRec;
  keepEv.audioLevel = [YWMacVoiceWindow sharedWindow].voiceView.audioLevel;
  keepEv.rawText =
      _framelessLastPreview ?: (_framelessAccumText.length > 0 ? [_framelessAccumText copy] : nil);
  [self showFramelessVoiceBar:keepEv];
  yw_mac_voice_trace("Frameless adopted live recording uid=%llu accumLen=%lu previewLen=%lu",
                     (unsigned long long)utterId, (unsigned long)_framelessAccumText.length,
                     (unsigned long)_framelessLastPreview.length);
}

- (void)noteVoiceHotkeyTriggerAtMs:(uint64_t)tsMs
{
  if (tsMs > _lastTriggerMs)
  {
    _lastTriggerMs = tsMs;
  }
}

- (void)preserveUncommittedFramelessTextBeforeReset
{
  if (_framelessTargetEditable)
  {
    return;
  }
  NSString *best = (_framelessLastPreview.length > _framelessAccumText.length)
                       ? [_framelessLastPreview copy]
                       : [_framelessAccumText copy];
  if (best.length > 0)
  {
    yw_mac_voice_trace("Frameless preserveBeforeReset len=%lu -> copyFallback",
                       (unsigned long)best.length);
    [self copyFallbackTextWithToast:best];
  }
}

- (BOOL)claimLiveRecordingUtterId:(uint64_t *)outUtterId
                     outAccumText:(NSString *_Nullable *_Nullable)outAccum
                   outPreviewText:(NSString *_Nullable *_Nullable)outPreview
{
  if (!_framelessActive || _framelessUtterId == 0u || _stoppingUtterId != 0u ||
      (!_framelessAdoptedFromIMKit && _framelessTargetEditable))
  {
    return NO;
  }
  uint64_t uid = _framelessUtterId;
  NSString *accum = [_framelessAccumText copy];
  NSString *preview = [_framelessLastPreview copy];
  [self removeGlobalKeyMonitor];
  [self unregisterFramelessEscHotkey];
  _framelessActive = NO;
  _framelessAwaitingFinal = NO;
  _framelessTargetEditable = NO;
  _framelessAdoptedFromIMKit = NO;
  _framelessMidSentenceInsert = NO;
  _framelessInjectedAny = NO;
  _framelessHandsFree = NO;
  _framelessHkDownMs = 0u;
  _framelessUtterId = 0u;
  _stoppingUtterId = 0u;
  _singleModTimerGen++;
  [_framelessAccumText setString:@""];
  _framelessLastPreview = nil;
  [_framelessCommittedSegs setString:@""];
  _framelessLastSegFinal = nil;
  if (outUtterId != NULL)
  {
    *outUtterId = uid;
  }
  if (outAccum != NULL)
  {
    *outAccum = accum;
  }
  if (outPreview != NULL)
  {
    *outPreview = preview;
  }
  yw_mac_voice_trace(
      "Frameless handed live recording uid=%llu to IMKit controller (accumLen=%lu previewLen=%lu)",
      (unsigned long long)uid, (unsigned long)accum.length, (unsigned long)preview.length);
  return YES;
}

- (void)adoptPendingFakeFocusUtterId:(uint64_t)utterId
                           accumText:(nullable NSString *)accumText
                         previewText:(nullable NSString *)previewText
{
  if (utterId == 0u)
  {
    return;
  }
  [self removeGlobalKeyMonitor];
  [self unregisterFramelessEscHotkey];
  _dismissedUtterId = 0u;
  _framelessActive = NO;
  _framelessAwaitingFinal = YES;
  _framelessTargetEditable = NO;
  _framelessAdoptedFromIMKit = NO;
  _framelessMidSentenceInsert = NO;
  _framelessInjectedAny = NO;
  _framelessHandsFree = NO;
  _framelessUtterId = utterId;
  _stoppingUtterId = utterId;
  [_framelessAccumText setString:(accumText ?: @"")];
  _framelessLastPreview = (previewText.length > 0) ? [previewText copy] : nil;
  [_framelessCommittedSegs setString:@""];
  _framelessLastSegFinal = nil;
  yw_mac_voice_trace("Frameless adopted fake-focus uid=%llu accumLen=%lu previewLen=%lu",
                     (unsigned long long)utterId, (unsigned long)_framelessAccumText.length,
                     (unsigned long)_framelessLastPreview.length);
}

- (void)resetFramelessState
{
  [self removeGlobalKeyMonitor];
  [self unregisterFramelessEscHotkey];
  _framelessActive = NO;
  _framelessAwaitingFinal = NO;
  _framelessTargetEditable = NO;
  _framelessAdoptedFromIMKit = NO;
  _framelessMidSentenceInsert = NO;
  _framelessInjectedAny = NO;
  _framelessHandsFree = NO;
  _framelessHkDownMs = 0u;
  _framelessUtterId = 0u;
  _stoppingUtterId = 0u;
  _singleModTimerGen++;
  yw_shell_hk_fsm_set_active(&_singleModFsm, 0);
  [_framelessAccumText setString:@""];
  _framelessLastPreview = nil;
  [_framelessCommittedSegs setString:@""];
  _framelessLastSegFinal = nil;
  [[YWMacFloatOrbWindow sharedWindow] setRecording:NO];
}

- (void)dismissFramelessUtterId:(uint64_t)utterId
{
  if (utterId == 0u)
  {
    return;
  }
  _dismissedUtterId = utterId;
  if (_framelessUtterId == utterId)
  {
    [self resetFramelessState];
  }
}

- (YWMacAxFocusState)probeFocusedEditableState
{
  if (_axEditableOverrideForTesting != nil)
  {
    NSInteger v = _axEditableOverrideForTesting.integerValue;
    if (v == YWMacAxFocusSecure)
    {
      return YWMacAxFocusSecure;
    }
    if (v == YWMacAxFocusExplicitNonEditable)
    {
      return YWMacAxFocusExplicitNonEditable;
    }
    if (v == 3)
    {
      return YWMacAxFocusNone;
    }
    return (v != 0) ? YWMacAxFocusEditable : YWMacAxFocusNone;
  }
  return yw_mac_ax_focused_editable_state();
}

- (BOOL)isAxTrustedNow
{
  if (_axTrustedOverrideForTesting != nil)
  {
    return _axTrustedOverrideForTesting.boolValue;
  }
  return AXIsProcessTrusted() ? YES : NO;
}

- (BOOL)canPostSyntheticOrbKey
{
  if (_axTrustedOverrideForTesting != nil)
  {
    return _axTrustedOverrideForTesting.boolValue;
  }
  return (_orbKeyEventHandlerForTesting != nil || AXIsProcessTrusted()) ? YES : NO;
}

- (BOOL)canPostSyntheticShiftReturnForVoice
{
  return [self canPostSyntheticOrbKey];
}

- (BOOL)postSyntheticShiftReturnForVoice
{
  return yw_mac_post_synthetic_key_hold(kVK_Return, kCGEventFlagMaskShift, 12,
                                        _orbKeyEventHandlerForTesting);
}

- (void)promptAccessibilityIfNeeded
{
  [_injector promptAccessibilityIfNeededWithCanPost:[self canPostSyntheticOrbKey]
                                        testHandler:_axPromptHandlerForTesting];
}

- (void)hintAccessibilityOnceIfNeeded
{
  [_injector hintAccessibilityOnceIfNeededWithCanPost:[self canPostSyntheticOrbKey]
                                          testHandler:_axPromptHandlerForTesting];
}

- (void)injectTextViaPaste:(NSString *)text
{
  [self injectTextViaPaste:text delayMs:30];
}

- (void)injectTextViaPaste:(NSString *)text delayMs:(int64_t)delayMs
{
  [_injector injectTextViaPaste:text
                        delayMs:delayMs
                     pasteboard:_pasteboardForTesting
                    testHandler:_pasteInjectHandlerForTesting];
}

- (void)startWithClient:(YWMacUdsClient *)client popover:(nullable YWMacStatusPopover *)popover
{
  yw_mac_set_active_global_voice_coord(self);
  if (_client != client)
  {
    [_client removeObserver:self];
    _client = client;
    [_client addObserver:self];
  }
  _popover = popover;
  if (_popover != nil)
  {
    __weak YWMacGlobalVoiceCoordinator *weakSelf = self;
    _popover.onHotkeyStateChanged = ^{
      YWMacGlobalVoiceCoordinator *s = weakSelf;
      if (s == nil)
      {
        return;
      }
      if (s->_popover != nil && s->_popover.recordingHotkey)
      {
        [s suspendGlobalHotkey];
      }
      else
      {
        [s syncHotkeyFromSnapshot:s->_popover.snapshot];
      }
    };
  }
  if (_popover != nil && _popover.snapshot != nil)
  {
    [self syncHotkeyFromSnapshot:_popover.snapshot];
  }
}

- (void)removeSingleModMonitor
{
  if (_singleModMonitor != nil)
  {
    [NSEvent removeMonitor:_singleModMonitor];
    _singleModMonitor = nil;
  }
  _singleModFsm.bHkDown = 0;
  _singleModFsm.bHkDirty = 0;
  _singleModFsm.bSuppressNextUp = 0;
  _singleModFsm.u64HkDownMs = 0u;
  _singleModFsm.u64HkLastUpMs = 0u;
  _singleModTimerGen++;
}

- (void)installSingleModMonitor
{
  if (_singleModMonitor != nil)
  {
    return;
  }
  __weak YWMacGlobalVoiceCoordinator *weakSelf = self;
  _singleModMonitor = [NSEvent
      addGlobalMonitorForEventsMatchingMask:(NSEventMaskFlagsChanged | NSEventMaskKeyDown)
                                    handler:^(NSEvent *ev) {
                                      YWMacGlobalVoiceCoordinator *s = weakSelf;
                                      if (s == nil || ev == nil ||
                                          yw_mac_is_synthetic_tap_event(ev.CGEvent))
                                      {
                                        return;
                                      }
                                      if (ev.type == NSEventTypeKeyDown)
                                      {
                                        [s handleGlobalSingleModTaintKeyDown];
                                        return;
                                      }
                                      if (ev.type == NSEventTypeFlagsChanged)
                                      {
                                        [s handleGlobalFlagsChangedKeyCode:ev.keyCode
                                                                     flags:ev.modifierFlags];
                                      }
                                    }];
}

- (void)suspendGlobalHotkey
{
  [self unregisterFramelessEscHotkey];
  [self removeSingleModMonitor];
  if (_hotKeyRef != NULL)
  {
    UnregisterEventHotKey(_hotKeyRef);
    _hotKeyRef = NULL;
  }
}

- (void)syncFloatingAndMicUI
{
  YWMacVoiceWindow *win = [YWMacVoiceWindow sharedWindow];
  YWMacFloatOrbWindow *orb = [YWMacFloatOrbWindow sharedWindow];
  __weak YWMacGlobalVoiceCoordinator *weakSelf = self;

  void (^onSelectLang)(YWMacVoiceLang) = ^(YWMacVoiceLang lang) {
    YWMacGlobalVoiceCoordinator *s = weakSelf;
    if (s != nil && [s->_client updateVoiceLang:lang])
    {
      s->_voiceLang = lang;
      [s->_popover applyVoiceLangFromMenu:lang];
    }
  };
  NSArray<YWMacAudioDevice *> * (^fetchDevices)(void) = ^NSArray<YWMacAudioDevice *> *
  {
    YWMacGlobalVoiceCoordinator *s = weakSelf;
    NSArray<YWMacAudioDevice *> *devs = nil;
    if (s != nil && [s->_client fetchAudioDevices:&devs] && devs != nil)
    {
      return devs;
    }
    return @[];
  };
  void (^onSelectMic)(NSString *) = ^(NSString *devName) {
    YWMacGlobalVoiceCoordinator *s = weakSelf;
    if (s != nil && [s->_client updateVoiceMicDevice:devName])
    {
      s->_voiceMicDevice = [devName copy];
      [s->_popover applyVoiceMicFromMenu:devName];
    }
  };

  /* 1. 独立底部录音胶囊：仅同步语种与右键选麦，不承载主悬浮球 */
  [win syncVoiceLang:_voiceLang onSelectLang:onSelectLang];
  [win syncMicDevice:(_voiceMicDevice ?: @"") fetchDevices:fetchDevices onSelectMic:onSelectMic];

  /* 2. 独立桌面悬浮控台球（王者荣耀技能环风格）：球与胶囊彻底分体，0 新进程、0 焦点抢占 */
  [orb syncVoiceLang:_voiceLang micDevice:(_voiceMicDevice ?: @"")];
  orb.orbView.asrModel = _asrModel ?: @"";
  orb.orbView.modelDir = _modelDir;
  orb.orbView.onSelectVoiceLang = onSelectLang;
  orb.orbView.onFetchAudioDevices = fetchDevices;
  orb.orbView.onSelectMicDevice = onSelectMic;
  orb.orbView.onTriggerCapture = ^{
    [[YWMacFloatOrbWindow sharedWindow] setRingOpen:NO];
    yw_mac_trigger_tools_capture_async(^(NSString *msg) {
      [[YWMacVoiceWindow sharedWindow] showPillToast:msg caret:NSZeroRect durationSec:2.0];
    });
  };
  orb.orbView.onSelectLocalAsrModel = ^(NSString *modelToken) {
    YWMacGlobalVoiceCoordinator *s = weakSelf;
    if (s == nil)
    {
      return;
    }
    NSString *tok = modelToken ?: @"";
    (void)yw_mac_remote_asr_set_enabled(NO, NULL);
    if ([s->_client updateAsrModel:tok])
    {
      s->_asrModel = [tok copy];
      [s->_popover applyAsrModelFromMenu:tok];
    }
    else
    {
      [s->_popover applyAsrModelFromMenu:(s->_asrModel ?: @"")];
    }
  };
  orb.orbView.onSelectRemoteAsr = ^{
    YWMacGlobalVoiceCoordinator *s = weakSelf;
    if (s == nil)
    {
      return;
    }
    NSString *err = nil;
    if (yw_mac_remote_asr_set_enabled(YES, &err))
    {
      [s->_popover applyAsrModelFromMenu:(s->_asrModel ?: @"")];
    }
    else if (err.length > 0u)
    {
      [[YWMacVoiceWindow sharedWindow] showPillToast:err caret:NSZeroRect durationSec:2.0];
    }
  };
  orb.orbView.onOpenRemoteAsrConfig = ^{
    YWMacGlobalVoiceCoordinator *s = weakSelf;
    if (s != nil)
    {
      [s->_popover showRemoteAsrPanel];
    }
  };
  orb.orbView.onOpenSettings = ^{
    YWMacGlobalVoiceCoordinator *s = weakSelf;
    if (s != nil)
    {
      [s->_popover showSettingsWindow];
    }
  };
  orb.orbView.onToggleVoice = ^{
    YWMacGlobalVoiceCoordinator *s = weakSelf;
    if (s != nil)
    {
      [s handleFloatingButtonToggle];
    }
  };
  orb.orbView.onDeleteChar = ^{
    YWMacGlobalVoiceCoordinator *s = weakSelf;
    if (s != nil)
    {
      [s handleOrbDeleteChar];
    }
  };
  orb.orbView.onDeleteWord = ^{
    YWMacGlobalVoiceCoordinator *s = weakSelf;
    if (s != nil)
    {
      [s handleOrbDeleteWord];
    }
  };
  orb.orbView.onUndoLastSentence = ^{
    YWMacGlobalVoiceCoordinator *s = weakSelf;
    if (s != nil)
    {
      [s handleOrbUndoLastSentence];
    }
  };
  orb.orbView.onSendReturn = ^{
    YWMacGlobalVoiceCoordinator *s = weakSelf;
    if (s != nil)
    {
      [s handleOrbSendReturn];
    }
  };
  orb.orbView.onDisableFloatingOrb = ^{
    YWMacGlobalVoiceCoordinator *s = weakSelf;
    if (s != nil && [s->_client updateVoiceFloatBtn:NO])
    {
      s->_voiceFloatBtn = NO;
      [s->_popover applyVoiceFloatBtnFromMenu:NO];
      [s syncFloatingAndMicUI];
    }
  };
  [orb setEnabled:(_voiceEnabled && _voiceFloatBtn)];
}

- (void)syncHotkeyFromSnapshot:(nullable YWMacSettingsSnapshot *)snapshot
{
  if (snapshot != nil)
  {
    _voiceEnabled = snapshot.voiceEnabled;
    _voiceFloatBtn = snapshot.voiceFloatBtn;
    _voiceMicDevice = [snapshot.voiceMicDevice copy] ?: @"";
    _asrModel = [snapshot.asrModel copy] ?: @"";
    _modelDir = [snapshot.modelDir copy];
    _voiceLang = snapshot.voiceLang;
    _hotkey = snapshot.voiceHotkey;
  }
  [self syncFloatingAndMicUI];
  [self suspendGlobalHotkey];
  {
    yw_shell_hotkey_st shk = yw_mac_to_shell_hotkey(_hotkey);
    BOOL recHk = (_popover != nil && _popover.recordingHotkey);
    yw_shell_hk_fsm_set_config(&_singleModFsm, _voiceEnabled ? 1 : 0, &shk, recHk ? 1 : 0);
  }
  if (!_voiceEnabled || (_popover != nil && _popover.recordingHotkey))
  {
    return;
  }
  /* YW-045: 无框/英文态单修饰语音热键（如右 Option）由全局 FlagsChanged 监听接管 */
  if (_hotkey.u8Kind == YWMacHotkeyKindSingleMod)
  {
    [self installSingleModMonitor];
    return;
  }
  UInt32 vk = 0u;
  UInt32 mods = 0u;
  if (!yw_mac_carbon_hotkey_from_hk(_hotkey, &vk, &mods))
  {
    return;
  }
  if (_handlerRef == NULL)
  {
    EventTypeSpec specs[2] = {{kEventClassKeyboard, kEventHotKeyPressed},
                              {kEventClassKeyboard, kEventHotKeyReleased}};
    InstallEventHandler(GetApplicationEventTarget(), yw_mac_global_voice_hk_cb, 2, specs,
                        (__bridge void *)self, &_handlerRef);
  }
  EventHotKeyID hkId = {kYWGlobalVoiceHkSig, kYWGlobalVoiceHkId};
  RegisterEventHotKey(vk, mods, hkId, GetApplicationEventTarget(), 0, &_hotKeyRef);
}

- (void)showFramelessVoiceBar:(YWMacVoiceEvent *)ev
{
  YWMacVoiceWindow *win = [YWMacVoiceWindow sharedWindow];
  /* 跨输入法与无框模式均在底部小药丸正上方浮起实时逐字气泡，停录后一键无损注入或自动复制 */
  win.voiceView.showLivePreviewInRec = YES;
  yw_mac_trace_voice_ui_if_changed(win.voiceView.showLivePreviewInRec, ev.rawText, ev.state);
  __weak YWMacGlobalVoiceCoordinator *weakSelf = self;
  [self syncFloatingAndMicUI];
  win.voiceView.onStop = ^{
    YWMacGlobalVoiceCoordinator *s = weakSelf;
    if (s != nil && s->_framelessActive)
    {
      [s stopFramelessRecordingShowAsr:YES];
    }
  };
  [win updateWithVoiceEvent:ev
                      caret:NSZeroRect
                   onCancel:^{
                     YWMacGlobalVoiceCoordinator *s = weakSelf;
                     if (s != nil)
                     {
                       uint64_t uid = s->_framelessUtterId;
                       [s->_client voiceCancelWithSessionId:kYWFramelessVoiceSessionId utterId:uid];
                       s->_dismissedUtterId = uid;
                       [YWMacVoiceWindow sharedWindow].voiceView.previewText = nil;
                       [s resetFramelessState];
                       [[YWMacVoiceWindow sharedWindow] hide];
                     }
                   }];
}

- (void)startFramelessRecordingHandsFree:(BOOL)handsFree
{
  if ([YWMacVoiceWindow sharedWindow].isCopyableMode)
  {
    [[YWMacVoiceWindow sharedWindow] hide];
  }
  if (!yw_mac_ensure_mic_permission(NSZeroRect))
  {
    return;
  }
  YWMacAxFocusState axState = [self probeFocusedEditableState];
  if (axState == YWMacAxFocusSecure)
  {
    [[YWMacVoiceWindow sharedWindow]
        showTemporaryWarning:yw_mac_voice_warn_message(YW_ERR_SECURE_FIELD)
                       caret:NSZeroRect
                 durationSec:2.5];
    return;
  }
  _framelessTargetEditable = (axState == YWMacAxFocusEditable);
  _framelessMidSentenceInsert = NO;
  _framelessInjectedAny = NO;

  BOOL axMidSentence = NO;
  NSArray<NSString *> *axCtxTerms = nil;
  if (_framelessTargetEditable && _axEditableOverrideForTesting == nil)
  {
    yw_mac_probe_ax_micro_context(&axMidSentence, &axCtxTerms);
  }

  uint64_t uid = 0u;
  int32_t startSt = 0;
  BOOL fStartOk = [_client voiceStartWithSessionId:kYWFramelessVoiceSessionId
                                       triggerMode:1u
                                       secureField:NO
                                      contextTerms:axCtxTerms
                                        outUtterId:&uid
                                         outStatus:&startSt];
  yw_mac_voice_trace(
      "Frameless voiceStart editable=%d ok=%d uid=%llu status=%d midInsert=%d ctxTerms=%lu",
      (int)_framelessTargetEditable, (int)fStartOk, (unsigned long long)uid, (int)startSt,
      axMidSentence ? 1 : 0, (unsigned long)axCtxTerms.count);
  if (fStartOk)
  {
    _dismissedUtterId = 0u;
    _stoppingUtterId = 0u;
    _framelessActive = YES;
    _framelessAwaitingFinal = YES;
    _framelessMidSentenceInsert = axMidSentence;
    _framelessHandsFree = handsFree;
    _framelessUtterId = uid;
    [_framelessAccumText setString:@""];
    [_framelessCommittedSegs setString:@""];
    _framelessLastSegFinal = nil;
    uint64_t afterStart = yw_mac_ctrl_mono_ms();
    _framelessHkDownMs = afterStart;
    _lastTriggerMs = afterStart;
    [self installGlobalKeyMonitor];
    [self registerFramelessEscHotkey];
    [[YWMacFloatOrbWindow sharedWindow] setRecording:YES];
    YWMacVoiceEvent *recEv = [[YWMacVoiceEvent alloc] init];
    recEv.utterId = uid;
    recEv.state = YWMacVoiceStateRec;
    [self showFramelessVoiceBar:recEv];
  }
  else if (startSt != 0)
  {
    [[YWMacVoiceWindow sharedWindow] showTemporaryWarning:yw_mac_voice_warn_message(startSt)
                                                    caret:NSZeroRect
                                              durationSec:2.5];
  }
}

- (void)syncSingleModFsmVoiceState
{
  _singleModFsm.bVoiceEnabled = _voiceEnabled ? 1 : 0;
  _singleModFsm.bRecordingHk = (_popover != nil && _popover.recordingHotkey) ? 1 : 0;
  _singleModFsm.bVoiceActive = _framelessActive ? 1 : 0;
  _singleModFsm.bVoiceLocked = (_framelessActive && _framelessHandsFree) ? 1 : 0;
  _singleModFsm.bVoiceStopping = (!_framelessActive && _framelessAwaitingFinal) ? 1 : 0;
}

- (void)handleGlobalSingleModTaintKeyDown
{
  if (0 == _singleModFsm.bHkDown)
  {
    return;
  }
  [self syncSingleModFsmVoiceState];
  _singleModTimerGen++;
  yw_shell_hk_act_et act =
      yw_shell_hk_fsm_feed(&_singleModFsm, (uint16)'A', 0, 0, 0, 0, 0, 0u, yw_mac_ctrl_mono_ms(),
                           NULL);
  if (YW_SHELL_HK_ACT_CANCEL == act)
  {
    [self cancelFramelessVoiceKeepText:NO];
  }
}

- (BOOL)pollSingleModHoldIfDue
{
  if (yw_mac_active_focused_controller() != nil)
  {
    return NO;
  }
  [self syncSingleModFsmVoiceState];
  if (YW_SHELL_HK_ACT_START_HOLD != yw_shell_hk_fsm_poll_hold(&_singleModFsm, yw_mac_ctrl_mono_ms()))
  {
    return NO;
  }
  _singleModTimerGen++;
  [self startFramelessRecordingHandsFree:NO];
  _singleModFsm.bVoiceActive = _framelessActive ? 1 : 0;
  return _framelessActive;
}

- (void)handleGlobalFlagsChangedKeyCode:(uint16_t)vk flags:(NSEventModifierFlags)flags
{
  if (!_voiceEnabled || _hotkey.u8Kind != YWMacHotkeyKindSingleMod ||
      (_popover != nil && _popover.recordingHotkey))
  {
    return;
  }
  /* IMKit 活跃且当前非无框托管：由 YiweiInputController 原生 handleEvent: 处理，防双路重复 */
  if (yw_mac_active_focused_controller() != nil && !_framelessActive && !_framelessAwaitingFinal)
  {
    _singleModFsm.bHkDown = 0;
    _singleModFsm.bHkDirty = 0;
    _singleModTimerGen++;
    return;
  }
  NSEventModifierFlags fl = flags & NSEventModifierFlagDeviceIndependentFlagsMask;
  BOOL isDown = NO;
  BOOL otherModsHeld = NO;
  if (!yw_mac_single_mod_match(vk, fl, _hotkey, &isDown, &otherModsHeld))
  {
    if (0 != _singleModFsm.bHkDown)
    {
      [self handleGlobalSingleModTaintKeyDown];
    }
    return;
  }

  [self syncSingleModFsmVoiceState];
  uint64_t now = yw_mac_ctrl_mono_ms();
  uint16_t holdMin = (_hotkey.u16HoldMinMs >= YW_MAC_HK_HOLD_MIN_LOW) ? _hotkey.u16HoldMinMs
                                                                      : YW_MAC_HK_HOLD_DEFAULT;
  BOOL wasDown = (0 != _singleModFsm.bHkDown);
  if (!isDown)
  {
    _singleModTimerGen++;
  }
  yw_shell_hk_act_et act = yw_shell_hk_fsm_feed(&_singleModFsm, _singleModFsm.stHk.u16Keycode,
                                                isDown ? 0 : 1, 0, 0, otherModsHeld ? 1 : 0, 0, 0u,
                                                now, NULL);
  if (YW_SHELL_HK_ACT_KEEP_PARTIAL == act)
  {
    [self cancelFramelessVoiceKeepText:YES];
    _lastTriggerMs = yw_mac_ctrl_mono_ms();
    return;
  }
  if (YW_SHELL_HK_ACT_STOP == act)
  {
    [self stopFramelessRecordingShowAsr:YES];
    _lastTriggerMs = yw_mac_ctrl_mono_ms();
    return;
  }
  if (YW_SHELL_HK_ACT_CANCEL == act)
  {
    [self cancelFramelessVoiceKeepText:NO];
    return;
  }
  if (YW_SHELL_HK_ACT_START_LOCK == act)
  {
    _singleModTimerGen++;
    [self startFramelessRecordingHandsFree:YES];
    _singleModFsm.bVoiceActive = _framelessActive ? 1 : 0;
    _singleModFsm.bVoiceLocked = (_framelessActive && _framelessHandsFree) ? 1 : 0;
    return;
  }
  if (isDown && !wasDown && !otherModsHeld && !_framelessActive && !_framelessAwaitingFinal &&
      0 != _singleModFsm.bHkDown && 0 == _singleModFsm.bHkDirty &&
      0 == _singleModFsm.bSuppressNextUp)
  {
    /* YW-045: 延迟 holdMin 后再真正起录与弹胶囊，彻底杜绝轻碰修饰键瞬间闪烁 */
    _singleModTimerGen++;
    uint64_t myGen = _singleModTimerGen;
    __weak YWMacGlobalVoiceCoordinator *weakSelf = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)holdMin * (int64_t)NSEC_PER_MSEC),
                   dispatch_get_main_queue(), ^{
                     YWMacGlobalVoiceCoordinator *s = weakSelf;
                     if (s != nil && s->_singleModTimerGen == myGen)
                     {
                       (void)[s pollSingleModHoldIfDue];
                     }
                   });
  }
}

- (void)handleGlobalHotkeyTriggered
{
  if (!_voiceEnabled)
  {
    return;
  }
  uint64_t triggerNow = yw_mac_ctrl_mono_ms();
  if (_lastTriggerMs != 0u && triggerNow >= _lastTriggerMs && (triggerNow - _lastTriggerMs) < 300u)
  {
    yw_mac_voice_trace("Carbon hkPressed debounced (%llu ms)",
                       (unsigned long long)(triggerNow - _lastTriggerMs));
    return;
  }
  _lastTriggerMs = triggerNow;
  yw_mac_voice_trace("Carbon hkPressed focused=%d framelessActive=%d awaiting=%d",
                     (int)(yw_mac_active_focused_controller() != nil), (int)_framelessActive,
                     (int)_framelessAwaitingFinal);

  YiweiInputController *focused = yw_mac_active_focused_controller();
  if (focused != nil)
  {
    if (_framelessActive)
    {
      [self stopFramelessRecordingShowAsr:YES];
      _lastTriggerMs = yw_mac_ctrl_mono_ms();
      return;
    }
    if (_framelessAwaitingFinal)
    {
      /* YW-043: 无框 ASR 转写态再按热键 -> 先保底落框或剪贴板兜底再取消收起，绝不丢稿 */
      [self cancelFramelessVoiceKeepText:YES];
      _lastTriggerMs = yw_mac_ctrl_mono_ms();
      return;
    }
    [self preserveUncommittedFramelessTextBeforeReset];
    [self resetFramelessState];
    [focused handleGlobalVoiceHotkeyPressed];
    _lastTriggerMs = yw_mac_ctrl_mono_ms();
    return;
  }

  /* 无输入框场景（桌面 / PDF / 浏览器阅读区）：走全局无框语音协调器 */
  if ([YWMacVoiceWindow sharedWindow].isCopyableMode)
  {
    [[YWMacVoiceWindow sharedWindow] hide];
  }
  if (_framelessActive)
  {
    [self stopFramelessRecordingShowAsr:YES];
    _lastTriggerMs = yw_mac_ctrl_mono_ms();
    return;
  }
  if (_framelessAwaitingFinal)
  {
    /* YW-043: 无框 ASR 转写态再按热键 -> 先保底落框或剪贴板兜底再取消收起，绝不丢稿 */
    [self cancelFramelessVoiceKeepText:YES];
    _lastTriggerMs = yw_mac_ctrl_mono_ms();
    return;
  }

  [self startFramelessRecordingHandsFree:NO];
}

- (void)handleFloatingButtonToggle
{
  if (!_voiceEnabled)
  {
    return;
  }
  YiweiInputController *focused = yw_mac_active_focused_controller();
  if (focused != nil && !_framelessActive && !_framelessAwaitingFinal)
  {
    [self preserveUncommittedFramelessTextBeforeReset];
    [self resetFramelessState];
    [focused handleFloatingVoiceToggle];
    _lastTriggerMs = yw_mac_ctrl_mono_ms();
    return;
  }
  if (_framelessActive)
  {
    [self stopFramelessRecordingShowAsr:YES];
    _lastTriggerMs = yw_mac_ctrl_mono_ms();
    return;
  }
  if (_framelessAwaitingFinal)
  {
    /* YW-043: 无框 ASR 转写态点击悬浮球主球 -> 保底落框或剪贴板兜底再取消收起，绝不丢稿 */
    [self cancelFramelessVoiceKeepText:YES];
    _lastTriggerMs = yw_mac_ctrl_mono_ms();
    return;
  }
  [self startFramelessRecordingHandsFree:YES];
}

- (void)handleOrbDeleteChar
{
  /* Electron/Antigravity/终端等应用普遍吞掉 IMKit insertText:@"" 删字：
   * 有辅助功能权限时直接优先走原生
   * kVK_Delete，彻底穿透全部应用；未授权则自动引导系统辅助功能入表并回退 IMKit */
  if ([self canPostSyntheticOrbKey])
  {
    (void)yw_mac_post_synthetic_key(kVK_Delete, 0, _orbKeyEventHandlerForTesting);
    return;
  }
  [self promptAccessibilityIfNeeded];
  YiweiInputController *focused = yw_mac_active_focused_controller();
  yw_mac_voice_trace("[orb] postKey vk=0x%x ax=0 fallbackFocused=%d", (unsigned)kVK_Delete,
                     focused != nil ? 1 : 0);
  if (focused != nil && [focused performOrbDeleteChar])
  {
    return;
  }
  [self hintAccessibilityOnceIfNeeded];
}

- (void)handleOrbDeleteWord
{
  /* YW-087: 右键短点 / Afar-iPad 触控长按瞬时右键脉冲 (<120ms) ⌫：删一整词/一小段（原生 ⌥⌫） */
  if ([self canPostSyntheticOrbKey])
  {
    (void)yw_mac_post_synthetic_key(kVK_Delete, kCGEventFlagMaskAlternate,
                                    _orbKeyEventHandlerForTesting);
    return;
  }
  [self promptAccessibilityIfNeeded];
  YiweiInputController *focused = yw_mac_active_focused_controller();
  yw_mac_voice_trace("[orb] postKey vk=0x%x flags=opt ax=0 fallbackFocused=%d",
                     (unsigned)kVK_Delete, focused != nil ? 1 : 0);
  if (focused != nil && [focused performOrbDeleteWord])
  {
    return;
  }
  [self hintAccessibilityOnceIfNeeded];
}

- (void)handleOrbUndoLastSentence
{
  /* #472: 悬浮球 ↩ 直接发送系统原生 ⌘Z（撤销），不再依赖 30s 整理槽、不再弹「无可撤回的整理」 */
  if ([self canPostSyntheticOrbKey])
  {
    (void)yw_mac_post_synthetic_key(kVK_ANSI_Z, kCGEventFlagMaskCommand,
                                    _orbKeyEventHandlerForTesting);
    return;
  }
  [self promptAccessibilityIfNeeded];
  yw_mac_voice_trace("[orb] postKey vk=0x%x flags=cmd ax=0", (unsigned)kVK_ANSI_Z);
  [self hintAccessibilityOnceIfNeeded];
}

- (void)handleOrbSendReturn
{
  YiweiInputController *focused = yw_mac_active_focused_controller();
  if (focused != nil && focused.isVoiceStopping)
  {
    [focused cancelActiveVoiceKeepPreedit:YES client:([focused client] ?: (id<IMKTextInput>)nil)];
  }
  if ([self canPostSyntheticOrbKey])
  {
    (void)yw_mac_post_synthetic_key(kVK_Return, 0, _orbKeyEventHandlerForTesting);
    return;
  }
  [self promptAccessibilityIfNeeded];
  if (focused != nil && [focused performOrbSendReturn])
  {
    return;
  }
  [self hintAccessibilityOnceIfNeeded];
}

- (void)handleGlobalHotkeyReleased
{
  if (!_voiceEnabled)
  {
    return;
  }
  YiweiInputController *focused = yw_mac_active_focused_controller();
  if (focused != nil)
  {
    [focused handleGlobalVoiceHotkeyReleased];
    return;
  }
  if (!_framelessActive || _framelessHandsFree || _framelessHkDownMs == 0u)
  {
    return;
  }
  uint64_t now = yw_mac_ctrl_mono_ms();
  uint64_t held = (now >= _framelessHkDownMs) ? (now - _framelessHkDownMs) : 0u;
  _framelessHkDownMs = 0u;
  yw_mac_voice_trace("Carbon hkReleased frameless heldMs=%llu", (unsigned long long)held);
  if (held < 350u)
  {
    /* 短按 (<350ms) 松手保持免提录音，再按一次停止 */
    _framelessHandsFree = YES;
    return;
  }
  /* 长按 (>=350ms) 松手即停录（按住说） */
  [self stopFramelessRecordingShowAsr:YES];
}

- (void)udsClient:(YWMacUdsClient *)client didChangeConfig:(YWMacSettingsSnapshot *)snapshot
{
  (void)client;
  [self syncHotkeyFromSnapshot:snapshot];
}

- (void)handleEditableFramelessVoiceEvent:(YWMacVoiceEvent *)event
{
  if (event.state == YWMacVoiceStateRec || event.state == YWMacVoiceStateAsr)
  {
    _framelessActive = (event.state == YWMacVoiceStateRec);
    _framelessAwaitingFinal = YES;
    if (!_framelessActive)
    {
      [[YWMacFloatOrbWindow sharedWindow] setRecording:NO];
    }
    if (event.state == YWMacVoiceStateRec && event.finalText.length > 0)
    {
      /* YW-014 P0
       * 二次实测核验：落框前确认焦点仍在真实输入框内；若已切到空白区则立刻降级为气泡+剪贴板，绝不盲贴空气
       */
      if ([self probeFocusedEditableState] != YWMacAxFocusEditable)
      {
        yw_mac_voice_trace(
            "Frameless seg focus lost before paste uid=%llu -> downgrade to bubble+clipboard",
            (unsigned long long)event.utterId);
        _framelessTargetEditable = NO;
        [_framelessAccumText appendString:event.finalText];
        [[YWMacVoiceDraftStore sharedStore] appendSegment:event.finalText forUtterId:event.utterId];
        _framelessLastPreview = [_framelessAccumText copy];
        [self copyFallbackTextSilently:_framelessAccumText];
        YWMacVoiceEvent *dispEv = [[YWMacVoiceEvent alloc] init];
        dispEv.utterId = event.utterId;
        dispEv.state = event.state;
        dispEv.audioLevel = event.audioLevel;
        dispEv.warnCode = event.warnCode;
        dispEv.rawText = [_framelessAccumText copy];
        [self showFramelessVoiceBar:dispEv];
        return;
      }
      yw_mac_voice_trace("Frameless voiceCommit seg uid=%llu rawLen=%lu finalLen=%lu",
                         (unsigned long long)event.utterId, (unsigned long)event.rawText.length,
                         (unsigned long)event.finalText.length);
      [self injectTextViaPaste:event.finalText];
      [[YWMacVoiceDraftStore sharedStore] appendSegment:event.finalText forUtterId:event.utterId];
      _framelessInjectedAny = YES;
      [_framelessCommittedSegs appendString:event.finalText];
      _framelessLastSegFinal = [event.finalText copy];
      _framelessLastPreview = nil;
      [YWMacVoiceWindow sharedWindow].voiceView.previewText = nil;
    }
    else if (event.rawText.length > 0)
    {
      _framelessLastPreview = [event.rawText copy];
    }
    [self showFramelessVoiceBar:event];
    return;
  }

  BOOL stillEditableNow = ([self probeFocusedEditableState] == YWMacAxFocusEditable);
  BOOL midSentenceTrim = _framelessMidSentenceInsert;
  NSString *committedSegs = [_framelessCommittedSegs copy];
  NSString *lastSegFinal = [_framelessLastSegFinal copy];
  NSString *accumUncommitted = [_framelessAccumText copy];
  [self resetFramelessState];
  NSString *injectFinal = yw_mac_apply_mid_sentence_trim(event.finalText, midSentenceTrim);
  if (!stillEditableNow && (injectFinal.length > 0 || accumUncommitted.length > 0))
  {
    /* 终态落框前焦点已不在输入框：直接降级为剪贴板保底 + 轻提示，绝不盲发 ⌘V 再覆盖原剪贴板 */
    NSString *fallbackText = (accumUncommitted.length > 0 && injectFinal.length > 0 &&
                              ![accumUncommitted isEqualToString:injectFinal])
                                 ? [accumUncommitted stringByAppendingString:injectFinal]
                                 : (injectFinal.length > 0 ? injectFinal : accumUncommitted);
    yw_mac_voice_trace(
        "Frameless end focus lost before paste uid=%llu len=%lu -> downgrade to copyFallback",
        (unsigned long long)event.utterId, (unsigned long)fallbackText.length);
    [[YWMacVoiceDraftStore sharedStore] replaceFullText:fallbackText forUtterId:event.utterId];
    [self copyFallbackTextWithToast:fallbackText];
    return;
  }
  if (injectFinal.length > 0)
  {
    BOOL isDupExact = (committedSegs.length > 0 &&
                       ([injectFinal isEqualToString:committedSegs] ||
                        (lastSegFinal.length > 0 && [injectFinal isEqualToString:lastSegFinal])));
    if (isDupExact)
    {
      yw_mac_voice_trace(
          "Frameless voiceCommit end uid=%llu state=%ld prevLen=%lu finalLen=%lu action=skipSame",
          (unsigned long long)event.utterId, (long)event.state, (unsigned long)committedSegs.length,
          (unsigned long)injectFinal.length);
    }
    else
    {
      yw_mac_voice_trace(
          "Frameless voiceCommit end uid=%llu state=%ld prevLen=%lu finalLen=%lu action=paste",
          (unsigned long long)event.utterId, (long)event.state, (unsigned long)committedSegs.length,
          (unsigned long)injectFinal.length);
      [self injectTextViaPaste:injectFinal];
      [[YWMacVoiceDraftStore sharedStore] appendSegment:injectFinal forUtterId:event.utterId];
    }
  }
  if (event.warnCode != 0)
  {
    [[YWMacVoiceWindow sharedWindow] showTemporaryWarning:yw_mac_voice_warn_message(event.warnCode)
                                                    caret:NSZeroRect
                                              durationSec:2.5];
  }
  else
  {
    [[YWMacVoiceWindow sharedWindow] hide];
  }
}

- (void)handleNonEditableFramelessVoiceEvent:(YWMacVoiceEvent *)event
{
  if (event.state == YWMacVoiceStateRec || event.state == YWMacVoiceStateAsr)
  {
    BOOL isStoppingAdopt = (event.utterId != 0u && event.utterId == _stoppingUtterId);
    _framelessActive = (!isStoppingAdopt && event.state == YWMacVoiceStateRec);
    _framelessAwaitingFinal = YES;
    if (!_framelessActive)
    {
      [[YWMacFloatOrbWindow sharedWindow] setRecording:NO];
    }
    if (event.finalText.length > 0)
    {
      [_framelessAccumText appendString:event.finalText];
      [[YWMacVoiceDraftStore sharedStore] appendSegment:event.finalText forUtterId:event.utterId];
      _framelessLastPreview = [_framelessAccumText copy];
      yw_mac_voice_trace("Frameless voiceCommit non-editable seg uid=%llu segLen=%lu accumLen=%lu",
                         (unsigned long long)event.utterId, (unsigned long)event.finalText.length,
                         (unsigned long)_framelessAccumText.length);
      [self copyFallbackTextSilently:_framelessAccumText];
      if (!isStoppingAdopt)
      {
        YWMacVoiceEvent *dispEv = [[YWMacVoiceEvent alloc] init];
        dispEv.utterId = event.utterId;
        dispEv.state = event.state;
        dispEv.audioLevel = event.audioLevel;
        dispEv.warnCode = event.warnCode;
        dispEv.rawText = [_framelessAccumText copy];
        [self showFramelessVoiceBar:dispEv];
      }
    }
    else if (!isStoppingAdopt)
    {
      NSString *livePreview = nil;
      if (_framelessAccumText.length > 0 && event.rawText.length > 0)
      {
        livePreview = [_framelessAccumText stringByAppendingString:event.rawText];
      }
      else if (event.rawText.length > 0)
      {
        livePreview = event.rawText;
      }
      else if (_framelessAccumText.length > 0)
      {
        livePreview = [_framelessAccumText copy];
      }
      if (livePreview.length > 0)
      {
        _framelessLastPreview = [livePreview copy];
      }
      YWMacVoiceEvent *dispEv = [[YWMacVoiceEvent alloc] init];
      dispEv.utterId = event.utterId;
      dispEv.state = event.state;
      dispEv.audioLevel = event.audioLevel;
      dispEv.warnCode = event.warnCode;
      dispEv.rawText = livePreview;
      [self showFramelessVoiceBar:dispEv];
    }
    return;
  }
  if (event.finalText.length > 0)
  {
    if ([_framelessAccumText isEqualToString:event.finalText])
    {
      [_framelessAccumText setString:event.finalText];
    }
    else
    {
      [_framelessAccumText appendString:event.finalText];
    }
  }
  NSString *fullCopy =
      (_framelessAccumText.length > 0) ? [_framelessAccumText copy] : [_framelessLastPreview copy];
  yw_mac_voice_trace("Frameless voiceCommit non-editable end uid=%llu fullLen=%lu",
                     (unsigned long long)event.utterId, (unsigned long)fullCopy.length);
  [self resetFramelessState];
  if (fullCopy.length > 0)
  {
    /* 无输入框/跨输入法复制兜底：写入剪贴板并在底部小药丸原地轻提示 1.5s 自动淡出 */
    [[YWMacVoiceDraftStore sharedStore] replaceFullText:fullCopy forUtterId:event.utterId];
    [self copyFallbackTextWithToast:fullCopy];
  }
  else if (event.warnCode != 0)
  {
    [[YWMacVoiceWindow sharedWindow] showTemporaryWarning:yw_mac_voice_warn_message(event.warnCode)
                                                    caret:NSZeroRect
                                              durationSec:2.5];
  }
  else
  {
    [[YWMacVoiceWindow sharedWindow] hide];
  }
}

- (void)udsClient:(YWMacUdsClient *)client didReceiveVoiceEvent:(YWMacVoiceEvent *)event
{
  (void)client;
  if (event == nil)
  {
    return;
  }
  /* 严格 utterId 隔离 + 单一归属原则：
   * 只有属于本协调器发起的 _framelessUtterId 才由本协调器处理，彻底杜绝与 IMKit 双路抢单重复上屏；
   * 已取消代次绝不复活，已停录代次绝不被滞后 REC 重置。 */
  if (event.utterId != 0u && event.utterId == _dismissedUtterId)
  {
    return;
  }
  if (event.state == YWMacVoiceStateRec && event.utterId != 0u &&
      event.utterId == _stoppingUtterId && event.finalText.length == 0)
  {
    return;
  }
  if ((!_framelessActive && !_framelessAwaitingFinal) || _framelessUtterId == 0u ||
      event.utterId != _framelessUtterId)
  {
    return;
  }
  if (_framelessTargetEditable)
  {
    [self handleEditableFramelessVoiceEvent:event];
    return;
  }
  [self handleNonEditableFramelessVoiceEvent:event];
}

@end
