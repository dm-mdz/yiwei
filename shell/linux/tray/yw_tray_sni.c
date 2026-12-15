/**
 ******************************************************************************
 * @file    yw_tray_sni.c
 * @brief   Linux GIO 原生 GDBus StatusNotifierItem 与 com.canonical.dbusmenu 托盘实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_tray_sni.h"

#ifdef YW_HAVE_GDK_PIXBUF
#include <gdk-pixbuf/gdk-pixbuf.h>
#endif

#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define YW_SNI_OBJ_PATH "/StatusNotifierItem"
#define YW_SNI_MENU_PATH "/MenuBar"
#define YW_SNI_WATCHER_BUS "org.kde.StatusNotifierWatcher"
#define YW_SNI_WATCHER_PATH "/StatusNotifierWatcher"
#define YW_SNI_PORTAL_BUS "org.freedesktop.portal.Desktop"
#define YW_SNI_PORTAL_PATH "/org/freedesktop/portal/desktop"
#define YW_SNI_PORTAL_IFACE "org.freedesktop.portal.Settings"
#define YW_SNI_OVERLAY_SZ 22

static const char s_acSniXml[] =
    "<node>"
    "  <interface name='org.kde.StatusNotifierItem'>"
    "    <property name='Category' type='s' access='read'/>"
    "    <property name='Id' type='s' access='read'/>"
    "    <property name='Title' type='s' access='read'/>"
    "    <property name='Status' type='s' access='read'/>"
    "    <property name='WindowId' type='u' access='read'/>"
    "    <property name='IconName' type='s' access='read'/>"
    "    <property name='IconPixmap' type='a(iiay)' access='read'/>"
    "    <property name='IconThemePath' type='s' access='read'/>"
    "    <property name='OverlayIconName' type='s' access='read'/>"
    "    <property name='OverlayIconPixmap' type='a(iiay)' access='read'/>"
    "    <property name='AttentionIconName' type='s' access='read'/>"
    "    <property name='ItemIsMenu' type='b' access='read'/>"
    "    <property name='Menu' type='o' access='read'/>"
    "    <property name='ToolTip' type='(sa(iiay)ss)' access='read'/>"
    "    <method name='ContextMenu'>"
    "      <arg name='x' type='i' direction='in'/>"
    "      <arg name='y' type='i' direction='in'/>"
    "    </method>"
    "    <method name='Activate'>"
    "      <arg name='x' type='i' direction='in'/>"
    "      <arg name='y' type='i' direction='in'/>"
    "    </method>"
    "    <method name='SecondaryActivate'>"
    "      <arg name='x' type='i' direction='in'/>"
    "      <arg name='y' type='i' direction='in'/>"
    "    </method>"
    "    <method name='Scroll'>"
    "      <arg name='delta' type='i' direction='in'/>"
    "      <arg name='orientation' type='s' direction='in'/>"
    "    </method>"
    "    <signal name='NewTitle'/>"
    "    <signal name='NewIcon'/>"
    "    <signal name='NewOverlayIcon'/>"
    "    <signal name='NewToolTip'/>"
    "    <signal name='NewStatus'><arg name='status' type='s'/></signal>"
    "  </interface>"
    "</node>";

static const char s_acMenuXml[] =
    "<node>"
    "  <interface name='com.canonical.dbusmenu'>"
    "    <property name='Version' type='u' access='read'/>"
    "    <property name='TextDirection' type='s' access='read'/>"
    "    <property name='Status' type='s' access='read'/>"
    "    <property name='IconThemePath' type='as' access='read'/>"
    "    <method name='GetLayout'>"
    "      <arg name='parentId' type='i' direction='in'/>"
    "      <arg name='recursionDepth' type='i' direction='in'/>"
    "      <arg name='propertyNames' type='as' direction='in'/>"
    "      <arg name='revision' type='u' direction='out'/>"
    "      <arg name='layout' type='(ia{sv}av)' direction='out'/>"
    "    </method>"
    "    <method name='GetGroupProperties'>"
    "      <arg name='ids' type='ai' direction='in'/>"
    "      <arg name='propertyNames' type='as' direction='in'/>"
    "      <arg name='properties' type='a(ia{sv})' direction='out'/>"
    "    </method>"
    "    <method name='GetProperty'>"
    "      <arg name='id' type='i' direction='in'/>"
    "      <arg name='name' type='s' direction='in'/>"
    "      <arg name='value' type='v' direction='out'/>"
    "    </method>"
    "    <method name='Event'>"
    "      <arg name='id' type='i' direction='in'/>"
    "      <arg name='eventId' type='s' direction='in'/>"
    "      <arg name='data' type='v' direction='in'/>"
    "      <arg name='timestamp' type='u' direction='in'/>"
    "    </method>"
    "    <method name='EventGroup'>"
    "      <arg name='events' type='a(isvu)' direction='in'/>"
    "      <arg name='idErrors' type='ai' direction='out'/>"
    "    </method>"
    "    <method name='AboutToShow'>"
    "      <arg name='id' type='i' direction='in'/>"
    "      <arg name='needUpdate' type='b' direction='out'/>"
    "    </method>"
    "    <method name='AboutToShowGroup'>"
    "      <arg name='ids' type='ai' direction='in'/>"
    "      <arg name='updatesNeeded' type='ai' direction='out'/>"
    "      <arg name='idErrors' type='ai' direction='out'/>"
    "    </method>"
    "    <signal name='LayoutUpdated'>"
    "      <arg name='revision' type='u'/>"
    "      <arg name='parent' type='i'/>"
    "    </signal>"
    "  </interface>"
    "</node>";

struct yw_tray_sni
{
  GDBusConnection *pstConn;
  GDBusNodeInfo *pstSniInfo;
  GDBusNodeInfo *pstMenuInfo;
  GCancellable *pstCancel;
  guint uSniRegId;
  guint uMenuRegId;
  guint uWatcherId;
  guint uPortalSubId;
  guint u32BusNameId;
  guint32 u32BusSeq;
  uint32_t u32Revision;
  uint8_t bWatcherOnline;
  uint8_t bBusNameOwned;
  uint8_t bDarkTheme;
  uint8_t bPortalSynced;
  uint8_t bRegistered;
  char acBusName[96];
  char acIconThemePath[512];
  char acAssetDir[512];
  yw_linux_badge_state_st stBadge;
  yw_tray_sni_menu_snapshot_st stMenu;
  yw_tray_sni_cbs_st stCbs;
};

const char *yw_tray_sni_icon_name(dm_in uint8_t bDarkTheme)
{
  (void)bDarkTheme;
  return "yiwei-tray-symbolic";
}

void yw_tray_sni_build_menu_snapshot(dm_in const yw_linux_panel_model_st *pstPanel,
                                     dm_in uint8_t bAutostart,
                                     dm_out yw_tray_sni_menu_snapshot_st *pstOut)
{
  uint32_t u32Cnt = 0u;
  uint32_t u32I = 0u;

  if (NULL == pstOut)
  {
    return;
  }
  memset(pstOut, 0, sizeof(*pstOut));
  pstOut->bAutostart = (0u != bAutostart) ? 1u : 0u;

  if (NULL == pstPanel)
  {
    (void)snprintf(pstOut->acLangLabel, sizeof(pstOut->acLangLabel), "当前：中文（点击切英文）");
    (void)snprintf(pstOut->acVoiceLabel, sizeof(pstOut->acVoiceLabel), "开始语音输入");
    (void)snprintf(pstOut->acDraftSubLabel, sizeof(pstOut->acDraftSubLabel), "最近语音草稿 (0)");
    return;
  }

  (void)snprintf(pstOut->acLangLabel, sizeof(pstOut->acLangLabel), "%s",
                 (YW_LNX_LANG_EN == pstPanel->stSnap.u8Lang) ? "当前：英文（点击切中文）"
                                                             : "当前：中文（点击切英文）");
  (void)snprintf(pstOut->acVoiceLabel, sizeof(pstOut->acVoiceLabel), "%s",
                 (YW_LNX_VST_REC == pstPanel->stSnap.u8VoiceState) ? "停止语音输入"
                                                                   : "开始语音输入");

  u32Cnt = yw_shell_voice_draft_count(&pstPanel->stDrafts);
  if (u32Cnt > YW_SHELL_VOICE_DRAFT_MAX_ITEMS)
  {
    u32Cnt = YW_SHELL_VOICE_DRAFT_MAX_ITEMS;
  }
  pstOut->u8DraftCount = (uint8_t)u32Cnt;
  pstOut->bCanCopyLast = (u32Cnt > 0u) ? 1u : 0u;
  (void)snprintf(pstOut->acDraftSubLabel, sizeof(pstOut->acDraftSubLabel), "最近语音草稿 (%u)",
                 (unsigned int)u32Cnt);

  for (u32I = 0u; u32I < u32Cnt; u32I++)
  {
    const yw_shell_voice_draft_entry_st *pstEnt =
        yw_shell_voice_draft_get(&pstPanel->stDrafts, u32I);
    char acPrev[96];
    size_t uChars = 0u;

    if ((NULL == pstEnt) || (NULL == pstEnt->pcText))
    {
      continue;
    }
    yw_shell_voice_draft_preview(pstEnt->pcText, acPrev, sizeof(acPrev), 18u, 1);
    uChars = yw_shell_voice_draft_char_count(pstEnt->pcText);
    (void)snprintf(pstOut->aacDraftLabels[u32I], sizeof(pstOut->aacDraftLabels[u32I]),
                   "%s · %s · 共 %zu 字",
                   ('\0' != pstEnt->acTimeHHMM[0]) ? pstEnt->acTimeHHMM : "--:--", acPrev, uChars);
  }
}

static int yw_sni__dir_has_icon(dm_in const char *pcDir)
{
  char acProbe[600];
  int iWr = 0;

  if ((NULL == pcDir) || ('\0' == pcDir[0]))
  {
    return 0;
  }
  iWr = snprintf(acProbe, sizeof(acProbe), "%s/yiwei-tray-dark.svg", pcDir);
  if ((iWr <= 0) || ((size_t)iWr >= sizeof(acProbe)))
  {
    return 0;
  }
  return (0 == access(acProbe, R_OK)) ? 1 : 0;
}

int yw_tray_sni_resolve_icon_dir(dm_out char *pcOut, dm_in size_t uCap)
{
  const char *pcData = NULL;
  const char *pcHome = NULL;
  char acCand[512];
  char acExe[512];
  ssize_t nExe = 0;
  int iWr = 0;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return -1;
  }
  pcOut[0] = '\0';

  pcData = getenv("XDG_DATA_HOME");
  pcHome = getenv("HOME");
  if ((NULL != pcData) && ('/' == pcData[0]))
  {
    iWr = snprintf(acCand, sizeof(acCand), "%s/yiwei/icons", pcData);
    if ((iWr > 0) && ((size_t)iWr < sizeof(acCand)) && (0 != yw_sni__dir_has_icon(acCand)))
    {
      (void)snprintf(pcOut, uCap, "%s", acCand);
      return 0;
    }
  }
  if ((NULL != pcHome) && ('/' == pcHome[0]))
  {
    iWr = snprintf(acCand, sizeof(acCand), "%s/.local/share/yiwei/icons", pcHome);
    if ((iWr > 0) && ((size_t)iWr < sizeof(acCand)) && (0 != yw_sni__dir_has_icon(acCand)))
    {
      (void)snprintf(pcOut, uCap, "%s", acCand);
      return 0;
    }
  }

  nExe = readlink("/proc/self/exe", acExe, sizeof(acExe) - 1u);
  if (nExe > 0)
  {
    char *pcSlash = NULL;
    acExe[nExe] = '\0';
    pcSlash = strrchr(acExe, '/');
    if (NULL != pcSlash)
    {
      *pcSlash = '\0';
      iWr = snprintf(acCand, sizeof(acCand), "%s/../share/yiwei/icons", acExe);
      if ((iWr > 0) && ((size_t)iWr < sizeof(acCand)) && (0 != yw_sni__dir_has_icon(acCand)))
      {
        (void)snprintf(pcOut, uCap, "%s", acCand);
        return 0;
      }
      iWr = snprintf(acCand, sizeof(acCand), "%s/assets", acExe);
      if ((iWr > 0) && ((size_t)iWr < sizeof(acCand)) && (0 != yw_sni__dir_has_icon(acCand)))
      {
        (void)snprintf(pcOut, uCap, "%s", acCand);
        return 0;
      }
    }
  }
#ifdef YW_LINUX_ASSETS_DIR
  if (0 != yw_sni__dir_has_icon(YW_LINUX_ASSETS_DIR))
  {
    (void)snprintf(pcOut, uCap, "%s", YW_LINUX_ASSETS_DIR);
    return 0;
  }
#endif
  return -1;
}

static int yw_sni__has_default_hicolor_symbolic(void)
{
  const char *pcData = getenv("XDG_DATA_HOME");
  const char *pcHome = getenv("HOME");
  char acProbe[600];
  int iWr = 0;

  if ((NULL != pcData) && ('/' == pcData[0]))
  {
    iWr = snprintf(acProbe, sizeof(acProbe), "%s/icons/hicolor/scalable/apps/yiwei-tray-symbolic.svg",
                   pcData);
    if ((iWr > 0) && ((size_t)iWr < sizeof(acProbe)) && (0 == access(acProbe, R_OK)))
    {
      return 1;
    }
  }
  if ((NULL != pcHome) && ('/' == pcHome[0]))
  {
    iWr = snprintf(acProbe, sizeof(acProbe),
                   "%s/.local/share/icons/hicolor/scalable/apps/yiwei-tray-symbolic.svg", pcHome);
    if ((iWr > 0) && ((size_t)iWr < sizeof(acProbe)) && (0 == access(acProbe, R_OK)))
    {
      return 1;
    }
  }
  if (0 == access("/usr/local/share/icons/hicolor/scalable/apps/yiwei-tray-symbolic.svg", R_OK))
  {
    return 1;
  }
  if (0 == access("/usr/share/icons/hicolor/scalable/apps/yiwei-tray-symbolic.svg", R_OK))
  {
    return 1;
  }
  return 0;
}

static void yw_sni__put_white_px(dm_io uint8_t *pu8Buf, dm_in int iSize, dm_in int iX, dm_in int iY,
                                 dm_in uint8_t u8Alpha)
{
  size_t uOff = 0u;
  if ((NULL == pu8Buf) || (iX < 0) || (iX >= iSize) || (iY < 0) || (iY >= iSize))
  {
    return;
  }
  uOff = ((size_t)iY * (size_t)iSize + (size_t)iX) * 4u;
  pu8Buf[uOff + 0u] = u8Alpha;
  pu8Buf[uOff + 1u] = 255u;
  pu8Buf[uOff + 2u] = 255u;
  pu8Buf[uOff + 3u] = 255u;
}

static void yw_sni__draw_fallback_reeds(dm_out uint8_t *pu8ArgbOut, dm_in int iSize)
{
  /* 兜底纯白 6 茎芦苇像素图案（无 SVG loader 时保证托盘图标 100% 清晰可见） */
  static const int s_aiStemX[6] = {26, 36, 46, 56, 66, 76};
  static const int s_aiTopY[6] = {44, 24, 14, 22, 34, 48};
  int iS = 0;
  int iY = 0;
  int iThickness = (iSize >= 36) ? 2 : 1;

  for (iS = 0; iS < 6; iS++)
  {
    int iX0 = (s_aiStemX[iS] * iSize) / 100;
    int iY0 = (s_aiTopY[iS] * iSize) / 100;
    int iY1 = (92 * iSize) / 100;
    int iDx = 0;
    for (iY = iY0; iY <= iY1; iY++)
    {
      int iDrift = ((iY1 - iY) * (iS - 2)) / (iSize * 2);
      for (iDx = 0; iDx < iThickness; iDx++)
      {
        yw_sni__put_white_px(pu8ArgbOut, iSize, iX0 + iDrift + iDx, iY, 255u);
      }
    }
    /* 顶端苇穗加粗 */
    for (iY = iY0; iY <= (iY0 + (iSize / 6)); iY++)
    {
      int iDrift = ((iY1 - iY) * (iS - 2)) / (iSize * 2);
      yw_sni__put_white_px(pu8ArgbOut, iSize, iX0 + iDrift - 1, iY, 220u);
      yw_sni__put_white_px(pu8ArgbOut, iSize, iX0 + iDrift + iThickness, iY, 220u);
    }
  }
}

