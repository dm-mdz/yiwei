/**
 ******************************************************************************
 * @file    main.c
 * @brief   一苇守护进程与语音热池工作进程单二进制入口（零 dm_main / 零 watchdog 进程）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.main"
#include "daemon.h"
#include "plat/yw_plat_path.h"
#include "service/yw_asr_svc.h"
#include <dm.h>
#include <dm/log.h>
#include <dm/mem.h>

#include <stdio.h>  /* fputs / stderr */
#include <string.h> /* memset / strcmp */

typedef enum yw_cli_mode
{
  YW_CLI_RUN = 0,
  YW_CLI_VERSION = 1,
  YW_CLI_SNAPSHOT = 2,
  YW_CLI_VOICE_WORKER = 3
} yw_cli_mode_et;

static int yw__print_version(void)
{
  (void)fputs("yiwei_d " YW_DAEMON_VERSION "\n", stderr);
  return 0;
}

static uint32 yw__parse_u32_strict(dm_in const char *pcStr)
{
  uint32 u32Val = 0u;
  size_t uI = 0u;

  if ((NULL == pcStr) || ('\0' == pcStr[0]))
  {
    return 0u;
  }
  for (uI = 0u; '\0' != pcStr[uI]; uI++)
  {
    if ((pcStr[uI] < '0') || (pcStr[uI] > '9'))
    {
      return 0u;
    }
    if (u32Val > 1000u)
    {
      return YW_ASR_THREADS_MAX;
    }
    u32Val = (u32Val * 10u) + (uint32)(pcStr[uI] - '0');
  }
  return u32Val;
}

static int yw__parse_cli(dm_in int argc, dm_in char **argv, dm_io yw_daemon_opt_st *pstOpt,
                         dm_out yw_asr_worker_opt_st *pstWorkerOpt, dm_out yw_cli_mode_et *peMode)
{
  int iIdx = 1;

  *peMode = YW_CLI_RUN;
  memset(pstWorkerOpt, 0, sizeof(*pstWorkerOpt));
  for (iIdx = 1; iIdx < argc; iIdx++)
  {
    const char *pcArg = argv[iIdx];
    if (NULL == pcArg)
    {
      continue;
    }
    if (0 == strcmp(pcArg, "--version"))
    {
      *peMode = YW_CLI_VERSION;
      return DM_SUCCESS;
    }
    if (0 == strcmp(pcArg, "--snapshot"))
    {
      *peMode = YW_CLI_SNAPSHOT;
    }
    else if (0 == strcmp(pcArg, "--voice-worker"))
    {
      *peMode = YW_CLI_VOICE_WORKER;
    }
    else if ((0 == strcmp(pcArg, "--model-dir")) && ((iIdx + 1) < argc))
    {
      pstWorkerOpt->pcModelDir = argv[++iIdx];
    }
    else if ((0 == strcmp(pcArg, "--local-model")) && ((iIdx + 1) < argc))
    {
      pstWorkerOpt->pcLocalModel = argv[++iIdx];
    }
    else if ((0 == strcmp(pcArg, "--asr-provider")) && ((iIdx + 1) < argc))
    {
      pstWorkerOpt->pcProvider = argv[++iIdx];
    }
    else if ((0 == strcmp(pcArg, "--asr-threads")) && ((iIdx + 1) < argc))
    {
      pstWorkerOpt->u32NumThreads = yw__parse_u32_strict(argv[++iIdx]);
    }
    else if (0 == strcmp(pcArg, "--no-signals"))
    {
      pstOpt->bInstallSignals = DM_FALSE;
    }
    else if (0 == strcmp(pcArg, "--no-p2"))
    {
      pstOpt->bDisableP2 = DM_TRUE;
    }
    else if ((0 == strcmp(pcArg, "--data-dir")) && ((iIdx + 1) < argc))
    {
      pstOpt->pcDataDir = argv[++iIdx];
    }
    else if ((0 == strcmp(pcArg, "--rime-dir")) && ((iIdx + 1) < argc))
    {
      pstOpt->pcRimeSharedDir = argv[++iIdx];
    }
    else if ((0 == strcmp(pcArg, "--lock-path")) && ((iIdx + 1) < argc))
    {
      pstOpt->pcLockPath = argv[++iIdx];
    }
    else if ((0 == strcmp(pcArg, "--ipc-path")) && ((iIdx + 1) < argc))
    {
      pstOpt->pcIpcPath = argv[++iIdx];
    }
    else
    {
      return DM_INVALID;
    }
  }
  return DM_SUCCESS;
}

int main(int argc, char **argv)
{
  yw_daemon_opt_st stOpt;
  yw_asr_worker_opt_st stWorkerOpt;
  yw_daemon_t *pstDaemon = NULL;
  yw_cli_mode_et eMode = YW_CLI_RUN;
  int iRc = DM_SUCCESS;
  int iExitCode = 0;

  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.bInstallSignals = DM_TRUE;
  stOpt.bUseAppContainerAcl = yw_plat_is_windows();
  stOpt.bStartUpdaterSchedule = DM_TRUE;

  iRc = yw__parse_cli(argc, argv, &stOpt, &stWorkerOpt, &eMode);
  if (DM_SUCCESS != iRc)
  {
    DM_LOG_ERROR("invalid command line arguments");
    return 2;
  }
  if (YW_CLI_VERSION == eMode)
  {
    return yw__print_version();
  }
  if (YW_CLI_VOICE_WORKER == eMode)
  {
    iExitCode = yw_asr_worker_main_ex(&stWorkerOpt);
    dm_mem_trim();
    return iExitCode;
  }
  if (YW_CLI_SNAPSHOT == eMode)
  {
    iRc = yw_daemon_snapshot(&stOpt);
    dm_mem_trim();
    return (DM_SUCCESS == iRc) ? 0 : 1;
  }

  iRc = yw_daemon_start(&stOpt, &pstDaemon);
  if (DM_SUCCESS != iRc)
  {
    DM_LOG_ERROR("yiwei_d start failed: %d (%s)", iRc, dm_errno_str(iRc));
    dm_mem_trim();
    return (DM_BUSY == iRc) ? 3 : 1;
  }

  iExitCode = yw_daemon_run(pstDaemon);
  yw_daemon_destroy(pstDaemon);
  dm_mem_trim();
  return iExitCode;
}
