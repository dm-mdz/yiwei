/**
 ******************************************************************************
 * @file    yw_plat_http_common.c
 * @brief   跨平台 HTTPS URL 严格校验、端口验证、防 CRLF 注入与域名白名单匹配辅助。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.plat.http"
#include "yw_plat_http_common.h"
#include "../proto/yw_err.h"
#include <dm.h>

#include <string.h> /* memcpy / memset / strncmp / strlen */

static char yw__ascii_lower(dm_in char cCh)
{
  if ((cCh >= 'A') && (cCh <= 'Z'))
  {
    return (char)(cCh + ('a' - 'A'));
  }
  return cCh;
}

static int yw__host_eq_nocase(dm_in const char *pcA, dm_in size_t uLenA, dm_in const char *pcB)
{
  size_t uLenB = 0u;
  size_t uI = 0u;

  if ((NULL == pcA) || (NULL == pcB))
  {
    return 0;
  }
  uLenB = strlen(pcB);
  if (uLenA != uLenB)
  {
    return 0;
  }
  for (uI = 0u; uI < uLenA; uI++)
  {
    if (yw__ascii_lower(pcA[uI]) != yw__ascii_lower(pcB[uI]))
    {
      return 0;
    }
  }
  return 1;
}

static int yw__port_valid(dm_in const char *pcPort, dm_in const char *pcEnd)
{
  uint32 u32Port = 0u;
  const char *pcP = pcPort;

  if ((pcEnd <= pcPort) || ((size_t)(pcEnd - pcPort) > 5u))
  {
    return 0;
  }
  for (pcP = pcPort; pcP < pcEnd; pcP++)
  {
    if ((*pcP < '0') || (*pcP > '9'))
    {
      return 0;
    }
    u32Port = (u32Port * 10u) + (uint32)(*pcP - '0');
  }
  return ((u32Port >= 1u) && (u32Port <= 65535u)) ? 1 : 0;
}

int yw_plat_http_check_header_val(dm_in const char *pcVal)
{
  const uint8 *pu8P = NULL;

  if (NULL == pcVal)
  {
    return DM_SUCCESS;
  }
  for (pu8P = (const uint8 *)pcVal; 0u != *pu8P; pu8P++)
  {
    if ((*pu8P < 0x20u) || (0x7Fu == *pu8P))
    {
      return DM_INVALID;
    }
  }
  return DM_SUCCESS;
}

int yw_plat_http_check_url(dm_in const char *pcUrl, dm_in const char *const *ppcAllowHost,
                           dm_in uint32 u32AllowHostCnt)
{
  const uint8 *pu8Scan = NULL;
  const char *pcHost = NULL;
  const char *pcAuthEnd = NULL;
  const char *pcColon = NULL;
  const char *pcHostEnd = NULL;
  size_t uHostLen = 0u;
  uint32 u32I = 0u;

  if ((NULL == pcUrl) || ('\0' == pcUrl[0]))
  {
    return DM_INVALID;
  }
  /* 整串 URL 严禁出现 \r/\n 及任意 ASCII 控制字符或空白 */
  for (pu8Scan = (const uint8 *)pcUrl; 0u != *pu8Scan; pu8Scan++)
  {
    if ((*pu8Scan <= 0x20u) || (0x7Fu == *pu8Scan))
    {
      return YW_ERR_MODEL_HOST_DENY;
    }
  }
  /* 严格要求 https:// 协议头（区分不安全的 http://） */
  if (0 != strncmp(pcUrl, "https://", 8u))
  {
    return YW_ERR_NON_HTTPS;
  }

  /* 完整扫描整个 authority（直至 \0 / '/' / '?' / '#'），严禁 ':' 提前截断绕过 */
  pcHost = pcUrl + 8u;
  pcAuthEnd = pcHost;
  while (('\0' != *pcAuthEnd) && ('/' != *pcAuthEnd) && ('?' != *pcAuthEnd) && ('#' != *pcAuthEnd))
  {
    if (('@' == *pcAuthEnd) || ('\\' == *pcAuthEnd) || ('[' == *pcAuthEnd) || (']' == *pcAuthEnd))
    {
      return YW_ERR_MODEL_HOST_DENY;
    }
    if (':' == *pcAuthEnd)
    {
      if (NULL != pcColon)
      {
        return YW_ERR_MODEL_HOST_DENY;
      }
      pcColon = pcAuthEnd;
    }
    pcAuthEnd++;
  }

  pcHostEnd = (NULL != pcColon) ? pcColon : pcAuthEnd;
  uHostLen = (size_t)(pcHostEnd - pcHost);
  if ((0u == uHostLen) || (uHostLen > 253u))
  {
    return YW_ERR_MODEL_HOST_DENY;
  }
  if ((NULL != pcColon) && (!yw__port_valid(pcColon + 1, pcAuthEnd)))
  {
    return YW_ERR_MODEL_HOST_DENY;
  }
  if ((NULL == ppcAllowHost) || (0u == u32AllowHostCnt))
  {
    return DM_SUCCESS;
  }
  for (u32I = 0u; u32I < u32AllowHostCnt; u32I++)
  {
    if (yw__host_eq_nocase(pcHost, uHostLen, ppcAllowHost[u32I]))
    {
      return DM_SUCCESS;
    }
  }
  return YW_ERR_MODEL_HOST_DENY;
}

