/**
 ******************************************************************************
 * @file    yw_mac_input_controller.m
 * @brief   macOS 14+ IMKit 极薄输入控制器核心实现（生命周期、键码映射、候选窗与 80ms Fail-Open）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#import "yw_mac_input_controller_internal.h"
#import "yw_mac_cand_window.h"
#import "yw_mac_float_orb.h"
#import "yw_mac_popover.h"
#import "yw_mac_voice_draft.h"
#import "yw_mac_voice_inject.h"
#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>

static YWMacUdsClient *g_imeClientOverride = nil;
static YWMacStatusPopover *g_statusPopoverOverride = nil;
static NSNumber *g_secureInputOverride = nil;
static NSNumber *g_micAuthStatusOverride = nil;
static __weak YiweiInputController *g_activeFocusedController = nil;
static __weak YWMacGlobalVoiceCoordinator *g_activeGlobalVoiceCoord = nil;
static uint64_t (^g_monoClockOverride)(void) = nil;
static uint64_t g_nextSessionId = 1u;
static const off_t kYWVoiceTraceMaxBytes = 256 * 1024; /* 超 256KB 自动截断重写 */

BOOL yw_mac_has_ime_client_override(void)
{
  return (g_imeClientOverride != nil);
}

NSNumber *_Nullable yw_mac_secure_input_override(void)
{
  return g_secureInputOverride;
}

NSNumber *_Nullable yw_mac_mic_auth_status_override(void)
{
  return g_micAuthStatusOverride;
}

YiweiInputController *_Nullable yw_mac_active_focused_controller(void)
{
  return g_activeFocusedController;
}

YWMacGlobalVoiceCoordinator *_Nullable yw_mac_active_global_voice_coord(void)
{
  return g_activeGlobalVoiceCoord;
}

void yw_mac_set_active_global_voice_coord(YWMacGlobalVoiceCoordinator *_Nullable coord)
{
  g_activeGlobalVoiceCoord = coord;
}

void yw_mac_voice_trace(const char *fmt, ...)
{
  if (fmt == NULL || g_imeClientOverride != nil)
  {
    return;
  }
  static NSLock *s_logLock = nil;
  static NSString *s_logDir = nil;
  static NSString *s_logPath = nil;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    s_logLock = [[NSLock alloc] init];
    NSString *home = NSHomeDirectory();
    s_logDir = [home stringByAppendingPathComponent:@"Library/Application Support/Yiwei/logs"];
    s_logPath = [s_logDir stringByAppendingPathComponent:@"voice_trace.log"];
  });

  char body[1024];
  va_list ap;
  va_start(ap, fmt);
  (void)vsnprintf(body, sizeof(body), fmt, ap);
  va_end(ap);

  struct timeval tv;
  gettimeofday(&tv, NULL);
  struct tm tmNow;
  localtime_r(&tv.tv_sec, &tmNow);

  [s_logLock lock];
  [[NSFileManager defaultManager] createDirectoryAtPath:s_logDir
                            withIntermediateDirectories:YES
                                             attributes:nil
                                                  error:nil];
  const char *cpath = s_logPath.fileSystemRepresentation;
  struct stat st;
  const char *mode = "a";
  if (stat(cpath, &st) == 0 && st.st_size >= kYWVoiceTraceMaxBytes)
  {
    mode = "w";
  }
  FILE *fp = fopen(cpath, mode);
  if (fp != NULL)
  {
    (void)fprintf(fp, "[%02d:%02d:%02d.%03d] %s\n", tmNow.tm_hour, tmNow.tm_min, tmNow.tm_sec,
                  (int)(tv.tv_usec / 1000), body);
    (void)fclose(fp);
  }
  [s_logLock unlock];
}

NSString *yw_mac_voice_warn_message(int32_t code)
{
  switch (code)
  {
  case YW_ERR_MIC_PERM:
    return @"需要麦克风权限，请在系统设置中允许「一苇」访问麦克风";
  case YW_ERR_MIC_BUSY:
    return @"麦克风正被占用或打开失败，请稍后重试";
  case YW_ERR_VOICE_EMPTY:
    return @"未检测到有效语音，请靠近麦克风重试";
  case YW_ERR_VOICE_NOISE:
    return @"环境噪音过大，未能识别有效语音";
  case YW_ERR_MODEL_MISSING:
    return @"语音模型尚未下载，请先在设置中下载";
  case YW_ERR_MODEL_TAMPERED:
    return @"语音模型校验异常，请重新下载";
  case YW_ERR_SECURE_FIELD:
    return @"密码输入框内不支持语音输入";
  case -100005: /* DM_BUSY */
    return @"语音正在处理中，请稍候";
  default:
    return @"语音输入暂时不可用，请稍后重试";
  }
}

uint64_t yw_mac_ctrl_mono_ms(void)
{
  if (g_monoClockOverride != nil)
  {
    return g_monoClockOverride();
  }
  return yw_mac_mono_ms();
}

NSString *const YWMacVoiceKeyInterruptDefaultsKey = @"YWVoiceKeyInterrupt";

BOOL yw_mac_voice_key_interrupt_enabled(void)
{
  NSUserDefaults *ud = [NSUserDefaults standardUserDefaults];
  if ([ud objectForKey:YWMacVoiceKeyInterruptDefaultsKey] == nil)
  {
    return YES;
  }
  return [ud boolForKey:YWMacVoiceKeyInterruptDefaultsKey];
}

void yw_mac_set_voice_key_interrupt_enabled(BOOL enabled)
{
  [[NSUserDefaults standardUserDefaults] setBool:enabled forKey:YWMacVoiceKeyInterruptDefaultsKey];
}

BOOL yw_mac_is_modifier_vk(uint16_t vk)
{
  switch (vk)
  {
  case kVK_Command:
  case kVK_RightCommand:
  case kVK_Shift:
  case kVK_RightShift:
  case kVK_Option:
  case kVK_RightOption:
  case kVK_Control:
  case kVK_RightControl:
  case kVK_CapsLock:
  case kVK_Function:
    return YES;
  default:
    return NO;
  }
}

void yw_mac_run_on_main(void (^block)(void))
{
  if (block == nil)
  {
    return;
  }
  if ([NSThread isMainThread])
  {
    block();
    return;
  }
  dispatch_async(dispatch_get_main_queue(), block);
}

uint32_t yw_mac_canonical_mods(NSEventModifierFlags flags)
{
  uint32_t mask = 0u;
  if ((flags & NSEventModifierFlagShift) != 0u)
  {
    mask |= YW_MAC_MOD_SHIFT;
  }
  if ((flags & NSEventModifierFlagControl) != 0u)
  {
    mask |= YW_MAC_MOD_CTRL;
  }
  if ((flags & NSEventModifierFlagOption) != 0u)
  {
    mask |= YW_MAC_MOD_ALT;
  }
  if ((flags & NSEventModifierFlagCommand) != 0u)
  {
    mask |= YW_MAC_MOD_META;
  }
  return mask;
}

