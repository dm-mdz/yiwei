/**
 ******************************************************************************
 * @file    yw_plat_path.c
 * @brief   跨平台目录解析、IPC 端点生成、防符号链接/重解析点/全局可写校验与磁盘空间查询。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.plat.path"
#include "yw_plat_path.h"
#include "yw_plat_proc.h"
#include <dm.h>
#include <dm/log.h>

#include <stdio.h>  /* snprintf */
#include <stdlib.h> /* getenv */
#include <string.h> /* memset / strlen / strrchr */

#if defined(_WIN32)
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#endif

#define YW__PLAT_PATH_TMP 1024u

static int yw__copy_str(dm_out char *pcOut, dm_in size_t uCap, dm_in const char *pcSrc)
{
  size_t uLen = 0u;

  if ((NULL == pcOut) || (0u == uCap) || (NULL == pcSrc))
  {
    return DM_INVALID;
  }
  uLen = strlen(pcSrc);
  if (uLen >= uCap)
  {
    return DM_RANGE;
  }
  memcpy(pcOut, pcSrc, uLen + 1u);
  return DM_SUCCESS;
}

static void yw__trim_parent_slash(dm_io char *pcPath, dm_io char *pcSlash)
{
  if (pcSlash == pcPath)
  {
    pcSlash[1] = '\0';
    return;
  }
#if defined(_WIN32)
  if ((pcSlash == (pcPath + 2)) && (':' == pcPath[1]))
  {
    pcSlash[1] = '\0';
    return;
  }
#endif
  *pcSlash = '\0';
  return;
}

bool_t yw_plat_is_windows(void)
{
#if defined(_WIN32)
  return DM_TRUE;
#else
  return DM_FALSE;
#endif
}

#if defined(_WIN32)
static int yw__win_utf8_to_wide(dm_in const char *pcUtf8, dm_out wchar_t *pwOut, dm_in size_t uCap)
{
  int iNeed = 0;

  if ((NULL == pcUtf8) || (NULL == pwOut) || (0u == uCap))
  {
    return DM_INVALID;
  }
  iNeed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, pcUtf8, -1, NULL, 0);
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

static int yw__win_wide_to_utf8(dm_in const wchar_t *pwIn, dm_out char *pcOut, dm_in size_t uCap)
{
  int iNeed = 0;

  if ((NULL == pwIn) || (NULL == pcOut) || (0u == uCap))
  {
    return DM_INVALID;
  }
  iNeed = WideCharToMultiByte(CP_UTF8, 0u, pwIn, -1, NULL, 0, NULL, NULL);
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

static int yw__win_user_sid_utf8(dm_out char *pcOut, dm_in size_t uCap)
{
  HANDLE hToken = NULL;
  DWORD dwNeed = 0u;
  uint8 au8Buf[256];
  PTOKEN_USER pstUser = NULL;
  LPWSTR pwszSid = NULL;
  int iRc = DM_IO;

  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken))
  {
    return DM_PERM;
  }
  (void)GetTokenInformation(hToken, TokenUser, NULL, 0u, &dwNeed);
  if ((0u == dwNeed) || (dwNeed > sizeof(au8Buf)))
  {
    (void)CloseHandle(hToken);
    return DM_RANGE;
  }
  if (!GetTokenInformation(hToken, TokenUser, au8Buf, dwNeed, &dwNeed))
  {
    (void)CloseHandle(hToken);
    return DM_IO;
  }
  pstUser = (PTOKEN_USER)au8Buf;
  if (!ConvertSidToStringSidW(pstUser->User.Sid, &pwszSid))
  {
    (void)CloseHandle(hToken);
    return DM_IO;
  }
  iRc = yw__win_wide_to_utf8(pwszSid, pcOut, uCap);
  (void)LocalFree(pwszSid);
  (void)CloseHandle(hToken);
  return iRc;
}

