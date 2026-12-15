/**
 ******************************************************************************
 * @file    yw_win_icon.h
 * @brief   Windows 11 无框单色托盘图标与三色角标（苇金/蓝点/红点）动态合成契约。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_WIN_ICON_H
#define YW_WIN_ICON_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "yw_win_common.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* Windows 11 无框单色托盘图标（按任务栏深浅选浅/深资源并合成角标，调用方 DestroyIcon 释放） */
HICON yw_win_icon_create_tray_badged_ex(dm_in HINSTANCE hInst, dm_in UINT uLightIconId,
                                        dm_in UINT uDarkIconId, dm_in int bTaskbarLight,
                                        dm_in yw_win_tray_badge_et eBadge, dm_in int iSize);

#ifdef __cplusplus
}
#endif

#endif /* YW_WIN_ICON_H */
