/**
 ******************************************************************************
 * @file    yw_shell_p2.h
 * @brief   三端极薄外壳共用 P2 协议编解码与 RPC 封装（纯 C11，0 dm_static/libuv/librime）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_SHELL_P2_H
#define YW_SHELL_P2_H

#include "yw_ipc_proto.h"
#include "yw_shell_ipc.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_SHELL_P2_TIMEOUT_MS 1200u
#define YW_SHELL_P2_PATH_MAX 512u
#define YW_SHELL_P2_ERR_MAX 256u

typedef struct yw_shell_p2_state
{
  uint64 u64StateSeq;
  int64 i64SharePid, i64CapPid;
  uint16 u16CapWarmSec, u16CapPinCnt, u16SharePort;
  uint8 u8ShareState, u8CapState, u8Flags, u8ShareKmTrusted;
  char acCapHotkey[64], acShareRecvDir[YW_SHELL_P2_PATH_MAX], acCapSaveDir[YW_SHELL_P2_PATH_MAX];
  char acShareIp[64], acShareCode[24];
} yw_shell_p2_state_st;

typedef struct yw_shell_p2_state_ev
{
  uint8 u8Slot, u8State;
  int64 i64Pid;
  uint16 u16WarmSec;
  int32 i32ErrCode;
} yw_shell_p2_state_ev_st;

typedef struct yw_shell_share_ev
{
  uint8 u8Kind, u8Why, u8KmTrusted, u8ClipKind, u8ClipBack;
  uint16 u16Port;
  uint32 u32SelfVer, u32PeerVer, u32ClipNo, u32ClipLen;
  const uint8 *pu8ClipData; /* 借用回调入参指针，仅在回调内有效 */
  char acPeerId[40], acPeerName[72], acIp[64], acCode[24];
} yw_shell_share_ev_st;

typedef struct yw_shell_share_xfer_ev
{
  uint32 u32XferId, u32Count;
  uint8 u8IsSend, u8State;
  int32 i32ErrCode;
  uint64 u64DoneBytes, u64TotalBytes;
  char acPeerId[40], acTitle[260];
} yw_shell_share_xfer_ev_st;

typedef struct yw_shell_cap_ev
{
  uint8 u8Kind;
  uint16 u16PinCnt, u16WarmSec;
  int32 i32ErrCode;
  char acPath[YW_SHELL_P2_PATH_MAX];
} yw_shell_cap_ev_st;

/* ---- P2 RPC 封装（统一收发与解包，成功返 DM_PLUG_OK） ---- */
int yw_shell_p2_get_state(dm_io yw_shell_ipc_t *pstIpc, dm_in uint8 u8Role,
                          dm_out yw_shell_p2_state_st *pstState, dm_out char *pcSnapJson,
                          dm_in size_t uSnapCap, dm_out int32 *pi32StatusOut, dm_in uint32 u32Ms);
int yw_shell_p2_set_bool_op(dm_io yw_shell_ipc_t *pstIpc, dm_in uint16 u16OpId, dm_in uint8 u8Val,
                            dm_out uint8 *pu8StateOut, dm_out uint32 *pu32CfgVerOut,
                            dm_out int32 *pi32StatusOut, dm_in uint32 u32Ms);
int yw_shell_p2_set_opt(dm_io yw_shell_ipc_t *pstIpc, dm_in uint16 u16OpId, dm_in uint8 u8OptKey,
                        dm_in uint8 u8BoolVal, dm_in const char *pcStrVal,
                        dm_out uint32 *pu32CfgVerOut, dm_out int32 *pi32StatusOut, dm_in uint32 u32Ms);
int yw_shell_p2_share_get_snapshot(dm_io yw_shell_ipc_t *pstIpc, dm_out uint8 *pu8KmTrusted,
                                   dm_out char *pcCode, dm_in size_t uCodeCap,
                                   dm_out char *pcSnapJson, dm_in size_t uSnapCap,
                                   dm_out int32 *pi32StatusOut, dm_in uint32 u32Ms);
