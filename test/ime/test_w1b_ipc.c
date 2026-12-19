/**
 ******************************************************************************
 * @file    test_w1b_ipc.c
 * @brief   真实本地 UDS IPC 端到端闭环验收（yw_sc_ime + yw_sc_settings + TC-L1-11 + TC-SEC-01）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "daemon.h"
#include "proto/yw_ipc_proto.h"
#include "service/yw_cfg.h"
#include "service/yw_dict_meta.h"
#include "service/yw_ime_state.h"
#include <dm.h>
#include <dm/fs_util.h>
#include <dm/link.h>
#include <dm/mem.h>
#include <dm/sha256.h>
#include <dm/sys_proto.h>
#include <dm/tlv.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_iPass = 0;
static int g_iFail = 0;

static void t_check(const char *pcName, int iOk)
{
  if (iOk)
  {
    g_iPass++;
  }
  else
  {
    g_iFail++;
    fprintf(stderr, "FAIL: %s\n", pcName);
  }
}

typedef struct yw_stress_bg
{
  dm_thread_t stTid;
  volatile int iStop;
  volatile uint32 u32Hashes;
} yw_stress_bg_st;

static void yw__bg_sha256_worker(void *pvArg)
{
  yw_stress_bg_st *pstBg = (yw_stress_bg_st *)pvArg;
  uint8 *pu8Buf = (uint8 *)dm_malloc(262144u);
  uint8 au8Digest[32];

  if (NULL == pu8Buf)
  {
    return;
  }
  memset(pu8Buf, 0x5Au, 262144u);
  while (0 == pstBg->iStop)
  {
    (void)dm_sha256_buf(pu8Buf, 262144u, au8Digest);
    pu8Buf[0] ^= au8Digest[0];
    pstBg->u32Hashes++;
  }
  dm_free(pu8Buf);
}

typedef struct yw_ipc_ctx
{
  yw_daemon_t *pstDaemon;
  const char *pcIpcPath;
  const char *pcWorkDir;
  dm_conn_id_t u64ImeConn;
  dm_conn_id_t u64TrayConn;
  dm_conn_id_t u64DropConn;
  dm_conn_id_t u64HealConn;
  uint32 u32Stage;
  bool_t bStarted;
  uint32 u32LastPageGen;
  uint32 u32LangNotifyCnt;
  uint8 u8LastNotifyLang;
  uint8 u8LastNotifyShowCap;
  uint8 u8LastNotifyCandClear;
  char acLastNotifyCommit[64];
  uint32 u32DropLangNotifyCnt;
  uint8 u8DropLastNotifyLang;
  uint32 u32HealLangNotifyCnt;
  uint8 u8HealLastNotifyLang;
  uint32 u32CfgNotifyCnt;
  uint8 u8LastNotifyHasAsrModel;
  char acLastNotifyAsrModel[64];
  uint32 u32DictNotifyCnt;
  uint32 u32HotwordNotifyCnt;
  uint32 u32BulkHwIdx;
  uint32 u32BulkHwOk;
  /* TC-L1-11 1000 键串行/高并发压测状态 */
  uint32 u32StressIdx;
  uint32 u32StressOk;
  uint64 au64KeyNs[1000];
  uint64 u64KeyStartNs;
  /* 64 槽队列饱和测试 */
  uint32 u32BurstDone;
  uint32 u32BurstBusy;
  uint32 u32BurstTotal;
  yw_stress_bg_st stBg;
} yw_ipc_ctx_st;

static int cmp_u64(const void *pvA, const void *pvB)
{
  uint64 u64A = *(const uint64 *)pvA;
  uint64 u64B = *(const uint64 *)pvB;
  return (u64A < u64B) ? -1 : ((u64A > u64B) ? 1 : 0);
}

static void send_req(dm_conn_id_t u64Conn, uint16 u16Op, uint16 u16Sub, const void *pvData,
                     uint32 u32Len, dm_link_resp_cb pfCb, void *pvUser)
{
  dm_link_req_opt_st stOpt;
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.u64ConnID = u64Conn;
  stOpt.u16OpID = u16Op;
  stOpt.u16SubOp = u16Sub;
  stOpt.u32TimeoutMs = 5000u;
  stOpt.pvData = pvData;
  stOpt.u32Len = u32Len;
  stOpt.pfOnResp = pfCb;
  stOpt.pvUser = pvUser;
  (void)dm_link_request(&stOpt);
}

static void on_notify_lang(void *pvArg)
{
  dm_link_msg_st *pstM = (dm_link_msg_st *)pvArg;
  yw_ipc_ctx_st *pstC = (yw_ipc_ctx_st *)dm_link_conn_user_get(pstM->u64ConnID);
  if (NULL != pstC)
  {
    dm_tlv_rd_st stRd;
    dm_tlv_item_st stIt;
    pstC->u32LangNotifyCnt++;
    pstC->u8LastNotifyLang = 0u;
    pstC->u8LastNotifyShowCap = 0u;
    pstC->u8LastNotifyCandClear = 0u;
    pstC->acLastNotifyCommit[0] = '\0';
    dm_tlv_rd_init(&stRd, pstM->pu8Data, pstM->u32Len);
    while (1 == dm_tlv_next(&stRd, &stIt))
    {
      if (YW_T_LANG == stIt.u16Tag)
      {
        (void)dm_tlv_as_u8(&stIt, &pstC->u8LastNotifyLang);
      }
      else if (YW_T_SHOW_CAPSULE == stIt.u16Tag)
      {
        (void)dm_tlv_as_u8(&stIt, &pstC->u8LastNotifyShowCap);
      }
      else if (YW_T_CAND_CLEAR == stIt.u16Tag)
      {
        (void)dm_tlv_as_u8(&stIt, &pstC->u8LastNotifyCandClear);
      }
      else if (YW_T_COMMIT_TEXT == stIt.u16Tag)
      {
        (void)dm_tlv_as_cstr(&stIt, pstC->acLastNotifyCommit, sizeof(pstC->acLastNotifyCommit));
      }
    }
    if (pstM->u64ConnID == pstC->u64DropConn)
    {
      pstC->u32DropLangNotifyCnt++;
      pstC->u8DropLastNotifyLang = pstC->u8LastNotifyLang;
    }
    else if (pstM->u64ConnID == pstC->u64HealConn)
    {
      pstC->u32HealLangNotifyCnt++;
      pstC->u8HealLastNotifyLang = pstC->u8LastNotifyLang;
    }
  }
}

static int on_notify_lang_cb(void *pvArg)
{
  on_notify_lang(pvArg);
  return DM_SUCCESS;
}

static int on_notify_cfg_cb(void *pvArg)
{
  dm_link_msg_st *pstM = (dm_link_msg_st *)pvArg;
  yw_ipc_ctx_st *pstC = (yw_ipc_ctx_st *)dm_link_conn_user_get(pstM->u64ConnID);
  if (NULL != pstC)
  {
    dm_tlv_rd_st stRd;
    dm_tlv_item_st stIt;
    pstC->u32CfgNotifyCnt++;
    pstC->u8LastNotifyHasAsrModel = 0u;
    pstC->acLastNotifyAsrModel[0] = '\0';
    dm_tlv_rd_init(&stRd, pstM->pu8Data, pstM->u32Len);
    while (1 == dm_tlv_next(&stRd, &stIt))
    {
      if (YW_T_ASR_MODEL == stIt.u16Tag)
      {
        if (1 == dm_tlv_as_cstr(&stIt, pstC->acLastNotifyAsrModel,
                                sizeof(pstC->acLastNotifyAsrModel)))
        {
          pstC->u8LastNotifyHasAsrModel = 1u;
        }
      }
    }
  }
  return DM_SUCCESS;
}

static int on_notify_dict_cb(void *pvArg)
{
  dm_link_msg_st *pstM = (dm_link_msg_st *)pvArg;
  yw_ipc_ctx_st *pstC = (yw_ipc_ctx_st *)dm_link_conn_user_get(pstM->u64ConnID);
  if (NULL != pstC)
  {
    pstC->u32DictNotifyCnt++;
  }
  return DM_SUCCESS;
}

static int on_notify_hotword_cb(void *pvArg)
{
  dm_link_msg_st *pstM = (dm_link_msg_st *)pvArg;
  yw_ipc_ctx_st *pstC = (yw_ipc_ctx_st *)dm_link_conn_user_get(pstM->u64ConnID);
  if (NULL != pstC)
  {
    pstC->u32HotwordNotifyCnt++;
  }
  return DM_SUCCESS;
}

static void step_next(yw_ipc_ctx_st *pstC);

static void on_burst_resp(const dm_link_resp_st *pstResp, void *pvUser)
{
  yw_ipc_ctx_st *pstC = (yw_ipc_ctx_st *)pvUser;
  if (DM_BUSY == pstResp->i32Status)
  {
    pstC->u32BurstBusy++;
  }
  pstC->u32BurstDone++;
  if (pstC->u32BurstDone >= pstC->u32BurstTotal)
  {
    t_check("tc-l1-11: burst completed without crash", pstC->u32BurstDone == pstC->u32BurstTotal);
    t_check("tc-l1-11: burst observed DM_BUSY backpressure (>64 slots)", pstC->u32BurstBusy > 0u);
    printf("[test_w1b_ipc] 160-burst: done=%u busy=%u\n", pstC->u32BurstDone, pstC->u32BurstBusy);
    pstC->stBg.iStop = 1;
    (void)dm_thread_join(&pstC->stBg.stTid);
    t_check("tc-l1-11: bg 256KB SHA-256 ran concurrently", pstC->stBg.u32Hashes > 0u);
    yw_daemon_request_drain(pstC->pstDaemon, 0, 1000u);
  }
}

