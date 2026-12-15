/**
 ******************************************************************************
 * @file    yw_tsf_langbar.c
 * @brief   Windows 11 原生语言栏输入模式按钮（ITfLangBarItemButton + ITfSource）实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_tsf_langbar.h"

#include <olectl.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define YW__LB_CONTAINER(ptr, type, member) ((type *)((char *)(ptr) - offsetof(type, member)))
#define YW__LB_MAX_SINKS 8u
#define YW__LB_SINK_COOKIE_BASE 0x59574C42u

/* Windows 标准 GUID_LBI_INPUTMODE: {2C77A81E-41CC-4178-A3A7-5F8A987568E6} */
static const GUID YW__GUID_LBI_INPUTMODE = {
    0x2c77a81eu, 0x41ccu, 0x4178u, {0xa3u, 0xa7u, 0x5fu, 0x8au, 0x98u, 0x75u, 0x68u, 0xe6u}};

struct yw_tsf_langbar
{
  ITfLangBarItemButton stBtn;
  ITfSource stSrc;
  LONG lRef;
  ITfLangBarItemSink *apSinks[YW__LB_MAX_SINKS];
  yw_tsf_langbar_toggle_cb pfOnToggle;
  void *pvUser;
  uint8 u8Lang;
  int bAttached;
};

