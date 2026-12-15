/**
 ******************************************************************************
 * @file    yw_mac_cand_window.m
 * @brief   1:1 复刻 main.swift 的 7 候选精简条与 0.8s 独立中/英小块实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#import "yw_mac_cand_window.h"
#include <math.h>

NSArray<NSString *> *yw_mac_clamp_candidates(NSArray<NSString *> *items)
{
  if (items == nil || items.count == 0)
  {
    return @[];
  }
  if (items.count <= YW_MAC_CAND_MAX_ITEMS)
  {
    return [items copy];
  }
  return [items subarrayWithRange:NSMakeRange(0, YW_MAC_CAND_MAX_ITEMS)];
}

/* ==================== YWMacCandidateView ==================== */

@implementation YWMacCandidateView
{
  NSMutableArray<NSValue *> *_itemFrames;
  NSTrackingArea *_trackingArea;
  NSFont *_textFont;
  NSFont *_labelFont;
  CGFloat _padX;
  CGFloat _padY;
  CGFloat _gap;
  CGFloat _itemPadX;
  NSSize _contentSize;
  NSInteger _hoveredIndex;
}

- (instancetype)initWithFrame:(NSRect)frameRect
{
  self = [super initWithFrame:frameRect];
  if (self != nil)
  {
    _items = @[];
    _itemFrames = [NSMutableArray arrayWithCapacity:YW_MAC_CAND_MAX_ITEMS];
    _textFont = [NSFont systemFontOfSize:16.0];
    _labelFont = [NSFont systemFontOfSize:10.0];
    _padX = 8.0;
    _padY = 6.0;
    _gap = 6.0;
    _itemPadX = 7.0;
    _shadowMargin = 12.0;
    _contentSize = NSZeroSize;
    _hoveredIndex = -1;
    [self updateTrackingAreas];
  }
  return self;
}

- (void)updateTrackingAreas
{
  [super updateTrackingAreas];
  if (_trackingArea != nil)
  {
    [self removeTrackingArea:_trackingArea];
    _trackingArea = nil;
  }
  NSTrackingAreaOptions opts =
      (NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways |
       NSTrackingInVisibleRect);
  _trackingArea = [[NSTrackingArea alloc] initWithRect:NSZeroRect
                                               options:opts
                                                 owner:self
                                              userInfo:nil];
  [self addTrackingArea:_trackingArea];
}

- (void)setItems:(NSArray<NSString *> *)items
{
  _items = yw_mac_clamp_candidates(items);
  _hoveredIndex = -1;
  if (_highlightedIndex >= _items.count && _items.count > 0)
  {
    _highlightedIndex = 0;
  }
}

- (void)clearHover
{
  if (_hoveredIndex != -1)
  {
    _hoveredIndex = -1;
    self.needsDisplay = YES;
  }
}

- (BOOL)resolvedDarkAppearance
{
  if (_forcedDarkAppearance != nil)
  {
    return _forcedDarkAppearance.boolValue;
  }
  return yw_mac_is_dark_appearance();
}

- (NSSize)measureFittingSize
{
  [_itemFrames removeAllObjects];
  CGFloat x = _shadowMargin + _padX;
  CGFloat y = _shadowMargin + _padY;
  CGFloat h = ceil(_textFont.ascender - _textFont.descender) + 6.0;

  NSDictionary *textAttrs = @{NSFontAttributeName : _textFont};
  NSDictionary *labelAttrs = @{NSFontAttributeName : _labelFont};

  if (_modeLabel != nil)
  {
    /* 独立中/英小块：无外圈白底，仅与选中候选同款圆角块 */
    CGFloat w = ceil([_modeLabel sizeWithAttributes:textAttrs].width) + _itemPadX * 2.0;
    NSRect pillRect = NSMakeRect(_shadowMargin, _shadowMargin, w, h);
    [_itemFrames addObject:[NSValue valueWithRect:pillRect]];
    _contentSize = NSMakeSize(w + _shadowMargin * 2.0, h + _shadowMargin * 2.0);
    return _contentSize;
  }

  for (NSUInteger i = 0; i < _items.count; i++)
  {
    NSString *cand = _items[i];
    NSString *num = [NSString stringWithFormat:@"%lu", (unsigned long)(i + 1)];
    CGFloat lw = ceil([num sizeWithAttributes:labelAttrs].width);
    CGFloat tw = ceil([cand sizeWithAttributes:textAttrs].width);
    CGFloat w = _itemPadX + lw + 3.0 + tw + _itemPadX;
    [_itemFrames addObject:[NSValue valueWithRect:NSMakeRect(x, y, w, h)]];
    x += w + _gap;
  }

  CGFloat totalW =
      (_items.count > 0) ? (x - _gap + _padX + _shadowMargin) : (_shadowMargin * 2.0 + _padX * 2.0);
  _contentSize = NSMakeSize(totalW, h + (_padY + _shadowMargin) * 2.0);
  return _contentSize;
}

