/**
 ******************************************************************************
 * @file    yw_mac_share_map_view.m
 * @brief   macOS 键鼠共享设备模型与实心单色剪影拓扑拖拽画布实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#import "yw_mac_share_map_view.h"
#import "yw_mac_theme.h"
#include <math.h>

@implementation YWMacSharePeer
@end

@implementation YWMacShareFound
@end

@implementation YWMacShareJob
@end

/* ==================== 实心单色系统剪影绘制 + 拖拽摆位画布 ==================== */

@implementation YWMacShareMapView
{
  NSString *_dragPeerId;
  NSPoint _dragCurPt;
  NSString *_dropTargetPeerId;
  NSString *_contextPeerId;
}

- (instancetype)initWithFrame:(NSRect)frameRect
{
  self = [super initWithFrame:frameRect];
  if (self != nil)
  {
    _peers = @[];
    [self registerForDraggedTypes:@[ NSPasteboardTypeFileURL ]];
  }
  return self;
}

- (BOOL)isFlipped
{
  return YES;
}

static NSPoint yw_pt24(CGFloat x, CGFloat y, NSRect r)
{
  return NSMakePoint(r.origin.x + (x / 24.0) * r.size.width,
                     r.origin.y + (y / 24.0) * r.size.height);
}

+ (NSBezierPath *)solidSilhouettePathForOS:(uint8_t)osKind inRect:(NSRect)r
{
  NSBezierPath *p = [NSBezierPath bezierPath];
  if (osKind == 2u)
  {
    /* Windows：透视四格视窗（精确对齐原型 ICON_SETS.solid[2]） */
    [p moveToPoint:yw_pt24(3.5, 5.8, r)];
    [p lineToPoint:yw_pt24(10.6, 4.84, r)];
    [p lineToPoint:yw_pt24(10.6, 11.3, r)];
    [p lineToPoint:yw_pt24(3.5, 11.3, r)];
    [p closePath];

    [p moveToPoint:yw_pt24(12.0, 4.65, r)];
    [p lineToPoint:yw_pt24(20.5, 3.5, r)];
    [p lineToPoint:yw_pt24(20.5, 11.3, r)];
    [p lineToPoint:yw_pt24(12.0, 11.3, r)];
    [p closePath];

    [p moveToPoint:yw_pt24(3.5, 12.7, r)];
    [p lineToPoint:yw_pt24(10.6, 12.7, r)];
    [p lineToPoint:yw_pt24(10.6, 19.16, r)];
    [p lineToPoint:yw_pt24(3.5, 18.2, r)];
    [p closePath];

    [p moveToPoint:yw_pt24(12.0, 12.7, r)];
    [p lineToPoint:yw_pt24(20.5, 12.7, r)];
    [p lineToPoint:yw_pt24(20.5, 20.5, r)];
    [p lineToPoint:yw_pt24(12.0, 19.35, r)];
    [p closePath];
    return p;
  }
  if (osKind == 3u)
  {
    /* Linux：镂空肚皮小企鹅 + 双眼 + 嘴 + 双脚（even-odd 填充） */
    p.windingRule = NSWindingRuleEvenOdd;
    [p moveToPoint:yw_pt24(12.0, 2.7, r)];
    [p curveToPoint:yw_pt24(7.9, 7.0, r)
        controlPoint1:yw_pt24(9.4, 2.7, r)
        controlPoint2:yw_pt24(7.9, 4.5, r)];
    [p curveToPoint:yw_pt24(5.9, 11.7, r)
        controlPoint1:yw_pt24(7.9, 8.4, r)
        controlPoint2:yw_pt24(7.1, 9.8, r)];
    [p curveToPoint:yw_pt24(6.1, 17.5, r)
        controlPoint1:yw_pt24(4.8, 13.5, r)
        controlPoint2:yw_pt24(4.8, 15.8, r)];
    [p curveToPoint:yw_pt24(12.0, 19.6, r)
        controlPoint1:yw_pt24(7.1, 18.8, r)
        controlPoint2:yw_pt24(8.9, 19.6, r)];
    [p curveToPoint:yw_pt24(17.9, 17.5, r)
        controlPoint1:yw_pt24(15.1, 19.6, r)
        controlPoint2:yw_pt24(16.9, 18.8, r)];
    [p curveToPoint:yw_pt24(18.1, 11.7, r)
        controlPoint1:yw_pt24(19.2, 15.8, r)
        controlPoint2:yw_pt24(19.2, 13.5, r)];
    [p curveToPoint:yw_pt24(16.1, 7.0, r)
        controlPoint1:yw_pt24(16.9, 9.8, r)
        controlPoint2:yw_pt24(16.1, 8.4, r)];
    [p curveToPoint:yw_pt24(12.0, 2.7, r)
        controlPoint1:yw_pt24(16.1, 4.5, r)
        controlPoint2:yw_pt24(14.6, 2.7, r)];
    [p closePath];
    /* 镂空肚皮 */
    NSRect belly = NSMakeRect(r.origin.x + (8.7 / 24.0) * r.size.width,
                              r.origin.y + (10.5 / 24.0) * r.size.height,
                              (6.6 / 24.0) * r.size.width, (7.5 / 24.0) * r.size.height);
    [p appendBezierPathWithOvalInRect:belly];
    /* 双眼 */
    CGFloat eyeD = (1.7 / 24.0) * r.size.width;
    [p appendBezierPathWithOvalInRect:NSMakeRect(r.origin.x + (9.65 / 24.0) * r.size.width,
                                                 r.origin.y + (5.5 / 24.0) * r.size.height, eyeD,
                                                 eyeD)];
    [p appendBezierPathWithOvalInRect:NSMakeRect(r.origin.x + (12.65 / 24.0) * r.size.width,
                                                 r.origin.y + (5.5 / 24.0) * r.size.height, eyeD,
                                                 eyeD)];
    /* 小嘴 */
    [p moveToPoint:yw_pt24(10.6, 7.9, r)];
    [p lineToPoint:yw_pt24(13.4, 7.9, r)];
    [p lineToPoint:yw_pt24(12.0, 9.5, r)];
    [p closePath];
    /* 左右双脚 */
    [p appendBezierPathWithOvalInRect:NSMakeRect(r.origin.x + (5.7 / 24.0) * r.size.width,
                                                 r.origin.y + (19.4 / 24.0) * r.size.height,
                                                 (4.8 / 24.0) * r.size.width,
                                                 (2.0 / 24.0) * r.size.height)];
    [p appendBezierPathWithOvalInRect:NSMakeRect(r.origin.x + (13.5 / 24.0) * r.size.width,
                                                 r.origin.y + (19.4 / 24.0) * r.size.height,
                                                 (4.8 / 24.0) * r.size.width,
                                                 (2.0 / 24.0) * r.size.height)];
    return p;
  }
  /* macOS（默认 OS=1）：饱满苹果 + 右上小叶 */
  [p moveToPoint:yw_pt24(12.2, 7.1, r)];
  [p curveToPoint:yw_pt24(15.9, 2.7, r)
      controlPoint1:yw_pt24(12.1, 4.8, r)
      controlPoint2:yw_pt24(13.7, 2.9, r)];
  [p curveToPoint:yw_pt24(12.2, 7.1, r)
      controlPoint1:yw_pt24(16.1, 4.9, r)
      controlPoint2:yw_pt24(14.4, 6.9, r)];
  [p closePath];

  [p moveToPoint:yw_pt24(12.0, 8.7, r)];
  [p curveToPoint:yw_pt24(6.5, 8.5, r)
      controlPoint1:yw_pt24(10.5, 7.4, r)
      controlPoint2:yw_pt24(8.1, 7.2, r)];
  [p curveToPoint:yw_pt24(5.4, 16.6, r)
      controlPoint1:yw_pt24(4.4, 10.1, r)
      controlPoint2:yw_pt24(4.2, 13.5, r)];
  [p curveToPoint:yw_pt24(9.7, 21.0, r)
      controlPoint1:yw_pt24(6.4, 19.2, r)
      controlPoint2:yw_pt24(8.0, 21.0, r)];
  [p curveToPoint:yw_pt24(12.0, 20.3, r)
      controlPoint1:yw_pt24(10.7, 21.0, r)
      controlPoint2:yw_pt24(11.3, 20.3, r)];
  [p curveToPoint:yw_pt24(14.3, 21.0, r)
      controlPoint1:yw_pt24(12.7, 20.3, r)
      controlPoint2:yw_pt24(13.3, 21.0, r)];
  [p curveToPoint:yw_pt24(18.6, 16.6, r)
      controlPoint1:yw_pt24(16.0, 21.0, r)
      controlPoint2:yw_pt24(17.6, 19.2, r)];
  [p curveToPoint:yw_pt24(17.5, 8.5, r)
      controlPoint1:yw_pt24(19.8, 13.5, r)
      controlPoint2:yw_pt24(19.6, 10.1, r)];
  [p curveToPoint:yw_pt24(12.0, 8.7, r)
      controlPoint1:yw_pt24(15.9, 7.2, r)
      controlPoint2:yw_pt24(13.5, 7.4, r)];
  [p closePath];
  return p;
}

