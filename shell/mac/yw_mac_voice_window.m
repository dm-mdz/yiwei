/**
 ******************************************************************************
 * @file    yw_mac_voice_window.m
 * @brief   macOS 一体化语音单行紧凑浮条视图、窗口与多屏相对锚点实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#import "yw_mac_voice_window.h"
#import "yw_mac_voice_menu.h"
#include "yw_shell_voice_text.h"
#include <math.h>
#include <stdlib.h>

/* ==================== YWMacVoiceBarView & YWMacVoiceWindow ==================== */

static NSString *const kYWVoicePillXKey = @"voice_pill_x";
static NSString *const kYWVoicePillYKey = @"voice_pill_y";
static NSString *const kYWVoicePillRelXKey = @"voice_pill_rel_x";
static NSString *const kYWVoicePillBottomInsetKey = @"voice_pill_bottom_inset";
static const CGFloat kYWVoiceDefaultRelX = 0.5;
static const CGFloat kYWVoiceDefaultBottomInset = 8.0;
static BOOL g_ywPersistVoiceAnchor = YES;

void yw_mac_voice_anchor_to_relative(NSPoint anchorMidBottom, NSRect visibleFrame,
                                     CGFloat *_Nullable outRelX,
                                     CGFloat *_Nullable outBottomInset)
{
  CGFloat relX = kYWVoiceDefaultRelX;
  if (NSWidth(visibleFrame) > 1.0 && isfinite(anchorMidBottom.x))
  {
    CGFloat raw = (anchorMidBottom.x - NSMinX(visibleFrame)) / NSWidth(visibleFrame);
    if (isfinite(raw))
    {
      relX = MIN(1.0, MAX(0.0, raw));
    }
  }
  CGFloat bottomInset = kYWVoiceDefaultBottomInset;
  if (isfinite(anchorMidBottom.y))
  {
    CGFloat rawInset = anchorMidBottom.y - NSMinY(visibleFrame);
    if (isfinite(rawInset))
    {
      bottomInset = MAX(0.0, rawInset);
      CGFloat maxInset = MAX(0.0, NSHeight(visibleFrame));
      if (maxInset > 0.0 && bottomInset > maxInset)
      {
        bottomInset = maxInset;
      }
    }
  }
  if (outRelX != NULL)
  {
    *outRelX = relX;
  }
  if (outBottomInset != NULL)
  {
    *outBottomInset = bottomInset;
  }
}

static NSRect yw_mac_voice_clamp_frame_to_visible(NSRect frame, NSRect visibleFrame)
{
  CGFloat w = MAX(0.0, frame.size.width);
  CGFloat h = MAX(0.0, frame.size.height);
  CGFloat x = isfinite(frame.origin.x) ? round(frame.origin.x) : round(NSMinX(visibleFrame));
  CGFloat y = isfinite(frame.origin.y) ? round(frame.origin.y) : round(NSMinY(visibleFrame));
  if (x < NSMinX(visibleFrame))
  {
    x = NSMinX(visibleFrame);
  }
  if ((x + w) > NSMaxX(visibleFrame))
  {
    x = MAX(NSMinX(visibleFrame), NSMaxX(visibleFrame) - w);
  }
  if (y < NSMinY(visibleFrame))
  {
    y = NSMinY(visibleFrame);
  }
  if ((y + h) > NSMaxY(visibleFrame))
  {
    y = MAX(NSMinY(visibleFrame), NSMaxY(visibleFrame) - h);
  }
  return NSMakeRect(x, y, w, h);
}

NSRect yw_mac_voice_frame_for_relative_anchor(CGFloat relX, CGFloat bottomInset,
                                              NSSize panelSize, NSRect visibleFrame)
{
  CGFloat safeRelX = isfinite(relX) ? MIN(1.0, MAX(0.0, relX)) : kYWVoiceDefaultRelX;
  CGFloat safeInset = isfinite(bottomInset) ? MAX(0.0, bottomInset) : kYWVoiceDefaultBottomInset;
  CGFloat w = MAX(0.0, panelSize.width);
  CGFloat h = MAX(0.0, panelSize.height);
  CGFloat anchorX = round(NSMinX(visibleFrame) + safeRelX * NSWidth(visibleFrame));
  CGFloat anchorY = round(NSMinY(visibleFrame) + safeInset);
  NSRect rawFrame = NSMakeRect(round(anchorX - w / 2.0), round(anchorY), w, h);
  return yw_mac_voice_clamp_frame_to_visible(rawFrame, visibleFrame);
}

NSString *yw_mac_tail_preview_text(NSString *_Nullable text, NSUInteger maxChars)
{
  if (text.length == 0u || maxChars == 0u)
  {
    return @"";
  }
  const char *cStr = text.UTF8String;
  if (cStr == NULL || cStr[0] == '\0')
  {
    return @"";
  }
  char stackBuf[512];
  char *buf = stackBuf;
  size_t cap = sizeof(stackBuf);
  size_t need = ((size_t)maxChars * 4u) + 16u;
  if (need > cap)
  {
    buf = (char *)malloc(need);
    if (buf == NULL)
    {
      return @"";
    }
    cap = need;
  }
  (void)yw_shell_voice_tail_clamp_utf8(cStr, (size_t)maxChars, buf, cap);
  NSString *res = [NSString stringWithUTF8String:buf] ?: @"";
  if (buf != stackBuf)
  {
    free(buf);
  }
  return res;
}

static void yw_mac_draw_vector_mic(CGFloat cx, CGFloat cy, NSColor *color)
{
  /* 居中清晰矢量麦克风（胶囊头 6.4x10pt + U 型托架弧 + 底座，1:1 对齐微信语音条） */
  [color setFill];
  [color setStroke];
  NSRect head = NSMakeRect(cx - 3.2, cy - 2.0, 6.4, 10.0);
  [[NSBezierPath bezierPathWithRoundedRect:head xRadius:3.2 yRadius:3.2] fill];

  NSBezierPath *cradle = [NSBezierPath bezierPath];
  cradle.lineWidth = 1.5;
  cradle.lineCapStyle = NSLineCapStyleRound;
  [cradle appendBezierPathWithArcWithCenter:NSMakePoint(cx, cy + 1.2)
                                     radius:5.4
                                 startAngle:180.0
                                   endAngle:360.0
                                  clockwise:NO];
  [cradle stroke];

  NSBezierPath *stand = [NSBezierPath bezierPath];
  stand.lineWidth = 1.5;
  stand.lineCapStyle = NSLineCapStyleRound;
  [stand moveToPoint:NSMakePoint(cx, cy - 4.2)];
  [stand lineToPoint:NSMakePoint(cx, cy - 7.0)];
  [stand moveToPoint:NSMakePoint(cx - 3.2, cy - 7.0)];
  [stand lineToPoint:NSMakePoint(cx + 3.2, cy - 7.0)];
  [stand stroke];
}

