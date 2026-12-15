/**
 ******************************************************************************
 * @file    yw_mac_float_orb.m
 * @brief   独立桌面悬浮语音控台球实现（40/46pt 麦克风主球 + 52pt 132° 纯线性矢量 4 技能环，0
 * 焦点抢占）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#import "yw_mac_float_orb.h"
#import "yw_mac_theme.h"
#import "yw_mac_voice_menu.h"
#include "yw_shell_orb_fsm.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>

static NSString *const kYWFloatOrbXKey = @"voice_float_x";
static NSString *const kYWFloatOrbYKey = @"voice_float_y";
static BOOL g_ywPersistOrbAnchor = YES;
static const off_t kYWOrbTraceMaxBytes = 256 * 1024;

static void yw_orb_trace(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void yw_orb_trace(const char *fmt, ...)
{
  if (fmt == NULL || !g_ywPersistOrbAnchor)
  {
    return;
  }
  static NSLock *s_logLock = nil;
  static NSString *s_logDir = nil;
  static NSString *s_logPath = nil;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    s_logLock = [[NSLock alloc] init];
    NSString *home = NSHomeDirectory();
    s_logDir = [home stringByAppendingPathComponent:@"Library/Application Support/Yiwei/logs"];
    s_logPath = [s_logDir stringByAppendingPathComponent:@"voice_trace.log"];
  });

  char body[512];
  va_list ap;
  va_start(ap, fmt);
  (void)vsnprintf(body, sizeof(body), fmt, ap);
  va_end(ap);

  struct timeval tv;
  gettimeofday(&tv, NULL);
  struct tm tmNow;
  localtime_r(&tv.tv_sec, &tmNow);

  [s_logLock lock];
  [[NSFileManager defaultManager] createDirectoryAtPath:s_logDir
                            withIntermediateDirectories:YES
                                             attributes:nil
                                                  error:nil];
  const char *cpath = s_logPath.fileSystemRepresentation;
  struct stat st;
  const char *mode = "a";
  if (stat(cpath, &st) == 0 && st.st_size >= kYWOrbTraceMaxBytes)
  {
    mode = "w";
  }
  FILE *fp = fopen(cpath, mode);
  if (fp != NULL)
  {
    fprintf(fp, "%02d:%02d:%02d.%03d [orb] %s\n", tmNow.tm_hour, tmNow.tm_min, tmNow.tm_sec,
            (int)(tv.tv_usec / 1000), body);
    fclose(fp);
  }
  [s_logLock unlock];
}

_Static_assert((int)YWOrbTimerModeNone == (int)YW_SHELL_ORB_TMR_NONE, "timer mode mismatch");
_Static_assert((int)YWOrbTimerModeLongPress == (int)YW_SHELL_ORB_TMR_LONG_PRESS,
               "timer mode mismatch");
_Static_assert((int)YWOrbTimerModeDeleteHold == (int)YW_SHELL_ORB_TMR_DEL_HOLD,
               "timer mode mismatch");
_Static_assert((int)YWOrbTimerModeDeleteRepeat == (int)YW_SHELL_ORB_TMR_DEL_REPEAT,
               "timer mode mismatch");
_Static_assert((int)YWOrbTimerModeAutoCollapse == (int)YW_SHELL_ORB_TMR_AUTO_COLLAPSE,
               "timer mode mismatch");

static const CGFloat kYWOrbCollapsedDia = (CGFloat)YW_SHELL_ORB_COLLAPSED_DIA;
static const CGFloat kYWOrbExpandedDia = (CGFloat)YW_SHELL_ORB_EXPANDED_DIA;
static const CGFloat kYWSkillDia = (CGFloat)YW_SHELL_ORB_SKILL_DIA;
static const CGFloat kYWSkillRadius = (CGFloat)YW_SHELL_ORB_SKILL_RADIUS;
static const CGFloat kYWSkillSpanDeg = (CGFloat)YW_SHELL_ORB_SKILL_SPAN_DEG;
static const NSInteger kYWSkillCount = (NSInteger)YW_SHELL_ORB_SKILL_COUNT;
static const CGFloat kYWOrbCollapsedCanvas = (CGFloat)YW_SHELL_ORB_COLLAPSED_CANVAS;
static const CGFloat kYWOrbExpandedCanvas = (CGFloat)YW_SHELL_ORB_EXPANDED_CANVAS;
static const NSTimeInterval kYWOrbAutoCollapseSec =
    (NSTimeInterval)YW_SHELL_ORB_AUTO_COLLAPSE_MS / 1000.0;

/* ==================== 统一 1.6pt 细线矢量图标绘制（24x24 视图框，isFlipped=YES 1:1 映射原型 SVG）
 * ==================== */

static NSPoint yw_svg_pt(CGFloat ox, CGFloat oy, CGFloat scale, CGFloat sx, CGFloat sy)
{
  return NSMakePoint(ox + sx * scale, oy + sy * scale);
}

static void yw_draw_linear_mic(CGFloat cx, CGFloat cy, CGFloat boxSize, NSColor *color)
{
  CGFloat s = boxSize / 24.0;
  CGFloat ox = cx - boxSize / 2.0;
  CGFloat oy = cy - boxSize / 2.0;
  [color setStroke];

  /* <rect x="9" y="3" width="6" height="11" rx="3" /> */
  NSBezierPath *cap = [NSBezierPath
      bezierPathWithRoundedRect:NSMakeRect(ox + 9.0 * s, oy + 3.0 * s, 6.0 * s, 11.0 * s)
                        xRadius:3.0 * s
                        yRadius:3.0 * s];
  cap.lineWidth = 1.65;
  cap.lineCapStyle = NSLineCapStyleRound;
  cap.lineJoinStyle = NSLineJoinStyleRound;
  [cap stroke];

  /* <path d="M5 10a7 7 0 0 0 14 0" /> (flipped Y: 下半圆弧 0 -> 180 deg) */
  NSBezierPath *arc = [NSBezierPath bezierPath];
  arc.lineWidth = 1.65;
  arc.lineCapStyle = NSLineCapStyleRound;
  [arc appendBezierPathWithArcWithCenter:yw_svg_pt(ox, oy, s, 12.0, 10.0)
                                  radius:7.0 * s
                              startAngle:0.0
                                endAngle:180.0
                               clockwise:NO];
  [arc stroke];

  /* <line x1="12" y1="17" x2="12" y2="21" /> */
  NSBezierPath *stem = [NSBezierPath bezierPath];
  stem.lineWidth = 1.65;
  stem.lineCapStyle = NSLineCapStyleRound;
  [stem moveToPoint:yw_svg_pt(ox, oy, s, 12.0, 17.0)];
  [stem lineToPoint:yw_svg_pt(ox, oy, s, 12.0, 21.0)];
  [stem stroke];
}

