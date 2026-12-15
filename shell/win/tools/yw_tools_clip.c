/**
 ******************************************************************************
 * @file    yw_tools_clip.c
 * @brief   一苇工具同源管道解析、>256 文件护栏、热键格式化与全类型跨机剪贴板同步实现。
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

#include "yw_tools_clip.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* ==================== 平台结构体与动态系统 DLL 绑定（0 额外链接库） ==================== */

typedef struct yw_clip_dropfiles
{
  DWORD pFiles;
  POINT pt;
  BOOL fNC;
  BOOL fWide;
} yw_clip_dropfiles_st;

typedef struct yw_clip_gdip_in
{
  UINT32 u32Version;
  void *pvDebugCb;
  BOOL bSuppressBgThread;
  BOOL bSuppressExtCodecs;
} yw_clip_gdip_in_st;

typedef struct yw_clip_gp_rect
{
  INT iX;
  INT iY;
  INT iWidth;
  INT iHeight;
} yw_clip_gp_rect_st;

typedef struct yw_clip_gp_bmp_data
{
  UINT uWidth;
  UINT uHeight;
  INT iStride;
  INT iPixelFormat;
  void *pvScan0;
  UINT_PTR uReserved;
} yw_clip_gp_bmp_data_st;

typedef UINT(WINAPI *yw_drag_query_file_w_fn)(HANDLE, UINT, LPWSTR, UINT);
typedef BOOL(WINAPI *yw_sddl_to_sd_w_fn)(LPCWSTR, DWORD, PSECURITY_DESCRIPTOR *, PULONG);
typedef int(WINAPI *yw_clip_gp_startup_fn)(ULONG_PTR *, const yw_clip_gdip_in_st *, void *);
typedef int(WINAPI *yw_clip_gp_from_scan0_fn)(INT, INT, INT, INT, BYTE *, void **);
typedef int(WINAPI *yw_clip_gp_from_dib_fn)(const BITMAPINFO *, void *, void **);
typedef int(WINAPI *yw_clip_gp_from_file_fn)(const WCHAR *, void **);
typedef int(WINAPI *yw_clip_gp_save_file_fn)(void *, const WCHAR *, const GUID *, const void *);
typedef int(WINAPI *yw_clip_gp_dispose_fn)(void *);
typedef int(WINAPI *yw_clip_gp_get_dim_fn)(void *, UINT *);
typedef int(WINAPI *yw_clip_gp_lock_bits_fn)(void *, const yw_clip_gp_rect_st *, UINT, INT,
                                             yw_clip_gp_bmp_data_st *);
typedef int(WINAPI *yw_clip_gp_unlock_bits_fn)(void *, yw_clip_gp_bmp_data_st *);

typedef struct yw_clip_gp_api
{
  int bInitTried;
  int bReady;
  ULONG_PTR uToken;
  yw_clip_gp_from_scan0_fn pfFromScan0;
  yw_clip_gp_from_dib_fn pfFromDib;
  yw_clip_gp_from_file_fn pfFromFile;
  yw_clip_gp_save_file_fn pfSaveFile;
  yw_clip_gp_dispose_fn pfDispose;
  yw_clip_gp_get_dim_fn pfGetW;
  yw_clip_gp_get_dim_fn pfGetH;
  yw_clip_gp_lock_bits_fn pfLockBits;
  yw_clip_gp_unlock_bits_fn pfUnlockBits;
} yw_clip_gp_api_st;

static yw_clip_gp_api_st g_stClipGp = {0};
static yw_drag_query_file_w_fn g_pfDragQueryW = NULL;
static int g_bShell32Tried = 0;
static LONG g_lTempImgSeq = 0;

/* 标准 Windows GDI+ PNG 编码器 CLSID {557CF406-1A04-11D3-9A73-0000F81EF32E} */
static const GUID g_stPngEncoderClsid = {
    0x557CF406u, 0x1A04u, 0x11D3u, {0x9Au, 0x73u, 0x00u, 0x00u, 0xF8u, 0x1Eu, 0xF3u, 0x2Eu}};

#define YW__GP_FMT_24BPP_RGB 0x00021808
#define YW__GP_FMT_32BPP_ARGB 0x0026200A
#define YW__GP_LOCK_READ 1u
#define YW__CLIP_IMG_MAX_DIM 16384u

static int yw__clip_gp_ensure(void)
{
  HMODULE hMod = NULL;
  yw_clip_gp_startup_fn pfStart = NULL;
  yw_clip_gdip_in_st stIn;

  if (0 != g_stClipGp.bInitTried)
  {
    return g_stClipGp.bReady;
  }
  g_stClipGp.bInitTried = 1;
  hMod = LoadLibraryW(L"gdiplus.dll");
  if (NULL == hMod)
  {
    return 0;
  }
  pfStart = (yw_clip_gp_startup_fn)(void *)GetProcAddress(hMod, "GdiplusStartup");
  g_stClipGp.pfFromScan0 =
      (yw_clip_gp_from_scan0_fn)(void *)GetProcAddress(hMod, "GdipCreateBitmapFromScan0");
  g_stClipGp.pfFromDib =
      (yw_clip_gp_from_dib_fn)(void *)GetProcAddress(hMod, "GdipCreateBitmapFromGdiDib");
  g_stClipGp.pfFromFile =
      (yw_clip_gp_from_file_fn)(void *)GetProcAddress(hMod, "GdipCreateBitmapFromFile");
  g_stClipGp.pfSaveFile =
      (yw_clip_gp_save_file_fn)(void *)GetProcAddress(hMod, "GdipSaveImageToFile");
  g_stClipGp.pfDispose = (yw_clip_gp_dispose_fn)(void *)GetProcAddress(hMod, "GdipDisposeImage");
  g_stClipGp.pfGetW = (yw_clip_gp_get_dim_fn)(void *)GetProcAddress(hMod, "GdipGetImageWidth");
  g_stClipGp.pfGetH = (yw_clip_gp_get_dim_fn)(void *)GetProcAddress(hMod, "GdipGetImageHeight");
  g_stClipGp.pfLockBits =
      (yw_clip_gp_lock_bits_fn)(void *)GetProcAddress(hMod, "GdipBitmapLockBits");
  g_stClipGp.pfUnlockBits =
      (yw_clip_gp_unlock_bits_fn)(void *)GetProcAddress(hMod, "GdipBitmapUnlockBits");

  if ((NULL == pfStart) || (NULL == g_stClipGp.pfFromScan0) || (NULL == g_stClipGp.pfFromDib) ||
      (NULL == g_stClipGp.pfFromFile) || (NULL == g_stClipGp.pfSaveFile) ||
      (NULL == g_stClipGp.pfDispose) || (NULL == g_stClipGp.pfGetW) ||
      (NULL == g_stClipGp.pfGetH) || (NULL == g_stClipGp.pfLockBits) ||
      (NULL == g_stClipGp.pfUnlockBits))
  {
    return 0;
  }
  memset(&stIn, 0, sizeof(stIn));
  stIn.u32Version = 1u;
  if (0 == pfStart(&g_stClipGp.uToken, &stIn, NULL))
  {
    g_stClipGp.bReady = 1;
  }
  return g_stClipGp.bReady;
}

static yw_drag_query_file_w_fn yw__clip_get_drag_query(void)
{
  if (0 == g_bShell32Tried)
  {
    HMODULE hSh = LoadLibraryW(L"shell32.dll");
    g_bShell32Tried = 1;
    if (NULL != hSh)
    {
      g_pfDragQueryW = (yw_drag_query_file_w_fn)(void *)GetProcAddress(hSh, "DragQueryFileW");
    }
  }
  return g_pfDragQueryW;
}

