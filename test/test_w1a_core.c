/**
 ******************************************************************************
 * @file    test_w1a_core.c
 * @brief   W1-A 平台层 (plat)、配置/词库元数据/状态机 (service) 与自主最小守护主循环全量单测。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "daemon.h"
#include "plat/yw_plat_http.h"
#include "plat/yw_plat_path.h"
#include "plat/yw_plat_proc.h"
#include "plat/yw_plat_rand.h"
#include "proto/yw_ipc_proto.h"
#include "service/yw_cfg.h"
#include "service/yw_dict_meta.h"
#include "service/yw_ime_state.h"
#include <dm.h>
#include <dm/flock.h>
#include <dm/fs_util.h>
#include <dm/link.h>
#include <dm/mem.h>
#include <dm/sys_proto.h>

#include <stdio.h>
#include <string.h>
#if defined(_WIN32)
#include <windows.h>
#include <wchar.h>
#else
#include <signal.h>
#include <sys/stat.h>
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

static void yw__make_tmp_dir(dm_in const char *pcSuffix, dm_out char *pcOut, dm_in size_t uCap)
{
  char acTmp[256] = {0};
  size_t uLen = sizeof(acTmp);

  YW_CHECK(0 == dm_os_tmpdir(acTmp, &uLen));
  (void)snprintf(pcOut, uCap, "%s/yiwei_w1a_%s_%d", acTmp, pcSuffix, (int)dm_os_getpid());
  (void)dm_fs_rm_rf(pcOut);
  YW_CHECK(DM_OK == dm_fs_mkdir_p(pcOut, 0700));
  return;
}

static void yw__test_plat_path_and_http(void)
{
  static const char *const s_apcAllow[] = {"huggingface.co", "github.com"};
  char acBuf[512] = {0};
  char acDir[512] = {0};
  char acFile[576] = {0};
  uint64 u64Free = 0u;
  yw_plat_file_id_st stId;

  YW_CHECK(DM_SUCCESS == yw_plat_user_data_dir(acBuf, sizeof(acBuf)));
  YW_CHECK('\0' != acBuf[0]);

  YW_CHECK(DM_SUCCESS == yw_plat_app_bin_dir(acBuf, sizeof(acBuf)));
  YW_CHECK('\0' != acBuf[0]);

  yw__make_tmp_dir("path", acDir, sizeof(acDir));
  YW_CHECK(DM_SUCCESS == yw_plat_ipc_endpoint(acDir, acBuf, sizeof(acBuf)));
  YW_CHECK('\0' != acBuf[0]);

  YW_CHECK(DM_SUCCESS == yw_plat_disk_free_bytes(acDir, &u64Free));
  YW_CHECK(u64Free > 0u);
  YW_CHECK(DM_SUCCESS == yw_plat_check_dir_safe(acDir));

  (void)snprintf(acFile, sizeof(acFile), "%s/sample.bin", acDir);
  YW_CHECK(DM_OK == dm_fs_write_atomic(acFile, "hello", 5u, 0600));
  YW_CHECK(DM_SUCCESS == yw_plat_check_file_safe(acFile, &stId));
  YW_CHECK(5u == stId.u64Size);

#if !defined(_WIN32)
  {
    char acLink[576] = {0};
    char acWorldDir[576] = {0};

    (void)snprintf(acLink, sizeof(acLink), "%s/evil_link", acDir);
    YW_CHECK(0 == symlink(acFile, acLink));
    YW_CHECK(DM_PERM == yw_plat_check_file_safe(acLink, NULL));

    (void)snprintf(acWorldDir, sizeof(acWorldDir), "%s/world", acDir);
    YW_CHECK(DM_OK == dm_fs_mkdir_p(acWorldDir, 0700));
    YW_CHECK(0 == chmod(acWorldDir, 0777));
    YW_CHECK(DM_PERM == yw_plat_check_dir_safe(acWorldDir));
    (void)chmod(acWorldDir, 0700);
  }
#endif

  /* URL 安全校验（含 P0-1 authority 截断绕过与控制字符负例） */
  YW_CHECK(DM_SUCCESS ==
           yw_plat_http_check_url("https://HuggingFace.co/org/model.onnx", s_apcAllow, 2u));
  YW_CHECK(DM_SUCCESS ==
           yw_plat_http_check_url("https://huggingface.co:443/org/model.onnx", s_apcAllow, 2u));
  YW_CHECK(YW_ERR_NON_HTTPS ==
           yw_plat_http_check_url("http://huggingface.co/model.onnx", s_apcAllow, 2u));
  YW_CHECK(YW_ERR_MODEL_HOST_DENY ==
           yw_plat_http_check_url("https://evil.example/model.onnx", s_apcAllow, 2u));
  YW_CHECK(YW_ERR_MODEL_HOST_DENY ==
           yw_plat_http_check_url("https://user@huggingface.co/model.onnx", s_apcAllow, 2u));
  YW_CHECK(YW_ERR_MODEL_HOST_DENY ==
           yw_plat_http_check_url("https://huggingface.co:443@evil.example/x", s_apcAllow, 2u));
  YW_CHECK(YW_ERR_MODEL_HOST_DENY ==
           yw_plat_http_check_url("https://huggingface.co:abc/x", s_apcAllow, 2u));
  YW_CHECK(YW_ERR_MODEL_HOST_DENY ==
           yw_plat_http_check_url("https://huggingface.co:99999/x", s_apcAllow, 2u));
  YW_CHECK(YW_ERR_MODEL_HOST_DENY ==
           yw_plat_http_check_url("https://huggingface.co\r\n/x", s_apcAllow, 2u));
  YW_CHECK(YW_ERR_MODEL_HOST_DENY ==
           yw_plat_http_check_url("https://huggingface.co\\evil.example/x", s_apcAllow, 2u));

  /* P1-2 HTTP Header 值 CRLF 注入校验 */
  YW_CHECK(DM_SUCCESS == yw_plat_http_check_header_val("sk-test-token-123"));
  YW_CHECK(DM_INVALID == yw_plat_http_check_header_val("bad\r\nX-Inject: 1"));
  YW_CHECK(DM_INVALID == yw_plat_http_check_header_val("bad\nval"));
  YW_CHECK(DM_INVALID == yw_plat_http_check_header_val("bad\x7fval"));

#if !defined(_WIN32)
  /* P1-8 相对路径文件校验须校验当前目录 "." 安全 */
  {
    char acOldCwd[512] = {0};
    if ((NULL != getcwd(acOldCwd, sizeof(acOldCwd))) && (0 == chdir(acDir)))
    {
      YW_CHECK(DM_SUCCESS == yw_plat_check_file_safe("sample.bin", &stId));
      YW_CHECK(0 == chdir(acOldCwd));
    }
  }
#endif

  (void)dm_fs_rm_rf(acDir);
  return;
}