static void yw_draw_linear_delete(CGFloat cx, CGFloat cy, CGFloat boxSize, NSColor *color)
{
  CGFloat s = boxSize / 24.0;
  CGFloat ox = cx - boxSize / 2.0;
  CGFloat oy = cy - boxSize / 2.0;
  [color setStroke];

  /* <path d="M21 4H8l-7 8 7 8h13a2 2 0 0 0 2-2V6a2 2 0 0 0-2-2z" /> */
  NSBezierPath *body = [NSBezierPath bezierPath];
  body.lineWidth = 1.6;
  body.lineCapStyle = NSLineCapStyleRound;
  body.lineJoinStyle = NSLineJoinStyleRound;
  [body moveToPoint:yw_svg_pt(ox, oy, s, 20.5, 4.5)];
  [body lineToPoint:yw_svg_pt(ox, oy, s, 8.2, 4.5)];
  [body lineToPoint:yw_svg_pt(ox, oy, s, 1.5, 12.0)];
  [body lineToPoint:yw_svg_pt(ox, oy, s, 8.2, 19.5)];
  [body lineToPoint:yw_svg_pt(ox, oy, s, 20.5, 19.5)];
  [body curveToPoint:yw_svg_pt(ox, oy, s, 22.5, 17.5)
       controlPoint1:yw_svg_pt(ox, oy, s, 21.8, 19.5)
       controlPoint2:yw_svg_pt(ox, oy, s, 22.5, 18.8)];
  [body lineToPoint:yw_svg_pt(ox, oy, s, 22.5, 6.5)];
  [body curveToPoint:yw_svg_pt(ox, oy, s, 20.5, 4.5)
       controlPoint1:yw_svg_pt(ox, oy, s, 22.5, 5.2)
       controlPoint2:yw_svg_pt(ox, oy, s, 21.8, 4.5)];
  [body closePath];
  [body stroke];

  /* X 交叉线 */
  NSBezierPath *xMark = [NSBezierPath bezierPath];
  xMark.lineWidth = 1.6;
  xMark.lineCapStyle = NSLineCapStyleRound;
  [xMark moveToPoint:yw_svg_pt(ox, oy, s, 17.8, 9.2)];
  [xMark lineToPoint:yw_svg_pt(ox, oy, s, 12.2, 14.8)];
  [xMark moveToPoint:yw_svg_pt(ox, oy, s, 12.2, 9.2)];
  [xMark lineToPoint:yw_svg_pt(ox, oy, s, 17.8, 14.8)];
  [xMark stroke];
}

static void yw_draw_linear_undo(CGFloat cx, CGFloat cy, CGFloat boxSize, NSColor *color)
{
  CGFloat s = boxSize / 24.0;
  CGFloat ox = cx - boxSize / 2.0;
  CGFloat oy = cy - boxSize / 2.0;
  [color setStroke];

  /* <polyline points="9 14 4 9 9 4" /> */
  NSBezierPath *head = [NSBezierPath bezierPath];
  head.lineWidth = 1.6;
  head.lineCapStyle = NSLineCapStyleRound;
  head.lineJoinStyle = NSLineJoinStyleRound;
  [head moveToPoint:yw_svg_pt(ox, oy, s, 9.0, 14.0)];
  [head lineToPoint:yw_svg_pt(ox, oy, s, 4.0, 9.0)];
  [head lineToPoint:yw_svg_pt(ox, oy, s, 9.0, 4.0)];
  [head stroke];

  /* <path d="M20 20v-7a4 4 0 0 0-4-4H4" /> */
  NSBezierPath *shaft = [NSBezierPath bezierPath];
  shaft.lineWidth = 1.6;
  shaft.lineCapStyle = NSLineCapStyleRound;
  shaft.lineJoinStyle = NSLineJoinStyleRound;
  [shaft moveToPoint:yw_svg_pt(ox, oy, s, 20.0, 20.0)];
  [shaft lineToPoint:yw_svg_pt(ox, oy, s, 20.0, 13.0)];
  [shaft curveToPoint:yw_svg_pt(ox, oy, s, 16.0, 9.0)
        controlPoint1:yw_svg_pt(ox, oy, s, 20.0, 10.6)
        controlPoint2:yw_svg_pt(ox, oy, s, 18.4, 9.0)];
  [shaft lineToPoint:yw_svg_pt(ox, oy, s, 4.0, 9.0)];
  [shaft stroke];
}

static void yw_draw_linear_toolbox_grid(CGFloat cx, CGFloat cy, CGFloat boxSize, NSColor *color)
{
  CGFloat s = boxSize / 16.0;
  CGFloat ox = cx - boxSize * 0.5;
  CGFloat oy = cy - boxSize * 0.5;
  [color setStroke];

  const CGFloat tiles[3][2] = {{2.2, 2.2}, {2.2, 9.2}, {9.2, 9.2}};
  for (NSUInteger i = 0u; i < 3u; i++)
  {
    NSBezierPath *p = [NSBezierPath
        bezierPathWithRoundedRect:NSMakeRect(ox + tiles[i][0] * s, oy + tiles[i][1] * s,
                                             4.6 * s, 4.6 * s)
                          xRadius:1.2 * s
                          yRadius:1.2 * s];
    p.lineWidth = 1.45;
    p.lineCapStyle = NSLineCapStyleRound;
    p.lineJoinStyle = NSLineJoinStyleRound;
    [p stroke];
  }

  /* 右上格绕中心 (11.8, 4.2) 顺时针微倾 +14°（isFlipped=YES 下正角度为顺时针） */
  [NSGraphicsContext saveGraphicsState];
  NSAffineTransform *xf = [NSAffineTransform transform];
  [xf translateXBy:(ox + 11.8 * s) yBy:(oy + 4.2 * s)];
  [xf rotateByDegrees:14.0];
  [xf concat];
  NSBezierPath *topRight = [NSBezierPath
      bezierPathWithRoundedRect:NSMakeRect(-2.2 * s, -2.2 * s, 4.4 * s, 4.4 * s)
                        xRadius:1.1 * s
                        yRadius:1.1 * s];
  topRight.lineWidth = 1.45;
  topRight.lineCapStyle = NSLineCapStyleRound;
  topRight.lineJoinStyle = NSLineJoinStyleRound;
  [topRight stroke];
  [NSGraphicsContext restoreGraphicsState];
}

static void yw_draw_linear_enter(CGFloat cx, CGFloat cy, CGFloat boxSize, NSColor *color)
{
  CGFloat s = boxSize / 24.0;
  CGFloat ox = cx - boxSize / 2.0;
  CGFloat oy = cy - boxSize / 2.0;
  [color setStroke];

  /* <polyline points="9 10 4 15 9 20" /> */
  NSBezierPath *head = [NSBezierPath bezierPath];
  head.lineWidth = 1.6;
  head.lineCapStyle = NSLineCapStyleRound;
  head.lineJoinStyle = NSLineJoinStyleRound;
  [head moveToPoint:yw_svg_pt(ox, oy, s, 9.0, 10.0)];
  [head lineToPoint:yw_svg_pt(ox, oy, s, 4.0, 15.0)];
  [head lineToPoint:yw_svg_pt(ox, oy, s, 9.0, 20.0)];
  [head stroke];

  /* <path d="M20 4v7a4 4 0 0 1-4 4H4" /> */
  NSBezierPath *shaft = [NSBezierPath bezierPath];
  shaft.lineWidth = 1.6;
  shaft.lineCapStyle = NSLineCapStyleRound;
  shaft.lineJoinStyle = NSLineJoinStyleRound;
  [shaft moveToPoint:yw_svg_pt(ox, oy, s, 20.0, 4.0)];
  [shaft lineToPoint:yw_svg_pt(ox, oy, s, 20.0, 11.0)];
  [shaft curveToPoint:yw_svg_pt(ox, oy, s, 16.0, 15.0)
        controlPoint1:yw_svg_pt(ox, oy, s, 20.0, 13.4)
        controlPoint2:yw_svg_pt(ox, oy, s, 18.4, 15.0)];
  [shaft lineToPoint:yw_svg_pt(ox, oy, s, 4.0, 15.0)];
  [shaft stroke];
}

/* ==================== YWMacFloatOrbView ==================== */

@implementation YWMacFloatOrbView
{
  yw_shell_orb_fsm_st _fsm;
  YWMacFloatSkill _hoveredTarget;
  YWMacFloatSkill _pressedTarget;
  YWMacFloatSkill _rightHoldTarget;
  BOOL _didDrag;
  BOOL _didLongPressCollapse;
  NSTimeInterval _mouseDownUptime;
  NSTimeInterval _rightDownUptime;
  NSPoint _dragStartScreen;
  CGFloat _dragAppliedDx;
  CGFloat _dragAppliedDy;
  /* 全悬浮球唯一单定时器槽位（严格复用同一 dispatch_source_t，折叠态 0 活跃定时器） */
  dispatch_source_t _orbTimer;
  uint64_t _timerGen;
  NSTrackingArea *_trackingArea;
}

