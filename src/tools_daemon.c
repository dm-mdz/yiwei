/**
 ******************************************************************************
 * @file    tools_daemon.c
 * @brief   一苇工具独立守护进程入口（yiwei_tools_d：薄封装 tools_svc，供跨平台与单测复用）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "tools_svc.h"
#include <dm.h>

#include <stdio.h>
#include <string.h>

#ifndef YW_VERSION_STR
#define YW_VERSION_STR "0.2.0"
#endif
#define YW__TOOLS_VER YW_VERSION_STR

int main(int argc, char **argv)
{
  yw_tools_svc_opt_st stOpt;
  yw_tools_svc_t *pstSvc = NULL;
  int iIdx = 1;
  int iRc = DM_SUCCESS;

  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.bInstallSignals = DM_TRUE;
  stOpt.bApplyAutostart = DM_TRUE;

  for (iIdx = 1; iIdx < argc; iIdx++)
  {
    if (0 == strcmp(argv[iIdx], "--version"))
    {
      (void)fputs("yiwei_tools_d " YW__TOOLS_VER "\n", stderr);
      return 0;
    }
    if ((0 == strcmp(argv[iIdx], "--data-dir")) && ((iIdx + 1) < argc))
    {
      stOpt.pcDataDir = argv[++iIdx];
    }
    else if ((0 == strcmp(argv[iIdx], "--ipc-path")) && ((iIdx + 1) < argc))
    {
      stOpt.pcIpcPath = argv[++iIdx];
    }
    else if ((0 == strcmp(argv[iIdx], "--lock-path")) && ((iIdx + 1) < argc))
    {
      stOpt.pcLockPath = argv[++iIdx];
    }
    else
    {
      return 2;
    }
  }

  if ((NULL != stOpt.pcDataDir) && ('\0' != stOpt.pcDataDir[0]))
  {
    stOpt.bApplyAutostart = DM_FALSE;
  }
  iRc = yw_tools_svc_create(&stOpt, &pstSvc);
  if (DM_SUCCESS != iRc)
  {
    return (DM_BUSY == iRc) ? 3 : 1;
  }
  (void)yw_tools_svc_run_blocking(pstSvc);
  yw_tools_svc_stop_and_destroy(pstSvc);
  return 0;
}
