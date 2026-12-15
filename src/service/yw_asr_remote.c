/**
 ******************************************************************************
 * @file    yw_asr_remote.c
 * @brief   OpenAI 兼容云端/局域网自定义 ASR 服务实现（热加载、44B WAV + multipart 与响应解析）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.svc.asr.remote"
#include "yw_asr_remote.h"
#include "../common/yw_yyjson_alc.h"
#include "../plat/yw_plat_http.h"
#include "../plat/yw_plat_rand.h"
#include "../plat/yw_plat_secret.h"
#include "../proto/yw_err.h"
#include "yw_cfg.h"
#include <dm.h>
#include <dm/fs_util.h>
#include <dm/log.h>
#include <dm/mem.h>
#include <yyjson.h>

#include <stdio.h>  /* snprintf */
#include <string.h> /* memcpy / memset / strcmp / strlen / strncmp */

#define YW__ASR_REMOTE_FILE_MAX ((size_t)64u * 1024u)
#define YW__ASR_REMOTE_FILE_MODE 0600
#define YW__ASR_REMOTE_RESP_CAP ((size_t)64u * 1024u)
#define YW__ASR_REMOTE_KEY_PLAIN_CAP 512u
#define YW__ASR_REMOTE_BOUNDARY_CAP 64u
#define YW__ASR_REMOTE_KEYCHAIN_SVC "com.yiwei.inputmethod.remote_asr"

static char yw__asr_rm_ascii_lower(dm_in char cCh)
{
  if ((cCh >= 'A') && (cCh <= 'Z'))
  {
    return (char)(cCh + ('a' - 'A'));
  }
  return cCh;
}

static bool_t yw__asr_rm_parse_port(dm_in const char *pcStart, dm_in const char *pcEnd,
                                    dm_out uint16 *pu16PortOut)
{
  uint32 u32Val = 0u;
  const char *pcP = pcStart;

  if ((NULL == pcStart) || (NULL == pcEnd) || (pcEnd <= pcStart) ||
      ((size_t)(pcEnd - pcStart) > 5u))
  {
    return DM_FALSE;
  }
  for (pcP = pcStart; pcP < pcEnd; pcP++)
  {
    if ((*pcP < '0') || (*pcP > '9'))
    {
      return DM_FALSE;
    }
    u32Val = (u32Val * 10u) + (uint32)(*pcP - '0');
  }
  if ((u32Val < 1u) || (u32Val > 65535u))
  {
    return DM_FALSE;
  }
  if (NULL != pu16PortOut)
  {
    *pu16PortOut = (uint16)u32Val;
  }
  return DM_TRUE;
}

static bool_t yw__asr_rm_host_chars_valid(dm_in const char *pcHost, dm_in size_t uLen)
{
  size_t uI = 0u;

  if ((NULL == pcHost) || (0u == uLen) || (uLen > 253u))
  {
    return DM_FALSE;
  }
  if (('.' == pcHost[0]) || ('-' == pcHost[0]) || ('.' == pcHost[uLen - 1u]) ||
      ('-' == pcHost[uLen - 1u]))
  {
    return DM_FALSE;
  }
  for (uI = 0u; uI < uLen; uI++)
  {
    char cCh = pcHost[uI];
    bool_t bOk = (((cCh >= 'a') && (cCh <= 'z')) || ((cCh >= 'A') && (cCh <= 'Z')) ||
                  ((cCh >= '0') && (cCh <= '9')) || ('.' == cCh) || ('-' == cCh))
                     ? DM_TRUE
                     : DM_FALSE;
    if ((DM_FALSE == bOk) || (('.' == cCh) && (uI > 0u) && ('.' == pcHost[uI - 1u])))
    {
      return DM_FALSE;
    }
  }
  return DM_TRUE;
}

static bool_t yw__asr_rm_ipv6_chars_valid(dm_in const char *pcInner, dm_in size_t uLen)
{
  size_t uI = 0u;
  bool_t bHasColon = DM_FALSE;

  if ((NULL == pcInner) || (uLen < 2u) || (uLen > 251u))
  {
    return DM_FALSE;
  }
  for (uI = 0u; uI < uLen; uI++)
  {
    char cCh = pcInner[uI];
    bool_t bOk = (((cCh >= '0') && (cCh <= '9')) || ((cCh >= 'a') && (cCh <= 'f')) ||
                  ((cCh >= 'A') && (cCh <= 'F')) || (':' == cCh) || ('.' == cCh))
                     ? DM_TRUE
                     : DM_FALSE;
    if (DM_FALSE == bOk)
    {
      return DM_FALSE;
    }
    if (':' == cCh)
    {
      bHasColon = DM_TRUE;
    }
  }
  return bHasColon;
}

static void yw__asr_rm_put_u16_le(dm_out uint8 *pu8Dst, dm_in uint16 u16Val)
{
  pu8Dst[0] = (uint8)(u16Val & 0xFFu);
  pu8Dst[1] = (uint8)((u16Val >> 8u) & 0xFFu);
  return;
}

