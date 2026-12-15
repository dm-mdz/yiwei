/**
 ******************************************************************************
 * @file    yw_tray_panel_p2.c
 * @brief   GTK4 312px 工具箱页签实现（截图区、Cairo 可视化拓扑摆位图、键鼠三开关与文件互传）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_tray_panel_p2.h"
#include "yw_linux_share_kvm.h"
#include "yw_shell_brand.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define YW_P2_SNAP_JSON_CAP 65536u
#define YW_P2_FOUND_MAX 8u
#define YW_P2_TOPO_NODE_MAX 16u
#define YW_P2_TOPO_H_COMPACT 116
#define YW_P2_TOPO_H_EXPANDED 196
#define YW_P2_DRAG_THRESH_PX 6.0

typedef struct yw_p2_found
{
  char acId[40], acName[72], acIp[64];
  uint16_t u16Port;
} yw_p2_found_st;

typedef struct yw_p2_topo_node
{
  char acId[40], acName[72];
  uint8_t u8Os, bIsSelf, bOnline, u8Pad;
  int32_t i32Gx, i32Gy;
} yw_p2_topo_node_st;

typedef struct yw_p2_grid_metrics
{
  double dOx, dOy, dStep, dSq;
} yw_p2_grid_metrics_st;

struct yw_tray_panel_p2
{
  GtkApplication *pstApp;
  GtkWindow *pstParentWin;
  yw_linux_ipc_t *pstIpc;
  yw_linux_panel_model_st *pstModel;
  GCancellable *pstCancel;
  yw_tray_p2_show_tab_cb pfShowTab;
  void *pvUser;
  yw_tray_p2_ext_cbs_st stExtCbs;

  char acSelectedPeerId[40], acAskPeerId[40], acSelfId[40], acSelfName[72];
  yw_tray_share_peer_st astPeers[YW_TRAY_SHARE_PEER_MAX];
  size_t uPeerCnt;
  yw_p2_found_st astFound[YW_P2_FOUND_MAX];
  size_t uFoundCnt;
  yw_p2_topo_node_st astTopo[YW_P2_TOPO_NODE_MAX];
  size_t uTopoCnt;

  uint8_t u8P2Flags, bTopoExpanded, bRefreshing, bDragging;
  char acCapHotkey[64], acCapSaveDir[512];
  int iDragIdx;
  double dDragStartX, dDragStartY, dDragCurX, dDragCurY;

  GtkWidget *pstRoot, *pstSwCapEnabled, *pstBtnCapShot, *pstBtnCapLong;
  GtkWidget *pstLblCapHotkey, *pstLblCapDir, *pstSwShare, *pstLblSelfCode;
  GtkWidget *pstTopoArea, *pstBtnTopoExpand, *pstLblTopoWarn;
  GtkWidget *pstSwKm, *pstSwTakeBack, *pstSwEdgeGuard;
  GtkWidget *pstBoxAsk, *pstLblAsk, *pstBoxPeers, *pstBoxFound;
  GtkWidget *pstEntryJoinAddr, *pstEntryJoinCode, *pstLblRecvDir;
  GtkWidget *pstBoxXfers, *pstLblShareHint;
};

/* ==================== 字符串、JSON 与纯逻辑工具（向后兼容 L1 单测） ==================== */

static void yw_p2__copy_str(dm_out char *pcDst, dm_in size_t uCap, dm_in const char *pcSrc)
{
  size_t uLen = 0u;
  if ((NULL == pcDst) || (0u == uCap)) { return; }
  if (NULL == pcSrc) { pcDst[0] = '\0'; return; }
  uLen = strlen(pcSrc);
  if (uLen >= uCap) { uLen = uCap - 1u; }
  if (uLen > 0u) { memcpy(pcDst, pcSrc, uLen); }
  pcDst[uLen] = '\0';
}

static const char *yw_p2__json_val(dm_in const char *pcObj, dm_in size_t uObjLen,
                                   dm_in const char *pcKey)
{
  char acPat[64];
  const char *pcP = NULL;
  const char *pcEnd = pcObj + uObjLen;
  (void)snprintf(acPat, sizeof(acPat), "\"%s\"", pcKey);
  pcP = strstr(pcObj, acPat);
  if ((NULL == pcP) || (pcP >= pcEnd)) { return NULL; }
  pcP += strlen(acPat);
  while ((pcP < pcEnd) && ((' ' == *pcP) || (':' == *pcP) || ('\t' == *pcP))) { pcP++; }
  return (pcP < pcEnd) ? pcP : NULL;
}

static void yw_p2__json_str(dm_in const char *pcObj, dm_in size_t uObjLen, dm_in const char *pcKey,
                            dm_out char *pcOut, dm_in size_t uCap)
{
  const char *pcP = yw_p2__json_val(pcObj, uObjLen, pcKey);
  const char *pcEnd = pcObj + uObjLen;
  size_t uLen = 0u;
  if ((NULL == pcOut) || (0u == uCap)) { return; }
  pcOut[0] = '\0';
  if ((NULL == pcP) || ('"' != *pcP)) { return; }
  pcP++;
  while ((pcP < pcEnd) && ('"' != *pcP))
  {
    if (('\\' == *pcP) && ((pcP + 1) < pcEnd)) { pcP++; }
    if ((uLen + 1u) < uCap) { pcOut[uLen++] = *pcP; }
    pcP++;
  }
  pcOut[uLen] = '\0';
}

static int32_t yw_p2__json_i32(dm_in const char *pcObj, dm_in size_t uObjLen,
                               dm_in const char *pcKey, dm_in int32_t i32Def)
{
  const char *pcP = yw_p2__json_val(pcObj, uObjLen, pcKey);
  return (NULL != pcP) ? (int32_t)strtol(pcP, NULL, 10) : i32Def;
}

int yw_tray_panel_parse_host_port(dm_in const char *pcInput, dm_out char *pcHostOut,
                                  dm_in size_t uHostCap, dm_out uint16_t *pu16PortOut)
{
  char acBuf[160];
  char *pcS = acBuf;
  char *pcE = NULL;
  uint16_t u16Port = (uint16_t)YW_TRAY_SHARE_DEFAULT_PORT;

  if ((NULL == pcInput) || (NULL == pcHostOut) || (0u == uHostCap) || (NULL == pu16PortOut)) { return -1; }
  pcHostOut[0] = '\0';
  *pu16PortOut = u16Port;
  yw_p2__copy_str(acBuf, sizeof(acBuf), pcInput);
  while ((' ' == *pcS) || ('\t' == *pcS)) { pcS++; }
  pcE = pcS + strlen(pcS);
  while ((pcE > pcS) && ((' ' == pcE[-1]) || ('\t' == pcE[-1]) || ('\r' == pcE[-1]) ||
                         ('\n' == pcE[-1])))
  {
    *(--pcE) = '\0';
  }
  if ('\0' == *pcS) { return -1; }
  if ('[' == *pcS)
  {
    char *pcBr = strchr(pcS + 1, ']');
    if (NULL == pcBr) { return -1; }
    *pcBr = '\0';
    yw_p2__copy_str(pcHostOut, uHostCap, pcS + 1);
    if (':' == pcBr[1])
    {
      unsigned long ulP = strtoul(pcBr + 2, NULL, 10);
      if ((0u == ulP) || (ulP > 65535u)) { return -1; }
      u16Port = (uint16_t)ulP;
    }
  }
  else
  {
    char *pcColon = strrchr(pcS, ':');
    if ((NULL != pcColon) && (strchr(pcS, ':') == pcColon))
    {
      unsigned long ulP = strtoul(pcColon + 1, NULL, 10);
      if ((0u == ulP) || (ulP > 65535u)) { return -1; }
      *pcColon = '\0';
      u16Port = (uint16_t)ulP;
    }
    yw_p2__copy_str(pcHostOut, uHostCap, pcS);
  }
  if ('\0' == pcHostOut[0]) { return -1; }
  *pu16PortOut = u16Port;
  return 0;
}

size_t yw_tray_panel_parse_share_snapshot(dm_in const char *pcJson,
                                          dm_out yw_tray_share_peer_st *pstPeers, dm_in size_t uCap)
{
  const char *pcArr = NULL;
  const char *pcP = NULL;
  size_t uCnt = 0u;

  if ((NULL == pcJson) || (NULL == pstPeers) || (0u == uCap)) { return 0u; }
  pcArr = strstr(pcJson, "\"members\"");
  pcP = (NULL != pcArr) ? strchr(pcArr, '[') : NULL;
  if (NULL == pcP) { return 0u; }
  pcP++;
  while (('\0' != *pcP) && (']' != *pcP) && (uCnt < uCap))
  {
    const char *pcS = strchr(pcP, '{');
    const char *pcE = (NULL != pcS) ? strchr(pcS, '}') : NULL;
    const char *pcClose = strchr(pcP, ']');
    yw_tray_share_peer_st stPeer;
    size_t uLen = 0u;
    const char *pcVal = NULL;

    if ((NULL == pcS) || (NULL == pcE) || ((NULL != pcClose) && (pcClose < pcS))) { break; }
    uLen = (size_t)(pcE - pcS + 1);
    memset(&stPeer, 0, sizeof(stPeer));
    yw_p2__json_str(pcS, uLen, "id", stPeer.acId, sizeof(stPeer.acId));
    yw_p2__json_str(pcS, uLen, "name", stPeer.acName, sizeof(stPeer.acName));
    yw_p2__json_str(pcS, uLen, "ip", stPeer.acIp, sizeof(stPeer.acIp));
    pcVal = yw_p2__json_val(pcS, uLen, "port");
    if (NULL != pcVal) { stPeer.u16Port = (uint16_t)strtoul(pcVal, NULL, 10); }
    pcVal = yw_p2__json_val(pcS, uLen, "os");
    if (NULL != pcVal) { stPeer.u8Os = (uint8_t)strtoul(pcVal, NULL, 10); }
    pcVal = yw_p2__json_val(pcS, uLen, "online");
    if ((NULL != pcVal) && (0 == strncmp(pcVal, "true", 4u))) { stPeer.bOnline = 1u; }
    if ('\0' != stPeer.acId[0]) { pstPeers[uCnt++] = stPeer; }
    pcP = pcE + 1;
  }
  return uCnt;
}

void yw_tray_panel_read_gpu_prefs(dm_in const char *pcCfgPath, dm_out char *pcModelOut,
                                  dm_in size_t uModelCap, dm_out char *pcProvOut,
                                  dm_in size_t uProvCap)
{
  FILE *pstFp = NULL;
  char *pcBuf = NULL;
  size_t uRd = 0u;

  yw_p2__copy_str(pcModelOut, uModelCap, "default");
  yw_p2__copy_str(pcProvOut, uProvCap, "auto");
  if ((NULL == pcCfgPath) || ('\0' == pcCfgPath[0])) { return; }
  pstFp = fopen(pcCfgPath, "rb");
  if (NULL == pstFp) { return; }
  pcBuf = (char *)malloc(32768u);
  if (NULL != pcBuf)
  {
    char acTmp[64];
    uRd = fread(pcBuf, 1u, 32767u, pstFp);
    pcBuf[uRd] = '\0';
    yw_p2__json_str(pcBuf, uRd, "asr_model", acTmp, sizeof(acTmp));
    if ('\0' != acTmp[0]) { yw_p2__copy_str(pcModelOut, uModelCap, acTmp); }
    yw_p2__json_str(pcBuf, uRd, "asr_provider", acTmp, sizeof(acTmp));
    if ('\0' != acTmp[0]) { yw_p2__copy_str(pcProvOut, uProvCap, acTmp); }
    free(pcBuf);
  }
  (void)fclose(pstFp);
}

int yw_tray_panel_data_file_path(dm_in const char *pcFilename, dm_out char *pcOut,
                                 dm_in size_t uCap)
{
  const char *pcXdg = getenv("XDG_DATA_HOME");
  const char *pcHome = getenv("HOME");
  int iWr = 0;

  if ((NULL == pcFilename) || ('\0' == pcFilename[0]) || (NULL == pcOut) || (0u == uCap)) { return -1; }
  if ((NULL != pcXdg) && ('/' == pcXdg[0])) { iWr = snprintf(pcOut, uCap, "%s/yiwei/%s", pcXdg, pcFilename); }
  else if ((NULL != pcHome) && ('/' == pcHome[0])) { iWr = snprintf(pcOut, uCap, "%s/.local/share/yiwei/%s", pcHome, pcFilename); }
  else { iWr = snprintf(pcOut, uCap, "/tmp/yiwei-%s", pcFilename); }
  return ((iWr > 0) && ((size_t)iWr < uCap)) ? 0 : -1;
}

static void yw_p2__default_recv_dir(dm_out char *pcOut, dm_in size_t uCap)
{
  if ((NULL == pcOut) || (0u == uCap)) { return; }
  pcOut[0] = '\0';
  if (0 != yw_tray_panel_data_file_path("recv", pcOut, uCap))
  {
    yw_p2__copy_str(pcOut, uCap, "~/.local/share/yiwei/recv");
  }
}

