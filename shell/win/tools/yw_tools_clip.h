/**
 ******************************************************************************
 * @file    yw_tools_clip.h
 * @brief   一苇工具管道端点同源解析、>256 文件护栏、热键格式化与全类型跨机剪贴板同步契约。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_TOOLS_CLIP_H
#define YW_TOOLS_CLIP_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <dm/type.h>
#include <stddef.h>
#include "yw_shell_p2.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_WIN_TOOLS_CLIP_WIRE_MAX 262105u         /* 严格对齐 YW_SHARE_WIRE_CLIP_DATA_MAX */
#define YW_WIN_TOOLS_SEND_PATH_MAX 256u            /* 严格对齐 YW_IPC_SHARE_PATH_MAX */
#define YW_WIN_TOOLS_CLIP_IMG_MAX (20u * 1024u * 1024u) /* 20 MB 图片与非文本快照上限 */
#define YW_WIN_TOOLS_CLIP_FILES_MAX_BYTES 52428800ULL   /* 50 MB 自动剪贴板文件同步上限 */
#define YW_WIN_TOOLS_CLIP_FILES_MAX_CNT 64u             /* 单次自动剪贴板最多 64 个顶层路径 */

typedef void (*yw_tools_clip_push_cb)(dm_io void *pvUser, dm_in uint8 u8Back,
                                      dm_in const uint8 *pu8Utf8, dm_in uint32 u32Len);

typedef void (*yw_tools_clip_push_ex_cb)(dm_io void *pvUser, dm_in uint8 u8Kind,
                                         dm_in uint8 u8Back, dm_in uint32 u32FileCnt,
                                         dm_in const uint8 *pu8Data, dm_in uint32 u32Len,
                                         dm_in uint64 u64TotalBytes);

typedef struct yw_tools_clip
{
  int bListenerAttached;
  int bGuestClipActive;
  DWORD dwAppliedClipSeq;
  uint32 u32LastRemoteClipNo;
  wchar_t *pwSavedLocalClip;

  /* 本地非文本快照（CF_DIB / CF_DIBV5 / CF_HDROP）与全类型推送回调 */
  UINT uSavedFmt;
  void *pvSavedBlob;
  size_t uSavedBlobBytes;
  yw_tools_clip_push_ex_cb pfPushEx;
  void *pvPushExUser;
} yw_tools_clip_st;

/* YW_TEST_HOOK: 与 src/tools_svc.c:340-358 逐字节同源的命名管道端点解析：
 * 默认 -> \\.\pipe\yiwei_tools；非空 pcDataDir -> \\.\pipe\yiwei_tools_%08x (FNV-1a) */
int yw_win_tools_pipe_endpoint(dm_in const char *pcDataDir, dm_out char *pcOut, dm_in size_t uCap);

/* 校验单次发送顶层条目数：1..256 返回 1；>256 返回 0 并写入引导文案 */
int yw_win_tools_validate_send_count(dm_in uint32 u32Count, dm_out wchar_t *pwMsgOut,
                                     dm_in size_t uMsgCap);

/* YW_TEST_HOOK: 纯函数防回环与线协议上限判定：序号相同或长度=0或超 262105B 时返回 0 */
int yw_win_tools_clip_should_push(dm_in DWORD dwCurSeq, dm_in DWORD dwAppliedSeq,
                                  dm_in size_t uUtf8Len);

/* 截图快捷键录制（支持 A-Z 与 0-9，要求含 Ctrl 或 Alt）与规范展示串格式化（如 Ctrl+Shift+A） */
int yw_win_tools_hotkey_from_vk(dm_in UINT uVk, dm_in int bCtrl, dm_in int bShift, dm_in int bAlt,
                                dm_out char *pcSpecOut, dm_in size_t uCap);
void yw_win_tools_hotkey_format(dm_in const char *pcSpec, dm_out wchar_t *pwOut,
                                dm_in size_t uCap);

/* DIB <-> PNG 文件编解码（纯系统 gdiplus.dll 动态加载，20MB 防爆上限）与 HDROP 编解码 */
/* YW_TEST_HOOK */
int yw_tools_clip_encode_dib_to_png_file(dm_in const void *pvDib, dm_in size_t uDibBytes,
                                         dm_in const wchar_t *pwPngPath);
/* YW_TEST_HOOK */
int yw_tools_clip_decode_png_file_to_dib(dm_in const wchar_t *pwPngPath, dm_out HGLOBAL *phDibOut);
/* YW_TEST_HOOK */
int yw_tools_clip_build_hdrop(dm_in const char *pcUtf8Lines, dm_in size_t uLen,
                              dm_out HGLOBAL *phDropOut);
/* YW_TEST_HOOK */
int yw_tools_clip_build_existing_hdrop(dm_in const char *pcUtf8Lines, dm_in size_t uLen,
                                       dm_out HGLOBAL *phDropOut);
/* YW_TEST_HOOK */
int yw_tools_clip_parse_hdrop(dm_in HANDLE hDrop, dm_out char *pcOutUtf8, dm_in size_t uCap,
                              dm_out uint32 *pu32FileCnt, dm_out uint64 *pu64TotalBytes);

/* 剪贴板同步状态生命周期（仅键鼠共享开启时挂载 AddClipboardFormatListener，0 轮询） */
void yw_tools_clip_init(dm_out yw_tools_clip_st *pstClip);
void yw_tools_clip_fini(dm_io yw_tools_clip_st *pstClip, dm_in HWND hwndHost);
void yw_tools_clip_set_enabled(dm_io yw_tools_clip_st *pstClip, dm_in HWND hwndHost,
                               dm_in int bEnabled);
void yw_tools_clip_set_push_ex(dm_io yw_tools_clip_st *pstClip,
                               dm_in yw_tools_clip_push_ex_cb pfPushEx, dm_io void *pvUser);

/* YW_TEST_HOOK: 事件处理（旧版文本推送回调入口，供单测校验防回环） */
void yw_tools_clip_on_update(dm_io yw_tools_clip_st *pstClip, dm_in HWND hwndHost,
                             dm_in yw_tools_clip_push_cb pfPush, dm_io void *pvUser);
void yw_tools_clip_on_update_ex(dm_io yw_tools_clip_st *pstClip, dm_in HWND hwndHost,
                                dm_in yw_tools_clip_push_ex_cb pfPushEx, dm_io void *pvUser);
void yw_tools_clip_on_apply(dm_io yw_tools_clip_st *pstClip, dm_in HWND hwndHost,
                            dm_in const yw_shell_share_ev_st *pstEv);
void yw_tools_clip_on_restore_ex(dm_io yw_tools_clip_st *pstClip, dm_in HWND hwndHost,
                                 dm_in yw_tools_clip_push_ex_cb pfPushEx, dm_io void *pvUser);

#ifdef __cplusplus
}
#endif

#endif /* YW_TOOLS_CLIP_H */