static void yw__asr_rm_put_u32_le(dm_out uint8 *pu8Dst, dm_in uint32 u32Val)
{
  pu8Dst[0] = (uint8)(u32Val & 0xFFu);
  pu8Dst[1] = (uint8)((u32Val >> 8u) & 0xFFu);
  pu8Dst[2] = (uint8)((u32Val >> 16u) & 0xFFu);
  pu8Dst[3] = (uint8)((u32Val >> 24u) & 0xFFu);
  return;
}

static uint32 yw__asr_rm_clamp_timeout(dm_in uint32 u32Ms)
{
  if (0u == u32Ms)
  {
    return YW_ASR_REMOTE_TIMEOUT_DEFAULT_MS;
  }
  if (u32Ms < YW_ASR_REMOTE_TIMEOUT_MIN_MS)
  {
    return YW_ASR_REMOTE_TIMEOUT_MIN_MS;
  }
  if (u32Ms > YW_ASR_REMOTE_TIMEOUT_MAX_MS)
  {
    return YW_ASR_REMOTE_TIMEOUT_MAX_MS;
  }
  return u32Ms;
}

static void yw__asr_rm_copy_json_str(dm_in yyjson_val *pstObj, dm_in const char *pcKey,
                                     dm_out char *pcOut, dm_in size_t uCap)
{
  yyjson_val *pstVal = yyjson_obj_get(pstObj, pcKey);

  if ((NULL != pstVal) && yyjson_is_str(pstVal))
  {
    const char *pcStr = yyjson_get_str(pstVal);
    if (NULL != pcStr)
    {
      (void)snprintf(pcOut, uCap, "%s", pcStr);
    }
  }
  return;
}

static void yw__asr_rm_sanitize_field(dm_in const char *pcIn, dm_out char *pcOut, dm_in size_t uCap)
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
  return;
}

void yw_asr_remote_cfg_init_defaults(dm_out yw_asr_remote_cfg_st *pstCfg)
{
  if (NULL == pstCfg)
  {
    return;
  }
  memset(pstCfg, 0, sizeof(*pstCfg));
  pstCfg->bEnabled = DM_FALSE;
  pstCfg->u32TimeoutMs = YW_ASR_REMOTE_TIMEOUT_DEFAULT_MS;
  pstCfg->bFallbackLocal = DM_TRUE;
  return;
}

void yw_asr_remote_cfg_wipe(dm_io yw_asr_remote_cfg_st *pstCfg)
{
  if (NULL == pstCfg)
  {
    return;
  }
  yw_plat_secure_zero(pstCfg, sizeof(*pstCfg));
  return;
}

bool_t yw_asr_remote_is_active(dm_in const yw_asr_remote_cfg_st *pstCfg)
{
  if ((NULL == pstCfg) || (DM_TRUE != pstCfg->bEnabled))
  {
    return DM_FALSE;
  }
  return (DM_SUCCESS == yw_plat_http_check_asr_url(pstCfg->acEndpointUrl)) ? DM_TRUE : DM_FALSE;
}

int yw_asr_remote_canonical_origin(dm_in const char *pcUrl, dm_out char *pcOriginOut,
                                   dm_in size_t uCap)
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

  if ((NULL == pcOriginOut) || (0u == uCap))
  {
    return DM_INVALID;
  }
  pcOriginOut[0] = '\0';
  if ((NULL == pcUrl) || ('\0' == pcUrl[0]))
  {
    return DM_INVALID;
  }
  for (pu8Scan = (const uint8 *)pcUrl; 0u != *pu8Scan; pu8Scan++)
  {
    if ((*pu8Scan <= 0x20u) || (0x7Fu == *pu8Scan))
    {
      return DM_INVALID;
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
    return DM_INVALID;
  }

  pcAuthEnd = pcHost;
  while (('\0' != *pcAuthEnd) && ('/' != *pcAuthEnd) && ('?' != *pcAuthEnd) && ('#' != *pcAuthEnd))
  {
    if (('@' == *pcAuthEnd) || ('\\' == *pcAuthEnd))
    {
      return DM_INVALID;
    }
    pcAuthEnd++;
  }
  if (pcAuthEnd <= pcHost)
  {
    return DM_INVALID;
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
        return DM_INVALID;
      }
    }
    if (NULL == pcClose)
    {
      return DM_INVALID;
    }
    uInnerLen = (size_t)(pcClose - (pcHost + 1));
    if (DM_TRUE != yw__asr_rm_ipv6_chars_valid(pcHost + 1, uInnerLen))
    {
      return DM_INVALID;
    }
    if ((pcClose + 1) < pcAuthEnd)
    {
      if ((':' != pcClose[1]) ||
          (DM_TRUE != yw__asr_rm_parse_port(pcClose + 2, pcAuthEnd, &u16Port)))
      {
        return DM_INVALID;
      }
    }
    uHostLen = uInnerLen + 2u;
    if (uHostLen >= sizeof(acHostLow))
    {
      return DM_INVALID;
    }
    acHostLow[0] = '[';
    for (uI = 0u; uI < uInnerLen; uI++)
    {
      acHostLow[1u + uI] = yw__asr_rm_ascii_lower(pcHost[1u + uI]);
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
        return DM_INVALID;
      }
      if (':' == *pcP)
      {
        if (NULL != pcColon)
        {
          return DM_INVALID;
        }
        pcColon = pcP;
      }
    }
    pcHostEnd = (NULL != pcColon) ? pcColon : pcAuthEnd;
    uHostLen = (size_t)(pcHostEnd - pcHost);
    if (DM_TRUE != yw__asr_rm_host_chars_valid(pcHost, uHostLen))
    {
      return DM_INVALID;
    }
    if ((NULL != pcColon) &&
        (DM_TRUE != yw__asr_rm_parse_port(pcColon + 1, pcAuthEnd, &u16Port)))
    {
      return DM_INVALID;
    }
    for (uI = 0u; uI < uHostLen; uI++)
    {
      acHostLow[uI] = yw__asr_rm_ascii_lower(pcHost[uI]);
    }
    acHostLow[uHostLen] = '\0';
  }

  iWr = snprintf(pcOriginOut, uCap, "%s://%s:%u", pcScheme, acHostLow, (unsigned)u16Port);
  if ((iWr <= 0) || ((size_t)iWr >= uCap))
  {
    pcOriginOut[0] = '\0';
    return DM_RANGE;
  }
  return DM_SUCCESS;
}

