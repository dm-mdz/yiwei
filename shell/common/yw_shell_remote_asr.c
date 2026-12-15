/**
 ******************************************************************************
 * @file    yw_shell_remote_asr.c
 * @brief   三端外壳共用远端 OpenAI 兼容 ASR 配置校验、规范化 Origin 与 JSON 编解码实现（纯 C11）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_shell_remote_asr.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define YW__SRASR_JSON_MAX_DEPTH 16

typedef struct yw_srasr_jcur
{
  const char *pcPos;
  const char *pcEnd;
} yw_srasr_jcur_st;

static void yw__srasr_secure_zero(dm_io void *pvBuf, dm_in size_t uLen)
{
  volatile uint8 *pu8P = (volatile uint8 *)pvBuf;
  size_t uI = 0u;

  if (NULL == pu8P)
  {
    return;
  }
  for (uI = 0u; uI < uLen; uI++)
  {
    pu8P[uI] = 0u;
  }
}

static void yw__srasr_set_err(dm_out char *pcErr, dm_in size_t uErrCap, dm_in const char *pcMsg)
{
  size_t uLen = 0u;

  if ((NULL == pcErr) || (0u == uErrCap))
  {
    return;
  }
  if (NULL == pcMsg)
  {
    pcErr[0] = '\0';
    return;
  }
  uLen = strlen(pcMsg);
  if (uLen >= uErrCap)
  {
    uLen = uErrCap - 1u;
  }
  memcpy(pcErr, pcMsg, uLen);
  pcErr[uLen] = '\0';
}

static char yw__srasr_ascii_lower(dm_in char cCh)
{
  return ((cCh >= 'A') && (cCh <= 'Z')) ? (char)(cCh + ('a' - 'A')) : cCh;
}

static int yw__srasr_host_eq_nocase(dm_in const char *pcA, dm_in size_t uLenA, dm_in const char *pcB)
{
  size_t uI = 0u;
  size_t uLenB = strlen(pcB);

  if (uLenA != uLenB)
  {
    return 0;
  }
  for (uI = 0u; uI < uLenA; uI++)
  {
    if (yw__srasr_ascii_lower(pcA[uI]) != yw__srasr_ascii_lower(pcB[uI]))
    {
      return 0;
    }
  }
  return 1;
}

static int yw__srasr_host_chars_valid(dm_in const char *pcHost, dm_in size_t uLen)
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
    int bOk = (((cCh >= 'a') && (cCh <= 'z')) || ((cCh >= 'A') && (cCh <= 'Z')) ||
               ((cCh >= '0') && (cCh <= '9')) || ('.' == cCh) || ('-' == cCh))
                  ? 1
                  : 0;
    if ((0 == bOk) || (('.' == cCh) && (uI > 0u) && ('.' == pcHost[uI - 1u])))
    {
      return 0;
    }
  }
  return 1;
}

static int yw__srasr_ipv6_chars_valid(dm_in const char *pcInner, dm_in size_t uLen)
{
  size_t uI = 0u;
  int bHasColon = 0;

  if ((NULL == pcInner) || (uLen < 2u) || (uLen > 251u))
  {
    return 0;
  }
  for (uI = 0u; uI < uLen; uI++)
  {
    char cCh = pcInner[uI];
    int bOk = (((cCh >= '0') && (cCh <= '9')) || ((cCh >= 'a') && (cCh <= 'f')) ||
               ((cCh >= 'A') && (cCh <= 'F')) || (':' == cCh) || ('.' == cCh))
                  ? 1
                  : 0;
    if (0 == bOk)
    {
      return 0;
    }
    if (':' == cCh)
    {
      bHasColon = 1;
    }
  }
  return bHasColon;
}

static int yw__srasr_port_parse(dm_in const char *pcPort, dm_in const char *pcEnd,
                                dm_out uint16 *pu16Port)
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
  if ((u32Port < 1u) || (u32Port > 65535u))
  {
    return 0;
  }
  if (NULL != pu16Port)
  {
    *pu16Port = (uint16)u32Port;
  }
  return 1;
}

/* 严格 IPv4 解析：拒绝八进制前导零（如 010.8.8.8）与非数字字符 */
static int yw__srasr_parse_ipv4(dm_in const char *pcHost, dm_in size_t uLen,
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
      size_t uJ = 0u;
      uint32 u32Val = 0u;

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

static int yw__srasr_is_lan_host(dm_in const char *pcHost, dm_in size_t uLen)
{
  uint8 au8Oct[4] = {0, 0, 0, 0};

  if (0 != yw__srasr_host_eq_nocase(pcHost, uLen, "localhost"))
  {
    return 1;
  }
  if (0 != yw__srasr_parse_ipv4(pcHost, uLen, au8Oct))
  {
    if ((127u == au8Oct[0]) || (10u == au8Oct[0]) ||
        ((192u == au8Oct[0]) && (168u == au8Oct[1])) ||
        ((172u == au8Oct[0]) && (au8Oct[1] >= 16u) && (au8Oct[1] <= 31u)))
    {
      return 1;
    }
    return 0;
  }
  if ((uLen > 6u) && ('.' != pcHost[uLen - 7u]) &&
      (0 != yw__srasr_host_eq_nocase(pcHost + (uLen - 6u), 6u, ".local")))
  {
    return 1;
  }
  return 0;
}

void yw_shell_remote_asr_cfg_defaults(dm_out yw_shell_remote_asr_cfg_st *pstCfg)
{
  if (NULL == pstCfg)
  {
    return;
  }
  memset(pstCfg, 0, sizeof(*pstCfg));
  pstCfg->bEnabled = 0;
  pstCfg->i32TimeoutMs = YW_SHELL_REMOTE_ASR_DEFAULT_TIMEOUT_MS;
  pstCfg->bFallbackLocal = 1;
}

int32 yw_shell_remote_asr_clamp_timeout_ms(dm_in int32 i32Ms)
{
  if (i32Ms <= 0)
  {
    return YW_SHELL_REMOTE_ASR_DEFAULT_TIMEOUT_MS;
  }
  if (i32Ms < YW_SHELL_REMOTE_ASR_MIN_TIMEOUT_MS)
  {
    return YW_SHELL_REMOTE_ASR_MIN_TIMEOUT_MS;
  }
  if (i32Ms > YW_SHELL_REMOTE_ASR_MAX_TIMEOUT_MS)
  {
    return YW_SHELL_REMOTE_ASR_MAX_TIMEOUT_MS;
  }
  return i32Ms;
}

void yw_shell_remote_asr_sanitize_field(dm_in const char *pcIn, dm_out char *pcOut,
                                        dm_in size_t uCap)
{
  size_t uOut = 0u;
  size_t uI = 0u;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return;
  }
  pcOut[0] = '\0';
  if (NULL == pcIn)
  {
    return;
  }
  for (uI = 0u; ('\0' != pcIn[uI]) && ((uOut + 1u) < uCap); uI++)
  {
    uint8 u8Ch = (uint8)pcIn[uI];
    if (('\r' == (char)u8Ch) || ('\n' == (char)u8Ch))
    {
      pcOut[uOut++] = ' ';
    }
    else if ((u8Ch >= 0x20u) && (0x7Fu != u8Ch))
    {
      pcOut[uOut++] = (char)u8Ch;
    }
  }
  pcOut[uOut] = '\0';
}

