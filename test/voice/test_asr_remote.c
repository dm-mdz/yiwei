/**
 ******************************************************************************
 * @file    test_asr_remote.c
 * @brief   YW-026 远端 OpenAI 兼容 ASR 单元测试（URL 安全校验、DPAPI 闭环、WAV/multipart
 *          构造、热加载与本地 loopback HTTP 端到端/超时断连自动回退验证）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "plat/yw_plat_http.h"
#include "plat/yw_plat_rand.h"
#include "plat/yw_plat_secret.h"
#include "proto/yw_err.h"
#include "service/yw_asr_remote.h"
#include "service/yw_asr_svc.h"
#include "service/yw_audio_cap.h"
#include "service/yw_cfg.h"
#include "service/yw_manifest.h"
#include <dm.h>
#include <dm/fs_util.h>
#include <dm/mem.h>
#include <dm/sha256.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__linux__) && defined(YW_HAVE_LIBSECRET)
#include <libsecret/secret.h>
#endif

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET yw_sock_t;
#define YW_INVALID_SOCK INVALID_SOCKET
#define yw_sock_close(s) closesocket(s)
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int yw_sock_t;
#define YW_INVALID_SOCK (-1)
#define yw_sock_close(s) close(s)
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

static const uint8 *yw__find_bytes(dm_in const uint8 *pu8Hay, dm_in size_t uHayLen,
                                   dm_in const char *pcNeedle)
{
  size_t uNeedLen = strlen(pcNeedle);
  size_t uI = 0u;

  if ((NULL == pu8Hay) || (0u == uNeedLen) || (uNeedLen > uHayLen))
  {
    return NULL;
  }
  for (uI = 0u; uI <= (uHayLen - uNeedLen); uI++)
  {
    if (0 == memcmp(pu8Hay + uI, pcNeedle, uNeedLen))
    {
      return pu8Hay + uI;
    }
  }
  return NULL;
}

static void yw__make_tmp_dir(dm_in const char *pcTag, dm_out char *pcOut, dm_in size_t uCap)
{
  char acTmp[256] = {0};
  size_t uLen = sizeof(acTmp);

  YW_CHECK(0 == dm_os_tmpdir(acTmp, &uLen));
  (void)snprintf(pcOut, uCap, "%s/yiwei_asr_rm_%s_%d", acTmp, pcTag, (int)dm_os_getpid());
  (void)dm_fs_rm_rf(pcOut);
  YW_CHECK(DM_OK == dm_fs_mkdir_p(pcOut, 0700));
  return;
}

static yw_pcm_buf_st *yw__make_tone_pcm(dm_in uint64 u64Id, dm_in size_t uSamples,
                                        dm_in int16 i16Amp)
{
  yw_pcm_buf_st *pstBuf = yw_pcm_buf_alloc(u64Id, uSamples);
  size_t uI = 0u;

  YW_CHECK(NULL != pstBuf);
  if (NULL != pstBuf)
  {
    pstBuf->uSampleCount = uSamples;
    pstBuf->u32DurationMs = (uint32)((uSamples * 1000u) / YW_AUDIO_SAMPLE_RATE);
    for (uI = 0u; uI < uSamples; uI++)
    {
      pstBuf->pi16Samples[uI] = (0u == ((uI / 8u) % 2u)) ? i16Amp : (int16)(-i16Amp);
    }
  }
  return pstBuf;
}

/* ==================== 1) URL 安全校验 ==================== */

