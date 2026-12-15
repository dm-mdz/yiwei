/**
 ******************************************************************************
 * @file    yw_mac_input_controller_voice.m
 * @brief   YiweiInputController 语音热键会话、微上下文感知、实时气泡与落字管线实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#import "yw_mac_cand_window.h"
#import "yw_mac_float_orb.h"
#import "yw_mac_input_controller_internal.h"
#import "yw_mac_popover.h"
#import "yw_mac_voice_draft.h"
#include "yw_shell_voice_text.h"
#import <AVFoundation/AVFoundation.h>
#import <ApplicationServices/ApplicationServices.h>
#include <stdlib.h>
#include <string.h>

BOOL yw_mac_is_mid_sentence_following_char(unichar ch)
{
  return (0 != yw_shell_voice_is_mid_sentence_char((uint32)ch)) ? YES : NO;
}

NSString *yw_mac_apply_mid_sentence_trim(NSString *text, BOOL midSentenceInsert)
{
  if (!midSentenceInsert || text.length == 0u)
  {
    return text;
  }
  const char *cStr = text.UTF8String;
  if (cStr == NULL || cStr[0] == '\0')
  {
    return text;
  }
  size_t len = strlen(cStr);
  char stackBuf[512];
  char *buf = stackBuf;
  if ((len + 1u) > sizeof(stackBuf))
  {
    buf = (char *)malloc(len + 1u);
    if (buf == NULL)
    {
      return text;
    }
  }
  memcpy(buf, cStr, len + 1u);
  size_t newLen = yw_shell_voice_trim_mid_sentence(buf, 1);
  NSString *res = (newLen == len) ? text : ([NSString stringWithUTF8String:buf] ?: text);
  if (buf != stackBuf)
  {
    free(buf);
  }
  return res;
}

NSArray<NSString *> *yw_mac_extract_context_terms(NSString *_Nullable precedingText,
                                                  NSUInteger maxTerms)
{
  if (precedingText.length == 0u || maxTerms == 0u)
  {
    return @[];
  }
  const char *cStr = precedingText.UTF8String;
  if (cStr == NULL || cStr[0] == '\0')
  {
    return @[];
  }
  char terms[YW_SHELL_VOICE_CTX_TERM_MAX][YW_SHELL_VOICE_CTX_TERM_CAP];
  uint32 limit = (maxTerms > (NSUInteger)YW_SHELL_VOICE_CTX_TERM_MAX)
                     ? YW_SHELL_VOICE_CTX_TERM_MAX
                     : (uint32)maxTerms;
  uint32 cnt = yw_shell_voice_extract_context_terms_utf8(cStr, strlen(cStr), terms, limit);
  NSMutableArray<NSString *> *picked = [NSMutableArray arrayWithCapacity:cnt];
  for (uint32 i = 0u; i < cnt; i++)
  {
    NSString *tok = [NSString stringWithUTF8String:terms[i]];
    if (tok != nil)
    {
      [picked addObject:tok];
    }
  }
  return picked;
}

void yw_mac_probe_ax_micro_context(BOOL *_Nullable outMidSentence,
                                   NSArray<NSString *> *_Nullable *_Nullable outTerms)
{
  if (outMidSentence != NULL)
  {
    *outMidSentence = NO;
  }
  if (outTerms != NULL)
  {
    *outTerms = nil;
  }
  if (!AXIsProcessTrusted())
  {
    return;
  }
  AXUIElementRef sysWide = AXUIElementCreateSystemWide();
  if (sysWide == NULL)
  {
    return;
  }
  (void)AXUIElementSetMessagingTimeout(sysWide, 0.08f);
  CFTypeRef focusedRef = NULL;
  AXError err = AXUIElementCopyAttributeValue(sysWide, kAXFocusedUIElementAttribute, &focusedRef);
  CFRelease(sysWide);
  if (err != kAXErrorSuccess || focusedRef == NULL)
  {
    return;
  }
  AXUIElementRef elem = (AXUIElementRef)focusedRef;
  (void)AXUIElementSetMessagingTimeout(elem, 0.08f);
  CFTypeRef rangeValRef = NULL;
  if (AXUIElementCopyAttributeValue(elem, kAXSelectedTextRangeAttribute, &rangeValRef) ==
          kAXErrorSuccess &&
      rangeValRef != NULL && CFGetTypeID(rangeValRef) == AXValueGetTypeID())
  {
    CFRange selRange = CFRangeMake(0, 0);
    if (AXValueGetValue((AXValueRef)rangeValRef, kAXValueCFRangeType, &selRange) &&
        selRange.location >= 0 && selRange.length >= 0)
    {
      if (outMidSentence != NULL)
      {
        CFRange afterRange = CFRangeMake(selRange.location + selRange.length, 1);
        AXValueRef afterParam = AXValueCreate(kAXValueCFRangeType, &afterRange);
        if (afterParam != NULL)
        {
          CFTypeRef afterStrRef = NULL;
          if (AXUIElementCopyParameterizedAttributeValue(
                  elem, kAXStringForRangeParameterizedAttribute, afterParam, &afterStrRef) ==
                  kAXErrorSuccess &&
              afterStrRef != NULL)
          {
            if (CFGetTypeID(afterStrRef) == CFStringGetTypeID())
            {
              NSString *afterStr = (__bridge NSString *)afterStrRef;
              if (afterStr.length >= 1u)
              {
                *outMidSentence =
                    yw_mac_is_mid_sentence_following_char([afterStr characterAtIndex:0]);
              }
            }
            CFRelease(afterStrRef);
          }
          CFRelease(afterParam);
        }
      }
      if (outTerms != NULL && selRange.location > 0)
      {
        CFIndex preLen = (selRange.location > 100) ? 100 : selRange.location;
        CFRange preRange = CFRangeMake(selRange.location - preLen, preLen);
        AXValueRef preParam = AXValueCreate(kAXValueCFRangeType, &preRange);
        if (preParam != NULL)
        {
          CFTypeRef preStrRef = NULL;
          if (AXUIElementCopyParameterizedAttributeValue(elem,
                                                         kAXStringForRangeParameterizedAttribute,
                                                         preParam, &preStrRef) == kAXErrorSuccess &&
              preStrRef != NULL)
          {
            if (CFGetTypeID(preStrRef) == CFStringGetTypeID())
            {
              NSString *preStr = (__bridge NSString *)preStrRef;
              NSArray<NSString *> *terms = yw_mac_extract_context_terms(preStr, 8u);
              if (terms.count > 0u)
              {
                *outTerms = terms;
              }
            }
            CFRelease(preStrRef);
          }
          CFRelease(preParam);
        }
      }
    }
    CFRelease(rangeValRef);
  }
  CFRelease(focusedRef);
}

@implementation YiweiInputController (YWMacVoiceInternal)

- (void)clearPreeditForVoiceWakeOnClient:(nullable id<IMKTextInput>)client
{
  if (!_hasPreedit)
  {
    return;
  }
  id<IMKTextInput> targetClient = client ?: ([self client] ?: (id<IMKTextInput>)_lastTextClient);
  YWMacCandPage *escPage = nil;
  (void)[_ipc sendKeyEventWithSessionId:_sessionId
                                keycode:0xFF1Bu
                                   mods:0u
                                   isUp:NO
                            secureField:NO
                                outPage:&escPage];
  [self clearPreeditOnClient:targetClient];
  _hasPreedit = NO;
}

BOOL yw_mac_ensure_mic_permission(NSRect caret)
{
  AVAuthorizationStatus micSt =
      (yw_mac_mic_auth_status_override() != nil)
          ? (AVAuthorizationStatus)yw_mac_mic_auth_status_override().integerValue
          : [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio];
  if (micSt == AVAuthorizationStatusNotDetermined)
  {
    [[YWMacVoiceWindow sharedWindow] showTemporaryWarning:@"请在系统弹窗中允许「一苇」访问麦克风"
                                                    caret:caret
                                              durationSec:2.5];
    [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio
                             completionHandler:^(BOOL granted) {
                               yw_mac_run_on_main(^{
                                 if (!granted)
                                 {
                                   [[YWMacVoiceWindow sharedWindow]
                                       showTemporaryWarning:
                                           @"需要麦克风权限，请在系统设置中允许「一苇」访问麦克风"
                                                      caret:NSZeroRect
                                                durationSec:2.5];
                                 }
                               });
                             }];
    return NO;
  }
  if (micSt == AVAuthorizationStatusDenied || micSt == AVAuthorizationStatusRestricted)
  {
    [[YWMacVoiceWindow sharedWindow]
        showTemporaryWarning:@"需要麦克风权限，请在系统设置中允许「一苇」访问麦克风"
                       caret:caret
                 durationSec:2.5];
    if (yw_mac_mic_auth_status_override() == nil)
    {
      NSURL *u =
          [NSURL URLWithString:
                     @"x-apple.systempreferences:com.apple.preference.security?Privacy_Microphone"];
      if (u != nil)
      {
        [[NSWorkspace sharedWorkspace] openURL:u];
      }
    }
    return NO;
  }
  return YES;
}

- (void)probeMicroContextForClient:(nullable id<IMKTextInput>)client
                    outMidSentence:(BOOL *)outMidSentence
                          outTerms:(NSArray<NSString *> *_Nullable *_Nullable)outTerms
{
  if (outMidSentence != NULL)
  {
    *outMidSentence = NO;
  }
  if (outTerms != NULL)
  {
    *outTerms = nil;
  }
  BOOL gotImkitSlice = NO;
  if (client != nil && [(id)client respondsToSelector:@selector(selectedRange)] &&
      [(id)client respondsToSelector:@selector(attributedSubstringFromRange:)])
  {
    NSRange sel = [client selectedRange];
    if (sel.location != NSNotFound)
    {
      @try
      {
        if (outMidSentence != NULL)
        {
          NSAttributedString *afterAttr =
              [client attributedSubstringFromRange:NSMakeRange(sel.location + sel.length, 1u)];
          if (afterAttr != nil)
          {
            gotImkitSlice = YES;
            if (afterAttr.string.length >= 1u)
            {
              *outMidSentence =
                  yw_mac_is_mid_sentence_following_char([afterAttr.string characterAtIndex:0]);
            }
          }
        }
        if (outTerms != NULL && sel.location > 0u)
        {
          NSUInteger preLen = (sel.location > 100u) ? 100u : sel.location;
          NSAttributedString *preAttr =
              [client attributedSubstringFromRange:NSMakeRange(sel.location - preLen, preLen)];
          if (preAttr.string.length > 0u)
          {
            gotImkitSlice = YES;
            NSArray<NSString *> *terms = yw_mac_extract_context_terms(preAttr.string, 8u);
            if (terms.count > 0u)
            {
              *outTerms = terms;
            }
          }
        }
      }
      @catch (NSException *ex)
      {
        (void)ex;
      }
    }
  }
  if (!gotImkitSlice && !yw_mac_has_ime_client_override())
  {
    yw_mac_probe_ax_micro_context(outMidSentence, outTerms);
  }
}

- (BOOL)isClientRealEditableForVoice:(nullable id<IMKTextInput>)client
{
  return [self isClientRealEditableForVoice:client outAxState:NULL];
}

- (BOOL)isClientRealEditableForVoice:(nullable id<IMKTextInput>)client
                          outAxState:(nullable YWMacAxFocusState *)outAxState
{
  if (outAxState != NULL)
  {
    *outAxState = YWMacAxFocusNone;
  }
  if (client == nil)
  {
    return NO;
  }
  NSRange sel = kYWNotFoundRange;
  if ([(id)client respondsToSelector:@selector(selectedRange)])
  {
    sel = [client selectedRange];
  }
  NSRect rawRect = NSZeroRect;
  if ([(id)client respondsToSelector:@selector(attributesForCharacterIndex:lineHeightRectangle:)])
  {
    [client attributesForCharacterIndex:0 lineHeightRectangle:&rawRect];
  }
  BOOL emptyCaret = (NSEqualPoints(rawRect.origin, NSZeroPoint) && NSIsEmptyRect(rawRect));

  /* 第一性原理：不再被 emptyCaret 挡住！
   * Electron/飞书点空白区时常重发 activateServer 并携带旧的非零 rawRect；
   * 若 AX 明确读出非编辑容器/密码框，直接判定 NO（绝不抢活录、绝不关气泡）；
   * 若 AX 明确读出真实输入框，判定 YES；仅当 AX 为 Unknown（无权限或读不到）时回退 sel +
   * emptyCaret。 */
  YWMacAxFocusState axState = YWMacAxFocusNone;
  BOOL hasAxResult = NO;
  if (yw_mac_active_global_voice_coord() != nil &&
      yw_mac_active_global_voice_coord().axEditableOverrideForTesting != nil)
  {
    NSInteger v = yw_mac_active_global_voice_coord().axEditableOverrideForTesting.integerValue;
    if (v == YWMacAxFocusEditable)
    {
      axState = YWMacAxFocusEditable;
    }
    else if (v == YWMacAxFocusSecure)
    {
      axState = YWMacAxFocusSecure;
    }
    else if (v == YWMacAxFocusExplicitNonEditable)
    {
      axState = YWMacAxFocusExplicitNonEditable;
    }
    else
    {
      axState = YWMacAxFocusNone;
    }
    hasAxResult = YES;
  }
  else if (!yw_mac_has_ime_client_override() && AXIsProcessTrusted())
  {
    axState = yw_mac_ax_focused_editable_state();
    hasAxResult = YES;
  }
  if (outAxState != NULL)
  {
    *outAxState = axState;
  }

  if (hasAxResult)
  {
    if (axState == YWMacAxFocusSecure || axState == YWMacAxFocusExplicitNonEditable)
    {
      return NO;
    }
    if (axState == YWMacAxFocusEditable)
    {
      return YES;
    }
  }

  if (sel.location == NSNotFound && emptyCaret)
  {
    return NO;
  }
  if (emptyCaret && hasAxResult && axState == YWMacAxFocusNone)
  {
    return NO;
  }
  return YES;
}

