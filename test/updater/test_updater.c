/**
 ******************************************************************************
 * @file    test_updater.c
 * @brief   W2-B 自动更新全量离线实测（RFC 8032 官方向量、双槽 Ed25519 公钥轮换、
 *          # version= 抗回放降级、dm/sha256.h 删包拒装、GitHub 域名白名单与退出码 75 排空）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "daemon.h"
#include "plat/yw_plat_path.h"
#include "plat/yw_plat_proc.h"
#include "proto/yw_ipc_proto.h"
#include "service/yw_cfg.h"
#include "service/yw_updater.h"
#include <dm.h>
#include <dm/fs_util.h>
#include <dm/link.h>
#include <dm/mem.h>
#include <dm/sha256.h>
#include <dm/sys_proto.h>
#include <dm/tlv.h>
#include <monocypher-ed25519.h>

#include <stdio.h>
#include <string.h>

#if !defined(_WIN32)
#include <unistd.h>
#endif

static int g_iPass = 0;
static int g_iFail = 0;

#define YW_CHECK(expr)                                                                             \
  do                                                                                               \
  {                                                                                                \
    if (expr)                                                                                      \
    {                                                                                              \
      g_iPass++;                                                                                   \
    }                                                                                              \
    else                                                                                           \
    {                                                                                              \
      g_iFail++;                                                                                   \
      (void)fprintf(stderr, "FAIL %d: %s\n", __LINE__, #expr);                                     \
    }                                                                                              \
  } while (0)

static const char *yw__test_plat_suffix(void)
{
  if (DM_TRUE == yw_plat_is_windows())
  {
    return "-Win64-Setup.exe";
  }
  if (DM_TRUE == yw_plat_proc_is_macos())
  {
    return "-macOS-arm64.zip";
  }
  return "-Linux-x86_64.tar.gz";
}

static void yw__sig_to_hex(dm_in const uint8 au8Sig[64], dm_out char acHexOut[129])
{
  static const char s_acHex[] = "0123456789abcdef";
  uint32 u32I = 0u;

  for (u32I = 0u; u32I < 64u; u32I++)
  {
    acHexOut[u32I * 2u] = s_acHex[(au8Sig[u32I] >> 4u) & 0x0Fu];
    acHexOut[(u32I * 2u) + 1u] = s_acHex[au8Sig[u32I] & 0x0Fu];
  }
  acHexOut[128] = '\0';
  return;
}

/* ==================== 1) RFC 8032 官方 Ed25519 向量 + 双槽验签原语 ==================== */