- (BOOL)isPeerLonely:(YWMacSharePeer *)peer
{
  if (_peers.count < 2u || peer == nil)
  {
    return NO;
  }
  for (YWMacSharePeer *o in _peers)
  {
    if ([o.peerId isEqualToString:peer.peerId])
    {
      continue;
    }
    int32_t dist = abs(o.gx - peer.gx) + abs(o.gy - peer.gy);
    if (dist == 1)
    {
      return NO;
    }
  }
  return YES;
}

- (NSArray<YWMacSharePeer *> *)lonelyPeers
{
  NSMutableArray<YWMacSharePeer *> *out = [NSMutableArray array];
  for (YWMacSharePeer *p in _peers)
  {
    if ([self isPeerLonely:p])
    {
      [out addObject:p];
    }
  }
  return out;
}

- (void)computeGridOrigin:(NSPoint *)outOrigin step:(CGFloat *)outStep sqSize:(CGFloat *)outSq
{
  CGFloat sq = _expanded ? 52.0 : 38.0;
  CGFloat gap = _expanded ? 18.0 : 12.0;
  CGFloat step = sq + gap;
  int32_t minX = 0, maxX = 0, minY = 0, maxY = 0;
  if (_peers.count > 0)
  {
    minX = maxX = _peers[0].gx;
    minY = maxY = _peers[0].gy;
    for (YWMacSharePeer *p in _peers)
    {
      minX = MIN(minX, p.gx);
      maxX = MAX(maxX, p.gx);
      minY = MIN(minY, p.gy);
      maxY = MAX(maxY, p.gy);
    }
  }
  CGFloat midGx = (CGFloat)(minX + maxX) * 0.5;
  CGFloat midGy = (CGFloat)(minY + maxY) * 0.5;
  CGFloat cx = self.bounds.size.width * 0.5;
  CGFloat cy = (self.bounds.size.height - 14.0) * 0.5;
  *outOrigin = NSMakePoint(cx - midGx * step, cy - midGy * step);
  *outStep = step;
  *outSq = sq;
}