static int yw__host_chars_valid(dm_in const char *pcHost, dm_in size_t uLen)
{
  size_t uI = 0u;

  if ((NULL == pcHost) || (0u == uLen) || (uLen > 253u))
  {
    return 0;
  }
  if (('.' == pcHost[0]) || ('-' == pcHost[0]) || ('.' == pcHost[uLen - 1u]) ||
      ('-' == pcHost[uLen - 1u]))
  {
    return 0;
  }
  for (uI = 0u; uI < uLen; uI++)
  {
    char cCh = pcHost[uI];
    int iOk = (((cCh >= 'a') && (cCh <= 'z')) || ((cCh >= 'A') && (cCh <= 'Z')) ||
               ((cCh >= '0') && (cCh <= '9')) || ('.' == cCh) || ('-' == cCh))
                  ? 1
                  : 0;
    if (0 == iOk)
    {
      return 0;
    }
    if (('.' == cCh) && (uI > 0u) && ('.' == pcHost[uI - 1u]))
    {
      return 0;
    }
  }
  return 1;
}

static int yw__parse_ipv4_strict(dm_in const char *pcHost, dm_in size_t uLen,
                                 dm_out uint8 au8Oct[4])
{
  uint32 u32Part = 0u;
  size_t uI = 0u;
  size_t uSegStart = 0u;

  for (uI = 0u; uI <= uLen; uI++)
  {
    if ((uI == uLen) || ('.' == pcHost[uI]))
    {
      size_t uSegLen = uI - uSegStart;
      uint32 u32Val = 0u;
      size_t uJ = 0u;

      if ((u32Part >= 4u) || (0u == uSegLen) || (uSegLen > 3u))
      {
        return 0;
      }
      if ((uSegLen > 1u) && ('0' == pcHost[uSegStart]))
      {
        return 0;
      }
      for (uJ = uSegStart; uJ < uI; uJ++)
      {
        if ((pcHost[uJ] < '0') || (pcHost[uJ] > '9'))
        {
          return 0;
        }
        u32Val = (u32Val * 10u) + (uint32)(pcHost[uJ] - '0');
      }
      if (u32Val > 255u)
      {
        return 0;
      }
      au8Oct[u32Part++] = (uint8)u32Val;
      uSegStart = uI + 1u;
    }
  }
  return (4u == u32Part) ? 1 : 0;
}

static int yw__host_is_lan_or_loopback(dm_in const char *pcHost, dm_in size_t uLen)
{
  uint8 au8Oct[4] = {0};

  if (0 != yw__host_eq_nocase(pcHost, uLen, "localhost"))
  {
    return 1;
  }
  if (0 != yw__parse_ipv4_strict(pcHost, uLen, au8Oct))
  {
    if ((127u == au8Oct[0]) || (10u == au8Oct[0]))
    {
      return 1;
    }
    if ((192u == au8Oct[0]) && (168u == au8Oct[1]))
    {
      return 1;
    }
    if ((172u == au8Oct[0]) && (au8Oct[1] >= 16u) && (au8Oct[1] <= 31u))
    {
      return 1;
    }
    return 0;
  }
  /* 严格 *.local (mDNS) */
  if ((uLen > 6u) && ('.' != pcHost[uLen - 7u]) &&
      (0 != yw__host_eq_nocase(pcHost + (uLen - 6u), 6u, ".local")))
  {
    return 1;
  }
  return 0;
}