const char *yw_asr_remote_select_model(dm_in const yw_asr_remote_cfg_st *pstCfg,
                                       dm_in bool_t bPartial)
{
  if (NULL == pstCfg)
  {
    return "";
  }
  if ((DM_TRUE == bPartial) && ('\0' != pstCfg->acPartialModel[0]))
  {
    return pstCfg->acPartialModel;
  }
  return pstCfg->acModel;
}

int yw_asr_remote_load_json(dm_in const char *pcPath, dm_out yw_asr_remote_cfg_st *pstOut)
{
  char *pcRaw = NULL;
  size_t uLen = 0u;
  yyjson_alc stAlc;
  yyjson_doc *pstDoc = NULL;
  yyjson_val *pstRoot = NULL;
  int iRc = DM_SUCCESS;

  if ((NULL == pcPath) || ('\0' == pcPath[0]) || (NULL == pstOut))
  {
    return DM_INVALID;
  }
  yw_asr_remote_cfg_init_defaults(pstOut);

  iRc = dm_fs_read_file(pcPath, YW__ASR_REMOTE_FILE_MAX, &pcRaw, &uLen);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }

  yw_yyjson_alc_init(&stAlc, YW_MEM_TAG_ASR);
  pstDoc = yyjson_read_opts(pcRaw, uLen, 0u, &stAlc, NULL);
  yw_plat_secure_zero(pcRaw, uLen);
  dm_free(pcRaw);
  if (NULL == pstDoc)
  {
    DM_LOG_WARN("asr_remote.json parse failed (%s), remote ASR disabled", pcPath);
    return DM_INVALID;
  }

  pstRoot = yyjson_doc_get_root(pstDoc);
  if ((NULL == pstRoot) || (!yyjson_is_obj(pstRoot)))
  {
    yyjson_doc_free(pstDoc);
    return DM_INVALID;
  }

  {
    yyjson_val *pstEnabled = yyjson_obj_get(pstRoot, "enabled");
    yyjson_val *pstTimeout = yyjson_obj_get(pstRoot, "timeout_ms");
    yyjson_val *pstFallback = yyjson_obj_get(pstRoot, "fallback_local");

    if ((NULL != pstEnabled) && yyjson_is_bool(pstEnabled))
    {
      pstOut->bEnabled = yyjson_get_bool(pstEnabled) ? DM_TRUE : DM_FALSE;
    }
    yw__asr_rm_copy_json_str(pstRoot, "endpoint_url", pstOut->acEndpointUrl,
                             sizeof(pstOut->acEndpointUrl));
    yw__asr_rm_copy_json_str(pstRoot, "model", pstOut->acModel, sizeof(pstOut->acModel));
    {
      char acPartialRaw[YW_ASR_REMOTE_MODEL_CAP];
      acPartialRaw[0] = '\0';
      yw__asr_rm_copy_json_str(pstRoot, "partial_model", acPartialRaw, sizeof(acPartialRaw));
      yw__asr_rm_sanitize_field(acPartialRaw, pstOut->acPartialModel,
                                sizeof(pstOut->acPartialModel));
    }
    yw__asr_rm_copy_json_str(pstRoot, "api_key_enc", pstOut->acApiKeyEnc,
                             sizeof(pstOut->acApiKeyEnc));
    if ((NULL != pstTimeout) && yyjson_is_uint(pstTimeout))
    {
      uint64 u64To = yyjson_get_uint(pstTimeout);
      pstOut->u32TimeoutMs =
          yw__asr_rm_clamp_timeout((u64To > (uint64)YW_ASR_REMOTE_TIMEOUT_MAX_MS)
                                       ? YW_ASR_REMOTE_TIMEOUT_MAX_MS
                                       : (uint32)u64To);
    }
    if ((NULL != pstFallback) && yyjson_is_bool(pstFallback))
    {
      pstOut->bFallbackLocal = yyjson_get_bool(pstFallback) ? DM_TRUE : DM_FALSE;
    }
  }

  yyjson_doc_free(pstDoc);
  if ((DM_TRUE == pstOut->bEnabled) &&
      (DM_SUCCESS != yw_plat_http_check_asr_url(pstOut->acEndpointUrl)))
  {
    DM_LOG_WARN("asr_remote.json endpoint_url rejected by security policy, remote ASR inactive");
  }
  return DM_SUCCESS;
}