@implementation YWMacVoiceBarView
{
  NSFont *_font;
  NSFont *_actFont;
  NSRect _actionBtnRect;
  NSRect _modeCapsuleRect;
  CGFloat _margin;
  NSSize _contentSize;
  CGFloat _smoothedEnv;
  CGFloat _barLevels[4];
  uint32_t _wavePhaseTick;
  BOOL _dragging;
  BOOL _draggedBeyondThreshold;
  NSPoint _dragStartScreen;
  NSPoint _dragStartOrigin;
}

- (CGFloat)smoothedEnvelope
{
  return _smoothedEnv;
}

- (void)resetLevelHistory
{
  memset(_barLevels, 0, sizeof(_barLevels));
  _smoothedEnv = 0.0;
  _wavePhaseTick = 0u;
  _audioLevel = 0u;
}

- (void)setAudioLevel:(uint8_t)audioLevel
{
  _audioLevel = audioLevel;
  CGFloat target = (CGFloat)audioLevel;
  /* 上升快跟随，下降按指数平滑回落（~200ms 归回基线，闭嘴绝不卡死在最后高点） */
  if (target >= _smoothedEnv)
  {
    _smoothedEnv = _smoothedEnv + (target - _smoothedEnv) * 0.68;
  }
  else
  {
    _smoothedEnv = target + (_smoothedEnv - target) * 0.72;
    if (_smoothedEnv < 0.5 && target < 0.5)
    {
      _smoothedEnv = 0.0;
    }
  }
  _barLevels[3] = _barLevels[2] * 0.90;
  _barLevels[2] = _barLevels[1] * 0.92;
  _barLevels[1] = _barLevels[0] * 0.94;
  _barLevels[0] = _smoothedEnv;
  for (int k = 0; k < 4; k++)
  {
    if (_barLevels[k] < 0.4 && _smoothedEnv < 0.4)
    {
      _barLevels[k] = 0.0;
    }
  }
  _wavePhaseTick++;
}

- (CGFloat)barHeightAtIndex:(NSUInteger)index
{
  static const CGFloat s_weights[4] = {1.00, 0.88, 0.72, 0.56};
  static const CGFloat s_breathAmp[4] = {1.70, 1.45, 1.15, 0.85};
  NSUInteger k = (index < 4u) ? index : 3u;
  CGFloat lvl = _barLevels[k];
  /* 录音聆听态柔和正弦呼吸微律动（3.6..7.0pt），静音期轻柔呼吸，开口无缝跃升至真实电平 */
  CGFloat phase = (CGFloat)_wavePhaseTick * 0.20 - (CGFloat)k * 0.85;
  CGFloat breath = 3.6 + s_breathAmp[k] * (1.0 + sin(phase));
  CGFloat speech = 4.0 + 22.0 * MIN(1.0, MAX(0.0, lvl / 100.0)) * s_weights[k];
  return (speech > breath) ? speech : breath;
}

- (NSRect)modeCapsuleRect
{
  return _modeCapsuleRect;
}

- (BOOL)showsModeCapsule
{
  /* #472: 纯本地单模型模式自带口误自纠与分点换行，彻底隐藏录音胶囊右侧冗余整理档位标签 */
  return NO;
}

- (NSString *)modeCapsuleLabel
{
  NSString *lStr = @"自动";
  if (_voiceLang == YWMacVoiceLangZH)
  {
    lStr = @"中文";
  }
  else if (_voiceLang == YWMacVoiceLangEN)
  {
    lStr = @"英文";
  }
  return [NSString stringWithFormat:@"%@ ▾", lStr];
}

- (instancetype)initWithFrame:(NSRect)frameRect
{
  self = [super initWithFrame:frameRect];
  if (self != nil)
  {
    _font = [NSFont systemFontOfSize:13.5];
    _actFont = [NSFont systemFontOfSize:12.0 weight:NSFontWeightSemibold];
    _margin = 10.0;
    _voiceLang = YWMacVoiceLangAuto;
    _actionBtnRect = NSZeroRect;
    _modeCapsuleRect = NSZeroRect;
    _contentSize = NSZeroSize;
    _smoothedEnv = 0.0;
    _wavePhaseTick = 0u;
    memset(_barLevels, 0, sizeof(_barLevels));
  }
  return self;
}

- (BOOL)resolvedDarkAppearance
{
  if (_forcedDarkAppearance != nil)
  {
    return _forcedDarkAppearance.boolValue;
  }
  return yw_mac_is_dark_appearance();
}

- (BOOL)hasBottomPill
{
  return (_voiceState == YWMacVoiceStateRec || _voiceState == YWMacVoiceStateAsr ||
          _pillToastText.length > 0);
}

- (BOOL)hasTopBubble
{
  if (_copyableText.length > 0 || _copiedFeedback || _warnText.length > 0)
  {
    return YES;
  }
  return (_voiceState != YWMacVoiceStateIdle && _showLivePreviewInRec && _previewText.length > 0);
}

- (NSString *)bubbleMainText
{
  if (_copyableText != nil && _copyableText.length > 0)
  {
    return _copyableText;
  }
  if (_copiedFeedback)
  {
    return @"已复制";
  }
  if (_warnText != nil && _warnText.length > 0)
  {
    return _warnText;
  }
  if (_showLivePreviewInRec && _previewText.length > 0)
  {
    return _previewText;
  }
  return @"";
}

- (NSString *)pillStatusText
{
  if (_pillToastText.length > 0)
  {
    return _pillToastText;
  }
  switch (_voiceState)
  {
  case YWMacVoiceStateAsr:
    return @"转写中…";
  default:
    return @"";
  }
}

- (NSString *)statusText
{
  NSString *b = [self bubbleMainText];
  if (b.length > 0)
  {
    return b;
  }
  NSString *p = [self pillStatusText];
  return (p.length > 0) ? p : @"";
}

- (NSString *)actionLabel
{
  if (_copiedFeedback)
  {
    return (_copiedFeedbackLabel.length > 0) ? _copiedFeedbackLabel : @"已复制";
  }
  if (_copyableText != nil && _copyableText.length > 0)
  {
    return @"复制";
  }
  return @"";
}

- (NSSize)measureBottomPillSize
{
  if (![self hasBottomPill])
  {
    return NSZeroSize;
  }
  CGFloat pillH = 38.0;
  if (_voiceState == YWMacVoiceStateRec)
  {
    return NSMakeSize(108.0, pillH);
  }
  NSString *ptxt = [self pillStatusText];
  NSDictionary *attrs = @{NSFontAttributeName : _actFont};
  CGFloat tw = ceil([ptxt sizeWithAttributes:attrs].width);
  CGFloat minW = (_pillToastText.length > 0) ? 142.0 : 108.0;
  return NSMakeSize(MAX(minW, tw + 36.0), pillH);
}

