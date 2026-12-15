/**
 ******************************************************************************
 * @file    yw_mac_capture.m
 * @brief   macOS 截图进程主控：ScreenCaptureKit 抓帧、贴图浮窗、长截屏控制器与离线 Vision OCR。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#import "yw_mac_capture_int.h"
#import <ApplicationServices/ApplicationServices.h>
#import <ImageIO/ImageIO.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <Vision/Vision.h>
#include "capture/yw_cap_plat.h"
#include "capture/yw_stitch.h"
#include <dm/mem.h>
#include <string.h>
NSColor *ywCapGoldColor(void) { return [NSColor colorWithSRGBRed:0.949 green:0.718 blue:0.020 alpha:1]; }
NSColor *ywCapPaperColor(void) { return [NSColor colorWithSRGBRed:0.980 green:0.976 blue:0.965 alpha:1]; }
NSColor *ywCapInkColor(void) { return [NSColor colorWithSRGBRed:0.10 green:0.10 blue:0.10 alpha:1]; }
CGContextRef ywCapCreateRGBACtx(void *buf, size_t w, size_t h, size_t stride) {
  CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef ctx = CGBitmapContextCreate(buf, w, h, 8, stride, cs,
                                           (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
  if (cs) { CGColorSpaceRelease(cs); }
  return ctx;
}
NSPanel *ywCapMakePanel(NSRect f, NSWindowLevel lvl, BOOL shadow, BOOL ignoreMouse) {
  NSPanel *p = [[NSPanel alloc]
      initWithContentRect:f styleMask:(NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel)
                  backing:NSBackingStoreBuffered defer:NO];
  [p setFrame:f display:NO];
  p.level = lvl; p.opaque = NO; p.backgroundColor = [NSColor clearColor];
  p.hasShadow = shadow; p.ignoresMouseEvents = ignoreMouse; p.hidesOnDeactivate = NO;
  p.collectionBehavior = (NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary);
  return p;
}
static BOOL ywCapWritePasteboard(CGImageRef cgImg, NSSize ptSz) {
  if (!cgImg) { return NO; }
  NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithCGImage:cgImg];
  rep.size = ptSz;
  NSImage *img = [[NSImage alloc] initWithSize:ptSz];
  [img addRepresentation:rep];
  NSPasteboard *pb = [NSPasteboard generalPasteboard];
  [pb clearContents];
  return [pb writeObjects:@[ img ]];
}
NSString *ywCapDeliverImage(CGImageRef cgImg, NSSize ptSz, BOOL saveFile, NSString *dir) {
  if (!ywCapWritePasteboard(cgImg, ptSz)) { return nil; }
  if (!saveFile) { return nil; }
  NSString *base = [(dir.length ? dir : @"~/Desktop") stringByExpandingTildeInPath];
  [[NSFileManager defaultManager] createDirectoryAtPath:base withIntermediateDirectories:YES attributes:nil error:nil];
  NSDateFormatter *df = [[NSDateFormatter alloc] init]; df.dateFormat = @"yyyy-MM-dd HH.mm.ss";
  NSString *path = [base stringByAppendingPathComponent:[NSString stringWithFormat:@"一苇截图 %@.png", [df stringFromDate:[NSDate date]]]];
  CGImageDestinationRef dest = CGImageDestinationCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:path],
                                                               (__bridge CFStringRef)UTTypePNG.identifier, 1, NULL);
  if (!dest) { return nil; }
  CGImageDestinationAddImage(dest, cgImg, NULL);
  BOOL ok = CGImageDestinationFinalize(dest);
  CFRelease(dest);
  return ok ? path : nil;
}

/* ============================ 本地离线 Vision OCR ============================ */
@implementation YWOCRGlyph
@end
static CGFloat ywCharWidthWeight(NSString *ch) {
  if (0 == ch.length) { return 0.55; }
  unichar u = [ch characterAtIndex:0];
  return (u < 0x80u) ? 0.55 : 1.0;
}
static NSArray<YWOCRGlyph *> *ywSpreadText(VNRecognizedText *txt, CGRect whole, NSInteger seg, NSInteger row) {
  NSString *s = txt.string;
  if (0 == s.length) { return @[]; }
  NSMutableArray<NSString *> *chars = [NSMutableArray array];
  NSMutableArray<NSValue *> *boxes = [NSMutableArray array];
  for (NSUInteger idx = 0; idx < s.length;) {
    NSRange r = [s rangeOfComposedCharacterSequenceAtIndex:idx];
    [chars addObject:[s substringWithRange:r]];
    VNRectangleObservation *ob = [txt boundingBoxForRange:r error:nil];
    CGRect b = (ob && ob.boundingBox.size.width > 0.0) ? ob.boundingBox : CGRectNull;
    [boxes addObject:[NSValue valueWithRect:NSRectFromCGRect(b)]];
    idx = NSMaxRange(r);
  }
  NSMutableArray<YWOCRGlyph *> *out = [NSMutableArray arrayWithCapacity:chars.count];
  for (NSUInteger k = 0; k < chars.count;) {
    CGRect bk = NSRectToCGRect(boxes[k].rectValue);
    NSUInteger e = k + 1;
    while (e < chars.count) {
      CGRect be = NSRectToCGRect(boxes[e].rectValue);
      if (!((CGRectIsNull(bk) && CGRectIsNull(be)) || (!CGRectIsNull(bk) && !CGRectIsNull(be) && CGRectEqualToRect(bk, be)))) { break; }
      e++;
    }
    CGFloat x0 = !CGRectIsNull(bk) ? CGRectGetMinX(bk) : (out.count ? CGRectGetMaxX(out.lastObject.normBox) : CGRectGetMinX(whole));
    CGFloat x1 = !CGRectIsNull(bk) ? CGRectGetMaxX(bk) : ((e < chars.count && !CGRectIsNull(NSRectToCGRect(boxes[e].rectValue)))
                                                           ? CGRectGetMinX(NSRectToCGRect(boxes[e].rectValue)) : CGRectGetMaxX(whole));
    if (x1 < x0) { x1 = x0; }
    CGFloat totW = 0.0;
    NSMutableArray<NSNumber *> *ws = [NSMutableArray arrayWithCapacity:(e - k)];
    /* 纯无锁字符宽比例估算（零 NSFont / AppKit 主线程锁依赖，彻底杜绝后台 OCR 死锁） */
    for (NSUInteger n = k; n < e; n++) { CGFloat w = ywCharWidthWeight(chars[n]); [ws addObject:@(w)]; totW += w; }
    CGFloat x = x0;
    for (NSUInteger n = k; n < e; n++) {
      CGFloat w = (totW > 0.0) ? ((x1 - x0) * ws[n - k].doubleValue / totW) : 0.0;
      YWOCRGlyph *g = [[YWOCRGlyph alloc] init];
      g.ch = chars[n]; g.normBox = CGRectMake(x, whole.origin.y, MAX(0.0, w), whole.size.height); g.seg = seg; g.row = row;
      [out addObject:g]; x += w;
    }
    k = e;
  }
  return out;
}
NSArray<YWOCRGlyph *> *ywCapRunVisionOCR(CGImageRef cgImg) {
  if (!cgImg || CGImageGetWidth(cgImg) < 2u || CGImageGetHeight(cgImg) < 2u) { return @[]; }
  VNRecognizeTextRequest *req = [[VNRecognizeTextRequest alloc] init];
  req.recognitionLevel = VNRequestTextRecognitionLevelAccurate;
  req.recognitionLanguages = @[ @"zh-Hans", @"zh-Hant", @"en-US" ];
  req.usesLanguageCorrection = YES;
  NSError *err = nil;
  VNImageRequestHandler *h = [[VNImageRequestHandler alloc] initWithCGImage:cgImg options:@{}];
  if (![h performRequests:@[ req ] error:&err] || err != nil) { return @[]; }
  NSMutableArray<VNRecognizedTextObservation *> *segs = [NSMutableArray array];
  for (VNRecognizedTextObservation *o in req.results) {
    if ([o topCandidates:1].firstObject.string.length > 0) { [segs addObject:o]; }
  }
  [segs sortUsingComparator:^NSComparisonResult(VNRecognizedTextObservation *a, VNRecognizedTextObservation *b) {
    CGFloat ma = CGRectGetMidY(a.boundingBox), mb = CGRectGetMidY(b.boundingBox);
    return (ma > mb) ? NSOrderedAscending : ((ma < mb) ? NSOrderedDescending : NSOrderedSame);
  }];
  NSMutableArray<NSMutableArray<VNRecognizedTextObservation *> *> *rows = [NSMutableArray array];
  for (VNRecognizedTextObservation *s in segs) {
    VNRecognizedTextObservation *lead = rows.lastObject.firstObject;
    if (lead && fabs(CGRectGetMidY(lead.boundingBox) - CGRectGetMidY(s.boundingBox)) <
                    MIN(lead.boundingBox.size.height, s.boundingBox.size.height) * 0.5) { [rows.lastObject addObject:s]; }
    else { [rows addObject:[NSMutableArray arrayWithObject:s]]; }
  }
  NSMutableArray<YWOCRGlyph *> *out = [NSMutableArray array];
  NSInteger segIdx = 0;
  for (NSUInteger r = 0; r < rows.count; r++) {
    NSArray<VNRecognizedTextObservation *> *sorted = [rows[r] sortedArrayUsingComparator:^NSComparisonResult(
        VNRecognizedTextObservation *a, VNRecognizedTextObservation *b) {
      CGFloat xa = CGRectGetMinX(a.boundingBox), xb = CGRectGetMinX(b.boundingBox);
      return (xa < xb) ? NSOrderedAscending : ((xa > xb) ? NSOrderedDescending : NSOrderedSame);
    }];
    for (VNRecognizedTextObservation *o in sorted) {
      VNRecognizedText *t = [o topCandidates:1].firstObject;
      if (t) { [out addObjectsFromArray:ywSpreadText(t, o.boundingBox, segIdx++, (NSInteger)r)]; }
    }
  }
  return out;
}
NSString *ywCapJoinOCRGlyphs(NSArray<YWOCRGlyph *> *glyphs, NSRange range) {
  if (0 == glyphs.count || range.location >= glyphs.count) { return @""; }
  NSMutableString *s = [NSMutableString string];
  YWOCRGlyph *prev = nil;
  for (NSUInteger i = range.location, end = MIN(NSMaxRange(range), glyphs.count); i < end; i++) {
    YWOCRGlyph *g = glyphs[i];
    if (prev) { [s appendString:(g.row != prev.row) ? @"\n" : ((g.seg != prev.seg) ? @" " : @"")]; }
    [s appendString:g.ch]; prev = g;
  }
  return s;
}

