/**
 ******************************************************************************
 * @file    yw_ibus_engine.c
 * @brief   一苇原生极薄 IBusEngine 子类实现（7 候选、密码框拦截、80ms Fail-Open、
 *          聚焦语音分段上屏与非阻塞上下文术语推送，0 轮询定时器）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_ibus_engine.h"
#include "yw_ibus_key.h"
#include "yw_linux_ctl.h"
#include "yw_linux_ipc.h"
#include "yw_linux_ui_model.h"
#include "yw_shell_voice_text.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define YW_IBUS_CTX_PUSH_TIMEOUT_MS 10u

typedef struct YwIbusEngine
{
  IBusEngine stParent;
  uint64_t u64Sid;
  uint32_t u32PageGen;
  IBusLookupTable *pstTable;
  yw_ibus_key_ctx_st stKeyCtx;
  yw_ibus_voice_dedup_st stVoiceDedup;
  char acPreedit[256];
} YwIbusEngine;

typedef struct YwIbusEngineClass
{
  IBusEngineClass stParentClass;
} YwIbusEngineClass;

G_DEFINE_TYPE(YwIbusEngine, yw_ibus_engine, IBUS_TYPE_ENGINE)

/* 进程内共享单连接状态（全量运行在单线程 GLib GMainLoop 中，零锁零后台线程） */
static yw_linux_ipc_t *s_pstIpc = NULL;
static guint s_uFdWatchId = 0u;
static YwIbusEngine *s_pstFocusedEngine = NULL;
static uint32_t s_u32SidSeq = 0u;
static uint8_t s_u8GlobalLang = (uint8_t)YW_LNX_LANG_ZH;
static uint64_t s_u64LastLangSeq = 0u;
static uint8_t s_bSyncedOnce = 0u;
static char s_acLastCtxSig[YW_LNX_CTL_LINE_MAX];

static const char *const s_apcCandLabels[YW_IPC_CAND_MAX] = {"1", "2", "3", "4", "5", "6", "7"};

/* ==================== 工具函数：密码框探测 / UI 清理 / 上下文推送 ==================== */

static uint8_t yw_ibus__is_secure_content(dm_in guint uPurpose, dm_in guint uHints)
{
  if ((IBUS_INPUT_PURPOSE_PASSWORD == (IBusInputPurpose)uPurpose) ||
      (IBUS_INPUT_PURPOSE_PIN == (IBusInputPurpose)uPurpose) ||
      (0u != (uHints & (guint)IBUS_INPUT_HINT_HIDDEN_TEXT)))
  {
    return 1u;
  }
  return 0u;
}

static void yw_ibus__copy_utf8(dm_out char *pcDst, dm_in size_t uCap, dm_in const char *pcSrc)
{
  size_t uLen = (NULL != pcSrc) ? strlen(pcSrc) : 0u;

  if ((NULL == pcDst) || (0u == uCap))
  {
    return;
  }
  if (uLen >= uCap)
  {
    uLen = uCap - 1u;
    while ((uLen > 0u) && (0x80u == (((uint8_t)pcSrc[uLen]) & 0xC0u)))
    {
      uLen--;
    }
  }
  if ((uLen > 0u) && (NULL != pcSrc))
  {
    memcpy(pcDst, pcSrc, uLen);
  }
  pcDst[uLen] = '\0';
}

static void yw_ibus__clear_ui(dm_io YwIbusEngine *pstSelf)
{
  if (NULL == pstSelf)
  {
    return;
  }
  pstSelf->acPreedit[0] = '\0';
  pstSelf->stKeyCtx.bComposing = 0u;
  ibus_engine_hide_preedit_text(IBUS_ENGINE(pstSelf));
  if (NULL != pstSelf->pstTable)
  {
    ibus_lookup_table_clear(pstSelf->pstTable);
  }
  ibus_engine_hide_lookup_table(IBUS_ENGINE(pstSelf));
}

static void yw_ibus__commit_residual_and_clear(dm_io YwIbusEngine *pstSelf)
{
  if (NULL == pstSelf)
  {
    return;
  }
  if ((0u != pstSelf->stKeyCtx.bComposing) && ('\0' != pstSelf->acPreedit[0]))
  {
    ibus_engine_commit_text(IBUS_ENGINE(pstSelf), ibus_text_new_from_string(pstSelf->acPreedit));
  }
  yw_ibus__clear_ui(pstSelf);
  yw_ibus_key_ctx_reset_transient(&pstSelf->stKeyCtx);
}

