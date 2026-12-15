/**
 ******************************************************************************
 * @file    yw_asr_svc.h
 * @brief   单模型 Qwen3-ASR-0.6B-int8 语音识别、5 分钟子进程热池与热词上限契约。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_ASR_SVC_H
#define YW_ASR_SVC_H

#include <stddef.h>
#include <dm/type.h>
#include "yw_audio_cap.h"
#include "yw_manifest.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_ASR_MIN_DURATION_MS 300u
#define YW_ASR_TEXT_MAX 8192u
#define YW_ASR_HOTWORD_MAX_ITEMS 15u
#define YW_ASR_THREADS_MAX 16u
#define YW_ASR_QWEN3_DIR_NAME "qwen3-asr-0.6b-int8-yiwei"
#define YW_ASR_SENSEVOICE_DIR_NAME "sensevoice-small-yiwei"
#define YW_ASR_MANIFEST_MODEL_ID "qwen3-asr-0.6b-int8"

/* 本地离线单模型种类（单模型原则：同一时刻仅选型并加载一个离线模型） */
typedef enum yw_asr_local_model
{
  YW_ASR_LOCAL_NONE = 0,
  YW_ASR_LOCAL_QWEN3 = 1,
  YW_ASR_LOCAL_SENSEVOICE = 2
} yw_asr_local_model_et;

/* --voice-worker 启动参数（支持单模型选型、ONNX provider 与线程数配置） */
typedef struct yw_asr_worker_opt
{
  const char *pcModelDir;   /* 模型根目录 */
  const char *pcLocalModel; /* 本地单模型偏好（NULL/""/"auto" / "qwen3" / "sensevoice"） */
  const char *pcProvider;   /* ONNX provider（NULL/"" 默认 "cpu"，macOS 可选 "coreml"） */
  uint32 u32NumThreads;     /* 推理线程数（0=自动，1..16） */
} yw_asr_worker_opt_st;

/* 单次转写任务入参（pstOwnedPcm 所有权无条件移交 yw_asr_svc，无论成功/失败/队列满均由其释放） */
typedef struct yw_asr_job
{
  uint64 u64UtterID;          /* 语音代次编号 */
  yw_pcm_buf_st *pstOwnedPcm; /* 移交所有权的只读 PCM 缓冲 */
  const char *pcHotwords;     /* 拷贝入任务上下文的专名保护串（可为 NULL，硬限 <=15 词） */
  bool_t bPartial;            /* DM_TRUE 表示实时分片预览（跳过 VAD），DM_FALSE 表示定稿转写 */
} yw_asr_job_st;

/* 可选流式后端分块入参（供离线回归测试注入自定义流式假后端） */
typedef struct yw_asr_stream_chunk
{
  uint64 u64UtterID;            /* 语音代次编号 */
  yw_pcm_buf_st *pstOwnedChunk; /* 移交所有权的增量 PCM 分块（可为 NULL） */
  bool_t bFinal;                /* DM_TRUE 表示停录尾冲刷 */
} yw_asr_stream_chunk_st;

/* 异步转写或串行删模型完成回调（经 dm_async 在主线程触发） */
typedef void (*yw_asr_done_cb)(dm_in uint64 u64UtterID, dm_in int iErr, dm_in const char *pcRawText,
                               dm_io void *pvUser);

/* 可插拔 ASR 引擎后端（默认走 yiwei_d --voice-worker 热池子进程加载 Qwen3-ASR-0.6B-int8） */
typedef struct yw_asr_backend
{
  int (*pfLoad)(dm_in const yw_verified_model_st *pstVadModel,
                dm_in const yw_verified_model_st *pstAsrModel, dm_io void *pvBackendCtx,
                dm_out void **ppvEngineOut);
  int (*pfTranscribe)(dm_io void *pvEngine, dm_in const yw_pcm_buf_st *pstPcm,
                      dm_in const char *pcHotwords, dm_out char *pcTextOut, dm_in size_t uTextCap);
  void (*pfUnload)(dm_io void *pvEngine, dm_io void *pvBackendCtx);
  int (*pfStreamFeed)(dm_in const yw_asr_stream_chunk_st *pstChunk, dm_out char *pcTextOut,
                      dm_in size_t uTextCap, dm_io void *pvBackendCtx);
  void (*pfStreamReset)(dm_in uint64 u64UtterID, dm_io void *pvBackendCtx);
  void *pvBackendCtx;
} yw_asr_backend_st;

