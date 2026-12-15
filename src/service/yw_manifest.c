/**
 ******************************************************************************
 * @file    yw_manifest.c
 * @brief   多文件模型固化清单、12 域名官方源白名单下载与 dm/sha256.h 强制验签实现（零 OS 宏）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.svc.manifest"
#include "yw_manifest.h"
#include "../common/yw_str_util.h"
#include "yw_cfg.h"
#include "../plat/yw_plat_path.h"
#include "../plat/yw_plat_proc.h"
#include <dm.h>
#include <dm/fs_util.h>
#include <dm/log.h>
#include <dm/mem.h>

#include <stdint.h> /* UINT64_MAX */
#include <stdio.h>  /* snprintf */
#include <string.h> /* memcmp / memcpy / memset / strcmp / strlen / strrchr */

#define YW__MF_PATH_MAX 512u
#define YW__MF_PROG_Q_CAP 32u
#define YW__MF_VERIFY_Q_CAP 8u

/* 显式 12 域名官方源 + CDN 重定向白名单（绝不使用通配符） */
static const char *const g_apcMfAllowHosts[] = {
    "huggingface.co",
    "cdn-lfs.hf.co",
    "cdn-lfs-us-1.hf.co",
    "us.aws.cdn.hf.co",
    "cas-bridge.xethub.hf.co",
    "cas-server.xethub.hf.co",
    "github.com",
    "objects.githubusercontent.com",
    "release-assets.githubusercontent.com",
    "modelscope.cn",
    "cdn-lfs-cn-1.modelscope.cn",
    "cdn-lfs-us-1.modelscope.cn",
};

#define YW__MF_ALLOW_HOST_CNT ((uint32)(sizeof(g_apcMfAllowHosts) / sizeof(g_apcMfAllowHosts[0])))

/* 内置现役模型固化清单（仅保留现役 Silero VAD，单模型 Qwen3-ASR 权重由独立目录校验） */
static const yw_model_spec_st g_astBuiltinSpecs[] = {
    {
        "silero-vad",
        "k2-fsa",
        1u,
        {
            {
                {"silero_vad.onnx",
                 "9e2449e1087496d8d4caba907f23e0bd3f78d91fa552479bb9c23ac09cbb1fd6", 643854u},
                1u,
                {
                    "https://github.com/k2-fsa/sherpa-onnx/releases/download/asr-models/"
                    "silero_vad.onnx",
                    "",
                    "",
                },
            },
        },
    },
};

typedef struct yw__mf_prog_item
{
  yw_model_info_st stInfo;
  yw_model_prog_cb pfProg;
  void *pvUser;
} yw__mf_prog_item_st;

typedef struct yw__mf_dl_job
{
  uint32 u32ModelIdx;
  uint8 u8MirrorIdx;
  yw_model_prog_cb pfProg;
  void *pvUser;
} yw__mf_dl_job_st;

typedef struct yw__mf_verify_job
{
  char acModelID[64];
  yw_model_verify_cb pfOnDone;
  void *pvUser;
} yw__mf_verify_job_st;

typedef struct yw__mf_verify_res
{
  char acModelID[64];
  int iErr;
  yw_model_state_et eState;
  yw_model_verify_cb pfOnDone;
  void *pvUser;
} yw__mf_verify_res_st;

typedef struct yw__mf_dl_prog_ctx
{
  yw_manifest_t *pstMf;
  uint32 u32ModelIdx;
  uint64 u64BaseBytes;
  yw_model_prog_cb pfProg;
  void *pvUser;
} yw__mf_dl_prog_ctx_st;

struct yw_manifest
{
  char acModelDir[YW__MF_PATH_MAX];
  yw_model_spec_st astSpecs[YW_MODEL_CATALOG_MAX];
  yw_model_info_st astInfos[YW_MODEL_CATALOG_MAX];
  uint32 u32Count;

  yw_manifest_dl_fn pfDownloader;
  void *pvDlCtx;

  dm_thread_t stWorker;
  dm_mutex_t stLock;
  dm_cond_t stCond;
  dm_async_st *pstProgAsync;

  yw__mf_dl_job_st stPendingJob;
  uint8 u8HasPendingJob;
  uint8 u8DlActive;
  uint8 u8CancelReq;
  uint32 u32ActiveIdx;
  int iLastDlErr;

  yw__mf_prog_item_st astProgQ[YW__MF_PROG_Q_CAP];
  uint32 u32ProgHead;
  uint32 u32ProgTail;
  uint32 u32ProgCnt;

  yw__mf_verify_job_st astVerifyInQ[YW__MF_VERIFY_Q_CAP];
  uint32 u32VerifyInHead;
  uint32 u32VerifyInTail;
  uint32 u32VerifyInCnt;

  yw__mf_verify_res_st astVerifyOutQ[YW__MF_VERIFY_Q_CAP];
  uint32 u32VerifyOutHead;
  uint32 u32VerifyOutTail;
  uint32 u32VerifyOutCnt;

  uint8 u8LockInited;
  uint8 u8CondInited;
  uint8 u8ThreadStarted;
  uint8 u8Stop;
};

static char yw__mf_ascii_lower(dm_in char cCh)
{
  if ((cCh >= 'A') && (cCh <= 'Z'))
  {
    return (char)(cCh + ('a' - 'A'));
  }
  return cCh;
}

static int yw__mf_str_eq_nocase(dm_in const char *pcA, dm_in const char *pcB)
{
  size_t uI = 0u;

  if ((NULL == pcA) || (NULL == pcB))
  {
    return 0;
  }
  while (('\0' != pcA[uI]) && ('\0' != pcB[uI]))
  {
    if (yw__mf_ascii_lower(pcA[uI]) != yw__mf_ascii_lower(pcB[uI]))
    {
      return 0;
    }
    uI++;
  }
  return (pcA[uI] == pcB[uI]) ? 1 : 0;
}

static int yw__mf_const_hex_eq(dm_in const char *pcGot, dm_in const char *pcExp)
{
  size_t uI = 0u;
  uint8 u8Diff = 0u;

  if ((NULL == pcGot) || (NULL == pcExp))
  {
    return 0;
  }
  if ((64u != strlen(pcGot)) || (64u != strlen(pcExp)))
  {
    return 0;
  }
  for (uI = 0u; uI < 64u; uI++)
  {
    uint32 u32A = (uint32)(uint8)yw__mf_ascii_lower(pcGot[uI]);
    uint32 u32B = (uint32)(uint8)yw__mf_ascii_lower(pcExp[uI]);
    u8Diff |= (uint8)(u32A ^ u32B);
  }
  return (0u == u8Diff) ? 1 : 0;
}

static int yw__mf_is_hex64(dm_in const char *pcHex)
{
  size_t uI = 0u;

  if ((NULL == pcHex) || (64u != strlen(pcHex)))
  {
    return 0;
  }
  for (uI = 0u; uI < 64u; uI++)
  {
    char cCh = yw__mf_ascii_lower(pcHex[uI]);
    if (!(((cCh >= '0') && (cCh <= '9')) || ((cCh >= 'a') && (cCh <= 'f'))))
    {
      return 0;
    }
  }
  return 1;
}