static void yw_p2__default_cap_dir(dm_out char *pcOut, dm_in size_t uCap)
{
  const char *pcHome = getenv("HOME");
  if ((NULL == pcOut) || (0u == uCap)) { return; }
  if ((NULL != pcHome) && ('/' == pcHome[0]))
  {
    (void)snprintf(pcOut, uCap, "%s/Pictures/Yiwei", pcHome);
  }
  else
  {
    yw_p2__copy_str(pcOut, uCap, "~/Pictures/Yiwei");
  }
}

static void yw_p2__format_hotkey_label(dm_in const char *pcSpec, dm_out char *pcOut,
                                       dm_in size_t uCap)
{
  int bCtrl = 0;
  int bShift = 0;
  int bAlt = 0;
  int bSuper = 0;
  char acKey[16] = {0};
  const char *pcP = pcSpec;

  if ((NULL == pcOut) || (0u == uCap)) { return; }
  if ((NULL == pcSpec) || ('\0' == pcSpec[0])) { yw_p2__copy_str(pcOut, uCap, "Ctrl+Shift+A"); return; }
  while ('\0' != *pcP)
  {
    char acTok[24];
    size_t uN = 0u;
    while (('\0' != *pcP) && ('+' != *pcP) && ((uN + 1u) < sizeof(acTok)))
    {
      char cCh = *pcP++;
      if ((' ' != cCh) && ('\t' != cCh))
      {
        if ((cCh >= 'A') && (cCh <= 'Z')) { cCh = (char)(cCh + ('a' - 'A')); }
        acTok[uN++] = cCh;
      }
    }
    acTok[uN] = '\0';
    if ('+' == *pcP) { pcP++; }
    if ((0 == strcmp(acTok, "ctrl")) || (0 == strcmp(acTok, "control"))) { bCtrl = 1; }
    else if (0 == strcmp(acTok, "shift")) { bShift = 1; }
    else if ((0 == strcmp(acTok, "alt")) || (0 == strcmp(acTok, "option"))) { bAlt = 1; }
    else if ((0 == strcmp(acTok, "super")) || (0 == strcmp(acTok, "meta")) ||
             (0 == strcmp(acTok, "win")) || (0 == strcmp(acTok, "cmd"))) { bSuper = 1; }
    else if (uN > 0u)
    {
      size_t uK = 0u;
      for (uK = 0u; (uK < uN) && ((uK + 1u) < sizeof(acKey)); uK++)
      {
        char cCh = acTok[uK];
        if ((cCh >= 'a') && (cCh <= 'z')) { cCh = (char)(cCh - ('a' - 'A')); }
        acKey[uK] = cCh;
      }
      acKey[uK] = '\0';
    }
  }
  (void)snprintf(pcOut, uCap, "%s%s%s%s%s", bCtrl ? "Ctrl+" : "", bShift ? "Shift+" : "",
                 bAlt ? "Alt+" : "", bSuper ? "Super+" : "", ('\0' != acKey[0]) ? acKey : "A");
}

/* ==================== 拓扑模型解析、孤立检测与 Cairo 抗锯齿绘制 ==================== */

static void yw_p2__topo_ensure_self(dm_io yw_tray_panel_p2_t *pstP2)
{
  size_t uI = 0u;
  if (NULL == pstP2) { return; }
  for (uI = 0u; uI < pstP2->uTopoCnt; uI++)
  {
    if (0u != pstP2->astTopo[uI].bIsSelf) { return; }
  }
  if (pstP2->uTopoCnt < YW_P2_TOPO_NODE_MAX)
  {
    for (uI = pstP2->uTopoCnt; uI > 0u; uI--) { pstP2->astTopo[uI] = pstP2->astTopo[uI - 1u]; }
    memset(&pstP2->astTopo[0], 0, sizeof(pstP2->astTopo[0]));
    yw_p2__copy_str(pstP2->astTopo[0].acId, sizeof(pstP2->astTopo[0].acId),
                    ('\0' != pstP2->acSelfId[0]) ? pstP2->acSelfId : "self");
    yw_p2__copy_str(pstP2->astTopo[0].acName, sizeof(pstP2->astTopo[0].acName),
                    ('\0' != pstP2->acSelfName[0]) ? pstP2->acSelfName : "这台");
    pstP2->astTopo[0].u8Os = 3u;
    pstP2->astTopo[0].bIsSelf = 1u;
    pstP2->astTopo[0].bOnline = 1u;
    pstP2->uTopoCnt++;
  }
}

static void yw_p2__topo_parse_snapshot(dm_io yw_tray_panel_p2_t *pstP2, dm_in const char *pcJson)
{
  const char *pcArr = NULL;
  const char *pcP = NULL;
  size_t uHdrLen = 0u;

  if (NULL == pstP2) { return; }
  pstP2->uTopoCnt = 0u;
  if ((NULL == pcJson) || ('\0' == pcJson[0])) { yw_p2__topo_ensure_self(pstP2); return; }
  pcArr = strstr(pcJson, "\"members\"");
  uHdrLen = (NULL != pcArr) ? (size_t)(pcArr - pcJson) : strlen(pcJson);
  yw_p2__json_str(pcJson, uHdrLen, "self_id", pstP2->acSelfId, sizeof(pstP2->acSelfId));
  yw_p2__json_str(pcJson, uHdrLen, "self_name", pstP2->acSelfName, sizeof(pstP2->acSelfName));
  if ('\0' == pstP2->acSelfName[0])
  {
    yw_p2__json_str(pcJson, uHdrLen, "name", pstP2->acSelfName, sizeof(pstP2->acSelfName));
  }
  pcP = (NULL != pcArr) ? strchr(pcArr, '[') : NULL;
  if (NULL != pcP)
  {
    pcP++;
    while (('\0' != *pcP) && (']' != *pcP) && (pstP2->uTopoCnt < YW_P2_TOPO_NODE_MAX))
    {
      const char *pcS = strchr(pcP, '{');
      const char *pcE = (NULL != pcS) ? strchr(pcS, '}') : NULL;
      const char *pcClose = strchr(pcP, ']');
      yw_p2_topo_node_st stNode;
      size_t uLen = 0u;
      const char *pcVal = NULL;

      if ((NULL == pcS) || (NULL == pcE) || ((NULL != pcClose) && (pcClose < pcS))) { break; }
      uLen = (size_t)(pcE - pcS + 1);
      memset(&stNode, 0, sizeof(stNode));
      yw_p2__json_str(pcS, uLen, "id", stNode.acId, sizeof(stNode.acId));
      yw_p2__json_str(pcS, uLen, "name", stNode.acName, sizeof(stNode.acName));
      stNode.u8Os = (uint8_t)yw_p2__json_i32(pcS, uLen, "os", 2);
      stNode.i32Gx = yw_p2__json_i32(pcS, uLen, "gx", 1);
      stNode.i32Gy = yw_p2__json_i32(pcS, uLen, "gy", 0);
      pcVal = yw_p2__json_val(pcS, uLen, "online");
      stNode.bOnline = ((NULL != pcVal) && (0 == strncmp(pcVal, "true", 4u))) ? 1u : 0u;
      if (('\0' != pstP2->acSelfId[0]) && (0 == strcmp(stNode.acId, pstP2->acSelfId)))
      {
        stNode.bIsSelf = 1u;
        stNode.bOnline = 1u;
      }
      if ('\0' != stNode.acId[0]) { pstP2->astTopo[pstP2->uTopoCnt++] = stNode; }
      pcP = pcE + 1;
    }
  }
  yw_p2__topo_ensure_self(pstP2);
}

static int yw_p2__topo_is_lonely(dm_in const yw_tray_panel_p2_t *pstP2, dm_in size_t uIdx)
{
  size_t uI = 0u;
  if ((NULL == pstP2) || (pstP2->uTopoCnt < 2u) || (uIdx >= pstP2->uTopoCnt)) { return 0; }
  for (uI = 0u; uI < pstP2->uTopoCnt; uI++)
  {
    int32_t iDx = pstP2->astTopo[uI].i32Gx - pstP2->astTopo[uIdx].i32Gx;
    int32_t iDy = pstP2->astTopo[uI].i32Gy - pstP2->astTopo[uIdx].i32Gy;
    if (uI == uIdx) { continue; }
    if ((abs(iDx) + abs(iDy)) == 1) { return 0; }
  }
  return 1;
}

static void yw_p2__topo_metrics(dm_in const yw_tray_panel_p2_t *pstP2, dm_in int iW, dm_in int iH,
                                dm_out yw_p2_grid_metrics_st *pstM)
{
  double dSq = (0u != pstP2->bTopoExpanded) ? 46.0 : 38.0;
  double dStep = dSq + ((0u != pstP2->bTopoExpanded) ? 16.0 : 12.0);
  int32_t iMinX = 0;
  int32_t iMaxX = 0;
  int32_t iMinY = 0;
  int32_t iMaxY = 0;
  size_t uI = 0u;

  for (uI = 0u; uI < pstP2->uTopoCnt; uI++)
  {
    int32_t iX = pstP2->astTopo[uI].i32Gx;
    int32_t iY = pstP2->astTopo[uI].i32Gy;
    if (0u == uI) { iMinX = iMaxX = iX; iMinY = iMaxY = iY; }
    else
    {
      if (iX < iMinX) { iMinX = iX; }
      if (iX > iMaxX) { iMaxX = iX; }
      if (iY < iMinY) { iMinY = iY; }
      if (iY > iMaxY) { iMaxY = iY; }
    }
  }
  pstM->dSq = dSq;
  pstM->dStep = dStep;
  pstM->dOx = ((double)iW * 0.5) - ((double)(iMinX + iMaxX) * 0.5 * dStep);
  pstM->dOy = (((double)iH - 16.0) * 0.5) - ((double)(iMinY + iMaxY) * 0.5 * dStep);
}

static void yw_p2__topo_node_center(dm_in const yw_tray_panel_p2_t *pstP2,
                                    dm_in const yw_p2_grid_metrics_st *pstM, dm_in size_t uIdx,
                                    dm_out double *pdCx, dm_out double *pdCy)
{
  if ((0u != pstP2->bDragging) && ((int)uIdx == pstP2->iDragIdx))
  {
    *pdCx = pstP2->dDragCurX;
    *pdCy = pstP2->dDragCurY;
  }
  else
  {
    *pdCx = pstM->dOx + ((double)pstP2->astTopo[uIdx].i32Gx * pstM->dStep);
    *pdCy = pstM->dOy + ((double)pstP2->astTopo[uIdx].i32Gy * pstM->dStep);
  }
}

static void yw_p2__cairo_set_hex(dm_io cairo_t *pstCr, dm_in uint32_t u32Hex, dm_in double dAlpha)
{
  cairo_set_source_rgba(pstCr, (double)YW_SHELL_HEX_R(u32Hex) / 255.0,
                        (double)YW_SHELL_HEX_G(u32Hex) / 255.0,
                        (double)YW_SHELL_HEX_B(u32Hex) / 255.0, dAlpha);
}

static void yw_p2__cairo_round_rect(dm_io cairo_t *pstCr, dm_in double dX, dm_in double dY,
                                    dm_in double dW, dm_in double dH)
{
  const double dR = 8.0;
  const double dPi = 3.14159265358979323846;
  cairo_new_sub_path(pstCr);
  cairo_arc(pstCr, dX + dW - dR, dY + dR, dR, -dPi * 0.5, 0.0);
  cairo_arc(pstCr, dX + dW - dR, dY + dH - dR, dR, 0.0, dPi * 0.5);
  cairo_arc(pstCr, dX + dR, dY + dH - dR, dR, dPi * 0.5, dPi);
  cairo_arc(pstCr, dX + dR, dY + dR, dR, dPi, dPi * 1.5);
  cairo_close_path(pstCr);
}

static void yw_p2__cairo_oval(dm_io cairo_t *pstCr, dm_in double dCx, dm_in double dCy,
                              dm_in double dRx, dm_in double dRy)
{
  cairo_save(pstCr);
  cairo_translate(pstCr, dCx, dCy);
  cairo_scale(pstCr, dRx, dRy);
  cairo_new_sub_path(pstCr);
  cairo_arc(pstCr, 0.0, 0.0, 1.0, 0.0, 6.28318530717958647692);
  cairo_restore(pstCr);
}

