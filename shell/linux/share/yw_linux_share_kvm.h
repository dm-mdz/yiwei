/**
 ******************************************************************************
 * @file    yw_linux_share_kvm.h
 * @brief   Linux 跨机键鼠共享桥接（Mutter/Portal 被控注入、evdev 主控捕获、键码与 CapsLock 同步）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_LINUX_SHARE_KVM_H
#define YW_LINUX_SHARE_KVM_H

#include <dm/type.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_LINUX_KVM_MAC_NONE 0xFFFFu
#define YW_LINUX_KVM_BTN_NONE 0xFFFFu
#define YW_LINUX_KVM_EDGE_GUARD_MS 80u
#define YW_LINUX_KVM_EDGE_CORNER_PX 24
#define YW_LINUX_KVM_ESC_WIN_MS 450u
#define YW_LINUX_KVM_TAKEBACK_PX 12
#define YW_LINUX_KVM_KEY_TRACK_MAX 32u
#define YW_LINUX_KVM_MAX_DEVS 16u
#define YW_LINUX_KVM_PEER_ID_CAP 40u

/* 与 src/plat/yw_plat_share_input.h 线格式常量严格同源 */
#define YW_LINUX_KVM_MOD_CTRL 1u
#define YW_LINUX_KVM_MOD_SHIFT 2u
#define YW_LINUX_KVM_MOD_ALT 4u
#define YW_LINUX_KVM_MOD_META 8u
#define YW_LINUX_KVM_MOD_CAPS 0x100u

#define YW_LINUX_KVM_VK_CAPSLOCK 0x14u
#define YW_LINUX_KVM_VK_ESCAPE 0x1Bu

#define YW_LINUX_KVM_BTN_LEFT 0u
#define YW_LINUX_KVM_BTN_RIGHT 1u
#define YW_LINUX_KVM_BTN_MIDDLE 2u
#define YW_LINUX_KVM_BTN_X1 3u
#define YW_LINUX_KVM_BTN_X2 4u
#define YW_LINUX_KVM_BTN_MAX 5u

typedef enum yw_linux_kvm_edge
{
  YW_LINUX_KVM_EDGE_NONE = 0,
  YW_LINUX_KVM_EDGE_LEFT = 1,
  YW_LINUX_KVM_EDGE_RIGHT = 2,
  YW_LINUX_KVM_EDGE_TOP = 3,
  YW_LINUX_KVM_EDGE_BOTTOM = 4
} yw_linux_kvm_edge_et;

typedef enum yw_linux_kvm_mode
{
  YW_LINUX_KVM_MODE_LOCAL = 0,
  YW_LINUX_KVM_MODE_CONTROLLING = 1,
  YW_LINUX_KVM_MODE_CONTROLLED = 2
} yw_linux_kvm_mode_et;

typedef enum yw_linux_kvm_backend
{
  YW_LINUX_KVM_BACKEND_NONE = 0,
  YW_LINUX_KVM_BACKEND_MUTTER = 1,
  YW_LINUX_KVM_BACKEND_PORTAL = 2
} yw_linux_kvm_backend_et;

typedef enum yw_linux_kvm_ev_kind
{
  YW_LINUX_KVM_EV_MOVE_REL = 1,
  YW_LINUX_KVM_EV_MOVE_ABS = 2,
  YW_LINUX_KVM_EV_BTN = 3,
  YW_LINUX_KVM_EV_WHEEL = 4,
  YW_LINUX_KVM_EV_KEY = 5
} yw_linux_kvm_ev_kind_et;

typedef struct yw_linux_kvm_rect
{
  int32 i32MinX;
  int32 i32MinY;
  int32 i32MaxX;
  int32 i32MaxY;
} yw_linux_kvm_rect_st;

typedef struct yw_linux_kvm_topo_node
{
  char acPeerId[YW_LINUX_KVM_PEER_ID_CAP];
  int32 i32Gx;
  int32 i32Gy;
  bool_t bIsSelf;
  bool_t bOnline;
  uint8 au8Pad[2];
} yw_linux_kvm_topo_node_st;

typedef struct yw_linux_kvm_ev
{
  uint8 u8Kind; /* yw_linux_kvm_ev_kind_et */
  uint8 u8Up;   /* 0=down/press, 1=up/release */
  uint16 u16Btn;
  int32 i32X;
  int32 i32Y;
  int32 i32Dx;
  int32 i32Dy;
  uint32 u32Vk;
  uint16 u16Evdev;
  uint16 u16Pad;
  uint32 u32Mods;
  uint64 u64MonoMs;
} yw_linux_kvm_ev_st;

typedef struct yw_linux_kvm_caps
{
  bool_t bLocalCapsOn;
  bool_t bRemoteCapsOn;
  bool_t bCapsKeyDown;
  uint8 u8Pad;
} yw_linux_kvm_caps_st;

