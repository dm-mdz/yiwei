/**
 ******************************************************************************
 * @file    yw_plat_path.h
 * @brief   跨平台目录、IPC 端点路径、可执行文件目录、防符号链接校验与磁盘空间抽象（零 OS 头泄露）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_PLAT_PATH_H
#define YW_PLAT_PATH_H

#include <stddef.h>
#include <dm/type.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* 文件唯一身份快照（供 TOCTOU 二次核对） */
typedef struct yw_plat_file_id
{
  uint64 u64Dev;  /* 设备/卷标识 */
  uint64 u64Ino;  /* inode 或 Windows 文件索引 */
  uint64 u64Size; /* 文件字节大小 */
} yw_plat_file_id_st;

/* 查询当前平台是否为 Windows（避免上层代码出现 OS 宏） */
bool_t yw_plat_is_windows(void);

/* 获取三端默认用户数据目录（UTF-8） */
int yw_plat_user_data_dir(dm_out char *pcOut, dm_in size_t uCap);

/* 获取三端默认本地 IPC 端点路径（POSIX UDS / Win Named Pipe） */
int yw_plat_ipc_endpoint(dm_in const char *pcDataDir, dm_out char *pcOut, dm_in size_t uCap);

/* 获取当前守护进程可执行文件所在目录（<AppBinDir>，供 D-18 只读相对解析） */
int yw_plat_app_bin_dir(dm_out char *pcOut, dm_in size_t uCap);

/* 校验目标为非符号链接的常规文件且父目录非全局可写，输出 (dev, ino, size) */
int yw_plat_check_file_safe(dm_in const char *pcPath, dm_out yw_plat_file_id_st *pstIdOut);

/* 校验目录存在、非符号链接且非全局可写（POSIX 禁 0002） */
int yw_plat_check_dir_safe(dm_in const char *pcDir);

/* 查询指定路径所在分区的可用字节数 */
int yw_plat_disk_free_bytes(dm_in const char *pcPath, dm_out uint64 *pu64FreeOut);

#ifdef __cplusplus
}
#endif

#endif /* YW_PLAT_PATH_H */
