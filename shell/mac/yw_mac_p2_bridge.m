/**
 ******************************************************************************
 * @file    yw_mac_p2_bridge.m
 * @brief   macOS P2 外壳系统桥接实现（Carbon 截图热键、TransientType
 * 剪贴板、SMAppService/LaunchAgent 自启）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#import "yw_mac_p2_bridge.h"

#import <Carbon/Carbon.h>
#import <ServiceManagement/ServiceManagement.h>
#import <UserNotifications/UserNotifications.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <unistd.h>

static NSString *const kYWTransientPasteboardType = @"org.nspasteboard.TransientType";
static const NSUInteger kYWClipWireDataMax = 262105u;
static const uint32_t kYWClipFileMaxCount = 64u;
static const uint64_t kYWClipFileMaxBytes = 52428800ULL; /* 50 MB */
static const uint64_t kYWClipMonitorIntervalMs = 450u;
static NSString *const kYWLaunchAgentLabel = @"org.yiwei.tools.YiweiTools";
static NSString *const kYWLegacyLaunchAgentLabel = @"org.yiwei.tools.autostart";
static const OSType kYWCapHotKeySig = 0x59574350u; /* 'YWCP' */
static const UInt32 kYWCapHotKeyId = 1u;

static NSDictionary<NSString *, NSNumber *> *yw_cap_key_table(void)
{
  static NSDictionary<NSString *, NSNumber *> *s_map = nil;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    s_map = @{
      @"a" : @0,
      @"s" : @1,
      @"d" : @2,
      @"f" : @3,
      @"h" : @4,
      @"g" : @5,
      @"z" : @6,
      @"x" : @7,
      @"c" : @8,
      @"v" : @9,
      @"b" : @11,
      @"q" : @12,
      @"w" : @13,
      @"e" : @14,
      @"r" : @15,
      @"y" : @16,
      @"t" : @17,
      @"1" : @18,
      @"2" : @19,
      @"3" : @20,
      @"4" : @21,
      @"6" : @22,
      @"5" : @23,
      @"9" : @25,
      @"7" : @26,
      @"8" : @28,
      @"0" : @29,
      @"o" : @31,
      @"u" : @32,
      @"i" : @34,
      @"p" : @35,
      @"l" : @37,
      @"j" : @38,
      @"k" : @40,
      @"n" : @45,
      @"m" : @46
    };
  });
  return s_map;
}