static void yw__test_plat_rand_and_proc(void)
{
  char acTok1[YW_PLAT_TOKEN_HEX_BUF] = {0};
  char acTok2[YW_PLAT_TOKEN_HEX_BUF] = {0};
  size_t uI = 0u;
  int iAllZero = 1;

  YW_CHECK(DM_SUCCESS == yw_plat_rand_token_hex(acTok1, sizeof(acTok1)));
  YW_CHECK(DM_SUCCESS == yw_plat_rand_token_hex(acTok2, sizeof(acTok2)));
  YW_CHECK((64u == strlen(acTok1)) && (64u == strlen(acTok2)));
  YW_CHECK(0 != strcmp(acTok1, acTok2));
  for (uI = 0u; uI < 64u; uI++)
  {
    if ('0' != acTok1[uI])
    {
      iAllZero = 0;
    }
  }
  YW_CHECK(0 == iAllZero);
  yw_plat_secure_zero(acTok1, sizeof(acTok1));
  YW_CHECK(('\0' == acTok1[0]) && ('\0' == acTok1[63]));

#if defined(_WIN32)
  /* TC-L1-09: Windows HKCU\...\Run\YiweiTools 开机自启写入、查询、幂等删除与现场还原 */
  {
    static const wchar_t s_awRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    static const wchar_t s_awValName[] = L"YiweiTools";
    HKEY hKey = NULL;
    BOOL bHadOrig = FALSE;
    DWORD dwOrigType = REG_SZ;
    BYTE au8OrigData[2048];
    DWORD dwOrigBytes = (DWORD)sizeof(au8OrigData);
    wchar_t awRead[1030];
    DWORD dwType = 0u;
    DWORD dwBytes = 0u;
    LONG lRc = ERROR_SUCCESS;

    memset(au8OrigData, 0, sizeof(au8OrigData));
    if (ERROR_SUCCESS == RegOpenKeyExW(HKEY_CURRENT_USER, s_awRunKey, 0u, KEY_QUERY_VALUE, &hKey))
    {
      if (ERROR_SUCCESS ==
          RegQueryValueExW(hKey, s_awValName, NULL, &dwOrigType, au8OrigData, &dwOrigBytes))
      {
        bHadOrig = TRUE;
      }
      (void)RegCloseKey(hKey);
      hKey = NULL;
    }

    /* 1) 含空格绝对路径写入与引号包裹校验（0 UAC） */
    YW_CHECK(DM_SUCCESS ==
             yw_plat_proc_set_tools_autostart(DM_TRUE,
                                              "C:\\Program Files\\Yiwei Test\\yiwei_tools.exe"));
    lRc = RegOpenKeyExW(HKEY_CURRENT_USER, s_awRunKey, 0u, KEY_QUERY_VALUE, &hKey);
    YW_CHECK(ERROR_SUCCESS == lRc);
    if (ERROR_SUCCESS == lRc)
    {
      memset(awRead, 0, sizeof(awRead));
      dwBytes = (DWORD)sizeof(awRead);
      lRc = RegQueryValueExW(hKey, s_awValName, NULL, &dwType, (BYTE *)awRead, &dwBytes);
      YW_CHECK((ERROR_SUCCESS == lRc) && (REG_SZ == dwType));
      YW_CHECK(0 == wcscmp(awRead, L"\"C:\\Program Files\\Yiwei Test\\yiwei_tools.exe\""));
      (void)RegCloseKey(hKey);
      hKey = NULL;
    }

    /* 2) NULL 路径默认取当前可执行文件路径并加双引号 */
    YW_CHECK(DM_SUCCESS == yw_plat_proc_set_tools_autostart(DM_TRUE, NULL));
    if (ERROR_SUCCESS == RegOpenKeyExW(HKEY_CURRENT_USER, s_awRunKey, 0u, KEY_QUERY_VALUE, &hKey))
    {
      size_t uWLen = 0u;
      memset(awRead, 0, sizeof(awRead));
      dwBytes = (DWORD)sizeof(awRead);
      lRc = RegQueryValueExW(hKey, s_awValName, NULL, &dwType, (BYTE *)awRead, &dwBytes);
      uWLen = wcslen(awRead);
      YW_CHECK((ERROR_SUCCESS == lRc) && (REG_SZ == dwType) && (uWLen >= 4u) &&
               (L'"' == awRead[0]) && (L'"' == awRead[uWLen - 1u]));
      (void)RegCloseKey(hKey);
      hKey = NULL;
    }

    /* 3) 拒绝非法引号/控制字符注入 */
    YW_CHECK(DM_INVALID == yw_plat_proc_set_tools_autostart(DM_TRUE, "C:\\bad\"path.exe"));

    /* 4) 首次关闭删除值 + 二次关闭遇 ERROR_FILE_NOT_FOUND 幂等返 DM_SUCCESS */
    YW_CHECK(DM_SUCCESS == yw_plat_proc_set_tools_autostart(DM_FALSE, NULL));
    if (ERROR_SUCCESS == RegOpenKeyExW(HKEY_CURRENT_USER, s_awRunKey, 0u, KEY_QUERY_VALUE, &hKey))
    {
      dwBytes = (DWORD)sizeof(awRead);
      lRc = RegQueryValueExW(hKey, s_awValName, NULL, &dwType, (BYTE *)awRead, &dwBytes);
      YW_CHECK(ERROR_FILE_NOT_FOUND == lRc);
      (void)RegCloseKey(hKey);
      hKey = NULL;
    }
    YW_CHECK(DM_SUCCESS == yw_plat_proc_set_tools_autostart(DM_FALSE, NULL));

    /* 5) 严格还原测试前原始注册表状态，零残留 */
    if (TRUE == bHadOrig)
    {
      if (ERROR_SUCCESS == RegCreateKeyExW(HKEY_CURRENT_USER, s_awRunKey, 0u, NULL, 0u,
                                           KEY_SET_VALUE, NULL, &hKey, NULL))
      {
        (void)RegSetValueExW(hKey, s_awValName, 0u, dwOrigType, au8OrigData, dwOrigBytes);
        (void)RegCloseKey(hKey);
      }
    }
  }
#endif
  return;
}

static void yw__test_cfg_and_hotkey(void)
{
  char acDir[512] = {0};
  char acCfgPath[576] = {0};
  yw_hotkey_st stHk;
  yw_hotkey_st stDec;
  uint8 au8Blob[12];
  yw_cfg_st stCfg;
  yw_cfg_st stLoaded;

  /* 1) 热键非法拦截：单 Shift / 单 CapsLock / 单可打印键 */
  memset(&stHk, 0, sizeof(stHk));
  stHk.u8Kind = (uint8)YW_HK_SINGLE_MOD;
  stHk.u8AllowDoubleTap = 1u;
  stHk.u16HoldMinMs = 250u;
  stHk.u16DoubleTapMs = 350u;
  stHk.u16Keycode = YW_KEY_LSHIFT;
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(&stHk));

  stHk.u16Keycode = YW_KEY_RSHIFT;
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(&stHk));

  stHk.u16Keycode = YW_KEY_CAPSLOCK;
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(&stHk));

  stHk.u16Keycode = (uint16)'a';
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(&stHk));

  /* 合法单修饰键 Right Option/Alt + 12B 编解码往返 */
  stHk.u16Keycode = YW_KEY_RALT;
  YW_CHECK(DM_SUCCESS == yw_hotkey_validate(&stHk));
  YW_CHECK(DM_SUCCESS == yw_hotkey_encode(&stHk, au8Blob));
  YW_CHECK(DM_SUCCESS == yw_hotkey_decode(au8Blob, &stDec));
  YW_CHECK(0 == memcmp(&stHk, &stDec, sizeof(stHk)));

  /* 合法 F8 与 Ctrl+Alt+Space */
  stHk.u8Kind = (uint8)YW_HK_FKEY;
  stHk.u16Keycode = YW_KEY_F1 + 7u; /* F8 */
  YW_CHECK(DM_SUCCESS == yw_hotkey_validate(&stHk));

  stHk.u8Kind = (uint8)YW_HK_COMBO;
  stHk.u16Keycode = YW_KEY_SPACE;
  stHk.u32ModMask = YW_MOD_CTRL | YW_MOD_ALT;
  YW_CHECK(DM_SUCCESS == yw_hotkey_validate(&stHk));

  /* 2) 配置校验与原子落盘 0600 + 损坏回落 */
  yw__make_tmp_dir("cfg", acDir, sizeof(acDir));
  (void)snprintf(acCfgPath, sizeof(acCfgPath), "%s/config.json", acDir);

  yw_cfg_init_defaults(&stCfg, "/tmp/yw_models");
  stCfg.u16IdleUnloadMin = 10u;
  stCfg.stVoiceHotkey = stHk;
  YW_CHECK(DM_SUCCESS == yw_cfg_save(acCfgPath, &stCfg));

