/**
 ******************************************************************************
 * @file    yw_p2_sup.h
 * @brief   P2 按需工作进程总管（四态单飞、堆实例零 UAF、单定时器与 60s 崩溃熔断）。
 *
 * 严格遵守 T-LAYER-01：0 <dm/link.h>、0 dm_conn_id_t、0 dm_link_*，
 * 仅以 uint64 连接令牌与上层场景层交互；通过 C++20 公共头文件卫生检查。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_P2_SUP_H
#define YW_P2_SUP_H

#include <dm/type.h>
#include "yw_err.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_P2_NONCE_LEN 16u
#define YW_P2_EXIT_LOCK_BUSY 42
#define YW_P2_WAITERS_MAX 8u
#define YW_P2_START_TIMEOUT_MS 3000u
#define YW_P2_STOP_TIMEOUT_MS 1500u
#define YW_P2_CRASH_WINDOW_MS 60000u
#define YW_P2_CRASH_THRESHOLD 3u
#define YW_P2_EXTRA_ARGS_MAX 8u

#ifndef YW_MEM_TAG_P2
#define YW_MEM_TAG_P2 445
#endif

typedef enum yw_p2_slot
{
  YW_P2_SLOT_SHARE = 0,   /* yiwei_share_d（开关常驻） */
  YW_P2_SLOT_CAPTURE = 1, /* yiwei_capture（按需 60s 热池） */
  YW_P2_SLOT_MAX = 2
} yw_p2_slot_et;

typedef enum yw_p2_state
{
  YW_P2_STATE_STOPPED = 0,  /* 0 进程 */
  YW_P2_STATE_STARTING = 1, /* 已 dm_spawn，待 HELLO（3000ms 超时） */
  YW_P2_STATE_READY = 2,    /* Nonce 核验通过，就绪 */
  YW_P2_STATE_STOPPING = 3  /* 已发优雅停机，待 exit_cb（1500ms 强杀兜底） */
} yw_p2_state_et;

typedef struct yw_p2_sup yw_p2_sup_t; /* 不透明句柄 */

/* 上层场景层回调（全部经 uint64 透传连接令牌，0 dm_conn_id_t 泄露） */
typedef struct yw_p2_sup_ops
{
  void (*pfOnSendShutdown)(dm_in yw_p2_slot_et eSlot, dm_in uint64 u64Token, dm_io void *pvUser);
  void (*pfOnStateChanged)(dm_in yw_p2_slot_et eSlot, dm_in yw_p2_state_et eState,
                           dm_in int32 i32Err, dm_io void *pvUser);
  void (*pfOnAllStopped)(dm_io void *pvUser); /* 供 daemon.c 排空完成回调 */
  void *pvUser;
} yw_p2_sup_ops_st;

/* 单槽位工作进程启动配置 */
typedef struct yw_p2_slot_cfg
{
  const char *pcBinPath;           /* 可执行文件绝对路径（必填） */
  const char *pcExpectedSha256Hex; /* 可选 64 位小写 SHA-256（为空则走平台签名核验） */
  const char *const *ppcExtraArgs; /* 可选附加命令行参数（NULL 结尾，最多 8 项） */
  uint32 u32StartTimeoutMs;        /* 握手超时 ms（0 表示默认 3000ms） */
  uint32 u32StopTimeoutMs;         /* 停机强杀兜底 ms（0 表示默认 1500ms） */
} yw_p2_slot_cfg_st;

typedef void (*yw_p2_ready_cb)(dm_in int iStatus, dm_in uint64 u64Token, dm_io void *pvUser);

/* 创建 P2 进程总管（持唯一共享 dm_timer_st，空闲时 0 唤醒） */
int yw_p2_sup_create(dm_in const char *pcIpcPath, dm_in const yw_p2_sup_ops_st *pstOps,
                     dm_out yw_p2_sup_t **ppstOut);

/* 配置指定槽位的可执行路径、校验摘要、可选附加参数与超时 */
int yw_p2_sup_configure_slot(dm_io yw_p2_sup_t *pstSup, dm_in yw_p2_slot_et eSlot,
                             dm_in const yw_p2_slot_cfg_st *pstCfg);

/* 原地更新或追加指定槽位的成对命令行参数（如 "--save-dir" / "--recv-dir"） */
int yw_p2_sup_set_extra_arg(dm_io yw_p2_sup_t *pstSup, dm_in yw_p2_slot_et eSlot,
                            dm_in const char *pcFlag, dm_in const char *pcVal);

/* 确保目标槽位就绪：STOPPED 拉起，STARTING 单飞入队，READY 立即回调，STOPPING 脱槽无缝重拉 */
int yw_p2_sup_ensure(dm_io yw_p2_sup_t *pstSup, dm_in yw_p2_slot_et eSlot,
                     dm_in yw_p2_ready_cb pfCb, dm_io void *pvUser);

/* 工作进程首包 HELLO 鉴权：核验槽位、PID 与常时间比较 16B Nonce，通过后转 READY 并唤醒队列 */
int yw_p2_sup_on_hello(dm_io yw_p2_sup_t *pstSup, dm_in yw_p2_slot_et eSlot, dm_in int64 i64Pid,
                       dm_in const uint8 au8Nonce[YW_P2_NONCE_LEN], dm_in uint64 u64Token);

/* 上层连接断开通知：若匹配当前活跃槽位令牌则触发收尾清理 */
void yw_p2_sup_on_disconnect(dm_io yw_p2_sup_t *pstSup, dm_in uint64 u64Token);

/* 优雅停止指定槽位（READY 态发 shutdown 回调并保留看门狗管道至退出或超时强杀，STARTING 态直接关管）
 */
int yw_p2_sup_stop(dm_io yw_p2_sup_t *pstSup, dm_in yw_p2_slot_et eSlot);

/* 优雅停止全部活跃槽位，全部归 STOPPED 后触发一次 pfOnAllStopped */
void yw_p2_sup_stop_all(dm_io yw_p2_sup_t *pstSup);

/* 查询槽位当前状态、PID 与连接令牌（任意输出指针可为 NULL） */
int yw_p2_sup_get_state(dm_in const yw_p2_sup_t *pstSup, dm_in yw_p2_slot_et eSlot,
                        dm_out yw_p2_state_et *peStateOut, dm_out int64 *pi64PidOut,
                        dm_out uint64 *pu64TokenOut);

/* 查询总管是否仍有活跃或退休收尾中的子进程（供 daemon.c 排空判定） */
bool_t yw_p2_sup_has_active(dm_in const yw_p2_sup_t *pstSup);

/* 用户重新手动触发时清零指定槽位的 60s 崩溃熔断计数 */
int yw_p2_sup_reset_crash_limit(dm_io yw_p2_sup_t *pstSup, dm_in yw_p2_slot_et eSlot);

/* 销毁总管：强杀残留子进程、断开实例反向引用并异步关闭共享定时器后释放自身 */
void yw_p2_sup_destroy(dm_io yw_p2_sup_t *pstSup);

#ifdef __cplusplus
}
#endif

#endif /* YW_P2_SUP_H */