NSString *yw_mac_cap_hotkey_display(NSString *spec)
{
  if (spec.length == 0)
  {
    return @"⇧⌃A";
  }
  NSArray<NSString *> *parts = [[spec lowercaseString] componentsSeparatedByString:@"+"];
  NSMutableString *out = [NSMutableString string];
  for (NSString *raw in parts)
  {
    NSString *p = [raw stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    if ([p isEqualToString:@"shift"])
    {
      [out appendString:@"⇧"];
    }
    else if ([p isEqualToString:@"ctrl"] || [p isEqualToString:@"control"])
    {
      [out appendString:@"⌃"];
    }
    else if ([p isEqualToString:@"alt"] || [p isEqualToString:@"option"] ||
             [p isEqualToString:@"opt"])
    {
      [out appendString:@"⌥"];
    }
    else if ([p isEqualToString:@"cmd"] || [p isEqualToString:@"command"])
    {
      [out appendString:@"⌘"];
    }
    else if (p.length > 0)
    {
      [out appendString:[p uppercaseString]];
    }
  }
  return out.length > 0 ? out : @"⇧⌃A";
}

BOOL yw_mac_cap_hotkey_parse(NSString *spec, uint32_t *outKeyCode, uint32_t *outCarbonMods)
{
  if (spec.length == 0)
  {
    return NO;
  }
  NSDictionary<NSString *, NSNumber *> *tbl = yw_cap_key_table();
  NSArray<NSString *> *parts = [[spec lowercaseString] componentsSeparatedByString:@"+"];
  uint32_t mods = 0u;
  NSNumber *keyNum = nil;
  for (NSString *raw in parts)
  {
    NSString *p = [raw stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    if ([p isEqualToString:@"shift"])
    {
      mods |= (uint32_t)shiftKey;
    }
    else if ([p isEqualToString:@"ctrl"] || [p isEqualToString:@"control"])
    {
      mods |= (uint32_t)controlKey;
    }
    else if ([p isEqualToString:@"alt"] || [p isEqualToString:@"option"] ||
             [p isEqualToString:@"opt"])
    {
      mods |= (uint32_t)optionKey;
    }
    else if ([p isEqualToString:@"cmd"] || [p isEqualToString:@"command"])
    {
      mods |= (uint32_t)cmdKey;
    }
    else if (tbl[p] != nil)
    {
      keyNum = tbl[p];
    }
  }
  if (keyNum == nil || mods == 0u)
  {
    return NO;
  }
  if (outKeyCode != NULL)
  {
    *outKeyCode = keyNum.unsignedIntValue;
  }
  if (outCarbonMods != NULL)
  {
    *outCarbonMods = mods;
  }
  return YES;
}

NSString *yw_mac_cap_hotkey_spec_from_event(NSEvent *event, NSString **outErrHint)
{
  if (outErrHint != NULL)
  {
    *outErrHint = nil;
  }
  if (event == nil || event.type != NSEventTypeKeyDown)
  {
    return nil;
  }
  NSEventModifierFlags f = event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
  NSMutableArray<NSString *> *parts = [NSMutableArray array];
  BOOL hasNonShift = NO;
  if ((f & NSEventModifierFlagShift) != 0)
  {
    [parts addObject:@"shift"];
  }
  if ((f & NSEventModifierFlagControl) != 0)
  {
    [parts addObject:@"ctrl"];
    hasNonShift = YES;
  }
  if ((f & NSEventModifierFlagOption) != 0)
  {
    [parts addObject:@"alt"];
    hasNonShift = YES;
  }
  if ((f & NSEventModifierFlagCommand) != 0)
  {
    [parts addObject:@"cmd"];
    hasNonShift = YES;
  }
  NSDictionary<NSString *, NSNumber *> *tbl = yw_cap_key_table();
  NSString *keyName = nil;
  for (NSString *k in tbl)
  {
    if (tbl[k].unsignedShortValue == event.keyCode)
    {
      keyName = k;
      break;
    }
  }
  if (keyName == nil)
  {
    if (outErrHint != NULL)
    {
      *outErrHint = @"只能用字母或数字键，请重按";
    }
    return nil;
  }
  if (!hasNonShift)
  {
    if (outErrHint != NULL)
    {
      *outErrHint = @"要带上 ⌃、⌥ 或 ⌘，请重按";
    }
    return nil;
  }
  [parts addObject:keyName];
  return [parts componentsJoinedByString:@"+"];
}

NSString *yw_mac_local_lan_ipv4(void)
{
  struct ifaddrs *ifaddr = NULL;
  NSString *best = nil;
  if (getifaddrs(&ifaddr) == 0 && ifaddr != NULL)
  {
    for (struct ifaddrs *ifa = ifaddr; ifa != NULL; ifa = ifa->ifa_next)
    {
      if (ifa->ifa_addr == NULL || ifa->ifa_addr->sa_family != AF_INET)
      {
        continue;
      }
      if ((ifa->ifa_flags & IFF_UP) == 0 || (ifa->ifa_flags & IFF_LOOPBACK) != 0)
      {
        continue;
      }
      char buf[INET_ADDRSTRLEN] = {0};
      const struct sockaddr_in *sin = (const struct sockaddr_in *)ifa->ifa_addr;
      if (inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf)) == NULL)
      {
        continue;
      }
      NSString *ip = [NSString stringWithUTF8String:buf];
      if ([ip hasPrefix:@"169.254."])
      {
        continue;
      }
      if (ifa->ifa_name != NULL && strncmp(ifa->ifa_name, "en", 2) == 0)
      {
        best = ip;
        break;
      }
      if (best == nil)
      {
        best = ip;
      }
    }
    freeifaddrs(ifaddr);
  }
  return best ?: @"127.0.0.1";
}

/* ==================== TransientType 剪贴板快照/还原桥接（0 内容日志） ==================== */

@implementation YWMacClipBridge
{
  NSArray<NSDictionary<NSPasteboardType, NSData *> *> *_savedItems;
  BOOL _guestActive;
  NSInteger _appliedChangeCount;
  NSInteger _lastSelfChangeCount;
  NSInteger _lastPolledChangeCount;
  NSInteger _lastPushedChangeCount;
}

