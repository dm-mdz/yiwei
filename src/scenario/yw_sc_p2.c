/**
 ******************************************************************************
 * @file    yw_sc_p2.c
 * @brief   P2 场景代理、反向 NOTIFY 白名单鉴权与 64 槽有界转发表实现（零 OS 宏）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.sc.p2"
#include "yw_sc_p2_internal.h"
#include "../plat/yw_plat_proc.h"
#include <dm/log.h>
#include <dm/mem.h>

#include <stdio.h>  /* snprintf */
#include <string.h> /* memcpy / memset / strlen */

#define YW__P2_SHARE_PATH_ITEM_MAX 1024u
#define YW__P2_STATE_RESP_BUF_MAX 73728u

yw_sc_p2_t *g_pstYwScP2Active = NULL;

static bool_t yw__sc_p2_is_worker_conn(dm_in const yw_sc_p2_t *pstSc, dm_in dm_conn_id_t u64ConnID)
{
  uint32 u32I = 0u;

  if ((NULL == pstSc) || (DM_CONN_ID_INVALID == u64ConnID))
  {
    return DM_FALSE;
  }
  for (u32I = 0u; u32I < (uint32)YW_P2_SLOT_MAX; u32I++)
  {
    if (pstSc->au64WorkerConn[u32I] == u64ConnID)
    {
      return DM_TRUE;
    }
  }
  return DM_FALSE;
}

static void yw__sc_p2_sub_panel_topics(dm_in dm_conn_id_t u64ConnID)
{
  if (DM_CONN_ID_INVALID == u64ConnID)
  {
    return;
  }
  (void)dm_link_sub(u64ConnID, YW_TOPIC_P2_STATE);
  (void)dm_link_sub(u64ConnID, YW_TOPIC_SHARE_EVENT);
  (void)dm_link_sub(u64ConnID, YW_TOPIC_SHARE_XFER);
  (void)dm_link_sub(u64ConnID, YW_TOPIC_CAPTURE_EVENT);
  return;
}

static bool_t yw__sc_p2_path_safe(dm_in const char *pcStr, dm_in size_t uMaxLen)
{
  size_t uLen = 0u;
  size_t uI = 0u;
  size_t uSegStart = 0u;

  if (NULL == pcStr)
  {
    return DM_FALSE;
  }
  uLen = strlen(pcStr);
  if ((0u == uLen) || (uLen > uMaxLen))
  {
    return DM_FALSE;
  }
  for (uI = 0u; uI <= uLen; uI++)
  {
    uint8 u8Ch = (uI < uLen) ? (uint8)pcStr[uI] : (uint8)'/';
    if ((uI < uLen) && ((u8Ch < 0x20u) || (0x7fu == u8Ch)))
    {
      return DM_FALSE;
    }
    if (('/' == (char)u8Ch) || ('\\' == (char)u8Ch))
    {
      size_t uSegLen = uI - uSegStart;
      if ((2u == uSegLen) && ('.' == pcStr[uSegStart]) && ('.' == pcStr[uSegStart + 1u]))
      {
        return DM_FALSE;
      }
      uSegStart = uI + 1u;
    }
  }
  return DM_TRUE;
}

static bool_t yw__sc_p2_fname_char_ok(dm_in char cCh)
{
  return ((('A' <= cCh) && (cCh <= 'Z')) || (('a' <= cCh) && (cCh <= 'z')) ||
          (('0' <= cCh) && (cCh <= '9')) || ('.' == cCh) || ('_' == cCh) || ('-' == cCh))
             ? DM_TRUE
             : DM_FALSE;
}

static bool_t yw__sc_p2_manifest_path_safe(dm_in const char *pcRunDir, dm_in const char *pcManifest)
{
  static const char s_acPrefix[] = "send_list_";
  static const char s_acSuffix[] = ".txt";
  size_t uRunLen = 0u;
  size_t uManLen = 0u;
  size_t uNameLen = 0u;
  size_t uI = 0u;
  const char *pcName = NULL;

  if ((NULL == pcRunDir) || ('\0' == pcRunDir[0]) || (NULL == pcManifest) ||
      ('\0' == pcManifest[0]))
  {
    return DM_FALSE;
  }
  uRunLen = strlen(pcRunDir);
  while ((uRunLen > 0u) && (('/' == pcRunDir[uRunLen - 1u]) || ('\\' == pcRunDir[uRunLen - 1u])))
  {
    uRunLen--;
  }
  if (0u == uRunLen)
  {
    return DM_FALSE;
  }
  uManLen = strlen(pcManifest);
  if ((uManLen <= (uRunLen + 1u)) || (0 != memcmp(pcManifest, pcRunDir, uRunLen)) ||
      (('/' != pcManifest[uRunLen]) && ('\\' != pcManifest[uRunLen])))
  {
    return DM_FALSE;
  }
  pcName = pcManifest + uRunLen + 1u;
  uNameLen = uManLen - uRunLen - 1u;
  /* 必须为单层文件名 send_list_<non-empty>.txt 且字符严格落于 [A-Za-z0-9._-] */
  if ((uNameLen <= ((sizeof(s_acPrefix) - 1u) + (sizeof(s_acSuffix) - 1u))) ||
      (0 != memcmp(pcName, s_acPrefix, sizeof(s_acPrefix) - 1u)) ||
      (0 !=
       memcmp(pcName + uNameLen - (sizeof(s_acSuffix) - 1u), s_acSuffix, sizeof(s_acSuffix) - 1u)))
  {
    return DM_FALSE;
  }
  for (uI = 0u; uI < uNameLen; uI++)
  {
    if (DM_FALSE == yw__sc_p2_fname_char_ok(pcName[uI]))
    {
      return DM_FALSE;
    }
    if ((uI > 0u) && ('.' == pcName[uI - 1u]) && ('.' == pcName[uI]))
    {
      return DM_FALSE;
    }
  }
  return DM_TRUE;
}