- (instancetype)initWithFrame:(NSRect)frameRect
{
  self = [super initWithFrame:frameRect];
  if (self != nil)
  {
    yw_shell_orb_fsm_init(&_fsm);
    _hoveredTarget = YWMacFloatSkillNone;
    _pressedTarget = YWMacFloatSkillNone;
    _rightHoldTarget = YWMacFloatSkillNone;
    _fanBaseAngleRad = (CGFloat)yw_shell_orb_fan_angle_for_edges(0, 0);
    _voiceLang = YWMacVoiceLangAuto;
    _voiceMicDevice = @"";
    _autoCollapseIntervalSec = kYWOrbAutoCollapseSec;
    _asrModel = @"";
  }
  return self;
}

- (void)setRingOpen:(BOOL)ringOpen
{
  _ringOpen = ringOpen;
  _fsm.bRingOpen = ringOpen ? 1 : 0;
  if (!ringOpen)
  {
    (void)yw_shell_orb_fsm_collapse(&_fsm);
  }
}

- (void)setRecording:(BOOL)recording
{
  _recording = recording;
  _fsm.bRecording = recording ? 1 : 0;
}

- (void)setAutoCollapseIntervalSec:(NSTimeInterval)autoCollapseIntervalSec
{
  _autoCollapseIntervalSec = autoCollapseIntervalSec;
  uint32 u32Ms = (autoCollapseIntervalSec > 0.0)
                     ? (uint32)llround(MAX(0.001, autoCollapseIntervalSec) * 1000.0)
                     : 0u;
  yw_shell_orb_fsm_set_auto_collapse_ms(&_fsm, u32Ms);
}

- (void)dealloc
{
  [self stopDeleteRepeatTimers];
}

- (BOOL)isFlipped
{
  return YES;
}

- (BOOL)acceptsFirstMouse:(NSEvent *)event
{
  (void)event;
  return YES;
}

- (CGFloat)mainOrbDiameter
{
  return _ringOpen ? kYWOrbExpandedDia : kYWOrbCollapsedDia;
}

- (CGFloat)skillRingRadius
{
  return kYWSkillRadius;
}

- (CGFloat)skillButtonDiameter
{
  return kYWSkillDia;
}

- (NSInteger)skillCount
{
  return kYWSkillCount;
}

- (BOOL)isMenuShowing
{
  return (_fsm.bMenuShowing != 0);
}

- (YWOrbTimerMode)activeTimerMode
{
  return (YWOrbTimerMode)_fsm.eTimerMode;
}

- (BOOL)hasActiveTimer
{
  return (_orbTimer != nil);
}

- (void)updateTrackingAreas
{
  [super updateTrackingAreas];
  if (_trackingArea != nil)
  {
    [self removeTrackingArea:_trackingArea];
  }
  NSTrackingAreaOptions opts = (NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited |
                                NSTrackingActiveAlways | NSTrackingInVisibleRect);
  _trackingArea = [[NSTrackingArea alloc] initWithRect:self.bounds
                                               options:opts
                                                 owner:self
                                              userInfo:nil];
  [self addTrackingArea:_trackingArea];
}

- (NSPoint)mainOrbCenter
{
  return NSMakePoint(round(NSMidX(self.bounds)), round(NSMidY(self.bounds)));
}

- (NSPoint)centerForSkillIndex:(NSInteger)idx
{
  NSPoint c = [self mainOrbCenter];
  if (idx < 0 || idx >= kYWSkillCount)
  {
    return c;
  }
  CGFloat frac = ((CGFloat)idx / (CGFloat)(kYWSkillCount - 1)) - 0.5;
  CGFloat spanRad = kYWSkillSpanDeg * (CGFloat)M_PI / 180.0;
  CGFloat rad = _fanBaseAngleRad + frac * spanRad;
  return NSMakePoint(round(c.x + cos(rad) * kYWSkillRadius),
                     round(c.y + sin(rad) * kYWSkillRadius));
}

- (YWMacFloatSkill)targetAtLocalPoint:(NSPoint)pt
{
  NSPoint c = [self mainOrbCenter];
  CGFloat mainR = self.mainOrbDiameter / 2.0 + 2.0;
  if (hypot(pt.x - c.x, pt.y - c.y) <= mainR)
  {
    return YWMacFloatSkillMainOrb;
  }
  if (_ringOpen)
  {
    CGFloat skillR = kYWSkillDia / 2.0 + 2.0;
    for (NSInteger i = 0; i < kYWSkillCount; i++)
    {
      NSPoint sc = [self centerForSkillIndex:i];
      if (hypot(pt.x - sc.x, pt.y - sc.y) <= skillR)
      {
        return (YWMacFloatSkill)i;
      }
    }
  }
  return YWMacFloatSkillNone;
}

- (NSView *)hitTest:(NSPoint)point
{
  NSPoint local = [self convertPoint:point fromView:self.superview];
  if ([self targetAtLocalPoint:local] == YWMacFloatSkillNone)
  {
    return nil;
  }
  return self;
}

- (NSString *)tooltipForTarget:(YWMacFloatSkill)target
{
  switch (target)
  {
  case YWMacFloatSkillDelete:
    return @"退格删字（长按连删 · 右键删词）";
  case YWMacFloatSkillUndo:
    return @"撤销 (⌘Z)";
  case YWMacFloatSkillMic:
    return @"快捷小工具与语音设置";
  case YWMacFloatSkillEnter:
    return @"回车发送 / 换行";
  case YWMacFloatSkillMainOrb:
    return _recording ? @"点击停止说话 · 拖动可换位"
                      : (_ringOpen ? @"点击开始说话 · 长按或右键收起"
                                   : @"点击展开并开始说话 · 拖动可换位");
  default:
    return nil;
  }
}