- (NSRect)squareRectForPeer:(YWMacSharePeer *)peer
{
  NSPoint origin = NSZeroPoint;
  CGFloat step = 50.0, sq = 38.0;
  [self computeGridOrigin:&origin step:&step sqSize:&sq];
  NSPoint c = NSMakePoint(origin.x + (CGFloat)peer.gx * step, origin.y + (CGFloat)peer.gy * step);
  if (_dragPeerId != nil && [_dragPeerId isEqualToString:peer.peerId])
  {
    c = _dragCurPt;
  }
  return NSMakeRect(round(c.x - sq * 0.5), round(c.y - sq * 0.5), sq, sq);
}

- (YWMacSharePeer *)peerAtPoint:(NSPoint)pt
{
  for (YWMacSharePeer *p in _peers)
  {
    NSRect sq = [self squareRectForPeer:p];
    NSRect hit = NSInsetRect(sq, -6.0, -6.0);
    hit.size.height += 16.0;
    if (NSPointInRect(pt, hit))
    {
      return p;
    }
  }
  return nil;
}

- (void)drawRect:(NSRect)dirtyRect
{
  (void)dirtyRect;
  NSRect b = self.bounds;
  if (_expanded)
  {
    NSColor *bg = _darkMode ? [NSColor colorWithWhite:1.0 alpha:0.03]
                            : [NSColor colorWithWhite:0.0 alpha:0.015];
    [bg setFill];
    [[NSBezierPath bezierPathWithRoundedRect:b xRadius:6.0 yRadius:6.0] fill];
    NSBezierPath *bd = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(b, 0.5, 0.5)
                                                       xRadius:6.0
                                                       yRadius:6.0];
    CGFloat dash[2] = {4.0, 3.0};
    [bd setLineDash:dash count:2 phase:0.0];
    [(_darkMode ? [NSColor colorWithWhite:1.0 alpha:0.12]
                : [NSColor colorWithWhite:0.0 alpha:0.09]) setStroke];
    [bd stroke];
  }

  /* 1. 绘制 4px 苇金连线（四邻接） */
  NSColor *gold = [YWMacTheme reedGoldColor];
  [gold setStroke];
  for (NSUInteger i = 0; i < _peers.count; i++)
  {
    YWMacSharePeer *a = _peers[i];
    NSRect ra = [self squareRectForPeer:a];
    for (NSUInteger j = i + 1; j < _peers.count; j++)
    {
      YWMacSharePeer *c = _peers[j];
      if (abs(a.gx - c.gx) + abs(a.gy - c.gy) != 1)
      {
        continue;
      }
      NSRect rc = [self squareRectForPeer:c];
      NSBezierPath *ln = [NSBezierPath bezierPath];
      ln.lineWidth = 4.0;
      ln.lineCapStyle = NSLineCapStyleRound;
      [ln moveToPoint:NSMakePoint(NSMidX(ra), NSMidY(ra))];
      [ln lineToPoint:NSMakePoint(NSMidX(rc), NSMidY(rc))];
      [ln stroke];
    }
  }

  /* 2. 绘制每台电脑卡片与实心单色剪影 */
  NSColor *cardBg = _darkMode ? yw_mac_color_hex(0x343437u, 1.0) : [NSColor whiteColor];
  NSColor *cardBd = _darkMode ? yw_mac_color_hex(0x55555Au, 1.0) : yw_mac_color_hex(0xD4D4D1u, 1.0);
  NSColor *ink = [YWMacTheme popoverPrimaryTextForDark:_darkMode];
  NSColor *ink2 = [YWMacTheme popoverSecondaryTextForDark:_darkMode];
  NSColor *red = [YWMacTheme alertRedColorForDark:_darkMode];
  NSColor *blue = [YWMacTheme updateBlueColorForDark:_darkMode];

  for (YWMacSharePeer *p in _peers)
  {
    NSRect sq = [self squareRectForPeer:p];
    BOOL lonely = [self isPeerLonely:p];
    BOOL sel = (_selectedPeerId != nil && [_selectedPeerId isEqualToString:p.peerId]);
    BOOL drop = (_dropTargetPeerId != nil && [_dropTargetPeerId isEqualToString:p.peerId]);
    CGFloat alpha = (p.isSelf || p.online) ? 1.0 : 0.45;

    [[NSGraphicsContext currentContext] saveGraphicsState];
    CGContextSetAlpha([NSGraphicsContext currentContext].CGContext, alpha);

    NSBezierPath *box = [NSBezierPath bezierPathWithRoundedRect:sq xRadius:8.0 yRadius:8.0];
    [cardBg setFill];
    [box fill];

    if (lonely)
    {
      CGFloat d2[2] = {4.0, 2.5};
      [box setLineDash:d2 count:2 phase:0.0];
      box.lineWidth = 1.5;
      [red setStroke];
    }
    else if (p.isSelf)
    {
      box.lineWidth = _expanded ? 2.5 : 2.0;
      [gold setStroke];
    }
    else
    {
      box.lineWidth = 1.0;
      [cardBd setStroke];
    }
    [box stroke];

    if (sel || drop)
    {
      NSBezierPath *ring = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(sq, -2.5, -2.5)
                                                           xRadius:10.0
                                                           yRadius:10.0];
      ring.lineWidth = 2.2;
      if (drop)
      {
        CGFloat d3[2] = {4.0, 2.5};
        [ring setLineDash:d3 count:2 phase:0.0];
        [gold setStroke];
      }
      else
      {
        [blue setStroke];
      }
      [ring stroke];
    }

    CGFloat icoSide = sq.size.width * 0.56;
    NSRect icoRect =
        NSMakeRect(NSMidX(sq) - icoSide * 0.5, NSMidY(sq) - icoSide * 0.5, icoSide, icoSide);
    NSBezierPath *sil = [YWMacShareMapView solidSilhouettePathForOS:p.osKind inRect:icoRect];
    [(lonely ? red : ink) setFill];
    [sil fill];

    [[NSGraphicsContext currentContext] restoreGraphicsState];

    NSString *lbl = p.isSelf ? @"这台" : (p.name.length > 0 ? p.name : @"电脑");
    NSMutableParagraphStyle *ps = [[NSMutableParagraphStyle alloc] init];
    ps.alignment = NSTextAlignmentCenter;
    ps.lineBreakMode = NSLineBreakByTruncatingTail;
    NSDictionary *attrs = @{
      NSFontAttributeName :
          [NSFont systemFontOfSize:(_expanded ? 11.5 : 10.5)
                            weight:(p.isSelf ? NSFontWeightSemibold : NSFontWeightRegular)],
      NSForegroundColorAttributeName : (p.isSelf ? ink : ink2),
      NSParagraphStyleAttributeName : ps
    };
    CGFloat maxW = _expanded ? 86.0 : 74.0;
    NSRect lblRect = NSMakeRect(NSMidX(sq) - maxW * 0.5, NSMaxY(sq) + 2.0, maxW, 15.0);
    [lbl drawInRect:lblRect withAttributes:attrs];
  }
}