- (instancetype)initWithPasteboard:(NSPasteboard *)pasteboard
{
  self = [super init];
  if (self != nil)
  {
    _pasteboard = pasteboard ?: [NSPasteboard generalPasteboard];
    _appliedChangeCount = -1;
    _lastSelfChangeCount = -1;
    _lastPolledChangeCount = (_pasteboard != nil) ? _pasteboard.changeCount : -1;
    _lastPushedChangeCount = -1;
  }
  return self;
}

- (BOOL)hasSavedOwnClip
{
  return _savedItems != nil;
}

- (BOOL)guestClipActive
{
  return _guestActive;
}

- (NSInteger)appliedChangeCount
{
  return _appliedChangeCount;
}

- (void)snapshotOwnPasteboardIfNeeded
{
  if (_savedItems != nil)
  {
    return;
  }
  NSMutableArray<NSDictionary<NSPasteboardType, NSData *> *> *snap = [NSMutableArray array];
  for (NSPasteboardItem *item in _pasteboard.pasteboardItems)
  {
    NSMutableDictionary<NSPasteboardType, NSData *> *entry = [NSMutableDictionary dictionary];
    for (NSPasteboardType t in item.types)
    {
      if ([t isEqualToString:kYWTransientPasteboardType])
      {
        continue;
      }
      NSData *d = [item dataForType:t];
      if (d != nil)
      {
        entry[t] = d;
      }
    }
    if (entry.count > 0)
    {
      [snap addObject:entry];
    }
  }
  _savedItems = [snap copy];
}

- (BOOL)applyRemoteClipKind:(uint8_t)kind data:(NSData *)data
{
  if (_pasteboard == nil)
  {
    return NO;
  }
  if (kind == YW_SHARE_CLIP_CLEAR)
  {
    [self snapshotOwnPasteboardIfNeeded];
    [_pasteboard clearContents];
    _guestActive = YES;
    _appliedChangeCount = _pasteboard.changeCount;
    _lastSelfChangeCount = _appliedChangeCount;
    _lastPolledChangeCount = _appliedChangeCount;
    _lastPushedChangeCount = -1;
    return YES;
  }

  NSMutableArray<NSPasteboardItem *> *items = [NSMutableArray array];
  if (kind == YW_SHARE_CLIP_TEXT && data != nil && data.length > 0u)
  {
    NSString *txt = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    if (txt.length == 0u)
    {
      return NO;
    }
    NSPasteboardItem *item = [[NSPasteboardItem alloc] init];
    /* 必须带 org.nspasteboard.TransientType，避免污染剪贴板历史管理器 */
    [item setData:[NSData data] forType:kYWTransientPasteboardType];
    [item setString:txt forType:NSPasteboardTypeString];
    [items addObject:item];
  }
  else if (kind == YW_SHARE_CLIP_IMAGE_PATH && data != nil && data.length > 0u)
  {
    NSString *rawPath = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    NSString *path =
        [rawPath stringByTrimmingCharactersInSet:[NSCharacterSet newlineCharacterSet]];
    if (path.length == 0u || ![[NSFileManager defaultManager] fileExistsAtPath:path])
    {
      return NO;
    }
    NSData *png = [NSData dataWithContentsOfFile:path];
    if (png.length == 0u)
    {
      return NO;
    }
    NSPasteboardItem *item = [[NSPasteboardItem alloc] init];
    [item setData:[NSData data] forType:kYWTransientPasteboardType];
    [item setData:png forType:NSPasteboardTypePNG];
    [items addObject:item];
  }
  else if (kind == YW_SHARE_CLIP_FILE_PATHS && data != nil && data.length > 0u)
  {
    NSString *joined = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    if (joined.length == 0u)
    {
      return NO;
    }
    NSFileManager *fm = [NSFileManager defaultManager];
    NSCharacterSet *crSet = [NSCharacterSet characterSetWithCharactersInString:@"\r"];
    for (NSString *rawLine in [joined componentsSeparatedByString:@"\n"])
    {
      NSString *line = [rawLine stringByTrimmingCharactersInSet:crSet];
      if (line.length == 0u || ![fm fileExistsAtPath:line])
      {
        continue;
      }
      NSURL *u = [NSURL fileURLWithPath:line];
      if (u.absoluteString.length == 0u)
      {
        continue;
      }
      NSPasteboardItem *fi = [[NSPasteboardItem alloc] init];
      [fi setData:[NSData data] forType:kYWTransientPasteboardType];
      [fi setString:u.absoluteString forType:NSPasteboardTypeFileURL];
      [items addObject:fi];
    }
    if (items.count == 0u)
    {
      return NO;
    }
  }
  else
  {
    return NO;
  }

  if (items.count == 0u)
  {
    return NO;
  }
  [self snapshotOwnPasteboardIfNeeded];
  [_pasteboard clearContents];
  if (![_pasteboard writeObjects:items])
  {
    return NO;
  }
  _guestActive = YES;
  _appliedChangeCount = _pasteboard.changeCount;
  _lastSelfChangeCount = _appliedChangeCount;
  _lastPolledChangeCount = _appliedChangeCount;
  _lastPushedChangeCount = -1;
  return YES;
}

