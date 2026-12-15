/**
 ******************************************************************************
 * @file    yw_shell_brand.h
 * @brief   三端外壳统一品牌色号与分层本地语音模型常量（纯 C11，0 OS 依赖）。
 *
 * 硬约束：
 *   - 仅限 shell/ 消费，严禁 src/ 反向 #include；
 *   - 显式分层区分协议/配置模型 ID（YW_SHELL_MODEL_ID_*）与磁盘子目录名
 *     （YW_SHELL_MODEL_DIR_*），完整保留 "sensevoice-small" 兼容别名。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_SHELL_BRAND_H
#define YW_SHELL_BRAND_H

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* ==================== 锁① 三端统一品牌色板（24-bit RGB 十六进制） ==================== */
#define YW_SHELL_COLOR_PAPER_HEX 0xFFFFFFu           /* 宣纸白 #FFFFFF */
#define YW_SHELL_COLOR_WARM_GRAY_HEX 0xF7F7F5u       /* 暖灰 #F7F7F5 */
#define YW_SHELL_COLOR_INK_HEX 0x1A1A1Au             /* 墨黑 #1A1A1A */
#define YW_SHELL_COLOR_REED_GOLD_HEX 0xF2B705u       /* 苇金 #F2B705 */
#define YW_SHELL_COLOR_CHAMPAGNE_GOLD_HEX 0xD6B26Eu  /* 香槟金 #D6B26E（悬浮球边框/图标） */
#define YW_SHELL_COLOR_ALERT_RED_HEX 0xC24A32u       /* 绯红/警示红 #C24A32（仅安全篡改/严重异常） */
#define YW_SHELL_COLOR_ALERT_RED_DARK_HEX 0xE06652u  /* 深色警示红 #E06652 */
#define YW_SHELL_COLOR_UPDATE_BLUE_HEX 0x2B6EF2u     /* 更新提醒蓝点 #2B6EF2（严禁画成红点） */
#define YW_SHELL_COLOR_UPDATE_BLUE_DARK_HEX 0x4D8BFFu /* 深色更新蓝点 #4D8BFF */

/* 纯 C11 通道拆分辅助（可用于静态常量初始化器与 Win32 RGB / GDI+ / sRGB 构造） */
#define YW_SHELL_HEX_R(hex) ((uint8_t)(((uint32_t)(hex) >> 16u) & 0xFFu))
#define YW_SHELL_HEX_G(hex) ((uint8_t)(((uint32_t)(hex) >> 8u) & 0xFFu))
#define YW_SHELL_HEX_B(hex) ((uint8_t)((uint32_t)(hex) & 0xFFu))

/* ==================== CSS 十六进制字符串宏（与 24-bit 品牌色板严格同源） ==================== */
#define YW_SHELL_CSS_PAPER "#FFFFFF"            /* 宣纸白 */
#define YW_SHELL_CSS_WARM_GRAY "#F7F7F5"        /* 暖灰卡片底 */
#define YW_SHELL_CSS_INK "#1A1A1A"              /* 墨黑主文字/强调底 */
#define YW_SHELL_CSS_REED_GOLD "#F2B705"        /* 苇金开关/进度/激活态 */
#define YW_SHELL_CSS_CHAMPAGNE_GOLD "#D6B26E"   /* 香槟金边框/图标 */
#define YW_SHELL_CSS_DANGER "#C24A32"           /* 浅色警示红 */
#define YW_SHELL_CSS_DANGER_DARK "#E06652"      /* 深色警示红 */
#define YW_SHELL_CSS_UPDATE_BLUE "#2B6EF2"      /* 浅色更新提醒蓝 */
#define YW_SHELL_CSS_UPDATE_BLUE_DARK "#4D8BFF" /* 深色更新提醒蓝 */

/* 浅/深色面板通用表层、边框与文字 CSS 色号 */
#define YW_SHELL_CSS_LIGHT_BORDER "#E3E3DE"
#define YW_SHELL_CSS_LIGHT_HOVER "#F1F0EC"
#define YW_SHELL_CSS_LIGHT_MUTED "#616469"
#define YW_SHELL_CSS_DARK_BG "#262C2F"
#define YW_SHELL_CSS_DARK_CARD "#30373B"
#define YW_SHELL_CSS_DARK_BORDER "#40474B"
#define YW_SHELL_CSS_DARK_HOVER "#374045"
#define YW_SHELL_CSS_DARK_TEXT "#F2F2F0"
#define YW_SHELL_CSS_DARK_MUTED "#9DA4A9"
#define YW_SHELL_CSS_DARK_ON_GOLD "#111111"

/* ==================== 分层本地模型常量：协议/配置 ID vs 磁盘子目录 ==================== */
/* 协议 / config.json 规范模型 ID（保留 sensevoice-small 兼容别名，保护三机配置与单测） */
#define YW_SHELL_MODEL_ID_QWEN3 "qwen3-asr-0.6b-int8"
#define YW_SHELL_MODEL_ID_SENSEVOICE "sensevoice-small"
#define YW_SHELL_MODEL_ID_SILERO_VAD "silero-vad"

/* 本地模型根目录下的标准子目录名（目录探测与白名单安全清理唯一真相源） */
#define YW_SHELL_MODEL_DIR_QWEN3 "qwen3-asr-0.6b-int8-yiwei"
#define YW_SHELL_MODEL_DIR_SENSEVOICE "sensevoice-small-yiwei"

/* ASCII 字符串字面量转宽字符字面量辅助（纯 C11 预处理，0 OS 依赖） */
#define YW_SHELL_WIDE_(lit) L##lit
#define YW_SHELL_WIDE(lit) YW_SHELL_WIDE_(lit)

#ifdef __cplusplus
}
#endif

#endif /* YW_SHELL_BRAND_H */
