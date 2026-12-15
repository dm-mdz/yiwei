/**
 ******************************************************************************
 * @file    yw_tools_topo.c
 * @brief   一苇工具 74px/240px 实心 OS 剪影拓扑画布解析、连通性检测与抗锯齿绘制实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "yw_tools_topo.h"
#include "yw_win_common.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ==================== 动态加载 gdiplus.dll 扁平 C API（零链接依赖） ==================== */

typedef struct yw_topo_gdip_in
{
  UINT32 u32Version;
  void *pvDebugCb;
  BOOL bSuppressBgThread;
  BOOL bSuppressExtCodecs;
} yw_topo_gdip_in_st;

typedef struct yw_topo_gp_ptf
{
  float fX;
  float fY;
} yw_topo_gp_ptf_st;

typedef int(WINAPI *yw_gp_startup_fn)(ULONG_PTR *, const yw_topo_gdip_in_st *, void *);
typedef int(WINAPI *yw_gp_from_hdc_fn)(HDC, void **);
typedef int(WINAPI *yw_gp_del_gfx_fn)(void *);
typedef int(WINAPI *yw_gp_set_smooth_fn)(void *, int);
typedef int(WINAPI *yw_gp_create_path_fn)(int, void **);
typedef int(WINAPI *yw_gp_del_path_fn)(void *);
typedef int(WINAPI *yw_gp_path_fig_fn)(void *);
typedef int(WINAPI *yw_gp_add_poly_fn)(void *, const yw_topo_gp_ptf_st *, int);
typedef int(WINAPI *yw_gp_add_bez_fn)(void *, float, float, float, float, float, float, float,
                                      float);
typedef int(WINAPI *yw_gp_add_ellipse_fn)(void *, float, float, float, float);
typedef int(WINAPI *yw_gp_create_fill_fn)(uint32, void **);
typedef int(WINAPI *yw_gp_del_brush_fn)(void *);
typedef int(WINAPI *yw_gp_fill_path_fn)(void *, void *, void *);
typedef int(WINAPI *yw_gp_create_pen_fn)(uint32, float, int, void **);
typedef int(WINAPI *yw_gp_del_pen_fn)(void *);
typedef int(WINAPI *yw_gp_set_cap_fn)(void *, int);
typedef int(WINAPI *yw_gp_draw_line_fn)(void *, void *, float, float, float, float);

typedef struct yw_topo_gdip_api
{
  int bInitTried;
  int bReady;
  ULONG_PTR uToken;
  yw_gp_from_hdc_fn pfFromHdc;
  yw_gp_del_gfx_fn pfDelGfx;
  yw_gp_set_smooth_fn pfSetSmooth;
  yw_gp_create_path_fn pfCreatePath;
  yw_gp_del_path_fn pfDelPath;
  yw_gp_path_fig_fn pfStartFig;
  yw_gp_path_fig_fn pfCloseFig;
  yw_gp_add_poly_fn pfAddPoly;
  yw_gp_add_bez_fn pfAddBez;
  yw_gp_add_ellipse_fn pfAddEllipse;
  yw_gp_create_fill_fn pfCreateFill;
  yw_gp_del_brush_fn pfDelBrush;
  yw_gp_fill_path_fn pfFillPath;
  yw_gp_create_pen_fn pfCreatePen;
  yw_gp_del_pen_fn pfDelPen;
  yw_gp_set_cap_fn pfSetStartCap;
  yw_gp_set_cap_fn pfSetEndCap;
  yw_gp_draw_line_fn pfDrawLine;
} yw_topo_gdip_api_st;

static yw_topo_gdip_api_st g_stTopoGp = {0};

static int yw__topo_gp_ensure(void)
{
  HMODULE hMod = NULL;
  yw_gp_startup_fn pfStart = NULL;
  yw_topo_gdip_in_st stIn;

  if (0 != g_stTopoGp.bInitTried)
  {
    return g_stTopoGp.bReady;
  }
  g_stTopoGp.bInitTried = 1;
  hMod = LoadLibraryW(L"gdiplus.dll");
  if (NULL == hMod)
  {
    return 0;
  }
  pfStart = (yw_gp_startup_fn)(void *)GetProcAddress(hMod, "GdiplusStartup");
  g_stTopoGp.pfFromHdc = (yw_gp_from_hdc_fn)(void *)GetProcAddress(hMod, "GdipCreateFromHDC");
  g_stTopoGp.pfDelGfx = (yw_gp_del_gfx_fn)(void *)GetProcAddress(hMod, "GdipDeleteGraphics");
  g_stTopoGp.pfSetSmooth =
      (yw_gp_set_smooth_fn)(void *)GetProcAddress(hMod, "GdipSetSmoothingMode");
  g_stTopoGp.pfCreatePath = (yw_gp_create_path_fn)(void *)GetProcAddress(hMod, "GdipCreatePath");
  g_stTopoGp.pfDelPath = (yw_gp_del_path_fn)(void *)GetProcAddress(hMod, "GdipDeletePath");
  g_stTopoGp.pfStartFig = (yw_gp_path_fig_fn)(void *)GetProcAddress(hMod, "GdipStartPathFigure");
  g_stTopoGp.pfCloseFig = (yw_gp_path_fig_fn)(void *)GetProcAddress(hMod, "GdipClosePathFigure");
  g_stTopoGp.pfAddPoly = (yw_gp_add_poly_fn)(void *)GetProcAddress(hMod, "GdipAddPathPolygon");
  g_stTopoGp.pfAddBez = (yw_gp_add_bez_fn)(void *)GetProcAddress(hMod, "GdipAddPathBezier");
  g_stTopoGp.pfAddEllipse =
      (yw_gp_add_ellipse_fn)(void *)GetProcAddress(hMod, "GdipAddPathEllipse");
  g_stTopoGp.pfCreateFill =
      (yw_gp_create_fill_fn)(void *)GetProcAddress(hMod, "GdipCreateSolidFill");
  g_stTopoGp.pfDelBrush = (yw_gp_del_brush_fn)(void *)GetProcAddress(hMod, "GdipDeleteBrush");
  g_stTopoGp.pfFillPath = (yw_gp_fill_path_fn)(void *)GetProcAddress(hMod, "GdipFillPath");
  g_stTopoGp.pfCreatePen = (yw_gp_create_pen_fn)(void *)GetProcAddress(hMod, "GdipCreatePen1");
  g_stTopoGp.pfDelPen = (yw_gp_del_pen_fn)(void *)GetProcAddress(hMod, "GdipDeletePen");
  g_stTopoGp.pfSetStartCap =
      (yw_gp_set_cap_fn)(void *)GetProcAddress(hMod, "GdipSetPenStartCap");
  g_stTopoGp.pfSetEndCap = (yw_gp_set_cap_fn)(void *)GetProcAddress(hMod, "GdipSetPenEndCap");
  g_stTopoGp.pfDrawLine = (yw_gp_draw_line_fn)(void *)GetProcAddress(hMod, "GdipDrawLine");

  if ((NULL == pfStart) || (NULL == g_stTopoGp.pfFromHdc) || (NULL == g_stTopoGp.pfDelGfx) ||
      (NULL == g_stTopoGp.pfSetSmooth) || (NULL == g_stTopoGp.pfCreatePath) ||
      (NULL == g_stTopoGp.pfDelPath) || (NULL == g_stTopoGp.pfStartFig) ||
      (NULL == g_stTopoGp.pfCloseFig) || (NULL == g_stTopoGp.pfAddPoly) ||
      (NULL == g_stTopoGp.pfAddBez) || (NULL == g_stTopoGp.pfAddEllipse) ||
      (NULL == g_stTopoGp.pfCreateFill) || (NULL == g_stTopoGp.pfDelBrush) ||
      (NULL == g_stTopoGp.pfFillPath) || (NULL == g_stTopoGp.pfCreatePen) ||
      (NULL == g_stTopoGp.pfDelPen) || (NULL == g_stTopoGp.pfSetStartCap) ||
      (NULL == g_stTopoGp.pfSetEndCap) || (NULL == g_stTopoGp.pfDrawLine))
  {
    return 0;
  }
  memset(&stIn, 0, sizeof(stIn));
  stIn.u32Version = 1u;
  if (0 == pfStart(&g_stTopoGp.uToken, &stIn, NULL))
  {
    g_stTopoGp.bReady = 1;
  }
  return g_stTopoGp.bReady;
}

