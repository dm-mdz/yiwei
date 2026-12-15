/**
 * @file    yw_tools_panel.c
 * @brief   一苇工具 312px Win11 原生圆角浮窗、拓扑交互、拖放发文件/文件夹与深浅色弹窗实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef COBJMACROS
#define COBJMACROS
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <ole2.h>
#include <shellapi.h>
#include <shobjidl.h>

#include "yw_tools_panel.h"
#include "yw_tools_clip.h"
#include "yw_tray_aux.h"
#include "yw_win_common.h"
#include "yw_win_menu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifndef EM_SETCUEBANNER
#define EM_SETCUEBANNER 0x1501u
#endif
#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0u
#endif

#define YW__TP_WND_CLS L"YiweiToolsPanelCls"
#define YW__TP_ASK_CLS L"YiweiToolsAskCls"
#define YW__TP_JOIN_CLS L"YiweiToolsJoinCls"
#define YW__TP_WIDTH_DIP 312

#define YW__CTX_RECV_DIR 3001u
#define YW__CTX_SEND_FILES 3002u
#define YW__CTX_SEND_FOLDER 3003u
#define YW__CTX_FORGET_PEER 3004u

typedef struct yw_tp_drop_target yw_tp_drop_target_st;

struct yw_tools_panel
{
  HINSTANCE hInst;
  HWND hwndOwner, hwnd, hwndAsk, hwndJoin, hwndJoinIp, hwndJoinCode;
  yw_tools_panel_ops_st stOps;
  yw_tp_drop_target_st *pstDrop;

  HFONT hModalFont, hModalBold;
  HBRUSH hModalBgBr, hModalEditBr;
  WNDPROC pfOldEditProc;

  int bVisible, bDark, iDpi, bRecordingHk, bNoticeErr, bHasAnchor;
  POINT ptAnchor;
  wchar_t awNotice[160];

  yw_shell_p2_state_st stState;
  yw_tools_topo_st stTopo;
  yw_tools_found_st astFound[YW_TOOLS_FOUND_MAX];
  uint32 u32FoundCnt;
  yw_tools_xfer_st astXfers[YW_TOOLS_XFER_MAX];
  uint32 u32XferCnt;

  char acAskPeerId[40];
  wchar_t awAskTitle[128], awAskCode[64];
  RECT rcAskAllow, rcAskDeny;
  char acJoinTargetIp[64];
  uint16 u16JoinTargetPort;
  int bJoinHideIp;

  RECT rcTabBar, rcTab0, rcTab1, rcPinBanner;
  RECT rcCapToggle, rcCapShot, rcCapLong, rcCapHotkey, rcCapDir;
  RECT rcShareToggle, rcTopoCanvas, rcExpandBtn;
  RECT rcRenewCode, rcManualAdd, rcSubKm, rcSubTakeBack, rcSubEdge;
  RECT rcAutostart, rcQuit;
  RECT arcFoundJoin[YW_TOOLS_FOUND_MAX];
  RECT arcXferCancel[YW_TOOLS_XFER_MAX];
  int iContentH;
  int iViewH;
  int iBodyTop;
  int iScrollY;
  int iWheelAccum;
};

static int yw__tp_sc(const yw_tools_panel_t *pP, int iDip)
{
  int iDpi = ((NULL != pP) && (pP->iDpi > 0)) ? pP->iDpi : 96;
  return (iDip * iDpi + 48) / 96;
}

static HFONT yw__tp_make_font(const yw_tools_panel_t *pP, int iDip, int iWeight)
{
  return CreateFontW(-yw__tp_sc(pP, iDip), 0, 0, 0, iWeight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                     OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                     DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
}

static void yw__tp_trim_ascii(char *pcStr)
{
  size_t uLen = 0u;
  char *pS = pcStr;
  if (NULL == pcStr) return;
  while ((' ' == *pS) || ('\t' == *pS) || ('\r' == *pS) || ('\n' == *pS)) pS++;
  uLen = strlen(pS);
  while ((uLen > 0u) && ((' ' == pS[uLen - 1u]) || ('\t' == pS[uLen - 1u]) ||
                         ('\r' == pS[uLen - 1u]) || ('\n' == pS[uLen - 1u])))
    uLen--;
  if (pS != pcStr) memmove(pcStr, pS, uLen);
  pcStr[uLen] = '\0';
}

static int yw__tp_is_pinned(const yw_tools_panel_t *pP)
{
  if ((NULL == pP) || (0u == (pP->stState.u8Flags & YW_P2_CFG_FLAG_SHARE_ENABLED))) return 0;
  return ('\0' != pP->stTopo.acPinnedPeerId[0]) ? 1 : 0;
}

static void yw__tp_modal_free_gdi(dm_io yw_tools_panel_t *pP)
{
  if (pP->hModalFont) { (void)DeleteObject(pP->hModalFont); pP->hModalFont = NULL; }
  if (pP->hModalBold) { (void)DeleteObject(pP->hModalBold); pP->hModalBold = NULL; }
  if (pP->hModalBgBr) { (void)DeleteObject(pP->hModalBgBr); pP->hModalBgBr = NULL; }
  if (pP->hModalEditBr) { (void)DeleteObject(pP->hModalEditBr); pP->hModalEditBr = NULL; }
}

static void yw__tp_modal_sync_gdi(dm_io yw_tools_panel_t *pP)
{
  COLORREF crBg = (0 != pP->bDark) ? RGB(0x25, 0x27, 0x2B) : RGB(0xFF, 0xFF, 0xFF);
  COLORREF crEd = (0 != pP->bDark) ? RGB(0x32, 0x35, 0x3B) : RGB(0xF7, 0xF7, 0xF5);
  yw__tp_modal_free_gdi(pP);
  pP->hModalFont = yw__tp_make_font(pP, 13, FW_NORMAL);
  pP->hModalBold = yw__tp_make_font(pP, 13, FW_SEMIBOLD);
  pP->hModalBgBr = CreateSolidBrush(crBg);
  pP->hModalEditBr = CreateSolidBrush(crEd);
}

/* ==================== 文件/文件夹选择与发送 ==================== */

static int yw__tp_pick_folder(HWND hwndOwner, char *pcOutUtf8, size_t uCap)
{
  IFileOpenDialog *pDlg = NULL;
  int iOk = 0;
  if (SUCCEEDED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER,
                                 &IID_IFileOpenDialog, (void **)&pDlg)) && (NULL != pDlg))
  {
    DWORD dwOpts = 0u;
    if (SUCCEEDED(IFileOpenDialog_GetOptions(pDlg, &dwOpts)))
      (void)IFileOpenDialog_SetOptions(pDlg, dwOpts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    if (SUCCEEDED(IFileOpenDialog_Show(pDlg, hwndOwner)))
    {
      IShellItem *pItem = NULL;
      if (SUCCEEDED(IFileOpenDialog_GetResult(pDlg, &pItem)) && (NULL != pItem))
      {
        PWSTR pwPath = NULL;
        if (SUCCEEDED(IShellItem_GetDisplayName(pItem, SIGDN_FILESYSPATH, &pwPath)) && pwPath)
        {
          if (yw_win_wide_to_utf8(pwPath, pcOutUtf8, uCap) > 0)
            iOk = 1;
          CoTaskMemFree(pwPath);
        }
        IShellItem_Release(pItem);
      }
    }
    IFileOpenDialog_Release(pDlg);
  }
  return iOk;
}

static void yw__tp_send_hdrop(dm_io yw_tools_panel_t *pP, dm_in HDROP hDrop, dm_in const char *pcPeerId)
{
  UINT uCnt = DragQueryFileW(hDrop, 0xFFFFFFFFu, NULL, 0u);
  wchar_t awMsg[128];
  char **ppcPaths = NULL;
  uint32 i = 0u, uValid = 0u;

  if ((NULL == pcPeerId) || ('\0' == pcPeerId[0])) return;
  if (0 == yw_win_tools_validate_send_count((uint32)uCnt, awMsg, 128u))
  {
    if (L'\0' != awMsg[0]) yw_tools_panel_set_notice(pP, awMsg, 1);
    return;
  }
  ppcPaths = (char **)calloc(uCnt, sizeof(char *));
  if (NULL == ppcPaths) return;
  for (i = 0u; i < (uint32)uCnt; i++)
  {
    wchar_t awPath[MAX_PATH * 2];
    if (DragQueryFileW(hDrop, i, awPath, MAX_PATH * 2) > 0u)
    {
      char *pcU = yw_win_wide_to_utf8_alloc(awPath);
      if (NULL != pcU) ppcPaths[uValid++] = pcU;
    }
  }
  if ((uValid > 0u) && (NULL != pP->stOps.pfOnSendFiles))
    pP->stOps.pfOnSendFiles(pP->stOps.pvUser, pcPeerId, (const char *const *)ppcPaths, uValid);
  for (i = 0u; i < uValid; i++) free(ppcPaths[i]);
  free(ppcPaths);
}

static void yw__tp_choose_and_send_files(dm_io yw_tools_panel_t *pP, dm_in const char *pcPeerId)
{
  wchar_t *pwBuf = (wchar_t *)calloc(32768u, sizeof(wchar_t));
  OPENFILENAMEW stOfn;
  char *apcPaths[YW_WIN_TOOLS_SEND_PATH_MAX];
  uint32 uCnt = 0u, i = 0u;

  if (NULL == pwBuf) return;
  memset(&stOfn, 0, sizeof(stOfn));
  stOfn.lStructSize = sizeof(stOfn);
  stOfn.hwndOwner = pP->hwnd;
  stOfn.lpstrFile = pwBuf;
  stOfn.nMaxFile = 32768u;
  stOfn.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
  if (GetOpenFileNameW(&stOfn))
  {
    const wchar_t *pwDir = pwBuf;
    const wchar_t *pwNext = pwDir + wcslen(pwDir) + 1u;
    uint32 uTotal = (L'\0' == *pwNext) ? 1u : 0u;
    wchar_t awMsg[128];
    if (0u == uTotal)
    {
      const wchar_t *pwS = pwNext;
      while (L'\0' != *pwS) { uTotal++; pwS += wcslen(pwS) + 1u; }
    }
    if (0 == yw_win_tools_validate_send_count(uTotal, awMsg, 128u))
    {
      if (L'\0' != awMsg[0]) yw_tools_panel_set_notice(pP, awMsg, 1);
      free(pwBuf);
      return;
    }
    if (L'\0' == *pwNext)
    {
      char *pcU = yw_win_wide_to_utf8_alloc(pwDir);
      if (NULL != pcU) apcPaths[uCnt++] = pcU;
    }
    else
    {
      const wchar_t *pwS = pwNext;
      while ((L'\0' != *pwS) && (uCnt < YW_WIN_TOOLS_SEND_PATH_MAX))
      {
        wchar_t awFull[MAX_PATH * 2];
        char *pcU = NULL;
        (void)_snwprintf(awFull, MAX_PATH * 2, L"%ls\\%ls", pwDir, pwS);
        awFull[(MAX_PATH * 2) - 1] = L'\0';
        pcU = yw_win_wide_to_utf8_alloc(awFull);
        if (NULL != pcU) apcPaths[uCnt++] = pcU;
        pwS += wcslen(pwS) + 1u;
      }
    }
    if ((uCnt > 0u) && (NULL != pP->stOps.pfOnSendFiles))
      pP->stOps.pfOnSendFiles(pP->stOps.pvUser, pcPeerId, (const char *const *)apcPaths, uCnt);
    for (i = 0u; i < uCnt; i++) free(apcPaths[i]);
  }
  free(pwBuf);
}

static void yw__tp_choose_and_send_folders(dm_io yw_tools_panel_t *pP, dm_in const char *pcPeerId)
{
  IFileOpenDialog *pDlg = NULL;
  if ((NULL == pcPeerId) || ('\0' == pcPeerId[0])) return;
  if (SUCCEEDED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER,
                                 &IID_IFileOpenDialog, (void **)&pDlg)) && (NULL != pDlg))
  {
    DWORD dwOpts = 0u;
    if (SUCCEEDED(IFileOpenDialog_GetOptions(pDlg, &dwOpts)))
      (void)IFileOpenDialog_SetOptions(
          pDlg, dwOpts | FOS_PICKFOLDERS | FOS_ALLOWMULTISELECT | FOS_FORCEFILESYSTEM);
    (void)IFileOpenDialog_SetTitle(pDlg, L"\x9009\x62E9\x8981\x53D1\x9001\x7684\x6587\x4EF6\x5939");
    if (SUCCEEDED(IFileOpenDialog_Show(pDlg, pP->hwnd)))
    {
      IShellItemArray *pArr = NULL;
      if (SUCCEEDED(IFileOpenDialog_GetResults(pDlg, &pArr)) && (NULL != pArr))
      {
        DWORD dwCnt = 0u;
        wchar_t awMsg[128];
        if (SUCCEEDED(IShellItemArray_GetCount(pArr, &dwCnt)))
        {
          if (0 == yw_win_tools_validate_send_count((uint32)dwCnt, awMsg, 128u))
          {
            if (L'\0' != awMsg[0]) yw_tools_panel_set_notice(pP, awMsg, 1);
          }
          else
          {
            char *apcPaths[YW_WIN_TOOLS_SEND_PATH_MAX];
            uint32 uValid = 0u;
            DWORD i = 0u;
            for (i = 0u; (i < dwCnt) && (uValid < YW_WIN_TOOLS_SEND_PATH_MAX); i++)
            {
              IShellItem *pItem = NULL;
              if (SUCCEEDED(IShellItemArray_GetItemAt(pArr, i, &pItem)) && (NULL != pItem))
              {
                PWSTR pwPath = NULL;
                if (SUCCEEDED(IShellItem_GetDisplayName(pItem, SIGDN_FILESYSPATH, &pwPath)) && pwPath)
                {
                  char *pcU = yw_win_wide_to_utf8_alloc(pwPath);
                  if (NULL != pcU) apcPaths[uValid++] = pcU;
                  CoTaskMemFree(pwPath);
                }
                IShellItem_Release(pItem);
              }
            }
            if ((uValid > 0u) && (NULL != pP->stOps.pfOnSendFiles))
              pP->stOps.pfOnSendFiles(pP->stOps.pvUser, pcPeerId, (const char *const *)apcPaths, uValid);
            for (i = 0u; i < uValid; i++) free(apcPaths[i]);
          }
        }
        IShellItemArray_Release(pArr);
      }
    }
    IFileOpenDialog_Release(pDlg);
  }
}

