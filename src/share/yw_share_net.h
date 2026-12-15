/**
 ******************************************************************************
 * @file    yw_share_net.h
 * @brief   互联线协议、群组拓扑、Noise 加密 TCP 组网与 16 槽 UDP 发现统一引擎。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_SHARE_NET_H
#define YW_SHARE_NET_H
#include <stddef.h>
#include <dm/type.h>
#include "yw_share_crypto.h"
#ifdef __cplusplus
extern "C"
{
#endif
#define YW_SHARE_PROTO_VER 2u
#define YW_SHARE_PORT_DEFAULT 47800u
#define YW_SHARE_FRAME_MAX 262144u
#define YW_SHARE_CONN_MAX 16u
#define YW_SHARE_MEMBER_MAX 16u
#define YW_SHARE_DISCOVER_MAX 16u
#define YW_SHARE_NAME_MAX 64u
typedef enum yw_share_app_msg
{
  YW_SM_XFER_OFFER = 0x20u,
  YW_SM_XFER_ACCEPT = 0x21u,
  YW_SM_XFER_REJECT = 0x22u,
  YW_SM_XFER_META = 0x23u,
  YW_SM_XFER_CHUNK = 0x24u,
  YW_SM_XFER_END = 0x25u,
  YW_SM_XFER_ACK = 0x26u,
  YW_SM_XFER_CANCEL = 0x27u,
  YW_SM_CTRL_ENTER = 0x30u,
  YW_SM_CTRL_LEAVE = 0x31u,
  YW_SM_CTRL_INPUT = 0x32u,
  YW_SM_CTRL_TAKE_BACK = 0x33u,
  YW_SM_CTRL_HB = 0x34u,
  YW_SM_CLIP_DATA = 0x35u,
  YW_SM_CLIP_RESTORE = 0x36u,
  YW_SM_CLIP_XFER_OFFER = 0x40u,
  YW_SM_CLIP_XFER_ACCEPT = 0x41u,
  YW_SM_CLIP_XFER_REJECT = 0x42u,
  YW_SM_CLIP_XFER_META = 0x43u,
  YW_SM_CLIP_XFER_CHUNK = 0x44u,
  YW_SM_CLIP_XFER_END = 0x45u,
  YW_SM_CLIP_XFER_ACK = 0x46u,
  YW_SM_CLIP_XFER_CANCEL = 0x47u
} yw_share_app_msg_et;
typedef struct yw_share_ev
{
  uint8 u8Kind, u8Os, u8Why;
  uint16 u16Port;
  uint32 u32SelfVer, u32PeerVer;
  char acPeerId[33], acName[YW_SHARE_NAME_MAX + 1u], acIp[64], acCode[YW_SHARE_CODE_BUF];
} yw_share_ev_st;
typedef struct yw_share_member_info
{
  char acId[33], acName[YW_SHARE_NAME_MAX + 1u], acIp[64];
  uint16 u16Port;
  uint8 u8Os;
  bool_t bOnline;
  int32 i32Gx, i32Gy;
} yw_share_member_info_st;
typedef struct yw_share_net_cfg
{
  const char *pcDataDir, *pcName;
  uint16 u16TcpPort, u16UdpPort;
  uint32 u32ProtoVerOverride, u32LockMsOverride, u32AskMsOverride;
} yw_share_net_cfg_st;
typedef struct yw_share_net_ops
{
  void (*pfOnEvent)(dm_in const yw_share_ev_st *pEv, dm_io void *pU);
  void (*pfOnAppMsg)(dm_in const char *pId, dm_in uint8 uT, dm_in const uint8 *pB, dm_in uint32 uL,
                     dm_io void *pU);
  void (*pfOnPeerLink)(dm_in const char *pId, dm_in bool_t bOn, dm_io void *pU);
  void *pvUser;
} yw_share_net_ops_st;
typedef struct yw_share_net yw_share_net_t;
int yw_share_net_create(dm_in const yw_share_net_cfg_st *pC, dm_in const yw_share_net_ops_st *pO,
                        dm_out yw_share_net_t **ppOut);
void yw_share_net_destroy(dm_io yw_share_net_t *pN);
/* YW_TEST_HOOK */
uint16 yw_share_net_port(dm_in const yw_share_net_t *pN);
void yw_share_net_self_id(dm_in const yw_share_net_t *pN, dm_out char aId[33]);
void yw_share_net_code(dm_in const yw_share_net_t *pN, dm_out char aCd[10]);
void yw_share_net_local_ip(dm_out char aIp[64]);
int yw_share_net_join(dm_io yw_share_net_t *pN, dm_in const char *pIp, dm_in uint16 uPt,
                      dm_in const char *pCd);
int yw_share_net_confirm(dm_io yw_share_net_t *pN, dm_in const char *pId, dm_in bool_t bAllow);
int yw_share_net_renew_code(dm_io yw_share_net_t *pN, dm_out char aNew[10]);
int yw_share_net_forget(dm_io yw_share_net_t *pN, dm_in const char *pId);
int yw_share_net_place(dm_io yw_share_net_t *pN, dm_in const char *pId, dm_in int32 gx,
                       dm_in int32 gy);
/* YW_TEST_HOOK */
int yw_share_net_connect_member(dm_io yw_share_net_t *pN, dm_in const char *pId);
int yw_share_net_send_app(dm_io yw_share_net_t *pN, dm_in const char *pId, dm_in uint8 uT,
                          dm_in const uint8 *pB, dm_in uint32 uL);
size_t yw_share_net_peer_queued(dm_in const yw_share_net_t *pN, dm_in const char *pId);
uint32 yw_share_net_members(dm_in const yw_share_net_t *pN, dm_out yw_share_member_info_st *pO,
                            dm_in uint32 uMax);
int yw_share_net_snapshot_json(dm_in const yw_share_net_t *pN, dm_out char *pO, dm_in size_t uCap);
#ifdef __cplusplus
}
#endif
#endif /* YW_SHARE_NET_H */
