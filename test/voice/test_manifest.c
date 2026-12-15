/**
 ******************************************************************************
 * @file    test_manifest.c
 * @brief   W2-A 多文件模型清单、反 Pickle、256KB SHA-256 篡改自毁与 8 域名白名单全量测试
 *          (TC-SEC-02 / TC-SEC-03 / TC-SEC-04 / TC-SEC-05)。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "plat/yw_plat_path.h"
#include "service/yw_cfg.h"
#include "service/yw_manifest.h"
#include <dm.h>
#include <dm/fs_util.h>
#include <dm/mem.h>
#include <dm/sha256.h>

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

static void yw__make_tmp_dir(dm_in const char *pcTag, dm_out char *pcOut, dm_in size_t uCap)
{
  char acTmp[256] = {0};
  size_t uLen = sizeof(acTmp);

  YW_CHECK(0 == dm_os_tmpdir(acTmp, &uLen));
  (void)snprintf(pcOut, uCap, "%s/yiwei_w2a_%s_%d", acTmp, pcTag, (int)dm_os_getpid());
  (void)dm_fs_rm_rf(pcOut);
  YW_CHECK(DM_OK == dm_fs_mkdir_p(pcOut, 0700));
  return;
}

static int yw__file_exists(dm_in const char *pcPath)
{
  yw_plat_file_id_st stId;

  return (DM_SUCCESS == yw_plat_check_file_safe(pcPath, &stId)) ? 1 : 0;
}

static void yw__sha256_hex_of_buf(dm_in const void *pvData, dm_in size_t uLen,
                                  dm_out char acHex[65])
{
  uint8 au8Dig[DM_SHA256_DIGEST_SIZE];

  YW_CHECK(DM_OK == dm_sha256_buf(pvData, uLen, au8Dig));
  YW_CHECK(DM_OK == dm_sha256_to_hex(au8Dig, acHex, 65u));
  return;
}

/* 构造跨 256KB 分块边界（300 KB）的合法 Protobuf 头部伪 ONNX 负载 */
static uint8 *yw__alloc_onnx_payload(dm_in size_t uSize, dm_in uint8 u8Seed)
{
  uint8 *pu8Buf = (uint8 *)dm_malloc(uSize);
  size_t uI = 0u;

  YW_CHECK(NULL != pu8Buf);
  if (NULL == pu8Buf)
  {
    return NULL;
  }
  /* 合法 Protobuf varint field 1 (ir_version=8) */
  pu8Buf[0] = 0x08u;
  pu8Buf[1] = 0x08u;
  for (uI = 2u; uI < uSize; uI++)
  {
    pu8Buf[uI] = (uint8)((uI * 31u + u8Seed) & 0xFFu);
  }
  return pu8Buf;
}

static uint8 *yw__alloc_gguf_payload(dm_in size_t uSize, dm_in uint8 u8Seed)
{
  uint8 *pu8Buf = (uint8 *)dm_malloc(uSize);
  size_t uI = 0u;

  YW_CHECK(NULL != pu8Buf);
  if (NULL == pu8Buf)
  {
    return NULL;
  }
  memcpy(pu8Buf, "GGUF", 4u);
  for (uI = 4u; uI < uSize; uI++)
  {
    pu8Buf[uI] = (uint8)((uI * 17u + u8Seed) & 0xFFu);
  }
  return pu8Buf;
}