static void yw__test_url_security(void)
{
  /* 合法 https:// */
  YW_CHECK(DM_SUCCESS ==
           yw_plat_http_check_asr_url("https://api.openai.com/v1/audio/transcriptions"));
  YW_CHECK(DM_SUCCESS ==
           yw_plat_http_check_asr_url("https://api.groq.com:443/openai/v1/audio/transcriptions"));
  YW_CHECK(DM_SUCCESS == yw_plat_http_check_asr_url("https://asr.example.org/v1/transcribe"));

  /* 合法局域网/回环/mDNS http:// */
  YW_CHECK(DM_SUCCESS ==
           yw_plat_http_check_asr_url("http://192.168.1.100:8000/v1/audio/transcriptions"));
  YW_CHECK(DM_SUCCESS ==
           yw_plat_http_check_asr_url("http://127.0.0.1:8765/v1/audio/transcriptions"));
  YW_CHECK(DM_SUCCESS ==
           yw_plat_http_check_asr_url("http://localhost:8765/v1/audio/transcriptions"));
  YW_CHECK(DM_SUCCESS == yw_plat_http_check_asr_url("http://10.0.0.5:8000/v1/audio/transcriptions"));
  YW_CHECK(DM_SUCCESS == yw_plat_http_check_asr_url("http://172.16.0.1:8080/v1"));
  YW_CHECK(DM_SUCCESS == yw_plat_http_check_asr_url("http://172.31.255.254/v1"));
  YW_CHECK(DM_SUCCESS ==
           yw_plat_http_check_asr_url("http://mac-studio.local:8765/v1/audio/transcriptions"));

  /* 公网明文 http:// 必须硬拒绝 */
  YW_CHECK(YW_ERR_NON_HTTPS ==
           yw_plat_http_check_asr_url("http://8.8.8.8/v1/audio/transcriptions"));
  YW_CHECK(YW_ERR_NON_HTTPS ==
           yw_plat_http_check_asr_url("http://example.com/v1/audio/transcriptions"));
  YW_CHECK(YW_ERR_NON_HTTPS == yw_plat_http_check_asr_url("http://172.15.0.1/v1"));
  YW_CHECK(YW_ERR_NON_HTTPS == yw_plat_http_check_asr_url("http://172.32.0.1/v1"));
  YW_CHECK(YW_ERR_NON_HTTPS == yw_plat_http_check_asr_url("http://192.168.1.100.evil.com/v1"));
  YW_CHECK(YW_ERR_NON_HTTPS == yw_plat_http_check_asr_url("http://localhost.evil.com/v1"));
  YW_CHECK(YW_ERR_NON_HTTPS == yw_plat_http_check_asr_url("ftp://127.0.0.1/v1"));

  /* @ 凭据、CRLF、控制字符、非法主机/端口硬拒绝 */
  YW_CHECK(YW_ERR_MODEL_HOST_DENY ==
           yw_plat_http_check_asr_url("https://user:pass@api.openai.com/v1"));
  YW_CHECK(YW_ERR_MODEL_HOST_DENY == yw_plat_http_check_asr_url("http://127.0.0.1@evil.com/v1"));
  YW_CHECK(YW_ERR_MODEL_HOST_DENY ==
           yw_plat_http_check_asr_url("https://api.openai.com/v1\r\nX-Inject: 1"));
  YW_CHECK(YW_ERR_MODEL_HOST_DENY ==
           yw_plat_http_check_asr_url("http://127.0.0.1:8765/v1\nBad"));
  YW_CHECK(YW_ERR_MODEL_HOST_DENY == yw_plat_http_check_asr_url("http://.local/v1"));
  YW_CHECK(YW_ERR_MODEL_HOST_DENY == yw_plat_http_check_asr_url("http://127.0.0.1:0/v1"));
  YW_CHECK(YW_ERR_MODEL_HOST_DENY == yw_plat_http_check_asr_url("http://127.0.0.1:70000/v1"));
  YW_CHECK(DM_INVALID == yw_plat_http_check_asr_url(""));
  YW_CHECK(DM_INVALID == yw_plat_http_check_asr_url(NULL));

  /* HTTP POST multipart 入口直接硬拒绝公网明文 http:// */
  {
    yw_http_mp_opt_st stOpt;
    char acResp[64];
    int32 i32Status = 0;

    memset(&stOpt, 0, sizeof(stOpt));
    stOpt.pcUrl = "http://8.8.8.8/v1/audio/transcriptions";
    stOpt.pcContentType = "multipart/form-data; boundary=test";
    stOpt.pvBody = "abc";
    stOpt.uBodyLen = 3u;
#if defined(__linux__) && !defined(YW_HAVE_LIBCURL)
    YW_CHECK(DM_UNSUPPORTED ==
             yw_plat_http_post_multipart(&stOpt, acResp, sizeof(acResp), &i32Status));
#else
    YW_CHECK(YW_ERR_NON_HTTPS ==
             yw_plat_http_post_multipart(&stOpt, acResp, sizeof(acResp), &i32Status));
#endif
  }

  /* P0-1 (YW-037) / E2-05: canonical_origin 跨端同构契约（与 shell/common 规则逐项锁定防漂移） */
  {
    typedef struct yw_origin_vec
    {
      const char *pcUrl;
      const char *pcExpected;
    } yw_origin_vec_st;

    typedef struct yw_origin_pair
    {
      const char *pcUrlA;
      const char *pcUrlB;
      bool_t bSame;
    } yw_origin_pair_st;

    static const yw_origin_vec_st s_astValid[] = {
        /* 域名：默认端口补全、大小写归一化、路径/查询/片段剥离 */
        {"https://API.OpenAI.com/v1/audio/transcriptions", "https://api.openai.com:443"},
        {"https://API.OpenAI.com:443/v1/audio/transcriptions", "https://api.openai.com:443"},
        {"https://API.OpenAI.com:0443/v1", "https://api.openai.com:443"},
        {"https://API.OpenAI.com:8443/v1/audio/transcriptions", "https://api.openai.com:8443"},
        {"https://Api-1.Example-Host.ORG", "https://api-1.example-host.org:443"},
        {"https://Api.OpenAI.com?token=1", "https://api.openai.com:443"},
        {"https://Api.OpenAI.com#section", "https://api.openai.com:443"},
        {"http://LOCALHOST/v1/audio/transcriptions", "http://localhost:80"},
        {"http://LOCALHOST:80/v1", "http://localhost:80"},
        {"http://LOCALHOST:0080/v1", "http://localhost:80"},
        {"http://Mac-Studio.LOCAL:8765/v1/audio/transcriptions", "http://mac-studio.local:8765"},
        /* IPv4：默认端口、边界端口 1 / 65535、查询与片段 */
        {"http://127.0.0.1", "http://127.0.0.1:80"},
        {"https://127.0.0.1", "https://127.0.0.1:443"},
        {"http://192.168.1.100:8000/v1/audio/transcriptions?a=1", "http://192.168.1.100:8000"},
        {"http://10.0.0.5:1/v1", "http://10.0.0.5:1"},
        {"https://172.16.0.1:65535#frag", "https://172.16.0.1:65535"},
        /* IPv6：方括号、省略默认端口、显式端口、十六进制小写、IPv4 映射与极短 [::] */
        {"http://[::1]", "http://[::1]:80"},
        {"https://[::1]/v1", "https://[::1]:443"},
        {"http://[::1]:8765/v1/audio/transcriptions", "http://[::1]:8765"},
        {"http://[::1]?k=v", "http://[::1]:80"},
        {"https://[::1]#top", "https://[::1]:443"},
        {"https://[2001:DB8::1]/v1/audio/transcriptions", "https://[2001:db8::1]:443"},
        {"https://[2001:DB8::ABCD]:8443/v1", "https://[2001:db8::abcd]:8443"},
        {"http://[FE80::1A2B:3C4D]:1/v1", "http://[fe80::1a2b:3c4d]:1"},
        {"http://[::FFFF:192.168.1.100]:8000/v1", "http://[::ffff:192.168.1.100]:8000"},
        {"https://[::]/v1", "https://[::]:443"},
        {"http://[::]:65535", "http://[::]:65535"},
    };

    static const yw_origin_pair_st s_astPairs[] = {
        {"https://API.OpenAI.com/v1/a", "https://api.openai.com:443/v2/b?x=1", DM_TRUE},
        {"http://LOCALHOST/a", "http://localhost:80/b#c", DM_TRUE},
        {"https://[2001:DB8::1]/a", "https://[2001:db8::1]:443/b", DM_TRUE},
        {"http://[::1]/a", "http://[::1]:80/b", DM_TRUE},
        {"http://api.openai.com/v1", "https://api.openai.com/v1", DM_FALSE},
        {"https://api.openai.com:443/v1", "https://api.openai.com:8443/v1", DM_FALSE},
        {"http://[::1]:80/v1", "http://[::1]:8765/v1", DM_FALSE},
        {"http://127.0.0.1:8765/v1", "http://localhost:8765/v1", DM_FALSE},
    };

    static const char *const s_apcInvalid[] = {
        NULL,
        "",
        /* 非法或大写 scheme */
        "ftp://127.0.0.1/v1",
        "ws://localhost:8765/v1",
        "HTTP://localhost/v1",
        "HTTPS://api.openai.com/v1",
        "Http://localhost/v1",
        "//api.openai.com/v1",
        "localhost:8765/v1",
        /* 空 authority */
        "https://",
        "http://",
        "https:///v1",
        "http://?a=1",
        "https://#frag",
        /* 空白、CRLF 与控制字符 */
        " https://api.openai.com/v1",
        "https://api.openai.com/v1 ",
        "https://api.openai.com/v1\r\n",
        "http://localhost/v1\nX: 1",
        "http://localhost\t/v1",
        "http://localhost/v1\x01",
        "http://localhost/v1\x7f",
        /* 凭据 @ 与反斜杠 \ */
        "https://user@api.openai.com/v1",
        "https://user:pass@api.openai.com/v1",
        "https://api.openai.com\\evil.com/v1",
        "http://[::1]@evil.com/v1",
        "http://[::1]\\evil.com/v1",
        /* 非法主机名字符与边界 */
        "http://.example.com/v1",
        "http://example.com./v1",
        "http://-example.com/v1",
        "http://example.com-/v1",
        "http://a..b.com/v1",
        "http://a_b.com/v1",
        "http://:8080/v1",
        /* 非法端口 */
        "http://localhost:/v1",
        "http://localhost:0/v1",
        "http://localhost:65536/v1",
        "http://localhost:70000/v1",
        "http://localhost:000080/v1",
        "http://localhost:80a/v1",
        "http://localhost:-80/v1",
        "http://localhost:+80/v1",
        "http://localhost:80:90/v1",
        /* 非法 IPv6 方括号语法与字符 */
        "http://::1/v1",
        "http://[::1/v1",
        "http://::1]/v1",
        "http://a[1]/v1",
        "http://a]1/v1",
        "http://[[::1]]/v1",
        "http://[]/v1",
        "http://[:]/v1",
        "http://[127.0.0.1]/v1",
        "http://[localhost]/v1",
        "http://[::g]/v1",
        "http://[fe80::1%eth0]/v1",
        "http://[::1]bad/v1",
        "http://[::1]80/v1",
        "http://[::1]:/v1",
        "http://[::1]:0/v1",
        "http://[::1]:65536/v1",
        "http://[::1]:000080/v1",
    };

    char acOrig[280];
    char acOrigA[128];
    char acOrigB[128];
    char acExact[27]; /* strlen("https://api.openai.com:443") == 26 + NUL */
    char acShort[26];
    char acOverHost[300];
    char acOverIpv6[300];
    size_t uI = 0u;

    for (uI = 0u; uI < (sizeof(s_astValid) / sizeof(s_astValid[0])); uI++)
    {
      memset(acOrig, 'X', sizeof(acOrig));
      acOrig[sizeof(acOrig) - 1u] = '\0';
      YW_CHECK(DM_SUCCESS ==
               yw_asr_remote_canonical_origin(s_astValid[uI].pcUrl, acOrig, sizeof(acOrig)));
      YW_CHECK(0 == strcmp(acOrig, s_astValid[uI].pcExpected));
    }

    for (uI = 0u; uI < (sizeof(s_astPairs) / sizeof(s_astPairs[0])); uI++)
    {
      YW_CHECK(DM_SUCCESS ==
               yw_asr_remote_canonical_origin(s_astPairs[uI].pcUrlA, acOrigA, sizeof(acOrigA)));
      YW_CHECK(DM_SUCCESS ==
               yw_asr_remote_canonical_origin(s_astPairs[uI].pcUrlB, acOrigB, sizeof(acOrigB)));
      if (DM_TRUE == s_astPairs[uI].bSame)
      {
        YW_CHECK(0 == strcmp(acOrigA, acOrigB));
      }
      else
      {
        YW_CHECK(0 != strcmp(acOrigA, acOrigB));
      }
    }

    /* 输出缓冲边界：刚好容纳 / 差 1 字节 / 0 容积 / NULL 输出 */
    memset(acExact, 0, sizeof(acExact));
    YW_CHECK(DM_SUCCESS ==
             yw_asr_remote_canonical_origin("https://api.openai.com/v1", acExact, sizeof(acExact)));
    YW_CHECK(0 == strcmp(acExact, "https://api.openai.com:443"));

    memset(acShort, 'Z', sizeof(acShort));
    acShort[sizeof(acShort) - 1u] = '\0';
    YW_CHECK(DM_RANGE ==
             yw_asr_remote_canonical_origin("https://api.openai.com/v1", acShort, sizeof(acShort)));
    YW_CHECK('\0' == acShort[0]);

    YW_CHECK(DM_INVALID ==
             yw_asr_remote_canonical_origin("https://api.openai.com/v1", NULL, 64u));
    YW_CHECK(DM_INVALID ==
             yw_asr_remote_canonical_origin("https://api.openai.com/v1", acOrig, 0u));

    /* 非法输入严格拒绝且保证输出首字节清零 */
    for (uI = 0u; uI < (sizeof(s_apcInvalid) / sizeof(s_apcInvalid[0])); uI++)
    {
      acOrig[0] = 'Y';
      acOrig[1] = '\0';
      YW_CHECK(DM_INVALID ==
               yw_asr_remote_canonical_origin(s_apcInvalid[uI], acOrig, sizeof(acOrig)));
      YW_CHECK('\0' == acOrig[0]);
    }

    /* 超长主机名（>253）与超长 IPv6 内文（>251）严格拒绝 */
    memset(acOverHost, 0, sizeof(acOverHost));
    memcpy(acOverHost, "https://", 8u);
    memset(acOverHost + 8u, 'a', 254u);
    acOverHost[8u + 254u] = '\0';
    YW_CHECK(DM_INVALID == yw_asr_remote_canonical_origin(acOverHost, acOrig, sizeof(acOrig)));
    YW_CHECK('\0' == acOrig[0]);

    memset(acOverIpv6, 0, sizeof(acOverIpv6));
    memcpy(acOverIpv6, "https://[", 9u);
    memset(acOverIpv6 + 9u, 'a', 251u);
    acOverIpv6[9u + 250u] = ':';
    acOverIpv6[9u + 251u] = '1';
    acOverIpv6[9u + 252u] = ']';
    acOverIpv6[9u + 253u] = '\0';
    YW_CHECK(DM_INVALID == yw_asr_remote_canonical_origin(acOverIpv6, acOrig, sizeof(acOrig)));
    YW_CHECK('\0' == acOrig[0]);
  }
  return;
}

/* ==================== 2) Windows DPAPI 加解密闭环与非明文校验 ==================== */

