/**
 ******************************************************************************
 * @file    yw_tray_remote_asr.h
 * @brief   YW-026 远端 OpenAI 兼容 ASR 配置持久化（DPAPI + 原子写）与独立设置弹窗。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_TRAY_REMOTE_ASR_H
#define YW_TRAY_REMOTE_ASR_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "yw_shell_remote_asr.h"
#include "yw_win_common.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_REMOTE_ASR_URL_MAX YW_SHELL_REMOTE_ASR_URL_MAX
#define YW_REMOTE_ASR_MODEL_MAX YW_SHELL_REMOTE_ASR_MODEL_MAX
#define YW_REMOTE_ASR_KEY_MAX YW_SHELL_REMOTE_ASR_KEY_MAX
#define YW_REMOTE_ASR_KEY_ENC_MAX YW_SHELL_REMOTE_ASR_KEY_ENC_MAX
#define YW_REMOTE_ASR_DEFAULT_TIMEOUT_MS YW_SHELL_REMOTE_ASR_DEFAULT_TIMEOUT_MS

typedef yw_shell_remote_asr_cfg_st yw_remote_asr_cfg_st;

typedef void (*yw_remote_asr_changed_fn)(dm_io void *pvUser);

/* 默认配置初始化 */
/* YW_TEST_HOOK */
void yw_tray_remote_asr_cfg_defaults(dm_out yw_remote_asr_cfg_st *pstCfg);

/* 接口地址安全校验（与 Core yw_plat_http_check_asr_url 严格同构） */
/* YW_TEST_HOOK */
int yw_tray_remote_asr_validate_url(dm_in const char *pcUrl, dm_out wchar_t *pwErr,
                                    dm_in size_t uErrCap);

/* API Key 明文校验（防 CRLF/控制字符注入，且 <= 511 字节） */
/* YW_TEST_HOOK */
int yw_tray_remote_asr_validate_api_key(dm_in const char *pcKey, dm_out wchar_t *pwErr,
                                        dm_in size_t uErrCap);

/* DPAPI 密钥加密/解密（dpapi:<base64> 格式，释放前擦零） */
/* YW_TEST_HOOK */
int yw_tray_remote_asr_protect_key(dm_in const char *pcPlain, dm_out char *pcOut,
                                   dm_in size_t uCap);
/* YW_TEST_HOOK */
int yw_tray_remote_asr_unprotect_key(dm_in const char *pcEnc, dm_out char *pcOut,
                                     dm_in size_t uCap);

/* 按 origin 与清除标记解析待落盘密文（换 origin 留空绝不沿用旧云端 Key） */
/* YW_TEST_HOOK */
int yw_tray_remote_asr_resolve_key_enc(dm_in const char *pcOldUrl, dm_in const char *pcNewUrl,
                                       dm_in const char *pcOldKeyEnc,
                                       dm_in const char *pcNewPlainKey, dm_in int bClearSaved,
                                       dm_out char *pcOutEnc, dm_in size_t uOutCap,
                                       dm_out wchar_t *pwErr, dm_in size_t uErrCap);

/* 读写指定路径的 asr_remote.json（含 partial_model 无损读写与安全守卫） */
/* YW_TEST_HOOK */
int yw_tray_remote_asr_load_file(dm_in const wchar_t *pwFile,
                                 dm_out yw_remote_asr_cfg_st *pstCfg);
/* YW_TEST_HOOK */
int yw_tray_remote_asr_save_file(dm_in const wchar_t *pwFile,
                                 dm_in const yw_remote_asr_cfg_st *pstCfg);

/* 写 %LOCALAPPDATA%\Yiwei\asr_remote.json（写盘含安全守卫与同目录原子替换） */
/* YW_TEST_HOOK */
int yw_tray_remote_asr_save(dm_in const yw_remote_asr_cfg_st *pstCfg);

/* Tab 1 进阶区摘要缓存（WM_PAINT 阶段零磁盘 I/O） */
void yw_tray_remote_asr_refresh_summary(void);
int yw_tray_remote_asr_get_summary(dm_out wchar_t *pwOut, dm_in size_t uCap);

/* YW-106 悬浮球菜单远端信息查询与无损开关（仅翻转 bEnabled，100% 保留 DPAPI 密文） */
int yw_tray_remote_asr_get_menu_info(dm_out int *pbConfiguredOut, dm_out int *pbEnabledOut,
                                     dm_out char *pcLabelUtf8, dm_in size_t uLabelCap);
/* YW_TEST_HOOK */
int yw_tray_remote_asr_set_enabled_file(dm_in const wchar_t *pwFile, dm_in int bEnabled);
int yw_tray_remote_asr_set_enabled(dm_in int bEnabled);

/* 独立配置弹窗控制（单例、非阻塞、ComCtl32 v6 + YaHei DPI + 深浅色） */
void yw_tray_remote_asr_show_dialog(dm_in HINSTANCE hInst, dm_in HWND hwndOwner,
                                    dm_in yw_remote_asr_changed_fn pfOnChanged,
                                    dm_io void *pvUser);
void yw_tray_remote_asr_close_dialog(void);
int yw_tray_remote_asr_is_open(void);
void yw_tray_remote_asr_on_theme_change(void);

#ifdef __cplusplus
}
#endif

#endif /* YW_TRAY_REMOTE_ASR_H */