static void yw__sc_p2_encode_state(dm_in const yw_sc_p2_t *pstSc, dm_in const uint8 *pu8Snap,
                                   dm_in uint32 u32SnapLen, dm_io dm_tlv_wr_st *pstWr)
{
  yw_p2_state_et eShareSt = YW_P2_STATE_STOPPED;
  yw_p2_state_et eCapSt = YW_P2_STATE_STOPPED;
  int64 i64SharePid = 0;
  int64 i64CapPid = 0;

  if (NULL != pstSc->pstSup)
  {
    (void)yw_p2_sup_get_state(pstSc->pstSup, YW_P2_SLOT_SHARE, &eShareSt, &i64SharePid, NULL);
    (void)yw_p2_sup_get_state(pstSc->pstSup, YW_P2_SLOT_CAPTURE, &eCapSt, &i64CapPid, NULL);
  }
  (void)dm_tlv_put_u64(pstWr, YW_T_STATE_SEQ, pstSc->u64StateSeq);
  (void)dm_tlv_put_u8(pstWr, YW_T_P2_SLOT, (uint8)YW_P2_SLOT_SHARE);
  (void)dm_tlv_put_u8(pstWr, YW_T_P2_STATE, (uint8)eShareSt);
  (void)dm_tlv_put_i64(pstWr, YW_T_P2_PID, i64SharePid);
  (void)dm_tlv_put_u8(pstWr, YW_T_P2_SLOT, (uint8)YW_P2_SLOT_CAPTURE);
  (void)dm_tlv_put_u8(pstWr, YW_T_P2_STATE, (uint8)eCapSt);
  (void)dm_tlv_put_i64(pstWr, YW_T_P2_PID, i64CapPid);
  (void)dm_tlv_put_u16(pstWr, YW_T_P2_WARM_SEC, pstSc->u16CapWarmSec);
  (void)dm_tlv_put_u16(pstWr, YW_T_CAP_PIN_CNT, pstSc->u16CapPinCnt);

  if (NULL != pstSc->pstCfg)
  {
    uint8 u8Flags = 0u;
    if (DM_TRUE == pstSc->pstCfg->bShareEnabled)
    {
      u8Flags |= (uint8)YW_P2_CFG_FLAG_SHARE_ENABLED;
    }
    if (DM_TRUE == pstSc->pstCfg->bShareKmEnabled)
    {
      u8Flags |= (uint8)YW_P2_CFG_FLAG_SHARE_KM;
    }
    if (DM_TRUE == pstSc->pstCfg->bShareTakeBack)
    {
      u8Flags |= (uint8)YW_P2_CFG_FLAG_SHARE_TAKE_BACK;
    }
    if (DM_TRUE == pstSc->pstCfg->bShareEdgeGuard)
    {
      u8Flags |= (uint8)YW_P2_CFG_FLAG_SHARE_EDGE_GUARD;
    }
    if (DM_TRUE == pstSc->pstCfg->bCapEnabled)
    {
      u8Flags |= (uint8)YW_P2_CFG_FLAG_CAP_ENABLED;
    }
    if (DM_TRUE == pstSc->pstCfg->bSysCapsNoDelay)
    {
      u8Flags |= (uint8)YW_P2_CFG_FLAG_SYS_CAPS_NODELAY;
    }
    if (DM_TRUE == pstSc->pstCfg->bSysAutostart)
    {
      u8Flags |= (uint8)YW_P2_CFG_FLAG_SYS_AUTOSTART;
    }
    (void)dm_tlv_put_u8(pstWr, YW_T_P2_BOOL_VAL, u8Flags);
    (void)dm_tlv_put_u16(pstWr, YW_T_SHARE_PORT, pstSc->pstCfg->u16SharePort);
    (void)dm_tlv_put_str(pstWr, YW_T_CAP_HOTKEY_STR, pstSc->pstCfg->acCapHotkey);
    (void)dm_tlv_put_str(pstWr, YW_T_SHARE_PATH, pstSc->pstCfg->acShareRecvDir);
    (void)dm_tlv_put_str(pstWr, YW_T_SHARE_PATH, pstSc->pstCfg->acCapSaveDir);
  }
  if ((NULL != pu8Snap) && (u32SnapLen > 0u))
  {
    dm_tlv_rd_st stRd;
    dm_tlv_item_st stItem;

    dm_tlv_rd_init(&stRd, pu8Snap, (size_t)u32SnapLen);
    while (1 == dm_tlv_next(&stRd, &stItem))
    {
      if (YW_T_SHARE_KM_TRUSTED == stItem.u16Tag)
      {
        uint8 u8Trusted = 0u;
        if (1 == dm_tlv_as_u8(&stItem, &u8Trusted))
        {
          (void)dm_tlv_put_u8(pstWr, YW_T_SHARE_KM_TRUSTED, u8Trusted);
        }
      }
      else if ((YW_T_SHARE_IP == stItem.u16Tag) || (YW_T_SHARE_CODE == stItem.u16Tag) ||
               (YW_T_SHARE_SNAPSHOT_JSON == stItem.u16Tag))
      {
        if ((0u == stItem.u32Len) || (NULL == memchr(stItem.pu8Val, 0, (size_t)stItem.u32Len)))
        {
          (void)dm_tlv_put_bytes(pstWr, stItem.u16Tag, stItem.pu8Val, stItem.u32Len);
        }
      }
    }
  }
  else
  {
    (void)dm_tlv_put_u8(pstWr, YW_T_SHARE_KM_TRUSTED, pstSc->u8ShareKmTrusted);
    if ('\0' != pstSc->acLastShareCode[0])
    {
      (void)dm_tlv_put_str(pstWr, YW_T_SHARE_CODE, pstSc->acLastShareCode);
    }
  }
  return;
}

void yw__sc_p2_reply_state(dm_in const yw_sc_p2_t *pstSc, dm_in dm_conn_id_t u64ConnID,
                           dm_in uint32 u32ReqID, dm_in const uint8 *pu8Snap,
                           dm_in uint32 u32SnapLen)
{
  uint8 *pu8Buf = (uint8 *)dm_malloc_tag(YW__P2_STATE_RESP_BUF_MAX, YW_MEM_TAG_P2);
  dm_tlv_wr_st stWr;

  if (NULL == pu8Buf)
  {
    (void)dm_link_response(u64ConnID, u32ReqID, DM_ALLOC, NULL, 0u);
    return;
  }
  dm_tlv_wr_init(&stWr, pu8Buf, YW__P2_STATE_RESP_BUF_MAX);
  yw__sc_p2_encode_state(pstSc, pu8Snap, u32SnapLen, &stWr);
  yw_sc_reply_tlv(u64ConnID, u32ReqID, DM_SUCCESS, &stWr);
  dm_free_tag(pu8Buf);
  return;
}

void yw__sc_p2_update_mirror(dm_io yw_sc_p2_t *pstSc, dm_in uint16 u16TopicID,
                             dm_in const uint8 *pu8Data, dm_in uint32 u32Len)
{
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;

  if ((NULL == pstSc) || (NULL == pu8Data) || (0u == u32Len))
  {
    return;
  }
  dm_tlv_rd_init(&stRd, pu8Data, (size_t)u32Len);
  while (1 == dm_tlv_next(&stRd, &stItem))
  {
    if (YW_TOPIC_CAPTURE_EVENT == u16TopicID)
    {
      if (YW_T_CAP_PIN_CNT == stItem.u16Tag)
      {
        (void)dm_tlv_as_u16(&stItem, &pstSc->u16CapPinCnt);
      }
      else if (YW_T_P2_WARM_SEC == stItem.u16Tag)
      {
        (void)dm_tlv_as_u16(&stItem, &pstSc->u16CapWarmSec);
      }
    }
    else if (YW_TOPIC_SHARE_EVENT == u16TopicID)
    {
      if (YW_T_SHARE_KM_TRUSTED == stItem.u16Tag)
      {
        (void)dm_tlv_as_u8(&stItem, &pstSc->u8ShareKmTrusted);
      }
      else if (YW_T_SHARE_CODE == stItem.u16Tag)
      {
        char acCode[sizeof(pstSc->acLastShareCode)] = {0};
        if (1 == dm_tlv_as_cstr(&stItem, acCode, sizeof(acCode)))
        {
          yw_str_copy(pstSc->acLastShareCode, sizeof(pstSc->acLastShareCode), acCode);
        }
      }
    }
  }
  return;
}

