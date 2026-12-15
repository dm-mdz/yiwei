/**
 ******************************************************************************
 * @file    yw_tray_upgrade.c
 * @brief   Windows 离线升级辅助、WinVerifyTrust 验签与 UAC 取消自动恢复 yiwei_d 实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_tray_upgrade.h"
#include "yw_ipc_proto.h"
#include "yw_win_pipe.h"

#include <shellapi.h>
#include <softpub.h>
#include <stdio.h>
#include <string.h>
#include <wintrust.h>

static int yw__upg_daemon_exe_path(dm_out wchar_t *pwOut, dm_in size_t uCap)
{
  wchar_t awSelf[MAX_PATH];
  wchar_t *pwSlash = NULL;
  DWORD dwLen = GetModuleFileNameW(NULL, awSelf, MAX_PATH);

  if ((0u == dwLen) || (dwLen >= MAX_PATH) || (NULL == pwOut) || (0u == uCap))
  {
    return -1;
  }
  pwSlash = wcsrchr(awSelf, L'\\');
  if (NULL == pwSlash)
  {
    return -1;
  }
  pwSlash[1] = L'\0';
  if ((wcslen(awSelf) + wcslen(L"yiwei_d.exe") + 1u) > uCap)
  {
    return -1;
  }
  (void)lstrcpynW(pwOut, awSelf, (int)uCap);
  (void)lstrcatW(pwOut, L"yiwei_d.exe");
  return 0;
}

int yw_tray_launch_daemon(void)
{
  wchar_t awDaemon[MAX_PATH];
  STARTUPINFOW stSi;
  PROCESS_INFORMATION stPi;

  if (0 != yw__upg_daemon_exe_path(awDaemon, MAX_PATH))
  {
    return -1;
  }
  if (INVALID_FILE_ATTRIBUTES == GetFileAttributesW(awDaemon))
  {
    return -1;
  }
  memset(&stSi, 0, sizeof(stSi));
  stSi.cb = (DWORD)sizeof(stSi);
  stSi.dwFlags = STARTF_USESHOWWINDOW;
  stSi.wShowWindow = SW_HIDE;
  memset(&stPi, 0, sizeof(stPi));

  if (!CreateProcessW(awDaemon, NULL, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &stSi,
                      &stPi))
  {
    return -1;
  }
  (void)CloseHandle(stPi.hThread);
  (void)CloseHandle(stPi.hProcess);
  return 0;
}

static int yw__upg_build_installer_path(dm_in const char *pcRemoteVer, dm_out wchar_t *pwOut,
                                        dm_in size_t uCap)
{
  wchar_t awLocalApp[MAX_PATH];
  wchar_t awVer[64];
  DWORD dwLen = 0u;
  size_t uI = 0u;

  if ((NULL == pcRemoteVer) || ('\0' == pcRemoteVer[0]) || (NULL == pwOut) || (0u == uCap))
  {
    return -1;
  }
  /* 严格校验版本号字符集，防止路径穿越 */
  for (uI = 0u; '\0' != pcRemoteVer[uI]; uI++)
  {
    char cCh = pcRemoteVer[uI];
    int bOk = (((cCh >= '0') && (cCh <= '9')) || ('.' == cCh) || ('-' == cCh) ||
               ((cCh >= 'a') && (cCh <= 'z')) || ((cCh >= 'A') && (cCh <= 'Z')))
                  ? 1
                  : 0;
    if ((0 == bOk) || (uI >= 31u))
    {
      return -1;
    }
  }
  if (NULL != strstr(pcRemoteVer, ".."))
  {
    return -1;
  }

  dwLen = GetEnvironmentVariableW(L"LOCALAPPDATA", awLocalApp, MAX_PATH);
  if ((0u == dwLen) || (dwLen >= MAX_PATH))
  {
    return -1;
  }
  if (0 == MultiByteToWideChar(CP_UTF8, 0u, pcRemoteVer, -1, awVer, 64))
  {
    return -1;
  }
  if (_snwprintf(pwOut, uCap, L"%ls\\Yiwei\\updates\\Yiwei-%ls-Win64-Setup.exe", awLocalApp,
                 awVer) < 0)
  {
    pwOut[0] = L'\0';
    return -1;
  }
  pwOut[uCap - 1u] = L'\0';
  return 0;
}

static int yw__upg_verify_installer(dm_in const wchar_t *pwInstallerPath)
{
  DWORD dwAttr = 0u;
  WINTRUST_FILE_INFO stFile;
  WINTRUST_DATA stData;
  GUID stAction = WINTRUST_ACTION_GENERIC_VERIFY_V2;
  LONG lTrust = 0;

  if ((NULL == pwInstallerPath) || (L'\0' == pwInstallerPath[0]))
  {
    return -1;
  }
  if (NULL != wcsstr(pwInstallerPath, L".."))
  {
    return -1;
  }
  dwAttr = GetFileAttributesW(pwInstallerPath);
  if ((INVALID_FILE_ATTRIBUTES == dwAttr) || (0u != (dwAttr & FILE_ATTRIBUTE_DIRECTORY)) ||
      (0u != (dwAttr & FILE_ATTRIBUTE_REPARSE_POINT)))
  {
    return -1;
  }

  memset(&stFile, 0, sizeof(stFile));
  stFile.cbStruct = (DWORD)sizeof(stFile);
  stFile.pcwszFilePath = pwInstallerPath;

  memset(&stData, 0, sizeof(stData));
  stData.cbStruct = (DWORD)sizeof(stData);
  stData.dwUIChoice = WTD_UI_NONE;
  stData.fdwRevocationChecks = WTD_REVOKE_NONE;
  stData.dwUnionChoice = WTD_CHOICE_FILE;
  stData.pFile = &stFile;
  stData.dwStateAction = WTD_STATEACTION_VERIFY;
  stData.dwProvFlags = WTD_SAFER_FLAG;

  lTrust = WinVerifyTrust(NULL, &stAction, &stData);
  stData.dwStateAction = WTD_STATEACTION_CLOSE;
  (void)WinVerifyTrust(NULL, &stAction, &stData);

  return (ERROR_SUCCESS == lTrust) ? 0 : -1;
}

