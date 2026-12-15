/**
 ******************************************************************************
 * @file    daemon.h
 * @brief   一苇守护进程自主最小主循环与优雅排空契约（零 dm_main()，零 TCP/UDP 与 0x00F6 暴露）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_DAEMON_H
#define YW_DAEMON_H

#include <dm/type.h>
#include "service/yw_asr_svc.h"
#include "service/yw_audio_cap.h"
#include "service/yw_cfg.h"
#include "service/yw_dict_meta.h"
#include "service/yw_hotword.h"
#include "service/yw_ime_state.h"
#include "service/yw_manifest.h"
#include "service/yw_p2_sup.h"
#include "service/yw_updater.h"
#include "service/yw_voice_pipe.h"

#ifdef __cplusplus
extern "C"
{
#endif

#ifndef YW_VERSION_STR
#define YW_VERSION_STR "0.2.0"
#endif
#define YW_DAEMON_VERSION YW_VERSION_STR
#define YW_DAEMON_DRAIN_DEFAULT_MS 3000u

/* 不透明守护进程实例句柄 */
typedef struct yw_daemon yw_daemon_t;

/* 守护进程启动参数（测试可注入隔离目录/锁/IPC 路径，避免污染宿主真实目录） */
typedef struct yw_daemon_opt
{
  const char *pcDataDir;        /* 用户数据目录覆盖（NULL 使用三端默认目录） */
  const char *pcLockPath;       /* 单实例锁文件路径覆盖（NULL 使用 <DataDir>/yiwei.lock） */
  const char *pcIpcPath;        /* 本地 IPC 端点路径覆盖（NULL 使用三端默认端点） */
  const char *pcRimeSharedDir;  /* 只读 data/rime 目录覆盖（NULL 自动探测相邻 data/rime） */
  bool_t bInstallSignals;       /* DM_TRUE=注册 SIGINT/SIGTERM 优雅排空信号 */
  bool_t bUseAppContainerAcl;   /* DM_TRUE=开启 Win AppContainer/LPAC DACL；POSIX 恒为 0600 */
  bool_t bStartUpdaterSchedule; /* DM_TRUE=启动 60s/12h 自动更新检查定时器 */
  bool_t bDisableP2;            /* DM_TRUE=纯输入法+语音模式，不装配/不拉起 P2 小工具进程 */
} yw_daemon_opt_st;

/* 装配最小守护主循环：注册标签、抢单实例锁、载入配置与状态机、仅监听唯一本地 IPC 端点 */
int yw_daemon_start(dm_in const yw_daemon_opt_st *pstOpt, dm_out yw_daemon_t **ppstOut);

/* 一次性健康快照自检（供 yiwei_d --snapshot 使用，校验 Rime/纠错/整句/候选管线并退出 0） */
int yw_daemon_snapshot(dm_in const yw_daemon_opt_st *pstOpt);

/* 运行主事件循环直至优雅排空结束，返回进程退出码（正常 0 / 冷升级 DM_EXIT_RESTART=75） */
int yw_daemon_run(dm_io yw_daemon_t *pstDaemon);

/* YW_TEST_HOOK: 请求优雅排空：落盘配置与词库元数据、关闭 IPC 监听并退出主循环（幂等） */
void yw_daemon_request_drain(dm_io yw_daemon_t *pstDaemon, dm_in int iExitCode,
                             dm_in uint32 u32DrainMs);

/* 销毁守护进程实例并安全擦零敏感配置（允许 NULL） */
void yw_daemon_destroy(dm_io yw_daemon_t *pstDaemon);

/* ==================== 测试白盒访问器（仅限单测/集成测试注入与观测） ==================== */

/* YW_TEST_HOOK: 只读查询当前监听的本地 IPC 端点路径 */
const char *yw_daemon_ipc_path(dm_in const yw_daemon_t *pstDaemon);

/* YW_TEST_HOOK: 获取守护进程持有的语音管线指针（仅主线程访问） */
yw_voice_pipe_t *yw_daemon_voice_pipe(dm_io yw_daemon_t *pstDaemon);

/* YW_TEST_HOOK: 获取守护进程持有的自动更新服务指针（仅主线程访问） */
yw_updater_t *yw_daemon_updater(dm_io yw_daemon_t *pstDaemon);

/* YW_TEST_HOOK: 获取守护进程持有的音频采集服务指针（仅主线程访问） */
yw_audio_cap_t *yw_daemon_audio_cap(dm_io yw_daemon_t *pstDaemon);

/* YW_TEST_HOOK: 获取守护进程持有的 P2 工作进程总管指针（仅主线程访问） */
yw_p2_sup_t *yw_daemon_p2_sup(dm_io yw_daemon_t *pstDaemon);

/* YW_TEST_HOOK: 查询 P2 场景当前在途代理槽位数（仅主线程访问） */
uint32 yw_daemon_p2_inflight(dm_in const yw_daemon_t *pstDaemon);

/* YW_TEST_HOOK: 连接关闭事件透传入口（供同进程测试接管 dm_link_conn_cb_set 时转发
 * DM_LINK_EV_CLOSE）
 */
void yw_daemon_on_conn_close(dm_io yw_daemon_t *pstDaemon, dm_in uint64 u64ConnID);

#ifdef __cplusplus
}
#endif

#endif /* YW_DAEMON_H */