static uint32_t yw_mac_keycode_from_event(NSEvent *event)
{
  if (event == nil)
  {
    return 0u;
  }
  switch (event.keyCode)
  {
  case kVK_Return:
  case kVK_ANSI_KeypadEnter:
    return 0xFF0Du;
  case kVK_Tab:
    return 0xFF09u;
  case kVK_Space:
    return 0x0020u;
  case kVK_Delete:
    return 0xFF08u;
  case kVK_Escape:
    return 0xFF1Bu;
  case kVK_ForwardDelete:
    return 0xFFFFu;
  case kVK_LeftArrow:
    return 0xFF51u;
  case kVK_RightArrow:
    return 0xFF53u;
  case kVK_DownArrow:
    return 0xFF54u;
  case kVK_UpArrow:
    return 0xFF52u;
  case kVK_PageUp:
    return 0xFF55u;
  case kVK_PageDown:
    return 0xFF56u;
  case kVK_Home:
    return 0xFF50u;
  case kVK_End:
    return 0xFF57u;
  default:
    break;
  }

  NSString *raw = event.charactersIgnoringModifiers;
  if (raw.length == 0)
  {
    return 0u;
  }
  unichar ch = [raw characterAtIndex:0];
  if (ch < 0x20u || ch > 0x7Eu)
  {
    return 0u;
  }
  /* 与 main.swift 1:1 对齐：数字/标点按住 Shift 时取实际字符（如 ? ! : "） */
  BOOL isLetter = ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z'));
  NSEventModifierFlags flags = event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
  BOOL onlyShift = ((flags & NSEventModifierFlagShift) != 0u) &&
                   ((flags & (NSEventModifierFlagControl | NSEventModifierFlagOption |
                              NSEventModifierFlagCommand)) == 0u);
  if (!isLetter && onlyShift && event.characters.length > 0)
  {
    unichar shifted = [event.characters characterAtIndex:0];
    if (shifted >= 0x20u && shifted <= 0x7Eu)
    {
      return (uint32_t)shifted;
    }
  }
  return (uint32_t)ch;
}

static uint16_t yw_mac_fkey_from_vk(uint16_t kc)
{
  switch (kc)
  {
  case kVK_F1:
    return YW_MAC_KEY_F1;
  case kVK_F2:
    return YW_MAC_KEY_F2;
  case kVK_F3:
    return YW_MAC_KEY_F3;
  case kVK_F4:
    return YW_MAC_KEY_F4;
  case kVK_F5:
    return YW_MAC_KEY_F5;
  case kVK_F6:
    return YW_MAC_KEY_F6;
  case kVK_F7:
    return YW_MAC_KEY_F7;
  case kVK_F8:
    return YW_MAC_KEY_F8;
  case kVK_F9:
    return YW_MAC_KEY_F9;
  case kVK_F10:
    return YW_MAC_KEY_F10;
  case kVK_F11:
    return YW_MAC_KEY_F11;
  case kVK_F12:
    return YW_MAC_KEY_F12;
  case kVK_F13:
    return YW_MAC_KEY_F13;
  case kVK_F14:
    return YW_MAC_KEY_F14;
  case kVK_F15:
    return YW_MAC_KEY_F15;
  case kVK_F16:
    return YW_MAC_KEY_F16;
  case kVK_F17:
    return YW_MAC_KEY_F17;
  case kVK_F18:
    return YW_MAC_KEY_F18;
  case kVK_F19:
    return YW_MAC_KEY_F19;
  case kVK_F20:
    return YW_MAC_KEY_F20;
  default:
    return 0u;
  }
}

static uint16_t yw_mac_voice_keycode_from_event(NSEvent *event)
{
  if (event == nil)
  {
    return 0u;
  }
  uint16_t fk = yw_mac_fkey_from_vk(event.keyCode);
  if (fk != 0u)
  {
    return fk;
  }
  if (event.keyCode == kVK_Space)
  {
    return YW_MAC_KEY_SPACE;
  }
  NSString *raw = event.charactersIgnoringModifiers;
  if (raw.length > 0)
  {
    unichar ch = [raw characterAtIndex:0];
    if (ch >= 0x20u && ch <= 0x7Eu)
    {
      return (uint16_t)ch;
    }
  }
  return 0u;
}

static BOOL yw_mac_key_eq_ci(uint16_t a, uint16_t b)
{
  if (a == b)
  {
    return YES;
  }
  if (a >= 'a' && a <= 'z')
  {
    a = (uint16_t)(a - 'a' + 'A');
  }
  if (b >= 'a' && b <= 'z')
  {
    b = (uint16_t)(b - 'a' + 'A');
  }
  return (a == b) ? YES : NO;
}

BOOL yw_event_matches_key_voice_hotkey(NSEvent *event, yw_mac_hotkey_st hk, BOOL isKeyUp)
{
  if (event == nil)
  {
    return NO;
  }
  NSEventModifierFlags flags = event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
  uint32_t mods = yw_mac_canonical_mods(flags);
  uint16_t kc = yw_mac_voice_keycode_from_event(event);
  if (kc == 0u)
  {
    return NO;
  }
  if (hk.u8Kind == YWMacHotkeyKindFKey)
  {
    if (kc != hk.u16Keycode)
    {
      return NO;
    }
    return isKeyUp ? YES : (mods == 0u);
  }
  if (hk.u8Kind == YWMacHotkeyKindCombo)
  {
    if (!yw_mac_key_eq_ci(kc, hk.u16Keycode))
    {
      return NO;
    }
    return isKeyUp ? YES : (mods == hk.u32ModMask);
  }
  return NO;
}

BOOL yw_mac_single_mod_match(uint16_t vk, NSEventModifierFlags flags, yw_mac_hotkey_st hk,
                             BOOL *_Nullable outDown, BOOL *_Nullable outOtherModsHeld)
{
  if (hk.u8Kind != YWMacHotkeyKindSingleMod)
  {
    return NO;
  }
  NSEventModifierFlags fl = flags & NSEventModifierFlagDeviceIndependentFlagsMask;
  NSEventModifierFlags nonFnMods = (NSEventModifierFlagShift | NSEventModifierFlagControl |
                                    NSEventModifierFlagOption | NSEventModifierFlagCommand);
  BOOL matched = NO;
  BOOL isDown = NO;
  BOOL otherMods = NO;

  if (hk.u16Keycode == YW_MAC_KEY_RALT && vk == kVK_RightOption)
  {
    matched = YES;
    isDown = ((fl & NSEventModifierFlagOption) != 0u);
    otherMods = ((fl & (nonFnMods & ~NSEventModifierFlagOption)) != 0u);
  }
  else if (hk.u16Keycode == YW_MAC_KEY_LALT && vk == kVK_Option)
  {
    matched = YES;
    isDown = ((fl & NSEventModifierFlagOption) != 0u);
    otherMods = ((fl & (nonFnMods & ~NSEventModifierFlagOption)) != 0u);
  }
  else if (hk.u16Keycode == YW_MAC_KEY_RCTRL && vk == kVK_RightControl)
  {
    matched = YES;
    isDown = ((fl & NSEventModifierFlagControl) != 0u);
    otherMods = ((fl & (nonFnMods & ~NSEventModifierFlagControl)) != 0u);
  }
  else if (hk.u16Keycode == YW_MAC_KEY_LCTRL && vk == kVK_Control)
  {
    matched = YES;
    isDown = ((fl & NSEventModifierFlagControl) != 0u);
    otherMods = ((fl & (nonFnMods & ~NSEventModifierFlagControl)) != 0u);
  }
  else if (hk.u16Keycode == YW_MAC_KEY_RMETA && vk == kVK_RightCommand)
  {
    matched = YES;
    isDown = ((fl & NSEventModifierFlagCommand) != 0u);
    otherMods = ((fl & (nonFnMods & ~NSEventModifierFlagCommand)) != 0u);
  }
  else if (hk.u16Keycode == YW_MAC_KEY_LMETA && vk == kVK_Command)
  {
    matched = YES;
    isDown = ((fl & NSEventModifierFlagCommand) != 0u);
    otherMods = ((fl & (nonFnMods & ~NSEventModifierFlagCommand)) != 0u);
  }
  else if (hk.u16Keycode == YW_MAC_KEY_FN && vk == kVK_Function)
  {
    matched = YES;
    isDown = ((fl & NSEventModifierFlagFunction) != 0u);
    otherMods = ((fl & nonFnMods) != 0u);
  }
  if (matched)
  {
    if (outDown != NULL)
    {
      *outDown = isDown;
    }
    if (outOtherModsHeld != NULL)
    {
      *outOtherModsHeld = otherMods;
    }
  }
  return matched;
}

