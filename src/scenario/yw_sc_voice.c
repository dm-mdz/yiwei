/**
 ******************************************************************************
 * @file    yw_sc_voice.c
 * @brief   语音 IPC 场景实现（0x0201..0x0203 路由、密码框硬拒与 TOPIC_VOICE_STATE 广播）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.sc.voice"
#include "yw_sc_voice.h"
#include "yw_sc_util.h"
#include "../proto/yw_ipc_proto.h"
#include <dm.h>
#include <dm/link.h>
#include <dm/log.h>
#include <dm/mem.h>
#include <dm/tlv.h>

#include <string.h> /* memset / strlen */

#define YW__SC_VOICE_EV_BUF 18432u

struct yw_sc_voice
{
  yw_voice_pipe_t *pstPipe;
  yw_voice_focus_cb pfQueryFocus;
  void *pvFocusUser;
};

static yw_sc_voice_t *g_pstActiveVoice = NULL;

static void yw__sc_voice_query_focus(dm_in const yw_sc_voice_t *pstSc, dm_out uint64 *pu64Sid,
                                     dm_out bool_t *pbSecure)
{
  if (NULL != pu64Sid)
  {
    *pu64Sid = 0u;
  }
  if (NULL != pbSecure)
  {
    *pbSecure = DM_FALSE;
  }
  if ((NULL != pstSc) && (NULL != pstSc->pfQueryFocus))
  {
    pstSc->pfQueryFocus(pu64Sid, pbSecure, pstSc->pvFocusUser);
  }
  return;
}

static void yw__sc_voice_append_ctx_hw(dm_io char *pcBuf, dm_in size_t uCap, dm_io size_t *puLen,
                                       dm_io uint32 *pu32Cnt, dm_in const dm_tlv_item_st *pstItem)
{
  size_t uNeed = 0u;

  if ((*pu32Cnt >= 8u) || (0u == pstItem->u32Len) || (NULL == pstItem->pu8Val))
  {
    return;
  }
  uNeed = (size_t)pstItem->u32Len + ((*puLen > 0u) ? 1u : 0u);
  if ((*puLen + uNeed) >= uCap)
  {
    return;
  }
  if (*puLen > 0u)
  {
    pcBuf[(*puLen)++] = ',';
  }
  memcpy(pcBuf + *puLen, pstItem->pu8Val, (size_t)pstItem->u32Len);
  *puLen += (size_t)pstItem->u32Len;
  pcBuf[*puLen] = '\0';
  (*pu32Cnt)++;
  return;
}