- (void)syncFakeFocusClipboardSilently:(NSString *)text
{
  if (text.length == 0)
  {
    return;
  }
  if (yw_mac_active_global_voice_coord() != nil)
  {
    [yw_mac_active_global_voice_coord() copyFallbackTextSilently:text];
    return;
  }
  NSPasteboard *pb = [NSPasteboard generalPasteboard];
  [pb clearContents];
  [pb setString:text forType:NSPasteboardTypeString];
}

- (void)copyFakeFocusResultWithToast:(NSString *)text
{
  if (text.length == 0)
  {
    return;
  }
  if (yw_mac_active_global_voice_coord() != nil)
  {
    [yw_mac_active_global_voice_coord() copyFallbackTextWithToast:text];
    return;
  }
  [[YWMacVoiceWindow sharedWindow] showCopyableResult:text
                                                caret:NSZeroRect
                                           pasteboard:[NSPasteboard generalPasteboard]
                                               onCopy:nil];
}

void yw_mac_trace_voice_ui_if_changed(BOOL bubble, NSString *_Nullable preview,
                                      YWMacVoiceState state)
{
  static BOOL s_inited = NO;
  static BOOL s_lastBubble = NO;
  static YWMacVoiceState s_lastState = YWMacVoiceStateIdle;
  static NSString *s_lastPreview = nil;
  NSString *curPrev = preview ?: @"";
  if (!s_inited || s_lastBubble != bubble || s_lastState != state ||
      ![curPrev isEqualToString:(s_lastPreview ?: @"")])
  {
    s_inited = YES;
    s_lastBubble = bubble;
    s_lastState = state;
    s_lastPreview = [curPrev copy];
    yw_mac_voice_trace("VoiceUI bubble=%d previewLen=%lu state=%ld", (int)bubble,
                       (unsigned long)curPrev.length, (long)state);
  }
}

