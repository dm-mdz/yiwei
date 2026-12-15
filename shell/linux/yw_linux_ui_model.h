/**
 ******************************************************************************
 * @file    yw_linux_ui_model.h
 * @brief   Linux 外壳视觉色板正本、7 候选截断与 312px 面板状态机。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_LINUX_UI_MODEL_H
#define YW_LINUX_UI_MODEL_H

#include <stddef.h>
#include <stdint.h>
#include "yw_linux_ipc.h"
#include "yw_shell_brand.h"
#include "yw_shell_voice_draft.h"
#include "yw_shell_voice_text.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* ==================== 锁① 规范色板十六进制常量（复用 shell/common/yw_shell_brand.h） ==================== */
#define YW_LNX_COLOR_PAPER_HEX YW_SHELL_COLOR_PAPER_HEX           /* 宣纸白 #FFFFFF */
#define YW_LNX_COLOR_WARM_GRAY_HEX YW_SHELL_COLOR_WARM_GRAY_HEX   /* 暖灰 #F7F7F5 */
#define YW_LNX_COLOR_INK_HEX YW_SHELL_COLOR_INK_HEX               /* 墨黑 #1A1A1A */
#define YW_LNX_COLOR_REED_GOLD_HEX YW_SHELL_COLOR_REED_GOLD_HEX   /* 苇金 #F2B705 */
#define YW_LNX_COLOR_ALERT_RED_HEX YW_SHELL_COLOR_ALERT_RED_HEX   /* 警示红 #C24A32（仅限安全篡改/严重异常） */
#define YW_LNX_COLOR_ALERT_RED_DARK_HEX YW_SHELL_COLOR_ALERT_RED_DARK_HEX
#define YW_LNX_COLOR_UPDATE_BLUE_HEX YW_SHELL_COLOR_UPDATE_BLUE_HEX /* 更新蓝点 #2B6EF2（严禁画成红点） */
#define YW_LNX_COLOR_UPDATE_BLUE_DARK_HEX YW_SHELL_COLOR_UPDATE_BLUE_DARK_HEX

/* 固定 UI 尺寸与动效时长 */
#define YW_LNX_POPOVER_WIDTH_PX 312u
#define YW_LNX_COPY_CARD_HIDE_MS 2500u  /* 已复制后 2.5s 自动隐藏 */
#define YW_LNX_COPY_CARD_TAIL_CP 16u    /* 复制卡尾 16 码点截尾 */
#define YW_LNX_TAB_IME_VOICE 0u         /* 页签 1：输入与语音 */
#define YW_LNX_TAB_FILE_SHARE 1u        /* 页签 2：文件互传 */
#define YW_LNX_SHARE_XFER_MAX 3u        /* 面板内联最多 3 条进度 */

typedef enum yw_linux_badge_kind
{
  YW_LNX_BADGE_NONE = 0,
  YW_LNX_BADGE_RECORDING = 1,
  YW_LNX_BADGE_UPDATE_BLUE = 2,
  YW_LNX_BADGE_SECURITY_RED = 3
} yw_linux_badge_kind_et;

typedef struct yw_linux_badge_state
{
  yw_linux_badge_kind_et eDotBadge;     /* NONE / UPDATE_BLUE / SECURITY_RED (红点覆盖蓝点) */
  yw_linux_badge_kind_et ePrimaryBadge; /* SECURITY_RED > RECORDING > UPDATE_BLUE > NONE */
  uint8_t bIsRecording;                 /* 录音态叠苇金 #F2B705 底条 */
  uint8_t au8Pad[3];
  uint32_t u32DotHex;
} yw_linux_badge_state_st;

/* 无焦点双态诚实复制状态机（Wayland 无聚焦绝不虚报「已复制」） */
typedef enum yw_linux_copy_card_state
{
  YW_LNX_CARD_HIDDEN = 0,
  YW_LNX_CARD_PENDING_CLICK = 1, /* Wayland 无聚焦表面：强制默认诚实提示「点按复制」 */
  YW_LNX_CARD_COPIED_2500MS = 2  /* 用户点按(合法 pointer serial)或 X11 写入后 2.5s 隐藏 */
} yw_linux_copy_card_state_et;

typedef struct yw_linux_copy_card
{
  yw_linux_copy_card_state_et eState;
  uint8_t bClipVerified;
  uint8_t au8Pad[3];
  uint64_t u64HideAtMs;
  char acTailPreview[128];
  char acHintText[96];
  char acFullText[YW_SHELL_P1_VOICE_TEXT_CAP];
} yw_linux_copy_card_st;

/* P2 文件互传视图模型（0 悬浮球 / 0 截屏 / 0 KVM 假开关） */
typedef struct yw_linux_share_model
{
  uint8_t bEnabled;
  uint8_t u8ActiveTab; /* YW_LNX_TAB_IME_VOICE / YW_LNX_TAB_FILE_SHARE */
  uint8_t au8Pad[2];
  char acSelfCode[24];
  char acRecvDir[512];
  uint32_t u32XferCount;
  yw_shell_share_xfer_ev_st astXfers[YW_LNX_SHARE_XFER_MAX];
  char acLastHint[256];
} yw_linux_share_model_st;