static uint32 yw__topo_argb(COLORREF cr, uint8 u8Alpha)
{
  return ((uint32)u8Alpha << 24u) | ((uint32)GetRValue(cr) << 16u) |
         ((uint32)GetGValue(cr) << 8u) | (uint32)GetBValue(cr);
}

static int yw__dpi_sc(int iVal, int iDpi)
{
  return (iVal * ((iDpi > 0) ? iDpi : 96) + 48) / 96;
}

/* ==================== 拓扑成员解析与自机去重 ==================== */

static void yw__topo_insert_fallback_self(dm_io yw_tools_topo_st *pT, dm_in uint8 u8SelfOs)
{
  uint32 uKeep = pT->u32PeerCnt;
  uint32 i = 0u;
  yw_tools_peer_st *pSelf = NULL;

  if (uKeep >= YW_TOOLS_PEER_MAX)
  {
    uKeep = YW_TOOLS_PEER_MAX - 1u;
  }
  for (i = uKeep; i > 0u; i--)
  {
    pT->astPeers[i] = pT->astPeers[i - 1u];
  }
  pSelf = &pT->astPeers[0];
  memset(pSelf, 0, sizeof(*pSelf));
  (void)snprintf(pSelf->acId, sizeof(pSelf->acId), "%s",
                 ('\0' != pT->acSelfId[0]) ? pT->acSelfId : "self");
  (void)snprintf(pSelf->acName, sizeof(pSelf->acName), "%s",
                 ('\0' != pT->acSelfName[0]) ? pT->acSelfName : "\xE8\xBF\x99\xE5\x8F\xB0");
  pSelf->u8Os = ((u8SelfOs >= 1u) && (u8SelfOs <= 3u)) ? u8SelfOs : 2u;
  pSelf->bIsSelf = 1;
  pSelf->bOnline = 1;
  pSelf->i32Gx = 0;
  pSelf->i32Gy = 0;
  pT->u32PeerCnt = uKeep + 1u;
}

void yw_tools_topo_init(dm_out yw_tools_topo_st *pstTopo)
{
  if (NULL == pstTopo)
  {
    return;
  }
  memset(pstTopo, 0, sizeof(*pstTopo));
  pstTopo->iDragPeerIdx = -1;
  yw__topo_insert_fallback_self(pstTopo, 2u);
}

static const char *yw__json_find_key(const char *pcObj, const char *pcEnd, const char *pcKey)
{
  char acPat[48];
  size_t uPatLen = 0u;
  const char *p = pcObj;
  (void)snprintf(acPat, sizeof(acPat), "\"%s\"", pcKey);
  uPatLen = strlen(acPat);
  while ((NULL != p) && (p < pcEnd))
  {
    const char *hit = strstr(p, acPat);
    const char *q = NULL;
    if ((NULL == hit) || (hit >= pcEnd))
    {
      return NULL;
    }
    q = hit + uPatLen;
    while ((q < pcEnd) && ((' ' == *q) || ('\t' == *q)))
    {
      q++;
    }
    if ((q < pcEnd) && (':' == *q))
    {
      return q + 1;
    }
    p = hit + uPatLen;
  }
  return NULL;
}

static void yw__json_read_str(const char *pcVal, const char *pcEnd, char *pcOut, size_t uCap)
{
  size_t uN = 0u;
  if ((NULL == pcOut) || (0u == uCap))
  {
    return;
  }
  pcOut[0] = '\0';
  if ((NULL == pcVal) || (pcVal >= pcEnd))
  {
    return;
  }
  while ((pcVal < pcEnd) && ((' ' == *pcVal) || ('\t' == *pcVal)))
  {
    pcVal++;
  }
  if ((pcVal >= pcEnd) || ('"' != *pcVal))
  {
    return;
  }
  pcVal++;
  while ((pcVal < pcEnd) && ('"' != *pcVal) && ((uN + 1u) < uCap))
  {
    if (('\\' == *pcVal) && ((pcVal + 1) < pcEnd))
    {
      pcVal++;
    }
    pcOut[uN++] = *pcVal++;
  }
  pcOut[uN] = '\0';
}

static int32 yw__json_read_i32(const char *pcVal, const char *pcEnd, int32 i32Def)
{
  if ((NULL == pcVal) || (pcVal >= pcEnd))
  {
    return i32Def;
  }
  while ((pcVal < pcEnd) && ((' ' == *pcVal) || ('\t' == *pcVal)))
  {
    pcVal++;
  }
  if (pcVal >= pcEnd)
  {
    return i32Def;
  }
  return (int32)strtol(pcVal, NULL, 10);
}

static int yw__json_read_bool(const char *pcVal, const char *pcEnd)
{
  if ((NULL == pcVal) || (pcVal >= pcEnd))
  {
    return 0;
  }
  while ((pcVal < pcEnd) && ((' ' == *pcVal) || ('\t' == *pcVal)))
  {
    pcVal++;
  }
  return ((pcVal + 4 <= pcEnd) && (0 == strncmp(pcVal, "true", 4u))) ? 1 : 0;
}

