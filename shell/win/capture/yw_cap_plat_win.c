/**
 * @file    yw_cap_plat_win.c
 * @brief   Windows 原生多屏截图、宣纸白矢量工具栏、样式条、8 手柄缩放、
 *          透明内联文字、交互式 OCR 拖选、长截屏侧边预览与 1:1 贴图浮窗。
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "yw_cap_win_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const COLORREF g_acrPalette[YW__CAP_COLOR_CNT] = {
    RGB(0xE0, 0x3A, 0x2E), RGB(0xF2, 0xB7, 0x05), RGB(0x2E, 0xB8, 0x5C),
    RGB(0x2B, 0x6E, 0xF2), RGB(0x1A, 0x1A, 0x1A), RGB(0xFF, 0xFF, 0xFF)};
static const int32 g_ai32StrokePx[YW__CAP_SIZE_CNT] = {2, 3, 6};
static const int32 g_ai32FontPx[YW__CAP_SIZE_CNT] = {14, 18, 28};
static const int32 g_ai32DotDiam[YW__CAP_SIZE_CNT] = {4, 8, 12};
static const int g_aiHDirs[8][2] = {{-1, -1}, {0, -1}, {1, -1}, {-1, 0}, {1, 0}, {-1, 1}, {0, 1}, {1, 1}};
static const yw_cap_icon_id_et g_aeTbIcons[YW__CAP_TB_BTN_CNT] = {
    YW_ICON_RECT, YW_ICON_ELLIPSE, YW_ICON_ARROW, YW_ICON_PEN, YW_ICON_TEXT, YW_ICON_MOSAIC,
    YW_ICON_OCR, YW_ICON_LONG, YW_ICON_UNDO, YW_ICON_REDO, YW_ICON_PIN, YW_ICON_SAVE, YW_ICON_CANCEL, YW_ICON_DONE};
static const wchar_t *const g_apwTbTips[YW__CAP_TB_BTN_CNT] = {
    L"矩形", L"椭圆", L"箭头", L"画笔", L"文字", L"马赛克", L"识别文字 (OCR)", L"长截屏",
    L"撤销 (Ctrl+Z)", L"重做 (Ctrl+Shift+Z)", L"贴图", L"保存", L"取消 (Esc)", L"完成 (Enter)"};

/* ==================== 基础 DPI、显示器、字体与会话清理 ==================== */