#if !defined(_WIN32)
  {
    struct stat stS;
    memset(&stS, 0, sizeof(stS));
    YW_CHECK(0 == lstat(acCfgPath, &stS));
    YW_CHECK(0600u == ((unsigned int)stS.st_mode & 0777u));
  }
#endif

  YW_CHECK(DM_SUCCESS == yw_cfg_load(acCfgPath, "/tmp/fallback", &stLoaded));
  YW_CHECK((10u == stLoaded.u16IdleUnloadMin) && (YW_HK_COMBO == stLoaded.stVoiceHotkey.u8Kind));

  yw_cfg_wipe(&stLoaded);
  YW_CHECK('\0' == stLoaded.acModelDir[0]);
  yw_cfg_wipe(&stCfg);

  /* 损坏 JSON 回落默认值 */
  YW_CHECK(DM_OK == dm_fs_write_atomic(acCfgPath, "{corrupt json", 13u, 0600));
  YW_CHECK(DM_SUCCESS == yw_cfg_load(acCfgPath, "/tmp/fallback", &stLoaded));
  YW_CHECK((5u == stLoaded.u16IdleUnloadMin) && (YW_VOICE_LANG_AUTO == stLoaded.u8VoiceLang));

  /* 3) P2 默认值核验 */
  YW_CHECK((DM_FALSE == stLoaded.bShareEnabled) && (DM_TRUE == stLoaded.bShareKmEnabled) &&
           (DM_TRUE == stLoaded.bShareTakeBack) && (DM_TRUE == stLoaded.bShareEdgeGuard) &&
           ('\0' == stLoaded.acShareRecvDir[0]) &&
           (YW_CFG_SHARE_PORT_DEFAULT == stLoaded.u16SharePort) &&
           (DM_TRUE == stLoaded.bCapEnabled) &&
           (0 == strcmp(stLoaded.acCapHotkey, YW_CFG_CAP_HOTKEY_DEFAULT)) &&
           ('\0' == stLoaded.acCapSaveDir[0]) && (DM_FALSE == stLoaded.bSysCapsNoDelay) &&
           (DM_FALSE == stLoaded.bSysAutostart));

  /* 4) P2 全字段读写往返 + 0600 权限校验 */
  yw_cfg_init_defaults(&stCfg, "/tmp/yw_models");
  stCfg.bShareEnabled = DM_TRUE;
  stCfg.bShareKmEnabled = DM_FALSE;
  stCfg.bShareTakeBack = DM_FALSE;
  stCfg.bShareEdgeGuard = DM_FALSE;
  (void)snprintf(stCfg.acShareRecvDir, sizeof(stCfg.acShareRecvDir), "%s",
                 "/Users/demo/Downloads/Yiwei");
  stCfg.u16SharePort = 47999u;
  stCfg.bCapEnabled = DM_FALSE;
  (void)snprintf(stCfg.acCapHotkey, sizeof(stCfg.acCapHotkey), "%s", "cmd+shift+4");
  (void)snprintf(stCfg.acCapSaveDir, sizeof(stCfg.acCapSaveDir), "%s",
                 "/Users/demo/Desktop/a..b/Shots");
  stCfg.bSysCapsNoDelay = DM_TRUE;
  stCfg.bSysAutostart = DM_TRUE;
  YW_CHECK(DM_SUCCESS == yw_cfg_save(acCfgPath, &stCfg));

#if !defined(_WIN32)
  {
    struct stat stS2;
    memset(&stS2, 0, sizeof(stS2));
    YW_CHECK(0 == lstat(acCfgPath, &stS2));
    YW_CHECK(0600u == ((unsigned int)stS2.st_mode & 0777u));
  }