- (void)drawRect:(NSRect)dirtyRect
{
  (void)dirtyRect;
  NSColor *gold = yw_mac_color_hex(YW_SHELL_COLOR_CHAMPAGNE_GOLD_HEX, 1.0);
  NSColor *inkIdle = [NSColor colorWithSRGBRed:0.094 green:0.102 blue:0.125 alpha:0.90];
  NSColor *inkExpanded = [NSColor colorWithSRGBRed:0.094 green:0.102 blue:0.125 alpha:0.96];
  NSColor *inkRec = [NSColor colorWithSRGBRed:0.169 green:0.133 blue:0.078 alpha:0.96];
  NSColor *skillBg = [NSColor colorWithSRGBRed:0.110 green:0.125 blue:0.165 alpha:0.96];
  NSColor *skillHoverBg = [NSColor colorWithSRGBRed:0.169 green:0.192 blue:0.251 alpha:0.98];

  /* 1. 展开态绘制 4 个 32x32 纯线性矢量图标技能键（⌫ / ↩ / 🎙⇄ / ↵） */
  if (_ringOpen)
  {
    for (NSInteger i = 0; i < kYWSkillCount; i++)
    {
      NSPoint sc = [self centerForSkillIndex:i];
      NSRect sRect =
          NSMakeRect(sc.x - kYWSkillDia / 2.0, sc.y - kYWSkillDia / 2.0, kYWSkillDia, kYWSkillDia);
      BOOL isHov = (_hoveredTarget == (YWMacFloatSkill)i);

      [(isHov ? skillHoverBg : skillBg) setFill];
      [[NSBezierPath bezierPathWithOvalInRect:sRect] fill];

      NSColor *bCol = isHov ? [gold colorWithAlphaComponent:0.88]
                            : [NSColor colorWithWhite:1.0 alpha:0.16];
      [bCol setStroke];
      NSBezierPath *bPath = [NSBezierPath bezierPathWithOvalInRect:NSInsetRect(sRect, 0.5, 0.5)];
      bPath.lineWidth = 1.0;
      [bPath stroke];

      NSColor *iconCol =
          isHov ? gold : [NSColor colorWithSRGBRed:0.933 green:0.945 blue:0.965 alpha:0.96];
      if (i == YWMacFloatSkillDelete)
      {
        yw_draw_linear_delete(sc.x, sc.y, 14.0, iconCol);
      }
      else if (i == YWMacFloatSkillUndo)
      {
        yw_draw_linear_undo(sc.x, sc.y, 14.0, iconCol);
      }
      else if (i == YWMacFloatSkillMic)
      {
        yw_draw_linear_toolbox_grid(sc.x, sc.y, 15.0, iconCol);
      }
      else
      {
        yw_draw_linear_enter(sc.x, sc.y, 14.0, iconCol);
      }
    }
  }

  /* 2. 绘制中心主悬浮控台球（待机 40x40、展开微扩 46x46，始终保持线性麦克风图标，绝不变形为胶囊）
   */
  NSPoint mc = [self mainOrbCenter];
  CGFloat dia = self.mainOrbDiameter;
  NSRect mRect = NSMakeRect(mc.x - dia / 2.0, mc.y - dia / 2.0, dia, dia);

  if (_recording)
  {
    [[gold colorWithAlphaComponent:0.22] setFill];
    [[NSBezierPath bezierPathWithOvalInRect:NSInsetRect(mRect, -4.5, -4.5)] fill];
  }
  else if (_ringOpen)
  {
    [[gold colorWithAlphaComponent:0.14] setFill];
    [[NSBezierPath bezierPathWithOvalInRect:NSInsetRect(mRect, -3.0, -3.0)] fill];
  }

  [(_recording ? inkRec : (_ringOpen ? inkExpanded : inkIdle)) setFill];
  [[NSBezierPath bezierPathWithOvalInRect:mRect] fill];

  NSColor *mBorder = _recording ? gold
                                : (_ringOpen ? [gold colorWithAlphaComponent:0.82]
                                             : [gold colorWithAlphaComponent:0.42]);
  [mBorder setStroke];
  NSBezierPath *mPath = [NSBezierPath bezierPathWithOvalInRect:NSInsetRect(mRect, 0.75, 0.75)];
  mPath.lineWidth = 1.5;
  [mPath stroke];

  CGFloat micBox = _ringOpen ? 19.0 : 17.0;
  yw_draw_linear_mic(mc.x, mc.y, micBox, gold);
}

/* ==================== 全悬浮球唯一单定时器槽位调度（复用 yw_shell_orb_fsm） ==================== */

- (void)cancelOrbTimerSource
{
  _timerGen++;
  if (_orbTimer != nil)
  {
    dispatch_source_cancel(_orbTimer);
    _orbTimer = nil;
  }
}

- (void)stopDeleteRepeatTimers
{
  [self cancelOrbTimerSource];
  _fsm.eTimerMode = YW_SHELL_ORB_TMR_NONE;
  _fsm.bTimerActive = 0;
  _fsm.u32TimerMs = 0u;
  _fsm.bRightDelHold = 0;
  _fsm.bRightDelRepeatFired = 0;
}

- (void)syncOrbTimer
{
  [self cancelOrbTimerSource];
  if (_fsm.bTimerActive == 0 || _fsm.eTimerMode == YW_SHELL_ORB_TMR_NONE || _fsm.u32TimerMs == 0u)
  {
    return;
  }
  yw_shell_orb_timer_mode_et mode = _fsm.eTimerMode;
  NSTimeInterval delaySec = (NSTimeInterval)_fsm.u32TimerMs / 1000.0;
  NSTimeInterval repeatSec =
      (mode == YW_SHELL_ORB_TMR_DEL_REPEAT)
          ? ((NSTimeInterval)YW_SHELL_ORB_DEL_REPEAT_MS / 1000.0)
          : 0.0;
  dispatch_source_t src =
      dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
  if (src == nil)
  {
    return;
  }
  uint64_t expectedGen = _timerGen;
  uint64_t delayNs = (uint64_t)llround(MAX(0.001, delaySec) * (double)NSEC_PER_SEC);
  uint64_t intervalNs = (repeatSec > 0.0)
                            ? (uint64_t)llround(MAX(0.005, repeatSec) * (double)NSEC_PER_SEC)
                            : DISPATCH_TIME_FOREVER;
  uint64_t leewayNs = (mode == YW_SHELL_ORB_TMR_AUTO_COLLAPSE)
                          ? (uint64_t)(250 * NSEC_PER_MSEC)
                          : (uint64_t)(10 * NSEC_PER_MSEC);
  dispatch_source_set_timer(src, dispatch_time(DISPATCH_TIME_NOW, (int64_t)delayNs), intervalNs,
                            leewayNs);
  __weak YWMacFloatOrbView *weakSelf = self;
  dispatch_source_set_event_handler(src, ^{
    YWMacFloatOrbView *s = weakSelf;
    if (s == nil || s->_timerGen != expectedGen || s->_fsm.eTimerMode != mode)
    {
      return;
    }
    [s onOrbTimerFired];
  });
  _orbTimer = src;
  dispatch_resume(src);
}

- (void)refreshAutoCollapseTimer
{
  _fsm.bRingOpen = _ringOpen ? 1 : 0;
  _fsm.bRecording = _recording ? 1 : 0;
  if (_pressedTarget != YWMacFloatSkillNone && _fsm.bRingOpen != 0 && _fsm.bRecording == 0 &&
      _fsm.bMenuShowing == 0)
  {
    return;
  }
  yw_shell_orb_fsm_touch_activity(&_fsm);
  [self syncOrbTimer];
}

- (void)onOrbTimerFired
{
  yw_shell_orb_timer_mode_et prevMode = _fsm.eTimerMode;
  if (prevMode == YW_SHELL_ORB_TMR_LONG_PRESS)
  {
    if (_pressedTarget != YWMacFloatSkillMainOrb || _didDrag || !_ringOpen)
    {
      yw_shell_orb_fsm_end_hold(&_fsm);
      [self syncOrbTimer];
      return;
    }
  }
  else if (prevMode == YW_SHELL_ORB_TMR_DEL_HOLD || prevMode == YW_SHELL_ORB_TMR_DEL_REPEAT)
  {
    if (_pressedTarget != YWMacFloatSkillDelete)
    {
      yw_shell_orb_fsm_end_hold(&_fsm);
      [self syncOrbTimer];
      return;
    }
  }
  else if (prevMode == YW_SHELL_ORB_TMR_AUTO_COLLAPSE)
  {
    if (!_ringOpen || _recording || _fsm.bMenuShowing != 0)
    {
      [self stopDeleteRepeatTimers];
      return;
    }
  }

  yw_shell_orb_act_et act = yw_shell_orb_fsm_on_timer(&_fsm);
  if (act == YW_SHELL_ORB_ACT_COLLAPSED)
  {
    [self stopDeleteRepeatTimers];
    if (prevMode == YW_SHELL_ORB_TMR_LONG_PRESS)
    {
      _didLongPressCollapse = YES;
      yw_orb_trace("onOrbTimerFired LongPress -> collapse");
      [[NSHapticFeedbackManager defaultPerformer]
          performFeedbackPattern:NSHapticFeedbackPatternGeneric
                 performanceTime:NSHapticFeedbackPerformanceTimeNow];
    }
    else
    {
      yw_orb_trace("onOrbTimerFired AutoCollapse idle=%.1fs -> collapse", _autoCollapseIntervalSec);
    }
    if (_onToggleRing != nil)
    {
      _onToggleRing(NO);
    }
    return;
  }
  if (act == YW_SHELL_ORB_ACT_DEL_CHAR)
  {
    if (_onDeleteChar != nil)
    {
      _onDeleteChar();
    }
    if (prevMode == YW_SHELL_ORB_TMR_DEL_HOLD)
    {
      [self syncOrbTimer];
    }
    return;
  }
  [self stopDeleteRepeatTimers];
}

