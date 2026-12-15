/**
 ******************************************************************************
 * @file    yw_plat_http_win.c
 * @brief   Windows 原生 WinHTTP HTTPS 实现（显式 5 跳白名单、POST 禁重定向、防重解析点 .part）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.plat.http.win"
#include "yw_plat_http_common.h"
#include "yw_plat_rand.h"
#include "../proto/yw_err.h"
#include <dm.h>

#if defined(_WIN32)
#include <windows.h>
#include <winhttp.h>
#include <stdio.h>
#include <string.h>

#define YW__WINHTTP_CHUNK 16384u
#define YW__WINHTTP_PATH_MAX 3840u
#ifndef YW_VERSION_WSTR
#ifdef YW_VERSION_STR
#define YW__HTTP_WSTR2(s) L##s
#define YW__HTTP_WSTR(s) YW__HTTP_WSTR2(s)
#define YW_VERSION_WSTR YW__HTTP_WSTR(YW_VERSION_STR)
#else
#define YW_VERSION_WSTR L"0.2.0"
#endif
#endif

typedef struct yw__winhttp_req
{
  const char *pcUrl;
  const wchar_t *pwMethod;
  const char *pcBearerAuth;
  const char *pcContentType;
  const char *pcIfNoneMatch;
  const void *pvBody;
  size_t uBodyLen;
  const char *const *ppcAllowHost;
  uint32 u32AllowHostCnt;
  uint32 u32ConnectTimeoutMs;
  uint32 u32TimeoutMs;
  bool_t bAllowRedirect;
  bool_t bAllowLanHttp;
  HANDLE hOutFile;
  yw_http_prog_cb pfProg;
  void *pvUser;
  char *pcRespOut;
  size_t uRespCap;
  size_t uRespLen;
  int32 i32HttpStatus;
  char acRespEtag[128];
} yw__winhttp_req_st;

static int yw__winhttp_utf8_to_wide(dm_in const char *pcIn, dm_out wchar_t *pwOut,
                                    dm_in size_t uCap)
{
  int iNeed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, pcIn, -1, NULL, 0);
  if ((iNeed <= 0) || ((size_t)iNeed > uCap))
  {
    return (iNeed <= 0) ? DM_INVALID : DM_RANGE;
  }
  if (0 == MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, pcIn, -1, pwOut, (int)uCap))
  {
    return DM_INVALID;
  }
  return DM_SUCCESS;
}

static int yw__winhttp_wide_to_utf8(dm_in const wchar_t *pwIn, dm_out char *pcOut,
                                    dm_in size_t uCap)
{
  int iNeed = WideCharToMultiByte(CP_UTF8, 0u, pwIn, -1, NULL, 0, NULL, NULL);
  if ((iNeed <= 0) || ((size_t)iNeed > uCap))
  {
    return (iNeed <= 0) ? DM_INVALID : DM_RANGE;
  }
  if (0 == WideCharToMultiByte(CP_UTF8, 0u, pwIn, -1, pcOut, (int)uCap, NULL, NULL))
  {
    return DM_INVALID;
  }
  return DM_SUCCESS;
}

static int yw__winhttp_map_last_err(void)
{
  DWORD dwErr = GetLastError();
  if (ERROR_WINHTTP_TIMEOUT == dwErr)
  {
    return DM_TIMEOUT;
  }
  return DM_IO;
}

static int yw__winhttp_resolve_location(dm_in HINTERNET hReq, dm_in const char *pcCurUrl,
                                        dm_out char *pcNextOut, dm_in size_t uCap)
{
  wchar_t awLoc[YW_PLAT_HTTP_URL_MAX];
  char acLoc[YW_PLAT_HTTP_URL_MAX];
  DWORD dwBytes = (DWORD)sizeof(awLoc);

  memset(awLoc, 0, sizeof(awLoc));
  if (!WinHttpQueryHeaders(hReq, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, awLoc,
                           &dwBytes, WINHTTP_NO_HEADER_INDEX))
  {
    return YW_ERR_MODEL_HOST_DENY;
  }
  if (DM_SUCCESS != yw__winhttp_wide_to_utf8(awLoc, acLoc, sizeof(acLoc)))
  {
    return YW_ERR_MODEL_HOST_DENY;
  }
  if ('/' == acLoc[0])
  {
    const char *pcOriginEnd = pcCurUrl + 8u;
    size_t uOriginLen = 0u;
    int iWr = 0;
    if ('/' == acLoc[1])
    {
      return YW_ERR_MODEL_HOST_DENY;
    }
    while (('\0' != *pcOriginEnd) && ('/' != *pcOriginEnd) && ('?' != *pcOriginEnd) &&
           ('#' != *pcOriginEnd))
    {
      pcOriginEnd++;
    }
    uOriginLen = (size_t)(pcOriginEnd - pcCurUrl);
    iWr = snprintf(pcNextOut, uCap, "%.*s%s", (int)uOriginLen, pcCurUrl, acLoc);
    return ((iWr > 0) && ((size_t)iWr < uCap)) ? DM_SUCCESS : DM_RANGE;
  }
  {
    int iWr = snprintf(pcNextOut, uCap, "%s", acLoc);
    return ((iWr > 0) && ((size_t)iWr < uCap)) ? DM_SUCCESS : DM_RANGE;
  }
}

static int yw__winhttp_read_body(dm_in HINTERNET hReq, dm_io yw__winhttp_req_st *pstR)
{
  uint8 au8Chunk[YW__WINHTTP_CHUNK];
  size_t uOff = 0u;
  uint64 u64Done = 0u;
  DWORD dwRead = 0u;

  for (;;)
  {
    dwRead = 0u;
    if (!WinHttpReadData(hReq, au8Chunk, (DWORD)sizeof(au8Chunk), &dwRead))
    {
      return yw__winhttp_map_last_err();
    }
    if (0u == dwRead)
    {
      break;
    }
    if (INVALID_HANDLE_VALUE != pstR->hOutFile)
    {
      DWORD dwWr = 0u;
      if ((!WriteFile(pstR->hOutFile, au8Chunk, dwRead, &dwWr, NULL)) || (dwWr != dwRead))
      {
        return DM_IO;
      }
      u64Done += (uint64)dwRead;
      if ((NULL != pstR->pfProg) && (0 != pstR->pfProg(u64Done, 0u, pstR->pvUser)))
      {
        return DM_BUSY;
      }
    }
    else if (NULL != pstR->pcRespOut)
    {
      int iAppendRc =
          yw_plat_http_buf_append(pstR->pcRespOut, pstR->uRespCap, &uOff, au8Chunk, (size_t)dwRead);
      if (DM_SUCCESS != iAppendRc)
      {
        return iAppendRc;
      }
      pstR->uRespLen = uOff;
    }
  }
  return DM_SUCCESS;
}

static int yw__winhttp_add_headers(dm_in HINTERNET hReq, dm_in const yw__winhttp_req_st *pstR)
{
  if ((NULL != pstR->pcContentType) && ('\0' != pstR->pcContentType[0]))
  {
    char acCt[256];
    wchar_t awCt[256];
    int iWr = snprintf(acCt, sizeof(acCt), "Content-Type: %s\r\n", pstR->pcContentType);
    if ((iWr < 0) || ((size_t)iWr >= sizeof(acCt)))
    {
      return DM_RANGE;
    }
    if (DM_SUCCESS != yw__winhttp_utf8_to_wide(acCt, awCt, 256u))
    {
      return DM_INVALID;
    }
    (void)WinHttpAddRequestHeaders(hReq, awCt, (DWORD)-1L,
                                   WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
  }
  else if ((NULL != pstR->pvBody) && (pstR->uBodyLen > 0u))
  {
    (void)WinHttpAddRequestHeaders(hReq, L"Content-Type: application/json\r\n", (DWORD)-1L,
                                   WINHTTP_ADDREQ_FLAG_ADD);
  }
  if ((NULL != pstR->pcBearerAuth) && ('\0' != pstR->pcBearerAuth[0]))
  {
    char acAuth[560];
    wchar_t awAuth[560];
    int iWr = snprintf(acAuth, sizeof(acAuth), "Authorization: Bearer %s\r\n", pstR->pcBearerAuth);
    int iRc = DM_SUCCESS;
    if ((iWr < 0) || ((size_t)iWr >= sizeof(acAuth)))
    {
      yw_plat_secure_zero(acAuth, sizeof(acAuth));
      return DM_RANGE;
    }
    iRc = yw__winhttp_utf8_to_wide(acAuth, awAuth, 560u);
    if (DM_SUCCESS == iRc)
    {
      (void)WinHttpAddRequestHeaders(hReq, awAuth, (DWORD)-1L, WINHTTP_ADDREQ_FLAG_ADD);
    }
    yw_plat_secure_zero(acAuth, sizeof(acAuth));
    yw_plat_secure_zero(awAuth, sizeof(awAuth));
    if (DM_SUCCESS != iRc)
    {
      return iRc;
    }
  }
  if ((NULL != pstR->pcIfNoneMatch) && ('\0' != pstR->pcIfNoneMatch[0]))
  {
    char acEtag[160];
    wchar_t awEtag[160];
    int iWr = snprintf(acEtag, sizeof(acEtag), "If-None-Match: %s\r\n", pstR->pcIfNoneMatch);
    if ((iWr > 0) && ((size_t)iWr < sizeof(acEtag)) &&
        (DM_SUCCESS == yw__winhttp_utf8_to_wide(acEtag, awEtag, 160u)))
    {
      (void)WinHttpAddRequestHeaders(hReq, awEtag, (DWORD)-1L, WINHTTP_ADDREQ_FLAG_ADD);
    }
  }
  return DM_SUCCESS;
}

static int yw__winhttp_one_hop(dm_in HINTERNET hSess, dm_in const char *pcCurUrl,
                               dm_io yw__winhttp_req_st *pstR, dm_out char *pcNextUrl,
                               dm_in size_t uNextCap, dm_out bool_t *pbRedirected)
{
  wchar_t awUrl[YW_PLAT_HTTP_URL_MAX];
  wchar_t awHost[256];
  wchar_t awPath[YW__WINHTTP_PATH_MAX];
  URL_COMPONENTSW stUc;
  HINTERNET hConn = NULL;
  HINTERNET hReq = NULL;
  DWORD dwOpt = WINHTTP_DISABLE_REDIRECTS;
  DWORD dwReqFlags = WINHTTP_FLAG_SECURE;
  DWORD dwStatus = 0u;
  DWORD dwStatusLen = (DWORD)sizeof(dwStatus);
  int iRc = DM_IO;

  *pbRedirected = DM_FALSE;
  pcNextUrl[0] = '\0';
  if (DM_SUCCESS != yw__winhttp_utf8_to_wide(pcCurUrl, awUrl, YW_PLAT_HTTP_URL_MAX))
  {
    return DM_INVALID;
  }
  memset(&stUc, 0, sizeof(stUc));
  stUc.dwStructSize = (DWORD)sizeof(stUc);
  stUc.lpszHostName = awHost;
  stUc.dwHostNameLength = 256u;
  stUc.lpszUrlPath = awPath;
  stUc.dwUrlPathLength = YW__WINHTTP_PATH_MAX;
  if (!WinHttpCrackUrl(awUrl, 0u, 0u, &stUc))
  {
    return YW_ERR_NON_HTTPS;
  }
  if (INTERNET_SCHEME_HTTPS == stUc.nScheme)
  {
    dwReqFlags = WINHTTP_FLAG_SECURE;
  }
  else if ((INTERNET_SCHEME_HTTP == stUc.nScheme) && (DM_TRUE == pstR->bAllowLanHttp))
  {
    dwReqFlags = 0u;
  }
  else
  {
    return YW_ERR_NON_HTTPS;
  }
  if (pstR->uBodyLen > 0x7FFFFFFFu)
  {
    return DM_RANGE;
  }

  hConn = WinHttpConnect(hSess, awHost, stUc.nPort, 0u);
  if (NULL == hConn)
  {
    return yw__winhttp_map_last_err();
  }
  hReq = WinHttpOpenRequest(hConn, pstR->pwMethod, awPath, NULL, WINHTTP_NO_REFERER,
                            WINHTTP_DEFAULT_ACCEPT_TYPES, dwReqFlags);
  if (NULL == hReq)
  {
    iRc = yw__winhttp_map_last_err();
    (void)WinHttpCloseHandle(hConn);
    return iRc;
  }
  (void)WinHttpSetOption(hReq, WINHTTP_OPTION_DISABLE_FEATURE, &dwOpt, (DWORD)sizeof(dwOpt));
  {
    DWORD dwReqTo =
        (0u == pstR->u32TimeoutMs) ? YW_PLAT_HTTP_TIMEOUT_DEFAULT_MS : pstR->u32TimeoutMs;
    DWORD dwConnTo = (0u == pstR->u32ConnectTimeoutMs) ? dwReqTo : pstR->u32ConnectTimeoutMs;
    (void)WinHttpSetTimeouts(hReq, (int)dwConnTo, (int)dwConnTo, (int)dwReqTo, (int)dwReqTo);
#if defined(WINHTTP_OPTION_RECEIVE_RESPONSE_TIMEOUT)
    (void)WinHttpSetOption(hReq, WINHTTP_OPTION_RECEIVE_RESPONSE_TIMEOUT, &dwReqTo,
                           (DWORD)sizeof(dwReqTo));
#endif
  }
  iRc = yw__winhttp_add_headers(hReq, pstR);
  if (DM_SUCCESS != iRc)
  {
    (void)WinHttpCloseHandle(hReq);
    (void)WinHttpCloseHandle(hConn);
    return iRc;
  }

  if (!WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0u, (LPVOID)(uintptr_t)pstR->pvBody,
                          (DWORD)pstR->uBodyLen, (DWORD)pstR->uBodyLen, 0u) ||
      !WinHttpReceiveResponse(hReq, NULL))
  {
    iRc = yw__winhttp_map_last_err();
  }
  else
  {
    if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &dwStatus, &dwStatusLen,
                            WINHTTP_NO_HEADER_INDEX))
    {
      pstR->i32HttpStatus = (int32)dwStatus;
    }
    {
      wchar_t awEtag[128];
      DWORD dwEtagBytes = (DWORD)sizeof(awEtag);
      memset(awEtag, 0, sizeof(awEtag));
      if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_ETAG, WINHTTP_HEADER_NAME_BY_INDEX, awEtag,
                              &dwEtagBytes, WINHTTP_NO_HEADER_INDEX))
      {
        (void)yw__winhttp_wide_to_utf8(awEtag, pstR->acRespEtag, sizeof(pstR->acRespEtag));
      }
    }
    if (DM_TRUE == yw_plat_http_is_redirect((int32)dwStatus))
    {
      if (DM_FALSE == pstR->bAllowRedirect)
      {
        iRc = YW_ERR_MODEL_HOST_DENY;
      }
      else
      {
        iRc = yw__winhttp_resolve_location(hReq, pcCurUrl, pcNextUrl, uNextCap);
        if (DM_SUCCESS == iRc)
        {
          *pbRedirected = DM_TRUE;
        }
      }
    }
    else
    {
      iRc = yw__winhttp_read_body(hReq, pstR);
    }
  }

  (void)WinHttpCloseHandle(hReq);
  (void)WinHttpCloseHandle(hConn);
  return iRc;
}

static int yw__winhttp_exec(dm_io yw__winhttp_req_st *pstR)
{
  char acCurUrl[YW_PLAT_HTTP_URL_MAX];
  char acNextUrl[YW_PLAT_HTTP_URL_MAX];
  HINTERNET hSess = NULL;
  DWORD dwAccess = WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY;
  DWORD dwTo = (0u == pstR->u32TimeoutMs) ? YW_PLAT_HTTP_TIMEOUT_DEFAULT_MS : pstR->u32TimeoutMs;
  DWORD dwConnTo = (0u == pstR->u32ConnectTimeoutMs) ? dwTo : pstR->u32ConnectTimeoutMs;
  uint32 u32Hop = 0u;
  int iRc = DM_IO;

  if (snprintf(acCurUrl, sizeof(acCurUrl), "%s", pstR->pcUrl) >= (int)sizeof(acCurUrl))
  {
    return DM_RANGE;
  }
  /* 局域网/回环 http:// 直连不绕经系统代理，防止代理软件拦截 127.0.0.1 / 192.168.* */
  if ((DM_TRUE == pstR->bAllowLanHttp) && (0 == strncmp(acCurUrl, "http://", 7u)))
  {
    dwAccess = WINHTTP_ACCESS_TYPE_NO_PROXY;
  }
  hSess = WinHttpOpen(L"Yiwei_C/" YW_VERSION_WSTR, dwAccess, WINHTTP_NO_PROXY_NAME,
                      WINHTTP_NO_PROXY_BYPASS, 0u);
  if (NULL == hSess)
  {
    return DM_IO;
  }
  (void)WinHttpSetTimeouts(hSess, (int)dwConnTo, (int)dwConnTo, (int)dwTo, (int)dwTo);

  for (u32Hop = 0u; u32Hop <= YW_PLAT_HTTP_MAX_HOPS; u32Hop++)
  {
    bool_t bRedirected = DM_FALSE;
    iRc = yw__winhttp_one_hop(hSess, acCurUrl, pstR, acNextUrl, sizeof(acNextUrl), &bRedirected);
    if (DM_SUCCESS != iRc)
    {
      break;
    }
    if (DM_FALSE == bRedirected)
    {
      break;
    }
    if (u32Hop >= YW_PLAT_HTTP_MAX_HOPS)
    {
      iRc = YW_ERR_MODEL_HOST_DENY;
      break;
    }
    iRc = yw_plat_http_check_url(acNextUrl, pstR->ppcAllowHost, pstR->u32AllowHostCnt);
    if (DM_SUCCESS != iRc)
    {
      break;
    }
    (void)snprintf(acCurUrl, sizeof(acCurUrl), "%s", acNextUrl);
  }

  (void)WinHttpCloseHandle(hSess);
  return iRc;
}