int yw_shell_remote_asr_parse_url(dm_in const char *pcUrl,
                                  dm_out yw_shell_remote_asr_origin_st *pstOrig,
                                  dm_out char *pcErrUtf8, dm_in size_t uErrCap)
{
  const uint8 *pu8Scan = NULL;
  const char *pcHost = NULL;
  const char *pcAuthEnd = NULL;
  const char *pcColon = NULL;
  const char *pcHostEnd = NULL;
  size_t uHostLen = 0u;
  size_t uI = 0u;
  int bHttps = 0;
  uint16 u16Port = 0u;

  yw__srasr_set_err(pcErrUtf8, uErrCap, "");
  if ((NULL == pcUrl) || ('\0' == pcUrl[0]))
  {
    yw__srasr_set_err(pcErrUtf8, uErrCap, "请填写远端语音服务接口地址。");
    return 0;
  }
  for (pu8Scan = (const uint8 *)pcUrl; 0u != *pu8Scan; pu8Scan++)
  {
    if ((*pu8Scan <= 0x20u) || (0x7Fu == *pu8Scan))
    {
      yw__srasr_set_err(pcErrUtf8, uErrCap, "接口地址不能包含空格或控制字符。");
      return 0;
    }
  }
  if (0 == strncmp(pcUrl, "https://", 8u))
  {
    bHttps = 1;
    pcHost = pcUrl + 8u;
    u16Port = 443u;
  }
  else if (0 == strncmp(pcUrl, "http://", 7u))
  {
    bHttps = 0;
    pcHost = pcUrl + 7u;
    u16Port = 80u;
  }
  else
  {
    yw__srasr_set_err(pcErrUtf8, uErrCap, "仅支持小写 https:// 或局域网/本机 http:// 协议。");
    return 0;
  }

  pcAuthEnd = pcHost;
  while (('\0' != *pcAuthEnd) && ('/' != *pcAuthEnd) && ('?' != *pcAuthEnd) && ('#' != *pcAuthEnd))
  {
    if (('@' == *pcAuthEnd) || ('\\' == *pcAuthEnd) || ('[' == *pcAuthEnd) || (']' == *pcAuthEnd))
    {
      yw__srasr_set_err(pcErrUtf8, uErrCap, "接口地址主机段包含非法字符（禁止 @ / \\ / [ / ]）。");
      return 0;
    }
    if (':' == *pcAuthEnd)
    {
      if (NULL != pcColon)
      {
        yw__srasr_set_err(pcErrUtf8, uErrCap, "接口地址端口格式无效。");
        return 0;
      }
      pcColon = pcAuthEnd;
    }
    pcAuthEnd++;
  }

  pcHostEnd = (NULL != pcColon) ? pcColon : pcAuthEnd;
  uHostLen = (size_t)(pcHostEnd - pcHost);
  if (0 == yw__srasr_host_chars_valid(pcHost, uHostLen))
  {
    yw__srasr_set_err(pcErrUtf8, uErrCap, "接口地址主机名无效。");
    return 0;
  }
  if ((NULL != pcColon) && (0 == yw__srasr_port_parse(pcColon + 1, pcAuthEnd, &u16Port)))
  {
    yw__srasr_set_err(pcErrUtf8, uErrCap, "接口地址端口号无效（需为 1-65535）。");
    return 0;
  }
  if ((0 == bHttps) && (0 == yw__srasr_is_lan_host(pcHost, uHostLen)))
  {
    yw__srasr_set_err(
        pcErrUtf8, uErrCap,
        "出于安全要求，公网地址必须使用 https://；http:// 仅允许本机或局域网地址"
        "（localhost、127.0.0.1、192.168.*、10.*、172.16-31.*、*.local）。");
    return 0;
  }
  if (NULL != pstOrig)
  {
    memset(pstOrig, 0, sizeof(*pstOrig));
    pstOrig->bHttps = bHttps;
    pstOrig->u16Port = u16Port;
    for (uI = 0u; uI < uHostLen; uI++)
    {
      pstOrig->acHostLow[uI] = yw__srasr_ascii_lower(pcHost[uI]);
    }
    pstOrig->acHostLow[uHostLen] = '\0';
  }
  return 1;
}

int yw_shell_remote_asr_validate_url(dm_in const char *pcUrl, dm_out char *pcErrUtf8,
                                     dm_in size_t uErrCap)
{
  return yw_shell_remote_asr_parse_url(pcUrl, NULL, pcErrUtf8, uErrCap);
}

int yw_shell_remote_asr_validate_api_key(dm_in const char *pcKey, dm_out char *pcErrUtf8,
                                         dm_in size_t uErrCap)
{
  const uint8 *pu8P = NULL;
  size_t uLen = 0u;

  yw__srasr_set_err(pcErrUtf8, uErrCap, "");
  if ((NULL == pcKey) || ('\0' == pcKey[0]))
  {
    return 1;
  }
  uLen = strlen(pcKey);
  if (uLen >= YW_SHELL_REMOTE_ASR_KEY_MAX)
  {
    yw__srasr_set_err(pcErrUtf8, uErrCap, "API Key 过长（最多 511 字节）。");
    return 0;
  }
  for (pu8P = (const uint8 *)pcKey; 0u != *pu8P; pu8P++)
  {
    if ((*pu8P < 0x20u) || (0x7Fu == *pu8P))
    {
      yw__srasr_set_err(pcErrUtf8, uErrCap, "API Key 不能包含换行或控制字符。");
      return 0;
    }
  }
  return 1;
}