static void yw__cap_enable_dpi_v2(void)
{
  typedef BOOL(WINAPI * fn_dpi_ctx_t)(DPI_AWARENESS_CONTEXT);
  HMODULE hU32 = GetModuleHandleW(L"user32.dll");
  fn_dpi_ctx_t pf = (NULL != hU32) ? (fn_dpi_ctx_t)(void *)GetProcAddress(hU32, "SetProcessDpiAwarenessContext") : NULL;
  if (NULL != pf) (void)pf(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
}

int32 yw_cap_win_scale(dm_in int32 i32Px, dm_in int32 i32Dpi)
{
  return ((i32Px * ((i32Dpi > 0) ? i32Dpi : 96)) + 48) / 96;
}

static int32 yw__cap_dpi_for_mon(dm_in HMONITOR hMon)
{
  typedef HRESULT(WINAPI * fn_mon_dpi_t)(HMONITOR, int, UINT *, UINT *);
  static HMODULE s_hShcore = NULL;
  static fn_mon_dpi_t s_pfDpi = NULL;
  static int s_bTried = 0;
  UINT uX = 96u, uY = 96u;
  if (0 == s_bTried)
  {
    s_bTried = 1;
    s_hShcore = LoadLibraryW(L"shcore.dll");
    if (NULL != s_hShcore) s_pfDpi = (fn_mon_dpi_t)(void *)GetProcAddress(s_hShcore, "GetDpiForMonitor");
  }
  if ((NULL != s_pfDpi) && (NULL != hMon) && SUCCEEDED(s_pfDpi(hMon, 0, &uX, &uY)) && (uX >= 72u)) return (int32)uX;
  return 96;
}

void yw_cap_win_mon_for_client_pt(dm_in const yw_cap_win_plat_st *pP, dm_in POINT ptClient,
                                  dm_out RECT *prcClientMon, dm_out int32 *pi32Dpi)
{
  POINT ptScr = {ptClient.x + pP->i32VirtX, ptClient.y + pP->i32VirtY};
  HMONITOR hMon = MonitorFromPoint(ptScr, MONITOR_DEFAULTTONEAREST);
  MONITORINFO stMi;
  memset(&stMi, 0, sizeof(stMi));
  stMi.cbSize = sizeof(stMi);
  if ((NULL != hMon) && GetMonitorInfoW(hMon, &stMi))
  {
    SetRect(prcClientMon, stMi.rcMonitor.left - pP->i32VirtX, stMi.rcMonitor.top - pP->i32VirtY,
            stMi.rcMonitor.right - pP->i32VirtX, stMi.rcMonitor.bottom - pP->i32VirtY);
    if (NULL != pi32Dpi) *pi32Dpi = yw__cap_dpi_for_mon(hMon);
    return;
  }
  SetRect(prcClientMon, 0, 0, pP->i32VirtW, pP->i32VirtH);
  if (NULL != pi32Dpi) *pi32Dpi = 96;
}

static void yw__cap_norm_rect(dm_in POINT a, dm_in POINT b, dm_out RECT *prc)
{
  prc->left = (a.x < b.x) ? a.x : b.x; prc->right = (a.x > b.x) ? a.x : b.x;
  prc->top = (a.y < b.y) ? a.y : b.y; prc->bottom = (a.y > b.y) ? a.y : b.y;
}

static void yw__cap_clamp_pt(dm_in const RECT *prc, dm_io POINT *pPt)
{
  if (pPt->x < prc->left) pPt->x = prc->left;
  if (pPt->x > prc->right) pPt->x = prc->right;
  if (pPt->y < prc->top) pPt->y = prc->top;
  if (pPt->y > prc->bottom) pPt->y = prc->bottom;
}

static void yw__cap_push_ev(dm_io yw_cap_win_plat_st *pP, dm_in uint8 u8Kind, dm_in uint8 u8End,
                            dm_in int32 i32Err, dm_in const char *pcPath)
{
  yw_cap_ui_ev_st stEv;
  memset(&stEv, 0, sizeof(stEv));
  stEv.u8Kind = u8Kind; stEv.u8SessionEnd = u8End; stEv.i32Err = i32Err;
  if ((NULL != pcPath) && ('\0' != pcPath[0])) (void)snprintf(stEv.acPath, sizeof(stEv.acPath), "%s", pcPath);
  (void)yw_cap_core_push_ui_ev(pP->pstCore, &stEv);
}

void yw_cap_win_show_toast(dm_io yw_cap_win_plat_st *pP, dm_in const wchar_t *pwMsg, dm_in UINT uMs)
{
  if (NULL != pP->hwndOverlay) (void)KillTimer(pP->hwndOverlay, YW__CAP_TOAST_TIMER_ID);
  if ((NULL == pwMsg) || (L'\0' == pwMsg[0])) pP->awToast[0] = L'\0';
  else
  {
    (void)lstrcpynW(pP->awToast, pwMsg, 128);
    if ((NULL != pP->hwndOverlay) && (uMs > 0u)) (void)SetTimer(pP->hwndOverlay, YW__CAP_TOAST_TIMER_ID, uMs, NULL);
  }
  if (NULL != pP->hwndOverlay) (void)InvalidateRect(pP->hwndOverlay, NULL, FALSE);
}

static void yw__cap_hide_tip(dm_io yw_cap_win_plat_st *pP)
{
  if (NULL != pP->hwndOverlay) (void)KillTimer(pP->hwndOverlay, YW__CAP_TIP_TIMER_ID);
  pP->i32TipTb = -1;
  if (0 != pP->bTipVisible) { pP->bTipVisible = 0; if (NULL != pP->hwndOverlay) (void)InvalidateRect(pP->hwndOverlay, NULL, FALSE); }
}

static void yw__cap_free_session_res(dm_io yw_cap_win_plat_st *pP)
{
  if (NULL != pP->hwndOverlay) { (void)KillTimer(pP->hwndOverlay, YW__CAP_TIP_TIMER_ID); (void)KillTimer(pP->hwndOverlay, YW__CAP_TOAST_TIMER_ID); }
  yw_cap_long_destroy_windows(pP);
  if (NULL != pP->hwndTextEdit) { (void)DestroyWindow(pP->hwndTextEdit); pP->hwndTextEdit = NULL; pP->pfEditOldProc = NULL; }
  if (NULL != pP->hEditFont) { (void)DeleteObject(pP->hEditFont); pP->hEditFont = NULL; }
  if (NULL != pP->hbmFrozen) { (void)DeleteObject(pP->hbmFrozen); pP->hbmFrozen = NULL; pP->pu8FrozenBits = NULL; }
  if (NULL != pP->hbmDim) { (void)DeleteObject(pP->hbmDim); pP->hbmDim = NULL; pP->pu8DimBits = NULL; }
  if (NULL != pP->hbmBack) { (void)DeleteObject(pP->hbmBack); pP->hbmBack = NULL; pP->pu8BackBits = NULL; }
  free(pP->pi32OcrRows); pP->pi32OcrRows = NULL;
  yw_win_ocr_free(&pP->stOcrRes);
  pP->bOcrBusy = 0; pP->bOcrActive = 0; pP->bOcrPicking = 0; pP->bOcrHasPick = 0;
  pP->i32OcrAnchor = -1; pP->i32OcrFocus = -1;
  pP->bHasSel = 0; pP->bSelecting = 0; pP->bMovingSel = 0; pP->bResizingSel = 0;
  pP->bHasHoverWnd = 0; pP->bDrawingAnnot = 0; pP->i32ResizeIdx = -1;
  pP->i32HoverTb = -1; pP->i32TipTb = -1; pP->bTipVisible = 0; pP->i32HoverOcrBtn = 0;
  pP->eTool = YW_ANNOT_NONE;
  yw_cap_annot_reset(&pP->stAnnot);
  memset(&pP->stPreview, 0, sizeof(pP->stPreview));
  pP->awToast[0] = L'\0';
}

void yw_cap_win_close_overlay(dm_io yw_cap_win_plat_st *pP, dm_in uint8 u8EvKind,
                              dm_in int32 i32Err, dm_in const char *pcPath)
{
  HWND hwndOvl = pP->hwndOverlay;
  pP->hwndOverlay = NULL;
  pP->u32OcrGen++;
  yw__cap_free_session_res(pP);
  if (NULL != hwndOvl) (void)DestroyWindow(hwndOvl);
  yw__cap_push_ev(pP, u8EvKind, 1u, i32Err, pcPath);
}

static uint8 *yw__cap_crop_selection_bgra(dm_in const yw_cap_win_plat_st *pP, dm_out int32 *pi32W,
                                          dm_out int32 *pi32H)
{
  int32 iW = pP->rcSel.right - pP->rcSel.left, iH = pP->rcSel.bottom - pP->rcSel.top;
  HBITMAP hbm = NULL;
  uint8 *pu8Bits = NULL, *pu8Out = NULL;
  HDC hScr = NULL, hDstDc = NULL, hSrcDc = NULL;
  HGDIOBJ hOldDst = NULL, hOldSrc = NULL;
  size_t uPx = 0u, k = 0u;

  if ((NULL == pP->hbmFrozen) || (iW <= 1) || (iH <= 1)) return NULL;
  hbm = yw_cap_create_dib32(iW, iH, &pu8Bits);
  if ((NULL == hbm) || (NULL == pu8Bits)) return NULL;
  hScr = GetDC(NULL); hDstDc = CreateCompatibleDC(hScr); hSrcDc = CreateCompatibleDC(hScr);
  if (NULL != hScr) (void)ReleaseDC(NULL, hScr);
  hOldDst = SelectObject(hDstDc, hbm); hOldSrc = SelectObject(hSrcDc, pP->hbmFrozen);
  (void)BitBlt(hDstDc, 0, 0, iW, iH, hSrcDc, pP->rcSel.left, pP->rcSel.top, SRCCOPY);
  yw_cap_annot_render(hDstDc, pu8Bits, iW, iH, pP->rcSel.left, pP->rcSel.top, &pP->stAnnot, NULL);
  (void)SelectObject(hSrcDc, hOldSrc); (void)SelectObject(hDstDc, hOldDst);
  (void)DeleteDC(hSrcDc); (void)DeleteDC(hDstDc);
  uPx = (size_t)iW * (size_t)iH;
  pu8Out = (uint8 *)malloc(uPx * 4u);
  if (NULL != pu8Out)
  {
    memcpy(pu8Out, pu8Bits, uPx * 4u);
    for (k = 0u; k < uPx; k++) pu8Out[(k * 4u) + 3u] = 0xFFu;
    *pi32W = iW; *pi32H = iH;
  }
  (void)DeleteObject(hbm);
  return pu8Out;
}

/* ==================== 异步 WinRT OCR 与交互式拖选 ==================== */

static DWORD WINAPI yw__cap_ocr_thread_proc(LPVOID pvParam)
{
  yw_cap_ocr_job_st *pJob = (yw_cap_ocr_job_st *)pvParam;
  if (NULL == pJob) return 0u;
  pJob->iRc = yw_win_ocr_recognize_bgra(pJob->pu8Bgra, pJob->i32W, pJob->i32H, pJob->i32W * 4, &pJob->stRes);
  free(pJob->pu8Bgra); pJob->pu8Bgra = NULL;
  if ((NULL == pJob->hwndTarget) || (0 == PostMessageW(pJob->hwndTarget, WM_YW_CAP_OCR_DONE, 0u, (LPARAM)pJob)))
  { yw_win_ocr_free(&pJob->stRes); free(pJob); }
  return 0u;
}

void yw_cap_win_ocr_off(dm_io yw_cap_win_plat_st *pP)
{
  if ((0 == pP->bOcrActive) && (0 == pP->bOcrBusy)) return;
  pP->u32OcrGen++; pP->bOcrBusy = 0; pP->bOcrActive = 0; pP->bOcrPicking = 0; pP->bOcrHasPick = 0;
  pP->i32OcrAnchor = -1; pP->i32OcrFocus = -1;
  free(pP->pi32OcrRows); pP->pi32OcrRows = NULL;
  yw_win_ocr_free(&pP->stOcrRes);
  yw_cap_win_show_toast(pP, NULL, 0u);
  if (NULL != pP->hwndOverlay) (void)InvalidateRect(pP->hwndOverlay, NULL, FALSE);
}

static void yw__cap_start_ocr(dm_io yw_cap_win_plat_st *pP)
{
  int32 iW = 0, iH = 0;
  uint8 *pu8Crop = NULL;
  yw_cap_ocr_job_st *pJob = NULL;
  HANDLE hTh = NULL;
  yw_cap_win_commit_text_edit(pP, 1);
  if ((0 == pP->bHasSel) || (0 != pP->bOcrBusy)) return;
  pu8Crop = yw__cap_crop_selection_bgra(pP, &iW, &iH);
  if (NULL == pu8Crop) return;
  pJob = (yw_cap_ocr_job_st *)calloc(1u, sizeof(*pJob));
  if (NULL == pJob) { free(pu8Crop); return; }
  pP->eTool = YW_ANNOT_NONE; pP->bOcrActive = 1; pP->bOcrHasPick = 0; pP->bOcrPicking = 0;
  pP->i32OcrAnchor = -1; pP->i32OcrFocus = -1;
  free(pP->pi32OcrRows); pP->pi32OcrRows = NULL; yw_win_ocr_free(&pP->stOcrRes);
  /* 投递给常驻宿主窗 hwndHost，避免极窄窗口销毁竞态导致 pJob 泄漏 */
  pP->u32OcrGen++; pJob->hwndTarget = pP->hwndHost; pJob->u32Gen = pP->u32OcrGen;
  pJob->pu8Bgra = pu8Crop; pJob->i32W = iW; pJob->i32H = iH; pP->bOcrBusy = 1;
  yw_cap_win_show_toast(pP, L"正在离线识别文字…", 30000u);
  hTh = CreateThread(NULL, 0u, yw__cap_ocr_thread_proc, pJob, 0u, NULL);
  if (NULL != hTh) (void)CloseHandle(hTh);
  else { free(pJob->pu8Bgra); free(pJob); pP->bOcrBusy = 0; pP->bOcrActive = 0; }
}

static void yw__cap_ocr_build_rows(dm_io yw_cap_win_plat_st *pP)
{
  uint32 n = pP->stOcrRes.u32WordCnt, i = 0u;
  int32 iRow = 0, iLead = 0;
  free(pP->pi32OcrRows); pP->pi32OcrRows = NULL;
  if (0u == n) return;
  pP->pi32OcrRows = (int32 *)calloc(n, sizeof(int32));
  if (NULL == pP->pi32OcrRows) return;
  for (i = 1u; i < n; i++)
  {
    const yw_win_ocr_word_st *pL = &pP->stOcrRes.pstWords[iLead], *pW = &pP->stOcrRes.pstWords[i];
    double dMinH = (double)((pL->i32H < pW->i32H) ? pL->i32H : pW->i32H);
    if (fabs(((double)pL->i32Y + (double)pL->i32H * 0.5) - ((double)pW->i32Y + (double)pW->i32H * 0.5)) >= (dMinH * 0.55))
    { iRow++; iLead = (int32)i; }
    pP->pi32OcrRows[i] = iRow;
  }
}

static int32 yw__cap_ocr_hit_word(dm_in const yw_cap_win_plat_st *pP, dm_in POINT pt)
{
  uint32 n = pP->stOcrRes.u32WordCnt, i = 0u;
  double dBestDy = 1e9, dBestDx = 1e9;
  int32 iBestRow = 0, iBestIdx = -1;
  if ((0u == n) || (NULL == pP->pi32OcrRows)) return -1;
  for (i = 0u; i < n; i++)
  {
    const yw_win_ocr_word_st *pW = &pP->stOcrRes.pstWords[i];
    int32 y0 = pP->rcSel.top + pW->i32Y, y1 = y0 + pW->i32H;
    double dy = (pt.y < y0) ? (double)(y0 - pt.y) : ((pt.y > y1) ? (double)(pt.y - y1) : 0.0);
    if (dy < dBestDy) { dBestDy = dy; iBestRow = pP->pi32OcrRows[i]; }
  }
  for (i = 0u; i < n; i++)
  {
    const yw_win_ocr_word_st *pW = &pP->stOcrRes.pstWords[i];
    int32 x0 = pP->rcSel.left + pW->i32X, x1 = x0 + pW->i32W;
    double dx = 0.0;
    if (pP->pi32OcrRows[i] != iBestRow) continue;
    dx = (pt.x < x0) ? (double)(x0 - pt.x) : ((pt.x > x1) ? (double)(pt.x - x1) : 0.0);
    if (dx < dBestDx) { dBestDx = dx; iBestIdx = (int32)i; }
  }
  return iBestIdx;
}

static void yw__cap_ocr_pick_bounds(dm_in const yw_cap_win_plat_st *pP, dm_out uint32 *puLo, dm_out uint32 *puHi)
{
  int32 lo = (pP->i32OcrAnchor < pP->i32OcrFocus) ? pP->i32OcrAnchor : pP->i32OcrFocus;
  int32 hi = (pP->i32OcrAnchor > pP->i32OcrFocus) ? pP->i32OcrAnchor : pP->i32OcrFocus;
  if (lo < 0) lo = 0;
  if ((uint32)hi >= pP->stOcrRes.u32WordCnt) hi = (int32)pP->stOcrRes.u32WordCnt - 1;
  *puLo = (uint32)lo; *puHi = (uint32)hi;
}

static uint32 yw__cap_ocr_count_picked(dm_in const yw_cap_win_plat_st *pP)
{
  uint32 uLo = 0u, uHi = 0u, i = 0u, uCnt = 0u;
  if ((0 == pP->bOcrHasPick) || (0u == pP->stOcrRes.u32WordCnt)) return 0u;
  yw__cap_ocr_pick_bounds(pP, &uLo, &uHi);
  for (i = uLo; i <= uHi; i++)
  {
    const yw_win_ocr_word_st *pW = &pP->stOcrRes.pstWords[i];
    const uint8 *pS = (const uint8 *)(pP->stOcrRes.pcUtf8Pool + pW->u32TextOff);
    uint32 k = 0u;
    for (k = 0u; k < pW->u32TextLen; k++)
      if (((pS[k] & 0xC0u) != 0x80u) && (pS[k] > ' ')) uCnt++;
  }
  return uCnt;
}

static int yw__cap_is_alnum(dm_in unsigned char c)
{
  return ((c >= '0') && (c <= '9')) || ((c >= 'A') && (c <= 'Z')) || ((c >= 'a') && (c <= 'z'));
}

static void yw__cap_ocr_pick_all(dm_io yw_cap_win_plat_st *pP)
{
  if ((0 == pP->bOcrActive) || (0u == pP->stOcrRes.u32WordCnt)) return;
  pP->bOcrHasPick = 1; pP->i32OcrAnchor = 0; pP->i32OcrFocus = (int32)pP->stOcrRes.u32WordCnt - 1;
  if (NULL != pP->hwndOverlay) (void)InvalidateRect(pP->hwndOverlay, NULL, FALSE);
}

static void yw__cap_ocr_copy_picked(dm_io yw_cap_win_plat_st *pP)
{
  uint32 uLo = 0u, uHi = 0u, i = 0u;
  size_t uCap = 16u, uLen = 0u;
  char *pcBuf = NULL;
  if ((0 == pP->bOcrActive) || (0u == pP->stOcrRes.u32WordCnt)) return;
  if (0 != pP->bOcrHasPick) yw__cap_ocr_pick_bounds(pP, &uLo, &uHi);
  else { uLo = 0u; uHi = pP->stOcrRes.u32WordCnt - 1u; }
  for (i = uLo; i <= uHi; i++) uCap += (size_t)pP->stOcrRes.pstWords[i].u32TextLen + 2u;
  pcBuf = (char *)malloc(uCap);
  if (NULL == pcBuf) return;
  for (i = uLo; i <= uHi; i++)
  {
    const yw_win_ocr_word_st *pW = &pP->stOcrRes.pstWords[i];
    const char *pcW = pP->stOcrRes.pcUtf8Pool + pW->u32TextOff;
    if ((i > uLo) && (NULL != pP->pi32OcrRows))
    {
      if (pP->pi32OcrRows[i] != pP->pi32OcrRows[i - 1u]) pcBuf[uLen++] = '\n';
      else if ((uLen > 0u) && (pW->u32TextLen > 0u) && yw__cap_is_alnum((unsigned char)pcBuf[uLen - 1u]) &&
               yw__cap_is_alnum((unsigned char)pcW[0])) pcBuf[uLen++] = ' ';
    }
    if (pW->u32TextLen > 0u) { memcpy(pcBuf + uLen, pcW, pW->u32TextLen); uLen += pW->u32TextLen; }
  }
  pcBuf[uLen] = '\0';
  if (uLen > 0u)
  {
    (void)yw_cap_copy_utf8_clipboard(pP->hwndOverlay, pcBuf);
    yw__cap_push_ev(pP, (uint8)YW_CAP_EV_OCR_DONE, 0u, 0, NULL);
    yw_cap_win_show_toast(pP, L"已复制", YW__CAP_TOAST_MS);
  }
  free(pcBuf);
}

static void yw__cap_on_ocr_done(dm_io yw_cap_win_plat_st *pP, dm_in yw_cap_ocr_job_st *pJob)
{
  if (NULL == pJob) return;
  if ((pJob->u32Gen == pP->u32OcrGen) && (NULL != pP->hwndOverlay))
  {
    pP->bOcrBusy = 0; yw_win_ocr_free(&pP->stOcrRes); free(pP->pi32OcrRows); pP->pi32OcrRows = NULL;
    if ((YW_WIN_OCR_OK == pJob->iRc) && (pJob->stRes.u32WordCnt > 0u))
    {
      pP->stOcrRes = pJob->stRes; memset(&pJob->stRes, 0, sizeof(pJob->stRes));
      pP->bOcrActive = 1; pP->bOcrHasPick = 0; yw__cap_ocr_build_rows(pP); yw_cap_win_show_toast(pP, NULL, 0u);
    }
    else if (YW_WIN_OCR_ERR_NO_LANG == pJob->iRc)
    { pP->bOcrActive = 0; yw_cap_win_show_toast(pP, L"请在 Windows 语言设置中安装中/英文识别包", 2200u); }
    else { pP->bOcrActive = 0; yw_cap_win_show_toast(pP, L"没有识别到文字", 1400u); }
    (void)InvalidateRect(pP->hwndOverlay, NULL, FALSE);
  }
  yw_win_ocr_free(&pJob->stRes); free(pJob);
}

/* ==================== 窗口悬停、8 手柄与浮层 UI 布局 ==================== */

typedef struct yw__hover_ctx { HWND hwndSelf; POINT ptScr; RECT rcFound; int bFound; } yw__hover_ctx_st;

static BOOL CALLBACK yw__cap_enum_wnd_cb(HWND hwnd, LPARAM lParam)
{
  yw__hover_ctx_st *pC = (yw__hover_ctx_st *)lParam;
  RECT rc;
  if ((hwnd == pC->hwndSelf) || (!IsWindowVisible(hwnd)) || IsIconic(hwnd) ||
      (0 != (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW))) return TRUE;
  if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc))) && !GetWindowRect(hwnd, &rc)) return TRUE;
  if (((rc.right - rc.left) >= 40) && ((rc.bottom - rc.top) >= 40) && PtInRect(&rc, pC->ptScr))
  { pC->rcFound = rc; pC->bFound = 1; return FALSE; }
  return TRUE;
}

