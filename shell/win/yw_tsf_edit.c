/**
 ******************************************************************************
 * @file    yw_tsf_edit.c
 * @brief   TSF 原生编辑会话 (ITfEditSession) 与预编辑下划线显示属性提供者。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_tsf_internal.h"

#include <oleauto.h>
#include <stdlib.h>
#include <string.h>

/* {A7B3C5E1-2D49-4F81-9E63-5C1A8D7B2E40} 预编辑下划线显示属性 GUID */
const GUID g_stYwGuidDispAttrInput = {
    0xa7b3c5e1u, 0x2d49u, 0x4f81u, {0x9eu, 0x63u, 0x5cu, 0x1au, 0x8du, 0x7bu, 0x2eu, 0x40u}};

#ifndef TS_E_SYNCHRONOUS
#define TS_E_SYNCHRONOUS ((HRESULT)0x80040208L)
#endif

typedef struct yw_edit_session
{
  ITfEditSession stIf;
  LONG lRef;
  yw_tsf_svc_st *pstSvc;
  ITfContext *pCtx;
  ITfComposition *pOwnedComp;
  yw_edit_kind_et eKind;
  wchar_t *pwCommit;
  wchar_t awPreedit[256];
} yw_edit_session_st;

/* ==================== ITfEditSession 原生编辑会话 ==================== */

static HRESULT STDMETHODCALLTYPE yw__es_qi(ITfEditSession *pThis, REFIID riid, void **ppv)
{
  if (NULL == ppv)
  {
    return E_INVALIDARG;
  }
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_ITfEditSession))
  {
    *ppv = pThis;
    (void)pThis->lpVtbl->AddRef(pThis);
    return S_OK;
  }
  *ppv = NULL;
  return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE yw__es_addref(ITfEditSession *pThis)
{
  yw_edit_session_st *pstEs = YW__CONTAINER_OF(pThis, yw_edit_session_st, stIf);
  return (ULONG)InterlockedIncrement(&pstEs->lRef);
}

static ULONG STDMETHODCALLTYPE yw__es_release(ITfEditSession *pThis)
{
  yw_edit_session_st *pstEs = YW__CONTAINER_OF(pThis, yw_edit_session_st, stIf);
  LONG lVal = InterlockedDecrement(&pstEs->lRef);

  if (0 == lVal)
  {
    free(pstEs->pwCommit);
    pstEs->pwCommit = NULL;
    if (NULL != pstEs->pOwnedComp)
    {
      (void)ITfComposition_Release(pstEs->pOwnedComp);
      pstEs->pOwnedComp = NULL;
    }
    if (NULL != pstEs->pCtx)
    {
      (void)ITfContext_Release(pstEs->pCtx);
    }
    if (NULL != pstEs->pstSvc)
    {
      (void)pstEs->pstSvc->stTip.lpVtbl->Release(&pstEs->pstSvc->stTip);
    }
    free(pstEs);
    (void)InterlockedDecrement(&g_lTsfDllRef);
  }
  return (ULONG)lVal;
}

static void yw__es_update_caret_from_range(dm_io yw_tsf_svc_st *pstSvc, dm_in ITfContext *pCtx,
                                           dm_in TfEditCookie ec, dm_in ITfRange *pRange)
{
  ITfContextView *pView = NULL;
  RECT rc;
  BOOL bClipped = FALSE;

  if ((NULL == pstSvc) || (NULL == pCtx) || (NULL == pRange))
  {
    return;
  }
  if (SUCCEEDED(ITfContext_GetActiveView(pCtx, &pView)) && (NULL != pView))
  {
    memset(&rc, 0, sizeof(rc));
    if (SUCCEEDED(ITfContextView_GetTextExt(pView, ec, pRange, &rc, &bClipped)) &&
        ((0 != rc.left) || (0 != rc.bottom)))
    {
      pstSvc->ptLastCaret.x = rc.left;
      pstSvc->ptLastCaret.y = rc.bottom;
    }
    (void)ITfContextView_Release(pView);
  }
  return;
}