#endif

  YW_CHECK(DM_SUCCESS == yw_cfg_load(acCfgPath, "/tmp/fallback", &stLoaded));
  YW_CHECK((DM_TRUE == stLoaded.bShareEnabled) && (DM_FALSE == stLoaded.bShareKmEnabled) &&
           (DM_FALSE == stLoaded.bShareTakeBack) && (DM_FALSE == stLoaded.bShareEdgeGuard) &&
           (0 == strcmp(stLoaded.acShareRecvDir, "/Users/demo/Downloads/Yiwei")) &&
           (47999u == stLoaded.u16SharePort) && (DM_FALSE == stLoaded.bCapEnabled) &&
           (0 == strcmp(stLoaded.acCapHotkey, "cmd+shift+4")) &&
           (0 == strcmp(stLoaded.acCapSaveDir, "/Users/demo/Desktop/a..b/Shots")) &&
           (DM_TRUE == stLoaded.bSysCapsNoDelay) && (DM_TRUE == stLoaded.bSysAutostart));

  /* 5) 旧 P1 config.json（含废弃 polish_mode / cloud_* / local_model）向后容错静默忽略 */
  {
    static const char s_acP1LegacyJson[] = "{\n"
                                           "  \"version\": 3,\n"
                                           "  \"init_lang\": 2,\n"
                                           "  \"polish_mode\": 2,\n"
                                           "  \"idle_unload_min\": 15,\n"
                                           "  \"voice_enabled\": false,\n"
                                           "  \"cloud_enabled\": true,\n"
                                           "  \"cloud_base_url\": \"http://legacy.invalid/v1\",\n"
                                           "  \"cloud_key\": \"sk-legacy\",\n"
                                           "  \"model_dir\": \"/tmp/p1_models\",\n"
                                           "  \"local_model\": \"qwen3-1.7b-q4\"\n"
                                           "}\n";
    YW_CHECK(DM_OK ==
             dm_fs_write_atomic(acCfgPath, s_acP1LegacyJson, sizeof(s_acP1LegacyJson) - 1u, 0600));
    YW_CHECK(DM_SUCCESS == yw_cfg_load(acCfgPath, "/tmp/fallback", &stLoaded));
    YW_CHECK((3u == stLoaded.u32Version) && (2u == stLoaded.u8InitLang) &&
             (15u == stLoaded.u16IdleUnloadMin) && (DM_FALSE == stLoaded.bVoiceEnabled) &&
             (0 == strcmp(stLoaded.acModelDir, "/tmp/p1_models")));
    YW_CHECK((DM_FALSE == stLoaded.bShareEnabled) && (DM_TRUE == stLoaded.bShareKmEnabled) &&
             (DM_TRUE == stLoaded.bShareTakeBack) && (DM_TRUE == stLoaded.bShareEdgeGuard) &&
             ('\0' == stLoaded.acShareRecvDir[0]) &&
             (YW_CFG_SHARE_PORT_DEFAULT == stLoaded.u16SharePort) &&
             (DM_TRUE == stLoaded.bCapEnabled) &&
             (0 == strcmp(stLoaded.acCapHotkey, YW_CFG_CAP_HOTKEY_DEFAULT)) &&
             ('\0' == stLoaded.acCapSaveDir[0]) && (DM_FALSE == stLoaded.bSysCapsNoDelay) &&
             (DM_FALSE == stLoaded.bSysAutostart));
  }

  /* 6) P2 非法字段校验：越界端口 / 路径穿越与控制字符 / 非法热键 / JSON 溢出端口 */
  yw_cfg_init_defaults(&stCfg, "/tmp/yw_models");
  stCfg.u16SharePort = 0u;
  YW_CHECK(DM_RANGE == yw_cfg_validate(&stCfg));
  stCfg.u16SharePort = 1023u;
  YW_CHECK(DM_RANGE == yw_cfg_validate(&stCfg));
  stCfg.u16SharePort = 1024u;
  YW_CHECK(DM_SUCCESS == yw_cfg_validate(&stCfg));
  stCfg.u16SharePort = 65535u;
  YW_CHECK(DM_SUCCESS == yw_cfg_validate(&stCfg));
  stCfg.u16SharePort = YW_CFG_SHARE_PORT_DEFAULT;

  (void)snprintf(stCfg.acShareRecvDir, sizeof(stCfg.acShareRecvDir), "%s", "/tmp/../etc");
  YW_CHECK(DM_INVALID == yw_cfg_validate(&stCfg));
  (void)snprintf(stCfg.acShareRecvDir, sizeof(stCfg.acShareRecvDir), "%s", "foo\\..\\bar");
  YW_CHECK(DM_INVALID == yw_cfg_validate(&stCfg));
  (void)snprintf(stCfg.acShareRecvDir, sizeof(stCfg.acShareRecvDir), "%s", "/tmp/bad\npath");
  YW_CHECK(DM_INVALID == yw_cfg_validate(&stCfg));
  (void)snprintf(stCfg.acShareRecvDir, sizeof(stCfg.acShareRecvDir), "%s", "   ");
  YW_CHECK(DM_INVALID == yw_cfg_validate(&stCfg));
  stCfg.acShareRecvDir[0] = '\0';

  (void)snprintf(stCfg.acCapSaveDir, sizeof(stCfg.acCapSaveDir), "%s", "../escape");
  YW_CHECK(DM_INVALID == yw_cfg_validate(&stCfg));
  stCfg.acCapSaveDir[0] = '\0';

  stCfg.acCapHotkey[0] = '\0';
  YW_CHECK(DM_INVALID == yw_cfg_validate(&stCfg));
  (void)snprintf(stCfg.acCapHotkey, sizeof(stCfg.acCapHotkey), "%s", "a");
  YW_CHECK(DM_INVALID == yw_cfg_validate(&stCfg));
  (void)snprintf(stCfg.acCapHotkey, sizeof(stCfg.acCapHotkey), "%s", "shift+a");
  YW_CHECK(DM_INVALID == yw_cfg_validate(&stCfg));
  (void)snprintf(stCfg.acCapHotkey, sizeof(stCfg.acCapHotkey), "%s", "ctrl+esc");
  YW_CHECK(DM_INVALID == yw_cfg_validate(&stCfg));
  (void)snprintf(stCfg.acCapHotkey, sizeof(stCfg.acCapHotkey), "%s", "ctrl+");
  YW_CHECK(DM_INVALID == yw_cfg_validate(&stCfg));
  (void)snprintf(stCfg.acCapHotkey, sizeof(stCfg.acCapHotkey), "%s", "ctrl+a\r\n");
  YW_CHECK(DM_INVALID == yw_cfg_validate(&stCfg));
  (void)snprintf(stCfg.acCapHotkey, sizeof(stCfg.acCapHotkey), "%s", "ctrl+alt");
  YW_CHECK(DM_INVALID == yw_cfg_validate(&stCfg));
  (void)snprintf(stCfg.acCapHotkey, sizeof(stCfg.acCapHotkey), "%s", "CTRL+ALT+F2");
  YW_CHECK(DM_SUCCESS == yw_cfg_validate(&stCfg));

  {
    static const char s_acBadPortJson[] = "{\"share_port\": 70000, \"share_enabled\": true}";
    YW_CHECK(DM_OK ==
             dm_fs_write_atomic(acCfgPath, s_acBadPortJson, sizeof(s_acBadPortJson) - 1u, 0600));
    YW_CHECK(DM_SUCCESS == yw_cfg_load(acCfgPath, "/tmp/fallback", &stLoaded));
    YW_CHECK((DM_FALSE == stLoaded.bShareEnabled) &&
             (YW_CFG_SHARE_PORT_DEFAULT == stLoaded.u16SharePort));
  }

  yw_cfg_wipe(&stLoaded);
  yw_cfg_wipe(&stCfg);

  (void)dm_fs_rm_rf(acDir);
  return;
}

static void yw__test_dict_meta(void)
{
  char acDir[512] = {0};
  char acPath[576] = {0};
  yw_dict_meta_st stMeta;
  yw_dict_meta_st stLoaded;

  yw__make_tmp_dir("dict", acDir, sizeof(acDir));
  (void)snprintf(acPath, sizeof(acPath), "%s/dict_meta.json", acDir);

  yw_dict_meta_init_default(&stMeta);
  stMeta.eKind = YW_DICT_LARGE;
  stMeta.u32VocabApprox = 320000u;
  stMeta.u64DeployedAt = 1796572800u;
  (void)snprintf(stMeta.acFingerprint, sizeof(stMeta.acFingerprint), "%s", "deadbeef01234567");
  YW_CHECK(DM_SUCCESS == yw_dict_meta_save(acPath, &stMeta));

  YW_CHECK(DM_SUCCESS == yw_dict_meta_load(acPath, &stLoaded));
  YW_CHECK((YW_DICT_LARGE == stLoaded.eKind) && (320000u == stLoaded.u32VocabApprox) &&
           (1796572800u == stLoaded.u64DeployedAt) &&
           (0 == strcmp(stLoaded.acUserDict, "pinyin_simp")) &&
           (0 == strcmp(stLoaded.acFingerprint, "deadbeef01234567")));

  /* 损坏 JSON 安全回落 YW_DICT_COMPACT */
  YW_CHECK(DM_OK == dm_fs_write_atomic(acPath, "not-json", 8u, 0644));
  YW_CHECK(DM_SUCCESS == yw_dict_meta_load(acPath, &stLoaded));
  YW_CHECK((YW_DICT_COMPACT == stLoaded.eKind) &&
           (YW_DICT_COMPACT_VOCAB_DEFAULT == stLoaded.u32VocabApprox));

  (void)dm_fs_rm_rf(acDir);
  return;
}

