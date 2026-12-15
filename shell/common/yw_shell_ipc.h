/**
 ******************************************************************************
 * @file    yw_shell_ipc.h
 * @brief   三端极薄外壳共用短超时 IPC 状态机契约（纯 libc + dm_plug_static，0 线程）。
 *
 * 管什么：
 *   - 同步短超时请求/响应（写与读严格共享单调截止时间，默认 80 ms）；
 *   - 超时强制调用 dm_plug_request_cancel() 摘除栈回调上下文，杜绝迟到回包错配；
 *   - <=4 KB 热路径栈零分配、>4 KB 有界堆分配、防超 1 MB 恶意帧；
 *   - 等待 RESP 期间抵达的 NOTIFY 暂存至有界环形队列，待 call 返回后由 pump_notify 派发；
 *   - 连续失败熔断进 Fail-Open + 0.5 s -> 1 s -> 2 s -> 4 s -> 5 s 指数退避探测重连。
 *
 * 不管什么：
 *   - 不依赖 libdm / libuv / librime / yyjson，不包含任何 OS 头文件；
 *   - 不启动后台线程，底层非阻塞 I/O 由各端极薄适配器通过 yw_shell_io_ops_st 注入。
 *
 * 线程约束：
 *   - 单实例所有 API 必须在同一宿主 UI / 事件线程内串行调用（无锁设计）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_SHELL_IPC_H
#define YW_SHELL_IPC_H

#include <stddef.h>
#include <dm/type.h>
#include <plug.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_SHELL_IPC_TIMEOUT_MS 80u    /* 单次按键同步往返总硬上限（写+读共用） */
#define YW_SHELL_IPC_FAIL_THRESHOLD 2u /* 连续超时 2 次熔断进 Fail-Open */
#define YW_SHELL_BACKOFF_MIN_MS 500u   /* 初始重连退避 0.5 s */
#define YW_SHELL_BACKOFF_MAX_MS 5000u  /* 封顶重连退避 5.0 s */
#define YW_SHELL_STACK_BUF_MAX 4096u   /* <=4 KB 热路径走栈，>4 KB 走有界堆 */

/* 外壳 IPC 客户端连接与熔断状态 */
typedef enum yw_shell_ipc_state
{
  YW_IPC_ST_DISCONNECTED = 0, /* 初始未连接 */
  YW_IPC_ST_CONNECTED = 1,    /* 正常已连接 */
  YW_IPC_ST_DEGRADED = 2,     /* 发生 1 次超时，未达熔断阈值 */
  YW_IPC_ST_FAIL_OPEN = 3,    /* 熔断直通态：退避窗内 O(1) 返回降级不阻塞按键 */
  YW_IPC_ST_RECONNECTING = 4  /* 退避窗到期，正在执行单次探测重连 */
} yw_shell_ipc_state_et;

/* 两段零拷贝写参数包（16 B 帧头 + 可选载荷，与读共享同一截止时间） */
typedef struct yw_shell_write_io
{
  const void *pvHead;  /* 16 B 帧头只读指针 */
  size_t uHeadLen;     /* 帧头字节数 */
  const void *pvBody;  /* TLV 载荷只读指针（uBodyLen == 0 可为 NULL） */
  size_t uBodyLen;     /* TLV 载荷字节数 */
  uint32 u32TimeoutMs; /* 与读共享的剩余截止时间，超时立返 DM_PLUG_ERR_TIMEOUT */
} yw_shell_write_io_st;

/* OS 原生短超时收发适配器（每端外壳约 120 行，严禁引入 libuv） */
typedef struct yw_shell_io_ops
{
  /* 建连至本地 IPC 端点：成功返回 DM_PLUG_OK，超时返回 DM_PLUG_ERR_TIMEOUT，失败返回
   * DM_PLUG_ERR_NOT_CON */
  int (*pfConnect)(dm_io void *pvOs, dm_in const char *pcEndpoint, dm_in uint32 u32TimeoutMs);
  /* 关闭当前底层连接（未连接时必须安全空操作） */
  void (*pfClose)(dm_io void *pvOs);
  /* 在剩余时间内将帧头+载荷完整写出：成功 DM_PLUG_OK，超时 DM_PLUG_ERR_TIMEOUT，断连
   * DM_PLUG_ERR_NOT_CON */
  int (*pfWriteAll)(dm_io void *pvOs, dm_in const yw_shell_write_io_st *pstW);
  /* 限时读取可用字节：读到 >0 B 返 DM_PLUG_OK；超时无数据返 DM_PLUG_ERR_TIMEOUT；EOF/断连返
   * DM_PLUG_ERR_NOT_CON */
  int (*pfPollRead)(dm_io void *pvOs, dm_out uint8 *pu8Buf, dm_in size_t uCap,
                    dm_in uint32 u32TimeoutMs, dm_out size_t *puRead);
  /* 单调毫秒时钟（用于无符号差值超时与退避计算，严禁受系统墙钟回拨影响） */
  uint64 (*pfMonoMs)(dm_io void *pvOs);
  /* 透传给全部底层回调的 OS 适配器上下文指针（仅借用，不转移所有权） */
  void *pvOs;
} yw_shell_io_ops_st;