static void yw__es_set_selection_end(dm_in ITfContext *pCtx, dm_in TfEditCookie ec,
                                     dm_in ITfRange *pRange)
{
  ITfRange *pClone = NULL;
  TF_SELECTION stSel;

  if ((NULL == pCtx) || (NULL == pRange))
  {
    return;
  }
  if (SUCCEEDED(ITfRange_Clone(pRange, &pClone)) && (NULL != pClone))
  {
    (void)ITfRange_Collapse(pClone, ec, TF_ANCHOR_END);
    memset(&stSel, 0, sizeof(stSel));
    stSel.range = pClone;
    stSel.style.ase = TF_AE_NONE;
    stSel.style.fInterimChar = FALSE;
    (void)ITfContext_SetSelection(pCtx, ec, 1u, &stSel);
    (void)ITfRange_Release(pClone);
  }
  return;
}

static void yw__es_insert_text(dm_io yw_tsf_svc_st *pstSvc, dm_in ITfContext *pCtx,
                               dm_in TfEditCookie ec, dm_in const wchar_t *pwText)
{
  ITfInsertAtSelection *pIns = NULL;
  ITfRange *pRange = NULL;
  LONG lLen = (NULL != pwText) ? (LONG)lstrlenW(pwText) : 0;

  if ((NULL == pCtx) || (lLen <= 0))
  {
    return;
  }
  if (SUCCEEDED(ITfContext_QueryInterface(pCtx, &IID_ITfInsertAtSelection, (void **)&pIns)) &&
      (NULL != pIns))
  {
    if (SUCCEEDED(
            ITfInsertAtSelection_InsertTextAtSelection(pIns, ec, 0u, pwText, lLen, &pRange)) &&
        (NULL != pRange))
    {
      yw__es_update_caret_from_range(pstSvc, pCtx, ec, pRange);
      yw__es_set_selection_end(pCtx, ec, pRange);
      (void)ITfRange_Release(pRange);
    }
    (void)ITfInsertAtSelection_Release(pIns);
  }
  return;
}

static void yw__es_set_comp_attr(dm_in ITfContext *pCtx, dm_in TfEditCookie ec,
                                 dm_in ITfRange *pRange, dm_in TfGuidAtom uAtom)
{
  ITfProperty *pProp = NULL;
  if ((NULL == pCtx) || (NULL == pRange)) return;
  if (SUCCEEDED(ITfContext_GetProperty(pCtx, &GUID_PROP_ATTRIBUTE, &pProp)) && (NULL != pProp))
  {
    if (TF_INVALID_GUIDATOM != uAtom)
    {
      VARIANT stVar;
      VariantInit(&stVar);
      stVar.vt = VT_I4;
      stVar.lVal = (LONG)uAtom;
      (void)ITfProperty_SetValue(pProp, ec, pRange, &stVar);
    }
    else
    {
      (void)ITfProperty_Clear(pProp, ec, pRange);
    }
    (void)ITfProperty_Release(pProp);
  }
}