static int yw__mf_has_forbidden_pickle_ext(dm_in const char *pcName)
{
  static const char *const s_apcDeny[] = {".pt", ".pth", ".bin", ".pkl", ".pickle", ".ckpt"};
  char acTrim[128];
  size_t uLen = 0u;
  const char *pcDot = NULL;
  uint32 u32I = 0u;

  if ((NULL == pcName) || ('\0' == pcName[0]))
  {
    return 0;
  }
  uLen = strlen(pcName);
  if (uLen >= sizeof(acTrim))
  {
    uLen = sizeof(acTrim) - 1u;
  }
  memcpy(acTrim, pcName, uLen);
  acTrim[uLen] = '\0';
  while ((uLen > 0u) && (('.' == acTrim[uLen - 1u]) || (' ' == acTrim[uLen - 1u])))
  {
    uLen--;
    acTrim[uLen] = '\0';
  }
  pcDot = strrchr(acTrim, '.');
  if (NULL == pcDot)
  {
    return 0;
  }
  for (u32I = 0u; u32I < (uint32)(sizeof(s_apcDeny) / sizeof(s_apcDeny[0])); u32I++)
  {
    if (yw__mf_str_eq_nocase(pcDot, s_apcDeny[u32I]))
    {
      return 1;
    }
  }
  return 0;
}

int yw_manifest_check_filename(dm_in const char *pcFileName)
{
  size_t uLen = 0u;
  size_t uI = 0u;
  const char *pcDot = NULL;

  if ((NULL == pcFileName) || ('\0' == pcFileName[0]))
  {
    return YW_ERR_MODEL_FORMAT;
  }
  uLen = strlen(pcFileName);
  if (uLen >= 96u)
  {
    return YW_ERR_MODEL_FORMAT;
  }
  /* 拒绝前导/末尾空白或末尾点（防 Windows 规范化绕过扩展名检查） */
  if ((' ' == pcFileName[0]) || (' ' == pcFileName[uLen - 1u]) || ('.' == pcFileName[uLen - 1u]))
  {
    return YW_ERR_MODEL_FORMAT;
  }
  for (uI = 0u; uI < uLen; uI++)
  {
    uint8 u8C = (uint8)pcFileName[uI];
    if ((u8C < 0x20u) || (0x7Fu == u8C) || ('/' == pcFileName[uI]) || ('\\' == pcFileName[uI]) ||
        (':' == pcFileName[uI]))
    {
      return YW_ERR_MODEL_FORMAT;
    }
    if (('.' == pcFileName[uI]) && ((uI + 1u) < uLen) && ('.' == pcFileName[uI + 1u]))
    {
      return YW_ERR_MODEL_FORMAT;
    }
  }
  if (yw__mf_has_forbidden_pickle_ext(pcFileName))
  {
    return YW_ERR_MODEL_FORMAT;
  }
  if (yw__mf_str_eq_nocase(pcFileName, "tokens.txt"))
  {
    return DM_SUCCESS;
  }
  pcDot = strrchr(pcFileName, '.');
  if (NULL == pcDot)
  {
    return YW_ERR_MODEL_FORMAT;
  }
  if (yw__mf_str_eq_nocase(pcDot, ".onnx") || yw__mf_str_eq_nocase(pcDot, ".gguf"))
  {
    return DM_SUCCESS;
  }
  return YW_ERR_MODEL_FORMAT;
}

int yw_manifest_check_url(dm_in const char *pcUrl)
{
  int iRc = yw_plat_http_check_url(pcUrl, g_apcMfAllowHosts, YW__MF_ALLOW_HOST_CNT);

  if (DM_SUCCESS != iRc)
  {
    return YW_ERR_MODEL_HOST_DENY;
  }
  return DM_SUCCESS;
}

int yw_manifest_check_file_unchanged(dm_in const yw_verified_file_st *pstFile)
{
  yw_plat_file_id_st stNow;
  int iRc = DM_SUCCESS;

  if ((NULL == pstFile) || ('\0' == pstFile->acFullPath[0]))
  {
    return DM_INVALID;
  }
  iRc = yw_plat_check_file_safe(pstFile->acFullPath, &stNow);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  if ((stNow.u64Dev != pstFile->u64Dev) || (stNow.u64Ino != pstFile->u64Ino) ||
      (stNow.u64Size != pstFile->u64Size))
  {
    return DM_PERM;
  }
  return DM_SUCCESS;
}

static void yw__mf_unlink_quiet(dm_in const char *pcPath)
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

static int yw__mf_rename_atomic(dm_in const char *pcSrc, dm_in const char *pcDst)
{
  dm_fs_st stReq;
  int iRc = 0;

  memset(&stReq, 0, sizeof(stReq));
  iRc = dm_fs_rename(NULL, &stReq, pcSrc, pcDst, NULL);
  dm_fs_req_cleanup(&stReq);
  return (iRc >= 0) ? DM_SUCCESS : DM_IO;
}

static int yw__mf_join_path(dm_in const char *pcDir, dm_in const char *pcName, dm_out char *pcOut,
                            dm_in size_t uCap)
{
  int iWr = snprintf(pcOut, uCap, "%s/%s", pcDir, pcName);

  return ((iWr > 0) && ((size_t)iWr < uCap)) ? DM_SUCCESS : DM_RANGE;
}

static int yw__mf_check_magic_header(dm_in const char *pcFileName, dm_in const uint8 *pu8Head,
                                     dm_in size_t uHeadLen)
{
  const char *pcDot = strrchr(pcFileName, '.');

  if ((NULL == pu8Head) || (0u == uHeadLen))
  {
    return YW_ERR_MODEL_FORMAT;
  }
  /* 硬拦截 ZIP 魔数 PK\x03\x04 与 Python Pickle 协议头 0x80 0x02..0x05 */
  if ((uHeadLen >= 4u) && (0x50u == pu8Head[0]) && (0x4Bu == pu8Head[1]) && (0x03u == pu8Head[2]) &&
      (0x04u == pu8Head[3]))
  {
    return YW_ERR_MODEL_FORMAT;
  }
  if ((uHeadLen >= 2u) && (0x80u == pu8Head[0]) && (pu8Head[1] >= 0x02u) && (pu8Head[1] <= 0x05u))
  {
    return YW_ERR_MODEL_FORMAT;
  }
  if ((NULL != pcDot) && yw__mf_str_eq_nocase(pcDot, ".gguf"))
  {
    if ((uHeadLen < 4u) || (0 != memcmp(pu8Head, "GGUF", 4u)))
    {
      return YW_ERR_MODEL_FORMAT;
    }
    return DM_SUCCESS;
  }
  if ((NULL != pcDot) && yw__mf_str_eq_nocase(pcDot, ".onnx"))
  {
    uint8 u8Wire = (uint8)(pu8Head[0] & 0x07u);
    uint8 u8Field = (uint8)(pu8Head[0] >> 3u);
    if ((0u == u8Field) || (u8Wire > 5u) || (3u == u8Wire) || (4u == u8Wire))
    {
      return YW_ERR_MODEL_FORMAT;
    }
    return DM_SUCCESS;
  }
  if (yw__mf_str_eq_nocase(pcFileName, "tokens.txt"))
  {
    size_t uScan = (uHeadLen < 64u) ? uHeadLen : 64u;
    size_t uI = 0u;
    for (uI = 0u; uI < uScan; uI++)
    {
      if (0u == pu8Head[uI])
      {
        return YW_ERR_MODEL_FORMAT;
      }
    }
    return DM_SUCCESS;
  }
  return YW_ERR_MODEL_FORMAT;
}

