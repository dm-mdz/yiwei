/**
 ******************************************************************************
 * @file    yw_plat_http_linux.c
 * @brief   Linux 原生 libcurl HTTPS 实现（5 跳显式白名单、POST 禁重定向、O_NOFOLLOW .part）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.plat.http.linux"
#include "yw_plat_http_common.h"
#include "yw_plat_rand.h"
#include "../proto/yw_err.h"
#include <dm.h>

#if defined(__linux__)
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#if defined(YW_HAVE_LIBCURL)
#include <curl/curl.h>
#include <stdio.h>

typedef struct yw__curl_sink
{
  int iFd;
  char *pcBuf;
  size_t uOff;
  size_t uCap;
  uint64 u64Done;
  yw_http_prog_cb pfProg;
  void *pvUser;
  int iErr;
  char acRespEtag[128];
} yw__curl_sink_st;

static bool_t yw__curl_is_etag_prefix(dm_in const char *pcLine, dm_in size_t uLen)
{
  static const char s_acLow[] = "etag:";
  size_t uI = 0u;

  if (uLen < 5u)
  {
    return DM_FALSE;
  }
  for (uI = 0u; uI < 5u; uI++)
  {
    char cCh = pcLine[uI];
    if ((cCh >= 'A') && (cCh <= 'Z'))
    {
      cCh = (char)(cCh + ('a' - 'A'));
    }
    if (cCh != s_acLow[uI])
    {
      return DM_FALSE;
    }
  }
  return DM_TRUE;
}

static size_t yw__curl_header_cb(dm_in char *pcBuf, dm_in size_t uSize, dm_in size_t uNmemb,
                                 dm_io void *pvUser)
{
  yw__curl_sink_st *pstS = (yw__curl_sink_st *)pvUser;
  size_t uTotal = uSize * uNmemb;

  if ((NULL != pstS) && (DM_TRUE == yw__curl_is_etag_prefix(pcBuf, uTotal)))
  {
    size_t uStart = 5u;
    size_t uEnd = uTotal;
    size_t uCopy = 0u;
    while ((uStart < uEnd) && ((' ' == pcBuf[uStart]) || ('\t' == pcBuf[uStart])))
    {
      uStart++;
    }
    while ((uEnd > uStart) && (('\r' == pcBuf[uEnd - 1u]) || ('\n' == pcBuf[uEnd - 1u]) ||
                               (' ' == pcBuf[uEnd - 1u]) || ('\t' == pcBuf[uEnd - 1u])))
    {
      uEnd--;
    }
    uCopy = uEnd - uStart;
    if (uCopy >= sizeof(pstS->acRespEtag))
    {
      uCopy = sizeof(pstS->acRespEtag) - 1u;
    }
    if (uCopy > 0u)
    {
      memcpy(pstS->acRespEtag, pcBuf + uStart, uCopy);
    }
    pstS->acRespEtag[uCopy] = '\0';
  }
  return uTotal;
}

static void yw__curl_free_slist_wipe(dm_io struct curl_slist *pstList)
{
  struct curl_slist *pstCur = pstList;

  while (NULL != pstCur)
  {
    if (NULL != pstCur->data)
    {
      yw_plat_secure_zero(pstCur->data, strlen(pstCur->data));
    }
    pstCur = pstCur->next;
  }
  if (NULL != pstList)
  {
    curl_slist_free_all(pstList);
  }
  return;
}

static void yw__curl_set_https_only(dm_io CURL *pstCurl)
{
#if defined(LIBCURL_VERSION_NUM) && (LIBCURL_VERSION_NUM >= 0x075500)
  (void)curl_easy_setopt(pstCurl, CURLOPT_PROTOCOLS_STR, "https");
#else
  (void)curl_easy_setopt(pstCurl, CURLOPT_PROTOCOLS, (long)CURLPROTO_HTTPS);
#endif
  (void)curl_easy_setopt(pstCurl, CURLOPT_FOLLOWLOCATION, 0L);
  return;
}

static size_t yw__curl_write_cb(dm_in void *pvData, dm_in size_t uSize, dm_in size_t uNmemb,
                                dm_io void *pvUser)
{
  yw__curl_sink_st *pstS = (yw__curl_sink_st *)pvUser;
  size_t uBytes = 0u;

  if (NULL == pstS)
  {
    return 0u;
  }
  if ((uSize > 0u) && (uNmemb > (SIZE_MAX / uSize)))
  {
    pstS->iErr = DM_OVERFLOW;
    return 0u;
  }
  uBytes = uSize * uNmemb;

  if (pstS->iFd >= 0)
  {
    const uint8 *pu8Cur = (const uint8 *)pvData;
    size_t uLeft = uBytes;
    while (uLeft > 0u)
    {
      ssize_t iWr = write(pstS->iFd, pu8Cur, uLeft);
      if (iWr > 0)
      {
        pu8Cur += (size_t)iWr;
        uLeft -= (size_t)iWr;
      }
      else if ((iWr < 0) && (EINTR == errno))
      {
        continue;
      }
      else
      {
        pstS->iErr = DM_IO;
        return 0u;
      }
    }
    pstS->u64Done += (uint64)uBytes;
    if ((NULL != pstS->pfProg) && (0 != pstS->pfProg(pstS->u64Done, 0u, pstS->pvUser)))
    {
      pstS->iErr = DM_BUSY;
      return 0u;
    }
    return uBytes;
  }
  if (NULL != pstS->pcBuf)
  {
    int iAppendRc = yw_plat_http_buf_append(pstS->pcBuf, pstS->uCap, &pstS->uOff, pvData, uBytes);
    if (DM_SUCCESS != iAppendRc)
    {
      pstS->iErr = iAppendRc;
      return 0u;
    }
  }
  return uBytes;
}

static int yw__curl_next_hop_url(dm_io CURL *pstCurl, dm_in const char *const *ppcAllow,
                                 dm_in uint32 u32AllowCnt, dm_out char *pcNextUrl,
                                 dm_in size_t uCap)
{
  char *pcLoc = NULL;
  int iWr = 0;

  if ((CURLE_OK != curl_easy_getinfo(pstCurl, CURLINFO_REDIRECT_URL, &pcLoc)) || (NULL == pcLoc) ||
      ('\0' == pcLoc[0]))
  {
    return YW_ERR_MODEL_HOST_DENY;
  }
  iWr = snprintf(pcNextUrl, uCap, "%s", pcLoc);
  if ((iWr <= 0) || ((size_t)iWr >= uCap))
  {
    return DM_RANGE;
  }
  return yw_plat_http_check_url(pcNextUrl, ppcAllow, u32AllowCnt);
}

int yw_plat_http_download(dm_in const yw_http_dl_opt_st *pstOpt)
{
  char acCurUrl[YW_PLAT_HTTP_URL_MAX];
  char acNextUrl[YW_PLAT_HTTP_URL_MAX];
  yw__curl_sink_st stSink;
  long lToMs = 0;
  long lLowSec = 0;
  long lCode = 0;
  uint32 u32Hop = 0u;
  int iRc = DM_SUCCESS;

  iRc = yw_plat_http_prep_download(pstOpt);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  if (snprintf(acCurUrl, sizeof(acCurUrl), "%s", pstOpt->pcUrl) >= (int)sizeof(acCurUrl))
  {
    return DM_RANGE;
  }

  memset(&stSink, 0, sizeof(stSink));
  stSink.iFd =
      open(pstOpt->pcDestPartPath, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (stSink.iFd < 0)
  {
    return (ELOOP == errno) ? DM_PERM : DM_IO;
  }
  stSink.pfProg = pstOpt->pfProg;
  stSink.pvUser = pstOpt->pvUser;
  lToMs =
      (long)((0u == pstOpt->u32TimeoutMs) ? YW_PLAT_HTTP_TIMEOUT_DEFAULT_MS : pstOpt->u32TimeoutMs);
  lLowSec = (lToMs >= 1000L) ? (lToMs / 1000L) : 1L;

  for (u32Hop = 0u; u32Hop <= YW_PLAT_HTTP_MAX_HOPS; u32Hop++)
  {
    CURL *pstCurl = curl_easy_init();
    CURLcode eRes = CURLE_OK;

    if (NULL == pstCurl)
    {
      iRc = DM_ALLOC;
      break;
    }
    lCode = 0;
    stSink.iErr = DM_SUCCESS;
    yw__curl_set_https_only(pstCurl);
    curl_easy_setopt(pstCurl, CURLOPT_URL, acCurUrl);
    curl_easy_setopt(pstCurl, CURLOPT_CONNECTTIMEOUT_MS, lToMs);
    curl_easy_setopt(pstCurl, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(pstCurl, CURLOPT_LOW_SPEED_TIME, lLowSec);
    curl_easy_setopt(pstCurl, CURLOPT_WRITEFUNCTION, yw__curl_write_cb);
    curl_easy_setopt(pstCurl, CURLOPT_WRITEDATA, &stSink);
    eRes = curl_easy_perform(pstCurl);
    (void)curl_easy_getinfo(pstCurl, CURLINFO_RESPONSE_CODE, &lCode);

    if ((CURLE_OK == eRes) && (DM_TRUE == yw_plat_http_is_redirect((int32)lCode)))
    {
      if (u32Hop >= YW_PLAT_HTTP_MAX_HOPS)
      {
        iRc = YW_ERR_MODEL_HOST_DENY;
        curl_easy_cleanup(pstCurl);
        break;
      }
      iRc = yw__curl_next_hop_url(pstCurl, pstOpt->ppcAllowHost, pstOpt->u32AllowHostCnt, acNextUrl,
                                  sizeof(acNextUrl));
      curl_easy_cleanup(pstCurl);
      if (DM_SUCCESS != iRc)
      {
        break;
      }
      if (0 != ftruncate(stSink.iFd, 0))
      {
        iRc = DM_IO;
        break;
      }
      (void)lseek(stSink.iFd, 0, SEEK_SET);
      stSink.u64Done = 0u;
      (void)snprintf(acCurUrl, sizeof(acCurUrl), "%s", acNextUrl);
      continue;
    }

    curl_easy_cleanup(pstCurl);
    if (DM_SUCCESS != stSink.iErr)
    {
      iRc = stSink.iErr;
    }
    else if (CURLE_OPERATION_TIMEDOUT == eRes)
    {
      iRc = DM_TIMEOUT;
    }
    else if ((CURLE_OK != eRes) || (lCode < 200) || (lCode >= 300))
    {
      iRc = DM_IO;
    }
    break;
  }

  if (DM_SUCCESS == iRc)
  {
    (void)fsync(stSink.iFd);
  }
  (void)close(stSink.iFd);
  if (DM_SUCCESS != iRc)
  {
    (void)unlink(pstOpt->pcDestPartPath);
  }
  return iRc;
}

int yw_plat_http_get_ex(dm_in const yw_http_get_opt_st *pstOpt, dm_out uint8 *pu8RespOut,
                        dm_in size_t uRespCap, dm_out yw_http_resp_meta_st *pstMetaOut)
{
  char acCurUrl[YW_PLAT_HTTP_URL_MAX];
  char acNextUrl[YW_PLAT_HTTP_URL_MAX];
  yw__curl_sink_st stSink;
  long lToMs = 0;
  long lCode = 0;
  uint32 u32Hop = 0u;
  int iRc = DM_SUCCESS;

  iRc = yw_plat_http_prep_get(pstOpt, pu8RespOut, uRespCap, pstMetaOut);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  if (snprintf(acCurUrl, sizeof(acCurUrl), "%s", pstOpt->pcUrl) >= (int)sizeof(acCurUrl))
  {
    return DM_RANGE;
  }

  lToMs =
      (long)((0u == pstOpt->u32TimeoutMs) ? YW_PLAT_HTTP_TIMEOUT_DEFAULT_MS : pstOpt->u32TimeoutMs);
  for (u32Hop = 0u; u32Hop <= YW_PLAT_HTTP_MAX_HOPS; u32Hop++)
  {
    CURL *pstCurl = curl_easy_init();
    struct curl_slist *pstHdrs = NULL;
    CURLcode eRes = CURLE_OK;

    if (NULL == pstCurl)
    {
      return DM_ALLOC;
    }
    memset(&stSink, 0, sizeof(stSink));
    stSink.iFd = -1;
    stSink.pcBuf = (char *)pu8RespOut;
    stSink.uCap = uRespCap;
    pu8RespOut[0] = 0u;

    if ((NULL != pstOpt->pcIfNoneMatch) && ('\0' != pstOpt->pcIfNoneMatch[0]))
    {
      char acEtag[160];
      (void)snprintf(acEtag, sizeof(acEtag), "If-None-Match: %s", pstOpt->pcIfNoneMatch);
      pstHdrs = curl_slist_append(pstHdrs, acEtag);
      curl_easy_setopt(pstCurl, CURLOPT_HTTPHEADER, pstHdrs);
    }
    yw__curl_set_https_only(pstCurl);
    curl_easy_setopt(pstCurl, CURLOPT_URL, acCurUrl);
    curl_easy_setopt(pstCurl, CURLOPT_CONNECTTIMEOUT_MS, lToMs);
    curl_easy_setopt(pstCurl, CURLOPT_TIMEOUT_MS, lToMs);
    curl_easy_setopt(pstCurl, CURLOPT_HEADERFUNCTION, yw__curl_header_cb);
    curl_easy_setopt(pstCurl, CURLOPT_HEADERDATA, &stSink);
    curl_easy_setopt(pstCurl, CURLOPT_WRITEFUNCTION, yw__curl_write_cb);
    curl_easy_setopt(pstCurl, CURLOPT_WRITEDATA, &stSink);
    eRes = curl_easy_perform(pstCurl);
    (void)curl_easy_getinfo(pstCurl, CURLINFO_RESPONSE_CODE, &lCode);
    if (NULL != pstHdrs)
    {
      curl_slist_free_all(pstHdrs);
    }

    if ((CURLE_OK == eRes) && (DM_TRUE == yw_plat_http_is_redirect((int32)lCode)))
    {
      if (u32Hop >= YW_PLAT_HTTP_MAX_HOPS)
      {
        curl_easy_cleanup(pstCurl);
        return YW_ERR_MODEL_HOST_DENY;
      }
      iRc = yw__curl_next_hop_url(pstCurl, pstOpt->ppcAllowHost, pstOpt->u32AllowHostCnt, acNextUrl,
                                  sizeof(acNextUrl));
      curl_easy_cleanup(pstCurl);
      if (DM_SUCCESS != iRc)
      {
        return iRc;
      }
      (void)snprintf(acCurUrl, sizeof(acCurUrl), "%s", acNextUrl);
      continue;
    }

    curl_easy_cleanup(pstCurl);
    if (NULL != pstMetaOut)
    {
      pstMetaOut->i32HttpStatus = (int32)lCode;
      pstMetaOut->uBodyLen = stSink.uOff;
      memcpy(pstMetaOut->acEtag, stSink.acRespEtag, sizeof(pstMetaOut->acEtag));
    }
    if (DM_SUCCESS != stSink.iErr)
    {
      return stSink.iErr;
    }
    if (CURLE_OPERATION_TIMEDOUT == eRes)
    {
      return DM_TIMEOUT;
    }
    return (CURLE_OK == eRes) ? DM_SUCCESS : DM_IO;
  }
  return YW_ERR_MODEL_HOST_DENY;
}

int yw_plat_http_post_multipart(dm_in const yw_http_mp_opt_st *pstOpt, dm_out char *pcRespOut,
                                dm_in size_t uRespCap, dm_out int32 *pi32HttpStatus)
{
  CURL *pstCurl = NULL;
  struct curl_slist *pstHdrs = NULL;
  yw__curl_sink_st stSink;
  CURLcode eRes = CURLE_OK;
  uint32 u32ReqTo = 0u;
  uint32 u32ConnTo = 0u;
  long lCode = 0;
  char acCt[256];
  int iRc = DM_SUCCESS;

  iRc = yw_plat_http_prep_post_multipart(pstOpt, pcRespOut, uRespCap, pi32HttpStatus, &u32ConnTo,
                                         &u32ReqTo);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  memset(&stSink, 0, sizeof(stSink));
  stSink.iFd = -1;
  stSink.pcBuf = pcRespOut;
  stSink.uCap = uRespCap;
  pstCurl = curl_easy_init();
  if (NULL == pstCurl)
  {
    return DM_ALLOC;
  }
  (void)snprintf(acCt, sizeof(acCt), "Content-Type: %s", pstOpt->pcContentType);
  pstHdrs = curl_slist_append(pstHdrs, acCt);
  if ((NULL != pstOpt->pcBearerAuth) && ('\0' != pstOpt->pcBearerAuth[0]))
  {
    char acAuth[560];
    int iWr = snprintf(acAuth, sizeof(acAuth), "Authorization: Bearer %s", pstOpt->pcBearerAuth);
    if ((iWr < 0) || ((size_t)iWr >= sizeof(acAuth)))
    {
      yw_plat_secure_zero(acAuth, sizeof(acAuth));
      yw__curl_free_slist_wipe(pstHdrs);
      curl_easy_cleanup(pstCurl);
      return DM_RANGE;
    }
    pstHdrs = curl_slist_append(pstHdrs, acAuth);
    yw_plat_secure_zero(acAuth, sizeof(acAuth));
  }
#if defined(LIBCURL_VERSION_NUM) && (LIBCURL_VERSION_NUM >= 0x075500)
  (void)curl_easy_setopt(pstCurl, CURLOPT_PROTOCOLS_STR, "http,https");
#else
  (void)curl_easy_setopt(pstCurl, CURLOPT_PROTOCOLS, (long)(CURLPROTO_HTTP | CURLPROTO_HTTPS));
#endif
  (void)curl_easy_setopt(pstCurl, CURLOPT_FOLLOWLOCATION, 0L);
  if (0 == strncmp(pstOpt->pcUrl, "http://", 7u))
  {
    (void)curl_easy_setopt(pstCurl, CURLOPT_NOPROXY, "*");
  }
  curl_easy_setopt(pstCurl, CURLOPT_URL, pstOpt->pcUrl);
  curl_easy_setopt(pstCurl, CURLOPT_HTTPHEADER, pstHdrs);
  curl_easy_setopt(pstCurl, CURLOPT_CONNECTTIMEOUT_MS, (long)u32ConnTo);
  curl_easy_setopt(pstCurl, CURLOPT_TIMEOUT_MS, (long)u32ReqTo);
  curl_easy_setopt(pstCurl, CURLOPT_POSTFIELDS, pstOpt->pvBody);
  curl_easy_setopt(pstCurl, CURLOPT_POSTFIELDSIZE, (long)pstOpt->uBodyLen);
  curl_easy_setopt(pstCurl, CURLOPT_WRITEFUNCTION, yw__curl_write_cb);
  curl_easy_setopt(pstCurl, CURLOPT_WRITEDATA, &stSink);
  eRes = curl_easy_perform(pstCurl);
  (void)curl_easy_getinfo(pstCurl, CURLINFO_RESPONSE_CODE, &lCode);
  yw__curl_free_slist_wipe(pstHdrs);
  curl_easy_cleanup(pstCurl);
  if (NULL != pi32HttpStatus)
  {
    *pi32HttpStatus = (int32)lCode;
  }
  if ((CURLE_OK == eRes) && (DM_TRUE == yw_plat_http_is_redirect((int32)lCode)))
  {
    return YW_ERR_MODEL_HOST_DENY;
  }
  if (DM_SUCCESS != stSink.iErr)
  {
    return stSink.iErr;
  }
  if (CURLE_OPERATION_TIMEDOUT == eRes)
  {
    return DM_TIMEOUT;
  }
  return (CURLE_OK == eRes) ? DM_SUCCESS : DM_IO;
}
#else
int yw_plat_http_download(dm_in const yw_http_dl_opt_st *pstOpt)
{
  (void)pstOpt;
  return DM_UNSUPPORTED;
}

int yw_plat_http_get_ex(dm_in const yw_http_get_opt_st *pstOpt, dm_out uint8 *pu8RespOut,
                        dm_in size_t uRespCap, dm_out yw_http_resp_meta_st *pstMetaOut)
{
  (void)pstOpt;
  (void)pu8RespOut;
  (void)uRespCap;
  (void)pstMetaOut;
  return DM_UNSUPPORTED;
}

int yw_plat_http_post_multipart(dm_in const yw_http_mp_opt_st *pstOpt, dm_out char *pcRespOut,
                                dm_in size_t uRespCap, dm_out int32 *pi32HttpStatus)
{
  (void)pstOpt;
  (void)pcRespOut;
  (void)uRespCap;
  (void)pi32HttpStatus;
  return DM_UNSUPPORTED;
}
#endif
#endif
