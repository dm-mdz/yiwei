/**
 ******************************************************************************
 * @file    yw_tray_aux.c
 * @brief   托盘辅助模块实现：组合热键录制状态机、本地模型/大词库探测、关于一苇窗与完整右键菜单。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_tray_aux.h"
#include "yw_win_menu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

typedef HRESULT(WINAPI *yw__aux_dwm_attr_fn)(HWND, DWORD, LPCVOID, DWORD);
typedef BOOL(WINAPI *yw__aux_set_dpi_ctx_fn)(HANDLE);
typedef BOOL(WINAPI *yw__aux_wts_reg_fn)(HWND, DWORD);
typedef BOOL(WINAPI *yw__aux_wts_unreg_fn)(HWND);

#define YW__AUX_IDM_MIC_BASE 7100u

/* ==================== 热键格式化与组合键按松录制状态机 (SET-01) ==================== */

static int yw__rec_is_mod_key(dm_in uint16 u16Code)
{
  return ((u16Code >= YW_SHELL_KEY_LSHIFT) && (u16Code <= YW_SHELL_KEY_FN)) ? 1 : 0;
}

static int yw__rec_is_allowed_single_mod(dm_in uint16 u16Code)
{
  return ((YW_SHELL_KEY_LALT == u16Code) || (YW_SHELL_KEY_RALT == u16Code) ||
          (YW_SHELL_KEY_LCTRL == u16Code) || (YW_SHELL_KEY_RCTRL == u16Code) ||
          (YW_SHELL_KEY_LMETA == u16Code) || (YW_SHELL_KEY_RMETA == u16Code) ||
          (YW_SHELL_KEY_FN == u16Code))
             ? 1
             : 0;
}

static uint32 yw__rec_mod_bit(dm_in uint16 u16Code)
{
  switch (u16Code)
  {
  case YW_SHELL_KEY_LSHIFT:
  case YW_SHELL_KEY_RSHIFT:
    return YW_WIN_MOD_SHIFT;
  case YW_SHELL_KEY_LCTRL:
  case YW_SHELL_KEY_RCTRL:
    return YW_WIN_MOD_CTRL;
  case YW_SHELL_KEY_LALT:
  case YW_SHELL_KEY_RALT:
    return YW_WIN_MOD_ALT;
  case YW_SHELL_KEY_LMETA:
  case YW_SHELL_KEY_RMETA:
    return YW_WIN_MOD_META;
  default:
    return 0u;
  }
}

void yw_tray_format_hotkey(dm_in const yw_shell_hotkey_st *pstHk, dm_out wchar_t *pwOut,
                           dm_in size_t uCap)
{
  char acUtf8[64];

  if ((NULL == pstHk) || (NULL == pwOut) || (0u == uCap))
  {
    return;
  }
  (void)yw_shell_hotkey_format_utf8(pstHk, (uint8)YW_CLIENT_OS_WINDOWS, acUtf8, sizeof(acUtf8));
  (void)yw_win_utf8_to_wide(acUtf8, pwOut, uCap);
  return;
}

void yw_hk_rec_init(dm_out yw_hk_rec_fsm_st *pstRec)
{
  if (NULL != pstRec)
  {
    memset(pstRec, 0, sizeof(*pstRec));
  }
  return;
}

void yw_hk_rec_begin(dm_io yw_hk_rec_fsm_st *pstRec)
{
  if (NULL == pstRec)
  {
    return;
  }
  memset(pstRec, 0, sizeof(*pstRec));
  pstRec->bActive = 1;
  (void)lstrcpynW(pstRec->awHint, L"请按下新热键（Esc 取消）", 96);
  return;
}

void yw_hk_rec_stop(dm_io yw_hk_rec_fsm_st *pstRec)
{
  if (NULL == pstRec)
  {
    return;
  }
  memset(pstRec, 0, sizeof(*pstRec));
  return;
}