static void on_stress_resp(const dm_link_resp_st *pstResp, void *pvUser)
{
  yw_ipc_ctx_st *pstC = (yw_ipc_ctx_st *)pvUser;
  uint64 u64Dur = dm_hrtime() - pstC->u64KeyStartNs;
  static const char s_acPattern[] = "nihao ";

  if (pstC->u32StressIdx < 1000u)
  {
    pstC->au64KeyNs[pstC->u32StressIdx] = u64Dur;
  }
  if (DM_SUCCESS == pstResp->i32Status)
  {
    pstC->u32StressOk++;
  }
  pstC->u32StressIdx++;
  if (pstC->u32StressIdx < 1000u)
  {
    uint8 au8Buf[64];
    dm_tlv_wr_st stWr;
    char cKey = s_acPattern[pstC->u32StressIdx % 6u];
    dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 1u);
    (void)dm_tlv_put_u32(&stWr, YW_T_KEYCODE, (uint32)(uint8)cKey);
    (void)dm_tlv_put_u32(&stWr, YW_T_MODS, 0u);
    pstC->u64KeyStartNs = dm_hrtime();
    send_req(pstC->u64ImeConn, YW_OP_IME_KEY_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_stress_resp, pstC);
    return;
  }

  qsort(pstC->au64KeyNs, 1000u, sizeof(uint64), cmp_u64);
  {
    uint64 u64P99Us = pstC->au64KeyNs[990] / 1000u;
    printf("[test_w1b_ipc] TC-L1-11 1000 keys under 256KB SHA-256 load: ok=%u P99=%llu us\n",
           pstC->u32StressOk, (unsigned long long)u64P99Us);
    t_check("tc-l1-11: 1000/1000 keys succeeded", 1000u == pstC->u32StressOk);
    t_check("tc-l1-11: IPC key P99 < 5000 us", u64P99Us < 5000u);
  }

  /* 突发 160 条并发按键压测 64 槽有界 FIFO */
  pstC->u32BurstTotal = 160u;
  pstC->u32BurstDone = 0u;
  pstC->u32BurstBusy = 0u;
  {
    uint32 u32I = 0u;
    for (u32I = 0u; u32I < pstC->u32BurstTotal; u32I++)
    {
      uint8 au8Buf[64];
      dm_tlv_wr_st stWr;
      char cKey = s_acPattern[u32I % 6u];
      dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
      (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 1u);
      (void)dm_tlv_put_u32(&stWr, YW_T_KEYCODE, (uint32)(uint8)cKey);
      (void)dm_tlv_put_u32(&stWr, YW_T_MODS, 0u);
      send_req(pstC->u64ImeConn, YW_OP_IME_KEY_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
               on_burst_resp, pstC);
    }
  }
}

static void on_bulk_hw_resp(const dm_link_resp_st *pstResp, void *pvUser)
{
  yw_ipc_ctx_st *pstC = (yw_ipc_ctx_st *)pvUser;
  if (DM_SUCCESS == pstResp->i32Status)
  {
    pstC->u32BulkHwOk++;
  }
  pstC->u32BulkHwIdx++;
  if (pstC->u32BulkHwIdx < 110u)
  {
    uint8 au8Buf[128];
    char acWord[96];
    dm_tlv_wr_st stWr;
    /* 每条热词约 72B（24 个 3B 中文字符 <= 32 UTF-8 码点），110 条超 8.5KB 必触发动态扩容 */
    (void)snprintf(acWord, sizeof(acWord),
                   "一苇动态扩容热词测试条目编号零%03u一苇动态扩容热词测试条目",
                   pstC->u32BulkHwIdx);
    dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
    (void)dm_tlv_put_str(&stWr, YW_T_WORD_UTF8, acWord);
    send_req(pstC->u64TrayConn, YW_OP_HOTWORD_UPSERT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_bulk_hw_resp, pstC);
    return;
  }
  t_check("ipc: bulk 110 hotwords inserted", 110u == pstC->u32BulkHwOk);
  pstC->u32Stage++;
  step_next(pstC);
}

static void on_drop_resp(const dm_link_resp_st *pstResp, void *pvUser)
{
  (void)pstResp;
  (void)pvUser;
}