static void yw__test_rfc8032_and_dual_slot(void)
{
  /* RFC 8032 Section 7.1 TEST 1 (empty message) */
  uint8 au8Seed1[32] = {0x9du, 0x61u, 0xb1u, 0x9du, 0xefu, 0xfdu, 0x5au, 0x60u, 0xbau, 0x84u, 0x4au,
                        0xf4u, 0x92u, 0xecu, 0x2cu, 0xc4u, 0x44u, 0x49u, 0xc5u, 0x69u, 0x7bu, 0x32u,
                        0x69u, 0x19u, 0x70u, 0x3bu, 0xacu, 0x03u, 0x1cu, 0xaeu, 0x7fu, 0x60u};
  static const uint8 s_au8Pub1Exp[32] = {0xd7u, 0x5au, 0x98u, 0x01u, 0x82u, 0xb1u, 0x0au, 0xb7u,
                                         0xd5u, 0x4bu, 0xfeu, 0xd3u, 0xc9u, 0x64u, 0x07u, 0x3au,
                                         0x0eu, 0xe1u, 0x72u, 0xf3u, 0xdau, 0xa6u, 0x23u, 0x25u,
                                         0xafu, 0x02u, 0x1au, 0x68u, 0xf7u, 0x07u, 0x51u, 0x1au};
  static const uint8 s_au8Sig1Exp[64] = {
      0xe5u, 0x56u, 0x43u, 0x00u, 0xc3u, 0x60u, 0xacu, 0x72u, 0x90u, 0x86u, 0xe2u, 0xccu, 0x80u,
      0x6eu, 0x82u, 0x8au, 0x84u, 0x87u, 0x7fu, 0x1eu, 0xb8u, 0xe5u, 0xd9u, 0x74u, 0xd8u, 0x73u,
      0xe0u, 0x65u, 0x22u, 0x49u, 0x01u, 0x55u, 0x5fu, 0xb8u, 0x82u, 0x15u, 0x90u, 0xa3u, 0x3bu,
      0xacu, 0xc6u, 0x1eu, 0x39u, 0x70u, 0x1cu, 0xf9u, 0xb4u, 0x6bu, 0xd2u, 0x5bu, 0xf5u, 0xf0u,
      0x59u, 0x5bu, 0xbeu, 0x24u, 0x65u, 0x51u, 0x41u, 0x43u, 0x8eu, 0x7au, 0x10u, 0x0bu};

  /* RFC 8032 Section 7.1 TEST 2 (1-byte message 0x72) */
  uint8 au8Seed2[32] = {0x4cu, 0xcdu, 0x08u, 0x9bu, 0x28u, 0xffu, 0x96u, 0xdau, 0x9du, 0xb6u, 0xc3u,
                        0x46u, 0xecu, 0x11u, 0x4eu, 0x0fu, 0x5bu, 0x8au, 0x31u, 0x9fu, 0x35u, 0xabu,
                        0xa6u, 0x24u, 0xdau, 0x8cu, 0xf6u, 0xedu, 0x4fu, 0xb8u, 0xa6u, 0xfbu};
  static const uint8 s_au8Msg2[1] = {0x72u};
  static const uint8 s_au8Sig2Exp[64] = {
      0x92u, 0xa0u, 0x09u, 0xa9u, 0xf0u, 0xd4u, 0xcau, 0xb8u, 0x72u, 0x0eu, 0x82u, 0x0bu, 0x5fu,
      0x64u, 0x25u, 0x40u, 0xa2u, 0xb2u, 0x7bu, 0x54u, 0x16u, 0x50u, 0x3fu, 0x8fu, 0xb3u, 0x76u,
      0x22u, 0x23u, 0xebu, 0xdbu, 0x69u, 0xdau, 0x08u, 0x5au, 0xc1u, 0xe4u, 0x3eu, 0x15u, 0x99u,
      0x6eu, 0x45u, 0x8fu, 0x36u, 0x13u, 0xd0u, 0xf1u, 0x1du, 0x8cu, 0x38u, 0x7bu, 0x2eu, 0xaeu,
      0xb4u, 0x30u, 0x2au, 0xeeu, 0xb0u, 0x0du, 0x29u, 0x16u, 0x12u, 0xbbu, 0x0cu, 0x00u};

  uint8 au8Sk1[64];
  uint8 au8Pk1[32];
  uint8 au8Sk2[64];
  uint8 au8Pk2[32];
  uint8 au8Sig[64];
  uint8 aau8Dual[2][32];
  char acVer[32];
  int iCmp = 0;

  crypto_ed25519_key_pair(au8Sk1, au8Pk1, au8Seed1);
  YW_CHECK(0 == memcmp(au8Pk1, s_au8Pub1Exp, 32u));
  crypto_ed25519_sign(au8Sig, au8Sk1, (const uint8 *)"", 0u);
  YW_CHECK(0 == memcmp(au8Sig, s_au8Sig1Exp, 64u));
  YW_CHECK(0 == crypto_ed25519_check(s_au8Sig1Exp, au8Pk1, (const uint8 *)"", 0u));

  crypto_ed25519_key_pair(au8Sk2, au8Pk2, au8Seed2);
  crypto_ed25519_sign(au8Sig, au8Sk2, s_au8Msg2, sizeof(s_au8Msg2));
  YW_CHECK(0 == memcmp(au8Sig, s_au8Sig2Exp, 64u));
  YW_CHECK(0 == crypto_ed25519_check(s_au8Sig2Exp, au8Pk2, s_au8Msg2, sizeof(s_au8Msg2)));

  /* 双槽公钥（槽 0 主钥 + 槽 1 备钥） */
  memcpy(aau8Dual[0], au8Pk1, 32u);
  memcpy(aau8Dual[1], au8Pk2, 32u);

  {
    const char *pcGood =
        "# version=0.2.0\n0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef  "
        "Yiwei-0.2.0.zip\n";
    uint8 au8BadBody[256];
    size_t uLen = strlen(pcGood);

    /* 主槽 0 签名通过 */
    crypto_ed25519_sign(au8Sig, au8Sk1, (const uint8 *)pcGood, uLen);
    YW_CHECK(DM_SUCCESS ==
             yw_updater_verify_sums(aau8Dual, (const uint8 *)pcGood, uLen, au8Sig, acVer));
    YW_CHECK(0 == strcmp(acVer, "0.2.0"));

    /* 冷备槽 1 签名同样通过 */
    crypto_ed25519_sign(au8Sig, au8Sk2, (const uint8 *)pcGood, uLen);
    YW_CHECK(DM_SUCCESS ==
             yw_updater_verify_sums(aau8Dual, (const uint8 *)pcGood, uLen, au8Sig, acVer));
    YW_CHECK(0 == strcmp(acVer, "0.2.0"));

    /* 篡改签名 1 字节拒签 */
    au8Sig[17] ^= 0x01u;
    YW_CHECK(YW_ERR_UPD_SIGNATURE ==
             yw_updater_verify_sums(aau8Dual, (const uint8 *)pcGood, uLen, au8Sig, acVer));
    au8Sig[17] ^= 0x01u;

    /* 篡改正文 1 字节拒签 */
    memcpy(au8BadBody, pcGood, uLen);
    au8BadBody[10] = '9';
    YW_CHECK(YW_ERR_UPD_SIGNATURE ==
             yw_updater_verify_sums(aau8Dual, au8BadBody, uLen, au8Sig, acVer));
  }

  /* 缺失 # version= 首行即使签名有效也必须拒签 */
  {
    const char *pcNoVer =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef  Yiwei-0.2.0.zip\n";
    crypto_ed25519_sign(au8Sig, au8Sk1, (const uint8 *)pcNoVer, strlen(pcNoVer));
    YW_CHECK(YW_ERR_UPD_SIGNATURE == yw_updater_verify_sums(aau8Dual, (const uint8 *)pcNoVer,
                                                            strlen(pcNoVer), au8Sig, acVer));
  }

  /* SemVer 严格比较与域名白名单 */
  YW_CHECK((DM_SUCCESS == yw_updater_semver_cmp("0.2.0", "0.1.9", &iCmp)) && (iCmp > 0));
  YW_CHECK((DM_SUCCESS == yw_updater_semver_cmp("0.1.0", "0.1.0", &iCmp)) && (0 == iCmp));
  YW_CHECK((DM_SUCCESS == yw_updater_semver_cmp("0.0.9", "0.1.0", &iCmp)) && (iCmp < 0));
  YW_CHECK(DM_SUCCESS != yw_updater_semver_cmp("v0.2.0", "0.1.0", &iCmp));

  YW_CHECK(DM_SUCCESS == yw_updater_check_url("https://api.github.com/repos/o/r/releases/latest"));
  YW_CHECK(DM_SUCCESS == yw_updater_check_url("https://github.com/o/r/releases/download/v0.2.0/a"));
  YW_CHECK(DM_SUCCESS == yw_updater_check_url("https://objects.githubusercontent.com/pkg.zip"));
  YW_CHECK(DM_SUCCESS ==
           yw_updater_check_url("https://release-assets.githubusercontent.com/pkg.zip"));
  YW_CHECK(DM_SUCCESS != yw_updater_check_url("http://github.com/o/r/a"));
  YW_CHECK(DM_SUCCESS != yw_updater_check_url("https://evil.example.com/pkg.zip"));
  YW_CHECK(DM_SUCCESS != yw_updater_check_url("https://127.0.0.1/pkg.zip"));
  return;
}

