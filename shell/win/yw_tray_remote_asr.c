/**
 ******************************************************************************
 * @file    yw_tray_remote_asr.c
 * @brief   YW-026 远端 OpenAI 兼容 ASR 设置小窗、DPAPI 密钥保护与 WinHTTP 连通性探测。
 *
 * 安全与契约对齐：
 *   - 配置文件：%LOCALAPPDATA%\Yiwei\asr_remote.json；
 *   - 字段：enabled / endpoint_url / model / partial_model / api_key_enc / timeout_ms / fallback_local；
 *   - URL 校验与 Core yw_plat_http_check_asr_url 严格同构；
 *   - api_key_enc 强制 "dpapi:<base64>"（明文上限 511B，密文上限 2048B），换 origin 绝不沿用旧 Key；
 *   - WinHTTP 探测禁用重定向、局域网 http:// 直连不走系统代理、防 Bearer CRLF 注入。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <wincrypt.h>
#include <winhttp.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "yw_tray_aux.h"
#include "yw_tray_remote_asr.h"

#define YW__RASR_CLASS L"YiweiRemoteAsrDlgClass"
#define YW__RASR_W_DIP 388
#define YW__RASR_H_DIP 312
#define YW__RASR_JSON_MAX 65536u
#define YW__RASR_PROBE_TIMEOUT_MS 1500
#define YW__RASR_AUTH_HDR_CAP 560u

#define YW__WM_RASR_PROBE_DONE (WM_APP + 0x41u)

#ifndef EM_SETCUEBANNER
#define EM_SETCUEBANNER 0x1501u
#endif
#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0u
#endif
#ifndef CRYPT_STRING_NOCRLF
#define CRYPT_STRING_NOCRLF 0x40000000u
#endif

#define YW__IDC_ENABLED 5101
#define YW__IDC_URL 5102
#define YW__IDC_MODEL 5103
#define YW__IDC_APIKEY 5104
#define YW__IDC_FALLBACK 5105
#define YW__IDC_STATUS 5106
#define YW__IDC_TEST 5107
#define YW__IDC_LBL_URL 5108
#define YW__IDC_LBL_MODEL 5109
#define YW__IDC_LBL_KEY 5110
#define YW__IDC_CLEAR_KEY 5111

typedef enum yw_rasr_status_kind { YW_RASR_ST_NONE = 0, YW_RASR_ST_INFO = 1, YW_RASR_ST_OK = 2, YW_RASR_ST_ERR = 3 } yw_rasr_status_kind_et;
typedef struct yw_rasr_probe_req { HWND hwndTarget; uint32 u32Seq; char acUrl[YW_REMOTE_ASR_URL_MAX]; char acApiKey[YW_REMOTE_ASR_KEY_MAX]; } yw_rasr_probe_req_st;
typedef struct yw_rasr_probe_res { int bOk; wchar_t awMsg[160]; } yw_rasr_probe_res_st;
typedef struct yw_rasr_summary_cache { int bValid; int bEnabled; wchar_t awText[96]; } yw_rasr_summary_cache_st;

typedef struct yw_rasr_dlg
{
  HINSTANCE hInst;
  HWND hwndOwner, hwnd;
  HWND hwndEnabled, hwndLblUrl, hwndUrl, hwndLblModel, hwndModel;
  HWND hwndLblKey, hwndBtnClearKey, hwndApiKey, hwndFallback, hwndStatus;
  HWND hwndBtnTest, hwndBtnSave, hwndBtnCancel;
  WNDPROC pfnOrigEditProc, pfnOrigBtnProc;
  HFONT hFont, hFontSub, hFontBtn;
  HBRUSH hBgBr, hEditBr;
  int bDark, bEnabled, bFallback, bProbing, bClearSavedKey;
  uint32 u32ProbeSeq;
  yw_rasr_status_kind_et eStatusKind;
  wchar_t awStatus[160];
  yw_remote_asr_cfg_st stLoadedCfg;
  yw_remote_asr_changed_fn pfOnChanged;
  void *pvUser;
} yw_rasr_dlg_st;

static yw_rasr_dlg_st *s_pstDlg = NULL;
static yw_rasr_summary_cache_st s_stSummary = {0, 0, {L'\0'}};

/* ==================== 字符串、路径与公共校验薄桥接 ==================== */

static void yw__rasr_trim_spaces(dm_io char *pcStr)
{
  size_t uLen = 0u, uLead = 0u;

  if (NULL == pcStr) return;
  while (' ' == pcStr[uLead]) uLead++;
  if (uLead > 0u) memmove(pcStr, pcStr + uLead, strlen(pcStr + uLead) + 1u);
  uLen = strlen(pcStr);
  while ((uLen > 0u) && (' ' == pcStr[uLen - 1u])) uLen--;
  pcStr[uLen] = '\0';
}

static void yw__rasr_set_err(dm_out wchar_t *pwErr, dm_in size_t uErrCap, dm_in const wchar_t *pwMsg)
{
  if ((NULL != pwErr) && (uErrCap > 0u))
    (void)lstrcpynW(pwErr, (NULL != pwMsg) ? pwMsg : L"", (int)uErrCap);
}

static void yw__rasr_set_err_utf8(dm_out wchar_t *pwErr, dm_in size_t uErrCap,
                                  dm_in const char *pcUtf8)
{
  if ((NULL == pwErr) || (0u == uErrCap)) return;
  pwErr[0] = L'\0';
  if ((NULL != pcUtf8) && ('\0' != pcUtf8[0]))
    (void)yw_win_utf8_to_wide(pcUtf8, pwErr, uErrCap);
}

static int yw__rasr_get_paths(dm_out wchar_t *pwDir, dm_in size_t uDirCap, dm_out wchar_t *pwFile,
                              dm_in size_t uFileCap, dm_out wchar_t *pwTmp, dm_in size_t uTmpCap)
{
  wchar_t awAppData[MAX_PATH];

  if (FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, SHGFP_TYPE_CURRENT, awAppData)) ||
      (L'\0' == awAppData[0]))
    return 0;
  if (NULL != pwDir) { (void)_snwprintf(pwDir, uDirCap, L"%ls\\Yiwei", awAppData); pwDir[uDirCap - 1u] = L'\0'; }
  if (NULL != pwFile) { (void)_snwprintf(pwFile, uFileCap, L"%ls\\Yiwei\\asr_remote.json", awAppData); pwFile[uFileCap - 1u] = L'\0'; }
  if (NULL != pwTmp) { (void)_snwprintf(pwTmp, uTmpCap, L"%ls\\Yiwei\\asr_remote.json.tmp", awAppData); pwTmp[uTmpCap - 1u] = L'\0'; }
  return 1;
}

int yw_tray_remote_asr_validate_url(dm_in const char *pcUrl, dm_out wchar_t *pwErr,
                                    dm_in size_t uErrCap)
{
  char acErr[256] = {0};
  int bOk = yw_shell_remote_asr_validate_url(pcUrl, acErr, sizeof(acErr));

  yw__rasr_set_err_utf8(pwErr, uErrCap, (0 != bOk) ? "" : acErr);
  return bOk;
}

int yw_tray_remote_asr_validate_api_key(dm_in const char *pcKey, dm_out wchar_t *pwErr,
                                        dm_in size_t uErrCap)
{
  char acErr[160] = {0};
  int bOk = yw_shell_remote_asr_validate_api_key(pcKey, acErr, sizeof(acErr));

  yw__rasr_set_err_utf8(pwErr, uErrCap, (0 != bOk) ? "" : acErr);
  return bOk;
}

/* ==================== DPAPI 密钥加密、解密与 Origin 隔离策略 ==================== */

int yw_tray_remote_asr_protect_key(dm_in const char *pcPlain, dm_out char *pcOut, dm_in size_t uCap)
{
  DATA_BLOB stIn = {0}, stOut = {0};
  DWORD dwB64Len = 0u;
  int bOk = 0;

  if ((NULL == pcOut) || (uCap < 8u)) return 0;
  pcOut[0] = '\0';
  if ((NULL == pcPlain) || ('\0' == pcPlain[0])) return 1;
  if (0 == yw_tray_remote_asr_validate_api_key(pcPlain, NULL, 0u)) return 0;

  stIn.pbData = (BYTE *)pcPlain;
  stIn.cbData = (DWORD)strlen(pcPlain);
  if (CryptProtectData(&stIn, L"YiweiRemoteASR", NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN,
                       &stOut) &&
      (NULL != stOut.pbData) && (stOut.cbData > 0u))
  {
    if (CryptBinaryToStringA(stOut.pbData, stOut.cbData,
                             CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, NULL, &dwB64Len) &&
        (dwB64Len > 0u) && ((6u + (size_t)dwB64Len) <= uCap))
    {
      memcpy(pcOut, "dpapi:", 6u);
      if (CryptBinaryToStringA(stOut.pbData, stOut.cbData,
                               CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, pcOut + 6u, &dwB64Len))
      {
        pcOut[uCap - 1u] = '\0';
        bOk = 1;
      }
      else pcOut[0] = '\0';
    }
    SecureZeroMemory(stOut.pbData, (size_t)stOut.cbData);
    (void)LocalFree(stOut.pbData);
  }
  return bOk;
}

