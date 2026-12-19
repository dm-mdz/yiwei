/**
 ******************************************************************************
 * @file    yw_win_pipe.h
 * @brief   Windows 零 libuv 持久 Overlapped Named Pipe 适配器与 CreateThreadpoolWait 监听契约。
 *
 * 设计红线（LLD-01 / D-02 / R-03）：
 *   - 严禁调用 CallNamedPipe 短连；持久 CreateFileW(FILE_FLAG_OVERLAPPED) 字节流长连；
 *   - WriteFile / ReadFile 超时必调 CancelIoEx 并等待完成，杜绝栈 OVERLAPPED UAF；
 *   - 获焦态通过 CreateThreadpoolWait 异步监听广播并 PostMessage 唤醒宿主 UI 线程；
 *   - OnKillFocus / Deactivate / 同步 RPC 前立调 disarm（SetThreadpoolWait(NULL) +
 *     WaitForThreadpoolWaitCallbacks），零失焦悬挂回调。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_WIN_PIPE_H
#define YW_WIN_PIPE_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "yw_shell_ipc.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_WIN_PIPE_PREFETCH_CAP 4096u

typedef struct yw_win_pipe
{
  HANDLE hPipe;
  HANDLE hWriteEvt;
  HANDLE hReadEvt;
  HANDLE hAsyncEvt;
  OVERLAPPED stAsyncOv;
  PTP_WAIT pTpWait;
  HWND hwndWake;
  UINT uMsgWake;
  int bAsyncArmed;
  int bAsyncReadPending;
  int bAsyncErr;
  uint8 au8AsyncBuf[YW_WIN_PIPE_PREFETCH_CAP];
  uint8 au8Prefetch[YW_WIN_PIPE_PREFETCH_CAP];
  size_t uPrefetchOff;
  size_t uPrefetchLen;
} yw_win_pipe_st;

/* 构造当前用户的本地管道路径 \\.\pipe\yiwei_ime_<USER_SID>（与 yiwei_d 服务端严格同源） */
int yw_win_pipe_default_endpoint(dm_out char *pcOut, dm_in size_t uCap);

/* 初始化/销毁 Overlapped 管道适配器并填充 yw_shell_io_ops_st */
int yw_win_pipe_init(dm_out yw_win_pipe_st *pstPipe, dm_out yw_shell_io_ops_st *pstIoOps);
void yw_win_pipe_fini(dm_io yw_win_pipe_st *pstPipe);

/* 绑定/解除 R-03 CreateThreadpoolWait 广播唤醒（仅在获焦或托盘空闲态 arm） */
void yw_win_pipe_set_wake_target(dm_io yw_win_pipe_st *pstPipe, dm_in HWND hwndWake,
                                 dm_in UINT uMsgWake);
void yw_win_pipe_arm_wait(dm_io yw_win_pipe_st *pstPipe);
void yw_win_pipe_disarm_wait(dm_io yw_win_pipe_st *pstPipe);

/* 查询底层句柄是否已建立 */
int yw_win_pipe_is_open(dm_in const yw_win_pipe_st *pstPipe);

#ifdef __cplusplus
}
#endif

#endif /* YW_WIN_PIPE_H */
