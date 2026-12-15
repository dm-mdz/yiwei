/**
 ******************************************************************************
 * @file    yw_updater.h
 * @brief   GitHub Releases 自动/手动检查、双槽 Ed25519 抗回放验签与排空移交契约（D-04/D-08/D-17）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_UPDATER_H
#define YW_UPDATER_H

#include <stddef.h>
#include <dm/type.h>
#include "../plat/yw_plat_http.h"
#include "../proto/yw_err.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_UPD_FIRST_DELAY_MS 60000u     /* 启动后 60s 首次检查 */
#define YW_UPD_INTERVAL_MS 43200000u     /* 每 12 小时自动检查（每日 1–2 次） */
#define YW_UPD_MANUAL_DEBOUNCE_MS 30000u /* 手动刷新最小间隔 30s（防 GitHub 403） */
#define YW_UPD_DRAIN_DEFAULT_MS 3000u    /* 默认优雅排空预算 3s */
#define YW_UPD_ED25519_PUB_LEN 32u       /* Ed25519 公钥长度 */
#define YW_UPD_ED25519_SIG_LEN 64u       /* Ed25519 签名长度 */
#define YW_UPD_SHA256_CHUNK (256u * 1024u)

/* 自动更新八态机 */
typedef enum yw_upd_state
{
  YW_UPD_IDLE = 0,           /* 空闲 */
  YW_UPD_CHECKING = 1,       /* 检查 GitHub Releases 与双槽 Ed25519 验签中 */
  YW_UPD_AVAILABLE = 2,      /* 发现更高已签名版本 */
  YW_UPD_DOWNLOADING = 3,    /* 后台下载安装包至 .part */
  YW_UPD_VERIFYING = 4,      /* 256KB 流式 SHA-256 核验安装包中 */
  YW_UPD_READY_TO_APPLY = 5, /* 全部验签通过，就绪待应用 */
  YW_UPD_DRAINING = 6,       /* 触发优雅排空 (75) 移交安装 */
  YW_UPD_ERROR = 7           /* 网络错/验签拒收/降级拦截 */
} yw_upd_state_et;

/* 自动更新公开状态快照 */
typedef struct yw_upd_info
{
  yw_upd_state_et eState;      /* 当前状态 */
  char acLocalVer[32];         /* 当前本地 SemVer */
  char acRemoteVer[32];        /* 已验签的远端 SemVer */
  char acNotes[2048];          /* 发布说明摘录 */
  char acVerifiedPkgPath[512]; /* 仅 READY_TO_APPLY 有效 */
  uint64 u64DoneBytes;         /* 已下载字节数 */
  uint64 u64TotalBytes;        /* 总字节数 */
  uint64 u64LastCheckUnix;     /* 上次检查 Unix 秒戳 */
  int32 i32ErrCode;            /* 最近错误码（0 表示无错） */
} yw_upd_info_st;

/* 状态变化主线程广播回调 */
typedef void (*yw_upd_state_cb)(dm_in const yw_upd_info_st *pstInfo, dm_io void *pvUser);

/* 优雅排空回调（驱动 daemon 以 DM_EXIT_RESTART=75 退出移交安装） */
typedef void (*yw_upd_drain_cb)(dm_in int iExitCode, dm_in uint32 u32DrainMs, dm_io void *pvUser);

/* 可插拔 HTTPS 传输器（默认走 yw_plat_http_get_ex / yw_plat_http_download，域名白名单仍强制执行）
 */
typedef struct yw_upd_http_ops
{
  int (*pfGet)(dm_in const yw_http_get_opt_st *pstOpt, dm_out uint8 *pu8RespOut,
               dm_in size_t uRespCap, dm_out yw_http_resp_meta_st *pstMetaOut, dm_io void *pvCtx);
  int (*pfDownload)(dm_in const yw_http_dl_opt_st *pstOpt, dm_io void *pvCtx);
  void *pvCtx;
} yw_upd_http_ops_st;

