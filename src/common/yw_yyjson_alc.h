/**
 ******************************************************************************
 * @file    yw_yyjson_alc.h
 * @brief   yyjson SLUB 业务标签分配器公共内联辅助（复用于配置、热词、更新与远端 ASR）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_YYJSON_ALC_H
#define YW_YYJSON_ALC_H

#include <dm.h>
#include <dm/mem.h>
#include <yyjson.h>

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C"
{
#endif

static inline void *yw__yyjson_slub_malloc(dm_io void *pvCtx, dm_in size_t uSize)
{
  int iTag = (int)(intptr_t)pvCtx;
  return dm_malloc_tag(uSize, iTag);
}

static inline void *yw__yyjson_slub_realloc(dm_io void *pvCtx, dm_io void *pvPtr,
                                            dm_in size_t uOldSize, dm_in size_t uSize)
{
  int iTag = (int)(intptr_t)pvCtx;

  (void)uOldSize;
  if (NULL == pvPtr)
  {
    return dm_malloc_tag(uSize, iTag);
  }
  return dm_realloc_tag(pvPtr, uSize);
}

static inline void yw__yyjson_slub_free(dm_io void *pvCtx, dm_io void *pvPtr)
{
  (void)pvCtx;
  dm_free_tag(pvPtr);
  return;
}

static inline void yw_yyjson_alc_init(dm_out yyjson_alc *pstAlc, dm_in int iMemTag)
{
  if (NULL == pstAlc)
  {
    return;
  }
  memset(pstAlc, 0, sizeof(*pstAlc));
  pstAlc->malloc = yw__yyjson_slub_malloc;
  pstAlc->realloc = yw__yyjson_slub_realloc;
  pstAlc->free = yw__yyjson_slub_free;
  pstAlc->ctx = (void *)(intptr_t)iMemTag;
  return;
}

#ifdef __cplusplus
}
#endif

#endif /* YW_YYJSON_ALC_H */
