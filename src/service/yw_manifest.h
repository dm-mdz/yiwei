/**
 ******************************************************************************
 * @file    yw_manifest.h
 * @brief   多文件模型固化清单、12 域名白名单后台下载与 dm/sha256.h 强制验签拒载契约（D-09）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_MANIFEST_H
#define YW_MANIFEST_H

#include <stddef.h>
#include <dm/type.h>
#include "../plat/yw_plat_http.h"
#include "../proto/yw_err.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_SHA256_CHUNK_SIZE (256u * 1024u)
#define YW_MODEL_MAX_FILES 4u
#define YW_MODEL_MAX_MIRRORS 3u
#define YW_MODEL_CATALOG_MAX 16u

/* 模型生命周期状态 */
typedef enum yw_model_state
{
  YW_MODEL_NONE = 0,        /* 未下载 */
  YW_MODEL_DOWNLOADING = 1, /* 后台下载中 */
  YW_MODEL_VERIFYING = 2,   /* 256KB 流式 SHA-256 验签中 */
  YW_MODEL_STANDBY = 3,     /* 已验签就绪（未驻留内存） */
  YW_MODEL_LOADED = 4,      /* 已加载至推理引擎 */
  YW_MODEL_TAMPERED = 5     /* 验签或格式不符，已自毁删文件拒载 */
} yw_model_state_et;

/* 单个模型文件清单元数据 */
typedef struct yw_model_file
{
  char acFileName[96];     /* 文件名（仅白名单 .onnx / .gguf / 清单 tokens.txt） */
  char acSha256Hex[65];    /* 固化 64 位小写十六进制 SHA-256 摘要 */
  uint64 u64ExpectedBytes; /* 固化精确文件字节数 */
} yw_model_file_st;

/* 单个模型公开状态快照 */
typedef struct yw_model_info
{
  uint64 u64TotalBytes;                          /* 全部文件总字节数 */
  uint64 u64DoneBytes;                           /* 已下载或已就绪字节数 */
  yw_model_file_st astFiles[YW_MODEL_MAX_FILES]; /* 多文件清单数组 */
  yw_model_state_et eState;                      /* 当前模型状态 */
  uint8 u8FileCount;                             /* 文件数（1..YW_MODEL_MAX_FILES） */
  char acModelID[64];                            /* 模型唯一 ID */
  char acOrgWhitelist[64];                       /* 官方组织白名单 */
} yw_model_info_st;

/* 单个文件完整规格（含多镜像官方源 URL，供自定义清单构造） */
typedef struct yw_model_file_spec
{
  yw_model_file_st stFile;                       /* 文件名、SHA-256 与预期字节数 */
  uint8 u8MirrorCount;                           /* 官方镜像数量（1..YW_MODEL_MAX_MIRRORS） */
  char aacMirrorUrls[YW_MODEL_MAX_MIRRORS][512]; /* 必须命中 12 域名官方源白名单 */
} yw_model_file_spec_st;

/* 模型完整规格条目 */
typedef struct yw_model_spec
{
  char acModelID[64];
  char acOrgWhitelist[64];
  uint8 u8FileCount;
  yw_model_file_spec_st astFiles[YW_MODEL_MAX_FILES];
} yw_model_spec_st;

/* 已验签文件身份凭证（供加载交接前二次 TOCTOU 核对） */
typedef struct yw_verified_file
{
  char acFullPath[512]; /* UTF-8 绝对路径 */
  uint64 u64Dev;        /* 设备/卷标识 */
  uint64 u64Ino;        /* inode / Windows 文件索引 */
  uint64 u64Size;       /* 验签后精确字节数 */
} yw_verified_file_st;

/* 多文件模型整体已验签结果 */
typedef struct yw_verified_model
{
  uint8 u8FileCount;                                /* 已验签文件数 */
  yw_verified_file_st astFiles[YW_MODEL_MAX_FILES]; /* 逐文件身份凭证 */
} yw_verified_model_st;

/* 下载进度与状态变化回调（经 dm_async 在主线程触发） */
typedef void (*yw_model_prog_cb)(dm_in const yw_model_info_st *pstInfo, dm_io void *pvUser);

/* 异步人工重校验完成回调（经 dm_async 在主线程触发） */
typedef void (*yw_model_verify_cb)(dm_in const char *pcModelID, dm_in int iErr,
                                   dm_in yw_model_state_et eState, dm_io void *pvUser);

/* 可插拔下载传输函数（默认直连 yw_plat_http_download） */
typedef int (*yw_manifest_dl_fn)(dm_in const yw_http_dl_opt_st *pstOpt, dm_io void *pvCtx);

