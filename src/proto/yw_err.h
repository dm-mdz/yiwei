/**
 ******************************************************************************
 * @file    yw_err.h
 * @brief   一苇业务错误码定义（独立区间 -200000..-200099，与 DM/libuv 零冲突）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_ERR_H
#define YW_ERR_H

#ifdef __cplusplus
extern "C"
{
#endif

/* 一苇业务错误码（与 DM_ERRNO_BASE=-100000、DM_PLUG_ERRNO_BASE=-120000 完全隔离） */
typedef enum yw_err
{
  YW_ERR_OK = 0,
  YW_ERR_MAINT = -200001,           /* Rime 词库编译/切换维护期，外壳应 Fail-Open 直通 */
  YW_ERR_SECURE_FIELD = -200002,    /* 密码框/安全输入态，拒收按键与语音 */
  YW_ERR_STALE_PAGE = -200003,      /* 候选页代次已过时，安全忽略 */
  YW_ERR_PINYIN_LIMIT = -200004,    /* 连续拼音已达 64B 硬上限 */
  YW_ERR_MIC_PERM = -200010,        /* 系统未授予麦克风权限 */
  YW_ERR_MIC_BUSY = -200011,        /* 麦克风打开失败或被独占 */
  YW_ERR_VOICE_EMPTY = -200012,     /* <0.3s 或 VAD 检出纯静音 */
  YW_ERR_VOICE_NOISE = -200013,     /* 强噪无有效语义 */
  YW_ERR_VOICE_TIME_WARN = -200016, /* 非致命：连续录音接近上限预警 */
  YW_ERR_MODEL_MISSING = -200020,   /* 本地模型未下载 */
  YW_ERR_MODEL_FORMAT = -200021,    /* 违背格式白名单（非 .onnx/.gguf/清单 tokens.txt） */
  YW_ERR_MODEL_TAMPERED = -200022,  /* dm/sha256.h 验签不符，已自动删除本地文件并拒载 */
  YW_ERR_MODEL_DISK_FULL = -200023, /* 目标磁盘可用空间 < 1.2x 模型大小 */
  YW_ERR_MODEL_HOST_DENY = -200024, /* 下载源或重定向域名不在官方白名单 */
  YW_ERR_HOTKEY_INVALID = -200030,  /* 语音热键非法（拒绝单独 Shift / CapsLock / 可打印键） */
  YW_ERR_HOTWORD_LIMIT = -200031,   /* 专名表超 500 条或字符不合法 */
  YW_ERR_NON_HTTPS = -200032,       /* 远端接口非 https:// 地址 */
  YW_ERR_UPD_SIGNATURE = -200040,   /* 更新包 Ed25519 或 SHA-256 验签失败，已删包拒装 */
  YW_ERR_UPD_DOWNGRADE = -200041,   /* 远端签名版本 <= 本地版本，拒绝降级 */

  /* P2 按需调度、互联与截图错误码（-200050..-200069） */
  YW_ERR_P2_SPAWN_FAIL = -200050,        /* P2 子进程验签或拉起失败 */
  YW_ERR_P2_HANDSHAKE_TIMEOUT = -200051, /* P2 子进程 3000ms 内未完成 HELLO 握手 */
  YW_ERR_P2_CRASH_LIMIT = -200052,       /* 60s 内异常退出 >= 3 次，触发熔断停止自动拉起 */
  YW_ERR_SHARE_NOT_RUNNING = -200055,    /* yiwei_share_d 未运行或已断开 */
  YW_ERR_SHARE_PEER_OFFLINE = -200056,   /* 目标对端设备不在线 */
  YW_ERR_SHARE_BAD_CODE = -200057,       /* 8 位校验码错误 */
  YW_ERR_SHARE_JOIN_LOCKED = -200058,    /* 连续输错 5 次校验码，已锁定 60s */
  YW_ERR_SHARE_NO_ACCESS = -200059,      /* 未授予辅助功能权限（键鼠共享不可用） */
  YW_ERR_SHARE_DISK_FULL = -200060,      /* 目标目录可用空间不足（需 >= 1.2x） */
  YW_ERR_SHARE_PATH_UNSAFE = -200061,    /* 检测到非法路径穿越或符号链接 */
  YW_ERR_CAPTURE_NO_PERM = -200065,      /* 未授予录屏权限 */
  YW_ERR_CAPTURE_BUSY = -200066          /* 截图/长截屏会话正在进行中 */
} yw_err_et;

#ifdef __cplusplus
}
#endif

#endif /* YW_ERR_H */