static void yw_ibus__push_ctx_terms(dm_in const char *const *ppcTerms, dm_in size_t uTermCnt)
{
  char acSig[YW_LNX_CTL_LINE_MAX];
  size_t uPos = 0u;
  size_t uI = 0u;

  acSig[0] = '\0';
  for (uI = 0u; (uI < uTermCnt) && (uI < YW_LNX_CTL_CTX_MAX); uI++)
  {
    const char *pcT = (NULL != ppcTerms) ? ppcTerms[uI] : NULL;
    size_t uLen = ((NULL != pcT) && ('\0' != pcT[0])) ? strlen(pcT) : 0u;

    if ((0u == uLen) || ((uPos + uLen + 2u) >= sizeof(acSig)))
    {
      continue;
    }
    if (uPos > 0u)
    {
      acSig[uPos++] = '\t';
    }
    memcpy(acSig + uPos, pcT, uLen);
    uPos += uLen;
    acSig[uPos] = '\0';
  }
  if (0 == strcmp(acSig, s_acLastCtxSig))
  {
    return;
  }
  yw_ibus__copy_utf8(s_acLastCtxSig, sizeof(s_acLastCtxSig), acSig);
  (void)yw_linux_ctl_push_ctx(NULL, ppcTerms, uTermCnt, YW_IBUS_CTX_PUSH_TIMEOUT_MS);
}

static void yw_ibus__push_ctx_from_surrounding(dm_io YwIbusEngine *pstSelf,
                                               dm_in const char *pcUtf8, dm_in guint uCursorChars)
{
  char aacTerms[YW_SHELL_VOICE_CTX_TERM_MAX][YW_SHELL_VOICE_CTX_TERM_CAP];
  const char *apcPtrs[YW_SHELL_VOICE_CTX_TERM_MAX];
  glong nTotalChars = 0;
  guint uClamped = 0u;
  const gchar *pcCursor = NULL;
  uint32 u32Cnt = 0u;
  uint32 u32I = 0u;

  if ((NULL == pstSelf) || (0u != pstSelf->stKeyCtx.bSecureField) || (NULL == pcUtf8) ||
      ('\0' == pcUtf8[0]))
  {
    yw_ibus__push_ctx_terms(NULL, 0u);
    return;
  }
  nTotalChars = g_utf8_strlen(pcUtf8, -1);
  if (nTotalChars <= 0)
  {
    yw_ibus__push_ctx_terms(NULL, 0u);
    return;
  }
  uClamped = (uCursorChars <= (guint)nTotalChars) ? uCursorChars : (guint)nTotalChars;
  pcCursor = g_utf8_offset_to_pointer(pcUtf8, (glong)uClamped);
  u32Cnt = yw_shell_voice_extract_context_terms_utf8(pcUtf8, (size_t)(pcCursor - pcUtf8), aacTerms,
                                                     YW_SHELL_VOICE_CTX_TERM_MAX);
  for (u32I = 0u; u32I < u32Cnt; u32I++)
  {
    apcPtrs[u32I] = aacTerms[u32I];
  }
  yw_ibus__push_ctx_terms(apcPtrs, (size_t)u32Cnt);
}

static void yw_ibus__probe_and_push_ctx(dm_io YwIbusEngine *pstSelf)
{
  IBusText *pstText = NULL;
  guint uCursorPos = 0u;
  guint uAnchorPos = 0u;

  if ((NULL == pstSelf) || (0u != pstSelf->stKeyCtx.bSecureField))
  {
    yw_ibus__push_ctx_terms(NULL, 0u);
    return;
  }
  ibus_engine_get_surrounding_text(IBUS_ENGINE(pstSelf), &pstText, &uCursorPos, &uAnchorPos);
  if ((NULL != pstText) && (NULL != pstText->text))
  {
    yw_ibus__push_ctx_from_surrounding(pstSelf, pstText->text, uCursorPos);
  }
}