int yw_shell_remote_asr_same_origin(dm_in const char *pcUrlA, dm_in const char *pcUrlB)
{
  yw_shell_remote_asr_origin_st stA;
  yw_shell_remote_asr_origin_st stB;

  if ((0 == yw_shell_remote_asr_parse_url(pcUrlA, &stA, NULL, 0u)) ||
      (0 == yw_shell_remote_asr_parse_url(pcUrlB, &stB, NULL, 0u)))
  {
    return 0;
  }
  return ((stA.bHttps == stB.bHttps) && (stA.u16Port == stB.u16Port) &&
          (0 == strcmp(stA.acHostLow, stB.acHostLow)))
             ? 1
             : 0;
}

int yw_shell_remote_asr_canonical_origin(dm_in const char *pcUrl, dm_out char *pcOut,
                                         dm_in size_t uOutCap)
{
  const uint8 *pu8Scan = NULL;
  const char *pcScheme = NULL;
  const char *pcHost = NULL;
  const char *pcAuthEnd = NULL;
  char acHostLow[260];
  size_t uHostLen = 0u;
  size_t uI = 0u;
  uint16 u16Port = 0u;
  int iWr = 0;

  if ((NULL == pcOut) || (0u == uOutCap))
  {
    return 0;
  }
  pcOut[0] = '\0';
  if ((NULL == pcUrl) || ('\0' == pcUrl[0]))
  {
    return 0;
  }
  for (pu8Scan = (const uint8 *)pcUrl; 0u != *pu8Scan; pu8Scan++)
  {
    if ((*pu8Scan <= 0x20u) || (0x7Fu == *pu8Scan))
    {
      return 0;
    }
  }
  if (0 == strncmp(pcUrl, "https://", 8u))
  {
    pcScheme = "https";
    pcHost = pcUrl + 8u;
    u16Port = 443u;
  }
  else if (0 == strncmp(pcUrl, "http://", 7u))
  {
    pcScheme = "http";
    pcHost = pcUrl + 7u;
    u16Port = 80u;
  }
  else
  {
    return 0;
  }

  pcAuthEnd = pcHost;
  while (('\0' != *pcAuthEnd) && ('/' != *pcAuthEnd) && ('?' != *pcAuthEnd) && ('#' != *pcAuthEnd))
  {
    if (('@' == *pcAuthEnd) || ('\\' == *pcAuthEnd))
    {
      return 0;
    }
    pcAuthEnd++;
  }
  if (pcAuthEnd <= pcHost)
  {
    return 0;
  }

  memset(acHostLow, 0, sizeof(acHostLow));
  if ('[' == pcHost[0])
  {
    const char *pcClose = NULL;
    const char *pcP = NULL;
    size_t uInnerLen = 0u;

    for (pcP = pcHost + 1; pcP < pcAuthEnd; pcP++)
    {
      if (']' == *pcP)
      {
        pcClose = pcP;
        break;
      }
      if ('[' == *pcP)
      {
        return 0;
      }
    }
    if (NULL == pcClose)
    {
      return 0;
    }
    uInnerLen = (size_t)(pcClose - (pcHost + 1));
    if (0 == yw__srasr_ipv6_chars_valid(pcHost + 1, uInnerLen))
    {
      return 0;
    }
    if ((pcClose + 1) < pcAuthEnd)
    {
      if ((':' != pcClose[1]) || (0 == yw__srasr_port_parse(pcClose + 2, pcAuthEnd, &u16Port)))
      {
        return 0;
      }
    }
    uHostLen = uInnerLen + 2u;
    if (uHostLen >= sizeof(acHostLow))
    {
      return 0;
    }
    acHostLow[0] = '[';
    for (uI = 0u; uI < uInnerLen; uI++)
    {
      acHostLow[1u + uI] = yw__srasr_ascii_lower(pcHost[1u + uI]);
    }
    acHostLow[1u + uInnerLen] = ']';
    acHostLow[uHostLen] = '\0';
  }
  else
  {
    const char *pcColon = NULL;
    const char *pcP = NULL;
    const char *pcHostEnd = NULL;

    for (pcP = pcHost; pcP < pcAuthEnd; pcP++)
    {
      if (('[' == *pcP) || (']' == *pcP))
      {
        return 0;
      }
      if (':' == *pcP)
      {
        if (NULL != pcColon)
        {
          return 0;
        }
        pcColon = pcP;
      }
    }
    pcHostEnd = (NULL != pcColon) ? pcColon : pcAuthEnd;
    uHostLen = (size_t)(pcHostEnd - pcHost);
    if (0 == yw__srasr_host_chars_valid(pcHost, uHostLen))
    {
      return 0;
    }
    if ((NULL != pcColon) && (0 == yw__srasr_port_parse(pcColon + 1, pcAuthEnd, &u16Port)))
    {
      return 0;
    }
    for (uI = 0u; uI < uHostLen; uI++)
    {
      acHostLow[uI] = yw__srasr_ascii_lower(pcHost[uI]);
    }
    acHostLow[uHostLen] = '\0';
  }

  iWr = snprintf(pcOut, uOutCap, "%s://%s:%u", pcScheme, acHostLow, (unsigned)u16Port);
  if ((iWr <= 0) || ((size_t)iWr >= uOutCap))
  {
    pcOut[0] = '\0';
    return 0;
  }
  return 1;
}

/* ==================== 严格 JSON 解析与格式化 ==================== */

static void yw__srasr_jcur_skip_ws(dm_io yw_srasr_jcur_st *pstC)
{
  while ((pstC->pcPos < pstC->pcEnd) &&
         ((' ' == *pstC->pcPos) || ('\t' == *pstC->pcPos) || ('\r' == *pstC->pcPos) ||
          ('\n' == *pstC->pcPos)))
  {
    pstC->pcPos++;
  }
}