/* ==================== OLE IDropTarget ==================== */

struct yw_tp_drop_target
{
  IDropTarget stVtblHost;
  LONG lRef;
  yw_tools_panel_t *pP;
};

static HRESULT STDMETHODCALLTYPE yw__dt_qi(IDropTarget *pThis, REFIID riid, void **ppv)
{
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDropTarget))
  { *ppv = pThis; IDropTarget_AddRef(pThis); return S_OK; }
  *ppv = NULL;
  return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE yw__dt_addref(IDropTarget *pThis)
{ return (ULONG)InterlockedIncrement(&((yw_tp_drop_target_st *)pThis)->lRef); }
static ULONG STDMETHODCALLTYPE yw__dt_release(IDropTarget *pThis)
{
  yw_tp_drop_target_st *pD = (yw_tp_drop_target_st *)pThis;
  LONG lR = InterlockedDecrement(&pD->lRef);
  if (0 == lR) free(pD);
  return (ULONG)lR;
}

static const char *yw__tp_resolve_drop_peer(dm_io yw_tools_panel_t *pP, dm_in POINTL ptScr)
{
  POINT pt = {ptScr.x, ptScr.y};
  if (0u == (pP->stState.u8Flags & YW_P2_CFG_FLAG_SHARE_ENABLED)) return NULL;
  (void)ScreenToClient(pP->hwnd, &pt);
  if ((pt.y >= pP->iBodyTop) && PtInRect(&pP->rcTopoCanvas, pt))
  {
    int iHit = yw_tools_topo_hit_test(&pP->rcTopoCanvas, &pP->stTopo, pt, pP->iDpi);
    if ((iHit >= 0) && (0 == pP->stTopo.astPeers[iHit].bIsSelf) && (0 != pP->stTopo.astPeers[iHit].bOnline))
      return pP->stTopo.astPeers[iHit].acId;
  }
  return ('\0' != pP->stTopo.acPinnedPeerId[0]) ? pP->stTopo.acPinnedPeerId : NULL;
}