static HANDLE yw__winhttp_open_part_safe(dm_in const wchar_t *pwPart, dm_out int *piErrOut)
{
  DWORD dwAttr = GetFileAttributesW(pwPart);
  HANDLE hFile = INVALID_HANDLE_VALUE;
  FILE_BASIC_INFO stBasic;

  *piErrOut = DM_IO;
  if ((INVALID_FILE_ATTRIBUTES != dwAttr) &&
      (0u != (dwAttr & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))))
  {
    *piErrOut = DM_PERM;
    return INVALID_HANDLE_VALUE;
  }
  hFile = CreateFileW(pwPart, GENERIC_WRITE | FILE_READ_ATTRIBUTES, 0u, NULL, CREATE_ALWAYS,
                      FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
  if (INVALID_HANDLE_VALUE == hFile)
  {
    return INVALID_HANDLE_VALUE;
  }
  memset(&stBasic, 0, sizeof(stBasic));
  if ((!GetFileInformationByHandleEx(hFile, FileBasicInfo, &stBasic, (DWORD)sizeof(stBasic))) ||
      (0u != (stBasic.FileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))))
  {
    (void)CloseHandle(hFile);
    *piErrOut = DM_PERM;
    return INVALID_HANDLE_VALUE;
  }
  *piErrOut = DM_SUCCESS;
  return hFile;
}

