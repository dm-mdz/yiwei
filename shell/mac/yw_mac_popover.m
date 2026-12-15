/**
 ******************************************************************************
 * @file    yw_mac_popover.m
 * @brief   macOS 独立宣纸白原生设置窗与状态同步管理器实现（单图标模式默认零额外 NSStatusItem）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#import "yw_mac_popover.h"
#import "yw_mac_icon.h"
#import "yw_mac_input_controller.h"
#import "yw_mac_popover_content.h"
#include "yw_shell_brand.h"
#include "yw_shell_p1.h"
#import <Carbon/Carbon.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static NSString *g_ywMacTestDefaultModelDir = nil;

void yw_mac_set_default_model_dir_for_testing(NSString *_Nullable dir)
{
  g_ywMacTestDefaultModelDir = [dir copy];
}

static NSString *yw_mac_default_model_dir(void)
{
  if (g_ywMacTestDefaultModelDir.length > 0u)
  {
    return [g_ywMacTestDefaultModelDir stringByExpandingTildeInPath];
  }
  return [NSHomeDirectory()
      stringByAppendingPathComponent:@"Library/Application Support/Yiwei/models"];
}

static void yw_mac_activate_floating_panel(NSPanel *panel)
{
  if (panel == nil)
  {
    return;
  }
  [panel orderFrontRegardless];
  [panel makeKeyAndOrderFront:nil];
}

static void yw_mac_ensure_window_visible_on_screens(NSWindow *win)
{
  if (win == nil)
  {
    return;
  }
  NSArray<NSScreen *> *screens = [NSScreen screens];
  if (screens.count == 0u)
  {
    return;
  }
  NSRect frame = win.frame;
  CGFloat winArea = frame.size.width * frame.size.height;
  if (winArea <= 1.0)
  {
    return;
  }

  NSScreen *bestScr = nil;
  CGFloat bestOverlapArea = 0.0;
  for (NSScreen *scr in screens)
  {
    NSRect inter = NSIntersectionRect(frame, scr.visibleFrame);
    CGFloat area = inter.size.width * inter.size.height;
    if (area > bestOverlapArea)
    {
      bestOverlapArea = area;
      bestScr = scr;
    }
  }

  /* 若窗口绝大部分已在某活跃屏可视区域内且标题栏可达，则尊重用户上次拖拽位置 */
  if (bestScr != nil && bestOverlapArea >= winArea * 0.70)
  {
    NSRect vis = bestScr.visibleFrame;
    if (NSMaxY(frame) <= NSMaxY(vis) + 0.5 && NSMaxY(frame) >= NSMinY(vis) + 28.0)
    {
      return;
    }
  }

  NSScreen *targetScr = bestScr;
  if (targetScr == nil)
  {
    NSPoint mouseLoc = [NSEvent mouseLocation];
    for (NSScreen *scr in screens)
    {
      if (NSPointInRect(mouseLoc, scr.frame))
      {
        targetScr = scr;
        break;
      }
    }
  }
  if (targetScr == nil)
  {
    targetScr = [NSScreen mainScreen] ?: screens.firstObject;
  }
  if (targetScr == nil)
  {
    return;
  }

  NSRect vis = targetScr.visibleFrame;
  NSRect clamped = frame;
  if (bestOverlapArea <= 1.0)
  {
    /* 完全离屏（如显示器拔插/重配）：居中拉回目标屏 visibleFrame */
    clamped.origin.x = floor(NSMinX(vis) + (vis.size.width - clamped.size.width) * 0.5);
    clamped.origin.y = floor(NSMinY(vis) + (vis.size.height - clamped.size.height) * 0.5);
  }
  if (NSMaxX(clamped) > NSMaxX(vis))
  {
    clamped.origin.x = NSMaxX(vis) - clamped.size.width;
  }
  if (NSMinX(clamped) < NSMinX(vis))
  {
    clamped.origin.x = NSMinX(vis);
  }
  if (NSMinY(clamped) < NSMinY(vis))
  {
    clamped.origin.y = NSMinY(vis);
  }
  if (NSMaxY(clamped) > NSMaxY(vis))
  {
    clamped.origin.y = NSMaxY(vis) - clamped.size.height;
    if (NSMinY(clamped) < NSMinY(vis))
    {
      clamped.origin.y = NSMinY(vis);
    }
  }
  [win setFrame:clamped display:win.isVisible];
}

static BOOL yw_mac_file_nonempty(NSFileManager *fm, NSString *rawPath)
{
  NSString *path = [rawPath stringByResolvingSymlinksInPath];
  BOOL isDir = NO;
  if (![fm fileExistsAtPath:path isDirectory:&isDir] || isDir)
  {
    return NO;
  }
  NSDictionary *attrs = [fm attributesOfItemAtPath:path error:nil];
  return ([attrs[NSFileSize] unsignedLongLongValue] > 0u) ? YES : NO;
}

static NSString *yw_mac_resolve_model_base(NSString *_Nullable modelDir)
{
  return (modelDir.length > 0) ? [modelDir stringByExpandingTildeInPath] : yw_mac_default_model_dir();
}

static int yw_mac_remove_tree_safe(const char *path, int depth)
{
  if (path == NULL || path[0] == '\0' || depth > 8)
  {
    return -1;
  }
  struct stat st;
  if (lstat(path, &st) != 0)
  {
    return (errno == ENOENT) ? 0 : -1;
  }
  /* 遇普通文件或符号链接（含指向目录的符号链接）仅 unlink 自身，绝不跟随穿越 */
  if (!S_ISDIR(st.st_mode))
  {
    return (unlink(path) == 0 || errno == ENOENT) ? 1 : -1;
  }
  DIR *dir = opendir(path);
  if (dir == NULL)
  {
    return (errno == ENOENT) ? 0 : -1;
  }
  BOOL allOk = YES;
  struct dirent *ent = NULL;
  while ((ent = readdir(dir)) != NULL)
  {
    if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
    {
      continue;
    }
    char child[PATH_MAX];
    int n = snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
    if (n <= 0 || (size_t)n >= sizeof(child))
    {
      allOk = NO;
      continue;
    }
    if (yw_mac_remove_tree_safe(child, depth + 1) < 0)
    {
      allOk = NO;
    }
  }
  (void)closedir(dir);
  if (rmdir(path) != 0 && errno != ENOENT)
  {
    return -1;
  }
  return allOk ? 1 : -1;
}

static BOOL yw_mac_delete_local_asr_in_dir(NSString *_Nullable modelDir)
{
  if (modelDir.length == 0u)
  {
    return YES;
  }
  NSString *base = [modelDir stringByExpandingTildeInPath];
  const char *cBase = base.fileSystemRepresentation;
  if (cBase == NULL || cBase[0] == '\0')
  {
    return YES;
  }
  static const char *const kWhitelist[2] = {
      YW_SHELL_MODEL_DIR_QWEN3,
      YW_SHELL_MODEL_DIR_SENSEVOICE,
  };
  BOOL allOk = YES;
  for (size_t i = 0u; i < 2u; i++)
  {
    char target[PATH_MAX];
    int n = snprintf(target, sizeof(target), "%s/%s", cBase, kWhitelist[i]);
    if (n <= 0 || (size_t)n >= sizeof(target))
    {
      allOk = NO;
      continue;
    }
    if (yw_mac_remove_tree_safe(target, 0) < 0)
    {
      allOk = NO;
    }
  }
  return allOk;
}