static void yw__test_ime_state(void)
{
  yw_ime_state_t *pstSt = NULL;
  yw_mod_ev_st stEv;
  yw_mod_res_st stRes;
  uint64 u64Seq = 0u;

  YW_CHECK(DM_SUCCESS == yw_ime_state_create(YW_LANG_ZH, &pstSt));
  YW_CHECK(NULL != pstSt);
  if (NULL == pstSt)
  {
    return;
  }

  /* 1) 单击 Shift <500ms 且有预编辑串 -> 切 EN + commit_raw + 胶囊 + seq++ */
  memset(&stEv, 0, sizeof(stEv));
  stEv.u64SessionID = 10u;
  stEv.eKey = YW_MODK_LSHIFT;
  stEv.eAct = YW_MODA_DOWN;
  stEv.u64MonoMs = 1000u;
  stEv.bHasPreedit = DM_TRUE;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  YW_CHECK(DM_FALSE == stRes.bLangChanged);

  stEv.eAct = YW_MODA_UP;
  stEv.u64MonoMs = 1200u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  YW_CHECK((DM_TRUE == stRes.bLangChanged) && (YW_LANG_EN == stRes.eNewLang) &&
           (DM_TRUE == stRes.bShowCapsule) && (DM_TRUE == stRes.bCommitRawCode) &&
           (2u == stRes.u64StateSeq));

  /* 2) Shift >=500ms 不切换 */
  stEv.eAct = YW_MODA_DOWN;
  stEv.u64MonoMs = 2000u;
  stEv.bHasPreedit = DM_FALSE;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  stEv.eAct = YW_MODA_UP;
  stEv.u64MonoMs = 2500u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  YW_CHECK((DM_FALSE == stRes.bLangChanged) && (YW_LANG_EN == stRes.eNewLang));

  /* 3) 期间按下普通键脏化 Shift -> 松开不切换 */
  stEv.eAct = YW_MODA_DOWN;
  stEv.u64MonoMs = 3000u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  yw_ime_state_on_any_key(pstSt, YW_MOD_SHIFT);
  stEv.eAct = YW_MODA_UP;
  stEv.u64MonoMs = 3100u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  YW_CHECK(DM_FALSE == stRes.bLangChanged);

  /* 4) 期间鼠标点击打断 Shift -> 松开不切换 */
  stEv.eAct = YW_MODA_DOWN;
  stEv.u64MonoMs = 4000u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  stEv.eKey = YW_MODK_MOUSE_DOWN;
  stEv.eAct = YW_MODA_DOWN;
  stEv.u64MonoMs = 4050u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  stEv.eKey = YW_MODK_LSHIFT;
  stEv.eAct = YW_MODA_UP;
  stEv.u64MonoMs = 4100u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  YW_CHECK(DM_FALSE == stRes.bLangChanged);

  /* 5) CapsLock 在 ZH + 预编辑态 -> 先上屏原始拼音，语言保持 ZH */
  YW_CHECK(DM_SUCCESS == yw_ime_state_set_lang(pstSt, YW_LANG_ZH, &u64Seq));
  YW_CHECK(3u == u64Seq);
  stEv.eKey = YW_MODK_CAPSLOCK;
  stEv.eAct = YW_MODA_DOWN;
  stEv.bHasPreedit = DM_TRUE;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  YW_CHECK((DM_FALSE == stRes.bLangChanged) && (DM_TRUE == stRes.bCommitRawCode));

  /* P2-3: 左右 Shift 重叠按下必须撤防不误切 + 非法 eAct 全键返回 DM_INVALID */
  stEv.bHasPreedit = DM_FALSE;
  stEv.eKey = YW_MODK_LSHIFT;
  stEv.eAct = YW_MODA_DOWN;
  stEv.u64MonoMs = 5000u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  stEv.eKey = YW_MODK_RSHIFT;
  stEv.eAct = YW_MODA_DOWN;
  stEv.u64MonoMs = 5050u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  stEv.eKey = YW_MODK_LSHIFT;
  stEv.eAct = YW_MODA_UP;
  stEv.u64MonoMs = 5100u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  YW_CHECK(DM_FALSE == stRes.bLangChanged);
  stEv.eKey = YW_MODK_RSHIFT;
  stEv.eAct = YW_MODA_UP;
  stEv.u64MonoMs = 5150u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  YW_CHECK((DM_FALSE == stRes.bLangChanged) && (YW_LANG_ZH == yw_ime_state_lang_get(pstSt, NULL)));

  stEv.eKey = YW_MODK_CAPSLOCK;
  stEv.eAct = (yw_mod_act_et)99;
  YW_CHECK(DM_INVALID == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  stEv.eKey = YW_MODK_LSHIFT;
  stEv.eAct = (yw_mod_act_et)99;
  YW_CHECK(DM_INVALID == yw_ime_state_on_mod(pstSt, &stEv, &stRes));

  /* 6) 组合键清预编辑 & 密码框安全输入拒绝 */
  YW_CHECK(DM_TRUE == yw_ime_state_combo_clears_preedit(YW_MOD_META, DM_TRUE));
  YW_CHECK(DM_FALSE == yw_ime_state_combo_clears_preedit(YW_MOD_SHIFT, DM_TRUE));
  YW_CHECK(DM_SUCCESS == yw_ime_state_set_focus(pstSt, 10u, DM_TRUE));
  YW_CHECK(DM_TRUE == yw_ime_state_is_secure(pstSt, 10u));
  YW_CHECK(YW_ERR_SECURE_FIELD == yw_ime_state_check_input_allowed(pstSt, 10u, DM_FALSE));
  YW_CHECK(YW_ERR_SECURE_FIELD == yw_ime_state_check_input_allowed(pstSt, 99u, DM_TRUE));
  YW_CHECK(DM_SUCCESS == yw_ime_state_check_input_allowed(pstSt, 99u, DM_FALSE));

  yw_ime_state_destroy(pstSt);
  return;
}

static void yw__test_ime_state_tc108_05(void)
{
  yw_ime_state_t *pstSt = NULL;
  yw_mod_ev_st stEv;
  yw_mod_res_st stRes;
  uint64 u64Seq = 0u;

  YW_CHECK(DM_SUCCESS == yw_ime_state_create(YW_LANG_ZH, &pstSt));
  YW_CHECK(NULL != pstSt);
  if (NULL == pstSt)
  {
    return;
  }

  /* 1) YW_MODA_TAP 原子切中英（不依赖前序 DOWN，不受 on_any_key 影响，清 bShiftArmed） */
  memset(&stEv, 0, sizeof(stEv));
  stEv.u64SessionID = 10u;
  stEv.eKey = YW_MODK_LSHIFT;
  stEv.eAct = YW_MODA_DOWN;
  stEv.u64MonoMs = 100u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  yw_ime_state_on_any_key(pstSt, 0u);

  stEv.eAct = YW_MODA_TAP;
  stEv.u64MonoMs = 120u;
  stEv.bHasPreedit = DM_TRUE;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  YW_CHECK((DM_TRUE == stRes.bLangChanged) && (YW_LANG_EN == stRes.eNewLang) &&
           (DM_TRUE == stRes.bShowCapsule) && (DM_TRUE == stRes.bCommitRawCode) &&
           (2u == stRes.u64StateSeq));

  /* 武装态下 RSHIFT + YW_MODA_TAP 原子翻回 ZH 并清 bShiftArmed，后续滞留 UP 不二次翻转 */
  stEv.eKey = YW_MODK_LSHIFT;
  stEv.eAct = YW_MODA_DOWN;
  stEv.u64MonoMs = 200u;
  stEv.bHasPreedit = DM_FALSE;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));

  stEv.eKey = YW_MODK_RSHIFT;
  stEv.eAct = YW_MODA_TAP;
  stEv.u64MonoMs = 220u;
  stEv.bHasPreedit = DM_TRUE;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  YW_CHECK((DM_TRUE == stRes.bLangChanged) && (YW_LANG_ZH == stRes.eNewLang) &&
           (DM_TRUE == stRes.bShowCapsule) && (DM_FALSE == stRes.bCommitRawCode) &&
           (3u == stRes.u64StateSeq));

  stEv.eKey = YW_MODK_LSHIFT;
  stEv.eAct = YW_MODA_UP;
  stEv.u64MonoMs = 240u;
  stEv.bHasPreedit = DM_FALSE;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  YW_CHECK((DM_FALSE == stRes.bLangChanged) && (YW_LANG_ZH == stRes.eNewLang));

  /* 2) CAPSLOCK + YW_MODA_TAP / MOUSE_DOWN + YW_MODA_TAP 必须返回 DM_INVALID 且不破坏状态 */
  stEv.eKey = YW_MODK_LSHIFT;
  stEv.eAct = YW_MODA_DOWN;
  stEv.u64MonoMs = 1000u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));

  stEv.eKey = YW_MODK_CAPSLOCK;
  stEv.eAct = YW_MODA_TAP;
  stEv.u64MonoMs = 1020u;
  YW_CHECK(DM_INVALID == yw_ime_state_on_mod(pstSt, &stEv, &stRes));

  stEv.eKey = YW_MODK_MOUSE_DOWN;
  stEv.eAct = YW_MODA_TAP;
  stEv.u64MonoMs = 1030u;
  YW_CHECK(DM_INVALID == yw_ime_state_on_mod(pstSt, &stEv, &stRes));

  stEv.eKey = YW_MODK_LSHIFT;
  stEv.eAct = YW_MODA_UP;
  stEv.u64MonoMs = 1100u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  YW_CHECK((DM_TRUE == stRes.bLangChanged) && (YW_LANG_EN == stRes.eNewLang) &&
           (4u == stRes.u64StateSeq));
  YW_CHECK(DM_SUCCESS == yw_ime_state_set_lang(pstSt, YW_LANG_ZH, &u64Seq));
  YW_CHECK(5u == u64Seq);

  /* 3) 同侧短时连发 DOWN 保原起点不撤防 + 长按 >500ms 含连发不误切 + 丢 UP (>2000ms / 回拨) 自愈重武装 */
  stEv.eKey = YW_MODK_LSHIFT;
  stEv.eAct = YW_MODA_DOWN;
  stEv.u64MonoMs = 2000u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  stEv.u64MonoMs = 2150u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  stEv.eAct = YW_MODA_UP;
  stEv.u64MonoMs = 2300u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  YW_CHECK((DM_TRUE == stRes.bLangChanged) && (YW_LANG_EN == stRes.eNewLang) &&
           (6u == stRes.u64StateSeq));

  /* P2-1: LSHIFT DOWN@1000 -> repeat DOWN@1510 -> UP@1600 绝不重置起点，必须返 bLangChanged == DM_FALSE */
  stEv.u64SessionID = 10u;
  stEv.eKey = YW_MODK_LSHIFT;
  stEv.eAct = YW_MODA_DOWN;
  stEv.u64MonoMs = 1000u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  stEv.u64MonoMs = 1510u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  stEv.eAct = YW_MODA_UP;
  stEv.u64MonoMs = 1600u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  YW_CHECK((DM_FALSE == stRes.bLangChanged) && (YW_LANG_EN == stRes.eNewLang));

  /* P2-1: LSHIFT DOWN@1000 -> lost UP -> LSHIFT DOWN@3500 (>2000ms) -> UP@3600 自愈重武装，返 bLangChanged == DM_TRUE */
  stEv.u64SessionID = 10u;
  stEv.eKey = YW_MODK_LSHIFT;
  stEv.eAct = YW_MODA_DOWN;
  stEv.u64MonoMs = 1000u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  stEv.u64SessionID = 20u;
  stEv.u64MonoMs = 3500u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  stEv.eAct = YW_MODA_UP;
  stEv.u64MonoMs = 3600u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  YW_CHECK((DM_TRUE == stRes.bLangChanged) && (YW_LANG_ZH == stRes.eNewLang) &&
           (7u == stRes.u64StateSeq));

  /* 同侧丢 UP 且时钟回拨时 DOWN 自愈重武装 */
  stEv.u64SessionID = 20u;
  stEv.eKey = YW_MODK_RSHIFT;
  stEv.eAct = YW_MODA_DOWN;
  stEv.u64MonoMs = 8000u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  stEv.u64SessionID = 21u;
  stEv.u64MonoMs = 1000u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  stEv.eAct = YW_MODA_UP;
  stEv.u64MonoMs = 1120u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  YW_CHECK((DM_TRUE == stRes.bLangChanged) && (YW_LANG_EN == stRes.eNewLang) &&
           (8u == stRes.u64StateSeq));

  /* 4) 左右 Shift 重叠按下仍撤防不误切（无论间隔短或长） */
  stEv.u64SessionID = 21u;
  stEv.eKey = YW_MODK_LSHIFT;
  stEv.eAct = YW_MODA_DOWN;
  stEv.u64MonoMs = 5000u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  stEv.eKey = YW_MODK_RSHIFT;
  stEv.eAct = YW_MODA_DOWN;
  stEv.u64MonoMs = 5050u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  stEv.eKey = YW_MODK_LSHIFT;
  stEv.eAct = YW_MODA_UP;
  stEv.u64MonoMs = 5100u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  YW_CHECK(DM_FALSE == stRes.bLangChanged);
  stEv.eKey = YW_MODK_RSHIFT;
  stEv.eAct = YW_MODA_UP;
  stEv.u64MonoMs = 5150u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  YW_CHECK((DM_FALSE == stRes.bLangChanged) && (YW_LANG_EN == yw_ime_state_lang_get(pstSt, NULL)));

  stEv.eKey = YW_MODK_LSHIFT;
  stEv.eAct = YW_MODA_DOWN;
  stEv.u64MonoMs = 6000u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  stEv.eKey = YW_MODK_RSHIFT;
  stEv.eAct = YW_MODA_DOWN;
  stEv.u64MonoMs = 6600u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  stEv.eKey = YW_MODK_RSHIFT;
  stEv.eAct = YW_MODA_UP;
  stEv.u64MonoMs = 6700u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  YW_CHECK((DM_FALSE == stRes.bLangChanged) && (YW_LANG_EN == yw_ime_state_lang_get(pstSt, NULL)));

  /* 5) UP 时钟回拨防无符号下溢，不误切且清武装态 */
  stEv.eKey = YW_MODK_LSHIFT;
  stEv.eAct = YW_MODA_DOWN;
  stEv.u64MonoMs = 9000u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  stEv.eAct = YW_MODA_UP;
  stEv.u64MonoMs = 8900u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  YW_CHECK((DM_FALSE == stRes.bLangChanged) && (YW_LANG_EN == stRes.eNewLang));

  stEv.eAct = YW_MODA_DOWN;
  stEv.u64MonoMs = 9100u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  stEv.eAct = YW_MODA_UP;
  stEv.u64MonoMs = 9200u;
  YW_CHECK(DM_SUCCESS == yw_ime_state_on_mod(pstSt, &stEv, &stRes));
  YW_CHECK((DM_TRUE == stRes.bLangChanged) && (YW_LANG_ZH == stRes.eNewLang) &&
           (9u == stRes.u64StateSeq));

  yw_ime_state_destroy(pstSt);
  return;
}

