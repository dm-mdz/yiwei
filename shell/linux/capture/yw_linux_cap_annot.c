/**
 ******************************************************************************
 * @file    yw_linux_cap_annot.c
 * @brief   Linux 截图 RGBA 图像缓冲、Cairo 矢量标注引擎、libpng 编解码与 Wayland 剪贴板写入。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#define DM_LOG_MOD "yiwei.cap.lnx.annot"
#include "yw_linux_cap_int.h"

#include <dm/fs_util.h>
#include <dm/log.h>
#include <math.h>
#include <png.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define YW__PNG_MAX_DIM 32768u
#define YW__PNG_MAX_PIXELS 64000000ULL

static double yw__rgb_r(uint32 u32Rgb)
{
  return (double)((u32Rgb >> 16u) & 0xFFu) / 255.0;
}

static double yw__rgb_g(uint32 u32Rgb)
{
  return (double)((u32Rgb >> 8u) & 0xFFu) / 255.0;
}

static double yw__rgb_b(uint32 u32Rgb)
{
  return (double)(u32Rgb & 0xFFu) / 255.0;
}

static int32 yw__min_i32(int32 i32A, int32 i32B)
{
  return (i32A < i32B) ? i32A : i32B;
}

static int32 yw__max_i32(int32 i32A, int32 i32B)
{
  return (i32A > i32B) ? i32A : i32B;
}

int yw_lnx_img_alloc(dm_in uint32 u32W, dm_in uint32 u32H, dm_out yw_lnx_img_st *pstOut)
{
  uint64 u64Px = 0ULL;
  size_t uBytes = 0u;
  uint8 *pu8Buf = NULL;

  if ((NULL == pstOut) || (0u == u32W) || (0u == u32H) || (u32W > YW__PNG_MAX_DIM) ||
      (u32H > YW__PNG_MAX_DIM))
  {
    return DM_INVALID;
  }
  u64Px = (uint64)u32W * (uint64)u32H;
  if (u64Px > YW__PNG_MAX_PIXELS)
  {
    return DM_RANGE;
  }
  memset(pstOut, 0, sizeof(*pstOut));
  uBytes = (size_t)u64Px * 4u;
  pu8Buf = (uint8 *)dm_calloc_tag(1u, uBytes, YW_MEM_TAG_CAP);
  if (NULL == pu8Buf)
  {
    return DM_ALLOC;
  }
  pstOut->pu8Rgba = pu8Buf;
  pstOut->u32W = u32W;
  pstOut->u32H = u32H;
  pstOut->u32Stride = u32W * 4u;
  return DM_SUCCESS;
}

void yw_lnx_img_free(dm_io yw_lnx_img_st *pstImg)
{
  if (NULL == pstImg)
  {
    return;
  }
  if (NULL != pstImg->pu8Rgba)
  {
    dm_free_tag(pstImg->pu8Rgba);
  }
  memset(pstImg, 0, sizeof(*pstImg));
}

int yw_lnx_img_clone(dm_in const yw_lnx_img_st *pstSrc, dm_out yw_lnx_img_st *pstOut)
{
  uint32 u32Y = 0u;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSrc) || (NULL == pstSrc->pu8Rgba) || (NULL == pstOut))
  {
    return DM_INVALID;
  }
  iRc = yw_lnx_img_alloc(pstSrc->u32W, pstSrc->u32H, pstOut);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  for (u32Y = 0u; u32Y < pstSrc->u32H; u32Y++)
  {
    memcpy(pstOut->pu8Rgba + ((size_t)u32Y * pstOut->u32Stride),
           pstSrc->pu8Rgba + ((size_t)u32Y * pstSrc->u32Stride), (size_t)pstSrc->u32W * 4u);
  }
  return DM_SUCCESS;
}

int yw_lnx_img_crop(dm_in const yw_lnx_img_st *pstSrc, dm_in const yw_lnx_rect_st *pstRect,
                    dm_out yw_lnx_img_st *pstOut)
{
  int32 i32X0 = 0;
  int32 i32Y0 = 0;
  int32 i32X1 = 0;
  int32 i32Y1 = 0;
  uint32 u32W = 0u;
  uint32 u32H = 0u;
  uint32 u32Y = 0u;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSrc) || (NULL == pstSrc->pu8Rgba) || (NULL == pstRect) || (NULL == pstOut))
  {
    return DM_INVALID;
  }
  i32X0 = yw__max_i32(0, pstRect->i32X);
  i32Y0 = yw__max_i32(0, pstRect->i32Y);
  i32X1 = yw__min_i32((int32)pstSrc->u32W, pstRect->i32X + pstRect->i32W);
  i32Y1 = yw__min_i32((int32)pstSrc->u32H, pstRect->i32Y + pstRect->i32H);
  if ((i32X1 <= i32X0) || (i32Y1 <= i32Y0))
  {
    return DM_INVALID;
  }
  u32W = (uint32)(i32X1 - i32X0);
  u32H = (uint32)(i32Y1 - i32Y0);
  iRc = yw_lnx_img_alloc(u32W, u32H, pstOut);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  for (u32Y = 0u; u32Y < u32H; u32Y++)
  {
    const uint8 *pu8S = pstSrc->pu8Rgba + ((size_t)((uint32)i32Y0 + u32Y) * pstSrc->u32Stride) +
                        ((size_t)(uint32)i32X0 * 4u);
    uint8 *pu8D = pstOut->pu8Rgba + ((size_t)u32Y * pstOut->u32Stride);
    memcpy(pu8D, pu8S, (size_t)u32W * 4u);
  }
  return DM_SUCCESS;
}

cairo_surface_t *yw_lnx_img_to_cairo(dm_in const yw_lnx_img_st *pstImg)
{
  cairo_surface_t *pstSurf = NULL;
  uint8 *pu8Dst = NULL;
  int iDstStride = 0;
  uint32 u32Y = 0u;
  uint32 u32X = 0u;

  if ((NULL == pstImg) || (NULL == pstImg->pu8Rgba) || (0u == pstImg->u32W) || (0u == pstImg->u32H))
  {
    return NULL;
  }
  pstSurf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, (int)pstImg->u32W, (int)pstImg->u32H);
  if ((NULL == pstSurf) || (CAIRO_STATUS_SUCCESS != cairo_surface_status(pstSurf)))
  {
    if (NULL != pstSurf)
    {
      cairo_surface_destroy(pstSurf);
    }
    return NULL;
  }
  cairo_surface_flush(pstSurf);
  pu8Dst = cairo_image_surface_get_data(pstSurf);
  iDstStride = cairo_image_surface_get_stride(pstSurf);
  for (u32Y = 0u; u32Y < pstImg->u32H; u32Y++)
  {
    const uint8 *pu8S = pstImg->pu8Rgba + ((size_t)u32Y * pstImg->u32Stride);
    uint8 *pu8D = pu8Dst + ((size_t)u32Y * (size_t)iDstStride);
    for (u32X = 0u; u32X < pstImg->u32W; u32X++)
    {
      uint32 uR = pu8S[(size_t)u32X * 4u + 0u];
      uint32 uG = pu8S[(size_t)u32X * 4u + 1u];
      uint32 uB = pu8S[(size_t)u32X * 4u + 2u];
      uint32 uA = pu8S[(size_t)u32X * 4u + 3u];
      uint32 uPr = (uR * uA + 127u) / 255u;
      uint32 uPg = (uG * uA + 127u) / 255u;
      uint32 uPb = (uB * uA + 127u) / 255u;
      uint32 uPx = (uA << 24u) | (uPr << 16u) | (uPg << 8u) | uPb;
      memcpy(pu8D + ((size_t)u32X * 4u), &uPx, sizeof(uPx));
    }
  }
  cairo_surface_mark_dirty(pstSurf);
  return pstSurf;
}

int yw_lnx_cairo_to_img(dm_io cairo_surface_t *pstSurf, dm_out yw_lnx_img_st *pstOut)
{
  int iW = 0;
  int iH = 0;
  int iStride = 0;
  const uint8 *pu8Src = NULL;
  uint32 u32Y = 0u;
  uint32 u32X = 0u;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSurf) || (NULL == pstOut) ||
      (CAIRO_STATUS_SUCCESS != cairo_surface_status(pstSurf)) ||
      (CAIRO_FORMAT_ARGB32 != cairo_image_surface_get_format(pstSurf)))
  {
    return DM_INVALID;
  }
  cairo_surface_flush(pstSurf);
  iW = cairo_image_surface_get_width(pstSurf);
  iH = cairo_image_surface_get_height(pstSurf);
  iStride = cairo_image_surface_get_stride(pstSurf);
  pu8Src = cairo_image_surface_get_data(pstSurf);
  if ((iW <= 0) || (iH <= 0) || (NULL == pu8Src))
  {
    return DM_INVALID;
  }
  iRc = yw_lnx_img_alloc((uint32)iW, (uint32)iH, pstOut);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  for (u32Y = 0u; u32Y < (uint32)iH; u32Y++)
  {
    const uint8 *pu8S = pu8Src + ((size_t)u32Y * (size_t)iStride);
    uint8 *pu8D = pstOut->pu8Rgba + ((size_t)u32Y * pstOut->u32Stride);
    for (u32X = 0u; u32X < (uint32)iW; u32X++)
    {
      uint32 uPx = 0u;
      uint32 uA = 0u;
      uint32 uPr = 0u;
      uint32 uPg = 0u;
      uint32 uPb = 0u;
      memcpy(&uPx, pu8S + ((size_t)u32X * 4u), sizeof(uPx));
      uA = (uPx >> 24u) & 0xFFu;
      uPr = (uPx >> 16u) & 0xFFu;
      uPg = (uPx >> 8u) & 0xFFu;
      uPb = uPx & 0xFFu;
      if (0u == uA)
      {
        pu8D[(size_t)u32X * 4u + 0u] = 0u;
        pu8D[(size_t)u32X * 4u + 1u] = 0u;
        pu8D[(size_t)u32X * 4u + 2u] = 0u;
        pu8D[(size_t)u32X * 4u + 3u] = 0u;
      }
      else if (255u == uA)
      {
        pu8D[(size_t)u32X * 4u + 0u] = (uint8)uPr;
        pu8D[(size_t)u32X * 4u + 1u] = (uint8)uPg;
        pu8D[(size_t)u32X * 4u + 2u] = (uint8)uPb;
        pu8D[(size_t)u32X * 4u + 3u] = 255u;
      }
      else
      {
        uint32 uR = (uPr * 255u + (uA / 2u)) / uA;
        uint32 uG = (uPg * 255u + (uA / 2u)) / uA;
        uint32 uB = (uPb * 255u + (uA / 2u)) / uA;
        pu8D[(size_t)u32X * 4u + 0u] = (uint8)((uR > 255u) ? 255u : uR);
        pu8D[(size_t)u32X * 4u + 1u] = (uint8)((uG > 255u) ? 255u : uG);
        pu8D[(size_t)u32X * 4u + 2u] = (uint8)((uB > 255u) ? 255u : uB);
        pu8D[(size_t)u32X * 4u + 3u] = (uint8)uA;
      }
    }
  }
  return DM_SUCCESS;
}

void yw_lnx_utf8_copy_trunc(dm_out char *pcDst, dm_in size_t uDstCap, dm_in const char *pcSrc)
{
  size_t uMax = 0u;
  size_t uLen = 0u;
  size_t uOut = 0u;
  const char *pcEnd = NULL;

  if ((NULL == pcDst) || (0u == uDstCap))
  {
    return;
  }
  pcDst[0] = '\0';
  if (NULL == pcSrc)
  {
    return;
  }
  uMax = uDstCap - 1u;
  uLen = strnlen(pcSrc, uMax);
  if (0u == uLen)
  {
    return;
  }
  (void)g_utf8_validate(pcSrc, (gssize)uLen, &pcEnd);
  if ((NULL != pcEnd) && (pcEnd > pcSrc))
  {
    uOut = (size_t)(pcEnd - pcSrc);
    if (uOut > uMax)
    {
      uOut = uMax;
    }
    memmove(pcDst, pcSrc, uOut);
  }
  pcDst[uOut] = '\0';
}

void yw_lnx_annot_reset(dm_out yw_lnx_annot_stack_st *pstSt)
{
  if (NULL != pstSt)
  {
    memset(pstSt, 0, sizeof(*pstSt));
  }
}

int yw_lnx_annot_push(dm_io yw_lnx_annot_stack_st *pstSt,
                      dm_in const yw_lnx_annot_item_st *pstItem)
{
  if ((NULL == pstSt) || (NULL == pstItem) || (YW_LNX_TOOL_NONE == pstItem->eTool))
  {
    return DM_INVALID;
  }
  if (pstSt->u32Count >= YW_LNX_ANNOT_MAX)
  {
    return DM_RANGE;
  }
  if (YW_LNX_TOOL_TEXT == pstItem->eTool)
  {
    char acSafe[YW_LNX_TEXT_MAX];
    yw_lnx_utf8_copy_trunc(acSafe, sizeof(acSafe), pstItem->acText);
    if ('\0' == acSafe[0])
    {
      return DM_INVALID;
    }
    pstSt->astItems[pstSt->u32Count] = *pstItem;
    memcpy(pstSt->astItems[pstSt->u32Count].acText, acSafe, sizeof(acSafe));
  }
  else
  {
    pstSt->astItems[pstSt->u32Count] = *pstItem;
    pstSt->astItems[pstSt->u32Count].acText[0] = '\0';
  }
  pstSt->u32Count++;
  pstSt->u32RedoTop = pstSt->u32Count;
  return DM_SUCCESS;
}

int yw_lnx_annot_undo(dm_io yw_lnx_annot_stack_st *pstSt)
{
  if ((NULL == pstSt) || (0u == pstSt->u32Count))
  {
    return DM_RANGE;
  }
  pstSt->u32Count--;
  return DM_SUCCESS;
}

int yw_lnx_annot_redo(dm_io yw_lnx_annot_stack_st *pstSt)
{
  if ((NULL == pstSt) || (pstSt->u32Count >= pstSt->u32RedoTop))
  {
    return DM_RANGE;
  }
  pstSt->u32Count++;
  return DM_SUCCESS;
}

static void yw__draw_mosaic_item(cairo_t *pstCr, const yw_lnx_img_st *pstBase,
                                 const yw_lnx_annot_xform_st *pstXf,
                                 const yw_lnx_annot_item_st *pstIt)
{
  int32 i32OffX = (NULL != pstXf) ? pstXf->i32OffX : 0;
  int32 i32OffY = (NULL != pstXf) ? pstXf->i32OffY : 0;
  double dSx = ((NULL != pstXf) && (pstXf->dBaseScaleX > 0.0)) ? pstXf->dBaseScaleX : 1.0;
  double dSy = ((NULL != pstXf) && (pstXf->dBaseScaleY > 0.0)) ? pstXf->dBaseScaleY : 1.0;
  int32 i32X0 = yw__min_i32(pstIt->stStart.i32X, pstIt->stEnd.i32X) - i32OffX;
  int32 i32Y0 = yw__min_i32(pstIt->stStart.i32Y, pstIt->stEnd.i32Y) - i32OffY;
  int32 i32X1 = yw__max_i32(pstIt->stStart.i32X, pstIt->stEnd.i32X) - i32OffX;
  int32 i32Y1 = yw__max_i32(pstIt->stStart.i32Y, pstIt->stEnd.i32Y) - i32OffY;
  int32 i32Blk = (pstIt->i32Width > 0) ? (pstIt->i32Width * 3) : 10;
  int32 i32MaxDrawW = 0;
  int32 i32MaxDrawH = 0;
  int32 i32By = 0;
  int32 i32Bx = 0;

  if ((NULL == pstBase) || (NULL == pstBase->pu8Rgba) || (0u == pstBase->u32W) ||
      (0u == pstBase->u32H))
  {
    return;
  }
  if (i32Blk < 6)
  {
    i32Blk = 6;
  }
  if (i32Blk > 24)
  {
    i32Blk = 24;
  }
  i32MaxDrawW = (int32)llround((double)pstBase->u32W / dSx);
  i32MaxDrawH = (int32)llround((double)pstBase->u32H / dSy);
  if (i32MaxDrawW < 1)
  {
    i32MaxDrawW = 1;
  }
  if (i32MaxDrawH < 1)
  {
    i32MaxDrawH = 1;
  }
  i32X0 = yw__max_i32(0, i32X0);
  i32Y0 = yw__max_i32(0, i32Y0);
  i32X1 = yw__min_i32(i32MaxDrawW, i32X1);
  i32Y1 = yw__min_i32(i32MaxDrawH, i32Y1);
  if ((i32X1 <= i32X0) || (i32Y1 <= i32Y0))
  {
    return;
  }
  for (i32By = i32Y0; i32By < i32Y1; i32By += i32Blk)
  {
    int32 i32Bh = yw__min_i32(i32Blk, i32Y1 - i32By);
    int32 i32Sy0 = (int32)floor((double)i32By * dSy);
    int32 i32Sy1 = (int32)ceil((double)(i32By + i32Bh) * dSy);
    i32Sy0 = yw__max_i32(0, yw__min_i32(i32Sy0, (int32)pstBase->u32H - 1));
    i32Sy1 = yw__max_i32(i32Sy0 + 1, yw__min_i32(i32Sy1, (int32)pstBase->u32H));
    for (i32Bx = i32X0; i32Bx < i32X1; i32Bx += i32Blk)
    {
      int32 i32Bw = yw__min_i32(i32Blk, i32X1 - i32Bx);
      int32 i32Sx0 = (int32)floor((double)i32Bx * dSx);
      int32 i32Sx1 = (int32)ceil((double)(i32Bx + i32Bw) * dSx);
      uint64 u64R = 0ULL;
      uint64 u64G = 0ULL;
      uint64 u64B = 0ULL;
      uint64 u64Cnt = 0ULL;
      int32 i32Py = 0;
      int32 i32Px = 0;

      i32Sx0 = yw__max_i32(0, yw__min_i32(i32Sx0, (int32)pstBase->u32W - 1));
      i32Sx1 = yw__max_i32(i32Sx0 + 1, yw__min_i32(i32Sx1, (int32)pstBase->u32W));
      for (i32Py = i32Sy0; i32Py < i32Sy1; i32Py++)
      {
        const uint8 *pu8Row = pstBase->pu8Rgba + ((size_t)(uint32)i32Py * pstBase->u32Stride);
        for (i32Px = i32Sx0; i32Px < i32Sx1; i32Px++)
        {
          const uint8 *pu8P = pu8Row + ((size_t)(uint32)i32Px * 4u);
          u64R += pu8P[0];
          u64G += pu8P[1];
          u64B += pu8P[2];
          u64Cnt++;
        }
      }
      if (u64Cnt > 0ULL)
      {
        double dDen = (double)u64Cnt * 255.0;
        cairo_set_source_rgb(pstCr, (double)u64R / dDen, (double)u64G / dDen, (double)u64B / dDen);
        cairo_rectangle(pstCr, (double)i32Bx, (double)i32By, (double)i32Bw, (double)i32Bh);
        cairo_fill(pstCr);
      }
    }
  }
}

static void yw__draw_one_annot(cairo_t *pstCr, const yw_lnx_img_st *pstBase,
                               const yw_lnx_annot_xform_st *pstXf,
                               const yw_lnx_annot_item_st *pstIt)
{
  double dOx = (NULL != pstXf) ? (double)pstXf->i32OffX : 0.0;
  double dOy = (NULL != pstXf) ? (double)pstXf->i32OffY : 0.0;
  double dW = (pstIt->i32Width > 0) ? (double)pstIt->i32Width : 3.0;

  if (YW_LNX_TOOL_MOSAIC == pstIt->eTool)
  {
    yw__draw_mosaic_item(pstCr, pstBase, pstXf, pstIt);
    return;
  }
  if (YW_LNX_TOOL_TEXT == pstIt->eTool)
  {
    yw_lnx_pt_st stPos;
    yw_lnx_text_style_st stStyle;
    if ('\0' == pstIt->acText[0])
    {
      return;
    }
    stPos.i32X = pstIt->stStart.i32X - ((NULL != pstXf) ? pstXf->i32OffX : 0);
    stPos.i32Y = pstIt->stStart.i32Y - ((NULL != pstXf) ? pstXf->i32OffY : 0);
    stStyle.i32FontPx = (pstIt->i32Width > 0) ? pstIt->i32Width : 18;
    stStyle.u32Rgb = pstIt->u32Rgb;
    stStyle.bBold = DM_FALSE;
    yw_lnx_text_draw(pstCr, &stPos, pstIt->acText, &stStyle);
    return;
  }

  cairo_save(pstCr);
  cairo_set_source_rgb(pstCr, yw__rgb_r(pstIt->u32Rgb), yw__rgb_g(pstIt->u32Rgb),
                       yw__rgb_b(pstIt->u32Rgb));
  cairo_set_line_width(pstCr, dW);
  cairo_set_line_cap(pstCr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join(pstCr, CAIRO_LINE_JOIN_ROUND);

  if (YW_LNX_TOOL_RECT == pstIt->eTool)
  {
    double dX0 = (double)yw__min_i32(pstIt->stStart.i32X, pstIt->stEnd.i32X) - dOx;
    double dY0 = (double)yw__min_i32(pstIt->stStart.i32Y, pstIt->stEnd.i32Y) - dOy;
    double dRw = (double)abs(pstIt->stEnd.i32X - pstIt->stStart.i32X);
    double dRh = (double)abs(pstIt->stEnd.i32Y - pstIt->stStart.i32Y);
    if ((dRw >= 1.0) && (dRh >= 1.0))
    {
      cairo_rectangle(pstCr, dX0, dY0, dRw, dRh);
      cairo_stroke(pstCr);
    }
  }
  else if (YW_LNX_TOOL_ELLIPSE == pstIt->eTool)
  {
    double dX0 = (double)yw__min_i32(pstIt->stStart.i32X, pstIt->stEnd.i32X) - dOx;
    double dY0 = (double)yw__min_i32(pstIt->stStart.i32Y, pstIt->stEnd.i32Y) - dOy;
    double dRw = (double)abs(pstIt->stEnd.i32X - pstIt->stStart.i32X);
    double dRh = (double)abs(pstIt->stEnd.i32Y - pstIt->stStart.i32Y);
    if ((dRw >= 2.0) && (dRh >= 2.0))
    {
      cairo_save(pstCr);
      cairo_translate(pstCr, dX0 + dRw * 0.5, dY0 + dRh * 0.5);
      cairo_scale(pstCr, dRw * 0.5, dRh * 0.5);
      cairo_arc(pstCr, 0.0, 0.0, 1.0, 0.0, 2.0 * 3.14159265358979323846);
      cairo_restore(pstCr);
      cairo_stroke(pstCr);
    }
  }
  else if (YW_LNX_TOOL_ARROW == pstIt->eTool)
  {
    double dSx = (double)pstIt->stStart.i32X - dOx;
    double dSy = (double)pstIt->stStart.i32Y - dOy;
    double dEx = (double)pstIt->stEnd.i32X - dOx;
    double dEy = (double)pstIt->stEnd.i32Y - dOy;
    double dDx = dEx - dSx;
    double dDy = dEy - dSy;
    double dLen = hypot(dDx, dDy);
    if (dLen >= 2.0)
    {
      double dAng = atan2(dDy, dDx);
      double dHead = 10.0 + dW * 2.2;
      double dWing = 0.45;
      double dShaftEndX = dEx - cos(dAng) * (dHead * 0.65);
      double dShaftEndY = dEy - sin(dAng) * (dHead * 0.65);
      cairo_move_to(pstCr, dSx, dSy);
      cairo_line_to(pstCr, dShaftEndX, dShaftEndY);
      cairo_stroke(pstCr);

      cairo_move_to(pstCr, dEx, dEy);
      cairo_line_to(pstCr, dEx - cos(dAng - dWing) * dHead, dEy - sin(dAng - dWing) * dHead);
      cairo_line_to(pstCr, dEx - cos(dAng + dWing) * dHead, dEy - sin(dAng + dWing) * dHead);
      cairo_close_path(pstCr);
      cairo_fill(pstCr);
    }
  }
  else if (YW_LNX_TOOL_PEN == pstIt->eTool)
  {
    uint32 u32I = 0u;
    if (pstIt->u32PtCnt >= 2u)
    {
      cairo_move_to(pstCr, (double)pstIt->astPts[0].i32X - dOx,
                    (double)pstIt->astPts[0].i32Y - dOy);
      for (u32I = 1u; u32I < pstIt->u32PtCnt; u32I++)
      {
        cairo_line_to(pstCr, (double)pstIt->astPts[u32I].i32X - dOx,
                      (double)pstIt->astPts[u32I].i32Y - dOy);
      }
      cairo_stroke(pstCr);
    }
    else if (1u == pstIt->u32PtCnt)
    {
      cairo_arc(pstCr, (double)pstIt->astPts[0].i32X - dOx, (double)pstIt->astPts[0].i32Y - dOy,
                dW * 0.5, 0.0, 2.0 * 3.14159265358979323846);
      cairo_fill(pstCr);
    }
  }
  cairo_restore(pstCr);
}

void yw_lnx_annot_render_cairo(dm_io cairo_t *pstCr, dm_in const yw_lnx_img_st *pstBase,
                               dm_in const yw_lnx_annot_xform_st *pstXf,
                               dm_in const yw_lnx_annot_stack_st *pstSt,
                               dm_in const yw_lnx_annot_item_st *pstPreview)
{
  uint32 u32I = 0u;

  if (NULL == pstCr)
  {
    return;
  }
  if (NULL != pstSt)
  {
    for (u32I = 0u; u32I < pstSt->u32Count; u32I++)
    {
      yw__draw_one_annot(pstCr, pstBase, pstXf, &pstSt->astItems[u32I]);
    }
  }
  if ((NULL != pstPreview) && (YW_LNX_TOOL_NONE != pstPreview->eTool))
  {
    yw__draw_one_annot(pstCr, pstBase, pstXf, pstPreview);
  }
}

int yw_lnx_annot_render_rgba(dm_io yw_lnx_img_st *pstImg, dm_in const yw_lnx_pt_st *pstOff,
                             dm_in const yw_lnx_annot_stack_st *pstSt,
                             dm_in const yw_lnx_annot_item_st *pstPreview)
{
  cairo_surface_t *pstSurf = NULL;
  cairo_t *pstCr = NULL;
  yw_lnx_img_st stRendered;
  yw_lnx_annot_xform_st stXf;
  int iRc = DM_SUCCESS;

  if ((NULL == pstImg) || (NULL == pstImg->pu8Rgba))
  {
    return DM_INVALID;
  }
  memset(&stRendered, 0, sizeof(stRendered));
  stXf.i32OffX = (NULL != pstOff) ? pstOff->i32X : 0;
  stXf.i32OffY = (NULL != pstOff) ? pstOff->i32Y : 0;
  stXf.dBaseScaleX = 1.0;
  stXf.dBaseScaleY = 1.0;
  pstSurf = yw_lnx_img_to_cairo(pstImg);
  if (NULL == pstSurf)
  {
    return DM_ALLOC;
  }
  pstCr = cairo_create(pstSurf);
  if ((NULL == pstCr) || (CAIRO_STATUS_SUCCESS != cairo_status(pstCr)))
  {
    if (NULL != pstCr)
    {
      cairo_destroy(pstCr);
    }
    cairo_surface_destroy(pstSurf);
    return DM_ALLOC;
  }
  yw_lnx_annot_render_cairo(pstCr, pstImg, &stXf, pstSt, pstPreview);
  cairo_destroy(pstCr);
  iRc = yw_lnx_cairo_to_img(pstSurf, &stRendered);
  cairo_surface_destroy(pstSurf);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  yw_lnx_img_free(pstImg);
  *pstImg = stRendered;
  return DM_SUCCESS;
}

void yw_lnx_buf_free(dm_io yw_lnx_buf_st *pstBuf)
{
  if (NULL == pstBuf)
  {
    return;
  }
  if (NULL != pstBuf->pu8Data)
  {
    dm_free_tag(pstBuf->pu8Data);
  }
  memset(pstBuf, 0, sizeof(*pstBuf));
}

static void yw__png_write_cb(png_structp pstPng, png_bytep pu8Data, png_size_t uLen)
{
  yw_lnx_buf_st *pstBuf = (yw_lnx_buf_st *)png_get_io_ptr(pstPng);
  size_t uNeed = 0u;

  if ((NULL == pstBuf) || (0u == uLen))
  {
    return;
  }
  uNeed = pstBuf->uLen + uLen;
  if (uNeed > pstBuf->uCap)
  {
    size_t uNewCap = (pstBuf->uCap > 0u) ? pstBuf->uCap : 16384u;
    uint8 *pu8New = NULL;
    while (uNewCap < uNeed)
    {
      uNewCap *= 2u;
    }
    pu8New = (NULL != pstBuf->pu8Data) ? (uint8 *)dm_realloc_tag(pstBuf->pu8Data, uNewCap)
                                       : (uint8 *)dm_malloc_tag(uNewCap, YW_MEM_TAG_CAP);
    if (NULL == pu8New)
    {
      png_error(pstPng, "yw_png_alloc_failed");
      return;
    }
    pstBuf->pu8Data = pu8New;
    pstBuf->uCap = uNewCap;
  }
  memcpy(pstBuf->pu8Data + pstBuf->uLen, pu8Data, uLen);
  pstBuf->uLen = uNeed;
}

static void yw__png_flush_cb(png_structp pstPng)
{
  (void)pstPng;
}

static int yw__png_encode_inner(png_structp pstPng, png_infop pstInfo,
                                const yw_lnx_img_st *pstImg, png_bytep *ppu8Rows,
                                yw_lnx_buf_st *pstOut)
{
  uint32 u32Y = 0u;
  if (0 != setjmp(png_jmpbuf(pstPng)))
  {
    return DM_IO;
  }
  png_set_write_fn(pstPng, pstOut, yw__png_write_cb, yw__png_flush_cb);
  png_set_IHDR(pstPng, pstInfo, pstImg->u32W, pstImg->u32H, 8, PNG_COLOR_TYPE_RGBA,
               PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
  for (u32Y = 0u; u32Y < pstImg->u32H; u32Y++)
  {
    ppu8Rows[u32Y] = pstImg->pu8Rgba + ((size_t)u32Y * pstImg->u32Stride);
  }
  png_set_rows(pstPng, pstInfo, ppu8Rows);
  png_write_png(pstPng, pstInfo, PNG_TRANSFORM_IDENTITY, NULL);
  return DM_SUCCESS;
}

int yw_lnx_png_encode_mem(dm_in const yw_lnx_img_st *pstImg, dm_out yw_lnx_buf_st *pstOut)
{
  png_structp pstPng = NULL;
  png_infop pstInfo = NULL;
  png_bytep *ppu8Rows = NULL;
  int iRc = DM_SUCCESS;

  if ((NULL == pstImg) || (NULL == pstImg->pu8Rgba) || (0u == pstImg->u32W) ||
      (0u == pstImg->u32H) || (NULL == pstOut))
  {
    return DM_INVALID;
  }
  memset(pstOut, 0, sizeof(*pstOut));
  pstPng = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
  if (NULL == pstPng)
  {
    return DM_ALLOC;
  }
  pstInfo = png_create_info_struct(pstPng);
  ppu8Rows = (png_bytep *)dm_calloc_tag(pstImg->u32H, sizeof(png_bytep), YW_MEM_TAG_CAP);
  if ((NULL == pstInfo) || (NULL == ppu8Rows))
  {
    dm_free_tag((void *)ppu8Rows);
    png_destroy_write_struct(&pstPng, (NULL != pstInfo) ? &pstInfo : NULL);
    return DM_ALLOC;
  }
  iRc = yw__png_encode_inner(pstPng, pstInfo, pstImg, ppu8Rows, pstOut);
  dm_free_tag((void *)ppu8Rows);
  png_destroy_write_struct(&pstPng, &pstInfo);
  if (DM_SUCCESS != iRc)
  {
    yw_lnx_buf_free(pstOut);
  }
  return iRc;
}

static void yw__expand_save_dir(const char *pcDir, char *pcOut, size_t uCap)
{
  const char *pcHome = getenv("HOME");
  const char *pcSrc = ((NULL != pcDir) && ('\0' != pcDir[0])) ? pcDir : "~/Desktop";

  if (('~' == pcSrc[0]) && (('/' == pcSrc[1]) || ('\0' == pcSrc[1])) && (NULL != pcHome) &&
      ('\0' != pcHome[0]))
  {
    (void)snprintf(pcOut, uCap, "%s%s", pcHome, pcSrc + 1);
  }
  else
  {
    (void)snprintf(pcOut, uCap, "%s", pcSrc);
  }
}

int yw_lnx_png_save_file(dm_in const yw_lnx_img_st *pstImg, dm_in const char *pcSaveDir,
                         dm_out char *pcOutPath, dm_in size_t uOutCap)
{
  char acDir[YW_CAP_PATH_MAX];
  char acFile[YW_CAP_PATH_MAX + 128u];
  yw_lnx_buf_st stPng;
  time_t tNow = time(NULL);
  struct tm stTm;
  struct stat stSb;
  uint32 u32Try = 0u;
  FILE *pstFp = NULL;
  size_t uWr = 0u;
  int iCloseRc = 0;
  int iRc = DM_SUCCESS;

  if ((NULL == pstImg) || (NULL == pstImg->pu8Rgba))
  {
    return DM_INVALID;
  }
  memset(&stPng, 0, sizeof(stPng));
  memset(&stTm, 0, sizeof(stTm));
  yw__expand_save_dir(pcSaveDir, acDir, sizeof(acDir));
  (void)dm_fs_mkdir_p(acDir, 0755);

  iRc = yw_lnx_png_encode_mem(pstImg, &stPng);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  (void)localtime_r(&tNow, &stTm);
  acFile[0] = '\0';
  for (u32Try = 0u; u32Try < 100u; u32Try++)
  {
    if (0u == u32Try)
    {
      (void)snprintf(acFile, sizeof(acFile), "%s/一苇截图 %04d-%02d-%02d %02d.%02d.%02d.png",
                     acDir, stTm.tm_year + 1900, stTm.tm_mon + 1, stTm.tm_mday, stTm.tm_hour,
                     stTm.tm_min, stTm.tm_sec);
    }
    else
    {
      (void)snprintf(acFile, sizeof(acFile), "%s/一苇截图 %04d-%02d-%02d %02d.%02d.%02d (%u).png",
                     acDir, stTm.tm_year + 1900, stTm.tm_mon + 1, stTm.tm_mday, stTm.tm_hour,
                     stTm.tm_min, stTm.tm_sec, (unsigned int)u32Try);
    }
    if (0 != stat(acFile, &stSb))
    {
      break;
    }
  }
  pstFp = fopen(acFile, "wb");
  if (NULL == pstFp)
  {
    yw_lnx_buf_free(&stPng);
    return DM_IO;
  }
  uWr = fwrite(stPng.pu8Data, 1u, stPng.uLen, pstFp);
  iCloseRc = fclose(pstFp);
  if ((uWr != stPng.uLen) || (0 != iCloseRc))
  {
    yw_lnx_buf_free(&stPng);
    return DM_IO;
  }
  yw_lnx_buf_free(&stPng);
  if ((NULL != pcOutPath) && (uOutCap > 0u))
  {
    (void)snprintf(pcOutPath, uOutCap, "%s", acFile);
  }
  return DM_SUCCESS;
}

static int yw__png_decode_inner(png_structp pstPng, png_infop pstInfo, FILE *pstFp,
                                yw_lnx_img_st *pstOut, png_bytep **pppu8RowsOut)
{
  png_uint_32 u32W = 0u;
  png_uint_32 u32H = 0u;
  int iBitDepth = 0;
  int iColorType = 0;
  png_bytep *ppu8Rows = NULL;
  uint32 u32Y = 0u;
  int iRc = DM_SUCCESS;

  if (0 != setjmp(png_jmpbuf(pstPng)))
  {
    return DM_IO;
  }
  png_init_io(pstPng, pstFp);
  png_read_info(pstPng, pstInfo);
  png_get_IHDR(pstPng, pstInfo, &u32W, &u32H, &iBitDepth, &iColorType, NULL, NULL, NULL);
  if (16 == iBitDepth)
  {
    png_set_strip_16(pstPng);
  }
  if (PNG_COLOR_TYPE_PALETTE == iColorType)
  {
    png_set_palette_to_rgb(pstPng);
  }
  if ((PNG_COLOR_TYPE_GRAY == iColorType) && (iBitDepth < 8))
  {
    png_set_expand_gray_1_2_4_to_8(pstPng);
  }
  if (0u != png_get_valid(pstPng, pstInfo, PNG_INFO_tRNS))
  {
    png_set_tRNS_to_alpha(pstPng);
  }
  if ((PNG_COLOR_TYPE_RGB == iColorType) || (PNG_COLOR_TYPE_GRAY == iColorType) ||
      (PNG_COLOR_TYPE_PALETTE == iColorType))
  {
    png_set_filler(pstPng, 0xFFu, PNG_FILLER_AFTER);
  }
  if ((PNG_COLOR_TYPE_GRAY == iColorType) || (PNG_COLOR_TYPE_GRAY_ALPHA == iColorType))
  {
    png_set_gray_to_rgb(pstPng);
  }
  png_read_update_info(pstPng, pstInfo);

  iRc = yw_lnx_img_alloc((uint32)u32W, (uint32)u32H, pstOut);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  ppu8Rows = (png_bytep *)dm_calloc_tag(u32H, sizeof(png_bytep), YW_MEM_TAG_CAP);
  if (NULL == ppu8Rows)
  {
    yw_lnx_img_free(pstOut);
    return DM_ALLOC;
  }
  *pppu8RowsOut = ppu8Rows;
  for (u32Y = 0u; u32Y < (uint32)u32H; u32Y++)
  {
    ppu8Rows[u32Y] = pstOut->pu8Rgba + ((size_t)u32Y * pstOut->u32Stride);
  }
  png_read_image(pstPng, ppu8Rows);
  png_read_end(pstPng, NULL);
  return DM_SUCCESS;
}

int yw_lnx_png_load_file(dm_in const char *pcPath, dm_out yw_lnx_img_st *pstOut)
{
  FILE *pstFp = NULL;
  uint8 au8Sig[8];
  png_structp pstPng = NULL;
  png_infop pstInfo = NULL;
  png_bytep *ppu8Rows = NULL;
  int iRc = DM_SUCCESS;

  if ((NULL == pcPath) || ('\0' == pcPath[0]) || (NULL == pstOut))
  {
    return DM_INVALID;
  }
  memset(pstOut, 0, sizeof(*pstOut));
  pstFp = fopen(pcPath, "rb");
  if (NULL == pstFp)
  {
    return DM_IO;
  }
  if ((8u != fread(au8Sig, 1u, 8u, pstFp)) || (0 != png_sig_cmp(au8Sig, 0u, 8u)) ||
      (0 != fseek(pstFp, 0L, SEEK_SET)))
  {
    (void)fclose(pstFp);
    return DM_INVALID;
  }
  pstPng = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
  if (NULL == pstPng)
  {
    (void)fclose(pstFp);
    return DM_ALLOC;
  }
  pstInfo = png_create_info_struct(pstPng);
  if (NULL == pstInfo)
  {
    png_destroy_read_struct(&pstPng, NULL, NULL);
    (void)fclose(pstFp);
    return DM_ALLOC;
  }
  iRc = yw__png_decode_inner(pstPng, pstInfo, pstFp, pstOut, &ppu8Rows);
  if (NULL != ppu8Rows)
  {
    dm_free_tag((void *)ppu8Rows);
    ppu8Rows = NULL;
  }
  png_destroy_read_struct(&pstPng, &pstInfo, NULL);
  (void)fclose(pstFp);
  if (DM_SUCCESS != iRc)
  {
    yw_lnx_img_free(pstOut);
  }
  return iRc;
}

int yw_lnx_clip_set_png(dm_in const yw_lnx_img_st *pstImg)
{
  GdkDisplay *pstDpy = NULL;
  GdkClipboard *pstClip = NULL;
  yw_lnx_buf_st stPng;
  GBytes *pstBytes = NULL;
  GdkContentProvider *pstProv = NULL;
  int iRc = DM_SUCCESS;

  if ((NULL == pstImg) || (NULL == pstImg->pu8Rgba))
  {
    return DM_INVALID;
  }
  pstDpy = gdk_display_get_default();
  if (NULL == pstDpy)
  {
    return DM_IO;
  }
  memset(&stPng, 0, sizeof(stPng));
  iRc = yw_lnx_png_encode_mem(pstImg, &stPng);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  pstBytes = g_bytes_new(stPng.pu8Data, stPng.uLen);
  yw_lnx_buf_free(&stPng);
  if (NULL == pstBytes)
  {
    return DM_ALLOC;
  }
  pstProv = gdk_content_provider_new_for_bytes("image/png", pstBytes);
  g_bytes_unref(pstBytes);
  if (NULL == pstProv)
  {
    return DM_ALLOC;
  }
  pstClip = gdk_display_get_clipboard(pstDpy);
  (void)gdk_clipboard_set_content(pstClip, pstProv);
  g_object_unref(pstProv);
  return DM_SUCCESS;
}

int yw_lnx_clip_set_text(dm_in const char *pcUtf8)
{
  GdkDisplay *pstDpy = NULL;
  GdkClipboard *pstClip = NULL;

  if (NULL == pcUtf8)
  {
    return DM_INVALID;
  }
  pstDpy = gdk_display_get_default();
  if (NULL == pstDpy)
  {
    return DM_IO;
  }
  pstClip = gdk_display_get_clipboard(pstDpy);
  gdk_clipboard_set_text(pstClip, pcUtf8);
  return DM_SUCCESS;
}