static int yw__mf_purge_rogue_pickle_files(dm_in const char *pcDir)
{
  dm_fs_st stScan;
  dm_dirent_st stEnt;
  int iScanRc = 0;
  int iFound = 0;

  memset(&stScan, 0, sizeof(stScan));
  iScanRc = dm_fs_scandir(NULL, &stScan, pcDir, 0, NULL);
  if (iScanRc < 0)
  {
    dm_fs_req_cleanup(&stScan);
    return 0;
  }
  while (0 == dm_fs_scandir_next(&stScan, &stEnt))
  {
    char acFull[YW__MF_PATH_MAX];
    if ((NULL == stEnt.name) || (!yw__mf_has_forbidden_pickle_ext(stEnt.name)))
    {
      continue;
    }
    if (DM_SUCCESS == yw__mf_join_path(pcDir, stEnt.name, acFull, sizeof(acFull)))
    {
      yw__mf_unlink_quiet(acFull);
    }
    iFound = 1;
  }
  dm_fs_req_cleanup(&stScan);
  return iFound;
}

static int yw__mf_stream_verify_file(dm_in const char *pcFullPath,
                                     dm_in const yw_model_file_st *pstFile,
                                     dm_out yw_verified_file_st *pstOut)
{
  yw_plat_file_hash_res_st stHash;
  yw_plat_file_id_st stAfter;
  int iRc = DM_SUCCESS;

  memset(&stHash, 0, sizeof(stHash));
  memset(&stAfter, 0, sizeof(stAfter));
  /* 单 fd O_NOFOLLOW + fstat 闭环读取头部魔数与 256KB 流式 SHA-256，零 check-then-open TOCTOU */
  iRc = yw_plat_proc_hash_file_safe(pcFullPath, &stHash);
  if (DM_SUCCESS != iRc)
  {
    return (DM_NOT_FOUND == iRc) ? YW_ERR_MODEL_MISSING : iRc;
  }
  if ((0u == stHash.u64ReadBytes) || (0u == stHash.uHeadLen))
  {
    /* 空文件一律按格式非法处理并清理 */
    yw__mf_unlink_quiet(pcFullPath);
    return YW_ERR_MODEL_FORMAT;
  }
  if (DM_SUCCESS != yw__mf_check_magic_header(pstFile->acFileName, stHash.au8Head, stHash.uHeadLen))
  {
    yw__mf_unlink_quiet(pcFullPath);
    return YW_ERR_MODEL_FORMAT;
  }
  /* 校验完成二次核验路径仍绑定同一 (dev, ino, size)，防止读取完毕瞬间被替换 */
  iRc = yw_plat_check_file_safe(pcFullPath, &stAfter);
  if ((DM_SUCCESS != iRc) || (stAfter.u64Dev != stHash.stId.u64Dev) ||
      (stAfter.u64Ino != stHash.stId.u64Ino) || (stAfter.u64Size != stHash.stId.u64Size) ||
      (stHash.u64ReadBytes != stHash.stId.u64Size))
  {
    return DM_PERM;
  }
  if ((stHash.u64ReadBytes != pstFile->u64ExpectedBytes) ||
      (!yw__mf_const_hex_eq(stHash.acSha256Hex, pstFile->acSha256Hex)))
  {
    DM_LOG_ERROR("model sha256/size mismatch, unlinking tampered file: %s", pstFile->acFileName);
    yw__mf_unlink_quiet(pcFullPath);
    return YW_ERR_MODEL_TAMPERED;
  }
  if (NULL != pstOut)
  {
    memset(pstOut, 0, sizeof(*pstOut));
    (void)snprintf(pstOut->acFullPath, sizeof(pstOut->acFullPath), "%s", pcFullPath);
    pstOut->u64Dev = stAfter.u64Dev;
    pstOut->u64Ino = stAfter.u64Ino;
    pstOut->u64Size = stAfter.u64Size;
  }
  return DM_SUCCESS;
}

static int yw__mf_find_model_idx(dm_in const yw_manifest_t *pstMf, dm_in const char *pcModelID)
{
  uint32 u32I = 0u;

  if ((NULL == pstMf) || (NULL == pcModelID) || ('\0' == pcModelID[0]))
  {
    return -1;
  }
  for (u32I = 0u; u32I < pstMf->u32Count; u32I++)
  {
    if (0 == strcmp(pstMf->astSpecs[u32I].acModelID, pcModelID))
    {
      return (int)u32I;
    }
  }
  return -1;
}

static int yw__mf_check_disk_space(dm_in const char *pcDir, dm_in uint64 u64TotalBytes)
{
  uint64 u64Free = 0u;
  uint64 u64Extra = 0u;
  uint64 u64Need = 0u;
  int iRc = DM_SUCCESS;

  iRc = dm_fs_mkdir_p(pcDir, 0700);
  if ((DM_SUCCESS != iRc) && (DM_EXISTS != iRc))
  {
    return iRc;
  }
  iRc = yw_plat_disk_free_bytes(pcDir, &u64Free);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  u64Extra = (u64TotalBytes / 5u) + ((0u != (u64TotalBytes % 5u)) ? 1u : 0u);
  if (u64TotalBytes > (UINT64_MAX - u64Extra))
  {
    return YW_ERR_MODEL_DISK_FULL;
  }
  u64Need = u64TotalBytes + u64Extra;
  return (u64Free >= u64Need) ? DM_SUCCESS : YW_ERR_MODEL_DISK_FULL;
}

static int yw__mf_default_downloader(dm_in const yw_http_dl_opt_st *pstOpt, dm_io void *pvCtx)
{
  (void)pvCtx;
  return yw_plat_http_download(pstOpt);
}

static void yw__mf_on_async_close(dm_io dm_handle_st *pstHandle)
{
  dm_free_tag(pstHandle);
  return;
}

static void yw__mf_push_prog_locked(dm_io yw_manifest_t *pstMf, dm_in uint32 u32Idx,
                                    dm_in yw_model_prog_cb pfProg, dm_io void *pvUser)
{
  if (NULL == pfProg)
  {
    return;
  }
  if (pstMf->u32ProgCnt >= YW__MF_PROG_Q_CAP)
  {
    /* 队列满时覆盖队尾最新进度，保证终态必达 */
    uint32 u32Last = (pstMf->u32ProgTail + YW__MF_PROG_Q_CAP - 1u) % YW__MF_PROG_Q_CAP;
    pstMf->astProgQ[u32Last].stInfo = pstMf->astInfos[u32Idx];
    pstMf->astProgQ[u32Last].pfProg = pfProg;
    pstMf->astProgQ[u32Last].pvUser = pvUser;
  }
  else
  {
    pstMf->astProgQ[pstMf->u32ProgTail].stInfo = pstMf->astInfos[u32Idx];
    pstMf->astProgQ[pstMf->u32ProgTail].pfProg = pfProg;
    pstMf->astProgQ[pstMf->u32ProgTail].pvUser = pvUser;
    pstMf->u32ProgTail = (pstMf->u32ProgTail + 1u) % YW__MF_PROG_Q_CAP;
    pstMf->u32ProgCnt++;
  }
  if (NULL != pstMf->pstProgAsync)
  {
    (void)dm_async_send(pstMf->pstProgAsync);
  }
  return;
}