static void yw__test_filename_and_host_whitelist(void)
{
  static const char *const s_apcGoodUrls[] = {
      "https://huggingface.co/org/model.onnx",
      "https://cdn-lfs.hf.co/repos/abc/model.onnx",
      "https://cdn-lfs-us-1.hf.co/repos/abc/model.onnx",
      "https://us.aws.cdn.hf.co/repos/abc/model.onnx",
      "https://cas-bridge.xethub.hf.co/xet/abc",
      "https://cas-server.xethub.hf.co/xet/def",
      "https://github.com/k2-fsa/sherpa-onnx/releases/download/v1/model.onnx",
      "https://objects.githubusercontent.com/github-production-release-asset/123",
      "https://release-assets.githubusercontent.com/github-production-release-asset/456",
      "https://modelscope.cn/models/k2-fsa/silero-vad/resolve/master/silero_vad.onnx",
      "https://cdn-lfs-cn-1.modelscope.cn/repos/abc/model.gguf",
      "https://cdn-lfs-us-1.modelscope.cn/repos/abc/model.gguf",
  };
  uint32 u32I = 0u;

  /* 合法格式白名单 */
  YW_CHECK(DM_SUCCESS == yw_manifest_check_filename("model.int8.onnx"));
  YW_CHECK(DM_SUCCESS == yw_manifest_check_filename("Qwen3-ASR.gguf"));
  YW_CHECK(DM_SUCCESS == yw_manifest_check_filename("tokens.txt"));

  /* 硬拒 Pickle / PyTorch / 穿越 / 末尾点与空白 / 非白名单扩展名 */
  YW_CHECK(YW_ERR_MODEL_FORMAT == yw_manifest_check_filename("evil.pt"));
  YW_CHECK(YW_ERR_MODEL_FORMAT == yw_manifest_check_filename("evil.PTH"));
  YW_CHECK(YW_ERR_MODEL_FORMAT == yw_manifest_check_filename("pytorch_model.bin"));
  YW_CHECK(YW_ERR_MODEL_FORMAT == yw_manifest_check_filename("weights.pkl"));
  YW_CHECK(YW_ERR_MODEL_FORMAT == yw_manifest_check_filename("weights.pickle"));
  YW_CHECK(YW_ERR_MODEL_FORMAT == yw_manifest_check_filename("model.ckpt"));
  YW_CHECK(YW_ERR_MODEL_FORMAT == yw_manifest_check_filename("model.onnx."));
  YW_CHECK(YW_ERR_MODEL_FORMAT == yw_manifest_check_filename("model.onnx "));
  YW_CHECK(YW_ERR_MODEL_FORMAT == yw_manifest_check_filename("../model.onnx"));
  YW_CHECK(YW_ERR_MODEL_FORMAT == yw_manifest_check_filename("dir/model.onnx"));
  YW_CHECK(YW_ERR_MODEL_FORMAT == yw_manifest_check_filename("model.onnx:ads"));
  YW_CHECK(YW_ERR_MODEL_FORMAT == yw_manifest_check_filename("readme.txt"));

  /* 12 域名官方源白名单（无通配符） */
  for (u32I = 0u; u32I < (uint32)(sizeof(s_apcGoodUrls) / sizeof(s_apcGoodUrls[0])); u32I++)
  {
    YW_CHECK(DM_SUCCESS == yw_manifest_check_url(s_apcGoodUrls[u32I]));
  }
  /* 拒收 http:// 降级、白名单外域名、子域欺骗、内网 IP、凭据注入 */
  YW_CHECK(YW_ERR_MODEL_HOST_DENY == yw_manifest_check_url("http://huggingface.co/org/model.onnx"));
  YW_CHECK(YW_ERR_MODEL_HOST_DENY == yw_manifest_check_url("https://evil.example.com/model.onnx"));
  YW_CHECK(YW_ERR_MODEL_HOST_DENY == yw_manifest_check_url("https://evil.cdn.hf.co/model.onnx"));
  YW_CHECK(YW_ERR_MODEL_HOST_DENY == yw_manifest_check_url("https://evil.modelscope.cn/m.gguf"));
  YW_CHECK(YW_ERR_MODEL_HOST_DENY == yw_manifest_check_url("https://127.0.0.1/model.onnx"));
  YW_CHECK(YW_ERR_MODEL_HOST_DENY ==
           yw_manifest_check_url("https://huggingface.co@evil.example.com/model.onnx"));
  return;
}

typedef struct yw_mock_dl
{
  const uint8 *pu8File0;
  size_t uLen0;
  const uint8 *pu8File1;
  size_t uLen1;
  int iForceErr;
  int iTamperFirstByte;
  int iSlowCancelTest;
  uint32 u32Calls;
  uint32 u32BadOpts;
} yw_mock_dl_st;

