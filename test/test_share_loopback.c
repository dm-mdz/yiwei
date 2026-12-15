/**
 ******************************************************************************
 * @file    test_share_loopback.c
 * @brief   P2-W2 跨机互联核心回环集成测试（Noise XX、入组锁、换码请出、大文件/目录、防穿越、跨屏与
 * RSS）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#include "plat/yw_plat_safe_recv.h"
#include "proto/yw_err.h"
#include "proto/yw_ipc_proto.h"
#include "share/yw_share_crypto.h"
#include "share/yw_share_ctrl.h"
#include "share/yw_share_net.h"
#include "share/yw_share_xfer.h"
#include <dm.h>
#include <dm/frame.h>
#include <dm/fs_util.h>
#include <dm/link.h>
#include <dm/mem.h>
#include <dm/tlv.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

static int g_iPass = 0;
static int g_iFail = 0;

#define YW_CHECK(expr)                                                                             \
  do                                                                                               \
  {                                                                                                \
    (expr) ? (void)(g_iPass++)                                                                     \
           : (void)(g_iFail++, fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr));    \
  } while (0)

typedef struct yw_node_ctx
{
  yw_share_net_t *pstNet;
  yw_share_xfer_t *pstXfer;
  uint32 u32AskCnt, u32AskCancelCnt, u32ConnCnt, u32GroupCnt, u32DiscCnt, u32FailCnt, u32FoundCnt;
  uint8 u8LastWhy;
  char acLastPeer[33];
  uint32 u32XferDoneCnt, u32XferFailCnt;
  int32 i32XferErr;
  bool_t bCancelOnChunk;
  uint32 u32CancelId;
} yw_node_ctx_st;

static void yw__noop_tmr(dm_timer_st *pT)
{
  (void)pT;
}
static void yw__tmr_closed(dm_handle_st *pH)
{
  *(bool_t *)dm_handle_get_data(pH) = DM_TRUE;
}
static bool_t yw__wait_cond(bool_t (*pfPred)(void *), void *pU, uint64 uMaxMs)
{
  dm_timer_st stT;
  uint64 uEnd = (dm_hrtime() / 1000000ULL) + uMaxMs;
  bool_t bOk = DM_FALSE, bClosed = DM_FALSE;
  (void)dm_timer_init(dm_default_loop(), &stT);
  dm_handle_set_data((dm_handle_st *)&stT, &bClosed);
  (void)dm_timer_start(&stT, yw__noop_tmr, 5u, 5u);
  while ((dm_hrtime() / 1000000ULL) < uEnd)
  {
    if (pfPred && pfPred(pU))
    {
      bOk = DM_TRUE;
      break;
    }
    (void)dm_run(dm_default_loop(), DM_RUN_ONCE);
  }
  bOk = ((!bOk) && pfPred) ? pfPred(pU) : bOk;
  (void)dm_timer_stop(&stT);
  dm_close((dm_handle_st *)&stT, yw__tmr_closed);
  while (!bClosed)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_ONCE);
  }
  return bOk;
}
static void yw__drain_ms(uint64 uMs)
{
  (void)yw__wait_cond(NULL, NULL, uMs);
}
static void yw__on_ev(const yw_share_ev_st *pE, void *pU)
{
  yw_node_ctx_st *pC = (yw_node_ctx_st *)pU;
  if (YW_SHARE_EV_ASK_CANCEL == pE->u8Kind)
  {
    pC->u32AskCancelCnt++;
    return;
  }
  if (YW_SHARE_EV_FOUND == pE->u8Kind)
  {
    pC->u32FoundCnt++;
    return;
  }
  (void)((YW_SHARE_EV_ASK == pE->u8Kind)
             ? (pC->u32AskCnt++,
                snprintf(pC->acLastPeer, sizeof(pC->acLastPeer), "%s", pE->acPeerId))
             : ((YW_SHARE_EV_JOIN_FAIL == pE->u8Kind)
                    ? (pC->u32FailCnt++, (int)(pC->u8LastWhy = pE->u8Why))
                    : (int)(pC->u32ConnCnt += (YW_SHARE_EV_CONN == pE->u8Kind) ? 1u : 0u,
                            pC->u32GroupCnt += (YW_SHARE_EV_GROUP == pE->u8Kind) ? 1u : 0u,
                            pC->u32DiscCnt += (YW_SHARE_EV_DISC == pE->u8Kind) ? 1u : 0u)));
}
static void yw__on_app(const char *pId, uint8 uT, const uint8 *pB, uint32 uL, void *pU)
{
  yw_node_ctx_st *pC = (yw_node_ctx_st *)pU;
  (void)(pC->pstXfer ? (yw_share_xfer_on_msg(pC->pstXfer, pId, uT, pB, uL),
                        (pC->bCancelOnChunk && (YW_SM_XFER_CHUNK == uT))
                            ? (pC->bCancelOnChunk = DM_FALSE,
                               yw_share_xfer_cancel(pC->pstXfer, pC->u32CancelId))
                            : 0)
                     : 0);
}
static void yw__on_link(const char *pId, bool_t bOn, void *pU)
{
  yw_node_ctx_st *pC = (yw_node_ctx_st *)pU;
  (void)(((!bOn) && pC->pstXfer) ? (yw_share_xfer_on_peer_off(pC->pstXfer, pId), 0) : 0);
}
static void yw__on_xev(const yw_share_xfer_ev_st *pE, void *pU)
{
  yw_node_ctx_st *pC = (yw_node_ctx_st *)pU;
  pC->u32XferDoneCnt += (YW_SHARE_XFER_DONE == pE->u8State) ? 1u : 0u;
  (void)((YW_SHARE_XFER_FAILED == pE->u8State) ? (pC->u32XferFailCnt++, pC->i32XferErr = pE->i32Err)
                                               : 0);
}
static bool_t yw__hash_file(const char *pPath, uint8 aDig[32], uint64 *pSz)
{
  FILE *fp = fopen(pPath, "rb");
  yw_share_hash_st stH;
  uint8 aBuf[8192];
  size_t n = 0u;
  uint64 tot = 0u;
  if (!fp)
  {
    return DM_FALSE;
  }
  yw_share_hash_init(&stH);
  while ((n = fread(aBuf, 1u, sizeof(aBuf), fp)) > 0u)
  {
    yw_share_hash_update(&stH, aBuf, n);
    tot += n;
  }
  (void)fclose(fp);
  yw_share_hash_final(&stH, aDig);
  (void)(pSz ? (*pSz = tot) : 0u);
  return DM_TRUE;
}
static void yw__write_pattern(const char *pPath, size_t uLen, uint8 uSeed)
{
  FILE *fp = fopen(pPath, "wb");
  uint8 aBuf[4096];
  size_t rem = uLen, i = 0u;
  YW_CHECK(NULL != fp);
  while (fp && (rem > 0u))
  {
    size_t c = (rem > sizeof(aBuf)) ? sizeof(aBuf) : rem;
    for (i = 0u; i < c; i++)
    {
      aBuf[i] = (uint8)((uSeed + i + (rem >> 8u)) & 0xFFu);
    }
    (void)fwrite(aBuf, 1u, c, fp);
    rem -= c;
  }
  (void)(fp ? fclose(fp) : 0);
}
static void test_crypto_noise(void)
{
  uint8 aS1[32] = {1u}, aS2[32] = {2u}, aM1[32], aM2[80], aM3[48], aCt[64], aPt[64];
  uint8 aSk1[32], aPk1[32], aSk2[32], aPk2[32], aRp1[32], aRp2[32], aH1[32], aH2[32];
  char aId1[33], aId2[33], aCode[10], aNorm[9];
  yw_share_noise_t *pI = NULL, *pR = NULL;
  size_t uL = 0u, uML = strlen("YiweiNoiseXX_XChaCha20Poly1305!");
  const char *pcMsg = "YiweiNoiseXX_XChaCha20Poly1305!";
  YW_CHECK((DM_SUCCESS == yw_share_derive_keypair(aS1, aSk1, aPk1, aId1)) &&
           (DM_SUCCESS == yw_share_derive_keypair(aS2, aSk2, aPk2, aId2)) &&
           (0 != strcmp(aId1, aId2)));
  YW_CHECK((DM_SUCCESS == yw_share_noise_create(DM_TRUE, aSk1, aPk1, &pI)) &&
           (DM_SUCCESS == yw_share_noise_create(DM_FALSE, aSk2, aPk2, &pR)));
  YW_CHECK((DM_SUCCESS == yw_share_noise_write(pI, aM1, sizeof(aM1), &uL)) && (32u == uL) &&
           (DM_SUCCESS == yw_share_noise_read(pR, aM1, uL)));
  YW_CHECK((DM_SUCCESS == yw_share_noise_write(pR, aM2, sizeof(aM2), &uL)) && (80u == uL) &&
           (DM_SUCCESS == yw_share_noise_read(pI, aM2, uL)));
  YW_CHECK((DM_SUCCESS == yw_share_noise_write(pI, aM3, sizeof(aM3), &uL)) && (48u == uL) &&
           (DM_SUCCESS == yw_share_noise_read(pR, aM3, uL)));
  YW_CHECK(yw_share_noise_ready(pI) && yw_share_noise_ready(pR));
  YW_CHECK((DM_SUCCESS == yw_share_noise_remote(pI, aRp1, aH1)) &&
           (DM_SUCCESS == yw_share_noise_remote(pR, aRp2, aH2)));
  YW_CHECK(yw_share_verify32(aRp1, aPk2) && yw_share_verify32(aRp2, aPk1) &&
           yw_share_verify32(aH1, aH2));
  YW_CHECK(
      (DM_SUCCESS == yw_share_noise_encrypt(pI, (const uint8 *)pcMsg, uML, aCt, sizeof(aCt))) &&
      (1u == yw_share_noise_tx_nonce(pI)));
  aCt[3] ^= 0x5Au;
  YW_CHECK(DM_PERM == yw_share_noise_decrypt(pR, aCt, uML + 16u, aPt, sizeof(aPt)));
  aCt[3] ^= 0x5Au;
  YW_CHECK((DM_SUCCESS == yw_share_noise_decrypt(pR, aCt, uML + 16u, aPt, sizeof(aPt))) &&
           (0 == memcmp(aPt, pcMsg, uML)));
  YW_CHECK((DM_SUCCESS == yw_share_code_gen(aCode)) && ('-' == aCode[4]) &&
           (DM_SUCCESS == yw_share_code_norm(" abcd - efgh ", aNorm)) &&
           (0 == strcmp(aNorm, "ABCDEFGH")) &&
           (DM_INVALID == yw_share_code_norm("OOOO-1111", aNorm)));
  yw_share_noise_destroy(pI), yw_share_noise_destroy(pR);
}

static void test_crypto_weak_key_reject(void)
{
  uint8 aS1[32] = {3u}, aS2[32] = {4u};
  uint8 aSk1[32], aPk1[32], aSk2[32], aPk2[32];
  char aId1[33], aId2[33];
  uint8 aZeroM1[32] = {0u};
  uint8 aM1[32], aM2[80], aZeroM2[80] = {0u};
  size_t uL = 0u;
  yw_share_noise_t *pI = NULL, *pR = NULL;

  YW_CHECK((DM_SUCCESS == yw_share_derive_keypair(aS1, aSk1, aPk1, aId1)) &&
           (DM_SUCCESS == yw_share_derive_keypair(aS2, aSk2, aPk2, aId2)));

  /* Responder 收到全零 X25519 低阶弱公钥 M1：write M2 时 DH 必返回 DM_PERM 且保持未就绪 */
  YW_CHECK(DM_SUCCESS == yw_share_noise_create(DM_FALSE, aSk2, aPk2, &pR));
  YW_CHECK(DM_SUCCESS == yw_share_noise_read(pR, aZeroM1, sizeof(aZeroM1)));
  YW_CHECK(DM_PERM == yw_share_noise_write(pR, aM2, sizeof(aM2), &uL));
  YW_CHECK(DM_FALSE == yw_share_noise_ready(pR));
  yw_share_noise_destroy(pR);

  /* Initiator 收到全零 X25519 低阶弱公钥 M2：read M2 时 DH 必返回 DM_PERM 且保持未就绪 */
  YW_CHECK(DM_SUCCESS == yw_share_noise_create(DM_TRUE, aSk1, aPk1, &pI));
  YW_CHECK((DM_SUCCESS == yw_share_noise_write(pI, aM1, sizeof(aM1), &uL)) && (32u == uL));
  YW_CHECK(DM_PERM == yw_share_noise_read(pI, aZeroM2, sizeof(aZeroM2)));
  YW_CHECK(DM_FALSE == yw_share_noise_ready(pI));
  yw_share_noise_destroy(pI);
}

typedef struct yw_wait_u32
{
  const uint32 *pu32Val;
  uint32 u32Want;
} yw_wait_u32_st;
static bool_t yw__pred_ge(void *pU)
{
  const yw_wait_u32_st *pW = (const yw_wait_u32_st *)pU;
  return (*pW->pu32Val >= pW->u32Want) ? DM_TRUE : DM_FALSE;
}
static bool_t yw__wait_ge(const uint32 *pV, uint32 uWant, uint64 uMs)
{
  yw_wait_u32_st st = {pV, uWant};
  return yw__wait_cond(yw__pred_ge, &st, uMs);
}
static void yw__pair_nodes(yw_node_ctx_st *pA, yw_node_ctx_st *pB)
{
  char aCd[10];
  uint32 uAsk = pA->u32AskCnt + 1u, uCA = pA->u32ConnCnt + 1u, uCB = pB->u32ConnCnt + 1u;
  yw_share_net_code(pA->pstNet, aCd);
  YW_CHECK((DM_SUCCESS ==
            yw_share_net_join(pB->pstNet, "127.0.0.1", yw_share_net_port(pA->pstNet), aCd)) &&
           yw__wait_ge(&pA->u32AskCnt, uAsk, 4000u) &&
           (DM_SUCCESS == yw_share_net_confirm(pA->pstNet, pA->acLastPeer, DM_TRUE)) &&
           yw__wait_ge(&pA->u32ConnCnt, uCA, 4000u) && yw__wait_ge(&pB->u32ConnCnt, uCB, 4000u));
}
typedef struct yw_rogue
{
  dm_tcp_st stTcp;
  dm_connect_st stReq;
  yw_share_noise_t *pstN;
  const char *pcCd;
  uint8 u8Inner, au8Rx[128];
  size_t uRxL;
  uint32 u32Sent, u32Eof, u32Closed;
} yw_rogue_st;
static void yw__rg_wr(dm_write_st *pR, int iS)
{
  (void)iS, dm_free_tag(pR);
}
static void yw__rg_cl(dm_handle_st *pH)
{
  ((yw_rogue_st *)dm_handle_get_data(pH))->u32Closed = 1u;
}
static void yw__rg_al(dm_handle_st *pH, size_t uS, dm_buf_st *pB)
{
  (void)pH, (void)uS;
  pB->base = (char *)dm_malloc_tag(256u, YW_MEM_TAG_SHARE), pB->len = pB->base ? 256u : 0u;
}
static void yw__rg_tx(yw_rogue_st *pR, uint8 uT, const uint8 *pP, uint32 uL)
{
  dm_write_st *pW = (dm_write_st *)dm_malloc_tag(sizeof(*pW) + 5u + uL, YW_MEM_TAG_SHARE);
  uint8 *b = pW ? (uint8 *)(pW + 1) : NULL;
  dm_buf_st stB = dm_buf_init((char *)b, 5u + uL);
  if (pW)
  {
    dm_frame_wr32(b, uL + 1u), b[4] = uT;
    (void)(uL ? memcpy(b + 5u, pP, uL) : NULL);
    (void)((0 != dm_write(pW, (dm_stream_st *)&pR->stTcp, &stB, 1u, yw__rg_wr))
               ? (dm_free_tag(pW), 0)
               : 0);
  }
}
static void yw__rg_rd(dm_stream_st *pS, ssize_t nR, const dm_buf_st *pB)
{
  yw_rogue_st *pR = (yw_rogue_st *)dm_handle_get_data((dm_handle_st *)pS);
  if ((nR > 0) && pR && (pR->uRxL < sizeof(pR->au8Rx)))
  {
    size_t c =
        ((size_t)nR > (sizeof(pR->au8Rx) - pR->uRxL)) ? (sizeof(pR->au8Rx) - pR->uRxL) : (size_t)nR;
    memcpy(pR->au8Rx + pR->uRxL, pB->base, c), pR->uRxL += c;
  }
  dm_free_tag(pB->base);
  if ((nR <= 0) && pR)
  {
    pR->u32Eof = 1u;
    (void)((!dm_is_closing((dm_handle_st *)pS)) ? (dm_close((dm_handle_st *)pS, yw__rg_cl), 0) : 0);
  }
  else if (pR && (!pR->u32Sent) && (pR->uRxL >= 93u) && (2u == pR->au8Rx[4]))
  {
    uint8 aM3[48], aPt[113] = {0}, aCt[129], aRp[32], aH[32], aZ[YW_SHARE_SALT_LEN] = {0};
    uint32 uPL = (0x15u == pR->u8Inner) ? 1u : 113u;
    size_t uL = 0u;
    pR->u32Sent = 1u, aPt[0] = pR->u8Inner;
    (void)(yw_share_noise_read(pR->pstN, pR->au8Rx + 13u, 80u),
           yw_share_noise_write(pR->pstN, aM3, 48u, &uL));
    yw__rg_tx(pR, 3u, aM3, 48u);
    (void)((0x13u == pR->u8Inner) ? (yw_share_noise_remote(pR->pstN, aRp, aH),
                                     yw_share_join_proof(pR->pcCd, aZ, aH, aRp, aPt + 6u))
                                  : 0);
    (void)yw_share_noise_encrypt(pR->pstN, aPt, uPL, aCt, uPL + 16u);
    yw__rg_tx(pR, 0x80u, aCt, uPL + 16u);
  }
}
static void yw__rg_conn(dm_connect_st *pQ, int iSt)
{
  yw_rogue_st *pR = (yw_rogue_st *)pQ->data;
  uint8 aM1[40] = {'Y', 'W', 'S', '2'};
  size_t uL = 0u;
  if ((0 == iSt) && (0 == dm_read_start((dm_stream_st *)&pR->stTcp, yw__rg_al, yw__rg_rd)))
  {
    dm_frame_wr32(aM1 + 4u, YW_SHARE_PROTO_VER);
    (void)yw_share_noise_write(pR->pstN, aM1 + 8u, 32u, &uL);
    yw__rg_tx(pR, 1u, aM1, 40u);
  }
}
static bool_t yw__rogue_rejected(uint16 uPort, const char *pCd, uint8 uInner)
{
  yw_rogue_st st = {.pcCd = pCd, .u8Inner = uInner};
  uint8 aSd[32] = {9u, uInner}, aSk[32], aPk[32];
  char aId[33];
  struct sockaddr_in stA;
  (void)(yw_share_derive_keypair(aSd, aSk, aPk, aId),
         yw_share_noise_create(DM_TRUE, aSk, aPk, &st.pstN),
         dm_tcp_init(dm_default_loop(), &st.stTcp), dm_ip4_addr("127.0.0.1", (int)uPort, &stA));
  dm_handle_set_data((dm_handle_st *)&st.stTcp, &st), st.stReq.data = &st;
  (void)dm_tcp_connect(&st.stReq, &st.stTcp, (const struct sockaddr *)&stA, yw__rg_conn);
  (void)yw__wait_ge(&st.u32Eof, 1u, 2000u);
  (void)((!dm_is_closing((dm_handle_st *)&st.stTcp))
             ? (dm_close((dm_handle_st *)&st.stTcp, yw__rg_cl), 0)
             : 0);
  (void)yw__wait_ge(&st.u32Closed, 1u, 1000u);
  yw_share_noise_destroy(st.pstN);
  return (st.u32Sent && st.u32Eof) ? DM_TRUE : DM_FALSE;
}

