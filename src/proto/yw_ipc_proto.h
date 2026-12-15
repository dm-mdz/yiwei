/**
 ******************************************************************************
 * @file    yw_ipc_proto.h
 * @brief   一苇 IPC 线协议冻结契约（与 schema/yw_ipc_proto.json v1.2.0 逐字段同源）。
 *
 * 头文件卫生：仅包含 <dm/type.h> 与 "yw_err.h"，零 <dm.h> / <uv.h> / OS 头泄露，
 * 通过 T-BLD-10 C++20 卫生检查；供 yiwei_d 服务端与三端极薄外壳共用。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_IPC_PROTO_H
#define YW_IPC_PROTO_H

#include <dm/type.h>
#include "yw_err.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* ==================== 协议版本与线格式上限常量 ==================== */
#define YW_IPC_PROTO_VER_MAJOR 1u
#define YW_IPC_PROTO_VER_MINOR 2u
#define YW_IPC_PROTO_VER_PATCH 0u

#define YW_IPC_PAYLOAD_MAX_KEY 65536u       /* 常规按键帧载荷上限 64 KB */
#define YW_IPC_PAYLOAD_MAX_DEFAULT 1048576u /* 设置/模型/列表帧载荷上限 1 MB */
#define YW_IPC_FAIL_OPEN_TIMEOUT_MS 80u     /* 单次同步按键总硬上限（写+读共用） */
#define YW_IPC_FAIL_OPEN_THRESHOLD 2u       /* 连续失败 2 次熔断进 Fail-Open */
#define YW_IPC_BACKOFF_MIN_MS 500u          /* 初始重连退避 0.5 s */
#define YW_IPC_BACKOFF_MAX_MS 5000u         /* 封顶重连退避 5.0 s */
#define YW_IPC_HOTKEY_BLOB_LEN 12u          /* YW_T_HOTKEY_BLOB 精确字节长度 */
#define YW_IPC_CAND_MAX 7u                  /* 单页最大候选数 */
#define YW_IPC_MODEL_MAX 16u                /* 模型清单最大重复项 */
#define YW_IPC_AUDIO_DEV_MAX 32u            /* 录音设备清单最大重复项 */
#define YW_IPC_HOTWORD_MAX 500u             /* 专名保护词表最大条目数 */
#define YW_IPC_SHARE_PATH_MAX 256u          /* 单次 IPC 路径列表上限（超出改用清单文件） */
#define YW_IPC_P2_NONCE_LEN 16u             /* YW_T_P2_NONCE 精确字节长度 */
#define YW_IPC_SHARE_PEER_ID_LEN 32u        /* YW_T_SHARE_PEER_ID 精确字符长度 */

/* YW_OP_P2_GET_STATE 响应中 YW_T_P2_BOOL_VAL 的 7 位配置位掩码（bit 0..6） */
#define YW_P2_CFG_FLAG_SHARE_ENABLED (1u << 0u)    /* bit 0: 键鼠与文件互联总开关 */
#define YW_P2_CFG_FLAG_SHARE_KM (1u << 1u)         /* bit 1: 键鼠跨屏控制开关 */
#define YW_P2_CFG_FLAG_SHARE_TAKE_BACK (1u << 2u)  /* bit 2: 被控端动鼠请回指针 */
#define YW_P2_CFG_FLAG_SHARE_EDGE_GUARD (1u << 3u) /* bit 3: 边缘防误触开关 */
#define YW_P2_CFG_FLAG_CAP_ENABLED (1u << 4u)      /* bit 4: 截图功能开关 */
#define YW_P2_CFG_FLAG_SYS_CAPS_NODELAY (1u << 5u) /* bit 5: 大写锁定键不延迟 */
#define YW_P2_CFG_FLAG_SYS_AUTOSTART (1u << 6u)    /* bit 6: 开机自启 */