static void yw_p2__cairo_draw_os_icon(dm_io cairo_t *pstCr, dm_in uint8_t u8Os, dm_in double dX,
                                      dm_in double dY, dm_in double dS)
{
  static const double s_adWin[4][8] = {
      {3.5, 5.8, 10.6, 4.84, 10.6, 11.3, 3.5, 11.3},
      {12.0, 4.65, 20.5, 3.5, 20.5, 11.3, 12.0, 11.3},
      {3.5, 12.7, 10.6, 12.7, 10.6, 19.16, 3.5, 18.2},
      {12.0, 12.7, 20.5, 12.7, 20.5, 20.5, 12.0, 19.35}};
  static const double s_adLnx[8][6] = {
      {9.4, 2.7, 7.9, 4.5, 7.9, 7.0},     {7.9, 8.4, 7.1, 9.8, 5.9, 11.7},
      {4.8, 13.5, 4.8, 15.8, 6.1, 17.5},  {7.1, 18.8, 8.9, 19.6, 12.0, 19.6},
      {15.1, 19.6, 16.9, 18.8, 17.9, 17.5}, {19.2, 15.8, 19.2, 13.5, 18.1, 11.7},
      {16.9, 9.8, 16.1, 8.4, 16.1, 7.0},  {16.1, 4.5, 14.6, 2.7, 12.0, 2.7}};
  static const double s_adMac[8][6] = {
      {10.5, 7.4, 8.1, 7.2, 6.5, 8.5},    {4.4, 10.1, 4.2, 13.5, 5.4, 16.6},
      {6.4, 19.2, 8.0, 21.0, 9.7, 21.0},  {10.7, 21.0, 11.3, 20.3, 12.0, 20.3},
      {12.7, 20.3, 13.3, 21.0, 14.3, 21.0}, {16.0, 21.0, 17.6, 19.2, 18.6, 16.6},
      {19.8, 13.5, 19.6, 10.1, 17.5, 8.5}, {15.9, 7.2, 13.5, 7.4, 12.0, 8.7}};
  size_t uI = 0u;

  cairo_save(pstCr);
  cairo_translate(pstCr, dX, dY);
  cairo_scale(pstCr, dS / 24.0, dS / 24.0);
  cairo_new_path(pstCr);
  if (2u == u8Os)
  {
    for (uI = 0u; uI < 4u; uI++)
    {
      cairo_move_to(pstCr, s_adWin[uI][0], s_adWin[uI][1]);
      cairo_line_to(pstCr, s_adWin[uI][2], s_adWin[uI][3]);
      cairo_line_to(pstCr, s_adWin[uI][4], s_adWin[uI][5]);
      cairo_line_to(pstCr, s_adWin[uI][6], s_adWin[uI][7]);
      cairo_close_path(pstCr);
    }
  }
  else if (3u == u8Os)
  {
    cairo_set_fill_rule(pstCr, CAIRO_FILL_RULE_EVEN_ODD);
    cairo_move_to(pstCr, 12.0, 2.7);
    for (uI = 0u; uI < 8u; uI++)
    {
      cairo_curve_to(pstCr, s_adLnx[uI][0], s_adLnx[uI][1], s_adLnx[uI][2], s_adLnx[uI][3],
                     s_adLnx[uI][4], s_adLnx[uI][5]);
    }
    cairo_close_path(pstCr);
    yw_p2__cairo_oval(pstCr, 12.0, 14.25, 3.3, 3.75);
    yw_p2__cairo_oval(pstCr, 10.5, 6.35, 0.85, 0.85);
    yw_p2__cairo_oval(pstCr, 13.5, 6.35, 0.85, 0.85);
    cairo_move_to(pstCr, 10.6, 7.9);
    cairo_line_to(pstCr, 13.4, 7.9);
    cairo_line_to(pstCr, 12.0, 9.5);
    cairo_close_path(pstCr);
    yw_p2__cairo_oval(pstCr, 8.1, 20.4, 2.4, 1.0);
    yw_p2__cairo_oval(pstCr, 15.9, 20.4, 2.4, 1.0);
  }
  else
  {
    cairo_move_to(pstCr, 12.2, 7.1);
    cairo_curve_to(pstCr, 12.1, 4.8, 13.7, 2.9, 15.9, 2.7);
    cairo_curve_to(pstCr, 16.1, 4.9, 14.4, 6.9, 12.2, 7.1);
    cairo_close_path(pstCr);
    cairo_move_to(pstCr, 12.0, 8.7);
    for (uI = 0u; uI < 8u; uI++)
    {
      cairo_curve_to(pstCr, s_adMac[uI][0], s_adMac[uI][1], s_adMac[uI][2], s_adMac[uI][3],
                     s_adMac[uI][4], s_adMac[uI][5]);
    }
    cairo_close_path(pstCr);
  }
  cairo_fill(pstCr);
  cairo_restore(pstCr);
}

static void yw_p2__on_topo_draw(dm_io GtkDrawingArea *pstArea, dm_io cairo_t *pstCr, dm_in int iW,
                                dm_in int iH, dm_io gpointer pvUser)
{
  static const double s_adDash[2] = {4.0, 2.5};
  yw_tray_panel_p2_t *pstP2 = (yw_tray_panel_p2_t *)pvUser;
  yw_p2_grid_metrics_st stM;
  uint8_t bDark = 0u;
  uint32_t uCardBg = YW_SHELL_COLOR_PAPER_HEX;
  uint32_t uCardBd = 0xD4D4D1u;
  uint32_t uInk = YW_SHELL_COLOR_INK_HEX;
  uint32_t uMuted = 0x616469u;
  uint32_t uAlert = YW_SHELL_COLOR_ALERT_RED_HEX;
  uint32_t uBlue = YW_SHELL_COLOR_UPDATE_BLUE_HEX;
  size_t uI = 0u;
  size_t uJ = 0u;

  (void)pstArea;
  if ((NULL == pstP2) || (iW <= 4) || (iH <= 4)) { return; }
  bDark = (NULL != pstP2->pstModel) ? pstP2->pstModel->bDarkTheme : 0u;
  if (0u != bDark)
  {
    uCardBg = 0x343B40u; uCardBd = 0x555E64u; uInk = 0xF2F2F0u; uMuted = 0x9DA4A9u;
    uAlert = YW_SHELL_COLOR_ALERT_RED_DARK_HEX; uBlue = YW_SHELL_COLOR_UPDATE_BLUE_DARK_HEX;
  }

  cairo_set_antialias(pstCr, CAIRO_ANTIALIAS_BEST);
  yw_p2__topo_metrics(pstP2, iW, iH, &stM);

  yw_p2__cairo_round_rect(pstCr, 1.0, 1.0, (double)iW - 2.0, (double)iH - 2.0);
  yw_p2__cairo_set_hex(pstCr, bDark ? 0x262C2Fu : YW_SHELL_COLOR_PAPER_HEX,
                       pstP2->bTopoExpanded ? 0.92 : 0.65);
  cairo_fill_preserve(pstCr);
  cairo_set_line_width(pstCr, 1.0);
  if (0u != pstP2->bTopoExpanded) { cairo_set_dash(pstCr, s_adDash, 2, 0.0); }
  yw_p2__cairo_set_hex(pstCr, uCardBd, pstP2->bTopoExpanded ? 0.85 : 0.5);
  cairo_stroke(pstCr);
  cairo_set_dash(pstCr, NULL, 0, 0.0);

  /* 1. 4px 苇金连线（四邻接） */
  cairo_set_line_width(pstCr, 4.0);
  cairo_set_line_cap(pstCr, CAIRO_LINE_CAP_ROUND);
  yw_p2__cairo_set_hex(pstCr, YW_SHELL_COLOR_REED_GOLD_HEX, 1.0);
  for (uI = 0u; uI < pstP2->uTopoCnt; uI++)
  {
    double dAx = 0.0;
    double dAy = 0.0;
    yw_p2__topo_node_center(pstP2, &stM, uI, &dAx, &dAy);
    for (uJ = uI + 1u; uJ < pstP2->uTopoCnt; uJ++)
    {
      double dBx = 0.0;
      double dBy = 0.0;
      if ((abs(pstP2->astTopo[uI].i32Gx - pstP2->astTopo[uJ].i32Gx) +
           abs(pstP2->astTopo[uI].i32Gy - pstP2->astTopo[uJ].i32Gy)) != 1) { continue; }
      yw_p2__topo_node_center(pstP2, &stM, uJ, &dBx, &dBy);
      cairo_move_to(pstCr, dAx, dAy);
      cairo_line_to(pstCr, dBx, dBy);
      cairo_stroke(pstCr);
    }
  }

  /* 2. 拖拽目标吸附格预览 */
  if ((0u != pstP2->bDragging) && (pstP2->iDragIdx >= 0))
  {
    int32_t iGx = (int32_t)llround((pstP2->dDragCurX - stM.dOx) / stM.dStep);
    int32_t iGy = (int32_t)llround((pstP2->dDragCurY - stM.dOy) / stM.dStep);
    yw_p2__cairo_round_rect(pstCr, stM.dOx + ((double)iGx * stM.dStep) - (stM.dSq * 0.5),
                            stM.dOy + ((double)iGy * stM.dStep) - (stM.dSq * 0.5), stM.dSq,
                            stM.dSq);
    cairo_set_dash(pstCr, s_adDash, 2, 0.0);
    cairo_set_line_width(pstCr, 1.8);
    yw_p2__cairo_set_hex(pstCr, YW_SHELL_COLOR_REED_GOLD_HEX, 0.9);
    cairo_stroke(pstCr);
    cairo_set_dash(pstCr, NULL, 0, 0.0);
  }

  /* 3. 设备卡片、OS 剪影与设备名 */
  for (uI = 0u; uI < pstP2->uTopoCnt; uI++)
  {
    const yw_p2_topo_node_st *pstN = &pstP2->astTopo[uI];
    double dCx = 0.0;
    double dCy = 0.0;
    double dRx = 0.0;
    double dRy = 0.0;
    double dAlpha = ((0u != pstN->bIsSelf) || (0u != pstN->bOnline)) ? 1.0 : 0.45;
    int bLonely = yw_p2__topo_is_lonely(pstP2, uI);
    int bSel = ((0u == pstN->bIsSelf) && (0 == strcmp(pstP2->acSelectedPeerId, pstN->acId))) ? 1 : 0;
    double dIcoS = stM.dSq * 0.56;
    const char *pcLbl = pstN->bIsSelf ? "这台" : (('\0' != pstN->acName[0]) ? pstN->acName : "电脑");
    PangoLayout *pstLay = NULL;
    PangoFontDescription *pstFd = NULL;

    yw_p2__topo_node_center(pstP2, &stM, uI, &dCx, &dCy);
    dRx = dCx - (stM.dSq * 0.5);
    dRy = dCy - (stM.dSq * 0.5);
    yw_p2__cairo_round_rect(pstCr, dRx, dRy, stM.dSq, stM.dSq);
    yw_p2__cairo_set_hex(pstCr, uCardBg, dAlpha);
    cairo_fill_preserve(pstCr);
    if (0 != bLonely)
    {
      cairo_set_dash(pstCr, s_adDash, 2, 0.0);
      cairo_set_line_width(pstCr, 1.5);
      yw_p2__cairo_set_hex(pstCr, uAlert, dAlpha);
    }
    else if (0u != pstN->bIsSelf)
    {
      cairo_set_line_width(pstCr, 2.2);
      yw_p2__cairo_set_hex(pstCr, YW_SHELL_COLOR_REED_GOLD_HEX, 1.0);
    }
    else
    {
      cairo_set_line_width(pstCr, 1.0);
      yw_p2__cairo_set_hex(pstCr, uCardBd, dAlpha);
    }
    cairo_stroke(pstCr);
    cairo_set_dash(pstCr, NULL, 0, 0.0);
    if (0 != bSel)
    {
      yw_p2__cairo_round_rect(pstCr, dRx - 2.5, dRy - 2.5, stM.dSq + 5.0, stM.dSq + 5.0);
      cairo_set_line_width(pstCr, 2.0);
      yw_p2__cairo_set_hex(pstCr, uBlue, 1.0);
      cairo_stroke(pstCr);
    }
    yw_p2__cairo_set_hex(pstCr, bLonely ? uAlert : uInk, dAlpha);
    yw_p2__cairo_draw_os_icon(pstCr, pstN->u8Os, dCx - (dIcoS * 0.5), dCy - (dIcoS * 0.5), dIcoS);

    pstLay = pango_cairo_create_layout(pstCr);
    pstFd = pango_font_description_from_string(pstN->bIsSelf ? "Sans SemiBold 8.5" : "Sans 8.5");
    pango_layout_set_font_description(pstLay, pstFd);
    pango_layout_set_text(pstLay, pcLbl, -1);
    pango_layout_set_width(pstLay, (int)(66.0 * PANGO_SCALE));
    pango_layout_set_ellipsize(pstLay, PANGO_ELLIPSIZE_END);
    pango_layout_set_alignment(pstLay, PANGO_ALIGN_CENTER);
    yw_p2__cairo_set_hex(pstCr, pstN->bIsSelf ? uInk : uMuted, 1.0);
    cairo_move_to(pstCr, dCx - 33.0, dRy + stM.dSq + 2.0);
    pango_cairo_show_layout(pstCr, pstLay);
    pango_font_description_free(pstFd);
    g_object_unref(pstLay);
  }
}

static int yw_p2__topo_hit_test(dm_in const yw_tray_panel_p2_t *pstP2, dm_in double dX,
                                dm_in double dY)
{
  yw_p2_grid_metrics_st stM;
  size_t uI = 0u;
  yw_p2__topo_metrics(pstP2, gtk_widget_get_width(pstP2->pstTopoArea),
                      gtk_widget_get_height(pstP2->pstTopoArea), &stM);
  for (uI = 0u; uI < pstP2->uTopoCnt; uI++)
  {
    double dCx = 0.0;
    double dCy = 0.0;
    double dHalf = (stM.dSq * 0.5) + 6.0;
    yw_p2__topo_node_center(pstP2, &stM, uI, &dCx, &dCy);
    if ((dX >= (dCx - dHalf)) && (dX <= (dCx + dHalf)) && (dY >= (dCy - dHalf)) &&
        (dY <= (dCy + dHalf + 14.0)))
    {
      return (int)uI;
    }
  }
  return -1;
}