- (void)showVoiceWindowForEvent:(YWMacVoiceEvent *)event
                         client:(nullable id<IMKTextInput>)textClient
{
  YWMacVoiceWindow *win = [YWMacVoiceWindow sharedWindow];
  /* 全应用统一气泡实时预览（有框=气泡预览+干净落字；无框=气泡预览+自动复制） */
  win.voiceView.showLivePreviewInRec = YES;
  yw_mac_trace_voice_ui_if_changed(win.voiceView.showLivePreviewInRec, event.rawText, event.state);
  BOOL needCaretRefresh = (!_hasCachedCaret || event.state != _lastVoiceWindowState);
  _lastVoiceWindowState = event.state;
  NSRect caret = [self cachedCaretRectForClient:textClient forceRefresh:needCaretRefresh];
  __weak YiweiInputController *weakSelf = self;
  [win syncVoiceLang:_voiceLang
        onSelectLang:^(YWMacVoiceLang lang) {
          YiweiInputController *s = weakSelf;
          if (s != nil && [s->_ipc updateVoiceLang:lang])
          {
            s->_voiceLang = lang;
            [[YiweiInputController sharedStatusPopover] applyVoiceLangFromMenu:lang];
          }
        }];
  YWMacStatusPopover *sharedPop = [YiweiInputController sharedStatusPopover];
  [win syncMicDevice:(sharedPop.snapshot.voiceMicDevice ?: @"")
      fetchDevices:^NSArray<YWMacAudioDevice *> * {
        YiweiInputController *s = weakSelf;
        NSArray<YWMacAudioDevice *> *devs = nil;
        if (s != nil && [s->_ipc fetchAudioDevices:&devs] && devs != nil)
        {
          return devs;
        }
        return @[];
      }
      onSelectMic:^(NSString *devName) {
        YiweiInputController *s = weakSelf;
        if (s != nil && [s->_ipc updateVoiceMicDevice:devName])
        {
          [[YiweiInputController sharedStatusPopover] applyVoiceMicFromMenu:devName];
        }
      }];
  win.voiceView.onStop = ^{
    YiweiInputController *strongSelf = weakSelf;
    if (strongSelf != nil && strongSelf->_isVoiceActive && !strongSelf->_voiceStopping)
    {
      id<IMKTextInput> stopClient =
          [strongSelf client] ?: (id<IMKTextInput>)strongSelf->_lastTextClient;
      [strongSelf stopActiveVoiceShowAsr:YES client:stopClient];
    }
  };
  [win updateWithVoiceEvent:event
                      caret:caret
                   onCancel:^{
                     YiweiInputController *strongSelf = weakSelf;
                     if (strongSelf != nil)
                     {
                       id<IMKTextInput> cancelClient =
                           [strongSelf client] ?: (id<IMKTextInput>)strongSelf->_lastTextClient;
                       [strongSelf cancelActiveVoiceKeepPreedit:NO client:cancelClient];
                     }
                   }];
}

- (void)stopActiveVoiceShowAsr:(BOOL)showAsr client:(nullable id<IMKTextInput>)client
{
  yw_mac_voice_trace("IMKit stopActiveVoice sid=%llu uid=%llu showAsr=%d",
                     (unsigned long long)_sessionId, (unsigned long long)_activeUtterId,
                     (int)showAsr);
  uint64_t uid = _activeUtterId;
  _stoppingUtterId = uid;
  YWMacVoiceState stopState = YWMacVoiceStateAsr;
  BOOL stopOk = [_ipc voiceStopWithSessionId:_sessionId utterId:uid outVoiceState:&stopState];
  _voiceHandsFree = NO;
  [[YWMacFloatOrbWindow sharedWindow] setRecording:NO];
  if (stopOk && stopState == YWMacVoiceStateIdle)
  {
    /* YW-041: 服务端空录 0ms 已同步归 IDLE，直接复位并静默隐藏胶囊，绝不抢画「转写中…」 */
    [self recordDismissedUtterId:uid];
    _isVoiceActive = NO;
    _voiceStopping = NO;
    _stoppingUtterId = 0u;
    _voiceMidSentenceInsert = NO;
    _voiceFakeFocusMode = NO;
    [_voiceFakeFocusAccum setString:@""];
    _voiceFakeFocusLastPreview = nil;
    _lastVoicePreedit = nil;
    [YWMacVoiceWindow sharedWindow].voiceView.previewText = nil;
    [[YWMacVoiceWindow sharedWindow] hide];
    return;
  }
  _voiceStopping = stopOk;
  if (stopOk)
  {
    if (showAsr)
    {
      YWMacVoiceEvent *asrEv = [[YWMacVoiceEvent alloc] init];
      asrEv.utterId = uid;
      asrEv.state = YWMacVoiceStateAsr;
      NSString *keepPrev = _voiceFakeFocusMode ? _voiceFakeFocusLastPreview : _lastVoicePreedit;
      if (keepPrev.length > 0)
      {
        asrEv.rawText = keepPrev;
      }
      [self showVoiceWindowForEvent:asrEv client:client];
    }
  }
  else
  {
    _isVoiceActive = NO;
    _stoppingUtterId = 0u;
    [YWMacVoiceWindow sharedWindow].voiceView.previewText = nil;
    [[YWMacVoiceWindow sharedWindow] hide];
  }
}