static void yw__cap_update_hover_wnd(dm_io yw_cap_win_plat_st *pP, dm_in POINT ptClient)
{
  yw__hover_ctx_st stC = {pP->hwndOverlay, {ptClient.x + pP->i32VirtX, ptClient.y + pP->i32VirtY}, {0}, 0};
  (void)EnumWindows(yw__cap_enum_wnd_cb, (LPARAM)&stC);
  pP->bHasHoverWnd = stC.bFound;
  if (0 != stC.bFound)
    SetRect(&pP->rcHoverWnd, stC.rcFound.left - pP->i32VirtX, stC.rcFound.top - pP->i32VirtY,
            stC.rcFound.right - pP->i32VirtX, stC.rcFound.bottom - pP->i32VirtY);
}

static POINT yw__cap_handle_pt(dm_in const RECT *prc, dm_in int iIdx)
{
  int32 xs[3] = {prc->left, (prc->left + prc->right) / 2, prc->right};
  int32 ys[3] = {prc->top, (prc->top + prc->bottom) / 2, prc->bottom};
  POINT pt = {xs[g_aiHDirs[iIdx][0] + 1], ys[g_aiHDirs[iIdx][1] + 1]};
  return pt;
}

static int32 yw__cap_hit_handle(dm_in const yw_cap_win_plat_st *pP, dm_in POINT pt)
{
  int i = 0;
  double dRad = (double)yw_cap_win_scale(9, pP->i32SelDpi);
  if ((0 == pP->bHasSel) || (0 != pP->bOcrActive)) return -1;
  for (i = 0; i < 8; i++)
  {
    POINT h = yw__cap_handle_pt(&pP->rcSel, i);
    if (hypot((double)(h.x - pt.x), (double)(h.y - pt.y)) <= dRad) return i;
  }
  return -1;
}

static int yw__cap_show_bars(dm_in const yw_cap_win_plat_st *pP)
{
  return (0 != pP->bHasSel) && (0 == pP->bSelecting) && (0 == pP->bMovingSel) &&
         (0 == pP->bResizingSel) && (0 == pP->bDrawingAnnot);
}

static int yw__cap_show_style_bar(dm_in const yw_cap_win_plat_st *pP)
{
  return yw__cap_show_bars(pP) && (YW_ANNOT_NONE != pP->eTool) && (YW_ANNOT_MOSAIC != pP->eTool);
}

static int yw__cap_show_ocr_bar(dm_in const yw_cap_win_plat_st *pP)
{
  return yw__cap_show_bars(pP) && (0 != pP->bOcrActive) && (pP->stOcrRes.u32WordCnt > 0u);
}

static void yw__cap_layout_ui(dm_io yw_cap_win_plat_st *pP)
{
  int32 iCD = (pP->i32CurDpi > 0) ? pP->i32CurDpi : 96;
  int32 iPW = yw_cap_win_scale(156, iCD), iPH = yw_cap_win_scale(34, iCD), iPP = yw_cap_win_scale(4, iCD);
  int32 iTW = (iPW - (iPP * 3)) / 2;
  int32 iPX = ((pP->rcCurMon.left + pP->rcCurMon.right) / 2) - (iPW / 2), iPY = pP->rcCurMon.top + yw_cap_win_scale(18, iCD);

  SetRect(&pP->rcModePill, iPX, iPY, iPX + iPW, iPY + iPH);
  SetRect(&pP->rcTabShot, iPX + iPP, iPY + iPP, iPX + iPP + iTW, iPY + iPH - iPP);
  SetRect(&pP->rcTabLong, pP->rcTabShot.right + iPP, iPY + iPP, iPX + iPW - iPP, iPY + iPH - iPP);
  if (0 == pP->bHasSel) return;

  {
    POINT ptC = {(pP->rcSel.left + pP->rcSel.right) / 2, (pP->rcSel.top + pP->rcSel.bottom) / 2};
    int32 iDpi = 96, iBW = 0, iBH = 0, iPad = 0, iGap = 0, iDivG = 0, iDivH = 0;
    int32 iBarW = 0, iBarH = 0, iX = 0, iY = 0, iCx = 0, bBelow = 1;
    uint32 i = 0u;

    yw_cap_win_mon_for_client_pt(pP, ptC, &pP->rcSelMon, &iDpi);
    pP->i32SelDpi = iDpi;
    iBW = yw_cap_win_scale(30, iDpi); iBH = yw_cap_win_scale(28, iDpi); iPad = yw_cap_win_scale(4, iDpi);
    iGap = yw_cap_win_scale(2, iDpi); iDivG = yw_cap_win_scale(11, iDpi); iDivH = yw_cap_win_scale(18, iDpi);
    iBarW = (iPad * 2) + ((int32)YW__CAP_TB_BTN_CNT * iBW) + (((int32)YW__CAP_TB_BTN_CNT - 3) * iGap) + (2 * iDivG);
    iBarH = iBH + (iPad * 2);
    iX = pP->rcSel.right - iBarW;
    if (iX < (pP->rcSelMon.left + iPad)) iX = pP->rcSelMon.left + iPad;
    if ((iX + iBarW) > (pP->rcSelMon.right - iPad)) iX = pP->rcSelMon.right - iBarW - iPad;
    iY = pP->rcSel.bottom + yw_cap_win_scale(8, iDpi);
    if ((iY + iBarH) > (pP->rcSelMon.bottom - iPad)) { iY = pP->rcSel.top - iBarH - yw_cap_win_scale(8, iDpi); bBelow = 0; }
    if (iY < (pP->rcSelMon.top + iPad)) { iY = pP->rcSel.top + yw_cap_win_scale(8, iDpi); bBelow = 0; }
    SetRect(&pP->rcToolbar, iX, iY, iX + iBarW, iY + iBarH);

    iCx = iX + iPad;
    for (i = 0u; i < YW__CAP_TB_BTN_CNT; i++)
    {
      pP->astTbBtns[i].eIcon = g_aeTbIcons[i]; pP->astTbBtns[i].pwTip = g_apwTbTips[i];
      SetRect(&pP->astTbBtns[i].rc, iCx, iY + iPad, iCx + iBW, iY + iPad + iBH);
      iCx += iBW;
      if ((YW__TB_LONG == i) || (YW__TB_REDO == i))
      {
        int32 iDx = iCx + (iDivG / 2), iDy = iY + ((iBarH - iDivH) / 2);
        SetRect((YW__TB_LONG == i) ? &pP->rcTbDiv1 : &pP->rcTbDiv2, iDx, iDy, iDx + 1, iDy + iDivH);
        iCx += iDivG;
      }
      else if ((i + 1u) < YW__CAP_TB_BTN_CNT) iCx += iGap;
    }

    {
      int32 iDot = yw_cap_win_scale(24, iDpi), iSW = (iPad * 2) + (9 * iDot) + (7 * iGap) + iDivG, iSH = iDot + (iPad * 2);
      int32 iSX = iX + iBarW - iSW;
      int32 iSY = (0 != bBelow) ? (iY + iBarH + yw_cap_win_scale(6, iDpi)) : (iY - iSH - yw_cap_win_scale(6, iDpi));
      if ((iSY + iSH) > (pP->rcSelMon.bottom - iPad)) iSY = iY - iSH - yw_cap_win_scale(6, iDpi);
      if (iSY < (pP->rcSelMon.top + iPad)) iSY = iY + iBarH + yw_cap_win_scale(6, iDpi);
      if (iSX < (pP->rcSelMon.left + iPad)) iSX = pP->rcSelMon.left + iPad;
      if ((iSX + iSW) > (pP->rcSelMon.right - iPad)) iSX = pP->rcSelMon.right - iSW - iPad;
      SetRect(&pP->rcStyleBar, iSX, iSY, iSX + iSW, iSY + iSH);
      iCx = iSX + iPad;
      for (i = 0u; i < YW__CAP_SIZE_CNT; i++) { SetRect(&pP->arcSizeDots[i], iCx, iSY + iPad, iCx + iDot, iSY + iPad + iDot); iCx += iDot + ((i + 1u < YW__CAP_SIZE_CNT) ? iGap : 0); }
      SetRect(&pP->rcStyleDiv, iCx + (iDivG / 2), iSY + ((iSH - iDivH) / 2), iCx + (iDivG / 2) + 1, iSY + ((iSH - iDivH) / 2) + iDivH);
      iCx += iDivG;
      for (i = 0u; i < YW__CAP_COLOR_CNT; i++) { SetRect(&pP->arcColorDots[i], iCx, iSY + iPad, iCx + iDot, iSY + iPad + iDot); iCx += iDot + iGap; }
    }

    {
      int32 iLW = yw_cap_win_scale(92, iDpi), iPBW = yw_cap_win_scale(48, iDpi), iPBH = yw_cap_win_scale(24, iDpi), iOG = yw_cap_win_scale(6, iDpi);
      int32 iOW = yw_cap_win_scale(10, iDpi) + iLW + iOG + iPBW + iOG + iPBW + yw_cap_win_scale(6, iDpi), iOH = iPBH + (iPad * 2);
      int32 iOX = iX - iOW - iOG, iOY = iY + ((iBarH - iOH) / 2);
      if (iOX < (pP->rcSelMon.left + iPad))
      {
        iOX = iX + iBarW - iOW;
        if (iOX < (pP->rcSelMon.left + iPad)) iOX = pP->rcSelMon.left + iPad;
        iOY = (0 != bBelow) ? (iY + iBarH + iOG) : (iY - iOH - iOG);
        if ((iOY + iOH) > (pP->rcSelMon.bottom - iPad)) iOY = iY - iOH - iOG;
      }
      SetRect(&pP->rcOcrBar, iOX, iOY, iOX + iOW, iOY + iOH);
      SetRect(&pP->rcOcrLabel, iOX + yw_cap_win_scale(10, iDpi), iOY + iPad, iOX + yw_cap_win_scale(10, iDpi) + iLW, iOY + iPad + iPBH);
      SetRect(&pP->rcOcrAllBtn, pP->rcOcrLabel.right + iOG, iOY + iPad, pP->rcOcrLabel.right + iOG + iPBW, iOY + iPad + iPBH);
      SetRect(&pP->rcOcrCopyBtn, pP->rcOcrAllBtn.right + iOG, iOY + iPad, pP->rcOcrAllBtn.right + iOG + iPBW, iOY + iPad + iPBH);
    }
  }
}

/* ==================== 浮层全部 UI 绘制 ==================== */

static void yw__cap_paint_ocr_boxes(dm_io HDC hdc, dm_in const yw_cap_win_plat_st *pP)
{
  uint32 n = pP->stOcrRes.u32WordCnt, i = 0u, uLo = 0u, uHi = 0u;
  if ((0 == pP->bOcrActive) || (0u == n)) return;
  for (i = 0u; i < n; i++)
  {
    const yw_win_ocr_word_st *pW = &pP->stOcrRes.pstWords[i];
    RECT rc = {pP->rcSel.left + pW->i32X - 1, pP->rcSel.top + pW->i32Y - 1,
               pP->rcSel.left + pW->i32X + pW->i32W + 1, pP->rcSel.top + pW->i32Y + pW->i32H + 1};
    yw_cap_gfx_fill_rect_alpha(hdc, &rc, YW_ARGB(36u, 43u, 110u, 242u));
  }
  if (0 != pP->bOcrHasPick)
  {
    yw__cap_ocr_pick_bounds(pP, &uLo, &uHi);
    for (i = uLo; i <= uHi; i++)
    {
      const yw_win_ocr_word_st *pW = &pP->stOcrRes.pstWords[i];
      RECT rc = {pP->rcSel.left + pW->i32X - 1, pP->rcSel.top + pW->i32Y - 1,
                 pP->rcSel.left + pW->i32X + pW->i32W + 1, pP->rcSel.top + pW->i32Y + pW->i32H + 1};
      yw_cap_gfx_fill_rect_alpha(hdc, &rc, YW_ARGB(97u, 43u, 110u, 242u));
    }
  }
}