- (BOOL)collectCurrentClipKind:(uint8_t *)outKind
                       outData:(NSData **)outData
                  outFileCount:(uint32_t *)outFileCount
                 outTotalBytes:(uint64_t *)outTotalBytes
{
  if (outKind != NULL)
  {
    *outKind = 0u;
  }
  if (outData != NULL)
  {
    *outData = nil;
  }
  if (outFileCount != NULL)
  {
    *outFileCount = 0u;
  }
  if (outTotalBytes != NULL)
  {
    *outTotalBytes = 0u;
  }
  if (_pasteboard == nil)
  {
    return NO;
  }

  /* 1) 优先读取文件 URL（避免把 Finder 复制的文件当普通文件名字符串覆盖） */
  NSMutableArray<NSURL *> *fileUrls = [NSMutableArray array];
  NSArray<NSURL *> *readUrls =
      [_pasteboard readObjectsForClasses:@[ [NSURL class] ]
                                 options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
  if (readUrls.count > 0u)
  {
    [fileUrls addObjectsFromArray:readUrls];
  }
  else
  {
    for (NSPasteboardItem *item in _pasteboard.pasteboardItems)
    {
      NSString *urlStr = [item stringForType:NSPasteboardTypeFileURL];
      if (urlStr.length > 0u)
      {
        NSURL *u = [NSURL URLWithString:urlStr];
        if (u != nil && u.isFileURL)
        {
          [fileUrls addObject:u];
        }
      }
    }
  }

  if (fileUrls.count > 0u)
  {
    if (fileUrls.count > (NSUInteger)kYWClipFileMaxCount)
    {
      return NO;
    }
    NSFileManager *fm = [NSFileManager defaultManager];
    NSMutableArray<NSString *> *paths = [NSMutableArray arrayWithCapacity:fileUrls.count];
    uint64_t totalBytes = 0u;
    for (NSURL *u in fileUrls)
    {
      if (!u.isFileURL || u.path.length == 0u)
      {
        continue;
      }
      BOOL isDir = NO;
      if (![fm fileExistsAtPath:u.path isDirectory:&isDir])
      {
        continue;
      }
      if (!isDir)
      {
        NSDictionary<NSFileAttributeKey, id> *attrs = [fm attributesOfItemAtPath:u.path error:nil];
        uint64_t fsz = [attrs fileSize];
        if ((fsz > kYWClipFileMaxBytes) || (totalBytes > (kYWClipFileMaxBytes - fsz)))
        {
          return NO;
        }
        totalBytes += fsz;
      }
      [paths addObject:u.path];
    }
    if (paths.count == 0u)
    {
      return NO;
    }
    NSString *joined = [paths componentsJoinedByString:@"\n"];
    NSData *utf8 = [joined dataUsingEncoding:NSUTF8StringEncoding];
    if (utf8.length == 0u || utf8.length > kYWClipWireDataMax)
    {
      return NO;
    }
    if (outKind != NULL)
    {
      *outKind = YW_SHARE_CLIP_FILE_PATHS;
    }
    if (outData != NULL)
    {
      *outData = utf8;
    }
    if (outFileCount != NULL)
    {
      *outFileCount = (uint32_t)paths.count;
    }
    if (outTotalBytes != NULL)
    {
      *outTotalBytes = (totalBytes > 0u) ? totalBytes : (uint64_t)utf8.length;
    }
    return YES;
  }

  /* 2) 纯文本 */
  NSString *txt = [_pasteboard stringForType:NSPasteboardTypeString];
  if (txt.length > 0u)
  {
    NSData *utf8 = [txt dataUsingEncoding:NSUTF8StringEncoding];
    if (utf8.length > 0u && utf8.length <= kYWClipWireDataMax)
    {
      if (outKind != NULL)
      {
        *outKind = YW_SHARE_CLIP_TEXT;
      }
      if (outData != NULL)
      {
        *outData = utf8;
      }
      if (outTotalBytes != NULL)
      {
        *outTotalBytes = (uint64_t)utf8.length;
      }
      return YES;
    }
  }
  return NO;
}

- (void)syncMonitorBaseline
{
  if (_pasteboard != nil)
  {
    _lastPolledChangeCount = _pasteboard.changeCount;
  }
}

- (BOOL)pollLocalClipChangeKind:(uint8_t *)outKind
                        outData:(NSData **)outData
                   outFileCount:(uint32_t *)outFileCount
                  outTotalBytes:(uint64_t *)outTotalBytes
{
  if (outKind != NULL)
  {
    *outKind = 0u;
  }
  if (outData != NULL)
  {
    *outData = nil;
  }
  if (outFileCount != NULL)
  {
    *outFileCount = 0u;
  }
  if (outTotalBytes != NULL)
  {
    *outTotalBytes = 0u;
  }
  if (_pasteboard == nil)
  {
    return NO;
  }
  NSInteger cur = _pasteboard.changeCount;
  if (cur == _lastPolledChangeCount)
  {
    return NO;
  }
  _lastPolledChangeCount = cur;
  if ((cur == _appliedChangeCount) || (cur == _lastSelfChangeCount))
  {
    return NO;
  }
  for (NSPasteboardItem *item in _pasteboard.pasteboardItems)
  {
    if ([item.types containsObject:kYWTransientPasteboardType])
    {
      return NO;
    }
  }
  BOOL ok = [self collectCurrentClipKind:outKind
                                 outData:outData
                            outFileCount:outFileCount
                           outTotalBytes:outTotalBytes];
  if (ok)
  {
    _lastPushedChangeCount = cur;
  }
  return ok;
}

- (BOOL)restoreOwnClipAndCollectBackKind:(uint8_t *)outKind
                                 outData:(NSData **)outData
                            outFileCount:(uint32_t *)outFileCount
                           outTotalBytes:(uint64_t *)outTotalBytes
{
  if (outKind != NULL)
  {
    *outKind = 0u;
  }
  if (outData != NULL)
  {
    *outData = nil;
  }
  if (outFileCount != NULL)
  {
    *outFileCount = 0u;
  }
  if (outTotalBytes != NULL)
  {
    *outTotalBytes = 0u;
  }
  BOOL changedByGuest = NO;
  NSInteger cur = (_pasteboard != nil) ? _pasteboard.changeCount : -1;
  if (_guestActive && _appliedChangeCount >= 0 && cur != _appliedChangeCount)
  {
    changedByGuest = YES;
    if (cur != _lastPushedChangeCount)
    {
      (void)[self collectCurrentClipKind:outKind
                                 outData:outData
                            outFileCount:outFileCount
                           outTotalBytes:outTotalBytes];
    }
  }

  if (_savedItems != nil && _pasteboard != nil)
  {
    [_pasteboard clearContents];
    NSMutableArray<NSPasteboardItem *> *restoreObjs = [NSMutableArray array];
    for (NSDictionary<NSPasteboardType, NSData *> *entry in _savedItems)
    {
      NSPasteboardItem *item = [[NSPasteboardItem alloc] init];
      [item setData:[NSData data] forType:kYWTransientPasteboardType];
      for (NSPasteboardType t in entry)
      {
        [item setData:entry[t] forType:t];
      }
      [restoreObjs addObject:item];
    }
    if (restoreObjs.count > 0)
    {
      [_pasteboard writeObjects:restoreObjs];
    }
    _lastSelfChangeCount = _pasteboard.changeCount;
    _lastPolledChangeCount = _lastSelfChangeCount;
  }
  _savedItems = nil;
  _guestActive = NO;
  _appliedChangeCount = -1;
  _lastPushedChangeCount = -1;
  return changedByGuest;
}

- (BOOL)restoreOwnClipAndCollectBackKind:(uint8_t *)outKind outData:(NSData **)outData
{
  return [self restoreOwnClipAndCollectBackKind:outKind
                                        outData:outData
                                   outFileCount:NULL
                                  outTotalBytes:NULL];
}

- (void)reset
{
  _savedItems = nil;
  _guestActive = NO;
  _appliedChangeCount = -1;
  _lastSelfChangeCount = -1;
  _lastPushedChangeCount = -1;
  _lastPolledChangeCount = (_pasteboard != nil) ? _pasteboard.changeCount : -1;
}

@end

/* ==================== 通知点击打开访达代理 ==================== */

@interface YWMacFileNotifyDelegate : NSObject <UNUserNotificationCenterDelegate>
+ (instancetype)sharedDelegate;
@end

@implementation YWMacFileNotifyDelegate

+ (instancetype)sharedDelegate
{
  static YWMacFileNotifyDelegate *s_del = nil;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    s_del = [[YWMacFileNotifyDelegate alloc] init];
  });
  return s_del;
}

