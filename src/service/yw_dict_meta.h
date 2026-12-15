/**
 ******************************************************************************
 * @file    yw_dict_meta.h
 * @brief   显式词库模式元数据持久化契约（替代旧版 st_size > 5MB 猜测）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_DICT_META_H
#define YW_DICT_META_H

#include <dm/type.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_DICT_COMPACT_VOCAB_DEFAULT 65000u

/* 词库模式枚举（显式元数据，绝不靠文件大小猜测） */
typedef enum yw_dict_kind
{
  YW_DICT_COMPACT = 1, /* 内置 Apache-2.0 6.5 万词（自动开启整句重排） */
  YW_DICT_LARGE = 2    /* 用户自取大词库（自动关闭整句重排） */
} yw_dict_kind_et;

/* 词库元数据结构体 */
typedef struct yw_dict_meta
{
  yw_dict_kind_et eKind;  /* 词库类型 */
  uint32 u32VocabApprox;  /* 近似词条数 */
  uint64 u64DeployedAt;   /* 部署 Unix 秒戳 */
  char acSchemaID[32];    /* Rime 方案 ID（默认 "yiwei"） */
  char acUserDict[32];    /* 个人词库名（恒为 "pinyin_simp"） */
  char acFingerprint[65]; /* 词库 SHA-256 十六进制指纹（可选） */
} yw_dict_meta_st;

/* 初始化默认紧凑词库元数据 */
void yw_dict_meta_init_default(dm_out yw_dict_meta_st *pstOut);

/* 从 dict_meta.json 加载元数据（缺失或损坏时安全回落 YW_DICT_COMPACT） */
int yw_dict_meta_load(dm_in const char *pcPath, dm_out yw_dict_meta_st *pstOut);

/* 原子落盘 dict_meta.json */
int yw_dict_meta_save(dm_in const char *pcPath, dm_in const yw_dict_meta_st *pstMeta);

#ifdef __cplusplus
}
#endif

#endif /* YW_DICT_META_H */
