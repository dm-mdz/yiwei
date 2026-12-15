/**
 ******************************************************************************
 * @file    yw_mac_p2_bridge.h
 * @brief   macOS P2 外壳系统桥接（截图热键、TransientType 剪贴板、SMAppService 自启、唤醒重设
 * CapsLock、收件通知）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_MAC_P2_BRIDGE_H
#define YW_MAC_P2_BRIDGE_H

#import <Cocoa/Cocoa.h>
#import "yw_mac_uds_client.h"

NS_ASSUME_NONNULL_BEGIN

/* 格式化/解析截图热键串（如 "shift+ctrl+a" <-> "⇧⌃A"） */
NSString *yw_mac_cap_hotkey_display(NSString *_Nullable spec);
/* YW_TEST_HOOK */
BOOL yw_mac_cap_hotkey_parse(NSString *_Nullable spec, uint32_t *_Nullable outKeyCode,
                             uint32_t *_Nullable outCarbonMods);
NSString *_Nullable yw_mac_cap_hotkey_spec_from_event(NSEvent *event,
                                                      NSString *_Nullable *_Nullable outErrHint);

/* 本机首选局域网 IPv4（无可用时返回 @"127.0.0.1"） */
NSString *yw_mac_local_lan_ipv4(void);

/* 剪贴板轻量快照与 TransientType 桥接（严格 0 剪贴板内容写日志） */
@interface YWMacClipBridge : NSObject

@property(nonatomic, strong) NSPasteboard *pasteboard;
@property(nonatomic, assign, readonly) BOOL hasSavedOwnClip;
@property(nonatomic, assign, readonly) BOOL guestClipActive;
@property(nonatomic, assign, readonly) NSInteger appliedChangeCount;

- (instancetype)initWithPasteboard:(NSPasteboard *)pasteboard;

/* 客端进入前快照本机剪贴板，并将远端内容写入（打 org.nspasteboard.TransientType 标记） */
- (BOOL)applyRemoteClipKind:(uint8_t)kind data:(nullable NSData *)data;

/* 客端离开后还原快照的本机剪贴板；若期间剪贴板被客端改过则返回 YES 并可选带出新内容 */
- (BOOL)restoreOwnClipAndCollectBackKind:(uint8_t *_Nullable)outKind
                                 outData:(NSData *_Nullable *_Nullable)outData;
- (BOOL)restoreOwnClipAndCollectBackKind:(uint8_t *_Nullable)outKind
                                 outData:(NSData *_Nullable *_Nullable)outData
                            outFileCount:(uint32_t *_Nullable)outFileCount
                           outTotalBytes:(uint64_t *_Nullable)outTotalBytes;

/* 读取本机当前剪贴板（优先 FileURL，再读取纯文本，含 50MB/64 项护栏） */
- (BOOL)collectCurrentClipKind:(uint8_t *_Nullable)outKind
                       outData:(NSData *_Nullable *_Nullable)outData
                  outFileCount:(uint32_t *_Nullable)outFileCount
                 outTotalBytes:(uint64_t *_Nullable)outTotalBytes;

/* 同步 changeCount 基线并检查本机剪贴板实时变化（跳过自写与 TransientType 防回环） */
- (void)syncMonitorBaseline;
- (BOOL)pollLocalClipChangeKind:(uint8_t *_Nullable)outKind
                        outData:(NSData *_Nullable *_Nullable)outData
                   outFileCount:(uint32_t *_Nullable)outFileCount
                  outTotalBytes:(uint64_t *_Nullable)outTotalBytes;

/* 清空内部临时快照状态 */
- (void)reset;

@end

/* macOS P2 系统服务桥接器 */
@interface YWMacP2Bridge : NSObject

@property(nonatomic, strong, readonly) YWMacClipBridge *clipBridge;
@property(nonatomic, assign, readonly) BOOL captureHotkeyRegistered;
@property(nonatomic, assign, readonly) BOOL clipMonitorActive;
@property(nonatomic, copy, readonly) NSString *registeredCaptureHotkeySpec;
@property(nonatomic, copy, nullable) void (^onCaptureHotkeyFired)(void);

/* 全局截图热键：仅 enabled=YES 时注册 Carbon RegisterEventHotKey；返回是否注册成功 */
- (BOOL)applyCaptureHotkeySpec:(NSString *)spec enabled:(BOOL)enabled;
- (void)suspendCaptureHotkey;

/* 剪贴板变化轻量监听（仅 share_enabled && share_km_enabled 同时开启时激活，关闭即停 0 定时器） */
- (void)setClipMonitorEnabled:(BOOL)enabled
                      handler:(nullable void (^)(uint8_t kind, uint32_t fileCount, NSData *data,
                                                 uint64_t totalBytes))handler;

/* 睡眠唤醒 5s 后自动重设 CapsLock 不延迟 */
- (void)installWakeObserverWithClient:(YWMacUdsClient *)client
                        enabledLookup:(BOOL (^)(void))enabledLookup;
- (void)removeWakeObserver;

/* 开机自启（SMAppService.mainApp 优先 + LaunchAgents 规范 plist 自动回退 + 互斥清理） */
+ (BOOL)isAutostartEnabled;
+ (BOOL)setAutostartEnabled:(BOOL)enabled outErrorMsg:(NSString *_Nullable *_Nullable)outErrorMsg;

/* 收到文件完成通知（点击即在访达中选中文件；测试环境无 Bundle 时安全跳过） */
+ (void)postFileReceivedNotificationWithTitle:(NSString *)title filePath:(nullable NSString *)path;

@end

NS_ASSUME_NONNULL_END

#endif /* YW_MAC_P2_BRIDGE_H */