int yw_tray_remote_asr_unprotect_key(dm_in const char *pcEnc, dm_out char *pcOut, dm_in size_t uCap)
{
  DWORD dwBinLen = 0u;
  BYTE *pu8Bin = NULL;
  DATA_BLOB stIn = {0}, stOut = {0};
  int bOk = 0;

  if ((NULL == pcOut) || (0u == uCap)) return 0;
  pcOut[0] = '\0';
  if ((NULL == pcEnc) || (0 != strncmp(pcEnc, "dpapi:", 6u)) || ('\0' == pcEnc[6])) return 0;
  if (!CryptStringToBinaryA(pcEnc + 6u, 0u, CRYPT_STRING_BASE64, NULL, &dwBinLen, NULL, NULL) ||
      (0u == dwBinLen) || (dwBinLen > 16384u))
    return 0;
  pu8Bin = (BYTE *)malloc((size_t)dwBinLen);
  if (NULL == pu8Bin) return 0;
  if (CryptStringToBinaryA(pcEnc + 6u, 0u, CRYPT_STRING_BASE64, pu8Bin, &dwBinLen, NULL, NULL))
  {
    stIn.pbData = pu8Bin;
    stIn.cbData = dwBinLen;
    if (CryptUnprotectData(&stIn, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &stOut) &&
        (NULL != stOut.pbData))
    {
      if ((size_t)stOut.cbData < uCap)
      {
        memcpy(pcOut, stOut.pbData, (size_t)stOut.cbData);
        pcOut[stOut.cbData] = '\0';
        bOk = 1;
      }
      SecureZeroMemory(stOut.pbData, (size_t)stOut.cbData);
      (void)LocalFree(stOut.pbData);
    }
  }
  SecureZeroMemory(pu8Bin, (size_t)dwBinLen);
  free(pu8Bin);
  return bOk;
}

int yw_tray_remote_asr_resolve_key_enc(dm_in const char *pcOldUrl, dm_in const char *pcNewUrl,
                                       dm_in const char *pcOldKeyEnc,
                                       dm_in const char *pcNewPlainKey, dm_in int bClearSaved,
                                       dm_out char *pcOutEnc, dm_in size_t uOutCap,
                                       dm_out wchar_t *pwErr, dm_in size_t uErrCap)
{
  yw__rasr_set_err(pwErr, uErrCap, L"");
  if ((NULL == pcOutEnc) || (0u == uOutCap)) return 0;
  pcOutEnc[0] = '\0';

  if ((NULL != pcNewPlainKey) && ('\0' != pcNewPlainKey[0]))
  {
    if (0 == yw_tray_remote_asr_validate_api_key(pcNewPlainKey, pwErr, uErrCap)) return 0;
    if (0 == yw_tray_remote_asr_protect_key(pcNewPlainKey, pcOutEnc, uOutCap))
    {
      yw__rasr_set_err(pwErr, uErrCap, L"API Key 加密保护失败或超出容量上限。");
      return 0;
    }
    return 1;
  }
  if (0 != bClearSaved) return 1;
  if ((NULL != pcOldKeyEnc) && (0 == strncmp(pcOldKeyEnc, "dpapi:", 6u)) &&
      ('\0' != pcOldKeyEnc[6]) && (0 != yw_shell_remote_asr_same_origin(pcOldUrl, pcNewUrl)))
  {
    size_t uLen = strlen(pcOldKeyEnc);
    if (uLen >= uOutCap)
    {
      yw__rasr_set_err(pwErr, uErrCap, L"已保存的密文超出容量上限，请重新输入 API Key。");
      return 0;
    }
    memcpy(pcOutEnc, pcOldKeyEnc, uLen + 1u);
  }
  return 1;
}

/* ==================== JSON 文件原子读写（委托 yw_shell_remote_asr） ==================== */

void yw_tray_remote_asr_cfg_defaults(dm_out yw_remote_asr_cfg_st *pstCfg)
{
  yw_shell_remote_asr_cfg_defaults(pstCfg);
}

int yw_tray_remote_asr_load_file(dm_in const wchar_t *pwFile,
                                 dm_out yw_remote_asr_cfg_st *pstCfg)
{
  HANDLE hFile = INVALID_HANDLE_VALUE;
  LARGE_INTEGER stSz = {0};
  char *pcBuf = NULL;
  DWORD dwRead = 0u;
  int bLoaded = 0;

  if ((NULL == pwFile) || (L'\0' == pwFile[0]) || (NULL == pstCfg)) return 0;
  yw_shell_remote_asr_cfg_defaults(pstCfg);
  hFile = CreateFileW(pwFile, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                      FILE_ATTRIBUTE_NORMAL, NULL);
  if (INVALID_HANDLE_VALUE == hFile) return 0;

  if (GetFileSizeEx(hFile, &stSz) && (stSz.QuadPart > 0) &&
      (stSz.QuadPart <= (LONGLONG)YW__RASR_JSON_MAX))
  {
    size_t uLen = (size_t)stSz.QuadPart;
    pcBuf = (char *)malloc(uLen + 1u);
    if (NULL != pcBuf)
    {
      if (ReadFile(hFile, pcBuf, (DWORD)uLen, &dwRead, NULL) && (dwRead > 0u))
      {
        pcBuf[dwRead] = '\0';
        bLoaded = yw_shell_remote_asr_parse_json(pcBuf, (size_t)dwRead, pstCfg);
      }
      SecureZeroMemory(pcBuf, uLen + 1u);
      free(pcBuf);
    }
  }
  (void)CloseHandle(hFile);
  return bLoaded;
}

static int yw__rasr_load(dm_out yw_remote_asr_cfg_st *pstCfg)
{
  wchar_t awFile[MAX_PATH * 2];

  if (NULL == pstCfg) return 0;
  yw_shell_remote_asr_cfg_defaults(pstCfg);
  if (0 == yw__rasr_get_paths(NULL, 0u, awFile, MAX_PATH * 2u, NULL, 0u)) return 0;
  return yw_tray_remote_asr_load_file(awFile, pstCfg);
}

