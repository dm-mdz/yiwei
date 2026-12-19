/**
 ******************************************************************************
 * @file    yw_sc_ime.c
 * @brief   IME 场景层实现（专用单消费线程、统一在途计数、零重入独立堆 async 与严格 TLV 校验）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.sc.ime"
#include "yw_sc_ime.h"
#include "yw_sc_util.h"
#include "../common/yw_str_util.h"
#include "../proto/yw_ipc_proto.h"
#include "../service/yw_cand_pipe.h"
#include "../service/yw_fix.h"
#include "../service/yw_rerank.h"
#include "../service/yw_rime_svc.h"
#include <dm.h>
#include <dm/link.h>
#include <dm/log.h>
#include <dm/mem.h>
#include <dm/tlv.h>

#include <stdio.h>  /* snprintf */
#include <string.h> /* memcpy / memset / strlen */

#define YW__IME_PATH_MAX 512u
#define YW__IME_RESP_BUF_MAX 8192u
#define YW__IME_CONN_ROLE_CAP 64u

typedef enum yw_ime_job_kind
{
  YW_IME_JOB_KEY = 1,
  YW_IME_JOB_SELECT = 2,
  YW_IME_JOB_COMMIT_RAW = 3,
  YW_IME_JOB_CLEAR = 4,
  YW_IME_JOB_SET_DICT = 5,
  YW_IME_JOB_SYNC = 6
} yw_ime_job_kind_et;

typedef struct yw_ime_job
{
  yw_ime_job_kind_et eKind;
  dm_conn_id_t u64ConnID;
  uint32 u32ReqID;
  uint32 u32Keycode;
  uint32 u32Mods;
  uint32 u32PageGen;
  uint8 u8CandIdx;
  yw_dict_kind_et eDictKind;
  /* 透传 MOD_EVENT / SET_LANG 触发 bCommitRawCode 时的回包上下文 */
  yw_mod_res_st stModRes;
  bool_t bReplyModRes;
  bool_t bReplySetLang;
  bool_t bFromGlobalMod;
  uint64 u64SessionID;
} yw_ime_job_st;

typedef struct yw_ime_done
{
  yw_ime_job_kind_et eKind;
  dm_conn_id_t u64ConnID;
  uint32 u32ReqID;
  int32 i32Status;
  bool_t bHasPreedit;
  bool_t bInMaint;
  bool_t bReplyModRes;
  bool_t bReplySetLang;
  bool_t bFromGlobalMod;
  uint64 u64SessionID;
  yw_mod_res_st stModRes;
  yw_cand_page_st stPage;
  char acRawCommit[YW_PINYIN_HARD_MAX + 1u];
} yw_ime_done_st;

typedef struct yw_ime_conn_role
{
  dm_conn_id_t u64ConnID;
  uint8 u8Role;
} yw_ime_conn_role_st;

struct yw_sc_ime
{
  char acSharedDir[YW__IME_PATH_MAX];
  char acUserDir[YW__IME_PATH_MAX];
  char acSchemaID[64];
  yw_cfg_st *pstCfg;
  yw_dict_meta_st *pstDictMeta;
  yw_ime_state_t *pstImeState;
  yw_ime_focus_cb pfOnFocus;
  yw_ime_key_cb pfOnKey;
  void *pvVoiceUser;

  /* 专用单消费者工作线程、统一锁保护的输入/输出有界环与独立堆分配 dm_async_st */
  dm_thread_t stWorker;
  dm_mutex_t stLock;
  dm_cond_t stCond;
  dm_async_st *pstRespAsync;

  yw_ime_job_st astInQ[YW_IME_QUEUE_CAP];
  uint32 u32InHead;
  uint32 u32InTail;
  uint32 u32InCnt;

  yw_ime_done_st astOutQ[YW_IME_QUEUE_CAP];
  uint32 u32OutHead;
  uint32 u32OutTail;
  uint32 u32OutCnt;

  /* 统一在途计数（入队++，主线程取走回包或无回包任务完成--），数学保证 astOutQ 永不溢出 */
  uint32 u32InFlight;

  uint8 u8LockInited;
  uint8 u8CondInited;
  uint8 u8ThreadStarted;
  uint8 u8Stop;
  uint8 u8WorkerReady;
  int iWorkerInitRc;

  /* 主线程镜像缓存（仅主线程读写） */
  bool_t bHasPreedit;
  bool_t bInMaint;
  bool_t bFocusedSecure;
  uint64 u64FocusedSession;
  dm_conn_id_t u64FocusedConn;
  yw_ime_conn_role_st astRoles[YW__IME_CONN_ROLE_CAP];
};

static yw_sc_ime_t *g_pstActiveIme = NULL;

static void yw__ime_on_async_close(dm_io dm_handle_st *pstHandle)
{
  dm_free_tag(pstHandle);
  return;
}

static void yw__ime_gc_dead_roles(dm_io yw_sc_ime_t *pstSc)
{
  uint32 u32I = 0u;

  for (u32I = 0u; u32I < YW__IME_CONN_ROLE_CAP; u32I++)
  {
    dm_conn_id_t u64Cid = pstSc->astRoles[u32I].u64ConnID;
    if (DM_CONN_ID_INVALID == u64Cid)
    {
      continue;
    }
    /* 使用保留未用 topic=0xFFFFu 退订探测连接是否已失效（对存活连接为无副作用 O(1) 扫描） */
    if (DM_LINK_ERR_STATE == dm_link_unsub(u64Cid, 0xFFFFu))
    {
      pstSc->astRoles[u32I].u64ConnID = DM_CONN_ID_INVALID;
      pstSc->astRoles[u32I].u8Role = 0u;
    }
  }
  return;
}

static void yw__ime_role_set(dm_io yw_sc_ime_t *pstSc, dm_in dm_conn_id_t u64ConnID,
                             dm_in uint8 u8Role)
{
  uint32 u32I = 0u;
  uint32 u32Free = YW__IME_CONN_ROLE_CAP;

  for (u32I = 0u; u32I < YW__IME_CONN_ROLE_CAP; u32I++)
  {
    if (pstSc->astRoles[u32I].u64ConnID == u64ConnID)
    {
      pstSc->astRoles[u32I].u8Role = u8Role;
      return;
    }
    if ((DM_CONN_ID_INVALID == pstSc->astRoles[u32I].u64ConnID) &&
        (YW__IME_CONN_ROLE_CAP == u32Free))
    {
      u32Free = u32I;
    }
  }
  if (YW__IME_CONN_ROLE_CAP == u32Free)
  {
    yw__ime_gc_dead_roles(pstSc);
    for (u32I = 0u; u32I < YW__IME_CONN_ROLE_CAP; u32I++)
    {
      if (DM_CONN_ID_INVALID == pstSc->astRoles[u32I].u64ConnID)
      {
        u32Free = u32I;
        break;
      }
    }
  }
  if (u32Free < YW__IME_CONN_ROLE_CAP)
  {
    pstSc->astRoles[u32Free].u64ConnID = u64ConnID;
    pstSc->astRoles[u32Free].u8Role = u8Role;
  }
  return;
}