int yw_tray_sni_build_icon_pixmap_data(dm_in const char *pcAssetDir, dm_in int iSize,
                                       dm_out uint8_t *pu8ArgbOut, dm_in size_t uCap)
{
  size_t uNeed = 0u;
  int bRendered = 0;

  if ((iSize <= 0) || (iSize > 128) || (NULL == pu8ArgbOut))
  {
    return -1;
  }
  uNeed = (size_t)iSize * (size_t)iSize * 4u;
  if (uCap < uNeed)
  {
    return -1;
  }
  memset(pu8ArgbOut, 0, uNeed);

#ifdef YW_HAVE_GDK_PIXBUF
  if ((NULL != pcAssetDir) && ('\0' != pcAssetDir[0]))
  {
    char acSvg[600];
    int iWr = snprintf(acSvg, sizeof(acSvg), "%s/yiwei-tray-dark.svg", pcAssetDir);
    if ((iWr > 0) && ((size_t)iWr < sizeof(acSvg)) && (0 == access(acSvg, R_OK)))
    {
      GdkPixbuf *pstPb = gdk_pixbuf_new_from_file_at_scale(acSvg, iSize, iSize, TRUE, NULL);
      if (NULL != pstPb)
      {
        int iW = gdk_pixbuf_get_width(pstPb);
        int iH = gdk_pixbuf_get_height(pstPb);
        int iStride = gdk_pixbuf_get_rowstride(pstPb);
        int iCh = gdk_pixbuf_get_n_channels(pstPb);
        gboolean bHasAlpha = gdk_pixbuf_get_has_alpha(pstPb);
        const guchar *pu8Src = gdk_pixbuf_read_pixels(pstPb);

        if ((NULL != pu8Src) && (iW > 0) && (iH > 0) && (iW <= iSize) && (iH <= iSize) &&
            (iCh >= 3))
        {
          int iOx = (iSize - iW) / 2;
          int iOy = (iSize - iH) / 2;
          int iY = 0;
          int iX = 0;
          size_t uOpaqueCnt = 0u;

          for (iY = 0; iY < iH; iY++)
          {
            const guchar *pu8Row = pu8Src + ((size_t)iY * (size_t)iStride);
            for (iX = 0; iX < iW; iX++)
            {
              const guchar *pu8P = pu8Row + ((size_t)iX * (size_t)iCh);
              uint8_t u8A = bHasAlpha ? (uint8_t)pu8P[3] : 255u;
              size_t uOff = ((size_t)(iOy + iY) * (size_t)iSize + (size_t)(iOx + iX)) * 4u;
              /* SNI IconPixmap 规范：网络字节序 ARGB32 (A, R, G, B) */
              pu8ArgbOut[uOff + 0u] = u8A;
              pu8ArgbOut[uOff + 1u] = (uint8_t)pu8P[0];
              pu8ArgbOut[uOff + 2u] = (uint8_t)pu8P[1];
              pu8ArgbOut[uOff + 3u] = (uint8_t)pu8P[2];
              if (u8A > 0u)
              {
                uOpaqueCnt++;
              }
            }
          }
          if (uOpaqueCnt > 0u)
          {
            bRendered = 1;
          }
        }
        g_object_unref(pstPb);
      }
    }
  }
#else
  (void)pcAssetDir;
#endif

  if (0 == bRendered)
  {
    yw_sni__draw_fallback_reeds(pu8ArgbOut, iSize);
  }
  return 0;
}

