/**
 ******************************************************************************
 * @file    test_win_ocr.c
 * @brief   TC-L1-16 单元测试：Windows.Media.Ocr 原生离线识别与缺语言包私有码降级验证。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "yw_cap_win_ocr.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_iPass = 0;
static int g_iFail = 0;

#define YW_CHECK(expr)                                                                             \
  do                                                                                               \
  {                                                                                                \
    (expr) ? (void)(g_iPass++)                                                                     \
           : (void)(g_iFail++, fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr));    \
  } while (0)

static HBITMAP yw__render_text_bgra(const wchar_t *pwText, int32 i32W, int32 i32H,
                                    uint8 **ppu8Bits)
{
  BITMAPINFO stBi;
  void *pvBits = NULL;
  HDC hScr = GetDC(NULL);
  HDC hMem = CreateCompatibleDC(hScr);
  HBITMAP hbm = NULL;
  HGDIOBJ hOldBmp = NULL;
  HFONT hFont = NULL;
  HGDIOBJ hOldFont = NULL;
  RECT rc = {0, 0, i32W, i32H};
  HBRUSH hWhite = CreateSolidBrush(RGB(255, 255, 255));

  memset(&stBi, 0, sizeof(stBi));
  stBi.bmiHeader.biSize = (DWORD)sizeof(BITMAPINFOHEADER);
  stBi.bmiHeader.biWidth = i32W;
  stBi.bmiHeader.biHeight = -i32H;
  stBi.bmiHeader.biPlanes = 1u;
  stBi.bmiHeader.biBitCount = 32u;
  stBi.bmiHeader.biCompression = BI_RGB;

  hbm = CreateDIBSection(hScr, &stBi, DIB_RGB_COLORS, &pvBits, NULL, 0u);
  if (NULL != hScr)
  {
    (void)ReleaseDC(NULL, hScr);
  }
  if ((NULL == hbm) || (NULL == pvBits) || (NULL == hMem))
  {
    if (NULL != hWhite)
    {
      (void)DeleteObject(hWhite);
    }
    if (NULL != hMem)
    {
      (void)DeleteDC(hMem);
    }
    if (NULL != hbm)
    {
      (void)DeleteObject(hbm);
    }
    return NULL;
  }
  hOldBmp = SelectObject(hMem, hbm);
  (void)FillRect(hMem, &rc, hWhite);
  (void)DeleteObject(hWhite);

  hFont = CreateFontW(-42, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                      OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                      DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
  hOldFont = SelectObject(hMem, hFont);
  (void)SetBkMode(hMem, TRANSPARENT);
  (void)SetTextColor(hMem, RGB(0, 0, 0));
  (void)DrawTextW(hMem, pwText, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
  (void)SelectObject(hMem, hOldFont);
  (void)DeleteObject(hFont);
  (void)SelectObject(hMem, hOldBmp);
  (void)DeleteDC(hMem);
  *ppu8Bits = (uint8 *)pvBits;
  return hbm;
}

int main(void)
{
  yw_win_ocr_result_st stRes;
  uint8 au8Tiny[4] = {0, 0, 0, 255};
  uint8 *pu8Bits = NULL;
  HBITMAP hbm = NULL;
  const int32 i32W = 680;
  const int32 i32H = 140;
  int iRc = 0;

  /* 1. 非法入参 / 1x1 极小图必须安全返回私有错误码，不崩溃 */
  memset(&stRes, 0, sizeof(stRes));
  YW_CHECK(YW_WIN_OCR_ERR_FAILED == yw_win_ocr_recognize_bgra(NULL, 64, 64, 256, &stRes));
  YW_CHECK(YW_WIN_OCR_ERR_FAILED == yw_win_ocr_recognize_bgra(au8Tiny, 1, 1, 4, &stRes));
  YW_CHECK(YW_WIN_OCR_ERR_FAILED == yw_win_ocr_recognize_bgra(au8Tiny, 16, 16, 8, &stRes));
  yw_win_ocr_free(&stRes);

  /* 2. 真实 Windows.Media.Ocr 识别清晰白底黑字中/英文位图 */
  hbm = yw__render_text_bgra(L"\x4E00\x82C7\x6D4B\x8BD5 Hello 2026", i32W, i32H, &pu8Bits);
  YW_CHECK((NULL != hbm) && (NULL != pu8Bits));
  if ((NULL != hbm) && (NULL != pu8Bits))
  {
    iRc = yw_win_ocr_recognize_bgra(pu8Bits, i32W, i32H, i32W * 4, &stRes);
    if (YW_WIN_OCR_ERR_NO_LANG == iRc)
    {
      /* 系统未安装任何 Windows OCR 语言包时的优雅私有码降级 */
      YW_CHECK((0u == stRes.u32WordCnt) && (NULL == stRes.pcFullText));
      (void)fprintf(stdout, "test_win_ocr: graceful YW_WIN_OCR_ERR_NO_LANG (-101)\n");
    }
    else
    {
      uint32 wi = 0u;
      int bHasEn = 0;
      int bHasZh = 0;
      YW_CHECK(YW_WIN_OCR_OK == iRc);
      YW_CHECK((stRes.u32WordCnt > 0u) && (NULL != stRes.pcFullText) && (NULL != stRes.pstWords));
      if (NULL != stRes.pcFullText)
      {
        bHasEn = (NULL != strstr(stRes.pcFullText, "Hello")) ||
                 (NULL != strstr(stRes.pcFullText, "2026"));
        bHasZh = (NULL != strstr(stRes.pcFullText, "\xE4\xB8\x80")) ||
                 (NULL != strstr(stRes.pcFullText, "\xE6\xB5\x8B")) ||
                 (NULL != strstr(stRes.pcFullText, "\xE8\xAF\x95"));
        (void)fprintf(stdout, "test_win_ocr: recognized='%s' (words=%u)\n", stRes.pcFullText,
                      (unsigned int)stRes.u32WordCnt);
      }
      YW_CHECK((0 != bHasEn) || (0 != bHasZh));
      for (wi = 0u; wi < stRes.u32WordCnt; wi++)
      {
        const yw_win_ocr_word_st *pW = &stRes.pstWords[wi];
        YW_CHECK((pW->i32X >= 0) && (pW->i32Y >= 0) && (pW->i32W > 0) && (pW->i32H > 0) &&
                 ((pW->i32X + pW->i32W) <= (i32W + 4)) && ((pW->i32Y + pW->i32H) <= (i32H + 4)));
      }
    }
    yw_win_ocr_free(&stRes);
    YW_CHECK((NULL == stRes.pcFullText) && (NULL == stRes.pstWords) && (0u == stRes.u32WordCnt));
    (void)DeleteObject(hbm);
  }

  (void)fprintf(stdout, "test_win_ocr: %d passed, %d failed\n", g_iPass, g_iFail);
  return (0 == g_iFail) ? 0 : 1;
}