static void on_step_resp(const dm_link_resp_st *pstResp, void *pvUser)
{
  yw_ipc_ctx_st *pstC = (yw_ipc_ctx_st *)pvUser;
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stIt;
  char acCommit[256] = "";
  char acPreedit[64] = "";
  uint8 u8Handled = 0u;
  uint8 u8Lang = 0u;
  uint8 u8HasLang = 0u;
  uint8 u8ShowCap = 0u;
  uint8 u8CandClear = 0u;
  uint8 u8KeySet = 0u;
  int iPlainKeySeen = 0;
  uint32 u32ManCnt = 0u;
  uint8 u8HasManCnt = 0u;
  uint32 u32HwVer = 0u;
  uint8 u8HasHwVer = 0u;
  uint64 u64StateSeq = 0u;
  uint32 u32WordItems = 0u;
  char acAsrModel[64] = "";
  uint8 u8HasAsrModel = 0u;

  dm_tlv_rd_init(&stRd, pstResp->pu8Data, pstResp->u32Len);
  while (1 == dm_tlv_next(&stRd, &stIt))
  {
    if (YW_T_COMMIT_TEXT == stIt.u16Tag)
    {
      (void)dm_tlv_as_cstr(&stIt, acCommit, sizeof(acCommit));
    }
    else if (YW_T_PREEDIT == stIt.u16Tag)
    {
      (void)dm_tlv_as_cstr(&stIt, acPreedit, sizeof(acPreedit));
    }
    else if (YW_T_HANDLED == stIt.u16Tag)
    {
      (void)dm_tlv_as_u8(&stIt, &u8Handled);
    }
    else if (YW_T_PAGE_GEN == stIt.u16Tag)
    {
      (void)dm_tlv_as_u32(&stIt, &pstC->u32LastPageGen);
    }
    else if (YW_T_LANG == stIt.u16Tag)
    {
      (void)dm_tlv_as_u8(&stIt, &u8Lang);
      u8HasLang = 1u;
    }
    else if (YW_T_SHOW_CAPSULE == stIt.u16Tag)
    {
      (void)dm_tlv_as_u8(&stIt, &u8ShowCap);
    }
    else if (YW_T_CAND_CLEAR == stIt.u16Tag)
    {
      (void)dm_tlv_as_u8(&stIt, &u8CandClear);
    }
    else if (YW_T_STATE_SEQ == stIt.u16Tag)
    {
      (void)dm_tlv_as_u64(&stIt, &u64StateSeq);
    }
    else if (YW_T_IDLE_MIN == stIt.u16Tag)
    {
      uint16 u16Idle = 0u;
      (void)dm_tlv_as_u16(&stIt, &u16Idle);
      u8KeySet = (12u == u16Idle) ? 1u : 0u;
    }
    else if (YW_T_MANUAL_CNT == stIt.u16Tag)
    {
      (void)dm_tlv_as_u32(&stIt, &u32ManCnt);
      u8HasManCnt = 1u;
    }
    else if (YW_T_HOTWORD_VER == stIt.u16Tag)
    {
      (void)dm_tlv_as_u32(&stIt, &u32HwVer);
      u8HasHwVer = 1u;
    }
    else if (YW_T_WORD_UTF8 == stIt.u16Tag)
    {
      u32WordItems++;
    }
    else if (YW_T_ASR_MODEL == stIt.u16Tag)
    {
      if (1 == dm_tlv_as_cstr(&stIt, acAsrModel, sizeof(acAsrModel)))
      {
        u8HasAsrModel = 1u;
      }
    }
  }

  switch (pstC->u32Stage)
  {
  case 0u:
    t_check("ipc: SYNC_SNAPSHOT IME_SHELL",
            (DM_SUCCESS == pstResp->i32Status) && ((uint8)YW_LANG_ZH == u8Lang) && !iPlainKeySeen &&
                (1u == u8HasAsrModel) && ('\0' == acAsrModel[0]));
    break;
  case 1u:
    t_check("ipc: SYNC_SNAPSHOT TRAY_PANEL",
            (DM_SUCCESS == pstResp->i32Status) && ((uint8)YW_LANG_ZH == u8Lang) &&
                (1u == u8HasAsrModel) && ('\0' == acAsrModel[0]));
    break;
  case 2u:
  case 3u:
  case 4u:
  case 5u:
  case 6u:
    t_check("ipc: key n/i/h/a/o ok", DM_SUCCESS == pstResp->i32Status);
    break;
  case 7u:
    t_check("ipc: stale SELECT_CAND -> YW_ERR_STALE_PAGE", YW_ERR_STALE_PAGE == pstResp->i32Status);
    break;
  case 8u:
    t_check("ipc: valid SELECT_CAND -> 你好",
            (DM_SUCCESS == pstResp->i32Status) && (0 == strcmp(acCommit, "你好")));
    break;
  case 9u:
    t_check("ipc: MOD Shift DOWN", DM_SUCCESS == pstResp->i32Status);
    break;
  case 10u:
    t_check("ipc: MOD Shift UP switches ZH->EN",
            (DM_SUCCESS == pstResp->i32Status) && ((uint8)YW_LANG_EN == u8Lang));
    break;
  case 11u:
    t_check("ipc: SET_LANG back to ZH",
            (DM_SUCCESS == pstResp->i32Status) && ((uint8)YW_LANG_ZH == u8Lang));
    break;
  case 12u:
    t_check("ipc: FOCUS_CHANGED secure=1 returns YW_T_LANG", (DM_SUCCESS == pstResp->i32Status) &&
                                                                 (1u == u8HasLang) &&
                                                                 ((uint8)YW_LANG_ZH == u8Lang));
    break;
  case 13u:
    t_check("ipc: KEY in secure field -> YW_ERR_SECURE_FIELD",
            YW_ERR_SECURE_FIELD == pstResp->i32Status);
    break;
  case 14u:
    t_check("ipc: FOCUS_CHANGED secure=0 returns YW_T_LANG",
            (DM_SUCCESS == pstResp->i32Status) && (1u == u8HasLang));
    break;
  case 15u:
    t_check("ipc: SETTINGS_UPDATE invalid Shift hotkey rejected",
            YW_ERR_HOTKEY_INVALID == pstResp->i32Status);
    break;
  case 16u:
    t_check("ipc: SETTINGS_UPDATE retired legacy subop rejected", DM_INVALID == pstResp->i32Status);
    break;
  case 17u:
    t_check("ipc: SETTINGS_UPDATE valid idle_min=12 accepted", DM_SUCCESS == pstResp->i32Status);
    break;
  case 18u:
    t_check("ipc: SETTINGS_GET_ALL returns updated idle_min=12",
            (DM_SUCCESS == pstResp->i32Status) && (1u == u8KeySet) && (0 == iPlainKeySeen));
    break;
  case 19u:
    t_check("ipc: SETTINGS_UPDATE DICT_MODE -> LARGE", DM_SUCCESS == pstResp->i32Status);
    break;
  case 20u:
    t_check("ipc: HOTWORD_UPSERT ok with VER + MANUAL_CNT==1",
            (DM_SUCCESS == pstResp->i32Status) && (1u == u8HasHwVer) && (u32HwVer >= 1u) &&
                (1u == u8HasManCnt) && (1u == u32ManCnt));
    break;
  case 21u:
    t_check("ipc: HOTWORD_LIST manual_cnt==1",
            (DM_SUCCESS == pstResp->i32Status) && (1u == u32ManCnt));
    break;
  case 22u:
    t_check("ipc: TC-SEC-01 DM_SYS_OP_MOD (0x00F6) rejected", DM_SUCCESS != pstResp->i32Status);
    break;
  /* P1-4 + P1-5 + P1-6 回归校验阶段 */
  case 23u:
    t_check("ipc: malformed truncated TLV -> DM_INVALID", DM_INVALID == pstResp->i32Status);
    break;
  case 24u:
    t_check("ipc: missing mandatory tags in KEY_EVENT -> DM_INVALID",
            DM_INVALID == pstResp->i32Status);
    break;
  case 25u:
    t_check("ipc: missing mandatory tag in SETTINGS DICT_MODE -> DM_INVALID",
            DM_INVALID == pstResp->i32Status);
    break;
  case 26u:
    t_check("ipc: HOTWORD_UPSERT >32 UTF-8 chars -> YW_ERR_HOTWORD_LIMIT",
            YW_ERR_HOTWORD_LIMIT == pstResp->i32Status);
    break;
  case 27u:
    t_check("ipc: HOTWORD_UPSERT control char -> YW_ERR_HOTWORD_LIMIT",
            YW_ERR_HOTWORD_LIMIT == pstResp->i32Status);
    break;
  case 28u:
    t_check("ipc: HOTWORD_DELETE returns VER + MANUAL_CNT==0",
            (DM_SUCCESS == pstResp->i32Status) && (1u == u8HasHwVer) && (1u == u8HasManCnt) &&
                (0u == u32ManCnt));
    break;
  case 29u:
    /* 阶段 29 由 on_bulk_hw_resp 推进 */
    break;
  case 30u:
    t_check("ipc: HOTWORD_LIST >8KB dynamic buffer returns all 110 words",
            (DM_SUCCESS == pstResp->i32Status) && (110u == u32ManCnt) && (110u == u32WordItems));
    break;
  case 31u:
  case 32u:
  case 33u:
  case 34u:
  case 35u:
    t_check("ipc: key n/i/h/a/o before SET_LANG", DM_SUCCESS == pstResp->i32Status);
    break;
  case 36u:
    t_check("ipc: SET_LANG ZH->EN commits preedit 'nihao' + SEQ + LANG=EN",
            (DM_SUCCESS == pstResp->i32Status) && (1u == u8HasLang) &&
                ((uint8)YW_LANG_EN == u8Lang) && (u64StateSeq > 0u) &&
                (0 == strcmp(acCommit, "nihao")));
    break;
  case 37u:
    t_check("ipc: SET_LANG back to ZH before global-mod tests",
            (DM_SUCCESS == pstResp->i32Status) && ((uint8)YW_LANG_ZH == u8Lang));
    break;
  case 38u:
    t_check("ipc: FOCUS_CHANGED gain=0 ok", DM_SUCCESS == pstResp->i32Status);
    break;
  case 39u:
    t_check("ipc: global MOD(sid=0) Shift DOWN unfocused NO-OP",
            (DM_SUCCESS == pstResp->i32Status) && ((uint8)YW_LANG_ZH == u8Lang) &&
                (0u == u8ShowCap));
    break;
  case 40u:
    t_check("ipc: global MOD(sid=0) Shift UP unfocused keeps ZH",
            (DM_SUCCESS == pstResp->i32Status) && ((uint8)YW_LANG_ZH == u8Lang) &&
                (0u == u8ShowCap));
    break;
  case 41u:
    t_check("ipc: FOCUS_CHANGED secure=1 ok", DM_SUCCESS == pstResp->i32Status);
    break;
  case 42u:
    t_check("ipc: global MOD(sid=0) Shift DOWN secure NO-OP",
            (DM_SUCCESS == pstResp->i32Status) && ((uint8)YW_LANG_ZH == u8Lang) &&
                (0u == u8ShowCap));
    break;
  case 43u:
    t_check("ipc: global MOD(sid=0) Shift UP secure keeps ZH",
            (DM_SUCCESS == pstResp->i32Status) && ((uint8)YW_LANG_ZH == u8Lang) &&
                (0u == u8ShowCap));
    break;
  case 44u:
    t_check("ipc: FOCUS_CHANGED normal gain=1 ok", DM_SUCCESS == pstResp->i32Status);
    break;
  case 45u:
  case 46u:
    t_check("ipc: key n/i before global CapsLock", DM_SUCCESS == pstResp->i32Status);
    break;
  case 47u:
    t_check("ipc: global MOD(sid=0) CAPSLOCK commits raw 'ni' + keeps ZH",
            (DM_SUCCESS == pstResp->i32Status) && ((uint8)YW_LANG_ZH == u8Lang) &&
                (0u == u8ShowCap) && (1u == u8CandClear) && (0 == strcmp(acCommit, "ni")));
    break;
  case 48u:
    t_check("ipc: global CAPSLOCK broadcast COMMIT='ni' + CAND_CLEAR=1 + SHOW_CAP=0",
            (DM_SUCCESS == pstResp->i32Status) && (0 == strcmp(pstC->acLastNotifyCommit, "ni")) &&
                (1u == pstC->u8LastNotifyCandClear) && (0u == pstC->u8LastNotifyShowCap));
    break;
  case 49u:
    t_check("ipc: key i before global RShift", DM_SUCCESS == pstResp->i32Status);
    break;
  case 50u:
    t_check("ipc: global MOD(sid=0) RSHIFT DOWN ok", DM_SUCCESS == pstResp->i32Status);
    break;
  case 51u:
    t_check("ipc: global MOD(sid=0) RSHIFT UP switches EN + commits 'ni' + SHOW_CAP=1",
            (DM_SUCCESS == pstResp->i32Status) && ((uint8)YW_LANG_EN == u8Lang) &&
                (1u == u8ShowCap) && (1u == u8CandClear) && (0 == strcmp(acCommit, "ni")));
    break;
  case 52u:
    t_check("ipc: global RSHIFT broadcast LANG=EN + COMMIT='ni' + CAND_CLEAR=1 + SHOW_CAP=1",
            (DM_SUCCESS == pstResp->i32Status) && ((uint8)YW_LANG_EN == pstC->u8LastNotifyLang) &&
                (0 == strcmp(pstC->acLastNotifyCommit, "ni")) &&
                (1u == pstC->u8LastNotifyCandClear) && (1u == pstC->u8LastNotifyShowCap));
    break;
  case 53u:
    t_check("ipc: SET_LANG back to ZH before asr_model tests",
            (DM_SUCCESS == pstResp->i32Status) && ((uint8)YW_LANG_ZH == u8Lang));
    break;
  /* L1-B1-01 (YW-106): YW_SUBOP_SETTINGS_ASR_MODEL 归一化落盘 + 快照/全量/广播透传 + 非法拒收 */
  case 54u:
    t_check("L1-B1-01: SETTINGS_UPDATE ASR_MODEL alias 'Qwen3-ASR-0.6B-int8-yiwei' ok",
            DM_SUCCESS == pstResp->i32Status);
    break;
  case 55u:
  {
    char acCfgPath[512];
    yw_cfg_st stDiskCfg;
    (void)snprintf(acCfgPath, sizeof(acCfgPath), "%s/config.json", pstC->pcWorkDir);
    (void)yw_cfg_load(acCfgPath, pstC->pcWorkDir, &stDiskCfg);
    t_check("L1-B1-01: GET_ALL + broadcast + config.json normalized to 'qwen3'",
            (DM_SUCCESS == pstResp->i32Status) && (1u == u8HasAsrModel) &&
                (0 == strcmp(acAsrModel, "qwen3")) && (1u == pstC->u8LastNotifyHasAsrModel) &&
                (0 == strcmp(pstC->acLastNotifyAsrModel, "qwen3")) &&
                (0 == strcmp(stDiskCfg.acAsrModel, "qwen3")));
    yw_cfg_wipe(&stDiskCfg);
    break;
  }
  case 56u:
    t_check("L1-B1-01: SYNC_SNAPSHOT carries YW_T_ASR_MODEL='qwen3'",
            (DM_SUCCESS == pstResp->i32Status) && (1u == u8HasAsrModel) &&
                (0 == strcmp(acAsrModel, "qwen3")));
    break;
  case 57u:
    t_check("L1-B1-01: SETTINGS_UPDATE ASR_MODEL alias 'SenseVoice-Small' ok",
            DM_SUCCESS == pstResp->i32Status);
    break;
  case 58u:
  {
    char acCfgPath[512];
    yw_cfg_st stDiskCfg;
    (void)snprintf(acCfgPath, sizeof(acCfgPath), "%s/config.json", pstC->pcWorkDir);
    (void)yw_cfg_load(acCfgPath, pstC->pcWorkDir, &stDiskCfg);
    t_check("L1-B1-01: GET_ALL + broadcast + config.json normalized to 'sensevoice'",
            (DM_SUCCESS == pstResp->i32Status) && (1u == u8HasAsrModel) &&
                (0 == strcmp(acAsrModel, "sensevoice")) && (1u == pstC->u8LastNotifyHasAsrModel) &&
                (0 == strcmp(pstC->acLastNotifyAsrModel, "sensevoice")) &&
                (0 == strcmp(stDiskCfg.acAsrModel, "sensevoice")));
    yw_cfg_wipe(&stDiskCfg);
    break;
  }
  case 59u:
    t_check("L1-B1-01: SETTINGS_UPDATE ASR_MODEL 'AUTO' ok", DM_SUCCESS == pstResp->i32Status);
    break;
  case 60u:
    t_check("L1-B1-01: GET_ALL + broadcast normalized 'AUTO' -> ''",
            (DM_SUCCESS == pstResp->i32Status) && (1u == u8HasAsrModel) &&
                ('\0' == acAsrModel[0]) && (1u == pstC->u8LastNotifyHasAsrModel) &&
                ('\0' == pstC->acLastNotifyAsrModel[0]));
    break;
  case 61u:
    t_check("L1-B1-01: SETTINGS_UPDATE ASR_MODEL 'sensevoice' before empty reset ok",
            DM_SUCCESS == pstResp->i32Status);
    break;
  case 62u:
    t_check("L1-B1-01: SETTINGS_UPDATE ASR_MODEL '' ok", DM_SUCCESS == pstResp->i32Status);
    break;
  case 63u:
    t_check("L1-B1-01: GET_ALL reflects '' after empty reset",
            (DM_SUCCESS == pstResp->i32Status) && (1u == u8HasAsrModel) &&
                ('\0' == acAsrModel[0]));
    break;
  case 64u:
    t_check("L1-B1-01: SETTINGS_UPDATE ASR_MODEL invalid value -> DM_INVALID",
            DM_INVALID == pstResp->i32Status);
    break;
  /* TC-108-06: 全局 YW_MODA_TAP 含预编辑原码上屏与连续打字无竞态 */
  case 65u:
  case 66u:
    t_check("TC-108-06: ZH key n/i returns YW_T_LANG=ZH",
            (DM_SUCCESS == pstResp->i32Status) && (1u == u8Handled) && (1u == u8HasLang) &&
                ((uint8)YW_LANG_ZH == u8Lang));
    break;
  case 67u:
    t_check("TC-108-06: global MOD(sid=0) LSHIFT TAP commits raw 'ni' + switches EN + SHOW_CAP=1",
            (DM_SUCCESS == pstResp->i32Status) && (1u == u8HasLang) &&
                ((uint8)YW_LANG_EN == u8Lang) && (1u == u8ShowCap) && (1u == u8CandClear) &&
                (0 == strcmp(acCommit, "ni")));
    break;
  case 68u:
    t_check("TC-108-06: EN KEY_EVENT returns YW_T_LANG=EN + TAP broadcast COMMIT='ni'",
            (DM_SUCCESS == pstResp->i32Status) && (0u == u8Handled) && (1u == u8HasLang) &&
                ((uint8)YW_LANG_EN == u8Lang) && ((uint8)YW_LANG_EN == pstC->u8LastNotifyLang) &&
                (0 == strcmp(pstC->acLastNotifyCommit, "ni")) &&
                (1u == pstC->u8LastNotifyCandClear) && (1u == pstC->u8LastNotifyShowCap));
    break;
  case 69u:
    t_check("TC-108-06: global MOD CAPSLOCK+TAP -> DM_INVALID", DM_INVALID == pstResp->i32Status);
    break;
  case 70u:
    t_check("TC-108-06: arm LSHIFT DOWN before interleaved typing",
            DM_SUCCESS == pstResp->i32Status);
    break;
  case 71u:
    t_check("TC-108-06: interleaved typing KEY_EVENT in EN returns YW_T_LANG=EN",
            (DM_SUCCESS == pstResp->i32Status) && (0u == u8Handled) && (1u == u8HasLang) &&
                ((uint8)YW_LANG_EN == u8Lang));
    break;
  case 72u:
    t_check("TC-108-06: atomic RSHIFT TAP after interleaved typing switches EN->ZH without race",
            (DM_SUCCESS == pstResp->i32Status) && (1u == u8HasLang) &&
                ((uint8)YW_LANG_ZH == u8Lang) && (1u == u8ShowCap));
    break;
  case 73u:
    t_check("TC-108-06: ZH key after TAP returns HANDLED=1 + YW_T_LANG=ZH",
            (DM_SUCCESS == pstResp->i32Status) && (1u == u8Handled) && (1u == u8HasLang) &&
                ((uint8)YW_LANG_ZH == u8Lang));
    break;
  case 74u:
    t_check("TC-108-06: combo clear preedit returns HANDLED=0 + CAND_CLEAR=1 + YW_T_LANG=ZH",
            (DM_SUCCESS == pstResp->i32Status) && (0u == u8Handled) && (1u == u8CandClear) &&
                (1u == u8HasLang) && ((uint8)YW_LANG_ZH == u8Lang) &&
                (0u == pstC->u32DropLangNotifyCnt) && (0u == pstC->u32HealLangNotifyCnt));
    break;
  /* TC-108-07: 直发 FOCUS_CHANGED 自动订阅、失焦后 KEY_EVENT 自愈焦点/订阅与密码框硬拒 */
  case 75u:
    t_check("TC-108-07: direct FOCUS_CHANGED(1,0) without SYNC_SNAPSHOT ok",
            (DM_SUCCESS == pstResp->i32Status) && (1u == u8HasLang) &&
                ((uint8)YW_LANG_ZH == u8Lang));
    break;
  case 76u:
    t_check("TC-108-07: global TAP toggles ZH->EN for FOCUS_CHANGED conn",
            (DM_SUCCESS == pstResp->i32Status) && (1u == u8HasLang) &&
                ((uint8)YW_LANG_EN == u8Lang) && (1u == u8ShowCap));
    break;
  case 77u:
    t_check("TC-108-07: direct FOCUS_CHANGED(1,0) auto-subscribed LANG_CHANGED + KEY YW_T_LANG=EN",
            (DM_SUCCESS == pstResp->i32Status) && (0u == u8Handled) && (1u == u8HasLang) &&
                ((uint8)YW_LANG_EN == u8Lang) && (pstC->u32DropLangNotifyCnt >= 1u) &&
                ((uint8)YW_LANG_EN == pstC->u8DropLastNotifyLang));
    break;
  case 78u:
    t_check("TC-108-07: FOCUS_CHANGED gain=0 clears focus", DM_SUCCESS == pstResp->i32Status);
    break;
  case 79u:
    t_check("TC-108-07: unfocused global TAP before typing stays NO-OP",
            (DM_SUCCESS == pstResp->i32Status) && (1u == u8HasLang) &&
                ((uint8)YW_LANG_EN == u8Lang) && (0u == u8ShowCap));
    break;
  case 80u:
    t_check("TC-108-07: normal KEY_EVENT on fresh conn heals focus + returns YW_T_LANG=EN",
            (DM_SUCCESS == pstResp->i32Status) && (0u == u8Handled) && (1u == u8HasLang) &&
                ((uint8)YW_LANG_EN == u8Lang) && (0u == pstC->u32HealLangNotifyCnt));
    break;
  case 81u:
    t_check("TC-108-07: global TAP works after KEY_EVENT focus self-heal (EN->ZH)",
            (DM_SUCCESS == pstResp->i32Status) && (1u == u8HasLang) &&
                ((uint8)YW_LANG_ZH == u8Lang) && (1u == u8ShowCap));
    break;
  case 82u:
    t_check("TC-108-07: KEY_EVENT self-heal auto-subscribed LANG_CHANGED + ZH key YW_T_LANG=ZH",
            (DM_SUCCESS == pstResp->i32Status) && (1u == u8Handled) && (1u == u8HasLang) &&
                ((uint8)YW_LANG_ZH == u8Lang) && (pstC->u32HealLangNotifyCnt >= 1u) &&
                ((uint8)YW_LANG_ZH == pstC->u8HealLastNotifyLang) &&
                (0 == strcmp(acPreedit, "n")));
    break;
  case 83u:
    t_check("TC-108-07(P2-2): cross-session KEY_EVENT self-heal clears old preedit ('a', not 'na')",
            (DM_SUCCESS == pstResp->i32Status) && (1u == u8Handled) && (1u == u8HasLang) &&
                ((uint8)YW_LANG_ZH == u8Lang) && (0 == strcmp(acPreedit, "a")));
    break;
  case 84u:
    t_check("TC-108-07: FOCUS_CHANGED secure=1 marks session secure",
            (DM_SUCCESS == pstResp->i32Status) && (1u == u8HasLang) &&
                ((uint8)YW_LANG_ZH == u8Lang));
    break;
  case 85u:
    t_check("TC-108-07: KEY_EVENT(secure=0) on secure session rejected -> YW_ERR_SECURE_FIELD",
            YW_ERR_SECURE_FIELD == pstResp->i32Status);
    break;
  case 86u:
    t_check("TC-108-07: global TAP stays NO-OP in secure field after rejected KEY_EVENT",
            (DM_SUCCESS == pstResp->i32Status) && (1u == u8HasLang) &&
                ((uint8)YW_LANG_ZH == u8Lang) && (0u == u8ShowCap));
    break;
  case 87u:
    t_check("TC-108-07: KEY_EVENT(secure=1) on new session rejected -> YW_ERR_SECURE_FIELD",
            YW_ERR_SECURE_FIELD == pstResp->i32Status);
    break;
  case 88u:
    t_check("TC-108-07: restore normal FOCUS_CHANGED on IME_SHELL",
            (DM_SUCCESS == pstResp->i32Status) && (1u == u8HasLang) &&
                ((uint8)YW_LANG_ZH == u8Lang));
    break;
  default:
    break;
  }

  pstC->u32Stage++;
  step_next(pstC);
}