static uint8 yw__ime_role_get(dm_in const yw_sc_ime_t *pstSc, dm_in dm_conn_id_t u64ConnID)
{
  uint32 u32I = 0u;

  for (u32I = 0u; u32I < YW__IME_CONN_ROLE_CAP; u32I++)
  {
    if (pstSc->astRoles[u32I].u64ConnID == u64ConnID)
    {
      return pstSc->astRoles[u32I].u8Role;
    }
  }
  return (uint8)YW_CLIENT_ROLE_IME_SHELL;
}

static void yw__ime_sub_shell_topics(dm_in const yw_sc_ime_t *pstSc, dm_in dm_conn_id_t u64ConnID)
{
  if ((uint8)YW_CLIENT_ROLE_IME_SHELL == yw__ime_role_get(pstSc, u64ConnID))
  {
    /* 幂等补订 IME_SHELL 语言/配置/语音广播，失焦绝不退订，仅断连由 dm_link 自动清理 */
    (void)dm_link_sub(u64ConnID, YW_TOPIC_IME_LANG_CHANGED);
    (void)dm_link_sub(u64ConnID, YW_TOPIC_CONFIG_CHANGED);
    (void)dm_link_sub(u64ConnID, YW_TOPIC_VOICE_STATE);
  }
  return;
}

static int yw__ime_enqueue(dm_io yw_sc_ime_t *pstSc, dm_in const yw_ime_job_st *pstJob)
{
  int iRc = DM_SUCCESS;

  dm_mutex_lock(&pstSc->stLock);
  if (0u != pstSc->u8Stop)
  {
    iRc = DM_LINK_ERR_STATE;
  }
  else if (pstSc->u32InFlight >= YW_IME_QUEUE_CAP)
  {
    iRc = DM_BUSY;
  }
  else
  {
    pstSc->astInQ[pstSc->u32InTail] = *pstJob;
    pstSc->u32InTail = (pstSc->u32InTail + 1u) % YW_IME_QUEUE_CAP;
    pstSc->u32InCnt++;
    pstSc->u32InFlight++;
    dm_cond_signal(&pstSc->stCond);
  }
  dm_mutex_unlock(&pstSc->stLock);
  return iRc;
}

static void yw__ime_complete_job(dm_io yw_sc_ime_t *pstSc, dm_in const yw_ime_done_st *pstDone)
{
  dm_async_st *pstAsync = NULL;

  dm_mutex_lock(&pstSc->stLock);
  if (DM_CONN_ID_INVALID == pstDone->u64ConnID)
  {
    if (pstSc->u32InFlight > 0u)
    {
      pstSc->u32InFlight--;
    }
    dm_mutex_unlock(&pstSc->stLock);
    return;
  }
  /* 统一在途上限保证 astOutQ 必有空槽，杜绝静默丢包 */
  pstSc->astOutQ[pstSc->u32OutTail] = *pstDone;
  pstSc->u32OutTail = (pstSc->u32OutTail + 1u) % YW_IME_QUEUE_CAP;
  pstSc->u32OutCnt++;
  pstAsync = pstSc->pstRespAsync;
  dm_mutex_unlock(&pstSc->stLock);

  if (NULL != pstAsync)
  {
    (void)dm_async_send(pstAsync);
  }
  return;
}

static void yw__ime_exec_job(dm_io yw_rime_svc_t *pstRime, dm_io yw_cand_pipe_t *pstPipe,
                             dm_in const yw_ime_job_st *pstJob, dm_out yw_ime_done_st *pstDone)
{
  memset(pstDone, 0, sizeof(*pstDone));
  pstDone->eKind = pstJob->eKind;
  pstDone->u64ConnID = pstJob->u64ConnID;
  pstDone->u32ReqID = pstJob->u32ReqID;
  pstDone->bReplyModRes = pstJob->bReplyModRes;
  pstDone->bReplySetLang = pstJob->bReplySetLang;
  pstDone->bFromGlobalMod = pstJob->bFromGlobalMod;
  pstDone->u64SessionID = pstJob->u64SessionID;
  pstDone->stModRes = pstJob->stModRes;

  switch (pstJob->eKind)
  {
  case YW_IME_JOB_KEY:
    pstDone->i32Status =
        yw_cand_pipe_on_key(pstPipe, pstJob->u32Keycode, pstJob->u32Mods, &pstDone->stPage);
    break;
  case YW_IME_JOB_SELECT:
    pstDone->i32Status =
        yw_cand_pipe_select(pstPipe, pstJob->u8CandIdx, pstJob->u32PageGen, &pstDone->stPage);
    break;
  case YW_IME_JOB_COMMIT_RAW:
    pstDone->i32Status = yw_cand_pipe_commit_raw_and_clear(pstPipe, pstDone->acRawCommit,
                                                           sizeof(pstDone->acRawCommit));
    break;
  case YW_IME_JOB_CLEAR:
    yw_cand_pipe_reset(pstPipe);
    pstDone->i32Status = DM_SUCCESS;
    break;
  case YW_IME_JOB_SET_DICT:
    yw_cand_pipe_set_dict_kind(pstPipe, pstJob->eDictKind);
    pstDone->i32Status = DM_SUCCESS;
    break;
  case YW_IME_JOB_SYNC:
    pstDone->i32Status = yw_rime_svc_sync(pstRime);
    break;
  default:
    pstDone->i32Status = DM_INVALID;
    break;
  }
  pstDone->bHasPreedit = yw_cand_pipe_has_preedit(pstPipe);
  pstDone->bInMaint = yw_rime_svc_in_maint(pstRime);
  return;
}