/* ============================ 自主主循环 + 单实例锁 + IPC 排空 75 ============================ */
static yw_daemon_t *g_pstTestDaemon = NULL;
static int g_iDaemonPingOk = 0;
static dm_timer_st g_stDaemonDialTimer;
static uint8 g_u8DaemonDialTimerInited = 0u;
static uint32 g_u32DaemonDialRetries = 0u;
static int g_iDaemonCliMark = 1;

static void yw__test_daemon_close_dial_timer(void)
{
  if ((0u != g_u8DaemonDialTimerInited) && (!dm_is_closing((dm_handle_st *)&g_stDaemonDialTimer)))
  {
    (void)dm_timer_stop(&g_stDaemonDialTimer);
    dm_close((dm_handle_st *)&g_stDaemonDialTimer, NULL);
    g_u8DaemonDialTimerInited = 0u;
  }
  return;
}

static void yw__test_daemon_on_retry_dial(dm_io dm_timer_st *pstTimer)
{
  (void)pstTimer;
  if (NULL != g_pstTestDaemon)
  {
    (void)dm_link_dial(DM_LINK_PROTO_IPC, yw_daemon_ipc_path(g_pstTestDaemon), 0u,
                       &g_iDaemonCliMark);
  }
  return;
}

static int yw__test_daemon_on_req(dm_in void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  return dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, YW_ERR_OK, "ok", 2u);
}

