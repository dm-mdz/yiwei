/**
 ******************************************************************************
 * @file    yw_share_xfer.c
 * @brief   互联流式文件传输实现（128KB 分块、4MB 滑动窗口背压、1.1x 空间校验与 BLAKE2b）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#define DM_LOG_MOD "yiwei.share.xfer"
#include "yw_share_xfer.h"
#include "../plat/yw_plat_safe_recv.h"
#include "../proto/yw_err.h"
#include "../proto/yw_ipc_proto.h"
#include <dm.h>
#include <dm/frame.h>
#include <dm/fs_util.h>
#include <dm/mem.h>
#include <stdio.h>
#include <string.h>
#if defined(_WIN32)
#include <windows.h>
#endif

#define YW__XP 1024u
#define YW__XR 512u
#define YW__XCLIP_PATHS_MAX 262105u
#define YW__XMS() (dm_hrtime() / 1000000ULL)
#define YW__XCPY(d, s) (void)snprintf((d), sizeof(d), "%s", (s))

typedef struct yw__xitem
{
  char acFull[YW__XP], acRel[YW__XR];
  uint64 u64Size;
} yw__xitem_st;

struct yw_share_xfer
{
  yw_share_net_t *pstNet;
  yw_share_xfer_cb pfCb;
  yw_share_xfer_recv_paths_cb pfOnRecvPaths;
  void *pvUser;
  uint8 u8MsgBase;
  bool_t bBatchSubdir;
  uint32 u32MaxItems;
  uint64 u64MaxBytes;
  uint32 u32BatchSeq;
  char acRecvDir[512], acCurRecvDir[600], acCurRel[YW__XR];
  char acSendPeer[33], acSendTitle[256], acRecvPeer[33], acRecvTitle[256];
  char *pcRecvPaths;
  size_t uRecvPathsLen, uRecvPathsCap;
  uint32 u32RecvTopCnt;
  dm_timer_st *pstPump;
  yw__xitem_st *pstItems;
  FILE *pCurFp;
  yw_safe_recv_file_t *pstRecvF;
  yw_share_hash_st stSendH, stRecvH;
  bool_t bSendAct, bSendAcc, bRecvAct;
  uint32 u32NextId, u32SendId, u32ItemCnt, u32ItemCap, u32CurIdx, u32RecvId, u32RecvCnt, u32RecvDF;
  uint64 u64SendTot, u64SendSent, u64SendAck, u64SendPMs;
  uint64 u64RecvTot, u64RecvDone, u64RecvAck, u64RecvPMs;
};
static uint8 yw__xmsg(const yw_share_xfer_t *pX, uint8 uNorm)
{
  return (uint8)(pX->u8MsgBase + (uNorm - (uint8)YW_SM_XFER_OFFER));
}
static FILE *yw__fopen_utf8_rb(const char *pPath)
{
  if ((NULL == pPath) || ('\0' == pPath[0]))
  {
    return NULL;
  }
#if defined(_WIN32)
  {
    wchar_t awPath[YW__XP];
    int iN = MultiByteToWideChar(CP_UTF8, 0u, pPath, -1, awPath, (int)YW__XP);
    if (iN > 0)
    {
      return _wfopen(awPath, L"rb");
    }
    return NULL;
  }
#else
  return fopen(pPath, "rb");
#endif
}
static void yw__clip_paths_reset(yw_share_xfer_t *pX)
{
  if (NULL == pX)
  {
    return;
  }
  dm_free_tag(pX->pcRecvPaths);
  pX->pcRecvPaths = NULL;
  pX->uRecvPathsLen = 0u;
  pX->uRecvPathsCap = 0u;
  pX->u32RecvTopCnt = 0u;
}
static bool_t yw__clip_paths_has(const yw_share_xfer_t *pX, const char *pEntry, size_t uEntryLen)
{
  const char *pCur = NULL;
  const char *pEnd = NULL;
  if ((NULL == pX) || (NULL == pX->pcRecvPaths) || (0u == pX->uRecvPathsLen))
  {
    return DM_FALSE;
  }
  pCur = pX->pcRecvPaths;
  pEnd = pX->pcRecvPaths + pX->uRecvPathsLen;
  while (pCur < pEnd)
  {
    const char *pNl = pCur;
    size_t uSeg = 0u;
    while ((pNl < pEnd) && ('\n' != *pNl))
    {
      pNl++;
    }
    uSeg = (size_t)(pNl - pCur);
    if ((uSeg == uEntryLen) && (0 == memcmp(pCur, pEntry, uEntryLen)))
    {
      return DM_TRUE;
    }
    pCur = (pNl < pEnd) ? (pNl + 1) : pEnd;
  }
  return DM_FALSE;
}
static void yw__clip_paths_record(yw_share_xfer_t *pX, const char *pRel, const char *pFinalLeaf)
{
  char aTop[YW__XR];
  char aFull[1200];
  const char *pSlash = NULL;
  int iWr = 0;
  size_t uAdd = 0u;
  size_t uNeed = 0u;
  if ((NULL == pX) || (NULL == pX->pfOnRecvPaths) || (NULL == pRel) || ('\0' == pRel[0]))
  {
    return;
  }
  pSlash = strchr(pRel, '/');
  if (NULL != pSlash)
  {
    size_t uSeg = (size_t)(pSlash - pRel);
    if ((0u == uSeg) || (uSeg >= sizeof(aTop)))
    {
      return;
    }
    memcpy(aTop, pRel, uSeg);
    aTop[uSeg] = '\0';
  }
  else
  {
    const char *pLeaf = ((NULL != pFinalLeaf) && ('\0' != pFinalLeaf[0])) ? pFinalLeaf : pRel;
    YW__XCPY(aTop, pLeaf);
  }
  iWr = snprintf(aFull, sizeof(aFull), "%s/%s", pX->acCurRecvDir, aTop);
  if ((iWr <= 0) || ((size_t)iWr >= sizeof(aFull)))
  {
    return;
  }
#if defined(_WIN32)
  {
    char *pCh = aFull;
    while ('\0' != *pCh)
    {
      if ('/' == *pCh)
      {
        *pCh = '\\';
      }
      pCh++;
    }
  }
#endif
  uAdd = strlen(aFull);
  if ((0u == uAdd) || (DM_TRUE == yw__clip_paths_has(pX, aFull, uAdd)))
  {
    return;
  }
  uNeed = pX->uRecvPathsLen + ((pX->uRecvPathsLen > 0u) ? 1u : 0u) + uAdd;
  if (uNeed > YW__XCLIP_PATHS_MAX)
  {
    return;
  }
  if ((uNeed + 1u) > pX->uRecvPathsCap)
  {
    size_t uCap = (pX->uRecvPathsCap > 0u) ? (pX->uRecvPathsCap * 2u) : 1024u;
    char *pNew = NULL;
    while (uCap < (uNeed + 1u))
    {
      uCap *= 2u;
    }
    pNew = (char *)dm_realloc_tag(pX->pcRecvPaths, uCap);
    if (NULL == pNew)
    {
      return;
    }
    pX->pcRecvPaths = pNew;
    pX->uRecvPathsCap = uCap;
  }
  if (pX->uRecvPathsLen > 0u)
  {
    pX->pcRecvPaths[pX->uRecvPathsLen++] = '\n';
  }
  memcpy(pX->pcRecvPaths + pX->uRecvPathsLen, aFull, uAdd);
  pX->uRecvPathsLen += uAdd;
  pX->pcRecvPaths[pX->uRecvPathsLen] = '\0';
  pX->u32RecvTopCnt++;
}
static void yw__xev_snap(const yw_share_xfer_t *pX, bool_t bS, uint8 uSt, int32 iE,
                         yw_share_xfer_ev_st *pOut)
{
  memset(pOut, 0, sizeof(*pOut));
  pOut->u32XferId = bS ? pX->u32SendId : pX->u32RecvId;
  pOut->u32Count = bS ? pX->u32ItemCnt : pX->u32RecvCnt;
  pOut->bIsSend = bS;
  pOut->u8State = uSt;
  pOut->i32Err = iE;
  pOut->u64Done = bS ? pX->u64SendSent : pX->u64RecvDone;
  pOut->u64Total = bS ? pX->u64SendTot : pX->u64RecvTot;
  YW__XCPY(pOut->acPeerId, bS ? pX->acSendPeer : pX->acRecvPeer);
  YW__XCPY(pOut->acTitle, bS ? pX->acSendTitle : pX->acRecvTitle);
}
static void yw__xemit(yw_share_xfer_t *pX, bool_t bS, uint8 uSt, int32 iE)
{
  if ((NULL != pX) && (NULL != pX->pfCb))
  {
    yw_share_xfer_ev_st stEv;
    yw__xev_snap(pX, bS, uSt, iE, &stEv);
    pX->pfCb(&stEv, pX->pvUser);
  }
}
static void yw__send_rst(yw_share_xfer_t *pX)
{
  (void)(pX->pCurFp ? fclose(pX->pCurFp) : 0);
  dm_free_tag(pX->pstItems);
  pX->pCurFp = NULL;
  pX->pstItems = NULL;
  pX->u32ItemCnt = pX->u32ItemCap = 0u;
  pX->bSendAct = pX->bSendAcc = DM_FALSE;
  (void)(pX->pstPump ? dm_timer_stop(pX->pstPump) : 0);
}
static void yw__u32_err(yw_share_xfer_t *pX, const char *pP, uint8 uT, uint32 uId, int32 iE)
{
  uint8 aB[8];
  dm_frame_wr32(aB, uId);
  dm_frame_wr32(aB + 4u, (uint32)iE);
  (void)yw_share_net_send_app(pX->pstNet, pP, yw__xmsg(pX, uT), aB, 8u);
}
static void yw__fail(yw_share_xfer_t *pX, bool_t bS, int32 iE, bool_t bC)
{
  yw_share_xfer_ev_st stEv;
  yw_share_xfer_cb pfCb = pX->pfCb;
  void *pvUser = pX->pvUser;
  yw__xev_snap(pX, bS, (uint8)YW_SHARE_XFER_FAILED, iE, &stEv);
  if (DM_TRUE == bC)
  {
    yw__u32_err(pX, bS ? pX->acSendPeer : pX->acRecvPeer, (uint8)YW_SM_XFER_CANCEL,
                bS ? pX->u32SendId : pX->u32RecvId, iE);
  }
  if (DM_TRUE == bS)
  {
    yw__send_rst(pX);
  }
  else
  {
    yw_plat_safe_recv_abort(pX->pstRecvF);
    pX->pstRecvF = NULL;
    yw__clip_paths_reset(pX);
    pX->bRecvAct = DM_FALSE;
    pX->acCurRel[0] = '\0';
  }
  if (NULL != pfCb)
  {
    pfCb(&stEv, pvUser);
  }
}
static int yw__collect(yw_share_xfer_t *pX, const char *pFull, const char *pRel, uint32 uD)
{
  dm_fs_st stR = {0};
  dm_dirent_st stE;
  uint64 uMode = 0u;
  uint64 uSz = 0u;
  int rc = DM_SUCCESS;
  if ((uD > 16u) || (0 != dm_fs_lstat(NULL, &stR, pFull, NULL)))
  {
    dm_fs_req_cleanup(&stR);
    return (uD > 16u) ? DM_RANGE : DM_NOT_FOUND;
  }
  uMode = stR.statbuf.st_mode & 0170000u;
  uSz = stR.statbuf.st_size;
  dm_fs_req_cleanup(&stR);
  if (0100000u == uMode)
  {
    uint32 uN = pX->u32ItemCap ? (pX->u32ItemCap * 2u) : 32u;
    yw__xitem_st *pA = NULL;
    if (((pX->u32MaxItems > 0u) && (pX->u32ItemCnt >= pX->u32MaxItems)) ||
        ((pX->u64MaxBytes > 0u) &&
         ((uSz > pX->u64MaxBytes) || (pX->u64SendTot > (pX->u64MaxBytes - uSz)))))
    {
      return DM_RANGE;
    }
    pA = (pX->u32ItemCnt >= pX->u32ItemCap)
             ? (yw__xitem_st *)dm_realloc_tag(pX->pstItems, (size_t)uN * sizeof(*pA))
             : pX->pstItems;
    if (!pA)
    {
      return DM_ALLOC;
    }
    pX->pstItems = pA;
    pX->u32ItemCap = (pX->u32ItemCnt >= pX->u32ItemCap) ? uN : pX->u32ItemCap;
    YW__XCPY(pA[pX->u32ItemCnt].acFull, pFull);
    YW__XCPY(pA[pX->u32ItemCnt].acRel, pRel);
    pA[pX->u32ItemCnt++].u64Size = uSz;
    pX->u64SendTot += uSz;
    return DM_SUCCESS;
  }
  memset(&stR, 0, sizeof(stR));
  if ((0040000u != uMode) || (dm_fs_scandir(NULL, &stR, pFull, 0, NULL) < 0))
  {
    dm_fs_req_cleanup(&stR);
    return (0040000u != uMode) ? DM_SUCCESS : DM_IO;
  }
  while ((DM_SUCCESS == rc) && (DM_EOF != dm_fs_scandir_next(&stR, &stE)))
  {
    char aF[YW__XP];
    char aR[YW__XR];
    if ((0 != strcmp(stE.name, ".")) && (0 != strcmp(stE.name, "..")))
    {
      (void)snprintf(aF, sizeof(aF), "%s/%s", pFull, stE.name);
      (void)snprintf(aR, sizeof(aR), "%s/%s", pRel, stE.name);
      rc = yw__collect(pX, aF, aR, uD + 1u);
    }
  }
  dm_fs_req_cleanup(&stR);
  return rc;
}
static void yw__pump(yw_share_xfer_t *pX)
{
  uint8 *pBuf = (pX->bSendAct && pX->bSendAcc)
                    ? (uint8 *)dm_malloc_tag(4u + YW_SHARE_XFER_CHUNK, YW_MEM_TAG_SHARE)
                    : NULL;
  uint32 uN = 0u;
  while (pBuf && pX->bSendAct && (uN++ < 8u))
  {
    uint64 uInf = (pX->u64SendSent >= pX->u64SendAck) ? (pX->u64SendSent - pX->u64SendAck) : 0u;
    size_t uG = 0u;
    if ((uInf + yw_share_net_peer_queued(pX->pstNet, pX->acSendPeer)) >= YW_SHARE_XFER_WIN)
    {
      break;
    }
    if (!pX->pCurFp)
    {
      uint8 aM[16u + YW__XR];
      size_t uRL = 0u;
      if (pX->u32CurIdx >= pX->u32ItemCnt)
      {
        (void)dm_timer_stop(pX->pstPump);
        break;
      }
      pX->pCurFp = yw__fopen_utf8_rb(pX->pstItems[pX->u32CurIdx].acFull);
      if (!pX->pCurFp)
      {
        yw__fail(pX, DM_TRUE, DM_IO, DM_TRUE);
        break;
      }
      yw_share_hash_init(&pX->stSendH);
      uRL = strlen(pX->pstItems[pX->u32CurIdx].acRel);
      dm_frame_wr32(aM, pX->u32SendId);
      dm_frame_wr32(aM + 4u, pX->u32CurIdx);
      dm_frame_wr64(aM + 8u, pX->pstItems[pX->u32CurIdx].u64Size);
      memcpy(aM + 16u, pX->pstItems[pX->u32CurIdx].acRel, uRL);
      (void)yw_share_net_send_app(pX->pstNet, pX->acSendPeer, yw__xmsg(pX, (uint8)YW_SM_XFER_META),
                                  aM, (uint32)(16u + uRL));
    }
    uG = fread(pBuf + 4u, 1u, YW_SHARE_XFER_CHUNK, pX->pCurFp);
    if (uG > 0u)
    {
      yw_share_hash_update(&pX->stSendH, pBuf + 4u, uG);
      dm_frame_wr32(pBuf, pX->u32SendId);
      (void)yw_share_net_send_app(pX->pstNet, pX->acSendPeer, yw__xmsg(pX, (uint8)YW_SM_XFER_CHUNK),
                                  pBuf, (uint32)(4u + uG));
      pX->u64SendSent += (uint64)uG;
      (void)(((YW__XMS() - pX->u64SendPMs) >= YW_SHARE_XFER_PROG_MS)
                 ? (pX->u64SendPMs = YW__XMS(),
                    yw__xemit(pX, DM_TRUE, (uint8)YW_SHARE_XFER_ACTIVE, DM_SUCCESS), 0)
                 : 0);
    }
    else
    {
      uint8 aE[36];
      dm_frame_wr32(aE, pX->u32SendId);
      yw_share_hash_final(&pX->stSendH, aE + 4u);
      (void)fclose(pX->pCurFp);
      pX->pCurFp = NULL;
      pX->u32CurIdx++;
      (void)yw_share_net_send_app(pX->pstNet, pX->acSendPeer, yw__xmsg(pX, (uint8)YW_SM_XFER_END),
                                  aE, 36u);
    }
  }
  dm_free_tag(pBuf);
}
static void yw__pump_cb(dm_timer_st *pT)
{
  yw_share_xfer_t *pX = (yw_share_xfer_t *)dm_handle_get_data((dm_handle_st *)pT);
  (void)(pX ? (yw__pump(pX), 0) : 0);
}
static void yw__pump_close(dm_handle_st *pH)
{
  dm_free_tag(pH);
}
int yw_share_xfer_create_ex(dm_io yw_share_net_t *pN, dm_in const char *pDir,
                            dm_in const yw_share_xfer_cfg_st *pCfg, dm_in yw_share_xfer_cb pCb,
                            dm_io void *pU, dm_out yw_share_xfer_t **ppO)
{
  bool_t bBatch = (NULL != pCfg) ? pCfg->bBatchSubdir : DM_FALSE;
  yw_share_xfer_t *pX = NULL;
  dm_timer_st *pT = NULL;
  if (NULL != ppO)
  {
    *ppO = NULL;
  }
  if ((NULL == pN) || (NULL == ppO) ||
      ((DM_TRUE == bBatch) && ((NULL == pDir) || ('\0' == pDir[0]))))
  {
    return DM_INVALID;
  }
  pX = (yw_share_xfer_t *)dm_calloc_tag(1u, sizeof(*pX), YW_MEM_TAG_SHARE);
  pT = (NULL != pX) ? (dm_timer_st *)dm_calloc_tag(1u, sizeof(*pT), YW_MEM_TAG_SHARE) : NULL;
  if ((NULL == pT) || (0 != dm_timer_init(dm_default_loop(), pT)))
  {
    dm_free_tag(pT);
    dm_free_tag(pX);
    return DM_ALLOC;
  }
  pX->pstNet = pN;
  pX->pfCb = pCb;
  pX->pvUser = pU;
  pX->u8MsgBase =
      ((NULL != pCfg) && (0u != pCfg->u8MsgBase)) ? pCfg->u8MsgBase : (uint8)YW_SM_XFER_OFFER;
  pX->u32MaxItems = (NULL != pCfg) ? pCfg->u32MaxItems : 0u;
  pX->u64MaxBytes = (NULL != pCfg) ? pCfg->u64MaxBytes : 0u;
  pX->bBatchSubdir = (NULL != pCfg) ? pCfg->bBatchSubdir : DM_FALSE;
  pX->pfOnRecvPaths = (NULL != pCfg) ? pCfg->pfOnRecvPaths : NULL;
  pX->u32NextId = 1u;
  pX->pstPump = pT;
  YW__XCPY(pX->acRecvDir, pDir ? pDir : "");
  YW__XCPY(pX->acCurRecvDir, pX->acRecvDir);
  dm_handle_set_data((dm_handle_st *)pT, pX);
  *ppO = pX;
  return DM_SUCCESS;
}
int yw_share_xfer_create(dm_io yw_share_net_t *pN, dm_in const char *pDir,
                         dm_in yw_share_xfer_cb pCb, dm_io void *pU, dm_out yw_share_xfer_t **ppO)
{
  return yw_share_xfer_create_ex(pN, pDir, NULL, pCb, pU, ppO);
}
void yw_share_xfer_destroy(dm_io yw_share_xfer_t *pX)
{
  if (pX)
  {
    yw__send_rst(pX);
    yw_plat_safe_recv_abort(pX->pstRecvF);
    yw__clip_paths_reset(pX);
    (void)(pX->pstPump ? ((void)dm_timer_stop(pX->pstPump),
                          dm_handle_set_data((dm_handle_st *)pX->pstPump, NULL),
                          dm_close((dm_handle_st *)pX->pstPump, yw__pump_close), 0)
                       : 0);
    dm_free_tag(pX);
  }
}
int yw_share_xfer_set_recv_dir(dm_io yw_share_xfer_t *pX, dm_in const char *pDir)
{
  return (pX && pDir && pDir[0]) ? (YW__XCPY(pX->acRecvDir, pDir), DM_SUCCESS) : DM_INVALID;
}
static void yw__strip_trail_sep(const char *pIn, char aOut[YW__XP])
{
  size_t uL = 0u;
  if (NULL == pIn)
  {
    aOut[0] = '\0';
    return;
  }
  (void)snprintf(aOut, YW__XP, "%s", pIn);
  uL = strlen(aOut);
  while ((uL > 1u) && (('/' == aOut[uL - 1u]) || ('\\' == aOut[uL - 1u])))
  {
    if ((3u == uL) && (':' == aOut[1]))
    {
      break;
    }
    aOut[--uL] = '\0';
  }
}
static const char *yw__bname(const char *pP)
{
  const char *s = strrchr(pP, '/');
  const char *b = strrchr(pP, '\\');
  const char *p = (b > s) ? b : s;
  return p ? (p + 1) : pP;
}
int yw_share_xfer_send_titled(dm_io yw_share_xfer_t *pX, dm_in const char *pId,
                              dm_in const char *const *ppP, dm_in uint32 uCnt,
                              dm_in const char *pcTitleOverride, dm_out uint32 *pIdOut)
{
  uint32 i = 0u;
  uint8 aOff[16u + 256u];
  char aClean[YW__XP];
  char aFirst[YW__XP];
  size_t uTL = 0u;
  int rc = DM_SUCCESS;
  if ((!pX) || (!pId) || (!ppP) || (!uCnt) || (uCnt > YW_SHARE_SEND_PATH_MAX) || pX->bSendAct)
  {
    return ((!pX) || (!pId) || (!ppP) || (!uCnt))
               ? DM_INVALID
               : ((uCnt > YW_SHARE_SEND_PATH_MAX) ? DM_RANGE : DM_BUSY);
  }
  pX->u64SendTot = pX->u64SendSent = pX->u64SendAck = 0u;
  pX->u32CurIdx = 0u;
  aFirst[0] = '\0';
  for (i = 0u; (i < uCnt) && (DM_SUCCESS == rc); i++)
  {
    const char *pB = NULL;
    yw__strip_trail_sep(ppP[i], aClean);
    if (0u == i)
    {
      YW__XCPY(aFirst, aClean);
    }
    pB = yw__bname(aClean);
    rc = (DM_SUCCESS == yw_plat_safe_recv_validate_rel(pB)) ? yw__collect(pX, aClean, pB, 0u)
                                                            : YW_ERR_SHARE_PATH_UNSAFE;
  }
  if ((DM_SUCCESS != rc) || (0u == pX->u32ItemCnt))
  {
    yw__send_rst(pX);
    return (DM_SUCCESS != rc) ? rc : DM_NOT_FOUND;
  }
  pX->u32SendId = pX->u32NextId++;
  pX->bSendAct = DM_TRUE;
  pX->u64SendPMs = YW__XMS();
  YW__XCPY(pX->acSendPeer, pId);
  if ((NULL != pcTitleOverride) && ('\0' != pcTitleOverride[0]))
  {
    YW__XCPY(pX->acSendTitle, pcTitleOverride);
  }
  else
  {
    YW__XCPY(pX->acSendTitle, yw__bname(aFirst));
  }
  uTL = strlen(pX->acSendTitle);
  dm_frame_wr32(aOff, pX->u32SendId);
  dm_frame_wr32(aOff + 4u, pX->u32ItemCnt);
  dm_frame_wr64(aOff + 8u, pX->u64SendTot);
  memcpy(aOff + 16u, pX->acSendTitle, uTL);
  rc = yw_share_net_send_app(pX->pstNet, pId, yw__xmsg(pX, (uint8)YW_SM_XFER_OFFER), aOff,
                             (uint32)(16u + uTL));
  if (DM_SUCCESS != rc)
  {
    yw__send_rst(pX);
    return rc;
  }
  (void)(pIdOut ? (*pIdOut = pX->u32SendId) : 0u);
  yw__xemit(pX, DM_TRUE, (uint8)YW_SHARE_XFER_ACTIVE, DM_SUCCESS);
  return DM_SUCCESS;
}
int yw_share_xfer_send(dm_io yw_share_xfer_t *pX, dm_in const char *pId,
                       dm_in const char *const *ppP, dm_in uint32 uCnt, dm_out uint32 *pIdOut)
{
  return yw_share_xfer_send_titled(pX, pId, ppP, uCnt, NULL, pIdOut);
}
int yw_share_xfer_cancel_send(dm_io yw_share_xfer_t *pX)
{
  if (NULL == pX)
  {
    return DM_INVALID;
  }
  if (DM_TRUE == pX->bSendAct)
  {
    yw__fail(pX, DM_TRUE, DM_ECANCELED, DM_TRUE);
    return DM_SUCCESS;
  }
  return DM_NOT_FOUND;
}
int yw_share_xfer_cancel(dm_io yw_share_xfer_t *pX, dm_in uint32 uId)
{
  bool_t bS = (pX && pX->bSendAct && ((!uId) || (uId == pX->u32SendId))) ? DM_TRUE : DM_FALSE;
  bool_t bR =
      (pX && (!bS) && pX->bRecvAct && ((!uId) || (uId == pX->u32RecvId))) ? DM_TRUE : DM_FALSE;
  return (!pX)
             ? DM_INVALID
             : ((bS || bR) ? (yw__fail(pX, bS, DM_ECANCELED, DM_TRUE), DM_SUCCESS) : DM_NOT_FOUND);
}
static void yw__ack_pkt(yw_share_xfer_t *pX, bool_t bDone)
{
  uint8 aA[13];
  dm_frame_wr32(aA, pX->u32RecvId);
  dm_frame_wr64(aA + 4u, pX->u64RecvDone);
  aA[12] = bDone ? 1u : 0u;
  (void)yw_share_net_send_app(pX->pstNet, pX->acRecvPeer, yw__xmsg(pX, (uint8)YW_SM_XFER_ACK), aA,
                              13u);
}
static void yw__on_recv(yw_share_xfer_t *pX, const char *pPeer, uint8 uT, const uint8 *pB,
                        uint32 uL)
{
  uint32 uId = dm_frame_rd32(pB);
  if (YW_SM_XFER_OFFER == uT)
  {
    uint32 uCnt = (uL >= 16u) ? dm_frame_rd32(pB + 4u) : 0u;
    uint64 uTot = (uL >= 16u) ? dm_frame_rd64(pB + 8u) : 0u;
    uint64 uAv = 0u;
    uint64 uNd = (uTot <= (UINT64_MAX - (uTot / 10u))) ? (uTot + (uTot / 10u)) : UINT64_MAX;
    if ((uL < 16u) || (0u == uCnt) || ((pX->u32MaxItems > 0u) && (uCnt > pX->u32MaxItems)) ||
        ((pX->u64MaxBytes > 0u) && (uTot > pX->u64MaxBytes)))
    {
      yw__u32_err(pX, pPeer, (uint8)YW_SM_XFER_REJECT, uId, DM_RANGE);
      return;
    }
    if ((DM_TRUE == pX->bBatchSubdir) && ('\0' == pX->acRecvDir[0]))
    {
      yw__u32_err(pX, pPeer, (uint8)YW_SM_XFER_REJECT, uId, DM_INVALID);
      return;
    }
    if ((DM_TRUE == pX->bBatchSubdir) && (DM_TRUE == pX->bRecvAct))
    {
      yw__u32_err(pX, pX->acRecvPeer, (uint8)YW_SM_XFER_CANCEL, pX->u32RecvId, DM_ECANCELED);
      yw_plat_safe_recv_abort(pX->pstRecvF);
      pX->pstRecvF = NULL;
      yw__clip_paths_reset(pX);
      pX->bRecvAct = DM_FALSE;
      pX->acCurRel[0] = '\0';
    }
    if (DM_TRUE == pX->bRecvAct)
    {
      yw__u32_err(pX, pPeer, (uint8)YW_SM_XFER_REJECT, uId, DM_BUSY);
      return;
    }
    if (DM_TRUE == pX->bBatchSubdir)
    {
      int iWr = 0;
      pX->u32BatchSeq++;
      if ((pX->u32BatchSeq > 2u) && ('\0' != pX->acRecvDir[0]))
      {
        char aOld[600];
        iWr = snprintf(aOld, sizeof(aOld), "%s/b_%u", pX->acRecvDir,
                       (unsigned int)(pX->u32BatchSeq - 2u));
        if ((iWr > 0) && ((size_t)iWr < sizeof(aOld)))
        {
          (void)dm_fs_rm_rf(aOld);
        }
      }
      iWr = snprintf(pX->acCurRecvDir, sizeof(pX->acCurRecvDir), "%s/b_%u", pX->acRecvDir,
                     (unsigned int)pX->u32BatchSeq);
      if ((iWr <= 0) || ((size_t)iWr >= sizeof(pX->acCurRecvDir)))
      {
        yw__u32_err(pX, pPeer, (uint8)YW_SM_XFER_REJECT, uId, DM_RANGE);
        return;
      }
      (void)dm_fs_mkdir_p(pX->acCurRecvDir, 0700);
    }
    else
    {
      YW__XCPY(pX->acCurRecvDir, pX->acRecvDir);
    }
    if ((DM_SUCCESS != yw_plat_safe_recv_disk_avail(pX->acCurRecvDir, &uAv)) || (uAv < uNd))
    {
      yw__u32_err(pX, pPeer, (uint8)YW_SM_XFER_REJECT, uId, YW_ERR_SHARE_DISK_FULL);
      return;
    }
    yw__clip_paths_reset(pX);
    pX->bRecvAct = DM_TRUE;
    pX->u32RecvId = uId;
    pX->u32RecvCnt = uCnt;
    pX->u32RecvDF = 0u;
    pX->u64RecvTot = uTot;
    pX->u64RecvDone = pX->u64RecvAck = 0u;
    pX->u64RecvPMs = YW__XMS();
    pX->acCurRel[0] = '\0';
    YW__XCPY(pX->acRecvPeer, pPeer);
    (void)snprintf(pX->acRecvTitle, sizeof(pX->acRecvTitle), "%.*s",
                   (int)(((uL - 16u) > 255u) ? 255u : (uL - 16u)), (const char *)(pB + 16u));
    (void)yw_share_net_send_app(pX->pstNet, pPeer, yw__xmsg(pX, (uint8)YW_SM_XFER_ACCEPT), pB, 4u);
    yw__xemit(pX, DM_FALSE, (uint8)YW_SHARE_XFER_ACTIVE, DM_SUCCESS);
    return;
  }
  if ((!pX->bRecvAct) || (uId != pX->u32RecvId))
  {
    return;
  }
  if ((YW_SM_XFER_META == uT) && (uL > 16u))
  {
    char aRel[YW__XR];
    uint32 uRL = ((uL - 16u) >= YW__XR) ? (YW__XR - 1u) : (uL - 16u);
    int rc = DM_SUCCESS;
    if (NULL != pX->pstRecvF)
    {
      yw_plat_safe_recv_abort(pX->pstRecvF);
      pX->pstRecvF = NULL;
      yw__fail(pX, DM_FALSE, DM_INVALID, DM_TRUE);
      return;
    }
    memcpy(aRel, pB + 16u, uRL);
    aRel[uRL] = '\0';
    YW__XCPY(pX->acCurRel, aRel);
    rc = yw_plat_safe_recv_open(pX->acCurRecvDir, aRel,
                                (uId << 12u) | (dm_frame_rd32(pB + 4u) & 0xFFFu), &pX->pstRecvF);
    (DM_SUCCESS != rc) ? yw__fail(pX, DM_FALSE, rc, DM_TRUE) : yw_share_hash_init(&pX->stRecvH);
  }
  else if ((YW_SM_XFER_CHUNK == uT) && pX->pstRecvF)
  {
    uint32 uDL = uL - 4u;
    if ((pX->u64MaxBytes > 0u) && ((pX->u64RecvDone + (uint64)uDL) > pX->u64MaxBytes))
    {
      yw__fail(pX, DM_FALSE, DM_RANGE, DM_TRUE);
      return;
    }
    if (DM_SUCCESS != yw_plat_safe_recv_write(pX->pstRecvF, pB + 4u, uDL))
    {
      yw__fail(pX, DM_FALSE, DM_IO, DM_TRUE);
      return;
    }
    yw_share_hash_update(&pX->stRecvH, pB + 4u, uDL);
    pX->u64RecvDone += uDL;
    (void)(((pX->u64RecvDone - pX->u64RecvAck) >= 524288ULL)
               ? (pX->u64RecvAck = pX->u64RecvDone, yw__ack_pkt(pX, DM_FALSE), 0)
               : 0);
    (void)(((YW__XMS() - pX->u64RecvPMs) >= YW_SHARE_XFER_PROG_MS)
               ? (pX->u64RecvPMs = YW__XMS(),
                  yw__xemit(pX, DM_FALSE, (uint8)YW_SHARE_XFER_ACTIVE, DM_SUCCESS), 0)
               : 0);
  }
  else if ((YW_SM_XFER_END == uT) && (36u == uL) && pX->pstRecvF)
  {
    uint8 aD[32];
    char aFinalLeaf[280];
    bool_t bOk = DM_FALSE;
    aFinalLeaf[0] = '\0';
    yw_share_hash_final(&pX->stRecvH, aD);
    bOk = yw_share_verify32(aD, pB + 4u);
    if ((!bOk) || (DM_SUCCESS != yw_plat_safe_recv_commit(pX->pstRecvF, aFinalLeaf,
                                                           sizeof(aFinalLeaf))))
    {
      pX->pstRecvF = bOk ? NULL : pX->pstRecvF;
      yw__fail(pX, DM_FALSE, DM_IO, DM_TRUE);
      return;
    }
    pX->pstRecvF = NULL;
    yw__clip_paths_record(pX, pX->acCurRel, aFinalLeaf);
    pX->u32RecvDF++;
    pX->u64RecvAck = pX->u64RecvDone;
    yw__ack_pkt(pX, (pX->u32RecvDF >= pX->u32RecvCnt) ? DM_TRUE : DM_FALSE);
    if (pX->u32RecvDF >= pX->u32RecvCnt)
    {
      yw_share_xfer_ev_st stEv;
      yw_share_xfer_recv_paths_cb pfOnRecvPaths = pX->pfOnRecvPaths;
      yw_share_xfer_cb pfCb = pX->pfCb;
      void *pvUser = pX->pvUser;
      char *pcPaths = pX->pcRecvPaths;
      uint32 u32TopCnt = pX->u32RecvTopCnt;
      uint64 u64Done = pX->u64RecvDone;
      yw__xev_snap(pX, DM_FALSE, (uint8)YW_SHARE_XFER_DONE, DM_SUCCESS, &stEv);
      pX->pcRecvPaths = NULL;
      pX->uRecvPathsLen = 0u;
      pX->uRecvPathsCap = 0u;
      pX->u32RecvTopCnt = 0u;
      pX->bRecvAct = DM_FALSE;
      pX->acCurRel[0] = '\0';
      if ((NULL != pfOnRecvPaths) && (NULL != pcPaths) && (u32TopCnt > 0u))
      {
        pfOnRecvPaths(stEv.acPeerId, stEv.acTitle, pcPaths, u32TopCnt, u64Done, pvUser);
      }
      dm_free_tag(pcPaths);
      if (NULL != pfCb)
      {
        pfCb(&stEv, pvUser);
      }
    }
  }
}
void yw_share_xfer_on_msg(dm_io yw_share_xfer_t *pX, dm_in const char *pId, dm_in uint8 uT,
                          dm_in const uint8 *pB, dm_in uint32 uL)
{
  uint32 uId = (pX && pId && (uL >= 4u)) ? dm_frame_rd32(pB) : 0u;
  uint8 uNorm = 0u;
  if ((!pX) || (!pId) || (uL < 4u) || (uT < pX->u8MsgBase) || (uT > (uint8)(pX->u8MsgBase + 7u)))
  {
    return;
  }
  uNorm = (uint8)((uint8)YW_SM_XFER_OFFER + (uT - pX->u8MsgBase));
  if ((YW_SM_XFER_OFFER == uNorm) || (YW_SM_XFER_META == uNorm) || (YW_SM_XFER_CHUNK == uNorm) ||
      (YW_SM_XFER_END == uNorm))
  {
    yw__on_recv(pX, pId, uNorm, pB, uL);
  }
  else if ((YW_SM_XFER_ACCEPT == uNorm) && pX->bSendAct && (uId == pX->u32SendId))
  {
    pX->bSendAcc = DM_TRUE;
    (void)dm_timer_start(pX->pstPump, yw__pump_cb, 1u, 10u);
    yw__pump(pX);
  }
  else if ((YW_SM_XFER_REJECT == uNorm) && pX->bSendAct && (uId == pX->u32SendId))
  {
    yw__fail(pX, DM_TRUE, (uL >= 8u) ? (int32)dm_frame_rd32(pB + 4u) : DM_IO, DM_FALSE);
  }
  else if ((YW_SM_XFER_ACK == uNorm) && pX->bSendAct && (uId == pX->u32SendId) && (uL >= 13u))
  {
    pX->u64SendAck = dm_frame_rd64(pB + 4u);
    if (0u != pB[12])
    {
      yw_share_xfer_ev_st stEv;
      yw_share_xfer_cb pfCb = pX->pfCb;
      void *pvUser = pX->pvUser;
      yw__xev_snap(pX, DM_TRUE, (uint8)YW_SHARE_XFER_DONE, DM_SUCCESS, &stEv);
      yw__send_rst(pX);
      if (NULL != pfCb)
      {
        pfCb(&stEv, pvUser);
      }
    }
    else
    {
      yw__pump(pX);
    }
  }
  else if (YW_SM_XFER_CANCEL == uNorm)
  {
    int32 iE = (uL >= 8u) ? (int32)dm_frame_rd32(pB + 4u) : DM_ECANCELED;
    (void)((pX->bRecvAct && (uId == pX->u32RecvId))
               ? (yw__fail(pX, DM_FALSE, iE, DM_FALSE), 0)
               : ((pX->bSendAct && (uId == pX->u32SendId))
                      ? (yw__fail(pX, DM_TRUE, iE, DM_FALSE), 0)
                      : 0));
  }
}
void yw_share_xfer_on_peer_off(dm_io yw_share_xfer_t *pX, dm_in const char *pId)
{
  (void)((pX && pId && pX->bSendAct && (0 == strcmp(pX->acSendPeer, pId)))
             ? (yw__fail(pX, DM_TRUE, YW_ERR_SHARE_PEER_OFFLINE, DM_FALSE), 0)
             : 0);
  (void)((pX && pId && pX->bRecvAct && (0 == strcmp(pX->acRecvPeer, pId)))
             ? (yw__fail(pX, DM_FALSE, YW_ERR_SHARE_PEER_OFFLINE, DM_FALSE), 0)
             : 0);
}
