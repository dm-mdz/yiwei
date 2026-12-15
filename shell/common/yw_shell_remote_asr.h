/**
 ******************************************************************************
 * @file    yw_shell_remote_asr.h
 * @brief   三端外壳共用远端 OpenAI 兼容 ASR 配置校验、规范化 Origin 与 JSON 编解码（纯 C11）。
 *
 * 硬红线：
 *   - 严禁依赖 <windows.h> 或任何 OS 私有头；
 *   - URL 校验与 Core yw_plat_http_check_asr_url 逐字节同构；
 *   - canonical_origin 显式支持 IPv6 字面量，与 Core yw_asr_remote_canonical_origin 同构；
 *   - 绝不输出明文 api_key，非空 api_key_enc 强制要求 "dpapi:" 前缀。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_SHELL_REMOTE_ASR_H
#define YW_SHELL_REMOTE_ASR_H

#include <dm/type.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_SHELL_REMOTE_ASR_URL_MAX 512u
#define YW_SHELL_REMOTE_ASR_MODEL_MAX 128u
#define YW_SHELL_REMOTE_ASR_KEY_MAX 512u
#define YW_SHELL_REMOTE_ASR_KEY_ENC_MAX 2048u
#define YW_SHELL_REMOTE_ASR_JSON_MAX 65536u
#define YW_SHELL_REMOTE_ASR_DEFAULT_TIMEOUT_MS 8000
#define YW_SHELL_REMOTE_ASR_MIN_TIMEOUT_MS 500
#define YW_SHELL_REMOTE_ASR_MAX_TIMEOUT_MS 60000
#define YW_SHELL_REMOTE_ASR_KEYCHAIN_SVC "com.yiwei.inputmethod.remote_asr"

typedef struct yw_shell_remote_asr_cfg
{
  int bEnabled;
  char acEndpointUrl[YW_SHELL_REMOTE_ASR_URL_MAX];
  char acModel[YW_SHELL_REMOTE_ASR_MODEL_MAX];
  char acPartialModel[YW_SHELL_REMOTE_ASR_MODEL_MAX];
  char acApiKeyEnc[YW_SHELL_REMOTE_ASR_KEY_ENC_MAX];
  int32 i32TimeoutMs;
  int bFallbackLocal;
} yw_shell_remote_asr_cfg_st;

typedef struct yw_shell_remote_asr_origin
{
  int bHttps;
  char acHostLow[256];
  uint16 u16Port;
} yw_shell_remote_asr_origin_st;

/* 默认配置初始化（bEnabled=0, i32TimeoutMs=8000, bFallbackLocal=1） */
void yw_shell_remote_asr_cfg_defaults(dm_out yw_shell_remote_asr_cfg_st *pstCfg);

/* 超时钳制（<=0 取默认 8000ms，其余钳制在 [500, 60000]） */
int32 yw_shell_remote_asr_clamp_timeout_ms(dm_in int32 i32Ms);

/* 清洗单行配置字段（\r/\n 转空格，丢弃其余控制字符） */
void yw_shell_remote_asr_sanitize_field(dm_in const char *pcIn, dm_out char *pcOut,
                                        dm_in size_t uCap);

/* 严格解析并校验 URL（返回 1=合法，0=非法并在 pcErrUtf8 写入中文错误说明） */
int yw_shell_remote_asr_parse_url(dm_in const char *pcUrl,
                                  dm_out yw_shell_remote_asr_origin_st *pstOrig,
                                  dm_out char *pcErrUtf8, dm_in size_t uErrCap);

/* 接口地址安全校验（与 Core yw_plat_http_check_asr_url 逐字节同构） */
int yw_shell_remote_asr_validate_url(dm_in const char *pcUrl, dm_out char *pcErrUtf8,
                                     dm_in size_t uErrCap);

/* API Key 明文校验（允许空串，禁 CR/LF/控制字符，<= 511 字节） */
int yw_shell_remote_asr_validate_api_key(dm_in const char *pcKey, dm_out char *pcErrUtf8,
                                         dm_in size_t uErrCap);

/* 判断两个合法 URL 是否同源（scheme + 小写 host + 有效默认端口一致） */
int yw_shell_remote_asr_same_origin(dm_in const char *pcUrlA, dm_in const char *pcUrlB);

/* 提取规范化源标识 "<scheme>://<host_low>:<port>"（支持 IPv6 字面量，与 Core 同构） */
int yw_shell_remote_asr_canonical_origin(dm_in const char *pcUrl, dm_out char *pcOut,
                                         dm_in size_t uOutCap);

/* 解析 asr_remote.json（校验合法 JSON 对象，支持 \/ 与 \uXXXX 反转义，无损保留 partial_model） */
int yw_shell_remote_asr_parse_json(dm_in const char *pcJson, dm_in size_t uLen,
                                   dm_out yw_shell_remote_asr_cfg_st *pstCfg);

/* 序列化 asr_remote.json（安全转义，绝不写明文 api_key，非空 acApiKeyEnc 强制要求 dpapi: 前缀） */
int yw_shell_remote_asr_format_json(dm_in const yw_shell_remote_asr_cfg_st *pstCfg,
                                    dm_out char *pcOut, dm_in size_t uCap);

/* 返回 1 表示已配置合法 endpoint_url 并写出菜单标题；返回 0 表示未配置或 URL 非法。
 * 输出格式："局域网服务（<model或host>）" 或 "云端服务（<model或host>）"（tag 超过 24 UTF-8 字符截断加 "…"）。 */
int yw_shell_remote_asr_format_menu_label(dm_in const yw_shell_remote_asr_cfg_st *pstCfg,
                                          dm_out int *pbIsLanOut, dm_out char *pcOut,
                                          dm_in size_t uCap);

#ifdef __cplusplus
}
#endif

#endif /* YW_SHELL_REMOTE_ASR_H */