static bool_t yw__mk_net(const char *pDir, const char *pNm, uint32 uLock, yw_node_ctx_st *pC)
{
  yw_share_net_ops_st o = {yw__on_ev, yw__on_app, yw__on_link, pC};
  yw_share_net_cfg_st c = {pDir, pNm, 0u, 0u, 0u, uLock, 0u};
  return (DM_SUCCESS == yw_share_net_create(&c, &o, &pC->pstNet)) ? DM_TRUE : DM_FALSE;
}
static void test_join_lock_renew_forget(const char *pTmp)
{
  yw_node_ctx_st stA = {0}, stB = {0}, stC = {0};
  char aDA[320], aDB[320], aDC[320], aCd[10], aBad[10], aNew[10], aIdA[33], aIdB[33];
  uint32 k = 0u;
  yw_share_member_info_st aMem[4];
  (void)(snprintf(aDA, sizeof(aDA), "%s/nA", pTmp), snprintf(aDB, sizeof(aDB), "%s/nB", pTmp),
         snprintf(aDC, sizeof(aDC), "%s/nC", pTmp));
  YW_CHECK(yw__mk_net(aDA, "HostA", 60000u, &stA) && yw__mk_net(aDB, "PeerB", 60000u, &stB) &&
           yw__mk_net(aDC, "PeerC", 60000u, &stC));
  yw_share_net_code(stA.pstNet, aCd);
  /* 未认证入站直发 YW__I_AOK 与跳过 YW__I_JREQ 直发 YW__I_JPRF 必须被拒断 */
  YW_CHECK(yw__rogue_rejected(yw_share_net_port(stA.pstNet), aCd, 0x15u) &&
           (0u == stA.u32ConnCnt) && (0u == yw_share_net_members(stA.pstNet, aMem, 4u)));
  YW_CHECK(yw__rogue_rejected(yw_share_net_port(stA.pstNet), aCd, 0x13u) && (0u == stA.u32AskCnt) &&
           (0u == stA.u32ConnCnt));
  (void)snprintf(aBad, sizeof(aBad), "%s", aCd);
  aBad[0] = ('A' == aBad[0]) ? 'B' : 'A';
  for (k = 1u; k <= 5u; k++)
  {
    YW_CHECK((DM_SUCCESS ==
              yw_share_net_join(stB.pstNet, "127.0.0.1", yw_share_net_port(stA.pstNet), aBad)) &&
             yw__wait_ge(&stB.u32FailCnt, k, 4000u) &&
             (((k < 5u) ? YW_SHARE_JOIN_WHY_BAD_CODE : YW_SHARE_JOIN_WHY_LOCKED) == stB.u8LastWhy));
  }
  /* 锁定期内即使填正确 8 位码也必须被 60s 锁直接拦截 */
  YW_CHECK((DM_SUCCESS ==
            yw_share_net_join(stB.pstNet, "127.0.0.1", yw_share_net_port(stA.pstNet), aCd)) &&
           yw__wait_ge(&stB.u32FailCnt, 6u, 4000u) && (YW_SHARE_JOIN_WHY_LOCKED == stB.u8LastWhy));
  yw_share_net_destroy(stA.pstNet);
  yw__drain_ms(30u);
  memset(&stA, 0, sizeof(stA));
  YW_CHECK(yw__mk_net(aDA, "HostA", 60000u, &stA));
  yw__pair_nodes(&stA, &stB);
  yw_share_net_self_id(stA.pstNet, aIdA);
  yw_share_net_self_id(stB.pstNet, aIdB);
  YW_CHECK((1u == yw_share_net_members(stA.pstNet, aMem, 4u)) &&
           (DM_SUCCESS == yw_share_net_place(stA.pstNet, aIdB, 0, 1)) &&
           (DM_INVALID == yw_share_net_place(stA.pstNet, aIdB, 5, 5)));
  /* 换码：旧码被拒 */
  yw_share_net_code(stA.pstNet, aCd);
  YW_CHECK((DM_SUCCESS == yw_share_net_renew_code(stA.pstNet, aNew)) && (0 != strcmp(aCd, aNew)) &&
           (DM_SUCCESS ==
            yw_share_net_join(stC.pstNet, "127.0.0.1", yw_share_net_port(stA.pstNet), aCd)) &&
           yw__wait_ge(&stC.u32FailCnt, 1u, 4000u) &&
           (YW_SHARE_JOIN_WHY_BAD_CODE == stC.u8LastWhy));
  /* 请出：断开并轮换密钥+码，旧成员重连与旧码均被拒 */
  YW_CHECK((DM_SUCCESS == yw_share_net_forget(stA.pstNet, aIdB)) &&
           yw__wait_ge(&stB.u32DiscCnt, 1u, 4000u) &&
           (0u == yw_share_net_members(stA.pstNet, aMem, 4u)));
  YW_CHECK((DM_SUCCESS == yw_share_net_connect_member(stB.pstNet, aIdA)) &&
           yw__wait_ge(&stB.u32FailCnt, 7u, 4000u) && (YW_SHARE_JOIN_WHY_DENIED == stB.u8LastWhy));
  YW_CHECK((DM_SUCCESS ==
            yw_share_net_join(stC.pstNet, "127.0.0.1", yw_share_net_port(stA.pstNet), aNew)) &&
           yw__wait_ge(&stC.u32FailCnt, 2u, 4000u) &&
           (YW_SHARE_JOIN_WHY_BAD_CODE == stC.u8LastWhy));
  yw_share_net_destroy(stC.pstNet), yw_share_net_destroy(stB.pstNet),
      yw_share_net_destroy(stA.pstNet), yw__drain_ms(30u);
}

static uint32 yw__count_part_files(const char *pDir)
{
  dm_fs_st stR = {0};
  dm_dirent_st stE;
  uint32 uCnt = 0u;
  if (dm_fs_scandir(NULL, &stR, pDir, 0, NULL) >= 0)
  {
    while (DM_EOF != dm_fs_scandir_next(&stR, &stE))
    {
      uCnt += (0 == strncmp(stE.name, ".yw_part_", 9u)) ? 1u : 0u;
    }
  }
  dm_fs_req_cleanup(&stR);
  return uCnt;
}
static void test_xfer_file_dir_traversal_cancel(const char *pTmp)
{
  yw_node_ctx_st stA = {0}, stB = {0};
  char aSrc[256], aDir[320], aSub[384], aRecA[256], aRecB[256], aBig[384], aF1[384], aF2[448];
  char aOutBig[384], aOutF1[384], aOutF2[448], aCancel[384], aIdB[33];
  uint8 aHBig1[32], aHBig2[32], aHF1a[32], aHF1b[32], aHF2a[32], aHF2b[32], aOff[24] = {0},
                                                                            aMeta[32] = {0};
  uint64 uSz1 = 0u, uSz2 = 0u;
  const char *apSend[2];
  uint32 uXid = 0u;
  (void)(snprintf(aSrc, sizeof(aSrc), "%s/xsrc", pTmp),
         snprintf(aDir, sizeof(aDir), "%s/mydir", aSrc),
         snprintf(aSub, sizeof(aSub), "%s/sub", aDir),
         snprintf(aRecA, sizeof(aRecA), "%s/xrecA", pTmp),
         snprintf(aRecB, sizeof(aRecB), "%s/xrecB", pTmp));
  (void)(dm_fs_mkdir_p(aSub, 0755), dm_fs_mkdir_p(aRecA, 0755), dm_fs_mkdir_p(aRecB, 0755));
  (void)(snprintf(aBig, sizeof(aBig), "%s/big.bin", aSrc),
         snprintf(aF1, sizeof(aF1), "%s/a.txt", aDir), snprintf(aF2, sizeof(aF2), "%s/b.bin", aSub),
         snprintf(aCancel, sizeof(aCancel), "%s/cancel.bin", aSrc));
  yw__write_pattern(aBig, 2621440u, 0x11u), yw__write_pattern(aF1, 1024u, 0x22u);
  yw__write_pattern(aF2, 65536u, 0x33u), yw__write_pattern(aCancel, 2097152u, 0x44u);
  YW_CHECK(yw__hash_file(aBig, aHBig1, &uSz1) && yw__hash_file(aF1, aHF1a, NULL) &&
           yw__hash_file(aF2, aHF2a, NULL));
  YW_CHECK(
      yw__mk_net(NULL, "XA", 0u, &stA) && yw__mk_net(NULL, "XB", 0u, &stB) &&
      (DM_SUCCESS == yw_share_xfer_create(stA.pstNet, aRecA, yw__on_xev, &stA, &stA.pstXfer)) &&
      (DM_SUCCESS == yw_share_xfer_create(stB.pstNet, aRecB, yw__on_xev, &stB, &stB.pstXfer)));
  yw__pair_nodes(&stA, &stB);
  yw_share_net_self_id(stB.pstNet, aIdB);
  apSend[0] = aBig;
  apSend[1] = aDir;
  YW_CHECK((DM_SUCCESS == yw_share_xfer_send(stA.pstXfer, aIdB, apSend, 2u, &uXid)) &&
           yw__wait_ge(&stA.u32XferDoneCnt, 1u, 10000u) &&
           yw__wait_ge(&stB.u32XferDoneCnt, 1u, 10000u));
  (void)(snprintf(aOutBig, sizeof(aOutBig), "%s/big.bin", aRecB),
         snprintf(aOutF1, sizeof(aOutF1), "%s/mydir/a.txt", aRecB),
         snprintf(aOutF2, sizeof(aOutF2), "%s/mydir/sub/b.bin", aRecB));
  YW_CHECK(yw__hash_file(aOutBig, aHBig2, &uSz2) && (uSz1 == uSz2) &&
           yw_share_verify32(aHBig1, aHBig2) && yw__hash_file(aOutF1, aHF1b, NULL) &&
           yw_share_verify32(aHF1a, aHF1b) && yw__hash_file(aOutF2, aHF2b, NULL) &&
           yw_share_verify32(aHF2a, aHF2b));
  /* 路径穿越 ../evil 静态与在线双拦截 */
  YW_CHECK((YW_ERR_SHARE_PATH_UNSAFE == yw_plat_safe_recv_validate_rel("../evil")) &&
           (YW_ERR_SHARE_PATH_UNSAFE == yw_plat_safe_recv_validate_rel("/etc/passwd")));
  dm_frame_wr32(aOff, 99u), dm_frame_wr32(aOff + 4u, 1u), dm_frame_wr64(aOff + 8u, 16u);
  memcpy(aOff + 16u, "evil", 4u);
  dm_frame_wr32(aMeta, 99u), dm_frame_wr32(aMeta + 4u, 0u), dm_frame_wr64(aMeta + 8u, 16u);
  memcpy(aMeta + 16u, "../evil", 7u);
  YW_CHECK(
      (DM_SUCCESS == yw_share_net_send_app(stA.pstNet, aIdB, (uint8)YW_SM_XFER_OFFER, aOff, 20u)) &&
      (DM_SUCCESS == yw_share_net_send_app(stA.pstNet, aIdB, (uint8)YW_SM_XFER_META, aMeta, 23u)) &&
      yw__wait_ge(&stB.u32XferFailCnt, 1u, 4000u) && (YW_ERR_SHARE_PATH_UNSAFE == stB.i32XferErr));
  /* 中途取消并确认 .yw_part_ 彻底清理 */
  apSend[0] = aCancel;
  stB.bCancelOnChunk = DM_TRUE;
  stB.u32CancelId = 0u;
  YW_CHECK((DM_SUCCESS == yw_share_xfer_send(stA.pstXfer, aIdB, apSend, 1u, &uXid)) &&
           yw__wait_ge(&stB.u32XferFailCnt, 2u, 5000u) &&
           yw__wait_ge(&stA.u32XferFailCnt, 1u, 5000u) && (0u == yw__count_part_files(aRecB)));
  yw_share_xfer_destroy(stB.pstXfer), yw_share_xfer_destroy(stA.pstXfer);
  yw_share_net_destroy(stB.pstNet), yw_share_net_destroy(stA.pstNet), yw__drain_ms(30u);
}

typedef struct yw_clip_spy
{
  uint32 u32Apply, u32Restore, u32LastNo;
} yw_clip_spy_st;
static void yw__clip_apply(const yw_share_clip_st *pCl, void *pU)
{
  yw_clip_spy_st *pS = (yw_clip_spy_st *)pU;
  pS->u32Apply++;
  pS->u32LastNo = pCl->u32No;
}
static void yw__clip_restore(void *pU)
{
  ((yw_clip_spy_st *)pU)->u32Restore++;
}
static void test_ctrl_edge_esc_takeback_clip(const char *pTmp)
{
  yw_clip_spy_st stSpy = {0};
  yw_share_ctrl_ops_st stO = {yw__clip_apply, yw__clip_restore, &stSpy};
  yw_share_ctrl_t *pC = NULL;
  yw_share_ring_t *pR = NULL;
  yw_share_rect_st stD = {0, 0, 1920, 1080};
  yw_share_in_ev_st stEv = {.u8Kind = YW_SHARE_IN_MOVE,
                            .i32X = 1919,
                            .i32Y = 10,
                            .u64MonoMs = 100u},
                    stOut = {0};
  yw_share_ctrl_act_st stAct;
  yw_share_clip_st stCl = {.u8Kind = YW_SHARE_CLIP_TEXT,
                           .u32No = 10u,
                           .u64TotalBytes = 5u,
                           .u32DataLen = 5u,
                           .pu8Data = (const uint8 *)"hello"};
  uint32 uNo = 0u;
  char aStg[320];
  (void)snprintf(aStg, sizeof(aStg), "%s/clip_stg", pTmp);
  YW_CHECK(DM_SUCCESS == yw_share_ctrl_create(aStg, &stO, &pC));
  yw_share_ctrl_set_perms(pC, DM_TRUE, DM_FALSE), yw_share_ctrl_set_displays(pC, &stD, 1u);
  yw_share_ctrl_set_neighbor(pC, YW_EDGE_RIGHT, "peer_r");
  /* 24px 角落防误触 + 80ms 边缘驻留防误触 */
  YW_CHECK((!yw_share_ctrl_on_local(pC, &stEv, &stAct)) &&
           (stEv.u64MonoMs = 300u, !yw_share_ctrl_on_local(pC, &stEv, &stAct)) &&
           (stEv.i32Y = 500, stEv.u64MonoMs = 1000u, !yw_share_ctrl_on_local(pC, &stEv, &stAct)) &&
           (stEv.u64MonoMs = 1050u, !yw_share_ctrl_on_local(pC, &stEv, &stAct)));
  stEv.u64MonoMs = 1085u;
  YW_CHECK(yw_share_ctrl_on_local(pC, &stEv, &stAct) && stAct.bEnterRemote &&
           (YW_EDGE_RIGHT == stAct.eEdge) && (YW_CTRL_CONTROLLING == yw_share_ctrl_mode(pC)));
  /* 3xEsc 紧急归还 */
  stEv = (yw_share_in_ev_st){
      .u8Kind = YW_SHARE_IN_KEY, .u32Key = YW_SHARE_KEY_ESC, .u64MonoMs = 2000u};
  YW_CHECK(yw_share_ctrl_on_local(pC, &stEv, &stAct) && (!stAct.bLeaveRemote) &&
           (stEv.u64MonoMs = 2100u, yw_share_ctrl_on_local(pC, &stEv, &stAct)) &&
           (!stAct.bLeaveRemote) &&
           (stEv.u64MonoMs = 2200u, yw_share_ctrl_on_local(pC, &stEv, &stAct)) &&
           stAct.bLeaveRemote && (YW_CTRL_LOCAL == yw_share_ctrl_mode(pC)));
  /* 被控端剪贴板随指针 + takeBack (>12px) 自动还原 */
  yw_share_ctrl_on_remote_enter(pC, "peer_r", 500, 500);
  YW_CHECK((YW_CTRL_CONTROLLED == yw_share_ctrl_mode(pC)) &&
           (DM_SUCCESS == yw_share_ctrl_clip_push_local(pC, &stCl, &uNo)) && (1u == uNo) &&
           yw_share_ctrl_clip_on_remote(pC, &stCl) && (1u == stSpy.u32Apply) &&
           (10u == stSpy.u32LastNo) && (!yw_share_ctrl_clip_on_remote(pC, &stCl)));
  stCl.u64TotalBytes = YW_SHARE_CLIP_TEXT_MAX + 1u;
  YW_CHECK(DM_RANGE == yw_share_ctrl_clip_validate(&stCl));
  stEv = (yw_share_in_ev_st){.u8Kind = YW_SHARE_IN_MOVE, .i32X = 505, .i32Y = 505};
  YW_CHECK((!yw_share_ctrl_on_local(pC, &stEv, &stAct)) && (!stAct.bSendTakeBack));
  stEv.i32X = 530;
  YW_CHECK((!yw_share_ctrl_on_local(pC, &stEv, &stAct)) && stAct.bSendTakeBack &&
           (YW_CTRL_LOCAL == yw_share_ctrl_mode(pC)) && (1u == stSpy.u32Restore) &&
           (DM_SUCCESS == yw_share_ring_create(NULL, NULL, &pR)) && yw_share_ring_push(pR, &stEv) &&
           (1u == yw_share_ring_size(pR)) && yw_share_ring_pop(pR, &stOut) && (530 == stOut.i32X));
  yw_share_ring_destroy(pR), yw_share_ctrl_destroy(pC);
}

typedef struct yw_e2e_wire_node
{
  yw_node_ctx_st stBase;
  yw_share_ctrl_t *pstCtrl;
  uint32 u32ClipApplyCnt, u32ClipRestoreCnt, u32LastClipNo;
  char acLastClipText[128];
  uint32 u32EnterCnt, u32LeaveCnt, u32TakeBackCnt, u32HbCnt, u32InputCnt;
  int32 i32LastMoveX, i32LastMoveY;
  uint32 u32LastKey;
  uint16 u16LastBtn;
} yw_e2e_wire_node_st;

static void yw__e2e_clip_apply(const yw_share_clip_st *pCl, void *pU)
{
  yw_e2e_wire_node_st *pN = (yw_e2e_wire_node_st *)pU;
  size_t uCopy = 0u;
  pN->u32ClipApplyCnt++;
  pN->u32LastClipNo = pCl->u32No;
  uCopy = (pCl->u32DataLen < (sizeof(pN->acLastClipText) - 1u)) ? (size_t)pCl->u32DataLen
                                                                : (sizeof(pN->acLastClipText) - 1u);
  if ((NULL != pCl->pu8Data) && (uCopy > 0u))
  {
    memcpy(pN->acLastClipText, pCl->pu8Data, uCopy);
  }
  pN->acLastClipText[uCopy] = '\0';
}

static void yw__e2e_clip_restore(void *pU)
{
  ((yw_e2e_wire_node_st *)pU)->u32ClipRestoreCnt++;
}

static void yw__e2e_on_app(const char *pId, uint8 uT, const uint8 *pB, uint32 uL, void *pU)
{
  yw_e2e_wire_node_st *pN = (yw_e2e_wire_node_st *)pU;
  if (YW_SM_CTRL_ENTER == uT)
  {
    uint8 uEdge = 0u;
    uint16 uPm = 500u;
    uint32 uMods = 0u;
    int32 iX = 0;
    int32 iY = 0;
    if (yw_share_wire_dec_enter(pB, uL, &uEdge, &uPm, &uMods))
    {
      yw_share_ctrl_entry_pos(pN->pstCtrl, (yw_share_edge_et)uEdge, uPm, &iX, &iY);
      yw_share_ctrl_on_remote_enter(pN->pstCtrl, pId, iX, iY);
      pN->i32LastMoveX = iX;
      pN->i32LastMoveY = iY;
      pN->u32EnterCnt++;
    }
  }
  else if (YW_SM_CTRL_LEAVE == uT)
  {
    yw_share_ctrl_on_remote_leave(pN->pstCtrl);
    pN->u32LeaveCnt++;
  }
  else if (YW_SM_CTRL_TAKE_BACK == uT)
  {
    yw_share_ctrl_act_st stAct;
    yw_share_ctrl_force_local(pN->pstCtrl, &stAct);
    pN->u32TakeBackCnt++;
  }
  else if (YW_SM_CTRL_HB == uT)
  {
    yw_share_ctrl_mode_et eMode = yw_share_ctrl_mode(pN->pstCtrl);
    yw_share_ctrl_on_remote_hb(pN->pstCtrl, dm_hrtime() / 1000000ULL);
    pN->u32HbCnt++;
    if (YW_CTRL_CONTROLLED == eMode)
    {
      (void)yw_share_net_send_app(pN->stBase.pstNet, pId, (uint8)YW_SM_CTRL_HB, NULL, 0u);
    }
  }
  else if (YW_SM_CTRL_INPUT == uT)
  {
    yw_share_in_ev_st stEv;
    if (yw_share_wire_dec_input(pB, uL, &stEv))
    {
      if (YW_SHARE_IN_MOVE == stEv.u8Kind)
      {
        (void)yw_share_ctrl_step_remote_pos(pN->pstCtrl, stEv.i32X, stEv.i32Y, &pN->i32LastMoveX,
                                            &pN->i32LastMoveY);
      }
      else if (YW_SHARE_IN_BTN == stEv.u8Kind)
      {
        pN->u16LastBtn = stEv.u16Btn;
      }
      else if (YW_SHARE_IN_KEY == stEv.u8Kind)
      {
        pN->u32LastKey = stEv.u32Key;
      }
      pN->u32InputCnt++;
    }
  }
  else if (YW_SM_CLIP_DATA == uT)
  {
    yw_share_clip_st stCl;
    if (yw_share_wire_dec_clip(pB, uL, &stCl))
    {
      (void)yw_share_ctrl_clip_on_remote(pN->pstCtrl, &stCl);
    }
  }
  else if (YW_SM_CLIP_RESTORE == uT)
  {
    yw__e2e_clip_restore(pN);
  }
}

