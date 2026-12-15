/**
 ******************************************************************************
 * @file    yw_shell_uds_posix.h
 * @brief   macOS / Linux 外壳共用非阻塞 POSIX UDS 传输适配器与单调毫秒时钟（0 dm_static/libuv）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_SHELL_UDS_POSIX_H
#define YW_SHELL_UDS_POSIX_H

#include "yw_shell_ipc.h"
#include <dm/type.h>

#ifdef __cplusplus
extern "C"
{
#endif

typedef void (*yw_shell_uds_fd_cb)(dm_io void *pvUser, dm_in int iFd);
typedef void (*yw_shell_uds_connect_fail_cb)(dm_io void *pvUser);
typedef uint64 (*yw_shell_uds_clock_cb)(dm_io void *pvUser);

typedef struct yw_shell_uds_posix
{
  int iFd;
  uint8 u8CheckOwnerMode0600;
  yw_shell_uds_fd_cb pfOnFdChanged;
  yw_shell_uds_connect_fail_cb pfOnConnectFail;
  yw_shell_uds_clock_cb pfClockMs;
  void *pvUser;
} yw_shell_uds_posix_st;

/* 跨 POSIX 平台单调毫秒时钟（CLOCK_MONOTONIC） */
uint64 yw_shell_uds_mono_ms(void);

/* 初始化 UDS 传输上下文（iFd = -1） */
void yw_shell_uds_posix_init(dm_out yw_shell_uds_posix_st *pstUds, dm_io void *pvUser);

/* 填充 yw_shell_io_ops_st 回调表供 yw_shell_ipc_create 使用 */
void yw_shell_uds_posix_fill_ops(dm_io yw_shell_uds_posix_st *pstUds,
                                 dm_out yw_shell_io_ops_st *pstOps);

#ifdef __cplusplus
}
#endif

#endif /* YW_SHELL_UDS_POSIX_H */
