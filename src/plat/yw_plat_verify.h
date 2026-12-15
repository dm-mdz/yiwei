/**
 ******************************************************************************
 * @file    yw_plat_verify.h
 * @brief   跨平台防 TOCTOU 单 fd SHA-256 文件校验与可执行二进制代码签名核验抽象。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_PLAT_VERIFY_H
#define YW_PLAT_VERIFY_H

#include <dm/type.h>
#include "yw_plat_path.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_PLAT_FILE_HEAD_MAX 64u /* 单 fd 安全校验头部魔数采样字节数上限 */

/* 单 fd 安全校验与流式 SHA-256 输出快照（零 check-then-open TOCTOU 闭环） */
typedef struct yw_plat_file_hash_res
{
  yw_plat_file_id_st stId;              /* fstat 闭环文件身份 (dev, ino, size) */
  uint64 u64ReadBytes;                  /* 单 fd 实际流式读取的总字节数 */
  uint8 au8Head[YW_PLAT_FILE_HEAD_MAX]; /* 文件前最多 64 字节（供魔数与反 Pickle 校验） */
  size_t uHeadLen;                      /* 实际采样到的头部字节数（0..64） */
  char acSha256Hex[65];                 /* 小写 64 字符 SHA-256 十六进制摘要 */
} yw_plat_file_hash_res_st;

/* 单 fd O_NOFOLLOW 安全校验 + 256KB 流式 SHA-256 + 头部魔数采集（零 check-then-open TOCTOU） */
int yw_plat_proc_hash_file_safe(dm_in const char *pcPath, dm_out yw_plat_file_hash_res_st *pstRes);

/* 单 fd 安全校验（O_NOFOLLOW + 非全局可写父目录）并 256KB 流式计算 SHA-256，防 TOCTOU */
int yw_plat_proc_sha256_file_safe(dm_in const char *pcPath, dm_out yw_plat_file_id_st *pstIdOut,
                                  dm_out char acHexOut[65]);

/* 校验托管二进制（D-18）：O_NOFOLLOW + 非全局可写父目录 + 期望 SHA-256 或平台代码签名核验 */
int yw_plat_proc_verify_binary(dm_in const char *pcBinPath, dm_in const char *pcExpectedSha256Hex);

#ifdef __cplusplus
}
#endif

#endif /* YW_PLAT_VERIFY_H */