static void yw__test_daemon_on_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  (void)pvUser;
  if ((YW_ERR_OK == pstResp->i32Status) && (2u == pstResp->u32Len) &&
      (0 == memcmp(pstResp->pu8Data, "ok", 2u)))
  {
    g_iDaemonPingOk = 1;
  }
  yw_daemon_request_drain(g_pstTestDaemon, DM_EXIT_RESTART, YW_DAEMON_DRAIN_DEFAULT_MS);
  return;
}

static void yw__test_daemon_on_conn(dm_in dm_link_conn_ev_et eEv, dm_in dm_conn_id_t u64ConnID,
                                    dm_in int iErr, dm_io void *pvUser)
{
  (void)iErr;
  (void)pvUser;
  if ((DM_LINK_EV_OPEN == eEv) && (NULL != dm_link_conn_user_get(u64ConnID)))
  {
    dm_link_req_opt_st stOpt;
    yw__test_daemon_close_dial_timer();
    memset(&stOpt, 0, sizeof(stOpt));
    stOpt.u64ConnID = u64ConnID;
    stOpt.u16OpID = 0x0901u;
    stOpt.pvData = "hi";
    stOpt.u32Len = 2u;
    stOpt.pfOnResp = yw__test_daemon_on_resp;
    (void)dm_link_request(&stOpt);
  }
  else if (DM_LINK_EV_OPEN_FAIL == eEv)
  {
    if ((NULL != g_pstTestDaemon) && (0u != g_u8DaemonDialTimerInited) &&
        (g_u32DaemonDialRetries < 15u))
    {
      g_u32DaemonDialRetries++;
      (void)dm_timer_start(&g_stDaemonDialTimer, yw__test_daemon_on_retry_dial, 30u, 0u);
    }
    else if (NULL != g_pstTestDaemon)
    {
      yw__test_daemon_close_dial_timer();
      yw_daemon_request_drain(g_pstTestDaemon, 1, 200u);
    }
  }
  return;
}

static void yw__test_daemon_flock_ipc_drain(void)
{
  char acDir[512] = {0};
  char acLock[576] = {0};
  char acIpc[576] = {0};
  char acCfg[576] = {0};
  yw_daemon_opt_st stOpt;
  yw_daemon_t *pstDaemon = NULL;
  dm_flock_t *pstDupLock = NULL;
  int iExit = -1;

  yw__make_tmp_dir("daemon", acDir, sizeof(acDir));
  (void)snprintf(acLock, sizeof(acLock), "%s/yiwei.lock", acDir);
#if defined(_WIN32)
  (void)snprintf(acIpc, sizeof(acIpc), "\\\\.\\pipe\\yiwei_w1a_test_%d", (int)dm_os_getpid());
#else
  (void)snprintf(acIpc, sizeof(acIpc), "%s/yiwei.sock", acDir);
#endif

  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pcDataDir = acDir;
  stOpt.pcLockPath = acLock;
  stOpt.pcIpcPath = acIpc;
  stOpt.bInstallSignals = DM_FALSE;
  stOpt.bUseAppContainerAcl = yw_plat_is_windows();

  YW_CHECK(DM_SUCCESS == yw_daemon_start(&stOpt, &pstDaemon));
  YW_CHECK(NULL != pstDaemon);
  if (NULL == pstDaemon)
  {
    (void)dm_fs_rm_rf(acDir);
    return;
  }

  /* 1) 单实例锁验证：第二个锁句柄必须返回 DM_BUSY */
  YW_CHECK(DM_OK == dm_flock_open(acLock, &pstDupLock));
  YW_CHECK(DM_BUSY == dm_flock_try_lock(pstDupLock, DM_FLOCK_EXCLUSIVE));
  dm_flock_close(pstDupLock);

  /* 2) IPC 联通 + 优雅排空退出码 DM_EXIT_RESTART (75) */
  g_pstTestDaemon = pstDaemon;
  g_iDaemonPingOk = 0;
  g_u32DaemonDialRetries = 0u;
  g_u8DaemonDialTimerInited = 0u;
  if (0 == dm_timer_init(dm_default_loop(), &g_stDaemonDialTimer))
  {
    g_u8DaemonDialTimerInited = 1u;
  }
  dm_link_conn_cb_set(yw__test_daemon_on_conn, NULL);
  YW_CHECK(DM_SUCCESS == dm_link_request_register(0x0901u, yw__test_daemon_on_req, NULL, NULL));
#if defined(_WIN32)
  dm_sleep(25u);
#endif
  YW_CHECK(DM_SUCCESS ==
           dm_link_dial(DM_LINK_PROTO_IPC, yw_daemon_ipc_path(pstDaemon), 0u, &g_iDaemonCliMark));

  iExit = yw_daemon_run(pstDaemon);
  yw__test_daemon_close_dial_timer();
  YW_CHECK(DM_EXIT_RESTART == iExit);
  YW_CHECK(1 == g_iDaemonPingOk);

  yw_daemon_destroy(pstDaemon);
  g_pstTestDaemon = NULL;

  /* 验证排空落盘了 config.json */
  (void)snprintf(acCfg, sizeof(acCfg), "%s/config.json", acDir);
  {
    yw_cfg_st stReload;
    YW_CHECK(DM_SUCCESS == yw_cfg_load(acCfg, acDir, &stReload));
    YW_CHECK(YW_VOICE_LANG_AUTO == stReload.u8VoiceLang);
    yw_cfg_wipe(&stReload);
  }
  (void)dm_fs_rm_rf(acDir);
  return;
}