static GVariant *yw_sni__build_icon_pixmap(dm_in const yw_tray_sni_t *pstSni)
{
  static const int s_aiSizes[2] = {24, 48};
  GVariantBuilder stOuter;
  const char *pcDir = (NULL != pstSni) ? pstSni->acAssetDir : "";
  size_t uI = 0u;

  g_variant_builder_init(&stOuter, G_VARIANT_TYPE("a(iiay)"));
  for (uI = 0u; uI < (sizeof(s_aiSizes) / sizeof(s_aiSizes[0])); uI++)
  {
    int iSz = s_aiSizes[uI];
    size_t uBytes = (size_t)iSz * (size_t)iSz * 4u;
    uint8_t *pu8Buf = (uint8_t *)calloc(1u, uBytes);
    if (NULL != pu8Buf)
    {
      if (0 == yw_tray_sni_build_icon_pixmap_data(pcDir, iSz, pu8Buf, uBytes))
      {
        GVariant *pstBytes = g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, pu8Buf, uBytes, 1u);
        g_variant_builder_add(&stOuter, "(ii@ay)", (gint32)iSz, (gint32)iSz, pstBytes);
      }
      free(pu8Buf);
    }
  }
  return g_variant_builder_end(&stOuter);
}

static GVariant *yw_sni__build_overlay_pixmap(dm_in const yw_linux_badge_state_st *pstBadge)
{
  GVariantBuilder stOuter;
  uint8_t au8Px[YW_SNI_OVERLAY_SZ * YW_SNI_OVERLAY_SZ * 4];
  int iY = 0;
  int iX = 0;

  g_variant_builder_init(&stOuter, G_VARIANT_TYPE("a(iiay)"));
  if ((NULL == pstBadge) || (YW_LNX_BADGE_NONE == pstBadge->ePrimaryBadge))
  {
    return g_variant_builder_end(&stOuter);
  }

  memset(au8Px, 0, sizeof(au8Px));
  if (YW_LNX_BADGE_RECORDING == pstBadge->ePrimaryBadge)
  {
    uint8_t u8R = YW_SHELL_HEX_R(YW_SHELL_COLOR_REED_GOLD_HEX);
    uint8_t u8G = YW_SHELL_HEX_G(YW_SHELL_COLOR_REED_GOLD_HEX);
    uint8_t u8B = YW_SHELL_HEX_B(YW_SHELL_COLOR_REED_GOLD_HEX);
    for (iY = YW_SNI_OVERLAY_SZ - 4; iY < (YW_SNI_OVERLAY_SZ - 1); iY++)
    {
      for (iX = 2; iX < (YW_SNI_OVERLAY_SZ - 2); iX++)
      {
        size_t uOff = ((size_t)iY * (size_t)YW_SNI_OVERLAY_SZ + (size_t)iX) * 4u;
        au8Px[uOff + 0u] = 255u; /* ARGB32 network order: A, R, G, B */
        au8Px[uOff + 1u] = u8R;
        au8Px[uOff + 2u] = u8G;
        au8Px[uOff + 3u] = u8B;
      }
    }
  }
  else
  {
    uint32_t u32Hex = (0u != pstBadge->u32DotHex) ? pstBadge->u32DotHex
                                                  : YW_SHELL_COLOR_ALERT_RED_HEX;
    uint8_t u8R = YW_SHELL_HEX_R(u32Hex);
    uint8_t u8G = YW_SHELL_HEX_G(u32Hex);
    uint8_t u8B = YW_SHELL_HEX_B(u32Hex);
    int iCx = YW_SNI_OVERLAY_SZ - 5;
    int iCy = 4;
    for (iY = 0; iY < YW_SNI_OVERLAY_SZ; iY++)
    {
      for (iX = 0; iX < YW_SNI_OVERLAY_SZ; iX++)
      {
        int iDx = iX - iCx;
        int iDy = iY - iCy;
        if ((iDx * iDx + iDy * iDy) <= 10)
        {
          size_t uOff = ((size_t)iY * (size_t)YW_SNI_OVERLAY_SZ + (size_t)iX) * 4u;
          au8Px[uOff + 0u] = 255u;
          au8Px[uOff + 1u] = u8R;
          au8Px[uOff + 2u] = u8G;
          au8Px[uOff + 3u] = u8B;
        }
      }
    }
  }

  {
    GVariant *pstBytes = g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, au8Px, sizeof(au8Px), 1u);
    g_variant_builder_add(&stOuter, "(ii@ay)", (gint32)YW_SNI_OVERLAY_SZ, (gint32)YW_SNI_OVERLAY_SZ,
                          pstBytes);
  }
  return g_variant_builder_end(&stOuter);
}