/* ==================== 2) 完整 8 态机、防重放降级、256KB SHA-256 删包与排空 75
 * ==================== */

typedef struct yw_mock_upd_http
{
  char acReleaseJson[4096];
  char acEtag[128];
  char acSums[1024];
  char acSigHex[130];
  uint8 au8SigRaw[64];
  bool_t bUseRawBinarySig;
  uint8 *pu8PkgData;
  size_t uPkgLen;
  bool_t bReturn304;
  bool_t bTamperPkg;
  bool_t bSlowCancel;
  bool_t bSawIfNoneMatch;
} yw_mock_upd_http_st;

static int yw__mock_upd_get(dm_in const yw_http_get_opt_st *pstOpt, dm_out uint8 *pu8RespOut,
                            dm_in size_t uRespCap, dm_out yw_http_resp_meta_st *pstMetaOut,
                            dm_io void *pvCtx)
{
  yw_mock_upd_http_st *pstM = (yw_mock_upd_http_st *)pvCtx;
  size_t uLen = 0u;

  memset(pstMetaOut, 0, sizeof(*pstMetaOut));
  if (NULL != pstOpt->pcIfNoneMatch)
  {
    pstM->bSawIfNoneMatch = DM_TRUE;
  }
  if (NULL != strstr(pstOpt->pcUrl, "/releases/latest"))
  {
    if (DM_TRUE == pstM->bReturn304)
    {
      pstMetaOut->i32HttpStatus = 304;
      pstMetaOut->uBodyLen = 0u;
      pu8RespOut[0] = 0u;
      return DM_SUCCESS;
    }
    pstMetaOut->i32HttpStatus = 200;
    (void)snprintf(pstMetaOut->acEtag, sizeof(pstMetaOut->acEtag), "%s", pstM->acEtag);
    uLen = strlen(pstM->acReleaseJson);
    if (uLen >= uRespCap)
    {
      return DM_OVERFLOW;
    }
    memcpy(pu8RespOut, pstM->acReleaseJson, uLen + 1u);
    pstMetaOut->uBodyLen = uLen;
    return DM_SUCCESS;
  }
  if (NULL != strstr(pstOpt->pcUrl, "SHA256SUMS.sig"))
  {
    pstMetaOut->i32HttpStatus = 200;
    if (DM_TRUE == pstM->bUseRawBinarySig)
    {
      if (64u > uRespCap)
      {
        return DM_OVERFLOW;
      }
      memcpy(pu8RespOut, pstM->au8SigRaw, 64u);
      pstMetaOut->uBodyLen = 64u;
      return DM_SUCCESS;
    }
    uLen = strlen(pstM->acSigHex);
    if (uLen >= uRespCap)
    {
      return DM_OVERFLOW;
    }
    memcpy(pu8RespOut, pstM->acSigHex, uLen + 1u);
    pstMetaOut->uBodyLen = uLen;
    return DM_SUCCESS;
  }
  if (NULL != strstr(pstOpt->pcUrl, "SHA256SUMS"))
  {
    pstMetaOut->i32HttpStatus = 200;
    uLen = strlen(pstM->acSums);
    if (uLen >= uRespCap)
    {
      return DM_OVERFLOW;
    }
    memcpy(pu8RespOut, pstM->acSums, uLen + 1u);
    pstMetaOut->uBodyLen = uLen;
    return DM_SUCCESS;
  }
  pstMetaOut->i32HttpStatus = 404;
  return DM_NOT_FOUND;
}