static uint32_t yw_ibus__char_after_cursor(dm_io YwIbusEngine *pstSelf)
{
  IBusText *pstText = NULL;
  guint uCursorPos = 0u;
  guint uAnchorPos = 0u;
  glong nTotalChars = 0;
  const gchar *pcCursor = NULL;

  if ((NULL == pstSelf) ||
      (0u == (IBUS_ENGINE(pstSelf)->client_capabilities & (guint)IBUS_CAP_SURROUNDING_TEXT)))
  {
    return 0u;
  }
  ibus_engine_get_surrounding_text(IBUS_ENGINE(pstSelf), &pstText, &uCursorPos, &uAnchorPos);
  if ((NULL == pstText) || (NULL == pstText->text) || ('\0' == pstText->text[0]))
  {
    return 0u;
  }
  nTotalChars = g_utf8_strlen(pstText->text, -1);
  if ((nTotalChars <= 0) || (uCursorPos >= (guint)nTotalChars))
  {
    return 0u;
  }
  pcCursor = g_utf8_offset_to_pointer(pstText->text, (glong)uCursorPos);
  return ((NULL != pcCursor) && ('\0' != *pcCursor)) ? (uint32_t)g_utf8_get_char(pcCursor) : 0u;
}

/* ==================== IPC 快照同步、候选渲染与广播回调 ==================== */

static void yw_ibus__ensure_synced(dm_in uint64_t u64Sid)
{
  yw_shell_p1_snapshot_st *pstSnap = NULL;

  if ((NULL == s_pstIpc) ||
      ((0u != s_bSyncedOnce) && (YW_IPC_ST_CONNECTED == yw_linux_ipc_state(s_pstIpc))))
  {
    return;
  }
  pstSnap = (yw_shell_p1_snapshot_st *)calloc(1u, sizeof(*pstSnap));
  if (NULL == pstSnap)
  {
    return;
  }
  if (0 == yw_linux_ipc_sync_snapshot(s_pstIpc, u64Sid, YW_IPC_FAIL_OPEN_TIMEOUT_MS, pstSnap))
  {
    s_bSyncedOnce = 1u;
    if (((uint8_t)YW_LNX_LANG_ZH == pstSnap->u8Lang) ||
        ((uint8_t)YW_LNX_LANG_EN == pstSnap->u8Lang))
    {
      s_u8GlobalLang = pstSnap->u8Lang;
    }
    if (pstSnap->u64StateSeq > s_u64LastLangSeq)
    {
      s_u64LastLangSeq = pstSnap->u64StateSeq;
    }
  }
  free(pstSnap);
}

static void yw_ibus__apply_cand_page(dm_io YwIbusEngine *pstSelf,
                                     dm_in const yw_shell_p1_cand_page_st *pstPage)
{
  uint8_t u8Cnt = 0u;
  uint8_t u8I = 0u;

  if ((NULL == pstSelf) || (NULL == pstPage))
  {
    return;
  }
  if ('\0' != pstPage->acCommit[0])
  {
    ibus_engine_commit_text(IBUS_ENGINE(pstSelf), ibus_text_new_from_string(pstPage->acCommit));
  }

  if ('\0' != pstPage->acPreedit[0])
  {
    IBusText *pstPre = ibus_text_new_from_string(pstPage->acPreedit);
    glong nChars = g_utf8_strlen(pstPage->acPreedit, -1);
    guint uChars = (nChars > 0) ? (guint)nChars : 0u;
    gint iEnd = (nChars > 0) ? (gint)nChars : 0;

    yw_ibus__copy_utf8(pstSelf->acPreedit, sizeof(pstSelf->acPreedit), pstPage->acPreedit);
    ibus_text_append_attribute(pstPre, IBUS_ATTR_TYPE_UNDERLINE, IBUS_ATTR_UNDERLINE_SINGLE, 0u,
                               iEnd);
    ibus_engine_update_preedit_text(IBUS_ENGINE(pstSelf), pstPre, uChars, TRUE);
    pstSelf->stKeyCtx.bComposing = 1u;
  }
  else
  {
    pstSelf->acPreedit[0] = '\0';
    ibus_engine_hide_preedit_text(IBUS_ENGINE(pstSelf));
    pstSelf->stKeyCtx.bComposing = 0u;
  }

  pstSelf->u32PageGen = pstPage->u32PageGen;
  u8Cnt = yw_linux_clamp_cand_count((uint32_t)pstPage->u8Count);
  if ((0u != pstPage->u8ClearCand) || (0u == u8Cnt) || (NULL == pstSelf->pstTable))
  {
    if (NULL != pstSelf->pstTable)
    {
      ibus_lookup_table_clear(pstSelf->pstTable);
    }
    ibus_engine_hide_lookup_table(IBUS_ENGINE(pstSelf));
  }
  else
  {
    uint8_t u8Focus = (pstPage->u8FocusIdx < u8Cnt) ? pstPage->u8FocusIdx : 0u;

    ibus_lookup_table_clear(pstSelf->pstTable);
    ibus_lookup_table_set_page_size(pstSelf->pstTable, YW_IPC_CAND_MAX);
    ibus_lookup_table_set_orientation(pstSelf->pstTable, IBUS_ORIENTATION_HORIZONTAL);
    ibus_lookup_table_set_cursor_visible(pstSelf->pstTable, TRUE);
    for (u8I = 0u; u8I < u8Cnt; u8I++)
    {
      ibus_lookup_table_append_candidate(pstSelf->pstTable,
                                         ibus_text_new_from_string(pstPage->aacCand[u8I]));
      ibus_lookup_table_set_label(pstSelf->pstTable, (guint)u8I,
                                  ibus_text_new_from_string(s_apcCandLabels[u8I]));
    }
    ibus_lookup_table_set_cursor_pos(pstSelf->pstTable, (guint)u8Focus);
    ibus_engine_update_lookup_table_fast(IBUS_ENGINE(pstSelf), pstSelf->pstTable, TRUE);
    pstSelf->stKeyCtx.bComposing = 1u;
  }

  if (('\0' != pstPage->acCommit[0]) && (0u == pstSelf->stKeyCtx.bComposing))
  {
    yw_ibus__probe_and_push_ctx(pstSelf);
  }
}