int yw_tray_remote_asr_save_file(dm_in const wchar_t *pwFile,
                                 dm_in const yw_remote_asr_cfg_st *pstCfg)
{
  wchar_t awTmp[MAX_PATH * 2 + 8];
  char *pcJson = NULL;
  size_t uCap = 8192u;
  size_t uJsonLen = 0u;
  HANDLE hTmp = INVALID_HANDLE_VALUE;
  DWORD dwWritten = 0u;
  int bOk = 0;

  if ((NULL == pwFile) || (L'\0' == pwFile[0]) || (NULL == pstCfg)) return 0;
  if (_snwprintf(awTmp, (sizeof(awTmp) / sizeof(awTmp[0])), L"%ls.tmp", pwFile) <= 0)
    return 0;
  awTmp[(sizeof(awTmp) / sizeof(awTmp[0])) - 1u] = L'\0';

  pcJson = (char *)malloc(uCap);
  if (NULL == pcJson) return 0;
  bOk = yw_shell_remote_asr_format_json(pstCfg, pcJson, uCap);
  if (0 != bOk)
  {
    uJsonLen = strlen(pcJson);
    bOk = 0;
    hTmp = CreateFileW(awTmp, GENERIC_WRITE, 0u, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (INVALID_HANDLE_VALUE != hTmp)
    {
      if (WriteFile(hTmp, pcJson, (DWORD)uJsonLen, &dwWritten, NULL) &&
          (dwWritten == (DWORD)uJsonLen))
      {
        (void)FlushFileBuffers(hTmp);
        bOk = 1;
      }
      (void)CloseHandle(hTmp);
      if (0 != bOk)
      {
        if (!MoveFileExW(awTmp, pwFile, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        {
          (void)DeleteFileW(awTmp);
          bOk = 0;
        }
      }
      else (void)DeleteFileW(awTmp);
    }
  }
  SecureZeroMemory(pcJson, uCap);
  free(pcJson);
  return bOk;
}

int yw_tray_remote_asr_save(dm_in const yw_remote_asr_cfg_st *pstCfg)
{
  wchar_t awDir[MAX_PATH * 2], awFile[MAX_PATH * 2];
  int bOk = 0;

  if (NULL == pstCfg) return 0;
  if (0 == yw__rasr_get_paths(awDir, MAX_PATH * 2u, awFile, MAX_PATH * 2u, NULL, 0u)) return 0;
  (void)CreateDirectoryW(awDir, NULL);
  bOk = yw_tray_remote_asr_save_file(awFile, pstCfg);
  if (0 != bOk) yw_tray_remote_asr_refresh_summary();
  return bOk;
}

/* ==================== Tab 1 进阶区缓存摘要 ==================== */

void yw_tray_remote_asr_refresh_summary(void)
{
  yw_remote_asr_cfg_st stCfg;

  (void)yw__rasr_load(&stCfg);
  s_stSummary.bValid = 1;
  s_stSummary.bEnabled = (0 != stCfg.bEnabled) ? 1 : 0;
  if (0 == stCfg.bEnabled)
  {
    (void)lstrcpynW(s_stSummary.awText, L"本地离线 · Qwen3-ASR", 96);
  }
  else
  {
    wchar_t awTag[72] = {0};
    yw_shell_remote_asr_origin_st stOrig;
    if ('\0' != stCfg.acModel[0]) (void)yw_win_utf8_to_wide(stCfg.acModel, awTag, 72u);
    if ((L'\0' == awTag[0]) && (0 != yw_shell_remote_asr_parse_url(stCfg.acEndpointUrl, &stOrig, NULL, 0u)))
      (void)yw_win_utf8_to_wide(stOrig.acHostLow, awTag, 72u);
    if (L'\0' != awTag[0])
    {
      (void)_snwprintf(s_stSummary.awText, 96u, L"远端 · %ls", awTag);
      s_stSummary.awText[95] = L'\0';
    }
    else (void)lstrcpynW(s_stSummary.awText, L"远端 · 已启用", 96);
  }
  SecureZeroMemory(&stCfg, sizeof(stCfg));
}

int yw_tray_remote_asr_get_summary(dm_out wchar_t *pwOut, dm_in size_t uCap)
{
  if (0 == s_stSummary.bValid) yw_tray_remote_asr_refresh_summary();
  if ((NULL != pwOut) && (uCap > 0u)) (void)lstrcpynW(pwOut, s_stSummary.awText, (int)uCap);
  return s_stSummary.bEnabled;
}

int yw_tray_remote_asr_get_menu_info(dm_out int *pbConfiguredOut, dm_out int *pbEnabledOut,
                                     dm_out char *pcLabelUtf8, dm_in size_t uLabelCap)
{
  yw_remote_asr_cfg_st stCfg;
  char acScratch[96];
  char *pcUse = ((NULL != pcLabelUtf8) && (uLabelCap > 0u)) ? pcLabelUtf8 : acScratch;
  size_t uUseCap = ((NULL != pcLabelUtf8) && (uLabelCap > 0u)) ? uLabelCap : sizeof(acScratch);
  int bConfigured = 0;
  int bEnabled = 0;

  if (NULL != pbConfiguredOut) *pbConfiguredOut = 0;
  if (NULL != pbEnabledOut) *pbEnabledOut = 0;
  if ((NULL != pcLabelUtf8) && (uLabelCap > 0u)) pcLabelUtf8[0] = '\0';
  acScratch[0] = '\0';

  if (0 != yw__rasr_load(&stCfg))
  {
    bConfigured = yw_shell_remote_asr_format_menu_label(&stCfg, NULL, pcUse, uUseCap);
    bEnabled = ((0 != bConfigured) && (0 != stCfg.bEnabled)) ? 1 : 0;
  }
  if (NULL != pbConfiguredOut) *pbConfiguredOut = bConfigured;
  if (NULL != pbEnabledOut) *pbEnabledOut = bEnabled;
  SecureZeroMemory(&stCfg, sizeof(stCfg));
  return bConfigured;
}

int yw_tray_remote_asr_set_enabled_file(dm_in const wchar_t *pwFile, dm_in int bEnabled)
{
  yw_remote_asr_cfg_st stCfg;
  int bNorm = (0 != bEnabled) ? 1 : 0;
  int bOk = 0;

  if ((NULL == pwFile) || (L'\0' == pwFile[0])) return 0;
  if (0 == yw_tray_remote_asr_load_file(pwFile, &stCfg))
  {
    SecureZeroMemory(&stCfg, sizeof(stCfg));
    return (0 == bNorm) ? 1 : 0;
  }
  if ((0 != bNorm) && (0 == yw_shell_remote_asr_validate_url(stCfg.acEndpointUrl, NULL, 0u)))
  {
    SecureZeroMemory(&stCfg, sizeof(stCfg));
    return 0;
  }
  if (((0 != stCfg.bEnabled) ? 1 : 0) == bNorm)
  {
    SecureZeroMemory(&stCfg, sizeof(stCfg));
    return 1;
  }
  stCfg.bEnabled = bNorm;
  bOk = yw_tray_remote_asr_save_file(pwFile, &stCfg);
  SecureZeroMemory(&stCfg, sizeof(stCfg));
  return bOk;
}

int yw_tray_remote_asr_set_enabled(dm_in int bEnabled)
{
  wchar_t awFile[MAX_PATH * 2];
  int bOk = 0;

  if (0 == yw__rasr_get_paths(NULL, 0u, awFile, MAX_PATH * 2u, NULL, 0u)) return 0;
  bOk = yw_tray_remote_asr_set_enabled_file(awFile, bEnabled);
  if (0 != bOk) yw_tray_remote_asr_refresh_summary();
  return bOk;
}

/* ==================== WinHTTP 异步连通性探测（禁重定向 + 局域网直连） ==================== */

static int yw__rasr_probe_once(dm_in HINTERNET hConn, dm_in int bHttps,
                               dm_in const wchar_t *pwPath, dm_in const wchar_t *pwAuthHdr,
                               dm_out DWORD *pdwStatus, dm_out DWORD *pdwWinErr,
                               dm_out DWORD *pdwMs)
{
  HINTERNET hReq = NULL;
  ULONGLONG u64T0 = GetTickCount64();
  DWORD dwOpt = WINHTTP_DISABLE_REDIRECTS;
  DWORD dwCode = 0u, dwSz = (DWORD)sizeof(dwCode);
  int bGotResp = 0;

  *pdwStatus = 0u;
  *pdwWinErr = 0u;
  *pdwMs = 0u;
  hReq = WinHttpOpenRequest(hConn, L"GET", pwPath, NULL, WINHTTP_NO_REFERER,
                            WINHTTP_DEFAULT_ACCEPT_TYPES, (0 != bHttps) ? WINHTTP_FLAG_SECURE : 0u);
  if (NULL == hReq) { *pdwWinErr = GetLastError(); return 0; }
  (void)WinHttpSetOption(hReq, WINHTTP_OPTION_DISABLE_FEATURE, &dwOpt, (DWORD)sizeof(dwOpt));
  (void)WinHttpSetTimeouts(hReq, YW__RASR_PROBE_TIMEOUT_MS, YW__RASR_PROBE_TIMEOUT_MS,
                           YW__RASR_PROBE_TIMEOUT_MS, YW__RASR_PROBE_TIMEOUT_MS);
  if ((NULL != pwAuthHdr) && (L'\0' != pwAuthHdr[0]))
  {
    (void)WinHttpAddRequestHeaders(hReq, pwAuthHdr, (DWORD)-1L,
                                   WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
  }
  if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0u, WINHTTP_NO_REQUEST_DATA, 0u, 0u,
                         0u) &&
      WinHttpReceiveResponse(hReq, NULL))
  {
    if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &dwCode, &dwSz,
                            WINHTTP_NO_HEADER_INDEX))
    {
      *pdwStatus = dwCode;
      *pdwMs = (DWORD)(GetTickCount64() - u64T0);
      bGotResp = 1;
    }
    else *pdwWinErr = GetLastError();
  }
  else *pdwWinErr = GetLastError();
  (void)WinHttpCloseHandle(hReq);
  return bGotResp;
}

static void yw__rasr_derive_models_path(dm_in const wchar_t *pwUrlPath, dm_out wchar_t *pwOut,
                                        dm_in size_t uCap)
{
  const wchar_t *pwPos = (NULL != pwUrlPath) ? wcsstr(pwUrlPath, L"/audio/transcriptions") : NULL;

  if ((NULL != pwPos) && (pwPos > pwUrlPath))
  {
    size_t uPrefix = (size_t)(pwPos - pwUrlPath);
    if ((uPrefix + 8u) < uCap)
    {
      wmemcpy(pwOut, pwUrlPath, uPrefix);
      (void)lstrcpynW(pwOut + uPrefix, L"/models", (int)(uCap - uPrefix));
      return;
    }
  }
  (void)lstrcpynW(pwOut, L"/v1/models", (int)uCap);
}

static void yw__rasr_format_probe_result(dm_in int bGot, dm_in DWORD dwCode, dm_in DWORD dwErr,
                                         dm_in DWORD dwMs, dm_out yw_rasr_probe_res_st *pstRes)
{
  if (0 != bGot)
  {
    if ((dwCode >= 200u) && (dwCode < 300u))
    {
      pstRes->bOk = 1;
      (void)_snwprintf(pstRes->awMsg, 160u, L"已连通（%lu ms）", (unsigned long)dwMs);
    }
    else if ((301u == dwCode) || (302u == dwCode) || (303u == dwCode) || (307u == dwCode) ||
             (308u == dwCode))
      (void)_snwprintf(pstRes->awMsg, 160u, L"服务端返回重定向（HTTP %lu，已安全拦截）", (unsigned long)dwCode);
    else if ((401u == dwCode) || (403u == dwCode))
      (void)_snwprintf(pstRes->awMsg, 160u, L"鉴权失败（HTTP %lu，请检查 API Key）", (unsigned long)dwCode);
    else if ((404u == dwCode) || (405u == dwCode))
      (void)_snwprintf(pstRes->awMsg, 160u, L"服务可达但探测路径返回 HTTP %lu", (unsigned long)dwCode);
    else
      (void)_snwprintf(pstRes->awMsg, 160u, L"服务返回异常（HTTP %lu）", (unsigned long)dwCode);
  }
  else if (ERROR_WINHTTP_TIMEOUT == dwErr)
    (void)lstrcpynW(pstRes->awMsg, L"连接超时（>1.5s，请检查服务是否已启动）", 160);
  else if (ERROR_WINHTTP_CANNOT_CONNECT == dwErr)
    (void)lstrcpynW(pstRes->awMsg, L"无法连接到服务器（请检查地址与端口）", 160);
  else if (ERROR_WINHTTP_NAME_NOT_RESOLVED == dwErr)
    (void)lstrcpynW(pstRes->awMsg, L"域名或主机名无法解析", 160);
  else if (ERROR_WINHTTP_SECURE_FAILURE == dwErr)
    (void)lstrcpynW(pstRes->awMsg, L"HTTPS 证书校验失败", 160);
  else
    (void)_snwprintf(pstRes->awMsg, 160u, L"连接失败（错误码 %lu）", (unsigned long)dwErr);
  pstRes->awMsg[159] = L'\0';
}

