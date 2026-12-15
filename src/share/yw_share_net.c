/**
 ******************************************************************************
 * @file    yw_share_net.c
 * @brief   互联线协议、群组拓扑、Noise 加密 TCP 组网与 16 槽 UDP 发现实现（零 OS 宏）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#define DM_LOG_MOD "yiwei.share.net"
#include "yw_share_net.h"
#include "../plat/yw_plat_rand.h"
#include "../plat/yw_plat_share_input.h"
#include "../proto/yw_err.h"
#include "../proto/yw_ipc_proto.h"
#include <dm.h>
#include <dm/frame.h>
#include <dm/fs_util.h>
#include <dm/log.h>
#include <dm/mem.h>
#include <stdio.h>
#include <string.h>

#define YW__MS() (dm_hrtime() / 1000000ULL)
#define YW__MAGIC 0x32535759u
#define YW__CPY(d, s) (void)snprintf((d), sizeof(d), "%s", (s))
#define YW__F_HS1 1u
#define YW__F_HS2 2u
#define YW__F_HS3 3u
#define YW__F_VER 4u
#define YW__F_ENC 0x80u
#define YW__I_AUTH 0x10u
#define YW__I_JREQ 0x11u
#define YW__I_JCHAL 0x12u
#define YW__I_JPRF 0x13u
#define YW__I_JRES 0x14u
#define YW__I_AOK 0x15u
#define YW__I_PING 0x17u
#define YW__I_PONG 0x18u
#define YW__I_SYNC 0x19u
#define YW__S_HS 1u
#define YW__S_AUTH 2u
#define YW__S_ASK 3u
#define YW__S_RDY 4u
#define YW__RECONN_COOLDOWN_MS 4000u

typedef struct yw__sig
{
  uint8 u8Ok, u8Why, u8Os, au8Port[2], au8Key[32];
  char acCode[YW_SHARE_CODE_BUF], acName[YW_SHARE_NAME_MAX + 1u];
} yw__sig_st;
typedef struct yw__bcn
{
  char acMag[4], acId[32];
  uint8 au8Ver[4], au8Port[2], u8Os;
  char acName[YW_SHARE_NAME_MAX + 1u];
} yw__bcn_st;
typedef struct yw__store
{
  uint32 u32Magic, u32MCnt;
  uint8 au8Seed[32], au8Sec[32];
  char acCode[YW_SHARE_CODE_BUF];
  yw_share_member_info_st astM[YW_SHARE_MEMBER_MAX];
} yw__store_st;
typedef struct yw__conn
{
  yw_share_net_t *pstNet;
  dm_tcp_st stTcp;
  dm_connect_st stCReq;
  yw_share_noise_t *pstNoise;
  uint8 u8St, au8Salt[YW_SHARE_SALT_LEN], *pu8Rx;
  bool_t bOut, bClose, bChalSent, bPrfSent;
  char acJoin[YW_SHARE_CODE_BUF];
  yw_share_member_info_st stP;
  uint64 u64StMs, u64TxMs;
  size_t uRxL, uRxC;
} yw__conn_st;
struct yw_share_net
{
  yw__store_st stS;
  char acStore[512], acName[YW_SHARE_NAME_MAX + 1u], acId[33];
  uint8 au8Sk[32], au8Pk[32], u8Os;
  uint16 u16Tcp, u16Udp;
  uint32 u32Ver, u32LockMs, u32AskMs, u32Wrong, u32Ticks;
  uint64 u64LockTil, au64DMs[YW_SHARE_DISCOVER_MAX];
  uint64 au64ReconnMs[YW_SHARE_MEMBER_MAX];
  yw_share_net_ops_st stOps;
  dm_handle_st *apH[3];
  yw__conn_st *apC[YW_SHARE_CONN_MAX];
  yw_share_member_info_st astD[YW_SHARE_DISCOVER_MAX];
  bool_t bDead;
};
static bool_t yw__ch_is_alpha(char c)
{
  return ((c >= 'a') && (c <= 'z')) ? DM_TRUE : DM_FALSE;
}
static bool_t yw__ch_is_alnum(char c)
{
  return (((c >= 'a') && (c <= 'z')) || ((c >= '0') && (c <= '9'))) ? DM_TRUE : DM_FALSE;
}
static bool_t yw__match_prefix_bound(const char *pLow, const char *pPfx)
{
  size_t uLen = strlen(pPfx);
  if (0 != strncmp(pLow, pPfx, uLen))
  {
    return DM_FALSE;
  }
  return (('\0' == pLow[uLen]) || (DM_FALSE == yw__ch_is_alpha(pLow[uLen]))) ? DM_TRUE : DM_FALSE;
}
static bool_t yw__match_word_bound(const char *pLow, const char *pTok)
{
  size_t uLen = strlen(pTok);
  const char *p = pLow;
  while (NULL != (p = strstr(p, pTok)))
  {
    bool_t bLeftOk = ((p == pLow) || (DM_FALSE == yw__ch_is_alnum(p[-1]))) ? DM_TRUE : DM_FALSE;
    bool_t bRightOk =
        (('\0' == p[uLen]) || (DM_FALSE == yw__ch_is_alpha(p[uLen]))) ? DM_TRUE : DM_FALSE;
    if ((DM_TRUE == bLeftOk) && (DM_TRUE == bRightOk))
    {
      return DM_TRUE;
    }
    p++;
  }
  return DM_FALSE;
}
static bool_t yw__ifname_is_virt(const char *pName)
{
  static const char *const s_apSub[] = {"clash",  "mihomo",  "tailscale", "vethernet",
                                        "docker", "virbr",   "vmnet",     "vbox",
                                        "bridge", "hamachi", "wireguard", "zerotier"};
  static const char *const s_apPfx[] = {"lo", "utun", "awdl", "llw", "anpi"};
  static const char *const s_apTok[] = {"wg", "zt", "tun", "tap", "wsl"};
  char aLow[64];
  size_t k = 0u;
  size_t uI = 0u;
  if (NULL == pName)
  {
    return DM_FALSE;
  }
  for (k = 0u; pName[k] && (k < (sizeof(aLow) - 1u)); k++)
  {
    uint8 uC = (uint8)pName[k];
    if ((uC >= (uint8)'A') && (uC <= (uint8)'Z'))
    {
      uC = (uint8)(uC + 32u);
    }
    aLow[k] = (char)uC;
  }
  aLow[k] = '\0';
  if (0 == strncmp(aLow, "br-", 3u))
  {
    return DM_TRUE;
  }
  for (uI = 0u; uI < (sizeof(s_apSub) / sizeof(s_apSub[0])); uI++)
  {
    if (NULL != strstr(aLow, s_apSub[uI]))
    {
      return DM_TRUE;
    }
  }
  for (uI = 0u; uI < (sizeof(s_apPfx) / sizeof(s_apPfx[0])); uI++)
  {
    if (DM_TRUE == yw__match_prefix_bound(aLow, s_apPfx[uI]))
    {
      return DM_TRUE;
    }
  }
  for (uI = 0u; uI < (sizeof(s_apTok) / sizeof(s_apTok[0])); uI++)
  {
    if (DM_TRUE == yw__match_word_bound(aLow, s_apTok[uI]))
    {
      return DM_TRUE;
    }
  }
  return DM_FALSE;
}
static void yw__cname(char *d, size_t cap, const char *s, size_t len)
{
  size_t o = 0u;
  size_t i = 0u;
  for (i = 0u; (i < len) && s && s[i] && ((o + 1u) < cap); i++)
  {
    uint8 c = (uint8)s[i];
    d[o] = (char)c;
    o += ((c >= 0x20u) && (0x7fu != c) && ('"' != (char)c) && ('\\' != (char)c)) ? 1u : 0u;
  }
  d[o] = '\0';
}
static void yw__emit(yw_share_net_t *pN, uint8 uK, const yw_share_member_info_st *pM, uint8 uWhy,
                     uint32 uPV)
{
  if (pN && pN->stOps.pfOnEvent && (!pN->bDead))
  {
    yw_share_ev_st e = {.u8Kind = uK, .u8Why = uWhy, .u32SelfVer = pN->u32Ver, .u32PeerVer = uPV};
    YW__CPY(e.acCode, pN->stS.acCode);
    if (pM)
    {
      e.u8Os = pM->u8Os, e.u16Port = pM->u16Port;
      YW__CPY(e.acPeerId, pM->acId), YW__CPY(e.acName, pM->acName), YW__CPY(e.acIp, pM->acIp);
    }
    pN->stOps.pfOnEvent(&e, pN->stOps.pvUser);
  }
}
static int yw__mfind(const yw_share_net_t *pN, const char *pId)
{
  uint32 i = 0u;
  for (i = 0u; pN && pId && (i < pN->stS.u32MCnt); i++)
  {
    if (0 == strcmp(pN->stS.astM[i].acId, pId))
    {
      return (int)i;
    }
  }
  return -1;
}
static bool_t yw__topo(const yw_share_net_t *pN, int idx, int32 gx, int32 gy)
{
  int32 aQ[YW_SHARE_MEMBER_MAX + 1u][2] = {{0, 0}};
  bool_t bOk = ((0 != gx) || (0 != gy)) ? DM_TRUE : DM_FALSE;
  uint32 uV = 1u;
  uint32 h = 0u;
  uint32 t = 1u;
  uint32 i = 0u;
  for (i = 0u; bOk && (i < pN->stS.u32MCnt); i++)
  {
    bOk = (((int)i == idx) || (pN->stS.astM[i].i32Gx != gx) || (pN->stS.astM[i].i32Gy != gy));
  }
  while (bOk && (h < t))
  {
    int32 cx = aQ[h][0];
    int32 cy = aQ[h++][1];
    for (i = 0u; i < pN->stS.u32MCnt; i++)
    {
      int32 mx = ((int)i == idx) ? gx : pN->stS.astM[i].i32Gx;
      int32 my = ((int)i == idx) ? gy : pN->stS.astM[i].i32Gy;
      int32 d = ((mx > cx) ? (mx - cx) : (cx - mx)) + ((my > cy) ? (my - cy) : (cy - my));
      (void)(((0u == (uV & (1u << (i + 1u)))) && (1 == d))
                 ? (uV |= (1u << (i + 1u)), aQ[t][0] = mx, aQ[t++][1] = my)
                 : 0);
    }
  }
  return (bOk && (t == (pN->stS.u32MCnt + 1u))) ? DM_TRUE : DM_FALSE;
}
static void yw__wr_cb(dm_write_st *pR, int iS)
{
  (void)iS;
  dm_free_tag(pR);
}
static void yw__usend_cb(dm_udp_send_st *pR, int iS)
{
  (void)iS;
  dm_free_tag(pR);
}
static void yw__hfree(dm_handle_st *pH)
{
  dm_free_tag(pH);
}
static void yw__cfree(dm_handle_st *pH)
{
  yw__conn_st *pC = (yw__conn_st *)dm_handle_get_data(pH);
  yw_share_noise_destroy(pC ? pC->pstNoise : NULL), dm_free_tag(pC ? pC->pu8Rx : NULL),
      dm_free_tag(pC);
}
static int yw__send(yw__conn_st *pC, uint8 uT, const void *pP, uint32 uL, bool_t bEnc)
{
  uint32 uPay = bEnc ? (uL + 17u) : uL;
  dm_write_st *pW = (pC && (!pC->bClose) && (uPay <= YW_SHARE_FRAME_MAX) &&
                     ((!bEnc) || yw_share_noise_ready(pC->pstNoise)))
                        ? (dm_write_st *)dm_malloc_tag(sizeof(*pW) + 5u + uPay, YW_MEM_TAG_SHARE)
                        : NULL;
  uint8 *pB = pW ? (uint8 *)(pW + 1) : NULL;
  dm_buf_st stB = dm_buf_init((char *)pB, uPay + 5u);
  int rc = DM_SUCCESS;
  if (!pW)
  {
    return DM_INVALID;
  }
  dm_frame_wr32(pB, uPay + 1u);
  pB[4] = bEnc ? (uint8)YW__F_ENC : uT;
  (void)((uL && pP) ? memcpy(pB + (bEnc ? 6u : 5u), pP, uL) : NULL);
  if (bEnc)
  {
    pB[5] = uT;
    rc = yw_share_noise_encrypt(pC->pstNoise, pB + 5u, uL + 1u, pB + 5u, uPay);
  }
  if ((DM_SUCCESS != rc) || (0 != dm_write(pW, (dm_stream_st *)&pC->stTcp, &stB, 1u, yw__wr_cb)))
  {
    dm_free_tag(pW);
    return DM_IO;
  }
  pC->u64TxMs = YW__MS();
  return DM_SUCCESS;
}
static int yw__sig(yw__conn_st *pC, uint8 uT, const yw__sig_st *pS)
{
  return yw__send(pC, uT, pS, (uint32)sizeof(*pS), DM_TRUE);
}
static void yw__cclose(yw__conn_st *pC)
{
  yw_share_net_t *pN = pC ? pC->pstNet : NULL;
  uint32 i = 0u;
  if (pC && (!pC->bClose))
  {
    pC->bClose = DM_TRUE;
    pC->pstNet = NULL;
    for (i = 0u; pN && (i < YW_SHARE_CONN_MAX); i++)
    {
      pN->apC[i] = (pN->apC[i] == pC) ? NULL : pN->apC[i];
    }
    if (pN && (YW__S_RDY == pC->u8St))
    {
      int idx = yw__mfind(pN, pC->stP.acId);
      if (idx >= 0)
      {
        pN->stS.astM[idx].bOnline = DM_FALSE;
        pN->au64ReconnMs[idx] = 0u;
      }
      yw__emit(pN, (uint8)YW_SHARE_EV_DISC, &pC->stP, 0u, 0u);
      (void)((pN->stOps.pfOnPeerLink && (!pN->bDead))
                 ? (pN->stOps.pfOnPeerLink(pC->stP.acId, DM_FALSE, pN->stOps.pvUser), 0)
                 : 0);
    }
    (void)((pN && (!pC->bOut) && (YW__S_ASK == pC->u8St))
               ? (yw__emit(pN, (uint8)YW_SHARE_EV_ASK_CANCEL, &pC->stP, 0u, 0u), 0)
               : 0);
    (void)((!dm_is_closing((dm_handle_st *)&pC->stTcp))
               ? (dm_close((dm_handle_st *)&pC->stTcp, yw__cfree), 0)
               : 0);
  }
}
static yw__conn_st *yw__cfind(const yw_share_net_t *pN, const char *pId, uint8 uS)
{
  uint32 i = 0u;
  for (i = 0u; pN && pId && (i < YW_SHARE_CONN_MAX); i++)
  {
    yw__conn_st *c = pN->apC[i];
    if (c && (!c->bClose) && (uS == c->u8St) && ((YW__S_ASK != uS) || (!c->bOut)) &&
        (0 == strcmp(c->stP.acId, pId)))
    {
      return c;
    }
  }
  return NULL;
}
static void yw__save_sync(yw_share_net_t *pN, bool_t bBcast, bool_t bSec)
{
  yw__sig_st st = {.u8Ok = bSec ? 1u : 0u};
  uint32 i = 0u;
  pN->stS.u32Magic = YW__MAGIC;
  (void)(pN->acStore[0] ? dm_fs_write_atomic(pN->acStore, &pN->stS, sizeof(pN->stS), 0600) : 0);
  memcpy(st.au8Key, pN->stS.au8Sec, 32u);
  YW__CPY(st.acCode, pN->stS.acCode);
  for (i = 0u; bBcast && (i < YW_SHARE_CONN_MAX); i++)
  {
    (void)((pN->apC[i] && (YW__S_RDY == pN->apC[i]->u8St)) ? yw__sig(pN->apC[i], YW__I_SYNC, &st)
                                                           : 0);
  }
  yw_share_wipe(&st, sizeof(st));
}
static void yw__cclose_id(yw_share_net_t *pN, const char *pId, const yw__conn_st *pKeep)
{
  uint32 i = 0u;
  for (i = 0u; pN && pId && (i < YW_SHARE_CONN_MAX); i++)
  {
    (void)((pN->apC[i] && (pN->apC[i] != pKeep) && (0 == strcmp(pN->apC[i]->stP.acId, pId)))
               ? (yw__cclose(pN->apC[i]), 0)
               : 0);
  }
}
static void yw__ready(yw__conn_st *pC)
{
  static const int32 s_d[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
  yw_share_net_t *pN = pC ? pC->pstNet : NULL;
  int idx = pN ? yw__mfind(pN, pC->stP.acId) : -1;
  yw_share_member_info_st *m = (pN && (idx >= 0)) ? &pN->stS.astM[idx] : NULL;
  if (!pN)
  {
    return;
  }
  yw__cclose_id(pN, pC->stP.acId, pC);
  if ((idx < 0) && (pN->stS.u32MCnt < YW_SHARE_MEMBER_MAX))
  {
    uint32 k = 0u;
    idx = (int)pN->stS.u32MCnt++, m = &pN->stS.astM[idx];
    memset(m, 0, sizeof(*m)), YW__CPY(m->acId, pC->stP.acId);
    for (k = 0u; (k < 64u) && (!m->i32Gx) && (!m->i32Gy); k++)
    {
      int32 gx = s_d[k & 3u][0] * (int32)((k >> 2u) + 1u);
      int32 gy = s_d[k & 3u][1] * (int32)((k >> 2u) + 1u);
      (void)(yw__topo(pN, idx, gx, gy) ? (m->i32Gx = gx, m->i32Gy = gy) : 0);
    }
  }
  if (m)
  {
    yw__cname(m->acName, sizeof(m->acName), pC->stP.acName[0] ? pC->stP.acName : m->acName,
              YW_SHARE_NAME_MAX);
    YW__CPY(m->acIp, pC->stP.acIp[0] ? pC->stP.acIp : m->acIp);
    m->u16Port = pC->stP.u16Port ? pC->stP.u16Port : m->u16Port;
    m->u8Os = pC->stP.u8Os ? pC->stP.u8Os : m->u8Os, m->bOnline = DM_TRUE;
  }
  pC->u8St = YW__S_RDY;
  yw__save_sync(pN, DM_FALSE, DM_FALSE);
  yw__emit(pN, (uint8)YW_SHARE_EV_CONN, &pC->stP, 0u, 0u);
  (void)(pN->stOps.pfOnPeerLink
             ? (pN->stOps.pfOnPeerLink(pC->stP.acId, DM_TRUE, pN->stOps.pvUser), 0)
             : 0);
}
static void yw__on_inner(yw__conn_st *pC, uint8 uT, const uint8 *pB, uint32 uL)
{
  yw_share_net_t *pN = pC->pstNet;
  yw__sig_st st = {.u8Why = (uint8)YW_SHARE_JOIN_WHY_DENIED};
  yw__sig_st stIn;
  const yw__sig_st *pS = NULL;
  uint8 aPk[32];
  uint8 aH[32];
  uint8 aT[32];
  if (sizeof(stIn) == uL)
  {
    memcpy(&stIn, pB, sizeof(stIn));
    pS = &stIn;
  }
  if (YW__S_RDY == pC->u8St)
  {
    if ((YW__I_SYNC == uT) && pS)
    {
      (void)(pS->u8Ok ? memcpy(pN->stS.au8Sec, pS->au8Key, 32u) : NULL);
      YW__CPY(pN->stS.acCode, pS->acCode);
      yw__save_sync(pN, DM_FALSE, DM_FALSE);
      yw__emit(pN, (uint8)YW_SHARE_EV_GROUP, &pC->stP, 0u, 0u);
    }
    (void)((YW__I_PING == uT)
               ? yw__send(pC, YW__I_PONG, NULL, 0u, DM_TRUE)
               : (((uT >= 0x20u) && pN->stOps.pfOnAppMsg)
                      ? (pN->stOps.pfOnAppMsg(pC->stP.acId, uT, pB, uL, pN->stOps.pvUser), 0)
                      : 0));
    return;
  }
  if ((YW__I_AOK == uT) || (!pS) ||
      ((YW__S_AUTH != pC->u8St) &&
       (!((YW__S_ASK == pC->u8St) && pC->bOut && (YW__I_JRES == uT)))))
  {
    ((YW__I_AOK == uT) && pC->bOut && (!pC->acJoin[0]) && (YW__S_AUTH == pC->u8St))
        ? yw__ready(pC)
        : yw__cclose(pC);
    return;
  }
  (void)yw_share_noise_remote(pC->pstNoise, aPk, aH);
  if (((!pC->bOut) && ((YW__I_AUTH == uT) || (YW__I_JREQ == uT))) ||
      (pC->bOut && (YW__I_JRES == uT) && pS->u8Ok))
  {
    pC->stP.u8Os = pS->u8Os;
    pC->stP.u16Port = (uint16)dm_frame_rd16(pS->au8Port);
    yw__cname(pC->stP.acName, sizeof(pC->stP.acName), pS->acName, YW_SHARE_NAME_MAX);
  }
  if ((YW__I_AUTH == uT) && (!pC->bOut) && (yw__mfind(pN, pC->stP.acId) >= 0) &&
      (yw_share_member_tag(pN->stS.au8Sec, aH, aT), yw_share_verify32(aT, pS->au8Key)))
  {
    (void)yw__send(pC, YW__I_AOK, NULL, 0u, DM_TRUE);
    yw__ready(pC);
  }
  else if ((YW__I_JREQ == uT) && (!pC->bOut) && (!pC->bChalSent) && (YW__MS() >= pN->u64LockTil))
  {
    pC->bChalSent = DM_TRUE, (void)yw_plat_rand_bytes(pC->au8Salt, YW_SHARE_SALT_LEN);
    memcpy(st.au8Key, pC->au8Salt, YW_SHARE_SALT_LEN), (void)yw__sig(pC, YW__I_JCHAL, &st);
  }
  else if ((YW__I_JCHAL == uT) && pC->bOut && pC->acJoin[0] && (!pC->bPrfSent) &&
           (DM_SUCCESS == yw_share_join_proof(pC->acJoin, pS->au8Key, aH, aPk, st.au8Key)))
  {
    pC->bPrfSent = DM_TRUE;
    pC->u8St = YW__S_ASK;
    pC->u64StMs = YW__MS();
    (void)yw__sig(pC, YW__I_JPRF, &st);
  }
  else if ((YW__I_JRES == uT) && pC->bOut && pC->acJoin[0] && pC->bPrfSent && pS->u8Ok)
  {
    memcpy(pN->stS.au8Sec, pS->au8Key, 32u), YW__CPY(pN->stS.acCode, pS->acCode);
    yw__ready(pC), yw__emit(pN, (uint8)YW_SHARE_EV_GROUP, &pC->stP, 0u, 0u);
  }
  else if ((YW__I_JPRF == uT) && (!pC->bOut) && pC->bChalSent && (YW__MS() >= pN->u64LockTil))
  {
    pC->bChalSent = DM_FALSE;
    if ((DM_SUCCESS == yw_share_join_proof(pN->stS.acCode, pC->au8Salt, aH, pN->au8Pk, aT)) &&
        yw_share_verify32(aT, pS->au8Key))
    {
      pN->u32Wrong = 0u, pC->u8St = YW__S_ASK, pC->u64StMs = YW__MS();
      yw__emit(pN, (uint8)YW_SHARE_EV_ASK, &pC->stP, 0u, 0u);
    }
    else
    {
      st.u8Why = (++pN->u32Wrong >= 5u) ? (pN->u64LockTil = YW__MS() + pN->u32LockMs,
                                           pN->u32Wrong = 0u, (uint8)YW_SHARE_JOIN_WHY_LOCKED)
                                        : (uint8)YW_SHARE_JOIN_WHY_BAD_CODE;
      (void)yw__sig(pC, YW__I_JRES, &st);
      yw__cclose(pC);
    }
  }
  else
  {
    if ((YW__I_JRES == uT) && pC->bOut && (!pS->u8Ok))
    {
      yw__emit(pN, (uint8)YW_SHARE_EV_JOIN_FAIL, &pC->stP, pS->u8Why, 0u);
    }
    else if ((!pC->bOut) && ((YW__I_AUTH == uT) || ((YW__I_JREQ == uT) && (!pC->bChalSent))))
    {
      st.u8Why = (YW__I_JREQ == uT) ? (uint8)YW_SHARE_JOIN_WHY_LOCKED : st.u8Why;
      (void)yw__sig(pC, YW__I_JRES, &st);
    }
    yw__cclose(pC);
  }
}
static void yw__on_frame(yw__conn_st *pC, uint8 uT, uint8 *pP, uint32 uL)
{
  yw_share_net_t *pN = pC->pstNet;
  uint8 aO[88] = {'Y', 'W', 'S', '2'};
  size_t uOL = 0u;
  if ((YW__F_ENC == uT) && yw_share_noise_ready(pC->pstNoise) && (uL > 16u) &&
      (DM_SUCCESS == yw_share_noise_decrypt(pC->pstNoise, pP, uL, pP, uL - 16u)))
  {
    yw__on_inner(pC, pP[0], pP + 1u, uL - 17u);
    return;
  }
  if ((YW__F_HS1 == uT) && (!pC->bOut) && (YW__S_HS == pC->u8St) && (40u == uL))
  {
    uint32 uV = dm_frame_rd32(pP + 4u);
    if ((0 != memcmp(pP, "YWS2", 4u)) || (uV != pN->u32Ver))
    {
      dm_frame_wr32(aO, pN->u32Ver);
      (void)yw__send(pC, YW__F_VER, aO, 4u, DM_FALSE);
      yw__emit(pN, (uint8)YW_SHARE_EV_VER_MISMATCH, NULL, 0u, uV);
    }
    else if ((DM_SUCCESS == yw_share_noise_read(pC->pstNoise, pP + 8u, 32u)) &&
             (DM_SUCCESS == yw_share_noise_write(pC->pstNoise, aO + 8u, 80u, &uOL)))
    {
      dm_frame_wr32(aO + 4u, pN->u32Ver);
      (void)yw__send(pC, YW__F_HS2, aO, 88u, DM_FALSE);
      return;
    }
  }
  else if (((YW__F_HS2 == uT) && pC->bOut && (88u == uL) && (0 == memcmp(pP, "YWS2", 4u)) &&
            (dm_frame_rd32(pP + 4u) == pN->u32Ver) &&
            (DM_SUCCESS == yw_share_noise_read(pC->pstNoise, pP + 8u, 80u)) &&
            (DM_SUCCESS == yw_share_noise_write(pC->pstNoise, aO, 48u, &uOL)) &&
            (DM_SUCCESS == yw__send(pC, YW__F_HS3, aO, 48u, DM_FALSE))) ||
           ((YW__F_HS3 == uT) && (!pC->bOut) && (48u == uL) &&
            (DM_SUCCESS == yw_share_noise_read(pC->pstNoise, pP, 48u))))
  {
    yw__sig_st st = {.u8Os = pN->u8Os};
    uint8 aPk[32];
    uint8 aH[32];
    (void)yw_share_noise_remote(pC->pstNoise, aPk, aH);
    yw_share_pubkey_to_id(aPk, pC->stP.acId);
    pC->u8St = YW__S_AUTH;
    if (pC->bOut)
    {
      dm_frame_wr16(st.au8Port, pN->u16Tcp);
      YW__CPY(st.acName, pN->acName);
      (void)(pC->acJoin[0] ? 0 : (yw_share_member_tag(pN->stS.au8Sec, aH, st.au8Key), 0));
      (void)yw__sig(pC, pC->acJoin[0] ? YW__I_JREQ : YW__I_AUTH, &st);
    }
    return;
  }
  (void)((YW__F_VER == uT) ? (yw__emit(pN, (uint8)YW_SHARE_EV_VER_MISMATCH, NULL, 0u,
                                       (uL >= 4u) ? dm_frame_rd32(pP) : 0u),
                              0)
                           : 0);
  yw__cclose(pC);
}
static void yw__alloc(dm_handle_st *pH, size_t uS, dm_buf_st *pB)
{
  size_t sz = (uS > 65536u) ? 65536u : ((uS < 4096u) ? 4096u : uS);
  (void)pH;
  pB->base = (char *)dm_malloc_tag(sz, YW_MEM_TAG_SHARE);
  pB->len = pB->base ? (unsigned int)sz : 0u;
}
static void yw__read_cb(dm_stream_st *pS, ssize_t nR, const dm_buf_st *pB)
{
  yw__conn_st *pC = (yw__conn_st *)dm_handle_get_data((dm_handle_st *)pS);
  size_t uN = ((nR > 0) && pC) ? (pC->uRxL + (size_t)nR) : 0u;
  if ((nR > 0) && pC && (!pC->bClose))
  {
    if (uN > pC->uRxC)
    {
      size_t uC = (uN < 8192u) ? 8192u : (uN + 4096u);
      uint8 *pR =
          (uC <= (YW_SHARE_FRAME_MAX + 65536u)) ? (uint8 *)dm_realloc_tag(pC->pu8Rx, uC) : 0;
      pR ? (void)(pC->pu8Rx = pR, pC->uRxC = uC) : yw__cclose(pC);
    }
    (void)((!pC->bClose) ? (memcpy(pC->pu8Rx + pC->uRxL, pB->base, (size_t)nR), pC->uRxL = uN)
                         : 0u);
  }
  dm_free_tag(pB->base);
  if ((nR <= 0) || (!pC) || pC->bClose)
  {
    (void)(((nR < 0) && pC) ? (yw__cclose(pC), 0) : 0);
    return;
  }
  while ((!pC->bClose) && (pC->uRxL >= 5u))
  {
    uint32 uFL = dm_frame_rd32(pC->pu8Rx);
    if ((!uFL) || (uFL > (YW_SHARE_FRAME_MAX + 1u)) || (pC->uRxL < ((size_t)uFL + 4u)))
    {
      (void)(((!uFL) || (uFL > (YW_SHARE_FRAME_MAX + 1u))) ? (yw__cclose(pC), 0) : 0);
      return;
    }
    yw__on_frame(pC, pC->pu8Rx[4], pC->pu8Rx + 5u, uFL - 1u);
    (void)((!pC->bClose) ? (memmove(pC->pu8Rx, pC->pu8Rx + 4u + uFL, pC->uRxL - (4u + uFL)),
                            pC->uRxL -= (4u + uFL))
                         : 0u);
  }
}
static yw__conn_st *yw__conn_new(yw_share_net_t *pN, bool_t bOut)
{
  yw__conn_st *pC = NULL;
  uint32 i = 0u;
  while ((i < YW_SHARE_CONN_MAX) && pN->apC[i])
  {
    i++;
  }
  pC = (i < YW_SHARE_CONN_MAX) ? (yw__conn_st *)dm_calloc_tag(1u, sizeof(*pC), YW_MEM_TAG_SHARE)
                               : NULL;
  if ((!pC) || (DM_SUCCESS != yw_share_noise_create(bOut, pN->au8Sk, pN->au8Pk, &pC->pstNoise)) ||
      (0 != dm_tcp_init(dm_default_loop(), &pC->stTcp)))
  {
    yw_share_noise_destroy(pC ? pC->pstNoise : NULL);
    dm_free_tag(pC);
    return NULL;
  }
  pC->pstNet = pN, pC->bOut = bOut, pC->u8St = YW__S_HS, pC->u64StMs = YW__MS();
  dm_handle_set_data((dm_handle_st *)&pC->stTcp, pC);
  return (pN->apC[i] = pC);
}
static bool_t yw__rx_on(yw__conn_st *pC)
{
  (void)dm_tcp_nodelay(&pC->stTcp, 1);
  (void)dm_tcp_keepalive(&pC->stTcp, 1, 30u);
  return (0 == dm_read_start((dm_stream_st *)&pC->stTcp, yw__alloc, yw__read_cb));
}
static void yw__on_accept(dm_stream_st *pS, int iSt)
{
  yw_share_net_t *pN = (yw_share_net_t *)dm_handle_get_data((dm_handle_st *)pS);
  yw__conn_st *pC = ((iSt >= 0) && pN && (!pN->bDead)) ? yw__conn_new(pN, DM_FALSE) : NULL;
  struct sockaddr_storage stSa;
  int iL = (int)sizeof(stSa);
  if (pC && (0 == dm_accept(pS, (dm_stream_st *)&pC->stTcp)) && yw__rx_on(pC))
  {
    (void)((0 == dm_tcp_getpeername(&pC->stTcp, (struct sockaddr *)&stSa, &iL))
               ? dm_ip_name((const struct sockaddr *)&stSa, pC->stP.acIp, sizeof(pC->stP.acIp))
               : 0);
  }
  else
  {
    yw__cclose(pC);
  }
}
static void yw__on_conn(dm_connect_st *pR, int iSt)
{
  yw__conn_st *pC = (yw__conn_st *)pR->data;
  uint8 aM1[40] = {'Y', 'W', 'S', '2'};
  size_t uL = 0u;
  if (pC && (!pC->bClose) && pC->pstNet)
  {
    if ((0 == iSt) && yw__rx_on(pC) &&
        (DM_SUCCESS == yw_share_noise_write(pC->pstNoise, aM1 + 8u, 32u, &uL)))
    {
      pC->u64StMs = YW__MS();
      dm_frame_wr32(aM1 + 4u, pC->pstNet->u32Ver);
      (void)yw__send(pC, YW__F_HS1, aM1, 40u, DM_FALSE);
    }
    else
    {
      if (0 != iSt)
      {
        DM_LOG_WARN("share dial %s:%u failed rc=%d (%s)", pC->stP.acIp,
                    (unsigned int)pC->stP.u16Port, iSt, dm_errno_str(iSt));
      }
      yw__cclose(pC);
    }
  }
}
static int yw__dial(yw_share_net_t *pN, const char *pIp, uint16 uPt, const char *pCode)
{
  struct sockaddr_in stAd;
  yw__conn_st *pC = NULL;
  int iErr = 0;

  if ((NULL == pIp) || (0u == uPt) || (0 != dm_ip4_addr(pIp, (int)uPt, &stAd)))
  {
    return DM_INVALID;
  }
  pC = yw__conn_new(pN, DM_TRUE);
  if (NULL == pC)
  {
    return DM_BUSY;
  }
  pC->stP.u16Port = uPt;
  YW__CPY(pC->stP.acIp, pIp);
  YW__CPY(pC->acJoin, pCode ? pCode : "");
  pC->stCReq.data = pC;
  iErr = dm_tcp_connect(&pC->stCReq, &pC->stTcp, (const struct sockaddr *)&stAd, yw__on_conn);
  if (0 != iErr)
  {
    DM_LOG_WARN("share dial %s:%u failed rc=%d (%s)", pIp, (unsigned int)uPt, iErr,
                dm_errno_str(iErr));
    yw__cclose(pC);
    return DM_IO;
  }
  return DM_SUCCESS;
}
static bool_t yw__has_active_conn(dm_in const yw_share_net_t *pN, dm_in const char *pId,
                                  dm_in const char *pIp, dm_in uint16 uPt)
{
  uint32 i = 0u;

  for (i = 0u; (NULL != pN) && (i < YW_SHARE_CONN_MAX); i++)
  {
    const yw__conn_st *pC = pN->apC[i];
    if ((NULL == pC) || (DM_TRUE == pC->bClose))
    {
      continue;
    }
    if ((NULL != pId) && ('\0' != pId[0]) && (0 == strcmp(pC->stP.acId, pId)))
    {
      return DM_TRUE;
    }
    if ((DM_TRUE == pC->bOut) && (NULL != pIp) && (0 == strcmp(pC->stP.acIp, pIp)) &&
        (pC->stP.u16Port == uPt))
    {
      return DM_TRUE;
    }
  }
  return DM_FALSE;
}
static void yw__on_paired_beacon(dm_io yw_share_net_t *pN, dm_in int iM, dm_in const yw__bcn_st *p,
                                 dm_in ssize_t nR, dm_in const char *pIp, dm_in uint64 uNow)
{
  yw_share_member_info_st *pM = &pN->stS.astM[iM];
  uint16 u16Port = (uint16)dm_frame_rd16(p->au8Port);
  bool_t bAddrChanged = DM_FALSE;
  uint64 uLastMs = pN->au64ReconnMs[iM];

  if ((DM_TRUE == pM->bOnline) || (DM_TRUE == yw__has_active_conn(pN, pM->acId, pIp, u16Port)))
  {
    return;
  }
  bAddrChanged =
      ((0 != strcmp(pM->acIp, pIp)) || (pM->u16Port != u16Port)) ? DM_TRUE : DM_FALSE;
  YW__CPY(pM->acIp, pIp);
  pM->u16Port = u16Port;
  pM->u8Os = p->u8Os;
  yw__cname(pM->acName, sizeof(pM->acName), p->acName, (size_t)(nR - 43));
  if (DM_TRUE == bAddrChanged)
  {
    yw__save_sync(pN, DM_FALSE, DM_FALSE);
  }
  if ((0u != uLastMs) && ((uNow <= uLastMs) || ((uNow - uLastMs) < YW__RECONN_COOLDOWN_MS)))
  {
    return;
  }
  if ((strcmp(pN->acId, pM->acId) < 0) ||
      ((0u != uLastMs) && ((uNow - uLastMs) >= ((uint64)YW__RECONN_COOLDOWN_MS * 2ULL))))
  {
    pN->au64ReconnMs[iM] = uNow | 1u;
    (void)yw_share_net_connect_member(pN, pM->acId);
  }
  else if (0u == uLastMs)
  {
    pN->au64ReconnMs[iM] = uNow | 1u;
  }
  return;
}
static void yw__on_unpaired_beacon(dm_io yw_share_net_t *pN, dm_in const char *pId,
                                   dm_in const yw__bcn_st *p, dm_in ssize_t nR,
                                   dm_in const char *pIp, dm_in uint64 uNow)
{
  int iS = -1;
  uint32 i = 0u;

  for (i = 0u; i < YW_SHARE_DISCOVER_MAX; i++)
  {
    if (pN->au64DMs[i] && (0 == strcmp(pN->astD[i].acId, pId)))
    {
      iS = (int)i;
      break;
    }
    iS = ((iS < 0) && ((!pN->au64DMs[i]) || ((uNow > pN->au64DMs[i]) &&
                                             ((uNow - pN->au64DMs[i]) >= 15000u))))
             ? (int)i
             : iS;
  }
  if (iS >= 0)
  {
    yw_share_member_info_st *pD = &pN->astD[iS];
    pN->au64DMs[iS] = uNow | 1u;
    pD->u16Port = (uint16)dm_frame_rd16(p->au8Port);
    pD->u8Os = p->u8Os;
    YW__CPY(pD->acId, pId);
    YW__CPY(pD->acIp, pIp);
    yw__cname(pD->acName, sizeof(pD->acName), p->acName, (size_t)(nR - 43));
    yw__emit(pN, (uint8)YW_SHARE_EV_FOUND, pD, 0u, 0u);
  }
  return;
}
static void yw__udp_recv(dm_udp_st *pU, ssize_t nR, const dm_buf_st *pB, const struct sockaddr *pAd,
                         unsigned int uF)
{
  yw_share_net_t *pN = (yw_share_net_t *)dm_handle_get_data((dm_handle_st *)pU);
  yw__bcn_st stBcn;
  const yw__bcn_st *p = NULL;
  char aId[33];
  char aIp[64] = {0};
  uint64 uNow = YW__MS();
  (void)uF;
  if (nR >= 43)
  {
    size_t uCpy = ((size_t)nR < sizeof(stBcn)) ? (size_t)nR : sizeof(stBcn);
    memset(&stBcn, 0, sizeof(stBcn));
    memcpy(&stBcn, pB->base, uCpy);
    p = &stBcn;
  }
  if (p && pN && (!pN->bDead) && pAd && (0 == memcmp(p->acMag, "YWB2", 4u)) &&
      (dm_frame_rd16(p->au8Port) >= 1024u) && (0 == dm_ip_name(pAd, aIp, sizeof(aIp))))
  {
    (void)snprintf(aId, sizeof(aId), "%.32s", p->acId);
    if (0 != strcmp(aId, pN->acId))
    {
      int iM = yw__mfind(pN, aId);
      if (iM >= 0)
      {
        yw__on_paired_beacon(pN, iM, p, nR, aIp, uNow);
      }
      else
      {
        yw__on_unpaired_beacon(pN, aId, p, nR, aIp, uNow);
      }
    }
  }
  dm_free_tag(pB->base);
}
static void yw__bcast(yw_share_net_t *pN)
{
  dm_interface_address_st *pIf = NULL;
  yw__bcn_st stB = {.acMag = {'Y', 'W', 'B', '2'}, .u8Os = pN->u8Os};
  size_t uL = 43u + strlen(pN->acName);
  int n = 0;
  int j = 0;
  if (0 != dm_interface_addresses(&pIf, &n))
  {
    return;
  }
  dm_frame_wr32(stB.au8Ver, pN->u32Ver);
  dm_frame_wr16(stB.au8Port, pN->u16Tcp);
  memcpy(stB.acId, pN->acId, 32u);
  memcpy(stB.acName, pN->acName, uL - 43u);
  for (j = 0; j < n; j++)
  {
    struct sockaddr_in stD = pIf[j].address.address4;
    if ((!pIf[j].is_internal) && (AF_INET == stD.sin_family) &&
        (DM_FALSE == yw__ifname_is_virt(pIf[j].name)))
    {
      dm_udp_send_st *pR = (dm_udp_send_st *)dm_malloc_tag(sizeof(*pR) + uL, YW_MEM_TAG_SHARE);
      dm_buf_st b = dm_buf_init(pR ? (char *)(pR + 1) : NULL, (unsigned int)uL);
      stD.sin_addr.s_addr |= (~pIf[j].netmask.netmask4.sin_addr.s_addr);
      stD.sin_port = htons(pN->u16Udp);
      (void)(pR ? (memcpy(pR + 1, &stB, uL),
                   (0 != dm_udp_send(pR, (dm_udp_st *)pN->apH[2], &b, 1u,
                                     (const struct sockaddr *)&stD, yw__usend_cb))
                       ? (dm_free_tag(pR), 0)
                       : 0)
                : 0);
    }
  }
  dm_free_interface_addresses(pIf, n);
}
static void yw__on_timer(dm_timer_st *pT)
{
  yw_share_net_t *pN = (yw_share_net_t *)dm_handle_get_data((dm_handle_st *)pT);
  uint64 uNow = YW__MS();
  uint32 i = 0u;
  for (i = 0u; pN && (!pN->bDead) && (i < YW_SHARE_CONN_MAX); i++)
  {
    yw__conn_st *pC = pN->apC[i];
    if (pC && (!pC->bClose) && (YW__S_ASK == pC->u8St) && ((uNow - pC->u64StMs) >= pN->u32AskMs))
    {
      if (pC->bOut)
      {
        yw_share_member_info_st stP = pC->stP;
        yw__cclose(pC);
        yw__emit(pN, (uint8)YW_SHARE_EV_JOIN_FAIL, &stP, (uint8)YW_SHARE_JOIN_WHY_TIMEOUT, 0u);
      }
      else
      {
        yw__sig_st st = {.u8Why = (uint8)YW_SHARE_JOIN_WHY_TIMEOUT};
        (void)yw__sig(pC, YW__I_JRES, &st);
        yw__cclose(pC);
      }
    }
    else if (pC && (!pC->bClose))
    {
      (void)(((pC->u8St <= YW__S_AUTH) && ((uNow - pC->u64StMs) >= 5000u))
                 ? (yw__cclose(pC), 0)
                 : (((YW__S_RDY == pC->u8St) && ((uNow - pC->u64TxMs) >= 3000u))
                        ? yw__send(pC, YW__I_PING, NULL, 0u, DM_TRUE)
                        : 0));
    }
  }
  (void)((pN && (!pN->bDead) && pN->apH[2] && (0u == (pN->u32Ticks++ % 6u))) ? (yw__bcast(pN), 0)
                                                                             : 0);
}
int yw_share_net_create(dm_in const yw_share_net_cfg_st *pC, dm_in const yw_share_net_ops_st *pO,
                        dm_out yw_share_net_t **ppOut)
{
  yw_share_net_t *pN =
      (pC && ppOut) ? (yw_share_net_t *)dm_calloc_tag(1u, sizeof(*pN), YW_MEM_TAG_SHARE) : NULL;
  dm_tcp_st *pS = NULL;
  dm_timer_st *pT = NULL;
  dm_udp_st *pU = NULL;
  struct sockaddr_in stA;
  int iL = (int)sizeof(stA);
  if (!pN)
  {
    return ((!pC) || (!ppOut)) ? DM_INVALID : DM_ALLOC;
  }
  *ppOut = NULL;
  (void)(pO ? (pN->stOps = *pO, 0) : 0);
  pN->u8Os = yw_plat_share_os_id(), pN->u16Udp = pC->u16UdpPort;
  pN->u32Ver = pC->u32ProtoVerOverride ? pC->u32ProtoVerOverride : YW_SHARE_PROTO_VER;
  pN->u32LockMs = pC->u32LockMsOverride ? pC->u32LockMsOverride : 60000u;
  pN->u32AskMs = pC->u32AskMsOverride ? pC->u32AskMsOverride : 120000u;
  yw__cname(pN->acName, sizeof(pN->acName), pC->pcName ? pC->pcName : "Yiwei", YW_SHARE_NAME_MAX);
  (void)(yw_plat_rand_bytes(pN->stS.au8Seed, 32u), yw_plat_rand_bytes(pN->stS.au8Sec, 32u),
         yw_share_code_gen(pN->stS.acCode));
  if (pC->pcDataDir && pC->pcDataDir[0])
  {
    char *pD = NULL;
    size_t uL = 0u;
    uint32 i = 0u;
    (void)dm_fs_mkdir_p(pC->pcDataDir, 0700);
    (void)snprintf(pN->acStore, sizeof(pN->acStore), "%s/share.dat", pC->pcDataDir);
    if ((DM_OK == dm_fs_read_file(pN->acStore, sizeof(pN->stS) + 64u, &pD, &uL)) &&
        (sizeof(pN->stS) == uL))
    {
      yw__store_st stDisk;
      memcpy(&stDisk, pD, sizeof(stDisk));
      if ((YW__MAGIC == stDisk.u32Magic) && (stDisk.u32MCnt <= YW_SHARE_MEMBER_MAX))
      {
        pN->stS = stDisk;
        for (i = 0u; i < pN->stS.u32MCnt; i++)
        {
          pN->stS.astM[i].bOnline = DM_FALSE;
        }
      }
      yw_share_wipe(&stDisk, sizeof(stDisk));
    }
    yw_share_wipe(pD, uL);
    dm_free(pD);
    yw__save_sync(pN, DM_FALSE, DM_FALSE);
  }
  (void)yw_share_derive_keypair(pN->stS.au8Seed, pN->au8Sk, pN->au8Pk, pN->acId);
  pS = (dm_tcp_st *)dm_calloc_tag(1u, sizeof(*pS), YW_MEM_TAG_SHARE);
  pT = (dm_timer_st *)dm_calloc_tag(1u, sizeof(*pT), YW_MEM_TAG_SHARE);
  pN->apH[0] = (pS && (0 == dm_tcp_init(dm_default_loop(), pS))) ? (dm_handle_st *)pS
                                                                 : (dm_free_tag(pS), NULL);
  pN->apH[1] = (pT && (0 == dm_timer_init(dm_default_loop(), pT))) ? (dm_handle_st *)pT
                                                                   : (dm_free_tag(pT), NULL);
  if ((!pN->apH[0]) || (!pN->apH[1]) || (0 != dm_ip4_addr("0.0.0.0", (int)pC->u16TcpPort, &stA)) ||
      (0 != dm_tcp_bind((dm_tcp_st *)pN->apH[0], (const struct sockaddr *)&stA, 0u)) ||
      (0 != dm_listen((dm_stream_st *)pN->apH[0], 16, yw__on_accept)))
  {
    yw_share_net_destroy(pN);
    return DM_IO;
  }
  dm_handle_set_data(pN->apH[0], pN);
  dm_handle_set_data(pN->apH[1], pN);
  pN->u16Tcp = (0 == dm_tcp_getsockname((dm_tcp_st *)pN->apH[0], (struct sockaddr *)&stA, &iL))
                   ? ntohs(stA.sin_port)
                   : 0u;
  pU = pN->u16Udp ? (dm_udp_st *)dm_calloc_tag(1u, sizeof(*pU), YW_MEM_TAG_SHARE) : NULL;
  pU =
      (pU && (0 == dm_udp_init(dm_default_loop(), pU))) ? pU : (dm_free_tag(pU), (dm_udp_st *)NULL);
  if (pU && (0 == dm_ip4_addr("0.0.0.0", (int)pN->u16Udp, &stA)) &&
      (0 == dm_udp_bind(pU, (const struct sockaddr *)&stA, DM_UDP_REUSEADDR)))
  {
    pN->apH[2] = (dm_handle_st *)pU;
    dm_handle_set_data(pN->apH[2], pN);
    (void)dm_udp_set_broadcast(pU, 1);
    (void)dm_udp_recv_start(pU, yw__alloc, yw__udp_recv);
  }
  (void)((pU && (!pN->apH[2])) ? (dm_close((dm_handle_st *)pU, yw__hfree), 0) : 0);
  (void)dm_timer_start((dm_timer_st *)pN->apH[1], yw__on_timer, 500u, 500u);
  *ppOut = pN;
  return DM_SUCCESS;
}
void yw_share_net_destroy(dm_io yw_share_net_t *pN)
{
  uint32 i = 0u;
  if (pN)
  {
    pN->bDead = DM_TRUE;
    for (i = 0u; i < YW_SHARE_CONN_MAX; i++)
    {
      yw__cclose(pN->apC[i]);
      (void)(((i < 3u) && pN->apH[i])
                 ? (dm_handle_set_data(pN->apH[i], NULL), dm_close(pN->apH[i], yw__hfree), 0)
                 : 0);
    }
    yw_share_wipe(&pN->stS, sizeof(pN->stS)), yw_share_wipe(pN->au8Sk, 32u), dm_free_tag(pN);
  }
}
uint16 yw_share_net_port(dm_in const yw_share_net_t *pN)
{
  return pN ? pN->u16Tcp : 0u;
}
void yw_share_net_self_id(dm_in const yw_share_net_t *pN, dm_out char aId[33])
{
  (void)((pN && aId) ? snprintf(aId, 33u, "%s", pN->acId) : 0);
}
void yw_share_net_code(dm_in const yw_share_net_t *pN, dm_out char aCd[10])
{
  (void)((pN && aCd) ? snprintf(aCd, 10u, "%s", pN->stS.acCode) : 0);
}
void yw_share_net_local_ip(dm_out char aIp[64])
{
  dm_interface_address_st *pIf = NULL;
  char aBest[64] = "127.0.0.1";
  int iBestScore = 0;
  int n = 0;
  int j = 0;
  if (NULL == aIp)
  {
    return;
  }
  if (0 == dm_interface_addresses(&pIf, &n))
  {
    for (j = 0; j < n; j++)
    {
      struct sockaddr_in stA = pIf[j].address.address4;
      char aTmp[64] = {0};
      uint32 uHost = 0u;
      uint32 uB0 = 0u;
      uint32 uB1 = 0u;
      int iScore = 0;
      if ((0 != pIf[j].is_internal) || (AF_INET != stA.sin_family))
      {
        continue;
      }
      uHost = ntohl(stA.sin_addr.s_addr);
      uB0 = (uHost >> 24u) & 0xFFu;
      uB1 = (uHost >> 16u) & 0xFFu;
      if ((0u == uHost) || (127u == uB0))
      {
        continue;
      }
      if ((169u == uB0) && (254u == uB1))
      {
        iScore = 5;
      }
      else if (((198u == uB0) && ((18u == uB1) || (19u == uB1))) ||
               ((100u == uB0) && (uB1 >= 64u) && (uB1 <= 127u)))
      {
        iScore = 10;
      }
      else if ((192u == uB0) && (168u == uB1))
      {
        iScore = 40;
      }
      else if (10u == uB0)
      {
        iScore = 35;
      }
      else if ((172u == uB0) && (uB1 >= 16u) && (uB1 <= 31u))
      {
        iScore = 30;
      }
      else
      {
        iScore = 20;
      }
      if ((iScore >= 20) && (DM_FALSE == yw__ifname_is_virt(pIf[j].name)))
      {
        iScore += 20;
      }
      if ((iScore > iBestScore) &&
          (0 == dm_ip_name((const struct sockaddr *)&stA, aTmp, sizeof(aTmp))) &&
          ('\0' != aTmp[0]))
      {
        iBestScore = iScore;
        (void)snprintf(aBest, sizeof(aBest), "%s", aTmp);
      }
    }
    dm_free_interface_addresses(pIf, n);
  }
  (void)snprintf(aIp, 64u, "%s", aBest);
}
int yw_share_net_join(dm_io yw_share_net_t *pN, dm_in const char *pIp, dm_in uint16 uPt,
                      dm_in const char *pCd)
{
  char aN[9];
  return (pN && (DM_SUCCESS == yw_share_code_norm(pCd, aN)))
             ? yw__dial(pN, pIp, uPt ? uPt : YW_SHARE_PORT_DEFAULT, pCd)
             : YW_ERR_SHARE_BAD_CODE;
}
int yw_share_net_confirm(dm_io yw_share_net_t *pN, dm_in const char *pId, dm_in bool_t bAllow)
{
  yw__conn_st *pC = yw__cfind(pN, pId, YW__S_ASK);
  yw__sig_st st = {.u8Ok = bAllow ? 1u : 0u,
                   .u8Why = bAllow ? 0u : (uint8)YW_SHARE_JOIN_WHY_DENIED,
                   .u8Os = (pC && bAllow) ? pN->u8Os : 0u};
  if (!pC)
  {
    return DM_NOT_FOUND;
  }
  if (bAllow)
  {
    dm_frame_wr16(st.au8Port, pN->u16Tcp), memcpy(st.au8Key, pN->stS.au8Sec, 32u);
    YW__CPY(st.acCode, pN->stS.acCode), YW__CPY(st.acName, pN->acName);
  }
  (void)yw__sig(pC, YW__I_JRES, &st), yw_share_wipe(&st, sizeof(st));
  (void)(bAllow ? (yw__ready(pC), yw__emit(pN, (uint8)YW_SHARE_EV_GROUP, &pC->stP, 0u, 0u), 0)
                : (yw__cclose(pC), 0));
  return DM_SUCCESS;
}
int yw_share_net_renew_code(dm_io yw_share_net_t *pN, dm_out char aNew[10])
{
  return (pN && (DM_SUCCESS == yw_share_code_gen(pN->stS.acCode)))
             ? (yw__save_sync(pN, DM_TRUE, DM_FALSE),
                yw__emit(pN, (uint8)YW_SHARE_EV_GROUP, NULL, 0u, 0u),
                (void)(aNew ? snprintf(aNew, 10u, "%s", pN->stS.acCode) : 0), DM_SUCCESS)
             : DM_IO;
}
int yw_share_net_forget(dm_io yw_share_net_t *pN, dm_in const char *pId)
{
  int idx = yw__mfind(pN, pId);
  yw_share_member_info_st stO;
  if (idx < 0)
  {
    return DM_NOT_FOUND;
  }
  stO = pN->stS.astM[idx];
  yw__cclose_id(pN, pId, NULL);
  if ((uint32)(idx + 1) < pN->stS.u32MCnt)
  {
    size_t uMove = (size_t)(pN->stS.u32MCnt - (uint32)idx - 1u);
    memmove(&pN->stS.astM[idx], &pN->stS.astM[idx + 1], uMove * sizeof(pN->stS.astM[0]));
    memmove(&pN->au64ReconnMs[idx], &pN->au64ReconnMs[idx + 1],
            uMove * sizeof(pN->au64ReconnMs[0]));
  }
  pN->stS.u32MCnt--;
  pN->au64ReconnMs[pN->stS.u32MCnt] = 0u;
  (void)(yw_plat_rand_bytes(pN->stS.au8Sec, 32u), yw_share_code_gen(pN->stS.acCode));
  yw__save_sync(pN, DM_TRUE, DM_TRUE);
  yw__emit(pN, (uint8)YW_SHARE_EV_GROUP, &stO, 0u, 0u),
      yw__emit(pN, (uint8)YW_SHARE_EV_LAYOUT, &stO, 0u, 0u);
  return DM_SUCCESS;
}
int yw_share_net_place(dm_io yw_share_net_t *pN, dm_in const char *pId, dm_in int32 gx,
                       dm_in int32 gy)
{
  int idx = yw__mfind(pN, pId);
  return ((idx >= 0) && yw__topo(pN, idx, gx, gy))
             ? (pN->stS.astM[idx].i32Gx = gx, pN->stS.astM[idx].i32Gy = gy,
                yw__save_sync(pN, DM_FALSE, DM_FALSE),
                yw__emit(pN, (uint8)YW_SHARE_EV_LAYOUT, &pN->stS.astM[idx], 0u, 0u), DM_SUCCESS)
             : ((idx < 0) ? DM_NOT_FOUND : DM_INVALID);
}
int yw_share_net_connect_member(dm_io yw_share_net_t *pN, dm_in const char *pId)
{
  int idx = yw__mfind(pN, pId);
  return (idx >= 0) ? yw__dial(pN, pN->stS.astM[idx].acIp, pN->stS.astM[idx].u16Port, NULL)
                    : DM_NOT_FOUND;
}
int yw_share_net_send_app(dm_io yw_share_net_t *pN, dm_in const char *pId, dm_in uint8 uT,
                          dm_in const uint8 *pB, dm_in uint32 uL)
{
  yw__conn_st *pC = yw__cfind(pN, pId, YW__S_RDY);
  return pC ? yw__send(pC, uT, pB, uL, DM_TRUE) : YW_ERR_SHARE_PEER_OFFLINE;
}
size_t yw_share_net_peer_queued(dm_in const yw_share_net_t *pN, dm_in const char *pId)
{
  yw__conn_st *pC = yw__cfind(pN, pId, YW__S_RDY);
  return pC ? dm_stream_get_write_queue_size((const dm_stream_st *)&pC->stTcp) : 0u;
}
uint32 yw_share_net_members(dm_in const yw_share_net_t *pN, dm_out yw_share_member_info_st *pO,
                            dm_in uint32 uMax)
{
  uint32 n = (pN && pO) ? ((pN->stS.u32MCnt < uMax) ? pN->stS.u32MCnt : uMax) : 0u;
  (void)(n ? memcpy(pO, pN->stS.astM, (size_t)n * sizeof(*pO)) : NULL);
  return n;
}
int yw_share_net_snapshot_json(dm_in const yw_share_net_t *pN, dm_out char *pO, dm_in size_t uCap)
{
  size_t off = 0u;
  uint32 i = 0u;
  int n = (pN && pO && uCap)
              ? snprintf(pO, uCap,
                         "{\"self_id\":\"%s\",\"name\":\"%s\",\"port\":%u,\"code\":\"%s\","
                         "\"members\":[",
                         pN->acId, pN->acName, (unsigned int)pN->u16Tcp, pN->stS.acCode)
              : -1;
  for (i = 0u; (n >= 0) && ((size_t)n < (uCap - off)) && (i <= pN->stS.u32MCnt); i++)
  {
    const yw_share_member_info_st *m = &pN->stS.astM[i];
    off += (size_t)n;
    n = (i < pN->stS.u32MCnt)
            ? snprintf(pO + off, uCap - off,
                       "%s{\"id\":\"%s\",\"name\":\"%s\",\"ip\":\"%s\",\"port\":%u,\"os\":%u,"
                       "\"online\":%s,\"gx\":%d,\"gy\":%d}",
                       i ? "," : "", m->acId, m->acName, m->acIp, (unsigned int)m->u16Port,
                       (unsigned int)m->u8Os, m->bOnline ? "true" : "false", (int)m->i32Gx,
                       (int)m->i32Gy)
            : snprintf(pO + off, uCap - off, "]}");
  }
  return ((!pN) || (!pO) || (!uCap))
             ? DM_INVALID
             : (((n >= 0) && ((size_t)n < (uCap - off))) ? DM_SUCCESS : DM_OVERFLOW);
}
