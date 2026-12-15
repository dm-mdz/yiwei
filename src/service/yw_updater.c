/**
 ******************************************************************************
 * @file    yw_updater.c
 * @brief   GitHub Releases 12h 调度、双槽 Ed25519 抗回放验签、SHA-256 删包与排空 75 实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.svc.updater"
#include "yw_updater.h"
#include "../common/yw_str_util.h"
#include "../common/yw_yyjson_alc.h"
#include "../plat/yw_plat_path.h"
#include "../plat/yw_plat_proc.h"
#include "yw_cfg.h"
#include <dm.h>
#include <dm/fs_util.h>
#include <dm/log.h>
#include <dm/mem.h>
#include <dm/sha256.h>
#include <dm/sys_proto.h>
#include <monocypher-ed25519.h>
#include <yyjson.h>

#include <stdio.h>  /* FILE / fopen / fread / fclose / snprintf */
#include <string.h> /* memcmp / memcpy / memset / strcmp / strlen / strncmp / strstr */

#define YW__UPD_PATH_MAX 512u
#define YW__UPD_URL_MAX 512u
#define YW__UPD_JSON_CAP ((size_t)128u * 1024u)
#define YW__UPD_SUMS_CAP ((size_t)64u * 1024u)
#define YW__UPD_SIG_BUF_CAP 256u
#define YW__UPD_DIR_MODE 0700

/* 官方 GitHub Releases 4 域名严格白名单（防开放重定向与非官方源劫持） */
static const char *const g_apcUpdAllowHosts[4] = {
    "api.github.com",
    "github.com",
    "objects.githubusercontent.com",
    "release-assets.githubusercontent.com",
};

/* 双槽固化官方发布 Ed25519 公钥（槽 0=生产主公钥，槽 1=离线冷备轮换公钥，D-17） */
static const uint8 g_aau8DefaultReleasePubKeys[2][YW_UPD_ED25519_PUB_LEN] = {
    {0x42u, 0xCCu, 0x1Fu, 0xBCu, 0x9Cu, 0x06u, 0x8Bu, 0x10u, 0xDCu, 0x46u, 0x53u,
     0xEDu, 0x8Fu, 0x69u, 0x50u, 0x0Cu, 0x50u, 0x1Au, 0x00u, 0x41u, 0xB7u, 0x63u,
     0x93u, 0x7Bu, 0xD2u, 0xB0u, 0x97u, 0xBDu, 0x85u, 0x9Cu, 0x01u, 0x1Fu},
    {0x30u, 0x78u, 0x4Eu, 0xDBu, 0xF9u, 0x8Du, 0x78u, 0x4Au, 0x94u, 0x4Eu, 0x2Cu,
     0x67u, 0xEAu, 0xA2u, 0x10u, 0xF0u, 0x6Cu, 0x26u, 0x36u, 0xDDu, 0xDBu, 0xD7u,
     0xE0u, 0x81u, 0x15u, 0x6Bu, 0x46u, 0xACu, 0x0Fu, 0x55u, 0x0Du, 0x12u},
};

typedef enum yw__upd_job_kind
{
  YW__UPD_JOB_NONE = 0,
  YW__UPD_JOB_CHECK = 1,
  YW__UPD_JOB_DOWNLOAD = 2
} yw__upd_job_kind_et;

struct yw_updater
{
  char acRepoSlug[128];
  char acUpdateDir[YW__UPD_PATH_MAX];
  char acEtag[128];
  char acPkgName[128];
  char acPkgUrl[YW__UPD_URL_MAX];
  char acPkgSha256[65];

  uint8 aau8PubKeys[2][YW_UPD_ED25519_PUB_LEN];
  yw_upd_http_ops_st stHttp;
  yw_upd_state_cb pfOnState;
  yw_upd_drain_cb pfOnDrain;
  void *pvUser;

  uint32 u32DebounceMs;
  uint64 u64LastManualMs;

  yw_upd_state_et ePreCheckState;
  yw_plat_file_id_st stVerifiedFileId;
  yw_upd_info_st stInfo;

  dm_thread_t stWorker;
  dm_mutex_t stLock;
  dm_cond_t stCond;
  dm_async_st *pstNotifyAsync;
  dm_timer_st *pstSchedTimer;

  yw__upd_job_kind_et ePendingJob;
  uint8 u8Busy;
  uint8 u8Cancel;
  uint8 u8Stop;
  uint8 u8Dirty;
  uint8 u8LockInited;
  uint8 u8CondInited;
  uint8 u8ThreadStarted;
};

static void yw__upd_on_handle_close(dm_io dm_handle_st *pstHandle)
{
  dm_free_tag(pstHandle);
  return;
}

static bool_t yw__upd_has_traversal(dm_in const char *pcPath)
{
  const char *pcP = pcPath;

  while ('\0' != *pcP)
  {
    if (('.' == pcP[0]) && ('.' == pcP[1]) &&
        (('\0' == pcP[2]) || ('/' == pcP[2]) || ('\\' == pcP[2])))
    {
      if ((pcP == pcPath) || ('/' == pcP[-1]) || ('\\' == pcP[-1]))
      {
        return DM_TRUE;
      }
    }
    pcP++;
  }
  return DM_FALSE;
}

static void yw__upd_unlink_file(dm_in const char *pcPath)
{
  dm_fs_st stReq;

  if ((NULL == pcPath) || ('\0' == pcPath[0]))
  {
    return;
  }
  memset(&stReq, 0, sizeof(stReq));
  (void)dm_fs_unlink(NULL, &stReq, pcPath, NULL);
  dm_fs_req_cleanup(&stReq);
  return;
}

static uint64 yw__upd_unix_now(void)
{
  dm_timeval64_st stTv;

  memset(&stTv, 0, sizeof(stTv));
  if (0 == dm_gettimeofday(&stTv))
  {
    return (stTv.tv_sec > 0) ? (uint64)stTv.tv_sec : 0u;
  }
  return 0u;
}

/* ==================== SemVer、白名单、Ed25519 双槽与 SHA-256 纯验证原语 ==================== */

static int yw__upd_parse_semver(dm_in const char *pcVer, dm_out uint32 au32Out[3])
{
  const char *pcP = pcVer;
  uint32 u32Part = 0u;

  if ((NULL == pcVer) || ('\0' == pcVer[0]))
  {
    return DM_INVALID;
  }
  for (u32Part = 0u; u32Part < 3u; u32Part++)
  {
    uint32 u32Val = 0u;
    uint32 u32Digits = 0u;

    while ((*pcP >= '0') && (*pcP <= '9'))
    {
      if (u32Val > 100000000u)
      {
        return DM_RANGE;
      }
      u32Val = (u32Val * 10u) + (uint32)(*pcP - '0');
      u32Digits++;
      pcP++;
    }
    if (0u == u32Digits)
    {
      return DM_INVALID;
    }
    au32Out[u32Part] = u32Val;
    if (u32Part < 2u)
    {
      if ('.' != *pcP)
      {
        return DM_INVALID;
      }
      pcP++;
    }
  }
  if ('\0' != *pcP)
  {
    return DM_INVALID;
  }
  return DM_SUCCESS;
}