static void yw__ime_worker_entry(dm_io void *pvArg)
{
  yw_sc_ime_t *pstSc = (yw_sc_ime_t *)pvArg;
  yw_rime_opt_st stRimeOpt;
  yw_cand_pipe_opt_st stPipeOpt;
  yw_rime_svc_t *pstRime = NULL;
  yw_fix_ctx_t *pstFix = NULL;
  yw_rerank_ctx_t *pstRerank = NULL;
  yw_cand_pipe_t *pstPipe = NULL;
  char acFreqDict[YW__IME_PATH_MAX + 64u];
  int iRc = DM_SUCCESS;
  int iSubRc = DM_SUCCESS;

  memset(&stRimeOpt, 0, sizeof(stRimeOpt));
  stRimeOpt.pcSharedDataDir = pstSc->acSharedDir;
  stRimeOpt.pcUserDataDir = pstSc->acUserDir;
  stRimeOpt.pcSchemaID = pstSc->acSchemaID;

  iRc = yw_rime_svc_open(&stRimeOpt, &pstRime);
  if (DM_SUCCESS == iRc)
  {
    (void)snprintf(acFreqDict, sizeof(acFreqDict), "%s/yiwei.dict.yaml", pstSc->acSharedDir);
    iSubRc = yw_fix_create(acFreqDict, &pstFix);
    if (DM_SUCCESS != iSubRc)
    {
      (void)snprintf(acFreqDict, sizeof(acFreqDict), "%s/pinyin_simp.dict.yaml",
                     pstSc->acSharedDir);
      iSubRc = yw_fix_create(acFreqDict, &pstFix);
    }
    if (DM_SUCCESS != iSubRc)
    {
      DM_LOG_WARN("yw_fix_create failed (%d), typo correction degraded", iSubRc);
    }
    iSubRc = yw_rerank_create(acFreqDict, &pstRerank);
    if (DM_SUCCESS != iSubRc)
    {
      DM_LOG_WARN("yw_rerank_create failed (%d), sentence rerank degraded", iSubRc);
    }
    memset(&stPipeOpt, 0, sizeof(stPipeOpt));
    stPipeOpt.pstRime = pstRime;
    stPipeOpt.pstFix = pstFix;
    stPipeOpt.pstRerank = pstRerank;
    stPipeOpt.eDictKind =
        (NULL != pstSc->pstDictMeta) ? pstSc->pstDictMeta->eKind : YW_DICT_COMPACT;
    iRc = yw_cand_pipe_create(&stPipeOpt, &pstPipe);
  }

  dm_mutex_lock(&pstSc->stLock);
  pstSc->iWorkerInitRc = iRc;
  pstSc->u8WorkerReady = 1u;
  dm_cond_broadcast(&pstSc->stCond);
  dm_mutex_unlock(&pstSc->stLock);

  if (DM_SUCCESS != iRc)
  {
    yw_cand_pipe_destroy(pstPipe);
    yw_rerank_destroy(pstRerank);
    yw_fix_destroy(pstFix);
    yw_rime_svc_close(pstRime);
    return;
  }

  for (;;)
  {
    yw_ime_job_st stJob;
    yw_ime_done_st stDone;

    dm_mutex_lock(&pstSc->stLock);
    while ((0u == pstSc->u32InCnt) && (0u == pstSc->u8Stop))
    {
      dm_cond_wait(&pstSc->stCond, &pstSc->stLock);
    }
    if ((0u == pstSc->u32InCnt) && (0u != pstSc->u8Stop))
    {
      dm_mutex_unlock(&pstSc->stLock);
      break;
    }
    stJob = pstSc->astInQ[pstSc->u32InHead];
    pstSc->u32InHead = (pstSc->u32InHead + 1u) % YW_IME_QUEUE_CAP;
    pstSc->u32InCnt--;
    dm_mutex_unlock(&pstSc->stLock);

    yw__ime_exec_job(pstRime, pstPipe, &stJob, &stDone);
    yw__ime_complete_job(pstSc, &stDone);
  }

  (void)yw_rime_svc_sync(pstRime);
  yw_cand_pipe_destroy(pstPipe);
  yw_rerank_destroy(pstRerank);
  yw_fix_destroy(pstFix);
  yw_rime_svc_close(pstRime);
  return;
}

static void yw__ime_publish_lang_ex(dm_in yw_lang_et eLang, dm_in uint64 u64Seq,
                                    dm_in bool_t bShowCapsule, dm_in uint64 u64SessionID,
                                    dm_in const char *pcCommit, dm_in bool_t bCandClear)
{
  uint8 au8Buf[512];
  dm_tlv_wr_st stWr;

  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u64(&stWr, YW_T_STATE_SEQ, u64Seq);
  (void)dm_tlv_put_u8(&stWr, YW_T_LANG, (uint8)eLang);
  (void)dm_tlv_put_u8(&stWr, YW_T_SHOW_CAPSULE, (DM_TRUE == bShowCapsule) ? 1u : 0u);
  (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, u64SessionID);
  if ((NULL != pcCommit) && ('\0' != pcCommit[0]))
  {
    (void)dm_tlv_put_str(&stWr, YW_T_COMMIT_TEXT, pcCommit);
  }
  if (DM_TRUE == bCandClear)
  {
    (void)dm_tlv_put_u8(&stWr, YW_T_CAND_CLEAR, 1u);
  }
  if (dm_tlv_wr_ok(&stWr))
  {
    (void)dm_link_publish(YW_TOPIC_IME_LANG_CHANGED, au8Buf, (uint32)dm_tlv_wr_len(&stWr));
  }
  return;
}

static void yw__ime_publish_lang(dm_in yw_lang_et eLang, dm_in uint64 u64Seq,
                                 dm_in bool_t bShowCapsule, dm_in uint64 u64SessionID)
{
  yw__ime_publish_lang_ex(eLang, u64Seq, bShowCapsule, u64SessionID, NULL, DM_FALSE);
  return;
}

static void yw__ime_send_page_resp(dm_in const yw_sc_ime_t *pstSc,
                                   dm_in const yw_ime_done_st *pstDone)
{
  uint8 au8Buf[YW__IME_RESP_BUF_MAX];
  dm_tlv_wr_st stWr;
  uint8 u8I = 0u;

  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  if (DM_TRUE == pstDone->bReplySetLang)
  {
    (void)dm_tlv_put_u64(&stWr, YW_T_STATE_SEQ, pstDone->stModRes.u64StateSeq);
    (void)dm_tlv_put_u8(&stWr, YW_T_LANG, (uint8)pstDone->stModRes.eNewLang);
    if ('\0' != pstDone->acRawCommit[0])
    {
      (void)dm_tlv_put_str(&stWr, YW_T_COMMIT_TEXT, pstDone->acRawCommit);
    }
    yw_sc_reply_tlv(pstDone->u64ConnID, pstDone->u32ReqID, pstDone->i32Status, &stWr);
    return;
  }
  if (DM_TRUE == pstDone->bReplyModRes)
  {
    (void)dm_tlv_put_u8(&stWr, YW_T_LANG, (uint8)pstDone->stModRes.eNewLang);
    (void)dm_tlv_put_u64(&stWr, YW_T_STATE_SEQ, pstDone->stModRes.u64StateSeq);
    (void)dm_tlv_put_u8(&stWr, YW_T_SHOW_CAPSULE,
                        (DM_TRUE == pstDone->stModRes.bShowCapsule) ? 1u : 0u);
    if ('\0' != pstDone->acRawCommit[0])
    {
      (void)dm_tlv_put_str(&stWr, YW_T_COMMIT_TEXT, pstDone->acRawCommit);
    }
    (void)dm_tlv_put_u8(&stWr, YW_T_CAND_CLEAR, 1u);
    yw_sc_reply_tlv(pstDone->u64ConnID, pstDone->u32ReqID, pstDone->i32Status, &stWr);
    if (DM_TRUE == pstDone->bFromGlobalMod)
    {
      if ((DM_TRUE == pstDone->stModRes.bLangChanged) || ('\0' != pstDone->acRawCommit[0]))
      {
        yw__ime_publish_lang_ex(pstDone->stModRes.eNewLang, pstDone->stModRes.u64StateSeq,
                                pstDone->stModRes.bShowCapsule, pstDone->u64SessionID,
                                pstDone->acRawCommit, DM_TRUE);
      }
    }
    else if (DM_TRUE == pstDone->stModRes.bLangChanged)
    {
      yw__ime_publish_lang(pstDone->stModRes.eNewLang, pstDone->stModRes.u64StateSeq,
                           pstDone->stModRes.bShowCapsule, pstDone->u64SessionID);
    }
    return;
  }

  if ((DM_SUCCESS != pstDone->i32Status) && (YW_ERR_PINYIN_LIMIT != pstDone->i32Status))
  {
    (void)dm_link_response(pstDone->u64ConnID, pstDone->u32ReqID, pstDone->i32Status, NULL, 0u);
    return;
  }

  (void)dm_tlv_put_u8(&stWr, YW_T_HANDLED, (DM_TRUE == pstDone->stPage.bHandled) ? 1u : 0u);
  (void)dm_tlv_put_u8(&stWr, YW_T_LANG, (uint8)yw_ime_state_lang_get(pstSc->pstImeState, NULL));
  if ('\0' != pstDone->stPage.acCommit[0])
  {
    (void)dm_tlv_put_str(&stWr, YW_T_COMMIT_TEXT, pstDone->stPage.acCommit);
  }
  if ('\0' != pstDone->stPage.acPreedit[0])
  {
    (void)dm_tlv_put_str(&stWr, YW_T_PREEDIT, pstDone->stPage.acPreedit);
  }
  (void)dm_tlv_put_u8(&stWr, YW_T_CAND_CLEAR, (DM_TRUE == pstDone->stPage.bClearCand) ? 1u : 0u);
  (void)dm_tlv_put_u32(&stWr, YW_T_PAGE_GEN, pstDone->stPage.u32PageGen);
  (void)dm_tlv_put_u8(&stWr, YW_T_FOCUS_IDX, pstDone->stPage.u8FocusIdx);
  for (u8I = 0u; u8I < pstDone->stPage.u8Count; u8I++)
  {
    (void)dm_tlv_put_str(&stWr, YW_T_CAND_TEXT, pstDone->stPage.astItems[u8I].acText);
    (void)dm_tlv_put_u8(&stWr, YW_T_CAND_KIND, (uint8)pstDone->stPage.astItems[u8I].eKind);
  }
  yw_sc_reply_tlv(pstDone->u64ConnID, pstDone->u32ReqID, pstDone->i32Status, &stWr);
  return;
}