- (NSString *)renderedBubbleText
{
  if (_copyableText != nil && _copyableText.length > 0)
  {
    NSString *clamped = yw_mac_tail_preview_text(_copyableText, 16u);
    return (clamped.length > 0) ? clamped : @"已复制";
  }
  if (_copiedFeedback)
  {
    return @"已复制";
  }
  if (_warnText != nil && _warnText.length > 0)
  {
    return _warnText;
  }
  if (_showLivePreviewInRec && _previewText.length > 0)
  {
    return yw_mac_tail_preview_text(_previewText, 16u);
  }
  return @"";
}

- (NSSize)measureBubbleSize
{
  if (![self hasTopBubble])
  {
    return NSZeroSize;
  }
  NSString *txt = [self renderedBubbleText];
  CGFloat txtW = ceil([txt sizeWithAttributes:@{NSFontAttributeName : _font}].width);
  CGFloat actW = 0.0;
  if (_copyableText.length > 0 || _copiedFeedback)
  {
    NSString *act = [self actionLabel];
    if (act.length > 0)
    {
      actW = ceil([act sizeWithAttributes:@{NSFontAttributeName : _actFont}].width) + 16.0;
    }
  }
  CGFloat w = 14.0 + 8.0 + 8.0 + txtW + (actW > 0.0 ? (10.0 + actW) : 0.0) + 14.0;
  CGFloat maxW = 400.0;
  if (w > maxW)
  {
    w = maxW;
  }
  CGFloat bh = [self hasBottomPill] ? 34.0 : 38.0;
  return NSMakeSize(w, bh);
}

- (NSSize)measureFittingSize
{
  NSSize pillSz = [self measureBottomPillSize];
  NSSize bubSz = [self measureBubbleSize];
  CGFloat gap = (pillSz.height > 0.0 && bubSz.height > 0.0) ? 6.0 : 0.0;
  CGFloat w = MAX(pillSz.width, bubSz.width);
  CGFloat h = pillSz.height + gap + bubSz.height;
  if (w < 1.0)
  {
    w = 108.0;
  }
  if (h < 1.0)
  {
    h = 38.0;
  }
  _contentSize = NSMakeSize(w + _margin * 2.0, h + _margin * 2.0);
  return _contentSize;
}