static void yw_p2__update_topo_warn(dm_io yw_tray_panel_p2_t *pstP2)
{
  size_t uI = 0u;
  int bHasLonely = 0;
  if ((NULL == pstP2) || (NULL == pstP2->pstLblTopoWarn)) { return; }
  for (uI = 0u; uI < pstP2->uTopoCnt; uI++)
  {
    if (((0u != pstP2->astTopo[uI].bOnline) || (0u != pstP2->astTopo[uI].bIsSelf)) &&
        (0 != yw_p2__topo_is_lonely(pstP2, uI)))
    {
      bHasLonely = 1;
      break;
    }
  }
  gtk_widget_set_visible(pstP2->pstLblTopoWarn, 0 != bHasLonely);
}

static void yw_p2__sync_topo_neighbors(dm_io yw_tray_panel_p2_t *pstP2)
{
  static const int32_t s_aiDirs[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
  static const yw_linux_kvm_edge_et s_aeEdges[4] = {
      YW_LINUX_KVM_EDGE_LEFT, YW_LINUX_KVM_EDGE_RIGHT, YW_LINUX_KVM_EDGE_TOP,
      YW_LINUX_KVM_EDGE_BOTTOM};
  yw_linux_kvm_topo_node_st astNodes[YW_P2_TOPO_NODE_MAX];
  char aacEdges[5][YW_LINUX_KVM_PEER_ID_CAP];
  size_t uI = 0u;

  if ((NULL == pstP2) || (NULL == pstP2->stExtCbs.pfOnPeerPlaced)) { return; }
  memset(astNodes, 0, sizeof(astNodes));
  for (uI = 0u; (uI < pstP2->uTopoCnt) && (uI < YW_P2_TOPO_NODE_MAX); uI++)
  {
    yw_p2__copy_str(astNodes[uI].acPeerId, sizeof(astNodes[uI].acPeerId), pstP2->astTopo[uI].acId);
    astNodes[uI].i32Gx = (int32)pstP2->astTopo[uI].i32Gx;
    astNodes[uI].i32Gy = (int32)pstP2->astTopo[uI].i32Gy;
    astNodes[uI].bIsSelf = (0u != pstP2->astTopo[uI].bIsSelf) ? DM_TRUE : DM_FALSE;
    astNodes[uI].bOnline = (0u != pstP2->astTopo[uI].bOnline) ? DM_TRUE : DM_FALSE;
  }
  yw_linux_kvm_resolve_neighbors(astNodes, uI, aacEdges);
  for (uI = 0u; uI < 4u; uI++)
  {
    pstP2->stExtCbs.pfOnPeerPlaced(pstP2->stExtCbs.pvUser, aacEdges[s_aeEdges[uI]], s_aiDirs[uI][0],
                                   s_aiDirs[uI][1]);
  }
}

static void yw_p2__rebuild_lists(dm_io yw_tray_panel_p2_t *pstP2);

static void yw_p2__on_topo_drag_begin(dm_io GtkGestureDrag *pstDrag, dm_in double dStartX,
                                      dm_in double dStartY, dm_io gpointer pvUser)
{
  yw_tray_panel_p2_t *pstP2 = (yw_tray_panel_p2_t *)pvUser;
  (void)pstDrag;
  if (NULL == pstP2) { return; }
  pstP2->iDragIdx = yw_p2__topo_hit_test(pstP2, dStartX, dStartY);
  pstP2->bDragging = 0u;
  pstP2->dDragStartX = pstP2->dDragCurX = dStartX;
  pstP2->dDragStartY = pstP2->dDragCurY = dStartY;
}

static void yw_p2__on_topo_drag_update(dm_io GtkGestureDrag *pstDrag, dm_in double dOffX,
                                       dm_in double dOffY, dm_io gpointer pvUser)
{
  yw_tray_panel_p2_t *pstP2 = (yw_tray_panel_p2_t *)pvUser;
  (void)pstDrag;
  if ((NULL == pstP2) || (pstP2->iDragIdx < 0)) { return; }
  if ((fabs(dOffX) >= YW_P2_DRAG_THRESH_PX) || (fabs(dOffY) >= YW_P2_DRAG_THRESH_PX))
  {
    pstP2->bDragging = 1u;
  }
  if (0u != pstP2->bDragging)
  {
    pstP2->dDragCurX = pstP2->dDragStartX + dOffX;
    pstP2->dDragCurY = pstP2->dDragStartY + dOffY;
    gtk_widget_queue_draw(pstP2->pstTopoArea);
  }
}

static void yw_p2__on_topo_drag_end(dm_io GtkGestureDrag *pstDrag, dm_in double dOffX,
                                    dm_in double dOffY, dm_io gpointer pvUser)
{
  yw_tray_panel_p2_t *pstP2 = (yw_tray_panel_p2_t *)pvUser;
  int iIdx = -1;
  (void)pstDrag;
  if ((NULL == pstP2) || (pstP2->iDragIdx < 0)) { return; }
  iIdx = pstP2->iDragIdx;
  if (0u == pstP2->bDragging)
  {
    if (((size_t)iIdx < pstP2->uTopoCnt) && (0u == pstP2->astTopo[iIdx].bIsSelf))
    {
      yw_p2__copy_str(pstP2->acSelectedPeerId, sizeof(pstP2->acSelectedPeerId),
                      pstP2->astTopo[iIdx].acId);
      yw_p2__rebuild_lists(pstP2);
    }
    pstP2->iDragIdx = -1;
    gtk_widget_queue_draw(pstP2->pstTopoArea);
    return;
  }
  {
    yw_p2_grid_metrics_st stM;
    int32_t iGx = 0;
    int32_t iGy = 0;
    int bOcc = 0;
    size_t uI = 0u;
    yw_p2__topo_metrics(pstP2, gtk_widget_get_width(pstP2->pstTopoArea),
                        gtk_widget_get_height(pstP2->pstTopoArea), &stM);
    iGx = (int32_t)llround(((pstP2->dDragStartX + dOffX) - stM.dOx) / stM.dStep);
    iGy = (int32_t)llround(((pstP2->dDragStartY + dOffY) - stM.dOy) / stM.dStep);
    for (uI = 0u; uI < pstP2->uTopoCnt; uI++)
    {
      if (((int)uI != iIdx) && (pstP2->astTopo[uI].i32Gx == iGx) &&
          (pstP2->astTopo[uI].i32Gy == iGy))
      {
        bOcc = 1;
        break;
      }
    }
    pstP2->bDragging = 0u;
    pstP2->iDragIdx = -1;
    if ((0 == bOcc) && ((size_t)iIdx < pstP2->uTopoCnt))
    {
      int32 i32St = 0;
      pstP2->astTopo[iIdx].i32Gx = iGx;
      pstP2->astTopo[iIdx].i32Gy = iGy;
      (void)yw_shell_p2_share_place(yw_linux_ipc_raw(pstP2->pstIpc), pstP2->astTopo[iIdx].acId,
                                    (int32)iGx, (int32)iGy, &i32St, YW_SHELL_P2_TIMEOUT_MS);
      yw_p2__sync_topo_neighbors(pstP2);
      yw_p2__update_topo_warn(pstP2);
    }
    gtk_widget_queue_draw(pstP2->pstTopoArea);
  }
}

static void yw_p2__on_topo_expand_btn(dm_io GtkButton *pstBtn, dm_io gpointer pvUser)
{
  yw_tray_panel_p2_t *pstP2 = (yw_tray_panel_p2_t *)pvUser;
  if (NULL == pstP2) { return; }
  pstP2->bTopoExpanded = (0u == pstP2->bTopoExpanded) ? 1u : 0u;
  gtk_widget_set_size_request(pstP2->pstTopoArea, -1,
                              pstP2->bTopoExpanded ? YW_P2_TOPO_H_EXPANDED : YW_P2_TOPO_H_COMPACT);
  gtk_button_set_label(pstBtn, pstP2->bTopoExpanded ? "收起摆位" : "展开摆位");
  gtk_widget_queue_draw(pstP2->pstTopoArea);
}

/* ==================== 面板通用辅助与截图/键鼠交互回调 ==================== */

static void yw_p2__clear_box(dm_io GtkWidget *pstBox)
{
  GtkWidget *pstChild = NULL;
  while ((NULL != pstBox) && (NULL != (pstChild = gtk_widget_get_first_child(pstBox))))
  {
    gtk_box_remove(GTK_BOX(pstBox), pstChild);
  }
}

static void yw_p2__set_hint(dm_io yw_tray_panel_p2_t *pstP2, dm_in const char *pcText)
{
  const char *pcSafe = (NULL != pcText) ? pcText : "";
  if ((NULL != pstP2) && (NULL != pstP2->pstLblShareHint))
  {
    gtk_label_set_text(GTK_LABEL(pstP2->pstLblShareHint), pcSafe);
    gtk_widget_set_visible(pstP2->pstLblShareHint, '\0' != pcSafe[0]);
  }
}

static void yw_p2__notify_kvm_opts(dm_io yw_tray_panel_p2_t *pstP2)
{
  if ((NULL != pstP2) && (NULL != pstP2->stExtCbs.pfOnKvmOptsChanged))
  {
    pstP2->stExtCbs.pfOnKvmOptsChanged(
        pstP2->stExtCbs.pvUser, (0u != (pstP2->u8P2Flags & YW_P2_CFG_FLAG_SHARE_ENABLED)) ? 1u : 0u,
        (0u != (pstP2->u8P2Flags & YW_P2_CFG_FLAG_SHARE_KM)) ? 1u : 0u,
        (0u != (pstP2->u8P2Flags & YW_P2_CFG_FLAG_SHARE_TAKE_BACK)) ? 1u : 0u,
        (0u != (pstP2->u8P2Flags & YW_P2_CFG_FLAG_SHARE_EDGE_GUARD)) ? 1u : 0u);
  }
}

static gboolean yw_p2__on_cap_sw(dm_io GtkSwitch *pstSw, dm_in gboolean bState,
                                 dm_io gpointer pvUser)
{
  yw_tray_panel_p2_t *pstP2 = (yw_tray_panel_p2_t *)pvUser;
  int32 i32St = 0;
  uint8_t bOn = bState ? 1u : 0u;
  (void)pstSw;
  if ((NULL != pstP2) && (0u == pstP2->bRefreshing))
  {
    pstP2->u8P2Flags = bOn ? (uint8_t)(pstP2->u8P2Flags | YW_P2_CFG_FLAG_CAP_ENABLED)
                           : (uint8_t)(pstP2->u8P2Flags & (~YW_P2_CFG_FLAG_CAP_ENABLED));
    gtk_widget_set_sensitive(pstP2->pstBtnCapShot, 0u != bOn);
    gtk_widget_set_sensitive(pstP2->pstBtnCapLong, 0u != bOn);
    (void)yw_shell_p2_set_opt(yw_linux_ipc_raw(pstP2->pstIpc), (uint16)YW_OP_CAPTURE_SET_OPT,
                              (uint8)YW_P2_OPT_CAP_ENABLED, bOn, NULL, NULL, &i32St,
                              YW_SHELL_P2_TIMEOUT_MS);
    if (NULL != pstP2->stExtCbs.pfOnCaptureEnabledChanged)
    {
      pstP2->stExtCbs.pfOnCaptureEnabledChanged(pstP2->stExtCbs.pvUser, bOn);
    }
  }
  return FALSE;
}

static void yw_p2__on_cap_btn(dm_io GtkButton *pstBtn, dm_io gpointer pvUser)
{
  yw_tray_panel_p2_t *pstP2 = (yw_tray_panel_p2_t *)pvUser;
  uint8_t u8Mode = (uint8_t)GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(pstBtn), "yw-cap-mode"));
  int32 i32St = 0;
  if ((NULL == pstP2) || (0u == u8Mode)) { return; }
  if (NULL != pstP2->stExtCbs.pfOnCaptureTrigger)
  {
    pstP2->stExtCbs.pfOnCaptureTrigger(pstP2->stExtCbs.pvUser, u8Mode);
  }
  else
  {
    (void)yw_shell_p2_cap_trigger(yw_linux_ipc_raw(pstP2->pstIpc), u8Mode, &i32St,
                                  YW_SHELL_P2_TIMEOUT_MS);
  }
}

static void yw_p2__on_cap_dir_done(dm_io GObject *pstSrc, dm_io GAsyncResult *pstRes,
                                   dm_io gpointer pvUser)
{
  yw_tray_panel_p2_t *pstP2 = (yw_tray_panel_p2_t *)pvUser;
  GFile *pstFile = gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(pstSrc), pstRes, NULL);
  if (NULL != pstFile)
  {
    char *pcPath = g_file_get_path(pstFile);
    if ((NULL != pcPath) && (NULL != pstP2))
    {
      int32 i32St = 0;
      (void)mkdir(pcPath, 0755);
      (void)yw_shell_p2_set_opt(yw_linux_ipc_raw(pstP2->pstIpc), (uint16)YW_OP_CAPTURE_SET_OPT,
                                (uint8)YW_P2_OPT_CAP_DIR, 0u, pcPath, NULL, &i32St,
                                YW_SHELL_P2_TIMEOUT_MS);
      yw_p2__copy_str(pstP2->acCapSaveDir, sizeof(pstP2->acCapSaveDir), pcPath);
      gtk_label_set_text(GTK_LABEL(pstP2->pstLblCapDir), pcPath);
      gtk_widget_set_tooltip_text(pstP2->pstLblCapDir, pcPath);
      if (NULL != pstP2->stExtCbs.pfOnCaptureDirChanged)
      {
        pstP2->stExtCbs.pfOnCaptureDirChanged(pstP2->stExtCbs.pvUser, pcPath);
      }
      g_free(pcPath);
    }
    g_object_unref(pstFile);
  }
}