int yw_shell_p2_share_join(dm_io yw_shell_ipc_t *pstIpc, dm_in const char *pcIp, dm_in uint16 u16Port,
                           dm_in const char *pcCode, dm_out int32 *pi32StatusOut, dm_in uint32 u32Ms);
int yw_shell_p2_share_confirm(dm_io yw_shell_ipc_t *pstIpc, dm_in const char *pcPeerId,
                              dm_in uint8 u8Allow, dm_out int32 *pi32StatusOut, dm_in uint32 u32Ms);
int yw_shell_p2_share_renew_code(dm_io yw_shell_ipc_t *pstIpc, dm_out char *pcCode,
                                 dm_in size_t uCodeCap, dm_out int32 *pi32StatusOut, dm_in uint32 u32Ms);
int yw_shell_p2_share_forget(dm_io yw_shell_ipc_t *pstIpc, dm_in const char *pcPeerId,
                             dm_out int32 *pi32StatusOut, dm_in uint32 u32Ms);
int yw_shell_p2_share_place(dm_io yw_shell_ipc_t *pstIpc, dm_in const char *pcPeerId,
                            dm_in int32 i32Gx, dm_in int32 i32Gy, dm_out int32 *pi32StatusOut,
                            dm_in uint32 u32Ms);
int yw_shell_p2_share_send_files(dm_io yw_shell_ipc_t *pstIpc, dm_in const char *pcPeerId,
                                 dm_in const char *const *ppcPaths, dm_in uint32 u32PathCnt,
                                 dm_out uint32 *pu32XferIdOut, dm_out char *pcErrMsg,
                                 dm_in size_t uErrCap, dm_out int32 *pi32StatusOut, dm_in uint32 u32Ms);
int yw_shell_p2_share_cancel_xfer(dm_io yw_shell_ipc_t *pstIpc, dm_in uint32 u32XferId,
                                  dm_out int32 *pi32StatusOut, dm_in uint32 u32Ms);
int yw_shell_p2_share_clip_push(dm_io yw_shell_ipc_t *pstIpc, dm_in uint8 u8Kind, dm_in uint8 u8Back,
                                dm_in uint32 u32FileCnt, dm_in const uint8 *pu8Data,
                                dm_in uint32 u32DataLen, dm_in uint64 u64TotalBytes,
                                dm_out uint32 *pu32ClipNoOut, dm_out int32 *pi32StatusOut,
                                dm_in uint32 u32Ms);
int yw_shell_p2_cap_trigger(dm_io yw_shell_ipc_t *pstIpc, dm_in uint8 u8Mode,
                            dm_out int32 *pi32StatusOut, dm_in uint32 u32Ms);
int yw_shell_p2_cap_abort(dm_io yw_shell_ipc_t *pstIpc, dm_out uint16 *pu16PinCntOut,
                          dm_out int32 *pi32StatusOut, dm_in uint32 u32Ms);

/* ---- 4 个 P2 NOTIFY 主题统一解包（零堆分配） ---- */
int yw_shell_p2_decode_state_ev(dm_in const uint8 *pu8Data, dm_in size_t uLen,
                                dm_out yw_shell_p2_state_ev_st *pstOut);
int yw_shell_p2_decode_share_ev(dm_in const uint8 *pu8Data, dm_in size_t uLen,
                                dm_out yw_shell_share_ev_st *pstOut);
int yw_shell_p2_decode_share_xfer(dm_in const uint8 *pu8Data, dm_in size_t uLen,
                                  dm_out yw_shell_share_xfer_ev_st *pstOut);
int yw_shell_p2_decode_cap_ev(dm_in const uint8 *pu8Data, dm_in size_t uLen,
                              dm_out yw_shell_cap_ev_st *pstOut);

#ifdef __cplusplus
}
#endif

#endif /* YW_SHELL_P2_H */