int yw_updater_semver_cmp(dm_in const char *pcA, dm_in const char *pcB, dm_out int *piCmpOut)
{
  uint32 au32A[3];
  uint32 au32B[3];
  uint32 u32I = 0u;

  if ((NULL == pcA) || (NULL == pcB) || (NULL == piCmpOut))
  {
    return DM_INVALID;
  }
  if ((DM_SUCCESS != yw__upd_parse_semver(pcA, au32A)) ||
      (DM_SUCCESS != yw__upd_parse_semver(pcB, au32B)))
  {
    return DM_INVALID;
  }
  for (u32I = 0u; u32I < 3u; u32I++)
  {
    if (au32A[u32I] < au32B[u32I])
    {
      *piCmpOut = -1;
      return DM_SUCCESS;
    }
    if (au32A[u32I] > au32B[u32I])
    {
      *piCmpOut = 1;
      return DM_SUCCESS;
    }
  }
  *piCmpOut = 0;
  return DM_SUCCESS;
}

int yw_updater_check_url(dm_in const char *pcUrl)
{
  return yw_plat_http_check_url(pcUrl, g_apcUpdAllowHosts, 4u);
}

static bool_t yw__upd_key_nonzero(dm_in const uint8 au8Key[YW_UPD_ED25519_PUB_LEN])
{
  uint32 u32I = 0u;
  uint8 u8Or = 0u;

  for (u32I = 0u; u32I < YW_UPD_ED25519_PUB_LEN; u32I++)
  {
    u8Or |= au8Key[u32I];
  }
  return (0u != u8Or) ? DM_TRUE : DM_FALSE;
}

int yw_updater_verify_sums(dm_in const uint8 aau8PubKeys[2][YW_UPD_ED25519_PUB_LEN],
                           dm_in const uint8 *pu8Sums, dm_in size_t uSumsLen,
                           dm_in const uint8 au8Sig[YW_UPD_ED25519_SIG_LEN], dm_out char *pcVerOut)
{
  static const char s_acPrefix[] = "# version=";
  const size_t uPrefixLen = sizeof(s_acPrefix) - 1u;
  bool_t bVerified = DM_FALSE;
  uint32 u32Slot = 0u;
  size_t uLineEnd = 0u;
  size_t uVerLen = 0u;
  uint32 au32Parsed[3];

  if ((NULL == aau8PubKeys) || (NULL == pu8Sums) || (0u == uSumsLen) || (NULL == au8Sig) ||
      (NULL == pcVerOut))
  {
    return DM_INVALID;
  }
  pcVerOut[0] = '\0';

  /* ① 严格先完成双槽 Ed25519 验签（命中主槽 0 或冷备轮换槽 1 均可） */
  for (u32Slot = 0u; u32Slot < 2u; u32Slot++)
  {
    if (DM_FALSE == yw__upd_key_nonzero(aau8PubKeys[u32Slot]))
    {
      continue;
    }
    if (0 == crypto_ed25519_check(au8Sig, aau8PubKeys[u32Slot], pu8Sums, uSumsLen))
    {
      bVerified = DM_TRUE;
      break;
    }
  }
  if (DM_FALSE == bVerified)
  {
    return YW_ERR_UPD_SIGNATURE;
  }

  /* ② 再从已验签通过的 SHA256SUMS 原始字节流首行严格解析 # version=<X.Y.Z> */
  if ((uSumsLen <= uPrefixLen) || (0 != memcmp(pu8Sums, s_acPrefix, uPrefixLen)))
  {
    return YW_ERR_UPD_SIGNATURE;
  }
  uLineEnd = uPrefixLen;
  while ((uLineEnd < uSumsLen) && ('\n' != pu8Sums[uLineEnd]) && ('\r' != pu8Sums[uLineEnd]))
  {
    uLineEnd++;
  }
  uVerLen = uLineEnd - uPrefixLen;
  if ((0u == uVerLen) || (uVerLen >= 32u))
  {
    return YW_ERR_UPD_SIGNATURE;
  }
  memcpy(pcVerOut, pu8Sums + uPrefixLen, uVerLen);
  pcVerOut[uVerLen] = '\0';

  if (DM_SUCCESS != yw__upd_parse_semver(pcVerOut, au32Parsed))
  {
    pcVerOut[0] = '\0';
    return YW_ERR_UPD_SIGNATURE;
  }
  return DM_SUCCESS;
}

static bool_t yw__upd_is_hex64(dm_in const char *pcStr)
{
  size_t uI = 0u;

  if (NULL == pcStr)
  {
    return DM_FALSE;
  }
  for (uI = 0u; uI < 64u; uI++)
  {
    char cCh = pcStr[uI];
    bool_t bOk =
        (((cCh >= '0') && (cCh <= '9')) || ((cCh >= 'a') && (cCh <= 'f'))) ? DM_TRUE : DM_FALSE;
    if (DM_FALSE == bOk)
    {
      return DM_FALSE;
    }
  }
  return ('\0' == pcStr[64]) ? DM_TRUE : DM_FALSE;
}

static int yw__upd_verify_pkg_with_id(dm_in const char *pcPkgPath, dm_in const char *pcExpectedHex,
                                      dm_out yw_plat_file_id_st *pstIdOut)
{
  yw_plat_file_id_st stId;
  char acActualHex[DM_SHA256_HEX_SIZE];
  int iRc = DM_SUCCESS;

  if ((NULL == pcPkgPath) || ('\0' == pcPkgPath[0]) ||
      (DM_FALSE == yw__upd_is_hex64(pcExpectedHex)))
  {
    return DM_INVALID;
  }
  memset(&stId, 0, sizeof(stId));
  iRc = yw_plat_proc_sha256_file_safe(pcPkgPath, &stId, acActualHex);
  if (DM_SUCCESS != iRc)
  {
    if ((DM_PERM == iRc) || (DM_IO == iRc))
    {
      yw__upd_unlink_file(pcPkgPath);
      return YW_ERR_UPD_SIGNATURE;
    }
    return iRc;
  }
  if (0 != memcmp(acActualHex, pcExpectedHex, 64u))
  {
    DM_LOG_ERROR("update package sha256 mismatch, unlinking %s", pcPkgPath);
    yw__upd_unlink_file(pcPkgPath);
    return YW_ERR_UPD_SIGNATURE;
  }
  if (NULL != pstIdOut)
  {
    *pstIdOut = stId;
  }
  return DM_SUCCESS;
}

int yw_updater_verify_pkg_sha256(dm_in const char *pcPkgPath, dm_in const char *pcExpectedHex)
{
  return yw__upd_verify_pkg_with_id(pcPkgPath, pcExpectedHex, NULL);
}

/* ==================== 后台线程状态推送、GitHub 解析与验签下载 ==================== */

static void yw__upd_signal_state(dm_io yw_updater_t *pstUpd)
{
  dm_async_st *pstAsync = NULL;

  dm_mutex_lock(&pstUpd->stLock);
  pstUpd->u8Dirty = 1u;
  pstAsync = pstUpd->pstNotifyAsync;
  dm_mutex_unlock(&pstUpd->stLock);
  if (NULL != pstAsync)
  {
    (void)dm_async_send(pstAsync);
  }
  return;
}