int yw_asr_remote_save_json(dm_in const char *pcPath, dm_in const yw_asr_remote_cfg_st *pstCfg)
{
  yyjson_alc stAlc;
  yyjson_mut_doc *pstDoc = NULL;
  yyjson_mut_val *pstRoot = NULL;
  char *pcJson = NULL;
  size_t uJsonLen = 0u;
  int iRc = DM_SUCCESS;

  if ((NULL == pcPath) || ('\0' == pcPath[0]) || (NULL == pstCfg))
  {
    return DM_INVALID;
  }
  if ((DM_TRUE == pstCfg->bEnabled) || ('\0' != pstCfg->acEndpointUrl[0]))
  {
    iRc = yw_plat_http_check_asr_url(pstCfg->acEndpointUrl);
    if (DM_SUCCESS != iRc)
    {
      return iRc;
    }
  }
  /* 严禁将不带 "dpapi:" 前缀的明文 API Key 落盘 */
  if (('\0' != pstCfg->acApiKeyEnc[0]) &&
      (0 != strncmp(pstCfg->acApiKeyEnc, YW_PLAT_SECRET_PREFIX, YW_PLAT_SECRET_PREFIX_LEN)))
  {
    return DM_INVALID;
  }

  yw_yyjson_alc_init(&stAlc, YW_MEM_TAG_ASR);
  pstDoc = yyjson_mut_doc_new(&stAlc);
  if (NULL == pstDoc)
  {
    return DM_ALLOC;
  }
  pstRoot = yyjson_mut_obj(pstDoc);
  if (NULL == pstRoot)
  {
    yyjson_mut_doc_free(pstDoc);
    return DM_ALLOC;
  }
  yyjson_mut_doc_set_root(pstDoc, pstRoot);

  {
    char acPartialClean[YW_ASR_REMOTE_MODEL_CAP];
    yw__asr_rm_sanitize_field(pstCfg->acPartialModel, acPartialClean, sizeof(acPartialClean));
    (void)yyjson_mut_obj_add_bool(pstDoc, pstRoot, "enabled", (DM_TRUE == pstCfg->bEnabled));
    (void)yyjson_mut_obj_add_str(pstDoc, pstRoot, "endpoint_url", pstCfg->acEndpointUrl);
    (void)yyjson_mut_obj_add_str(pstDoc, pstRoot, "model", pstCfg->acModel);
    (void)yyjson_mut_obj_add_strcpy(pstDoc, pstRoot, "partial_model", acPartialClean);
    (void)yyjson_mut_obj_add_str(pstDoc, pstRoot, "api_key_enc", pstCfg->acApiKeyEnc);
    (void)yyjson_mut_obj_add_uint(pstDoc, pstRoot, "timeout_ms",
                                  yw__asr_rm_clamp_timeout(pstCfg->u32TimeoutMs));
    (void)yyjson_mut_obj_add_bool(pstDoc, pstRoot, "fallback_local",
                                  (DM_TRUE == pstCfg->bFallbackLocal));
  }

  pcJson = yyjson_mut_write_opts(pstDoc, YYJSON_WRITE_PRETTY, &stAlc, &uJsonLen, NULL);
  yyjson_mut_doc_free(pstDoc);
  if (NULL == pcJson)
  {
    return DM_ALLOC;
  }
  iRc = dm_fs_write_atomic(pcPath, pcJson, uJsonLen, YW__ASR_REMOTE_FILE_MODE);
  yw_plat_secure_zero(pcJson, uJsonLen);
  dm_free_tag(pcJson);
  return iRc;
}

static void yw__asr_rm_cache_init(dm_out yw_asr_remote_cache_st *pstCache, dm_in const char *pcPath)
{
  if (NULL == pstCache)
  {
    return;
  }
  memset(pstCache, 0, sizeof(*pstCache));
  yw_asr_remote_cfg_init_defaults(&pstCache->stCfg);
  if ((NULL != pcPath) && ('\0' != pcPath[0]))
  {
    (void)snprintf(pstCache->acPath, sizeof(pstCache->acPath), "%s", pcPath);
  }
  return;
}

void yw_asr_remote_cache_set_path(dm_io yw_asr_remote_cache_st *pstCache, dm_in const char *pcPath)
{
  if (NULL == pstCache)
  {
    return;
  }
  yw_asr_remote_cfg_wipe(&pstCache->stCfg);
  yw__asr_rm_cache_init(pstCache, pcPath);
  return;
}