/* ============================ 贴图浮窗 YWPinPanel ============================ */
@interface YWPinToastView : NSView
@property(nonatomic, copy) NSString *text;
- (NSSize)fittingSizeForText;
@end
@implementation YWPinToastView
- (NSView *)hitTest:(NSPoint)point { (void)point; return nil; }
- (NSSize)fittingSizeForText {
  if (0 == self.text.length) { return NSZeroSize; }
  NSSize s = [self.text sizeWithAttributes:@{
    NSFontAttributeName : [NSFont systemFontOfSize:13 weight:NSFontWeightMedium]
  }];
  return NSMakeSize(ceil(s.width) + 28.0, ceil(s.height) + 12.0);
}
- (void)drawRect:(NSRect)d {
  (void)d;
  if (0 == self.text.length) { return; }
  [[NSColor colorWithWhite:0.08 alpha:0.88] setFill];
  [[NSBezierPath bezierPathWithRoundedRect:self.bounds xRadius:8.0 yRadius:8.0] fill];
  NSDictionary *attrs = @{
    NSFontAttributeName : [NSFont systemFontOfSize:13 weight:NSFontWeightMedium],
    NSForegroundColorAttributeName : [NSColor whiteColor]
  };
  NSSize ts = [self.text sizeWithAttributes:attrs];
  [self.text drawAtPoint:NSMakePoint(floor((self.bounds.size.width - ts.width) * 0.5),
                                     floor((self.bounds.size.height - ts.height) * 0.5))
          withAttributes:attrs];
}
@end
@interface YWPinContentView : NSView
@property(nonatomic, assign) CGImageRef image;
@property(nonatomic, weak) YWPinPanel *owner;
@property(nonatomic, copy) NSString *saveDir;
@property(nonatomic, assign) NSSize baseSize;
@property(nonatomic, strong) YWPinToastView *toastView;
@property(nonatomic, assign) NSInteger toastToken;
- (void)hideToastImmediately;
- (BOOL)handlePinShortcut:(NSEvent *)e;
@end
@interface YWPinPanel ()
@property(nonatomic, copy) void (^onCloseBlock)(YWPinPanel *);
@property(nonatomic, assign) BOOL closed;
- (void)closePin;
@end
@implementation YWPinContentView { CGFloat _zoom; NSPoint _dragStart; NSRect _winStart; }
- (void)dealloc { if (_image) { CGImageRelease(_image); } }
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent *)e { (void)e; return YES; }
- (void)layout { [super layout]; [self centerToast]; }
- (void)centerToast {
  if (!self.toastView || self.toastView.hidden) { return; }
  NSSize ts = [self.toastView fittingSizeForText];
  CGFloat w = MIN(ts.width, MAX(24.0, self.bounds.size.width - 8.0));
  CGFloat h = MIN(ts.height, MAX(20.0, self.bounds.size.height - 8.0));
  self.toastView.frame = NSMakeRect(floor((self.bounds.size.width - w) * 0.5),
                                    floor((self.bounds.size.height - h) * 0.5), w, h);
}
- (void)showToast:(NSString *)msg {
  if (0 == msg.length) { return; }
  if (!self.toastView) {
    self.toastView = [[YWPinToastView alloc] initWithFrame:NSZeroRect];
    self.toastView.wantsLayer = YES; self.toastView.hidden = YES;
    [self addSubview:self.toastView];
  }
  self.toastToken++;
  NSInteger tok = self.toastToken;
  self.toastView.text = msg; self.toastView.hidden = NO;
  [self centerToast]; self.toastView.needsDisplay = YES;
  [NSAnimationContext runAnimationGroup:^(NSAnimationContext *ctx) {
    ctx.duration = 0.0;
    self.toastView.animator.alphaValue = 1.0;
  } completionHandler:nil];
  self.toastView.alphaValue = 1.0;
  __weak typeof(self) ws = self;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(1150 * NSEC_PER_MSEC)),
                 dispatch_get_main_queue(), ^{
    YWPinContentView *s = ws;
    if (!s || s.toastToken != tok) { return; }
    [NSAnimationContext runAnimationGroup:^(NSAnimationContext *ctx) {
      ctx.duration = 0.25;
      s.toastView.animator.alphaValue = 0.0;
    } completionHandler:^{
      YWPinContentView *s2 = ws;
      if (s2 && s2.toastToken == tok) { s2.toastView.hidden = YES; }
    }];
  });
}
- (void)hideToastImmediately {
  self.toastToken++;
  self.toastView.hidden = YES;
}
- (void)drawRect:(NSRect)d {
  (void)d; CGContextRef ctx = [NSGraphicsContext currentContext].CGContext;
  if (!ctx || !self.image) { return; }
  CGContextSetInterpolationQuality(ctx, kCGInterpolationHigh); CGContextDrawImage(ctx, self.bounds, self.image);
  [ywCapGoldColor() setStroke]; NSBezierPath *b = [NSBezierPath bezierPathWithRect:NSInsetRect(self.bounds, 0.75, 0.75)];
  b.lineWidth = 1.5; [b stroke];
}
- (void)mouseDown:(NSEvent *)e {
  [NSApp activateIgnoringOtherApps:YES];
  if (self.window) {
    [self.window makeKeyAndOrderFront:nil];
    [self.window makeFirstResponder:self];
  }
  if (e.clickCount >= 2) { [self copyAction:nil]; return; }
  _dragStart = [NSEvent mouseLocation]; _winStart = self.window.frame;
}
- (void)mouseDragged:(NSEvent *)e {
  (void)e; NSPoint cur = [NSEvent mouseLocation];
  [self.window setFrameOrigin:NSOffsetRect(_winStart, cur.x - _dragStart.x, cur.y - _dragStart.y).origin];
}
- (void)scrollWheel:(NSEvent *)e {
  if (fabs(e.scrollingDeltaY) < 0.1) { return; }
  _zoom = MIN(3.0, MAX(0.25, (_zoom > 0 ? _zoom : 1.0) * (e.scrollingDeltaY > 0 ? 1.08 : 0.92)));
  NSRect f = self.window.frame;
  NSSize ns = NSMakeSize(MAX(36, round(self.baseSize.width * _zoom)), MAX(36, round(self.baseSize.height * _zoom)));
  [self.window setFrame:NSMakeRect(NSMidX(f) - ns.width * 0.5, NSMidY(f) - ns.height * 0.5, ns.width, ns.height) display:YES];
}
- (NSMenu *)menuForEvent:(NSEvent *)e {
  (void)e; NSMenu *m = [[NSMenu alloc] initWithTitle:@"Pin"];
  [m addItemWithTitle:@"复制图片" action:@selector(copyAction:) keyEquivalent:@"c"];
  [m addItemWithTitle:@"保存图片" action:@selector(saveAction:) keyEquivalent:@"s"];
  [m addItem:[NSMenuItem separatorItem]];
  [m addItemWithTitle:@"关闭贴图" action:@selector(closeAction:) keyEquivalent:@"w"];
  return m;
}
- (BOOL)handlePinShortcut:(NSEvent *)e {
  if (!e || NSEventTypeKeyDown != e.type) { return NO; }
  NSEventModifierFlags mods = (e.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask);
  BOOL cmdOnly = ((mods & NSEventModifierFlagCommand) != 0) &&
                 ((mods & (NSEventModifierFlagControl | NSEventModifierFlagOption | NSEventModifierFlagShift)) == 0);
  if (cmdOnly) {
    NSString *ch = [e.charactersIgnoringModifiers lowercaseString];
    if ([ch isEqualToString:@"c"]) { [self copyAction:nil]; return YES; }
    if ([ch isEqualToString:@"s"]) { [self saveAction:nil]; return YES; }
    if ([ch isEqualToString:@"w"]) { [self.owner closePin]; return YES; }
  }
  if (53 == e.keyCode &&
      0 == (mods & (NSEventModifierFlagCommand | NSEventModifierFlagControl | NSEventModifierFlagOption))) {
    [self.owner closePin];
    return YES;
  }
  return NO;
}
- (BOOL)performKeyEquivalent:(NSEvent *)e {
  if ([self handlePinShortcut:e]) { return YES; }
  return [super performKeyEquivalent:e];
}
- (void)keyDown:(NSEvent *)e {
  if ([self handlePinShortcut:e]) { return; }
  [super keyDown:e];
}
- (void)cancelOperation:(id)sender { (void)sender; [self.owner closePin]; }
- (IBAction)copyAction:(id)s {
  (void)s;
  if (ywCapWritePasteboard(self.image, self.baseSize)) { [self showToast:@"已复制"]; }
}
- (IBAction)saveAction:(id)s {
  (void)s;
  NSString *p = ywCapDeliverImage(self.image, self.baseSize, YES, self.saveDir);
  if (p.length > 0) { [self showToast:@"已保存"]; }
}
- (IBAction)closeAction:(id)s { (void)s; [self.owner closePin]; }
@end
@implementation YWPinPanel
- (BOOL)canBecomeKeyWindow { return YES; }
- (BOOL)performKeyEquivalent:(NSEvent *)e {
  if ([self.contentView isKindOfClass:[YWPinContentView class]] &&
      [(YWPinContentView *)self.contentView handlePinShortcut:e]) {
    return YES;
  }
  return [super performKeyEquivalent:e];
}
- (void)keyDown:(NSEvent *)e {
  if ([self.contentView isKindOfClass:[YWPinContentView class]] &&
      [(YWPinContentView *)self.contentView handlePinShortcut:e]) {
    return;
  }
  [super keyDown:e];
}
- (void)cancelOperation:(id)sender {
  (void)sender;
  [self closePin];
}
- (instancetype)initWithImage:(CGImageRef)img screenRect:(NSRect)r saveDir:(NSString *)dir
                      onClose:(void (^)(YWPinPanel *))onClose {
  if ((self = [super initWithContentRect:r styleMask:(NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel)
                                 backing:NSBackingStoreBuffered defer:NO])) {
    self.onCloseBlock = onClose; self.floatingPanel = YES; self.becomesKeyOnlyIfNeeded = NO;
    self.level = NSFloatingWindowLevel; self.opaque = NO; self.hasShadow = YES;
    self.hidesOnDeactivate = NO;
    self.collectionBehavior = (NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary);
    YWPinContentView *v = [[YWPinContentView alloc] initWithFrame:NSMakeRect(0, 0, r.size.width, r.size.height)];
    v.image = CGImageRetain(img); v.owner = self; v.baseSize = r.size; v.saveDir = dir;
    v.autoresizingMask = (NSViewWidthSizable | NSViewHeightSizable); self.contentView = v;
    [self makeFirstResponder:v];
  }
  return self;
}
- (void)closePin {
  if (self.closed) { return; }
  self.closed = YES;
  if ([self.contentView isKindOfClass:[YWPinContentView class]]) {
    [(YWPinContentView *)self.contentView hideToastImmediately];
  }
  [self orderOut:nil];
  void (^cb)(YWPinPanel *) = self.onCloseBlock; self.onCloseBlock = nil;
  if (cb) { cb(self); }
}
@end

