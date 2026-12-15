/**
 ******************************************************************************
 * @file    test_hotkey.c
 * @brief   W2-A 语音热键契约 (TC-L1-12 / D-15) 与专名保护表 (yw_hotword) 全量单元测试。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "service/yw_cfg.h"
#include "service/yw_hotkey.h"
#include "service/yw_hotword.h"
#include <dm.h>
#include <dm/fs_util.h>
#include <dm/mem.h>

#include <stdio.h>
#include <string.h>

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

static void yw__test_hotkey_valid_and_codec(void)
{
  static const uint16 s_au16SingleMods[] = {
      YW_KEY_LALT, YW_KEY_RALT, YW_KEY_LCTRL, YW_KEY_RCTRL, YW_KEY_LMETA, YW_KEY_RMETA, YW_KEY_FN,
  };
  yw_hotkey_st stHk;
  yw_hotkey_st stDec;
  uint8 au8Blob[YW_HK_BLOB_SIZE];
  uint32 u32I = 0u;

  YW_CHECK(12u == sizeof(yw_hotkey_st));

  yw_hotkey_init_default(&stHk);
  YW_CHECK(DM_SUCCESS == yw_hotkey_validate(&stHk));
  YW_CHECK(YW_KEY_RALT == stHk.u16Keycode);

  /* 全部合法单修饰键（Opt/Alt/Ctrl/Cmd/Fn） */
  for (u32I = 0u; u32I < (uint32)(sizeof(s_au16SingleMods) / sizeof(s_au16SingleMods[0])); u32I++)
  {
    yw_hotkey_init_default(&stHk);
    stHk.u8Kind = (uint8)YW_HK_SINGLE_MOD;
    stHk.u16Keycode = s_au16SingleMods[u32I];
    stHk.u32ModMask = 0u;
    YW_CHECK(DM_SUCCESS == yw_hotkey_validate(&stHk));
    YW_CHECK(DM_SUCCESS == yw_hotkey_encode(&stHk, au8Blob));
    memset(&stDec, 0, sizeof(stDec));
    YW_CHECK(DM_SUCCESS == yw_hotkey_decode(au8Blob, &stDec));
    YW_CHECK(0 == memcmp(&stHk, &stDec, sizeof(stHk)));
  }

  /* 全部合法 F1..F24（含 F13/F18/F20/F24） */
  YW_CHECK(0xE10Du == YW_KEY_F13);
  YW_CHECK(0xE112u == YW_KEY_F18);
  YW_CHECK(0xE114u == YW_KEY_F20);
  YW_CHECK(0xE118u == YW_KEY_F24);
  for (u32I = YW_KEY_F1; u32I <= YW_KEY_F24; u32I++)
  {
    yw_hotkey_init_default(&stHk);
    stHk.u8Kind = (uint8)YW_HK_FKEY;
    stHk.u16Keycode = (uint16)u32I;
    stHk.u32ModMask = 0u;
    stHk.u16HoldMinMs = YW_HK_HOLD_MIN_LOW;
    stHk.u16DoubleTapMs = YW_HK_DTAP_MIN_HIGH;
    YW_CHECK(DM_SUCCESS == yw_hotkey_validate(&stHk));
    YW_CHECK(DM_SUCCESS == yw_hotkey_encode(&stHk, au8Blob));
    memset(&stDec, 0, sizeof(stDec));
    YW_CHECK(DM_SUCCESS == yw_hotkey_decode(au8Blob, &stDec));
    YW_CHECK(0 == memcmp(&stHk, &stDec, sizeof(stHk)));
  }

  /* 扩展功能键组合（F13/F18/F20/F24 + 修饰键）校验与 12B 编解码往返 */
  {
    static const uint16 s_au16ExtFKeys[] = {
        YW_KEY_F13,
        YW_KEY_F18,
        YW_KEY_F20,
        YW_KEY_F24,
    };
    for (u32I = 0u; u32I < (uint32)(sizeof(s_au16ExtFKeys) / sizeof(s_au16ExtFKeys[0])); u32I++)
    {
      yw_hotkey_init_default(&stHk);
      stHk.u8Kind = (uint8)YW_HK_COMBO;
      stHk.u16Keycode = s_au16ExtFKeys[u32I];
      stHk.u32ModMask = YW_MOD_ALT;
      YW_CHECK(DM_SUCCESS == yw_hotkey_validate(&stHk));
      YW_CHECK(DM_SUCCESS == yw_hotkey_encode(&stHk, au8Blob));
      memset(&stDec, 0, sizeof(stDec));
      YW_CHECK(DM_SUCCESS == yw_hotkey_decode(au8Blob, &stDec));
      YW_CHECK(0 == memcmp(&stHk, &stDec, sizeof(stHk)));
    }
  }

  /* 合法组合键与大端字节序逐字节验证（Alt + Space） */
  yw_hotkey_init_default(&stHk);
  stHk.u8Kind = (uint8)YW_HK_COMBO;
  stHk.u8AllowDoubleTap = 0u;
  stHk.u16HoldMinMs = 0x012Cu;   /* 300ms */
  stHk.u16DoubleTapMs = 0x0190u; /* 400ms */
  stHk.u16Keycode = YW_KEY_SPACE;
  stHk.u32ModMask = YW_MOD_ALT | YW_MOD_CTRL;
  YW_CHECK(DM_SUCCESS == yw_hotkey_encode(&stHk, au8Blob));
  YW_CHECK(3u == au8Blob[0]);
  YW_CHECK(0u == au8Blob[1]);
  YW_CHECK(0x01u == au8Blob[2]);
  YW_CHECK(0x2Cu == au8Blob[3]);
  YW_CHECK(0x01u == au8Blob[4]);
  YW_CHECK(0x90u == au8Blob[5]);
  YW_CHECK(0x00u == au8Blob[6]);
  YW_CHECK(0x20u == au8Blob[7]);
  YW_CHECK(0x00u == au8Blob[8]);
  YW_CHECK(0x00u == au8Blob[9]);
  YW_CHECK(0x00u == au8Blob[10]);
  YW_CHECK((YW_MOD_ALT | YW_MOD_CTRL) == au8Blob[11]);
  YW_CHECK(DM_SUCCESS == yw_hotkey_decode(au8Blob, &stDec));
  YW_CHECK(0 == memcmp(&stHk, &stDec, sizeof(stHk)));
  return;
}