static GVariant *yw_sni__menu_item_props(dm_in const yw_tray_sni_t *pstSni, dm_in gint32 iId)
{
  GVariantBuilder stB;
  g_variant_builder_init(&stB, G_VARIANT_TYPE("a{sv}"));

  if ((YW_SNI_ID_SEP_1 == iId) || (YW_SNI_ID_SEP_2 == iId) || (YW_SNI_ID_SEP_3 == iId) ||
      (YW_SNI_ID_DRAFT_SEP == iId))
  {
    g_variant_builder_add(&stB, "{sv}", "type", g_variant_new_string("separator"));
    return g_variant_builder_end(&stB);
  }
  if (YW_SNI_ID_ROOT == iId)
  {
    g_variant_builder_add(&stB, "{sv}", "children-display", g_variant_new_string("submenu"));
    return g_variant_builder_end(&stB);
  }

  g_variant_builder_add(&stB, "{sv}", "visible", g_variant_new_boolean(TRUE));
  if (YW_SNI_ID_TOGGLE_LANG == iId)
  {
    g_variant_builder_add(&stB, "{sv}", "label", g_variant_new_string(pstSni->stMenu.acLangLabel));
    g_variant_builder_add(&stB, "{sv}", "enabled", g_variant_new_boolean(TRUE));
  }
  else if (YW_SNI_ID_TOGGLE_VOICE == iId)
  {
    g_variant_builder_add(&stB, "{sv}", "label", g_variant_new_string(pstSni->stMenu.acVoiceLabel));
    g_variant_builder_add(&stB, "{sv}", "enabled", g_variant_new_boolean(TRUE));
  }
  else if (YW_SNI_ID_COPY_LAST == iId)
  {
    g_variant_builder_add(&stB, "{sv}", "label", g_variant_new_string("复制上次语音"));
    g_variant_builder_add(&stB, "{sv}", "enabled",
                          g_variant_new_boolean(0u != pstSni->stMenu.bCanCopyLast));
  }
  else if (YW_SNI_ID_DRAFTS_SUB == iId)
  {
    g_variant_builder_add(&stB, "{sv}", "label",
                          g_variant_new_string(pstSni->stMenu.acDraftSubLabel));
    g_variant_builder_add(&stB, "{sv}", "enabled",
                          g_variant_new_boolean(pstSni->stMenu.u8DraftCount > 0u));
    g_variant_builder_add(&stB, "{sv}", "children-display", g_variant_new_string("submenu"));
  }
  else if (YW_SNI_ID_OPEN_PANEL == iId)
  {
    g_variant_builder_add(&stB, "{sv}", "label", g_variant_new_string("打开一苇设置"));
    g_variant_builder_add(&stB, "{sv}", "enabled", g_variant_new_boolean(TRUE));
  }
  else if (YW_SNI_ID_OPEN_SHARE == iId)
  {
    g_variant_builder_add(&stB, "{sv}", "label", g_variant_new_string("局域网传文件"));
    g_variant_builder_add(&stB, "{sv}", "enabled", g_variant_new_boolean(TRUE));
  }
  else if (YW_SNI_ID_AUTOSTART == iId)
  {
    g_variant_builder_add(&stB, "{sv}", "label", g_variant_new_string("开机自动启动"));
    g_variant_builder_add(&stB, "{sv}", "enabled", g_variant_new_boolean(TRUE));
    g_variant_builder_add(&stB, "{sv}", "toggle-type", g_variant_new_string("checkmark"));
    g_variant_builder_add(&stB, "{sv}", "toggle-state",
                          g_variant_new_int32((0u != pstSni->stMenu.bAutostart) ? 1 : 0));
  }
  else if (YW_SNI_ID_CHECK_UPDATE == iId)
  {
    g_variant_builder_add(&stB, "{sv}", "label", g_variant_new_string("检查新版本"));
    g_variant_builder_add(&stB, "{sv}", "enabled", g_variant_new_boolean(TRUE));
  }
  else if (YW_SNI_ID_QUIT == iId)
  {
    g_variant_builder_add(&stB, "{sv}", "label", g_variant_new_string("退出"));
    g_variant_builder_add(&stB, "{sv}", "enabled", g_variant_new_boolean(TRUE));
  }
  else if (YW_SNI_ID_DRAFT_CLEAR == iId)
  {
    g_variant_builder_add(&stB, "{sv}", "label", g_variant_new_string("清空草稿"));
    g_variant_builder_add(&stB, "{sv}", "enabled",
                          g_variant_new_boolean(pstSni->stMenu.u8DraftCount > 0u));
  }
  else if ((iId >= YW_SNI_ID_DRAFT_BASE) &&
           (iId < (gint32)(YW_SNI_ID_DRAFT_BASE + YW_SHELL_VOICE_DRAFT_MAX_ITEMS)))
  {
    uint32_t uIdx = (uint32_t)(iId - YW_SNI_ID_DRAFT_BASE);
    const char *pcLbl = (uIdx < pstSni->stMenu.u8DraftCount) ? pstSni->stMenu.aacDraftLabels[uIdx]
                                                             : "";
    g_variant_builder_add(&stB, "{sv}", "label", g_variant_new_string(pcLbl));
    g_variant_builder_add(&stB, "{sv}", "enabled", g_variant_new_boolean('\0' != pcLbl[0]));
  }
  return g_variant_builder_end(&stB);
}

static GVariant *yw_sni__build_menu_node(dm_in const yw_tray_sni_t *pstSni, dm_in gint32 iId,
                                         dm_in gint32 iDepth)
{
  GVariantBuilder stChildren;
  GVariant *pstProps = yw_sni__menu_item_props(pstSni, iId);

  g_variant_builder_init(&stChildren, G_VARIANT_TYPE("av"));
  if (0 != iDepth)
  {
    gint32 iNextDepth = (iDepth > 0) ? (iDepth - 1) : -1;
    if (YW_SNI_ID_ROOT == iId)
    {
      static const gint32 s_aiRootIds[] = {
          YW_SNI_ID_TOGGLE_LANG, YW_SNI_ID_TOGGLE_VOICE, YW_SNI_ID_SEP_1,
          YW_SNI_ID_COPY_LAST,   YW_SNI_ID_DRAFTS_SUB,   YW_SNI_ID_SEP_2,
          YW_SNI_ID_OPEN_PANEL,  YW_SNI_ID_OPEN_SHARE,   YW_SNI_ID_AUTOSTART,
          YW_SNI_ID_CHECK_UPDATE, YW_SNI_ID_SEP_3,       YW_SNI_ID_QUIT};
      size_t uI = 0u;
      for (uI = 0u; uI < (sizeof(s_aiRootIds) / sizeof(s_aiRootIds[0])); uI++)
      {
        g_variant_builder_add(&stChildren, "v",
                              yw_sni__build_menu_node(pstSni, s_aiRootIds[uI], iNextDepth));
      }
    }
    else if (YW_SNI_ID_DRAFTS_SUB == iId)
    {
      uint32_t uI = 0u;
      for (uI = 0u; uI < pstSni->stMenu.u8DraftCount; uI++)
      {
        g_variant_builder_add(
            &stChildren, "v",
            yw_sni__build_menu_node(pstSni, (gint32)(YW_SNI_ID_DRAFT_BASE + uI), iNextDepth));
      }
      if (pstSni->stMenu.u8DraftCount > 0u)
      {
        g_variant_builder_add(&stChildren, "v",
                              yw_sni__build_menu_node(pstSni, YW_SNI_ID_DRAFT_SEP, iNextDepth));
        g_variant_builder_add(&stChildren, "v",
                              yw_sni__build_menu_node(pstSni, YW_SNI_ID_DRAFT_CLEAR, iNextDepth));
      }
    }
  }
  return g_variant_new("(i@a{sv}@av)", iId, pstProps, g_variant_builder_end(&stChildren));
}

static void yw_sni__handle_sni_method(dm_io GDBusConnection *pstConn, dm_in const gchar *pcSender,
                                      dm_in const gchar *pcObjPath, dm_in const gchar *pcIface,
                                      dm_in const gchar *pcMethod, dm_in GVariant *pstParams,
                                      dm_io GDBusMethodInvocation *pstInv, dm_io gpointer pvUser)
{
  yw_tray_sni_t *pstSni = (yw_tray_sni_t *)pvUser;
  (void)pstConn;
  (void)pcSender;
  (void)pcObjPath;
  (void)pcIface;
  (void)pstParams;

  if (NULL != pstSni)
  {
    if ((0 == strcmp(pcMethod, "Activate")) && (NULL != pstSni->stCbs.pfOnActivate))
    {
      pstSni->stCbs.pfOnActivate(pstSni->stCbs.pvUser, YW_LNX_TAB_IME_VOICE);
    }
    else if ((0 == strcmp(pcMethod, "SecondaryActivate")) &&
             (NULL != pstSni->stCbs.pfOnToggleVoice))
    {
      pstSni->stCbs.pfOnToggleVoice(pstSni->stCbs.pvUser);
    }
  }
  g_dbus_method_invocation_return_value(pstInv, NULL);
}

static GVariant *yw_sni__handle_sni_get_prop(dm_io GDBusConnection *pstConn,
                                             dm_in const gchar *pcSender,
                                             dm_in const gchar *pcObjPath,
                                             dm_in const gchar *pcIface, dm_in const gchar *pcProp,
                                             dm_out GError **ppstErr, dm_io gpointer pvUser)
{
  yw_tray_sni_t *pstSni = (yw_tray_sni_t *)pvUser;
  (void)pstConn;
  (void)pcSender;
  (void)pcObjPath;
  (void)pcIface;
  (void)ppstErr;

  if (NULL == pstSni)
  {
    return NULL;
  }
  if (0 == strcmp(pcProp, "Category"))
  {
    return g_variant_new_string("ApplicationStatus");
  }
  if (0 == strcmp(pcProp, "Id"))
  {
    return g_variant_new_string("yiwei-ime");
  }
  if (0 == strcmp(pcProp, "Title"))
  {
    return g_variant_new_string("一苇");
  }
  if (0 == strcmp(pcProp, "Status"))
  {
    return g_variant_new_string("Active");
  }
  if (0 == strcmp(pcProp, "WindowId"))
  {
    return g_variant_new_uint32(0u);
  }
  if (0 == strcmp(pcProp, "IconName"))
  {
    return g_variant_new_string(yw_tray_sni_icon_name(pstSni->bDarkTheme));
  }
  if (0 == strcmp(pcProp, "IconPixmap"))
  {
    return yw_sni__build_icon_pixmap(pstSni);
  }
  if (0 == strcmp(pcProp, "IconThemePath"))
  {
    return g_variant_new_string(pstSni->acIconThemePath);
  }
  if ((0 == strcmp(pcProp, "OverlayIconName")) || (0 == strcmp(pcProp, "AttentionIconName")))
  {
    return g_variant_new_string("");
  }
  if (0 == strcmp(pcProp, "OverlayIconPixmap"))
  {
    return yw_sni__build_overlay_pixmap(&pstSni->stBadge);
  }
  if (0 == strcmp(pcProp, "ItemIsMenu"))
  {
    return g_variant_new_boolean(FALSE);
  }
  if (0 == strcmp(pcProp, "Menu"))
  {
    return g_variant_new_object_path(YW_SNI_MENU_PATH);
  }
  if (0 == strcmp(pcProp, "ToolTip"))
  {
    GVariantBuilder stEmpty;
    g_variant_builder_init(&stEmpty, G_VARIANT_TYPE("a(iiay)"));
    return g_variant_new("(s@a(iiay)ss)", yw_tray_sni_icon_name(pstSni->bDarkTheme),
                         g_variant_builder_end(&stEmpty), "一苇", "点击打开设置面板");
  }
  return NULL;
}