@implementation YiweiInputController

+ (YWMacUdsClient *)sharedImeClient
{
  if (g_imeClientOverride != nil)
  {
    return g_imeClientOverride;
  }
  static YWMacUdsClient *s_imeClient = nil;
  static dispatch_once_t s_once;
  dispatch_once(&s_once, ^{
    s_imeClient = [[YWMacUdsClient alloc] initWithEndpoint:yw_mac_default_ipc_endpoint()
                                                      role:YW_CLIENT_ROLE_IME_SHELL];
    s_imeClient.autoLaunchDaemon = YES;
    [s_imeClient startAsyncNotifyMonitor];
  });
  return s_imeClient;
}

+ (void)setSharedImeClientForTesting:(nullable YWMacUdsClient *)client
{
  g_imeClientOverride = client;
}

+ (YWMacStatusPopover *)sharedStatusPopover
{
  if (g_statusPopoverOverride != nil)
  {
    return g_statusPopoverOverride;
  }
  return [YWMacStatusPopover sharedPopover];
}

+ (void)setSharedStatusPopoverForTesting:(nullable YWMacStatusPopover *)popover
{
  g_statusPopoverOverride = popover;
}

+ (void)setSecureInputOverrideForTesting:(nullable NSNumber *)overrideValue
{
  g_secureInputOverride = overrideValue;
}

+ (void)setMicAuthStatusOverrideForTesting:(nullable NSNumber *)overrideStatus
{
  g_micAuthStatusOverride = overrideStatus;
}

+ (void)setMonoClockOverrideForTesting:(nullable uint64_t (^)(void))clockBlock
{
  g_monoClockOverride = [clockBlock copy];
}

- (BOOL)isVoiceHandsFree
{
  return _voiceHandsFree;
}

- (BOOL)isVoiceStopping
{
  return _voiceStopping;
}

- (NSUInteger)lastCommittedVoiceLen
{
  return _lastCommittedVoiceLen;
}

- (void)recordDismissedUtterId:(uint64_t)uid
{
  if (uid == 0u)
  {
    return;
  }
  _dismissedUtterId = uid;
  _dismissedUtterRing[_dismissedRingIdx % 4u] = uid;
  _dismissedRingIdx++;
}

- (void)clearDismissedUtterId:(uint64_t)uid
{
  if (uid == 0u)
  {
    return;
  }
  if (_dismissedUtterId == uid)
  {
    _dismissedUtterId = 0u;
  }
  for (NSUInteger i = 0u; i < 4u; i++)
  {
    if (_dismissedUtterRing[i] == uid)
    {
      _dismissedUtterRing[i] = 0u;
    }
  }
}

- (BOOL)isDismissedUtterId:(uint64_t)uid
{
  if (uid == 0u)
  {
    return NO;
  }
  if (uid == _dismissedUtterId)
  {
    return YES;
  }
  for (NSUInteger i = 0u; i < 4u; i++)
  {
    if (_dismissedUtterRing[i] == uid)
    {
      return YES;
    }
  }
  return NO;
}

- (instancetype)initWithServer:(IMKServer *)server delegate:(id)delegate client:(id)inputClient
{
  self = [super initWithServer:server delegate:delegate client:inputClient];
  if (self != nil)
  {
    _sessionId = g_nextSessionId++;
    _ipc = [YiweiInputController sharedImeClient];
    _voiceEnabled = YES;
    _voiceHotkey = yw_mac_hotkey_default();
    [_ipc addObserver:self];
  }
  return self;
}

- (void)dealloc
{
  [_ipc removeObserver:self];
}

- (NSUInteger)recognizedEvents:(id)sender
{
  (void)sender;
  return (NSUInteger)(NSEventMaskKeyDown | NSEventMaskKeyUp | NSEventMaskFlagsChanged);
}

- (BOOL)isSecureInputActive
{
  if (g_secureInputOverride != nil)
  {
    return g_secureInputOverride.boolValue;
  }
  return IsSecureEventInputEnabled() ? YES : NO;
}

- (NSRect)caretRectForClient:(id<IMKTextInput>)client
{
  NSRect rect = NSZeroRect;
  if (client != nil &&
      [(id)client respondsToSelector:@selector(attributesForCharacterIndex:lineHeightRectangle:)])
  {
    [client attributesForCharacterIndex:0 lineHeightRectangle:&rect];
  }
  if (NSEqualPoints(rect.origin, NSZeroPoint) && rect.size.height == 0.0)
  {
    NSPoint m = [NSEvent mouseLocation];
    rect = NSMakeRect(m.x, m.y - 20.0, 0.0, 20.0);
  }
  return rect;
}

- (NSRect)cachedCaretRectForClient:(nullable id<IMKTextInput>)client forceRefresh:(BOOL)forceRefresh
{
  if (!forceRefresh && _hasCachedCaret)
  {
    return _cachedCaretRect;
  }
  NSRect rect = [self caretRectForClient:client];
  _cachedCaretRect = rect;
  _hasCachedCaret = YES;
  return rect;
}

- (void)refreshPopoverIfFailOpen
{
  YWMacStatusPopover *popover = [YiweiInputController sharedStatusPopover];
  if (popover != nil && popover.client != nil && popover.client.isFailOpen)
  {
    dispatch_async(dispatch_get_main_queue(), ^{
      YWMacStatusPopover *cur = [YiweiInputController sharedStatusPopover];
      if (cur != nil && cur.client != nil && cur.client.isFailOpen)
      {
        [cur refreshFromDaemon];
      }
    });
  }
}

- (void)ensureSyncedSnapshot
{
  if (_didSyncOnce && !_ipc.isFailOpen)
  {
    return;
  }
  YWMacSettingsSnapshot *snap = nil;
  if ([_ipc syncSnapshotWithSessionId:_sessionId
                            timeoutMs:YW_SHELL_IPC_TIMEOUT_MS
                          outSnapshot:&snap] &&
      snap != nil)
  {
    _didSyncOnce = YES;
    _voiceEnabled = snap.voiceEnabled;
    _voiceLang = snap.voiceLang;
    _voiceHotkey = snap.voiceHotkey;
    [self refreshPopoverIfFailOpen];
  }
}

- (NSRect)cachedCaretRectForClient:(id<IMKTextInput>)client
{
  if (_hasCachedCaret)
  {
    return _cachedCaretRect;
  }
  NSRect rect = [self caretRectForClient:client];
  _cachedCaretRect = rect;
  _hasCachedCaret = YES;
  return rect;
}

