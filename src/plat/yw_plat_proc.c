/**
 ******************************************************************************
 * @file    yw_plat_proc.c
 * @brief   跨平台进程辅助、三端父亡看门狗、系统开关与敏感文件零覆写擦除实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.plat.proc"
#include "yw_plat_proc.h"
#include <dm.h>
#include <dm/fs_util.h>
#include <dm/log.h>
#include <dm/mem.h>

#ifndef YW_MEM_TAG_PLAT
#define YW_MEM_TAG_PLAT 407
#endif

#include <stdio.h>  /* snprintf */
#include <stdlib.h> /* getenv */
#include <string.h> /* memset / strlen */

#if defined(_WIN32)
#include <windows.h>
#include <wchar.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/prctl.h>
#endif
#endif

#if defined(_WIN32)
static HANDLE g_hP2KillJob = NULL;

static HANDLE yw__proc_win_create_job(void)
{
  HANDLE hJob = CreateJobObjectW(NULL, NULL);
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION stInfo;

  if (NULL == hJob)
  {
    return NULL;
  }
  memset(&stInfo, 0, sizeof(stInfo));
  stInfo.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  if (!SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &stInfo,
                               (DWORD)sizeof(stInfo)))
  {
    (void)CloseHandle(hJob);
    return NULL;
  }
  return hJob;
}
#endif

bool_t yw_plat_proc_is_macos(void)
{
#if defined(__APPLE__)
  return DM_TRUE;
#else
  return DM_FALSE;
#endif
}

bool_t yw_plat_proc_is_windows(void)
{
#if defined(_WIN32)
  return DM_TRUE;
#else
  return DM_FALSE;
#endif
}

int yw_plat_proc_bind_kill_on_parent_exit(dm_in int64 i64ChildPid)
{
  if (i64ChildPid <= 0)
  {
    return DM_INVALID;
  }
#if defined(_WIN32)
  {
    HANDLE hJob = g_hP2KillJob;
    HANDLE hProc = NULL;

    if (NULL == hJob)
    {
      HANDLE hNew = yw__proc_win_create_job();
      if (NULL == hNew)
      {
        return DM_IO;
      }
      hJob = (HANDLE)InterlockedCompareExchangePointer((PVOID volatile *)&g_hP2KillJob, hNew, NULL);
      if (NULL != hJob)
      {
        (void)CloseHandle(hNew);
      }
      else
      {
        hJob = hNew;
      }
    }
    hProc = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, (DWORD)i64ChildPid);
    if (NULL == hProc)
    {
      return DM_IO;
    }
    if (!AssignProcessToJobObject(hJob, hProc))
    {
      (void)CloseHandle(hProc);
      return DM_IO;
    }
    (void)CloseHandle(hProc);
    return DM_SUCCESS;
  }
#else
  (void)i64ChildPid;
  return DM_SUCCESS;
#endif
}

#if defined(_WIN32)
static int yw__proc_win_read_stdin_exact(dm_in HANDLE hIn, dm_out uint8 *pu8Out, dm_in size_t uLen)
{
  size_t uGot = 0u;
  HANDLE hEv = CreateEventW(NULL, TRUE, FALSE, NULL);

  if (NULL == hEv)
  {
    return DM_IO;
  }
  while (uGot < uLen)
  {
    OVERLAPPED stOv;
    DWORD dwRead = 0u;
    BOOL bOk = FALSE;

    memset(&stOv, 0, sizeof(stOv));
    stOv.hEvent = hEv;
    (void)ResetEvent(hEv);
    bOk = ReadFile(hIn, pu8Out + uGot, (DWORD)(uLen - uGot), &dwRead, &stOv);
    if (!bOk)
    {
      DWORD dwErr = GetLastError();
      if (ERROR_IO_PENDING == dwErr)
      {
        DWORD dwWait = WaitForSingleObject(hEv, 5000u);
        if (WAIT_OBJECT_0 != dwWait)
        {
          (void)CancelIoEx(hIn, &stOv);
          (void)GetOverlappedResult(hIn, &stOv, &dwRead, TRUE);
          (void)CloseHandle(hEv);
          return DM_TIMEOUT;
        }
        if (!GetOverlappedResult(hIn, &stOv, &dwRead, FALSE))
        {
          (void)CloseHandle(hEv);
          return DM_IO;
        }
      }
      else if (ERROR_INVALID_PARAMETER == dwErr)
      {
        if (!ReadFile(hIn, pu8Out + uGot, (DWORD)(uLen - uGot), &dwRead, NULL))
        {
          (void)CloseHandle(hEv);
          return DM_IO;
        }
      }
      else
      {
        (void)CloseHandle(hEv);
        return DM_IO;
      }
    }
    if (0u == dwRead)
    {
      (void)CloseHandle(hEv);
      return DM_IO;
    }
    uGot += (size_t)dwRead;
  }
  (void)CloseHandle(hEv);
  return DM_SUCCESS;
}