static void yw__upd_set_state(dm_io yw_updater_t *pstUpd, dm_in yw_upd_state_et eState,
                              dm_in int32 i32Err)
{
  dm_mutex_lock(&pstUpd->stLock);
  pstUpd->stInfo.eState = eState;
  pstUpd->stInfo.i32ErrCode = i32Err;
  pstUpd->u8Dirty = 1u;
  dm_mutex_unlock(&pstUpd->stLock);
  yw__upd_signal_state(pstUpd);
  return;
}

static void yw__upd_on_notify_async(dm_io dm_async_st *pstAsync)
{
  yw_updater_t *pstUpd = (yw_updater_t *)pstAsync->data;
  yw_upd_info_st stSnap;
  yw_upd_state_cb pfCb = NULL;
  void *pvUser = NULL;
  uint8 u8Fire = 0u;

  if (NULL == pstUpd)
  {
    return;
  }
  dm_mutex_lock(&pstUpd->stLock);
  if (0u != pstUpd->u8Dirty)
  {
    pstUpd->u8Dirty = 0u;
    stSnap = pstUpd->stInfo;
    pfCb = pstUpd->pfOnState;
    pvUser = pstUpd->pvUser;
    u8Fire = 1u;
  }
  dm_mutex_unlock(&pstUpd->stLock);

  if ((0u != u8Fire) && (NULL != pfCb))
  {
    pfCb(&stSnap, pvUser);
  }
  return;
}

static int yw__upd_http_get(dm_io yw_updater_t *pstUpd, dm_in const char *pcUrl,
                            dm_in const char *pcEtag, dm_out uint8 *pu8RespOut,
                            dm_in size_t uRespCap, dm_out yw_http_resp_meta_st *pstMetaOut)
{
  yw_http_get_opt_st stOpt;
  yw_upd_http_ops_st stOps;
  int iRc = yw_updater_check_url(pcUrl);

  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pcUrl = pcUrl;
  stOpt.pcIfNoneMatch = pcEtag;
  stOpt.ppcAllowHost = g_apcUpdAllowHosts;
  stOpt.u32AllowHostCnt = 4u;
  stOpt.u32TimeoutMs = YW_PLAT_HTTP_TIMEOUT_DEFAULT_MS;

  dm_mutex_lock(&pstUpd->stLock);
  stOps = pstUpd->stHttp;
  dm_mutex_unlock(&pstUpd->stLock);

  if (NULL != stOps.pfGet)
  {
    return stOps.pfGet(&stOpt, pu8RespOut, uRespCap, pstMetaOut, stOps.pvCtx);
  }
  return yw_plat_http_get_ex(&stOpt, pu8RespOut, uRespCap, pstMetaOut);
}

static const char *yw__upd_platform_suffix(void)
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

static int yw__upd_find_pkg_hash(dm_in const char *pcSums, dm_in const char *pcPkgName,
                                 dm_out char acHexOut[65])
{
  const char *pcLine = pcSums;
  size_t uPkgLen = strlen(pcPkgName);

  acHexOut[0] = '\0';
  while ('\0' != *pcLine)
  {
    const char *pcNl = strchr(pcLine, '\n');
    size_t uLineLen = (NULL != pcNl) ? (size_t)(pcNl - pcLine) : strlen(pcLine);

    if ((uLineLen > 0u) && ('\r' == pcLine[uLineLen - 1u]))
    {
      uLineLen--;
    }
    if ((uLineLen == (64u + 2u + uPkgLen)) && (' ' == pcLine[64]) && (' ' == pcLine[65]) &&
        (0 == memcmp(pcLine + 66, pcPkgName, uPkgLen)))
    {
      memcpy(acHexOut, pcLine, 64u);
      acHexOut[64] = '\0';
      return (DM_TRUE == yw__upd_is_hex64(acHexOut)) ? DM_SUCCESS : YW_ERR_UPD_SIGNATURE;
    }
    if (NULL == pcNl)
    {
      break;
    }
    pcLine = pcNl + 1;
  }
  return YW_ERR_UPD_SIGNATURE;
}

typedef struct yw__upd_release_assets
{
  char acTagVer[32];
  char acSumsUrl[YW__UPD_URL_MAX];
  char acSigUrl[YW__UPD_URL_MAX];
  char acPkgUrl[YW__UPD_URL_MAX];
  char acPkgName[128];
  char acNotes[2048];
} yw__upd_release_assets_st;

static int yw__upd_parse_release_json(dm_in const char *pcJson, dm_in size_t uJsonLen,
                                      dm_out yw__upd_release_assets_st *pstOut)
{
  yyjson_alc stAlc;
  yyjson_doc *pstDoc = NULL;
  yyjson_val *pstRoot = NULL;
  yyjson_val *pstTag = NULL;
  yyjson_val *pstBody = NULL;
  yyjson_val *pstAssets = NULL;
  size_t uIdx = 0u;
  size_t uMax = 0u;
  yyjson_val *pstItem = NULL;
  const char *pcPlatSuffix = yw__upd_platform_suffix();
  size_t uSuffLen = strlen(pcPlatSuffix);

  memset(pstOut, 0, sizeof(*pstOut));
  yw_yyjson_alc_init(&stAlc, YW_MEM_TAG_UPDATER);

  pstDoc = yyjson_read_opts((char *)(uintptr_t)pcJson, uJsonLen, 0u, &stAlc, NULL);
  if (NULL == pstDoc)
  {
    return DM_INVALID;
  }
  pstRoot = yyjson_doc_get_root(pstDoc);
  pstTag = yyjson_obj_get(pstRoot, "tag_name");
  if ((NULL != pstTag) && (NULL != yyjson_get_str(pstTag)))
  {
    const char *pcTag = yyjson_get_str(pstTag);
    if (('v' == pcTag[0]) || ('V' == pcTag[0]))
    {
      pcTag++;
    }
    yw_str_copy(pstOut->acTagVer, sizeof(pstOut->acTagVer), pcTag);
  }
  pstBody = yyjson_obj_get(pstRoot, "body");
  if ((NULL != pstBody) && (NULL != yyjson_get_str(pstBody)))
  {
    yw_str_copy(pstOut->acNotes, sizeof(pstOut->acNotes), yyjson_get_str(pstBody));
  }
  pstAssets = yyjson_obj_get(pstRoot, "assets");
  if ((NULL == pstAssets) || (!yyjson_is_arr(pstAssets)))
  {
    yyjson_doc_free(pstDoc);
    return DM_NOT_FOUND;
  }

  yyjson_arr_foreach(pstAssets, uIdx, uMax, pstItem)
  {
    const char *pcName = yyjson_get_str(yyjson_obj_get(pstItem, "name"));
    const char *pcUrl = yyjson_get_str(yyjson_obj_get(pstItem, "browser_download_url"));
    size_t uNameLen = 0u;

    if ((NULL == pcName) || (NULL == pcUrl))
    {
      continue;
    }
    uNameLen = strlen(pcName);
    if (0 == strcmp(pcName, "SHA256SUMS"))
    {
      yw_str_copy(pstOut->acSumsUrl, sizeof(pstOut->acSumsUrl), pcUrl);
    }
    else if (0 == strcmp(pcName, "SHA256SUMS.sig"))
    {
      yw_str_copy(pstOut->acSigUrl, sizeof(pstOut->acSigUrl), pcUrl);
    }
    else if ((uNameLen > uSuffLen) && (0 == strncmp(pcName, "Yiwei-", 6u)) &&
             (0 == strcmp(pcName + (uNameLen - uSuffLen), pcPlatSuffix)))
    {
      yw_str_copy(pstOut->acPkgName, sizeof(pstOut->acPkgName), pcName);
      yw_str_copy(pstOut->acPkgUrl, sizeof(pstOut->acPkgUrl), pcUrl);
    }
  }
  yyjson_doc_free(pstDoc);

  if (('\0' == pstOut->acSumsUrl[0]) || ('\0' == pstOut->acSigUrl[0]) ||
      ('\0' == pstOut->acPkgUrl[0]))
  {
    return DM_NOT_FOUND;
  }
  return DM_SUCCESS;
}