static int yw__mock_upd_dl(dm_in const yw_http_dl_opt_st *pstOpt, dm_io void *pvCtx)
{
  yw_mock_upd_http_st *pstM = (yw_mock_upd_http_st *)pvCtx;
  FILE *pstFp = NULL;
  size_t uOff = 0u;

  pstFp = fopen(pstOpt->pcDestPartPath, "wb");
  if (NULL == pstFp)
  {
    return DM_IO;
  }
  while (uOff < pstM->uPkgLen)
  {
    size_t uChunk = pstM->uPkgLen - uOff;
    uint8 au8Buf[4096];

    if (uChunk > sizeof(au8Buf))
    {
      uChunk = sizeof(au8Buf);
    }
    memcpy(au8Buf, pstM->pu8PkgData + uOff, uChunk);
    if ((DM_TRUE == pstM->bTamperPkg) && (0u == uOff))
    {
      au8Buf[0] ^= 0xFFu;
    }
    (void)fwrite(au8Buf, 1u, uChunk, pstFp);
    uOff += uChunk;
    if ((NULL != pstOpt->pfProg) && (0 != pstOpt->pfProg(uOff, pstM->uPkgLen, pstOpt->pvUser)))
    {
      (void)fclose(pstFp);
      return DM_FAILD;
    }
    if (DM_TRUE == pstM->bSlowCancel)
    {
      dm_sleep(15u);
    }
  }
  (void)fclose(pstFp);
  return DM_SUCCESS;
}

typedef struct yw_upd_watch
{
  int iDrainCalled;
  int iDrainExit;
  uint32 u32DrainMs;
  yw_upd_state_et eLastState;
} yw_upd_watch_st;

static void yw__on_upd_state(dm_in const yw_upd_info_st *pstInfo, dm_io void *pvUser)
{
  yw_upd_watch_st *pstW = (yw_upd_watch_st *)pvUser;
  pstW->eLastState = pstInfo->eState;
  return;
}

static void yw__on_upd_drain(dm_in int iExitCode, dm_in uint32 u32DrainMs, dm_io void *pvUser)
{
  yw_upd_watch_st *pstW = (yw_upd_watch_st *)pvUser;
  pstW->iDrainCalled = 1;
  pstW->iDrainExit = iExitCode;
  pstW->u32DrainMs = u32DrainMs;
  return;
}

static void yw__wait_upd_state(dm_io yw_updater_t *pstUpd, dm_in yw_upd_state_et eTarget,
                               dm_out yw_upd_info_st *pstInfo)
{
  uint32 u32I = 0u;
  for (u32I = 0u; u32I < 300u; u32I++)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    (void)yw_updater_get_info(pstUpd, pstInfo);
    if (eTarget == pstInfo->eState)
    {
      return;
    }
    dm_sleep(10u);
  }
  return;
}