- (void)drawRect:(NSRect)dirtyRect
{
  (void)dirtyRect;
  if (_itemFrames.count == 0 && (_modeLabel != nil || _items.count > 0))
  {
    [self measureFittingSize];
  }

  BOOL isDark = [self resolvedDarkAppearance];
  NSColor *bg = [YWMacTheme candidateBackgroundForDark:isDark];
  NSColor *fg = [YWMacTheme candidateForegroundForDark:isDark];
  NSColor *hiBg = [YWMacTheme candidateHighlightBackgroundForDark:isDark];
  NSColor *hiFg = [YWMacTheme candidateHighlightForegroundForDark:isDark];
  NSColor *hoverBg = [YWMacTheme candidateHoverBackgroundForDark:isDark];

  if (_modeLabel != nil && _itemFrames.count > 0)
  {
    NSRect f = _itemFrames[0].rectValue;
    [NSGraphicsContext saveGraphicsState];
    NSShadow *sh = [[NSShadow alloc] init];
    sh.shadowColor = [NSColor colorWithWhite:0.0 alpha:0.25];
    sh.shadowBlurRadius = 6.0;
    sh.shadowOffset = NSMakeSize(0.0, -1.0);
    [sh set];
    [hiBg setFill];
    [[NSBezierPath bezierPathWithRoundedRect:f xRadius:5.0 yRadius:5.0] fill];
    [NSGraphicsContext restoreGraphicsState];

    NSDictionary *attrs = @{NSFontAttributeName : _textFont, NSForegroundColorAttributeName : hiFg};
    NSSize sz = [_modeLabel sizeWithAttributes:attrs];
    [_modeLabel drawAtPoint:NSMakePoint(NSMidX(f) - sz.width / 2.0, NSMidY(f) - sz.height / 2.0)
             withAttributes:attrs];
    return;
  }

  if (_items.count == 0)
  {
    return;
  }

  NSRect box =
      NSMakeRect(_shadowMargin, _shadowMargin, MAX(0.0, _contentSize.width - _shadowMargin * 2.0),
                 MAX(0.0, _contentSize.height - _shadowMargin * 2.0));

  [NSGraphicsContext saveGraphicsState];
  NSShadow *shadow = [[NSShadow alloc] init];
  shadow.shadowColor = [NSColor colorWithWhite:0.0 alpha:(isDark ? 0.38 : 0.22)];
  shadow.shadowBlurRadius = 9.0;
  shadow.shadowOffset = NSMakeSize(0.0, -2.0);
  [shadow set];
  [bg setFill];
  [[NSBezierPath bezierPathWithRoundedRect:box xRadius:9.0 yRadius:9.0] fill];
  [NSGraphicsContext restoreGraphicsState];

  [[YWMacTheme candidateBorderForDark:isDark] setStroke];
  [[NSBezierPath bezierPathWithRoundedRect:NSInsetRect(box, 0.5, 0.5) xRadius:9.0
                                   yRadius:9.0] stroke];

  for (NSUInteger i = 0; i < _items.count && i < _itemFrames.count; i++)
  {
    NSRect f = _itemFrames[i].rectValue;
    BOOL on = (i == _highlightedIndex);
    BOOL hovered = (!on && _hoveredIndex >= 0 && (NSUInteger)_hoveredIndex == i);
    if (on)
    {
      [hiBg setFill];
      [[NSBezierPath bezierPathWithRoundedRect:f xRadius:5.0 yRadius:5.0] fill];
    }
    else if (hovered)
    {
      [hoverBg setFill];
      [[NSBezierPath bezierPathWithRoundedRect:f xRadius:5.0 yRadius:5.0] fill];
    }
    NSColor *color = on ? hiFg : fg;
    NSString *num = [NSString stringWithFormat:@"%lu", (unsigned long)(i + 1)];
    NSString *cand = _items[i];
    NSDictionary *numAttrs = @{
      NSFontAttributeName : _labelFont,
      NSForegroundColorAttributeName : [color colorWithAlphaComponent:0.55]
    };
    NSDictionary *candAttrs =
        @{NSFontAttributeName : _textFont, NSForegroundColorAttributeName : color};
    NSSize ls = [num sizeWithAttributes:numAttrs];
    NSSize ts = [cand sizeWithAttributes:candAttrs];
    [num drawAtPoint:NSMakePoint(NSMinX(f) + _itemPadX, NSMidY(f) - ts.height / 2.0 + 2.0)
        withAttributes:numAttrs];
    [cand drawAtPoint:NSMakePoint(NSMinX(f) + _itemPadX + ls.width + 3.0,
                                  NSMidY(f) - ts.height / 2.0)
        withAttributes:candAttrs];
  }
}

- (NSInteger)candidateIndexAtPoint:(NSPoint)point
{
  if (_modeLabel != nil)
  {
    return -1;
  }
  for (NSUInteger i = 0; i < _itemFrames.count; i++)
  {
    if (NSPointInRect(point, _itemFrames[i].rectValue))
    {
      return (NSInteger)i;
    }
  }
  return -1;
}

- (void)mouseMoved:(NSEvent *)event
{
  if (event == nil)
  {
    return;
  }
  NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
  NSInteger next = [self candidateIndexAtPoint:p];
  if (next != _hoveredIndex)
  {
    _hoveredIndex = next;
    self.needsDisplay = YES;
  }
}