static DWORD WINAPI yw__rasr_probe_thread(dm_io LPVOID pvParam)
{
  yw_rasr_probe_req_st *pstReq = (yw_rasr_probe_req_st *)pvParam;
  yw_rasr_probe_res_st *pstRes = NULL;
  wchar_t awUrl[YW_REMOTE_ASR_URL_MAX], awHost[256], awUrlPath[256], awModelsPath[256];
  wchar_t awAuthHdr[YW__RASR_AUTH_HDR_CAP] = {0};
  URL_COMPONENTS stComp = {0};
  HINTERNET hSess = NULL, hConn = NULL;
  DWORD dwCode = 0u, dwErr = 0u, dwMs = 0u;
  HWND hwndT = NULL;
  uint32 u32Seq = 0u;
  int bAuthBad = 0;

  if (NULL == pstReq) return 0u;
  hwndT = pstReq->hwndTarget;
  u32Seq = pstReq->u32Seq;
  pstRes = (yw_rasr_probe_res_st *)calloc(1u, sizeof(*pstRes));
  if (NULL == pstRes) { SecureZeroMemory(pstReq, sizeof(*pstReq)); free(pstReq); return 0u; }

  if ('\0' != pstReq->acApiKey[0])
  {
    wchar_t awKey[YW_REMOTE_ASR_KEY_MAX];
    if ((0 == yw_tray_remote_asr_validate_api_key(pstReq->acApiKey, pstRes->awMsg, 160u)) ||
        (yw_win_utf8_to_wide(pstReq->acApiKey, awKey, YW_REMOTE_ASR_KEY_MAX) <= 0))
      bAuthBad = 1;
    else
    {
      int iWr = _snwprintf(awAuthHdr, YW__RASR_AUTH_HDR_CAP, L"Authorization: Bearer %ls\r\n", awKey);
      if ((iWr <= 0) || ((size_t)iWr >= YW__RASR_AUTH_HDR_CAP))
      {
        awAuthHdr[0] = L'\0';
        (void)lstrcpynW(pstRes->awMsg, L"API Key 过长，无法构造鉴权头", 160);
        bAuthBad = 1;
      }
    }
    SecureZeroMemory(awKey, sizeof(awKey));
  }

  stComp.dwStructSize = (DWORD)sizeof(stComp);
  stComp.lpszHostName = awHost;
  stComp.dwHostNameLength = 256u;
  stComp.lpszUrlPath = awUrlPath;
  stComp.dwUrlPathLength = 256u;

  if ((0 == bAuthBad) && (0 != yw_tray_remote_asr_validate_url(pstReq->acUrl, pstRes->awMsg, 160u)) &&
      (yw_win_utf8_to_wide(pstReq->acUrl, awUrl, YW_REMOTE_ASR_URL_MAX) > 0) &&
      WinHttpCrackUrl(awUrl, 0u, 0u, &stComp))
  {
    int bHttps = (INTERNET_SCHEME_HTTPS == stComp.nScheme) ? 1 : 0;
    DWORD dwAccess = (0 != bHttps) ? WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY : WINHTTP_ACCESS_TYPE_NO_PROXY;
    yw__rasr_derive_models_path(awUrlPath, awModelsPath, 256u);
    hSess = WinHttpOpen(L"Yiwei/0.1", dwAccess, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0u);
    if (NULL != hSess)
    {
      (void)WinHttpSetTimeouts(hSess, YW__RASR_PROBE_TIMEOUT_MS, YW__RASR_PROBE_TIMEOUT_MS,
                               YW__RASR_PROBE_TIMEOUT_MS, YW__RASR_PROBE_TIMEOUT_MS);
      hConn = WinHttpConnect(hSess, awHost, stComp.nPort, 0u);
      if (NULL != hConn)
      {
        int bGot = yw__rasr_probe_once(hConn, bHttps, L"/health", awAuthHdr, &dwCode, &dwErr, &dwMs);
        if ((0 != bGot) && ((404u == dwCode) || (405u == dwCode)))
        {
          bGot = yw__rasr_probe_once(hConn, bHttps, awModelsPath, awAuthHdr, &dwCode, &dwErr, &dwMs);
          if ((0 != bGot) && ((404u == dwCode) || (405u == dwCode)) &&
              (0 != wcscmp(awModelsPath, L"/v1/models")))
            bGot = yw__rasr_probe_once(hConn, bHttps, L"/v1/models", awAuthHdr, &dwCode, &dwErr, &dwMs);
        }
        yw__rasr_format_probe_result(bGot, dwCode, dwErr, dwMs, pstRes);
        (void)WinHttpCloseHandle(hConn);
      }
      else (void)_snwprintf(pstRes->awMsg, 160u, L"建立连接失败（错误码 %lu）", (unsigned long)GetLastError());
      (void)WinHttpCloseHandle(hSess);
    }
    else (void)lstrcpynW(pstRes->awMsg, L"初始化网络会话失败", 160);
  }
  else if (L'\0' == pstRes->awMsg[0])
    (void)lstrcpynW(pstRes->awMsg, L"接口地址解析失败", 160);

  pstRes->awMsg[159] = L'\0';
  SecureZeroMemory(awAuthHdr, sizeof(awAuthHdr));
  SecureZeroMemory(pstReq, sizeof(*pstReq));
  free(pstReq);
  if ((NULL == hwndT) ||
      (!PostMessageW(hwndT, YW__WM_RASR_PROBE_DONE, (WPARAM)u32Seq, (LPARAM)pstRes)))
    free(pstRes);
  return 0u;
}

/* ==================== 独立配置弹窗 GDI / 布局 / 交互 ==================== */

static void yw__rasr_free_gdi(dm_io yw_rasr_dlg_st *pstD)
{
  if (NULL != pstD->hFont) { (void)DeleteObject(pstD->hFont); pstD->hFont = NULL; }
  if (NULL != pstD->hFontSub) { (void)DeleteObject(pstD->hFontSub); pstD->hFontSub = NULL; }
  if (NULL != pstD->hFontBtn) { (void)DeleteObject(pstD->hFontBtn); pstD->hFontBtn = NULL; }
  if (NULL != pstD->hBgBr) { (void)DeleteObject(pstD->hBgBr); pstD->hBgBr = NULL; }
  if (NULL != pstD->hEditBr) { (void)DeleteObject(pstD->hEditBr); pstD->hEditBr = NULL; }
}

static void yw__rasr_sync_gdi(dm_io yw_rasr_dlg_st *pstD)
{
  COLORREF crBg = (0 != pstD->bDark) ? RGB(0x25, 0x27, 0x2B)
                                     : YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_PAPER_HEX);
  COLORREF crEd = (0 != pstD->bDark) ? RGB(0x32, 0x35, 0x3B)
                                     : YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_WARM_GRAY_HEX);
  HWND ahCtrls[12];
  int iK = 0;

  yw__rasr_free_gdi(pstD);
  pstD->hFont = yw_tray_aux_font(pstD->hwnd, 13, FW_NORMAL);
  pstD->hFontSub = yw_tray_aux_font(pstD->hwnd, 12, FW_NORMAL);
  pstD->hFontBtn = yw_tray_aux_font(pstD->hwnd, 13, FW_MEDIUM);
  pstD->hBgBr = CreateSolidBrush(crBg);
  pstD->hEditBr = CreateSolidBrush(crEd);

  ahCtrls[0] = pstD->hwndEnabled;   ahCtrls[1] = pstD->hwndLblUrl;      ahCtrls[2] = pstD->hwndUrl;
  ahCtrls[3] = pstD->hwndLblModel;  ahCtrls[4] = pstD->hwndModel;       ahCtrls[5] = pstD->hwndLblKey;
  ahCtrls[6] = pstD->hwndApiKey;    ahCtrls[7] = pstD->hwndFallback;    ahCtrls[8] = pstD->hwndBtnTest;
  ahCtrls[9] = pstD->hwndBtnSave;   ahCtrls[10] = pstD->hwndBtnCancel;  ahCtrls[11] = pstD->hwndBtnClearKey;
  for (iK = 0; iK < 12; iK++)
  {
    if ((NULL != ahCtrls[iK]) && (NULL != pstD->hFont))
      (void)SendMessageW(ahCtrls[iK], WM_SETFONT, (WPARAM)pstD->hFont, TRUE);
  }
  if ((NULL != pstD->hwndStatus) && (NULL != pstD->hFontSub))
    (void)SendMessageW(pstD->hwndStatus, WM_SETFONT, (WPARAM)pstD->hFontSub, TRUE);
}

static void yw__rasr_layout(dm_io yw_rasr_dlg_st *pstD)
{
  HWND hw = pstD->hwnd;
  RECT rcCli;
  int iPad = yw_tray_aux_scale(hw, 18), iY = yw_tray_aux_scale(hw, 14);
  int iLblH = yw_tray_aux_scale(hw, 18), iEdH = yw_tray_aux_scale(hw, 26);
  int iChkH = yw_tray_aux_scale(hw, 24), iBtnH = yw_tray_aux_scale(hw, 28);
  int iBtnW = yw_tray_aux_scale(hw, 72), iTestW = yw_tray_aux_scale(hw, 86);
  int iClrW = yw_tray_aux_scale(hw, 66), iGap = yw_tray_aux_scale(hw, 8), iCtrlW = 0;

  if (NULL == hw) return;
  (void)GetClientRect(hw, &rcCli);
  iCtrlW = (rcCli.right - rcCli.left) - (iPad * 2);
  if (iCtrlW < 120) iCtrlW = yw_tray_aux_scale(hw, YW__RASR_W_DIP - 36);

  if (NULL != pstD->hwndEnabled) (void)MoveWindow(pstD->hwndEnabled, iPad, iY, iCtrlW, iChkH, TRUE);
  iY += yw_tray_aux_scale(hw, 32);
  if (NULL != pstD->hwndLblUrl) (void)MoveWindow(pstD->hwndLblUrl, iPad, iY, iCtrlW, iLblH, TRUE);
  iY += yw_tray_aux_scale(hw, 20);
  if (NULL != pstD->hwndUrl) (void)MoveWindow(pstD->hwndUrl, iPad, iY, iCtrlW, iEdH, TRUE);
  iY += yw_tray_aux_scale(hw, 34);
  if (NULL != pstD->hwndLblModel) (void)MoveWindow(pstD->hwndLblModel, iPad, iY, iCtrlW, iLblH, TRUE);
  iY += yw_tray_aux_scale(hw, 20);
  if (NULL != pstD->hwndModel) (void)MoveWindow(pstD->hwndModel, iPad, iY, iCtrlW, iEdH, TRUE);
  iY += yw_tray_aux_scale(hw, 34);
  if (NULL != pstD->hwndLblKey)
    (void)MoveWindow(pstD->hwndLblKey, iPad, iY, iCtrlW - iClrW - iGap, iLblH, TRUE);
  if (NULL != pstD->hwndBtnClearKey)
    (void)MoveWindow(pstD->hwndBtnClearKey, iPad + iCtrlW - iClrW, iY - 1, iClrW, iLblH + 2, TRUE);
  iY += yw_tray_aux_scale(hw, 20);
  if (NULL != pstD->hwndApiKey) (void)MoveWindow(pstD->hwndApiKey, iPad, iY, iCtrlW, iEdH, TRUE);
  iY += yw_tray_aux_scale(hw, 36);
  if (NULL != pstD->hwndFallback) (void)MoveWindow(pstD->hwndFallback, iPad, iY, iCtrlW, iChkH, TRUE);
  iY += yw_tray_aux_scale(hw, 30);
  if (NULL != pstD->hwndStatus)
    (void)MoveWindow(pstD->hwndStatus, iPad, iY, iCtrlW, yw_tray_aux_scale(hw, 22), TRUE);
  iY += yw_tray_aux_scale(hw, 28);
  if (NULL != pstD->hwndBtnTest) (void)MoveWindow(pstD->hwndBtnTest, iPad, iY, iTestW, iBtnH, TRUE);
  if (NULL != pstD->hwndBtnCancel)
    (void)MoveWindow(pstD->hwndBtnCancel, iPad + iCtrlW - iBtnW, iY, iBtnW, iBtnH, TRUE);
  if (NULL != pstD->hwndBtnSave)
    (void)MoveWindow(pstD->hwndBtnSave, iPad + iCtrlW - (iBtnW * 2) - iGap, iY, iBtnW, iBtnH, TRUE);
}