static void yw__mf_drain_prog_q(dm_io yw_manifest_t *pstMf)
{
  for (;;)
  {
    yw__mf_prog_item_st stItem;

    dm_mutex_lock(&pstMf->stLock);
    if (0u == pstMf->u32ProgCnt)
    {
      dm_mutex_unlock(&pstMf->stLock);
      break;
    }
    stItem = pstMf->astProgQ[pstMf->u32ProgHead];
    pstMf->u32ProgHead = (pstMf->u32ProgHead + 1u) % YW__MF_PROG_Q_CAP;
    pstMf->u32ProgCnt--;
    dm_mutex_unlock(&pstMf->stLock);

    if (NULL != stItem.pfProg)
    {
      stItem.pfProg(&stItem.stInfo, stItem.pvUser);
    }
  }
  return;
}

static void yw__mf_drain_verify_q(dm_io yw_manifest_t *pstMf, dm_in bool_t bCanceled)
{
  for (;;)
  {
    yw__mf_verify_res_st stRes;

    dm_mutex_lock(&pstMf->stLock);
    if (0u == pstMf->u32VerifyOutCnt)
    {
      dm_mutex_unlock(&pstMf->stLock);
      break;
    }
    stRes = pstMf->astVerifyOutQ[pstMf->u32VerifyOutHead];
    pstMf->u32VerifyOutHead = (pstMf->u32VerifyOutHead + 1u) % YW__MF_VERIFY_Q_CAP;
    pstMf->u32VerifyOutCnt--;
    dm_mutex_unlock(&pstMf->stLock);

    if (NULL != stRes.pfOnDone)
    {
      stRes.pfOnDone(stRes.acModelID, (DM_TRUE == bCanceled) ? DM_FAILD : stRes.iErr, stRes.eState,
                     stRes.pvUser);
    }
  }
  return;
}

static void yw__mf_on_prog_async(dm_io dm_async_st *pstAsync)
{
  yw_manifest_t *pstMf = (yw_manifest_t *)pstAsync->data;

  if (NULL == pstMf)
  {
    return;
  }
  yw__mf_drain_prog_q(pstMf);
  yw__mf_drain_verify_q(pstMf, DM_FALSE);
  return;
}

static int yw__mf_http_prog_bridge(dm_in uint64 u64Done, dm_in uint64 u64Total, dm_io void *pvUser)
{
  yw__mf_dl_prog_ctx_st *pstCtx = (yw__mf_dl_prog_ctx_st *)pvUser;
  yw_manifest_t *pstMf = NULL;
  uint8 u8Cancel = 0u;

  (void)u64Total;
  if ((NULL == pstCtx) || (NULL == pstCtx->pstMf))
  {
    return 1;
  }
  pstMf = pstCtx->pstMf;
  dm_mutex_lock(&pstMf->stLock);
  u8Cancel = (0u != pstMf->u8CancelReq) || (0u != pstMf->u8Stop);
  pstMf->astInfos[pstCtx->u32ModelIdx].u64DoneBytes = pstCtx->u64BaseBytes + u64Done;
  yw__mf_push_prog_locked(pstMf, pstCtx->u32ModelIdx, pstCtx->pfProg, pstCtx->pvUser);
  dm_mutex_unlock(&pstMf->stLock);
  return (0u != u8Cancel) ? 1 : 0;
}

static void yw__mf_exec_download_job(dm_io yw_manifest_t *pstMf,
                                     dm_in const yw__mf_dl_job_st *pstJob)
{
  yw_model_spec_st stSpec;
  char acDir[YW__MF_PATH_MAX];
  yw_manifest_dl_fn pfDl = NULL;
  void *pvDlCtx = NULL;
  uint64 u64BaseDone = 0u;
  uint8 u8I = 0u;
  int iFinalRc = DM_SUCCESS;
  yw_model_state_et eFinalState = YW_MODEL_STANDBY;

  dm_mutex_lock(&pstMf->stLock);
  stSpec = pstMf->astSpecs[pstJob->u32ModelIdx];
  memcpy(acDir, pstMf->acModelDir, sizeof(acDir));
  pfDl = (NULL != pstMf->pfDownloader) ? pstMf->pfDownloader : yw__mf_default_downloader;
  pvDlCtx = pstMf->pvDlCtx;
  pstMf->astInfos[pstJob->u32ModelIdx].eState = YW_MODEL_DOWNLOADING;
  pstMf->astInfos[pstJob->u32ModelIdx].u64DoneBytes = 0u;
  yw__mf_push_prog_locked(pstMf, pstJob->u32ModelIdx, pstJob->pfProg, pstJob->pvUser);
  dm_mutex_unlock(&pstMf->stLock);

  for (u8I = 0u; u8I < stSpec.u8FileCount; u8I++)
  {
    const yw_model_file_spec_st *pstFs = &stSpec.astFiles[u8I];
    uint8 u8Mir = (pstJob->u8MirrorIdx < pstFs->u8MirrorCount) ? pstJob->u8MirrorIdx : 0u;
    char acFinal[YW__MF_PATH_MAX];
    char acPart[YW__MF_PATH_MAX];
    yw_http_dl_opt_st stOpt;
    yw__mf_dl_prog_ctx_st stProgCtx;
    int iRc = DM_SUCCESS;

    if ((DM_SUCCESS !=
         yw__mf_join_path(acDir, pstFs->stFile.acFileName, acFinal, sizeof(acFinal))) ||
        (snprintf(acPart, sizeof(acPart), "%s.part", acFinal) >= (int)sizeof(acPart)))
    {
      iFinalRc = DM_RANGE;
      eFinalState = YW_MODEL_NONE;
      break;
    }

    memset(&stProgCtx, 0, sizeof(stProgCtx));
    stProgCtx.pstMf = pstMf;
    stProgCtx.u32ModelIdx = pstJob->u32ModelIdx;
    stProgCtx.u64BaseBytes = u64BaseDone;
    stProgCtx.pfProg = pstJob->pfProg;
    stProgCtx.pvUser = pstJob->pvUser;

    memset(&stOpt, 0, sizeof(stOpt));
    stOpt.pcUrl = pstFs->aacMirrorUrls[u8Mir];
    stOpt.pcDestPartPath = acPart;
    stOpt.ppcAllowHost = g_apcMfAllowHosts;
    stOpt.u32AllowHostCnt = YW__MF_ALLOW_HOST_CNT;
    stOpt.u32TimeoutMs = YW_PLAT_HTTP_TIMEOUT_DEFAULT_MS;
    stOpt.pfProg = yw__mf_http_prog_bridge;
    stOpt.pvUser = &stProgCtx;

    iRc = yw_manifest_check_url(stOpt.pcUrl);
    if (DM_SUCCESS == iRc)
    {
      iRc = pfDl(&stOpt, pvDlCtx);
    }
    if (DM_SUCCESS != iRc)
    {
      yw__mf_unlink_quiet(acPart);
      iFinalRc = iRc;
      eFinalState = YW_MODEL_NONE;
      break;
    }

    dm_mutex_lock(&pstMf->stLock);
    pstMf->astInfos[pstJob->u32ModelIdx].eState = YW_MODEL_VERIFYING;
    yw__mf_push_prog_locked(pstMf, pstJob->u32ModelIdx, pstJob->pfProg, pstJob->pvUser);
    dm_mutex_unlock(&pstMf->stLock);

    iRc = yw__mf_stream_verify_file(acPart, &pstFs->stFile, NULL);
    if (DM_SUCCESS != iRc)
    {
      yw__mf_unlink_quiet(acPart);
      iFinalRc = iRc;
      eFinalState = ((YW_ERR_MODEL_TAMPERED == iRc) || (YW_ERR_MODEL_FORMAT == iRc))
                        ? YW_MODEL_TAMPERED
                        : YW_MODEL_NONE;
      break;
    }
    iRc = yw__mf_rename_atomic(acPart, acFinal);
    if (DM_SUCCESS != iRc)
    {
      yw__mf_unlink_quiet(acPart);
      iFinalRc = iRc;
      eFinalState = YW_MODEL_NONE;
      break;
    }
    u64BaseDone += pstFs->stFile.u64ExpectedBytes;
  }

  dm_mutex_lock(&pstMf->stLock);
  pstMf->astInfos[pstJob->u32ModelIdx].eState = eFinalState;
  pstMf->astInfos[pstJob->u32ModelIdx].u64DoneBytes =
      (YW_MODEL_STANDBY == eFinalState) ? pstMf->astInfos[pstJob->u32ModelIdx].u64TotalBytes : 0u;
  pstMf->iLastDlErr = iFinalRc;
  pstMf->u8DlActive = 0u;
  pstMf->u8CancelReq = 0u;
  yw__mf_push_prog_locked(pstMf, pstJob->u32ModelIdx, pstJob->pfProg, pstJob->pvUser);
  dm_mutex_unlock(&pstMf->stLock);
  return;
}