static void yw_p2__on_pick_cap_dir(dm_io GtkButton *pstBtn, dm_io gpointer pvUser)
{
  yw_tray_panel_p2_t *pstP2 = (yw_tray_panel_p2_t *)pvUser;
  GtkFileDialog *pstDlg = gtk_file_dialog_new();
  (void)pstBtn;
  gtk_file_dialog_set_title(pstDlg, "选择截图保存目录");
  gtk_file_dialog_select_folder(pstDlg, pstP2->pstParentWin, pstP2->pstCancel,
                                yw_p2__on_cap_dir_done, pstP2);
  g_object_unref(pstDlg);
}

static gboolean yw_p2__on_kvm_opt_sw(dm_io GtkSwitch *pstSw, dm_in gboolean bState,
                                     dm_io gpointer pvUser)
{
  yw_tray_panel_p2_t *pstP2 = (yw_tray_panel_p2_t *)pvUser;
  uint8_t u8Opt = (uint8_t)GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(pstSw), "yw-opt-key"));
  uint8_t u8Flag = (uint8_t)GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(pstSw), "yw-cfg-flag"));
  uint8_t bOn = bState ? 1u : 0u;
  int32 i32St = 0;

  if ((NULL != pstP2) && (0u == pstP2->bRefreshing) && (0u != u8Opt))
  {
    pstP2->u8P2Flags =
        bOn ? (uint8_t)(pstP2->u8P2Flags | u8Flag) : (uint8_t)(pstP2->u8P2Flags & (~u8Flag));
    (void)yw_shell_p2_set_opt(yw_linux_ipc_raw(pstP2->pstIpc), (uint16)YW_OP_SHARE_SET_OPT, u8Opt,
                              bOn, NULL, NULL, &i32St, YW_SHELL_P2_TIMEOUT_MS);
    yw_p2__notify_kvm_opts(pstP2);
  }
  return FALSE;
}

/* ==================== 设备列表、配对与文件传输回调 ==================== */

static void yw_p2__on_peer_select(dm_io GtkButton *pstBtn, dm_io gpointer pvUser)
{
  yw_tray_panel_p2_t *pstP2 = (yw_tray_panel_p2_t *)pvUser;
  const char *pcId = (const char *)g_object_get_data(G_OBJECT(pstBtn), "yw-pid");
  if ((NULL != pstP2) && (NULL != pcId))
  {
    yw_p2__copy_str(pstP2->acSelectedPeerId, sizeof(pstP2->acSelectedPeerId), pcId);
    yw_p2__rebuild_lists(pstP2);
    gtk_widget_queue_draw(pstP2->pstTopoArea);
  }
}

static void yw_p2__on_peer_forget(dm_io GtkButton *pstBtn, dm_io gpointer pvUser)
{
  yw_tray_panel_p2_t *pstP2 = (yw_tray_panel_p2_t *)pvUser;
  const char *pcId = (const char *)g_object_get_data(G_OBJECT(pstBtn), "yw-pid");
  int32 i32St = 0;
  if ((NULL != pstP2) && (NULL != pcId))
  {
    (void)yw_shell_p2_share_forget(yw_linux_ipc_raw(pstP2->pstIpc), pcId, &i32St,
                                   YW_SHELL_P2_TIMEOUT_MS);
    yw_tray_panel_p2_sync(pstP2);
  }
}

static void yw_p2__on_found_fill(dm_io GtkButton *pstBtn, dm_io gpointer pvUser)
{
  yw_tray_panel_p2_t *pstP2 = (yw_tray_panel_p2_t *)pvUser;
  const char *pcAddr = (const char *)g_object_get_data(G_OBJECT(pstBtn), "yw-addr");
  if ((NULL != pstP2) && (NULL != pcAddr))
  {
    gtk_editable_set_text(GTK_EDITABLE(pstP2->pstEntryJoinAddr), pcAddr);
    gtk_widget_grab_focus(pstP2->pstEntryJoinCode);
    yw_p2__set_hint(pstP2, "已填入发现设备地址，请输入 8 位校验码后点「加入」");
  }
}

static void yw_p2__on_xfer_cancel(dm_io GtkButton *pstBtn, dm_io gpointer pvUser)
{
  yw_tray_panel_p2_t *pstP2 = (yw_tray_panel_p2_t *)pvUser;
  uint32_t u32Id = (uint32_t)GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(pstBtn), "yw-xid"));
  int32 i32St = 0;
  if ((NULL != pstP2) && (0u != u32Id))
  {
    (void)yw_shell_p2_share_cancel_xfer(yw_linux_ipc_raw(pstP2->pstIpc), u32Id, &i32St,
                                        YW_SHELL_P2_TIMEOUT_MS);
  }
}

static void yw_p2__rebuild_xfers(dm_io yw_tray_panel_p2_t *pstP2)
{
  uint32_t uI = 0u;
  uint32_t uCnt = 0u;
  if ((NULL == pstP2) || (NULL == pstP2->pstModel)) { return; }
  yw_p2__clear_box(pstP2->pstBoxXfers);
  uCnt = (pstP2->pstModel->stShare.u32XferCount <= YW_LNX_SHARE_XFER_MAX)
             ? pstP2->pstModel->stShare.u32XferCount
             : YW_LNX_SHARE_XFER_MAX;
  for (uI = 0u; uI < uCnt; uI++)
  {
    const yw_shell_share_xfer_ev_st *pstX = &pstP2->pstModel->stShare.astXfers[uI];
    char acTxt[320];
    double dFrac = (pstX->u64TotalBytes > 0u)
                       ? ((double)pstX->u64DoneBytes / (double)pstX->u64TotalBytes)
                       : ((YW_SHARE_XFER_DONE == pstX->u8State) ? 1.0 : 0.0);
    GtkWidget *pstWrap = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget *pstRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *pstLbl = NULL;
    GtkWidget *pstBar = gtk_progress_bar_new();

    if (dFrac > 1.0) { dFrac = 1.0; }
    (void)snprintf(acTxt, sizeof(acTxt), "%s %s (%s)", pstX->u8IsSend ? "发送" : "接收",
                   pstX->acTitle,
                   (YW_SHARE_XFER_DONE == pstX->u8State)
                       ? "完成"
                       : ((YW_SHARE_XFER_FAILED == pstX->u8State) ? "失败/取消" : "进行中"));
    pstLbl = gtk_label_new(acTxt);
    gtk_widget_set_hexpand(pstLbl, TRUE);
    gtk_label_set_xalign(GTK_LABEL(pstLbl), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(pstLbl), PANGO_ELLIPSIZE_END);
    gtk_box_append(GTK_BOX(pstRow), pstLbl);
    if (YW_SHARE_XFER_ACTIVE == pstX->u8State)
    {
      GtkWidget *pstCancel = gtk_button_new_with_label("取消");
      g_object_set_data(G_OBJECT(pstCancel), "yw-xid", GUINT_TO_POINTER((guint)pstX->u32XferId));
      (void)g_signal_connect(pstCancel, "clicked", G_CALLBACK(yw_p2__on_xfer_cancel), pstP2);
      gtk_box_append(GTK_BOX(pstRow), pstCancel);
    }
    gtk_widget_add_css_class(pstBar, "yw-gold-progress");
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(pstBar), dFrac);
    gtk_box_append(GTK_BOX(pstWrap), pstRow);
    gtk_box_append(GTK_BOX(pstWrap), pstBar);
    gtk_box_append(GTK_BOX(pstP2->pstBoxXfers), pstWrap);
  }
  gtk_widget_set_visible(pstP2->pstBoxXfers, uCnt > 0u);
}

static void yw_p2__rebuild_lists(dm_io yw_tray_panel_p2_t *pstP2)
{
  size_t uI = 0u;
  if (NULL == pstP2) { return; }
  yw_p2__clear_box(pstP2->pstBoxPeers);
  if (0u == pstP2->uPeerCnt)
  {
    GtkWidget *pstEmpty = gtk_label_new("暂无已配对设备");
    gtk_label_set_xalign(GTK_LABEL(pstEmpty), 0.0f);
    gtk_widget_add_css_class(pstEmpty, "yw-muted");
    gtk_box_append(GTK_BOX(pstP2->pstBoxPeers), pstEmpty);
  }
  for (uI = 0u; uI < pstP2->uPeerCnt; uI++)
  {
    const yw_tray_share_peer_st *pstP = &pstP2->astPeers[uI];
    char acLbl[128];
    int bSel = (0 == strcmp(pstP2->acSelectedPeerId, pstP->acId)) ? 1 : 0;
    GtkWidget *pstRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    GtkWidget *pstSelBtn = NULL;
    GtkWidget *pstDelBtn = gtk_button_new_with_label("请出");

    if (('\0' == pstP2->acSelectedPeerId[0]) && (0u != pstP->bOnline))
    {
      yw_p2__copy_str(pstP2->acSelectedPeerId, sizeof(pstP2->acSelectedPeerId), pstP->acId);
      bSel = 1;
    }
    (void)snprintf(acLbl, sizeof(acLbl), "%s%s (%s)", bSel ? "[已选] " : "", pstP->acName,
                   pstP->bOnline ? "在线" : "离线");
    pstSelBtn = gtk_button_new_with_label(acLbl);
    if (0 != bSel) { gtk_widget_add_css_class(pstSelBtn, "yw-btn-primary"); }
    gtk_widget_add_css_class(pstDelBtn, "yw-btn-danger");
    gtk_widget_set_hexpand(pstSelBtn, TRUE);
    g_object_set_data_full(G_OBJECT(pstSelBtn), "yw-pid", g_strdup(pstP->acId), g_free);
    g_object_set_data_full(G_OBJECT(pstDelBtn), "yw-pid", g_strdup(pstP->acId), g_free);
    (void)g_signal_connect(pstSelBtn, "clicked", G_CALLBACK(yw_p2__on_peer_select), pstP2);
    (void)g_signal_connect(pstDelBtn, "clicked", G_CALLBACK(yw_p2__on_peer_forget), pstP2);
    gtk_box_append(GTK_BOX(pstRow), pstSelBtn);
    gtk_box_append(GTK_BOX(pstRow), pstDelBtn);
    gtk_box_append(GTK_BOX(pstP2->pstBoxPeers), pstRow);
  }

  yw_p2__clear_box(pstP2->pstBoxFound);
  if (0u == pstP2->uFoundCnt)
  {
    GtkWidget *pstEmptyFound = gtk_label_new("暂未发现其他局域网设备");
    gtk_label_set_xalign(GTK_LABEL(pstEmptyFound), 0.0f);
    gtk_widget_add_css_class(pstEmptyFound, "yw-muted");
    gtk_box_append(GTK_BOX(pstP2->pstBoxFound), pstEmptyFound);
  }
  for (uI = 0u; uI < pstP2->uFoundCnt; uI++)
  {
    const yw_p2_found_st *pstF = &pstP2->astFound[uI];
    char acAddr[96];
    GtkWidget *pstRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    GtkWidget *pstLbl = gtk_label_new(pstF->acName);
    GtkWidget *pstBtn = gtk_button_new_with_label("加入");
    (void)snprintf(acAddr, sizeof(acAddr), "%s:%u", pstF->acIp,
                   (unsigned int)(pstF->u16Port ? pstF->u16Port : YW_TRAY_SHARE_DEFAULT_PORT));
    gtk_widget_set_hexpand(pstLbl, TRUE);
    gtk_label_set_xalign(GTK_LABEL(pstLbl), 0.0f);
    g_object_set_data_full(G_OBJECT(pstBtn), "yw-addr", g_strdup(acAddr), g_free);
    (void)g_signal_connect(pstBtn, "clicked", G_CALLBACK(yw_p2__on_found_fill), pstP2);
    gtk_box_append(GTK_BOX(pstRow), pstLbl);
    gtk_box_append(GTK_BOX(pstRow), pstBtn);
    gtk_box_append(GTK_BOX(pstP2->pstBoxFound), pstRow);
  }
  yw_p2__update_topo_warn(pstP2);
}

static void yw_p2__send_paths(dm_io yw_tray_panel_p2_t *pstP2, dm_in const char *const *ppcPaths,
                              dm_in uint32_t u32Cnt)
{
  char acErr[256];
  uint32_t u32Xid = 0u;
  int iRc = DM_PLUG_OK;
  if ((NULL == pstP2) || (0u == u32Cnt)) { return; }
  if (YW_LNX_ERR_RANGE ==
      yw_linux_share_check_send_count(&pstP2->pstModel->stShare, u32Cnt, acErr, sizeof(acErr)))
  {
    yw_p2__set_hint(pstP2, acErr);
    return;
  }
  if ('\0' == pstP2->acSelectedPeerId[0])
  {
    yw_p2__set_hint(pstP2, "请先在上方列表或拓扑图中选择一台在线目标设备");
    return;
  }
  iRc = yw_linux_ipc_share_send_files(pstP2->pstIpc, pstP2->acSelectedPeerId, ppcPaths, u32Cnt,
                                      &u32Xid, acErr, sizeof(acErr));
  yw_p2__set_hint(pstP2, (DM_PLUG_OK == iRc) ? "已提交传输任务"
                                             : (('\0' != acErr[0]) ? acErr : "发送文件失败"));
}