static int yw__upd_decode_sig(dm_in const uint8 *pu8Raw, dm_in size_t uRawLen,
                              dm_out uint8 au8SigOut[YW_UPD_ED25519_SIG_LEN])
{
  size_t uI = 0u;

  /* P0-1：按精确字节数解析 64B 原始二进制签名（允许含 0x00）或 128 字符十六进制签名 */
  if (YW_UPD_ED25519_SIG_LEN == uRawLen)
  {
    memcpy(au8SigOut, pu8Raw, YW_UPD_ED25519_SIG_LEN);
    return DM_SUCCESS;
  }
  while ((uRawLen > 0u) &&
         (('\n' == (char)pu8Raw[uRawLen - 1u]) || ('\r' == (char)pu8Raw[uRawLen - 1u]) ||
          (' ' == (char)pu8Raw[uRawLen - 1u])))
  {
    uRawLen--;
  }
  if (((size_t)YW_UPD_ED25519_SIG_LEN * 2u) != uRawLen)
  {
    return YW_ERR_UPD_SIGNATURE;
  }
  for (uI = 0u; uI < YW_UPD_ED25519_SIG_LEN; uI++)
  {
    uint8 au8Nib[2] = {0u, 0u};
    uint32 u32K = 0u;

    for (u32K = 0u; u32K < 2u; u32K++)
    {
      char cCh = (char)pu8Raw[(uI * 2u) + u32K];
      if ((cCh >= '0') && (cCh <= '9'))
      {
        au8Nib[u32K] = (uint8)(cCh - '0');
      }
      else if ((cCh >= 'a') && (cCh <= 'f'))
      {
        au8Nib[u32K] = (uint8)(10u + (uint8)(cCh - 'a'));
      }
      else if ((cCh >= 'A') && (cCh <= 'F'))
      {
        au8Nib[u32K] = (uint8)(10u + (uint8)(cCh - 'A'));
      }
      else
      {
        return YW_ERR_UPD_SIGNATURE;
      }
    }
    au8SigOut[uI] = (uint8)(((uint32)au8Nib[0] << 4u) | (uint32)au8Nib[1]);
  }
  return DM_SUCCESS;
}

static bool_t yw__upd_tag_claims_newer(dm_in const char *pcTagVer, dm_in const char *pcLocalVer)
{
  int iTagCmp = 0;

  if ((NULL == pcTagVer) || ('\0' == pcTagVer[0]))
  {
    return DM_FALSE;
  }
  if (DM_SUCCESS != yw_updater_semver_cmp(pcTagVer, pcLocalVer, &iTagCmp))
  {
    return DM_FALSE;
  }
  return (iTagCmp > 0) ? DM_TRUE : DM_FALSE;
}

static int yw__upd_commit_verified_release(dm_io yw_updater_t *pstUpd,
                                           dm_in const yw__upd_release_assets_st *pstAssets,
                                           dm_in const char *pcSums, dm_in const char *pcSignedVer,
                                           dm_in const char *pcRespEtag)
{
  char acLocalVer[32];
  char acExpectPkg[128];
  char acExpectHash[65];
  int iCmp = 0;
  int iWr = 0;
  int iRc = DM_SUCCESS;

  dm_mutex_lock(&pstUpd->stLock);
  yw_str_copy(acLocalVer, sizeof(acLocalVer), pstUpd->stInfo.acLocalVer);
  dm_mutex_unlock(&pstUpd->stLock);

  /* P1-4：signed < local 或 API tag_name 伪造高版本重放旧签名 -> DOWNGRADE；同版本正常无更新回
   * IDLE */
  iRc = yw_updater_semver_cmp(pcSignedVer, acLocalVer, &iCmp);
  if ((DM_SUCCESS != iRc) || (iCmp < 0))
  {
    return YW_ERR_UPD_DOWNGRADE;
  }
  if (0 == iCmp)
  {
    if (DM_TRUE == yw__upd_tag_claims_newer(pstAssets->acTagVer, acLocalVer))
    {
      return YW_ERR_UPD_DOWNGRADE;
    }
    dm_mutex_lock(&pstUpd->stLock);
    if ((NULL != pcRespEtag) && ('\0' != pcRespEtag[0]))
    {
      yw_str_copy(pstUpd->acEtag, sizeof(pstUpd->acEtag), pcRespEtag);
    }
    pstUpd->stInfo.eState = YW_UPD_IDLE;
    pstUpd->stInfo.i32ErrCode = DM_SUCCESS;
    dm_mutex_unlock(&pstUpd->stLock);
    yw__upd_signal_state(pstUpd);
    return DM_SUCCESS;
  }

  iWr = snprintf(acExpectPkg, sizeof(acExpectPkg), "Yiwei-%s%s", pcSignedVer,
                 yw__upd_platform_suffix());
  if ((iWr <= 0) || ((size_t)iWr >= sizeof(acExpectPkg)) ||
      (0 != strcmp(pstAssets->acPkgName, acExpectPkg)) ||
      (DM_SUCCESS != yw_updater_check_url(pstAssets->acPkgUrl)))
  {
    return YW_ERR_UPD_SIGNATURE;
  }
  iRc = yw__upd_find_pkg_hash(pcSums, acExpectPkg, acExpectHash);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }

  dm_mutex_lock(&pstUpd->stLock);
  if ((NULL != pcRespEtag) && ('\0' != pcRespEtag[0]))
  {
    yw_str_copy(pstUpd->acEtag, sizeof(pstUpd->acEtag), pcRespEtag);
  }
  yw_str_copy(pstUpd->acPkgName, sizeof(pstUpd->acPkgName), acExpectPkg);
  yw_str_copy(pstUpd->acPkgUrl, sizeof(pstUpd->acPkgUrl), pstAssets->acPkgUrl);
  yw_str_copy(pstUpd->acPkgSha256, sizeof(pstUpd->acPkgSha256), acExpectHash);
  yw_str_copy(pstUpd->stInfo.acRemoteVer, sizeof(pstUpd->stInfo.acRemoteVer), pcSignedVer);
  yw_str_copy(pstUpd->stInfo.acNotes, sizeof(pstUpd->stInfo.acNotes), pstAssets->acNotes);
  pstUpd->stInfo.eState = YW_UPD_AVAILABLE;
  pstUpd->stInfo.i32ErrCode = DM_SUCCESS;
  dm_mutex_unlock(&pstUpd->stLock);
  yw__upd_signal_state(pstUpd);
  return DM_SUCCESS;
}

