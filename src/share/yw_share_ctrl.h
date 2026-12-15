/**
 ******************************************************************************
 * @file    yw_share_ctrl.h
 * @brief   1024 槽无锁 SPSC 环、跨屏键鼠状态机与纯 IPC 剪贴板协调（0 _Atomic / 0 OS 头）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_SHARE_CTRL_H
#define YW_SHARE_CTRL_H
#include <stddef.h>
#include <dm/type.h>
#include "../plat/yw_plat_share_input.h"
#ifdef __cplusplus
extern "C"
{
#endif
#define YW_SHARE_RING_CAP 1024u
#define YW_SHARE_EDGE_CORNER_PX 24
#define YW_SHARE_EDGE_GUARD_MS 80u
#define YW_SHARE_ESC_WIN_MS 450u
#define YW_SHARE_TAKEBACK_PX 12LL
#define YW_SHARE_STALL_MS 3000u
#define YW_SHARE_KEY_ESC 0x1Bu
#define YW_SHARE_KEY_TRACK_MAX 32u
#define YW_SHARE_VK_SHIFT 0x10u
#define YW_SHARE_VK_CONTROL 0x11u
#define YW_SHARE_VK_MENU 0x12u
#define YW_SHARE_VK_LWIN 0x5Bu
#define YW_SHARE_VK_RWIN 0x5Cu
#define YW_SHARE_VK_LSHIFT 0xA0u
#define YW_SHARE_VK_RSHIFT 0xA1u
#define YW_SHARE_VK_LCONTROL 0xA2u
#define YW_SHARE_VK_RCONTROL 0xA3u
#define YW_SHARE_VK_LMENU 0xA4u
#define YW_SHARE_VK_RMENU 0xA5u
#define YW_SHARE_CLIP_TEXT_MAX 4194304ULL
#define YW_SHARE_CLIP_INLINE_MAX 524288u
#define YW_SHARE_CLIP_IMG_MAX 67108864ULL
#define YW_SHARE_CLIP_FILES_MAX 104857600ULL
#define YW_SHARE_CLIP_FILE_CNT_MAX 2000u
#define YW_SHARE_WIRE_ENTER_LEN 7u
#define YW_SHARE_WIRE_INPUT_LEN 20u
#define YW_SHARE_WIRE_CLIP_HDR 22u
#define YW_SHARE_WIRE_CLIP_DATA_MAX 262105u
typedef enum yw_share_edge
{
  YW_EDGE_NONE = 0,
  YW_EDGE_LEFT = 1,
  YW_EDGE_RIGHT = 2,
  YW_EDGE_TOP = 3,
  YW_EDGE_BOTTOM = 4
} yw_share_edge_et;
typedef enum yw_share_ctrl_mode
{
  YW_CTRL_LOCAL = 0,
  YW_CTRL_CONTROLLING = 1,
  YW_CTRL_CONTROLLED = 2
} yw_share_ctrl_mode_et;
typedef struct yw_share_ring yw_share_ring_t;
typedef void (*yw_share_wake_cb)(dm_io void *pU);
int yw_share_ring_create(dm_in yw_share_wake_cb pfW, dm_io void *pU, dm_out yw_share_ring_t **ppO);
void yw_share_ring_destroy(dm_io yw_share_ring_t *pR);
bool_t yw_share_ring_push(dm_io yw_share_ring_t *pR, dm_in const yw_share_in_ev_st *pEv);
bool_t yw_share_ring_pop(dm_io yw_share_ring_t *pR, dm_out yw_share_in_ev_st *pOut);
/* YW_TEST_HOOK */
uint32 yw_share_ring_size(dm_in const yw_share_ring_t *pR);
typedef struct yw_share_clip
{
  uint8 u8Kind, u8Back;
  uint32 u32No, u32FileCnt, u32DataLen;
  uint64 u64TotalBytes;
  const uint8 *pu8Data;
} yw_share_clip_st;
typedef struct yw_share_ctrl_act
{
  bool_t bSwallow, bEnterRemote, bLeaveRemote, bSendTakeBack, bSendInput, bStalled;
  yw_share_edge_et eEdge;
  uint16 u16Permille;
  uint16 u16ReleaseBtns;
  uint32 u32RemoteMods;
  uint32 u32ReleaseCnt;
  uint32 au32ReleaseKeys[YW_SHARE_KEY_TRACK_MAX];
  char acPeerId[33];
} yw_share_ctrl_act_st;
typedef struct yw_share_ctrl_ops
{
  void (*pfOnClipApply)(dm_in const yw_share_clip_st *pCl, dm_io void *pU);
  void (*pfOnClipRestore)(dm_io void *pU);
  void *pvUser;
} yw_share_ctrl_ops_st;
typedef struct yw_share_ctrl yw_share_ctrl_t;
int yw_share_ctrl_create(dm_in const char *pDir, dm_in const yw_share_ctrl_ops_st *pO,
                         dm_out yw_share_ctrl_t **ppO);
void yw_share_ctrl_destroy(dm_io yw_share_ctrl_t *pC);
void yw_share_ctrl_set_opts(dm_io yw_share_ctrl_t *pC, dm_in bool_t bKm, dm_in bool_t bTb,
                            dm_in bool_t bEg);