/* ==================== 管道端点、发送护栏、防回环与热键辅助 ==================== */

int yw_win_tools_pipe_endpoint(dm_in const char *pcDataDir, dm_out char *pcOut, dm_in size_t uCap)
{
  if ((NULL == pcOut) || (uCap < 32u))
  {
    return 0;
  }
  if ((NULL != pcDataDir) && ('\0' != pcDataDir[0]))
  {
    uint32 u32Hash = 2166136261u;
    const char *pcP = pcDataDir;
    while ('\0' != *pcP)
    {
      u32Hash ^= (uint8)(*pcP);
      u32Hash *= 16777619u;
      pcP++;
    }
    (void)snprintf(pcOut, uCap, "\\\\.\\pipe\\yiwei_tools_%08x", u32Hash);
  }
  else
  {
    (void)snprintf(pcOut, uCap, "\\\\.\\pipe\\yiwei_tools");
  }
  return 1;
}

int yw_win_tools_validate_send_count(dm_in uint32 u32Count, dm_out wchar_t *pwMsgOut,
                                     dm_in size_t uMsgCap)
{
  if ((NULL != pwMsgOut) && (uMsgCap > 0u))
  {
    pwMsgOut[0] = L'\0';
  }
  if (0u == u32Count)
  {
    return 0;
  }
  if (u32Count > YW_WIN_TOOLS_SEND_PATH_MAX)
  {
    if ((NULL != pwMsgOut) && (uMsgCap > 0u))
    {
      /* 请把文件放进文件夹后直接发送文件夹 */
      (void)lstrcpynW(
          pwMsgOut,
          L"\x8BF7\x628A\x6587\x4EF6\x653E\x8FDB\x6587\x4EF6\x5939\x540E\x76F4\x63A5\x53D1\x9001\x6587\x4EF6\x5939",
          (int)uMsgCap);
    }
    return 0;
  }
  return 1;
}

int yw_win_tools_clip_should_push(dm_in DWORD dwCurSeq, dm_in DWORD dwAppliedSeq,
                                  dm_in size_t uUtf8Len)
{
  if (dwCurSeq == dwAppliedSeq)
  {
    return 0;
  }
  if ((0u == uUtf8Len) || (uUtf8Len > YW_WIN_TOOLS_CLIP_WIRE_MAX))
  {
    return 0;
  }
  return 1;
}

int yw_win_tools_hotkey_from_vk(dm_in UINT uVk, dm_in int bCtrl, dm_in int bShift, dm_in int bAlt,
                                dm_out char *pcSpecOut, dm_in size_t uCap)
{
  char cKey = '\0';

  if ((NULL == pcSpecOut) || (uCap < 8u))
  {
    return 0;
  }
  pcSpecOut[0] = '\0';
  if ((0 == bCtrl) && (0 == bAlt))
  {
    return 0;
  }
  if ((uVk >= (UINT)'A') && (uVk <= (UINT)'Z'))
  {
    cKey = (char)(uVk + ((UINT)'a' - (UINT)'A'));
  }
  else if ((uVk >= (UINT)'0') && (uVk <= (UINT)'9'))
  {
    cKey = (char)uVk;
  }
  else
  {
    return 0;
  }
  (void)snprintf(pcSpecOut, uCap, "%s%s%s%c", (0 != bCtrl) ? "ctrl+" : "",
                 (0 != bShift) ? "shift+" : "", (0 != bAlt) ? "alt+" : "", cKey);
  return 1;
}

static void yw__wstr_append(wchar_t *pwDst, size_t uCap, const wchar_t *pwPart)
{
  size_t uCur = wcslen(pwDst);
  size_t uAdd = wcslen(pwPart);
  if ((uCur + 1u) >= uCap)
  {
    return;
  }
  if (uAdd > (uCap - 1u - uCur))
  {
    uAdd = uCap - 1u - uCur;
  }
  memcpy(pwDst + uCur, pwPart, uAdd * sizeof(wchar_t));
  pwDst[uCur + uAdd] = L'\0';
}

void yw_win_tools_hotkey_format(dm_in const char *pcSpec, dm_out wchar_t *pwOut,
                                dm_in size_t uCap)
{
  int bCtrl = 0;
  int bShift = 0;
  int bAlt = 0;
  int bWin = 0;
  wchar_t awKey[16] = {0};
  const char *p = pcSpec;

  if ((NULL == pwOut) || (0u == uCap))
  {
    return;
  }
  pwOut[0] = L'\0';
  if ((NULL == pcSpec) || ('\0' == pcSpec[0]))
  {
    (void)lstrcpynW(pwOut, L"Ctrl+Shift+A", (int)uCap);
    return;
  }

  while ('\0' != *p)
  {
    char acTok[24];
    size_t n = 0u;
    while (('\0' != *p) && ((' ' == *p) || ('\t' == *p)))
    {
      p++;
    }
    while (('\0' != *p) && ('+' != *p) && ((n + 1u) < sizeof(acTok)))
    {
      char c = *p++;
      if ((' ' == c) || ('\t' == c))
      {
        continue;
      }
      acTok[n++] = ((c >= 'A') && (c <= 'Z')) ? (char)(c + ('a' - 'A')) : c;
    }
    acTok[n] = '\0';
    if ('+' == *p)
    {
      p++;
    }
    if ((0 == strcmp(acTok, "ctrl")) || (0 == strcmp(acTok, "control")))
    {
      bCtrl = 1;
    }
    else if (0 == strcmp(acTok, "shift"))
    {
      bShift = 1;
    }
    else if ((0 == strcmp(acTok, "alt")) || (0 == strcmp(acTok, "option")) ||
             (0 == strcmp(acTok, "opt")))
    {
      bAlt = 1;
    }
    else if ((0 == strcmp(acTok, "win")) || (0 == strcmp(acTok, "cmd")) ||
             (0 == strcmp(acTok, "command")) || (0 == strcmp(acTok, "meta")))
    {
      bWin = 1;
    }
    else if (n > 0u)
    {
      size_t k = 0u;
      for (k = 0u; (k < n) && ((k + 1u) < 16u); k++)
      {
        char c = acTok[k];
        awKey[k] = (wchar_t)(((c >= 'a') && (c <= 'z')) ? (c - ('a' - 'A')) : c);
      }
      awKey[k] = L'\0';
    }
  }

  if (0 != bCtrl)
  {
    yw__wstr_append(pwOut, uCap, L"Ctrl+");
  }
  if (0 != bShift)
  {
    yw__wstr_append(pwOut, uCap, L"Shift+");
  }
  if (0 != bAlt)
  {
    yw__wstr_append(pwOut, uCap, L"Alt+");
  }
  if (0 != bWin)
  {
    yw__wstr_append(pwOut, uCap, L"Win+");
  }
  if (L'\0' != awKey[0])
  {
    yw__wstr_append(pwOut, uCap, awKey);
  }
  else
  {
    size_t uLen = wcslen(pwOut);
    if ((uLen > 0u) && (L'+' == pwOut[uLen - 1u]))
    {
      pwOut[uLen - 1u] = L'\0';
    }
  }
  if (L'\0' == pwOut[0])
  {
    (void)lstrcpynW(pwOut, L"Ctrl+Shift+A", (int)uCap);
  }
}

/* ==================== Win11 Win+V 历史防污染标记 ==================== */

static void yw__clip_set_dword_fmt(dm_in UINT uFmt, dm_in DWORD dwVal)
{
  HGLOBAL hMem = NULL;
  DWORD *pdw = NULL;

  if (0u == uFmt)
  {
    return;
  }
  hMem = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD));
  if (NULL == hMem)
  {
    return;
  }
  pdw = (DWORD *)GlobalLock(hMem);
  if (NULL == pdw)
  {
    (void)GlobalFree(hMem);
    return;
  }
  *pdw = dwVal;
  (void)GlobalUnlock(hMem);
  if (NULL == SetClipboardData(uFmt, hMem))
  {
    (void)GlobalFree(hMem);
  }
}