static void yw__upd_exec_check(dm_io yw_updater_t *pstUpd)
{
  char acApiUrl[YW__UPD_URL_MAX];
  char acEtag[128];
  uint8 aau8Keys[2][YW_UPD_ED25519_PUB_LEN];
  yw_upd_state_et ePreState = YW_UPD_IDLE;
  uint8 *pu8Json = NULL;
  uint8 *pu8Sums = NULL;
  uint8 *pu8SigBuf = NULL;
  yw__upd_release_assets_st *pstAssets = NULL;
  yw_http_resp_meta_st stApiMeta;
  yw_http_resp_meta_st stSumsMeta;
  yw_http_resp_meta_st stSigMeta;
  uint8 au8Sig[YW_UPD_ED25519_SIG_LEN];
  char acSignedVer[32];
  int iWr = 0;
  int iRc = DM_SUCCESS;

  memset(&stApiMeta, 0, sizeof(stApiMeta));
  memset(&stSumsMeta, 0, sizeof(stSumsMeta));
  memset(&stSigMeta, 0, sizeof(stSigMeta));

  dm_mutex_lock(&pstUpd->stLock);
  iWr = snprintf(acApiUrl, sizeof(acApiUrl), "https://api.github.com/repos/%s/releases/latest",
                 pstUpd->acRepoSlug);
  yw_str_copy(acEtag, sizeof(acEtag), pstUpd->acEtag);
  memcpy(aau8Keys, pstUpd->aau8PubKeys, sizeof(aau8Keys));
  ePreState = pstUpd->ePreCheckState;
  pstUpd->stInfo.u64LastCheckUnix = yw__upd_unix_now();
  dm_mutex_unlock(&pstUpd->stLock);

  if ((iWr <= 0) || ((size_t)iWr >= sizeof(acApiUrl)))
  {
    yw__upd_set_state(pstUpd, YW_UPD_ERROR, DM_RANGE);
    return;
  }

  pu8Json = (uint8 *)dm_calloc_tag(1u, YW__UPD_JSON_CAP, YW_MEM_TAG_UPDATER);
  pu8Sums = (uint8 *)dm_calloc_tag(1u, YW__UPD_SUMS_CAP, YW_MEM_TAG_UPDATER);
  pu8SigBuf = (uint8 *)dm_calloc_tag(1u, YW__UPD_SIG_BUF_CAP, YW_MEM_TAG_UPDATER);
  pstAssets = (yw__upd_release_assets_st *)dm_calloc_tag(1u, sizeof(yw__upd_release_assets_st),
                                                         YW_MEM_TAG_UPDATER);
  if ((NULL == pu8Json) || (NULL == pu8Sums) || (NULL == pu8SigBuf) || (NULL == pstAssets))
  {
    iRc = DM_ALLOC;
    goto cleanup;
  }

  iRc = yw__upd_http_get(pstUpd, acApiUrl, ('\0' != acEtag[0]) ? acEtag : NULL, pu8Json,
                         YW__UPD_JSON_CAP, &stApiMeta);
  if (DM_SUCCESS != iRc)
  {
    goto cleanup;
  }
  if (304 == stApiMeta.i32HttpStatus)
  {
    yw_upd_state_et eRestore =
        ((YW_UPD_AVAILABLE == ePreState) || (YW_UPD_READY_TO_APPLY == ePreState)) ? ePreState
                                                                                  : YW_UPD_IDLE;
    yw__upd_set_state(pstUpd, eRestore, DM_SUCCESS);
    goto cleanup;
  }
  if (200 != stApiMeta.i32HttpStatus)
  {
    iRc = DM_IO;
    goto cleanup;
  }

  iRc = yw__upd_parse_release_json((const char *)pu8Json, stApiMeta.uBodyLen, pstAssets);
  if (DM_SUCCESS != iRc)
  {
    goto cleanup;
  }
  iRc =
      yw__upd_http_get(pstUpd, pstAssets->acSumsUrl, NULL, pu8Sums, YW__UPD_SUMS_CAP, &stSumsMeta);
  if ((DM_SUCCESS != iRc) || (200 != stSumsMeta.i32HttpStatus))
  {
    iRc = (DM_SUCCESS != iRc) ? iRc : DM_IO;
    goto cleanup;
  }
  iRc = yw__upd_http_get(pstUpd, pstAssets->acSigUrl, NULL, pu8SigBuf, YW__UPD_SIG_BUF_CAP,
                         &stSigMeta);
  if ((DM_SUCCESS != iRc) || (200 != stSigMeta.i32HttpStatus))
  {
    iRc = (DM_SUCCESS != iRc) ? iRc : DM_IO;
    goto cleanup;
  }
  iRc = yw__upd_decode_sig(pu8SigBuf, stSigMeta.uBodyLen, au8Sig);
  if (DM_SUCCESS != iRc)
  {
    goto cleanup;
  }
  iRc = yw_updater_verify_sums(aau8Keys, pu8Sums, stSumsMeta.uBodyLen, au8Sig, acSignedVer);
  if (DM_SUCCESS != iRc)
  {
    goto cleanup;
  }
  iRc = yw__upd_commit_verified_release(pstUpd, pstAssets, (const char *)pu8Sums, acSignedVer,
                                        stApiMeta.acEtag);

cleanup:
  if (DM_SUCCESS != iRc)
  {
    yw__upd_set_state(pstUpd, YW_UPD_ERROR, (int32)iRc);
  }
  if (NULL != pstAssets)
  {
    dm_free_tag(pstAssets);
  }
  if (NULL != pu8SigBuf)
  {
    dm_free_tag(pu8SigBuf);
  }
  if (NULL != pu8Sums)
  {
    dm_free_tag(pu8Sums);
  }
  if (NULL != pu8Json)
  {
    dm_free_tag(pu8Json);
  }
  return;
}

static int yw__upd_dl_prog(dm_in uint64 u64Done, dm_in uint64 u64Total, dm_io void *pvUser)
{
  yw_updater_t *pstUpd = (yw_updater_t *)pvUser;
  uint8 u8Cancel = 0u;

  dm_mutex_lock(&pstUpd->stLock);
  pstUpd->stInfo.u64DoneBytes = u64Done;
  pstUpd->stInfo.u64TotalBytes = u64Total;
  u8Cancel = pstUpd->u8Cancel | pstUpd->u8Stop;
  dm_mutex_unlock(&pstUpd->stLock);
  yw__upd_signal_state(pstUpd);
  return (0u != u8Cancel) ? 1 : 0;
}