int yw_plat_http_check_asr_url(dm_in const char *pcUrl)
{
  const uint8 *pu8Scan = NULL;
  const char *pcHost = NULL;
  const char *pcAuthEnd = NULL;
  const char *pcColon = NULL;
  const char *pcHostEnd = NULL;
  size_t uHostLen = 0u;
  bool_t bIsHttps = DM_FALSE;

  if ((NULL == pcUrl) || ('\0' == pcUrl[0]))
  {
    return DM_INVALID;
  }
  for (pu8Scan = (const uint8 *)pcUrl; 0u != *pu8Scan; pu8Scan++)
  {
    if ((*pu8Scan <= 0x20u) || (0x7Fu == *pu8Scan))
    {
      return YW_ERR_MODEL_HOST_DENY;
    }
  }
  if (0 == strncmp(pcUrl, "https://", 8u))
  {
    bIsHttps = DM_TRUE;
    pcHost = pcUrl + 8u;
  }
  else if (0 == strncmp(pcUrl, "http://", 7u))
  {
    bIsHttps = DM_FALSE;
    pcHost = pcUrl + 7u;
  }
  else
  {
    return YW_ERR_NON_HTTPS;
  }

  pcAuthEnd = pcHost;
  while (('\0' != *pcAuthEnd) && ('/' != *pcAuthEnd) && ('?' != *pcAuthEnd) && ('#' != *pcAuthEnd))
  {
    if (('@' == *pcAuthEnd) || ('\\' == *pcAuthEnd) || ('[' == *pcAuthEnd) || (']' == *pcAuthEnd))
    {
      return YW_ERR_MODEL_HOST_DENY;
    }
    if (':' == *pcAuthEnd)
    {
      if (NULL != pcColon)
      {
        return YW_ERR_MODEL_HOST_DENY;
      }
      pcColon = pcAuthEnd;
    }
    pcAuthEnd++;
  }

  pcHostEnd = (NULL != pcColon) ? pcColon : pcAuthEnd;
  uHostLen = (size_t)(pcHostEnd - pcHost);
  if (0 == yw__host_chars_valid(pcHost, uHostLen))
  {
    return YW_ERR_MODEL_HOST_DENY;
  }
  if ((NULL != pcColon) && (0 == yw__port_valid(pcColon + 1, pcAuthEnd)))
  {
    return YW_ERR_MODEL_HOST_DENY;
  }
  if (DM_TRUE == bIsHttps)
  {
    return DM_SUCCESS;
  }
  return (0 != yw__host_is_lan_or_loopback(pcHost, uHostLen)) ? DM_SUCCESS : YW_ERR_NON_HTTPS;
}

bool_t yw_plat_http_is_redirect(dm_in int32 i32Status)
{
  return ((301 == i32Status) || (302 == i32Status) || (303 == i32Status) || (307 == i32Status) ||
          (308 == i32Status))
             ? DM_TRUE
             : DM_FALSE;
}

int yw_plat_http_buf_append(dm_io char *pcBuf, dm_in size_t uCap, dm_io size_t *puOff,
                            dm_in const void *pvData, dm_in size_t uLen)
{
  if ((NULL == pcBuf) || (NULL == puOff) || (0u == uCap) || ((uLen > 0u) && (NULL == pvData)))
  {
    return DM_INVALID;
  }
  if ((uLen >= uCap) || (*puOff > (uCap - 1u - uLen)))
  {
    return DM_OVERFLOW;
  }
  if (uLen > 0u)
  {
    memcpy(pcBuf + *puOff, pvData, uLen);
    *puOff += uLen;
  }
  pcBuf[*puOff] = '\0';
  return DM_SUCCESS;
}