/* #474: 真实双节点 Noise TCP 跨机剪贴板 + 跨屏 ENTER/INPUT/HB/TAKE_BACK/LEAVE 全链路闭环 */
static void test_ctrl_clip_wire_e2e(const char *pTmp)
{
  yw_e2e_wire_node_st stA;
  yw_e2e_wire_node_st stB;
  yw_share_net_ops_st stNoA = {yw__on_ev, yw__e2e_on_app, yw__on_link, &stA};
  yw_share_net_ops_st stNoB = {yw__on_ev, yw__e2e_on_app, yw__on_link, &stB};
  yw_share_ctrl_ops_st stCoA = {yw__e2e_clip_apply, yw__e2e_clip_restore, &stA};
  yw_share_ctrl_ops_st stCoB = {yw__e2e_clip_apply, yw__e2e_clip_restore, &stB};
  yw_share_net_cfg_st stCfgA = {NULL, "MacA", 0u, 0u, 0u, 0u, 0u};
  yw_share_net_cfg_st stCfgB = {NULL, "WinB", 0u, 0u, 0u, 0u, 0u};
  yw_share_rect_st stDispA = {0, 0, 1920, 1080};
  yw_share_rect_st stDispB = {0, 0, 2560, 1440};
  char aStgA[320];
  char aStgB[320];
  char aIdA[33];
  char aIdB[33];
  uint8 aWire[256];
  uint32 uWLen = 0u;
  uint32 uClipNo = 0u;
  static const char s_acClip[] = "hello_yiwei_share_474";
  yw_share_clip_st stCl = {.u8Kind = (uint8)YW_SHARE_CLIP_TEXT,
                           .u32DataLen = (uint32)(sizeof(s_acClip) - 1u),
                           .u64TotalBytes = (uint64)(sizeof(s_acClip) - 1u),
                           .pu8Data = (const uint8 *)s_acClip};
  yw_share_in_ev_st stEv;
  yw_share_ctrl_act_st stAct;

  memset(&stA, 0, sizeof(stA));
  memset(&stB, 0, sizeof(stB));
  (void)snprintf(aStgA, sizeof(aStgA), "%s/e2e_stgA", pTmp);
  (void)snprintf(aStgB, sizeof(aStgB), "%s/e2e_stgB", pTmp);
  YW_CHECK((DM_SUCCESS == yw_share_net_create(&stCfgA, &stNoA, &stA.stBase.pstNet)) &&
           (DM_SUCCESS == yw_share_net_create(&stCfgB, &stNoB, &stB.stBase.pstNet)) &&
           (DM_SUCCESS == yw_share_ctrl_create(aStgA, &stCoA, &stA.pstCtrl)) &&
           (DM_SUCCESS == yw_share_ctrl_create(aStgB, &stCoB, &stB.pstCtrl)));
  yw__pair_nodes(&stA.stBase, &stB.stBase);
  yw_share_net_self_id(stA.stBase.pstNet, aIdA);
  yw_share_net_self_id(stB.stBase.pstNet, aIdB);
  yw_share_ctrl_set_perms(stA.pstCtrl, DM_TRUE, DM_FALSE);
  yw_share_ctrl_set_perms(stB.pstCtrl, DM_TRUE, DM_FALSE);
  yw_share_ctrl_set_displays(stA.pstCtrl, &stDispA, 1u);
  yw_share_ctrl_set_displays(stB.pstCtrl, &stDispB, 1u);
  yw_share_ctrl_set_neighbor(stA.pstCtrl, YW_EDGE_RIGHT, aIdB);
  yw_share_ctrl_set_neighbor(stB.pstCtrl, YW_EDGE_LEFT, aIdA);

  /* 1) 跨机剪贴板收发与重复号去重 */
  YW_CHECK(DM_SUCCESS == yw_share_ctrl_clip_push_local(stA.pstCtrl, &stCl, &uClipNo));
  stCl.u32No = uClipNo;
  YW_CHECK(DM_SUCCESS == yw_share_wire_enc_clip(&stCl, aWire, sizeof(aWire), &uWLen));
  YW_CHECK(DM_SUCCESS ==
           yw_share_net_send_app(stA.stBase.pstNet, aIdB, (uint8)YW_SM_CLIP_DATA, aWire, uWLen));
  YW_CHECK(yw__wait_ge(&stB.u32ClipApplyCnt, 1u, 3000u) && (uClipNo == stB.u32LastClipNo) &&
           (0 == strcmp(stB.acLastClipText, s_acClip)));

  /* 2) A 越过右边缘进入 B (2560x1440)，验证非对称多屏坐标映射不飞屏 */
  memset(&stEv, 0, sizeof(stEv));
  stEv.u8Kind = (uint8)YW_SHARE_IN_MOVE;
  stEv.i32X = 1919;
  stEv.i32Y = 540;
  stEv.u64MonoMs = 1000u;
  YW_CHECK(!yw_share_ctrl_on_local(stA.pstCtrl, &stEv, &stAct));
  stEv.u64MonoMs = 1090u;
  YW_CHECK(yw_share_ctrl_on_local(stA.pstCtrl, &stEv, &stAct) && stAct.bEnterRemote &&
           (YW_EDGE_RIGHT == stAct.eEdge));
  uWLen =
      yw_share_wire_enc_enter(aWire, (uint8)stAct.eEdge, stAct.u16Permille, stAct.u32RemoteMods);
  YW_CHECK(DM_SUCCESS ==
           yw_share_net_send_app(stA.stBase.pstNet, aIdB, (uint8)YW_SM_CTRL_ENTER, aWire, uWLen));
  YW_CHECK(yw__wait_ge(&stB.u32EnterCnt, 1u, 3000u) &&
           (YW_CTRL_CONTROLLED == yw_share_ctrl_mode(stB.pstCtrl)) && (1 == stB.i32LastMoveX) &&
           (stB.i32LastMoveY >= 710) && (stB.i32LastMoveY <= 730));

  /* 3) 相对位移 MOVE + 按键 KEY + 心跳双向保活 */
  memset(&stEv, 0, sizeof(stEv));
  stEv.u8Kind = (uint8)YW_SHARE_IN_MOVE;
  stEv.i32X = 120;
  stEv.i32Y = -50;
  uWLen = yw_share_wire_enc_input(aWire, &stEv);
  YW_CHECK(DM_SUCCESS ==
           yw_share_net_send_app(stA.stBase.pstNet, aIdB, (uint8)YW_SM_CTRL_INPUT, aWire, uWLen));
  memset(&stEv, 0, sizeof(stEv));
  stEv.u8Kind = (uint8)YW_SHARE_IN_KEY;
  stEv.u32Key = 0x41u;
  uWLen = yw_share_wire_enc_input(aWire, &stEv);
  YW_CHECK(DM_SUCCESS ==
           yw_share_net_send_app(stA.stBase.pstNet, aIdB, (uint8)YW_SM_CTRL_INPUT, aWire, uWLen));
  YW_CHECK(DM_SUCCESS ==
           yw_share_net_send_app(stA.stBase.pstNet, aIdB, (uint8)YW_SM_CTRL_HB, NULL, 0u));
  YW_CHECK(yw__wait_ge(&stB.u32InputCnt, 2u, 3000u) && (121 == stB.i32LastMoveX) &&
           (0x41u == stB.u32LastKey) && yw__wait_ge(&stA.u32HbCnt, 1u, 3000u));

  /* 4) B 端动鼠请回鼠标 -> 触发 TAKE_BACK 通知 A 立即恢复本地控制 */
  memset(&stEv, 0, sizeof(stEv));
  stEv.u8Kind = (uint8)YW_SHARE_IN_MOVE;
  stEv.i32X = stB.i32LastMoveX + 40;
  stEv.i32Y = stB.i32LastMoveY;
  YW_CHECK(!yw_share_ctrl_on_local(stB.pstCtrl, &stEv, &stAct) && stAct.bSendTakeBack &&
           (YW_CTRL_LOCAL == yw_share_ctrl_mode(stB.pstCtrl)) && (1u == stB.u32ClipRestoreCnt));
  YW_CHECK(DM_SUCCESS ==
           yw_share_net_send_app(stB.stBase.pstNet, aIdA, (uint8)YW_SM_CTRL_TAKE_BACK, NULL, 0u));
  YW_CHECK(yw__wait_ge(&stA.u32TakeBackCnt, 1u, 3000u) &&
           (YW_CTRL_LOCAL == yw_share_ctrl_mode(stA.pstCtrl)));

  /* 5) 被控端心跳断联超时保护（防止卡死） */
  yw_share_ctrl_on_remote_enter(stB.pstCtrl, aIdA, 100, 100);
  yw_share_ctrl_on_remote_hb(stB.pstCtrl, 1000u);
  yw_share_ctrl_tick(stB.pstCtrl, 1000u + YW_SHARE_STALL_MS + 10u, &stAct);
  YW_CHECK(stAct.bStalled && (YW_CTRL_LOCAL == yw_share_ctrl_mode(stB.pstCtrl)));

  yw_share_ctrl_destroy(stB.pstCtrl), yw_share_ctrl_destroy(stA.pstCtrl);
  yw_share_net_destroy(stB.stBase.pstNet), yw_share_net_destroy(stA.stBase.pstNet);
  yw__drain_ms(30u);
}

#if !defined(_WIN32)
typedef struct yw_dual_sup
{
  dm_conn_id_t au64Conn[2];
  uint32 u32HelloCnt;
  uint32 u32SnapDone;
  uint32 u32AskCnt;
  uint32 u32ConnEvCnt;
  uint32 u32ClipPushDone;
  uint32 u32ClipApplyCnt;
  uint16 u16PortA;
  char acIpA[64];
  char acCodeA[16];
  char acAskPeer[40];
  char acGotClip[128];
} yw_dual_sup_st;

static yw_dual_sup_st g_stDual;

static int yw__dual_on_hello(void *pArg)
{
  dm_link_msg_st *pM = (dm_link_msg_st *)pArg;
  if (g_stDual.u32HelloCnt < 2u)
  {
    g_stDual.au64Conn[g_stDual.u32HelloCnt++] = pM->u64ConnID;
  }
  (void)dm_link_response(pM->u64ConnID, pM->u32Seq, DM_SUCCESS, NULL, 0u);
  return DM_SUCCESS;
}

static int yw__dual_on_ev(void *pArg)
{
  dm_link_msg_st *pM = (dm_link_msg_st *)pArg;
  dm_tlv_rd_st r;
  dm_tlv_item_st it;
  uint8 uKind = 0u;
  char aPeer[40] = {0};
  const uint8 *pTxt = NULL;
  uint32 uTxtLen = 0u;

  dm_tlv_rd_init(&r, pM->pu8Data, pM->u32Len);
  while (1 == dm_tlv_next(&r, &it))
  {
    if ((YW_T_SHARE_EV_KIND == it.u16Tag) && (1u == it.u32Len))
    {
      uKind = it.pu8Val[0];
    }
    else if (YW_T_SHARE_PEER_ID == it.u16Tag)
    {
      (void)dm_tlv_as_cstr(&it, aPeer, sizeof(aPeer));
    }
    else if (YW_T_SHARE_CLIP_TEXT == it.u16Tag)
    {
      pTxt = it.pu8Val;
      uTxtLen = it.u32Len;
    }
  }
  if ((YW_SHARE_EV_ASK == uKind) && (pM->u64ConnID == g_stDual.au64Conn[0]))
  {
    (void)snprintf(g_stDual.acAskPeer, sizeof(g_stDual.acAskPeer), "%s", aPeer);
    g_stDual.u32AskCnt++;
  }
  else if (YW_SHARE_EV_CONN == uKind)
  {
    g_stDual.u32ConnEvCnt++;
  }
  else if ((YW_SHARE_EV_CLIP_APPLY == uKind) && (pM->u64ConnID == g_stDual.au64Conn[1]))
  {
    size_t uC = (uTxtLen < (sizeof(g_stDual.acGotClip) - 1u)) ? (size_t)uTxtLen
                                                              : (sizeof(g_stDual.acGotClip) - 1u);
    if ((NULL != pTxt) && (uC > 0u))
    {
      memcpy(g_stDual.acGotClip, pTxt, uC);
    }
    g_stDual.acGotClip[uC] = '\0';
    g_stDual.u32ClipApplyCnt++;
  }
  return DM_SUCCESS;
}

static void yw__dual_on_snap_resp(const dm_link_resp_st *pR, void *pU)
{
  dm_tlv_rd_st r;
  dm_tlv_item_st it;
  char aJson[1024] = {0};
  const char *pPort = NULL;
  (void)pU;
  if ((NULL == pR) || (DM_SUCCESS != pR->i32Status))
  {
    return;
  }
  dm_tlv_rd_init(&r, pR->pu8Data, pR->u32Len);
  while (1 == dm_tlv_next(&r, &it))
  {
    if (YW_T_SHARE_IP == it.u16Tag)
    {
      (void)dm_tlv_as_cstr(&it, g_stDual.acIpA, sizeof(g_stDual.acIpA));
    }
    else if (YW_T_SHARE_CODE == it.u16Tag)
    {
      (void)dm_tlv_as_cstr(&it, g_stDual.acCodeA, sizeof(g_stDual.acCodeA));
    }
    else if (YW_T_SHARE_SNAPSHOT_JSON == it.u16Tag)
    {
      (void)dm_tlv_as_cstr(&it, aJson, sizeof(aJson));
    }
  }
  pPort = strstr(aJson, "\"port\":");
  if (NULL != pPort)
  {
    g_stDual.u16PortA = (uint16)strtoul(pPort + 7, NULL, 10);
  }
  g_stDual.u32SnapDone = 1u;
}

static void yw__dual_on_clip_resp(const dm_link_resp_st *pR, void *pU)
{
  (void)pU;
  if ((NULL != pR) && (DM_SUCCESS == pR->i32Status))
  {
    g_stDual.u32ClipPushDone = 1u;
  }
}

static void yw__dual_noop_resp(const dm_link_resp_st *pR, void *pU)
{
  (void)pR;
  (void)pU;
}

/* #474: 真实双 yiwei_share_d 进程 IPC 配对 + 跨机剪贴板收发端到端验收 */
static void test_two_share_daemons_clip_e2e(const char *pBin, const char *pTmp)
{
  char aSock[320];
  char aDA[320], aRA[320], aVA[320];
  char aDB[320], aRB[320], aVB[320];
  char *apArgA[] = {(char *)pBin, "--standalone",
                    "--ipc",      aSock,
                    "--data-dir", aDA,
                    "--run-dir",  aRA,
                    "--recv-dir", aVA,
                    "--name",     "NodeA",
                    "--tcp-port", "0",
                    "--udp-port", "0",
                    NULL};
  char *apArgB[] = {(char *)pBin, "--standalone",
                    "--ipc",      aSock,
                    "--data-dir", aDB,
                    "--run-dir",  aRB,
                    "--recv-dir", aVB,
                    "--name",     "NodeB",
                    "--tcp-port", "0",
                    "--udp-port", "0",
                    NULL};
  pid_t pidA = 0, pidB = 0;
  int iStA = 0, iStB = 0;
  uint8 aReq[256];
  dm_tlv_wr_st w;
  dm_link_req_opt_st stO;
  static const char s_acPayload[] = "DualDaemonClip_474_OK";

  memset(&g_stDual, 0, sizeof(g_stDual));
  g_stDual.au64Conn[0] = g_stDual.au64Conn[1] = DM_CONN_ID_INVALID;
  (void)snprintf(aSock, sizeof(aSock), "%s/dual_ipc.sock", pTmp);
  (void)snprintf(aDA, sizeof(aDA), "%s/dualA_d", pTmp);
  (void)snprintf(aRA, sizeof(aRA), "%s/dualA_r", pTmp);
  (void)snprintf(aVA, sizeof(aVA), "%s/dualA_v", pTmp);
  (void)snprintf(aDB, sizeof(aDB), "%s/dualB_d", pTmp);
  (void)snprintf(aRB, sizeof(aRB), "%s/dualB_r", pTmp);
  (void)snprintf(aVB, sizeof(aVB), "%s/dualB_v", pTmp);
  (void)unlink(aSock);

  YW_CHECK(DM_OK == dm_link_init());
  YW_CHECK(DM_OK == dm_link_request_register(YW_OP_P2_WORKER_HELLO, yw__dual_on_hello, NULL, NULL));
  YW_CHECK(DM_OK == dm_link_notify_register(YW_TOPIC_SHARE_EVENT, yw__dual_on_ev, NULL, NULL));
  YW_CHECK(DM_OK == dm_link_listen(DM_LINK_PROTO_IPC, aSock, 0u));

  YW_CHECK(0 == posix_spawn(&pidA, pBin, NULL, NULL, apArgA, environ));
  YW_CHECK(0 == posix_spawn(&pidB, pBin, NULL, NULL, apArgB, environ));
  YW_CHECK(yw__wait_ge(&g_stDual.u32HelloCnt, 2u, 4000u));

  memset(&stO, 0, sizeof(stO));
  stO.u64ConnID = g_stDual.au64Conn[0];
  stO.u16OpID = (uint16)YW_OP_SHARE_GET_SNAPSHOT;
  stO.u32TimeoutMs = 3000u;
  stO.pfOnResp = yw__dual_on_snap_resp;
  {
    struct sockaddr_in stSnapIp;
    YW_CHECK((DM_OK == dm_link_request(&stO)) && yw__wait_ge(&g_stDual.u32SnapDone, 1u, 3000u) &&
             (g_stDual.u16PortA > 0u) && ('\0' != g_stDual.acCodeA[0]) &&
             ('\0' != g_stDual.acIpA[0]) &&
             (0 == dm_ip4_addr(g_stDual.acIpA, (int)g_stDual.u16PortA, &stSnapIp)));
  }

  dm_tlv_wr_init(&w, aReq, sizeof(aReq));
  (void)dm_tlv_put_str(&w, YW_T_SHARE_IP, "127.0.0.1");
  (void)dm_tlv_put_u16(&w, YW_T_SHARE_PORT, g_stDual.u16PortA);
  (void)dm_tlv_put_str(&w, YW_T_SHARE_CODE, g_stDual.acCodeA);
  memset(&stO, 0, sizeof(stO));
  stO.u64ConnID = g_stDual.au64Conn[1];
  stO.u16OpID = (uint16)YW_OP_SHARE_JOIN;
  stO.u32TimeoutMs = 3000u;
  stO.pvData = aReq;
  stO.u32Len = (uint32)dm_tlv_wr_len(&w);
  stO.pfOnResp = yw__dual_noop_resp;
  YW_CHECK((DM_OK == dm_link_request(&stO)) && yw__wait_ge(&g_stDual.u32AskCnt, 1u, 4000u));

  dm_tlv_wr_init(&w, aReq, sizeof(aReq));
  (void)dm_tlv_put_str(&w, YW_T_SHARE_PEER_ID, g_stDual.acAskPeer);
  (void)dm_tlv_put_u8(&w, YW_T_P2_BOOL_VAL, 1u);
  memset(&stO, 0, sizeof(stO));
  stO.u64ConnID = g_stDual.au64Conn[0];
  stO.u16OpID = (uint16)YW_OP_SHARE_CONFIRM;
  stO.u32TimeoutMs = 3000u;
  stO.pvData = aReq;
  stO.u32Len = (uint32)dm_tlv_wr_len(&w);
  stO.pfOnResp = yw__dual_noop_resp;
  YW_CHECK((DM_OK == dm_link_request(&stO)) && yw__wait_ge(&g_stDual.u32ConnEvCnt, 2u, 4000u));

  /* A 进程收到 YW_OP_SHARE_CLIP_PUSH -> 经 Noise TCP 发 YW_SM_CLIP_DATA -> B 进程推送 CLIP_APPLY */
  dm_tlv_wr_init(&w, aReq, sizeof(aReq));
  (void)dm_tlv_put_u8(&w, YW_T_SHARE_CLIP_KIND, (uint8)YW_SHARE_CLIP_TEXT);
  (void)dm_tlv_put_u8(&w, YW_T_SHARE_CLIP_BACK, 0u);
  (void)dm_tlv_put_u64(&w, YW_T_TOTAL_BYTES, (uint64)(sizeof(s_acPayload) - 1u));
  (void)dm_tlv_put_bytes(&w, YW_T_SHARE_CLIP_TEXT, (const uint8 *)s_acPayload,
                         (uint32)(sizeof(s_acPayload) - 1u));
  memset(&stO, 0, sizeof(stO));
  stO.u64ConnID = g_stDual.au64Conn[0];
  stO.u16OpID = (uint16)YW_OP_SHARE_CLIP_PUSH;
  stO.u32TimeoutMs = 3000u;
  stO.pvData = aReq;
  stO.u32Len = (uint32)dm_tlv_wr_len(&w);
  stO.pfOnResp = yw__dual_on_clip_resp;
  YW_CHECK((DM_OK == dm_link_request(&stO)) && yw__wait_ge(&g_stDual.u32ClipPushDone, 1u, 3000u) &&
           yw__wait_ge(&g_stDual.u32ClipApplyCnt, 1u, 4000u) &&
           (0 == strcmp(g_stDual.acGotClip, s_acPayload)));

  /* 优雅关闭双守护进程 */
  memset(&stO, 0, sizeof(stO));
  stO.u16OpID = (uint16)YW_OP_P2_WORKER_SHUTDOWN;
  stO.u32TimeoutMs = 2000u;
  stO.pfOnResp = yw__dual_noop_resp;
  stO.u64ConnID = g_stDual.au64Conn[0];
  (void)dm_link_request(&stO);
  stO.u64ConnID = g_stDual.au64Conn[1];
  (void)dm_link_request(&stO);
  yw__drain_ms(120u);
  if (pidA > 0)
  {
    (void)waitpid(pidA, &iStA, 0);
  }
  if (pidB > 0)
  {
    (void)waitpid(pidB, &iStB, 0);
  }
  YW_CHECK(WIFEXITED(iStA) && (0 == WEXITSTATUS(iStA)) && WIFEXITED(iStB) &&
           (0 == WEXITSTATUS(iStB)));
  dm_link_fini();
  (void)unlink(aSock);
}