/* ============================ 长截屏控制器（调用纯 C11 yw_stitch） ============================ */
@interface YWLongFrameView : NSView
@property(nonatomic, assign) NSRect hole;
@end
@implementation YWLongFrameView
- (void)drawRect:(NSRect)d {
  (void)d;
  CGContextRef ctx = [NSGraphicsContext currentContext].CGContext;
  if (!ctx) { return; }
  CGContextSetRGBFillColor(ctx, 0, 0, 0, 0.35); CGContextFillRect(ctx, self.bounds);
  CGContextClearRect(ctx, self.hole);
  [ywCapGoldColor() setStroke];
  NSBezierPath *b = [NSBezierPath bezierPathWithRect:NSInsetRect(self.hole, -1.5, -1.5)];
  b.lineWidth = 1.5; [b stroke];
}
@end
typedef struct yw__mac_ex { uint8 *pBuf; size_t uStr; uint32 uMaxH; } yw__mac_ex_st;
static int yw__mac_row_cb(dm_in uint32 y, dm_in const uint8 *pRow, dm_in uint32 w, dm_io void *pU) {
  yw__mac_ex_st *pE = (yw__mac_ex_st *)pU;
  if (!pE || !pE->pBuf || y >= pE->uMaxH) { return DM_RANGE; }
  memcpy(pE->pBuf + ((size_t)y * pE->uStr), pRow, (size_t)w * 4u);
  return 0;
}
@interface YWLongPreviewView : NSView
@property(nonatomic, assign) CGImageRef tailImage;
@end
@implementation YWLongPreviewView
- (void)dealloc { if (_tailImage) { CGImageRelease(_tailImage); } }
- (void)setTailImage:(CGImageRef)img {
  if (_tailImage) { CGImageRelease(_tailImage); }
  _tailImage = img ? CGImageRetain(img) : NULL; self.needsDisplay = YES;
}
- (void)drawRect:(NSRect)d {
  (void)d; [[NSColor colorWithWhite:0.93 alpha:1] setFill]; NSRectFill(self.bounds);
  CGContextRef ctx = [NSGraphicsContext currentContext].CGContext;
  if (!ctx || !_tailImage) { return; }
  CGFloat w = self.bounds.size.width;
  CGFloat h = ((CGFloat)CGImageGetHeight(_tailImage) * w) / MAX(1.0, (CGFloat)CGImageGetWidth(_tailImage));
  CGContextDrawImage(ctx, CGRectMake(0, 0, w, MIN(h, self.bounds.size.height)), _tailImage);
}
@end
typedef NS_ENUM(NSInteger, YWScrollDriveMode) { YWDriveManual = 0, YWDriveAuto, YWDriveSeek };
@interface YWLongShotController ()
@property(nonatomic, strong) NSScreen *screen;
@property(nonatomic, assign) NSRect rect;
@property(nonatomic, copy) NSString *saveDir;
@property(nonatomic, weak) YWMacCapHost *host;
@property(nonatomic, copy) void (^onEndBlock)(void);
@property(nonatomic, assign) yw_stitch_t *stitcher;
@property(nonatomic, strong) NSPanel *frameWin, *panel;
@property(nonatomic, strong) YWLongPreviewView *preview;
@property(nonatomic, strong) NSTextField *statusLabel;
@property(nonatomic, strong) NSButton *autoBtn, *backBtn;
@property(nonatomic, strong) NSTimer *timer;
@property(nonatomic, strong) id globalEscMonitor, localEscMonitor;
@property(nonatomic, strong) SCContentFilter *filter;
@property(nonatomic, strong) SCStreamConfiguration *streamCfg;
@property(nonatomic, assign) YWScrollDriveMode driveMode;
@property(nonatomic, assign) int32_t scrollDir;
@property(nonatomic, assign) int idleTicks, wrongWayTicks, seekTicks;
@property(nonatomic, assign) BOOL busy, closed;
@end
@implementation YWLongShotController
- (instancetype)initWithScreen:(NSScreen *)scr localRect:(NSRect)r saveDir:(NSString *)dir
                          host:(YWMacCapHost *)host onEnd:(void (^)(void))onEnd {
  if ((self = [super init])) {
    self.screen = scr; self.saveDir = dir; self.host = host; self.onEndBlock = onEnd; self.scrollDir = -1;
    self.rect = NSMakeRect(round(r.origin.x), round(r.origin.y), MAX(24, round(r.size.width)), MAX(36, round(r.size.height)));
    (void)yw_stitch_create(&_stitcher);
  }
  return self;
}
- (void)dealloc {
  if (_globalEscMonitor) { [NSEvent removeMonitor:_globalEscMonitor]; _globalEscMonitor = nil; }
  if (_localEscMonitor) { [NSEvent removeMonitor:_localEscMonitor]; _localEscMonitor = nil; }
  yw_stitch_destroy(_stitcher); _stitcher = NULL;
}
static BOOL ywIsPlainEscKeyEvent(NSEvent *e) {
  if (!e || 53 != e.keyCode) { return NO; }
  NSEventModifierFlags mods = (e.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask);
  return (0 == (mods & (NSEventModifierFlagCommand | NSEventModifierFlagControl | NSEventModifierFlagOption)));
}
- (void)startEscMonitors {
  [self stopEscMonitors];
  if (self.closed) { return; }
  __weak typeof(self) ws = self;
  self.globalEscMonitor = [NSEvent addGlobalMonitorForEventsMatchingMask:NSEventMaskKeyDown
                                                                 handler:^(NSEvent *e) {
    if (!ywIsPlainEscKeyEvent(e)) { return; }
    dispatch_async(dispatch_get_main_queue(), ^{
      YWLongShotController *s = ws;
      if (s && !s.closed) { [s onCancel:nil]; }
    });
  }];
  self.localEscMonitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown
                                                               handler:^NSEvent *(NSEvent *e) {
    if (!ywIsPlainEscKeyEvent(e)) { return e; }
    YWLongShotController *s = ws;
    if (!s || s.closed) { return e; }
    dispatch_async(dispatch_get_main_queue(), ^{
      YWLongShotController *s2 = ws;
      if (s2 && !s2.closed) { [s2 onCancel:nil]; }
    });
    return nil;
  }];
}
- (void)stopEscMonitors {
  if (self.globalEscMonitor) { [NSEvent removeMonitor:self.globalEscMonitor]; self.globalEscMonitor = nil; }
  if (self.localEscMonitor) { [NSEvent removeMonitor:self.localEscMonitor]; self.localEscMonitor = nil; }
}
- (NSButton *)makeBtn:(NSString *)t frame:(NSRect)f act:(SEL)a gold:(BOOL)g {
  NSButton *b = [NSButton buttonWithTitle:t target:self action:a];
  b.frame = f; b.bezelStyle = NSBezelStyleRounded; b.font = [NSFont systemFontOfSize:12];
  if (g) { b.bezelColor = ywCapGoldColor(); }
  return b;
}
static SCContentFilter *ywFilterForScreen(SCShareableContent *content, NSScreen *scr) {
  CGDirectDisplayID did = (CGDirectDisplayID)[scr.deviceDescription[@"NSScreenNumber"] unsignedIntValue];
  SCDisplay *disp = nil;
  for (SCDisplay *d in content.displays) { if (d.displayID == did) { disp = d; break; } }
  if (!disp) { return nil; }
  pid_t me = getpid();
  NSMutableArray *mine = [NSMutableArray array];
  for (SCRunningApplication *a in content.applications) { if (a.processID == me) { [mine addObject:a]; } }
  return [[SCContentFilter alloc] initWithDisplay:disp excludingApplications:mine exceptingWindows:@[]];
}
- (void)start {
  NSRect sf = self.screen.frame;
  self.frameWin = ywCapMakePanel(sf, NSScreenSaverWindowLevel, NO, YES);
  YWLongFrameView *fv = [[YWLongFrameView alloc] initWithFrame:NSMakeRect(0, 0, sf.size.width, sf.size.height)];
  fv.hole = self.rect; self.frameWin.contentView = fv; [self.frameWin orderFrontRegardless];
  CGFloat pw = 200, preH = MAX(120, MIN(self.rect.size.height - 132, 360)), ph = preH + 132;
  CGFloat px = NSMaxX(self.rect) + 12;
  if (px + pw > sf.size.width - 4) { px = NSMinX(self.rect) - 12 - pw; }
  if (px < 4) { px = NSMaxX(self.rect) - pw - 8; }
  CGFloat py = MIN(MAX(4, NSMaxY(self.rect) - ph), sf.size.height - ph - 4);
  self.panel = ywCapMakePanel(NSMakeRect(sf.origin.x + px, sf.origin.y + py, pw, ph), NSScreenSaverWindowLevel + 1, YES, NO);
  NSView *box = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, pw, ph)];
  box.wantsLayer = YES; box.layer.backgroundColor = ywCapPaperColor().CGColor; box.layer.cornerRadius = 10;
  self.preview = [[YWLongPreviewView alloc] initWithFrame:NSMakeRect(10, 122, pw - 20, preH)];
  self.preview.wantsLayer = YES; self.preview.layer.cornerRadius = 4; self.preview.layer.masksToBounds = YES;
  self.statusLabel = [NSTextField wrappingLabelWithString:@"在框内向下滚动页面，自动拼接长图"];
  self.statusLabel.frame = NSMakeRect(10, 74, pw - 20, 42);
  self.statusLabel.font = [NSFont systemFontOfSize:11.5]; self.statusLabel.textColor = [NSColor colorWithWhite:0.22 alpha:1];
  self.autoBtn = [self makeBtn:@"自动滚动" frame:NSMakeRect(8, 42, 88, 26) act:@selector(onAuto:) gold:NO];
  self.backBtn = [self makeBtn:@"回到断点" frame:NSMakeRect(104, 42, 88, 26) act:@selector(onBack:) gold:NO];
  self.backBtn.hidden = YES;
  for (NSView *v in @[ self.preview, self.statusLabel, self.autoBtn, self.backBtn,
                       [self makeBtn:@"取消" frame:NSMakeRect(8, 8, 56, 26) act:@selector(onCancel:) gold:NO],
                       [self makeBtn:@"保存" frame:NSMakeRect(70, 8, 56, 26) act:@selector(onSave:) gold:NO],
                       [self makeBtn:@"完成" frame:NSMakeRect(132, 8, 60, 26) act:@selector(onDone:) gold:YES] ]) { [box addSubview:v]; }
  self.panel.contentView = box; [self.panel orderFrontRegardless];
  [self startEscMonitors];
  if (self.previousApp) { [self.previousApp activateWithOptions:0]; } else { [NSApp deactivate]; }
  CGFloat sc = self.screen.backingScaleFactor;
  SCStreamConfiguration *cfg = [[SCStreamConfiguration alloc] init];
  cfg.sourceRect = CGRectMake(self.rect.origin.x, sf.size.height - NSMaxY(self.rect), self.rect.size.width, self.rect.size.height);
  cfg.width = (size_t)llround(self.rect.size.width * sc); cfg.height = (size_t)llround(self.rect.size.height * sc);
  cfg.showsCursor = NO; self.streamCfg = cfg;
  __weak typeof(self) ws = self;
  [SCShareableContent getShareableContentExcludingDesktopWindows:NO onScreenWindowsOnly:YES
      completionHandler:^(SCShareableContent *content, NSError *err) {
    dispatch_async(dispatch_get_main_queue(), ^{
      YWLongShotController *s = ws;
      SCContentFilter *f = (s && !s.closed && !err && content) ? ywFilterForScreen(content, s.screen) : nil;
      if (!f) { if (s && !s.closed) { [s onCancel:nil]; } return; }
      s.filter = f;
      s.timer = [NSTimer scheduledTimerWithTimeInterval:0.12 target:s selector:@selector(onTick:) userInfo:nil repeats:YES];
    });
  }];
}
static CGImageRef ywExportStitchCG(const yw_stitch_t *st, uint32 maxTailRows) {
  yw_stitch_info_st info; yw_stitch_get_info(st, &info);
  if (0u == info.u32Width || 0u == info.u32TotalHeight) { return NULL; }
  uint32 rows = maxTailRows ? MIN(info.u32TotalHeight, maxTailRows) : info.u32TotalHeight;
  size_t stride = (size_t)info.u32Width * 4u;
  uint8 *buf = (uint8 *)dm_malloc_tag(stride * rows, YW_MEM_TAG_CAP);
  if (!buf) { return NULL; }
  yw__mac_ex_st ex = {buf, stride, rows};
  int rc = maxTailRows ? yw_stitch_export_tail(st, rows, yw__mac_row_cb, &ex)
                       : yw_stitch_export_rows(st, yw__mac_row_cb, &ex);
  CGImageRef cg = NULL;
  if (DM_SUCCESS == rc) {
    CGContextRef ctx = ywCapCreateRGBACtx(buf, info.u32Width, rows, stride);
    if (ctx) { cg = CGBitmapContextCreateImage(ctx); CGContextRelease(ctx); }
  }
  dm_free_tag(buf);
  return cg;
}
- (void)refreshPreview {
  yw_stitch_info_st info; yw_stitch_get_info(self.stitcher, &info);
  CGImageRef cg = ywExportStitchCG(self.stitcher, (uint32)MAX(240u, info.u32Width * 2u));
  if (cg) { self.preview.tailImage = cg; CGImageRelease(cg); }
}
- (void)onTick:(NSTimer *)t {
  (void)t;
  if (self.busy || self.closed || !self.filter) { return; }
  self.busy = YES; __weak typeof(self) ws = self;
  if (@available(macOS 14.0, *)) {
    [SCScreenshotManager captureImageWithFilter:self.filter configuration:self.streamCfg
        completionHandler:^(CGImageRef img, NSError *err) {
      if (img) { CGImageRetain(img); }
      dispatch_async(dispatch_get_main_queue(), ^{
        YWLongShotController *s = ws;
        if (s && !s.closed && !err && img) { [s ingestCGImage:img]; }
        if (img) { CGImageRelease(img); }
        if (s) { s.busy = NO; }
      });
    }];
  } else { self.busy = NO; }
}
- (void)ingestCGImage:(CGImageRef)img {
  uint32 w = (uint32)CGImageGetWidth(img), h = (uint32)CGImageGetHeight(img);
  size_t stride = (size_t)w * 4u;
  uint8 *rgba = (uint8 *)dm_malloc_tag(stride * h, YW_MEM_TAG_CAP);
  if (!rgba) { return; }
  CGContextRef ctx = ywCapCreateRGBACtx(rgba, w, h, stride);
  if (ctx) { CGContextSetInterpolationQuality(ctx, kCGInterpolationNone); CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), img); CGContextRelease(ctx); }
  yw_stitch_frame_st fr = {rgba, w, h, (uint32)stride}; uint32 delta = 0u;
  yw_stitch_step_et step = yw_stitch_add_frame(self.stitcher, &fr, &delta);
  dm_free_tag(rgba);
  yw_stitch_info_st info; yw_stitch_get_info(self.stitcher, &info);
  BOOL lost = (step == YW_STITCH_LOST);
  if (step == YW_STITCH_FIRST) { [self refreshPreview]; }
  else if (step == YW_STITCH_ADDED) {
    self.statusLabel.stringValue = [NSString stringWithFormat:@"已接 %u / %u px%@", info.u32TotalHeight,
                                                              info.u32MaxAllowedHeight, info.bNarrowed ? @"（中间滚栏）" : @""];
    [self refreshPreview]; self.idleTicks = 0; self.wrongWayTicks = 0;
  } else if (step == YW_STITCH_SAME) { self.idleTicks++; }
  else if (step == YW_STITCH_ABOVE) { self.statusLabel.stringValue = @"已滚回断点上方，继续向下滚即可续接"; self.wrongWayTicks++; }
  else if (lost && self.driveMode != YWDriveSeek) { self.statusLabel.stringValue = @"滚得太快没对上，可往回滚或点“回到断点”"; }
  else if (step == YW_STITCH_FULL) {
    self.statusLabel.stringValue = [NSString stringWithFormat:@"已达限高 %u px，请点“完成”", info.u32MaxAllowedHeight];
    [self setDrive:YWDriveManual];
  }
  self.backBtn.hidden = !(lost && self.driveMode == YWDriveManual);
  [self driveStep:step];
}
- (BOOL)ensureAXScroll {
  if (AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)@{(__bridge NSString *)kAXTrustedCheckOptionPrompt : @YES})) { return YES; }
  self.statusLabel.stringValue = @"请先在系统设置“辅助功能”中授权一苇后再点"; return NO;
}
- (void)setDrive:(YWScrollDriveMode)m {
  self.driveMode = m; self.idleTicks = self.wrongWayTicks = self.seekTicks = 0;
  self.autoBtn.title = (m == YWDriveAuto) ? @"停止滚动" : @"自动滚动";
  if (m != YWDriveManual) { self.backBtn.hidden = YES; }
}
- (CGPoint)centerGlobal {
  CGFloat primH = NSScreen.screens.firstObject.frame.size.height;
  return CGPointMake(self.screen.frame.origin.x + NSMidX(self.rect), primH - (self.screen.frame.origin.y + NSMidY(self.rect)));
}
- (void)postScroll:(CGFloat)pts forward:(BOOL)fwd {
  CGEventRef e = CGEventCreateScrollWheelEvent(NULL, kCGScrollEventUnitPixel, 1, (int32_t)llround(pts) * (fwd ? self.scrollDir : -self.scrollDir));
  if (e) { CGEventSetLocation(e, [self centerGlobal]); CGEventPost(kCGHIDEventTap, e); CFRelease(e); }
}
- (void)driveStep:(yw_stitch_step_et)step {
  if (self.driveMode == YWDriveManual) { return; }
  NSRect glob = NSOffsetRect(self.rect, self.screen.frame.origin.x, self.screen.frame.origin.y);
  if (!NSPointInRect([NSEvent mouseLocation], glob)) { self.statusLabel.stringValue = @"鼠标移出选区，已停止自动滚动"; [self setDrive:YWDriveManual]; return; }
  if (self.driveMode == YWDriveAuto) {
    if (step == YW_STITCH_LOST) { [self setDrive:YWDriveManual]; self.statusLabel.stringValue = @"没对上，已停滚，可点“回到断点”"; self.backBtn.hidden = NO; return; }
    if (self.wrongWayTicks >= 3) { self.scrollDir = -self.scrollDir; self.wrongWayTicks = 0; }
    if (self.idleTicks >= 8) { [self setDrive:YWDriveManual]; self.statusLabel.stringValue = @"已滚到底，请点“完成”"; return; }
    [self postScroll:MAX(40.0, self.rect.size.height * 0.18) forward:YES];
  } else if (step == YW_STITCH_LOST) {
    if (++self.seekTicks > 80) { [self setDrive:YWDriveManual]; self.statusLabel.stringValue = @"未找到断点，请手动往回滚"; self.backBtn.hidden = NO; return; }
    [self postScroll:MAX(40.0, self.rect.size.height * 0.22) forward:NO];
  } else { [self setDrive:YWDriveManual]; self.statusLabel.stringValue = @"已回到断点，继续向下滚或点“自动滚动”"; }
}
- (void)onAuto:(id)s {
  (void)s;
  if (self.driveMode == YWDriveAuto) { [self setDrive:YWDriveManual]; self.statusLabel.stringValue = @"已停止自动滚动"; return; }
  if (![self ensureAXScroll]) { return; }
  CGWarpMouseCursorPosition([self centerGlobal]); [self setDrive:YWDriveAuto]; self.statusLabel.stringValue = @"正在自动向下滚动…";
}
- (void)onBack:(id)s {
  (void)s; if (![self ensureAXScroll]) { return; }
  CGWarpMouseCursorPosition([self centerGlobal]); [self setDrive:YWDriveSeek]; self.statusLabel.stringValue = @"正在往回寻找断点…";
}
- (void)onCancel:(id)s {
  (void)s;
  if (self.closed) { return; }
  [self stopEscMonitors];
  [self.timer invalidate]; self.timer = nil;
  void (^cb)(void) = self.onEndBlock; self.onEndBlock = nil;
  if (cb) { cb(); }
  if (!self.closed) { [self close]; }
}
- (void)onSave:(id)s { (void)s; [self finishSave:YES]; }
- (void)onDone:(id)s { (void)s; [self finishSave:NO]; }
- (void)finishSave:(BOOL)saveFile {
  if (self.closed) { return; }
  [self stopEscMonitors];
  [self.timer invalidate]; self.timer = nil;
  CGImageRef cg = ywExportStitchCG(self.stitcher, 0u);
  if (cg) {
    CGFloat sc = self.screen.backingScaleFactor;
    NSString *p = ywCapDeliverImage(cg, NSMakeSize((CGFloat)CGImageGetWidth(cg) / sc, (CGFloat)CGImageGetHeight(cg) / sc), saveFile, self.saveDir);
    [self.host notifyEvent:(saveFile ? YW_CAP_EV_SAVED : YW_CAP_EV_COPIED) sessionEnd:NO err:0 path:p];
    CGImageRelease(cg);
  }
  void (^cb)(void) = self.onEndBlock; self.onEndBlock = nil;
  if (cb) { cb(); }
  if (!self.closed) { [self close]; }
}
- (void)close {
  self.closed = YES;
  [self stopEscMonitors];
  [self.timer invalidate]; self.timer = nil;
  self.onEndBlock = nil;
  [self.frameWin orderOut:nil]; [self.panel orderOut:nil]; self.frameWin = nil; self.panel = nil;
}
@end