static int yw__srasr_hex_digit(dm_in char cCh, dm_out uint32 *pu32Out)
{
  if ((cCh >= '0') && (cCh <= '9'))
  {
    *pu32Out = (uint32)(cCh - '0');
    return 1;
  }
  if ((cCh >= 'a') && (cCh <= 'f'))
  {
    *pu32Out = 10u + (uint32)(cCh - 'a');
    return 1;
  }
  if ((cCh >= 'A') && (cCh <= 'F'))
  {
    *pu32Out = 10u + (uint32)(cCh - 'A');
    return 1;
  }
  return 0;
}

static int yw__srasr_parse_hex4(dm_io yw_srasr_jcur_st *pstC, dm_out uint32 *pu32Out)
{
  uint32 u32Val = 0u;
  uint32 u32D = 0u;
  int iI = 0;

  if ((pstC->pcEnd - pstC->pcPos) < 4)
  {
    return 0;
  }
  for (iI = 0; iI < 4; iI++)
  {
    if (0 == yw__srasr_hex_digit(pstC->pcPos[iI], &u32D))
    {
      return 0;
    }
    u32Val = (u32Val << 4u) | u32D;
  }
  pstC->pcPos += 4;
  *pu32Out = u32Val;
  return 1;
}

static void yw__srasr_append_utf8(dm_out char *pcOut, dm_in size_t uCap, dm_io size_t *puOutLen,
                                  dm_in uint32 u32Cp)
{
  uint8 au8Tmp[4];
  size_t uN = 0u;

  if ((NULL == pcOut) || (0u == uCap) || (0u == u32Cp))
  {
    return;
  }
  if (u32Cp <= 0x7Fu)
  {
    au8Tmp[0] = (uint8)u32Cp;
    uN = 1u;
  }
  else if (u32Cp <= 0x7FFu)
  {
    au8Tmp[0] = (uint8)(0xC0u | (u32Cp >> 6u));
    au8Tmp[1] = (uint8)(0x80u | (u32Cp & 0x3Fu));
    uN = 2u;
  }
  else if (u32Cp <= 0xFFFFu)
  {
    au8Tmp[0] = (uint8)(0xE0u | (u32Cp >> 12u));
    au8Tmp[1] = (uint8)(0x80u | ((u32Cp >> 6u) & 0x3Fu));
    au8Tmp[2] = (uint8)(0x80u | (u32Cp & 0x3Fu));
    uN = 3u;
  }
  else if (u32Cp <= 0x10FFFFu)
  {
    au8Tmp[0] = (uint8)(0xF0u | (u32Cp >> 18u));
    au8Tmp[1] = (uint8)(0x80u | ((u32Cp >> 12u) & 0x3Fu));
    au8Tmp[2] = (uint8)(0x80u | ((u32Cp >> 6u) & 0x3Fu));
    au8Tmp[3] = (uint8)(0x80u | (u32Cp & 0x3Fu));
    uN = 4u;
  }
  else
  {
    return;
  }
  if ((*puOutLen + uN) < uCap)
  {
    memcpy(pcOut + *puOutLen, au8Tmp, uN);
    *puOutLen += uN;
  }
}

static int yw__srasr_parse_json_string(dm_io yw_srasr_jcur_st *pstC, dm_out char *pcOut,
                                       dm_in size_t uCap)
{
  size_t uOutLen = 0u;

  if ((NULL != pcOut) && (uCap > 0u))
  {
    pcOut[0] = '\0';
  }
  if ((pstC->pcPos >= pstC->pcEnd) || ('"' != *pstC->pcPos))
  {
    return 0;
  }
  pstC->pcPos++;
  while (pstC->pcPos < pstC->pcEnd)
  {
    uint8 u8Ch = (uint8)(*pstC->pcPos++);
    if ('"' == (char)u8Ch)
    {
      if ((NULL != pcOut) && (uCap > 0u))
      {
        pcOut[uOutLen] = '\0';
      }
      return 1;
    }
    if (u8Ch < 0x20u)
    {
      return 0;
    }
    if ('\\' == (char)u8Ch)
    {
      char cEsc = '\0';
      if (pstC->pcPos >= pstC->pcEnd)
      {
        return 0;
      }
      cEsc = *pstC->pcPos++;
      if ('"' == cEsc)
      {
        yw__srasr_append_utf8(pcOut, uCap, &uOutLen, (uint32)'"');
      }
      else if ('\\' == cEsc)
      {
        yw__srasr_append_utf8(pcOut, uCap, &uOutLen, (uint32)'\\');
      }
      else if ('/' == cEsc)
      {
        yw__srasr_append_utf8(pcOut, uCap, &uOutLen, (uint32)'/');
      }
      else if ('b' == cEsc)
      {
        yw__srasr_append_utf8(pcOut, uCap, &uOutLen, (uint32)'\b');
      }
      else if ('f' == cEsc)
      {
        yw__srasr_append_utf8(pcOut, uCap, &uOutLen, (uint32)'\f');
      }
      else if ('n' == cEsc)
      {
        yw__srasr_append_utf8(pcOut, uCap, &uOutLen, (uint32)'\n');
      }
      else if ('r' == cEsc)
      {
        yw__srasr_append_utf8(pcOut, uCap, &uOutLen, (uint32)'\r');
      }
      else if ('t' == cEsc)
      {
        yw__srasr_append_utf8(pcOut, uCap, &uOutLen, (uint32)'\t');
      }
      else if ('u' == cEsc)
      {
        uint32 u32Cp = 0u;
        if (0 == yw__srasr_parse_hex4(pstC, &u32Cp))
        {
          return 0;
        }
        if ((u32Cp >= 0xD800u) && (u32Cp <= 0xDBFFu))
        {
          if (((pstC->pcEnd - pstC->pcPos) >= 6) && ('\\' == pstC->pcPos[0]) &&
              ('u' == pstC->pcPos[1]))
          {
            yw_srasr_jcur_st stSave = *pstC;
            uint32 u32Lo = 0u;
            pstC->pcPos += 2;
            if ((0 != yw__srasr_parse_hex4(pstC, &u32Lo)) && (u32Lo >= 0xDC00u) &&
                (u32Lo <= 0xDFFFu))
            {
              u32Cp = 0x10000u + (((u32Cp - 0xD800u) << 10u) | (u32Lo - 0xDC00u));
            }
            else
            {
              *pstC = stSave;
              u32Cp = 0xFFFDu;
            }
          }
          else
          {
            u32Cp = 0xFFFDu;
          }
        }
        else if ((u32Cp >= 0xDC00u) && (u32Cp <= 0xDFFFu))
        {
          u32Cp = 0xFFFDu;
        }
        yw__srasr_append_utf8(pcOut, uCap, &uOutLen, u32Cp);
      }
      else
      {
        return 0;
      }
    }
    else if ((NULL != pcOut) && ((uOutLen + 1u) < uCap))
    {
      pcOut[uOutLen++] = (char)u8Ch;
    }
  }
  return 0;
}