typedef struct yw_linux_kvm_act
{
  bool_t bEnterRemote;
  bool_t bLeaveRemote;
  bool_t bTakeBack;
  bool_t bForwardInput;
  yw_linux_kvm_edge_et eEdge;
  uint16 u16Permille;
  uint16 u16ReleaseBtns;
  uint32 u32Mods;
  uint32 u32ReleaseCnt;
  uint32 au32ReleaseVks[YW_LINUX_KVM_KEY_TRACK_MAX];
  char acPeerId[YW_LINUX_KVM_PEER_ID_CAP];
  yw_linux_kvm_ev_st stFwdEv;
} yw_linux_kvm_act_st;

typedef struct yw_linux_kvm_fsm
{
  yw_linux_kvm_mode_et eMode;
  yw_linux_kvm_rect_st stDisp;
  char aacNeighbors[5][YW_LINUX_KVM_PEER_ID_CAP];
  char acActivePeer[YW_LINUX_KVM_PEER_ID_CAP];
  bool_t bKmEnabled;
  bool_t bTakeBack;
  bool_t bEdgeGuard;
  uint8 u8Pad;
  int32 i32CurX;
  int32 i32CurY;
  int32 i32InjX;
  int32 i32InjY;
  yw_linux_kvm_edge_et ePushEdge;
  uint64 u64EdgeStartMs;
  uint64 au64EscMs[3];
  uint32 u32EscCnt;
  uint32 u32Mods;
  uint32 au32RemoteDown[YW_LINUX_KVM_KEY_TRACK_MAX];
  uint32 u32RemoteDownCnt;
  uint16 u16RemoteBtnMask;
  uint16 u16InjBtnMask;
  uint32 au32InjDown[YW_LINUX_KVM_KEY_TRACK_MAX];
  uint32 u32InjDownCnt;
  yw_linux_kvm_caps_st stCaps;
} yw_linux_kvm_fsm_st;

typedef struct yw_linux_kvm_status
{
  yw_linux_kvm_backend_et eInjectBackend;
  bool_t bInjectReady;
  bool_t bCaptureReady;
  bool_t bCapturePermDenied;
  uint8 u8Pad;
  uint32 u32OpenKbdDevs;
  uint32 u32OpenMouseDevs;
  char acGuidanceUtf8[256];
} yw_linux_kvm_status_st;

typedef struct yw_linux_kvm_ops
{
  void (*pfOnEnterRemote)(dm_io void *pvUser, dm_in const char *pcPeerId,
                          dm_in yw_linux_kvm_edge_et eEdge, dm_in uint16 u16Permille,
                          dm_in uint32 u32Mods);
  void (*pfOnLeaveRemote)(dm_io void *pvUser, dm_in const char *pcPeerId,
                          dm_in const yw_linux_kvm_act_st *pstAct);
  void (*pfOnForwardInput)(dm_io void *pvUser, dm_in const char *pcPeerId,
                           dm_in const yw_linux_kvm_ev_st *pstEv);
  void (*pfOnTakeBack)(dm_io void *pvUser, dm_in const char *pcPeerId);
  void *pvUser;
} yw_linux_kvm_ops_st;

typedef struct yw_linux_kvm yw_linux_kvm_t;

/* ==================== 纯 C11 双向键码映射表与 CapsLock 同步（L1 直测） ==================== */

/* YW_TEST_HOOK */
uint32 yw_linux_kvm_evdev_to_vk(dm_in uint16 u16Evdev);
/* YW_TEST_HOOK */
uint16 yw_linux_kvm_vk_to_evdev(dm_in uint32 u32Vk);
/* YW_TEST_HOOK */
uint16 yw_linux_kvm_evdev_to_hid(dm_in uint16 u16Evdev);
/* YW_TEST_HOOK */
uint16 yw_linux_kvm_hid_to_evdev(dm_in uint16 u16Hid);
/* YW_TEST_HOOK */
uint16 yw_linux_kvm_evdev_to_mac(dm_in uint16 u16Evdev);
/* YW_TEST_HOOK */
uint16 yw_linux_kvm_mac_to_evdev(dm_in uint16 u16MacVk);
/* YW_TEST_HOOK */
uint32 yw_linux_kvm_vk_to_keysym(dm_in uint32 u32Vk, dm_in uint32 u32Mods);
/* YW_TEST_HOOK */
uint32 yw_linux_kvm_btn_to_evdev(dm_in uint16 u16ShareBtn);
/* YW_TEST_HOOK */
uint16 yw_linux_kvm_evdev_to_btn(dm_in uint16 u16EvdevBtn);

/* YW_TEST_HOOK */
void yw_linux_kvm_caps_init(dm_out yw_linux_kvm_caps_st *pstCaps, dm_in bool_t bInitialLocalOn);
/* YW_TEST_HOOK */
void yw_linux_kvm_caps_sync_enter(dm_io yw_linux_kvm_caps_st *pstCaps, dm_in uint32 u32RemoteMods,
                                  dm_out bool_t *pbNeedToggleOut);
/* YW_TEST_HOOK */
void yw_linux_kvm_caps_on_key(dm_io yw_linux_kvm_caps_st *pstCaps, dm_in uint16 u16Evdev,
                              dm_in bool_t bUp, dm_in bool_t bControlling);

/* ==================== 纯 C11 越边/80ms防误触/3xEsc/请回状态机（L1 直测） ==================== */