static int yw__sc_voice_on_start(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_voice_t *pstSc = g_pstActiveVoice;
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  uint64 u64SessionID = 0u;
  uint8 u8TriggerMode = 1u;
  uint8 u8Secure = 0u;
  uint64 u64UtterID = 0u;
  uint8 au8Buf[64];
  char acCtxHw[512];
  size_t uCtxLen = 0u;
  uint32 u32CtxCnt = 0u;
  dm_tlv_wr_st stWr;
  int iNext = 0;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSc) || (NULL == pstMsg))
  {
    return DM_INVALID;
  }
  acCtxHw[0] = '\0';
  dm_tlv_rd_init(&stRd, pstMsg->pu8Data, (size_t)pstMsg->u32Len);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    if (YW_T_SESSION_ID == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u64(&stItem, &u64SessionID))
      {
        iNext = -1;
        break;
      }
    }
    else if (YW_T_TRIGGER_MODE == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u8(&stItem, &u8TriggerMode))
      {
        iNext = -1;
        break;
      }
    }
    else if (YW_T_SECURE_FIELD == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u8(&stItem, &u8Secure))
      {
        iNext = -1;
        break;
      }
    }
    else if (YW_T_WORD_UTF8 == stItem.u16Tag)
    {
      yw__sc_voice_append_ctx_hw(acCtxHw, sizeof(acCtxHw), &uCtxLen, &u32CtxCnt, &stItem);
    }
  }
  if (iNext < 0)
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }

  /* P0-2：服务端权威密码框硬拒，封死跨进程（如 Tray）绕过当前获焦密码框 */
  {
    uint64 u64FocSid = 0u;
    bool_t bFocSecure = DM_FALSE;
    yw__sc_voice_query_focus(pstSc, &u64FocSid, &bFocSecure);
    (void)u64FocSid;
    if (DM_TRUE == bFocSecure)
    {
      (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, (int32)YW_ERR_SECURE_FIELD, NULL,
                             0u);
      return DM_SUCCESS;
    }
  }

  /* 保底订阅语音状态广播，避免多会话切换丢事件 */
  (void)dm_link_sub(pstMsg->u64ConnID, YW_TOPIC_VOICE_STATE);
  yw_voice_pipe_set_ephemeral_hotwords(pstSc->pstPipe, ('\0' != acCtxHw[0]) ? acCtxHw : NULL);
  iRc = yw_voice_pipe_start_checked(pstSc->pstPipe, u64SessionID, u8TriggerMode,
                                    (0u != u8Secure) ? DM_TRUE : DM_FALSE, &u64UtterID);
  if (DM_SUCCESS != iRc)
  {
    yw_voice_pipe_set_ephemeral_hotwords(pstSc->pstPipe, NULL);
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, (int32)iRc, NULL, 0u);
    return DM_SUCCESS;
  }

  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u64(&stWr, YW_T_UTTER_ID, u64UtterID);
  (void)dm_tlv_put_u8(&stWr, YW_T_VOICE_STATE, (uint8)yw_voice_pipe_state_get(pstSc->pstPipe));
  yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, DM_SUCCESS, &stWr);
  return DM_SUCCESS;
}

static int yw__sc_voice_on_stop(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_voice_t *pstSc = g_pstActiveVoice;
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  uint64 u64SessionID = 0u;
  uint64 u64UtterID = 0u;
  uint8 au8Buf[32];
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
      if (1 != dm_tlv_as_u64(&stItem, &u64SessionID))
      {
        iNext = -1;
        break;
      }
    }
    else if (YW_T_UTTER_ID == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u64(&stItem, &u64UtterID))
      {
        iNext = -1;
        break;
      }
    }
  }
  (void)u64SessionID;
  if (iNext < 0)
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }

  iRc = yw_voice_pipe_stop(pstSc->pstPipe, u64UtterID);
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u8(&stWr, YW_T_VOICE_STATE, (uint8)yw_voice_pipe_state_get(pstSc->pstPipe));
  yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, (int32)iRc, &stWr);
  return DM_SUCCESS;
}

static int yw__sc_voice_on_cancel(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_voice_t *pstSc = g_pstActiveVoice;
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  uint64 u64SessionID = 0u;
  uint64 u64UtterID = 0u;
  uint8 au8Buf[32];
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
      if (1 != dm_tlv_as_u64(&stItem, &u64SessionID))
      {
        iNext = -1;
        break;
      }
    }
    else if (YW_T_UTTER_ID == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u64(&stItem, &u64UtterID))
      {
        iNext = -1;
        break;
      }
    }
  }
  (void)u64SessionID;
  if (iNext < 0)
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }

  iRc = yw_voice_pipe_cancel(pstSc->pstPipe, u64UtterID);
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u8(&stWr, YW_T_VOICE_STATE, (uint8)yw_voice_pipe_state_get(pstSc->pstPipe));
  yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, (int32)iRc, &stWr);
  return DM_SUCCESS;
}