static void yw__proc_win_stdin_wd_thread(void *pvArg)
{
  HANDLE hIn = (HANDLE)pvArg;
  uint8 au8Buf[32];
  HANDLE hEv = CreateEventW(NULL, TRUE, FALSE, NULL);

  for (;;)
  {
    OVERLAPPED stOv;
    DWORD dwRead = 0u;
    BOOL bOk = FALSE;

    memset(&stOv, 0, sizeof(stOv));
    stOv.hEvent = hEv;
    if (NULL != hEv)
    {
      (void)ResetEvent(hEv);
      bOk = ReadFile(hIn, au8Buf, (DWORD)sizeof(au8Buf), &dwRead, &stOv);
    }
    else
    {
      bOk = ReadFile(hIn, au8Buf, (DWORD)sizeof(au8Buf), &dwRead, NULL);
    }
    if (!bOk)
    {
      DWORD dwErr = GetLastError();
      if ((ERROR_IO_PENDING == dwErr) && (NULL != hEv))
      {
        if (!GetOverlappedResult(hIn, &stOv, &dwRead, TRUE))
        {
          ExitProcess(1u);
        }
      }
      else if (ERROR_INVALID_PARAMETER == dwErr)
      {
        if (!ReadFile(hIn, au8Buf, (DWORD)sizeof(au8Buf), &dwRead, NULL))
        {
          ExitProcess(1u);
        }
      }
      else
      {
        ExitProcess(1u);
      }
    }
    if (0u == dwRead)
    {
      ExitProcess(1u);
    }
  }
}
#else
static int yw__proc_posix_read_stdin_exact(dm_out uint8 *pu8Out, dm_in size_t uLen)
{
  uint64 u64DeadlineNs = dm_hrtime() + 5000000000ULL;
  size_t uGot = 0u;

  while (uGot < uLen)
  {
    uint64 u64NowNs = dm_hrtime();
    struct pollfd stPfd;
    int iRemMs = 0;
    int iPr = 0;
    uint32 u32Rev = 0u;
    ssize_t iRd = 0;

    if (u64NowNs >= u64DeadlineNs)
    {
      return DM_TIMEOUT;
    }
    iRemMs = (int)((u64DeadlineNs - u64NowNs + 999999ULL) / 1000000ULL);
    memset(&stPfd, 0, sizeof(stPfd));
    stPfd.fd = STDIN_FILENO;
    stPfd.events = POLLIN | POLLHUP | POLLERR;
    iPr = poll(&stPfd, 1, iRemMs);
    if (iPr < 0)
    {
      if (EINTR == errno)
      {
        continue;
      }
      return DM_IO;
    }
    if (0 == iPr)
    {
      return DM_TIMEOUT;
    }
    u32Rev = (uint32)(unsigned short)stPfd.revents;
    if ((0u == (u32Rev & (uint32)POLLIN)) &&
        (0u != (u32Rev & ((uint32)POLLHUP | (uint32)POLLERR | (uint32)POLLNVAL))))
    {
      return DM_IO;
    }
    iRd = read(STDIN_FILENO, pu8Out + uGot, uLen - uGot);
    if (iRd > 0)
    {
      uGot += (size_t)iRd;
      continue;
    }
    if (0 == iRd)
    {
      return DM_IO;
    }
    if ((EINTR == errno) || (EAGAIN == errno) || (EWOULDBLOCK == errno))
    {
      continue;
    }
    return DM_IO;
  }
  return DM_SUCCESS;
}