static void yw__ime_drain_outq(dm_io yw_sc_ime_t *pstSc, dm_in bool_t bSendResponses)
{
  for (;;)
  {
    yw_ime_done_st stDone;
    bool_t bHave = DM_FALSE;

    memset(&stDone, 0, sizeof(stDone));

    dm_mutex_lock(&pstSc->stLock);
    if (pstSc->u32OutCnt > 0u)
    {
      stDone = pstSc->astOutQ[pstSc->u32OutHead];
      pstSc->u32OutHead = (pstSc->u32OutHead + 1u) % YW_IME_QUEUE_CAP;
      pstSc->u32OutCnt--;
      if (pstSc->u32InFlight > 0u)
      {
        pstSc->u32InFlight--;
      }
      bHave = DM_TRUE;
    }
    dm_mutex_unlock(&pstSc->stLock);
    if (DM_FALSE == bHave)
    {
      break;
    }
    pstSc->bHasPreedit = stDone.bHasPreedit;
    pstSc->bInMaint = stDone.bInMaint;
    if (DM_TRUE == bSendResponses)
    {
      yw__ime_send_page_resp(pstSc, &stDone);
    }
  }
  return;
}

static void yw__ime_on_resp_async(dm_io dm_async_st *pstAsync)
{
  yw_sc_ime_t *pstSc = (yw_sc_ime_t *)pstAsync->data;

  if (NULL == pstSc)
  {
    return;
  }
  yw__ime_drain_outq(pstSc, DM_TRUE);
  return;
}

static int yw__ime_parse_key_req(dm_in const dm_link_msg_st *pstMsg, dm_out uint64 *pu64Sid,
                                 dm_out uint32 *pu32Key, dm_out uint32 *pu32Mods,
                                 dm_out uint8 *pu8Flags)
{
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  bool_t bHasKey = DM_FALSE;
  uint8 u8Tmp = 0u;
  int iNext = 0;

  *pu64Sid = 0u;
  *pu32Key = 0u;
  *pu32Mods = 0u;
  *pu8Flags = 0u;

  dm_tlv_rd_init(&stRd, pstMsg->pu8Data, (size_t)pstMsg->u32Len);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    if (YW_T_SESSION_ID == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u64(&stItem, pu64Sid))
      {
        return DM_INVALID;
      }
    }
    else if (YW_T_KEYCODE == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u32(&stItem, pu32Key))
      {
        return DM_INVALID;
      }
      bHasKey = DM_TRUE;
    }
    else if (YW_T_MODS == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u32(&stItem, pu32Mods))
      {
        return DM_INVALID;
      }
    }
    else if (YW_T_IS_UP == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u8(&stItem, &u8Tmp))
      {
        return DM_INVALID;
      }
      if (0u != u8Tmp)
      {
        *pu8Flags |= 1u;
      }
    }
    else if (YW_T_SECURE_FIELD == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u8(&stItem, &u8Tmp))
      {
        return DM_INVALID;
      }
      if (0u != u8Tmp)
      {
        *pu8Flags |= 2u;
      }
    }
  }
  if ((iNext < 0) || (DM_FALSE == bHasKey))
  {
    return DM_INVALID;
  }
  return DM_SUCCESS;
}

static int yw__ime_on_key_event(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_ime_t *pstSc = g_pstActiveIme;
  uint64 u64Sid = 0u;
  uint32 u32Key = 0u;
  uint32 u32Mods = 0u;
  uint8 u8Flags = 0u;
  uint8 au8Resp[64];
  dm_tlv_wr_st stWr;
  yw_ime_job_st stJob;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSc) || (NULL == pstMsg))
  {
    return DM_INVALID;
  }
  if (DM_SUCCESS != yw__ime_parse_key_req(pstMsg, &u64Sid, &u32Key, &u32Mods, &u8Flags))
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }

  dm_tlv_wr_init(&stWr, au8Resp, sizeof(au8Resp));
  if (0u != (u8Flags & 1u))
  {
    (void)dm_tlv_put_u8(&stWr, YW_T_HANDLED, 0u);
    (void)dm_tlv_put_u8(&stWr, YW_T_LANG, (uint8)yw_ime_state_lang_get(pstSc->pstImeState, NULL));
    yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, DM_SUCCESS, &stWr);
    return DM_SUCCESS;
  }

  iRc = yw_ime_state_check_input_allowed(pstSc->pstImeState, u64Sid,
                                         (0u != (u8Flags & 2u)) ? DM_TRUE : DM_FALSE);
  if (DM_SUCCESS != iRc)
  {
    (void)dm_tlv_put_u8(&stWr, YW_T_HANDLED, 0u);
    yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, iRc, &stWr);
    return DM_SUCCESS;
  }

  /* 正常非密码框按键到达且服务端焦点失步时自愈焦点与广播订阅，不破坏密码框安全不变量 */
  if ((0u != u64Sid) && (0u == (u8Flags & 2u)) &&
      ((0u == pstSc->u64FocusedSession) || (pstSc->u64FocusedSession != u64Sid) ||
       (pstSc->u64FocusedConn != pstMsg->u64ConnID)))
  {
    if ((0u != pstSc->u64FocusedSession) && (pstSc->u64FocusedSession != u64Sid) &&
        (DM_TRUE == pstSc->bHasPreedit))
    {
      memset(&stJob, 0, sizeof(stJob));
      stJob.eKind = YW_IME_JOB_CLEAR;
      (void)yw__ime_enqueue(pstSc, &stJob);
      pstSc->bHasPreedit = DM_FALSE;
    }
    pstSc->u64FocusedSession = u64Sid;
    pstSc->u64FocusedConn = pstMsg->u64ConnID;
    pstSc->bFocusedSecure = DM_FALSE;
    (void)yw_ime_state_set_focus(pstSc->pstImeState, u64Sid, DM_FALSE);
    if (NULL != pstSc->pfOnFocus)
    {
      pstSc->pfOnFocus(u64Sid, DM_TRUE, DM_FALSE, pstSc->pvVoiceUser);
    }
    yw__ime_sub_shell_topics(pstSc, pstMsg->u64ConnID);
  }

  yw_ime_state_on_any_key(pstSc->pstImeState, u32Mods);
  if (NULL != pstSc->pfOnKey)
  {
    pstSc->pfOnKey(u64Sid, pstSc->pvVoiceUser);
  }
  {
    yw_lang_et eCurLang = yw_ime_state_lang_get(pstSc->pstImeState, NULL);
    if (YW_LANG_EN == eCurLang)
    {
      (void)dm_tlv_put_u8(&stWr, YW_T_HANDLED, 0u);
      (void)dm_tlv_put_u8(&stWr, YW_T_LANG, (uint8)eCurLang);
      yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, DM_SUCCESS, &stWr);
      return DM_SUCCESS;
    }

    if (DM_TRUE == yw_ime_state_combo_clears_preedit(u32Mods, pstSc->bHasPreedit))
    {
      memset(&stJob, 0, sizeof(stJob));
      stJob.eKind = YW_IME_JOB_CLEAR;
      (void)yw__ime_enqueue(pstSc, &stJob);
      pstSc->bHasPreedit = DM_FALSE;
      (void)dm_tlv_put_u8(&stWr, YW_T_HANDLED, 0u);
      (void)dm_tlv_put_u8(&stWr, YW_T_CAND_CLEAR, 1u);
      (void)dm_tlv_put_u8(&stWr, YW_T_LANG, (uint8)eCurLang);
      yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, DM_SUCCESS, &stWr);
      return DM_SUCCESS;
    }
  }

  memset(&stJob, 0, sizeof(stJob));
  stJob.eKind = YW_IME_JOB_KEY;
  stJob.u64ConnID = pstMsg->u64ConnID;
  stJob.u32ReqID = pstMsg->u32Seq;
  stJob.u32Keycode = u32Key;
  stJob.u32Mods = u32Mods;
  iRc = yw__ime_enqueue(pstSc, &stJob);
  if (DM_SUCCESS != iRc)
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, iRc, NULL, 0u);
  }
  return DM_SUCCESS;
}