static HRESULT STDMETHODCALLTYPE yw__dt_enter(IDropTarget *pThis, IDataObject *pData, DWORD dwKey,
                                              POINTL pt, DWORD *pdwEff)
{
  yw_tp_drop_target_st *pD = (yw_tp_drop_target_st *)pThis;
  FORMATETC stFmt = {CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
  const char *pcPeer = ((NULL != pData) && (S_OK == IDataObject_QueryGetData(pData, &stFmt)))
                           ? yw__tp_resolve_drop_peer(pD->pP, pt) : NULL;
  (void)dwKey;
  if (NULL != pcPeer)
  {
    (void)snprintf(pD->pP->stTopo.acDropHoverPeerId, sizeof(pD->pP->stTopo.acDropHoverPeerId), "%s", pcPeer);
    (void)InvalidateRect(pD->pP->hwnd, NULL, FALSE);
    *pdwEff = DROPEFFECT_COPY;
    return S_OK;
  }
  *pdwEff = DROPEFFECT_NONE;
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE yw__dt_over(IDropTarget *pThis, DWORD dwKey, POINTL pt, DWORD *pdwEff)
{
  yw_tp_drop_target_st *pD = (yw_tp_drop_target_st *)pThis;
  const char *pcPeer = yw__tp_resolve_drop_peer(pD->pP, pt);
  (void)dwKey;
  if (NULL != pcPeer)
  {
    (void)snprintf(pD->pP->stTopo.acDropHoverPeerId, sizeof(pD->pP->stTopo.acDropHoverPeerId), "%s", pcPeer);
    (void)InvalidateRect(pD->pP->hwnd, NULL, FALSE);
    *pdwEff = DROPEFFECT_COPY;
  }
  else { pD->pP->stTopo.acDropHoverPeerId[0] = '\0'; *pdwEff = DROPEFFECT_NONE; }
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE yw__dt_leave(IDropTarget *pThis)
{
  yw_tp_drop_target_st *pD = (yw_tp_drop_target_st *)pThis;
  pD->pP->stTopo.acDropHoverPeerId[0] = '\0';
  (void)InvalidateRect(pD->pP->hwnd, NULL, FALSE);
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE yw__dt_drop(IDropTarget *pThis, IDataObject *pData, DWORD dwKey,
                                             POINTL pt, DWORD *pdwEff)
{
  yw_tp_drop_target_st *pD = (yw_tp_drop_target_st *)pThis;
  FORMATETC stFmt = {CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
  STGMEDIUM stMed;
  const char *pcPeer = yw__tp_resolve_drop_peer(pD->pP, pt);
  (void)dwKey;
  pD->pP->stTopo.acDropHoverPeerId[0] = '\0';
  *pdwEff = DROPEFFECT_NONE;
  if ((NULL != pcPeer) && (NULL != pData) && SUCCEEDED(IDataObject_GetData(pData, &stFmt, &stMed)))
  {
    if (TYMED_HGLOBAL == stMed.tymed) { yw__tp_send_hdrop(pD->pP, (HDROP)stMed.hGlobal, pcPeer); *pdwEff = DROPEFFECT_COPY; }
    ReleaseStgMedium(&stMed);
  }
  (void)InvalidateRect(pD->pP->hwnd, NULL, FALSE);
  return S_OK;
}

static IDropTargetVtbl g_stDropVtbl = {yw__dt_qi, yw__dt_addref, yw__dt_release,
                                       yw__dt_enter, yw__dt_over, yw__dt_leave, yw__dt_drop};

/* ==================== 布局计算与分段绘制 ==================== */

static void yw__tp_layout(dm_io yw_tools_panel_t *pP)
{
  int iW = yw__tp_sc(pP, YW__TP_WIDTH_DIP);
  int iPad = yw__tp_sc(pP, 12), iY = yw__tp_sc(pP, 10);
  int iTabH = yw__tp_sc(pP, 30), iInPad = yw__tp_sc(pP, 3), iMid = iW / 2;
  int iRow = yw__tp_sc(pP, 30), iSwW = yw__tp_sc(pP, 38), iSwH = yw__tp_sc(pP, 20);
  int bCapOn = (0u != (pP->stState.u8Flags & YW_P2_CFG_FLAG_CAP_ENABLED)) ? 1 : 0;
  int bShareOn = (0u != (pP->stState.u8Flags & YW_P2_CFG_FLAG_SHARE_ENABLED)) ? 1 : 0;
  int bPinned = yw__tp_is_pinned(pP);
  uint32 i = 0u;

  SetRect(&pP->rcTabBar, iPad, iY, iW - iPad, iY + iTabH);
  SetRect(&pP->rcTab0, pP->rcTabBar.left + iInPad, pP->rcTabBar.top + iInPad, iMid - 1, pP->rcTabBar.bottom - iInPad);
  SetRect(&pP->rcTab1, iMid + 1, pP->rcTabBar.top + iInPad, pP->rcTabBar.right - iInPad, pP->rcTabBar.bottom - iInPad);
  iY += iTabH + yw__tp_sc(pP, 8);
  pP->iBodyTop = iY;
  iY -= pP->iScrollY;

  memset(&pP->rcPinBanner, 0, sizeof(RECT));
  if (0 != bPinned) { SetRect(&pP->rcPinBanner, iPad, iY, iW - iPad, iY + yw__tp_sc(pP, 22)); iY += yw__tp_sc(pP, 28); }

  /* 截图区块：关闭时折叠操作按钮、热键行与目录行 */
  SetRect(&pP->rcCapToggle, iW - iPad - iSwW, iY + 4, iW - iPad, iY + 4 + iSwH); iY += iRow;
  memset(&pP->rcCapShot, 0, sizeof(RECT)); memset(&pP->rcCapLong, 0, sizeof(RECT));
  memset(&pP->rcCapHotkey, 0, sizeof(RECT)); memset(&pP->rcCapDir, 0, sizeof(RECT));
  if (0 != bCapOn)
  {
    SetRect(&pP->rcCapShot, iPad, iY, (iW / 2) - 4, iY + yw__tp_sc(pP, 28));
    SetRect(&pP->rcCapLong, (iW / 2) + 4, iY, iW - iPad, iY + yw__tp_sc(pP, 28)); iY += yw__tp_sc(pP, 34);
    SetRect(&pP->rcCapHotkey, iPad, iY, iW - iPad, iY + yw__tp_sc(pP, 26)); iY += yw__tp_sc(pP, 30);
    SetRect(&pP->rcCapDir, iPad, iY, iW - iPad, iY + yw__tp_sc(pP, 26)); iY += yw__tp_sc(pP, 34);
  }
  else { pP->bRecordingHk = 0; iY += yw__tp_sc(pP, 4); }

  /* 键鼠与文件共享区块：关闭时完全隐藏拓扑画布与展开按钮 */
  SetRect(&pP->rcShareToggle, iW - iPad - iSwW, iY + 4, iW - iPad, iY + 4 + iSwH); iY += yw__tp_sc(pP, 42);
  memset(&pP->rcTopoCanvas, 0, sizeof(RECT)); memset(&pP->rcExpandBtn, 0, sizeof(RECT));
  memset(&pP->rcRenewCode, 0, sizeof(RECT)); memset(&pP->rcManualAdd, 0, sizeof(RECT));
  memset(&pP->rcSubKm, 0, sizeof(RECT)); memset(&pP->rcSubTakeBack, 0, sizeof(RECT));
  memset(&pP->rcSubEdge, 0, sizeof(RECT)); memset(pP->arcFoundJoin, 0, sizeof(pP->arcFoundJoin));
  if (0 != bShareOn)
  {
    int iTopoH = yw__tp_sc(pP, (0 != pP->stTopo.bExpanded) ? 240 : 74);
    SetRect(&pP->rcTopoCanvas, iPad, iY, iW - iPad, iY + iTopoH); iY += iTopoH + yw__tp_sc(pP, 8);
    SetRect(&pP->rcExpandBtn, iPad, iY, iW - iPad, iY + yw__tp_sc(pP, 26)); iY += yw__tp_sc(pP, 32);
    if (0 != pP->stTopo.bExpanded)
    {
      SetRect(&pP->rcRenewCode, iW - iPad - yw__tp_sc(pP, 58), iY, iW - iPad, iY + yw__tp_sc(pP, 24)); iY += yw__tp_sc(pP, 30);
      for (i = 0u; i < pP->u32FoundCnt; i++)
      {
        SetRect(&pP->arcFoundJoin[i], iW - iPad - yw__tp_sc(pP, 52), iY, iW - iPad, iY + yw__tp_sc(pP, 24));
        iY += yw__tp_sc(pP, 28);
      }
      SetRect(&pP->rcManualAdd, iW - iPad - yw__tp_sc(pP, 68), iY, iW - iPad, iY + yw__tp_sc(pP, 24)); iY += yw__tp_sc(pP, 30);
      SetRect(&pP->rcSubKm, iW - iPad - iSwW, iY + 2, iW - iPad, iY + 2 + iSwH); iY += yw__tp_sc(pP, 26);
      SetRect(&pP->rcSubTakeBack, iW - iPad - iSwW, iY + 2, iW - iPad, iY + 2 + iSwH); iY += yw__tp_sc(pP, 26);
      SetRect(&pP->rcSubEdge, iW - iPad - iSwW, iY + 2, iW - iPad, iY + 2 + iSwH); iY += yw__tp_sc(pP, 32);
    }
  }
  else { pP->stTopo.acPinnedPeerId[0] = '\0'; pP->stTopo.bDragging = 0; pP->stTopo.iDragPeerIdx = -1; }

  memset(pP->arcXferCancel, 0, sizeof(pP->arcXferCancel));
  for (i = 0u; i < pP->u32XferCnt; i++)
  {
    SetRect(&pP->arcXferCancel[i], iW - iPad - yw__tp_sc(pP, 22), iY, iW - iPad, iY + yw__tp_sc(pP, 22));
    iY += yw__tp_sc(pP, 30);
  }
  if (L'\0' != pP->awNotice[0]) iY += yw__tp_sc(pP, 24);
  SetRect(&pP->rcAutostart, iW - iPad - iSwW, iY + 4, iW - iPad, iY + 4 + iSwH); iY += iRow;
  SetRect(&pP->rcQuit, iPad, iY, iW - iPad, iY + yw__tp_sc(pP, 28));
  pP->iContentH = (iY + pP->iScrollY) + yw__tp_sc(pP, 38);
}

static void yw__tp_clamp_scroll(dm_io yw_tools_panel_t *pP)
{
  int iMaxScroll = (pP->iContentH > pP->iViewH) ? (pP->iContentH - pP->iViewH) : 0;
  if (pP->iScrollY <= 0)
  {
    pP->iScrollY = 0;
    if (pP->iWheelAccum > 0) pP->iWheelAccum = 0;
  }
  else if (pP->iScrollY >= iMaxScroll)
  {
    pP->iScrollY = iMaxScroll;
    if (pP->iWheelAccum < 0) pP->iWheelAccum = 0;
  }
}

static void yw__tp_paint_scrollbar(dm_in const yw_tools_panel_t *pP, dm_io HDC hdc,
                                   dm_in RECT rcCli)
{
  int iMaxScroll = pP->iContentH - pP->iViewH;
  int iBodyContentH = pP->iContentH - pP->iBodyTop;
  int iBodyViewH = pP->iViewH - pP->iBodyTop;
  int iTrackW = yw__tp_sc(pP, 4);
  int iMargin = yw__tp_sc(pP, 6);
  int iTrackTop = pP->iBodyTop;
  int iTrackBot = rcCli.bottom - iMargin;
  int iTrackH = iTrackBot - iTrackTop;
  int iThumbH = 0, iThumbY = 0;
  COLORREF crTrack = (0 != pP->bDark) ? RGB(0x2D, 0x34, 0x38) : RGB(0xF0, 0xEF, 0xEC);
  COLORREF crThumb = (0 != pP->bDark) ? RGB(0x58, 0x62, 0x68) : RGB(0xC4, 0xC3, 0xBE);
  RECT rcTrack, rcThumb;
  HBRUSH hTr = NULL, hTh = NULL;
  HGDIOBJ hOldB = NULL, hOldP = NULL;

  if ((iMaxScroll <= 0) || (iTrackH <= 12) || (iBodyContentH <= 0) || (iBodyViewH <= 0)) return;
  iThumbH = MulDiv(iTrackH, iBodyViewH, iBodyContentH);
  if (iThumbH < yw__tp_sc(pP, 24)) iThumbH = yw__tp_sc(pP, 24);
  if (iThumbH > iTrackH) iThumbH = iTrackH;
  iThumbY = iTrackTop + MulDiv(iTrackH - iThumbH, pP->iScrollY, iMaxScroll);

  rcTrack.left = rcCli.right - iTrackW - yw__tp_sc(pP, 2);
  rcTrack.right = rcCli.right - yw__tp_sc(pP, 2);
  rcTrack.top = iTrackTop;
  rcTrack.bottom = iTrackBot;

  rcThumb = rcTrack;
  rcThumb.top = iThumbY;
  rcThumb.bottom = iThumbY + iThumbH;

  hTr = CreateSolidBrush(crTrack);
  hTh = CreateSolidBrush(crThumb);
  hOldB = SelectObject(hdc, hTr);
  hOldP = SelectObject(hdc, GetStockObject(NULL_PEN));
  (void)RoundRect(hdc, rcTrack.left, rcTrack.top, rcTrack.right, rcTrack.bottom, iTrackW, iTrackW);
  (void)SelectObject(hdc, hTh);
  (void)RoundRect(hdc, rcThumb.left, rcThumb.top, rcThumb.right, rcThumb.bottom, iTrackW, iTrackW);
  (void)SelectObject(hdc, hOldP);
  (void)SelectObject(hdc, hOldB);
  (void)DeleteObject(hTh);
  (void)DeleteObject(hTr);
}

static void yw__tp_draw_switch(dm_io HDC hdc, dm_in const RECT *prc, dm_in int bOn, dm_in int bDark)
{
  COLORREF crOff = (0 != bDark) ? RGB(0x4A, 0x4C, 0x54) : RGB(0xD2, 0xD1, 0xCC);
  yw_tray_aux_draw_switch_rect(hdc, prc, crOff, bOn);
}

static void yw__tp_draw_btn(dm_io HDC hdc, dm_in const RECT *prc, dm_in const wchar_t *pwLbl,
                            dm_in COLORREF crBg, dm_in COLORREF crFg, dm_in int bDark)
{
  COLORREF crBd = (0 != bDark) ? RGB(0x45, 0x4B, 0x52) : RGB(0xD8, 0xD6, 0xD0);
  HFONT hCurFont = (HFONT)GetCurrentObject(hdc, OBJ_FONT);
  yw_tray_aux_draw_btn(hdc, NULL, *prc, pwLbl, crBg, crFg, crBd, hCurFont);
}

static int yw__tp_xfer_is_cancelled(const yw_tools_xfer_st *pX)
{
  if (0u != pX->u8CancelRequested) return 1;
  return ((0 == pX->i32ErrCode) || (-4081 == pX->i32ErrCode) ||
          (-125 == pX->i32ErrCode) || (-89 == pX->i32ErrCode)) ? 1 : 0;
}

static void yw__tp_paint_expanded_and_xfers(dm_io HDC hdc, dm_in const yw_tools_panel_t *pP,
                                            dm_in COLORREF crBtn, dm_in COLORREF crTxt,
                                            dm_in COLORREF crSub)
{
  int iPad = yw__tp_sc(pP, 14), iW = yw__tp_sc(pP, YW__TP_WIDTH_DIP);
  int bShareOn = (0u != (pP->stState.u8Flags & YW_P2_CFG_FLAG_SHARE_ENABLED)) ? 1 : 0;
  wchar_t awTmp[160];
  uint32 i = 0u;

  if ((0 != bShareOn) && (0 != pP->stTopo.bExpanded))
  {
    wchar_t awCode[32], awIp[64];
    RECT rcC = {iPad, pP->rcRenewCode.top, pP->rcRenewCode.left - 8, pP->rcRenewCode.bottom};
    RECT rcI = {iPad, pP->rcManualAdd.top, pP->rcManualAdd.left - 8, pP->rcManualAdd.bottom};
    RECT rcS1 = {iPad, pP->rcSubKm.top - 2, pP->rcSubKm.left - 8, pP->rcSubKm.bottom + 2};
    RECT rcS2 = {iPad, pP->rcSubTakeBack.top - 2, pP->rcSubTakeBack.left - 8, pP->rcSubTakeBack.bottom + 2};
    RECT rcS3 = {iPad, pP->rcSubEdge.top - 2, pP->rcSubEdge.left - 8, pP->rcSubEdge.bottom + 2};
    (void)yw_win_utf8_to_wide(('\0' != pP->stTopo.acCode[0]) ? pP->stTopo.acCode : pP->stState.acShareCode, awCode, 32u);
    (void)_snwprintf(awTmp, 160, L"\x6821\x9A8C\x7801: %ls", (L'\0' != awCode[0]) ? awCode : L"----");
    (void)SetTextColor(hdc, crTxt); (void)DrawTextW(hdc, awTmp, -1, &rcC, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    yw__tp_draw_btn(hdc, &pP->rcRenewCode, L"\x6362\x4E00\x4E2A", crBtn, crTxt, pP->bDark);
    for (i = 0u; i < pP->u32FoundCnt; i++)
    {
      RECT rcF = {iPad, pP->arcFoundJoin[i].top, pP->arcFoundJoin[i].left - 6, pP->arcFoundJoin[i].bottom};
      (void)yw_win_utf8_to_wide(pP->astFound[i].acName, awTmp, 160u);
      (void)SetTextColor(hdc, crTxt); (void)DrawTextW(hdc, awTmp, -1, &rcF, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
      yw__tp_draw_btn(hdc, &pP->arcFoundJoin[i], L"\x52A0\x5165",
                      YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_UPDATE_BLUE_HEX),
                      YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_PAPER_HEX), pP->bDark);
    }
    (void)yw_win_utf8_to_wide(pP->stState.acShareIp, awIp, 64u);
    (void)_snwprintf(awTmp, 160, L"\x672C\x673A IP: %ls", (L'\0' != awIp[0]) ? awIp : L"127.0.0.1");
    (void)SetTextColor(hdc, crSub); (void)DrawTextW(hdc, awTmp, -1, &rcI, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    yw__tp_draw_btn(hdc, &pP->rcManualAdd, L"\x624B\x52A8\x6DFB\x52A0", crBtn, crTxt, pP->bDark);
    (void)SetTextColor(hdc, crTxt);
    (void)DrawTextW(hdc, L"\x952E\x9F20\x8DE8\x5C4F\x63A7\x5236", -1, &rcS1, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    yw__tp_draw_switch(hdc, &pP->rcSubKm, (0u != (pP->stState.u8Flags & YW_P2_CFG_FLAG_SHARE_KM)), pP->bDark);
    (void)DrawTextW(hdc, L"\x88AB\x63A7\x7AEF\x52A8\x9F20\x8BF7\x56DE", -1, &rcS2, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    yw__tp_draw_switch(hdc, &pP->rcSubTakeBack, (0u != (pP->stState.u8Flags & YW_P2_CFG_FLAG_SHARE_TAKE_BACK)), pP->bDark);
    (void)DrawTextW(hdc, L"\x8FB9\x7F18\x9632\x8BEF\x89E6 (80ms+3\x00D7" L"Esc)", -1, &rcS3, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    yw__tp_draw_switch(hdc, &pP->rcSubEdge, (0u != (pP->stState.u8Flags & YW_P2_CFG_FLAG_SHARE_EDGE_GUARD)), pP->bDark);
  }
  for (i = 0u; i < pP->u32XferCnt; i++)
  {
    const yw_tools_xfer_st *pX = &pP->astXfers[i];
    uint32 uPct = (pX->u64TotalBytes > 0u) ? (uint32)((pX->u64DoneBytes * 100u) / pX->u64TotalBytes) : 0u;
    RECT rcTitle = {iPad, pP->arcXferCancel[i].top, pP->arcXferCancel[i].left - 6, pP->arcXferCancel[i].top + yw__tp_sc(pP, 16)};
    RECT rcTrack = {iPad, pP->arcXferCancel[i].top + yw__tp_sc(pP, 19), iW - iPad, pP->arcXferCancel[i].top + yw__tp_sc(pP, 23)};
    RECT rcFill = rcTrack;
    COLORREF crTrack = (0 != pP->bDark) ? RGB(0x3D, 0x42, 0x47) : RGB(0xDD, 0xDC, 0xD7);
    COLORREF crBar = YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_REED_GOLD_HEX), crStatus = crTxt;
    HBRUSH hTr = NULL, hBar = NULL;
    wchar_t awNm[128];
    if (uPct > 100u) uPct = 100u;
    (void)yw_win_utf8_to_wide(pX->acTitle, awNm, 128u);
    if ((uint8)YW_SHARE_XFER_DONE == pX->u8State)
    {
      uPct = 100u;
      crBar = (0 != pP->bDark) ? RGB(0x3C, 0xB3, 0x71) : RGB(0x2E, 0x8B, 0x57);
      crStatus = crBar;
      (void)_snwprintf(awTmp, 160, L"%ls  \x5DF2\x5B8C\x6210", awNm);
    }
    else if ((uint8)YW_SHARE_XFER_FAILED == pX->u8State)
    {
      int bCan = yw__tp_xfer_is_cancelled(pX);
      crBar = (0 != bCan) ? crSub : YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_ALERT_RED_HEX);
      crStatus = crBar;
      (void)_snwprintf(awTmp, 160, (0 != bCan) ? L"%ls  \x5DF2\x53D6\x6D88" : L"%ls  \x5931\x8D25", awNm);
    }
    else (void)_snwprintf(awTmp, 160, L"%ls  %u%%", awNm, (unsigned int)uPct);
    awTmp[159] = L'\0';
    (void)SetTextColor(hdc, crStatus);
    (void)DrawTextW(hdc, awTmp, -1, &rcTitle, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
    yw__tp_draw_btn(hdc, &pP->arcXferCancel[i], L"\x2715", crBtn, crSub, pP->bDark);
    hTr = CreateSolidBrush(crTrack); hBar = CreateSolidBrush(crBar);
    (void)FillRect(hdc, &rcTrack, hTr);
    rcFill.right = rcTrack.left + (int)(((int64)(rcTrack.right - rcTrack.left) * uPct) / 100);
    (void)FillRect(hdc, &rcFill, hBar);
    (void)DeleteObject(hBar); (void)DeleteObject(hTr);
  }
}

static void yw__tp_paint_content(dm_io HDC hdc, dm_io yw_tools_panel_t *pP, dm_in RECT rcCli)
{
  RECT rcLbl, rcShL, rcShS, rcAut, rcTopBg;
  COLORREF crBg = (0 != pP->bDark) ? RGB(0x26, 0x2C, 0x2F)
                                   : YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_PAPER_HEX);
  COLORREF crBtn = (0 != pP->bDark) ? RGB(0x30, 0x37, 0x3B)
                                    : YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_WARM_GRAY_HEX);
  COLORREF crTxt = (0 != pP->bDark) ? RGB(0xF2, 0xF2, 0xF0)
                                    : YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_INK_HEX);
  COLORREF crSub = (0 != pP->bDark) ? RGB(0x9D, 0xA4, 0xA9) : RGB(0x61, 0x64, 0x69);
  COLORREF crLine = (0 != pP->bDark) ? RGB(0x40, 0x47, 0x4B) : RGB(0xE3, 0xE3, 0xDE);
  HBRUSH hBg = CreateSolidBrush(crBg);
  HFONT hFont = yw__tp_make_font(pP, 13, FW_NORMAL);
  HFONT hBold = yw__tp_make_font(pP, 13, FW_SEMIBOLD);
  HFONT hPinF = yw__tp_make_font(pP, 11, FW_SEMIBOLD);
  HGDIOBJ hOldF = SelectObject(hdc, hBold);
  int iPad = yw__tp_sc(pP, 12), iW = yw__tp_sc(pP, YW__TP_WIDTH_DIP);
  int bCapOn = (0u != (pP->stState.u8Flags & YW_P2_CFG_FLAG_CAP_ENABLED)) ? 1 : 0;
  int bShareOn = (0u != (pP->stState.u8Flags & YW_P2_CFG_FLAG_SHARE_ENABLED)) ? 1 : 0;
  int bPinned = yw__tp_is_pinned(pP);
  int iSaved = 0;
  wchar_t awTmp[160], awSub[128];

  (void)FillRect(hdc, &rcCli, hBg);
  (void)SetBkMode(hdc, TRANSPARENT);

  /* 正文区裁剪绘制（确保顶部双页签栏永远固定可见，滚轮滚动不覆盖表头） */
  iSaved = SaveDC(hdc);
  (void)IntersectClipRect(hdc, 0, pP->iBodyTop, rcCli.right, rcCli.bottom);

  /* 固定态顶部蓝字提示条 */
  if (0 != bPinned)
  {
    COLORREF crPinBg = (0 != pP->bDark) ? RGB(0x21, 0x31, 0x4A) : RGB(0xEE, 0xF4, 0xFF);
    HBRUSH hPinBr = CreateSolidBrush(crPinBg);
    HPEN hPinPen = CreatePen(PS_NULL, 0, crPinBg);
    HGDIOBJ hOldB = SelectObject(hdc, hPinBr), hOldP = SelectObject(hdc, hPinPen);
    (void)RoundRect(hdc, pP->rcPinBanner.left, pP->rcPinBanner.top, pP->rcPinBanner.right, pP->rcPinBanner.bottom, yw__tp_sc(pP, 6), yw__tp_sc(pP, 6));
    (void)SelectObject(hdc, hOldP); (void)SelectObject(hdc, hOldB);
    (void)DeleteObject(hPinPen); (void)DeleteObject(hPinBr);
    (void)SelectObject(hdc, hPinF);
    (void)SetTextColor(hdc, YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_UPDATE_BLUE_HEX));
    (void)DrawTextW(hdc, L"\x5DF2\x56FA\x5B9A \x00B7 \x70B9\x9009\x8BBE\x5907\x6309 Ctrl+V \x6216\x62D6\x6587\x4EF6\x53D1\x9001",
                    -1, &pP->rcPinBanner, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
  }

  (void)SelectObject(hdc, hFont); (void)SetTextColor(hdc, crTxt);
  SetRect(&rcLbl, iPad, pP->rcCapToggle.top - 2, pP->rcCapToggle.left - 8, pP->rcCapToggle.bottom + 2);
  (void)DrawTextW(hdc, L"\x622A\x56FE\x529F\x80FD", -1, &rcLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
  yw__tp_draw_switch(hdc, &pP->rcCapToggle, bCapOn, pP->bDark);
  if (0 != bCapOn)
  {
    yw__tp_draw_btn(hdc, &pP->rcCapShot, L"\x622A\x56FE", crBtn, crTxt, pP->bDark);
    yw__tp_draw_btn(hdc, &pP->rcCapLong, L"\x957F\x622A\x5C4F", crBtn, crTxt, pP->bDark);
    if (0 != pP->bRecordingHk)
      yw__tp_draw_btn(hdc, &pP->rcCapHotkey, L"\x8BF7\x6309\x65B0\x5FEB\x6377\x952E (Esc \x53D6\x6D88)",
                      YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_REED_GOLD_HEX),
                      YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_INK_HEX), pP->bDark);
    else
    {
      yw_win_tools_hotkey_format(pP->stState.acCapHotkey, awSub, 128u);
      (void)_snwprintf(awTmp, 160, L"\x5FEB\x6377\x952E: %ls", awSub);
      yw__tp_draw_btn(hdc, &pP->rcCapHotkey, awTmp, crBtn, crTxt, pP->bDark);
    }
    (void)yw_win_utf8_to_wide(pP->stState.acCapSaveDir, awSub, 128u);
    (void)_snwprintf(awTmp, 160, L"\x4FDD\x5B58\x76EE\x5F55: %ls", (L'\0' != awSub[0]) ? awSub : L"Desktop");
    yw__tp_draw_btn(hdc, &pP->rcCapDir, awTmp, crBtn, crSub, pP->bDark);
  }

  SetRect(&rcShL, iPad, pP->rcShareToggle.top - 2, pP->rcShareToggle.left - 8, pP->rcShareToggle.bottom + 2);
  SetRect(&rcShS, iPad, pP->rcShareToggle.bottom + 2, iW - iPad, pP->rcShareToggle.bottom + yw__tp_sc(pP, 18));
  (void)SetTextColor(hdc, crTxt);
  (void)DrawTextW(hdc, L"\x952E\x9F20\x4E0E\x6587\x4EF6\x5171\x4EAB", -1, &rcShL, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
  yw__tp_draw_switch(hdc, &pP->rcShareToggle, bShareOn, pP->bDark);
  (void)SetTextColor(hdc, crSub);
  if (0 != bShareOn)
    (void)_snwprintf(awTmp, 160, L"\x5DF2\x8FDE\x63A5 %u \x53F0 \x00B7 \x6587\x4EF6\x4E0E\x526A\x8D34\x677F\x968F\x65F6\x53EF\x6536",
                     (unsigned int)yw_tools_topo_online_peer_count(&pP->stTopo));
  else
    (void)lstrcpynW(awTmp, L"\x5DF2\x5173\x95ED\xFF08" L"0 \x8FDB\x7A0B \x00B7 0 \x7AEF\x53E3\xFF09", 160);
  (void)DrawTextW(hdc, awTmp, -1, &rcShS, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

  if (0 != bShareOn)
  {
    const wchar_t *pwExpLbl = (0 != pP->stTopo.bExpanded) ? L"\x6536\x8D77\x8BBE\x5907\x6446\x4F4D"
                                                          : L"\x5C55\x5F00\x8BBE\x5907\x6446\x4F4D";
    yw_tools_topo_paint(hdc, &pP->rcTopoCanvas, &pP->stTopo, pP->bDark, pP->iDpi);
    yw__tp_draw_btn(hdc, &pP->rcExpandBtn, pwExpLbl, crBtn, crTxt, pP->bDark);
    if (pP->u32FoundCnt > 0u)
    {
      SIZE stSz = {0, 0};
      int iDotD = yw__tp_sc(pP, 6);
      int iMidX = (pP->rcExpandBtn.left + pP->rcExpandBtn.right) / 2;
      int iMidY = (pP->rcExpandBtn.top + pP->rcExpandBtn.bottom) / 2;
      int iDotX = 0;
      HBRUSH hRed = CreateSolidBrush(YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_ALERT_RED_HEX));
      HPEN hNullP = CreatePen(PS_NULL, 0, YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_ALERT_RED_HEX));
      HGDIOBJ hOldB = SelectObject(hdc, hRed), hOldP = SelectObject(hdc, hNullP);
      if (iDotD < 6) iDotD = 6;
      (void)GetTextExtentPoint32W(hdc, pwExpLbl, (int)wcslen(pwExpLbl), &stSz);
      iDotX = iMidX + (stSz.cx / 2) + yw__tp_sc(pP, 6);
      if ((iDotX + iDotD) > (pP->rcExpandBtn.right - yw__tp_sc(pP, 6)))
        iDotX = pP->rcExpandBtn.right - iDotD - yw__tp_sc(pP, 6);
      (void)Ellipse(hdc, iDotX, iMidY - (iDotD / 2), iDotX + iDotD, iMidY - (iDotD / 2) + iDotD);
      (void)SelectObject(hdc, hOldP); (void)SelectObject(hdc, hOldB);
      (void)DeleteObject(hNullP); (void)DeleteObject(hRed);
    }
  }

  yw__tp_paint_expanded_and_xfers(hdc, pP, crBtn, crTxt, crSub);

  if (L'\0' != pP->awNotice[0])
  {
    RECT rcN = {iPad, pP->rcAutostart.top - yw__tp_sc(pP, 24), iW - iPad, pP->rcAutostart.top - 2};
    (void)SetTextColor(hdc, (0 != pP->bNoticeErr)
                                ? YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_ALERT_RED_HEX)
                                : YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_UPDATE_BLUE_HEX));
    (void)DrawTextW(hdc, pP->awNotice, -1, &rcN, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
  }
  SetRect(&rcAut, iPad, pP->rcAutostart.top - 2, pP->rcAutostart.left - 8, pP->rcAutostart.bottom + 2);
  (void)SetTextColor(hdc, crTxt);
  (void)DrawTextW(hdc, L"\x5F00\x673A\x81EA\x542F", -1, &rcAut, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
  yw__tp_draw_switch(hdc, &pP->rcAutostart, (0u != (pP->stState.u8Flags & YW_P2_CFG_FLAG_SYS_AUTOSTART)), pP->bDark);
  yw__tp_draw_btn(hdc, &pP->rcQuit, L"\x9000\x51FA\x4E00\x82C7", crBtn,
                  YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_ALERT_RED_HEX), pP->bDark);

  if (0 != iSaved) (void)RestoreDC(hdc, iSaved);

  /* 顶部双页签分段切换栏（固定置顶，后绘遮底彻底杜绝 GDI+ 拓扑溢画遮挡） */
  SetRect(&rcTopBg, 0, 0, rcCli.right, pP->iBodyTop);
  (void)FillRect(hdc, &rcTopBg, hBg);
  {
    COLORREF crTrackBg = (0 != pP->bDark) ? RGB(0x1E, 0x23, 0x26) : RGB(0xF0, 0xEF, 0xEC);
    COLORREF crActBg = (0 != pP->bDark) ? RGB(0x3B, 0x43, 0x48) : RGB(0xFF, 0xFF, 0xFF);
    COLORREF crActBd = (0 != pP->bDark) ? RGB(0x50, 0x58, 0x5E) : RGB(0xD8, 0xD7, 0xD2);
    HBRUSH hBarBr = CreateSolidBrush(crTrackBg), hActBr = CreateSolidBrush(crActBg);
    HPEN hBarPen = CreatePen(PS_SOLID, 1, crLine), hActPen = CreatePen(PS_SOLID, 1, crActBd);
    int iRad = yw__tp_sc(pP, 7), iPillRad = yw__tp_sc(pP, 6);
    HGDIOBJ hOldB = SelectObject(hdc, hBarBr), hOldP = SelectObject(hdc, hBarPen);
    (void)RoundRect(hdc, pP->rcTabBar.left, pP->rcTabBar.top, pP->rcTabBar.right, pP->rcTabBar.bottom, iRad * 2, iRad * 2);
    (void)SelectObject(hdc, hActBr); (void)SelectObject(hdc, hActPen);
    (void)RoundRect(hdc, pP->rcTab1.left, pP->rcTab1.top, pP->rcTab1.right, pP->rcTab1.bottom, iPillRad * 2, iPillRad * 2);
    (void)SelectObject(hdc, hOldP); (void)SelectObject(hdc, hOldB);
    (void)DeleteObject(hActPen); (void)DeleteObject(hActBr); (void)DeleteObject(hBarPen); (void)DeleteObject(hBarBr);
    (void)SelectObject(hdc, hFont); (void)SetTextColor(hdc, crSub);
    (void)DrawTextW(hdc, L"\x8F93\x5165\x4E0E\x8BED\x97F3", -1, &pP->rcTab0, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    (void)SelectObject(hdc, hBold); (void)SetTextColor(hdc, crTxt);
    (void)DrawTextW(hdc, L"\x622A\x56FE\x4E0E\x4E92\x8054", -1, &pP->rcTab1, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (pP->iScrollY > 0)
    {
      yw_tray_aux_draw_sep(hdc, crLine, iPad, iW - iPad, pP->iBodyTop - yw__tp_sc(pP, 3));
    }
  }

  yw__tp_paint_scrollbar(pP, hdc, rcCli);

  /* 固定态 2px #2B6EF2 蓝色边框 */
  if (0 != bPinned)
  {
    int iBw = yw__tp_sc(pP, 2);
    int iIns = (iBw < 2) ? 1 : (iBw / 2);
    HPEN hPinPen = CreatePen(PS_SOLID, (iBw < 2) ? 2 : iBw,
                             YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_UPDATE_BLUE_HEX));
    HGDIOBJ hOldP = SelectObject(hdc, hPinPen), hOldB = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    (void)Rectangle(hdc, rcCli.left + iIns, rcCli.top + iIns, rcCli.right - iIns, rcCli.bottom - iIns);
    (void)SelectObject(hdc, hOldB); (void)SelectObject(hdc, hOldP); (void)DeleteObject(hPinPen);
  }

  (void)SelectObject(hdc, hOldF);
  (void)DeleteObject(hPinF); (void)DeleteObject(hBold); (void)DeleteObject(hFont);
  (void)DeleteObject(hBg);
}

static void yw__tp_paint(dm_io HWND hwnd, dm_io yw_tools_panel_t *pP)
{
  PAINTSTRUCT stPs;
  HDC hdc = BeginPaint(hwnd, &stPs);
  RECT rcCli;

  if (NULL != hdc)
  {
    (void)GetClientRect(hwnd, &rcCli);
    if ((rcCli.right > 0) && (rcCli.bottom > 0))
    {
      HDC hMem = CreateCompatibleDC(hdc);
      HBITMAP hBmp = (NULL != hMem) ? CreateCompatibleBitmap(hdc, rcCli.right, rcCli.bottom) : NULL;
      if ((NULL != hMem) && (NULL != hBmp))
      {
        HGDIOBJ hOldBmp = SelectObject(hMem, hBmp);
        yw__tp_paint_content(hMem, pP, rcCli);
        (void)BitBlt(hdc, 0, 0, rcCli.right, rcCli.bottom, hMem, 0, 0, SRCCOPY);
        (void)SelectObject(hMem, hOldBmp);
        (void)DeleteObject(hBmp);
        (void)DeleteDC(hMem);
      }
      else
      {
        if (NULL != hBmp) (void)DeleteObject(hBmp);
        if (NULL != hMem) (void)DeleteDC(hMem);
        yw__tp_paint_content(hdc, pP, rcCli);
      }
    }
  }
  (void)EndPaint(hwnd, &stPs);
}

static void yw__tp_reposition(dm_io yw_tools_panel_t *pP)
{
  RECT rcWork;
  POINT pt;
  HMONITOR hMon = NULL;
  MONITORINFO stMi = {sizeof(MONITORINFO)};
  int iW = 0, iViewH = 0, iX = 0, iY = 0;
  int iEdge = 0, iWorkH = 0, iMaxH = 0, iOldScroll = 0;

  if (NULL == pP->hwnd) return;
  if (0 != pP->bHasAnchor) pt = pP->ptAnchor;
  else (void)GetCursorPos(&pt);
  hMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
  pP->iDpi = (int)((NULL != hMon) ? yw_win_monitor_dpi_u32(hMon) : yw_win_dpi_u32(pP->hwnd));
  yw__tp_layout(pP);
  iW = yw__tp_sc(pP, YW__TP_WIDTH_DIP);
  iEdge = yw__tp_sc(pP, 8);
  if ((NULL != hMon) && GetMonitorInfoW(hMon, &stMi)) rcWork = stMi.rcWork;
  else (void)SystemParametersInfoW(SPI_GETWORKAREA, 0u, &rcWork, 0u);

  iWorkH = rcWork.bottom - rcWork.top;
  iMaxH = iWorkH - (iEdge * 2);
  if (iMaxH < 120) iMaxH = (iWorkH > 0) ? iWorkH : 120;
  iViewH = (pP->iContentH > iMaxH) ? iMaxH : pP->iContentH;
  pP->iViewH = iViewH;
  iOldScroll = pP->iScrollY;
  yw__tp_clamp_scroll(pP);
  if (pP->iScrollY != iOldScroll)
  {
    yw__tp_layout(pP);
  }

  if (0 != pP->bHasAnchor)
  {
    iX = pP->ptAnchor.x - iW + yw__tp_sc(pP, 24);
    iY = pP->ptAnchor.y - iViewH - iEdge;
    if ((iX + iW) > (rcWork.right - iEdge)) iX = rcWork.right - iW - iEdge;
    if (iX < (rcWork.left + iEdge)) iX = rcWork.left + iEdge;
    if (iY < (rcWork.top + iEdge)) iY = pP->ptAnchor.y + iEdge;
    if ((iY + iViewH) > (rcWork.bottom - iEdge)) iY = rcWork.bottom - iViewH - iEdge;
    if (iY < (rcWork.top + iEdge)) iY = rcWork.top + iEdge;
  }
  else
  {
    iX = rcWork.right - iW - yw__tp_sc(pP, 12);
    iY = rcWork.bottom - iViewH - yw__tp_sc(pP, 10);
    if ((iX + iW) > (rcWork.right - iEdge)) iX = rcWork.right - iW - iEdge;
    if (iX < (rcWork.left + iEdge)) iX = rcWork.left + iEdge;
    if ((iY + iViewH) > (rcWork.bottom - iEdge)) iY = rcWork.bottom - iViewH - iEdge;
    if (iY < (rcWork.top + iEdge)) iY = rcWork.top + iEdge;
  }
  (void)SetWindowPos(pP->hwnd, HWND_TOPMOST, iX, iY, iW, iViewH, SWP_NOACTIVATE);
}

/* ==================== DPI 缩放与深浅色适配的三态入组弹窗 & 手动加入弹窗 ==================== */

static LRESULT CALLBACK yw__tp_ask_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  yw_tools_panel_t *pP = (yw_tools_panel_t *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
  if (WM_NCCREATE == uMsg) { (void)SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW *)lParam)->lpCreateParams); return DefWindowProcW(hwnd, uMsg, wParam, lParam); }
  if (NULL == pP) return DefWindowProcW(hwnd, uMsg, wParam, lParam);
  if (WM_PAINT == uMsg)
  {
    PAINTSTRUCT stPs;
    HDC hdc = BeginPaint(hwnd, &stPs);
    RECT rc, rcT, rcCode;
    COLORREF crBg = (0 != pP->bDark) ? RGB(0x25, 0x27, 0x2B) : RGB(0xFF, 0xFF, 0xFF);
    COLORREF crTxt = (0 != pP->bDark) ? RGB(0xF2, 0xF2, 0xF0) : RGB(0x1A, 0x1A, 0x1A);
    COLORREF crSub = (0 != pP->bDark) ? RGB(0x9D, 0xA4, 0xA9) : RGB(0x61, 0x64, 0x69);
    COLORREF crDenyBg = (0 != pP->bDark) ? RGB(0x36, 0x3A, 0x40) : RGB(0xF0, 0xEF, 0xEB);
    HBRUSH hBg = CreateSolidBrush(crBg);
    HGDIOBJ hOldF = NULL;
    int iPad = yw__tp_sc(pP, 14), iBtnW = yw__tp_sc(pP, 72), iBtnH = yw__tp_sc(pP, 28), iGap = yw__tp_sc(pP, 8);
    if (NULL == pP->hModalFont) yw__tp_modal_sync_gdi(pP);
    (void)GetClientRect(hwnd, &rc); (void)FillRect(hdc, &rc, hBg); (void)DeleteObject(hBg);
    (void)SetBkMode(hdc, TRANSPARENT);
    hOldF = SelectObject(hdc, pP->hModalBold); (void)SetTextColor(hdc, crTxt);
    SetRect(&rcT, iPad, yw__tp_sc(pP, 12), rc.right - iPad, yw__tp_sc(pP, 42));
    (void)DrawTextW(hdc, pP->awAskTitle, -1, &rcT, DT_LEFT | DT_WORDBREAK | DT_END_ELLIPSIS);
    (void)SelectObject(hdc, pP->hModalFont); (void)SetTextColor(hdc, crSub);
    SetRect(&rcCode, iPad, yw__tp_sc(pP, 44), rc.right - iPad, yw__tp_sc(pP, 68));
    (void)DrawTextW(hdc, pP->awAskCode, -1, &rcCode, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
    SetRect(&pP->rcAskDeny, rc.right - iPad - iBtnW, rc.bottom - yw__tp_sc(pP, 12) - iBtnH, rc.right - iPad, rc.bottom - yw__tp_sc(pP, 12));
    SetRect(&pP->rcAskAllow, pP->rcAskDeny.left - iGap - iBtnW, pP->rcAskDeny.top, pP->rcAskDeny.left - iGap, pP->rcAskDeny.bottom);
    yw__tp_draw_btn(hdc, &pP->rcAskAllow, L"\x5141\x8BB8",
                    YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_REED_GOLD_HEX),
                    YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_INK_HEX), pP->bDark);
    yw__tp_draw_btn(hdc, &pP->rcAskDeny, L"\x4E0D\x5141\x8BB8", crDenyBg, crTxt, pP->bDark);
    (void)SelectObject(hdc, hOldF); (void)EndPaint(hwnd, &stPs);
    return 0;
  }
  if ((WM_KEYDOWN == uMsg) && (VK_ESCAPE == wParam))
  {
    char acId[40];
    (void)snprintf(acId, sizeof(acId), "%s", pP->acAskPeerId);
    yw_tools_panel_cancel_ask(pP, acId);
    if (pP->stOps.pfOnConfirmAsk) pP->stOps.pfOnConfirmAsk(pP->stOps.pvUser, acId, 0);
    return 0;
  }
  if (WM_LBUTTONUP == uMsg)
  {
    POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    if (PtInRect(&pP->rcAskAllow, pt) || PtInRect(&pP->rcAskDeny, pt))
    {
      int bAllow = PtInRect(&pP->rcAskAllow, pt) ? 1 : 0;
      char acId[40];
      (void)snprintf(acId, sizeof(acId), "%s", pP->acAskPeerId);
      yw_tools_panel_cancel_ask(pP, acId);
      if (pP->stOps.pfOnConfirmAsk) pP->stOps.pfOnConfirmAsk(pP->stOps.pvUser, acId, bAllow);
      return 0;
    }
  }
  return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static LRESULT CALLBACK yw__tp_join_edit_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  yw_tools_panel_t *pP = (yw_tools_panel_t *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
  if ((WM_KEYDOWN == uMsg) && (VK_RETURN == wParam))
  { (void)PostMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0); return 0; }
  if ((WM_KEYDOWN == uMsg) && (VK_ESCAPE == wParam))
  { (void)PostMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0); return 0; }
  if ((WM_CHAR == uMsg) && ((VK_RETURN == wParam) || (VK_ESCAPE == wParam))) return 0;
  if ((NULL != pP) && (NULL != pP->pfOldEditProc))
    return CallWindowProcW(pP->pfOldEditProc, hwnd, uMsg, wParam, lParam);
  return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static void yw__tp_join_close(dm_io yw_tools_panel_t *pP)
{
  if ((NULL != pP) && (NULL != pP->hwndJoin))
  {
    HWND hTmp = pP->hwndJoin;
    pP->hwndJoin = NULL; pP->hwndJoinIp = NULL; pP->hwndJoinCode = NULL;
    (void)DestroyWindow(hTmp);
  }
}