/* ==================== 小工具分组菜单与右键菜单（复用 yw_mac_voice_menu） ==================== */

- (NSMenu *)buildToolboxMenu
{
  __weak YWMacFloatOrbView *weakSelf = self;
  YWMacToolboxMenuConfig *cfg = [[YWMacToolboxMenuConfig alloc] init];
  cfg.voiceLang = _voiceLang;
  cfg.voiceMicDevice = _voiceMicDevice;
  cfg.asrModel = _asrModel;
  cfg.modelDir = _modelDir;
  cfg.capHotkeyRaw = yw_mac_read_capture_hotkey_raw();
  cfg.onTriggerCapture = ^{
    YWMacFloatOrbView *s = weakSelf;
    if (s == nil)
    {
      return;
    }
    if (s->_ringOpen && s->_onToggleRing != nil)
    {
      s->_onToggleRing(NO);
    }
    if (s->_onTriggerCapture != nil)
    {
      s->_onTriggerCapture();
    }
  };
  cfg.onFetchAudioDevices = _onFetchAudioDevices;
  cfg.onSelectMicDevice = ^(NSString *dev) {
    YWMacFloatOrbView *s = weakSelf;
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
  cfg.onSelectLocalAsrModel = ^(NSString *modelToken) {
    YWMacFloatOrbView *s = weakSelf;
    if (s == nil)
    {
      return;
    }
    s->_asrModel = [modelToken copy] ?: @"";
    if (s->_onSelectLocalAsrModel != nil)
    {
      s->_onSelectLocalAsrModel(s->_asrModel);
    }
  };
  cfg.onSelectRemoteAsr = ^{
    YWMacFloatOrbView *s = weakSelf;
    if (s != nil && s->_onSelectRemoteAsr != nil)
    {
      s->_onSelectRemoteAsr();
    }
  };
  cfg.onOpenRemoteAsrConfig = ^{
    YWMacFloatOrbView *s = weakSelf;
    if (s != nil && s->_onOpenRemoteAsrConfig != nil)
    {
      s->_onOpenRemoteAsrConfig();
    }
  };
  cfg.onOpenSettings = ^{
    YWMacFloatOrbView *s = weakSelf;
    if (s != nil && s->_onOpenSettings != nil)
    {
      s->_onOpenSettings();
    }
  };
  cfg.onSelectVoiceLang = ^(YWMacVoiceLang lang) {
    YWMacFloatOrbView *s = weakSelf;
    if (s == nil)
    {
      return;
    }
    s->_voiceLang = lang;
    if (s->_onSelectVoiceLang != nil)
    {
      s->_onSelectVoiceLang(lang);
    }
  };
  return yw_mac_voice_menu_build_toolbox_menu(cfg);
}

- (NSMenu *)buildToolboxMenuForTesting
{
  return [self buildToolboxMenu];
}

- (void)showToolboxPopupAtPoint:(NSPoint)pt
{
  NSMenu *menu = [self buildToolboxMenu];
  [menu update];
  NSSize menuSize = menu.size;
  CGFloat menuW = (menuSize.width > 40.0) ? menuSize.width : 210.0;
  CGFloat menuH = (menuSize.height > 40.0) ? menuSize.height : 170.0;
  CGFloat gap = 8.0;
  NSPoint popLoc = NSMakePoint(pt.x - menuW / 2.0, pt.y - kYWSkillDia / 2.0 - gap - menuH);

  if (self.window != nil)
  {
    NSScreen *scr = self.window.screen ?: [NSScreen mainScreen];
    if (scr != nil)
    {
      NSRect vis = scr.visibleFrame;
      NSPoint skillTopLocal = NSMakePoint(pt.x, pt.y - kYWSkillDia / 2.0 - gap);
      NSPoint skillTopScr =
          [self.window convertPointToScreen:[self convertPoint:skillTopLocal toView:nil]];
      CGFloat availAbove = NSMaxY(vis) - skillTopScr.y;
      if (availAbove < menuH + gap)
      {
        /* 悬浮球贴近屏幕上沿时回落到主球正下方，同样绝不遮挡悬浮球与技能环 */
        NSPoint mc = [self mainOrbCenter];
        popLoc.y = mc.y + self.mainOrbDiameter / 2.0 + 10.0;
      }
      NSPoint leftScr =
          [self.window convertPointToScreen:[self convertPoint:popLoc toView:nil]];
      if (leftScr.x < NSMinX(vis) + 6.0)
      {
        popLoc.x += (NSMinX(vis) + 6.0 - leftScr.x);
      }
      else if (leftScr.x + menuW > NSMaxX(vis) - 6.0)
      {
        popLoc.x -= ((leftScr.x + menuW) - (NSMaxX(vis) - 6.0));
      }
    }
  }

  yw_shell_orb_fsm_set_menu(&_fsm, 1);
  [self syncOrbTimer];
  [menu popUpMenuPositioningItem:nil atLocation:popLoc inView:self];
  yw_shell_orb_fsm_set_menu(&_fsm, 0);
  [self syncOrbTimer];
}

- (void)showOrbContextMenuAtPoint:(NSPoint)pt
{
  __weak YWMacFloatOrbView *weakSelf = self;
  YWMacVoiceMenuConfig *cfg = [[YWMacVoiceMenuConfig alloc] init];
  cfg.title = @"悬浮语音控台";
  cfg.voiceLang = _voiceLang;
  cfg.voiceMicDevice = _voiceMicDevice;
  cfg.includeMicSubmenu = YES;
  cfg.onFetchAudioDevices = _onFetchAudioDevices;
  cfg.onSelectVoiceLang = ^(YWMacVoiceLang lang) {
    YWMacFloatOrbView *s = weakSelf;
    if (s == nil)
    {
      return;
    }
    s->_voiceLang = lang;
    if (s->_onSelectVoiceLang != nil)
    {
      s->_onSelectVoiceLang(lang);
    }
  };
  cfg.onSelectMicDevice = ^(NSString *dev) {
    YWMacFloatOrbView *s = weakSelf;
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
  if (_onDisableFloatingOrb != nil)
  {
    cfg.extraActionTitle = @"隐藏桌面悬浮钮";
    cfg.onExtraAction = ^{
      YWMacFloatOrbView *s = weakSelf;
      if (s != nil && s->_onDisableFloatingOrb != nil)
      {
        s->_onDisableFloatingOrb();
      }
    };
  }
  NSMenu *menu = yw_mac_voice_menu_build_context_menu(cfg);
  yw_shell_orb_fsm_set_menu(&_fsm, 1);
  [self syncOrbTimer];
  [menu popUpMenuPositioningItem:nil atLocation:pt inView:self];
  yw_shell_orb_fsm_set_menu(&_fsm, 0);
  [self syncOrbTimer];
}

/* ==================== 鼠标交互与事件分发 ==================== */

- (void)mouseMoved:(NSEvent *)event
{
  NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
  YWMacFloatSkill hit = [self targetAtLocalPoint:pt];
  if (hit != _hoveredTarget)
  {
    _hoveredTarget = hit;
    self.toolTip = [self tooltipForTarget:hit];
    self.needsDisplay = YES;
  }
}

- (void)mouseExited:(NSEvent *)event
{
  (void)event;
  if (_hoveredTarget != YWMacFloatSkillNone)
  {
    _hoveredTarget = YWMacFloatSkillNone;
    self.toolTip = nil;
    self.needsDisplay = YES;
  }
}

- (void)simulateMainOrbClick
{
  if (!_ringOpen && !_recording)
  {
    if (_onToggleRing != nil)
    {
      _onToggleRing(YES);
    }
  }
  if (_onToggleVoice != nil)
  {
    _onToggleVoice();
  }
}

- (void)simulateMainOrbLongPress
{
  if (_ringOpen && _onToggleRing != nil)
  {
    _onToggleRing(NO);
  }
}

- (void)simulateSkillClick:(YWMacFloatSkill)skill
{
  switch (skill)
  {
  case YWMacFloatSkillDelete:
    if (_onDeleteChar != nil)
    {
      _onDeleteChar();
    }
    break;
  case YWMacFloatSkillUndo:
    if (_onUndoLastSentence != nil)
    {
      _onUndoLastSentence();
    }
    break;
  case YWMacFloatSkillMic:
    [self showToolboxPopupAtPoint:[self centerForSkillIndex:YWMacFloatSkillMic]];
    break;
  case YWMacFloatSkillEnter:
    if (_onSendReturn != nil)
    {
      _onSendReturn();
    }
    break;
  default:
    break;
  }
  [self refreshAutoCollapseTimer];
}

- (void)mouseDown:(NSEvent *)event
{
  [self stopDeleteRepeatTimers];
  _rightHoldTarget = YWMacFloatSkillNone;
  _rightDownUptime = 0.0;
  _didDrag = NO;
  _didLongPressCollapse = NO;
  _mouseDownUptime = [NSProcessInfo processInfo].systemUptime;
  NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
  _pressedTarget = [self targetAtLocalPoint:pt];
  yw_orb_trace("mouseDown target=%ld ringOpen=%d rec=%d pt=(%.1f,%.1f)", (long)_pressedTarget,
               _ringOpen ? 1 : 0, _recording ? 1 : 0, pt.x, pt.y);
  if (_pressedTarget == YWMacFloatSkillMainOrb)
  {
    _dragStartScreen = [NSEvent mouseLocation];
    _dragAppliedDx = 0.0;
    _dragAppliedDy = 0.0;
    /* 展开态原地长按 >= 0.35s 折叠回 40x40：复用唯一单定时器槽位，不受 AppKit RunLoop Mode 限制 */
    if (_ringOpen)
    {
      yw_shell_orb_fsm_begin_long_press(&_fsm);
      [self syncOrbTimer];
    }
  }
  else if (_pressedTarget == YWMacFloatSkillDelete)
  {
    if (_onDeleteChar != nil)
    {
      _onDeleteChar();
    }
    yw_shell_orb_fsm_begin_del_hold(&_fsm);
    [self syncOrbTimer];
  }
}

- (void)mouseDragged:(NSEvent *)event
{
  (void)event;
  if (_pressedTarget != YWMacFloatSkillMainOrb || _didLongPressCollapse)
  {
    return;
  }
  NSPoint cur = [NSEvent mouseLocation];
  CGFloat totalDx = cur.x - _dragStartScreen.x;
  CGFloat totalDy = cur.y - _dragStartScreen.y;
  if (!_didDrag && yw_shell_orb_exceeds_drag_f64((double)totalDx, (double)totalDy,
                                                 (double)YW_SHELL_ORB_DRAG_THRESH_DIP) != 0)
  {
    _didDrag = YES;
    [self stopDeleteRepeatTimers];
  }
  if (!_didDrag)
  {
    return;
  }
  /* 以屏幕绝对坐标增量直接平移整窗，零相对坐标反馈抖动、零累计舍入漂移 */
  CGFloat stepDx = totalDx - _dragAppliedDx;
  CGFloat stepDy = totalDy - _dragAppliedDy;
  _dragAppliedDx = totalDx;
  _dragAppliedDy = totalDy;
  if (_onDragDelta != nil)
  {
    _onDragDelta(stepDx, stepDy);
  }
}

- (void)mouseUp:(NSEvent *)event
{
  YWMacFloatSkill pressed = _pressedTarget;
  BOOL didDrag = _didDrag;
  BOOL didLongPressCollapse = _didLongPressCollapse;
  NSTimeInterval heldSec = [NSProcessInfo processInfo].systemUptime - _mouseDownUptime;
  uint64 heldMs = (heldSec > 0.0) ? (uint64)(heldSec * 1000.0) : 0u;
  _pressedTarget = YWMacFloatSkillNone;
  _didDrag = NO;
  _didLongPressCollapse = NO;
  [self stopDeleteRepeatTimers];

  yw_orb_trace("mouseUp target=%ld ringOpen=%d didDrag=%d didLP=%d heldMs=%.0f", (long)pressed,
               _ringOpen ? 1 : 0, didDrag ? 1 : 0, didLongPressCollapse ? 1 : 0, heldSec * 1000.0);

  if (pressed == YWMacFloatSkillMainOrb)
  {
    if (didLongPressCollapse)
    {
      return;
    }
    if (didDrag)
    {
      if (_onDragEnded != nil)
      {
        _onDragEnded();
      }
      [self refreshAutoCollapseTimer];
      return;
    }
    /* 双保险：即使极端情况定时器未及早触发，若松手时原地按住时长已达阈值：
     * - 展开态：稳定折叠绝不误开录；
     * - 收起态且非录音：忽略长按松手，绝不误当短点展开。 */
    if (heldMs >= (uint64)YW_SHELL_ORB_LONG_PRESS_MS)
    {
      if (_ringOpen)
      {
        [[NSHapticFeedbackManager defaultPerformer]
            performFeedbackPattern:NSHapticFeedbackPatternGeneric
                   performanceTime:NSHapticFeedbackPerformanceTimeNow];
        if (_onToggleRing != nil)
        {
          _onToggleRing(NO);
        }
      }
      return;
    }
    [self simulateMainOrbClick];
    [self refreshAutoCollapseTimer];
    return;
  }
  if (pressed == YWMacFloatSkillDelete)
  {
    /* 已在 mouseDown 即时触发首字删除，松手停连删并恢复展开态 60s 自动收起计时 */
    [self refreshAutoCollapseTimer];
    return;
  }
  NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
  YWMacFloatSkill releaseHit = [self targetAtLocalPoint:pt];
  if (yw_shell_orb_skill_should_fire((int)pressed, (int)releaseHit) != 0)
  {
    [self simulateSkillClick:pressed];
    return;
  }
  [self refreshAutoCollapseTimer];
}

- (void)rightMouseDown:(NSEvent *)event
{
  [self stopDeleteRepeatTimers];
  _rightHoldTarget = YWMacFloatSkillNone;
  _rightDownUptime = 0.0;
  NSPoint pt = (event != nil) ? [self convertPoint:event.locationInWindow fromView:nil]
                              : [self mainOrbCenter];
  YWMacFloatSkill hit = [self targetAtLocalPoint:pt];
  if (_ringOpen)
  {
    if (hit == YWMacFloatSkillMainOrb)
    {
      yw_orb_trace("rightMouseDown ringOpen=1 target=99 pt=(%.1f,%.1f) -> collapse", pt.x, pt.y);
      [[NSHapticFeedbackManager defaultPerformer]
          performFeedbackPattern:NSHapticFeedbackPatternGeneric
                 performanceTime:NSHapticFeedbackPerformanceTimeNow];
      if (_onToggleRing != nil)
      {
        _onToggleRing(NO);
      }
      return;
    }
    if (hit == YWMacFloatSkillDelete)
    {
      /* YW-087: 右键 / Afar-iPad 触控 ⌫ 绝不收起：
       * - 先不立即删单字，装定 120ms DeleteHold；
       * - <120ms 到达 rightMouseUp（瞬时右键脉冲或单次右键点击）且未触发连删 -> 立即触发 ⌥⌫ 删词；
       * - >=120ms 持续按住 -> 120ms 到达时删首字并按 65ms 连续逐字删，松手即停。 */
      _rightHoldTarget = YWMacFloatSkillDelete;
      _pressedTarget = YWMacFloatSkillDelete;
      _rightDownUptime = [NSProcessInfo processInfo].systemUptime;
      yw_orb_trace("rightMouseDown ringOpen=1 target=0 pt=(%.1f,%.1f) -> armRightDeleteHold(120ms)",
                   pt.x, pt.y);
      yw_shell_orb_fsm_begin_right_del_hold(&_fsm);
      [self syncOrbTimer];
      return;
    }
    if (hit != YWMacFloatSkillNone)
    {
      /* 长按周围其他技能键（↩ / 🎙⇄ / ↵）：绝不收起，走预留长按入口并刷新 60s 倒计时 */
      yw_orb_trace("rightMouseDown ringOpen=1 target=%ld pt=(%.1f,%.1f) -> skillLongPress",
                   (long)hit, pt.x, pt.y);
      if (_onSkillLongPress != nil)
      {
        _onSkillLongPress(hit);
      }
      [self refreshAutoCollapseTimer];
      return;
    }
    yw_orb_trace("rightMouseDown ringOpen=1 target=-1 pt=(%.1f,%.1f) -> ignore", pt.x, pt.y);
    [self refreshAutoCollapseTimer];
    return;
  }
  yw_orb_trace("rightMouseDown ringOpen=0 target=%ld pt=(%.1f,%.1f) -> menu", (long)hit, pt.x,
               pt.y);
  [self showOrbContextMenuAtPoint:pt];
}

- (void)rightMouseUp:(NSEvent *)event
{
  (void)event;
  YWMacFloatSkill prev = _rightHoldTarget;
  NSTimeInterval heldSec =
      (_rightDownUptime > 0.0) ? ([NSProcessInfo processInfo].systemUptime - _rightDownUptime) : 0.0;
  uint64 heldMs = (heldSec > 0.0) ? (uint64)(heldSec * 1000.0) : 0u;
  _rightHoldTarget = YWMacFloatSkillNone;
  _rightDownUptime = 0.0;
  if (prev != YWMacFloatSkillNone)
  {
    _pressedTarget = YWMacFloatSkillNone;
    if (prev == YWMacFloatSkillDelete)
    {
      yw_shell_orb_right_del_act_et act = yw_shell_orb_fsm_end_right_del_hold(&_fsm, heldMs);
      [self syncOrbTimer];
      if (act == YW_SHELL_ORB_RDEL_ACT_DEL_WORD)
      {
        yw_orb_trace("rightMouseUp target=0 heldMs=%llu -> deleteWord", (unsigned long long)heldMs);
        if (_onDeleteWord != nil)
        {
          _onDeleteWord();
        }
      }
      else if (act == YW_SHELL_ORB_RDEL_ACT_DEL_CHAR)
      {
        yw_orb_trace("rightMouseUp target=0 heldMs=%llu (timer pending) -> deleteChar",
                     (unsigned long long)heldMs);
        if (_onDeleteChar != nil)
        {
          _onDeleteChar();
        }
      }
      else
      {
        yw_orb_trace("rightMouseUp target=0 heldMs=%llu repeat=1 -> stop",
                     (unsigned long long)heldMs);
      }
    }
    else
    {
      yw_shell_orb_fsm_end_hold(&_fsm);
      [self syncOrbTimer];
    }
  }
}

@end

/* ==================== YWMacFloatOrbWindow ==================== */

NSPoint yw_mac_orb_clamp_center_in_rect(NSPoint center, NSRect visibleFrame)
{
  yw_shell_orb_rect_f64_st work = {(double)NSMinX(visibleFrame), (double)NSMinY(visibleFrame),
                                   (double)NSMaxX(visibleFrame), (double)NSMaxY(visibleFrame)};
  double cx = (double)center.x;
  double cy = (double)center.y;
  yw_shell_orb_clamp_center_f64(&work, (double)YW_SHELL_ORB_CLAMP_PAD_DIP, &cx, &cy);
  return NSMakePoint((CGFloat)cx, (CGFloat)cy);
}

CGFloat yw_mac_orb_fan_angle_for_center(NSPoint center, NSRect visibleFrame)
{
  yw_shell_orb_rect_f64_st work = {(double)NSMinX(visibleFrame), (double)NSMinY(visibleFrame),
                                   (double)NSMaxX(visibleFrame), (double)NSMaxY(visibleFrame)};
  return (CGFloat)yw_shell_orb_fan_angle_for_center(
      (double)center.x, (double)center.y, &work, (double)YW_SHELL_ORB_EDGE_FLIP_DIP, 1);
}

@implementation YWMacFloatOrbWindow
{
  BOOL _enabled;
  BOOL _ringOpen;
  BOOL _recording;
  BOOL _hasAnchor;
  NSPoint _orbCenter;
}

+ (void)setPersistAnchorForTesting:(BOOL)persist
{
  g_ywPersistOrbAnchor = persist;
}

+ (instancetype)sharedWindow
{
  static YWMacFloatOrbWindow *s_shared = nil;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    s_shared = [[YWMacFloatOrbWindow alloc] init];
  });
  return s_shared;
}