- (void)drawRect:(NSRect)dirtyRect
{
  (void)dirtyRect;
  if (![self hasBottomPill] && ![self hasTopBubble])
  {
    return;
  }
  [self measureFittingSize];
  BOOL isDark = [self resolvedDarkAppearance];
  NSColor *gold = [YWMacTheme reedGoldColor];
  NSSize pillSz = [self measureBottomPillSize];
  NSSize bubSz = [self measureBubbleSize];
  CGFloat midX = _contentSize.width / 2.0;

  _modeCapsuleRect = NSZeroRect;
  _actionBtnRect = NSZeroRect;

  /* 1. 底部极简高对比小药丸（固定锚定在 y = _margin，上方气泡出现时底部药丸纹丝不动） */
  if (pillSz.height > 0.0)
  {
    NSRect pillRect =
        NSMakeRect(round(midX - pillSz.width / 2.0), _margin, pillSz.width, pillSz.height);
    CGFloat radius = pillSz.height / 2.0;
    NSColor *pillBg = isDark ? [NSColor colorWithSRGBRed:0.15 green:0.16 blue:0.19 alpha:0.96]
                             : [NSColor colorWithSRGBRed:0.11 green:0.12 blue:0.15 alpha:0.95];
    NSColor *pillBorder = (_voiceState == YWMacVoiceStateRec)
                              ? [NSColor colorWithSRGBRed:0.95 green:0.72 blue:0.02 alpha:0.55]
                              : [NSColor colorWithWhite:1.0 alpha:0.16];

    [NSGraphicsContext saveGraphicsState];
    NSShadow *sh = [[NSShadow alloc] init];
    sh.shadowColor = [NSColor colorWithWhite:0.0 alpha:(isDark ? 0.45 : 0.24)];
    sh.shadowBlurRadius = 10.0;
    sh.shadowOffset = NSMakeSize(0.0, -2.0);
    [sh set];
    [pillBg setFill];
    [[NSBezierPath bezierPathWithRoundedRect:pillRect xRadius:radius yRadius:radius] fill];
    [NSGraphicsContext restoreGraphicsState];

    [pillBorder setStroke];
    [[NSBezierPath bezierPathWithRoundedRect:NSInsetRect(pillRect, 0.5, 0.5)
                                     xRadius:(radius - 0.5)
                                     yRadius:(radius - 0.5)] stroke];

    CGFloat pMidX = NSMidX(pillRect);
    CGFloat pMidY = NSMidY(pillRect);

    if (_voiceState == YWMacVoiceStateRec)
    {
      /* 微信级极简录音药丸：仅 |||| 🎙 ||||，零文字零干扰；30fps 8 柱对称大振幅音浪 (4..26pt) */
      yw_mac_draw_vector_mic(pMidX, pMidY, [NSColor colorWithWhite:1.0 alpha:0.96]);

      CGFloat barW = 3.5;
      CGFloat step = 6.5;
      CGFloat innerGap = 10.0;
      for (int k = 0; k < 4; k++)
      {
        CGFloat lvl = _barLevels[k];
        CGFloat bh = [self barHeightAtIndex:(NSUInteger)k];
        CGFloat alpha = (lvl < 5.0) ? (0.48 + 0.16 * MIN(1.0, MAX(0.0, (bh - 3.6) / 3.4))) : 1.0;
        NSColor *barCol = (alpha >= 0.99) ? gold : [gold colorWithAlphaComponent:alpha];
        [barCol setFill];

        CGFloat rx = pMidX + innerGap + k * step;
        CGFloat lx = pMidX - innerGap - barW - k * step;
        NSRect rBar = NSMakeRect(rx, pMidY - bh / 2.0, barW, bh);
        NSRect lBar = NSMakeRect(lx, pMidY - bh / 2.0, barW, bh);
        [[NSBezierPath bezierPathWithRoundedRect:rBar xRadius:1.75 yRadius:1.75] fill];
        [[NSBezierPath bezierPathWithRoundedRect:lBar xRadius:1.75 yRadius:1.75] fill];
      }
    }
    else
    {
      NSString *ptxt = [self pillStatusText];
      NSDictionary *pAttrs = @{
        NSFontAttributeName : _actFont,
        NSForegroundColorAttributeName : [NSColor colorWithWhite:1.0 alpha:0.95]
      };
      NSSize ts = [ptxt sizeWithAttributes:pAttrs];
      CGFloat totalW = 6.0 + 7.0 + ceil(ts.width);
      CGFloat sx = round(pMidX - totalW / 2.0);
      [gold setFill];
      [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(sx, pMidY - 3.0, 6.0, 6.0)] fill];
      [ptxt drawAtPoint:NSMakePoint(sx + 13.0, pMidY - ts.height / 2.0) withAttributes:pAttrs];
    }
  }

  /* 2. 上方悬浮气泡（仅跨输入法/无框实时预览、自动复制反馈、警告提示时浮起，带小向下三角） */
  if (bubSz.height > 0.0)
  {
    BOOL hasPill = (pillSz.height > 0.0);
    CGFloat bubY = hasPill ? (_margin + pillSz.height + 6.0) : _margin;
    NSRect bubRect = NSMakeRect(round(midX - bubSz.width / 2.0), bubY, bubSz.width, bubSz.height);
    CGFloat bRad = hasPill ? 10.0 : (bubSz.height / 2.0);
    NSColor *bg = [YWMacTheme candidateBackgroundForDark:isDark];
    NSColor *fg = [YWMacTheme candidateForegroundForDark:isDark];
    NSColor *bBorder = [YWMacTheme candidateBorderForDark:isDark];

    [NSGraphicsContext saveGraphicsState];
    NSShadow *sh = [[NSShadow alloc] init];
    sh.shadowColor = [NSColor colorWithWhite:0.0 alpha:(isDark ? 0.38 : 0.16)];
    sh.shadowBlurRadius = 8.0;
    sh.shadowOffset = NSMakeSize(0.0, -2.0);
    [sh set];
    [bg setFill];
    [[NSBezierPath bezierPathWithRoundedRect:bubRect xRadius:bRad yRadius:bRad] fill];
    if (hasPill)
    {
      NSBezierPath *tri = [NSBezierPath bezierPath];
      [tri moveToPoint:NSMakePoint(midX - 5.0, bubY + 0.5)];
      [tri lineToPoint:NSMakePoint(midX + 5.0, bubY + 0.5)];
      [tri lineToPoint:NSMakePoint(midX, bubY - 4.5)];
      [tri closePath];
      [tri fill];
    }
    [NSGraphicsContext restoreGraphicsState];

    [bBorder setStroke];
    [[NSBezierPath bezierPathWithRoundedRect:NSInsetRect(bubRect, 0.5, 0.5)
                                     xRadius:(bRad - 0.5)
                                     yRadius:(bRad - 0.5)] stroke];

    CGFloat bx = NSMinX(bubRect) + 12.0;
    CGFloat bMidY = NSMidY(bubRect);
    [gold setFill];
    [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(bx, bMidY - 3.5, 7.0, 7.0)] fill];
    bx += 14.0;

    NSString *txt = [self renderedBubbleText];
    NSDictionary *txtAttrs = @{NSFontAttributeName : _font, NSForegroundColorAttributeName : fg};
    NSSize ts = [txt sizeWithAttributes:txtAttrs];
    [txt drawAtPoint:NSMakePoint(bx, bMidY - ts.height / 2.0) withAttributes:txtAttrs];
    bx += ceil(ts.width) + 10.0;

    if (_copyableText.length > 0 || _copiedFeedback)
    {
      NSString *act = [self actionLabel];
      if (act.length > 0)
      {
        NSDictionary *actAttrs = @{
          NSFontAttributeName : _actFont,
          NSForegroundColorAttributeName : [YWMacTheme candidateHighlightForegroundForDark:isDark]
        };
        NSSize asz = [act sizeWithAttributes:actAttrs];
        _actionBtnRect = NSMakeRect(bx, bMidY - 11.0, ceil(asz.width) + 14.0, 22.0);
        [[YWMacTheme candidateHighlightBackgroundForDark:isDark] setFill];
        [[NSBezierPath bezierPathWithRoundedRect:_actionBtnRect xRadius:5.0 yRadius:5.0] fill];
        [act drawAtPoint:NSMakePoint(NSMinX(_actionBtnRect) + 7.0, bMidY - asz.height / 2.0)
            withAttributes:actAttrs];
      }
    }
  }
}

- (void)showModeCapsuleMenuAtPoint:(NSPoint)pt
{
  __weak YWMacVoiceBarView *weakSelf = self;
  YWMacVoiceMenuConfig *cfg = [[YWMacVoiceMenuConfig alloc] init];
  cfg.title = @"语音设置";
  cfg.voiceLang = _voiceLang;
  cfg.voiceMicDevice = _voiceMicDevice;
  cfg.includeMicSubmenu = (_onSelectMicDevice != nil);
  cfg.onFetchAudioDevices = _onFetchAudioDevices;
  cfg.onSelectVoiceLang = ^(YWMacVoiceLang lang) {
    YWMacVoiceBarView *s = weakSelf;
    if (s == nil)
    {
      return;
    }
    s->_voiceLang = lang;
    s.needsDisplay = YES;
    if (s->_onSelectVoiceLang != nil)
    {
      s->_onSelectVoiceLang(lang);
    }
  };
  cfg.onSelectMicDevice = ^(NSString *dev) {
    YWMacVoiceBarView *s = weakSelf;
    if (s == nil)
    {
      return;
    }
    s->_voiceMicDevice = [dev copy];
    if (s->_onSelectMicDevice != nil)
    {
      s->_onSelectMicDevice(dev);
    }
  };
  if (_onCancel != nil && (_voiceState == YWMacVoiceStateRec || _voiceState == YWMacVoiceStateAsr))
  {
    cfg.extraActionTitle = @"取消语音";
    cfg.onExtraAction = ^{
      YWMacVoiceBarView *s = weakSelf;
      if (s != nil && s->_onCancel != nil)
      {
        s->_onCancel();
      }
    };
  }
  NSMenu *menu = yw_mac_voice_menu_build_context_menu(cfg);
  [menu popUpMenuPositioningItem:nil atLocation:pt inView:self];
}

- (void)showModeCapsuleMenu
{
  [self showModeCapsuleMenuAtPoint:NSMakePoint(NSMidX(self.bounds), _margin)];
}

- (void)mouseDown:(NSEvent *)event
{
  _dragging = NO;
  _draggedBeyondThreshold = NO;
  if (_copyableText.length > 0)
  {
    if (_onCopy != nil)
    {
      _onCopy(_copyableText);
    }
    return;
  }
  NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
  if (!NSIsEmptyRect(_modeCapsuleRect) && NSPointInRect(p, _modeCapsuleRect))
  {
    [self showModeCapsuleMenu];
    return;
  }
  if (NSPointInRect(p, _actionBtnRect))
  {
    if (_onCancel != nil)
    {
      _onCancel();
    }
    return;
  }
  if (self.window != nil)
  {
    _dragging = YES;
    _dragStartScreen = [NSEvent mouseLocation];
    _dragStartOrigin = self.window.frame.origin;
  }
}