/* 串行 ASR 服务不透明句柄 */
typedef struct yw_asr_svc yw_asr_svc_t;

/* 创建专用单线程串行 ASR 服务（父进程零 ONNX 权重驻留，默认托管 --voice-worker 热池子进程） */
int yw_asr_svc_create(dm_io yw_manifest_t *pstManifest, dm_out yw_asr_svc_t **ppstOut);

/* 停止 ASR 线程、关闭并回收 --voice-worker 子进程与所有缓冲 */
void yw_asr_svc_destroy(dm_io yw_asr_svc_t *pstSvc);

/* 配置模型根目录（自动探测 <dir>/qwen3-asr-0.6b-int8-yiwei/ 或 sensevoice-small-yiwei/） */
int yw_asr_svc_set_model_dir(dm_io yw_asr_svc_t *pstSvc, dm_in const char *pcModelDir);

/* 配置可选本地单模型偏好、ONNX provider 与线程数（传 NULL/0 表示恢复默认） */
int yw_asr_svc_set_local_opt(dm_io yw_asr_svc_t *pstSvc, dm_in const char *pcLocalModel,
                             dm_in const char *pcProvider, dm_in uint32 u32NumThreads);

/* 配置远端 OpenAI 兼容 ASR 配置文件路径（支持按 mtime 热检测重载，传 NULL/空串禁用远端检测） */
int yw_asr_svc_set_remote_cfg_path(dm_io yw_asr_svc_t *pstSvc, dm_in const char *pcCfgPath);

/* YW_TEST_HOOK: 配置 --voice-worker 可执行文件路径（NULL 表示自动解析当前 yiwei_d 路径） */
int yw_asr_svc_set_worker_exe(dm_io yw_asr_svc_t *pstSvc, dm_in const char *pcExePath);

/* YW_TEST_HOOK: 查询当前驻留的 --voice-worker 子进程 PID（未拉起时输出 0） */
int yw_asr_svc_worker_pid(dm_in const yw_asr_svc_t *pstSvc, dm_out int64 *pi64PidOut);

/* YW_TEST_HOOK: 设置可插拔 ASR 引擎后端（传 NULL 恢复默认 --voice-worker Qwen3-ASR 热池） */
int yw_asr_svc_set_backend(dm_io yw_asr_svc_t *pstSvc, dm_in const yw_asr_backend_st *pstBackend);

/* 投递至专用单 ASR 线程严格串行执行，完成后经 dm_async 回主线程 */
int yw_asr_svc_prewarm_async(dm_io yw_asr_svc_t *pstSvc);
int yw_asr_svc_submit_async(dm_io yw_asr_svc_t *pstSvc, dm_in const yw_asr_job_st *pstJob,
                            dm_in yw_asr_done_cb pfOnDone, dm_io void *pvUser);
int yw_asr_svc_unload_async(dm_io yw_asr_svc_t *pstSvc);

/* M-02：串行安全卸载后删除指定模型，彻底消灭推理中途释放引发的 UAF */
int yw_asr_svc_on_model_delete_async(dm_io yw_asr_svc_t *pstSvc, dm_in const char *pcModelID,
                                     dm_in yw_asr_done_cb pfOnDone, dm_io void *pvUser);

/* 解绑并清空指定 pvUser 的在途完成回调，防止调用方先于 ASR 服务销毁时触发悬空回调 */
void yw_asr_svc_detach_user(dm_io yw_asr_svc_t *pstSvc, dm_in const void *pvUser);

/* 查询当前 ASR 热池或后端是否已驻留就绪（线程安全） */
bool_t yw_asr_svc_is_loaded(dm_in const yw_asr_svc_t *pstSvc);

