/**
 ******************************************************************************
 * @file    yw_linux_ctl.h
 * @brief   Linux 本地 0600 UDS 轻量控制通道（voice-toggle / panel / status / ctx / orb-*；纯 libc，0 GTK）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_LINUX_CTL_H
#define YW_LINUX_CTL_H

#include <dm/type.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_LNX_CTL_OK 0
#define YW_LNX_CTL_ERR_ARG (-1)
#define YW_LNX_CTL_ERR_PERM (-2)
#define YW_LNX_CTL_ERR_IO (-3)
#define YW_LNX_CTL_ERR_TIMEOUT (-4)
#define YW_LNX_CTL_ERR_PROTO (-5)

#define YW_LNX_CTL_LINE_MAX 512u
#define YW_LNX_CTL_RESP_MAX 4096u
#define YW_LNX_CTL_ARG_CAP 128u
#define YW_LNX_CTL_CTX_MAX 8u
#define YW_LNX_CTL_CTX_TERM_CAP 32u
#define YW_LNX_CTL_DEFAULT_TIMEOUT_MS 200u

typedef enum yw_linux_ctl_cmd
{
  YW_LNX_CTL_CMD_UNKNOWN = 0,
  YW_LNX_CTL_CMD_VOICE_TOGGLE = 1,
  YW_LNX_CTL_CMD_PANEL = 2,
  YW_LNX_CTL_CMD_STATUS = 3,
  YW_LNX_CTL_CMD_CTX = 4,
  YW_LNX_CTL_CMD_ORB_DEL = 5,
  YW_LNX_CTL_CMD_ORB_DEL_WORD = 6,
  YW_LNX_CTL_CMD_ORB_UNDO = 7,
  YW_LNX_CTL_CMD_ORB_ENTER = 8,
  YW_LNX_CTL_CMD_ORB_TOGGLE = 9,
  YW_LNX_CTL_CMD_ORB_HIDE = 10,
  YW_LNX_CTL_CMD_ORB_STATE = 11,
  YW_LNX_CTL_CMD_CAPTURE = 12,
  YW_LNX_CTL_CMD_CAPTURE_LONG = 13,
  YW_LNX_CTL_CMD_TOGGLE_LANG = 14,
  YW_LNX_CTL_CMD_PANEL_SETTINGS = 15,
  YW_LNX_CTL_CMD_PANEL_TOOLBOX = 16,
  YW_LNX_CTL_CMD_VOICE_CANCEL = 17,
  YW_LNX_CTL_CMD_VOICE_COPY_DONE = 18,
  YW_LNX_CTL_CMD_VOICE_DISMISS = 19,
  YW_LNX_CTL_CMD_RESTART = 20,
  YW_LNX_CTL_CMD_QUIT = 21,
  YW_LNX_CTL_CMD_ORB_TOOLBOX_STATE = 22,
  YW_LNX_CTL_CMD_SET_VOICE_LANG = 23,
  YW_LNX_CTL_CMD_SET_VOICE_MIC = 24,
  YW_LNX_CTL_CMD_SET_ASR_MODEL = 25,
  YW_LNX_CTL_CMD_PANEL_REMOTE_ASR = 26
} yw_linux_ctl_cmd_et;

typedef struct yw_linux_ctl_status
{
  uint8_t u8Lang;
  uint8_t u8VoiceState;
  uint8_t bEvdevAvail;
  uint8_t bSniOnline;
  uint8_t u8VoiceLang;
  uint8_t bDarkTheme;
  uint8_t bFloatBtn;
  uint8_t u8Pad;
} yw_linux_ctl_status_st;

typedef struct yw_linux_ctl_req
{
  yw_linux_ctl_cmd_et eCmd;
  uint32_t u32TermCount;
  char aacTerms[YW_LNX_CTL_CTX_MAX][YW_LNX_CTL_CTX_TERM_CAP];
  char acArg[YW_LNX_CTL_ARG_CAP];
} yw_linux_ctl_req_st;

typedef void (*yw_linux_ctl_handler_cb)(dm_io void *pvUser, dm_in const yw_linux_ctl_req_st *pstReq,
                                        dm_out char *pcReply, dm_in size_t uReplyCap);

typedef struct yw_linux_ctl_srv yw_linux_ctl_srv_t;

/* 创建非阻塞 0600 UDS 控制服务端（pcSockPath 为 NULL 时取默认路径） */
yw_linux_ctl_srv_t *yw_linux_ctl_srv_create(dm_in const char *pcSockPath,
                                            dm_in yw_linux_ctl_handler_cb pfHandler,
                                            dm_io void *pvUser);

/* 销毁服务端并删除 socket 文件 */
void yw_linux_ctl_srv_destroy(dm_io yw_linux_ctl_srv_t *pstSrv);

/* 返回监听 fd，便于挂入 GLib GIOChannel（空载 0 轮询） */
int yw_linux_ctl_srv_fd(dm_in const yw_linux_ctl_srv_t *pstSrv);

/* 非阻塞排空就绪连接并派发白名单命令，返回本次处理条数或负错 */
int yw_linux_ctl_srv_poll(dm_io yw_linux_ctl_srv_t *pstSrv);

/* 客户端发送单行白名单命令（校验 socket 属主与 0600 权限、防注入、限时收包） */
int yw_linux_ctl_send_cmd(dm_in const char *pcSockPath, dm_in const char *pcCmdLine,
                          dm_out char *pcReply, dm_in size_t uReplyCap,
                          dm_in uint32_t u32TimeoutMs);

/* 便捷上下文术语推送（供 IBus 引擎异步上报最多 8 个光标前术语；uTermCnt=0 表示清零） */
int yw_linux_ctl_push_ctx(dm_in const char *pcSockPath, dm_in const char *const *ppcTerms,
                          dm_in size_t uTermCnt, dm_in uint32_t u32TimeoutMs);

/* 解析单命令词白名单（不含带参命令；供 CLI 与服务端共用，未知返回 UNKNOWN） */
yw_linux_ctl_cmd_et yw_linux_ctl_parse_cmd_name(dm_in const char *pcName);

/* 解析完整单行控制命令（含白名单校验、控制字符与换行注入拒止） */
int yw_linux_ctl_parse_line(dm_in const char *pcLine, dm_in size_t uLen,
                            dm_out yw_linux_ctl_req_st *pstReq);

/* 格式化 status 单行响应（含 float_btn=<0|1>） */
int yw_linux_ctl_format_status(dm_in const yw_linux_ctl_status_st *pstSt, dm_out char *pcOut,
                               dm_in size_t uCap);

#ifdef __cplusplus
}
#endif

#endif /* YW_LINUX_CTL_H */