static void step_next(yw_ipc_ctx_st *pstC)
{
  uint8 au8Buf[512];
  dm_tlv_wr_st stWr;
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));

  switch (pstC->u32Stage)
  {
  case 0u:
    (void)dm_tlv_put_u8(&stWr, YW_T_CLIENT_OS, YW_CLIENT_OS_MACOS);
    (void)dm_tlv_put_u8(&stWr, YW_T_CLIENT_ROLE, YW_CLIENT_ROLE_IME_SHELL);
    send_req(pstC->u64ImeConn, YW_OP_IME_SYNC_SNAPSHOT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 1u:
    (void)dm_tlv_put_u8(&stWr, YW_T_CLIENT_OS, YW_CLIENT_OS_MACOS);
    (void)dm_tlv_put_u8(&stWr, YW_T_CLIENT_ROLE, YW_CLIENT_ROLE_TRAY_PANEL);
    send_req(pstC->u64TrayConn, YW_OP_IME_SYNC_SNAPSHOT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 2u:
  case 3u:
  case 4u:
  case 5u:
  case 6u:
  {
    const char *pcWord = "nihao";
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 1u);
    (void)dm_tlv_put_u32(&stWr, YW_T_KEYCODE, (uint32)(uint8)pcWord[pstC->u32Stage - 2u]);
    (void)dm_tlv_put_u32(&stWr, YW_T_MODS, 0u);
    send_req(pstC->u64ImeConn, YW_OP_IME_KEY_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  }
  case 7u:
    (void)dm_tlv_put_u8(&stWr, YW_T_CAND_IDX, 0u);
    (void)dm_tlv_put_u32(&stWr, YW_T_PAGE_GEN, pstC->u32LastPageGen - 1u);
    send_req(pstC->u64ImeConn, YW_OP_IME_SELECT_CAND, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 8u:
    (void)dm_tlv_put_u8(&stWr, YW_T_CAND_IDX, 0u);
    (void)dm_tlv_put_u32(&stWr, YW_T_PAGE_GEN, pstC->u32LastPageGen);
    send_req(pstC->u64ImeConn, YW_OP_IME_SELECT_CAND, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 9u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 1u);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_KEY, YW_MODK_LSHIFT);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_ACTION, YW_MODA_DOWN);
    (void)dm_tlv_put_u64(&stWr, YW_T_MONO_MS, 1000u);
    send_req(pstC->u64ImeConn, YW_OP_IME_MOD_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 10u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 1u);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_KEY, YW_MODK_LSHIFT);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_ACTION, YW_MODA_UP);
    (void)dm_tlv_put_u64(&stWr, YW_T_MONO_MS, 1200u);
    send_req(pstC->u64ImeConn, YW_OP_IME_MOD_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 11u:
    (void)dm_tlv_put_u8(&stWr, YW_T_LANG, YW_LANG_ZH);
    send_req(pstC->u64TrayConn, YW_OP_IME_SET_LANG, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 12u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 1u);
    (void)dm_tlv_put_u8(&stWr, YW_T_FOCUS_GAIN, 1u);
    (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, 1u);
    send_req(pstC->u64ImeConn, YW_OP_IME_FOCUS_CHANGED, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 13u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 1u);
    (void)dm_tlv_put_u32(&stWr, YW_T_KEYCODE, 'a');
    (void)dm_tlv_put_u32(&stWr, YW_T_MODS, 0u);
    send_req(pstC->u64ImeConn, YW_OP_IME_KEY_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 14u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 1u);
    (void)dm_tlv_put_u8(&stWr, YW_T_FOCUS_GAIN, 1u);
    (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, 0u);
    send_req(pstC->u64ImeConn, YW_OP_IME_FOCUS_CHANGED, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 15u:
  {
    /* 非法单 Shift 语音热键（固定 12B 大端） */
    uint8 au8BadHk[12] = {YW_HK_SINGLE_MOD, 1u, 0u, 250u, 1u, 94u, 0xE0u, 0x01u, 0u, 0u, 0u, 0u};
    (void)dm_tlv_put_bytes(&stWr, YW_T_HOTKEY_BLOB, au8BadHk, 12u);
    send_req(pstC->u64TrayConn, YW_OP_SETTINGS_UPDATE, YW_SUBOP_SETTINGS_HOTKEY, au8Buf,
             (uint32)dm_tlv_wr_len(&stWr), on_step_resp, pstC);
    break;
  }
  case 16u:
    (void)dm_tlv_put_u8(&stWr, YW_T_VOICE_ENABLED, 1u);
    send_req(pstC->u64TrayConn, YW_OP_SETTINGS_UPDATE, 6u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 17u:
    (void)dm_tlv_put_u16(&stWr, YW_T_IDLE_MIN, 12u);
    send_req(pstC->u64TrayConn, YW_OP_SETTINGS_UPDATE, YW_SUBOP_SETTINGS_IDLE_MIN, au8Buf,
             (uint32)dm_tlv_wr_len(&stWr), on_step_resp, pstC);
    break;
  case 18u:
    send_req(pstC->u64TrayConn, YW_OP_SETTINGS_GET_ALL, 0u, NULL, 0u, on_step_resp, pstC);
    break;
  case 19u:
    (void)dm_tlv_put_u8(&stWr, YW_T_DICT_KIND, YW_DICT_LARGE);
    send_req(pstC->u64TrayConn, YW_OP_SETTINGS_UPDATE, YW_SUBOP_SETTINGS_DICT_MODE, au8Buf,
             (uint32)dm_tlv_wr_len(&stWr), on_step_resp, pstC);
    break;
  case 20u:
    (void)dm_tlv_put_str(&stWr, YW_T_WORD_UTF8, "DM_simple");
    send_req(pstC->u64TrayConn, YW_OP_HOTWORD_UPSERT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 21u:
    send_req(pstC->u64TrayConn, YW_OP_HOTWORD_LIST, 0u, NULL, 0u, on_step_resp, pstC);
    break;
  case 22u:
    /* TC-SEC-01: 发送 0x00F6 必须被拒收 */
    send_req(pstC->u64ImeConn, 0x00F6u, 0u, NULL, 0u, on_step_resp, pstC);
    break;
  case 23u:
  {
    /* P1-4: 截断 TLV 帧 */
    static const uint8 s_au8BadTlv[5] = {0x00u, 0x01u, 0x00u, 0x08u, 0xAAu};
    send_req(pstC->u64ImeConn, YW_OP_IME_KEY_EVENT, 0u, s_au8BadTlv, 5u, on_step_resp, pstC);
    break;
  }
  case 24u:
    /* P1-4: 缺失必填 Tag 的 KEY_EVENT */
    send_req(pstC->u64ImeConn, YW_OP_IME_KEY_EVENT, 0u, NULL, 0u, on_step_resp, pstC);
    break;
  case 25u:
    /* P1-4: 缺失必填 Tag 的 SETTINGS DICT_MODE */
    send_req(pstC->u64TrayConn, YW_OP_SETTINGS_UPDATE, YW_SUBOP_SETTINGS_DICT_MODE, NULL, 0u,
             on_step_resp, pstC);
    break;
  case 26u:
    /* P1-6: 超过 32 UTF-8 字符的热词 */
    (void)dm_tlv_put_str(&stWr, YW_T_WORD_UTF8, "abcdefghijklmnopqrstuvwxyz0123456");
    send_req(pstC->u64TrayConn, YW_OP_HOTWORD_UPSERT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 27u:
    /* P1-6: 含控制字符的热词 */
    (void)dm_tlv_put_str(&stWr, YW_T_WORD_UTF8, "bad\nword");
    send_req(pstC->u64TrayConn, YW_OP_HOTWORD_UPSERT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 28u:
    /* P1-6: 删除此前写入的 DM_simple 热词 */
    (void)dm_tlv_put_str(&stWr, YW_T_WORD_UTF8, "DM_simple");
    send_req(pstC->u64TrayConn, YW_OP_HOTWORD_DELETE, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 29u:
  {
    /* P1-5: 连续插入 110 条长热词（总 TLV > 8KB）验证动态缓冲不截断 */
    char acWord[96];
    pstC->u32BulkHwIdx = 0u;
    pstC->u32BulkHwOk = 0u;
    (void)snprintf(acWord, sizeof(acWord),
                   "一苇动态扩容热词测试条目编号零%03u一苇动态扩容热词测试条目", 0u);
    (void)dm_tlv_put_str(&stWr, YW_T_WORD_UTF8, acWord);
    send_req(pstC->u64TrayConn, YW_OP_HOTWORD_UPSERT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_bulk_hw_resp, pstC);
    break;
  }
  case 30u:
    send_req(pstC->u64TrayConn, YW_OP_HOTWORD_LIST, 0u, NULL, 0u, on_step_resp, pstC);
    break;
  case 31u:
  case 32u:
  case 33u:
  case 34u:
  case 35u:
  {
    const char *pcWord = "nihao";
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 1u);
    (void)dm_tlv_put_u32(&stWr, YW_T_KEYCODE, (uint32)(uint8)pcWord[pstC->u32Stage - 31u]);
    (void)dm_tlv_put_u32(&stWr, YW_T_MODS, 0u);
    send_req(pstC->u64ImeConn, YW_OP_IME_KEY_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  }
  case 36u:
    /* P1-6: SET_LANG(ZH->EN, SHOW_CAPSULE=1) 带预编辑串须提交原串 "nihao" */
    (void)dm_tlv_put_u8(&stWr, YW_T_LANG, YW_LANG_EN);
    (void)dm_tlv_put_u8(&stWr, YW_T_SHOW_CAPSULE, 1u);
    send_req(pstC->u64TrayConn, YW_OP_IME_SET_LANG, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 37u:
    (void)dm_tlv_put_u8(&stWr, YW_T_LANG, YW_LANG_ZH);
    (void)dm_tlv_put_u8(&stWr, YW_T_SHOW_CAPSULE, 0u);
    send_req(pstC->u64TrayConn, YW_OP_IME_SET_LANG, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  /* YW-016: 全局勾子 MOD_EVENT(sid=0) 聚焦/失焦/密码框过滤 + 原码广播上屏回归 */
  case 38u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 1u);
    (void)dm_tlv_put_u8(&stWr, YW_T_FOCUS_GAIN, 0u);
    (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, 0u);
    send_req(pstC->u64ImeConn, YW_OP_IME_FOCUS_CHANGED, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 39u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 0u);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_KEY, YW_MODK_LSHIFT);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_ACTION, YW_MODA_DOWN);
    (void)dm_tlv_put_u64(&stWr, YW_T_MONO_MS, 2000u);
    send_req(pstC->u64TrayConn, YW_OP_IME_MOD_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 40u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 0u);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_KEY, YW_MODK_LSHIFT);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_ACTION, YW_MODA_UP);
    (void)dm_tlv_put_u64(&stWr, YW_T_MONO_MS, 2100u);
    send_req(pstC->u64TrayConn, YW_OP_IME_MOD_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 41u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 1u);
    (void)dm_tlv_put_u8(&stWr, YW_T_FOCUS_GAIN, 1u);
    (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, 1u);
    send_req(pstC->u64ImeConn, YW_OP_IME_FOCUS_CHANGED, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 42u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 0u);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_KEY, YW_MODK_LSHIFT);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_ACTION, YW_MODA_DOWN);
    (void)dm_tlv_put_u64(&stWr, YW_T_MONO_MS, 3000u);
    send_req(pstC->u64TrayConn, YW_OP_IME_MOD_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 43u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 0u);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_KEY, YW_MODK_LSHIFT);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_ACTION, YW_MODA_UP);
    (void)dm_tlv_put_u64(&stWr, YW_T_MONO_MS, 3100u);
    send_req(pstC->u64TrayConn, YW_OP_IME_MOD_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 44u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 1u);
    (void)dm_tlv_put_u8(&stWr, YW_T_FOCUS_GAIN, 1u);
    (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, 0u);
    send_req(pstC->u64ImeConn, YW_OP_IME_FOCUS_CHANGED, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 45u:
  case 46u:
  {
    const char *pcNi = "ni";
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 1u);
    (void)dm_tlv_put_u32(&stWr, YW_T_KEYCODE, (uint32)(uint8)pcNi[pstC->u32Stage - 45u]);
    (void)dm_tlv_put_u32(&stWr, YW_T_MODS, 0u);
    send_req(pstC->u64ImeConn, YW_OP_IME_KEY_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  }
  case 47u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 0u);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_KEY, YW_MODK_CAPSLOCK);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_ACTION, YW_MODA_DOWN);
    (void)dm_tlv_put_u64(&stWr, YW_T_MONO_MS, 4000u);
    send_req(pstC->u64TrayConn, YW_OP_IME_MOD_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 48u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 1u);
    (void)dm_tlv_put_u32(&stWr, YW_T_KEYCODE, 'n');
    (void)dm_tlv_put_u32(&stWr, YW_T_MODS, 0u);
    send_req(pstC->u64ImeConn, YW_OP_IME_KEY_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 49u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 1u);
    (void)dm_tlv_put_u32(&stWr, YW_T_KEYCODE, 'i');
    (void)dm_tlv_put_u32(&stWr, YW_T_MODS, 0u);
    send_req(pstC->u64ImeConn, YW_OP_IME_KEY_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 50u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 0u);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_KEY, YW_MODK_RSHIFT);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_ACTION, YW_MODA_DOWN);
    (void)dm_tlv_put_u64(&stWr, YW_T_MONO_MS, 5000u);
    send_req(pstC->u64TrayConn, YW_OP_IME_MOD_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 51u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 0u);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_KEY, YW_MODK_RSHIFT);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_ACTION, YW_MODA_UP);
    (void)dm_tlv_put_u64(&stWr, YW_T_MONO_MS, 5120u);
    send_req(pstC->u64TrayConn, YW_OP_IME_MOD_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 52u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 1u);
    (void)dm_tlv_put_u8(&stWr, YW_T_FOCUS_GAIN, 1u);
    (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, 0u);
    send_req(pstC->u64ImeConn, YW_OP_IME_FOCUS_CHANGED, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 53u:
    (void)dm_tlv_put_u8(&stWr, YW_T_LANG, YW_LANG_ZH);
    (void)dm_tlv_put_u8(&stWr, YW_T_SHOW_CAPSULE, 0u);
    send_req(pstC->u64TrayConn, YW_OP_IME_SET_LANG, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 54u:
    (void)dm_tlv_put_str(&stWr, YW_T_ASR_MODEL, "Qwen3-ASR-0.6B-int8-yiwei");
    send_req(pstC->u64TrayConn, YW_OP_SETTINGS_UPDATE, YW_SUBOP_SETTINGS_ASR_MODEL, au8Buf,
             (uint32)dm_tlv_wr_len(&stWr), on_step_resp, pstC);
    break;
  case 55u:
    send_req(pstC->u64TrayConn, YW_OP_SETTINGS_GET_ALL, 0u, NULL, 0u, on_step_resp, pstC);
    break;
  case 56u:
    (void)dm_tlv_put_u8(&stWr, YW_T_CLIENT_OS, YW_CLIENT_OS_MACOS);
    (void)dm_tlv_put_u8(&stWr, YW_T_CLIENT_ROLE, YW_CLIENT_ROLE_TRAY_PANEL);
    send_req(pstC->u64TrayConn, YW_OP_IME_SYNC_SNAPSHOT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 57u:
    (void)dm_tlv_put_str(&stWr, YW_T_ASR_MODEL, "SenseVoice-Small");
    send_req(pstC->u64TrayConn, YW_OP_SETTINGS_UPDATE, YW_SUBOP_SETTINGS_ASR_MODEL, au8Buf,
             (uint32)dm_tlv_wr_len(&stWr), on_step_resp, pstC);
    break;
  case 58u:
    send_req(pstC->u64TrayConn, YW_OP_SETTINGS_GET_ALL, 0u, NULL, 0u, on_step_resp, pstC);
    break;
  case 59u:
    (void)dm_tlv_put_str(&stWr, YW_T_ASR_MODEL, "AUTO");
    send_req(pstC->u64TrayConn, YW_OP_SETTINGS_UPDATE, YW_SUBOP_SETTINGS_ASR_MODEL, au8Buf,
             (uint32)dm_tlv_wr_len(&stWr), on_step_resp, pstC);
    break;
  case 60u:
    send_req(pstC->u64TrayConn, YW_OP_SETTINGS_GET_ALL, 0u, NULL, 0u, on_step_resp, pstC);
    break;
  case 61u:
    (void)dm_tlv_put_str(&stWr, YW_T_ASR_MODEL, "sensevoice");
    send_req(pstC->u64TrayConn, YW_OP_SETTINGS_UPDATE, YW_SUBOP_SETTINGS_ASR_MODEL, au8Buf,
             (uint32)dm_tlv_wr_len(&stWr), on_step_resp, pstC);
    break;
  case 62u:
    (void)dm_tlv_put_str(&stWr, YW_T_ASR_MODEL, "");
    send_req(pstC->u64TrayConn, YW_OP_SETTINGS_UPDATE, YW_SUBOP_SETTINGS_ASR_MODEL, au8Buf,
             (uint32)dm_tlv_wr_len(&stWr), on_step_resp, pstC);
    break;
  case 63u:
    send_req(pstC->u64TrayConn, YW_OP_SETTINGS_GET_ALL, 0u, NULL, 0u, on_step_resp, pstC);
    break;
  case 64u:
    (void)dm_tlv_put_str(&stWr, YW_T_ASR_MODEL, "unknown-bad-model");
    send_req(pstC->u64TrayConn, YW_OP_SETTINGS_UPDATE, YW_SUBOP_SETTINGS_ASR_MODEL, au8Buf,
             (uint32)dm_tlv_wr_len(&stWr), on_step_resp, pstC);
    break;
  /* TC-108-06: 全局 YW_MODA_TAP 含预编辑原码上屏与连续打字无竞态 */
  case 65u:
  case 66u:
  {
    const char *pcNi = "ni";
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 1u);
    (void)dm_tlv_put_u32(&stWr, YW_T_KEYCODE, (uint32)(uint8)pcNi[pstC->u32Stage - 65u]);
    (void)dm_tlv_put_u32(&stWr, YW_T_MODS, 0u);
    send_req(pstC->u64ImeConn, YW_OP_IME_KEY_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  }
  case 67u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 0u);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_KEY, YW_MODK_LSHIFT);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_ACTION, YW_MODA_TAP);
    (void)dm_tlv_put_u64(&stWr, YW_T_MONO_MS, 6000u);
    send_req(pstC->u64TrayConn, YW_OP_IME_MOD_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 68u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 1u);
    (void)dm_tlv_put_u32(&stWr, YW_T_KEYCODE, 'a');
    (void)dm_tlv_put_u32(&stWr, YW_T_MODS, 0u);
    send_req(pstC->u64ImeConn, YW_OP_IME_KEY_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 69u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 0u);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_KEY, YW_MODK_CAPSLOCK);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_ACTION, YW_MODA_TAP);
    (void)dm_tlv_put_u64(&stWr, YW_T_MONO_MS, 6050u);
    send_req(pstC->u64TrayConn, YW_OP_IME_MOD_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 70u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 0u);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_KEY, YW_MODK_LSHIFT);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_ACTION, YW_MODA_DOWN);
    (void)dm_tlv_put_u64(&stWr, YW_T_MONO_MS, 6100u);
    send_req(pstC->u64TrayConn, YW_OP_IME_MOD_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 71u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 1u);
    (void)dm_tlv_put_u32(&stWr, YW_T_KEYCODE, 'x');
    (void)dm_tlv_put_u32(&stWr, YW_T_MODS, 0u);
    send_req(pstC->u64ImeConn, YW_OP_IME_KEY_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 72u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 0u);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_KEY, YW_MODK_RSHIFT);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_ACTION, YW_MODA_TAP);
    (void)dm_tlv_put_u64(&stWr, YW_T_MONO_MS, 6120u);
    send_req(pstC->u64TrayConn, YW_OP_IME_MOD_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 73u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 1u);
    (void)dm_tlv_put_u32(&stWr, YW_T_KEYCODE, 'n');
    (void)dm_tlv_put_u32(&stWr, YW_T_MODS, 0u);
    send_req(pstC->u64ImeConn, YW_OP_IME_KEY_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 74u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 1u);
    (void)dm_tlv_put_u32(&stWr, YW_T_KEYCODE, 'c');
    (void)dm_tlv_put_u32(&stWr, YW_T_MODS, YW_MOD_CTRL);
    send_req(pstC->u64ImeConn, YW_OP_IME_KEY_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  /* TC-108-07: 直发 FOCUS_CHANGED 自动订阅、失焦后 KEY_EVENT 自愈焦点/订阅与密码框硬拒 */
  case 75u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 77u);
    (void)dm_tlv_put_u8(&stWr, YW_T_FOCUS_GAIN, 1u);
    (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, 0u);
    send_req(pstC->u64DropConn, YW_OP_IME_FOCUS_CHANGED, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 76u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 0u);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_KEY, YW_MODK_LSHIFT);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_ACTION, YW_MODA_TAP);
    (void)dm_tlv_put_u64(&stWr, YW_T_MONO_MS, 7000u);
    send_req(pstC->u64TrayConn, YW_OP_IME_MOD_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 77u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 77u);
    (void)dm_tlv_put_u32(&stWr, YW_T_KEYCODE, 'a');
    (void)dm_tlv_put_u32(&stWr, YW_T_MODS, 0u);
    send_req(pstC->u64DropConn, YW_OP_IME_KEY_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 78u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 77u);
    (void)dm_tlv_put_u8(&stWr, YW_T_FOCUS_GAIN, 0u);
    (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, 0u);
    send_req(pstC->u64DropConn, YW_OP_IME_FOCUS_CHANGED, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 79u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 0u);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_KEY, YW_MODK_LSHIFT);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_ACTION, YW_MODA_TAP);
    (void)dm_tlv_put_u64(&stWr, YW_T_MONO_MS, 7100u);
    send_req(pstC->u64TrayConn, YW_OP_IME_MOD_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 80u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 88u);
    (void)dm_tlv_put_u32(&stWr, YW_T_KEYCODE, 'a');
    (void)dm_tlv_put_u32(&stWr, YW_T_MODS, 0u);
    (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, 0u);
    send_req(pstC->u64HealConn, YW_OP_IME_KEY_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 81u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 0u);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_KEY, YW_MODK_LSHIFT);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_ACTION, YW_MODA_TAP);
    (void)dm_tlv_put_u64(&stWr, YW_T_MONO_MS, 7200u);
    send_req(pstC->u64TrayConn, YW_OP_IME_MOD_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 82u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 88u);
    (void)dm_tlv_put_u32(&stWr, YW_T_KEYCODE, 'n');
    (void)dm_tlv_put_u32(&stWr, YW_T_MODS, 0u);
    (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, 0u);
    send_req(pstC->u64HealConn, YW_OP_IME_KEY_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 83u:
    /* P2-2: 跨会话焦点自愈（sid=88 残留预编辑 'n' -> sid=90 直发 'a'）须先清旧预编辑，避免拼出 'na' */
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 90u);
    (void)dm_tlv_put_u32(&stWr, YW_T_KEYCODE, 'a');
    (void)dm_tlv_put_u32(&stWr, YW_T_MODS, 0u);
    (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, 0u);
    send_req(pstC->u64DropConn, YW_OP_IME_KEY_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 84u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 88u);
    (void)dm_tlv_put_u8(&stWr, YW_T_FOCUS_GAIN, 1u);
    (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, 1u);
    send_req(pstC->u64HealConn, YW_OP_IME_FOCUS_CHANGED, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 85u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 88u);
    (void)dm_tlv_put_u32(&stWr, YW_T_KEYCODE, 'a');
    (void)dm_tlv_put_u32(&stWr, YW_T_MODS, 0u);
    (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, 0u);
    send_req(pstC->u64HealConn, YW_OP_IME_KEY_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 86u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 0u);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_KEY, YW_MODK_LSHIFT);
    (void)dm_tlv_put_u8(&stWr, YW_T_MOD_ACTION, YW_MODA_TAP);
    (void)dm_tlv_put_u64(&stWr, YW_T_MONO_MS, 7300u);
    send_req(pstC->u64TrayConn, YW_OP_IME_MOD_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 87u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 89u);
    (void)dm_tlv_put_u32(&stWr, YW_T_KEYCODE, 'a');
    (void)dm_tlv_put_u32(&stWr, YW_T_MODS, 0u);
    (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, 1u);
    send_req(pstC->u64HealConn, YW_OP_IME_KEY_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 88u:
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 1u);
    (void)dm_tlv_put_u8(&stWr, YW_T_FOCUS_GAIN, 1u);
    (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, 0u);
    send_req(pstC->u64ImeConn, YW_OP_IME_FOCUS_CHANGED, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_step_resp, pstC);
    break;
  case 89u:
    /* P1-3: 第 3/4 条客户端中途断连测试 */
    if (DM_CONN_ID_INVALID != pstC->u64HealConn)
    {
      dm_link_close(pstC->u64HealConn);
      pstC->u64HealConn = DM_CONN_ID_INVALID;
    }
    if (DM_CONN_ID_INVALID != pstC->u64DropConn)
    {
      uint32 u32K = 0u;
      for (u32K = 0u; u32K < 4u; u32K++)
      {
        dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
        (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 99u);
        (void)dm_tlv_put_u32(&stWr, YW_T_KEYCODE, 'a');
        (void)dm_tlv_put_u32(&stWr, YW_T_MODS, 0u);
        send_req(pstC->u64DropConn, YW_OP_IME_KEY_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
                 on_drop_resp, pstC);
      }
      dm_link_close(pstC->u64DropConn);
      pstC->u64DropConn = DM_CONN_ID_INVALID;
    }

    t_check("ipc: broadcast LANG_CHANGED received", pstC->u32LangNotifyCnt >= 2u);
    t_check("ipc: broadcast CONFIG_CHANGED received", pstC->u32CfgNotifyCnt >= 1u);
    t_check("ipc: broadcast DICT_MODE_CHANGED received", pstC->u32DictNotifyCnt >= 1u);
    t_check("ipc: broadcast HOTWORD_CHANGED received", pstC->u32HotwordNotifyCnt >= 1u);

    /* 启动 TC-L1-11：后台 256KB SHA-256 满载 + 主线程 1000 次按键经专用单消费线程 */
    pstC->stBg.iStop = 0;
    pstC->stBg.u32Hashes = 0u;
    (void)dm_thread_create(&pstC->stBg.stTid, yw__bg_sha256_worker, &pstC->stBg);
    pstC->u32StressIdx = 0u;
    pstC->u32StressOk = 0u;
    dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
    (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 1u);
    (void)dm_tlv_put_u32(&stWr, YW_T_KEYCODE, 'n');
    (void)dm_tlv_put_u32(&stWr, YW_T_MODS, 0u);
    pstC->u64KeyStartNs = dm_hrtime();
    send_req(pstC->u64ImeConn, YW_OP_IME_KEY_EVENT, 0u, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             on_stress_resp, pstC);
    break;
  default:
    break;
  }
}

