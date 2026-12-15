/**
 ******************************************************************************
 * @file    yw_tsf_langbar.h
 * @brief   Windows 11 原生 TSF 语言栏输入模式按钮（ITfLangBarItemButton 中/英）契约。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_TSF_LANGBAR_H
#define YW_TSF_LANGBAR_H

#include "yw_tsf_guid.h"
#include "yw_win_common.h"

#ifdef __cplusplus
extern "C"
{
#endif

typedef void (*yw_tsf_langbar_toggle_cb)(dm_io void *pvUser);

typedef struct yw_tsf_langbar yw_tsf_langbar_t;

/* 创建并挂载至 ITfLangBarItemMgr（失败返回 NULL，不影响核心打字） */
yw_tsf_langbar_t *yw_tsf_langbar_attach(dm_in ITfThreadMgr *pThreadMgr, dm_in uint8 u8InitLang,
                                        dm_in yw_tsf_langbar_toggle_cb pfOnToggle,
                                        dm_io void *pvUser);

/* 通知系统语言栏刷新中/英图标与文案 */
void yw_tsf_langbar_set_lang(dm_io yw_tsf_langbar_t *pstBar, dm_in uint8 u8Lang);

/* 从 ITfLangBarItemMgr 移除并释放 COM 引用（0 泄漏） */
void yw_tsf_langbar_detach(dm_io yw_tsf_langbar_t *pstBar, dm_in ITfThreadMgr *pThreadMgr);

#ifdef __cplusplus
}
#endif

#endif /* YW_TSF_LANGBAR_H */
