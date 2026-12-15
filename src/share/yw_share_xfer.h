/**
 ******************************************************************************
 * @file    yw_share_xfer.h
 * @brief   互联多文件/递归目录流式传输引擎（128KB 分块、4MB 背压、BLAKE2b 校验与安全落盘）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_SHARE_XFER_H
#define YW_SHARE_XFER_H
#include <stddef.h>
#include <dm/type.h>
#include "yw_share_net.h"
#ifdef __cplusplus
extern "C"
{
#endif
#define YW_SHARE_SEND_PATH_MAX 200u
#define YW_SHARE_CLIP_XFER_MAX_BYTES 52428800ULL
#define YW_SHARE_CLIP_XFER_MAX_FILES 512u
#define YW_SHARE_CLIP_XFER_MAX_PATHS 64u
#define YW_SHARE_XFER_CHUNK 131072u
#define YW_SHARE_XFER_WIN 4194304ULL
#define YW_SHARE_XFER_PROG_MS 200u
typedef struct yw_share_xfer_ev
{
  uint32 u32XferId, u32Count;
  bool_t bIsSend;
  uint8 u8State;
  int32 i32Err;
  uint64 u64Done, u64Total;
  char acPeerId[33], acTitle[256];
} yw_share_xfer_ev_st;
typedef void (*yw_share_xfer_cb)(dm_in const yw_share_xfer_ev_st *pEv, dm_io void *pU);
typedef void (*yw_share_xfer_recv_paths_cb)(dm_in const char *pcPeerId, dm_in const char *pcTitle,
                                            dm_in const char *pcLocalPathsUtf8,
                                            dm_in uint32 u32PathCnt, dm_in uint64 u64TotalBytes,
                                            dm_io void *pU);
typedef struct yw_share_xfer_cfg
{
  uint8 u8MsgBase;
  uint32 u32MaxItems;
  uint64 u64MaxBytes;
  bool_t bBatchSubdir;
  yw_share_xfer_recv_paths_cb pfOnRecvPaths;
} yw_share_xfer_cfg_st;
typedef struct yw_share_xfer yw_share_xfer_t;
int yw_share_xfer_create(dm_io yw_share_net_t *pN, dm_in const char *pDir,
                         dm_in yw_share_xfer_cb pCb, dm_io void *pU, dm_out yw_share_xfer_t **ppO);
int yw_share_xfer_create_ex(dm_io yw_share_net_t *pN, dm_in const char *pDir,
                            dm_in const yw_share_xfer_cfg_st *pCfg, dm_in yw_share_xfer_cb pCb,
                            dm_io void *pU, dm_out yw_share_xfer_t **ppO);
void yw_share_xfer_destroy(dm_io yw_share_xfer_t *pX);
int yw_share_xfer_set_recv_dir(dm_io yw_share_xfer_t *pX, dm_in const char *pDir);
int yw_share_xfer_send(dm_io yw_share_xfer_t *pX, dm_in const char *pId,
                       dm_in const char *const *ppP, dm_in uint32 uCnt, dm_out uint32 *pIdOut);
int yw_share_xfer_send_titled(dm_io yw_share_xfer_t *pX, dm_in const char *pId,
                              dm_in const char *const *ppP, dm_in uint32 uCnt,
                              dm_in const char *pcTitleOverride, dm_out uint32 *pIdOut);
int yw_share_xfer_cancel(dm_io yw_share_xfer_t *pX, dm_in uint32 uId);
int yw_share_xfer_cancel_send(dm_io yw_share_xfer_t *pX);
void yw_share_xfer_on_msg(dm_io yw_share_xfer_t *pX, dm_in const char *pId, dm_in uint8 uT,
                          dm_in const uint8 *pB, dm_in uint32 uL);
void yw_share_xfer_on_peer_off(dm_io yw_share_xfer_t *pX, dm_in const char *pId);
#ifdef __cplusplus
}
#endif
#endif /* YW_SHARE_XFER_H */