void yw_share_ctrl_set_perms(dm_io yw_share_ctrl_t *pC, dm_in bool_t bTr, dm_in bool_t bSec);
void yw_share_ctrl_set_displays(dm_io yw_share_ctrl_t *pC, dm_in const yw_share_rect_st *pR,
                                dm_in uint32 uCnt);
void yw_share_ctrl_set_neighbor(dm_io yw_share_ctrl_t *pC, dm_in yw_share_edge_et eE,
                                dm_in const char *pId);
yw_share_ctrl_mode_et yw_share_ctrl_mode(dm_in const yw_share_ctrl_t *pC);
void yw_share_ctrl_active_peer(dm_in const yw_share_ctrl_t *pC, dm_out char aId[33]);
void yw_share_ctrl_anchor_pos(dm_in const yw_share_ctrl_t *pC, dm_out int32 *piX,
                              dm_out int32 *piY);
void yw_share_ctrl_entry_pos(dm_in const yw_share_ctrl_t *pC, dm_in yw_share_edge_et eFromEdge,
                             dm_in uint16 u16Permille, dm_out int32 *piX, dm_out int32 *piY);
bool_t yw_share_ctrl_step_remote_pos(dm_io yw_share_ctrl_t *pC, dm_in int32 iDx, dm_in int32 iDy,
                                     dm_out int32 *piX, dm_out int32 *piY);
void yw_share_ctrl_remote_pos(dm_in const yw_share_ctrl_t *pC, dm_out int32 *piX,
                              dm_out int32 *piY);
void yw_share_ctrl_force_local(dm_io yw_share_ctrl_t *pC, dm_out yw_share_ctrl_act_st *pA);
bool_t yw_share_ctrl_on_local(dm_io yw_share_ctrl_t *pC, dm_in const yw_share_in_ev_st *pEv,
                              dm_out yw_share_ctrl_act_st *pA);
void yw_share_ctrl_on_remote_enter(dm_io yw_share_ctrl_t *pC, dm_in const char *pId, dm_in int32 x,
                                   dm_in int32 y);
void yw_share_ctrl_on_remote_leave(dm_io yw_share_ctrl_t *pC);
void yw_share_ctrl_on_remote_hb(dm_io yw_share_ctrl_t *pC, dm_in uint64 uNow);
void yw_share_ctrl_tick(dm_io yw_share_ctrl_t *pC, dm_in uint64 uNow,
                        dm_out yw_share_ctrl_act_st *pA);
/* YW_TEST_HOOK */
uint32 yw_share_ctrl_map_vk_os(dm_in uint8 u8SrcOs, dm_in uint8 u8DstOs, dm_in uint32 u32Vk);
uint32 yw_share_ctrl_map_mods_os(dm_in uint8 u8SrcOs, dm_in uint8 u8DstOs, dm_in uint32 u32Mods);
void yw_share_ctrl_map_ev_os(dm_in uint8 u8SrcOs, dm_in uint8 u8DstOs,
                             dm_io yw_share_in_ev_st *pstEv);
uint32 yw_share_ctrl_sync_enter_mods(dm_io yw_share_ctrl_t *pC, dm_in uint32 u32Mods,
                                     dm_out yw_share_in_ev_st aOutEv[4]);
uint32 yw_share_ctrl_track_remote_key(dm_io yw_share_ctrl_t *pC, dm_in uint32 u32Key,
                                      dm_in uint8 u8Up, dm_in uint32 u32Mods);
uint32 yw_share_ctrl_drain_injected_keys(dm_io yw_share_ctrl_t *pC,
                                         dm_out uint32 aKeys[YW_SHARE_KEY_TRACK_MAX]);
uint16 yw_share_ctrl_track_remote_btn(dm_io yw_share_ctrl_t *pC, dm_in uint16 u16Btn,
                                      dm_in uint8 u8Up);
uint16 yw_share_ctrl_drain_injected_btns(dm_io yw_share_ctrl_t *pC);
/* YW_TEST_HOOK */
int yw_share_ctrl_clip_validate(dm_in const yw_share_clip_st *pCl);
int yw_share_ctrl_clip_push_local(dm_io yw_share_ctrl_t *pC, dm_in const yw_share_clip_st *pCl,
                                  dm_out uint32 *pNo);
bool_t yw_share_ctrl_clip_on_remote(dm_io yw_share_ctrl_t *pC, dm_in const yw_share_clip_st *pCl);
uint32 yw_share_wire_enc_enter(dm_out uint8 aOut[7], dm_in uint8 u8Edge, dm_in uint16 u16Permille,
                               dm_in uint32 u32Mods);
bool_t yw_share_wire_dec_enter(dm_in const uint8 *pB, dm_in uint32 uL, dm_out uint8 *pEdge,
                               dm_out uint16 *pPermille, dm_out uint32 *pMods);
uint32 yw_share_wire_enc_input(dm_out uint8 aOut[20], dm_in const yw_share_in_ev_st *pEv);
bool_t yw_share_wire_dec_input(dm_in const uint8 *pB, dm_in uint32 uL,
                               dm_out yw_share_in_ev_st *pEv);
int yw_share_wire_enc_clip(dm_in const yw_share_clip_st *pCl, dm_out uint8 *pOut, dm_in uint32 uCap,
                           dm_out uint32 *pLen);
bool_t yw_share_wire_dec_clip(dm_in const uint8 *pB, dm_in uint32 uL, dm_out yw_share_clip_st *pCl);
#ifdef __cplusplus
}
#endif
#endif /* YW_SHARE_CTRL_H */