- (void)userNotificationCenter:(UNUserNotificationCenter *)center
    didReceiveNotificationResponse:(UNNotificationResponse *)response
             withCompletionHandler:(void (^)(void))completionHandler
{
  (void)center;
  NSString *path = response.notification.request.content.userInfo[@"filePath"];
  if ([path isKindOfClass:[NSString class]] && path.length > 0)
  {
    NSURL *u = [NSURL fileURLWithPath:path];
    [[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:@[ u ]];
  }
  if (completionHandler != nil)
  {
    completionHandler();
  }
}

@end

/* ==================== Carbon 热键 / 唤醒重设 / 自启桥接 ==================== */

static __weak YWMacP2Bridge *g_activeBridge = nil;
static BOOL g_carbonHandlerInstalled = NO;

static OSStatus yw_mac_carbon_hotkey_cb(EventHandlerCallRef nextHandler, EventRef event,
                                        void *userData)
{
  (void)nextHandler;
  (void)userData;
  EventHotKeyID hkId;
  memset(&hkId, 0, sizeof(hkId));
  if (GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID, NULL, sizeof(hkId), NULL,
                        &hkId) == noErr &&
      hkId.signature == kYWCapHotKeySig && hkId.id == kYWCapHotKeyId)
  {
    YWMacP2Bridge *b = g_activeBridge;
    if (b != nil && b.onCaptureHotkeyFired != nil)
    {
      dispatch_async(dispatch_get_main_queue(), ^{
        if (b.onCaptureHotkeyFired != nil)
        {
          b.onCaptureHotkeyFired();
        }
      });
    }
  }
  return noErr;
}