/* ==================== 客户端 OS / 角色 / 候选种类枚举 ==================== */
typedef enum yw_client_os
{
  YW_CLIENT_OS_MACOS = 1,
  YW_CLIENT_OS_WINDOWS = 2,
  YW_CLIENT_OS_LINUX = 3
} yw_client_os_et;

typedef enum yw_client_role
{
  YW_CLIENT_ROLE_IME_SHELL = 1,     /* 输入法宿主进程 / Win TSF DLL */
  YW_CLIENT_ROLE_TRAY_PANEL = 2,    /* 托盘 / 300px 下拉设置面板 */
  YW_CLIENT_ROLE_SHARE_DAEMON = 3,  /* 跨机互联工作进程 yiwei_share_d */
  YW_CLIENT_ROLE_CAPTURE_WORKER = 4 /* 按需截图工作进程 yiwei_capture */
} yw_client_role_et;

typedef enum yw_cand_kind
{
  YW_CAND_KIND_RIME = 0, /* 标准 Rime 候选 */
  YW_CAND_KIND_FIX = 1,  /* 纠错候选 */
  YW_CAND_KIND_SENT = 2  /* 整句候选 */
} yw_cand_kind_et;

/* P2 辅助值域枚举（供选项键、事件子类型与模式字面量共用） */
typedef enum yw_p2_opt_key
{
  YW_P2_OPT_SHARE_KM = 1,         /* 键鼠跨屏开关 */
  YW_P2_OPT_SHARE_TAKE_BACK = 2,  /* 被控端动鼠请回指针 */
  YW_P2_OPT_SHARE_EDGE_GUARD = 3, /* 边缘防误触开关 */
  YW_P2_OPT_SHARE_RECV_DIR = 4,   /* 互联文件保存目录 */
  YW_P2_OPT_CAP_ENABLED = 5,      /* 截图功能开关 */
  YW_P2_OPT_CAP_HOTKEY = 6,       /* 截图快捷键串 */
  YW_P2_OPT_CAP_DIR = 7           /* 截图保存目录 */
} yw_p2_opt_key_et;

typedef enum yw_share_ev_kind
{
  YW_SHARE_EV_FOUND = 1,
  YW_SHARE_EV_GROUP = 2,
  YW_SHARE_EV_ASK = 3,
  YW_SHARE_EV_ASK_CANCEL = 4,
  YW_SHARE_EV_JOIN_FAIL = 5,
  YW_SHARE_EV_CONN = 6,
  YW_SHARE_EV_DISC = 7,
  YW_SHARE_EV_LAYOUT = 8,
  YW_SHARE_EV_VER_MISMATCH = 9,
  YW_SHARE_EV_STALLED = 10,
  YW_SHARE_EV_PERM_STATE = 11,
  YW_SHARE_EV_CLIP_APPLY = 12,
  YW_SHARE_EV_CLIP_RESTORE = 13
} yw_share_ev_kind_et;

typedef enum yw_share_join_why
{
  YW_SHARE_JOIN_WHY_BAD_CODE = 1,
  YW_SHARE_JOIN_WHY_DENIED = 2,
  YW_SHARE_JOIN_WHY_LOCKED = 3,
  YW_SHARE_JOIN_WHY_TIMEOUT = 4
} yw_share_join_why_et;

typedef enum yw_share_xfer_state
{
  YW_SHARE_XFER_ACTIVE = 0,
  YW_SHARE_XFER_DONE = 1,
  YW_SHARE_XFER_FAILED = 2
} yw_share_xfer_state_et;

typedef enum yw_share_clip_kind
{
  YW_SHARE_CLIP_TEXT = 1,
  YW_SHARE_CLIP_IMAGE_PATH = 2,
  YW_SHARE_CLIP_FILE_PATHS = 3,
  YW_SHARE_CLIP_CLEAR = 4
} yw_share_clip_kind_et;

typedef enum yw_cap_mode
{
  YW_CAP_MODE_SHOT = 1,
  YW_CAP_MODE_LONG = 2,
  YW_CAP_MODE_OCR = 3
} yw_cap_mode_et;