static void yw__cap_paint_bars(dm_io HDC hdc, dm_io yw_cap_win_plat_st *pP)
{
  int32 iCD = (pP->i32CurDpi > 0) ? pP->i32CurDpi : 96, iDpi = (pP->i32SelDpi > 0) ? pP->i32SelDpi : iCD;
  float fCSc = (float)iCD / 96.0f, fSc = (float)iDpi / 96.0f;
  HFONT hTabF = NULL;
  HGDIOBJ hOldF = NULL;
  uint32 i = 0u;

  yw__cap_layout_ui(pP);
  (void)SetBkMode(hdc, TRANSPARENT);

  /* 1. 顶部暗色半透明模式胶囊 */
  yw_cap_gfx_fill_rrect(hdc, &pP->rcModePill, 17.0f * fCSc, YW_ARGB(212u, 26u, 26u, 26u));
  yw_cap_gfx_fill_rrect(hdc, (YW_CAP_MODE_LONG == pP->u8Mode) ? &pP->rcTabLong : &pP->rcTabShot,
                        13.0f * fCSc, YW_ARGB(255u, 0xF2u, 0xB7u, 0x05u));
  hTabF = yw_cap_gfx_font(yw_cap_win_scale(13, iCD), FW_MEDIUM);
  hOldF = SelectObject(hdc, hTabF);
  (void)SetTextColor(hdc, (YW_CAP_MODE_LONG == pP->u8Mode) ? RGB(0xFF, 0xFF, 0xFF) : RGB(0x1A, 0x1A, 0x1A));
  (void)DrawTextW(hdc, L"截图", -1, &pP->rcTabShot, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
  (void)SetTextColor(hdc, (YW_CAP_MODE_LONG == pP->u8Mode) ? RGB(0x1A, 0x1A, 0x1A) : RGB(0xFF, 0xFF, 0xFF));
  (void)DrawTextW(hdc, L"长截屏", -1, &pP->rcTabLong, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
  (void)SelectObject(hdc, hOldF); (void)DeleteObject(hTabF);

  /* 2. 宣纸白圆角主工具栏 */
  if (0 != yw__cap_show_bars(pP))
  {
    yw_cap_gfx_draw_shadow_rrect(hdc, &pP->rcToolbar, 9.0f * fSc, fSc);
    yw_cap_gfx_fill_rrect(hdc, &pP->rcToolbar, 9.0f * fSc, YW_ARGB(255u, 0xFAu, 0xF9u, 0xF6u));
    yw_cap_gfx_fill_rect_alpha(hdc, &pP->rcTbDiv1, YW_ARGB(255u, 0xDCu, 0xDCu, 0xDCu));
    yw_cap_gfx_fill_rect_alpha(hdc, &pP->rcTbDiv2, YW_ARGB(255u, 0xDCu, 0xDCu, 0xDCu));
    for (i = 0u; i < YW__CAP_TB_BTN_CNT; i++)
    {
      int bOn = ((YW__TB_RECT == i) && (YW_ANNOT_RECT == pP->eTool)) ||
                ((YW__TB_ELLIPSE == i) && (YW_ANNOT_ELLIPSE == pP->eTool)) ||
                ((YW__TB_ARROW == i) && (YW_ANNOT_ARROW == pP->eTool)) ||
                ((YW__TB_PEN == i) && (YW_ANNOT_PEN == pP->eTool)) ||
                ((YW__TB_TEXT == i) && (YW_ANNOT_TEXT == pP->eTool)) ||
                ((YW__TB_MOSAIC == i) && (YW_ANNOT_MOSAIC == pP->eTool)) ||
                ((YW__TB_OCR == i) && (0 != pP->bOcrActive));
      int bHov = ((int32)i == pP->i32HoverTb);
      DWORD dwCol = YW_ARGB(255u, 0x1Au, 0x1Au, 0x1Au);
      if (0 != bOn) { yw_cap_gfx_fill_rrect(hdc, &pP->astTbBtns[i].rc, 6.0f * fSc, YW_ARGB(255u, 0x1Au, 0x1Au, 0x1Au)); dwCol = YW_ARGB(255u, 0xFFu, 0xFFu, 0xFFu); }
      else if (YW__TB_DONE == i) yw_cap_gfx_fill_rrect(hdc, &pP->astTbBtns[i].rc, 6.0f * fSc, (0 != bHov) ? YW_ARGB(255u, 0xE2u, 0xAAu, 0x04u) : YW_ARGB(255u, 0xF2u, 0xB7u, 0x05u));
      else if (0 != bHov) yw_cap_gfx_fill_rrect(hdc, &pP->astTbBtns[i].rc, 6.0f * fSc, YW_ARGB(255u, 0xE6u, 0xE6u, 0xE6u));
      if (YW__TB_CANCEL == i) dwCol = YW_ARGB(255u, 0xD4u, 0x38u, 0x2Bu);
      yw_cap_gfx_draw_icon(hdc, pP->astTbBtns[i].eIcon, &pP->astTbBtns[i].rc, fSc, dwCol);
    }
  }

  /* 3. 宣纸白浮动样式子条 */
  if (0 != yw__cap_show_style_bar(pP))
  {
    yw_cap_gfx_draw_shadow_rrect(hdc, &pP->rcStyleBar, 9.0f * fSc, fSc);
    yw_cap_gfx_fill_rrect(hdc, &pP->rcStyleBar, 9.0f * fSc, YW_ARGB(255u, 0xFAu, 0xF9u, 0xF6u));
    yw_cap_gfx_fill_rect_alpha(hdc, &pP->rcStyleDiv, YW_ARGB(255u, 0xDCu, 0xDCu, 0xDCu));
    for (i = 0u; i < YW__CAP_SIZE_CNT; i++)
    {
      float cx = (float)(pP->arcSizeDots[i].left + pP->arcSizeDots[i].right) * 0.5f;
      float cy = (float)(pP->arcSizeDots[i].top + pP->arcSizeDots[i].bottom) * 0.5f;
      float dm = (float)g_ai32DotDiam[i] * fSc;
      yw_cap_gfx_draw_circle(hdc, cx, cy, dm, YW_ARGB(255u, 0x40u, 0x40u, 0x40u), 0u, 0.0f);
      if ((int32)i == pP->i32SizeIdx) yw_cap_gfx_draw_circle(hdc, cx, cy, dm + 6.0f * fSc, 0u, YW_ARGB(255u, 0xF2u, 0xB7u, 0x05u), 2.0f * fSc);
    }
    for (i = 0u; i < YW__CAP_COLOR_CNT; i++)
    {
      float cx = (float)(pP->arcColorDots[i].left + pP->arcColorDots[i].right) * 0.5f;
      float cy = (float)(pP->arcColorDots[i].top + pP->arcColorDots[i].bottom) * 0.5f;
      float dm = 14.0f * fSc;
      yw_cap_gfx_draw_circle(hdc, cx, cy, dm, YW_CR_ARGB(255u, g_acrPalette[i]), YW_ARGB(64u, 0u, 0u, 0u), 0.7f * fSc);
      if ((int32)i == pP->i32ColorIdx) yw_cap_gfx_draw_circle(hdc, cx, cy, dm + 6.0f * fSc, 0u, YW_ARGB(255u, 0xF2u, 0xB7u, 0x05u), 2.0f * fSc);
    }
  }

  /* 4. 宣纸白浮动 OCR 操作条 */
  if (0 != yw__cap_show_ocr_bar(pP))
  {
    HFONT hF = yw_cap_gfx_font(yw_cap_win_scale(12, iDpi), FW_NORMAL);
    HGDIOBJ hOF = SelectObject(hdc, hF);
    wchar_t awLbl[48];
    uint32 uCnt = yw__cap_ocr_count_picked(pP);
    if (uCnt > 0u) (void)_snwprintf(awLbl, 48, L"已选 %u 个字", (unsigned int)uCnt);
    else (void)lstrcpynW(awLbl, L"拖动选字", 48);
    awLbl[47] = L'\0';
    yw_cap_gfx_draw_shadow_rrect(hdc, &pP->rcOcrBar, 9.0f * fSc, fSc);
    yw_cap_gfx_fill_rrect(hdc, &pP->rcOcrBar, 9.0f * fSc, YW_ARGB(255u, 0xFAu, 0xF9u, 0xF6u));
    (void)SetTextColor(hdc, RGB(0x58, 0x58, 0x58));
    (void)DrawTextW(hdc, awLbl, -1, &pP->rcOcrLabel, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    yw_cap_gfx_fill_rrect(hdc, &pP->rcOcrAllBtn, 6.0f * fSc, (1 == pP->i32HoverOcrBtn) ? YW_ARGB(255u, 0xE0u, 0xE0u, 0xE0u) : YW_ARGB(255u, 0xEBu, 0xEBu, 0xEBu));
    (void)SetTextColor(hdc, RGB(0x1A, 0x1A, 0x1A));
    (void)DrawTextW(hdc, L"全选", -1, &pP->rcOcrAllBtn, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    yw_cap_gfx_fill_rrect(hdc, &pP->rcOcrCopyBtn, 6.0f * fSc, (2 == pP->i32HoverOcrBtn) ? YW_ARGB(255u, 0x33u, 0x33u, 0x33u) : YW_ARGB(255u, 0x1Au, 0x1Au, 0x1Au));
    (void)SetTextColor(hdc, RGB(0xFF, 0xFF, 0xFF));
    (void)DrawTextW(hdc, L"复制", -1, &pP->rcOcrCopyBtn, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    (void)SelectObject(hdc, hOF); (void)DeleteObject(hF);
  }

  /* 5. 250ms 延迟 Tooltip */
  if ((0 != pP->bTipVisible) && (0 != yw__cap_show_bars(pP)) && (pP->i32TipTb >= 0) && ((uint32)pP->i32TipTb < YW__CAP_TB_BTN_CNT))
  {
    const wchar_t *pwTip = pP->astTbBtns[pP->i32TipTb].pwTip;
    SIZE stSz;
    RECT rcB = pP->astTbBtns[pP->i32TipTb].rc, rcTip;
    int32 iTw = 0, iTh = 0, iTx = 0, iTy = 0;
    yw_cap_gfx_measure_text(hdc, pwTip, yw_cap_win_scale(12, iDpi), FW_NORMAL, &stSz);
    iTw = stSz.cx + yw_cap_win_scale(14, iDpi); iTh = stSz.cy + yw_cap_win_scale(8, iDpi);
    iTx = ((rcB.left + rcB.right) / 2) - (iTw / 2);
    if (iTx < (pP->rcSelMon.left + 4)) iTx = pP->rcSelMon.left + 4;
    if ((iTx + iTw) > (pP->rcSelMon.right - 4)) iTx = pP->rcSelMon.right - iTw - 4;
    iTy = pP->rcToolbar.top - iTh - yw_cap_win_scale(6, iDpi);
    if (iTy < (pP->rcSelMon.top + 4)) iTy = pP->rcToolbar.bottom + yw_cap_win_scale(6, iDpi);
    SetRect(&rcTip, iTx, iTy, iTx + iTw, iTy + iTh);
    yw_cap_gfx_draw_badge(hdc, pwTip, &rcTip, 5.0f * fSc, yw_cap_win_scale(12, iDpi), 0);
  }

  /* 6. 暗色圆角 Toast */
  if (L'\0' != pP->awToast[0])
  {
    int32 iTD = (0 != pP->bHasSel) ? iDpi : iCD;
    RECT rcRef = (0 != pP->bHasSel) ? pP->rcSel : pP->rcCurMon, rcT;
    SIZE stSz;
    int32 iTw = 0, iTh = 0, iCx = (rcRef.left + rcRef.right) / 2, iCy = (rcRef.top + rcRef.bottom) / 2;
    yw_cap_gfx_measure_text(hdc, pP->awToast, yw_cap_win_scale(13, iTD), FW_MEDIUM, &stSz);
    iTw = stSz.cx + yw_cap_win_scale(28, iTD); iTh = stSz.cy + yw_cap_win_scale(12, iTD);
    SetRect(&rcT, iCx - (iTw / 2), iCy - (iTh / 2), iCx + (iTw / 2), iCy + (iTh / 2));
    yw_cap_gfx_draw_badge(hdc, pP->awToast, &rcT, 8.0f * ((float)iTD / 96.0f), yw_cap_win_scale(13, iTD), 1);
  }
}

static void yw__cap_paint_overlay(dm_io HWND hwnd, dm_io yw_cap_win_plat_st *pP)
{
  PAINTSTRUCT stPs;
  HDC hdc = BeginPaint(hwnd, &stPs);
  if ((NULL != pP->hbmBack) && (NULL != pP->hbmDim) && (NULL != pP->hbmFrozen))
  {
    HDC hBackDc = CreateCompatibleDC(hdc), hSrcDc = CreateCompatibleDC(hdc);
    HGDIOBJ hOldB = SelectObject(hBackDc, pP->hbmBack), hOldS = SelectObject(hSrcDc, pP->hbmDim);
    (void)BitBlt(hBackDc, 0, 0, pP->i32VirtW, pP->i32VirtH, hSrcDc, 0, 0, SRCCOPY);
    if ((0 != pP->bHasSel) || (0 != pP->bHasHoverWnd))
    {
      RECT rcShow = (0 != pP->bHasSel) ? pP->rcSel : pP->rcHoverWnd;
      int32 iW = rcShow.right - rcShow.left, iH = rcShow.bottom - rcShow.top;
      (void)SelectObject(hSrcDc, pP->hbmFrozen);
      if ((iW > 0) && (iH > 0)) (void)BitBlt(hBackDc, rcShow.left, rcShow.top, iW, iH, hSrcDc, rcShow.left, rcShow.top, SRCCOPY);
      if (0 != pP->bHasSel)
      {
        int32 iDpi = (pP->i32SelDpi > 0) ? pP->i32SelDpi : pP->i32CurDpi;
        float fSc = (float)((iDpi > 0) ? iDpi : 96) / 96.0f;
        HRGN hClip = CreateRectRgn(pP->rcSel.left, pP->rcSel.top, pP->rcSel.right, pP->rcSel.bottom);
        (void)SelectClipRgn(hBackDc, hClip);
        yw_cap_annot_render(hBackDc, pP->pu8BackBits, pP->i32VirtW, pP->i32VirtH, 0, 0, &pP->stAnnot,
                            (0 != pP->bDrawingAnnot) ? &pP->stPreview : NULL);
        yw__cap_paint_ocr_boxes(hBackDc, pP);
        (void)SelectClipRgn(hBackDc, NULL); (void)DeleteObject(hClip);
        yw_cap_gfx_stroke_rrect(hBackDc, &pP->rcSel, 0.0f, 1.5f * fSc, YW_ARGB(255u, 0xF2u, 0xB7u, 0x05u));
        if (0 == pP->bOcrActive)
        {
          int hi = 0;
          for (hi = 0; hi < 8; hi++)
          {
            POINT hp = yw__cap_handle_pt(&pP->rcSel, hi);
            yw_cap_gfx_draw_circle(hBackDc, (float)hp.x, (float)hp.y, 9.0f * fSc,
                                   YW_ARGB(255u, 0xFFu, 0xFFu, 0xFFu), YW_ARGB(255u, 0xF2u, 0xB7u, 0x05u), 1.5f * fSc);
          }
        }
        {
          wchar_t awSz[48];
          SIZE stSz;
          int32 iBw = 0, iBh = 0, iBy = 0;
          RECT rcBadge;
          (void)_snwprintf(awSz, 48, L"%d \x00D7 %d", (int)iW, (int)iH); awSz[47] = L'\0';
          yw_cap_gfx_measure_text(hBackDc, awSz, yw_cap_win_scale(11, iDpi), FW_NORMAL, &stSz);
          iBw = stSz.cx + yw_cap_win_scale(12, iDpi); iBh = stSz.cy + yw_cap_win_scale(4, iDpi);
          iBy = pP->rcSel.top - iBh - yw_cap_win_scale(5, iDpi);
          if (iBy < (pP->rcSelMon.top + 2)) iBy = pP->rcSel.top + yw_cap_win_scale(5, iDpi);
          SetRect(&rcBadge, pP->rcSel.left, iBy, pP->rcSel.left + iBw, iBy + iBh);
          yw_cap_gfx_draw_badge(hBackDc, awSz, &rcBadge, 4.0f * fSc, yw_cap_win_scale(11, iDpi), 0);
        }
        if (NULL != pP->hwndTextEdit)
        {
          RECT rcEd;
          HPEN hDash = CreatePen(PS_DOT, 1, RGB(0xF2, 0xB7, 0x05));
          HGDIOBJ hOP = SelectObject(hBackDc, hDash), hOB = SelectObject(hBackDc, GetStockObject(NULL_BRUSH));
          (void)GetWindowRect(pP->hwndTextEdit, &rcEd);
          (void)MapWindowPoints(HWND_DESKTOP, hwnd, (POINT *)(void *)&rcEd, 2u);
          (void)InflateRect(&rcEd, 2, 2);
          (void)Rectangle(hBackDc, rcEd.left, rcEd.top, rcEd.right, rcEd.bottom);
          (void)SelectObject(hBackDc, hOB); (void)SelectObject(hBackDc, hOP); (void)DeleteObject(hDash);
        }
      }
      else
      {
        RECT rcH = rcShow;
        (void)InflateRect(&rcH, -1, -1);
        yw_cap_gfx_stroke_rrect(hBackDc, &rcH, 0.0f, 2.0f, YW_ARGB(255u, 0xF2u, 0xB7u, 0x05u));
      }
    }
    yw__cap_paint_bars(hBackDc, pP);
    (void)BitBlt(hdc, 0, 0, pP->i32VirtW, pP->i32VirtH, hBackDc, 0, 0, SRCCOPY);
    (void)SelectObject(hSrcDc, hOldS); (void)SelectObject(hBackDc, hOldB);
    (void)DeleteDC(hSrcDc); (void)DeleteDC(hBackDc);
  }
  (void)EndPaint(hwnd, &stPs);
}

/* ==================== 无边框透明内联文字编辑器 ==================== */

static int32 yw__cap_font_px(dm_in const yw_cap_win_plat_st *pP)
{
  return yw_cap_win_scale(g_ai32FontPx[pP->i32SizeIdx], (pP->i32SelDpi > 0) ? pP->i32SelDpi : 96);
}

static int32 yw__cap_stroke_px(dm_in const yw_cap_win_plat_st *pP)
{
  int32 iW = yw_cap_win_scale(g_ai32StrokePx[pP->i32SizeIdx], (pP->i32SelDpi > 0) ? pP->i32SelDpi : 96);
  return (iW > 1) ? iW : 1;
}

static void yw__cap_fit_text_edit(dm_io yw_cap_win_plat_st *pP)
{
  wchar_t awBuf[YW_CAP_TEXT_MAX];
  HDC hdc = NULL;
  HGDIOBJ hOldF = NULL;
  SIZE stSz = {0, 0};
  int32 iFH = yw__cap_font_px(pP), iMaxW = pP->rcSel.right - pP->stEditOrigin.x - 4, iNW = 0, iNH = 0;
  RECT rcInv;

  if (NULL == pP->hwndTextEdit) return;
  awBuf[0] = L'\0';
  (void)GetWindowTextW(pP->hwndTextEdit, awBuf, YW_CAP_TEXT_MAX);
  hdc = GetDC(pP->hwndTextEdit); hOldF = SelectObject(hdc, pP->hEditFont);
  if (L'\0' != awBuf[0]) (void)GetTextExtentPoint32W(hdc, awBuf, (int)wcslen(awBuf), &stSz);
  else (void)GetTextExtentPoint32W(hdc, L"字", 1, &stSz);
  (void)SelectObject(hdc, hOldF);
  if (NULL != hdc) (void)ReleaseDC(pP->hwndTextEdit, hdc);

  if (iMaxW < (iFH * 2)) iMaxW = iFH * 2;
  iNW = stSz.cx + (iFH * 2); if (iNW > iMaxW) iNW = iMaxW;
  iNH = stSz.cy + 4; if (iNH < (iFH + 6)) iNH = iFH + 6;
  rcInv = pP->rcEditLast;
  (void)SetWindowPos(pP->hwndTextEdit, NULL, pP->stEditOrigin.x, pP->stEditOrigin.y, iNW, iNH, SWP_NOZORDER | SWP_NOACTIVATE);
  SetRect(&pP->rcEditLast, pP->stEditOrigin.x - 4, pP->stEditOrigin.y - 4, pP->stEditOrigin.x + iNW + 4, pP->stEditOrigin.y + iNH + 4);
  if (NULL != pP->hwndOverlay) { (void)UnionRect(&rcInv, &rcInv, &pP->rcEditLast); (void)InvalidateRect(pP->hwndOverlay, &rcInv, FALSE); }
  (void)InvalidateRect(pP->hwndTextEdit, NULL, TRUE);
}

void yw_cap_win_commit_text_edit(dm_io yw_cap_win_plat_st *pP, dm_in int bAccept)
{
  HWND hEd = pP->hwndTextEdit;
  if (NULL == hEd) return;
  pP->hwndTextEdit = NULL;
  if (0 != bAccept)
  {
    yw_cap_annot_item_st stIt;
    memset(&stIt, 0, sizeof(stIt));
    (void)GetWindowTextW(hEd, stIt.awText, YW_CAP_TEXT_MAX);
    if (L'\0' != stIt.awText[0])
    {
      stIt.eTool = YW_ANNOT_TEXT; stIt.crColor = pP->crDrawColor; stIt.i32Width = yw__cap_font_px(pP);
      stIt.stStart = pP->stEditOrigin; stIt.stEnd = pP->stEditOrigin;
      SetRect(&stIt.rcBounds, pP->stEditOrigin.x, pP->stEditOrigin.y, pP->stEditOrigin.x, pP->stEditOrigin.y);
      (void)yw_cap_annot_push(&pP->stAnnot, &stIt);
    }
  }
  (void)DestroyWindow(hEd);
  pP->pfEditOldProc = NULL;
  if (NULL != pP->hEditFont) { (void)DeleteObject(pP->hEditFont); pP->hEditFont = NULL; }
  if (NULL != pP->hwndOverlay) { (void)SetFocus(pP->hwndOverlay); (void)InvalidateRect(pP->hwndOverlay, NULL, FALSE); }
}

static LRESULT CALLBACK yw__cap_text_edit_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  yw_cap_win_plat_st *pP = (yw_cap_win_plat_st *)GetPropW(hwnd, L"YW_CAP_PLAT");
  WNDPROC pfOld = (NULL != pP) ? pP->pfEditOldProc : NULL;
  if ((WM_KEYDOWN == uMsg) && (NULL != pP))
  {
    if (VK_RETURN == wParam) { yw_cap_win_commit_text_edit(pP, 1); return 0; }
    if (VK_ESCAPE == wParam) { yw_cap_win_commit_text_edit(pP, 0); return 0; }
  }
  if ((WM_CHAR == uMsg) && ((L'\r' == wParam) || (27u == wParam))) return 0;
  if ((WM_ERASEBKGND == uMsg) && (NULL != pP) && (NULL != pP->hbmBack))
  {
    HDC hEdDc = (HDC)wParam, hSrcDc = CreateCompatibleDC(hEdDc);
    HGDIOBJ hOld = SelectObject(hSrcDc, pP->hbmBack);
    RECT rcCl;
    (void)GetClientRect(hwnd, &rcCl);
    (void)BitBlt(hEdDc, 0, 0, rcCl.right, rcCl.bottom, hSrcDc, pP->stEditOrigin.x, pP->stEditOrigin.y, SRCCOPY);
    (void)SelectObject(hSrcDc, hOld); (void)DeleteDC(hSrcDc);
    return 1;
  }
  if (WM_NCDESTROY == uMsg)
  {
    (void)RemovePropW(hwnd, L"YW_CAP_PLAT");
    if (NULL != pfOld) { (void)SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)pfOld); return CallWindowProcW(pfOld, hwnd, uMsg, wParam, lParam); }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
  }
  return (NULL != pfOld) ? CallWindowProcW(pfOld, hwnd, uMsg, wParam, lParam) : DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static void yw__cap_begin_text_edit(dm_io HWND hwndOvl, dm_io yw_cap_win_plat_st *pP, dm_in POINT pt)
{
  int32 iFH = yw__cap_font_px(pP);
  yw_cap_win_commit_text_edit(pP, 1);
  pP->stEditOrigin = pt;
  if (pP->stEditOrigin.y > (pP->rcSel.bottom - iFH - 4)) pP->stEditOrigin.y = pP->rcSel.bottom - iFH - 4;
  if (pP->stEditOrigin.y < pP->rcSel.top) pP->stEditOrigin.y = pP->rcSel.top;
  pP->hEditFont = yw_cap_gfx_font(iFH, FW_MEDIUM);
  pP->hwndTextEdit = CreateWindowExW(0u, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_LEFT | ES_AUTOHSCROLL,
                                     pP->stEditOrigin.x, pP->stEditOrigin.y, iFH * 2, iFH + 6,
                                     hwndOvl, (HMENU)(INT_PTR)YW__IDC_TEXT_EDIT, pP->hInst, NULL);
  if (NULL == pP->hwndTextEdit) return;
  (void)SendMessageW(pP->hwndTextEdit, WM_SETFONT, (WPARAM)pP->hEditFont, TRUE);
  (void)SendMessageW(pP->hwndTextEdit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
  pP->pfEditOldProc = (WNDPROC)(LONG_PTR)SetWindowLongPtrW(pP->hwndTextEdit, GWLP_WNDPROC, (LONG_PTR)yw__cap_text_edit_proc);
  (void)SetPropW(pP->hwndTextEdit, L"YW_CAP_PLAT", (HANDLE)pP);
  SetRect(&pP->rcEditLast, pP->stEditOrigin.x - 4, pP->stEditOrigin.y - 4, pP->stEditOrigin.x + iFH * 2 + 4, pP->stEditOrigin.y + iFH + 10);
  yw__cap_fit_text_edit(pP);
  (void)SetFocus(pP->hwndTextEdit);
}

/* ==================== 动作提交、UI 点击与键鼠事件 ==================== */

static void yw__cap_do_copy_or_save(dm_io yw_cap_win_plat_st *pP, dm_in int bSave)
{
  int32 iW = 0, iH = 0;
  uint8 *pu8Crop = NULL;
  char acPath[YW_CAP_PATH_MAX] = {0};
  yw_cap_win_commit_text_edit(pP, 1);
  pu8Crop = yw__cap_crop_selection_bgra(pP, &iW, &iH);
  if (NULL == pu8Crop) return;
  if (0 != bSave) (void)yw_cap_save_bgra_png(pu8Crop, iW, iH, pP->acSaveDir, acPath, sizeof(acPath));
  (void)yw_cap_copy_bgra_clipboard(pP->hwndOverlay, pu8Crop, iW, iH);
  free(pu8Crop);
  yw_cap_win_close_overlay(pP, (uint8)((0 != bSave) ? YW_CAP_EV_SAVED : YW_CAP_EV_COPIED), 0, acPath);
}

static void yw__cap_do_pin(dm_io yw_cap_win_plat_st *pP)
{
  int32 iW = 0, iH = 0;
  uint8 *pu8Crop = NULL;
  yw_cap_win_commit_text_edit(pP, 1);
  pu8Crop = yw__cap_crop_selection_bgra(pP, &iW, &iH);
  if (NULL == pu8Crop) return;
  if (0 != yw_cap_pin_create_from_bgra(pP, pu8Crop, iW, iH, pP->i32VirtX + pP->rcSel.left, pP->i32VirtY + pP->rcSel.top))
  { free(pu8Crop); yw_cap_win_close_overlay(pP, (uint8)YW_CAP_EV_PIN_COUNT, 0, NULL); return; }
  free(pu8Crop);
  (void)InvalidateRect(pP->hwndOverlay, NULL, FALSE);
}

static int yw__cap_pt_in_bar(dm_in const yw_cap_win_plat_st *pP, dm_in POINT pt)
{
  return PtInRect(&pP->rcModePill, pt) || ((0 != yw__cap_show_bars(pP)) && PtInRect(&pP->rcToolbar, pt)) ||
         ((0 != yw__cap_show_style_bar(pP)) && PtInRect(&pP->rcStyleBar, pt)) ||
         ((0 != yw__cap_show_ocr_bar(pP)) && PtInRect(&pP->rcOcrBar, pt));
}

static int yw__cap_handle_ui_click(dm_io yw_cap_win_plat_st *pP, dm_in POINT pt)
{
  uint32 i = 0u;
  yw__cap_hide_tip(pP);
  if (PtInRect(&pP->rcTabShot, pt)) { pP->u8Mode = (uint8)YW_CAP_MODE_SHOT; (void)InvalidateRect(pP->hwndOverlay, NULL, FALSE); return 1; }
  if (PtInRect(&pP->rcTabLong, pt))
  {
    pP->u8Mode = (uint8)YW_CAP_MODE_LONG;
    if (0 != pP->bHasSel) { yw_cap_long_start(pP); return 1; }
    (void)InvalidateRect(pP->hwndOverlay, NULL, FALSE); return 1;
  }
  if (PtInRect(&pP->rcModePill, pt)) return 1;

  if ((0 != yw__cap_show_style_bar(pP)) && PtInRect(&pP->rcStyleBar, pt))
  {
    for (i = 0u; i < YW__CAP_SIZE_CNT; i++)
    {
      if (!PtInRect(&pP->arcSizeDots[i], pt)) continue;
      pP->i32SizeIdx = (int32)i;
      if (NULL != pP->hwndTextEdit)
      {
        if (NULL != pP->hEditFont) (void)DeleteObject(pP->hEditFont);
        pP->hEditFont = yw_cap_gfx_font(yw__cap_font_px(pP), FW_MEDIUM);
        (void)SendMessageW(pP->hwndTextEdit, WM_SETFONT, (WPARAM)pP->hEditFont, TRUE);
        yw__cap_fit_text_edit(pP); (void)SetFocus(pP->hwndTextEdit);
      }
      (void)InvalidateRect(pP->hwndOverlay, NULL, FALSE); return 1;
    }
    for (i = 0u; i < YW__CAP_COLOR_CNT; i++)
    {
      if (!PtInRect(&pP->arcColorDots[i], pt)) continue;
      pP->i32ColorIdx = (int32)i; pP->crDrawColor = g_acrPalette[i];
      if (NULL != pP->hwndTextEdit) { (void)InvalidateRect(pP->hwndTextEdit, NULL, TRUE); (void)SetFocus(pP->hwndTextEdit); }
      (void)InvalidateRect(pP->hwndOverlay, NULL, FALSE); return 1;
    }
    return 1;
  }

  if ((0 != yw__cap_show_ocr_bar(pP)) && PtInRect(&pP->rcOcrBar, pt))
  {
    if (PtInRect(&pP->rcOcrAllBtn, pt)) yw__cap_ocr_pick_all(pP);
    else if (PtInRect(&pP->rcOcrCopyBtn, pt)) yw__cap_ocr_copy_picked(pP);
    return 1;
  }
  if ((0 == yw__cap_show_bars(pP)) || (!PtInRect(&pP->rcToolbar, pt))) return 0;

  for (i = 0u; i < YW__CAP_TB_BTN_CNT; i++)
  {
    yw_cap_annot_tool_et eM = YW_ANNOT_NONE;
    if (!PtInRect(&pP->astTbBtns[i].rc, pt)) continue;
    yw_cap_win_commit_text_edit(pP, 1);
    if (YW__TB_RECT == i) eM = YW_ANNOT_RECT;
    else if (YW__TB_ELLIPSE == i) eM = YW_ANNOT_ELLIPSE;
    else if (YW__TB_ARROW == i) eM = YW_ANNOT_ARROW;
    else if (YW__TB_PEN == i) eM = YW_ANNOT_PEN;
    else if (YW__TB_TEXT == i) eM = YW_ANNOT_TEXT;
    else if (YW__TB_MOSAIC == i) eM = YW_ANNOT_MOSAIC;

    if (YW_ANNOT_NONE != eM) { pP->eTool = (pP->eTool == eM) ? YW_ANNOT_NONE : eM; if (YW_ANNOT_NONE != pP->eTool) yw_cap_win_ocr_off(pP); }
    else if (YW__TB_OCR == i) { if ((0 != pP->bOcrActive) || (0 != pP->bOcrBusy)) yw_cap_win_ocr_off(pP); else yw__cap_start_ocr(pP); }
    else if (YW__TB_LONG == i) { pP->u8Mode = (uint8)YW_CAP_MODE_LONG; yw_cap_long_start(pP); return 1; }
    else if (YW__TB_UNDO == i) { if (0 == pP->bOcrActive) (void)yw_cap_annot_undo(&pP->stAnnot); }
    else if (YW__TB_REDO == i) { if (0 == pP->bOcrActive) (void)yw_cap_annot_redo(&pP->stAnnot); }
    else if (YW__TB_PIN == i) { yw__cap_do_pin(pP); return 1; }
    else if (YW__TB_SAVE == i) { yw__cap_do_copy_or_save(pP, 1); return 1; }
    else if (YW__TB_CANCEL == i) { yw_cap_win_close_overlay(pP, 0u, 0, NULL); return 1; }
    else if (YW__TB_DONE == i) { yw__cap_do_copy_or_save(pP, 0); return 1; }
    (void)InvalidateRect(pP->hwndOverlay, NULL, FALSE); return 1;
  }
  return 1;
}

static void yw__cap_ovl_on_lbutton_down(dm_io HWND hwnd, dm_io yw_cap_win_plat_st *pP, dm_in POINT pt)
{
  int32 iHi = -1;
  if ((0 != pP->bLongRunning) || (0 != yw__cap_handle_ui_click(pP, pt))) return;
  yw_cap_win_commit_text_edit(pP, 1);
  if (0 == pP->bHasSel)
  { pP->bSelecting = 1; pP->bHasSel = 1; pP->stDragStart = pt; yw__cap_norm_rect(pt, pt, &pP->rcSel); (void)SetCapture(hwnd); (void)InvalidateRect(hwnd, NULL, FALSE); return; }
  if (0 != pP->bOcrActive)
  {
    int32 gi = PtInRect(&pP->rcSel, pt) ? yw__cap_ocr_hit_word(pP, pt) : -1;
    if (gi >= 0) { pP->bOcrHasPick = 0; pP->stOcrPress = pt; pP->bOcrPicking = 1; (void)SetCapture(hwnd); (void)InvalidateRect(hwnd, NULL, FALSE); }
    return;
  }
  iHi = yw__cap_hit_handle(pP, pt);
  if (iHi >= 0) { pP->bResizingSel = 1; pP->i32ResizeIdx = iHi; pP->rcSelOrig = pP->rcSel; (void)SetCapture(hwnd); (void)InvalidateRect(hwnd, NULL, FALSE); return; }
  if (PtInRect(&pP->rcSel, pt))
  {
    if (YW_ANNOT_TEXT == pP->eTool) { yw__cap_begin_text_edit(hwnd, pP, pt); return; }
    if (YW_ANNOT_NONE != pP->eTool)
    {
      memset(&pP->stPreview, 0, sizeof(pP->stPreview));
      pP->stPreview.eTool = pP->eTool; pP->stPreview.crColor = pP->crDrawColor; pP->stPreview.i32Width = yw__cap_stroke_px(pP);
      pP->stPreview.stStart = pt; pP->stPreview.stEnd = pt; yw__cap_norm_rect(pt, pt, &pP->stPreview.rcBounds);
      if (YW_ANNOT_PEN == pP->eTool) { pP->stPreview.astPts[0] = pt; pP->stPreview.u32PtCnt = 1u; }
      pP->bDrawingAnnot = 1; (void)SetCapture(hwnd); (void)InvalidateRect(hwnd, NULL, FALSE); return;
    }
    pP->bMovingSel = 1; pP->stDragStart = pt; pP->rcSelOrig = pP->rcSel; (void)SetCapture(hwnd); (void)InvalidateRect(hwnd, NULL, FALSE); return;
  }
  if (0u == pP->stAnnot.u32Count)
  {
    yw_cap_annot_reset(&pP->stAnnot);
    pP->bSelecting = 1; pP->bHasSel = 1; pP->stDragStart = pt; yw__cap_norm_rect(pt, pt, &pP->rcSel);
    (void)SetCapture(hwnd); (void)InvalidateRect(hwnd, NULL, FALSE);
  }
}

static void yw__cap_ovl_on_dblclk(dm_io HWND hwnd, dm_io yw_cap_win_plat_st *pP, dm_in POINT pt)
{
  if ((0 != pP->bLongRunning) || (0 == pP->bHasSel) || (0 != yw__cap_pt_in_bar(pP, pt))) return;
  if (0 != pP->bOcrActive)
  {
    int32 gi = PtInRect(&pP->rcSel, pt) ? yw__cap_ocr_hit_word(pP, pt) : -1;
    if ((gi >= 0) && (NULL != pP->pi32OcrRows))
    {
      int32 iRow = pP->pi32OcrRows[gi], a = -1, b = -1;
      uint32 i = 0u;
      for (i = 0u; i < pP->stOcrRes.u32WordCnt; i++) if (pP->pi32OcrRows[i] == iRow) { if (a < 0) a = (int32)i; b = (int32)i; }
      if (a >= 0) { pP->bOcrHasPick = 1; pP->i32OcrAnchor = a; pP->i32OcrFocus = b; (void)InvalidateRect(hwnd, NULL, FALSE); }
    }
    return;
  }
  if ((YW_ANNOT_NONE == pP->eTool) && (yw__cap_hit_handle(pP, pt) < 0) && PtInRect(&pP->rcSel, pt)) yw__cap_do_copy_or_save(pP, 0);
}

static void yw__cap_ovl_on_mousemove(dm_io HWND hwnd, dm_io yw_cap_win_plat_st *pP, dm_in POINT pt)
{
  RECT rcVirt = {0, 0, pP->i32VirtW, pP->i32VirtH};
  if (0 != pP->bLongRunning) return;
  yw__cap_clamp_pt(&rcVirt, &pt);

  if (0 != pP->bDrawingAnnot)
  {
    POINT q = pt;
    yw__cap_clamp_pt(&pP->rcSel, &q);
    pP->stPreview.stEnd = q; yw__cap_norm_rect(pP->stPreview.stStart, q, &pP->stPreview.rcBounds);
    if ((YW_ANNOT_PEN == pP->stPreview.eTool) && (pP->stPreview.u32PtCnt < YW_CAP_PEN_PTS_MAX)) pP->stPreview.astPts[pP->stPreview.u32PtCnt++] = q;
    (void)InvalidateRect(hwnd, NULL, FALSE); return;
  }
  if (0 != pP->bMovingSel)
  {
    int32 iW = pP->rcSelOrig.right - pP->rcSelOrig.left, iH = pP->rcSelOrig.bottom - pP->rcSelOrig.top;
    int32 iNL = pP->rcSelOrig.left + (pt.x - pP->stDragStart.x), iNT = pP->rcSelOrig.top + (pt.y - pP->stDragStart.y);
    RECT rcLim = pP->rcSelMon;
    int32 iDx = 0, iDy = 0;
    if ((iW > (rcLim.right - rcLim.left)) || (iH > (rcLim.bottom - rcLim.top))) rcLim = rcVirt;
    if (iNL < rcLim.left) iNL = rcLim.left;
    if ((iNL + iW) > rcLim.right) iNL = rcLim.right - iW;
    if (iNT < rcLim.top) iNT = rcLim.top;
    if ((iNT + iH) > rcLim.bottom) iNT = rcLim.bottom - iH;
    iDx = iNL - pP->rcSel.left; iDy = iNT - pP->rcSel.top;
    if ((0 != iDx) || (0 != iDy)) { yw_cap_annot_offset(&pP->stAnnot, iDx, iDy); SetRect(&pP->rcSel, iNL, iNT, iNL + iW, iNT + iH); (void)InvalidateRect(hwnd, NULL, FALSE); }
    return;
  }
  if (0 != pP->bResizingSel)
  {
    int32 x0 = pP->rcSelOrig.left, x1 = pP->rcSelOrig.right, y0 = pP->rcSelOrig.top, y1 = pP->rcSelOrig.bottom;
    int dx = g_aiHDirs[pP->i32ResizeIdx][0], dy = g_aiHDirs[pP->i32ResizeIdx][1];
    if (dx < 0) x0 = (pt.x < (x1 - 12)) ? pt.x : (x1 - 12);
    if (dx > 0) x1 = (pt.x > (x0 + 12)) ? pt.x : (x0 + 12);
    if (dy < 0) y0 = (pt.y < (y1 - 12)) ? pt.y : (y1 - 12);
    if (dy > 0) y1 = (pt.y > (y0 + 12)) ? pt.y : (y0 + 12);
    SetRect(&pP->rcSel, x0, y0, x1, y1); (void)InvalidateRect(hwnd, NULL, FALSE); return;
  }
  if (0 != pP->bSelecting) { yw__cap_norm_rect(pP->stDragStart, pt, &pP->rcSel); (void)InvalidateRect(hwnd, NULL, FALSE); return; }
  if (0 != pP->bOcrPicking)
  {
    int32 a = -1, cur = -1;
    if ((0 == pP->bOcrHasPick) && (hypot((double)(pt.x - pP->stOcrPress.x), (double)(pt.y - pP->stOcrPress.y)) < 3.0)) return;
    a = (0 != pP->bOcrHasPick) ? pP->i32OcrAnchor : yw__cap_ocr_hit_word(pP, pP->stOcrPress);
    cur = yw__cap_ocr_hit_word(pP, pt);
    if ((a >= 0) && (cur >= 0)) { pP->bOcrHasPick = 1; pP->i32OcrAnchor = a; pP->i32OcrFocus = cur; (void)InvalidateRect(hwnd, NULL, FALSE); }
    return;
  }
  if (0 == pP->bHasSel)
  {
    yw_cap_win_mon_for_client_pt(pP, pt, &pP->rcCurMon, &pP->i32CurDpi);
    yw__cap_update_hover_wnd(pP, pt); (void)InvalidateRect(hwnd, NULL, FALSE); return;
  }
  {
    int32 iNTb = -1, iNOcr = 0;
    uint32 i = 0u;
    if ((0 != yw__cap_show_bars(pP)) && PtInRect(&pP->rcToolbar, pt))
      for (i = 0u; i < YW__CAP_TB_BTN_CNT; i++) if (PtInRect(&pP->astTbBtns[i].rc, pt)) { iNTb = (int32)i; break; }
    if ((0 != yw__cap_show_ocr_bar(pP)) && PtInRect(&pP->rcOcrBar, pt))
      iNOcr = PtInRect(&pP->rcOcrAllBtn, pt) ? 1 : (PtInRect(&pP->rcOcrCopyBtn, pt) ? 2 : 0);
    if (iNTb != pP->i32HoverTb)
    {
      pP->i32HoverTb = iNTb; yw__cap_hide_tip(pP);
      if (iNTb >= 0) { pP->i32TipTb = iNTb; (void)SetTimer(hwnd, YW__CAP_TIP_TIMER_ID, YW__CAP_TIP_DELAY_MS, NULL); }
      (void)InvalidateRect(hwnd, NULL, FALSE);
    }
    if (iNOcr != pP->i32HoverOcrBtn) { pP->i32HoverOcrBtn = iNOcr; (void)InvalidateRect(hwnd, NULL, FALSE); }
  }
}

static void yw__cap_ovl_on_lbutton_up(dm_io HWND hwnd, dm_io yw_cap_win_plat_st *pP)
{
  if (0 != pP->bDrawingAnnot)
  {
    double dDist = hypot((double)(pP->stPreview.stEnd.x - pP->stPreview.stStart.x), (double)(pP->stPreview.stEnd.y - pP->stPreview.stStart.y));
    pP->bDrawingAnnot = 0; (void)ReleaseCapture();
    if (((YW_ANNOT_PEN == pP->stPreview.eTool) && (pP->stPreview.u32PtCnt >= 2u)) || (dDist >= 2.0)) (void)yw_cap_annot_push(&pP->stAnnot, &pP->stPreview);
    memset(&pP->stPreview, 0, sizeof(pP->stPreview)); (void)InvalidateRect(hwnd, NULL, FALSE); return;
  }
  if (0 != pP->bMovingSel) { pP->bMovingSel = 0; (void)ReleaseCapture(); (void)InvalidateRect(hwnd, NULL, FALSE); return; }
  if (0 != pP->bResizingSel) { pP->bResizingSel = 0; pP->i32ResizeIdx = -1; (void)ReleaseCapture(); (void)InvalidateRect(hwnd, NULL, FALSE); return; }
  if (0 != pP->bOcrPicking) { pP->bOcrPicking = 0; (void)ReleaseCapture(); (void)InvalidateRect(hwnd, NULL, FALSE); return; }
  if (0 != pP->bSelecting)
  {
    pP->bSelecting = 0; (void)ReleaseCapture();
    if (((pP->rcSel.right - pP->rcSel.left) < 6) && ((pP->rcSel.bottom - pP->rcSel.top) < 6) && (0 != pP->bHasHoverWnd))
    { pP->rcSel = pP->rcHoverWnd; pP->bHasHoverWnd = 0; }
    if (((pP->rcSel.right - pP->rcSel.left) < 4) || ((pP->rcSel.bottom - pP->rcSel.top) < 4)) pP->bHasSel = 0;
    else if (YW_CAP_MODE_LONG == pP->u8Mode) { yw_cap_long_start(pP); return; }
    else if (YW_CAP_MODE_OCR == pP->u8Mode) { pP->u8Mode = (uint8)YW_CAP_MODE_SHOT; yw__cap_start_ocr(pP); }
    (void)InvalidateRect(hwnd, NULL, FALSE);
  }
}

static void yw__cap_ovl_on_keydown(dm_io HWND hwnd, dm_io yw_cap_win_plat_st *pP, dm_in WPARAM wParam)
{
  int bCtrl = (0 != (GetKeyState(VK_CONTROL) & 0x8000)), bShift = (0 != (GetKeyState(VK_SHIFT) & 0x8000));
  if (VK_ESCAPE == wParam) { if (NULL != pP->hwndTextEdit) yw_cap_win_commit_text_edit(pP, 0); else yw_cap_win_close_overlay(pP, 0u, 0, NULL); return; }
  if (VK_RETURN == wParam) { if (NULL != pP->hwndTextEdit) yw_cap_win_commit_text_edit(pP, 1); else if (0 != pP->bHasSel) yw__cap_do_copy_or_save(pP, 0); return; }
  if ((0 != bCtrl) && (0 != pP->bHasSel))
  {
    if ('S' == wParam) yw__cap_do_copy_or_save(pP, 1);
    else if ('P' == wParam) yw__cap_do_pin(pP);
    else if ((('Z' == wParam) && (0 != bShift)) || ('Y' == wParam)) { if (0 == pP->bOcrActive) { (void)yw_cap_annot_redo(&pP->stAnnot); (void)InvalidateRect(hwnd, NULL, FALSE); } }
    else if ('Z' == wParam) { if (0 == pP->bOcrActive) { (void)yw_cap_annot_undo(&pP->stAnnot); (void)InvalidateRect(hwnd, NULL, FALSE); } }
    else if (('A' == wParam) && (0 != pP->bOcrActive)) yw__cap_ocr_pick_all(pP);
    else if (('C' == wParam) && (0 != pP->bOcrActive)) yw__cap_ocr_copy_picked(pP);
  }
}

static LPCWSTR yw__cap_cursor_for_pt(dm_in const yw_cap_win_plat_st *pP, dm_in POINT pt)
{
  int32 iHi = -1;
  if (0 != yw__cap_pt_in_bar(pP, pt)) return IDC_ARROW;
  iHi = yw__cap_hit_handle(pP, pt);
  if (iHi >= 0) return ((0 == iHi) || (7 == iHi)) ? IDC_SIZENWSE : (((1 == iHi) || (6 == iHi)) ? IDC_SIZENS : (((2 == iHi) || (5 == iHi)) ? IDC_SIZENESW : IDC_SIZEWE));
  if ((0 != pP->bHasSel) && PtInRect(&pP->rcSel, pt) && ((0 != pP->bOcrActive) || (YW_ANNOT_TEXT == pP->eTool))) return IDC_IBEAM;
  return IDC_CROSS;
}

static LRESULT CALLBACK yw__cap_ovl_wnd_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  yw_cap_win_plat_st *pP = (yw_cap_win_plat_st *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
  if (WM_NCCREATE == uMsg) { (void)SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW *)lParam)->lpCreateParams); return DefWindowProcW(hwnd, uMsg, wParam, lParam); }
  if (NULL == pP) return DefWindowProcW(hwnd, uMsg, wParam, lParam);
  switch (uMsg)
  {
  case WM_PAINT: yw__cap_paint_overlay(hwnd, pP); return 0;
  case WM_TIMER:
    if (YW__CAP_TIP_TIMER_ID == wParam) { (void)KillTimer(hwnd, YW__CAP_TIP_TIMER_ID); if ((pP->i32TipTb >= 0) && (pP->i32TipTb == pP->i32HoverTb)) { pP->bTipVisible = 1; (void)InvalidateRect(hwnd, NULL, FALSE); } }
    else if (YW__CAP_TOAST_TIMER_ID == wParam) { (void)KillTimer(hwnd, YW__CAP_TOAST_TIMER_ID); pP->awToast[0] = L'\0'; (void)InvalidateRect(hwnd, NULL, FALSE); }
    return 0;
  case WM_CTLCOLOREDIT: (void)SetTextColor((HDC)wParam, pP->crDrawColor); (void)SetBkMode((HDC)wParam, TRANSPARENT); return (LRESULT)GetStockObject(NULL_BRUSH);
  case WM_COMMAND: if ((YW__IDC_TEXT_EDIT == LOWORD(wParam)) && (EN_CHANGE == HIWORD(wParam))) { yw__cap_fit_text_edit(pP); return 0; } break;
  case WM_SETCURSOR:
    if (HTCLIENT == LOWORD(lParam)) { POINT pt; (void)GetCursorPos(&pt); (void)ScreenToClient(hwnd, &pt); (void)SetCursor(LoadCursorW(NULL, yw__cap_cursor_for_pt(pP, pt))); return TRUE; }
    break;
  case WM_LBUTTONDOWN: { POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)}; yw__cap_ovl_on_lbutton_down(hwnd, pP, pt); return 0; }
  case WM_LBUTTONDBLCLK: { POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)}; yw__cap_ovl_on_dblclk(hwnd, pP, pt); return 0; }
  case WM_MOUSEMOVE: { POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)}; yw__cap_ovl_on_mousemove(hwnd, pP, pt); return 0; }
  case WM_LBUTTONUP: yw__cap_ovl_on_lbutton_up(hwnd, pP); return 0;
  case WM_CAPTURECHANGED: pP->bSelecting = 0; pP->bMovingSel = 0; pP->bResizingSel = 0; pP->bDrawingAnnot = 0; pP->bOcrPicking = 0; return 0;
  case WM_RBUTTONUP: yw_cap_win_close_overlay(pP, 0u, 0, NULL); return 0;
  case WM_KEYDOWN: yw__cap_ovl_on_keydown(hwnd, pP, wParam); return 0;
  default: break;
  }
  return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