static void yw__prepare_mock_release(dm_io yw_mock_upd_http_st *pstM, dm_in const char *pcVer,
                                     dm_in const char *pcJsonTag, dm_in const uint8 au8Sk[64])
{
  char acPkgName[128];
  char acPkgHash[65];
  uint8 au8Dig[32];
  uint8 au8Sig[64];
  uint32 u32Nonce = 0u;

  (void)snprintf(acPkgName, sizeof(acPkgName), "Yiwei-%s%s", pcVer, yw__test_plat_suffix());
  YW_CHECK(DM_OK == dm_sha256_buf(pstM->pu8PkgData, pstM->uPkgLen, au8Dig));
  YW_CHECK(DM_OK == dm_sha256_to_hex(au8Dig, acPkgHash, sizeof(acPkgHash)));

  /* 若测试 64B 原始二进制签名，构造一个自然包含 0x00 字节的合法 Ed25519 签名（回归 P0-1） */
  for (u32Nonce = 0u; u32Nonce < 256u; u32Nonce++)
  {
    if (0u == u32Nonce)
    {
      (void)snprintf(pstM->acSums, sizeof(pstM->acSums), "# version=%s\n%s  %s\n", pcVer, acPkgHash,
                     acPkgName);
    }
    else
    {
      (void)snprintf(pstM->acSums, sizeof(pstM->acSums), "# version=%s\n# nonce=%u\n%s  %s\n",
                     pcVer, (unsigned)u32Nonce, acPkgHash, acPkgName);
    }
    crypto_ed25519_sign(au8Sig, au8Sk, (const uint8 *)pstM->acSums, strlen(pstM->acSums));
    if ((DM_FALSE == pstM->bUseRawBinarySig) || (NULL != memchr(au8Sig, 0, sizeof(au8Sig))))
    {
      break;
    }
  }
  memcpy(pstM->au8SigRaw, au8Sig, sizeof(au8Sig));
  yw__sig_to_hex(au8Sig, pstM->acSigHex);
  (void)snprintf(pstM->acEtag, sizeof(pstM->acEtag), "W/\"v%s\"", pcVer);

  /* P1-3：ETag 仅通过 HTTP 响应头返回，不在 JSON body 中伪造 "etag" 字段 */
  (void)snprintf(pstM->acReleaseJson, sizeof(pstM->acReleaseJson),
                 "{\"tag_name\":\"%s\",\"body\":\"Release notes %s\","
                 "\"assets\":["
                 "{\"name\":\"SHA256SUMS\",\"browser_download_url\":"
                 "\"https://github.com/dm-mdz/yiwei/releases/download/v%s/SHA256SUMS\"},"
                 "{\"name\":\"SHA256SUMS.sig\",\"browser_download_url\":"
                 "\"https://github.com/dm-mdz/yiwei/releases/download/v%s/SHA256SUMS.sig\"},"
                 "{\"name\":\"%s\",\"browser_download_url\":"
                 "\"https://objects.githubusercontent.com/yiwei/%s\"}"
                 "]}",
                 pcJsonTag, pcVer, pcVer, pcVer, acPkgName, acPkgName);
  return;
}