static gboolean yw_p2__on_share_sw(dm_io GtkSwitch *pstSw, dm_in gboolean bState,
                                   dm_io gpointer pvUser)
{
  yw_tray_panel_p2_t *pstP2 = (yw_tray_panel_p2_t *)pvUser;
  int32 i32St = 0;
  uint8_t bOn = bState ? 1u : 0u;
  (void)pstSw;
  if ((NULL != pstP2) && (0u == pstP2->bRefreshing))
  {
    pstP2->u8P2Flags = bOn ? (uint8_t)(pstP2->u8P2Flags | YW_P2_CFG_FLAG_SHARE_ENABLED)
                           : (uint8_t)(pstP2->u8P2Flags & (~YW_P2_CFG_FLAG_SHARE_ENABLED));
    (void)yw_shell_p2_set_bool_op(yw_linux_ipc_raw(pstP2->pstIpc), (uint16)YW_OP_SHARE_SET_ENABLED,
                                  bOn, NULL, NULL, &i32St, YW_SHELL_P2_TIMEOUT_MS);
    yw_p2__notify_kvm_opts(pstP2);
    yw_tray_panel_p2_sync(pstP2);
  }
  return FALSE;
}

static void yw_p2__on_renew_code(dm_io GtkButton *pstBtn, dm_io gpointer pvUser)
{
  yw_tray_panel_p2_t *pstP2 = (yw_tray_panel_p2_t *)pvUser;
  char acCode[24];
  int32 i32St = 0;
  (void)pstBtn;
  if ((NULL != pstP2) &&
      (DM_PLUG_OK == yw_shell_p2_share_renew_code(yw_linux_ipc_raw(pstP2->pstIpc), acCode,
                                                  sizeof(acCode), &i32St,
                                                  YW_SHELL_P2_TIMEOUT_MS)) &&
      (0 == i32St))
  {
    yw_p2__copy_str(pstP2->pstModel->stShare.acSelfCode,
                    sizeof(pstP2->pstModel->stShare.acSelfCode), acCode);
    gtk_label_set_text(GTK_LABEL(pstP2->pstLblSelfCode), acCode);
  }
}

static void yw_p2__on_join_clicked(dm_io GtkButton *pstBtn, dm_io gpointer pvUser)
{
  yw_tray_panel_p2_t *pstP2 = (yw_tray_panel_p2_t *)pvUser;
  char acHost[96];
  uint16_t u16Port = (uint16_t)YW_TRAY_SHARE_DEFAULT_PORT;
  const char *pcAddr = NULL;
  const char *pcCode = NULL;
  int32 i32St = 0;
  (void)pstBtn;
  if (NULL == pstP2) { return; }
  pcAddr = gtk_editable_get_text(GTK_EDITABLE(pstP2->pstEntryJoinAddr));
  pcCode = gtk_editable_get_text(GTK_EDITABLE(pstP2->pstEntryJoinCode));
  if ((0 != yw_tray_panel_parse_host_port(pcAddr, acHost, sizeof(acHost), &u16Port)) ||
      (NULL == pcCode) || ('\0' == pcCode[0]))
  {
    yw_p2__set_hint(pstP2, "请输入有效 IP[:47800] 与 8 位校验码");
    return;
  }
  if (DM_PLUG_OK == yw_shell_p2_share_join(yw_linux_ipc_raw(pstP2->pstIpc), acHost, u16Port,
                                           pcCode, &i32St, YW_SHELL_P2_TIMEOUT_MS))
  {
    yw_p2__set_hint(pstP2, (0 == i32St) ? "已发送配对请求，请在对方电脑确认"
                                        : "配对请求未受理，请检查端口 47800 与校验码");
  }
  else
  {
    yw_p2__set_hint(pstP2, "局域网互传服务未就绪");
  }
}

static void yw_p2__on_ask_btn(dm_io GtkButton *pstBtn, dm_io gpointer pvUser)
{
  yw_tray_panel_p2_t *pstP2 = (yw_tray_panel_p2_t *)pvUser;
  uint8_t bAllow = (uint8_t)GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(pstBtn), "yw-allow"));
  int32 i32St = 0;
  if ((NULL != pstP2) && ('\0' != pstP2->acAskPeerId[0]))
  {
    (void)yw_shell_p2_share_confirm(yw_linux_ipc_raw(pstP2->pstIpc), pstP2->acAskPeerId, bAllow,
                                    &i32St, YW_SHELL_P2_TIMEOUT_MS);
    pstP2->acAskPeerId[0] = '\0';
    gtk_widget_set_visible(pstP2->pstBoxAsk, FALSE);
    yw_tray_panel_p2_sync(pstP2);
  }
}

static void yw_p2__on_recv_dir_done(dm_io GObject *pstSrc, dm_io GAsyncResult *pstRes,
                                    dm_io gpointer pvUser)
{
  yw_tray_panel_p2_t *pstP2 = (yw_tray_panel_p2_t *)pvUser;
  GFile *pstFile = gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(pstSrc), pstRes, NULL);
  if (NULL != pstFile)
  {
    char *pcPath = g_file_get_path(pstFile);
    if ((NULL != pcPath) && (NULL != pstP2))
    {
      int32 i32St = 0;
      (void)mkdir(pcPath, 0755);
      (void)yw_shell_p2_set_opt(yw_linux_ipc_raw(pstP2->pstIpc), (uint16)YW_OP_SHARE_SET_OPT,
                                (uint8)YW_P2_OPT_SHARE_RECV_DIR, 0u, pcPath, NULL, &i32St,
                                YW_SHELL_P2_TIMEOUT_MS);
      yw_p2__copy_str(pstP2->pstModel->stShare.acRecvDir,
                      sizeof(pstP2->pstModel->stShare.acRecvDir), pcPath);
      gtk_label_set_text(GTK_LABEL(pstP2->pstLblRecvDir), pcPath);
      gtk_widget_set_tooltip_text(pstP2->pstLblRecvDir, pcPath);
      g_free(pcPath);
    }
    g_object_unref(pstFile);
  }
}

static void yw_p2__on_pick_recv_dir(dm_io GtkButton *pstBtn, dm_io gpointer pvUser)
{
  yw_tray_panel_p2_t *pstP2 = (yw_tray_panel_p2_t *)pvUser;
  GtkFileDialog *pstDlg = gtk_file_dialog_new();
  (void)pstBtn;
  gtk_file_dialog_set_title(pstDlg, "选择收件保存目录");
  gtk_file_dialog_select_folder(pstDlg, pstP2->pstParentWin, pstP2->pstCancel,
                                yw_p2__on_recv_dir_done, pstP2);
  g_object_unref(pstDlg);
}

static void yw_p2__on_send_files_done(dm_io GObject *pstSrc, dm_io GAsyncResult *pstRes,
                                      dm_io gpointer pvUser)
{
  yw_tray_panel_p2_t *pstP2 = (yw_tray_panel_p2_t *)pvUser;
  GListModel *pstList =
      gtk_file_dialog_open_multiple_finish(GTK_FILE_DIALOG(pstSrc), pstRes, NULL);
  if (NULL != pstList)
  {
    guint uN = g_list_model_get_n_items(pstList);
    if (uN > YW_IPC_SHARE_PATH_MAX) { yw_p2__send_paths(pstP2, NULL, (uint32_t)uN); }
    else if (uN > 0u)
    {
      char **ppcPaths = (char **)calloc((size_t)uN, sizeof(char *));
      uint32_t uV = 0u;
      guint uI = 0u;
      if (NULL != ppcPaths)
      {
        for (uI = 0u; uI < uN; uI++)
        {
          GFile *pstF = G_FILE(g_list_model_get_item(pstList, uI));
          if (NULL != pstF)
          {
            char *pcP = g_file_get_path(pstF);
            if (NULL != pcP) { ppcPaths[uV++] = pcP; }
            g_object_unref(pstF);
          }
        }
        yw_p2__send_paths(pstP2, (const char *const *)ppcPaths, uV);
        for (uI = 0u; uI < uV; uI++) { g_free(ppcPaths[uI]); }
        free((void *)ppcPaths);
      }
    }
    g_object_unref(pstList);
  }
}

static void yw_p2__on_send_btn(dm_io GtkButton *pstBtn, dm_io gpointer pvUser)
{
  yw_tray_panel_p2_t *pstP2 = (yw_tray_panel_p2_t *)pvUser;
  GtkFileDialog *pstDlg = gtk_file_dialog_new();
  (void)pstBtn;
  gtk_file_dialog_set_title(pstDlg, "选择要发送的文件");
  gtk_file_dialog_open_multiple(pstDlg, pstP2->pstParentWin, pstP2->pstCancel,
                                yw_p2__on_send_files_done, pstP2);
  g_object_unref(pstDlg);
}

static gboolean yw_p2__on_file_drop(dm_io GtkDropTarget *pstTgt, dm_in const GValue *pstVal,
                                    dm_in double dX, dm_in double dY, dm_io gpointer pvUser)
{
  yw_tray_panel_p2_t *pstP2 = (yw_tray_panel_p2_t *)pvUser;
  GSList *pstFiles = NULL;
  guint uCnt = 0u;
  (void)pstTgt; (void)dX; (void)dY;
  if (!G_VALUE_HOLDS(pstVal, GDK_TYPE_FILE_LIST)) { return FALSE; }
  pstFiles = gdk_file_list_get_files((GdkFileList *)g_value_get_boxed(pstVal));
  uCnt = g_slist_length(pstFiles);
  if (uCnt > YW_IPC_SHARE_PATH_MAX) { yw_p2__send_paths(pstP2, NULL, (uint32_t)uCnt); }
  else if (uCnt > 0u)
  {
    char **ppcPaths = (char **)calloc((size_t)uCnt, sizeof(char *));
    uint32_t uV = 0u;
    uint32_t uI = 0u;
    GSList *pstNode = NULL;
    if (NULL != ppcPaths)
    {
      for (pstNode = pstFiles; NULL != pstNode; pstNode = pstNode->next)
      {
        char *pcP = g_file_get_path(G_FILE(pstNode->data));
        if (NULL != pcP) { ppcPaths[uV++] = pcP; }
      }
      yw_p2__send_paths(pstP2, (const char *const *)ppcPaths, uV);
      for (uI = 0u; uI < uV; uI++) { g_free(ppcPaths[uI]); }
      free((void *)ppcPaths);
    }
  }
  g_slist_free(pstFiles);
  return TRUE;
}

/* ==================== UI 构建辅助（截图卡 + 拓扑与键鼠卡） ==================== */

static GtkWidget *yw_p2__make_label(dm_in const char *pcText, dm_in const char *pcCss)
{
  GtkWidget *pstLbl = gtk_label_new(pcText);
  gtk_label_set_xalign(GTK_LABEL(pstLbl), 0.0f);
  if (NULL != pcCss) { gtk_widget_add_css_class(pstLbl, pcCss); }
  return pstLbl;
}

static GtkWidget *yw_p2__make_card(void)
{
  GtkWidget *pstCard = gtk_box_new(GTK_ORIENTATION_VERTICAL, 7);
  gtk_widget_add_css_class(pstCard, "yw-card");
  return pstCard;
}

static GtkWidget *yw_p2__make_sep(void)
{
  GtkWidget *pstSep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
  gtk_widget_add_css_class(pstSep, "yw-sep");
  return pstSep;
}

static GtkWidget *yw_p2__make_btn(dm_in const char *pcLbl, dm_in const char *pcCss,
                                  dm_in GCallback pfCb, dm_io gpointer pvUser)
{
  GtkWidget *pstBtn = gtk_button_new_with_label(pcLbl);
  if (NULL != pcCss) { gtk_widget_add_css_class(pstBtn, pcCss); }
  if (NULL != pfCb) { (void)g_signal_connect(pstBtn, "clicked", pfCb, pvUser); }
  return pstBtn;
}

static void yw_p2__set_dir_label(dm_io GtkWidget *pstLbl, dm_in const char *pcPath)
{
  gtk_label_set_text(GTK_LABEL(pstLbl), pcPath);
  gtk_widget_set_tooltip_text(pstLbl, pcPath);
}

static GtkWidget *yw_p2__make_switch_row(dm_in const char *pcTitle, dm_out GtkWidget **ppstSwOut)
{
  GtkWidget *pstRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *pstLbl = yw_p2__make_label(pcTitle, "yw-row-title");
  GtkWidget *pstSw = gtk_switch_new();
  gtk_widget_set_hexpand(pstLbl, TRUE);
  gtk_widget_set_valign(pstLbl, GTK_ALIGN_CENTER);
  gtk_widget_set_valign(pstSw, GTK_ALIGN_CENTER);
  gtk_widget_set_halign(pstSw, GTK_ALIGN_END);
  gtk_box_append(GTK_BOX(pstRow), pstLbl);
  gtk_box_append(GTK_BOX(pstRow), pstSw);
  if (NULL != ppstSwOut) { *ppstSwOut = pstSw; }
  return pstRow;
}