static void yw__clip_mark_transient(void)
{
  static UINT s_uFmtExcludeMon = 0u;
  static UINT s_uFmtCanHistory = 0u;
  static UINT s_uFmtCanCloud = 0u;

  if (0u == s_uFmtExcludeMon)
  {
    s_uFmtExcludeMon = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
  }
  if (0u == s_uFmtCanHistory)
  {
    s_uFmtCanHistory = RegisterClipboardFormatW(L"CanIncludeInClipboardHistory");
  }
  if (0u == s_uFmtCanCloud)
  {
    s_uFmtCanCloud = RegisterClipboardFormatW(L"CanUploadToCloudClipboard");
  }
  yw__clip_set_dword_fmt(s_uFmtExcludeMon, 0u);
  yw__clip_set_dword_fmt(s_uFmtCanHistory, 0u);
  yw__clip_set_dword_fmt(s_uFmtCanCloud, 0u);
}

/* ==================== DIB <-> PNG 文件与 HDROP 编解码 ==================== */

static int yw__clip_create_private_file(dm_in const wchar_t *pwPath)
{
  SECURITY_ATTRIBUTES stSa;
  PSECURITY_DESCRIPTOR pSd = NULL;
  HANDLE hFile = INVALID_HANDLE_VALUE;
  HMODULE hAdv = GetModuleHandleW(L"advapi32.dll");
  yw_sddl_to_sd_w_fn pfSddl = NULL;

  if (NULL == hAdv)
  {
    hAdv = LoadLibraryW(L"advapi32.dll");
  }
  if (NULL != hAdv)
  {
    pfSddl = (yw_sddl_to_sd_w_fn)(void *)GetProcAddress(
        hAdv, "ConvertStringSecurityDescriptorToSecurityDescriptorW");
  }
  memset(&stSa, 0, sizeof(stSa));
  stSa.nLength = sizeof(stSa);
  if ((NULL != pfSddl) && (0 != pfSddl(L"D:P(A;;FA;;;OW)", 1u /* SDDL_REVISION_1 */, &pSd, NULL)))
  {
    stSa.lpSecurityDescriptor = pSd;
  }
  hFile = CreateFileW(pwPath, GENERIC_WRITE, 0u, (NULL != pSd) ? &stSa : NULL, CREATE_ALWAYS,
                      FILE_ATTRIBUTE_TEMPORARY | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED, NULL);
  if (NULL != pSd)
  {
    (void)LocalFree(pSd);
  }
  if (INVALID_HANDLE_VALUE == hFile)
  {
    return 0;
  }
  (void)CloseHandle(hFile);
  return 1;
}

int yw_tools_clip_encode_dib_to_png_file(dm_in const void *pvDib, dm_in size_t uDibBytes,
                                         dm_in const wchar_t *pwPngPath)
{
  const BITMAPINFOHEADER *pHdr = (const BITMAPINFOHEADER *)pvDib;
  uint32 uW = 0u;
  uint32 uH = 0u;
  int bTopDown = 0;
  uint32 uBpp = 0u;
  size_t uExtra = 0u;
  size_t uSrcStride = 0u;
  size_t uNeedBits = 0u;
  const uint8 *pu8Bits = NULL;
  void *pGpBmp = NULL;
  uint8 *pu8TmpBuf = NULL;
  int iOk = 0;

  if ((NULL == pvDib) || (NULL == pwPngPath) || (L'\0' == pwPngPath[0]) ||
      (uDibBytes < sizeof(BITMAPINFOHEADER)) || (uDibBytes > YW_WIN_TOOLS_CLIP_IMG_MAX))
  {
    return 0;
  }
  if ((pHdr->biSize < sizeof(BITMAPINFOHEADER)) || (pHdr->biSize > uDibBytes) ||
      (pHdr->biWidth <= 0) || (0 == pHdr->biHeight))
  {
    return 0;
  }
  uW = (uint32)pHdr->biWidth;
  if (pHdr->biHeight < 0)
  {
    bTopDown = 1;
    uH = (uint32)(-(int64)pHdr->biHeight);
  }
  else
  {
    uH = (uint32)pHdr->biHeight;
  }
  uBpp = (uint32)pHdr->biBitCount;
  if ((uW > YW__CLIP_IMG_MAX_DIM) || (uH > YW__CLIP_IMG_MAX_DIM) ||
      (((uint64)uW * (uint64)uH * 4u) > (uint64)YW_WIN_TOOLS_CLIP_IMG_MAX))
  {
    return 0;
  }

  if ((pHdr->biSize == sizeof(BITMAPINFOHEADER)) && (BI_BITFIELDS == pHdr->biCompression))
  {
    uExtra = 3u * sizeof(DWORD);
  }
  else if (uBpp <= 8u)
  {
    uint32 uClr = (0u != pHdr->biClrUsed) ? pHdr->biClrUsed : (1u << uBpp);
    uExtra = (size_t)uClr * sizeof(RGBQUAD);
  }
  else if ((pHdr->biSize > sizeof(BITMAPINFOHEADER)) && (0u != pHdr->biClrUsed))
  {
    uExtra = (size_t)pHdr->biClrUsed * sizeof(RGBQUAD);
  }
  if (((size_t)pHdr->biSize + uExtra) >= uDibBytes)
  {
    return 0;
  }
  pu8Bits = (const uint8 *)pvDib + pHdr->biSize + uExtra;
  uSrcStride = ((((size_t)uW * (size_t)uBpp) + 31u) / 32u) * 4u;
  uNeedBits = uSrcStride * (size_t)uH;

  if (0 == yw__clip_gp_ensure())
  {
    return 0;
  }

  if (((32u == uBpp) || (24u == uBpp)) &&
      ((BI_RGB == pHdr->biCompression) || (BI_BITFIELDS == pHdr->biCompression)) &&
      ((uDibBytes - ((size_t)pHdr->biSize + uExtra)) >= uNeedBits))
  {
    int iFmt = (32u == uBpp) ? YW__GP_FMT_32BPP_ARGB : YW__GP_FMT_24BPP_RGB;
    size_t uDstStride = (32u == uBpp) ? ((size_t)uW * 4u) : ((((size_t)uW * 3u) + 3u) & ~(size_t)3u);
    uint32 y = 0u;
    int bHasAlpha = 0;

    pu8TmpBuf = (uint8 *)malloc(uDstStride * (size_t)uH);
    if (NULL == pu8TmpBuf)
    {
      return 0;
    }
    for (y = 0u; y < uH; y++)
    {
      uint32 uSrcY = (0 != bTopDown) ? y : (uH - 1u - y);
      const uint8 *pSrcRow = pu8Bits + ((size_t)uSrcY * uSrcStride);
      uint8 *pDstRow = pu8TmpBuf + ((size_t)y * uDstStride);
      size_t uCopy = (32u == uBpp) ? ((size_t)uW * 4u) : ((size_t)uW * 3u);
      memcpy(pDstRow, pSrcRow, uCopy);
      if (32u == uBpp)
      {
        uint32 x = 0u;
        for (x = 0u; (0 == bHasAlpha) && (x < uW); x++)
        {
          if (0u != pDstRow[(size_t)x * 4u + 3u])
          {
            bHasAlpha = 1;
          }
        }
      }
    }
    if ((32u == uBpp) && (0 == bHasAlpha))
    {
      for (y = 0u; y < uH; y++)
      {
        uint8 *pRow = pu8TmpBuf + ((size_t)y * uDstStride);
        uint32 x = 0u;
        for (x = 0u; x < uW; x++)
        {
          pRow[(size_t)x * 4u + 3u] = 0xFFu;
        }
      }
    }
    if (0 != g_stClipGp.pfFromScan0((INT)uW, (INT)uH, (INT)uDstStride, iFmt, pu8TmpBuf, &pGpBmp))
    {
      pGpBmp = NULL;
    }
  }
  else
  {
    if (0 != g_stClipGp.pfFromDib((const BITMAPINFO *)pvDib, (void *)(uintptr_t)pu8Bits, &pGpBmp))
    {
      pGpBmp = NULL;
    }
  }

  if (NULL != pGpBmp)
  {
    (void)yw__clip_create_private_file(pwPngPath);
    if (0 == g_stClipGp.pfSaveFile(pGpBmp, pwPngPath, &g_stPngEncoderClsid, NULL))
    {
      iOk = 1;
    }
    (void)g_stClipGp.pfDispose(pGpBmp);
  }
  free(pu8TmpBuf);
  if (0 == iOk)
  {
    (void)DeleteFileW(pwPngPath);
  }
  return iOk;
}