bool_t yw_asr_remote_cache_refresh(dm_io yw_asr_remote_cache_st *pstCache)
{
  dm_fs_st stReq;
  int iStatRc = 0;

  if ((NULL == pstCache) || ('\0' == pstCache->acPath[0]))
  {
    return DM_FALSE;
  }

  memset(&stReq, 0, sizeof(stReq));
  iStatRc = dm_fs_stat(NULL, &stReq, pstCache->acPath, NULL);
  if (0 != iStatRc)
  {
    dm_fs_req_cleanup(&stReq);
    if ((DM_TRUE == pstCache->bFilePresent) || (DM_FALSE == pstCache->bLoadedOnce))
    {
      yw_asr_remote_cfg_wipe(&pstCache->stCfg);
      yw_asr_remote_cfg_init_defaults(&pstCache->stCfg);
      pstCache->u64MtimeSec = 0u;
      pstCache->u64MtimeNsec = 0u;
      pstCache->u64Size = 0u;
      pstCache->u64Ino = 0u;
      pstCache->bFilePresent = DM_FALSE;
      pstCache->bLoadedOnce = DM_TRUE;
      return DM_TRUE;
    }
    return DM_FALSE;
  }

  {
    const dm_stat_st *pstSt = dm_fs_get_statbuf(&stReq);
    uint64 u64Sec = (NULL != pstSt) ? (uint64)pstSt->st_mtim.tv_sec : 0u;
    uint64 u64Nsec = (NULL != pstSt) ? (uint64)pstSt->st_mtim.tv_nsec : 0u;
    uint64 u64Size = (NULL != pstSt) ? (uint64)pstSt->st_size : 0u;
    uint64 u64Ino = (NULL != pstSt) ? (uint64)pstSt->st_ino : 0u;
    bool_t bChanged = DM_FALSE;

    dm_fs_req_cleanup(&stReq);
    if ((DM_FALSE == pstCache->bLoadedOnce) || (DM_FALSE == pstCache->bFilePresent) ||
        (u64Sec != pstCache->u64MtimeSec) || (u64Nsec != pstCache->u64MtimeNsec) ||
        (u64Size != pstCache->u64Size) || (u64Ino != pstCache->u64Ino))
    {
      bChanged = DM_TRUE;
    }
    if (DM_FALSE == bChanged)
    {
      return DM_FALSE;
    }

    yw_asr_remote_cfg_wipe(&pstCache->stCfg);
    (void)yw_asr_remote_load_json(pstCache->acPath, &pstCache->stCfg);
    pstCache->u64MtimeSec = u64Sec;
    pstCache->u64MtimeNsec = u64Nsec;
    pstCache->u64Size = u64Size;
    pstCache->u64Ino = u64Ino;
    pstCache->bFilePresent = DM_TRUE;
    pstCache->bLoadedOnce = DM_TRUE;
    return DM_TRUE;
  }
}

void yw_asr_remote_cache_wipe(dm_io yw_asr_remote_cache_st *pstCache)
{
  if (NULL == pstCache)
  {
    return;
  }
  yw_plat_secure_zero(pstCache, sizeof(*pstCache));
  return;
}

int yw_asr_remote_encode_wav_hdr(dm_in size_t uSampleCount,
                                 dm_out uint8 au8Hdr[YW_ASR_REMOTE_WAV_HDR_LEN])
{
  uint32 u32DataBytes = 0u;
  uint32 u32ChunkSize = 0u;
  uint32 u32ByteRate = YW_AUDIO_SAMPLE_RATE * YW_AUDIO_CHANNELS * 2u;
  uint16 u16BlockAlign = (uint16)(YW_AUDIO_CHANNELS * 2u);

  if ((NULL == au8Hdr) || (uSampleCount > YW_AUDIO_MAX_SAMPLES))
  {
    return DM_INVALID;
  }
  u32DataBytes = (uint32)(uSampleCount * sizeof(int16));
  u32ChunkSize = 36u + u32DataBytes;

  memcpy(au8Hdr, "RIFF", 4u);
  yw__asr_rm_put_u32_le(au8Hdr + 4u, u32ChunkSize);
  memcpy(au8Hdr + 8u, "WAVE", 4u);
  memcpy(au8Hdr + 12u, "fmt ", 4u);
  yw__asr_rm_put_u32_le(au8Hdr + 16u, 16u);
  yw__asr_rm_put_u16_le(au8Hdr + 20u, 1u);
  yw__asr_rm_put_u16_le(au8Hdr + 22u, (uint16)YW_AUDIO_CHANNELS);
  yw__asr_rm_put_u32_le(au8Hdr + 24u, YW_AUDIO_SAMPLE_RATE);
  yw__asr_rm_put_u32_le(au8Hdr + 28u, u32ByteRate);
  yw__asr_rm_put_u16_le(au8Hdr + 32u, u16BlockAlign);
  yw__asr_rm_put_u16_le(au8Hdr + 34u, 16u);
  memcpy(au8Hdr + 36u, "data", 4u);
  yw__asr_rm_put_u32_le(au8Hdr + 40u, u32DataBytes);
  return DM_SUCCESS;
}

static size_t yw__asr_rm_append_bytes(dm_out uint8 *pu8Dst, dm_in size_t uOff,
                                      dm_in const void *pvSrc, dm_in size_t uLen)
{
  if ((NULL != pu8Dst) && (uLen > 0u))
  {
    memcpy(pu8Dst + uOff, pvSrc, uLen);
  }
  return uOff + uLen;
}