int yw_sc_voice_create(dm_in const yw_sc_voice_opt_st *pstOpt, dm_out yw_sc_voice_t **ppstOut)
{
  yw_sc_voice_t *pstSc = NULL;

  if ((NULL == pstOpt) || (NULL == ppstOut) || (NULL == pstOpt->pstPipe))
  {
    return DM_INVALID;
  }
  *ppstOut = NULL;
  pstSc = (yw_sc_voice_t *)dm_calloc_tag(1u, sizeof(yw_sc_voice_t), DM_MEM_TAG_SCENARIO);
  if (NULL == pstSc)
  {
    return DM_ALLOC;
  }
  pstSc->pstPipe = pstOpt->pstPipe;
  pstSc->pfQueryFocus = pstOpt->pfQueryFocus;
  pstSc->pvFocusUser = pstOpt->pvFocusUser;
  g_pstActiveVoice = pstSc;

  (void)dm_link_request_register(YW_OP_VOICE_START, yw__sc_voice_on_start, NULL, NULL);
  (void)dm_link_request_register(YW_OP_VOICE_STOP, yw__sc_voice_on_stop, NULL, NULL);
  (void)dm_link_request_register(YW_OP_VOICE_CANCEL, yw__sc_voice_on_cancel, NULL, NULL);

  *ppstOut = pstSc;
  return DM_SUCCESS;
}

void yw_sc_voice_destroy(dm_io yw_sc_voice_t *pstSc)
{
  if (NULL == pstSc)
  {
    return;
  }
  if (g_pstActiveVoice == pstSc)
  {
    g_pstActiveVoice = NULL;
  }
  dm_free_tag(pstSc);
  return;
}

void yw_sc_voice_emit_ev(dm_io yw_sc_voice_t *pstSc, dm_in const yw_voice_ev_st *pstEv)
{
  uint8 *pu8Buf = NULL;
  dm_tlv_wr_st stWr;
  uint64 u64FocSid = 0u;
  bool_t bFocSecure = DM_FALSE;
  uint64 u64TargetSid = 0u;

  if ((NULL == pstSc) || (NULL == pstEv))
  {
    return;
  }
  pu8Buf = (uint8 *)dm_malloc_tag(YW__SC_VOICE_EV_BUF, DM_MEM_TAG_SCENARIO);
  if (NULL == pu8Buf)
  {
    return;
  }
  yw__sc_voice_query_focus(pstSc, &u64FocSid, &bFocSecure);
  u64TargetSid = (DM_TRUE == bFocSecure) ? 0u : u64FocSid;

  dm_tlv_wr_init(&stWr, pu8Buf, YW__SC_VOICE_EV_BUF);
  (void)dm_tlv_put_u64(&stWr, YW_T_UTTER_ID, pstEv->u64UtteranceID);
  (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, u64TargetSid);
  if (pstEv->u32SegSeq > 0u)
  {
    (void)dm_tlv_put_u64(&stWr, YW_T_STATE_SEQ, (uint64)pstEv->u32SegSeq);
  }
  (void)dm_tlv_put_u8(&stWr, YW_T_VOICE_STATE, (uint8)pstEv->eState);
  (void)dm_tlv_put_u8(&stWr, YW_T_AUDIO_LEVEL, pstEv->u8Level0_100);
  if ((NULL != pstEv->pcRawPreview) && ('\0' != pstEv->pcRawPreview[0]))
  {
    (void)dm_tlv_put_str(&stWr, YW_T_RAW_TEXT, pstEv->pcRawPreview);
  }
  if ((NULL != pstEv->pcFinalText) && ('\0' != pstEv->pcFinalText[0]))
  {
    (void)dm_tlv_put_str(&stWr, YW_T_FINAL_TEXT, pstEv->pcFinalText);
  }
  if (0 != pstEv->i32WarnCode)
  {
    (void)dm_tlv_put_i32(&stWr, YW_T_WARN_CODE, pstEv->i32WarnCode);
  }
  if (dm_tlv_wr_ok(&stWr))
  {
    (void)dm_link_publish(YW_TOPIC_VOICE_STATE, pu8Buf, (uint32)dm_tlv_wr_len(&stWr));
  }
  dm_free_tag(pu8Buf);
  return;
}
