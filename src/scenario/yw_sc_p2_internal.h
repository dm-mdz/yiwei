/**
 ******************************************************************************
 * @file    yw_sc_p2_internal.h
 * @brief   P2 场景模块与异步代理槽位表共享的内部状态与函数声明。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_SC_P2_INTERNAL_H
#define YW_SC_P2_INTERNAL_H

#include "yw_sc_p2.h"
#include "yw_sc_util.h"
#include "../common/yw_str_util.h"
#include "../proto/yw_ipc_proto.h"
#include <dm.h>
#include <dm/link.h>
#include <dm/tlv.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW__P2_PATH_MAX 512u
#define YW__P2_NS_PER_MS 1000000ULL
#define YW__P2_GEN_MASK 0x00FFFFFFu

typedef enum yw_p2_proxy_kind
{
  YW_P2_PROXY_RAW = 1,
  YW_P2_PROXY_GET_STATE = 2,
  YW_P2_PROXY_FIRE_FORGET = 3
} yw_p2_proxy_kind_et;

typedef struct yw_p2_proxy_slot
{
  bool_t bUsed;
  bool_t bWaitingEnsure;
  bool_t bDeferredDispatch;
  uint32 u32Gen;
  yw_p2_proxy_kind_et eKind;
  yw_p2_slot_et eSlot;
  dm_conn_id_t u64PanelConnID;
  uint32 u32PanelReqID;
  dm_conn_id_t u64WorkerConnID;
  uint32 u32WorkerReqID;
  uint16 u16OpID;
  uint64 u64DeadlineNs;
  uint8 *pu8SavedBody;
  uint32 u32SavedLen;
} yw_p2_proxy_slot_st;

struct yw_sc_p2
{
  char acCfgPath[YW__P2_PATH_MAX];
  char acRunDir[YW__P2_PATH_MAX];
  yw_cfg_st *pstCfg;
  yw_p2_sup_t *pstSup;
  dm_conn_id_t au64WorkerConn[YW_P2_SLOT_MAX];
  yw_p2_proxy_slot_st astProxies[YW_SC_P2_PROXY_MAX];
  dm_timer_st *pstTimer;
  uint32 u32NextGen;
  uint64 u64StateSeq;
  uint16 u16CapWarmSec;
  uint16 u16CapPinCnt;
  uint8 u8ShareKmTrusted;
  bool_t bInHello;
  bool_t bToolsOnlyCfg;
  bool_t bApplyAutostart;
  char acLastShareCode[24];
};

extern yw_sc_p2_t *g_pstYwScP2Active;

/* 由 yw_sc_p2.c 实现，供代理回调组装快照应答与更新镜像 */
void yw__sc_p2_reply_state(dm_in const yw_sc_p2_t *pstSc, dm_in dm_conn_id_t u64ConnID,
                           dm_in uint32 u32ReqID, dm_in const uint8 *pu8Snap,
                           dm_in uint32 u32SnapLen);
void yw__sc_p2_update_mirror(dm_io yw_sc_p2_t *pstSc, dm_in uint16 u16TopicID,
                             dm_in const uint8 *pu8Data, dm_in uint32 u32Len);

/* 由 yw_sc_p2_proxy.c 实现的 64 槽异步代理表与延迟转发队列 */
int yw__sc_p2_proxy_init(dm_io yw_sc_p2_t *pstSc);
void yw__sc_p2_proxy_cleanup(dm_io yw_sc_p2_t *pstSc);
void yw__sc_p2_flush_deferred(dm_io yw_sc_p2_t *pstSc, dm_in yw_p2_slot_et eSlot,
                              dm_in dm_conn_id_t u64WorkerConn);
int yw__sc_p2_forward_req(dm_io yw_sc_p2_t *pstSc, dm_in const dm_link_msg_st *pstMsg,
                          dm_in yw_p2_slot_et eSlot, dm_in yw_p2_proxy_kind_et eKind);
int yw__sc_p2_proxy_ensure_forward(dm_io yw_sc_p2_t *pstSc, dm_in const dm_link_msg_st *pstMsg,
                                   dm_in yw_p2_slot_et eSlot);

#ifdef __cplusplus
}
#endif

#endif /* YW_SC_P2_INTERNAL_H */
