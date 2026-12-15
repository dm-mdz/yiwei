/**
 ******************************************************************************
 * @file    yw_asr_remote.h
 * @brief   OpenAI 兼容云端/局域网自定义 ASR 服务配置热加载、WAV/multipart 封装与转写契约。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_ASR_REMOTE_H
#define YW_ASR_REMOTE_H

#include <stddef.h>
#include <dm/type.h>
#include "yw_audio_cap.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_ASR_REMOTE_URL_CAP 512u
#define YW_ASR_REMOTE_MODEL_CAP 128u
#define YW_ASR_REMOTE_KEY_ENC_CAP 2048u
#define YW_ASR_REMOTE_PATH_CAP 512u
#define YW_ASR_REMOTE_WAV_HDR_LEN 44u
#define YW_ASR_REMOTE_TIMEOUT_DEFAULT_MS 8000u
#define YW_ASR_REMOTE_TIMEOUT_MIN_MS 500u
#define YW_ASR_REMOTE_TIMEOUT_MAX_MS 60000u
#define YW_ASR_REMOTE_PARTIAL_TIMEOUT_MAX_MS 1500u

/* 远端 OpenAI 兼容 ASR 配置（与 %LOCALAPPDATA%\Yiwei\asr_remote.json 字节对齐） */
typedef struct yw_asr_remote_cfg
{
  bool_t bEnabled;
  char acEndpointUrl[YW_ASR_REMOTE_URL_CAP];
  char acModel[YW_ASR_REMOTE_MODEL_CAP];
  char acPartialModel[YW_ASR_REMOTE_MODEL_CAP];
  char acApiKeyEnc[YW_ASR_REMOTE_KEY_ENC_CAP];
  uint32 u32TimeoutMs;
  bool_t bFallbackLocal;
} yw_asr_remote_cfg_st;

/* 按文件 mtime / size / inode 零重启热检测重载缓存 */
typedef struct yw_asr_remote_cache
{
  char acPath[YW_ASR_REMOTE_PATH_CAP];
  uint64 u64MtimeSec;
  uint64 u64MtimeNsec;
  uint64 u64Size;
  uint64 u64Ino;
  bool_t bFilePresent;
  bool_t bLoadedOnce;
  yw_asr_remote_cfg_st stCfg;
} yw_asr_remote_cache_st;

/* 填充默认配置（enabled=false, timeout_ms=8000, fallback_local=true） */
void yw_asr_remote_cfg_init_defaults(dm_out yw_asr_remote_cfg_st *pstCfg);

/* 安全擦零配置内存（含 api_key_enc） */
void yw_asr_remote_cfg_wipe(dm_io yw_asr_remote_cfg_st *pstCfg);

/* 判断配置是否处于启用且 URL 合法（通过 yw_plat_http_check_asr_url）状态 */
bool_t yw_asr_remote_is_active(dm_in const yw_asr_remote_cfg_st *pstCfg);

/* YW_TEST_HOOK: 提取规范化源标识 "<scheme>://<host_low>:<port>"（支持 IPv6 字面量方括号与默认端口 80/443；
 * 与 macOS Keychain account 标识 100% 同源） */
int yw_asr_remote_canonical_origin(dm_in const char *pcUrl, dm_out char *pcOriginOut,
                                   dm_in size_t uCap);

/* YW_TEST_HOOK: 从 JSON 路径加载配置（文件不存在或损坏时安全回落默认 disabled） */
int yw_asr_remote_load_json(dm_in const char *pcPath, dm_out yw_asr_remote_cfg_st *pstOut);

/* YW_TEST_HOOK: 校验安全红线后以 0600 权限原子写出 asr_remote.json（拒绝公网 http:// 与非 dpapi: 明文密钥） */
int yw_asr_remote_save_json(dm_in const char *pcPath, dm_in const yw_asr_remote_cfg_st *pstCfg);

/* 切换/刷新/擦零热加载缓存 */
void yw_asr_remote_cache_set_path(dm_io yw_asr_remote_cache_st *pstCache, dm_in const char *pcPath);
bool_t yw_asr_remote_cache_refresh(dm_io yw_asr_remote_cache_st *pstCache);
void yw_asr_remote_cache_wipe(dm_io yw_asr_remote_cache_st *pstCache);

/* YW_TEST_HOOK: 生成标准 16kHz / 16-bit / mono 44 字节 WAV 文件头 */
int yw_asr_remote_encode_wav_hdr(dm_in size_t uSampleCount,
                                 dm_out uint8 au8Hdr[YW_ASR_REMOTE_WAV_HDR_LEN]);

/* YW_TEST_HOOK: 构造 OpenAI 兼容 multipart/form-data 请求体（file=@audio.wav + model + 可选
 * language/prompt）；调用方须调用 yw_asr_remote_buf_free 释放 *ppu8BodyOut */
int yw_asr_remote_build_multipart(dm_in const yw_pcm_buf_st *pstPcm, dm_in const char *pcModel,
                                  dm_in uint8 u8VoiceLang, dm_in const char *pcPrompt,
                                  dm_in const char *pcBoundary, dm_out uint8 **ppu8BodyOut,
                                  dm_out size_t *puBodyLenOut);

/* YW_TEST_HOOK: 释放由 yw_asr_remote_build_multipart 分配的缓冲区（NULL 安全） */
void yw_asr_remote_buf_free(dm_io void *pvBuf);

/* YW_TEST_HOOK: 解析响应体（优先 yyjson {"text":"..."}，兼容纯文本兜底） */
int yw_asr_remote_parse_response(dm_in const char *pcResp, dm_out char *pcTextOut,
                                 dm_in size_t uTextCap);

/* YW_TEST_HOOK: 按 partial/final 选择本次远端模型（bPartial 且 partial_model 非空时选 partial_model，否则用主 model） */
const char *yw_asr_remote_select_model(dm_in const yw_asr_remote_cfg_st *pstCfg,
                                       dm_in bool_t bPartial);

/* 执行远端 OpenAI 兼容 ASR 转写（支持按 bPartial 分流至 partial_model 并可选覆盖超时） */
int yw_asr_remote_transcribe_ex(dm_in const yw_asr_remote_cfg_st *pstCfg,
                                dm_in const yw_pcm_buf_st *pstPcm, dm_in uint8 u8VoiceLang,
                                dm_in const char *pcPrompt, dm_in bool_t bPartial,
                                dm_in uint32 u32TimeoutOverrideMs, dm_out char *pcTextOut,
                                dm_in size_t uTextCap);

#ifdef __cplusplus
}
#endif

#endif /* YW_ASR_REMOTE_H */