static int yw__ime_on_mod_event(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_ime_t *pstSc = g_pstActiveIme;
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  yw_mod_ev_st stEv;
  yw_mod_res_st stRes;
  uint8 u8Val = 0u;
  uint8 u8SeenMask = 0u;
  uint8 au8Resp[128];
  dm_tlv_wr_st stWr;
  int iNext = 0;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSc) || (NULL == pstMsg))
  {
    return DM_INVALID;
  }
  memset(&stEv, 0, sizeof(stEv));
  stEv.bHasPreedit = pstSc->bHasPreedit;

  dm_tlv_rd_init(&stRd, pstMsg->pu8Data, (size_t)pstMsg->u32Len);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    if (YW_T_SESSION_ID == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u64(&stItem, &stEv.u64SessionID))
      {
        iNext = -1;
        break;
      }
    }
    else if (YW_T_MOD_KEY == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u8(&stItem, &u8Val))
      {
        iNext = -1;
        break;
      }
      stEv.eKey = (yw_mod_key_et)u8Val;
      u8SeenMask |= 1u;
    }
    else if (YW_T_MOD_ACTION == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u8(&stItem, &u8Val))
      {
        iNext = -1;
        break;
      }
      stEv.eAct = (yw_mod_act_et)u8Val;
      u8SeenMask |= 2u;
    }
    else if (YW_T_MONO_MS == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u64(&stItem, &stEv.u64MonoMs))
      {
        iNext = -1;
        break;
      }
    }
  }
  if ((iNext < 0) || (3u != u8SeenMask))
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }
  {
    bool_t bFromGlobal = (0u == stEv.u64SessionID) ? DM_TRUE : DM_FALSE;
    if (DM_TRUE == bFromGlobal)
    {
      if ((0u == pstSc->u64FocusedSession) || (DM_TRUE == pstSc->bFocusedSecure))
      {
        uint64 u64Seq = 0u;
        yw_lang_et eCur = yw_ime_state_lang_get(pstSc->pstImeState, &u64Seq);
        dm_tlv_wr_init(&stWr, au8Resp, sizeof(au8Resp));
        (void)dm_tlv_put_u8(&stWr, YW_T_LANG, (uint8)eCur);
        (void)dm_tlv_put_u64(&stWr, YW_T_STATE_SEQ, u64Seq);
        (void)dm_tlv_put_u8(&stWr, YW_T_SHOW_CAPSULE, 0u);
        yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, DM_SUCCESS, &stWr);
        return DM_SUCCESS;
      }
      stEv.u64SessionID = pstSc->u64FocusedSession;
    }

    iRc = yw_ime_state_on_mod(pstSc->pstImeState, &stEv, &stRes);
    if (DM_SUCCESS != iRc)
    {
      (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, iRc, NULL, 0u);
      return DM_SUCCESS;
    }
    if (DM_TRUE == stRes.bCommitRawCode)
    {
      yw_ime_job_st stJob;
      memset(&stJob, 0, sizeof(stJob));
      stJob.eKind = YW_IME_JOB_COMMIT_RAW;
      stJob.u64ConnID = pstMsg->u64ConnID;
      stJob.u32ReqID = pstMsg->u32Seq;
      stJob.u64SessionID = stEv.u64SessionID;
      stJob.bReplyModRes = DM_TRUE;
      stJob.bFromGlobalMod = bFromGlobal;
      stJob.stModRes = stRes;
      iRc = yw__ime_enqueue(pstSc, &stJob);
      if (DM_SUCCESS != iRc)
      {
        (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, iRc, NULL, 0u);
      }
      return DM_SUCCESS;
    }
    if (DM_TRUE == stRes.bLangChanged)
    {
      yw__ime_publish_lang(stRes.eNewLang, stRes.u64StateSeq, stRes.bShowCapsule, stEv.u64SessionID);
    }
  }

  dm_tlv_wr_init(&stWr, au8Resp, sizeof(au8Resp));
  (void)dm_tlv_put_u8(&stWr, YW_T_LANG, (uint8)stRes.eNewLang);
  (void)dm_tlv_put_u64(&stWr, YW_T_STATE_SEQ, stRes.u64StateSeq);
  (void)dm_tlv_put_u8(&stWr, YW_T_SHOW_CAPSULE, (DM_TRUE == stRes.bShowCapsule) ? 1u : 0u);
  yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, DM_SUCCESS, &stWr);
  return DM_SUCCESS;
}

static int yw__ime_on_select_cand(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_ime_t *pstSc = g_pstActiveIme;
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  yw_ime_job_st stJob;
  uint8 u8SeenMask = 0u;
  int iNext = 0;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSc) || (NULL == pstMsg))
  {
    return DM_INVALID;
  }
  memset(&stJob, 0, sizeof(stJob));
  stJob.eKind = YW_IME_JOB_SELECT;
  stJob.u64ConnID = pstMsg->u64ConnID;
  stJob.u32ReqID = pstMsg->u32Seq;

  dm_tlv_rd_init(&stRd, pstMsg->pu8Data, (size_t)pstMsg->u32Len);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    if (YW_T_CAND_IDX == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u8(&stItem, &stJob.u8CandIdx))
      {
        iNext = -1;
        break;
      }
      u8SeenMask |= 1u;
    }
    else if (YW_T_PAGE_GEN == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u32(&stItem, &stJob.u32PageGen))
      {
        iNext = -1;
        break;
      }
      u8SeenMask |= 2u;
    }
    else if (YW_T_SESSION_ID == stItem.u16Tag)
    {
      uint64 u64Tmp = 0u;
      if (1 != dm_tlv_as_u64(&stItem, &u64Tmp))
      {
        iNext = -1;
        break;
      }
    }
  }
  if ((iNext < 0) || (3u != u8SeenMask))
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }

  iRc = yw__ime_enqueue(pstSc, &stJob);
  if (DM_SUCCESS != iRc)
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, iRc, NULL, 0u);
  }
  return DM_SUCCESS;
}