/* 设置语音识别语种（0=自动, 1=中文, 2=英文） */
int yw_asr_svc_set_language(dm_io yw_asr_svc_t *pstSvc, dm_in uint8 u8VoiceLang);

/* YW_TEST_HOOK: 查询当前语音识别语种（0=自动, 1=中文, 2=英文） */
uint8 yw_asr_svc_language_get(dm_in const yw_asr_svc_t *pstSvc);

/* 查询是否注入了自定义流式后端（默认单模型 Qwen3-ASR 为 DM_FALSE） */
bool_t yw_asr_svc_has_streaming(dm_in const yw_asr_svc_t *pstSvc);

/* YW_TEST_HOOK: 清洗流式双语识别输出（去除 CJK 间多余空格并规范全大写英文单词） */
int yw_asr_clean_stream_text(dm_in const char *pcRaw, dm_out char *pcClean, dm_in size_t uCap);

/* 格式化并硬截断 Qwen3-ASR 热词串（ASCII 逗号分隔、去重、硬上限 <= 15 词） */
int yw_asr_format_qwen3_hotwords(dm_in const char *pcRaw, dm_out char *pcOut, dm_in size_t uCap,
                                 dm_out uint32 *pu32CountOut);

/* YW_TEST_HOOK: 探测并校验 <model_dir>/qwen3-asr-0.6b-int8-yiwei 必备模型文件 */
int yw_asr_resolve_qwen3_dir(dm_in const char *pcModelDir, dm_out char *pcDirOut,
                             dm_in size_t uCap);

/* YW_TEST_HOOK: 探测并校验 <model_dir>/sensevoice-small-yiwei 必备模型文件（优先 model.int8.onnx）
 */
int yw_asr_resolve_sensevoice_dir(dm_in const char *pcModelDir, dm_out char *pcDirOut,
                                  dm_in size_t uCap, dm_out char *pcModelFileOut,
                                  dm_in size_t uModelFileCap);

/* YW_TEST_HOOK: 按单模型契约选型本地模型（环境变量 YIWEI_LOCAL_MODEL > pcPrefModel > auto） */
int yw_asr_resolve_local_model(dm_in const char *pcModelDir, dm_in const char *pcPrefModel,
                               dm_out yw_asr_local_model_et *peKindOut, dm_out char *pcDirOut,
                               dm_in size_t uCap);

/* YW_TEST_HOOK: SenseVoice 语种映射（0=auto, 1=zh, 2=en） */
const char *yw_asr_sensevoice_lang_str(dm_in uint8 u8VoiceLang);

/* YW_TEST_HOOK: 解析本地推理 provider（环境变量 YIWEI_ASR_PROVIDER > pcPrefProvider > "cpu"） */
const char *yw_asr_resolve_provider(dm_in const char *pcPrefProvider);

/* YW_TEST_HOOK: 解析本地推理线程数（环境变量 YIWEI_ASR_THREADS > u32CfgThreads > 默认值） */
uint32 yw_asr_resolve_threads(dm_in uint32 u32CfgThreads);

/* 单二进制 --voice-worker 子进程主循环（按单模型契约加载 Qwen3-ASR 或 SenseVoice，父亡随亡） */
int yw_asr_worker_main(dm_in const char *pcModelDir);
int yw_asr_worker_main_ex(dm_in const yw_asr_worker_opt_st *pstOpt);

/* 异步流式分块喂入与重置（仅自定义流式假后端使用） */
int yw_asr_svc_stream_feed_async(dm_io yw_asr_svc_t *pstSvc,
                                 dm_in const yw_asr_stream_chunk_st *pstChunk,
                                 dm_in yw_asr_done_cb pfOnDone, dm_io void *pvUser);
int yw_asr_svc_stream_reset_async(dm_io yw_asr_svc_t *pstSvc, dm_in uint64 u64UtterID);

#ifdef __cplusplus
}
#endif

#endif /* YW_ASR_SVC_H */