static BOOL yw_mac_is_asr_model_id(NSString *_Nullable mid)
{
  if (mid.length == 0u)
  {
    return NO;
  }
  return ([mid localizedCaseInsensitiveContainsString:@"qwen3"] ||
          [mid localizedCaseInsensitiveContainsString:@"sensevoice"] ||
          [mid localizedCaseInsensitiveContainsString:@"asr"]);
}

BOOL yw_mac_probe_qwen3_asr_ready(NSString *_Nullable modelDir)
{
  NSString *base = yw_mac_resolve_model_base(modelDir);
  NSString *qwenDir = [base stringByAppendingPathComponent:@YW_SHELL_MODEL_DIR_QWEN3];
  NSFileManager *fm = [NSFileManager defaultManager];
  NSArray<NSString *> *reqFiles = @[
    @"conv_frontend.onnx",
    @"encoder.int8.onnx",
    @"decoder.int8.onnx",
    @"tokenizer/vocab.json",
  ];
  for (NSString *rel in reqFiles)
  {
    if (!yw_mac_file_nonempty(fm, [qwenDir stringByAppendingPathComponent:rel]))
    {
      return NO;
    }
  }
  return YES;
}

BOOL yw_mac_probe_sensevoice_asr_ready(NSString *_Nullable modelDir)
{
  NSString *base = yw_mac_resolve_model_base(modelDir);
  NSString *svDir = [base stringByAppendingPathComponent:@YW_SHELL_MODEL_DIR_SENSEVOICE];
  NSFileManager *fm = [NSFileManager defaultManager];
  if (!yw_mac_file_nonempty(fm, [svDir stringByAppendingPathComponent:@"tokens.txt"]))
  {
    return NO;
  }
  if (yw_mac_file_nonempty(fm, [svDir stringByAppendingPathComponent:@"model.int8.onnx"]))
  {
    return YES;
  }
  return yw_mac_file_nonempty(fm, [svDir stringByAppendingPathComponent:@"model.onnx"]);
}

static uint16_t yw_popover_fkey_from_vk(uint16_t kc)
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

static uint32_t yw_popover_canonical_mods(NSEventModifierFlags flags)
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

static uint16_t yw_popover_mod_key_from_vk(uint16_t kc, NSEventModifierFlags *outFlag)
{
  NSEventModifierFlags flag = 0;
  uint16_t mapped = 0u;
  switch (kc)
  {
  case kVK_RightOption:
    mapped = YW_MAC_KEY_RALT;
    flag = NSEventModifierFlagOption;
    break;
  case kVK_Option:
    mapped = YW_MAC_KEY_LALT;
    flag = NSEventModifierFlagOption;
    break;
  case kVK_RightControl:
    mapped = YW_MAC_KEY_RCTRL;
    flag = NSEventModifierFlagControl;
    break;
  case kVK_Control:
    mapped = YW_MAC_KEY_LCTRL;
    flag = NSEventModifierFlagControl;
    break;
  case kVK_RightCommand:
    mapped = YW_MAC_KEY_RMETA;
    flag = NSEventModifierFlagCommand;
    break;
  case kVK_Command:
    mapped = YW_MAC_KEY_LMETA;
    flag = NSEventModifierFlagCommand;
    break;
  case kVK_Function:
    mapped = YW_MAC_KEY_FN;
    flag = NSEventModifierFlagFunction;
    break;
  case kVK_Shift:
    mapped = YW_MAC_KEY_LSHIFT;
    flag = NSEventModifierFlagShift;
    break;
  case kVK_RightShift:
    mapped = YW_MAC_KEY_RSHIFT;
    flag = NSEventModifierFlagShift;
    break;
  case kVK_CapsLock:
    mapped = YW_MAC_KEY_CAPSLOCK;
    flag = NSEventModifierFlagCapsLock;
    break;
  default:
    break;
  }
  if (outFlag != NULL)
  {
    *outFlag = flag;
  }
  return mapped;
}

static BOOL yw_popover_is_allowed_single_mod(uint16_t kc)
{
  return (kc == YW_MAC_KEY_LALT || kc == YW_MAC_KEY_RALT || kc == YW_MAC_KEY_LCTRL ||
          kc == YW_MAC_KEY_RCTRL || kc == YW_MAC_KEY_LMETA || kc == YW_MAC_KEY_RMETA ||
          kc == YW_MAC_KEY_FN)
             ? YES
             : NO;
}

@interface YWMacStatusPopover ()
@property(nonatomic, strong) YWMacSettingsSnapshot *snapshot;
@property(nonatomic, strong) YWMacUpdaterInfo *updaterInfo;
@property(nonatomic, copy) NSArray<NSString *> *hotwords;
@property(nonatomic, copy) NSArray<YWMacAudioDevice *> *audioDevices;
@property(nonatomic, assign) BOOL hotwordDrawerOpen;
@property(nonatomic, assign) BOOL recordingHotkey;
@property(nonatomic, copy, nullable) NSString *hotkeyHint;
@property(nonatomic, copy, nullable) NSString *tamperWarningText;
@property(nonatomic, strong) id localKeyMonitor;
- (void)updateSettingsWindowContentHeight:(CGFloat)contentHeight isDark:(BOOL)isDark;
@end

/* ==================== YWMacStatusPopover ==================== */

@implementation YWMacStatusPopover
{
  NSStatusItem *_statusItem;
  YWMacPopoverContentController *_contentVC;
  YWMacSettingsPanel *_settingsWindow;
  YWMacSettingsPanel *_aboutPanel;
  YWMacSettingsPanel *_remoteAsrPanel;
  YWMacRemoteAsrPanelController *_remoteAsrVC;
  BOOL _hasPositionedSettingsWindow;
  uint16_t _pendingSingleModKey;
  uint16_t _pendingForbiddenModKey;
  BOOL _pendingSingleModDirty;
  BOOL _physicalFnHeld;
}

+ (instancetype)sharedPopover
{
  static YWMacStatusPopover *s_shared = nil;
  static dispatch_once_t s_once;
  dispatch_once(&s_once, ^{
    /* 单图标模式：默认严禁在顶部菜单栏左侧额外安装第二个 6 苇 NSStatusItem */
    s_shared = [[YWMacStatusPopover alloc] initWithClient:[YWMacUdsClient sharedClient]
                                        installStatusItem:NO];
  });
  return s_shared;
}