static void yw__es_do_update_comp(dm_io yw_edit_session_st *pstEs, dm_in TfEditCookie ec)
{
  yw_tsf_svc_st *pstSvc = pstEs->pstSvc;
  ITfContext *pCtx = pstEs->pCtx;
  const wchar_t *pwCommit = (NULL != pstEs->pwCommit) ? pstEs->pwCommit : L"";
  int bHasCommit = (L'\0' != pwCommit[0]) ? 1 : 0;
  int bHasPreedit = (L'\0' != pstEs->awPreedit[0]) ? 1 : 0;

  if (0 != bHasCommit)
  {
    if (NULL != pstSvc->pComposition)
    {
      ITfRange *pRange = NULL;
      if (SUCCEEDED(ITfComposition_GetRange(pstSvc->pComposition, &pRange)) && (NULL != pRange))
      {
        (void)ITfRange_SetText(pRange, ec, 0u, pwCommit, (LONG)lstrlenW(pwCommit));
        yw__es_set_comp_attr(pCtx, ec, pRange, TF_INVALID_GUIDATOM);
        yw__es_update_caret_from_range(pstSvc, pCtx, ec, pRange);
        yw__es_set_selection_end(pCtx, ec, pRange);
        (void)ITfRange_Release(pRange);
      }
      (void)ITfComposition_EndComposition(pstSvc->pComposition, ec);
      (void)ITfComposition_Release(pstSvc->pComposition);
      pstSvc->pComposition = NULL;
    }
    else
    {
      yw__es_insert_text(pstSvc, pCtx, ec, pwCommit);
    }
  }

  if (0 != bHasPreedit)
  {
    if (NULL == pstSvc->pComposition)
    {
      ITfInsertAtSelection *pIns = NULL;
      ITfContextComposition *pCtxComp = NULL;
      ITfRange *pRange = NULL;

      if (SUCCEEDED(ITfContext_QueryInterface(pCtx, &IID_ITfInsertAtSelection, (void **)&pIns)) &&
          SUCCEEDED(
              ITfContext_QueryInterface(pCtx, &IID_ITfContextComposition, (void **)&pCtxComp)))
      {
        if (SUCCEEDED(ITfInsertAtSelection_InsertTextAtSelection(pIns, ec, TF_IAS_QUERYONLY, NULL,
                                                                 0, &pRange)) &&
            (NULL != pRange))
        {
          (void)ITfContextComposition_StartComposition(pCtxComp, ec, pRange, &pstSvc->stCompSink,
                                                       &pstSvc->pComposition);
          (void)ITfRange_Release(pRange);
        }
      }
      if (NULL != pCtxComp) (void)ITfContextComposition_Release(pCtxComp);
      if (NULL != pIns) (void)ITfInsertAtSelection_Release(pIns);
    }
    if (NULL != pstSvc->pComposition)
    {
      ITfRange *pRange = NULL;
      if (SUCCEEDED(ITfComposition_GetRange(pstSvc->pComposition, &pRange)) && (NULL != pRange))
      {
        (void)ITfRange_SetText(pRange, ec, 0u, pstEs->awPreedit, (LONG)lstrlenW(pstEs->awPreedit));
        yw__es_set_comp_attr(pCtx, ec, pRange, pstSvc->uInputAttrAtom);
        yw__es_update_caret_from_range(pstSvc, pCtx, ec, pRange);
        yw__es_set_selection_end(pCtx, ec, pRange);
        (void)ITfRange_Release(pRange);
      }
    }
  }
  else if (NULL != pstSvc->pComposition)
  {
    ITfRange *pRange = NULL;
    if (SUCCEEDED(ITfComposition_GetRange(pstSvc->pComposition, &pRange)) && (NULL != pRange))
    {
      (void)ITfRange_SetText(pRange, ec, 0u, L"", 0);
      yw__es_set_comp_attr(pCtx, ec, pRange, TF_INVALID_GUIDATOM);
      yw__es_set_selection_end(pCtx, ec, pRange);
      (void)ITfRange_Release(pRange);
    }
    (void)ITfComposition_EndComposition(pstSvc->pComposition, ec);
    (void)ITfComposition_Release(pstSvc->pComposition);
    pstSvc->pComposition = NULL;
  }
  return;
}