/* ==================== 抓屏启动与 Thread 0 命令泵 ==================== */

static void yw__cap_begin_session(dm_io yw_cap_win_plat_st *pP, dm_in uint8 u8Mode)
{
  HDC hScr = NULL, hMem = NULL;
  HGDIOBJ hOld = NULL;
  size_t i = 0u, uPx = 0u;
  POINT ptCur, ptCl;
  if ((NULL != pP->hwndOverlay) || (0 != pP->bLongRunning)) return;
  yw__cap_free_session_res(pP);
  pP->hwndPrevFg = GetForegroundWindow();
  pP->u8Mode = (0u != u8Mode) ? u8Mode : (uint8)YW_CAP_MODE_SHOT;
  pP->i32SizeIdx = 1; pP->i32ColorIdx = 0; pP->crDrawColor = g_acrPalette[0];
  pP->i32VirtX = GetSystemMetrics(SM_XVIRTUALSCREEN); pP->i32VirtY = GetSystemMetrics(SM_YVIRTUALSCREEN);
  pP->i32VirtW = GetSystemMetrics(SM_CXVIRTUALSCREEN); pP->i32VirtH = GetSystemMetrics(SM_CYVIRTUALSCREEN);
  if ((pP->i32VirtW <= 0) || (pP->i32VirtH <= 0)) { yw__cap_push_ev(pP, (uint8)YW_CAP_EV_PERM_MISSING, 1u, (int32)YW_ERR_CAPTURE_NO_PERM, NULL); return; }

  pP->hbmFrozen = yw_cap_create_dib32(pP->i32VirtW, pP->i32VirtH, &pP->pu8FrozenBits);
  pP->hbmDim = yw_cap_create_dib32(pP->i32VirtW, pP->i32VirtH, &pP->pu8DimBits);
  pP->hbmBack = yw_cap_create_dib32(pP->i32VirtW, pP->i32VirtH, &pP->pu8BackBits);
  if ((NULL == pP->hbmFrozen) || (NULL == pP->hbmDim) || (NULL == pP->hbmBack))
  { yw__cap_free_session_res(pP); yw__cap_push_ev(pP, 0u, 1u, DM_ALLOC, NULL); return; }

  hScr = GetDC(NULL); hMem = CreateCompatibleDC(hScr); hOld = SelectObject(hMem, pP->hbmFrozen);
  (void)BitBlt(hMem, 0, 0, pP->i32VirtW, pP->i32VirtH, hScr, pP->i32VirtX, pP->i32VirtY, SRCCOPY | CAPTUREBLT);
  (void)SelectObject(hMem, hOld); (void)DeleteDC(hMem);
  if (NULL != hScr) (void)ReleaseDC(NULL, hScr);

  uPx = (size_t)pP->i32VirtW * (size_t)pP->i32VirtH;
  for (i = 0u; i < uPx; i++)
  {
    size_t k = i * 4u;
    pP->pu8FrozenBits[k + 3u] = 0xFFu;
    pP->pu8DimBits[k + 0u] = (uint8)(((uint32)pP->pu8FrozenBits[k + 0u] * 148u) / 255u);
    pP->pu8DimBits[k + 1u] = (uint8)(((uint32)pP->pu8FrozenBits[k + 1u] * 148u) / 255u);
    pP->pu8DimBits[k + 2u] = (uint8)(((uint32)pP->pu8FrozenBits[k + 2u] * 148u) / 255u);
    pP->pu8DimBits[k + 3u] = 0xFFu;
  }

  (void)GetCursorPos(&ptCur); ptCl.x = ptCur.x - pP->i32VirtX; ptCl.y = ptCur.y - pP->i32VirtY;
  yw_cap_win_mon_for_client_pt(pP, ptCl, &pP->rcCurMon, &pP->i32CurDpi);
  pP->rcSelMon = pP->rcCurMon; pP->i32SelDpi = pP->i32CurDpi;

  pP->hwndOverlay = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, YW__CAP_OVL_CLS, L"YiweiCaptureOverlay",
                                    WS_POPUP | WS_VISIBLE, pP->i32VirtX, pP->i32VirtY, pP->i32VirtW, pP->i32VirtH, NULL, NULL, pP->hInst, pP);
  if (NULL == pP->hwndOverlay) { yw__cap_free_session_res(pP); yw__cap_push_ev(pP, 0u, 1u, DM_IO, NULL); return; }
  (void)SetForegroundWindow(pP->hwndOverlay); (void)SetFocus(pP->hwndOverlay);
}