static void on_conn_ev(dm_link_conn_ev_et eEv, dm_conn_id_t u64ConnID, int iErr, void *pvUser)
{
  yw_ipc_ctx_st *pstC = (yw_ipc_ctx_st *)pvUser;
  (void)iErr;
  if (DM_LINK_EV_CLOSE == eEv)
  {
    yw_daemon_on_conn_close(pstC->pstDaemon, u64ConnID);
    return;
  }
  if (DM_LINK_EV_OPEN != eEv)
  {
    return;
  }
  /* 只识别本测试主动 dial 出的客户端连接（带自定义 tag 指针） */
  void *pvTag = dm_link_conn_user_get(u64ConnID);
  if (pvTag == (void *)1)
  {
    pstC->u64ImeConn = u64ConnID;
    (void)dm_link_conn_user_set(u64ConnID, pstC);
    t_check("ipc: dial TRAY_PANEL",
            DM_SUCCESS == dm_link_dial(DM_LINK_PROTO_IPC, pstC->pcIpcPath, 0u, (void *)2));
  }
  else if (pvTag == (void *)2)
  {
    pstC->u64TrayConn = u64ConnID;
    (void)dm_link_conn_user_set(u64ConnID, pstC);
    t_check("ipc: dial DROP_CLIENT",
            DM_SUCCESS == dm_link_dial(DM_LINK_PROTO_IPC, pstC->pcIpcPath, 0u, (void *)3));
  }
  else if (pvTag == (void *)3)
  {
    pstC->u64DropConn = u64ConnID;
    (void)dm_link_conn_user_set(u64ConnID, pstC);
    t_check("ipc: dial HEAL_CLIENT",
            DM_SUCCESS == dm_link_dial(DM_LINK_PROTO_IPC, pstC->pcIpcPath, 0u, (void *)4));
  }
  else if (pvTag == (void *)4)
  {
    pstC->u64HealConn = u64ConnID;
    (void)dm_link_conn_user_set(u64ConnID, pstC);
  }
  if ((DM_CONN_ID_INVALID != pstC->u64ImeConn) && (DM_CONN_ID_INVALID != pstC->u64TrayConn) &&
      (DM_CONN_ID_INVALID != pstC->u64DropConn) && (DM_CONN_ID_INVALID != pstC->u64HealConn) &&
      (DM_FALSE == pstC->bStarted))
  {
    pstC->bStarted = DM_TRUE;
    step_next(pstC);
  }
}

