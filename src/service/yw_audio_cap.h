/**
 ******************************************************************************
 * @file    yw_audio_cap.h
 * @brief   16kHz 单声道非阻塞音频采集、分段可重置 PCM
 * 缓冲（<=1.92MB）与长时长兜底契约（D-06/R-01）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_AUDIO_CAP_H
#define YW_AUDIO_CAP_H

#include <stddef.h>
#include <dm/type.h>
#include "../proto/yw_err.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_AUDIO_SAMPLE_RATE 16000u
#define YW_AUDIO_CHANNELS 1u
#define YW_AUDIO_SEG_MAX_SEC 60u
#define YW_AUDIO_WARN_SEC 1740u /* 29 分钟安全预警 */
#define YW_AUDIO_MAX_SEC 1800u  /* 30 分钟安全兜底上限（取消 60s 硬截断） */
#define YW_AUDIO_WARN_SAMPLES ((uint64)YW_AUDIO_SAMPLE_RATE * (uint64)YW_AUDIO_WARN_SEC)
#define YW_AUDIO_MAX_TOTAL_SAMPLES ((uint64)YW_AUDIO_SAMPLE_RATE * (uint64)YW_AUDIO_MAX_SEC)
/* 单段 PCM 缓冲硬上限 960000 样本 (16kHz x 60s <= 1.92 MB)，分段消费后原地清空绝不线性暴涨 */
#define YW_AUDIO_MAX_SAMPLES ((size_t)YW_AUDIO_SAMPLE_RATE * (size_t)YW_AUDIO_SEG_MAX_SEC)
#define YW_AUDIO_DEV_MAX 32u
#define YW_AUDIO_DEV_NAME_CAP 128u

/* 本机录音设备枚举条目 */
typedef struct yw_audio_dev_info
{
  char acName[YW_AUDIO_DEV_NAME_CAP]; /* UTF-8 硬件显示名 */
  bool_t bIsDefault;                  /* 是否为当前系统默认录音设备 */
} yw_audio_dev_info_st;

/* 独立堆分配 PCM 块（R-01：使用独立对齐指针而非柔性[1]数组，所有权经回调移交并由 yw_pcm_buf_free
 * 释放） */
typedef struct yw_pcm_buf
{
  uint64 u64UtterID;    /* 所属语音代次编号 */
  uint32 u32DurationMs; /* 实际采集时长（毫秒） */
  size_t uSampleCount;  /* 有效 16-bit PCM 样本数（0..YW_AUDIO_MAX_SAMPLES） */
  size_t uSampleCap;    /* 已分配样本容量 */
  int16 *pi16Samples;   /* YW_MEM_TAG_AUDIO 托管采样数据指针 */
} yw_pcm_buf_st;

/* 停录/满 60s 自动截停完成回调（在主线程经 dm_async 触发；pstOwnedBuf 所有权移交回调方） */
typedef void (*yw_audio_done_cb)(dm_in int iErr, dm_io yw_pcm_buf_st *pstOwnedBuf,
                                 dm_io void *pvUser);

/* 录音时长预警回调（满 55s 时在主线程触发，携带 YW_ERR_VOICE_TIME_WARN） */
typedef void (*yw_audio_warn_cb)(dm_in uint64 u64UtterID, dm_in int iWarnCode, dm_io void *pvUser);

/* 采集后端向采集器推送 16kHz 单声道 PCM 帧的内部入口回调 */
typedef void (*yw_audio_pcm_push_cb)(dm_in const int16 *pi16Samples, dm_in size_t uCount,
                                     dm_io void *pvSink);

/* 可插拔音频采集后端（默认对接 miniaudio；允许注入可控 16kHz 帧源用于无麦环境回归测试） */
typedef struct yw_audio_backend
{
  int (*pfOpen)(dm_in uint32 u32SampleRate, dm_in yw_audio_pcm_push_cb pfOnPcm, dm_io void *pvSink,
                dm_io void *pvBackendCtx, dm_out void **ppvDevOut);
  int (*pfStart)(dm_io void *pvDev);
  void (*pfStopClose)(dm_io void *pvDev);
  void *pvBackendCtx;
  /* 可选：停录进入短热保活（仅停止采集不销毁设备，返回 DM_SUCCESS 保留热句柄，失败则回退 pfStopClose） */
  int (*pfStopStandby)(dm_io void *pvDev);
  /* 可选：检查不断流保活句柄是否仍在运行（返回 DM_TRUE 可 0ms 复用，DM_FALSE 自动回退重开） */
  bool_t (*pfIsRunning)(dm_io void *pvDev);
} yw_audio_backend_st;