/* ============================ P2 总管 Op 处理器 ============================ */

static void yw__sc_p2_on_sync_opt_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  (void)pstResp;
  (void)pvUser;
  return;
}

static void yw__sc_p2_sync_worker_dir(dm_in const yw_sc_p2_t *pstSc, dm_in yw_p2_slot_et eSlot,
                                      dm_in dm_conn_id_t u64WorkerConn)
{
  uint8 au8Body[YW__P2_PATH_MAX + 32u];
  dm_tlv_wr_st stWr;
  dm_link_req_opt_st stOpt;
  const char *pcDir = NULL;
  uint16 u16Op = 0u;
  uint8 u8Key = 0u;

  if ((NULL == pstSc) || (NULL == pstSc->pstCfg) || (DM_CONN_ID_INVALID == u64WorkerConn))
  {
    return;
  }
  if (YW_P2_SLOT_SHARE == eSlot)
  {
    pcDir = pstSc->pstCfg->acShareRecvDir;
    u16Op = (uint16)YW_OP_SHARE_SET_OPT;
    u8Key = (uint8)YW_P2_OPT_SHARE_RECV_DIR;
  }
  else if (YW_P2_SLOT_CAPTURE == eSlot)
  {
    pcDir = pstSc->pstCfg->acCapSaveDir;
    u16Op = (uint16)YW_OP_CAPTURE_SET_OPT;
    u8Key = (uint8)YW_P2_OPT_CAP_DIR;
  }
  if ((NULL == pcDir) || ('\0' == pcDir[0]))
  {
    return;
  }
  dm_tlv_wr_init(&stWr, au8Body, sizeof(au8Body));
  (void)dm_tlv_put_u8(&stWr, YW_T_P2_OPT_KEY, u8Key);
  (void)dm_tlv_put_str(&stWr, YW_T_SHARE_PATH, pcDir);
  if (!dm_tlv_wr_ok(&stWr))
  {
    return;
  }
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.u64ConnID = u64WorkerConn;
  stOpt.u16OpID = u16Op;
  stOpt.u32TimeoutMs = YW_P2_STOP_TIMEOUT_MS;
  stOpt.pvData = au8Body;
  stOpt.u32Len = (uint32)dm_tlv_wr_len(&stWr);
  stOpt.pfOnResp = yw__sc_p2_on_sync_opt_resp;
  (void)dm_link_request(&stOpt);
  return;
}

static void yw__sc_p2_sync_share_bool(dm_in dm_conn_id_t u64WorkerConn, dm_in uint8 u8Key,
                                      dm_in bool_t bVal)
{
  uint8 au8Body[24];
  dm_tlv_wr_st stWr;
  dm_link_req_opt_st stOpt;

  if (DM_CONN_ID_INVALID == u64WorkerConn)
  {
    return;
  }
  dm_tlv_wr_init(&stWr, au8Body, sizeof(au8Body));
  (void)dm_tlv_put_u8(&stWr, YW_T_P2_OPT_KEY, u8Key);
  (void)dm_tlv_put_u8(&stWr, YW_T_P2_BOOL_VAL, (DM_TRUE == bVal) ? 1u : 0u);
  if (!dm_tlv_wr_ok(&stWr))
  {
    return;
  }
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.u64ConnID = u64WorkerConn;
  stOpt.u16OpID = (uint16)YW_OP_SHARE_SET_OPT;
  stOpt.u32TimeoutMs = YW_P2_STOP_TIMEOUT_MS;
  stOpt.pvData = au8Body;
  stOpt.u32Len = (uint32)dm_tlv_wr_len(&stWr);
  stOpt.pfOnResp = yw__sc_p2_on_sync_opt_resp;
  (void)dm_link_request(&stOpt);
  return;
}

static void yw__sc_p2_sync_share_opts(dm_in const yw_sc_p2_t *pstSc,
                                      dm_in dm_conn_id_t u64WorkerConn)
{
  if ((NULL == pstSc) || (NULL == pstSc->pstCfg) || (DM_CONN_ID_INVALID == u64WorkerConn))
  {
    return;
  }
  yw__sc_p2_sync_share_bool(u64WorkerConn, (uint8)YW_P2_OPT_SHARE_TAKE_BACK,
                            pstSc->pstCfg->bShareTakeBack);
  yw__sc_p2_sync_share_bool(u64WorkerConn, (uint8)YW_P2_OPT_SHARE_EDGE_GUARD,
                            pstSc->pstCfg->bShareEdgeGuard);
  /* SHARE_KM 放在最后同步，使 yiwei_share_d 立即探测 AX 权限、推送 PERM_STATE 并按需启动钩子 */
  yw__sc_p2_sync_share_bool(u64WorkerConn, (uint8)YW_P2_OPT_SHARE_KM,
                            pstSc->pstCfg->bShareKmEnabled);
  return;
}

static int yw__sc_p2_on_worker_hello(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_p2_t *pstSc = g_pstYwScP2Active;
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  uint8 u8Slot = 0u;
  uint8 u8Role = 0u;
  int64 i64Pid = 0;
  uint8 au8Nonce[YW_P2_NONCE_LEN];
  bool_t bHasSlot = DM_FALSE;
  bool_t bHasPid = DM_FALSE;
  bool_t bHasNonce = DM_FALSE;
  bool_t bHasRole = DM_FALSE;
  uint8 au8Resp[64];
  dm_tlv_wr_st stWr;
  int iNext = 0;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSc) || (NULL == pstMsg))
  {
    return DM_INVALID;
  }
  memset(au8Nonce, 0, sizeof(au8Nonce));
  dm_tlv_rd_init(&stRd, pstMsg->pu8Data, (size_t)pstMsg->u32Len);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    if (YW_T_P2_SLOT == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u8(&stItem, &u8Slot))
      {
        iNext = -1;
        break;
      }
      bHasSlot = DM_TRUE;
    }
    else if (YW_T_P2_PID == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_i64(&stItem, &i64Pid))
      {
        iNext = -1;
        break;
      }
      bHasPid = DM_TRUE;
    }
    else if (YW_T_P2_NONCE == stItem.u16Tag)
    {
      if (YW_P2_NONCE_LEN != stItem.u32Len)
      {
        iNext = -1;
        break;
      }
      memcpy(au8Nonce, stItem.pu8Val, YW_P2_NONCE_LEN);
      bHasNonce = DM_TRUE;
    }
    else if (YW_T_CLIENT_ROLE == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u8(&stItem, &u8Role))
      {
        iNext = -1;
        break;
      }
      bHasRole = DM_TRUE;
    }
  }

  if ((iNext < 0) || (DM_FALSE == bHasSlot) || (DM_FALSE == bHasPid) || (DM_FALSE == bHasNonce) ||
      (u8Slot >= (uint8)YW_P2_SLOT_MAX))
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }
  if (DM_TRUE == bHasRole)
  {
    uint8 u8ExpectRole = ((uint8)YW_P2_SLOT_SHARE == u8Slot) ? (uint8)YW_CLIENT_ROLE_SHARE_DAEMON
                                                             : (uint8)YW_CLIENT_ROLE_CAPTURE_WORKER;
    if (u8Role != u8ExpectRole)
    {
      (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_PERM, NULL, 0u);
      return DM_SUCCESS;
    }
  }

  {
    dm_conn_id_t u64OldConn = pstSc->au64WorkerConn[u8Slot];
    pstSc->au64WorkerConn[u8Slot] = pstMsg->u64ConnID;
    pstSc->bInHello = DM_TRUE;
    iRc = yw_p2_sup_on_hello(pstSc->pstSup, (yw_p2_slot_et)u8Slot, i64Pid, au8Nonce,
                             pstMsg->u64ConnID);
    pstSc->bInHello = DM_FALSE;
    if (DM_SUCCESS != iRc)
    {
      if (pstSc->au64WorkerConn[u8Slot] == pstMsg->u64ConnID)
      {
        pstSc->au64WorkerConn[u8Slot] = u64OldConn;
      }
      (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, iRc, NULL, 0u);
      return DM_SUCCESS;
    }
  }

  pstSc->u64StateSeq++;

  dm_tlv_wr_init(&stWr, au8Resp, sizeof(au8Resp));
  (void)dm_tlv_put_u64(&stWr, YW_T_STATE_SEQ, pstSc->u64StateSeq);
  (void)dm_tlv_put_u8(&stWr, YW_T_P2_STATE, (uint8)YW_P2_STATE_READY);
  yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, DM_SUCCESS, &stWr);
  yw__sc_p2_sync_worker_dir(pstSc, (yw_p2_slot_et)u8Slot, pstMsg->u64ConnID);
  if ((uint8)YW_P2_SLOT_SHARE == u8Slot)
  {
    yw__sc_p2_sync_share_opts(pstSc, pstMsg->u64ConnID);
  }
  yw__sc_p2_flush_deferred(pstSc, (yw_p2_slot_et)u8Slot, pstMsg->u64ConnID);
  return DM_SUCCESS;
}