static void yw__test_updater_state_machine(void)
{
  char acTmp[256] = {0};
  char acDir[512] = {0};
  size_t uLen = sizeof(acTmp);
  uint8 au8Seed0[32];
  uint8 au8Seed1[32];
  uint8 au8Sk0[64];
  uint8 au8Sk1[64];
  uint8 aau8Keys[2][32];
  yw_mock_upd_http_st stMock;
  yw_upd_http_ops_st stHttpOps;
  yw_upd_opt_st stOpt;
  yw_upd_watch_st stWatch;
  yw_upd_info_st stInfo;
  yw_updater_t *pstUpd = NULL;
  char acPartPath[576];

  YW_CHECK(0 == dm_os_tmpdir(acTmp, &uLen));
  (void)snprintf(acDir, sizeof(acDir), "%s/yiwei_w2b_upd_%d", acTmp, (int)dm_os_getpid());
  (void)dm_fs_rm_rf(acDir);

  memset(au8Seed0, 0x11, sizeof(au8Seed0));
  memset(au8Seed1, 0x22, sizeof(au8Seed1));
  crypto_ed25519_key_pair(au8Sk0, aau8Keys[0], au8Seed0);
  crypto_ed25519_key_pair(au8Sk1, aau8Keys[1], au8Seed1);

  memset(&stMock, 0, sizeof(stMock));
  /* 300 KB 安装包：跨越 256 KB 分块边界验证流式 dm/sha256.h */
  stMock.uPkgLen = 300u * 1024u;
  stMock.pu8PkgData = (uint8 *)dm_malloc(stMock.uPkgLen);
  YW_CHECK(NULL != stMock.pu8PkgData);
  memset(stMock.pu8PkgData, 0x5Au, stMock.uPkgLen);

  memset(&stWatch, 0, sizeof(stWatch));
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pcLocalVer = "0.1.0";
  stOpt.pcRepoSlug = "dm-mdz/yiwei";
  stOpt.pcUpdateDir = acDir;
  stOpt.pfOnState = yw__on_upd_state;
  stOpt.pfOnDrain = yw__on_upd_drain;
  stOpt.pvUser = &stWatch;
  YW_CHECK(DM_SUCCESS == yw_updater_create(&stOpt, &pstUpd));
  YW_CHECK(DM_SUCCESS == yw_updater_set_pubkeys(pstUpd, aau8Keys));
  YW_CHECK(DM_SUCCESS == yw_updater_set_debounce_ms(pstUpd, 0u));

  memset(&stHttpOps, 0, sizeof(stHttpOps));
  stHttpOps.pfGet = yw__mock_upd_get;
  stHttpOps.pfDownload = yw__mock_upd_dl;
  stHttpOps.pvCtx = &stMock;
  YW_CHECK(DM_SUCCESS == yw_updater_set_http_ops(pstUpd, &stHttpOps));

  /* 1) TC-SEC-09 抗重放降级：JSON 伪造 v9.9.9，但已签名 SHA256SUMS 为 # version=0.1.0 -> DOWNGRADE
   */
  yw__prepare_mock_release(&stMock, "0.1.0", "v9.9.9", au8Sk0);
  YW_CHECK(DM_SUCCESS == yw_updater_check_now(pstUpd, DM_TRUE));
  yw__wait_upd_state(pstUpd, YW_UPD_ERROR, &stInfo);
  YW_CHECK(YW_UPD_ERROR == stInfo.eState);
  YW_CHECK(YW_ERR_UPD_DOWNGRADE == stInfo.i32ErrCode);

  /* 1b) P1-4：已是最新版（tag_name=v0.1.0 且签名 version=0.1.0 == local 0.1.0）-> 静默回 IDLE 0
   * 误报
   */
  yw__prepare_mock_release(&stMock, "0.1.0", "v0.1.0", au8Sk0);
  YW_CHECK(DM_SUCCESS == yw_updater_check_now(pstUpd, DM_TRUE));
  yw__wait_upd_state(pstUpd, YW_UPD_IDLE, &stInfo);
  YW_CHECK(YW_UPD_IDLE == stInfo.eState);
  YW_CHECK(DM_SUCCESS == stInfo.i32ErrCode);

  /* 2) P0-1 + 双槽轮换：冷备槽 1 签发含 0x00 字节的 64B 原始二进制 Ed25519 签名 -> AVAILABLE */
  stMock.bUseRawBinarySig = DM_TRUE;
  yw__prepare_mock_release(&stMock, "0.2.0", "v0.2.0", au8Sk1);
  YW_CHECK(NULL != memchr(stMock.au8SigRaw, 0, sizeof(stMock.au8SigRaw)));
  YW_CHECK(DM_SUCCESS == yw_updater_check_now(pstUpd, DM_TRUE));
  yw__wait_upd_state(pstUpd, YW_UPD_AVAILABLE, &stInfo);
  YW_CHECK(YW_UPD_AVAILABLE == stInfo.eState);
  YW_CHECK(0 == strcmp(stInfo.acRemoteVer, "0.2.0"));
  stMock.bUseRawBinarySig = DM_FALSE;

  /* 3) P1-3：手动 30s 防抖与真实 HTTP 头 ETag 304 零流量，且 304 保留 AVAILABLE 不清零 */
  YW_CHECK(DM_SUCCESS == yw_updater_set_debounce_ms(pstUpd, 30000u));
  YW_CHECK(DM_BUSY == yw_updater_check_now(pstUpd, DM_TRUE));
  YW_CHECK(DM_SUCCESS == yw_updater_set_debounce_ms(pstUpd, 0u));
  stMock.bReturn304 = DM_TRUE;
  YW_CHECK(DM_SUCCESS == yw_updater_check_now(pstUpd, DM_TRUE));
  /* 等待 CHECKING 结束并回落至保留的 AVAILABLE */
  yw__wait_upd_state(pstUpd, YW_UPD_AVAILABLE, &stInfo);
  YW_CHECK(YW_UPD_AVAILABLE == stInfo.eState);
  YW_CHECK(0 == strcmp(stInfo.acRemoteVer, "0.2.0"));
  YW_CHECK(DM_TRUE == stMock.bSawIfNoneMatch);
  stMock.bReturn304 = DM_FALSE;

  /* 4) 重新检出 0.2.0 并下载篡改包 -> ERROR (YW_ERR_UPD_SIGNATURE) 且 .part 自动删干净 */
  YW_CHECK(DM_SUCCESS == yw_updater_check_now(pstUpd, DM_TRUE));
  yw__wait_upd_state(pstUpd, YW_UPD_AVAILABLE, &stInfo);
  stMock.bTamperPkg = DM_TRUE;
  YW_CHECK(DM_SUCCESS == yw_updater_download(pstUpd));
  yw__wait_upd_state(pstUpd, YW_UPD_ERROR, &stInfo);
  YW_CHECK(YW_UPD_ERROR == stInfo.eState);
  YW_CHECK(YW_ERR_UPD_SIGNATURE == stInfo.i32ErrCode);
  (void)snprintf(acPartPath, sizeof(acPartPath), "%s/Yiwei-0.2.0%s.part", acDir,
                 yw__test_plat_suffix());
#if !defined(_WIN32)
  YW_CHECK(0 != access(acPartPath, F_OK));
#endif
  stMock.bTamperPkg = DM_FALSE;

  /* 5) 下载中途取消 -> 退回 AVAILABLE 且 .part 被删除 */
  YW_CHECK(DM_SUCCESS == yw_updater_check_now(pstUpd, DM_TRUE));
  yw__wait_upd_state(pstUpd, YW_UPD_AVAILABLE, &stInfo);
  stMock.bSlowCancel = DM_TRUE;
  YW_CHECK(DM_SUCCESS == yw_updater_download(pstUpd));
  dm_sleep(40u);
  YW_CHECK(DM_SUCCESS == yw_updater_cancel(pstUpd));
  yw__wait_upd_state(pstUpd, YW_UPD_AVAILABLE, &stInfo);
  YW_CHECK(YW_UPD_AVAILABLE == stInfo.eState);
#if !defined(_WIN32)
  YW_CHECK(0 != access(acPartPath, F_OK));
#endif
  stMock.bSlowCancel = DM_FALSE;

  /* 6) 完整验签通过 -> READY_TO_APPLY -> P1-5 软链拒验 -> prepare_apply 触发 pfOnDrain(75, 3000) */
  YW_CHECK(DM_SUCCESS == yw_updater_download(pstUpd));
  yw__wait_upd_state(pstUpd, YW_UPD_READY_TO_APPLY, &stInfo);
  YW_CHECK(YW_UPD_READY_TO_APPLY == stInfo.eState);
  YW_CHECK('\0' != stInfo.acVerifiedPkgPath[0]);
#if !defined(_WIN32)
  {
    char acLinkPath[576];
    uint8 au8Dig[32];
    char acHex[65];

    (void)snprintf(acLinkPath, sizeof(acLinkPath), "%s/symlink_pkg.zip", acDir);
    (void)unlink(acLinkPath);
    YW_CHECK(0 == symlink(stInfo.acVerifiedPkgPath, acLinkPath));
    YW_CHECK(DM_OK == dm_sha256_buf(stMock.pu8PkgData, stMock.uPkgLen, au8Dig));
    YW_CHECK(DM_OK == dm_sha256_to_hex(au8Dig, acHex, sizeof(acHex)));
    YW_CHECK(DM_SUCCESS != yw_updater_verify_pkg_sha256(acLinkPath, acHex));
    (void)unlink(acLinkPath);
  }
#endif
  YW_CHECK(DM_SUCCESS == yw_updater_prepare_apply(pstUpd));
  YW_CHECK(1 == stWatch.iDrainCalled);
  YW_CHECK(DM_EXIT_RESTART == stWatch.iDrainExit);
  YW_CHECK(75 == stWatch.iDrainExit);
  YW_CHECK(3000u == stWatch.u32DrainMs);

  yw_updater_destroy(pstUpd);
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  dm_free(stMock.pu8PkgData);
  (void)dm_fs_rm_rf(acDir);
  return;
}