- (instancetype)initWithClient:(YWMacUdsClient *)client installStatusItem:(BOOL)installStatusItem
{
  self = [super init];
  if (self != nil)
  {
    _client = client;
    _popoverWidth = YW_MAC_POPOVER_WIDTH;
    _settingsWindowWidth = YW_MAC_SETTINGS_WINDOW_WIDTH;
    _snapshot = [[YWMacSettingsSnapshot alloc] init];
    _updaterInfo = [[YWMacUpdaterInfo alloc] init];
    _hotwords = @[];
    _audioDevices = @[];

    _contentVC = [[YWMacPopoverContentController alloc] init];
    _contentVC.owner = self;
    _contentVC.contentWidth = YW_MAC_SETTINGS_WINDOW_WIDTH;

    _popover = [[NSPopover alloc] init];
    _popover.behavior = NSPopoverBehaviorTransient;
    _popover.contentSize = NSMakeSize(YW_MAC_POPOVER_WIDTH, 320.0);
    _popover.delegate = self;

    NSRect winRect = NSMakeRect(0.0, 0.0, YW_MAC_SETTINGS_WINDOW_WIDTH, 360.0);
    _settingsWindow = [[YWMacSettingsPanel alloc]
        initWithContentRect:winRect
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                             NSWindowStyleMaskNonactivatingPanel)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    _settingsWindow.title = @"一苇设置与模型";
    _settingsWindow.floatingPanel = YES;
    _settingsWindow.becomesKeyOnlyIfNeeded = NO;
    _settingsWindow.level = NSFloatingWindowLevel;
    _settingsWindow.hidesOnDeactivate = NO;
    _settingsWindow.releasedWhenClosed = NO;
    _settingsWindow.titlebarAppearsTransparent = YES;
    _settingsWindow.backgroundColor =
        [YWMacTheme popoverBackgroundForDark:yw_mac_is_dark_appearance()];
    _settingsWindow.collectionBehavior = (NSWindowCollectionBehaviorMoveToActiveSpace |
                                          NSWindowCollectionBehaviorFullScreenAuxiliary);
    _settingsWindow.delegate = self;
    _settingsWindow.contentViewController = _contentVC;

    __weak YWMacStatusPopover *weakSelf = self;
    _settingsWindow.onEscapeClose = ^{
      YWMacStatusPopover *strongSelf = weakSelf;
      if (strongSelf != nil && !strongSelf.recordingHotkey)
      {
        [strongSelf closeSettingsWindow];
      }
    };

    [_client addObserver:self];
    if (installStatusItem)
    {
      [self installStatusItem];
    }
  }
  return self;
}

- (void)dealloc
{
  if (_localKeyMonitor != nil)
  {
    [NSEvent removeMonitor:_localKeyMonitor];
    _localKeyMonitor = nil;
  }
  [_client removeObserver:self];
  if (_settingsWindow != nil)
  {
    _settingsWindow.delegate = nil;
    [_settingsWindow orderOut:nil];
    _settingsWindow = nil;
  }
  if (_aboutPanel != nil)
  {
    [_aboutPanel orderOut:nil];
    _aboutPanel = nil;
  }
  if (_remoteAsrVC != nil)
  {
    [_remoteAsrVC cancelPendingProbe];
    _remoteAsrVC = nil;
  }
  if (_remoteAsrPanel != nil)
  {
    [_remoteAsrPanel orderOut:nil];
    _remoteAsrPanel = nil;
  }
  if (_statusItem != nil)
  {
    [[NSStatusBar systemStatusBar] removeStatusItem:_statusItem];
    _statusItem = nil;
  }
}

- (BOOL)hasInstalledStatusItem
{
  return (_statusItem != nil);
}

- (NSPanel *)settingsWindow
{
  return _settingsWindow;
}

- (nullable NSPanel *)aboutPanel
{
  return _aboutPanel;
}

- (nullable NSPanel *)remoteAsrPanel
{
  return _remoteAsrPanel;
}

- (BOOL)isSettingsWindowVisible
{
  return (_settingsWindow != nil && _settingsWindow.isVisible);
}

- (void)updateSettingsWindowContentHeight:(CGFloat)contentHeight isDark:(BOOL)isDark
{
  if (_settingsWindow == nil)
  {
    return;
  }
  _settingsWindow.backgroundColor = [YWMacTheme popoverBackgroundForDark:isDark];
  CGFloat w = YW_MAC_SETTINGS_WINDOW_WIDTH;
  CGFloat h = MIN(620.0, MAX(240.0, contentHeight));
  NSRect curContent = [_settingsWindow contentRectForFrameRect:_settingsWindow.frame];
  if (fabs(curContent.size.width - w) < 0.5 && fabs(curContent.size.height - h) < 0.5)
  {
    return;
  }
  NSRect oldFrame = _settingsWindow.frame;
  NSRect newFrame = [_settingsWindow frameRectForContentRect:NSMakeRect(0.0, 0.0, w, h)];
  newFrame.origin.x = oldFrame.origin.x;
  /* 保持窗口顶边锚定，展开/收起时不上下跳动；按屏幕可视区域钳制底边与顶边防被 Dock/菜单栏遮挡 */
  newFrame.origin.y = NSMaxY(oldFrame) - newFrame.size.height;
  NSScreen *scr = _settingsWindow.screen ?: [NSScreen mainScreen];
  if (scr != nil)
  {
    NSRect vis = scr.visibleFrame;
    if (newFrame.origin.y < NSMinY(vis))
    {
      newFrame.origin.y = NSMinY(vis);
    }
    if (NSMaxY(newFrame) > NSMaxY(vis))
    {
      newFrame.origin.y = NSMaxY(vis) - newFrame.size.height;
      if (newFrame.origin.y < NSMinY(vis))
      {
        newFrame.origin.y = NSMinY(vis);
      }
    }
  }
  [_settingsWindow setFrame:newFrame display:_settingsWindow.isVisible];
}

- (void)showSettingsWindow
{
  [self showSettingsWindowExpanded:_expanded focusHotwordInput:NO];
}

- (void)showSettingsWindowExpanded:(BOOL)expanded focusHotwordInput:(BOOL)focusHotword
{
  if (_popover.isShown)
  {
    [_popover performClose:nil];
  }
  _expanded = expanded;
  if (focusHotword)
  {
    _hotwordDrawerOpen = YES;
  }
  _contentVC.contentWidth = YW_MAC_SETTINGS_WINDOW_WIDTH;
  if (_settingsWindow.contentViewController != _contentVC)
  {
    _popover.contentViewController = nil;
    _settingsWindow.contentViewController = _contentVC;
  }
  [self refreshFromDaemon];
  if (!_hasPositionedSettingsWindow)
  {
    [_settingsWindow center];
    _hasPositionedSettingsWindow = YES;
  }
  yw_mac_ensure_window_visible_on_screens(_settingsWindow);
  yw_mac_activate_floating_panel(_settingsWindow);
  if (focusHotword)
  {
    [_contentVC focusHotwordInputInWindow:_settingsWindow];
  }
}

- (void)closeSettingsWindow
{
  [self stopRecordingHotkey];
  [_settingsWindow orderOut:nil];
}