static void yw__upd_exec_download(dm_io yw_updater_t *pstUpd)
{
  char acPkgUrl[YW__UPD_URL_MAX];
  char acPkgName[128];
  char acExpectHash[65];
  char acPartPath[YW__UPD_PATH_MAX];
  char acFinalPath[YW__UPD_PATH_MAX];
  yw_upd_http_ops_st stOps;
  yw_http_dl_opt_st stOpt;
  yw_plat_file_id_st stVerifiedId;
  uint8 u8Cancelled = 0u;
  int iWr1 = 0;
  int iWr2 = 0;
  int iRc = DM_SUCCESS;

  dm_mutex_lock(&pstUpd->stLock);
  yw_str_copy(acPkgUrl, sizeof(acPkgUrl), pstUpd->acPkgUrl);
  yw_str_copy(acPkgName, sizeof(acPkgName), pstUpd->acPkgName);
  yw_str_copy(acExpectHash, sizeof(acExpectHash), pstUpd->acPkgSha256);
  stOps = pstUpd->stHttp;
  pstUpd->stInfo.u64DoneBytes = 0u;
  pstUpd->stInfo.u64TotalBytes = 0u;
  pstUpd->stInfo.acVerifiedPkgPath[0] = '\0';
  memset(&pstUpd->stVerifiedFileId, 0, sizeof(pstUpd->stVerifiedFileId));
  dm_mutex_unlock(&pstUpd->stLock);

  if (('\0' == acPkgUrl[0]) || ('\0' == acPkgName[0]) || ('\0' == acExpectHash[0]))
  {
    yw__upd_set_state(pstUpd, YW_UPD_ERROR, DM_LINK_ERR_STATE);
    return;
  }
  iRc = yw_updater_check_url(acPkgUrl);
  if (DM_SUCCESS != iRc)
  {
    yw__upd_set_state(pstUpd, YW_UPD_ERROR, (int32)iRc);
    return;
  }
  iRc = dm_fs_mkdir_p(pstUpd->acUpdateDir, YW__UPD_DIR_MODE);
  if (DM_SUCCESS != iRc)
  {
    yw__upd_set_state(pstUpd, YW_UPD_ERROR, (int32)iRc);
    return;
  }

  iWr1 = snprintf(acPartPath, sizeof(acPartPath), "%s/%s.part", pstUpd->acUpdateDir, acPkgName);
  iWr2 = snprintf(acFinalPath, sizeof(acFinalPath), "%s/%s", pstUpd->acUpdateDir, acPkgName);
  if ((iWr1 <= 0) || ((size_t)iWr1 >= sizeof(acPartPath)) || (iWr2 <= 0) ||
      ((size_t)iWr2 >= sizeof(acFinalPath)))
  {
    yw__upd_set_state(pstUpd, YW_UPD_ERROR, DM_RANGE);
    return;
  }
  yw__upd_unlink_file(acPartPath);

  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pcUrl = acPkgUrl;
  stOpt.pcDestPartPath = acPartPath;
  stOpt.ppcAllowHost = g_apcUpdAllowHosts;
  stOpt.u32AllowHostCnt = 4u;
  stOpt.u32TimeoutMs = YW_PLAT_HTTP_TIMEOUT_DEFAULT_MS;
  stOpt.pfProg = yw__upd_dl_prog;
  stOpt.pvUser = pstUpd;

  if (NULL != stOps.pfDownload)
  {
    iRc = stOps.pfDownload(&stOpt, stOps.pvCtx);
  }
  else
  {
    iRc = yw_plat_http_download(&stOpt);
  }

  dm_mutex_lock(&pstUpd->stLock);
  u8Cancelled = pstUpd->u8Cancel | pstUpd->u8Stop;
  dm_mutex_unlock(&pstUpd->stLock);

  if ((0u != u8Cancelled) || (DM_SUCCESS != iRc))
  {
    yw__upd_unlink_file(acPartPath);
    if (0u != u8Cancelled)
    {
      yw__upd_set_state(pstUpd, YW_UPD_AVAILABLE, DM_SUCCESS);
    }
    else
    {
      yw__upd_set_state(pstUpd, YW_UPD_ERROR, (int32)iRc);
    }
    return;
  }

  yw__upd_set_state(pstUpd, YW_UPD_VERIFYING, DM_SUCCESS);
  memset(&stVerifiedId, 0, sizeof(stVerifiedId));
  iRc = yw__upd_verify_pkg_with_id(acPartPath, acExpectHash, &stVerifiedId);
  if (DM_SUCCESS != iRc)
  {
    yw__upd_set_state(pstUpd, YW_UPD_ERROR, (int32)iRc);
    return;
  }

  yw__upd_unlink_file(acFinalPath);
  {
    dm_fs_st stReq;
    memset(&stReq, 0, sizeof(stReq));
    iRc = dm_fs_rename(NULL, &stReq, acPartPath, acFinalPath, NULL);
    dm_fs_req_cleanup(&stReq);
  }
  if (DM_SUCCESS != iRc)
  {
    yw__upd_unlink_file(acPartPath);
    yw__upd_set_state(pstUpd, YW_UPD_ERROR, DM_IO);
    return;
  }

  dm_mutex_lock(&pstUpd->stLock);
  yw_str_copy(pstUpd->stInfo.acVerifiedPkgPath, sizeof(pstUpd->stInfo.acVerifiedPkgPath),
                   acFinalPath);
  pstUpd->stVerifiedFileId = stVerifiedId;
  pstUpd->stInfo.eState = YW_UPD_READY_TO_APPLY;
  pstUpd->stInfo.i32ErrCode = DM_SUCCESS;
  dm_mutex_unlock(&pstUpd->stLock);
  yw__upd_signal_state(pstUpd);
  return;
}

static void yw__upd_worker_entry(dm_io void *pvArg)
{
  yw_updater_t *pstUpd = (yw_updater_t *)pvArg;

  for (;;)
  {
    yw__upd_job_kind_et eJob = YW__UPD_JOB_NONE;

    dm_mutex_lock(&pstUpd->stLock);
    while ((YW__UPD_JOB_NONE == pstUpd->ePendingJob) && (0u == pstUpd->u8Stop))
    {
      dm_cond_wait(&pstUpd->stCond, &pstUpd->stLock);
    }
    if (0u != pstUpd->u8Stop)
    {
      dm_mutex_unlock(&pstUpd->stLock);
      break;
    }
    eJob = pstUpd->ePendingJob;
    pstUpd->ePendingJob = YW__UPD_JOB_NONE;
    pstUpd->u8Busy = 1u;
    pstUpd->u8Cancel = 0u;
    dm_mutex_unlock(&pstUpd->stLock);

    if (YW__UPD_JOB_CHECK == eJob)
    {
      yw__upd_exec_check(pstUpd);
    }
    else if (YW__UPD_JOB_DOWNLOAD == eJob)
    {
      yw__upd_exec_download(pstUpd);
    }

    dm_mutex_lock(&pstUpd->stLock);
    pstUpd->u8Busy = 0u;
    dm_mutex_unlock(&pstUpd->stLock);
  }
  return;
}