int yw_tools_clip_decode_png_file_to_dib(dm_in const wchar_t *pwPngPath, dm_out HGLOBAL *phDibOut)
{
  WIN32_FILE_ATTRIBUTE_DATA stFa;
  void *pGpBmp = NULL;
  UINT uW = 0u;
  UINT uH = 0u;
  yw_clip_gp_rect_st stRc;
  yw_clip_gp_bmp_data_st stBd;
  size_t uDibBytes = 0u;
  HGLOBAL hDib = NULL;
  uint8 *pu8Dst = NULL;
  BITMAPINFOHEADER *pHdr = NULL;
  UINT y = 0u;

  if ((NULL == pwPngPath) || (L'\0' == pwPngPath[0]) || (NULL == phDibOut))
  {
    return 0;
  }
  *phDibOut = NULL;
  if (!GetFileAttributesExW(pwPngPath, GetFileExInfoStandard, &stFa) ||
      (0u != (stFa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)))
  {
    return 0;
  }
  {
    uint64 u64Sz = (((uint64)stFa.nFileSizeHigh) << 32u) | (uint64)stFa.nFileSizeLow;
    if ((0u == u64Sz) || (u64Sz > (uint64)YW_WIN_TOOLS_CLIP_IMG_MAX))
    {
      return 0;
    }
  }
  if (0 == yw__clip_gp_ensure())
  {
    return 0;
  }
  if ((0 != g_stClipGp.pfFromFile(pwPngPath, &pGpBmp)) || (NULL == pGpBmp))
  {
    return 0;
  }
  if ((0 != g_stClipGp.pfGetW(pGpBmp, &uW)) || (0 != g_stClipGp.pfGetH(pGpBmp, &uH)) ||
      (0u == uW) || (0u == uH) || (uW > YW__CLIP_IMG_MAX_DIM) || (uH > YW__CLIP_IMG_MAX_DIM) ||
      (((uint64)uW * (uint64)uH * 4u) > (uint64)YW_WIN_TOOLS_CLIP_IMG_MAX))
  {
    (void)g_stClipGp.pfDispose(pGpBmp);
    return 0;
  }

  stRc.iX = 0;
  stRc.iY = 0;
  stRc.iWidth = (INT)uW;
  stRc.iHeight = (INT)uH;
  memset(&stBd, 0, sizeof(stBd));
  if (0 != g_stClipGp.pfLockBits(pGpBmp, &stRc, YW__GP_LOCK_READ, YW__GP_FMT_32BPP_ARGB, &stBd))
  {
    (void)g_stClipGp.pfDispose(pGpBmp);
    return 0;
  }

  uDibBytes = sizeof(BITMAPINFOHEADER) + ((size_t)uW * (size_t)uH * 4u);
  hDib = GlobalAlloc(GMEM_MOVEABLE, uDibBytes);
  if (NULL != hDib)
  {
    pu8Dst = (uint8 *)GlobalLock(hDib);
    if (NULL != pu8Dst)
    {
      pHdr = (BITMAPINFOHEADER *)pu8Dst;
      memset(pHdr, 0, sizeof(*pHdr));
      pHdr->biSize = (DWORD)sizeof(BITMAPINFOHEADER);
      pHdr->biWidth = (LONG)uW;
      pHdr->biHeight = (LONG)uH; /* 标准底向上 DIB，兼容性最好 */
      pHdr->biPlanes = 1u;
      pHdr->biBitCount = 32u;
      pHdr->biCompression = BI_RGB;
      pHdr->biSizeImage = (DWORD)((size_t)uW * (size_t)uH * 4u);
      for (y = 0u; y < uH; y++)
      {
        const uint8 *pSrcRow =
            (const uint8 *)stBd.pvScan0 + ((intptr_t)(uH - 1u - y) * (intptr_t)stBd.iStride);
        uint8 *pDstRow = pu8Dst + sizeof(BITMAPINFOHEADER) + ((size_t)y * (size_t)uW * 4u);
        memcpy(pDstRow, pSrcRow, (size_t)uW * 4u);
      }
      (void)GlobalUnlock(hDib);
      *phDibOut = hDib;
    }
    else
    {
      (void)GlobalFree(hDib);
    }
  }
  (void)g_stClipGp.pfUnlockBits(pGpBmp, &stBd);
  (void)g_stClipGp.pfDispose(pGpBmp);
  return (NULL != *phDibOut) ? 1 : 0;
}