static void yw__cap_drain_cmds(dm_io yw_cap_win_plat_st *pP)
{
  for (;;)
  {
    yw_cap_cmd_st stCmd;
    int bGot = 0;
    memset(&stCmd, 0, sizeof(stCmd));
    EnterCriticalSection(&pP->stCmdCs);
    if (pP->u32CmdTail != pP->u32CmdHead) { stCmd = pP->astCmdQ[pP->u32CmdTail++ % YW__CAP_CMD_Q_CAP]; bGot = 1; }
    LeaveCriticalSection(&pP->stCmdCs);
    if (0 == bGot) break;
    if (YW_CAP_CMD_TRIGGER == stCmd.eKind) { if ('\0' != stCmd.acStr[0]) (void)snprintf(pP->acSaveDir, sizeof(pP->acSaveDir), "%s", stCmd.acStr); yw__cap_begin_session(pP, stCmd.u8Mode); }
    else if ((YW_CAP_CMD_ABORT == stCmd.eKind) && ((NULL != pP->hwndOverlay) || (0 != pP->bLongRunning))) yw_cap_win_close_overlay(pP, 0u, 0, NULL);
    else if ((YW_CAP_CMD_SET_OPT == stCmd.eKind) && ((uint8)YW_P2_OPT_CAP_DIR == stCmd.u8OptKey) && ('\0' != stCmd.acStr[0]))
      (void)snprintf(pP->acSaveDir, sizeof(pP->acSaveDir), "%s", stCmd.acStr);
    else if (YW_CAP_CMD_SHUTDOWN == stCmd.eKind)
    {
      uint32 i = 0u;
      if (NULL != pP->hwndOverlay) { (void)DestroyWindow(pP->hwndOverlay); pP->hwndOverlay = NULL; }
      yw__cap_free_session_res(pP);
      for (i = 0u; i < YW_CAP_PIN_LIMIT; i++)
        if (NULL != pP->apstPins[i]) { HWND hPin = pP->apstPins[i]->hwnd; pP->apstPins[i]->pstPlat = NULL; pP->apstPins[i] = NULL; if (NULL != hPin) (void)DestroyWindow(hPin); }
      if (0 == pP->bQuitPosted) { pP->bQuitPosted = 1; PostQuitMessage(0); }
    }
  }
}