typedef enum yw_cap_ev_kind
{
  YW_CAP_EV_SAVED = 1,
  YW_CAP_EV_COPIED = 2,
  YW_CAP_EV_OCR_DONE = 3,
  YW_CAP_EV_PIN_COUNT = 4,
  YW_CAP_EV_WARM_EXIT = 5,
  YW_CAP_EV_PERM_MISSING = 6
} yw_cap_ev_kind_et;

/* ==================== 44 个 OpID（0x0101..0x0712，避开 DM 0x00F0..0x00FF） ==================== */
typedef enum yw_ipc_op
{
  /* IME 域 (6) */
  YW_OP_IME_KEY_EVENT = 0x0101u,     /* 按键输入（拼音/数字/Space/Enter/翻页/Esc） */
  YW_OP_IME_MOD_EVENT = 0x0102u,     /* 修饰键事件（单击 Shift 防误触/CapsLock/鼠标打断） */
  YW_OP_IME_SELECT_CAND = 0x0103u,   /* 鼠标点击或索引直接选词（携带 T_PAGE_GEN） */
  YW_OP_IME_FOCUS_CHANGED = 0x0104u, /* 焦点获/失与密码框上报；驱动动态订阅语音广播 */
  YW_OP_IME_SET_LANG = 0x0105u,      /* 托盘/面板显式切换中英文态 */
  YW_OP_IME_SYNC_SNAPSHOT = 0x0106u, /* 建连/重连首包握手与全量快照 */

  /* Voice 域 (3) */
  YW_OP_VOICE_START = 0x0201u,  /* 启动语音采集并预热本地 Qwen3-ASR 语音模型 */
  YW_OP_VOICE_STOP = 0x0202u,   /* 结束录音并送入本地语音识别直出原文 */
  YW_OP_VOICE_CANCEL = 0x0203u, /* 取消录音/推理并递增 u64UtteranceID */

  /* Model 域 (5) */
  YW_OP_MODEL_LIST = 0x0301u,       /* 查询固化模型清单与本地验签/加载态 */
  YW_OP_MODEL_DOWNLOAD = 0x0302u,   /* 官方源 HTTPS 下载 + dm/sha256.h 流式验签 */
  YW_OP_MODEL_CANCEL = 0x0303u,     /* 取消在途模型下载并删除 .part 残片 */
  YW_OP_MODEL_DELETE = 0x0304u,     /* 删除指定模型文件并经串行线程安全卸载 */
  YW_OP_MODEL_VERIFY_NOW = 0x0305u, /* 立即触发一次完整 SHA-256 验签 */

  /* Settings 域 (6) */
  YW_OP_SETTINGS_GET_ALL = 0x0401u,   /* 读取完整配置、词库元数据与目录路径 */
  YW_OP_SETTINGS_UPDATE = 0x0402u,    /* 更新单项配置（u16SubOp 见 yw_settings_subop_et） */
  YW_OP_HOTWORD_LIST = 0x0403u,       /* 查询手动专名保护表 + 个人词库 Top-200 统计 */
  YW_OP_HOTWORD_UPSERT = 0x0404u,     /* 新增或更新单条专名保护词 */
  YW_OP_HOTWORD_DELETE = 0x0405u,     /* 删除单条专名保护词 */
  YW_OP_AUDIO_LIST_DEVICES = 0x0406u, /* 枚举本机可用录音设备与默认标记 */

  /* Updater 域 (5) */
  YW_OP_UPDATER_GET_STATE = 0x0501u, /* 查询当前更新状态与远端版本 */
  YW_OP_UPDATER_CHECK = 0x0502u,     /* 手动刷新图标触发立即检查 GitHub Releases */
  YW_OP_UPDATER_DOWNLOAD = 0x0503u,  /* 下载新版安装包并执行 Ed25519 + SHA-256 双验签 */
  YW_OP_UPDATER_APPLY = 0x0504u,     /* 触发优雅排空（75）与平台安装接管 */
  YW_OP_UPDATER_CANCEL = 0x0505u,    /* 取消在途更新包下载并清理 .part */

  /* P2 总管域 (3) */
  YW_OP_P2_WORKER_HELLO = 0x0601u,    /* 工作进程首包握手（校验 PID + 16B Nonce） */
  YW_OP_P2_WORKER_SHUTDOWN = 0x0602u, /* 总管下发优雅停机指令 */
  YW_OP_P2_GET_STATE = 0x0603u,       /* 面板查询 P2 配置与进程聚合快照 */

  /* P2 互联域 (11) */
  YW_OP_SHARE_SET_ENABLED = 0x0611u,  /* 开启/关闭键鼠与文件互联常驻进程 */
  YW_OP_SHARE_SET_OPT = 0x0612u,      /* 更新互联子选项（km/take_back/edge_guard/recv_dir） */
  YW_OP_SHARE_GET_SNAPSHOT = 0x0613u, /* 读取 yiwei_share_d 完整实时快照 */
  YW_OP_SHARE_JOIN = 0x0614u,         /* 发起配对入组请求（8 位校验码） */
  YW_OP_SHARE_CONFIRM = 0x0615u,      /* 允许或拒绝入组弹窗确认 */
  YW_OP_SHARE_RENEW_CODE = 0x0616u,   /* 换一个 8 位校验码 */
  YW_OP_SHARE_FORGET = 0x0617u,       /* 将指定成员请出这一组 */
  YW_OP_SHARE_PLACE = 0x0618u,        /* 调整成员屏幕摆位坐标 */
  YW_OP_SHARE_SEND_FILES = 0x0619u,   /* 发送文件或目录（<=256 路径或清单文件） */
  YW_OP_SHARE_CANCEL_XFER = 0x061Au,  /* 取消指定文件传输任务 */
  YW_OP_SHARE_CLIP_PUSH = 0x061Bu,    /* 外壳推送本机剪贴板给纯 C11 yiwei_share_d */

  /* P2 截图域 (3) */
  YW_OP_CAPTURE_TRIGGER = 0x0701u, /* 触发截图/长截屏/OCR */
  YW_OP_CAPTURE_SET_OPT = 0x0702u, /* 更新截图开关/快捷键/保存目录 */
  YW_OP_CAPTURE_ABORT = 0x0703u,   /* 中止当前截图会话 */

  /* P2 系统辅助域 (2) */
  YW_OP_SYS_SET_CAPS_NODELAY = 0x0711u, /* 设置大写锁定键不延迟 */
  YW_OP_SYS_SET_AUTOSTART = 0x0712u     /* 设置开机自启开关 */
} yw_ipc_op_et;

