/**
 ******************************************************************************
 * @file    yw_mac_p2_panel.h
 * @brief   macOS 300px 宣纸白单列竖向统一面板（1:1 复刻锁定原型）与实心剪影拓扑图。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_MAC_P2_PANEL_H
#define YW_MAC_P2_PANEL_H

#import <Cocoa/Cocoa.h>
#import "yw_mac_p2_bridge.h"
#import "yw_mac_share_map_view.h"
#import "yw_mac_uds_client.h"

NS_ASSUME_NONNULL_BEGIN

#define YW_MAC_UNIFIED_PANEL_WIDTH 300.0

/* 300px 宣纸白单列竖向小工具面板（YiweiTools.app 独立专用） */
@interface YWMacUnifiedPanel : NSObject <YWMacUdsClientObserver, NSWindowDelegate>

@property(nonatomic, strong, readonly) YWMacUdsClient *client;
@property(nonatomic, strong, readonly) YWMacP2Bridge *bridge;
@property(nonatomic, strong, readonly) NSPanel *panel;
@property(nonatomic, strong, readonly) YWMacShareMapView *mapView;
@property(nonatomic, assign, readonly) CGFloat panelWidth;
@property(nonatomic, assign, readonly) BOOL isVisible;
@property(nonatomic, assign, readonly) BOOL isPinned;
@property(nonatomic, assign, readonly) BOOL shareExpanded;
@property(nonatomic, assign, readonly) BOOL recordingCaptureHotkey;
@property(nonatomic, assign, readonly) yw_shell_p2_state_st p2State;
@property(nonatomic, copy, readonly) NSArray<YWMacSharePeer *> *peers;
@property(nonatomic, copy, readonly) NSArray<YWMacShareFound *> *foundPeers;
@property(nonatomic, copy, readonly) NSArray<YWMacShareJob *> *jobs;
@property(nonatomic, copy, readonly, nullable) NSString *activeAskPeerId;
@property(nonatomic, assign, readonly) NSUInteger pendingAskCount;
@property(nonatomic, copy, nullable) void (^onQuitRequested)(void);

+ (instancetype)sharedPanel;
- (instancetype)initWithClient:(YWMacUdsClient *)client;

- (void)showPanel;
- (void)showAnchoredToStatusButton:(nullable NSStatusBarButton *)button;
- (void)hidePanel;
- (void)togglePanel;
- (void)toggleAnchoredToStatusButton:(nullable NSStatusBarButton *)button;
- (void)refreshFromDaemon;
- (void)refreshAppearance;
- (void)setShareExpanded:(BOOL)expanded;

/* 触发截图/长截屏/OCR（菜单栏或全局快捷键共用入口） */
- (void)triggerCaptureMode:(yw_cap_mode_et)mode;

/* 处理面板内 ⌘V 发送剪贴板文件给已选电脑（供面板键盘与单测复用） */
- (BOOL)sendClipboardFilesToSelectedPeerFromPasteboard:(NSPasteboard *)pb;

/* 解析 yiwei_share_d 快照 JSON 更新拓扑模型（供单测与刷新共用） */
- (void)applySnapshotJson:(nullable NSString *)jsonStr;

@end

NS_ASSUME_NONNULL_END

#endif /* YW_MAC_P2_PANEL_H */