static gboolean yw_ibus__on_ipc_io(dm_io GIOChannel *pstCh, dm_in GIOCondition eCond,
                                   dm_io gpointer pvData)
{
  guint uCurId = s_uFdWatchId;

  (void)pstCh;
  (void)pvData;
  if (NULL != s_pstIpc)
  {
    (void)yw_linux_ipc_pump_notify(s_pstIpc);
  }
  if ((0u == s_uFdWatchId) || (s_uFdWatchId != uCurId))
  {
    return G_SOURCE_REMOVE;
  }
  if (0 != (eCond & (G_IO_HUP | G_IO_ERR)))
  {
    s_uFdWatchId = 0u;
    return G_SOURCE_REMOVE;
  }
  return G_SOURCE_CONTINUE;
}

static void yw_ibus__on_fd_changed(dm_io void *pvUser, dm_in int iNewFd)
{
  (void)pvUser;
  if (0u != s_uFdWatchId)
  {
    (void)g_source_remove(s_uFdWatchId);
    s_uFdWatchId = 0u;
  }
  if (iNewFd >= 0)
  {
    GIOChannel *pstCh = g_io_channel_unix_new(iNewFd);
    if (NULL != pstCh)
    {
      g_io_channel_set_close_on_unref(pstCh, FALSE);
      /* NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) */
      s_uFdWatchId = g_io_add_watch(pstCh, G_IO_IN | G_IO_HUP | G_IO_ERR, yw_ibus__on_ipc_io, NULL);
      g_io_channel_unref(pstCh);
    }
  }
}

static void yw_ibus__on_lang_changed(dm_io void *pvUser, dm_in uint8_t u8Lang, dm_in uint64_t u64Seq,
                                     dm_in uint8_t bShowCapsule, dm_in uint64_t u64SessionId)
{
  (void)pvUser;
  (void)bShowCapsule;
  (void)u64SessionId;

  if ((u64Seq > 0u) && (u64Seq < s_u64LastLangSeq))
  {
    return;
  }
  if (u64Seq > s_u64LastLangSeq)
  {
    s_u64LastLangSeq = u64Seq;
  }
  if (((uint8_t)YW_LNX_LANG_ZH == u8Lang) || ((uint8_t)YW_LNX_LANG_EN == u8Lang))
  {
    s_u8GlobalLang = u8Lang;
  }
  if (NULL != s_pstFocusedEngine)
  {
    s_pstFocusedEngine->stKeyCtx.u8Lang = s_u8GlobalLang;
    if (0u != s_pstFocusedEngine->stKeyCtx.bComposing)
    {
      yw_ibus__commit_residual_and_clear(s_pstFocusedEngine);
    }
  }
}

