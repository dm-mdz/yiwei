/**
 ******************************************************************************
 * @file    yw_mac_theme.h
 * @brief   一苇 macOS 外壳色板正本（纸白/暖灰/墨黑/苇金/警示红/更新蓝点）与角标优先级状态机。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_MAC_THEME_H
#define YW_MAC_THEME_H

#import <Cocoa/Cocoa.h>
#include "yw_shell_brand.h"
#include <stdint.h>

NS_ASSUME_NONNULL_BEGIN

/* ==================== 锁① 规范色板十六进制常量（复用 shell/common/yw_shell_brand.h） ==================== */
#define YW_COLOR_PAPER_HEX YW_SHELL_COLOR_PAPER_HEX           /* 宣纸白 #FFFFFF */
#define YW_COLOR_WARM_GRAY_HEX YW_SHELL_COLOR_WARM_GRAY_HEX   /* 暖灰 #F7F7F5 */
#define YW_COLOR_INK_HEX YW_SHELL_COLOR_INK_HEX               /* 墨黑 #1A1A1A */
#define YW_COLOR_REED_GOLD_HEX YW_SHELL_COLOR_REED_GOLD_HEX   /* 苇金 #F2B705 */
#define YW_COLOR_CHAMPAGNE_GOLD_HEX YW_SHELL_COLOR_CHAMPAGNE_GOLD_HEX /* 香槟金 #D6B26E */
#define YW_COLOR_ALERT_RED_HEX YW_SHELL_COLOR_ALERT_RED_HEX   /* 警示红 #C24A32（仅限安全篡改/严重异常） */
#define YW_COLOR_ALERT_RED_DARK_HEX YW_SHELL_COLOR_ALERT_RED_DARK_HEX
#define YW_COLOR_UPDATE_BLUE_HEX YW_SHELL_COLOR_UPDATE_BLUE_HEX /* 更新提醒蓝点 #2B6EF2（严禁画成红点） */
#define YW_COLOR_UPDATE_BLUE_DARK_HEX YW_SHELL_COLOR_UPDATE_BLUE_DARK_HEX

/* 1:1 main.swift 候选窗与深色外观色板 */
#define YW_COLOR_CAND_LIGHT_BG_HEX YW_SHELL_COLOR_PAPER_HEX
#define YW_COLOR_CAND_LIGHT_FG_HEX 0x111111u
#define YW_COLOR_CAND_LIGHT_HI_BG_HEX YW_SHELL_COLOR_INK_HEX
#define YW_COLOR_CAND_LIGHT_HI_FG_HEX YW_SHELL_COLOR_PAPER_HEX
#define YW_COLOR_CAND_LIGHT_HOVER_BG_HEX 0xF5F5F3u

#define YW_COLOR_CAND_DARK_BG_HEX 0x262C2Fu
#define YW_COLOR_CAND_DARK_FG_HEX 0xF0F3F2u
#define YW_COLOR_CAND_DARK_HI_BG_HEX YW_SHELL_COLOR_REED_GOLD_HEX
#define YW_COLOR_CAND_DARK_HI_FG_HEX 0x111111u
#define YW_COLOR_CAND_DARK_HOVER_BG_HEX 0x343B3Fu

#define YW_COLOR_POP_DARK_BG_HEX 0x202528u
#define YW_COLOR_POP_DARK_WELL_HEX 0x24292Cu
#define YW_COLOR_POP_DARK_LINE_HEX 0x31373Bu
#define YW_COLOR_POP_LIGHT_LINE_HEX 0xE3E3DEu
#define YW_COLOR_INK2_LIGHT_HEX 0x616469u
#define YW_COLOR_INK2_DARK_HEX 0x9DA4A9u

/* 固定 UI 尺寸与动效时长常量 */
#define YW_MAC_POPOVER_WIDTH 312.0
#define YW_MAC_SETTINGS_WINDOW_WIDTH 340.0
#define YW_MAC_CAPSULE_DURATION_SEC 0.8
#define YW_MAC_CAND_MAX_ITEMS 7u

/* 托盘/菜单栏角标与状态机（优先级：安全红点 > 更新蓝点；录音显示苇金底条） */
typedef NS_ENUM(NSInteger, YWMacBadgeKind) {
  YWMacBadgeKindNone = 0,            /* 待机正常态：纯单色 6 苇模板图标 */
  YWMacBadgeKindRecording = 1,       /* 语音录音中：苇金 #F2B705 底条 */
  YWMacBadgeKindUpdateAvailable = 2, /* 发现新版本：更新蓝点 #2B6EF2（严禁红点） */
  YWMacBadgeKindSecurityAlert = 3    /* 模型篡改/验签失败/严重错误：警示红点 #C24A32（覆盖蓝点） */
};

/* 托盘指示解析结果：支持录音底条与右上角点同时表达，同时明确点色优先级 */
typedef struct yw_mac_badge_state
{
  YWMacBadgeKind dotBadge; /* None / UpdateAvailable(蓝点) / SecurityAlert(红点，高优) */
  YWMacBadgeKind
      primaryBadge; /* 综合最高优先级：SecurityAlert > Recording > UpdateAvailable > None */
  BOOL isRecording; /* 录音活跃态：叠加苇金 #F2B705 底条 */
  uint32_t dotHex;  /* 0 或 YW_COLOR_UPDATE_BLUE_HEX / YW_COLOR_ALERT_RED_HEX */
} yw_mac_badge_state_st;

/* 依据安全异常/更新可用/录音状态解析角标状态机（纯函数，供 UI 与单测共用） */
yw_mac_badge_state_st yw_mac_resolve_badge(BOOL hasSecurityAlert, BOOL hasUpdateAvailable,
                                           BOOL isRecording, BOOL isDark);

/* 根据 hex 构造 sRGB NSColor */
NSColor *yw_mac_color_hex(uint32_t hex, CGFloat alpha);

/* 检测当前系统是否处于深色模式 */
BOOL yw_mac_is_dark_appearance(void);

@interface YWMacTheme : NSObject

+ (NSColor *)paperColor;
+ (NSColor *)warmGrayColor;
+ (NSColor *)inkColor;
+ (NSColor *)reedGoldColor;
+ (NSColor *)alertRedColorForDark:(BOOL)isDark;
+ (NSColor *)updateBlueColorForDark:(BOOL)isDark;

+ (NSColor *)candidateBackgroundForDark:(BOOL)isDark;
+ (NSColor *)candidateForegroundForDark:(BOOL)isDark;
+ (NSColor *)candidateHighlightBackgroundForDark:(BOOL)isDark;
+ (NSColor *)candidateHighlightForegroundForDark:(BOOL)isDark;
+ (NSColor *)candidateHoverBackgroundForDark:(BOOL)isDark;
+ (NSColor *)candidateBorderForDark:(BOOL)isDark;

+ (NSColor *)popoverBackgroundForDark:(BOOL)isDark;
+ (NSColor *)popoverWellBackgroundForDark:(BOOL)isDark;
+ (NSColor *)popoverLineForDark:(BOOL)isDark;
+ (NSColor *)popoverPrimaryTextForDark:(BOOL)isDark;
+ (NSColor *)popoverSecondaryTextForDark:(BOOL)isDark;

@end

NS_ASSUME_NONNULL_END

#endif /* YW_MAC_THEME_H */