static void test_daemon_idle_rss(const char *pBin, const char *pTmp)
{
  char aD[320], aR[320], aV[320], aLk[384], aCmd[128];
  char *apArg[] = {
      (char *)pBin, "--standalone", "--data-dir", aD,           "--run-dir", aR,  "--recv-dir",
      aV,           "--tcp-port",   "0",          "--udp-port", "0",         NULL};
  pid_t pid = 0;
  FILE *fp = NULL;
  long lRssKb = 0;
  int iSt = 0, iTry = 0;
  struct stat stS;
  (void)(snprintf(aD, sizeof(aD), "%s/rss_d", pTmp), snprintf(aR, sizeof(aR), "%s/rss_r", pTmp),
         snprintf(aV, sizeof(aV), "%s/rss_v", pTmp),
         snprintf(aLk, sizeof(aLk), "%s/yiwei_share_d.lock", aR));
  YW_CHECK(0 == posix_spawn(&pid, pBin, NULL, NULL, apArg, environ));
  if (pid > 0)
  {
    for (iTry = 0; (iTry < 40) && (0 != stat(aLk, &stS)); iTry++)
    {
      (void)usleep(50000);
    }
    (void)(usleep(150000), snprintf(aCmd, sizeof(aCmd), "ps -o rss= -p %ld", (long)pid));
    fp = popen(aCmd, "r");
    if (NULL != fp)
    {
      if (1 != fscanf(fp, "%ld", &lRssKb))
      {
        lRssKb = 0;
      }
      (void)pclose(fp);
    }
    (void)fprintf(stdout, "[share_rss] pid=%ld idle_rss=%ld KB (%.2f MB)\n", (long)pid, lRssKb,
                  (double)lRssKb / 1024.0);
    (void)(kill(pid, SIGTERM), waitpid(pid, &iSt, 0));
    YW_CHECK((lRssKb > 0) && (lRssKb <= 8192) && WIFEXITED(iSt) && (0 == WEXITSTATUS(iSt)));
  }
}
#endif

static void yw__bcn_send_cb(dm_udp_send_st *pR, int iS)
{
  (void)iS;
  dm_free_tag(pR);
}

static void yw__bcn_udp_closed(dm_handle_st *pH)
{
  *(bool_t *)dm_handle_get_data(pH) = DM_TRUE;
}

static void yw__send_udp_beacon(dm_in uint16 u16UdpPort, dm_in const char *pcPeerId,
                                dm_in uint16 u16TcpPort, dm_in const char *pcName)
{
  dm_udp_st stU;
  struct sockaddr_in stDst;
  size_t uNameLen = (NULL != pcName) ? strlen(pcName) : 0u;
  size_t uLen = 43u + uNameLen;
  dm_udp_send_st *pReq = NULL;
  uint8 *pBuf = NULL;
  dm_buf_st stB;
  bool_t bClosed = DM_FALSE;

  if (0 != dm_udp_init(dm_default_loop(), &stU))
  {
    return;
  }
  dm_handle_set_data((dm_handle_st *)&stU, &bClosed);
  if (0 == dm_ip4_addr("127.0.0.1", (int)u16UdpPort, &stDst))
  {
    pReq = (dm_udp_send_st *)dm_malloc_tag(sizeof(*pReq) + uLen, YW_MEM_TAG_SHARE);
    if (NULL != pReq)
    {
      pBuf = (uint8 *)(pReq + 1);
      memset(pBuf, 0, uLen);
      memcpy(pBuf, "YWB2", 4u);
      memcpy(pBuf + 4u, pcPeerId, (strlen(pcPeerId) < 32u) ? strlen(pcPeerId) : 32u);
      dm_frame_wr32(pBuf + 36u, YW_SHARE_PROTO_VER);
      dm_frame_wr16(pBuf + 40u, u16TcpPort);
      pBuf[42] = 2u;
      if (uNameLen > 0u)
      {
        memcpy(pBuf + 43u, pcName, uNameLen);
      }
      stB = dm_buf_init((char *)pBuf, (unsigned int)uLen);
      if (0 != dm_udp_send(pReq, &stU, &stB, 1u, (const struct sockaddr *)&stDst, yw__bcn_send_cb))
      {
        dm_free_tag(pReq);
      }
      else
      {
        (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
      }
    }
  }
  dm_close((dm_handle_st *)&stU, yw__bcn_udp_closed);
  while (!bClosed)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_ONCE);
  }
  return;
}

static bool_t yw__mk_net_udp(const char *pDir, const char *pNm, uint16 u16Udp, yw_node_ctx_st *pC)
{
  yw_share_net_ops_st o = {yw__on_ev, yw__on_app, yw__on_link, pC};
  yw_share_net_cfg_st c = {pDir, pNm, 0u, u16Udp, 0u, 0u, 0u};
  return (DM_SUCCESS == yw_share_net_create(&c, &o, &pC->pstNet)) ? DM_TRUE : DM_FALSE;
}

/* TC-L1-07 & TC-L1-08: #477 已知成员 YWB2 自动重连、零误报 FOUND、4s 冷却、ID 破平局、yw__cclose 重置与 forget 折叠 */
static void test_share_477_auto_reconnect(const char *pTmp)
{
  yw_node_ctx_st stA = {0};
  yw_node_ctx_st stB = {0};
  yw_node_ctx_st stC = {0};
  char aDA[320];
  char aDB[320];
  char aDC[320];
  char aDatPath[360];
  char aIdA[33] = {0};
  char aIdB[33] = {0};
  char aIdC[33] = {0};
  uint16 u16UdpA = 47891u;
  uint16 u16UdpB = 47892u;
  yw_node_ctx_st *pLow = NULL;
  yw_node_ctx_st *pHigh = NULL;
  const char *pcLowDir = NULL;
  const char *pcHighDir = NULL;
  const char *pcLowId = NULL;
  const char *pcHighId = NULL;
  uint16 u16LowUdp = 0u;
  uint16 u16HighUdp = 0u;
  uint16 u16NewPort = 0u;
  uint32 u32ConnBefore = 0u;
  uint32 u32DiscBefore = 0u;
  uint32 u32I = 0u;
  uint64 u64DatSz0 = 0u;
  uint64 u64DatSz1 = 0u;
  uint8 aDig[32];
  yw_share_member_info_st aMem[4];

  (void)snprintf(aDA, sizeof(aDA), "%s/r477_A", pTmp);
  (void)snprintf(aDB, sizeof(aDB), "%s/r477_B", pTmp);
  (void)snprintf(aDC, sizeof(aDC), "%s/r477_C", pTmp);
  YW_CHECK(yw__mk_net_udp(aDA, "NodeA", u16UdpA, &stA) &&
           yw__mk_net_udp(aDB, "NodeB", u16UdpB, &stB) && yw__mk_net_udp(aDC, "NodeC", 0u, &stC));
  yw__pair_nodes(&stA, &stB);
  yw_share_net_self_id(stA.pstNet, aIdA);
  yw_share_net_self_id(stB.pstNet, aIdB);
  yw_share_net_self_id(stC.pstNet, aIdC);

  if (strcmp(aIdA, aIdB) < 0)
  {
    pLow = &stA;
    pHigh = &stB;
    pcLowDir = aDA;
    pcHighDir = aDB;
    pcLowId = aIdA;
    pcHighId = aIdB;
    u16LowUdp = u16UdpA;
    u16HighUdp = u16UdpB;
  }
  else
  {
    pLow = &stB;
    pHigh = &stA;
    pcLowDir = aDB;
    pcHighDir = aDA;
    pcLowId = aIdB;
    pcHighId = aIdA;
    u16LowUdp = u16UdpB;
    u16HighUdp = u16UdpA;
  }
  (void)snprintf(aDatPath, sizeof(aDatPath), "%s/share.dat", pcLowDir);
  YW_CHECK(yw__hash_file(aDatPath, aDig, &u64DatSz0) && (u64DatSz0 > 0u));

  /* 1) TC-L1-07: pHigh 重启并更换端口 -> 发 YWB2 广播给 pLow：
   *    pLow 刷新 IP/Port、零误报 FOUND、静默发起双向鉴权重连恢复在线 */
  u32DiscBefore = pLow->u32DiscCnt;
  yw_share_net_destroy(pHigh->pstNet);
  pHigh->pstNet = NULL;
  YW_CHECK(yw__wait_ge(&pLow->u32DiscCnt, u32DiscBefore + 1u, 3000u));

  memset(pHigh, 0, sizeof(*pHigh));
  YW_CHECK(yw__mk_net_udp(pcHighDir, "NodeHighReborn", u16HighUdp, pHigh));
  u16NewPort = yw_share_net_port(pHigh->pstNet);
  u32ConnBefore = pLow->u32ConnCnt;
  pLow->u32FoundCnt = 0u;
  yw__send_udp_beacon(u16LowUdp, pcHighId, u16NewPort, "NodeHighReborn");
  YW_CHECK(yw__wait_ge(&pLow->u32ConnCnt, u32ConnBefore + 1u, 4000u) &&
           yw__wait_ge(&pHigh->u32ConnCnt, 1u, 4000u));
  YW_CHECK(0u == pLow->u32FoundCnt);
  YW_CHECK((1u == yw_share_net_members(pLow->pstNet, aMem, 4u)) &&
           (u16NewPort == aMem[0].u16Port) && (DM_TRUE == aMem[0].bOnline));

  /* 确认未配对陌生设备仍正常触发 YW_SHARE_EV_FOUND */
  yw__send_udp_beacon(u16LowUdp, "00001111222233334444555566667777", 48888u, "Stranger");
  YW_CHECK(yw__wait_ge(&pLow->u32FoundCnt, 1u, 2000u));
  pLow->u32FoundCnt = 0u;

  /* 2) TC-L1-08 破平局 + yw__cclose 重置：
   *    杀掉 pLow -> pHigh 走 yw__cclose 重置 au64ReconnMs[idx]=0 ->
   *    pLow 重启后发 YWB2 给 pHigh：因 strcmp(pHigh, pLow) > 0，pHigh 首次让出不抢拨 */
  u32DiscBefore = pHigh->u32DiscCnt;
  yw_share_net_destroy(pLow->pstNet);
  pLow->pstNet = NULL;
  YW_CHECK(yw__wait_ge(&pHigh->u32DiscCnt, u32DiscBefore + 1u, 3000u));

  memset(pLow, 0, sizeof(*pLow));
  YW_CHECK(yw__mk_net_udp(pcLowDir, "NodeLowReborn", u16LowUdp, pLow));
  u32ConnBefore = pHigh->u32ConnCnt;
  pHigh->u32FoundCnt = 0u;
  yw__send_udp_beacon(u16HighUdp, pcLowId, yw_share_net_port(pLow->pstNet), "NodeLowReborn");
  yw__drain_ms(250u);
  YW_CHECK(0u == pHigh->u32FoundCnt);
  YW_CHECK(u32ConnBefore == pHigh->u32ConnCnt);

  /* 反过来 pHigh 发 YWB2 给 pLow：因 strcmp(pLow, pHigh) < 0，pLow 立即拨号恢复连接 */
  u32ConnBefore = pLow->u32ConnCnt;
  yw__send_udp_beacon(u16LowUdp, pcHighId, yw_share_net_port(pHigh->pstNet), "NodeHighReborn");
  YW_CHECK(yw__wait_ge(&pLow->u32ConnCnt, u32ConnBefore + 1u, 4000u));

  /* 3) TC-L1-08 4s 冷却防风暴：pHigh 离线后向 pLow 连续轰炸 10 次 YWB2 (间隔 40ms)，
   *    0 误报 FOUND、不耗尽连接槽；随后配对 C 并 forget 中间成员检验数组折叠与 share.dat 等长 */
  u32DiscBefore = pLow->u32DiscCnt;
  yw_share_net_destroy(pHigh->pstNet);
  pHigh->pstNet = NULL;
  YW_CHECK(yw__wait_ge(&pLow->u32DiscCnt, u32DiscBefore + 1u, 3000u));
  pLow->u32FoundCnt = 0u;
  for (u32I = 0u; u32I < 10u; u32I++)
  {
    yw__send_udp_beacon(u16LowUdp, pcHighId, 59999u, "OfflinePeer");
    yw__drain_ms(40u);
  }
  YW_CHECK(0u == pLow->u32FoundCnt);

  /* 连接槽完好：可立即正常配对 C，再 forget 首个成员验证 au64ReconnMs 折叠无越界 */
  yw__pair_nodes(pLow, &stC);
  YW_CHECK(2u == yw_share_net_members(pLow->pstNet, aMem, 4u));
  YW_CHECK(DM_SUCCESS == yw_share_net_forget(pLow->pstNet, pcHighId));
  YW_CHECK((1u == yw_share_net_members(pLow->pstNet, aMem, 4u)) &&
           (0 == strcmp(aMem[0].acId, aIdC)));
  YW_CHECK(yw__hash_file(aDatPath, aDig, &u64DatSz1) && (u64DatSz1 == u64DatSz0));

  yw_share_net_destroy(stC.pstNet);
  yw_share_net_destroy(pLow->pstNet);
  yw__drain_ms(30u);
  return;
}

static bool_t yw__has_u32(const uint32 *puArr, uint32 uCnt, uint32 uVal)
{
  uint32 uI = 0u;
  for (uI = 0u; (NULL != puArr) && (uI < uCnt); uI++)
  {
    if (puArr[uI] == uVal)
    {
      return DM_TRUE;
    }
  }
  return DM_FALSE;
}