static void yw__test_secret_dpapi(void)
{
  char acEnc[2048];
  char acPlain[256];
  const char *pcSample = "sk-test-dummy-0001";

  memset(acEnc, 0, sizeof(acEnc));
  memset(acPlain, 0, sizeof(acPlain));

  /* 空串安全透传为空串 */
  YW_CHECK(DM_SUCCESS == yw_plat_secret_protect("", acEnc, sizeof(acEnc)));
  YW_CHECK('\0' == acEnc[0]);
  YW_CHECK(DM_SUCCESS == yw_plat_secret_unprotect("", acPlain, sizeof(acPlain)));
  YW_CHECK('\0' == acPlain[0]);

#if defined(_WIN32)
  /* 加密后必须带 dpapi: 前缀且不含明文子串 */
  YW_CHECK(DM_SUCCESS == yw_plat_secret_protect(pcSample, acEnc, sizeof(acEnc)));
  YW_CHECK(0 == strncmp(acEnc, YW_PLAT_SECRET_PREFIX, YW_PLAT_SECRET_PREFIX_LEN));
  YW_CHECK(NULL == strstr(acEnc, pcSample));
  YW_CHECK(NULL == strstr(acEnc, "dummy-0001"));

  /* 解密闭环与明文一致 */
  YW_CHECK(DM_SUCCESS == yw_plat_secret_unprotect(acEnc, acPlain, sizeof(acPlain)));
  YW_CHECK(0 == strcmp(acPlain, pcSample));
  yw_plat_secure_zero(acPlain, sizeof(acPlain));
  YW_CHECK('\0' == acPlain[0]);

  /* 拒绝不带 dpapi: 前缀的明文或损坏密文 */
  YW_CHECK(DM_INVALID == yw_plat_secret_unprotect(pcSample, acPlain, sizeof(acPlain)));
  YW_CHECK(DM_INVALID == yw_plat_secret_unprotect("dpapi:", acPlain, sizeof(acPlain)));
  YW_CHECK(DM_INVALID ==
           yw_plat_secret_unprotect("dpapi:!!!not_base64!!!", acPlain, sizeof(acPlain)));
#else
  YW_CHECK(DM_UNSUPPORTED == yw_plat_secret_protect(pcSample, acEnc, sizeof(acEnc)));
  YW_CHECK(DM_UNSUPPORTED == yw_plat_secret_unprotect("dpapi:AAAA", acPlain, sizeof(acPlain)));
#endif

  /* P0-1 (YW-037) & YW-078: yw_plat_secret_keychain_read 参数校验与三端未命中/Linux Keyring 闭环 */
  YW_CHECK(DM_INVALID ==
           yw_plat_secret_keychain_read(NULL, "https://a.com:443", acPlain, sizeof(acPlain)));
  YW_CHECK(DM_INVALID ==
           yw_plat_secret_keychain_read("", "https://a.com:443", acPlain, sizeof(acPlain)));
  YW_CHECK(DM_INVALID == yw_plat_secret_keychain_read("com.yiwei.inputmethod.remote_asr", "",
                                                      acPlain, sizeof(acPlain)));
  YW_CHECK(DM_INVALID == yw_plat_secret_keychain_read("com.yiwei.inputmethod.remote_asr",
                                                      "https://a.com:443", NULL, 16u));
  YW_CHECK(DM_INVALID == yw_plat_secret_keychain_read("com.yiwei.inputmethod.remote_asr",
                                                      "https://a.com:443", acPlain, 0u));
  {
    int iKcRc = yw_plat_secret_keychain_read("com.yiwei.inputmethod.remote_asr",
                                             "https://nonexistent-yiwei-test.invalid:443", acPlain,
                                             sizeof(acPlain));
#if defined(__linux__) && defined(YW_HAVE_LIBSECRET)
    /* Linux 无头 SSH 或锁屏环境下允许返回 DM_NOT_FOUND / DM_UNSUPPORTED / DM_PERM */
    YW_CHECK((DM_NOT_FOUND == iKcRc) || (DM_UNSUPPORTED == iKcRc) || (DM_PERM == iKcRc));
    YW_CHECK('\0' == acPlain[0]);

    /* 若当前会话存在已解锁 Secret Service，执行真实存取 + 缓冲越界 + 删除清理环回 */
    if (DM_NOT_FOUND == iKcRc)
    {
      static const SecretSchema s_stTestSchema = {
          .name = "com.yiwei.inputmethod.remote_asr",
          .flags = SECRET_SCHEMA_NONE,
          .attributes =
              {
                  {"service", SECRET_SCHEMA_ATTRIBUTE_STRING},
                  {"account", SECRET_SCHEMA_ATTRIBUTE_STRING},
                  {NULL, SECRET_SCHEMA_ATTRIBUTE_STRING},
              },
      };
      char acTestAcc[128] = {0};
      char acTiny[8] = {0};
      GError *pstErr = NULL;
      gboolean bStored = FALSE;

      (void)snprintf(acTestAcc, sizeof(acTestAcc), "https://yiwei-unit-test-%d.invalid:443",
                     (int)dm_os_getpid());
      bStored = secret_password_store_sync(
          &s_stTestSchema, SECRET_COLLECTION_DEFAULT, "Yiwei Remote ASR Unit Test", pcSample, NULL,
          &pstErr, "service", "com.yiwei.inputmethod.remote_asr", "account", acTestAcc, NULL);
      if ((FALSE != bStored) && (NULL == pstErr))
      {
        YW_CHECK(DM_RANGE == yw_plat_secret_keychain_read("com.yiwei.inputmethod.remote_asr",
                                                          acTestAcc, acTiny, sizeof(acTiny)));
        YW_CHECK('\0' == acTiny[0]);

        YW_CHECK(DM_SUCCESS == yw_plat_secret_keychain_read("com.yiwei.inputmethod.remote_asr",
                                                            acTestAcc, acPlain, sizeof(acPlain)));
        YW_CHECK(0 == strcmp(acPlain, pcSample));
        yw_plat_secure_zero(acPlain, sizeof(acPlain));
        YW_CHECK('\0' == acPlain[0]);

        (void)secret_password_clear_sync(&s_stTestSchema, NULL, &pstErr, "service",
                                         "com.yiwei.inputmethod.remote_asr", "account", acTestAcc,
                                         NULL);
        if (NULL != pstErr)
        {
          g_error_free(pstErr);
          pstErr = NULL;
        }
        YW_CHECK(DM_NOT_FOUND == yw_plat_secret_keychain_read("com.yiwei.inputmethod.remote_asr",
                                                              acTestAcc, acPlain, sizeof(acPlain)));
        YW_CHECK('\0' == acPlain[0]);
      }
      else if (NULL != pstErr)
      {
        g_error_free(pstErr);
      }
    }
#else
    YW_CHECK(DM_NOT_FOUND == iKcRc);
    YW_CHECK('\0' == acPlain[0]);
#endif
  }
  return;
}

/* ==================== 3) JSON 配置契约读写校验 ==================== */

static void yw__test_cfg_json(void)
{
  char acDir[512] = {0};
  char acPath[560] = {0};
  yw_asr_remote_cfg_st stSave;
  yw_asr_remote_cfg_st stLoad;
  char *pcRaw = NULL;
  size_t uRawLen = 0u;

  yw__make_tmp_dir("cfg", acDir, sizeof(acDir));
  (void)snprintf(acPath, sizeof(acPath), "%s/asr_remote.json", acDir);

  /* 文件不存在时回落默认 disabled */
  YW_CHECK(DM_NOT_FOUND == yw_asr_remote_load_json(acPath, &stLoad));
  YW_CHECK(DM_FALSE == stLoad.bEnabled);
  YW_CHECK(DM_TRUE == stLoad.bFallbackLocal);
  YW_CHECK(YW_ASR_REMOTE_TIMEOUT_DEFAULT_MS == stLoad.u32TimeoutMs);

  yw_asr_remote_cfg_init_defaults(&stSave);
  stSave.bEnabled = DM_TRUE;
  (void)snprintf(stSave.acEndpointUrl, sizeof(stSave.acEndpointUrl),
                 "http://192.168.1.100:8000/v1/audio/transcriptions");
  (void)snprintf(stSave.acModel, sizeof(stSave.acModel), "qwen3-asr-0.6b-yiwei");
  (void)snprintf(stSave.acPartialModel, sizeof(stSave.acPartialModel), "sensevoice-small");
  stSave.u32TimeoutMs = 6500u;
  stSave.bFallbackLocal = DM_TRUE;
#if defined(_WIN32)
  YW_CHECK(DM_SUCCESS == yw_plat_secret_protect("sk-test-dummy-0002", stSave.acApiKeyEnc,
                                                sizeof(stSave.acApiKeyEnc)));
#endif

  YW_CHECK(DM_SUCCESS == yw_asr_remote_save_json(acPath, &stSave));
  YW_CHECK(DM_OK == dm_fs_read_file(acPath, 64u * 1024u, &pcRaw, &uRawLen));
  if (NULL != pcRaw)
  {
    YW_CHECK(NULL != strstr(pcRaw, "\"enabled\""));
    YW_CHECK(NULL != strstr(pcRaw, "\"endpoint_url\""));
    YW_CHECK(NULL != strstr(pcRaw, "\"model\""));
    YW_CHECK(NULL != strstr(pcRaw, "\"partial_model\""));
    YW_CHECK(NULL != strstr(pcRaw, "\"api_key_enc\""));
    YW_CHECK(NULL != strstr(pcRaw, "\"timeout_ms\""));
    YW_CHECK(NULL != strstr(pcRaw, "\"fallback_local\""));
    YW_CHECK(NULL == strstr(pcRaw, "sk-test-dummy-0002"));
    dm_free(pcRaw);
  }

  YW_CHECK(DM_SUCCESS == yw_asr_remote_load_json(acPath, &stLoad));
  YW_CHECK(DM_TRUE == stLoad.bEnabled);
  YW_CHECK(0 == strcmp(stLoad.acEndpointUrl, "http://192.168.1.100:8000/v1/audio/transcriptions"));
  YW_CHECK(0 == strcmp(stLoad.acModel, "qwen3-asr-0.6b-yiwei"));
  YW_CHECK(0 == strcmp(stLoad.acPartialModel, "sensevoice-small"));
  YW_CHECK(0 == strcmp(yw_asr_remote_select_model(&stLoad, DM_TRUE), "sensevoice-small"));
  YW_CHECK(0 == strcmp(yw_asr_remote_select_model(&stLoad, DM_FALSE), "qwen3-asr-0.6b-yiwei"));
  YW_CHECK(0 == strcmp(stLoad.acApiKeyEnc, stSave.acApiKeyEnc));
  YW_CHECK(6500u == stLoad.u32TimeoutMs);
  YW_CHECK(DM_TRUE == stLoad.bFallbackLocal);
  YW_CHECK(DM_TRUE == yw_asr_remote_is_active(&stLoad));

  /* YW-029: partial_model 含 CRLF/控制字符时须被清洗，缺省旧 JSON 加载为空并回退主模型 */
  (void)snprintf(stSave.acPartialModel, sizeof(stSave.acPartialModel), "sense\r\nvoice\x07-small");
  YW_CHECK(DM_SUCCESS == yw_asr_remote_save_json(acPath, &stSave));
  YW_CHECK(DM_SUCCESS == yw_asr_remote_load_json(acPath, &stLoad));
  YW_CHECK(0 == strcmp(stLoad.acPartialModel, "sense  voice-small"));
  YW_CHECK(NULL == strchr(stLoad.acPartialModel, '\r'));
  YW_CHECK(NULL == strchr(stLoad.acPartialModel, '\n'));

  {
    const char *pcLegacy =
        "{\"enabled\":true,\"endpoint_url\":\"http://127.0.0.1:8765/v1/audio/transcriptions\","
        "\"model\":\"qwen3-asr-0.6b-yiwei\",\"api_key_enc\":\"\",\"timeout_ms\":4000,"
        "\"fallback_local\":true}";
    YW_CHECK(DM_OK == dm_fs_write_atomic(acPath, pcLegacy, strlen(pcLegacy), 0600));
    YW_CHECK(DM_SUCCESS == yw_asr_remote_load_json(acPath, &stLoad));
    YW_CHECK('\0' == stLoad.acPartialModel[0]);
    YW_CHECK(0 == strcmp(yw_asr_remote_select_model(&stLoad, DM_TRUE), "qwen3-asr-0.6b-yiwei"));
  }

  /* 禁止落盘公网明文 http:// 与明文 api_key_enc */
  (void)snprintf(stSave.acEndpointUrl, sizeof(stSave.acEndpointUrl),
                 "http://8.8.8.8/v1/audio/transcriptions");
  YW_CHECK(YW_ERR_NON_HTTPS == yw_asr_remote_save_json(acPath, &stSave));

  (void)snprintf(stSave.acEndpointUrl, sizeof(stSave.acEndpointUrl),
                 "https://api.openai.com/v1/audio/transcriptions");
  (void)snprintf(stSave.acApiKeyEnc, sizeof(stSave.acApiKeyEnc), "sk-test-dummy-0003");
  YW_CHECK(DM_INVALID == yw_asr_remote_save_json(acPath, &stSave));

  yw_asr_remote_cfg_wipe(&stSave);
  yw_asr_remote_cfg_wipe(&stLoad);
  (void)dm_fs_rm_rf(acDir);
  return;
}