/* 自动更新服务装配参数 */
typedef struct yw_upd_opt
{
  const char *pcLocalVer;    /* 编译期注入当前 SemVer */
  const char *pcRepoSlug;    /* 固化 "owner/Yiwei_C"（防配置劫持） */
  const char *pcUpdateDir;   /* <UserData>/updates */
  yw_upd_state_cb pfOnState; /* 主线程状态广播回调 */
  yw_upd_drain_cb pfOnDrain; /* 触发优雅排空 yw_daemon_request_drain(75, 3000) */
  void *pvUser;              /* 回调透传上下文 */
} yw_upd_opt_st;

/* 自动更新服务不透明句柄 */
typedef struct yw_updater yw_updater_t;

/* 创建带专用后台更新线程的自动更新服务 */
int yw_updater_create(dm_in const yw_upd_opt_st *pstOpt, dm_out yw_updater_t **ppstOut);

/* 停止后台线程、关闭定时器并释放 YW_MEM_TAG_UPDATER 托管内存（允许 NULL） */
void yw_updater_destroy(dm_io yw_updater_t *pstUpd);

/* 启动 60s 首次 + 每 12h 零轮询自动检查定时器 */
int yw_updater_start_schedule(dm_io yw_updater_t *pstUpd);

/* 立即触发一次检查（bManual=DM_TRUE 时执行 30s 防抖并携带 ETag） */
int yw_updater_check_now(dm_io yw_updater_t *pstUpd, dm_in bool_t bManual);

/* 下载已发现的更高版本安装包至 .part 并完成 256KB SHA-256 核验 */
int yw_updater_download(dm_io yw_updater_t *pstUpd);

/* 取消在途下载并立即删除 .part 残片 */
int yw_updater_cancel(dm_io yw_updater_t *pstUpd);

/* 读取当前更新状态快照 */
int yw_updater_get_info(dm_in const yw_updater_t *pstUpd, dm_out yw_upd_info_st *pstOut);

/* 校验 READY_TO_APPLY 与路径安全后触发优雅排空（退出码 75） */
int yw_updater_prepare_apply(dm_io yw_updater_t *pstUpd);

/* YW_TEST_HOOK: 注入可插拔 HTTPS 传输器（传 NULL 恢复系统原生 yw_plat_http） */
int yw_updater_set_http_ops(dm_io yw_updater_t *pstUpd, dm_in const yw_upd_http_ops_st *pstOps);

/* YW_TEST_HOOK: 覆盖双槽 Ed25519 验签公钥（主槽 0 + 冷备轮换槽 1） */
int yw_updater_set_pubkeys(dm_io yw_updater_t *pstUpd,
                           dm_in const uint8 aau8PubKeys[2][YW_UPD_ED25519_PUB_LEN]);

/* YW_TEST_HOOK: 覆盖手动刷新防抖间隔毫秒（默认 30000ms） */
int yw_updater_set_debounce_ms(dm_io yw_updater_t *pstUpd, dm_in uint32 u32DebounceMs);

/* YW_TEST_HOOK: 严格解析并比较两个 SemVer (<X.Y.Z>)：*piCmpOut <0 / 0 / >0 */
int yw_updater_semver_cmp(dm_in const char *pcA, dm_in const char *pcB, dm_out int *piCmpOut);

/* YW_TEST_HOOK: 校验 URL 必须为 https:// 且命中 GitHub 官方 4 域名白名单 */
int yw_updater_check_url(dm_in const char *pcUrl);

/* YW_TEST_HOOK: 先双槽 Ed25519 验签 SHA256SUMS，再强解析首行 # version=<X.Y.Z> 至
 * pcVerOut(>=32B) */
int yw_updater_verify_sums(dm_in const uint8 aau8PubKeys[2][YW_UPD_ED25519_PUB_LEN],
                           dm_in const uint8 *pu8Sums, dm_in size_t uSumsLen,
                           dm_in const uint8 au8Sig[YW_UPD_ED25519_SIG_LEN], dm_out char *pcVerOut);

/* YW_TEST_HOOK: 对本地安装包以 256KB 分块计算 dm/sha256.h 摘要；任一字节不符立即 unlink 删除并返
 * YW_ERR_UPD_SIGNATURE */
int yw_updater_verify_pkg_sha256(dm_in const char *pcPkgPath, dm_in const char *pcExpectedHex);

#ifdef __cplusplus
}
#endif

#endif /* YW_UPDATER_H */