- (void)clearPreeditOnClient:(id<IMKTextInput>)client
{
  if (_hasPreedit && client != nil)
  {
    [client setMarkedText:@"" selectionRange:NSMakeRange(0, 0) replacementRange:kYWNotFoundRange];
    _hasPreedit = NO;
  }
  _lastImePreedit = nil;
  _hasCachedCaret = NO;
  [[YWMacCandidateWindow sharedWindow] hide];
}

- (void)applyCandPage:(YWMacCandPage *)page toClient:(id<IMKTextInput>)client
{
  if (page == nil || client == nil)
  {
    return;
  }
  if (page.commitText.length > 0)
  {
    [client insertText:page.commitText replacementRange:kYWNotFoundRange];
    _hasCachedCaret = NO;
  }
  if (page.preedit.length > 0)
  {
    NSAttributedString *attr = [[NSAttributedString alloc]
        initWithString:page.preedit
            attributes:@{NSUnderlineStyleAttributeName : @(NSUnderlineStyleSingle)}];
    [client setMarkedText:attr
           selectionRange:NSMakeRange(page.preedit.length, 0)
         replacementRange:kYWNotFoundRange];
    _hasPreedit = YES;
    _lastImePreedit = [page.preedit copy];
  }
  else if (_hasPreedit)
  {
    [client setMarkedText:@"" selectionRange:NSMakeRange(0, 0) replacementRange:kYWNotFoundRange];
    _hasPreedit = NO;
    _lastImePreedit = nil;
    _hasCachedCaret = NO;
  }

  _currentPageGen = page.pageGen;
  if (page.clearCand || page.candidates.count == 0)
  {
    if (!_hasPreedit)
    {
      _hasCachedCaret = NO;
      [[YWMacCandidateWindow sharedWindow] hide];
    }
    return;
  }

  __weak YiweiInputController *weakSelf = self;
  [[YWMacCandidateWindow sharedWindow]
      showCandidates:page.candidates
         highlighted:page.focusIdx
               caret:[self cachedCaretRectForClient:client]
            onSelect:^(NSUInteger index) {
              YiweiInputController *strongSelf = weakSelf;
              id<IMKTextInput> curClient = [strongSelf client];
              if (strongSelf == nil || curClient == nil)
              {
                return;
              }
              YWMacCandPage *selPage = nil;
              if ([strongSelf->_ipc selectCandidateWithSessionId:strongSelf->_sessionId
                                                           index:(uint8_t)index
                                                         pageGen:strongSelf->_currentPageGen
                                                         outPage:&selPage])
              {
                [strongSelf applyCandPage:selPage toClient:curClient];
              }
            }];
}

- (void)handoffLiveRecordingOnSwitch
{
  if (!_isVoiceActive || _voiceStopping)
  {
    return;
  }
  uint64_t handoffUid = _activeUtterId;
  NSString *accumCopy = [_voiceFakeFocusAccum copy];
  NSString *previewCopy = (_voiceFakeFocusLastPreview.length > 0)
                              ? [_voiceFakeFocusLastPreview copy]
                              : [_lastVoicePreedit copy];
  if (_voiceFakeFocusMode)
  {
    NSString *snap = (previewCopy.length > accumCopy.length) ? previewCopy : accumCopy;
    if (snap.length > 0)
    {
      [self syncFakeFocusClipboardSilently:snap];
    }
  }
  yw_mac_voice_trace(
      "IMKit handoffLiveRecording sid=%llu uid=%llu fakeFocus=%d accumLen=%lu previewLen=%lu",
      (unsigned long long)_sessionId, (unsigned long long)handoffUid, (int)_voiceFakeFocusMode,
      (unsigned long)accumCopy.length, (unsigned long)previewCopy.length);
  if (handoffUid != 0u && g_activeGlobalVoiceCoord != nil)
  {
    [g_activeGlobalVoiceCoord adoptLiveRecordingUtterId:handoffUid
                                              accumText:accumCopy
                                            previewText:previewCopy];
  }
  [self recordDismissedUtterId:handoffUid];
  _activeUtterId = 0u;
  _stoppingUtterId = 0u;
  _isVoiceActive = NO;
  _voiceHandsFree = NO;
  _voiceFakeFocusMode = NO;
  [_voiceFakeFocusAccum setString:@""];
  _voiceFakeFocusLastPreview = nil;
  _lastVoicePreedit = nil;
}

- (void)markUnfocusedBySwitch
{
  [self resetSingleModHoldState];
  [self handoffLiveRecordingOnSwitch];
  _isFocused = NO;
  _shiftArmed = NO;
  _hasCachedCaret = NO;
}

- (void)activateServer:(id)sender
{
  id<IMKTextInput> actClient =
      (sender != nil && [sender respondsToSelector:@selector(insertText:replacementRange:)])
          ? sender
          : [self client];
  if (actClient != nil)
  {
    _lastTextClient = actClient;
  }
  YiweiInputController *prev = g_activeFocusedController;
  if (prev != nil && prev != self)
  {
    [prev markUnfocusedBySwitch];
  }
  g_activeFocusedController = self;
  if (g_activeGlobalVoiceCoord != nil && !g_activeGlobalVoiceCoord.isFramelessActive &&
      g_activeGlobalVoiceCoord.framelessUtterId == 0u)
  {
    [g_activeGlobalVoiceCoord preserveUncommittedFramelessTextBeforeReset];
    [g_activeGlobalVoiceCoord resetFramelessState];
  }
  {
    NSString *bundleId = @"-";
    if (actClient != nil && [(id)actClient respondsToSelector:@selector(bundleIdentifier)])
    {
      NSString *bid = [actClient bundleIdentifier];
      if (bid.length > 0)
      {
        bundleId = bid;
      }
    }
    NSRange diagSel = kYWNotFoundRange;
    if (actClient != nil && [(id)actClient respondsToSelector:@selector(selectedRange)])
    {
      diagSel = [actClient selectedRange];
    }
    NSRect diagRect = NSZeroRect;
    if (actClient != nil &&
        [(id)actClient
            respondsToSelector:@selector(attributesForCharacterIndex:lineHeightRectangle:)])
    {
      [actClient attributesForCharacterIndex:0 lineHeightRectangle:&diagRect];
    }
    BOOL diagEmptyCaret = (NSEqualPoints(diagRect.origin, NSZeroPoint) && NSIsEmptyRect(diagRect));
    BOOL diagAxTrusted = (g_imeClientOverride == nil) ? AXIsProcessTrusted() : NO;
    /* 严禁在 activateServer: 内同步发 AX IPC（宿主 App 主线程正阻塞等我们返回，会导致 4.5s
     * 重入死锁） */
    yw_mac_voice_trace("IMKit activateServer sid=%llu bundle=%s axTrusted=%d emptyCaret=%d "
                       "selLoc=%ld framelessUid=%llu",
                       (unsigned long long)_sessionId, bundleId.UTF8String, (int)diagAxTrusted,
                       (int)diagEmptyCaret,
                       (diagSel.location == NSNotFound) ? -1L : (long)diagSel.location,
                       (unsigned long long)(g_activeGlobalVoiceCoord != nil
                                                ? g_activeGlobalVoiceCoord.framelessUtterId
                                                : 0u));
  }
  _isFocused = YES;
  _lastFlags = 0;
  _shiftArmed = NO;
  _voiceStopping = NO;
  _voiceKeyDownActive = NO;
  _suppressNextVoiceKeyUp = NO;
  [self resetSingleModHoldState];
  _lastCommittedVoiceLen = 0u;
  _voiceFakeFocusMode = NO;
  [_voiceFakeFocusAccum setString:@""];
  _voiceFakeFocusLastPreview = nil;
  _hasCachedCaret = NO;
  _lastImePreedit = nil;
  _lastVoiceWindowState = YWMacVoiceStateIdle;
  [self ensureSyncedSnapshot];
  BOOL secure = [self isSecureInputActive];
  [_ipc sendFocusChangedWithSessionId:_sessionId gain:YES secureField:secure outLang:NULL];

  /* 跨窗体无缝续录：真机运行环境（g_imeClientOverride == nil）绝不在 activateServer: 内同步调 AX，
   * 必须先让 activateServer: 在 <1ms 返回、释放宿主 App 主线程，20ms 后再执行 AX 核验与活录接管；
   * 单测环境保持同步执行以不破坏既有同步单测。 */
  if (!secure && g_activeGlobalVoiceCoord != nil && g_activeGlobalVoiceCoord.isFramelessActive &&
      g_activeGlobalVoiceCoord.framelessUtterId != 0u)
  {
    if (g_imeClientOverride != nil)
    {
      [self attemptReclaimFramelessVoiceForClient:actClient];
    }
    else
    {
      __weak YiweiInputController *weakSelf = self;
      __weak id<IMKTextInput> weakClient = actClient;
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 20 * (int64_t)NSEC_PER_MSEC),
                     dispatch_get_main_queue(), ^{
                       YiweiInputController *s = weakSelf;
                       if (s == nil || !s->_isFocused || g_activeFocusedController != s)
                       {
                         return;
                       }
                       id<IMKTextInput> c =
                           weakClient ?: ([s client] ?: (id<IMKTextInput>)s->_lastTextClient);
                       [s attemptReclaimFramelessVoiceForClient:c];
                     });
    }
  }
}