/* ---- 鼠标点选 / 拖拽摆位 / 右键菜单 ---- */

- (void)mouseDown:(NSEvent *)event
{
  NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
  YWMacSharePeer *hit = [self peerAtPoint:pt];
  if (_expanded)
  {
    if (hit != nil)
    {
      _dragPeerId = hit.peerId;
      _dragCurPt = pt;
      [self setNeedsDisplay:YES];
    }
    return;
  }
  if (hit != nil && !hit.isSelf)
  {
    NSString *next = ([_selectedPeerId isEqualToString:hit.peerId]) ? nil : hit.peerId;
    _selectedPeerId = next;
    [self setNeedsDisplay:YES];
    if (_onSelectPeer != nil)
    {
      _onSelectPeer(next);
    }
  }
  else if (_selectedPeerId != nil)
  {
    _selectedPeerId = nil;
    [self setNeedsDisplay:YES];
    if (_onSelectPeer != nil)
    {
      _onSelectPeer(nil);
    }
  }
}

- (void)mouseDragged:(NSEvent *)event
{
  if (!_expanded || _dragPeerId == nil)
  {
    return;
  }
  _dragCurPt = [self convertPoint:event.locationInWindow fromView:nil];
  [self setNeedsDisplay:YES];
}

- (void)mouseUp:(NSEvent *)event
{
  if (!_expanded || _dragPeerId == nil)
  {
    return;
  }
  NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
  NSPoint origin = NSZeroPoint;
  CGFloat step = 70.0, sq = 52.0;
  [self computeGridOrigin:&origin step:&step sqSize:&sq];
  int32_t gx = (int32_t)llround((pt.x - origin.x) / step);
  int32_t gy = (int32_t)llround((pt.y - origin.y) / step);

  BOOL occupied = NO;
  for (YWMacSharePeer *o in _peers)
  {
    if (![o.peerId isEqualToString:_dragPeerId] && o.gx == gx && o.gy == gy)
    {
      occupied = YES;
      break;
    }
  }
  NSString *movedId = _dragPeerId;
  _dragPeerId = nil;
  if (!occupied)
  {
    for (YWMacSharePeer *o in _peers)
    {
      if ([o.peerId isEqualToString:movedId])
      {
        o.gx = gx;
        o.gy = gy;
        break;
      }
    }
    if (_onMovePeer != nil)
    {
      _onMovePeer(movedId, gx, gy);
    }
  }
  [self setNeedsDisplay:YES];
}