static int yw__sc_p2_on_worker_shutdown_in(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;

  if (NULL == pstMsg)
  {
    return DM_INVALID;
  }
  DM_LOG_WARN("reject unauthorized inbound WORKER_SHUTDOWN from conn=%llu",
              (unsigned long long)pstMsg->u64ConnID);
  (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_PERM, NULL, 0u);
  return DM_SUCCESS;
}

static int yw__sc_p2_on_get_state(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_p2_t *pstSc = g_pstYwScP2Active;
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  yw_p2_state_et eShareSt = YW_P2_STATE_STOPPED;
  uint8 u8Role = 0u;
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
      if (1 != dm_tlv_as_u8(&stItem, &u8Role))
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
  /* 仅当显式声明 TRAY_PANEL 且非 Worker 连接时幂等订阅 P2 主题，杜绝误增 IME_SHELL 订阅 */
  if (((uint8)YW_CLIENT_ROLE_TRAY_PANEL == u8Role) &&
      (DM_FALSE == yw__sc_p2_is_worker_conn(pstSc, pstMsg->u64ConnID)))
  {
    yw__sc_p2_sub_panel_topics(pstMsg->u64ConnID);
  }
  if (NULL != pstSc->pstSup)
  {
    (void)yw_p2_sup_get_state(pstSc->pstSup, YW_P2_SLOT_SHARE, &eShareSt, NULL, NULL);
  }
  if ((YW_P2_STATE_READY == eShareSt) &&
      (DM_CONN_ID_INVALID != pstSc->au64WorkerConn[YW_P2_SLOT_SHARE]))
  {
    return yw__sc_p2_forward_req(pstSc, pstMsg, YW_P2_SLOT_SHARE, YW_P2_PROXY_GET_STATE);
  }
  yw__sc_p2_reply_state(pstSc, pstMsg->u64ConnID, pstMsg->u32Seq, NULL, 0u);
  return DM_SUCCESS;
}

/* ============================ 互联与截图配置 Op 处理器 ============================ */

static int yw__sc_p2_commit_cfg(dm_io yw_sc_p2_t *pstSc, dm_io yw_cfg_st *pstNext)
{
  int iRc = yw_cfg_validate(pstNext);

  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  pstNext->u32Version++;
  if ('\0' != pstSc->acCfgPath[0])
  {
    iRc = (DM_TRUE == pstSc->bToolsOnlyCfg) ? yw_cfg_save_tools(pstSc->acCfgPath, pstNext)
                                            : yw_cfg_save(pstSc->acCfgPath, pstNext);
    if (DM_SUCCESS != iRc)
    {
      return iRc;
    }
  }
  *pstSc->pstCfg = *pstNext;
  return DM_SUCCESS;
}

static int yw__sc_p2_on_share_set_enabled(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_p2_t *pstSc = g_pstYwScP2Active;
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  uint8 u8Val = 0u;
  bool_t bHasVal = DM_FALSE;
  yw_cfg_st stNext;
  yw_p2_state_et eState = YW_P2_STATE_STOPPED;
  uint8 au8Resp[64];
  dm_tlv_wr_st stWr;
  int iNext = 0;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSc) || (NULL == pstMsg) || (NULL == pstSc->pstCfg))
  {
    return DM_INVALID;
  }
  dm_tlv_rd_init(&stRd, pstMsg->pu8Data, (size_t)pstMsg->u32Len);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    if (YW_T_P2_BOOL_VAL == stItem.u16Tag)
    {
      if ((1 != dm_tlv_as_u8(&stItem, &u8Val)) || (u8Val > 1u))
      {
        iNext = -1;
        break;
      }
      bHasVal = DM_TRUE;
    }
  }
  if ((iNext < 0) || (DM_FALSE == bHasVal))
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }

  stNext = *pstSc->pstCfg;
  stNext.bShareEnabled = (0u != u8Val) ? DM_TRUE : DM_FALSE;
  iRc = yw__sc_p2_commit_cfg(pstSc, &stNext);
  yw_cfg_wipe(&stNext);
  if (DM_SUCCESS != iRc)
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, iRc, NULL, 0u);
    return DM_SUCCESS;
  }

  if (0u != u8Val)
  {
    (void)yw_p2_sup_reset_crash_limit(pstSc->pstSup, YW_P2_SLOT_SHARE);
    iRc = yw_p2_sup_ensure(pstSc->pstSup, YW_P2_SLOT_SHARE, NULL, NULL);
  }
  else
  {
    iRc = yw_p2_sup_stop(pstSc->pstSup, YW_P2_SLOT_SHARE);
  }
  (void)yw_p2_sup_get_state(pstSc->pstSup, YW_P2_SLOT_SHARE, &eState, NULL, NULL);

  dm_tlv_wr_init(&stWr, au8Resp, sizeof(au8Resp));
  (void)dm_tlv_put_u8(&stWr, YW_T_P2_STATE, (uint8)eState);
  (void)dm_tlv_put_u32(&stWr, YW_T_CFG_VER, pstSc->pstCfg->u32Version);
  yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, iRc, &stWr);
  return DM_SUCCESS;
}

