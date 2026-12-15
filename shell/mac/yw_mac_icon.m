/**
 ******************************************************************************
 * @file    yw_mac_icon.m
 * @brief   macOS 品牌图标（Yiwei.icns）与唯一顶栏单色模板（ime_icon.pdf）及三态角标合成实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#import "yw_mac_icon.h"
#include <stdlib.h>

static NSString *g_assetsFallbackDir = nil;

static NSString *_Nullable yw_resolve_asset_path(NSString *name, NSString *ext)
{
  NSString *bundlePath = [[NSBundle mainBundle] pathForResource:name ofType:ext];
  if (bundlePath.length > 0 && [[NSFileManager defaultManager] fileExistsAtPath:bundlePath])
  {
    return bundlePath;
  }

  NSString *fileName = [NSString stringWithFormat:@"%@.%@", name, ext];
  if (g_assetsFallbackDir.length > 0)
  {
    NSString *cand = [g_assetsFallbackDir stringByAppendingPathComponent:fileName];
    if ([[NSFileManager defaultManager] fileExistsAtPath:cand])
    {
      return cand;
    }
  }

  const char *envDir = getenv("YW_MAC_ASSETS_DIR");
  if (envDir != NULL && envDir[0] != '\0')
  {
    NSString *cand =
        [[NSString stringWithUTF8String:envDir] stringByAppendingPathComponent:fileName];
    if ([[NSFileManager defaultManager] fileExistsAtPath:cand])
    {
      return cand;
    }
  }
  return nil;
}

static NSImage *_Nullable yw_load_template_pdf_image(void)
{
  NSString *path = yw_resolve_asset_path(@"ime_icon", @"pdf");
  if (path == nil)
  {
    return nil;
  }
  NSImage *img = [[NSImage alloc] initWithContentsOfFile:path];
  if (img != nil)
  {
    img.size = NSMakeSize(YW_MAC_STATUS_ICON_PT, YW_MAC_STATUS_ICON_PT);
  }
  return img;
}

static NSImage *_Nullable yw_make_tinted_silhouette(NSImage *srcImg, NSSize ptSize,
                                                    NSColor *tintColor)
{
  if (srcImg == nil)
  {
    return nil;
  }
  NSInteger pxW = (NSInteger)(ptSize.width * 2.0 + 0.5);
  NSInteger pxH = (NSInteger)(ptSize.height * 2.0 + 0.5);
  if (pxW <= 0 || pxH <= 0)
  {
    return nil;
  }

  NSBitmapImageRep *tmpRep =
      [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL
                                              pixelsWide:pxW
                                              pixelsHigh:pxH
                                           bitsPerSample:8
                                         samplesPerPixel:4
                                                hasAlpha:YES
                                                isPlanar:NO
                                          colorSpaceName:NSCalibratedRGBColorSpace
                                             bytesPerRow:0
                                            bitsPerPixel:0];
  tmpRep.size = ptSize;

  NSGraphicsContext *ctx = [NSGraphicsContext graphicsContextWithBitmapImageRep:tmpRep];
  [NSGraphicsContext saveGraphicsState];
  [NSGraphicsContext setCurrentContext:ctx];
  ctx.shouldAntialias = YES;
  ctx.imageInterpolation = NSImageInterpolationHigh;

  NSRect bounds = NSMakeRect(0.0, 0.0, ptSize.width, ptSize.height);
  [srcImg drawInRect:bounds
            fromRect:NSZeroRect
           operation:NSCompositingOperationSourceOver
            fraction:1.0];
  [tintColor setFill];
  NSRectFillUsingOperation(bounds, NSCompositingOperationSourceIn);

  [NSGraphicsContext restoreGraphicsState];

  NSImage *tinted = [[NSImage alloc] initWithSize:ptSize];
  [tinted addRepresentation:tmpRep];
  return tinted;
}

@implementation YWMacIcon

+ (void)setAssetsFallbackDirectory:(nullable NSString *)directory
{
  g_assetsFallbackDir = [directory copy];
}

+ (nullable NSImage *)brandAppIconImage
{
  NSString *path = yw_resolve_asset_path(@"Yiwei", @"icns");
  NSImage *img = (path != nil) ? [[NSImage alloc] initWithContentsOfFile:path] : nil;
  if (img == nil && NSApp != nil)
  {
    img = [[NSApp applicationIconImage] copy];
  }
  if (img != nil)
  {
    [img setTemplate:NO];
  }
  return img;
}

+ (NSImage *)statusBarImageForState:(yw_mac_badge_state_st)state darkAppearance:(BOOL)isDark
{
  const CGFloat ptSize = YW_MAC_STATUS_ICON_PT;
  const NSInteger pxSize = (NSInteger)(ptSize * 2.0); /* @2x Retina 36x36 px */
  BOOL hasColorOverlay = (state.isRecording || state.dotBadge != YWMacBadgeKindNone);

  NSImage *baseTemplate = yw_load_template_pdf_image();

  NSBitmapImageRep *rep =
      [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL
                                              pixelsWide:pxSize
                                              pixelsHigh:pxSize
                                           bitsPerSample:8
                                         samplesPerPixel:4
                                                hasAlpha:YES
                                                isPlanar:NO
                                          colorSpaceName:NSCalibratedRGBColorSpace
                                             bytesPerRow:0
                                            bitsPerPixel:0];
  rep.size = NSMakeSize(ptSize, ptSize);

  NSGraphicsContext *ctx = [NSGraphicsContext graphicsContextWithBitmapImageRep:rep];
  [NSGraphicsContext saveGraphicsState];
  [NSGraphicsContext setCurrentContext:ctx];
  ctx.shouldAntialias = YES;
  ctx.imageInterpolation = NSImageInterpolationHigh;

  NSRect reedRect = state.isRecording ? NSMakeRect(0.9, 2.6, ptSize - 1.8, ptSize - 2.8)
                                      : NSMakeRect(0.0, 0.0, ptSize, ptSize);

  /* 无角标：直接绘制纯黑透明模板轮廓并交由 macOS setTemplate:YES 自动深浅反白；
   * 有彩色角标：按外观着色为纯白或纯黑实心轮廓（绝不半透明发灰），再叠彩色状态角标。
   */
  if (baseTemplate != nil)
  {
    NSColor *tintColor = (!hasColorOverlay)
                             ? [NSColor blackColor]
                             : (isDark ? [NSColor whiteColor] : [NSColor blackColor]);
    NSImage *tinted = yw_make_tinted_silhouette(baseTemplate, reedRect.size, tintColor);
    if (tinted != nil)
    {
      [tinted drawInRect:reedRect
                fromRect:NSZeroRect
               operation:NSCompositingOperationSourceOver
                fraction:1.0];
    }
  }

  /* 录音态：底部苇金 #F2B705 细条 */
  if (state.isRecording)
  {
    NSRect barRect = NSMakeRect(2.5, 0.5, ptSize - 5.0, 2.0);
    [[YWMacTheme reedGoldColor] setFill];
    [[NSBezierPath bezierPathWithRoundedRect:barRect xRadius:1.0 yRadius:1.0] fill];
  }

  /* 右上角点：红点（安全异常 #C24A32）高优覆盖蓝点（版本更新 #2B6EF2） */
  if (state.dotBadge == YWMacBadgeKindSecurityAlert ||
      state.dotBadge == YWMacBadgeKindUpdateAvailable)
  {
    NSRect dotRect = NSMakeRect(ptSize - 5.5, ptSize - 5.5, 5.0, 5.0);
    NSColor *dotColor = (state.dotBadge == YWMacBadgeKindSecurityAlert)
                            ? [YWMacTheme alertRedColorForDark:isDark]
                            : [YWMacTheme updateBlueColorForDark:isDark];
    [dotColor setFill];
    [[NSBezierPath bezierPathWithOvalInRect:dotRect] fill];
  }

  [NSGraphicsContext restoreGraphicsState];

  NSImage *img = [[NSImage alloc] initWithSize:NSMakeSize(ptSize, ptSize)];
  [img addRepresentation:rep];
  /* 纯单色待机图强制 isTemplate = YES，满足 Apple HIG 原生菜单栏适配 */
  [img setTemplate:(!hasColorOverlay)];
  return img;
}

+ (NSImage *)statusBarImageWithSecurityAlert:(BOOL)hasSecurityAlert
                             updateAvailable:(BOOL)hasUpdateAvailable
                                   recording:(BOOL)isRecording
                              darkAppearance:(BOOL)isDark
{
  yw_mac_badge_state_st st =
      yw_mac_resolve_badge(hasSecurityAlert, hasUpdateAvailable, isRecording, isDark);
  return [self statusBarImageForState:st darkAppearance:isDark];
}

@end