/* ==================== 4) 44B WAV 头、multipart 构造与响应解析 ==================== */

static uint32 yw__get_u32_le(dm_in const uint8 *pu8P)
{
  return ((uint32)pu8P[0]) | ((uint32)pu8P[1] << 8u) | ((uint32)pu8P[2] << 16u) |
         ((uint32)pu8P[3] << 24u);
}

static uint16 yw__get_u16_le(dm_in const uint8 *pu8P)
{
  return (uint16)(((uint16)pu8P[0]) | ((uint16)pu8P[1] << 8u));
}

static void yw__test_wav_and_multipart(void)
{
  uint8 au8Hdr[YW_ASR_REMOTE_WAV_HDR_LEN];
  yw_pcm_buf_st *pstPcm = NULL;
  uint8 *pu8Body = NULL;
  size_t uBodyLen = 0u;
  char acText[256];

  memset(au8Hdr, 0, sizeof(au8Hdr));
  YW_CHECK(DM_SUCCESS == yw_asr_remote_encode_wav_hdr(16000u, au8Hdr));
  YW_CHECK(0 == memcmp(au8Hdr, "RIFF", 4u));
  YW_CHECK(32036u == yw__get_u32_le(au8Hdr + 4u));
  YW_CHECK(0 == memcmp(au8Hdr + 8u, "WAVE", 4u));
  YW_CHECK(0 == memcmp(au8Hdr + 12u, "fmt ", 4u));
  YW_CHECK(16u == yw__get_u32_le(au8Hdr + 16u));
  YW_CHECK(1u == yw__get_u16_le(au8Hdr + 20u));
  YW_CHECK(1u == yw__get_u16_le(au8Hdr + 22u));
  YW_CHECK(16000u == yw__get_u32_le(au8Hdr + 24u));
  YW_CHECK(32000u == yw__get_u32_le(au8Hdr + 28u));
  YW_CHECK(2u == yw__get_u16_le(au8Hdr + 32u));
  YW_CHECK(16u == yw__get_u16_le(au8Hdr + 34u));
  YW_CHECK(0 == memcmp(au8Hdr + 36u, "data", 4u));
  YW_CHECK(32000u == yw__get_u32_le(au8Hdr + 40u));

  /* 含 model + language(zh) + prompt 的完整 multipart 校验 */
  pstPcm = yw__make_tone_pcm(1u, 160u, 3000);
  YW_CHECK(DM_SUCCESS ==
           yw_asr_remote_build_multipart(pstPcm, "qwen3-asr-0.6b-yiwei", YW_VOICE_LANG_ZH,
                                         "一苇, DM_simple", "TESTBOUNDARY123", &pu8Body,
                                         &uBodyLen));
  YW_CHECK((NULL != pu8Body) && (uBodyLen > (44u + 320u)));
  if (NULL != pu8Body)
  {
    const uint8 *pu8Wav = yw__find_bytes(pu8Body, uBodyLen, "RIFF");
    YW_CHECK(NULL != yw__find_bytes(pu8Body, uBodyLen,
                                    "name=\"file\"; filename=\"audio.wav\"\r\n"
                                    "Content-Type: audio/wav\r\n\r\n"));
    YW_CHECK(NULL != pu8Wav);
    if (NULL != pu8Wav)
    {
      YW_CHECK(356u == yw__get_u32_le(pu8Wav + 4u));
      YW_CHECK(320u == yw__get_u32_le(pu8Wav + 40u));
      YW_CHECK(3000 == (int16)yw__get_u16_le(pu8Wav + 44u));
    }
    YW_CHECK(NULL != yw__find_bytes(pu8Body, uBodyLen,
                                    "name=\"model\"\r\n\r\nqwen3-asr-0.6b-yiwei\r\n"));
    YW_CHECK(NULL != yw__find_bytes(pu8Body, uBodyLen, "name=\"language\"\r\n\r\nzh\r\n"));
    YW_CHECK(NULL != yw__find_bytes(pu8Body, uBodyLen,
                                    "name=\"prompt\"\r\n\r\n一苇, DM_simple\r\n"));
    YW_CHECK(NULL != yw__find_bytes(pu8Body, uBodyLen, "--TESTBOUNDARY123--\r\n"));
    yw_asr_remote_buf_free(pu8Body);
  }

  /* Auto 语种且无热词时省略 language 与 prompt */
  pu8Body = NULL;
  uBodyLen = 0u;
  YW_CHECK(DM_SUCCESS ==
           yw_asr_remote_build_multipart(pstPcm, "whisper-1", YW_VOICE_LANG_AUTO, NULL,
                                         "TESTBOUNDARY456", &pu8Body, &uBodyLen));
  if (NULL != pu8Body)
  {
    YW_CHECK(NULL == yw__find_bytes(pu8Body, uBodyLen, "name=\"language\""));
    YW_CHECK(NULL == yw__find_bytes(pu8Body, uBodyLen, "name=\"prompt\""));
    yw_asr_remote_buf_free(pu8Body);
  }
  yw_pcm_buf_free(pstPcm);

  /* 响应解析：JSON text / JSON error / 纯文本兜底 */
  YW_CHECK(DM_SUCCESS ==
           yw_asr_remote_parse_response("{\"text\":\"测试成功\"}", acText, sizeof(acText)));
  YW_CHECK(0 == strcmp(acText, "测试成功"));
  YW_CHECK(DM_IO ==
           yw_asr_remote_parse_response("{\"error\":{\"message\":\"bad\"}}", acText,
                                        sizeof(acText)));
  YW_CHECK(DM_SUCCESS ==
           yw_asr_remote_parse_response("  纯文本结果 \r\n", acText, sizeof(acText)));
  YW_CHECK(0 == strcmp(acText, "纯文本结果"));
  YW_CHECK(YW_ERR_VOICE_EMPTY == yw_asr_remote_parse_response("", acText, sizeof(acText)));
  return;
}

/* ==================== 5) 本地 loopback HTTP 假服务器 + yw_asr_svc 端到端测试 ====================
 */

#if !defined(__linux__) || defined(YW_HAVE_LIBCURL)

typedef enum yw_mock_http_mode
{
  YW_MOCK_HTTP_OK_JSON = 0,
  YW_MOCK_HTTP_OK_TEXT = 1,
  YW_MOCK_HTTP_SLOW_TIMEOUT = 2,
  YW_MOCK_HTTP_DROP_CONN = 3,
  YW_MOCK_HTTP_500 = 4,
  YW_MOCK_HTTP_DUAL_MODEL_SLOW_PARTIAL = 5
} yw_mock_http_mode_et;

#define YW__MOCK_HTTP_MAX_CLI_THREADS 8u

typedef struct yw_mock_http_srv
{
  yw_sock_t iListenSock;
  uint16 u16Port;
  dm_thread_t stThread;
  dm_thread_t astCliThreads[YW__MOCK_HTTP_MAX_CLI_THREADS];
  uint32 u32CliThreadCnt;
  dm_mutex_t stLock;
  int iStop;
  yw_mock_http_mode_et eMode;
  uint32 u32ReqCount;
  char acLastReqLine[256];
  char acLastAuth[256];
  char acLastCt[256];
  uint8 *pu8LastBody;
  size_t uLastBodyLen;
} yw_mock_http_srv_st;