yw_hk_rec_res_et yw_hk_rec_feed_key(dm_io yw_hk_rec_fsm_st *pstRec, dm_in uint32 u32Vk,
                                    dm_in int bExtended, dm_in int bIsUp, dm_in int bIsRepeat,
                                    dm_in uint32 u32LiveMods, dm_out yw_shell_hotkey_st *pstOut)
{
  uint16 u16Code = 0u;
  uint32 u32Mods = u32LiveMods & YW_WIN_MOD_ALL_MASK;

  if ((NULL == pstRec) || (0 == pstRec->bActive))
  {
    return YW_HK_REC_NONE;
  }
  u16Code = yw_win_vk_to_hotkey_code(u32Vk, bExtended);

  /* ---- 1. 修饰键按下/松开（严格对齐 Mac handleHotkeyRecordFlagsChanged） ---- */
  if (0 != yw__rec_is_mod_key(u16Code))
  {
    uint32 u32Bit = yw__rec_mod_bit(u16Code);

    if (YW_SHELL_KEY_CAPSLOCK == u16Code)
    {
      if (0 == bIsUp)
      {
        pstRec->u16PendingSingleMod = 0u;
        pstRec->u16PendingForbiddenMod = 0u;
        pstRec->bPendingDirty = (0u != u32Mods) ? 1 : 0;
        (void)lstrcpynW(pstRec->awHint, L"不可设为单 Shift / CapsLock", 96);
        return YW_HK_REC_HINT;
      }
      return YW_HK_REC_NONE;
    }

    if (0 == bIsUp)
    {
      int bOtherHeld = (0u != (u32Mods & (~u32Bit))) ? 1 : 0;
      if (0 != bIsRepeat)
      {
        return YW_HK_REC_NONE;
      }
      pstRec->u32HeldMods = u32Mods | u32Bit;
      if (0 != yw__rec_is_allowed_single_mod(u16Code))
      {
        if ((0u == pstRec->u16PendingSingleMod) && (0u == pstRec->u16PendingForbiddenMod) &&
            (0 == bOtherHeld) && (0 == pstRec->bPendingDirty))
        {
          pstRec->u16PendingSingleMod = u16Code;
          (void)lstrcpynW(pstRec->awHint, L"继续按主键，或松开确认单修饰键", 96);
        }
        else if (pstRec->u16PendingSingleMod != u16Code)
        {
          pstRec->u16PendingSingleMod = 0u;
          pstRec->u16PendingForbiddenMod = 0u;
          pstRec->bPendingDirty = 1;
          (void)lstrcpynW(pstRec->awHint, L"请继续按主键（Esc 取消）", 96);
        }
      }
      else
      {
        if ((0u == pstRec->u16PendingSingleMod) && (0u == pstRec->u16PendingForbiddenMod) &&
            (0 == bOtherHeld) && (0 == pstRec->bPendingDirty))
        {
          pstRec->u16PendingForbiddenMod = u16Code;
          (void)lstrcpynW(pstRec->awHint, L"请继续按主键（不可设为单 Shift）", 96);
        }
        else if (pstRec->u16PendingForbiddenMod != u16Code)
        {
          pstRec->u16PendingSingleMod = 0u;
          pstRec->u16PendingForbiddenMod = 0u;
          pstRec->bPendingDirty = 1;
          (void)lstrcpynW(pstRec->awHint, L"请继续按主键（Esc 取消）", 96);
        }
      }
      return YW_HK_REC_HINT;
    }

    /* 修饰键松开：仅当期间未按其他键时提交单修饰键或拒绝单 Shift */
    {
      uint32 u32Rem = u32Mods & (~u32Bit);
      pstRec->u32HeldMods = u32Rem;
      if ((pstRec->u16PendingSingleMod == u16Code) && (0 == pstRec->bPendingDirty))
      {
        yw_shell_hotkey_st stCand;
        yw_shell_hotkey_init_default(&stCand);
        stCand.u8Kind = (uint8)YW_SHELL_HK_SINGLE_MOD;
        stCand.u16Keycode = u16Code;
        stCand.u32ModMask = 0u;
        pstRec->u16PendingSingleMod = 0u;
        pstRec->u16PendingForbiddenMod = 0u;
        if (YW_ERR_OK == yw_shell_hotkey_validate(&stCand))
        {
          if (NULL != pstOut)
          {
            *pstOut = stCand;
          }
          yw_hk_rec_stop(pstRec);
          return YW_HK_REC_COMMIT;
        }
      }
      if ((pstRec->u16PendingForbiddenMod == u16Code) && (0 == pstRec->bPendingDirty))
      {
        pstRec->u16PendingForbiddenMod = 0u;
        (void)lstrcpynW(pstRec->awHint, L"不可设为单 Shift / CapsLock", 96);
        return YW_HK_REC_HINT;
      }
      if (pstRec->u16PendingSingleMod == u16Code)
      {
        pstRec->u16PendingSingleMod = 0u;
      }
      if (pstRec->u16PendingForbiddenMod == u16Code)
      {
        pstRec->u16PendingForbiddenMod = 0u;
      }
      if (0u == u32Rem)
      {
        pstRec->u16PendingSingleMod = 0u;
        pstRec->u16PendingForbiddenMod = 0u;
        pstRec->bPendingDirty = 0;
      }
      return YW_HK_REC_NONE;
    }
  }

  /* ---- 2. 普通主键/功能键按下 ---- */
  if ((0 != bIsUp) || (0 != bIsRepeat))
  {
    return YW_HK_REC_NONE;
  }

  pstRec->u16PendingSingleMod = 0u;
  pstRec->u16PendingForbiddenMod = 0u;
  pstRec->bPendingDirty = (0u != u32Mods) ? 1 : 0;

  if ((VK_ESCAPE == u32Vk) && (0u == u32Mods))
  {
    yw_hk_rec_stop(pstRec);
    return YW_HK_REC_CANCEL;
  }

  {
    yw_shell_hotkey_st stCand;
    yw_shell_hotkey_init_default(&stCand);
    if ((0u == u32Mods) && (u16Code >= YW_SHELL_KEY_F1) && (u16Code <= YW_SHELL_KEY_F24))
    {
      stCand.u8Kind = (uint8)YW_SHELL_HK_FKEY;
      stCand.u16Keycode = u16Code;
      stCand.u32ModMask = 0u;
    }
    else if ((0u != u32Mods) && (0u != u16Code))
    {
      stCand.u8Kind = (uint8)YW_SHELL_HK_COMBO;
      stCand.u16Keycode = u16Code;
      stCand.u32ModMask = u32Mods;
    }
    else
    {
      (void)lstrcpynW(pstRec->awHint, L"需单修饰键 / 功能键 / 带修饰组合键", 96);
      return YW_HK_REC_HINT;
    }

    if (YW_ERR_OK == yw_shell_hotkey_validate(&stCand))
    {
      if (NULL != pstOut)
      {
        *pstOut = stCand;
      }
      yw_hk_rec_stop(pstRec);
      return YW_HK_REC_COMMIT;
    }
    (void)lstrcpynW(pstRec->awHint, L"不支持该热键组合", 96);
    return YW_HK_REC_HINT;
  }
}

/* ==================== 本地离线模型与大词库探测 (SET-02 / IME-01) ==================== */