- (void)attemptReclaimFramelessVoiceForClient:(nullable id<IMKTextInput>)actClient
{
  if (!_isFocused || g_activeFocusedController != self || [self isSecureInputActive] ||
      g_activeGlobalVoiceCoord == nil || !g_activeGlobalVoiceCoord.isFramelessActive ||
      g_activeGlobalVoiceCoord.framelessUtterId == 0u)
  {
    return;
  }
  YWMacAxFocusState axDiag = YWMacAxFocusNone;
  if (![self isClientRealEditableForVoice:actClient outAxState:&axDiag])
  {
    yw_mac_voice_trace("IMKit activateServer skipped reclaim (non-editable/fake-focus) sid=%llu "
                       "uid=%llu axState=%ld",
                       (unsigned long long)_sessionId,
                       (unsigned long long)g_activeGlobalVoiceCoord.framelessUtterId, (long)axDiag);
    return;
  }
  uint64_t claimedUid = 0u;
  NSString *carriedAccum = nil;
  NSString *carriedPreview = nil;
  if ([g_activeGlobalVoiceCoord claimLiveRecordingUtterId:&claimedUid
                                             outAccumText:&carriedAccum
                                           outPreviewText:&carriedPreview])
  {
    [self clearDismissedUtterId:claimedUid];
    _activeUtterId = claimedUid;
    _isVoiceActive = YES;
    _voiceHandsFree = YES;
    _voiceStopping = NO;
    _stoppingUtterId = 0u;
    _voiceFakeFocusMode = NO;
    [self probeMicroContextForClient:actClient
                      outMidSentence:&_voiceMidSentenceInsert
                            outTerms:NULL];
    if (carriedAccum.length > 0 && actClient != nil)
    {
      [self insertVoiceText:carriedAccum replacementRange:kYWNotFoundRange client:actClient];
      [[YWMacVoiceDraftStore sharedStore] appendSegment:carriedAccum forUtterId:claimedUid];
      _lastCommittedVoiceLen = carriedAccum.length;
      _hasCachedCaret = NO;
    }
    NSString *remPreview = nil;
    if (carriedPreview.length > 0)
    {
      if (carriedAccum.length > 0 && [carriedPreview hasPrefix:carriedAccum])
      {
        NSString *tail = [carriedPreview substringFromIndex:carriedAccum.length];
        if (tail.length > 0)
        {
          remPreview = tail;
        }
      }
      else if (carriedAccum.length == 0)
      {
        remPreview = carriedPreview;
      }
    }
    if (remPreview.length > 0)
    {
      /* 全应用统一气泡实时预览，绝不向宿主框写入语音 setMarkedText: */
      _lastVoicePreedit = [remPreview copy];
    }
    yw_mac_voice_trace("IMKit activateServer reclaimed live uid=%llu sid=%llu accumLen=%lu "
                       "previewLen=%lu midInsert=%d",
                       (unsigned long long)claimedUid, (unsigned long long)_sessionId,
                       (unsigned long)carriedAccum.length, (unsigned long)remPreview.length,
                       _voiceMidSentenceInsert ? 1 : 0);
    YWMacVoiceEvent *keepEv = [[YWMacVoiceEvent alloc] init];
    keepEv.utterId = claimedUid;
    keepEv.state = YWMacVoiceStateRec;
    keepEv.audioLevel = [YWMacVoiceWindow sharedWindow].voiceView.audioLevel;
    keepEv.rawText = remPreview;
    [self showVoiceWindowForEvent:keepEv client:actClient];
  }
}