static int yw__sc_p2_on_share_set_opt(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_p2_t *pstSc = g_pstYwScP2Active;
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  uint8 u8Key = 0u;
  uint8 u8Bool = 0u;
  char acPath[YW__P2_PATH_MAX] = {0};
  bool_t bHasKey = DM_FALSE;
  bool_t bHasBool = DM_FALSE;
  bool_t bHasPath = DM_FALSE;
  yw_cfg_st stNext;
  uint8 au8Resp[32];
  dm_tlv_wr_st stWr;
  int iNext = 0;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSc) || (NULL == pstMsg) || (NULL == pstSc->pstCfg))
  {
    return DM_INVALID;
  }
  dm_tlv_rd_init(&stRd, pstMsg->pu8Data, (size_t)pstMsg->u32Len);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    if (YW_T_P2_OPT_KEY == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u8(&stItem, &u8Key))
      {
        iNext = -1;
        break;
      }
      bHasKey = DM_TRUE;
    }
    else if (YW_T_P2_BOOL_VAL == stItem.u16Tag)
    {
      if ((1 != dm_tlv_as_u8(&stItem, &u8Bool)) || (u8Bool > 1u))
      {
        iNext = -1;
        break;
      }
      bHasBool = DM_TRUE;
    }
    else if (YW_T_SHARE_PATH == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_cstr(&stItem, acPath, sizeof(acPath)))
      {
        iNext = -1;
        break;
      }
      bHasPath = DM_TRUE;
    }
  }
  if ((iNext < 0) || (DM_FALSE == bHasKey))
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }

  stNext = *pstSc->pstCfg;
  if (((uint8)YW_P2_OPT_SHARE_KM == u8Key) && (DM_TRUE == bHasBool))
  {
    stNext.bShareKmEnabled = (0u != u8Bool) ? DM_TRUE : DM_FALSE;
  }
  else if (((uint8)YW_P2_OPT_SHARE_TAKE_BACK == u8Key) && (DM_TRUE == bHasBool))
  {
    stNext.bShareTakeBack = (0u != u8Bool) ? DM_TRUE : DM_FALSE;
  }
  else if (((uint8)YW_P2_OPT_SHARE_EDGE_GUARD == u8Key) && (DM_TRUE == bHasBool))
  {
    stNext.bShareEdgeGuard = (0u != u8Bool) ? DM_TRUE : DM_FALSE;
  }
  else if (((uint8)YW_P2_OPT_SHARE_RECV_DIR == u8Key) && (DM_TRUE == bHasPath))
  {
    yw_str_copy(stNext.acShareRecvDir, sizeof(stNext.acShareRecvDir), acPath);
  }
  else
  {
    yw_cfg_wipe(&stNext);
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }

  iRc = yw__sc_p2_commit_cfg(pstSc, &stNext);
  yw_cfg_wipe(&stNext);
  if (DM_SUCCESS != iRc)
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, iRc, NULL, 0u);
    return DM_SUCCESS;
  }

  if (((uint8)YW_P2_OPT_SHARE_RECV_DIR == u8Key) && (NULL != pstSc->pstSup))
  {
    (void)yw_p2_sup_set_extra_arg(pstSc->pstSup, YW_P2_SLOT_SHARE, "--recv-dir",
                                  pstSc->pstCfg->acShareRecvDir);
  }
  (void)yw__sc_p2_forward_req(pstSc, pstMsg, YW_P2_SLOT_SHARE, YW_P2_PROXY_FIRE_FORGET);

  dm_tlv_wr_init(&stWr, au8Resp, sizeof(au8Resp));
  (void)dm_tlv_put_u32(&stWr, YW_T_CFG_VER, pstSc->pstCfg->u32Version);
  yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, DM_SUCCESS, &stWr);
  return DM_SUCCESS;
}

static int yw__sc_p2_on_cap_set_opt(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_p2_t *pstSc = g_pstYwScP2Active;
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  uint8 u8Key = 0u;
  uint8 u8Bool = 0u;
  char acHotkey[64] = {0};
  char acPath[YW__P2_PATH_MAX] = {0};
  bool_t bHasKey = DM_FALSE;
  bool_t bHasBool = DM_FALSE;
  bool_t bHasHk = DM_FALSE;
  bool_t bHasPath = DM_FALSE;
  yw_cfg_st stNext;
  uint8 au8Resp[32];
  dm_tlv_wr_st stWr;
  int iNext = 0;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSc) || (NULL == pstMsg) || (NULL == pstSc->pstCfg))
  {
    return DM_INVALID;
  }
  dm_tlv_rd_init(&stRd, pstMsg->pu8Data, (size_t)pstMsg->u32Len);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    if (YW_T_P2_OPT_KEY == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_u8(&stItem, &u8Key))
      {
        iNext = -1;
        break;
      }
      bHasKey = DM_TRUE;
    }
    else if (YW_T_P2_BOOL_VAL == stItem.u16Tag)
    {
      if ((1 != dm_tlv_as_u8(&stItem, &u8Bool)) || (u8Bool > 1u))
      {
        iNext = -1;
        break;
      }
      bHasBool = DM_TRUE;
    }
    else if (YW_T_CAP_HOTKEY_STR == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_cstr(&stItem, acHotkey, sizeof(acHotkey)))
      {
        iNext = -1;
        break;
      }
      bHasHk = DM_TRUE;
    }
    else if (YW_T_SHARE_PATH == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_cstr(&stItem, acPath, sizeof(acPath)))
      {
        iNext = -1;
        break;
      }
      bHasPath = DM_TRUE;
    }
  }
  if ((iNext < 0) || (DM_FALSE == bHasKey))
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }

  stNext = *pstSc->pstCfg;
  if (((uint8)YW_P2_OPT_CAP_ENABLED == u8Key) && (DM_TRUE == bHasBool))
  {
    stNext.bCapEnabled = (0u != u8Bool) ? DM_TRUE : DM_FALSE;
  }
  else if (((uint8)YW_P2_OPT_CAP_HOTKEY == u8Key) && (DM_TRUE == bHasHk))
  {
    yw_str_copy(stNext.acCapHotkey, sizeof(stNext.acCapHotkey), acHotkey);
  }
  else if (((uint8)YW_P2_OPT_CAP_DIR == u8Key) && (DM_TRUE == bHasPath))
  {
    yw_str_copy(stNext.acCapSaveDir, sizeof(stNext.acCapSaveDir), acPath);
  }
  else
  {
    yw_cfg_wipe(&stNext);
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }

  iRc = yw__sc_p2_commit_cfg(pstSc, &stNext);
  yw_cfg_wipe(&stNext);
  if (DM_SUCCESS != iRc)
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, iRc, NULL, 0u);
    return DM_SUCCESS;
  }
  if (((uint8)YW_P2_OPT_CAP_DIR == u8Key) && (NULL != pstSc->pstSup))
  {
    (void)yw_p2_sup_set_extra_arg(pstSc->pstSup, YW_P2_SLOT_CAPTURE, "--save-dir",
                                  pstSc->pstCfg->acCapSaveDir);
  }
  if (((uint8)YW_P2_OPT_CAP_ENABLED == u8Key) && (0u == u8Bool))
  {
    (void)yw_p2_sup_stop(pstSc->pstSup, YW_P2_SLOT_CAPTURE);
  }
  else
  {
    (void)yw__sc_p2_forward_req(pstSc, pstMsg, YW_P2_SLOT_CAPTURE, YW_P2_PROXY_FIRE_FORGET);
  }

  dm_tlv_wr_init(&stWr, au8Resp, sizeof(au8Resp));
  (void)dm_tlv_put_u32(&stWr, YW_T_CFG_VER, pstSc->pstCfg->u32Version);
  yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, DM_SUCCESS, &stWr);
  return DM_SUCCESS;
}

