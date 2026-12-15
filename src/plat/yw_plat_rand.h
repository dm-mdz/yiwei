/**
 ******************************************************************************
 * @file    yw_plat_rand.h
 * @brief   跨平台密码学安全随机数 (CSPRNG) 与防优化擦零原语（零 OS 头泄露）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_PLAT_RAND_H
#define YW_PLAT_RAND_H

#include <stddef.h>
#include <dm/type.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_PLAT_TOKEN_BYTES 32u   /* 256-bit 随机令牌字节长度 */
#define YW_PLAT_TOKEN_HEX_BUF 65u /* 64 hex 字符 + NUL */

/* 防编译器死存储消除 (DSE) 的安全擦零原语 */
void yw_plat_secure_zero(dm_io void *pvBuf, dm_in size_t uLen);

/* 生成指定长度的密码学安全随机字节 */
int yw_plat_rand_bytes(dm_out uint8 *pu8Out, dm_in size_t uLen);

/* YW_TEST_HOOK: 生成 256-bit (64 字符小写十六进制 + NUL) 随机令牌，内部自动擦零原始字节 */
int yw_plat_rand_token_hex(dm_out char *pcHexOut, dm_in size_t uCap);

#ifdef __cplusplus
}
#endif

#endif /* YW_PLAT_RAND_H */