int main(int argc, char **argv)
{
  const char *pcSharedDir = (argc >= 2) ? argv[1] : NULL;
  const char *pcWorkDir = (argc >= 3) ? argv[2] : NULL;
  char acIpcPath[256];
  yw_daemon_opt_st stOpt;
  yw_ipc_ctx_st stCtx;
  dm_mem_tag_stat_st stS;
  int iRc = 0;

  if ((NULL == pcSharedDir) || (NULL == pcWorkDir))
  {
    fprintf(stderr, "usage: %s <shared_rime_dir> <temp_work_dir>\n", argv[0]);
    return 2;
  }

  memset(&stCtx, 0, sizeof(stCtx));
  (void)dm_fs_rm_rf(pcWorkDir);
#if defined(_WIN32)
  (void)snprintf(acIpcPath, sizeof(acIpcPath), "\\\\.\\pipe\\yiwei_w1b_%d", (int)dm_os_getpid());
#else
  (void)snprintf(acIpcPath, sizeof(acIpcPath), "%s/yiwei_w1b.sock", pcWorkDir);
#endif
  stCtx.pcIpcPath = acIpcPath;
  stCtx.pcWorkDir = pcWorkDir;
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pcDataDir = pcWorkDir;
  stOpt.pcIpcPath = acIpcPath;
  stOpt.pcRimeSharedDir = pcSharedDir;
  stOpt.bInstallSignals = DM_FALSE;
  stOpt.bUseAppContainerAcl = DM_FALSE;

  iRc = yw_daemon_start(&stOpt, &stCtx.pstDaemon);
  t_check("ipc: yw_daemon_start", DM_SUCCESS == iRc);
  if (DM_SUCCESS != iRc)
  {
    return 1;
  }

  dm_link_conn_cb_set(on_conn_ev, &stCtx);
  (void)dm_link_notify_register(YW_TOPIC_IME_LANG_CHANGED, on_notify_lang_cb, NULL, NULL);
  (void)dm_link_notify_register(YW_TOPIC_CONFIG_CHANGED, on_notify_cfg_cb, NULL, NULL);
  (void)dm_link_notify_register(YW_TOPIC_DICT_MODE_CHANGED, on_notify_dict_cb, NULL, NULL);
  (void)dm_link_notify_register(YW_TOPIC_HOTWORD_CHANGED, on_notify_hotword_cb, NULL, NULL);

#if defined(_WIN32)
  dm_sleep(25u);
#endif
  t_check("ipc: dial IME_SHELL",
          DM_SUCCESS == dm_link_dial(DM_LINK_PROTO_IPC, acIpcPath, 0u, (void *)1));

  iRc = yw_daemon_run(stCtx.pstDaemon);
  t_check("ipc: yw_daemon_run exit 0", 0 == iRc);
  yw_daemon_destroy(stCtx.pstDaemon);

  dm_mem_tag_stat(YW_MEM_TAG_IME_STATE, &stS);
  t_check("ipc: YW_MEM_TAG_IME_STATE == 0", 0u == stS.u64LiveBlocks);
  dm_mem_tag_stat(YW_MEM_TAG_HOTWORD, &stS);
  t_check("ipc: YW_MEM_TAG_HOTWORD == 0", 0u == stS.u64LiveBlocks);
  dm_mem_tag_stat(YW_MEM_TAG_DAEMON, &stS);
  t_check("ipc: YW_MEM_TAG_DAEMON == 0", 0u == stS.u64LiveBlocks);
  dm_mem_tag_stat(YW_MEM_TAG_RIME, &stS);
  t_check("ipc: YW_MEM_TAG_RIME == 0", 0u == stS.u64LiveBlocks);
  dm_mem_tag_stat(YW_MEM_TAG_FIX, &stS);
  t_check("ipc: YW_MEM_TAG_FIX == 0", 0u == stS.u64LiveBlocks);
  dm_mem_tag_stat(YW_MEM_TAG_RERANK, &stS);
  t_check("ipc: YW_MEM_TAG_RERANK == 0", 0u == stS.u64LiveBlocks);
  dm_mem_tag_stat(YW_MEM_TAG_CAND, &stS);
  t_check("ipc: YW_MEM_TAG_CAND == 0", 0u == stS.u64LiveBlocks);
  dm_mem_tag_stat(DM_MEM_TAG_SCENARIO, &stS);
  t_check("ipc: DM_MEM_TAG_SCENARIO == 0", 0u == stS.u64LiveBlocks);
  t_check("ipc: bad_free == 0", 0u == dm_mem_bad_free_count());

  printf("[test_w1b_ipc] passed=%d failed=%d\n", g_iPass, g_iFail);
  return (0 == g_iFail) ? 0 : 1;
}
