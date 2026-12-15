/**
 ******************************************************************************
 * @file    yw_plat_secret.h
 * @brief   跨平台凭据本机加解密抽象（Windows 走 DPAPI + Base64 "dpapi:" 前缀，严禁落明文）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_PLAT_SECRET_H
#define YW_PLAT_SECRET_H

#include <stddef.h>
#include <dm/type.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_PLAT_SECRET_PREFIX "dpapi:"
#define YW_PLAT_SECRET_PREFIX_LEN 6u

/* YW_TEST_HOOK: 将明文凭据加密为可持久化字符串（Windows 输出 "dpapi:<base64>"；空串原样输出空串） */
int yw_plat_secret_protect(dm_in const char *pcPlain, dm_out char *pcEncOut, dm_in size_t uCap);

/* 将已保护凭据字符串解密至调用方明文缓冲（调用方用完须立刻 yw_plat_secure_zero 擦零；
 * 拒绝不带 "dpapi:" 前缀的非空明文输入） */
int yw_plat_secret_unprotect(dm_in const char *pcEnc, dm_out char *pcPlainOut, dm_in size_t uCap);

/* 从系统钥匙串按 service + account 读取通用密码明文（macOS 走 Security.framework
 * SecItemCopyMatching；找到返 DM_SUCCESS，未找到返 DM_NOT_FOUND，权限/交互受阻返 DM_PERM，
 * 其他平台返 DM_NOT_FOUND；调用方用完须立刻 yw_plat_secure_zero 擦零） */
int yw_plat_secret_keychain_read(dm_in const char *pcService, dm_in const char *pcAccount,
                                 dm_out char *pcPlainOut, dm_in size_t uCap);

#ifdef __cplusplus
}
#endif

#endif /* YW_PLAT_SECRET_H */