/* ============================ 互联与截图代理 Op 处理器 ============================ */

static int yw__sc_p2_on_share_proxy(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_p2_t *pstSc = g_pstYwScP2Active;

  if ((NULL == pstSc) || (NULL == pstMsg))
  {
    return DM_INVALID;
  }
  return yw__sc_p2_forward_req(pstSc, pstMsg, YW_P2_SLOT_SHARE, YW_P2_PROXY_RAW);
}

static int yw__sc_p2_on_share_send_files(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_p2_t *pstSc = g_pstYwScP2Active;
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  char acItemPath[YW__P2_SHARE_PATH_ITEM_MAX + 1u] = {0};
  char acManifest[YW__P2_PATH_MAX] = {0};
  uint32 u32PathCnt = 0u;
  uint32 u32ManifestCnt = 0u;
  int iNext = 0;

  if ((NULL == pstSc) || (NULL == pstMsg))
  {
    return DM_INVALID;
  }
  dm_tlv_rd_init(&stRd, pstMsg->pu8Data, (size_t)pstMsg->u32Len);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    if (YW_T_SHARE_PATH == stItem.u16Tag)
    {
      u32PathCnt++;
      if (u32PathCnt > YW_IPC_SHARE_PATH_MAX)
      {
        (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_RANGE, NULL, 0u);
        return DM_SUCCESS;
      }
      if ((1 != dm_tlv_as_cstr(&stItem, acItemPath, sizeof(acItemPath))) ||
          (DM_FALSE == yw__sc_p2_path_safe(acItemPath, YW__P2_SHARE_PATH_ITEM_MAX)))
      {
        (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, YW_ERR_SHARE_PATH_UNSAFE, NULL,
                               0u);
        return DM_SUCCESS;
      }
    }
    else if (YW_T_P2_MANIFEST_PATH == stItem.u16Tag)
    {
      u32ManifestCnt++;
      if (u32ManifestCnt > 1u)
      {
        (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
        return DM_SUCCESS;
      }
      if ((1 != dm_tlv_as_cstr(&stItem, acManifest, sizeof(acManifest))) ||
          (DM_FALSE == yw__sc_p2_manifest_path_safe(pstSc->acRunDir, acManifest)))
      {
        (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, YW_ERR_SHARE_PATH_UNSAFE, NULL,
                               0u);
        return DM_SUCCESS;
      }
    }
  }
  if ((iNext < 0) || ((u32PathCnt > 0u) && (u32ManifestCnt > 0u)) ||
      ((0u == u32PathCnt) && (0u == u32ManifestCnt)))
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }
  return yw__sc_p2_forward_req(pstSc, pstMsg, YW_P2_SLOT_SHARE, YW_P2_PROXY_RAW);
}

static int yw__sc_p2_on_cap_trigger(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_p2_t *pstSc = g_pstYwScP2Active;
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  yw_p2_state_et eState = YW_P2_STATE_STOPPED;
  int iNext = 0;

  if ((NULL == pstSc) || (NULL == pstMsg))
  {
    return DM_INVALID;
  }
  if ((NULL != pstSc->pstCfg) && (DM_FALSE == pstSc->pstCfg->bCapEnabled))
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_PERM, NULL, 0u);
    return DM_SUCCESS;
  }
  dm_tlv_rd_init(&stRd, pstMsg->pu8Data, (size_t)pstMsg->u32Len);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    if (YW_T_CAP_MODE == stItem.u16Tag)
    {
      uint8 u8Mode = 0u;
      if ((1 != dm_tlv_as_u8(&stItem, &u8Mode)) || (u8Mode < (uint8)YW_CAP_MODE_SHOT) ||
          (u8Mode > (uint8)YW_CAP_MODE_OCR))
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

  (void)yw_p2_sup_get_state(pstSc->pstSup, YW_P2_SLOT_CAPTURE, &eState, NULL, NULL);
  if ((YW_P2_STATE_READY == eState) &&
      (DM_CONN_ID_INVALID != pstSc->au64WorkerConn[YW_P2_SLOT_CAPTURE]))
  {
    return yw__sc_p2_forward_req(pstSc, pstMsg, YW_P2_SLOT_CAPTURE, YW_P2_PROXY_RAW);
  }
  return yw__sc_p2_proxy_ensure_forward(pstSc, pstMsg, YW_P2_SLOT_CAPTURE);
}

static int yw__sc_p2_on_cap_abort(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_p2_t *pstSc = g_pstYwScP2Active;
  yw_p2_state_et eState = YW_P2_STATE_STOPPED;
  uint8 au8Resp[32];
  dm_tlv_wr_st stWr;

  if ((NULL == pstSc) || (NULL == pstMsg))
  {
    return DM_INVALID;
  }
  (void)yw_p2_sup_get_state(pstSc->pstSup, YW_P2_SLOT_CAPTURE, &eState, NULL, NULL);
  if ((YW_P2_STATE_READY == eState) &&
      (DM_CONN_ID_INVALID != pstSc->au64WorkerConn[YW_P2_SLOT_CAPTURE]))
  {
    return yw__sc_p2_forward_req(pstSc, pstMsg, YW_P2_SLOT_CAPTURE, YW_P2_PROXY_RAW);
  }
  dm_tlv_wr_init(&stWr, au8Resp, sizeof(au8Resp));
  (void)dm_tlv_put_u16(&stWr, YW_T_CAP_PIN_CNT, pstSc->u16CapPinCnt);
  yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, DM_SUCCESS, &stWr);
  return DM_SUCCESS;
}

/* ============================ 系统辅助 Op 处理器 ============================ */

static int yw__sc_p2_parse_bool_req(dm_in const dm_link_msg_st *pstMsg, dm_out bool_t *pbOut)
{
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  uint8 u8Val = 0u;
  bool_t bHas = DM_FALSE;
  int iNext = 0;

  dm_tlv_rd_init(&stRd, pstMsg->pu8Data, (size_t)pstMsg->u32Len);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    if (YW_T_P2_BOOL_VAL == stItem.u16Tag)
    {
      if ((1 != dm_tlv_as_u8(&stItem, &u8Val)) || (u8Val > 1u))
      {
        return DM_INVALID;
      }
      bHas = DM_TRUE;
    }
  }
  if ((iNext < 0) || (DM_FALSE == bHas))
  {
    return DM_INVALID;
  }
  *pbOut = (0u != u8Val) ? DM_TRUE : DM_FALSE;
  return DM_SUCCESS;
}