- (void)mouseDragged:(NSEvent *)event
{
  (void)event;
  if (!_dragging || self.window == nil)
  {
    return;
  }
  NSPoint cur = [NSEvent mouseLocation];
  CGFloat dx = cur.x - _dragStartScreen.x;
  CGFloat dy = cur.y - _dragStartScreen.y;
  if (!_draggedBeyondThreshold && hypot(dx, dy) >= 5.0)
  {
    _draggedBeyondThreshold = YES;
  }
  if (!_draggedBeyondThreshold)
  {
    return;
  }
  NSPoint nextOrig = NSMakePoint(round(_dragStartOrigin.x + dx), round(_dragStartOrigin.y + dy));
  [self.window setFrameOrigin:nextOrig];
  if (_onDragMoved != nil)
  {
    _onDragMoved(self.window.frame);
  }
}

- (void)mouseUp:(NSEvent *)event
{
  (void)event;
  BOOL wasDragging = _dragging;
  BOOL didDrag = _draggedBeyondThreshold;
  _dragging = NO;
  _draggedBeyondThreshold = NO;
  if (wasDragging && didDrag && self.window != nil)
  {
    if (_onDragEnded != nil)
    {
      _onDragEnded(self.window.frame);
    }
    return;
  }
  /* 录音态下未拖拽左键单击 -> 停录 */
  if (wasDragging && !didDrag)
  {
    if (_voiceState == YWMacVoiceStateRec && _onStop != nil)
    {
      _onStop();
    }
  }
}

- (BOOL)shouldDismissOnRightClick
{
  /* YW-044: 与 Windows 1:1 对齐——空闲提示（复制兜底/轻提示/警告）一律右键直接关闭，不弹语音设置菜单；
   * 仅 REC/ASR 活跃语音态保留右键菜单。 */
  if (_voiceState == YWMacVoiceStateIdle)
  {
    return YES;
  }
  return (_copyableText.length > 0 || _copiedFeedback || _pillToastText.length > 0);
}

- (void)rightMouseDown:(NSEvent *)event
{
  if ([self shouldDismissOnRightClick])
  {
    if (_onDismiss != nil)
    {
      _onDismiss();
    }
    else if (self.window != nil)
    {
      [self.window orderOut:nil];
    }
    return;
  }
  NSPoint p = (event != nil) ? [self convertPoint:event.locationInWindow fromView:nil]
                             : NSMakePoint(NSMidX(self.bounds), _margin);
  [self showModeCapsuleMenuAtPoint:p];
}

- (nullable NSMenu *)menuForEvent:(NSEvent *)event
{
  (void)event;
  return nil;
}

- (BOOL)acceptsFirstMouse:(NSEvent *)event
{
  (void)event;
  return YES;
}

@end

@implementation YWMacVoiceWindow
{
  NSPanel *_panel;
  NSUInteger _hideToken;
  NSTimeInterval _pendingAutoHideDurationSec;
  uint64_t _lastUtterId;
  BOOL _hasFixedAnchor;
  NSPoint _anchorMidBottom;
  BOOL _hasLoadedRelativeAnchor;
  CGFloat _relX;
  CGFloat _bottomInset;
}

+ (void)setPersistAnchorForTesting:(BOOL)persist
{
  g_ywPersistVoiceAnchor = persist;
}

- (void)resetAnchorForTesting
{
  _hasFixedAnchor = NO;
  _anchorMidBottom = NSZeroPoint;
  _hasLoadedRelativeAnchor = NO;
  _relX = kYWVoiceDefaultRelX;
  _bottomInset = kYWVoiceDefaultBottomInset;
}

- (void)setAnchorMidBottomForTesting:(NSPoint)anchor
{
  _anchorMidBottom = anchor;
  _hasFixedAnchor = YES;
  if (_panel.isVisible)
  {
    NSRect cur = _panel.frame;
    NSRect moved = NSMakeRect(round(anchor.x - cur.size.width / 2.0), round(anchor.y),
                              cur.size.width, cur.size.height);
    [_panel setFrame:moved display:NO];
  }
}

- (void)setRelativeAnchorForTestingRelX:(CGFloat)relX bottomInset:(CGFloat)bottomInset
{
  _relX = relX;
  _bottomInset = bottomInset;
  _hasLoadedRelativeAnchor = YES;
  _hasFixedAnchor = NO;
}

+ (instancetype)sharedWindow
{
  static YWMacVoiceWindow *s_shared = nil;
  static dispatch_once_t s_once;
  dispatch_once(&s_once, ^{
    s_shared = [[YWMacVoiceWindow alloc] init];
  });
  return s_shared;
}

- (instancetype)init
{
  self = [super init];
  if (self != nil)
  {
    _relX = kYWVoiceDefaultRelX;
    _bottomInset = kYWVoiceDefaultBottomInset;
    _voiceView = [[YWMacVoiceBarView alloc] initWithFrame:NSZeroRect];
    __weak YWMacVoiceWindow *weakSelf = self;
    _voiceView.onDragMoved = ^(NSRect newFrame) {
      YWMacVoiceWindow *s = weakSelf;
      if (s != nil)
      {
        NSPoint pt = NSMakePoint(round(NSMidX(newFrame)), round(NSMinY(newFrame)));
        s->_anchorMidBottom = pt;
        s->_hasFixedAnchor = YES;
      }
    };
    _voiceView.onDragEnded = ^(NSRect finalFrame) {
      YWMacVoiceWindow *s = weakSelf;
      if (s != nil)
      {
        NSPoint centerPt = NSMakePoint(round(NSMidX(finalFrame)), round(NSMidY(finalFrame)));
        NSScreen *scr = [s screenForAnchorPoint:centerPt];
        NSPoint pt = NSMakePoint(round(NSMidX(finalFrame)), round(NSMinY(finalFrame)));
        if (scr != nil)
        {
          NSRect clamped = yw_mac_voice_clamp_frame_to_visible(finalFrame, scr.visibleFrame);
          if (s->_panel.isVisible && !NSEqualRects(clamped, s->_panel.frame))
          {
            [s->_panel setFrame:clamped display:NO];
          }
          pt = NSMakePoint(round(NSMidX(clamped)), round(NSMinY(clamped)));
          yw_mac_voice_anchor_to_relative(pt, scr.visibleFrame, &s->_relX, &s->_bottomInset);
        }
        s->_anchorMidBottom = pt;
        s->_hasFixedAnchor = YES;
        s->_hasLoadedRelativeAnchor = YES;
        if (g_ywPersistVoiceAnchor)
        {
          NSUserDefaults *ud = [NSUserDefaults standardUserDefaults];
          [ud setDouble:(double)pt.x forKey:kYWVoicePillXKey];
          [ud setDouble:(double)pt.y forKey:kYWVoicePillYKey];
          [ud setDouble:(double)s->_relX forKey:kYWVoicePillRelXKey];
          [ud setDouble:(double)s->_bottomInset forKey:kYWVoicePillBottomInsetKey];
        }
      }
    };
    _panel = [[NSPanel alloc]
        initWithContentRect:NSZeroRect
                  styleMask:(NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel)
                    backing:NSBackingStoreBuffered
                      defer:YES];
    _panel.level = (NSWindowLevel)(CGShieldingWindowLevel() - 1);
    _panel.opaque = NO;
    _panel.backgroundColor = [NSColor clearColor];
    _panel.hasShadow = NO;
    _panel.hidesOnDeactivate = NO;
    _panel.becomesKeyOnlyIfNeeded = YES;
    _panel.animationBehavior = NSWindowAnimationBehaviorNone;
    _panel.collectionBehavior = (NSWindowCollectionBehaviorCanJoinAllSpaces |
                                 NSWindowCollectionBehaviorFullScreenAuxiliary);
    _panel.contentView = _voiceView;
    [[NSNotificationCenter defaultCenter]
        addObserver:self
           selector:@selector(handleScreenParametersDidChange:)
               name:NSApplicationDidChangeScreenParametersNotification
             object:nil];
  }
  return self;
}