static int yw__srasr_parse_json_number(dm_io yw_srasr_jcur_st *pstC, dm_out int32 *pi32Out,
                                       dm_out int *pbGotInt)
{
  const char *pcStart = pstC->pcPos;
  int bNeg = 0;
  int64 i64Val = 0;

  if (NULL != pbGotInt)
  {
    *pbGotInt = 0;
  }
  if ((pstC->pcPos < pstC->pcEnd) && ('-' == *pstC->pcPos))
  {
    bNeg = 1;
    pstC->pcPos++;
  }
  if (pstC->pcPos >= pstC->pcEnd)
  {
    return 0;
  }
  if ('0' == *pstC->pcPos)
  {
    pstC->pcPos++;
  }
  else if ((*pstC->pcPos >= '1') && (*pstC->pcPos <= '9'))
  {
    while ((pstC->pcPos < pstC->pcEnd) && (*pstC->pcPos >= '0') && (*pstC->pcPos <= '9'))
    {
      if (i64Val <= (int64)INT_MAX)
      {
        i64Val = (i64Val * 10) + (int64)(*pstC->pcPos - '0');
      }
      pstC->pcPos++;
    }
  }
  else
  {
    return 0;
  }
  if ((pstC->pcPos < pstC->pcEnd) && ('.' == *pstC->pcPos))
  {
    pstC->pcPos++;
    if ((pstC->pcPos >= pstC->pcEnd) || (*pstC->pcPos < '0') || (*pstC->pcPos > '9'))
    {
      return 0;
    }
    while ((pstC->pcPos < pstC->pcEnd) && (*pstC->pcPos >= '0') && (*pstC->pcPos <= '9'))
    {
      pstC->pcPos++;
    }
  }
  if ((pstC->pcPos < pstC->pcEnd) && (('e' == *pstC->pcPos) || ('E' == *pstC->pcPos)))
  {
    pstC->pcPos++;
    if ((pstC->pcPos < pstC->pcEnd) && (('+' == *pstC->pcPos) || ('-' == *pstC->pcPos)))
    {
      pstC->pcPos++;
    }
    if ((pstC->pcPos >= pstC->pcEnd) || (*pstC->pcPos < '0') || (*pstC->pcPos > '9'))
    {
      return 0;
    }
    while ((pstC->pcPos < pstC->pcEnd) && (*pstC->pcPos >= '0') && (*pstC->pcPos <= '9'))
    {
      pstC->pcPos++;
    }
  }
  if (pstC->pcPos <= pcStart)
  {
    return 0;
  }
  if (NULL != pi32Out)
  {
    if (0 != bNeg)
    {
      *pi32Out = (i64Val > (int64)INT_MAX) ? INT_MIN : (int32)(-i64Val);
    }
    else
    {
      *pi32Out = (i64Val > (int64)INT_MAX) ? INT_MAX : (int32)i64Val;
    }
  }
  if (NULL != pbGotInt)
  {
    *pbGotInt = 1;
  }
  return 1;
}

static int yw__srasr_skip_json_value(dm_io yw_srasr_jcur_st *pstC, dm_in int iDepth)
{
  if (iDepth > YW__SRASR_JSON_MAX_DEPTH)
  {
    return 0;
  }
  yw__srasr_jcur_skip_ws(pstC);
  if (pstC->pcPos >= pstC->pcEnd)
  {
    return 0;
  }
  if ('"' == *pstC->pcPos)
  {
    return yw__srasr_parse_json_string(pstC, NULL, 0u);
  }
  if ('{' == *pstC->pcPos)
  {
    pstC->pcPos++;
    yw__srasr_jcur_skip_ws(pstC);
    if ((pstC->pcPos < pstC->pcEnd) && ('}' == *pstC->pcPos))
    {
      pstC->pcPos++;
      return 1;
    }
    for (;;)
    {
      yw__srasr_jcur_skip_ws(pstC);
      if (0 == yw__srasr_parse_json_string(pstC, NULL, 0u))
      {
        return 0;
      }
      yw__srasr_jcur_skip_ws(pstC);
      if ((pstC->pcPos >= pstC->pcEnd) || (':' != *pstC->pcPos))
      {
        return 0;
      }
      pstC->pcPos++;
      if (0 == yw__srasr_skip_json_value(pstC, iDepth + 1))
      {
        return 0;
      }
      yw__srasr_jcur_skip_ws(pstC);
      if (pstC->pcPos >= pstC->pcEnd)
      {
        return 0;
      }
      if ('}' == *pstC->pcPos)
      {
        pstC->pcPos++;
        return 1;
      }
      if (',' != *pstC->pcPos)
      {
        return 0;
      }
      pstC->pcPos++;
    }
  }
  if ('[' == *pstC->pcPos)
  {
    pstC->pcPos++;
    yw__srasr_jcur_skip_ws(pstC);
    if ((pstC->pcPos < pstC->pcEnd) && (']' == *pstC->pcPos))
    {
      pstC->pcPos++;
      return 1;
    }
    for (;;)
    {
      if (0 == yw__srasr_skip_json_value(pstC, iDepth + 1))
      {
        return 0;
      }
      yw__srasr_jcur_skip_ws(pstC);
      if (pstC->pcPos >= pstC->pcEnd)
      {
        return 0;
      }
      if (']' == *pstC->pcPos)
      {
        pstC->pcPos++;
        return 1;
      }
      if (',' != *pstC->pcPos)
      {
        return 0;
      }
      pstC->pcPos++;
    }
  }
  if (((pstC->pcEnd - pstC->pcPos) >= 4) && (0 == memcmp(pstC->pcPos, "true", 4u)))
  {
    pstC->pcPos += 4;
    return 1;
  }
  if (((pstC->pcEnd - pstC->pcPos) >= 5) && (0 == memcmp(pstC->pcPos, "false", 5u)))
  {
    pstC->pcPos += 5;
    return 1;
  }
  if (((pstC->pcEnd - pstC->pcPos) >= 4) && (0 == memcmp(pstC->pcPos, "null", 4u)))
  {
    pstC->pcPos += 4;
    return 1;
  }
  return yw__srasr_parse_json_number(pstC, NULL, NULL);
}

