/**
 ******************************************************************************
 * @file    yw_mac_voice_menu.m
 * @brief   语音浮条与悬浮控台球共用的「语种勾选 + 麦克风设备子菜单」构建实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#import "yw_mac_voice_menu.h"
#import <objc/runtime.h>

static char kYWMacVoiceMenuHandlerAssocKey = 0;

@interface YWMacVoiceMenuHandler : NSObject

@property(nonatomic, copy, nullable) void (^onSelectVoiceLang)(YWMacVoiceLang lang);
@property(nonatomic, copy, nullable) void (^onSelectMicDevice)(NSString *deviceName);
@property(nonatomic, copy, nullable) void (^onExtraAction)(void);

- (void)onMenuSelectLang:(NSMenuItem *)item;
- (void)onMenuSelectMic:(NSMenuItem *)item;
- (void)onMenuExtraAction:(NSMenuItem *)item;

@end

@implementation YWMacVoiceMenuHandler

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

NSMenu *yw_mac_voice_menu_build_mic_menu(
    NSString *_Nullable currentMicDevice,
    NSArray<YWMacAudioDevice *> * (^_Nullable fetchDevices)(void),
    void (^_Nullable onSelectMic)(NSString *deviceName))
{
  NSMenu *micMenu = [[NSMenu alloc] initWithTitle:@"麦克风"];
  YWMacVoiceMenuHandler *handler = [[YWMacVoiceMenuHandler alloc] init];
  handler.onSelectMicDevice = onSelectMic;
  objc_setAssociatedObject(micMenu, &kYWMacVoiceMenuHandlerAssocKey, handler,
                           OBJC_ASSOCIATION_RETAIN_NONATOMIC);
  yw_mac_voice_menu_populate_mic_items(micMenu, currentMicDevice, fetchDevices, handler);
  return micMenu;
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

  static const YWMacVoiceLang kLangs[3] = {YWMacVoiceLangAuto, YWMacVoiceLangZH, YWMacVoiceLangEN};
  NSString *const kTitles[3] = {@"中英自动", @"仅中文", @"仅英文"};
  for (NSUInteger i = 0u; i < 3u; i++)
  {
    NSMenuItem *it = [[NSMenuItem alloc] initWithTitle:kTitles[i]
                                                action:@selector(onMenuSelectLang:)
                                         keyEquivalent:@""];
    it.target = handler;
    it.tag = (NSInteger)kLangs[i];
    it.state = (config.voiceLang == kLangs[i]) ? NSControlStateValueOn : NSControlStateValueOff;
    [menu addItem:it];
  }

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
