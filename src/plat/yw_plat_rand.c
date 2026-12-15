/**
 ******************************************************************************
 * @file    yw_plat_rand.c
 * @brief   基于 DM 核心 dm_random / dm_mem_zeroize 的跨平台 CSPRNG 与防优化擦零实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.plat.rand"
#include "yw_plat_rand.h"
#include <dm.h>
#include <dm/mem.h>

#include <string.h> /* memset */

#define YW__RAND_CHUNK_MAX ((size_t)0x40000000u)

void yw_plat_secure_zero(dm_io void *pvBuf, dm_in size_t uLen)
{
  dm_mem_zeroize(pvBuf, uLen);
  return;
}

int yw_plat_rand_bytes(dm_out uint8 *pu8Out, dm_in size_t uLen)
{
  size_t uOff = 0u;

  if ((NULL == pu8Out) || (0u == uLen))
  {
    return DM_INVALID;
  }
  while (uOff < uLen)
  {
    size_t uStep = uLen - uOff;
    dm_random_st stReq;

    if (uStep > YW__RAND_CHUNK_MAX)
    {
      uStep = YW__RAND_CHUNK_MAX;
    }
    memset(&stReq, 0, sizeof(stReq));
    if (0 != dm_random(NULL, &stReq, pu8Out + uOff, uStep, 0u, NULL))
    {
      dm_mem_zeroize(pu8Out, uLen);
      return DM_IO;
    }
    uOff += uStep;
  }
  return DM_SUCCESS;
}

int yw_plat_rand_token_hex(dm_out char *pcHexOut, dm_in size_t uCap)
{
  static const char s_acHex[] = "0123456789abcdef";
  uint8 au8Raw[YW_PLAT_TOKEN_BYTES];
  int iRc = DM_SUCCESS;
  size_t uI = 0u;

  if ((NULL == pcHexOut) || (uCap < YW_PLAT_TOKEN_HEX_BUF))
  {
    return DM_INVALID;
  }
  memset(au8Raw, 0, sizeof(au8Raw));
  iRc = yw_plat_rand_bytes(au8Raw, sizeof(au8Raw));
  if (DM_SUCCESS != iRc)
  {
    yw_plat_secure_zero(au8Raw, sizeof(au8Raw));
    return iRc;
  }
  for (uI = 0u; uI < sizeof(au8Raw); uI++)
  {
    uint32 u32Byte = (uint32)au8Raw[uI];
    pcHexOut[uI * 2u] = s_acHex[(u32Byte >> 4u) & 0x0Fu];
    pcHexOut[uI * 2u + 1u] = s_acHex[u32Byte & 0x0Fu];
  }
  pcHexOut[sizeof(au8Raw) * 2u] = '\0';
  yw_plat_secure_zero(au8Raw, sizeof(au8Raw));
  return DM_SUCCESS;
}