static LRESULT CALLBACK yw__cap_host_wnd_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  yw_cap_win_plat_st *pP = (yw_cap_win_plat_st *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
  if (WM_NCCREATE == uMsg) { (void)SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW *)lParam)->lpCreateParams); return DefWindowProcW(hwnd, uMsg, wParam, lParam); }
  if ((WM_YW_CAP_CMD == uMsg) && (NULL != pP)) { yw__cap_drain_cmds(pP); return 0; }
  if ((WM_YW_CAP_OCR_DONE == uMsg) && (NULL != pP)) { yw__cap_on_ocr_done(pP, (yw_cap_ocr_job_st *)lParam); return 0; }
  return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static int yw__cap_win_post_cmd(dm_in const yw_cap_cmd_st *pstCmd, dm_io void *pvUser)
{
  yw_cap_win_plat_st *pP = (yw_cap_win_plat_st *)pvUser;
  HWND hwnd = NULL;
  if ((NULL == pstCmd) || (NULL == pP)) return DM_INVALID;
  EnterCriticalSection(&pP->stCmdCs);
  if ((pP->u32CmdHead - pP->u32CmdTail) < YW__CAP_CMD_Q_CAP) pP->astCmdQ[pP->u32CmdHead++ % YW__CAP_CMD_Q_CAP] = *pstCmd;
  hwnd = pP->hwndHost;
  LeaveCriticalSection(&pP->stCmdCs);
  if (NULL != hwnd) (void)PostMessageW(hwnd, WM_YW_CAP_CMD, 0u, 0);
  return DM_SUCCESS;
}

