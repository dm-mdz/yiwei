/**
 ******************************************************************************
 * @file    yw_mac_icon.h
 * @brief   macOS 品牌图标与菜单栏单色模板图标加载器（Yiwei.icns + 唯一派生 ime_icon.pdf）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_MAC_ICON_H
#define YW_MAC_ICON_H

#import <Cocoa/Cocoa.h>
#import "yw_mac_theme.h"

NS_ASSUME_NONNULL_BEGIN

#define YW_MAC_STATUS_ICON_PT 18.0

@interface YWMacIcon : NSObject

/* 单测环境资源目录回退配置（生产 .app 优先从 [NSBundle mainBundle] Resources 加载） */
+ (void)setAssetsFallbackDirectory:(nullable NSString *)directory;

/* 正式彩色品牌应用图标（Yiwei.icns，非模板图）：
 * - 优先加载 [NSBundle mainBundle] Resources/Yiwei.icns；
 * - 单测环境回退 assetsFallbackDirectory / 环境变量 YW_MAC_ASSETS_DIR；
 * - 兜底回退 [NSApp applicationIconImage]。
 * 硬约束：所有窗口、弹窗、「关于一苇」等页面必须使用本接口，严禁调用 statusBarImage...！
 */
+ (nullable NSImage *)brandAppIconImage;

/* 生成 18x18pt（@2x 高清位图）菜单栏状态图标（基于唯一模板资产 ime_icon.pdf）：
 * - 正常待机态（dotBadge==None && !isRecording）：isTemplate = YES 纯单色透明模板图；
 * - 录音态（isRecording）：纯黑/纯白轮廓 + 底部苇金 #F2B705 细条；
 * - 发现新版本（dotBadge==UpdateAvailable）：纯黑/纯白轮廓 + 右上角更新蓝点 #2B6EF2；
 * - 安全篡改/严重异常（dotBadge==SecurityAlert）：纯黑/纯白轮廓 + 右上角警示红点
 * #C24A32（覆盖蓝点）。
 */
+ (NSImage *)statusBarImageForState:(yw_mac_badge_state_st)state darkAppearance:(BOOL)isDark;

/* 便捷入口：直接按布尔状态生成菜单栏图标 */
+ (NSImage *)statusBarImageWithSecurityAlert:(BOOL)hasSecurityAlert
                             updateAvailable:(BOOL)hasUpdateAvailable
                                   recording:(BOOL)isRecording
                              darkAppearance:(BOOL)isDark;

@end

NS_ASSUME_NONNULL_END

#endif /* YW_MAC_ICON_H */