/* 模型安全清单管理器不透明句柄 */
typedef struct yw_manifest yw_manifest_t;

/* YW_TEST_HOOK: 校验模型文件名格式白名单（硬拒 .pt/.pth/.bin/.pkl/.ckpt、路径穿越与末尾点/空白）
 */
int yw_manifest_check_filename(dm_in const char *pcFileName);

/* YW_TEST_HOOK: 校验下载 URL 必须为 https:// 且命中 12 域名官方源 + CDN 白名单 */
int yw_manifest_check_url(dm_in const char *pcUrl);

/* YW_TEST_HOOK: 交接加载前二次核对 (u64Dev, u64Ino, u64Size) 未被磁盘 TOCTOU 掉包 */
int yw_manifest_check_file_unchanged(dm_in const yw_verified_file_st *pstFile);

/* 创建内置 4 模型固化清单管理器 */
int yw_manifest_create(dm_in const char *pcModelDir, dm_out yw_manifest_t **ppstOut);

/* YW_TEST_HOOK: 使用显式固化规格列表创建清单管理器（仍全量执行 5 重安全闸门，零跳过开关） */
int yw_manifest_create_with_specs(dm_in const char *pcModelDir,
                                  dm_in const yw_model_spec_st *pastSpecs, dm_in uint32 u32SpecCnt,
                                  dm_out yw_manifest_t **ppstOut);

/* 停止后台下载线程并释放全部 YW_MEM_TAG_MANIFEST 托管内存 */
void yw_manifest_destroy(dm_io yw_manifest_t *pstMf);

/* 修改模型根目录（存在在途下载时返回 DM_BUSY） */
int yw_manifest_set_dir(dm_io yw_manifest_t *pstMf, dm_in const char *pcModelDir);

/* YW_TEST_HOOK: 注入可插拔下载传输器（传 NULL 恢复默认 yw_plat_http_download） */
int yw_manifest_set_downloader(dm_io yw_manifest_t *pstMf, dm_in yw_manifest_dl_fn pfDl,
                               dm_io void *pvCtx);

/* 查询清单全部模型状态快照 */
int yw_manifest_list(dm_in const yw_manifest_t *pstMf, dm_out yw_model_info_st *pastOut,
                     dm_in uint32 u32Max, dm_out uint32 *pu32CountOut);

/* 投递至专用后台下载验签线程：预检 1.2x 空间 + 12 域名白名单 + .part 验签后原子重命名 */
int yw_manifest_download_async(dm_io yw_manifest_t *pstMf, dm_in const char *pcModelID,
                               dm_in uint8 u8MirrorIdx, dm_in yw_model_prog_cb pfProg,
                               dm_io void *pvUser);

/* 取消在途模型下载并自动清理 .part 残片 */
int yw_manifest_cancel(dm_io yw_manifest_t *pstMf, dm_in const char *pcModelID);

/* 删除指定模型本地文件及残留 .part */
int yw_manifest_delete(dm_io yw_manifest_t *pstMf, dm_in const char *pcModelID);

/* 全仓唯一加载前置验签接口：逐文件 O_NOFOLLOW + 魔数 + 256KB dm/sha256，失败即 unlink 拒载 */
int yw_manifest_verify_model(dm_io yw_manifest_t *pstMf, dm_in const char *pcModelID,
                             dm_out yw_verified_model_st *pstVerifiedOut);

/* 投递至后台工作线程异步执行完整流式 SHA-256 验签，完成后经 dm_async 回调主线程（不阻塞主循环） */
int yw_manifest_verify_async(dm_io yw_manifest_t *pstMf, dm_in const char *pcModelID,
                             dm_in yw_model_verify_cb pfOnDone, dm_io void *pvUser);

/* 更新模型加载态标记（供 ASR/LLM 引擎同步 STANDBY <-> LOADED） */
int yw_manifest_set_loaded(dm_io yw_manifest_t *pstMf, dm_in const char *pcModelID,
                           dm_in bool_t bLoaded);

/* 查询当前模型根目录路径（线程安全拷贝） */
int yw_manifest_dir_get(dm_in const yw_manifest_t *pstMf, dm_out char *pcOut, dm_in size_t uCap);

/* 查询最近一次后台下载验签的终止错误码 */
int yw_manifest_last_download_err(dm_in const yw_manifest_t *pstMf);

#ifdef __cplusplus
}
#endif

#endif /* YW_MANIFEST_H */