static LRESULT CALLBACK yw__tp_join_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  yw_tools_panel_t *pP = (yw_tools_panel_t *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
  if (WM_NCCREATE == uMsg) { (void)SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW *)lParam)->lpCreateParams); return DefWindowProcW(hwnd, uMsg, wParam, lParam); }
  if (NULL == pP) return DefWindowProcW(hwnd, uMsg, wParam, lParam);
  if (WM_ERASEBKGND == uMsg)
  {
    RECT rc;
    if (NULL == pP->hModalBgBr) yw__tp_modal_sync_gdi(pP);
    (void)GetClientRect(hwnd, &rc); (void)FillRect((HDC)wParam, &rc, pP->hModalBgBr);
    return 1;
  }
  if ((WM_CTLCOLORSTATIC == uMsg) || (WM_CTLCOLORDLG == uMsg))
  {
    (void)SetTextColor((HDC)wParam, (0 != pP->bDark) ? RGB(0xF2, 0xF2, 0xF0) : RGB(0x1A, 0x1A, 0x1A));
    (void)SetBkColor((HDC)wParam, (0 != pP->bDark) ? RGB(0x25, 0x27, 0x2B) : RGB(0xFF, 0xFF, 0xFF));
    return (LRESULT)pP->hModalBgBr;
  }
  if (WM_CTLCOLOREDIT == uMsg)
  {
    (void)SetTextColor((HDC)wParam, (0 != pP->bDark) ? RGB(0xF2, 0xF2, 0xF0) : RGB(0x1A, 0x1A, 0x1A));
    (void)SetBkColor((HDC)wParam, (0 != pP->bDark) ? RGB(0x32, 0x35, 0x3B) : RGB(0xF7, 0xF7, 0xF5));
    return (LRESULT)pP->hModalEditBr;
  }
  if (WM_DRAWITEM == uMsg)
  {
    const DRAWITEMSTRUCT *pDis = (const DRAWITEMSTRUCT *)lParam;
    if (NULL != pDis)
    {
      int bOk = ((UINT)IDOK == pDis->CtlID) ? 1 : 0;
      COLORREF crBg = (0 != bOk) ? YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_REED_GOLD_HEX)
                                 : ((0 != pP->bDark) ? RGB(0x36, 0x3A, 0x40) : RGB(0xF0, 0xEF, 0xEB));
      COLORREF crFg = (0 != bOk) ? YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_INK_HEX)
                                 : ((0 != pP->bDark) ? RGB(0xF2, 0xF2, 0xF0)
                                                     : YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_INK_HEX));
      HGDIOBJ hOldF = SelectObject(pDis->hDC, pP->hModalFont);
      (void)SetBkMode(pDis->hDC, TRANSPARENT);
      yw__tp_draw_btn(pDis->hDC, &pDis->rcItem, (0 != bOk) ? L"\x52A0\x5165" : L"\x53D6\x6D88", crBg, crFg, pP->bDark);
      (void)SelectObject(pDis->hDC, hOldF);
      return TRUE;
    }
  }
  if (WM_KEYDOWN == uMsg)
  {
    if (VK_RETURN == wParam) { (void)PostMessageW(hwnd, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0); return 0; }
    if (VK_ESCAPE == wParam) { (void)PostMessageW(hwnd, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0); return 0; }
  }
  if (WM_COMMAND == uMsg)
  {
    if (IDOK == LOWORD(wParam))
    {
      wchar_t awIp[64] = {0}, awCode[32] = {0};
      char acIp[64] = {0}, acCode[32] = {0};
      if ((0 == pP->bJoinHideIp) && (NULL != pP->hwndJoinIp))
      {
        (void)GetWindowTextW(pP->hwndJoinIp, awIp, 64);
        (void)yw_win_wide_to_utf8(awIp, acIp, sizeof(acIp));
      }
      else (void)snprintf(acIp, sizeof(acIp), "%s", pP->acJoinTargetIp);
      if (NULL != pP->hwndJoinCode)
      {
        (void)GetWindowTextW(pP->hwndJoinCode, awCode, 32);
        (void)yw_win_wide_to_utf8(awCode, acCode, sizeof(acCode));
      }
      yw__tp_trim_ascii(acIp); yw__tp_trim_ascii(acCode);
      if (('\0' != acIp[0]) && ('\0' != acCode[0]) && (NULL != pP->stOps.pfOnJoinPeer))
        pP->stOps.pfOnJoinPeer(pP->stOps.pvUser, acIp, pP->u16JoinTargetPort ? pP->u16JoinTargetPort : 47800u, acCode);
      yw__tp_join_close(pP);
      return 0;
    }
    if (IDCANCEL == LOWORD(wParam)) { yw__tp_join_close(pP); return 0; }
  }
  if (WM_CLOSE == uMsg) { yw__tp_join_close(pP); return 0; }
  return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static HWND yw__tp_modal_ctrl(dm_io yw_tools_panel_t *pP, dm_in const wchar_t *pwCls,
                              dm_in const wchar_t *pwTxt, dm_in DWORD dwEx, dm_in DWORD dwSt,
                              dm_in int x, dm_in int y, dm_in int w, dm_in int h, dm_in INT_PTR iId)
{
  HWND hC = CreateWindowExW(dwEx, pwCls, pwTxt, WS_CHILD | WS_VISIBLE | dwSt, x, y, w, h,
                            pP->hwndJoin, (HMENU)iId, pP->hInst, NULL);
  if ((NULL != hC) && (NULL != pP->hModalFont))
    (void)SendMessageW(hC, WM_SETFONT, (WPARAM)pP->hModalFont, TRUE);
  return hC;
}