static int yw__srasr_read_top_field(dm_io yw_srasr_jcur_st *pstC, dm_in const char *pcKey,
                                    dm_io yw_shell_remote_asr_cfg_st *pstCfg)
{
  yw__srasr_jcur_skip_ws(pstC);
  if (pstC->pcPos >= pstC->pcEnd)
  {
    return 0;
  }
  if ((0 == strcmp(pcKey, "enabled")) || (0 == strcmp(pcKey, "fallback_local")))
  {
    int bVal = -1;
    if (((pstC->pcEnd - pstC->pcPos) >= 4) && (0 == memcmp(pstC->pcPos, "true", 4u)))
    {
      pstC->pcPos += 4;
      bVal = 1;
    }
    else if (((pstC->pcEnd - pstC->pcPos) >= 5) && (0 == memcmp(pstC->pcPos, "false", 5u)))
    {
      pstC->pcPos += 5;
      bVal = 0;
    }
    else
    {
      return yw__srasr_skip_json_value(pstC, 1);
    }
    if ('e' == pcKey[0])
    {
      pstCfg->bEnabled = bVal;
    }
    else
    {
      pstCfg->bFallbackLocal = bVal;
    }
    return 1;
  }
  if (0 == strcmp(pcKey, "endpoint_url"))
  {
    if ('"' == *pstC->pcPos)
    {
      return yw__srasr_parse_json_string(pstC, pstCfg->acEndpointUrl,
                                         sizeof(pstCfg->acEndpointUrl));
    }
    return yw__srasr_skip_json_value(pstC, 1);
  }
  if (0 == strcmp(pcKey, "model"))
  {
    if ('"' == *pstC->pcPos)
    {
      return yw__srasr_parse_json_string(pstC, pstCfg->acModel, sizeof(pstCfg->acModel));
    }
    return yw__srasr_skip_json_value(pstC, 1);
  }
  if (0 == strcmp(pcKey, "partial_model"))
  {
    if ('"' == *pstC->pcPos)
    {
      char acRaw[YW_SHELL_REMOTE_ASR_MODEL_MAX];
      if (0 == yw__srasr_parse_json_string(pstC, acRaw, sizeof(acRaw)))
      {
        return 0;
      }
      yw_shell_remote_asr_sanitize_field(acRaw, pstCfg->acPartialModel,
                                         sizeof(pstCfg->acPartialModel));
      return 1;
    }
    return yw__srasr_skip_json_value(pstC, 1);
  }
  if (0 == strcmp(pcKey, "api_key_enc"))
  {
    if ('"' == *pstC->pcPos)
    {
      return yw__srasr_parse_json_string(pstC, pstCfg->acApiKeyEnc, sizeof(pstCfg->acApiKeyEnc));
    }
    return yw__srasr_skip_json_value(pstC, 1);
  }
  if (0 == strcmp(pcKey, "timeout_ms"))
  {
    if (('-' == *pstC->pcPos) || ((*pstC->pcPos >= '0') && (*pstC->pcPos <= '9')))
    {
      int32 i32Tm = 0;
      int bGot = 0;
      if (0 == yw__srasr_parse_json_number(pstC, &i32Tm, &bGot))
      {
        return 0;
      }
      if (0 != bGot)
      {
        pstCfg->i32TimeoutMs = yw_shell_remote_asr_clamp_timeout_ms(i32Tm);
      }
      return 1;
    }
    return yw__srasr_skip_json_value(pstC, 1);
  }
  return yw__srasr_skip_json_value(pstC, 1);
}

int yw_shell_remote_asr_parse_json(dm_in const char *pcJson, dm_in size_t uLen,
                                   dm_out yw_shell_remote_asr_cfg_st *pstCfg)
{
  yw_shell_remote_asr_cfg_st stTmp;
  yw_srasr_jcur_st stCur;
  int bOk = 0;

  if (NULL == pstCfg)
  {
    return 0;
  }
  yw_shell_remote_asr_cfg_defaults(pstCfg);
  if ((NULL == pcJson) || (0u == uLen) || (uLen > YW_SHELL_REMOTE_ASR_JSON_MAX))
  {
    return 0;
  }

  yw_shell_remote_asr_cfg_defaults(&stTmp);
  stCur.pcPos = pcJson;
  stCur.pcEnd = pcJson + uLen;
  yw__srasr_jcur_skip_ws(&stCur);
  if ((stCur.pcPos < stCur.pcEnd) && ('{' == *stCur.pcPos))
  {
    stCur.pcPos++;
    yw__srasr_jcur_skip_ws(&stCur);
    if ((stCur.pcPos < stCur.pcEnd) && ('}' == *stCur.pcPos))
    {
      stCur.pcPos++;
      bOk = 1;
    }
    else
    {
      for (;;)
      {
        char acKey[64];
        yw__srasr_jcur_skip_ws(&stCur);
        if (0 == yw__srasr_parse_json_string(&stCur, acKey, sizeof(acKey)))
        {
          break;
        }
        yw__srasr_jcur_skip_ws(&stCur);
        if ((stCur.pcPos >= stCur.pcEnd) || (':' != *stCur.pcPos))
        {
          break;
        }
        stCur.pcPos++;
        if (0 == yw__srasr_read_top_field(&stCur, acKey, &stTmp))
        {
          break;
        }
        yw__srasr_jcur_skip_ws(&stCur);
        if (stCur.pcPos >= stCur.pcEnd)
        {
          break;
        }
        if ('}' == *stCur.pcPos)
        {
          stCur.pcPos++;
          bOk = 1;
          break;
        }
        if (',' != *stCur.pcPos)
        {
          break;
        }
        stCur.pcPos++;
      }
    }
  }

  if (0 != bOk)
  {
    yw__srasr_jcur_skip_ws(&stCur);
    if (stCur.pcPos != stCur.pcEnd)
    {
      bOk = 0;
    }
  }
  if (0 != bOk)
  {
    *pstCfg = stTmp;
  }
  yw__srasr_secure_zero(&stTmp, sizeof(stTmp));
  return bOk;
}