static int yw__sc_p2_on_sys_caps_nodelay(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_p2_t *pstSc = g_pstYwScP2Active;
  bool_t bEnable = DM_FALSE;
  yw_cfg_st stNext;
  uint8 au8Resp[32];
  dm_tlv_wr_st stWr;
  int iRc = DM_SUCCESS;
  int iPlatRc = DM_SUCCESS;

  if ((NULL == pstSc) || (NULL == pstMsg) || (NULL == pstSc->pstCfg))
  {
    return DM_INVALID;
  }
  if (DM_SUCCESS != yw__sc_p2_parse_bool_req(pstMsg, &bEnable))
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }
  stNext = *pstSc->pstCfg;
  stNext.bSysCapsNoDelay = bEnable;
  iRc = yw__sc_p2_commit_cfg(pstSc, &stNext);
  yw_cfg_wipe(&stNext);
  if (DM_SUCCESS != iRc)
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, iRc, NULL, 0u);
    return DM_SUCCESS;
  }

  iPlatRc = yw_plat_proc_set_caps_no_delay(bEnable);
  if ((DM_SUCCESS != iPlatRc) && (DM_UNSUPPORTED != iPlatRc))
  {
    DM_LOG_WARN("caps_no_delay apply returned %d", iPlatRc);
  }
  dm_tlv_wr_init(&stWr, au8Resp, sizeof(au8Resp));
  (void)dm_tlv_put_u32(&stWr, YW_T_CFG_VER, pstSc->pstCfg->u32Version);
  (void)dm_tlv_put_u8(&stWr, YW_T_P2_BOOL_VAL, (DM_TRUE == bEnable) ? 1u : 0u);
  yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, DM_SUCCESS, &stWr);
  return DM_SUCCESS;
}

static int yw__sc_p2_on_sys_autostart(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_p2_t *pstSc = g_pstYwScP2Active;
  bool_t bEnable = DM_FALSE;
  yw_cfg_st stNext;
  yw_p2_state_et eShareSt = YW_P2_STATE_STOPPED;
  uint8 au8Resp[32];
  dm_tlv_wr_st stWr;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSc) || (NULL == pstMsg) || (NULL == pstSc->pstCfg))
  {
    return DM_INVALID;
  }
  if (DM_SUCCESS != yw__sc_p2_parse_bool_req(pstMsg, &bEnable))
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }
  stNext = *pstSc->pstCfg;
  stNext.bSysAutostart = bEnable;
  iRc = yw__sc_p2_commit_cfg(pstSc, &stNext);
  yw_cfg_wipe(&stNext);
  if (DM_SUCCESS != iRc)
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, iRc, NULL, 0u);
    return DM_SUCCESS;
  }

  if (DM_TRUE == pstSc->bApplyAutostart)
  {
    int iPlatRc = yw_plat_proc_set_tools_autostart(bEnable, NULL);
    if ((DM_SUCCESS != iPlatRc) && (DM_UNSUPPORTED != iPlatRc))
    {
      DM_LOG_WARN("tools autostart apply returned %d", iPlatRc);
    }
  }

  /* 广播 P2 状态变更通知外壳同步状态 */
  (void)yw_p2_sup_get_state(pstSc->pstSup, YW_P2_SLOT_SHARE, &eShareSt, NULL, NULL);
  yw_sc_p2_on_sup_state(pstSc, YW_P2_SLOT_SHARE, eShareSt, DM_OK);

  dm_tlv_wr_init(&stWr, au8Resp, sizeof(au8Resp));
  (void)dm_tlv_put_u32(&stWr, YW_T_CFG_VER, pstSc->pstCfg->u32Version);
  (void)dm_tlv_put_u8(&stWr, YW_T_P2_BOOL_VAL, (DM_TRUE == bEnable) ? 1u : 0u);
  yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, DM_SUCCESS, &stWr);
  return DM_SUCCESS;
}

/* ============================ 反向 NOTIFY 白名单强校验 ============================ */

static int yw__sc_p2_on_worker_notify(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_p2_t *pstSc = g_pstYwScP2Active;
  yw_p2_slot_et eExpectSlot = YW_P2_SLOT_SHARE;
  dm_conn_id_t u64ExpectConn = DM_CONN_ID_INVALID;

  if ((NULL == pstSc) || (NULL == pstMsg))
  {
    return DM_INVALID;
  }
  eExpectSlot = (YW_TOPIC_CAPTURE_EVENT == pstMsg->u16ID) ? YW_P2_SLOT_CAPTURE : YW_P2_SLOT_SHARE;
  u64ExpectConn = pstSc->au64WorkerConn[eExpectSlot];

  /* 第一行强制白名单鉴权：严防面板或未认证客户端伪造 ask 入组弹窗与事件 */
  if ((DM_CONN_ID_INVALID == u64ExpectConn) || (pstMsg->u64ConnID != u64ExpectConn))
  {
    DM_LOG_WARN("reject forged worker notify topic=0x%04x conn=%llu expected=%llu",
                (unsigned int)pstMsg->u16ID, (unsigned long long)pstMsg->u64ConnID,
                (unsigned long long)u64ExpectConn);
    return DM_PERM;
  }

  yw__sc_p2_update_mirror(pstSc, pstMsg->u16ID, pstMsg->pu8Data, pstMsg->u32Len);
  (void)dm_link_publish(pstMsg->u16ID, pstMsg->pu8Data, pstMsg->u32Len);
  return DM_SUCCESS;
}

/* ============================ 公开生命周期与桥接接口 ============================ */