@implementation YWMacP2Bridge
{
  EventHotKeyRef _hotKeyRef;
  id _wakeObserver;
  dispatch_source_t _clipMonitorTimer;
  void (^_clipMonitorHandler)(uint8_t kind, uint32_t fileCount, NSData *data, uint64_t totalBytes);
}

- (instancetype)init
{
  self = [super init];
  if (self != nil)
  {
    _clipBridge = [[YWMacClipBridge alloc] initWithPasteboard:[NSPasteboard generalPasteboard]];
    _registeredCaptureHotkeySpec = @"";
  }
  return self;
}

- (void)dealloc
{
  [self setClipMonitorEnabled:NO handler:nil];
  [self suspendCaptureHotkey];
  [self removeWakeObserver];
}

- (BOOL)captureHotkeyRegistered
{
  return _hotKeyRef != NULL;
}

- (BOOL)clipMonitorActive
{
  return _clipMonitorTimer != nil;
}

- (void)setClipMonitorEnabled:(BOOL)enabled
                      handler:(void (^)(uint8_t kind, uint32_t fileCount, NSData *data,
                                      uint64_t totalBytes))handler
{
  if (!enabled)
  {
    if (_clipMonitorTimer != nil)
    {
      dispatch_source_cancel(_clipMonitorTimer);
      _clipMonitorTimer = nil;
    }
    _clipMonitorHandler = nil;
    return;
  }
  _clipMonitorHandler = [handler copy];
  if (_clipMonitorTimer != nil)
  {
    return;
  }
  [_clipBridge syncMonitorBaseline];
  dispatch_source_t timer =
      dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
  if (timer == nil)
  {
    return;
  }
  uint64_t intervalNs = kYWClipMonitorIntervalMs * NSEC_PER_MSEC;
  dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, (int64_t)intervalNs),
                            intervalNs, 50u * NSEC_PER_MSEC);
  __weak YWMacP2Bridge *weakSelf = self;
  dispatch_source_set_event_handler(timer, ^{
    YWMacP2Bridge *s = weakSelf;
    if (s == nil || s->_clipMonitorHandler == nil)
    {
      return;
    }
    uint8_t kind = 0u;
    uint32_t fileCount = 0u;
    uint64_t totalBytes = 0u;
    NSData *data = nil;
    if ([s->_clipBridge pollLocalClipChangeKind:&kind
                                        outData:&data
                                   outFileCount:&fileCount
                                  outTotalBytes:&totalBytes] &&
        kind != 0u && data.length > 0u)
    {
      s->_clipMonitorHandler(kind, fileCount, data, totalBytes);
    }
  });
  _clipMonitorTimer = timer;
  dispatch_resume(timer);
}