static void yw_p2__bind_kvm_sw(dm_io yw_tray_panel_p2_t *pstP2, dm_io GtkWidget *pstSw,
                               dm_in uint8_t u8Opt, dm_in uint8_t u8Flag)
{
  g_object_set_data(G_OBJECT(pstSw), "yw-opt-key", GUINT_TO_POINTER((guint)u8Opt));
  g_object_set_data(G_OBJECT(pstSw), "yw-cfg-flag", GUINT_TO_POINTER((guint)u8Flag));
  (void)g_signal_connect(pstSw, "state-set", G_CALLBACK(yw_p2__on_kvm_opt_sw), pstP2);
}

static GtkWidget *yw_p2__build_capture_card(dm_io yw_tray_panel_p2_t *pstP2)
{
  GtkWidget *pstCard = yw_p2__make_card();
  GtkWidget *pstBtnRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *pstHkRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *pstDirRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
  GtkWidget *pstLblHkTitle = yw_p2__make_label("截图快捷键", "yw-muted");

  gtk_box_append(GTK_BOX(pstCard), yw_p2__make_switch_row("截图功能", &pstP2->pstSwCapEnabled));
  (void)g_signal_connect(pstP2->pstSwCapEnabled, "state-set", G_CALLBACK(yw_p2__on_cap_sw), pstP2);

  pstP2->pstBtnCapShot = yw_p2__make_btn("截图", "yw-btn-primary", G_CALLBACK(yw_p2__on_cap_btn), pstP2);
  pstP2->pstBtnCapLong = yw_p2__make_btn("长截屏", NULL, G_CALLBACK(yw_p2__on_cap_btn), pstP2);
  gtk_widget_set_hexpand(pstP2->pstBtnCapShot, TRUE);
  gtk_widget_set_hexpand(pstP2->pstBtnCapLong, TRUE);
  g_object_set_data(G_OBJECT(pstP2->pstBtnCapShot), "yw-cap-mode", GUINT_TO_POINTER((guint)YW_CAP_MODE_SHOT));
  g_object_set_data(G_OBJECT(pstP2->pstBtnCapLong), "yw-cap-mode", GUINT_TO_POINTER((guint)YW_CAP_MODE_LONG));
  gtk_box_append(GTK_BOX(pstBtnRow), pstP2->pstBtnCapShot);
  gtk_box_append(GTK_BOX(pstBtnRow), pstP2->pstBtnCapLong);
  gtk_box_append(GTK_BOX(pstCard), pstBtnRow);
  gtk_box_append(GTK_BOX(pstCard), yw_p2__make_sep());

  gtk_widget_set_hexpand(pstLblHkTitle, TRUE);
  pstP2->pstLblCapHotkey = yw_p2__make_label("Ctrl+Shift+A", "yw-mono");
  gtk_box_append(GTK_BOX(pstHkRow), pstLblHkTitle);
  gtk_box_append(GTK_BOX(pstHkRow), pstP2->pstLblCapHotkey);
  gtk_box_append(GTK_BOX(pstCard), pstHkRow);

  yw_p2__default_cap_dir(pstP2->acCapSaveDir, sizeof(pstP2->acCapSaveDir));
  pstP2->pstLblCapDir = yw_p2__make_label(pstP2->acCapSaveDir, "yw-muted");
  yw_p2__set_dir_label(pstP2->pstLblCapDir, pstP2->acCapSaveDir);
  gtk_widget_set_hexpand(pstP2->pstLblCapDir, TRUE);
  gtk_label_set_ellipsize(GTK_LABEL(pstP2->pstLblCapDir), PANGO_ELLIPSIZE_START);
  gtk_box_append(GTK_BOX(pstDirRow), pstP2->pstLblCapDir);
  gtk_box_append(GTK_BOX(pstDirRow), yw_p2__make_btn("选目录", NULL, G_CALLBACK(yw_p2__on_pick_cap_dir), pstP2));
  gtk_box_append(GTK_BOX(pstCard), pstDirRow);
  return pstCard;
}

static GtkWidget *yw_p2__build_topo_and_kvm_card(dm_io yw_tray_panel_p2_t *pstP2)
{
  GtkWidget *pstCard = yw_p2__make_card();
  GtkWidget *pstHdrRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *pstLblHdr = yw_p2__make_label("设备摆位与跨屏键鼠（拖拽调整方向）", "yw-section-title");
  GtkGesture *pstDrag = gtk_gesture_drag_new();

  gtk_widget_set_hexpand(pstLblHdr, TRUE);
  gtk_label_set_ellipsize(GTK_LABEL(pstLblHdr), PANGO_ELLIPSIZE_END);
  pstP2->pstBtnTopoExpand = yw_p2__make_btn("展开摆位", NULL, G_CALLBACK(yw_p2__on_topo_expand_btn), pstP2);
  gtk_box_append(GTK_BOX(pstHdrRow), pstLblHdr);
  gtk_box_append(GTK_BOX(pstHdrRow), pstP2->pstBtnTopoExpand);
  gtk_box_append(GTK_BOX(pstCard), pstHdrRow);

  pstP2->pstTopoArea = gtk_drawing_area_new();
  gtk_widget_set_size_request(pstP2->pstTopoArea, -1, YW_P2_TOPO_H_COMPACT);
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(pstP2->pstTopoArea), yw_p2__on_topo_draw, pstP2, NULL);
  (void)g_signal_connect(pstDrag, "drag-begin", G_CALLBACK(yw_p2__on_topo_drag_begin), pstP2);
  (void)g_signal_connect(pstDrag, "drag-update", G_CALLBACK(yw_p2__on_topo_drag_update), pstP2);
  (void)g_signal_connect(pstDrag, "drag-end", G_CALLBACK(yw_p2__on_topo_drag_end), pstP2);
  gtk_widget_add_controller(pstP2->pstTopoArea, GTK_EVENT_CONTROLLER(pstDrag));
  gtk_box_append(GTK_BOX(pstCard), pstP2->pstTopoArea);

  pstP2->pstLblTopoWarn = yw_p2__make_label("有在线设备未相邻，请拖动卡片贴靠", "yw-alert-banner");
  gtk_label_set_wrap(GTK_LABEL(pstP2->pstLblTopoWarn), TRUE);
  gtk_widget_set_visible(pstP2->pstLblTopoWarn, FALSE);
  gtk_box_append(GTK_BOX(pstCard), pstP2->pstLblTopoWarn);

  gtk_box_append(GTK_BOX(pstCard), yw_p2__make_sep());
  gtk_box_append(GTK_BOX(pstCard), yw_p2__make_switch_row("键鼠跨屏控制", &pstP2->pstSwKm));
  gtk_box_append(GTK_BOX(pstCard), yw_p2__make_switch_row("被控端动鼠请回", &pstP2->pstSwTakeBack));
  gtk_box_append(GTK_BOX(pstCard), yw_p2__make_switch_row("边缘防误触 (80ms+3×Esc)", &pstP2->pstSwEdgeGuard));
  yw_p2__bind_kvm_sw(pstP2, pstP2->pstSwKm, (uint8_t)YW_P2_OPT_SHARE_KM, (uint8_t)YW_P2_CFG_FLAG_SHARE_KM);
  yw_p2__bind_kvm_sw(pstP2, pstP2->pstSwTakeBack, (uint8_t)YW_P2_OPT_SHARE_TAKE_BACK, (uint8_t)YW_P2_CFG_FLAG_SHARE_TAKE_BACK);
  yw_p2__bind_kvm_sw(pstP2, pstP2->pstSwEdgeGuard, (uint8_t)YW_P2_OPT_SHARE_EDGE_GUARD, (uint8_t)YW_P2_CFG_FLAG_SHARE_EDGE_GUARD);
  return pstCard;
}

/* ==================== 公开生命周期与事件派发 ==================== */

yw_tray_panel_p2_t *yw_tray_panel_p2_create(dm_io GtkApplication *pstApp,
                                            dm_io GtkWindow *pstParentWin,
                                            dm_io yw_linux_ipc_t *pstIpc,
                                            dm_io yw_linux_panel_model_st *pstModel,
                                            dm_io GCancellable *pstCancel,
                                            dm_in yw_tray_p2_show_tab_cb pfShowTab,
                                            dm_io void *pvUser)
{
  yw_tray_panel_p2_t *pstP2 = (yw_tray_panel_p2_t *)calloc(1u, sizeof(*pstP2));
  if (NULL == pstP2) { return NULL; }
  {
    GtkWidget *pstCodeRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *pstAskBtns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *pstBtnAllow = yw_p2__make_btn("允许加入", "yw-btn-primary", G_CALLBACK(yw_p2__on_ask_btn), pstP2);
    GtkWidget *pstBtnDeny = yw_p2__make_btn("拒绝", "yw-btn-danger", G_CALLBACK(yw_p2__on_ask_btn), pstP2);
    GtkWidget *pstJoinRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    GtkWidget *pstDirRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    GtkWidget *pstBtnSend = yw_p2__make_btn("选择或拖入文件发送（单次 <= 256 项）", NULL, G_CALLBACK(yw_p2__on_send_btn), pstP2);
    GtkDropTarget *pstDrop = gtk_drop_target_new(GDK_TYPE_FILE_LIST, GDK_ACTION_COPY);
    GtkWidget *pstCardTop = yw_p2__make_card();
    GtkWidget *pstCardDevs = yw_p2__make_card();
    GtkWidget *pstCardJoin = yw_p2__make_card();
    GtkWidget *pstCardSend = yw_p2__make_card();
    GtkWidget *pstLblCodeTitle = yw_p2__make_label("本机码", "yw-muted");
    char acDefRecv[512] = {0};

    pstP2->pstApp = pstApp; pstP2->pstParentWin = pstParentWin; pstP2->pstIpc = pstIpc;
    pstP2->pstModel = pstModel; pstP2->pstCancel = pstCancel;
    pstP2->pfShowTab = pfShowTab; pstP2->pvUser = pvUser; pstP2->iDragIdx = -1;
    pstP2->u8P2Flags = (uint8_t)(YW_P2_CFG_FLAG_CAP_ENABLED | YW_P2_CFG_FLAG_SHARE_TAKE_BACK | YW_P2_CFG_FLAG_SHARE_EDGE_GUARD);
    yw_p2__copy_str(pstP2->acCapHotkey, sizeof(pstP2->acCapHotkey), "ctrl+shift+a");
    yw_p2__topo_ensure_self(pstP2);

    pstP2->pstRoot = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_box_append(GTK_BOX(pstP2->pstRoot), yw_p2__build_capture_card(pstP2));

    gtk_box_append(GTK_BOX(pstCardTop), yw_p2__make_switch_row("局域网加密互联与传文件", &pstP2->pstSwShare));
    (void)g_signal_connect(pstP2->pstSwShare, "state-set", G_CALLBACK(yw_p2__on_share_sw), pstP2);
    gtk_box_append(GTK_BOX(pstCardTop), yw_p2__make_sep());
    pstP2->pstLblSelfCode = yw_p2__make_label("----", "yw-mono");
    gtk_widget_set_hexpand(pstP2->pstLblSelfCode, TRUE);
    gtk_widget_set_valign(pstP2->pstLblSelfCode, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(pstLblCodeTitle, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(pstCodeRow), pstLblCodeTitle);
    gtk_box_append(GTK_BOX(pstCodeRow), pstP2->pstLblSelfCode);
    gtk_box_append(GTK_BOX(pstCodeRow), yw_p2__make_btn("换一个", NULL, G_CALLBACK(yw_p2__on_renew_code), pstP2));
    gtk_box_append(GTK_BOX(pstCardTop), pstCodeRow);
    gtk_box_append(GTK_BOX(pstP2->pstRoot), pstCardTop);

    gtk_box_append(GTK_BOX(pstP2->pstRoot), yw_p2__build_topo_and_kvm_card(pstP2));

    pstP2->pstBoxAsk = yw_p2__make_card();
    pstP2->pstLblAsk = yw_p2__make_label("", NULL);
    gtk_label_set_wrap(GTK_LABEL(pstP2->pstLblAsk), TRUE);
    gtk_widget_set_hexpand(pstBtnAllow, TRUE);
    gtk_widget_set_hexpand(pstBtnDeny, TRUE);
    g_object_set_data(G_OBJECT(pstBtnAllow), "yw-allow", GUINT_TO_POINTER(1u));
    g_object_set_data(G_OBJECT(pstBtnDeny), "yw-allow", GUINT_TO_POINTER(0u));
    gtk_box_append(GTK_BOX(pstAskBtns), pstBtnAllow);
    gtk_box_append(GTK_BOX(pstAskBtns), pstBtnDeny);
    gtk_box_append(GTK_BOX(pstP2->pstBoxAsk), pstP2->pstLblAsk);
    gtk_box_append(GTK_BOX(pstP2->pstBoxAsk), pstAskBtns);
    gtk_widget_set_visible(pstP2->pstBoxAsk, FALSE);
    gtk_box_append(GTK_BOX(pstP2->pstRoot), pstP2->pstBoxAsk);

    pstP2->pstBoxPeers = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    pstP2->pstBoxFound = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_box_append(GTK_BOX(pstCardDevs), yw_p2__make_label("已配对设备", "yw-section-title"));
    gtk_box_append(GTK_BOX(pstCardDevs), pstP2->pstBoxPeers);
    gtk_box_append(GTK_BOX(pstCardDevs), yw_p2__make_sep());
    gtk_box_append(GTK_BOX(pstCardDevs), yw_p2__make_label("发现的局域网设备", "yw-section-title"));
    gtk_box_append(GTK_BOX(pstCardDevs), pstP2->pstBoxFound);
    gtk_box_append(GTK_BOX(pstP2->pstRoot), pstCardDevs);

    pstP2->pstEntryJoinAddr = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(pstP2->pstEntryJoinAddr), "IP:47800");
    pstP2->pstEntryJoinCode = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(pstP2->pstEntryJoinCode), "8 位校验码");
    gtk_widget_set_hexpand(pstP2->pstEntryJoinCode, TRUE);
    gtk_box_append(GTK_BOX(pstCardJoin), yw_p2__make_label("手动配对", "yw-section-title"));
    gtk_box_append(GTK_BOX(pstCardJoin), pstP2->pstEntryJoinAddr);
    gtk_box_append(GTK_BOX(pstJoinRow), pstP2->pstEntryJoinCode);
    gtk_box_append(GTK_BOX(pstJoinRow), yw_p2__make_btn("加入", "yw-btn-primary", G_CALLBACK(yw_p2__on_join_clicked), pstP2));
    gtk_box_append(GTK_BOX(pstCardJoin), pstJoinRow);
    gtk_box_append(GTK_BOX(pstP2->pstRoot), pstCardJoin);

    yw_p2__default_recv_dir(acDefRecv, sizeof(acDefRecv));
    pstP2->pstLblRecvDir = yw_p2__make_label(acDefRecv, "yw-muted");
    yw_p2__set_dir_label(pstP2->pstLblRecvDir, acDefRecv);
    gtk_widget_set_hexpand(pstP2->pstLblRecvDir, TRUE);
    gtk_widget_set_valign(pstP2->pstLblRecvDir, GTK_ALIGN_CENTER);
    gtk_label_set_ellipsize(GTK_LABEL(pstP2->pstLblRecvDir), PANGO_ELLIPSIZE_START);
    gtk_box_append(GTK_BOX(pstCardSend), yw_p2__make_label("收件与发送", "yw-section-title"));
    gtk_box_append(GTK_BOX(pstDirRow), pstP2->pstLblRecvDir);
    gtk_box_append(GTK_BOX(pstDirRow), yw_p2__make_btn("选目录", NULL, G_CALLBACK(yw_p2__on_pick_recv_dir), pstP2));
    gtk_box_append(GTK_BOX(pstCardSend), pstDirRow);
    (void)g_signal_connect(pstDrop, "drop", G_CALLBACK(yw_p2__on_file_drop), pstP2);
    gtk_widget_add_controller(pstBtnSend, GTK_EVENT_CONTROLLER(pstDrop));
    gtk_box_append(GTK_BOX(pstCardSend), pstBtnSend);

    pstP2->pstBoxXfers = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_visible(pstP2->pstBoxXfers, FALSE);
    pstP2->pstLblShareHint = yw_p2__make_label("", "yw-muted");
    gtk_label_set_wrap(GTK_LABEL(pstP2->pstLblShareHint), TRUE);
    gtk_widget_set_visible(pstP2->pstLblShareHint, FALSE);
    gtk_box_append(GTK_BOX(pstCardSend), pstP2->pstBoxXfers);
    gtk_box_append(GTK_BOX(pstCardSend), pstP2->pstLblShareHint);
    gtk_box_append(GTK_BOX(pstP2->pstRoot), pstCardSend);
  }
  yw_p2__rebuild_lists(pstP2);
  yw_tray_panel_p2_refresh(pstP2);
  return pstP2;
}

