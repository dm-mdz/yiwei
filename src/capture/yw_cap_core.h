/**
 ******************************************************************************
 * @file    yw_cap_core.h
 * @brief   按需截图工作进程后台控制核心（单实例锁 42、独占 dm_default_loop、60s 热池、贴图联动）。
 *
 * 严格零 OS 宏、零 _Atomic、头文件参数 <= 5 且全标注 dm_in/dm_out/dm_io；
 * 通过 C++20 公共头文件卫生检查。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_CAP_CORE_H
#define YW_CAP_CORE_H

#include <dm/type.h>
#include "../proto/yw_err.h"
#include "../proto/yw_ipc_proto.h"

#ifdef __cplusplus
extern "C"
{
#endif

#ifndef YW_MEM_TAG_CAP
#define YW_MEM_TAG_CAP 447
#endif

#define YW_CAP_LOCK_EXIT 42
#define YW_CAP_WARM_MS_DEFAULT 60000u
#define YW_CAP_PIN_LIMIT 12u
#define YW_CAP_UI_Q_CAP 64u
#define YW_CAP_PATH_MAX 512u

typedef enum yw_cap_cmd_kind
{
  YW_CAP_CMD_TRIGGER = 1, /* 触发截图/长截屏/OCR 会话 */
  YW_CAP_CMD_ABORT = 2,   /* 中止当前截图会话 */
  YW_CAP_CMD_SET_OPT = 3, /* 更新保存目录或快捷键选项 */
  YW_CAP_CMD_SHUTDOWN = 4 /* 优雅退出 Thread 0 UI 事件循环 */
} yw_cap_cmd_kind_et;

typedef struct yw_cap_cmd
{
  yw_cap_cmd_kind_et eKind;
  uint8 u8Mode;    /* yw_cap_mode_et (1=shot, 2=long, 3=ocr) */
  uint8 u8OptKey;  /* yw_p2_opt_key_et */
  uint8 u8BoolVal; /* 开关选项值 */
  uint8 u8Pad;
  char acStr[YW_CAP_PATH_MAX]; /* 保存目录或快捷键串 */
} yw_cap_cmd_st;

typedef struct yw_cap_ui_ev
{
  uint8 u8Kind;       /* yw_cap_ev_kind_et (0 表示仅会话结束不发独立业务事件) */
  uint8 u8SessionEnd; /* 非 0 表示当前截图会话已关闭，可重估 60s 热池 */
  uint16 u16PinCnt;   /* 可选贴图数快照 */
  int32 i32Err;       /* 可选错误码（如 YW_ERR_CAPTURE_NO_PERM） */
  char acPath[YW_CAP_PATH_MAX];
} yw_cap_ui_ev_st;

typedef struct yw_cap_plat_ops
{
  int (*pfPostCmd)(dm_in const yw_cap_cmd_st *pstCmd, dm_io void *pvUser);
  int (*pfRunUiLoop)(dm_io void *pvUser);
  void *pvUser;
} yw_cap_plat_ops_st;

typedef struct yw_cap_core_cfg
{
  char acIpcPath[YW_CAP_PATH_MAX];
  char acRunDir[YW_CAP_PATH_MAX];
  char acSaveDir[YW_CAP_PATH_MAX];
  uint16 u16Slot;     /* 默认 YW_P2_SLOT_CAPTURE (1) */
  uint32 u32WarmMs;   /* 0 表示默认 60000ms */
  bool_t bStandalone; /* 独立调试模式（不从 stdin 读 Nonce） */
  bool_t bSkipSignals;
} yw_cap_core_cfg_st;

typedef struct yw_cap_core_stats
{
  bool_t bSessionActive;
  bool_t bWarmTimerActive;
  bool_t bWarmExited;
  bool_t bStopping;
  uint16 u16PinCnt;
  uint16 u16WarmSec;
} yw_cap_core_stats_st;

typedef struct yw_cap_core yw_cap_core_t;

/* 创建控制核心并抢占 yiwei_capture.lock（冲突返回 DM_BUSY，调用方应退码 42） */
int yw_cap_core_create(dm_in const yw_cap_core_cfg_st *pstCfg,
                       dm_in const yw_cap_plat_ops_st *pstOps, dm_out yw_cap_core_t **ppstOut);

/* 替换或绑定平台 UI 回调表（须在 yw_cap_core_start 之前调用） */
int yw_cap_core_set_plat_ops(dm_io yw_cap_core_t *pstCore, dm_in const yw_cap_plat_ops_st *pstOps);

/* 启动独占 dm_default_loop() 后台线程并等待其完成句柄初始化 */
int yw_cap_core_start(dm_io yw_cap_core_t *pstCore);

/* 线程安全 UI -> Core 有界 64 槽事件入队并 dm_async_send 唤醒后台循环 */
int yw_cap_core_push_ui_ev(dm_io yw_cap_core_t *pstCore, dm_in const yw_cap_ui_ev_st *pstEv);

/* 本地触发一次截图会话（供独立模式或无头单测使用；会话进行中返回 YW_ERR_CAPTURE_BUSY） */
int yw_cap_core_trigger_local(dm_io yw_cap_core_t *pstCore, dm_in yw_cap_mode_et eMode);

/* 申请 1 个贴图槽位（硬上限 12 张，超限返回 DM_RANGE；成功自动上报并暂缓热池退出） */
int yw_cap_core_try_acquire_pin(dm_io yw_cap_core_t *pstCore, dm_out uint16 *pu16PinCntOut);

/* 释放 1 个贴图槽位（归 0 且无活跃会话时立即启动 60s 热池倒计时） */
int yw_cap_core_release_pin(dm_io yw_cap_core_t *pstCore, dm_out uint16 *pu16PinCntOut);

/* YW_TEST_HOOK: 查询当前会话、贴图与热池状态快照（线程安全） */
void yw_cap_core_get_stats(dm_io yw_cap_core_t *pstCore, dm_out yw_cap_core_stats_st *pstOut);

/* 通知后台循环优雅停机并 join 后台线程 */
void yw_cap_core_stop(dm_io yw_cap_core_t *pstCore);

/* 销毁控制核心、释放文件锁与全部托管内存 */
void yw_cap_core_destroy(dm_io yw_cap_core_t *pstCore);

#ifdef __cplusplus
}
#endif

#endif /* YW_CAP_CORE_H */
