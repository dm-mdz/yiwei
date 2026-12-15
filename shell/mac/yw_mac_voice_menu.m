/**
 ******************************************************************************
 * @file    yw_mac_voice_menu.m
 * @brief   语音浮条与悬浮控台球共用的右键菜单、小工具与语音设置分组菜单，以及
 *          Yiwei.app -> YiweiTools.app 零权限越界截图桥接实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#import "yw_mac_voice_menu.h"
#import "yw_mac_popover.h"
#import "yw_mac_remote_asr.h"
#include "yw_err.h"
#include "yw_shell_p1.h"
#include <dm/errno.h>
#import <objc/runtime.h>
#include <os/lock.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <unistd.h>

static char kYWMacVoiceMenuHandlerAssocKey = 0;

static NSString *const kYWMacToolsBundleId = @"org.yiwei.tools.YiweiTools";
static const uint32_t kYWMacToolsCaptureDefaultRetryMs = 150u;
static const uint32_t kYWMacToolsCaptureDefaultMaxRetries = 15u;

static os_unfair_lock g_ywToolsTestLock = OS_UNFAIR_LOCK_INIT;
static YWMacToolsCaptureProbeHandler g_ywToolsTestProbe = nil;
static YWMacToolsAppLaunchHandler g_ywToolsTestLaunch = nil;
static uint32_t g_ywToolsTestRetryMs = 0u;
static uint32_t g_ywToolsTestMaxRetries = 0u;
static NSString *g_ywToolsTestConfigPath = nil;
static atomic_bool g_ywToolsCaptureBusy = ATOMIC_VAR_INIT(false);

@interface YWMacVoiceMenuHandler : NSObject

@property(nonatomic, copy, nullable) void (^onTriggerCapture)(void);
@property(nonatomic, copy, nullable) void (^onSelectVoiceLang)(YWMacVoiceLang lang);
@property(nonatomic, copy, nullable) void (^onSelectMicDevice)(NSString *deviceName);
@property(nonatomic, copy, nullable) void (^onSelectLocalAsrModel)(NSString *modelToken);
@property(nonatomic, copy, nullable) void (^onSelectRemoteAsr)(void);
@property(nonatomic, copy, nullable) void (^onOpenRemoteAsrConfig)(void);
@property(nonatomic, copy, nullable) void (^onOpenSettings)(void);
@property(nonatomic, copy, nullable) void (^onExtraAction)(void);

- (void)onMenuTriggerCapture:(NSMenuItem *)item;
- (void)onMenuSelectLang:(NSMenuItem *)item;
- (void)onMenuSelectMic:(NSMenuItem *)item;
- (void)onMenuSelectLocalAsrModel:(NSMenuItem *)item;
- (void)onMenuSelectRemoteAsr:(NSMenuItem *)item;
- (void)onMenuOpenRemoteAsrConfig:(NSMenuItem *)item;
- (void)onMenuOpenSettings:(NSMenuItem *)item;
- (void)onMenuExtraAction:(NSMenuItem *)item;

@end

@implementation YWMacVoiceMenuHandler

- (void)onMenuTriggerCapture:(NSMenuItem *)item
{
  (void)item;
  if (_onTriggerCapture != nil)
  {
    _onTriggerCapture();
  }
}

- (void)onMenuSelectLang:(NSMenuItem *)item
{
  if (_onSelectVoiceLang != nil)
  {
    _onSelectVoiceLang((YWMacVoiceLang)item.tag);
  }
}

- (void)onMenuSelectMic:(NSMenuItem *)item
{
  if (_onSelectMicDevice != nil)
  {
    NSString *dev = [item.representedObject isKindOfClass:[NSString class]]
                        ? (NSString *)item.representedObject
                        : @"";
    _onSelectMicDevice(dev);
  }
}

- (void)onMenuSelectLocalAsrModel:(NSMenuItem *)item
{
  if (_onSelectLocalAsrModel != nil)
  {
    NSString *tok = [item.representedObject isKindOfClass:[NSString class]]
                        ? (NSString *)item.representedObject
                        : @"";
    _onSelectLocalAsrModel(tok);
  }
}

- (void)onMenuSelectRemoteAsr:(NSMenuItem *)item
{
  (void)item;
  if (_onSelectRemoteAsr != nil)
  {
    _onSelectRemoteAsr();
  }
}

- (void)onMenuOpenRemoteAsrConfig:(NSMenuItem *)item
{
  (void)item;
  if (_onOpenRemoteAsrConfig != nil)
  {
    _onOpenRemoteAsrConfig();
  }
}

- (void)onMenuOpenSettings:(NSMenuItem *)item
{
  (void)item;
  if (_onOpenSettings != nil)
  {
    _onOpenSettings();
  }
}

- (void)onMenuExtraAction:(NSMenuItem *)item
{
  (void)item;
  if (_onExtraAction != nil)
  {
    _onExtraAction();
  }
}

@end

@implementation YWMacVoiceMenuConfig

- (instancetype)init
{
  self = [super init];
  if (self != nil)
  {
    _title = @"语音设置";
    _voiceLang = YWMacVoiceLangAuto;
  }
  return self;
}

@end

@implementation YWMacToolboxMenuConfig

- (instancetype)init
{
  self = [super init];
  if (self != nil)
  {
    _voiceLang = YWMacVoiceLangAuto;
    _voiceMicDevice = @"";
    _asrModel = @"";
  }
  return self;
}

@end

static NSMenuItem *yw_mac_menu_section_header(NSString *title)
{
  if (@available(macOS 14.0, *))
  {
    NSMenuItem *hdr = [NSMenuItem sectionHeaderWithTitle:title];
    hdr.enabled = NO;
    return hdr;
  }
  NSMenuItem *hdr = [[NSMenuItem alloc] initWithTitle:title action:nil keyEquivalent:@""];
  hdr.enabled = NO;
  return hdr;
}

static void yw_mac_voice_menu_populate_mic_items(
    NSMenu *micMenu, NSString *_Nullable currentMicDevice,
    NSArray<YWMacAudioDevice *> * (^_Nullable fetchDevices)(void), YWMacVoiceMenuHandler *handler)
{
  micMenu.autoenablesItems = NO;

  NSString *curMic = currentMicDevice ?: @"";
  NSMenuItem *autoItem = [[NSMenuItem alloc] initWithTitle:@"自动（跟随系统）"
                                                    action:@selector(onMenuSelectMic:)
                                             keyEquivalent:@""];
  autoItem.target = handler;
  autoItem.representedObject = @"";
  autoItem.state = (curMic.length == 0u) ? NSControlStateValueOn : NSControlStateValueOff;
  [micMenu addItem:autoItem];

  NSArray<YWMacAudioDevice *> *devs = (fetchDevices != nil) ? fetchDevices() : @[];
  BOOL foundCur = (curMic.length == 0u);
  for (YWMacAudioDevice *d in devs)
  {
    if (d.name.length == 0u)
    {
      continue;
    }
    NSString *title = d.isDefault ? [NSString stringWithFormat:@"%@（默认）", d.name] : d.name;
    NSMenuItem *di = [[NSMenuItem alloc] initWithTitle:title
                                                action:@selector(onMenuSelectMic:)
                                         keyEquivalent:@""];
    di.target = handler;
    di.representedObject = d.name;
    BOOL isCur = [d.name isEqualToString:curMic];
    if (isCur)
    {
      foundCur = YES;
    }
    di.state = isCur ? NSControlStateValueOn : NSControlStateValueOff;
    [micMenu addItem:di];
  }
  if (!foundCur && curMic.length > 0u)
  {
    NSMenuItem *offItem =
        [[NSMenuItem alloc] initWithTitle:[NSString stringWithFormat:@"%@（未连接）", curMic]
                                   action:@selector(onMenuSelectMic:)
                            keyEquivalent:@""];
    offItem.target = handler;
    offItem.representedObject = curMic;
    offItem.state = NSControlStateValueOn;
    [micMenu addItem:offItem];
  }
}

static void yw_mac_voice_menu_populate_lang_items(NSMenu *langMenu, YWMacVoiceLang voiceLang,
                                                  YWMacVoiceMenuHandler *handler)
{
  langMenu.autoenablesItems = NO;
  static const YWMacVoiceLang kLangs[3] = {YWMacVoiceLangAuto, YWMacVoiceLangZH, YWMacVoiceLangEN};
  NSString *const kTitles[3] = {@"中英自动", @"仅中文", @"仅英文"};
  for (NSUInteger i = 0u; i < 3u; i++)
  {
    NSMenuItem *it = [[NSMenuItem alloc] initWithTitle:kTitles[i]
                                                action:@selector(onMenuSelectLang:)
                                         keyEquivalent:@""];
    it.target = handler;
    it.tag = (NSInteger)kLangs[i];
    it.state = (voiceLang == kLangs[i]) ? NSControlStateValueOn : NSControlStateValueOff;
    [langMenu addItem:it];
  }
}

static void yw_mac_apply_cap_hotkey_to_item(NSMenuItem *item, NSString *_Nullable rawSpec)
{
  NSString *trimmed =
      [rawSpec stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
  if (trimmed.length == 0u)
  {
    return;
  }
  NSArray<NSString *> *parts = [trimmed componentsSeparatedByString:@"+"];
  NSEventModifierFlags mods = 0;
  NSString *keyToken = nil;
  for (NSString *rawPart in parts)
  {
    NSString *p = [[rawPart
        stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]]
        lowercaseString];
    if (p.length == 0u)
    {
      continue;
    }
    if ([p isEqualToString:@"ctrl"] || [p isEqualToString:@"control"])
    {
      mods |= NSEventModifierFlagControl;
    }
    else if ([p isEqualToString:@"shift"])
    {
      mods |= NSEventModifierFlagShift;
    }
    else if ([p isEqualToString:@"alt"] || [p isEqualToString:@"opt"] ||
             [p isEqualToString:@"option"])
    {
      mods |= NSEventModifierFlagOption;
    }
    else if ([p isEqualToString:@"cmd"] || [p isEqualToString:@"command"] ||
             [p isEqualToString:@"meta"] || [p isEqualToString:@"super"])
    {
      mods |= NSEventModifierFlagCommand;
    }
    else if (keyToken == nil)
    {
      keyToken = p;
    }
    else
    {
      keyToken = nil;
      break;
    }
  }
  if (mods != 0 && keyToken.length == 1u)
  {
    unichar ch = [keyToken characterAtIndex:0];
    if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9'))
    {
      item.keyEquivalent = keyToken;
      item.keyEquivalentModifierMask = mods;
      return;
    }
  }
  item.title = [NSString stringWithFormat:@"截图（%@）", trimmed];
}

static void yw_mac_voice_menu_populate_model_items(NSMenu *modelMenu,
                                                   YWMacToolboxMenuConfig *config,
                                                   YWMacVoiceMenuHandler *handler)
{
  modelMenu.autoenablesItems = NO;

  yw_shell_asr_model_pref_et pref =
      yw_shell_p1_parse_asr_model_pref((config.asrModel != nil) ? config.asrModel.UTF8String : "");
  BOOL qwenReady = yw_mac_probe_qwen3_asr_ready(config.modelDir);
  BOOL svReady = yw_mac_probe_sensevoice_asr_ready(config.modelDir);
  BOOL remoteConfigured = NO;
  BOOL remoteEnabled = NO;
  BOOL remoteIsLan = NO;
  NSString *remoteLabel = nil;
  (void)yw_mac_remote_asr_get_menu_info(&remoteConfigured, &remoteEnabled, &remoteIsLan,
                                        &remoteLabel);
  (void)remoteIsLan;

  [modelMenu addItem:yw_mac_menu_section_header(@"本地离线模型")];

  NSMenuItem *autoItem = [[NSMenuItem alloc] initWithTitle:@"自动（默认偏好）"
                                                    action:@selector(onMenuSelectLocalAsrModel:)
                                             keyEquivalent:@""];
  autoItem.target = handler;
  autoItem.representedObject = @"";
  autoItem.enabled = YES;
  autoItem.state =
      (!remoteEnabled && pref == YW_SHELL_ASR_PREF_AUTO) ? NSControlStateValueOn : NSControlStateValueOff;
  [modelMenu addItem:autoItem];

  NSMenuItem *qwenItem =
      [[NSMenuItem alloc] initWithTitle:qwenReady ? @"Qwen3-ASR（高精度）" : @"Qwen3-ASR（未下载）"
                                 action:@selector(onMenuSelectLocalAsrModel:)
                          keyEquivalent:@""];
  qwenItem.target = handler;
  qwenItem.representedObject = @"qwen3";
  qwenItem.enabled = qwenReady;
  qwenItem.state = (!remoteEnabled && pref == YW_SHELL_ASR_PREF_QWEN3) ? NSControlStateValueOn
                                                                       : NSControlStateValueOff;
  [modelMenu addItem:qwenItem];

  NSMenuItem *svItem = [[NSMenuItem alloc]
      initWithTitle:svReady ? @"SenseVoice v2（快速轻量）" : @"SenseVoice v2（未下载）"
             action:@selector(onMenuSelectLocalAsrModel:)
      keyEquivalent:@""];
  svItem.target = handler;
  svItem.representedObject = @"sensevoice";
  svItem.enabled = svReady;
  svItem.state = (!remoteEnabled && pref == YW_SHELL_ASR_PREF_SENSEVOICE) ? NSControlStateValueOn
                                                                          : NSControlStateValueOff;
  [modelMenu addItem:svItem];

  [modelMenu addItem:[NSMenuItem separatorItem]];
  [modelMenu addItem:yw_mac_menu_section_header(@"远端 / 局域网语音服务")];

  if (remoteConfigured && remoteLabel.length > 0u)
  {
    NSMenuItem *remoteItem = [[NSMenuItem alloc] initWithTitle:remoteLabel
                                                        action:@selector(onMenuSelectRemoteAsr:)
                                                 keyEquivalent:@""];
    remoteItem.target = handler;
    remoteItem.enabled = YES;
    remoteItem.state = remoteEnabled ? NSControlStateValueOn : NSControlStateValueOff;
    [modelMenu addItem:remoteItem];
  }
  else
  {
    NSMenuItem *cfgRemoteItem =
        [[NSMenuItem alloc] initWithTitle:@"配置远端语音服务…"
                                   action:@selector(onMenuOpenRemoteAsrConfig:)
                            keyEquivalent:@""];
    cfgRemoteItem.target = handler;
    cfgRemoteItem.enabled = YES;
    cfgRemoteItem.state = NSControlStateValueOff;
    [modelMenu addItem:cfgRemoteItem];
  }

  [modelMenu addItem:[NSMenuItem separatorItem]];
  NSMenuItem *manageItem = [[NSMenuItem alloc] initWithTitle:@"管理模型与远端配置…"
                                                      action:@selector(onMenuOpenSettings:)
                                               keyEquivalent:@""];
  manageItem.target = handler;
  manageItem.enabled = YES;
  [modelMenu addItem:manageItem];
}

NSMenu *yw_mac_voice_menu_build_context_menu(YWMacVoiceMenuConfig *config)
{
  NSString *menuTitle = (config.title.length > 0u) ? config.title : @"语音设置";
  NSMenu *menu = [[NSMenu alloc] initWithTitle:menuTitle];
  menu.autoenablesItems = NO;

  YWMacVoiceMenuHandler *handler = [[YWMacVoiceMenuHandler alloc] init];
  handler.onSelectVoiceLang = config.onSelectVoiceLang;
  handler.onSelectMicDevice = config.onSelectMicDevice;
  handler.onExtraAction = config.onExtraAction;
  objc_setAssociatedObject(menu, &kYWMacVoiceMenuHandlerAssocKey, handler,
                           OBJC_ASSOCIATION_RETAIN_NONATOMIC);

  yw_mac_voice_menu_populate_lang_items(menu, config.voiceLang, handler);

  if (config.includeMicSubmenu)
  {
    [menu addItem:[NSMenuItem separatorItem]];
    NSMenuItem *micRoot = [[NSMenuItem alloc] initWithTitle:@"麦克风" action:nil keyEquivalent:@""];
    NSMenu *micSub = [[NSMenu alloc] initWithTitle:@"麦克风"];
    yw_mac_voice_menu_populate_mic_items(micSub, config.voiceMicDevice, config.onFetchAudioDevices,
                                         handler);
    micRoot.submenu = micSub;
    [menu addItem:micRoot];
  }

  if (config.extraActionTitle.length > 0u && config.onExtraAction != nil)
  {
    [menu addItem:[NSMenuItem separatorItem]];
    NSMenuItem *extraItem = [[NSMenuItem alloc] initWithTitle:config.extraActionTitle
                                                       action:@selector(onMenuExtraAction:)
                                                keyEquivalent:@""];
    extraItem.target = handler;
    [menu addItem:extraItem];
  }

  return menu;
}

NSMenu *yw_mac_voice_menu_build_toolbox_menu(YWMacToolboxMenuConfig *config)
{
  YWMacToolboxMenuConfig *cfg = config ?: [[YWMacToolboxMenuConfig alloc] init];
  NSMenu *menu = [[NSMenu alloc] initWithTitle:@"快捷小工具与语音设置"];
  menu.autoenablesItems = NO;

  YWMacVoiceMenuHandler *handler = [[YWMacVoiceMenuHandler alloc] init];
  handler.onTriggerCapture = cfg.onTriggerCapture;
  handler.onSelectMicDevice = cfg.onSelectMicDevice;
  handler.onSelectLocalAsrModel = cfg.onSelectLocalAsrModel;
  handler.onSelectRemoteAsr = cfg.onSelectRemoteAsr;
  handler.onOpenRemoteAsrConfig = cfg.onOpenRemoteAsrConfig;
  handler.onOpenSettings = cfg.onOpenSettings;
  handler.onSelectVoiceLang = cfg.onSelectVoiceLang;
  objc_setAssociatedObject(menu, &kYWMacVoiceMenuHandlerAssocKey, handler,
                           OBJC_ASSOCIATION_RETAIN_NONATOMIC);

  /* 分组一：快捷工具 */
  [menu addItem:yw_mac_menu_section_header(@"快捷工具")];

  NSMenuItem *capItem = [[NSMenuItem alloc] initWithTitle:@"截图"
                                                   action:@selector(onMenuTriggerCapture:)
                                            keyEquivalent:@""];
  capItem.target = handler;
  capItem.enabled = YES;
  NSString *hkRaw = (cfg.capHotkeyRaw.length > 0u) ? cfg.capHotkeyRaw : yw_mac_read_capture_hotkey_raw();
  yw_mac_apply_cap_hotkey_to_item(capItem, hkRaw);
  [menu addItem:capItem];

  /* 分隔线 + 分组二：语音设置 */
  [menu addItem:[NSMenuItem separatorItem]];
  [menu addItem:yw_mac_menu_section_header(@"语音设置")];

  NSMenuItem *micRoot = [[NSMenuItem alloc] initWithTitle:@"输入麦克风" action:nil keyEquivalent:@""];
  NSMenu *micSub = [[NSMenu alloc] initWithTitle:@"输入麦克风"];
  yw_mac_voice_menu_populate_mic_items(micSub, cfg.voiceMicDevice, cfg.onFetchAudioDevices, handler);
  micRoot.submenu = micSub;
  [menu addItem:micRoot];

  NSMenuItem *modelRoot = [[NSMenuItem alloc] initWithTitle:@"语音模型" action:nil keyEquivalent:@""];
  NSMenu *modelSub = [[NSMenu alloc] initWithTitle:@"语音模型"];
  yw_mac_voice_menu_populate_model_items(modelSub, cfg, handler);
  modelRoot.submenu = modelSub;
  [menu addItem:modelRoot];

  NSMenuItem *langRoot = [[NSMenuItem alloc] initWithTitle:@"识别语种" action:nil keyEquivalent:@""];
  NSMenu *langSub = [[NSMenu alloc] initWithTitle:@"识别语种"];
  yw_mac_voice_menu_populate_lang_items(langSub, cfg.voiceLang, handler);
  langRoot.submenu = langSub;
  [menu addItem:langRoot];

  return menu;
}

