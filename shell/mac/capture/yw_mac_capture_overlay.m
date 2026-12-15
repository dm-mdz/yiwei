/**
 ******************************************************************************
 * @file    yw_mac_capture_overlay.m
 * @brief   macOS 截图标注浮层：窗口/横幅点选、飞书风双签、宣纸白纯图标条、贴图与 OCR 拖选。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#import "yw_mac_capture_int.h"
#import <ApplicationServices/ApplicationServices.h>
#import <math.h>
@implementation YWPickTarget
@end
@implementation YWMarkItem
@end
static void ywSeg(NSBezierPath *p, CGFloat x0, CGFloat y0, CGFloat x1, CGFloat y1) {
  [p moveToPoint:NSMakePoint(x0, y0)]; [p lineToPoint:NSMakePoint(x1, y1)];
}
static NSImage *ywToolIcon(NSString *name) {
  NSImage *img = [NSImage imageWithSize:NSMakeSize(20, 20) flipped:YES drawingHandler:^BOOL(NSRect d) {
    (void)d; [[NSColor blackColor] setStroke]; [[NSColor blackColor] setFill];
    NSBezierPath *p = [NSBezierPath bezierPath];
    p.lineWidth = 1.6; p.lineCapStyle = NSLineCapStyleRound; p.lineJoinStyle = NSLineJoinStyleRound;
    if ([name isEqualToString:@"rect"]) { [p appendBezierPathWithRoundedRect:NSMakeRect(3, 4, 14, 12) xRadius:1 yRadius:1]; [p stroke]; }
    else if ([name isEqualToString:@"ellipse"]) { [p appendBezierPathWithOvalInRect:NSMakeRect(3, 4, 14, 12)]; [p stroke]; }
    else if ([name isEqualToString:@"arrow"]) { ywSeg(p, 4, 16, 16, 4); ywSeg(p, 9, 4, 16, 4); [p lineToPoint:NSMakePoint(16, 11)]; [p stroke]; }
    else if ([name isEqualToString:@"pen"]) {
      [p moveToPoint:NSMakePoint(3, 15)]; [p curveToPoint:NSMakePoint(10, 13) controlPoint1:NSMakePoint(6, 8) controlPoint2:NSMakePoint(8, 17)];
      [p curveToPoint:NSMakePoint(17, 6) controlPoint1:NSMakePoint(12, 8) controlPoint2:NSMakePoint(13, 7)]; [p stroke];
    } else if ([name isEqualToString:@"mosaic"]) {
      [[NSBezierPath bezierPathWithRect:NSMakeRect(3, 3, 6.5, 6.5)] fill]; [[NSBezierPath bezierPathWithRect:NSMakeRect(10.5, 10.5, 6.5, 6.5)] fill];
      [[[NSColor blackColor] colorWithAlphaComponent:0.3] setFill];
      [[NSBezierPath bezierPathWithRect:NSMakeRect(10.5, 3, 6.5, 6.5)] fill]; [[NSBezierPath bezierPathWithRect:NSMakeRect(3, 10.5, 6.5, 6.5)] fill];
    } else if ([name isEqualToString:@"text"]) { ywSeg(p, 4.5, 5, 15.5, 5); ywSeg(p, 10, 5, 10, 16); [p stroke]; }
    else if ([name isEqualToString:@"ocr"]) {
      const CGFloat cs[4][6] = {{3,6,3,3,6,3},{14,3,17,3,17,6},{17,14,17,17,14,17},{6,17,3,17,3,14}};
      for (int i = 0; i < 4; i++) { ywSeg(p, cs[i][0], cs[i][1], cs[i][2], cs[i][3]); [p lineToPoint:NSMakePoint(cs[i][4], cs[i][5])]; }
      ywSeg(p, 6.5, 8, 13.5, 8); ywSeg(p, 10, 6, 10, 8);
      [p moveToPoint:NSMakePoint(7.5, 8)]; [p curveToPoint:NSMakePoint(13, 13.6) controlPoint1:NSMakePoint(8.1, 10.6) controlPoint2:NSMakePoint(9.9, 12.6)];
      [p moveToPoint:NSMakePoint(12.5, 8)]; [p curveToPoint:NSMakePoint(7, 13.6) controlPoint1:NSMakePoint(11.9, 10.6) controlPoint2:NSMakePoint(10.1, 12.6)];
      [p stroke];
    } else if ([name isEqualToString:@"long"]) {
      [p appendBezierPathWithRoundedRect:NSMakeRect(3.5, 2.5, 13, 15) xRadius:2 yRadius:2];
      ywSeg(p, 7.5, 7.0, 10, 9.5); [p lineToPoint:NSMakePoint(12.5, 7.0)];
      ywSeg(p, 7.5, 11.2, 10, 13.7); [p lineToPoint:NSMakePoint(12.5, 11.2)];
      [p stroke];
    } else if ([name isEqualToString:@"undo"]) {
      ywSeg(p, 7, 4, 3, 8); [p lineToPoint:NSMakePoint(7, 12)]; ywSeg(p, 3, 8, 11, 8);
      [p appendBezierPathWithArcWithCenter:NSMakePoint(11, 13) radius:5 startAngle:270 endAngle:90 clockwise:NO]; [p lineToPoint:NSMakePoint(9, 18)]; [p stroke];
    } else if ([name isEqualToString:@"redo"]) {
      ywSeg(p, 13, 4, 17, 8); [p lineToPoint:NSMakePoint(13, 12)]; ywSeg(p, 17, 8, 9, 8);
      [p appendBezierPathWithArcWithCenter:NSMakePoint(9, 13) radius:5 startAngle:270 endAngle:90 clockwise:YES]; [p lineToPoint:NSMakePoint(11, 18)]; [p stroke];
    } else if ([name isEqualToString:@"pin"]) {
      ywSeg(p, 6, 4, 14, 4); ywSeg(p, 7.5, 4, 6.5, 11); [p lineToPoint:NSMakePoint(13.5, 11)]; [p lineToPoint:NSMakePoint(12.5, 4)]; ywSeg(p, 10, 11, 10, 17); [p stroke];
    } else if ([name isEqualToString:@"save"]) { ywSeg(p, 10, 3, 10, 13); ywSeg(p, 6, 9, 10, 13); [p lineToPoint:NSMakePoint(14, 9)]; ywSeg(p, 4, 17, 16, 17); [p stroke]; }
    else if ([name isEqualToString:@"cancel"]) { ywSeg(p, 5, 5, 15, 15); ywSeg(p, 15, 5, 5, 15); [p stroke]; }
    else if ([name isEqualToString:@"done"]) { p.lineWidth = 2.0; ywSeg(p, 4, 10.5, 8, 14.5); [p lineToPoint:NSMakePoint(16, 5.5)]; [p stroke]; }
    return YES;
  }];
  img.template = YES; return img;
}
static void ywDrawBadge(NSString *txt, NSRect r, CGFloat fz, CGFloat rad, CGFloat px, CGFloat py) {
  [[NSColor colorWithWhite:0.08 alpha:0.90] setFill];
  [[NSBezierPath bezierPathWithRoundedRect:r xRadius:rad yRadius:rad] fill];
  [txt drawAtPoint:NSMakePoint(r.origin.x + px, r.origin.y + py) withAttributes:@{
    NSFontAttributeName : [NSFont systemFontOfSize:fz weight:(fz >= 13 ? NSFontWeightMedium : NSFontWeightRegular)],
    NSForegroundColorAttributeName : [NSColor whiteColor]
  }];
}
static NSCursor *ywDiagResizeCursor(BOOL nwse) {
  static NSCursor *sNWSE = nil;
  static NSCursor *sNESW = nil;
  static dispatch_once_t onceToken;
  dispatch_once(&onceToken, ^{
    NSCursor *(^makeDiag)(CGFloat) = ^NSCursor *(CGFloat deg) {
      NSImage *img = [NSImage imageWithSize:NSMakeSize(18.0, 18.0) flipped:NO drawingHandler:^BOOL(NSRect dstRect) {
        (void)dstRect;
        static const CGFloat kPts[10][2] = {
          {-7.5, 0.0}, {-3.2, 3.6}, {-3.2, 1.1}, {3.2, 1.1}, {3.2, 3.6},
          {7.5, 0.0},  {3.2, -3.6}, {3.2, -1.1}, {-3.2, -1.1}, {-3.2, -3.6}
        };
        NSBezierPath *p = [NSBezierPath bezierPath];
        [p moveToPoint:NSMakePoint(kPts[0][0], kPts[0][1])];
        for (NSUInteger i = 1; i < 10; i++) {
          [p lineToPoint:NSMakePoint(kPts[i][0], kPts[i][1])];
        }
        [p closePath];
        NSAffineTransform *rot = [NSAffineTransform transform];
        [rot rotateByDegrees:deg];
        [p transformUsingAffineTransform:rot];
        NSAffineTransform *shift = [NSAffineTransform transform];
        [shift translateXBy:9.0 yBy:9.0];
        [p transformUsingAffineTransform:shift];
        p.lineWidth = 2.6;
        p.lineJoinStyle = NSLineJoinStyleRound;
        [[NSColor whiteColor] setStroke];
        [p stroke];
        [[NSColor blackColor] setFill];
        [p fill];
        return YES;
      }];
      return [[NSCursor alloc] initWithImage:img hotSpot:NSMakePoint(9.0, 9.0)];
    };
    sNWSE = makeDiag(-45.0);
    sNESW = makeDiag(45.0);
  });
  return nwse ? sNWSE : sNESW;
}
@interface YWShotSession ()
- (BOOL)isScreenPointInIgnoredUI:(NSPoint)screenPt;
@end
@class YWOverlayView;
@interface YWIconBtn : NSButton
@property(nonatomic, copy) NSString *tipText;
@property(nonatomic, copy) void (^onTap)(void);
@property(nonatomic, strong) NSColor *baseTint, *fillColor;
@property(nonatomic, assign) BOOL isOn, hovering;
@property(nonatomic, weak) YWOverlayView *hostOverlay;
- (instancetype)initWithIcon:(NSString *)icon tip:(NSString *)tip onTap:(void (^)(void))onTap;
- (void)refreshStyle;
@end
@interface YWTipView : NSView
@property(nonatomic, copy) NSString *text;
- (NSSize)fittingSizeForText;
@end
@implementation YWTipView
- (NSSize)fittingSizeForText {
  NSSize s = [self.text sizeWithAttributes:@{NSFontAttributeName : [NSFont systemFontOfSize:11.5]}];
  return NSMakeSize(ceil(s.width) + 14, ceil(s.height) + 8);
}
- (void)drawRect:(NSRect)d { (void)d; ywDrawBadge(self.text, self.bounds, 11.5, 5, 7, 4); }
- (NSView *)hitTest:(NSPoint)p { (void)p; return nil; }
@end
@interface YWBarView : NSView
@property(nonatomic, strong) NSStackView *stack;
- (void)addDivider;
@end
@implementation YWBarView
- (instancetype)initWithFrame:(NSRect)f {
  if ((self = [super initWithFrame:f])) {
    self.wantsLayer = YES; self.layer.backgroundColor = ywCapPaperColor().CGColor; self.layer.cornerRadius = 9;
    self.shadow = [[NSShadow alloc] init]; self.layer.shadowColor = [NSColor blackColor].CGColor;
    self.layer.shadowOpacity = 0.25f; self.layer.shadowRadius = 8; self.layer.shadowOffset = NSMakeSize(0, -2);
    self.stack = [[NSStackView alloc] init]; self.stack.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    self.stack.spacing = 1; self.stack.edgeInsets = NSEdgeInsetsMake(4, 4, 4, 4);
    self.stack.translatesAutoresizingMaskIntoConstraints = NO; [self addSubview:self.stack];
    [NSLayoutConstraint activateConstraints:@[
      [self.stack.leadingAnchor constraintEqualToAnchor:self.leadingAnchor], [self.stack.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
      [self.stack.topAnchor constraintEqualToAnchor:self.topAnchor], [self.stack.bottomAnchor constraintEqualToAnchor:self.bottomAnchor] ]];
  }
  return self;
}
- (void)mouseDown:(NSEvent *)e { (void)e; }
- (void)mouseDragged:(NSEvent *)e { (void)e; }
- (void)mouseUp:(NSEvent *)e { (void)e; }
- (void)rightMouseDown:(NSEvent *)e { (void)e; }
- (void)rightMouseUp:(NSEvent *)e { (void)e; }
- (void)addDivider {
  NSView *d = [[NSView alloc] init]; d.wantsLayer = YES; d.layer.backgroundColor = [NSColor colorWithWhite:0.86 alpha:1].CGColor;
  [d.widthAnchor constraintEqualToConstant:1].active = YES; [d.heightAnchor constraintEqualToConstant:18].active = YES;
  [self.stack addArrangedSubview:d]; [self.stack setCustomSpacing:5 afterView:d];
}
@end
@interface YWDotBtn : NSView
@property(nonatomic, strong) NSColor *dotColor;
@property(nonatomic, assign) CGFloat dotSize;
@property(nonatomic, assign) BOOL isOn;
@property(nonatomic, copy) void (^onTap)(void);
- (instancetype)initWithColor:(NSColor *)c size:(CGFloat)sz onTap:(void (^)(void))onTap;
@end
@implementation YWDotBtn
- (instancetype)initWithColor:(NSColor *)c size:(CGFloat)sz onTap:(void (^)(void))onTap {
  if ((self = [super initWithFrame:NSMakeRect(0, 0, 24, 24)])) {
    self.dotColor = c; self.dotSize = sz; self.onTap = onTap;
    [self.widthAnchor constraintEqualToConstant:24].active = YES; [self.heightAnchor constraintEqualToConstant:24].active = YES;
  }
  return self;
}
- (void)drawRect:(NSRect)d {
  (void)d; NSRect r = NSMakeRect(NSMidX(self.bounds) - self.dotSize * 0.5, NSMidY(self.bounds) - self.dotSize * 0.5, self.dotSize, self.dotSize);
  [self.dotColor setFill]; [[NSBezierPath bezierPathWithOvalInRect:r] fill];
  [[NSColor colorWithWhite:0 alpha:0.25] setStroke]; NSBezierPath *e = [NSBezierPath bezierPathWithOvalInRect:r]; e.lineWidth = 0.5; [e stroke];
  if (self.isOn) { [ywCapGoldColor() setStroke]; NSBezierPath *rg = [NSBezierPath bezierPathWithOvalInRect:NSInsetRect(r, -3, -3)]; rg.lineWidth = 2; [rg stroke]; }
}
- (void)mouseDown:(NSEvent *)e { (void)e; if (self.onTap) { self.onTap(); } }
@end
@interface YWTextPillBtn : NSButton
@property(nonatomic, copy) void (^onTap)(void);
- (instancetype)initWithTitle:(NSString *)t dark:(BOOL)dark onTap:(void (^)(void))onTap;
@end
@implementation YWTextPillBtn
- (instancetype)initWithTitle:(NSString *)t dark:(BOOL)dark onTap:(void (^)(void))onTap {
  if ((self = [super initWithFrame:NSZeroRect])) {
    self.onTap = onTap; self.bordered = NO; self.wantsLayer = YES; self.layer.cornerRadius = 6;
    self.layer.backgroundColor = (dark ? ywCapInkColor() : [NSColor colorWithWhite:0.92 alpha:1]).CGColor;
    self.attributedTitle = [[NSAttributedString alloc] initWithString:t attributes:@{
      NSFontAttributeName : [NSFont systemFontOfSize:12], NSForegroundColorAttributeName : (dark ? [NSColor whiteColor] : ywCapInkColor()) }];
    self.target = self; self.action = @selector(onClick:);
    [self.widthAnchor constraintEqualToConstant:ceil(self.attributedTitle.size.width) + 20].active = YES; [self.heightAnchor constraintEqualToConstant:24].active = YES;
  }
  return self;
}
- (void)onClick:(id)s { (void)s; if (self.onTap) { self.onTap(); } }
@end
typedef NS_ENUM(NSInteger, YWDragMode) { YWDragNone = 0, YWDragSelecting, YWDragMoving, YWDragResizing, YWDragDrawing, YWDragPicking };
@interface YWOverlayView : NSView <NSTextFieldDelegate>
@property(nonatomic, assign) CGImageRef image;
@property(nonatomic, weak) YWShotSession *session;
@property(nonatomic, strong) NSArray<YWPickTarget *> *targets;
@property(nonatomic, assign) NSRect screenFrame, sel, hover, dragOrig;
@property(nonatomic, assign) BOOL active, hasSel, hasHover, longTabOn, ocrOn, hasPicked, rightClickArmed, closing;
@property(nonatomic, assign) YWMarkTool tool;
@property(nonatomic, assign) YWDragMode dragMode;
@property(nonatomic, assign) CGFloat lineWidth;
@property(nonatomic, assign) NSPoint dragStart, editorTop, pickPress;
@property(nonatomic, assign) NSInteger resizeIdx, tipToken, ocrToken, pickAnchor, pickFocus, toastToken;
@property(nonatomic, strong) NSMutableArray<YWMarkItem *> *marks, *redoStack;
@property(nonatomic, strong) NSColor *drawColor;
@property(nonatomic, strong) NSTextField *textEditor, *ocrLabel;
@property(nonatomic, strong) YWBarView *bar, *styleBar, *ocrBar;
@property(nonatomic, strong) NSView *modePill;
@property(nonatomic, strong) NSButton *shotTabBtn, *longTabBtn;
@property(nonatomic, strong) YWTipView *tipView;
@property(nonatomic, strong) NSMutableDictionary<NSNumber *, YWIconBtn *> *toolBtns;
@property(nonatomic, strong) YWIconBtn *ocrBtn;
@property(nonatomic, strong) NSMutableArray<YWDotBtn *> *colorDots, *sizeDots;
@property(nonatomic, strong) NSArray *palette, *sizes;
@property(nonatomic, strong) NSArray<YWOCRGlyph *> *glyphs;
@property(nonatomic, copy) NSString *toastText;
- (instancetype)initWithImage:(CGImageRef)img frame:(NSRect)f longMode:(BOOL)lm;
- (void)showTipForButton:(YWIconBtn *)btn;
- (BOOL)isEditingText;
- (void)escapeText;
- (BOOL)isScreenPointInRightClickIgnoredArea:(NSPoint)screenPt;
- (void)updateCursorAtCurrentMouse;
- (void)prepareForClose;
@end
@implementation YWIconBtn
- (instancetype)initWithIcon:(NSString *)icon tip:(NSString *)tip onTap:(void (^)(void))onTap {
  if ((self = [super initWithFrame:NSMakeRect(0, 0, 30, 28)])) {
    self.onTap = onTap; self.tipText = tip; self.baseTint = ywCapInkColor();
    self.image = ywToolIcon(icon); self.imagePosition = NSImageOnly; self.bordered = NO;
    self.wantsLayer = YES; self.layer.cornerRadius = 6; self.target = self; self.action = @selector(onClicked:);
    [self.widthAnchor constraintEqualToConstant:30].active = YES; [self.heightAnchor constraintEqualToConstant:28].active = YES;
    [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect
        options:(NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways | NSTrackingInVisibleRect) owner:self userInfo:nil]];
    [self refreshStyle];
  }
  return self;
}
- (void)onClicked:(id)s { (void)s; [self.hostOverlay showTipForButton:nil]; if (self.onTap) { self.onTap(); } }
- (void)mouseEntered:(NSEvent *)e { (void)e; self.hovering = YES; [self refreshStyle]; [self.hostOverlay showTipForButton:self]; }
- (void)mouseExited:(NSEvent *)e { (void)e; self.hovering = NO; [self refreshStyle]; [self.hostOverlay showTipForButton:nil]; }
- (void)refreshStyle {
  if (self.isOn) { self.layer.backgroundColor = ywCapInkColor().CGColor; self.contentTintColor = [NSColor whiteColor]; }
  else if (self.fillColor) { self.layer.backgroundColor = self.fillColor.CGColor; self.contentTintColor = self.baseTint; }
  else { self.layer.backgroundColor = self.hovering ? [NSColor colorWithWhite:0.90 alpha:1].CGColor : [NSColor clearColor].CGColor; self.contentTintColor = self.baseTint; }
}
@end
static const int kHDirs[8][2] = {{-1,1},{0,1},{1,1},{-1,0},{1,0},{-1,-1},{0,-1},{1,-1}};
@implementation YWOverlayView
- (instancetype)initWithImage:(CGImageRef)img frame:(NSRect)f longMode:(BOOL)lm {
  if ((self = [super initWithFrame:f])) {
    _image = CGImageRetain(img); _active = YES; _longTabOn = lm;
    _marks = [NSMutableArray array]; _redoStack = [NSMutableArray array];
    _palette = @[ [NSColor colorWithSRGBRed:0.90 green:0.21 blue:0.17 alpha:1], ywCapGoldColor(),
                  [NSColor colorWithSRGBRed:0.18 green:0.62 blue:0.35 alpha:1], [NSColor colorWithSRGBRed:0.16 green:0.45 blue:0.90 alpha:1],
                  [NSColor blackColor], [NSColor whiteColor] ];
    _sizes = @[ @2.0, @3.0, @6.0 ]; _drawColor = _palette[0]; _lineWidth = 3.0;
    _toolBtns = [NSMutableDictionary dictionary]; _colorDots = [NSMutableArray array]; _sizeDots = [NSMutableArray array];
    [self buildBars];
  }
  return self;
}
- (void)dealloc { if (_image) { CGImageRelease(_image); } }
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent *)e { (void)e; return YES; }
- (void)viewWillMoveToWindow:(NSWindow *)newWindow {
  [super viewWillMoveToWindow:newWindow];
  if (!newWindow) {
    self.rightClickArmed = NO;
    self.dragMode = YWDragNone;
  }
}
- (void)prepareForClose {
  self.closing = YES;
  self.rightClickArmed = NO;
  self.dragMode = YWDragNone;
  self.tipToken++;
  self.toastToken++;
  self.tipView.hidden = YES;
  [self cancelText];
  for (NSTrackingArea *a in [self.trackingAreas copy]) { [self removeTrackingArea:a]; }
}
- (void)updateTrackingAreas {
  [super updateTrackingAreas];
  for (NSTrackingArea *a in [self.trackingAreas copy]) { [self removeTrackingArea:a]; }
  if (self.closing) { return; }
  [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect
      options:(NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited | NSTrackingCursorUpdate | NSTrackingActiveAlways | NSTrackingInVisibleRect)
        owner:self userInfo:nil]];
}
- (NSButton *)makeTab:(NSString *)t frame:(NSRect)f act:(SEL)a {
  NSButton *b = [[NSButton alloc] initWithFrame:f]; b.bordered = NO; b.wantsLayer = YES; b.layer.cornerRadius = 13;
  b.title = t; b.target = self; b.action = a; return b;
}
- (YWIconBtn *)addBarIcon:(NSString *)ic tip:(NSString *)tip onTap:(void (^)(void))tap {
  YWIconBtn *b = [[YWIconBtn alloc] initWithIcon:ic tip:tip onTap:tap]; b.hostOverlay = self;
  [self.bar.stack addArrangedSubview:b]; return b;
}
- (void)buildBars {
  __weak typeof(self) ws = self;
  self.modePill = [[NSView alloc] initWithFrame:NSMakeRect(NSMidX(self.bounds) - 78, NSMaxY(self.bounds) - 54, 156, 34)];
  self.modePill.wantsLayer = YES; self.modePill.layer.backgroundColor = [NSColor colorWithWhite:0.10 alpha:0.82].CGColor; self.modePill.layer.cornerRadius = 17;
  self.shotTabBtn = [self makeTab:@"截图" frame:NSMakeRect(4, 4, 72, 26) act:@selector(onTabShot:)];
  self.longTabBtn = [self makeTab:@"长截屏" frame:NSMakeRect(80, 4, 72, 26) act:@selector(onTabLong:)];
  [self.modePill addSubview:self.shotTabBtn]; [self.modePill addSubview:self.longTabBtn]; [self addSubview:self.modePill];
  self.bar = [[YWBarView alloc] initWithFrame:NSZeroRect];
  NSArray *defs = @[ @[ @(YWMarkToolRect), @"rect", @"矩形" ], @[ @(YWMarkToolEllipse), @"ellipse", @"椭圆" ],
                     @[ @(YWMarkToolArrow), @"arrow", @"箭头" ], @[ @(YWMarkToolPen), @"pen", @"画笔" ],
                     @[ @(YWMarkToolText), @"text", @"文字" ], @[ @(YWMarkToolMosaic), @"mosaic", @"马赛克" ] ];
  for (NSArray *d in defs) {
    YWMarkTool t = (YWMarkTool)[d[0] integerValue];
    self.toolBtns[@(t)] = [self addBarIcon:d[1] tip:d[2] onTap:^{
      if (!ws) { return; }
      [ws commitText];
      ws.tool = (ws.tool == t) ? YWMarkToolNone : t;
      if (ws.tool != YWMarkToolNone) { [ws ocrOff]; }
      [ws syncBars];
    }];
  }
  self.ocrBtn = [self addBarIcon:@"ocr" tip:@"提取文字 (OCR)" onTap:^{
    if (!ws) { return; }
    [ws commitText];
    if (ws.ocrOn) { [ws ocrOff]; } else { [ws ocrStart]; }
  }];
  (void)[self addBarIcon:@"long" tip:@"长截屏" onTap:^{ [ws onTabLong:nil]; }];
  [self.bar addDivider];
  (void)[self addBarIcon:@"undo" tip:@"撤销 (⌘Z)" onTap:^{ [ws doUndo]; }];
  (void)[self addBarIcon:@"redo" tip:@"重做 (⇧⌘Z)" onTap:^{ [ws doRedo]; }];
  [self.bar addDivider];
  (void)[self addBarIcon:@"pin" tip:@"贴图 (⌘P)" onTap:^{ [ws doPin]; }];
  (void)[self addBarIcon:@"save" tip:@"保存 (⌘S)" onTap:^{ [ws finishSave:YES]; }];
  YWIconBtn *cBtn = [self addBarIcon:@"cancel" tip:@"取消 (Esc)" onTap:^{ [ws cancelText]; [ws.session endSession]; }];
  cBtn.baseTint = [NSColor colorWithSRGBRed:0.83 green:0.22 blue:0.17 alpha:1]; [cBtn refreshStyle];
  YWIconBtn *dBtn = [self addBarIcon:@"done" tip:@"完成 (回车)" onTap:^{ [ws finishSave:NO]; }];
  dBtn.fillColor = ywCapGoldColor(); [dBtn refreshStyle];
  self.styleBar = [[YWBarView alloc] initWithFrame:NSZeroRect];
  for (NSUInteger i = 0; i < self.sizes.count; i++) {
    CGFloat sz = [self.sizes[i] doubleValue];
    YWDotBtn *d = [[YWDotBtn alloc] initWithColor:[NSColor colorWithWhite:0.25 alpha:1] size:(4 + i * 4) onTap:^{
      if (!ws) { return; }
      ws.lineWidth = sz;
      [ws applyStyleToTextEditor];
      [ws syncBars];
    }];
    [self.sizeDots addObject:d]; [self.styleBar.stack addArrangedSubview:d];
  }
  [self.styleBar addDivider];
  for (NSColor *c in self.palette) {
    YWDotBtn *d = [[YWDotBtn alloc] initWithColor:c size:14 onTap:^{
      if (!ws) { return; }
      ws.drawColor = c;
      [ws applyStyleToTextEditor];
      [ws syncBars];
    }];
    [self.colorDots addObject:d]; [self.styleBar.stack addArrangedSubview:d];
  }
  self.ocrBar = [[YWBarView alloc] initWithFrame:NSZeroRect];
  self.ocrBar.stack.spacing = 6; self.ocrBar.stack.edgeInsets = NSEdgeInsetsMake(4, 10, 4, 6);
  self.ocrLabel = [NSTextField labelWithString:@"拖动选字"]; self.ocrLabel.font = [NSFont systemFontOfSize:12];
  self.ocrLabel.textColor = [NSColor colorWithWhite:0.35 alpha:1]; [self.ocrLabel.widthAnchor constraintEqualToConstant:92].active = YES;
  [self.ocrBar.stack addArrangedSubview:self.ocrLabel];
  [self.ocrBar.stack addArrangedSubview:[[YWTextPillBtn alloc] initWithTitle:@"全选" dark:NO onTap:^{ [ws pickAll]; }]];
  [self.ocrBar.stack addArrangedSubview:[[YWTextPillBtn alloc] initWithTitle:@"复制" dark:YES onTap:^{ [ws copyPicked]; }]];
  self.tipView = [[YWTipView alloc] initWithFrame:NSZeroRect];
  for (NSView *v in @[ self.bar, self.styleBar, self.ocrBar, self.tipView ]) { v.hidden = YES; [self addSubview:v]; }
  [self syncBars];
}
- (void)refreshTabs {
  NSArray *tabs = @[ @[ self.shotTabBtn, @"截图", @(!self.longTabOn) ], @[ self.longTabBtn, @"长截屏", @(self.longTabOn) ] ];
  for (NSArray *t in tabs) {
    NSButton *b = t[0]; BOOL on = [t[2] boolValue];
    b.layer.backgroundColor = (on ? ywCapGoldColor() : [NSColor clearColor]).CGColor;
    b.attributedTitle = [[NSAttributedString alloc] initWithString:t[1] attributes:@{
      NSFontAttributeName : [NSFont systemFontOfSize:12.5 weight:NSFontWeightMedium],
      NSForegroundColorAttributeName : (on ? ywCapInkColor() : [NSColor whiteColor])
    }];
  }
}
- (void)onTabShot:(id)s { (void)s; [self commitText]; self.longTabOn = NO; [self refreshTabs]; }
- (void)onTabLong:(id)s {
  (void)s; [self commitText]; self.longTabOn = YES; [self refreshTabs];
  if (self.hasSel && self.window.screen) { [self ocrOff]; [self.session startLongOnScreen:self.window.screen localRect:self.sel]; }
}
- (void)syncBars {
  [self refreshTabs];
  for (NSNumber *k in self.toolBtns) { YWIconBtn *b = self.toolBtns[k]; b.isOn = ((YWMarkTool)k.integerValue == self.tool); [b refreshStyle]; }
  self.ocrBtn.isOn = self.ocrOn; [self.ocrBtn refreshStyle];
  for (NSUInteger i = 0; i < self.sizeDots.count; i++) { self.sizeDots[i].isOn = fabs([self.sizes[i] doubleValue] - self.lineWidth) < 0.1; self.sizeDots[i].needsDisplay = YES; }
  for (NSUInteger i = 0; i < self.colorDots.count; i++) { self.colorDots[i].isOn = (self.palette[i] == self.drawColor); self.colorDots[i].needsDisplay = YES; }
  [self layoutBars];
}
- (void)layoutBars {
  if (self.dragMode == YWDragPicking) { return; }
  if (!self.hasSel || self.dragMode != YWDragNone) {
    self.bar.hidden = self.styleBar.hidden = self.ocrBar.hidden = YES;
    [self updateCursorAtCurrentMouse];
    return;
  }
  NSRect s = self.sel; NSSize bs = self.bar.fittingSize;
  CGFloat x = MIN(MAX(4, NSMaxX(s) - bs.width), NSMaxX(self.bounds) - bs.width - 4), y = NSMinY(s) - bs.height - 8;
  BOOL below = YES;
  if (y < 4) { y = NSMaxY(s) + 8; below = NO; }
  if (y + bs.height > NSMaxY(self.bounds) - 4) { y = NSMinY(s) + 8; below = NO; }
  self.bar.frame = NSMakeRect(x, y, bs.width, bs.height); self.bar.hidden = NO;
  BOOL showStyle = (self.tool != YWMarkToolNone && self.tool != YWMarkToolMosaic);
  self.styleBar.hidden = !showStyle;
  if (showStyle) {
    NSSize ss = self.styleBar.fittingSize;
    CGFloat sy = below ? (y - ss.height - 6) : (y + bs.height + 6);
    if (sy < 4) { sy = y + bs.height + 6; }
    if (sy + ss.height > NSMaxY(self.bounds) - 4) { sy = y - ss.height - 6; }
    self.styleBar.frame = NSMakeRect(MIN(MAX(4, x + bs.width - ss.width), NSMaxX(self.bounds) - ss.width - 4), sy, ss.width, ss.height);
  }
  self.ocrBar.hidden = !(self.ocrOn && self.glyphs.count > 0);
  if (!self.ocrBar.hidden) {
    NSSize os = self.ocrBar.fittingSize;
    CGFloat ox = x - os.width - 6, oy = y + (bs.height - os.height) * 0.5;
    if (ox < 4) { ox = MIN(MAX(4, x + bs.width - os.width), NSMaxX(self.bounds) - os.width - 4); oy = below ? (y - os.height - 6) : (y + bs.height + 6); }
    self.ocrBar.frame = NSMakeRect(ox, oy, os.width, os.height);
  }
  [self updateCursorAtCurrentMouse];
}
- (void)showTipForButton:(YWIconBtn *)btn {
  self.tipToken++; self.tipView.hidden = YES;
  if (!btn || 0 == btn.tipText.length) { return; }
  NSInteger tok = self.tipToken; __weak typeof(self) ws = self; __weak YWIconBtn *wb = btn;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(250 * NSEC_PER_MSEC)), dispatch_get_main_queue(), ^{
    if (!ws || !wb || ws.tipToken != tok) { return; }
    ws.tipView.text = wb.tipText; NSSize sz = [ws.tipView fittingSizeForText];
    NSRect at = [wb convertRect:wb.bounds toView:ws], bf = ws.bar.frame;
    CGFloat ty = NSMaxY(bf) + 6; if (ty + sz.height > NSMaxY(ws.bounds) - 2) { ty = NSMinY(bf) - sz.height - 6; }
    ws.tipView.frame = NSMakeRect(MIN(MAX(4, NSMidX(at) - sz.width * 0.5), NSMaxX(ws.bounds) - sz.width - 4), ty, sz.width, sz.height);
    ws.tipView.hidden = NO;
  });
}
- (NSPoint)handlePt:(NSInteger)i ofRect:(NSRect)s {
  CGFloat xs[3] = {NSMinX(s), NSMidX(s), NSMaxX(s)}, ys[3] = {NSMinY(s), NSMidY(s), NSMaxY(s)};
  return NSMakePoint(xs[kHDirs[i][0] + 1], ys[kHDirs[i][1] + 1]);
}
- (NSInteger)hitHandle:(NSPoint)p {
  if (!self.hasSel || self.ocrOn) { return -1; }
  for (NSInteger i = 0; i < 8; i++) { NSPoint h = [self handlePt:i ofRect:self.sel]; if (hypot(h.x - p.x, h.y - p.y) <= 9) { return i; } }
  return -1;
}
- (BOOL)pickWindowAt:(NSPoint)p outRect:(NSRect *)outRect {
  for (YWPickTarget *t in self.targets) {
    if (!NSPointInRect(p, t.rect)) { continue; }
    if (!t.isSystem) { *outRect = t.rect; return YES; }
    if (!AXIsProcessTrusted()) { continue; }
    CGFloat primH = NSScreen.screens.firstObject.frame.size.height;
    AXUIElementRef app = AXUIElementCreateApplication(t.pid), hit = NULL;
    AXUIElementSetMessagingTimeout(app, 0.08f);
    if (kAXErrorSuccess == AXUIElementCopyElementAtPosition(app, (float)(self.screenFrame.origin.x + p.x),
                                                            (float)(primH - (self.screenFrame.origin.y + p.y)), &hit) && hit) {
      AXUIElementRef cur = hit; BOOL got = NO;
      for (int st = 0; st < 10; st++) {
        CFTypeRef pv = NULL, sv = NULL; CGPoint o = CGPointZero; CGSize z = CGSizeZero;
        if (kAXErrorSuccess == AXUIElementCopyAttributeValue(cur, kAXPositionAttribute, &pv) &&
            kAXErrorSuccess == AXUIElementCopyAttributeValue(cur, kAXSizeAttribute, &sv) && pv && sv &&
            CFGetTypeID(pv) == AXValueGetTypeID() && CFGetTypeID(sv) == AXValueGetTypeID() &&
            AXValueGetValue((AXValueRef)pv, kAXValueTypeCGPoint, &o) && AXValueGetValue((AXValueRef)sv, kAXValueTypeCGSize, &z) &&
            z.width >= 30 && z.height >= 20 && (z.width * z.height) < (self.screenFrame.size.width * self.screenFrame.size.height * 0.5)) {
          NSRect loc = NSIntersectionRect(NSMakeRect(o.x - self.screenFrame.origin.x, primH - o.y - z.height - self.screenFrame.origin.y, z.width, z.height),
                                          NSMakeRect(0, 0, self.screenFrame.size.width, self.screenFrame.size.height));
          if (NSPointInRect(p, loc)) { *outRect = loc; got = YES; }
        }
        if (pv) { CFRelease(pv); }
        if (sv) { CFRelease(sv); }
        CFTypeRef par = NULL;
        if (kAXErrorSuccess != AXUIElementCopyAttributeValue(cur, kAXParentAttribute, &par) || !par) { break; }
        if (cur != hit) { CFRelease(cur); }
        cur = (AXUIElementRef)par;
      }
      if (cur != hit) { CFRelease(cur); }
      CFRelease(hit); CFRelease(app);
      if (got) { return YES; }
    } else { CFRelease(app); }
  }
  return NO;
}
- (void)drawRect:(NSRect)d {
  (void)d; CGContextRef ctx = [NSGraphicsContext currentContext].CGContext;
  if (!ctx || !self.image) { return; }
  CGContextDrawImage(ctx, self.bounds, self.image);
  CGContextSetRGBFillColor(ctx, 0, 0, 0, 0.42); CGContextFillRect(ctx, self.bounds);
  if (!self.hasSel) {
    if (self.active && self.hasHover) {
      CGContextSaveGState(ctx); CGContextClipToRect(ctx, self.hover); CGContextDrawImage(ctx, self.bounds, self.image); CGContextRestoreGState(ctx);
      [ywCapGoldColor() setStroke]; NSBezierPath *b = [NSBezierPath bezierPathWithRect:NSInsetRect(self.hover, 1, 1)]; b.lineWidth = 2; [b stroke];
    }
    return;
  }
  NSRect s = self.sel;
  CGContextSaveGState(ctx); CGContextClipToRect(ctx, s); CGContextDrawImage(ctx, self.bounds, self.image);
  [self drawMarksInContext:ctx]; if (self.ocrOn) { [self drawOCROverlay:ctx]; } CGContextRestoreGState(ctx);
  [ywCapGoldColor() setStroke]; NSBezierPath *bd = [NSBezierPath bezierPathWithRect:s]; bd.lineWidth = 1.5; [bd stroke];
  if (!self.ocrOn) {
    for (NSInteger i = 0; i < 8; i++) {
      NSPoint hp = [self handlePt:i ofRect:s]; NSRect hr = NSMakeRect(hp.x - 4.5, hp.y - 4.5, 9, 9);
      [[NSColor whiteColor] setFill]; [[NSBezierPath bezierPathWithOvalInRect:hr] fill];
      NSBezierPath *o = [NSBezierPath bezierPathWithOvalInRect:hr]; o.lineWidth = 1.5; [o stroke];
    }
  }
  NSString *lbl = [NSString stringWithFormat:@"%d × %d", (int)round(s.size.width), (int)round(s.size.height)];
  NSSize ls = [lbl sizeWithAttributes:@{NSFontAttributeName : [NSFont systemFontOfSize:11]}];
  NSRect lr = NSMakeRect(s.origin.x, NSMaxY(s) + 5, ls.width + 12, ls.height + 4);
  if (NSMaxY(lr) > NSMaxY(self.bounds)) { lr.origin.y = NSMaxY(s) - lr.size.height - 5; }
  ywDrawBadge(lbl, lr, 11, 3, 6, 2);
  if (self.toastText.length) {
    NSSize ts = [self.toastText sizeWithAttributes:@{NSFontAttributeName : [NSFont systemFontOfSize:13 weight:NSFontWeightMedium]}];
    ywDrawBadge(self.toastText, NSMakeRect(NSMidX(s) - ts.width * 0.5 - 14, NSMidY(s) - ts.height * 0.5 - 6, ts.width + 28, ts.height + 12), 13, 8, 14, 6);
  }
}
- (void)drawMarksInContext:(CGContextRef)ctx {
  for (YWMarkItem *m in self.marks) {
    if (0 == m.points.count) { continue; }
    NSPoint a = m.points.firstObject.pointValue, b = m.points.lastObject.pointValue;
    NSRect r = NSMakeRect(MIN(a.x, b.x), MIN(a.y, b.y), fabs(a.x - b.x), fabs(a.y - b.y));
    CGContextSetStrokeColorWithColor(ctx, m.color.CGColor); CGContextSetFillColorWithColor(ctx, m.color.CGColor);
    CGContextSetLineWidth(ctx, m.width); CGContextSetLineCap(ctx, kCGLineCapRound); CGContextSetLineJoin(ctx, kCGLineJoinRound);
    if (m.tool == YWMarkToolRect) { CGContextStrokeRect(ctx, r); }
    else if (m.tool == YWMarkToolEllipse) { CGContextStrokeEllipseInRect(ctx, r); }
    else if (m.tool == YWMarkToolPen && m.points.count > 1) {
      CGContextBeginPath(ctx); CGContextMoveToPoint(ctx, a.x, a.y);
      for (NSUInteger i = 1; i < m.points.count; i++) { NSPoint q = m.points[i].pointValue; CGContextAddLineToPoint(ctx, q.x, q.y); }
      CGContextStrokePath(ctx);
    } else if (m.tool == YWMarkToolArrow) {
      CGFloat len = hypot(b.x - a.x, b.y - a.y); if (len <= 2) { continue; }
      CGFloat hd = MAX(12, m.width * 4.5), ux = (b.x - a.x) / len, uy = (b.y - a.y) / len;
      CGPoint bs = CGPointMake(b.x - ux * hd, b.y - uy * hd);
      CGContextBeginPath(ctx); CGContextMoveToPoint(ctx, a.x, a.y); CGContextAddLineToPoint(ctx, bs.x, bs.y); CGContextStrokePath(ctx);
      CGContextBeginPath(ctx); CGContextMoveToPoint(ctx, b.x, b.y);
      CGContextAddLineToPoint(ctx, bs.x - uy * hd * 0.5, bs.y + ux * hd * 0.5);
      CGContextAddLineToPoint(ctx, bs.x + uy * hd * 0.5, bs.y - ux * hd * 0.5); CGContextClosePath(ctx); CGContextFillPath(ctx);
    } else if (m.tool == YWMarkToolMosaic) {
      CGFloat sx = (CGFloat)CGImageGetWidth(self.image) / self.bounds.size.width, sy = (CGFloat)CGImageGetHeight(self.image) / self.bounds.size.height;
      CGRect cr = CGRectIntegral(CGRectMake(r.origin.x * sx, (self.bounds.size.height - NSMaxY(r)) * sy, r.size.width * sx, r.size.height * sy));
      CGImageRef part = (cr.size.width > 2 && cr.size.height > 2) ? CGImageCreateWithImageInRect(self.image, cr) : NULL;
      if (part) {
        size_t mw = (size_t)MAX(1, (int)(r.size.width / 9)), mh = (size_t)MAX(1, (int)(r.size.height / 9));
        CGContextRef sm = ywCapCreateRGBACtx(NULL, mw, mh, 0);
        if (sm) {
          CGContextSetInterpolationQuality(sm, kCGInterpolationLow); CGContextDrawImage(sm, CGRectMake(0, 0, mw, mh), part);
          CGImageRef px = CGBitmapContextCreateImage(sm);
          if (px) { CGContextSaveGState(ctx); CGContextSetInterpolationQuality(ctx, kCGInterpolationNone); CGContextDrawImage(ctx, r, px); CGContextRestoreGState(ctx); CGImageRelease(px); }
          CGContextRelease(sm);
        }
        CGImageRelease(part);
      }
    } else if (m.tool == YWMarkToolText && m.text.length) {
      NSAttributedString *as = [[NSAttributedString alloc] initWithString:m.text attributes:@{
        NSFontAttributeName : [NSFont systemFontOfSize:m.width weight:NSFontWeightMedium], NSForegroundColorAttributeName : m.color
      }];
      [NSGraphicsContext saveGraphicsState]; [NSGraphicsContext setCurrentContext:[NSGraphicsContext graphicsContextWithCGContext:ctx flipped:NO]];
      [as drawAtPoint:NSMakePoint(a.x + 2, a.y - as.size.height)]; [NSGraphicsContext restoreGraphicsState];
    }
  }
}

/* ============================ OCR 渲染与拖选 ============================ */
- (NSRange)pickedRange {
  if (!self.hasPicked || 0 == self.glyphs.count) { return NSMakeRange(NSNotFound, 0); }
  NSInteger lo = MIN(self.pickAnchor, self.pickFocus), hi = MAX(self.pickAnchor, self.pickFocus);
  return NSMakeRange((NSUInteger)lo, (NSUInteger)(hi - lo + 1));
}
- (void)drawOCROverlay:(CGContextRef)ctx {
  void (^fill)(NSRange, CGFloat) = ^(NSRange rng, CGFloat alpha) {
    if (rng.location == NSNotFound || 0 == rng.length) { return; }
    CGContextSetRGBFillColor(ctx, 43.0 / 255.0, 110.0 / 255.0, 242.0 / 255.0, alpha);
    BOOL hasRun = NO; NSRect run = NSZeroRect; NSInteger lastSeg = -1;
    for (NSUInteger i = rng.location; i < NSMaxRange(rng) && i < self.glyphs.count; i++) {
      YWOCRGlyph *g = self.glyphs[i];
      if (hasRun && g.seg == lastSeg) { run = NSUnionRect(run, g.viewRect); }
      else { if (hasRun) { CGContextFillRect(ctx, NSInsetRect(run, -1, -1)); } run = g.viewRect; hasRun = YES; }
      lastSeg = g.seg;
    }
    if (hasRun) { CGContextFillRect(ctx, NSInsetRect(run, -1, -1)); }
  };
  fill(NSMakeRange(0, self.glyphs.count), 0.12);
  fill([self pickedRange], 0.36);
}
- (NSInteger)glyphIndexAt:(NSPoint)p {
  if (0 == self.glyphs.count) { return -1; }
  CGFloat bestDy = 1e9, bestDx = 1e9; NSInteger bestRow = 0, bestIdx = -1;
  for (YWOCRGlyph *g in self.glyphs) {
    CGFloat dy = (p.y < NSMinY(g.viewRect)) ? (NSMinY(g.viewRect) - p.y) : ((p.y > NSMaxY(g.viewRect)) ? (p.y - NSMaxY(g.viewRect)) : 0);
    if (dy < bestDy) { bestDy = dy; bestRow = g.row; }
  }
  for (NSUInteger i = 0; i < self.glyphs.count; i++) {
    YWOCRGlyph *g = self.glyphs[i]; if (g.row != bestRow) { continue; }
    CGFloat dx = (p.x < NSMinX(g.viewRect)) ? (NSMinX(g.viewRect) - p.x) : ((p.x > NSMaxX(g.viewRect)) ? (p.x - NSMaxX(g.viewRect)) : 0);
    if (dx < bestDx) { bestDx = dx; bestIdx = (NSInteger)i; }
  }
  return bestIdx;
}
- (void)sayToast:(NSString *)msg seconds:(NSTimeInterval)sec {
  self.toastText = msg; self.toastToken++; self.needsDisplay = YES;
  if (!msg) { return; }
  NSInteger tok = self.toastToken; __weak typeof(self) ws = self;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(sec * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
    if (ws && ws.toastToken == tok) { ws.toastText = nil; ws.needsDisplay = YES; }
  });
}
- (void)ocrStart {
  [self commitText]; if (!self.hasSel) { return; }
  CGFloat sx = (CGFloat)CGImageGetWidth(self.image) / self.bounds.size.width, sy = (CGFloat)CGImageGetHeight(self.image) / self.bounds.size.height;
  CGImageRef crop = CGImageCreateWithImageInRect(self.image, CGRectIntegral(CGRectMake(
      self.sel.origin.x * sx, (self.bounds.size.height - NSMaxY(self.sel)) * sy, self.sel.size.width * sx, self.sel.size.height * sy)));
  if (!crop) { return; }
  self.tool = YWMarkToolNone; self.ocrOn = YES; self.glyphs = @[]; self.hasPicked = NO;
  NSInteger tok = ++self.ocrToken; NSRect snap = self.sel;
  [self sayToast:@"正在离线识别文字…" seconds:30]; [self syncBars]; self.needsDisplay = YES;
  __weak typeof(self) ws = self;
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    NSArray<YWOCRGlyph *> *found = ywCapRunVisionOCR(crop); CGImageRelease(crop);
    dispatch_async(dispatch_get_main_queue(), ^{
      if (!ws || !ws.ocrOn || ws.ocrToken != tok) { return; }
      if (0 == found.count) { [ws ocrOff]; [ws sayToast:@"没有识别到文字" seconds:1.4]; return; }
      for (YWOCRGlyph *g in found) {
        g.viewRect = NSMakeRect(snap.origin.x + g.normBox.origin.x * snap.size.width, snap.origin.y + g.normBox.origin.y * snap.size.height,
                                g.normBox.size.width * snap.size.width, g.normBox.size.height * snap.size.height);
      }
      ws.glyphs = found; [ws sayToast:nil seconds:0]; [ws pickChanged];
    });
  });
}
- (void)ocrOff {
  if (!self.ocrOn) { return; }
  self.ocrOn = NO; self.ocrToken++; self.glyphs = @[]; self.hasPicked = NO;
  if (self.dragMode == YWDragPicking) { self.dragMode = YWDragNone; }
  [self sayToast:nil seconds:0]; [self syncBars]; self.needsDisplay = YES;
}
- (void)pickChanged {
  NSRange r = [self pickedRange]; NSUInteger cnt = 0;
  if (r.location != NSNotFound) {
    NSCharacterSet *ws = [NSCharacterSet whitespaceAndNewlineCharacterSet];
    for (NSUInteger i = r.location; i < NSMaxRange(r) && i < self.glyphs.count; i++) {
      if ([self.glyphs[i].ch stringByTrimmingCharactersInSet:ws].length > 0) { cnt++; }
    }
  }
  self.ocrLabel.stringValue = cnt > 0 ? [NSString stringWithFormat:@"已选 %lu 个字", (unsigned long)cnt] : @"拖动选字";
  [self layoutBars]; self.needsDisplay = YES;
}
- (void)pickAll { if (!self.ocrOn || 0 == self.glyphs.count) { return; } self.hasPicked = YES; self.pickAnchor = 0; self.pickFocus = (NSInteger)self.glyphs.count - 1; [self pickChanged]; }
- (void)copyPicked {
  if (!self.ocrOn || 0 == self.glyphs.count) { return; }
  NSString *txt = ywCapJoinOCRGlyphs(self.glyphs, self.hasPicked ? [self pickedRange] : NSMakeRange(0, self.glyphs.count));
  NSPasteboard *pb = [NSPasteboard generalPasteboard]; [pb clearContents]; [pb setString:txt forType:NSPasteboardTypeString];
  [self.session.host notifyEvent:YW_CAP_EV_OCR_DONE sessionEnd:NO err:0 path:nil];
  [self sayToast:@"已复制" seconds:1.2];
}

