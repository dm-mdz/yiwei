/**
 ******************************************************************************
 * @file    yw_mac_gen_ime_tiff.c
 * @brief   构建期从纯矢量源资产 ime_icon.pdf 光栅化生成 Retina 双分辨率单色模板
 *          ime_icon.tiff（18x18 @1x 72dpi + 36x36 @2x 144dpi，零 AppKit / 零第三方依赖）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static CGImageRef yw_render_pdf_page_image(CGPDFPageRef page, size_t px)
{
  if (page == NULL || px == 0u)
  {
    return NULL;
  }
  CGRect mediaBox = CGPDFPageGetBoxRect(page, kCGPDFMediaBox);
  if (mediaBox.size.width <= 0.0 || mediaBox.size.height <= 0.0)
  {
    return NULL;
  }

  CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  if (cs == NULL)
  {
    return NULL;
  }

  const uint32_t bitmapInfo =
      (uint32_t)kCGImageAlphaPremultipliedLast | (uint32_t)kCGBitmapByteOrder32Big;
  CGContextRef ctx = CGBitmapContextCreate(NULL, px, px, 8u, px * 4u, cs, bitmapInfo);
  CGColorSpaceRelease(cs);
  if (ctx == NULL)
  {
    return NULL;
  }

  CGContextClearRect(ctx, CGRectMake(0.0, 0.0, (CGFloat)px, (CGFloat)px));
  CGContextSetShouldAntialias(ctx, true);
  CGContextSetAllowsAntialiasing(ctx, true);
  CGContextSetInterpolationQuality(ctx, kCGInterpolationHigh);

  CGContextScaleCTM(ctx, (CGFloat)px / mediaBox.size.width, (CGFloat)px / mediaBox.size.height);
  CGContextTranslateCTM(ctx, -mediaBox.origin.x, -mediaBox.origin.y);
  CGContextDrawPDFPage(ctx, page);

  /* 强制输出纯黑单色透明模板轮廓（R=G=B=0，保留抗锯齿 Alpha），确保 macOS 顶栏深浅自动反白 */
  CGContextSetBlendMode(ctx, kCGBlendModeSourceIn);
  CGContextSetRGBFillColor(ctx, 0.0, 0.0, 0.0, 1.0);
  CGContextFillRect(ctx, mediaBox);

  CGImageRef image = CGBitmapContextCreateImage(ctx);
  CGContextRelease(ctx);
  return image;
}

static CFDictionaryRef yw_create_tiff_frame_props(int32_t dpi)
{
  int32_t compressionNone = 1; /* Baseline TIFF 6.0 uncompressed RGBA */
  CFNumberRef dpiNum = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &dpi);
  CFNumberRef compNum = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &compressionNone);
  if (dpiNum == NULL || compNum == NULL)
  {
    if (dpiNum != NULL)
    {
      CFRelease(dpiNum);
    }
    if (compNum != NULL)
    {
      CFRelease(compNum);
    }
    return NULL;
  }

  const void *tiffKeys[1] = {kCGImagePropertyTIFFCompression};
  const void *tiffVals[1] = {compNum};
  CFDictionaryRef tiffDict =
      CFDictionaryCreate(kCFAllocatorDefault, tiffKeys, tiffVals, 1, &kCFTypeDictionaryKeyCallBacks,
                         &kCFTypeDictionaryValueCallBacks);
  CFRelease(compNum);
  if (tiffDict == NULL)
  {
    CFRelease(dpiNum);
    return NULL;
  }

  const void *keys[3] = {
      kCGImagePropertyDPIWidth,
      kCGImagePropertyDPIHeight,
      kCGImagePropertyTIFFDictionary,
  };
  const void *vals[3] = {dpiNum, dpiNum, tiffDict};
  CFDictionaryRef props =
      CFDictionaryCreate(kCFAllocatorDefault, keys, vals, 3, &kCFTypeDictionaryKeyCallBacks,
                         &kCFTypeDictionaryValueCallBacks);
  CFRelease(dpiNum);
  CFRelease(tiffDict);
  return props;
}