- (void)rebuildAboutPanelContent
{
  if (_aboutPanel == nil)
  {
    return;
  }
  BOOL isDark = yw_mac_is_dark_appearance();
  NSColor *bg = [YWMacTheme popoverBackgroundForDark:isDark];
  NSColor *ink = [YWMacTheme popoverPrimaryTextForDark:isDark];
  NSColor *ink2 = [YWMacTheme popoverSecondaryTextForDark:isDark];
  _aboutPanel.backgroundColor = bg;

  NSView *root = [[NSView alloc] initWithFrame:NSMakeRect(0.0, 0.0, 300.0, 210.0)];
  root.wantsLayer = YES;
  root.layer.backgroundColor = bg.CGColor;

  NSStackView *stack = [[NSStackView alloc] initWithFrame:NSZeroRect];
  stack.orientation = NSUserInterfaceLayoutOrientationVertical;
  stack.alignment = NSLayoutAttributeCenterX;
  stack.spacing = 8.0;
  stack.edgeInsets = NSEdgeInsetsMake(18.0, 20.0, 16.0, 20.0);
  stack.translatesAutoresizingMaskIntoConstraints = NO;

  NSImage *iconImg = [YWMacIcon brandAppIconImage];
  NSImageView *iconView = [[NSImageView alloc] initWithFrame:NSMakeRect(0.0, 0.0, 56.0, 56.0)];
  iconView.image = iconImg;
  iconView.imageScaling = NSImageScaleProportionallyUpOrDown;
  iconView.wantsLayer = YES;
  iconView.layer.cornerRadius = 12.0;
  iconView.layer.masksToBounds = YES;
  iconView.translatesAutoresizingMaskIntoConstraints = NO;
  [iconView.widthAnchor constraintEqualToConstant:56.0].active = YES;
  [iconView.heightAnchor constraintEqualToConstant:56.0].active = YES;
  [stack addArrangedSubview:iconView];

  NSTextField *titleLbl = [NSTextField labelWithString:@"一苇输入法"];
  titleLbl.font = [NSFont systemFontOfSize:15.0 weight:NSFontWeightSemibold];
  titleLbl.textColor = ink;
  [stack addArrangedSubview:titleLbl];

  NSString *appVer = NSBundle.mainBundle.infoDictionary[@"CFBundleShortVersionString"];
  if (![appVer isKindOfClass:[NSString class]] || appVer.length == 0)
  {
    appVer = @"0.2.0";
  }
  NSTextField *verLbl =
      [NSTextField labelWithString:[NSString stringWithFormat:@"版本 %@ · Apache-2.0", appVer]];
  verLbl.font = [NSFont monospacedSystemFontOfSize:11.5 weight:NSFontWeightMedium];
  verLbl.textColor = ink2;
  [stack addArrangedSubview:verLbl];

  NSTextField *descLbl = [NSTextField labelWithString:@"100% 本地离线拼音与语音输入"];
  descLbl.font = [NSFont systemFontOfSize:12.0];
  descLbl.textColor = ink2;
  descLbl.alignment = NSTextAlignmentCenter;
  [stack addArrangedSubview:descLbl];

  NSButton *okBtn = [NSButton buttonWithTitle:@"关闭"
                                       target:self
                                       action:@selector(onCloseAboutPanel:)];
  okBtn.bezelStyle = NSBezelStyleRounded;
  okBtn.controlSize = NSControlSizeSmall;
  okBtn.keyEquivalent = @"\r";
  [stack addArrangedSubview:okBtn];

  [root addSubview:stack];
  [NSLayoutConstraint activateConstraints:@[
    [stack.topAnchor constraintEqualToAnchor:root.topAnchor],
    [stack.leadingAnchor constraintEqualToAnchor:root.leadingAnchor],
    [stack.trailingAnchor constraintEqualToAnchor:root.trailingAnchor],
    [stack.bottomAnchor constraintEqualToAnchor:root.bottomAnchor]
  ]];
  [root layoutSubtreeIfNeeded];
  _aboutPanel.contentView = root;
  [_aboutPanel setContentSize:NSMakeSize(300.0, MAX(186.0, stack.fittingSize.height))];
}

- (void)showAboutPanel
{
  if (_aboutPanel == nil)
  {
    _aboutPanel = [[YWMacSettingsPanel alloc]
        initWithContentRect:NSMakeRect(0.0, 0.0, 300.0, 200.0)
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                             NSWindowStyleMaskNonactivatingPanel)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    _aboutPanel.title = @"关于一苇";
    _aboutPanel.floatingPanel = YES;
    _aboutPanel.becomesKeyOnlyIfNeeded = NO;
    _aboutPanel.level = NSFloatingWindowLevel;
    _aboutPanel.hidesOnDeactivate = NO;
    _aboutPanel.releasedWhenClosed = NO;
    _aboutPanel.titlebarAppearsTransparent = YES;
    _aboutPanel.collectionBehavior = (NSWindowCollectionBehaviorMoveToActiveSpace |
                                      NSWindowCollectionBehaviorFullScreenAuxiliary);
    __weak YWMacStatusPopover *weakSelf = self;
    _aboutPanel.onEscapeClose = ^{
      [weakSelf closeAboutPanel];
    };
  }
  [self rebuildAboutPanelContent];
  [_aboutPanel center];
  yw_mac_activate_floating_panel(_aboutPanel);
}

- (void)closeAboutPanel
{
  [_aboutPanel orderOut:nil];
}

- (void)showRemoteAsrPanel
{
  if (_remoteAsrVC == nil)
  {
    _remoteAsrVC = [[YWMacRemoteAsrPanelController alloc] init];
    __weak YWMacStatusPopover *weakSelf = self;
    _remoteAsrVC.onDidSave = ^{
      YWMacStatusPopover *strongSelf = weakSelf;
      if (strongSelf != nil)
      {
        [strongSelf->_contentVC rebuildUI];
      }
    };
    _remoteAsrVC.onRequestClose = ^{
      [weakSelf closeRemoteAsrPanel];
    };
  }
  if (_remoteAsrPanel == nil)
  {
    _remoteAsrPanel = [[YWMacSettingsPanel alloc]
        initWithContentRect:NSMakeRect(0.0, 0.0, 388.0, 326.0)
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                             NSWindowStyleMaskNonactivatingPanel)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    _remoteAsrPanel.title = @"远端语音服务（局域网 / 云端）";
    _remoteAsrPanel.floatingPanel = YES;
    _remoteAsrPanel.becomesKeyOnlyIfNeeded = NO;
    _remoteAsrPanel.level = NSFloatingWindowLevel;
    _remoteAsrPanel.hidesOnDeactivate = NO;
    _remoteAsrPanel.releasedWhenClosed = NO;
    _remoteAsrPanel.titlebarAppearsTransparent = YES;
    _remoteAsrPanel.collectionBehavior = (NSWindowCollectionBehaviorMoveToActiveSpace |
                                          NSWindowCollectionBehaviorFullScreenAuxiliary);
    _remoteAsrPanel.contentViewController = _remoteAsrVC;
    __weak YWMacStatusPopover *weakSelf = self;
    _remoteAsrPanel.onEscapeClose = ^{
      [weakSelf closeRemoteAsrPanel];
    };
  }
  [_remoteAsrVC reloadFromDiskAndRebuild];
  [_remoteAsrPanel center];
  yw_mac_activate_floating_panel(_remoteAsrPanel);
}

- (void)closeRemoteAsrPanel
{
  [_remoteAsrVC cancelPendingProbe];
  [_remoteAsrPanel orderOut:nil];
}

- (BOOL)isRemoteAsrEnabled
{
  return yw_mac_remote_asr_get_summary(NULL, _snapshot.modelDir);
}

- (NSString *)remoteAsrSummaryText
{
  NSString *summary = nil;
  if (!yw_mac_remote_asr_get_summary(&summary, _snapshot.modelDir))
  {
    yw_shell_asr_model_pref_et pref = yw_shell_p1_parse_asr_model_pref(_snapshot.asrModel.UTF8String);
    if (pref == YW_SHELL_ASR_PREF_SENSEVOICE) return @"本地离线 · SenseVoice v2";
    if (pref == YW_SHELL_ASR_PREF_QWEN3) return @"本地离线 · Qwen3-ASR";
  }
  return summary ?: @"本地离线 · Qwen3-ASR";
}