- (void)suspendCaptureHotkey
{
  if (_hotKeyRef != NULL)
  {
    UnregisterEventHotKey(_hotKeyRef);
    _hotKeyRef = NULL;
  }
}

- (BOOL)applyCaptureHotkeySpec:(NSString *)spec enabled:(BOOL)enabled
{
  [self suspendCaptureHotkey];
  _registeredCaptureHotkeySpec = spec ?: @"";
  if (!enabled)
  {
    return YES;
  }
  uint32_t kc = 0u, mods = 0u;
  if (!yw_mac_cap_hotkey_parse(spec, &kc, &mods))
  {
    return NO;
  }
  if (!g_carbonHandlerInstalled)
  {
    EventTypeSpec evSpec = {kEventClassKeyboard, kEventHotKeyPressed};
    InstallEventHandler(GetApplicationEventTarget(), yw_mac_carbon_hotkey_cb, 1, &evSpec, NULL,
                        NULL);
    g_carbonHandlerInstalled = YES;
  }
  g_activeBridge = self;
  EventHotKeyID hkId = {kYWCapHotKeySig, kYWCapHotKeyId};
  OSStatus st = RegisterEventHotKey(kc, mods, hkId, GetApplicationEventTarget(), 0, &_hotKeyRef);
  if (st != noErr)
  {
    _hotKeyRef = NULL;
    return NO;
  }
  return YES;
}

- (void)installWakeObserverWithClient:(YWMacUdsClient *)client
                        enabledLookup:(BOOL (^)(void))enabledLookup
{
  [self removeWakeObserver];
  NSNotificationCenter *nc = [[NSWorkspace sharedWorkspace] notificationCenter];
  __weak YWMacUdsClient *weakClient = client;
  _wakeObserver = [nc addObserverForName:NSWorkspaceDidWakeNotification
                                  object:nil
                                   queue:[NSOperationQueue mainQueue]
                              usingBlock:^(NSNotification *note) {
                                (void)note;
                                if (enabledLookup != nil && enabledLookup())
                                {
                                  /* 睡眠唤醒 5 秒后重设 CapsLock 不延迟（避开 HID 重枚举覆盖） */
                                  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC),
                                                 dispatch_get_main_queue(), ^{
                                                   if (enabledLookup())
                                                   {
                                                     [weakClient p2SysSetCapsNoDelay:YES];
                                                   }
                                                 });
                                }
                              }];
}

- (void)removeWakeObserver
{
  if (_wakeObserver != nil)
  {
    [[[NSWorkspace sharedWorkspace] notificationCenter] removeObserver:_wakeObserver];
    _wakeObserver = nil;
  }
}

/* ---- LaunchAgents plist 单一规范自启通道（不调用 launchctl bootstrap，防双实例拉起） ---- */

+ (NSString *)launchAgentPlistPath
{
  NSString *dir = [NSHomeDirectory() stringByAppendingPathComponent:@"Library/LaunchAgents"];
  return [dir
      stringByAppendingPathComponent:[NSString stringWithFormat:@"%@.plist", kYWLaunchAgentLabel]];
}

+ (NSString *)legacyLaunchAgentPlistPath
{
  NSString *dir = [NSHomeDirectory() stringByAppendingPathComponent:@"Library/LaunchAgents"];
  return [dir stringByAppendingPathComponent:[NSString stringWithFormat:@"%@.plist",
                                                                        kYWLegacyLaunchAgentLabel]];
}