static int yw__clip_build_hdrop_impl(dm_in const char *pcUtf8Lines, dm_in size_t uLen,
                                     dm_in int bRequireExists, dm_out HGLOBAL *phDropOut)
{
  const char *pCur = pcUtf8Lines;
  const char *pEnd = (NULL != pcUtf8Lines) ? (pcUtf8Lines + uLen) : NULL;
  const size_t uMaxW = (SIZE_MAX - sizeof(yw_clip_dropfiles_st)) / sizeof(wchar_t);
  wchar_t *pwScratch = NULL;
  size_t uScratchCap = 0u;
  wchar_t *pwAcc = NULL;
  size_t uAccLen = 0u;
  size_t uAccCap = 0u;
  uint32 uCnt = 0u;
  int bErr = 0;
  size_t uTotalW = 0u;
  HGLOBAL hMem = NULL;
  uint8 *pu8Raw = NULL;
  yw_clip_dropfiles_st *pDf = NULL;
  wchar_t *pwDst = NULL;

  if ((NULL == pcUtf8Lines) || (0u == uLen) || (NULL == phDropOut))
  {
    return 0;
  }
  *phDropOut = NULL;

  /* 单趟转换、按需校验存在性并暂存合法宽路径，杜绝两趟 TOCTOU 与堆越界写 */
  while ((pCur < pEnd) && (uCnt < YW_WIN_TOOLS_SEND_PATH_MAX) && (0 == bErr))
  {
    const char *pLineE = pCur;
    size_t uLineLen = 0u;
    while ((pLineE < pEnd) && ('\n' != *pLineE))
    {
      pLineE++;
    }
    uLineLen = (size_t)(pLineE - pCur);
    while ((uLineLen > 0u) && ('\r' == pCur[uLineLen - 1u]))
    {
      uLineLen--;
    }
    if ((uLineLen > 0u) && (uLineLen <= (size_t)INT32_MAX))
    {
      int iW = MultiByteToWideChar(CP_UTF8, 0u, pCur, (int)uLineLen, NULL, 0);
      if (iW > 0)
      {
        size_t uPathW = (size_t)iW + 1u;
        if (uPathW > uScratchCap)
        {
          wchar_t *pwTmp = NULL;
          if (uPathW > uMaxW)
          {
            bErr = 1;
            break;
          }
          pwTmp = (wchar_t *)realloc(pwScratch, uPathW * sizeof(wchar_t));
          if (NULL == pwTmp)
          {
            bErr = 1;
            break;
          }
          pwScratch = pwTmp;
          uScratchCap = uPathW;
        }
        if (iW == MultiByteToWideChar(CP_UTF8, 0u, pCur, (int)uLineLen, pwScratch, iW))
        {
          pwScratch[iW] = L'\0';
          if ((0 == bRequireExists) || (INVALID_FILE_ATTRIBUTES != GetFileAttributesW(pwScratch)))
          {
            /* 额外预留 1 个 wchar_t 供末尾双 NUL 终结 */
            if ((uPathW >= uMaxW) || (uAccLen > (uMaxW - uPathW - 1u)))
            {
              bErr = 1;
              break;
            }
            if ((uAccLen + uPathW + 1u) > uAccCap)
            {
              size_t uNeed = uAccLen + uPathW + 1u;
              size_t uNewCap = (uAccCap > 0u) ? uAccCap : 512u;
              wchar_t *pwNew = NULL;
              while (uNewCap < uNeed)
              {
                uNewCap = (uNewCap <= (uMaxW / 2u)) ? (uNewCap * 2u) : uNeed;
              }
              pwNew = (wchar_t *)realloc(pwAcc, uNewCap * sizeof(wchar_t));
              if (NULL == pwNew)
              {
                bErr = 1;
                break;
              }
              pwAcc = pwNew;
              uAccCap = uNewCap;
            }
            memcpy(pwAcc + uAccLen, pwScratch, uPathW * sizeof(wchar_t));
            uAccLen += uPathW;
            uCnt++;
          }
        }
      }
    }
    pCur = (pLineE < pEnd) ? (pLineE + 1) : pEnd;
  }

  free(pwScratch);
  if ((0 != bErr) || (0u == uCnt) || (NULL == pwAcc))
  {
    free(pwAcc);
    return 0;
  }
  pwAcc[uAccLen] = L'\0';
  uTotalW = uAccLen + 1u;

  hMem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT,
                     sizeof(yw_clip_dropfiles_st) + (uTotalW * sizeof(wchar_t)));
  if (NULL == hMem)
  {
    free(pwAcc);
    return 0;
  }
  pu8Raw = (uint8 *)GlobalLock(hMem);
  if (NULL == pu8Raw)
  {
    (void)GlobalFree(hMem);
    free(pwAcc);
    return 0;
  }
  pDf = (yw_clip_dropfiles_st *)pu8Raw;
  pDf->pFiles = (DWORD)sizeof(yw_clip_dropfiles_st);
  pDf->fWide = TRUE;
  pwDst = (wchar_t *)(pu8Raw + sizeof(yw_clip_dropfiles_st));
  memcpy(pwDst, pwAcc, uTotalW * sizeof(wchar_t));
  (void)GlobalUnlock(hMem);
  free(pwAcc);
  *phDropOut = hMem;
  return 1;
}

int yw_tools_clip_build_hdrop(dm_in const char *pcUtf8Lines, dm_in size_t uLen,
                              dm_out HGLOBAL *phDropOut)
{
  return yw__clip_build_hdrop_impl(pcUtf8Lines, uLen, 0, phDropOut);
}

int yw_tools_clip_build_existing_hdrop(dm_in const char *pcUtf8Lines, dm_in size_t uLen,
                                       dm_out HGLOBAL *phDropOut)
{
  return yw__clip_build_hdrop_impl(pcUtf8Lines, uLen, 1, phDropOut);
}

int yw_tools_clip_parse_hdrop(dm_in HANDLE hDrop, dm_out char *pcOutUtf8, dm_in size_t uCap,
                              dm_out uint32 *pu32FileCnt, dm_out uint64 *pu64TotalBytes)
{
  yw_drag_query_file_w_fn pfDrag = yw__clip_get_drag_query();
  UINT uTotal = 0u;
  UINT i = 0u;
  size_t uOff = 0u;
  uint32 uValid = 0u;
  uint64 u64Bytes = 0u;

  if ((NULL == hDrop) || (NULL == pcOutUtf8) || (uCap < 2u))
  {
    return 0;
  }
  pcOutUtf8[0] = '\0';
  if (NULL != pu32FileCnt)
  {
    *pu32FileCnt = 0u;
  }
  if (NULL != pu64TotalBytes)
  {
    *pu64TotalBytes = 0u;
  }
  if (NULL == pfDrag)
  {
    return 0;
  }
  uTotal = pfDrag(hDrop, 0xFFFFFFFFu, NULL, 0u);
  if ((0u == uTotal) || (uTotal > YW_WIN_TOOLS_SEND_PATH_MAX))
  {
    return 0;
  }
  for (i = 0u; i < uTotal; i++)
  {
    wchar_t awPath[MAX_PATH * 2];
    int iNeed = 0;
    WIN32_FILE_ATTRIBUTE_DATA stFa;

    if (0u == pfDrag(hDrop, i, awPath, MAX_PATH * 2))
    {
      continue;
    }
    iNeed = WideCharToMultiByte(CP_UTF8, 0u, awPath, -1, NULL, 0, NULL, NULL);
    if (iNeed <= 1)
    {
      continue;
    }
    if ((uOff + ((uValid > 0u) ? 1u : 0u) + (size_t)(iNeed - 1)) >= uCap)
    {
      return 0;
    }
    if (uValid > 0u)
    {
      pcOutUtf8[uOff++] = '\n';
    }
    if (iNeed != WideCharToMultiByte(CP_UTF8, 0u, awPath, -1, pcOutUtf8 + uOff, iNeed, NULL, NULL))
    {
      continue;
    }
    uOff += (size_t)(iNeed - 1);
    uValid++;
    if (GetFileAttributesExW(awPath, GetFileExInfoStandard, &stFa) &&
        (0u == (stFa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)))
    {
      u64Bytes += (((uint64)stFa.nFileSizeHigh) << 32u) | (uint64)stFa.nFileSizeLow;
    }
  }
  pcOutUtf8[uOff] = '\0';
  if (0u == uValid)
  {
    return 0;
  }
  if (NULL != pu32FileCnt)
  {
    *pu32FileCnt = uValid;
  }
  if (NULL != pu64TotalBytes)
  {
    *pu64TotalBytes = (u64Bytes > 0u) ? u64Bytes : (uint64)uOff;
  }
  return 1;
}

/* ==================== 剪贴板快照、读写与同步状态机 ==================== */

static void yw__clip_clear_saved(dm_io yw_tools_clip_st *pstClip)
{
  free(pstClip->pwSavedLocalClip);
  pstClip->pwSavedLocalClip = NULL;
  free(pstClip->pvSavedBlob);
  pstClip->pvSavedBlob = NULL;
  pstClip->uSavedBlobBytes = 0u;
  pstClip->uSavedFmt = 0u;
}

void yw_tools_clip_init(dm_out yw_tools_clip_st *pstClip)
{
  if (NULL != pstClip)
  {
    memset(pstClip, 0, sizeof(*pstClip));
  }
}

void yw_tools_clip_set_push_ex(dm_io yw_tools_clip_st *pstClip,
                               dm_in yw_tools_clip_push_ex_cb pfPushEx, dm_io void *pvUser)
{
  if (NULL == pstClip)
  {
    return;
  }
  pstClip->pfPushEx = pfPushEx;
  pstClip->pvPushExUser = pvUser;
}

