/**
 ******************************************************************************
 * @file    yw_cfg.h
 * @brief   一苇全局配置持久化、12B 自定义语音热键校验与业务内存标签定义。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_CFG_H
#define YW_CFG_H

#include <stddef.h>
#include <dm/type.h>
#include "../proto/yw_err.h"
#include "yw_hotkey.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* ==================== 业务内存标签段（401..449，供 dm_malloc_tag 统计） ==================== */
#define YW_MEM_TAG_IME_STATE 401
#define YW_MEM_TAG_RIME 402
#define YW_MEM_TAG_FIX 403
#define YW_MEM_TAG_RERANK 404
#define YW_MEM_TAG_CAND 405
#define YW_MEM_TAG_CFG 406
#define YW_MEM_TAG_PLAT 407
#define YW_MEM_TAG_DAEMON 408
#define YW_MEM_TAG_AUDIO 420
#define YW_MEM_TAG_ASR 421
#define YW_MEM_TAG_HOTWORD 423
#define YW_MEM_TAG_MANIFEST 424
#define YW_MEM_TAG_VOICE 425
#define YW_MEM_TAG_UPDATER 440
#define YW_MEM_TAG_P2 445

#define YW_CFG_IDLE_MIN_LOW 1u
#define YW_CFG_IDLE_MIN_HIGH 30u
#define YW_CFG_IDLE_MIN_DEFAULT 5u
#define YW_CFG_ASR_THREADS_MAX 16u

#define YW_CFG_SHARE_PORT_MIN 1024u
#define YW_CFG_SHARE_PORT_MAX 65535u
#define YW_CFG_SHARE_PORT_DEFAULT 47800u
#define YW_CFG_CAP_HOTKEY_DEFAULT "shift+ctrl+a"

/* 语音识别语种（0=中英自动，1=仅中文，2=仅英文） */
#define YW_VOICE_LANG_AUTO 0u
#define YW_VOICE_LANG_ZH 1u
#define YW_VOICE_LANG_EN 2u

/* 一苇全局配置结构体（0600 权限原子落盘） */
typedef struct yw_cfg
{
  uint32 u32Version;            /* 配置单调版本号 */
  uint8 u8InitLang;             /* 初始语言：1=ZH（默认），2=EN */
  uint8 u8VoiceLang;            /* 语音识别语种：0=自动（默认），1=中文，2=英文 */
  yw_hotkey_st stVoiceHotkey;   /* 自定义语音热键 */
  uint16 u16IdleUnloadMin;      /* 空闲卸载分钟数（1..30，默认 5） */
  bool_t bVoiceEnabled;         /* 语音总开关（默认 DM_TRUE） */
  bool_t bVoiceFloatBtn;        /* 桌面悬浮语音小钮开关（默认 DM_TRUE） */
  char acVoiceMicDevice[128];   /* 麦克风输入源名称（空串=自动跟随系统默认） */
  char acModelDir[512];         /* 本地模型存储目录 */
  char acAsrModel[64];          /* 可选本地单模型偏好（空/"auto"=优先Qwen3后SenseVoice） */
  char acAsrProvider[32];       /* 可选本地推理 provider（空=cpu；macOS 可选 coreml） */
  uint16 u16AsrThreads;         /* 可选本地推理线程数（0=自动；1..16） */
  uint64 u64LastUpdateCheckSec; /* 上次自动更新检查 Unix 秒戳 */

  /* P2 跨机互联配置（不含私钥与 group_secret，密钥由 yiwei_share_d 独立 0600 文件管理） */
  bool_t bShareEnabled;     /* 局域网互联总开关（默认 DM_FALSE；关闭时 0 进程） */
  bool_t bShareKmEnabled;   /* 键鼠跨屏控制子开关（默认 DM_TRUE） */
  bool_t bShareTakeBack;    /* 鼠标被控切回开关（默认 DM_TRUE） */
  bool_t bShareEdgeGuard;   /* 边缘防误触开关（80ms + 四角 24px 死区，默认 DM_TRUE） */
  char acShareRecvDir[512]; /* 文件接收目录（空串表示采用系统默认下载目录） */
  uint16 u16SharePort;      /* 互联 TCP/UDP 端口（1024..65535，默认 47800） */

  /* P2 截图配置 */
  bool_t bCapEnabled;     /* 截图功能开关（默认 DM_TRUE） */
  char acCapHotkey[64];   /* 截图快捷键串（默认 "shift+ctrl+a"，须含 ctrl/alt/cmd） */
  char acCapSaveDir[512]; /* 截图保存目录（空串表示采用系统默认桌面目录） */

  /* P2 系统辅助小项 */
  bool_t bSysCapsNoDelay; /* 大写锁定键不延迟（默认 DM_FALSE） */
  bool_t bSysAutostart;   /* 开机时自动启动（默认 DM_FALSE） */
} yw_cfg_st;

/* YW_TEST_HOOK: 填充默认配置 */
void yw_cfg_init_defaults(dm_out yw_cfg_st *pstCfg, dm_in const char *pcDefaultModelDir);

/* 安全擦零配置内存 */
void yw_cfg_wipe(dm_io yw_cfg_st *pstCfg);

/* 校验配置字段完整性与安全红线（如热键、空闲分钟数、P2 目录与快捷键） */
int yw_cfg_validate(dm_in const yw_cfg_st *pstCfg);

/* 从 JSON 路径加载配置（文件不存在或损坏时安全回落默认值） */
int yw_cfg_load(dm_in const char *pcPath, dm_in const char *pcDefaultModelDir,
                dm_out yw_cfg_st *pstOut);

/* 校验后以 0600 权限原子写入 config.json */
int yw_cfg_save(dm_in const char *pcPath, dm_in const yw_cfg_st *pstCfg);

/* 加载工具箱独立配置（tools_config.json）；首次不存在时自动只读迁移旧 config.json 中的 P2 字段，
 * 严禁修改或回写旧 config.json */
int yw_cfg_load_tools(dm_in const char *pcToolsPath, dm_in const char *pcLegacyCfgPath,
                      dm_in const char *pcDefaultModelDir, dm_out yw_cfg_st *pstOut);

/* 仅校验并以 0600 权限原子写入工具箱 P2 字段到 tools_config.json（零输入法/云端密钥泄露） */
int yw_cfg_save_tools(dm_in const char *pcToolsPath, dm_in const yw_cfg_st *pstCfg);

#ifdef __cplusplus
}
#endif

#endif /* YW_CFG_H */