- (void)refreshAppearance
{
  [self updateStatusIcon];
  [_contentVC rebuildUI];
  if (_aboutPanel != nil && _aboutPanel.isVisible)
  {
    [self rebuildAboutPanelContent];
  }
  if (_remoteAsrPanel != nil && _remoteAsrPanel.isVisible)
  {
    [_remoteAsrVC refreshAppearance];
  }
}

- (void)applyLanguageFromMenu:(YWMacLang)lang
{
  _snapshot.lang = lang;
  [_contentVC rebuildUI];
}

- (void)applyVoiceEnabledFromMenu:(BOOL)enabled
{
  _snapshot.voiceEnabled = enabled;
  [_contentVC rebuildUI];
}

- (void)applyVoiceLangFromMenu:(YWMacVoiceLang)lang
{
  _snapshot.voiceLang = lang;
  [_contentVC rebuildUI];
}

- (void)applyVoiceMicFromMenu:(NSString *)deviceName
{
  _snapshot.voiceMicDevice = deviceName ?: @"";
  [_contentVC rebuildUI];
  if (_onHotkeyStateChanged != nil)
  {
    _onHotkeyStateChanged();
  }
}

- (void)applyAsrModelFromMenu:(NSString *)modelId
{
  _snapshot.asrModel = modelId ?: @"";
  [_contentVC rebuildUI];
  if (_onHotkeyStateChanged != nil) _onHotkeyStateChanged();
}

- (void)applyVoiceFloatBtnFromMenu:(BOOL)enabled
{
  _snapshot.voiceFloatBtn = enabled;
  [_contentVC rebuildUI];
  if (_onHotkeyStateChanged != nil)
  {
    _onHotkeyStateChanged();
  }
}

- (void)refreshAudioDevices
{
  NSArray<YWMacAudioDevice *> *devs = nil;
  if ([_client fetchAudioDevices:&devs] && devs != nil)
  {
    _audioDevices = devs;
  }
}