void yw_tools_clip_set_enabled(dm_io yw_tools_clip_st *pstClip, dm_in HWND hwndHost,
                               dm_in int bEnabled)
{
  if ((NULL == pstClip) || (NULL == hwndHost))
  {
    return;
  }
  if ((0 != bEnabled) && (0 == pstClip->bListenerAttached))
  {
    if (0 != AddClipboardFormatListener(hwndHost))
    {
      pstClip->bListenerAttached = 1;
      pstClip->dwAppliedClipSeq = GetClipboardSequenceNumber();
    }
  }
  else if ((0 == bEnabled) && (0 != pstClip->bListenerAttached))
  {
    (void)RemoveClipboardFormatListener(hwndHost);
    pstClip->bListenerAttached = 0;
    pstClip->bGuestClipActive = 0;
    yw__clip_clear_saved(pstClip);
  }
}

void yw_tools_clip_fini(dm_io yw_tools_clip_st *pstClip, dm_in HWND hwndHost)
{
  if (NULL == pstClip)
  {
    return;
  }
  yw_tools_clip_set_enabled(pstClip, hwndHost, 0);
  yw__clip_clear_saved(pstClip);
}

static wchar_t *yw__clip_read_unicode(dm_in HWND hwnd)
{
  HANDLE hData = NULL;
  const wchar_t *pwSrc = NULL;
  wchar_t *pwOut = NULL;
  size_t uLen = 0u;

  if (!OpenClipboard(hwnd))
  {
    return NULL;
  }
  hData = GetClipboardData(CF_UNICODETEXT);
  if (NULL != hData)
  {
    pwSrc = (const wchar_t *)GlobalLock(hData);
    if (NULL != pwSrc)
    {
      uLen = wcslen(pwSrc);
      if (uLen <= YW_WIN_TOOLS_CLIP_WIRE_MAX)
      {
        pwOut = (wchar_t *)malloc((uLen + 1u) * sizeof(wchar_t));
        if (NULL != pwOut)
        {
          memcpy(pwOut, pwSrc, (uLen + 1u) * sizeof(wchar_t));
        }
      }
      (void)GlobalUnlock(hData);
    }
  }
  (void)CloseClipboard();
  return pwOut;
}

static void *yw__clip_read_raw_fmt(dm_in HWND hwnd, dm_in UINT uFmt, dm_in size_t uMaxBytes,
                                   dm_out size_t *puBytesOut)
{
  HANDLE hData = NULL;
  SIZE_T uSz = 0u;
  const void *pvSrc = NULL;
  void *pvOut = NULL;

  if (NULL != puBytesOut)
  {
    *puBytesOut = 0u;
  }
  if (!OpenClipboard(hwnd))
  {
    return NULL;
  }
  hData = GetClipboardData(uFmt);
  if (NULL != hData)
  {
    uSz = GlobalSize(hData);
    if ((uSz > 0u) && (uSz <= uMaxBytes))
    {
      pvSrc = GlobalLock(hData);
      if (NULL != pvSrc)
      {
        pvOut = malloc((size_t)uSz);
        if (NULL != pvOut)
        {
          memcpy(pvOut, pvSrc, (size_t)uSz);
          if (NULL != puBytesOut)
          {
            *puBytesOut = (size_t)uSz;
          }
        }
        (void)GlobalUnlock(hData);
      }
    }
  }
  (void)CloseClipboard();
  return pvOut;
}

static int yw__clip_write_hglobal(dm_in HWND hwnd, dm_in UINT uFmt, dm_in HGLOBAL hMem,
                                  dm_in int bTransient)
{
  if (!OpenClipboard(hwnd))
  {
    if (NULL != hMem)
    {
      (void)GlobalFree(hMem);
    }
    return 0;
  }
  (void)EmptyClipboard();
  if ((0u != uFmt) && (NULL != hMem))
  {
    if (NULL == SetClipboardData(uFmt, hMem))
    {
      (void)GlobalFree(hMem);
      (void)CloseClipboard();
      return 0;
    }
  }
  if (0 != bTransient)
  {
    yw__clip_mark_transient();
  }
  (void)CloseClipboard();
  return 1;
}

static int yw__clip_write_unicode(dm_in HWND hwnd, dm_in const wchar_t *pwText,
                                  dm_in int bTransient)
{
  size_t uChars = (NULL != pwText) ? (wcslen(pwText) + 1u) : 0u;
  HGLOBAL hMem = NULL;
  wchar_t *pwDst = NULL;

  if (0u == uChars)
  {
    return yw__clip_write_hglobal(hwnd, 0u, NULL, bTransient);
  }
  hMem = GlobalAlloc(GMEM_MOVEABLE, uChars * sizeof(wchar_t));
  if (NULL == hMem)
  {
    return 0;
  }
  pwDst = (wchar_t *)GlobalLock(hMem);
  if (NULL == pwDst)
  {
    (void)GlobalFree(hMem);
    return 0;
  }
  memcpy(pwDst, pwText, uChars * sizeof(wchar_t));
  (void)GlobalUnlock(hMem);
  return yw__clip_write_hglobal(hwnd, CF_UNICODETEXT, hMem, bTransient);
}

static int yw__clip_write_raw_fmt(dm_in HWND hwnd, dm_in UINT uFmt, dm_in const void *pvData,
                                  dm_in size_t uBytes, dm_in int bTransient)
{
  HGLOBAL hMem = NULL;
  void *pvDst = NULL;

  if ((0u == uFmt) || (NULL == pvData) || (0u == uBytes))
  {
    return 0;
  }
  hMem = GlobalAlloc(GMEM_MOVEABLE, uBytes);
  if (NULL == hMem)
  {
    return 0;
  }
  pvDst = GlobalLock(hMem);
  if (NULL == pvDst)
  {
    (void)GlobalFree(hMem);
    return 0;
  }
  memcpy(pvDst, pvData, uBytes);
  (void)GlobalUnlock(hMem);
  return yw__clip_write_hglobal(hwnd, uFmt, hMem, bTransient);
}

static void yw__clip_snapshot_local(dm_io yw_tools_clip_st *pstClip, dm_in HWND hwndHost)
{
  yw__clip_clear_saved(pstClip);
  if (IsClipboardFormatAvailable(CF_HDROP))
  {
    pstClip->pvSavedBlob = yw__clip_read_raw_fmt(hwndHost, CF_HDROP, YW_WIN_TOOLS_CLIP_IMG_MAX,
                                                 &pstClip->uSavedBlobBytes);
    if (NULL != pstClip->pvSavedBlob)
    {
      pstClip->uSavedFmt = CF_HDROP;
      return;
    }
  }
  if (IsClipboardFormatAvailable(CF_UNICODETEXT))
  {
    pstClip->pwSavedLocalClip = yw__clip_read_unicode(hwndHost);
    if (NULL != pstClip->pwSavedLocalClip)
    {
      pstClip->uSavedFmt = CF_UNICODETEXT;
      return;
    }
  }
  if (IsClipboardFormatAvailable(CF_DIB))
  {
    pstClip->pvSavedBlob = yw__clip_read_raw_fmt(hwndHost, CF_DIB, YW_WIN_TOOLS_CLIP_IMG_MAX,
                                                 &pstClip->uSavedBlobBytes);
    if (NULL != pstClip->pvSavedBlob)
    {
      pstClip->uSavedFmt = CF_DIB;
      return;
    }
  }
  if (IsClipboardFormatAvailable(CF_DIBV5))
  {
    pstClip->pvSavedBlob = yw__clip_read_raw_fmt(hwndHost, CF_DIBV5, YW_WIN_TOOLS_CLIP_IMG_MAX,
                                                 &pstClip->uSavedBlobBytes);
    if (NULL != pstClip->pvSavedBlob)
    {
      pstClip->uSavedFmt = CF_DIBV5;
    }
  }
}

