/**
 ******************************************************************************
 * @file    yw_mac_main.m
 * @brief   一苇 macOS 14+ IMKit 极薄外壳主入口（Yiwei.app，0 libdm/libuv/librime）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#import <Cocoa/Cocoa.h>
#import <InputMethodKit/InputMethodKit.h>

#import "yw_mac_cand_window.h"
#import "yw_mac_float_orb.h"
#import "yw_mac_icon.h"
#import "yw_mac_input_controller.h"
#import "yw_mac_popover.h"
#import "yw_mac_theme.h"
#import "yw_mac_uds_client.h"

static BOOL yw_save_view_png(NSView *view, NSSize size, NSString *path)
{
  view.frame = NSMakeRect(0.0, 0.0, size.width, size.height);
  NSBitmapImageRep *rep = [view bitmapImageRepForCachingDisplayInRect:view.bounds];
  if (rep == nil)
  {
    return NO;
  }
  [view cacheDisplayInRect:view.bounds toBitmapImageRep:rep];
  NSData *png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
  if (png == nil)
  {
    return NO;
  }
  return [png writeToFile:path atomically:YES];
}

static int yw_run_snapshot(NSString *outDir)
{
  [NSApplication sharedApplication];
  NSError *err = nil;
  [[NSFileManager defaultManager] createDirectoryAtPath:outDir
                            withIntermediateDirectories:YES
                                             attributes:nil
                                                  error:&err];

  YWMacCandidateView *candLight = [[YWMacCandidateView alloc] initWithFrame:NSZeroRect];
  candLight.forcedDarkAppearance = @NO;
  candLight.items = @[ @"一苇", @"以为", @"依偎", @"一味", @"一维", @"一位", @"遗忘" ];
  candLight.highlightedIndex = 0;
  yw_save_view_png(candLight, [candLight measureFittingSize],
                   [outDir stringByAppendingPathComponent:@"cand_light.png"]);

  YWMacCandidateView *candDark = [[YWMacCandidateView alloc] initWithFrame:NSZeroRect];
  candDark.forcedDarkAppearance = @YES;
  candDark.items = @[ @"一苇", @"以为", @"依偎", @"一味", @"一维", @"一位", @"遗忘" ];
  candDark.highlightedIndex = 0;
  yw_save_view_png(candDark, [candDark measureFittingSize],
                   [outDir stringByAppendingPathComponent:@"cand_dark.png"]);

  YWMacCandidateView *modeLight = [[YWMacCandidateView alloc] initWithFrame:NSZeroRect];
  modeLight.forcedDarkAppearance = @NO;
  modeLight.modeLabel = @"中";
  yw_save_view_png(modeLight, [modeLight measureFittingSize],
                   [outDir stringByAppendingPathComponent:@"mode_light.png"]);

  YWMacCandidateView *modeDark = [[YWMacCandidateView alloc] initWithFrame:NSZeroRect];
  modeDark.forcedDarkAppearance = @YES;
  modeDark.modeLabel = @"英";
  yw_save_view_png(modeDark, [modeDark measureFittingSize],
                   [outDir stringByAppendingPathComponent:@"mode_dark.png"]);

  return 0;
}

int main(int argc, const char *argv[])
{
  @autoreleasepool
  {
    for (int i = 1; i + 1 < argc; i++)
    {
      if (strcmp(argv[i], "--snapshot") == 0)
      {
        NSString *dir = [NSString stringWithUTF8String:argv[i + 1]];
        return yw_run_snapshot(dir);
      }
    }

    NSApplication *app = [NSApplication sharedApplication];
    NSBundle *mainBundle = [NSBundle mainBundle];
    NSString *connectionName = [mainBundle objectForInfoDictionaryKey:@"InputMethodConnectionName"];
    if (connectionName.length == 0)
    {
      connectionName = @"Yiwei_1_Connection";
    }
    NSString *bundleId = mainBundle.bundleIdentifier;
    if (bundleId.length == 0)
    {
      bundleId = @"org.yiwei.inputmethod.Yiwei";
    }

    /* 保持 IMKServer 与 InputController 类在 ARC 与链接器下常驻直至应用退出 */
    (void)[YiweiInputController class];
    static IMKServer *g_imkServer = nil;
    g_imkServer = [[IMKServer alloc] initWithName:connectionName bundleIdentifier:bundleId];
    (void)g_imkServer;

    /* 启动常驻候选窗、独立底部录音胶囊与独立悬浮控台球（单图标模式默认零额外 NSStatusItem） */
    (void)[YWMacCandidateWindow sharedWindow];
    (void)[YWMacVoiceWindow sharedWindow];
    (void)[YWMacFloatOrbWindow sharedWindow];

    YWMacUdsClient *trayClient = [YWMacUdsClient sharedClient];
    trayClient.autoLaunchDaemon = YES;
    [trayClient startAsyncNotifyMonitor];
    YWMacStatusPopover *statusPopover = [YWMacStatusPopover sharedPopover];
    YWMacGlobalVoiceCoordinator *voiceCoord = [YWMacGlobalVoiceCoordinator sharedCoordinator];
    [voiceCoord startWithClient:trayClient popover:statusPopover];
    [statusPopover refreshFromDaemon];
    [voiceCoord syncHotkeyFromSnapshot:statusPopover.snapshot];
    if (trayClient.isFailOpen)
    {
      /* 首次补刷延迟必须严格大于 YW_SHELL_BACKOFF_MIN_MS (500ms)，避免命中退避窗被 O(1) 拦截；
       * 若首次空目录部署 Rime 词典超过 500ms 仍处于 Fail-Open，再越过 1000ms
       * 第二级退避窗兜底补刷一次。 */
      const int64_t firstRetryMs = (int64_t)(YW_SHELL_BACKOFF_MIN_MS + 150u);
      const int64_t fallbackRetryMs = 1800;
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, firstRetryMs * NSEC_PER_MSEC),
                     dispatch_get_main_queue(), ^{
                       [statusPopover refreshFromDaemon];
                       [voiceCoord syncHotkeyFromSnapshot:statusPopover.snapshot];
                       if (trayClient.isFailOpen)
                       {
                         dispatch_after(
                             dispatch_time(DISPATCH_TIME_NOW, fallbackRetryMs * NSEC_PER_MSEC),
                             dispatch_get_main_queue(), ^{
                               [statusPopover refreshFromDaemon];
                               [voiceCoord syncHotkeyFromSnapshot:statusPopover.snapshot];
                             });
                       }
                     });
    }

    /* 监听系统浅/深色外观切换实时刷新设置窗与图标外观 */
    [[NSDistributedNotificationCenter defaultCenter]
        addObserverForName:@"AppleInterfaceThemeChangedNotification"
                    object:nil
                     queue:[NSOperationQueue mainQueue]
                usingBlock:^(NSNotification *note) {
                  (void)note;
                  [statusPopover refreshAppearance];
                }];

    [app run];
  }
  return 0;
}