/* ============================ 鼠标、键盘与文字编辑 ============================ */
- (NSPoint)clampPt:(NSPoint)p { return NSMakePoint(MIN(MAX(p.x, 0), NSMaxX(self.bounds)), MIN(MAX(p.y, 0), NSMaxY(self.bounds))); }
- (BOOL)isPointInBarUI:(NSPoint)p {
  return (!self.bar.hidden && NSPointInRect(p, self.bar.frame)) ||
         (!self.styleBar.hidden && NSPointInRect(p, self.styleBar.frame)) ||
         (!self.ocrBar.hidden && NSPointInRect(p, self.ocrBar.frame)) ||
         (!self.modePill.hidden && NSPointInRect(p, self.modePill.frame));
}
- (BOOL)isPointInTextEditor:(NSPoint)p {
  return (self.textEditor != nil && !self.textEditor.hidden && NSPointInRect(p, self.textEditor.frame));
}
- (BOOL)isPointInRightClickIgnoredArea:(NSPoint)p {
  if ([self isPointInBarUI:p] || [self isPointInTextEditor:p]) { return YES; }
  if ([NSColorPanel sharedColorPanelExists]) {
    NSColorPanel *cp = [NSColorPanel sharedColorPanel];
    if (cp.isVisible && NSPointInRect([NSEvent mouseLocation], cp.frame)) { return YES; }
  }
  return NO;
}
- (BOOL)isScreenPointInRightClickIgnoredArea:(NSPoint)screenPt {
  if (self.closing || !self.window || !self.window.isVisible) { return NO; }
  if (!NSPointInRect(screenPt, self.window.frame)) { return NO; }
  NSPoint wp = [self.window convertPointFromScreen:screenPt];
  NSPoint p = [self convertPoint:wp fromView:nil];
  return [self isPointInRightClickIgnoredArea:p];
}
- (NSCursor *)resizeCursorForHandle:(NSInteger)hi {
  if (hi == 1 || hi == 6) { return [NSCursor resizeUpDownCursor]; }
  if (hi == 3 || hi == 4) { return [NSCursor resizeLeftRightCursor]; }
  if (hi == 0 || hi == 7) { return ywDiagResizeCursor(YES); }
  if (hi == 2 || hi == 5) { return ywDiagResizeCursor(NO); }
  return [NSCursor crosshairCursor];
}
- (NSCursor *)cursorForPoint:(NSPoint)p {
  if (self.dragMode == YWDragResizing) { return [self resizeCursorForHandle:self.resizeIdx]; }
  if (self.dragMode == YWDragMoving) { return [NSCursor closedHandCursor]; }
  if (self.dragMode == YWDragPicking) { return [NSCursor IBeamCursor]; }
  if (self.dragMode == YWDragSelecting || self.dragMode == YWDragDrawing) { return [NSCursor crosshairCursor]; }
  if (!self.active || [self isPointInBarUI:p]) { return [NSCursor arrowCursor]; }
  if ([self isPointInTextEditor:p]) { return [NSCursor IBeamCursor]; }
  NSInteger hi = [self hitHandle:p];
  if (hi >= 0) { return [self resizeCursorForHandle:hi]; }
  if (self.hasSel && NSPointInRect(p, self.sel)) {
    if (self.ocrOn || self.tool == YWMarkToolText) { return [NSCursor IBeamCursor]; }
    if (self.tool == YWMarkToolNone) { return [NSCursor openHandCursor]; }
    return [NSCursor crosshairCursor];
  }
  return [NSCursor crosshairCursor];
}
- (void)updateCursorForPoint:(NSPoint)p {
  if (self.closing || !self.window || !self.window.isVisible) { return; }
  [[self cursorForPoint:p] set];
}
- (void)updateCursorForEvent:(NSEvent *)e {
  if (self.closing || !e) { return; }
  [self updateCursorForPoint:[self convertPoint:e.locationInWindow fromView:nil]];
}
- (void)updateCursorAtCurrentMouse {
  if (self.closing || !self.window || !self.window.isVisible) { return; }
  NSPoint sp = [NSEvent mouseLocation];
  if (!NSPointInRect(sp, self.window.frame)) { return; }
  NSPoint wp = [self.window convertPointFromScreen:sp];
  NSPoint p = [self convertPoint:wp fromView:nil];
  [self updateCursorForPoint:p];
}
- (void)mouseEntered:(NSEvent *)e { [self updateCursorForEvent:e]; }
- (void)cursorUpdate:(NSEvent *)e { [self updateCursorForEvent:e]; }
- (void)mouseMoved:(NSEvent *)e {
  if (self.closing) { return; }
  NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
  if (!self.hasSel && self.dragMode == YWDragNone && self.active) {
    NSRect h = NSZeroRect; BOOL ok = [self pickWindowAt:p outRect:&h];
    if (ok != self.hasHover || (ok && !NSEqualRects(h, self.hover))) { self.hasHover = ok; self.hover = h; self.needsDisplay = YES; }
  }
  [self updateCursorForPoint:p];
}
- (void)rightMouseDown:(NSEvent *)e {
  if (self.closing) { self.rightClickArmed = NO; return; }
  NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
  self.rightClickArmed = ![self isPointInRightClickIgnoredArea:p];
}
- (void)rightMouseUp:(NSEvent *)e {
  BOOL armed = self.rightClickArmed;
  self.rightClickArmed = NO;
  if (!armed || self.closing) { return; }
  NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
  if ([self isPointInRightClickIgnoredArea:p] ||
      [self.session isScreenPointInIgnoredUI:[NSEvent mouseLocation]]) { return; }
  [self cancelText];
  [self.session endSession];
}
- (void)mouseDown:(NSEvent *)e {
  self.rightClickArmed = NO;
  if (!self.active || self.closing) { return; }
  [self commitText];
  NSPoint p = [self clampPt:[self convertPoint:e.locationInWindow fromView:nil]];
  if (!self.hasSel) { [self.session claimView:self]; self.dragMode = YWDragSelecting; self.dragStart = p; [self updateCursorForPoint:p]; return; }
  if (self.ocrOn) {
    NSInteger gi = NSPointInRect(p, self.sel) ? [self glyphIndexAt:p] : -1;
    if (gi < 0) { return; }
    if (e.clickCount >= 2) {
      NSInteger row = self.glyphs[(NSUInteger)gi].row, a = -1, b = -1;
      for (NSUInteger i = 0; i < self.glyphs.count; i++) { if (self.glyphs[i].row == row) { if (a < 0) { a = (NSInteger)i; } b = (NSInteger)i; } }
      if (a >= 0) { self.hasPicked = YES; self.pickAnchor = a; self.pickFocus = b; }
    } else { self.hasPicked = NO; self.pickPress = p; self.dragMode = YWDragPicking; }
    [self pickChanged]; [self updateCursorForPoint:p]; return;
  }
  NSInteger hi = [self hitHandle:p];
  if (hi >= 0) { self.dragMode = YWDragResizing; self.resizeIdx = hi; self.dragOrig = self.sel; [self layoutBars]; [self updateCursorForPoint:p]; return; }
  if (NSPointInRect(p, self.sel)) {
    if (e.clickCount == 2 && self.tool == YWMarkToolNone) { [self finishSave:NO]; return; }
    if (self.tool == YWMarkToolText) { [self beginTextAt:p]; [self layoutBars]; [self updateCursorForPoint:p]; return; }
    if (self.tool != YWMarkToolNone) {
      [self.redoStack removeAllObjects]; YWMarkItem *m = [[YWMarkItem alloc] init];
      m.tool = self.tool; m.color = self.drawColor; m.width = self.lineWidth;
      m.points = [NSMutableArray arrayWithObjects:[NSValue valueWithPoint:p], [NSValue valueWithPoint:p], nil];
      [self.marks addObject:m]; self.dragMode = YWDragDrawing;
    } else { self.dragMode = YWDragMoving; self.dragStart = p; self.dragOrig = self.sel; }
    [self layoutBars]; [self updateCursorForPoint:p];
  } else if (0 == self.marks.count) { self.hasSel = NO; self.dragMode = YWDragSelecting; self.dragStart = p; [self layoutBars]; [self updateCursorForPoint:p]; self.needsDisplay = YES; }
}
- (void)mouseDragged:(NSEvent *)e {
  if (self.closing) { return; }
  NSPoint p = [self clampPt:[self convertPoint:e.locationInWindow fromView:nil]];
  if (self.dragMode == YWDragSelecting) {
    self.hasSel = YES; self.sel = NSMakeRect(MIN(self.dragStart.x, p.x), MIN(self.dragStart.y, p.y), fabs(self.dragStart.x - p.x), fabs(self.dragStart.y - p.y));
  } else if (self.dragMode == YWDragMoving) {
    NSRect r = NSOffsetRect(self.dragOrig, p.x - self.dragStart.x, p.y - self.dragStart.y);
    r.origin.x = MIN(MAX(0, r.origin.x), NSMaxX(self.bounds) - r.size.width); r.origin.y = MIN(MAX(0, r.origin.y), NSMaxY(self.bounds) - r.size.height);
    CGFloat dx = r.origin.x - self.sel.origin.x, dy = r.origin.y - self.sel.origin.y;
    for (NSArray *arr in @[ self.marks, self.redoStack ]) {
      for (YWMarkItem *m in arr) { for (NSUInteger i = 0; i < m.points.count; i++) { NSPoint q = m.points[i].pointValue; m.points[i] = [NSValue valueWithPoint:NSMakePoint(q.x + dx, q.y + dy)]; } }
    }
    self.sel = r;
  } else if (self.dragMode == YWDragResizing) {
    CGFloat x0 = NSMinX(self.dragOrig), x1 = NSMaxX(self.dragOrig), y0 = NSMinY(self.dragOrig), y1 = NSMaxY(self.dragOrig);
    int dx = kHDirs[self.resizeIdx][0], dy = kHDirs[self.resizeIdx][1];
    if (dx < 0) { x0 = MIN(p.x, x1 - 12); } if (dx > 0) { x1 = MAX(p.x, x0 + 12); }
    if (dy < 0) { y0 = MIN(p.y, y1 - 12); } if (dy > 0) { y1 = MAX(p.y, y0 + 12); }
    self.sel = NSMakeRect(x0, y0, x1 - x0, y1 - y0);
  } else if (self.dragMode == YWDragDrawing && self.marks.count) {
    NSPoint q = NSMakePoint(MIN(MAX(p.x, NSMinX(self.sel)), NSMaxX(self.sel)), MIN(MAX(p.y, NSMinY(self.sel)), NSMaxY(self.sel)));
    YWMarkItem *m = self.marks.lastObject;
    if (m.tool == YWMarkToolPen) { [m.points addObject:[NSValue valueWithPoint:q]]; } else { m.points[1] = [NSValue valueWithPoint:q]; }
  } else if (self.dragMode == YWDragPicking) {
    if (!self.hasPicked && hypot(p.x - self.pickPress.x, p.y - self.pickPress.y) < 3) { return; }
    NSInteger a = self.hasPicked ? self.pickAnchor : [self glyphIndexAt:self.pickPress], i = [self glyphIndexAt:p];
    if (a >= 0 && i >= 0) { self.hasPicked = YES; self.pickAnchor = a; self.pickFocus = i; [self pickChanged]; }
  }
  [self updateCursorForPoint:p];
  self.needsDisplay = YES;
}
- (void)mouseUp:(NSEvent *)e {
  if (self.closing) { return; }
  if (self.dragMode == YWDragSelecting) {
    if (!self.hasSel || self.sel.size.width < 4 || self.sel.size.height < 4) {
      NSRect h = NSZeroRect;
      if ([self pickWindowAt:[self convertPoint:e.locationInWindow fromView:nil] outRect:&h]) { self.hasSel = YES; self.sel = h; self.hasHover = NO; }
      else { self.hasSel = NO; [self.session releaseViews]; }
    }
    self.dragMode = YWDragNone;
    if (self.hasSel && self.longTabOn && self.window.screen) { [self.session startLongOnScreen:self.window.screen localRect:self.sel]; return; }
    if (self.hasSel && self.session.initialMode == YW_CAP_MODE_OCR && !self.ocrOn) { self.session.initialMode = YW_CAP_MODE_SHOT; [self ocrStart]; }
  } else {
    if (self.dragMode == YWDragDrawing && self.marks.count && self.marks.lastObject.points.count <= 2 &&
        hypot(self.marks.lastObject.points[0].pointValue.x - self.marks.lastObject.points.lastObject.pointValue.x,
              self.marks.lastObject.points[0].pointValue.y - self.marks.lastObject.points.lastObject.pointValue.y) < 2) { [self.marks removeLastObject]; }
    self.dragMode = YWDragNone;
  }
  [self layoutBars]; self.needsDisplay = YES;
}
- (void)keyDown:(NSEvent *)e {
  BOOL cmd = (0 != (e.modifierFlags & NSEventModifierFlagCommand)); NSString *ch = [e.charactersIgnoringModifiers lowercaseString];
  if (53 == e.keyCode) { [self.session escapePressed]; return; }
  if ((36 == e.keyCode || 76 == e.keyCode) && self.hasSel) { [self finishSave:NO]; return; }
  if (cmd && [ch isEqualToString:@"z"]) { if (e.modifierFlags & NSEventModifierFlagShift) { [self doRedo]; } else { [self doUndo]; } }
  else if (cmd && [ch isEqualToString:@"s"] && self.hasSel) { [self finishSave:YES]; }
  else if (cmd && [ch isEqualToString:@"p"] && self.hasSel) { [self doPin]; }
  else if (cmd && self.ocrOn && [ch isEqualToString:@"a"]) { [self pickAll]; }
  else if (cmd && self.ocrOn && [ch isEqualToString:@"c"]) { [self copyPicked]; }
}
- (void)doUndo {
  [self commitText];
  if (self.dragMode == YWDragNone && !self.ocrOn && self.marks.count) {
    [self.redoStack addObject:self.marks.lastObject]; [self.marks removeLastObject]; self.needsDisplay = YES;
  }
}
- (void)doRedo {
  [self commitText];
  if (self.dragMode == YWDragNone && !self.ocrOn && self.redoStack.count) {
    [self.marks addObject:self.redoStack.lastObject]; [self.redoStack removeLastObject]; self.needsDisplay = YES;
  }
}
- (CGImageRef)exportAnnotated {
  if (!self.hasSel) { return NULL; }
  CGFloat sx = (CGFloat)CGImageGetWidth(self.image) / self.bounds.size.width, sy = (CGFloat)CGImageGetHeight(self.image) / self.bounds.size.height;
  CGFloat x0 = round(self.sel.origin.x * sx), x1 = round(NSMaxX(self.sel) * sx);
  CGFloat y0 = round((self.bounds.size.height - NSMaxY(self.sel)) * sy), y1 = round((self.bounds.size.height - self.sel.origin.y) * sy);
  size_t w = (size_t)MAX(0, (int)(x1 - x0)), h = (size_t)MAX(0, (int)(y1 - y0));
  CGImageRef part = (w && h) ? CGImageCreateWithImageInRect(self.image, CGRectMake(x0, y0, w, h)) : NULL;
  if (!part) { return NULL; }
  CGContextRef ctx = ywCapCreateRGBACtx(NULL, w, h, 0); CGImageRef res = NULL;
  if (ctx) {
    CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), part); CGContextScaleCTM(ctx, sx, sy);
    CGContextTranslateCTM(ctx, -x0 / sx, -(self.bounds.size.height - y1 / sy));
    [self drawMarksInContext:ctx]; res = CGBitmapContextCreateImage(ctx); CGContextRelease(ctx);
  }
  CGImageRelease(part); return res;
}
- (void)doPin {
  [self commitText]; CGImageRef cg = [self exportAnnotated]; if (!cg) { return; }
  YWMacCapHost *host = self.session.host;
  BOOL ok = [host pinImage:cg screenRect:NSOffsetRect(self.sel, self.screenFrame.origin.x, self.screenFrame.origin.y)];
  CGImageRelease(cg);
  if (!ok) { [self sayToast:@"最多同时保留 12 张贴图，请先关闭旧贴图" seconds:1.8]; return; }
  [self.session endSession];
  [host focusLatestPin];
}
- (void)finishSave:(BOOL)saveFile {
  [self commitText]; CGImageRef cg = [self exportAnnotated];
  if (cg) {
    NSString *p = ywCapDeliverImage(cg, self.sel.size, saveFile, self.session.saveDir);
    [self.session.host notifyEvent:(saveFile ? YW_CAP_EV_SAVED : YW_CAP_EV_COPIED) sessionEnd:NO err:0 path:p];
    CGImageRelease(cg);
  }
  [self.session endSession];
}
- (BOOL)isEditingText { return self.textEditor != nil; }
- (CGFloat)editorFontSize { return (self.lineWidth <= 2) ? 14 : ((self.lineWidth <= 3) ? 18 : 28); }
- (void)applyStyleToTextEditor {
  if (!self.textEditor) { return; }
  NSFont *font = [NSFont systemFontOfSize:[self editorFontSize] weight:NSFontWeightMedium];
  self.textEditor.font = font;
  self.textEditor.textColor = self.drawColor;
  NSTextView *tv = (NSTextView *)self.textEditor.currentEditor;
  if ([tv isKindOfClass:[NSTextView class]]) {
    tv.font = font;
    tv.textColor = self.drawColor;
    tv.insertionPointColor = self.drawColor;
    NSTextStorage *ts = tv.textStorage;
    if (ts.length > 0) {
      NSRange all = NSMakeRange(0, ts.length);
      [ts beginEditing];
      [ts addAttribute:NSFontAttributeName value:font range:all];
      [ts addAttribute:NSForegroundColorAttributeName value:self.drawColor range:all];
      [ts endEditing];
    }
    NSMutableDictionary *ta = [tv.typingAttributes mutableCopy] ?: [NSMutableDictionary dictionary];
    ta[NSFontAttributeName] = font;
    ta[NSForegroundColorAttributeName] = self.drawColor;
    tv.typingAttributes = ta;
    tv.needsDisplay = YES;
  }
  [self fitEditor];
  self.textEditor.needsDisplay = YES;
  if (self.window && self.window.firstResponder != self.textEditor &&
      self.window.firstResponder != self.textEditor.currentEditor) {
    [self.window makeFirstResponder:self.textEditor];
  }
}
- (void)beginTextAt:(NSPoint)p {
  [self commitText];
  NSTextField *f = [[NSTextField alloc] initWithFrame:NSZeroRect];
  f.bordered = NO; f.drawsBackground = NO; f.focusRingType = NSFocusRingTypeNone;
  f.font = [NSFont systemFontOfSize:[self editorFontSize] weight:NSFontWeightMedium]; f.textColor = self.drawColor; f.delegate = self;
  self.textEditor = f; self.editorTop = p;
  [self addSubview:f positioned:NSWindowBelow relativeTo:self.bar];
  [self fitEditor];
  [self.window makeFirstResponder:f];
  [self applyStyleToTextEditor];
}
- (void)fitEditor {
  if (!self.textEditor) { return; }
  NSTextView *tv = (NSTextView *)self.textEditor.currentEditor;
  NSString *live = ([tv isKindOfClass:[NSTextView class]] && tv.string.length) ? tv.string : self.textEditor.stringValue;
  NSSize sz = [(live.length ? live : @"字") sizeWithAttributes:@{NSFontAttributeName : self.textEditor.font}];
  CGFloat h = ceil(sz.height);
  CGFloat w = MIN(ceil(sz.width) + [self editorFontSize] * 2.0, MAX(44.0, NSMaxX(self.bounds) - self.editorTop.x - 4.0));
  self.textEditor.frame = NSMakeRect(self.editorTop.x, self.editorTop.y - h, w, h);
  [self.textEditor layoutSubtreeIfNeeded];
}
- (void)commitText {
  if (!self.textEditor) { return; }
  NSTextField *f = self.textEditor;
  self.textEditor = nil;
  NSTextView *tv = (NSTextView *)f.currentEditor;
  NSString *liveTxt = [tv isKindOfClass:[NSTextView class]] ? [tv.string copy] : nil;
  if (self.window && (self.window.firstResponder == f || self.window.firstResponder == tv)) {
    [self.window makeFirstResponder:self];
  }
  NSString *txt = f.stringValue.length ? f.stringValue : liveTxt;
  [f removeFromSuperview];
  if (txt.length) {
    [self.redoStack removeAllObjects]; YWMarkItem *m = [[YWMarkItem alloc] init];
    m.tool = YWMarkToolText; m.color = f.textColor ?: self.drawColor; m.width = f.font.pointSize; m.text = txt;
    m.points = [NSMutableArray arrayWithObject:[NSValue valueWithPoint:self.editorTop]]; [self.marks addObject:m];
  }
  self.needsDisplay = YES;
  if (!self.closing) { [self updateCursorAtCurrentMouse]; }
}
- (void)cancelText {
  if (!self.textEditor) { return; }
  NSTextField *f = self.textEditor;
  self.textEditor = nil;
  NSTextView *tv = (NSTextView *)f.currentEditor;
  if (self.window && (self.window.firstResponder == f || self.window.firstResponder == tv)) {
    [self.window makeFirstResponder:self];
  }
  [f removeFromSuperview];
  self.needsDisplay = YES;
  if (!self.closing) { [self updateCursorAtCurrentMouse]; }
}
- (void)escapeText {
  NSTextView *tv = (NSTextView *)self.textEditor.currentEditor;
  if ([tv isKindOfClass:[NSTextView class]] && [tv hasMarkedText]) {
    [tv.inputContext discardMarkedText]; [tv setMarkedText:@"" selectedRange:NSMakeRange(0, 0) replacementRange:[tv markedRange]]; [self fitEditor]; return;
  }
  [self cancelText];
}
- (void)controlTextDidChange:(NSNotification *)n { (void)n; [self fitEditor]; }
- (void)controlTextDidEndEditing:(NSNotification *)n { (void)n; [self commitText]; }
- (BOOL)control:(NSControl *)c textView:(NSTextView *)tv doCommandBySelector:(SEL)sel {
  (void)c; (void)tv; if (sel == @selector(cancelOperation:)) { [self escapeText]; return YES; } return NO;
}
@end
@interface YWOverlayWindow : NSPanel
@end
@implementation YWOverlayWindow
- (BOOL)canBecomeKeyWindow { return YES; }
- (BOOL)canBecomeMainWindow { return YES; }
@end
@interface YWShotSession ()
@property(nonatomic, strong) NSMutableArray<YWOverlayWindow *> *windows;
@property(nonatomic, strong) YWLongShotController *longCtrl;
@property(nonatomic, assign) BOOL ended;
@end
@implementation YWShotSession
+ (NSArray<YWPickTarget *> *)pickTargetsOnScreen:(NSScreen *)scr {
  CFArrayRef list = CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID);
  if (!list) { return @[]; }
  CGFloat primH = NSScreen.screens.firstObject.frame.size.height, full = scr.frame.size.width * scr.frame.size.height;
  pid_t me = getpid(); NSMutableArray *out = [NSMutableArray array];
  for (NSDictionary *w in (__bridge NSArray *)list) {
    NSInteger layer = [w[(id)kCGWindowLayer] integerValue]; pid_t pid = [w[(id)kCGWindowOwnerPID] intValue];
    double alpha = w[(id)kCGWindowAlpha] ? [w[(id)kCGWindowAlpha] doubleValue] : 1.0;
    NSDictionary *bd = w[(id)kCGWindowBounds]; CGRect r = CGRectZero;
    if ((pid == me && layer >= CGWindowLevelForKey(kCGScreenSaverWindowLevelKey)) || alpha <= 0.05 ||
        !bd || !CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)bd, &r)) { continue; }
    NSRect loc = NSIntersectionRect(NSOffsetRect(NSMakeRect(r.origin.x, primH - CGRectGetMaxY(r), r.size.width, r.size.height),
                                                 -scr.frame.origin.x, -scr.frame.origin.y), NSMakeRect(0, 0, scr.frame.size.width, scr.frame.size.height));
    if (loc.size.width < 16 || loc.size.height < 16) { continue; }
    BOOL isSys = NO;
    if (layer != 0) {
      if ([w[(id)kCGWindowOwnerName] isEqualToString:@"Window Server"] && ![w[(id)kCGWindowName] isEqualToString:@"Menubar"]) { continue; }
      if ((loc.size.width * loc.size.height) > full * 0.9) { if (layer > 0) { isSys = YES; } else { continue; } }
    }
    YWPickTarget *t = [[YWPickTarget alloc] init]; t.rect = loc; t.pid = pid; t.isSystem = isSys; [out addObject:t];
  }
  CFRelease(list); return out;
}
- (instancetype)initWithScreens:(NSArray<NSScreen *> *)screens images:(NSArray *)imgs
                           mode:(yw_cap_mode_et)mode saveDir:(NSString *)dir host:(YWMacCapHost *)host {
  if ((self = [super init])) {
    self.host = host; self.saveDir = dir; self.initialMode = mode;
    self.windows = [NSMutableArray arrayWithCapacity:screens.count];
    self.previousApp = [NSWorkspace sharedWorkspace].frontmostApplication;
    for (NSUInteger i = 0; i < screens.count && i < imgs.count; i++) {
      NSScreen *scr = screens[i];
      YWOverlayWindow *w = [[YWOverlayWindow alloc] initWithContentRect:scr.frame
          styleMask:(NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel) backing:NSBackingStoreBuffered defer:NO];
      w.floatingPanel = YES; w.hidesOnDeactivate = NO; w.becomesKeyOnlyIfNeeded = NO; [w setFrame:scr.frame display:NO];
      w.level = NSScreenSaverWindowLevel; w.opaque = YES; w.hasShadow = NO;
      w.collectionBehavior = (NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary);
      YWOverlayView *v = [[YWOverlayView alloc] initWithImage:(__bridge CGImageRef)imgs[i]
          frame:NSMakeRect(0, 0, scr.frame.size.width, scr.frame.size.height) longMode:(mode == YW_CAP_MODE_LONG)];
      v.session = self; v.targets = [YWShotSession pickTargetsOnScreen:scr]; v.screenFrame = scr.frame;
      w.contentView = v; [self.windows addObject:w];
    }
    [NSApp activateIgnoringOtherApps:YES];
    NSPoint ml = [NSEvent mouseLocation]; YWOverlayWindow *focus = self.windows.firstObject;
    for (YWOverlayWindow *w in self.windows) { [w makeKeyAndOrderFront:nil]; [w makeFirstResponder:w.contentView]; if (NSPointInRect(ml, w.frame)) { focus = w; } }
    [focus makeKeyWindow];
    if ([focus.contentView isKindOfClass:[YWOverlayView class]]) {
      [(YWOverlayView *)focus.contentView updateCursorAtCurrentMouse];
    } else {
      [[NSCursor crosshairCursor] set];
    }
  }
  return self;
}
- (BOOL)isScreenPointInIgnoredUI:(NSPoint)screenPt {
  for (YWOverlayWindow *w in self.windows) {
    if ([w.contentView isKindOfClass:[YWOverlayView class]] &&
        [(YWOverlayView *)w.contentView isScreenPointInRightClickIgnoredArea:screenPt]) {
      return YES;
    }
  }
  return NO;
}
- (void)startLongOnScreen:(NSScreen *)scr localRect:(NSRect)r {
  for (YWOverlayWindow *w in self.windows) {
    if ([w.contentView isKindOfClass:[YWOverlayView class]]) { [(YWOverlayView *)w.contentView prepareForClose]; }
    [w orderOut:nil]; w.contentView = nil;
  }
  [self.windows removeAllObjects]; [[NSCursor arrowCursor] set];
  __weak typeof(self) ws = self;
  self.longCtrl = [[YWLongShotController alloc] initWithScreen:scr localRect:r saveDir:self.saveDir host:self.host onEnd:^{ [ws endSession]; }];
  self.longCtrl.previousApp = self.previousApp; [self.longCtrl start];
}
- (void)claimView:(NSView *)v {
  for (YWOverlayWindow *w in self.windows) {
    YWOverlayView *ov = (YWOverlayView *)w.contentView;
    if (ov != v) { ov.active = NO; ov.needsDisplay = YES; [ov updateCursorAtCurrentMouse]; }
  }
}
- (void)releaseViews {
  for (YWOverlayWindow *w in self.windows) {
    YWOverlayView *ov = (YWOverlayView *)w.contentView;
    ov.active = YES; ov.needsDisplay = YES; [ov updateCursorAtCurrentMouse];
  }
}
- (void)escapePressed {
  for (YWOverlayWindow *w in self.windows) { YWOverlayView *ov = (YWOverlayView *)w.contentView; if ([ov isEditingText]) { [ov escapeText]; return; } }
  [self endSession];
}
- (void)endSession {
  if (self.ended) { return; }
  self.ended = YES; [self.longCtrl close]; self.longCtrl = nil;
  for (YWOverlayWindow *w in self.windows) {
    if ([w.contentView isKindOfClass:[YWOverlayView class]]) { [(YWOverlayView *)w.contentView prepareForClose]; }
    [w orderOut:nil]; w.contentView = nil;
  }
  [self.windows removeAllObjects]; [[NSCursor arrowCursor] set]; [self.host onSessionEnded];
}
@end