static void yw__proc_posix_hard_exit(void)
{
  /* 与 Linux PR_SET_PDEATHSIG(SIGKILL) / Win JOB_OBJECT 语义对齐，绕开用户态 _exit 拦截 */
  (void)kill(getpid(), SIGKILL);
  _exit(1);
}

static void yw__proc_posix_stdin_wd_thread(void *pvArg)
{
  struct pollfd stPfd;

  (void)pvArg;
  for (;;)
  {
    int iRc = 0;
    uint32 u32Rev = 0u;

    memset(&stPfd, 0, sizeof(stPfd));
    stPfd.fd = STDIN_FILENO;
    stPfd.events = POLLIN | POLLHUP | POLLERR;
    iRc = poll(&stPfd, 1, -1);
    if (iRc < 0)
    {
      if (EINTR == errno)
      {
        continue;
      }
      yw__proc_posix_hard_exit();
    }
    if (0 == iRc)
    {
      continue;
    }
    u32Rev = (uint32)(unsigned short)stPfd.revents;
    if (0u != (u32Rev & ((uint32)POLLHUP | (uint32)POLLERR | (uint32)POLLNVAL)))
    {
      yw__proc_posix_hard_exit();
    }
    if (0u != (u32Rev & (uint32)POLLIN))
    {
      uint8 au8Buf[64];
      ssize_t iRd = read(STDIN_FILENO, au8Buf, sizeof(au8Buf));
      if (0 == iRd)
      {
        yw__proc_posix_hard_exit();
      }
      if ((iRd < 0) && (EINTR != errno) && (EAGAIN != errno))
      {
        yw__proc_posix_hard_exit();
      }
    }
  }
}
#endif

int yw_plat_proc_worker_read_nonce_and_arm_watchdog(dm_out uint8 au8NonceOut[16])
{
  dm_thread_t stTid;
  int iRc = DM_SUCCESS;

  if (NULL == au8NonceOut)
  {
    return DM_INVALID;
  }
  memset(au8NonceOut, 0, 16u);
#if defined(_WIN32)
  {
    HANDLE hIn = GetStdHandle(STD_INPUT_HANDLE);

    if ((NULL == hIn) || (INVALID_HANDLE_VALUE == hIn))
    {
      return DM_IO;
    }
    iRc = yw__proc_win_read_stdin_exact(hIn, au8NonceOut, 16u);
    if (DM_SUCCESS != iRc)
    {
      return iRc;
    }
    if (0 != dm_thread_create(&stTid, yw__proc_win_stdin_wd_thread, hIn))
    {
      return DM_IO;
    }
    (void)dm_thread_detach(&stTid);
    return DM_SUCCESS;
  }
#else
  {
    pid_t iOrigPpid = getppid();

#if defined(__linux__)
    (void)prctl(PR_SET_PDEATHSIG, SIGKILL);
    if ((getppid() != iOrigPpid) || (getppid() <= 1))
    {
      yw__proc_posix_hard_exit();
    }
#else
    (void)iOrigPpid;
#endif
    iRc = yw__proc_posix_read_stdin_exact(au8NonceOut, 16u);
    if (DM_SUCCESS != iRc)
    {
      return iRc;
    }
    if (0 != dm_thread_create(&stTid, yw__proc_posix_stdin_wd_thread, NULL))
    {
      return DM_IO;
    }
    (void)dm_thread_detach(&stTid);
    return DM_SUCCESS;
  }
#endif
}

#if defined(__APPLE__)
typedef struct yw__hidutil_ctx
{
  dm_process_st stProc;
  bool_t bEnable;
} yw__hidutil_ctx_st;

static void yw__hidutil_close_cb(dm_handle_st *pstHandle)
{
  yw__hidutil_ctx_st *pstCtx = (yw__hidutil_ctx_st *)dm_handle_get_data(pstHandle);
  if (NULL != pstCtx)
  {
    dm_free_tag(pstCtx);
  }
  return;
}

static void yw__hidutil_exit_cb(dm_process_st *pstProc, int64_t i64ExitStatus, int iTermSignal)
{
  if ((0 != i64ExitStatus) || (0 != iTermSignal))
  {
    DM_LOG_WARN("hidutil exited status=%lld sig=%d", (long long)i64ExitStatus, iTermSignal);
  }
  dm_close((dm_handle_st *)pstProc, yw__hidutil_close_cb);
  return;
}
#endif

