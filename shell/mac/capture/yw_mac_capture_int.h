/**
 ******************************************************************************
 * @file    yw_mac_capture_int.h
 * @brief   macOS 原生截图进程内部 ObjC 接口（浮层、贴图、长截屏、离线 Vision OCR 共用）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_MAC_CAPTURE_INT_H
#define YW_MAC_CAPTURE_INT_H
#import <Cocoa/Cocoa.h>
#import <CoreGraphics/CoreGraphics.h>
#include "capture/yw_cap_core.h"
@class YWMacCapHost, YWShotSession;
typedef NS_ENUM(NSInteger, YWMarkTool) {
  YWMarkToolNone = 0, YWMarkToolRect, YWMarkToolEllipse, YWMarkToolArrow,
  YWMarkToolPen, YWMarkToolMosaic, YWMarkToolText
};
@interface YWOCRGlyph : NSObject
@property(nonatomic, copy) NSString *ch;
@property(nonatomic, assign) CGRect normBox;
@property(nonatomic, assign) NSRect viewRect;
@property(nonatomic, assign) NSInteger seg, row;
@end
@interface YWPickTarget : NSObject
@property(nonatomic, assign) NSRect rect;
@property(nonatomic, assign) pid_t pid;
@property(nonatomic, assign) BOOL isSystem;
@end
@interface YWMarkItem : NSObject
@property(nonatomic, assign) YWMarkTool tool;
@property(nonatomic, strong) NSMutableArray<NSValue *> *points;
@property(nonatomic, strong) NSColor *color;
@property(nonatomic, assign) CGFloat width;
@property(nonatomic, copy) NSString *text;
@end
@interface YWPinPanel : NSPanel
- (instancetype)initWithImage:(CGImageRef)img screenRect:(NSRect)r saveDir:(NSString *)dir
                      onClose:(void (^)(YWPinPanel *))onClose;
@end
@interface YWLongShotController : NSObject
@property(nonatomic, strong) NSRunningApplication *previousApp;
- (instancetype)initWithScreen:(NSScreen *)scr localRect:(NSRect)r saveDir:(NSString *)dir
                          host:(YWMacCapHost *)host onEnd:(void (^)(void))onEnd;
- (void)start;
- (void)close;
@end
@interface YWShotSession : NSObject
@property(nonatomic, weak) YWMacCapHost *host;
@property(nonatomic, copy) NSString *saveDir;
@property(nonatomic, assign) yw_cap_mode_et initialMode;
@property(nonatomic, strong) NSRunningApplication *previousApp;
- (instancetype)initWithScreens:(NSArray<NSScreen *> *)screens images:(NSArray *)imgs
                           mode:(yw_cap_mode_et)mode saveDir:(NSString *)dir host:(YWMacCapHost *)host;
- (void)startLongOnScreen:(NSScreen *)scr localRect:(NSRect)r;
- (void)claimView:(NSView *)v;
- (void)releaseViews;
- (void)escapePressed;
- (void)endSession;
@end
@interface YWMacCapHost : NSObject
@property(nonatomic, assign) yw_cap_core_t *core;
@property(nonatomic, copy) NSString *saveDir;
@property(nonatomic, strong) YWShotSession *activeSession;
@property(nonatomic, strong) NSMutableArray<YWPinPanel *> *pins;
- (void)notifyEvent:(yw_cap_ev_kind_et)kind sessionEnd:(BOOL)end err:(int32)err path:(NSString *)p;
- (BOOL)pinImage:(CGImageRef)img screenRect:(NSRect)r;
- (void)focusLatestPin;
- (void)onSessionEnded;
@end
NSColor *ywCapGoldColor(void);
NSColor *ywCapPaperColor(void);
NSColor *ywCapInkColor(void);
CGContextRef ywCapCreateRGBACtx(void *buf, size_t w, size_t h, size_t stride);
NSPanel *ywCapMakePanel(NSRect f, NSWindowLevel lvl, BOOL shadow, BOOL ignoreMouse);
NSString *ywCapDeliverImage(CGImageRef cgImg, NSSize ptSz, BOOL saveFile, NSString *dir);
NSArray<YWOCRGlyph *> *ywCapRunVisionOCR(CGImageRef cgImg);
NSString *ywCapJoinOCRGlyphs(NSArray<YWOCRGlyph *> *glyphs, NSRange range);
#endif /* YW_MAC_CAPTURE_INT_H */