typedef struct yw_mock_http_cli_arg
{
  yw_mock_http_srv_st *pstSrv;
  yw_sock_t iCli;
} yw_mock_http_cli_arg_st;

static void yw__mock_http_parse_hdr_line(dm_in const char *pcLine, dm_in size_t uLen,
                                         dm_io yw_mock_http_srv_st *pstSrv,
                                         dm_io size_t *puContentLen)
{
  if ((uLen > 15u) && (0 == strncmp(pcLine, "Content-Length:", 15u)))
  {
    *puContentLen = (size_t)strtoull(pcLine + 15u, NULL, 10);
  }
  else if ((uLen > 15u) && (0 == strncmp(pcLine, "content-length:", 15u)))
  {
    *puContentLen = (size_t)strtoull(pcLine + 15u, NULL, 10);
  }
  else if ((uLen > 14u) && (0 == strncmp(pcLine, "Authorization:", 14u)))
  {
    const char *pcV = pcLine + 14u;
    size_t uVLen = uLen - 14u;
    while ((uVLen > 0u) && (' ' == *pcV))
    {
      pcV++;
      uVLen--;
    }
    if (uVLen >= sizeof(pstSrv->acLastAuth))
    {
      uVLen = sizeof(pstSrv->acLastAuth) - 1u;
    }
    memcpy(pstSrv->acLastAuth, pcV, uVLen);
    pstSrv->acLastAuth[uVLen] = '\0';
  }
  else if ((uLen > 13u) && (0 == strncmp(pcLine, "Content-Type:", 13u)))
  {
    const char *pcV = pcLine + 13u;
    size_t uVLen = uLen - 13u;
    while ((uVLen > 0u) && (' ' == *pcV))
    {
      pcV++;
      uVLen--;
    }
    if (uVLen >= sizeof(pstSrv->acLastCt))
    {
      uVLen = sizeof(pstSrv->acLastCt) - 1u;
    }
    memcpy(pstSrv->acLastCt, pcV, uVLen);
    pstSrv->acLastCt[uVLen] = '\0';
  }
  return;
}

static void yw__mock_http_handle_client(dm_io yw_mock_http_srv_st *pstSrv, dm_in yw_sock_t iCli)
{
  uint8 *pu8Buf = NULL;
  size_t uCap = 256u * 1024u;
  size_t uGot = 0u;
  size_t uHdrEnd = 0u;
  size_t uContentLen = 0u;
  yw_mock_http_mode_et eMode = YW_MOCK_HTTP_OK_JSON;

  dm_mutex_lock(&pstSrv->stLock);
  eMode = pstSrv->eMode;
  pstSrv->u32ReqCount++;
  dm_mutex_unlock(&pstSrv->stLock);

  if (YW_MOCK_HTTP_DROP_CONN == eMode)
  {
    yw_sock_close(iCli);
    return;
  }

  pu8Buf = (uint8 *)malloc(uCap);
  if (NULL == pu8Buf)
  {
    yw_sock_close(iCli);
    return;
  }

  /* 读满 HTTP 请求头与请求体 */
  while (uGot < uCap)
  {
    int iN = (int)recv(iCli, (char *)(pu8Buf + uGot), (int)(uCap - uGot), 0);
    if (iN <= 0)
    {
      break;
    }
    uGot += (size_t)iN;
    if (0u == uHdrEnd)
    {
      const uint8 *pu8Sep = yw__find_bytes(pu8Buf, uGot, "\r\n\r\n");
      if (NULL != pu8Sep)
      {
        size_t uPos = 0u;
        size_t uFirstEnd = 0u;

        uHdrEnd = (size_t)((pu8Sep - pu8Buf) + 4);
        dm_mutex_lock(&pstSrv->stLock);
        pstSrv->acLastReqLine[0] = '\0';
        pstSrv->acLastAuth[0] = '\0';
        pstSrv->acLastCt[0] = '\0';
        while (uPos < uHdrEnd)
        {
          const uint8 *pu8Nl = yw__find_bytes(pu8Buf + uPos, uHdrEnd - uPos, "\r\n");
          size_t uLineLen = (NULL != pu8Nl) ? (size_t)(pu8Nl - (pu8Buf + uPos)) : 0u;
          if (0u == uLineLen)
          {
            break;
          }
          if (0u == uFirstEnd)
          {
            size_t uCopy =
                (uLineLen < sizeof(pstSrv->acLastReqLine)) ? uLineLen
                                                           : (sizeof(pstSrv->acLastReqLine) - 1u);
            memcpy(pstSrv->acLastReqLine, pu8Buf + uPos, uCopy);
            pstSrv->acLastReqLine[uCopy] = '\0';
            uFirstEnd = 1u;
          }
          else
          {
            yw__mock_http_parse_hdr_line((const char *)(pu8Buf + uPos), uLineLen, pstSrv,
                                         &uContentLen);
          }
          uPos += uLineLen + 2u;
        }
        dm_mutex_unlock(&pstSrv->stLock);
      }
    }
    if ((uHdrEnd > 0u) && (uGot >= (uHdrEnd + uContentLen)))
    {
      break;
    }
  }

  int iIsPartialModel = 0;

  if ((uHdrEnd > 0u) && (uGot >= uHdrEnd))
  {
    size_t uBodyActual = uGot - uHdrEnd;
    if ((uBodyActual > 0u) &&
        (NULL != yw__find_bytes(pu8Buf + uHdrEnd, uBodyActual, "sensevoice-small")))
    {
      iIsPartialModel = 1;
    }
    dm_mutex_lock(&pstSrv->stLock);
    free(pstSrv->pu8LastBody);
    pstSrv->pu8LastBody = NULL;
    pstSrv->uLastBodyLen = 0u;
    if (uBodyActual > 0u)
    {
      pstSrv->pu8LastBody = (uint8 *)malloc(uBodyActual);
      if (NULL != pstSrv->pu8LastBody)
      {
        memcpy(pstSrv->pu8LastBody, pu8Buf + uHdrEnd, uBodyActual);
        pstSrv->uLastBodyLen = uBodyActual;
      }
    }
    dm_mutex_unlock(&pstSrv->stLock);
  }
  free(pu8Buf);

  if (YW_MOCK_HTTP_DUAL_MODEL_SLOW_PARTIAL == eMode)
  {
    const char *pcResp = NULL;
    if (0 != iIsPartialModel)
    {
      uint32 u32Step = 0u;
      for (u32Step = 0u; u32Step < 12u; u32Step++)
      {
        int iStop = 0;
        dm_mutex_lock(&pstSrv->stLock);
        iStop = pstSrv->iStop;
        dm_mutex_unlock(&pstSrv->stLock);
        if (0 != iStop)
        {
          break;
        }
        dm_sleep(50u);
      }
      pcResp = "HTTP/1.1 200 OK\r\n"
               "Content-Type: application/json; charset=utf-8\r\n"
               "Content-Length: 20\r\n"
               "Connection: close\r\n\r\n"
               "{\"text\":\"\xE6\x85\xA2\xE9\xA2\x84\xE8\xA7\x88\"}";
    }
    else
    {
      pcResp = "HTTP/1.1 200 OK\r\n"
               "Content-Type: application/json; charset=utf-8\r\n"
               "Content-Length: 20\r\n"
               "Connection: close\r\n\r\n"
               "{\"text\":\"\xE5\xBF\xAB\xE7\xBB\x88\xE7\xA8\xBF\"}";
    }
    (void)send(iCli, pcResp, (int)strlen(pcResp), 0);
    yw_sock_close(iCli);
    return;
  }

  if (YW_MOCK_HTTP_SLOW_TIMEOUT == eMode)
  {
    uint32 u32Step = 0u;
    for (u32Step = 0u; u32Step < 120u; u32Step++)
    {
      int iStop = 0;
      char cPeek = 0;
      fd_set stRd;
      struct timeval stTv;

      dm_mutex_lock(&pstSrv->stLock);
      iStop = pstSrv->iStop;
      dm_mutex_unlock(&pstSrv->stLock);
      if (0 != iStop)
      {
        break;
      }
      FD_ZERO(&stRd);
      FD_SET(iCli, &stRd);
      stTv.tv_sec = 0;
      stTv.tv_usec = 50000;
      if (select((int)iCli + 1, &stRd, NULL, NULL, &stTv) > 0)
      {
        if (recv(iCli, &cPeek, 1, MSG_PEEK) <= 0)
        {
          break;
        }
      }
    }
    yw_sock_close(iCli);
    return;
  }

  {
    const char *pcResp = NULL;
    if (YW_MOCK_HTTP_OK_JSON == eMode)
    {
      pcResp = "HTTP/1.1 200 OK\r\n"
               "Content-Type: application/json; charset=utf-8\r\n"
               "Content-Length: 23\r\n"
               "Connection: close\r\n\r\n"
               "{\"text\":\"\xE6\xB5\x8B\xE8\xAF\x95\xE6\x88\x90\xE5\x8A\x9F\"}";
    }
    else if (YW_MOCK_HTTP_OK_TEXT == eMode)
    {
      pcResp = "HTTP/1.1 200 OK\r\n"
               "Content-Type: text/plain; charset=utf-8\r\n"
               "Content-Length: 17\r\n"
               "Connection: close\r\n\r\n"
               "\xE7\xBA\xAF\xE6\x96\x87\xE6\x9C\xAC\xE8\xAF\x86\xE5\x88\xAB\r\n";
    }
    else
    {
      pcResp = "HTTP/1.1 500 Internal Server Error\r\n"
               "Content-Type: application/json\r\n"
               "Content-Length: 16\r\n"
               "Connection: close\r\n\r\n"
               "{\"error\":\"boom\"}";
    }
    (void)send(iCli, pcResp, (int)strlen(pcResp), 0);
  }
  yw_sock_close(iCli);
  return;
}