static void yw__tp_subclass_edit(dm_io yw_tools_panel_t *pP, dm_in HWND hwndEdit)
{
  WNDPROC pfPrev = NULL;
  if (NULL == hwndEdit) return;
  (void)SetWindowLongPtrW(hwndEdit, GWLP_USERDATA, (LONG_PTR)pP);
  pfPrev = (WNDPROC)(LONG_PTR)SetWindowLongPtrW(hwndEdit, GWLP_WNDPROC, (LONG_PTR)yw__tp_join_edit_proc);
  if ((NULL == pP->pfOldEditProc) && (NULL != pfPrev) && (pfPrev != yw__tp_join_edit_proc))
    pP->pfOldEditProc = pfPrev;
}

static void yw__tp_open_join_dialog(dm_io yw_tools_panel_t *pP, dm_in const char *pcIp,
                                    dm_in uint16 u16Port, dm_in const char *pcPeerName)
{
  RECT rcP = {0, 0, 0, 0};
  int bHideIp = ((NULL != pcIp) && ('\0' != pcIp[0])) ? 1 : 0;
  int iPad = 0, iCtrlW = 0, iY = 0, iBtnW = 0, iBtnH = 0;
  wchar_t awTitle[96];
  DWORD dwStyle = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE;
  DWORD dwExStyle = WS_EX_TOPMOST | WS_EX_TOOLWINDOW;
  RECT rcWin;

  yw__tp_join_close(pP);
  pP->bDark = (0 == yw_win_is_apps_light()) ? 1 : 0;
  if (NULL != pP->hwnd) { pP->iDpi = (int)yw_win_dpi_u32(pP->hwnd); (void)GetWindowRect(pP->hwnd, &rcP); }
  yw__tp_modal_sync_gdi(pP);

  (void)snprintf(pP->acJoinTargetIp, sizeof(pP->acJoinTargetIp), "%s", (NULL != pcIp) ? pcIp : "");
  pP->u16JoinTargetPort = (0u != u16Port) ? u16Port : 47800u;
  pP->bJoinHideIp = bHideIp;
  if ((0 != bHideIp) && (NULL != pcPeerName) && ('\0' != pcPeerName[0]))
  {
    wchar_t awPeer[64];
    (void)yw_win_utf8_to_wide(pcPeerName, awPeer, 64u);
    (void)_snwprintf(awTitle, 96, L"\x52A0\x5165\x300C%ls\x300D", awPeer);
    awTitle[95] = L'\0';
  }
  else (void)lstrcpynW(awTitle, L"\x52A0\x5165\x5DF2\x6709\x8BBE\x5907\x7EC4", 96);

  SetRect(&rcWin, 0, 0, yw__tp_sc(pP, 292), yw__tp_sc(pP, (0 != bHideIp) ? 114 : 168));
  iPad = yw__tp_sc(pP, 16); iCtrlW = rcWin.right - (iPad * 2); iY = yw__tp_sc(pP, 12);
  iBtnW = yw__tp_sc(pP, 72); iBtnH = yw__tp_sc(pP, 28);
  (void)AdjustWindowRectEx(&rcWin, dwStyle, FALSE, dwExStyle);

  pP->hwndJoin = CreateWindowExW(dwExStyle, YW__TP_JOIN_CLS, awTitle, dwStyle, rcP.left,
                                 rcP.top + yw__tp_sc(pP, 40), rcWin.right - rcWin.left,
                                 rcWin.bottom - rcWin.top, pP->hwnd, NULL, pP->hInst, pP);
  if (NULL == pP->hwndJoin) return;
  yw_tray_aux_apply_dwm_chrome(pP->hwndJoin, pP->bDark);

  /* 未预填 IP 时展示 IP 输入行；已知发现设备 IP 时隐藏 IP 输入行 */
  if (0 == bHideIp)
  {
    (void)yw__tp_modal_ctrl(pP, L"STATIC", L"\x5BF9\x65B9 IP \x5730\x5740", 0u, 0u, iPad, iY, iCtrlW, yw__tp_sc(pP, 18), 0);
    iY += yw__tp_sc(pP, 20);
    pP->hwndJoinIp = yw__tp_modal_ctrl(pP, L"EDIT", L"", WS_EX_CLIENTEDGE, WS_TABSTOP | ES_AUTOHSCROLL,
                                       iPad, iY, iCtrlW, yw__tp_sc(pP, 26), 0);
    if (NULL != pP->hwndJoinIp)
    {
      (void)SendMessageW(pP->hwndJoinIp, EM_SETCUEBANNER, TRUE,
                         (LPARAM)L"\x5BF9\x65B9 IP\xFF08\x4F8B\x5982 192.168.1.10\xFF09");
      yw__tp_subclass_edit(pP, pP->hwndJoinIp);
    }
    iY += yw__tp_sc(pP, 34);
  }
  else pP->hwndJoinIp = NULL;

  (void)yw__tp_modal_ctrl(
      pP, L"STATIC",
      (0 != bHideIp) ? L"\x8BF7\x8F93\x5165\x5BF9\x65B9\x663E\x793A\x7684 8 \x4F4D\x914D\x5BF9\x7801"
                     : L"8 \x4F4D\x914D\x5BF9\x7801",
      0u, 0u, iPad, iY, iCtrlW, yw__tp_sc(pP, 18), 0);
  iY += yw__tp_sc(pP, 20);
  pP->hwndJoinCode = yw__tp_modal_ctrl(pP, L"EDIT", L"", WS_EX_CLIENTEDGE, WS_TABSTOP | ES_AUTOHSCROLL,
                                       iPad, iY, iCtrlW, yw__tp_sc(pP, 26), 0);
  if (NULL != pP->hwndJoinCode)
  {
    (void)SendMessageW(pP->hwndJoinCode, EM_SETCUEBANNER, TRUE, (LPARAM)L"8 \x4F4D\x914D\x5BF9\x7801");
    yw__tp_subclass_edit(pP, pP->hwndJoinCode);
  }
  iY += yw__tp_sc(pP, 36);
  (void)yw__tp_modal_ctrl(pP, L"BUTTON", L"\x53D6\x6D88", 0u, WS_TABSTOP | BS_OWNERDRAW,
                          iPad + iCtrlW - iBtnW, iY, iBtnW, iBtnH, (INT_PTR)IDCANCEL);
  (void)yw__tp_modal_ctrl(pP, L"BUTTON", L"\x52A0\x5165", 0u, WS_TABSTOP | BS_OWNERDRAW,
                          iPad + iCtrlW - (iBtnW * 2) - yw__tp_sc(pP, 8), iY, iBtnW, iBtnH, (INT_PTR)IDOK);
  (void)SetForegroundWindow(pP->hwndJoin);
  (void)SetFocus((0 != bHideIp) ? pP->hwndJoinCode : pP->hwndJoinIp);
}

