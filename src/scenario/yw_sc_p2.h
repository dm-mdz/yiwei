/**
 ******************************************************************************
 * @file    yw_sc_p2.h
 * @brief   P2 跨机互联与按需截图 IPC 场景代理契约（0x0601..0x0712 与反向 NOTIFY 鉴权）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_SC_P2_H
#define YW_SC_P2_H

#include <dm/type.h>
#include "../service/yw_cfg.h"
#include "../service/yw_p2_sup.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_SC_P2_PROXY_MAX 64u
#define YW_SC_P2_PROXY_TIMEOUT_MS 5000u

/* 不透明 P2 场景实例句柄 */
typedef struct yw_sc_p2 yw_sc_p2_t;

/* P2 场景装配参数 */
typedef struct yw_sc_p2_opt
{
  const char *pcCfgPath;  /* 配置文件原子落盘路径（工具箱侧为 tools_config.json） */
  const char *pcRunDir;   /* 运行时安全临时目录（供超 256 路径清单校验） */
  yw_cfg_st *pstCfg;      /* 借用：全局配置（主线程持有） */
  yw_p2_sup_t *pstSup;    /* 借用：P2 工作进程总管（主线程持有） */
  bool_t bToolsOnlyCfg;   /* DM_TRUE=仅写入 P2 字段到 tools_config.json，绝不触碰 config.json */
  bool_t bApplyAutostart; /* DM_TRUE=YW_OP_SYS_SET_AUTOSTART 时同步写入/移除 LaunchAgent plist */
} yw_sc_p2_opt_st;

/* 创建 P2 场景并注册 19 个 P2 OpID 与 3 个反向 NOTIFY 白名单监听 */
int yw_sc_p2_create(dm_in const yw_sc_p2_opt_st *pstOpt, dm_out yw_sc_p2_t **ppstOut);

/* 销毁 P2 场景：取消在途代理、异步关闭共享定时器并释放实例（允许 NULL） */
void yw_sc_p2_destroy(dm_io yw_sc_p2_t *pstSc);

/* 连接关闭透传：移除失效 Worker 白名单、立即失败对应在途面板代理请求并清理面板残槽 */
void yw_sc_p2_on_conn_close(dm_io yw_sc_p2_t *pstSc, dm_in uint64 u64ConnID);

/* 供 daemon.c 转发 yw_p2_sup 停机钩子：经 IPC 向对应 Worker 连接发送 YW_OP_P2_WORKER_SHUTDOWN */
void yw_sc_p2_send_shutdown(dm_io yw_sc_p2_t *pstSc, dm_in yw_p2_slot_et eSlot,
                            dm_in uint64 u64Token);

/* 供 daemon.c 转发 yw_p2_sup 状态变更钩子：维护镜像并广播 YW_TOPIC_P2_STATE */
void yw_sc_p2_on_sup_state(dm_io yw_sc_p2_t *pstSc, dm_in yw_p2_slot_et eSlot,
                           dm_in yw_p2_state_et eState, dm_in int32 i32Err);

/* 查询当前在途代理槽位数量（供单测核验零悬挂请求） */
uint32 yw_sc_p2_inflight_count(dm_in const yw_sc_p2_t *pstSc);

#ifdef __cplusplus
}
#endif

#endif /* YW_SC_P2_H */