static void yw_ibus__on_voice_event(dm_io void *pvUser, dm_in const yw_shell_p1_voice_ev_st *pstEv)
{
  YwIbusEngine *pstSelf = s_pstFocusedEngine;
  char *pcCommit = NULL;

  (void)pvUser;
  if ((NULL == pstEv) || (NULL == pstSelf))
  {
    return;
  }
  pstSelf->stKeyCtx.bVoiceActive = (((uint8_t)YW_LNX_VST_REC == pstEv->u8State) ||
                                    ((uint8_t)YW_LNX_VST_ASR == pstEv->u8State))
                                       ? 1u
                                       : 0u;
  if (0 == yw_ibus_voice_should_commit(&pstSelf->stVoiceDedup, pstEv, pstSelf->u64Sid, 1,
                                       (int)pstSelf->stKeyCtx.bSecureField))
  {
    return;
  }

  pcCommit = (char *)malloc(YW_SHELL_P1_VOICE_TEXT_CAP);
  if (NULL == pcCommit)
  {
    return;
  }
  if (yw_ibus_format_voice_commit(pstEv->acFinalText, yw_ibus__char_after_cursor(pstSelf), pcCommit,
                                  YW_SHELL_P1_VOICE_TEXT_CAP) > 0u)
  {
    ibus_engine_commit_text(IBUS_ENGINE(pstSelf), ibus_text_new_from_string(pcCommit));
    yw_ibus_key_ctx_on_voice_commit(&pstSelf->stKeyCtx);
  }
  free(pcCommit);
}

/* ==================== IBusEngine 虚函数实现 ==================== */

static void yw_ibus__deactivate_engine(dm_io YwIbusEngine *pstSelf)
{
  yw_ibus__commit_residual_and_clear(pstSelf);
  if (s_pstFocusedEngine == pstSelf)
  {
    s_pstFocusedEngine = NULL;
  }
  if (NULL != s_pstIpc)
  {
    (void)yw_linux_ipc_focus_changed(s_pstIpc, pstSelf->u64Sid, 0u, 0u, NULL);
  }
  yw_ibus__push_ctx_terms(NULL, 0u);
}

static void yw_ibus__enable(dm_io IBusEngine *pstEng)
{
  YwIbusEngine *pstSelf = (YwIbusEngine *)pstEng;

  ibus_engine_get_surrounding_text(pstEng, NULL, NULL, NULL);
  yw_ibus__ensure_synced(pstSelf->u64Sid);
  pstSelf->stKeyCtx.u8Lang = s_u8GlobalLang;
}

static void yw_ibus__disable(dm_io IBusEngine *pstEng)
{
  yw_ibus__deactivate_engine((YwIbusEngine *)pstEng);
}

static void yw_ibus__focus_in(dm_io IBusEngine *pstEng)
{
  YwIbusEngine *pstSelf = (YwIbusEngine *)pstEng;
  guint uPurpose = 0u;
  guint uHints = 0u;
  uint8_t u8Lang = s_u8GlobalLang;

  s_pstFocusedEngine = pstSelf;
  ibus_engine_get_content_type(pstEng, &uPurpose, &uHints);
  pstSelf->stKeyCtx.bSecureField = yw_ibus__is_secure_content(uPurpose, uHints);
  yw_ibus_key_ctx_reset_transient(&pstSelf->stKeyCtx);

  yw_ibus__ensure_synced(pstSelf->u64Sid);
  if ((NULL != s_pstIpc) &&
      (0 == yw_linux_ipc_focus_changed(s_pstIpc, pstSelf->u64Sid, 1u,
                                       pstSelf->stKeyCtx.bSecureField, &u8Lang)) &&
      (((uint8_t)YW_LNX_LANG_ZH == u8Lang) || ((uint8_t)YW_LNX_LANG_EN == u8Lang)))
  {
    s_u8GlobalLang = u8Lang;
  }
  pstSelf->stKeyCtx.u8Lang = s_u8GlobalLang;

  if (0u != pstSelf->stKeyCtx.bSecureField)
  {
    yw_ibus__clear_ui(pstSelf);
    yw_ibus__push_ctx_terms(NULL, 0u);
    return;
  }
  yw_ibus__probe_and_push_ctx(pstSelf);
}

