/**
 ******************************************************************************
 * @file    yw_plat_proc_pipe.c
 * @brief   跨平台双向匿名管道工作子进程与原生父亡随亡守卫（kqueue/PDEATHSIG/Job）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.plat.pipe"
#include "yw_plat_proc.h"
#include <dm.h>
#include <dm/log.h>
#include <dm/mem.h>

#ifndef YW_MEM_TAG_PLAT
#define YW_MEM_TAG_PLAT 407
#endif

#include <stdio.h>
#include <string.h>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <sys/event.h>
#endif
#if defined(__linux__)
#include <sys/prctl.h>
#endif
#endif

#define YW__PIPE_ARGV_MAX 63u

struct yw_plat_pipe_proc
{
#if defined(_WIN32)
  HANDLE hProcess;
  HANDLE hJob;
  HANDLE hStdinWr;
  HANDLE hStdoutRd;
  DWORD dwPid;
#else
  pid_t iPid;
  int iStdinWr;
  int iStdoutRd;
#endif
  uint8 u8Exited;
};

#if defined(_WIN32)
static int yw__pipe_win_write_h(dm_in HANDLE hOut, dm_in const void *pvBuf, dm_in size_t uLen)
{
  const uint8 *pu8P = (const uint8 *)pvBuf;
  size_t uSent = 0u;

  if ((NULL == hOut) || (INVALID_HANDLE_VALUE == hOut))
  {
    return DM_IO;
  }
  while (uSent < uLen)
  {
    DWORD dwChunk = ((uLen - uSent) > 65536u) ? 65536u : (DWORD)(uLen - uSent);
    DWORD dwWr = 0u;
    if ((!WriteFile(hOut, pu8P + uSent, dwChunk, &dwWr, NULL)) || (0u == dwWr))
    {
      return DM_IO;
    }
    uSent += (size_t)dwWr;
  }
  return DM_SUCCESS;
}

static int yw__pipe_win_read_h(dm_in HANDLE hIn, dm_out void *pvBuf, dm_in size_t uLen)
{
  uint8 *pu8P = (uint8 *)pvBuf;
  size_t uGot = 0u;

  if ((NULL == hIn) || (INVALID_HANDLE_VALUE == hIn))
  {
    return DM_IO;
  }
  while (uGot < uLen)
  {
    DWORD dwChunk = ((uLen - uGot) > 65536u) ? 65536u : (DWORD)(uLen - uGot);
    DWORD dwRd = 0u;
    if ((!ReadFile(hIn, pu8P + uGot, dwChunk, &dwRd, NULL)) || (0u == dwRd))
    {
      return DM_IO;
    }
    uGot += (size_t)dwRd;
  }
  return DM_SUCCESS;
}

static int yw__pipe_win_build_cmd(dm_in const char *const *ppcArgv, dm_out wchar_t *pwCmd,
                                  dm_in size_t uCap)
{
  size_t uOff = 0u;
  size_t uIdx = 0u;

  pwCmd[0] = L'\0';
  for (uIdx = 0u; NULL != ppcArgv[uIdx]; uIdx++)
  {
    wchar_t awArg[1024];
    int iW = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, ppcArgv[uIdx], -1, awArg, 1024);
    size_t uLen = 0u;
    if (iW <= 0)
    {
      return DM_INVALID;
    }
    uLen = (size_t)(iW - 1);
    if ((uOff + uLen + 4u) >= uCap)
    {
      return DM_RANGE;
    }
    if (uIdx > 0u)
    {
      pwCmd[uOff++] = L' ';
    }
    pwCmd[uOff++] = L'"';
    memcpy(pwCmd + uOff, awArg, uLen * sizeof(wchar_t));
    uOff += uLen;
    pwCmd[uOff++] = L'"';
    pwCmd[uOff] = L'\0';
  }
  return DM_SUCCESS;
}

static int yw__pipe_win_spawn(dm_in const yw_plat_proc_opt_st *pstOpt,
                              dm_io yw_plat_pipe_proc_t *pstProc)
{
  SECURITY_ATTRIBUTES stSa;
  STARTUPINFOW stSi;
  PROCESS_INFORMATION stPi;
  HANDLE hInRd = NULL;
  HANDLE hInWr = NULL;
  HANDLE hOutRd = NULL;
  HANDLE hOutWr = NULL;
  wchar_t awCmd[4096];
  int iRc = yw__pipe_win_build_cmd(pstOpt->ppcArgv, awCmd, 4096u);

  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  memset(&stSa, 0, sizeof(stSa));
  stSa.nLength = sizeof(stSa);
  stSa.bInheritHandle = TRUE;
  if ((!CreatePipe(&hInRd, &hInWr, &stSa, 0)) || (!CreatePipe(&hOutRd, &hOutWr, &stSa, 0)))
  {
    if (NULL != hInRd)
    {
      (void)CloseHandle(hInRd);
    }
    if (NULL != hInWr)
    {
      (void)CloseHandle(hInWr);
    }
    return DM_IO;
  }
  (void)SetHandleInformation(hInWr, HANDLE_FLAG_INHERIT, 0);
  (void)SetHandleInformation(hOutRd, HANDLE_FLAG_INHERIT, 0);
  memset(&stSi, 0, sizeof(stSi));
  memset(&stPi, 0, sizeof(stPi));
  stSi.cb = sizeof(stSi);
  stSi.dwFlags = STARTF_USESTDHANDLES;
  stSi.hStdInput = hInRd;
  stSi.hStdOutput = hOutWr;
  stSi.hStdError = GetStdHandle(STD_ERROR_HANDLE);
  if (!CreateProcessW(NULL, awCmd, NULL, NULL, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, NULL,
                      NULL, &stSi, &stPi))
  {
    (void)CloseHandle(hInRd);
    (void)CloseHandle(hInWr);
    (void)CloseHandle(hOutRd);
    (void)CloseHandle(hOutWr);
    return DM_IO;
  }
  (void)CloseHandle(hInRd);
  (void)CloseHandle(hOutWr);
  if (DM_TRUE == pstOpt->bKillWithParent)
  {
    HANDLE hJob = CreateJobObjectW(NULL, NULL);
    if (NULL != hJob)
    {
      JOBOBJECT_EXTENDED_LIMIT_INFORMATION stInfo;
      memset(&stInfo, 0, sizeof(stInfo));
      stInfo.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
      (void)SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &stInfo,
                                    sizeof(stInfo));
      (void)AssignProcessToJobObject(hJob, stPi.hProcess);
      pstProc->hJob = hJob;
    }
  }
  (void)ResumeThread(stPi.hThread);
  (void)CloseHandle(stPi.hThread);
  pstProc->hProcess = stPi.hProcess;
  pstProc->dwPid = stPi.dwProcessId;
  pstProc->hStdinWr = hInWr;
  pstProc->hStdoutRd = hOutRd;
  return DM_SUCCESS;
}
#else
static int yw__pipe_posix_write_fd(dm_in int iFd, dm_in const void *pvBuf, dm_in size_t uLen)
{
  const uint8 *pu8P = (const uint8 *)pvBuf;
  size_t uSent = 0u;

  while (uSent < uLen)
  {
    ssize_t iWr = write(iFd, pu8P + uSent, uLen - uSent);
    if (iWr > 0)
    {
      uSent += (size_t)iWr;
      continue;
    }
    if ((iWr < 0) && (EINTR == errno))
    {
      continue;
    }
    return DM_IO;
  }
  return DM_SUCCESS;
}

static int yw__pipe_posix_read_fd(dm_in int iFd, dm_out void *pvBuf, dm_in size_t uLen)
{
  uint8 *pu8P = (uint8 *)pvBuf;
  size_t uGot = 0u;

  while (uGot < uLen)
  {
    ssize_t iRd = read(iFd, pu8P + uGot, uLen - uGot);
    if (iRd > 0)
    {
      uGot += (size_t)iRd;
      continue;
    }
    if ((iRd < 0) && (EINTR == errno))
    {
      continue;
    }
    return DM_IO;
  }
  return DM_SUCCESS;
}

static void yw__pipe_posix_exec_child(dm_in const yw_plat_proc_opt_st *pstOpt, dm_in int iInRd,
                                      dm_in int iOutWr, dm_in pid_t iParentPid)
{
  char *apcArgv[YW__PIPE_ARGV_MAX + 1u];
  size_t uIdx = 0u;

  (void)iParentPid;
#if defined(__linux__)
  if (DM_TRUE == pstOpt->bKillWithParent)
  {
    (void)prctl(PR_SET_PDEATHSIG, SIGKILL);
    if (getppid() != iParentPid)
    {
      _exit(127);
    }
  }
#endif
  if ((dup2(iInRd, STDIN_FILENO) < 0) || (dup2(iOutWr, STDOUT_FILENO) < 0))
  {
    _exit(126);
  }
  if (iInRd > STDERR_FILENO)
  {
    (void)close(iInRd);
  }
  if (iOutWr > STDERR_FILENO)
  {
    (void)close(iOutWr);
  }
  if (DM_TRUE == pstOpt->bRedirectNull)
  {
    int iNull = open("/dev/null", O_WRONLY);
    if (iNull >= 0)
    {
      (void)dup2(iNull, STDERR_FILENO);
      if (iNull > STDERR_FILENO)
      {
        (void)close(iNull);
      }
    }
  }
  if ((NULL != pstOpt->pcWorkDir) && ('\0' != pstOpt->pcWorkDir[0]))
  {
    if (0 != chdir(pstOpt->pcWorkDir))
    {
      _exit(126);
    }
  }
  for (uIdx = 0u; (uIdx < YW__PIPE_ARGV_MAX) && (NULL != pstOpt->ppcArgv[uIdx]); uIdx++)
  {
    apcArgv[uIdx] = (char *)(uintptr_t)pstOpt->ppcArgv[uIdx];
  }
  apcArgv[uIdx] = NULL;
  (void)execv(pstOpt->pcExePath, apcArgv);
  _exit(127);
}

static int yw__pipe_posix_spawn(dm_in const yw_plat_proc_opt_st *pstOpt,
                                dm_io yw_plat_pipe_proc_t *pstProc)
{
  int aiIn[2] = {-1, -1};
  int aiOut[2] = {-1, -1};
  pid_t iParentPid = getpid();
  pid_t iPid = -1;

  (void)signal(SIGPIPE, SIG_IGN);
  pstProc->iStdinWr = -1;
  pstProc->iStdoutRd = -1;
  if ((0 != pipe(aiIn)) || (0 != pipe(aiOut)))
  {
    if (aiIn[0] >= 0)
    {
      (void)close(aiIn[0]);
    }
    if (aiIn[1] >= 0)
    {
      (void)close(aiIn[1]);
    }
    return DM_IO;
  }
  (void)fcntl(aiIn[1], F_SETFD, FD_CLOEXEC);
  (void)fcntl(aiOut[0], F_SETFD, FD_CLOEXEC);
  iPid = fork();
  if (iPid < 0)
  {
    (void)close(aiIn[0]);
    (void)close(aiIn[1]);
    (void)close(aiOut[0]);
    (void)close(aiOut[1]);
    return DM_IO;
  }
  if (0 == iPid)
  {
    (void)close(aiIn[1]);
    (void)close(aiOut[0]);
    yw__pipe_posix_exec_child(pstOpt, aiIn[0], aiOut[1], iParentPid);
  }
  (void)close(aiIn[0]);
  (void)close(aiOut[1]);
  pstProc->iPid = iPid;
  pstProc->iStdinWr = aiIn[1];
  pstProc->iStdoutRd = aiOut[0];
  return DM_SUCCESS;
}

static void yw__pipe_posix_reap(dm_io yw_plat_pipe_proc_t *pstProc)
{
  int iStat = 0;
  pid_t iRet = -1;

  if (0u != pstProc->u8Exited)
  {
    return;
  }
  do
  {
    iRet = waitpid(pstProc->iPid, &iStat, WNOHANG);
  } while ((iRet < 0) && (EINTR == errno));
  if ((iRet == pstProc->iPid) || ((iRet < 0) && (ECHILD == errno)))
  {
    pstProc->u8Exited = 1u;
  }
  return;
}
#endif

#if defined(__APPLE__)
static void yw__pipe_mac_ppid_guard(void *pvArg)
{
  pid_t iParentPid = (pid_t)(uintptr_t)pvArg;
  int iKq = -1;
  struct kevent stChg;
  struct kevent stEv;

  if (iParentPid <= 1)
  {
    _exit(0);
  }
  iKq = kqueue();
  if (iKq >= 0)
  {
    EV_SET(&stChg, (uintptr_t)iParentPid, EVFILT_PROC, EV_ADD | EV_ONESHOT, NOTE_EXIT, 0, NULL);
    if (0 == kevent(iKq, &stChg, 1, NULL, 0, NULL))
    {
      if (getppid() != iParentPid)
      {
        _exit(0);
      }
      for (;;)
      {
        int iN = kevent(iKq, NULL, 0, &stEv, 1, NULL);
        if ((iN > 0) || ((iN < 0) && (EINTR != errno)))
        {
          _exit(0);
        }
      }
    }
    (void)close(iKq);
  }
  while (getppid() == iParentPid)
  {
    dm_sleep(200u);
  }
  _exit(0);
}
#endif

int yw_plat_pipe_proc_spawn(dm_in const yw_plat_proc_opt_st *pstOpt,
                            dm_out yw_plat_pipe_proc_t **ppstOut)
{
  yw_plat_pipe_proc_t *pstProc = NULL;
  size_t uArgCnt = 0u;
  int iRc = DM_SUCCESS;

  if ((NULL == pstOpt) || (NULL == pstOpt->pcExePath) || ('\0' == pstOpt->pcExePath[0]) ||
      (NULL == pstOpt->ppcArgv) || (NULL == pstOpt->ppcArgv[0]) || (NULL == ppstOut))
  {
    return DM_INVALID;
  }
  for (uArgCnt = 0u; NULL != pstOpt->ppcArgv[uArgCnt]; uArgCnt++)
  {
    if (uArgCnt >= YW__PIPE_ARGV_MAX)
    {
      return DM_RANGE;
    }
  }
  *ppstOut = NULL;
  pstProc = (yw_plat_pipe_proc_t *)dm_calloc_tag(1u, sizeof(yw_plat_pipe_proc_t), YW_MEM_TAG_PLAT);
  if (NULL == pstProc)
  {
    return DM_ALLOC;
  }
#if defined(_WIN32)
  iRc = yw__pipe_win_spawn(pstOpt, pstProc);
#else
  iRc = yw__pipe_posix_spawn(pstOpt, pstProc);
#endif
  if (DM_SUCCESS != iRc)
  {
    dm_free_tag(pstProc);
    return iRc;
  }
  *ppstOut = pstProc;
  return DM_SUCCESS;
}

int yw_plat_pipe_proc_write(dm_io yw_plat_pipe_proc_t *pstProc, dm_in const void *pvBuf,
                            dm_in size_t uLen)
{
  if ((NULL == pstProc) || ((uLen > 0u) && (NULL == pvBuf)))
  {
    return DM_INVALID;
  }
  if (0u == uLen)
  {
    return DM_SUCCESS;
  }
#if defined(_WIN32)
  return yw__pipe_win_write_h(pstProc->hStdinWr, pvBuf, uLen);
#else
  if (pstProc->iStdinWr < 0)
  {
    return DM_IO;
  }
  return yw__pipe_posix_write_fd(pstProc->iStdinWr, pvBuf, uLen);
#endif
}

int yw_plat_pipe_proc_read(dm_io yw_plat_pipe_proc_t *pstProc, dm_out void *pvBuf,
                           dm_in size_t uLen)
{
  if ((NULL == pstProc) || ((uLen > 0u) && (NULL == pvBuf)))
  {
    return DM_INVALID;
  }
  if (0u == uLen)
  {
    return DM_SUCCESS;
  }
#if defined(_WIN32)
  return yw__pipe_win_read_h(pstProc->hStdoutRd, pvBuf, uLen);
#else
  if (pstProc->iStdoutRd < 0)
  {
    return DM_IO;
  }
  return yw__pipe_posix_read_fd(pstProc->iStdoutRd, pvBuf, uLen);
#endif
}

int yw_plat_pipe_proc_pid(dm_in const yw_plat_pipe_proc_t *pstProc, dm_out int64 *pi64PidOut)
{
  if ((NULL == pstProc) || (NULL == pi64PidOut))
  {
    return DM_INVALID;
  }
#if defined(_WIN32)
  *pi64PidOut = (int64)pstProc->dwPid;
#else
  *pi64PidOut = (int64)pstProc->iPid;
#endif
  return DM_SUCCESS;
}

int yw_plat_pipe_proc_is_alive(dm_io yw_plat_pipe_proc_t *pstProc, dm_out bool_t *pbAliveOut)
{
  if ((NULL == pstProc) || (NULL == pbAliveOut))
  {
    return DM_INVALID;
  }
#if defined(_WIN32)
  if ((0u == pstProc->u8Exited) && (NULL != pstProc->hProcess))
  {
    if (WAIT_OBJECT_0 == WaitForSingleObject(pstProc->hProcess, 0u))
    {
      pstProc->u8Exited = 1u;
    }
  }
#else
  yw__pipe_posix_reap(pstProc);
#endif
  *pbAliveOut = (0u == pstProc->u8Exited) ? DM_TRUE : DM_FALSE;
  return DM_SUCCESS;
}

void yw_plat_pipe_proc_destroy(dm_io yw_plat_pipe_proc_t *pstProc)
{
  uint32 u32Wait = 0u;

  if (NULL == pstProc)
  {
    return;
  }
#if defined(_WIN32)
  if (NULL != pstProc->hStdinWr)
  {
    (void)CloseHandle(pstProc->hStdinWr);
    pstProc->hStdinWr = NULL;
  }
  if (NULL != pstProc->hStdoutRd)
  {
    (void)CloseHandle(pstProc->hStdoutRd);
    pstProc->hStdoutRd = NULL;
  }
  if ((0u == pstProc->u8Exited) && (NULL != pstProc->hProcess))
  {
    if (WAIT_OBJECT_0 != WaitForSingleObject(pstProc->hProcess, 1200u))
    {
      (void)TerminateProcess(pstProc->hProcess, 1u);
      (void)WaitForSingleObject(pstProc->hProcess, 500u);
    }
    pstProc->u8Exited = 1u;
  }
  if (NULL != pstProc->hJob)
  {
    (void)CloseHandle(pstProc->hJob);
  }
  if (NULL != pstProc->hProcess)
  {
    (void)CloseHandle(pstProc->hProcess);
  }
  (void)u32Wait;
#else
  if (pstProc->iStdinWr >= 0)
  {
    (void)close(pstProc->iStdinWr);
    pstProc->iStdinWr = -1;
  }
  if (pstProc->iStdoutRd >= 0)
  {
    (void)close(pstProc->iStdoutRd);
    pstProc->iStdoutRd = -1;
  }
  for (u32Wait = 0u; (u32Wait < 60u) && (0u == pstProc->u8Exited); u32Wait++)
  {
    yw__pipe_posix_reap(pstProc);
    if (0u == pstProc->u8Exited)
    {
      dm_sleep(20u);
    }
  }
  if (0u == pstProc->u8Exited)
  {
    (void)kill(pstProc->iPid, SIGTERM);
    for (u32Wait = 0u; (u32Wait < 25u) && (0u == pstProc->u8Exited); u32Wait++)
    {
      yw__pipe_posix_reap(pstProc);
      if (0u == pstProc->u8Exited)
      {
        dm_sleep(20u);
      }
    }
  }
  if (0u == pstProc->u8Exited)
  {
    (void)kill(pstProc->iPid, SIGKILL);
    for (u32Wait = 0u; (u32Wait < 15u) && (0u == pstProc->u8Exited); u32Wait++)
    {
      yw__pipe_posix_reap(pstProc);
      if (0u == pstProc->u8Exited)
      {
        dm_sleep(10u);
      }
    }
  }
#endif
  dm_free_tag(pstProc);
  return;
}

int yw_plat_proc_std_write(dm_in const void *pvBuf, dm_in size_t uLen)
{
  if ((uLen > 0u) && (NULL == pvBuf))
  {
    return DM_INVALID;
  }
  if (0u == uLen)
  {
    return DM_SUCCESS;
  }
#if defined(_WIN32)
  (void)_setmode(_fileno(stdout), _O_BINARY);
  return yw__pipe_win_write_h(GetStdHandle(STD_OUTPUT_HANDLE), pvBuf, uLen);
#else
  return yw__pipe_posix_write_fd(STDOUT_FILENO, pvBuf, uLen);
#endif
}

int yw_plat_proc_std_read(dm_out void *pvBuf, dm_in size_t uLen)
{
  if ((uLen > 0u) && (NULL == pvBuf))
  {
    return DM_INVALID;
  }
  if (0u == uLen)
  {
    return DM_SUCCESS;
  }
#if defined(_WIN32)
  (void)_setmode(_fileno(stdin), _O_BINARY);
  return yw__pipe_win_read_h(GetStdHandle(STD_INPUT_HANDLE), pvBuf, uLen);
#else
  return yw__pipe_posix_read_fd(STDIN_FILENO, pvBuf, uLen);
#endif
}

int yw_plat_proc_arm_parent_death_guard(void)
{
#if defined(_WIN32)
  (void)_setmode(_fileno(stdin), _O_BINARY);
  (void)_setmode(_fileno(stdout), _O_BINARY);
  return DM_SUCCESS;
#elif defined(__linux__)
  (void)signal(SIGPIPE, SIG_IGN);
  (void)prctl(PR_SET_PDEATHSIG, SIGKILL);
  return DM_SUCCESS;
#elif defined(__APPLE__)
  {
    dm_thread_t stTid;
    pid_t iParentPid = getppid();
    (void)signal(SIGPIPE, SIG_IGN);
    if (iParentPid <= 1)
    {
      _exit(0);
    }
    if (0 != dm_thread_create(&stTid, yw__pipe_mac_ppid_guard, (void *)(uintptr_t)iParentPid))
    {
      return DM_FAILD;
    }
    return DM_SUCCESS;
  }
#else
  (void)signal(SIGPIPE, SIG_IGN);
  return DM_SUCCESS;
#endif
}