static void yw__upd_on_sched_timer(dm_io dm_timer_st *pstTimer)
{
  yw_updater_t *pstUpd = (yw_updater_t *)pstTimer->data;

  if (NULL != pstUpd)
  {
    (void)yw_updater_check_now(pstUpd, DM_FALSE);
  }
  return;
}

/* ==================== 公开生命周期与调度控制 API ==================== */

int yw_updater_create(dm_in const yw_upd_opt_st *pstOpt, dm_out yw_updater_t **ppstOut)
{
  yw_updater_t *pstUpd = NULL;
  uint32 au32Ver[3];
  int iRc = DM_SUCCESS;

  if ((NULL == pstOpt) || (NULL == ppstOut) || (NULL == pstOpt->pcLocalVer) ||
      (NULL == pstOpt->pcRepoSlug) || (NULL == pstOpt->pcUpdateDir) ||
      (DM_SUCCESS != yw__upd_parse_semver(pstOpt->pcLocalVer, au32Ver)))
  {
    return DM_INVALID;
  }
  *ppstOut = NULL;

  pstUpd = (yw_updater_t *)dm_calloc_tag(1u, sizeof(yw_updater_t), YW_MEM_TAG_UPDATER);
  if (NULL == pstUpd)
  {
    return DM_ALLOC;
  }
  yw_str_copy(pstUpd->stInfo.acLocalVer, sizeof(pstUpd->stInfo.acLocalVer),
                   pstOpt->pcLocalVer);
  yw_str_copy(pstUpd->acRepoSlug, sizeof(pstUpd->acRepoSlug), pstOpt->pcRepoSlug);
  yw_str_copy(pstUpd->acUpdateDir, sizeof(pstUpd->acUpdateDir), pstOpt->pcUpdateDir);
  memcpy(pstUpd->aau8PubKeys, g_aau8DefaultReleasePubKeys, sizeof(pstUpd->aau8PubKeys));
  pstUpd->pfOnState = pstOpt->pfOnState;
  pstUpd->pfOnDrain = pstOpt->pfOnDrain;
  pstUpd->pvUser = pstOpt->pvUser;
  pstUpd->u32DebounceMs = YW_UPD_MANUAL_DEBOUNCE_MS;
  pstUpd->stInfo.eState = YW_UPD_IDLE;

  if (DM_SUCCESS != dm_mutex_init(&pstUpd->stLock))
  {
    iRc = DM_FAILD;
    goto cleanup;
  }
  pstUpd->u8LockInited = 1u;
  if (DM_SUCCESS != dm_cond_init(&pstUpd->stCond))
  {
    iRc = DM_FAILD;
    goto cleanup;
  }
  pstUpd->u8CondInited = 1u;

  pstUpd->pstNotifyAsync =
      (dm_async_st *)dm_calloc_tag(1u, sizeof(dm_async_st), YW_MEM_TAG_UPDATER);
  if (NULL == pstUpd->pstNotifyAsync)
  {
    iRc = DM_ALLOC;
    goto cleanup;
  }
  iRc = dm_async_init(dm_default_loop(), pstUpd->pstNotifyAsync, yw__upd_on_notify_async);
  if (DM_SUCCESS != iRc)
  {
    dm_free_tag(pstUpd->pstNotifyAsync);
    pstUpd->pstNotifyAsync = NULL;
    goto cleanup;
  }
  pstUpd->pstNotifyAsync->data = pstUpd;

  pstUpd->pstSchedTimer = (dm_timer_st *)dm_calloc_tag(1u, sizeof(dm_timer_st), YW_MEM_TAG_UPDATER);
  if (NULL == pstUpd->pstSchedTimer)
  {
    iRc = DM_ALLOC;
    goto cleanup;
  }
  iRc = dm_timer_init(dm_default_loop(), pstUpd->pstSchedTimer);
  if (DM_SUCCESS != iRc)
  {
    dm_free_tag(pstUpd->pstSchedTimer);
    pstUpd->pstSchedTimer = NULL;
    goto cleanup;
  }
  pstUpd->pstSchedTimer->data = pstUpd;

  iRc = dm_thread_create(&pstUpd->stWorker, yw__upd_worker_entry, pstUpd);
  if (DM_SUCCESS != iRc)
  {
    goto cleanup;
  }
  pstUpd->u8ThreadStarted = 1u;

  *ppstOut = pstUpd;
  return DM_SUCCESS;

cleanup:
  yw_updater_destroy(pstUpd);
  return iRc;
}

void yw_updater_destroy(dm_io yw_updater_t *pstUpd)
{
  if (NULL == pstUpd)
  {
    return;
  }
  if (NULL != pstUpd->pstSchedTimer)
  {
    dm_timer_st *pstTimer = pstUpd->pstSchedTimer;
    pstUpd->pstSchedTimer = NULL;
    pstTimer->data = NULL;
    if (!dm_is_closing((dm_handle_st *)pstTimer))
    {
      (void)dm_timer_stop(pstTimer);
      dm_close((dm_handle_st *)pstTimer, yw__upd_on_handle_close);
    }
  }
  if (0u != pstUpd->u8ThreadStarted)
  {
    dm_mutex_lock(&pstUpd->stLock);
    pstUpd->u8Stop = 1u;
    pstUpd->u8Cancel = 1u;
    dm_cond_broadcast(&pstUpd->stCond);
    dm_mutex_unlock(&pstUpd->stLock);
    (void)dm_thread_join(&pstUpd->stWorker);
    pstUpd->u8ThreadStarted = 0u;
  }
  if (NULL != pstUpd->pstNotifyAsync)
  {
    dm_async_st *pstAsync = pstUpd->pstNotifyAsync;
    pstUpd->pstNotifyAsync = NULL;
    pstAsync->data = NULL;
    if (!dm_is_closing((dm_handle_st *)pstAsync))
    {
      dm_close((dm_handle_st *)pstAsync, yw__upd_on_handle_close);
    }
  }
  if (0u != pstUpd->u8CondInited)
  {
    dm_cond_destroy(&pstUpd->stCond);
  }
  if (0u != pstUpd->u8LockInited)
  {
    dm_mutex_destroy(&pstUpd->stLock);
  }
  dm_free_tag(pstUpd);
  return;
}

int yw_updater_start_schedule(dm_io yw_updater_t *pstUpd)
{
  if ((NULL == pstUpd) || (NULL == pstUpd->pstSchedTimer))
  {
    return DM_INVALID;
  }
  return dm_timer_start(pstUpd->pstSchedTimer, yw__upd_on_sched_timer, YW_UPD_FIRST_DELAY_MS,
                        YW_UPD_INTERVAL_MS);
}

