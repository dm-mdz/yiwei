/**
 ******************************************************************************
 * @file    yw_plat_verify.c
 * @brief   跨平台防 TOCTOU 单 fd 流式 SHA-256 文件校验与托管二进制代码签名核验实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.plat.verify"
#include "yw_plat_verify.h"
#include <dm.h>
#include <dm/log.h>
#include <dm/mem.h>
#include <dm/sha256.h>

#ifndef YW_MEM_TAG_PLAT
#define YW_MEM_TAG_PLAT 407
#endif

#include <stdlib.h> /* realpath */
#include <string.h> /* memset / strlen / memcpy */

#if defined(_WIN32)
#include <windows.h>
#include <softpub.h>
#include <wchar.h>
#include <wintrust.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <CommonCrypto/CommonDigest.h>
#include <CoreFoundation/CoreFoundation.h>
#include <Security/SecBase.h>
#include <Security/SecStaticCode.h>
#endif
#endif

#if defined(_WIN32)
static int yw__verify_win_utf8_to_wide(dm_in const char *pcUtf8, dm_out wchar_t *pwOut,
                                       dm_in size_t uCap)
{
  int iNeed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, pcUtf8, -1, NULL, 0);
  if ((iNeed <= 0) || ((size_t)iNeed > uCap))
  {
    return (iNeed <= 0) ? DM_INVALID : DM_RANGE;
  }
  if (0 == MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, pcUtf8, -1, pwOut, (int)uCap))
  {
    return DM_INVALID;
  }
  return DM_SUCCESS;
}
#endif

static void yw__verify_copy_head_chunk(dm_io yw_plat_file_hash_res_st *pstRes,
                                       dm_in const uint8 *pu8Buf, dm_in size_t uLen)
{
  size_t uRem = 0u;
  size_t uTake = 0u;

  if (pstRes->uHeadLen >= YW_PLAT_FILE_HEAD_MAX)
  {
    return;
  }
  uRem = YW_PLAT_FILE_HEAD_MAX - pstRes->uHeadLen;
  uTake = (uLen < uRem) ? uLen : uRem;
  memcpy(pstRes->au8Head + pstRes->uHeadLen, pu8Buf, uTake);
  pstRes->uHeadLen += uTake;
  return;
}

static int yw__verify_check_parent_dir_safe(dm_in const char *pcPath)
{
  char acParent[1024];
  size_t uLen = strlen(pcPath);
  char *pcSlash = NULL;

  if (uLen >= sizeof(acParent))
  {
    return DM_RANGE;
  }
  memcpy(acParent, pcPath, uLen + 1u);
  pcSlash = strrchr(acParent, '/');
#if defined(_WIN32)
  {
    char *pcBack = strrchr(acParent, '\\');
    if ((NULL != pcBack) && ((NULL == pcSlash) || (pcBack > pcSlash)))
    {
      pcSlash = pcBack;
    }
  }
#endif
  if (NULL == pcSlash)
  {
    return yw_plat_check_dir_safe(".");
  }
  if (pcSlash == acParent)
  {
    acParent[1] = '\0';
  }
#if defined(_WIN32)
  else if ((pcSlash == (acParent + 2)) && (':' == acParent[1]))
  {
    acParent[3] = '\0';
  }
#endif
  else
  {
    *pcSlash = '\0';
  }
  return yw_plat_check_dir_safe(acParent);
}

#if defined(__APPLE__)
typedef CC_SHA256_CTX yw__verify_sha_ctx_st;
static void yw__verify_sha_init(dm_out yw__verify_sha_ctx_st *pstSha)
{
  (void)CC_SHA256_Init(pstSha);
  return;
}
static void yw__verify_sha_update(dm_io yw__verify_sha_ctx_st *pstSha, dm_in const uint8 *pu8Buf,
                                  dm_in size_t uLen)
{
  (void)CC_SHA256_Update(pstSha, pu8Buf, (CC_LONG)uLen);
  return;
}
static void yw__verify_sha_final(dm_io yw__verify_sha_ctx_st *pstSha,
                                 dm_out uint8 au8Dig[DM_SHA256_DIGEST_SIZE])
{
  (void)CC_SHA256_Final(au8Dig, pstSha);
  return;
}
#else
typedef dm_sha256_ctx_t yw__verify_sha_ctx_st;
static void yw__verify_sha_init(dm_out yw__verify_sha_ctx_st *pstSha)
{
  dm_sha256_init(pstSha);
  return;
}
static void yw__verify_sha_update(dm_io yw__verify_sha_ctx_st *pstSha, dm_in const uint8 *pu8Buf,
                                  dm_in size_t uLen)
{
  (void)dm_sha256_update(pstSha, pu8Buf, uLen);
  return;
}
static void yw__verify_sha_final(dm_io yw__verify_sha_ctx_st *pstSha,
                                 dm_out uint8 au8Dig[DM_SHA256_DIGEST_SIZE])
{
  (void)dm_sha256_final(pstSha, au8Dig);
  return;
}
#endif

