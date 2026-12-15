/**
 ******************************************************************************
 * @file    yw_plat_safe_recv.c
 * @brief   跨平台文件接收安全防穿越实现（POSIX dirfd/openat/O_NOFOLLOW + Win 重解析点校验）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#define DM_LOG_MOD "yiwei.plat.safe_recv"
#include "yw_plat_safe_recv.h"
#include "yw_plat_path.h"
#include "../proto/yw_err.h"
#include <dm.h>
#include <dm/mem.h>
#include <stdio.h>
#include <string.h>
#if defined(_WIN32)
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#define YW__RN 256u
#define YW__RP 1024u

struct yw_safe_recv_file
{
  char acLeaf[YW__RN];
  char acPart[40];
#if defined(_WIN32)
  wchar_t awDir[YW__RP];
  HANDLE hFile;
#else
  int iDirFd;
  int iFileFd;
#endif
};

int yw_plat_safe_recv_validate_rel(dm_in const char *pR)
{
  size_t uL = (NULL != pR) ? strlen(pR) : 0u;
  size_t uP = 0u;
  if ((0u == uL) || (uL >= YW__RP) || ('/' == pR[0]) || ('/' == pR[uL - 1u]))
  {
    return YW_ERR_SHARE_PATH_UNSAFE;
  }
  while (uP < uL)
  {
    size_t uE = uP;
    size_t uB = 0u;
    size_t uS = 0u;
    char aU[5] = {0};
    while ((uE < uL) && ('/' != pR[uE]))
    {
      uint8 c = (uint8)pR[uE++];
      if ((c < 0x20u) || (0x7fu == c) || ('\\' == (char)c) || (':' == (char)c))
      {
        return YW_ERR_SHARE_PATH_UNSAFE;
      }
    }
    uS = uE - uP;
    while ((uB < uS) && ('.' != pR[uP + uB]) && (uB < 5u))
    {
      char c = pR[uP + uB];
      aU[uB++] = ((c >= 'a') && (c <= 'z')) ? (char)(c - 32) : c;
    }
    if ((0u == uS) || (uS >= YW__RN) || (' ' == pR[uE - 1u]) || ('.' == pR[uE - 1u]) ||
        ((1u == uS) && ('.' == pR[uP])) ||
        ((2u == uS) && ('.' == pR[uP]) && ('.' == pR[uP + 1u])) ||
        ((3u == uB) && (NULL != strstr("CON|PRN|AUX|NUL", aU))) ||
        ((4u == uB) && ((0 == memcmp(aU, "COM", 3u)) || (0 == memcmp(aU, "LPT", 3u))) &&
         (aU[3] >= '1') && (aU[3] <= '9')))
    {
      return YW_ERR_SHARE_PATH_UNSAFE;
    }
    uP = (uE < uL) ? (uE + 1u) : uL;
  }
  return DM_SUCCESS;
}

#if defined(_WIN32)
static int yw__wj(dm_io wchar_t *d, dm_in const wchar_t *b, dm_in const char *s)
{
  wchar_t t[YW__RP];
  int n = MultiByteToWideChar(CP_UTF8, 8u, s, -1, t, (int)YW__RP);
  size_t l = (NULL != b) ? wcslen(b) : 0u;
  if ((n <= 0) || ((l + (size_t)n + 2u) > YW__RP))
  {
    return YW_ERR_SHARE_PATH_UNSAFE;
  }
  if (NULL != b)
  {
    memcpy(d, b, l * sizeof(wchar_t));
    d[l++] = L'\\';
  }
  memcpy(d + l, t, (size_t)n * sizeof(wchar_t));
  return DM_SUCCESS;
}
#endif

int yw_plat_safe_recv_open(dm_in const char *pDir, dm_in const char *pRel, dm_in uint32 uTag,
                           dm_out yw_safe_recv_file_t **ppOut)
{
  yw_safe_recv_file_t *pF = NULL;
  const char *pC = pRel;
  int rc = DM_SUCCESS;
#if defined(_WIN32)
  wchar_t aR[YW__RP];
  wchar_t aT[YW__RP];
  DWORD dwR = 0u;
  HANDLE hR = INVALID_HANDLE_VALUE;
#endif
  if ((NULL == pDir) || (NULL == ppOut) || (DM_SUCCESS != yw_plat_safe_recv_validate_rel(pRel)))
  {
    return ((NULL == pDir) || (NULL == ppOut)) ? DM_INVALID : YW_ERR_SHARE_PATH_UNSAFE;
  }
  *ppOut = NULL;
  pF = (yw_safe_recv_file_t *)dm_calloc_tag(1u, sizeof(*pF), YW_MEM_TAG_SHARE);
  if (NULL == pF)
  {
    return DM_ALLOC;
  }
#if defined(_WIN32)
  pF->hFile = INVALID_HANDLE_VALUE;
  hR = (DM_SUCCESS == yw__wj(pF->awDir, NULL, pDir))
           ? CreateFileW(pF->awDir, 0x80u, 7u, NULL, 3u, 0x02000000u, NULL)
           : INVALID_HANDLE_VALUE;
  dwR = (INVALID_HANDLE_VALUE != hR) ? GetFinalPathNameByHandleW(hR, aR, YW__RP, 0u) : 0u;
  (void)((INVALID_HANDLE_VALUE != hR) ? CloseHandle(hR) : 0);
  rc = ((dwR > 0u) && (dwR < YW__RP)) ? DM_SUCCESS : DM_IO;
#else
  pF->iFileFd = -1;
  pF->iDirFd = open(pDir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  rc = (pF->iDirFd >= 0) ? DM_SUCCESS : DM_IO;
#endif
  while ((DM_SUCCESS == rc) && (NULL != pC))
  {
    const char *pS = strchr(pC, '/');
    char aG[YW__RN];
    if (NULL == pS)
    {
      (void)snprintf(pF->acLeaf, sizeof(pF->acLeaf), "%s", pC);
      break;
    }
    (void)snprintf(aG, sizeof(aG), "%.*s", (int)(pS - pC), pC);
#if defined(_WIN32)
    DWORD a = (DM_SUCCESS == yw__wj(aT, pF->awDir, aG))
                  ? (memcpy(pF->awDir, aT, sizeof(aT)), (void)CreateDirectoryW(pF->awDir, NULL),
                     GetFileAttributesW(pF->awDir))
                  : INVALID_FILE_ATTRIBUTES;
    rc = ((a != INVALID_FILE_ATTRIBUTES) && (a & 0x10u) && !(a & 0x400u))
             ? DM_SUCCESS
             : YW_ERR_SHARE_PATH_UNSAFE;
#else
    int n = ((0 == mkdirat(pF->iDirFd, aG, 0755)) || (EEXIST == errno))
                ? openat(pF->iDirFd, aG, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)
                : -1;
    rc = (n >= 0) ? ((void)close(pF->iDirFd), pF->iDirFd = n, DM_SUCCESS)
                  : (((ELOOP == errno) || (ENOTDIR == errno)) ? YW_ERR_SHARE_PATH_UNSAFE : DM_IO);
#endif
    pC = pS + 1;
  }
  if (DM_SUCCESS == rc)
  {
    (void)snprintf(pF->acPart, sizeof(pF->acPart), ".yw_part_%u", (unsigned int)uTag);
#if defined(_WIN32)
    pF->hFile = (DM_SUCCESS == yw__wj(aT, pF->awDir, pF->acPart))
                    ? CreateFileW(aT, GENERIC_WRITE, 0u, NULL, CREATE_NEW, 0x80u, NULL)
                    : INVALID_HANDLE_VALUE;
    rc = ((INVALID_HANDLE_VALUE != pF->hFile) &&
          (0u != GetFinalPathNameByHandleW(pF->hFile, aT, YW__RP, 0u)) &&
          (0 == _wcsnicmp(aT, aR, dwR)))
             ? DM_SUCCESS
             : YW_ERR_SHARE_PATH_UNSAFE;
#else
    pF->iFileFd =
        openat(pF->iDirFd, pF->acPart, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    rc = (pF->iFileFd >= 0) ? DM_SUCCESS : ((ELOOP == errno) ? YW_ERR_SHARE_PATH_UNSAFE : DM_IO);
#endif
  }
  if (DM_SUCCESS != rc)
  {
    yw_plat_safe_recv_abort(pF);
    return rc;
  }
  *ppOut = pF;
  return DM_SUCCESS;
}

int yw_plat_safe_recv_write(dm_io yw_safe_recv_file_t *pF, dm_in const uint8 *pD, dm_in size_t uL)
{
  size_t uO = 0u;
  while ((NULL != pF) && (uO < uL))
  {
#if defined(_WIN32)
    DWORD w = 0u;
    if (!WriteFile(pF->hFile, pD + uO, (DWORD)(((uL - uO) > 1048576u) ? 1048576u : (uL - uO)), &w,
                   NULL) ||
        (0u == w))
    {
      return DM_IO;
    }
    uO += (size_t)w;
#else
    ssize_t w = write(pF->iFileFd, pD + uO, uL - uO);
    if (w > 0)
    {
      uO += (size_t)w;
    }
    else if ((w >= 0) || (EINTR != errno))
    {
      return DM_IO;
    }
#endif
  }
  return (NULL != pF) ? DM_SUCCESS : DM_INVALID;
}

int yw_plat_safe_recv_commit(dm_io yw_safe_recv_file_t *pF, dm_out char *pFin, dm_in size_t uCap)
{
  char aC[YW__RN + 16u];
  uint32 i = 0u;
  int rc = DM_IO;
  if (NULL == pF)
  {
    return DM_INVALID;
  }
#if defined(_WIN32)
  (void)FlushFileBuffers(pF->hFile);
  (void)CloseHandle(pF->hFile);
  pF->hFile = INVALID_HANDLE_VALUE;
#else
  (void)fsync(pF->iFileFd);
  (void)close(pF->iFileFd);
  pF->iFileFd = -1;
#endif
  for (i = 0u; i < 1000u; i++)
  {
    const char *pD = (0u == i) ? NULL : strrchr(pF->acLeaf, '.');
    (void)((0u == i) ? snprintf(aC, sizeof(aC), "%s", pF->acLeaf)
                     : (((NULL != pD) && (pD != pF->acLeaf))
                            ? snprintf(aC, sizeof(aC), "%.*s (%u)%s", (int)(pD - pF->acLeaf),
                                       pF->acLeaf, (unsigned int)i, pD)
                            : snprintf(aC, sizeof(aC), "%s (%u)", pF->acLeaf, (unsigned int)i)));
#if defined(_WIN32)
    wchar_t aS[YW__RP];
    wchar_t aD[YW__RP];
    rc = ((DM_SUCCESS == yw__wj(aS, pF->awDir, pF->acPart)) &&
          (DM_SUCCESS == yw__wj(aD, pF->awDir, aC)) && MoveFileExW(aS, aD, 0u))
             ? DM_SUCCESS
             : ((ERROR_ALREADY_EXISTS == GetLastError()) ? DM_EXISTS : DM_IO);
#else
    struct stat stT;
    rc = (0 == linkat(pF->iDirFd, pF->acPart, pF->iDirFd, aC, 0))
             ? ((void)unlinkat(pF->iDirFd, pF->acPart, 0), DM_SUCCESS)
             : ((EEXIST == errno) ? DM_EXISTS
                                  : (((0 != fstatat(pF->iDirFd, aC, &stT, AT_SYMLINK_NOFOLLOW)) &&
                                      (0 == renameat(pF->iDirFd, pF->acPart, pF->iDirFd, aC)))
                                         ? DM_SUCCESS
                                         : DM_IO));
#endif
    if (DM_EXISTS != rc)
    {
      break;
    }
  }
  if ((DM_SUCCESS == rc) && (NULL != pFin) && (uCap > 0u))
  {
    (void)snprintf(pFin, uCap, "%s", aC);
  }
  if (DM_SUCCESS != rc)
  {
    yw_plat_safe_recv_abort(pF);
    return rc;
  }
#if !defined(_WIN32)
  (void)close(pF->iDirFd);
#endif
  dm_free_tag(pF);
  return DM_SUCCESS;
}

void yw_plat_safe_recv_abort(dm_io yw_safe_recv_file_t *pF)
{
  if (NULL == pF)
  {
    return;
  }
#if defined(_WIN32)
  wchar_t aS[YW__RP];
  (void)((INVALID_HANDLE_VALUE != pF->hFile) ? CloseHandle(pF->hFile) : 0);
  (void)((DM_SUCCESS == yw__wj(aS, pF->awDir, pF->acPart)) ? DeleteFileW(aS) : 0);
#else
  (void)((pF->iFileFd >= 0) ? close(pF->iFileFd) : 0);
  if (pF->iDirFd >= 0)
  {
    (void)unlinkat(pF->iDirFd, pF->acPart, 0);
    (void)close(pF->iDirFd);
  }
#endif
  dm_free_tag(pF);
}

int yw_plat_safe_recv_disk_avail(dm_in const char *pcDir, dm_out uint64 *pu64Avail)
{
  return yw_plat_disk_free_bytes(pcDir, pu64Avail);
}