static int yw__win_check_dir_dacl_safe(dm_in HANDLE hDir)
{
  PACL pDacl = NULL;
  PSECURITY_DESCRIPTOR pSd = NULL;
  uint8 au8WorldSid[SECURITY_MAX_SID_SIZE];
  uint8 au8UsersSid[SECURITY_MAX_SID_SIZE];
  DWORD dwWorldSz = (DWORD)sizeof(au8WorldSid);
  DWORD dwUsersSz = (DWORD)sizeof(au8UsersSid);
  ACL_SIZE_INFORMATION stAclInfo;
  DWORD dwIdx = 0u;
  const DWORD dwWriteMask = FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_ADD_FILE |
                            FILE_ADD_SUBDIRECTORY | WRITE_DAC | WRITE_OWNER | GENERIC_WRITE |
                            GENERIC_ALL;

  if (ERROR_SUCCESS != GetSecurityInfo(hDir, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL,
                                       &pDacl, NULL, &pSd))
  {
    return DM_PERM;
  }
  if (NULL == pDacl)
  {
    (void)LocalFree(pSd);
    return DM_PERM;
  }
  if (!CreateWellKnownSid(WinWorldSid, NULL, au8WorldSid, &dwWorldSz) ||
      !CreateWellKnownSid(WinBuiltinUsersSid, NULL, au8UsersSid, &dwUsersSz))
  {
    (void)LocalFree(pSd);
    return DM_IO;
  }
  memset(&stAclInfo, 0, sizeof(stAclInfo));
  if (!GetAclInformation(pDacl, &stAclInfo, (DWORD)sizeof(stAclInfo), AclSizeInformation))
  {
    (void)LocalFree(pSd);
    return DM_IO;
  }
  for (dwIdx = 0u; dwIdx < stAclInfo.AceCount; dwIdx++)
  {
    LPVOID pvAce = NULL;
    ACE_HEADER *pstHdr = NULL;
    ACCESS_ALLOWED_ACE *pstAllow = NULL;
    PSID pAceSid = NULL;

    if (!GetAce(pDacl, dwIdx, &pvAce) || (NULL == pvAce))
    {
      continue;
    }
    pstHdr = (ACE_HEADER *)pvAce;
    if (ACCESS_ALLOWED_ACE_TYPE != pstHdr->AceType)
    {
      continue;
    }
    pstAllow = (ACCESS_ALLOWED_ACE *)pvAce;
    pAceSid = (PSID)&pstAllow->SidStart;
    if ((0u != (pstAllow->Mask & dwWriteMask)) &&
        (EqualSid(pAceSid, au8WorldSid) || EqualSid(pAceSid, au8UsersSid)))
    {
      (void)LocalFree(pSd);
      return DM_PERM;
    }
  }
  (void)LocalFree(pSd);
  return DM_SUCCESS;
}
#endif

int yw_plat_user_data_dir(dm_out char *pcOut, dm_in size_t uCap)
{
  int iWritten = 0;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return DM_INVALID;
  }
#if defined(_WIN32)
  {
    wchar_t awBase[YW__PLAT_PATH_TMP];
    char acBase[YW__PLAT_PATH_TMP];
    DWORD dwLen = GetEnvironmentVariableW(L"LOCALAPPDATA", awBase, (DWORD)YW__PLAT_PATH_TMP);
    int iRc = DM_SUCCESS;

    if ((0u == dwLen) || (dwLen >= YW__PLAT_PATH_TMP))
    {
      return DM_NOT_FOUND;
    }
    iRc = yw__win_wide_to_utf8(awBase, acBase, sizeof(acBase));
    if (DM_SUCCESS != iRc)
    {
      return iRc;
    }
    iWritten = snprintf(pcOut, uCap, "%s\\Yiwei", acBase);
  }
#elif defined(__APPLE__)
  {
    const char *pcHome = getenv("HOME");
    if ((NULL == pcHome) || ('\0' == pcHome[0]))
    {
      return DM_NOT_FOUND;
    }
    iWritten = snprintf(pcOut, uCap, "%s/Library/Application Support/Yiwei", pcHome);
  }
#else
  {
    const char *pcXdg = getenv("XDG_DATA_HOME");
    const char *pcHome = getenv("HOME");
    if ((NULL != pcXdg) && ('\0' != pcXdg[0]))
    {
      iWritten = snprintf(pcOut, uCap, "%s/yiwei", pcXdg);
    }
    else if ((NULL != pcHome) && ('\0' != pcHome[0]))
    {
      iWritten = snprintf(pcOut, uCap, "%s/.local/share/yiwei", pcHome);
    }
    else
    {
      return DM_NOT_FOUND;
    }
  }
#endif
  if ((iWritten < 0) || ((size_t)iWritten >= uCap))
  {
    return DM_RANGE;
  }
  return DM_SUCCESS;
}

int yw_plat_ipc_endpoint(dm_in const char *pcDataDir, dm_out char *pcOut, dm_in size_t uCap)
{
  int iWritten = 0;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return DM_INVALID;
  }
#if defined(_WIN32)
  {
    char acSid[128];
    int iRc = DM_SUCCESS;

    (void)pcDataDir;
    memset(acSid, 0, sizeof(acSid));
    iRc = yw__win_user_sid_utf8(acSid, sizeof(acSid));
    if (DM_SUCCESS != iRc)
    {
      return iRc;
    }
    iWritten = snprintf(pcOut, uCap, "\\\\.\\pipe\\yiwei_ime_%s", acSid);
  }
