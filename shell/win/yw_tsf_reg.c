/**
 ******************************************************************************
 * @file    yw_tsf_reg.c
 * @brief   yiwei_tsf.dll COM/TSF 注册、Win+Space 自动激活（ActivateProfile + InstallLayoutOrTip）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_tsf_guid.h"

#include <string.h>

#define YW__TIP_LAYOUT_STR                                                                         \
  L"0804:{8E5B2D41-7C93-4A6F-9B18-2D4E6F8A1C35}{4F9C3E12-B528-4D7A-A164-8E2C9B7D3F10}"

#ifndef ILOT_UNINSTALL
#define ILOT_UNINSTALL 0x00000001u
#endif

typedef BOOL(WINAPI *yw__install_layout_fn)(LPCWSTR, DWORD);

static void yw__tsf_install_layout_tip(int bRegister)
{
  HMODULE hInput = LoadLibraryW(L"input.dll");

  if (NULL == hInput)
  {
    return;
  }
  {
    FARPROC pRaw = GetProcAddress(hInput, "InstallLayoutOrTip");
    if (NULL != pRaw)
    {
      yw__install_layout_fn pfInstall = NULL;
      memcpy(&pfInstall, &pRaw, sizeof(pfInstall));
      if (NULL != pfInstall)
      {
        (void)pfInstall(YW__TIP_LAYOUT_STR, (0 != bRegister) ? 0u : ILOT_UNINSTALL);
      }
    }
  }
  (void)FreeLibrary(hInput);
  return;
}

static HRESULT yw__tsf_reg_clsid(void)
{
  wchar_t awModPath[MAX_PATH];
  wchar_t awKeyClsid[128];
  wchar_t awKeyInproc[160];
  DWORD dwPathLen = 0u;
  HKEY hKey = NULL;
  LONG lRc = ERROR_SUCCESS;

  dwPathLen = GetModuleFileNameW(g_hTsfInst, awModPath, MAX_PATH);
  if ((0u == dwPathLen) || (dwPathLen >= MAX_PATH))
  {
    return E_FAIL;
  }

  (void)lstrcpynW(awKeyClsid, L"CLSID\\", 128);
  (void)lstrcatW(awKeyClsid, YW_TSF_CLSID_STR);
  (void)lstrcpynW(awKeyInproc, awKeyClsid, 160);
  (void)lstrcatW(awKeyInproc, L"\\InprocServer32");

  lRc = RegCreateKeyExW(HKEY_CLASSES_ROOT, awKeyClsid, 0u, NULL, REG_OPTION_NON_VOLATILE, KEY_WRITE,
                        NULL, &hKey, NULL);
  if (ERROR_SUCCESS != lRc)
  {
    return HRESULT_FROM_WIN32((unsigned long)lRc);
  }
  lRc = RegSetValueExW(hKey, NULL, 0u, REG_SZ, (const BYTE *)YW_TSF_DESC_STR,
                       (DWORD)((lstrlenW(YW_TSF_DESC_STR) + 1) * (int)sizeof(wchar_t)));
  (void)RegCloseKey(hKey);
  if (ERROR_SUCCESS != lRc)
  {
    return HRESULT_FROM_WIN32((unsigned long)lRc);
  }

  lRc = RegCreateKeyExW(HKEY_CLASSES_ROOT, awKeyInproc, 0u, NULL, REG_OPTION_NON_VOLATILE,
                        KEY_WRITE, NULL, &hKey, NULL);
  if (ERROR_SUCCESS != lRc)
  {
    return HRESULT_FROM_WIN32((unsigned long)lRc);
  }
  lRc = RegSetValueExW(hKey, NULL, 0u, REG_SZ, (const BYTE *)awModPath,
                       (DWORD)((dwPathLen + 1u) * (DWORD)sizeof(wchar_t)));
  if (ERROR_SUCCESS == lRc)
  {
    static const wchar_t s_awModel[] = L"Apartment";
    lRc = RegSetValueExW(hKey, L"ThreadingModel", 0u, REG_SZ, (const BYTE *)s_awModel,
                         (DWORD)sizeof(s_awModel));
  }
  (void)RegCloseKey(hKey);
  return (ERROR_SUCCESS == lRc) ? S_OK : HRESULT_FROM_WIN32((unsigned long)lRc);
}

static void yw__tsf_unreg_clsid(void)
{
  wchar_t awKeyClsid[128];

  (void)lstrcpynW(awKeyClsid, L"CLSID\\", 128);
  (void)lstrcatW(awKeyClsid, YW_TSF_CLSID_STR);
  (void)RegDeleteTreeW(HKEY_CLASSES_ROOT, awKeyClsid);
  return;
}

static HRESULT yw__tsf_reg_categories(int bRegister)
{
  static const GUID *const s_apCats[] = {
      &GUID_TFCAT_TIP_KEYBOARD,
      &YW_GUID_TFCAT_TIPCAP_SECUREMODE,
      &YW_GUID_TFCAT_TIPCAP_UIELEMENTENABLED,
      &YW_GUID_TFCAT_TIPCAP_IMMERSIVESUPPORT,
      &YW_GUID_TFCAT_TIPCAP_SYSTRAYSUPPORT,
      &YW_GUID_TFCAT_TIPCAP_COMLESS,
  };
  ITfCategoryMgr *pCat = NULL;
  HRESULT hr = CoCreateInstance(&CLSID_TF_CategoryMgr, NULL, CLSCTX_INPROC_SERVER,
                                &IID_ITfCategoryMgr, (void **)&pCat);
  size_t uI = 0u;

  if (FAILED(hr) || (NULL == pCat))
  {
    return hr;
  }
  for (uI = 0u; uI < (sizeof(s_apCats) / sizeof(s_apCats[0])); uI++)
  {
    if (0 != bRegister)
    {
      hr = ITfCategoryMgr_RegisterCategory(pCat, &YW_CLSID_TEXT_SERVICE, s_apCats[uI],
                                           &YW_CLSID_TEXT_SERVICE);
      if (FAILED(hr))
      {
        break;
      }
    }
    else
    {
      (void)ITfCategoryMgr_UnregisterCategory(pCat, &YW_CLSID_TEXT_SERVICE, s_apCats[uI],
                                              &YW_CLSID_TEXT_SERVICE);
    }
  }
  (void)ITfCategoryMgr_Release(pCat);
  return (0 != bRegister) ? hr : S_OK;
}

static HRESULT yw__tsf_reg_profile(int bRegister)
{
  ITfInputProcessorProfileMgr *pMgr = NULL;
  wchar_t awModPath[MAX_PATH];
  DWORD dwPathLen = GetModuleFileNameW(g_hTsfInst, awModPath, MAX_PATH);
  HRESULT hr = CoCreateInstance(&CLSID_TF_InputProcessorProfiles, NULL, CLSCTX_INPROC_SERVER,
                                &IID_ITfInputProcessorProfileMgr, (void **)&pMgr);

  if (FAILED(hr) || (NULL == pMgr))
  {
    return hr;
  }
  if (0 != bRegister)
  {
    if ((0u == dwPathLen) || (dwPathLen >= MAX_PATH))
    {
      (void)ITfInputProcessorProfileMgr_Release(pMgr);
      return E_FAIL;
    }
    hr = ITfInputProcessorProfileMgr_RegisterProfile(
        pMgr, &YW_CLSID_TEXT_SERVICE, YW_TSF_LANGID, &YW_GUID_PROFILE_ZH_CN, YW_TSF_DESC_STR,
        (ULONG)lstrlenW(YW_TSF_DESC_STR), awModPath, (ULONG)dwPathLen, 0u, NULL, 0u, TRUE, 0u);
    if (SUCCEEDED(hr))
    {
      (void)ITfInputProcessorProfileMgr_ActivateProfile(
          pMgr, TF_PROFILETYPE_INPUTPROCESSOR, YW_TSF_LANGID, &YW_CLSID_TEXT_SERVICE,
          &YW_GUID_PROFILE_ZH_CN, NULL,
          TF_IPPMF_FORPROCESS | TF_IPPMF_DONTCARECURRENTINPUTLANGUAGE);
    }
  }
  else
  {
    hr = ITfInputProcessorProfileMgr_UnregisterProfile(pMgr, &YW_CLSID_TEXT_SERVICE, YW_TSF_LANGID,
                                                       &YW_GUID_PROFILE_ZH_CN, 0u);
  }
  (void)ITfInputProcessorProfileMgr_Release(pMgr);
  return hr;
}

STDAPI DllRegisterServer(void)
{
  HRESULT hrCo = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
  HRESULT hr = S_OK;

  hr = yw__tsf_reg_clsid();
  if (SUCCEEDED(hr))
  {
    hr = yw__tsf_reg_profile(1);
  }
  if (SUCCEEDED(hr))
  {
    hr = yw__tsf_reg_categories(1);
  }
  if (SUCCEEDED(hr))
  {
    yw__tsf_install_layout_tip(1);
  }
  if (FAILED(hr))
  {
    yw__tsf_install_layout_tip(0);
    (void)yw__tsf_reg_categories(0);
    (void)yw__tsf_reg_profile(0);
    yw__tsf_unreg_clsid();
  }
  if (SUCCEEDED(hrCo))
  {
    CoUninitialize();
  }
  return hr;
}

STDAPI DllUnregisterServer(void)
{
  HRESULT hrCo = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

  yw__tsf_install_layout_tip(0);
  (void)yw__tsf_reg_categories(0);
  (void)yw__tsf_reg_profile(0);
  yw__tsf_unreg_clsid();
  if (SUCCEEDED(hrCo))
  {
    CoUninitialize();
  }
  return S_OK;
}
