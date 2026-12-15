/**
 ******************************************************************************
 * @file    yw_cap_main.c
 * @brief   按需截图独立进程 yiwei_capture 主入口（Thread 0 UI 循环 + 后台 dm_default_loop）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#define DM_LOG_MOD "yiwei.cap.main"
#include "yw_cap_core.h"
#include "yw_cap_plat.h"
#include "../plat/yw_plat_path.h"
#include <dm/fs_util.h>
#include <dm/mem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct yw__cap_cli
{
  yw_cap_core_cfg_st stCfg;
  yw_cap_mode_et eAutoMode;
  bool_t bAutoTrigger;
  bool_t bHelp;
} yw__cap_cli_st;

static void yw__cap_parse_mode(const char *pcVal, yw__cap_cli_st *pstCli)
{
  pstCli->bAutoTrigger = DM_TRUE;
  if (0 == strcmp(pcVal, "long"))
  {
    pstCli->eAutoMode = YW_CAP_MODE_LONG;
  }
  else if (0 == strcmp(pcVal, "ocr"))
  {
    pstCli->eAutoMode = YW_CAP_MODE_OCR;
  }
  else
  {
    pstCli->eAutoMode = YW_CAP_MODE_SHOT;
  }
}

static void yw__cap_parse_args(int iArgc, char **ppcArgv, yw__cap_cli_st *pstCli)
{
  int iIdx = 1;
  pstCli->stCfg.u16Slot = 1u;
  pstCli->eAutoMode = YW_CAP_MODE_SHOT;
  for (iIdx = 1; (iIdx < iArgc) && (NULL != ppcArgv) && (NULL != ppcArgv[iIdx]); iIdx++)
  {
    const char *pcA = ppcArgv[iIdx];
    if ((0 == strcmp(pcA, "--help")) || (0 == strcmp(pcA, "-h")))
    {
      pstCli->bHelp = DM_TRUE;
    }
    else if (0 == strcmp(pcA, "--standalone"))
    {
      pstCli->stCfg.bStandalone = DM_TRUE;
    }
    else if ((0 == strcmp(pcA, "--ipc")) && ((iIdx + 1) < iArgc))
    {
      (void)snprintf(pstCli->stCfg.acIpcPath, sizeof(pstCli->stCfg.acIpcPath), "%s",
                     ppcArgv[++iIdx]);
    }
    else if ((0 == strcmp(pcA, "--run-dir")) && ((iIdx + 1) < iArgc))
    {
      (void)snprintf(pstCli->stCfg.acRunDir, sizeof(pstCli->stCfg.acRunDir), "%s", ppcArgv[++iIdx]);
    }
    else if ((0 == strcmp(pcA, "--save-dir")) && ((iIdx + 1) < iArgc))
    {
      (void)snprintf(pstCli->stCfg.acSaveDir, sizeof(pstCli->stCfg.acSaveDir), "%s",
                     ppcArgv[++iIdx]);
    }
    else if ((0 == strcmp(pcA, "--slot")) && ((iIdx + 1) < iArgc))
    {
      pstCli->stCfg.u16Slot = (uint16)strtoul(ppcArgv[++iIdx], NULL, 10);
    }
    else if ((0 == strcmp(pcA, "--warm-ms")) && ((iIdx + 1) < iArgc))
    {
      pstCli->stCfg.u32WarmMs = (uint32)strtoul(ppcArgv[++iIdx], NULL, 10);
    }
    else if ((0 == strcmp(pcA, "--mode")) && ((iIdx + 1) < iArgc))
    {
      yw__cap_parse_mode(ppcArgv[++iIdx], pstCli);
    }
  }
}

int main(int argc, char **argv)
{
  yw__cap_cli_st stCli;
  char acData[YW_CAP_PATH_MAX];
  yw_cap_core_t *pstCore = NULL;
  yw_cap_plat_ops_st stPlat;
  int iRc = DM_SUCCESS;

  memset(&stCli, 0, sizeof(stCli));
  memset(&stPlat, 0, sizeof(stPlat));
  acData[0] = '\0';
  dm_mem_tag_name(YW_MEM_TAG_CAP, "yw.capture");

  yw__cap_parse_args(argc, argv, &stCli);
  if (DM_TRUE == stCli.bHelp)
  {
    return 0;
  }
  if ('\0' == stCli.stCfg.acRunDir[0])
  {
    (void)yw_plat_user_data_dir(acData, sizeof(acData));
    (void)snprintf(stCli.stCfg.acRunDir, sizeof(stCli.stCfg.acRunDir), "%.*s/run",
                   (int)(YW_CAP_PATH_MAX - 8u), acData);
  }
  if ('\0' == stCli.stCfg.acSaveDir[0])
  {
    (void)snprintf(stCli.stCfg.acSaveDir, sizeof(stCli.stCfg.acSaveDir), "%s", "~/Desktop");
  }
  (void)dm_fs_mkdir_p(stCli.stCfg.acRunDir, 0700);

  iRc = yw_cap_core_create(&stCli.stCfg, NULL, &pstCore);
  if (DM_BUSY == iRc)
  {
    return YW_CAP_LOCK_EXIT;
  }
  if (DM_SUCCESS != iRc)
  {
    return 3;
  }
  iRc = yw_cap_plat_create(pstCore, stCli.stCfg.acSaveDir, &stPlat);
  if (DM_SUCCESS != iRc)
  {
    yw_cap_core_destroy(pstCore);
    return 4;
  }
  (void)yw_cap_core_set_plat_ops(pstCore, &stPlat);

  iRc = yw_cap_core_start(pstCore);
  if (DM_SUCCESS != iRc)
  {
    yw_cap_core_destroy(pstCore);
    yw_cap_plat_destroy(stPlat.pvUser);
    return 5;
  }
  if (DM_TRUE == stCli.bAutoTrigger)
  {
    (void)yw_cap_core_trigger_local(pstCore, stCli.eAutoMode);
  }
  if (NULL != stPlat.pfRunUiLoop)
  {
    (void)stPlat.pfRunUiLoop(stPlat.pvUser);
  }
  yw_cap_core_stop(pstCore);
  yw_cap_core_destroy(pstCore);
  yw_cap_plat_destroy(stPlat.pvUser);
  return 0;
}