static void yw__test_hotkey_hard_rejects(void)
{
  yw_hotkey_st stHk;
  uint8 au8Blob[YW_HK_BLOB_SIZE];

  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(NULL));

  /* 硬拒单独左/右 Shift、单独 CapsLock */
  yw_hotkey_init_default(&stHk);
  stHk.u16Keycode = YW_KEY_LSHIFT;
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(&stHk));
  stHk.u16Keycode = YW_KEY_RSHIFT;
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(&stHk));
  stHk.u16Keycode = YW_KEY_CAPSLOCK;
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(&stHk));

  /* 硬拒单独可打印字符 / Space / Enter / Backspace */
  stHk.u16Keycode = (uint16)'a';
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(&stHk));
  stHk.u16Keycode = YW_KEY_SPACE;
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(&stHk));
  stHk.u16Keycode = YW_KEY_ENTER;
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(&stHk));
  stHk.u16Keycode = YW_KEY_BACKSPACE;
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(&stHk));

  /* 硬拒空组合、修饰键做主键、非法掩码 */
  yw_hotkey_init_default(&stHk);
  stHk.u8Kind = (uint8)YW_HK_COMBO;
  stHk.u16Keycode = YW_KEY_SPACE;
  stHk.u32ModMask = 0u;
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(&stHk));
  stHk.u32ModMask = YW_MOD_ALT;
  stHk.u16Keycode = YW_KEY_LSHIFT;
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(&stHk));
  stHk.u16Keycode = YW_KEY_CAPSLOCK;
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(&stHk));
  stHk.u16Keycode = 0u;
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(&stHk));
  stHk.u16Keycode = YW_KEY_SPACE;
  stHk.u32ModMask = 0x100u;
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(&stHk));

  /* 硬拒越界功能键码（0xE119u > YW_KEY_F24 及 0xE100u < YW_KEY_F1） */
  yw_hotkey_init_default(&stHk);
  stHk.u8Kind = (uint8)YW_HK_FKEY;
  stHk.u32ModMask = 0u;
  stHk.u16Keycode = 0xE119u;
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(&stHk));
  stHk.u16Keycode = 0xE100u;
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(&stHk));
  stHk.u8Kind = (uint8)YW_HK_COMBO;
  stHk.u32ModMask = YW_MOD_ALT;
  stHk.u16Keycode = 0xE119u;
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(&stHk));

  /* 硬拒时长越界与非法 u8Kind / u8AllowDoubleTap */
  yw_hotkey_init_default(&stHk);
  stHk.u16HoldMinMs = 149u;
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(&stHk));
  stHk.u16HoldMinMs = 601u;
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(&stHk));
  yw_hotkey_init_default(&stHk);
  stHk.u16DoubleTapMs = 199u;
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(&stHk));
  stHk.u16DoubleTapMs = 601u;
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(&stHk));
  yw_hotkey_init_default(&stHk);
  stHk.u8AllowDoubleTap = 2u;
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(&stHk));
  yw_hotkey_init_default(&stHk);
  stHk.u8Kind = 99u;
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_validate(&stHk));

  /* 篡改线字节（将 CapsLock 写入 12B 线格式）解码必拒 */
  memset(au8Blob, 0, sizeof(au8Blob));
  au8Blob[0] = (uint8)YW_HK_SINGLE_MOD;
  au8Blob[1] = 1u;
  au8Blob[2] = 0x00u;
  au8Blob[3] = 0xFAu; /* 250ms */
  au8Blob[4] = 0x01u;
  au8Blob[5] = 0x5Eu; /* 350ms */
  au8Blob[6] = 0xE0u;
  au8Blob[7] = 0x03u; /* YW_KEY_CAPSLOCK */
  YW_CHECK(YW_ERR_HOTKEY_INVALID == yw_hotkey_decode(au8Blob, &stHk));
  return;
}