void yw_tray_panel_p2_set_ext_cbs(dm_io yw_tray_panel_p2_t *pstP2,
                                  dm_in const yw_tray_p2_ext_cbs_st *pstCbs)
{
  if (NULL == pstP2) { return; }
  if (NULL != pstCbs) { pstP2->stExtCbs = *pstCbs; yw_p2__sync_topo_neighbors(pstP2); }
  else { memset(&pstP2->stExtCbs, 0, sizeof(pstP2->stExtCbs)); }
}

void yw_tray_panel_p2_destroy(dm_io yw_tray_panel_p2_t *pstP2) { free(pstP2); }

GtkWidget *yw_tray_panel_p2_widget(dm_io yw_tray_panel_p2_t *pstP2)
{
  return (NULL != pstP2) ? pstP2->pstRoot : NULL;
}

void yw_tray_panel_p2_refresh(dm_io yw_tray_panel_p2_t *pstP2)
{
  char acHkDisp[64];
  uint8_t bCapOn = 0u;

  if ((NULL == pstP2) || (NULL == pstP2->pstModel)) { return; }
  pstP2->bRefreshing = 1u;
  bCapOn = (0u != (pstP2->u8P2Flags & YW_P2_CFG_FLAG_CAP_ENABLED)) ? 1u : 0u;
  gtk_switch_set_active(GTK_SWITCH(pstP2->pstSwCapEnabled), 0u != bCapOn);
  gtk_widget_set_sensitive(pstP2->pstBtnCapShot, 0u != bCapOn);
  gtk_widget_set_sensitive(pstP2->pstBtnCapLong, 0u != bCapOn);
  yw_p2__format_hotkey_label(pstP2->acCapHotkey, acHkDisp, sizeof(acHkDisp));
  gtk_label_set_text(GTK_LABEL(pstP2->pstLblCapHotkey), acHkDisp);
  if ('\0' != pstP2->acCapSaveDir[0]) { yw_p2__set_dir_label(pstP2->pstLblCapDir, pstP2->acCapSaveDir); }
  gtk_switch_set_active(GTK_SWITCH(pstP2->pstSwShare), 0u != pstP2->pstModel->stShare.bEnabled);
  gtk_switch_set_active(GTK_SWITCH(pstP2->pstSwKm), 0u != (pstP2->u8P2Flags & YW_P2_CFG_FLAG_SHARE_KM));
  gtk_switch_set_active(GTK_SWITCH(pstP2->pstSwTakeBack), 0u != (pstP2->u8P2Flags & YW_P2_CFG_FLAG_SHARE_TAKE_BACK));
  gtk_switch_set_active(GTK_SWITCH(pstP2->pstSwEdgeGuard), 0u != (pstP2->u8P2Flags & YW_P2_CFG_FLAG_SHARE_EDGE_GUARD));
  if ('\0' != pstP2->pstModel->stShare.acSelfCode[0])
  { gtk_label_set_text(GTK_LABEL(pstP2->pstLblSelfCode), pstP2->pstModel->stShare.acSelfCode); }
  if ('\0' != pstP2->pstModel->stShare.acRecvDir[0])
  { yw_p2__set_dir_label(pstP2->pstLblRecvDir, pstP2->pstModel->stShare.acRecvDir); }
  else
  {
    char acDefRecv[512] = {0};
    yw_p2__default_recv_dir(acDefRecv, sizeof(acDefRecv));
    yw_p2__set_dir_label(pstP2->pstLblRecvDir, acDefRecv);
  }
  yw_p2__rebuild_xfers(pstP2);
  gtk_widget_queue_draw(pstP2->pstTopoArea);
  pstP2->bRefreshing = 0u;
}

void yw_tray_panel_p2_on_share_event(dm_io yw_tray_panel_p2_t *pstP2,
                                     dm_in const yw_shell_share_ev_st *pstEv)
{
  if ((NULL == pstP2) || (NULL == pstEv)) { return; }
  if (YW_SHARE_EV_FOUND == pstEv->u8Kind)
  {
    size_t uI = 0u;
    int bDup = 0;
    for (uI = 0u; uI < pstP2->uFoundCnt; uI++)
    {
      if (0 == strcmp(pstP2->astFound[uI].acId, pstEv->acPeerId)) { bDup = 1; break; }
    }
    if ((0 == bDup) && (pstP2->uFoundCnt < YW_P2_FOUND_MAX))
    {
      yw_p2_found_st *pstF = &pstP2->astFound[pstP2->uFoundCnt++];
      yw_p2__copy_str(pstF->acId, sizeof(pstF->acId), pstEv->acPeerId);
      yw_p2__copy_str(pstF->acName, sizeof(pstF->acName), pstEv->acPeerName);
      yw_p2__copy_str(pstF->acIp, sizeof(pstF->acIp), pstEv->acIp);
      pstF->u16Port = pstEv->u16Port;
      yw_p2__rebuild_lists(pstP2);
    }
  }
  else if (YW_SHARE_EV_ASK == pstEv->u8Kind)
  {
    char acAsk[160];
    yw_p2__copy_str(pstP2->acAskPeerId, sizeof(pstP2->acAskPeerId), pstEv->acPeerId);
    (void)snprintf(acAsk, sizeof(acAsk), "「%s」请求加入局域网互联组", pstEv->acPeerName);
    gtk_label_set_text(GTK_LABEL(pstP2->pstLblAsk), acAsk);
    gtk_widget_set_visible(pstP2->pstBoxAsk, TRUE);
    if (NULL != pstP2->pfShowTab) { pstP2->pfShowTab(pstP2->pvUser); }
  }
  else if (YW_SHARE_EV_JOIN_FAIL == pstEv->u8Kind)
  {
    const char *pcMsg = "配对失败";
    if (YW_SHARE_JOIN_WHY_BAD_CODE == pstEv->u8Why) { pcMsg = "校验码不正确"; }
    else if (YW_SHARE_JOIN_WHY_DENIED == pstEv->u8Why) { pcMsg = "对方拒绝了加入请求"; }
    else if (YW_SHARE_JOIN_WHY_TIMEOUT == pstEv->u8Why)
    { pcMsg = "配对超时，请检查局域网连通性与防火墙 47800 端口"; }
    yw_p2__set_hint(pstP2, pcMsg);
  }
  else if ((YW_SHARE_EV_GROUP == pstEv->u8Kind) || (YW_SHARE_EV_CONN == pstEv->u8Kind) ||
           (YW_SHARE_EV_DISC == pstEv->u8Kind) || (YW_SHARE_EV_LAYOUT == pstEv->u8Kind))
  { yw_tray_panel_p2_sync(pstP2); }
}

void yw_tray_panel_p2_on_share_xfer(dm_io yw_tray_panel_p2_t *pstP2,
                                    dm_in const yw_shell_share_xfer_ev_st *pstEv)
{
  if ((NULL == pstP2) || (NULL == pstP2->pstModel) || (NULL == pstEv)) { return; }
  yw_linux_share_model_upsert_xfer(&pstP2->pstModel->stShare, pstEv);
  yw_p2__rebuild_xfers(pstP2);
  if ((0u == pstEv->u8IsSend) && (YW_SHARE_XFER_DONE == pstEv->u8State) && (NULL != pstP2->pstApp))
  {
    GNotification *pstNotif = g_notification_new("一苇已收到文件");
    g_notification_set_body(pstNotif, pstEv->acTitle);
    g_application_send_notification(G_APPLICATION(pstP2->pstApp), "yiwei-share-done", pstNotif);
    g_object_unref(pstNotif);
  }
}

void yw_tray_panel_p2_sync(dm_io yw_tray_panel_p2_t *pstP2)
{
  yw_shell_p2_state_st stP2;
  char *pcSnap = NULL;
  int32 i32St = 0;

  if ((NULL == pstP2) || (NULL == pstP2->pstModel)) { return; }
  pcSnap = (char *)calloc(1u, YW_P2_SNAP_JSON_CAP);
  if (NULL == pcSnap) { return; }
  memset(&stP2, 0, sizeof(stP2));
  if (DM_PLUG_OK == yw_shell_p2_get_state(yw_linux_ipc_raw(pstP2->pstIpc),
                                          (uint8)YW_CLIENT_ROLE_TRAY_PANEL, &stP2, pcSnap,
                                          YW_P2_SNAP_JSON_CAP, &i32St, YW_SHELL_P2_TIMEOUT_MS))
  {
    pstP2->u8P2Flags = stP2.u8Flags;
    if ('\0' != stP2.acCapHotkey[0]) { yw_p2__copy_str(pstP2->acCapHotkey, sizeof(pstP2->acCapHotkey), stP2.acCapHotkey); }
    if ('\0' != stP2.acCapSaveDir[0]) { yw_p2__copy_str(pstP2->acCapSaveDir, sizeof(pstP2->acCapSaveDir), stP2.acCapSaveDir); }
    yw_linux_share_model_apply_state(&pstP2->pstModel->stShare, &stP2);
    pstP2->uPeerCnt =
        yw_tray_panel_parse_share_snapshot(pcSnap, pstP2->astPeers, YW_TRAY_SHARE_PEER_MAX);
    yw_p2__topo_parse_snapshot(pstP2, pcSnap);
    yw_p2__rebuild_lists(pstP2);
    yw_tray_panel_p2_refresh(pstP2);
    yw_p2__notify_kvm_opts(pstP2);
    yw_p2__sync_topo_neighbors(pstP2);
  }
  free(pcSnap);
}