/* YW_OP_SETTINGS_UPDATE 二级子操作号（保留既有稳定线号） */
typedef enum yw_settings_subop
{
  YW_SUBOP_SETTINGS_HOTKEY = 2u,
  YW_SUBOP_SETTINGS_IDLE_MIN = 3u,
  YW_SUBOP_SETTINGS_MODEL_DIR = 4u,
  YW_SUBOP_SETTINGS_DICT_MODE = 5u,
  YW_SUBOP_SETTINGS_VOICE_ENABLED = 7u,
  YW_SUBOP_SETTINGS_VOICE_LANG = 9u,
  YW_SUBOP_SETTINGS_VOICE_MIC = 10u,
  YW_SUBOP_SETTINGS_VOICE_FLOAT_BTN = 11u,
  YW_SUBOP_SETTINGS_ASR_MODEL = 12u
} yw_settings_subop_et;

/* ==================== 12 个 TopicID（0x8101..0x8701，按角色精准订阅） ==================== */
typedef enum yw_ipc_topic
{
  YW_TOPIC_IME_LANG_CHANGED = 0x8101u,  /* IME_SHELL + TRAY_PANEL */
  YW_TOPIC_DICT_MODE_CHANGED = 0x8102u, /* TRAY_PANEL */
  YW_TOPIC_VOICE_STATE = 0x8201u,       /* TRAY_PANEL + 仅当前获焦 IME_SHELL */
  YW_TOPIC_MODEL_PROGRESS = 0x8301u,    /* TRAY_PANEL */
  YW_TOPIC_MODEL_STATE = 0x8302u,       /* TRAY_PANEL */
  YW_TOPIC_CONFIG_CHANGED = 0x8401u,    /* IME_SHELL + TRAY_PANEL */
  YW_TOPIC_HOTWORD_CHANGED = 0x8402u,   /* TRAY_PANEL */
  YW_TOPIC_UPDATER_STATE = 0x8501u,     /* TRAY_PANEL */
  YW_TOPIC_P2_STATE = 0x8601u,          /* TRAY_PANEL（P2 工作进程状态变化） */
  YW_TOPIC_SHARE_EVENT = 0x8602u,       /* TRAY_PANEL（互联拓扑/弹窗/剪贴板事件） */
  YW_TOPIC_SHARE_XFER = 0x8603u,        /* TRAY_PANEL（互联文件传输进度与终态） */
  YW_TOPIC_CAPTURE_EVENT = 0x8701u      /* TRAY_PANEL（截图/贴图/热池事件） */
} yw_ipc_topic_et;

