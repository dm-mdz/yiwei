/**
 ******************************************************************************
 * @file    yw_linux_cap_ocr.c
 * @brief   Linux 离线 OCR（Apache-2.0 Tesseract C API、语言包运行时探测与结果浮条）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#define DM_LOG_MOD "yiwei.cap.lnx.ocr"
#include "yw_linux_cap_int.h"

#include <dm/log.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#if defined(HAVE_TESSERACT)
#include <tesseract/capi.h>
#endif

static bool_t yw__file_exists(const char *pcPath)
{
  struct stat stSb;
  return ((NULL != pcPath) && ('\0' != pcPath[0]) && (0 == stat(pcPath, &stSb)) &&
          S_ISREG(stSb.st_mode))
             ? DM_TRUE
             : DM_FALSE;
}

static bool_t yw__probe_dir_langs(const char *pcDir, bool_t *pbChiOut, bool_t *pbEngOut)
{
  char acBuf[YW_CAP_PATH_MAX + 64u];
  bool_t bChi = DM_FALSE;
  bool_t bEng = DM_FALSE;

  if ((NULL == pcDir) || ('\0' == pcDir[0]))
  {
    return DM_FALSE;
  }
  (void)snprintf(acBuf, sizeof(acBuf), "%s/chi_sim.traineddata", pcDir);
  bChi = yw__file_exists(acBuf);
  (void)snprintf(acBuf, sizeof(acBuf), "%s/eng.traineddata", pcDir);
  bEng = yw__file_exists(acBuf);
  if (NULL != pbChiOut)
  {
    *pbChiOut = bChi;
  }
  if (NULL != pbEngOut)
  {
    *pbEngOut = bEng;
  }
  return ((DM_TRUE == bChi) || (DM_TRUE == bEng)) ? DM_TRUE : DM_FALSE;
}

int yw_lnx_ocr_probe_lang(dm_out char *pcDirOut, dm_in size_t uDirCap, dm_out char *pcLangOut,
                          dm_in size_t uLangCap)
{
  static const char *const s_apcDirs[] = {
      "/usr/share/tesseract-ocr/5/tessdata",
      "/usr/share/tesseract-ocr/4.00/tessdata",
      "/usr/share/tessdata",
      "/usr/local/share/tessdata",
      "/usr/local/share/tesseract-ocr/5/tessdata"};
  const char *pcEnv = getenv("TESSDATA_PREFIX");
  const char *pcBestDir = NULL;
  bool_t bBestChi = DM_FALSE;
  bool_t bBestEng = DM_FALSE;
  size_t uI = 0u;

  if ((NULL != pcDirOut) && (uDirCap > 0u))
  {
    pcDirOut[0] = '\0';
  }
  if ((NULL != pcLangOut) && (uLangCap > 0u))
  {
    pcLangOut[0] = '\0';
  }

  if ((NULL != pcEnv) && ('\0' != pcEnv[0]))
  {
    bool_t bC = DM_FALSE;
    bool_t bE = DM_FALSE;
    if (DM_TRUE == yw__probe_dir_langs(pcEnv, &bC, &bE))
    {
      pcBestDir = pcEnv;
      bBestChi = bC;
      bBestEng = bE;
    }
  }
  for (uI = 0u; (NULL == pcBestDir) && (uI < (sizeof(s_apcDirs) / sizeof(s_apcDirs[0]))); uI++)
  {
    bool_t bC = DM_FALSE;
    bool_t bE = DM_FALSE;
    if (DM_TRUE == yw__probe_dir_langs(s_apcDirs[uI], &bC, &bE))
    {
      pcBestDir = s_apcDirs[uI];
      bBestChi = bC;
      bBestEng = bE;
    }
  }
  if (NULL == pcBestDir)
  {
    return YW_LNX_OCR_ERR_NO_LANG;
  }
  if ((NULL != pcDirOut) && (uDirCap > 0u))
  {
    (void)snprintf(pcDirOut, uDirCap, "%s", pcBestDir);
  }
  if ((NULL != pcLangOut) && (uLangCap > 0u))
  {
    if ((DM_TRUE == bBestChi) && (DM_TRUE == bBestEng))
    {
      (void)snprintf(pcLangOut, uLangCap, "chi_sim+eng");
    }
    else if (DM_TRUE == bBestChi)
    {
      (void)snprintf(pcLangOut, uLangCap, "chi_sim");
    }
    else
    {
      (void)snprintf(pcLangOut, uLangCap, "eng");
    }
  }
  return YW_LNX_OCR_OK;
}

void yw_lnx_ocr_res_free(dm_io yw_lnx_ocr_res_st *pstRes)
{
  if (NULL == pstRes)
  {
    return;
  }
  if (NULL != pstRes->pcText)
  {
    dm_free_tag(pstRes->pcText);
  }
  memset(pstRes, 0, sizeof(*pstRes));
}

#if defined(HAVE_TESSERACT)
static uint8 *yw__rgba_to_rgb24_white(const yw_lnx_img_st *pstImg)
{
  size_t uBytes = (size_t)pstImg->u32W * (size_t)pstImg->u32H * 3u;
  uint8 *pu8Rgb = (uint8 *)dm_malloc_tag(uBytes, YW_MEM_TAG_CAP);
  uint32 u32Y = 0u;
  uint32 u32X = 0u;

  if (NULL == pu8Rgb)
  {
    return NULL;
  }
  for (u32Y = 0u; u32Y < pstImg->u32H; u32Y++)
  {
    const uint8 *pu8S = pstImg->pu8Rgba + ((size_t)u32Y * pstImg->u32Stride);
    uint8 *pu8D = pu8Rgb + ((size_t)u32Y * (size_t)pstImg->u32W * 3u);
    for (u32X = 0u; u32X < pstImg->u32W; u32X++)
    {
      uint32 uR = pu8S[(size_t)u32X * 4u + 0u];
      uint32 uG = pu8S[(size_t)u32X * 4u + 1u];
      uint32 uB = pu8S[(size_t)u32X * 4u + 2u];
      uint32 uA = pu8S[(size_t)u32X * 4u + 3u];
      uint32 uInv = 255u - uA;
      pu8D[(size_t)u32X * 3u + 0u] = (uint8)((uR * uA + 255u * uInv) / 255u);
      pu8D[(size_t)u32X * 3u + 1u] = (uint8)((uG * uA + 255u * uInv) / 255u);
      pu8D[(size_t)u32X * 3u + 2u] = (uint8)((uB * uA + 255u * uInv) / 255u);
    }
  }
  return pu8Rgb;
}

static size_t yw__trim_trailing(char *pcStr, size_t uLen)
{
  while ((uLen > 0u) && ((' ' == pcStr[uLen - 1u]) || ('\t' == pcStr[uLen - 1u]) ||
                         ('\r' == pcStr[uLen - 1u]) || ('\n' == pcStr[uLen - 1u])))
  {
    pcStr[--uLen] = '\0';
  }
  return uLen;
}
#endif

int yw_lnx_ocr_recognize_rgba(dm_in const yw_lnx_img_st *pstImg, dm_out yw_lnx_ocr_res_st *pstOut)
{
  char acDir[YW_CAP_PATH_MAX];
  char acLang[32];

  if (NULL != pstOut)
  {
    memset(pstOut, 0, sizeof(*pstOut));
  }
  if ((NULL == pstImg) || (NULL == pstImg->pu8Rgba) || (NULL == pstOut) || (pstImg->u32W < 4u) ||
      (pstImg->u32H < 4u) || (pstImg->u32Stride < (pstImg->u32W * 4u)))
  {
    return YW_LNX_OCR_ERR_INVALID;
  }

#if !defined(HAVE_TESSERACT)
  (void)acDir;
  (void)acLang;
  return YW_LNX_OCR_ERR_UNAVAILABLE;
#else
  {
    TessBaseAPI *pstApi = NULL;
    uint8 *pu8Rgb = NULL;
    char *pcRaw = NULL;
    size_t uLen = 0u;
    int iProbeRc = yw_lnx_ocr_probe_lang(acDir, sizeof(acDir), acLang, sizeof(acLang));

    if (YW_LNX_OCR_OK != iProbeRc)
    {
      return YW_LNX_OCR_ERR_NO_LANG;
    }
    pstOut->bHasChiSim = (NULL != strstr(acLang, "chi_sim")) ? DM_TRUE : DM_FALSE;
    pstOut->bHasEng = (NULL != strstr(acLang, "eng")) ? DM_TRUE : DM_FALSE;
    (void)snprintf(pstOut->acLangUsed, sizeof(pstOut->acLangUsed), "%s", acLang);

    pu8Rgb = yw__rgba_to_rgb24_white(pstImg);
    if (NULL == pu8Rgb)
    {
      return YW_LNX_OCR_ERR_FAILED;
    }
    pstApi = TessBaseAPICreate();
    if (NULL == pstApi)
    {
      dm_free_tag(pu8Rgb);
      return YW_LNX_OCR_ERR_FAILED;
    }
    if (0 != TessBaseAPIInit3(pstApi, acDir, acLang))
    {
      TessBaseAPIDelete(pstApi);
      dm_free_tag(pu8Rgb);
      return YW_LNX_OCR_ERR_NO_LANG;
    }
    TessBaseAPISetPageSegMode(pstApi, PSM_AUTO);
    TessBaseAPISetImage(pstApi, pu8Rgb, (int)pstImg->u32W, (int)pstImg->u32H, 3,
                        (int)(pstImg->u32W * 3u));
    TessBaseAPISetSourceResolution(pstApi, 144);
    pcRaw = TessBaseAPIGetUTF8Text(pstApi);
    TessBaseAPIEnd(pstApi);
    TessBaseAPIDelete(pstApi);
    dm_free_tag(pu8Rgb);

    if (NULL == pcRaw)
    {
      return YW_LNX_OCR_ERR_FAILED;
    }
    uLen = strlen(pcRaw);
    pstOut->pcText = (char *)dm_malloc_tag(uLen + 1u, YW_MEM_TAG_CAP);
    if (NULL == pstOut->pcText)
    {
      TessDeleteText(pcRaw);
      return YW_LNX_OCR_ERR_FAILED;
    }
    memcpy(pstOut->pcText, pcRaw, uLen + 1u);
    TessDeleteText(pcRaw);
    uLen = yw__trim_trailing(pstOut->pcText, uLen);
    pstOut->u32Len = (uint32)uLen;
    return YW_LNX_OCR_OK;
  }
#endif
}

typedef struct yw__ocr_popup_ctx
{
  yw_lnx_cap_plat_st *pstPlat;
  GtkWindow *pstWin;
  GtkTextView *pstView;
  GtkLabel *pstStatus;
} yw__ocr_popup_ctx_st;

static void yw__ocr_on_copy_all(GtkButton *pstBtn, gpointer pvUser)
{
  yw__ocr_popup_ctx_st *pstCtx = (yw__ocr_popup_ctx_st *)pvUser;
  GtkTextBuffer *pstBuf = NULL;
  GtkTextIter stStart;
  GtkTextIter stEnd;
  char *pcText = NULL;
  (void)pstBtn;

  if ((NULL == pstCtx) || (NULL == pstCtx->pstView))
  {
    return;
  }
  pstBuf = gtk_text_view_get_buffer(pstCtx->pstView);
  gtk_text_buffer_get_bounds(pstBuf, &stStart, &stEnd);
  gtk_text_buffer_select_range(pstBuf, &stStart, &stEnd);
  pcText = gtk_text_buffer_get_text(pstBuf, &stStart, &stEnd, FALSE);
  if (NULL != pcText)
  {
    (void)yw_lnx_clip_set_text(pcText);
    g_free(pcText);
    if (NULL != pstCtx->pstStatus)
    {
      gtk_label_set_text(pstCtx->pstStatus, "已全部复制到剪贴板");
    }
  }
}

static void yw__ocr_on_close_btn(GtkButton *pstBtn, gpointer pvUser)
{
  yw__ocr_popup_ctx_st *pstCtx = (yw__ocr_popup_ctx_st *)pvUser;
  (void)pstBtn;
  if ((NULL != pstCtx) && (NULL != pstCtx->pstPlat))
  {
    yw_lnx_ocr_close_popup(pstCtx->pstPlat);
  }
}

static gboolean yw__ocr_on_key(GtkEventControllerKey *pstCtrl, guint uKeyval, guint uKeycode,
                               GdkModifierType eState, gpointer pvUser)
{
  yw__ocr_popup_ctx_st *pstCtx = (yw__ocr_popup_ctx_st *)pvUser;
  (void)pstCtrl;
  (void)uKeycode;
  (void)eState;
  if (GDK_KEY_Escape == uKeyval)
  {
    if ((NULL != pstCtx) && (NULL != pstCtx->pstPlat))
    {
      yw_lnx_ocr_close_popup(pstCtx->pstPlat);
    }
    return TRUE;
  }
  return FALSE;
}

static void yw__ocr_on_destroy(GtkWidget *pstW, gpointer pvUser)
{
  yw__ocr_popup_ctx_st *pstCtx = (yw__ocr_popup_ctx_st *)pvUser;
  (void)pstW;
  if (NULL != pstCtx)
  {
    if ((NULL != pstCtx->pstPlat) && (pstCtx->pstPlat->pstOcrWin == pstCtx->pstWin))
    {
      pstCtx->pstPlat->pstOcrWin = NULL;
    }
    dm_free_tag(pstCtx);
  }
}

void yw_lnx_ocr_close_popup(dm_io yw_lnx_cap_plat_st *pstPlat)
{
  if ((NULL != pstPlat) && (NULL != pstPlat->pstOcrWin))
  {
    GtkWindow *pstWin = pstPlat->pstOcrWin;
    pstPlat->pstOcrWin = NULL;
    gtk_window_destroy(pstWin);
  }
}

void yw_lnx_ocr_show_popup(dm_io yw_lnx_cap_plat_st *pstPlat, dm_in const char *pcText,
                           dm_in const char *pcTitle)
{
  yw__ocr_popup_ctx_st *pstCtx = NULL;
  GtkWidget *pstWin = NULL;
  GtkWidget *pstRoot = NULL;
  GtkWidget *pstHead = NULL;
  GtkWidget *pstLblTitle = NULL;
  GtkWidget *pstLblStatus = NULL;
  GtkWidget *pstScroll = NULL;
  GtkWidget *pstView = NULL;
  GtkWidget *pstBar = NULL;
  GtkWidget *pstBtnCopy = NULL;
  GtkWidget *pstBtnClose = NULL;
  GtkTextBuffer *pstBuf = NULL;
  GtkEventController *pstKey = NULL;
  const char *pcSafeText = ((NULL != pcText) && ('\0' != pcText[0])) ? pcText : "未识别到文字";
  const char *pcSafeTitle = ((NULL != pcTitle) && ('\0' != pcTitle[0])) ? pcTitle : "离线文字识别";

  if ((NULL == pstPlat) || (DM_FALSE == pstPlat->bGtkReady))
  {
    return;
  }
  yw_lnx_ocr_close_popup(pstPlat);
  yw_lnx_cap_ensure_css(pstPlat);

  pstCtx = (yw__ocr_popup_ctx_st *)dm_calloc_tag(1u, sizeof(*pstCtx), YW_MEM_TAG_CAP);
  if (NULL == pstCtx)
  {
    return;
  }

  pstWin = gtk_window_new();
  gtk_window_set_title(GTK_WINDOW(pstWin), pcSafeTitle);
  gtk_window_set_decorated(GTK_WINDOW(pstWin), FALSE);
  gtk_window_set_resizable(GTK_WINDOW(pstWin), TRUE);
  gtk_window_set_default_size(GTK_WINDOW(pstWin), 440, 220);
  gtk_widget_add_css_class(pstWin, "yw-cap-card");

  pstRoot = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_set_margin_start(pstRoot, 14);
  gtk_widget_set_margin_end(pstRoot, 14);
  gtk_widget_set_margin_top(pstRoot, 12);
  gtk_widget_set_margin_bottom(pstRoot, 12);

  pstHead = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  pstLblTitle = gtk_label_new(pcSafeTitle);
  gtk_widget_add_css_class(pstLblTitle, "yw-cap-title");
  gtk_widget_set_halign(pstLblTitle, GTK_ALIGN_START);
  gtk_widget_set_hexpand(pstLblTitle, TRUE);
  pstLblStatus = gtk_label_new("离线 Tesseract");
  gtk_widget_add_css_class(pstLblStatus, "yw-cap-sub");
  gtk_box_append(GTK_BOX(pstHead), pstLblTitle);
  gtk_box_append(GTK_BOX(pstHead), pstLblStatus);

  pstScroll = gtk_scrolled_window_new();
  gtk_widget_set_vexpand(pstScroll, TRUE);
  gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(pstScroll), 120);
  pstView = gtk_text_view_new();
  gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(pstView), GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_editable(GTK_TEXT_VIEW(pstView), FALSE);
  gtk_widget_add_css_class(pstView, "yw-cap-ocr-text");
  pstBuf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(pstView));
  gtk_text_buffer_set_text(pstBuf, pcSafeText, -1);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(pstScroll), pstView);

  pstBar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_halign(pstBar, GTK_ALIGN_END);
  pstBtnCopy = gtk_button_new_with_label("全选复制");
  gtk_widget_add_css_class(pstBtnCopy, "yw-cap-btn-gold");
  pstBtnClose = gtk_button_new_with_label("关闭");
  gtk_widget_add_css_class(pstBtnClose, "yw-cap-btn-plain");
  gtk_box_append(GTK_BOX(pstBar), pstBtnClose);
  gtk_box_append(GTK_BOX(pstBar), pstBtnCopy);

  gtk_box_append(GTK_BOX(pstRoot), pstHead);
  gtk_box_append(GTK_BOX(pstRoot), pstScroll);
  gtk_box_append(GTK_BOX(pstRoot), pstBar);
  gtk_window_set_child(GTK_WINDOW(pstWin), pstRoot);

  pstCtx->pstPlat = pstPlat;
  pstCtx->pstWin = GTK_WINDOW(pstWin);
  pstCtx->pstView = GTK_TEXT_VIEW(pstView);
  pstCtx->pstStatus = GTK_LABEL(pstLblStatus);
  pstPlat->pstOcrWin = GTK_WINDOW(pstWin);

  g_signal_connect(pstBtnCopy, "clicked", G_CALLBACK(yw__ocr_on_copy_all), pstCtx);
  g_signal_connect(pstBtnClose, "clicked", G_CALLBACK(yw__ocr_on_close_btn), pstCtx);
  g_signal_connect(pstWin, "destroy", G_CALLBACK(yw__ocr_on_destroy), pstCtx);

  pstKey = gtk_event_controller_key_new();
  g_signal_connect(pstKey, "key-pressed", G_CALLBACK(yw__ocr_on_key), pstCtx);
  gtk_widget_add_controller(pstWin, pstKey);

  gtk_window_present(GTK_WINDOW(pstWin));
}