- (void)dealloc
{
  [[NSNotificationCenter defaultCenter] removeObserver:self];
}

- (BOOL)isVisible
{
  return _panel.isVisible;
}

- (BOOL)isCopyableMode
{
  return (_panel.isVisible && (_voiceView.copyableText.length > 0 || _voiceView.copiedFeedback));
}

- (NSPanel *)panel
{
  return _panel;
}

- (YWMacVoiceState)currentState
{
  return _voiceView.voiceState;
}

- (NSTimeInterval)pendingAutoHideDurationSec
{
  return _pendingAutoHideDurationSec;
}

- (NSRect)panelFrame
{
  return _panel.frame;
}

- (CGFloat)anchorRelX
{
  return _relX;
}

- (CGFloat)anchorBottomInset
{
  return _bottomInset;
}

- (NSPoint)anchorMidBottom
{
  return _anchorMidBottom;
}

- (NSScreen *)screenForAnchorPoint:(NSPoint)pt
{
  for (NSScreen *scr in [NSScreen screens])
  {
    if (NSPointInRect(pt, scr.frame))
    {
      return scr;
    }
  }
  return [NSScreen mainScreen] ?: [NSScreen screens].firstObject;
}

- (NSScreen *)activeScreenForPopup
{
  NSArray<NSScreen *> *screens = [NSScreen screens];
  if (screens.count == 0u)
  {
    return [NSScreen mainScreen];
  }
  NSPoint mousePt = [NSEvent mouseLocation];
  for (NSScreen *scr in screens)
  {
    if (NSPointInRect(mousePt, scr.frame))
    {
      return scr;
    }
  }
  return [NSScreen mainScreen] ?: screens.firstObject;
}

- (void)ensureRelativeAnchorLoaded
{
  if (_hasLoadedRelativeAnchor)
  {
    return;
  }
  _relX = kYWVoiceDefaultRelX;
  _bottomInset = kYWVoiceDefaultBottomInset;
  if (g_ywPersistVoiceAnchor)
  {
    NSUserDefaults *ud = [NSUserDefaults standardUserDefaults];
    if ([ud objectForKey:kYWVoicePillRelXKey] != nil &&
        [ud objectForKey:kYWVoicePillBottomInsetKey] != nil)
    {
      double rx = [ud doubleForKey:kYWVoicePillRelXKey];
      double bi = [ud doubleForKey:kYWVoicePillBottomInsetKey];
      if (isfinite(rx))
      {
        _relX = MIN(1.0, MAX(0.0, (CGFloat)rx));
      }
      if (isfinite(bi))
      {
        _bottomInset = MAX(0.0, (CGFloat)bi);
      }
    }
    else if ([ud objectForKey:kYWVoicePillXKey] != nil &&
             [ud objectForKey:kYWVoicePillYKey] != nil)
    {
      /* 向后兼容旧版绝对坐标：落在当前某屏 visibleFrame 内时自动换算为相对偏移 */
      NSPoint saved = NSMakePoint((CGFloat)[ud doubleForKey:kYWVoicePillXKey],
                                  (CGFloat)[ud doubleForKey:kYWVoicePillYKey]);
      for (NSScreen *scr in [NSScreen screens])
      {
        if (NSPointInRect(saved, scr.visibleFrame))
        {
          yw_mac_voice_anchor_to_relative(saved, scr.visibleFrame, &_relX, &_bottomInset);
          break;
        }
      }
    }
  }
  _hasLoadedRelativeAnchor = YES;
}

- (void)handleScreenParametersDidChange:(NSNotification *)note
{
  (void)note;
  if (![NSThread isMainThread])
  {
    __weak YWMacVoiceWindow *weakSelf = self;
    dispatch_async(dispatch_get_main_queue(), ^{
      YWMacVoiceWindow *s = weakSelf;
      if (s != nil)
      {
        [s repositionForCurrentScreensIfVisible];
      }
    });
    return;
  }
  [self repositionForCurrentScreensIfVisible];
}

- (void)repositionForCurrentScreensIfVisible
{
  [self ensureRelativeAnchorLoaded];
  if (!_panel.isVisible)
  {
    _hasFixedAnchor = NO;
    return;
  }
  NSScreen *scr = nil;
  if (_hasFixedAnchor)
  {
    for (NSScreen *candidate in [NSScreen screens])
    {
      if (NSPointInRect(_anchorMidBottom, candidate.frame))
      {
        scr = candidate;
        break;
      }
    }
  }
  if (scr == nil)
  {
    scr = [self activeScreenForPopup];
  }
  if (scr == nil)
  {
    return;
  }
  NSSize sz = [_voiceView measureFittingSize];
  NSRect targetFrame =
      yw_mac_voice_frame_for_relative_anchor(_relX, _bottomInset, sz, scr.visibleFrame);
  _anchorMidBottom = NSMakePoint(round(NSMidX(targetFrame)), round(NSMinY(targetFrame)));
  _hasFixedAnchor = YES;
  if (!NSEqualRects(_panel.frame, targetFrame))
  {
    [_panel setFrame:targetFrame display:YES];
  }
  _voiceView.needsDisplay = YES;
  [_voiceView displayIfNeeded];
}