#if defined(_WIN32)
static int yw__verify_hash_file_os(dm_in const char *pcPath, dm_io uint8 *pu8Chunk,
                                   dm_io yw__verify_sha_ctx_st *pstSha,
                                   dm_io yw_plat_file_hash_res_st *pstRes)
{
  wchar_t awPath[1024];
  HANDLE hFile = INVALID_HANDLE_VALUE;
  BY_HANDLE_FILE_INFORMATION stInfo;
  BY_HANDLE_FILE_INFORMATION stEnd;
  uint64 u64SizeBegin = 0u;
  uint64 u64SizeEnd = 0u;
  int iRc = yw__verify_win_utf8_to_wide(pcPath, awPath, 1024u);

  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  hFile = CreateFileW(awPath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                      FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
  if (INVALID_HANDLE_VALUE == hFile)
  {
    DWORD dwErr = GetLastError();
    return ((ERROR_FILE_NOT_FOUND == dwErr) || (ERROR_PATH_NOT_FOUND == dwErr)) ? DM_NOT_FOUND
                                                                                : DM_IO;
  }
  memset(&stInfo, 0, sizeof(stInfo));
  if ((!GetFileInformationByHandle(hFile, &stInfo)) ||
      (0u != (stInfo.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))))
  {
    (void)CloseHandle(hFile);
    return DM_PERM;
  }
  for (;;)
  {
    DWORD dwRead = 0u;
    if (!ReadFile(hFile, pu8Chunk, 262144u, &dwRead, NULL))
    {
      (void)CloseHandle(hFile);
      return DM_IO;
    }
    if (0u == dwRead)
    {
      break;
    }
    yw__verify_copy_head_chunk(pstRes, pu8Chunk, (size_t)dwRead);
    yw__verify_sha_update(pstSha, pu8Chunk, (size_t)dwRead);
    pstRes->u64ReadBytes += (uint64)dwRead;
  }
  memset(&stEnd, 0, sizeof(stEnd));
  if (!GetFileInformationByHandle(hFile, &stEnd))
  {
    (void)CloseHandle(hFile);
    return DM_IO;
  }
  (void)CloseHandle(hFile);
  u64SizeBegin = (((uint64)stInfo.nFileSizeHigh) << 32u) | (uint64)stInfo.nFileSizeLow;
  u64SizeEnd = (((uint64)stEnd.nFileSizeHigh) << 32u) | (uint64)stEnd.nFileSizeLow;
  if ((u64SizeBegin != u64SizeEnd) || (pstRes->u64ReadBytes != u64SizeBegin))
  {
    return DM_PERM;
  }
  pstRes->stId.u64Dev = (uint64)stInfo.dwVolumeSerialNumber;
  pstRes->stId.u64Ino = (((uint64)stInfo.nFileIndexHigh) << 32u) | (uint64)stInfo.nFileIndexLow;
  pstRes->stId.u64Size = u64SizeBegin;
  return DM_SUCCESS;
}
#else
static int yw__verify_hash_file_os(dm_in const char *pcPath, dm_io uint8 *pu8Chunk,
                                   dm_io yw__verify_sha_ctx_st *pstSha,
                                   dm_io yw_plat_file_hash_res_st *pstRes)
{
  int iFd = -1;
  struct stat stBegin;
  struct stat stEnd;

  do
  {
    iFd = open(pcPath, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
  } while ((iFd < 0) && (EINTR == errno));
  if (iFd < 0)
  {
    int iErr = errno;
    if ((ELOOP == iErr) || (EACCES == iErr))
    {
      return DM_PERM;
    }
    return (ENOENT == iErr) ? DM_NOT_FOUND : DM_IO;
  }
  memset(&stBegin, 0, sizeof(stBegin));
  if ((0 != fstat(iFd, &stBegin)) || (!S_ISREG(stBegin.st_mode)) || (stBegin.st_size < 0))
  {
    (void)close(iFd);
    return DM_PERM;
  }
  for (;;)
  {
    ssize_t iRd = read(iFd, pu8Chunk, 262144u);
    if (iRd > 0)
    {
      yw__verify_copy_head_chunk(pstRes, pu8Chunk, (size_t)iRd);
      yw__verify_sha_update(pstSha, pu8Chunk, (size_t)iRd);
      pstRes->u64ReadBytes += (uint64)iRd;
      continue;
    }
    if (0 == iRd)
    {
      break;
    }
    if (EINTR == errno)
    {
      continue;
    }
    (void)close(iFd);
    return DM_IO;
  }
  memset(&stEnd, 0, sizeof(stEnd));
  if ((0 != fstat(iFd, &stEnd)) || (stEnd.st_size != stBegin.st_size) ||
      (pstRes->u64ReadBytes != (uint64)stBegin.st_size))
  {
    (void)close(iFd);
    return DM_PERM;
  }
  (void)close(iFd);
  pstRes->stId.u64Dev = (uint64)stBegin.st_dev;
  pstRes->stId.u64Ino = (uint64)stBegin.st_ino;
  pstRes->stId.u64Size = (uint64)stBegin.st_size;
  return DM_SUCCESS;
}
#endif

int yw_plat_proc_hash_file_safe(dm_in const char *pcPath, dm_out yw_plat_file_hash_res_st *pstRes)
{
  uint8 *pu8Chunk = NULL;
  yw__verify_sha_ctx_st stSha;
  uint8 au8Dig[DM_SHA256_DIGEST_SIZE];
  int iRc = DM_SUCCESS;

  if ((NULL == pcPath) || ('\0' == pcPath[0]) || (NULL == pstRes))
  {
    return DM_INVALID;
  }
  memset(pstRes, 0, sizeof(*pstRes));
  iRc = yw__verify_check_parent_dir_safe(pcPath);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  pu8Chunk = (uint8 *)dm_malloc_tag(262144u, YW_MEM_TAG_PLAT);
  if (NULL == pu8Chunk)
  {
    return DM_ALLOC;
  }
  yw__verify_sha_init(&stSha);
  iRc = yw__verify_hash_file_os(pcPath, pu8Chunk, &stSha, pstRes);
  dm_free_tag(pu8Chunk);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  yw__verify_sha_final(&stSha, au8Dig);
  return dm_sha256_to_hex(au8Dig, pstRes->acSha256Hex, sizeof(pstRes->acSha256Hex));
}

int yw_plat_proc_sha256_file_safe(dm_in const char *pcPath, dm_out yw_plat_file_id_st *pstIdOut,
                                  dm_out char acHexOut[65])
{
  yw_plat_file_hash_res_st stRes;
  int iRc = DM_SUCCESS;

  if ((NULL == pcPath) || ('\0' == pcPath[0]) || (NULL == acHexOut))
  {
    return DM_INVALID;
  }
  acHexOut[0] = '\0';
  iRc = yw_plat_proc_hash_file_safe(pcPath, &stRes);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  memcpy(acHexOut, stRes.acSha256Hex, 65u);
  if (NULL != pstIdOut)
  {
    *pstIdOut = stRes.stId;
  }
  return DM_SUCCESS;
}

static bool_t yw__verify_is_hex64(dm_in const char *pcHex)
{
  size_t uI = 0u;

  if (NULL == pcHex)
  {
    return DM_FALSE;
  }
  for (uI = 0u; uI < 64u; uI++)
  {
    char cCh = pcHex[uI];
    bool_t bOk =
        (((cCh >= '0') && (cCh <= '9')) || ((cCh >= 'a') && (cCh <= 'f'))) ? DM_TRUE : DM_FALSE;
    if (DM_FALSE == bOk)
    {
      return DM_FALSE;
    }
  }
  return ('\0' == pcHex[64]) ? DM_TRUE : DM_FALSE;
}

#if defined(_WIN32)
static size_t yw__verify_win_dir_len(dm_in const wchar_t *pwPath)
{
  size_t uLen = 0u;
  size_t uLast = 0u;
  size_t uI = 0u;

  if (NULL == pwPath)
  {
    return 0u;
  }
  uLen = wcslen(pwPath);
  for (uI = 0u; uI < uLen; uI++)
  {
    if ((L'\\' == pwPath[uI]) || (L'/' == pwPath[uI]))
    {
      uLast = uI + 1u;
    }
  }
  if ((0u == uLast) || (uLast >= uLen))
  {
    return 0u;
  }
  return uLast - 1u;
}

static bool_t yw__verify_win_final_path(dm_in const wchar_t *pwPath, dm_out wchar_t *pwOut,
                                        dm_in size_t uCap)
{
  HANDLE hFile = INVALID_HANDLE_VALUE;
  DWORD dwAttr = 0u;
  DWORD dwGot = 0u;

  if ((NULL == pwPath) || (NULL == pwOut) || (uCap < 8u))
  {
    return DM_FALSE;
  }
  dwAttr = GetFileAttributesW(pwPath);
  if ((INVALID_FILE_ATTRIBUTES == dwAttr) || (0u != (dwAttr & FILE_ATTRIBUTE_DIRECTORY)) ||
      (0u != (dwAttr & FILE_ATTRIBUTE_REPARSE_POINT)))
  {
    return DM_FALSE;
  }
  hFile = CreateFileW(pwPath, FILE_READ_ATTRIBUTES,
                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                      FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
  if (INVALID_HANDLE_VALUE == hFile)
  {
    return DM_FALSE;
  }
  dwGot = GetFinalPathNameByHandleW(hFile, pwOut, (DWORD)uCap, FILE_NAME_NORMALIZED);
  (void)CloseHandle(hFile);
  return ((dwGot > 0u) && ((size_t)dwGot < uCap)) ? DM_TRUE : DM_FALSE;
}

static bool_t yw__verify_win_same_dir_regular(dm_in const wchar_t *pwTarget)
{
  wchar_t awSelf[1024];
  wchar_t awSelfCanon[1024];
  wchar_t awTgtCanon[1024];
  DWORD dwSelf = 0u;
  size_t uSelfDir = 0u;
  size_t uTgtDir = 0u;

  dwSelf = GetModuleFileNameW(NULL, awSelf, 1024u);
  if ((0u == dwSelf) || (dwSelf >= 1024u))
  {
    return DM_FALSE;
  }
  if ((DM_FALSE == yw__verify_win_final_path(awSelf, awSelfCanon, 1024u)) ||
      (DM_FALSE == yw__verify_win_final_path(pwTarget, awTgtCanon, 1024u)))
  {
    return DM_FALSE;
  }
  uSelfDir = yw__verify_win_dir_len(awSelfCanon);
  uTgtDir = yw__verify_win_dir_len(awTgtCanon);
  if ((0u == uSelfDir) || (uSelfDir != uTgtDir))
  {
    return DM_FALSE;
  }
  return (0 == _wcsnicmp(awSelfCanon, awTgtCanon, uSelfDir)) ? DM_TRUE : DM_FALSE;
}
#elif !defined(__APPLE__)
static bool_t yw__verify_posix_same_dir_safe(dm_in const char *pcBinPath,
                                             dm_in const yw_plat_file_id_st *pstId)
{
  struct stat stRaw;
  struct stat stCanon;
  char acSelf[PATH_MAX];
  char acTarget[PATH_MAX];
  const char *pcSelfSlash = NULL;
  const char *pcTgtSlash = NULL;
  size_t uSelfDir = 0u;
  size_t uTgtDir = 0u;

  if ((NULL == pcBinPath) || (NULL == pstId))
  {
    return DM_FALSE;
  }
  if ((0 != lstat(pcBinPath, &stRaw)) || (!S_ISREG(stRaw.st_mode)))
  {
    return DM_FALSE;
  }
  if (((stRaw.st_uid != geteuid()) && (0u != stRaw.st_uid)) || (0 != (stRaw.st_mode & S_IWOTH)) ||
      ((0 != (stRaw.st_mode & S_IWGRP)) && (stRaw.st_gid != getegid())))
  {
    return DM_FALSE;
  }
  if ((NULL == realpath("/proc/self/exe", acSelf)) || (NULL == realpath(pcBinPath, acTarget)))
  {
    return DM_FALSE;
  }
  if ((0 != lstat(acTarget, &stCanon)) || (!S_ISREG(stCanon.st_mode)) ||
      ((uint64)stCanon.st_dev != pstId->u64Dev) || ((uint64)stCanon.st_ino != pstId->u64Ino))
  {
    return DM_FALSE;
  }
  pcSelfSlash = strrchr(acSelf, '/');
  pcTgtSlash = strrchr(acTarget, '/');
  if ((NULL == pcSelfSlash) || (NULL == pcTgtSlash) || ('\0' == pcTgtSlash[1]))
  {
    return DM_FALSE;
  }
  uSelfDir = (size_t)(pcSelfSlash - acSelf);
  uTgtDir = (size_t)(pcTgtSlash - acTarget);
  if ((0u == uSelfDir) || (uSelfDir != uTgtDir))
  {
    return DM_FALSE;
  }
  return (0 == memcmp(acSelf, acTarget, uSelfDir)) ? DM_TRUE : DM_FALSE;
}
#endif

int yw_plat_proc_verify_binary(dm_in const char *pcBinPath, dm_in const char *pcExpectedSha256Hex)
{
  char acActualHex[65];
  yw_plat_file_id_st stId;
  int iRc = DM_SUCCESS;

  if ((NULL == pcBinPath) || ('\0' == pcBinPath[0]))
  {
    return DM_INVALID;
  }
  memset(&stId, 0, sizeof(stId));
  iRc = yw_plat_proc_sha256_file_safe(pcBinPath, &stId, acActualHex);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  if ((NULL != pcExpectedSha256Hex) && ('\0' != pcExpectedSha256Hex[0]))
  {
    if (DM_FALSE == yw__verify_is_hex64(pcExpectedSha256Hex))
    {
      return DM_INVALID;
    }
    return (0 == memcmp(acActualHex, pcExpectedSha256Hex, 64u)) ? DM_SUCCESS : DM_PERM;
  }

  /* 未提供内置 SHA-256 时强制执行平台代码签名核验（开源自编译同目录子进程有条件放行） */
#if defined(__APPLE__)
  {
    CFURLRef stUrl = CFURLCreateFromFileSystemRepresentation(
        kCFAllocatorDefault, (const UInt8 *)pcBinPath, (CFIndex)strlen(pcBinPath), false);
    SecStaticCodeRef stCode = NULL;
    OSStatus iSt = errSecParam;

    if (NULL == stUrl)
    {
      return DM_INVALID;
    }
    iSt = SecStaticCodeCreateWithPath(stUrl, kSecCSDefaultFlags, &stCode);
    CFRelease(stUrl);
    if ((errSecSuccess != iSt) || (NULL == stCode))
    {
      return DM_PERM;
    }
    iSt = SecStaticCodeCheckValidity(stCode, kSecCSDefaultFlags, NULL);
    CFRelease(stCode);
    return (errSecSuccess == iSt) ? DM_SUCCESS : DM_PERM;
  }
#elif defined(_WIN32)
  {
    wchar_t awPath[1024];
    WINTRUST_FILE_INFO stFileInfo;
    WINTRUST_DATA stTrustData;
    GUID stAction = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    LONG lStatus = 0;

    if (DM_SUCCESS != yw__verify_win_utf8_to_wide(pcBinPath, awPath, 1024u))
    {
      return DM_INVALID;
    }
    memset(&stFileInfo, 0, sizeof(stFileInfo));
    stFileInfo.cbStruct = (DWORD)sizeof(stFileInfo);
    stFileInfo.pcwszFilePath = awPath;

    memset(&stTrustData, 0, sizeof(stTrustData));
    stTrustData.cbStruct = (DWORD)sizeof(stTrustData);
    stTrustData.dwUIChoice = WTD_UI_NONE;
    stTrustData.fdwRevocationChecks = WTD_REVOKE_NONE;
    stTrustData.dwUnionChoice = WTD_CHOICE_FILE;
    stTrustData.pFile = &stFileInfo;
    stTrustData.dwStateAction = WTD_STATEACTION_VERIFY;
    stTrustData.dwProvFlags = WTD_SAFER_FLAG;

    lStatus = WinVerifyTrust(INVALID_HANDLE_VALUE, &stAction, &stTrustData);
    stTrustData.dwStateAction = WTD_STATEACTION_CLOSE;
    (void)WinVerifyTrust(INVALID_HANDLE_VALUE, &stAction, &stTrustData);
    if (ERROR_SUCCESS == lStatus)
    {
      return DM_SUCCESS;
    }
    /* 签名被篡改/吊销/不受信任时一律硬拒绝，仅无签名自编译同目录子进程有条件放行 */
    if (((LONG)TRUST_E_NOSIGNATURE == lStatus) &&
        (DM_TRUE == yw__verify_win_same_dir_regular(awPath)))
    {
      DM_LOG_INFO("unsigned sibling binary allowed in self dir: %s", pcBinPath);
      return DM_SUCCESS;
    }
    return DM_PERM;
  }
#else
  if (DM_TRUE == yw__verify_posix_same_dir_safe(pcBinPath, &stId))
  {
    DM_LOG_INFO("unsigned sibling binary allowed in self dir: %s", pcBinPath);
    return DM_SUCCESS;
  }
  return DM_PERM;
#endif
}
