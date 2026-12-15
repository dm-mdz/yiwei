/**
 ******************************************************************************
 * @file    yw_mac_share_map_view.h
 * @brief   macOS 键鼠共享设备模型与实心单色剪影拓扑拖拽画布（YWMacShareMapView）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_MAC_SHARE_MAP_VIEW_H
#define YW_MAC_SHARE_MAP_VIEW_H

#import <Cocoa/Cocoa.h>

NS_ASSUME_NONNULL_BEGIN

@interface YWMacSharePeer : NSObject
@property(nonatomic, copy) NSString *peerId;
@property(nonatomic, copy) NSString *name;
@property(nonatomic, copy) NSString *ip;
@property(nonatomic, assign) uint16_t port;
@property(nonatomic, assign) uint8_t osKind; /* 1=macOS, 2=Windows, 3=Linux */
@property(nonatomic, assign) BOOL online;
@property(nonatomic, assign) BOOL isSelf;
@property(nonatomic, assign) int32_t gx;
@property(nonatomic, assign) int32_t gy;
@end

@interface YWMacShareFound : NSObject
@property(nonatomic, copy) NSString *peerId;
@property(nonatomic, copy) NSString *name;
@property(nonatomic, copy) NSString *ip;
@property(nonatomic, assign) uint16_t port;
@property(nonatomic, assign) BOOL joining;
@end

@interface YWMacShareJob : NSObject
@property(nonatomic, assign) uint32_t xferId;
@property(nonatomic, assign) BOOL isSend;
@property(nonatomic, assign) uint8_t state; /* 0=active, 1=done, 2=failed */
@property(nonatomic, copy) NSString *title;
@property(nonatomic, copy) NSString *peerId;
@property(nonatomic, assign) uint64_t doneBytes;
@property(nonatomic, assign) uint64_t totalBytes;
@property(nonatomic, assign) int32_t errCode;
@end

/* 实心剪影拓扑画布：收起 74px 小图 <-> 展开 240px 拖拽摆位大图 */
@interface YWMacShareMapView : NSView <NSDraggingDestination>
@property(nonatomic, copy) NSArray<YWMacSharePeer *> *peers;
@property(nonatomic, assign) BOOL expanded;
@property(nonatomic, assign) BOOL darkMode;
@property(nonatomic, copy, nullable) NSString *selectedPeerId;
@property(nonatomic, copy, nullable) void (^onSelectPeer)(NSString *_Nullable peerId);
@property(nonatomic, copy, nullable) void (^onDropFiles)
    (NSString *peerId, NSArray<NSString *> *paths);
@property(nonatomic, copy, nullable) void (^onRequestSendFile)(NSString *peerId);
@property(nonatomic, copy, nullable) void (^onRequestChooseRecvDir)(void);
@property(nonatomic, copy, nullable) void (^onRequestForgetPeer)(YWMacSharePeer *peer);
@property(nonatomic, copy, nullable) void (^onMovePeer)(NSString *peerId, int32_t gx, int32_t gy);

/* 判定指定设备是否孤立（总设备>=2 且无四邻接伙伴） */
- (BOOL)isPeerLonely:(YWMacSharePeer *)peer;
- (NSArray<YWMacSharePeer *> *)lonelyPeers;
/* 导出实心单色系统剪影路径（OS=1 苹果 / 2 透视四窗 / 3 镂空企鹅，供绘制与单测核验） */
+ (NSBezierPath *)solidSilhouettePathForOS:(uint8_t)osKind inRect:(NSRect)rect;
@end

NS_ASSUME_NONNULL_END

#endif /* YW_MAC_SHARE_MAP_VIEW_H */