- (void)mouseExited:(NSEvent *)event
{
  (void)event;
  [self clearHover];
}

- (void)mouseDown:(NSEvent *)event
{
  NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
  NSInteger idx = [self candidateIndexAtPoint:p];
  if (idx >= 0 && _onSelect != nil)
  {
    _onSelect((NSUInteger)idx);
  }
}

- (BOOL)acceptsFirstMouse:(NSEvent *)event
{
  (void)event;
  return YES;
}

@end

/* ==================== YWMacCandidateWindow ==================== */

@implementation YWMacCandidateWindow
{
  NSPanel *_panel;
  BOOL _hasAnchor;
  NSRect _anchorCaret;
}

+ (instancetype)sharedWindow
{
  static YWMacCandidateWindow *s_shared = nil;
  static dispatch_once_t s_once;
  dispatch_once(&s_once, ^{
    s_shared = [[YWMacCandidateWindow alloc] init];
  });
  return s_shared;
}

- (instancetype)init
{
  self = [super init];
  if (self != nil)
  {
    _capsuleDurationSec = YW_MAC_CAPSULE_DURATION_SEC;
    _candidateView = [[YWMacCandidateView alloc] initWithFrame:NSZeroRect];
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
    _panel.acceptsMouseMovedEvents = YES;
    _panel.animationBehavior = NSWindowAnimationBehaviorNone;
    _panel.collectionBehavior = (NSWindowCollectionBehaviorCanJoinAllSpaces |
                                 NSWindowCollectionBehaviorFullScreenAuxiliary);
    _panel.contentView = _candidateView;
  }
  return self;
}

- (BOOL)isVisible
{
  return _panel.isVisible;
}

- (void)placeNearCaret:(NSRect)caret
{
  NSSize size = [_candidateView measureFittingSize];
  CGFloat m = _candidateView.shadowMargin;
  NSPoint origin = NSMakePoint(NSMinX(caret) - m, NSMinY(caret) - 6.0 - size.height + m);

  NSScreen *targetScreen = [NSScreen mainScreen];
  NSPoint caretMid = NSMakePoint(NSMidX(caret), NSMidY(caret));
  for (NSScreen *sc in [NSScreen screens])
  {
    if (NSPointInRect(caretMid, sc.frame))
    {
      targetScreen = sc;
      break;
    }
  }
  if (targetScreen != nil)
  {
    NSRect vf = targetScreen.visibleFrame;
    if (origin.x + size.width - m > NSMaxX(vf))
    {
      origin.x = NSMaxX(vf) - size.width + m - 4.0;
    }
    if (origin.x + m < NSMinX(vf))
    {
      origin.x = NSMinX(vf) + 4.0 - m;
    }
    if (origin.y + m < NSMinY(vf))
    {
      origin.y = NSMaxY(caret) + 6.0 - m;
    }
  }

  /* 1:1 复刻 main.swift 固定宽防缩放抖动技巧：透明宽窗仅重绘内容 */
  CGFloat width = MAX(_panel.frame.size.width, MAX(size.width, 1200.0));
  NSRect frame = NSMakeRect(round(origin.x), round(origin.y), width, size.height);
  if (!NSEqualRects(frame, _panel.frame))
  {
    [_panel setFrame:frame display:NO];
  }
  _candidateView.needsDisplay = YES;
  [_candidateView displayIfNeeded];
  if (!_panel.isVisible)
  {
    [_panel orderFrontRegardless];
  }
}

- (void)showCandidates:(NSArray<NSString *> *)items
           highlighted:(NSUInteger)highlighted
                 caret:(NSRect)caret
              onSelect:(void (^)(NSUInteger index))onSelect
{
  _flashToken++;
  _candidateView.modeLabel = nil;
  _candidateView.items = items;
  _candidateView.highlightedIndex = highlighted;
  [_candidateView clearHover];
  _candidateView.onSelect = onSelect;

  if (!_hasAnchor)
  {
    _hasAnchor = YES;
    _anchorCaret = caret;
  }
  [self placeNearCaret:_anchorCaret];
}

- (void)flashModeLabel:(NSString *)label caret:(NSRect)caret
{
  _flashToken++;
  NSUInteger token = _flashToken;
  _hasAnchor = NO;
  _candidateView.items = @[];
  _candidateView.modeLabel = label;
  [_candidateView clearHover];
  [self placeNearCaret:caret];

  __weak YWMacCandidateWindow *weakSelf = self;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(_capsuleDurationSec * NSEC_PER_SEC)),
                 dispatch_get_main_queue(), ^{
                   YWMacCandidateWindow *strongSelf = weakSelf;
                   if (strongSelf != nil && strongSelf.flashToken == token)
                   {
                     [strongSelf hide];
                   }
                 });
}

- (void)hide
{
  _flashToken++;
  _hasAnchor = NO;
  _candidateView.modeLabel = nil;
  [_candidateView clearHover];
  [_panel orderOut:nil];
}

@end