static void yw__mock_http_cli_thread(dm_io void *pvArg)
{
  yw_mock_http_cli_arg_st *pstA = (yw_mock_http_cli_arg_st *)pvArg;
  if (NULL != pstA)
  {
    yw__mock_http_handle_client(pstA->pstSrv, pstA->iCli);
    free(pstA);
  }
  return;
}

static void yw__mock_http_thread(dm_io void *pvArg)
{
  yw_mock_http_srv_st *pstSrv = (yw_mock_http_srv_st *)pvArg;

  for (;;)
  {
    fd_set stFds;
    struct timeval stTv;
    int iStop = 0;
    int iSel = 0;

    dm_mutex_lock(&pstSrv->stLock);
    iStop = pstSrv->iStop;
    dm_mutex_unlock(&pstSrv->stLock);
    if (0 != iStop)
    {
      break;
    }

    FD_ZERO(&stFds);
    FD_SET(pstSrv->iListenSock, &stFds);
    stTv.tv_sec = 0;
    stTv.tv_usec = 30000;
    iSel = select((int)pstSrv->iListenSock + 1, &stFds, NULL, NULL, &stTv);
    if (iSel > 0)
    {
      yw_sock_t iCli = accept(pstSrv->iListenSock, NULL, NULL);
      if (YW_INVALID_SOCK != iCli)
      {
        yw_mock_http_mode_et eCurMode = YW_MOCK_HTTP_OK_JSON;
        dm_mutex_lock(&pstSrv->stLock);
        eCurMode = pstSrv->eMode;
        dm_mutex_unlock(&pstSrv->stLock);
        if ((YW_MOCK_HTTP_DUAL_MODEL_SLOW_PARTIAL == eCurMode) &&
            (pstSrv->u32CliThreadCnt < YW__MOCK_HTTP_MAX_CLI_THREADS))
        {
          yw_mock_http_cli_arg_st *pstA =
              (yw_mock_http_cli_arg_st *)calloc(1u, sizeof(yw_mock_http_cli_arg_st));
          if (NULL != pstA)
          {
            pstA->pstSrv = pstSrv;
            pstA->iCli = iCli;
            if (0 == dm_thread_create(&pstSrv->astCliThreads[pstSrv->u32CliThreadCnt],
                                      yw__mock_http_cli_thread, pstA))
            {
              pstSrv->u32CliThreadCnt++;
              continue;
            }
            free(pstA);
          }
        }
        yw__mock_http_handle_client(pstSrv, iCli);
      }
    }
  }
  return;
}

static int yw__mock_http_start(dm_out yw_mock_http_srv_st *pstSrv)
{
  struct sockaddr_in stAddr;
  socklen_t iAddrLen = (socklen_t)sizeof(stAddr);
  int iOne = 1;

  memset(pstSrv, 0, sizeof(*pstSrv));
  pstSrv->iListenSock = socket(AF_INET, SOCK_STREAM, 0);
  if (YW_INVALID_SOCK == pstSrv->iListenSock)
  {
    return DM_IO;
  }
  (void)setsockopt(pstSrv->iListenSock, SOL_SOCKET, SO_REUSEADDR, (const char *)&iOne,
                   (int)sizeof(iOne));
  memset(&stAddr, 0, sizeof(stAddr));
  stAddr.sin_family = AF_INET;
  stAddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  stAddr.sin_port = 0u;
  if ((0 != bind(pstSrv->iListenSock, (struct sockaddr *)&stAddr, (int)sizeof(stAddr))) ||
      (0 != listen(pstSrv->iListenSock, 8)) ||
      (0 != getsockname(pstSrv->iListenSock, (struct sockaddr *)&stAddr, &iAddrLen)))
  {
    yw_sock_close(pstSrv->iListenSock);
    pstSrv->iListenSock = YW_INVALID_SOCK;
    return DM_IO;
  }
  pstSrv->u16Port = ntohs(stAddr.sin_port);
  (void)dm_mutex_init(&pstSrv->stLock);
  if (0 != dm_thread_create(&pstSrv->stThread, yw__mock_http_thread, pstSrv))
  {
    dm_mutex_destroy(&pstSrv->stLock);
    yw_sock_close(pstSrv->iListenSock);
    pstSrv->iListenSock = YW_INVALID_SOCK;
    return DM_FAILD;
  }
  return DM_SUCCESS;
}

static void yw__mock_http_stop(dm_io yw_mock_http_srv_st *pstSrv)
{
  uint32 u32I = 0u;

  dm_mutex_lock(&pstSrv->stLock);
  pstSrv->iStop = 1;
  dm_mutex_unlock(&pstSrv->stLock);
  (void)dm_thread_join(&pstSrv->stThread);
  for (u32I = 0u; u32I < pstSrv->u32CliThreadCnt; u32I++)
  {
    (void)dm_thread_join(&pstSrv->astCliThreads[u32I]);
  }
  pstSrv->u32CliThreadCnt = 0u;
  if (YW_INVALID_SOCK != pstSrv->iListenSock)
  {
    yw_sock_close(pstSrv->iListenSock);
    pstSrv->iListenSock = YW_INVALID_SOCK;
  }
  free(pstSrv->pu8LastBody);
  pstSrv->pu8LastBody = NULL;
  dm_mutex_destroy(&pstSrv->stLock);
  return;
}

/* ==================== 本地回退 Mock 后端与回调等待辅助 ==================== */

typedef struct yw_local_mock
{
  uint32 u32LoadCalls;
  uint32 u32TranscribeCalls;
  uint32 u32UnloadCalls;
} yw_local_mock_st;

static int yw__local_mock_load(dm_in const yw_verified_model_st *pstVad,
                               dm_in const yw_verified_model_st *pstAsr, dm_io void *pvCtx,
                               dm_out void **ppvOut)
{
  yw_local_mock_st *pstM = (yw_local_mock_st *)pvCtx;
  (void)pstVad;
  (void)pstAsr;
  pstM->u32LoadCalls++;
  *ppvOut = pstM;
  return DM_SUCCESS;
}

static int yw__local_mock_transcribe(dm_io void *pvEng, dm_in const yw_pcm_buf_st *pstPcm,
                                     dm_in const char *pcHotwords, dm_out char *pcTextOut,
                                     dm_in size_t uTextCap)
{
  yw_local_mock_st *pstM = (yw_local_mock_st *)pvEng;
  (void)pstPcm;
  (void)pcHotwords;
  pstM->u32TranscribeCalls++;
  (void)snprintf(pcTextOut, uTextCap, "本地回退成功");
  return DM_SUCCESS;
}

static void yw__local_mock_unload(dm_io void *pvEng, dm_io void *pvCtx)
{
  yw_local_mock_st *pstM = (yw_local_mock_st *)pvCtx;
  (void)pvEng;
  pstM->u32UnloadCalls++;
  return;
}

typedef struct yw_asr_cb_wait
{
  uint32 u32DoneCnt;
  int iLastErr;
  char acLastText[256];
} yw_asr_cb_wait_st;

static void yw__on_asr_cb(dm_in uint64 u64UtterID, dm_in int iErr, dm_in const char *pcRawText,
                          dm_io void *pvUser)
{
  yw_asr_cb_wait_st *pstW = (yw_asr_cb_wait_st *)pvUser;
  (void)u64UtterID;
  pstW->u32DoneCnt++;
  pstW->iLastErr = iErr;
  (void)snprintf(pstW->acLastText, sizeof(pstW->acLastText), "%s",
                 (NULL != pcRawText) ? pcRawText : "");
  return;
}

static void yw__spin_wait(dm_io yw_asr_cb_wait_st *pstW, dm_in uint32 u32Target)
{
  uint32 u32I = 0u;
  for (u32I = 0u; (u32I < 1600u) && (pstW->u32DoneCnt < u32Target); u32I++)
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    dm_sleep(5u);
  }
  (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
  return;
}