static void yw__es_do_finalize_comp(dm_io yw_edit_session_st *pstEs, dm_in TfEditCookie ec)
{
  yw_tsf_svc_st *pstSvc = pstEs->pstSvc;
  ITfContext *pCtx = pstEs->pCtx;
  ITfComposition *pComp = pstEs->pOwnedComp;
  const wchar_t *pwCommit = (NULL != pstEs->pwCommit) ? pstEs->pwCommit : L"";
  int bHasCommit = (L'\0' != pwCommit[0]) ? 1 : 0;

  if (NULL != pComp)
  {
    ITfRange *pRange = NULL;
    if (SUCCEEDED(ITfComposition_GetRange(pComp, &pRange)) && (NULL != pRange))
    {
      if (0 != bHasCommit)
      {
        (void)ITfRange_SetText(pRange, ec, 0u, pwCommit, (LONG)lstrlenW(pwCommit));
      }
      yw__es_set_comp_attr(pCtx, ec, pRange, TF_INVALID_GUIDATOM);
      yw__es_update_caret_from_range(pstSvc, pCtx, ec, pRange);
      yw__es_set_selection_end(pCtx, ec, pRange);
      (void)ITfRange_Release(pRange);
    }
    (void)ITfComposition_EndComposition(pComp, ec);
    (void)ITfComposition_Release(pComp);
    pstEs->pOwnedComp = NULL;
  }
  else if (0 != bHasCommit)
  {
    yw__es_insert_text(pstSvc, pCtx, ec, pwCommit);
  }
  return;
}

static HRESULT STDMETHODCALLTYPE yw__es_do(ITfEditSession *pThis, TfEditCookie ec)
{
  yw_edit_session_st *pstEs = YW__CONTAINER_OF(pThis, yw_edit_session_st, stIf);

  if ((NULL == pstEs->pstSvc) || (NULL == pstEs->pCtx))
  {
    return S_OK;
  }
  if (YW_EDIT_UPDATE_COMP == pstEs->eKind)
  {
    yw__es_do_update_comp(pstEs, ec);
  }
  else if (YW_EDIT_COMMIT_VOICE == pstEs->eKind)
  {
    pstEs->awPreedit[0] = L'\0';
    yw__es_do_update_comp(pstEs, ec);
  }
  else if (YW_EDIT_FINALIZE_COMP == pstEs->eKind)
  {
    yw__es_do_finalize_comp(pstEs, ec);
  }
  return S_OK;
}

static CONST_VTBL ITfEditSessionVtbl g_stEditSessionVtbl = {
    yw__es_qi,
    yw__es_addref,
    yw__es_release,
    yw__es_do,
};

void yw_tsf_request_edit(dm_io yw_tsf_svc_st *pstSvc, dm_in ITfContext *pCtx,
                         dm_in yw_edit_kind_et eKind, dm_in const char *pcCommitUtf8,
                         dm_in const char *pcPreeditUtf8, dm_in uint32 u32Reserved)
{
  yw_edit_session_st *pstEs = NULL;
  HRESULT hrSession = S_OK;

  (void)u32Reserved;
  if ((NULL == pstSvc) || (NULL == pCtx))
  {
    return;
  }
  pstEs = (yw_edit_session_st *)calloc(1u, sizeof(*pstEs));
  if (NULL == pstEs)
  {
    return;
  }
  pstEs->stIf.lpVtbl = &g_stEditSessionVtbl;
  pstEs->lRef = 1;
  pstEs->pstSvc = pstSvc;
  pstEs->pCtx = pCtx;
  pstEs->eKind = eKind;
  if (NULL != pcCommitUtf8)
  {
    pstEs->pwCommit = yw_win_utf8_to_wide_alloc(pcCommitUtf8);
  }
  if (NULL != pcPreeditUtf8)
  {
    (void)yw_win_utf8_to_wide(pcPreeditUtf8, pstEs->awPreedit, 256u);
  }
  (void)InterlockedIncrement(&g_lTsfDllRef);
  (void)pstSvc->stTip.lpVtbl->AddRef(&pstSvc->stTip);
  (void)ITfContext_AddRef(pCtx);

  (void)ITfContext_RequestEditSession(pCtx, pstSvc->uClientId, &pstEs->stIf,
                                      TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, &hrSession);
  (void)pstEs->stIf.lpVtbl->Release(&pstEs->stIf);
  return;
}