static int yw__mock_downloader(dm_in const yw_http_dl_opt_st *pstOpt, dm_io void *pvCtx)
{
  yw_mock_dl_st *pstMock = (yw_mock_dl_st *)pvCtx;
  const uint8 *pu8Src = NULL;
  size_t uLen = 0u;
  uint8 *pu8Copy = NULL;
  int iRc = DM_SUCCESS;

  if ((NULL == pstOpt) || (12u != pstOpt->u32AllowHostCnt))
  {
    pstMock->u32BadOpts++;
  }
  pstMock->u32Calls++;

  if (0 != pstMock->iForceErr)
  {
    /* 模拟 302 跳转到非法域名前先建 .part，随后返回拒收错误 */
    (void)dm_fs_write_atomic(pstOpt->pcDestPartPath, "partial", 7u, 0600);
    return pstMock->iForceErr;
  }
  if (0 != pstMock->iSlowCancelTest)
  {
    uint32 u32Step = 0u;
    (void)dm_fs_write_atomic(pstOpt->pcDestPartPath, "partial", 7u, 0600);
    for (u32Step = 0u; u32Step < 200u; u32Step++)
    {
      if ((NULL != pstOpt->pfProg) && (0 != pstOpt->pfProg(u32Step * 1024u, 0u, pstOpt->pvUser)))
      {
        return DM_BUSY;
      }
      dm_sleep(5u);
    }
    return DM_TIMEOUT;
  }

  if (NULL != strstr(pstOpt->pcDestPartPath, "tokens.txt"))
  {
    pu8Src = pstMock->pu8File1;
    uLen = pstMock->uLen1;
  }
  else
  {
    pu8Src = pstMock->pu8File0;
    uLen = pstMock->uLen0;
  }
  pu8Copy = (uint8 *)dm_malloc(uLen);
  if (NULL == pu8Copy)
  {
    return DM_ALLOC;
  }
  memcpy(pu8Copy, pu8Src, uLen);
  if (0 != pstMock->iTamperFirstByte)
  {
    pu8Copy[uLen / 2u] ^= 0x01u;
  }
  iRc = dm_fs_write_atomic(pstOpt->pcDestPartPath, pu8Copy, uLen, 0600);
  dm_free(pu8Copy);
  if ((DM_SUCCESS == iRc) && (NULL != pstOpt->pfProg))
  {
    (void)pstOpt->pfProg((uint64)uLen, (uint64)uLen, pstOpt->pvUser);
  }
  return iRc;
}

typedef struct yw_dl_wait
{
  uint32 u32ProgCalls;
  yw_model_state_et eLastState;
  int iDone;
} yw_dl_wait_st;

static void yw__on_dl_prog(dm_in const yw_model_info_st *pstInfo, dm_io void *pvUser)
{
  yw_dl_wait_st *pstW = (yw_dl_wait_st *)pvUser;

  pstW->u32ProgCalls++;
  pstW->eLastState = pstInfo->eState;
  if ((YW_MODEL_STANDBY == pstInfo->eState) || (YW_MODEL_TAMPERED == pstInfo->eState) ||
      (YW_MODEL_NONE == pstInfo->eState))
  {
    pstW->iDone = 1;
  }
  return;
}

static void yw__spin_until_done(dm_io yw_dl_wait_st *pstW)
{
  uint32 u32I = 0u;

  for (u32I = 0u; (u32I < 400u) && (0 == pstW->iDone); u32I++)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    dm_sleep(5u);
  }
  (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
  return;
}