- (void)layoutAndShowAtCaret:(NSRect)caret
{
  (void)caret;
  [self ensureRelativeAnchorLoaded];
  BOOL becomingVisible = !_panel.isVisible;
  NSSize sz = [_voiceView measureFittingSize];
  NSRect targetFrame = NSZeroRect;

  if (becomingVisible || !_hasFixedAnchor)
  {
    NSScreen *scr = [self activeScreenForPopup];
    if (scr != nil)
    {
      NSRect vf = scr.visibleFrame;
      targetFrame = yw_mac_voice_frame_for_relative_anchor(_relX, _bottomInset, sz, vf);
      _anchorMidBottom = NSMakePoint(round(NSMidX(targetFrame)), round(NSMinY(targetFrame)));
    }
    else
    {
      if (!_hasFixedAnchor)
      {
        _anchorMidBottom = NSMakePoint(720.0, 80.0);
      }
      targetFrame = NSMakeRect(round(_anchorMidBottom.x - sz.width / 2.0),
                               round(_anchorMidBottom.y), sz.width, sz.height);
    }
    _hasFixedAnchor = YES;
  }
  else
  {
    NSPoint anchor = _anchorMidBottom;
    NSRect rawFrame =
        NSMakeRect(round(anchor.x - sz.width / 2.0), round(anchor.y), sz.width, sz.height);
    NSScreen *scr = [self screenForAnchorPoint:anchor];
    if (scr != nil)
    {
      targetFrame = yw_mac_voice_clamp_frame_to_visible(rawFrame, scr.visibleFrame);
    }
    else
    {
      targetFrame = rawFrame;
    }
  }
  if (_panel.isVisible && NSEqualRects(_panel.frame, targetFrame) && _panel.alphaValue >= 0.99)
  {
    _voiceView.needsDisplay = YES;
    return;
  }
  [NSAnimationContext
      runAnimationGroup:^(NSAnimationContext *ctx) {
        ctx.duration = 0.0;
        _panel.animator.alphaValue = 1.0;
      }
      completionHandler:nil];
  _panel.alphaValue = 1.0;
  [_panel setFrame:targetFrame display:NO];
  _voiceView.needsDisplay = YES;
  [_voiceView displayIfNeeded];
  if (!_panel.isVisible)
  {
    [_panel orderFrontRegardless];
  }
}

- (void)updateWithVoiceEvent:(YWMacVoiceEvent *)event
                       caret:(NSRect)caret
                    onCancel:(void (^_Nullable)(void))onCancel
{
  if (event == nil || event.state == YWMacVoiceStateIdle)
  {
    [self hide];
    return;
  }
  _hideToken++;
  _pendingAutoHideDurationSec = 0.0;
  BOOL sameRecHeartbeat =
      (event.state == YWMacVoiceStateRec && _voiceView.voiceState == YWMacVoiceStateRec &&
       event.utterId == _lastUtterId);
  if (!sameRecHeartbeat && event.state == YWMacVoiceStateRec)
  {
    [_voiceView resetLevelHistory];
  }
  _lastUtterId = event.utterId;
  _voiceView.voiceState = event.state;
  _voiceView.audioLevel = event.audioLevel;
  NSString *prevPreview = _voiceView.previewText;
  if (event.rawText.length > 0)
  {
    _voiceView.previewText = event.rawText;
  }
  else if (!sameRecHeartbeat)
  {
    _voiceView.previewText = nil;
  }
  _voiceView.pillToastText = nil;
  _voiceView.copyableText = nil;
  _voiceView.copiedFeedbackLabel = nil;
  _voiceView.copiedFeedback = NO;
  if (event.warnCode == YW_ERR_VOICE_TIME_WARN)
  {
    _voiceView.warnText = @"单次录音即将达 30 分钟上限";
  }
  else if (event.state == YWMacVoiceStateRec && event.warnCode == YW_ERR_MIC_BUSY)
  {
    _voiceView.warnText = @"所选麦克风不可用，已切回系统默认";
  }
  else if (!sameRecHeartbeat)
  {
    _voiceView.warnText = nil;
  }
  else if (event.warnCode == 0 && event.rawText.length > 0 &&
           ![event.rawText isEqualToString:(prevPreview ?: @"")] &&
           [_voiceView.warnText isEqualToString:@"所选麦克风不可用，已切回系统默认"])
  {
    _voiceView.warnText = nil;
  }
  _voiceView.onCancel = onCancel;
  _voiceView.onCopy = nil;
  _voiceView.onDismiss = nil;

  [self layoutAndShowAtCaret:caret];
}

- (void)syncVoiceLang:(YWMacVoiceLang)voiceLang
         onSelectLang:(void (^_Nullable)(YWMacVoiceLang lang))onSelectLang
{
  _voiceView.voiceLang = voiceLang;
  _voiceView.onSelectVoiceLang = onSelectLang;
  if (_panel.isVisible)
  {
    [self layoutAndShowAtCaret:NSZeroRect];
  }
}

- (void)syncMicDevice:(nullable NSString *)micDevice
         fetchDevices:(NSArray<YWMacAudioDevice *> * (^_Nullable)(void))fetchDevices
          onSelectMic:(void (^_Nullable)(NSString *deviceName))onSelectMic
{
  _voiceView.voiceMicDevice = micDevice ?: @"";
  _voiceView.onFetchAudioDevices = fetchDevices;
  _voiceView.onSelectMicDevice = onSelectMic;
}

- (void)showCopyableResult:(NSString *)fullText
                     caret:(NSRect)caret
                pasteboard:(nullable NSPasteboard *)pasteboard
                    onCopy:(void (^_Nullable)(NSString *copiedText))onCopy
{
  [self showCopyableResult:fullText
                     caret:caret
               copiedLabel:nil
                pasteboard:pasteboard
                    onCopy:onCopy];
}

