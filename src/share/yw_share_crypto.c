/**
 ******************************************************************************
 * @file    yw_share_crypto.c
 * @brief   互联密码学实现（经由 DM v3.5.0 (dm_monocypher) 提供 Monocypher v4.0.2 Noise XX、域分离
 *          X25519、校验码与 BLAKE2b）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#define DM_LOG_MOD "yiwei.share.crypto"
#include "yw_share_crypto.h"
#include "../plat/yw_plat_rand.h"
#include <dm.h>
#include <dm/mem.h>
#include <monocypher.h>
#include <string.h>

#define YW__NOISE_PROTO "Noise_XX_25519_XChaChaPoly_BLAKE2b"
#define YW__NONCE_MAX (1ULL << 63u)
static const char g_acAlpha[33] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";

struct yw_share_noise
{
  bool_t bInit, bReady;
  uint8 u8Step, au8Ck[32], au8H[32], au8K[32], au8Ssk[32], au8Spk[32];
  uint8 au8Esk[32], au8Epk[32], au8Re[32], au8Rs[32], au8TxK[32], au8RxK[32];
  uint64 u64HsN, u64TxN, u64RxN;
};
static void yw__n24(uint64 uC, uint8 aN[24])
{
  uint32 i = 0u;
  memset(aN, 0, 16u);
  for (i = 0u; i < 8u; i++)
  {
    aN[16u + i] = (uint8)((uC >> (i * 8u)) & 0xFFu);
  }
}
static void yw__mh(yw_share_noise_t *pN, const uint8 *pD, size_t uL)
{
  crypto_blake2b_ctx stC;
  crypto_blake2b_init(&stC, 32u);
  crypto_blake2b_update(&stC, pN->au8H, 32u);
  crypto_blake2b_update(&stC, pD, uL);
  crypto_blake2b_final(&stC, pN->au8H);
}
static void yw__hkdf2(const uint8 aCk[32], const uint8 *pIkm, size_t uL, uint8 aO1[32],
                      uint8 aO2[32])
{
  uint8 aP[32];
  uint8 aB[33] = {1u};
  crypto_blake2b_keyed(aP, 32u, aCk, 32u, pIkm, uL);
  crypto_blake2b_keyed(aO1, 32u, aP, 32u, aB, 1u);
  memcpy(aB, aO1, 32u);
  aB[32] = 2u;
  crypto_blake2b_keyed(aO2, 32u, aP, 32u, aB, 33u);
  dm_mem_zeroize(aP, sizeof(aP));
  dm_mem_zeroize(aB, sizeof(aB));
}
static int yw__dh(dm_io yw_share_noise_t *pN, dm_in const uint8 aS[32], dm_in const uint8 aP[32])
{
  uint8 aD[32];
  volatile uint8 u8Or = 0u;
  size_t uI = 0u;

  crypto_x25519(aD, aS, aP);
  for (uI = 0u; uI < sizeof(aD); uI++)
  {
    u8Or = (uint8)(u8Or | aD[uI]);
  }
  if (0u == u8Or)
  {
    dm_mem_zeroize(aD, sizeof(aD));
    return DM_PERM;
  }
  yw__hkdf2(pN->au8Ck, aD, 32u, pN->au8Ck, pN->au8K);
  pN->u64HsN = 0u;
  dm_mem_zeroize(aD, sizeof(aD));
  return DM_SUCCESS;
}
static int yw__finish_step(dm_io yw_share_noise_t *pN, dm_in const uint8 *pCt,
                           dm_in const uint8 aS[32], dm_in const uint8 aP[32])
{
  int iRc = DM_SUCCESS;

  yw__mh(pN, pCt, 48u);
  iRc = yw__dh(pN, aS, aP);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  if (2u == pN->u8Step)
  {
    uint8 a1[32];
    uint8 a2[32];
    yw__hkdf2(pN->au8Ck, NULL, 0u, a1, a2);
    memcpy(pN->au8TxK, pN->bInit ? a1 : a2, 32u);
    memcpy(pN->au8RxK, pN->bInit ? a2 : a1, 32u);
    pN->bReady = DM_TRUE;
    dm_mem_zeroize(a1, sizeof(a1));
    dm_mem_zeroize(a2, sizeof(a2));
    dm_mem_zeroize(pN->au8Ck, sizeof(pN->au8Ck));
    dm_mem_zeroize(pN->au8K, sizeof(pN->au8K));
    dm_mem_zeroize(pN->au8Esk, sizeof(pN->au8Esk));
  }
  return DM_SUCCESS;
}
void yw_share_pubkey_to_id(dm_in const uint8 aPk[32], dm_out char aId[33])
{
  static const char s_h[17] = "0123456789abcdef";
  uint8 aD[16];
  size_t i = 0u;
  crypto_blake2b(aD, 16u, aPk, 32u);
  for (i = 0u; i < 16u; i++)
  {
    aId[i * 2u] = s_h[((uint32)aD[i] >> 4u) & 0x0Fu];
    aId[(i * 2u) + 1u] = s_h[(uint32)aD[i] & 0x0Fu];
  }
  aId[32] = '\0';
}
int yw_share_derive_keypair(dm_in const uint8 aSd[32], dm_out uint8 aSk[32], dm_out uint8 aPk[32],
                            dm_out char aId[33])
{
  static const char s_d[] = "yiwei-share-x25519-v2";
  return (aSd && aSk && aPk && aId)
             ? (crypto_blake2b_keyed(aSk, 32u, aSd, 32u, (const uint8 *)s_d, sizeof(s_d) - 1u),
                crypto_x25519_public_key(aPk, aSk), yw_share_pubkey_to_id(aPk, aId), DM_SUCCESS)
             : DM_INVALID;
}
int yw_share_code_gen(dm_out char aCd[10])
{
  uint8 aR[8];
  size_t i = 0u;
  if ((!aCd) || (DM_SUCCESS != yw_plat_rand_bytes(aR, 8u)))
  {
    return DM_IO;
  }
  for (i = 0u; i < 8u; i++)
  {
    aCd[(i < 4u) ? i : (i + 1u)] = g_acAlpha[aR[i] & 31u];
  }
  aCd[4] = '-';
  aCd[9] = '\0';
  dm_mem_zeroize(aR, sizeof(aR));
  return DM_SUCCESS;
}
int yw_share_code_norm(dm_in const char *pIn, dm_out char aOut[9])
{
  size_t o = 0u;
  size_t i = 0u;
  for (i = 0u; pIn && aOut && pIn[i]; i++)
  {
    char c = pIn[i];
    if (('-' != c) && (' ' != c))
    {
      c = ((c >= 'a') && (c <= 'z')) ? (char)(c - 32) : c;
      if ((o >= 8u) || (!strchr(g_acAlpha, (int)c)))
      {
        return DM_INVALID;
      }
      aOut[o++] = c;
    }
  }
  (void)(aOut ? (aOut[o] = '\0') : '\0');
  return (pIn && aOut && (8u == o)) ? DM_SUCCESS : DM_INVALID;
}
void yw_share_member_tag(dm_in const uint8 aSec[32], dm_in const uint8 aH[32], dm_out uint8 aT[32])
{
  uint8 aM[41];
  memcpy(aM, aH, 32u);
  memcpy(aM + 32u, "member-v2", 9u);
  crypto_blake2b_keyed(aT, 32u, aSec, 32u, aM, sizeof(aM));
}
int yw_share_join_proof(dm_in const char *pCd, dm_in const uint8 aS[16], dm_in const uint8 aH[32],
                        dm_in const uint8 aPk[32], dm_out uint8 aP[32])
{
  char aN[9];
  uint8 aK[32];
  uint8 aM[39];
  crypto_blake2b_ctx stC;
  uint32 i = 0u;
  if ((!aS) || (!aH) || (!aPk) || (!aP) || (DM_SUCCESS != yw_share_code_norm(pCd, aN)))
  {
    return DM_INVALID;
  }
  crypto_blake2b_init(&stC, 32u);
  crypto_blake2b_update(&stC, (const uint8 *)aN, 8u);
  crypto_blake2b_update(&stC, aS, 16u);
  crypto_blake2b_update(&stC, aH, 32u);
  crypto_blake2b_update(&stC, aPk, 32u);
  crypto_blake2b_final(&stC, aK);
  for (i = 0u; i < YW_SHARE_JOIN_ITERS; i++)
  {
    crypto_blake2b_keyed(aK, 32u, aS, 16u, aK, 32u);
  }
  memcpy(aM, aH, 32u);
  memcpy(aM + 32u, "join-v2", 7u);
  crypto_blake2b_keyed(aP, 32u, aK, 32u, aM, sizeof(aM));
  dm_mem_zeroize(aK, sizeof(aK));
  dm_mem_zeroize(aN, sizeof(aN));
  return DM_SUCCESS;
}
bool_t yw_share_verify32(dm_in const uint8 aA[32], dm_in const uint8 aB[32])
{
  return (0 == crypto_verify32(aA, aB)) ? DM_TRUE : DM_FALSE;
}
void yw_share_wipe(dm_io void *pB, dm_in size_t uL)
{
  dm_mem_zeroize(pB, uL);
  return;
}
int yw_share_noise_create(dm_in bool_t bI, dm_in const uint8 aSk[32], dm_in const uint8 aPk[32],
                          dm_out yw_share_noise_t **ppO)
{
  yw_share_noise_t *pN = (aSk && aPk && ppO)
                             ? (yw_share_noise_t *)dm_calloc_tag(1u, sizeof(*pN), YW_MEM_TAG_SHARE)
                             : NULL;
  return pN ? (pN->bInit = bI, memcpy(pN->au8Ssk, aSk, 32u), memcpy(pN->au8Spk, aPk, 32u),
               crypto_blake2b(pN->au8H, 32u, (const uint8 *)YW__NOISE_PROTO,
                              sizeof(YW__NOISE_PROTO) - 1u),
               memcpy(pN->au8Ck, pN->au8H, 32u), *ppO = pN, DM_SUCCESS)
            : ((aSk && aPk && ppO) ? DM_ALLOC : DM_INVALID);
}
int yw_share_noise_write(dm_io yw_share_noise_t *pN, dm_out uint8 *pO, dm_in size_t uC,
                         dm_out size_t *pL)
{
  uint8 aN[24];
  size_t uNeed = pN ? ((0u == pN->u8Step) ? 32u : ((1u == pN->u8Step) ? 80u : 48u)) : 0u;
  if ((!pN) || (!pO) || (!pL) || (pN->u8Step > 2u) ||
      ((1u == pN->u8Step) ? pN->bInit : (!pN->bInit)))
  {
    return DM_INVALID;
  }
  if ((uC < uNeed) || ((pN->u8Step < 2u) && (DM_SUCCESS != yw_plat_rand_bytes(pN->au8Esk, 32u))))
  {
    return DM_IO;
  }
  if (pN->u8Step < 2u)
  {
    crypto_x25519_public_key(pN->au8Epk, pN->au8Esk);
    yw__mh(pN, pN->au8Epk, 32u);
    memcpy(pO, pN->au8Epk, 32u);
  }
  if (pN->u8Step > 0u)
  {
    uint8 *pCt = (1u == pN->u8Step) ? (pO + 32u) : pO;
    if ((1u == pN->u8Step) && (DM_SUCCESS != yw__dh(pN, pN->au8Esk, pN->au8Re)))
    {
      return DM_PERM;
    }
    yw__n24(pN->u64HsN++, aN);
    crypto_aead_lock(pCt, pCt + 32u, pN->au8K, aN, pN->au8H, 32u, pN->au8Spk, 32u);
    if (DM_SUCCESS != yw__finish_step(pN, pCt, pN->au8Ssk, pN->au8Re))
    {
      return DM_PERM;
    }
  }
  *pL = uNeed;
  pN->u8Step++;
  return DM_SUCCESS;
}
int yw_share_noise_read(dm_io yw_share_noise_t *pN, dm_in const uint8 *pIn, dm_in size_t uL)
{
  uint8 aN[24];
  size_t uNeed = pN ? ((0u == pN->u8Step) ? 32u : ((1u == pN->u8Step) ? 80u : 48u)) : 0u;
  if ((!pN) || (!pIn) || (pN->u8Step > 2u) || (uL != uNeed) ||
      (((1u == pN->u8Step) ? DM_TRUE : DM_FALSE) != pN->bInit))
  {
    return DM_INVALID;
  }
  if (pN->u8Step < 2u)
  {
    memcpy(pN->au8Re, pIn, 32u);
    yw__mh(pN, pN->au8Re, 32u);
  }
  if (pN->u8Step > 0u)
  {
    const uint8 *pCt = (1u == pN->u8Step) ? (pIn + 32u) : pIn;
    if ((1u == pN->u8Step) && (DM_SUCCESS != yw__dh(pN, pN->au8Esk, pN->au8Re)))
    {
      return DM_PERM;
    }
    yw__n24(pN->u64HsN++, aN);
    if (0 != crypto_aead_unlock(pN->au8Rs, pCt + 32u, pN->au8K, aN, pN->au8H, 32u, pCt, 32u))
    {
      return DM_PERM;
    }
    if (DM_SUCCESS != yw__finish_step(pN, pCt, pN->au8Esk, pN->au8Rs))
    {
      return DM_PERM;
    }
  }
  pN->u8Step++;
  return DM_SUCCESS;
}
bool_t yw_share_noise_ready(dm_in const yw_share_noise_t *pN)
{
  return (pN && pN->bReady) ? DM_TRUE : DM_FALSE;
}
uint64 yw_share_noise_tx_nonce(dm_in const yw_share_noise_t *pN)
{
  return pN ? pN->u64TxN : 0u;
}
int yw_share_noise_remote(dm_in const yw_share_noise_t *pN, dm_out uint8 aPk[32],
                          dm_out uint8 aH[32])
{
  return (pN && pN->bReady) ? ((void)(aPk ? memcpy(aPk, pN->au8Rs, 32u) : NULL),
                               (void)(aH ? memcpy(aH, pN->au8H, 32u) : NULL), DM_SUCCESS)
                            : DM_INVALID;
}
int yw_share_noise_encrypt(dm_io yw_share_noise_t *pN, dm_in const uint8 *pP, dm_in size_t uL,
                           dm_out uint8 *pO, dm_in size_t uC)
{
  uint8 aN[24];
  if ((!pN) || (!pN->bReady) || (!pO) || (uC < (uL + 16u)) || (pN->u64TxN >= YW__NONCE_MAX))
  {
    return (pN && (pN->u64TxN >= YW__NONCE_MAX)) ? DM_RANGE : DM_INVALID;
  }
  yw__n24(pN->u64TxN++, aN);
  crypto_aead_lock(pO, pO + uL, pN->au8TxK, aN, NULL, 0u, pP, uL);
  return DM_SUCCESS;
}
int yw_share_noise_decrypt(dm_io yw_share_noise_t *pN, dm_in const uint8 *pIn, dm_in size_t uL,
                           dm_out uint8 *pP, dm_in size_t uC)
{
  uint8 aN[24];
  if ((!pN) || (!pN->bReady) || (!pIn) || (uL < 16u) || ((uL - 16u) > uC) ||
      (pN->u64RxN >= YW__NONCE_MAX))
  {
    return DM_INVALID;
  }
  yw__n24(pN->u64RxN, aN);
  return (0 == crypto_aead_unlock(pP, pIn + (uL - 16u), pN->au8RxK, aN, NULL, 0u, pIn, uL - 16u))
             ? (pN->u64RxN++, DM_SUCCESS)
             : DM_PERM;
}
void yw_share_noise_destroy(dm_io yw_share_noise_t *pN)
{
  if (NULL != pN)
  {
    dm_mem_zeroize(pN, sizeof(*pN));
    dm_free_tag(pN);
  }
  return;
}
void yw_share_hash_init(dm_out yw_share_hash_st *pH)
{
  _Static_assert(sizeof(crypto_blake2b_ctx) <= sizeof(pH->au64Opaque), "blake2b ctx size");
  (void)(pH ? (crypto_blake2b_init((crypto_blake2b_ctx *)(void *)pH->au64Opaque, 32u), 0) : 0);
}
void yw_share_hash_update(dm_io yw_share_hash_st *pH, dm_in const uint8 *pD, dm_in size_t uL)
{
  (void)((pH && pD && uL)
             ? (crypto_blake2b_update((crypto_blake2b_ctx *)(void *)pH->au64Opaque, pD, uL), 0)
             : 0);
}
void yw_share_hash_final(dm_io yw_share_hash_st *pH, dm_out uint8 aD[32])
{
  (void)((pH && aD) ? (crypto_blake2b_final((crypto_blake2b_ctx *)(void *)pH->au64Opaque, aD), 0)
                    : 0);
}