static void yw_sni__dispatch_menu_click(dm_io yw_tray_sni_t *pstSni, dm_in gint32 iId)
{
  if (NULL == pstSni)
  {
    return;
  }
  if (NULL != pstSni->pstCancel)
  {
    g_cancellable_cancel(pstSni->pstCancel);
    g_object_unref(pstSni->pstCancel);
    pstSni->pstCancel = NULL;
  }
  if ((YW_SNI_ID_TOGGLE_LANG == iId) && (NULL != pstSni->stCbs.pfOnToggleLang))
  {
    pstSni->stCbs.pfOnToggleLang(pstSni->stCbs.pvUser);
  }
  else if ((YW_SNI_ID_TOGGLE_VOICE == iId) && (NULL != pstSni->stCbs.pfOnToggleVoice))
  {
    pstSni->stCbs.pfOnToggleVoice(pstSni->stCbs.pvUser);
  }
  else if ((YW_SNI_ID_COPY_LAST == iId) && (NULL != pstSni->stCbs.pfOnCopyDraft))
  {
    pstSni->stCbs.pfOnCopyDraft(pstSni->stCbs.pvUser, 0u);
  }
  else if ((YW_SNI_ID_DRAFT_CLEAR == iId) && (NULL != pstSni->stCbs.pfOnClearDrafts))
  {
    pstSni->stCbs.pfOnClearDrafts(pstSni->stCbs.pvUser);
  }
  else if ((iId >= YW_SNI_ID_DRAFT_BASE) &&
           (iId < (gint32)(YW_SNI_ID_DRAFT_BASE + YW_SHELL_VOICE_DRAFT_MAX_ITEMS)) &&
           (NULL != pstSni->stCbs.pfOnCopyDraft))
  {
    pstSni->stCbs.pfOnCopyDraft(pstSni->stCbs.pvUser, (uint32_t)(iId - YW_SNI_ID_DRAFT_BASE));
  }
  else if ((YW_SNI_ID_OPEN_PANEL == iId) && (NULL != pstSni->stCbs.pfOnActivate))
  {
    pstSni->stCbs.pfOnActivate(pstSni->stCbs.pvUser, YW_LNX_TAB_IME_VOICE);
  }
  else if ((YW_SNI_ID_OPEN_SHARE == iId) && (NULL != pstSni->stCbs.pfOnActivate))
  {
    pstSni->stCbs.pfOnActivate(pstSni->stCbs.pvUser, YW_LNX_TAB_FILE_SHARE);
  }
  else if ((YW_SNI_ID_AUTOSTART == iId) && (NULL != pstSni->stCbs.pfOnToggleAutostart))
  {
    pstSni->stCbs.pfOnToggleAutostart(pstSni->stCbs.pvUser);
  }
  else if ((YW_SNI_ID_CHECK_UPDATE == iId) && (NULL != pstSni->stCbs.pfOnCheckUpdate))
  {
    pstSni->stCbs.pfOnCheckUpdate(pstSni->stCbs.pvUser);
  }
  else if ((YW_SNI_ID_QUIT == iId) && (NULL != pstSni->stCbs.pfOnQuit))
  {
    pstSni->stCbs.pfOnQuit(pstSni->stCbs.pvUser);
  }
}

static void yw_sni__handle_menu_method(dm_io GDBusConnection *pstConn, dm_in const gchar *pcSender,
                                       dm_in const gchar *pcObjPath, dm_in const gchar *pcIface,
                                       dm_in const gchar *pcMethod, dm_in GVariant *pstParams,
                                       dm_io GDBusMethodInvocation *pstInv, dm_io gpointer pvUser)
{
  yw_tray_sni_t *pstSni = (yw_tray_sni_t *)pvUser;
  (void)pstConn;
  (void)pcSender;
  (void)pcObjPath;
  (void)pcIface;

  if (NULL == pstSni)
  {
    g_dbus_method_invocation_return_value(pstInv, NULL);
    return;
  }
  if (0 == strcmp(pcMethod, "GetLayout"))
  {
    gint32 iParent = 0;
    gint32 iDepth = -1;
    g_variant_get(pstParams, "(ii@as)", &iParent, &iDepth, NULL);
    g_dbus_method_invocation_return_value(
        pstInv,
        g_variant_new("(u@(ia{sv}av))", pstSni->u32Revision,
                      yw_sni__build_menu_node(pstSni, iParent, iDepth)));
  }
  else if (0 == strcmp(pcMethod, "GetGroupProperties"))
  {
    GVariantIter *pstIter = NULL;
    GVariantBuilder stOut;
    gint32 iId = 0;
    g_variant_get(pstParams, "(ai@as)", &pstIter, NULL);
    g_variant_builder_init(&stOut, G_VARIANT_TYPE("a(ia{sv})"));
    while (g_variant_iter_loop(pstIter, "i", &iId))
    {
      g_variant_builder_add(&stOut, "(i@a{sv})", iId, yw_sni__menu_item_props(pstSni, iId));
    }
    g_variant_iter_free(pstIter);
    g_dbus_method_invocation_return_value(pstInv,
                                          g_variant_new("(@a(ia{sv}))", g_variant_builder_end(&stOut)));
  }
  else if (0 == strcmp(pcMethod, "GetProperty"))
  {
    g_dbus_method_invocation_return_value(pstInv,
                                          g_variant_new("(v)", g_variant_new_string("")));
  }
  else if (0 == strcmp(pcMethod, "Event"))
  {
    gint32 iId = 0;
    const gchar *pcEvId = NULL;
    GVariant *pstData = NULL;
    guint32 uTs = 0u;
    g_variant_get(pstParams, "(i&svu)", &iId, &pcEvId, &pstData, &uTs);
    if ((NULL != pcEvId) && (0 == strcmp(pcEvId, "clicked")))
    {
      yw_sni__dispatch_menu_click(pstSni, iId);
    }
    if (NULL != pstData)
    {
      g_variant_unref(pstData);
    }
    g_dbus_method_invocation_return_value(pstInv, NULL);
  }
  else if (0 == strcmp(pcMethod, "EventGroup"))
  {
    GVariantIter *pstIter = NULL;
    gint32 iId = 0;
    const gchar *pcEvId = NULL;
    GVariant *pstData = NULL;
    guint32 uTs = 0u;
    GVariantBuilder stErrs;
    g_variant_get(pstParams, "(a(isvu))", &pstIter);
    while (g_variant_iter_loop(pstIter, "(i&svu)", &iId, &pcEvId, &pstData, &uTs))
    {
      if ((NULL != pcEvId) && (0 == strcmp(pcEvId, "clicked")))
      {
        yw_sni__dispatch_menu_click(pstSni, iId);
      }
    }
    g_variant_iter_free(pstIter);
    g_variant_builder_init(&stErrs, G_VARIANT_TYPE("ai"));
    g_dbus_method_invocation_return_value(pstInv, g_variant_new("(@ai)", g_variant_builder_end(&stErrs)));
  }
  else if (0 == strcmp(pcMethod, "AboutToShow"))
  {
    g_dbus_method_invocation_return_value(pstInv, g_variant_new("(b)", FALSE));
  }
  else if (0 == strcmp(pcMethod, "AboutToShowGroup"))
  {
    GVariantBuilder stA;
    GVariantBuilder stB;
    g_variant_builder_init(&stA, G_VARIANT_TYPE("ai"));
    g_variant_builder_init(&stB, G_VARIANT_TYPE("ai"));
    g_dbus_method_invocation_return_value(
        pstInv, g_variant_new("(@ai@ai)", g_variant_builder_end(&stA), g_variant_builder_end(&stB)));
  }
  else
  {
    g_dbus_method_invocation_return_value(pstInv, NULL);
  }
}

