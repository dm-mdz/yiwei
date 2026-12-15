/**
 ******************************************************************************
 * @file    yw_voice_pipe.h
 * @brief   单模型语音状态机、长时长分段不断麦、120s 连续静音自动停麦与空闲卸载契约。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_VOICE_PIPE_H
#define YW_VOICE_PIPE_H

#include <dm/type.h>
#include "../proto/yw_err.h"
#include "yw_asr_svc.h"
#include "yw_audio_cap.h"
#include "yw_cfg.h"
#include "yw_hotword.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_VOICE_MIN_MS 300u               /* <0.3s 短路判空 */
#define YW_VOICE_WARN_SEC 1740u            /* 29 分钟安全预警 YW_ERR_VOICE_TIME_WARN */
#define YW_VOICE_MAX_SEC 1800u             /* 30 分钟安全兜底上限（取消 60s 硬截断） */
#define YW_VOICE_SILENCE_STOP_MS 120000u   /* 忘关麦连续 120s (2 分钟) 无有效语音自动收麦 */
#define YW_VOICE_PREVIEW_MS 1200u          /* 单模型录音期每 ~1.19s (36 ticks) 非阻塞预览刷新 */
#define YW_VOICE_SEG_PAUSE_MS 890u         /* 录音期短段(<3s)静音停顿定稿阈值 (~0.89s / 27 ticks) */
#define YW_VOICE_SEG_PAUSE_LONG_MS 760u    /* 录音期中长段(>=3s)静音停顿定稿阈值 (~0.76s / 23 ticks) */
#define YW_VOICE_SEG_MAX_MS 22000u         /* 单段上限 22s 强制切段（严守 Qwen3-ASR 512 窗口） */
#define YW_VOICE_SEG_OVERLAP_SAMPLES 5600u /* 22s 强制切段保留 0.35s 重叠缓冲防跨段丢字 */
#define YW_VOICE_SEG_TAIL_SAMPLES 1600u    /* 静音切段保留 0.10s 短尾防末字截断 */
#define YW_VOICE_AUTO_SEG_PAUSE_MS 1500u   /* 自定义流式后端停顿自动分段阈值 */
#define YW_VOICE_AUTO_SEG_MAX_MS 25000u    /* 自定义流式后端单段最长阈值 */

/* 语音单模型状态机（保留稳定线号：0/1/2/5） */
typedef enum yw_voice_state
{
  YW_VST_IDLE = 0, /* 空闲 */
  YW_VST_REC = 1,  /* 录音中 */
  YW_VST_ASR = 2,  /* 本地转写中 */
  YW_VST_ERROR = 5 /* 异常终态通知（状态机随即归位 IDLE） */
} yw_voice_state_et;

/* 语音状态广播事件（交 yw_sc_voice 编码广播 YW_TOPIC_VOICE_STATE） */
typedef struct yw_voice_ev
{
  uint64 u64UtteranceID;    /* 语音代次编号 */
  uint32 u32SegSeq;         /* 本句单调分段序号（0=非落字事件，1..N=非空 pcFinalText 递增） */
  yw_voice_state_et eState; /* 当前状态 */
  uint8 u8Level0_100;       /* 音频电平 0..100 */
  int32 i32WarnCode;        /* 预警或错误码（0 表示无） */
  const char *pcRawPreview; /* 录音期实时预览文本（可为 NULL） */
  const char *pcFinalText;  /* 终态上屏文本（仅完成上屏有效，可为 NULL） */
} yw_voice_ev_st;

/* 语音事件主线程回调 */
typedef void (*yw_voice_ev_cb)(dm_in const yw_voice_ev_st *pstEv, dm_io void *pvUser);

/* 语音管线不透明句柄 */
typedef struct yw_voice_pipe yw_voice_pipe_t;

/* 语音管线装配参数（服务指针均为借用，由调用方统一管理生命周期） */
typedef struct yw_voice_pipe_opt
{
  yw_audio_cap_t *pstAudio; /* 借用：非阻塞音频采集服务 */
  yw_asr_svc_t *pstAsr;     /* 借用：串行 ASR 服务 */
  yw_hotword_t *pstHotword; /* 借用：专名保护表（可为 NULL） */
  bool_t bVoiceEnabled;     /* 初始语音开关（DM_FALSE 时启动返 DM_PERM） */
  uint16 u16IdleUnloadMin;  /* 空闲卸载分钟数（默认 5，范围 1..30） */
  uint32 u32SilenceStopMs;  /* 忘关麦连续静音自动收麦毫秒（0 使用默认 120000ms） */
  yw_voice_ev_cb pfOnEv;    /* 主线程状态回调 */
  void *pvUser;             /* 回调透传上下文 */
} yw_voice_pipe_opt_st;