int yw_plat_http_prep_download(dm_in const yw_http_dl_opt_st *pstOpt)
{
  if ((NULL == pstOpt) || (NULL == pstOpt->pcUrl) || (NULL == pstOpt->pcDestPartPath) ||
      ('\0' == pstOpt->pcDestPartPath[0]) || (NULL == pstOpt->ppcAllowHost) ||
      (0u == pstOpt->u32AllowHostCnt))
  {
    return DM_INVALID;
  }
  return yw_plat_http_check_url(pstOpt->pcUrl, pstOpt->ppcAllowHost, pstOpt->u32AllowHostCnt);
}

int yw_plat_http_prep_get(dm_in const yw_http_get_opt_st *pstOpt, dm_out uint8 *pu8RespOut,
                          dm_in size_t uRespCap, dm_out yw_http_resp_meta_st *pstMetaOut)
{
  if ((NULL == pstOpt) || (NULL == pstOpt->pcUrl) || (NULL == pu8RespOut) || (0u == uRespCap))
  {
    return DM_INVALID;
  }
  pu8RespOut[0] = 0u;
  if (NULL != pstMetaOut)
  {
    memset(pstMetaOut, 0, sizeof(*pstMetaOut));
  }
  if (DM_SUCCESS != yw_plat_http_check_header_val(pstOpt->pcIfNoneMatch))
  {
    return DM_INVALID;
  }
  return yw_plat_http_check_url(pstOpt->pcUrl, pstOpt->ppcAllowHost, pstOpt->u32AllowHostCnt);
}

int yw_plat_http_prep_post_multipart(dm_in const yw_http_mp_opt_st *pstOpt, dm_out char *pcRespOut,
                                     dm_in size_t uRespCap, dm_out int32 *pi32HttpStatus,
                                     dm_out uint32 *pu32ConnToMs, dm_out uint32 *pu32ReqToMs)
{
  uint32 u32ReqTo = 0u;
  uint32 u32ConnTo = 0u;
  int iRc = DM_SUCCESS;

  if ((NULL == pstOpt) || (NULL == pstOpt->pcUrl) || (NULL == pstOpt->pcContentType) ||
      ('\0' == pstOpt->pcContentType[0]) || (NULL == pcRespOut) || (0u == uRespCap) ||
      ((pstOpt->uBodyLen > 0u) && (NULL == pstOpt->pvBody)))
  {
    return DM_INVALID;
  }
  pcRespOut[0] = '\0';
  if (NULL != pi32HttpStatus)
  {
    *pi32HttpStatus = 0;
  }
  if ((DM_SUCCESS != yw_plat_http_check_header_val(pstOpt->pcBearerAuth)) ||
      (DM_SUCCESS != yw_plat_http_check_header_val(pstOpt->pcContentType)))
  {
    return DM_INVALID;
  }
  iRc = yw_plat_http_check_asr_url(pstOpt->pcUrl);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  u32ReqTo =
      (0u == pstOpt->u32TimeoutMs) ? YW_PLAT_HTTP_MP_TIMEOUT_DEFAULT_MS : pstOpt->u32TimeoutMs;
  u32ConnTo = (0u == pstOpt->u32ConnectTimeoutMs) ? YW_PLAT_HTTP_CONNECT_TIMEOUT_DEFAULT_MS
                                                  : pstOpt->u32ConnectTimeoutMs;
  if (u32ConnTo > u32ReqTo)
  {
    u32ConnTo = u32ReqTo;
  }
  if (NULL != pu32ConnToMs)
  {
    *pu32ConnToMs = u32ConnTo;
  }
  if (NULL != pu32ReqToMs)
  {
    *pu32ReqToMs = u32ReqTo;
  }
  return DM_SUCCESS;
}

int yw_plat_http_get(dm_in const yw_http_get_opt_st *pstOpt, dm_out char *pcRespOut,
                     dm_in size_t uRespCap, dm_out int32 *pi32HttpStatus)
{
  yw_http_resp_meta_st stMeta;
  int iRc = DM_SUCCESS;

  memset(&stMeta, 0, sizeof(stMeta));
  iRc = yw_plat_http_get_ex(pstOpt, (uint8 *)pcRespOut, uRespCap, &stMeta);
  if (NULL != pi32HttpStatus)
  {
    *pi32HttpStatus = stMeta.i32HttpStatus;
  }
  return iRc;
}