/* YW-058: 跨 OS Cmd<->Ctrl 双向互换 vs 同构直通 + 切入修饰键同步 + 切离/3xEsc/断线/超时零卡键 */
static void test_share_058_cross_os_and_antistuck(const char *pTmp)
{
  yw_share_ctrl_t *pCtrl = NULL;
  yw_share_ctrl_t *pRecv = NULL;
  yw_share_rect_st stDisp = {0, 0, 1920, 1080};
  yw_share_in_ev_st stEv;
  yw_share_in_ev_st astModEv[4];
  yw_share_ctrl_act_st stAct;
  uint32 auDrain[YW_SHARE_KEY_TRACK_MAX];
  uint32 uCnt = 0u;
  uint32 uExtra = 0u;
  char aStg1[320];
  char aStg2[320];

  /* 1) 异构 OS (Mac<->Win, Mac<->Linux) 双向 Cmd<->Ctrl 互换，Shift/Alt/Caps 保持不变 */
  YW_CHECK(YW_SHARE_VK_LCONTROL ==
           yw_share_ctrl_map_vk_os(YW_SHARE_OS_MAC, YW_SHARE_OS_WIN, YW_SHARE_VK_LWIN));
  YW_CHECK(YW_SHARE_VK_RCONTROL ==
           yw_share_ctrl_map_vk_os(YW_SHARE_OS_MAC, YW_SHARE_OS_WIN, YW_SHARE_VK_RWIN));
  YW_CHECK(YW_SHARE_VK_LWIN ==
           yw_share_ctrl_map_vk_os(YW_SHARE_OS_MAC, YW_SHARE_OS_WIN, YW_SHARE_VK_LCONTROL));
  YW_CHECK(YW_SHARE_VK_RWIN ==
           yw_share_ctrl_map_vk_os(YW_SHARE_OS_MAC, YW_SHARE_OS_WIN, YW_SHARE_VK_RCONTROL));
  YW_CHECK(YW_SHARE_VK_LWIN ==
           yw_share_ctrl_map_vk_os(YW_SHARE_OS_WIN, YW_SHARE_OS_MAC, YW_SHARE_VK_CONTROL));
  YW_CHECK(YW_SHARE_VK_LCONTROL ==
           yw_share_ctrl_map_vk_os(YW_SHARE_OS_MAC, YW_SHARE_OS_LINUX, YW_SHARE_VK_LWIN));
  YW_CHECK(YW_SHARE_VK_LWIN ==
           yw_share_ctrl_map_vk_os(YW_SHARE_OS_LINUX, YW_SHARE_OS_MAC, YW_SHARE_VK_LCONTROL));
  YW_CHECK(YW_SHARE_VK_LSHIFT ==
           yw_share_ctrl_map_vk_os(YW_SHARE_OS_MAC, YW_SHARE_OS_WIN, YW_SHARE_VK_LSHIFT));
  YW_CHECK(YW_SHARE_VK_LMENU ==
           yw_share_ctrl_map_vk_os(YW_SHARE_OS_WIN, YW_SHARE_OS_MAC, YW_SHARE_VK_LMENU));
  YW_CHECK(0x43u == yw_share_ctrl_map_vk_os(YW_SHARE_OS_MAC, YW_SHARE_OS_WIN, 0x43u));

  YW_CHECK(
      (YW_SHARE_MOD_CTRL | YW_SHARE_MOD_SHIFT | YW_SHARE_MOD_ALT | YW_SHARE_MOD_CAPS) ==
      yw_share_ctrl_map_mods_os(YW_SHARE_OS_MAC, YW_SHARE_OS_WIN,
                                YW_SHARE_MOD_META | YW_SHARE_MOD_SHIFT | YW_SHARE_MOD_ALT |
                                    YW_SHARE_MOD_CAPS));
  YW_CHECK(YW_SHARE_MOD_META ==
           yw_share_ctrl_map_mods_os(YW_SHARE_OS_WIN, YW_SHARE_OS_MAC, YW_SHARE_MOD_CTRL));
  YW_CHECK((YW_SHARE_MOD_CTRL | YW_SHARE_MOD_META) ==
           yw_share_ctrl_map_mods_os(YW_SHARE_OS_WIN, YW_SHARE_OS_MAC,
                                     YW_SHARE_MOD_CTRL | YW_SHARE_MOD_META));

  /* 事件级：Mac ⌘C -> Win Ctrl+C；Win Ctrl+V -> Mac ⌘V */
  memset(&stEv, 0, sizeof(stEv));
  stEv.u8Kind = (uint8)YW_SHARE_IN_KEY;
  stEv.u32Key = 0x43u;
  stEv.u32Mods = YW_SHARE_MOD_META;
  yw_share_ctrl_map_ev_os(YW_SHARE_OS_MAC, YW_SHARE_OS_WIN, &stEv);
  YW_CHECK((0x43u == stEv.u32Key) && (YW_SHARE_MOD_CTRL == stEv.u32Mods));

  memset(&stEv, 0, sizeof(stEv));
  stEv.u8Kind = (uint8)YW_SHARE_IN_KEY;
  stEv.u32Key = YW_SHARE_VK_LCONTROL;
  stEv.u32Mods = YW_SHARE_MOD_CTRL;
  yw_share_ctrl_map_ev_os(YW_SHARE_OS_WIN, YW_SHARE_OS_MAC, &stEv);
  YW_CHECK((YW_SHARE_VK_LWIN == stEv.u32Key) && (YW_SHARE_MOD_META == stEv.u32Mods));

  /* 2) 同构系统与未知 OS 保持原样直通 */
  YW_CHECK(YW_SHARE_VK_LWIN ==
           yw_share_ctrl_map_vk_os(YW_SHARE_OS_MAC, YW_SHARE_OS_MAC, YW_SHARE_VK_LWIN));
  YW_CHECK(YW_SHARE_VK_LCONTROL ==
           yw_share_ctrl_map_vk_os(YW_SHARE_OS_WIN, YW_SHARE_OS_WIN, YW_SHARE_VK_LCONTROL));
  YW_CHECK(YW_SHARE_VK_LCONTROL ==
           yw_share_ctrl_map_vk_os(YW_SHARE_OS_WIN, YW_SHARE_OS_LINUX, YW_SHARE_VK_LCONTROL));
  YW_CHECK(YW_SHARE_VK_LWIN == yw_share_ctrl_map_vk_os(0u, YW_SHARE_OS_WIN, YW_SHARE_VK_LWIN));
  YW_CHECK(YW_SHARE_MOD_META ==
           yw_share_ctrl_map_mods_os(YW_SHARE_OS_MAC, YW_SHARE_OS_MAC, YW_SHARE_MOD_META));
  YW_CHECK(YW_SHARE_MOD_CTRL ==
           yw_share_ctrl_map_mods_os(YW_SHARE_OS_WIN, YW_SHARE_OS_LINUX, YW_SHARE_MOD_CTRL));

  /* 3) 控端切入携带修饰键 + 3xEsc 强退后残留按下键自动补发 KEY_UP */
  (void)snprintf(aStg1, sizeof(aStg1), "%s/stg058_c", pTmp);
  (void)snprintf(aStg2, sizeof(aStg2), "%s/stg058_r", pTmp);
  YW_CHECK((DM_SUCCESS == yw_share_ctrl_create(aStg1, NULL, &pCtrl)) &&
           (DM_SUCCESS == yw_share_ctrl_create(aStg2, NULL, &pRecv)));
  yw_share_ctrl_set_perms(pCtrl, DM_TRUE, DM_FALSE);
  yw_share_ctrl_set_displays(pCtrl, &stDisp, 1u);
  yw_share_ctrl_set_neighbor(pCtrl, YW_EDGE_RIGHT, "peer_win");

  /* 本地同时按下左右 Shift 与普通键 'B'，再携 Shift 越边进入远端 */
  stEv = (yw_share_in_ev_st){.u8Kind = YW_SHARE_IN_KEY,
                             .u32Key = YW_SHARE_VK_LSHIFT,
                             .u32Mods = YW_SHARE_MOD_SHIFT,
                             .u64MonoMs = 100u};
  YW_CHECK(!yw_share_ctrl_on_local(pCtrl, &stEv, &stAct));
  stEv = (yw_share_in_ev_st){.u8Kind = YW_SHARE_IN_KEY,
                             .u32Key = YW_SHARE_VK_RSHIFT,
                             .u32Mods = YW_SHARE_MOD_SHIFT,
                             .u64MonoMs = 105u};
  YW_CHECK(!yw_share_ctrl_on_local(pCtrl, &stEv, &stAct));
  stEv = (yw_share_in_ev_st){.u8Kind = YW_SHARE_IN_KEY,
                             .u32Key = 0x42u,
                             .u32Mods = YW_SHARE_MOD_SHIFT,
                             .u64MonoMs = 110u};
  YW_CHECK(!yw_share_ctrl_on_local(pCtrl, &stEv, &stAct));
  stEv = (yw_share_in_ev_st){.u8Kind = YW_SHARE_IN_MOVE,
                             .i32X = 1919,
                             .i32Y = 500,
                             .u32Mods = YW_SHARE_MOD_SHIFT,
                             .u64MonoMs = 200u};
  YW_CHECK(!yw_share_ctrl_on_local(pCtrl, &stEv, &stAct));
  stEv.u64MonoMs = 290u;
  YW_CHECK(yw_share_ctrl_on_local(pCtrl, &stEv, &stAct) && stAct.bEnterRemote &&
           (YW_SHARE_MOD_SHIFT == stAct.u32RemoteMods));

  /* 本地已按下普通键 'B' 抬起不发远端；右 Shift 抬起但左 Shift 仍按住时不得提前移出规范左 Shift */
  stEv = (yw_share_in_ev_st){.u8Kind = YW_SHARE_IN_KEY,
                             .u8Up = 1u,
                             .u32Key = 0x42u,
                             .u32Mods = YW_SHARE_MOD_SHIFT,
                             .u64MonoMs = 310u};
  YW_CHECK((!yw_share_ctrl_on_local(pCtrl, &stEv, &stAct)) && (!stAct.bSendInput));
  stEv = (yw_share_in_ev_st){.u8Kind = YW_SHARE_IN_KEY,
                             .u8Up = 1u,
                             .u32Key = YW_SHARE_VK_RSHIFT,
                             .u32Mods = YW_SHARE_MOD_SHIFT,
                             .u64MonoMs = 315u};
  YW_CHECK((!yw_share_ctrl_on_local(pCtrl, &stEv, &stAct)) && (!stAct.bSendInput));
  stEv = (yw_share_in_ev_st){.u8Kind = YW_SHARE_IN_KEY,
                             .u8Up = 1u,
                             .u32Key = YW_SHARE_VK_LSHIFT,
                             .u32Mods = 0u,
                             .u64MonoMs = 320u};
  YW_CHECK((!yw_share_ctrl_on_local(pCtrl, &stEv, &stAct)) && stAct.bSendInput);

  /* 控远端期间按下 Ctrl + 'A'，释放 'A'，再按住 'C'，此时 3xEsc 强退 */
  stEv = (yw_share_in_ev_st){.u8Kind = YW_SHARE_IN_KEY,
                             .u32Key = YW_SHARE_VK_LCONTROL,
                             .u32Mods = YW_SHARE_MOD_CTRL,
                             .u64MonoMs = 400u};
  YW_CHECK(yw_share_ctrl_on_local(pCtrl, &stEv, &stAct) && stAct.bSendInput);
  stEv = (yw_share_in_ev_st){.u8Kind = YW_SHARE_IN_KEY,
                             .u32Key = 0x41u,
                             .u32Mods = YW_SHARE_MOD_CTRL,
                             .u64MonoMs = 410u};
  YW_CHECK(yw_share_ctrl_on_local(pCtrl, &stEv, &stAct) && stAct.bSendInput);
  stEv.u8Up = 1u;
  stEv.u64MonoMs = 420u;
  YW_CHECK(yw_share_ctrl_on_local(pCtrl, &stEv, &stAct) && stAct.bSendInput);
  stEv = (yw_share_in_ev_st){.u8Kind = YW_SHARE_IN_KEY,
                             .u32Key = 0x43u,
                             .u32Mods = YW_SHARE_MOD_CTRL,
                             .u64MonoMs = 430u};
  YW_CHECK(yw_share_ctrl_on_local(pCtrl, &stEv, &stAct) && stAct.bSendInput);

  stEv = (yw_share_in_ev_st){.u8Kind = YW_SHARE_IN_KEY,
                             .u32Key = YW_SHARE_KEY_ESC,
                             .u32Mods = YW_SHARE_MOD_CTRL,
                             .u64MonoMs = 500u};
  YW_CHECK(yw_share_ctrl_on_local(pCtrl, &stEv, &stAct) && (!stAct.bLeaveRemote));
  stEv.u8Up = 1u;
  stEv.u64MonoMs = 520u;
  YW_CHECK(yw_share_ctrl_on_local(pCtrl, &stEv, &stAct));
  stEv.u8Up = 0u;
  stEv.u64MonoMs = 550u;
  YW_CHECK(yw_share_ctrl_on_local(pCtrl, &stEv, &stAct) && (!stAct.bLeaveRemote));
  stEv.u8Up = 1u;
  stEv.u64MonoMs = 570u;
  YW_CHECK(yw_share_ctrl_on_local(pCtrl, &stEv, &stAct));
  stEv.u8Up = 0u;
  stEv.u64MonoMs = 600u;
  YW_CHECK(yw_share_ctrl_on_local(pCtrl, &stEv, &stAct) && stAct.bLeaveRemote &&
           (YW_CTRL_LOCAL == yw_share_ctrl_mode(pCtrl)) && (2u == stAct.u32ReleaseCnt) &&
           yw__has_u32(stAct.au32ReleaseKeys, stAct.u32ReleaseCnt, YW_SHARE_VK_LCONTROL) &&
           yw__has_u32(stAct.au32ReleaseKeys, stAct.u32ReleaseCnt, 0x43u) &&
           (!yw__has_u32(stAct.au32ReleaseKeys, stAct.u32ReleaseCnt, 0x41u)));

  /* 4) 被控端切入修饰键同步 + 右修饰键抬起配对清理 + 断线/请回/超时释放全部残留按下键 */
  yw_share_ctrl_set_perms(pRecv, DM_TRUE, DM_FALSE);
  yw_share_ctrl_on_remote_enter(pRecv, "peer_mac", 300, 300);
  uCnt = yw_share_ctrl_sync_enter_mods(pRecv, YW_SHARE_MOD_CTRL | YW_SHARE_MOD_SHIFT, astModEv);
  YW_CHECK((2u == uCnt) && (YW_SHARE_VK_LCONTROL == astModEv[0].u32Key) &&
           (0u == astModEv[0].u8Up) && (YW_SHARE_VK_LSHIFT == astModEv[1].u32Key) &&
           (0u == astModEv[1].u8Up));
  /* 右 Shift 抬起且 Shift 修饰位归零时，自动配对释放切入同步按下的左 Shift */
  uExtra = yw_share_ctrl_track_remote_key(pRecv, YW_SHARE_VK_RSHIFT, 1u, YW_SHARE_MOD_CTRL);
  YW_CHECK(YW_SHARE_VK_LSHIFT == uExtra);
  /* 注入按下 'D'，随后被控端动鼠请回 -> 自动输出 Ctrl 与 'D' 待释放，且清空无残留 */
  YW_CHECK(0u == yw_share_ctrl_track_remote_key(pRecv, 0x44u, 0u, YW_SHARE_MOD_CTRL));
  stEv = (yw_share_in_ev_st){.u8Kind = YW_SHARE_IN_MOVE, .i32X = 340, .i32Y = 300};
  YW_CHECK((!yw_share_ctrl_on_local(pRecv, &stEv, &stAct)) && stAct.bSendTakeBack &&
           (2u == stAct.u32ReleaseCnt) &&
           yw__has_u32(stAct.au32ReleaseKeys, stAct.u32ReleaseCnt, YW_SHARE_VK_LCONTROL) &&
           yw__has_u32(stAct.au32ReleaseKeys, stAct.u32ReleaseCnt, 0x44u));
  YW_CHECK(0u == yw_share_ctrl_drain_injected_keys(pRecv, auDrain));

  /* 断线 (force_local) 与超时 (tick stall) 同样释放全部残留按键 */
  yw_share_ctrl_on_remote_enter(pRecv, "peer_mac", 100, 100);
  YW_CHECK(0u == yw_share_ctrl_track_remote_key(pRecv, YW_SHARE_VK_LMENU, 0u, YW_SHARE_MOD_ALT));
  yw_share_ctrl_force_local(pRecv, &stAct);
  YW_CHECK((1u == stAct.u32ReleaseCnt) && (YW_SHARE_VK_LMENU == stAct.au32ReleaseKeys[0]));

  yw_share_ctrl_on_remote_enter(pRecv, "peer_mac", 100, 100);
  yw_share_ctrl_on_remote_hb(pRecv, 1000u);
  YW_CHECK(0u == yw_share_ctrl_track_remote_key(pRecv, YW_SHARE_VK_LWIN, 0u, YW_SHARE_MOD_META));
  yw_share_ctrl_tick(pRecv, 1000u + YW_SHARE_STALL_MS + 10u, &stAct);
  YW_CHECK(stAct.bStalled && (1u == stAct.u32ReleaseCnt) &&
           (YW_SHARE_VK_LWIN == stAct.au32ReleaseKeys[0]));

  yw_share_ctrl_destroy(pRecv);
  yw_share_ctrl_destroy(pCtrl);
}

/* YW-062: Win 扩展键判定 + wScan 辅助函数 + 未知键码在本地直通/控远端吞掉不穿透 */
static void test_share_062_ext_scan_and_unknown_key(const char *pTmp)
{
  static const uint32 s_auExt[] = {0x25u, 0x26u, 0x27u, 0x28u, 0x2Du, 0x2Eu, 0x24u,
                                   0x23u, 0x21u, 0x22u, 0xA3u, 0xA5u, 0x5Bu, 0x5Cu,
                                   0x5Du, 0x6Fu, 0x90u, 0x2Cu, 0x03u};
  static const uint32 s_auStd[] = {0x41u, 0xA2u, 0xA4u, 0xA0u, 0x0Du, 0x1Bu, 0x08u, 0x60u, 0u,
                                   YW_SHARE_KEY_UNKNOWN};
  uint32 uI = 0u;
  yw_share_ctrl_t *pCtrl = NULL;
  yw_share_rect_st stDisp = {0, 0, 1920, 1080};
  yw_share_in_ev_st stEv;
  yw_share_ctrl_act_st stAct;
  char aStg[320];

  for (uI = 0u; uI < (sizeof(s_auExt) / sizeof(s_auExt[0])); uI++)
  {
    YW_CHECK(DM_TRUE == yw_plat_share_key_is_extended(s_auExt[uI]));
  }
  for (uI = 0u; uI < (sizeof(s_auStd) / sizeof(s_auStd[0])); uI++)
  {
    YW_CHECK(DM_FALSE == yw_plat_share_key_is_extended(s_auStd[uI]));
  }
#if defined(_WIN32)
  YW_CHECK((0u != yw_plat_share_key_scan_code(0x25u)) &&
           (0u != yw_plat_share_key_scan_code(0x26u)) &&
           (0u != yw_plat_share_key_scan_code(0x27u)) &&
           (0u != yw_plat_share_key_scan_code(0x28u)) &&
           (0u != yw_plat_share_key_scan_code(0x2Eu)) &&
           (0u != yw_plat_share_key_scan_code(0x24u)) &&
           (0u != yw_plat_share_key_scan_code(0x23u)) &&
           (0u != yw_plat_share_key_scan_code(0xA3u)) &&
           (0u != yw_plat_share_key_scan_code(0x41u)) &&
           (0u == yw_plat_share_key_scan_code(0u)) &&
           (0u == yw_plat_share_key_scan_code(YW_SHARE_KEY_UNKNOWN)));
#endif

  /* 注入边界拒绝无效/未知键码 */
  memset(&stEv, 0, sizeof(stEv));
  stEv.u8Kind = (uint8)YW_SHARE_IN_KEY;
  stEv.u32Key = YW_SHARE_KEY_UNKNOWN;
  YW_CHECK(DM_INVALID == yw_plat_share_input_inject(&stEv));
  stEv.u32Key = 0u;
  YW_CHECK(DM_INVALID == yw_plat_share_input_inject(&stEv));

  /* 未知键在本地态绝不拦截；在控远端态吞掉本地但不发远端也不污染释放表 */
  (void)snprintf(aStg, sizeof(aStg), "%s/stg062", pTmp);
  YW_CHECK(DM_SUCCESS == yw_share_ctrl_create(aStg, NULL, &pCtrl));
  yw_share_ctrl_set_perms(pCtrl, DM_TRUE, DM_FALSE);
  yw_share_ctrl_set_displays(pCtrl, &stDisp, 1u);
  yw_share_ctrl_set_neighbor(pCtrl, YW_EDGE_RIGHT, "peer_r");

  stEv = (yw_share_in_ev_st){
      .u8Kind = YW_SHARE_IN_KEY, .u32Key = YW_SHARE_KEY_UNKNOWN, .u64MonoMs = 100u};
  YW_CHECK((!yw_share_ctrl_on_local(pCtrl, &stEv, &stAct)) && (!stAct.bSwallow) &&
           (!stAct.bSendInput));

  stEv = (yw_share_in_ev_st){
      .u8Kind = YW_SHARE_IN_MOVE, .i32X = 1919, .i32Y = 500, .u64MonoMs = 200u};
  YW_CHECK(!yw_share_ctrl_on_local(pCtrl, &stEv, &stAct));
  stEv.u64MonoMs = 290u;
  YW_CHECK(yw_share_ctrl_on_local(pCtrl, &stEv, &stAct) && stAct.bEnterRemote);

  stEv = (yw_share_in_ev_st){
      .u8Kind = YW_SHARE_IN_KEY, .u32Key = YW_SHARE_KEY_UNKNOWN, .u64MonoMs = 310u};
  YW_CHECK(yw_share_ctrl_on_local(pCtrl, &stEv, &stAct) && stAct.bSwallow && (!stAct.bSendInput));
  stEv.u32Key = 0u;
  YW_CHECK(yw_share_ctrl_on_local(pCtrl, &stEv, &stAct) && stAct.bSwallow && (!stAct.bSendInput));

  yw_share_ctrl_force_local(pCtrl, &stAct);
  YW_CHECK(stAct.bLeaveRemote && (0u == stAct.u32ReleaseCnt));
  yw_share_ctrl_destroy(pCtrl);
}

/* YW-059: Win 虚拟桌面 SendInput 0..65535 映射（含多屏负原点/4K/除零保护）与光标隐藏状态契约 */
static void test_share_059_win_abs_coord_and_cursor_state(void)
{
  int32 iP = 0;
  int32 iAbs = 0;
  int32 iBack = 0;

  /* 除零与退化尺寸保护 */
  YW_CHECK(0 == yw_plat_share_win_abs_coord(100, 0, 0));
  YW_CHECK(0 == yw_plat_share_win_abs_coord(100, 0, -1920));
  YW_CHECK(0 == yw_plat_share_win_abs_coord(50, 50, 1));

  /* 单屏 1920x1080 端点与越界钳位 */
  YW_CHECK(0 == yw_plat_share_win_abs_coord(0, 0, 1920));
  YW_CHECK(0 == yw_plat_share_win_abs_coord(-50, 0, 1920));
  YW_CHECK(65535 == yw_plat_share_win_abs_coord(1919, 0, 1920));
  YW_CHECK(65535 == yw_plat_share_win_abs_coord(2500, 0, 1920));

  /* 多屏负原点（左副屏 -1920..0 + 主屏 0..1920，总宽 3840）逐像素反解零偏差 */
  for (iP = -1920; iP < 1920; iP += 17)
  {
    iAbs = yw_plat_share_win_abs_coord(iP, -1920, 3840);
    YW_CHECK((iAbs >= 0) && (iAbs <= 65535));
    iBack = -1920 + (int32)(((int64)iAbs * 3840LL) / 65536LL);
    YW_CHECK(iBack == iP);
  }
  YW_CHECK(0 == yw_plat_share_win_abs_coord(-1920, -1920, 3840));
  YW_CHECK(65535 == yw_plat_share_win_abs_coord(1919, -1920, 3840));

  /* 4K 高 DPI (3840x2160) 关键点验证 */
  iAbs = yw_plat_share_win_abs_coord(1, 0, 3840);
  YW_CHECK(1 == (int32)(((int64)iAbs * 3840LL) / 65536LL));
  iAbs = yw_plat_share_win_abs_coord(2158, 0, 2160);
  YW_CHECK(2158 == (int32)(((int64)iAbs * 2160LL) / 65536LL));

  /* 初始光标可见且幂等恢复不扰动桌面 */
  YW_CHECK(DM_FALSE == yw_plat_share_input_cursor_hidden());
  yw_plat_share_input_set_cursor_hidden(DM_FALSE);
  YW_CHECK(DM_FALSE == yw_plat_share_input_cursor_hidden());
}