/* ==================== 3) 真实 daemon IPC 触发 YW_OP_UPDATER_APPLY 退出码 75
 * ==================== */

typedef struct yw_upd_ipc_ctx
{
  yw_daemon_t *pstDaemon;
  dm_conn_id_t u64Conn;
  int iApplyOk;
} yw_upd_ipc_ctx_st;

static void yw__upd_ipc_on_apply(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  yw_upd_ipc_ctx_st *pstC = (yw_upd_ipc_ctx_st *)pvUser;
  pstC->iApplyOk = (DM_SUCCESS == pstResp->i32Status) ? 1 : 0;
  return;
}

static void yw__upd_ipc_on_conn(dm_in dm_link_conn_ev_et eEv, dm_in dm_conn_id_t u64Cid,
                                dm_in int iErr, dm_io void *pvUser)
{
  yw_upd_ipc_ctx_st *pstC = (yw_upd_ipc_ctx_st *)pvUser;
  dm_link_req_opt_st stReq;

  (void)iErr;
  if ((DM_LINK_EV_OPEN != eEv) || (dm_link_conn_user_get(u64Cid) != (void *)9))
  {
    return;
  }
  pstC->u64Conn = u64Cid;
  memset(&stReq, 0, sizeof(stReq));
  stReq.u64ConnID = u64Cid;
  stReq.u16OpID = YW_OP_UPDATER_APPLY;
  stReq.u32TimeoutMs = 3000u;
  stReq.pfOnResp = yw__upd_ipc_on_apply;
  stReq.pvUser = pstC;
  (void)dm_link_request(&stReq);
  return;
}