static void yw__clip_push_wstr_legacy(dm_in const wchar_t *pwText, dm_in uint8 u8Back,
                                      dm_in yw_tools_clip_push_cb pfPush, dm_io void *pvUser)
{
  int iNeed = 0;
  char *pcUtf8 = NULL;

  if ((NULL == pwText) || (L'\0' == pwText[0]) || (NULL == pfPush))
  {
    return;
  }
  iNeed = WideCharToMultiByte(CP_UTF8, 0u, pwText, -1, NULL, 0, NULL, NULL);
  if ((iNeed <= 1) || ((size_t)(iNeed - 1) > YW_WIN_TOOLS_CLIP_WIRE_MAX))
  {
    return;
  }
  pcUtf8 = (char *)malloc((size_t)iNeed);
  if ((NULL != pcUtf8) &&
      (iNeed == WideCharToMultiByte(CP_UTF8, 0u, pwText, -1, pcUtf8, iNeed, NULL, NULL)))
  {
    pfPush(pvUser, u8Back, (const uint8 *)pcUtf8, (uint32)(iNeed - 1));
  }
  free(pcUtf8);
}

static void yw__clip_collect_and_push_ex(dm_in HWND hwndHost, dm_in uint8 u8Back,
                                         dm_in yw_tools_clip_push_ex_cb pfPushEx, dm_io void *pvUser)
{
  if (NULL == pfPushEx)
  {
    return;
  }

  /* 1) 文件路径列表（CF_HDROP -> YW_SHARE_CLIP_FILE_PATHS，含 50MB/64 项护栏） */
  if (IsClipboardFormatAvailable(CF_HDROP))
  {
    if (OpenClipboard(hwndHost))
    {
      HANDLE hDrop = GetClipboardData(CF_HDROP);
      if (NULL != hDrop)
      {
        char *pcLines = (char *)malloc(YW_WIN_TOOLS_CLIP_WIRE_MAX + 1u);
        uint32 uFileCnt = 0u;
        uint64 u64Total = 0u;
        if ((NULL != pcLines) &&
            (0 != yw_tools_clip_parse_hdrop(hDrop, pcLines, YW_WIN_TOOLS_CLIP_WIRE_MAX + 1u,
                                            &uFileCnt, &u64Total)))
        {
          size_t uLen = strlen(pcLines);
          (void)CloseClipboard();
          if ((uLen > 0u) && (uLen <= YW_WIN_TOOLS_CLIP_WIRE_MAX) && (uFileCnt > 0u) &&
              (uFileCnt <= YW_WIN_TOOLS_CLIP_FILES_MAX_CNT) &&
              (u64Total <= YW_WIN_TOOLS_CLIP_FILES_MAX_BYTES))
          {
            pfPushEx(pvUser, (uint8)YW_SHARE_CLIP_FILE_PATHS, u8Back, uFileCnt,
                     (const uint8 *)pcLines, (uint32)uLen, u64Total);
          }
          free(pcLines);
          return;
        }
        free(pcLines);
      }
      (void)CloseClipboard();
    }
    return;
  }

  /* 2) 纯文本（CF_UNICODETEXT -> YW_SHARE_CLIP_TEXT） */
  if (IsClipboardFormatAvailable(CF_UNICODETEXT))
  {
    wchar_t *pwText = yw__clip_read_unicode(hwndHost);
    if (NULL != pwText)
    {
      int iNeed = WideCharToMultiByte(CP_UTF8, 0u, pwText, -1, NULL, 0, NULL, NULL);
      if ((iNeed > 1) && ((size_t)(iNeed - 1) <= YW_WIN_TOOLS_CLIP_WIRE_MAX))
      {
        char *pcUtf8 = (char *)malloc((size_t)iNeed);
        if ((NULL != pcUtf8) &&
            (iNeed == WideCharToMultiByte(CP_UTF8, 0u, pwText, -1, pcUtf8, iNeed, NULL, NULL)))
        {
          uint32 uLen = (uint32)(iNeed - 1);
          pfPushEx(pvUser, (uint8)YW_SHARE_CLIP_TEXT, u8Back, 0u, (const uint8 *)pcUtf8, uLen,
                   (uint64)uLen);
        }
        free(pcUtf8);
      }
      free(pwText);
      return;
    }
  }

  /* 3) 图片（仅无文本/文件时：CF_DIB / CF_DIBV5 -> 临时 0600 PNG -> YW_SHARE_CLIP_IMAGE_PATH） */
  if (IsClipboardFormatAvailable(CF_DIB) || IsClipboardFormatAvailable(CF_DIBV5))
  {
    UINT uFmt = IsClipboardFormatAvailable(CF_DIBV5) ? CF_DIBV5 : CF_DIB;
    size_t uDibBytes = 0u;
    void *pvDib = yw__clip_read_raw_fmt(hwndHost, uFmt, YW_WIN_TOOLS_CLIP_IMG_MAX, &uDibBytes);
    if ((NULL == pvDib) && (CF_DIBV5 == uFmt) && IsClipboardFormatAvailable(CF_DIB))
    {
      pvDib = yw__clip_read_raw_fmt(hwndHost, CF_DIB, YW_WIN_TOOLS_CLIP_IMG_MAX, &uDibBytes);
    }
    if (NULL != pvDib)
    {
      wchar_t awDir[MAX_PATH] = {0};
      wchar_t awPng[MAX_PATH * 2] = {0};
      DWORD dwDirN = GetTempPathW(MAX_PATH, awDir);
      if ((dwDirN > 0u) && (dwDirN < MAX_PATH))
      {
        LONG lSeq = InterlockedIncrement(&g_lTempImgSeq);
        (void)_snwprintf(awPng, MAX_PATH * 2, L"%lsyw_clip_%lu_%llu_%ld.png", awDir,
                         (unsigned long)GetCurrentProcessId(),
                         (unsigned long long)GetTickCount64(), (long)lSeq);
        awPng[(MAX_PATH * 2) - 1] = L'\0';
        if (0 != yw_tools_clip_encode_dib_to_png_file(pvDib, uDibBytes, awPng))
        {
          WIN32_FILE_ATTRIBUTE_DATA stFa;
          uint64 u64PngBytes = 0u;
          if (GetFileAttributesExW(awPng, GetFileExInfoStandard, &stFa))
          {
            u64PngBytes = (((uint64)stFa.nFileSizeHigh) << 32u) | (uint64)stFa.nFileSizeLow;
          }
          if ((u64PngBytes > 0u) && (u64PngBytes <= (uint64)YW_WIN_TOOLS_CLIP_IMG_MAX))
          {
            char acUtf8[MAX_PATH * 3] = {0};
            int iN = WideCharToMultiByte(CP_UTF8, 0u, awPng, -1, acUtf8, (int)sizeof(acUtf8), NULL,
                                         NULL);
            if ((iN > 1) && ((size_t)(iN - 1) <= YW_WIN_TOOLS_CLIP_WIRE_MAX))
            {
              pfPushEx(pvUser, (uint8)YW_SHARE_CLIP_IMAGE_PATH, u8Back, 0u, (const uint8 *)acUtf8,
                       (uint32)(iN - 1), u64PngBytes);
            }
          }
          else
          {
            (void)DeleteFileW(awPng);
          }
        }
      }
      free(pvDib);
    }
  }
}

void yw_tools_clip_on_update_ex(dm_io yw_tools_clip_st *pstClip, dm_in HWND hwndHost,
                                dm_in yw_tools_clip_push_ex_cb pfPushEx, dm_io void *pvUser)
{
  DWORD dwCurSeq = 0u;

  if ((NULL == pstClip) || (0 == pstClip->bListenerAttached) || (NULL == pfPushEx))
  {
    return;
  }
  dwCurSeq = GetClipboardSequenceNumber();
  if (dwCurSeq == pstClip->dwAppliedClipSeq)
  {
    return;
  }
  yw__clip_collect_and_push_ex(hwndHost, 0u, pfPushEx, pvUser);
}