/* 诚实 GPU 偏好与本地 CUDA 运行库探测态 */
typedef struct yw_linux_gpu_status
{
  char acPrefModel[64];
  char acPrefProvider[32];
  uint8_t bHasOrtCudaSo;
  uint8_t bHasCudartSo;
  uint8_t bProbeDone;
  uint8_t u8Pad;
  char acSummaryUtf8[192];
} yw_linux_gpu_status_st;

/* 312px 面板统一状态模型（须堆分配，适配 500 词与复制卡缓冲） */
typedef struct yw_linux_panel_model
{
  uint32_t u32WidthPx; /* 锁定 312px */
  uint8_t bDarkTheme;
  uint8_t au8Pad[3];
  yw_shell_p1_snapshot_st stSnap;
  yw_shell_p1_updater_info_st stUpd;
  yw_shell_p1_hotword_list_st stHotwords;
  char acTamperBanner[256];
  yw_shell_voice_draft_ring_st stDrafts;
  yw_linux_copy_card_st stCopyCard;
  yw_linux_share_model_st stShare;
  yw_linux_gpu_status_st stGpu;
} yw_linux_panel_model_st;

/* YW_TEST_HOOK: 角标状态机解析（纯函数） */
yw_linux_badge_state_st yw_linux_resolve_badge(dm_in uint8_t bSecurityAlert,
                                               dm_in uint8_t bUpdateAvailable,
                                               dm_in uint8_t bRecording, dm_in uint8_t bDark);

/* 候选数组硬截断至 <=7 项 */
uint8_t yw_linux_clamp_cand_count(dm_in uint32_t u32RawCount);

/* 312px 面板模型初始化、释放、通知合入、草稿与角标推导 */
void yw_linux_panel_init(dm_out yw_linux_panel_model_st *pstPanel);
void yw_linux_panel_fini(dm_io yw_linux_panel_model_st *pstPanel);
void yw_linux_panel_apply_snapshot(dm_io yw_linux_panel_model_st *pstPanel,
                                   dm_in const yw_shell_p1_snapshot_st *pstSnap);
void yw_linux_panel_apply_model(dm_io yw_linux_panel_model_st *pstPanel,
                                dm_in const yw_shell_p1_model_item_st *pstModel);
void yw_linux_panel_apply_updater(dm_io yw_linux_panel_model_st *pstPanel,
                                  dm_in const yw_shell_p1_updater_info_st *pstUpd);
void yw_linux_panel_apply_voice(dm_io yw_linux_panel_model_st *pstPanel,
                                dm_in const yw_shell_p1_voice_ev_st *pstVoice);
yw_linux_badge_state_st yw_linux_panel_badge(dm_in const yw_linux_panel_model_st *pstPanel);
void yw_linux_panel_clear_drafts(dm_io yw_linux_panel_model_st *pstPanel);

/* YW_TEST_HOOK: Wayland 双态诚实复制卡状态机初始化 */
void yw_linux_copy_card_init(dm_out yw_linux_copy_card_st *pstCard);
void yw_linux_copy_card_on_unfocused(dm_io yw_linux_copy_card_st *pstCard,
                                     dm_in const char *pcFullUtf8, dm_in uint8_t bIsWayland,
                                     dm_in uint8_t bX11ClipOk, dm_in uint64_t u64NowMs);
void yw_linux_copy_card_on_click(dm_io yw_linux_copy_card_st *pstCard,
                                 dm_in uint8_t bClipNowVerified, dm_in uint64_t u64NowMs);
uint8_t yw_linux_copy_card_tick(dm_io yw_linux_copy_card_st *pstCard, dm_in uint64_t u64NowMs);
void yw_linux_copy_card_hide(dm_io yw_linux_copy_card_st *pstCard);

/* YW_TEST_HOOK: P2 文件互传视图模型初始化 */
void yw_linux_share_model_init(dm_out yw_linux_share_model_st *pstShare);
void yw_linux_share_model_set_tab(dm_io yw_linux_share_model_st *pstShare, dm_in uint8_t u8Tab);
void yw_linux_share_model_apply_state(dm_io yw_linux_share_model_st *pstShare,
                                      dm_in const yw_shell_p2_state_st *pstP2);
void yw_linux_share_model_upsert_xfer(dm_io yw_linux_share_model_st *pstShare,
                                      dm_in const yw_shell_share_xfer_ev_st *pstEv);
int yw_linux_share_check_send_count(dm_io yw_linux_share_model_st *pstShare,
                                    dm_in uint32_t u32PathCnt, dm_out char *pcHintOut,
                                    dm_in size_t uHintCap);

/* 诚实 GPU 偏好与本地 CUDA 运行库探测 */
void yw_linux_gpu_status_probe(dm_io yw_linux_gpu_status_st *pstGpu, dm_in const char *pcPrefModel,
                               dm_in const char *pcPrefProvider, dm_in const char *pcLibDir);

#ifdef __cplusplus
}
#endif

#endif /* YW_LINUX_UI_MODEL_H */
