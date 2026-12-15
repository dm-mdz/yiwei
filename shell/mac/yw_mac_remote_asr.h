/**
 ******************************************************************************
 * @file    yw_mac_remote_asr.h
 * @brief   macOS 远端/局域网自定义 OpenAI 兼容 ASR 配置、Keychain 存取、测速与原生配置面板。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_MAC_REMOTE_ASR_H
#define YW_MAC_REMOTE_ASR_H

#import <Cocoa/Cocoa.h>

NS_ASSUME_NONNULL_BEGIN

/* 与 Core yw_plat_http_check_asr_url 严格同构：仅允许公网 https:// 或局域网/本机 http:// */
/* YW_TEST_HOOK */
BOOL yw_mac_remote_asr_validate_url(NSString *_Nullable url, NSString *_Nullable *_Nullable outError);

/* 校验 API Key（允许空串，上限 511 UTF-8 字节，禁止换行/控制字符防 Bearer CRLF 注入） */
/* YW_TEST_HOOK */
BOOL yw_mac_remote_asr_validate_api_key(NSString *_Nullable key,
                                        NSString *_Nullable *_Nullable outError);

/* 判断两个 URL 是否同源（scheme + 小写 host + 有效端口一致，用于换源隔离旧 API Key） */
/* YW_TEST_HOOK */
BOOL yw_mac_remote_asr_same_origin(NSString *_Nullable urlA, NSString *_Nullable urlB);

/* 提取规范化源标识 "<scheme>://<host_low>:<port>"（支持 IPv6 字面量方括号与默认端口 80/443，
 * 与 Core yw_asr_remote_canonical_origin 100% 同源；无效 URL 返回空串） */
/* YW_TEST_HOOK */
NSString *yw_mac_rasr_canonical_origin(NSString *_Nullable url);

/* 由转写接口路径推导 /models 探测路径 */
/* YW_TEST_HOOK */
NSString *yw_mac_remote_asr_derive_models_path(NSString *_Nullable urlPath);

/* 远端 ASR 摘要查询（供设置面板进阶区调用） */
BOOL yw_mac_remote_asr_get_summary(NSString *_Nullable *_Nullable outSummary,
                                   NSString *_Nullable modelDir);

/* 远端 ASR 菜单展示信息（委托 yw_shell_remote_asr_format_menu_label，绝不读取/打印 Keychain 密钥） */
BOOL yw_mac_remote_asr_get_menu_info(BOOL *_Nullable outConfigured,
                                     BOOL *_Nullable outEnabled,
                                     BOOL *_Nullable outIsLan,
                                     NSString *_Nullable *_Nullable outLabel);

/* 一键翻转 asr_remote.json 中的 enabled（0600 原子写盘，无损保留 Keychain 与所有其他字段） */
BOOL yw_mac_remote_asr_set_enabled(BOOL enabled, NSString *_Nullable *_Nullable outError);

/* 单测隔离钩子（不触碰真实用户配置与系统钥匙串，传 nil/NO 恢复默认行为） */
typedef void (^YWMacRemoteAsrProbeHandler)(NSString *url, NSString *_Nullable apiKey,
                                           void (^completion)(BOOL ok, NSString *message));
/* YW_TEST_HOOK */
void yw_mac_remote_asr_set_config_path_for_testing(NSString *_Nullable path);
/* YW_TEST_HOOK */
void yw_mac_remote_asr_set_keychain_memory_mode_for_testing(BOOL enabled);
/* YW_TEST_HOOK */
void yw_mac_remote_asr_clear_memory_keychain_for_testing(void);
/* YW_TEST_HOOK */
void yw_mac_remote_asr_set_probe_handler_for_testing(
    YWMacRemoteAsrProbeHandler _Nullable handler);

/* YW-037 远端/局域网自定义 ASR 原生配置面板控制器 */
@interface YWMacRemoteAsrPanelController : NSViewController
@property(nonatomic, copy, nullable) void (^onDidSave)(void);
@property(nonatomic, copy, nullable) void (^onRequestClose)(void);
- (void)reloadFromDiskAndRebuild;
- (void)refreshAppearance;
- (void)cancelPendingProbe;
@end

NS_ASSUME_NONNULL_END

#endif /* YW_MAC_REMOTE_ASR_H */