- (void)installStatusItem
{
  if (_statusItem != nil)
  {
    return;
  }
  _statusItem = [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
  NSStatusBarButton *btn = _statusItem.button;
  btn.target = self;
  btn.action = @selector(onStatusBarClicked:);
  btn.toolTip = @"一苇输入法";
  [self updateStatusIcon];
}

- (BOOL)hasSecurityAlert
{
  if (_updaterInfo.state == YWMacUpdaterStateError &&
      (_updaterInfo.errCode == YW_ERR_UPD_SIGNATURE ||
       _updaterInfo.errCode == YW_ERR_UPD_DOWNGRADE))
  {
    return YES;
  }
  for (YWMacModelItem *m in _snapshot.models)
  {
    if (m.state == YWMacModelStateTampered || m.errCode == YW_ERR_MODEL_TAMPERED)
    {
      return YES;
    }
  }
  return NO;
}

- (BOOL)hasUpdateAvailable
{
  return (_updaterInfo.state == YWMacUpdaterStateAvailable ||
          _updaterInfo.state == YWMacUpdaterStateReadyToApply);
}

- (BOOL)isRecording
{
  return (_snapshot.voiceState == YWMacVoiceStateRec);
}

- (BOOL)voiceKeyInterruptEnabled
{
  return yw_mac_voice_key_interrupt_enabled();
}

- (yw_mac_badge_state_st)currentBadgeState
{
  return yw_mac_resolve_badge(self.hasSecurityAlert, self.hasUpdateAvailable, self.isRecording,
                              yw_mac_is_dark_appearance());
}

- (void)updateStatusIcon
{
  if (_statusItem == nil)
  {
    return;
  }
  BOOL isDark = yw_mac_is_dark_appearance();
  _statusItem.button.image = [YWMacIcon statusBarImageForState:self.currentBadgeState
                                                darkAppearance:isDark];
}

- (void)refreshFromDaemon
{
  YWMacSettingsSnapshot *snap = nil;
  if ([_client syncSnapshotWithSessionId:0u timeoutMs:500u outSnapshot:&snap] && snap != nil)
  {
    _snapshot = snap;
  }
  NSArray<YWMacModelItem *> *models = nil;
  NSString *dir = nil;
  if ([_client fetchModelList:&models outModelDir:&dir])
  {
    if (models != nil)
    {
      _snapshot.models = models;
    }
    if (dir != nil)
    {
      _snapshot.modelDir = dir;
    }
  }
  NSArray<NSString *> *words = nil;
  if ([_client fetchHotwordList:&words outAutoCnt:NULL] && words != nil)
  {
    _hotwords = words;
  }
  YWMacUpdaterInfo *upd = nil;
  if ([_client fetchUpdaterState:&upd] && upd != nil)
  {
    _updaterInfo = upd;
  }
  [self refreshAudioDevices];
  [self updateStatusIcon];
  [_contentVC rebuildUI];
  if (_onHotkeyStateChanged != nil)
  {
    _onHotkeyStateChanged();
  }
}

- (void)toggleExpanded
{
  [self setExpanded:!_expanded];
}

- (void)setExpanded:(BOOL)expanded
{
  _expanded = expanded;
  [_contentVC rebuildUI];
}

/* ==================== UI 事件处理 ==================== */

- (void)onStatusBarClicked:(id)sender
{
  (void)sender;
  if (_popover.isShown)
  {
    [_popover performClose:nil];
    return;
  }
  if (_settingsWindow.isVisible)
  {
    [self closeSettingsWindow];
  }
  _contentVC.contentWidth = YW_MAC_POPOVER_WIDTH;
  if (_popover.contentViewController != _contentVC)
  {
    _settingsWindow.contentViewController = nil;
    _popover.contentViewController = _contentVC;
  }
  [self refreshFromDaemon];
  if (_statusItem.button != nil)
  {
    [_popover showRelativeToRect:_statusItem.button.bounds
                          ofView:_statusItem.button
                   preferredEdge:NSRectEdgeMinY];
  }
}

- (void)onToggleLang:(id)sender
{
  (void)sender;
  YWMacLang next = (_snapshot.lang == YWMacLangEN) ? YWMacLangZH : YWMacLangEN;
  if ([_client setLangWithSessionId:0u lang:next showCapsule:YES outCommit:NULL])
  {
    _snapshot.lang = next;
    [_contentVC rebuildUI];
  }
}

- (void)onToggleVoice:(NSSwitch *)sender
{
  BOOL en = (sender.state == NSControlStateValueOn);
  if ([_client updateVoiceEnabled:en])
  {
    _snapshot.voiceEnabled = en;
  }
  [_contentVC rebuildUI];
}

- (void)stopRecordingHotkey
{
  _recordingHotkey = NO;
  _hotkeyHint = nil;
  _pendingSingleModKey = 0u;
  _pendingForbiddenModKey = 0u;
  _pendingSingleModDirty = NO;
  _physicalFnHeld = NO;
  if (_localKeyMonitor != nil)
  {
    [NSEvent removeMonitor:_localKeyMonitor];
    _localKeyMonitor = nil;
  }
  if (_onHotkeyStateChanged != nil)
  {
    _onHotkeyStateChanged();
  }
}

- (void)commitRecordedHotkey:(yw_mac_hotkey_st)cand
{
  int32_t st = 0;
  if ([_client updateVoiceHotkey:cand outStatus:&st])
  {
    _snapshot.voiceHotkey = cand;
    [self stopRecordingHotkey];
  }
  else
  {
    self.hotkeyHint = @"热键被拒绝";
    if (_onHotkeyStateChanged != nil)
    {
      _onHotkeyStateChanged();
    }
  }
  [_contentVC rebuildUI];
}

- (BOOL)handleHotkeyRecordFlagsChanged:(NSEvent *)ev
{
  NSEventModifierFlags flags = ev.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
  NSEventModifierFlags modFlag = 0;
  uint16_t modKc = yw_popover_mod_key_from_vk(ev.keyCode, &modFlag);
  if (modKc == 0u)
  {
    return YES;
  }
  NSEventModifierFlags nonFnModMask = (NSEventModifierFlagShift | NSEventModifierFlagControl |
                                       NSEventModifierFlagOption | NSEventModifierFlagCommand);
  BOOL isDown = ((flags & modFlag) != 0u);
  if (ev.keyCode == kVK_Function)
  {
    _physicalFnHeld = isDown;
  }
  BOOL anyModHeld = (((flags & nonFnModMask) != 0u) || _physicalFnHeld);

  if (modKc == YW_MAC_KEY_CAPSLOCK)
  {
    _pendingSingleModKey = 0u;
    _pendingForbiddenModKey = 0u;
    _pendingSingleModDirty = anyModHeld;
    self.hotkeyHint = @"不可设为单 Shift / CapsLock";
    [_contentVC rebuildUI];
    return YES;
  }

  BOOL otherNonFnHeld = ((flags & (nonFnModMask & ~modFlag)) != 0u);
  BOOL otherFnHeld = (modFlag != NSEventModifierFlagFunction) && _physicalFnHeld;
  BOOL otherModsHeld = (otherNonFnHeld || otherFnHeld);

  if (isDown)
  {
    if (yw_popover_is_allowed_single_mod(modKc))
    {
      if (_pendingSingleModKey == 0u && _pendingForbiddenModKey == 0u && !otherModsHeld &&
          !_pendingSingleModDirty)
      {
        _pendingSingleModKey = modKc;
        self.hotkeyHint = @"继续按主键，或松开以确认单修饰键";
      }
      else if (_pendingSingleModKey != modKc)
      {
        _pendingSingleModKey = 0u;
        _pendingForbiddenModKey = 0u;
        _pendingSingleModDirty = YES;
        self.hotkeyHint = @"请继续按主键（Esc 取消）";
      }
    }
    else
    {
      if (_pendingSingleModKey == 0u && _pendingForbiddenModKey == 0u && !otherModsHeld &&
          !_pendingSingleModDirty)
      {
        _pendingForbiddenModKey = modKc;
        self.hotkeyHint = @"请继续按主键（不可设为单 Shift）";
      }
      else if (_pendingForbiddenModKey != modKc)
      {
        _pendingSingleModKey = 0u;
        _pendingForbiddenModKey = 0u;
        _pendingSingleModDirty = YES;
        self.hotkeyHint = @"请继续按主键（Esc 取消）";
      }
    }
    [_contentVC rebuildUI];
    return YES;
  }

  /* 修饰键松开：仅当期间未按其他键时才提交单修饰键或提示拒绝单 Shift */
  if (_pendingSingleModKey == modKc && !_pendingSingleModDirty)
  {
    yw_mac_hotkey_st cand = yw_mac_hotkey_default();
    cand.u8Kind = YWMacHotkeyKindSingleMod;
    cand.u16Keycode = modKc;
    cand.u32ModMask = 0u;
    _pendingSingleModKey = 0u;
    _pendingForbiddenModKey = 0u;
    [self commitRecordedHotkey:cand];
    return YES;
  }
  if (_pendingForbiddenModKey == modKc && !_pendingSingleModDirty)
  {
    _pendingForbiddenModKey = 0u;
    self.hotkeyHint = @"不可设为单 Shift / CapsLock";
    [_contentVC rebuildUI];
    return YES;
  }
  if (_pendingSingleModKey == modKc)
  {
    _pendingSingleModKey = 0u;
  }
  if (_pendingForbiddenModKey == modKc)
  {
    _pendingForbiddenModKey = 0u;
  }
  if (!anyModHeld)
  {
    _pendingSingleModKey = 0u;
    _pendingForbiddenModKey = 0u;
    _pendingSingleModDirty = NO;
  }
  return YES;
}

- (BOOL)handleHotkeyRecordKeyDown:(NSEvent *)ev
{
  if (ev.isARepeat)
  {
    return YES;
  }
  NSEventModifierFlags flags = ev.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
  uint32_t mask = yw_popover_canonical_mods(flags);

  _pendingSingleModKey = 0u;
  _pendingForbiddenModKey = 0u;
  _pendingSingleModDirty = (mask != 0u || _physicalFnHeld);

  if (ev.keyCode == kVK_Escape && mask == 0u)
  {
    [self stopRecordingHotkey];
    [_contentVC rebuildUI];
    return YES;
  }

  yw_mac_hotkey_st cand = yw_mac_hotkey_default();
  uint16_t fk = yw_popover_fkey_from_vk(ev.keyCode);
  if (mask == 0u && fk != 0u)
  {
    cand.u8Kind = YWMacHotkeyKindFKey;
    cand.u16Keycode = fk;
    cand.u32ModMask = 0u;
  }
  else if (mask != 0u && ev.keyCode == kVK_Space)
  {
    cand.u8Kind = YWMacHotkeyKindCombo;
    cand.u16Keycode = YW_MAC_KEY_SPACE;
    cand.u32ModMask = mask;
  }
  else if (mask != 0u && fk != 0u)
  {
    cand.u8Kind = YWMacHotkeyKindCombo;
    cand.u16Keycode = fk;
    cand.u32ModMask = mask;
  }
  else if (mask != 0u && ev.charactersIgnoringModifiers.length > 0)
  {
    unichar ch = [ev.charactersIgnoringModifiers characterAtIndex:0];
    if (ch >= 'a' && ch <= 'z')
    {
      ch = (unichar)(ch - 'a' + 'A');
    }
    if (ch >= 0x21u && ch <= 0x7Eu)
    {
      cand.u8Kind = YWMacHotkeyKindCombo;
      cand.u16Keycode = (uint16_t)ch;
      cand.u32ModMask = mask;
    }
    else
    {
      self.hotkeyHint = @"需单修饰键/功能键/带修饰组合键";
      [_contentVC rebuildUI];
      return YES;
    }
  }
  else
  {
    self.hotkeyHint = @"需单修饰键/功能键/带修饰组合键";
    [_contentVC rebuildUI];
    return YES;
  }

  [self commitRecordedHotkey:cand];
  return YES;
}

- (BOOL)handleHotkeyRecordEvent:(NSEvent *)event
{
  if (!_recordingHotkey || event == nil)
  {
    return NO;
  }
  if (event.type == NSEventTypeFlagsChanged)
  {
    return [self handleHotkeyRecordFlagsChanged:event];
  }
  if (event.type == NSEventTypeKeyDown)
  {
    return [self handleHotkeyRecordKeyDown:event];
  }
  return NO;
}

- (void)beginRecordingHotkey
{
  [self stopRecordingHotkey];
  _recordingHotkey = YES;
  _hotkeyHint = @"请按下新热键（Esc 取消）";
  [_contentVC rebuildUI];
  if (_onHotkeyStateChanged != nil)
  {
    _onHotkeyStateChanged();
  }

  __weak YWMacStatusPopover *weakSelf = self;
  _localKeyMonitor = [NSEvent
      addLocalMonitorForEventsMatchingMask:(NSEventMaskKeyDown | NSEventMaskFlagsChanged)
                                   handler:^NSEvent *(NSEvent *ev) {
                                     YWMacStatusPopover *strongSelf = weakSelf;
                                     if (strongSelf == nil || !strongSelf.recordingHotkey)
                                     {
                                       return ev;
                                     }
                                     return [strongSelf handleHotkeyRecordEvent:ev] ? nil : ev;
                                   }];
}

- (void)onClickHotkeyRecord:(id)sender
{
  (void)sender;
  if (_recordingHotkey)
  {
    [self stopRecordingHotkey];
    [_contentVC rebuildUI];
    return;
  }
  [self beginRecordingHotkey];
}

- (void)onVoiceLangChanged:(NSSegmentedControl *)sender
{
  YWMacVoiceLang lang = YWMacVoiceLangAuto;
  if (sender.selectedSegment == 1)
  {
    lang = YWMacVoiceLangZH;
  }
  else if (sender.selectedSegment == 2)
  {
    lang = YWMacVoiceLangEN;
  }
  if ([_client updateVoiceLang:lang])
  {
    _snapshot.voiceLang = lang;
  }
}

- (void)onVoiceMicChanged:(NSPopUpButton *)sender
{
  NSString *dev = [sender.selectedItem.representedObject isKindOfClass:[NSString class]]
                      ? (NSString *)sender.selectedItem.representedObject
                      : @"";
  if ([_client updateVoiceMicDevice:dev])
  {
    _snapshot.voiceMicDevice = dev;
    if (_onHotkeyStateChanged != nil)
    {
      _onHotkeyStateChanged();
    }
  }
}

- (void)onToggleVoiceFloatBtn:(NSSwitch *)sender
{
  BOOL next = (sender.state == NSControlStateValueOn);
  if ([_client updateVoiceFloatBtn:next])
  {
    _snapshot.voiceFloatBtn = next;
    if (_onHotkeyStateChanged != nil)
    {
      _onHotkeyStateChanged();
    }
  }
  else
  {
    sender.state = _snapshot.voiceFloatBtn ? NSControlStateValueOn : NSControlStateValueOff;
  }
}

- (void)onToggleVoiceKeyInterrupt:(NSSwitch *)sender
{
  BOOL next = (sender.state == NSControlStateValueOn);
  yw_mac_set_voice_key_interrupt_enabled(next);
}

- (void)onToggleHotwords:(id)sender
{
  (void)sender;
  _hotwordDrawerOpen = !_hotwordDrawerOpen;
  [_contentVC rebuildUI];
}

- (void)onAddHotword:(id)sender
{
  (void)sender;
  NSString *w = [[_contentVC currentHotwordInputText]
      stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
  if (w.length == 0)
  {
    return;
  }
  int32_t st = 0;
  if ([_client upsertHotword:w outStatus:&st])
  {
    [_contentVC clearHotwordInput];
    NSArray<NSString *> *words = nil;
    if ([_client fetchHotwordList:&words outAutoCnt:NULL] && words != nil)
    {
      _hotwords = words;
    }
    [_contentVC rebuildUI];
  }
}

- (void)onDeleteHotword:(NSButton *)sender
{
  NSInteger idx = sender.tag;
  if (idx < 0 || (NSUInteger)idx >= _hotwords.count)
  {
    return;
  }
  NSString *w = _hotwords[(NSUInteger)idx];
  if ([_client deleteHotword:w])
  {
    NSArray<NSString *> *words = nil;
    if ([_client fetchHotwordList:&words outAutoCnt:NULL] && words != nil)
    {
      _hotwords = words;
    }
    [_contentVC rebuildUI];
  }
}

- (void)onToggleExpand:(id)sender
{
  (void)sender;
  [self toggleExpanded];
}

- (NSInteger)primaryAsrModelIndex
{
  for (NSUInteger i = 0u; i < _snapshot.models.count; i++)
  {
    NSString *mid = _snapshot.models[i].modelId;
    if (yw_mac_is_asr_model_id(mid))
    {
      return (NSInteger)i;
    }
  }
  return -1;
}

- (NSString *)resolvedModelIdForTag:(NSInteger)idx
{
  if (idx >= 0 && (NSUInteger)idx < _snapshot.models.count)
  {
    NSString *mid = _snapshot.models[(NSUInteger)idx].modelId;
    if (yw_mac_is_asr_model_id(mid))
    {
      return mid;
    }
  }
  NSInteger primaryIdx = [self primaryAsrModelIndex];
  if (primaryIdx >= 0 && (NSUInteger)primaryIdx < _snapshot.models.count)
  {
    NSString *mid = _snapshot.models[(NSUInteger)primaryIdx].modelId;
    if (yw_mac_is_asr_model_id(mid))
    {
      return mid;
    }
  }
  return @YW_SHELL_MODEL_ID_QWEN3;
}

- (void)refreshModelListAndRebuild
{
  NSArray<YWMacModelItem *> *models = nil;
  NSString *dir = nil;
  if ([_client fetchModelList:&models outModelDir:&dir])
  {
    if (models != nil)
    {
      _snapshot.models = models;
    }
    if (dir != nil)
    {
      _snapshot.modelDir = dir;
    }
  }
  [self updateStatusIcon];
  [_contentVC rebuildUI];
}

- (void)onDownloadModel:(NSButton *)sender
{
  NSString *modelId = [self resolvedModelIdForTag:sender.tag];
  if (modelId.length == 0)
  {
    return;
  }
  if ([_client downloadModel:modelId mirrorIdx:0u])
  {
    [self refreshModelListAndRebuild];
  }
}

- (void)onCancelModel:(NSButton *)sender
{
  NSString *modelId = [self resolvedModelIdForTag:sender.tag];
  if (modelId.length == 0)
  {
    return;
  }
  if ([_client cancelModelDownload:modelId])
  {
    [self refreshModelListAndRebuild];
  }
}

- (void)onDeleteModel:(NSButton *)sender
{
  NSString *modelId = [self resolvedModelIdForTag:sender.tag];
  if (!yw_mac_is_asr_model_id(modelId))
  {
    modelId = @YW_SHELL_MODEL_ID_QWEN3;
  }
  BOOL confirmed = NO;
  if (_confirmModelDeleteHandler != nil)
  {
    confirmed = _confirmModelDeleteHandler(modelId);
  }
  else
  {
    NSAlert *alert = [[NSAlert alloc] init];
    alert.alertStyle = NSAlertStyleWarning;
    alert.messageText = @"删除本地语音模型？";
    alert.informativeText =
        @"删除后将释放本地磁盘空间，离线语音识别将暂停，随时可在此重新下载。";
    [alert addButtonWithTitle:@"取消"];
    NSButton *deleteBtn = [alert addButtonWithTitle:@"删除"];
    deleteBtn.keyEquivalent = @"";
    if (@available(macOS 11.0, *))
    {
      deleteBtn.hasDestructiveAction = YES;
    }
    confirmed = ([alert runModal] == NSAlertSecondButtonReturn);
  }
  if (!confirmed)
  {
    return;
  }

  /* YW-038: 先经 YW_OP_MODEL_DELETE 触发守护进程串行卸载 ONNX 句柄（严禁传入 silero-vad，
   * 放行 DM_NOT_FOUND 不阻断磁盘白名单清理），再安全清理本地 ASR 白名单目录 */
  static NSString *const kUnloadAsrId = @YW_SHELL_MODEL_ID_QWEN3;
  (void)[_client deleteModel:kUnloadAsrId];
  if (![modelId isEqualToString:kUnloadAsrId])
  {
    (void)[_client deleteModel:modelId];
  }

  NSString *snapDir = _snapshot.modelDir;
  NSString *defDir = yw_mac_default_model_dir();
  if (snapDir.length > 0u)
  {
    (void)yw_mac_delete_local_asr_in_dir(snapDir);
  }
  if (defDir.length > 0u &&
      (snapDir.length == 0u ||
       ![[snapDir stringByExpandingTildeInPath] isEqualToString:defDir]))
  {
    (void)yw_mac_delete_local_asr_in_dir(defDir);
  }
  [self refreshModelListAndRebuild];
}

- (void)onToggleDict:(id)sender
{
  (void)sender;
  YWMacDictKind next =
      (_snapshot.dictKind == YWMacDictKindCompact) ? YWMacDictKindLarge : YWMacDictKindCompact;
  if ([_client updateDictKind:next])
  {
    _snapshot.dictKind = next;
    [_contentVC rebuildUI];
  }
}

- (void)onCycleIdleMin:(id)sender
{
  (void)sender;
  static const uint16_t s_steps[5] = {1u, 3u, 5u, 10u, 30u};
  uint16_t next = 5u;
  for (int i = 0; i < 5; i++)
  {
    if (_snapshot.idleMin < s_steps[i])
    {
      next = s_steps[i];
      break;
    }
    if (i == 4)
    {
      next = s_steps[0];
    }
  }
  if ([_client updateIdleMin:next])
  {
    _snapshot.idleMin = next;
    [_contentVC rebuildUI];
  }
}

- (void)onRefreshUpdate:(id)sender
{
  (void)sender;
  [_client checkUpdaterNow];
}

- (void)onDownloadUpdate:(id)sender
{
  (void)sender;
  [_client downloadUpdate];
}

- (void)onApplyUpdate:(id)sender
{
  (void)sender;
  [_client applyUpdate];
}

- (void)onCloseSettingsWindow:(id)sender
{
  (void)sender;
  if (_popover.isShown)
  {
    [_popover performClose:nil];
  }
  [self closeSettingsWindow];
}

- (void)onCloseAboutPanel:(id)sender
{
  (void)sender;
  [self closeAboutPanel];
}

- (void)onOpenRemoteAsr:(id)sender
{
  (void)sender;
  [self showRemoteAsrPanel];
}

- (void)onQuitApp:(id)sender
{
  (void)sender;
  [NSApp terminate:nil];
}

- (void)popoverDidClose:(NSNotification *)notification
{
  (void)notification;
  [self stopRecordingHotkey];
}

- (void)windowWillClose:(NSNotification *)notification
{
  (void)notification;
  [self stopRecordingHotkey];
}

/* ==================== YWMacUdsClientObserver 实时广播消费 ==================== */

- (void)udsClient:(YWMacUdsClient *)client
    didChangeLang:(YWMacLang)lang
         stateSeq:(uint64_t)stateSeq
      showCapsule:(BOOL)showCapsule
        sessionId:(uint64_t)sessionId
{
  (void)client;
  (void)showCapsule;
  (void)sessionId;
  _snapshot.lang = lang;
  _snapshot.stateSeq = stateSeq;
  [_contentVC rebuildUI];
}

- (void)udsClient:(YWMacUdsClient *)client didReceiveVoiceEvent:(YWMacVoiceEvent *)event
{
  (void)client;
  _snapshot.voiceState = event.state;
  [self updateStatusIcon];
}

- (void)udsClient:(YWMacUdsClient *)client didUpdateModelItem:(YWMacModelItem *)item
{
  (void)client;
  NSMutableArray<YWMacModelItem *> *list = [_snapshot.models mutableCopy];
  BOOL found = NO;
  for (NSUInteger i = 0; i < list.count; i++)
  {
    if ([list[i].modelId isEqualToString:item.modelId])
    {
      if (item.totalBytes == 0u && list[i].totalBytes > 0u)
      {
        item.totalBytes = list[i].totalBytes;
      }
      list[i] = item;
      found = YES;
      break;
    }
  }
  if (!found && item.modelId.length > 0)
  {
    [list addObject:item];
  }
  _snapshot.models = list;
  if (item.state == YWMacModelStateTampered || item.errCode == YW_ERR_MODEL_TAMPERED)
  {
    _tamperWarningText =
        [NSString stringWithFormat:@"安全拦截：%@ SHA-256 校验失败，已自动删除拒载。",
                                   item.modelId ?: @"模型"];
  }
  else if (!self.hasSecurityAlert)
  {
    _tamperWarningText = nil;
  }
  [self updateStatusIcon];
  [_contentVC rebuildUI];
}

- (void)udsClient:(YWMacUdsClient *)client didUpdateUpdaterInfo:(YWMacUpdaterInfo *)info
{
  (void)client;
  _updaterInfo = info;
  [self updateStatusIcon];
  [_contentVC rebuildUI];
}

- (void)udsClient:(YWMacUdsClient *)client didChangeConfig:(YWMacSettingsSnapshot *)snapshot
{
  (void)client;
  _snapshot.cfgVer = snapshot.cfgVer;
  _snapshot.voiceLang = snapshot.voiceLang;
  _snapshot.voiceEnabled = snapshot.voiceEnabled;
  _snapshot.voiceFloatBtn = snapshot.voiceFloatBtn;
  _snapshot.voiceMicDevice = snapshot.voiceMicDevice ?: @"";
  _snapshot.voiceHotkey = snapshot.voiceHotkey;
  _snapshot.idleMin = snapshot.idleMin;
  _snapshot.modelDir = snapshot.modelDir;
  [_contentVC rebuildUI];
}

- (void)udsClient:(YWMacUdsClient *)client
    didChangeHotwordsVer:(uint32_t)ver
             manualCount:(uint32_t)manualCount
               autoCount:(uint32_t)autoCount
{
  (void)client;
  (void)ver;
  (void)manualCount;
  (void)autoCount;
  NSArray<NSString *> *words = nil;
  if ([_client fetchHotwordList:&words outAutoCnt:NULL] && words != nil)
  {
    _hotwords = words;
    [_contentVC rebuildUI];
  }
}

- (void)udsClient:(YWMacUdsClient *)client
    didChangeDictKind:(YWMacDictKind)dictKind
              inMaint:(BOOL)inMaint
          vocabApprox:(uint32_t)vocabApprox
{
  (void)client;
  _snapshot.dictKind = dictKind;
  _snapshot.inMaint = inMaint;
  _snapshot.vocabApprox = vocabApprox;
  [_contentVC rebuildUI];
}

@end