static size_t yw__asr_rm_append_text_part(dm_out uint8 *pu8Dst, dm_in size_t uOff,
                                          dm_in const char *pcBoundary, dm_in const char *pcName,
                                          dm_in const char *pcVal)
{
  char acHdr[256];
  int iHdr = 0;

  if ((NULL == pcVal) || ('\0' == pcVal[0]))
  {
    return uOff;
  }
  iHdr = snprintf(acHdr, sizeof(acHdr),
                  "--%s\r\nContent-Disposition: form-data; name=\"%s\"\r\n\r\n", pcBoundary,
                  pcName);
  if ((iHdr <= 0) || ((size_t)iHdr >= sizeof(acHdr)))
  {
    return uOff;
  }
  uOff = yw__asr_rm_append_bytes(pu8Dst, uOff, acHdr, (size_t)iHdr);
  uOff = yw__asr_rm_append_bytes(pu8Dst, uOff, pcVal, strlen(pcVal));
  uOff = yw__asr_rm_append_bytes(pu8Dst, uOff, "\r\n", 2u);
  return uOff;
}

int yw_asr_remote_build_multipart(dm_in const yw_pcm_buf_st *pstPcm, dm_in const char *pcModel,
                                  dm_in uint8 u8VoiceLang, dm_in const char *pcPrompt,
                                  dm_in const char *pcBoundary, dm_out uint8 **ppu8BodyOut,
                                  dm_out size_t *puBodyLenOut)
{
  uint8 au8WavHdr[YW_ASR_REMOTE_WAV_HDR_LEN];
  char acFileHdr[256];
  char acEnd[128];
  char acModelClean[YW_ASR_REMOTE_MODEL_CAP];
  char acPromptClean[1024];
  const char *pcLang = NULL;
  int iFileHdr = 0;
  int iEnd = 0;
  size_t uPcmBytes = 0u;
  size_t uTotal = 0u;
  size_t uOff = 0u;
  uint8 *pu8Body = NULL;
  int iRc = DM_SUCCESS;

  if ((NULL == pstPcm) || (NULL == pstPcm->pi16Samples) || (0u == pstPcm->uSampleCount) ||
      (pstPcm->uSampleCount > YW_AUDIO_MAX_SAMPLES) || (NULL == pcBoundary) ||
      ('\0' == pcBoundary[0]) || (NULL == ppu8BodyOut) || (NULL == puBodyLenOut))
  {
    return DM_INVALID;
  }
  *ppu8BodyOut = NULL;
  *puBodyLenOut = 0u;

  if (DM_SUCCESS != yw_plat_http_check_header_val(pcBoundary))
  {
    return DM_INVALID;
  }
  iRc = yw_asr_remote_encode_wav_hdr(pstPcm->uSampleCount, au8WavHdr);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }

  yw__asr_rm_sanitize_field(pcModel, acModelClean, sizeof(acModelClean));
  yw__asr_rm_sanitize_field(pcPrompt, acPromptClean, sizeof(acPromptClean));
  if (YW_VOICE_LANG_ZH == u8VoiceLang)
  {
    pcLang = "zh";
  }
  else if (YW_VOICE_LANG_EN == u8VoiceLang)
  {
    pcLang = "en";
  }

  iFileHdr = snprintf(
      acFileHdr, sizeof(acFileHdr),
      "--%s\r\nContent-Disposition: form-data; name=\"file\"; filename=\"audio.wav\"\r\n"
      "Content-Type: audio/wav\r\n\r\n",
      pcBoundary);
  iEnd = snprintf(acEnd, sizeof(acEnd), "--%s--\r\n", pcBoundary);
  if ((iFileHdr <= 0) || ((size_t)iFileHdr >= sizeof(acFileHdr)) || (iEnd <= 0) ||
      ((size_t)iEnd >= sizeof(acEnd)))
  {
    return DM_RANGE;
  }

  uPcmBytes = pstPcm->uSampleCount * sizeof(int16);
  uTotal = (size_t)iFileHdr + YW_ASR_REMOTE_WAV_HDR_LEN + uPcmBytes + 2u;
  uTotal = yw__asr_rm_append_text_part(NULL, uTotal, pcBoundary, "model", acModelClean);
  uTotal = yw__asr_rm_append_text_part(NULL, uTotal, pcBoundary, "language", pcLang);
  uTotal = yw__asr_rm_append_text_part(NULL, uTotal, pcBoundary, "prompt", acPromptClean);
  uTotal += (size_t)iEnd;

  pu8Body = (uint8 *)dm_malloc_tag(uTotal, YW_MEM_TAG_ASR);
  if (NULL == pu8Body)
  {
    return DM_ALLOC;
  }

  uOff = yw__asr_rm_append_bytes(pu8Body, uOff, acFileHdr, (size_t)iFileHdr);
  uOff = yw__asr_rm_append_bytes(pu8Body, uOff, au8WavHdr, YW_ASR_REMOTE_WAV_HDR_LEN);
  /* 逐样本小端写入，确保大小端平台 WAV PCM 字节序严格一致 */
  {
    size_t uI = 0u;
    for (uI = 0u; uI < pstPcm->uSampleCount; uI++)
    {
      yw__asr_rm_put_u16_le(pu8Body + uOff, (uint16)pstPcm->pi16Samples[uI]);
      uOff += 2u;
    }
  }
  uOff = yw__asr_rm_append_bytes(pu8Body, uOff, "\r\n", 2u);
  uOff = yw__asr_rm_append_text_part(pu8Body, uOff, pcBoundary, "model", acModelClean);
  uOff = yw__asr_rm_append_text_part(pu8Body, uOff, pcBoundary, "language", pcLang);
  uOff = yw__asr_rm_append_text_part(pu8Body, uOff, pcBoundary, "prompt", acPromptClean);
  uOff = yw__asr_rm_append_bytes(pu8Body, uOff, acEnd, (size_t)iEnd);

  *ppu8BodyOut = pu8Body;
  *puBodyLenOut = uOff;
  return DM_SUCCESS;
}

