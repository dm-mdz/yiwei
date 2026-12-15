/**
 ******************************************************************************
 * @file    yw_tools_topo.h
 * @brief   一苇工具 74px/240px 实心 OS 剪影拓扑画布与拖拽吸附模型契约。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_TOOLS_TOPO_H
#define YW_TOOLS_TOPO_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <dm/type.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_TOOLS_PEER_MAX 16u
#define YW_TOOLS_FOUND_MAX 8u
#define YW_TOOLS_XFER_MAX 6u

typedef struct yw_tools_peer
{
  char acId[40];
  char acName[72];
  char acIp[64];
  uint16 u16Port;
  uint8 u8Os; /* 1=macOS, 2=Windows, 3=Linux */
  int bIsSelf;
  int bOnline;
  int32 i32Gx;
  int32 i32Gy;
} yw_tools_peer_st;

typedef struct yw_tools_found
{
  char acId[40];
  char acName[72];
  char acIp[64];
  uint16 u16Port;
  uint8 u8Os;
} yw_tools_found_st;

typedef struct yw_tools_xfer
{
  uint32 u32XferId;
  uint8 u8IsSend;
  uint8 u8State;
  uint64 u64DoneBytes;
  uint64 u64TotalBytes;
  char acPeerId[40];
  char acTitle[260];
  int32 i32ErrCode;
  uint8 u8CancelRequested;
} yw_tools_xfer_st;

typedef struct yw_tools_topo
{
  char acSelfId[40];
  char acSelfName[72];
  char acCode[24];
  uint16 u16Port;

  yw_tools_peer_st astPeers[YW_TOOLS_PEER_MAX];
  uint32 u32PeerCnt;

  int bExpanded;
  char acPinnedPeerId[40];
  char acDropHoverPeerId[40];

  /* 展开态拖拽摆位状态 */
  int bDragging;
  int iDragPeerIdx;
  POINT ptDragCur;
  int32 i32HoverGx;
  int32 i32HoverGy;
  int bHoverLonely;
} yw_tools_topo_st;

/* 初始化并保证至少存在本机 (0,0) 卡片 */
void yw_tools_topo_init(dm_out yw_tools_topo_st *pstTopo);

/* 解析 yiwei_share_d 返回的 snapshot JSON 刷新拓扑成员（不重复合成自机卡片） */
void yw_tools_topo_parse_snapshot(dm_io yw_tools_topo_st *pstTopo, dm_in const char *pcJson);

/* 统计当前在线他机数量 */
uint32 yw_tools_topo_online_peer_count(dm_in const yw_tools_topo_st *pstTopo);

/* YW_TEST_HOOK: 判断某设备是否与邻居断联（用于孤立红虚线告警） */
int yw_tools_topo_is_lonely_pos(dm_in const yw_tools_topo_st *pstTopo, dm_in int iSkipIdx,
                                dm_in int32 i32Gx, dm_in int32 i32Gy);

/* YW_TEST_HOOK: 判断当前拓扑中是否存在无邻居的在线设备（展开态持久红字告警） */
int yw_tools_topo_has_lonely_online(dm_in const yw_tools_topo_st *pstTopo);

/* 从待发现列表中剔除已入组设备，返回剔除条数 */
uint32 yw_tools_topo_prune_found(dm_in const yw_tools_topo_st *pstTopo,
                                 dm_io yw_tools_found_st *pstFound, dm_io uint32 *pu32FoundCnt);

/* 在给定画布矩形内绘制 74px/240px 实心 OS 剪影拓扑图 */
void yw_tools_topo_paint(dm_io HDC hdc, dm_in const RECT *prcCanvas,
                         dm_in const yw_tools_topo_st *pstTopo, dm_in int bDark, dm_in int iDpi);

/* 命中测试：覆盖卡片 + 名称标签 + 6px 边距，返回命中的 peer 下标，未命中返回 -1 */
int yw_tools_topo_hit_test(dm_in const RECT *prcCanvas, dm_in const yw_tools_topo_st *pstTopo,
                           dm_in POINT pt, dm_in int iDpi);

/* 拖拽移动更新与落点网格坐标计算（返回 1 表示合法可提交，0 表示不可提交） */
void yw_tools_topo_drag_update(dm_in const RECT *prcCanvas, dm_io yw_tools_topo_st *pstTopo,
                               dm_in POINT pt, dm_in int iDpi);
int yw_tools_topo_drag_commit(dm_in const yw_tools_topo_st *pstTopo, dm_out char *pcPeerId,
                              dm_in size_t uIdCap, dm_out int32 *pi32Gx, dm_out int32 *pi32Gy);

#ifdef __cplusplus
}
#endif

#endif /* YW_TOOLS_TOPO_H */