static void yw__test_hotword_single_source(void)
{
  char acDir[512] = {0};
  char acPath[576] = {0};
  char acCorrupt[576] = {0};
  yw_hotword_t *pstHw = NULL;
  yw_hotword_t *pstReload = NULL;
  uint32 u32Ver = 0u;
  uint32 u32PromptVer = 0u;
  char acPrompt[2048] = {0};
  char aacAuto[4][64];
  char acExact32[128] = {0};
  char acOver33[128] = {0};
  uint32 u32I = 0u;
  dm_mem_tag_stat_st stStat;

  yw__make_tmp_dir("hotword", acDir, sizeof(acDir));
  (void)snprintf(acPath, sizeof(acPath), "%s/hotwords.json", acDir);

  YW_CHECK(DM_SUCCESS == yw_hotword_create(acPath, &pstHw));
  YW_CHECK(0u == yw_hotword_manual_count(pstHw));

  /* 合法中英专名新增与去重 */
  YW_CHECK(DM_SUCCESS == yw_hotword_upsert(pstHw, "一苇", &u32Ver));
  YW_CHECK(2u == u32Ver);
  YW_CHECK(DM_SUCCESS == yw_hotword_upsert(pstHw, "DM_simple", &u32Ver));
  YW_CHECK(3u == u32Ver);
  YW_CHECK(DM_SUCCESS == yw_hotword_upsert(pstHw, "一苇", &u32Ver));
  YW_CHECK(2u == yw_hotword_manual_count(pstHw));
  YW_CHECK(3u == u32Ver);

  /* 32 UTF-8 码点边界放行，33 码点硬拒，控制字符硬拒 */
  for (u32I = 0u; u32I < 32u; u32I++)
  {
    memcpy(acExact32 + (u32I * 3u), "苇", 3u);
  }
  acExact32[96] = '\0';
  memcpy(acOver33, acExact32, 96u);
  memcpy(acOver33 + 96u, "苇", 3u);
  acOver33[99] = '\0';

  YW_CHECK(DM_SUCCESS == yw_hotword_upsert(pstHw, acExact32, &u32Ver));
  YW_CHECK(YW_ERR_HOTWORD_LIMIT == yw_hotword_upsert(pstHw, acOver33, &u32Ver));
  YW_CHECK(YW_ERR_HOTWORD_LIMIT == yw_hotword_upsert(pstHw, "bad\nword", &u32Ver));
  YW_CHECK(YW_ERR_HOTWORD_LIMIT == yw_hotword_upsert(pstHw, "bad\tword", &u32Ver));
  YW_CHECK(YW_ERR_HOTWORD_LIMIT == yw_hotword_upsert(pstHw, "   ", &u32Ver));
  YW_CHECK(YW_ERR_HOTWORD_LIMIT == yw_hotword_upsert(pstHw, "", &u32Ver));

  /* 同步个人词库 Top-200 并合并去重输出 prompt */
  memset(aacAuto, 0, sizeof(aacAuto));
  (void)snprintf(aacAuto[0], sizeof(aacAuto[0]), "一苇"); /* 与手动表重名，应去重 */
  (void)snprintf(aacAuto[1], sizeof(aacAuto[1]), "仓颉");
  (void)snprintf(aacAuto[2], sizeof(aacAuto[2]), "仓颉"); /* 自动表内部重复 */
  (void)snprintf(aacAuto[3], sizeof(aacAuto[3]), "SenseVoice");
  YW_CHECK(DM_SUCCESS == yw_hotword_sync_auto_top(pstHw, aacAuto, 4u));
  YW_CHECK(3u == yw_hotword_auto_count(pstHw));
  YW_CHECK(DM_SUCCESS ==
           yw_hotword_format_prompt_list(pstHw, acPrompt, sizeof(acPrompt), &u32PromptVer));
  YW_CHECK(u32PromptVer == yw_hotword_version(pstHw));
  YW_CHECK(NULL != strstr(acPrompt, "一苇"));
  YW_CHECK(NULL != strstr(acPrompt, "DM_simple"));
  YW_CHECK(NULL != strstr(acPrompt, "仓颉"));
  YW_CHECK(NULL != strstr(acPrompt, "SenseVoice"));

  /* 删除与持久化重启恢复 */
  YW_CHECK(DM_SUCCESS == yw_hotword_delete(pstHw, acExact32, &u32Ver));
  YW_CHECK(DM_NOT_FOUND == yw_hotword_delete(pstHw, "nonexistent", &u32Ver));
  YW_CHECK(2u == yw_hotword_manual_count(pstHw));

  YW_CHECK(DM_SUCCESS == yw_hotword_create(acPath, &pstReload));
  YW_CHECK(2u == yw_hotword_manual_count(pstReload));
  YW_CHECK(0 == strcmp(yw_hotword_manual_at(pstReload, 0u), "一苇"));
  YW_CHECK(0 == strcmp(yw_hotword_manual_at(pstReload, 1u), "DM_simple"));
  yw_hotword_destroy(pstReload);

  /* 500 条上限硬边界验证 */
  for (u32I = 2u; u32I < YW_HOTWORD_MANUAL_MAX; u32I++)
  {
    char acW[32];
    (void)snprintf(acW, sizeof(acW), "term_%03u", u32I);
    YW_CHECK(DM_SUCCESS == yw_hotword_upsert(pstHw, acW, NULL));
  }
  YW_CHECK(YW_HOTWORD_MANUAL_MAX == yw_hotword_manual_count(pstHw));
  YW_CHECK(YW_ERR_HOTWORD_LIMIT == yw_hotword_upsert(pstHw, "overflow_501", NULL));
  yw_hotword_destroy(pstHw);

  /* 损坏 JSON 安全回退 */
  (void)snprintf(acCorrupt, sizeof(acCorrupt), "%s/corrupt.json", acDir);
  YW_CHECK(DM_OK == dm_fs_write_atomic(acCorrupt, "{bad json!!!", 12u, 0600));
  YW_CHECK(DM_SUCCESS == yw_hotword_create(acCorrupt, &pstHw));
  YW_CHECK(0u == yw_hotword_manual_count(pstHw));
  yw_hotword_destroy(pstHw);

  (void)dm_fs_rm_rf(acDir);

  memset(&stStat, 0, sizeof(stStat));
  dm_mem_tag_stat(YW_MEM_TAG_HOTWORD, &stStat);
  YW_CHECK(0u == stStat.u64LiveBlocks);
  YW_CHECK(0u == dm_mem_bad_free_count());
  return;
}

int main(void)
{
  dm_mem_tag_init();
  yw__test_hotkey_valid_and_codec();
  yw__test_hotkey_hard_rejects();
  yw__test_hotword_single_source();

  (void)fprintf(stderr, "test_hotkey: pass=%d fail=%d\n", g_iPass, g_iFail);
  return (0 == g_iFail) ? 0 : 1;
}