static int yw__ime_on_focus_changed(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_ime_t *pstSc = g_pstActiveIme;
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  uint64 u64Sid = 0u;
  uint8 u8Gain = 0u;
  uint8 u8Secure = 0u;
  uint8 u8SeenMask = 0u;
  yw_ime_job_st stJob;
  uint8 au8Resp[64];
  dm_tlv_wr_st stWr;
  int iNext = 0;

  if ((NULL == pstSc) || (NULL == pstMsg))
  {
    return DM_INVALID;
  }
  dm_tlv_rd_init(&stRd, pstMsg->pu8Data, (size_t)pstMsg->u32Len);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    if (YW_T_SESSION_ID == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u64(&stItem, &u64Sid))
      {
        iNext = -1;
        break;
      }
      u8SeenMask |= 1u;
    }
    else if (YW_T_FOCUS_GAIN == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u8(&stItem, &u8Gain))
      {
        iNext = -1;
        break;
      }
      u8SeenMask |= 2u;
    }
    else if (YW_T_SECURE_FIELD == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u8(&stItem, &u8Secure))
      {
        iNext = -1;
        break;
      }
    }
  }
  if ((iNext < 0) || (3u != u8SeenMask))
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }

  if (0u == u8Gain)
  {
    /* 防多 IMK 控制器乱序 deactivateServer：旧会话迟到失焦严禁影响当前已获焦新会话 */
    if ((0u != pstSc->u64FocusedSession) && (u64Sid != pstSc->u64FocusedSession))
    {
      dm_tlv_wr_init(&stWr, au8Resp, sizeof(au8Resp));
      (void)dm_tlv_put_u8(&stWr, YW_T_CAND_CLEAR, 0u);
      (void)dm_tlv_put_u8(&stWr, YW_T_LANG, (uint8)yw_ime_state_lang_get(pstSc->pstImeState, NULL));
      yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, DM_SUCCESS, &stWr);
      return DM_SUCCESS;
    }
    pstSc->u64FocusedSession = 0u;
    pstSc->u64FocusedConn = DM_CONN_ID_INVALID;
    pstSc->bFocusedSecure = DM_FALSE;
  }
  else
  {
    pstSc->u64FocusedSession = u64Sid;
    pstSc->u64FocusedConn = pstMsg->u64ConnID;
    pstSc->bFocusedSecure = (0u != u8Secure) ? DM_TRUE : DM_FALSE;
  }

  (void)yw_ime_state_set_focus(pstSc->pstImeState, u64Sid, (0u != u8Secure) ? DM_TRUE : DM_FALSE);
  if (NULL != pstSc->pfOnFocus)
  {
    pstSc->pfOnFocus(u64Sid, (0u != u8Gain) ? DM_TRUE : DM_FALSE,
                     (0u != u8Secure) ? DM_TRUE : DM_FALSE, pstSc->pvVoiceUser);
  }
  if (0u != u8Gain)
  {
    yw__ime_sub_shell_topics(pstSc, pstMsg->u64ConnID);
  }

  memset(&stJob, 0, sizeof(stJob));
  stJob.eKind = YW_IME_JOB_CLEAR;
  (void)yw__ime_enqueue(pstSc, &stJob);
  pstSc->bHasPreedit = DM_FALSE;

  dm_tlv_wr_init(&stWr, au8Resp, sizeof(au8Resp));
  (void)dm_tlv_put_u8(&stWr, YW_T_CAND_CLEAR, 1u);
  (void)dm_tlv_put_u8(&stWr, YW_T_LANG, (uint8)yw_ime_state_lang_get(pstSc->pstImeState, NULL));
  yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, DM_SUCCESS, &stWr);
  return DM_SUCCESS;
}

static int yw__ime_on_set_lang(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_ime_t *pstSc = g_pstActiveIme;
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  uint64 u64Sid = 0u;
  uint8 u8Lang = 0u;
  uint8 u8ShowCap = 0u;
  bool_t bHasLang = DM_FALSE;
  yw_lang_et eOldLang = YW_LANG_ZH;
  uint64 u64Seq = 0u;
  uint8 au8Resp[64];
  dm_tlv_wr_st stWr;
  int iNext = 0;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSc) || (NULL == pstMsg))
  {
    return DM_INVALID;
  }
  dm_tlv_rd_init(&stRd, pstMsg->pu8Data, (size_t)pstMsg->u32Len);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    if (YW_T_SESSION_ID == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u64(&stItem, &u64Sid))
      {
        iNext = -1;
        break;
      }
    }
    else if (YW_T_LANG == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u8(&stItem, &u8Lang))
      {
        iNext = -1;
        break;
      }
      bHasLang = DM_TRUE;
    }
    else if (YW_T_SHOW_CAPSULE == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u8(&stItem, &u8ShowCap))
      {
        iNext = -1;
        break;
      }
    }
  }
  if ((iNext < 0) || (DM_FALSE == bHasLang))
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }

  eOldLang = yw_ime_state_lang_get(pstSc->pstImeState, NULL);
  iRc = yw_ime_state_set_lang(pstSc->pstImeState, (yw_lang_et)u8Lang, &u64Seq);
  if (DM_SUCCESS != iRc)
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, iRc, NULL, 0u);
    return DM_SUCCESS;
  }
  yw__ime_publish_lang((yw_lang_et)u8Lang, u64Seq, (0u != u8ShowCap) ? DM_TRUE : DM_FALSE, u64Sid);

  if ((YW_LANG_ZH == eOldLang) && ((uint8)YW_LANG_EN == u8Lang) && (DM_TRUE == pstSc->bHasPreedit))
  {
    yw_ime_job_st stJob;
    memset(&stJob, 0, sizeof(stJob));
    stJob.eKind = YW_IME_JOB_COMMIT_RAW;
    stJob.u64ConnID = pstMsg->u64ConnID;
    stJob.u32ReqID = pstMsg->u32Seq;
    stJob.bReplySetLang = DM_TRUE;
    stJob.stModRes.eNewLang = (yw_lang_et)u8Lang;
    stJob.stModRes.u64StateSeq = u64Seq;
    iRc = yw__ime_enqueue(pstSc, &stJob);
    if (DM_SUCCESS != iRc)
    {
      (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, iRc, NULL, 0u);
    }
    return DM_SUCCESS;
  }
  if ((uint8)YW_LANG_EN == u8Lang)
  {
    yw_ime_job_st stJob;
    memset(&stJob, 0, sizeof(stJob));
    stJob.eKind = YW_IME_JOB_CLEAR;
    (void)yw__ime_enqueue(pstSc, &stJob);
    pstSc->bHasPreedit = DM_FALSE;
  }

  dm_tlv_wr_init(&stWr, au8Resp, sizeof(au8Resp));
  (void)dm_tlv_put_u64(&stWr, YW_T_STATE_SEQ, u64Seq);
  (void)dm_tlv_put_u8(&stWr, YW_T_LANG, u8Lang);
  yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, DM_SUCCESS, &stWr);
  return DM_SUCCESS;
}

