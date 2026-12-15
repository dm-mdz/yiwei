/**
 ******************************************************************************
 * @file    yw_plat_http.h
 * @brief   OS 原生 HTTPS 跨平台抽象契约（零 OS 头泄露，自动继承系统代理与 CA）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_PLAT_HTTP_H
#define YW_PLAT_HTTP_H

#include <stddef.h>
#include <dm/type.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_PLAT_HTTP_TIMEOUT_DEFAULT_MS 30000u
#define YW_PLAT_HTTP_CONNECT_TIMEOUT_DEFAULT_MS 1200u
#define YW_PLAT_HTTP_MP_TIMEOUT_DEFAULT_MS 8000u

/* 流式下载进度回调：返回 0 继续，返回非 0 立即取消下载 */
typedef int (*yw_http_prog_cb)(dm_in uint64 u64Done, dm_in uint64 u64Total, dm_io void *pvUser);

/* 流式 HTTPS 下载参数（强制 https:// 与逐跳重定向域名白名单） */
typedef struct yw_http_dl_opt
{
  const char *pcUrl;               /* 必须 https:// */
  const char *pcDestPartPath;      /* 目标 .part 文件 UTF-8 路径 */
  const char *const *ppcAllowHost; /* 允许域名白名单数组（含 30x 重定向逐跳复检） */
  uint32 u32AllowHostCnt;          /* 白名单条目数（>0） */
  uint32 u32TimeoutMs;             /* 建连与无数据读超时（0 使用默认 30000ms） */
  yw_http_prog_cb pfProg;          /* 可选进度/取消回调 */
  void *pvUser;                    /* 回调透传上下文 */
} yw_http_dl_opt_st;

/* HTTPS GET 文本/JSON 请求参数（供 GitHub Releases 与 SHA256SUMS 查询） */
typedef struct yw_http_get_opt
{
  const char *pcUrl;               /* 必须 https:// */
  const char *pcIfNoneMatch;       /* 可选 ETag 请求头（304 省流量） */
  const char *const *ppcAllowHost; /* 允许域名白名单数组 */
  uint32 u32AllowHostCnt;          /* 白名单条目数 */
  uint32 u32TimeoutMs;             /* 超时毫秒（0 使用默认 30000ms） */
} yw_http_get_opt_st;

/* OpenAI 兼容 ASR POST multipart/form-data 请求参数（允许 https:// 与局域网/回环 http://） */
typedef struct yw_http_mp_opt
{
  const char *pcUrl;          /* 须通过 yw_plat_http_check_asr_url 校验 */
  const char *pcBearerAuth;   /* 可为 NULL/空串；严禁记入日志 */
  const char *pcContentType;  /* 完整 Content-Type，如 multipart/form-data; boundary=... */
  const void *pvBody;         /* 完整 multipart 请求体字节缓冲 */
  size_t uBodyLen;            /* 请求体字节数 */
  uint32 u32ConnectTimeoutMs; /* 建连超时毫秒（0 使用默认 1200ms） */
  uint32 u32TimeoutMs;        /* 发送/接收请求超时毫秒（0 使用默认 8000ms） */
} yw_http_mp_opt_st;

/* HTTPS GET 响应元数据（支持含 0x00 二进制响应体精确长度与真实 HTTP ETag 响应头） */
typedef struct yw_http_resp_meta
{
  int32 i32HttpStatus; /* HTTP 状态码（0 表示未收到状态行） */
  size_t uBodyLen;     /* 实际写入响应缓冲的精确字节数 */
  char acEtag[128];    /* HTTP 响应头 ETag（缺失为空串） */
} yw_http_resp_meta_st;

/* 校验 URL 为合法 https:// 且主机名命中白名单（拒绝 http://、空主机、@凭据、CRLF 与非白名单域名）
 */
int yw_plat_http_check_url(dm_in const char *pcUrl, dm_in const char *const *ppcAllowHost,
                           dm_in uint32 u32AllowHostCnt);

/* 校验远端 ASR 接口 URL：允许任意合法 https://，或严格限于回环/RFC1918 局域网/mDNS 的 http://；
 * 硬拒绝公网明文 http://、@凭据、CRLF 与控制字符 */
int yw_plat_http_check_asr_url(dm_in const char *pcUrl);

/* 校验 HTTP 请求头值不含 \r/\n 或其他 ASCII 控制字符（防 CRLF 头注入；允许 NULL/空串） */
int yw_plat_http_check_header_val(dm_in const char *pcVal);

/* 流式下载至 .part 文件（逐跳验证重定向域名，取消或失败自动删除残片） */
int yw_plat_http_download(dm_in const yw_http_dl_opt_st *pstOpt);

/* 执行 HTTPS GET（支持二进制精确长度与真实 ETag 响应头采集） */
int yw_plat_http_get_ex(dm_in const yw_http_get_opt_st *pstOpt, dm_out uint8 *pu8RespOut,
                        dm_in size_t uRespCap, dm_out yw_http_resp_meta_st *pstMetaOut);

/* 执行 HTTPS GET 并将文本响应体写入调用方缓冲区（兼容薄包装） */
int yw_plat_http_get(dm_in const yw_http_get_opt_st *pstOpt, dm_out char *pcRespOut,
                     dm_in size_t uRespCap, dm_out int32 *pi32HttpStatus);

/* 执行 POST multipart/form-data（严禁重定向；支持 https:// 与局域网/回环 http://） */
int yw_plat_http_post_multipart(dm_in const yw_http_mp_opt_st *pstOpt, dm_out char *pcRespOut,
                                dm_in size_t uRespCap, dm_out int32 *pi32HttpStatus);

#ifdef __cplusplus
}
#endif

#endif /* YW_PLAT_HTTP_H */