void yw_tools_topo_parse_snapshot(dm_io yw_tools_topo_st *pstTopo, dm_in const char *pcJson)
{
  const char *pcMemKey = NULL;
  const char *pcMemArr = NULL;
  const char *pcEnd = NULL;
  const char *pcCur = NULL;
  uint8 u8SelfOs = 2u;
  int bHasSelf = 0;

  if (NULL == pstTopo)
  {
    return;
  }
  pstTopo->u32PeerCnt = 0u;
  if ((NULL == pcJson) || ('\0' == pcJson[0]))
  {
    yw__topo_insert_fallback_self(pstTopo, 2u);
    return;
  }
  pcEnd = pcJson + strlen(pcJson);
  pcMemKey = yw__json_find_key(pcJson, pcEnd, "members");
  if (NULL != pcMemKey)
  {
    const char *pBracket = pcMemKey;
    while ((pBracket < pcEnd) && ((' ' == *pBracket) || ('\t' == *pBracket)))
    {
      pBracket++;
    }
    if ((pBracket < pcEnd) && ('[' == *pBracket))
    {
      pcMemArr = pBracket;
    }
  }
  {
    const char *pcHdrEnd = (NULL != pcMemKey) ? pcMemKey : pcEnd;
    const char *pcSelfName = yw__json_find_key(pcJson, pcHdrEnd, "self_name");
    yw__json_read_str(yw__json_find_key(pcJson, pcHdrEnd, "self_id"), pcHdrEnd, pstTopo->acSelfId,
                      sizeof(pstTopo->acSelfId));
    if (NULL != pcSelfName)
    {
      yw__json_read_str(pcSelfName, pcHdrEnd, pstTopo->acSelfName, sizeof(pstTopo->acSelfName));
    }
    else
    {
      yw__json_read_str(yw__json_find_key(pcJson, pcHdrEnd, "name"), pcHdrEnd, pstTopo->acSelfName,
                        sizeof(pstTopo->acSelfName));
    }
    u8SelfOs =
        (uint8)yw__json_read_i32(yw__json_find_key(pcJson, pcHdrEnd, "self_os"), pcHdrEnd, 2);
    yw__json_read_str(yw__json_find_key(pcJson, pcHdrEnd, "code"), pcHdrEnd, pstTopo->acCode,
                      sizeof(pstTopo->acCode));
    pstTopo->u16Port =
        (uint16)yw__json_read_i32(yw__json_find_key(pcJson, pcHdrEnd, "port"), pcHdrEnd, 47800);
  }

  if (NULL != pcMemArr)
  {
    pcCur = pcMemArr + 1;
    while ((pcCur < pcEnd) && (']' != *pcCur) && (pstTopo->u32PeerCnt < YW_TOOLS_PEER_MAX))
    {
      const char *pcObjS = strchr(pcCur, '{');
      const char *pcArrE = strchr(pcCur, ']');
      const char *pcObjE = (NULL != pcObjS) ? strchr(pcObjS, '}') : NULL;
      yw_tools_peer_st stTmp;
      int bMatchSelf = 0;

      if ((NULL == pcObjS) || (NULL == pcObjE) || (pcObjS >= pcEnd) ||
          ((NULL != pcArrE) && (pcArrE < pcObjS)))
      {
        break;
      }
      memset(&stTmp, 0, sizeof(stTmp));
      yw__json_read_str(yw__json_find_key(pcObjS, pcObjE, "id"), pcObjE, stTmp.acId,
                        sizeof(stTmp.acId));
      yw__json_read_str(yw__json_find_key(pcObjS, pcObjE, "name"), pcObjE, stTmp.acName,
                        sizeof(stTmp.acName));
      yw__json_read_str(yw__json_find_key(pcObjS, pcObjE, "ip"), pcObjE, stTmp.acIp,
                        sizeof(stTmp.acIp));
      stTmp.u16Port =
          (uint16)yw__json_read_i32(yw__json_find_key(pcObjS, pcObjE, "port"), pcObjE, 47800);
      stTmp.u8Os = (uint8)yw__json_read_i32(yw__json_find_key(pcObjS, pcObjE, "os"), pcObjE, 2);
      stTmp.bOnline = yw__json_read_bool(yw__json_find_key(pcObjS, pcObjE, "online"), pcObjE);
      stTmp.i32Gx = yw__json_read_i32(yw__json_find_key(pcObjS, pcObjE, "gx"), pcObjE, 1);
      stTmp.i32Gy = yw__json_read_i32(yw__json_find_key(pcObjS, pcObjE, "gy"), pcObjE, 0);

      if ('\0' != stTmp.acId[0])
      {
        bMatchSelf =
            (('\0' != pstTopo->acSelfId[0]) && (0 == strcmp(stTmp.acId, pstTopo->acSelfId))) ? 1
                                                                                             : 0;
        if (0 != bMatchSelf)
        {
          if (0 == bHasSelf)
          {
            stTmp.bIsSelf = 1;
            stTmp.bOnline = 1;
            bHasSelf = 1;
            if (('\0' == pstTopo->acSelfName[0]) && ('\0' != stTmp.acName[0]))
            {
              (void)snprintf(pstTopo->acSelfName, sizeof(pstTopo->acSelfName), "%s", stTmp.acName);
            }
            pstTopo->astPeers[pstTopo->u32PeerCnt++] = stTmp;
          }
        }
        else
        {
          pstTopo->astPeers[pstTopo->u32PeerCnt++] = stTmp;
        }
      }
      pcCur = pcObjE + 1;
    }
  }

  /* 仅当 members 中未命中 self_id 时才合成兜底本机卡片 */
  if (0 == bHasSelf)
  {
    yw__topo_insert_fallback_self(pstTopo, u8SelfOs);
  }
}

uint32 yw_tools_topo_online_peer_count(dm_in const yw_tools_topo_st *pstTopo)
{
  uint32 i = 0u;
  uint32 uCnt = 0u;
  if (NULL == pstTopo)
  {
    return 0u;
  }
  for (i = 0u; i < pstTopo->u32PeerCnt; i++)
  {
    if ((0 == pstTopo->astPeers[i].bIsSelf) && (0 != pstTopo->astPeers[i].bOnline))
    {
      uCnt++;
    }
  }
  return uCnt;
}

int yw_tools_topo_is_lonely_pos(dm_in const yw_tools_topo_st *pstTopo, dm_in int iSkipIdx,
                                dm_in int32 i32Gx, dm_in int32 i32Gy)
{
  uint32 i = 0u;
  if ((NULL == pstTopo) || (pstTopo->u32PeerCnt < 2u))
  {
    return 0;
  }
  for (i = 0u; i < pstTopo->u32PeerCnt; i++)
  {
    int32 dx = 0;
    int32 dy = 0;
    if ((int)i == iSkipIdx)
    {
      continue;
    }
    dx = pstTopo->astPeers[i].i32Gx - i32Gx;
    dy = pstTopo->astPeers[i].i32Gy - i32Gy;
    if (dx < 0)
    {
      dx = -dx;
    }
    if (dy < 0)
    {
      dy = -dy;
    }
    if (1 == (dx + dy))
    {
      return 0;
    }
  }
  return 1;
}

int yw_tools_topo_has_lonely_online(dm_in const yw_tools_topo_st *pstTopo)
{
  uint32 i = 0u;
  if ((NULL == pstTopo) || (pstTopo->u32PeerCnt < 2u))
  {
    return 0;
  }
  for (i = 0u; i < pstTopo->u32PeerCnt; i++)
  {
    const yw_tools_peer_st *pP = &pstTopo->astPeers[i];
    if ((0 != pP->bOnline || 0 != pP->bIsSelf) &&
        (0 != yw_tools_topo_is_lonely_pos(pstTopo, (int)i, pP->i32Gx, pP->i32Gy)))
    {
      return 1;
    }
  }
  return 0;
}

