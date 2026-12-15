/**
 ******************************************************************************
 * @file    test_mac_ocr.m
 * @brief   Vision OCR 后台线程无锁回归测试（验证零 AppKit 主线程死锁、3s 内返回中英文识别结果）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#import "yw_mac_capture_int.h"
#import <CoreText/CoreText.h>
#include <stdio.h>

static CGImageRef yw_render_test_text_image(NSString *text)
{
  const size_t w = 640u, h = 140u;
  CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef ctx = CGBitmapContextCreate(NULL, w, h, 8u, w * 4u, cs,
                                           (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
  CGColorSpaceRelease(cs);
  if (ctx == NULL)
  {
    return NULL;
  }
  CGContextSetRGBFillColor(ctx, 1.0, 1.0, 1.0, 1.0);
  CGContextFillRect(ctx, CGRectMake(0.0, 0.0, (CGFloat)w, (CGFloat)h));

  CTFontRef font = CTFontCreateWithName(CFSTR("PingFangSC-Regular"), 36.0, NULL);
  if (font == NULL)
  {
    font = CTFontCreateWithName(CFSTR("Helvetica"), 36.0, NULL);
  }
  NSDictionary *attrs = @{
    (id)kCTFontAttributeName : (__bridge id)font,
    (id)kCTForegroundColorAttributeName : (__bridge id)[NSColor blackColor].CGColor,
  };
  NSAttributedString *as = [[NSAttributedString alloc] initWithString:text attributes:attrs];
  CTLineRef line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)as);
  CGContextSetTextPosition(ctx, 28.0, 52.0);
  CTLineDraw(line, ctx);
  CFRelease(line);
  if (font != NULL)
  {
    CFRelease(font);
  }
  CGImageRef img = CGBitmapContextCreateImage(ctx);
  CGContextRelease(ctx);
  return img;
}

int main(void)
{
  @autoreleasepool
  {
    [NSApplication sharedApplication];

    /* 1. 小图边界保护：1x1 图直接返回空数组且不崩溃 */
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef tinyCtx = CGBitmapContextCreate(NULL, 1u, 1u, 8u, 4u, cs,
                                                 (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(cs);
    CGImageRef tinyImg = CGBitmapContextCreateImage(tinyCtx);
    CGContextRelease(tinyCtx);
    NSArray<YWOCRGlyph *> *tinyRes = ywCapRunVisionOCR(tinyImg);
    CGImageRelease(tinyImg);
    if (tinyRes.count != 0u)
    {
      fprintf(stderr, "FAIL: tiny 1x1 image should return empty glyphs\n");
      return 1;
    }

    /* 2. 后台并发队列执行 Vision OCR，同时主线程阻塞等待（若有 AppKit 主线程锁必永久死锁！）
     *    注：首次对新编译二进制运行 Accurate Vision OCR 时，macOS ANECompilerService
     *    可能执行一次性 AOT 编译（约 15~25s），随后同进程/同二进制命中缓存仅需 <200ms。 */
    CGImageRef img = yw_render_test_text_image(@"一苇测试 Hello 2026");
    if (img == NULL)
    {
      fprintf(stderr, "FAIL: failed to render OCR test image\n");
      return 1;
    }

    for (int pass = 0; pass < 2; pass++)
    {
      dispatch_semaphore_t sem = dispatch_semaphore_create(0);
      __block NSString *joined = nil;
      __block NSUInteger glyphCnt = 0u;
      CFAbsoluteTime t0 = CFAbsoluteTimeGetCurrent();
      dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSArray<YWOCRGlyph *> *glyphs = ywCapRunVisionOCR(img);
        glyphCnt = glyphs.count;
        joined = ywCapJoinOCRGlyphs(glyphs, NSMakeRange(0u, glyphs.count));
        dispatch_semaphore_signal(sem);
      });

      int64_t timeoutSec = (pass == 0) ? 45 : 3;
      long timedOut =
          dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, timeoutSec * NSEC_PER_SEC));
      double elapsedMs = (CFAbsoluteTimeGetCurrent() - t0) * 1000.0;
      if (timedOut != 0)
      {
        CGImageRelease(img);
        fprintf(stderr, "FAIL: Vision OCR pass=%d deadlocked or timed out (>%llds)!\n", pass,
                (long long)timeoutSec);
        return 1;
      }
      BOOL hasEn = ([joined rangeOfString:@"Hello" options:NSCaseInsensitiveSearch].location !=
                    NSNotFound) ||
                   ([joined rangeOfString:@"2026"].location != NSNotFound);
      BOOL hasZh = ([joined rangeOfString:@"一"].location != NSNotFound) ||
                   ([joined rangeOfString:@"测"].location != NSNotFound) ||
                   ([joined rangeOfString:@"试"].location != NSNotFound);
      if (glyphCnt == 0u || !hasEn || !hasZh)
      {
        CGImageRelease(img);
        fprintf(stderr, "FAIL: OCR pass=%d missing expected zh/en text: '%s' (glyphs=%lu)\n", pass,
                joined.UTF8String ?: "", (unsigned long)glyphCnt);
        return 1;
      }
      printf("PASS  test_mac_ocr pass=%d: bg-thread Vision OCR='%s' (%lu glyphs, %.1fms)\n", pass,
             joined.UTF8String, (unsigned long)glyphCnt, elapsedMs);
    }
    CGImageRelease(img);
    return 0;
  }
}