- (instancetype)init
{
  self = [super init];
  if (self != nil)
  {
    _orbView = [[YWMacFloatOrbView alloc] initWithFrame:NSZeroRect];
    __weak YWMacFloatOrbWindow *weakSelf = self;
    _orbView.onToggleRing = ^(BOOL open) {
      YWMacFloatOrbWindow *s = weakSelf;
      if (s != nil)
      {
        [s setRingOpen:open];
      }
    };
    _orbView.onDragDelta = ^(CGFloat dx, CGFloat dy) {
      YWMacFloatOrbWindow *s = weakSelf;
      if (s != nil)
      {
        [s moveOrbByDx:dx dy:dy];
      }
    };
    _orbView.onDragEnded = ^{
      YWMacFloatOrbWindow *s = weakSelf;
      if (s != nil)
      {
        [s finishOrbDrag];
      }
    };

    _panel = [[NSPanel alloc]
        initWithContentRect:NSMakeRect(0.0, 0.0, kYWOrbCollapsedCanvas, kYWOrbCollapsedCanvas)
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
    _panel.contentView = _orbView;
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
  [_orbView stopDeleteRepeatTimers];
}

- (void)setOrbCenterForTesting:(NSPoint)center
{
  _orbCenter = center;
  _hasAnchor = YES;
  if (_panel.isVisible)
  {
    CGFloat canvas = _ringOpen ? kYWOrbExpandedCanvas : kYWOrbCollapsedCanvas;
    NSRect frame = NSMakeRect(round(_orbCenter.x - canvas / 2.0), round(_orbCenter.y - canvas / 2.0),
                              canvas, canvas);
    [_panel setFrame:frame display:NO];
  }
}

- (void)resetForTesting
{
  [_orbView stopDeleteRepeatTimers];
  _enabled = NO;
  _ringOpen = NO;
  _recording = NO;
  _hasAnchor = NO;
  _orbCenter = NSZeroPoint;
  _orbView.ringOpen = NO;
  _orbView.recording = NO;
  _orbView.autoCollapseIntervalSec = kYWOrbAutoCollapseSec;
  [_panel orderOut:nil];
}

- (BOOL)enabled
{
  return _enabled;
}

- (BOOL)isVisible
{
  return _panel.isVisible;
}

- (BOOL)ringOpen
{
  return _ringOpen;
}

- (BOOL)recording
{
  return _recording;
}

- (NSRect)panelFrame
{
  return _panel.frame;
}

- (NSPoint)orbCenterScreen
{
  return _orbCenter;
}

- (NSScreen *)screenForPoint:(NSPoint)pt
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

- (void)clampOrbCenterToVisibleScreen
{
  NSScreen *scr = [self screenForPoint:_orbCenter];
  if (scr == nil)
  {
    return;
  }
  _orbCenter = yw_mac_orb_clamp_center_in_rect(_orbCenter, scr.visibleFrame);
}

- (void)handleScreenParametersDidChange:(NSNotification *)note
{
  (void)note;
  if (![NSThread isMainThread])
  {
    __weak YWMacFloatOrbWindow *weakSelf = self;
    dispatch_async(dispatch_get_main_queue(), ^{
      YWMacFloatOrbWindow *s = weakSelf;
      if (s != nil)
      {
        [s repositionForCurrentScreens];
      }
    });
    return;
  }
  [self repositionForCurrentScreens];
}

- (void)repositionForCurrentScreens
{
  if (!_hasAnchor)
  {
    return;
  }
  [self clampOrbCenterToVisibleScreen];
  [self updateFanDirectionForCurrentScreen];
  if (_enabled && _panel.isVisible)
  {
    CGFloat canvas = _ringOpen ? kYWOrbExpandedCanvas : kYWOrbCollapsedCanvas;
    NSRect frame = NSMakeRect(round(_orbCenter.x - canvas / 2.0), round(_orbCenter.y - canvas / 2.0),
                              canvas, canvas);
    if (!NSEqualRects(_panel.frame, frame))
    {
      [_panel setFrame:frame display:YES];
    }
    _orbView.needsDisplay = YES;
    [_orbView displayIfNeeded];
  }
}

- (void)ensureAnchor
{
  if (_hasAnchor)
  {
    [self clampOrbCenterToVisibleScreen];
    return;
  }
  if (g_ywPersistOrbAnchor)
  {
    NSUserDefaults *ud = [NSUserDefaults standardUserDefaults];
    if ([ud objectForKey:kYWFloatOrbXKey] != nil && [ud objectForKey:kYWFloatOrbYKey] != nil)
    {
      NSPoint saved = NSMakePoint((CGFloat)[ud doubleForKey:kYWFloatOrbXKey],
                                  (CGFloat)[ud doubleForKey:kYWFloatOrbYKey]);
      for (NSScreen *scr in [NSScreen screens])
      {
        if (NSPointInRect(saved, scr.visibleFrame))
        {
          _orbCenter = saved;
          _hasAnchor = YES;
          [self clampOrbCenterToVisibleScreen];
          return;
        }
      }
    }
  }
  NSScreen *scr = [NSScreen mainScreen] ?: [NSScreen screens].firstObject;
  if (scr != nil)
  {
    NSRect vf = scr.visibleFrame;
    _orbCenter = NSMakePoint(round(NSMaxX(vf) - 48.0), round(NSMinY(vf) + 54.0));
  }
  else
  {
    _orbCenter = NSMakePoint(1280.0, 100.0);
  }
  _hasAnchor = YES;
  [self clampOrbCenterToVisibleScreen];
}

- (void)persistOrbCenter
{
  if (!g_ywPersistOrbAnchor || !_hasAnchor)
  {
    return;
  }
  NSUserDefaults *ud = [NSUserDefaults standardUserDefaults];
  [ud setDouble:(double)_orbCenter.x forKey:kYWFloatOrbXKey];
  [ud setDouble:(double)_orbCenter.y forKey:kYWFloatOrbYKey];
}

- (void)updateFanDirectionForCurrentScreen
{
  NSScreen *scr = [self screenForPoint:_orbCenter];
  if (scr == nil)
  {
    _orbView.fanBaseAngleRad = (CGFloat)yw_shell_orb_fan_angle_for_edges(0, 0);
    return;
  }
  _orbView.fanBaseAngleRad = yw_mac_orb_fan_angle_for_center(_orbCenter, scr.visibleFrame);
}

- (void)layoutAndShow
{
  if (!_enabled)
  {
    return;
  }
  [self ensureAnchor];
  [self updateFanDirectionForCurrentScreen];
  CGFloat canvas = _ringOpen ? kYWOrbExpandedCanvas : kYWOrbCollapsedCanvas;
  NSRect frame = NSMakeRect(round(_orbCenter.x - canvas / 2.0), round(_orbCenter.y - canvas / 2.0),
                            canvas, canvas);
  _orbView.ringOpen = _ringOpen;
  _orbView.recording = _recording;
  [_panel setFrame:frame display:NO];
  _orbView.frame = NSMakeRect(0.0, 0.0, canvas, canvas);
  _orbView.needsDisplay = YES;
  [_orbView displayIfNeeded];
  if (!_panel.isVisible)
  {
    [_panel orderFrontRegardless];
  }
}

- (void)moveOrbByDx:(CGFloat)dx dy:(CGFloat)dy
{
  [self ensureAnchor];
  _orbCenter.x += dx;
  _orbCenter.y += dy;
  [self clampOrbCenterToVisibleScreen];
  /* 拖动中直接平移整个透明面板（主球+展开的4技能键 60/120fps 严丝合缝整体跟手移动），
   * 不重算扇形朝向、不闪烁重绘；松手后再平滑更新靠边避让并持久化坐标 */
  CGFloat canvas = _ringOpen ? kYWOrbExpandedCanvas : kYWOrbCollapsedCanvas;
  NSPoint origin =
      NSMakePoint(round(_orbCenter.x - canvas / 2.0), round(_orbCenter.y - canvas / 2.0));
  [_panel setFrameOrigin:origin];
}

- (void)finishOrbDrag
{
  CGFloat prevAngle = _orbView.fanBaseAngleRad;
  [self clampOrbCenterToVisibleScreen];
  [self updateFanDirectionForCurrentScreen];
  [self persistOrbCenter];
  [_orbView refreshAutoCollapseTimer];
  if (_enabled && fabs(_orbView.fanBaseAngleRad - prevAngle) > 0.001)
  {
    _orbView.needsDisplay = YES;
    [_orbView displayIfNeeded];
  }
}

- (void)setEnabled:(BOOL)enabled
{
  _enabled = enabled;
  if (!enabled)
  {
    [self hide];
    return;
  }
  [self layoutAndShow];
}

- (void)setRecording:(BOOL)recording
{
  if (_recording == recording)
  {
    return;
  }
  _recording = recording;
  _orbView.recording = recording;
  [_orbView refreshAutoCollapseTimer];
  if (_enabled)
  {
    _orbView.needsDisplay = YES;
  }
}

- (void)setRingOpen:(BOOL)open
{
  if (_ringOpen == open)
  {
    return;
  }
  _ringOpen = open;
  _orbView.ringOpen = open;
  if (open)
  {
    [_orbView refreshAutoCollapseTimer];
  }
  else
  {
    [_orbView stopDeleteRepeatTimers];
  }
  if (_enabled)
  {
    [self layoutAndShow];
  }
}

- (void)syncVoiceLang:(YWMacVoiceLang)voiceLang micDevice:(nullable NSString *)micDevice
{
  _orbView.voiceLang = voiceLang;
  _orbView.voiceMicDevice = micDevice ?: @"";
}

- (void)hide
{
  [_orbView stopDeleteRepeatTimers];
  _ringOpen = NO;
  _orbView.ringOpen = NO;
  [_panel orderOut:nil];
}

@end