- (void)showCopyableResult:(NSString *)fullText
                     caret:(NSRect)caret
               copiedLabel:(nullable NSString *)copiedLabel
                pasteboard:(nullable NSPasteboard *)pasteboard
                    onCopy:(void (^_Nullable)(NSString *copiedText))onCopy
{
  if (fullText.length == 0)
  {
    [self hide];
    return;
  }
  /* 无输入框模式终态：立即自动写入剪贴板，浮条展示截尾预览 + 苇金「已复制」（点一下可重复制） */
  NSPasteboard *initPb = pasteboard ?: [NSPasteboard generalPasteboard];
  [initPb clearContents];
  [initPb setString:fullText forType:NSPasteboardTypeString];
  if (onCopy != nil)
  {
    onCopy(fullText);
  }

  _hideToken++;
  _pendingAutoHideDurationSec = 0.0;
  _voiceView.voiceState = YWMacVoiceStateIdle;
  [_voiceView resetLevelHistory];
  _voiceView.previewText = nil;
  _voiceView.warnText = nil;
  _voiceView.pillToastText = nil;
  _voiceView.showLivePreviewInRec = NO;
  _voiceView.copyableText = fullText;
  _voiceView.copiedFeedbackLabel = copiedLabel;
  _voiceView.copiedFeedback = YES;
  _voiceView.onCancel = nil;

  __weak YWMacVoiceWindow *weakSelf = self;
  _voiceView.onCopy = ^(NSString *textToCopy) {
    YWMacVoiceWindow *strongSelf = weakSelf;
    if (strongSelf == nil || textToCopy.length == 0)
    {
      return;
    }
    NSPasteboard *pb = pasteboard ?: [NSPasteboard generalPasteboard];
    [pb clearContents];
    [pb setString:textToCopy forType:NSPasteboardTypeString];
    if (onCopy != nil)
    {
      onCopy(textToCopy);
    }
    strongSelf->_hideToken++;
    strongSelf->_voiceView.copiedFeedback = YES;
    strongSelf->_pendingAutoHideDurationSec = 2.5;
    [strongSelf layoutAndShowAtCaret:caret];
    NSUInteger doneTok = strongSelf->_hideToken;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(2.5 * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
                     YWMacVoiceWindow *s2 = weakSelf;
                     if (s2 != nil && s2->_hideToken == doneTok)
                     {
                       [s2 hide];
                     }
                   });
  };
  _voiceView.onDismiss = ^{
    YWMacVoiceWindow *strongSelf = weakSelf;
    if (strongSelf != nil)
    {
      [strongSelf hide];
    }
  };

  [self layoutAndShowAtCaret:caret];

  /* YW-042: 无焦点复制兜底卡片统一 2.5s 自动收起（带额外指引文案时保留 3.5s） */
  NSTimeInterval autoHideSec = (copiedLabel.length > 0) ? 3.5 : 2.5;
  _pendingAutoHideDurationSec = autoHideSec;
  NSUInteger tok = _hideToken;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(autoHideSec * NSEC_PER_SEC)),
                 dispatch_get_main_queue(), ^{
                   YWMacVoiceWindow *strongSelf = weakSelf;
                   if (strongSelf != nil && strongSelf->_hideToken == tok)
                   {
                     [strongSelf hide];
                   }
                 });
}

- (void)showPillToast:(NSString *)message caret:(NSRect)caret durationSec:(NSTimeInterval)sec
{
  if (message.length == 0)
  {
    [self hide];
    return;
  }
  _hideToken++;
  _lastUtterId = 0u;
  _voiceView.voiceState = YWMacVoiceStateIdle;
  _voiceView.audioLevel = 0u;
  [_voiceView resetLevelHistory];
  _voiceView.previewText = nil;
  _voiceView.warnText = nil;
  _voiceView.pillToastText = message;
  _voiceView.copyableText = nil;
  _voiceView.copiedFeedbackLabel = nil;
  _voiceView.copiedFeedback = NO;
  _voiceView.showLivePreviewInRec = NO;
  _voiceView.onCancel = nil;
  _voiceView.onCopy = nil;
  __weak YWMacVoiceWindow *weakSelf = self;
  _voiceView.onDismiss = ^{
    YWMacVoiceWindow *strongSelf = weakSelf;
    if (strongSelf != nil)
    {
      [strongSelf hide];
    }
  };

  [self layoutAndShowAtCaret:caret];

  NSTimeInterval delay = (sec > 0.2) ? sec : 1.5;
  _pendingAutoHideDurationSec = delay;
  NSUInteger tok = _hideToken;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(delay * NSEC_PER_SEC)),
                 dispatch_get_main_queue(), ^{
                   YWMacVoiceWindow *strongSelf = weakSelf;
                   if (strongSelf == nil || strongSelf->_hideToken != tok)
                   {
                     return;
                   }
                   [NSAnimationContext
                       runAnimationGroup:^(NSAnimationContext *ctx) {
                         ctx.duration = 0.18;
                         strongSelf->_panel.animator.alphaValue = 0.0;
                       }
                       completionHandler:^{
                         YWMacVoiceWindow *s2 = weakSelf;
                         if (s2 != nil && s2->_hideToken == tok)
                         {
                           [s2 hide];
                         }
                       }];
                 });
}

- (void)showTemporaryWarning:(NSString *)message caret:(NSRect)caret durationSec:(NSTimeInterval)sec
{
  if (message.length == 0)
  {
    [self hide];
    return;
  }
  _hideToken++;
  _pendingAutoHideDurationSec = 0.0;
  _voiceView.voiceState = YWMacVoiceStateIdle;
  _voiceView.audioLevel = 0u;
  _voiceView.previewText = nil;
  _voiceView.warnText = message;
  _voiceView.pillToastText = nil;
  _voiceView.copyableText = nil;
  _voiceView.copiedFeedbackLabel = nil;
  _voiceView.copiedFeedback = NO;
  _voiceView.showLivePreviewInRec = NO;
  _voiceView.onCancel = nil;
  _voiceView.onCopy = nil;
  __weak YWMacVoiceWindow *weakSelf = self;
  _voiceView.onDismiss = ^{
    YWMacVoiceWindow *strongSelf = weakSelf;
    if (strongSelf != nil)
    {
      [strongSelf hide];
    }
  };

  [self layoutAndShowAtCaret:caret];

  NSTimeInterval delay = (sec > 0.2) ? sec : 2.5;
  _pendingAutoHideDurationSec = delay;
  NSUInteger tok = _hideToken;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(delay * NSEC_PER_SEC)),
                 dispatch_get_main_queue(), ^{
                   YWMacVoiceWindow *strongSelf = weakSelf;
                   if (strongSelf != nil && strongSelf->_hideToken == tok)
                   {
                     [strongSelf hide];
                   }
                 });
}

- (void)hide
{
  _hideToken++;
  _pendingAutoHideDurationSec = 0.0;
  _lastUtterId = 0u;
  _voiceView.voiceState = YWMacVoiceStateIdle;
  [_voiceView resetLevelHistory];
  _voiceView.previewText = nil;
  _voiceView.warnText = nil;
  _voiceView.pillToastText = nil;
  _voiceView.copyableText = nil;
  _voiceView.copiedFeedbackLabel = nil;
  _voiceView.copiedFeedback = NO;
  _voiceView.showLivePreviewInRec = NO;
  _voiceView.onDismiss = nil;
  [_panel orderOut:nil];
  _panel.alphaValue = 1.0;
}

@end