void yw_asr_remote_buf_free(dm_io void *pvBuf)
{
  dm_free_tag(pvBuf);
  return;
}

int yw_asr_remote_parse_response(dm_in const char *pcResp, dm_out char *pcTextOut,
                                 dm_in size_t uTextCap)
{
  size_t uLen = 0u;
  yyjson_alc stAlc;
  yyjson_doc *pstDoc = NULL;

  if ((NULL == pcResp) || (NULL == pcTextOut) || (0u == uTextCap))
  {
    return DM_INVALID;
  }
  pcTextOut[0] = '\0';
  uLen = strlen(pcResp);
  if (0u == uLen)
  {
    return YW_ERR_VOICE_EMPTY;
  }

  yw_yyjson_alc_init(&stAlc, YW_MEM_TAG_ASR);
  pstDoc = yyjson_read_opts((char *)(uintptr_t)pcResp, uLen, 0u, &stAlc, NULL);
  if (NULL != pstDoc)
  {
    yyjson_val *pstRoot = yyjson_doc_get_root(pstDoc);
    yyjson_val *pstText =
        ((NULL != pstRoot) && yyjson_is_obj(pstRoot)) ? yyjson_obj_get(pstRoot, "text") : NULL;
    int iRc = DM_IO;

    if ((NULL != pstText) && yyjson_is_str(pstText))
    {
      const char *pcVal = yyjson_get_str(pstText);
      if (NULL != pcVal)
      {
        (void)snprintf(pcTextOut, uTextCap, "%s", pcVal);
        iRc = DM_SUCCESS;
      }
    }
    yyjson_doc_free(pstDoc);
    return iRc;
  }

  /* 非 JSON 纯文本响应兜底（去除首尾空白/换行） */
  {
    size_t uStart = 0u;
    size_t uEnd = uLen;
    size_t uCopy = 0u;

    while ((uStart < uEnd) && ((' ' == pcResp[uStart]) || ('\t' == pcResp[uStart]) ||
                               ('\r' == pcResp[uStart]) || ('\n' == pcResp[uStart])))
    {
      uStart++;
    }
    while ((uEnd > uStart) && ((' ' == pcResp[uEnd - 1u]) || ('\t' == pcResp[uEnd - 1u]) ||
                               ('\r' == pcResp[uEnd - 1u]) || ('\n' == pcResp[uEnd - 1u])))
    {
      uEnd--;
    }
    if (uEnd <= uStart)
    {
      return YW_ERR_VOICE_EMPTY;
    }
    uCopy = uEnd - uStart;
    if (uCopy >= uTextCap)
    {
      uCopy = uTextCap - 1u;
    }
    memcpy(pcTextOut, pcResp + uStart, uCopy);
    pcTextOut[uCopy] = '\0';
    return DM_SUCCESS;
  }
}

static void yw__asr_rm_gen_boundary(dm_out char acOut[YW__ASR_REMOTE_BOUNDARY_CAP])
{
  static const char s_acHex[] = "0123456789abcdef";
  uint8 au8Rand[8] = {0};
  char acHex[17] = {0};
  size_t uI = 0u;

  if (DM_SUCCESS != yw_plat_rand_bytes(au8Rand, sizeof(au8Rand)))
  {
    uint64 u64Now = dm_hrtime();
    memcpy(au8Rand, &u64Now, sizeof(au8Rand));
  }
  for (uI = 0u; uI < sizeof(au8Rand); uI++)
  {
    acHex[uI * 2u] = s_acHex[(au8Rand[uI] >> 4u) & 0x0Fu];
    acHex[uI * 2u + 1u] = s_acHex[au8Rand[uI] & 0x0Fu];
  }
  acHex[16] = '\0';
  (void)snprintf(acOut, YW__ASR_REMOTE_BOUNDARY_CAP, "----YiweiASRBoundary%s", acHex);
  return;
}

