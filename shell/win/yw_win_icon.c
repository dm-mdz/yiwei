/**
 ******************************************************************************
 * @file    yw_win_icon.c
 * @brief   Windows 11 无框单色托盘图标与金/蓝/红角标 32bpp ARGB 合成实现（复用 yw_win_gfx）。
 *
 * 角标规范（ADR-W05 / LLD-01 §2.5）：
 *   - YW_WIN_BADGE_NONE : 原生无框单色图标（浅底 #1A1A1A / 深底 #FFFFFF）；
 *   - YW_WIN_BADGE_GOLD : 录音活跃期，底部叠加苇金 #F2B705 状态条；
 *   - YW_WIN_BADGE_BLUE : 发现可用新版本，右上角叠加蓝点 #2B6EF2（严禁用红点）；
 *   - YW_WIN_BADGE_RED  : 仅重大/安全异常（模型篡改/更新验签失败），右上角叠加红点 #C24A32。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_win_icon.h"
#include "yw_win_gfx.h"

#include <stdlib.h>
#include <string.h>

static void yw__icon_draw_dot(dm_io uint8 *pu8Pixels, dm_in int iSize, dm_in int iCx, dm_in int iCy,
                              dm_in int iRad, dm_in yw_gfx_rgb_st stCol, dm_in int bLightTaskbar)
{
  int iY = 0;
  int iX = 0;
  int iOuter = iRad + 1;
  uint8 u8Ring = (0 != bLightTaskbar) ? 0xFFu : 0x1Eu;
  yw_gfx_rgb_st stRing = yw_gfx_rgb(u8Ring, u8Ring, u8Ring);

  for (iY = 0; iY < iSize; iY++)
  {
    for (iX = 0; iX < iSize; iX++)
    {
      int iDx = iX - iCx;
      int iDy = iY - iCy;
      int iD2 = iDx * iDx + iDy * iDy;

      if (iD2 <= (iRad * iRad))
      {
        uint8 *pu8Px = pu8Pixels + ((size_t)iY * (size_t)iSize + (size_t)iX) * 4u;
        pu8Px[0] = stCol.u8B;
        pu8Px[1] = stCol.u8G;
        pu8Px[2] = stCol.u8R;
        pu8Px[3] = 255u;
      }
      else if (iD2 <= (iOuter * iOuter))
      {
        yw_gfx_blend_px(pu8Pixels, iSize, iSize, iX, iY, stRing, 220.0f / 255.0f);
      }
    }
  }
  return;
}

static void yw__icon_draw_gold_bar(dm_io uint8 *pu8Pixels, dm_in int iSize)
{
  int iBarH = (iSize >= 24) ? 4 : 3;
  int iPad = (iSize >= 24) ? 3 : 2;
  int iY0 = iSize - iBarH - 1;
  int iY = 0;
  int iX = 0;

  if (iY0 < 0)
  {
    iY0 = 0;
  }
  for (iY = iY0; iY < (iY0 + iBarH); iY++)
  {
    for (iX = iPad; iX < (iSize - iPad); iX++)
    {
      uint8 *pu8Px = pu8Pixels + ((size_t)iY * (size_t)iSize + (size_t)iX) * 4u;
      pu8Px[0] = YW_SHELL_HEX_B(YW_SHELL_COLOR_REED_GOLD_HEX);
      pu8Px[1] = YW_SHELL_HEX_G(YW_SHELL_COLOR_REED_GOLD_HEX);
      pu8Px[2] = YW_SHELL_HEX_R(YW_SHELL_COLOR_REED_GOLD_HEX);
      pu8Px[3] = 255u;
    }
  }
  return;
}

static HICON yw__icon_composite(dm_in HINSTANCE hInst, dm_in UINT uResId, dm_in int bTaskbarLight,
                                dm_in yw_win_tray_badge_et eBadge, dm_in int iSize)
{
  HICON hBase = NULL;
  HDC hScreen = NULL;
  yw_gfx_surface_st stSurf;
  HBITMAP hMask = NULL;
  HGDIOBJ hOld = NULL;
  uint8 *pu8MaskBits = NULL;
  ICONINFO stIi;
  HICON hOut = NULL;
  int iSz = (iSize >= 16) ? iSize : 32;
  size_t uMaskStride = (size_t)(((iSz + 15) / 16) * 2);

  hBase = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(uResId), IMAGE_ICON, iSz, iSz, LR_DEFAULTCOLOR);
  if ((NULL == hBase) || (YW_WIN_BADGE_NONE == eBadge))
  {
    return hBase;
  }

  pu8MaskBits = (uint8 *)calloc((size_t)iSz, uMaskStride);
  hScreen = GetDC(NULL);
  if ((NULL == hScreen) || (NULL == pu8MaskBits))
  {
    if (NULL != hScreen) (void)ReleaseDC(NULL, hScreen);
    free(pu8MaskBits);
    return hBase;
  }

  hMask = CreateBitmap(iSz, iSz, 1u, 1u, pu8MaskBits);
  free(pu8MaskBits);
  if ((0 == yw_gfx_surface_init(&stSurf, hScreen, iSz, iSz)) || (NULL == hMask))
  {
    (void)ReleaseDC(NULL, hScreen);
    if (NULL != hMask) (void)DeleteObject(hMask);
    yw_gfx_surface_fini(&stSurf);
    return hBase;
  }
  (void)ReleaseDC(NULL, hScreen);

  hOld = SelectObject(stSurf.hDc, stSurf.hBmp);
  (void)DrawIconEx(stSurf.hDc, 0, 0, hBase, iSz, iSz, 0u, NULL, DI_NORMAL);
  (void)SelectObject(stSurf.hDc, hOld);

  {
    int iRad = (iSz >= 32) ? 5 : ((iSz >= 24) ? 4 : 3);
    int iCx = iSz - iRad - 1;
    int iCy = iRad + 1;

    if (YW_WIN_BADGE_GOLD == eBadge)
    {
      yw__icon_draw_gold_bar(stSurf.pu8Bits, iSz);
    }
    else if (YW_WIN_BADGE_BLUE == eBadge)
    {
      yw__icon_draw_dot(stSurf.pu8Bits, iSz, iCx, iCy, iRad,
                        yw_gfx_rgb_hex(YW_SHELL_COLOR_UPDATE_BLUE_HEX), bTaskbarLight);
    }
    else if (YW_WIN_BADGE_RED == eBadge)
    {
      yw__icon_draw_dot(stSurf.pu8Bits, iSz, iCx, iCy, iRad,
                        yw_gfx_rgb_hex(YW_SHELL_COLOR_ALERT_RED_HEX), bTaskbarLight);
    }
  }

  memset(&stIi, 0, sizeof(stIi));
  stIi.fIcon = TRUE;
  stIi.hbmMask = hMask;
  stIi.hbmColor = stSurf.hBmp;
  hOut = CreateIconIndirect(&stIi);

  (void)DeleteObject(hMask);
  yw_gfx_surface_fini(&stSurf);
  (void)DestroyIcon(hBase);
  return hOut;
}

HICON yw_win_icon_create_tray_badged_ex(dm_in HINSTANCE hInst, dm_in UINT uLightIconId,
                                        dm_in UINT uDarkIconId, dm_in int bTaskbarLight,
                                        dm_in yw_win_tray_badge_et eBadge, dm_in int iSize)
{
  UINT uId = (0 != bTaskbarLight) ? uLightIconId : uDarkIconId;
  return yw__icon_composite(hInst, uId, bTaskbarLight, eBadge, iSize);
}