static void yw__mf_exec_verify_job(dm_io yw_manifest_t *pstMf,
                                   dm_in const yw__mf_verify_job_st *pstVJob)
{
  yw_verified_model_st stVerified;
  yw_model_state_et eState = YW_MODEL_NONE;
  int iRc = DM_SUCCESS;
  int iIdx = -1;

  memset(&stVerified, 0, sizeof(stVerified));
  iRc = yw_manifest_verify_model(pstMf, pstVJob->acModelID, &stVerified);

  dm_mutex_lock(&pstMf->stLock);
  iIdx = yw__mf_find_model_idx(pstMf, pstVJob->acModelID);
  if (iIdx >= 0)
  {
    eState = pstMf->astInfos[iIdx].eState;
  }
  if (pstMf->u32VerifyOutCnt < YW__MF_VERIFY_Q_CAP)
  {
    yw__mf_verify_res_st *pstOut = &pstMf->astVerifyOutQ[pstMf->u32VerifyOutTail];
    memcpy(pstOut->acModelID, pstVJob->acModelID, sizeof(pstOut->acModelID));
    pstOut->iErr = iRc;
    pstOut->eState = eState;
    pstOut->pfOnDone = pstVJob->pfOnDone;
    pstOut->pvUser = pstVJob->pvUser;
    pstMf->u32VerifyOutTail = (pstMf->u32VerifyOutTail + 1u) % YW__MF_VERIFY_Q_CAP;
    pstMf->u32VerifyOutCnt++;
    if (NULL != pstMf->pstProgAsync)
    {
      (void)dm_async_send(pstMf->pstProgAsync);
    }
  }
  dm_mutex_unlock(&pstMf->stLock);
  return;
}

static void yw__mf_worker_entry(dm_io void *pvArg)
{
  yw_manifest_t *pstMf = (yw_manifest_t *)pvArg;

  for (;;)
  {
    yw__mf_dl_job_st stJob;
    yw__mf_verify_job_st stVJob;
    uint8 u8DoVerify = 0u;

    dm_mutex_lock(&pstMf->stLock);
    while ((0u == pstMf->u8HasPendingJob) && (0u == pstMf->u32VerifyInCnt) && (0u == pstMf->u8Stop))
    {
      dm_cond_wait(&pstMf->stCond, &pstMf->stLock);
    }
    if (0u != pstMf->u8Stop)
    {
      dm_mutex_unlock(&pstMf->stLock);
      break;
    }
    if (pstMf->u32VerifyInCnt > 0u)
    {
      stVJob = pstMf->astVerifyInQ[pstMf->u32VerifyInHead];
      pstMf->u32VerifyInHead = (pstMf->u32VerifyInHead + 1u) % YW__MF_VERIFY_Q_CAP;
      pstMf->u32VerifyInCnt--;
      u8DoVerify = 1u;
    }
    else
    {
      stJob = pstMf->stPendingJob;
      pstMf->u8HasPendingJob = 0u;
    }
    dm_mutex_unlock(&pstMf->stLock);

    if (0u != u8DoVerify)
    {
      yw__mf_exec_verify_job(pstMf, &stVJob);
    }
    else
    {
      yw__mf_exec_download_job(pstMf, &stJob);
    }
  }
  return;
}

static int yw__mf_validate_and_load_specs(dm_io yw_manifest_t *pstMf,
                                          dm_in const yw_model_spec_st *pastSpecs,
                                          dm_in uint32 u32SpecCnt)
{
  uint32 u32I = 0u;

  if ((NULL == pastSpecs) || (0u == u32SpecCnt) || (u32SpecCnt > YW_MODEL_CATALOG_MAX))
  {
    return DM_INVALID;
  }
  for (u32I = 0u; u32I < u32SpecCnt; u32I++)
  {
    const yw_model_spec_st *pstS = &pastSpecs[u32I];
    yw_model_info_st *pstInfo = &pstMf->astInfos[u32I];
    uint64 u64Total = 0u;
    uint8 u8F = 0u;

    if (('\0' == pstS->acModelID[0]) || (0u == pstS->u8FileCount) ||
        (pstS->u8FileCount > YW_MODEL_MAX_FILES))
    {
      return DM_INVALID;
    }
    pstMf->astSpecs[u32I] = *pstS;
    memset(pstInfo, 0, sizeof(*pstInfo));
    yw_str_copy(pstInfo->acModelID, sizeof(pstInfo->acModelID), pstS->acModelID);
    yw_str_copy(pstInfo->acOrgWhitelist, sizeof(pstInfo->acOrgWhitelist), pstS->acOrgWhitelist);
    pstInfo->u8FileCount = pstS->u8FileCount;
    pstInfo->eState = YW_MODEL_NONE;

    for (u8F = 0u; u8F < pstS->u8FileCount; u8F++)
    {
      const yw_model_file_spec_st *pstFs = &pstS->astFiles[u8F];
      if ((DM_SUCCESS != yw_manifest_check_filename(pstFs->stFile.acFileName)) ||
          (!yw__mf_is_hex64(pstFs->stFile.acSha256Hex)) || (0u == pstFs->stFile.u64ExpectedBytes))
      {
        return YW_ERR_MODEL_FORMAT;
      }
      pstInfo->astFiles[u8F] = pstFs->stFile;
      if (u64Total > (UINT64_MAX - pstFs->stFile.u64ExpectedBytes))
      {
        return DM_OVERFLOW;
      }
      u64Total += pstFs->stFile.u64ExpectedBytes;
    }
    pstInfo->u64TotalBytes = u64Total;
  }
  pstMf->u32Count = u32SpecCnt;
  return DM_SUCCESS;
}