/* ==================== tools_config.json 热键只读读取与 P1->P2 截图桥接 ==================== */

NSString *yw_mac_read_capture_hotkey_raw(void)
{
  NSString *path = nil;
  os_unfair_lock_lock(&g_ywToolsTestLock);
  path = [g_ywToolsTestConfigPath copy];
  os_unfair_lock_unlock(&g_ywToolsTestLock);

  if (path.length == 0u)
  {
    NSString *base = [NSHomeDirectory()
        stringByAppendingPathComponent:@"Library/Application Support/Yiwei"];
    path = [base stringByAppendingPathComponent:@"tools_config.json"];
  }
  NSData *data = [NSData dataWithContentsOfFile:path];
  if (data == nil || data.length == 0u || data.length > 65536u)
  {
    return @"shift+ctrl+a";
  }
  id obj = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
  if (![obj isKindOfClass:[NSDictionary class]])
  {
    return @"shift+ctrl+a";
  }
  id val = ((NSDictionary *)obj)[@"cap_hotkey"];
  if (![val isKindOfClass:[NSString class]])
  {
    return @"shift+ctrl+a";
  }
  NSString *hk = [(NSString *)val
      stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
  if (hk.length == 0u || hk.length > 64u)
  {
    return @"shift+ctrl+a";
  }
  return hk;
}

static dispatch_queue_t yw_mac_tools_capture_queue(void)
{
  static dispatch_queue_t s_q = nil;
  static dispatch_once_t s_once;
  dispatch_once(&s_once, ^{
    s_q = dispatch_queue_create("org.yiwei.mac.tools_capture_bridge", DISPATCH_QUEUE_SERIAL);
  });
  return s_q;
}

static BOOL yw_mac_tools_probe_uds_once(int32_t *outStatus)
{
  if (outStatus != NULL)
  {
    *outStatus = 0;
  }
  NSString *sockPath = yw_mac_tools_ipc_endpoint();
  if (sockPath.length == 0u)
  {
    return NO;
  }
  struct stat stBuf;
  if (stat(sockPath.fileSystemRepresentation, &stBuf) != 0)
  {
    return NO;
  }
  @autoreleasepool
  {
    YWMacUdsClient *client = [[YWMacUdsClient alloc] initWithEndpoint:sockPath
                                                                 role:YW_CLIENT_ROLE_TRAY_PANEL];
    client.autoLaunchDaemon = NO;
    client.isToolsDaemon = YES;
    int32_t status = 0;
    BOOL ok = [client p2CapTriggerMode:(uint8_t)YW_CAP_MODE_SHOT outStatus:&status];
    if (outStatus != NULL)
    {
      *outStatus = status;
    }
    return ok;
  }
}

static NSURL *_Nullable yw_mac_locate_tools_app_url(void)
{
  NSMutableArray<NSURL *> *cands = [NSMutableArray arrayWithCapacity:3];
  NSURL *wsUrl =
      [[NSWorkspace sharedWorkspace] URLForApplicationWithBundleIdentifier:kYWMacToolsBundleId];
  if (wsUrl != nil)
  {
    [cands addObject:wsUrl];
  }
  NSString *userApp =
      [NSHomeDirectory() stringByAppendingPathComponent:@"Applications/YiweiTools.app"];
  [cands addObject:[NSURL fileURLWithPath:userApp]];
  [cands addObject:[NSURL fileURLWithPath:@"/Applications/YiweiTools.app"]];

  NSFileManager *fm = [NSFileManager defaultManager];
  for (NSURL *u in cands)
  {
    if (u.path.length == 0u || ![fm fileExistsAtPath:u.path])
    {
      continue;
    }
    NSBundle *b = [NSBundle bundleWithURL:u];
    if ([b.bundleIdentifier isEqualToString:kYWMacToolsBundleId])
    {
      return u;
    }
  }
  return nil;
}

static BOOL yw_mac_launch_tools_app_silently(void)
{
  NSURL *appUrl = yw_mac_locate_tools_app_url();
  if (appUrl == nil)
  {
    return NO;
  }
  NSWorkspaceOpenConfiguration *openCfg = [NSWorkspaceOpenConfiguration configuration];
  openCfg.activates = NO;
  openCfg.hides = YES;

  dispatch_semaphore_t sem = dispatch_semaphore_create(0);
  __block BOOL launched = YES;
  [[NSWorkspace sharedWorkspace]
      openApplicationAtURL:appUrl
             configuration:openCfg
         completionHandler:^(NSRunningApplication *_Nullable app, NSError *_Nullable error) {
           (void)app;
           if (error != nil)
           {
             launched = NO;
           }
           dispatch_semaphore_signal(sem);
         }];
  (void)dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(1500 * NSEC_PER_MSEC)));
  return launched;
}