int yw_plat_proc_set_caps_no_delay(dm_in bool_t bEnable)
{
#if defined(__APPLE__)
  yw__hidutil_ctx_st *pstCtx = NULL;
  dm_process_options_st stOpt;
  dm_stdio_container_st astStdio[3];
  char *apcArgs[5];
  int iRc = 0;

  pstCtx = (yw__hidutil_ctx_st *)dm_malloc_tag(sizeof(yw__hidutil_ctx_st), YW_MEM_TAG_PLAT);
  if (NULL == pstCtx)
  {
    return DM_ALLOC;
  }
  memset(pstCtx, 0, sizeof(*pstCtx));
  pstCtx->bEnable = bEnable;
  dm_handle_set_data((dm_handle_st *)&pstCtx->stProc, pstCtx);

  memset(&stOpt, 0, sizeof(stOpt));
  memset(astStdio, 0, sizeof(astStdio));
  astStdio[0].flags = DM_IGNORE;
  astStdio[1].flags = DM_IGNORE;
  astStdio[2].flags = DM_IGNORE;

  apcArgs[0] = (char *)(uintptr_t)"/usr/bin/hidutil";
  apcArgs[1] = (char *)(uintptr_t)"property";
  apcArgs[2] = (char *)(uintptr_t)"--set";
  apcArgs[3] = (char *)(uintptr_t)((DM_TRUE == bEnable) ? "{\"CapsLockDelayOverride\":0}"
                                                        : "{\"CapsLockDelayOverride\":-1}");
  apcArgs[4] = NULL;

  stOpt.exit_cb = yw__hidutil_exit_cb;
  stOpt.file = "/usr/bin/hidutil";
  stOpt.args = apcArgs;
  stOpt.stdio_count = 3;
  stOpt.stdio = astStdio;

  iRc = dm_spawn(dm_default_loop(), &pstCtx->stProc, &stOpt);
  if (0 != iRc)
  {
    DM_LOG_WARN("spawn /usr/bin/hidutil failed: %d", iRc);
    dm_free_tag(pstCtx);
    return DM_IO;
  }
  return DM_SUCCESS;
#else
  (void)bEnable;
  return DM_UNSUPPORTED;
#endif
}

#if defined(__APPLE__)
static int yw__proc_xml_escape(dm_in const char *pcSrc, dm_out char *pcDst, dm_in size_t uCap)
{
  size_t uOut = 0u;
  size_t uI = 0u;

  if ((NULL == pcSrc) || (NULL == pcDst) || (0u == uCap))
  {
    return DM_INVALID;
  }
  for (uI = 0u; '\0' != pcSrc[uI]; uI++)
  {
    const char *pcRep = NULL;
    size_t uRepLen = 0u;

    if ('&' == pcSrc[uI])
    {
      pcRep = "&amp;";
      uRepLen = 5u;
    }
    else if ('<' == pcSrc[uI])
    {
      pcRep = "&lt;";
      uRepLen = 4u;
    }
    else if ('>' == pcSrc[uI])
    {
      pcRep = "&gt;";
      uRepLen = 4u;
    }
    else if ('"' == pcSrc[uI])
    {
      pcRep = "&quot;";
      uRepLen = 6u;
    }
    else if ('\'' == pcSrc[uI])
    {
      pcRep = "&apos;";
      uRepLen = 6u;
    }
    if (NULL != pcRep)
    {
      if ((uOut + uRepLen) >= uCap)
      {
        return DM_RANGE;
      }
      memcpy(pcDst + uOut, pcRep, uRepLen);
      uOut += uRepLen;
    }
    else
    {
      if ((uOut + 1u) >= uCap)
      {
        return DM_RANGE;
      }
      pcDst[uOut++] = pcSrc[uI];
    }
  }
  pcDst[uOut] = '\0';
  return DM_SUCCESS;
}
#endif

