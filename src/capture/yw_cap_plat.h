/**
 ******************************************************************************
 * @file    yw_cap_plat.h
 * @brief   截图工作进程平台 UI 适配器抽象接口（macOS ObjC / Win-Linux 桩共用）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_CAP_PLAT_H
#define YW_CAP_PLAT_H

#include "yw_cap_core.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* 创建平台 UI 适配器并填充 yw_cap_plat_ops_st（由 Thread 0 驱动 UI 主循环） */
int yw_cap_plat_create(dm_io yw_cap_core_t *pstCore, dm_in const char *pcSaveDir,
                       dm_out yw_cap_plat_ops_st *pstOpsOut);

/* 销毁平台 UI 适配器并归还所有图形与窗口资源 */
void yw_cap_plat_destroy(dm_io void *pvPlat);

#ifdef __cplusplus
}
#endif

#endif /* YW_CAP_PLAT_H */
