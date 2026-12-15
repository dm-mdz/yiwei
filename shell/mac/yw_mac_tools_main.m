/**
 ******************************************************************************
 * @file    yw_mac_tools_main.m
 * @brief   一苇工具（YiweiTools.app）独立状态栏常驻应用入口（进程内直接内嵌 P2 服务，0
 * InputMethodKit / 0 语音）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#import <ApplicationServices/ApplicationServices.h>
#import <Cocoa/Cocoa.h>

#include <dm/errno.h>
#include <signal.h>
#include <string.h>

#import "tools_svc.h"
#import "yw_mac_icon.h"
#import "yw_mac_p2_panel.h"
#import "yw_mac_theme.h"
#import "yw_mac_uds_client.h"

@interface YWMacToolsAppDelegate : NSObject <NSApplicationDelegate>
@property(nonatomic, strong) NSStatusItem *statusItem;
@property(nonatomic, strong) YWMacUdsClient *client;
@property(nonatomic, strong) YWMacUnifiedPanel *panel;
@end

@implementation YWMacToolsAppDelegate
{
  yw_tools_svc_t *_toolsSvc;
  dispatch_source_t _sigTermSrc;
  dispatch_source_t _sigIntSrc;
}

- (void)stopEmbeddedToolsService
{
  if (_client != nil)
  {
    [_client stopAsyncNotifyMonitor];
  }
  if (_toolsSvc != NULL)
  {
    yw_tools_svc_t *svc = _toolsSvc;
    _toolsSvc = NULL;
    yw_tools_svc_stop_and_destroy(svc);
  }
}

- (void)installGracefulSignalSources
{
  __weak YWMacToolsAppDelegate *weakSelf = self;
  signal(SIGTERM, SIG_IGN);
  _sigTermSrc =
      dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGTERM, 0, dispatch_get_main_queue());
  if (_sigTermSrc != nil)
  {
    dispatch_source_set_event_handler(_sigTermSrc, ^{
      YWMacToolsAppDelegate *s = weakSelf;
      if (s != nil)
      {
        [s.panel hidePanel];
        [s stopEmbeddedToolsService];
      }
      [NSApp terminate:nil];
    });
    dispatch_resume(_sigTermSrc);
  }

  signal(SIGINT, SIG_IGN);
  _sigIntSrc =
      dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGINT, 0, dispatch_get_main_queue());
  if (_sigIntSrc != nil)
  {
    dispatch_source_set_event_handler(_sigIntSrc, ^{
      YWMacToolsAppDelegate *s = weakSelf;
      if (s != nil)
      {
        [s.panel hidePanel];
        [s stopEmbeddedToolsService];
      }
      [NSApp terminate:nil];
    });
    dispatch_resume(_sigIntSrc);
  }
}

- (void)updateStatusIcon
{
  NSStatusBarButton *btn = _statusItem.button;
  if (btn == nil)
  {
    return;
  }
  NSImage *img = [YWMacIcon statusBarImageWithSecurityAlert:NO
                                            updateAvailable:NO
                                                  recording:NO
                                             darkAppearance:yw_mac_is_dark_appearance()];
  btn.image = img;
  btn.toolTip = @"一苇工具（截图 / 键鼠共享）";
}

- (void)onStatusItemClick:(id)sender
{
  (void)sender;
  [_panel toggleAnchoredToStatusButton:_statusItem.button];
}

- (void)applicationDidFinishLaunching:(NSNotification *)notification
{
  (void)notification;
  [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];

  /* 进程内直接启动 P2 工具服务（独立配置 tools_config.json + tools.lock 单实例锁 + tools.sock） */
  yw_tools_svc_opt_st opt;
  memset(&opt, 0, sizeof(opt));
  opt.bInstallSignals = DM_FALSE;
  opt.bApplyAutostart = DM_TRUE;
  int rc = yw_tools_svc_start_async(&opt, &_toolsSvc);
  if (rc == DM__BUSY)
  {
    /* 已有 YiweiTools 实例运行，安静退出避免双菜单栏图标 */
    [NSApp terminate:nil];
    return;
  }
  [self installGracefulSignalSources];

  _statusItem = [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
  NSStatusBarButton *btn = _statusItem.button;
  if (btn != nil)
  {
    btn.target = self;
    btn.action = @selector(onStatusItemClick:);
    [btn sendActionOn:NSEventMaskLeftMouseUp];
    [self updateStatusIcon];
  }

  _client = [[YWMacUdsClient alloc] initWithEndpoint:yw_mac_tools_ipc_endpoint()
                                                role:YW_CLIENT_ROLE_TRAY_PANEL];
  /* P2 服务已内嵌在当前 YiweiTools 进程内，禁止额外拉起独立 yiwei_tools_d 子进程 */
  _client.autoLaunchDaemon = NO;
  _client.isToolsDaemon = YES;
  [_client startAsyncNotifyMonitor];

  _panel = [[YWMacUnifiedPanel alloc] initWithClient:_client];
  __weak YWMacToolsAppDelegate *weakSelf = self;
  _panel.onQuitRequested = ^{
    YWMacToolsAppDelegate *s = weakSelf;
    if (s != nil)
    {
      [s.panel hidePanel];
      [s stopEmbeddedToolsService];
    }
    [NSApp terminate:nil];
  };

  /* 内嵌服务已同步等待 IPC 监听就绪，立即握手订阅 P2 广播并拉取快照 */
  [_client syncSnapshotWithSessionId:0u timeoutMs:500u outSnapshot:NULL];
  [_panel refreshFromDaemon];
  if (_client.isFailOpen)
  {
    const int64_t retryMs = (int64_t)(YW_SHELL_BACKOFF_MIN_MS + 150u);
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, retryMs * NSEC_PER_MSEC),
                   dispatch_get_main_queue(), ^{
                     YWMacToolsAppDelegate *s = weakSelf;
                     if (s != nil)
                     {
                       [s.client syncSnapshotWithSessionId:0u timeoutMs:500u outSnapshot:NULL];
                       [s.panel refreshFromDaemon];
                     }
                   });
  }

  [[NSDistributedNotificationCenter defaultCenter]
      addObserverForName:@"AppleInterfaceThemeChangedNotification"
                  object:nil
                   queue:[NSOperationQueue mainQueue]
              usingBlock:^(NSNotification *note) {
                (void)note;
                YWMacToolsAppDelegate *s = weakSelf;
                if (s != nil)
                {
                  [s updateStatusIcon];
                  [s.panel refreshAppearance];
                }
              }];

  if (!AXIsProcessTrusted())
  {
    dispatch_after(
        dispatch_time(DISPATCH_TIME_NOW, 500 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
          if (!AXIsProcessTrusted())
          {
            NSDictionary *opts = @{(__bridge NSString *)kAXTrustedCheckOptionPrompt : @YES};
            (void)AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)opts);
          }
        });
  }
}

- (void)applicationWillTerminate:(NSNotification *)notification
{
  (void)notification;
  [_panel hidePanel];
  [self stopEmbeddedToolsService];
}

@end

int main(int argc, const char *argv[])
{
  (void)argc;
  (void)argv;
  @autoreleasepool
  {
    NSApplication *app = [NSApplication sharedApplication];
    YWMacToolsAppDelegate *delegate = [[YWMacToolsAppDelegate alloc] init];
    app.delegate = delegate;
    [app run];
  }
  return 0;
}
