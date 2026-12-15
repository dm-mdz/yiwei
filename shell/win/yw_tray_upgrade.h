/**
 ******************************************************************************
 * @file    yw_tray_upgrade.h
 * @brief   Windows 离线升级辅助、Authenticode 验签与 UAC 取消自动拉回 yiwei_d 契约。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_TRAY_UPGRADE_H
#define YW_TRAY_UPGRADE_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "yw_shell_ipc.h"

#ifdef __cplusplus
extern "C"
{
#endif

typedef enum yw_tray_upg_res
{
  YW_UPG_RES_OK = 0,         /* 安装器已成功完成 */
  YW_UPG_RES_CANCELLED = 1,  /* 用户取消 UAC，已自动重新拉起 yiwei_d.exe 恢复服务 */
  YW_UPG_RES_VERIFY_ERR = 2, /* 安装包路径非法或 WinVerifyTrust 签名校验失败 */
  YW_UPG_RES_FAILED = 3      /* 安装器启动/执行失败，已自动重新拉起 yiwei_d.exe */
} yw_tray_upg_res_et;

/* 拉起同目录下的 yiwei_d.exe（隐藏控制台窗口，启动成功返回 0，失败返回 -1） */
int yw_tray_launch_daemon(void);

/* 执行离线升级闭环：
 *   1) 校验安装包路径与 Authenticode 签名；
 *   2) 发 YW_OP_UPDATER_APPLY 驱动 yiwei_d 以退出码 75 优雅排空；
 *   3) ShellExecuteExW("runas", ..., "/SILENT /CLOSEAPPLICATIONS /RESTARTAPPLICATIONS")；
 *   4) 捕获 UAC ERROR_CANCELLED 或安装失败后立即重拉 yiwei_d.exe 恢复正常态。 */
yw_tray_upg_res_et yw_tray_apply_offline_update(dm_io yw_shell_ipc_t *pstIpc,
                                                dm_in const char *pcRemoteVer,
                                                dm_in HWND hwndOwner);

#ifdef __cplusplus
}
#endif

#endif /* YW_TRAY_UPGRADE_H */