static void yw__mf_refresh_existing_locked(dm_io yw_manifest_t *pstMf)
{
  uint32 u32I = 0u;

  for (u32I = 0u; u32I < pstMf->u32Count; u32I++)
  {
    const yw_model_spec_st *pstS = &pstMf->astSpecs[u32I];
    yw_model_info_st *pstInfo = &pstMf->astInfos[u32I];
    bool_t bAllPresent = DM_TRUE;
    uint8 u8F = 0u;

    if ((YW_MODEL_DOWNLOADING == pstInfo->eState) || (YW_MODEL_VERIFYING == pstInfo->eState) ||
        (YW_MODEL_LOADED == pstInfo->eState))
    {
      continue;
    }
    for (u8F = 0u; u8F < pstS->u8FileCount; u8F++)
    {
      char acPath[YW__MF_PATH_MAX];
      yw_plat_file_id_st stId;

      memset(&stId, 0, sizeof(stId));
      if ((DM_SUCCESS != yw__mf_join_path(pstMf->acModelDir, pstS->astFiles[u8F].stFile.acFileName,
                                          acPath, sizeof(acPath))) ||
          (DM_SUCCESS != yw_plat_check_file_safe(acPath, &stId)) ||
          (stId.u64Size != pstS->astFiles[u8F].stFile.u64ExpectedBytes))
      {
        bAllPresent = DM_FALSE;
        break;
      }
    }
    if (DM_TRUE == bAllPresent)
    {
      pstInfo->eState = YW_MODEL_STANDBY;
      pstInfo->u64DoneBytes = pstInfo->u64TotalBytes;
    }
    else
    {
      pstInfo->eState = YW_MODEL_NONE;
      pstInfo->u64DoneBytes = 0u;
    }
  }
  return;
}

int yw_manifest_create_with_specs(dm_in const char *pcModelDir,
                                  dm_in const yw_model_spec_st *pastSpecs, dm_in uint32 u32SpecCnt,
                                  dm_out yw_manifest_t **ppstOut)
{
  yw_manifest_t *pstMf = NULL;
  size_t uDirLen = 0u;
  int iRc = DM_SUCCESS;

  if ((NULL == pcModelDir) || ('\0' == pcModelDir[0]) || (NULL == ppstOut))
  {
    return DM_INVALID;
  }
  *ppstOut = NULL;
  uDirLen = strlen(pcModelDir);
  if (uDirLen >= YW__MF_PATH_MAX)
  {
    return DM_RANGE;
  }

  pstMf = (yw_manifest_t *)dm_calloc_tag(1u, sizeof(*pstMf), YW_MEM_TAG_MANIFEST);
  if (NULL == pstMf)
  {
    return DM_ALLOC;
  }
  memcpy(pstMf->acModelDir, pcModelDir, uDirLen + 1u);
  pstMf->pfDownloader = yw__mf_default_downloader;

  iRc = yw__mf_validate_and_load_specs(pstMf, pastSpecs, u32SpecCnt);
  if (DM_SUCCESS != iRc)
  {
    goto cleanup;
  }
  yw__mf_refresh_existing_locked(pstMf);
  if (0 != dm_mutex_init(&pstMf->stLock))
  {
    iRc = DM_ALLOC;
    goto cleanup;
  }
  pstMf->u8LockInited = 1u;
  if (0 != dm_cond_init(&pstMf->stCond))
  {
    iRc = DM_ALLOC;
    goto cleanup;
  }
  pstMf->u8CondInited = 1u;

  pstMf->pstProgAsync = (dm_async_st *)dm_malloc_tag(sizeof(dm_async_st), YW_MEM_TAG_MANIFEST);
  if (NULL == pstMf->pstProgAsync)
  {
    iRc = DM_ALLOC;
    goto cleanup;
  }
  if (0 != dm_async_init(dm_default_loop(), pstMf->pstProgAsync, yw__mf_on_prog_async))
  {
    dm_free_tag(pstMf->pstProgAsync);
    pstMf->pstProgAsync = NULL;
    iRc = DM_FAILD;
    goto cleanup;
  }
  pstMf->pstProgAsync->data = pstMf;

  if (0 != dm_thread_create(&pstMf->stWorker, yw__mf_worker_entry, pstMf))
  {
    iRc = DM_FAILD;
    goto cleanup;
  }
  pstMf->u8ThreadStarted = 1u;
  *ppstOut = pstMf;
  return DM_SUCCESS;

cleanup:
  yw_manifest_destroy(pstMf);
  return iRc;
}

int yw_manifest_create(dm_in const char *pcModelDir, dm_out yw_manifest_t **ppstOut)
{
  return yw_manifest_create_with_specs(
      pcModelDir, g_astBuiltinSpecs,
      (uint32)(sizeof(g_astBuiltinSpecs) / sizeof(g_astBuiltinSpecs[0])), ppstOut);
}

void yw_manifest_destroy(dm_io yw_manifest_t *pstMf)
{
  dm_async_st *pstAsync = NULL;

  if (NULL == pstMf)
  {
    return;
  }
  if (0u != pstMf->u8ThreadStarted)
  {
    dm_mutex_lock(&pstMf->stLock);
    pstMf->u8Stop = 1u;
    pstMf->u8CancelReq = 1u;
    dm_cond_broadcast(&pstMf->stCond);
    dm_mutex_unlock(&pstMf->stLock);
    (void)dm_thread_join(&pstMf->stWorker);
    pstMf->u8ThreadStarted = 0u;
  }
  /* 释放尚未投递回主线程的异步校验回调上下文，杜绝内存泄漏 */
  while (pstMf->u32VerifyInCnt > 0u)
  {
    yw__mf_verify_job_st stVJob = pstMf->astVerifyInQ[pstMf->u32VerifyInHead];
    pstMf->u32VerifyInHead = (pstMf->u32VerifyInHead + 1u) % YW__MF_VERIFY_Q_CAP;
    pstMf->u32VerifyInCnt--;
    if (NULL != stVJob.pfOnDone)
    {
      stVJob.pfOnDone(stVJob.acModelID, DM_FAILD, YW_MODEL_NONE, stVJob.pvUser);
    }
  }
  if (0u != pstMf->u8LockInited)
  {
    yw__mf_drain_verify_q(pstMf, DM_TRUE);
  }
  if (NULL != pstMf->pstProgAsync)
  {
    pstAsync = pstMf->pstProgAsync;
    pstMf->pstProgAsync = NULL;
    pstAsync->data = NULL;
    if (!dm_is_closing((dm_handle_st *)pstAsync))
    {
      dm_close((dm_handle_st *)pstAsync, yw__mf_on_async_close);
    }
  }
  if (0u != pstMf->u8CondInited)
  {
    dm_cond_destroy(&pstMf->stCond);
    pstMf->u8CondInited = 0u;
  }
  if (0u != pstMf->u8LockInited)
  {
    dm_mutex_destroy(&pstMf->stLock);
    pstMf->u8LockInited = 0u;
  }
  dm_free_tag(pstMf);
  return;
}

int yw_manifest_set_dir(dm_io yw_manifest_t *pstMf, dm_in const char *pcModelDir)
{
  size_t uLen = 0u;

  if ((NULL == pstMf) || (NULL == pcModelDir) || ('\0' == pcModelDir[0]))
  {
    return DM_INVALID;
  }
  uLen = strlen(pcModelDir);
  if (uLen >= YW__MF_PATH_MAX)
  {
    return DM_RANGE;
  }
  dm_mutex_lock(&pstMf->stLock);
  if ((0u != pstMf->u8DlActive) || (0u != pstMf->u8HasPendingJob))
  {
    dm_mutex_unlock(&pstMf->stLock);
    return DM_BUSY;
  }
  memcpy(pstMf->acModelDir, pcModelDir, uLen + 1u);
  yw__mf_refresh_existing_locked(pstMf);
  dm_mutex_unlock(&pstMf->stLock);
  return DM_SUCCESS;
}

