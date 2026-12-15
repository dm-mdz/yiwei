/**
 ******************************************************************************
 * @file    yw_tray_about.h
 * @brief   SET-06 独立「关于一苇」浮窗接口（纯 Win32 GDI + DWM 圆角，0 外部依赖）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_TRAY_ABOUT_H
#define YW_TRAY_ABOUT_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <dm/type.h>

#ifdef __cplusplus
extern "C"
{
#endif

typedef struct yw_tray_about yw_tray_about_t;

yw_tray_about_t *yw_tray_about_create(dm_in HINSTANCE hInst);
void yw_tray_about_destroy(dm_io yw_tray_about_t *pstAbout);
void yw_tray_about_show(dm_io yw_tray_about_t *pstAbout);
void yw_tray_about_on_theme_change(dm_io yw_tray_about_t *pstAbout);

#ifdef __cplusplus
}
#endif

#endif /* YW_TRAY_ABOUT_H */