uint32 yw_tools_topo_prune_found(dm_in const yw_tools_topo_st *pstTopo,
                                 dm_io yw_tools_found_st *pstFound, dm_io uint32 *pu32FoundCnt)
{
  uint32 uIn = 0u;
  uint32 uOut = 0u;
  uint32 uRemoved = 0u;
  uint32 i = 0u;

  if ((NULL == pstTopo) || (NULL == pstFound) || (NULL == pu32FoundCnt))
  {
    return 0u;
  }
  uIn = *pu32FoundCnt;
  if (uIn > YW_TOOLS_FOUND_MAX)
  {
    uIn = YW_TOOLS_FOUND_MAX;
  }
  for (i = 0u; i < uIn; i++)
  {
    uint32 j = 0u;
    int bJoined = 0;
    for (j = 0u; j < pstTopo->u32PeerCnt; j++)
    {
      if (('\0' != pstFound[i].acId[0]) &&
          (0 == strcmp(pstFound[i].acId, pstTopo->astPeers[j].acId)))
      {
        bJoined = 1;
        break;
      }
    }
    if (0 != bJoined)
    {
      uRemoved++;
    }
    else
    {
      if (uOut != i)
      {
        pstFound[uOut] = pstFound[i];
      }
      uOut++;
    }
  }
  *pu32FoundCnt = uOut;
  return uRemoved;
}

/* ==================== 网格布局与抗锯齿剪影绘制 ==================== */

static void yw__topo_grid_metrics(dm_in const RECT *prc, dm_in const yw_tools_topo_st *pT,
                                  dm_in int iDpi, dm_out int *piOx, dm_out int *piOy,
                                  dm_out int *piStep, dm_out int *piSq)
{
  int iSq = yw__dpi_sc((0 != pT->bExpanded) ? 52 : 38, iDpi);
  int iGap = yw__dpi_sc((0 != pT->bExpanded) ? 18 : 12, iDpi);
  int iStep = iSq + iGap;
  int32 iMinX = 0, iMaxX = 0, iMinY = 0, iMaxY = 0;
  uint32 i = 0u;
  int iCx = (prc->left + prc->right) / 2;
  int iCy = (prc->top + prc->bottom - yw__dpi_sc((0 != pT->bExpanded) ? 24 : 14, iDpi)) / 2;

  for (i = 0u; i < pT->u32PeerCnt; i++)
  {
    if (0u == i)
    {
      iMinX = iMaxX = pT->astPeers[i].i32Gx;
      iMinY = iMaxY = pT->astPeers[i].i32Gy;
    }
    else
    {
      if (pT->astPeers[i].i32Gx < iMinX)
      {
        iMinX = pT->astPeers[i].i32Gx;
      }
      if (pT->astPeers[i].i32Gx > iMaxX)
      {
        iMaxX = pT->astPeers[i].i32Gx;
      }
      if (pT->astPeers[i].i32Gy < iMinY)
      {
        iMinY = pT->astPeers[i].i32Gy;
      }
      if (pT->astPeers[i].i32Gy > iMaxY)
      {
        iMaxY = pT->astPeers[i].i32Gy;
      }
    }
  }
  *piOx = iCx - (((iMinX + iMaxX) * iStep) / 2);
  *piOy = iCy - (((iMinY + iMaxY) * iStep) / 2);
  *piStep = iStep;
  *piSq = iSq;
}

static RECT yw__topo_card_rect(dm_in const RECT *prc, dm_in const yw_tools_topo_st *pT,
                               dm_in uint32 uIdx, dm_in int iDpi)
{
  int iOx = 0, iOy = 0, iStep = 50, iSq = 38;
  int iCx = 0, iCy = 0;
  RECT rc;

  yw__topo_grid_metrics(prc, pT, iDpi, &iOx, &iOy, &iStep, &iSq);
  if ((0 != pT->bDragging) && ((int)uIdx == pT->iDragPeerIdx))
  {
    iCx = pT->ptDragCur.x;
    iCy = pT->ptDragCur.y;
  }
  else
  {
    iCx = iOx + (pT->astPeers[uIdx].i32Gx * iStep);
    iCy = iOy + (pT->astPeers[uIdx].i32Gy * iStep);
  }
  rc.left = iCx - (iSq / 2);
  rc.top = iCy - (iSq / 2);
  rc.right = rc.left + iSq;
  rc.bottom = rc.top + iSq;
  return rc;
}

static yw_topo_gp_ptf_st yw__pt24(float fX, float fY, const RECT *prc)
{
  yw_topo_gp_ptf_st stPt;
  float fW = (float)(prc->right - prc->left);
  float fH = (float)(prc->bottom - prc->top);
  stPt.fX = (float)prc->left + (fX / 24.0f) * fW;
  stPt.fY = (float)prc->top + (fY / 24.0f) * fH;
  return stPt;
}

static void yw__gp_add_curve24(void *pPath, const RECT *prc, float x1, float y1, float cx1,
                               float cy1, float cx2, float cy2, float x2, float y2)
{
  yw_topo_gp_ptf_st p1 = yw__pt24(x1, y1, prc);
  yw_topo_gp_ptf_st c1 = yw__pt24(cx1, cy1, prc);
  yw_topo_gp_ptf_st c2 = yw__pt24(cx2, cy2, prc);
  yw_topo_gp_ptf_st p2 = yw__pt24(x2, y2, prc);
  (void)g_stTopoGp.pfAddBez(pPath, p1.fX, p1.fY, c1.fX, c1.fY, c2.fX, c2.fY, p2.fX, p2.fY);
}

static void yw__gp_add_oval24(void *pPath, const RECT *prc, float x, float y, float w, float h)
{
  float fW = (float)(prc->right - prc->left);
  float fH = (float)(prc->bottom - prc->top);
  (void)g_stTopoGp.pfAddEllipse(pPath, (float)prc->left + (x / 24.0f) * fW,
                                (float)prc->top + (y / 24.0f) * fH, (w / 24.0f) * fW,
                                (h / 24.0f) * fH);
}