/* ==================== 面板交互事件路由 ==================== */

static void yw__tp_handle_rclick_topo(dm_io yw_tools_panel_t *pP, dm_in POINT pt)
{
  int iIdx = yw_tools_topo_hit_test(&pP->rcTopoCanvas, &pP->stTopo, pt, pP->iDpi);
  char acIdCopy[64];
  HMENU hMenu = NULL;
  POINT ptScr = pt;
  UINT uCmd = 0u;
  if ((iIdx < 0) || ((uint32)iIdx >= pP->stTopo.u32PeerCnt)) return;
  (void)snprintf(acIdCopy, sizeof(acIdCopy), "%s", pP->stTopo.astPeers[iIdx].acId);
  hMenu = CreatePopupMenu();
  if (NULL == hMenu) return;
  if (0 != pP->stTopo.astPeers[iIdx].bIsSelf)
    (void)AppendMenuW(hMenu, MF_STRING, YW__CTX_RECV_DIR, L"\x4FDD\x5B58\x4F4D\x7F6E\x2026");
  else
  {
    if (0 != pP->stTopo.astPeers[iIdx].bOnline)
    {
      (void)AppendMenuW(hMenu, MF_STRING, YW__CTX_SEND_FILES, L"\x53D1\x9001\x6587\x4EF6\x2026");
      (void)AppendMenuW(hMenu, MF_STRING, YW__CTX_SEND_FOLDER, L"\x53D1\x9001\x6587\x4EF6\x5939\x2026");
    }
    if (0 != pP->stTopo.bExpanded)
      (void)AppendMenuW(hMenu, MF_STRING, YW__CTX_FORGET_PEER, L"\x8BF7\x51FA\x8FD9\x4E00\x7EC4");
  }
  (void)ClientToScreen(pP->hwnd, &ptScr);
  uCmd = yw_win_menu_track(pP->hwnd, hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON, ptScr, 0);
  (void)DestroyMenu(hMenu);
  if (YW__CTX_RECV_DIR == uCmd)
  {
    char acDir[YW_SHELL_P2_PATH_MAX];
    if ((0 != yw__tp_pick_folder(pP->hwnd, acDir, sizeof(acDir))) && pP->stOps.pfOnSetShareRecvDir)
      pP->stOps.pfOnSetShareRecvDir(pP->stOps.pvUser, acDir);
  }
  else if (YW__CTX_SEND_FILES == uCmd) yw__tp_choose_and_send_files(pP, acIdCopy);
  else if (YW__CTX_SEND_FOLDER == uCmd) yw__tp_choose_and_send_folders(pP, acIdCopy);
  else if ((YW__CTX_FORGET_PEER == uCmd) && pP->stOps.pfOnForgetPeer &&
           (IDYES == MessageBoxW(pP->hwnd, L"\x786E\x5B9A\x5C06\x8BE5\x8BBE\x5907\x8BF7\x51FA\x8FD9\x4E00\x7EC4\x5417\xFF1F",
                                 L"\x4E00\x82C7\x5DE5\x5177", MB_YESNO | MB_ICONQUESTION)))
    pP->stOps.pfOnForgetPeer(pP->stOps.pvUser, acIdCopy);
}