static int yw_write_multires_tiff(const char *outPath, CGImageRef img1x, CGImageRef img2x)
{
  size_t outLen = strlen(outPath);
  char *tmpPath = (char *)malloc(outLen + 5u);
  if (tmpPath == NULL)
  {
    fprintf(stderr, "error: out of memory allocating tmpPath\n");
    return 1;
  }
  (void)snprintf(tmpPath, outLen + 5u, "%s.tmp", outPath);

  CFURLRef outUrl = CFURLCreateFromFileSystemRepresentation(
      kCFAllocatorDefault, (const UInt8 *)tmpPath, (CFIndex)strlen(tmpPath), false);
  CFDictionaryRef props1x = yw_create_tiff_frame_props(72);
  CFDictionaryRef props2x = yw_create_tiff_frame_props(144);
  CGImageDestinationRef dst =
      (outUrl != NULL) ? CGImageDestinationCreateWithURL(outUrl, CFSTR("public.tiff"), 2u, NULL)
                       : NULL;

  bool finalized = false;
  if (dst != NULL && props1x != NULL && props2x != NULL)
  {
    CGImageDestinationAddImage(dst, img1x, props1x);
    CGImageDestinationAddImage(dst, img2x, props2x);
    finalized = CGImageDestinationFinalize(dst);
  }

  if (dst != NULL)
  {
    CFRelease(dst);
  }
  if (props2x != NULL)
  {
    CFRelease(props2x);
  }
  if (props1x != NULL)
  {
    CFRelease(props1x);
  }
  if (outUrl != NULL)
  {
    CFRelease(outUrl);
  }

  if (!finalized)
  {
    (void)remove(tmpPath);
    free(tmpPath);
    fprintf(stderr, "error: failed to finalize multi-resolution TIFF: %s\n", outPath);
    return 1;
  }

  if (rename(tmpPath, outPath) != 0)
  {
    (void)remove(tmpPath);
    free(tmpPath);
    fprintf(stderr, "error: failed to atomically rename TIFF to: %s\n", outPath);
    return 1;
  }

  free(tmpPath);
  return 0;
}

int main(int argc, char *argv[])
{
  if (argc != 3 || argv[1] == NULL || argv[2] == NULL || argv[1][0] == '\0' || argv[2][0] == '\0')
  {
    fprintf(stderr, "usage: yw_mac_gen_ime_tiff <input.pdf> <output.tiff>\n");
    return 2;
  }

  const char *inPath = argv[1];
  const char *outPath = argv[2];

  CFURLRef inUrl = CFURLCreateFromFileSystemRepresentation(
      kCFAllocatorDefault, (const UInt8 *)inPath, (CFIndex)strlen(inPath), false);
  if (inUrl == NULL)
  {
    fprintf(stderr, "error: invalid input path: %s\n", inPath);
    return 1;
  }

  CGPDFDocumentRef doc = CGPDFDocumentCreateWithURL(inUrl);
  CFRelease(inUrl);
  if (doc == NULL || CGPDFDocumentGetNumberOfPages(doc) < 1u)
  {
    if (doc != NULL)
    {
      CGPDFDocumentRelease(doc);
    }
    fprintf(stderr, "error: failed to open vector PDF: %s\n", inPath);
    return 1;
  }

  CGPDFPageRef page = CGPDFDocumentGetPage(doc, 1u);
  CGImageRef img1x = yw_render_pdf_page_image(page, 18u);
  CGImageRef img2x = yw_render_pdf_page_image(page, 36u);
  CGPDFDocumentRelease(doc);

  if (img1x == NULL || img2x == NULL)
  {
    if (img1x != NULL)
    {
      CGImageRelease(img1x);
    }
    if (img2x != NULL)
    {
      CGImageRelease(img2x);
    }
    fprintf(stderr, "error: failed to rasterize 1x/2x images from: %s\n", inPath);
    return 1;
  }

  int rc = yw_write_multires_tiff(outPath, img1x, img2x);
  CGImageRelease(img1x);
  CGImageRelease(img2x);
  return rc;
}