static int yw__cap_win_run_ui(dm_io void *pvUser)
{
  yw_cap_win_plat_st *pP = (yw_cap_win_plat_st *)pvUser;
  MSG stMsg;
  if (NULL == pP) return DM_INVALID;
  yw__cap_drain_cmds(pP);
  while (GetMessageW(&stMsg, NULL, 0u, 0u) > 0) { (void)TranslateMessage(&stMsg); (void)DispatchMessageW(&stMsg); }
  return DM_SUCCESS;
}

int yw_cap_plat_create(dm_io yw_cap_core_t *pstCore, dm_in const char *pcSaveDir, dm_out yw_cap_plat_ops_st *pstOpsOut)
{
  yw_cap_win_plat_st *pP = NULL;
  WNDCLASSEXW stWc;
  if ((NULL == pstCore) || (NULL == pstOpsOut)) return DM_INVALID;
  yw__cap_enable_dpi_v2();
  yw_cap_gfx_init();
  pP = (yw_cap_win_plat_st *)dm_calloc_tag(1u, sizeof(*pP), YW_MEM_TAG_CAP);
  if (NULL == pP) return DM_ALLOC;
  pP->pstCore = pstCore; pP->hInst = GetModuleHandleW(NULL);
  pP->i32SizeIdx = 1; pP->i32ColorIdx = 0; pP->crDrawColor = g_acrPalette[0];
  pP->i32HoverTb = -1; pP->i32TipTb = -1; pP->i32ResizeIdx = -1; pP->i32OcrAnchor = -1; pP->i32OcrFocus = -1;
  InitializeCriticalSection(&pP->stCmdCs);
  if ((NULL != pcSaveDir) && ('\0' != pcSaveDir[0])) (void)snprintf(pP->acSaveDir, sizeof(pP->acSaveDir), "%s", pcSaveDir);

  memset(&stWc, 0, sizeof(stWc));
  stWc.cbSize = sizeof(stWc); stWc.hInstance = pP->hInst;
  stWc.lpfnWndProc = yw__cap_host_wnd_proc; stWc.lpszClassName = YW__CAP_HOST_CLS; (void)RegisterClassExW(&stWc);
  stWc.style = CS_DBLCLKS; stWc.hCursor = NULL;
  stWc.lpfnWndProc = yw__cap_ovl_wnd_proc; stWc.lpszClassName = YW__CAP_OVL_CLS; (void)RegisterClassExW(&stWc);
  stWc.style = CS_DBLCLKS | CS_DROPSHADOW; stWc.hCursor = LoadCursorW(NULL, IDC_SIZEALL);
  stWc.lpfnWndProc = yw_cap_pin_wnd_proc; stWc.lpszClassName = YW__CAP_PIN_CLS; (void)RegisterClassExW(&stWc);
  stWc.style = 0u; stWc.hCursor = NULL;
  stWc.lpfnWndProc = yw_cap_long_frame_proc; stWc.lpszClassName = YW__CAP_LONG_FRAME_CLS; (void)RegisterClassExW(&stWc);
  stWc.style = CS_DROPSHADOW; stWc.hCursor = LoadCursorW(NULL, IDC_ARROW);
  stWc.lpfnWndProc = yw_cap_long_panel_proc; stWc.lpszClassName = YW__CAP_LONG_PANEL_CLS; (void)RegisterClassExW(&stWc);

  pP->hwndHost = CreateWindowExW(0u, YW__CAP_HOST_CLS, L"YiweiCapHost", 0u, 0, 0, 0, 0, HWND_MESSAGE, NULL, pP->hInst, pP);
  if (NULL == pP->hwndHost) { DeleteCriticalSection(&pP->stCmdCs); dm_free_tag(pP); return DM_IO; }
  pstOpsOut->pfPostCmd = yw__cap_win_post_cmd; pstOpsOut->pfRunUiLoop = yw__cap_win_run_ui; pstOpsOut->pvUser = pP;
  return DM_SUCCESS;
}

void yw_cap_plat_destroy(dm_io void *pvPlat)
{
  yw_cap_win_plat_st *pP = (yw_cap_win_plat_st *)pvPlat;
  if (NULL == pP) return;
  yw__cap_free_session_res(pP);
  if (NULL != pP->hwndHost) { (void)DestroyWindow(pP->hwndHost); pP->hwndHost = NULL; }
  DeleteCriticalSection(&pP->stCmdCs);
  dm_free_tag(pP);
  yw_cap_gfx_shutdown();
}