- (void)cancelActiveVoiceKeepPreedit:(BOOL)keepPreedit client:(nullable id<IMKTextInput>)client
{
  if (client == nil)
  {
    client = [self client] ?: (id<IMKTextInput>)_lastTextClient;
  }
  yw_mac_voice_trace("IMKit cancelActiveVoice sid=%llu uid=%llu keepPreedit=%d fakeFocus=%d",
                     (unsigned long long)_sessionId, (unsigned long long)_activeUtterId,
                     (int)keepPreedit, (int)_voiceFakeFocusMode);
  BOOL preservedToast = NO;
  uint64_t dismissUid = (_stoppingUtterId != 0u) ? _stoppingUtterId : _activeUtterId;
  if (keepPreedit && _voiceFakeFocusMode)
  {
    NSString *bestCopy = (_voiceFakeFocusLastPreview.length > _voiceFakeFocusAccum.length)
                             ? [_voiceFakeFocusLastPreview copy]
                             : [_voiceFakeFocusAccum copy];
    if (bestCopy.length == 0 && _lastVoicePreedit.length > 0)
    {
      bestCopy = [_lastVoicePreedit copy];
    }
    if (bestCopy.length > 0)
    {
      [[YWMacVoiceDraftStore sharedStore] replaceFullText:bestCopy forUtterId:dismissUid];
      [self copyFakeFocusResultWithToast:bestCopy];
      preservedToast = YES;
    }
  }
  else if (keepPreedit && _lastVoicePreedit.length > 0)
  {
    if (client != nil && _isFocused)
    {
      [self insertVoiceText:_lastVoicePreedit replacementRange:kYWNotFoundRange client:client];
      [[YWMacVoiceDraftStore sharedStore] appendSegment:_lastVoicePreedit forUtterId:dismissUid];
      _lastCommittedVoiceLen = _lastVoicePreedit.length;
      _hasPreedit = NO;
      _lastVoicePreedit = nil;
      _hasCachedCaret = NO;
    }
    else
    {
      [[YWMacVoiceDraftStore sharedStore] replaceFullText:_lastVoicePreedit forUtterId:dismissUid];
      [self copyFakeFocusResultWithToast:_lastVoicePreedit];
      _lastVoicePreedit = nil;
      preservedToast = YES;
    }
  }
  else if (!keepPreedit)
  {
    [self clearPreeditOnClient:client];
    _lastVoicePreedit = nil;
    [YWMacVoiceWindow sharedWindow].voiceView.previewText = nil;
  }
  [_ipc voiceCancelWithSessionId:_sessionId utterId:dismissUid];
  [self recordDismissedUtterId:dismissUid];
  if (yw_mac_active_global_voice_coord() != nil && dismissUid != 0u &&
      yw_mac_active_global_voice_coord().framelessUtterId == dismissUid)
  {
    [yw_mac_active_global_voice_coord() dismissFramelessUtterId:dismissUid];
  }
  _stoppingUtterId = 0u;
  _isVoiceActive = NO;
  _voiceHandsFree = NO;
  _voiceStopping = NO;
  _voiceKeyDownActive = NO;
  _suppressNextVoiceKeyUp = NO;
  [self resetSingleModHoldState];
  _voiceFakeFocusMode = NO;
  [_voiceFakeFocusAccum setString:@""];
  _voiceFakeFocusLastPreview = nil;
  if (!preservedToast)
  {
    [[YWMacVoiceWindow sharedWindow] hide];
  }
  [[YWMacFloatOrbWindow sharedWindow] setRecording:NO];
}

- (void)resetSingleModHoldState
{
  _voiceSingleModDown = NO;
  _voiceSingleModDirty = NO;
  _voiceSingleModTimerGen++;
}

- (void)markSingleModTaintedWithClient:(nullable id<IMKTextInput>)client
{
  _voiceSingleModDirty = YES;
  _voiceSingleModTimerGen++;
  _voiceLastTapMs = 0u;
  if (_isVoiceActive && !_voiceHandsFree && !_voiceStopping)
  {
    [self cancelActiveVoiceKeepPreedit:NO client:client];
  }
}

- (void)startVoiceRecordingHandsFree:(BOOL)handsFree
                         secureField:(BOOL)secure
                              client:(nullable id<IMKTextInput>)client
{
  if (!_voiceEnabled || secure || _isVoiceActive)
  {
    return;
  }
  NSRect caret = [self caretRectForClient:client];
  if (!yw_mac_ensure_mic_permission(caret))
  {
    return;
  }

  [self clearPreeditForVoiceWakeOnClient:client];
  BOOL midSentenceInsert = NO;
  NSArray<NSString *> *ctxTerms = nil;
  [self probeMicroContextForClient:client outMidSentence:&midSentenceInsert outTerms:&ctxTerms];
  uint64_t uid = 0u;
  int32_t startSt = 0;
  BOOL startOk = [_ipc voiceStartWithSessionId:_sessionId
                                   triggerMode:1u
                                   secureField:secure
                                  contextTerms:ctxTerms
                                    outUtterId:&uid
                                     outStatus:&startSt];
  yw_mac_voice_trace(
      "IMKit voiceStart sid=%llu ok=%d uid=%llu status=%d midInsert=%d ctxTerms=%lu",
      (unsigned long long)_sessionId, (int)startOk, (unsigned long long)uid, (int)startSt,
      midSentenceInsert ? 1 : 0, (unsigned long)ctxTerms.count);
  if (startOk)
  {
    [yw_mac_active_global_voice_coord() preserveUncommittedFramelessTextBeforeReset];
    [yw_mac_active_global_voice_coord() resetFramelessState];
    _dismissedUtterId = 0u;
    _stoppingUtterId = 0u;
    _activeUtterId = uid;
    _isVoiceActive = YES;
    _voiceHandsFree = handsFree;
    _voiceStopping = NO;
    _voiceMidSentenceInsert = midSentenceInsert;
    _lastVoicePreedit = nil;
    _voiceFakeFocusMode = ![self isClientRealEditableForVoice:client];
    _cachedCaretRect = caret;
    _hasCachedCaret = YES;
    _lastVoiceWindowState = YWMacVoiceStateRec;
    if (_voiceFakeFocusAccum == nil)
    {
      _voiceFakeFocusAccum = [[NSMutableString alloc] init];
    }
    [_voiceFakeFocusAccum setString:@""];
    _voiceFakeFocusLastPreview = nil;
    if (_voiceFakeFocusMode)
    {
      yw_mac_voice_trace(
          "IMKit voiceStart sid=%llu fake-focus detected -> live bubble + copy fallback",
          (unsigned long long)_sessionId);
    }
    uint64_t afterStart = yw_mac_ctrl_mono_ms();
    _voiceHkDownMs = afterStart;
    _lastVoiceKeyTriggerMs = afterStart;
    [yw_mac_active_global_voice_coord() noteVoiceHotkeyTriggerAtMs:afterStart];
    [[YWMacFloatOrbWindow sharedWindow] setRecording:YES];
    /* P0-3：VOICE_START 成功瞬间 0ms 立即显露极简音浪药丸，不干等异步广播 */
    YWMacVoiceEvent *recEv = [[YWMacVoiceEvent alloc] init];
    recEv.utterId = uid;
    recEv.state = YWMacVoiceStateRec;
    recEv.audioLevel = 0u;
    [self showVoiceWindowForEvent:recEv client:client];
  }
  else if (startSt != 0)
  {
    [[YWMacVoiceWindow sharedWindow] showTemporaryWarning:yw_mac_voice_warn_message(startSt)
                                                    caret:caret
                                              durationSec:2.5];
  }
}