int yw_manifest_set_downloader(dm_io yw_manifest_t *pstMf, dm_in yw_manifest_dl_fn pfDl,
                               dm_io void *pvCtx)
{
  if (NULL == pstMf)
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstMf->stLock);
  if ((0u != pstMf->u8DlActive) || (0u != pstMf->u8HasPendingJob))
  {
    dm_mutex_unlock(&pstMf->stLock);
    return DM_BUSY;
  }
  pstMf->pfDownloader = (NULL != pfDl) ? pfDl : yw__mf_default_downloader;
  pstMf->pvDlCtx = pvCtx;
  dm_mutex_unlock(&pstMf->stLock);
  return DM_SUCCESS;
}

int yw_manifest_list(dm_in const yw_manifest_t *pstMf, dm_out yw_model_info_st *pastOut,
                     dm_in uint32 u32Max, dm_out uint32 *pu32CountOut)
{
  yw_manifest_t *pstMut = (yw_manifest_t *)pstMf;
  uint32 u32Copy = 0u;
  uint32 u32I = 0u;

  if ((NULL == pstMf) || (NULL == pastOut) || (NULL == pu32CountOut))
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstMut->stLock);
  u32Copy = (pstMut->u32Count < u32Max) ? pstMut->u32Count : u32Max;
  for (u32I = 0u; u32I < u32Copy; u32I++)
  {
    pastOut[u32I] = pstMut->astInfos[u32I];
  }
  dm_mutex_unlock(&pstMut->stLock);
  *pu32CountOut = u32Copy;
  return DM_SUCCESS;
}

int yw_manifest_download_async(dm_io yw_manifest_t *pstMf, dm_in const char *pcModelID,
                               dm_in uint8 u8MirrorIdx, dm_in yw_model_prog_cb pfProg,
                               dm_io void *pvUser)
{
  int iIdx = -1;
  uint64 u64Total = 0u;
  char acDir[YW__MF_PATH_MAX];
  yw_model_spec_st stSpec;
  uint8 u8F = 0u;
  int iRc = DM_SUCCESS;

  if ((NULL == pstMf) || (NULL == pcModelID))
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstMf->stLock);
  iIdx = yw__mf_find_model_idx(pstMf, pcModelID);
  if (iIdx < 0)
  {
    dm_mutex_unlock(&pstMf->stLock);
    return DM_NOT_FOUND;
  }
  if ((0u != pstMf->u8DlActive) || (0u != pstMf->u8HasPendingJob))
  {
    dm_mutex_unlock(&pstMf->stLock);
    return DM_BUSY;
  }
  stSpec = pstMf->astSpecs[iIdx];
  u64Total = pstMf->astInfos[iIdx].u64TotalBytes;
  memcpy(acDir, pstMf->acModelDir, sizeof(acDir));
  dm_mutex_unlock(&pstMf->stLock);

  /* 前置校验全部待下载 URL 命中 12 域名白名单 */
  for (u8F = 0u; u8F < stSpec.u8FileCount; u8F++)
  {
    uint8 u8Mir = (u8MirrorIdx < stSpec.astFiles[u8F].u8MirrorCount) ? u8MirrorIdx : 0u;
    if (0u == stSpec.astFiles[u8F].u8MirrorCount)
    {
      return YW_ERR_MODEL_HOST_DENY;
    }
    iRc = yw_manifest_check_url(stSpec.astFiles[u8F].aacMirrorUrls[u8Mir]);
    if (DM_SUCCESS != iRc)
    {
      return iRc;
    }
  }
  /* 前置 1.2x 磁盘可用空间硬预检 */
  iRc = yw__mf_check_disk_space(acDir, u64Total);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }

  dm_mutex_lock(&pstMf->stLock);
  if ((0u != pstMf->u8DlActive) || (0u != pstMf->u8HasPendingJob))
  {
    dm_mutex_unlock(&pstMf->stLock);
    return DM_BUSY;
  }
  pstMf->stPendingJob.u32ModelIdx = (uint32)iIdx;
  pstMf->stPendingJob.u8MirrorIdx = u8MirrorIdx;
  pstMf->stPendingJob.pfProg = pfProg;
  pstMf->stPendingJob.pvUser = pvUser;
  pstMf->u8HasPendingJob = 1u;
  pstMf->u8DlActive = 1u;
  pstMf->u8CancelReq = 0u;
  pstMf->u32ActiveIdx = (uint32)iIdx;
  pstMf->iLastDlErr = DM_SUCCESS;
  dm_cond_signal(&pstMf->stCond);
  dm_mutex_unlock(&pstMf->stLock);
  return DM_SUCCESS;
}

int yw_manifest_cancel(dm_io yw_manifest_t *pstMf, dm_in const char *pcModelID)
{
  int iIdx = -1;

  if ((NULL == pstMf) || (NULL == pcModelID))
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstMf->stLock);
  iIdx = yw__mf_find_model_idx(pstMf, pcModelID);
  if (iIdx < 0)
  {
    dm_mutex_unlock(&pstMf->stLock);
    return DM_NOT_FOUND;
  }
  if ((0u != pstMf->u8DlActive) && (pstMf->u32ActiveIdx == (uint32)iIdx))
  {
    pstMf->u8CancelReq = 1u;
  }
  dm_mutex_unlock(&pstMf->stLock);
  return DM_SUCCESS;
}

int yw_manifest_delete(dm_io yw_manifest_t *pstMf, dm_in const char *pcModelID)
{
  yw_model_spec_st stSpec;
  char acDir[YW__MF_PATH_MAX];
  int iIdx = -1;
  uint8 u8F = 0u;

  if ((NULL == pstMf) || (NULL == pcModelID))
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstMf->stLock);
  iIdx = yw__mf_find_model_idx(pstMf, pcModelID);
  if (iIdx < 0)
  {
    dm_mutex_unlock(&pstMf->stLock);
    return DM_NOT_FOUND;
  }
  if ((0u != pstMf->u8DlActive) && (pstMf->u32ActiveIdx == (uint32)iIdx))
  {
    dm_mutex_unlock(&pstMf->stLock);
    return DM_BUSY;
  }
  stSpec = pstMf->astSpecs[iIdx];
  memcpy(acDir, pstMf->acModelDir, sizeof(acDir));
  dm_mutex_unlock(&pstMf->stLock);

  for (u8F = 0u; u8F < stSpec.u8FileCount; u8F++)
  {
    char acPath[YW__MF_PATH_MAX];
    char acPart[YW__MF_PATH_MAX];

    if (DM_SUCCESS ==
        yw__mf_join_path(acDir, stSpec.astFiles[u8F].stFile.acFileName, acPath, sizeof(acPath)))
    {
      yw__mf_unlink_quiet(acPath);
      if (snprintf(acPart, sizeof(acPart), "%s.part", acPath) < (int)sizeof(acPart))
      {
        yw__mf_unlink_quiet(acPart);
      }
    }
  }

  dm_mutex_lock(&pstMf->stLock);
  pstMf->astInfos[iIdx].eState = YW_MODEL_NONE;
  pstMf->astInfos[iIdx].u64DoneBytes = 0u;
  dm_mutex_unlock(&pstMf->stLock);
  return DM_SUCCESS;
}