static int yw__ime_on_sync_snapshot(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_ime_t *pstSc = g_pstActiveIme;
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  uint8 u8Role = (uint8)YW_CLIENT_ROLE_IME_SHELL;
  uint8 u8Tmp = 0u;
  uint64 u64Tmp = 0u;
  uint64 u64Seq = 0u;
  yw_lang_et eLang = YW_LANG_ZH;
  uint8 au8Hk[12];
  uint8 au8Resp[2048];
  dm_tlv_wr_st stWr;
  int iNext = 0;

  if ((NULL == pstSc) || (NULL == pstMsg))
  {
    return DM_INVALID;
  }
  dm_tlv_rd_init(&stRd, pstMsg->pu8Data, (size_t)pstMsg->u32Len);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    if (YW_T_CLIENT_ROLE == stItem.u16Tag)
    {
      if ((1 != dm_tlv_as_u8(&stItem, &u8Role)) || (((uint8)YW_CLIENT_ROLE_IME_SHELL != u8Role) &&
                                                    ((uint8)YW_CLIENT_ROLE_TRAY_PANEL != u8Role)))
      {
        iNext = -1;
        break;
      }
    }
    else if (YW_T_CLIENT_OS == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u8(&stItem, &u8Tmp))
      {
        iNext = -1;
        break;
      }
    }
    else if (YW_T_SESSION_ID == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u64(&stItem, &u64Tmp))
      {
        iNext = -1;
        break;
      }
    }
  }
  if (iNext < 0)
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }

  yw__ime_role_set(pstSc, pstMsg->u64ConnID, u8Role);
  /* 按客户端角色精准订阅 Topic（IME_SHELL 握手即保底订阅 VOICE_STATE，防乱序失焦漏事件） */
  (void)dm_link_sub(pstMsg->u64ConnID, YW_TOPIC_IME_LANG_CHANGED);
  (void)dm_link_sub(pstMsg->u64ConnID, YW_TOPIC_CONFIG_CHANGED);
  (void)dm_link_sub(pstMsg->u64ConnID, YW_TOPIC_VOICE_STATE);
  if ((uint8)YW_CLIENT_ROLE_TRAY_PANEL == u8Role)
  {
    (void)dm_link_sub(pstMsg->u64ConnID, YW_TOPIC_DICT_MODE_CHANGED);
    (void)dm_link_sub(pstMsg->u64ConnID, YW_TOPIC_MODEL_PROGRESS);
    (void)dm_link_sub(pstMsg->u64ConnID, YW_TOPIC_MODEL_STATE);
    (void)dm_link_sub(pstMsg->u64ConnID, YW_TOPIC_HOTWORD_CHANGED);
    (void)dm_link_sub(pstMsg->u64ConnID, YW_TOPIC_UPDATER_STATE);
    (void)dm_link_sub(pstMsg->u64ConnID, YW_TOPIC_P2_STATE);
    (void)dm_link_sub(pstMsg->u64ConnID, YW_TOPIC_SHARE_EVENT);
    (void)dm_link_sub(pstMsg->u64ConnID, YW_TOPIC_SHARE_XFER);
    (void)dm_link_sub(pstMsg->u64ConnID, YW_TOPIC_CAPTURE_EVENT);
  }

  eLang = yw_ime_state_lang_get(pstSc->pstImeState, &u64Seq);
  dm_tlv_wr_init(&stWr, au8Resp, sizeof(au8Resp));
  (void)dm_tlv_put_u64(&stWr, YW_T_STATE_SEQ, u64Seq);
  (void)dm_tlv_put_u8(&stWr, YW_T_LANG, (uint8)eLang);
  if (NULL != pstSc->pstDictMeta)
  {
    (void)dm_tlv_put_u8(&stWr, YW_T_DICT_KIND, (uint8)pstSc->pstDictMeta->eKind);
    (void)dm_tlv_put_u32(&stWr, YW_T_VOCAB_APPROX, pstSc->pstDictMeta->u32VocabApprox);
  }
  (void)dm_tlv_put_u8(&stWr, YW_T_IN_MAINT, (DM_TRUE == pstSc->bInMaint) ? 1u : 0u);

  if (NULL != pstSc->pstCfg)
  {
    (void)dm_tlv_put_u32(&stWr, YW_T_CFG_VER, pstSc->pstCfg->u32Version);
    (void)dm_tlv_put_u8(&stWr, YW_T_VOICE_ENABLED,
                        (DM_TRUE == pstSc->pstCfg->bVoiceEnabled) ? 1u : 0u);
    if (DM_SUCCESS == yw_hotkey_encode(&pstSc->pstCfg->stVoiceHotkey, au8Hk))
    {
      (void)dm_tlv_put_bytes(&stWr, YW_T_HOTKEY_BLOB, au8Hk, 12u);
    }
    (void)dm_tlv_put_u16(&stWr, YW_T_IDLE_MIN, pstSc->pstCfg->u16IdleUnloadMin);
    (void)dm_tlv_put_str(&stWr, YW_T_MODEL_DIR, pstSc->pstCfg->acModelDir);
    (void)dm_tlv_put_u8(&stWr, YW_T_VOICE_LANG, pstSc->pstCfg->u8VoiceLang);
    (void)dm_tlv_put_str(&stWr, YW_T_VOICE_MIC_DEV, pstSc->pstCfg->acVoiceMicDevice);
    (void)dm_tlv_put_u8(&stWr, YW_T_VOICE_FLOAT_BTN,
                        (DM_TRUE == pstSc->pstCfg->bVoiceFloatBtn) ? 1u : 0u);
    (void)dm_tlv_put_str(&stWr, YW_T_ASR_MODEL, pstSc->pstCfg->acAsrModel);
  }

  yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, DM_SUCCESS, &stWr);
  return DM_SUCCESS;
}