static int yw__upg_wait_daemon_drained(dm_io yw_shell_ipc_t *pstIpc, dm_in uint32 u32TimeoutMs)
{
  char acEp[256];
  wchar_t awPipe[256];
  int bHavePipe = 0;
  ULONGLONG u64Start = GetTickCount64();

  if ((0 == yw_win_pipe_default_endpoint(acEp, sizeof(acEp))) &&
      (MultiByteToWideChar(CP_UTF8, 0u, acEp, -1, awPipe, 256) > 0))
  {
    bHavePipe = 1;
  }

  while ((GetTickCount64() - u64Start) < (ULONGLONG)u32TimeoutMs)
  {
    if (NULL != pstIpc)
    {
      (void)yw_shell_ipc_pump_notify(pstIpc);
    }
    if (0 != bHavePipe)
    {
      if (!WaitNamedPipeW(awPipe, 50u))
      {
        if (ERROR_FILE_NOT_FOUND == GetLastError())
        {
          return 0;
        }
      }
    }
    else if ((NULL != pstIpc) && (YW_IPC_ST_CONNECTED != yw_shell_ipc_state_get(pstIpc)))
    {
      return 0;
    }
    Sleep(50u);
  }
  return -1;
}

yw_tray_upg_res_et yw_tray_apply_offline_update(dm_io yw_shell_ipc_t *pstIpc,
                                                dm_in const char *pcRemoteVer, dm_in HWND hwndOwner)
{
  wchar_t awInstaller[MAX_PATH * 2];
  SHELLEXECUTEINFOW stSei;
  DWORD dwErr = 0u;
  DWORD dwExitCode = 1u;

  if (0 != yw__upg_build_installer_path(pcRemoteVer, awInstaller,
                                        sizeof(awInstaller) / sizeof(awInstaller[0])))
  {
    return YW_UPG_RES_VERIFY_ERR;
  }
  if (0 != yw__upg_verify_installer(awInstaller))
  {
    return YW_UPG_RES_VERIFY_ERR;
  }

  /* 1. 通知 yiwei_d 执行优雅排空（落盘 userdb + config.json，退出码 75），严格校验返回状态 */
  if (NULL == pstIpc)
  {
    return YW_UPG_RES_FAILED;
  }
  {
    yw_shell_rpc_io_st stRpc;
    uint8 au8Resp[64];
    int iRc = DM_PLUG_ERR_NOT_CON;

    memset(&stRpc, 0, sizeof(stRpc));
    stRpc.u16OpID = (uint16)YW_OP_UPDATER_APPLY;
    stRpc.pu8RespBuf = au8Resp;
    stRpc.uRespCap = sizeof(au8Resp);
    stRpc.u32TimeoutMs = 2000u;
    iRc = yw_shell_ipc_call(pstIpc, &stRpc);
    if ((DM_PLUG_OK != iRc) || (0 != stRpc.i32RespStatus))
    {
      return YW_UPG_RES_FAILED;
    }
  }
  /* 轮询确认守护进程与管道已排空关闭（超时 3.5s），绝不盲等 Sleep(400) */
  if (0 != yw__upg_wait_daemon_drained(pstIpc, 3500u))
  {
    return YW_UPG_RES_FAILED;
  }

  /* 2. 以 runas 提权启动静默覆盖安装器（Restart Manager 处理被占用 TSF DLL） */
  memset(&stSei, 0, sizeof(stSei));
  stSei.cbSize = (DWORD)sizeof(stSei);
  stSei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
  stSei.hwnd = hwndOwner;
  stSei.lpVerb = L"runas";
  stSei.lpFile = awInstaller;
  stSei.lpParameters = L"/SILENT /CLOSEAPPLICATIONS /RESTARTAPPLICATIONS";
  stSei.nShow = SW_SHOWNORMAL;

  if (!ShellExecuteExW(&stSei))
  {
    dwErr = GetLastError();
    /* 关键兜底（LLD-04 §4.2 / TC-WIN-04）：用户点 UAC 取消或启动失败，立即重新拉起 yiwei_d.exe */
    (void)yw_tray_launch_daemon();
    return (ERROR_CANCELLED == dwErr) ? YW_UPG_RES_CANCELLED : YW_UPG_RES_FAILED;
  }

  if (NULL != stSei.hProcess)
  {
    (void)WaitForSingleObject(stSei.hProcess, INFINITE);
    (void)GetExitCodeProcess(stSei.hProcess, &dwExitCode);
    (void)CloseHandle(stSei.hProcess);
  }

  if (0u != dwExitCode)
  {
    /* 安装器非 0 退出同样自动拉回当前 yiwei_d.exe，绝不令输入法停死 */
    (void)yw_tray_launch_daemon();
    return YW_UPG_RES_FAILED;
  }
  return YW_UPG_RES_OK;
}