static GVariant *yw_sni__handle_menu_get_prop(dm_io GDBusConnection *pstConn,
                                              dm_in const gchar *pcSender,
                                              dm_in const gchar *pcObjPath,
                                              dm_in const gchar *pcIface, dm_in const gchar *pcProp,
                                              dm_out GError **ppstErr, dm_io gpointer pvUser)
{
  yw_tray_sni_t *pstSni = (yw_tray_sni_t *)pvUser;
  (void)pstConn;
  (void)pcSender;
  (void)pcObjPath;
  (void)pcIface;
  (void)ppstErr;

  if (0 == strcmp(pcProp, "Version"))
  {
    return g_variant_new_uint32(3u);
  }
  if (0 == strcmp(pcProp, "TextDirection"))
  {
    return g_variant_new_string("ltr");
  }
  if (0 == strcmp(pcProp, "Status"))
  {
    return g_variant_new_string("normal");
  }
  if (0 == strcmp(pcProp, "IconThemePath"))
  {
    GVariantBuilder stB;
    g_variant_builder_init(&stB, G_VARIANT_TYPE("as"));
    if ((NULL != pstSni) && ('\0' != pstSni->acIconThemePath[0]))
    {
      g_variant_builder_add(&stB, "s", pstSni->acIconThemePath);
    }
    return g_variant_builder_end(&stB);
  }
  return NULL;
}

static void yw_sni__register_with_watcher(dm_io yw_tray_sni_t *pstSni)
{
  if ((NULL == pstSni) || (NULL == pstSni->pstConn) || (0u == pstSni->bRegistered) ||
      (0u == pstSni->u32BusNameId) || (0u == pstSni->bBusNameOwned) ||
      (0u == pstSni->bWatcherOnline) || ('\0' == pstSni->acBusName[0]))
  {
    return;
  }
  g_dbus_connection_call(pstSni->pstConn, YW_SNI_WATCHER_BUS, YW_SNI_WATCHER_PATH,
                         YW_SNI_WATCHER_BUS, "RegisterStatusNotifierItem",
                         g_variant_new("(s)", pstSni->acBusName), NULL, G_DBUS_CALL_FLAGS_NONE,
                         2000, NULL, NULL, NULL);
}

static void yw_sni__on_name_acquired(dm_io GDBusConnection *pstConn, dm_in const gchar *pcName,
                                     dm_io gpointer pvUser)
{
  yw_tray_sni_t *pstSni = (yw_tray_sni_t *)pvUser;
  (void)pstConn;
  if ((NULL == pstSni) || (0u == pstSni->bRegistered) || (0u == pstSni->u32BusNameId) ||
      ('\0' == pstSni->acBusName[0]) || (NULL == pcName) || (0 != strcmp(pcName, pstSni->acBusName)))
  {
    return;
  }
  pstSni->bBusNameOwned = 1u;
  yw_sni__register_with_watcher(pstSni);
}

static void yw_sni__on_name_lost(dm_io GDBusConnection *pstConn, dm_in const gchar *pcName,
                                 dm_io gpointer pvUser)
{
  yw_tray_sni_t *pstSni = (yw_tray_sni_t *)pvUser;
  (void)pstConn;
  (void)pcName;
  if (NULL != pstSni)
  {
    pstSni->bBusNameOwned = 0u;
  }
}

static void yw_sni__on_watcher_appeared(dm_io GDBusConnection *pstConn, dm_in const gchar *pcName,
                                        dm_in const gchar *pcOwner, dm_io gpointer pvUser)
{
  yw_tray_sni_t *pstSni = (yw_tray_sni_t *)pvUser;
  (void)pstConn;
  (void)pcName;
  (void)pcOwner;
  if (NULL != pstSni)
  {
    pstSni->bWatcherOnline = 1u;
    if ((0u != pstSni->bRegistered) && (0u != pstSni->u32BusNameId) &&
        ('\0' != pstSni->acBusName[0]))
    {
      yw_sni__register_with_watcher(pstSni);
    }
  }
}

static void yw_sni__on_watcher_vanished(dm_io GDBusConnection *pstConn, dm_in const gchar *pcName,
                                        dm_io gpointer pvUser)
{
  yw_tray_sni_t *pstSni = (yw_tray_sni_t *)pvUser;
  (void)pstConn;
  (void)pcName;
  if (NULL != pstSni)
  {
    pstSni->bWatcherOnline = 0u;
  }
}

static void yw_sni__apply_color_scheme(dm_io yw_tray_sni_t *pstSni, dm_in guint32 uScheme,
                                       dm_in uint8_t bForceNotify)
{
  uint8_t bDark = (1u == uScheme) ? 1u : 0u;
  int bChanged = 0;

  if (NULL == pstSni)
  {
    return;
  }
  bChanged = (pstSni->bDarkTheme != bDark) ? 1 : 0;
  if ((0 == bChanged) && (0u == bForceNotify))
  {
    return;
  }
  pstSni->bDarkTheme = bDark;
  pstSni->bPortalSynced = 1u;
  if ((0 != bChanged) && (NULL != pstSni->pstConn) && (0u != pstSni->bRegistered))
  {
    (void)g_dbus_connection_emit_signal(pstSni->pstConn, NULL, YW_SNI_OBJ_PATH,
                                        "org.kde.StatusNotifierItem", "NewIcon", NULL, NULL);
  }
  if (NULL != pstSni->stCbs.pfOnThemeChanged)
  {
    pstSni->stCbs.pfOnThemeChanged(pstSni->stCbs.pvUser, bDark);
  }
}

static void yw_sni__on_portal_changed(dm_io GDBusConnection *pstConn, dm_in const gchar *pcSender,
                                      dm_in const gchar *pcObjPath, dm_in const gchar *pcIface,
                                      dm_in const gchar *pcSignal, dm_in GVariant *pstParams,
                                      dm_io gpointer pvUser)
{
  yw_tray_sni_t *pstSni = (yw_tray_sni_t *)pvUser;
  const gchar *pcNs = NULL;
  const gchar *pcKey = NULL;
  GVariant *pstVal = NULL;
  (void)pstConn;
  (void)pcSender;
  (void)pcObjPath;
  (void)pcIface;
  (void)pcSignal;

  if ((NULL == pstSni) || (NULL == pstParams))
  {
    return;
  }
  g_variant_get(pstParams, "(&s&sv)", &pcNs, &pcKey, &pstVal);
  if ((NULL != pcNs) && (NULL != pcKey) && (NULL != pstVal) &&
      (0 == strcmp(pcNs, "org.freedesktop.appearance")) && (0 == strcmp(pcKey, "color-scheme")) &&
      g_variant_is_of_type(pstVal, G_VARIANT_TYPE_UINT32))
  {
    yw_sni__apply_color_scheme(pstSni, g_variant_get_uint32(pstVal), 0u);
  }
  if (NULL != pstVal)
  {
    g_variant_unref(pstVal);
  }
}

static void yw_sni__on_portal_read_done(dm_io GObject *pstSrc, dm_io GAsyncResult *pstRes,
                                        dm_io gpointer pvUser)
{
  yw_tray_sni_t *pstSni = (yw_tray_sni_t *)pvUser;
  GError *pstErr = NULL;
  GVariant *pstRet = g_dbus_connection_call_finish(G_DBUS_CONNECTION(pstSrc), pstRes, &pstErr);

  if (NULL != pstErr)
  {
    g_error_free(pstErr);
    return;
  }
  if (NULL == pstRet)
  {
    return;
  }
  if (NULL != pstSni)
  {
    GVariant *pstOuter = NULL;
    GVariant *pstInner = NULL;
    g_variant_get(pstRet, "(v)", &pstOuter);
    if (NULL != pstOuter)
    {
      if (g_variant_is_of_type(pstOuter, G_VARIANT_TYPE_VARIANT))
      {
        pstInner = g_variant_get_variant(pstOuter);
      }
      else
      {
        pstInner = g_variant_ref(pstOuter);
      }
      if ((NULL != pstInner) && g_variant_is_of_type(pstInner, G_VARIANT_TYPE_UINT32))
      {
        yw_sni__apply_color_scheme(pstSni, g_variant_get_uint32(pstInner),
                                   (0u == pstSni->bPortalSynced) ? 1u : 0u);
      }
      if (NULL != pstInner)
      {
        g_variant_unref(pstInner);
      }
      g_variant_unref(pstOuter);
    }
  }
  g_variant_unref(pstRet);
}