static void yw__tp_handle_click(dm_io yw_tools_panel_t *pP, dm_in POINT pt)
{
  uint32 i = 0u;
  int bCapOn = (0u != (pP->stState.u8Flags & YW_P2_CFG_FLAG_CAP_ENABLED)) ? 1 : 0;
  int bShareOn = (0u != (pP->stState.u8Flags & YW_P2_CFG_FLAG_SHARE_ENABLED)) ? 1 : 0;

  if (PtInRect(&pP->rcTab0, pt)) { if (pP->stOps.pfSwitchTab) pP->stOps.pfSwitchTab(pP->stOps.pvUser, 0); return; }
  if (pt.y < pP->iBodyTop) return;
  if (PtInRect(&pP->rcCapToggle, pt) && pP->stOps.pfOnSetCapEnabled)
    pP->stOps.pfOnSetCapEnabled(pP->stOps.pvUser, (0 == bCapOn) ? 1 : 0);
  else if ((0 != bCapOn) && PtInRect(&pP->rcCapShot, pt) && pP->stOps.pfOnTriggerCapture)
  { yw_tools_panel_hide(pP); pP->stOps.pfOnTriggerCapture(pP->stOps.pvUser, (uint8)YW_CAP_MODE_SHOT); }
  else if ((0 != bCapOn) && PtInRect(&pP->rcCapLong, pt) && pP->stOps.pfOnTriggerCapture)
  { yw_tools_panel_hide(pP); pP->stOps.pfOnTriggerCapture(pP->stOps.pvUser, (uint8)YW_CAP_MODE_LONG); }
  else if ((0 != bCapOn) && PtInRect(&pP->rcCapHotkey, pt))
  { pP->bRecordingHk = !pP->bRecordingHk; (void)InvalidateRect(pP->hwnd, NULL, FALSE); }
  else if ((0 != bCapOn) && PtInRect(&pP->rcCapDir, pt))
  {
    char acDir[YW_SHELL_P2_PATH_MAX];
    if ((0 != yw__tp_pick_folder(pP->hwnd, acDir, sizeof(acDir))) && pP->stOps.pfOnSetCapDir)
      pP->stOps.pfOnSetCapDir(pP->stOps.pvUser, acDir);
  }
  else if (PtInRect(&pP->rcShareToggle, pt) && pP->stOps.pfOnSetShareEnabled)
    pP->stOps.pfOnSetShareEnabled(pP->stOps.pvUser, (0 == bShareOn) ? 1 : 0);
  else if ((0 != bShareOn) && PtInRect(&pP->rcExpandBtn, pt))
  { pP->stTopo.bExpanded = !pP->stTopo.bExpanded; yw__tp_reposition(pP); (void)InvalidateRect(pP->hwnd, NULL, FALSE); }
  else if ((0 != bShareOn) && PtInRect(&pP->rcRenewCode, pt) && pP->stOps.pfOnRenewCode)
    pP->stOps.pfOnRenewCode(pP->stOps.pvUser);
  else if ((0 != bShareOn) && PtInRect(&pP->rcManualAdd, pt))
    yw__tp_open_join_dialog(pP, "", 47800u, NULL);
  else if ((0 != bShareOn) && PtInRect(&pP->rcSubKm, pt) && pP->stOps.pfOnSetShareOptBool)
    pP->stOps.pfOnSetShareOptBool(pP->stOps.pvUser, (uint8)YW_P2_OPT_SHARE_KM, (0u == (pP->stState.u8Flags & YW_P2_CFG_FLAG_SHARE_KM)) ? 1 : 0);
  else if ((0 != bShareOn) && PtInRect(&pP->rcSubTakeBack, pt) && pP->stOps.pfOnSetShareOptBool)
    pP->stOps.pfOnSetShareOptBool(pP->stOps.pvUser, (uint8)YW_P2_OPT_SHARE_TAKE_BACK, (0u == (pP->stState.u8Flags & YW_P2_CFG_FLAG_SHARE_TAKE_BACK)) ? 1 : 0);
  else if ((0 != bShareOn) && PtInRect(&pP->rcSubEdge, pt) && pP->stOps.pfOnSetShareOptBool)
    pP->stOps.pfOnSetShareOptBool(pP->stOps.pvUser, (uint8)YW_P2_OPT_SHARE_EDGE_GUARD, (0u == (pP->stState.u8Flags & YW_P2_CFG_FLAG_SHARE_EDGE_GUARD)) ? 1 : 0);
  else if (PtInRect(&pP->rcAutostart, pt) && pP->stOps.pfOnSetAutostart)
    pP->stOps.pfOnSetAutostart(pP->stOps.pvUser, (0u == (pP->stState.u8Flags & YW_P2_CFG_FLAG_SYS_AUTOSTART)) ? 1 : 0);
  else if (PtInRect(&pP->rcQuit, pt) && pP->stOps.pfOnQuit) pP->stOps.pfOnQuit(pP->stOps.pvUser);
  else
  {
    if (0 != bShareOn)
    {
      for (i = 0u; i < pP->u32FoundCnt; i++)
        if (PtInRect(&pP->arcFoundJoin[i], pt))
        { yw__tp_open_join_dialog(pP, pP->astFound[i].acIp, pP->astFound[i].u16Port, pP->astFound[i].acName); return; }
    }
    for (i = 0u; i < pP->u32XferCnt; i++)
    {
      if (PtInRect(&pP->arcXferCancel[i], pt))
      {
        if ((uint8)YW_SHARE_XFER_ACTIVE == pP->astXfers[i].u8State)
        {
          pP->astXfers[i].u8CancelRequested = 1u;
          if (pP->stOps.pfOnCancelXfer) pP->stOps.pfOnCancelXfer(pP->stOps.pvUser, pP->astXfers[i].u32XferId);
        }
        else
        {
          uint32 j = 0u;
          for (j = i; (j + 1u) < pP->u32XferCnt; j++) pP->astXfers[j] = pP->astXfers[j + 1u];
          pP->u32XferCnt--;
          yw__tp_reposition(pP); (void)InvalidateRect(pP->hwnd, NULL, FALSE);
        }
        return;
      }
    }
  }
}

static void yw__tp_handle_record_key(dm_io yw_tools_panel_t *pP, dm_in WPARAM wParam)
{
  char acHk[64];
  wchar_t awErr[128] = {0};
  int bCtrl = (0 != (GetKeyState(VK_CONTROL) & 0x8000)) ? 1 : 0;
  int bShift = (0 != (GetKeyState(VK_SHIFT) & 0x8000)) ? 1 : 0;
  int bAlt = (0 != (GetKeyState(VK_MENU) & 0x8000)) ? 1 : 0;

  if (VK_ESCAPE == wParam) { pP->bRecordingHk = 0; (void)InvalidateRect(pP->hwnd, NULL, FALSE); return; }
  if ((VK_CONTROL == wParam) || (VK_SHIFT == wParam) || (VK_MENU == wParam)) return;
  if (0 != yw_win_tools_hotkey_from_vk((UINT)wParam, bCtrl, bShift, bAlt, acHk, sizeof(acHk)))
  {
    pP->bRecordingHk = 0;
    if ((NULL != pP->stOps.pfOnSetCapHotkey) && (0 == pP->stOps.pfOnSetCapHotkey(pP->stOps.pvUser, acHk, awErr, 128u)))
      yw_tools_panel_set_notice(pP, (L'\0' != awErr[0]) ? awErr : L"\x5FEB\x6377\x952E\x51B2\x7A81\xFF0C\x5DF2\x56DE\x6EDA", 1);
    (void)InvalidateRect(pP->hwnd, NULL, FALSE);
  }
}

static LRESULT CALLBACK yw__tp_wnd_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  yw_tools_panel_t *pP = (yw_tools_panel_t *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
  if (WM_NCCREATE == uMsg) { (void)SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW *)lParam)->lpCreateParams); return DefWindowProcW(hwnd, uMsg, wParam, lParam); }
  if (NULL == pP) return DefWindowProcW(hwnd, uMsg, wParam, lParam);
  switch (uMsg)
  {
  case WM_ERASEBKGND: return 1;
  case WM_PAINT: yw__tp_paint(hwnd, pP); return 0;
  case WM_DPICHANGED:
    if (0 != pP->bVisible) { yw__tp_reposition(pP); (void)InvalidateRect(hwnd, NULL, FALSE); }
    return 0;
  case WM_MOUSEWHEEL:
  {
    int iDelta = GET_WHEEL_DELTA_WPARAM(wParam);
    int iStep = yw__tp_sc(pP, 36);
    int iOldY = pP->iScrollY;
    int iMove = 0;
    pP->iWheelAccum += iDelta * iStep;
    iMove = pP->iWheelAccum / 120;
    pP->iWheelAccum -= iMove * 120;
    pP->iScrollY -= iMove;
    yw__tp_clamp_scroll(pP);
    if (pP->iScrollY != iOldY)
    {
      yw__tp_layout(pP);
      (void)InvalidateRect(hwnd, NULL, FALSE);
    }
    return 0;
  }
  case WM_ACTIVATE:
    if ((WA_INACTIVE == LOWORD(wParam)) && (0 == yw__tp_is_pinned(pP)) && (NULL == pP->hwndJoin) && (0 == pP->bRecordingHk))
      yw_tools_panel_hide(pP);
    return 0;
  case WM_DROPFILES:
  {
    HDROP hDrop = (HDROP)wParam;
    POINT pt;
    POINTL ptL;
    const char *pcPeer = NULL;
    (void)DragQueryPoint(hDrop, &pt); (void)ClientToScreen(hwnd, &pt);
    ptL.x = pt.x; ptL.y = pt.y;
    pcPeer = yw__tp_resolve_drop_peer(pP, ptL);
    if (NULL != pcPeer) yw__tp_send_hdrop(pP, hDrop, pcPeer);
    DragFinish(hDrop);
    return 0;
  }
  case WM_LBUTTONDOWN:
  {
    POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    if ((pt.y >= pP->iBodyTop) && (0u != (pP->stState.u8Flags & YW_P2_CFG_FLAG_SHARE_ENABLED)) &&
        PtInRect(&pP->rcTopoCanvas, pt))
    {
      int iHit = yw_tools_topo_hit_test(&pP->rcTopoCanvas, &pP->stTopo, pt, pP->iDpi);
      if (0 != pP->stTopo.bExpanded)
      {
        /* 展开态：任意卡片（包含 bIsSelf 本机卡片）均可拖拽摆位 */
        if (iHit >= 0)
        {
          pP->stTopo.bDragging = 1; pP->stTopo.iDragPeerIdx = iHit;
          yw_tools_topo_drag_update(&pP->rcTopoCanvas, &pP->stTopo, pt, pP->iDpi);
          (void)SetCapture(hwnd); (void)InvalidateRect(hwnd, NULL, FALSE);
        }
      }
      else if ((iHit >= 0) && (0 == pP->stTopo.astPeers[iHit].bIsSelf) && (0 != pP->stTopo.astPeers[iHit].bOnline))
      {
        if (0 == strcmp(pP->stTopo.acPinnedPeerId, pP->stTopo.astPeers[iHit].acId))
          pP->stTopo.acPinnedPeerId[0] = '\0';
        else
          (void)snprintf(pP->stTopo.acPinnedPeerId, sizeof(pP->stTopo.acPinnedPeerId), "%s", pP->stTopo.astPeers[iHit].acId);
        yw__tp_reposition(pP); (void)InvalidateRect(hwnd, NULL, FALSE);
      }
      else if ('\0' != pP->stTopo.acPinnedPeerId[0])
      { pP->stTopo.acPinnedPeerId[0] = '\0'; yw__tp_reposition(pP); (void)InvalidateRect(hwnd, NULL, FALSE); }
    }
    return 0;
  }
  case WM_MOUSEMOVE:
    if (0 != pP->stTopo.bDragging)
    {
      POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
      yw_tools_topo_drag_update(&pP->rcTopoCanvas, &pP->stTopo, pt, pP->iDpi);
      (void)InvalidateRect(hwnd, NULL, FALSE);
      return 0;
    }
    break;
  case WM_LBUTTONUP:
  {
    POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    if (0 != pP->stTopo.bDragging)
    {
      char acId[40]; int32 iGx = 0, iGy = 0;
      int iDragIdx = pP->stTopo.iDragPeerIdx;
      int bOk = yw_tools_topo_drag_commit(&pP->stTopo, acId, sizeof(acId), &iGx, &iGy);
      pP->stTopo.bDragging = 0; pP->stTopo.iDragPeerIdx = -1;
      (void)ReleaseCapture();
      if (0 != bOk)
      {
        if ((iDragIdx >= 0) && ((uint32)iDragIdx < pP->stTopo.u32PeerCnt))
        { pP->stTopo.astPeers[iDragIdx].i32Gx = iGx; pP->stTopo.astPeers[iDragIdx].i32Gy = iGy; }
        if (pP->stOps.pfOnMovePeer) pP->stOps.pfOnMovePeer(pP->stOps.pvUser, acId, iGx, iGy);
      }
      (void)InvalidateRect(hwnd, NULL, FALSE);
      return 0;
    }
    yw__tp_handle_click(pP, pt);
    return 0;
  }
  case WM_RBUTTONUP:
  {
    POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    if ((pt.y >= pP->iBodyTop) && (0u != (pP->stState.u8Flags & YW_P2_CFG_FLAG_SHARE_ENABLED)) &&
        PtInRect(&pP->rcTopoCanvas, pt))
    { yw__tp_handle_rclick_topo(pP, pt); return 0; }
    break;
  }
  case WM_KEYDOWN:
    if (0 != pP->bRecordingHk) { yw__tp_handle_record_key(pP, wParam); return 0; }
    if (VK_ESCAPE == wParam) { pP->stTopo.acPinnedPeerId[0] = '\0'; yw_tools_panel_hide(pP); return 0; }
    if (('V' == wParam) && (0 != (GetKeyState(VK_CONTROL) & 0x8000)) && (0 != yw__tp_is_pinned(pP)))
    {
      if (IsClipboardFormatAvailable(CF_HDROP) && OpenClipboard(hwnd))
      {
        HDROP hDrop = (HDROP)GetClipboardData(CF_HDROP);
        if (NULL != hDrop) yw__tp_send_hdrop(pP, hDrop, pP->stTopo.acPinnedPeerId);
        (void)CloseClipboard();
      }
      return 0;
    }
    break;
  default: break;
  }
  return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