static void yw__rasr_set_status(dm_io yw_rasr_dlg_st *pstD, dm_in yw_rasr_status_kind_et eKind,
                                dm_in const wchar_t *pwMsg)
{
  pstD->eStatusKind = eKind;
  (void)lstrcpynW(pstD->awStatus, (NULL != pwMsg) ? pwMsg : L"", 160);
  if (NULL != pstD->hwndStatus)
  {
    (void)SetWindowTextW(pstD->hwndStatus, pstD->awStatus);
    (void)InvalidateRect(pstD->hwndStatus, NULL, TRUE);
  }
}

static void yw__rasr_draw_checkbox(dm_in const yw_rasr_dlg_st *pstD, dm_in const DRAWITEMSTRUCT *pDis,
                                   dm_in int bChecked, dm_in const wchar_t *pwText)
{
  HDC hdc = pDis->hDC;
  RECT rc = pDis->rcItem;
  int iBox = yw_tray_aux_scale(pstD->hwnd, 15), iCy = (rc.top + rc.bottom) / 2;
  RECT rcBox = {rc.left + 1, iCy - (iBox / 2), rc.left + 1 + iBox, iCy - (iBox / 2) + iBox};
  RECT rcTxt = {rcBox.right + yw_tray_aux_scale(pstD->hwnd, 8), rc.top, rc.right, rc.bottom};
  COLORREF crBg = (0 != pstD->bDark) ? RGB(0x25, 0x27, 0x2B)
                                     : YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_PAPER_HEX);
  COLORREF crInk = (0 != pstD->bDark) ? RGB(0xF2, 0xF2, 0xF0)
                                      : YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_INK_HEX);
  COLORREF crBd = (0 != bChecked) ? RGB(0xD9, 0x9B, 0x00)
                                  : ((0 != pstD->bDark) ? RGB(0x64, 0x6B, 0x73) : RGB(0xB8, 0xB6, 0xB0));
  COLORREF crBoxBg = (0 != bChecked) ? YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_REED_GOLD_HEX)
                                     : ((0 != pstD->bDark) ? RGB(0x32, 0x35, 0x3B)
                                                           : YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_PAPER_HEX));
  HBRUSH hBg = CreateSolidBrush(crBg), hBoxBr = CreateSolidBrush(crBoxBg);
  HPEN hBoxPen = CreatePen(PS_SOLID, 1, crBd);
  HGDIOBJ hOldB = NULL, hOldP = NULL, hOldF = SelectObject(hdc, pstD->hFont);
  int iRad = yw_tray_aux_scale(pstD->hwnd, 3);

  (void)FillRect(hdc, &rc, hBg);
  hOldB = SelectObject(hdc, hBoxBr);
  hOldP = SelectObject(hdc, hBoxPen);
  (void)RoundRect(hdc, rcBox.left, rcBox.top, rcBox.right, rcBox.bottom, iRad * 2, iRad * 2);
  if (0 != bChecked)
  {
    HPEN hCk = CreatePen(PS_SOLID, yw_tray_aux_scale(pstD->hwnd, 2),
                         YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_INK_HEX));
    HGDIOBJ hPrevP = SelectObject(hdc, hCk);
    int iW = rcBox.right - rcBox.left, iH = rcBox.bottom - rcBox.top;
    (void)MoveToEx(hdc, rcBox.left + (iW * 24) / 100, rcBox.top + (iH * 52) / 100, NULL);
    (void)LineTo(hdc, rcBox.left + (iW * 44) / 100, rcBox.top + (iH * 72) / 100);
    (void)LineTo(hdc, rcBox.left + (iW * 78) / 100, rcBox.top + (iH * 30) / 100);
    (void)SelectObject(hdc, hPrevP);
    (void)DeleteObject(hCk);
  }
  (void)SelectObject(hdc, hOldP);
  (void)SelectObject(hdc, hOldB);
  (void)SetBkMode(hdc, TRANSPARENT);
  (void)SetTextColor(hdc, crInk);
  (void)DrawTextW(hdc, pwText, -1, &rcTxt, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
  if (0u != (pDis->itemState & ODS_FOCUS)) (void)DrawFocusRect(hdc, &rcTxt);
  (void)SelectObject(hdc, hOldF);
  (void)DeleteObject(hBoxPen);
  (void)DeleteObject(hBoxBr);
  (void)DeleteObject(hBg);
}

static void yw__rasr_draw_button(dm_in const yw_rasr_dlg_st *pstD, dm_in const DRAWITEMSTRUCT *pDis,
                                 dm_in const wchar_t *pwText, dm_in int bPrimary, dm_in int bSubtle)
{
  int bDis = (0u != (pDis->itemState & ODS_DISABLED)) ? 1 : 0;
  COLORREF crBg = (0 != bPrimary) ? YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_REED_GOLD_HEX)
                                  : ((0 != pstD->bDark) ? RGB(0x36, 0x3A, 0x40) : RGB(0xF0, 0xEF, 0xEB));
  COLORREF crFg = (0 != bDis)
                      ? ((0 != pstD->bDark) ? RGB(0x7E, 0x85, 0x8C) : RGB(0x9A, 0x9B, 0x9E))
                      : ((0 != bPrimary)
                             ? YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_INK_HEX)
                             : ((0 != bSubtle)
                                    ? ((0 != pstD->bDark) ? RGB(0xE5, 0x6B, 0x6F)
                                                          : YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_ALERT_RED_HEX))
                                    : ((0 != pstD->bDark) ? RGB(0xF2, 0xF2, 0xF0)
                                                          : YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_INK_HEX))));
  COLORREF crBd = (0 != bPrimary) ? RGB(0xD9, 0x9B, 0x00)
                                  : ((0 != pstD->bDark) ? RGB(0x45, 0x4B, 0x52) : RGB(0xD8, 0xD6, 0xD0));
  HBRUSH hClear = CreateSolidBrush((0 != pstD->bDark) ? RGB(0x25, 0x27, 0x2B)
                                                      : YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_PAPER_HEX));

  (void)FillRect(pDis->hDC, &pDis->rcItem, hClear);
  (void)DeleteObject(hClear);
  (void)SetBkMode(pDis->hDC, TRANSPARENT);
  yw_tray_aux_draw_btn(pDis->hDC, pstD->hwnd, pDis->rcItem, pwText, crBg, crFg, crBd,
                       (0 != bSubtle) ? pstD->hFontSub : pstD->hFontBtn);
  if (0u != (pDis->itemState & ODS_FOCUS))
  {
    RECT rcFoc = pDis->rcItem;
    (void)InflateRect(&rcFoc, -3, -3);
    (void)DrawFocusRect(pDis->hDC, &rcFoc);
  }
}

static int yw__rasr_read_plain_key_edit(dm_in HWND hwndEdit, dm_out char *pcOut, dm_in size_t uCap,
                                        dm_out wchar_t *pwErr, dm_in size_t uErrCap)
{
  wchar_t awKey[YW_REMOTE_ASR_KEY_MAX + 16u] = {0};
  int iWLen = 0, iNeed = 0;

  yw__rasr_set_err(pwErr, uErrCap, L"");
  if ((NULL == pcOut) || (0u == uCap)) return 0;
  pcOut[0] = '\0';
  if (NULL == hwndEdit) return 1;

  iWLen = GetWindowTextW(hwndEdit, awKey, (int)(YW_REMOTE_ASR_KEY_MAX + 16u));
  if (iWLen <= 0) { SecureZeroMemory(awKey, sizeof(awKey)); return 1; }
  if (iWLen >= (int)(YW_REMOTE_ASR_KEY_MAX + 15u))
  {
    SecureZeroMemory(awKey, sizeof(awKey));
    yw__rasr_set_err(pwErr, uErrCap, L"API Key 过长（最多 511 字节）。");
    return 0;
  }
  iNeed = WideCharToMultiByte(CP_UTF8, 0u, awKey, -1, NULL, 0, NULL, NULL);
  if ((iNeed <= 0) || ((size_t)iNeed > uCap) || ((size_t)iNeed > YW_REMOTE_ASR_KEY_MAX))
  {
    SecureZeroMemory(awKey, sizeof(awKey));
    yw__rasr_set_err(pwErr, uErrCap, L"API Key 过长（最多 511 字节）。");
    return 0;
  }
  if (0 == WideCharToMultiByte(CP_UTF8, 0u, awKey, -1, pcOut, (int)uCap, NULL, NULL))
  {
    pcOut[0] = '\0';
    SecureZeroMemory(awKey, sizeof(awKey));
    yw__rasr_set_err(pwErr, uErrCap, L"API Key 编码无效。");
    return 0;
  }
  SecureZeroMemory(awKey, sizeof(awKey));
  yw__rasr_trim_spaces(pcOut);
  return yw_tray_remote_asr_validate_api_key(pcOut, pwErr, uErrCap);
}