/* YW_TEST_HOOK */
void yw_linux_kvm_fsm_init(dm_out yw_linux_kvm_fsm_st *pstFsm,
                           dm_in const yw_linux_kvm_rect_st *pstDisp);
/* YW_TEST_HOOK */
void yw_linux_kvm_fsm_set_opts(dm_io yw_linux_kvm_fsm_st *pstFsm, dm_in bool_t bKm,
                               dm_in bool_t bTakeBack, dm_in bool_t bEdgeGuard);
/* YW_TEST_HOOK */
void yw_linux_kvm_fsm_set_neighbor(dm_io yw_linux_kvm_fsm_st *pstFsm,
                                   dm_in yw_linux_kvm_edge_et eEdge, dm_in const char *pcPeerId);
void yw_linux_kvm_resolve_neighbors(dm_in const yw_linux_kvm_topo_node_st *pstNodes,
                                    dm_in size_t uNodeCnt,
                                    dm_out char aacEdgesOut[5][YW_LINUX_KVM_PEER_ID_CAP]);
/* YW_TEST_HOOK */
void yw_linux_kvm_fsm_sync_topo(dm_io yw_linux_kvm_fsm_st *pstFsm,
                                dm_in const yw_linux_kvm_topo_node_st *pstNodes,
                                dm_in size_t uNodeCnt);
/* YW_TEST_HOOK */
void yw_linux_kvm_fsm_set_cursor(dm_io yw_linux_kvm_fsm_st *pstFsm, dm_in int32 i32X,
                                 dm_in int32 i32Y);
/* YW_TEST_HOOK */
void yw_linux_kvm_fsm_on_local(dm_io yw_linux_kvm_fsm_st *pstFsm,
                               dm_in const yw_linux_kvm_ev_st *pstEv,
                               dm_out yw_linux_kvm_act_st *pstAct);
/* YW_TEST_HOOK */
void yw_linux_kvm_fsm_on_remote_enter(dm_io yw_linux_kvm_fsm_st *pstFsm,
                                      dm_in const char *pcPeerId, dm_in int32 i32X,
                                      dm_in int32 i32Y);
/* YW_TEST_HOOK */
void yw_linux_kvm_fsm_on_remote_leave(dm_io yw_linux_kvm_fsm_st *pstFsm,
                                      dm_out yw_linux_kvm_act_st *pstAct);
/* YW_TEST_HOOK */
void yw_linux_kvm_fsm_track_inj_key(dm_io yw_linux_kvm_fsm_st *pstFsm, dm_in uint32 u32Vk,
                                    dm_in bool_t bUp);
/* YW_TEST_HOOK */
void yw_linux_kvm_fsm_track_inj_btn(dm_io yw_linux_kvm_fsm_st *pstFsm, dm_in uint16 u16Btn,
                                    dm_in bool_t bUp);

/* ==================== 完整 Linux KVM 桥接对象（Mutter/Portal + evdev） ==================== */

/* YW_TEST_HOOK */
void yw_linux_kvm_probe_input_dir(dm_in const char *pcInputDir,
                                  dm_out yw_linux_kvm_status_st *pstStatus);
yw_linux_kvm_t *yw_linux_kvm_create(dm_in const yw_linux_kvm_ops_st *pstOps,
                                    dm_in const char *pcInputDir, dm_in bool_t bAttachLoop);
void yw_linux_kvm_destroy(dm_io yw_linux_kvm_t *pstKvm);
void yw_linux_kvm_set_opts(dm_io yw_linux_kvm_t *pstKvm, dm_in bool_t bKm, dm_in bool_t bTakeBack,
                           dm_in bool_t bEdgeGuard);
void yw_linux_kvm_set_display(dm_io yw_linux_kvm_t *pstKvm,
                              dm_in const yw_linux_kvm_rect_st *pstDisp);
void yw_linux_kvm_set_neighbor(dm_io yw_linux_kvm_t *pstKvm, dm_in yw_linux_kvm_edge_et eEdge,
                               dm_in const char *pcPeerId);
int yw_linux_kvm_open_inject_session(dm_io yw_linux_kvm_t *pstKvm);
void yw_linux_kvm_close_inject_session(dm_io yw_linux_kvm_t *pstKvm);
int yw_linux_kvm_inject_event(dm_io yw_linux_kvm_t *pstKvm, dm_in const yw_linux_kvm_ev_st *pstEv);
/* YW_TEST_HOOK */
void yw_linux_kvm_on_remote_enter(dm_io yw_linux_kvm_t *pstKvm, dm_in const char *pcPeerId,
                                  dm_in int32 i32X, dm_in int32 i32Y, dm_in uint32 u32RemoteMods);
void yw_linux_kvm_on_remote_leave(dm_io yw_linux_kvm_t *pstKvm);
void yw_linux_kvm_get_status(dm_in const yw_linux_kvm_t *pstKvm,
                             dm_out yw_linux_kvm_status_st *pstOut);

#ifdef __cplusplus
}
#endif

#endif /* YW_LINUX_SHARE_KVM_H */