int yw_asr_remote_transcribe_ex(dm_in const yw_asr_remote_cfg_st *pstCfg,
                                dm_in const yw_pcm_buf_st *pstPcm, dm_in uint8 u8VoiceLang,
                                dm_in const char *pcPrompt, dm_in bool_t bPartial,
                                dm_in uint32 u32TimeoutOverrideMs, dm_out char *pcTextOut,
                                dm_in size_t uTextCap)
{
  char acBoundary[YW__ASR_REMOTE_BOUNDARY_CAP];
  char acContentType[128];
  char acPlainKey[YW__ASR_REMOTE_KEY_PLAIN_CAP];
  const char *pcModel = NULL;
  uint8 *pu8Body = NULL;
  size_t uBodyLen = 0u;
  char *pcResp = NULL;
  yw_http_mp_opt_st stOpt;
  uint32 u32EffTimeout = 0u;
  int32 i32HttpStatus = 0;
  int iRc = DM_SUCCESS;

  if ((NULL == pstCfg) || (NULL == pstPcm) || (NULL == pcTextOut) || (0u == uTextCap))
  {
    return DM_INVALID;
  }
  pcTextOut[0] = '\0';
  if (DM_TRUE != yw_asr_remote_is_active(pstCfg))
  {
    return YW_ERR_NON_HTTPS;
  }

  yw__asr_rm_gen_boundary(acBoundary);
  (void)snprintf(acContentType, sizeof(acContentType), "multipart/form-data; boundary=%s",
                 acBoundary);

  pcModel = yw_asr_remote_select_model(pstCfg, bPartial);
  iRc = yw_asr_remote_build_multipart(pstPcm, pcModel, u8VoiceLang, pcPrompt, acBoundary, &pu8Body,
                                      &uBodyLen);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }

  pcResp = (char *)dm_calloc_tag(1u, YW__ASR_REMOTE_RESP_CAP, YW_MEM_TAG_ASR);
  if (NULL == pcResp)
  {
    yw_asr_remote_buf_free(pu8Body);
    return DM_ALLOC;
  }

  memset(acPlainKey, 0, sizeof(acPlainKey));
  if ('\0' != pstCfg->acApiKeyEnc[0])
  {
    iRc = yw_plat_secret_unprotect(pstCfg->acApiKeyEnc, acPlainKey, sizeof(acPlainKey));
    if (DM_SUCCESS != iRc)
    {
      DM_LOG_WARN("remote ASR api_key_enc unprotect failed (err=%d)", iRc);
      yw_plat_secure_zero(acPlainKey, sizeof(acPlainKey));
      dm_free_tag(pcResp);
      yw_asr_remote_buf_free(pu8Body);
      return iRc;
    }
  }
  else
  {
    char acOrigin[YW_ASR_REMOTE_URL_CAP];

    memset(acOrigin, 0, sizeof(acOrigin));
    if (DM_SUCCESS ==
        yw_asr_remote_canonical_origin(pstCfg->acEndpointUrl, acOrigin, sizeof(acOrigin)))
    {
      int iKcRc = yw_plat_secret_keychain_read(YW__ASR_REMOTE_KEYCHAIN_SVC, acOrigin, acPlainKey,
                                               sizeof(acPlainKey));
      if ((DM_SUCCESS != iKcRc) && (DM_NOT_FOUND != iKcRc))
      {
        DM_LOG_WARN("remote ASR keychain read failed (err=%d)", iKcRc);
        yw_plat_secure_zero(acPlainKey, sizeof(acPlainKey));
      }
    }
  }

  u32EffTimeout = (u32TimeoutOverrideMs > 0u) ? yw__asr_rm_clamp_timeout(u32TimeoutOverrideMs)
                                              : yw__asr_rm_clamp_timeout(pstCfg->u32TimeoutMs);
  if ((DM_TRUE == bPartial) && (u32EffTimeout > YW_ASR_REMOTE_PARTIAL_TIMEOUT_MAX_MS))
  {
    u32EffTimeout = YW_ASR_REMOTE_PARTIAL_TIMEOUT_MAX_MS;
  }

  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pcUrl = pstCfg->acEndpointUrl;
  stOpt.pcBearerAuth = ('\0' != acPlainKey[0]) ? acPlainKey : NULL;
  stOpt.pcContentType = acContentType;
  stOpt.pvBody = pu8Body;
  stOpt.uBodyLen = uBodyLen;
  stOpt.u32ConnectTimeoutMs = (YW_PLAT_HTTP_CONNECT_TIMEOUT_DEFAULT_MS < u32EffTimeout)
                                  ? YW_PLAT_HTTP_CONNECT_TIMEOUT_DEFAULT_MS
                                  : u32EffTimeout;
  stOpt.u32TimeoutMs = u32EffTimeout;

  iRc = yw_plat_http_post_multipart(&stOpt, pcResp, YW__ASR_REMOTE_RESP_CAP, &i32HttpStatus);
  /* 无论成功或失败，立刻擦零明文 API Key 内存 */
  yw_plat_secure_zero(acPlainKey, sizeof(acPlainKey));
  yw_asr_remote_buf_free(pu8Body);

  if (DM_SUCCESS != iRc)
  {
    DM_LOG_WARN("remote ASR HTTP request failed (err=%d, status=%d)", iRc, (int)i32HttpStatus);
    dm_free_tag(pcResp);
    return iRc;
  }
  if ((i32HttpStatus < 200) || (i32HttpStatus >= 300))
  {
    DM_LOG_WARN("remote ASR HTTP status %d", (int)i32HttpStatus);
    dm_free_tag(pcResp);
    return DM_IO;
  }

  iRc = yw_asr_remote_parse_response(pcResp, pcTextOut, uTextCap);
  dm_free_tag(pcResp);
  return iRc;
}