static void yw__topo_draw_os_glyph_gp(dm_io void *pGfx, dm_in const RECT *prc, dm_in uint8 u8Os,
                                      dm_in COLORREF cr, dm_in uint8 u8Alpha)
{
  void *pPath = NULL;
  void *pBrush = NULL;

  /* 0 = FillModeAlternate (even-odd, 用于 Linux 小企鹅镂空肚皮/眼睛) */
  if (0 != g_stTopoGp.pfCreatePath(0, &pPath) || (NULL == pPath))
  {
    return;
  }

  if (2u == u8Os)
  {
    /* Windows：透视四格视窗（精确对齐 Mac yw_mac_share_map_view.m） */
    yw_topo_gp_ptf_st aTL[4] = {yw__pt24(3.5f, 5.8f, prc), yw__pt24(10.6f, 4.84f, prc),
                                yw__pt24(10.6f, 11.3f, prc), yw__pt24(3.5f, 11.3f, prc)};
    yw_topo_gp_ptf_st aTR[4] = {yw__pt24(12.0f, 4.65f, prc), yw__pt24(20.5f, 3.5f, prc),
                                yw__pt24(20.5f, 11.3f, prc), yw__pt24(12.0f, 11.3f, prc)};
    yw_topo_gp_ptf_st aBL[4] = {yw__pt24(3.5f, 12.7f, prc), yw__pt24(10.6f, 12.7f, prc),
                                yw__pt24(10.6f, 19.16f, prc), yw__pt24(3.5f, 18.2f, prc)};
    yw_topo_gp_ptf_st aBR[4] = {yw__pt24(12.0f, 12.7f, prc), yw__pt24(20.5f, 12.7f, prc),
                                yw__pt24(20.5f, 20.5f, prc), yw__pt24(12.0f, 19.35f, prc)};
    (void)g_stTopoGp.pfAddPoly(pPath, aTL, 4);
    (void)g_stTopoGp.pfAddPoly(pPath, aTR, 4);
    (void)g_stTopoGp.pfAddPoly(pPath, aBL, 4);
    (void)g_stTopoGp.pfAddPoly(pPath, aBR, 4);
  }
  else if (3u == u8Os)
  {
    /* Linux：镂空肚皮小企鹅 + 双眼 + 嘴 + 双脚 */
    yw_topo_gp_ptf_st aBeak[3] = {yw__pt24(10.6f, 7.9f, prc), yw__pt24(13.4f, 7.9f, prc),
                                  yw__pt24(12.0f, 9.5f, prc)};
    (void)g_stTopoGp.pfStartFig(pPath);
    yw__gp_add_curve24(pPath, prc, 12.0f, 2.7f, 9.4f, 2.7f, 7.9f, 4.5f, 7.9f, 7.0f);
    yw__gp_add_curve24(pPath, prc, 7.9f, 7.0f, 7.9f, 8.4f, 7.1f, 9.8f, 5.9f, 11.7f);
    yw__gp_add_curve24(pPath, prc, 5.9f, 11.7f, 4.8f, 13.5f, 4.8f, 15.8f, 6.1f, 17.5f);
    yw__gp_add_curve24(pPath, prc, 6.1f, 17.5f, 7.1f, 18.8f, 8.9f, 19.6f, 12.0f, 19.6f);
    yw__gp_add_curve24(pPath, prc, 12.0f, 19.6f, 15.1f, 19.6f, 16.9f, 18.8f, 17.9f, 17.5f);
    yw__gp_add_curve24(pPath, prc, 17.9f, 17.5f, 19.2f, 15.8f, 19.2f, 13.5f, 18.1f, 11.7f);
    yw__gp_add_curve24(pPath, prc, 18.1f, 11.7f, 16.9f, 9.8f, 16.1f, 8.4f, 16.1f, 7.0f);
    yw__gp_add_curve24(pPath, prc, 16.1f, 7.0f, 16.1f, 4.5f, 14.6f, 2.7f, 12.0f, 2.7f);
    (void)g_stTopoGp.pfCloseFig(pPath);

    yw__gp_add_oval24(pPath, prc, 8.7f, 10.5f, 6.6f, 7.5f);
    yw__gp_add_oval24(pPath, prc, 9.65f, 5.5f, 1.7f, 1.7f);
    yw__gp_add_oval24(pPath, prc, 12.65f, 5.5f, 1.7f, 1.7f);
    (void)g_stTopoGp.pfAddPoly(pPath, aBeak, 3);
    yw__gp_add_oval24(pPath, prc, 5.7f, 19.4f, 4.8f, 2.0f);
    yw__gp_add_oval24(pPath, prc, 13.5f, 19.4f, 4.8f, 2.0f);
  }
  else
  {
    /* macOS（默认 OS=1）：饱满曲线苹果 + 右上小叶 */
    (void)g_stTopoGp.pfStartFig(pPath);
    yw__gp_add_curve24(pPath, prc, 12.2f, 7.1f, 12.1f, 4.8f, 13.7f, 2.9f, 15.9f, 2.7f);
    yw__gp_add_curve24(pPath, prc, 15.9f, 2.7f, 16.1f, 4.9f, 14.4f, 6.9f, 12.2f, 7.1f);
    (void)g_stTopoGp.pfCloseFig(pPath);

    (void)g_stTopoGp.pfStartFig(pPath);
    yw__gp_add_curve24(pPath, prc, 12.0f, 8.7f, 10.5f, 7.4f, 8.1f, 7.2f, 6.5f, 8.5f);
    yw__gp_add_curve24(pPath, prc, 6.5f, 8.5f, 4.4f, 10.1f, 4.2f, 13.5f, 5.4f, 16.6f);
    yw__gp_add_curve24(pPath, prc, 5.4f, 16.6f, 6.4f, 19.2f, 8.0f, 21.0f, 9.7f, 21.0f);
    yw__gp_add_curve24(pPath, prc, 9.7f, 21.0f, 10.7f, 21.0f, 11.3f, 20.3f, 12.0f, 20.3f);
    yw__gp_add_curve24(pPath, prc, 12.0f, 20.3f, 12.7f, 20.3f, 13.3f, 21.0f, 14.3f, 21.0f);
    yw__gp_add_curve24(pPath, prc, 14.3f, 21.0f, 16.0f, 21.0f, 17.6f, 19.2f, 18.6f, 16.6f);
    yw__gp_add_curve24(pPath, prc, 18.6f, 16.6f, 19.8f, 13.5f, 19.6f, 10.1f, 17.5f, 8.5f);
    yw__gp_add_curve24(pPath, prc, 17.5f, 8.5f, 15.9f, 7.2f, 13.5f, 7.4f, 12.0f, 8.7f);
    (void)g_stTopoGp.pfCloseFig(pPath);
  }

  if ((0 == g_stTopoGp.pfCreateFill(yw__topo_argb(cr, u8Alpha), &pBrush)) && (NULL != pBrush))
  {
    (void)g_stTopoGp.pfFillPath(pGfx, pBrush, pPath);
    (void)g_stTopoGp.pfDelBrush(pBrush);
  }
  (void)g_stTopoGp.pfDelPath(pPath);
}

static POINT yw__pt24_i(float fX, float fY, const RECT *prc)
{
  POINT pt;
  float fW = (float)(prc->right - prc->left);
  float fH = (float)(prc->bottom - prc->top);
  pt.x = prc->left + (LONG)lroundf((fX / 24.0f) * fW);
  pt.y = prc->top + (LONG)lroundf((fY / 24.0f) * fH);
  return pt;
}