int yw_plat_http_download(dm_in const yw_http_dl_opt_st *pstOpt)
{
  wchar_t awPart[YW_PLAT_HTTP_URL_MAX];
  yw__winhttp_req_st stReq;
  int iOpenErr = DM_SUCCESS;
  int iRc = DM_SUCCESS;

  iRc = yw_plat_http_prep_download(pstOpt);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  iRc = yw__winhttp_utf8_to_wide(pstOpt->pcDestPartPath, awPart, YW_PLAT_HTTP_URL_MAX);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  memset(&stReq, 0, sizeof(stReq));
  stReq.pcUrl = pstOpt->pcUrl;
  stReq.pwMethod = L"GET";
  stReq.ppcAllowHost = pstOpt->ppcAllowHost;
  stReq.u32AllowHostCnt = pstOpt->u32AllowHostCnt;
  stReq.u32TimeoutMs = pstOpt->u32TimeoutMs;
  stReq.bAllowRedirect = DM_TRUE;
  stReq.pfProg = pstOpt->pfProg;
  stReq.pvUser = pstOpt->pvUser;
  stReq.hOutFile = yw__winhttp_open_part_safe(awPart, &iOpenErr);
  if (INVALID_HANDLE_VALUE == stReq.hOutFile)
  {
    return iOpenErr;
  }
  iRc = yw__winhttp_exec(&stReq);
  if ((DM_SUCCESS == iRc) && (stReq.i32HttpStatus >= 200) && (stReq.i32HttpStatus < 300))
  {
    (void)FlushFileBuffers(stReq.hOutFile);
  }
  (void)CloseHandle(stReq.hOutFile);
  if ((DM_SUCCESS != iRc) || (stReq.i32HttpStatus < 200) || (stReq.i32HttpStatus >= 300))
  {
    (void)DeleteFileW(awPart);
    return (DM_SUCCESS == iRc) ? DM_IO : iRc;
  }
  return DM_SUCCESS;
}