int yw_updater_check_now(dm_io yw_updater_t *pstUpd, dm_in bool_t bManual)
{
  uint64 u64Now = 0u;
  int iRc = DM_SUCCESS;

  if (NULL == pstUpd)
  {
    return DM_INVALID;
  }
  u64Now = dm_now(dm_default_loop());
  dm_mutex_lock(&pstUpd->stLock);
  if ((0u != pstUpd->u8Busy) || (YW__UPD_JOB_NONE != pstUpd->ePendingJob) ||
      ((DM_TRUE == bManual) && (pstUpd->u32DebounceMs > 0u) && (pstUpd->u64LastManualMs > 0u) &&
       ((u64Now - pstUpd->u64LastManualMs) < (uint64)pstUpd->u32DebounceMs)))
  {
    iRc = DM_BUSY;
  }
  else
  {
    if (DM_TRUE == bManual)
    {
      pstUpd->u64LastManualMs = u64Now;
    }
    pstUpd->ePreCheckState = pstUpd->stInfo.eState;
    pstUpd->stInfo.eState = YW_UPD_CHECKING;
    pstUpd->stInfo.i32ErrCode = DM_SUCCESS;
    pstUpd->ePendingJob = YW__UPD_JOB_CHECK;
    dm_cond_signal(&pstUpd->stCond);
  }
  dm_mutex_unlock(&pstUpd->stLock);
  if (DM_SUCCESS == iRc)
  {
    yw__upd_signal_state(pstUpd);
  }
  return iRc;
}

int yw_updater_download(dm_io yw_updater_t *pstUpd)
{
  int iRc = DM_SUCCESS;

  if (NULL == pstUpd)
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstUpd->stLock);
  if ((0u != pstUpd->u8Busy) || (YW__UPD_JOB_NONE != pstUpd->ePendingJob))
  {
    iRc = DM_BUSY;
  }
  else if (YW_UPD_AVAILABLE != pstUpd->stInfo.eState)
  {
    iRc = DM_LINK_ERR_STATE;
  }
  else
  {
    pstUpd->stInfo.eState = YW_UPD_DOWNLOADING;
    pstUpd->stInfo.i32ErrCode = DM_SUCCESS;
    pstUpd->ePendingJob = YW__UPD_JOB_DOWNLOAD;
    dm_cond_signal(&pstUpd->stCond);
  }
  dm_mutex_unlock(&pstUpd->stLock);
  if (DM_SUCCESS == iRc)
  {
    yw__upd_signal_state(pstUpd);
  }
  return iRc;
}

int yw_updater_cancel(dm_io yw_updater_t *pstUpd)
{
  if (NULL == pstUpd)
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstUpd->stLock);
  pstUpd->u8Cancel = 1u;
  if (YW__UPD_JOB_DOWNLOAD == pstUpd->ePendingJob)
  {
    pstUpd->ePendingJob = YW__UPD_JOB_NONE;
    pstUpd->stInfo.eState = YW_UPD_AVAILABLE;
  }
  dm_mutex_unlock(&pstUpd->stLock);
  return DM_SUCCESS;
}

int yw_updater_get_info(dm_in const yw_updater_t *pstUpd, dm_out yw_upd_info_st *pstOut)
{
  yw_updater_t *pstMut = (yw_updater_t *)(uintptr_t)pstUpd;

  if ((NULL == pstUpd) || (NULL == pstOut))
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstMut->stLock);
  *pstOut = pstMut->stInfo;
  dm_mutex_unlock(&pstMut->stLock);
  return DM_SUCCESS;
}

int yw_updater_prepare_apply(dm_io yw_updater_t *pstUpd)
{
  char acPkgPath[YW__UPD_PATH_MAX];
  char acDir[YW__UPD_PATH_MAX];
  yw_plat_file_id_st stExpectId;
  yw_plat_file_id_st stCurId;
  size_t uDirLen = 0u;
  yw_upd_drain_cb pfDrain = NULL;
  void *pvUser = NULL;
  int iRc = DM_SUCCESS;

  if (NULL == pstUpd)
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstUpd->stLock);
  if (YW_UPD_READY_TO_APPLY != pstUpd->stInfo.eState)
  {
    dm_mutex_unlock(&pstUpd->stLock);
    return DM_LINK_ERR_STATE;
  }
  yw_str_copy(acPkgPath, sizeof(acPkgPath), pstUpd->stInfo.acVerifiedPkgPath);
  yw_str_copy(acDir, sizeof(acDir), pstUpd->acUpdateDir);
  stExpectId = pstUpd->stVerifiedFileId;
  pfDrain = pstUpd->pfOnDrain;
  pvUser = pstUpd->pvUser;
  dm_mutex_unlock(&pstUpd->stLock);

  uDirLen = strlen(acDir);
  if ((0u == uDirLen) || (DM_TRUE == yw__upd_has_traversal(acPkgPath)) ||
      (0 != strncmp(acPkgPath, acDir, uDirLen)) ||
      (('/' != acPkgPath[uDirLen]) && ('\\' != acPkgPath[uDirLen])))
  {
    return DM_PERM;
  }
  memset(&stCurId, 0, sizeof(stCurId));
  iRc = yw_plat_check_file_safe(acPkgPath, &stCurId);
  if (DM_SUCCESS != iRc)
  {
    return (DM_NOT_FOUND == iRc) ? DM_NOT_FOUND : YW_ERR_UPD_SIGNATURE;
  }
  if ((stCurId.u64Dev != stExpectId.u64Dev) || (stCurId.u64Ino != stExpectId.u64Ino) ||
      (stCurId.u64Size != stExpectId.u64Size))
  {
    yw__upd_unlink_file(acPkgPath);
    yw__upd_set_state(pstUpd, YW_UPD_ERROR, YW_ERR_UPD_SIGNATURE);
    return YW_ERR_UPD_SIGNATURE;
  }

  yw__upd_set_state(pstUpd, YW_UPD_DRAINING, DM_SUCCESS);
  if (NULL != pfDrain)
  {
    pfDrain(DM_EXIT_RESTART, YW_UPD_DRAIN_DEFAULT_MS, pvUser);
  }
  return DM_SUCCESS;
}

int yw_updater_set_http_ops(dm_io yw_updater_t *pstUpd, dm_in const yw_upd_http_ops_st *pstOps)
{
  if (NULL == pstUpd)
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstUpd->stLock);
  if (NULL == pstOps)
  {
    memset(&pstUpd->stHttp, 0, sizeof(pstUpd->stHttp));
  }
  else
  {
    pstUpd->stHttp = *pstOps;
  }
  dm_mutex_unlock(&pstUpd->stLock);
  return DM_SUCCESS;
}

int yw_updater_set_pubkeys(dm_io yw_updater_t *pstUpd,
                           dm_in const uint8 aau8PubKeys[2][YW_UPD_ED25519_PUB_LEN])
{
  if ((NULL == pstUpd) || (NULL == aau8PubKeys))
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstUpd->stLock);
  memcpy(pstUpd->aau8PubKeys, aau8PubKeys, sizeof(pstUpd->aau8PubKeys));
  dm_mutex_unlock(&pstUpd->stLock);
  return DM_SUCCESS;
}

int yw_updater_set_debounce_ms(dm_io yw_updater_t *pstUpd, dm_in uint32 u32DebounceMs)
{
  if (NULL == pstUpd)
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstUpd->stLock);
  pstUpd->u32DebounceMs = u32DebounceMs;
  dm_mutex_unlock(&pstUpd->stLock);
  return DM_SUCCESS;
}