static void yw__topo_draw_os_glyph_gdi(dm_io HDC hdc, dm_in const RECT *prc, dm_in uint8 u8Os,
                                       dm_in COLORREF cr)
{
  HBRUSH hBr = CreateSolidBrush(cr);
  HPEN hPen = CreatePen(PS_NULL, 0, cr);
  HGDIOBJ hOldB = SelectObject(hdc, hBr);
  HGDIOBJ hOldP = SelectObject(hdc, hPen);

  if (2u == u8Os)
  {
    POINT aTL[4] = {yw__pt24_i(3.5f, 5.8f, prc), yw__pt24_i(10.6f, 4.84f, prc),
                    yw__pt24_i(10.6f, 11.3f, prc), yw__pt24_i(3.5f, 11.3f, prc)};
    POINT aTR[4] = {yw__pt24_i(12.0f, 4.65f, prc), yw__pt24_i(20.5f, 3.5f, prc),
                    yw__pt24_i(20.5f, 11.3f, prc), yw__pt24_i(12.0f, 11.3f, prc)};
    POINT aBL[4] = {yw__pt24_i(3.5f, 12.7f, prc), yw__pt24_i(10.6f, 12.7f, prc),
                    yw__pt24_i(10.6f, 19.16f, prc), yw__pt24_i(3.5f, 18.2f, prc)};
    POINT aBR[4] = {yw__pt24_i(12.0f, 12.7f, prc), yw__pt24_i(20.5f, 12.7f, prc),
                    yw__pt24_i(20.5f, 20.5f, prc), yw__pt24_i(12.0f, 19.35f, prc)};
    (void)Polygon(hdc, aTL, 4);
    (void)Polygon(hdc, aTR, 4);
    (void)Polygon(hdc, aBL, 4);
    (void)Polygon(hdc, aBR, 4);
  }
  else if (3u == u8Os)
  {
    int iOldFm = SetPolyFillMode(hdc, ALTERNATE);
    POINT aBody[25] = {yw__pt24_i(12.0f, 2.7f, prc),  yw__pt24_i(9.4f, 2.7f, prc),
                       yw__pt24_i(7.9f, 4.5f, prc),   yw__pt24_i(7.9f, 7.0f, prc),
                       yw__pt24_i(7.9f, 8.4f, prc),   yw__pt24_i(7.1f, 9.8f, prc),
                       yw__pt24_i(5.9f, 11.7f, prc),  yw__pt24_i(4.8f, 13.5f, prc),
                       yw__pt24_i(4.8f, 15.8f, prc),  yw__pt24_i(6.1f, 17.5f, prc),
                       yw__pt24_i(7.1f, 18.8f, prc),  yw__pt24_i(8.9f, 19.6f, prc),
                       yw__pt24_i(12.0f, 19.6f, prc), yw__pt24_i(15.1f, 19.6f, prc),
                       yw__pt24_i(16.9f, 18.8f, prc), yw__pt24_i(17.9f, 17.5f, prc),
                       yw__pt24_i(19.2f, 15.8f, prc), yw__pt24_i(19.2f, 13.5f, prc),
                       yw__pt24_i(18.1f, 11.7f, prc), yw__pt24_i(16.9f, 9.8f, prc),
                       yw__pt24_i(16.1f, 8.4f, prc),  yw__pt24_i(16.1f, 7.0f, prc),
                       yw__pt24_i(16.1f, 4.5f, prc),  yw__pt24_i(14.6f, 2.7f, prc),
                       yw__pt24_i(12.0f, 2.7f, prc)};
    POINT pBelly1 = yw__pt24_i(8.7f, 10.5f, prc);
    POINT pBelly2 = yw__pt24_i(15.3f, 18.0f, prc);
    (void)BeginPath(hdc);
    (void)PolyBezier(hdc, aBody, 25);
    (void)CloseFigure(hdc);
    (void)Ellipse(hdc, pBelly1.x, pBelly1.y, pBelly2.x, pBelly2.y);
    (void)EndPath(hdc);
    (void)FillPath(hdc);
    (void)SetPolyFillMode(hdc, iOldFm);
  }
  else
  {
    POINT aLeaf[7] = {yw__pt24_i(12.2f, 7.1f, prc), yw__pt24_i(12.1f, 4.8f, prc),
                      yw__pt24_i(13.7f, 2.9f, prc), yw__pt24_i(15.9f, 2.7f, prc),
                      yw__pt24_i(16.1f, 4.9f, prc), yw__pt24_i(14.4f, 6.9f, prc),
                      yw__pt24_i(12.2f, 7.1f, prc)};
    POINT aApple[25] = {yw__pt24_i(12.0f, 8.7f, prc),  yw__pt24_i(10.5f, 7.4f, prc),
                        yw__pt24_i(8.1f, 7.2f, prc),   yw__pt24_i(6.5f, 8.5f, prc),
                        yw__pt24_i(4.4f, 10.1f, prc),  yw__pt24_i(4.2f, 13.5f, prc),
                        yw__pt24_i(5.4f, 16.6f, prc),  yw__pt24_i(6.4f, 19.2f, prc),
                        yw__pt24_i(8.0f, 21.0f, prc),  yw__pt24_i(9.7f, 21.0f, prc),
                        yw__pt24_i(10.7f, 21.0f, prc), yw__pt24_i(11.3f, 20.3f, prc),
                        yw__pt24_i(12.0f, 20.3f, prc), yw__pt24_i(12.7f, 20.3f, prc),
                        yw__pt24_i(13.3f, 21.0f, prc), yw__pt24_i(14.3f, 21.0f, prc),
                        yw__pt24_i(16.0f, 21.0f, prc), yw__pt24_i(17.6f, 19.2f, prc),
                        yw__pt24_i(18.6f, 16.6f, prc), yw__pt24_i(19.8f, 13.5f, prc),
                        yw__pt24_i(19.6f, 10.1f, prc), yw__pt24_i(17.5f, 8.5f, prc),
                        yw__pt24_i(15.9f, 7.2f, prc),  yw__pt24_i(13.5f, 7.4f, prc),
                        yw__pt24_i(12.0f, 8.7f, prc)};
    (void)BeginPath(hdc);
    (void)PolyBezier(hdc, aLeaf, 7);
    (void)CloseFigure(hdc);
    (void)PolyBezier(hdc, aApple, 25);
    (void)CloseFigure(hdc);
    (void)EndPath(hdc);
    (void)FillPath(hdc);
  }
  (void)SelectObject(hdc, hOldP);
  (void)SelectObject(hdc, hOldB);
  (void)DeleteObject(hPen);
  (void)DeleteObject(hBr);
}

static void yw__topo_draw_connector(dm_io HDC hdc, dm_io void *pGfx, dm_in int x1, dm_in int y1,
                                    dm_in int x2, dm_in int y2, dm_in int iDpi)
{
  int iW = yw__dpi_sc(4, iDpi);
  if (iW < 3)
  {
    iW = 3;
  }
  if ((NULL != pGfx) && (0 != g_stTopoGp.bReady))
  {
    void *pPen = NULL;
    /* UnitPixel = 2, LineCapRound = 2 */
    if ((0 == g_stTopoGp.pfCreatePen(0xFF000000u | YW_SHELL_COLOR_REED_GOLD_HEX, (float)iW, 2,
                                     &pPen)) &&
        (NULL != pPen))
    {
      (void)g_stTopoGp.pfSetStartCap(pPen, 2);
      (void)g_stTopoGp.pfSetEndCap(pPen, 2);
      (void)g_stTopoGp.pfDrawLine(pGfx, pPen, (float)x1, (float)y1, (float)x2, (float)y2);
      (void)g_stTopoGp.pfDelPen(pPen);
      return;
    }
  }
  {
    LOGBRUSH stLb;
    HPEN hSeam = NULL;
    HGDIOBJ hOldP = NULL;
    stLb.lbStyle = BS_SOLID;
    stLb.lbColor = YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_REED_GOLD_HEX);
    stLb.lbHatch = 0;
    hSeam = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_ROUND | PS_JOIN_ROUND, (DWORD)iW,
                         &stLb, 0u, NULL);
    if (NULL == hSeam)
    {
      hSeam = CreatePen(PS_SOLID, iW, YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_REED_GOLD_HEX));
    }
    hOldP = SelectObject(hdc, hSeam);
    (void)MoveToEx(hdc, x1, y1, NULL);
    (void)LineTo(hdc, x2, y2);
    (void)SelectObject(hdc, hOldP);
    (void)DeleteObject(hSeam);
  }
}