static HICON yw__lb_create_glyph_icon(dm_in uint8 u8Lang)
{
  int iSz = GetSystemMetrics(SM_CXSMICON);
  BITMAPINFO stBi;
  void *pvBits = NULL;
  HDC hScreen = NULL;
  HDC hMem = NULL;
  HBITMAP hColor = NULL;
  HBITMAP hMask = NULL;
  HFONT hFont = NULL;
  uint8 *pu8Mask = NULL;
  ICONINFO stIi;
  HICON hIcon = NULL;
  int bLight = yw_win_is_taskbar_light();
  const wchar_t *pwCh = (YW_WIN_LANG_EN == u8Lang) ? L"\x82F1" : L"\x4E2D";
  size_t uMaskStride = 0u;

  if (iSz < 16)
  {
    iSz = 16;
  }
  memset(&stBi, 0, sizeof(stBi));
  stBi.bmiHeader.biSize = (DWORD)sizeof(BITMAPINFOHEADER);
  stBi.bmiHeader.biWidth = iSz;
  stBi.bmiHeader.biHeight = -iSz;
  stBi.bmiHeader.biPlanes = 1u;
  stBi.bmiHeader.biBitCount = 32u;
  stBi.bmiHeader.biCompression = BI_RGB;

  uMaskStride = (size_t)(((iSz + 15) / 16) * 2);
  pu8Mask = (uint8 *)calloc((size_t)iSz, uMaskStride);
  hScreen = GetDC(NULL);
  if ((NULL == hScreen) || (NULL == pu8Mask))
  {
    if (NULL != hScreen)
    {
      (void)ReleaseDC(NULL, hScreen);
    }
    free(pu8Mask);
    return NULL;
  }
  hMem = CreateCompatibleDC(hScreen);
  hColor = CreateDIBSection(hScreen, &stBi, DIB_RGB_COLORS, &pvBits, NULL, 0u);
  hMask = CreateBitmap(iSz, iSz, 1u, 1u, pu8Mask);
  (void)ReleaseDC(NULL, hScreen);
  free(pu8Mask);

  if ((NULL == hMem) || (NULL == hColor) || (NULL == hMask) || (NULL == pvBits))
  {
    if (NULL != hMask)
    {
      (void)DeleteObject(hMask);
    }
    if (NULL != hColor)
    {
      (void)DeleteObject(hColor);
    }
    if (NULL != hMem)
    {
      (void)DeleteDC(hMem);
    }
    return NULL;
  }

  memset(pvBits, 0, (size_t)iSz * (size_t)iSz * 4u);
  hFont = CreateFontW(-(iSz - 2), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                      OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                      DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
  {
    RECT rc = {0, 0, iSz, iSz};
    HGDIOBJ hOldBmp = SelectObject(hMem, hColor);
    HGDIOBJ hOldFont = SelectObject(hMem, hFont);
    (void)SetBkMode(hMem, TRANSPARENT);
    /* 先以纯白绘于黑底取得清晰抗锯齿字形亮度，再映射至目标色与透明背景 */
    (void)SetTextColor(hMem, RGB(255, 255, 255));
    (void)DrawTextW(hMem, pwCh, 1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    (void)SelectObject(hMem, hOldFont);
    (void)SelectObject(hMem, hOldBmp);
  }
  {
    uint8 *pu8Px = (uint8 *)pvBits;
    uint8 u8FgR = (0 != bLight) ? 0x1Au : 0xFFu;
    uint8 u8FgG = (0 != bLight) ? 0x1Au : 0xFFu;
    uint8 u8FgB = (0 != bLight) ? 0x1Au : 0xFFu;
    size_t uCnt = (size_t)iSz * (size_t)iSz;
    size_t uI = 0u;
    for (uI = 0u; uI < uCnt; uI++)
    {
      uint8 *p = pu8Px + uI * 4u;
      uint8 u8A = p[1]; /* G 通道即为白字抗锯齿覆盖度 */
      p[0] = (uint8)(((uint32)u8FgB * (uint32)u8A) / 255u);
      p[1] = (uint8)(((uint32)u8FgG * (uint32)u8A) / 255u);
      p[2] = (uint8)(((uint32)u8FgR * (uint32)u8A) / 255u);
      p[3] = u8A;
    }
  }

  memset(&stIi, 0, sizeof(stIi));
  stIi.fIcon = TRUE;
  stIi.hbmMask = hMask;
  stIi.hbmColor = hColor;
  hIcon = CreateIconIndirect(&stIi);

  if (NULL != hFont)
  {
    (void)DeleteObject(hFont);
  }
  (void)DeleteObject(hMask);
  (void)DeleteObject(hColor);
  (void)DeleteDC(hMem);
  return hIcon;
}

static HRESULT yw__lb_qi_impl(dm_io yw_tsf_langbar_t *pstBar, dm_in REFIID riid, dm_out void **ppv)
{
  if (NULL == ppv)
  {
    return E_INVALIDARG;
  }
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_ITfLangBarItem) ||
      IsEqualIID(riid, &IID_ITfLangBarItemButton))
  {
    *ppv = &pstBar->stBtn;
  }
  else if (IsEqualIID(riid, &IID_ITfSource))
  {
    *ppv = &pstBar->stSrc;
  }
  else
  {
    *ppv = NULL;
    return E_NOINTERFACE;
  }
  (void)InterlockedIncrement(&pstBar->lRef);
  return S_OK;
}

static ULONG yw__lb_addref_impl(dm_io yw_tsf_langbar_t *pstBar)
{
  return (ULONG)InterlockedIncrement(&pstBar->lRef);
}

static ULONG yw__lb_release_impl(dm_io yw_tsf_langbar_t *pstBar)
{
  LONG lVal = InterlockedDecrement(&pstBar->lRef);
  if (0 == lVal)
  {
    size_t uI = 0u;
    for (uI = 0u; uI < YW__LB_MAX_SINKS; uI++)
    {
      if (NULL != pstBar->apSinks[uI])
      {
        (void)ITfLangBarItemSink_Release(pstBar->apSinks[uI]);
        pstBar->apSinks[uI] = NULL;
      }
    }
    free(pstBar);
    (void)InterlockedDecrement(&g_lTsfDllRef);
  }
  return (ULONG)lVal;
}

static HRESULT STDMETHODCALLTYPE yw__lb_btn_qi(ITfLangBarItemButton *pThis, REFIID riid, void **ppv)
{
  return yw__lb_qi_impl(YW__LB_CONTAINER(pThis, yw_tsf_langbar_t, stBtn), riid, ppv);
}

