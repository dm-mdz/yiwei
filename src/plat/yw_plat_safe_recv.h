/**
 ******************************************************************************
 * @file    yw_plat_safe_recv.h
 * @brief   跨平台文件接收安全防穿越原语（钉根目录句柄、禁符号链接、原子落盘与同名递进）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_PLAT_SAFE_RECV_H
#define YW_PLAT_SAFE_RECV_H
#include <stddef.h>
#include <dm/type.h>
#ifdef __cplusplus
extern "C"
{
#endif
#ifndef YW_MEM_TAG_SHARE
#define YW_MEM_TAG_SHARE 446
#endif
typedef struct yw_safe_recv_file yw_safe_recv_file_t;
int yw_plat_safe_recv_validate_rel(dm_in const char *pcRel);
int yw_plat_safe_recv_open(dm_in const char *pcRecvDir, dm_in const char *pcRelPath,
                           dm_in uint32 u32TagId, dm_out yw_safe_recv_file_t **ppstOut);
int yw_plat_safe_recv_write(dm_io yw_safe_recv_file_t *pstFile, dm_in const uint8 *pu8Data,
                            dm_in size_t uLen);
int yw_plat_safe_recv_commit(dm_io yw_safe_recv_file_t *pstFile, dm_out char *pcFinalName,
                             dm_in size_t uCap);
void yw_plat_safe_recv_abort(dm_io yw_safe_recv_file_t *pstFile);
int yw_plat_safe_recv_disk_avail(dm_in const char *pcDir, dm_out uint64 *pu64Avail);
#ifdef __cplusplus
}
#endif
#endif /* YW_PLAT_SAFE_RECV_H */