/* 55s 预警与 60s 硬截停自动收口事件钩子配置 */
typedef struct yw_audio_events
{
  yw_audio_warn_cb pfOnWarn;     /* 55s 触发 YW_ERR_VOICE_TIME_WARN */
  yw_audio_done_cb pfOnAutoStop; /* 60s 硬截停自动移交只读 PCM 所有权 */
  void *pvUser;                  /* 事件回调透传上下文 */
} yw_audio_events_st;

/* 音频采集器不透明句柄 */
typedef struct yw_audio_cap yw_audio_cap_t;

/* YW_TEST_HOOK: 分配独立托管 PCM 缓冲（uCapSamples <= YW_AUDIO_MAX_SAMPLES，配对 yw_pcm_buf_free
 * 释放） */
yw_pcm_buf_st *yw_pcm_buf_alloc(dm_in uint64 u64UtterID, dm_in size_t uCapSamples);

/* 释放 yw_pcm_buf_st 及其 pi16Samples（NULL 安全） */
void yw_pcm_buf_free(dm_io yw_pcm_buf_st *pstBuf);

/* 创建带专用音频控制线程的非阻塞采集器 */
int yw_audio_cap_create(dm_out yw_audio_cap_t **ppstOut);

/* 停止专用音频控制线程、清理在途缓冲并释放全部 YW_MEM_TAG_AUDIO 托管内存 */
void yw_audio_cap_destroy(dm_io yw_audio_cap_t *pstCap);

/* 枚举当前系统可用录音设备（线程安全；未启用 miniaudio 时返回 0 项） */
int yw_audio_cap_list_devices(dm_out yw_audio_dev_info_st *pastOut, dm_in uint32 u32Cap,
                              dm_out uint32 *pu32CountOut);

/* YW_TEST_HOOK: 纯逻辑设备名解析（优先精确匹配，其次前缀/子串匹配；未命中返 -1 表示回退系统默认）
 */
int yw_audio_cap_match_device(dm_in const yw_audio_dev_info_st *pastDevs, dm_in uint32 u32Count,
                              dm_in const char *pcPreferredName);

/* 设置优先麦克风设备名（NULL 或空串表示自动跟随系统默认；热拔掉或打开失败自动无感回退系统默认） */
int yw_audio_cap_set_device(dm_io yw_audio_cap_t *pstCap, dm_in const char *pcDeviceName);

/* YW_TEST_HOOK: 读取当前配置的优先麦克风设备名（空串表示自动跟随系统默认） */
void yw_audio_cap_device_get(dm_in const yw_audio_cap_t *pstCap, dm_out char *pcOut,
                             dm_in size_t uCap);

/* YW_TEST_HOOK: 配置停录后设备短热保活毫秒数（默认 15000ms，0 表示停录立即释放设备） */
int yw_audio_cap_set_standby_ms(dm_io yw_audio_cap_t *pstCap, dm_in uint32 u32StandbyMs);

/* YW_TEST_HOOK: 配置慢启设备判定阈值与不断流保活毫秒数（默认 >150ms 判定慢启、保活 120000ms） */
int yw_audio_cap_set_slow_standby_opt(dm_io yw_audio_cap_t *pstCap, dm_in uint32 u32SlowThreshMs,
                                      dm_in uint32 u32SlowStandbyMs);

/* YW_TEST_HOOK: 注册自定义采集后端（传 NULL 恢复默认后端；仅空闲态可切换） */
int yw_audio_cap_set_backend(dm_io yw_audio_cap_t *pstCap,
                             dm_in const yw_audio_backend_st *pstBackend);