/* ==================== 99 个 TLV Tag（大端定宽，UTF-8 线上不带 NUL） ==================== */
typedef enum yw_ipc_tag
{
  /* 通用 0x00xx (7) */
  YW_T_SESSION_ID = 0x0001u,  /* u64 (8) */
  YW_T_STATE_SEQ = 0x0002u,   /* u64 (8) */
  YW_T_MONO_MS = 0x0003u,     /* u64 (8) */
  YW_T_ERR_CODE = 0x0004u,    /* i32 (4) */
  YW_T_ERR_MSG = 0x0005u,     /* str (<=256) */
  YW_T_CLIENT_OS = 0x0006u,   /* u8  (1) */
  YW_T_CLIENT_ROLE = 0x0007u, /* u8  (1) */

  /* IME 0x01xx (21) */
  YW_T_KEYCODE = 0x0101u,      /* u32 (4) */
  YW_T_MODS = 0x0102u,         /* u32 (4) */
  YW_T_IS_UP = 0x0103u,        /* u8  (1) */
  YW_T_MOD_KEY = 0x0104u,      /* u8  (1) */
  YW_T_MOD_ACTION = 0x0105u,   /* u8  (1) */
  YW_T_SECURE_FIELD = 0x0106u, /* u8  (1) */
  YW_T_LANG = 0x0107u,         /* u8  (1) */
  YW_T_SHOW_CAPSULE = 0x0108u, /* u8  (1) */
  YW_T_HANDLED = 0x0109u,      /* u8  (1) */
  YW_T_COMMIT_TEXT = 0x010Au,  /* str (<=4096) */
  YW_T_PREEDIT = 0x010Bu,      /* str (<=256) */
  YW_T_CAND_CLEAR = 0x010Cu,   /* u8  (1) */
  YW_T_PAGE_GEN = 0x010Du,     /* u32 (4) */
  YW_T_FOCUS_IDX = 0x010Eu,    /* u8  (1) */
  YW_T_CAND_IDX = 0x010Fu,     /* u8  (1) */
  YW_T_CAND_TEXT = 0x0110u,    /* str (<=128, repeatable <=7) */
  YW_T_CAND_KIND = 0x0111u,    /* u8  (1, repeatable <=7) */
  YW_T_DICT_KIND = 0x0112u,    /* u8  (1) */
  YW_T_IN_MAINT = 0x0113u,     /* u8  (1) */
  YW_T_VOCAB_APPROX = 0x0114u, /* u32 (4) */
  YW_T_FOCUS_GAIN = 0x0115u,   /* u8  (1) */

  /* Voice 0x02xx (7) */
  YW_T_UTTER_ID = 0x0201u,     /* u64 (8) */
  YW_T_TRIGGER_MODE = 0x0202u, /* u8  (1) */
  YW_T_VOICE_STATE = 0x0203u,  /* u8  (1) */
  YW_T_AUDIO_LEVEL = 0x0204u,  /* u8  (1) */
  YW_T_RAW_TEXT = 0x0205u,     /* str (<=8192) */
  YW_T_FINAL_TEXT = 0x0206u,   /* str (<=8192) */
  YW_T_WARN_CODE = 0x0208u,    /* i32 (4) */

  /* Model 0x03xx (5) */
  YW_T_MODEL_ID = 0x0301u,    /* str (<=64, repeatable <=16) */
  YW_T_MODEL_STATE = 0x0302u, /* u8  (1, repeatable <=16) */
  YW_T_DONE_BYTES = 0x0303u,  /* u64 (8, repeatable <=16) */
  YW_T_TOTAL_BYTES = 0x0304u, /* u64 (8, repeatable <=16) */
  YW_T_MIRROR_IDX = 0x0305u,  /* u8  (1) */

  /* Settings 0x04xx (15) */
  YW_T_CFG_VER = 0x0401u,           /* u32 (4) */
  YW_T_VOICE_ENABLED = 0x0403u,     /* u8  (1) */
  YW_T_HOTKEY_BLOB = 0x0404u,       /* bytes (exact 12) */
  YW_T_IDLE_MIN = 0x0405u,          /* u16 (2) */
  YW_T_MODEL_DIR = 0x0406u,         /* str (<=512) */
  YW_T_HOTWORD_VER = 0x040Bu,       /* u32 (4) */
  YW_T_WORD_UTF8 = 0x040Cu,         /* str (<=128, repeatable <=500) */
  YW_T_MANUAL_CNT = 0x040Du,        /* u32 (4) */
  YW_T_AUTO_CNT = 0x040Eu,          /* u32 (4) */
  YW_T_VOICE_LANG = 0x0411u,        /* u8  (1) 0=自动, 1=中文, 2=英文 */
  YW_T_VOICE_MIC_DEV = 0x0412u,     /* str (<=128, 空串表示自动跟随系统默认麦) */
  YW_T_VOICE_FLOAT_BTN = 0x0413u,   /* u8  (1) 桌面悬浮语音小钮开关（0=关, 1=开） */
  YW_T_AUDIO_DEV_NAME = 0x0414u,    /* str (<=128, repeatable <=32) 录音设备名称 */
  YW_T_AUDIO_DEV_DEFAULT = 0x0415u, /* u8  (1, repeatable <=32) 是否为系统默认录音设备 */
  YW_T_ASR_MODEL = 0x0416u,         /* str (<=64, 空串/"auto"=自动偏好, "qwen3" / "sensevoice") */

  /* Updater 0x05xx (4) */
  YW_T_UPD_STATE = 0x0501u,      /* u8  (1) */
  YW_T_UPD_VER = 0x0502u,        /* str (<=32) */
  YW_T_UPD_NOTES = 0x0503u,      /* str (<=2048) */
  YW_T_UPD_LAST_CHECK = 0x0504u, /* u64 (8) */

  /* P2 总管 0x060x (7) */
  YW_T_P2_SLOT = 0x0601u,     /* u8    (1) 槽位（0=share, 1=capture） */
  YW_T_P2_STATE = 0x0602u,    /* u8    (1) 四态机状态（0..3） */
  YW_T_P2_PID = 0x0603u,      /* i64   (8) 工作进程 PID */
  YW_T_P2_NONCE = 0x0604u,    /* bytes (exact 16) 握手随机校验码 */
  YW_T_P2_WARM_SEC = 0x0605u, /* u16   (2) 截图热池剩余秒数 */
  YW_T_P2_BOOL_VAL = 0x0606u, /* u8    (1) 通用开关布尔值 */
  YW_T_P2_OPT_KEY = 0x0607u,  /* u8    (1) 选项键（1..7） */

  /* P2 互联 0x061x-0x063x (25) */
  YW_T_SHARE_PEER_ID = 0x0611u,       /* str (exact 32) 设备 32 位十六进制 ID */
  YW_T_SHARE_PEER_NAME = 0x0612u,     /* str (<=64) 设备显示名（已过滤控制字符） */
  YW_T_SHARE_PEER_OS = 0x0613u,       /* u8  (1) 1=macOS, 2=Win, 3=Linux */
  YW_T_SHARE_IP = 0x0614u,            /* str (<=64) IPv4/IPv6 地址 */
  YW_T_SHARE_PORT = 0x0615u,          /* u16 (2) TCP 端口（默认 47800） */
  YW_T_SHARE_CODE = 0x0616u,          /* str (<=16) 8 位校验码（如 K7M4-P2XQ） */
  YW_T_SHARE_GRID_X = 0x0617u,        /* i32 (4) 摆位格子 X */
  YW_T_SHARE_GRID_Y = 0x0618u,        /* i32 (4) 摆位格子 Y */
  YW_T_SHARE_EV_KIND = 0x0619u,       /* u8  (1) 事件子类型（1..13） */
  YW_T_SHARE_SNAPSHOT_JSON = 0x061Au, /* str (<=65536) 紧凑快照 JSON */
  YW_T_SHARE_PROTO_VER = 0x061Bu,     /* u32 (4) 本机互联协议版本号 */
  YW_T_SHARE_PEER_VER = 0x061Cu,      /* u32 (4) 对端协议版本号 */
  YW_T_SHARE_JOIN_WHY = 0x061Du,      /* u8  (1) 入组失败原因（1..4） */
  YW_T_SHARE_KM_TRUSTED = 0x061Eu,    /* u8  (1) 辅助功能权限态（0/1） */
  YW_T_SHARE_XFER_ID = 0x0621u,       /* u32 (4) 文件传输任务编号 */
  YW_T_SHARE_XFER_IS_SEND = 0x0622u,  /* u8  (1) 1=发送, 0=接收 */
  YW_T_SHARE_XFER_STATE = 0x0623u,    /* u8  (1) 0=进行中, 1=完成, 2=失败/取消 */
  YW_T_SHARE_XFER_TITLE = 0x0624u,    /* str (<=256) 进度条显示标题 */
  YW_T_SHARE_XFER_COUNT = 0x0625u,    /* u32 (4) 文件总数 */
  YW_T_SHARE_PATH = 0x0626u,          /* str (<=1024, repeatable <=256) 文件或目录路径 */
  YW_T_P2_MANIFEST_PATH = 0x0627u,    /* str (<=512) 超 256 项时的 0600 清单文件路径 */
  YW_T_SHARE_CLIP_KIND = 0x0631u,     /* u8  (1) 1=text, 2=image_path, 3=file_paths, 4=clear */
  YW_T_SHARE_CLIP_BACK = 0x0632u,     /* u8  (1) 0=进入携带, 1=返回带回 */
  YW_T_SHARE_CLIP_NO = 0x0633u,       /* u32 (4) 剪贴板代次序号 */
  YW_T_SHARE_CLIP_TEXT = 0x0634u,     /* str (<=524288) 剪贴板文本内联段 */

  /* P2 截图 0x070x (4) */
  YW_T_CAP_MODE = 0x0701u,       /* u8  (1) 1=shot, 2=long, 3=ocr */
  YW_T_CAP_EV_KIND = 0x0702u,    /* u8  (1) 1..6 */
  YW_T_CAP_HOTKEY_STR = 0x0703u, /* str (<=64) 截图快捷键串 */
  YW_T_CAP_PIN_CNT = 0x0704u     /* u16 (2) 当前活跃贴图数 */
} yw_ipc_tag_et;

#ifdef __cplusplus
}
#endif

#endif /* YW_IPC_PROTO_H */