static void yw__create_qwen3_stub(dm_in const char *pcModelsRoot)
{
  char acQwenDir[576] = {0};
  char acTokDir[608] = {0};
  char acFile[640] = {0};
  static const char *const s_apcFiles[] = {
      "conv_frontend.onnx",
      "encoder.int8.onnx",
      "decoder.int8.onnx",
      "tokenizer/vocab.json",
  };
  size_t uI = 0u;

  (void)snprintf(acQwenDir, sizeof(acQwenDir), "%s/%s", pcModelsRoot, YW_ASR_QWEN3_DIR_NAME);
  (void)snprintf(acTokDir, sizeof(acTokDir), "%s/tokenizer", acQwenDir);
  YW_CHECK(DM_OK == dm_fs_mkdir_p(acTokDir, 0700));
  for (uI = 0u; uI < ARRAY_SIZE(s_apcFiles); uI++)
  {
    (void)snprintf(acFile, sizeof(acFile), "%s/%s", acQwenDir, s_apcFiles[uI]);
    YW_CHECK(DM_OK == dm_fs_write_atomic(acFile, "stub", 4u, 0600));
  }
  return;
}

static void yw__test_daemon_bundled_models_fallback(void)
{
  char acExeDir[512] = {0};
  char acExeModels[544] = {0};
  char acDir1[512] = {0};
  char acDir2[512] = {0};
  char acDataModels2[544] = {0};
  char acLock[544] = {0};
  char acIpc[544] = {0};
  char acCfg[544] = {0};
  dm_fs_st stStat;
  bool_t bCreatedExeModels = DM_FALSE;
  yw_daemon_opt_st stOpt;
  yw_daemon_t *pstDaemon = NULL;
  yw_cfg_st stReload;

  YW_CHECK(DM_SUCCESS == yw_plat_app_bin_dir(acExeDir, sizeof(acExeDir)));
  (void)snprintf(acExeModels, sizeof(acExeModels), "%s/models", acExeDir);

  memset(&stStat, 0, sizeof(stStat));
  if (0 != dm_fs_stat(NULL, &stStat, acExeModels, NULL))
  {
    dm_fs_req_cleanup(&stStat);
    yw__create_qwen3_stub(acExeModels);
    bCreatedExeModels = DM_TRUE;
  }
  else
  {
    dm_fs_req_cleanup(&stStat);
  }

  /* 1) <data_dir>/models 缺失时自动回落 <exe_dir>/models */
  yw__make_tmp_dir("mfb1", acDir1, sizeof(acDir1));
  (void)snprintf(acLock, sizeof(acLock), "%s/yiwei.lock", acDir1);
#if defined(_WIN32)
  (void)snprintf(acIpc, sizeof(acIpc), "\\\\.\\pipe\\yiwei_w1a_mfb1_%d", (int)dm_os_getpid());
#else
  (void)snprintf(acIpc, sizeof(acIpc), "%s/yiwei.sock", acDir1);
#endif
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pcDataDir = acDir1;
  stOpt.pcLockPath = acLock;
  stOpt.pcIpcPath = acIpc;
  stOpt.bInstallSignals = DM_FALSE;
  stOpt.bDisableP2 = DM_TRUE;

  YW_CHECK(DM_SUCCESS == yw_daemon_start(&stOpt, &pstDaemon));
  if (NULL != pstDaemon)
  {
    yw_daemon_request_drain(pstDaemon, 0, 50u);
    YW_CHECK(0 == yw_daemon_run(pstDaemon));
    yw_daemon_destroy(pstDaemon);
    pstDaemon = NULL;
  }
  (void)snprintf(acCfg, sizeof(acCfg), "%s/config.json", acDir1);
  YW_CHECK(DM_SUCCESS == yw_cfg_load(acCfg, acDir1, &stReload));
  YW_CHECK(0 == strcmp(stReload.acModelDir, acExeModels));
  yw_cfg_wipe(&stReload);

  /* 2) <data_dir>/models 已存在合法模型时，<data_dir>/models 保持 100% 优先 */
  yw__make_tmp_dir("mfb2", acDir2, sizeof(acDir2));
  (void)snprintf(acDataModels2, sizeof(acDataModels2), "%s/models", acDir2);
  yw__create_qwen3_stub(acDataModels2);
  (void)snprintf(acLock, sizeof(acLock), "%s/yiwei.lock", acDir2);
#if defined(_WIN32)
  (void)snprintf(acIpc, sizeof(acIpc), "\\\\.\\pipe\\yiwei_w1a_mfb2_%d", (int)dm_os_getpid());
#else
  (void)snprintf(acIpc, sizeof(acIpc), "%s/yiwei.sock", acDir2);
#endif
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pcDataDir = acDir2;
  stOpt.pcLockPath = acLock;
  stOpt.pcIpcPath = acIpc;
  stOpt.bInstallSignals = DM_FALSE;
  stOpt.bDisableP2 = DM_TRUE;

  YW_CHECK(DM_SUCCESS == yw_daemon_start(&stOpt, &pstDaemon));
  if (NULL != pstDaemon)
  {
    yw_daemon_request_drain(pstDaemon, 0, 50u);
    YW_CHECK(0 == yw_daemon_run(pstDaemon));
    yw_daemon_destroy(pstDaemon);
    pstDaemon = NULL;
  }
  (void)snprintf(acCfg, sizeof(acCfg), "%s/config.json", acDir2);
  YW_CHECK(DM_SUCCESS == yw_cfg_load(acCfg, acDir2, &stReload));
  YW_CHECK(0 == strcmp(stReload.acModelDir, acDataModels2));
  yw_cfg_wipe(&stReload);

  if (DM_TRUE == bCreatedExeModels)
  {
    (void)dm_fs_rm_rf(acExeModels);
  }
  (void)dm_fs_rm_rf(acDir1);
  (void)dm_fs_rm_rf(acDir2);
  return;
}

int main(void)
{
  static const int s_aiCheckTags[] = {
      YW_MEM_TAG_IME_STATE,     YW_MEM_TAG_CFG,       YW_MEM_TAG_PLAT,
      YW_MEM_TAG_DAEMON,        YW_MEM_TAG_P2,        DM_MEM_TAG_INFRA_FLOCK,
      DM_MEM_TAG_LINK_CALLBACK, DM_MEM_TAG_LINK_CONN, DM_MEM_TAG_LINK_SESSION,
      DM_MEM_TAG_LINK_FRAME,    DM_MEM_TAG_LINK_TX,   DM_MEM_TAG_LINK_RX,
  };
  size_t uI = 0u;
  uint64 u64Live = 0u;

#if !defined(_WIN32)
  (void)signal(SIGPIPE, SIG_IGN);
#endif
  dm_mem_tag_init();

  yw__test_plat_path_and_http();
  yw__test_plat_rand_and_proc();
  yw__test_cfg_and_hotkey();
  yw__test_dict_meta();
  yw__test_ime_state();
  yw__test_ime_state_tc108_05();
  yw__test_daemon_flock_ipc_drain();
  yw__test_daemon_bundled_models_fallback();

  for (uI = 0u; uI < ARRAY_SIZE(s_aiCheckTags); uI++)
  {
    dm_mem_tag_stat_st stStat;
    memset(&stStat, 0, sizeof(stStat));
    dm_mem_tag_stat(s_aiCheckTags[uI], &stStat);
    u64Live += stStat.u64LiveBlocks;
  }
  if (0u != u64Live)
  {
    dm_mem_dump();
  }
  YW_CHECK(0u == u64Live);
  YW_CHECK(0u == dm_mem_bad_free_count());
  dm_mem_trim();

  (void)fprintf(stderr, "==== w1a core tests: %d passed, %d failed ====\n", g_iPass, g_iFail);
  return (g_iFail > 0) ? 1 : 0;
}