static void yw__rasr_start_probe(dm_io yw_rasr_dlg_st *pstD)
{
  wchar_t awUrl[YW_REMOTE_ASR_URL_MAX] = {0}, awErr[160];
  char acUrl[YW_REMOTE_ASR_URL_MAX];
  yw_rasr_probe_req_st *pstReq = NULL;
  HANDLE hTh = NULL;

  if (0 != pstD->bProbing) return;
  if (NULL != pstD->hwndUrl) (void)GetWindowTextW(pstD->hwndUrl, awUrl, (int)YW_REMOTE_ASR_URL_MAX);
  (void)yw_win_wide_to_utf8(awUrl, acUrl, sizeof(acUrl));
  yw__rasr_trim_spaces(acUrl);
  if (0 == yw_tray_remote_asr_validate_url(acUrl, awErr, 160u))
  {
    yw__rasr_set_status(pstD, YW_RASR_ST_ERR, awErr);
    return;
  }

  pstReq = (yw_rasr_probe_req_st *)calloc(1u, sizeof(*pstReq));
  if (NULL == pstReq) { yw__rasr_set_status(pstD, YW_RASR_ST_ERR, L"内存不足，无法发起探测。"); return; }
  pstD->u32ProbeSeq++;
  pstReq->hwndTarget = pstD->hwnd;
  pstReq->u32Seq = pstD->u32ProbeSeq;
  (void)snprintf(pstReq->acUrl, sizeof(pstReq->acUrl), "%s", acUrl);

  if (0 == yw__rasr_read_plain_key_edit(pstD->hwndApiKey, pstReq->acApiKey, sizeof(pstReq->acApiKey),
                                        awErr, 160u))
  {
    SecureZeroMemory(pstReq, sizeof(*pstReq));
    free(pstReq);
    yw__rasr_set_status(pstD, YW_RASR_ST_ERR, awErr);
    return;
  }
  /* 仅当未标记清除且同源（scheme+host+port 一致）时才解密沿用旧 Key，绝不把云端 Key 发往局域网 */
  if (('\0' == pstReq->acApiKey[0]) && (0 == pstD->bClearSavedKey) &&
      ('\0' != pstD->stLoadedCfg.acApiKeyEnc[0]) &&
      (0 != yw_shell_remote_asr_same_origin(pstD->stLoadedCfg.acEndpointUrl, acUrl)))
  {
    (void)yw_tray_remote_asr_unprotect_key(pstD->stLoadedCfg.acApiKeyEnc, pstReq->acApiKey,
                                           sizeof(pstReq->acApiKey));
  }

  pstD->bProbing = 1;
  if (NULL != pstD->hwndBtnTest) (void)EnableWindow(pstD->hwndBtnTest, FALSE);
  yw__rasr_set_status(pstD, YW_RASR_ST_INFO, L"正在测试连接…");

  hTh = CreateThread(NULL, 0u, yw__rasr_probe_thread, pstReq, 0u, NULL);
  if (NULL != hTh) { (void)CloseHandle(hTh); }
  else
  {
    SecureZeroMemory(pstReq, sizeof(*pstReq));
    free(pstReq);
    pstD->bProbing = 0;
    if (NULL != pstD->hwndBtnTest) (void)EnableWindow(pstD->hwndBtnTest, TRUE);
    yw__rasr_set_status(pstD, YW_RASR_ST_ERR, L"创建测试线程失败。");
  }
}

static void yw__rasr_on_save(dm_io yw_rasr_dlg_st *pstD)
{
  wchar_t awUrl[YW_REMOTE_ASR_URL_MAX] = {0}, awModel[YW_REMOTE_ASR_MODEL_MAX] = {0}, awErr[160];
  char acPlainKey[YW_REMOTE_ASR_KEY_MAX] = {0};
  yw_remote_asr_cfg_st stNew;
  yw_remote_asr_changed_fn pfCb = pstD->pfOnChanged;
  void *pvUser = pstD->pvUser;

  yw_tray_remote_asr_cfg_defaults(&stNew);
  stNew.bEnabled = (0 != pstD->bEnabled) ? 1 : 0;
  stNew.bFallbackLocal = (0 != pstD->bFallback) ? 1 : 0;
  stNew.i32TimeoutMs = yw_shell_remote_asr_clamp_timeout_ms(pstD->stLoadedCfg.i32TimeoutMs);
  yw_shell_remote_asr_sanitize_field(pstD->stLoadedCfg.acPartialModel, stNew.acPartialModel,
                                     sizeof(stNew.acPartialModel));
  if (NULL != pstD->hwndUrl) (void)GetWindowTextW(pstD->hwndUrl, awUrl, (int)YW_REMOTE_ASR_URL_MAX);
  if (NULL != pstD->hwndModel) (void)GetWindowTextW(pstD->hwndModel, awModel, (int)YW_REMOTE_ASR_MODEL_MAX);
  (void)yw_win_wide_to_utf8(awUrl, stNew.acEndpointUrl, sizeof(stNew.acEndpointUrl));
  (void)yw_win_wide_to_utf8(awModel, stNew.acModel, sizeof(stNew.acModel));
  yw__rasr_trim_spaces(stNew.acEndpointUrl);
  yw__rasr_trim_spaces(stNew.acModel);

  if (((0 != stNew.bEnabled) || ('\0' != stNew.acEndpointUrl[0])) &&
      (0 == yw_tray_remote_asr_validate_url(stNew.acEndpointUrl, awErr, 160u)))
  {
    yw__rasr_set_status(pstD, YW_RASR_ST_ERR, awErr);
    (void)MessageBoxW(pstD->hwnd, awErr, L"远端语音服务", MB_OK | MB_ICONWARNING);
    return;
  }
  if (0 == yw__rasr_read_plain_key_edit(pstD->hwndApiKey, acPlainKey, sizeof(acPlainKey), awErr, 160u))
  {
    SecureZeroMemory(acPlainKey, sizeof(acPlainKey));
    yw__rasr_set_status(pstD, YW_RASR_ST_ERR, awErr);
    (void)MessageBoxW(pstD->hwnd, awErr, L"远端语音服务", MB_OK | MB_ICONWARNING);
    return;
  }
  {
    int bRes = yw_tray_remote_asr_resolve_key_enc(
        pstD->stLoadedCfg.acEndpointUrl, stNew.acEndpointUrl, pstD->stLoadedCfg.acApiKeyEnc,
        acPlainKey, pstD->bClearSavedKey, stNew.acApiKeyEnc, sizeof(stNew.acApiKeyEnc), awErr, 160u);
    SecureZeroMemory(acPlainKey, sizeof(acPlainKey));
    if (0 == bRes)
    {
      yw__rasr_set_status(pstD, YW_RASR_ST_ERR, awErr);
      (void)MessageBoxW(pstD->hwnd, awErr, L"远端语音服务", MB_OK | MB_ICONWARNING);
      return;
    }
  }
  if (0 == yw_tray_remote_asr_save(&stNew))
  {
    SecureZeroMemory(&stNew, sizeof(stNew));
    yw__rasr_set_status(pstD, YW_RASR_ST_ERR, L"写入配置文件失败，请检查本地目录权限。");
    return;
  }
  SecureZeroMemory(&stNew, sizeof(stNew));
  yw_tray_remote_asr_close_dialog();
  if (NULL != pfCb) pfCb(pvUser);
}