- (void)rightMouseDown:(NSEvent *)event
{
  NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
  YWMacSharePeer *hit = [self peerAtPoint:pt];
  if (hit == nil)
  {
    return;
  }
  _contextPeerId = hit.peerId;
  NSMenu *menu = [[NSMenu alloc] initWithTitle:@""];
  if (_expanded)
  {
    if (hit.isSelf)
    {
      return;
    }
    NSMenuItem *it = [[NSMenuItem alloc] initWithTitle:@"请出这一组"
                                                action:@selector(onCtxForget:)
                                         keyEquivalent:@""];
    it.target = self;
    [menu addItem:it];
  }
  else
  {
    if (hit.isSelf)
    {
      NSMenuItem *it = [[NSMenuItem alloc] initWithTitle:@"保存位置"
                                                  action:@selector(onCtxRecvDir:)
                                           keyEquivalent:@""];
      it.target = self;
      [menu addItem:it];
    }
    else
    {
      NSMenuItem *it = [[NSMenuItem alloc] initWithTitle:@"发送文件…"
                                                  action:@selector(onCtxSendFile:)
                                           keyEquivalent:@""];
      it.target = self;
      [menu addItem:it];
    }
  }
  [NSMenu popUpContextMenu:menu withEvent:event forView:self];
}