static int yw_sni__parse_json_pid(dm_in const char *pcJson, dm_out long *plPidOut)
{
  const char *pcP = NULL;
  long lVal = 0;
  int bHasDigit = 0;

  if ((NULL == pcJson) || (NULL == plPidOut))
  {
    return 0;
  }
  pcP = strstr(pcJson, "\"pid\"");
  if (NULL == pcP)
  {
    return 0;
  }
  pcP += 5;
  while ((' ' == *pcP) || ('\t' == *pcP) || ('\r' == *pcP) || ('\n' == *pcP))
  {
    pcP++;
  }
  if (':' != *pcP)
  {
    return 0;
  }
  pcP++;
  while ((' ' == *pcP) || ('\t' == *pcP) || ('\r' == *pcP) || ('\n' == *pcP))
  {
    pcP++;
  }
  while ((*pcP >= '0') && (*pcP <= '9'))
  {
    bHasDigit = 1;
    if (lVal > 4194304L)
    {
      return 0;
    }
    lVal = (lVal * 10L) + (long)(*pcP - '0');
    pcP++;
  }
  if ((0 == bHasDigit) || (lVal <= 0L) || (lVal > 4194304L))
  {
    return 0;
  }
  *plPidOut = lVal;
  return 1;
}

int yw_tray_sni_gnome_ext_active_path(dm_out char *pcOut, dm_in size_t uCap)
{
  const char *pcRun = NULL;
  int iWr = 0;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return -1;
  }
  pcOut[0] = '\0';
  pcRun = getenv("XDG_RUNTIME_DIR");
  if ((NULL != pcRun) && ('/' == pcRun[0]))
  {
    iWr = snprintf(pcOut, uCap, "%s/yiwei-gnome-ext.active", pcRun);
  }
  else
  {
    iWr = snprintf(pcOut, uCap, "/run/user/%lu/yiwei-gnome-ext.active", (unsigned long)geteuid());
  }
  if ((iWr <= 0) || ((size_t)iWr >= uCap))
  {
    pcOut[0] = '\0';
    return -1;
  }
  return 0;
}

int yw_tray_sni_probe_gnome_ext_active_ex(dm_in const char *pcActivePath,
                                          dm_in const char *pcExpectedComm)
{
  char acPath[512];
  char acBuf[512];
  char acCommPath[64];
  char acComm[64];
  struct stat stLstat;
  struct stat stFd;
  const char *pcNeedle = NULL;
  int iFd = -1;
  int iCommFd = -1;
  ssize_t nRd = 0;
  long lPid = 0;

  if ((NULL != pcActivePath) && ('\0' != pcActivePath[0]))
  {
    int iWr = snprintf(acPath, sizeof(acPath), "%s", pcActivePath);
    if ((iWr <= 0) || ((size_t)iWr >= sizeof(acPath)))
    {
      return 0;
    }
  }
  else if (0 != yw_tray_sni_gnome_ext_active_path(acPath, sizeof(acPath)))
  {
    return 0;
  }

  if (0 != lstat(acPath, &stLstat))
  {
    return 0;
  }
  if ((!S_ISREG(stLstat.st_mode)) || (stLstat.st_uid != geteuid()) ||
      (0u != (stLstat.st_mode & 0077u)))
  {
    return 0;
  }

  iFd = open(acPath, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
  if (iFd < 0)
  {
    return 0;
  }
  if ((0 != fstat(iFd, &stFd)) || (stFd.st_dev != stLstat.st_dev) ||
      (stFd.st_ino != stLstat.st_ino) || (!S_ISREG(stFd.st_mode)) || (stFd.st_uid != geteuid()) ||
      (0u != (stFd.st_mode & 0077u)) || (stFd.st_size <= 0) || (stFd.st_size > 4096))
  {
    (void)close(iFd);
    return 0;
  }
  nRd = read(iFd, acBuf, sizeof(acBuf) - 1u);
  (void)close(iFd);
  if (nRd <= 0)
  {
    return 0;
  }
  acBuf[(size_t)nRd] = '\0';

  if (0 == yw_sni__parse_json_pid(acBuf, &lPid))
  {
    return 0;
  }
  if (0 != kill((pid_t)lPid, 0))
  {
    return 0;
  }

  (void)snprintf(acCommPath, sizeof(acCommPath), "/proc/%ld/comm", lPid);
  iCommFd = open(acCommPath, O_RDONLY | O_CLOEXEC);
  if (iCommFd < 0)
  {
    return 0;
  }
  nRd = read(iCommFd, acComm, sizeof(acComm) - 1u);
  (void)close(iCommFd);
  if (nRd <= 0)
  {
    return 0;
  }
  acComm[(size_t)nRd] = '\0';
  while ((nRd > 0) && (('\n' == acComm[nRd - 1]) || ('\r' == acComm[nRd - 1])))
  {
    acComm[--nRd] = '\0';
  }
  pcNeedle = ((NULL != pcExpectedComm) && ('\0' != pcExpectedComm[0])) ? pcExpectedComm
                                                                       : "gnome-shell";
  return (NULL != strstr(acComm, pcNeedle)) ? 1 : 0;
}

int yw_tray_sni_probe_gnome_ext_active(dm_in const char *pcActivePath)
{
  return yw_tray_sni_probe_gnome_ext_active_ex(pcActivePath, "gnome-shell");
}

int yw_tray_sni_format_bus_name(dm_in unsigned long ulPid, dm_in uint32_t u32Seq,
                                dm_out char *pcOut, dm_in size_t uCap)
{
  int iWr = 0;

  if ((NULL == pcOut) || (0u == uCap) || (0ul == ulPid) || (0u == u32Seq))
  {
    return -1;
  }
  pcOut[0] = '\0';
  iWr = snprintf(pcOut, uCap, "org.kde.StatusNotifierItem-%lu-%u", ulPid, (unsigned int)u32Seq);
  if ((iWr <= 0) || ((size_t)iWr >= uCap))
  {
    pcOut[0] = '\0';
    return -1;
  }
  return 0;
}

static void yw_sni__register_objects(dm_io yw_tray_sni_t *pstSni)
{
  static const GDBusInterfaceVTable s_stSniVTable = {yw_sni__handle_sni_method,
                                                     yw_sni__handle_sni_get_prop, NULL, {0}};
  static const GDBusInterfaceVTable s_stMenuVTable = {yw_sni__handle_menu_method,
                                                      yw_sni__handle_menu_get_prop, NULL, {0}};

  if ((NULL == pstSni) || (0u != pstSni->bRegistered))
  {
    return;
  }
  pstSni->u32BusSeq++;
  if (0u == pstSni->u32BusSeq)
  {
    pstSni->u32BusSeq = 1u;
  }
  if (0 != yw_tray_sni_format_bus_name((unsigned long)getpid(), (uint32_t)pstSni->u32BusSeq,
                                       pstSni->acBusName, sizeof(pstSni->acBusName)))
  {
    return;
  }
  pstSni->bBusNameOwned = 0u;
  pstSni->bRegistered = 1u;

  if (NULL == pstSni->pstConn)
  {
    return;
  }
  if ((NULL != pstSni->pstSniInfo) && (0u == pstSni->uSniRegId))
  {
    pstSni->uSniRegId = g_dbus_connection_register_object(
        pstSni->pstConn, YW_SNI_OBJ_PATH, pstSni->pstSniInfo->interfaces[0], &s_stSniVTable, pstSni,
        NULL, NULL);
  }
  if ((NULL != pstSni->pstMenuInfo) && (0u == pstSni->uMenuRegId))
  {
    pstSni->uMenuRegId = g_dbus_connection_register_object(
        pstSni->pstConn, YW_SNI_MENU_PATH, pstSni->pstMenuInfo->interfaces[0], &s_stMenuVTable,
        pstSni, NULL, NULL);
  }
  if (0u == pstSni->u32BusNameId)
  {
    pstSni->u32BusNameId = g_bus_own_name_on_connection(
        pstSni->pstConn, pstSni->acBusName, G_BUS_NAME_OWNER_FLAGS_NONE, yw_sni__on_name_acquired,
        yw_sni__on_name_lost, pstSni, NULL);
  }
  if (0u == pstSni->uWatcherId)
  {
    pstSni->uWatcherId = g_bus_watch_name_on_connection(
        pstSni->pstConn, YW_SNI_WATCHER_BUS, G_BUS_NAME_WATCHER_FLAGS_NONE,
        yw_sni__on_watcher_appeared, yw_sni__on_watcher_vanished, pstSni, NULL);
  }
}

static void yw_sni__unregister_objects(dm_io yw_tray_sni_t *pstSni)
{
  if (NULL == pstSni)
  {
    return;
  }
  if ((NULL != pstSni->pstConn) && (0u != pstSni->bRegistered) && (0u != pstSni->uSniRegId))
  {
    (void)g_dbus_connection_emit_signal(pstSni->pstConn, NULL, YW_SNI_OBJ_PATH,
                                        "org.kde.StatusNotifierItem", "NewStatus",
                                        g_variant_new("(s)", "Passive"), NULL);
  }
  if (0u != pstSni->u32BusNameId)
  {
    g_bus_unown_name(pstSni->u32BusNameId);
    pstSni->u32BusNameId = 0u;
  }
  pstSni->bBusNameOwned = 0u;
  if (0u != pstSni->uWatcherId)
  {
    g_bus_unwatch_name(pstSni->uWatcherId);
    pstSni->uWatcherId = 0u;
  }
  pstSni->bWatcherOnline = 0u;
  if (NULL != pstSni->pstConn)
  {
    if (0u != pstSni->uSniRegId)
    {
      (void)g_dbus_connection_unregister_object(pstSni->pstConn, pstSni->uSniRegId);
      pstSni->uSniRegId = 0u;
    }
    if (0u != pstSni->uMenuRegId)
    {
      (void)g_dbus_connection_unregister_object(pstSni->pstConn, pstSni->uMenuRegId);
      pstSni->uMenuRegId = 0u;
    }
  }
  pstSni->acBusName[0] = '\0';
  pstSni->bRegistered = 0u;
}

void yw_tray_sni_set_registered(dm_io yw_tray_sni_t *pstSni, dm_in uint8_t bRegistered)
{
  uint8_t bWant = (0u != bRegistered) ? 1u : 0u;

  if ((NULL == pstSni) || (bWant == pstSni->bRegistered))
  {
    return;
  }
  if (0u != bWant)
  {
    yw_sni__register_objects(pstSni);
  }
  else
  {
    /* 仅注销 SNI/dbusmenu 与 watcher，完整保留 Portal color-scheme 主题监听 */
    yw_sni__unregister_objects(pstSni);
  }
}

yw_tray_sni_t *yw_tray_sni_create_offline(dm_in const yw_tray_sni_cbs_st *pstCbs)
{
  yw_tray_sni_t *pstSni = (yw_tray_sni_t *)calloc(1u, sizeof(*pstSni));
  if (NULL == pstSni)
  {
    return NULL;
  }
  if (NULL != pstCbs)
  {
    pstSni->stCbs = *pstCbs;
  }
  pstSni->u32Revision = 1u;
  yw_tray_sni_build_menu_snapshot(NULL, 0u, &pstSni->stMenu);
  return pstSni;
}

yw_tray_sni_t *yw_tray_sni_create(dm_in const yw_tray_sni_cbs_st *pstCbs,
                                  dm_in const char *pcIconThemePath)
{
  yw_tray_sni_t *pstSni = NULL;
  GError *pstErr = NULL;

  pstSni = (yw_tray_sni_t *)calloc(1u, sizeof(*pstSni));
  if (NULL == pstSni)
  {
    return NULL;
  }
  if (NULL != pstCbs)
  {
    pstSni->stCbs = *pstCbs;
  }
  pstSni->u32Revision = 1u;
  pstSni->bDarkTheme = 0u;
  yw_tray_sni_build_menu_snapshot(NULL, 0u, &pstSni->stMenu);
  (void)yw_tray_sni_resolve_icon_dir(pstSni->acAssetDir, sizeof(pstSni->acAssetDir));
  if ((NULL != pcIconThemePath) && ('\0' != pcIconThemePath[0]))
  {
    (void)snprintf(pstSni->acIconThemePath, sizeof(pstSni->acIconThemePath), "%s", pcIconThemePath);
  }
  else if (0 != yw_sni__has_default_hicolor_symbolic())
  {
    /* 标准 hicolor symbolic 图标已安装：留空 IconThemePath 走 GNOME 默认主题自动着色 */
    pstSni->acIconThemePath[0] = '\0';
  }
  else
  {
    (void)snprintf(pstSni->acIconThemePath, sizeof(pstSni->acIconThemePath), "%s",
                   pstSni->acAssetDir);
  }

  pstSni->pstConn = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &pstErr);
  if (NULL != pstErr)
  {
    g_error_free(pstErr);
    pstErr = NULL;
  }
  if (NULL == pstSni->pstConn)
  {
    return pstSni; /* 无 D-Bus 会话时安全降级，可通过 yiwei-ctl panel 打开面板 */
  }

  pstSni->pstSniInfo = g_dbus_node_info_new_for_xml(s_acSniXml, NULL);
  pstSni->pstMenuInfo = g_dbus_node_info_new_for_xml(s_acMenuXml, NULL);
  if (0 == yw_tray_sni_probe_gnome_ext_active(NULL))
  {
    yw_sni__register_objects(pstSni);
  }

  pstSni->pstCancel = g_cancellable_new();
  pstSni->uPortalSubId = g_dbus_connection_signal_subscribe(
      pstSni->pstConn, YW_SNI_PORTAL_BUS, YW_SNI_PORTAL_IFACE, "SettingChanged",
      YW_SNI_PORTAL_PATH, "org.freedesktop.appearance", G_DBUS_SIGNAL_FLAGS_NONE,
      yw_sni__on_portal_changed, pstSni, NULL);
  g_dbus_connection_call(pstSni->pstConn, YW_SNI_PORTAL_BUS, YW_SNI_PORTAL_PATH,
                         YW_SNI_PORTAL_IFACE, "Read",
                         g_variant_new("(ss)", "org.freedesktop.appearance", "color-scheme"),
                         G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 1500, pstSni->pstCancel,
                         yw_sni__on_portal_read_done, pstSni);
  return pstSni;
}

