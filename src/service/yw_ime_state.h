/**
 ******************************************************************************
 * @file    yw_ime_state.h
 * @brief   全局中英态、单击 Shift 防误触、CapsLock 与安全输入态状态机（仅主线程调用）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_IME_STATE_H
#define YW_IME_STATE_H

#include <dm/type.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_SHIFT_TAP_MAX_MS 500u /* 单击 Shift 最大按下时长 */

/* 全局中英文语言枚举 */
typedef enum yw_lang
{
  YW_LANG_ZH = 1,
  YW_LANG_EN = 2
} yw_lang_et;

/* 修饰键与打断源枚举 */
typedef enum yw_mod_key
{
  YW_MODK_LSHIFT = 1,
  YW_MODK_RSHIFT = 2,
  YW_MODK_CAPSLOCK = 3,
  YW_MODK_MOUSE_DOWN = 4
} yw_mod_key_et;

/* 修饰键动作枚举 */
typedef enum yw_mod_act
{
  YW_MODA_DOWN = 1,
  YW_MODA_UP = 2,
  YW_MODA_CANCEL = 3,
  YW_MODA_TAP = 4
} yw_mod_act_et;

/* 修饰键事件输入 */
typedef struct yw_mod_ev
{
  uint64 u64SessionID; /* 来源会话 ID */
  yw_mod_key_et eKey;  /* 修饰键/鼠标打断类型 */
  yw_mod_act_et eAct;  /* 按下/松开/取消 */
  uint64 u64MonoMs;    /* 单调毫秒时间戳 */
  bool_t bHasPreedit;  /* 当前会话是否存在未完预编辑串 */
} yw_mod_ev_st;

/* 修饰键状态迁移输出 */
typedef struct yw_mod_res
{
  bool_t bLangChanged;   /* 是否发生中英切换 */
  yw_lang_et eNewLang;   /* 最新全局语言 */
  uint64 u64StateSeq;    /* 全局状态单调序号 */
  bool_t bShowCapsule;   /* 是否在光标旁闪现 0.8s 独立中/英小块 */
  bool_t bCommitRawCode; /* 为 DM_TRUE 时应先上屏原始拼音并清空预编辑串 */
} yw_mod_res_st;

/* 不透明状态机上下文 */
typedef struct yw_ime_state yw_ime_state_t;

/* 创建全局中英与修饰键状态机 */
int yw_ime_state_create(dm_in yw_lang_et eInitLang, dm_out yw_ime_state_t **ppstOut);

/* 销毁状态机（允许 NULL） */
void yw_ime_state_destroy(dm_io yw_ime_state_t *pstSt);

/* 处理修饰键/鼠标打断事件（单击 Shift <500ms 切中英、CapsLock 先上屏再直通） */
int yw_ime_state_on_mod(dm_io yw_ime_state_t *pstSt, dm_in const yw_mod_ev_st *pstEv,
                        dm_out yw_mod_res_st *pstRes);

/* 任意普通按键按下通知（脏化 Shift 状态；返回是否因 Cmd/Ctrl/Alt 组合键需清空预编辑） */
void yw_ime_state_on_any_key(dm_io yw_ime_state_t *pstSt, dm_in uint32 u32Mods);

/* 判断组合键（Cmd/Ctrl/Alt）在存在预编辑串时是否应清空预编辑并放行 */
bool_t yw_ime_state_combo_clears_preedit(dm_in uint32 u32Mods, dm_in bool_t bHasPreedit);

/* 托盘/面板显式设置全局语言（递增 u64StateSeq） */
int yw_ime_state_set_lang(dm_io yw_ime_state_t *pstSt, dm_in yw_lang_et eLang,
                          dm_out uint64 *pu64SeqOut);

/* 更新当前获焦会话与密码框安全输入标记（同时取消残留 Shift 武装态） */
int yw_ime_state_set_focus(dm_io yw_ime_state_t *pstSt, dm_in uint64 u64SessionID,
                           dm_in bool_t bSecureField);

/* 读取当前全局语言与单调序号 */
yw_lang_et yw_ime_state_lang_get(dm_in const yw_ime_state_t *pstSt, dm_out uint64 *pu64SeqOut);

/* YW_TEST_HOOK: 查询指定会话是否处于密码框安全输入态 */
bool_t yw_ime_state_is_secure(dm_in const yw_ime_state_t *pstSt, dm_in uint64 u64SessionID);

/* 校验当前会话是否允许中文输入/语音启动（密码框返回 YW_ERR_SECURE_FIELD） */
int yw_ime_state_check_input_allowed(dm_in const yw_ime_state_t *pstSt, dm_in uint64 u64SessionID,
                                     dm_in bool_t bEventSecureFlag);

#ifdef __cplusplus
}
#endif

#endif /* YW_IME_STATE_H */