/* ==================== 公开接口 ==================== */

yw_tools_panel_t *yw_tools_panel_create(dm_in HINSTANCE hInst, dm_in HWND hwndOwner,
                                        dm_in const yw_tools_panel_ops_st *pstOps)
{
  yw_tools_panel_t *pP = (yw_tools_panel_t *)calloc(1u, sizeof(*pP));
  WNDCLASSEXW stWc;
  if (NULL == pP) return NULL;
  pP->hInst = hInst; pP->hwndOwner = hwndOwner;
  if (NULL != pstOps) pP->stOps = *pstOps;
  pP->bDark = (0 == yw_win_is_apps_light()) ? 1 : 0;
  pP->iDpi = 96;
  yw_tools_topo_init(&pP->stTopo);
  (void)snprintf(pP->stState.acCapHotkey, sizeof(pP->stState.acCapHotkey), "shift+ctrl+a");

  memset(&stWc, 0, sizeof(stWc));
  stWc.cbSize = sizeof(stWc); stWc.hInstance = hInst; stWc.hCursor = LoadCursorW(NULL, IDC_ARROW);
  stWc.lpfnWndProc = yw__tp_wnd_proc; stWc.lpszClassName = YW__TP_WND_CLS; (void)RegisterClassExW(&stWc);
  stWc.lpfnWndProc = yw__tp_ask_proc; stWc.lpszClassName = YW__TP_ASK_CLS; (void)RegisterClassExW(&stWc);
  stWc.lpfnWndProc = yw__tp_join_proc; stWc.lpszClassName = YW__TP_JOIN_CLS; (void)RegisterClassExW(&stWc);

  pP->hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, YW__TP_WND_CLS, L"\x4E00\x82C7\x5DE5\x5177",
                             WS_POPUP | WS_BORDER, 0, 0, YW__TP_WIDTH_DIP, 320, hwndOwner, NULL, hInst, pP);
  if (NULL == pP->hwnd) { free(pP); return NULL; }
  yw_tray_aux_apply_dwm_chrome(pP->hwnd, pP->bDark);
  DragAcceptFiles(pP->hwnd, TRUE);
  pP->pstDrop = (yw_tp_drop_target_st *)calloc(1u, sizeof(*pP->pstDrop));
  if (NULL != pP->pstDrop)
  {
    pP->pstDrop->stVtblHost.lpVtbl = &g_stDropVtbl; pP->pstDrop->lRef = 1; pP->pstDrop->pP = pP;
    (void)RegisterDragDrop(pP->hwnd, &pP->pstDrop->stVtblHost);
  }
  return pP;
}

void yw_tools_panel_destroy(dm_io yw_tools_panel_t *pP)
{
  if (NULL == pP) return;
  yw__tp_join_close(pP);
  if (pP->hwndAsk) { (void)DestroyWindow(pP->hwndAsk); pP->hwndAsk = NULL; }
  if (pP->hwnd) { (void)RevokeDragDrop(pP->hwnd); (void)DestroyWindow(pP->hwnd); pP->hwnd = NULL; }
  if (pP->pstDrop) { IDropTarget_Release(&pP->pstDrop->stVtblHost); pP->pstDrop = NULL; }
  yw__tp_modal_free_gdi(pP);
  free(pP);
}

static void yw__tp_panel_show(dm_io yw_tools_panel_t *pP)
{
  if ((NULL == pP) || (NULL == pP->hwnd)) return;
  pP->bDark = (0 == yw_win_is_apps_light()) ? 1 : 0;
  pP->iScrollY = 0;
  pP->iWheelAccum = 0;
  yw_tray_aux_apply_dwm_chrome(pP->hwnd, pP->bDark);
  yw__tp_reposition(pP);
  (void)ShowWindow(pP->hwnd, SW_SHOW); (void)SetForegroundWindow(pP->hwnd);
  pP->bVisible = 1; (void)InvalidateRect(pP->hwnd, NULL, FALSE);
}

void yw_tools_panel_show_at(dm_io yw_tools_panel_t *pP, dm_in POINT ptAnchor)
{
  if ((NULL == pP) || (NULL == pP->hwnd)) return;
  pP->ptAnchor = ptAnchor; pP->bHasAnchor = 1;
  yw__tp_panel_show(pP);
}

void yw_tools_panel_hide(dm_io yw_tools_panel_t *pP)
{
  if ((NULL == pP) || (NULL == pP->hwnd)) return;
  pP->bRecordingHk = 0; pP->bVisible = 0;
  (void)ShowWindow(pP->hwnd, SW_HIDE);
}

int yw_tools_panel_is_visible(dm_in const yw_tools_panel_t *pP)
{ return ((NULL != pP) && (0 != pP->bVisible)) ? 1 : 0; }

void yw_tools_panel_update_state(dm_io yw_tools_panel_t *pP, dm_in const yw_shell_p2_state_st *pstState,
                                 dm_in const char *pcSnapJson)
{
  if (NULL == pP) return;
  if (NULL != pstState) pP->stState = *pstState;
  if (NULL != pcSnapJson)
  {
    yw_tools_topo_parse_snapshot(&pP->stTopo, pcSnapJson);
    (void)yw_tools_topo_prune_found(&pP->stTopo, pP->astFound, &pP->u32FoundCnt);
  }
  if (0 != pP->bVisible) { yw__tp_reposition(pP); (void)InvalidateRect(pP->hwnd, NULL, FALSE); }
}

void yw_tools_panel_add_found(dm_io yw_tools_panel_t *pP, dm_in const yw_shell_share_ev_st *pstEv)
{
  uint32 i = 0u;
  if ((NULL == pP) || (NULL == pstEv) || ('\0' == pstEv->acPeerId[0])) return;
  for (i = 0u; i < pP->stTopo.u32PeerCnt; i++)
    if (0 == strcmp(pP->stTopo.astPeers[i].acId, pstEv->acPeerId)) return;
  for (i = 0u; i < pP->u32FoundCnt; i++)
    if (0 == strcmp(pP->astFound[i].acId, pstEv->acPeerId))
    {
      (void)snprintf(pP->astFound[i].acIp, sizeof(pP->astFound[i].acIp), "%s", pstEv->acIp);
      pP->astFound[i].u16Port = pstEv->u16Port;
      return;
    }
  if (pP->u32FoundCnt < YW_TOOLS_FOUND_MAX)
  {
    yw_tools_found_st *pF = &pP->astFound[pP->u32FoundCnt++];
    memset(pF, 0, sizeof(*pF));
    (void)snprintf(pF->acId, sizeof(pF->acId), "%s", pstEv->acPeerId);
    (void)snprintf(pF->acName, sizeof(pF->acName), "%s", pstEv->acPeerName);
    (void)snprintf(pF->acIp, sizeof(pF->acIp), "%s", pstEv->acIp);
    pF->u16Port = pstEv->u16Port;
  }
  if (0 != pP->bVisible) { yw__tp_reposition(pP); (void)InvalidateRect(pP->hwnd, NULL, FALSE); }
}

void yw_tools_panel_update_xfer(dm_io yw_tools_panel_t *pP, dm_in const yw_shell_share_xfer_ev_st *pstXfer)
{
  uint32 i = 0u;
  int iSlot = -1;
  if ((NULL == pP) || (NULL == pstXfer)) return;
  for (i = 0u; i < pP->u32XferCnt; i++)
    if (pP->astXfers[i].u32XferId == pstXfer->u32XferId) { iSlot = (int)i; break; }
  /* 新任务插队首并保留最近 6 条（含已完成/已取消/失败） */
  if (iSlot < 0)
  {
    uint32 uKeep = (pP->u32XferCnt >= YW_TOOLS_XFER_MAX) ? (YW_TOOLS_XFER_MAX - 1u) : pP->u32XferCnt;
    for (i = uKeep; i > 0u; i--) pP->astXfers[i] = pP->astXfers[i - 1u];
    memset(&pP->astXfers[0], 0, sizeof(pP->astXfers[0]));
    pP->u32XferCnt = uKeep + 1u;
    iSlot = 0;
  }
  {
    yw_tools_xfer_st *pX = &pP->astXfers[iSlot];
    pX->u32XferId = pstXfer->u32XferId; pX->u8IsSend = pstXfer->u8IsSend;
    pX->u8State = pstXfer->u8State; pX->u64DoneBytes = pstXfer->u64DoneBytes;
    pX->u64TotalBytes = pstXfer->u64TotalBytes; pX->i32ErrCode = pstXfer->i32ErrCode;
    (void)snprintf(pX->acPeerId, sizeof(pX->acPeerId), "%s", pstXfer->acPeerId);
    (void)snprintf(pX->acTitle, sizeof(pX->acTitle), "%s", pstXfer->acTitle);
  }
  if (0 != pP->bVisible) { yw__tp_reposition(pP); (void)InvalidateRect(pP->hwnd, NULL, FALSE); }
}

void yw_tools_panel_set_notice(dm_io yw_tools_panel_t *pP, dm_in const wchar_t *pwMsg, dm_in int bIsError)
{
  if (NULL == pP) return;
  pP->bNoticeErr = bIsError;
  (void)lstrcpynW(pP->awNotice, (NULL != pwMsg) ? pwMsg : L"", 160);
  if (0 != pP->bVisible) { yw__tp_reposition(pP); (void)InvalidateRect(pP->hwnd, NULL, FALSE); }
}

void yw_tools_panel_show_ask(dm_io yw_tools_panel_t *pP, dm_in const char *pcPeerId,
                             dm_in const char *pcPeerName, dm_in const char *pcCode)
{
  RECT rcWork;
  wchar_t awName[72], awCode[24];
  int iW = 0, iH = 0;
  if ((NULL == pP) || (NULL == pcPeerId)) return;
  yw_tools_panel_cancel_ask(pP, NULL);
  pP->bDark = (0 == yw_win_is_apps_light()) ? 1 : 0;
  if (pP->hwnd) pP->iDpi = (int)yw_win_dpi_u32(pP->hwnd);
  yw__tp_modal_sync_gdi(pP);

  (void)snprintf(pP->acAskPeerId, sizeof(pP->acAskPeerId), "%s", pcPeerId);
  (void)yw_win_utf8_to_wide(pcPeerName, awName, 72u); (void)yw_win_utf8_to_wide(pcCode, awCode, 24u);
  (void)_snwprintf(pP->awAskTitle, 128, L"\x300C%ls\x300D\x8BF7\x6C42\x52A0\x5165\x8FD9\x4E00\x7EC4",
                   (L'\0' != awName[0]) ? awName : L"\x65B0\x8BBE\x5907");
  pP->awAskTitle[127] = L'\0';
  (void)_snwprintf(pP->awAskCode, 64, L"\x6821\x9A8C\x7801: %ls", (L'\0' != awCode[0]) ? awCode : L"----");
  pP->awAskCode[63] = L'\0';

  (void)SystemParametersInfoW(SPI_GETWORKAREA, 0u, &rcWork, 0u);
  iW = yw__tp_sc(pP, 304); iH = yw__tp_sc(pP, 122);
  pP->hwndAsk = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, YW__TP_ASK_CLS,
                                L"\x8BBE\x5907\x5165\x7EC4\x786E\x8BA4", WS_POPUP | WS_BORDER | WS_VISIBLE,
                                rcWork.right - iW - yw__tp_sc(pP, 14), rcWork.bottom - iH - yw__tp_sc(pP, 14),
                                iW, iH, pP->hwndOwner, NULL, pP->hInst, pP);
  if (pP->hwndAsk) yw_tray_aux_apply_dwm_chrome(pP->hwndAsk, pP->bDark);
}

void yw_tools_panel_cancel_ask(dm_io yw_tools_panel_t *pP, dm_in const char *pcPeerId)
{
  if (NULL == pP) return;
  if ((NULL != pcPeerId) && ('\0' != pcPeerId[0]) && (0 != strcmp(pP->acAskPeerId, pcPeerId))) return;
  if (pP->hwndAsk) { (void)DestroyWindow(pP->hwndAsk); pP->hwndAsk = NULL; }
  pP->acAskPeerId[0] = '\0';
}

void yw_tools_panel_refresh_theme(dm_io yw_tools_panel_t *pP)
{
  if (NULL == pP) return;
  pP->bDark = (0 == yw_win_is_apps_light()) ? 1 : 0;
  yw__tp_modal_sync_gdi(pP);
  if (pP->hwnd)
  {
    yw_tray_aux_apply_dwm_chrome(pP->hwnd, pP->bDark);
    if (0 != pP->bVisible) (void)InvalidateRect(pP->hwnd, NULL, FALSE);
  }
  if (pP->hwndAsk) { yw_tray_aux_apply_dwm_chrome(pP->hwndAsk, pP->bDark); (void)InvalidateRect(pP->hwndAsk, NULL, TRUE); }
  if (pP->hwndJoin) { yw_tray_aux_apply_dwm_chrome(pP->hwndJoin, pP->bDark); (void)InvalidateRect(pP->hwndJoin, NULL, TRUE); }
}