int yw_plat_http_get_ex(dm_in const yw_http_get_opt_st *pstOpt, dm_out uint8 *pu8RespOut,
                        dm_in size_t uRespCap, dm_out yw_http_resp_meta_st *pstMetaOut)
{
  yw__winhttp_req_st stReq;
  int iRc = DM_SUCCESS;

  iRc = yw_plat_http_prep_get(pstOpt, pu8RespOut, uRespCap, pstMetaOut);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  memset(&stReq, 0, sizeof(stReq));
  stReq.pcUrl = pstOpt->pcUrl;
  stReq.pwMethod = L"GET";
  stReq.pcIfNoneMatch = pstOpt->pcIfNoneMatch;
  stReq.ppcAllowHost = pstOpt->ppcAllowHost;
  stReq.u32AllowHostCnt = pstOpt->u32AllowHostCnt;
  stReq.u32TimeoutMs = pstOpt->u32TimeoutMs;
  stReq.bAllowRedirect = DM_TRUE;
  stReq.hOutFile = INVALID_HANDLE_VALUE;
  stReq.pcRespOut = (char *)pu8RespOut;
  stReq.uRespCap = uRespCap;
  iRc = yw__winhttp_exec(&stReq);
  if (NULL != pstMetaOut)
  {
    pstMetaOut->i32HttpStatus = stReq.i32HttpStatus;
    pstMetaOut->uBodyLen = stReq.uRespLen;
    memcpy(pstMetaOut->acEtag, stReq.acRespEtag, sizeof(pstMetaOut->acEtag));
  }
  return iRc;
}