static LRESULT CALLBACK yw__rasr_child_subproc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  yw_rasr_dlg_st *pstD = (yw_rasr_dlg_st *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

  if (NULL != pstD)
  {
    int bIsEdit = ((hwnd == pstD->hwndUrl) || (hwnd == pstD->hwndModel) ||
                   (hwnd == pstD->hwndApiKey)) ? 1 : 0;
    if (WM_KEYDOWN == uMsg)
    {
      if (VK_ESCAPE == wParam)
      { (void)PostMessageW(pstD->hwnd, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0); return 0; }
      if (VK_TAB == wParam)
      {
        HWND hNext = GetNextDlgTabItem(pstD->hwnd, hwnd,
                                       (0 != (GetKeyState(VK_SHIFT) & 0x8000)) ? TRUE : FALSE);
        if (NULL != hNext) (void)SetFocus(hNext);
        return 0;
      }
      if ((0 != bIsEdit) && (VK_RETURN == wParam))
      { (void)PostMessageW(pstD->hwnd, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0); return 0; }
    }
    if ((WM_CHAR == uMsg) &&
        ((VK_ESCAPE == wParam) || (VK_TAB == wParam) || ((0 != bIsEdit) && (VK_RETURN == wParam))))
      return 0;
    if ((0 != bIsEdit) && (NULL != pstD->pfnOrigEditProc))
      return CallWindowProcW(pstD->pfnOrigEditProc, hwnd, uMsg, wParam, lParam);
    if ((0 == bIsEdit) && (NULL != pstD->pfnOrigBtnProc))
      return CallWindowProcW(pstD->pfnOrigBtnProc, hwnd, uMsg, wParam, lParam);
  }
  return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static void yw__rasr_subclass_ctrl(dm_io yw_rasr_dlg_st *pstD, dm_in HWND hwndCtrl, dm_in int bEdit)
{
  WNDPROC pfPrev = NULL;

  if (NULL == hwndCtrl) return;
  (void)SetWindowLongPtrW(hwndCtrl, GWLP_USERDATA, (LONG_PTR)pstD);
  pfPrev = (WNDPROC)(LONG_PTR)SetWindowLongPtrW(hwndCtrl, GWLP_WNDPROC,
                                                (LONG_PTR)yw__rasr_child_subproc);
  if ((0 != bEdit) && (NULL == pstD->pfnOrigEditProc) && (NULL != pfPrev) &&
      (pfPrev != yw__rasr_child_subproc))
    pstD->pfnOrigEditProc = pfPrev;
  else if ((0 == bEdit) && (NULL == pstD->pfnOrigBtnProc) && (NULL != pfPrev) &&
           (pfPrev != yw__rasr_child_subproc))
    pstD->pfnOrigBtnProc = pfPrev;
}

static LRESULT CALLBACK yw__rasr_wnd_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  yw_rasr_dlg_st *pstD = (yw_rasr_dlg_st *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

  if (WM_NCCREATE == uMsg)
  {
    CREATESTRUCTW *pstCs = (CREATESTRUCTW *)lParam;
    if (NULL != pstCs) (void)SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)pstCs->lpCreateParams);
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
  }
  if (NULL == pstD) return DefWindowProcW(hwnd, uMsg, wParam, lParam);

  switch (uMsg)
  {
  case WM_ERASEBKGND:
  {
    RECT rc;
    if (NULL == pstD->hBgBr) yw__rasr_sync_gdi(pstD);
    (void)GetClientRect(hwnd, &rc);
    (void)FillRect((HDC)wParam, &rc, pstD->hBgBr);
    return 1;
  }
  case WM_CTLCOLORSTATIC:
  case WM_CTLCOLORDLG:
  {
    COLORREF crTxt = (0 != pstD->bDark) ? RGB(0xF2, 0xF2, 0xF0)
                                        : YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_INK_HEX);
    COLORREF crBg = (0 != pstD->bDark) ? RGB(0x25, 0x27, 0x2B)
                                       : YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_PAPER_HEX);
    if ((HWND)lParam == pstD->hwndStatus)
    {
      if (YW_RASR_ST_OK == pstD->eStatusKind)
        crTxt = (0 != pstD->bDark) ? RGB(0x4C, 0xC3, 0x7A) : RGB(0x23, 0x86, 0x47);
      else if (YW_RASR_ST_ERR == pstD->eStatusKind)
        crTxt = (0 != pstD->bDark) ? RGB(0xE5, 0x6B, 0x6F)
                                   : YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_ALERT_RED_HEX);
      else
        crTxt = (0 != pstD->bDark) ? RGB(0x9D, 0xA4, 0xA9) : RGB(0x61, 0x64, 0x69);
    }
    (void)SetTextColor((HDC)wParam, crTxt);
    (void)SetBkColor((HDC)wParam, crBg);
    return (LRESULT)pstD->hBgBr;
  }
  case WM_CTLCOLOREDIT:
    (void)SetTextColor((HDC)wParam, (0 != pstD->bDark) ? RGB(0xF2, 0xF2, 0xF0)
                                                       : YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_INK_HEX));
    (void)SetBkColor((HDC)wParam, (0 != pstD->bDark) ? RGB(0x32, 0x35, 0x3B)
                                                     : YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_WARM_GRAY_HEX));
    return (LRESULT)pstD->hEditBr;
  case WM_DRAWITEM:
  {
    const DRAWITEMSTRUCT *pDis = (const DRAWITEMSTRUCT *)lParam;
    if (NULL != pDis)
    {
      if (YW__IDC_ENABLED == (int)pDis->CtlID)
      { yw__rasr_draw_checkbox(pstD, pDis, pstD->bEnabled, L"启用远端 OpenAI 兼容语音服务（本机 0 显存/内存）"); return TRUE; }
      if (YW__IDC_FALLBACK == (int)pDis->CtlID)
      { yw__rasr_draw_checkbox(pstD, pDis, pstD->bFallback, L"连接失败或超时自动回退本地离线模型"); return TRUE; }
      if (YW__IDC_CLEAR_KEY == (int)pDis->CtlID)
      { yw__rasr_draw_button(pstD, pDis, L"清除 Key", 0, 1); return TRUE; }
      if (YW__IDC_TEST == (int)pDis->CtlID)
      { yw__rasr_draw_button(pstD, pDis, (0 != pstD->bProbing) ? L"测试中…" : L"测试连接", 0, 0); return TRUE; }
      if (IDOK == (int)pDis->CtlID)
      { yw__rasr_draw_button(pstD, pDis, L"保存", 1, 0); return TRUE; }
      if (IDCANCEL == (int)pDis->CtlID)
      { yw__rasr_draw_button(pstD, pDis, L"取消", 0, 0); return TRUE; }
    }
    break;
  }
  case WM_DPICHANGED:
  {
    const RECT *prc = (const RECT *)lParam;
    if (NULL != prc)
      (void)SetWindowPos(hwnd, NULL, prc->left, prc->top, prc->right - prc->left,
                         prc->bottom - prc->top, SWP_NOZORDER | SWP_NOACTIVATE);
    yw__rasr_sync_gdi(pstD);
    yw__rasr_layout(pstD);
    (void)InvalidateRect(hwnd, NULL, TRUE);
    return 0;
  }
  case WM_KEYDOWN:
    if (VK_ESCAPE == wParam) { yw_tray_remote_asr_close_dialog(); return 0; }
    break;
  case YW__WM_RASR_PROBE_DONE:
  {
    yw_rasr_probe_res_st *pstRes = (yw_rasr_probe_res_st *)lParam;
    if (NULL != pstRes)
    {
      if ((uint32)wParam == pstD->u32ProbeSeq)
      {
        pstD->bProbing = 0;
        if (NULL != pstD->hwndBtnTest)
        { (void)EnableWindow(pstD->hwndBtnTest, TRUE); (void)InvalidateRect(pstD->hwndBtnTest, NULL, TRUE); }
        yw__rasr_set_status(pstD, (0 != pstRes->bOk) ? YW_RASR_ST_OK : YW_RASR_ST_ERR, pstRes->awMsg);
      }
      free(pstRes);
    }
    return 0;
  }
  case WM_COMMAND:
  {
    int iId = LOWORD(wParam);
    if (YW__IDC_ENABLED == iId)
    { pstD->bEnabled = !pstD->bEnabled; if (NULL != pstD->hwndEnabled) (void)InvalidateRect(pstD->hwndEnabled, NULL, TRUE); return 0; }
    if (YW__IDC_FALLBACK == iId)
    { pstD->bFallback = !pstD->bFallback; if (NULL != pstD->hwndFallback) (void)InvalidateRect(pstD->hwndFallback, NULL, TRUE); return 0; }
    if (YW__IDC_CLEAR_KEY == iId)
    {
      pstD->bClearSavedKey = 1;
      if (NULL != pstD->hwndApiKey)
      {
        (void)SetWindowTextW(pstD->hwndApiKey, L"");
        (void)SendMessageW(pstD->hwndApiKey, EM_SETCUEBANNER, TRUE, (LPARAM)L"已标记清除（点保存生效）");
      }
      if (NULL != pstD->hwndBtnClearKey) (void)ShowWindow(pstD->hwndBtnClearKey, SW_HIDE);
      yw__rasr_set_status(pstD, YW_RASR_ST_INFO, L"已标记清除已存 API Key，点保存后生效");
      return 0;
    }
    if (YW__IDC_TEST == iId) { yw__rasr_start_probe(pstD); return 0; }
    if (IDOK == iId) { yw__rasr_on_save(pstD); return 0; }
    if (IDCANCEL == iId) { yw_tray_remote_asr_close_dialog(); return 0; }
    break;
  }
  case WM_CLOSE:
    yw_tray_remote_asr_close_dialog();
    return 0;
  case WM_NCDESTROY:
    yw__rasr_free_gdi(pstD);
    if (s_pstDlg == pstD) s_pstDlg = NULL;
    (void)SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    SecureZeroMemory(pstD, sizeof(*pstD));
    free(pstD);
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
  default:
    break;
  }
  return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static HWND yw__rasr_ctrl(dm_io yw_rasr_dlg_st *pstD, dm_in const wchar_t *pwCls,
                          dm_in const wchar_t *pwTxt, dm_in DWORD dwEx, dm_in DWORD dwSt,
                          dm_in INT_PTR iId)
{
  return CreateWindowExW(dwEx, pwCls, pwTxt, WS_CHILD | WS_VISIBLE | dwSt, 0, 0, 10, 10,
                         pstD->hwnd, (HMENU)iId, pstD->hInst, NULL);
}