int yw_sc_ime_create(dm_in const yw_sc_ime_opt_st *pstOpt, dm_out yw_sc_ime_t **ppstOut)
{
  yw_sc_ime_t *pstSc = NULL;
  int iRc = DM_SUCCESS;

  if ((NULL == pstOpt) || (NULL == ppstOut) || (NULL == pstOpt->pcRimeSharedDir) ||
      (NULL == pstOpt->pcRimeUserDir) || (NULL == pstOpt->pstImeState))
  {
    return DM_INVALID;
  }
  *ppstOut = NULL;

  pstSc = (yw_sc_ime_t *)dm_calloc_tag(1u, sizeof(yw_sc_ime_t), DM_MEM_TAG_SCENARIO);
  if (NULL == pstSc)
  {
    return DM_ALLOC;
  }
  yw_str_copy(pstSc->acSharedDir, sizeof(pstSc->acSharedDir), pstOpt->pcRimeSharedDir);
  yw_str_copy(pstSc->acUserDir, sizeof(pstSc->acUserDir), pstOpt->pcRimeUserDir);
  yw_str_copy(pstSc->acSchemaID, sizeof(pstSc->acSchemaID),
                   (NULL != pstOpt->pcSchemaID) ? pstOpt->pcSchemaID : "yiwei");
  pstSc->pstCfg = pstOpt->pstCfg;
  pstSc->pstDictMeta = pstOpt->pstDictMeta;
  pstSc->pstImeState = pstOpt->pstImeState;
  pstSc->pfOnFocus = pstOpt->pfOnFocus;
  pstSc->pfOnKey = pstOpt->pfOnKey;
  pstSc->pvVoiceUser = pstOpt->pvVoiceUser;

  if (DM_SUCCESS != dm_mutex_init(&pstSc->stLock))
  {
    iRc = DM_FAILD;
    goto cleanup;
  }
  pstSc->u8LockInited = 1u;
  if (DM_SUCCESS != dm_cond_init(&pstSc->stCond))
  {
    iRc = DM_FAILD;
    goto cleanup;
  }
  pstSc->u8CondInited = 1u;

  /* 独立堆分配 dm_async_st，关闭时经 close 回调释放，杜绝嵌套 dm_run 与 UAF */
  pstSc->pstRespAsync = (dm_async_st *)dm_calloc_tag(1u, sizeof(dm_async_st), YW_MEM_TAG_IME_STATE);
  if (NULL == pstSc->pstRespAsync)
  {
    iRc = DM_ALLOC;
    goto cleanup;
  }
  iRc = dm_async_init(dm_default_loop(), pstSc->pstRespAsync, yw__ime_on_resp_async);
  if (DM_SUCCESS != iRc)
  {
    dm_free_tag(pstSc->pstRespAsync);
    pstSc->pstRespAsync = NULL;
    goto cleanup;
  }
  pstSc->pstRespAsync->data = pstSc;

  iRc = dm_thread_create(&pstSc->stWorker, yw__ime_worker_entry, pstSc);
  if (DM_SUCCESS != iRc)
  {
    goto cleanup;
  }
  pstSc->u8ThreadStarted = 1u;

  dm_mutex_lock(&pstSc->stLock);
  while (0u == pstSc->u8WorkerReady)
  {
    dm_cond_wait(&pstSc->stCond, &pstSc->stLock);
  }
  iRc = pstSc->iWorkerInitRc;
  dm_mutex_unlock(&pstSc->stLock);

  if (DM_SUCCESS != iRc)
  {
    goto cleanup;
  }

  g_pstActiveIme = pstSc;
  (void)dm_link_request_register(YW_OP_IME_KEY_EVENT, yw__ime_on_key_event, NULL, NULL);
  (void)dm_link_request_register(YW_OP_IME_MOD_EVENT, yw__ime_on_mod_event, NULL, NULL);
  (void)dm_link_request_register(YW_OP_IME_SELECT_CAND, yw__ime_on_select_cand, NULL, NULL);
  (void)dm_link_request_register(YW_OP_IME_FOCUS_CHANGED, yw__ime_on_focus_changed, NULL, NULL);
  (void)dm_link_request_register(YW_OP_IME_SET_LANG, yw__ime_on_set_lang, NULL, NULL);
  (void)dm_link_request_register(YW_OP_IME_SYNC_SNAPSHOT, yw__ime_on_sync_snapshot, NULL, NULL);

  *ppstOut = pstSc;
  return DM_SUCCESS;

cleanup:
  yw_sc_ime_destroy(pstSc);
  return iRc;
}

void yw_sc_ime_destroy(dm_io yw_sc_ime_t *pstSc)
{
  dm_async_st *pstAsync = NULL;

  if (NULL == pstSc)
  {
    return;
  }
  if (g_pstActiveIme == pstSc)
  {
    g_pstActiveIme = NULL;
  }
  if (0u != pstSc->u8ThreadStarted)
  {
    dm_mutex_lock(&pstSc->stLock);
    pstSc->u8Stop = 1u;
    dm_cond_broadcast(&pstSc->stCond);
    dm_mutex_unlock(&pstSc->stLock);
    (void)dm_thread_join(&pstSc->stWorker);
    pstSc->u8ThreadStarted = 0u;
    /* 线程退出后同步排空残留回包（此时尚未 dm_link_fini，且不嵌套 dm_run） */
    yw__ime_drain_outq(pstSc, DM_TRUE);
  }
  if (NULL != pstSc->pstRespAsync)
  {
    pstAsync = pstSc->pstRespAsync;
    pstSc->pstRespAsync = NULL;
    pstAsync->data = NULL;
    if (!dm_is_closing((dm_handle_st *)pstAsync))
    {
      dm_close((dm_handle_st *)pstAsync, yw__ime_on_async_close);
    }
  }
  if (0u != pstSc->u8CondInited)
  {
    dm_cond_destroy(&pstSc->stCond);
    pstSc->u8CondInited = 0u;
  }
  if (0u != pstSc->u8LockInited)
  {
    dm_mutex_destroy(&pstSc->stLock);
    pstSc->u8LockInited = 0u;
  }
  dm_free_tag(pstSc);
  return;
}

int yw_sc_ime_notify_dict_kind(dm_io yw_sc_ime_t *pstSc, dm_in yw_dict_kind_et eKind)
{
  yw_ime_job_st stJob;

  if (NULL == pstSc)
  {
    return DM_INVALID;
  }
  memset(&stJob, 0, sizeof(stJob));
  stJob.eKind = YW_IME_JOB_SET_DICT;
  stJob.eDictKind = eKind;
  return yw__ime_enqueue(pstSc, &stJob);
}

int yw_sc_ime_request_sync(dm_io yw_sc_ime_t *pstSc)
{
  yw_ime_job_st stJob;

  if (NULL == pstSc)
  {
    return DM_INVALID;
  }
  memset(&stJob, 0, sizeof(stJob));
  stJob.eKind = YW_IME_JOB_SYNC;
  return yw__ime_enqueue(pstSc, &stJob);
}

void yw_sc_ime_on_conn_close(dm_io yw_sc_ime_t *pstSc, dm_in uint64 u64ConnID)
{
  uint32 u32I = 0u;

  if ((NULL == pstSc) || (DM_CONN_ID_INVALID == u64ConnID))
  {
    return;
  }
  if (pstSc->u64FocusedConn == u64ConnID)
  {
    pstSc->u64FocusedSession = 0u;
    pstSc->u64FocusedConn = DM_CONN_ID_INVALID;
    pstSc->bFocusedSecure = DM_FALSE;
  }
  for (u32I = 0u; u32I < YW__IME_CONN_ROLE_CAP; u32I++)
  {
    if (pstSc->astRoles[u32I].u64ConnID == u64ConnID)
    {
      pstSc->astRoles[u32I].u64ConnID = DM_CONN_ID_INVALID;
      pstSc->astRoles[u32I].u8Role = 0u;
    }
  }
  return;
}

void yw_sc_ime_focused_state(dm_in const yw_sc_ime_t *pstIme, dm_out uint64 *pu64FocusedSid,
                             dm_out bool_t *pbFocusedSecure)
{
  if (NULL != pu64FocusedSid)
  {
    *pu64FocusedSid = (NULL != pstIme) ? pstIme->u64FocusedSession : 0u;
  }
  if (NULL != pbFocusedSecure)
  {
    *pbFocusedSecure = (NULL != pstIme) ? pstIme->bFocusedSecure : DM_FALSE;
  }
  return;
}