void yw_tools_topo_paint(dm_io HDC hdc, dm_in const RECT *prcCanvas,
                         dm_in const yw_tools_topo_st *pstTopo, dm_in int bDark, dm_in int iDpi)
{
  COLORREF crBg = (0 != bDark) ? RGB(0x25, 0x26, 0x2B) : RGB(0xF5, 0xF4, 0xF0);
  COLORREF crCard = (0 != bDark) ? RGB(0x34, 0x36, 0x3C)
                                 : YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_PAPER_HEX);
  COLORREF crCardBd = (0 != bDark) ? RGB(0x55, 0x55, 0x5A) : RGB(0xD4, 0xD4, 0xD1);
  COLORREF crText = (0 != bDark) ? RGB(0xEB, 0xEB, 0xEB) : RGB(0x1E, 0x1E, 0x1E);
  COLORREF crMute = (0 != bDark) ? RGB(0x78, 0x7A, 0x82) : RGB(0x9A, 0x9A, 0x9A);
  COLORREF crRed = RGB(0xD9, 0x38, 0x29);
  COLORREF crGold = YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_REED_GOLD_HEX);
  COLORREF crBlue = YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_UPDATE_BLUE_HEX);
  HBRUSH hBg = CreateSolidBrush(crBg);
  HFONT hFont = CreateFontW(-yw__dpi_sc(11, iDpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
  HFONT hBold = CreateFontW(-yw__dpi_sc(11, iDpi), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
  HGDIOBJ hOldF = SelectObject(hdc, hFont);
  void *pGfx = NULL;
  uint32 i = 0u;
  uint32 j = 0u;
  int bShowLonelyWarn = 0;

  if ((NULL == prcCanvas) || (NULL == pstTopo))
  {
    (void)SelectObject(hdc, hOldF);
    (void)DeleteObject(hBold);
    (void)DeleteObject(hFont);
    (void)DeleteObject(hBg);
    return;
  }

  (void)FillRect(hdc, prcCanvas, hBg);
  (void)DeleteObject(hBg);
  (void)SetBkMode(hdc, TRANSPARENT);

  /* 展开态虚线外框 */
  if (0 != pstTopo->bExpanded)
  {
    HPEN hDash = CreatePen(PS_DASH, 1, (0 != bDark) ? RGB(0x46, 0x49, 0x52) : RGB(0xD5, 0xD4, 0xCE));
    HGDIOBJ hOldP = SelectObject(hdc, hDash);
    HGDIOBJ hOldB = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    (void)RoundRect(hdc, prcCanvas->left, prcCanvas->top, prcCanvas->right, prcCanvas->bottom,
                    yw__dpi_sc(10, iDpi), yw__dpi_sc(10, iDpi));
    (void)SelectObject(hdc, hOldB);
    (void)SelectObject(hdc, hOldP);
    (void)DeleteObject(hDash);
  }

  /* 1. 相邻成员间的 4px 圆头苇金接缝连接条 */
  if ((0 != yw__topo_gp_ensure()) && (0 == g_stTopoGp.pfFromHdc(hdc, &pGfx)) && (NULL != pGfx))
  {
    (void)g_stTopoGp.pfSetSmooth(pGfx, 4); /* SmoothingModeAntiAlias */
  }
  for (i = 0u; i < pstTopo->u32PeerCnt; i++)
  {
    RECT rcA = yw__topo_card_rect(prcCanvas, pstTopo, i, iDpi);
    for (j = i + 1u; j < pstTopo->u32PeerCnt; j++)
    {
      int32 dx = pstTopo->astPeers[i].i32Gx - pstTopo->astPeers[j].i32Gx;
      int32 dy = pstTopo->astPeers[i].i32Gy - pstTopo->astPeers[j].i32Gy;
      if (((dx < 0) ? -dx : dx) + ((dy < 0) ? -dy : dy) == 1)
      {
        RECT rcB = yw__topo_card_rect(prcCanvas, pstTopo, j, iDpi);
        yw__topo_draw_connector(hdc, pGfx, (rcA.left + rcA.right) / 2, (rcA.top + rcA.bottom) / 2,
                                (rcB.left + rcB.right) / 2, (rcB.top + rcB.bottom) / 2, iDpi);
      }
    }
  }
  if (NULL != pGfx)
  {
    (void)g_stTopoGp.pfDelGfx(pGfx);
    pGfx = NULL;
  }

  /* 2. 各设备卡片与抗锯齿实心单色 OS 剪影 */
  for (i = 0u; i < pstTopo->u32PeerCnt; i++)
  {
    const yw_tools_peer_st *pP = &pstTopo->astPeers[i];
    RECT rc = yw__topo_card_rect(prcCanvas, pstTopo, i, iDpi);
    int bPinned = (0 == pP->bIsSelf) && ('\0' != pstTopo->acPinnedPeerId[0]) &&
                  (0 == strcmp(pP->acId, pstTopo->acPinnedPeerId));
    int bDropHover = (0 == pP->bIsSelf) && ('\0' != pstTopo->acDropHoverPeerId[0]) &&
                     (0 == strcmp(pP->acId, pstTopo->acDropHoverPeerId));
    int bLonely = (0 != pstTopo->bDragging && (int)i == pstTopo->iDragPeerIdx)
                      ? pstTopo->bHoverLonely
                      : yw_tools_topo_is_lonely_pos(pstTopo, (int)i, pP->i32Gx, pP->i32Gy);
    COLORREF crBorder = (0 != bLonely) ? crRed : ((0 != pP->bIsSelf) ? crGold : crCardBd);
    int iPenStyle = (0 != bLonely) ? PS_DASH : PS_SOLID;
    int iPenW = (0 != pP->bIsSelf) ? yw__dpi_sc(2, iDpi) : 1;
    HPEN hPen = CreatePen(iPenStyle, (iPenW < 1) ? 1 : iPenW, crBorder);
    HBRUSH hC = CreateSolidBrush(crCard);
    HGDIOBJ hOldP = SelectObject(hdc, hPen);
    HGDIOBJ hOldB = SelectObject(hdc, hC);
    int iSq = rc.right - rc.left;
    int iIcoSide = (iSq * 56) / 100;
    int iMidX = (rc.left + rc.right) / 2;
    int iMidY = (rc.top + rc.bottom) / 2;
    RECT rcGlyph = {iMidX - (iIcoSide / 2), iMidY - (iIcoSide / 2),
                    iMidX - (iIcoSide / 2) + iIcoSide, iMidY - (iIcoSide / 2) + iIcoSide};
    int iLblHalf = yw__dpi_sc((0 != pstTopo->bExpanded) ? 43 : 37, iDpi);
    RECT rcLbl = {iMidX - iLblHalf, rc.bottom + yw__dpi_sc(2, iDpi), iMidX + iLblHalf,
                  rc.bottom + yw__dpi_sc(17, iDpi)};
    COLORREF crGlyph = (0 != bLonely) ? crRed : ((0 != pP->bOnline || 0 != pP->bIsSelf) ? crText : crMute);
    uint8 u8Alpha = (0 != pP->bOnline || 0 != pP->bIsSelf) ? 255u : 120u;
    wchar_t awName[64];

    (void)RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, yw__dpi_sc(8, iDpi),
                    yw__dpi_sc(8, iDpi));
    (void)SelectObject(hdc, hOldB);
    (void)SelectObject(hdc, hOldP);
    (void)DeleteObject(hC);
    (void)DeleteObject(hPen);

    /* 选中蓝圈 / 拖放目标苇金虚线环 */
    if ((0 != bPinned) || (0 != bDropHover))
    {
      int iRingOff = yw__dpi_sc(3, iDpi);
      HPEN hRing = CreatePen((0 != bDropHover) ? PS_DASH : PS_SOLID, yw__dpi_sc(2, iDpi),
                             (0 != bDropHover) ? crGold : crBlue);
      HGDIOBJ hOldRP = SelectObject(hdc, hRing);
      HGDIOBJ hOldRB = SelectObject(hdc, GetStockObject(NULL_BRUSH));
      (void)RoundRect(hdc, rc.left - iRingOff, rc.top - iRingOff, rc.right + iRingOff,
                      rc.bottom + iRingOff, yw__dpi_sc(10, iDpi), yw__dpi_sc(10, iDpi));
      (void)SelectObject(hdc, hOldRB);
      (void)SelectObject(hdc, hOldRP);
      (void)DeleteObject(hRing);
    }

    if ((0 != g_stTopoGp.bReady) && (0 == g_stTopoGp.pfFromHdc(hdc, &pGfx)) && (NULL != pGfx))
    {
      (void)g_stTopoGp.pfSetSmooth(pGfx, 4);
      yw__topo_draw_os_glyph_gp(pGfx, &rcGlyph, pP->u8Os, crGlyph, u8Alpha);
      (void)g_stTopoGp.pfDelGfx(pGfx);
      pGfx = NULL;
    }
    else
    {
      yw__topo_draw_os_glyph_gdi(hdc, &rcGlyph, pP->u8Os, crGlyph);
    }

    awName[0] = L'\0';
    if (0 != pP->bIsSelf)
    {
      (void)lstrcpynW(awName, L"\x8FD9\x53F0", 64);
    }
    else
    {
      (void)MultiByteToWideChar(CP_UTF8, 0u, pP->acName, -1, awName, 64);
      awName[63] = L'\0';
    }
    (void)SelectObject(hdc, (0 != pP->bIsSelf) ? hBold : hFont);
    (void)SetTextColor(hdc, (0 != pP->bOnline || 0 != pP->bIsSelf) ? crText : crMute);
    (void)DrawTextW(hdc, awName, -1, &rcLbl, DT_CENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
  }

  /* 3. 孤立告警提示：拖拽悬停孤立时显示；展开态只要存在任意无邻居在线设备也持久常亮 */
  if (((0 != pstTopo->bDragging) && (0 != pstTopo->bHoverLonely)) ||
      ((0 != pstTopo->bExpanded) && (0 != yw_tools_topo_has_lonely_online(pstTopo))))
  {
    bShowLonelyWarn = 1;
  }
  if (0 != bShowLonelyWarn)
  {
    RECT rcWarn = {prcCanvas->left + yw__dpi_sc(6, iDpi),
                   prcCanvas->bottom - yw__dpi_sc(18, iDpi),
                   prcCanvas->right - yw__dpi_sc(6, iDpi), prcCanvas->bottom - yw__dpi_sc(2, iDpi)};
    (void)SelectObject(hdc, hFont);
    (void)SetTextColor(hdc, crRed);
    (void)DrawTextW(
        hdc,
        L"\x6709\x8BBE\x5907\x6CA1\x6328\x7740\x522B\x7684\x7535\x8111\xFF0C\x9F20\x6807\x5230\x4E0D\x4E86",
        -1, &rcWarn, DT_CENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
  }
  (void)SelectObject(hdc, hOldF);
  (void)DeleteObject(hBold);
  (void)DeleteObject(hFont);
}

int yw_tools_topo_hit_test(dm_in const RECT *prcCanvas, dm_in const yw_tools_topo_st *pstTopo,
                           dm_in POINT pt, dm_in int iDpi)
{
  uint32 i = 0u;
  int iPad = yw__dpi_sc(6, iDpi);
  int iLblH = yw__dpi_sc(16, iDpi);

  if ((NULL == prcCanvas) || (NULL == pstTopo))
  {
    return -1;
  }
  for (i = 0u; i < pstTopo->u32PeerCnt; i++)
  {
    RECT rc = yw__topo_card_rect(prcCanvas, pstTopo, i, iDpi);
    RECT rcHit;
    rcHit.left = rc.left - iPad;
    rcHit.top = rc.top - iPad;
    rcHit.right = rc.right + iPad;
    rcHit.bottom = rc.bottom + iLblH + iPad;
    if (PtInRect(&rcHit, pt))
    {
      return (int)i;
    }
  }
  return -1;
}

void yw_tools_topo_drag_update(dm_in const RECT *prcCanvas, dm_io yw_tools_topo_st *pstTopo,
                               dm_in POINT pt, dm_in int iDpi)
{
  int iOx = 0, iOy = 0, iStep = 50, iSq = 38;
  if ((NULL == prcCanvas) || (NULL == pstTopo) || (0 == pstTopo->bDragging))
  {
    return;
  }
  yw__topo_grid_metrics(prcCanvas, pstTopo, iDpi, &iOx, &iOy, &iStep, &iSq);
  pstTopo->ptDragCur = pt;
  pstTopo->i32HoverGx = (int32)llround((double)(pt.x - iOx) / (double)iStep);
  pstTopo->i32HoverGy = (int32)llround((double)(pt.y - iOy) / (double)iStep);
  pstTopo->bHoverLonely = yw_tools_topo_is_lonely_pos(pstTopo, pstTopo->iDragPeerIdx,
                                                      pstTopo->i32HoverGx, pstTopo->i32HoverGy);
}

int yw_tools_topo_drag_commit(dm_in const yw_tools_topo_st *pstTopo, dm_out char *pcPeerId,
                              dm_in size_t uIdCap, dm_out int32 *pi32Gx, dm_out int32 *pi32Gy)
{
  uint32 i = 0u;
  if ((NULL == pstTopo) || (0 == pstTopo->bDragging) || (pstTopo->iDragPeerIdx < 0) ||
      ((uint32)pstTopo->iDragPeerIdx >= pstTopo->u32PeerCnt))
  {
    return 0;
  }
  for (i = 0u; i < pstTopo->u32PeerCnt; i++)
  {
    if (((int)i != pstTopo->iDragPeerIdx) &&
        (pstTopo->astPeers[i].i32Gx == pstTopo->i32HoverGx) &&
        (pstTopo->astPeers[i].i32Gy == pstTopo->i32HoverGy))
    {
      return 0;
    }
  }
  if ((NULL != pcPeerId) && (uIdCap > 0u))
  {
    (void)snprintf(pcPeerId, uIdCap, "%s", pstTopo->astPeers[pstTopo->iDragPeerIdx].acId);
  }
  if (NULL != pi32Gx)
  {
    *pi32Gx = pstTopo->i32HoverGx;
  }
  if (NULL != pi32Gy)
  {
    *pi32Gy = pstTopo->i32HoverGy;
  }
  return 1;
}