- (void)onCtxSendFile:(id)sender
{
  (void)sender;
  if (_contextPeerId != nil && _onRequestSendFile != nil)
  {
    _onRequestSendFile(_contextPeerId);
  }
}

- (void)onCtxRecvDir:(id)sender
{
  (void)sender;
  if (_onRequestChooseRecvDir != nil)
  {
    _onRequestChooseRecvDir();
  }
}

- (void)onCtxForget:(id)sender
{
  (void)sender;
  if (_contextPeerId == nil || _onRequestForgetPeer == nil)
  {
    return;
  }
  for (YWMacSharePeer *p in _peers)
  {
    if ([p.peerId isEqualToString:_contextPeerId])
    {
      _onRequestForgetPeer(p);
      break;
    }
  }
}

/* ---- 拖文件到卡片直接发送 ---- */

- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)sender
{
  NSPoint pt = [self convertPoint:sender.draggingLocation fromView:nil];
  YWMacSharePeer *hit = [self peerAtPoint:pt];
  NSString *target = (hit != nil && !hit.isSelf) ? hit.peerId : _selectedPeerId;
  if (![target isEqualToString:_dropTargetPeerId] && !(target == nil && _dropTargetPeerId == nil))
  {
    _dropTargetPeerId = target;
    [self setNeedsDisplay:YES];
  }
  return (target != nil) ? NSDragOperationCopy : NSDragOperationNone;
}

- (void)draggingExited:(id<NSDraggingInfo>)sender
{
  (void)sender;
  _dropTargetPeerId = nil;
  [self setNeedsDisplay:YES];
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender
{
  NSString *target = _dropTargetPeerId ?: _selectedPeerId;
  _dropTargetPeerId = nil;
  [self setNeedsDisplay:YES];
  if (target == nil || _onDropFiles == nil)
  {
    return NO;
  }
  NSArray<NSURL *> *urls = [sender.draggingPasteboard
      readObjectsForClasses:@[ [NSURL class] ]
                    options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
  NSMutableArray<NSString *> *paths = [NSMutableArray array];
  for (NSURL *u in urls)
  {
    if (u.isFileURL && u.path.length > 0)
    {
      [paths addObject:u.path];
    }
  }
  if (paths.count == 0)
  {
    return NO;
  }
  _onDropFiles(target, paths);
  return YES;
}

@end
