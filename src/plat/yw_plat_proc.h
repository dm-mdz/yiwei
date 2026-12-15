/**
 ******************************************************************************
 * @file    yw_plat_proc.h
 * @brief   跨平台托管子进程启停、优雅终止与父亡随亡保护抽象（零 OS 头泄露）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_PLAT_PROC_H
#define YW_PLAT_PROC_H

#include <dm/type.h>
#include "yw_plat_path.h"
#include "yw_plat_verify.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_PLAT_PROC_GRACE_DEFAULT_MS 2000u /* 默认优雅终止超时（超时转强杀） */
#define YW_PLAT_PROC_WATCHDOG_FD 3          /* POSIX 父亡看门狗匿名管道默认继承读端 fd */

/* 管道工作子进程启动参数 */
typedef struct yw_plat_proc_opt
{
  const char *pcExePath;      /* 可执行文件绝对路径（必填） */
  const char *const *ppcArgv; /* NULL 结尾参数数组（ppcArgv[0] 为程序名，必填） */
  const char *pcWorkDir;      /* 工作目录（NULL 表示继承当前目录） */
  bool_t bKillWithParent;     /* DM_TRUE=父亡随亡（Win Job / Linux PDEATHSIG / macOS 管道） */
  bool_t bRedirectNull;       /* DM_TRUE=将 stdin/stdout/stderr 重定向至 /dev/null 或 NUL */
  int iWatchdogChildFd;       /* POSIX 看门狗子端继承 fd（0=默认 3；<0 表示不向子进程继承） */
} yw_plat_proc_opt_st;

/* 查询当前平台是否为 macOS（避免上层代码出现 OS 宏） */
bool_t yw_plat_proc_is_macos(void);

/* 查询当前平台是否为 Windows（避免上层代码出现 OS 宏） */
bool_t yw_plat_proc_is_windows(void);

/* 将指定子进程 PID 绑定到父亡随亡保护（Win Job Object；POSIX 为空操作返回 DM_SUCCESS） */
int yw_plat_proc_bind_kill_on_parent_exit(dm_in int64 i64ChildPid);

/* P2 工作进程入口：先从 stdin 同步读满 16B Nonce，再独占移交 fd 0 启动三端硬父亡看门狗 */
int yw_plat_proc_worker_read_nonce_and_arm_watchdog(dm_out uint8 au8NonceOut[16]);

/* macOS 大写锁定键不延迟（经 dm_spawn 绝对路径 /usr/bin/hidutil，0 shell；非 macOS 返回
 * DM_UNSUPPORTED） */
int yw_plat_proc_set_caps_no_delay(dm_in bool_t bEnable);

/* macOS 工具箱开机自启 LaunchAgent（~/Library/LaunchAgents/org.yiwei.tools.YiweiTools.plist，
 * RunAtLoad=true, KeepAlive=false；pcAppBinPath 为 NULL 时自动解析 YiweiTools 可执行路径；
 * 非 macOS 返回 DM_UNSUPPORTED） */
int yw_plat_proc_set_tools_autostart(dm_in bool_t bEnable, dm_in const char *pcAppBinPath);

/* 获取当前守护进程可执行文件绝对路径（UTF-8） */
int yw_plat_proc_exe_path(dm_out char *pcOut, dm_in size_t uCap);

/* 获取推荐推理线程数（clamp 至 1..4） */
uint32 yw_plat_proc_llm_threads(void);

/* 不透明双向管道工作子进程句柄（父写->子stdin / 子stdout->父读 + 原生父亡随亡） */
typedef struct yw_plat_pipe_proc yw_plat_pipe_proc_t;

/* 拉起带双向匿名管道与父亡随亡保护的受控工作子进程 */
int yw_plat_pipe_proc_spawn(dm_in const yw_plat_proc_opt_st *pstOpt,
                            dm_out yw_plat_pipe_proc_t **ppstOut);

/* 向工作子进程 stdin 精确写入 uLen 字节（对端断开返回 DM_IO） */
int yw_plat_pipe_proc_write(dm_io yw_plat_pipe_proc_t *pstProc, dm_in const void *pvBuf,
                            dm_in size_t uLen);

/* 自工作子进程 stdout 精确读取 uLen 字节（EOF/对端断开返回 DM_IO） */
int yw_plat_pipe_proc_read(dm_io yw_plat_pipe_proc_t *pstProc, dm_out void *pvBuf,
                           dm_in size_t uLen);

/* 查询工作子进程 PID 与存活状态 */
int yw_plat_pipe_proc_pid(dm_in const yw_plat_pipe_proc_t *pstProc, dm_out int64 *pi64PidOut);
int yw_plat_pipe_proc_is_alive(dm_io yw_plat_pipe_proc_t *pstProc, dm_out bool_t *pbAliveOut);

/* 销毁工作子进程（先关闭 stdin 发 EOF 触发干净自退，超时后强杀回收，允许 NULL） */
void yw_plat_pipe_proc_destroy(dm_io yw_plat_pipe_proc_t *pstProc);

/* Worker 子进程侧二进制 stdin/stdout 精确读写 */
int yw_plat_proc_std_write(dm_in const void *pvBuf, dm_in size_t uLen);
int yw_plat_proc_std_read(dm_out void *pvBuf, dm_in size_t uLen);

/* Worker 子进程启动原生父亡守卫（macOS kqueue EVFILT_PROC NOTE_EXIT / Linux PDEATHSIG / Win Job）
 */
int yw_plat_proc_arm_parent_death_guard(void);

#ifdef __cplusplus
}
#endif

#endif /* YW_PLAT_PROC_H */