/* 创建语音管线编排器 */
int yw_voice_pipe_create(dm_in const yw_voice_pipe_opt_st *pstOpt,
                         dm_out yw_voice_pipe_t **ppstOut);

/* 销毁语音管线（取消在途、关闭定时器并释放 YW_MEM_TAG_VOICE 托管内存，允许 NULL） */
void yw_voice_pipe_destroy(dm_io yw_voice_pipe_t *pstPipe);

/* 更新指定会话是否处于密码框/安全输入态（供 FOCUS_CHANGED 联动） */
void yw_voice_pipe_set_session_secure(dm_io yw_voice_pipe_t *pstPipe, dm_in uint64 u64SessionID,
                                      dm_in bool_t bSecure);

/* YW_TEST_HOOK: 启动录音（使用已记录会话安全态；密码框返回 YW_ERR_SECURE_FIELD） */
int yw_voice_pipe_start(dm_io yw_voice_pipe_t *pstPipe, dm_in uint64 u64SessionID,
                        dm_in uint8 u8TriggerMode, dm_out uint64 *pu64UtterIDOut);

/* 启动录音并显式校验密码框标志（bSecureField=DM_TRUE 立返 YW_ERR_SECURE_FIELD） */
int yw_voice_pipe_start_checked(dm_io yw_voice_pipe_t *pstPipe, dm_in uint64 u64SessionID,
                                dm_in uint8 u8TriggerMode, dm_in bool_t bSecureField,
                                dm_out uint64 *pu64UtterIDOut);

/* 设置本次语音会话临时上下文热词（不持久化、说完即忘，合并用户热词后总计硬限 <= 15 词） */
void yw_voice_pipe_set_ephemeral_hotwords(dm_io yw_voice_pipe_t *pstPipe,
                                          dm_in const char *pcHotwords);

/* 结束录音并推进至本地语音转写直出原文 */
int yw_voice_pipe_stop(dm_io yw_voice_pipe_t *pstPipe, dm_in uint64 u64UtterID);

/* 取消当前录音/转写并递增代次栅栏丢弃迟到回调 */
int yw_voice_pipe_cancel(dm_io yw_voice_pipe_t *pstPipe, dm_in uint64 u64UtterID);

/* 动态更新语音总开关 */
void yw_voice_pipe_set_enabled(dm_io yw_voice_pipe_t *pstPipe, dm_in bool_t bEnabled);

/* 动态更新空闲卸载分钟数 */
void yw_voice_pipe_set_idle_min(dm_io yw_voice_pipe_t *pstPipe, dm_in uint16 u16IdleMin);

/* YW_TEST_HOOK: 动态更新空闲卸载毫秒数（0 表示禁用空闲卸载；供精细控制与离线回归测试） */
int yw_voice_pipe_set_idle_unload_ms(dm_io yw_voice_pipe_t *pstPipe, dm_in uint32 u32IdleMs);

/* 查询当前语音状态机状态 */
yw_voice_state_et yw_voice_pipe_state_get(dm_in const yw_voice_pipe_t *pstPipe);

/* YW_TEST_HOOK: 查询当前活跃语音会话 ID（处于 REC/ASR 时返回活跃会话 ID，否则返回 0） */
uint64 yw_voice_pipe_active_session_get(dm_in const yw_voice_pipe_t *pstPipe);

/* YW_TEST_HOOK: 精确统计 UTF-8 文本对应的 UTF-16 码元数（含代理对）与 Unicode 码点数 */
void yw_voice_pipe_count_text(dm_in const char *pcUtf8, dm_out uint32 *pu32Utf16Out,
                              dm_out uint32 *pu32CpOut);

/* YW_TEST_HOOK:
 * 确定性口语分点换行规整（单段内与跨分段状态连续：第一/第二/首先/其次/1./2.，绝不误伤第一名/第二天）
 */
int yw_voice_pipe_format_list_newlines(dm_in const char *pcIn, dm_io bool_t *pbInList,
                                       dm_io uint8 *pu8LastOrd, dm_out char *pcOut,
                                       dm_in size_t uCap);

/* YW_TEST_HOOK: 推进单步 33ms 原始分段状态机（停用真实壁钟定时器，供单测确定性验证阈值与并发态） */
void yw_voice_pipe_debug_tick_raw(dm_io yw_voice_pipe_t *pstPipe, dm_in uint8 u8Lvl);

#ifdef __cplusplus
}
#endif

#endif /* YW_VOICE_PIPE_H */