/* YW-060: 鼠标中键(2)与前进/后退侧键(3/4)线编码、吞键转发、非法键码拒绝与切离防卡键释放闭环 */
static void test_share_060_mid_and_xbuttons(const char *pTmp)
{
  yw_share_ctrl_t *pCtrl = NULL;
  yw_share_ctrl_t *pRecv = NULL;
  yw_share_rect_st stDisp = {0, 0, 1920, 1080};
  yw_share_in_ev_st stEv;
  yw_share_in_ev_st stDec;
  yw_share_ctrl_act_st stAct;
  uint8 aWire[YW_SHARE_WIRE_INPUT_LEN];
  uint16 uBtn = 0u;
  uint16 uMask = 0u;
  char aStg1[320];
  char aStg2[320];

  /* 1) 线格式 0..4 全按键无损往返，越界按键注入拒绝 */
  for (uBtn = 0u; uBtn < YW_SHARE_BTN_MAX; uBtn++)
  {
    memset(&stEv, 0, sizeof(stEv));
    stEv.u8Kind = (uint8)YW_SHARE_IN_BTN;
    stEv.u16Btn = uBtn;
    stEv.u8Up = (uint8)(uBtn & 1u);
    YW_CHECK(YW_SHARE_WIRE_INPUT_LEN == yw_share_wire_enc_input(aWire, &stEv));
    YW_CHECK(yw_share_wire_dec_input(aWire, sizeof(aWire), &stDec) &&
             (YW_SHARE_IN_BTN == stDec.u8Kind) && (uBtn == stDec.u16Btn) &&
             (stEv.u8Up == stDec.u8Up));
  }
  memset(&stEv, 0, sizeof(stEv));
  stEv.u8Kind = (uint8)YW_SHARE_IN_BTN;
  stEv.u16Btn = YW_SHARE_BTN_MAX;
  YW_CHECK(DM_INVALID == yw_plat_share_input_inject(&stEv));
  stEv.u16Btn = (uint16)(YW_SHARE_BTN_MAX + 3u);
  YW_CHECK(DM_INVALID == yw_plat_share_input_inject(&stEv));

  /* 2) 控端：本地预按中键抬起不吞；远端按下中键+X1+X2 后 3xEsc 自动释放残留按钮，非法键吞掉不发 */
  (void)snprintf(aStg1, sizeof(aStg1), "%s/stg060_c", pTmp);
  (void)snprintf(aStg2, sizeof(aStg2), "%s/stg060_r", pTmp);
  YW_CHECK((DM_SUCCESS == yw_share_ctrl_create(aStg1, NULL, &pCtrl)) &&
           (DM_SUCCESS == yw_share_ctrl_create(aStg2, NULL, &pRecv)));
  yw_share_ctrl_set_perms(pCtrl, DM_TRUE, DM_FALSE);
  yw_share_ctrl_set_displays(pCtrl, &stDisp, 1u);
  yw_share_ctrl_set_neighbor(pCtrl, YW_EDGE_RIGHT, "peer_b");

  /* 本地态非法/越界鼠标侧键（含钩子归一化的 YW_SHARE_BTN_MAX）正常透传本机 */
  stEv = (yw_share_in_ev_st){
      .u8Kind = YW_SHARE_IN_BTN, .u16Btn = YW_SHARE_BTN_MAX, .u8Up = 0u, .u64MonoMs = 90u};
  YW_CHECK((!yw_share_ctrl_on_local(pCtrl, &stEv, &stAct)) && (!stAct.bSwallow) &&
           (!stAct.bSendInput));
  stEv.u8Up = 1u;
  stEv.u64MonoMs = 95u;
  YW_CHECK((!yw_share_ctrl_on_local(pCtrl, &stEv, &stAct)) && (!stAct.bSwallow) &&
           (!stAct.bSendInput));

  stEv = (yw_share_in_ev_st){
      .u8Kind = YW_SHARE_IN_BTN, .u16Btn = YW_SHARE_BTN_MIDDLE, .u8Up = 0u, .u64MonoMs = 100u};
  YW_CHECK(!yw_share_ctrl_on_local(pCtrl, &stEv, &stAct));
  stEv = (yw_share_in_ev_st){
      .u8Kind = YW_SHARE_IN_MOVE, .i32X = 1919, .i32Y = 500, .u64MonoMs = 200u};
  YW_CHECK(!yw_share_ctrl_on_local(pCtrl, &stEv, &stAct));
  stEv.u64MonoMs = 290u;
  YW_CHECK(yw_share_ctrl_on_local(pCtrl, &stEv, &stAct) && stAct.bEnterRemote);

  stEv = (yw_share_in_ev_st){
      .u8Kind = YW_SHARE_IN_BTN, .u16Btn = YW_SHARE_BTN_MIDDLE, .u8Up = 1u, .u64MonoMs = 300u};
  YW_CHECK((!yw_share_ctrl_on_local(pCtrl, &stEv, &stAct)) && (!stAct.bSendInput));

  stEv = (yw_share_in_ev_st){
      .u8Kind = YW_SHARE_IN_BTN, .u16Btn = YW_SHARE_BTN_MAX, .u8Up = 0u, .u64MonoMs = 310u};
  YW_CHECK(yw_share_ctrl_on_local(pCtrl, &stEv, &stAct) && stAct.bSwallow && (!stAct.bSendInput));
  stEv.u8Up = 1u;
  stEv.u64MonoMs = 315u;
  YW_CHECK(yw_share_ctrl_on_local(pCtrl, &stEv, &stAct) && stAct.bSwallow && (!stAct.bSendInput));
  stEv.u16Btn = (uint16)(YW_SHARE_BTN_MAX + 3u);
  stEv.u8Up = 0u;
  stEv.u64MonoMs = 318u;
  YW_CHECK(yw_share_ctrl_on_local(pCtrl, &stEv, &stAct) && stAct.bSwallow && (!stAct.bSendInput));

  stEv = (yw_share_in_ev_st){
      .u8Kind = YW_SHARE_IN_BTN, .u16Btn = YW_SHARE_BTN_MIDDLE, .u8Up = 0u, .u64MonoMs = 320u};
  YW_CHECK(yw_share_ctrl_on_local(pCtrl, &stEv, &stAct) && stAct.bSwallow && stAct.bSendInput);
  stEv = (yw_share_in_ev_st){
      .u8Kind = YW_SHARE_IN_BTN, .u16Btn = YW_SHARE_BTN_X1, .u8Up = 0u, .u64MonoMs = 330u};
  YW_CHECK(yw_share_ctrl_on_local(pCtrl, &stEv, &stAct) && stAct.bSwallow && stAct.bSendInput);
  stEv = (yw_share_in_ev_st){
      .u8Kind = YW_SHARE_IN_BTN, .u16Btn = YW_SHARE_BTN_X2, .u8Up = 0u, .u64MonoMs = 340u};
  YW_CHECK(yw_share_ctrl_on_local(pCtrl, &stEv, &stAct) && stAct.bSwallow && stAct.bSendInput);
  stEv.u8Up = 1u;
  stEv.u64MonoMs = 350u;
  YW_CHECK(yw_share_ctrl_on_local(pCtrl, &stEv, &stAct) && stAct.bSwallow && stAct.bSendInput);

  yw_share_ctrl_force_local(pCtrl, &stAct);
  uMask = (uint16)((1u << YW_SHARE_BTN_MIDDLE) | (1u << YW_SHARE_BTN_X1));
  YW_CHECK(stAct.bLeaveRemote && (uMask == stAct.u16ReleaseBtns));

  /* 3) 被控端：追踪中键/侧键按下，takeBack/断线/超时均输出完整释放位掩码且无残留 */
  yw_share_ctrl_set_perms(pRecv, DM_TRUE, DM_FALSE);
  yw_share_ctrl_on_remote_enter(pRecv, "peer_a", 400, 400);
  YW_CHECK((uint16)(1u << YW_SHARE_BTN_MIDDLE) ==
           yw_share_ctrl_track_remote_btn(pRecv, YW_SHARE_BTN_MIDDLE, 0u));
  YW_CHECK((uint16)((1u << YW_SHARE_BTN_MIDDLE) | (1u << YW_SHARE_BTN_X2)) ==
           yw_share_ctrl_track_remote_btn(pRecv, YW_SHARE_BTN_X2, 0u));
  stEv = (yw_share_in_ev_st){.u8Kind = YW_SHARE_IN_MOVE, .i32X = 430, .i32Y = 400};
  YW_CHECK((!yw_share_ctrl_on_local(pRecv, &stEv, &stAct)) && stAct.bSendTakeBack &&
           ((uint16)((1u << YW_SHARE_BTN_MIDDLE) | (1u << YW_SHARE_BTN_X2)) ==
            stAct.u16ReleaseBtns));
  YW_CHECK(0u == yw_share_ctrl_drain_injected_btns(pRecv));

  yw_share_ctrl_on_remote_enter(pRecv, "peer_a", 100, 100);
  YW_CHECK((uint16)(1u << YW_SHARE_BTN_X1) ==
           yw_share_ctrl_track_remote_btn(pRecv, YW_SHARE_BTN_X1, 0u));
  yw_share_ctrl_force_local(pRecv, &stAct);
  YW_CHECK((uint16)(1u << YW_SHARE_BTN_X1) == stAct.u16ReleaseBtns);

  yw_share_ctrl_on_remote_enter(pRecv, "peer_a", 100, 100);
  yw_share_ctrl_on_remote_hb(pRecv, 1000u);
  YW_CHECK((uint16)(1u << YW_SHARE_BTN_MIDDLE) ==
           yw_share_ctrl_track_remote_btn(pRecv, YW_SHARE_BTN_MIDDLE, 0u));
  yw_share_ctrl_tick(pRecv, 1000u + YW_SHARE_STALL_MS + 10u, &stAct);
  YW_CHECK(stAct.bStalled && ((uint16)(1u << YW_SHARE_BTN_MIDDLE) == stAct.u16ReleaseBtns));

  yw_share_ctrl_destroy(pRecv);
  yw_share_ctrl_destroy(pCtrl);
}

/* YW-061: 1/120 高精度滚轮传输、双轴斜滚与跨 OS 方向/步长归一化 */
static void test_share_061_highres_dual_axis_wheel(void)
{
  yw_share_in_ev_st stEv;
  yw_share_in_ev_st stDec;
  uint8 aWire[YW_SHARE_WIRE_INPUT_LEN];
  int32 iWireX = 0;
  int32 iWireY = 0;
  int32 iMacY = 0;
  int32 iMacX = 0;

  /* 1) 线格式完整承载 1/120 小刻度与双轴斜滚（如 Win 触控板 +15/-30 不截断归零） */
  memset(&stEv, 0, sizeof(stEv));
  stEv.u8Kind = (uint8)YW_SHARE_IN_WHEEL;
  stEv.i32X = -15;
  stEv.i32Y = 30;
  stEv.u32Mods = YW_SHARE_MOD_META;
  YW_CHECK(YW_SHARE_WIRE_INPUT_LEN == yw_share_wire_enc_input(aWire, &stEv));
  YW_CHECK(yw_share_wire_dec_input(aWire, sizeof(aWire), &stDec) &&
           (YW_SHARE_IN_WHEEL == stDec.u8Kind) && (-15 == stDec.i32X) && (30 == stDec.i32Y));
  /* Mac Cmd+滚轮 -> Win Ctrl+滚轮缩放修饰同步且保持双轴 1/120 值 */
  yw_share_ctrl_map_ev_os(YW_SHARE_OS_MAC, YW_SHARE_OS_WIN, &stDec);
  YW_CHECK((YW_SHARE_MOD_CTRL == stDec.u32Mods) && (-15 == stDec.i32X) && (30 == stDec.i32Y));

  /* 2) Mac 连续触控板双轴斜滚：向下(-5px)且向右(Mac Axis2=-10px) -> 线格式 Y=-20, X=+40 */
  yw_plat_share_wheel_from_mac(DM_TRUE, 0, 0, -5, -10, &iWireX, &iWireY);
  YW_CHECK((40 == iWireX) && (-20 == iWireY));
  /* 注入回 Mac 像素值完全无损往返：MacY=-5, MacX=-10 */
  yw_plat_share_wheel_to_mac_px(iWireX, iWireY, &iMacY, &iMacX);
  YW_CHECK((-5 == iMacY) && (-10 == iMacX));

  /* 3) Mac 离散滚轮按 Line*120 映射且水平取反（Axis1=+1 上滚 -> +120，Axis2=+1 左滚 -> -120） */
  yw_plat_share_wheel_from_mac(DM_FALSE, 1, 1, 10, 10, &iWireX, &iWireY);
  YW_CHECK((-120 == iWireX) && (120 == iWireY));
  /* 离散模式 Line==0 但 Point!=0 时安全回退到像素换算 */
  yw_plat_share_wheel_from_mac(DM_FALSE, 0, 0, -3, 2, &iWireX, &iWireY);
  YW_CHECK((-8 == iWireX) && (-12 == iWireY));

  /* 4) Win -> Mac 方向与步长归一化：Win 1 格(+120 上, +120 右) -> Mac (+30px 上, -30px 右) */
  yw_plat_share_wheel_to_mac_px(120, 120, &iMacY, &iMacX);
  YW_CHECK((30 == iMacY) && (-30 == iMacX));
  /* Win 高精度触控板小刻度 (+15, -1) 不归零 */
  yw_plat_share_wheel_to_mac_px(-1, 15, &iMacY, &iMacX);
  YW_CHECK((4 == iMacY) && (1 == iMacX));
  yw_plat_share_wheel_to_mac_px(0, 0, &iMacY, &iMacX);
  YW_CHECK((0 == iMacY) && (0 == iMacX));

  /* 5) Win 注入 16-bit 防溢出钳位与 (0,0) 零开销直返 */
  YW_CHECK((YW_SHARE_WHEEL_WIN_MAX == yw_plat_share_wheel_clamp_win(100000)) &&
           (-YW_SHARE_WHEEL_WIN_MAX == yw_plat_share_wheel_clamp_win(-100000)) &&
           (15 == yw_plat_share_wheel_clamp_win(15)));
  memset(&stEv, 0, sizeof(stEv));
  stEv.u8Kind = (uint8)YW_SHARE_IN_WHEEL;
  YW_CHECK(DM_SUCCESS == yw_plat_share_input_inject(&stEv));
}

static void test_share_083_ask_timeout_and_local_ip(const char *pTmp)
{
  yw_node_ctx_st stA = {0};
  yw_node_ctx_st stB = {0};
  yw_node_ctx_st stC = {0};
  yw_node_ctx_st stD = {0};
  yw_share_net_ops_st stOpsD = {yw__on_ev, yw__on_app, yw__on_link, &stD};
  yw_share_net_cfg_st stCfgD = {NULL, "Peer83D", 0u, 0u, 0u, 60000u, 600u};
  char aDA[320];
  char aDB[320];
  char aDC[320];
  char aDD[320];
  char aCd[10];
  char aIp[64] = {0};
  struct sockaddr_in stIpAd;

  /* 1) YW-083 Bug #4: yw_share_net_local_ip 必返回合法 IPv4 字符串 */
  yw_share_net_local_ip(aIp);
  YW_CHECK(('\0' != aIp[0]) && (0 == dm_ip4_addr(aIp, (int)YW_SHARE_PORT_DEFAULT, &stIpAd)));

  /* 2) YW-083 Bug #1: 发起端发完 JPRF 进 YW__S_ASK，等待超过
   * 5000ms（5800ms）不超时断开，随后允许成功入组 */
  (void)(snprintf(aDA, sizeof(aDA), "%s/n83A", pTmp), snprintf(aDB, sizeof(aDB), "%s/n83B", pTmp),
         snprintf(aDC, sizeof(aDC), "%s/n83C", pTmp), snprintf(aDD, sizeof(aDD), "%s/n83D", pTmp));
  stCfgD.pcDataDir = aDD;
  YW_CHECK(yw__mk_net(aDA, "Host83", 60000u, &stA) && yw__mk_net(aDB, "Peer83B", 60000u, &stB) &&
           yw__mk_net(aDC, "Peer83C", 60000u, &stC) &&
           (DM_SUCCESS == yw_share_net_create(&stCfgD, &stOpsD, &stD.pstNet)));
  yw_share_net_code(stA.pstNet, aCd);
  YW_CHECK((DM_SUCCESS ==
            yw_share_net_join(stB.pstNet, "127.0.0.1", yw_share_net_port(stA.pstNet), aCd)) &&
           yw__wait_ge(&stA.u32AskCnt, 1u, 4000u));

  yw__drain_ms(5800u);
  YW_CHECK((0u == stB.u32FailCnt) && (0u == stA.u32DiscCnt) && (0u == stB.u32DiscCnt) &&
           (0u == stA.u32AskCancelCnt) && (0u == stB.u32AskCancelCnt));

  YW_CHECK((DM_SUCCESS == yw_share_net_confirm(stA.pstNet, stA.acLastPeer, DM_TRUE)) &&
           yw__wait_ge(&stA.u32ConnCnt, 1u, 4000u) && yw__wait_ge(&stB.u32ConnCnt, 1u, 4000u) &&
           (stA.u32GroupCnt >= 1u) && (stB.u32GroupCnt >= 1u));

  /* 3) YW__S_ASK 态下被邀请端拒绝，发起端收到 JOIN_FAIL(DENIED) 且不误发 ASK_CANCEL */
  YW_CHECK((DM_SUCCESS ==
            yw_share_net_join(stC.pstNet, "127.0.0.1", yw_share_net_port(stA.pstNet), aCd)) &&
           yw__wait_ge(&stA.u32AskCnt, 2u, 4000u) &&
           (DM_SUCCESS == yw_share_net_confirm(stA.pstNet, stA.acLastPeer, DM_FALSE)) &&
           yw__wait_ge(&stC.u32FailCnt, 1u, 4000u) && (YW_SHARE_JOIN_WHY_DENIED == stC.u8LastWhy) &&
           (0u == stC.u32AskCancelCnt));

  /* 4) 短 u32AskMs(600ms) 出站超时：Host 不回复时，发起端触发 JOIN_FAIL(TIMEOUT) 并先关闭连接 */
  YW_CHECK((DM_SUCCESS ==
            yw_share_net_join(stD.pstNet, "127.0.0.1", yw_share_net_port(stA.pstNet), aCd)) &&
           yw__wait_ge(&stA.u32AskCnt, 3u, 4000u) && yw__wait_ge(&stD.u32FailCnt, 1u, 3000u) &&
           (YW_SHARE_JOIN_WHY_TIMEOUT == stD.u8LastWhy) && (0u == stD.u32AskCancelCnt) &&
           yw__wait_ge(&stA.u32AskCancelCnt, 1u, 3000u));

  yw_share_net_destroy(stD.pstNet), yw_share_net_destroy(stC.pstNet),
      yw_share_net_destroy(stB.pstNet), yw_share_net_destroy(stA.pstNet), yw__drain_ms(30u);
}

typedef struct yw_clip_xfer_node
{
  yw_node_ctx_st stBase;
  yw_share_xfer_t *pstClipXfer;
  uint32 u32ClipRecvCnt;
  uint32 u32ClipPathCnt;
  uint32 u32ClipAccRxCnt;
  uint32 u32ClipCancelRxCnt;
  uint32 u32LastCancelId;
  uint64 u64ClipBytes;
  char acLastTitle[64];
  char acLastPaths[1024];
} yw_clip_xfer_node_st;

static void yw__cx_on_app(const char *pId, uint8 uT, const uint8 *pB, uint32 uL, void *pU)
{
  yw_clip_xfer_node_st *pN = (yw_clip_xfer_node_st *)pU;
  if (NULL != pN)
  {
    if (YW_SM_CLIP_XFER_ACCEPT == uT)
    {
      pN->u32ClipAccRxCnt++;
    }
    else if ((YW_SM_CLIP_XFER_CANCEL == uT) && (uL >= 4u))
    {
      pN->u32ClipCancelRxCnt++;
      pN->u32LastCancelId = dm_frame_rd32(pB);
    }
    if ((NULL != pN->pstClipXfer) && (uT >= (uint8)YW_SM_CLIP_XFER_OFFER) &&
        (uT <= (uint8)YW_SM_CLIP_XFER_CANCEL))
    {
      yw_share_xfer_on_msg(pN->pstClipXfer, pId, uT, pB, uL);
    }
  }
}

static void yw__cx_on_paths(const char *pcPeerId, const char *pcTitle,
                            const char *pcLocalPathsUtf8, uint32 u32PathCnt, uint64 u64TotalBytes,
                            void *pU)
{
  yw_clip_xfer_node_st *pN = (yw_clip_xfer_node_st *)pU;
  (void)pcPeerId;
  if (NULL == pN)
  {
    return;
  }
  pN->u32ClipRecvCnt++;
  pN->u32ClipPathCnt = u32PathCnt;
  pN->u64ClipBytes = u64TotalBytes;
  (void)snprintf(pN->acLastTitle, sizeof(pN->acLastTitle), "%s", pcTitle ? pcTitle : "");
  (void)snprintf(pN->acLastPaths, sizeof(pN->acLastPaths), "%s",
                 pcLocalPathsUtf8 ? pcLocalPathsUtf8 : "");
}

