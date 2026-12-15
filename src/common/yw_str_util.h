/**
 ******************************************************************************
 * @file    yw_str_util.h
 * @brief   有界 C 字符串拷贝与追加公共内联辅助。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_STR_UTIL_H
#define YW_STR_UTIL_H

#include <stddef.h>
#include <string.h>
#include <dm.h>

#ifdef __cplusplus
extern "C"
{
#endif

static inline void yw_str_copy(dm_out char *pcDst, dm_in size_t uCap, dm_in const char *pcSrc)
{
  size_t uLen = 0u;

  if ((NULL == pcDst) || (0u == uCap))
  {
    return;
  }
  if (NULL == pcSrc)
  {
    pcDst[0] = '\0';
    return;
  }
  uLen = strlen(pcSrc);
  if (uLen >= uCap)
  {
    uLen = uCap - 1u;
  }
  if (uLen > 0u)
  {
    memcpy(pcDst, pcSrc, uLen);
  }
  pcDst[uLen] = '\0';
  return;
}

static inline int yw_str_copy_exact(dm_out char *pcDst, dm_in size_t uCap, dm_in const char *pcSrc)
{
  size_t uLen = 0u;

  if ((NULL == pcDst) || (0u == uCap))
  {
    return DM_INVALID;
  }
  if (NULL == pcSrc)
  {
    pcDst[0] = '\0';
    return DM_SUCCESS;
  }
  uLen = strlen(pcSrc);
  if (uLen >= uCap)
  {
    return DM_RANGE;
  }
  memcpy(pcDst, pcSrc, uLen + 1u);
  return DM_SUCCESS;
}

static inline void yw_str_append(dm_io char *pcDst, dm_in size_t uCap, dm_in const char *pcAdd)
{
  size_t uCur = 0u;
  size_t uAdd = 0u;

  if ((NULL == pcDst) || (0u == uCap) || (NULL == pcAdd) || ('\0' == pcAdd[0]))
  {
    return;
  }
  uCur = strlen(pcDst);
  if ((uCur + 1u) >= uCap)
  {
    return;
  }
  uAdd = strlen(pcAdd);
  if (uAdd >= (uCap - uCur))
  {
    uAdd = (uCap - uCur) - 1u;
  }
  if (uAdd > 0u)
  {
    memcpy(pcDst + uCur, pcAdd, uAdd);
  }
  pcDst[uCur + uAdd] = '\0';
  return;
}

#ifdef __cplusplus
}
#endif

#endif /* YW_STR_UTIL_H */