static void yw_ibus__focus_out(dm_io IBusEngine *pstEng)
{
  yw_ibus__deactivate_engine((YwIbusEngine *)pstEng);
}

static void yw_ibus__reset(dm_io IBusEngine *pstEng)
{
  yw_ibus__commit_residual_and_clear((YwIbusEngine *)pstEng);
}

static void yw_ibus__set_content_type(dm_io IBusEngine *pstEng, dm_in guint uPurpose,
                                      dm_in guint uHints)
{
  YwIbusEngine *pstSelf = (YwIbusEngine *)pstEng;
  uint8_t bSecure = yw_ibus__is_secure_content(uPurpose, uHints);

  if (bSecure == pstSelf->stKeyCtx.bSecureField)
  {
    return;
  }
  pstSelf->stKeyCtx.bSecureField = bSecure;
  if (0u != bSecure)
  {
    yw_ibus__clear_ui(pstSelf);
    yw_ibus_key_ctx_reset_transient(&pstSelf->stKeyCtx);
    yw_ibus__push_ctx_terms(NULL, 0u);
  }
  if ((s_pstFocusedEngine == pstSelf) && (NULL != s_pstIpc))
  {
    (void)yw_linux_ipc_focus_changed(s_pstIpc, pstSelf->u64Sid, 1u, bSecure, NULL);
  }
}

static void yw_ibus__set_surrounding_text(dm_io IBusEngine *pstEng, dm_in IBusText *pstText,
                                          dm_in guint uCursorIndex, dm_in guint uAnchorPos)
{
  YwIbusEngine *pstSelf = (YwIbusEngine *)pstEng;

  (void)uAnchorPos;
  if ((s_pstFocusedEngine != pstSelf) || (0u != pstSelf->stKeyCtx.bComposing))
  {
    return;
  }
  yw_ibus__push_ctx_from_surrounding(
      pstSelf, ((NULL != pstText) ? pstText->text : NULL), uCursorIndex);
}

static void yw_ibus__send_nav_key(dm_io YwIbusEngine *pstSelf, dm_in uint32_t u32Key)
{
  yw_shell_p1_cand_page_st stPage;
  int iRc = 0;

  if ((NULL == pstSelf) || (NULL == s_pstIpc) || (0u != pstSelf->stKeyCtx.bSecureField) ||
      (0u == pstSelf->stKeyCtx.bComposing))
  {
    return;
  }
  iRc = yw_linux_ipc_key_event(s_pstIpc, pstSelf->u64Sid, u32Key, 0u, 0u, &stPage);
  if ((0 == iRc) || (YW_ERR_PINYIN_LIMIT == iRc))
  {
    yw_ibus__apply_cand_page(pstSelf, &stPage);
  }
}

static void yw_ibus__page_up(dm_io IBusEngine *pstEng)
{
  yw_ibus__send_nav_key((YwIbusEngine *)pstEng, YW_IBUS_KEY_PAGE_UP);
}

static void yw_ibus__page_down(dm_io IBusEngine *pstEng)
{
  yw_ibus__send_nav_key((YwIbusEngine *)pstEng, YW_IBUS_KEY_PAGE_DOWN);
}

static void yw_ibus__cursor_up(dm_io IBusEngine *pstEng)
{
  yw_ibus__send_nav_key((YwIbusEngine *)pstEng, YW_IBUS_KEY_LEFT);
}

static void yw_ibus__cursor_down(dm_io IBusEngine *pstEng)
{
  yw_ibus__send_nav_key((YwIbusEngine *)pstEng, YW_IBUS_KEY_RIGHT);
}