#if defined(_WIN32)
static int yw__proc_win_set_tools_autostart(dm_in bool_t bEnable, dm_in const char *pcAppBinPath)
{
  static const wchar_t s_awRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
  static const wchar_t s_awValName[] = L"YiweiTools";
  HKEY hKey = NULL;
  LONG lRc = ERROR_SUCCESS;

  if (DM_FALSE == bEnable)
  {
    lRc = RegOpenKeyExW(HKEY_CURRENT_USER, s_awRunKey, 0u, KEY_SET_VALUE, &hKey);
    if (ERROR_FILE_NOT_FOUND == lRc)
    {
      return DM_SUCCESS;
    }
    if (ERROR_SUCCESS != lRc)
    {
      return DM_IO;
    }
    lRc = RegDeleteValueW(hKey, s_awValName);
    (void)RegCloseKey(hKey);
    if ((ERROR_SUCCESS == lRc) || (ERROR_FILE_NOT_FOUND == lRc))
    {
      return DM_SUCCESS;
    }
    return DM_IO;
  }

  {
    char acBin[1024];
    wchar_t awPath[1024];
    wchar_t awVal[1030];
    size_t uI = 0u;
    size_t uWLen = 0u;
    int iWide = 0;

    acBin[0] = '\0';
    if ((NULL != pcAppBinPath) && ('\0' != pcAppBinPath[0]))
    {
      int iWr = snprintf(acBin, sizeof(acBin), "%s", pcAppBinPath);
      if ((iWr <= 0) || ((size_t)iWr >= sizeof(acBin)))
      {
        return DM_RANGE;
      }
    }
    else
    {
      int iExeRc = yw_plat_proc_exe_path(acBin, sizeof(acBin));
      if (DM_SUCCESS != iExeRc)
      {
        return iExeRc;
      }
    }
    for (uI = 0u; '\0' != acBin[uI]; uI++)
    {
      uint8 u8Ch = (uint8)acBin[uI];
      if ((u8Ch < 0x20u) || (0x7Fu == u8Ch) || ('"' == (char)u8Ch))
      {
        return DM_INVALID;
      }
    }
    iWide = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, acBin, -1, awPath, 1024);
    if (iWide <= 1)
    {
      return (ERROR_INSUFFICIENT_BUFFER == GetLastError()) ? DM_RANGE : DM_INVALID;
    }
    uWLen = (size_t)(iWide - 1);
    if ((uWLen + 3u) > 1030u)
    {
      return DM_RANGE;
    }
    awVal[0] = L'"';
    memcpy(awVal + 1, awPath, uWLen * sizeof(wchar_t));
    awVal[uWLen + 1u] = L'"';
    awVal[uWLen + 2u] = L'\0';

    lRc = RegCreateKeyExW(HKEY_CURRENT_USER, s_awRunKey, 0u, NULL, 0u, KEY_SET_VALUE, NULL, &hKey,
                          NULL);
    if (ERROR_SUCCESS != lRc)
    {
      return DM_IO;
    }
    lRc = RegSetValueExW(hKey, s_awValName, 0u, REG_SZ, (const BYTE *)awVal,
                         (DWORD)((uWLen + 3u) * sizeof(wchar_t)));
    (void)RegCloseKey(hKey);
    return (ERROR_SUCCESS == lRc) ? DM_SUCCESS : DM_IO;
  }
}
#endif