/* ============================ 平台宿主 YWMacCapHost + C 桥接 ============================ */
@implementation YWMacCapHost
- (instancetype)initWithCore:(yw_cap_core_t *)core saveDir:(NSString *)dir {
  if ((self = [super init])) { self.core = core; self.saveDir = dir.length ? dir : @"~/Desktop"; self.pins = [NSMutableArray array]; }
  return self;
}
- (void)notifyEvent:(yw_cap_ev_kind_et)kind sessionEnd:(BOOL)end err:(int32)err path:(NSString *)p {
  yw_cap_ui_ev_st ev; memset(&ev, 0, sizeof(ev));
  ev.u8Kind = (uint8)kind; ev.u8SessionEnd = end ? 1u : 0u; ev.i32Err = err;
  if (p.length) { (void)snprintf(ev.acPath, sizeof(ev.acPath), "%s", p.UTF8String); }
  (void)yw_cap_core_push_ui_ev(self.core, &ev);
}
- (BOOL)pinImage:(CGImageRef)img screenRect:(NSRect)r {
  uint16 cnt = 0u;
  if (DM_SUCCESS != yw_cap_core_try_acquire_pin(self.core, &cnt)) { return NO; }
  __weak typeof(self) ws = self;
  YWPinPanel *pin = [[YWPinPanel alloc] initWithImage:img screenRect:r saveDir:self.saveDir onClose:^(YWPinPanel *p) {
    YWMacCapHost *s = ws;
    if (!s) { return; }
    [s.pins removeObject:p]; uint16 rem = 0u; (void)yw_cap_core_release_pin(s.core, &rem);
    if (0 == s.pins.count && !s.activeSession && [NSApp isActive]) {
      [NSApp deactivate];
    }
  }];
  [self.pins addObject:pin]; [pin orderFrontRegardless]; return YES;
}
- (void)focusLatestPin {
  YWPinPanel *pin = self.pins.lastObject;
  if (!pin) { return; }
  [NSApp activateIgnoringOtherApps:YES];
  [pin makeKeyAndOrderFront:nil];
  if (pin.contentView) { [pin makeFirstResponder:pin.contentView]; }
}
- (void)onSessionEnded { self.activeSession = nil; [self notifyEvent:(yw_cap_ev_kind_et)0 sessionEnd:YES err:0 path:nil]; }
- (void)handleNoPerm {
  [self notifyEvent:YW_CAP_EV_PERM_MISSING sessionEnd:YES err:YW_ERR_CAPTURE_NO_PERM path:nil];
  NSURL *u = [NSURL URLWithString:@"x-apple.systempreferences:com.apple.preference.security?Privacy_ScreenCapture"];
  if (u) { [[NSWorkspace sharedWorkspace] openURL:u]; }
  NSAlert *a = [[NSAlert alloc] init];
  a.messageText = @"需要“录屏与系统录音”权限";
  a.informativeText = @"请在打开的系统设置中允许“一苇”录制屏幕，开启后即可使用截图与长截屏。";
  [a addButtonWithTitle:@"好"]; [a runModal];
}
- (void)startCapture:(yw_cap_mode_et)mode {
  if (self.activeSession) { return; }
  if (!CGPreflightScreenCaptureAccess()) {
    /* 先触发系统 TCC 注册/原生权限引导，确保“一苇”出现在系统设置录屏列表中 */
    (void)CGRequestScreenCaptureAccess();
    [self handleNoPerm];
    return;
  }
  if (@available(macOS 14.0, *)) {
    __weak typeof(self) ws = self;
    [SCShareableContent getShareableContentExcludingDesktopWindows:NO onScreenWindowsOnly:YES
        completionHandler:^(SCShareableContent *content, NSError *err) {
      if (err || !content) { dispatch_async(dispatch_get_main_queue(), ^{ [ws handleNoPerm]; }); return; }
      NSArray<NSScreen *> *screens = NSScreen.screens;
      dispatch_group_t grp = dispatch_group_create();
      NSMutableArray *imgs = [NSMutableArray arrayWithCapacity:screens.count];
      for (NSUInteger i = 0; i < screens.count; i++) { [imgs addObject:[NSNull null]]; }
      for (NSUInteger i = 0; i < screens.count; i++) {
        NSScreen *scr = screens[i];
        SCContentFilter *f = ywFilterForScreen(content, scr);
        if (!f) { continue; }
        SCStreamConfiguration *cfg = [[SCStreamConfiguration alloc] init];
        cfg.width = (size_t)llround(scr.frame.size.width * scr.backingScaleFactor);
        cfg.height = (size_t)llround(scr.frame.size.height * scr.backingScaleFactor); cfg.showsCursor = NO;
        dispatch_group_enter(grp);
        [SCScreenshotManager captureImageWithFilter:f configuration:cfg completionHandler:^(CGImageRef img, NSError *ce) {
          if (!ce && img) { @synchronized(imgs) { imgs[i] = (__bridge id)img; } }
          dispatch_group_leave(grp);
        }];
      }
      dispatch_group_notify(grp, dispatch_get_main_queue(), ^{
        YWMacCapHost *s = ws; if (!s) { return; }
        NSMutableArray *okS = [NSMutableArray array], *okI = [NSMutableArray array];
        for (NSUInteger i = 0; i < screens.count; i++) {
          if (![imgs[i] isKindOfClass:[NSNull class]]) { [okS addObject:screens[i]]; [okI addObject:imgs[i]]; }
        }
        if (0 == okS.count) { [s handleNoPerm]; return; }
        s.activeSession = [[YWShotSession alloc] initWithScreens:okS images:okI mode:mode saveDir:s.saveDir host:s];
      });
    }];
  } else { [self handleNoPerm]; }
}
- (void)handleCommand:(const yw_cap_cmd_st *)cmd {
  if (cmd->eKind == YW_CAP_CMD_TRIGGER) {
    if (cmd->acStr[0]) { self.saveDir = [NSString stringWithUTF8String:cmd->acStr]; }
    [self startCapture:(yw_cap_mode_et)cmd->u8Mode];
  } else if (cmd->eKind == YW_CAP_CMD_ABORT) { [self.activeSession endSession]; }
  else if (cmd->eKind == YW_CAP_CMD_SET_OPT && cmd->u8OptKey == YW_P2_OPT_CAP_DIR && cmd->acStr[0]) {
    self.saveDir = [NSString stringWithUTF8String:cmd->acStr];
  } else if (cmd->eKind == YW_CAP_CMD_SHUTDOWN) {
    [self.activeSession endSession];
    for (YWPinPanel *p in [self.pins copy]) { [p orderOut:nil]; }
    [self.pins removeAllObjects];
    [NSApp stop:nil];
    [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint modifierFlags:0
                                       timestamp:0 windowNumber:0 context:nil subtype:0 data1:0 data2:0] atStart:YES];
  }
}
@end
static int yw__mac_post_cmd(dm_in const yw_cap_cmd_st *pCmd, dm_io void *pU) {
  if (!pCmd || !pU) { return DM_INVALID; }
  yw_cap_cmd_st copy = *pCmd; YWMacCapHost *h = (__bridge YWMacCapHost *)pU;
  dispatch_async(dispatch_get_main_queue(), ^{ [h handleCommand:&copy]; });
  return DM_SUCCESS;
}
static int yw__mac_run_ui(dm_io void *pU) {
  (void)pU;
  @autoreleasepool {
    NSApplication *app = [NSApplication sharedApplication];
    [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
    [app finishLaunching]; [app run];
  }
  return DM_SUCCESS;
}
int yw_cap_plat_create(dm_io yw_cap_core_t *pCore, dm_in const char *pDir, dm_out yw_cap_plat_ops_st *pOps) {
  if (!pCore || !pOps) { return DM_INVALID; }
  YWMacCapHost *h = [[YWMacCapHost alloc] initWithCore:pCore saveDir:(pDir && pDir[0]) ? [NSString stringWithUTF8String:pDir] : @"~/Desktop"];
  pOps->pfPostCmd = yw__mac_post_cmd; pOps->pfRunUiLoop = yw__mac_run_ui; pOps->pvUser = (__bridge_retained void *)h;
  return DM_SUCCESS;
}
void yw_cap_plat_destroy(dm_io void *pPlat) {
  if (pPlat) { YWMacCapHost *h = (__bridge_transfer YWMacCapHost *)pPlat; (void)h; }
}