- (void)deactivateServer:(id)sender
{
  id<IMKTextInput> client =
      (sender != nil && [sender respondsToSelector:@selector(insertText:replacementRange:)])
          ? sender
          : [self client];
  BOOL isStillActive = (g_activeFocusedController == nil || g_activeFocusedController == self);
  _isFocused = NO;
  _shiftArmed = NO;
  _hasCachedCaret = NO;
  if (_isVoiceActive || _voiceStopping)
  {
    yw_mac_voice_trace(
        "IMKit deactivateServer sid=%llu active=%d stopping=%d fakeFocus=%d uid=%llu",
        (unsigned long long)_sessionId, (int)_isVoiceActive, (int)_voiceStopping,
        (int)_voiceFakeFocusMode, (unsigned long long)_activeUtterId);
  }
  BOOL keepVoiceAlive = NO;
  BOOL preservedToast = NO;
  if (_isVoiceActive && !_voiceStopping)
  {
    /* 第一性原理：正在录音时切窗体绝不停录、绝不取消、绝不隐藏底部胶囊与悬浮球录音态，移交全局协调器继续托管
     */
    [self handoffLiveRecordingOnSwitch];
    keepVoiceAlive = (g_activeGlobalVoiceCoord != nil);
  }
  else if (_voiceStopping)
  {
    uint64_t stopUid = (_stoppingUtterId != 0u) ? _stoppingUtterId : _activeUtterId;
    if (_voiceFakeFocusMode)
    {
      NSString *accumCopy = [_voiceFakeFocusAccum copy];
      NSString *previewCopy = [_voiceFakeFocusLastPreview copy];
      NSString *immediateText = (previewCopy.length > accumCopy.length) ? previewCopy : accumCopy;
      if (immediateText.length > 0)
      {
        [self copyFakeFocusResultWithToast:immediateText];
        preservedToast = YES;
      }
      if (stopUid != 0u && g_activeGlobalVoiceCoord != nil)
      {
        [g_activeGlobalVoiceCoord adoptPendingFakeFocusUtterId:stopUid
                                                     accumText:accumCopy
                                                   previewText:previewCopy];
      }
    }
    else if (_lastVoicePreedit.length > 0)
    {
      [[YWMacVoiceDraftStore sharedStore] appendSegment:_lastVoicePreedit forUtterId:stopUid];
      [self copyFakeFocusResultWithToast:_lastVoicePreedit];
      preservedToast = YES;
    }
    [self recordDismissedUtterId:stopUid];
    _stoppingUtterId = 0u;
    _isVoiceActive = NO;
    _voiceHandsFree = NO;
    [[YWMacFloatOrbWindow sharedWindow] setRecording:NO];
  }
  _voiceStopping = NO;
  _voiceKeyDownActive = NO;
  _suppressNextVoiceKeyUp = NO;
  [self resetSingleModHoldState];
  _lastCommittedVoiceLen = 0u;
  _voiceFakeFocusMode = NO;
  [_voiceFakeFocusAccum setString:@""];
  _voiceFakeFocusLastPreview = nil;
  if (isStillActive)
  {
    g_activeFocusedController = nil;
    [self clearPreeditOnClient:client];
    if (!keepVoiceAlive && !preservedToast)
    {
      [[YWMacVoiceWindow sharedWindow] hide];
    }
    BOOL secure = [self isSecureInputActive];
    [_ipc sendFocusChangedWithSessionId:_sessionId gain:NO secureField:secure outLang:NULL];
  }
  else if (_hasPreedit && client != nil)
  {
    /* 已有新控制器抢先 activateServer：仅清自身残余 markedText，严禁关新控制器浮窗或发 gain=NO */
    [client setMarkedText:@"" selectionRange:NSMakeRange(0, 0) replacementRange:kYWNotFoundRange];
    _hasPreedit = NO;
  }
  _lastImePreedit = nil;
  _lastVoicePreedit = nil;
}

- (void)commitComposition:(id)sender
{
  id<IMKTextInput> client =
      (sender != nil && [sender respondsToSelector:@selector(insertText:replacementRange:)])
          ? sender
          : ([self client] ?: (id<IMKTextInput>)_lastTextClient);
  /* YW-014 P0 第一性原理：正在活跃录音中（_isVoiceActive && !_voiceStopping），
   * 用户点空白/切窗体时 macOS IMKit 会先发 commitComposition: 再发 deactivateServer:。
   * 绝不可在此抢杀活跃录音、绝不调 voiceCancel、绝不隐藏底部胶囊；仅清掉下划线并保留
   * _lastVoicePreedit 供随后无缝移交！ */
  if (_isVoiceActive && !_voiceStopping)
  {
    yw_mac_voice_trace(
        "IMKit commitComposition during live rec sid=%llu uid=%llu preeditLen=%lu -> kept alive",
        (unsigned long long)_sessionId, (unsigned long long)_activeUtterId,
        (unsigned long)_lastVoicePreedit.length);
    return;
  }
  /* P0 防迟到润色重复吐字：仅在已停录等待整理（_voiceStopping）时，宿主 App（如按 Enter 发送）
   * 触发 commitComposition: 才将尚未落框的气泡尾段干净落框、写栅栏、取消后台整理并收起药丸 */
  if (_voiceStopping)
  {
    uint64_t dismissUid = (_stoppingUtterId != 0u) ? _stoppingUtterId : _activeUtterId;
    BOOL preservedToast = NO;
    if (_voiceFakeFocusMode)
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
    else if (_lastVoicePreedit.length > 0 && client != nil)
    {
      [self insertVoiceText:_lastVoicePreedit replacementRange:kYWNotFoundRange client:client];
      [[YWMacVoiceDraftStore sharedStore] appendSegment:_lastVoicePreedit forUtterId:dismissUid];
      _lastCommittedVoiceLen = _lastVoicePreedit.length;
      _hasCachedCaret = NO;
    }
    if (dismissUid != 0u)
    {
      [self recordDismissedUtterId:dismissUid];
      [_ipc voiceCancelWithSessionId:_sessionId utterId:dismissUid];
    }
    _isVoiceActive = NO;
    _voiceHandsFree = NO;
    _voiceStopping = NO;
    _stoppingUtterId = 0u;
    _voiceKeyDownActive = NO;
    _suppressNextVoiceKeyUp = NO;
    _hasPreedit = NO;
    _lastVoicePreedit = nil;
    _voiceFakeFocusMode = NO;
    [_voiceFakeFocusAccum setString:@""];
    _voiceFakeFocusLastPreview = nil;
    if (!preservedToast)
    {
      [[YWMacVoiceWindow sharedWindow] hide];
    }
    [[YWMacFloatOrbWindow sharedWindow] setRecording:NO];
    return;
  }
  if (!_hasPreedit)
  {
    return;
  }
  YWMacCandPage *page = nil;
  if ([_ipc sendKeyEventWithSessionId:_sessionId
                              keycode:0xFF0Du
                                 mods:0u
                                 isUp:NO
                          secureField:NO
                              outPage:&page])
  {
    [self applyCandPage:page toClient:client];
  }
  else
  {
    [self clearPreeditOnClient:client];
  }
}

