/**
 ******************************************************************************
 * @file    yw_stitch.h
 * @brief   纯 C11 长截屏分块条带拼接引擎（1024px 条带链、48M px 预算、抗纯色顶/底栏）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_STITCH_H
#define YW_STITCH_H

#include <dm/type.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

#ifndef YW_MEM_TAG_CAP
#define YW_MEM_TAG_CAP 447
#endif

#define YW_STITCH_STRIPE_H 1024u
#define YW_STITCH_MAX_STRIPES 20u
#define YW_STITCH_MAX_HEIGHT 20000u
#define YW_STITCH_MAX_PIXELS 48000000ULL

typedef enum yw_stitch_step
{
  YW_STITCH_FIRST = 0,
  YW_STITCH_SAME = 1,
  YW_STITCH_ADDED = 2,
  YW_STITCH_ABOVE = 3,
  YW_STITCH_LOST = 4,
  YW_STITCH_FULL = 5
} yw_stitch_step_et;

typedef struct yw_stitch_frame
{
  const uint8 *pu8Rgba;
  uint32 u32Width;
  uint32 u32Height;
  uint32 u32Stride;
} yw_stitch_frame_st;

typedef struct yw_stitch_info
{
  uint32 u32Width;
  uint32 u32TotalHeight;
  uint32 u32MaxAllowedHeight;
  uint32 u32HeaderH;
  uint32 u32FooterH;
  uint32 u32ColL;
  uint32 u32ColR;
  uint32 u32LastDelta;
  uint32 u32StripeCount;
  bool_t bNarrowed;
} yw_stitch_info_st;

typedef struct yw_stitch yw_stitch_t;

typedef int (*yw_stitch_row_cb)(dm_in uint32 u32RowY, dm_in const uint8 *pu8RgbaRow,
                                dm_in uint32 u32Width, dm_io void *pvUser);

int yw_stitch_create(dm_out yw_stitch_t **ppstOut);
void yw_stitch_destroy(dm_io yw_stitch_t *pstSt);
yw_stitch_step_et yw_stitch_add_frame(dm_io yw_stitch_t *pstSt,
                                      dm_in const yw_stitch_frame_st *pstFrame,
                                      dm_out uint32 *pu32DeltaOut);
void yw_stitch_get_info(dm_in const yw_stitch_t *pstSt, dm_out yw_stitch_info_st *pstOut);
int yw_stitch_export_rows(dm_in const yw_stitch_t *pstSt, dm_in yw_stitch_row_cb pfRow,
                          dm_io void *pvUser);
int yw_stitch_export_tail(dm_in const yw_stitch_t *pstSt, dm_in uint32 u32MaxRows,
                          dm_in yw_stitch_row_cb pfRow, dm_io void *pvUser);

#ifdef __cplusplus
}
#endif

#endif /* YW_STITCH_H */