static BOOL yw_mac_tools_status_is_terminal(int32_t st, NSString *_Nullable *_Nullable outMsg)
{
  if (st == DM__PERM)
  {
    if (outMsg != NULL)
    {
      *outMsg = @"截图功能未开启，请在一苇工具中开启";
    }
    return YES;
  }
  if (st == YW_ERR_CAPTURE_NO_PERM)
  {
    if (outMsg != NULL)
    {
      *outMsg = @"请先在系统设置中授予一苇工具录屏权限";
    }
    return YES;
  }
  if (st == YW_ERR_CAPTURE_BUSY)
  {
    if (outMsg != NULL)
    {
      *outMsg = nil;
    }
    return YES;
  }
  return NO;
}

void yw_mac_trigger_tools_capture_async(void (^_Nullable onNotice)(NSString *msg))
{
  if (atomic_exchange(&g_ywToolsCaptureBusy, true))
  {
    return;
  }

  YWMacToolsCaptureProbeHandler testProbe = nil;
  YWMacToolsAppLaunchHandler testLaunch = nil;
  uint32_t retryMs = kYWMacToolsCaptureDefaultRetryMs;
  uint32_t maxRetries = kYWMacToolsCaptureDefaultMaxRetries;
  os_unfair_lock_lock(&g_ywToolsTestLock);
  testProbe = [g_ywToolsTestProbe copy];
  testLaunch = [g_ywToolsTestLaunch copy];
  if (g_ywToolsTestRetryMs > 0u)
  {
    retryMs = g_ywToolsTestRetryMs;
  }
  if (g_ywToolsTestMaxRetries > 0u)
  {
    maxRetries = g_ywToolsTestMaxRetries;
  }
  os_unfair_lock_unlock(&g_ywToolsTestLock);

  void (^noticeCopy)(NSString *) = [onNotice copy];
  dispatch_async(yw_mac_tools_capture_queue(), ^{
    void (^emitNotice)(NSString *) = ^(NSString *msg) {
      if (noticeCopy != nil && msg.length > 0u)
      {
        dispatch_async(dispatch_get_main_queue(), ^{
          noticeCopy(msg);
        });
      }
    };

    BOOL (^probeOnce)(int32_t *) = ^BOOL(int32_t *outSt) {
      if (testProbe != nil)
      {
        return testProbe(outSt);
      }
      return yw_mac_tools_probe_uds_once(outSt);
    };

    /* 1. 快速路径：YiweiTools.app 已运行，直发 tools.sock */
    int32_t st = 0;
    if (probeOnce(&st))
    {
      atomic_store(&g_ywToolsCaptureBusy, false);
      return;
    }
    NSString *termMsg = nil;
    if (yw_mac_tools_status_is_terminal(st, &termMsg))
    {
      emitNotice(termMsg);
      atomic_store(&g_ywToolsCaptureBusy, false);
      return;
    }

    /* 2. 冷启路径：零抢焦静默拉起 YiweiTools.app */
    BOOL launched = (testLaunch != nil) ? testLaunch() : yw_mac_launch_tools_app_silently();
    if (!launched)
    {
      emitNotice(@"未找到「一苇工具」，请先安装 YiweiTools.app");
      atomic_store(&g_ywToolsCaptureBusy, false);
      return;
    }

    /* 3. 有界重试探测 tools.sock 就绪并触发截图 */
    for (uint32_t attempt = 0u; attempt < maxRetries; attempt++)
    {
      usleep((useconds_t)retryMs * 1000u);
      st = 0;
      if (probeOnce(&st))
      {
        atomic_store(&g_ywToolsCaptureBusy, false);
        return;
      }
      termMsg = nil;
      if (yw_mac_tools_status_is_terminal(st, &termMsg))
      {
        emitNotice(termMsg);
        atomic_store(&g_ywToolsCaptureBusy, false);
        return;
      }
    }

    emitNotice(@"拉起一苇工具超时，请重试");
    atomic_store(&g_ywToolsCaptureBusy, false);
  });
}

void yw_mac_set_tools_capture_hooks_for_testing(
    YWMacToolsCaptureProbeHandler _Nullable probeHandler,
    YWMacToolsAppLaunchHandler _Nullable launchHandler,
    uint32_t retryIntervalMs,
    uint32_t maxRetries)
{
  os_unfair_lock_lock(&g_ywToolsTestLock);
  g_ywToolsTestProbe = [probeHandler copy];
  g_ywToolsTestLaunch = [launchHandler copy];
  g_ywToolsTestRetryMs = retryIntervalMs;
  g_ywToolsTestMaxRetries = maxRetries;
  os_unfair_lock_unlock(&g_ywToolsTestLock);
}

void yw_mac_set_tools_config_path_for_testing(NSString *_Nullable path)
{
  os_unfair_lock_lock(&g_ywToolsTestLock);
  g_ywToolsTestConfigPath = [path copy];
  os_unfair_lock_unlock(&g_ywToolsTestLock);
}