/* YW-088: Win 虚拟 CapsLock 状态机 + Mac 字母大小写解析 + 跨机双向剪贴板文件传输闭环 */
static void test_share_088_caps_and_clip_file_xfer(const char *pTmp)
{
  bool_t bRemoteCaps = DM_FALSE;
  bool_t bCapsDown = DM_FALSE;

  /* 1) Windows 虚拟 bRemoteCaps 翻转、防长按重复翻转与退出接管同步 */
  yw_plat_share_caps_step(&bRemoteCaps, &bCapsDown, DM_FALSE, DM_FALSE, 0u, DM_FALSE);
  YW_CHECK((DM_FALSE == bRemoteCaps) && (DM_FALSE == bCapsDown));
  /* 接管态下敲 CapsLock -> 首次按下翻转，长按重复按下不翻转，抬起清按键态 */
  yw_plat_share_caps_step(&bRemoteCaps, &bCapsDown, DM_TRUE, DM_FALSE, 0x14u, DM_FALSE);
  YW_CHECK((DM_TRUE == bRemoteCaps) && (DM_TRUE == bCapsDown));
  yw_plat_share_caps_step(&bRemoteCaps, &bCapsDown, DM_TRUE, DM_FALSE, 0x14u, DM_FALSE);
  YW_CHECK((DM_TRUE == bRemoteCaps) && (DM_TRUE == bCapsDown));
  yw_plat_share_caps_step(&bRemoteCaps, &bCapsDown, DM_TRUE, DM_FALSE, 0x14u, DM_TRUE);
  YW_CHECK((DM_TRUE == bRemoteCaps) && (DM_FALSE == bCapsDown));
  /* 字母键 X/Y 不改变 bRemoteCaps */
  yw_plat_share_caps_step(&bRemoteCaps, &bCapsDown, DM_TRUE, DM_FALSE, 0x58u, DM_FALSE);
  yw_plat_share_caps_step(&bRemoteCaps, &bCapsDown, DM_TRUE, DM_FALSE, 0x59u, DM_TRUE);
  YW_CHECK(DM_TRUE == bRemoteCaps);
  /* 再次敲 CapsLock 翻回小写 */
  yw_plat_share_caps_step(&bRemoteCaps, &bCapsDown, DM_TRUE, DM_FALSE, 0x14u, DM_FALSE);
  yw_plat_share_caps_step(&bRemoteCaps, &bCapsDown, DM_TRUE, DM_FALSE, 0x14u, DM_TRUE);
  YW_CHECK((DM_FALSE == bRemoteCaps) && (DM_FALSE == bCapsDown));
  /* 退出接管后与本机真实 CapsLock 同步 */
  yw_plat_share_caps_step(&bRemoteCaps, &bCapsDown, DM_FALSE, DM_TRUE, 0u, DM_FALSE);
  YW_CHECK((DM_TRUE == bRemoteCaps) && (DM_FALSE == bCapsDown));

  /* 2) Mac 字母大小写解析：CAPS ^ SHIFT 精确落字且不干扰 Cmd/Ctrl/Alt 快捷键 */
  YW_CHECK((uint16)'X' == yw_plat_share_caps_letter_char(0x58u, YW_SHARE_MOD_CAPS));
  YW_CHECK((uint16)'A' == yw_plat_share_caps_letter_char(0x41u, YW_SHARE_MOD_CAPS));
  YW_CHECK((uint16)'Z' == yw_plat_share_caps_letter_char(0x5Au, YW_SHARE_MOD_CAPS));
  YW_CHECK((uint16)'x' ==
           yw_plat_share_caps_letter_char(0x58u, YW_SHARE_MOD_CAPS | YW_SHARE_MOD_SHIFT));
  YW_CHECK(0u == yw_plat_share_caps_letter_char(0x58u, YW_SHARE_MOD_SHIFT));
  YW_CHECK(0u == yw_plat_share_caps_letter_char(0x58u, 0u));
  YW_CHECK(0u == yw_plat_share_caps_letter_char(0x43u, YW_SHARE_MOD_CAPS | YW_SHARE_MOD_META));
  YW_CHECK(0u == yw_plat_share_caps_letter_char(0x43u, YW_SHARE_MOD_CAPS | YW_SHARE_MOD_CTRL));
  YW_CHECK(0u == yw_plat_share_caps_letter_char(0x41u, YW_SHARE_MOD_CAPS | YW_SHARE_MOD_ALT));
  YW_CHECK(0u == yw_plat_share_caps_letter_char(0x30u, YW_SHARE_MOD_CAPS));
  YW_CHECK(0u == yw_plat_share_caps_letter_char(0x14u, YW_SHARE_MOD_CAPS));

  /* 3) 双节点 Noise TCP 双向剪贴板文件缓存落盘、目录顶层去重、大小护栏与滚动清理 */
  {
    yw_clip_xfer_node_st stA;
    yw_clip_xfer_node_st stB;
    yw_share_net_ops_st stNoA = {yw__on_ev, yw__cx_on_app, yw__on_link, &stA};
    yw_share_net_ops_st stNoB = {yw__on_ev, yw__cx_on_app, yw__on_link, &stB};
    yw_share_net_cfg_st stCfgA = {NULL, "ClipWin", 0u, 0u, 0u, 0u, 0u};
    yw_share_net_cfg_st stCfgB = {NULL, "ClipMac", 0u, 0u, 0u, 0u, 0u};
    yw_share_xfer_cfg_st stXCfg = {.u8MsgBase = (uint8)YW_SM_CLIP_XFER_OFFER,
                                   .u32MaxItems = YW_SHARE_CLIP_XFER_MAX_FILES,
                                   .u64MaxBytes = 4096u,
                                   .bBatchSubdir = DM_TRUE,
                                   .pfOnRecvPaths = yw__cx_on_paths};
    char aSrc[320];
    char aDir[384];
    char aF1[384];
    char aF2[448];
    char aF3[448];
    char aBig[384];
    char aCacheA[320];
    char aCacheB[320];
    char aIdA[33];
    char aIdB[33];
    char aRecvF1[512];
    char aRecvF2[512];
    uint8 aH1a[32];
    uint8 aH1b[32];
    uint8 aH2a[32];
    uint8 aH2b[32];
    const char *apSend[2];
    uint32 uXid = 0u;
    dm_fs_st stStat = {0};

    memset(&stA, 0, sizeof(stA));
    memset(&stB, 0, sizeof(stB));
    (void)snprintf(aSrc, sizeof(aSrc), "%s/cx_src", pTmp);
    (void)snprintf(aDir, sizeof(aDir), "%s/folder", aSrc);
    (void)snprintf(aCacheA, sizeof(aCacheA), "%s/cx_cacheA", pTmp);
    (void)snprintf(aCacheB, sizeof(aCacheB), "%s/cx_cacheB", pTmp);
    (void)dm_fs_mkdir_p(aDir, 0755);
    (void)dm_fs_mkdir_p(aCacheA, 0755);
    (void)dm_fs_mkdir_p(aCacheB, 0755);
    (void)snprintf(aF1, sizeof(aF1), "%s/note.txt", aSrc);
    (void)snprintf(aF2, sizeof(aF2), "%s/inside1.txt", aDir);
    (void)snprintf(aF3, sizeof(aF3), "%s/inside2.txt", aDir);
    (void)snprintf(aBig, sizeof(aBig), "%s/too_big.bin", aSrc);
    yw__write_pattern(aF1, 256u, 0x51u);
    yw__write_pattern(aF2, 512u, 0x62u);
    yw__write_pattern(aF3, 128u, 0x73u);
    yw__write_pattern(aBig, 5000u, 0x84u);
    YW_CHECK(yw__hash_file(aF1, aH1a, NULL) && yw__hash_file(aF2, aH2a, NULL));

    YW_CHECK((DM_SUCCESS == yw_share_net_create(&stCfgA, &stNoA, &stA.stBase.pstNet)) &&
             (DM_SUCCESS == yw_share_net_create(&stCfgB, &stNoB, &stB.stBase.pstNet)) &&
             (DM_SUCCESS == yw_share_xfer_create_ex(stA.stBase.pstNet, aCacheA, &stXCfg,
                                                    yw__on_xev, &stA.stBase, &stA.pstClipXfer)) &&
             (DM_SUCCESS == yw_share_xfer_create_ex(stB.stBase.pstNet, aCacheB, &stXCfg,
                                                    yw__on_xev, &stB.stBase, &stB.pstClipXfer)));
    yw__pair_nodes(&stA.stBase, &stB.stBase);
    yw_share_net_self_id(stA.stBase.pstNet, aIdA);
    yw_share_net_self_id(stB.stBase.pstNet, aIdB);

    /* A -> B 发送 1 文件 + 1 目录（内含 2 文件），B 应落盘并回调 2 条顶层去重本机路径 */
    apSend[0] = aF1;
    apSend[1] = aDir;
    YW_CHECK((DM_SUCCESS ==
              yw_share_xfer_send_titled(stA.pstClipXfer, aIdB, apSend, 2u, "C:3:0:1", &uXid)) &&
             yw__wait_ge(&stB.u32ClipRecvCnt, 1u, 5000u) &&
             yw__wait_ge(&stA.stBase.u32XferDoneCnt, 1u, 5000u));
    YW_CHECK((2u == stB.u32ClipPathCnt) && (0 == strcmp(stB.acLastTitle, "C:3:0:1")) &&
             (NULL != strstr(stB.acLastPaths, "note.txt")) &&
             (NULL != strstr(stB.acLastPaths, "folder")) &&
             (NULL == strstr(stB.acLastPaths, "inside1.txt")));
    (void)snprintf(aRecvF1, sizeof(aRecvF1), "%s/b_1/note.txt", aCacheB);
    (void)snprintf(aRecvF2, sizeof(aRecvF2), "%s/b_1/folder/inside1.txt", aCacheB);
    YW_CHECK(yw__hash_file(aRecvF1, aH1b, NULL) && yw_share_verify32(aH1a, aH1b) &&
             yw__hash_file(aRecvF2, aH2b, NULL) && yw_share_verify32(aH2a, aH2b));

    /* B -> A 反向发送刚落盘的文件，验证双向打通 */
    apSend[0] = aRecvF1;
    YW_CHECK((DM_SUCCESS ==
              yw_share_xfer_send_titled(stB.pstClipXfer, aIdA, apSend, 1u, "C:3:0:1", &uXid)) &&
             yw__wait_ge(&stA.u32ClipRecvCnt, 1u, 5000u) &&
             yw__wait_ge(&stB.stBase.u32XferDoneCnt, 1u, 5000u));
    YW_CHECK((1u == stA.u32ClipPathCnt) && (NULL != strstr(stA.acLastPaths, "note.txt")));

    /* 超上限大文件（5000 > 4096）在发送前直接被 DM_RANGE 护栏拦截，不污染对端剪贴板 */
    apSend[0] = aBig;
    YW_CHECK(DM_RANGE ==
             yw_share_xfer_send_titled(stA.pstClipXfer, aIdB, apSend, 1u, "C:3:0:2", &uXid));
    YW_CHECK(1u == stB.u32ClipRecvCnt);

    /* 再连续传 2 批（b_2, b_3）验证仅保留最近 2 批，旧批次 b_1 自动清理 */
    apSend[0] = aF1;
    YW_CHECK((DM_SUCCESS ==
              yw_share_xfer_send_titled(stA.pstClipXfer, aIdB, apSend, 1u, "C:3:0:3", &uXid)) &&
             yw__wait_ge(&stB.u32ClipRecvCnt, 2u, 5000u) &&
             yw__wait_ge(&stA.stBase.u32XferDoneCnt, 2u, 5000u));
    YW_CHECK((DM_SUCCESS ==
              yw_share_xfer_send_titled(stA.pstClipXfer, aIdB, apSend, 1u, "C:3:0:4", &uXid)) &&
             yw__wait_ge(&stB.u32ClipRecvCnt, 3u, 5000u) &&
             yw__wait_ge(&stA.stBase.u32XferDoneCnt, 3u, 5000u));
    YW_CHECK(0 != dm_fs_lstat(NULL, &stStat, aRecvF1, NULL));
    dm_fs_req_cleanup(&stStat);
    (void)snprintf(aRecvF1, sizeof(aRecvF1), "%s/b_3/note.txt", aCacheB);
    YW_CHECK(0 == dm_fs_lstat(NULL, &stStat, aRecvF1, NULL));
    dm_fs_req_cleanup(&stStat);

    yw_share_xfer_destroy(stB.pstClipXfer);
    yw_share_xfer_destroy(stA.pstClipXfer);
    yw_share_net_destroy(stB.stBase.pstNet);
    yw_share_net_destroy(stA.stBase.pstNet);
    yw__drain_ms(30u);
  }
}

typedef struct yw_clip_bcast_ctx
{
  yw_clip_xfer_node_st *pstNodeA;
  char aacPeers[2][33];
  uint32 u32NextIdx;
  const char *pcFile;
  int i32ReenterRc;
  uint32 u32SendDoneCnt;
  uint32 u32SendFailCnt;
} yw_clip_bcast_ctx_st;

static void yw__cx_bcast_on_xev(const yw_share_xfer_ev_st *pE, void *pU)
{
  yw_clip_bcast_ctx_st *pC = (yw_clip_bcast_ctx_st *)pU;
  if ((NULL == pC) || (NULL == pE))
  {
    return;
  }
  if (DM_TRUE == pE->bIsSend)
  {
    if (YW_SHARE_XFER_DONE == pE->u8State)
    {
      pC->u32SendDoneCnt++;
    }
    else if (YW_SHARE_XFER_FAILED == pE->u8State)
    {
      pC->u32SendFailCnt++;
    }
    if (((uint8)YW_SHARE_XFER_ACTIVE != pE->u8State) && (pC->u32NextIdx < 2u))
    {
      const char *apSend[1];
      apSend[0] = pC->pcFile;
      pC->i32ReenterRc = yw_share_xfer_send_titled(
          pC->pstNodeA->pstClipXfer, pC->aacPeers[pC->u32NextIdx++], apSend, 1u, "C:3:0:9", NULL);
    }
  }
}

/* YW-088 R1 回归：3 节点（1 发 2 收）终态回调同步重入顺序广播 + 批量目录/抢占取消/重复 META 加固 */
static void test_share_088_clip_bcast_and_hardening(const char *pTmp)
{
  yw_clip_xfer_node_st stA;
  yw_clip_xfer_node_st stB;
  yw_clip_xfer_node_st stC;
  yw_clip_bcast_ctx_st stBcast;
  yw_share_net_ops_st stNoA = {yw__on_ev, yw__cx_on_app, yw__on_link, &stA};
  yw_share_net_ops_st stNoB = {yw__on_ev, yw__cx_on_app, yw__on_link, &stB};
  yw_share_net_ops_st stNoC = {yw__on_ev, yw__cx_on_app, yw__on_link, &stC};
  yw_share_net_cfg_st stCfgA = {NULL, "BcastA", 0u, 0u, 0u, 0u, 0u};
  yw_share_net_cfg_st stCfgB = {NULL, "BcastB", 0u, 0u, 0u, 0u, 0u};
  yw_share_net_cfg_st stCfgC = {NULL, "BcastC", 0u, 0u, 0u, 0u, 0u};
  yw_share_xfer_cfg_st stXCfgA = {.u8MsgBase = (uint8)YW_SM_CLIP_XFER_OFFER,
                                  .u32MaxItems = YW_SHARE_CLIP_XFER_MAX_FILES,
                                  .u64MaxBytes = 65536u,
                                  .bBatchSubdir = DM_TRUE,
                                  .pfOnRecvPaths = NULL};
  yw_share_xfer_cfg_st stXCfgR = {.u8MsgBase = (uint8)YW_SM_CLIP_XFER_OFFER,
                                  .u32MaxItems = YW_SHARE_CLIP_XFER_MAX_FILES,
                                  .u64MaxBytes = 65536u,
                                  .bBatchSubdir = DM_TRUE,
                                  .pfOnRecvPaths = yw__cx_on_paths};
  yw_share_xfer_t *pBadX = (yw_share_xfer_t *)(uintptr_t)0x1u;
  char aSrcDir[320];
  char aSrcFile[384];
  char aCacheA[320];
  char aCacheB[320];
  char aCacheC[320];
  char aIdB[33];
  char aIdC[33];
  char aRecvB[512];
  char aRecvC[512];
  char aBatchDir[512];
  uint8 aHSrc[32];
  uint8 aHB[32];
  uint8 aHC[32];
  uint8 aOff[32] = {0};
  uint8 aMeta1[32] = {0};
  uint8 aMeta2[32] = {0};
  const char *apSend[1];
  uint32 uXid = 0u;
  uint32 uAccBefore = 0u;

  memset(&stA, 0, sizeof(stA));
  memset(&stB, 0, sizeof(stB));
  memset(&stC, 0, sizeof(stC));
  memset(&stBcast, 0, sizeof(stBcast));
  (void)snprintf(aSrcDir, sizeof(aSrcDir), "%s/cxb_src", pTmp);
  (void)snprintf(aSrcFile, sizeof(aSrcFile), "%s/bcast.bin", aSrcDir);
  (void)snprintf(aCacheA, sizeof(aCacheA), "%s/cxb_A", pTmp);
  (void)snprintf(aCacheB, sizeof(aCacheB), "%s/cxb_B", pTmp);
  (void)snprintf(aCacheC, sizeof(aCacheC), "%s/cxb_C", pTmp);
  (void)dm_fs_mkdir_p(aSrcDir, 0755);
  (void)dm_fs_mkdir_p(aCacheA, 0755);
  (void)dm_fs_mkdir_p(aCacheB, 0755);
  (void)dm_fs_mkdir_p(aCacheC, 0755);
  yw__write_pattern(aSrcFile, 4096u, 0xA5u);
  YW_CHECK(yw__hash_file(aSrcFile, aHSrc, NULL));

  YW_CHECK((DM_SUCCESS == yw_share_net_create(&stCfgA, &stNoA, &stA.stBase.pstNet)) &&
           (DM_SUCCESS == yw_share_net_create(&stCfgB, &stNoB, &stB.stBase.pstNet)) &&
           (DM_SUCCESS == yw_share_net_create(&stCfgC, &stNoC, &stC.stBase.pstNet)));

  /* P2(a): bBatchSubdir=true 时空/NULL 目录必拒绝返回 DM_INVALID 且置输出指针 NULL */
  YW_CHECK((DM_INVALID ==
            yw_share_xfer_create_ex(stA.stBase.pstNet, NULL, &stXCfgR, yw__on_xev, &stA, &pBadX)) &&
           (NULL == pBadX));
  pBadX = (yw_share_xfer_t *)(uintptr_t)0x1u;
  YW_CHECK((DM_INVALID ==
            yw_share_xfer_create_ex(stA.stBase.pstNet, "", &stXCfgR, yw__on_xev, &stA, &pBadX)) &&
           (NULL == pBadX));

  YW_CHECK((DM_SUCCESS == yw_share_xfer_create_ex(stA.stBase.pstNet, aCacheA, &stXCfgA,
                                                  yw__cx_bcast_on_xev, &stBcast,
                                                  &stA.pstClipXfer)) &&
           (DM_SUCCESS == yw_share_xfer_create_ex(stB.stBase.pstNet, aCacheB, &stXCfgR, yw__on_xev,
                                                  &stB, &stB.pstClipXfer)) &&
           (DM_SUCCESS == yw_share_xfer_create_ex(stC.stBase.pstNet, aCacheC, &stXCfgR, yw__on_xev,
                                                  &stC, &stC.pstClipXfer)));
  yw__pair_nodes(&stA.stBase, &stB.stBase);
  yw__pair_nodes(&stA.stBase, &stC.stBase);
  yw_share_net_self_id(stB.stBase.pstNet, aIdB);
  yw_share_net_self_id(stC.stBase.pstNet, aIdC);

  /* 1) P1: A -> B 完成后在终态回调内同步触发 A -> C，绝不返回 DM_BUSY，B/C 均 BLAKE2b 落盘 */
  stBcast.pstNodeA = &stA;
  (void)snprintf(stBcast.aacPeers[0], sizeof(stBcast.aacPeers[0]), "%s", aIdB);
  (void)snprintf(stBcast.aacPeers[1], sizeof(stBcast.aacPeers[1]), "%s", aIdC);
  stBcast.u32NextIdx = 1u;
  stBcast.pcFile = aSrcFile;
  stBcast.i32ReenterRc = DM_INVALID;
  apSend[0] = aSrcFile;
  YW_CHECK((DM_SUCCESS ==
            yw_share_xfer_send_titled(stA.pstClipXfer, aIdB, apSend, 1u, "C:3:0:9", &uXid)) &&
           yw__wait_ge(&stBcast.u32SendDoneCnt, 2u, 8000u) &&
           yw__wait_ge(&stB.u32ClipRecvCnt, 1u, 5000u) &&
           yw__wait_ge(&stC.u32ClipRecvCnt, 1u, 5000u));
  YW_CHECK((DM_SUCCESS == stBcast.i32ReenterRc) && (0u == stBcast.u32SendFailCnt) &&
           (1u == stB.u32ClipRecvCnt) && (1u == stC.u32ClipRecvCnt));
  (void)snprintf(aRecvB, sizeof(aRecvB), "%s/b_1/bcast.bin", aCacheB);
  (void)snprintf(aRecvC, sizeof(aRecvC), "%s/b_1/bcast.bin", aCacheC);
  YW_CHECK(yw__hash_file(aRecvB, aHB, NULL) && yw_share_verify32(aHSrc, aHB) &&
           yw__hash_file(aRecvC, aHC, NULL) && yw_share_verify32(aHSrc, aHC));

  /* 2) P2(b): 新剪贴板 OFFER 抢占旧在途接收时须向旧发端补发 YW_SM_CLIP_XFER_CANCEL 并清残片 */
  uAccBefore = stA.u32ClipAccRxCnt;
  dm_frame_wr32(aOff, 777u);
  dm_frame_wr32(aOff + 4u, 1u);
  dm_frame_wr64(aOff + 8u, 64u);
  memcpy(aOff + 16u, "C:3:0:10", 8u);
  dm_frame_wr32(aMeta1, 777u);
  dm_frame_wr32(aMeta1 + 4u, 0u);
  dm_frame_wr64(aMeta1 + 8u, 64u);
  memcpy(aMeta1 + 16u, "stale.bin", 9u);
  YW_CHECK((DM_SUCCESS == yw_share_net_send_app(stA.stBase.pstNet, aIdB,
                                                (uint8)YW_SM_CLIP_XFER_OFFER, aOff, 24u)) &&
           yw__wait_ge(&stA.u32ClipAccRxCnt, uAccBefore + 1u, 4000u) &&
           (DM_SUCCESS == yw_share_net_send_app(stA.stBase.pstNet, aIdB,
                                                (uint8)YW_SM_CLIP_XFER_META, aMeta1, 25u)));
  yw__drain_ms(30u);
  YW_CHECK((DM_SUCCESS ==
            yw_share_xfer_send_titled(stA.pstClipXfer, aIdB, apSend, 1u, "C:3:0:11", &uXid)) &&
           yw__wait_ge(&stA.u32ClipCancelRxCnt, 1u, 4000u) && (777u == stA.u32LastCancelId) &&
           yw__wait_ge(&stB.u32ClipRecvCnt, 2u, 5000u) &&
           yw__wait_ge(&stBcast.u32SendDoneCnt, 3u, 5000u));
  (void)snprintf(aBatchDir, sizeof(aBatchDir), "%s/b_2", aCacheB);
  YW_CHECK(0u == yw__count_part_files(aBatchDir));
  (void)snprintf(aRecvB, sizeof(aRecvB), "%s/b_3/bcast.bin", aCacheB);
  YW_CHECK(yw__hash_file(aRecvB, aHB, NULL) && yw_share_verify32(aHSrc, aHB));

  /* 3) P2(b): 重复 META 到达时须先中止旧 pstRecvF 再按 DM_INVALID 失败，杜绝 fd/.yw_part_ 泄漏 */
  uAccBefore = stA.u32ClipAccRxCnt;
  dm_frame_wr32(aOff, 888u);
  dm_frame_wr32(aOff + 4u, 1u);
  dm_frame_wr64(aOff + 8u, 64u);
  memcpy(aOff + 16u, "C:3:0:12", 8u);
  dm_frame_wr32(aMeta1, 888u);
  dm_frame_wr32(aMeta1 + 4u, 0u);
  dm_frame_wr64(aMeta1 + 8u, 64u);
  memcpy(aMeta1 + 16u, "dup1.bin", 8u);
  dm_frame_wr32(aMeta2, 888u);
  dm_frame_wr32(aMeta2 + 4u, 1u);
  dm_frame_wr64(aMeta2 + 8u, 64u);
  memcpy(aMeta2 + 16u, "dup2.bin", 8u);
  YW_CHECK((DM_SUCCESS == yw_share_net_send_app(stA.stBase.pstNet, aIdB,
                                                (uint8)YW_SM_CLIP_XFER_OFFER, aOff, 24u)) &&
           yw__wait_ge(&stA.u32ClipAccRxCnt, uAccBefore + 1u, 4000u) &&
           (DM_SUCCESS == yw_share_net_send_app(stA.stBase.pstNet, aIdB,
                                                (uint8)YW_SM_CLIP_XFER_META, aMeta1, 24u)) &&
           (DM_SUCCESS == yw_share_net_send_app(stA.stBase.pstNet, aIdB,
                                                (uint8)YW_SM_CLIP_XFER_META, aMeta2, 24u)) &&
           yw__wait_ge(&stB.stBase.u32XferFailCnt, 1u, 4000u) &&
           (DM_INVALID == stB.stBase.i32XferErr) &&
           yw__wait_ge(&stA.u32ClipCancelRxCnt, 2u, 4000u) && (888u == stA.u32LastCancelId));
  (void)snprintf(aBatchDir, sizeof(aBatchDir), "%s/b_4", aCacheB);
  YW_CHECK(0u == yw__count_part_files(aBatchDir));

  yw_share_xfer_destroy(stC.pstClipXfer);
  yw_share_xfer_destroy(stB.pstClipXfer);
  yw_share_xfer_destroy(stA.pstClipXfer);
  yw_share_net_destroy(stC.stBase.pstNet);
  yw_share_net_destroy(stB.stBase.pstNet);
  yw_share_net_destroy(stA.stBase.pstNet);
  yw__drain_ms(30u);
}