int yw_plat_http_post_multipart(dm_in const yw_http_mp_opt_st *pstOpt, dm_out char *pcRespOut,
                                dm_in size_t uRespCap, dm_out int32 *pi32HttpStatus)
{
  yw__winhttp_req_st stReq;
  uint32 u32ReqTo = 0u;
  uint32 u32ConnTo = 0u;
  int iRc = DM_SUCCESS;

  iRc = yw_plat_http_prep_post_multipart(pstOpt, pcRespOut, uRespCap, pi32HttpStatus, &u32ConnTo,
                                         &u32ReqTo);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  memset(&stReq, 0, sizeof(stReq));
  stReq.pcUrl = pstOpt->pcUrl;
  stReq.pwMethod = L"POST";
  stReq.pcBearerAuth = pstOpt->pcBearerAuth;
  stReq.pcContentType = pstOpt->pcContentType;
  stReq.pvBody = pstOpt->pvBody;
  stReq.uBodyLen = pstOpt->uBodyLen;
  stReq.u32ConnectTimeoutMs = u32ConnTo;
  stReq.u32TimeoutMs = u32ReqTo;
  stReq.bAllowRedirect = DM_FALSE; /* POST 严禁重定向以防 Authorization: Bearer 泄漏 */
  stReq.bAllowLanHttp = DM_TRUE;
  stReq.hOutFile = INVALID_HANDLE_VALUE;
  stReq.pcRespOut = pcRespOut;
  stReq.uRespCap = uRespCap;
  iRc = yw__winhttp_exec(&stReq);
  if (NULL != pi32HttpStatus)
  {
    *pi32HttpStatus = stReq.i32HttpStatus;
  }
  return iRc;
}
#endif