/* 注册 55s 预警与 60s 自动截停主线程事件回调 */
int yw_audio_cap_set_events(dm_io yw_audio_cap_t *pstCap,
                            dm_in const yw_audio_events_st *pstEvents);

/* 投递异步开麦命令至专用音频控制线程（0ms 返回，绝不阻塞主循环） */
int yw_audio_cap_start_async(dm_io yw_audio_cap_t *pstCap, dm_in uint64 u64UtterID);

/* 投递异步停录命令至专用音频控制线程，完成后经 dm_async 将 PCM 所有权移交 pfOnDone */
int yw_audio_cap_stop_async(dm_io yw_audio_cap_t *pstCap, dm_in uint64 u64UtterID,
                            dm_in yw_audio_done_cb pfOnDone, dm_io void *pvUser);

/* 投递异步取消命令至专用音频控制线程并安全丢弃当前录音缓冲（u64UtterID==0 通配当前活动录音） */
int yw_audio_cap_cancel_async(dm_io yw_audio_cap_t *pstCap, dm_in uint64 u64UtterID);

/* 解绑并清空指定 pvUser 的事件与在途回调，防止调用方先于采集器销毁时产生悬空回调（UAF） */
void yw_audio_cap_detach_user(dm_io yw_audio_cap_t *pstCap, dm_in const void *pvUser);

/* 读取当前实时音频电平（0..100，线程安全无阻塞） */
uint8 yw_audio_cap_level_get(dm_in const yw_audio_cap_t *pstCap);

/* 读取本轮采集期间观测到的峰值音频电平（0..100，防极短低声落在 33ms 轮询间隙被误判空录） */
uint8 yw_audio_cap_peak_level_get(dm_in const yw_audio_cap_t *pstCap);

/* 录音中按样本偏移切片（puStartSample 入参为起始偏移，成功时推进为切片终点偏移；无新样本返
 * DM_NOT_FOUND） */
int yw_audio_cap_slice_pcm(dm_io yw_audio_cap_t *pstCap, dm_in uint64 u64UtterID,
                           dm_io size_t *puStartSample, dm_in size_t uMaxSamples,
                           dm_out yw_pcm_buf_st **ppstSliceOut);

/* 带尾部重叠保留的分段弹出参数（满足单模型长语音防边界丢字） */
typedef struct yw_audio_drain_opt
{
  uint64 u64UtterID;       /* 语音代次编号 */
  size_t uMinSamples;      /* 低于该样本数返回 DM_NOT_FOUND */
  size_t uMaxSamples;      /* 单次最多弹出样本数（0=不限） */
  size_t uKeepTailSamples; /* 弹出后保留在缓冲头部的尾部重叠样本数（防跨段丢字） */
} yw_audio_drain_opt_st;

/* 录音中原子弹出缓冲头部已采集 PCM 并原地缩容（不断麦，单段内存严格 <= 1.92 MB） */
int yw_audio_cap_drain_pcm(dm_io yw_audio_cap_t *pstCap, dm_in uint64 u64UtterID,
                           dm_in size_t uMinSamples, dm_in size_t uMaxSamples,
                           dm_out yw_pcm_buf_st **ppstChunkOut);

/* 录音中原子弹出当前段 PCM 并可选保留尾部重叠样本（用于 1.2s 停顿切段 / 22s 强制切段防丢字） */
int yw_audio_cap_drain_opt(dm_io yw_audio_cap_t *pstCap, dm_in const yw_audio_drain_opt_st *pstOpt,
                           dm_out yw_pcm_buf_st **ppstChunkOut);

/* 清空当前分段 PCM 缓冲（不断麦、不重置会话总采样统计） */
int yw_audio_cap_reset_pcm(dm_io yw_audio_cap_t *pstCap, dm_in uint64 u64UtterID);

/* 裁剪静音空窗期前导 PCM，仅保留尾部 uKeepTailSamples 预卷（<=阈值时 O(1) 无操作） */
int yw_audio_cap_trim_leading_pcm(dm_io yw_audio_cap_t *pstCap, dm_in uint64 u64UtterID,
                                  dm_in size_t uKeepTailSamples);

#ifdef __cplusplus
}
#endif

#endif /* YW_AUDIO_CAP_H */