- (void)handleVoiceHotkeyDown:(BOOL)isDown
                  secureField:(BOOL)secure
                       client:(nullable id<IMKTextInput>)client
{
  if (!_voiceEnabled || secure)
  {
    return;
  }
  uint64_t now = yw_mac_ctrl_mono_ms();
  uint16_t holdMin = (_voiceHotkey.u16HoldMinMs >= YW_MAC_HK_HOLD_MIN_LOW)
                         ? _voiceHotkey.u16HoldMinMs
                         : YW_MAC_HK_HOLD_DEFAULT;

  /* YW-045: 单修饰语音热键走延迟起录状态机（按下不立即弹胶囊，按住满 holdMin 起录，双击切免提） */
  if (_voiceHotkey.u8Kind == YWMacHotkeyKindSingleMod)
  {
    YWMacGlobalVoiceCoordinator *coord = yw_mac_active_global_voice_coord();
    if (coord != nil && (coord.isFramelessActive || coord.isFramelessAwaitingFinal))
    {
      [self resetSingleModHoldState];
      return;
    }
    uint16_t dtapMs = (_voiceHotkey.u16DoubleTapMs >= YW_MAC_HK_DTAP_MIN_LOW)
                          ? _voiceHotkey.u16DoubleTapMs
                          : YW_MAC_HK_DTAP_DEFAULT;
    if (isDown)
    {
      if (_voiceStopping)
      {
        [self cancelActiveVoiceKeepPreedit:YES client:client];
        _voiceSingleModDown = YES;
        _voiceSingleModDirty = NO;
        _voiceSingleModTimerGen++;
        _voiceLastTapMs = 0u;
        _suppressNextVoiceKeyUp = YES;
        return;
      }
      if (_isVoiceActive && _voiceHandsFree)
      {
        [self stopActiveVoiceShowAsr:YES client:client];
        _voiceSingleModDown = YES;
        _voiceSingleModDirty = NO;
        _voiceSingleModTimerGen++;
        _voiceLastTapMs = 0u;
        _suppressNextVoiceKeyUp = YES;
        return;
      }
      if (_isVoiceActive || _voiceSingleModDown)
      {
        return;
      }
      _voiceSingleModDown = YES;
      _voiceSingleModDirty = NO;
      _suppressNextVoiceKeyUp = NO;
      _voiceHkDownMs = now;

      if (_voiceHotkey.u8AllowDoubleTap != 0u && _voiceLastTapMs > 0u && now >= _voiceLastTapMs &&
          (now - _voiceLastTapMs) <= dtapMs)
      {
        _voiceLastTapMs = 0u;
        _suppressNextVoiceKeyUp = YES;
        _voiceSingleModTimerGen++;
        [self startVoiceRecordingHandsFree:YES secureField:secure client:client];
        return;
      }

      _voiceSingleModTimerGen++;
      uint64_t myGen = _voiceSingleModTimerGen;
      __weak YiweiInputController *weakSelf = self;
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)holdMin * (int64_t)NSEC_PER_MSEC),
                     dispatch_get_main_queue(), ^{
                       YiweiInputController *s = weakSelf;
                       if (s != nil && s->_voiceSingleModTimerGen == myGen)
                       {
                         (void)[s pollSingleModHoldIfDue];
                       }
                     });
      return;
    }

    /* 单修饰热键松开 */
    _voiceSingleModTimerGen++;
    BOOL wasDown = _voiceSingleModDown;
    BOOL wasDirty = _voiceSingleModDirty;
    _voiceSingleModDown = NO;
    _voiceSingleModDirty = NO;
    if (_suppressNextVoiceKeyUp)
    {
      _suppressNextVoiceKeyUp = NO;
      _voiceLastTapMs = 0u;
      return;
    }
    if (_voiceStopping)
    {
      return;
    }
    if (wasDirty)
    {
      _voiceLastTapMs = 0u;
      if (_isVoiceActive && !_voiceHandsFree)
      {
        [self cancelActiveVoiceKeepPreedit:NO client:client];
      }
      return;
    }
    if (_isVoiceActive)
    {
      if (_voiceHandsFree)
      {
        return;
      }
      _voiceLastTapMs = 0u;
      [self stopActiveVoiceShowAsr:YES client:client];
      return;
    }
    if (wasDown && _voiceHotkey.u8AllowDoubleTap != 0u)
    {
      uint64_t held = (now >= _voiceHkDownMs) ? (now - _voiceHkDownMs) : 0u;
      if (held < holdMin)
      {
        _voiceLastTapMs = now;
      }
    }
    return;
  }

  if (isDown)
  {
    if (_voiceStopping)
    {
      /* 已在停录/整理中再次按热键：直接保留已说原话落框并关闭药丸（仅 Esc 清空） */
      [self cancelActiveVoiceKeepPreedit:YES client:client];
      _suppressNextVoiceKeyUp = YES;
      return;
    }
    if (_isVoiceActive)
    {
      [self stopActiveVoiceShowAsr:YES client:client];
      _suppressNextVoiceKeyUp = YES;
      return;
    }
    _suppressNextVoiceKeyUp = NO;
    _voiceHkDownMs = now;
    [self startVoiceRecordingHandsFree:NO secureField:secure client:client];
    return;
  }

  /* 松开热键（功能键 F1..F24 与组合键：短按切免提，长按松手停录） */
  if (_suppressNextVoiceKeyUp)
  {
    _suppressNextVoiceKeyUp = NO;
    return;
  }
  if (_voiceStopping || !_isVoiceActive)
  {
    return;
  }
  uint64_t held = (now >= _voiceHkDownMs) ? (now - _voiceHkDownMs) : 0u;
  yw_mac_voice_trace("IMKit hkUp sid=%llu active=%d handsFree=%d heldMs=%llu kind=%u",
                     (unsigned long long)_sessionId, (int)_isVoiceActive, (int)_voiceHandsFree,
                     (unsigned long long)held, (unsigned)_voiceHotkey.u8Kind);

  uint16_t keyHoldMin = (holdMin > 350u) ? holdMin : 350u;
  if (held < keyHoldMin)
  {
    _voiceHandsFree = YES;
    return;
  }
  if (!_voiceHandsFree)
  {
    [self stopActiveVoiceShowAsr:YES client:client];
  }
}