static void yw__test_updater_daemon_exit75(void)
{
  char acTmp[256] = {0};
  char acDir[512] = {0};
  char acSock[576] = {0};
  size_t uLen = sizeof(acTmp);
  uint8 au8Seed[32];
  uint8 au8Sk[64];
  uint8 aau8Keys[2][32];
  yw_mock_upd_http_st stMock;
  yw_upd_http_ops_st stHttpOps;
  yw_daemon_opt_st stOpt;
  yw_upd_ipc_ctx_st stCtx;
  yw_upd_info_st stInfo;
  yw_updater_t *pstUpd = NULL;
  int iExit = 0;

  YW_CHECK(0 == dm_os_tmpdir(acTmp, &uLen));
  (void)snprintf(acDir, sizeof(acDir), "%s/yiwei_w2b_upd_ipc_%d", acTmp, (int)dm_os_getpid());
  (void)dm_fs_rm_rf(acDir);
#if defined(_WIN32)
  (void)snprintf(acSock, sizeof(acSock), "\\\\.\\pipe\\yiwei_upd_ipc_%d", (int)dm_os_getpid());
#else
  (void)snprintf(acSock, sizeof(acSock), "%s/yiwei.sock", acDir);
#endif

  memset(au8Seed, 0x33, sizeof(au8Seed));
  memset(aau8Keys, 0, sizeof(aau8Keys));
  crypto_ed25519_key_pair(au8Sk, aau8Keys[0], au8Seed);

  memset(&stMock, 0, sizeof(stMock));
  stMock.uPkgLen = 8192u;
  stMock.pu8PkgData = (uint8 *)dm_malloc(stMock.uPkgLen);
  memset(stMock.pu8PkgData, 0xA5u, stMock.uPkgLen);
  yw__prepare_mock_release(&stMock, "0.3.0", "v0.3.0", au8Sk);

  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pcDataDir = acDir;
  stOpt.pcIpcPath = acSock;
  stOpt.bInstallSignals = DM_FALSE;
  stOpt.bStartUpdaterSchedule = DM_FALSE;

  memset(&stCtx, 0, sizeof(stCtx));
  YW_CHECK(DM_SUCCESS == yw_daemon_start(&stOpt, &stCtx.pstDaemon));
  pstUpd = yw_daemon_updater(stCtx.pstDaemon);
  YW_CHECK(NULL != pstUpd);
  YW_CHECK(DM_SUCCESS == yw_updater_set_pubkeys(pstUpd, aau8Keys));
  YW_CHECK(DM_SUCCESS == yw_updater_set_debounce_ms(pstUpd, 0u));
  memset(&stHttpOps, 0, sizeof(stHttpOps));
  stHttpOps.pfGet = yw__mock_upd_get;
  stHttpOps.pfDownload = yw__mock_upd_dl;
  stHttpOps.pvCtx = &stMock;
  YW_CHECK(DM_SUCCESS == yw_updater_set_http_ops(pstUpd, &stHttpOps));

  YW_CHECK(DM_SUCCESS == yw_updater_check_now(pstUpd, DM_TRUE));
  yw__wait_upd_state(pstUpd, YW_UPD_AVAILABLE, &stInfo);
  YW_CHECK(DM_SUCCESS == yw_updater_download(pstUpd));
  yw__wait_upd_state(pstUpd, YW_UPD_READY_TO_APPLY, &stInfo);
  YW_CHECK(YW_UPD_READY_TO_APPLY == stInfo.eState);

  dm_link_conn_cb_set(yw__upd_ipc_on_conn, &stCtx);
#if defined(_WIN32)
  dm_sleep(25u);
#endif
  YW_CHECK(DM_SUCCESS == dm_link_dial(DM_LINK_PROTO_IPC, acSock, 0u, (void *)9));
  iExit = yw_daemon_run(stCtx.pstDaemon);
  yw_daemon_destroy(stCtx.pstDaemon);

  YW_CHECK(1 == stCtx.iApplyOk);
  YW_CHECK(75 == iExit);

  dm_free(stMock.pu8PkgData);
  (void)dm_fs_rm_rf(acDir);
  return;
}

int main(void)
{
  dm_mem_tag_stat_st stStat;

  dm_mem_tag_init();
  yw__test_rfc8032_and_dual_slot();
  yw__test_updater_state_machine();
  yw__test_updater_daemon_exit75();

  dm_mem_tag_stat(YW_MEM_TAG_UPDATER, &stStat);
  YW_CHECK(0u == stStat.u64LiveBlocks);
  dm_mem_tag_stat(DM_MEM_TAG_SCENARIO, &stStat);
  YW_CHECK(0u == stStat.u64LiveBlocks);
  YW_CHECK(0u == dm_mem_bad_free_count());

  printf("[test_updater] passed=%d failed=%d\n", g_iPass, g_iFail);
  return (0 == g_iFail) ? 0 : 1;
}