- (BOOL)handleFlagsChangedEvent:(NSEvent *)event
                          flags:(NSEventModifierFlags)flags
                         client:(id<IMKTextInput>)client
{
  if (yw_mac_is_synthetic_key_in_flight())
  {
    _lastFlags = flags;
    return NO;
  }
  NSEventModifierFlags changed = flags ^ _lastFlags;
  _lastFlags = flags;
  uint64_t now = yw_mac_mono_ms();

  /* 1. 自定义单修饰语音热键检测（YW-045：防短按闪烁 + 组合修饰脏标记） */
  BOOL hkDown = NO;
  BOOL otherModsHeld = NO;
  if (yw_mac_single_mod_match(event.keyCode, flags, _voiceHotkey, &hkDown, &otherModsHeld))
  {
    _shiftArmed = NO;
    YWMacGlobalVoiceCoordinator *coord = yw_mac_active_global_voice_coord();
    if (coord != nil && (coord.isFramelessActive || coord.isFramelessAwaitingFinal))
    {
      [self resetSingleModHoldState];
      return NO;
    }
    if (hkDown && otherModsHeld)
    {
      [self markSingleModTaintedWithClient:client];
      _voiceSingleModDown = YES;
      _voiceSingleModDirty = YES;
      return NO;
    }
    [self handleVoiceHotkeyDown:hkDown secureField:NO client:client];
    return NO;
  }
  if (_voiceSingleModDown)
  {
    [self markSingleModTaintedWithClient:client];
  }

  /* 2. CapsLock：存在预编辑先上屏原始拼音再直通 */
  if ((changed & NSEventModifierFlagCapsLock) != 0u && (flags & NSEventModifierFlagCapsLock) != 0u)
  {
    _shiftArmed = NO;
    NSString *commitStr = nil;
    if ([_ipc sendModEventWithSessionId:_sessionId
                                 modKey:YWMacModKeyCapsLock
                                 action:YWMacModActionDown
                                 monoMs:now
                                outLang:NULL
                         outShowCapsule:NULL
                              outCommit:&commitStr])
    {
      if (commitStr.length > 0)
      {
        [client insertText:commitStr replacementRange:kYWNotFoundRange];
      }
      [self clearPreeditOnClient:client];
    }
    return NO;
  }

  /* 3. 单击 Shift 切中英（转发至 yiwei_d，由守护进程统一判 500ms 与广播） */
  NSEventModifierFlags others =
      (NSEventModifierFlagControl | NSEventModifierFlagOption | NSEventModifierFlagCommand);
  if ((changed & others) != 0u)
  {
    if (_shiftArmed)
    {
      _shiftArmed = NO;
      [_ipc sendModEventWithSessionId:_sessionId
                               modKey:_shiftSide
                               action:YWMacModActionCancel
                               monoMs:now
                              outLang:NULL
                       outShowCapsule:NULL
                            outCommit:NULL];
    }
    return NO;
  }
  if ((changed & NSEventModifierFlagShift) == 0u)
  {
    return NO;
  }

  YWMacModKey side = (event.keyCode == kVK_RightShift) ? YWMacModKeyRShift : YWMacModKeyLShift;
  if ((flags & NSEventModifierFlagShift) != 0u)
  {
    if ((flags & others) == 0u)
    {
      _shiftArmed = YES;
      _shiftSide = side;
      _shiftDownMs = now;
      [_ipc sendModEventWithSessionId:_sessionId
                               modKey:side
                               action:YWMacModActionDown
                               monoMs:now
                              outLang:NULL
                       outShowCapsule:NULL
                            outCommit:NULL];
    }
    return NO;
  }
  if (!_shiftArmed)
  {
    return NO;
  }

  _shiftArmed = NO;
  /* 检测按住 Shift 期间是否点过鼠标（防误切） */
  double heldSec = (double)(now - _shiftDownMs) / 1000.0;
  BOOL mouseTainted = NO;
  CGEventType mouseTypes[3] = {kCGEventLeftMouseDown, kCGEventRightMouseDown,
                               kCGEventOtherMouseDown};
  for (int i = 0; i < 3; i++)
  {
    CFTimeInterval since = CGEventSourceSecondsSinceLastEventType(
        kCGEventSourceStateCombinedSessionState, mouseTypes[i]);
    if (since >= 0.0 && since < heldSec)
    {
      mouseTainted = YES;
      break;
    }
  }
  if (mouseTainted)
  {
    [_ipc sendModEventWithSessionId:_sessionId
                             modKey:YWMacModKeyMouseDown
                             action:YWMacModActionDown
                             monoMs:now
                            outLang:NULL
                     outShowCapsule:NULL
                          outCommit:NULL];
    return NO;
  }
  YWMacLang newLang = YWMacLangZH;
  BOOL showCap = NO;
  NSString *commitStr = nil;
  if ([_ipc sendModEventWithSessionId:_sessionId
                               modKey:side
                               action:YWMacModActionUp
                               monoMs:now
                              outLang:&newLang
                       outShowCapsule:&showCap
                            outCommit:&commitStr])
  {
    if (commitStr.length > 0)
    {
      [client insertText:commitStr replacementRange:kYWNotFoundRange];
      [self clearPreeditOnClient:client];
    }
    if (showCap)
    {
      NSString *lbl = (newLang == YWMacLangEN) ? @"英" : @"中";
      [[YWMacCandidateWindow sharedWindow] flashModeLabel:lbl
                                                    caret:[self caretRectForClient:client]];
    }
  }
  return NO;
}

- (BOOL)handleKeyDownEvent:(NSEvent *)event
                     flags:(NSEventModifierFlags)flags
                    sender:(id)sender
                    client:(id<IMKTextInput>)client
{
  _shiftArmed = NO;
  if (_voiceSingleModDown)
  {
    [self markSingleModTaintedWithClient:client];
  }

  /* F1..F24 与 Combo 语音热键匹配（Carbon 已注册时直接吞掉防双路触发；未注册时走 300ms 去抖兜底）
   */
  if (_voiceEnabled && yw_event_matches_key_voice_hotkey(event, _voiceHotkey, NO))
  {
    if (g_activeGlobalVoiceCoord != nil && g_activeGlobalVoiceCoord.isHotkeyRegistered)
    {
      yw_mac_voice_trace("IMKit handleEvent keyDown vk=%u swallowed (carbon registered)",
                         (unsigned)event.keyCode);
      return YES;
    }
    if (!event.isARepeat)
    {
      uint64_t now = yw_mac_ctrl_mono_ms();
      if (_lastVoiceKeyTriggerMs == 0u || now < _lastVoiceKeyTriggerMs ||
          (now - _lastVoiceKeyTriggerMs) >= 300u)
      {
        yw_mac_voice_trace("IMKit handleEvent keyDown vk=%u -> handleVoiceHotkeyDown(YES)",
                           (unsigned)event.keyCode);
        _lastVoiceKeyTriggerMs = now;
        _voiceKeyDownActive = YES;
        [self handleVoiceHotkeyDown:YES secureField:NO client:client];
      }
      else
      {
        yw_mac_voice_trace("IMKit handleEvent keyDown vk=%u debounced (%llu ms)",
                           (unsigned)event.keyCode,
                           (unsigned long long)(now - _lastVoiceKeyTriggerMs));
      }
    }
    return YES;
  }

  /* 语音态回车键：
   * - 仅拦截无修饰 Return（排除 Shift+Return / Cmd+Return / Ctrl+Return / Opt+Return）；
   * - 录音中（!_voiceStopping）：回车确认收尾，停录进入转写并吞掉回车；
   * - 已停录转写中（_voiceStopping）：用户不等转写直接按 Enter 发送，非连发时立即落框原话、
   *   将该句写入 _dismissedUtterId 栅栏并取消未完成转写、隐藏药丸，透传回车直发！ */
  if ((_isVoiceActive || _voiceStopping) &&
      (event.keyCode == kVK_Return || event.keyCode == kVK_ANSI_KeypadEnter) &&
      ((flags & (NSEventModifierFlagShift | NSEventModifierFlagCommand |
                 NSEventModifierFlagControl | NSEventModifierFlagOption)) == 0u))
  {
    if (!_voiceStopping)
    {
      [self stopActiveVoiceShowAsr:YES client:client];
      return YES;
    }
    if (event.isARepeat)
    {
      return YES;
    }
    [self cancelActiveVoiceKeepPreedit:YES client:client];
    return NO;
  }

  /* Esc 取消正在进行的语音采集/转写 */
  if ((_isVoiceActive || _voiceStopping) && event.keyCode == kVK_Escape)
  {
    [self cancelActiveVoiceKeepPreedit:NO client:client];
    return YES;
  }

  /* YW-039: 修饰快捷键（如 ⌘C/⌘V/⌘Tab）与纯修饰键绝不误打断语音；
   * YW-040: Shift+Return（换行）同样不误打断语音、直接透传；
   * 仅无 Command/Control/Option 修饰的普通打字键才按 YWVoiceKeyInterrupt 决定是否打断。 */
  BOOL hasShortcutMod =
      ((flags & (NSEventModifierFlagCommand | NSEventModifierFlagControl |
                 NSEventModifierFlagOption)) != 0u);
  BOOL isPureModVk = yw_mac_is_modifier_vk(event.keyCode);
  BOOL isShiftReturn =
      ((event.keyCode == kVK_Return || event.keyCode == kVK_ANSI_KeypadEnter) &&
       ((flags & NSEventModifierFlagShift) != 0u));
  if (_isVoiceActive || _voiceStopping)
  {
    if (hasShortcutMod || isPureModVk || isShiftReturn)
    {
      if (!_hasPreedit)
      {
        return NO;
      }
    }
    else if (yw_mac_voice_key_interrupt_enabled())
    {
      [self cancelActiveVoiceKeepPreedit:YES client:client];
    }
  }

  /* 无预编辑态普通删除/导航键 0ns 本地直通（零 IPC 阻塞，保留 Shift+Backspace 遗忘词条） */
  if (!_hasPreedit && !_isVoiceActive &&
      ((flags & (NSEventModifierFlagCommand | NSEventModifierFlagControl |
                 NSEventModifierFlagOption)) == 0u))
  {
    BOOL isShift = ((flags & NSEventModifierFlagShift) != 0u);
    uint16_t vk = event.keyCode;
    if ((vk == kVK_Delete && !isShift) || vk == kVK_ForwardDelete || vk == kVK_LeftArrow ||
        vk == kVK_RightArrow || vk == kVK_UpArrow || vk == kVK_DownArrow || vk == kVK_Return ||
        vk == kVK_ANSI_KeypadEnter || vk == kVK_Tab || vk == kVK_Escape || vk == kVK_Home ||
        vk == kVK_End || vk == kVK_PageUp || vk == kVK_PageDown)
    {
      return NO;
    }
  }

  /* CapsLock 激活时直通大写字母 */
  if ((flags & NSEventModifierFlagCapsLock) != 0u)
  {
    if (_hasPreedit)
    {
      [self commitComposition:sender];
    }
    return NO;
  }

  uint32_t keycode = yw_mac_keycode_from_event(event);
  if (keycode == 0u)
  {
    return NO;
  }
  uint32_t mods = yw_mac_canonical_mods(flags);

  /* 发送至 yiwei_d（80ms 超时 Fail-Open：失败或维护期立即返回 NO 透传给宿主 App） */
  YWMacCandPage *page = nil;
  BOOL ok = [_ipc sendKeyEventWithSessionId:_sessionId
                                    keycode:keycode
                                       mods:mods
                                       isUp:NO
                                secureField:NO
                                    outPage:&page];
  if (!ok || page == nil || page.statusCode == YW_ERR_MAINT ||
      page.statusCode == YW_ERR_SECURE_FIELD)
  {
    [self clearPreeditOnClient:client];
    return NO;
  }
  [self applyCandPage:page toClient:client];
  return page.handled;
}