static bool_t yw__test_vk_is_mod(uint32 u32Vk)
{
  return ((YW_SHARE_VK_SHIFT == u32Vk) || (YW_SHARE_VK_CONTROL == u32Vk) ||
          (YW_SHARE_VK_MENU == u32Vk) || (YW_SHARE_VK_LWIN == u32Vk) ||
          (YW_SHARE_VK_RWIN == u32Vk) || (YW_SHARE_VK_LSHIFT == u32Vk) ||
          (YW_SHARE_VK_RSHIFT == u32Vk) || (YW_SHARE_VK_LCONTROL == u32Vk) ||
          (YW_SHARE_VK_RCONTROL == u32Vk) || (YW_SHARE_VK_LMENU == u32Vk) ||
          (YW_SHARE_VK_RMENU == u32Vk))
             ? DM_TRUE
             : DM_FALSE;
}

/* YW-104-S1..S3: 跨机 Mac 8 修饰键设备位捕获、注入位图防滞后 u32Mods 污染与两遍有序释放 */
static void test_share_104_mac_mods_and_ordered_release(const char *pTmp)
{
#if defined(__APPLE__)
  /* YW-104-S1: 捕获端 8 键设备位左右重叠按下/松开精确判定（零真实 CGEventPost） */
  {
    /* L_Shift(56) + R_Shift(60) 重叠：先松 L_Shift 时通用 Shift 仍为 1，必须判 u8Up==1 */
    YW_CHECK(0u == yw_plat_share_mac_flags_is_up(56u, 0x20020002ULL));
    YW_CHECK(0u == yw_plat_share_mac_flags_is_up(60u, 0x20020006ULL));
    YW_CHECK(1u == yw_plat_share_mac_flags_is_up(56u, 0x20020004ULL));
    YW_CHECK(1u == yw_plat_share_mac_flags_is_up(60u, 0x20000000ULL));
    /* 反序先松 R_Shift 再松 L_Shift */
    YW_CHECK(1u == yw_plat_share_mac_flags_is_up(60u, 0x20020002ULL));
    YW_CHECK(1u == yw_plat_share_mac_flags_is_up(56u, 0x20000000ULL));

    /* L_Cmd(55) + R_Cmd(54) 重叠 */
    YW_CHECK(0u == yw_plat_share_mac_flags_is_up(55u, 0x20100008ULL));
    YW_CHECK(0u == yw_plat_share_mac_flags_is_up(54u, 0x20100018ULL));
    YW_CHECK(1u == yw_plat_share_mac_flags_is_up(55u, 0x20100010ULL));
    YW_CHECK(1u == yw_plat_share_mac_flags_is_up(54u, 0x20000000ULL));

    /* L_Opt(58) + R_Opt(61) 重叠 */
    YW_CHECK(0u == yw_plat_share_mac_flags_is_up(58u, 0x20080020ULL));
    YW_CHECK(0u == yw_plat_share_mac_flags_is_up(61u, 0x20080060ULL));
    YW_CHECK(1u == yw_plat_share_mac_flags_is_up(58u, 0x20080040ULL));
    YW_CHECK(1u == yw_plat_share_mac_flags_is_up(61u, 0x20000000ULL));

    /* L_Ctrl(59) + R_Ctrl(62) 重叠 */
    YW_CHECK(0u == yw_plat_share_mac_flags_is_up(59u, 0x20040001ULL));
    YW_CHECK(0u == yw_plat_share_mac_flags_is_up(62u, 0x20042001ULL));
    YW_CHECK(1u == yw_plat_share_mac_flags_is_up(59u, 0x20042000ULL));
    YW_CHECK(1u == yw_plat_share_mac_flags_is_up(62u, 0x20000000ULL));

    /* 无设备位合成事件兜底回退通用位 + CapsLock(57) */
    YW_CHECK(0u == yw_plat_share_mac_flags_is_up(55u, 0x00100000ULL));
    YW_CHECK(1u == yw_plat_share_mac_flags_is_up(55u, 0x00000000ULL));
    YW_CHECK(0u == yw_plat_share_mac_flags_is_up(57u, 0x00010000ULL));
    YW_CHECK(1u == yw_plat_share_mac_flags_is_up(57u, 0x00000000ULL));
  }

  /* YW-104-S2: 注入端 8 键位图 + 精确左右设备位 + 滞后/未登记 u32Mods 零污染防护 */
  {
    uint8 u8Mask = 0u;
    bool_t bCaps = DM_FALSE;
    yw_share_in_ev_st stEv;
    uint64 uFlags = 0u;

    /* 按 L_Cmd(0x5B) -> 通用 Cmd + 左设备位 0x00100008 */
    memset(&stEv, 0, sizeof(stEv));
    stEv.u8Kind = (uint8)YW_SHARE_IN_KEY;
    stEv.u8Up = 0u;
    stEv.u32Key = YW_SHARE_VK_LWIN;
    stEv.u32Mods = YW_SHARE_MOD_META;
    uFlags = yw_plat_share_mac_inj_step_flags(&u8Mask, &bCaps, &stEv);
    YW_CHECK((0x40u == u8Mask) && (0x00100008ULL == uFlags));

    /* 按 R_Cmd(0x5C) -> 双侧设备位 0x00100018 */
    stEv.u32Key = YW_SHARE_VK_RWIN;
    uFlags = yw_plat_share_mac_inj_step_flags(&u8Mask, &bCaps, &stEv);
    YW_CHECK((0xC0u == u8Mask) && (0x00100018ULL == uFlags));

    /* 松 L_Cmd（模拟远端 u32Mods 滞后仍带 META）-> 清 L_Cmd 仅留 R_Cmd 0x00100010 */
    stEv.u32Key = YW_SHARE_VK_LWIN;
    stEv.u8Up = 1u;
    stEv.u32Mods = YW_SHARE_MOD_META;
    uFlags = yw_plat_share_mac_inj_step_flags(&u8Mask, &bCaps, &stEv);
    YW_CHECK((0x80u == u8Mask) && (0x00100010ULL == uFlags));

    /* 松 R_Cmd（模拟远端 u32Mods 滞后仍带 META）-> 彻底归零 0 */
    stEv.u32Key = YW_SHARE_VK_RWIN;
    stEv.u8Up = 1u;
    stEv.u32Mods = YW_SHARE_MOD_META;
    uFlags = yw_plat_share_mac_inj_step_flags(&u8Mask, &bCaps, &stEv);
    YW_CHECK((0x00u == u8Mask) && (0ULL == uFlags));

    /* 左右 Shift 重叠注入与释放 */
    stEv.u8Up = 0u;
    stEv.u32Key = YW_SHARE_VK_LSHIFT;
    stEv.u32Mods = YW_SHARE_MOD_SHIFT;
    YW_CHECK(0x00020002ULL == yw_plat_share_mac_inj_step_flags(&u8Mask, &bCaps, &stEv));
    stEv.u32Key = YW_SHARE_VK_RSHIFT;
    YW_CHECK(0x00020006ULL == yw_plat_share_mac_inj_step_flags(&u8Mask, &bCaps, &stEv));
    stEv.u8Up = 1u;
    stEv.u32Key = YW_SHARE_VK_LSHIFT;
    YW_CHECK(0x00020004ULL == yw_plat_share_mac_inj_step_flags(&u8Mask, &bCaps, &stEv));
    stEv.u32Key = YW_SHARE_VK_RSHIFT;
    YW_CHECK((0ULL == yw_plat_share_mac_inj_step_flags(&u8Mask, &bCaps, &stEv)) && (0u == u8Mask));

    /* 未登记的裸 u32Mods 随普通键/鼠标 MOVE/BTN/WHEEL 到达 -> 严禁写入 flags 污染 HIDSystemState */
    memset(&stEv, 0, sizeof(stEv));
    stEv.u8Kind = (uint8)YW_SHARE_IN_KEY;
    stEv.u32Key = 0x56u;
    stEv.u32Mods = YW_SHARE_MOD_META | YW_SHARE_MOD_SHIFT | YW_SHARE_MOD_CTRL | YW_SHARE_MOD_ALT;
    YW_CHECK((0ULL == yw_plat_share_mac_inj_step_flags(&u8Mask, &bCaps, &stEv)) && (0u == u8Mask));
    stEv.u8Kind = (uint8)YW_SHARE_IN_MOVE;
    YW_CHECK(0ULL == yw_plat_share_mac_inj_step_flags(&u8Mask, &bCaps, &stEv));
    stEv.u8Kind = (uint8)YW_SHARE_IN_BTN;
    YW_CHECK(0ULL == yw_plat_share_mac_inj_step_flags(&u8Mask, &bCaps, &stEv));
    stEv.u8Kind = (uint8)YW_SHARE_IN_WHEEL;
    YW_CHECK(0ULL == yw_plat_share_mac_inj_step_flags(&u8Mask, &bCaps, &stEv));

    /* 已登记 L_Cmd 后按普通键 V 精准带 0x00100008；CapsLock 仅置 AlphaShift */
    memset(&stEv, 0, sizeof(stEv));
    stEv.u8Kind = (uint8)YW_SHARE_IN_KEY;
    stEv.u32Key = YW_SHARE_VK_LWIN;
    stEv.u32Mods = YW_SHARE_MOD_META;
    YW_CHECK(0x00100008ULL == yw_plat_share_mac_inj_step_flags(&u8Mask, &bCaps, &stEv));
    stEv.u32Key = 0x56u;
    stEv.u32Mods = 0u;
    YW_CHECK(0x00100008ULL == yw_plat_share_mac_inj_step_flags(&u8Mask, &bCaps, &stEv));
    stEv.u32Mods = YW_SHARE_MOD_CAPS;
    YW_CHECK(0x00110008ULL == yw_plat_share_mac_inj_step_flags(&u8Mask, &bCaps, &stEv));
    stEv.u32Key = YW_SHARE_VK_LWIN;
    stEv.u8Up = 1u;
    stEv.u32Mods = 0u;
    YW_CHECK((0ULL == yw_plat_share_mac_inj_step_flags(&u8Mask, &bCaps, &stEv)) && (0u == u8Mask));
  }
#endif

  /* YW-104-S3: 混杂按下普通键与修饰键后断连/请回，两遍释放严格先普通键后修饰键且平台位图归零 */
  {
    yw_share_ctrl_t *pRecv = NULL;
    yw_share_ctrl_act_st stAct;
    yw_share_in_ev_st stEv;
    uint32 auOrd[YW_SHARE_KEY_TRACK_MAX];
    uint32 uOrdCnt = 0u;
    uint32 uI = 0u;
    bool_t bSeenMod = DM_FALSE;
    char aStg[320];

    (void)snprintf(aStg, sizeof(aStg), "%s/yw104_s3", pTmp);
    YW_CHECK(DM_SUCCESS == yw_share_ctrl_create(aStg, NULL, &pRecv));
    yw_share_ctrl_set_perms(pRecv, DM_TRUE, DM_FALSE);
    yw_share_ctrl_on_remote_enter(pRecv, "peer_mac", 400, 400);

    /* 交替按下修饰键与普通键，并松开 'A' 触发尾元素 swap 使修饰键排在普通键前 */
    (void)yw_share_ctrl_track_remote_key(pRecv, YW_SHARE_VK_LWIN, 0u, YW_SHARE_MOD_META);
    (void)yw_share_ctrl_track_remote_key(pRecv, 0x41u, 0u, YW_SHARE_MOD_META);
    (void)yw_share_ctrl_track_remote_key(pRecv, YW_SHARE_VK_LSHIFT, 0u,
                                         YW_SHARE_MOD_META | YW_SHARE_MOD_SHIFT);
    (void)yw_share_ctrl_track_remote_key(pRecv, 0x43u, 0u, YW_SHARE_MOD_META | YW_SHARE_MOD_SHIFT);
    (void)yw_share_ctrl_track_remote_key(
        pRecv, YW_SHARE_VK_RCONTROL, 0u,
        YW_SHARE_MOD_META | YW_SHARE_MOD_SHIFT | YW_SHARE_MOD_CTRL);
    (void)yw_share_ctrl_track_remote_key(
        pRecv, 0x56u, 0u, YW_SHARE_MOD_META | YW_SHARE_MOD_SHIFT | YW_SHARE_MOD_CTRL);
    (void)yw_share_ctrl_track_remote_key(
        pRecv, 0x41u, 1u, YW_SHARE_MOD_META | YW_SHARE_MOD_SHIFT | YW_SHARE_MOD_CTRL);

    /* 断连强制回本地，拿到无序释放列表并走生产同源两遍排序 */
    yw_share_ctrl_force_local(pRecv, &stAct);
    YW_CHECK(5u == stAct.u32ReleaseCnt);
    uOrdCnt = yw_plat_share_order_release_keys(stAct.au32ReleaseKeys, stAct.u32ReleaseCnt, auOrd,
                                               YW_SHARE_KEY_TRACK_MAX);
    YW_CHECK(5u == uOrdCnt);
    for (uI = 0u; uI < uOrdCnt; uI++)
    {
      bool_t bMod = yw__test_vk_is_mod(auOrd[uI]);
      if (DM_TRUE == bMod)
      {
        bSeenMod = DM_TRUE;
      }
      else
      {
        YW_CHECK(DM_FALSE == bSeenMod);
      }
    }
    YW_CHECK((DM_FALSE == yw__test_vk_is_mod(auOrd[0])) &&
             (DM_FALSE == yw__test_vk_is_mod(auOrd[1])) &&
             (DM_TRUE == yw__test_vk_is_mod(auOrd[2])) &&
             (DM_TRUE == yw__test_vk_is_mod(auOrd[3])) &&
             (DM_TRUE == yw__test_vk_is_mod(auOrd[4])));

#if defined(__APPLE__)
    {
      /* 将两遍有序释放喂入 Mac 注入状态机：普通键抬起期间修饰键保持、全部抬完后位图与 flags 归零 */
      uint8 u8Mask = 0u;
      bool_t bCaps = DM_FALSE;
      uint64 uLastFlags = 0u;
      memset(&stEv, 0, sizeof(stEv));
      stEv.u8Kind = (uint8)YW_SHARE_IN_KEY;
      stEv.u8Up = 0u;
      stEv.u32Key = YW_SHARE_VK_LWIN;
      (void)yw_plat_share_mac_inj_step_flags(&u8Mask, &bCaps, &stEv);
      stEv.u32Key = YW_SHARE_VK_LSHIFT;
      (void)yw_plat_share_mac_inj_step_flags(&u8Mask, &bCaps, &stEv);
      stEv.u32Key = YW_SHARE_VK_RCONTROL;
      (void)yw_plat_share_mac_inj_step_flags(&u8Mask, &bCaps, &stEv);
      YW_CHECK(0x46u == u8Mask);
      for (uI = 0u; uI < uOrdCnt; uI++)
      {
        memset(&stEv, 0, sizeof(stEv));
        stEv.u8Kind = (uint8)YW_SHARE_IN_KEY;
        stEv.u8Up = 1u;
        stEv.u32Key = auOrd[uI];
        uLastFlags = yw_plat_share_mac_inj_step_flags(&u8Mask, &bCaps, &stEv);
        if (uI < 2u)
        {
          YW_CHECK(0x46u == u8Mask);
        }
      }
      YW_CHECK((0u == u8Mask) && (0ULL == uLastFlags));
      yw_plat_share_input_release_mods();
      YW_CHECK(0u == yw_plat_share_mac_inj_mod_mask());
    }
#endif

    /* 请回（移动 > 12px）场景同样保持先普通键后修饰键 */
    yw_share_ctrl_on_remote_enter(pRecv, "peer_mac", 400, 400);
    (void)yw_share_ctrl_track_remote_key(pRecv, YW_SHARE_VK_LMENU, 0u, YW_SHARE_MOD_ALT);
    (void)yw_share_ctrl_track_remote_key(pRecv, 0x5Au, 0u, YW_SHARE_MOD_ALT);
    (void)yw_share_ctrl_track_remote_key(pRecv, YW_SHARE_VK_RWIN, 0u,
                                         YW_SHARE_MOD_ALT | YW_SHARE_MOD_META);
    memset(&stEv, 0, sizeof(stEv));
    stEv.u8Kind = (uint8)YW_SHARE_IN_MOVE;
    stEv.i32X = 430;
    stEv.i32Y = 400;
    YW_CHECK((!yw_share_ctrl_on_local(pRecv, &stEv, &stAct)) && stAct.bSendTakeBack &&
             (3u == stAct.u32ReleaseCnt));
    uOrdCnt = yw_plat_share_order_release_keys(stAct.au32ReleaseKeys, stAct.u32ReleaseCnt, auOrd,
                                               YW_SHARE_KEY_TRACK_MAX);
    YW_CHECK((3u == uOrdCnt) && (0x5Au == auOrd[0]) && (DM_TRUE == yw__test_vk_is_mod(auOrd[1])) &&
             (DM_TRUE == yw__test_vk_is_mod(auOrd[2])));
    yw_share_ctrl_destroy(pRecv);
  }
}

int main(int argc, char **argv)
{
  char aTmp[256];
  (void)(snprintf(aTmp, sizeof(aTmp), "%s", (argc > 2) ? argv[2] : "/tmp/yw_share_test"),
         dm_fs_rm_rf(aTmp), dm_fs_mkdir_p(aTmp, 0755));
  dm_mem_tag_name(YW_MEM_TAG_SHARE, "yw.share");
  test_crypto_weak_key_reject();
  test_crypto_noise(), test_join_lock_renew_forget(aTmp), test_xfer_file_dir_traversal_cancel(aTmp),
      test_ctrl_edge_esc_takeback_clip(aTmp), test_ctrl_clip_wire_e2e(aTmp),
      test_share_477_auto_reconnect(aTmp), test_share_058_cross_os_and_antistuck(aTmp),
      test_share_059_win_abs_coord_and_cursor_state(), test_share_060_mid_and_xbuttons(aTmp),
      test_share_061_highres_dual_axis_wheel(), test_share_062_ext_scan_and_unknown_key(aTmp),
      test_share_083_ask_timeout_and_local_ip(aTmp), test_share_088_caps_and_clip_file_xfer(aTmp),
      test_share_088_clip_bcast_and_hardening(aTmp),
      test_share_104_mac_mods_and_ordered_release(aTmp);
#if !defined(_WIN32)
  if ((argc > 1) && argv[1] && argv[1][0])
  {
    test_daemon_idle_rss(argv[1], aTmp);
    test_two_share_daemons_clip_e2e(argv[1], aTmp);
  }
#endif
  (void)dm_fs_rm_rf(aTmp);
  (void)fprintf(stdout, "test_share_loopback: %d passed, %d failed\n", g_iPass, g_iFail);
  return (0 == g_iFail) ? 0 : 1;
}