static int yw__aux_file_nonempty(dm_in const wchar_t *pwPath, dm_in uint64 u64MinBytes)
{
  WIN32_FILE_ATTRIBUTE_DATA stAttr;
  uint64 u64Sz = 0u;

  if ((NULL == pwPath) || (L'\0' == pwPath[0]))
  {
    return 0;
  }
  if (!GetFileAttributesExW(pwPath, GetFileExInfoStandard, &stAttr))
  {
    return 0;
  }
  if (0u != (stAttr.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
  {
    return 0;
  }
  u64Sz = (((uint64)stAttr.nFileSizeHigh) << 32u) | (uint64)stAttr.nFileSizeLow;
  return (u64Sz > u64MinBytes) ? 1 : 0;
}

static int yw__aux_get_exe_dir(dm_out wchar_t *pwOut, dm_in size_t uCap)
{
  DWORD dwLen = 0u;
  wchar_t *pwSlash = NULL;

  if ((NULL == pwOut) || (0u == uCap))
  {
    return 0;
  }
  pwOut[0] = L'\0';
  dwLen = GetModuleFileNameW(NULL, pwOut, (DWORD)uCap);
  if ((0u == dwLen) || (dwLen >= (DWORD)uCap))
  {
    pwOut[0] = L'\0';
    return 0;
  }
  pwSlash = wcsrchr(pwOut, L'\\');
  if (NULL == pwSlash)
  {
    pwSlash = wcsrchr(pwOut, L'/');
  }
  if (NULL == pwSlash)
  {
    pwOut[0] = L'\0';
    return 0;
  }
  *pwSlash = L'\0';
  return 1;
}

static int yw__aux_probe_qwen3_in_root(dm_in const wchar_t *pwModelRoot)
{
  static const wchar_t *const s_apwReqFiles[4] = {
      L"conv_frontend.onnx",
      L"encoder.int8.onnx",
      L"decoder.int8.onnx",
      L"tokenizer\\vocab.json",
  };
  wchar_t awFile[MAX_PATH * 2];
  size_t uI = 0u;

  if ((NULL == pwModelRoot) || (L'\0' == pwModelRoot[0]))
  {
    return 0;
  }
  for (uI = 0u; uI < 4u; uI++)
  {
    (void)_snwprintf(awFile, MAX_PATH * 2, L"%ls\\" YW_SHELL_WIDE(YW_SHELL_MODEL_DIR_QWEN3) L"\\%ls",
                     pwModelRoot, s_apwReqFiles[uI]);
    awFile[MAX_PATH * 2 - 1] = L'\0';
    if (0 == yw__aux_file_nonempty(awFile, 0u))
    {
      return 0;
    }
  }
  return 1;
}

static int yw__aux_probe_sensevoice_in_root(dm_in const wchar_t *pwModelRoot)
{
  wchar_t awFile[MAX_PATH * 2];

  if ((NULL == pwModelRoot) || (L'\0' == pwModelRoot[0]))
  {
    return 0;
  }
  (void)_snwprintf(awFile, MAX_PATH * 2,
                   L"%ls\\" YW_SHELL_WIDE(YW_SHELL_MODEL_DIR_SENSEVOICE) L"\\tokens.txt",
                   pwModelRoot);
  awFile[MAX_PATH * 2 - 1] = L'\0';
  if (0 == yw__aux_file_nonempty(awFile, 0u))
  {
    return 0;
  }
  (void)_snwprintf(awFile, MAX_PATH * 2,
                   L"%ls\\" YW_SHELL_WIDE(YW_SHELL_MODEL_DIR_SENSEVOICE) L"\\model.int8.onnx",
                   pwModelRoot);
  awFile[MAX_PATH * 2 - 1] = L'\0';
  if (0 != yw__aux_file_nonempty(awFile, 0u))
  {
    return 1;
  }
  (void)_snwprintf(awFile, MAX_PATH * 2,
                   L"%ls\\" YW_SHELL_WIDE(YW_SHELL_MODEL_DIR_SENSEVOICE) L"\\model.onnx",
                   pwModelRoot);
  awFile[MAX_PATH * 2 - 1] = L'\0';
  return yw__aux_file_nonempty(awFile, 0u);
}

static int yw__aux_ascii_ieq(dm_in const char *pcA, dm_in const char *pcB)
{
  if ((NULL == pcA) || (NULL == pcB))
  {
    return 0;
  }
  while (('\0' != *pcA) && ('\0' != *pcB))
  {
    char cA = ((*pcA >= 'A') && (*pcA <= 'Z')) ? (char)(*pcA + ('a' - 'A')) : *pcA;
    char cB = ((*pcB >= 'A') && (*pcB <= 'Z')) ? (char)(*pcB + ('a' - 'A')) : *pcB;
    if (cA != cB)
    {
      return 0;
    }
    pcA++;
    pcB++;
  }
  return (('\0' == *pcA) && ('\0' == *pcB)) ? 1 : 0;
}

yw_win_local_asr_kind_et yw_tray_parse_asr_model_pref(dm_in const char *pcPref)
{
  if ((NULL == pcPref) || ('\0' == pcPref[0]) || (0 != yw__aux_ascii_ieq(pcPref, "auto")))
  {
    return YW_WIN_LOCAL_ASR_NONE;
  }
  if ((0 != yw__aux_ascii_ieq(pcPref, "qwen3")) ||
      (0 != yw__aux_ascii_ieq(pcPref, "qwen3-asr")) ||
      (0 != yw__aux_ascii_ieq(pcPref, YW_SHELL_MODEL_ID_QWEN3)) ||
      (0 != yw__aux_ascii_ieq(pcPref, YW_SHELL_MODEL_DIR_QWEN3)))
  {
    return YW_WIN_LOCAL_ASR_QWEN3;
  }
  if ((0 != yw__aux_ascii_ieq(pcPref, "sensevoice")) ||
      (0 != yw__aux_ascii_ieq(pcPref, YW_SHELL_MODEL_ID_SENSEVOICE)) ||
      (0 != yw__aux_ascii_ieq(pcPref, YW_SHELL_MODEL_DIR_SENSEVOICE)))
  {
    return YW_WIN_LOCAL_ASR_SENSEVOICE;
  }
  return YW_WIN_LOCAL_ASR_NONE;
}

static const char *yw__aux_json_skip_ws(dm_in const char *p, dm_in const char *pcEnd)
{
  while ((p < pcEnd) && ((' ' == *p) || ('\t' == *p) || ('\r' == *p) || ('\n' == *p)))
  {
    p++;
  }
  return p;
}

static const char *yw__aux_json_skip_str(dm_in const char *p, dm_in const char *pcEnd)
{
  if ((p >= pcEnd) || ('"' != *p))
  {
    return p;
  }
  p++;
  while (p < pcEnd)
  {
    if ('\\' == *p)
    {
      p += ((p + 1) < pcEnd) ? 2 : 1;
    }
    else if ('"' == *p)
    {
      return p + 1;
    }
    else
    {
      p++;
    }
  }
  return pcEnd;
}

int yw_tray_read_cfg_asr_model_file(dm_in const wchar_t *pwCfgPath, dm_out char *pcOut,
                                    dm_in size_t uCap)
{
  HANDLE hFile = INVALID_HANDLE_VALUE;
  LARGE_INTEGER stSz;
  char *pcBuf = NULL;
  DWORD dwRead = 0u;
  int bFound = 0;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return 0;
  }
  pcOut[0] = '\0';
  if ((NULL == pwCfgPath) || (L'\0' == pwCfgPath[0]))
  {
    return 0;
  }
  hFile = CreateFileW(pwCfgPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
  if (INVALID_HANDLE_VALUE == hFile)
  {
    return 0;
  }
  memset(&stSz, 0, sizeof(stSz));
  if (GetFileSizeEx(hFile, &stSz) && (stSz.QuadPart > 0) && (stSz.QuadPart <= 65536))
  {
    size_t uLen = (size_t)stSz.QuadPart;
    pcBuf = (char *)malloc(uLen + 1u);
    if (NULL != pcBuf)
    {
      if (ReadFile(hFile, pcBuf, (DWORD)uLen, &dwRead, NULL) && (dwRead > 0u))
      {
        const char *p = pcBuf;
        const char *pcEnd = pcBuf + dwRead;
        int iDepth = 0;
        pcBuf[dwRead] = '\0';
        while (p < pcEnd)
        {
          if ('{' == *p)
          {
            iDepth++;
            p++;
          }
          else if ('}' == *p)
          {
            iDepth--;
            p++;
          }
          else if ('"' == *p)
          {
            const char *pcKeyStart = p + 1;
            const char *pcAfter = yw__aux_json_skip_str(p, pcEnd);
            const char *pcColon = yw__aux_json_skip_ws(pcAfter, pcEnd);
            if ((1 == iDepth) && (pcColon < pcEnd) && (':' == *pcColon) &&
                (pcAfter > pcKeyStart) && ((size_t)(pcAfter - 1 - pcKeyStart) == 9u) &&
                (0 == memcmp(pcKeyStart, "asr_model", 9u)))
            {
              const char *pcVal = yw__aux_json_skip_ws(pcColon + 1, pcEnd);
              if ((pcVal < pcEnd) && ('"' == *pcVal))
              {
                size_t uOut = 0u;
                pcVal++;
                while ((pcVal < pcEnd) && ('"' != *pcVal))
                {
                  char cCh = *pcVal++;
                  if (('\\' == cCh) && (pcVal < pcEnd))
                  {
                    cCh = *pcVal++;
                  }
                  if ((uOut + 1u) < uCap)
                  {
                    pcOut[uOut++] = cCh;
                  }
                }
                pcOut[uOut] = '\0';
                bFound = ('\0' != pcOut[0]) ? 1 : 0;
              }
              break;
            }
            p = pcAfter;
          }
          else
          {
            p++;
          }
        }
      }
      free(pcBuf);
    }
  }
  (void)CloseHandle(hFile);
  return bFound;
}

static void yw__aux_read_effective_asr_pref(dm_out char *pcOut, dm_in size_t uCap)
{
  DWORD dwN = 0u;
  wchar_t awLocal[MAX_PATH];

  if ((NULL == pcOut) || (0u == uCap))
  {
    return;
  }
  pcOut[0] = '\0';
  dwN = GetEnvironmentVariableA("YIWEI_LOCAL_MODEL", pcOut, (DWORD)uCap);
  if ((dwN > 0u) && (dwN < (DWORD)uCap))
  {
    return;
  }
  pcOut[0] = '\0';
  dwN = GetEnvironmentVariableA("YIWEI_ASR_MODEL", pcOut, (DWORD)uCap);
  if ((dwN > 0u) && (dwN < (DWORD)uCap))
  {
    return;
  }
  pcOut[0] = '\0';
  dwN = GetEnvironmentVariableW(L"LOCALAPPDATA", awLocal, MAX_PATH);
  if ((dwN > 0u) && (dwN < MAX_PATH))
  {
    wchar_t awCfg[MAX_PATH * 2];
    (void)_snwprintf(awCfg, MAX_PATH * 2, L"%ls\\Yiwei\\config.json", awLocal);
    awCfg[MAX_PATH * 2 - 1] = L'\0';
    (void)yw_tray_read_cfg_asr_model_file(awCfg, pcOut, uCap);
  }
  return;
}

int yw_tray_probe_local_asr_in_dir(dm_in const wchar_t *pwModelRoot, dm_in const char *pcPrefModel,
                                   dm_out yw_win_local_asr_info_st *pstOut)
{
  yw_win_local_asr_kind_et ePref = yw_tray_parse_asr_model_pref(pcPrefModel);
  yw_win_local_asr_kind_et eReady = YW_WIN_LOCAL_ASR_NONE;

  if (NULL != pstOut)
  {
    pstOut->ePrefKind = ePref;
    pstOut->eReadyKind = YW_WIN_LOCAL_ASR_NONE;
  }
  if ((NULL == pwModelRoot) || (L'\0' == pwModelRoot[0]))
  {
    return 0;
  }
  if (YW_WIN_LOCAL_ASR_QWEN3 == ePref)
  {
    if (0 != yw__aux_probe_qwen3_in_root(pwModelRoot))
    {
      eReady = YW_WIN_LOCAL_ASR_QWEN3;
    }
  }
  else if (YW_WIN_LOCAL_ASR_SENSEVOICE == ePref)
  {
    if (0 != yw__aux_probe_sensevoice_in_root(pwModelRoot))
    {
      eReady = YW_WIN_LOCAL_ASR_SENSEVOICE;
    }
  }
  else
  {
    if (0 != yw__aux_probe_qwen3_in_root(pwModelRoot))
    {
      eReady = YW_WIN_LOCAL_ASR_QWEN3;
    }
    else if (0 != yw__aux_probe_sensevoice_in_root(pwModelRoot))
    {
      eReady = YW_WIN_LOCAL_ASR_SENSEVOICE;
    }
  }
  if (NULL != pstOut)
  {
    pstOut->eReadyKind = eReady;
  }
  return (YW_WIN_LOCAL_ASR_NONE != eReady) ? 1 : 0;
}

int yw_tray_probe_local_asr(dm_in const char *pcSnapModelDir,
                            dm_out yw_win_local_asr_info_st *pstOut)
{
  char acPref[64];
  yw_win_local_asr_info_st stInfo;
  wchar_t awRoot[MAX_PATH * 2];

  memset(&stInfo, 0, sizeof(stInfo));
  yw__aux_read_effective_asr_pref(acPref, sizeof(acPref));
  stInfo.ePrefKind = yw_tray_parse_asr_model_pref(acPref);
  stInfo.eReadyKind = YW_WIN_LOCAL_ASR_NONE;

  if ((NULL != pcSnapModelDir) && ('\0' != pcSnapModelDir[0]))
  {
    awRoot[0] = L'\0';
    if (MultiByteToWideChar(CP_UTF8, 0u, pcSnapModelDir, -1, awRoot, MAX_PATH * 2) > 0)
    {
      awRoot[MAX_PATH * 2 - 1] = L'\0';
      if (0 != yw_tray_probe_local_asr_in_dir(awRoot, acPref, &stInfo))
      {
        if (NULL != pstOut) *pstOut = stInfo;
        return 1;
      }
    }
  }
  if (0 != yw__aux_get_exe_dir(awRoot, MAX_PATH))
  {
    wchar_t awExeModels[MAX_PATH * 2];
    (void)_snwprintf(awExeModels, MAX_PATH * 2, L"%ls\\models", awRoot);
    awExeModels[MAX_PATH * 2 - 1] = L'\0';
    if (0 != yw_tray_probe_local_asr_in_dir(awExeModels, acPref, &stInfo))
    {
      if (NULL != pstOut) *pstOut = stInfo;
      return 1;
    }
  }
  {
    wchar_t awLocal[MAX_PATH];
    DWORD dwN = GetEnvironmentVariableW(L"LOCALAPPDATA", awLocal, MAX_PATH);
    if ((dwN > 0u) && (dwN < MAX_PATH))
    {
      wchar_t awAppModels[MAX_PATH * 2];
      (void)_snwprintf(awAppModels, MAX_PATH * 2, L"%ls\\Yiwei\\models", awLocal);
      awAppModels[MAX_PATH * 2 - 1] = L'\0';
      if (0 != yw_tray_probe_local_asr_in_dir(awAppModels, acPref, &stInfo))
      {
        if (NULL != pstOut) *pstOut = stInfo;
        return 1;
      }
    }
  }
  if (NULL != pstOut)
  {
    *pstOut = stInfo;
  }
  return 0;
}

const char *yw_tray_local_asr_model_id(dm_in yw_win_local_asr_kind_et eKind)
{
  if (YW_WIN_LOCAL_ASR_QWEN3 == eKind)
  {
    return YW_SHELL_MODEL_ID_QWEN3;
  }
  if (YW_WIN_LOCAL_ASR_SENSEVOICE == eKind)
  {
    return YW_SHELL_MODEL_DIR_SENSEVOICE;
  }
  return NULL;
}

yw_win_local_asr_kind_et
yw_tray_resolve_delete_model_kind(dm_in const yw_win_local_asr_info_st *pstLocalAsr,
                                  dm_in int bQwenReady, dm_in uint8 u8QwenModelState)
{
  yw_win_local_asr_kind_et eReady =
      (NULL != pstLocalAsr) ? pstLocalAsr->eReadyKind : YW_WIN_LOCAL_ASR_NONE;
  yw_win_local_asr_kind_et ePref =
      (NULL != pstLocalAsr) ? pstLocalAsr->ePrefKind : YW_WIN_LOCAL_ASR_NONE;

  if (YW_WIN_LOCAL_ASR_SENSEVOICE == eReady)
  {
    return YW_WIN_LOCAL_ASR_SENSEVOICE;
  }
  if (YW_WIN_LOCAL_ASR_QWEN3 == eReady)
  {
    return YW_WIN_LOCAL_ASR_QWEN3;
  }
  if (YW_WIN_LOCAL_ASR_SENSEVOICE != ePref)
  {
    if ((0 != bQwenReady) || ((uint8)YW_WIN_MODEL_STANDBY == u8QwenModelState) ||
        ((uint8)YW_WIN_MODEL_LOADED == u8QwenModelState))
    {
      return YW_WIN_LOCAL_ASR_QWEN3;
    }
  }
  return YW_WIN_LOCAL_ASR_NONE;
}

static int yw__aux_remove_tree_safe(dm_in const wchar_t *pwDir, dm_in int iDepth)
{
  DWORD dwAttr = 0u;
  wchar_t awPattern[MAX_PATH * 2];
  WIN32_FIND_DATAW stFd;
  HANDLE hFind = INVALID_HANDLE_VALUE;
  int iAllOk = 1;

  if ((NULL == pwDir) || (L'\0' == pwDir[0]) || (iDepth > 4))
  {
    return -1;
  }
  dwAttr = GetFileAttributesW(pwDir);
  if (INVALID_FILE_ATTRIBUTES == dwAttr)
  {
    return 0;
  }
  if (0u == (dwAttr & FILE_ATTRIBUTE_DIRECTORY))
  {
    if (0u != (dwAttr & FILE_ATTRIBUTE_READONLY))
    {
      (void)SetFileAttributesW(pwDir, dwAttr & (~(DWORD)FILE_ATTRIBUTE_READONLY));
    }
    return DeleteFileW(pwDir) ? 1 : -1;
  }
  /* 重解析点/符号链接仅删链接本身，绝不递归穿透外部目录 */
  if (0u != (dwAttr & FILE_ATTRIBUTE_REPARSE_POINT))
  {
    return RemoveDirectoryW(pwDir) ? 1 : -1;
  }

  {
    int iPatN = _snwprintf(awPattern, MAX_PATH * 2, L"%ls\\*", pwDir);
    if ((iPatN < 0) || ((size_t)iPatN >= (size_t)(MAX_PATH * 2)))
    {
      return -1;
    }
    awPattern[MAX_PATH * 2 - 1] = L'\0';
  }
  hFind = FindFirstFileW(awPattern, &stFd);
  if (INVALID_HANDLE_VALUE != hFind)
  {
    do
    {
      if ((0 == wcscmp(stFd.cFileName, L".")) || (0 == wcscmp(stFd.cFileName, L"..")))
      {
        continue;
      }
      {
        wchar_t awChild[MAX_PATH * 2];
        int iChildN = 0;
        int iRc = 0;
        iChildN = _snwprintf(awChild, MAX_PATH * 2, L"%ls\\%ls", pwDir, stFd.cFileName);
        if ((iChildN < 0) || ((size_t)iChildN >= (size_t)(MAX_PATH * 2)))
        {
          (void)FindClose(hFind);
          return -1;
        }
        awChild[MAX_PATH * 2 - 1] = L'\0';
        if (0u != (stFd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        {
          iRc = yw__aux_remove_tree_safe(awChild, iDepth + 1);
        }
        else
        {
          if (0u != (stFd.dwFileAttributes & FILE_ATTRIBUTE_READONLY))
          {
            (void)SetFileAttributesW(awChild,
                                     stFd.dwFileAttributes & (~(DWORD)FILE_ATTRIBUTE_READONLY));
          }
          iRc = DeleteFileW(awChild) ? 1 : -1;
        }
        if (iRc < 0)
        {
          iAllOk = 0;
        }
      }
    } while (FindNextFileW(hFind, &stFd));
    (void)FindClose(hFind);
  }

  if (0u != (dwAttr & FILE_ATTRIBUTE_READONLY))
  {
    (void)SetFileAttributesW(pwDir, dwAttr & (~(DWORD)FILE_ATTRIBUTE_READONLY));
  }
  if (!RemoveDirectoryW(pwDir))
  {
    return -1;
  }
  return (0 != iAllOk) ? 1 : -1;
}

int yw_tray_delete_local_asr_in_dir(dm_in const wchar_t *pwModelRoot,
                                    dm_in yw_win_local_asr_kind_et eKind)
{
  const wchar_t *pwSub = NULL;
  wchar_t awTarget[MAX_PATH * 2];

  if ((NULL == pwModelRoot) || (L'\0' == pwModelRoot[0]))
  {
    return 0;
  }
  if (YW_WIN_LOCAL_ASR_QWEN3 == eKind)
  {
    pwSub = YW_SHELL_WIDE(YW_SHELL_MODEL_DIR_QWEN3);
  }
  else if (YW_WIN_LOCAL_ASR_SENSEVOICE == eKind)
  {
    pwSub = YW_SHELL_WIDE(YW_SHELL_MODEL_DIR_SENSEVOICE);
  }
  else
  {
    return 0;
  }
  {
    int iTargetN = _snwprintf(awTarget, MAX_PATH * 2, L"%ls\\%ls", pwModelRoot, pwSub);
    if ((iTargetN < 0) || ((size_t)iTargetN >= (size_t)(MAX_PATH * 2)))
    {
      return -1;
    }
    awTarget[MAX_PATH * 2 - 1] = L'\0';
  }
  return yw__aux_remove_tree_safe(awTarget, 0);
}

int yw_tray_delete_local_asr(dm_in const char *pcSnapModelDir,
                             dm_in yw_win_local_asr_kind_et eKind)
{
  wchar_t awRoot[MAX_PATH * 2];
  int bDeletedAny = 0;
  int bFailedAny = 0;

  if ((YW_WIN_LOCAL_ASR_QWEN3 != eKind) && (YW_WIN_LOCAL_ASR_SENSEVOICE != eKind))
  {
    return 0;
  }
  if ((NULL != pcSnapModelDir) && ('\0' != pcSnapModelDir[0]))
  {
    awRoot[0] = L'\0';
    if (MultiByteToWideChar(CP_UTF8, 0u, pcSnapModelDir, -1, awRoot, MAX_PATH * 2) > 0)
    {
      int iRc = 0;
      awRoot[MAX_PATH * 2 - 1] = L'\0';
      iRc = yw_tray_delete_local_asr_in_dir(awRoot, eKind);
      if (iRc > 0) bDeletedAny = 1;
      else if (iRc < 0) bFailedAny = 1;
    }
  }
  if (0 != yw__aux_get_exe_dir(awRoot, MAX_PATH))
  {
    wchar_t awExeModels[MAX_PATH * 2];
    int iExeN = _snwprintf(awExeModels, MAX_PATH * 2, L"%ls\\models", awRoot);
    if ((iExeN < 0) || ((size_t)iExeN >= (size_t)(MAX_PATH * 2)))
    {
      bFailedAny = 1;
    }
    else
    {
      int iRc = 0;
      awExeModels[MAX_PATH * 2 - 1] = L'\0';
      iRc = yw_tray_delete_local_asr_in_dir(awExeModels, eKind);
      if (iRc > 0) bDeletedAny = 1;
      else if (iRc < 0) bFailedAny = 1;
    }
  }
  {
    wchar_t awLocal[MAX_PATH];
    DWORD dwN = GetEnvironmentVariableW(L"LOCALAPPDATA", awLocal, MAX_PATH);
    if ((dwN > 0u) && (dwN < MAX_PATH))
    {
      wchar_t awAppModels[MAX_PATH * 2];
      int iAppN = _snwprintf(awAppModels, MAX_PATH * 2, L"%ls\\Yiwei\\models", awLocal);
      if ((iAppN < 0) || ((size_t)iAppN >= (size_t)(MAX_PATH * 2)))
      {
        bFailedAny = 1;
      }
      else
      {
        int iRc = 0;
        awAppModels[MAX_PATH * 2 - 1] = L'\0';
        iRc = yw_tray_delete_local_asr_in_dir(awAppModels, eKind);
        if (iRc > 0) bDeletedAny = 1;
        else if (iRc < 0) bFailedAny = 1;
      }
    }
  }
  if (0 != bFailedAny)
  {
    return -1;
  }
  return (0 != bDeletedAny) ? 1 : 0;
}

int yw_tray_probe_large_dict_ready(void)
{
  wchar_t awDir[MAX_PATH];
  wchar_t awPath[MAX_PATH * 2];
  const uint64 u64LargeThresh = 5u * 1024u * 1024u;

  if (0 != yw__aux_get_exe_dir(awDir, MAX_PATH))
  {
    (void)_snwprintf(awPath, MAX_PATH * 2, L"%ls\\data\\rime\\yiwei_ext.dict.yaml", awDir);
    awPath[MAX_PATH * 2 - 1] = L'\0';
    if (0 != yw__aux_file_nonempty(awPath, 0u))
    {
      return 1;
    }
    (void)_snwprintf(awPath, MAX_PATH * 2, L"%ls\\data\\rime\\yiwei.dict.yaml", awDir);
    awPath[MAX_PATH * 2 - 1] = L'\0';
    if (0 != yw__aux_file_nonempty(awPath, u64LargeThresh))
    {
      return 1;
    }
  }
  {
    wchar_t awLocal[MAX_PATH];
    DWORD dwN = GetEnvironmentVariableW(L"LOCALAPPDATA", awLocal, MAX_PATH);
    if ((dwN > 0u) && (dwN < MAX_PATH))
    {
      (void)_snwprintf(awPath, MAX_PATH * 2, L"%ls\\Yiwei\\data\\rime\\yiwei_ext.dict.yaml",
                       awLocal);
      awPath[MAX_PATH * 2 - 1] = L'\0';
      if (0 != yw__aux_file_nonempty(awPath, 0u))
      {
        return 1;
      }
    }
  }
  return 0;
}

/* ==================== 共享 DPI / DWM / GDI 绘图与托盘宿主辅助 ==================== */

int yw_tray_aux_scale(dm_in HWND hwnd, dm_in int iPx)
{
  return MulDiv(iPx, (int)yw_win_dpi_u32(hwnd), 96);
}

int yw_tray_aux_apply_dwm_round(dm_in HWND hwnd)
{
  HMODULE hDwm = LoadLibraryW(L"dwmapi.dll");
  int bOk = 0;

  if (NULL != hDwm)
  {
    FARPROC pRaw = GetProcAddress(hDwm, "DwmSetWindowAttribute");
    if (NULL != pRaw)
    {
      yw__aux_dwm_attr_fn pfSet = NULL;
      DWORD dwPref = 2u; /* DWMWCP_ROUND */
      memcpy(&pfSet, &pRaw, sizeof(pfSet));
      if ((NULL != pfSet) && SUCCEEDED(pfSet(hwnd, 33u, &dwPref, (DWORD)sizeof(dwPref))))
      {
        bOk = 1;
      }
    }
    (void)FreeLibrary(hDwm);
  }
  return bOk;
}

void yw_tray_aux_apply_dwm_chrome(dm_in HWND hwnd, dm_in int bDark)
{
  HMODULE hDwm = NULL;
  if (NULL == hwnd)
  {
    return;
  }
  hDwm = LoadLibraryW(L"dwmapi.dll");
  if (NULL != hDwm)
  {
    FARPROC pRaw = GetProcAddress(hDwm, "DwmSetWindowAttribute");
    if (NULL != pRaw)
    {
      yw__aux_dwm_attr_fn pfSet = NULL;
      DWORD dwPref = 2u; /* DWMWCP_ROUND */
      BOOL bImmersive = (0 != bDark) ? TRUE : FALSE;
      memcpy(&pfSet, &pRaw, sizeof(pfSet));
      if (NULL != pfSet)
      {
        (void)pfSet(hwnd, 33u, &dwPref, (DWORD)sizeof(dwPref));
        (void)pfSet(hwnd, 20u, &bImmersive, (DWORD)sizeof(bImmersive));
      }
    }
    (void)FreeLibrary(hDwm);
  }
  return;
}

HFONT yw_tray_aux_font(dm_in HWND hwnd, dm_in int iPx, dm_in int iWeight)
{
  return CreateFontW(-yw_tray_aux_scale(hwnd, iPx), 0, 0, 0, iWeight, FALSE, FALSE, FALSE,
                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                     DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
}

void yw_tray_aux_draw_switch_rect(dm_in HDC hdc, dm_in const RECT *prc, dm_in COLORREF crTrackOff,
                                  dm_in int bOn)
{
  int iSwH = prc->bottom - prc->top;
  int iPad = (iSwH >= 16) ? 2 : 1;
  int iKnob = iSwH - iPad * 2;
  HBRUSH hTrack =
      CreateSolidBrush((0 != bOn) ? YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_REED_GOLD_HEX) : crTrackOff);
  HBRUSH hKnob = CreateSolidBrush(YW_WIN_COLORREF_HEX(YW_SHELL_COLOR_PAPER_HEX));
  int iKx = (0 != bOn) ? (prc->right - iPad - iKnob) : (prc->left + iPad);
  HGDIOBJ hOldBrush = SelectObject(hdc, hTrack);
  HGDIOBJ hOldPen = SelectObject(hdc, GetStockObject(NULL_PEN));

  (void)RoundRect(hdc, prc->left, prc->top, prc->right, prc->bottom, iSwH, iSwH);
  (void)SelectObject(hdc, hKnob);
  (void)Ellipse(hdc, iKx, prc->top + iPad, iKx + iKnob, prc->top + iPad + iKnob);
  (void)SelectObject(hdc, hOldPen);
  (void)SelectObject(hdc, hOldBrush);
  (void)DeleteObject(hKnob);
  (void)DeleteObject(hTrack);
  return;
}

void yw_tray_aux_draw_switch(dm_in HDC hdc, dm_in HWND hwnd, dm_in COLORREF crTrackOff,
                             dm_in int iRight, dm_in int iCy, dm_in int bOn, dm_out RECT *prcOut)
{
  int iSwW = yw_tray_aux_scale(hwnd, 36);
  int iSwH = yw_tray_aux_scale(hwnd, 20);
  RECT rc = {iRight - iSwW, iCy - iSwH / 2, iRight, iCy - iSwH / 2 + iSwH};

  if (NULL != prcOut)
  {
    *prcOut = rc;
  }
  yw_tray_aux_draw_switch_rect(hdc, &rc, crTrackOff, bOn);
  return;
}

void yw_tray_aux_draw_sep(dm_in HDC hdc, dm_in COLORREF crLine, dm_in int iX1, dm_in int iX2,
                          dm_in int iY)
{
  HPEN hPen = CreatePen(PS_SOLID, 1, crLine);
  HPEN hOld = (HPEN)SelectObject(hdc, hPen);

  (void)MoveToEx(hdc, iX1, iY, NULL);
  (void)LineTo(hdc, iX2, iY);
  (void)SelectObject(hdc, hOld);
  (void)DeleteObject(hPen);
  return;
}

void yw_tray_aux_draw_btn(dm_in HDC hdc, dm_in HWND hwnd, dm_in RECT rc, dm_in const wchar_t *pwTxt,
                          dm_in COLORREF crBg, dm_in COLORREF crFg, dm_in COLORREF crBd,
                          dm_in HFONT hFont)
{
  HBRUSH hBg = CreateSolidBrush(crBg);
  HPEN hPen = CreatePen(PS_SOLID, 1, crBd);
  int iRad = yw_tray_aux_scale(hwnd, 6);
  HGDIOBJ hOldBrush = SelectObject(hdc, hBg);
  HGDIOBJ hOldPen = SelectObject(hdc, hPen);
  HGDIOBJ hOldFont = SelectObject(hdc, hFont);

  (void)RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, iRad * 2, iRad * 2);
  (void)SetTextColor(hdc, crFg);
  (void)DrawTextW(hdc, pwTxt, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
  (void)SelectObject(hdc, hOldFont);
  (void)SelectObject(hdc, hOldPen);
  (void)SelectObject(hdc, hOldBrush);
  (void)DeleteObject(hPen);
  (void)DeleteObject(hBg);
  return;
}

int yw_tray_aux_has_tamper(dm_in const yw_shell_p1_snapshot_st *pstSnap)
{
  uint32 u32I = 0u;
  if (NULL == pstSnap)
  {
    return 0;
  }
  for (u32I = 0u; u32I < pstSnap->u32ModelCount; u32I++)
  {
    if ((uint8)YW_WIN_MODEL_TAMPERED == pstSnap->astModels[u32I].u8State)
    {
      return 1;
    }
  }
  return 0;
}

int yw_tray_aux_parse_cap_hotkey(dm_in const char *pcStr, dm_out UINT *puMods, dm_out UINT *puVk)
{
  UINT uM = 0u;
  UINT uK = 0u;
  const char *p = pcStr;

  if ((NULL == pcStr) || ('\0' == pcStr[0]))
  {
    *puMods = MOD_CONTROL | MOD_SHIFT;
    *puVk = (UINT)'A';
    return 1;
  }
  while ('\0' != *p)
  {
    char acTok[32];
    size_t n = 0u;
    while (('\0' != *p) && ('+' != *p) && ((n + 1u) < sizeof(acTok)))
    {
      char c = *p++;
      acTok[n++] = ((c >= 'A') && (c <= 'Z')) ? (char)(c + ('a' - 'A')) : c;
    }
    acTok[n] = '\0';
    if ('+' == *p)
    {
      p++;
    }
    if ((0 == strcmp(acTok, "ctrl")) || (0 == strcmp(acTok, "control")))
    {
      uM |= MOD_CONTROL;
    }
    else if (0 == strcmp(acTok, "shift"))
    {
      uM |= MOD_SHIFT;
    }
    else if (0 == strcmp(acTok, "alt"))
    {
      uM |= MOD_ALT;
    }
    else if ((0 == strcmp(acTok, "win")) || (0 == strcmp(acTok, "cmd")) ||
             (0 == strcmp(acTok, "meta")))
    {
      uM |= MOD_WIN;
    }
    else if ((1u == n) && (acTok[0] >= 'a') && (acTok[0] <= 'z'))
    {
      uK = (UINT)(acTok[0] - ('a' - 'A'));
    }
    else if ((1u == n) && (acTok[0] >= '0') && (acTok[0] <= '9'))
    {
      uK = (UINT)acTok[0];
    }
  }
  if ((0u == uM) || (0u == uK))
  {
    return 0;
  }
  *puMods = uM;
  *puVk = uK;
  return 1;
}

void yw_tray_aux_wts_notify(dm_in HWND hwnd, dm_in int bReg)
{
  HMODULE hWts = LoadLibraryW(L"wtsapi32.dll");
  if (NULL == hWts)
  {
    return;
  }
  if (0 != bReg)
  {
    FARPROC pRaw = GetProcAddress(hWts, "WTSRegisterSessionNotification");
    if (NULL != pRaw)
    {
      yw__aux_wts_reg_fn pfReg = NULL;
      memcpy(&pfReg, &pRaw, sizeof(pfReg));
      if (NULL != pfReg)
      {
        (void)pfReg(hwnd, 0u);
      }
    }
  }
  else
  {
    FARPROC pRaw = GetProcAddress(hWts, "WTSUnRegisterSessionNotification");
    if (NULL != pRaw)
    {
      yw__aux_wts_unreg_fn pfUnreg = NULL;
      memcpy(&pfUnreg, &pRaw, sizeof(pfUnreg));
      if (NULL != pfUnreg)
      {
        (void)pfUnreg(hwnd);
      }
    }
  }
  (void)FreeLibrary(hWts);
  return;
}

void yw_tray_aux_enable_dpi_aware(void)
{
  HMODULE hU32 = GetModuleHandleW(L"user32.dll");
  if (NULL != hU32)
  {
    yw__aux_set_dpi_ctx_fn pfDpi = NULL;
    FARPROC pSym = GetProcAddress(hU32, "SetProcessDpiAwarenessContext");
    memcpy(&pfDpi, &pSym, sizeof(pfDpi));
    if ((NULL != pfDpi) && pfDpi((HANDLE)(intptr_t)-4))
    {
      return;
    }
  }
  (void)SetProcessDPIAware();
  return;
}

void yw_tray_aux_pick_mic_menu(dm_in HWND hwndOwner, dm_in const char *pcCurMic,
                               dm_in yw_tray_query_mics_fn pfQueryMics,
                               dm_in yw_tray_select_mic_fn pfSelectMic, dm_io void *pvUser)
{
  yw_shell_p1_audio_dev_list_st stList;
  HMENU hMenu = NULL;
  POINT pt;
  UINT uCmd = 0u;

  memset(&stList, 0, sizeof(stList));
  if (NULL != pfQueryMics)
  {
    pfQueryMics(pvUser, &stList);
  }
  hMenu = yw_win_menu_build_mics(pcCurMic, &stList, YW__AUX_IDM_MIC_BASE,
                                 YW__AUX_IDM_MIC_BASE + 99u, 1);
  if (NULL == hMenu)
  {
    return;
  }

  (void)GetCursorPos(&pt);
  uCmd = yw_win_menu_track(hwndOwner, hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt, 0);
  (void)DestroyMenu(hMenu);

  if ((uCmd >= YW__AUX_IDM_MIC_BASE) && (NULL != pfSelectMic))
  {
    if (YW__AUX_IDM_MIC_BASE == uCmd)
    {
      pfSelectMic(pvUser, "");
    }
    else if ((uCmd - YW__AUX_IDM_MIC_BASE - 1u) < stList.u32Count)
    {
      pfSelectMic(pvUser, stList.astDevs[uCmd - YW__AUX_IDM_MIC_BASE - 1u].acName);
    }
  }
  return;
}

/* ==================== 完整托盘右键菜单 (SET-06) ==================== */

static void yw__menu_format_update_title(dm_in const yw_shell_p1_snapshot_st *pstSnap,
                                         dm_in int bHasTamper, dm_out wchar_t *pwOut,
                                         dm_in size_t uCap)
{
  int bUpdSigErr = ((YW_ERR_UPD_SIGNATURE == pstSnap->i32UpdErrCode) ||
                    (YW_ERR_UPD_DOWNGRADE == pstSnap->i32UpdErrCode))
                       ? 1
                       : 0;
  if ((0 != bHasTamper) || (0 != bUpdSigErr))
  {
    (void)lstrcpynW(pwOut,
                    ((0 == bHasTamper) && (0 != bUpdSigErr)) ? L"安全告警：更新验签异常…"
                                                             : L"安全告警：模型验签异常…",
                    (int)uCap);
    return;
  }
  if (((uint8)YW_WIN_UPD_AVAILABLE == pstSnap->u8UpdState) ||
      ((uint8)YW_WIN_UPD_READY_TO_APPLY == pstSnap->u8UpdState))
  {
    if ('\0' != pstSnap->acUpdVer[0])
    {
      wchar_t awV[32] = {0};
      (void)MultiByteToWideChar(CP_UTF8, 0u, pstSnap->acUpdVer, -1, awV, 31);
      if ((L'v' == awV[0]) || (L'V' == awV[0]))
      {
        (void)_snwprintf(pwOut, uCap, L"发现新版本 %ls…", awV);
      }
      else
      {
        (void)_snwprintf(pwOut, uCap, L"发现新版本 v%ls…", awV);
      }
      pwOut[uCap - 1u] = L'\0';
      return;
    }
    (void)lstrcpynW(pwOut, L"发现新版本…", (int)uCap);
    return;
  }
  (void)lstrcpynW(pwOut, L"检查更新", (int)uCap);
  return;
}

void yw_tray_show_context_menu(dm_in HWND hwndHost, dm_in const yw_shell_p1_snapshot_st *pstSnap,
                               dm_in const yw_shell_voice_draft_ring_st *pstDrafts,
                               dm_in int bHasTamper)
{
  HMENU hMenu = NULL;
  uint32 u32Cnt = 0u;
  wchar_t awHk[48];
  wchar_t awVoice[96];
  wchar_t awUpd[96];
  POINT pt;

  if ((NULL == hwndHost) || (NULL == pstSnap))
  {
    return;
  }
  hMenu = CreatePopupMenu();
  if (NULL == hMenu)
  {
    return;
  }
  u32Cnt = (NULL != pstDrafts) ? yw_shell_voice_draft_count(pstDrafts) : 0u;

  (void)AppendMenuW(hMenu, MF_STRING, YW_TRAY_IDM_OPEN_PANEL, L"打开一苇面板（输入与语音）");
  (void)AppendMenuW(hMenu, MF_STRING, YW_TRAY_IDM_OPEN_TOOLS, L"截图与键鼠互联");
  (void)AppendMenuW(hMenu, MF_STRING, YW_TRAY_IDM_CAP_SHOT, L"立即截图");
  (void)AppendMenuW(hMenu, MF_SEPARATOR, 0u, NULL);

  (void)AppendMenuW(hMenu, MF_STRING, YW_TRAY_IDM_TOGGLE_LANG,
                    (YW_WIN_LANG_EN == pstSnap->u8Lang) ? L"输入状态：英文（切换中文）"
                                                        : L"输入状态：中文（切换英文）");

  yw_tray_format_hotkey(&pstSnap->stHotkey, awHk, 48u);
  (void)_snwprintf(awVoice, 96u, L"语音输入（%ls）", awHk);
  awVoice[95] = L'\0';
  (void)AppendMenuW(hMenu,
                    (0u != pstSnap->u8VoiceEnabled) ? (MF_STRING | MF_CHECKED) : MF_STRING,
                    YW_TRAY_IDM_TOGGLE_VOICE, awVoice);
  (void)AppendMenuW(hMenu,
                    (0u != pstSnap->u8VoiceFloatBtn) ? (MF_STRING | MF_CHECKED) : MF_STRING,
                    YW_TRAY_IDM_TOGGLE_FLOAT, L"桌面悬浮语音钮");
  (void)AppendMenuW(hMenu, MF_STRING, YW_TRAY_IDM_OPEN_HOTWORDS, L"专名保护表…");
  (void)AppendMenuW(hMenu, MF_SEPARATOR, 0u, NULL);

  /* 纯内存最近语音草稿（带「共 N 字」统计） */
  if (u32Cnt > 0u)
  {
    const yw_shell_voice_draft_entry_st *pstLatest = yw_shell_voice_draft_get(pstDrafts, 0u);
    size_t uChars = (NULL != pstLatest) ? yw_shell_voice_draft_char_count(pstLatest->pcText) : 0u;
    wchar_t awCopyLbl[96];
    HMENU hSub = CreatePopupMenu();

    (void)_snwprintf(awCopyLbl, 96u, L"复制上次语音（共 %u 字）", (unsigned)uChars);
    awCopyLbl[95] = L'\0';
    (void)AppendMenuW(hMenu, MF_STRING, YW_TRAY_IDM_COPY_LAST_DRAFT, awCopyLbl);

    if (NULL != hSub)
    {
      uint32 u32I = 0u;
      for (u32I = 0u; u32I < u32Cnt; u32I++)
      {
        const yw_shell_voice_draft_entry_st *pstE = yw_shell_voice_draft_get(pstDrafts, u32I);
        char acPrev[96];
        char acLine[160];
        wchar_t awLine[160];
        size_t uN = 0u;
        if (NULL == pstE)
        {
          continue;
        }
        uN = yw_shell_voice_draft_char_count(pstE->pcText);
        yw_shell_voice_draft_preview(pstE->pcText, acPrev, sizeof(acPrev), 18u, 0);
        (void)snprintf(acLine, sizeof(acLine), "[%s] 共 %u 字 · %s", pstE->acTimeHHMM, (unsigned)uN,
                       acPrev);
        awLine[0] = L'\0';
        (void)MultiByteToWideChar(CP_UTF8, 0u, acLine, -1, awLine, 159);
        awLine[159] = L'\0';
        (void)AppendMenuW(hSub, MF_STRING, YW_TRAY_IDM_DRAFT_BASE + u32I, awLine);
      }
      (void)AppendMenuW(hSub, MF_SEPARATOR, 0u, NULL);
      (void)AppendMenuW(hSub, MF_STRING, YW_TRAY_IDM_CLEAR_DRAFTS, L"清空语音草稿");
      (void)AppendMenuW(hMenu, MF_POPUP, (UINT_PTR)hSub, L"语音草稿");
    }
  }
  else
  {
    (void)AppendMenuW(hMenu, MF_STRING | MF_GRAYED, YW_TRAY_IDM_COPY_LAST_DRAFT,
                      L"复制上次语音（暂无草稿）");
  }

  (void)AppendMenuW(hMenu, MF_SEPARATOR, 0u, NULL);
  yw__menu_format_update_title(pstSnap, bHasTamper, awUpd, 96u);
  (void)AppendMenuW(hMenu, MF_STRING, YW_TRAY_IDM_CHECK_UPD, awUpd);
  (void)AppendMenuW(hMenu, MF_STRING, YW_TRAY_IDM_ABOUT, L"关于一苇");
  (void)AppendMenuW(hMenu, MF_STRING, YW_TRAY_IDM_QUIT, L"退出一苇");

  (void)GetCursorPos(&pt);
  (void)yw_win_menu_track(hwndHost, hMenu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt, 0);
  (void)DestroyMenu(hMenu);
  return;
}

/* ==================== 托盘断线自动重拉 yiwei_d 节流状态机 ==================== */

void yw_tray_relaunch_fsm_reset(dm_out yw_tray_relaunch_fsm_st *pstFsm)
{
  if (NULL != pstFsm)
  {
    memset(pstFsm, 0, sizeof(*pstFsm));
  }
  return;
}

int yw_tray_relaunch_fsm_on_fail_tick(dm_io yw_tray_relaunch_fsm_st *pstFsm)
{
  int bShouldLaunch = 0;

  if (NULL == pstFsm)
  {
    return 0;
  }
  if (0u == (pstFsm->u32FailTicks % YW_TRAY_DAEMON_RELAUNCH_COOLDOWN_TICKS))
  {
    bShouldLaunch = 1;
    pstFsm->u32LaunchCount++;
  }
  pstFsm->u32FailTicks++;
  if (pstFsm->u32FailTicks >= YW_TRAY_DAEMON_RELAUNCH_COOLDOWN_TICKS)
  {
    pstFsm->u32FailTicks %= YW_TRAY_DAEMON_RELAUNCH_COOLDOWN_TICKS;
  }
  return bShouldLaunch;
}
