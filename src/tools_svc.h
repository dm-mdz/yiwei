/**
 ******************************************************************************
 * @file    tools_svc.h
 * @brief   一苇工具箱（P2 截图/键鼠共享）可复用核心服务契约（支持独立守护与进程内嵌双模式）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_TOOLS_SVC_H
#define YW_TOOLS_SVC_H

#include <dm/type.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* 不透明工具箱 P2 服务实例句柄 */
typedef struct yw_tools_svc yw_tools_svc_t;

/* 工具箱服务启动参数（所有路径为 NULL 时自动解析默认用户数据目录） */
typedef struct yw_tools_svc_opt
{
  const char *pcDataDir;  /* 数据目录（默认用户数据目录；读写 tools_config.json） */
  const char *pcIpcPath;  /* IPC 监听路径（默认 <data_dir>/tools.sock 或命名管道） */
  const char *pcLockPath; /* 独占锁文件路径（默认 <data_dir>/tools.lock） */
  bool_t bInstallSignals; /* DM_TRUE=安装 SIGINT/SIGTERM（独立进程）；DM_FALSE=内嵌模式 */
  bool_t bApplyAutostart; /* DM_TRUE=同步 macOS LaunchAgent plist（独立/实机模式） */
} yw_tools_svc_opt_st;

/* 同步创建服务实例（在当前线程初始化锁、独立配置迁移加载、IPC 监听与 P2 总管） */
int yw_tools_svc_create(dm_in const yw_tools_svc_opt_st *pstOpt, dm_out yw_tools_svc_t **ppstOut);

/* 独立进程模式：在当前线程阻塞运行事件循环直至收到停机信号并完成优雅排空 */
int yw_tools_svc_run_blocking(dm_io yw_tools_svc_t *pstSvc);

/* 内嵌模式：通过 dm_thread_create 启动后台事件循环线程，并等待 IPC 监听完全就绪后返回 */
int yw_tools_svc_start_async(dm_in const yw_tools_svc_opt_st *pstOpt,
                             dm_out yw_tools_svc_t **ppstOut);

/* 优雅停止并销毁服务实例（异步模式下跨线程唤醒循环、停干净 yiwei_share_d 后 join 回收） */
void yw_tools_svc_stop_and_destroy(dm_io yw_tools_svc_t *pstSvc);

#ifdef __cplusplus
}
#endif

#endif /* YW_TOOLS_SVC_H */