static void yw_ibus__candidate_clicked(dm_io IBusEngine *pstEng, dm_in guint uIndex,
                                       dm_in guint uButton, dm_in guint uState)
{
  YwIbusEngine *pstSelf = (YwIbusEngine *)pstEng;
  yw_shell_p1_cand_page_st stPage;

  (void)uState;
  if ((NULL == s_pstIpc) || (1u != uButton) || (uIndex >= YW_IPC_CAND_MAX) ||
      (0u != pstSelf->stKeyCtx.bSecureField))
  {
    return;
  }
  if (0u != pstSelf->stKeyCtx.u8ShiftDownSide)
  {
    pstSelf->stKeyCtx.bShiftDirty = 1u;
    (void)yw_linux_ipc_mod_event(s_pstIpc, pstSelf->u64Sid, (uint8_t)YW_LNX_MODK_MOUSE_DOWN,
                                 (uint8_t)YW_LNX_MODA_DOWN, yw_linux_mono_ms(), NULL);
  }
  if (0 == yw_linux_ipc_select_cand(s_pstIpc, pstSelf->u64Sid, (uint8_t)uIndex,
                                    pstSelf->u32PageGen, &stPage))
  {
    yw_ibus__apply_cand_page(pstSelf, &stPage);
  }
}

static gboolean yw_ibus__handle_mod_rpc(dm_io YwIbusEngine *pstSelf, dm_in uint8_t u8ModKey,
                                        dm_in uint8_t u8ModAct)
{
  yw_shell_p1_mod_resp_st stResp;

  if ((NULL == s_pstIpc) ||
      (0 != yw_linux_ipc_mod_event(s_pstIpc, pstSelf->u64Sid, u8ModKey, u8ModAct,
                                   yw_linux_mono_ms(), &stResp)))
  {
    return FALSE;
  }
  if (stResp.u64StateSeq > s_u64LastLangSeq)
  {
    s_u64LastLangSeq = stResp.u64StateSeq;
  }
  if (((uint8_t)YW_LNX_LANG_ZH == stResp.u8Lang) || ((uint8_t)YW_LNX_LANG_EN == stResp.u8Lang))
  {
    s_u8GlobalLang = stResp.u8Lang;
    pstSelf->stKeyCtx.u8Lang = stResp.u8Lang;
  }
  if ('\0' != stResp.acCommit[0])
  {
    ibus_engine_commit_text(IBUS_ENGINE(pstSelf), ibus_text_new_from_string(stResp.acCommit));
    yw_ibus__clear_ui(pstSelf);
  }
  else if ((0u != stResp.u8CandClear) ||
           (((uint8_t)YW_LNX_MODK_CAPSLOCK == u8ModKey) && (0u != pstSelf->stKeyCtx.bComposing)))
  {
    yw_ibus__clear_ui(pstSelf);
  }
  return FALSE;
}

static gboolean yw_ibus__process_key_event(dm_io IBusEngine *pstEng, dm_in guint uKeyval,
                                           dm_in guint uKeycode, dm_in guint uState)
{
  YwIbusEngine *pstSelf = (YwIbusEngine *)pstEng;
  uint32_t u32ProtoKey = 0u;
  uint32_t u32ProtoMods = 0u;
  uint8_t u8ModKey = 0u;
  uint8_t u8ModAct = 0u;
  yw_ibus_key_route_et eRoute = YW_IBUS_ROUTE_PASS;
  yw_shell_p1_cand_page_st stPage;
  int iRc = 0;

  (void)uKeycode;
  if ((NULL == s_pstIpc) || (0u != pstSelf->stKeyCtx.bSecureField))
  {
    return FALSE;
  }
  eRoute = yw_ibus_key_decide(&pstSelf->stKeyCtx, (uint32_t)uKeyval, (uint32_t)uState, &u32ProtoKey,
                              &u32ProtoMods, &u8ModKey, &u8ModAct);
  if (YW_IBUS_ROUTE_PASS == eRoute)
  {
    return FALSE;
  }
  if (YW_IBUS_ROUTE_MOD_RPC == eRoute)
  {
    return yw_ibus__handle_mod_rpc(pstSelf, u8ModKey, u8ModAct);
  }
  if (YW_IBUS_ROUTE_CANCEL_AND_KEY == eRoute)
  {
    (void)yw_linux_ipc_mod_event(s_pstIpc, pstSelf->u64Sid, u8ModKey, u8ModAct, yw_linux_mono_ms(),
                                 NULL);
  }

  /* 80ms Fail-Open 同步键转发（写+读共享超时，断连退避期零阻塞直返错误并放行） */
  iRc = yw_linux_ipc_key_event(s_pstIpc, pstSelf->u64Sid, u32ProtoKey, u32ProtoMods, 0u, &stPage);
  if ((0 != iRc) && (YW_ERR_PINYIN_LIMIT != iRc))
  {
    if (0u != pstSelf->stKeyCtx.bComposing)
    {
      yw_ibus__clear_ui(pstSelf);
    }
    return FALSE;
  }
  yw_ibus__apply_cand_page(pstSelf, &stPage);
  return (0u != stPage.u8Handled) ? TRUE : FALSE;
}

