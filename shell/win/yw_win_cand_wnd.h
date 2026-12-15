/**
 ******************************************************************************
 * @file    yw_win_cand_wnd.h
 * @brief   TSF 最小候选条窗口（纯 7 候选 + HiDPI + 深浅色跟随）与 0.8s 独立中/英小块契约。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_WIN_CAND_WND_H
#define YW_WIN_CAND_WND_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "yw_win_common.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define WM_YW_WIN_IPC_WAKE (WM_APP + 0x41u)

typedef void (*yw_win_cand_select_cb)(dm_in uint8 u8Idx, dm_in uint32 u32PageGen,
                                      dm_io void *pvUser);
typedef void (*yw_win_ipc_wake_cb)(dm_io void *pvUser);

typedef struct yw_win_cand_wnd yw_win_cand_wnd_t;

yw_win_cand_wnd_t *yw_win_cand_wnd_create(dm_in HINSTANCE hInst,
                                          dm_in yw_win_cand_select_cb pfOnSelect,
                                          dm_in yw_win_ipc_wake_cb pfOnWake, dm_io void *pvUser);
void yw_win_cand_wnd_destroy(dm_io yw_win_cand_wnd_t *pstWnd);

HWND yw_win_cand_wnd_wake_hwnd(dm_in const yw_win_cand_wnd_t *pstWnd);

void yw_win_cand_wnd_show_page(dm_io yw_win_cand_wnd_t *pstWnd,
                               dm_in const yw_shell_p1_cand_page_st *pstPage, dm_in POINT ptCaret);
void yw_win_cand_wnd_hide(dm_io yw_win_cand_wnd_t *pstWnd);

void yw_win_cand_wnd_show_capsule(dm_io yw_win_cand_wnd_t *pstWnd, dm_in uint8 u8Lang,
                                  dm_in POINT ptCaret);

#ifdef __cplusplus
}
#endif

#endif /* YW_WIN_CAND_WND_H */