static int yw__srasr_buf_append(dm_io char *pcBuf, dm_in size_t uCap, dm_io size_t *puPos,
                                dm_in const char *pcStr)
{
  size_t uLen = strlen(pcStr);

  if ((*puPos + uLen + 1u) > uCap)
  {
    return 0;
  }
  memcpy(pcBuf + *puPos, pcStr, uLen);
  *puPos += uLen;
  pcBuf[*puPos] = '\0';
  return 1;
}

static int yw__srasr_buf_append_json_str(dm_io char *pcBuf, dm_in size_t uCap, dm_io size_t *puPos,
                                         dm_in const char *pcStr)
{
  const char *pcP = (NULL != pcStr) ? pcStr : "";

  if (0 == yw__srasr_buf_append(pcBuf, uCap, puPos, "\""))
  {
    return 0;
  }
  while ('\0' != *pcP)
  {
    unsigned char u8Ch = (unsigned char)(*pcP++);
    char acEsc[8];

    if ('"' == u8Ch)
    {
      if (0 == yw__srasr_buf_append(pcBuf, uCap, puPos, "\\\""))
      {
        return 0;
      }
    }
    else if ('\\' == u8Ch)
    {
      if (0 == yw__srasr_buf_append(pcBuf, uCap, puPos, "\\\\"))
      {
        return 0;
      }
    }
    else if ('\b' == u8Ch)
    {
      if (0 == yw__srasr_buf_append(pcBuf, uCap, puPos, "\\b"))
      {
        return 0;
      }
    }
    else if ('\f' == u8Ch)
    {
      if (0 == yw__srasr_buf_append(pcBuf, uCap, puPos, "\\f"))
      {
        return 0;
      }
    }
    else if ('\n' == u8Ch)
    {
      if (0 == yw__srasr_buf_append(pcBuf, uCap, puPos, "\\n"))
      {
        return 0;
      }
    }
    else if ('\r' == u8Ch)
    {
      if (0 == yw__srasr_buf_append(pcBuf, uCap, puPos, "\\r"))
      {
        return 0;
      }
    }
    else if ('\t' == u8Ch)
    {
      if (0 == yw__srasr_buf_append(pcBuf, uCap, puPos, "\\t"))
      {
        return 0;
      }
    }
    else if (u8Ch < 0x20u)
    {
      (void)snprintf(acEsc, sizeof(acEsc), "\\u%04x", (unsigned)u8Ch);
      if (0 == yw__srasr_buf_append(pcBuf, uCap, puPos, acEsc))
      {
        return 0;
      }
    }
    else
    {
      acEsc[0] = (char)u8Ch;
      acEsc[1] = '\0';
      if (0 == yw__srasr_buf_append(pcBuf, uCap, puPos, acEsc))
      {
        return 0;
      }
    }
  }
  return yw__srasr_buf_append(pcBuf, uCap, puPos, "\"");
}

int yw_shell_remote_asr_format_json(dm_in const yw_shell_remote_asr_cfg_st *pstCfg,
                                    dm_out char *pcOut, dm_in size_t uCap)
{
  size_t uPos = 0u;
  char acTm[32];
  char acPartialClean[YW_SHELL_REMOTE_ASR_MODEL_MAX];
  int bOk = 0;

  if ((NULL == pstCfg) || (NULL == pcOut) || (0u == uCap))
  {
    return 0;
  }
  pcOut[0] = '\0';

  /* 硬守卫：禁止公网 http:// 或非 dpapi: 明文密钥落盘 */
  if (((0 != pstCfg->bEnabled) || ('\0' != pstCfg->acEndpointUrl[0])) &&
      (0 == yw_shell_remote_asr_validate_url(pstCfg->acEndpointUrl, NULL, 0u)))
  {
    return 0;
  }
  if ('\0' != pstCfg->acApiKeyEnc[0])
  {
    if ((0 != strncmp(pstCfg->acApiKeyEnc, "dpapi:", 6u)) || ('\0' == pstCfg->acApiKeyEnc[6]) ||
        (strlen(pstCfg->acApiKeyEnc) >= YW_SHELL_REMOTE_ASR_KEY_ENC_MAX))
    {
      return 0;
    }
  }

  (void)snprintf(acTm, sizeof(acTm), "%d",
                 (int)yw_shell_remote_asr_clamp_timeout_ms(pstCfg->i32TimeoutMs));
  yw_shell_remote_asr_sanitize_field(pstCfg->acPartialModel, acPartialClean,
                                     sizeof(acPartialClean));

  bOk = yw__srasr_buf_append(pcOut, uCap, &uPos, "{\n  \"enabled\": ") &&
        yw__srasr_buf_append(pcOut, uCap, &uPos, (0 != pstCfg->bEnabled) ? "true" : "false") &&
        yw__srasr_buf_append(pcOut, uCap, &uPos, ",\n  \"endpoint_url\": ") &&
        yw__srasr_buf_append_json_str(pcOut, uCap, &uPos, pstCfg->acEndpointUrl) &&
        yw__srasr_buf_append(pcOut, uCap, &uPos, ",\n  \"model\": ") &&
        yw__srasr_buf_append_json_str(pcOut, uCap, &uPos, pstCfg->acModel) &&
        yw__srasr_buf_append(pcOut, uCap, &uPos, ",\n  \"partial_model\": ") &&
        yw__srasr_buf_append_json_str(pcOut, uCap, &uPos, acPartialClean) &&
        yw__srasr_buf_append(pcOut, uCap, &uPos, ",\n  \"api_key_enc\": ") &&
        yw__srasr_buf_append_json_str(pcOut, uCap, &uPos, pstCfg->acApiKeyEnc) &&
        yw__srasr_buf_append(pcOut, uCap, &uPos, ",\n  \"timeout_ms\": ") &&
        yw__srasr_buf_append(pcOut, uCap, &uPos, acTm) &&
        yw__srasr_buf_append(pcOut, uCap, &uPos, ",\n  \"fallback_local\": ") &&
        yw__srasr_buf_append(pcOut, uCap, &uPos,
                             (0 != pstCfg->bFallbackLocal) ? "true" : "false") &&
        yw__srasr_buf_append(pcOut, uCap, &uPos, "\n}\n");

  if (0 == bOk)
  {
    yw__srasr_secure_zero(pcOut, uCap);
  }
  return bOk;
}