static ULONG STDMETHODCALLTYPE yw__lb_btn_addref(ITfLangBarItemButton *pThis)
{
  return yw__lb_addref_impl(YW__LB_CONTAINER(pThis, yw_tsf_langbar_t, stBtn));
}

static ULONG STDMETHODCALLTYPE yw__lb_btn_release(ITfLangBarItemButton *pThis)
{
  return yw__lb_release_impl(YW__LB_CONTAINER(pThis, yw_tsf_langbar_t, stBtn));
}

static HRESULT STDMETHODCALLTYPE yw__lb_get_info(ITfLangBarItemButton *pThis,
                                                 TF_LANGBARITEMINFO *pInfo)
{
  (void)pThis;
  if (NULL == pInfo)
  {
    return E_INVALIDARG;
  }
  memset(pInfo, 0, sizeof(*pInfo));
  pInfo->clsidService = YW_CLSID_TEXT_SERVICE;
  pInfo->guidItem = YW__GUID_LBI_INPUTMODE;
  pInfo->dwStyle = TF_LBI_STYLE_BTN_BUTTON | TF_LBI_STYLE_SHOWNINTRAY;
  pInfo->ulSort = 0u;
  (void)lstrcpynW(pInfo->szDescription, L"\x4E00\x82C7\x4E2D/\x82F1\x5207\x6362",
                  TF_LBI_DESC_MAXLEN);
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE yw__lb_get_status(ITfLangBarItemButton *pThis, DWORD *pdwStatus)
{
  (void)pThis;
  if (NULL == pdwStatus)
  {
    return E_INVALIDARG;
  }
  *pdwStatus = 0u;
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE yw__lb_show(ITfLangBarItemButton *pThis, BOOL fShow)
{
  (void)pThis;
  (void)fShow;
  return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE yw__lb_get_tooltip(ITfLangBarItemButton *pThis, BSTR *pbstrToolTip)
{
  yw_tsf_langbar_t *pstBar = YW__LB_CONTAINER(pThis, yw_tsf_langbar_t, stBtn);
  const wchar_t *pwTip = (YW_WIN_LANG_EN == pstBar->u8Lang)
                             ? L"\x4E00\x82C7\x8F93\x5165\x6CD5\xFF1A\x82F1\x6587"
                             : L"\x4E00\x82C7\x8F93\x5165\x6CD5\xFF1A\x4E2D\x6587";

  if (NULL == pbstrToolTip)
  {
    return E_INVALIDARG;
  }
  *pbstrToolTip = SysAllocString(pwTip);
  return (NULL != *pbstrToolTip) ? S_OK : E_OUTOFMEMORY;
}

static HRESULT STDMETHODCALLTYPE yw__lb_on_click(ITfLangBarItemButton *pThis, TfLBIClick click,
                                                 POINT pt, const RECT *prcArea)
{
  yw_tsf_langbar_t *pstBar = YW__LB_CONTAINER(pThis, yw_tsf_langbar_t, stBtn);

  (void)pt;
  (void)prcArea;
  if ((TF_LBI_CLK_LEFT == click) && (NULL != pstBar->pfOnToggle))
  {
    pstBar->pfOnToggle(pstBar->pvUser);
  }
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE yw__lb_init_menu(ITfLangBarItemButton *pThis, ITfMenu *pMenu)
{
  (void)pThis;
  (void)pMenu;
  return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE yw__lb_on_menu_select(ITfLangBarItemButton *pThis, UINT wID)
{
  (void)pThis;
  (void)wID;
  return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE yw__lb_get_icon(ITfLangBarItemButton *pThis, HICON *phIcon)
{
  yw_tsf_langbar_t *pstBar = YW__LB_CONTAINER(pThis, yw_tsf_langbar_t, stBtn);

  if (NULL == phIcon)
  {
    return E_INVALIDARG;
  }
  *phIcon = yw__lb_create_glyph_icon(pstBar->u8Lang);
  return (NULL != *phIcon) ? S_OK : E_FAIL;
}

static HRESULT STDMETHODCALLTYPE yw__lb_get_text(ITfLangBarItemButton *pThis, BSTR *pbstrText)
{
  yw_tsf_langbar_t *pstBar = YW__LB_CONTAINER(pThis, yw_tsf_langbar_t, stBtn);

  if (NULL == pbstrText)
  {
    return E_INVALIDARG;
  }
  *pbstrText = SysAllocString((YW_WIN_LANG_EN == pstBar->u8Lang) ? L"\x82F1" : L"\x4E2D");
  return (NULL != *pbstrText) ? S_OK : E_OUTOFMEMORY;
}

static CONST_VTBL ITfLangBarItemButtonVtbl g_stLbBtnVtbl = {
    yw__lb_btn_qi,  yw__lb_btn_addref,  yw__lb_btn_release,     yw__lb_get_info,
    yw__lb_get_status, yw__lb_show,     yw__lb_get_tooltip,     yw__lb_on_click,
    yw__lb_init_menu,  yw__lb_on_menu_select, yw__lb_get_icon,  yw__lb_get_text,
};

static HRESULT STDMETHODCALLTYPE yw__lb_src_qi(ITfSource *pThis, REFIID riid, void **ppv)
{
  return yw__lb_qi_impl(YW__LB_CONTAINER(pThis, yw_tsf_langbar_t, stSrc), riid, ppv);
}

static ULONG STDMETHODCALLTYPE yw__lb_src_addref(ITfSource *pThis)
{
  return yw__lb_addref_impl(YW__LB_CONTAINER(pThis, yw_tsf_langbar_t, stSrc));
}

static ULONG STDMETHODCALLTYPE yw__lb_src_release(ITfSource *pThis)
{
  return yw__lb_release_impl(YW__LB_CONTAINER(pThis, yw_tsf_langbar_t, stSrc));
}

static HRESULT STDMETHODCALLTYPE yw__lb_advise(ITfSource *pThis, REFIID riid, IUnknown *punk,
                                               DWORD *pdwCookie)
{
  yw_tsf_langbar_t *pstBar = YW__LB_CONTAINER(pThis, yw_tsf_langbar_t, stSrc);
  size_t uSlot = 0u;

  if ((NULL == punk) || (NULL == pdwCookie))
  {
    return E_INVALIDARG;
  }
  if (!IsEqualIID(riid, &IID_ITfLangBarItemSink))
  {
    return CONNECT_E_CANNOTCONNECT;
  }
  for (uSlot = 0u; uSlot < YW__LB_MAX_SINKS; uSlot++)
  {
    if (NULL == pstBar->apSinks[uSlot])
    {
      break;
    }
  }
  if (uSlot >= YW__LB_MAX_SINKS)
  {
    return CONNECT_E_ADVISELIMIT;
  }
  if (FAILED(IUnknown_QueryInterface(punk, &IID_ITfLangBarItemSink,
                                     (void **)&pstBar->apSinks[uSlot])))
  {
    pstBar->apSinks[uSlot] = NULL;
    return E_NOINTERFACE;
  }
  *pdwCookie = (DWORD)(YW__LB_SINK_COOKIE_BASE + uSlot);
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE yw__lb_unadvise(ITfSource *pThis, DWORD dwCookie)
{
  yw_tsf_langbar_t *pstBar = YW__LB_CONTAINER(pThis, yw_tsf_langbar_t, stSrc);
  size_t uSlot = 0u;

  if (dwCookie < YW__LB_SINK_COOKIE_BASE)
  {
    return CONNECT_E_NOCONNECTION;
  }
  uSlot = (size_t)(dwCookie - YW__LB_SINK_COOKIE_BASE);
  if ((uSlot >= YW__LB_MAX_SINKS) || (NULL == pstBar->apSinks[uSlot]))
  {
    return CONNECT_E_NOCONNECTION;
  }
  (void)ITfLangBarItemSink_Release(pstBar->apSinks[uSlot]);
  pstBar->apSinks[uSlot] = NULL;
  return S_OK;
}

static CONST_VTBL ITfSourceVtbl g_stLbSrcVtbl = {
    yw__lb_src_qi, yw__lb_src_addref, yw__lb_src_release, yw__lb_advise, yw__lb_unadvise,
};

yw_tsf_langbar_t *yw_tsf_langbar_attach(dm_in ITfThreadMgr *pThreadMgr, dm_in uint8 u8InitLang,
                                        dm_in yw_tsf_langbar_toggle_cb pfOnToggle,
                                        dm_io void *pvUser)
{
  ITfLangBarItemMgr *pMgr = NULL;
  yw_tsf_langbar_t *pstBar = NULL;

  if (NULL == pThreadMgr)
  {
    return NULL;
  }
  if (FAILED(ITfThreadMgr_QueryInterface(pThreadMgr, &IID_ITfLangBarItemMgr, (void **)&pMgr)) ||
      (NULL == pMgr))
  {
    return NULL;
  }
  pstBar = (yw_tsf_langbar_t *)calloc(1u, sizeof(*pstBar));
  if (NULL == pstBar)
  {
    (void)ITfLangBarItemMgr_Release(pMgr);
    return NULL;
  }
  pstBar->stBtn.lpVtbl = &g_stLbBtnVtbl;
  pstBar->stSrc.lpVtbl = &g_stLbSrcVtbl;
  pstBar->lRef = 1;
  pstBar->u8Lang = (0u != u8InitLang) ? u8InitLang : YW_WIN_LANG_ZH;
  pstBar->pfOnToggle = pfOnToggle;
  pstBar->pvUser = pvUser;
  (void)InterlockedIncrement(&g_lTsfDllRef);

  if (SUCCEEDED(ITfLangBarItemMgr_AddItem(pMgr, (ITfLangBarItem *)&pstBar->stBtn)))
  {
    pstBar->bAttached = 1;
  }
  else
  {
    (void)yw__lb_release_impl(pstBar);
    pstBar = NULL;
  }
  (void)ITfLangBarItemMgr_Release(pMgr);
  return pstBar;
}

void yw_tsf_langbar_set_lang(dm_io yw_tsf_langbar_t *pstBar, dm_in uint8 u8Lang)
{
  size_t uI = 0u;

  if ((NULL == pstBar) || (0u == u8Lang))
  {
    return;
  }
  pstBar->u8Lang = u8Lang;
  for (uI = 0u; uI < YW__LB_MAX_SINKS; uI++)
  {
    ITfLangBarItemSink *pSink = pstBar->apSinks[uI];
    if (NULL != pSink)
    {
      (void)ITfLangBarItemSink_AddRef(pSink);
      (void)ITfLangBarItemSink_OnUpdate(pSink, TF_LBI_ICON | TF_LBI_TEXT | TF_LBI_STATUS);
      (void)ITfLangBarItemSink_Release(pSink);
    }
  }
  return;
}

void yw_tsf_langbar_detach(dm_io yw_tsf_langbar_t *pstBar, dm_in ITfThreadMgr *pThreadMgr)
{
  if (NULL == pstBar)
  {
    return;
  }
  pstBar->pfOnToggle = NULL;
  pstBar->pvUser = NULL;
  if ((0 != pstBar->bAttached) && (NULL != pThreadMgr))
  {
    ITfLangBarItemMgr *pMgr = NULL;
    if (SUCCEEDED(ITfThreadMgr_QueryInterface(pThreadMgr, &IID_ITfLangBarItemMgr, (void **)&pMgr)) &&
        (NULL != pMgr))
    {
      (void)ITfLangBarItemMgr_RemoveItem(pMgr, (ITfLangBarItem *)&pstBar->stBtn);
      (void)ITfLangBarItemMgr_Release(pMgr);
    }
    pstBar->bAttached = 0;
  }
  (void)yw__lb_release_impl(pstBar);
  return;
}
