/**
 ******************************************************************************
 * @file    yw_linux_autostart.h
 * @brief   Linux ~/.config/autostart/yiwei-tray.desktop 原子读写与删除（纯 POSIX libc，0 GTK）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_LINUX_AUTOSTART_H
#define YW_LINUX_AUTOSTART_H

#include <dm/type.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_LNX_AUTOSTART_OK 0
#define YW_LNX_AUTOSTART_ERR_ARG (-1)
#define YW_LNX_AUTOSTART_ERR_IO (-2)

/* YW_TEST_HOOK: 解析 yiwei-tray.desktop 绝对路径（pcConfigDirOverride 为 NULL 时取 XDG_CONFIG_HOME 或 HOME/.config） */
int yw_linux_autostart_desktop_path(dm_in const char *pcConfigDirOverride, dm_out char *pcOut,
                                    dm_in size_t uCap);

/* 探查自启 desktop 文件是否存在且为普通文件（1=已启用，0=未启用） */
int yw_linux_autostart_is_enabled(dm_in const char *pcConfigDirOverride);

/* 原子写入（tmp + fchmod 0644 + fsync + rename）或删除自启项（启用时 pcTrayExecAbsPath 须为绝对路径） */
int yw_linux_autostart_set(dm_in const char *pcConfigDirOverride, dm_in uint8_t bEnable,
                           dm_in const char *pcTrayExecAbsPath);

#ifdef __cplusplus
}
#endif

#endif /* YW_LINUX_AUTOSTART_H */