void yw_tools_clip_on_update(dm_io yw_tools_clip_st *pstClip, dm_in HWND hwndHost,
                             dm_in yw_tools_clip_push_cb pfPush, dm_io void *pvUser)
{
  DWORD dwCurSeq = 0u;
  wchar_t *pwText = NULL;
  int iUtf8 = 0;

  if ((NULL == pstClip) || (0 == pstClip->bListenerAttached))
  {
    return;
  }
  if (NULL != pstClip->pfPushEx)
  {
    yw_tools_clip_on_update_ex(pstClip, hwndHost, pstClip->pfPushEx, pstClip->pvPushExUser);
    return;
  }
  if (NULL == pfPush)
  {
    return;
  }
  dwCurSeq = GetClipboardSequenceNumber();
  if (dwCurSeq == pstClip->dwAppliedClipSeq)
  {
    return;
  }
  if (!IsClipboardFormatAvailable(CF_UNICODETEXT))
  {
    return;
  }
  pwText = yw__clip_read_unicode(hwndHost);
  if (NULL == pwText)
  {
    return;
  }
  iUtf8 = WideCharToMultiByte(CP_UTF8, 0u, pwText, -1, NULL, 0, NULL, NULL);
  if ((iUtf8 > 1) && (0 != yw_win_tools_clip_should_push(dwCurSeq, pstClip->dwAppliedClipSeq,
                                                         (size_t)(iUtf8 - 1))))
  {
    yw__clip_push_wstr_legacy(pwText, 0u, pfPush, pvUser);
  }
  free(pwText);
}

void yw_tools_clip_on_apply(dm_io yw_tools_clip_st *pstClip, dm_in HWND hwndHost,
                            dm_in const yw_shell_share_ev_st *pstEv)
{
  int bWritten = 0;

  if ((NULL == pstClip) || (NULL == pstEv))
  {
    return;
  }
  if ((0u != pstEv->u32ClipNo) && (pstEv->u32ClipNo <= pstClip->u32LastRemoteClipNo))
  {
    return;
  }
  if (0 == pstClip->bGuestClipActive)
  {
    yw__clip_snapshot_local(pstClip, hwndHost);
  }

  if ((uint8)YW_SHARE_CLIP_CLEAR == pstEv->u8ClipKind)
  {
    bWritten = yw__clip_write_unicode(hwndHost, NULL, 1);
  }
  else if (((uint8)YW_SHARE_CLIP_TEXT == pstEv->u8ClipKind) && (NULL != pstEv->pu8ClipData) &&
           (pstEv->u32ClipLen > 0u) && (pstEv->u32ClipLen <= YW_WIN_TOOLS_CLIP_WIRE_MAX))
  {
    int iW = MultiByteToWideChar(CP_UTF8, 0u, (const char *)pstEv->pu8ClipData,
                                 (int)pstEv->u32ClipLen, NULL, 0);
    wchar_t *pwBuf = (iW > 0) ? (wchar_t *)malloc(((size_t)iW + 1u) * sizeof(wchar_t)) : NULL;
    if ((NULL != pwBuf) &&
        (iW == MultiByteToWideChar(CP_UTF8, 0u, (const char *)pstEv->pu8ClipData,
                                   (int)pstEv->u32ClipLen, pwBuf, iW)))
    {
      pwBuf[iW] = L'\0';
      bWritten = yw__clip_write_unicode(hwndHost, pwBuf, 1);
    }
    free(pwBuf);
  }
  else if (((uint8)YW_SHARE_CLIP_IMAGE_PATH == pstEv->u8ClipKind) && (NULL != pstEv->pu8ClipData) &&
           (pstEv->u32ClipLen > 0u) && (pstEv->u32ClipLen <= YW_WIN_TOOLS_CLIP_WIRE_MAX))
  {
    int iW = MultiByteToWideChar(CP_UTF8, 0u, (const char *)pstEv->pu8ClipData,
                                 (int)pstEv->u32ClipLen, NULL, 0);
    wchar_t *pwPath = (iW > 0) ? (wchar_t *)malloc(((size_t)iW + 1u) * sizeof(wchar_t)) : NULL;
    if ((NULL != pwPath) &&
        (iW == MultiByteToWideChar(CP_UTF8, 0u, (const char *)pstEv->pu8ClipData,
                                   (int)pstEv->u32ClipLen, pwPath, iW)))
    {
      HGLOBAL hDib = NULL;
      pwPath[iW] = L'\0';
      if ((0 != yw_tools_clip_decode_png_file_to_dib(pwPath, &hDib)) && (NULL != hDib))
      {
        bWritten = yw__clip_write_hglobal(hwndHost, CF_DIB, hDib, 1);
      }
    }
    free(pwPath);
  }
  else if (((uint8)YW_SHARE_CLIP_FILE_PATHS == pstEv->u8ClipKind) && (NULL != pstEv->pu8ClipData) &&
           (pstEv->u32ClipLen > 0u) && (pstEv->u32ClipLen <= YW_WIN_TOOLS_CLIP_WIRE_MAX))
  {
    HGLOBAL hDrop = NULL;
    if ((0 != yw_tools_clip_build_existing_hdrop((const char *)pstEv->pu8ClipData,
                                                 pstEv->u32ClipLen, &hDrop)) &&
        (NULL != hDrop))
    {
      bWritten = yw__clip_write_hglobal(hwndHost, CF_HDROP, hDrop, 1);
    }
  }

  if (0 != bWritten)
  {
    pstClip->u32LastRemoteClipNo = pstEv->u32ClipNo;
    pstClip->dwAppliedClipSeq = GetClipboardSequenceNumber();
    pstClip->bGuestClipActive = 1;
  }
  else if (0 == pstClip->bGuestClipActive)
  {
    yw__clip_clear_saved(pstClip);
  }
}

static void yw__clip_restore_saved(dm_io yw_tools_clip_st *pstClip, dm_in HWND hwndHost)
{
  int bRestored = 0;

  if ((NULL != pstClip->pwSavedLocalClip) &&
      ((0u == pstClip->uSavedFmt) || (CF_UNICODETEXT == pstClip->uSavedFmt)))
  {
    bRestored = yw__clip_write_unicode(hwndHost, pstClip->pwSavedLocalClip, 1);
  }
  else if ((0u != pstClip->uSavedFmt) && (NULL != pstClip->pvSavedBlob) &&
           (pstClip->uSavedBlobBytes > 0u))
  {
    bRestored = yw__clip_write_raw_fmt(hwndHost, pstClip->uSavedFmt, pstClip->pvSavedBlob,
                                       pstClip->uSavedBlobBytes, 1);
  }
  if (0 != bRestored)
  {
    pstClip->dwAppliedClipSeq = GetClipboardSequenceNumber();
  }
  yw__clip_clear_saved(pstClip);
  pstClip->bGuestClipActive = 0;
}

void yw_tools_clip_on_restore_ex(dm_io yw_tools_clip_st *pstClip, dm_in HWND hwndHost,
                                 dm_in yw_tools_clip_push_ex_cb pfPushEx, dm_io void *pvUser)
{
  if (NULL == pstClip)
  {
    return;
  }
  if ((0 != pstClip->bGuestClipActive) &&
      (GetClipboardSequenceNumber() != pstClip->dwAppliedClipSeq))
  {
    yw__clip_collect_and_push_ex(hwndHost, 1u, pfPushEx, pvUser);
  }
  yw__clip_restore_saved(pstClip, hwndHost);
}
