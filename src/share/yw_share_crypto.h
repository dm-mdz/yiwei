/**
 ******************************************************************************
 * @file    yw_share_crypto.h
 * @brief   互联密码学原语：域分离 X25519、Noise XX 握手/传输、8 位校验码与流式 BLAKE2b。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_SHARE_CRYPTO_H
#define YW_SHARE_CRYPTO_H
#include <stddef.h>
#include <dm/type.h>
#ifdef __cplusplus
extern "C"
{
#endif
#ifndef YW_MEM_TAG_SHARE
#define YW_MEM_TAG_SHARE 446
#endif
#define YW_SHARE_KEY_LEN 32u
#define YW_SHARE_ID_HEX_LEN 32u
#define YW_SHARE_SALT_LEN 16u
#define YW_SHARE_TAG_LEN 16u
#define YW_SHARE_CODE_BUF 10u
#define YW_SHARE_NOISE_M1_LEN 32u
#define YW_SHARE_NOISE_M2_LEN 80u
#define YW_SHARE_NOISE_M3_LEN 48u
#define YW_SHARE_JOIN_ITERS 4096u
typedef struct yw_share_noise yw_share_noise_t;
typedef struct yw_share_hash
{
  uint64 au64Opaque[32];
} yw_share_hash_st;
int yw_share_derive_keypair(dm_in const uint8 aSd[32], dm_out uint8 aSk[32], dm_out uint8 aPk[32],
                            dm_out char aId[33]);
void yw_share_pubkey_to_id(dm_in const uint8 aPk[32], dm_out char aId[33]);
int yw_share_code_gen(dm_out char aCd[10]);
int yw_share_code_norm(dm_in const char *pIn, dm_out char aOut[9]);
void yw_share_member_tag(dm_in const uint8 aSec[32], dm_in const uint8 aH[32], dm_out uint8 aT[32]);
int yw_share_join_proof(dm_in const char *pCd, dm_in const uint8 aS[16], dm_in const uint8 aH[32],
                        dm_in const uint8 aPk[32], dm_out uint8 aP[32]);
bool_t yw_share_verify32(dm_in const uint8 aA[32], dm_in const uint8 aB[32]);
void yw_share_wipe(dm_io void *pB, dm_in size_t uL);
int yw_share_noise_create(dm_in bool_t bI, dm_in const uint8 aSk[32], dm_in const uint8 aPk[32],
                          dm_out yw_share_noise_t **ppO);
int yw_share_noise_write(dm_io yw_share_noise_t *pN, dm_out uint8 *pO, dm_in size_t uC,
                         dm_out size_t *pL);
int yw_share_noise_read(dm_io yw_share_noise_t *pN, dm_in const uint8 *pIn, dm_in size_t uL);
bool_t yw_share_noise_ready(dm_in const yw_share_noise_t *pN);
int yw_share_noise_remote(dm_in const yw_share_noise_t *pN, dm_out uint8 aPk[32],
                          dm_out uint8 aH[32]);
int yw_share_noise_encrypt(dm_io yw_share_noise_t *pN, dm_in const uint8 *pP, dm_in size_t uL,
                           dm_out uint8 *pO, dm_in size_t uC);
int yw_share_noise_decrypt(dm_io yw_share_noise_t *pN, dm_in const uint8 *pIn, dm_in size_t uL,
                           dm_out uint8 *pP, dm_in size_t uC);
/* YW_TEST_HOOK */
uint64 yw_share_noise_tx_nonce(dm_in const yw_share_noise_t *pN);
void yw_share_noise_destroy(dm_io yw_share_noise_t *pN);
void yw_share_hash_init(dm_out yw_share_hash_st *pH);
void yw_share_hash_update(dm_io yw_share_hash_st *pH, dm_in const uint8 *pD, dm_in size_t uL);
void yw_share_hash_final(dm_io yw_share_hash_st *pH, dm_out uint8 aD[32]);
#ifdef __cplusplus
}
#endif
#endif /* YW_SHARE_CRYPTO_H */
