/**
 ******************************************************************************
 * @file    yw_cap_plat_stub.c
 * @brief   Win / Linux 截图工作进程极简 UI 适配桩（满足三端零告警交叉编译与热池闭环）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#define DM_LOG_MOD "yiwei.cap.stub"
#include "yw_cap_plat.h"
#include <dm.h>
#include <dm/mem.h>
#include <string.h>

typedef struct yw__cap_stub
{
  yw_cap_core_t *pstCore;
  dm_mutex_t stLock;
  dm_cond_t stCond;
  bool_t bQuit;
} yw__cap_stub_st;

static int yw__cap_stub_post_cmd(dm_in const yw_cap_cmd_st *pstCmd, dm_io void *pvUser)
{
  yw__cap_stub_st *pstStub = (yw__cap_stub_st *)pvUser;
  if ((NULL == pstCmd) || (NULL == pstStub))
  {
    return DM_INVALID;
  }
  if (YW_CAP_CMD_TRIGGER == pstCmd->eKind)
  {
    yw_cap_ui_ev_st stEv;
    memset(&stEv, 0, sizeof(stEv));
    stEv.u8Kind = (uint8)YW_CAP_EV_PERM_MISSING;
    stEv.u8SessionEnd = 1u;
    stEv.i32Err = (int32)YW_ERR_CAPTURE_NO_PERM;
    (void)yw_cap_core_push_ui_ev(pstStub->pstCore, &stEv);
  }
  else if (YW_CAP_CMD_SHUTDOWN == pstCmd->eKind)
  {
    dm_mutex_lock(&pstStub->stLock);
    pstStub->bQuit = DM_TRUE;
    dm_cond_signal(&pstStub->stCond);
    dm_mutex_unlock(&pstStub->stLock);
  }
  return DM_SUCCESS;
}

static int yw__cap_stub_run_ui(dm_io void *pvUser)
{
  yw__cap_stub_st *pstStub = (yw__cap_stub_st *)pvUser;
  if (NULL == pstStub)
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstStub->stLock);
  while (DM_FALSE == pstStub->bQuit)
  {
    dm_cond_wait(&pstStub->stCond, &pstStub->stLock);
  }
  dm_mutex_unlock(&pstStub->stLock);
  return DM_SUCCESS;
}

int yw_cap_plat_create(dm_io yw_cap_core_t *pstCore, dm_in const char *pcSaveDir,
                       dm_out yw_cap_plat_ops_st *pstOpsOut)
{
  yw__cap_stub_st *pstStub = NULL;
  (void)pcSaveDir;
  if ((NULL == pstCore) || (NULL == pstOpsOut))
  {
    return DM_INVALID;
  }
  pstStub = (yw__cap_stub_st *)dm_calloc_tag(1u, sizeof(*pstStub), YW_MEM_TAG_CAP);
  if (NULL == pstStub)
  {
    return DM_ALLOC;
  }
  pstStub->pstCore = pstCore;
  if ((0 != dm_mutex_init(&pstStub->stLock)) || (0 != dm_cond_init(&pstStub->stCond)))
  {
    dm_free_tag(pstStub);
    return DM_IO;
  }
  pstOpsOut->pfPostCmd = yw__cap_stub_post_cmd;
  pstOpsOut->pfRunUiLoop = yw__cap_stub_run_ui;
  pstOpsOut->pvUser = pstStub;
  return DM_SUCCESS;
}

void yw_cap_plat_destroy(dm_io void *pvPlat)
{
  yw__cap_stub_st *pstStub = (yw__cap_stub_st *)pvPlat;
  if (NULL == pstStub)
  {
    return;
  }
  dm_cond_destroy(&pstStub->stCond);
  dm_mutex_destroy(&pstStub->stLock);
  dm_free_tag(pstStub);
}