static void yw_ibus__finalize(dm_io GObject *pstObj)
{
  YwIbusEngine *pstSelf = (YwIbusEngine *)pstObj;

  if (s_pstFocusedEngine == pstSelf)
  {
    s_pstFocusedEngine = NULL;
  }
  g_clear_object(&pstSelf->pstTable);
  G_OBJECT_CLASS(yw_ibus_engine_parent_class)->finalize(pstObj);
}

static void yw_ibus_engine_class_init(dm_io YwIbusEngineClass *pstKlass)
{
  GObjectClass *pstObjClass = G_OBJECT_CLASS(pstKlass);
  IBusEngineClass *pstEngClass = IBUS_ENGINE_CLASS(pstKlass);

  pstObjClass->finalize = yw_ibus__finalize;
  pstEngClass->process_key_event = yw_ibus__process_key_event;
  pstEngClass->focus_in = yw_ibus__focus_in;
  pstEngClass->focus_out = yw_ibus__focus_out;
  pstEngClass->reset = yw_ibus__reset;
  pstEngClass->enable = yw_ibus__enable;
  pstEngClass->disable = yw_ibus__disable;
  pstEngClass->page_up = yw_ibus__page_up;
  pstEngClass->page_down = yw_ibus__page_down;
  pstEngClass->cursor_up = yw_ibus__cursor_up;
  pstEngClass->cursor_down = yw_ibus__cursor_down;
  pstEngClass->candidate_clicked = yw_ibus__candidate_clicked;
  pstEngClass->set_content_type = yw_ibus__set_content_type;
  pstEngClass->set_surrounding_text = yw_ibus__set_surrounding_text;
}

static void yw_ibus_engine_init(dm_io YwIbusEngine *pstSelf)
{
  s_u32SidSeq++;
  pstSelf->u64Sid = (((uint64_t)(uint32_t)getpid()) << 32u) | (uint64_t)s_u32SidSeq;
  pstSelf->u32PageGen = 0u;
  pstSelf->acPreedit[0] = '\0';
  yw_ibus_key_ctx_init(&pstSelf->stKeyCtx);
  pstSelf->stKeyCtx.u8Lang = s_u8GlobalLang;
  yw_ibus_voice_dedup_reset(&pstSelf->stVoiceDedup);
  pstSelf->pstTable =
      (IBusLookupTable *)g_object_ref_sink(ibus_lookup_table_new(YW_IPC_CAND_MAX, 0u, TRUE, FALSE));
  ibus_lookup_table_set_orientation(pstSelf->pstTable, IBUS_ORIENTATION_HORIZONTAL);
}

/* ==================== 进程级共享 IPC 生命周期 ==================== */

int yw_ibus_ipc_global_init(dm_in const char *pcEndpoint)
{
  yw_linux_ipc_opt_st stOpt;

  if (NULL != s_pstIpc)
  {
    return 0;
  }
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pcEndpoint = pcEndpoint;
  stOpt.u8ClientRole = (uint8_t)YW_CLIENT_ROLE_IME_SHELL;
  stOpt.stCbs.pfOnFdChanged = yw_ibus__on_fd_changed;
  stOpt.stCbs.pfOnLangChanged = yw_ibus__on_lang_changed;
  stOpt.stCbs.pfOnVoiceEvent = yw_ibus__on_voice_event;
  s_acLastCtxSig[0] = '\0';
  s_pstIpc = yw_linux_ipc_create(&stOpt);
  return (NULL != s_pstIpc) ? 0 : -1;
}

void yw_ibus_ipc_global_fini(void)
{
  s_pstFocusedEngine = NULL;
  if (0u != s_uFdWatchId)
  {
    (void)g_source_remove(s_uFdWatchId);
    s_uFdWatchId = 0u;
  }
  if (NULL != s_pstIpc)
  {
    yw_linux_ipc_destroy(s_pstIpc);
    s_pstIpc = NULL;
  }
  s_bSyncedOnce = 0u;
  s_acLastCtxSig[0] = '\0';
}