/* 不透明外壳 IPC 客户端状态机句柄 */
typedef struct yw_shell_ipc yw_shell_ipc_t;

/* 创建外壳 IPC 客户端配置参数（所有指针仅在 create 期间读取或由调用方保活） */
typedef struct yw_shell_ipc_opt
{
  const char *pcEndpoint;          /* 本地 IPC 端点路径（内部拷贝保存） */
  uint8 u8ClientOs;                /* 客户端 OS：1=macOS 2=Windows 3=Linux */
  uint8 u8ClientRole;              /* 客户端角色：1=IME_SHELL 2=TRAY_PANEL */
  const yw_shell_io_ops_st *pstIo; /* 必填：底层 OS 同步短超时 I/O 回调表（值拷贝保存） */
  dm_plug_notify_cb pfOnNotify; /* 可选：异步 NOTIFY 回调（总在 call 返回后经 pump_notify 派发） */
  void *pvNotifyUser;           /* 可选：透传给 pfOnNotify 的用户上下文 */
} yw_shell_ipc_opt_st;

/* 单次同步短超时请求输入/输出参数包 */
typedef struct yw_shell_rpc_io
{
  uint16 u16OpID;      /* 输入：目标业务 OpID（必填，非 0） */
  uint16 u16SubOp;     /* 输入：二级子操作号（无子操作填 0） */
  const uint8 *pu8Req; /* 输入：请求 TLV 载荷只读指针（uReqLen == 0 可为 NULL） */
  size_t uReqLen;      /* 输入：请求载荷字节数（<= DM_PLUG_FRAME_MAX） */
  uint8 *pu8RespBuf;   /* 输出：调用方提供的响应 TLV 接收缓冲（uRespCap == 0 可为 NULL） */
  size_t uRespCap;     /* 输入：pu8RespBuf 容量（字节） */
  size_t uRespLen;     /* 输出：实际收到的响应载荷字节数（若超 uRespCap 返回所需字节数） */
  int32 i32RespStatus; /* 输出：对端 RESP 帧头业务状态码（0=成功，负数为业务错误码） */
  uint32 u32TimeoutMs; /* 输入：本次总超时毫秒数（0 表示使用默认 YW_SHELL_IPC_TIMEOUT_MS） */
} yw_shell_rpc_io_st;

/* 创建外壳 IPC 客户端实例（调用方负责调用 yw_shell_ipc_destroy 释放；失败返回 NULL） */
yw_shell_ipc_t *yw_shell_ipc_create(dm_in const yw_shell_ipc_opt_st *pstOpt);

/* 销毁外壳 IPC 客户端并关闭底层连接、释放全部内部缓存（pstIpc == NULL 安全空操作） */
void yw_shell_ipc_destroy(dm_io yw_shell_ipc_t *pstIpc);

/* 发起同步短超时请求：写+读共用截止时间；超时必先 dm_plug_request_cancel；期间 NOTIFY 延后派发 */
int yw_shell_ipc_call(dm_io yw_shell_ipc_t *pstIpc, dm_io yw_shell_rpc_io_st *pstRpc);

/* 派发已暂存的在途 NOTIFY，并在已连接空闲态执行非阻塞 poll 收取新 NOTIFY；返回 >=0 派发条数或负错
 */
int yw_shell_ipc_pump_notify(dm_io yw_shell_ipc_t *pstIpc);

/* 查询当前状态机状态（pstIpc == NULL 返回 YW_IPC_ST_DISCONNECTED） */
yw_shell_ipc_state_et yw_shell_ipc_state_get(dm_in const yw_shell_ipc_t *pstIpc);

#ifdef __cplusplus
}
#endif

#endif /* YW_SHELL_IPC_H */