- (BOOL)handleEvent:(NSEvent *)event client:(id)sender
{
  if (event == nil)
  {
    return NO;
  }
  if (event.CGEvent != NULL && yw_mac_is_synthetic_tap_event(event.CGEvent))
  {
    return NO;
  }
  id<IMKTextInput> client =
      (sender != nil && [sender respondsToSelector:@selector(insertText:replacementRange:)])
          ? sender
          : [self client];
  if (client == nil)
  {
    return NO;
  }
  _lastTextClient = client;

  /* 密码框 / 安全输入态：硬性零拦截直通，绝不启动语音 */
  if ([self isSecureInputActive])
  {
    _voiceKeyDownActive = NO;
    _suppressNextVoiceKeyUp = NO;
    [self clearPreeditOnClient:client];
    return NO;
  }

  [self ensureSyncedSnapshot];
  NSEventModifierFlags flags = event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;

  if (event.type == NSEventTypeFlagsChanged)
  {
    return [self handleFlagsChangedEvent:event flags:flags client:client];
  }

  if (event.type == NSEventTypeKeyUp)
  {
    if (_voiceEnabled && yw_event_matches_key_voice_hotkey(event, _voiceHotkey, YES))
    {
      /* 单源防重：Carbon 全局热键已注册接管按下/松开时直接吞掉，绝不二次触发 */
      if (g_activeGlobalVoiceCoord != nil && g_activeGlobalVoiceCoord.isHotkeyRegistered)
      {
        return YES;
      }
      if (_voiceKeyDownActive || _suppressNextVoiceKeyUp)
      {
        _voiceKeyDownActive = NO;
        [self handleVoiceHotkeyDown:NO secureField:NO client:client];
        return YES;
      }
    }
    return NO;
  }

  if (event.type != NSEventTypeKeyDown)
  {
    return NO;
  }
  return [self handleKeyDownEvent:event flags:flags sender:sender client:client];
}

- (void)udsClient:(YWMacUdsClient *)client
    didChangeLang:(YWMacLang)lang
         stateSeq:(uint64_t)stateSeq
      showCapsule:(BOOL)showCapsule
        sessionId:(uint64_t)sessionId
       commitText:(nullable NSString *)commitText
        candClear:(BOOL)candClear
{
  (void)client;
  (void)stateSeq;
  [self refreshPopoverIfFailOpen];

  if (!_isFocused || g_activeFocusedController != self)
  {
    return;
  }
  id<IMKTextInput> textClient = [self client] ?: (id<IMKTextInput>)_lastTextClient;
  BOOL fromExternal = (sessionId == 0u || sessionId != _sessionId);
  /* YW-048: 外部切英文广播消费原码提交指令，并同步清空 markedText 与候选窗，杜绝残留拼音 */
  NSString *toCommit = nil;
  if (commitText.length > 0u && (_hasPreedit || fromExternal))
  {
    toCommit = commitText;
  }
  else if (lang == YWMacLangEN && _hasPreedit && _lastImePreedit.length > 0u)
  {
    toCommit = [_lastImePreedit copy];
  }

  YWMacCandidateWindow *candWin = [YWMacCandidateWindow sharedWindow];
  BOOL candVisibleWithoutMode = (candWin.isVisible && candWin.candidateView.modeLabel == nil);
  BOOL needClear = (toCommit.length > 0u || candClear ||
                    (lang == YWMacLangEN && (_hasPreedit || candVisibleWithoutMode)));
  if (needClear)
  {
    if (toCommit.length > 0u && textClient != nil)
    {
      [textClient insertText:toCommit replacementRange:kYWNotFoundRange];
    }
    if (_hasPreedit && textClient != nil)
    {
      [textClient setMarkedText:@""
                 selectionRange:NSMakeRange(0, 0)
               replacementRange:kYWNotFoundRange];
      _hasPreedit = NO;
    }
    _lastImePreedit = nil;
    _hasCachedCaret = NO;
    [candWin hide];
  }
  if (showCapsule && fromExternal && textClient != nil && !_isVoiceActive && !_voiceStopping)
  {
    NSString *lbl = (lang == YWMacLangEN) ? @"英" : @"中";
    [candWin flashModeLabel:lbl caret:[self caretRectForClient:textClient]];
  }
}

- (void)udsClient:(YWMacUdsClient *)client
    didChangeLang:(YWMacLang)lang
         stateSeq:(uint64_t)stateSeq
      showCapsule:(BOOL)showCapsule
        sessionId:(uint64_t)sessionId
{
  [self udsClient:client
      didChangeLang:lang
           stateSeq:stateSeq
        showCapsule:showCapsule
          sessionId:sessionId
         commitText:nil
          candClear:NO];
}

@end
