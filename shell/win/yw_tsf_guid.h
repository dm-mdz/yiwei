/**
 ******************************************************************************
 * @file    yw_tsf_guid.h
 * @brief   一苇 Windows TSF CLSID / Profile GUID 与 ITfTextInputProcessorEx 兼容定义。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_TSF_GUID_H
#define YW_TSF_GUID_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <ole2.h>
#include <msctf.h>
#include <textstor.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* 一苇中文（简体）TSF CLSID 与语言配置文件 GUID */
/* {8E5B2D41-7C93-4A6F-9B18-2D4E6F8A1C35} */
static const CLSID YW_CLSID_TEXT_SERVICE = {
    0x8e5b2d41u, 0x7c93u, 0x4a6fu, {0x9bu, 0x18u, 0x2du, 0x4eu, 0x6fu, 0x8au, 0x1cu, 0x35u}};

/* {4F9C3E12-B528-4D7A-A164-8E2C9B7D3F10} */
static const GUID YW_GUID_PROFILE_ZH_CN = {
    0x4f9c3e12u, 0xb528u, 0x4d7au, {0xa1u, 0x64u, 0x8eu, 0x2cu, 0x9bu, 0x7du, 0x3fu, 0x10u}};

#define YW_TSF_CLSID_STR L"{8E5B2D41-7C93-4A6F-9B18-2D4E6F8A1C35}"
#define YW_TSF_DESC_STR L"\x4E00\x82C7\x8F93\x5165\x6CD5"
#define YW_TSF_LANGID ((LANGID)0x0804u) /* zh-CN */

/* Windows 8+/10+/11 AppContainer / SecureMode / SysTray / UIElement 标准类别 GUID */
static const GUID YW_GUID_TFCAT_TIPCAP_SECUREMODE = {
    0x49d2f9ceu, 0x1f5eu, 0x11d7u, {0xa6u, 0xd3u, 0x00u, 0x06u, 0x5bu, 0x84u, 0x43u, 0x5cu}};
static const GUID YW_GUID_TFCAT_TIPCAP_UIELEMENTENABLED = {
    0x49d2f9cfu, 0x1f5eu, 0x11d7u, {0xa6u, 0xd3u, 0x00u, 0x06u, 0x5bu, 0x84u, 0x43u, 0x5cu}};
static const GUID YW_GUID_TFCAT_TIPCAP_IMMERSIVESUPPORT = {
    0x13a016dfu, 0x560bu, 0x46cdu, {0x94u, 0x7au, 0x4cu, 0x3au, 0xf1u, 0xe0u, 0xe3u, 0x5du}};
static const GUID YW_GUID_TFCAT_TIPCAP_SYSTRAYSUPPORT = {
    0x25504fb4u, 0x7babu, 0x4bc1u, {0x9cu, 0x69u, 0xcfu, 0x81u, 0xecu, 0x80u, 0x22u, 0x0au}};
static const GUID YW_GUID_TFCAT_TIPCAP_COMLESS = {
    0x364215d9u, 0x75bcu, 0x11d7u, {0xa6u, 0xefu, 0x00u, 0x06u, 0x5bu, 0x84u, 0x43u, 0x5cu}};

/* MinGW msctf.h 若缺失 ITfTextInputProcessorEx，按 Windows SDK 标准二进制布局精确补齐 */
#ifndef __ITfTextInputProcessorEx_INTERFACE_DEFINED__
#define __ITfTextInputProcessorEx_INTERFACE_DEFINED__

static const IID YW_IID_ITfTextInputProcessorEx = {
    0x6e4e2102u, 0xf9cdu, 0x433du, {0xb4u, 0x96u, 0x30u, 0x3cu, 0xe0u, 0x3au, 0x65u, 0x07u}};

typedef struct yw_ITfTextInputProcessorEx ITfTextInputProcessorEx;

typedef struct ITfTextInputProcessorExVtbl
{
  BEGIN_INTERFACE

  HRESULT(STDMETHODCALLTYPE *QueryInterface)
  (ITfTextInputProcessorEx *This, REFIID riid, void **ppvObject);
  ULONG(STDMETHODCALLTYPE *AddRef)(ITfTextInputProcessorEx *This);
  ULONG(STDMETHODCALLTYPE *Release)(ITfTextInputProcessorEx *This);

  HRESULT(STDMETHODCALLTYPE *Activate)
  (ITfTextInputProcessorEx *This, ITfThreadMgr *ptim, TfClientId tid);
  HRESULT(STDMETHODCALLTYPE *Deactivate)(ITfTextInputProcessorEx *This);

  HRESULT(STDMETHODCALLTYPE *ActivateEx)
  (ITfTextInputProcessorEx *This, ITfThreadMgr *ptim, TfClientId tid, DWORD dwFlags);

  END_INTERFACE
} ITfTextInputProcessorExVtbl;

struct yw_ITfTextInputProcessorEx
{
  CONST_VTBL ITfTextInputProcessorExVtbl *lpVtbl;
};

#else
static const IID YW_IID_ITfTextInputProcessorEx = {
    0x6e4e2102u, 0xf9cdu, 0x433du, {0xb4u, 0x96u, 0x30u, 0x3cu, 0xe0u, 0x3au, 0x65u, 0x07u}};
#endif /* __ITfTextInputProcessorEx_INTERFACE_DEFINED__ */

#ifndef TF_TMAE_NOACTIVATETIP
#define TF_TMAE_NOACTIVATETIP 0x00000001u
#endif

#ifndef TF_TMAE_SECUREMODE
#define TF_TMAE_SECUREMODE 0x00000002u
#endif

#ifndef TF_CLIENTID_NULL
#define TF_CLIENTID_NULL ((TfClientId)0u)
#endif

/* 全局模块句柄与 DLL 引用计数（由 yw_tsf_dll.c 定义，yw_tsf_reg.c 共用） */
extern HINSTANCE g_hTsfInst;
extern LONG g_lTsfDllRef;

#ifdef __cplusplus
}
#endif

#endif /* YW_TSF_GUID_H */