void yw_tray_sni_destroy(dm_io yw_tray_sni_t *pstSni)
{
  if (NULL == pstSni)
  {
    return;
  }
  if (NULL != pstSni->pstCancel)
  {
    g_cancellable_cancel(pstSni->pstCancel);
    g_object_unref(pstSni->pstCancel);
    pstSni->pstCancel = NULL;
  }
  yw_sni__unregister_objects(pstSni);
  if (NULL != pstSni->pstConn)
  {
    if (0u != pstSni->uPortalSubId)
    {
      g_dbus_connection_signal_unsubscribe(pstSni->pstConn, pstSni->uPortalSubId);
      pstSni->uPortalSubId = 0u;
    }
    g_object_unref(pstSni->pstConn);
    pstSni->pstConn = NULL;
  }
  if (NULL != pstSni->pstSniInfo)
  {
    g_dbus_node_info_unref(pstSni->pstSniInfo);
  }
  if (NULL != pstSni->pstMenuInfo)
  {
    g_dbus_node_info_unref(pstSni->pstMenuInfo);
  }
  free(pstSni);
}

void yw_tray_sni_update(dm_io yw_tray_sni_t *pstSni, dm_in const yw_linux_panel_model_st *pstPanel,
                        dm_in uint8_t bAutostart)
{
  yw_linux_badge_state_st stNewBadge;
  int bBadgeChanged = 0;

  if ((NULL == pstSni) || (NULL == pstPanel))
  {
    return;
  }
  stNewBadge = yw_linux_panel_badge(pstPanel);
  bBadgeChanged = (0 != memcmp(&stNewBadge, &pstSni->stBadge, sizeof(stNewBadge))) ? 1 : 0;
  pstSni->stBadge = stNewBadge;
  yw_tray_sni_build_menu_snapshot(pstPanel, bAutostart, &pstSni->stMenu);
  pstSni->u32Revision++;

  if ((NULL != pstSni->pstConn) && (0u != pstSni->bRegistered))
  {
    if (0 != bBadgeChanged)
    {
      (void)g_dbus_connection_emit_signal(pstSni->pstConn, NULL, YW_SNI_OBJ_PATH,
                                          "org.kde.StatusNotifierItem", "NewOverlayIcon", NULL,
                                          NULL);
    }
    (void)g_dbus_connection_emit_signal(pstSni->pstConn, NULL, YW_SNI_MENU_PATH,
                                        "com.canonical.dbusmenu", "LayoutUpdated",
                                        g_variant_new("(ui)", pstSni->u32Revision, 0), NULL);
  }
}

uint8_t yw_tray_sni_is_watcher_online(dm_in const yw_tray_sni_t *pstSni)
{
  return (NULL != pstSni) ? pstSni->bWatcherOnline : 0u;
}

uint8_t yw_tray_sni_is_registered(dm_in const yw_tray_sni_t *pstSni)
{
  return (NULL != pstSni) ? pstSni->bRegistered : 0u;
}

uint32_t yw_tray_sni_bus_seq(dm_in const yw_tray_sni_t *pstSni)
{
  return (NULL != pstSni) ? (uint32_t)pstSni->u32BusSeq : 0u;
}

const char *yw_tray_sni_bus_name(dm_in const yw_tray_sni_t *pstSni)
{
  return (NULL != pstSni) ? pstSni->acBusName : "";
}