int yw_manifest_verify_model(dm_io yw_manifest_t *pstMf, dm_in const char *pcModelID,
                             dm_out yw_verified_model_st *pstVerifiedOut)
{
  yw_model_spec_st stSpec;
  yw_verified_model_st stResult;
  char acDir[YW__MF_PATH_MAX];
  int iIdx = -1;
  uint8 u8F = 0u;
  int iRc = DM_SUCCESS;

  if ((NULL == pstMf) || (NULL == pcModelID))
  {
    return DM_INVALID;
  }
  if (NULL != pstVerifiedOut)
  {
    memset(pstVerifiedOut, 0, sizeof(*pstVerifiedOut));
  }
  dm_mutex_lock(&pstMf->stLock);
  iIdx = yw__mf_find_model_idx(pstMf, pcModelID);
  if (iIdx < 0)
  {
    dm_mutex_unlock(&pstMf->stLock);
    return DM_NOT_FOUND;
  }
  stSpec = pstMf->astSpecs[iIdx];
  memcpy(acDir, pstMf->acModelDir, sizeof(acDir));
  dm_mutex_unlock(&pstMf->stLock);

  iRc = yw_plat_check_dir_safe(acDir);
  if (DM_NOT_FOUND == iRc)
  {
    return YW_ERR_MODEL_MISSING;
  }
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  /* 主动清扫目录内任何偷放的 Pickle/PyTorch 危险文件（TC-SEC-02） */
  if (0 != yw__mf_purge_rogue_pickle_files(acDir))
  {
    dm_mutex_lock(&pstMf->stLock);
    pstMf->astInfos[iIdx].eState = YW_MODEL_TAMPERED;
    pstMf->astInfos[iIdx].u64DoneBytes = 0u;
    dm_mutex_unlock(&pstMf->stLock);
    return YW_ERR_MODEL_FORMAT;
  }

  memset(&stResult, 0, sizeof(stResult));
  stResult.u8FileCount = stSpec.u8FileCount;
  for (u8F = 0u; u8F < stSpec.u8FileCount; u8F++)
  {
    char acPath[YW__MF_PATH_MAX];
    const yw_model_file_st *pstFile = &stSpec.astFiles[u8F].stFile;

    iRc = yw_manifest_check_filename(pstFile->acFileName);
    if (DM_SUCCESS != iRc)
    {
      break;
    }
    iRc = yw__mf_join_path(acDir, pstFile->acFileName, acPath, sizeof(acPath));
    if (DM_SUCCESS != iRc)
    {
      break;
    }
    iRc = yw__mf_stream_verify_file(acPath, pstFile, &stResult.astFiles[u8F]);
    if (DM_SUCCESS != iRc)
    {
      break;
    }
  }

  dm_mutex_lock(&pstMf->stLock);
  if (DM_SUCCESS == iRc)
  {
    if (YW_MODEL_LOADED != pstMf->astInfos[iIdx].eState)
    {
      pstMf->astInfos[iIdx].eState = YW_MODEL_STANDBY;
    }
    pstMf->astInfos[iIdx].u64DoneBytes = pstMf->astInfos[iIdx].u64TotalBytes;
  }
  else if ((YW_ERR_MODEL_TAMPERED == iRc) || (YW_ERR_MODEL_FORMAT == iRc))
  {
    pstMf->astInfos[iIdx].eState = YW_MODEL_TAMPERED;
    pstMf->astInfos[iIdx].u64DoneBytes = 0u;
  }
  else if (YW_ERR_MODEL_MISSING == iRc)
  {
    pstMf->astInfos[iIdx].eState = YW_MODEL_NONE;
    pstMf->astInfos[iIdx].u64DoneBytes = 0u;
  }
  dm_mutex_unlock(&pstMf->stLock);

  if ((DM_SUCCESS == iRc) && (NULL != pstVerifiedOut))
  {
    *pstVerifiedOut = stResult;
  }
  return iRc;
}

int yw_manifest_verify_async(dm_io yw_manifest_t *pstMf, dm_in const char *pcModelID,
                             dm_in yw_model_verify_cb pfOnDone, dm_io void *pvUser)
{
  int iIdx = -1;
  size_t uLen = 0u;

  if ((NULL == pstMf) || (NULL == pcModelID) || ('\0' == pcModelID[0]))
  {
    return DM_INVALID;
  }
  uLen = strlen(pcModelID);
  if (uLen >= 64u)
  {
    return DM_RANGE;
  }
  dm_mutex_lock(&pstMf->stLock);
  iIdx = yw__mf_find_model_idx(pstMf, pcModelID);
  if (iIdx < 0)
  {
    dm_mutex_unlock(&pstMf->stLock);
    return DM_NOT_FOUND;
  }
  if ((0u != pstMf->u8Stop) ||
      ((pstMf->u32VerifyInCnt + pstMf->u32VerifyOutCnt) >= YW__MF_VERIFY_Q_CAP))
  {
    dm_mutex_unlock(&pstMf->stLock);
    return DM_BUSY;
  }
  memcpy(pstMf->astVerifyInQ[pstMf->u32VerifyInTail].acModelID, pcModelID, uLen + 1u);
  pstMf->astVerifyInQ[pstMf->u32VerifyInTail].pfOnDone = pfOnDone;
  pstMf->astVerifyInQ[pstMf->u32VerifyInTail].pvUser = pvUser;
  pstMf->u32VerifyInTail = (pstMf->u32VerifyInTail + 1u) % YW__MF_VERIFY_Q_CAP;
  pstMf->u32VerifyInCnt++;
  dm_cond_signal(&pstMf->stCond);
  dm_mutex_unlock(&pstMf->stLock);
  return DM_SUCCESS;
}

int yw_manifest_set_loaded(dm_io yw_manifest_t *pstMf, dm_in const char *pcModelID,
                           dm_in bool_t bLoaded)
{
  int iIdx = -1;

  if ((NULL == pstMf) || (NULL == pcModelID))
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstMf->stLock);
  iIdx = yw__mf_find_model_idx(pstMf, pcModelID);
  if (iIdx < 0)
  {
    dm_mutex_unlock(&pstMf->stLock);
    return DM_NOT_FOUND;
  }
  if (DM_TRUE == bLoaded)
  {
    pstMf->astInfos[iIdx].eState = YW_MODEL_LOADED;
  }
  else if (YW_MODEL_LOADED == pstMf->astInfos[iIdx].eState)
  {
    pstMf->astInfos[iIdx].eState = YW_MODEL_STANDBY;
  }
  dm_mutex_unlock(&pstMf->stLock);
  return DM_SUCCESS;
}

int yw_manifest_dir_get(dm_in const yw_manifest_t *pstMf, dm_out char *pcOut, dm_in size_t uCap)
{
  yw_manifest_t *pstMut = (yw_manifest_t *)pstMf;

  if ((NULL == pstMf) || (NULL == pcOut) || (0u == uCap))
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstMut->stLock);
  (void)snprintf(pcOut, uCap, "%s", pstMut->acModelDir);
  dm_mutex_unlock(&pstMut->stLock);
  return DM_SUCCESS;
}

int yw_manifest_last_download_err(dm_in const yw_manifest_t *pstMf)
{
  yw_manifest_t *pstMut = (yw_manifest_t *)pstMf;
  int iErr = DM_SUCCESS;

  if (NULL == pstMf)
  {
    return DM_INVALID;
  }
  dm_mutex_lock(&pstMut->stLock);
  iErr = pstMut->iLastDlErr;
  dm_mutex_unlock(&pstMut->stLock);
  return iErr;
}