static void yw__test_sec_verify_and_download(void)
{
  char acDir[512] = {0};
  char acOnnxPath[576] = {0};
  char acTokPath[576] = {0};
  char acGgufPath[576] = {0};
  char acRoguePt[576] = {0};
  char acRoguePkl[576] = {0};
  char acPartPath[576] = {0};
  const size_t uOnnxLen = 300u * 1024u; /* > 256 KB 跨分块流式验签 */
  const size_t uGgufLen = 280u * 1024u;
  const char *pcTokens = "<blk> 0\n一 1\n苇 2\n";
  size_t uTokLen = strlen(pcTokens);
  uint8 *pu8Onnx = NULL;
  uint8 *pu8Gguf = NULL;
  yw_model_spec_st astSpecs[3];
  yw_manifest_t *pstMf = NULL;
  yw_verified_model_st stVer;
  yw_model_info_st astList[8];
  uint32 u32ListCnt = 0u;
  yw_mock_dl_st stMock;
  yw_dl_wait_st stWait;
  dm_mem_tag_stat_st stStat;

  yw__make_tmp_dir("manifest", acDir, sizeof(acDir));
  pu8Onnx = yw__alloc_onnx_payload(uOnnxLen, 0x33u);
  pu8Gguf = yw__alloc_gguf_payload(uGgufLen, 0x77u);

  memset(astSpecs, 0, sizeof(astSpecs));
  /* 0: 多文件 ONNX 模型 (model.int8.onnx + tokens.txt) */
  (void)snprintf(astSpecs[0].acModelID, sizeof(astSpecs[0].acModelID), "qwen3-asr-0.6b-int8");
  (void)snprintf(astSpecs[0].acOrgWhitelist, sizeof(astSpecs[0].acOrgWhitelist), "k2-fsa");
  astSpecs[0].u8FileCount = 2u;
  (void)snprintf(astSpecs[0].astFiles[0].stFile.acFileName,
                 sizeof(astSpecs[0].astFiles[0].stFile.acFileName), "model.int8.onnx");
  yw__sha256_hex_of_buf(pu8Onnx, uOnnxLen, astSpecs[0].astFiles[0].stFile.acSha256Hex);
  astSpecs[0].astFiles[0].stFile.u64ExpectedBytes = (uint64)uOnnxLen;
  astSpecs[0].astFiles[0].u8MirrorCount = 1u;
  (void)snprintf(astSpecs[0].astFiles[0].aacMirrorUrls[0],
                 sizeof(astSpecs[0].astFiles[0].aacMirrorUrls[0]),
                 "https://huggingface.co/k2-fsa/sv/resolve/main/model.int8.onnx");

  (void)snprintf(astSpecs[0].astFiles[1].stFile.acFileName,
                 sizeof(astSpecs[0].astFiles[1].stFile.acFileName), "tokens.txt");
  yw__sha256_hex_of_buf(pcTokens, uTokLen, astSpecs[0].astFiles[1].stFile.acSha256Hex);
  astSpecs[0].astFiles[1].stFile.u64ExpectedBytes = (uint64)uTokLen;
  astSpecs[0].astFiles[1].u8MirrorCount = 1u;
  (void)snprintf(astSpecs[0].astFiles[1].aacMirrorUrls[0],
                 sizeof(astSpecs[0].astFiles[1].aacMirrorUrls[0]),
                 "https://modelscope.cn/models/k2-fsa/sv/resolve/master/tokens.txt");

  /* 1: GGUF 格式测试模型 */
  (void)snprintf(astSpecs[1].acModelID, sizeof(astSpecs[1].acModelID), "test-gguf-model");
  (void)snprintf(astSpecs[1].acOrgWhitelist, sizeof(astSpecs[1].acOrgWhitelist), "Qwen");
  astSpecs[1].u8FileCount = 1u;
  (void)snprintf(astSpecs[1].astFiles[0].stFile.acFileName,
                 sizeof(astSpecs[1].astFiles[0].stFile.acFileName), "test-model-q4.gguf");
  yw__sha256_hex_of_buf(pu8Gguf, uGgufLen, astSpecs[1].astFiles[0].stFile.acSha256Hex);
  astSpecs[1].astFiles[0].stFile.u64ExpectedBytes = (uint64)uGgufLen;
  astSpecs[1].astFiles[0].u8MirrorCount = 1u;
  (void)snprintf(astSpecs[1].astFiles[0].aacMirrorUrls[0],
                 sizeof(astSpecs[1].astFiles[0].aacMirrorUrls[0]),
                 "https://huggingface.co/Qwen/test-gguf/resolve/main/test-model-q4.gguf");

  /* 2: 磁盘空间不足测试模型（需求远超本地分区可用空间） */
  (void)snprintf(astSpecs[2].acModelID, sizeof(astSpecs[2].acModelID), "huge-disk-check");
  (void)snprintf(astSpecs[2].acOrgWhitelist, sizeof(astSpecs[2].acOrgWhitelist), "Qwen");
  astSpecs[2].u8FileCount = 1u;
  (void)snprintf(astSpecs[2].astFiles[0].stFile.acFileName,
                 sizeof(astSpecs[2].astFiles[0].stFile.acFileName), "huge.gguf");
  yw__sha256_hex_of_buf(pu8Gguf, uGgufLen, astSpecs[2].astFiles[0].stFile.acSha256Hex);
  astSpecs[2].astFiles[0].stFile.u64ExpectedBytes = 1000000000000000ULL; /* ~1 PB */
  astSpecs[2].astFiles[0].u8MirrorCount = 1u;
  (void)snprintf(astSpecs[2].astFiles[0].aacMirrorUrls[0],
                 sizeof(astSpecs[2].astFiles[0].aacMirrorUrls[0]),
                 "https://huggingface.co/Qwen/huge/resolve/main/huge.gguf");

  YW_CHECK(DM_SUCCESS == yw_manifest_create_with_specs(acDir, astSpecs, 3u, &pstMf));
  YW_CHECK(DM_SUCCESS == yw_manifest_list(pstMf, astList, 4u, &u32ListCnt));
  YW_CHECK(3u == u32ListCnt);
  YW_CHECK(2u == astList[0].u8FileCount);

  /* 未下载时验签返回 YW_ERR_MODEL_MISSING */
  YW_CHECK(YW_ERR_MODEL_MISSING == yw_manifest_verify_model(pstMf, "qwen3-asr-0.6b-int8", &stVer));

  /* TC-SEC-04：剩余空间 < 1.2x 立即返 YW_ERR_MODEL_DISK_FULL */
  YW_CHECK(YW_ERR_MODEL_DISK_FULL ==
           yw_manifest_download_async(pstMf, "huge-disk-check", 0u, NULL, NULL));

  /* 后台下载多文件模型 + .part 256KB 流式验签 + 原子重命名 */
  memset(&stMock, 0, sizeof(stMock));
  stMock.pu8File0 = pu8Onnx;
  stMock.uLen0 = uOnnxLen;
  stMock.pu8File1 = (const uint8 *)pcTokens;
  stMock.uLen1 = uTokLen;
  YW_CHECK(DM_SUCCESS == yw_manifest_set_downloader(pstMf, yw__mock_downloader, &stMock));

  memset(&stWait, 0, sizeof(stWait));
  YW_CHECK(DM_SUCCESS ==
           yw_manifest_download_async(pstMf, "qwen3-asr-0.6b-int8", 0u, yw__on_dl_prog, &stWait));
  yw__spin_until_done(&stWait);
  YW_CHECK(1 == stWait.iDone);
  YW_CHECK(YW_MODEL_STANDBY == stWait.eLastState);
  YW_CHECK(DM_SUCCESS == yw_manifest_last_download_err(pstMf));

  /* 验证多文件模型整体验签通过并返回精确 (dev, ino, size) */
  memset(&stVer, 0, sizeof(stVer));
  YW_CHECK(DM_SUCCESS == yw_manifest_verify_model(pstMf, "qwen3-asr-0.6b-int8", &stVer));
  YW_CHECK(2u == stVer.u8FileCount);
  YW_CHECK((uint64)uOnnxLen == stVer.astFiles[0].u64Size);
  YW_CHECK((uint64)uTokLen == stVer.astFiles[1].u64Size);
  YW_CHECK(DM_SUCCESS == yw_manifest_check_file_unchanged(&stVer.astFiles[0]));

  /* TC-SEC-02：向模型目录投放伪造 .pt / .pkl 立即拦截并自动 unlink */
  (void)snprintf(acRoguePt, sizeof(acRoguePt), "%s/sneaky.pt", acDir);
  (void)snprintf(acRoguePkl, sizeof(acRoguePkl), "%s/evil.pkl", acDir);
  YW_CHECK(DM_OK == dm_fs_write_atomic(acRoguePt, "pickle", 6u, 0600));
  YW_CHECK(DM_OK == dm_fs_write_atomic(acRoguePkl, "pickle", 6u, 0600));
  YW_CHECK(YW_ERR_MODEL_FORMAT == yw_manifest_verify_model(pstMf, "qwen3-asr-0.6b-int8", &stVer));
  YW_CHECK(0 == yw__file_exists(acRoguePt));
  YW_CHECK(0 == yw__file_exists(acRoguePkl));

  /* TC-SEC-02：ZIP 魔数 PK\x03\x04 改名为 .gguf 必拒并自动 unlink */
  (void)snprintf(acGgufPath, sizeof(acGgufPath), "%s/test-model-q4.gguf", acDir);
  {
    const uint8 au8ZipFake[8] = {0x50u, 0x4Bu, 0x03u, 0x04u, 0x14u, 0x00u, 0x00u, 0x00u};
    YW_CHECK(DM_OK == dm_fs_write_atomic(acGgufPath, au8ZipFake, sizeof(au8ZipFake), 0600));
    YW_CHECK(YW_ERR_MODEL_FORMAT == yw_manifest_verify_model(pstMf, "test-gguf-model", &stVer));
    YW_CHECK(0 == yw__file_exists(acGgufPath));
  }

  /* TC-SEC-03：篡改 model.int8.onnx 中间 1 字节 -> YW_ERR_MODEL_TAMPERED 且自动 unlink */
  (void)snprintf(acOnnxPath, sizeof(acOnnxPath), "%s/model.int8.onnx", acDir);
  (void)snprintf(acTokPath, sizeof(acTokPath), "%s/tokens.txt", acDir);
  pu8Onnx[uOnnxLen / 2u] ^= 0x80u;
  YW_CHECK(DM_OK == dm_fs_write_atomic(acOnnxPath, pu8Onnx, uOnnxLen, 0600));
  YW_CHECK(YW_ERR_MODEL_TAMPERED == yw_manifest_verify_model(pstMf, "qwen3-asr-0.6b-int8", &stVer));
  YW_CHECK(0 == yw__file_exists(acOnnxPath));

  /* 恢复 model.int8.onnx 后篡改 tokens.txt 1 字节 -> YW_ERR_MODEL_TAMPERED 且自动 unlink */
  pu8Onnx[uOnnxLen / 2u] ^= 0x80u;
  YW_CHECK(DM_OK == dm_fs_write_atomic(acOnnxPath, pu8Onnx, uOnnxLen, 0600));
  YW_CHECK(DM_OK == dm_fs_write_atomic(acTokPath, "<blk> 0\n一 1\n苇 9\n", uTokLen, 0600));
  YW_CHECK(YW_ERR_MODEL_TAMPERED == yw_manifest_verify_model(pstMf, "qwen3-asr-0.6b-int8", &stVer));
  YW_CHECK(0 == yw__file_exists(acTokPath));

  /* TC-SEC-03：篡改 GGUF 中间 1 字节 -> YW_ERR_MODEL_TAMPERED 且自动 unlink */
  pu8Gguf[uGgufLen / 2u] ^= 0x01u;
  YW_CHECK(DM_OK == dm_fs_write_atomic(acGgufPath, pu8Gguf, uGgufLen, 0600));
  YW_CHECK(YW_ERR_MODEL_TAMPERED == yw_manifest_verify_model(pstMf, "test-gguf-model", &stVer));
  YW_CHECK(0 == yw__file_exists(acGgufPath));
  pu8Gguf[uGgufLen / 2u] ^= 0x01u;

  /* TC-SEC-05：符号链接拒收 + 验签后同路径换 inode 二次核对拦截 */
  YW_CHECK(DM_OK == dm_fs_write_atomic(acGgufPath, pu8Gguf, uGgufLen, 0600));
  YW_CHECK(DM_SUCCESS == yw_manifest_verify_model(pstMf, "test-gguf-model", &stVer));
  YW_CHECK(DM_OK == dm_fs_write_atomic(acGgufPath, pu8Gguf, uGgufLen, 0600));
  /* 原子写会产生新 inode，二次核对必须检测到变化返回 DM_PERM */
  YW_CHECK(DM_PERM == yw_manifest_check_file_unchanged(&stVer.astFiles[0]));

#if !defined(_WIN32)
  {
    char acTarget[576] = {0};
    (void)snprintf(acTarget, sizeof(acTarget), "%s/target.dat", acDir);
    YW_CHECK(DM_OK == dm_fs_write_atomic(acTarget, "hosts", 5u, 0600));
    (void)unlink(acGgufPath);
    YW_CHECK(0 == symlink(acTarget, acGgufPath));
    YW_CHECK(DM_PERM == yw_manifest_verify_model(pstMf, "test-gguf-model", &stVer));
    (void)unlink(acGgufPath);
  }
#endif

  /* TC-SEC-04：下载重定向非法域名 -> YW_ERR_MODEL_HOST_DENY 且 .part 已清理 */
  stMock.iForceErr = YW_ERR_MODEL_HOST_DENY;
  memset(&stWait, 0, sizeof(stWait));
  YW_CHECK(DM_SUCCESS ==
           yw_manifest_download_async(pstMf, "qwen3-asr-0.6b-int8", 0u, yw__on_dl_prog, &stWait));
  yw__spin_until_done(&stWait);
  YW_CHECK(YW_ERR_MODEL_HOST_DENY == yw_manifest_last_download_err(pstMf));
  (void)snprintf(acPartPath, sizeof(acPartPath), "%s/model.int8.onnx.part", acDir);
  YW_CHECK(0 == yw__file_exists(acPartPath));

  /* 下载篡改负载 -> 验签失败删 .part，绝不重命名落盘 */
  stMock.iForceErr = 0;
  stMock.iTamperFirstByte = 1;
  (void)yw_manifest_delete(pstMf, "qwen3-asr-0.6b-int8");
  memset(&stWait, 0, sizeof(stWait));
  YW_CHECK(DM_SUCCESS ==
           yw_manifest_download_async(pstMf, "qwen3-asr-0.6b-int8", 0u, yw__on_dl_prog, &stWait));
  yw__spin_until_done(&stWait);
  YW_CHECK(YW_MODEL_TAMPERED == stWait.eLastState);
  YW_CHECK(YW_ERR_MODEL_TAMPERED == yw_manifest_last_download_err(pstMf));
  YW_CHECK(0 == yw__file_exists(acPartPath));
  YW_CHECK(0 == yw__file_exists(acOnnxPath));

  /* 下载中途取消 -> 立即终止并删 .part */
  stMock.iTamperFirstByte = 0;
  stMock.iSlowCancelTest = 1;
  memset(&stWait, 0, sizeof(stWait));
  YW_CHECK(DM_SUCCESS ==
           yw_manifest_download_async(pstMf, "qwen3-asr-0.6b-int8", 0u, yw__on_dl_prog, &stWait));
  dm_sleep(20u);
  YW_CHECK(DM_SUCCESS == yw_manifest_cancel(pstMf, "qwen3-asr-0.6b-int8"));
  yw__spin_until_done(&stWait);
  YW_CHECK(DM_BUSY == yw_manifest_last_download_err(pstMf));
  YW_CHECK(0 == yw__file_exists(acPartPath));

  yw_manifest_destroy(pstMf);
  YW_CHECK(0u == stMock.u32BadOpts);
  (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);

  /* 验证内置现役模型清单创建与列表（仅保留现役 silero-vad） */
  YW_CHECK(DM_SUCCESS == yw_manifest_create(acDir, &pstMf));
  YW_CHECK(DM_SUCCESS == yw_manifest_list(pstMf, astList, 8u, &u32ListCnt));
  YW_CHECK(1u == u32ListCnt);
  YW_CHECK(0 == strcmp(astList[0].acModelID, "silero-vad"));
  YW_CHECK(1u == astList[0].u8FileCount);
  yw_manifest_destroy(pstMf);
  YW_CHECK(0u == stMock.u32BadOpts);
  (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);

  dm_free(pu8Onnx);
  dm_free(pu8Gguf);
  (void)dm_fs_rm_rf(acDir);

  memset(&stStat, 0, sizeof(stStat));
  dm_mem_tag_stat(YW_MEM_TAG_MANIFEST, &stStat);
  YW_CHECK(0u == stStat.u64LiveBlocks);
  YW_CHECK(0u == dm_mem_bad_free_count());
  return;
}

int main(void)
{
  dm_mem_tag_init();
  yw__test_filename_and_host_whitelist();
  yw__test_sec_verify_and_download();

  (void)fprintf(stderr, "test_manifest: pass=%d fail=%d\n", g_iPass, g_iFail);
  return (0 == g_iFail) ? 0 : 1;
}