+ (void)unregisterSmAppServiceIfPresent
{
  if (@available(macOS 13.0, *))
  {
    if ([NSBundle mainBundle].bundleIdentifier.length > 0 &&
        [[NSBundle mainBundle].bundlePath hasSuffix:@".app"])
    {
      SMAppService *svc = [SMAppService mainAppService];
      if (svc.status == SMAppServiceStatusEnabled)
      {
        NSError *err = nil;
        (void)[svc unregisterAndReturnError:&err];
      }
    }
  }
}

+ (void)removeLegacyLaunchAgent
{
  NSFileManager *fm = [NSFileManager defaultManager];
  [fm removeItemAtPath:[self launchAgentPlistPath] error:nil];
  [fm removeItemAtPath:[self legacyLaunchAgentPlistPath] error:nil];
}

+ (BOOL)installLaunchAgentFallback
{
  NSString *plist = [self launchAgentPlistPath];
  NSString *dir = [plist stringByDeletingLastPathComponent];
  NSFileManager *fm = [NSFileManager defaultManager];
  [fm createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
  NSString *binPath = [NSBundle mainBundle].executablePath;
  if (binPath.length == 0 || ![binPath hasSuffix:@"/YiweiTools.app/Contents/MacOS/YiweiTools"])
  {
    binPath = [NSHomeDirectory()
        stringByAppendingPathComponent:@"Applications/YiweiTools.app/Contents/MacOS/YiweiTools"];
  }
  NSDictionary *dict = @{
    @"Label" : kYWLaunchAgentLabel,
    @"ProgramArguments" : @[ binPath ],
    @"RunAtLoad" : @YES,
    @"KeepAlive" : @NO
  };
  NSData *xml = [NSPropertyListSerialization dataWithPropertyList:dict
                                                           format:NSPropertyListXMLFormat_v1_0
                                                          options:0
                                                            error:nil];
  if (xml == nil || ![xml writeToFile:plist atomically:YES])
  {
    return NO;
  }
  [fm setAttributes:@{NSFilePosixPermissions : @(0644)} ofItemAtPath:plist error:nil];
  [fm removeItemAtPath:[self legacyLaunchAgentPlistPath] error:nil];
  return YES;
}

+ (BOOL)isAutostartEnabled
{
  return [[NSFileManager defaultManager] fileExistsAtPath:[self launchAgentPlistPath]];
}

+ (BOOL)setAutostartEnabled:(BOOL)enabled outErrorMsg:(NSString **)outErrorMsg
{
  if (outErrorMsg != NULL)
  {
    *outErrorMsg = nil;
  }
  [self unregisterSmAppServiceIfPresent];
  if (enabled)
  {
    if ([self installLaunchAgentFallback])
    {
      return YES;
    }
    if (outErrorMsg != NULL)
    {
      *outErrorMsg = @"写入 LaunchAgents 自启配置失败";
    }
    return NO;
  }
  else
  {
    [self removeLegacyLaunchAgent];
    return YES;
  }
}

+ (void)postFileReceivedNotificationWithTitle:(NSString *)title filePath:(NSString *)path
{
  if ([NSBundle mainBundle].bundleIdentifier.length == 0 ||
      ![[NSBundle mainBundle].bundlePath hasSuffix:@".app"])
  {
    return;
  }
  UNUserNotificationCenter *nc = [UNUserNotificationCenter currentNotificationCenter];
  nc.delegate = [YWMacFileNotifyDelegate sharedDelegate];
  [nc requestAuthorizationWithOptions:(UNAuthorizationOptionAlert | UNAuthorizationOptionSound)
                    completionHandler:^(BOOL granted, NSError *err) {
                      (void)err;
                      if (!granted)
                      {
                        return;
                      }
                      UNMutableNotificationContent *c = [[UNMutableNotificationContent alloc] init];
                      c.title = @"收到文件";
                      c.body = title.length > 0 ? title : @"已保存到接收文件夹";
                      if (path.length > 0)
                      {
                        c.userInfo = @{@"filePath" : path};
                      }
                      UNNotificationRequest *req =
                          [UNNotificationRequest requestWithIdentifier:[NSUUID UUID].UUIDString
                                                               content:c
                                                               trigger:nil];
                      [nc addNotificationRequest:req withCompletionHandler:nil];
                    }];
}

@end