static size_t yw__srasr_utf8_step(dm_in const char *pcP)
{
  uint8 u8B = (uint8)pcP[0];

  if (0u == u8B)
  {
    return 0u;
  }
  if (0u == (u8B & 0x80u))
  {
    return 1u;
  }
  if ((0xC0u == (u8B & 0xE0u)) && (0x80u == (((uint8)pcP[1]) & 0xC0u)))
  {
    return 2u;
  }
  if ((0xE0u == (u8B & 0xF0u)) && (0x80u == (((uint8)pcP[1]) & 0xC0u)) &&
      (0x80u == (((uint8)pcP[2]) & 0xC0u)))
  {
    return 3u;
  }
  if ((0xF0u == (u8B & 0xF8u)) && (0x80u == (((uint8)pcP[1]) & 0xC0u)) &&
      (0x80u == (((uint8)pcP[2]) & 0xC0u)) && (0x80u == (((uint8)pcP[3]) & 0xC0u)))
  {
    return 4u;
  }
  return 1u;
}

static void yw__srasr_copy_utf8_safe(dm_in const char *pcSrc, dm_out char *pcOut, dm_in size_t uCap)
{
  size_t uLen = 0u;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return;
  }
  pcOut[0] = '\0';
  if ((NULL == pcSrc) || ('\0' == pcSrc[0]))
  {
    return;
  }
  uLen = strlen(pcSrc);
  if (uLen >= uCap)
  {
    uLen = uCap - 1u;
    while ((uLen > 0u) && (0x80u == (((uint8)pcSrc[uLen]) & 0xC0u)))
    {
      uLen--;
    }
  }
  if (uLen > 0u)
  {
    memcpy(pcOut, pcSrc, uLen);
  }
  pcOut[uLen] = '\0';
}

static void yw__srasr_format_tag24(dm_in const char *pcTag, dm_out char *pcOut, dm_in size_t uCap)
{
  size_t uOff = 0u;
  size_t uCut = 0u;
  size_t uCp = 0u;
  int bTrunc = 0;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return;
  }
  pcOut[0] = '\0';
  if ((NULL == pcTag) || ('\0' == pcTag[0]))
  {
    return;
  }
  while ('\0' != pcTag[uOff])
  {
    size_t uStep = yw__srasr_utf8_step(pcTag + uOff);
    if (0u == uStep)
    {
      break;
    }
    if (uCp < 24u)
    {
      uCut = uOff + uStep;
    }
    else
    {
      bTrunc = 1;
      break;
    }
    uOff += uStep;
    uCp++;
  }
  if (0 == bTrunc)
  {
    yw__srasr_copy_utf8_safe(pcTag, pcOut, uCap);
    return;
  }
  if ((uCut + 4u) <= uCap)
  {
    memcpy(pcOut, pcTag, uCut);
    memcpy(pcOut + uCut, "\xE2\x80\xA6", 3u);
    pcOut[uCut + 3u] = '\0';
    return;
  }
  yw__srasr_copy_utf8_safe(pcTag, pcOut, uCap);
}

int yw_shell_remote_asr_format_menu_label(dm_in const yw_shell_remote_asr_cfg_st *pstCfg,
                                          dm_out int *pbIsLanOut, dm_out char *pcOut,
                                          dm_in size_t uCap)
{
  yw_shell_remote_asr_origin_st stOrig;
  char acModelClean[YW_SHELL_REMOTE_ASR_MODEL_MAX];
  char acTag[128];
  char acFull[256];
  char *pcStart = NULL;
  size_t uEnd = 0u;
  int bIsLan = 0;

  if (NULL != pbIsLanOut)
  {
    *pbIsLanOut = 0;
  }
  if ((NULL != pcOut) && (uCap > 0u))
  {
    pcOut[0] = '\0';
  }
  if ((NULL == pstCfg) || (NULL == pcOut) || (0u == uCap))
  {
    return 0;
  }
  memset(&stOrig, 0, sizeof(stOrig));
  if (0 == yw_shell_remote_asr_parse_url(pstCfg->acEndpointUrl, &stOrig, NULL, 0u))
  {
    return 0;
  }
  bIsLan = yw__srasr_is_lan_host(stOrig.acHostLow, strlen(stOrig.acHostLow));
  if (NULL != pbIsLanOut)
  {
    *pbIsLanOut = bIsLan;
  }

  yw_shell_remote_asr_sanitize_field(pstCfg->acModel, acModelClean, sizeof(acModelClean));
  pcStart = acModelClean;
  while ((' ' == *pcStart) || ('\t' == *pcStart))
  {
    pcStart++;
  }
  uEnd = strlen(pcStart);
  while ((uEnd > 0u) && ((' ' == pcStart[uEnd - 1u]) || ('\t' == pcStart[uEnd - 1u])))
  {
    uEnd--;
  }
  pcStart[uEnd] = '\0';

  yw__srasr_format_tag24(('\0' != pcStart[0]) ? pcStart : stOrig.acHostLow, acTag, sizeof(acTag));
  (void)snprintf(acFull, sizeof(acFull), "%s%s）", (0 != bIsLan) ? "局域网服务（" : "云端服务（",
                 acTag);
  yw__srasr_copy_utf8_safe(acFull, pcOut, uCap);
  return 1;
}
