/**
 ******************************************************************************
 * @file    yw_shell_p2.c
 * @brief   三端极薄外壳共用 P2 协议编解码与 RPC 实现（纯 C11 + dm_plug_static）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#include "yw_shell_p2.h"
#include <dm/tlv.h>
#include <stdlib.h>
#include <string.h>

#define YW__SP2_SNAP_BUF 73728u

typedef enum yw__sp2_ft
{ YW__FT_U8 = 1, YW__FT_U16, YW__FT_U32, YW__FT_I32, YW__FT_U64, YW__FT_I64, YW__FT_STR } yw__sp2_ft_et;

typedef struct yw__sp2_fld
{ uint16 u16Tag; uint8 u8Type; void *pvDst; size_t uCap; } yw__sp2_fld_st;

static void yw__sp2_cstr(const dm_tlv_item_st *pstIt, char *pcOut, size_t uCap)
{
  if ((NULL != pcOut) && (uCap > 0u) && (1 != dm_tlv_as_cstr(pstIt, pcOut, uCap)))
  {
    size_t uN = (pstIt->u32Len < (uCap - 1u)) ? (size_t)pstIt->u32Len : (uCap - 1u);
    (void)(uN ? memcpy(pcOut, pstIt->pu8Val, uN) : NULL);
    pcOut[uN] = '\0';
  }
}

static void yw__sp2_apply(const dm_tlv_item_st *pstIt, const yw__sp2_fld_st *pF, size_t uN)
{
  size_t i = 0u;
  for (i = 0u; i < uN; i++)
  {
    if ((pF[i].u16Tag != pstIt->u16Tag) || (NULL == pF[i].pvDst))
      continue;
    if (YW__FT_U8 == pF[i].u8Type)
      (void)dm_tlv_as_u8(pstIt, (uint8 *)pF[i].pvDst);
    else if (YW__FT_U16 == pF[i].u8Type)
      (void)dm_tlv_as_u16(pstIt, (uint16 *)pF[i].pvDst);
    else if (YW__FT_U32 == pF[i].u8Type)
      (void)dm_tlv_as_u32(pstIt, (uint32 *)pF[i].pvDst);
    else if (YW__FT_I32 == pF[i].u8Type)
      (void)dm_tlv_as_i32(pstIt, (int32 *)pF[i].pvDst);
    else if (YW__FT_U64 == pF[i].u8Type)
      (void)dm_tlv_as_u64(pstIt, (uint64 *)pF[i].pvDst);
    else if (YW__FT_I64 == pF[i].u8Type)
      (void)dm_tlv_as_i64(pstIt, (int64 *)pF[i].pvDst);
    else if (YW__FT_STR == pF[i].u8Type)
      yw__sp2_cstr(pstIt, (char *)pF[i].pvDst, pF[i].uCap);
    return;
  }
}

static void yw__sp2_unpack(const uint8 *pB, size_t uL, const yw__sp2_fld_st *pF, size_t uN)
{
  dm_tlv_rd_st r;
  dm_tlv_item_st it;
  dm_tlv_rd_init(&r, pB, uL);
  while (1 == dm_tlv_next(&r, &it))
    yw__sp2_apply(&it, pF, uN);
}

static int yw__sp2_call(yw_shell_ipc_t *pI, uint16 uOp, const dm_tlv_wr_st *pW, uint8 *pR,
                        size_t uCap, size_t *pRL, int32 *pSt, uint32 uMs)
{
  yw_shell_rpc_io_st s;
  int rc = DM_PLUG_ERR_ARG;
  if ((NULL == pI) || ((NULL != pW) && !dm_tlv_wr_ok(pW)))
    return DM_PLUG_ERR_ARG;
  memset(&s, 0, sizeof(s));
  s.u16OpID = uOp;
  s.pu8Req = pW ? pW->pu8Buf : NULL;
  s.uReqLen = pW ? dm_tlv_wr_len(pW) : 0u;
  s.pu8RespBuf = pR;
  s.uRespCap = uCap;
  s.u32TimeoutMs = uMs ? uMs : YW_SHELL_P2_TIMEOUT_MS;
  rc = yw_shell_ipc_call(pI, &s);
  (void)(pRL ? (*pRL = s.uRespLen) : 0u);
  (void)(pSt ? (*pSt = s.i32RespStatus) : 0);
  return rc;
}

int yw_shell_p2_get_state(yw_shell_ipc_t *pI, uint8 uRole, yw_shell_p2_state_st *pS, char *pSnap,
                          size_t uCap, int32 *pSt, uint32 uMs)
{
  uint8 aQ[16], *pR = (uint8 *)malloc(YW__SP2_SNAP_BUF), uSlot = 0xFFu, uPIdx = 0u;
  dm_tlv_wr_st w;
  dm_tlv_rd_st r;
  dm_tlv_item_st it;
  size_t uRL = 0u;
  int32 iSt = 0;
  int rc = pR ? DM_PLUG_OK : DM_PLUG_ERR_QUEUE;
  (void)(pS ? memset(pS, 0, sizeof(*pS)) : NULL);
  (void)((pSnap && uCap) ? (pSnap[0] = '\0') : '\0');
  if (NULL == pR)
    return DM_PLUG_ERR_QUEUE;
  dm_tlv_wr_init(&w, aQ, sizeof(aQ));
  (void)dm_tlv_put_u8(&w, YW_T_CLIENT_ROLE, uRole);
  rc = yw__sp2_call(pI, YW_OP_P2_GET_STATE, &w, pR, YW__SP2_SNAP_BUF, &uRL, &iSt, uMs);
  (void)(pSt ? (*pSt = iSt) : 0);
  if ((DM_PLUG_OK == rc) && (0 == iSt) && (uRL > 0u))
  {
    const yw__sp2_fld_st aF[] = {
        {YW_T_SHARE_SNAPSHOT_JSON, YW__FT_STR, pSnap, uCap},
        {YW_T_STATE_SEQ, YW__FT_U64, pS ? &pS->u64StateSeq : NULL, 0u},
        {YW_T_P2_WARM_SEC, YW__FT_U16, pS ? &pS->u16CapWarmSec : NULL, 0u},
        {YW_T_CAP_PIN_CNT, YW__FT_U16, pS ? &pS->u16CapPinCnt : NULL, 0u},
        {YW_T_P2_BOOL_VAL, YW__FT_U8, pS ? &pS->u8Flags : NULL, 0u},
        {YW_T_SHARE_PORT, YW__FT_U16, pS ? &pS->u16SharePort : NULL, 0u},
        {YW_T_SHARE_KM_TRUSTED, YW__FT_U8, pS ? &pS->u8ShareKmTrusted : NULL, 0u},
        {YW_T_CAP_HOTKEY_STR, YW__FT_STR, pS ? pS->acCapHotkey : NULL, 64u},
        {YW_T_SHARE_IP, YW__FT_STR, pS ? pS->acShareIp : NULL, 64u},
        {YW_T_SHARE_CODE, YW__FT_STR, pS ? pS->acShareCode : NULL, 24u},
    };
    dm_tlv_rd_init(&r, pR, uRL);
    while (1 == dm_tlv_next(&r, &it))
    {
      if (YW_T_P2_SLOT == it.u16Tag)
        (void)dm_tlv_as_u8(&it, &uSlot);
      else if ((YW_T_P2_STATE == it.u16Tag) && pS)
        (void)dm_tlv_as_u8(&it, (0u == uSlot) ? &pS->u8ShareState : &pS->u8CapState);
      else if ((YW_T_P2_PID == it.u16Tag) && pS)
        (void)dm_tlv_as_i64(&it, (0u == uSlot) ? &pS->i64SharePid : &pS->i64CapPid);
      else if ((YW_T_SHARE_PATH == it.u16Tag) && pS)
        yw__sp2_cstr(&it, (0u == uPIdx++) ? pS->acShareRecvDir : pS->acCapSaveDir,
                     YW_SHELL_P2_PATH_MAX);
      else
        yw__sp2_apply(&it, aF, sizeof(aF) / sizeof(aF[0]));
    }
  }
  free(pR);
  return rc;
}

int yw_shell_p2_set_bool_op(yw_shell_ipc_t *pI, uint16 uOp, uint8 uVal, uint8 *pOutSt,
                            uint32 *pVer, int32 *pSt, uint32 uMs)
{
  uint8 aQ[16], aR[64];
  dm_tlv_wr_st w;
  size_t uRL = 0u;
  const yw__sp2_fld_st aF[] = {{YW_T_P2_STATE, YW__FT_U8, pOutSt, 0u},
                               {YW_T_CFG_VER, YW__FT_U32, pVer, 0u}};
  dm_tlv_wr_init(&w, aQ, sizeof(aQ));
  (void)dm_tlv_put_u8(&w, YW_T_P2_BOOL_VAL, uVal ? 1u : 0u);
  int rc = yw__sp2_call(pI, uOp, &w, aR, sizeof(aR), &uRL, pSt, uMs);
  if ((DM_PLUG_OK == rc) && uRL)
    yw__sp2_unpack(aR, uRL, aF, 2u);
  return rc;
}

int yw_shell_p2_set_opt(yw_shell_ipc_t *pI, uint16 uOp, uint8 uKey, uint8 uBool, const char *pStr,
                        uint32 *pVer, int32 *pSt, uint32 uMs)
{
  uint8 aQ[YW_SHELL_P2_PATH_MAX + 32u], aR[32];
  dm_tlv_wr_st w;
  size_t uRL = 0u;
  const yw__sp2_fld_st aF[] = {{YW_T_CFG_VER, YW__FT_U32, pVer, 0u}};
  dm_tlv_wr_init(&w, aQ, sizeof(aQ));
  (void)dm_tlv_put_u8(&w, YW_T_P2_OPT_KEY, uKey);
  if (NULL != pStr)
    (void)dm_tlv_put_str(&w, (YW_P2_OPT_CAP_HOTKEY == uKey) ? YW_T_CAP_HOTKEY_STR : YW_T_SHARE_PATH,
                         pStr);
  else
    (void)dm_tlv_put_u8(&w, YW_T_P2_BOOL_VAL, uBool ? 1u : 0u);
  int rc = yw__sp2_call(pI, uOp, &w, aR, sizeof(aR), &uRL, pSt, uMs);
  if ((DM_PLUG_OK == rc) && uRL)
    yw__sp2_unpack(aR, uRL, aF, 1u);
  return rc;
}

int yw_shell_p2_share_get_snapshot(yw_shell_ipc_t *pI, uint8 *pKm, char *pCode, size_t uCodeCap,
                                   char *pSnap, size_t uSnapCap, int32 *pSt, uint32 uMs)
{
  uint8 *pR = (uint8 *)malloc(YW__SP2_SNAP_BUF);
  size_t uRL = 0u;
  int32 iSt = 0;
  const yw__sp2_fld_st aF[] = {{YW_T_SHARE_KM_TRUSTED, YW__FT_U8, pKm, 0u},
                               {YW_T_SHARE_CODE, YW__FT_STR, pCode, uCodeCap},
                               {YW_T_SHARE_SNAPSHOT_JSON, YW__FT_STR, pSnap, uSnapCap}};
  if (NULL == pR)
    return DM_PLUG_ERR_QUEUE;
  (void)((pCode && uCodeCap) ? (pCode[0] = '\0') : '\0');
  (void)((pSnap && uSnapCap) ? (pSnap[0] = '\0') : '\0');
  int rc = yw__sp2_call(pI, YW_OP_SHARE_GET_SNAPSHOT, NULL, pR, YW__SP2_SNAP_BUF, &uRL, &iSt, uMs);
  (void)(pSt ? (*pSt = iSt) : 0);
  if ((DM_PLUG_OK == rc) && (0 == iSt) && uRL)
    yw__sp2_unpack(pR, uRL, aF, 3u);
  free(pR);
  return rc;
}

int yw_shell_p2_share_join(yw_shell_ipc_t *pI, const char *pIp, uint16 uPort, const char *pCode,
                           int32 *pSt, uint32 uMs)
{
  uint8 aQ[160], aR[32];
  dm_tlv_wr_st w;
  if ((NULL == pIp) || (NULL == pCode))
    return DM_PLUG_ERR_ARG;
  dm_tlv_wr_init(&w, aQ, sizeof(aQ));
  (void)dm_tlv_put_str(&w, YW_T_SHARE_IP, pIp);
  (void)dm_tlv_put_u16(&w, YW_T_SHARE_PORT, uPort);
  (void)dm_tlv_put_str(&w, YW_T_SHARE_CODE, pCode);
  return yw__sp2_call(pI, YW_OP_SHARE_JOIN, &w, aR, sizeof(aR), NULL, pSt, uMs);
}

int yw_shell_p2_share_confirm(yw_shell_ipc_t *pI, const char *pId, uint8 uAllow, int32 *pSt,
                              uint32 uMs)
{
  uint8 aQ[96], aR[32];
  dm_tlv_wr_st w;
  if (NULL == pId)
    return DM_PLUG_ERR_ARG;
  dm_tlv_wr_init(&w, aQ, sizeof(aQ));
  (void)dm_tlv_put_str(&w, YW_T_SHARE_PEER_ID, pId);
  (void)dm_tlv_put_u8(&w, YW_T_P2_BOOL_VAL, uAllow ? 1u : 0u);
  return yw__sp2_call(pI, YW_OP_SHARE_CONFIRM, &w, aR, sizeof(aR), NULL, pSt, uMs);
}

int yw_shell_p2_share_renew_code(yw_shell_ipc_t *pI, char *pCode, size_t uCap, int32 *pSt,
                                 uint32 uMs)
{
  uint8 aR[64];
  size_t uRL = 0u;
  const yw__sp2_fld_st aF[] = {{YW_T_SHARE_CODE, YW__FT_STR, pCode, uCap}};
  (void)((pCode && uCap) ? (pCode[0] = '\0') : '\0');
  int rc = yw__sp2_call(pI, YW_OP_SHARE_RENEW_CODE, NULL, aR, sizeof(aR), &uRL, pSt, uMs);
  if ((DM_PLUG_OK == rc) && uRL)
    yw__sp2_unpack(aR, uRL, aF, 1u);
  return rc;
}

int yw_shell_p2_share_forget(yw_shell_ipc_t *pI, const char *pId, int32 *pSt, uint32 uMs)
{
  uint8 aQ[96], aR[32];
  dm_tlv_wr_st w;
  if (NULL == pId)
    return DM_PLUG_ERR_ARG;
  dm_tlv_wr_init(&w, aQ, sizeof(aQ));
  (void)dm_tlv_put_str(&w, YW_T_SHARE_PEER_ID, pId);
  return yw__sp2_call(pI, YW_OP_SHARE_FORGET, &w, aR, sizeof(aR), NULL, pSt, uMs);
}

int yw_shell_p2_share_place(yw_shell_ipc_t *pI, const char *pId, int32 iGx, int32 iGy, int32 *pSt,
                            uint32 uMs)
{
  uint8 aQ[96], aR[32];
  dm_tlv_wr_st w;
  if (NULL == pId)
    return DM_PLUG_ERR_ARG;
  dm_tlv_wr_init(&w, aQ, sizeof(aQ));
  (void)dm_tlv_put_str(&w, YW_T_SHARE_PEER_ID, pId);
  (void)dm_tlv_put_i32(&w, YW_T_SHARE_GRID_X, iGx);
  (void)dm_tlv_put_i32(&w, YW_T_SHARE_GRID_Y, iGy);
  return yw__sp2_call(pI, YW_OP_SHARE_PLACE, &w, aR, sizeof(aR), NULL, pSt, uMs);
}

int yw_shell_p2_share_send_files(yw_shell_ipc_t *pI, const char *pId, const char *const *ppP,
                                 uint32 uCnt, uint32 *pXid, char *pErr, size_t uECap, int32 *pSt,
                                 uint32 uMs)
{
  size_t uNeed = 96u, uRL = 0u;
  uint32 i = 0u;
  uint8 *pQ = NULL, aR[320];
  dm_tlv_wr_st w;
  const yw__sp2_fld_st aF[] = {{YW_T_SHARE_XFER_ID, YW__FT_U32, pXid, 0u},
                               {YW_T_ERR_MSG, YW__FT_STR, pErr, uECap}};
  if ((NULL == pId) || (NULL == ppP) || (0u == uCnt) || (uCnt > YW_IPC_SHARE_PATH_MAX))
    return DM_PLUG_ERR_ARG;
  for (i = 0u; i < uCnt; i++)
  {
    if (NULL == ppP[i])
      return DM_PLUG_ERR_ARG;
    uNeed += strlen(ppP[i]) + 8u;
  }
  pQ = (uint8 *)malloc(uNeed);
  if (NULL == pQ)
    return DM_PLUG_ERR_QUEUE;
  dm_tlv_wr_init(&w, pQ, uNeed);
  (void)dm_tlv_put_str(&w, YW_T_SHARE_PEER_ID, pId);
  for (i = 0u; i < uCnt; i++)
    (void)dm_tlv_put_str(&w, YW_T_SHARE_PATH, ppP[i]);
  (void)((pErr && uECap) ? (pErr[0] = '\0') : '\0');
  int rc = yw__sp2_call(pI, YW_OP_SHARE_SEND_FILES, &w, aR, sizeof(aR), &uRL, pSt, uMs);
  free(pQ);
  if ((DM_PLUG_OK == rc) && uRL)
    yw__sp2_unpack(aR, uRL, aF, 2u);
  return rc;
}

int yw_shell_p2_share_cancel_xfer(yw_shell_ipc_t *pI, uint32 uXid, int32 *pSt, uint32 uMs)
{
  uint8 aQ[16], aR[32];
  dm_tlv_wr_st w;
  dm_tlv_wr_init(&w, aQ, sizeof(aQ));
  (void)dm_tlv_put_u32(&w, YW_T_SHARE_XFER_ID, uXid);
  return yw__sp2_call(pI, YW_OP_SHARE_CANCEL_XFER, &w, aR, sizeof(aR), NULL, pSt, uMs);
}

int yw_shell_p2_share_clip_push(yw_shell_ipc_t *pI, uint8 uKind, uint8 uBack, uint32 uCnt,
                                const uint8 *pD, uint32 uLen, uint64 uTot, uint32 *pNo, int32 *pSt,
                                uint32 uMs)
{
  uint8 *pQ = (uint8 *)malloc((size_t)uLen + 64u), aR[32];
  dm_tlv_wr_st w;
  size_t uRL = 0u;
  const yw__sp2_fld_st aF[] = {{YW_T_SHARE_CLIP_NO, YW__FT_U32, pNo, 0u}};
  if (NULL == pQ)
    return DM_PLUG_ERR_QUEUE;
  dm_tlv_wr_init(&w, pQ, (size_t)uLen + 64u);
  (void)dm_tlv_put_u8(&w, YW_T_SHARE_CLIP_KIND, uKind);
  (void)dm_tlv_put_u8(&w, YW_T_SHARE_CLIP_BACK, uBack);
  (void)dm_tlv_put_u32(&w, YW_T_SHARE_XFER_COUNT, uCnt);
  (void)dm_tlv_put_u64(&w, YW_T_TOTAL_BYTES, uTot ? uTot : (uint64)uLen);
  if ((NULL != pD) && (uLen > 0u))
    (void)dm_tlv_put_bytes(&w, YW_T_SHARE_CLIP_TEXT, pD, uLen);
  int rc = yw__sp2_call(pI, YW_OP_SHARE_CLIP_PUSH, &w, aR, sizeof(aR), &uRL, pSt, uMs);
  free(pQ);
  if ((DM_PLUG_OK == rc) && uRL)
    yw__sp2_unpack(aR, uRL, aF, 1u);
  return rc;
}

int yw_shell_p2_cap_trigger(yw_shell_ipc_t *pI, uint8 uMode, int32 *pSt, uint32 uMs)
{
  uint8 aQ[16], aR[32];
  dm_tlv_wr_st w;
  dm_tlv_wr_init(&w, aQ, sizeof(aQ));
  (void)dm_tlv_put_u8(&w, YW_T_CAP_MODE, uMode);
  return yw__sp2_call(pI, YW_OP_CAPTURE_TRIGGER, &w, aR, sizeof(aR), NULL, pSt, uMs ? uMs : 4000u);
}

int yw_shell_p2_cap_abort(yw_shell_ipc_t *pI, uint16 *pPin, int32 *pSt, uint32 uMs)
{
  uint8 aR[32];
  size_t uRL = 0u;
  const yw__sp2_fld_st aF[] = {{YW_T_CAP_PIN_CNT, YW__FT_U16, pPin, 0u}};
  int rc = yw__sp2_call(pI, YW_OP_CAPTURE_ABORT, NULL, aR, sizeof(aR), &uRL, pSt, uMs);
  if ((DM_PLUG_OK == rc) && uRL)
    yw__sp2_unpack(aR, uRL, aF, 1u);
  return rc;
}

int yw_shell_p2_decode_state_ev(const uint8 *pD, size_t uL, yw_shell_p2_state_ev_st *pO)
{
  if (NULL == pO)
    return DM_PLUG_ERR_ARG;
  memset(pO, 0, sizeof(*pO));
  const yw__sp2_fld_st aF[] = {{YW_T_P2_SLOT, YW__FT_U8, &pO->u8Slot, 0u},
                               {YW_T_P2_STATE, YW__FT_U8, &pO->u8State, 0u},
                               {YW_T_P2_PID, YW__FT_I64, &pO->i64Pid, 0u},
                               {YW_T_P2_WARM_SEC, YW__FT_U16, &pO->u16WarmSec, 0u},
                               {YW_T_ERR_CODE, YW__FT_I32, &pO->i32ErrCode, 0u}};
  yw__sp2_unpack(pD, uL, aF, 5u);
  return DM_PLUG_OK;
}

int yw_shell_p2_decode_share_ev(const uint8 *pD, size_t uL, yw_shell_share_ev_st *pO)
{
  dm_tlv_rd_st r;
  dm_tlv_item_st it;
  if (NULL == pO)
    return DM_PLUG_ERR_ARG;
  memset(pO, 0, sizeof(*pO));
  const yw__sp2_fld_st aF[] = {
      {YW_T_SHARE_EV_KIND, YW__FT_U8, &pO->u8Kind, 0u},
      {YW_T_SHARE_PEER_ID, YW__FT_STR, pO->acPeerId, sizeof(pO->acPeerId)},
      {YW_T_SHARE_PEER_NAME, YW__FT_STR, pO->acPeerName, sizeof(pO->acPeerName)},
      {YW_T_SHARE_IP, YW__FT_STR, pO->acIp, sizeof(pO->acIp)},
      {YW_T_SHARE_CODE, YW__FT_STR, pO->acCode, sizeof(pO->acCode)},
      {YW_T_SHARE_PORT, YW__FT_U16, &pO->u16Port, 0u},
      {YW_T_SHARE_JOIN_WHY, YW__FT_U8, &pO->u8Why, 0u},
      {YW_T_SHARE_PROTO_VER, YW__FT_U32, &pO->u32SelfVer, 0u},
      {YW_T_SHARE_PEER_VER, YW__FT_U32, &pO->u32PeerVer, 0u},
      {YW_T_SHARE_KM_TRUSTED, YW__FT_U8, &pO->u8KmTrusted, 0u},
      {YW_T_SHARE_CLIP_KIND, YW__FT_U8, &pO->u8ClipKind, 0u},
      {YW_T_SHARE_CLIP_BACK, YW__FT_U8, &pO->u8ClipBack, 0u},
      {YW_T_SHARE_CLIP_NO, YW__FT_U32, &pO->u32ClipNo, 0u}};
  dm_tlv_rd_init(&r, pD, uL);
  while (1 == dm_tlv_next(&r, &it))
  {
    if (YW_T_SHARE_CLIP_TEXT == it.u16Tag)
    {
      pO->pu8ClipData = it.pu8Val;
      pO->u32ClipLen = it.u32Len;
    }
    else
      yw__sp2_apply(&it, aF, sizeof(aF) / sizeof(aF[0]));
  }
  return DM_PLUG_OK;
}

int yw_shell_p2_decode_share_xfer(const uint8 *pD, size_t uL, yw_shell_share_xfer_ev_st *pO)
{
  if (NULL == pO)
    return DM_PLUG_ERR_ARG;
  memset(pO, 0, sizeof(*pO));
  const yw__sp2_fld_st aF[] = {{YW_T_SHARE_XFER_ID, YW__FT_U32, &pO->u32XferId, 0u},
                               {YW_T_SHARE_XFER_IS_SEND, YW__FT_U8, &pO->u8IsSend, 0u},
                               {YW_T_SHARE_XFER_STATE, YW__FT_U8, &pO->u8State, 0u},
                               {YW_T_ERR_CODE, YW__FT_I32, &pO->i32ErrCode, 0u},
                               {YW_T_SHARE_XFER_COUNT, YW__FT_U32, &pO->u32Count, 0u},
                               {YW_T_DONE_BYTES, YW__FT_U64, &pO->u64DoneBytes, 0u},
                               {YW_T_TOTAL_BYTES, YW__FT_U64, &pO->u64TotalBytes, 0u},
                               {YW_T_SHARE_PEER_ID, YW__FT_STR, pO->acPeerId, sizeof(pO->acPeerId)},
                               {YW_T_SHARE_XFER_TITLE, YW__FT_STR, pO->acTitle, sizeof(pO->acTitle)}};
  yw__sp2_unpack(pD, uL, aF, 9u);
  return DM_PLUG_OK;
}

int yw_shell_p2_decode_cap_ev(const uint8 *pD, size_t uL, yw_shell_cap_ev_st *pO)
{
  if (NULL == pO)
    return DM_PLUG_ERR_ARG;
  memset(pO, 0, sizeof(*pO));
  const yw__sp2_fld_st aF[] = {{YW_T_CAP_EV_KIND, YW__FT_U8, &pO->u8Kind, 0u},
                               {YW_T_CAP_PIN_CNT, YW__FT_U16, &pO->u16PinCnt, 0u},
                               {YW_T_P2_WARM_SEC, YW__FT_U16, &pO->u16WarmSec, 0u},
                               {YW_T_ERR_CODE, YW__FT_I32, &pO->i32ErrCode, 0u},
                               {YW_T_SHARE_PATH, YW__FT_STR, pO->acPath, sizeof(pO->acPath)}};
  yw__sp2_unpack(pD, uL, aF, 5u);
  return DM_PLUG_OK;
}