static void yw__test_e2e_loopback_and_fallback(void)
{
  char acDir[512] = {0};
  char acCfgPath[560] = {0};
  char acVadPath[560] = {0};
  char acAsrPath[560] = {0};
  uint8 au8Model[32];
  uint8 au8Dig[DM_SHA256_DIGEST_SIZE];
  yw_model_spec_st astSpecs[2];
  yw_manifest_t *pstMf = NULL;
  yw_asr_svc_t *pstAsr = NULL;
  yw_local_mock_st stLocal;
  yw_asr_backend_st stBe;
  yw_mock_http_srv_st stSrv;
  yw_asr_remote_cfg_st stCfg;
  yw_asr_job_st stJob;
  yw_asr_cb_wait_st stWait;
  int64 i64Pid = -1;
  dm_mem_tag_stat_st stAsrStat;
  dm_mem_tag_stat_st stPlatStat;

  YW_CHECK(DM_SUCCESS == yw__mock_http_start(&stSrv));
  if (YW_INVALID_SOCK == stSrv.iListenSock)
  {
    return;
  }

  yw__make_tmp_dir("e2e", acDir, sizeof(acDir));
  (void)snprintf(acCfgPath, sizeof(acCfgPath), "%s/asr_remote.json", acDir);
  (void)snprintf(acVadPath, sizeof(acVadPath), "%s/silero_vad.onnx", acDir);
  (void)snprintf(acAsrPath, sizeof(acAsrPath), "%s/model.int8.onnx", acDir);

  memset(au8Model, 0x11, sizeof(au8Model));
  au8Model[0] = 0x08u;
  YW_CHECK(DM_OK == dm_fs_write_atomic(acVadPath, au8Model, sizeof(au8Model), 0600));
  YW_CHECK(DM_OK == dm_fs_write_atomic(acAsrPath, au8Model, sizeof(au8Model), 0600));

  memset(astSpecs, 0, sizeof(astSpecs));
  (void)dm_sha256_buf(au8Model, sizeof(au8Model), au8Dig);
  (void)snprintf(astSpecs[0].acModelID, sizeof(astSpecs[0].acModelID), "silero-vad");
  astSpecs[0].u8FileCount = 1u;
  (void)snprintf(astSpecs[0].astFiles[0].stFile.acFileName,
                 sizeof(astSpecs[0].astFiles[0].stFile.acFileName), "silero_vad.onnx");
  (void)dm_sha256_to_hex(au8Dig, astSpecs[0].astFiles[0].stFile.acSha256Hex, 65u);
  astSpecs[0].astFiles[0].stFile.u64ExpectedBytes = (uint64)sizeof(au8Model);

  (void)snprintf(astSpecs[1].acModelID, sizeof(astSpecs[1].acModelID), "%s",
                 YW_ASR_MANIFEST_MODEL_ID);
  astSpecs[1].u8FileCount = 1u;
  (void)snprintf(astSpecs[1].astFiles[0].stFile.acFileName,
                 sizeof(astSpecs[1].astFiles[0].stFile.acFileName), "model.int8.onnx");
  (void)dm_sha256_to_hex(au8Dig, astSpecs[1].astFiles[0].stFile.acSha256Hex, 65u);
  astSpecs[1].astFiles[0].stFile.u64ExpectedBytes = (uint64)sizeof(au8Model);

  YW_CHECK(DM_SUCCESS == yw_manifest_create_with_specs(acDir, astSpecs, 2u, &pstMf));
  YW_CHECK(DM_SUCCESS == yw_asr_svc_create(pstMf, &pstAsr));

  memset(&stLocal, 0, sizeof(stLocal));
  memset(&stBe, 0, sizeof(stBe));
  stBe.pfLoad = yw__local_mock_load;
  stBe.pfTranscribe = yw__local_mock_transcribe;
  stBe.pfUnload = yw__local_mock_unload;
  stBe.pvBackendCtx = &stLocal;
  YW_CHECK(DM_SUCCESS == yw_asr_svc_set_backend(pstAsr, &stBe));
  YW_CHECK(DM_SUCCESS == yw_asr_svc_set_remote_cfg_path(pstAsr, acCfgPath));
  YW_CHECK(DM_SUCCESS == yw_asr_svc_set_language(pstAsr, YW_VOICE_LANG_ZH));

  /* 写入远端启用配置（含 DPAPI 加密密钥） */
  yw_asr_remote_cfg_init_defaults(&stCfg);
  stCfg.bEnabled = DM_TRUE;
  (void)snprintf(stCfg.acEndpointUrl, sizeof(stCfg.acEndpointUrl),
                 "http://127.0.0.1:%u/v1/audio/transcriptions", (unsigned int)stSrv.u16Port);
  (void)snprintf(stCfg.acModel, sizeof(stCfg.acModel), "qwen3-asr-0.6b-yiwei");
  stCfg.u32TimeoutMs = 3000u;
  stCfg.bFallbackLocal = DM_TRUE;
#if defined(_WIN32)
  YW_CHECK(DM_SUCCESS == yw_plat_secret_protect("sk-test-dummy-0004", stCfg.acApiKeyEnc,
                                                sizeof(stCfg.acApiKeyEnc)));
#endif
  YW_CHECK(DM_SUCCESS == yw_asr_remote_save_json(acCfgPath, &stCfg));

  /* E2E-1: PREWARM 绝不拉起本地引擎/子进程（0 MB 本地内存） */
  YW_CHECK(DM_SUCCESS == yw_asr_svc_prewarm_async(pstAsr));
  dm_sleep(60u);
  YW_CHECK(0u == stLocal.u32LoadCalls);
  YW_CHECK(DM_FALSE == yw_asr_svc_is_loaded(pstAsr));
  YW_CHECK(DM_SUCCESS == yw_asr_svc_worker_pid(pstAsr, &i64Pid));
  YW_CHECK(0 == i64Pid);

  /* E2E-2: 正常远端转写 {"text":"测试成功"} + 校验 model/language/prompt/Bearer/WAV 透传 */
  memset(&stWait, 0, sizeof(stWait));
  memset(&stJob, 0, sizeof(stJob));
  stJob.u64UtterID = 1001u;
  stJob.pstOwnedPcm = yw__make_tone_pcm(1001u, 8000u, 5000);
  stJob.pcHotwords = "一苇, DM_simple";
  YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_cb, &stWait));
  yw__spin_wait(&stWait, 1u);
  YW_CHECK(1u == stWait.u32DoneCnt);
  YW_CHECK(DM_SUCCESS == stWait.iLastErr);
  YW_CHECK(0 == strcmp(stWait.acLastText, "测试成功"));
  YW_CHECK(0u == stLocal.u32LoadCalls);
  YW_CHECK(0u == stLocal.u32TranscribeCalls);

  dm_mutex_lock(&stSrv.stLock);
  YW_CHECK(0 == strncmp(stSrv.acLastReqLine, "POST /v1/audio/transcriptions HTTP/", 35u));
#if defined(_WIN32)
  YW_CHECK(0 == strcmp(stSrv.acLastAuth, "Bearer sk-test-dummy-0004"));