#else
  {
    char acDir[YW__PLAT_PATH_TMP];
    const char *pcBase = pcDataDir;

    if ((NULL == pcBase) || ('\0' == pcBase[0]))
    {
      int iRc = yw_plat_user_data_dir(acDir, sizeof(acDir));
      if (DM_SUCCESS != iRc)
      {
        return iRc;
      }
      pcBase = acDir;
    }
    iWritten = snprintf(pcOut, uCap, "%s/yiwei.sock", pcBase);
  }
#endif
  if ((iWritten < 0) || ((size_t)iWritten >= uCap))
  {
    return DM_RANGE;
  }
  return DM_SUCCESS;
}

int yw_plat_app_bin_dir(dm_out char *pcOut, dm_in size_t uCap)
{
  char acExe[4096];
  char *pcSlash = NULL;
  int iRc = DM_SUCCESS;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return DM_INVALID;
  }
  memset(acExe, 0, sizeof(acExe));
  iRc = yw_plat_proc_exe_path(acExe, sizeof(acExe));
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  pcSlash = strrchr(acExe, '/');
#if defined(_WIN32)
  {
    char *pcBack = strrchr(acExe, '\\');
    if ((NULL != pcBack) && ((NULL == pcSlash) || (pcBack > pcSlash)))
    {
      pcSlash = pcBack;
    }
  }
#endif
  if (NULL == pcSlash)
  {
    return DM_IO;
  }
  yw__trim_parent_slash(acExe, pcSlash);
  return yw__copy_str(pcOut, uCap, acExe);
}