void yw_tsf_finalize_composition(dm_io yw_tsf_svc_st *pstSvc, dm_in ITfContext *pCtx,
                                 dm_in ITfComposition *pOwnedComp, dm_in const char *pcCommitUtf8)
{
  yw_edit_session_st *pstEs = NULL;
  HRESULT hr = S_OK;
  HRESULT hrSession = S_OK;

  if ((NULL == pstSvc) || (NULL == pCtx))
  {
    if (NULL != pOwnedComp)
    {
      (void)ITfComposition_Release(pOwnedComp);
    }
    return;
  }
  pstEs = (yw_edit_session_st *)calloc(1u, sizeof(*pstEs));
  if (NULL == pstEs)
  {
    if (NULL != pOwnedComp)
    {
      (void)ITfComposition_Release(pOwnedComp);
    }
    return;
  }
  pstEs->stIf.lpVtbl = &g_stEditSessionVtbl;
  pstEs->lRef = 1;
  pstEs->pstSvc = pstSvc;
  pstEs->pCtx = pCtx;
  pstEs->pOwnedComp = pOwnedComp;
  pstEs->eKind = YW_EDIT_FINALIZE_COMP;
  if ((NULL != pcCommitUtf8) && ('\0' != pcCommitUtf8[0]))
  {
    pstEs->pwCommit = yw_win_utf8_to_wide_alloc(pcCommitUtf8);
  }
  (void)InterlockedIncrement(&g_lTsfDllRef);
  (void)pstSvc->stTip.lpVtbl->AddRef(&pstSvc->stTip);
  (void)ITfContext_AddRef(pCtx);

  hr = ITfContext_RequestEditSession(pCtx, pstSvc->uClientId, &pstEs->stIf,
                                     TF_ES_SYNC | TF_ES_READWRITE, &hrSession);
  if (TS_E_SYNCHRONOUS == hr)
  {
    (void)ITfContext_RequestEditSession(pCtx, pstSvc->uClientId, &pstEs->stIf,
                                        TF_ES_ASYNC | TF_ES_READWRITE, &hrSession);
  }
  (void)pstEs->stIf.lpVtbl->Release(&pstEs->stIf);
  return;
}

/* ==================== ITfDisplayAttributeProvider (预编辑下划线) ==================== */

static HRESULT STDMETHODCALLTYPE yw__dai_qi(ITfDisplayAttributeInfo *pThis, REFIID riid, void **ppv)
{
  if (NULL == ppv) return E_INVALIDARG;
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_ITfDisplayAttributeInfo))
  {
    *ppv = pThis;
    (void)InterlockedIncrement(&g_lTsfDllRef);
    return S_OK;
  }
  *ppv = NULL;
  return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE yw__dai_addref(ITfDisplayAttributeInfo *pThis)
{
  (void)pThis;
  return (ULONG)InterlockedIncrement(&g_lTsfDllRef);
}

static ULONG STDMETHODCALLTYPE yw__dai_release(ITfDisplayAttributeInfo *pThis)
{
  (void)pThis;
  return (ULONG)InterlockedDecrement(&g_lTsfDllRef);
}