void yw_tray_remote_asr_show_dialog(dm_in HINSTANCE hInst, dm_in HWND hwndOwner,
                                    dm_in yw_remote_asr_changed_fn pfOnChanged, dm_io void *pvUser)
{
  yw_rasr_dlg_st *pstD = NULL;
  WNDCLASSEXW stWc = {0};
  DWORD dwStyle = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE;
  DWORD dwExStyle = WS_EX_TOPMOST | WS_EX_TOOLWINDOW;
  RECT rcWin;
  HMONITOR hMon = NULL;
  MONITORINFO stMi = {sizeof(MONITORINFO)};
  int iW = 0, iH = 0, iX = 120, iY = 120, bHasKey = 0;
  wchar_t awBuf[YW_REMOTE_ASR_URL_MAX];

  if ((NULL != s_pstDlg) && (NULL != s_pstDlg->hwnd))
  {
    s_pstDlg->pfOnChanged = pfOnChanged;
    s_pstDlg->pvUser = pvUser;
    (void)SetForegroundWindow(s_pstDlg->hwnd);
    return;
  }
  pstD = (yw_rasr_dlg_st *)calloc(1u, sizeof(*pstD));
  if (NULL == pstD) return;

  pstD->hInst = hInst; pstD->hwndOwner = hwndOwner; pstD->pfOnChanged = pfOnChanged; pstD->pvUser = pvUser;
  pstD->bDark = (0 == yw_win_is_apps_light()) ? 1 : 0;
  (void)yw__rasr_load(&pstD->stLoadedCfg);
  pstD->bEnabled = (0 != pstD->stLoadedCfg.bEnabled) ? 1 : 0;
  pstD->bFallback = (0 != pstD->stLoadedCfg.bFallbackLocal) ? 1 : 0;
  bHasKey = (0 == strncmp(pstD->stLoadedCfg.acApiKeyEnc, "dpapi:", 6u)) && ('\0' != pstD->stLoadedCfg.acApiKeyEnc[6]);

  stWc.cbSize = (UINT)sizeof(stWc); stWc.style = CS_HREDRAW | CS_VREDRAW;
  stWc.lpfnWndProc = yw__rasr_wnd_proc; stWc.hInstance = hInst;
  stWc.hCursor = LoadCursorW(NULL, IDC_ARROW); stWc.lpszClassName = YW__RASR_CLASS;
  (void)RegisterClassExW(&stWc);

  SetRect(&rcWin, 0, 0, yw_tray_aux_scale(hwndOwner, YW__RASR_W_DIP),
          yw_tray_aux_scale(hwndOwner, YW__RASR_H_DIP));
  (void)AdjustWindowRectEx(&rcWin, dwStyle, FALSE, dwExStyle);
  iW = rcWin.right - rcWin.left;
  iH = rcWin.bottom - rcWin.top;

  if (NULL != hwndOwner) hMon = MonitorFromWindow(hwndOwner, MONITOR_DEFAULTTONEAREST);
  else { POINT pt = {0, 0}; (void)GetCursorPos(&pt); hMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST); }
  if ((NULL != hMon) && GetMonitorInfoW(hMon, &stMi))
  {
    iX = stMi.rcWork.left + ((stMi.rcWork.right - stMi.rcWork.left) - iW) / 2;
    iY = stMi.rcWork.top + ((stMi.rcWork.bottom - stMi.rcWork.top) - iH) / 2;
    if (iX < stMi.rcWork.left + 8) iX = stMi.rcWork.left + 8;
    if (iY < stMi.rcWork.top + 8) iY = stMi.rcWork.top + 8;
  }

  s_pstDlg = pstD;
  pstD->hwnd = CreateWindowExW(dwExStyle, YW__RASR_CLASS, L"远端语音服务（局域网 / 云端）",
                               dwStyle, iX, iY, iW, iH, hwndOwner, NULL, hInst, pstD);
  if (NULL == pstD->hwnd) { s_pstDlg = NULL; free(pstD); return; }
  yw_tray_aux_apply_dwm_chrome(pstD->hwnd, pstD->bDark);

  pstD->hwndEnabled = yw__rasr_ctrl(pstD, L"BUTTON", L"", 0u, WS_TABSTOP | BS_OWNERDRAW, (INT_PTR)YW__IDC_ENABLED);
  pstD->hwndLblUrl = yw__rasr_ctrl(pstD, L"STATIC", L"接口地址", 0u, SS_LEFT | SS_CENTERIMAGE, (INT_PTR)YW__IDC_LBL_URL);
  pstD->hwndUrl = yw__rasr_ctrl(pstD, L"EDIT", L"", WS_EX_CLIENTEDGE, WS_TABSTOP | ES_AUTOHSCROLL, (INT_PTR)YW__IDC_URL);
  pstD->hwndLblModel = yw__rasr_ctrl(pstD, L"STATIC", L"模型名称", 0u, SS_LEFT | SS_CENTERIMAGE, (INT_PTR)YW__IDC_LBL_MODEL);
  pstD->hwndModel = yw__rasr_ctrl(pstD, L"EDIT", L"", WS_EX_CLIENTEDGE, WS_TABSTOP | ES_AUTOHSCROLL, (INT_PTR)YW__IDC_MODEL);
  pstD->hwndLblKey = yw__rasr_ctrl(pstD, L"STATIC", L"API Key（局域网可留空）", 0u, SS_LEFT | SS_CENTERIMAGE, (INT_PTR)YW__IDC_LBL_KEY);
  pstD->hwndBtnClearKey = CreateWindowExW(0u, L"BUTTON", L"清除 Key",
                                          WS_CHILD | ((0 != bHasKey) ? WS_VISIBLE : 0u) | WS_TABSTOP | BS_OWNERDRAW,
                                          0, 0, 10, 10, pstD->hwnd, (HMENU)(INT_PTR)YW__IDC_CLEAR_KEY, hInst, NULL);
  pstD->hwndApiKey = yw__rasr_ctrl(pstD, L"EDIT", L"", WS_EX_CLIENTEDGE, WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD, (INT_PTR)YW__IDC_APIKEY);
  pstD->hwndFallback = yw__rasr_ctrl(pstD, L"BUTTON", L"", 0u, WS_TABSTOP | BS_OWNERDRAW, (INT_PTR)YW__IDC_FALLBACK);
  pstD->hwndStatus = yw__rasr_ctrl(pstD, L"STATIC", L"", 0u, SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS, (INT_PTR)YW__IDC_STATUS);
  pstD->hwndBtnTest = yw__rasr_ctrl(pstD, L"BUTTON", L"测试连接", 0u, WS_TABSTOP | BS_OWNERDRAW, (INT_PTR)YW__IDC_TEST);
  pstD->hwndBtnSave = yw__rasr_ctrl(pstD, L"BUTTON", L"保存", 0u, WS_TABSTOP | BS_OWNERDRAW, (INT_PTR)IDOK);
  pstD->hwndBtnCancel = yw__rasr_ctrl(pstD, L"BUTTON", L"取消", 0u, WS_TABSTOP | BS_OWNERDRAW, (INT_PTR)IDCANCEL);

  if (NULL != pstD->hwndUrl)
  {
    (void)SendMessageW(pstD->hwndUrl, EM_SETCUEBANNER, TRUE,
                       (LPARAM)L"http://192.168.1.100:8000/v1/audio/transcriptions");
    if ('\0' != pstD->stLoadedCfg.acEndpointUrl[0])
    {
      (void)yw_win_utf8_to_wide(pstD->stLoadedCfg.acEndpointUrl, awBuf, YW_REMOTE_ASR_URL_MAX);
      (void)SetWindowTextW(pstD->hwndUrl, awBuf);
    }
    yw__rasr_subclass_ctrl(pstD, pstD->hwndUrl, 1);
  }
  if (NULL != pstD->hwndModel)
  {
    (void)SendMessageW(pstD->hwndModel, EM_SETCUEBANNER, TRUE,
                       (LPARAM)L"qwen3-asr-0.6b-yiwei 或 whisper-large-v3-turbo");
    if ('\0' != pstD->stLoadedCfg.acModel[0])
    {
      (void)yw_win_utf8_to_wide(pstD->stLoadedCfg.acModel, awBuf, YW_REMOTE_ASR_URL_MAX);
      (void)SetWindowTextW(pstD->hwndModel, awBuf);
    }
    yw__rasr_subclass_ctrl(pstD, pstD->hwndModel, 1);
  }
  if (NULL != pstD->hwndApiKey)
  {
    const wchar_t *pwKeyCue = (0 != bHasKey) ? L"已安全保存（留空保持不变）"
                                             : L"留空即可（云端服务请填写 API Key）";
    (void)SendMessageW(pstD->hwndApiKey, EM_SETCUEBANNER, TRUE, (LPARAM)pwKeyCue);
    (void)SendMessageW(pstD->hwndApiKey, EM_SETLIMITTEXT, (WPARAM)(YW_REMOTE_ASR_KEY_MAX - 1u), 0);
    yw__rasr_subclass_ctrl(pstD, pstD->hwndApiKey, 1);
  }
  yw__rasr_subclass_ctrl(pstD, pstD->hwndEnabled, 0); yw__rasr_subclass_ctrl(pstD, pstD->hwndBtnClearKey, 0);
  yw__rasr_subclass_ctrl(pstD, pstD->hwndFallback, 0); yw__rasr_subclass_ctrl(pstD, pstD->hwndBtnTest, 0);
  yw__rasr_subclass_ctrl(pstD, pstD->hwndBtnSave, 0); yw__rasr_subclass_ctrl(pstD, pstD->hwndBtnCancel, 0);

  yw__rasr_sync_gdi(pstD);
  yw__rasr_layout(pstD);
  (void)SetForegroundWindow(pstD->hwnd);
  (void)SetFocus((NULL != pstD->hwndUrl) ? pstD->hwndUrl : pstD->hwnd);
}

void yw_tray_remote_asr_close_dialog(void)
{
  if ((NULL != s_pstDlg) && (NULL != s_pstDlg->hwnd))
  {
    HWND hTmp = s_pstDlg->hwnd;
    HWND hOwner = s_pstDlg->hwndOwner;
    s_pstDlg->hwnd = NULL;
    (void)DestroyWindow(hTmp);
    if ((NULL != hOwner) && IsWindowVisible(hOwner)) (void)SetForegroundWindow(hOwner);
  }
}

int yw_tray_remote_asr_is_open(void)
{
  return ((NULL != s_pstDlg) && (NULL != s_pstDlg->hwnd)) ? 1 : 0;
}

void yw_tray_remote_asr_on_theme_change(void)
{
  if ((NULL != s_pstDlg) && (NULL != s_pstDlg->hwnd))
  {
    s_pstDlg->bDark = (0 == yw_win_is_apps_light()) ? 1 : 0;
    yw_tray_aux_apply_dwm_chrome(s_pstDlg->hwnd, s_pstDlg->bDark);
    yw__rasr_sync_gdi(s_pstDlg);
    (void)InvalidateRect(s_pstDlg->hwnd, NULL, TRUE);
  }
}
