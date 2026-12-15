/**
 ******************************************************************************
 * @file    yw_plat_http_common.h
 * @brief   跨平台 HTTP 实现共享的内部前置参数校验、重定向判定与响应缓冲写入辅助。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_PLAT_HTTP_COMMON_H
#define YW_PLAT_HTTP_COMMON_H

#include "yw_plat_http.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_PLAT_HTTP_MAX_HOPS 5u
#define YW_PLAT_HTTP_URL_MAX 4096u

/* 判断 HTTP 状态码是否为 301/302/303/307/308 重定向 */
bool_t yw_plat_http_is_redirect(dm_in int32 i32Status);

/* 向有界文本/二进制响应缓冲安全追加数据并保持末尾 '\0' 终止；越界返回 DM_OVERFLOW */
int yw_plat_http_buf_append(dm_io char *pcBuf, dm_in size_t uCap, dm_io size_t *puOff,
                            dm_in const void *pvData, dm_in size_t uLen);

/* 校验流式下载参数与起始 URL 白名单 */
int yw_plat_http_prep_download(dm_in const yw_http_dl_opt_st *pstOpt);

/* 校验 HTTPS GET 参数、清零输出缓冲/元数据、检查 If-None-Match 与 URL 白名单 */
int yw_plat_http_prep_get(dm_in const yw_http_get_opt_st *pstOpt, dm_out uint8 *pu8RespOut,
                          dm_in size_t uRespCap, dm_out yw_http_resp_meta_st *pstMetaOut);

/* 校验 ASR POST multipart 参数、清零输出、检查头/URL 并归一化建连与请求超时 */
int yw_plat_http_prep_post_multipart(dm_in const yw_http_mp_opt_st *pstOpt, dm_out char *pcRespOut,
                                     dm_in size_t uRespCap, dm_out int32 *pi32HttpStatus,
                                     dm_out uint32 *pu32ConnToMs, dm_out uint32 *pu32ReqToMs);

#ifdef __cplusplus
}
#endif

#endif /* YW_PLAT_HTTP_COMMON_H */