static void yw__sc_p2_register_routes(void)
{
  /* P2 总管 (3) */
  (void)dm_link_request_register(YW_OP_P2_WORKER_HELLO, yw__sc_p2_on_worker_hello, NULL, NULL);
  (void)dm_link_request_register(YW_OP_P2_WORKER_SHUTDOWN, yw__sc_p2_on_worker_shutdown_in, NULL,
                                 NULL);
  (void)dm_link_request_register(YW_OP_P2_GET_STATE, yw__sc_p2_on_get_state, NULL, NULL);

  /* P2 互联 (11) */
  (void)dm_link_request_register(YW_OP_SHARE_SET_ENABLED, yw__sc_p2_on_share_set_enabled, NULL,
                                 NULL);
  (void)dm_link_request_register(YW_OP_SHARE_SET_OPT, yw__sc_p2_on_share_set_opt, NULL, NULL);
  (void)dm_link_request_register(YW_OP_SHARE_GET_SNAPSHOT, yw__sc_p2_on_share_proxy, NULL, NULL);
  (void)dm_link_request_register(YW_OP_SHARE_JOIN, yw__sc_p2_on_share_proxy, NULL, NULL);
  (void)dm_link_request_register(YW_OP_SHARE_CONFIRM, yw__sc_p2_on_share_proxy, NULL, NULL);
  (void)dm_link_request_register(YW_OP_SHARE_RENEW_CODE, yw__sc_p2_on_share_proxy, NULL, NULL);
  (void)dm_link_request_register(YW_OP_SHARE_FORGET, yw__sc_p2_on_share_proxy, NULL, NULL);
  (void)dm_link_request_register(YW_OP_SHARE_PLACE, yw__sc_p2_on_share_proxy, NULL, NULL);
  (void)dm_link_request_register(YW_OP_SHARE_SEND_FILES, yw__sc_p2_on_share_send_files, NULL, NULL);
  (void)dm_link_request_register(YW_OP_SHARE_CANCEL_XFER, yw__sc_p2_on_share_proxy, NULL, NULL);
  (void)dm_link_request_register(YW_OP_SHARE_CLIP_PUSH, yw__sc_p2_on_share_proxy, NULL, NULL);

  /* P2 截图 (3) */
  (void)dm_link_request_register(YW_OP_CAPTURE_TRIGGER, yw__sc_p2_on_cap_trigger, NULL, NULL);
  (void)dm_link_request_register(YW_OP_CAPTURE_SET_OPT, yw__sc_p2_on_cap_set_opt, NULL, NULL);
  (void)dm_link_request_register(YW_OP_CAPTURE_ABORT, yw__sc_p2_on_cap_abort, NULL, NULL);

  /* P2 系统项 (2) */
  (void)dm_link_request_register(YW_OP_SYS_SET_CAPS_NODELAY, yw__sc_p2_on_sys_caps_nodelay, NULL,
                                 NULL);
  (void)dm_link_request_register(YW_OP_SYS_SET_AUTOSTART, yw__sc_p2_on_sys_autostart, NULL, NULL);

  /* 反向 NOTIFY 白名单监听 (3) */
  (void)dm_link_notify_register(YW_TOPIC_SHARE_EVENT, yw__sc_p2_on_worker_notify, NULL, NULL);
  (void)dm_link_notify_register(YW_TOPIC_SHARE_XFER, yw__sc_p2_on_worker_notify, NULL, NULL);
  (void)dm_link_notify_register(YW_TOPIC_CAPTURE_EVENT, yw__sc_p2_on_worker_notify, NULL, NULL);
  return;
}

int yw_sc_p2_create(dm_in const yw_sc_p2_opt_st *pstOpt, dm_out yw_sc_p2_t **ppstOut)
{
  yw_sc_p2_t *pstSc = NULL;
  int iRc = DM_SUCCESS;

  if ((NULL == pstOpt) || (NULL == ppstOut) || (NULL == pstOpt->pstCfg) || (NULL == pstOpt->pstSup))
  {
    return DM_INVALID;
  }
  *ppstOut = NULL;

  pstSc = (yw_sc_p2_t *)dm_calloc_tag(1u, sizeof(yw_sc_p2_t), YW_MEM_TAG_P2);
  if (NULL == pstSc)
  {
    return DM_ALLOC;
  }
  yw_str_copy(pstSc->acCfgPath, sizeof(pstSc->acCfgPath), pstOpt->pcCfgPath);
  yw_str_copy(pstSc->acRunDir, sizeof(pstSc->acRunDir), pstOpt->pcRunDir);
  pstSc->pstCfg = pstOpt->pstCfg;
  pstSc->pstSup = pstOpt->pstSup;
  pstSc->bToolsOnlyCfg = pstOpt->bToolsOnlyCfg;
  pstSc->bApplyAutostart = pstOpt->bApplyAutostart;

  iRc = yw__sc_p2_proxy_init(pstSc);
  if (DM_SUCCESS != iRc)
  {
    dm_free_tag(pstSc);
    return iRc;
  }

  g_pstYwScP2Active = pstSc;
  yw__sc_p2_register_routes();

  *ppstOut = pstSc;
  return DM_SUCCESS;
}

void yw_sc_p2_destroy(dm_io yw_sc_p2_t *pstSc)
{
  if (NULL == pstSc)
  {
    return;
  }
  if (g_pstYwScP2Active == pstSc)
  {
    g_pstYwScP2Active = NULL;
  }
  yw__sc_p2_proxy_cleanup(pstSc);
  dm_free_tag(pstSc);
  return;
}

static void yw__sc_p2_on_shutdown_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  (void)pstResp;
  (void)pvUser;
  return;
}

void yw_sc_p2_send_shutdown(dm_io yw_sc_p2_t *pstSc, dm_in yw_p2_slot_et eSlot,
                            dm_in uint64 u64Token)
{
  uint8 au8Body[16];
  dm_tlv_wr_st stWr;
  dm_link_req_opt_st stOpt;

  if ((NULL == pstSc) || (DM_CONN_ID_INVALID == u64Token) || (eSlot >= YW_P2_SLOT_MAX))
  {
    return;
  }
  dm_tlv_wr_init(&stWr, au8Body, sizeof(au8Body));
  (void)dm_tlv_put_u8(&stWr, YW_T_P2_SLOT, (uint8)eSlot);
  if (!dm_tlv_wr_ok(&stWr))
  {
    return;
  }
  /* 直发控制面停机请求，绝不占用 64 槽面板代理表，满槽时仍 100% 送达 */
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.u64ConnID = (dm_conn_id_t)u64Token;
  stOpt.u16OpID = (uint16)YW_OP_P2_WORKER_SHUTDOWN;
  stOpt.u32TimeoutMs = YW_P2_STOP_TIMEOUT_MS;
  stOpt.pvData = au8Body;
  stOpt.u32Len = (uint32)dm_tlv_wr_len(&stWr);
  stOpt.pfOnResp = yw__sc_p2_on_shutdown_resp;
  (void)dm_link_request(&stOpt);
  return;
}

void yw_sc_p2_on_sup_state(dm_io yw_sc_p2_t *pstSc, dm_in yw_p2_slot_et eSlot,
                           dm_in yw_p2_state_et eState, dm_in int32 i32Err)
{
  uint8 au8Buf[128];
  dm_tlv_wr_st stWr;
  int64 i64Pid = 0;

  if ((NULL == pstSc) || (eSlot >= YW_P2_SLOT_MAX))
  {
    return;
  }
  if (YW_P2_STATE_STOPPED == eState)
  {
    pstSc->au64WorkerConn[eSlot] = DM_CONN_ID_INVALID;
    if (YW_P2_SLOT_CAPTURE == eSlot)
    {
      pstSc->u16CapWarmSec = 0u;
      pstSc->u16CapPinCnt = 0u;
    }
  }
  if (NULL != pstSc->pstSup)
  {
    (void)yw_p2_sup_get_state(pstSc->pstSup, eSlot, NULL, &i64Pid, NULL);
  }
  pstSc->u64StateSeq++;

  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u8(&stWr, YW_T_P2_SLOT, (uint8)eSlot);
  (void)dm_tlv_put_u8(&stWr, YW_T_P2_STATE, (uint8)eState);
  (void)dm_tlv_put_i64(&stWr, YW_T_P2_PID, i64Pid);
  (void)dm_tlv_put_u16(&stWr, YW_T_P2_WARM_SEC, pstSc->u16CapWarmSec);
  (void)dm_tlv_put_i32(&stWr, YW_T_ERR_CODE, i32Err);
  if (dm_tlv_wr_ok(&stWr))
  {
    (void)dm_link_publish(YW_TOPIC_P2_STATE, au8Buf, (uint32)dm_tlv_wr_len(&stWr));
  }
  return;
}