- (void)insertVoiceText:(NSString *)text
       replacementRange:(NSRange)repRange
                 client:(id<IMKTextInput>)textClient
{
  if (text.length == 0 || textClient == nil)
  {
    return;
  }
  NSString *norm = [text stringByReplacingOccurrencesOfString:@"\r\n" withString:@"\n"];
  if ([norm rangeOfString:@"\n"].location == NSNotFound)
  {
    [textClient insertText:norm replacementRange:repRange];
    return;
  }
  YWMacGlobalVoiceCoordinator *coord = yw_mac_active_global_voice_coord();
  if (coord == nil || ![coord canPostSyntheticShiftReturnForVoice])
  {
    [textClient insertText:norm replacementRange:repRange];
    return;
  }
  NSArray<NSString *> *parts = [norm componentsSeparatedByString:@"\n"];
  BOOL syncTestMode = (coord.orbKeyEventHandlerForTesting != nil);
  yw_mac_voice_trace("IMKit voiceInsertMultiline sid=%llu lines=%lu sync=%d",
                     (unsigned long long)_sessionId, (unsigned long)parts.count,
                     syncTestMode ? 1 : 0);
  if (parts[0].length > 0)
  {
    [textClient insertText:parts[0] replacementRange:repRange];
  }
  else if (repRange.location != NSNotFound)
  {
    [textClient insertText:@"" replacementRange:repRange];
  }
  else if (_hasPreedit)
  {
    [textClient setMarkedText:@""
               selectionRange:NSMakeRange(0, 0)
             replacementRange:kYWNotFoundRange];
    _hasPreedit = NO;
  }
  if (syncTestMode)
  {
    for (NSUInteger i = 1u; i < parts.count; i++)
    {
      (void)[coord postSyntheticShiftReturnForVoice];
      if (parts[i].length > 0)
      {
        [textClient insertText:parts[i] replacementRange:kYWNotFoundRange];
      }
    }
    return;
  }
  /* 异步生产态：为 Electron/Chromium 留足事件队列顺序窗口，逐行发 ⇧↵（绝不误发送）再插下一行 */
  id<IMKTextInput> strongClient = textClient;
  int64_t baseDelay = (parts[0].length > 0) ? 15 : 0;
  for (NSUInteger i = 1u; i < parts.count; i++)
  {
    NSString *line = [parts[i] copy];
    int64_t nlAtMs = baseDelay + (int64_t)(i - 1u) * 55;
    int64_t txtAtMs = nlAtMs + 35;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, nlAtMs * (int64_t)NSEC_PER_MSEC),
                   dispatch_get_main_queue(), ^{
                     (void)[coord postSyntheticShiftReturnForVoice];
                   });
    if (line.length > 0)
    {
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, txtAtMs * (int64_t)NSEC_PER_MSEC),
                     dispatch_get_main_queue(), ^{
                       [strongClient insertText:line replacementRange:kYWNotFoundRange];
                     });
    }
  }
}

/* ==================== YWMacUdsClientObserver ==================== */