int yw_plat_check_dir_safe(dm_in const char *pcDir)
{
  if ((NULL == pcDir) || ('\0' == pcDir[0]))
  {
    return DM_INVALID;
  }
#if defined(_WIN32)
  {
    wchar_t awDir[YW__PLAT_PATH_TMP];
    HANDLE hDir = INVALID_HANDLE_VALUE;
    FILE_BASIC_INFO stBasic;
    int iRc = yw__win_utf8_to_wide(pcDir, awDir, YW__PLAT_PATH_TMP);

    if (DM_SUCCESS != iRc)
    {
      return iRc;
    }
    hDir = CreateFileW(awDir, READ_CONTROL | FILE_READ_ATTRIBUTES,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                       FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (INVALID_HANDLE_VALUE == hDir)
    {
      DWORD dwErr = GetLastError();
      return ((ERROR_FILE_NOT_FOUND == dwErr) || (ERROR_PATH_NOT_FOUND == dwErr)) ? DM_NOT_FOUND
                                                                                  : DM_PERM;
    }
    memset(&stBasic, 0, sizeof(stBasic));
    if (!GetFileInformationByHandleEx(hDir, FileBasicInfo, &stBasic, (DWORD)sizeof(stBasic)))
    {
      (void)CloseHandle(hDir);
      return DM_IO;
    }
    if ((0u == (stBasic.FileAttributes & FILE_ATTRIBUTE_DIRECTORY)) ||
        (0u != (stBasic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)))
    {
      (void)CloseHandle(hDir);
      return DM_PERM;
    }
    iRc = yw__win_check_dir_dacl_safe(hDir);
    (void)CloseHandle(hDir);
    return iRc;
  }
#else
  {
    struct stat stDir;
    memset(&stDir, 0, sizeof(stDir));
    if (0 != lstat(pcDir, &stDir))
    {
      return (ENOENT == errno) ? DM_NOT_FOUND : DM_IO;
    }
    if (!S_ISDIR(stDir.st_mode))
    {
      return DM_PERM;
    }
    if (0u != ((unsigned int)stDir.st_mode & 0002u))
    {
      return DM_PERM;
    }
    return DM_SUCCESS;
  }
#endif
}

int yw_plat_check_file_safe(dm_in const char *pcPath, dm_out yw_plat_file_id_st *pstIdOut)
{
  char acParent[YW__PLAT_PATH_TMP];
  char *pcSlash = NULL;
  int iRc = DM_SUCCESS;

  if ((NULL == pcPath) || ('\0' == pcPath[0]))
  {
    return DM_INVALID;
  }
  if (NULL != pstIdOut)
  {
    memset(pstIdOut, 0, sizeof(*pstIdOut));
  }
  iRc = yw__copy_str(acParent, sizeof(acParent), pcPath);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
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
  if (NULL != pcSlash)
  {
    yw__trim_parent_slash(acParent, pcSlash);
    iRc = yw_plat_check_dir_safe(acParent);
  }
  else
  {
    /* 无目录分隔符的相对路径须校验当前工作目录 "."，严禁跳过父目录安全检查 */
    iRc = yw_plat_check_dir_safe(".");
  }
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }

#if defined(_WIN32)
  {
    wchar_t awPath[YW__PLAT_PATH_TMP];
    HANDLE hFile = INVALID_HANDLE_VALUE;
    FILE_BASIC_INFO stBasic;
    BY_HANDLE_FILE_INFORMATION stInfo;

    iRc = yw__win_utf8_to_wide(pcPath, awPath, YW__PLAT_PATH_TMP);
    if (DM_SUCCESS != iRc)
    {
      return iRc;
    }
    /* 直接以 FILE_FLAG_OPEN_REPARSE_POINT 打开句柄并校验 FileBasicInfo，消除 TOCTOU */
    hFile = CreateFileW(awPath, FILE_READ_ATTRIBUTES,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (INVALID_HANDLE_VALUE == hFile)
    {
      DWORD dwErr = GetLastError();
      return ((ERROR_FILE_NOT_FOUND == dwErr) || (ERROR_PATH_NOT_FOUND == dwErr)) ? DM_NOT_FOUND
                                                                                  : DM_IO;
    }
    memset(&stBasic, 0, sizeof(stBasic));
    if (!GetFileInformationByHandleEx(hFile, FileBasicInfo, &stBasic, (DWORD)sizeof(stBasic)))
    {
      (void)CloseHandle(hFile);
      return DM_IO;
    }
    if ((0u != (stBasic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) ||
        (0u != (stBasic.FileAttributes & FILE_ATTRIBUTE_DIRECTORY)))
    {
      (void)CloseHandle(hFile);
      return DM_PERM;
    }
    memset(&stInfo, 0, sizeof(stInfo));
    if (!GetFileInformationByHandle(hFile, &stInfo))
    {
      (void)CloseHandle(hFile);
      return DM_IO;
    }
    (void)CloseHandle(hFile);
    if (NULL != pstIdOut)
    {
      pstIdOut->u64Dev = (uint64)stInfo.dwVolumeSerialNumber;
      pstIdOut->u64Ino = ((uint64)stInfo.nFileIndexHigh << 32u) | (uint64)stInfo.nFileIndexLow;
      pstIdOut->u64Size = ((uint64)stInfo.nFileSizeHigh << 32u) | (uint64)stInfo.nFileSizeLow;
    }
    return DM_SUCCESS;
  }
#else
  {
    int iFd = -1;
    struct stat stFile;

    do
    {
      iFd = open(pcPath, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    } while ((iFd < 0) && (EINTR == errno));
    if (iFd < 0)
    {
      if ((ELOOP == errno) || (EACCES == errno))
      {
        return DM_PERM;
      }
      return (ENOENT == errno) ? DM_NOT_FOUND : DM_IO;
    }
    memset(&stFile, 0, sizeof(stFile));
    if (0 != fstat(iFd, &stFile))
    {
      (void)close(iFd);
      return DM_IO;
    }
    (void)close(iFd);
    if (!S_ISREG(stFile.st_mode))
    {
      return DM_PERM;
    }
    if (NULL != pstIdOut)
    {
      pstIdOut->u64Dev = (uint64)stFile.st_dev;
      pstIdOut->u64Ino = (uint64)stFile.st_ino;
      pstIdOut->u64Size = (stFile.st_size >= 0) ? (uint64)stFile.st_size : 0u;
    }
    return DM_SUCCESS;
  }
#endif
}

int yw_plat_disk_free_bytes(dm_in const char *pcPath, dm_out uint64 *pu64FreeOut)
{
  if ((NULL == pcPath) || ('\0' == pcPath[0]) || (NULL == pu64FreeOut))
  {
    return DM_INVALID;
  }
  *pu64FreeOut = 0u;
#if defined(_WIN32)
  {
    wchar_t awPath[YW__PLAT_PATH_TMP];
    ULARGE_INTEGER uliAvail;
    int iRc = yw__win_utf8_to_wide(pcPath, awPath, YW__PLAT_PATH_TMP);

    if (DM_SUCCESS != iRc)
    {
      return iRc;
    }
    memset(&uliAvail, 0, sizeof(uliAvail));
    if (!GetDiskFreeSpaceExW(awPath, &uliAvail, NULL, NULL))
    {
      return DM_IO;
    }
    *pu64FreeOut = (uint64)uliAvail.QuadPart;
    return DM_SUCCESS;
  }
#else
  {
    struct statvfs stVfs;
    memset(&stVfs, 0, sizeof(stVfs));
    if (0 != statvfs(pcPath, &stVfs))
    {
      return (ENOENT == errno) ? DM_NOT_FOUND : DM_IO;
    }
    *pu64FreeOut = (uint64)stVfs.f_bavail * (uint64)stVfs.f_frsize;
    return DM_SUCCESS;
  }
#endif
}