#endif
  YW_CHECK(NULL != strstr(stSrv.acLastCt, "multipart/form-data; boundary="));
  YW_CHECK((NULL != stSrv.pu8LastBody) && (stSrv.uLastBodyLen > 16000u));
  if (NULL != stSrv.pu8LastBody)
  {
    YW_CHECK(NULL != yw__find_bytes(stSrv.pu8LastBody, stSrv.uLastBodyLen, "RIFF"));
    YW_CHECK(NULL != yw__find_bytes(stSrv.pu8LastBody, stSrv.uLastBodyLen, "WAVE"));
    YW_CHECK(NULL != yw__find_bytes(stSrv.pu8LastBody, stSrv.uLastBodyLen,
                                    "name=\"model\"\r\n\r\nqwen3-asr-0.6b-yiwei\r\n"));
    YW_CHECK(NULL != yw__find_bytes(stSrv.pu8LastBody, stSrv.uLastBodyLen,
                                    "name=\"language\"\r\n\r\nzh\r\n"));
    YW_CHECK(NULL != yw__find_bytes(stSrv.pu8LastBody, stSrv.uLastBodyLen,
                                    "name=\"prompt\"\r\n\r\n一苇,DM_simple\r\n"));
  }
  dm_mutex_unlock(&stSrv.stLock);

  /* E2E-3: 纯文本响应兜底 */
  dm_mutex_lock(&stSrv.stLock);
  stSrv.eMode = YW_MOCK_HTTP_OK_TEXT;
  dm_mutex_unlock(&stSrv.stLock);
  memset(&stWait, 0, sizeof(stWait));
  stJob.u64UtterID = 1002u;
  stJob.pstOwnedPcm = yw__make_tone_pcm(1002u, 8000u, 5000);
  stJob.pcHotwords = NULL;
  YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_cb, &stWait));
  yw__spin_wait(&stWait, 1u);
  YW_CHECK(DM_SUCCESS == stWait.iLastErr);
  YW_CHECK(0 == strcmp(stWait.acLastText, "纯文本识别"));
  YW_CHECK(0u == stLocal.u32LoadCalls);

  /* E2E-4: 超时（真触发 DM_TIMEOUT）+ fallback_local=true -> 无缝自动回退本地后端 */
  stCfg.u32TimeoutMs = 1000u;
  stCfg.bFallbackLocal = DM_TRUE;
  YW_CHECK(DM_SUCCESS == yw_asr_remote_save_json(acCfgPath, &stCfg));
  dm_mutex_lock(&stSrv.stLock);
  stSrv.eMode = YW_MOCK_HTTP_SLOW_TIMEOUT;
  dm_mutex_unlock(&stSrv.stLock);
  {
    yw_pcm_buf_st *pstToPcm = yw__make_tone_pcm(10025u, 8000u, 5000);
    char acToText[128] = {0};
    YW_CHECK(DM_TIMEOUT == yw_asr_remote_transcribe_ex(&stCfg, pstToPcm, YW_VOICE_LANG_ZH, NULL,
                                                       DM_FALSE, 0u, acToText, sizeof(acToText)));
    yw_pcm_buf_free(pstToPcm);
  }
  memset(&stWait, 0, sizeof(stWait));
  stJob.u64UtterID = 1003u;
  stJob.pstOwnedPcm = yw__make_tone_pcm(1003u, 8000u, 5000);
  YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_cb, &stWait));
  yw__spin_wait(&stWait, 1u);
  YW_CHECK(DM_SUCCESS == stWait.iLastErr);
  YW_CHECK(0 == strcmp(stWait.acLastText, "本地回退成功"));
  YW_CHECK(1u == stLocal.u32LoadCalls);
  YW_CHECK(1u == stLocal.u32TranscribeCalls);

  /* E2E-5: 对端直接断连 + fallback_local=true -> 无缝自动回退本地后端 */
  dm_mutex_lock(&stSrv.stLock);
  stSrv.eMode = YW_MOCK_HTTP_DROP_CONN;
  dm_mutex_unlock(&stSrv.stLock);
  memset(&stWait, 0, sizeof(stWait));
  stJob.u64UtterID = 1004u;
  stJob.pstOwnedPcm = yw__make_tone_pcm(1004u, 8000u, 5000);
  YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_cb, &stWait));
  yw__spin_wait(&stWait, 1u);
  YW_CHECK(DM_SUCCESS == stWait.iLastErr);
  YW_CHECK(0 == strcmp(stWait.acLastText, "本地回退成功"));
  YW_CHECK(2u == stLocal.u32TranscribeCalls);

  /* E2E-6: HTTP 500 且 fallback_local=false -> 直接返错，不走本地 */
  stCfg.u32TimeoutMs = 2000u;
  stCfg.bFallbackLocal = DM_FALSE;
  YW_CHECK(DM_SUCCESS == yw_asr_remote_save_json(acCfgPath, &stCfg));
  dm_mutex_lock(&stSrv.stLock);
  stSrv.eMode = YW_MOCK_HTTP_500;
  dm_mutex_unlock(&stSrv.stLock);
  memset(&stWait, 0, sizeof(stWait));
  stJob.u64UtterID = 1005u;
  stJob.pstOwnedPcm = yw__make_tone_pcm(1005u, 8000u, 5000);
  YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_cb, &stWait));
  yw__spin_wait(&stWait, 1u);
  YW_CHECK(DM_IO == stWait.iLastErr);
  YW_CHECK(2u == stLocal.u32TranscribeCalls);

  /* E2E-7: 热重载 enabled: true -> false 无需重启服务，后续请求零 HTTP 直走本地 */
  {
    uint32 u32ReqBefore = 0u;
    stCfg.bEnabled = DM_FALSE;
    YW_CHECK(DM_SUCCESS == yw_asr_remote_save_json(acCfgPath, &stCfg));
    dm_mutex_lock(&stSrv.stLock);
    u32ReqBefore = stSrv.u32ReqCount;
    dm_mutex_unlock(&stSrv.stLock);

    memset(&stWait, 0, sizeof(stWait));
    stJob.u64UtterID = 1006u;
    stJob.pstOwnedPcm = yw__make_tone_pcm(1006u, 8000u, 5000);
    YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_cb, &stWait));
    yw__spin_wait(&stWait, 1u);
    YW_CHECK(DM_SUCCESS == stWait.iLastErr);
    YW_CHECK(0 == strcmp(stWait.acLastText, "本地回退成功"));
    YW_CHECK(3u == stLocal.u32TranscribeCalls);
    dm_mutex_lock(&stSrv.stLock);
    YW_CHECK(u32ReqBefore == stSrv.u32ReqCount);
    dm_mutex_unlock(&stSrv.stLock);
  }

  /* E2E-8 (YW-029): partial_model 快慢双模型分流（partial -> sensevoice-small, final -> main, 空串回退主模型） */
  {
    stCfg.bEnabled = DM_TRUE;
    stCfg.u32TimeoutMs = 3000u;
    stCfg.bFallbackLocal = DM_FALSE;
    (void)snprintf(stCfg.acModel, sizeof(stCfg.acModel), "qwen3-asr-0.6b-yiwei");
    (void)snprintf(stCfg.acPartialModel, sizeof(stCfg.acPartialModel), "sensevoice-small");
    YW_CHECK(DM_SUCCESS == yw_asr_remote_save_json(acCfgPath, &stCfg));
    dm_mutex_lock(&stSrv.stLock);
    stSrv.eMode = YW_MOCK_HTTP_OK_JSON;
    dm_mutex_unlock(&stSrv.stLock);

    /* bPartial=DM_TRUE -> 命中 partial_model */
    memset(&stWait, 0, sizeof(stWait));
    memset(&stJob, 0, sizeof(stJob));
    stJob.u64UtterID = 2001u;
    stJob.bPartial = DM_TRUE;
    stJob.pstOwnedPcm = yw__make_tone_pcm(2001u, 8000u, 5000);
    YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_cb, &stWait));
    yw__spin_wait(&stWait, 1u);
    YW_CHECK(DM_SUCCESS == stWait.iLastErr);
    dm_mutex_lock(&stSrv.stLock);
    YW_CHECK((NULL != stSrv.pu8LastBody) &&
             (NULL != yw__find_bytes(stSrv.pu8LastBody, stSrv.uLastBodyLen,
                                     "name=\"model\"\r\n\r\nsensevoice-small\r\n")));
    dm_mutex_unlock(&stSrv.stLock);

    /* bPartial=DM_FALSE -> 命中主 model */
    memset(&stWait, 0, sizeof(stWait));
    memset(&stJob, 0, sizeof(stJob));
    stJob.u64UtterID = 2002u;
    stJob.bPartial = DM_FALSE;
    stJob.pstOwnedPcm = yw__make_tone_pcm(2002u, 8000u, 5000);
    YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_cb, &stWait));
    yw__spin_wait(&stWait, 1u);
    YW_CHECK(DM_SUCCESS == stWait.iLastErr);
    dm_mutex_lock(&stSrv.stLock);
    YW_CHECK((NULL != stSrv.pu8LastBody) &&
             (NULL != yw__find_bytes(stSrv.pu8LastBody, stSrv.uLastBodyLen,
                                     "name=\"model\"\r\n\r\nqwen3-asr-0.6b-yiwei\r\n")));
    dm_mutex_unlock(&stSrv.stLock);

    /* partial_model 清空热重载后，bPartial=DM_TRUE 自动沿用主 model */
    stCfg.acPartialModel[0] = '\0';
    YW_CHECK(DM_SUCCESS == yw_asr_remote_save_json(acCfgPath, &stCfg));
    memset(&stWait, 0, sizeof(stWait));
    memset(&stJob, 0, sizeof(stJob));
    stJob.u64UtterID = 2003u;
    stJob.bPartial = DM_TRUE;
    stJob.pstOwnedPcm = yw__make_tone_pcm(2003u, 8000u, 5000);
    YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_cb, &stWait));
    yw__spin_wait(&stWait, 1u);
    YW_CHECK(DM_SUCCESS == stWait.iLastErr);
    dm_mutex_lock(&stSrv.stLock);
    YW_CHECK((NULL != stSrv.pu8LastBody) &&
             (NULL != yw__find_bytes(stSrv.pu8LastBody, stSrv.uLastBodyLen,
                                     "name=\"model\"\r\n\r\nqwen3-asr-0.6b-yiwei\r\n")));
    dm_mutex_unlock(&stSrv.stLock);
  }

  /* E2E-9 (YW-029): 消除队头阻塞——慢速 partial (600ms) 在途时，final 立即并发直通（<350ms）且旧 partial 静默作废 */
  {
    yw_asr_cb_wait_st stPartialWait;
    yw_asr_cb_wait_st stFinalWait;
    uint64 u64T0 = 0u;
    uint64 u64FinalMs = 0u;

    (void)snprintf(stCfg.acPartialModel, sizeof(stCfg.acPartialModel), "sensevoice-small");
    YW_CHECK(DM_SUCCESS == yw_asr_remote_save_json(acCfgPath, &stCfg));
    dm_mutex_lock(&stSrv.stLock);
    stSrv.eMode = YW_MOCK_HTTP_DUAL_MODEL_SLOW_PARTIAL;
    dm_mutex_unlock(&stSrv.stLock);

    memset(&stPartialWait, 0, sizeof(stPartialWait));
    memset(&stFinalWait, 0, sizeof(stFinalWait));

    memset(&stJob, 0, sizeof(stJob));
    stJob.u64UtterID = 3001u;
    stJob.bPartial = DM_TRUE;
    stJob.pstOwnedPcm = yw__make_tone_pcm(3001u, 8000u, 5000);
    YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_cb, &stPartialWait));
    dm_sleep(40u); /* 让 partial 进入 600ms 远端 HTTP 请求在途 */

    u64T0 = dm_hrtime();
    memset(&stJob, 0, sizeof(stJob));
    stJob.u64UtterID = 3002u;
    stJob.bPartial = DM_FALSE;
    stJob.pstOwnedPcm = yw__make_tone_pcm(3002u, 8000u, 5000);
    YW_CHECK(DM_SUCCESS == yw_asr_svc_submit_async(pstAsr, &stJob, yw__on_asr_cb, &stFinalWait));
    yw__spin_wait(&stFinalWait, 1u);
    u64FinalMs = (dm_hrtime() - u64T0) / 1000000u;

    YW_CHECK(1u == stFinalWait.u32DoneCnt);
    YW_CHECK(DM_SUCCESS == stFinalWait.iLastErr);
    YW_CHECK(0 == strcmp(stFinalWait.acLastText, "快终稿"));
    YW_CHECK(u64FinalMs < 350u);

    /* 等待在途慢 partial 结束，验证其因 final 代际推进被静默抑制（无旧预览乱入） */
    yw__spin_wait(&stPartialWait, 1u);
    YW_CHECK(1u == stPartialWait.u32DoneCnt);
    YW_CHECK(YW_ERR_VOICE_EMPTY == stPartialWait.iLastErr);
    YW_CHECK('\0' == stPartialWait.acLastText[0]);
  }

  yw_asr_remote_cfg_wipe(&stCfg);
  yw_asr_svc_destroy(pstAsr);
  yw_manifest_destroy(pstMf);
  (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
  yw__mock_http_stop(&stSrv);
  (void)dm_fs_rm_rf(acDir);

  memset(&stAsrStat, 0, sizeof(stAsrStat));
  dm_mem_tag_stat(YW_MEM_TAG_ASR, &stAsrStat);
  YW_CHECK(0u == stAsrStat.u64LiveBlocks);
  memset(&stPlatStat, 0, sizeof(stPlatStat));
  dm_mem_tag_stat(YW_MEM_TAG_PLAT, &stPlatStat);
  YW_CHECK(0u == stPlatStat.u64LiveBlocks);
  return;
}

#endif /* !defined(__linux__) || defined(YW_HAVE_LIBCURL) */

int main(void)
{
#if defined(_WIN32)
  WSADATA stWsa;
  memset(&stWsa, 0, sizeof(stWsa));
  if (0 != WSAStartup(MAKEWORD(2, 2), &stWsa))
  {
    (void)fprintf(stderr, "WSAStartup failed\n");
    return 1;
  }
#endif

  yw__test_url_security();
  yw__test_secret_dpapi();
  yw__test_cfg_json();
  yw__test_wav_and_multipart();
#if !defined(__linux__) || defined(YW_HAVE_LIBCURL)
  yw__test_e2e_loopback_and_fallback();
#endif

#if defined(_WIN32)
  (void)WSACleanup();
#endif

  (void)printf("test_asr_remote: pass=%d fail=%d\n", g_iPass, g_iFail);
  return (0 == g_iFail) ? 0 : 1;
}