- (void)handleFakeFocusVoiceEvent:(YWMacVoiceEvent *)event
                    isActivePhase:(BOOL)isActivePhase
                           client:(nullable id<IMKTextInput>)textClient
{
  if (isActivePhase)
  {
    _isVoiceActive = YES;
    _activeUtterId = event.utterId;
    if (event.state == YWMacVoiceStateRec)
    {
      _voiceStopping = NO;
      [[YWMacFloatOrbWindow sharedWindow] setRecording:YES];
    }
    else
    {
      _voiceStopping = YES;
      if (_stoppingUtterId == 0u)
      {
        _stoppingUtterId = event.utterId;
      }
      [[YWMacFloatOrbWindow sharedWindow] setRecording:NO];
    }
    BOOL committedSegment = NO;
    if (event.finalText.length > 0)
    {
      [_voiceFakeFocusAccum appendString:event.finalText];
      [[YWMacVoiceDraftStore sharedStore] appendSegment:event.finalText forUtterId:event.utterId];
      committedSegment = YES;
      yw_mac_voice_trace(
          "IMKit voiceCommit fake-focus seg sid=%llu uid=%llu segLen=%lu accumLen=%lu",
          (unsigned long long)_sessionId, (unsigned long long)event.utterId,
          (unsigned long)event.finalText.length, (unsigned long)_voiceFakeFocusAccum.length);
      [self syncFakeFocusClipboardSilently:_voiceFakeFocusAccum];
    }
    NSString *livePreview = nil;
    if (!committedSegment && _voiceFakeFocusAccum.length > 0 && event.rawText.length > 0)
    {
      livePreview = [_voiceFakeFocusAccum stringByAppendingString:event.rawText];
    }
    else if (!committedSegment && event.rawText.length > 0)
    {
      livePreview = event.rawText;
    }
    else if (_voiceFakeFocusAccum.length > 0)
    {
      livePreview = [_voiceFakeFocusAccum copy];
    }
    if (livePreview.length > 0)
    {
      _voiceFakeFocusLastPreview = [livePreview copy];
    }
    YWMacVoiceEvent *dispEv = [[YWMacVoiceEvent alloc] init];
    dispEv.utterId = event.utterId;
    dispEv.state = event.state;
    dispEv.audioLevel = event.audioLevel;
    dispEv.warnCode = event.warnCode;
    dispEv.rawText = livePreview;
    [self showVoiceWindowForEvent:dispEv client:textClient];
    return;
  }

  if (event.finalText.length > 0)
  {
    [_voiceFakeFocusAccum appendString:event.finalText];
  }
  else if (event.rawText.length > 0 && _voiceFakeFocusAccum.length == 0)
  {
    [_voiceFakeFocusAccum setString:event.rawText];
  }
  NSString *fullCopy = (_voiceFakeFocusAccum.length > 0) ? [_voiceFakeFocusAccum copy]
                                                         : [_voiceFakeFocusLastPreview copy];
  yw_mac_voice_trace("IMKit voiceCommit fake-focus end sid=%llu uid=%llu fullLen=%lu",
                     (unsigned long long)_sessionId, (unsigned long long)event.utterId,
                     (unsigned long)fullCopy.length);
  _voiceFakeFocusMode = NO;
  [_voiceFakeFocusAccum setString:@""];
  _voiceFakeFocusLastPreview = nil;
  _isVoiceActive = NO;
  _voiceStopping = NO;
  _voiceHandsFree = NO;
  _stoppingUtterId = 0u;
  [[YWMacFloatOrbWindow sharedWindow] setRecording:NO];
  if (fullCopy.length > 0)
  {
    [[YWMacVoiceDraftStore sharedStore] replaceFullText:fullCopy forUtterId:event.utterId];
    [self copyFakeFocusResultWithToast:fullCopy];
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
  /* 硬栅栏 0（Utterance ID 单一归属互斥）：
   * 1) 非当前全局活跃焦点控制器（历史残余实例）绝不幽灵抢收语音事件；
   * 2) 属于 Frameless 协调器启动并拥有的 utterId，IMKit 绝不劫持插字或触发 cancelActiveVoice。 */
  if (!_isFocused || yw_mac_active_focused_controller() != self)
  {
    return;
  }
  if (yw_mac_active_global_voice_coord() != nil && event.utterId != 0u &&
      event.utterId == yw_mac_active_global_voice_coord().framelessUtterId)
  {
    return;
  }
  /* 硬栅栏 1：已取消、已按 Enter 发送或触发 commitComposition:
   * 退出的代次绝不复活、绝不再插字或重弹药丸 */
  if ([self isDismissedUtterId:event.utterId])
  {
    return;
  }
  /* 硬栅栏 2：已停录等待整理中的代次，绝不被 33ms 滞后 REC 心跳诈尸覆盖回录音态 */
  if (event.state == YWMacVoiceStateRec && event.utterId != 0u &&
      event.utterId == _stoppingUtterId && event.finalText.length == 0)
  {
    return;
  }
  BOOL isActivePhase = (event.state == YWMacVoiceStateRec || event.state == YWMacVoiceStateAsr);
  if (!isActivePhase)
  {
    _isVoiceActive = NO;
    _voiceHandsFree = NO;
    _voiceStopping = NO;
    _stoppingUtterId = 0u;
    _suppressNextVoiceKeyUp = NO;
    _lastVoicePreedit = nil;
    [[YWMacFloatOrbWindow sharedWindow] setRecording:NO];
  }
  if (!_isFocused)
  {
    return;
  }
  id<IMKTextInput> textClient = [self client] ?: (id<IMKTextInput>)_lastTextClient;

  if (!_isVoiceActive && !_voiceFakeFocusMode && event.state == YWMacVoiceStateRec &&
      ![self isClientRealEditableForVoice:textClient])
  {
    _voiceFakeFocusMode = YES;
    if (_voiceFakeFocusAccum == nil)
    {
      _voiceFakeFocusAccum = [[NSMutableString alloc] init];
    }
    [_voiceFakeFocusAccum setString:@""];
  }

  /* Electron 假聚焦兜底（无真实可编辑光标）：实时在药丸上方气泡展示文字，终态自动写剪贴板 +
   * 「已复制 · ⌘V 粘贴」，绝不静默吞字 */
  if (_voiceFakeFocusMode)
  {
    [self handleFakeFocusVoiceEvent:event isActivePhase:isActivePhase client:textClient];
    return;
  }

  if (event.state == YWMacVoiceStateIdle)
  {
    /* 正常停录若带尾段则干净补落尾段 */
    if (event.finalText.length > 0 && textClient != nil)
    {
      NSString *commitStr =
          yw_mac_apply_mid_sentence_trim(event.finalText, _voiceMidSentenceInsert);
      yw_mac_voice_trace("IMKit voiceCommit idle sid=%llu uid=%llu finalLen=%lu midTrim=%d",
                         (unsigned long long)_sessionId, (unsigned long long)event.utterId,
                         (unsigned long)commitStr.length, _voiceMidSentenceInsert ? 1 : 0);
      if (commitStr.length > 0)
      {
        [self insertVoiceText:commitStr replacementRange:kYWNotFoundRange client:textClient];
        [[YWMacVoiceDraftStore sharedStore] appendSegment:commitStr forUtterId:event.utterId];
        _lastCommittedVoiceLen = commitStr.length;
        _hasCachedCaret = NO;
      }
      _voiceMidSentenceInsert = NO;
      _hasPreedit = NO;
      _lastVoicePreedit = nil;
      [[YWMacCandidateWindow sharedWindow] hide];
    }
    else
    {
      _voiceMidSentenceInsert = NO;
      [self clearPreeditOnClient:textClient];
      _lastVoicePreedit = nil;
    }
    [YWMacVoiceWindow sharedWindow].voiceView.previewText = nil;
    if (event.warnCode != 0)
    {
      [[YWMacVoiceWindow sharedWindow]
          showTemporaryWarning:yw_mac_voice_warn_message(event.warnCode)
                         caret:[self caretRectForClient:textClient]
                   durationSec:2.5];
    }
    else
    {
      [[YWMacVoiceWindow sharedWindow] hide];
    }
    return;
  }

  if (isActivePhase)
  {
    _isVoiceActive = YES;
    _activeUtterId = event.utterId;
    if (event.state == YWMacVoiceStateRec)
    {
      _voiceStopping = NO;
      [[YWMacFloatOrbWindow sharedWindow] setRecording:YES];
    }
    else
    {
      _voiceStopping = YES;
      if (_stoppingUtterId == 0u)
      {
        _stoppingUtterId = event.utterId;
      }
      [[YWMacFloatOrbWindow sharedWindow] setRecording:NO];
    }
    /* 全应用统一两态（#490）：有输入框态绝不往宿主写语音 setMarkedText，
     * 实时预览一律走药丸上方气泡；每段 finalText 一次性干净落框并累加至内存防丢草稿 */
    if (event.finalText.length > 0 && textClient != nil)
    {
      yw_mac_voice_trace("IMKit voiceCommit seg sid=%llu uid=%llu rawLen=%lu finalLen=%lu",
                         (unsigned long long)_sessionId, (unsigned long long)event.utterId,
                         (unsigned long)event.rawText.length,
                         (unsigned long)event.finalText.length);
      [self insertVoiceText:event.finalText replacementRange:kYWNotFoundRange client:textClient];
      [[YWMacVoiceDraftStore sharedStore] appendSegment:event.finalText forUtterId:event.utterId];
      _lastCommittedVoiceLen = event.finalText.length;
      _hasPreedit = NO;
      _lastVoicePreedit = nil;
      _hasCachedCaret = NO;
      [YWMacVoiceWindow sharedWindow].voiceView.previewText = nil;
      [[YWMacCandidateWindow sharedWindow] hide];
      YWMacVoiceEvent *clearedEv = [[YWMacVoiceEvent alloc] init];
      clearedEv.utterId = event.utterId;
      clearedEv.state = event.state;
      clearedEv.audioLevel = event.audioLevel;
      clearedEv.warnCode = event.warnCode;
      [self showVoiceWindowForEvent:clearedEv client:textClient];
      return;
    }
    if (event.rawText.length > 0)
    {
      _lastVoicePreedit = [event.rawText copy];
    }
  }

  [self showVoiceWindowForEvent:event client:textClient];
}

- (void)udsClient:(YWMacUdsClient *)client didChangeConfig:(YWMacSettingsSnapshot *)snapshot
{
  (void)client;
  if (snapshot != nil)
  {
    _voiceEnabled = snapshot.voiceEnabled;
    _voiceLang = snapshot.voiceLang;
    _voiceHotkey = snapshot.voiceHotkey;
  }
  [self refreshPopoverIfFailOpen];
}

@end

@implementation YiweiInputController (YWMacVoicePublic)

- (void)handleGlobalVoiceHotkeyPressed
{
  if (!_voiceEnabled || !_isFocused || [self isSecureInputActive])
  {
    yw_mac_voice_trace("IMKit globalHkPressed ignored enabled=%d focused=%d secure=%d",
                       (int)_voiceEnabled, (int)_isFocused, (int)[self isSecureInputActive]);
    return;
  }
  uint64_t now = yw_mac_ctrl_mono_ms();
  if (_lastVoiceKeyTriggerMs != 0u && now >= _lastVoiceKeyTriggerMs &&
      (now - _lastVoiceKeyTriggerMs) < 300u)
  {
    yw_mac_voice_trace("IMKit globalHkPressed debounced (%llu ms)",
                       (unsigned long long)(now - _lastVoiceKeyTriggerMs));
    return;
  }
  yw_mac_voice_trace("IMKit globalHkPressed sid=%llu active=%d stopping=%d",
                     (unsigned long long)_sessionId, (int)_isVoiceActive, (int)_voiceStopping);
  _lastVoiceKeyTriggerMs = now;
  _voiceKeyDownActive = YES;
  id<IMKTextInput> textClient = [self client] ?: (id<IMKTextInput>)_lastTextClient;
  [self handleVoiceHotkeyDown:YES secureField:NO client:textClient];
}

- (void)handleGlobalVoiceHotkeyReleased
{
  if (!_voiceEnabled || !_isFocused || [self isSecureInputActive])
  {
    return;
  }
  if (!_voiceKeyDownActive && !_suppressNextVoiceKeyUp)
  {
    return;
  }
  yw_mac_voice_trace("IMKit globalHkReleased sid=%llu suppress=%d", (unsigned long long)_sessionId,
                     (int)_suppressNextVoiceKeyUp);
  _voiceKeyDownActive = NO;
  id<IMKTextInput> textClient = [self client] ?: (id<IMKTextInput>)_lastTextClient;
  [self handleVoiceHotkeyDown:NO secureField:NO client:textClient];
}

- (void)handleFloatingVoiceToggle
{
  if (!_voiceEnabled || !_isFocused || [self isSecureInputActive])
  {
    return;
  }
  id<IMKTextInput> textClient = [self client] ?: (id<IMKTextInput>)_lastTextClient;
  if (_voiceStopping)
  {
    /* YW-043: IMKit ASR 转写态点击悬浮球主球 -> 保底落框或剪贴板兜底，再取消收起 */
    [self cancelActiveVoiceKeepPreedit:YES client:textClient];
    return;
  }
  if (_isVoiceActive)
  {
    [self stopActiveVoiceShowAsr:YES client:textClient];
    return;
  }
  [self startVoiceRecordingHandsFree:YES secureField:NO client:textClient];
}

- (BOOL)pollSingleModHoldIfDue
{
  YWMacGlobalVoiceCoordinator *coord = yw_mac_active_global_voice_coord();
  if (coord != nil && (coord.isFramelessActive || coord.isFramelessAwaitingFinal))
  {
    [self resetSingleModHoldState];
    return NO;
  }
  if (!_voiceEnabled || !_isFocused || [self isSecureInputActive] ||
      _voiceHotkey.u8Kind != YWMacHotkeyKindSingleMod || !_voiceSingleModDown ||
      _voiceSingleModDirty || _suppressNextVoiceKeyUp || _isVoiceActive || _voiceStopping)
  {
    return NO;
  }
  uint64_t now = yw_mac_ctrl_mono_ms();
  uint16_t holdMin = (_voiceHotkey.u16HoldMinMs >= YW_MAC_HK_HOLD_MIN_LOW)
                         ? _voiceHotkey.u16HoldMinMs
                         : YW_MAC_HK_HOLD_DEFAULT;
  if (now < _voiceHkDownMs || (now - _voiceHkDownMs) < holdMin)
  {
    return NO;
  }
  _voiceSingleModTimerGen++;
  _voiceLastTapMs = 0u;
  id<IMKTextInput> textClient = [self client] ?: (id<IMKTextInput>)_lastTextClient;
  [self startVoiceRecordingHandsFree:NO secureField:NO client:textClient];
  return _isVoiceActive;
}

- (BOOL)performOrbDeleteChar
{
  if (!_isFocused)
  {
    return NO;
  }
  id<IMKTextInput> textClient = [self client] ?: (id<IMKTextInput>)_lastTextClient;
  if (textClient == nil)
  {
    return NO;
  }
  if (_hasPreedit && !_isVoiceActive)
  {
    YWMacCandPage *page = nil;
    if ([_ipc sendKeyEventWithSessionId:_sessionId
                                keycode:0xFF08u
                                   mods:0u
                                   isUp:NO
                            secureField:NO
                                outPage:&page])
    {
      [self applyCandPage:page toClient:textClient];
      return YES;
    }
  }
  NSRange sel = [textClient selectedRange];
  if (sel.location == NSNotFound)
  {
    return NO;
  }
  if (sel.length > 0u)
  {
    [textClient insertText:@"" replacementRange:sel];
    _lastCommittedVoiceLen =
        (_lastCommittedVoiceLen > sel.length) ? (_lastCommittedVoiceLen - sel.length) : 0u;
    return YES;
  }
  if (sel.location > 0u)
  {
    [textClient insertText:@"" replacementRange:NSMakeRange(sel.location - 1u, 1u)];
    if (_lastCommittedVoiceLen > 0u)
    {
      _lastCommittedVoiceLen--;
    }
    return YES;
  }
  return NO;
}

- (BOOL)performOrbDeleteWord
{
  if (!_isFocused)
  {
    return NO;
  }
  id<IMKTextInput> textClient = [self client] ?: (id<IMKTextInput>)_lastTextClient;
  if (textClient == nil)
  {
    return NO;
  }
  NSRange sel = [textClient selectedRange];
  if (sel.location == NSNotFound)
  {
    return NO;
  }
  if (sel.length > 0u)
  {
    [textClient insertText:@"" replacementRange:sel];
    _lastCommittedVoiceLen =
        (_lastCommittedVoiceLen > sel.length) ? (_lastCommittedVoiceLen - sel.length) : 0u;
    return YES;
  }
  if (sel.location == 0u)
  {
    return NO;
  }
  /* 无 AX 回退：原生 IMKit 下向前回删一小段（默认最多 4 字） */
  NSUInteger delLen = MIN((NSUInteger)4u, sel.location);
  [textClient insertText:@"" replacementRange:NSMakeRange(sel.location - delLen, delLen)];
  _lastCommittedVoiceLen =
      (_lastCommittedVoiceLen > delLen) ? (_lastCommittedVoiceLen - delLen) : 0u;
  return YES;
}

- (BOOL)performOrbSendReturn
{
  if (!_isFocused)
  {
    return NO;
  }
  id<IMKTextInput> textClient = [self client] ?: (id<IMKTextInput>)_lastTextClient;
  if (textClient == nil)
  {
    return NO;
  }
  if (_voiceStopping || (_isVoiceActive && _lastVoicePreedit.length > 0))
  {
    [self cancelActiveVoiceKeepPreedit:YES client:textClient];
  }
  [textClient insertText:@"\n" replacementRange:kYWNotFoundRange];
  _lastCommittedVoiceLen = 0u;
  return YES;
}

@end