int yw_plat_proc_set_tools_autostart(dm_in bool_t bEnable, dm_in const char *pcAppBinPath)
{
#if defined(__APPLE__)
  static const char s_acLabel[] = "org.yiwei.tools.YiweiTools";
  static const char s_acLegacy[] = "org.yiwei.tools.autostart";
  static const char s_acSuffix[] = "/YiweiTools.app/Contents/MacOS/YiweiTools";
  const char *pcEnvDir = getenv("YW_LAUNCH_AGENTS_DIR");
  const char *pcHome = getenv("HOME");
  char acDir[512];
  char acPlist[640];
  char acLegacy[640];
  char acBin[512];
  char acEsc[1024];
  char acXml[2048];
  int iWr = 0;

  if ((NULL != pcEnvDir) && ('\0' != pcEnvDir[0]))
  {
    iWr = snprintf(acDir, sizeof(acDir), "%s", pcEnvDir);
  }
  else if ((NULL != pcHome) && ('\0' != pcHome[0]))
  {
    iWr = snprintf(acDir, sizeof(acDir), "%s/Library/LaunchAgents", pcHome);
  }
  else
  {
    return DM_INVALID;
  }
  if ((iWr <= 0) || ((size_t)iWr >= sizeof(acDir)))
  {
    return DM_RANGE;
  }
  iWr = snprintf(acPlist, sizeof(acPlist), "%s/%s.plist", acDir, s_acLabel);
  if ((iWr <= 0) || ((size_t)iWr >= sizeof(acPlist)))
  {
    return DM_RANGE;
  }
  iWr = snprintf(acLegacy, sizeof(acLegacy), "%s/%s.plist", acDir, s_acLegacy);
  if ((iWr > 0) && ((size_t)iWr < sizeof(acLegacy)))
  {
    (void)unlink(acLegacy);
  }
  if (DM_FALSE == bEnable)
  {
    if ((0 != unlink(acPlist)) && (ENOENT != errno))
    {
      return DM_IO;
    }
    return DM_SUCCESS;
  }

  acBin[0] = '\0';
  if ((NULL != pcAppBinPath) && ('\0' != pcAppBinPath[0]))
  {
    iWr = snprintf(acBin, sizeof(acBin), "%s", pcAppBinPath);
  }
  else
  {
    char acExe[512];
    if ((DM_SUCCESS == yw_plat_proc_exe_path(acExe, sizeof(acExe))) &&
        (NULL != strstr(acExe, s_acSuffix)))
    {
      iWr = snprintf(acBin, sizeof(acBin), "%s", acExe);
    }
    else if ((NULL != pcHome) && ('\0' != pcHome[0]))
    {
      iWr = snprintf(acBin, sizeof(acBin), "%s/Applications%s", pcHome, s_acSuffix);
    }
    else
    {
      return DM_INVALID;
    }
  }
  if ((iWr <= 0) || ((size_t)iWr >= sizeof(acBin)))
  {
    return DM_RANGE;
  }
  if (DM_SUCCESS != yw__proc_xml_escape(acBin, acEsc, sizeof(acEsc)))
  {
    return DM_RANGE;
  }
  if (DM_SUCCESS != dm_fs_mkdir_p(acDir, 0700))
  {
    return DM_IO;
  }
  iWr = snprintf(acXml, sizeof(acXml),
                 "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                 "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
                 "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                 "<plist version=\"1.0\">\n"
                 "<dict>\n"
                 "\t<key>Label</key>\n"
                 "\t<string>%s</string>\n"
                 "\t<key>ProgramArguments</key>\n"
                 "\t<array>\n"
                 "\t\t<string>%s</string>\n"
                 "\t</array>\n"
                 "\t<key>RunAtLoad</key>\n"
                 "\t<true/>\n"
                 "\t<key>KeepAlive</key>\n"
                 "\t<false/>\n"
                 "</dict>\n"
                 "</plist>\n",
                 s_acLabel, acEsc);
  if ((iWr <= 0) || ((size_t)iWr >= sizeof(acXml)))
  {
    return DM_RANGE;
  }
  return dm_fs_write_atomic(acPlist, acXml, (size_t)iWr, 0644);
#elif defined(_WIN32)
  return yw__proc_win_set_tools_autostart(bEnable, pcAppBinPath);
#else
  (void)bEnable;
  (void)pcAppBinPath;
  return DM_UNSUPPORTED;
#endif
}

int yw_plat_proc_exe_path(dm_out char *pcOut, dm_in size_t uCap)
{
  char acBuf[4096];
  size_t uLen = sizeof(acBuf);
  int iRc = 0;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return DM_INVALID;
  }
  pcOut[0] = '\0';
  iRc = dm_exepath(acBuf, &uLen);
  if (0 != iRc)
  {
    return (DM_ENOBUFS == iRc) ? DM_RANGE : DM_IO;
  }
  if ((0u == uLen) || (uLen >= (sizeof(acBuf) - 1u)))
  {
    return (0u == uLen) ? DM_IO : DM_RANGE;
  }
  if (uLen >= uCap)
  {
    return DM_RANGE;
  }
  memcpy(pcOut, acBuf, uLen + 1u);
  return DM_SUCCESS;
}

uint32 yw_plat_proc_llm_threads(void)
{
  uint32 u32Cores = (uint32)dm_available_parallelism();

  if (0u == u32Cores)
  {
    return 1u;
  }
  if (u32Cores > 4u)
  {
    return 4u;
  }
  return u32Cores;
}