static HRESULT STDMETHODCALLTYPE yw__dai_get_guid(ITfDisplayAttributeInfo *pThis, GUID *pguid)
{
  (void)pThis;
  if (NULL == pguid) return E_INVALIDARG;
  *pguid = g_stYwGuidDispAttrInput;
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE yw__dai_get_desc(ITfDisplayAttributeInfo *pThis, BSTR *pbstrDesc)
{
  (void)pThis;
  if (NULL == pbstrDesc) return E_INVALIDARG;
  *pbstrDesc = SysAllocString(L"Yiwei Input");
  return (NULL != *pbstrDesc) ? S_OK : E_OUTOFMEMORY;
}

static HRESULT STDMETHODCALLTYPE yw__dai_get_attr(ITfDisplayAttributeInfo *pThis,
                                                  TF_DISPLAYATTRIBUTE *pda)
{
  (void)pThis;
  if (NULL == pda) return E_INVALIDARG;
  memset(pda, 0, sizeof(*pda));
  pda->crText.type = TF_CT_NONE;
  pda->crBk.type = TF_CT_NONE;
  pda->lsStyle = TF_LS_DOT;
  pda->fBoldLine = FALSE;
  pda->crLine.type = TF_CT_NONE;
  pda->bAttr = TF_ATTR_INPUT;
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE yw__dai_set_attr(ITfDisplayAttributeInfo *pThis,
                                                  const TF_DISPLAYATTRIBUTE *pda)
{
  (void)pThis;
  (void)pda;
  return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE yw__dai_reset(ITfDisplayAttributeInfo *pThis)
{
  (void)pThis;
  return S_OK;
}

static CONST_VTBL ITfDisplayAttributeInfoVtbl g_stInputAttrInfoVtbl = {
    yw__dai_qi,       yw__dai_addref,   yw__dai_release, yw__dai_get_guid,
    yw__dai_get_desc, yw__dai_get_attr, yw__dai_set_attr, yw__dai_reset,
};
static ITfDisplayAttributeInfo g_stInputAttrInfo = {&g_stInputAttrInfoVtbl};

typedef struct yw_da_enum
{
  IEnumTfDisplayAttributeInfo stIf;
  LONG lRef;
  int iIdx;
} yw_da_enum_st;

static HRESULT yw__dae_create(dm_in int iIdx, dm_out IEnumTfDisplayAttributeInfo **ppEnum);

static HRESULT STDMETHODCALLTYPE yw__dae_qi(IEnumTfDisplayAttributeInfo *pThis, REFIID riid,
                                            void **ppv)
{
  if (NULL == ppv) return E_INVALIDARG;
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IEnumTfDisplayAttributeInfo))
  {
    *ppv = pThis;
    (void)pThis->lpVtbl->AddRef(pThis);
    return S_OK;
  }
  *ppv = NULL;
  return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE yw__dae_addref(IEnumTfDisplayAttributeInfo *pThis)
{
  return (ULONG)InterlockedIncrement(&YW__CONTAINER_OF(pThis, yw_da_enum_st, stIf)->lRef);
}

static ULONG STDMETHODCALLTYPE yw__dae_release(IEnumTfDisplayAttributeInfo *pThis)
{
  yw_da_enum_st *pstE = YW__CONTAINER_OF(pThis, yw_da_enum_st, stIf);
  LONG lVal = InterlockedDecrement(&pstE->lRef);
  if (0 == lVal)
  {
    free(pstE);
    (void)InterlockedDecrement(&g_lTsfDllRef);
  }
  return (ULONG)lVal;
}

static HRESULT STDMETHODCALLTYPE yw__dae_clone(IEnumTfDisplayAttributeInfo *pThis,
                                               IEnumTfDisplayAttributeInfo **ppEnum)
{
  return yw__dae_create(YW__CONTAINER_OF(pThis, yw_da_enum_st, stIf)->iIdx, ppEnum);
}

static HRESULT STDMETHODCALLTYPE yw__dae_next(IEnumTfDisplayAttributeInfo *pThis, ULONG ulCount,
                                              ITfDisplayAttributeInfo **rgInfo, ULONG *pcFetched)
{
  yw_da_enum_st *pstE = YW__CONTAINER_OF(pThis, yw_da_enum_st, stIf);
  ULONG uGot = 0u;
  if ((ulCount > 0u) && (NULL == rgInfo)) return E_INVALIDARG;
  if ((ulCount > 0u) && (0 == pstE->iIdx))
  {
    rgInfo[0] = &g_stInputAttrInfo;
    (void)ITfDisplayAttributeInfo_AddRef(rgInfo[0]);
    pstE->iIdx = 1;
    uGot = 1u;
  }
  if (NULL != pcFetched) *pcFetched = uGot;
  return (uGot == ulCount) ? S_OK : S_FALSE;
}

static HRESULT STDMETHODCALLTYPE yw__dae_reset(IEnumTfDisplayAttributeInfo *pThis)
{
  YW__CONTAINER_OF(pThis, yw_da_enum_st, stIf)->iIdx = 0;
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE yw__dae_skip(IEnumTfDisplayAttributeInfo *pThis, ULONG ulCount)
{
  yw_da_enum_st *pstE = YW__CONTAINER_OF(pThis, yw_da_enum_st, stIf);
  if (0u == ulCount) return S_OK;
  if ((1u == ulCount) && (0 == pstE->iIdx))
  {
    pstE->iIdx = 1;
    return S_OK;
  }
  pstE->iIdx = 1;
  return S_FALSE;
}

static CONST_VTBL IEnumTfDisplayAttributeInfoVtbl g_stDaEnumVtbl = {
    yw__dae_qi,   yw__dae_addref, yw__dae_release, yw__dae_clone,
    yw__dae_next, yw__dae_reset,  yw__dae_skip,
};

static HRESULT yw__dae_create(dm_in int iIdx, dm_out IEnumTfDisplayAttributeInfo **ppEnum)
{
  yw_da_enum_st *pstE = NULL;
  if (NULL == ppEnum) return E_INVALIDARG;
  *ppEnum = NULL;
  pstE = (yw_da_enum_st *)calloc(1u, sizeof(*pstE));
  if (NULL == pstE) return E_OUTOFMEMORY;
  pstE->stIf.lpVtbl = &g_stDaEnumVtbl;
  pstE->lRef = 1;
  pstE->iIdx = iIdx;
  (void)InterlockedIncrement(&g_lTsfDllRef);
  *ppEnum = &pstE->stIf;
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE yw__dap_qi(ITfDisplayAttributeProvider *pThis, REFIID riid,
                                            void **ppv)
{
  return yw_tsf_qi_impl(YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stDispAttrProv), riid, ppv);
}

static ULONG STDMETHODCALLTYPE yw__dap_addref(ITfDisplayAttributeProvider *pThis)
{
  return yw_tsf_addref_impl(YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stDispAttrProv));
}

static ULONG STDMETHODCALLTYPE yw__dap_release(ITfDisplayAttributeProvider *pThis)
{
  return yw_tsf_release_impl(YW__CONTAINER_OF(pThis, yw_tsf_svc_st, stDispAttrProv));
}

static HRESULT STDMETHODCALLTYPE yw__dap_enum(ITfDisplayAttributeProvider *pThis,
                                              IEnumTfDisplayAttributeInfo **ppEnum)
{
  (void)pThis;
  return yw__dae_create(0, ppEnum);
}

static HRESULT STDMETHODCALLTYPE yw__dap_get(ITfDisplayAttributeProvider *pThis, REFGUID guid,
                                             ITfDisplayAttributeInfo **ppInfo)
{
  (void)pThis;
  if (NULL == ppInfo) return E_INVALIDARG;
  if (IsEqualGUID(guid, &g_stYwGuidDispAttrInput))
  {
    *ppInfo = &g_stInputAttrInfo;
    (void)ITfDisplayAttributeInfo_AddRef(*ppInfo);
    return S_OK;
  }
  *ppInfo = NULL;
  return E_INVALIDARG;
}

CONST_VTBL ITfDisplayAttributeProviderVtbl g_stYwDispAttrProvVtbl = {
    yw__dap_qi, yw__dap_addref, yw__dap_release, yw__dap_enum, yw__dap_get,
};
