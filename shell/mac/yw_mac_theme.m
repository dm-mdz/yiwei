/**
 ******************************************************************************
 * @file    yw_mac_theme.m
 * @brief   一苇 macOS 外壳色板正本与角标优先级状态机实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#import "yw_mac_theme.h"

NSColor *yw_mac_color_hex(uint32_t hex, CGFloat alpha)
{
  CGFloat r = (CGFloat)((hex >> 16u) & 0xFFu) / 255.0;
  CGFloat g = (CGFloat)((hex >> 8u) & 0xFFu) / 255.0;
  CGFloat b = (CGFloat)(hex & 0xFFu) / 255.0;
  return [NSColor colorWithSRGBRed:r green:g blue:b alpha:alpha];
}

BOOL yw_mac_is_dark_appearance(void)
{
  NSString *style = [[NSUserDefaults standardUserDefaults] stringForKey:@"AppleInterfaceStyle"];
  if (style != nil && [style isEqualToString:@"Dark"])
  {
    return YES;
  }
  if (NSApp != nil)
  {
    NSAppearance *effective = NSApp.effectiveAppearance;
    NSAppearanceName best = [effective
        bestMatchFromAppearancesWithNames:@[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]];
    if ([best isEqualToString:NSAppearanceNameDarkAqua])
    {
      return YES;
    }
  }
  return NO;
}

yw_mac_badge_state_st yw_mac_resolve_badge(BOOL hasSecurityAlert, BOOL hasUpdateAvailable,
                                           BOOL isRecording, BOOL isDark)
{
  yw_mac_badge_state_st st;
  memset(&st, 0, sizeof(st));
  st.isRecording = isRecording;

  /* 硬规则：安全篡改/严重错误红点优先级高于更新蓝点；普通更新永远显示蓝点，严禁红点 */
  if (hasSecurityAlert)
  {
    st.dotBadge = YWMacBadgeKindSecurityAlert;
    st.dotHex = isDark ? YW_COLOR_ALERT_RED_DARK_HEX : YW_COLOR_ALERT_RED_HEX;
  }
  else if (hasUpdateAvailable)
  {
    st.dotBadge = YWMacBadgeKindUpdateAvailable;
    st.dotHex = isDark ? YW_COLOR_UPDATE_BLUE_DARK_HEX : YW_COLOR_UPDATE_BLUE_HEX;
  }
  else
  {
    st.dotBadge = YWMacBadgeKindNone;
    st.dotHex = 0u;
  }

  if (hasSecurityAlert)
  {
    st.primaryBadge = YWMacBadgeKindSecurityAlert;
  }
  else if (isRecording)
  {
    st.primaryBadge = YWMacBadgeKindRecording;
  }
  else if (hasUpdateAvailable)
  {
    st.primaryBadge = YWMacBadgeKindUpdateAvailable;
  }
  else
  {
    st.primaryBadge = YWMacBadgeKindNone;
  }

  return st;
}

@implementation YWMacTheme

+ (NSColor *)paperColor
{
  return yw_mac_color_hex(YW_COLOR_PAPER_HEX, 1.0);
}

+ (NSColor *)warmGrayColor
{
  return yw_mac_color_hex(YW_COLOR_WARM_GRAY_HEX, 1.0);
}

+ (NSColor *)inkColor
{
  return yw_mac_color_hex(YW_COLOR_INK_HEX, 1.0);
}

+ (NSColor *)reedGoldColor
{
  return yw_mac_color_hex(YW_COLOR_REED_GOLD_HEX, 1.0);
}

+ (NSColor *)alertRedColorForDark:(BOOL)isDark
{
  return yw_mac_color_hex(isDark ? YW_COLOR_ALERT_RED_DARK_HEX : YW_COLOR_ALERT_RED_HEX, 1.0);
}

+ (NSColor *)updateBlueColorForDark:(BOOL)isDark
{
  return yw_mac_color_hex(isDark ? YW_COLOR_UPDATE_BLUE_DARK_HEX : YW_COLOR_UPDATE_BLUE_HEX, 1.0);
}

+ (NSColor *)candidateBackgroundForDark:(BOOL)isDark
{
  return yw_mac_color_hex(isDark ? YW_COLOR_CAND_DARK_BG_HEX : YW_COLOR_CAND_LIGHT_BG_HEX, 1.0);
}

+ (NSColor *)candidateForegroundForDark:(BOOL)isDark
{
  return yw_mac_color_hex(isDark ? YW_COLOR_CAND_DARK_FG_HEX : YW_COLOR_CAND_LIGHT_FG_HEX, 1.0);
}

+ (NSColor *)candidateHighlightBackgroundForDark:(BOOL)isDark
{
  return yw_mac_color_hex(isDark ? YW_COLOR_CAND_DARK_HI_BG_HEX : YW_COLOR_CAND_LIGHT_HI_BG_HEX,
                          1.0);
}

+ (NSColor *)candidateHighlightForegroundForDark:(BOOL)isDark
{
  return yw_mac_color_hex(isDark ? YW_COLOR_CAND_DARK_HI_FG_HEX : YW_COLOR_CAND_LIGHT_HI_FG_HEX,
                          1.0);
}

+ (NSColor *)candidateHoverBackgroundForDark:(BOOL)isDark
{
  return yw_mac_color_hex(
      isDark ? YW_COLOR_CAND_DARK_HOVER_BG_HEX : YW_COLOR_CAND_LIGHT_HOVER_BG_HEX, 1.0);
}

+ (NSColor *)candidateBorderForDark:(BOOL)isDark
{
  return [NSColor colorWithSRGBRed:(isDark ? 1.0 : 0.0)
                             green:(isDark ? 1.0 : 0.0)blue:(isDark ? 1.0 : 0.0)alpha:0.12];
}

+ (NSColor *)popoverBackgroundForDark:(BOOL)isDark
{
  return yw_mac_color_hex(isDark ? YW_COLOR_POP_DARK_BG_HEX : YW_COLOR_PAPER_HEX, 0.98);
}

+ (NSColor *)popoverWellBackgroundForDark:(BOOL)isDark
{
  return yw_mac_color_hex(isDark ? YW_COLOR_POP_DARK_WELL_HEX : YW_COLOR_WARM_GRAY_HEX, 1.0);
}

+ (NSColor *)popoverLineForDark:(BOOL)isDark
{
  return yw_mac_color_hex(isDark ? YW_COLOR_POP_DARK_LINE_HEX : YW_COLOR_POP_LIGHT_LINE_HEX, 1.0);
}

+ (NSColor *)popoverPrimaryTextForDark:(BOOL)isDark
{
  return yw_mac_color_hex(isDark ? YW_COLOR_CAND_DARK_FG_HEX : YW_COLOR_INK_HEX, 1.0);
}

+ (NSColor *)popoverSecondaryTextForDark:(BOOL)isDark
{
  return yw_mac_color_hex(isDark ? YW_COLOR_INK2_DARK_HEX : YW_COLOR_INK2_LIGHT_HEX, 1.0);
}

@end
