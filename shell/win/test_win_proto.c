/**
 ******************************************************************************
 * @file    test_win_proto.c
 * @brief   Windows 外壳 L1 单元测试（覆盖 T6 TC-L1-10 ~ TC-L1-14 与存量协议/热键/VK 断言）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_shell_ipc.h"
#include "yw_shell_orb_fsm.h"
#include "yw_shell_p1.h"
#include "yw_shell_remote_asr.h"
#include "yw_shell_voice_draft.h"
#include "yw_shell_voice_fsm.h"
#include "yw_shell_voice_text.h"
#include "yw_tray_aux.h"
#include "yw_tray_remote_asr.h"
#include "yw_win_common.h"
#include "yw_win_float_orb.h"
#include "yw_win_menu.h"
#include "yw_win_voice_bar.h"
#include "yw_win_voice_coord.h"

#include <dm/tlv.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define YW_TEST_ASSERT(cond)                                                                       \
  do                                                                                               \
  {                                                                                                \
    if (!(cond))                                                                                   \
    {                                                                                              \
      fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                              \
      return 1;                                                                                    \
    }                                                                                              \
  } while (0)

static yw_win_hk_act_et yw__test_hk_feed_vk(dm_io yw_shell_hk_fsm_st *pstFsm, dm_in uint32 u32Vk,
                                            dm_in int bExtended, dm_in int bIsUp,
                                            dm_in int bInjected, dm_in uint32 u32Mods,
                                            dm_in uint64 u64NowMs, dm_out int *pbConsumeOut)
{
  uint16 u16Code = 0u;
  int bOtherMods = 0;
  int bIsInterrupt = 0;

  if (0x0Du == u32Vk)
  {
    u16Code = YW_SHELL_KEY_RETURN;
  }
  else if (0x1Bu == u32Vk)
  {
    u16Code = YW_SHELL_KEY_ESCAPE;
  }
  else
  {
    u16Code = yw_win_vk_to_hotkey_code(u32Vk, bExtended);
  }
  if ((NULL != pstFsm) && (YW_SHELL_HK_SINGLE_MOD == pstFsm->stHk.u8Kind))
  {
    uint32 u32SelfMod = 0u;
    if ((YW_SHELL_KEY_LSHIFT == pstFsm->stHk.u16Keycode) ||
        (YW_SHELL_KEY_RSHIFT == pstFsm->stHk.u16Keycode))
    {
      u32SelfMod = YW_SHELL_MOD_SHIFT;
    }
    else if ((YW_SHELL_KEY_LCTRL == pstFsm->stHk.u16Keycode) ||
             (YW_SHELL_KEY_RCTRL == pstFsm->stHk.u16Keycode))
    {
      u32SelfMod = YW_SHELL_MOD_CTRL;
    }
    else if ((YW_SHELL_KEY_LALT == pstFsm->stHk.u16Keycode) ||
             (YW_SHELL_KEY_RALT == pstFsm->stHk.u16Keycode))
    {
      u32SelfMod = YW_SHELL_MOD_ALT;
    }
    else if ((YW_SHELL_KEY_LMETA == pstFsm->stHk.u16Keycode) ||
             (YW_SHELL_KEY_RMETA == pstFsm->stHk.u16Keycode))
    {
      u32SelfMod = YW_SHELL_MOD_META;
    }
    bOtherMods = (0u != ((u32Mods & YW_SHELL_MOD_ALL_MASK) & ~u32SelfMod)) ? 1 : 0;
  }
  bIsInterrupt = yw_win_is_voice_interrupt_key(u32Vk, u32Mods);
  return (yw_win_hk_act_et)yw_shell_hk_fsm_feed(pstFsm, u16Code, bIsUp, bInjected, 0, bOtherMods,
                                                bIsInterrupt, u32Mods, u64NowMs, pbConsumeOut);
}

static int test_vk_mapping_and_hotkey_codec(void)
{
  uint32 u32Key = 0u;
  yw_shell_hotkey_st stHk;
  yw_shell_hotkey_st stDec;
  uint8 au8Blob[12];

  YW_TEST_ASSERT(1 == yw_win_vk_to_proto_key((uint32)'A', 0u, &u32Key));
  YW_TEST_ASSERT((uint32)'a' == u32Key);
  YW_TEST_ASSERT(1 == yw_win_vk_to_proto_key((uint32)'A', YW_WIN_MOD_SHIFT, &u32Key));
  YW_TEST_ASSERT((uint32)'A' == u32Key);
  YW_TEST_ASSERT(1 == yw_win_vk_to_proto_key(0x0Du, 0u, &u32Key));
  YW_TEST_ASSERT(YW_WIN_X11_RETURN == u32Key);
  YW_TEST_ASSERT(1 == yw_win_vk_to_proto_key(0x08u, 0u, &u32Key));
  YW_TEST_ASSERT(YW_WIN_X11_BACKSPACE == u32Key);
  YW_TEST_ASSERT(1 == yw_win_vk_to_proto_key(0x1Bu, 0u, &u32Key));
  YW_TEST_ASSERT(YW_WIN_X11_ESCAPE == u32Key);
  YW_TEST_ASSERT(1 == yw_win_vk_to_proto_key(0x2Eu, 0u, &u32Key));
  YW_TEST_ASSERT(YW_WIN_X11_DELETE == u32Key);
  YW_TEST_ASSERT(1 == yw_win_vk_to_proto_key(0x2Eu, YW_WIN_MOD_SHIFT, &u32Key));
  YW_TEST_ASSERT(YW_WIN_X11_DELETE == u32Key);
  YW_TEST_ASSERT(1 == yw_win_vk_to_proto_key(0x24u, 0u, &u32Key));
  YW_TEST_ASSERT(YW_WIN_X11_HOME == u32Key);
  YW_TEST_ASSERT(1 == yw_win_vk_to_proto_key(0x23u, 0u, &u32Key));
  YW_TEST_ASSERT(YW_WIN_X11_END == u32Key);
  YW_TEST_ASSERT(500u == YW_WIN_SHIFT_TAP_MAX_MS);
  YW_TEST_ASSERT(1 == yw_win_vk_to_proto_key((uint32)'1', YW_WIN_MOD_SHIFT, &u32Key));
  YW_TEST_ASSERT((uint32)'!' == u32Key);
  YW_TEST_ASSERT(6u == yw_win_utf8_to_utf16_units("hi\xE4\xB8\x80\xE8\x8B\x87\xF0\x9F\x98\x80"));

  yw_shell_hotkey_init_default(&stHk);
  YW_TEST_ASSERT(YW_ERR_OK == yw_shell_hotkey_validate(&stHk));
  YW_TEST_ASSERT(YW_ERR_OK == yw_shell_hotkey_encode(&stHk, au8Blob));
  YW_TEST_ASSERT(YW_ERR_OK == yw_shell_hotkey_decode(au8Blob, &stDec));
  YW_TEST_ASSERT(YW_SHELL_HK_SINGLE_MOD == stDec.u8Kind);
  YW_TEST_ASSERT(YW_SHELL_KEY_RALT == stDec.u16Keycode);

  stHk.u16Keycode = YW_SHELL_KEY_LSHIFT;
  YW_TEST_ASSERT(YW_ERR_HOTKEY_INVALID == yw_shell_hotkey_validate(&stHk));
  stHk.u16Keycode = YW_SHELL_KEY_CAPSLOCK;
  YW_TEST_ASSERT(YW_ERR_HOTKEY_INVALID == yw_shell_hotkey_validate(&stHk));
  YW_TEST_ASSERT((uint16)(YW_SHELL_KEY_F1 + 17u) == yw_win_vk_to_hotkey_code(0x81u, 0));
  YW_TEST_ASSERT(YW_SHELL_KEY_F24 == yw_win_vk_to_hotkey_code(0x87u, 0));
  YW_TEST_ASSERT(0u == yw_win_vk_to_hotkey_code(0x88u, 0));
  return 0;
}

/* TC-L1-10: 统一 yw_shell_p1.h DTO 编解码与音频设备列表解码 */
static int test_tc_l1_10_unified_dto_and_audio_devs(void)
{
  static uint8 s_au8Wire[20480];
  static char s_acLong[8500];
  static yw_shell_p1_voice_ev_st s_stEv;
  yw_shell_p1_snapshot_st stSnap;
  yw_shell_p1_audio_dev_list_st stDevs;
  yw_shell_p1_cand_page_st stPage;
  dm_tlv_wr_st stWr;
  size_t uI = 0u;

  /* 1. 快照新字段 u8VoiceLang / u8VoiceFloatBtn / acVoiceMicDev */
  memset(&stSnap, 0, sizeof(stSnap));
  dm_tlv_wr_init(&stWr, s_au8Wire, sizeof(s_au8Wire));
  YW_TEST_ASSERT(0 == dm_tlv_put_u8(&stWr, YW_T_LANG, YW_WIN_LANG_ZH));
  YW_TEST_ASSERT(0 == dm_tlv_put_u8(&stWr, YW_T_VOICE_LANG, YW_WIN_VOICE_LANG_EN));
  YW_TEST_ASSERT(0 == dm_tlv_put_u8(&stWr, YW_T_VOICE_FLOAT_BTN, 1u));
  YW_TEST_ASSERT(0 == dm_tlv_put_str(&stWr, YW_T_VOICE_MIC_DEV, "USB Studio Mic"));
  YW_TEST_ASSERT(0 == dm_tlv_put_str(&stWr, YW_T_MODEL_ID, "qwen3-asr-0.6b-int8"));
  YW_TEST_ASSERT(0 == dm_tlv_put_u8(&stWr, YW_T_MODEL_STATE, (uint8)YW_WIN_MODEL_STANDBY));
  YW_TEST_ASSERT(0 == yw_shell_p1_decode_snapshot(s_au8Wire, dm_tlv_wr_len(&stWr), &stSnap));
  YW_TEST_ASSERT(YW_WIN_VOICE_LANG_EN == stSnap.u8VoiceLang);
  YW_TEST_ASSERT(1u == stSnap.u8VoiceFloatBtn);
  YW_TEST_ASSERT(0 == strcmp(stSnap.acVoiceMicDev, "USB Studio Mic"));
  YW_TEST_ASSERT(1u == stSnap.u32ModelCount);

  /* 2. 语音事件 u32SegSeq (YW_T_STATE_SEQ u64) + u64FocusedSessionID (YW_T_SESSION_ID u64) */
  dm_tlv_wr_init(&stWr, s_au8Wire, sizeof(s_au8Wire));
  YW_TEST_ASSERT(0 == dm_tlv_put_u64(&stWr, YW_T_UTTER_ID, 42u));
  YW_TEST_ASSERT(0 == dm_tlv_put_u64(&stWr, YW_T_STATE_SEQ, 3u));
  YW_TEST_ASSERT(0 == dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 0x100200300ULL));
  YW_TEST_ASSERT(0 == dm_tlv_put_u8(&stWr, YW_T_VOICE_STATE, (uint8)YW_WIN_VST_REC));
  YW_TEST_ASSERT(0 == dm_tlv_put_str(&stWr, YW_T_FINAL_TEXT, "多段语音第三段"));
  YW_TEST_ASSERT(0 == yw_shell_p1_decode_voice_ev(s_au8Wire, dm_tlv_wr_len(&stWr), &s_stEv));
  YW_TEST_ASSERT(42u == s_stEv.u64UtterID);
  YW_TEST_ASSERT(3u == s_stEv.u32SegSeq);
  YW_TEST_ASSERT(0x100200300ULL == s_stEv.u64FocusedSessionID);
  YW_TEST_ASSERT(0 == strcmp(s_stEv.acFinalText, "多段语音第三段"));

  /* 3. 旧帧缺省安全解码为 0 + 8192B 上限安全截断 */
  for (uI = 0u; uI < 8300u; uI++)
  {
    s_acLong[uI] = (char)('a' + (uI % 26u));
  }
  s_acLong[8300u] = '\0';
  dm_tlv_wr_init(&stWr, s_au8Wire, sizeof(s_au8Wire));
  YW_TEST_ASSERT(0 == dm_tlv_put_u64(&stWr, YW_T_UTTER_ID, 77u));
  YW_TEST_ASSERT(0 == dm_tlv_put_u8(&stWr, YW_T_VOICE_STATE, (uint8)YW_WIN_VST_IDLE));
  YW_TEST_ASSERT(0 == dm_tlv_put_bytes(&stWr, YW_T_RAW_TEXT, s_acLong, 8192u));
  YW_TEST_ASSERT(0 == dm_tlv_put_bytes(&stWr, YW_T_FINAL_TEXT, s_acLong, 8300u));
  YW_TEST_ASSERT(0 == yw_shell_p1_decode_voice_ev(s_au8Wire, dm_tlv_wr_len(&stWr), &s_stEv));
  YW_TEST_ASSERT(0u == s_stEv.u32SegSeq);
  YW_TEST_ASSERT(0u == s_stEv.u64FocusedSessionID);
  YW_TEST_ASSERT(8192u == strlen(s_stEv.acRawText));
  YW_TEST_ASSERT(8192u == strlen(s_stEv.acFinalText));

  /* 4. 音频设备列表 0x0406 解码 */
  dm_tlv_wr_init(&stWr, s_au8Wire, sizeof(s_au8Wire));
  YW_TEST_ASSERT(0 == dm_tlv_put_str(&stWr, YW_T_AUDIO_DEV_NAME, "Realtek Array"));
  YW_TEST_ASSERT(0 == dm_tlv_put_u8(&stWr, YW_T_AUDIO_DEV_DEFAULT, 1u));
  YW_TEST_ASSERT(0 == dm_tlv_put_str(&stWr, YW_T_AUDIO_DEV_NAME, "USB Studio Mic"));
  YW_TEST_ASSERT(0 == dm_tlv_put_u8(&stWr, YW_T_AUDIO_DEV_DEFAULT, 0u));
  YW_TEST_ASSERT(0 == yw_shell_p1_decode_audio_devs(s_au8Wire, dm_tlv_wr_len(&stWr), &stDevs));
  YW_TEST_ASSERT(2u == stDevs.u32Count);
  YW_TEST_ASSERT(0 == strcmp(stDevs.astDevs[0].acName, "Realtek Array"));
  YW_TEST_ASSERT(1u == stDevs.astDevs[0].u8IsDefault);
  YW_TEST_ASSERT(0 == strcmp(stDevs.astDevs[1].acName, "USB Studio Mic"));
  YW_TEST_ASSERT(0u == stDevs.astDevs[1].u8IsDefault);

  /* 5. 候选页 <= 7 项与截断拒收 */
  dm_tlv_wr_init(&stWr, s_au8Wire, sizeof(s_au8Wire));
  YW_TEST_ASSERT(0 == dm_tlv_put_u8(&stWr, YW_T_HANDLED, 1u));
  for (uI = 0u; uI < 9u; uI++)
  {
    YW_TEST_ASSERT(0 == dm_tlv_put_str(&stWr, YW_T_CAND_TEXT, "一苇"));
    YW_TEST_ASSERT(0 == dm_tlv_put_u8(&stWr, YW_T_CAND_KIND, (uint8)YW_CAND_KIND_RIME));
  }
  YW_TEST_ASSERT(0 == yw_shell_p1_decode_cand_page(s_au8Wire, dm_tlv_wr_len(&stWr), &stPage));
  YW_TEST_ASSERT(YW_IPC_CAND_MAX == stPage.u8Count);
  YW_TEST_ASSERT(-1 == yw_shell_p1_decode_cand_page(s_au8Wire, dm_tlv_wr_len(&stWr) - 2u, &stPage));
  return 0;
}

/* TC-L1-11: TSF & Tray 单写者仲裁 + (u64UtterID, u32SegSeq) 多段去重状态机 */
static int test_tc_l1_11_single_writer_and_multiseg(void)
{
  static yw_shell_p1_voice_ev_st s_stEv;
  yw_win_voice_arb_st stTsfArb;
  yw_win_voice_arb_st stTrayArb;

  yw_win_voice_arb_reset(&stTsfArb);
  yw_win_voice_arb_reset(&stTrayArb);
  memset(&s_stEv, 0, sizeof(s_stEv));
  s_stEv.u64UtterID = 100u;
  s_stEv.u8State = (uint8)YW_WIN_VST_REC;
  (void)snprintf(s_stEv.acFinalText, sizeof(s_stEv.acFinalText), "seg");

  /* 通道 A: focused==101 -> TSF(101) 放行 seg 1,2,3 且拦重复 2；TSF(202) 与 Tray 全拦（0 双上屏） */
  s_stEv.u64FocusedSessionID = 101u;
  s_stEv.u32SegSeq = 1u;
  YW_TEST_ASSERT(1 == yw_win_voice_arb_should_tsf_commit(&stTsfArb, &s_stEv, 101u, 1, 0));
  YW_TEST_ASSERT(0 == yw_win_voice_arb_should_tray_fallback(&stTrayArb, &s_stEv));
  YW_TEST_ASSERT(0 == yw_win_voice_arb_should_tsf_commit(&stTsfArb, &s_stEv, 202u, 1, 0));

  s_stEv.u32SegSeq = 2u;
  YW_TEST_ASSERT(1 == yw_win_voice_arb_should_tsf_commit(&stTsfArb, &s_stEv, 101u, 1, 0));
  YW_TEST_ASSERT(0 == yw_win_voice_arb_should_tsf_commit(&stTsfArb, &s_stEv, 101u, 1, 0)); /* 重复 */

  s_stEv.u32SegSeq = 3u;
  s_stEv.u8State = (uint8)YW_WIN_VST_IDLE;
  YW_TEST_ASSERT(0 == yw_win_voice_arb_should_tsf_commit(&stTsfArb, &s_stEv, 101u, 1, 1)); /* 密码框拦 */
  YW_TEST_ASSERT(1 == yw_win_voice_arb_should_tsf_commit(&stTsfArb, &s_stEv, 101u, 1, 0));

  /* 通道 B/C: focused==0 -> TSF 拦，Tray 独占放行 seg 1,2,3（重复 2 拦） */
  s_stEv.u64UtterID = 200u;
  s_stEv.u64FocusedSessionID = 0u;
  s_stEv.u8State = (uint8)YW_WIN_VST_REC;
  s_stEv.u32SegSeq = 1u;
  YW_TEST_ASSERT(0 == yw_win_voice_arb_should_tsf_commit(&stTsfArb, &s_stEv, 101u, 1, 0));
  YW_TEST_ASSERT(1 == yw_win_voice_arb_should_tray_fallback(&stTrayArb, &s_stEv));
  s_stEv.u32SegSeq = 2u;
  YW_TEST_ASSERT(1 == yw_win_voice_arb_should_tray_fallback(&stTrayArb, &s_stEv));
  YW_TEST_ASSERT(0 == yw_win_voice_arb_should_tray_fallback(&stTrayArb, &s_stEv));
  s_stEv.u32SegSeq = 3u;
  YW_TEST_ASSERT(1 == yw_win_voice_arb_should_tray_fallback(&stTrayArb, &s_stEv));

  /* 兼容老守护 seg==0: REC x2 放行，IDLE 仅放行 1 次 */
  s_stEv.u64UtterID = 300u;
  s_stEv.u64FocusedSessionID = 101u;
  s_stEv.u32SegSeq = 0u;
  s_stEv.u8State = (uint8)YW_WIN_VST_REC;
  YW_TEST_ASSERT(1 == yw_win_voice_arb_should_tsf_commit(&stTsfArb, &s_stEv, 101u, 1, 0));
  YW_TEST_ASSERT(1 == yw_win_voice_arb_should_tsf_commit(&stTsfArb, &s_stEv, 101u, 1, 0));
  s_stEv.u8State = (uint8)YW_WIN_VST_IDLE;
  YW_TEST_ASSERT(1 == yw_win_voice_arb_should_tsf_commit(&stTsfArb, &s_stEv, 101u, 1, 0));
  YW_TEST_ASSERT(0 == yw_win_voice_arb_should_tsf_commit(&stTsfArb, &s_stEv, 101u, 1, 0));
  return 0;
}

/* TC-L1-12: bHkDirty 右 Alt 组合键护栏 + 按住/双击/取消/注入键过滤/录制期屏蔽 */
static int test_tc_l1_12_hotkey_fsm(void)
{
  yw_shell_hk_fsm_st stFsm;
  int bCons = 0;

  yw_shell_hk_fsm_init(&stFsm, NULL);

  /* ① VK_RMENU down + VK_TAB down -> up -> VK_RMENU up：置 bHkDirty=1 不触发语音并放行 Alt+Tab */
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0xA5u, 1, 0, 0, YW_WIN_MOD_ALT, 1000u, &bCons));
  YW_TEST_ASSERT(1 == bCons);
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x09u, 0, 0, 0, YW_WIN_MOD_ALT, 1040u, &bCons));
  YW_TEST_ASSERT(0 == bCons);
  YW_TEST_ASSERT(1 == stFsm.bHkDirty);
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x09u, 0, 1, 0, YW_WIN_MOD_ALT, 1060u, &bCons));
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0xA5u, 1, 1, 0, 0u, 1300u, &bCons));
  YW_TEST_ASSERT(0 == stFsm.bVoiceActive);

  /* ② LLKHF_INJECTED 注入键忽略 */
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0xA5u, 1, 0, 1, YW_WIN_MOD_ALT, 2000u, &bCons));
  YW_TEST_ASSERT(0 == bCons);
  YW_TEST_ASSERT(0 == stFsm.bHkDown);

  /* ③ 纯 VK_RMENU 按住 260ms 松开 -> START_HOLD + STOP */
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0xA5u, 1, 0, 0, YW_WIN_MOD_ALT, 3000u, &bCons));
  YW_TEST_ASSERT(YW_HK_ACT_START_HOLD == (yw_win_hk_act_et)yw_shell_hk_fsm_poll_hold(&stFsm, 3250u));
  YW_TEST_ASSERT(1 == stFsm.bVoiceActive);
  YW_TEST_ASSERT(YW_HK_ACT_STOP ==
                 yw__test_hk_feed_vk(&stFsm, 0xA5u, 1, 1, 0, 0u, 3260u, &bCons));
  YW_TEST_ASSERT(0 == stFsm.bVoiceActive);

  /* ④ 两次轻点间隔 280ms 进入免提锁 + VK_ESCAPE 取消 */
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0xA5u, 1, 0, 0, YW_WIN_MOD_ALT, 4000u, &bCons));
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0xA5u, 1, 1, 0, 0u, 4080u, &bCons));
  YW_TEST_ASSERT(YW_HK_ACT_START_LOCK ==
                 yw__test_hk_feed_vk(&stFsm, 0xA5u, 1, 0, 0, YW_WIN_MOD_ALT, 4360u, &bCons));
  YW_TEST_ASSERT(1 == stFsm.bVoiceLocked);
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0xA5u, 1, 1, 0, 0u, 4410u, &bCons));
  YW_TEST_ASSERT(YW_HK_ACT_CANCEL ==
                 yw__test_hk_feed_vk(&stFsm, 0x1Bu, 0, 0, 0, 0u, 4600u, &bCons));
  YW_TEST_ASSERT(1 == bCons);
  YW_TEST_ASSERT(0 == stFsm.bVoiceActive);

  /* ⑤ 录制热键期间不自触发 */
  yw_shell_hk_fsm_set_config(&stFsm, 1, NULL, 1);
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0xA5u, 1, 0, 0, YW_WIN_MOD_ALT, 5000u, &bCons));
  YW_TEST_ASSERT(0 == bCons);
  return 0;
}

/* TC-L1-13: 5 条纯内存防丢草稿环（同句归并、32KB UTF-8 安全截断、0 落盘） */
static int test_tc_l1_13_voice_draft_ring(void)
{
  yw_shell_voice_draft_ring_st stRing;
  static char s_acBig[36000];
  char acPrev[64];
  size_t uPos = 0u;
  uint32 u32I = 0u;

  yw_shell_voice_draft_init(&stRing);

  /* 同句 3 段归并至 1 槽 */
  yw_shell_voice_draft_append(&stRing, 10u, "第一段，");
  yw_shell_voice_draft_append(&stRing, 10u, "第二段，");
  yw_shell_voice_draft_append(&stRing, 10u, "第三段。");
  YW_TEST_ASSERT(1u == yw_shell_voice_draft_count(&stRing));
  YW_TEST_ASSERT(0 == strcmp(yw_shell_voice_draft_get(&stRing, 0u)->pcText, "第一段，第二段，第三段。"));

  /* 35KB 含 4B Emoji UTF-8 文本安全截断 <= 32768B 且末尾为完整 4B 码点 */
  while ((uPos + 4u) < 35000u)
  {
    memcpy(s_acBig + uPos, "\xF0\x9F\x98\x80", 4u);
    uPos += 4u;
  }
  s_acBig[uPos] = '\0';
  yw_shell_voice_draft_append(&stRing, 20u, s_acBig);
  YW_TEST_ASSERT(2u == yw_shell_voice_draft_count(&stRing));
  {
    const yw_shell_voice_draft_entry_st *pstE = yw_shell_voice_draft_get(&stRing, 0u);
    YW_TEST_ASSERT(NULL != pstE);
    YW_TEST_ASSERT(pstE->uLen <= YW_SHELL_VOICE_DRAFT_MAX_BYTES);
    YW_TEST_ASSERT(0u == (pstE->uLen % 4u)); /* 完整 4B UTF-8 码点，绝无半截代理残片 */
  }

  /* 连续写入 6 条不同 utterId 仅保留最新 5 条 */
  for (u32I = 100u; u32I < 106u; u32I++)
  {
    char acMsg[32];
    (void)snprintf(acMsg, sizeof(acMsg), "utter-%u\nline2", (unsigned)u32I);
    yw_shell_voice_draft_append(&stRing, (uint64)u32I, acMsg);
  }
  YW_TEST_ASSERT(YW_SHELL_VOICE_DRAFT_MAX_ITEMS == yw_shell_voice_draft_count(&stRing));
  YW_TEST_ASSERT(105u == yw_shell_voice_draft_get(&stRing, 0u)->u64UtterID);
  YW_TEST_ASSERT(101u == yw_shell_voice_draft_get(&stRing, 4u)->u64UtterID);

  yw_shell_voice_draft_preview(yw_shell_voice_draft_get(&stRing, 0u)->pcText, acPrev, sizeof(acPrev),
                               8u, 0);
  YW_TEST_ASSERT(NULL == strchr(acPrev, '\n'));

  yw_shell_voice_draft_fini(&stRing);
  YW_TEST_ASSERT(0u == yw_shell_voice_draft_count(&stRing));
  YW_TEST_ASSERT(NULL == stRing.astEntries[0].pcText);
  return 0;
}

/* TC-L1-14: 托盘角标 8 组合优先级 + 悬浮球唯一单定时器状态机 */
static int test_tc_l1_14_badge_and_orb_fsm(void)
{
  int bErr = 0;
  int bVoice = 0;
  int bUpd = 0;
  yw_shell_orb_fsm_st stOrb;

  /* 枚举 (bError, bVoice, bUpdate) 8 种组合：ERROR > VOICE > UPDATE > NONE */
  for (bErr = 0; bErr <= 1; bErr++)
  {
    for (bVoice = 0; bVoice <= 1; bVoice++)
    {
      for (bUpd = 0; bUpd <= 1; bUpd++)
      {
        uint8 u8V = (0 != bVoice) ? (uint8)YW_WIN_VST_REC : (uint8)YW_WIN_VST_IDLE;
        uint8 u8U = (0 != bUpd) ? (uint8)YW_WIN_UPD_AVAILABLE : (uint8)YW_WIN_UPD_IDLE;
        yw_win_tray_badge_et eGot = yw_win_tray_badge_compute(u8V, bErr, u8U, 0);
        yw_win_tray_badge_et eExp = (0 != bErr)     ? YW_WIN_BADGE_ERROR
                                    : (0 != bVoice) ? YW_WIN_BADGE_VOICE
                                    : (0 != bUpd)   ? YW_WIN_BADGE_UPDATE
                                                    : YW_WIN_BADGE_NONE;
        YW_TEST_ASSERT(eExp == eGot);
      }
    }
  }
  YW_TEST_ASSERT(YW_WIN_BADGE_RED == yw_win_tray_badge_compute((uint8)YW_WIN_VST_IDLE, 0,
                                                               (uint8)YW_WIN_UPD_ERROR,
                                                               YW_ERR_UPD_SIGNATURE));

  /* 悬浮球唯一单定时器状态机：收起 0 定时器 -> 第 1 点展开并直录 (VOI-05) -> 第 2 点停录 -> 60s/长按/连删 */
  yw_shell_orb_fsm_init(&stOrb);
  YW_TEST_ASSERT(0 == stOrb.bRingOpen);
  YW_TEST_ASSERT(0 == stOrb.bTimerActive);

  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_VOICE_START == yw_shell_orb_fsm_click_main(&stOrb));
  YW_TEST_ASSERT(1 == stOrb.bRingOpen);
  YW_TEST_ASSERT(1 == stOrb.bRecording);
  YW_TEST_ASSERT(0 == stOrb.bTimerActive); /* 录音期间无自动收起定时器 */

  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_VOICE_STOP == yw_shell_orb_fsm_click_main(&stOrb));
  YW_TEST_ASSERT(0 == stOrb.bRecording);
  YW_TEST_ASSERT(1 == stOrb.bTimerActive);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_AUTO_COLLAPSE == stOrb.eTimerMode);
  YW_TEST_ASSERT(YW_SHELL_ORB_AUTO_COLLAPSE_MS == stOrb.u32TimerMs);

  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_VOICE_START == yw_shell_orb_fsm_click_main(&stOrb));
  YW_TEST_ASSERT(1 == stOrb.bRecording);
  YW_TEST_ASSERT(0 == stOrb.bTimerActive);

  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_VOICE_STOP == yw_shell_orb_fsm_click_main(&stOrb));
  YW_TEST_ASSERT(0 == stOrb.bRecording);
  YW_TEST_ASSERT(1 == stOrb.bTimerActive);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_AUTO_COLLAPSE == stOrb.eTimerMode);

  /* 60s 到期自动收起：bTimerActive 立即归 0 */
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_COLLAPSED == yw_shell_orb_fsm_on_timer(&stOrb));
  YW_TEST_ASSERT(0 == stOrb.bRingOpen);
  YW_TEST_ASSERT(0 == stOrb.bTimerActive);

  /* 长按 0.35s 收起与删字长按连删复用同一槽位 */
  YW_TEST_ASSERT(65u == YW_SHELL_ORB_DEL_REPEAT_MS);
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_VOICE_START == yw_shell_orb_fsm_click_main(&stOrb));
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_VOICE_STOP == yw_shell_orb_fsm_click_main(&stOrb));
  yw_shell_orb_fsm_begin_del_hold(&stOrb);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_HOLD == stOrb.eTimerMode);
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_DEL_CHAR == yw_shell_orb_fsm_on_timer(&stOrb));
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_REPEAT == stOrb.eTimerMode);
  YW_TEST_ASSERT(65u == stOrb.u32TimerMs);
  yw_shell_orb_fsm_end_hold(&stOrb);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_AUTO_COLLAPSE == stOrb.eTimerMode);

  yw_shell_orb_fsm_begin_long_press(&stOrb);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_LONG_PRESS == stOrb.eTimerMode);
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_COLLAPSED == yw_shell_orb_fsm_on_timer(&stOrb));
  YW_TEST_ASSERT(0 == stOrb.bTimerActive);

  /* YW-029: 纯 60s 无操作自动收起 + 录音态禁收起 + 主动收起状态机校验 */
  YW_TEST_ASSERT(60000u == YW_SHELL_ORB_AUTO_COLLAPSE_MS);
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_VOICE_START == yw_shell_orb_fsm_click_main(&stOrb));
  yw_shell_orb_fsm_set_recording(&stOrb, 0);
  YW_TEST_ASSERT(1 == stOrb.bRingOpen);
  YW_TEST_ASSERT(1 == stOrb.bTimerActive);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_AUTO_COLLAPSE == stOrb.eTimerMode);
  YW_TEST_ASSERT(60000u == stOrb.u32TimerMs);
  yw_shell_orb_fsm_set_recording(&stOrb, 1);
  YW_TEST_ASSERT(0 == stOrb.bTimerActive);
  yw_shell_orb_fsm_set_recording(&stOrb, 0);
  YW_TEST_ASSERT(1 == stOrb.bTimerActive);
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_COLLAPSED == yw_shell_orb_fsm_collapse(&stOrb));
  YW_TEST_ASSERT(0 == stOrb.bRingOpen);
  YW_TEST_ASSERT(0 == stOrb.bTimerActive);
  return 0;
}

static int test_tsf_should_eat_key_truth_table(void)
{
  /* CapsLock ON without preedit -> 0 (OS outputs A-Z / Shift+a-z directly) */
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 1, 0, (uint32)'A', 0u, (uint32)'a'));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 1, 0, (uint32)'A', YW_WIN_MOD_SHIFT,
                                                (uint32)'A'));
  /* YW-015: CapsLock ON WITH preedit -> eat A-Z so OnKeyDown atomically flushes raw+letter;
     non-letters / Ctrl shortcuts / EN mode still pass through (0) */
  YW_TEST_ASSERT(1 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 1, 1, (uint32)'A', 0u, (uint32)'a'));
  YW_TEST_ASSERT(1 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 1, 1, (uint32)'Z', YW_WIN_MOD_SHIFT,
                                                (uint32)'Z'));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 1, 1, (uint32)'1', 0u, (uint32)'1'));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 1, 1, (uint32)'C', YW_WIN_MOD_CTRL,
                                                (uint32)'c'));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_EN, 1, 1, (uint32)'A', 0u, (uint32)'a'));

  /* EN mode -> 0 */
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_EN, 0, 0, (uint32)'A', 0u, (uint32)'a'));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_EN, 0, 1, 0x0Du, 0u, YW_WIN_X11_RETURN));

  /* ZH + Shift+A no-preedit -> 0 (direct uppercase English letter) */
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 0, (uint32)'A', YW_WIN_MOD_SHIFT,
                                                (uint32)'A'));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 0, (uint32)'Z', YW_WIN_MOD_SHIFT,
                                                (uint32)'Z'));

  /* ZH + Shift+punct -> 1 (Chinese full-width punctuation) */
  YW_TEST_ASSERT(1 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 0, (uint32)'1', YW_WIN_MOD_SHIFT,
                                                (uint32)'!'));
  YW_TEST_ASSERT(1 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 0, 0xBFu, YW_WIN_MOD_SHIFT,
                                                (uint32)'?'));

  /* ZH + lowercase A -> 1 */
  YW_TEST_ASSERT(1 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 0, (uint32)'A', 0u, (uint32)'a'));

  /* ZH + preedit + Ctrl+C -> 0 */
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 1, (uint32)'C', YW_WIN_MOD_CTRL,
                                                (uint32)'c'));

  /* ZH + preedit + Enter/Space -> 1 */
  YW_TEST_ASSERT(1 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 1, 0x0Du, 0u, YW_WIN_X11_RETURN));
  YW_TEST_ASSERT(1 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 1, 0x20u, 0u, YW_SHELL_KEY_SPACE));

  /* ZH + no-preedit + Enter/Space/Digit -> 0 */
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 0, 0x0Du, 0u, YW_WIN_X11_RETURN));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 0, 0x20u, 0u, YW_SHELL_KEY_SPACE));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 0, (uint32)'5', 0u, (uint32)'5'));

  /* YW-021 (IME-02): Delete / Shift+Delete / Home / End */
  YW_TEST_ASSERT(1 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 1, 0x2Eu, 0u, YW_WIN_X11_DELETE));
  YW_TEST_ASSERT(1 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 1, 0x2Eu, YW_WIN_MOD_SHIFT,
                                                YW_WIN_X11_DELETE));
  YW_TEST_ASSERT(1 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 1, 0x24u, 0u, YW_WIN_X11_HOME));
  YW_TEST_ASSERT(1 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 1, 0x23u, 0u, YW_WIN_X11_END));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 1, 0x2Eu, YW_WIN_MOD_CTRL,
                                                YW_WIN_X11_DELETE));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 1, 0x24u, YW_WIN_MOD_ALT,
                                                YW_WIN_X11_HOME));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_EN, 0, 1, 0x2Eu, 0u, YW_WIN_X11_DELETE));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_EN, 0, 1, 0x24u, 0u, YW_WIN_X11_HOME));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_EN, 0, 1, 0x23u, 0u, YW_WIN_X11_END));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 1, 1, 0x2Eu, 0u, YW_WIN_X11_DELETE));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 1, 1, 0x24u, 0u, YW_WIN_X11_HOME));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 1, 1, 0x23u, 0u, YW_WIN_X11_END));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 0, 0x2Eu, 0u, YW_WIN_X11_DELETE));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 0, 0x2Eu, YW_WIN_MOD_SHIFT,
                                                YW_WIN_X11_DELETE));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 0, 0x24u, 0u, YW_WIN_X11_HOME));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 0, 0x23u, 0u, YW_WIN_X11_END));

  /* YW-021 (IME-02): Shift+Backspace 遗忘上一词条（无预编辑 ZH+CapsOff 吃下；普通/EN/CapsOn/组合键放行） */
  YW_TEST_ASSERT(1 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 0, 0x08u, YW_WIN_MOD_SHIFT,
                                                YW_WIN_X11_BACKSPACE));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 0, 0x08u, 0u,
                                                YW_WIN_X11_BACKSPACE));
  YW_TEST_ASSERT(1 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 1, 0x08u, 0u,
                                                YW_WIN_X11_BACKSPACE));
  YW_TEST_ASSERT(1 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 1, 0x08u, YW_WIN_MOD_SHIFT,
                                                YW_WIN_X11_BACKSPACE));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_EN, 0, 0, 0x08u, YW_WIN_MOD_SHIFT,
                                                YW_WIN_X11_BACKSPACE));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_EN, 0, 1, 0x08u, YW_WIN_MOD_SHIFT,
                                                YW_WIN_X11_BACKSPACE));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 1, 0, 0x08u, YW_WIN_MOD_SHIFT,
                                                YW_WIN_X11_BACKSPACE));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 1, 1, 0x08u, YW_WIN_MOD_SHIFT,
                                                YW_WIN_X11_BACKSPACE));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 0, 0x08u,
                                                YW_WIN_MOD_SHIFT | YW_WIN_MOD_CTRL,
                                                YW_WIN_X11_BACKSPACE));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 0, 0x08u,
                                                YW_WIN_MOD_SHIFT | YW_WIN_MOD_ALT,
                                                YW_WIN_X11_BACKSPACE));
  YW_TEST_ASSERT(0 == yw_win_tsf_should_eat_key(YW_WIN_LANG_ZH, 0, 0, 0x08u,
                                                YW_WIN_MOD_SHIFT | YW_WIN_MOD_META,
                                                YW_WIN_X11_BACKSPACE));
  return 0;
}

static int test_mod_resp_decode(void)
{
  uint8 au8Wire[512];
  dm_tlv_wr_st stWr;
  yw_shell_p1_mod_resp_st stMr;

  dm_tlv_wr_init(&stWr, au8Wire, sizeof(au8Wire));
  YW_TEST_ASSERT(0 == dm_tlv_put_u8(&stWr, YW_T_LANG, YW_WIN_LANG_EN));
  YW_TEST_ASSERT(0 == dm_tlv_put_u8(&stWr, YW_T_SHOW_CAPSULE, 1u));
  YW_TEST_ASSERT(0 == dm_tlv_put_u8(&stWr, YW_T_CAND_CLEAR, 1u));
  YW_TEST_ASSERT(0 == dm_tlv_put_u64(&stWr, YW_T_STATE_SEQ, 99u));
  YW_TEST_ASSERT(0 == dm_tlv_put_str(&stWr, YW_T_COMMIT_TEXT, "nihao"));

  YW_TEST_ASSERT(0 == yw_shell_p1_decode_mod_resp(au8Wire, dm_tlv_wr_len(&stWr), &stMr));
  YW_TEST_ASSERT(YW_WIN_LANG_EN == stMr.u8Lang);
  YW_TEST_ASSERT(1u == stMr.u8ShowCapsule);
  YW_TEST_ASSERT(1u == stMr.u8CandClear);
  YW_TEST_ASSERT(99u == stMr.u64StateSeq);
  YW_TEST_ASSERT(0 == strcmp(stMr.acCommit, "nihao"));
  return 0;
}

typedef struct yw_mock_ipc_io
{
  uint64 u64NowMs;
  int bServerUp;
  int bOpen;
  uint32 u32ConnectCalls;
  uint8 au8RespFrame[64];
  size_t uRespFrameLen;
  size_t uRespReadPos;
} yw_mock_ipc_io_st;

static int yw__mock_connect(dm_io void *pvOs, dm_in const char *pcEndpoint,
                            dm_in uint32 u32TimeoutMs)
{
  yw_mock_ipc_io_st *pstM = (yw_mock_ipc_io_st *)pvOs;
  (void)pcEndpoint;
  (void)u32TimeoutMs;
  pstM->u32ConnectCalls++;
  if (0 == pstM->bServerUp)
  {
    return DM_PLUG_ERR_NOT_CON;
  }
  pstM->bOpen = 1;
  pstM->uRespFrameLen = 0u;
  pstM->uRespReadPos = 0u;
  return DM_PLUG_OK;
}

static void yw__mock_close(dm_io void *pvOs)
{
  yw_mock_ipc_io_st *pstM = (yw_mock_ipc_io_st *)pvOs;
  pstM->bOpen = 0;
  pstM->uRespFrameLen = 0u;
  pstM->uRespReadPos = 0u;
  return;
}

static int yw__mock_write_all(dm_io void *pvOs, dm_in const yw_shell_write_io_st *pstW)
{
  yw_mock_ipc_io_st *pstM = (yw_mock_ipc_io_st *)pvOs;
  dm_frame_head_st stReqH;
  dm_frame_head_st stRespH;
  uint8 au8Tlv[8];
  size_t uTlvLen = 0u;

  if ((0 == pstM->bOpen) || (0 == pstM->bServerUp))
  {
    return DM_PLUG_ERR_NOT_CON;
  }
  if ((NULL == pstW->pvHead) || (pstW->uHeadLen < DM_FRAME_HEAD) ||
      (0 != dm_frame_get((const uint8 *)pstW->pvHead, &stReqH)))
  {
    return DM_PLUG_ERR_WIRE;
  }
  uTlvLen = yw_shell_p1_enc_tlv_u8(au8Tlv, sizeof(au8Tlv), YW_T_LANG, YW_WIN_LANG_ZH);
  memset(&stRespH, 0, sizeof(stRespH));
  stRespH.u16Magic = DM_FRAME_MAGIC;
  stRespH.u8Ver = DM_FRAME_VER;
  stRespH.u8Hlen = DM_FRAME_HLEN_MIN;
  stRespH.u8Type = DM_FRAME_T_RESP;
  stRespH.u.stResp.i32Status = 0;
  stRespH.u.stResp.u32ReqID = stReqH.u.stReq.u32ReqID;
  stRespH.u32Len = (uint32)uTlvLen;
  (void)dm_frame_put(pstM->au8RespFrame, &stRespH);
  memcpy(pstM->au8RespFrame + DM_FRAME_HEAD, au8Tlv, uTlvLen);
  pstM->uRespFrameLen = DM_FRAME_HEAD + uTlvLen;
  pstM->uRespReadPos = 0u;
  return DM_PLUG_OK;
}

static int yw__mock_poll_read(dm_io void *pvOs, dm_out uint8 *pu8Buf, dm_in size_t uCap,
                              dm_in uint32 u32TimeoutMs, dm_out size_t *puRead)
{
  yw_mock_ipc_io_st *pstM = (yw_mock_ipc_io_st *)pvOs;
  size_t uRem = 0u;
  size_t uTake = 0u;

  (void)u32TimeoutMs;
  if (NULL != puRead)
  {
    *puRead = 0u;
  }
  if ((0 == pstM->bOpen) || (0 == pstM->bServerUp))
  {
    return DM_PLUG_ERR_NOT_CON;
  }
  if (pstM->uRespReadPos >= pstM->uRespFrameLen)
  {
    return DM_PLUG_ERR_TIMEOUT;
  }
  uRem = pstM->uRespFrameLen - pstM->uRespReadPos;
  uTake = (uRem < uCap) ? uRem : uCap;
  memcpy(pu8Buf, pstM->au8RespFrame + pstM->uRespReadPos, uTake);
  pstM->uRespReadPos += uTake;
  if (NULL != puRead)
  {
    *puRead = uTake;
  }
  return DM_PLUG_OK;
}

static uint64 yw__mock_mono_ms(dm_io void *pvOs)
{
  return ((yw_mock_ipc_io_st *)pvOs)->u64NowMs;
}

/* YW-019: 验证 yw_shell_ipc_call 进入 FAIL_OPEN 后，退避期内零连接、退避期满自动重连恢复 */
static int test_ipc_fail_open_recovery(void)
{
  yw_mock_ipc_io_st stMock;
  yw_shell_io_ops_st stIo;
  yw_shell_ipc_opt_st stOpt;
  yw_shell_ipc_t *pstIpc = NULL;
  yw_shell_rpc_io_st stRpc;
  uint8 au8Resp[64];
  uint32 u32BeforeBackoff = 0u;

  memset(&stMock, 0, sizeof(stMock));
  stMock.u64NowMs = 1000u;
  stMock.bServerUp = 0;

  memset(&stIo, 0, sizeof(stIo));
  stIo.pfConnect = yw__mock_connect;
  stIo.pfClose = yw__mock_close;
  stIo.pfWriteAll = yw__mock_write_all;
  stIo.pfPollRead = yw__mock_poll_read;
  stIo.pfMonoMs = yw__mock_mono_ms;
  stIo.pvOs = &stMock;

  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pcEndpoint = "\\\\.\\pipe\\yiwei_test_mock";
  stOpt.u8ClientOs = (uint8)YW_CLIENT_OS_WINDOWS;
  stOpt.u8ClientRole = (uint8)YW_CLIENT_ROLE_IME_SHELL;
  stOpt.pstIo = &stIo;

  pstIpc = yw_shell_ipc_create(&stOpt);
  YW_TEST_ASSERT(NULL != pstIpc);

  /* 1. 服务端宕机期间发起调用 -> 熔断进入 YW_IPC_ST_FAIL_OPEN */
  memset(&stRpc, 0, sizeof(stRpc));
  stRpc.u16OpID = (uint16)YW_OP_IME_SYNC_SNAPSHOT;
  stRpc.pu8RespBuf = au8Resp;
  stRpc.uRespCap = sizeof(au8Resp);
  stRpc.u32TimeoutMs = 80u;
  YW_TEST_ASSERT(DM_PLUG_OK != yw_shell_ipc_call(pstIpc, &stRpc));
  YW_TEST_ASSERT(YW_IPC_ST_FAIL_OPEN == yw_shell_ipc_state_get(pstIpc));

  /* 2. 退避窗内 (<500ms) 发起探测：O(1) 快退、零重连调用 */
  u32BeforeBackoff = stMock.u32ConnectCalls;
  stMock.u64NowMs += 200u;
  stMock.bServerUp = 1;
  YW_TEST_ASSERT(DM_PLUG_ERR_NOT_CON == yw_shell_ipc_call(pstIpc, &stRpc));
  YW_TEST_ASSERT(u32BeforeBackoff == stMock.u32ConnectCalls);
  YW_TEST_ASSERT(YW_IPC_ST_FAIL_OPEN == yw_shell_ipc_state_get(pstIpc));

  /* 3. 退避窗到期 (>=500ms) 且服务端恢复：单次调用立即重连并恢复 YW_IPC_ST_CONNECTED */
  stMock.u64NowMs += YW_SHELL_BACKOFF_MIN_MS;
  YW_TEST_ASSERT(DM_PLUG_OK == yw_shell_ipc_call(pstIpc, &stRpc));
  YW_TEST_ASSERT(0 == stRpc.i32RespStatus);
  YW_TEST_ASSERT(stMock.u32ConnectCalls == (u32BeforeBackoff + 1u));
  YW_TEST_ASSERT(YW_IPC_ST_CONNECTED == yw_shell_ipc_state_get(pstIpc));

  yw_shell_ipc_destroy(pstIpc);
  return 0;
}

/* YW-016: 验证纯 C Shift 单击状态机（左右 Shift/自动连发/Shift+A/L+R 重叠/超 400ms/鼠标点/CapsLock） */
static int test_shift_tap_fsm(void)
{
  yw_win_shift_fsm_st stFsm;
  uint32 u32Dur = 0u;

  yw_win_shift_fsm_init(&stFsm);

  /* 1. 左 Shift 单击 (<400ms) -> TAP_L */
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA0u, 0x2Au, 0, 1000u, 0, &u32Dur));
  YW_TEST_ASSERT(YW_SHIFT_ACT_TAP_L ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA0u, 0x2Au, 1, 1120u, 0, &u32Dur));
  YW_TEST_ASSERT(120u == u32Dur);

  /* 2. 右 Shift 单击 (<400ms) + 中途连发不重置按下时间 -> TAP_R */
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA1u, 0x36u, 0, 2000u, 0, &u32Dur));
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA1u, 0x36u, 0, 2150u, 0, &u32Dur));
  YW_TEST_ASSERT(YW_SHIFT_ACT_TAP_R ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA1u, 0x36u, 1, 2260u, 0, &u32Dur));
  YW_TEST_ASSERT(260u == u32Dur);

  /* 3. Shift + A 组合键置脏 -> 不触发单击 */
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA0u, 0x2Au, 0, 3000u, 0, &u32Dur));
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, (uint32)'A', 0x1Eu, 0, 3040u, 0, &u32Dur));
  YW_TEST_ASSERT(1 == stFsm.bDirty);
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, (uint32)'A', 0x1Eu, 1, 3080u, 0, &u32Dur));
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA0u, 0x2Au, 1, 3120u, 0, &u32Dur));

  /* 4. 左右 Shift 重叠 -> 置脏不触发 */
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA0u, 0x2Au, 0, 4000u, 0, &u32Dur));
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA1u, 0x36u, 0, 4050u, 0, &u32Dur));
  YW_TEST_ASSERT(1 == stFsm.bDirty);
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA1u, 0x36u, 1, 4100u, 0, &u32Dur));
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA0u, 0x2Au, 1, 4150u, 0, &u32Dur));

  /* 5. 长按 >=YW_WIN_SHIFT_TAP_MAX_MS -> 不触发 */
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA0u, 0x2Au, 0, 5000u, 0, &u32Dur));
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE == yw_win_shift_fsm_feed(
                                          &stFsm, 0xA0u, 0x2Au, 1,
                                          5000u + (uint64)YW_WIN_SHIFT_TAP_MAX_MS, 0, &u32Dur));

  /* 6. Shift + 鼠标点击 (bMouseClicked=1) -> 不触发 */
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA0u, 0x2Au, 0, 6000u, 0, &u32Dur));
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA0u, 0x2Au, 1, 6100u, 1, &u32Dur));

  /* 7. CapsLock 首次按下触发，自动连发忽略，抬起后再按再次触发 */
  YW_TEST_ASSERT(YW_SHIFT_ACT_CAPS_DOWN ==
                 yw_win_shift_fsm_feed(&stFsm, 0x14u, 0x3Au, 0, 7000u, 0, &u32Dur));
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0x14u, 0x3Au, 0, 7050u, 0, &u32Dur));
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0x14u, 0x3Au, 1, 7100u, 0, &u32Dur));
  YW_TEST_ASSERT(YW_SHIFT_ACT_CAPS_DOWN ==
                 yw_win_shift_fsm_feed(&stFsm, 0x14u, 0x3Au, 0, 7200u, 0, &u32Dur));
  return 0;
}

/* YW-024: FKey / Combo 1:1 Mac 双模式（短按免提锁、长按 >=350ms 松手停录、连发防误停、停录再按留原话） */
static int test_fkey_and_combo_dual_mode(void)
{
  yw_shell_hk_fsm_st stFsm;
  yw_shell_hotkey_st stHk;
  int bCons = 0;

  /* 1. F5 长按 >= 350ms 松手停录（含自动连发不误停） */
  yw_shell_hotkey_init_default(&stHk);
  stHk.u8Kind = (uint8)YW_SHELL_HK_FKEY;
  stHk.u16Keycode = (uint16)(YW_SHELL_KEY_F1 + 4u); /* F5 */
  stHk.u32ModMask = 0u;
  yw_shell_hk_fsm_init(&stFsm, &stHk);

  YW_TEST_ASSERT(YW_HK_ACT_START_HOLD ==
                 yw__test_hk_feed_vk(&stFsm, 0x74u, 0, 0, 0, 0u, 1000u, &bCons));
  YW_TEST_ASSERT(1 == bCons);
  YW_TEST_ASSERT(1 == stFsm.bVoiceActive);
  YW_TEST_ASSERT(0 == stFsm.bVoiceLocked);
  /* OS 自动连发 -> 消费但返回 NONE */
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x74u, 0, 0, 0, 0u, 1250u, &bCons));
  YW_TEST_ASSERT(1 == bCons);
  YW_TEST_ASSERT(1 == stFsm.bVoiceActive);
  /* 按住 420ms 松手 -> STOP */
  YW_TEST_ASSERT(YW_HK_ACT_STOP ==
                 yw__test_hk_feed_vk(&stFsm, 0x74u, 0, 1, 0, 0u, 1420u, &bCons));
  YW_TEST_ASSERT(0 == stFsm.bVoiceActive);
  YW_TEST_ASSERT(0 == stFsm.bVoiceLocked);

  /* 2. F5 短按 (<350ms) 自动进免提锁，再按一次停录且松手抑制 */
  YW_TEST_ASSERT(YW_HK_ACT_START_HOLD ==
                 yw__test_hk_feed_vk(&stFsm, 0x74u, 0, 0, 0, 0u, 2000u, &bCons));
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x74u, 0, 1, 0, 0u, 2120u, &bCons));
  YW_TEST_ASSERT(1 == stFsm.bVoiceActive);
  YW_TEST_ASSERT(1 == stFsm.bVoiceLocked);
  YW_TEST_ASSERT(YW_HK_ACT_STOP ==
                 yw__test_hk_feed_vk(&stFsm, 0x74u, 0, 0, 0, 0u, 2500u, &bCons));
  YW_TEST_ASSERT(1 == stFsm.bSuppressNextUp);
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x74u, 0, 1, 0, 0u, 2560u, &bCons));
  YW_TEST_ASSERT(0 == stFsm.bSuppressNextUp);

  /* 3. Combo Ctrl+Alt+Space 长按松手停录 + ASR 停录中再按返回 KEEP_PARTIAL */
  yw_shell_hotkey_init_default(&stHk);
  stHk.u8Kind = (uint8)YW_SHELL_HK_COMBO;
  stHk.u16Keycode = YW_SHELL_KEY_SPACE;
  stHk.u32ModMask = YW_WIN_MOD_CTRL | YW_WIN_MOD_ALT;
  yw_shell_hk_fsm_init(&stFsm, &stHk);

  YW_TEST_ASSERT(YW_HK_ACT_START_HOLD ==
                 yw__test_hk_feed_vk(&stFsm, 0x20u, 0, 0, 0, YW_WIN_MOD_CTRL | YW_WIN_MOD_ALT,
                                    3000u, &bCons));
  YW_TEST_ASSERT(YW_HK_ACT_STOP ==
                 yw__test_hk_feed_vk(&stFsm, 0x20u, 0, 1, 0, YW_WIN_MOD_CTRL | YW_WIN_MOD_ALT,
                                    3400u, &bCons));
  yw_shell_hk_fsm_set_stopping(&stFsm, 1);
  YW_TEST_ASSERT(YW_HK_ACT_KEEP_PARTIAL ==
                 yw__test_hk_feed_vk(&stFsm, 0x20u, 0, 0, 0, YW_WIN_MOD_CTRL | YW_WIN_MOD_ALT,
                                    3500u, &bCons));
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x20u, 0, 1, 0, YW_WIN_MOD_CTRL | YW_WIN_MOD_ALT,
                                    3550u, &bCons));
  return 0;
}

/* YW-024 P1 回归：FKey/Combo 普通主键 KeyDown+KeyUp 全放行；真热键先松修饰键再松主键正常消费并停录/锁定 */
static int test_fkey_combo_unmatched_keyup_passthrough(void)
{
  yw_shell_hk_fsm_st stFsm;
  yw_shell_hotkey_st stHk;
  int bCons = 0;

  /* 1. FKey (F5): 携带修饰键 Ctrl+F5 / Alt+F5 的 KeyDown + KeyUp 均不消费 */
  yw_shell_hotkey_init_default(&stHk);
  stHk.u8Kind = (uint8)YW_SHELL_HK_FKEY;
  stHk.u16Keycode = (uint16)(YW_SHELL_KEY_F1 + 4u); /* F5 */
  stHk.u32ModMask = 0u;
  yw_shell_hk_fsm_init(&stFsm, &stHk);

  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x74u, 0, 0, 0, YW_WIN_MOD_CTRL, 1000u, &bCons));
  YW_TEST_ASSERT(0 == bCons);
  YW_TEST_ASSERT(0 == stFsm.bHkDown);
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x74u, 0, 1, 0, YW_WIN_MOD_CTRL, 1080u, &bCons));
  YW_TEST_ASSERT(0 == bCons);
  YW_TEST_ASSERT(0 == stFsm.bVoiceActive);

  /* F5 正常按下后，即便松手时临时按了其他修饰键，KeyUp 仍凭 bHkDown 正确消费并停录 */
  YW_TEST_ASSERT(YW_HK_ACT_START_HOLD ==
                 yw__test_hk_feed_vk(&stFsm, 0x74u, 0, 0, 0, 0u, 1500u, &bCons));
  YW_TEST_ASSERT(1 == bCons);
  YW_TEST_ASSERT(1 == stFsm.bHkDown);
  YW_TEST_ASSERT(YW_HK_ACT_STOP ==
                 yw__test_hk_feed_vk(&stFsm, 0x74u, 0, 1, 0, YW_WIN_MOD_SHIFT, 1950u, &bCons));
  YW_TEST_ASSERT(1 == bCons);
  YW_TEST_ASSERT(0 == stFsm.bHkDown);
  YW_TEST_ASSERT(0 == stFsm.bVoiceActive);

  /* 2. Combo (Ctrl+Shift+V): 普通打字 V 与 Ctrl+V 粘贴的 KeyDown + KeyUp 均不消费 */
  yw_shell_hotkey_init_default(&stHk);
  stHk.u8Kind = (uint8)YW_SHELL_HK_COMBO;
  stHk.u16Keycode = (uint16)'v';
  stHk.u32ModMask = YW_WIN_MOD_CTRL | YW_WIN_MOD_SHIFT;
  yw_shell_hk_fsm_init(&stFsm, &stHk);

  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, (uint32)'V', 0, 0, 0, 0u, 2000u, &bCons));
  YW_TEST_ASSERT(0 == bCons);
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, (uint32)'V', 0, 1, 0, 0u, 2060u, &bCons));
  YW_TEST_ASSERT(0 == bCons);

  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, (uint32)'V', 0, 0, 0, YW_WIN_MOD_CTRL, 2200u, &bCons));
  YW_TEST_ASSERT(0 == bCons);
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, (uint32)'V', 0, 1, 0, YW_WIN_MOD_CTRL, 2260u, &bCons));
  YW_TEST_ASSERT(0 == bCons);
  YW_TEST_ASSERT(0 == stFsm.bVoiceActive);

  /* 3. 真热键 Ctrl+Shift+V 按下后先松修饰键 (u32Mods=0) 再松 V：短按进免提锁 */
  YW_TEST_ASSERT(YW_HK_ACT_START_HOLD ==
                 yw__test_hk_feed_vk(&stFsm, (uint32)'V', 0, 0, 0,
                                    YW_WIN_MOD_CTRL | YW_WIN_MOD_SHIFT, 3000u, &bCons));
  YW_TEST_ASSERT(1 == bCons);
  YW_TEST_ASSERT(1 == stFsm.bHkDown);
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, (uint32)'V', 0, 1, 0, 0u, 3120u, &bCons));
  YW_TEST_ASSERT(1 == bCons);
  YW_TEST_ASSERT(0 == stFsm.bHkDown);
  YW_TEST_ASSERT(1 == stFsm.bVoiceActive);
  YW_TEST_ASSERT(1 == stFsm.bVoiceLocked);

  /* 再按 Ctrl+Shift+V 停录，且先松修饰键再松 V 的抑制 KeyUp 同样正确消费 */
  YW_TEST_ASSERT(YW_HK_ACT_STOP ==
                 yw__test_hk_feed_vk(&stFsm, (uint32)'V', 0, 0, 0,
                                    YW_WIN_MOD_CTRL | YW_WIN_MOD_SHIFT, 3500u, &bCons));
  YW_TEST_ASSERT(1 == bCons);
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, (uint32)'V', 0, 1, 0, 0u, 3580u, &bCons));
  YW_TEST_ASSERT(1 == bCons);
  YW_TEST_ASSERT(0 == stFsm.bHkDown);
  YW_TEST_ASSERT(0 == stFsm.bVoiceActive);

  /* 4. 真热键 Ctrl+Shift+V 长按 >=350ms 后先松修饰键 (u32Mods=0) 再松 V：正确消费并停录 */
  YW_TEST_ASSERT(YW_HK_ACT_START_HOLD ==
                 yw__test_hk_feed_vk(&stFsm, (uint32)'V', 0, 0, 0,
                                    YW_WIN_MOD_CTRL | YW_WIN_MOD_SHIFT, 4000u, &bCons));
  YW_TEST_ASSERT(1 == bCons);
  YW_TEST_ASSERT(YW_HK_ACT_STOP ==
                 yw__test_hk_feed_vk(&stFsm, (uint32)'V', 0, 1, 0, 0u, 4420u, &bCons));
  YW_TEST_ASSERT(1 == bCons);
  YW_TEST_ASSERT(0 == stFsm.bHkDown);
  YW_TEST_ASSERT(0 == stFsm.bVoiceActive);

  /* 结束后普通 V 按键仍 100% 放行 */
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, (uint32)'V', 0, 0, 0, 0u, 4600u, &bCons));
  YW_TEST_ASSERT(0 == bCons);
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, (uint32)'V', 0, 1, 0, 0u, 4660u, &bCons));
  YW_TEST_ASSERT(0 == bCons);
  return 0;
}

/* YW-022 (SET-01): 组合语音热键按松录制状态机单测（单修饰/组合键/F键/单Shift拒收/Esc取消） */
static int test_hotkey_recorder_fsm(void)
{
  yw_hk_rec_fsm_st stRec;
  yw_shell_hotkey_st stOut;
  wchar_t awFmt[48];

  yw_hk_rec_init(&stRec);

  /* 1. 按下右 Alt 挂起 -> 松开确认 YW_SHELL_HK_SINGLE_MOD */
  yw_hk_rec_begin(&stRec);
  YW_TEST_ASSERT(YW_HK_REC_HINT ==
                 yw_hk_rec_feed_key(&stRec, 0xA5u, 1, 0, 0, YW_WIN_MOD_ALT, &stOut));
  YW_TEST_ASSERT(YW_SHELL_KEY_RALT == stRec.u16PendingSingleMod);
  YW_TEST_ASSERT(YW_HK_REC_COMMIT ==
                 yw_hk_rec_feed_key(&stRec, 0xA5u, 1, 1, 0, YW_WIN_MOD_ALT, &stOut));
  YW_TEST_ASSERT(YW_SHELL_HK_SINGLE_MOD == stOut.u8Kind);
  YW_TEST_ASSERT(YW_SHELL_KEY_RALT == stOut.u16Keycode);
  YW_TEST_ASSERT(0 == stRec.bActive);

  /* 2. 按住 Ctrl + Alt 再按 V -> 立即提交 YW_SHELL_HK_COMBO */
  yw_hk_rec_begin(&stRec);
  YW_TEST_ASSERT(YW_HK_REC_HINT ==
                 yw_hk_rec_feed_key(&stRec, 0xA2u, 0, 0, 0, YW_WIN_MOD_CTRL, &stOut));
  YW_TEST_ASSERT(YW_HK_REC_HINT ==
                 yw_hk_rec_feed_key(&stRec, 0xA4u, 0, 0, 0, YW_WIN_MOD_CTRL | YW_WIN_MOD_ALT,
                                    &stOut));
  YW_TEST_ASSERT(YW_HK_REC_COMMIT ==
                 yw_hk_rec_feed_key(&stRec, (uint32)'V', 0, 0, 0, YW_WIN_MOD_CTRL | YW_WIN_MOD_ALT,
                                    &stOut));
  YW_TEST_ASSERT(YW_SHELL_HK_COMBO == stOut.u8Kind);
  YW_TEST_ASSERT((uint16)'v' == stOut.u16Keycode);
  YW_TEST_ASSERT((YW_WIN_MOD_CTRL | YW_WIN_MOD_ALT) == stOut.u32ModMask);
  yw_tray_format_hotkey(&stOut, awFmt, 48u);
  YW_TEST_ASSERT(0 == wcscmp(awFmt, L"Ctrl+Alt+V"));

  /* 3. 单独按 F6 -> 立即提交 YW_SHELL_HK_FKEY */
  yw_hk_rec_begin(&stRec);
  YW_TEST_ASSERT(YW_HK_REC_COMMIT == yw_hk_rec_feed_key(&stRec, 0x75u, 0, 0, 0, 0u, &stOut));
  YW_TEST_ASSERT(YW_SHELL_HK_FKEY == stOut.u8Kind);
  YW_TEST_ASSERT((uint16)(YW_SHELL_KEY_F1 + 5u) == stOut.u16Keycode);

  /* 4. 单独按 Shift 松开 -> 拒收并保持录制态；随后按 Esc 取消 */
  yw_hk_rec_begin(&stRec);
  YW_TEST_ASSERT(YW_HK_REC_HINT ==
                 yw_hk_rec_feed_key(&stRec, 0xA0u, 0, 0, 0, YW_WIN_MOD_SHIFT, &stOut));
  YW_TEST_ASSERT(YW_HK_REC_HINT ==
                 yw_hk_rec_feed_key(&stRec, 0xA0u, 0, 1, 0, YW_WIN_MOD_SHIFT, &stOut));
  YW_TEST_ASSERT(1 == stRec.bActive);
  YW_TEST_ASSERT(YW_HK_REC_CANCEL == yw_hk_rec_feed_key(&stRec, 0x1Bu, 0, 0, 0, 0u, &stOut));
  YW_TEST_ASSERT(0 == stRec.bActive);
  return 0;
}

static int test_remote_asr_security(void)
{
  wchar_t awErr[160];
  char acEnc[YW_REMOTE_ASR_KEY_ENC_MAX];
  char acDec[YW_REMOTE_ASR_KEY_MAX];
  char acRes[YW_REMOTE_ASR_KEY_ENC_MAX];
  char acLongKey[YW_REMOTE_ASR_KEY_MAX + 8u];
  yw_remote_asr_cfg_st stBadCfg;

  /* 1. URL 安全校验（与 Core yw_plat_http_check_asr_url 100% 同构） */
  YW_TEST_ASSERT(0 == yw_tray_remote_asr_validate_url("http://010.8.8.8/v1/audio/transcriptions",
                                                      awErr, 160u));
  YW_TEST_ASSERT(0 == yw_tray_remote_asr_validate_url("http://@127.0.0.1/v1/audio/transcriptions",
                                                      awErr, 160u));
  YW_TEST_ASSERT(0 == yw_tray_remote_asr_validate_url("https://@api.openai.com/v1/audio/transcriptions",
                                                      awErr, 160u));
  YW_TEST_ASSERT(0 == yw_tray_remote_asr_validate_url("http://[::1]:8765/v1/audio/transcriptions",
                                                      awErr, 160u));
  YW_TEST_ASSERT(0 == yw_tray_remote_asr_validate_url("http://192.168.evil.com/v1/audio/transcriptions",
                                                      awErr, 160u));
  YW_TEST_ASSERT(0 == yw_tray_remote_asr_validate_url("http://172.32.0.1/v1/audio/transcriptions",
                                                      awErr, 160u));
  YW_TEST_ASSERT(0 == yw_tray_remote_asr_validate_url("http://api.openai.com/v1/audio/transcriptions",
                                                      awErr, 160u));
  YW_TEST_ASSERT(0 == yw_tray_remote_asr_validate_url("HTTP://192.168.1.100:8000/v1/audio/transcriptions",
                                                      awErr, 160u));
  YW_TEST_ASSERT(0 == yw_tray_remote_asr_validate_url("http://192.168.1.100/a\r\nb", awErr, 160u));
  YW_TEST_ASSERT(1 == yw_tray_remote_asr_validate_url(
                          "http://192.168.1.100:8000/v1/audio/transcriptions", awErr, 160u));
  YW_TEST_ASSERT(1 == yw_tray_remote_asr_validate_url("http://localhost:8765/v1/audio/transcriptions",
                                                      awErr, 160u));
  YW_TEST_ASSERT(1 == yw_tray_remote_asr_validate_url("http://mac.local:8765/v1/audio/transcriptions",
                                                      awErr, 160u));
  YW_TEST_ASSERT(1 == yw_tray_remote_asr_validate_url(
                          "https://api.openai.com/v1/audio/transcriptions", awErr, 160u));

  /* 2. API Key CRLF 注入与 511B 上限校验 */
  YW_TEST_ASSERT(0 == yw_tray_remote_asr_validate_api_key("sk-test-dummy\r\nX-Inject: 1", awErr, 160u));
  YW_TEST_ASSERT(0 == yw_tray_remote_asr_validate_api_key("sk-test-dummy\tval", awErr, 160u));
  memset(acLongKey, 'k', YW_REMOTE_ASR_KEY_MAX);
  acLongKey[YW_REMOTE_ASR_KEY_MAX] = '\0';
  YW_TEST_ASSERT(0 == yw_tray_remote_asr_validate_api_key(acLongKey, awErr, 160u));
  acLongKey[YW_REMOTE_ASR_KEY_MAX - 1u] = '\0';
  YW_TEST_ASSERT(1 == yw_tray_remote_asr_validate_api_key(acLongKey, awErr, 160u));

  /* 3. DPAPI 加密/解密互解且不含明文 */
  YW_TEST_ASSERT(1 == yw_tray_remote_asr_protect_key("sk-test-dummy-0005", acEnc,
                                                     sizeof(acEnc)));
  YW_TEST_ASSERT(0 == strncmp(acEnc, "dpapi:", 6u));
  YW_TEST_ASSERT(NULL == strstr(acEnc, "sk-test-dummy-0005"));
  YW_TEST_ASSERT(1 == yw_tray_remote_asr_unprotect_key(acEnc, acDec, sizeof(acDec)));
  YW_TEST_ASSERT(0 == strcmp(acDec, "sk-test-dummy-0005"));

  /* 4. 换 origin 绝不继承旧云端 Key；同 origin 留空沿用；显式清除清空 */
  YW_TEST_ASSERT(1 == yw_tray_remote_asr_resolve_key_enc(
                          "https://api.openai.com/v1/audio/transcriptions",
                          "https://api.openai.com/v1/audio/translations", acEnc, "", 0, acRes,
                          sizeof(acRes), awErr, 160u));
  YW_TEST_ASSERT(0 == strcmp(acRes, acEnc));

  YW_TEST_ASSERT(1 == yw_tray_remote_asr_resolve_key_enc(
                          "https://api.openai.com/v1/audio/transcriptions",
                          "http://192.168.1.100:8000/v1/audio/transcriptions", acEnc, "", 0, acRes,
                          sizeof(acRes), awErr, 160u));
  YW_TEST_ASSERT('\0' == acRes[0]);

  YW_TEST_ASSERT(1 == yw_tray_remote_asr_resolve_key_enc(
                          "https://api.openai.com/v1/audio/transcriptions",
                          "https://api.openai.com/v1/audio/transcriptions", acEnc, "", 1, acRes,
                          sizeof(acRes), awErr, 160u));
  YW_TEST_ASSERT('\0' == acRes[0]);

  /* 5. yw_tray_remote_asr_save 入口硬守卫：拒收明文 Key 与公网 http:// */
  yw_tray_remote_asr_cfg_defaults(&stBadCfg);
  stBadCfg.bEnabled = 1;
  (void)snprintf(stBadCfg.acEndpointUrl, sizeof(stBadCfg.acEndpointUrl),
                 "https://api.openai.com/v1/audio/transcriptions");
  (void)snprintf(stBadCfg.acApiKeyEnc, sizeof(stBadCfg.acApiKeyEnc), "sk-test-dummy-0006");
  YW_TEST_ASSERT(0 == yw_tray_remote_asr_save(&stBadCfg));

  yw_tray_remote_asr_cfg_defaults(&stBadCfg);
  stBadCfg.bEnabled = 1;
  (void)snprintf(stBadCfg.acEndpointUrl, sizeof(stBadCfg.acEndpointUrl),
                 "http://api.openai.com/v1/audio/transcriptions");
  YW_TEST_ASSERT(0 == yw_tray_remote_asr_save(&stBadCfg));

  /* 6. YW-029: partial_model 无损读写、CRLF/控制字符清洗、长度上限及旧版缺省兼容 */
  {
    wchar_t awTmpDir[MAX_PATH] = {0};
    wchar_t awTmpFile[MAX_PATH + 64] = {0};
    yw_remote_asr_cfg_st stSaveCfg;
    yw_remote_asr_cfg_st stLoadCfg;
    HANDLE hLegacy = INVALID_HANDLE_VALUE;
    DWORD dwWr = 0u;
    const char *pcLegacy =
        "{\"enabled\":true,\"endpoint_url\":\"http://192.168.1.100:8000/v1/audio/transcriptions\","
        "\"model\":\"qwen3-asr-0.6b-yiwei\",\"api_key_enc\":\"\",\"timeout_ms\":8000,"
        "\"fallback_local\":true}";

    YW_TEST_ASSERT(GetTempPathW(MAX_PATH, awTmpDir) > 0u);
    (void)_snwprintf(awTmpFile, (sizeof(awTmpFile) / sizeof(awTmpFile[0])),
                     L"%lsyiwei_test_rasr_029_%lu.json", awTmpDir,
                     (unsigned long)GetCurrentProcessId());
    awTmpFile[(sizeof(awTmpFile) / sizeof(awTmpFile[0])) - 1u] = L'\0';

    yw_tray_remote_asr_cfg_defaults(&stSaveCfg);
    stSaveCfg.bEnabled = 1;
    (void)snprintf(stSaveCfg.acEndpointUrl, sizeof(stSaveCfg.acEndpointUrl),
                   "http://192.168.1.100:8000/v1/audio/transcriptions");
    (void)snprintf(stSaveCfg.acModel, sizeof(stSaveCfg.acModel), "qwen3-asr-0.6b-yiwei");
    (void)snprintf(stSaveCfg.acPartialModel, sizeof(stSaveCfg.acPartialModel), "sensevoice-small");
    (void)snprintf(stSaveCfg.acApiKeyEnc, sizeof(stSaveCfg.acApiKeyEnc), "%s", acEnc);
    YW_TEST_ASSERT(1 == yw_tray_remote_asr_save_file(awTmpFile, &stSaveCfg));
    YW_TEST_ASSERT(1 == yw_tray_remote_asr_load_file(awTmpFile, &stLoadCfg));
    YW_TEST_ASSERT(0 == strcmp(stLoadCfg.acModel, "qwen3-asr-0.6b-yiwei"));
    YW_TEST_ASSERT(0 == strcmp(stLoadCfg.acPartialModel, "sensevoice-small"));
    YW_TEST_ASSERT(0 == strcmp(stLoadCfg.acApiKeyEnc, acEnc));

    /* CRLF 与控制字符清洗 */
    (void)snprintf(stSaveCfg.acPartialModel, sizeof(stSaveCfg.acPartialModel),
                   "sense\r\nvoice\x07-small");
    YW_TEST_ASSERT(1 == yw_tray_remote_asr_save_file(awTmpFile, &stSaveCfg));
    YW_TEST_ASSERT(1 == yw_tray_remote_asr_load_file(awTmpFile, &stLoadCfg));
    YW_TEST_ASSERT(0 == strcmp(stLoadCfg.acPartialModel, "sense  voice-small"));
    YW_TEST_ASSERT(NULL == strchr(stLoadCfg.acPartialModel, '\r'));
    YW_TEST_ASSERT(NULL == strchr(stLoadCfg.acPartialModel, '\n'));

    /* 缺省旧 JSON 加载时 partial_model 安全为空串 */
    hLegacy = CreateFileW(awTmpFile, GENERIC_WRITE, 0u, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                          NULL);
    YW_TEST_ASSERT(INVALID_HANDLE_VALUE != hLegacy);
    YW_TEST_ASSERT(WriteFile(hLegacy, pcLegacy, (DWORD)strlen(pcLegacy), &dwWr, NULL));
    (void)CloseHandle(hLegacy);
    YW_TEST_ASSERT(1 == yw_tray_remote_asr_load_file(awTmpFile, &stLoadCfg));
    YW_TEST_ASSERT(0 == strcmp(stLoadCfg.acModel, "qwen3-asr-0.6b-yiwei"));
    YW_TEST_ASSERT('\0' == stLoadCfg.acPartialModel[0]);

    (void)DeleteFileW(awTmpFile);
  }
  return 0;
}

/* YW-032: 停止态 (bVoiceStopping=1) 防过期 YW_VST_REC 心跳回冲 + IDLE/新 utter_id 正常复位 */
static int test_yw032_stopping_stale_rec_guard(void)
{
  yw_shell_hk_fsm_st stFsm;
  yw_shell_hotkey_st stHk;
  int bCons = 0;

  /* 1. FKey (F5) 免提锁停录后进入 stopping 态：同轮/旧轮/0 utter_id 的 REC 心跳均不得回冲 */
  yw_shell_hotkey_init_default(&stHk);
  stHk.u8Kind = (uint8)YW_SHELL_HK_FKEY;
  stHk.u16Keycode = (uint16)(YW_SHELL_KEY_F1 + 4u); /* F5 */
  stHk.u32ModMask = 0u;
  yw_shell_hk_fsm_init(&stFsm, &stHk);

  YW_TEST_ASSERT(YW_HK_ACT_START_HOLD ==
                 yw__test_hk_feed_vk(&stFsm, 0x74u, 0, 0, 0, 0u, 1000u, &bCons));
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x74u, 0, 1, 0, 0u, 1100u, &bCons));
  YW_TEST_ASSERT(1 == yw_shell_hk_fsm_on_voice_state(&stFsm, (uint8)YW_WIN_VST_REC, 10u, 10u));
  YW_TEST_ASSERT(1 == stFsm.bVoiceActive);
  YW_TEST_ASSERT(0 == stFsm.bVoiceStopping);

  /* 再按一次 F5 -> STOP，外壳进入 stopping 态 */
  YW_TEST_ASSERT(YW_HK_ACT_STOP ==
                 yw__test_hk_feed_vk(&stFsm, 0x74u, 0, 0, 0, 0u, 1400u, &bCons));
  yw_shell_hk_fsm_set_stopping(&stFsm, 1);
  YW_TEST_ASSERT(0 == stFsm.bVoiceActive);
  YW_TEST_ASSERT(1 == stFsm.bVoiceStopping);

  /* 过期在途 REC 心跳（同 utter_id=10、旧 utter_id=9、未带 utter_id=0）全部拒收，状态纹丝不动 */
  YW_TEST_ASSERT(0 == yw_shell_hk_fsm_on_voice_state(&stFsm, (uint8)YW_WIN_VST_REC, 10u, 10u));
  YW_TEST_ASSERT(1 == stFsm.bVoiceStopping);
  YW_TEST_ASSERT(0 == stFsm.bVoiceActive);
  YW_TEST_ASSERT(0 == yw_shell_hk_fsm_on_voice_state(&stFsm, (uint8)YW_WIN_VST_REC, 10u, 9u));
  YW_TEST_ASSERT(1 == stFsm.bVoiceStopping);
  YW_TEST_ASSERT(0 == stFsm.bVoiceActive);
  YW_TEST_ASSERT(0 == yw_shell_hk_fsm_on_voice_state(&stFsm, (uint8)YW_WIN_VST_REC, 10u, 0u));
  YW_TEST_ASSERT(1 == stFsm.bVoiceStopping);
  YW_TEST_ASSERT(0 == stFsm.bVoiceActive);

  /* 松开停录按键（受 bSuppressNextUp 抑制）后再次按 F5：仍走 KEEP_PARTIAL 而非误走 STOP */
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x74u, 0, 1, 0, 0u, 1460u, &bCons));
  YW_TEST_ASSERT(YW_HK_ACT_KEEP_PARTIAL ==
                 yw__test_hk_feed_vk(&stFsm, 0x74u, 0, 0, 0, 0u, 1600u, &bCons));
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x74u, 0, 1, 0, 0u, 1650u, &bCons));

  /* 2. 单修饰键 (Right Alt)：ASR 保持 stopping=1，收到 IDLE 干净复位，收到新 utter_id REC 复位不卡死 */
  yw_shell_hk_fsm_init(&stFsm, NULL);
  yw_shell_hk_fsm_set_stopping(&stFsm, 1);
  YW_TEST_ASSERT(0 == yw_shell_hk_fsm_on_voice_state(&stFsm, (uint8)YW_WIN_VST_REC, 20u, 20u));
  YW_TEST_ASSERT(1 == stFsm.bVoiceStopping);
  YW_TEST_ASSERT(0 == stFsm.bVoiceActive);

  YW_TEST_ASSERT(1 == yw_shell_hk_fsm_on_voice_state(&stFsm, (uint8)YW_WIN_VST_ASR, 20u, 20u));
  YW_TEST_ASSERT(1 == stFsm.bVoiceStopping);
  YW_TEST_ASSERT(1 == stFsm.bVoiceActive);

  YW_TEST_ASSERT(1 == yw_shell_hk_fsm_on_voice_state(&stFsm, (uint8)YW_WIN_VST_IDLE, 20u, 20u));
  YW_TEST_ASSERT(0 == stFsm.bVoiceStopping);
  YW_TEST_ASSERT(0 == stFsm.bVoiceActive);
  YW_TEST_ASSERT(0 == stFsm.bVoiceLocked);

  /* 明确新一轮 utter_id=21 > 20 的 REC 通知可解除 stopping 态，防止任何异常卡死 */
  yw_shell_hk_fsm_set_stopping(&stFsm, 1);
  YW_TEST_ASSERT(1 == yw_shell_hk_fsm_on_voice_state(&stFsm, (uint8)YW_WIN_VST_REC, 20u, 21u));
  YW_TEST_ASSERT(0 == stFsm.bVoiceStopping);
  YW_TEST_ASSERT(1 == stFsm.bVoiceActive);
  return 0;
}

/* YW-046: 中文非组合态输入小数 (3.14) 放行英文小数点，普通句号 / Shift+. / 3.. / 空格 / 失焦 / 预编辑选词绝不误放行 */
static int test_yw046_decimal_point_passthrough(void)
{
  int bLastDigit = 0;
  uint32 u32Key = 0u;

  /* 1. 主键盘 3.14：'3' 置位并放行 -> '.' 放行并清零 -> '1'/'4' 置位并放行 */
  YW_TEST_ASSERT(1 == yw_win_tsf_is_plain_digit_vk((uint32)'3', 0u));
  YW_TEST_ASSERT(1 == yw_win_tsf_is_plain_digit_vk(0x63u, 0u)); /* VK_NUMPAD3 */
  YW_TEST_ASSERT(0 == yw_win_tsf_is_plain_digit_vk((uint32)'3', YW_WIN_MOD_SHIFT));
  YW_TEST_ASSERT(0 == yw_win_tsf_is_plain_digit_vk((uint32)'3', YW_WIN_MOD_CTRL));

  YW_TEST_ASSERT(1 == yw_win_vk_to_proto_key((uint32)'3', 0u, &u32Key));
  YW_TEST_ASSERT(0 == yw_win_tsf_eval_key_eat(&bLastDigit, YW_WIN_LANG_ZH, 0, 0, (uint32)'3', 0u,
                                              u32Key));
  YW_TEST_ASSERT(1 == bLastDigit);
  YW_TEST_ASSERT(1 == yw_win_vk_to_proto_key(0xBEu, 0u, &u32Key));
  YW_TEST_ASSERT(0 == yw_win_tsf_eval_key_eat(&bLastDigit, YW_WIN_LANG_ZH, 0, 0, 0xBEu, 0u, u32Key));
  YW_TEST_ASSERT(0 == bLastDigit);
  /* 紧跟第二个点 (3..)：不再误放行，仍吃键交 yiwei_d 出中文句号 */
  YW_TEST_ASSERT(1 == yw_win_tsf_eval_key_eat(&bLastDigit, YW_WIN_LANG_ZH, 0, 0, 0xBEu, 0u, u32Key));
  YW_TEST_ASSERT(0 == bLastDigit);

  /* 2. 小键盘数字 VK_NUMPAD9 + 主键盘小数点 '.'：同样放行 */
  YW_TEST_ASSERT(0 == yw_win_tsf_eval_key_eat(&bLastDigit, YW_WIN_LANG_ZH, 0, 0, 0x69u, 0u, 0u));
  YW_TEST_ASSERT(1 == bLastDigit);
  YW_TEST_ASSERT(0 == yw_win_tsf_eval_key_eat(&bLastDigit, YW_WIN_LANG_ZH, 0, 0, 0xBEu, 0u,
                                              (uint32)'.'));
  YW_TEST_ASSERT(0 == bLastDigit);

  /* 3. 普通中文后（无前置数字）按 '.' 仍吃键出 '。' */
  YW_TEST_ASSERT(1 == yw_win_tsf_eval_key_eat(&bLastDigit, YW_WIN_LANG_ZH, 0, 0, (uint32)'A', 0u,
                                              (uint32)'a'));
  YW_TEST_ASSERT(0 == bLastDigit);
  YW_TEST_ASSERT(1 == yw_win_tsf_eval_key_eat(&bLastDigit, YW_WIN_LANG_ZH, 0, 0, 0xBEu, 0u,
                                              (uint32)'.'));

  /* 4. 数字后按 Shift+. (>) 不误判为小数点，仍吃键出 '》' 并清零 */
  YW_TEST_ASSERT(0 == yw_win_tsf_eval_key_eat(&bLastDigit, YW_WIN_LANG_ZH, 0, 0, (uint32)'5', 0u,
                                              (uint32)'5'));
  YW_TEST_ASSERT(1 == bLastDigit);
  YW_TEST_ASSERT(1 == yw_win_vk_to_proto_key(0xBEu, YW_WIN_MOD_SHIFT, &u32Key));
  YW_TEST_ASSERT(1 == yw_win_tsf_eval_key_eat(&bLastDigit, YW_WIN_LANG_ZH, 0, 0, 0xBEu,
                                              YW_WIN_MOD_SHIFT, u32Key));
  YW_TEST_ASSERT(0 == bLastDigit);

  /* 5. 数字后按空格 / 切英文 / 预编辑选词 '1' 后按 '.' 仍吃键出 '。' */
  YW_TEST_ASSERT(0 == yw_win_tsf_eval_key_eat(&bLastDigit, YW_WIN_LANG_ZH, 0, 0, (uint32)'8', 0u,
                                              (uint32)'8'));
  YW_TEST_ASSERT(1 == bLastDigit);
  YW_TEST_ASSERT(0 == yw_win_tsf_eval_key_eat(&bLastDigit, YW_WIN_LANG_ZH, 0, 0, 0x20u, 0u,
                                              YW_SHELL_KEY_SPACE));
  YW_TEST_ASSERT(0 == bLastDigit);
  YW_TEST_ASSERT(1 == yw_win_tsf_eval_key_eat(&bLastDigit, YW_WIN_LANG_ZH, 0, 0, 0xBEu, 0u,
                                              (uint32)'.'));

  /* 英文态按数字不污染切回中文后的状态 */
  YW_TEST_ASSERT(0 == yw_win_tsf_eval_key_eat(&bLastDigit, YW_WIN_LANG_EN, 0, 0, (uint32)'7', 0u,
                                              (uint32)'7'));
  YW_TEST_ASSERT(0 == bLastDigit);
  YW_TEST_ASSERT(1 == yw_win_tsf_eval_key_eat(&bLastDigit, YW_WIN_LANG_ZH, 0, 0, 0xBEu, 0u,
                                              (uint32)'.'));

  /* 预编辑态按 '1' 选词不置位 bLastDigit */
  YW_TEST_ASSERT(1 == yw_win_tsf_eval_key_eat(&bLastDigit, YW_WIN_LANG_ZH, 0, 1, (uint32)'1', 0u,
                                              (uint32)'1'));
  YW_TEST_ASSERT(0 == bLastDigit);
  YW_TEST_ASSERT(1 == yw_win_tsf_eval_key_eat(&bLastDigit, YW_WIN_LANG_ZH, 0, 0, 0xBEu, 0u,
                                              (uint32)'.'));
  return 0;
}

/* YW-039: 「按键打断语音」开关注册表读写 + 快捷键/纯修饰键零误打断 + 开/关双模式保稿收尾 */
static int test_yw039_voice_key_interrupt(void)
{
  yw_shell_hk_fsm_st stFsm;
  yw_shell_hotkey_st stHk;
  int bCons = 0;

  /* 1. 可打断按键真值表：普通可打印键/空格/退格返回 1；Ctrl/Alt/Win 快捷键、纯修饰键、Esc/Enter/方向/F键返回 0 */
  YW_TEST_ASSERT(1 == yw_win_is_voice_interrupt_key((uint32)'A', 0u));
  YW_TEST_ASSERT(1 == yw_win_is_voice_interrupt_key((uint32)'A', YW_WIN_MOD_SHIFT));
  YW_TEST_ASSERT(1 == yw_win_is_voice_interrupt_key((uint32)'3', 0u));
  YW_TEST_ASSERT(1 == yw_win_is_voice_interrupt_key(0x63u, 0u)); /* VK_NUMPAD3 */
  YW_TEST_ASSERT(1 == yw_win_is_voice_interrupt_key(0x20u, 0u)); /* VK_SPACE */
  YW_TEST_ASSERT(1 == yw_win_is_voice_interrupt_key(0x08u, 0u)); /* VK_BACK */
  YW_TEST_ASSERT(1 == yw_win_is_voice_interrupt_key(0xBEu, 0u)); /* VK_OEM_PERIOD */
  YW_TEST_ASSERT(0 == yw_win_is_voice_interrupt_key((uint32)'C', YW_WIN_MOD_CTRL));
  YW_TEST_ASSERT(0 == yw_win_is_voice_interrupt_key((uint32)'V', YW_WIN_MOD_CTRL));
  YW_TEST_ASSERT(0 == yw_win_is_voice_interrupt_key(0x09u, YW_WIN_MOD_ALT)); /* Alt+Tab */
  YW_TEST_ASSERT(0 == yw_win_is_voice_interrupt_key((uint32)'D', YW_WIN_MOD_META)); /* Win+D */
  YW_TEST_ASSERT(0 == yw_win_is_voice_interrupt_key(0xA0u, YW_WIN_MOD_SHIFT)); /* LShift */
  YW_TEST_ASSERT(0 == yw_win_is_voice_interrupt_key(0xA2u, YW_WIN_MOD_CTRL));  /* LCtrl */
  YW_TEST_ASSERT(0 == yw_win_is_voice_interrupt_key(0xA4u, YW_WIN_MOD_ALT));   /* LAlt */
  YW_TEST_ASSERT(0 == yw_win_is_voice_interrupt_key(0x5Bu, YW_WIN_MOD_META));  /* LWin */
  YW_TEST_ASSERT(0 == yw_win_is_voice_interrupt_key(0x14u, 0u)); /* CapsLock */
  YW_TEST_ASSERT(0 == yw_win_is_voice_interrupt_key(0x1Bu, 0u)); /* Escape */
  YW_TEST_ASSERT(0 == yw_win_is_voice_interrupt_key(0x0Du, 0u)); /* Return */
  YW_TEST_ASSERT(0 == yw_win_is_voice_interrupt_key(0x74u, 0u)); /* F5 */
  YW_TEST_ASSERT(0 == yw_win_is_voice_interrupt_key(0x25u, 0u)); /* Left Arrow */

  /* 2. 注册表 HKCU\Software\Yiwei\VoiceKeyInterrupt 读写闭环（测试后无损恢复原值） */
#if defined(_WIN32)
  {
    DWORD dwOrig = 0u;
    DWORD dwSz = (DWORD)sizeof(dwOrig);
    int bHadOrig = (ERROR_SUCCESS == RegGetValueW(HKEY_CURRENT_USER, L"Software\\Yiwei",
                                                  L"VoiceKeyInterrupt", RRF_RT_REG_DWORD, NULL,
                                                  &dwOrig, &dwSz))
                       ? 1
                       : 0;
    YW_TEST_ASSERT(0 == yw_win_voice_key_interrupt_set(1));
    YW_TEST_ASSERT(1 == yw_win_voice_key_interrupt_get());
    YW_TEST_ASSERT(0 == yw_win_voice_key_interrupt_set(0));
    YW_TEST_ASSERT(0 == yw_win_voice_key_interrupt_get());
    if (0 != bHadOrig)
    {
      YW_TEST_ASSERT(0 == yw_win_voice_key_interrupt_set((0u != dwOrig) ? 1 : 0));
    }
    else
    {
      HKEY hKey = NULL;
      if (ERROR_SUCCESS ==
          RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Yiwei", 0u, KEY_SET_VALUE, &hKey))
      {
        (void)RegDeleteValueW(hKey, L"VoiceKeyInterrupt");
        (void)RegCloseKey(hKey);
      }
      YW_TEST_ASSERT(0 == yw_win_voice_key_interrupt_get());
    }
  }
#endif

  /* 3. 默认开关 = 0：REC 与 ASR 态按普通键均不打断语音且 100% 放行 */
  yw_shell_hk_fsm_init(&stFsm, NULL);
  YW_TEST_ASSERT(0 == stFsm.bKeyInterrupt);
  yw_shell_hk_fsm_set_active(&stFsm, 1);
  stFsm.bVoiceLocked = 1;
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, (uint32)'A', 0, 0, 0, 0u, 1000u, &bCons));
  YW_TEST_ASSERT(0 == bCons);
  YW_TEST_ASSERT(1 == stFsm.bVoiceActive);
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x08u, 0, 0, 0, 0u, 1050u, &bCons));
  YW_TEST_ASSERT(0 == bCons);
  YW_TEST_ASSERT(1 == stFsm.bVoiceActive);
  yw_shell_hk_fsm_set_stopping(&stFsm, 1);
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x20u, 0, 0, 0, 0u, 1100u, &bCons));
  YW_TEST_ASSERT(0 == bCons);
  YW_TEST_ASSERT(1 == stFsm.bVoiceStopping);

  /* 4. 开关 = 1：REC/ASR 态按修饰快捷键和纯修饰键绝不打断；按普通键触发 KEEP_PARTIAL 保稿收尾且放行按键 */
  yw_shell_hk_fsm_set_key_interrupt(&stFsm, 1);
  yw_shell_hk_fsm_set_stopping(&stFsm, 0);
  yw_shell_hk_fsm_set_active(&stFsm, 1);
  stFsm.bVoiceLocked = 1;
  /* Ctrl+C / Ctrl+V / Alt+Tab / Shift 绝不打断 */
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, (uint32)'C', 0, 0, 0, YW_WIN_MOD_CTRL, 2000u, &bCons));
  YW_TEST_ASSERT(0 == bCons);
  YW_TEST_ASSERT(1 == stFsm.bVoiceActive);
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, (uint32)'V', 0, 0, 0, YW_WIN_MOD_CTRL, 2050u, &bCons));
  YW_TEST_ASSERT(1 == stFsm.bVoiceActive);
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x09u, 0, 0, 0, YW_WIN_MOD_ALT, 2100u, &bCons));
  YW_TEST_ASSERT(1 == stFsm.bVoiceActive);
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0xA0u, 0, 0, 0, YW_WIN_MOD_SHIFT, 2120u, &bCons));
  YW_TEST_ASSERT(1 == stFsm.bVoiceActive);

  /* REC 态按普通字母 'A' -> KEEP_PARTIAL 且 bCons=0 放行打字 */
  YW_TEST_ASSERT(YW_HK_ACT_KEEP_PARTIAL ==
                 yw__test_hk_feed_vk(&stFsm, (uint32)'A', 0, 0, 0, 0u, 2200u, &bCons));
  YW_TEST_ASSERT(0 == bCons);
  YW_TEST_ASSERT(0 == stFsm.bVoiceActive);
  YW_TEST_ASSERT(0 == stFsm.bVoiceLocked);
  YW_TEST_ASSERT(0 == stFsm.bVoiceStopping);

  /* ASR (stopping) 态按退格 -> KEEP_PARTIAL 且 bCons=0 放行 */
  yw_shell_hk_fsm_set_stopping(&stFsm, 1);
  YW_TEST_ASSERT(YW_HK_ACT_KEEP_PARTIAL ==
                 yw__test_hk_feed_vk(&stFsm, 0x08u, 0, 0, 0, 0u, 2400u, &bCons));
  YW_TEST_ASSERT(0 == bCons);
  YW_TEST_ASSERT(0 == stFsm.bVoiceStopping);

  /* 5. Combo 热键 (Ctrl+Alt+Space) 下开关=1：纯 Space 触发保稿打断并放行，Ctrl+Alt+Space 仍走热键停录 */
  yw_shell_hotkey_init_default(&stHk);
  stHk.u8Kind = (uint8)YW_SHELL_HK_COMBO;
  stHk.u16Keycode = YW_SHELL_KEY_SPACE;
  stHk.u32ModMask = YW_WIN_MOD_CTRL | YW_WIN_MOD_ALT;
  yw_shell_hk_fsm_init(&stFsm, &stHk);
  yw_shell_hk_fsm_set_key_interrupt(&stFsm, 1);
  YW_TEST_ASSERT(YW_HK_ACT_START_HOLD ==
                 yw__test_hk_feed_vk(&stFsm, 0x20u, 0, 0, 0, YW_WIN_MOD_CTRL | YW_WIN_MOD_ALT,
                                    3000u, &bCons));
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x20u, 0, 1, 0, 0u, 3100u, &bCons));
  YW_TEST_ASSERT(1 == stFsm.bVoiceLocked);
  YW_TEST_ASSERT(YW_HK_ACT_KEEP_PARTIAL ==
                 yw__test_hk_feed_vk(&stFsm, 0x20u, 0, 0, 0, 0u, 3300u, &bCons));
  YW_TEST_ASSERT(0 == bCons);
  YW_TEST_ASSERT(0 == stFsm.bVoiceActive);
  return 0;
}

/* YW-040: REC/ASR 态无修饰 Enter 统一语义（REC 吞键停录，ASR 保底落字再回车，排除修饰回车与自动连发） */
static int test_yw040_voice_enter_semantics(void)
{
  yw_shell_hk_fsm_st stFsm;
  yw_shell_hotkey_st stHk;
  int bCons = 0;

  /* 1. 开关=0 下：REC 按无修饰 Enter 吞键停录进 ASR；按住连发被吞不误触发；松开再按 Enter 触发 KEEP_PARTIAL_ENTER */
  yw_shell_hk_fsm_init(&stFsm, NULL);
  YW_TEST_ASSERT(0 == stFsm.bKeyInterrupt);
  yw_shell_hk_fsm_set_active(&stFsm, 1);
  stFsm.bVoiceLocked = 1;

  /* 修饰回车（Shift/Ctrl/Alt/Win+Enter）在 REC 态一律放行，不打断语音 */
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x0Du, 0, 0, 0, YW_WIN_MOD_SHIFT, 1000u, &bCons));
  YW_TEST_ASSERT(0 == bCons);
  YW_TEST_ASSERT(1 == stFsm.bVoiceActive);
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x0Du, 0, 0, 0, YW_WIN_MOD_CTRL, 1050u, &bCons));
  YW_TEST_ASSERT(0 == bCons);
  YW_TEST_ASSERT(1 == stFsm.bVoiceActive);
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x0Du, 0, 0, 0, YW_WIN_MOD_ALT, 1080u, &bCons));
  YW_TEST_ASSERT(0 == bCons);
  YW_TEST_ASSERT(1 == stFsm.bVoiceActive);

  /* 无修饰 Enter 在 REC 态 -> 吞键并返回 STOP，同步进入 stopping (ASR) 态 */
  YW_TEST_ASSERT(YW_HK_ACT_STOP ==
                 yw__test_hk_feed_vk(&stFsm, 0x0Du, 0, 0, 0, 0u, 1100u, &bCons));
  YW_TEST_ASSERT(1 == bCons);
  YW_TEST_ASSERT(0 == stFsm.bVoiceActive);
  YW_TEST_ASSERT(1 == stFsm.bVoiceStopping);
  YW_TEST_ASSERT(1 == stFsm.bEnterDown);

  /* 按住 Enter 的系统自动连发 -> 吞键且不提前触发 KEEP_PARTIAL_ENTER */
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x0Du, 0, 0, 0, 0u, 1180u, &bCons));
  YW_TEST_ASSERT(1 == bCons);
  YW_TEST_ASSERT(1 == stFsm.bVoiceStopping);

  /* Enter 抬起 -> 清 bEnterDown 并消费配对 KeyUp */
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x0Du, 0, 1, 0, 0u, 1220u, &bCons));
  YW_TEST_ASSERT(1 == bCons);
  YW_TEST_ASSERT(0 == stFsm.bEnterDown);

  /* ASR 态修饰回车（Shift+Enter）仍放行不误触发 */
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x0Du, 0, 0, 0, YW_WIN_MOD_SHIFT, 1280u, &bCons));
  YW_TEST_ASSERT(0 == bCons);
  YW_TEST_ASSERT(1 == stFsm.bVoiceStopping);

  /* ASR 态再按无修饰 Enter -> 吞键并返回 KEEP_PARTIAL_ENTER（先落字再补发回车） */
  YW_TEST_ASSERT(YW_HK_ACT_KEEP_PARTIAL_ENTER ==
                 yw__test_hk_feed_vk(&stFsm, 0x0Du, 0, 0, 0, 0u, 1350u, &bCons));
  YW_TEST_ASSERT(1 == bCons);
  YW_TEST_ASSERT(0 == stFsm.bVoiceStopping);
  YW_TEST_ASSERT(0 == stFsm.bVoiceActive);
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x0Du, 0, 1, 0, 0u, 1400u, &bCons));
  YW_TEST_ASSERT(1 == bCons);
  YW_TEST_ASSERT(0 == stFsm.bEnterDown);

  /* 补发注入的 Enter (bInjected=1) 与 IDLE 态普通 Enter 均 100% 放行 */
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x0Du, 0, 0, 1, 0u, 1420u, &bCons));
  YW_TEST_ASSERT(0 == bCons);
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x0Du, 0, 0, 0, 0u, 1500u, &bCons));
  YW_TEST_ASSERT(0 == bCons);

  /* 2. 开关=1 下 + 按住 F5 录音时按无修饰 Enter：优先走 YW-040 吞键停录并抑制后续 F5 松手 */
  yw_shell_hotkey_init_default(&stHk);
  stHk.u8Kind = (uint8)YW_SHELL_HK_FKEY;
  stHk.u16Keycode = (uint16)(YW_SHELL_KEY_F1 + 4u); /* F5 */
  stHk.u32ModMask = 0u;
  yw_shell_hk_fsm_init(&stFsm, &stHk);
  yw_shell_hk_fsm_set_key_interrupt(&stFsm, 1);

  YW_TEST_ASSERT(YW_HK_ACT_START_HOLD ==
                 yw__test_hk_feed_vk(&stFsm, 0x74u, 0, 0, 0, 0u, 2000u, &bCons));
  YW_TEST_ASSERT(YW_HK_ACT_STOP ==
                 yw__test_hk_feed_vk(&stFsm, 0x0Du, 0, 0, 0, 0u, 2200u, &bCons));
  YW_TEST_ASSERT(1 == bCons);
  YW_TEST_ASSERT(1 == stFsm.bVoiceStopping);
  YW_TEST_ASSERT(1 == stFsm.bSuppressNextUp);
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x0Du, 0, 1, 0, 0u, 2240u, &bCons));
  /* 随后松开 F5 被抑制，不会误触发第二次动作 */
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stFsm, 0x74u, 0, 1, 0, 0u, 2300u, &bCons));
  YW_TEST_ASSERT(0 == stFsm.bSuppressNextUp);
  /* 此时仍在 ASR，按 Enter 触发保底落字再回车 */
  YW_TEST_ASSERT(YW_HK_ACT_KEEP_PARTIAL_ENTER ==
                 yw__test_hk_feed_vk(&stFsm, 0x0Du, 0, 0, 0, 0u, 2400u, &bCons));
  YW_TEST_ASSERT(1 == bCons);
  YW_TEST_ASSERT(0 == stFsm.bVoiceStopping);
  return 0;
}

/* YW-036: 本地离线语音模型探测补齐 SenseVoice 228MB 并与 config.json asr_model 对齐 */
static int test_yw036_local_asr_model_probe(void)
{
  yw_win_local_asr_info_st stInfo;
  wchar_t awTmp[MAX_PATH] = {0};
  wchar_t awRoot[MAX_PATH + 64] = {0};
  wchar_t awSvDir[MAX_PATH + 96] = {0};
  wchar_t awQwenDir[MAX_PATH + 96] = {0};
  wchar_t awQwenTokDir[MAX_PATH + 128] = {0};
  wchar_t awFile[MAX_PATH + 160] = {0};
  wchar_t awCfg[MAX_PATH + 128] = {0};
  char acCfgModel[64] = {0};
  HANDLE hF = INVALID_HANDLE_VALUE;
  DWORD dwW = 0u;
  const char *pcDummy = "x";
  const char *pcCfgJson =
      "{\n  \"version\": 1,\n  \"nested\": {\"asr_model\": \"wrong\"},\n"
      "  \"asr_model\": \"sensevoice-small\"\n}\n";

  /* 1. asr_model 偏好字符串解析真值表 */
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_NONE == yw_tray_parse_asr_model_pref(NULL));
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_NONE == yw_tray_parse_asr_model_pref(""));
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_NONE == yw_tray_parse_asr_model_pref("auto"));
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_QWEN3 == yw_tray_parse_asr_model_pref("qwen3"));
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_QWEN3 == yw_tray_parse_asr_model_pref("Qwen3-ASR-0.6B-INT8"));
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_SENSEVOICE == yw_tray_parse_asr_model_pref("sensevoice"));
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_SENSEVOICE == yw_tray_parse_asr_model_pref("SenseVoice-Small"));
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_SENSEVOICE ==
                 yw_tray_parse_asr_model_pref("sensevoice-small-yiwei"));

#if defined(_WIN32)
  YW_TEST_ASSERT(GetTempPathW(MAX_PATH, awTmp) > 0u);
  (void)_snwprintf(awRoot, (sizeof(awRoot) / sizeof(awRoot[0])), L"%lsyiwei_test_036_%lu", awTmp,
                   (unsigned long)GetCurrentProcessId());
  awRoot[(sizeof(awRoot) / sizeof(awRoot[0])) - 1u] = L'\0';
  (void)CreateDirectoryW(awRoot, NULL);

  /* 2. config.json 顶层 asr_model 读取（跳过嵌套对象同名键） */
  (void)_snwprintf(awCfg, (sizeof(awCfg) / sizeof(awCfg[0])), L"%ls\\config.json", awRoot);
  awCfg[(sizeof(awCfg) / sizeof(awCfg[0])) - 1u] = L'\0';
  hF = CreateFileW(awCfg, GENERIC_WRITE, 0u, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
  YW_TEST_ASSERT(INVALID_HANDLE_VALUE != hF);
  YW_TEST_ASSERT(WriteFile(hF, pcCfgJson, (DWORD)strlen(pcCfgJson), &dwW, NULL));
  (void)CloseHandle(hF);
  YW_TEST_ASSERT(1 == yw_tray_read_cfg_asr_model_file(awCfg, acCfgModel, sizeof(acCfgModel)));
  YW_TEST_ASSERT(0 == strcmp(acCfgModel, "sensevoice-small"));

  /* 3. 空目录 -> 未就绪 */
  YW_TEST_ASSERT(0 == yw_tray_probe_local_asr_in_dir(awRoot, "auto", &stInfo));
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_NONE == stInfo.eReadyKind);
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_NONE == stInfo.ePrefKind);

  /* 4. 仅放 SenseVoice tokens.txt（缺 onnx）-> 仍未就绪 */
  (void)_snwprintf(awSvDir, (sizeof(awSvDir) / sizeof(awSvDir[0])),
                   L"%ls\\sensevoice-small-yiwei", awRoot);
  awSvDir[(sizeof(awSvDir) / sizeof(awSvDir[0])) - 1u] = L'\0';
  (void)CreateDirectoryW(awSvDir, NULL);
  (void)_snwprintf(awFile, (sizeof(awFile) / sizeof(awFile[0])), L"%ls\\tokens.txt", awSvDir);
  awFile[(sizeof(awFile) / sizeof(awFile[0])) - 1u] = L'\0';
  hF = CreateFileW(awFile, GENERIC_WRITE, 0u, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
  YW_TEST_ASSERT(INVALID_HANDLE_VALUE != hF);
  YW_TEST_ASSERT(WriteFile(hF, pcDummy, 1u, &dwW, NULL));
  (void)CloseHandle(hF);
  YW_TEST_ASSERT(0 == yw_tray_probe_local_asr_in_dir(awRoot, "auto", &stInfo));

  /* 5. 补齐 SenseVoice model.int8.onnx -> auto 命中 SENSEVOICE；显式 qwen3 仍未就绪 */
  (void)_snwprintf(awFile, (sizeof(awFile) / sizeof(awFile[0])), L"%ls\\model.int8.onnx", awSvDir);
  awFile[(sizeof(awFile) / sizeof(awFile[0])) - 1u] = L'\0';
  hF = CreateFileW(awFile, GENERIC_WRITE, 0u, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
  YW_TEST_ASSERT(INVALID_HANDLE_VALUE != hF);
  YW_TEST_ASSERT(WriteFile(hF, pcDummy, 1u, &dwW, NULL));
  (void)CloseHandle(hF);
  YW_TEST_ASSERT(1 == yw_tray_probe_local_asr_in_dir(awRoot, "auto", &stInfo));
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_SENSEVOICE == stInfo.eReadyKind);
  YW_TEST_ASSERT(0 == yw_tray_probe_local_asr_in_dir(awRoot, "qwen3", &stInfo));
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_NONE == stInfo.eReadyKind);
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_QWEN3 == stInfo.ePrefKind);

  /* 6. 双模型共存时：auto 优先 QWEN3，配置 sensevoice-small 命中 SENSEVOICE */
  (void)_snwprintf(awQwenDir, (sizeof(awQwenDir) / sizeof(awQwenDir[0])),
                   L"%ls\\qwen3-asr-0.6b-int8-yiwei", awRoot);
  awQwenDir[(sizeof(awQwenDir) / sizeof(awQwenDir[0])) - 1u] = L'\0';
  (void)CreateDirectoryW(awQwenDir, NULL);
  (void)_snwprintf(awQwenTokDir, (sizeof(awQwenTokDir) / sizeof(awQwenTokDir[0])),
                   L"%ls\\tokenizer", awQwenDir);
  awQwenTokDir[(sizeof(awQwenTokDir) / sizeof(awQwenTokDir[0])) - 1u] = L'\0';
  (void)CreateDirectoryW(awQwenTokDir, NULL);
  {
    static const wchar_t *const s_apwQ[4] = {
        L"conv_frontend.onnx", L"encoder.int8.onnx", L"decoder.int8.onnx", L"tokenizer\\vocab.json"};
    size_t uQ = 0u;
    for (uQ = 0u; uQ < 4u; uQ++)
    {
      (void)_snwprintf(awFile, (sizeof(awFile) / sizeof(awFile[0])), L"%ls\\%ls", awQwenDir,
                       s_apwQ[uQ]);
      awFile[(sizeof(awFile) / sizeof(awFile[0])) - 1u] = L'\0';
      hF = CreateFileW(awFile, GENERIC_WRITE, 0u, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
      YW_TEST_ASSERT(INVALID_HANDLE_VALUE != hF);
      YW_TEST_ASSERT(WriteFile(hF, pcDummy, 1u, &dwW, NULL));
      (void)CloseHandle(hF);
    }
  }
  YW_TEST_ASSERT(1 == yw_tray_probe_local_asr_in_dir(awRoot, "auto", &stInfo));
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_QWEN3 == stInfo.eReadyKind);
  YW_TEST_ASSERT(1 == yw_tray_probe_local_asr_in_dir(awRoot, acCfgModel, &stInfo));
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_SENSEVOICE == stInfo.eReadyKind);
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_SENSEVOICE == stInfo.ePrefKind);

  /* 清理临时目录 */
  {
    static const wchar_t *const s_apwDel[6] = {
        L"sensevoice-small-yiwei\\tokens.txt",
        L"sensevoice-small-yiwei\\model.int8.onnx",
        L"qwen3-asr-0.6b-int8-yiwei\\conv_frontend.onnx",
        L"qwen3-asr-0.6b-int8-yiwei\\encoder.int8.onnx",
        L"qwen3-asr-0.6b-int8-yiwei\\decoder.int8.onnx",
        L"qwen3-asr-0.6b-int8-yiwei\\tokenizer\\vocab.json"};
    size_t uD = 0u;
    for (uD = 0u; uD < 6u; uD++)
    {
      (void)_snwprintf(awFile, (sizeof(awFile) / sizeof(awFile[0])), L"%ls\\%ls", awRoot,
                       s_apwDel[uD]);
      awFile[(sizeof(awFile) / sizeof(awFile[0])) - 1u] = L'\0';
      (void)DeleteFileW(awFile);
    }
    (void)DeleteFileW(awCfg);
    (void)RemoveDirectoryW(awQwenTokDir);
    (void)RemoveDirectoryW(awQwenDir);
    (void)RemoveDirectoryW(awSvDir);
    (void)RemoveDirectoryW(awRoot);
  }
#endif
  return 0;
}

/* YW-043: ASR 转写态再按热键（单修饰/FKey/Combo）或点悬浮球主球统一保底落字不误发 VOICE_STOP */
static int test_yw043_asr_orb_and_hotkey_keep_partial(void)
{
  yw_shell_orb_fsm_st stOrb;
  yw_shell_hk_fsm_st stHkFsm;
  yw_shell_hotkey_st stHk;
  int bCons = 0;

  /* 1. 悬浮球展开态进入 ASR：主球仍保持激活无自动收起；点击主球返回 KEEP_PARTIAL 而非 VOICE_STOP */
  yw_shell_orb_fsm_init(&stOrb);
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_VOICE_START == yw_shell_orb_fsm_click_main(&stOrb));
  yw_shell_orb_fsm_set_voice_state(&stOrb, (uint8)YW_WIN_VST_REC);
  YW_TEST_ASSERT(1 == stOrb.bRecording);
  YW_TEST_ASSERT(0 == stOrb.bVoiceAsr);
  YW_TEST_ASSERT(0 == stOrb.bTimerActive);

  yw_shell_orb_fsm_set_voice_state(&stOrb, (uint8)YW_WIN_VST_ASR);
  /* YW-053: ASR 转写态不再算作录音光晕（bRecording=0），仅保留 bVoiceAsr=1 且 0 自动收起 */
  YW_TEST_ASSERT(0 == stOrb.bRecording);
  YW_TEST_ASSERT(0 == yw_shell_orb_fsm_is_rec_glow(&stOrb));
  YW_TEST_ASSERT(1 == stOrb.bVoiceAsr);
  YW_TEST_ASSERT(0 == stOrb.bTimerActive);

  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_VOICE_KEEP_PARTIAL == yw_shell_orb_fsm_click_main(&stOrb));
  YW_TEST_ASSERT(0 == stOrb.bVoiceAsr);
  YW_TEST_ASSERT(0 == stOrb.bRecording);
  YW_TEST_ASSERT(1 == stOrb.bTimerActive);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_AUTO_COLLAPSE == stOrb.eTimerMode);

  /* 2. 悬浮球折叠态进入 ASR（例如热键起录停录）：点主球同样直接走 KEEP_PARTIAL，不误开新录 */
  yw_shell_orb_fsm_init(&stOrb);
  YW_TEST_ASSERT(0 == stOrb.bRingOpen);
  yw_shell_orb_fsm_set_voice_state(&stOrb, (uint8)YW_WIN_VST_ASR);
  YW_TEST_ASSERT(1 == stOrb.bVoiceAsr);
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_VOICE_KEEP_PARTIAL == yw_shell_orb_fsm_click_main(&stOrb));
  YW_TEST_ASSERT(0 == stOrb.bVoiceAsr);
  YW_TEST_ASSERT(0 == stOrb.bRecording);
  YW_TEST_ASSERT(0 == stOrb.bTimerActive);

  /* 3. 热键在 ASR 态（经 on_voice_state(YW_WIN_VST_ASR) 同步）：单修饰键 / FKey 均返回 KEEP_PARTIAL */
  yw_shell_hk_fsm_init(&stHkFsm, NULL);
  YW_TEST_ASSERT(1 == yw_shell_hk_fsm_on_voice_state(&stHkFsm, (uint8)YW_WIN_VST_ASR, 30u, 30u));
  YW_TEST_ASSERT(1 == stHkFsm.bVoiceStopping);
  YW_TEST_ASSERT(YW_HK_ACT_KEEP_PARTIAL ==
                 yw__test_hk_feed_vk(&stHkFsm, 0xA5u, 1, 0, 0, YW_WIN_MOD_ALT, 1000u, &bCons));
  YW_TEST_ASSERT(1 == bCons);
  YW_TEST_ASSERT(0 == stHkFsm.bVoiceStopping);
  YW_TEST_ASSERT(0 == stHkFsm.bVoiceActive);
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stHkFsm, 0xA5u, 1, 1, 0, 0u, 1080u, &bCons));

  yw_shell_hotkey_init_default(&stHk);
  stHk.u8Kind = (uint8)YW_SHELL_HK_FKEY;
  stHk.u16Keycode = (uint16)(YW_SHELL_KEY_F1 + 4u); /* F5 */
  yw_shell_hk_fsm_init(&stHkFsm, &stHk);
  YW_TEST_ASSERT(1 == yw_shell_hk_fsm_on_voice_state(&stHkFsm, (uint8)YW_WIN_VST_ASR, 31u, 31u));
  YW_TEST_ASSERT(YW_HK_ACT_KEEP_PARTIAL ==
                 yw__test_hk_feed_vk(&stHkFsm, 0x74u, 0, 0, 0, 0u, 2000u, &bCons));
  YW_TEST_ASSERT(1 == bCons);
  YW_TEST_ASSERT(0 == stHkFsm.bVoiceStopping);
  YW_TEST_ASSERT(YW_HK_ACT_NONE ==
                 yw__test_hk_feed_vk(&stHkFsm, 0x74u, 0, 1, 0, 0u, 2050u, &bCons));
  return 0;
}

/* YW-047: TSF 失焦/切窗原码提交选词决策（服务端返回原码优先、离线回退预编辑缓存、空值与边界截断） */
static int test_yw047_tsf_blur_preedit_commit(void)
{
  char acOut[32];
  char acTiny[5];

  YW_TEST_ASSERT(1 == yw_win_tsf_pick_blur_commit("nihao", "ni hao", acOut, sizeof(acOut)));
  YW_TEST_ASSERT(0 == strcmp(acOut, "nihao"));

  YW_TEST_ASSERT(1 == yw_win_tsf_pick_blur_commit("", "ni hao", acOut, sizeof(acOut)));
  YW_TEST_ASSERT(0 == strcmp(acOut, "ni hao"));

  YW_TEST_ASSERT(1 == yw_win_tsf_pick_blur_commit(NULL, "zhongwen", acOut, sizeof(acOut)));
  YW_TEST_ASSERT(0 == strcmp(acOut, "zhongwen"));

  YW_TEST_ASSERT(0 == yw_win_tsf_pick_blur_commit("", "", acOut, sizeof(acOut)));
  YW_TEST_ASSERT('\0' == acOut[0]);
  YW_TEST_ASSERT(0 == yw_win_tsf_pick_blur_commit(NULL, NULL, acOut, sizeof(acOut)));
  YW_TEST_ASSERT('\0' == acOut[0]);

  YW_TEST_ASSERT(1 == yw_win_tsf_pick_blur_commit("abcdefg", "", acTiny, sizeof(acTiny)));
  YW_TEST_ASSERT(0 == strcmp(acTiny, "abcd"));

  /* OnPopContext 归属判定：绝不误毁当前焦点上下文的活跃预编辑，无焦点时仅刷出归属 pic 的孤儿组合 */
  {
    int iCtxFocus = 1;
    int iCtxOther = 2;

    YW_TEST_ASSERT(YW_WIN_TSF_POP_IGNORE == yw_win_tsf_pop_ctx_decide(NULL, &iCtxFocus, 1));
    YW_TEST_ASSERT(YW_WIN_TSF_POP_FLUSH_AND_BLUR ==
                   yw_win_tsf_pop_ctx_decide(&iCtxFocus, &iCtxFocus, 0));
    YW_TEST_ASSERT(YW_WIN_TSF_POP_FLUSH_AND_BLUR ==
                   yw_win_tsf_pop_ctx_decide(&iCtxFocus, &iCtxFocus, 1));
    /* 非焦点 ITfDocumentMgr 弹出时，即使存在预编辑/组合也绝不干扰当前焦点上下文 */
    YW_TEST_ASSERT(YW_WIN_TSF_POP_IGNORE == yw_win_tsf_pop_ctx_decide(&iCtxOther, &iCtxFocus, 0));
    YW_TEST_ASSERT(YW_WIN_TSF_POP_IGNORE == yw_win_tsf_pop_ctx_decide(&iCtxOther, &iCtxFocus, 1));
    /* 无焦点上下文时，仅当 pComposition 归属 pic 才刷出 */
    YW_TEST_ASSERT(YW_WIN_TSF_POP_FLUSH_ORPHAN == yw_win_tsf_pop_ctx_decide(&iCtxOther, NULL, 1));
    YW_TEST_ASSERT(YW_WIN_TSF_POP_IGNORE == yw_win_tsf_pop_ctx_decide(&iCtxOther, NULL, 0));
  }
  return 0;
}

/* YW-051: 悬浮球技能键松手命中防误触校验 + 每次点击重置 60s 自动收起倒计时 */
static int test_yw051_orb_skill_release_and_timer_reset(void)
{
  yw_shell_orb_fsm_st stOrb;
  uint32 u32Seq0 = 0u;
  uint32 u32Seq1 = 0u;

  /* 1. 松手命中区校验：仅在按下与松手均为同一技能键 (1..3) 时放行 */
  YW_TEST_ASSERT(1 == yw_shell_orb_skill_should_fire(1, 1));
  YW_TEST_ASSERT(1 == yw_shell_orb_skill_should_fire(2, 2));
  YW_TEST_ASSERT(1 == yw_shell_orb_skill_should_fire(3, 3));
  YW_TEST_ASSERT(0 == yw_shell_orb_skill_should_fire(1, -1));
  YW_TEST_ASSERT(0 == yw_shell_orb_skill_should_fire(1, 2));
  YW_TEST_ASSERT(0 == yw_shell_orb_skill_should_fire(3, 100));
  YW_TEST_ASSERT(0 == yw_shell_orb_skill_should_fire(0, 0));
  YW_TEST_ASSERT(0 == yw_shell_orb_skill_should_fire(-1, -1));
  YW_TEST_ASSERT(0 == yw_shell_orb_skill_should_fire(YW_SHELL_ORB_SKILL_COUNT,
                                                     YW_SHELL_ORB_SKILL_COUNT));

  /* 2. 展开空闲态点击任意技能键均重置 60s 自动收起倒计时（u32AutoResetSeq 严格递增） */
  yw_shell_orb_fsm_init(&stOrb);
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_VOICE_START == yw_shell_orb_fsm_click_main(&stOrb));
  yw_shell_orb_fsm_set_voice_state(&stOrb, (uint8)YW_WIN_VST_IDLE);
  YW_TEST_ASSERT(1 == stOrb.bRingOpen);
  YW_TEST_ASSERT(1 == stOrb.bTimerActive);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_AUTO_COLLAPSE == stOrb.eTimerMode);
  YW_TEST_ASSERT(YW_SHELL_ORB_AUTO_COLLAPSE_MS == stOrb.u32TimerMs);
  u32Seq0 = stOrb.u32AutoResetSeq;
  YW_TEST_ASSERT(u32Seq0 >= 1u);

  /* 模拟点击撤销/回车等技能键 */
  yw_shell_orb_fsm_touch_activity(&stOrb);
  u32Seq1 = stOrb.u32AutoResetSeq;
  YW_TEST_ASSERT(u32Seq1 == (u32Seq0 + 1u));
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_AUTO_COLLAPSE == stOrb.eTimerMode);
  YW_TEST_ASSERT(YW_SHELL_ORB_AUTO_COLLAPSE_MS == stOrb.u32TimerMs);

  /* 模拟删字键按下长按后松手也重置 60s 倒计时 */
  yw_shell_orb_fsm_begin_del_hold(&stOrb);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_HOLD == stOrb.eTimerMode);
  yw_shell_orb_fsm_touch_activity(&stOrb); /* 按住连删期间不打断 DEL_HOLD */
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_HOLD == stOrb.eTimerMode);
  yw_shell_orb_fsm_end_hold(&stOrb);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_AUTO_COLLAPSE == stOrb.eTimerMode);
  YW_TEST_ASSERT(stOrb.u32AutoResetSeq == (u32Seq1 + 1u));

  /* 录音中点击技能键不误开 60s 自动收起 */
  yw_shell_orb_fsm_set_voice_state(&stOrb, (uint8)YW_WIN_VST_REC);
  YW_TEST_ASSERT(0 == stOrb.bTimerActive);
  u32Seq1 = stOrb.u32AutoResetSeq;
  yw_shell_orb_fsm_touch_activity(&stOrb);
  YW_TEST_ASSERT(0 == stOrb.bTimerActive);
  YW_TEST_ASSERT(u32Seq1 == stOrb.u32AutoResetSeq);

  /* 折叠态 touch_activity 保持 0 定时器 */
  (void)yw_shell_orb_fsm_collapse(&stOrb);
  yw_shell_orb_fsm_set_voice_state(&stOrb, (uint8)YW_WIN_VST_IDLE);
  yw_shell_orb_fsm_touch_activity(&stOrb);
  YW_TEST_ASSERT(0 == stOrb.bTimerActive);
  return 0;
}

/* YW-052: 悬浮球「回车发送 ↵」在 ASR 转写态走先保底落字再发回车路径并重装 60s 倒计时 */
static int test_yw052_orb_enter_asr_keep_partial(void)
{
  yw_shell_orb_fsm_st stOrb;
  uint32 u32Seq0 = 0u;

  /* 1. 展开空闲态点回车：返回普通 SEND_RETURN 并重置 60s 倒计时 */
  yw_shell_orb_fsm_init(&stOrb);
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_VOICE_START == yw_shell_orb_fsm_click_main(&stOrb));
  yw_shell_orb_fsm_set_voice_state(&stOrb, (uint8)YW_WIN_VST_IDLE);
  u32Seq0 = stOrb.u32AutoResetSeq;
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_SEND_RETURN == yw_shell_orb_fsm_click_enter(&stOrb));
  YW_TEST_ASSERT(stOrb.u32AutoResetSeq == (u32Seq0 + 1u));
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_AUTO_COLLAPSE == stOrb.eTimerMode);

  /* 2. 展开 REC 态点回车：仍不误进入 KEEP_PARTIAL_ENTER，且不误启自动收起 */
  yw_shell_orb_fsm_set_voice_state(&stOrb, (uint8)YW_WIN_VST_REC);
  YW_TEST_ASSERT(0 == stOrb.bVoiceAsr);
  YW_TEST_ASSERT(0 == stOrb.bTimerActive);
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_SEND_RETURN == yw_shell_orb_fsm_click_enter(&stOrb));
  YW_TEST_ASSERT(1 == stOrb.bRecording);
  YW_TEST_ASSERT(0 == stOrb.bTimerActive);

  /* 3. 展开 ASR 转写态点回车：不亮录音光晕但保留 bVoiceAsr，返回 KEEP_PARTIAL_ENTER 并恢复 60s 倒计时 */
  yw_shell_orb_fsm_set_voice_state(&stOrb, (uint8)YW_WIN_VST_ASR);
  YW_TEST_ASSERT(1 == stOrb.bVoiceAsr);
  YW_TEST_ASSERT(0 == stOrb.bRecording);
  YW_TEST_ASSERT(0 == yw_shell_orb_fsm_is_rec_glow(&stOrb));
  YW_TEST_ASSERT(0 == stOrb.bTimerActive);
  u32Seq0 = stOrb.u32AutoResetSeq;
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_KEEP_PARTIAL_ENTER == yw_shell_orb_fsm_click_enter(&stOrb));
  YW_TEST_ASSERT(0 == stOrb.bVoiceAsr);
  YW_TEST_ASSERT(0 == stOrb.bRecording);
  YW_TEST_ASSERT(1 == stOrb.bTimerActive);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_AUTO_COLLAPSE == stOrb.eTimerMode);
  YW_TEST_ASSERT(YW_SHELL_ORB_AUTO_COLLAPSE_MS == stOrb.u32TimerMs);
  YW_TEST_ASSERT(stOrb.u32AutoResetSeq == (u32Seq0 + 1u));

  /* 4. 紧接再点回车已恢复普通 SEND_RETURN（防重复保底落字/防自激） */
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_SEND_RETURN == yw_shell_orb_fsm_click_enter(&stOrb));
  return 0;
}

/* YW-038: 本地语音模型删除目标判定、协议 ID 映射与白名单安全目录清理 */
static int test_yw038_local_asr_model_delete(void)
{
  yw_win_local_asr_info_st stInfo;
  wchar_t awTmp[MAX_PATH] = {0};
  wchar_t awRoot[MAX_PATH + 64] = {0};
  wchar_t awSvDir[MAX_PATH + 96] = {0};
  wchar_t awQwenDir[MAX_PATH + 96] = {0};
  wchar_t awQwenTokDir[MAX_PATH + 128] = {0};
  wchar_t awKeepFile[MAX_PATH + 128] = {0};
  wchar_t awFile[MAX_PATH + 160] = {0};
  HANDLE hF = INVALID_HANDLE_VALUE;
  DWORD dwW = 0u;
  const char *pcDummy = "x";

  /* 1. 协议模型 ID 映射 */
  YW_TEST_ASSERT(NULL == yw_tray_local_asr_model_id(YW_WIN_LOCAL_ASR_NONE));
  YW_TEST_ASSERT(0 == strcmp(yw_tray_local_asr_model_id(YW_WIN_LOCAL_ASR_QWEN3),
                             "qwen3-asr-0.6b-int8"));
  YW_TEST_ASSERT(0 == strcmp(yw_tray_local_asr_model_id(YW_WIN_LOCAL_ASR_SENSEVOICE),
                             "sensevoice-small-yiwei"));

  /* 2. 删除目标判定真值表 */
  memset(&stInfo, 0, sizeof(stInfo));
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_NONE ==
                 yw_tray_resolve_delete_model_kind(&stInfo, 0, (uint8)YW_WIN_MODEL_NONE));
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_NONE ==
                 yw_tray_resolve_delete_model_kind(&stInfo, 0, (uint8)YW_WIN_MODEL_DOWNLOADING));
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_QWEN3 ==
                 yw_tray_resolve_delete_model_kind(&stInfo, 1, (uint8)YW_WIN_MODEL_NONE));
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_QWEN3 ==
                 yw_tray_resolve_delete_model_kind(&stInfo, 0, (uint8)YW_WIN_MODEL_STANDBY));
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_QWEN3 ==
                 yw_tray_resolve_delete_model_kind(&stInfo, 0, (uint8)YW_WIN_MODEL_LOADED));

  stInfo.ePrefKind = YW_WIN_LOCAL_ASR_SENSEVOICE;
  stInfo.eReadyKind = YW_WIN_LOCAL_ASR_NONE;
  /* 偏好 SenseVoice 且未就绪时绝不误删 Qwen3 */
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_NONE ==
                 yw_tray_resolve_delete_model_kind(&stInfo, 1, (uint8)YW_WIN_MODEL_STANDBY));
  stInfo.eReadyKind = YW_WIN_LOCAL_ASR_SENSEVOICE;
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_SENSEVOICE ==
                 yw_tray_resolve_delete_model_kind(&stInfo, 1, (uint8)YW_WIN_MODEL_STANDBY));
  stInfo.ePrefKind = YW_WIN_LOCAL_ASR_NONE;
  stInfo.eReadyKind = YW_WIN_LOCAL_ASR_QWEN3;
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_QWEN3 ==
                 yw_tray_resolve_delete_model_kind(&stInfo, 0, (uint8)YW_WIN_MODEL_NONE));

#if defined(_WIN32)
  /* 3. 真实临时目录创建 SenseVoice + Qwen3 + 无关伴生文件 -> 逐一安全删除并校验探测即时刷新 */
  YW_TEST_ASSERT(GetTempPathW(MAX_PATH, awTmp) > 0u);
  (void)_snwprintf(awRoot, (sizeof(awRoot) / sizeof(awRoot[0])), L"%lsyiwei_test_038_%lu", awTmp,
                   (unsigned long)GetCurrentProcessId());
  awRoot[(sizeof(awRoot) / sizeof(awRoot[0])) - 1u] = L'\0';
  (void)CreateDirectoryW(awRoot, NULL);

  (void)_snwprintf(awKeepFile, (sizeof(awKeepFile) / sizeof(awKeepFile[0])), L"%ls\\keep.txt",
                   awRoot);
  awKeepFile[(sizeof(awKeepFile) / sizeof(awKeepFile[0])) - 1u] = L'\0';
  hF = CreateFileW(awKeepFile, GENERIC_WRITE, 0u, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
  YW_TEST_ASSERT(INVALID_HANDLE_VALUE != hF);
  YW_TEST_ASSERT(WriteFile(hF, pcDummy, 1u, &dwW, NULL));
  (void)CloseHandle(hF);

  (void)_snwprintf(awSvDir, (sizeof(awSvDir) / sizeof(awSvDir[0])),
                   L"%ls\\sensevoice-small-yiwei", awRoot);
  awSvDir[(sizeof(awSvDir) / sizeof(awSvDir[0])) - 1u] = L'\0';
  (void)CreateDirectoryW(awSvDir, NULL);
  {
    static const wchar_t *const s_apwSv[2] = {L"tokens.txt", L"model.int8.onnx"};
    size_t uI = 0u;
    for (uI = 0u; uI < 2u; uI++)
    {
      (void)_snwprintf(awFile, (sizeof(awFile) / sizeof(awFile[0])), L"%ls\\%ls", awSvDir,
                       s_apwSv[uI]);
      awFile[(sizeof(awFile) / sizeof(awFile[0])) - 1u] = L'\0';
      hF = CreateFileW(awFile, GENERIC_WRITE, 0u, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
      YW_TEST_ASSERT(INVALID_HANDLE_VALUE != hF);
      YW_TEST_ASSERT(WriteFile(hF, pcDummy, 1u, &dwW, NULL));
      (void)CloseHandle(hF);
    }
  }

  (void)_snwprintf(awQwenDir, (sizeof(awQwenDir) / sizeof(awQwenDir[0])),
                   L"%ls\\qwen3-asr-0.6b-int8-yiwei", awRoot);
  awQwenDir[(sizeof(awQwenDir) / sizeof(awQwenDir[0])) - 1u] = L'\0';
  (void)CreateDirectoryW(awQwenDir, NULL);
  (void)_snwprintf(awQwenTokDir, (sizeof(awQwenTokDir) / sizeof(awQwenTokDir[0])),
                   L"%ls\\tokenizer", awQwenDir);
  awQwenTokDir[(sizeof(awQwenTokDir) / sizeof(awQwenTokDir[0])) - 1u] = L'\0';
  (void)CreateDirectoryW(awQwenTokDir, NULL);
  {
    static const wchar_t *const s_apwQ[4] = {
        L"conv_frontend.onnx", L"encoder.int8.onnx", L"decoder.int8.onnx", L"tokenizer\\vocab.json"};
    size_t uI = 0u;
    for (uI = 0u; uI < 4u; uI++)
    {
      (void)_snwprintf(awFile, (sizeof(awFile) / sizeof(awFile[0])), L"%ls\\%ls", awQwenDir,
                       s_apwQ[uI]);
      awFile[(sizeof(awFile) / sizeof(awFile[0])) - 1u] = L'\0';
      hF = CreateFileW(awFile, GENERIC_WRITE, 0u, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
      YW_TEST_ASSERT(INVALID_HANDLE_VALUE != hF);
      YW_TEST_ASSERT(WriteFile(hF, pcDummy, 1u, &dwW, NULL));
      (void)CloseHandle(hF);
    }
  }

  /* 删前两者均就绪 */
  YW_TEST_ASSERT(1 == yw_tray_probe_local_asr_in_dir(awRoot, "sensevoice", &stInfo));
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_SENSEVOICE == stInfo.eReadyKind);
  YW_TEST_ASSERT(1 == yw_tray_probe_local_asr_in_dir(awRoot, "qwen3", &stInfo));
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_QWEN3 == stInfo.eReadyKind);

  /* YW_WIN_LOCAL_ASR_NONE 绝不删除任何目录 */
  YW_TEST_ASSERT(0 == yw_tray_delete_local_asr_in_dir(awRoot, YW_WIN_LOCAL_ASR_NONE));

  /* 删除 SenseVoice：探测立刻未就绪，Qwen3 与 keep.txt 完好 */
  YW_TEST_ASSERT(1 == yw_tray_delete_local_asr_in_dir(awRoot, YW_WIN_LOCAL_ASR_SENSEVOICE));
  YW_TEST_ASSERT(0 == yw_tray_probe_local_asr_in_dir(awRoot, "sensevoice", &stInfo));
  YW_TEST_ASSERT(YW_WIN_LOCAL_ASR_NONE == stInfo.eReadyKind);
  YW_TEST_ASSERT(1 == yw_tray_probe_local_asr_in_dir(awRoot, "qwen3", &stInfo));
  YW_TEST_ASSERT(INVALID_FILE_ATTRIBUTES != GetFileAttributesW(awKeepFile));
  /* 幂等重删返回 0 */
  YW_TEST_ASSERT(0 == yw_tray_delete_local_asr_in_dir(awRoot, YW_WIN_LOCAL_ASR_SENSEVOICE));

  /* 删除 Qwen3：探测立刻未就绪，auto 亦未就绪，keep.txt 依然完好 */
  YW_TEST_ASSERT(1 == yw_tray_delete_local_asr_in_dir(awRoot, YW_WIN_LOCAL_ASR_QWEN3));
  YW_TEST_ASSERT(0 == yw_tray_probe_local_asr_in_dir(awRoot, "qwen3", &stInfo));
  YW_TEST_ASSERT(0 == yw_tray_probe_local_asr_in_dir(awRoot, "auto", &stInfo));
  YW_TEST_ASSERT(INVALID_FILE_ATTRIBUTES != GetFileAttributesW(awKeepFile));

  /* P2-3: 超长根路径触发 _snwprintf 截断时必须立即返回 -1 拒绝误删 */
  {
    wchar_t awOverlong[MAX_PATH * 2 + 16];
    size_t uK = 0u;
    for (uK = 0u; uK < (MAX_PATH * 2 + 8u); uK++)
    {
      awOverlong[uK] = L'a';
    }
    awOverlong[MAX_PATH * 2 + 8u] = L'\0';
    YW_TEST_ASSERT(-1 == yw_tray_delete_local_asr_in_dir(awOverlong, YW_WIN_LOCAL_ASR_QWEN3));
  }

  (void)DeleteFileW(awKeepFile);
  (void)RemoveDirectoryW(awRoot);
#endif
  return 0;
}

/* YW-044: 语音胶囊 5 DIP 拖拽阈值 DPI 缩放真值表（100%/125%/150%/200% 及低 DPI 保底） */
static int test_yw044_voice_bar_dpi_drag_thresh(void)
{
  /* 1. 通用 DIP 缩放及 5 DIP 各档位换算（等价 MulDiv(5, uDpi, 96)） */
  YW_TEST_ASSERT(0 == yw_win_scale_dip(0, 96u));
  YW_TEST_ASSERT(0 == yw_win_scale_dip(-5, 192u));
  YW_TEST_ASSERT(5 == yw_win_voice_bar_drag_thresh_px(0u));
  YW_TEST_ASSERT(5 == yw_win_voice_bar_drag_thresh_px(72u));
  YW_TEST_ASSERT(5 == yw_win_voice_bar_drag_thresh_px(96u));
  YW_TEST_ASSERT(6 == yw_win_voice_bar_drag_thresh_px(120u));
  YW_TEST_ASSERT(8 == yw_win_voice_bar_drag_thresh_px(144u));
  YW_TEST_ASSERT(10 == yw_win_voice_bar_drag_thresh_px(192u));
  YW_TEST_ASSERT(13 == yw_win_voice_bar_drag_thresh_px(240u));

  /* 2. 100% DPI (5px): (4,4) 不误拖，(5,0)/(0,-5) 进入拖拽 */
  YW_TEST_ASSERT(0 == yw_win_voice_bar_exceeds_drag(4, 4, 96u));
  YW_TEST_ASSERT(0 == yw_win_voice_bar_exceeds_drag(-4, -4, 96u));
  YW_TEST_ASSERT(1 == yw_win_voice_bar_exceeds_drag(5, 0, 96u));
  YW_TEST_ASSERT(1 == yw_win_voice_bar_exceeds_drag(0, -5, 96u));

  /* 3. 125% DPI (6px) & 150% DPI (8px) */
  YW_TEST_ASSERT(0 == yw_win_voice_bar_exceeds_drag(5, -5, 120u));
  YW_TEST_ASSERT(1 == yw_win_voice_bar_exceeds_drag(-6, 0, 120u));
  YW_TEST_ASSERT(0 == yw_win_voice_bar_exceeds_drag(7, 7, 144u));
  YW_TEST_ASSERT(1 == yw_win_voice_bar_exceeds_drag(0, 8, 144u));

  /* 4. 200% 高分屏 (10px): 旧硬编码 5px..9px 不再误拖，10px 才触发 */
  YW_TEST_ASSERT(0 == yw_win_voice_bar_exceeds_drag(5, 5, 192u));
  YW_TEST_ASSERT(0 == yw_win_voice_bar_exceeds_drag(9, -9, 192u));
  YW_TEST_ASSERT(1 == yw_win_voice_bar_exceeds_drag(10, 0, 192u));
  YW_TEST_ASSERT(1 == yw_win_voice_bar_exceeds_drag(0, -10, 192u));
  return 0;
}

/* YW-053: 悬浮球仅 REC 态亮录音光晕（ASR 不发光但保留 YW-043/052）+ 8 DIP 欧氏距离拖拽阈值 */
static int test_yw053_orb_rec_only_glow_and_dpi_drag(void)
{
  yw_shell_orb_fsm_st stOrb;

  /* 1. 仅 REC 态点亮录音光晕 */
  yw_shell_orb_fsm_init(&stOrb);
  YW_TEST_ASSERT(0 == yw_shell_orb_fsm_is_rec_glow(NULL));
  YW_TEST_ASSERT(0 == yw_shell_orb_fsm_is_rec_glow(&stOrb));

  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_VOICE_START == yw_shell_orb_fsm_click_main(&stOrb));
  yw_shell_orb_fsm_set_voice_state(&stOrb, (uint8)YW_WIN_VST_REC);
  YW_TEST_ASSERT(1 == stOrb.bRecording);
  YW_TEST_ASSERT(0 == stOrb.bVoiceAsr);
  YW_TEST_ASSERT(1 == yw_shell_orb_fsm_is_rec_glow(&stOrb));
  YW_TEST_ASSERT(0 == stOrb.bTimerActive);

  /* REC -> ASR：光晕立刻熄灭，但保留 bVoiceAsr=1 且不误启 60s 自动收起 */
  yw_shell_orb_fsm_set_voice_state(&stOrb, (uint8)YW_WIN_VST_ASR);
  YW_TEST_ASSERT(0 == stOrb.bRecording);
  YW_TEST_ASSERT(1 == stOrb.bVoiceAsr);
  YW_TEST_ASSERT(0 == yw_shell_orb_fsm_is_rec_glow(&stOrb));
  YW_TEST_ASSERT(0 == stOrb.bTimerActive);

  /* 防御性校验：即使 bRecording 与 bVoiceAsr 同时置 1，ASR 态亦绝不亮录音光晕 */
  stOrb.bRecording = 1;
  YW_TEST_ASSERT(0 == yw_shell_orb_fsm_is_rec_glow(&stOrb));
  stOrb.bRecording = 0;

  /* ASR 态仍正常走 YW-043 点主球保底落字 */
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_VOICE_KEEP_PARTIAL == yw_shell_orb_fsm_click_main(&stOrb));
  YW_TEST_ASSERT(0 == stOrb.bVoiceAsr);
  YW_TEST_ASSERT(0 == yw_shell_orb_fsm_is_rec_glow(&stOrb));

  /* ASR 态仍正常走 YW-052 点回车保底落字再发回车 */
  yw_shell_orb_fsm_set_voice_state(&stOrb, (uint8)YW_WIN_VST_ASR);
  YW_TEST_ASSERT(0 == yw_shell_orb_fsm_is_rec_glow(&stOrb));
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_KEEP_PARTIAL_ENTER == yw_shell_orb_fsm_click_enter(&stOrb));
  YW_TEST_ASSERT(0 == stOrb.bVoiceAsr);

  /* 2. 8 DIP 欧氏距离拖拽阈值 DPI 换算（100%/125%/150%/200%） */
  YW_TEST_ASSERT(8 == yw_shell_orb_drag_thresh_px(0u));
  YW_TEST_ASSERT(8 == yw_shell_orb_drag_thresh_px(72u));
  YW_TEST_ASSERT(8 == yw_shell_orb_drag_thresh_px(96u));
  YW_TEST_ASSERT(10 == yw_shell_orb_drag_thresh_px(120u));
  YW_TEST_ASSERT(12 == yw_shell_orb_drag_thresh_px(144u));
  YW_TEST_ASSERT(16 == yw_shell_orb_drag_thresh_px(192u));

  /* 100% DPI (thresh=8, thresh^2=64) */
  YW_TEST_ASSERT(0 == yw_shell_orb_exceeds_drag_px(6, 5, 96u));    /* 36+25=61 < 64 */
  YW_TEST_ASSERT(0 == yw_shell_orb_exceeds_drag_px(-7, -3, 96u));  /* 49+9=58 < 64 */
  YW_TEST_ASSERT(1 == yw_shell_orb_exceeds_drag_px(6, 6, 96u));    /* 36+36=72 >= 64 */
  YW_TEST_ASSERT(1 == yw_shell_orb_exceeds_drag_px(8, 0, 96u));    /* 64 >= 64 */
  YW_TEST_ASSERT(1 == yw_shell_orb_exceeds_drag_px(-7, -4, 96u));  /* 49+16=65 >= 64 */

  /* 125% DPI (thresh=10, thresh^2=100) */
  YW_TEST_ASSERT(0 == yw_shell_orb_exceeds_drag_px(7, 7, 120u));   /* 98 < 100 */
  YW_TEST_ASSERT(1 == yw_shell_orb_exceeds_drag_px(8, 6, 120u));   /* 100 >= 100 */

  /* 150% DPI (thresh=12, thresh^2=144) */
  YW_TEST_ASSERT(0 == yw_shell_orb_exceeds_drag_px(8, 8, 144u));   /* 128 < 144 */
  YW_TEST_ASSERT(1 == yw_shell_orb_exceeds_drag_px(9, 8, 144u));   /* 145 >= 144 */

  /* 200% DPI (thresh=16, thresh^2=256): 旧 8px 不再误拖 */
  YW_TEST_ASSERT(0 == yw_shell_orb_exceeds_drag_px(8, 8, 192u));   /* 128 < 256 */
  YW_TEST_ASSERT(0 == yw_shell_orb_exceeds_drag_px(11, 11, 192u)); /* 242 < 256 */
  YW_TEST_ASSERT(1 == yw_shell_orb_exceeds_drag_px(12, 11, 192u)); /* 265 >= 256 */
  YW_TEST_ASSERT(1 == yw_shell_orb_exceeds_drag_px(0, -16, 192u)); /* 256 >= 256 */
  return 0;
}

/* YW-065: 悬浮球删字 65ms 纯退格连删 + DEL_HOLD/DEL_REPEAT/LONG_PRESS 期间防状态刷新冲掉定时器 */
static int test_yw065_orb_del_repeat_and_hold_guard(void)
{
  yw_shell_orb_fsm_st stOrb;

  YW_TEST_ASSERT(65u == YW_SHELL_ORB_DEL_REPEAT_MS);

  yw_shell_orb_fsm_init(&stOrb);
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_VOICE_START == yw_shell_orb_fsm_click_main(&stOrb));
  yw_shell_orb_fsm_set_voice_state(&stOrb, (uint8)YW_WIN_VST_IDLE);
  YW_TEST_ASSERT(1 == stOrb.bRingOpen);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_AUTO_COLLAPSE == stOrb.eTimerMode);

  /* 1. DEL_HOLD 期间外部状态刷新绝不覆盖 eTimerMode */
  yw_shell_orb_fsm_begin_del_hold(&stOrb);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_HOLD == stOrb.eTimerMode);
  YW_TEST_ASSERT(1 == stOrb.bTimerActive);
  YW_TEST_ASSERT(YW_SHELL_ORB_DEL_HOLD_MS == stOrb.u32TimerMs);

  yw_shell_orb_fsm_set_voice_state(&stOrb, (uint8)YW_WIN_VST_IDLE);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_HOLD == stOrb.eTimerMode);
  YW_TEST_ASSERT(1 == stOrb.bTimerActive);
  YW_TEST_ASSERT(YW_SHELL_ORB_DEL_HOLD_MS == stOrb.u32TimerMs);

  yw_shell_orb_fsm_set_voice_state(&stOrb, (uint8)YW_WIN_VST_REC);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_HOLD == stOrb.eTimerMode);
  yw_shell_orb_fsm_set_voice_state(&stOrb, (uint8)YW_WIN_VST_IDLE);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_HOLD == stOrb.eTimerMode);

  yw_shell_orb_fsm_set_recording(&stOrb, 1);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_HOLD == stOrb.eTimerMode);
  yw_shell_orb_fsm_set_recording(&stOrb, 0);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_HOLD == stOrb.eTimerMode);
  YW_TEST_ASSERT(1 == stOrb.bTimerActive);
  YW_TEST_ASSERT(YW_SHELL_ORB_DEL_HOLD_MS == stOrb.u32TimerMs);

  /* 2. DEL_HOLD 到期转 DEL_REPEAT (65ms)，期间外部状态刷新同样绝不覆盖 */
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_DEL_CHAR == yw_shell_orb_fsm_on_timer(&stOrb));
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_REPEAT == stOrb.eTimerMode);
  YW_TEST_ASSERT(1 == stOrb.bTimerActive);
  YW_TEST_ASSERT(65u == stOrb.u32TimerMs);

  yw_shell_orb_fsm_set_voice_state(&stOrb, (uint8)YW_WIN_VST_ASR);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_REPEAT == stOrb.eTimerMode);
  yw_shell_orb_fsm_set_voice_state(&stOrb, (uint8)YW_WIN_VST_IDLE);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_REPEAT == stOrb.eTimerMode);
  YW_TEST_ASSERT(65u == stOrb.u32TimerMs);

  yw_shell_orb_fsm_set_recording(&stOrb, 1);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_REPEAT == stOrb.eTimerMode);
  yw_shell_orb_fsm_set_recording(&stOrb, 0);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_REPEAT == stOrb.eTimerMode);
  YW_TEST_ASSERT(1 == stOrb.bTimerActive);
  YW_TEST_ASSERT(65u == stOrb.u32TimerMs);

  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_DEL_CHAR == yw_shell_orb_fsm_on_timer(&stOrb));
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_REPEAT == stOrb.eTimerMode);
  YW_TEST_ASSERT(65u == stOrb.u32TimerMs);

  /* 3. 松手 end_hold 后恢复 AUTO_COLLAPSE */
  yw_shell_orb_fsm_end_hold(&stOrb);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_AUTO_COLLAPSE == stOrb.eTimerMode);
  YW_TEST_ASSERT(1 == stOrb.bTimerActive);
  YW_TEST_ASSERT(YW_SHELL_ORB_AUTO_COLLAPSE_MS == stOrb.u32TimerMs);

  /* 4. LONG_PRESS 期间同样不受状态刷新覆盖，松手后恢复 AUTO_COLLAPSE */
  yw_shell_orb_fsm_begin_long_press(&stOrb);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_LONG_PRESS == stOrb.eTimerMode);
  yw_shell_orb_fsm_set_voice_state(&stOrb, (uint8)YW_WIN_VST_IDLE);
  yw_shell_orb_fsm_set_recording(&stOrb, 0);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_LONG_PRESS == stOrb.eTimerMode);
  YW_TEST_ASSERT(YW_SHELL_ORB_LONG_PRESS_MS == stOrb.u32TimerMs);
  yw_shell_orb_fsm_end_hold(&stOrb);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_AUTO_COLLAPSE == stOrb.eTimerMode);

  /* 5. DEL_HOLD 期间录音启动，松手后应尊重录音态不误开 AUTO_COLLAPSE */
  yw_shell_orb_fsm_begin_del_hold(&stOrb);
  yw_shell_orb_fsm_set_recording(&stOrb, 1);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_HOLD == stOrb.eTimerMode);
  yw_shell_orb_fsm_end_hold(&stOrb);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_NONE == stOrb.eTimerMode);
  YW_TEST_ASSERT(0 == stOrb.bTimerActive);
  return 0;
}

/* YW-066: 悬浮球删除长按连删失捕获保活护栏（物理键按住保活、松手立即结束、不误伤长按主球/自动收起） */
static int test_yw066_orb_del_capture_guard(void)
{
  yw_shell_orb_fsm_st stOrb;

  YW_TEST_ASSERT(0 == yw_shell_orb_fsm_is_del_holding(NULL));
  YW_TEST_ASSERT(0 == yw_shell_orb_should_keep_del_on_capture_lost(NULL, 1));

  yw_shell_orb_fsm_init(&stOrb);
  YW_TEST_ASSERT(0 == yw_shell_orb_fsm_is_del_holding(&stOrb));
  YW_TEST_ASSERT(0 == yw_shell_orb_should_keep_del_on_capture_lost(&stOrb, 1));

  /* 展开空闲态：AUTO_COLLAPSE 与 LONG_PRESS 绝不受删字保活误影响 */
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_VOICE_START == yw_shell_orb_fsm_click_main(&stOrb));
  yw_shell_orb_fsm_set_voice_state(&stOrb, (uint8)YW_WIN_VST_IDLE);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_AUTO_COLLAPSE == stOrb.eTimerMode);
  YW_TEST_ASSERT(0 == yw_shell_orb_fsm_is_del_holding(&stOrb));
  YW_TEST_ASSERT(0 == yw_shell_orb_should_keep_del_on_capture_lost(&stOrb, 1));

  yw_shell_orb_fsm_begin_long_press(&stOrb);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_LONG_PRESS == stOrb.eTimerMode);
  YW_TEST_ASSERT(0 == yw_shell_orb_fsm_is_del_holding(&stOrb));
  YW_TEST_ASSERT(0 == yw_shell_orb_should_keep_del_on_capture_lost(&stOrb, 1));
  yw_shell_orb_fsm_end_hold(&stOrb);

  /* DEL_HOLD 阶段：物理鼠标仍按下时保活，松手立即允许结束 */
  yw_shell_orb_fsm_begin_del_hold(&stOrb);
  YW_TEST_ASSERT(1 == yw_shell_orb_fsm_is_del_holding(&stOrb));
  YW_TEST_ASSERT(1 == yw_shell_orb_should_keep_del_on_capture_lost(&stOrb, 1));
  YW_TEST_ASSERT(0 == yw_shell_orb_should_keep_del_on_capture_lost(&stOrb, 0));

  /* DEL_REPEAT 阶段：同样按物理键态判定 */
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_DEL_CHAR == yw_shell_orb_fsm_on_timer(&stOrb));
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_REPEAT == stOrb.eTimerMode);
  YW_TEST_ASSERT(1 == yw_shell_orb_fsm_is_del_holding(&stOrb));
  YW_TEST_ASSERT(1 == yw_shell_orb_should_keep_del_on_capture_lost(&stOrb, 1));
  YW_TEST_ASSERT(0 == yw_shell_orb_should_keep_del_on_capture_lost(&stOrb, 0));

  /* 结束或收起后均不再保活 */
  yw_shell_orb_fsm_end_hold(&stOrb);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_AUTO_COLLAPSE == stOrb.eTimerMode);
  YW_TEST_ASSERT(0 == yw_shell_orb_fsm_is_del_holding(&stOrb));
  YW_TEST_ASSERT(0 == yw_shell_orb_should_keep_del_on_capture_lost(&stOrb, 1));

  yw_shell_orb_fsm_begin_del_repeat(&stOrb);
  YW_TEST_ASSERT(1 == yw_shell_orb_fsm_is_del_holding(&stOrb));
  (void)yw_shell_orb_fsm_collapse(&stOrb);
  YW_TEST_ASSERT(0 == yw_shell_orb_fsm_is_del_holding(&stOrb));
  YW_TEST_ASSERT(0 == yw_shell_orb_should_keep_del_on_capture_lost(&stOrb, 1));
  return 0;
}

#if defined(_WIN32)
typedef struct yw_test_orb_timer_ctx
{
  yw_shell_orb_fsm_st stFsm;
  int bSimPhysDown;
  int bFailed;
  int bTimedOut;
  uint32 u32DelTicks;
  uint32 u32RearmCount;
  uint32 u32CapKeepCount;
} yw_test_orb_timer_ctx_st;

static LRESULT CALLBACK yw__test_yw066_timer_proc(HWND hwnd, UINT uMsg, WPARAM wParam,
                                                  LPARAM lParam)
{
  yw_test_orb_timer_ctx_st *pstCtx =
      (yw_test_orb_timer_ctx_st *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

  if (WM_CREATE == uMsg)
  {
    CREATESTRUCTW *pstCs = (CREATESTRUCTW *)lParam;
    if (NULL != pstCs)
    {
      (void)SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)pstCs->lpCreateParams);
    }
    return 0;
  }
  if ((WM_CAPTURECHANGED == uMsg) && (NULL != pstCtx))
  {
    if (0 != yw_shell_orb_should_keep_del_on_capture_lost(&pstCtx->stFsm, pstCtx->bSimPhysDown))
    {
      pstCtx->u32CapKeepCount++;
    }
    else
    {
      yw_shell_orb_fsm_end_hold(&pstCtx->stFsm);
      (void)KillTimer(hwnd, 1u);
    }
    return 0;
  }
  if ((WM_TIMER == uMsg) && (NULL != pstCtx))
  {
    if (2u == wParam)
    {
      pstCtx->bTimedOut = 1;
      (void)KillTimer(hwnd, 1u);
      (void)KillTimer(hwnd, 2u);
      PostQuitMessage(0);
      return 0;
    }
    if (1u == wParam)
    {
      yw_shell_orb_timer_mode_et ePrevMode = pstCtx->stFsm.eTimerMode;
      yw_shell_orb_act_et eAct = YW_SHELL_ORB_ACT_NONE;

      if (0 == yw_shell_orb_fsm_is_del_holding(&pstCtx->stFsm))
      {
        pstCtx->bFailed = 1;
        PostQuitMessage(0);
        return 0;
      }
      if (0 == pstCtx->bSimPhysDown)
      {
        yw_shell_orb_fsm_end_hold(&pstCtx->stFsm);
        (void)KillTimer(hwnd, 1u);
        (void)KillTimer(hwnd, 2u);
        PostQuitMessage(0);
        return 0;
      }
      eAct = yw_shell_orb_fsm_on_timer(&pstCtx->stFsm);
      if (YW_SHELL_ORB_ACT_DEL_CHAR != eAct)
      {
        pstCtx->bFailed = 1;
        PostQuitMessage(0);
        return 0;
      }
      pstCtx->u32DelTicks++;
      if ((ePrevMode != pstCtx->stFsm.eTimerMode) || (0 == pstCtx->stFsm.bTimerActive))
      {
        pstCtx->u32RearmCount++;
        (void)KillTimer(hwnd, 1u);
        if ((0 != pstCtx->stFsm.bTimerActive) && (pstCtx->stFsm.u32TimerMs > 0u))
        {
          (void)SetTimer(hwnd, 1u, pstCtx->stFsm.u32TimerMs, NULL);
        }
      }
      /* 在 DEL_REPEAT 期间再模拟一次 WM_CAPTURECHANGED 验证不中断 65ms 周期连发 */
      if (2u == pstCtx->u32DelTicks)
      {
        (void)SendMessageW(hwnd, WM_CAPTURECHANGED, 0u, 0);
      }
      /* 连续 4 次删字后模拟物理松手，下次 WM_TIMER 自动收口结束 */
      if (pstCtx->u32DelTicks >= 4u)
      {
        pstCtx->bSimPhysDown = 0;
      }
      return 0;
    }
  }
  return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

/* YW-066: 真实 Win32 CreateWindowExW 隐藏窗 + WM_TIMER 周期连发验证（零桌面侵扰、零 SendInput） */
static int test_yw066_win32_orb_timer_repeat(void)
{
  static const wchar_t s_awCls[] = L"YiweiTestYw066OrbTimerClass";
  HINSTANCE hInst = GetModuleHandleW(NULL);
  WNDCLASSEXW stWc;
  yw_test_orb_timer_ctx_st stCtx;
  HWND hwnd = NULL;
  MSG stMsg;

  memset(&stWc, 0, sizeof(stWc));
  stWc.cbSize = (UINT)sizeof(stWc);
  stWc.lpfnWndProc = yw__test_yw066_timer_proc;
  stWc.hInstance = hInst;
  stWc.lpszClassName = s_awCls;
  (void)RegisterClassExW(&stWc);

  memset(&stCtx, 0, sizeof(stCtx));
  yw_shell_orb_fsm_init(&stCtx.stFsm);
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_VOICE_START == yw_shell_orb_fsm_click_main(&stCtx.stFsm));
  yw_shell_orb_fsm_set_voice_state(&stCtx.stFsm, (uint8)YW_WIN_VST_IDLE);
  stCtx.bSimPhysDown = 1;

  /* 隐藏无焦点工具窗（绝不调用 ShowWindow / SendInput，零桌面侵扰） */
  hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, s_awCls, L"", WS_POPUP, 0, 0, 1, 1,
                         NULL, NULL, hInst, &stCtx);
  YW_TEST_ASSERT(NULL != hwnd);

  yw_shell_orb_fsm_begin_del_hold(&stCtx.stFsm);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_HOLD == stCtx.stFsm.eTimerMode);
  YW_TEST_ASSERT(0u != SetTimer(hwnd, 1u, stCtx.stFsm.u32TimerMs, NULL));
  YW_TEST_ASSERT(0u != SetTimer(hwnd, 2u, 2500u, NULL));

  /* 在 DEL_HOLD 阶段模拟一次 WM_CAPTURECHANGED：物理键按下应保活不杀定时器 */
  (void)SendMessageW(hwnd, WM_CAPTURECHANGED, 0u, 0);
  YW_TEST_ASSERT(1u == stCtx.u32CapKeepCount);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_HOLD == stCtx.stFsm.eTimerMode);

  while (GetMessageW(&stMsg, NULL, 0u, 0u) > 0)
  {
    (void)TranslateMessage(&stMsg);
    (void)DispatchMessageW(&stMsg);
  }

  (void)KillTimer(hwnd, 1u);
  (void)KillTimer(hwnd, 2u);
  (void)DestroyWindow(hwnd);
  (void)UnregisterClassW(s_awCls, hInst);

  YW_TEST_ASSERT(0 == stCtx.bFailed);
  YW_TEST_ASSERT(0 == stCtx.bTimedOut);
  YW_TEST_ASSERT(4u == stCtx.u32DelTicks);
  /* 仅在 320ms DEL_HOLD -> 65ms DEL_REPEAT 切换时重装 1 次定时器，后续 65ms 原生周期连发零重装 */
  YW_TEST_ASSERT(1u == stCtx.u32RearmCount);
  YW_TEST_ASSERT(2u == stCtx.u32CapKeepCount);
  /* 物理松手后自动恢复 60s AUTO_COLLAPSE */
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_AUTO_COLLAPSE == stCtx.stFsm.eTimerMode);
  YW_TEST_ASSERT(1 == stCtx.stFsm.bTimerActive);
  return 0;
}
#endif

/* YW-066: 语音气泡双模式判定、无框多段累计拼接、流式预览组合与 16 字截尾验证 */
static int test_yw066_voice_bubble_dual_mode_and_accum(void)
{
  char acAccum[64];
  char acTiny[10];
  char acPrev[128];
  char acSmallPrev[16];
  wchar_t awClamp[64];

  /* 1. 无框多段累计安全追加与 UTF-8 码点边界截断 */
  acAccum[0] = '\0';
  YW_TEST_ASSERT(0u == yw_win_voice_accum_append(acAccum, sizeof(acAccum), ""));
  YW_TEST_ASSERT(0u == yw_win_voice_accum_append(acAccum, sizeof(acAccum), NULL));
  YW_TEST_ASSERT(strlen("第一句，") ==
                 yw_win_voice_accum_append(acAccum, sizeof(acAccum), "第一句，"));
  YW_TEST_ASSERT(strlen("第一句，第二句。") ==
                 yw_win_voice_accum_append(acAccum, sizeof(acAccum), "第二句。"));
  YW_TEST_ASSERT(0 == strcmp(acAccum, "第一句，第二句。"));

  /* 10 字节缓冲最多容纳 9 字节 = 3 个 3B 中文字符，绝不截断半个 UTF-8 码点 */
  acTiny[0] = '\0';
  YW_TEST_ASSERT(6u == yw_win_voice_accum_append(acTiny, sizeof(acTiny), "一二"));
  YW_TEST_ASSERT(9u == yw_win_voice_accum_append(acTiny, sizeof(acTiny), "三四五"));
  YW_TEST_ASSERT(0 == strcmp(acTiny, "一二三"));
  /* 满槽继续追加 4B Emoji 安全返回 9u 不写坏 NUL */
  YW_TEST_ASSERT(9u == yw_win_voice_accum_append(acTiny, sizeof(acTiny), "\xF0\x9F\x98\x80"));
  YW_TEST_ASSERT(0 == strcmp(acTiny, "一二三"));

  /* 2. 无框累计 + 流式预览组合（常规模拼接 + 超上限保尾流式词且不撕裂 UTF-8） */
  YW_TEST_ASSERT(strlen("第一句，第二句。正在说") ==
                 yw_win_voice_accum_compose_preview(acAccum, "正在说", acPrev, sizeof(acPrev)));
  YW_TEST_ASSERT(0 == strcmp(acPrev, "第一句，第二句。正在说"));

  YW_TEST_ASSERT(strlen("仅流式") ==
                 yw_win_voice_accum_compose_preview("", "仅流式", acPrev, sizeof(acPrev)));
  YW_TEST_ASSERT(0 == strcmp(acPrev, "仅流式"));

  /* 16B 缓冲最多 15B：前段 "一二三四五"(15B) + 尾段 "六七"(6B) -> 保留前段完整 UTF-8 尾 + "六七" */
  {
    size_t uLen = yw_win_voice_accum_compose_preview("一二三四五", "六七", acSmallPrev,
                                                     sizeof(acSmallPrev));
    YW_TEST_ASSERT((uLen > 0u) && (uLen < sizeof(acSmallPrev)));
    YW_TEST_ASSERT(0 == (uLen % 3u));
    YW_TEST_ASSERT(0 == strcmp(acSmallPrev + uLen - strlen("六七"), "六七"));
    YW_TEST_ASSERT(0 == strcmp(acSmallPrev, "三四五六七"));
  }

  /* 3. 16 字单行截尾：换行压平为空格，超 16 码点前置 '…'，代理对按 1 字计 */
  {
    char acClamp[128];

    (void)yw_shell_voice_tail_clamp_utf8("你好\n世界", 16u, acClamp, sizeof(acClamp));
    (void)yw_win_utf8_to_wide(acClamp, awClamp, 64u);
    YW_TEST_ASSERT(0 == wcscmp(awClamp, L"\x4F60\x597D \x4E16\x754C"));

    (void)yw_shell_voice_tail_clamp_utf8("0123456789abcdefghij", 16u, acClamp, sizeof(acClamp));
    (void)yw_win_utf8_to_wide(acClamp, awClamp, 64u);
    YW_TEST_ASSERT(L'\x2026' == awClamp[0]);
    YW_TEST_ASSERT(0 == wcscmp(awClamp + 1, L"456789abcdefghij"));

    (void)yw_shell_voice_tail_clamp_utf8("ABCDEFGHIJKLMNOP\xF0\x9F\x98\x80", 16u, acClamp,
                                         sizeof(acClamp));
    (void)yw_win_utf8_to_wide(acClamp, awClamp, 64u);
    YW_TEST_ASSERT(L'\x2026' == awClamp[0]);
    YW_TEST_ASSERT(L'B' == awClamp[1]);
    YW_TEST_ASSERT(0xD83Du == (uint32)awClamp[16]);
    YW_TEST_ASSERT(0xDE00u == (uint32)awClamp[17]);
    YW_TEST_ASSERT(L'\0' == awClamp[18]);
  }

  /* 4. 双模式交付后气泡收敛真值表 */
  /* 模式一（有输入框 TSF / SendInput）：落字后立即清气泡，保留底部音浪药丸 */
  YW_TEST_ASSERT(YW_VBAR_DUAL_CLEAR_BUBBLE ==
                 yw_win_voice_bubble_decide_after_deliver((int)YW_VC_DELIVER_TSF,
                                                          (uint8)YW_WIN_VST_REC, 0));
  YW_TEST_ASSERT(YW_VBAR_DUAL_CLEAR_BUBBLE ==
                 yw_win_voice_bubble_decide_after_deliver((int)YW_VC_DELIVER_SENDINPUT,
                                                          (uint8)YW_WIN_VST_REC, 0));
  YW_TEST_ASSERT(YW_VBAR_DUAL_CLEAR_BUBBLE ==
                 yw_win_voice_bubble_decide_after_deliver((int)YW_VC_DELIVER_TSF,
                                                          (uint8)YW_WIN_VST_ASR, 0));
  YW_TEST_ASSERT(YW_VBAR_DUAL_CLEAR_BUBBLE ==
                 yw_win_voice_bubble_decide_after_deliver((int)YW_VC_DELIVER_SENDINPUT,
                                                          (uint8)YW_WIN_VST_IDLE, 0));

  /* 模式二（无输入框复制兜底）：REC/ASR 仅更新累计预览不冲音浪，IDLE 终态才弹已复制 */
  YW_TEST_ASSERT(YW_VBAR_DUAL_UPDATE_PREVIEW ==
                 yw_win_voice_bubble_decide_after_deliver((int)YW_VC_DELIVER_COPIED,
                                                          (uint8)YW_WIN_VST_REC, 1));
  YW_TEST_ASSERT(YW_VBAR_DUAL_UPDATE_PREVIEW ==
                 yw_win_voice_bubble_decide_after_deliver((int)YW_VC_DELIVER_COPIED,
                                                          (uint8)YW_WIN_VST_ASR, 1));
  YW_TEST_ASSERT(YW_VBAR_DUAL_SHOW_COPIED ==
                 yw_win_voice_bubble_decide_after_deliver((int)YW_VC_DELIVER_COPIED,
                                                          (uint8)YW_WIN_VST_IDLE, 1));

  /* 去重空交付：无累计时清气泡防残影；有累计时 REC 保留预览、IDLE 结算已复制 */
  YW_TEST_ASSERT(YW_VBAR_DUAL_CLEAR_BUBBLE ==
                 yw_win_voice_bubble_decide_after_deliver((int)YW_VC_DELIVER_NONE,
                                                          (uint8)YW_WIN_VST_REC, 0));
  YW_TEST_ASSERT(YW_VBAR_DUAL_NONE ==
                 yw_win_voice_bubble_decide_after_deliver((int)YW_VC_DELIVER_NONE,
                                                          (uint8)YW_WIN_VST_REC, 1));
  YW_TEST_ASSERT(YW_VBAR_DUAL_SHOW_COPIED ==
                 yw_win_voice_bubble_decide_after_deliver((int)YW_VC_DELIVER_NONE,
                                                          (uint8)YW_WIN_VST_IDLE, 1));
  return 0;
}

static int test_yw068_shell_remote_asr_contract(void)
{
  char acOrig[256];
  char acJson[4096];
  yw_shell_remote_asr_cfg_st stCfg;
  yw_shell_remote_asr_cfg_st stParsed;
  const char *pcEscJson =
      "{\n"
      "  \"enabled\": true,\n"
      "  \"endpoint_url\": \"https:\\/\\/api.openai.com\\/v1\\/audio\\/transcriptions\",\n"
      "  \"model\": \"\\u0071wen3-\\u4e2d\\u6587\",\n"
      "  \"partial_model\": \"fast\\r\\n\\u0007-asr\",\n"
      "  \"api_key_enc\": \"\",\n"
      "  \"timeout_ms\": 120,\n"
      "  \"fallback_local\": false,\n"
      "  \"extra_nested\": {\"arr\": [1, true, null, \"ok\"]}\n"
      "}\n";

  /* 1. canonical_origin：默认端口、小写、IPv6 字面量与非法输入 */
  YW_TEST_ASSERT(1 == yw_shell_remote_asr_canonical_origin(
                          "https://API.OpenAI.com/v1/audio/transcriptions", acOrig, sizeof(acOrig)));
  YW_TEST_ASSERT(0 == strcmp(acOrig, "https://api.openai.com:443"));
  YW_TEST_ASSERT(1 == yw_shell_remote_asr_canonical_origin(
                          "https://API.OpenAI.com:8443/v1/audio/transcriptions", acOrig,
                          sizeof(acOrig)));
  YW_TEST_ASSERT(0 == strcmp(acOrig, "https://api.openai.com:8443"));
  YW_TEST_ASSERT(1 == yw_shell_remote_asr_canonical_origin(
                          "http://LOCALHOST/v1/audio/transcriptions", acOrig, sizeof(acOrig)));
  YW_TEST_ASSERT(0 == strcmp(acOrig, "http://localhost:80"));
  YW_TEST_ASSERT(1 == yw_shell_remote_asr_canonical_origin(
                          "http://[::1]:8765/v1/audio/transcriptions", acOrig, sizeof(acOrig)));
  YW_TEST_ASSERT(0 == strcmp(acOrig, "http://[::1]:8765"));
  YW_TEST_ASSERT(1 == yw_shell_remote_asr_canonical_origin(
                          "https://[2001:DB8::1]/v1/audio/transcriptions", acOrig, sizeof(acOrig)));
  YW_TEST_ASSERT(0 == strcmp(acOrig, "https://[2001:db8::1]:443"));
  YW_TEST_ASSERT(0 == yw_shell_remote_asr_canonical_origin("", acOrig, sizeof(acOrig)));
  YW_TEST_ASSERT(0 == yw_shell_remote_asr_canonical_origin("ftp://127.0.0.1/v1", acOrig,
                                                           sizeof(acOrig)));
  YW_TEST_ASSERT(0 == yw_shell_remote_asr_canonical_origin("https://user@api.openai.com/v1", acOrig,
                                                           sizeof(acOrig)));
  YW_TEST_ASSERT(0 == yw_shell_remote_asr_canonical_origin("http://localhost:0/v1", acOrig,
                                                           sizeof(acOrig)));
  YW_TEST_ASSERT(0 == yw_shell_remote_asr_canonical_origin("http://[::1]bad/v1", acOrig,
                                                           sizeof(acOrig)));

  /* 2. timeout_ms 三端统一钳制：<=0 -> 8000，其余 [500, 60000] */
  YW_TEST_ASSERT(8000 == yw_shell_remote_asr_clamp_timeout_ms(-100));
  YW_TEST_ASSERT(8000 == yw_shell_remote_asr_clamp_timeout_ms(0));
  YW_TEST_ASSERT(500 == yw_shell_remote_asr_clamp_timeout_ms(1));
  YW_TEST_ASSERT(500 == yw_shell_remote_asr_clamp_timeout_ms(499));
  YW_TEST_ASSERT(500 == yw_shell_remote_asr_clamp_timeout_ms(500));
  YW_TEST_ASSERT(12345 == yw_shell_remote_asr_clamp_timeout_ms(12345));
  YW_TEST_ASSERT(60000 == yw_shell_remote_asr_clamp_timeout_ms(60000));
  YW_TEST_ASSERT(60000 == yw_shell_remote_asr_clamp_timeout_ms(999999));

  /* 3. JSON 解析：支持 \/ 与 \uXXXX 反转义、timeout 钳制、partial_model 清洗与非法 JSON 拒收 */
  YW_TEST_ASSERT(1 == yw_shell_remote_asr_parse_json(pcEscJson, strlen(pcEscJson), &stParsed));
  YW_TEST_ASSERT(1 == stParsed.bEnabled);
  YW_TEST_ASSERT(0 == strcmp(stParsed.acEndpointUrl,
                             "https://api.openai.com/v1/audio/transcriptions"));
  YW_TEST_ASSERT(0 == strcmp(stParsed.acModel, "qwen3-\xE4\xB8\xAD\xE6\x96\x87"));
  YW_TEST_ASSERT(0 == strcmp(stParsed.acPartialModel, "fast  -asr"));
  YW_TEST_ASSERT(500 == stParsed.i32TimeoutMs);
  YW_TEST_ASSERT(0 == stParsed.bFallbackLocal);

  YW_TEST_ASSERT(0 == yw_shell_remote_asr_parse_json("[]", 2u, &stParsed));
  YW_TEST_ASSERT(0 == yw_shell_remote_asr_parse_json("{\"enabled\":true", 15u, &stParsed));
  YW_TEST_ASSERT(0 == yw_shell_remote_asr_parse_json("{} trailing", 11u, &stParsed));
  YW_TEST_ASSERT(0 == yw_shell_remote_asr_parse_json("not json", 8u, &stParsed));

  /* 4. JSON 格式化硬守卫：禁明文 api_key，非空 api_key_enc 必带 dpapi: 前缀，禁公网 http */
  yw_shell_remote_asr_cfg_defaults(&stCfg);
  stCfg.bEnabled = 1;
  (void)snprintf(stCfg.acEndpointUrl, sizeof(stCfg.acEndpointUrl),
                 "https://api.openai.com/v1/audio/transcriptions");
  (void)snprintf(stCfg.acApiKeyEnc, sizeof(stCfg.acApiKeyEnc), "sk-test-dummy-0007");
  YW_TEST_ASSERT(0 == yw_shell_remote_asr_format_json(&stCfg, acJson, sizeof(acJson)));
  (void)snprintf(stCfg.acApiKeyEnc, sizeof(stCfg.acApiKeyEnc), "dpapi:");
  YW_TEST_ASSERT(0 == yw_shell_remote_asr_format_json(&stCfg, acJson, sizeof(acJson)));

  (void)snprintf(stCfg.acApiKeyEnc, sizeof(stCfg.acApiKeyEnc), "dpapi:QUJDMTIz");
  stCfg.i32TimeoutMs = 99999;
  YW_TEST_ASSERT(1 == yw_shell_remote_asr_format_json(&stCfg, acJson, sizeof(acJson)));
  YW_TEST_ASSERT(NULL == strstr(acJson, "\"api_key\""));
  YW_TEST_ASSERT(NULL != strstr(acJson, "\"api_key_enc\": \"dpapi:QUJDMTIz\""));
  YW_TEST_ASSERT(NULL != strstr(acJson, "\"timeout_ms\": 60000"));
  YW_TEST_ASSERT(1 == yw_shell_remote_asr_parse_json(acJson, strlen(acJson), &stParsed));
  YW_TEST_ASSERT(60000 == stParsed.i32TimeoutMs);
  YW_TEST_ASSERT(0 == strcmp(stParsed.acApiKeyEnc, "dpapi:QUJDMTIz"));

  /* Mac Keychain 模式：允许 acApiKeyEnc 为空串 */
  stCfg.acApiKeyEnc[0] = '\0';
  YW_TEST_ASSERT(1 == yw_shell_remote_asr_format_json(&stCfg, acJson, sizeof(acJson)));
  YW_TEST_ASSERT(NULL != strstr(acJson, "\"api_key_enc\": \"\""));
  return 0;
}

static int test_yw069_shell_voice_common_contract(void)
{
  /* 1. yw_shell_voice_fsm: bOtherModsHeld / !bVoiceActive松手归NONE / START_LOCK置bSuppressNextUp /
   *    bIsRepeat / set_active(0)与on_voice_state(IDLE)清bEnterDown */
  {
    yw_shell_hk_fsm_st stFsm;
    yw_shell_hotkey_st stHk;
    int bCons = 0;

    yw_shell_hk_fsm_init(&stFsm, NULL);
    /* bOtherModsHeld=1 立即置脏，按满 300ms 也不触发 START_HOLD */
    YW_TEST_ASSERT(YW_SHELL_HK_ACT_NONE ==
                   yw_shell_hk_fsm_feed(&stFsm, YW_SHELL_KEY_RALT, 0, 0, 0, 1, 0,
                                        YW_SHELL_MOD_CTRL | YW_SHELL_MOD_ALT, 1000u, &bCons));
    YW_TEST_ASSERT(1 == stFsm.bHkDirty);
    YW_TEST_ASSERT(YW_SHELL_HK_ACT_NONE == yw_shell_hk_fsm_poll_hold(&stFsm, 1300u));
    YW_TEST_ASSERT(YW_SHELL_HK_ACT_NONE ==
                   yw_shell_hk_fsm_feed(&stFsm, YW_SHELL_KEY_RALT, 1, 0, 0, 0, 0, 0u, 1320u,
                                        &bCons));

    /* 单修饰未起录（bVoiceActive=0）长按松手统一返回 NONE，不误发 STOP */
    YW_TEST_ASSERT(YW_SHELL_HK_ACT_NONE ==
                   yw_shell_hk_fsm_feed(&stFsm, YW_SHELL_KEY_RALT, 0, 0, 0, 0, 0, YW_SHELL_MOD_ALT,
                                        2000u, &bCons));
    YW_TEST_ASSERT(YW_SHELL_HK_ACT_NONE ==
                   yw_shell_hk_fsm_feed(&stFsm, YW_SHELL_KEY_RALT, 1, 0, 0, 0, 0, 0u, 2400u,
                                        &bCons));
    YW_TEST_ASSERT(0u == stFsm.u64HkLastUpMs);

    /* 双击进 START_LOCK 必置 bSuppressNextUp=1，松手清抑制且不 arm 三击 */
    YW_TEST_ASSERT(YW_SHELL_HK_ACT_NONE ==
                   yw_shell_hk_fsm_feed(&stFsm, YW_SHELL_KEY_RALT, 0, 0, 0, 0, 0, YW_SHELL_MOD_ALT,
                                        3000u, &bCons));
    YW_TEST_ASSERT(YW_SHELL_HK_ACT_NONE ==
                   yw_shell_hk_fsm_feed(&stFsm, YW_SHELL_KEY_RALT, 1, 0, 0, 0, 0, 0u, 3060u,
                                        &bCons));
    YW_TEST_ASSERT(YW_SHELL_HK_ACT_START_LOCK ==
                   yw_shell_hk_fsm_feed(&stFsm, YW_SHELL_KEY_RALT, 0, 0, 0, 0, 0, YW_SHELL_MOD_ALT,
                                        3200u, &bCons));
    YW_TEST_ASSERT(1 == stFsm.bSuppressNextUp);
    YW_TEST_ASSERT(YW_SHELL_HK_ACT_NONE ==
                   yw_shell_hk_fsm_feed(&stFsm, YW_SHELL_KEY_RALT, 1, 0, 0, 0, 0, 0u, 3260u,
                                        &bCons));
    YW_TEST_ASSERT(0 == stFsm.bSuppressNextUp);
    YW_TEST_ASSERT(0u == stFsm.u64HkLastUpMs);

    /* bIsRepeat=1 在 REC 态按 Enter 仅消费不触发停录；正常 Enter 置 bEnterDown=1 */
    YW_TEST_ASSERT(YW_SHELL_HK_ACT_NONE ==
                   yw_shell_hk_fsm_feed(&stFsm, YW_SHELL_KEY_RETURN, 0, 0, 1, 0, 0, 0u, 3400u,
                                        &bCons));
    YW_TEST_ASSERT(1 == bCons);
    YW_TEST_ASSERT(1 == stFsm.bVoiceActive);
    YW_TEST_ASSERT(YW_SHELL_HK_ACT_STOP ==
                   yw_shell_hk_fsm_feed(&stFsm, YW_SHELL_KEY_RETURN, 0, 0, 0, 0, 0, 0u, 3450u,
                                        &bCons));
    YW_TEST_ASSERT(1 == stFsm.bEnterDown);

    /* 无 KeyUp 平台通过 set_active(0) 与 on_voice_state(IDLE) 同步清零 bEnterDown */
    yw_shell_hk_fsm_set_active(&stFsm, 0);
    YW_TEST_ASSERT(0 == stFsm.bEnterDown);
    YW_TEST_ASSERT(0 == stFsm.bVoiceStopping);

    yw_shell_hk_fsm_set_active(&stFsm, 1);
    YW_TEST_ASSERT(YW_SHELL_HK_ACT_STOP ==
                   yw_shell_hk_fsm_feed(&stFsm, YW_SHELL_KEY_RETURN, 0, 0, 0, 0, 0, 0u, 4000u,
                                        &bCons));
    YW_TEST_ASSERT(1 == stFsm.bEnterDown);
    /* 停止态防过期 REC 心跳回冲 */
    YW_TEST_ASSERT(0 == yw_shell_hk_fsm_on_voice_state(&stFsm, YW_SHELL_VST_REC, 77u, 77u));
    YW_TEST_ASSERT(1 == stFsm.bVoiceStopping);
    /* IDLE 复位同时清零 bEnterDown */
    YW_TEST_ASSERT(1 == yw_shell_hk_fsm_on_voice_state(&stFsm, YW_SHELL_VST_IDLE, 77u, 77u));
    YW_TEST_ASSERT(0 == stFsm.bEnterDown);

    /* FKey bIsRepeat=1 保护 */
    yw_shell_hotkey_init_default(&stHk);
    stHk.u8Kind = (uint8)YW_SHELL_HK_FKEY;
    stHk.u16Keycode = (uint16)(YW_SHELL_KEY_F1 + 4u);
    stHk.u32ModMask = 0u;
    yw_shell_hk_fsm_init(&stFsm, &stHk);
    YW_TEST_ASSERT(YW_SHELL_HK_ACT_NONE ==
                   yw_shell_hk_fsm_feed(&stFsm, stHk.u16Keycode, 0, 0, 1, 0, 0, 0u, 5000u, &bCons));
    YW_TEST_ASSERT(0 == stFsm.bVoiceActive);
  }

  /* 2. yw_shell_voice_draft: replace_full（允许更短文本、不刷时间戳、置顶）与 preview(bTrimEdges) */
  {
    yw_shell_voice_draft_ring_st stRing;
    char acSavedTime[8];
    char acPrev[64];

    yw_shell_voice_draft_init(&stRing);
    yw_shell_voice_draft_append(&stRing, 1001u, "很长的原始口播句子第一版内容。");
    yw_shell_voice_draft_append(&stRing, 1002u, "第二句内容。");
    (void)snprintf(stRing.astEntries[1].acTimeHHMM, sizeof(stRing.astEntries[1].acTimeHHMM),
                   "09:15");
    memcpy(acSavedTime, stRing.astEntries[1].acTimeHHMM, sizeof(acSavedTime));

    yw_shell_voice_draft_replace_full(&stRing, 1001u, "精简版");
    YW_TEST_ASSERT(2u == yw_shell_voice_draft_count(&stRing));
    YW_TEST_ASSERT(1001u == yw_shell_voice_draft_get(&stRing, 0u)->u64UtterID);
    YW_TEST_ASSERT(0 == strcmp(yw_shell_voice_draft_get(&stRing, 0u)->pcText, "精简版"));
    YW_TEST_ASSERT(0 == strcmp(yw_shell_voice_draft_get(&stRing, 0u)->acTimeHHMM, acSavedTime));

    /* 不存在的 utterId 由 replace_full 新建置顶 */
    yw_shell_voice_draft_replace_full(&stRing, 1003u, "新建全文");
    YW_TEST_ASSERT(3u == yw_shell_voice_draft_count(&stRing));
    YW_TEST_ASSERT(1003u == yw_shell_voice_draft_get(&stRing, 0u)->u64UtterID);

    /* preview bTrimEdges=1 裁剪首尾空白并压平 \r\n */
    yw_shell_voice_draft_preview("  \r\n第一行\r\n第二行  ", acPrev, sizeof(acPrev), 16u, 1);
    YW_TEST_ASSERT(0 == strcmp(acPrev, "第一行 第二行"));
    yw_shell_voice_draft_fini(&stRing);
  }

  /* 3. yw_shell_voice_text: is_mid_sentence / trim_mid_sentence / extract_context_terms_utf8 /
   *    tail_clamp_utf8 */
  {
    char acBuf[64];
    char aacTerms[YW_SHELL_VOICE_CTX_TERM_MAX][YW_SHELL_VOICE_CTX_TERM_CAP];
    const char *pcCtx =
        "前面是中文描述 FooBar_1 alpha-2 12345 .dot_term. beta3 FooBar_1 CMakeLists.txt";
    uint32 u32Cnt = 0u;

    YW_TEST_ASSERT(1 == yw_shell_voice_is_mid_sentence_char(0x4E2Du));
    YW_TEST_ASSERT(1 == yw_shell_voice_is_mid_sentence_char(0xFF0Cu));
    YW_TEST_ASSERT(1 == yw_shell_voice_is_mid_sentence_char(0x3001u));
    YW_TEST_ASSERT(0 == yw_shell_voice_is_mid_sentence_char(0x3002u));

    (void)snprintf(acBuf, sizeof(acBuf), "这是测试。");
    YW_TEST_ASSERT(strlen("这是测试") == yw_shell_voice_trim_mid_sentence(acBuf, 1));
    YW_TEST_ASSERT(0 == strcmp(acBuf, "这是测试"));

    u32Cnt = yw_shell_voice_extract_context_terms_utf8(pcCtx, strlen(pcCtx), aacTerms,
                                                       YW_SHELL_VOICE_CTX_TERM_MAX);
    YW_TEST_ASSERT(5u == u32Cnt);
    YW_TEST_ASSERT(0 == strcmp(aacTerms[0], "CMakeLists.txt"));
    YW_TEST_ASSERT(0 == strcmp(aacTerms[1], "FooBar_1"));
    YW_TEST_ASSERT(0 == strcmp(aacTerms[2], "beta3"));
    YW_TEST_ASSERT(0 == strcmp(aacTerms[3], "dot_term"));
    YW_TEST_ASSERT(0 == strcmp(aacTerms[4], "alpha-2"));

    /* tail_clamp_utf8: \r\n 压平为单空格 + 中文/4字节Emoji 末 N 字安全截尾 */
    YW_TEST_ASSERT(yw_shell_voice_tail_clamp_utf8("短句\r\n第二行", 16u, acBuf, sizeof(acBuf)) >
                   0u);
    YW_TEST_ASSERT(0 == strcmp(acBuf, "短句 第二行"));

    YW_TEST_ASSERT(yw_shell_voice_tail_clamp_utf8("一二三四五六七八九十甲乙丙丁戊己庚辛", 6u,
                                                  acBuf, sizeof(acBuf)) > 0u);
    YW_TEST_ASSERT(0 == strcmp(acBuf, "\xE2\x80\xA6丙丁戊己庚辛"));

    YW_TEST_ASSERT(yw_shell_voice_tail_clamp_utf8(
                       "\xF0\x9F\x98\x80\xF0\x9F\x98\x81\xF0\x9F\x98\x82\xF0\x9F\x98\x83", 2u,
                       acBuf, sizeof(acBuf)) > 0u);
    YW_TEST_ASSERT(0 == strcmp(acBuf, "\xE2\x80\xA6\xF0\x9F\x98\x82\xF0\x9F\x98\x83"));
  }
  return 0;
}

/* YW-075: 悬浮球禁用系统触控长按方框手势标志、PT_TOUCH/PT_PEN 拦截与触控长按连删状态机 */
static int test_yw075_orb_touch_pointer_and_gesture_flags(void)
{
  uint32 u32Flags = yw_win_orb_tablet_gesture_flags();
  yw_shell_orb_fsm_st stOrb;

  /* 1. Tablet 手势禁用位掩码必须覆盖 PRESSANDHOLD / PENTAPFEEDBACK / TOUCHSWITCH(0x8000) / FLICKS / SMOOTHSCROLLING，绝不误开 ENABLE_FLICKSONCONTEXT(0x20000) */
  YW_TEST_ASSERT(0u != (u32Flags & 0x00000001u)); /* TABLET_DISABLE_PRESSANDHOLD */
  YW_TEST_ASSERT(0u != (u32Flags & 0x00000008u)); /* TABLET_DISABLE_PENTAPFEEDBACK */
  YW_TEST_ASSERT(0u != (u32Flags & 0x00008000u)); /* TABLET_DISABLE_TOUCHSWITCH */
  YW_TEST_ASSERT(0u != (u32Flags & 0x00010000u)); /* TABLET_DISABLE_FLICKS */
  YW_TEST_ASSERT(0u == (u32Flags & 0x00020000u)); /* TABLET_ENABLE_FLICKSONCONTEXT 必为 0 */
  YW_TEST_ASSERT(0u != (u32Flags & 0x00080000u)); /* TABLET_DISABLE_SMOOTHSCROLLING */

  /* 2. 原生指针分流与触控保活判定：WM_TIMER 下 GetPointerInfo 返回 FALSE(ERROR_NO_DATA) 必须保活；CANCELED/失接触立即停止 */
  YW_TEST_ASSERT(1 == yw_win_orb_is_touch_pointer_type(2u)); /* PT_TOUCH */
  YW_TEST_ASSERT(1 == yw_win_orb_is_touch_pointer_type(3u)); /* PT_PEN */
  YW_TEST_ASSERT(0 == yw_win_orb_is_touch_pointer_type(4u)); /* PT_MOUSE */
  YW_TEST_ASSERT(0 == yw_win_orb_is_touch_pointer_type(1u)); /* PT_POINTER */
  YW_TEST_ASSERT(0 == yw_win_orb_is_touch_pointer_type(5u)); /* PT_TOUCHPAD */
  YW_TEST_ASSERT(0 == yw_win_orb_is_touch_pointer_type(0u));
  YW_TEST_ASSERT(0 == yw_win_orb_touch_ptr_alive(0, 0, 0u));
  YW_TEST_ASSERT(0 == yw_win_orb_touch_ptr_alive(0, 1, 0x00000004u));
  YW_TEST_ASSERT(1 == yw_win_orb_touch_ptr_alive(1, 0, 0u)); /* WM_TIMER ERROR_NO_DATA 不误停 */
  YW_TEST_ASSERT(1 == yw_win_orb_touch_ptr_alive(1, 1, 0x00000004u)); /* INCONTACT */
  YW_TEST_ASSERT(0 == yw_win_orb_touch_ptr_alive(1, 1, 0x00000000u)); /* 失接触 */
  YW_TEST_ASSERT(0 == yw_win_orb_touch_ptr_alive(1, 1, 0x00008000u)); /* CANCELED */
  YW_TEST_ASSERT(0 == yw_win_orb_touch_ptr_alive(1, 1, 0x00008004u)); /* INCONTACT|CANCELED */

  /* 3. 触控长按删除状态机（不依赖鼠标左键）：320ms 首拍切 65ms 连发 -> 拖离暂停 -> 回位续删 -> 失接触立即终止 */
  yw_shell_orb_fsm_init(&stOrb);
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_VOICE_START == yw_shell_orb_fsm_click_main(&stOrb));
  yw_shell_orb_fsm_set_voice_state(&stOrb, (uint8)YW_WIN_VST_IDLE);
  YW_TEST_ASSERT(YW_SHELL_ORB_DEL_TICK_STOP == yw_shell_orb_fsm_step_del_timer(&stOrb, 1, 1));

  yw_shell_orb_fsm_begin_del_hold(&stOrb);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_HOLD == stOrb.eTimerMode);
  YW_TEST_ASSERT(YW_SHELL_ORB_DEL_HOLD_MS == stOrb.u32TimerMs);

  /* 320ms 到点且触控仍在接触+命中删除键 -> 触发删字并切到 65ms DEL_REPEAT */
  YW_TEST_ASSERT(YW_SHELL_ORB_DEL_TICK_FIRE == yw_shell_orb_fsm_step_del_timer(&stOrb, 1, 1));
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_REPEAT == stOrb.eTimerMode);
  YW_TEST_ASSERT(YW_SHELL_ORB_DEL_REPEAT_MS == stOrb.u32TimerMs);

  /* 65ms 周期连发 */
  YW_TEST_ASSERT(YW_SHELL_ORB_DEL_TICK_FIRE == yw_shell_orb_fsm_step_del_timer(&stOrb, 1, 1));
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_REPEAT == stOrb.eTimerMode);

  /* 手指拖离删除键命中区（仍在接触）：暂停删字但不杀连删态 */
  YW_TEST_ASSERT(YW_SHELL_ORB_DEL_TICK_PAUSE == yw_shell_orb_fsm_step_del_timer(&stOrb, 1, 0));
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_REPEAT == stOrb.eTimerMode);
  YW_TEST_ASSERT(1 == yw_shell_orb_fsm_is_del_holding(&stOrb));

  /* 手指拖回删除键命中区：恢复 65ms 连发 */
  YW_TEST_ASSERT(YW_SHELL_ORB_DEL_TICK_FIRE == yw_shell_orb_fsm_step_del_timer(&stOrb, 1, 1));

  /* 离屏/失接触（bInputDown=0，即使坐标仍在删除键）：立即终止连删并恢复 60s 自动收起 */
  YW_TEST_ASSERT(YW_SHELL_ORB_DEL_TICK_STOP == yw_shell_orb_fsm_step_del_timer(&stOrb, 0, 1));
  YW_TEST_ASSERT(0 == yw_shell_orb_fsm_is_del_holding(&stOrb));
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_AUTO_COLLAPSE == stOrb.eTimerMode);
  YW_TEST_ASSERT(YW_SHELL_ORB_AUTO_COLLAPSE_MS == stOrb.u32TimerMs);

  /* DEL_HOLD 阶段即拖离删除键：先切 65ms 暂停不误删，随后失接触立刻收口 */
  yw_shell_orb_fsm_begin_del_hold(&stOrb);
  YW_TEST_ASSERT(YW_SHELL_ORB_DEL_TICK_PAUSE == yw_shell_orb_fsm_step_del_timer(&stOrb, 1, 0));
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_REPEAT == stOrb.eTimerMode);
  YW_TEST_ASSERT(YW_SHELL_ORB_DEL_TICK_STOP == yw_shell_orb_fsm_step_del_timer(&stOrb, 0, 0));
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_AUTO_COLLAPSE == stOrb.eTimerMode);
  return 0;
}

/* TC-L1-01..03 (YW-077): KEYCHAIN_SVC 单真源 + 500 热词无截断解码 + 三端热键 UTF-8 格式化 */
static int test_yw077_shell_common_contract(void)
{
  /* TC-L1-01: YW_SHELL_REMOTE_ASR_KEYCHAIN_SVC 单真源 */
  YW_TEST_ASSERT(0 == strcmp(YW_SHELL_REMOTE_ASR_KEYCHAIN_SVC, "com.yiwei.inputmethod.remote_asr"));

  /* TC-L1-02: 500 条热词 TLV 编解码无截断 + 超 500 上限安全封顶（全程堆分配防爆栈） */
  YW_TEST_ASSERT(500u == YW_SHELL_P1_HOTWORD_MAX);
  YW_TEST_ASSERT(YW_IPC_HOTWORD_MAX == YW_SHELL_P1_HOTWORD_MAX);
  {
    uint8 *pu8Wire = (uint8 *)malloc(65536u);
    yw_shell_p1_hotword_list_st *pstList =
        (yw_shell_p1_hotword_list_st *)calloc(1u, sizeof(*pstList));
    dm_tlv_wr_st stWr;
    uint32 u32I = 0u;
    int bOk = 1;

    YW_TEST_ASSERT((NULL != pu8Wire) && (NULL != pstList));
    dm_tlv_wr_init(&stWr, pu8Wire, 65536u);
    if ((0 != dm_tlv_put_u32(&stWr, YW_T_HOTWORD_VER, 7u)) ||
        (0 != dm_tlv_put_u32(&stWr, YW_T_MANUAL_CNT, 500u)) ||
        (0 != dm_tlv_put_u32(&stWr, YW_T_AUTO_CNT, 200u)))
    {
      bOk = 0;
    }
    for (u32I = 0u; (u32I < 500u) && (0 != bOk); u32I++)
    {
      char acWord[32];
      (void)snprintf(acWord, sizeof(acWord), "Term_%03u", (unsigned)u32I);
      if (0 != dm_tlv_put_str(&stWr, YW_T_WORD_UTF8, acWord))
      {
        bOk = 0;
      }
    }
    if ((0 != bOk) && (0 != yw_shell_p1_decode_hotword_list(pu8Wire, dm_tlv_wr_len(&stWr), pstList)))
    {
      bOk = 0;
    }
    if ((0 != bOk) &&
        ((7u != pstList->u32Ver) || (500u != pstList->u32ManualCnt) ||
         (200u != pstList->u32AutoCnt) || (500u != pstList->u32WordCount) ||
         (0 != strcmp(pstList->aacWords[0], "Term_000")) ||
         (0 != strcmp(pstList->aacWords[63], "Term_063")) ||
         (0 != strcmp(pstList->aacWords[64], "Term_064")) ||
         (0 != strcmp(pstList->aacWords[119], "Term_119")) ||
         (0 != strcmp(pstList->aacWords[499], "Term_499"))))
    {
      bOk = 0;
    }
    /* 追加超上限 5 条，验证解码封顶 500 条无越界 */
    for (u32I = 500u; (u32I < 505u) && (0 != bOk); u32I++)
    {
      char acExtra[32];
      (void)snprintf(acExtra, sizeof(acExtra), "Term_%03u", (unsigned)u32I);
      if (0 != dm_tlv_put_str(&stWr, YW_T_WORD_UTF8, acExtra))
      {
        bOk = 0;
      }
    }
    if ((0 != bOk) &&
        ((0 != yw_shell_p1_decode_hotword_list(pu8Wire, dm_tlv_wr_len(&stWr), pstList)) ||
         (500u != pstList->u32WordCount) || (0 != strcmp(pstList->aacWords[499], "Term_499"))))
    {
      bOk = 0;
    }
    free(pstList);
    free(pu8Wire);
    YW_TEST_ASSERT(1 == bOk);
  }

  /* TC-L1-03: yw_shell_hotkey_format_utf8 覆盖三端单修饰/Fn/F1..F24/组合键/非法值/小缓冲安全截断 */
  {
    yw_shell_hotkey_st stHk;
    char acOut[64];
    char acGuard[16];
    size_t uLen = 0u;

    /* 1. 默认 RALT 与各单修饰键 + Fn */
    yw_shell_hotkey_init_default(&stHk);
    uLen = yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_MACOS, acOut, sizeof(acOut));
    YW_TEST_ASSERT((uLen == strlen(acOut)) && (0 == strcmp(acOut, "右 Option")));
    uLen = yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_WINDOWS, acOut, sizeof(acOut));
    YW_TEST_ASSERT((uLen == strlen(acOut)) && (0 == strcmp(acOut, "右 Alt")));
    uLen = yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acOut, sizeof(acOut));
    YW_TEST_ASSERT((uLen == strlen(acOut)) && (0 == strcmp(acOut, "右 Alt")));

    stHk.u16Keycode = YW_SHELL_KEY_LALT;
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_MACOS, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "左 Option"));
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "左 Alt"));

    stHk.u16Keycode = YW_SHELL_KEY_LCTRL;
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_WINDOWS, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "左 Ctrl"));
    stHk.u16Keycode = YW_SHELL_KEY_RCTRL;
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "右 Ctrl"));

    stHk.u16Keycode = YW_SHELL_KEY_LMETA;
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_MACOS, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "左 Cmd"));
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_WINDOWS, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "左 Win"));
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "左 Super"));

    stHk.u16Keycode = YW_SHELL_KEY_FN;
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_MACOS, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "Fn"));
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "Fn"));

    /* 2. F1..F24 */
    yw_shell_hotkey_init_default(&stHk);
    stHk.u8Kind = (uint8)YW_SHELL_HK_FKEY;
    stHk.u16Keycode = YW_SHELL_KEY_F1;
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "F1"));
    stHk.u16Keycode = (uint16)(YW_SHELL_KEY_F1 + 11u);
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_WINDOWS, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "F12"));
    stHk.u16Keycode = YW_SHELL_KEY_F24;
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_MACOS, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "F24"));

    /* 3. 组合键 META+Shift+V / Ctrl+Alt+Space / Ctrl+F18 / Shift+9 */
    yw_shell_hotkey_init_default(&stHk);
    stHk.u8Kind = (uint8)YW_SHELL_HK_COMBO;
    stHk.u32ModMask = YW_SHELL_MOD_META | YW_SHELL_MOD_SHIFT;
    stHk.u16Keycode = (uint16)'v';
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_MACOS, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "Cmd+Shift+V"));
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_WINDOWS, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "Win+Shift+V"));
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "Super+Shift+V"));

    stHk.u32ModMask = YW_SHELL_MOD_CTRL | YW_SHELL_MOD_ALT;
    stHk.u16Keycode = YW_SHELL_KEY_SPACE;
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_MACOS, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "Ctrl+Option+Space"));
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "Ctrl+Alt+Space"));

    stHk.u32ModMask = YW_SHELL_MOD_CTRL;
    stHk.u16Keycode = (uint16)(YW_SHELL_KEY_F1 + 17u);
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_WINDOWS, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "Ctrl+F18"));

    stHk.u32ModMask = YW_SHELL_MOD_SHIFT;
    stHk.u16Keycode = (uint16)'9';
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "Shift+9"));

    /* 4. 非法值回落默认右 Alt/Option */
    (void)yw_shell_hotkey_format_utf8(NULL, (uint8)YW_CLIENT_OS_MACOS, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "右 Option"));
    (void)yw_shell_hotkey_format_utf8(NULL, (uint8)YW_CLIENT_OS_LINUX, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "右 Alt"));

    memset(&stHk, 0, sizeof(stHk));
    stHk.u8Kind = 99u;
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_WINDOWS, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "右 Alt"));

    stHk.u8Kind = (uint8)YW_SHELL_HK_SINGLE_MOD;
    stHk.u16Keycode = YW_SHELL_KEY_LSHIFT;
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_MACOS, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "右 Option"));

    stHk.u8Kind = (uint8)YW_SHELL_HK_FKEY;
    stHk.u16Keycode = 0xE119u;
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "右 Alt"));

    stHk.u8Kind = (uint8)YW_SHELL_HK_COMBO;
    stHk.u32ModMask = 0u;
    stHk.u16Keycode = (uint16)'v';
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "右 Alt"));

    stHk.u32ModMask = YW_SHELL_MOD_CTRL;
    stHk.u16Keycode = YW_SHELL_KEY_RALT;
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_MACOS, acOut, sizeof(acOut));
    YW_TEST_ASSERT(0 == strcmp(acOut, "右 Option"));

    /* 5. 小缓冲 UTF-8 安全截断无溢出（含边界哨兵校验） */
    yw_shell_hotkey_init_default(&stHk);
    YW_TEST_ASSERT(0u == yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, NULL, 16u));
    YW_TEST_ASSERT(0u == yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acOut, 0u));

    memset(acGuard, 0x5A, sizeof(acGuard));
    uLen = yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acGuard, 1u);
    YW_TEST_ASSERT((0u == uLen) && ('\0' == acGuard[0]) && (0x5A == acGuard[1]));

    memset(acGuard, 0x5A, sizeof(acGuard));
    uLen = yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acGuard, 3u);
    YW_TEST_ASSERT((0u == uLen) && ('\0' == acGuard[0]) && (0x5A == acGuard[3]));

    memset(acGuard, 0x5A, sizeof(acGuard));
    uLen = yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acGuard, 4u);
    YW_TEST_ASSERT((3u == uLen) && (0 == strcmp(acGuard, "右")) && (0x5A == acGuard[4]));

    stHk.u8Kind = (uint8)YW_SHELL_HK_COMBO;
    stHk.u32ModMask = YW_SHELL_MOD_META | YW_SHELL_MOD_SHIFT;
    stHk.u16Keycode = (uint16)'v';
    memset(acGuard, 0x5A, sizeof(acGuard));
    uLen = yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acGuard, 6u);
    YW_TEST_ASSERT((5u == uLen) && (0 == strcmp(acGuard, "Super")) && (0x5A == acGuard[6]));
  }
  return 0;
}

/* Slice 1: 跨屏混 DPI 语音胶囊相对映射 + 双屏切单屏工作区回拉 + 托盘断线自动重拉节流状态机 */
static int test_slice1_multiscreen_dpi_and_relaunch_fsm(void)
{
  /* 1. 语音胶囊跨多屏不同分辨率/不同 DPI 映射 (2360x1640@200% <-> 1920x1080@100%) */
  {
    const yw_win_rect_i32_st stMon2k = {0, 0, 2360, 1560};         /* 2360x1640@200% 工作区 */
    const yw_win_rect_i32_st stMon1080Right = {2360, 0, 4280, 1040}; /* 1920x1080@100% 右副屏 */
    const yw_win_rect_i32_st stMon1080Left = {-1920, 0, 0, 1040};  /* 1920x1080@100% 左副屏 */
    yw_win_vbar_rel_pos_st stRel = {YW_WIN_VBAR_DEFAULT_REL_X1000, YW_WIN_VBAR_DEFAULT_BOT_DIP};
    yw_win_vbar_rel_pos_st stRound = {0u, 0};
    int32 i32Ax = 0;
    int32 i32Ay = 0;
    int32 i32Dx = 0;
    int32 i32Dy = 0;

    /* 1a. 默认居中 (500, 12 DIP) 映射到 2K 200% (192 DPI) */
    yw_win_voice_bar_map_rel_to_origin(&stRel, &stMon2k, 192u, 248, 108, 16, &i32Ax, &i32Ay,
                                       &i32Dx, &i32Dy);
    YW_TEST_ASSERT(1180 == i32Ax);
    YW_TEST_ASSERT(1536 == i32Ay); /* 1560 - 12*2 */
    YW_TEST_ASSERT(1056 == i32Dx);
    YW_TEST_ASSERT(1444 == i32Dy);
    YW_TEST_ASSERT((i32Dx >= stMon2k.i32Left) && ((i32Dx + 248) <= stMon2k.i32Right));
    YW_TEST_ASSERT((i32Dy >= stMon2k.i32Top) && ((i32Dy + 108) <= stMon2k.i32Bottom));

    /* 1b. 同一默认相对位置映射到 1080p 100% 右副屏 (96 DPI) */
    yw_win_voice_bar_map_rel_to_origin(&stRel, &stMon1080Right, 96u, 124, 54, 8, &i32Ax, &i32Ay,
                                       &i32Dx, &i32Dy);
    YW_TEST_ASSERT(3320 == i32Ax); /* 2360 + 960 */
    YW_TEST_ASSERT(1028 == i32Ay); /* 1040 - 12 */
    YW_TEST_ASSERT(3258 == i32Dx);
    YW_TEST_ASSERT(982 == i32Dy);
    YW_TEST_ASSERT((i32Dx >= stMon1080Right.i32Left) && ((i32Dx + 124) <= stMon1080Right.i32Right));
    YW_TEST_ASSERT((i32Dy >= stMon1080Right.i32Top) && ((i32Dy + 54) <= stMon1080Right.i32Bottom));

    /* 1c. 在 2K 200% 屏拖拽至 25% 水平、距底 120 DIP -> 反算相对坐标 -> 映射到 1080p 100% 屏再反算回 2K */
    yw_win_voice_bar_anchor_to_rel(590, 1560 - 240, &stMon2k, 192u, &stRel);
    YW_TEST_ASSERT(250u == stRel.u32RelX1000);
    YW_TEST_ASSERT(120 == stRel.i32BotDip);

    yw_win_voice_bar_map_rel_to_origin(&stRel, &stMon1080Right, 96u, 124, 54, 8, &i32Ax, &i32Ay,
                                       &i32Dx, &i32Dy);
    YW_TEST_ASSERT(2840 == i32Ax); /* 2360 + 1920*25% = 2840 */
    YW_TEST_ASSERT(920 == i32Ay);  /* 1040 - 120 */
    yw_win_voice_bar_anchor_to_rel(i32Ax, i32Ay, &stMon1080Right, 96u, &stRound);
    YW_TEST_ASSERT(250u == stRound.u32RelX1000);
    YW_TEST_ASSERT(120 == stRound.i32BotDip);

    yw_win_voice_bar_map_rel_to_origin(&stRound, &stMon2k, 192u, 248, 108, 16, &i32Ax, &i32Ay,
                                       &i32Dx, &i32Dy);
    YW_TEST_ASSERT(590 == i32Ax);
    YW_TEST_ASSERT(1320 == i32Ay);

    /* 1d. 负坐标左副屏映射与往返 */
    stRel.u32RelX1000 = 500u;
    stRel.i32BotDip = 12;
    yw_win_voice_bar_map_rel_to_origin(&stRel, &stMon1080Left, 96u, 124, 54, 8, &i32Ax, &i32Ay,
                                       &i32Dx, &i32Dy);
    YW_TEST_ASSERT(-960 == i32Ax);
    YW_TEST_ASSERT(1028 == i32Ay);
    yw_win_voice_bar_anchor_to_rel(i32Ax, i32Ay, &stMon1080Left, 96u, &stRound);
    YW_TEST_ASSERT(500u == stRound.u32RelX1000);
    YW_TEST_ASSERT(12 == stRound.i32BotDip);

    /* 1e. 极端越界相对值（左右边与高竖屏顶部切矮屏）严格钳制在工作区内 */
    stRel.u32RelX1000 = 1500u;
    stRel.i32BotDip = 2000;
    yw_win_voice_bar_map_rel_to_origin(&stRel, &stMon1080Right, 96u, 124, 54, 8, &i32Ax, &i32Ay,
                                       &i32Dx, &i32Dy);
    YW_TEST_ASSERT((stMon1080Right.i32Right - 124) == i32Dx);
    YW_TEST_ASSERT(stMon1080Right.i32Top == i32Dy);

    stRel.u32RelX1000 = 0u;
    stRel.i32BotDip = 0;
    yw_win_voice_bar_map_rel_to_origin(&stRel, &stMon1080Right, 96u, 124, 54, 8, &i32Ax, &i32Ay,
                                       &i32Dx, &i32Dy);
    YW_TEST_ASSERT(stMon1080Right.i32Left == i32Dx);
    YW_TEST_ASSERT((stMon1080Right.i32Bottom - 54) == i32Dy);
  }

  /* 2. 双屏副屏坐标切单屏后自动 clamp 回主屏工作区（悬浮球 + 语音胶囊） */
  {
    const yw_win_rect_i32_st stPrimary100 = {0, 0, 1920, 1040};
    const yw_win_rect_i32_st stPrimary200 = {0, 0, 2360, 1560};
    int32 i32X = 3200; /* 原右副屏 X */
    int32 i32Y = 500;
    int32 i32Ax = 0;
    int32 i32Ay = 0;
    int32 i32Dx = 0;
    int32 i32Dy = 0;

    yw_shell_orb_clamp_center_i32(stPrimary100.i32Left, stPrimary100.i32Top, stPrimary100.i32Right,
                                  stPrimary100.i32Bottom,
                                  (int32)yw_win_scale_dip(YW_SHELL_ORB_CLAMP_PAD_DIP, 96u), &i32X,
                                  &i32Y);
    YW_TEST_ASSERT((1920 - YW_SHELL_ORB_CLAMP_PAD_DIP) == i32X);
    YW_TEST_ASSERT(500 == i32Y);

    i32X = -600; /* 原左副屏 X */
    i32Y = 2000; /* 超出单屏底部 */
    yw_shell_orb_clamp_center_i32(stPrimary200.i32Left, stPrimary200.i32Top, stPrimary200.i32Right,
                                  stPrimary200.i32Bottom,
                                  (int32)yw_win_scale_dip(YW_SHELL_ORB_CLAMP_PAD_DIP, 192u), &i32X,
                                  &i32Y);
    YW_TEST_ASSERT((YW_SHELL_ORB_CLAMP_PAD_DIP * 2) == i32X);
    YW_TEST_ASSERT((1560 - YW_SHELL_ORB_CLAMP_PAD_DIP * 2) == i32Y);

    /* 语音胶囊原右副屏坐标回拉至主屏工作区 */
    yw_win_voice_bar_clamp_anchor_in_rect(&stPrimary100, 124, 54, 8, 3320, 980, &i32Ax, &i32Ay,
                                          &i32Dx, &i32Dy);
    YW_TEST_ASSERT((i32Dx >= stPrimary100.i32Left) && ((i32Dx + 124) <= stPrimary100.i32Right));
    YW_TEST_ASSERT((i32Dy >= stPrimary100.i32Top) && ((i32Dy + 54) <= stPrimary100.i32Bottom));
    YW_TEST_ASSERT((1920 - 124) == i32Dx);

    /* 语音胶囊原左副屏负坐标回拉至主屏工作区 */
    yw_win_voice_bar_clamp_anchor_in_rect(&stPrimary100, 124, 54, 8, -800, -120, &i32Ax, &i32Ay,
                                          &i32Dx, &i32Dy);
    YW_TEST_ASSERT(0 == i32Dx);
    YW_TEST_ASSERT(0 == i32Dy);
  }

  /* 3. 托盘断线自动重拉 yiwei_d 节流状态机（首次即拉、冷却期抑制、满 9s 再拉、建连重置） */
  {
    yw_tray_relaunch_fsm_st stFsm;

    YW_TEST_ASSERT(3u == YW_TRAY_DAEMON_RELAUNCH_COOLDOWN_TICKS);
    yw_tray_relaunch_fsm_reset(NULL);
    YW_TEST_ASSERT(0 == yw_tray_relaunch_fsm_on_fail_tick(NULL));

    yw_tray_relaunch_fsm_reset(&stFsm);
    YW_TEST_ASSERT((0u == stFsm.u32FailTicks) && (0u == stFsm.u32LaunchCount));

    /* 首次断线失败：立即拉起 1 次 */
    YW_TEST_ASSERT(1 == yw_tray_relaunch_fsm_on_fail_tick(&stFsm));
    YW_TEST_ASSERT(1u == stFsm.u32LaunchCount);
    /* 冷却期 (+3s, +6s)：不重复拉起 */
    YW_TEST_ASSERT(0 == yw_tray_relaunch_fsm_on_fail_tick(&stFsm));
    YW_TEST_ASSERT(0 == yw_tray_relaunch_fsm_on_fail_tick(&stFsm));
    YW_TEST_ASSERT(1u == stFsm.u32LaunchCount);
    /* 满 9s（第 3 个 tick 后下一轮）：再次允许拉起 */
    YW_TEST_ASSERT(1 == yw_tray_relaunch_fsm_on_fail_tick(&stFsm));
    YW_TEST_ASSERT(2u == stFsm.u32LaunchCount);
    /* 下一冷却期 (+12s, +15s)：继续抑制 */
    YW_TEST_ASSERT(0 == yw_tray_relaunch_fsm_on_fail_tick(&stFsm));
    YW_TEST_ASSERT(0 == yw_tray_relaunch_fsm_on_fail_tick(&stFsm));
    YW_TEST_ASSERT(2u == stFsm.u32LaunchCount);
    /* 满 18s：第 3 次拉起 */
    YW_TEST_ASSERT(1 == yw_tray_relaunch_fsm_on_fail_tick(&stFsm));
    YW_TEST_ASSERT(3u == stFsm.u32LaunchCount);

    /* 管道恢复建连 -> 清零计数，下次再断线时立即拉起 */
    yw_tray_relaunch_fsm_reset(&stFsm);
    YW_TEST_ASSERT((0u == stFsm.u32FailTicks) && (0u == stFsm.u32LaunchCount));
    YW_TEST_ASSERT(1 == yw_tray_relaunch_fsm_on_fail_tick(&stFsm));
    YW_TEST_ASSERT(1u == stFsm.u32LaunchCount);
  }
  return 0;
}

/* YW-090 (E1-01): Win/Mac 统一纯 C11 yw_shell_orb_fsm 契约单测（4 象限翻转、浮点钳制、YW-087 120ms 脉冲删词、自定义自动收起） */
static int test_yw090_shell_orb_fsm_contract(void)
{
  yw_shell_orb_fsm_st stOrb;
  yw_shell_orb_rect_f64_st stMacWork = {0.0, 0.0, 1440.0, 900.0};
  yw_shell_orb_rect_f64_st stWinWork = {0.0, 0.0, 1920.0, 1040.0};
  double dX = 0.0;
  double dY = 0.0;

  /* 1. 4 象限离散扇形展开角：常规左上 -3π/4，贴左 -π/4，贴上 +3π/4，左上角 +π/4 */
  YW_TEST_ASSERT(fabs(yw_shell_orb_fan_angle_for_edges(0, 0) - (-YW_SHELL_ORB_PI * 0.75)) < 1e-9);
  YW_TEST_ASSERT(fabs(yw_shell_orb_fan_angle_for_edges(1, 0) - (-YW_SHELL_ORB_PI * 0.25)) < 1e-9);
  YW_TEST_ASSERT(fabs(yw_shell_orb_fan_angle_for_edges(0, 1) - (YW_SHELL_ORB_PI * 0.75)) < 1e-9);
  YW_TEST_ASSERT(fabs(yw_shell_orb_fan_angle_for_edges(1, 1) - (YW_SHELL_ORB_PI * 0.25)) < 1e-9);

  /* Win Y-down (bYAxisUp=0): 顶边为 dMinY=0 */
  YW_TEST_ASSERT(fabs(yw_shell_orb_fan_angle_for_center(1800.0, 900.0, &stWinWork, 95.0, 0) -
                      (-YW_SHELL_ORB_PI * 0.75)) < 1e-9);
  YW_TEST_ASSERT(fabs(yw_shell_orb_fan_angle_for_center(50.0, 500.0, &stWinWork, 95.0, 0) -
                      (-YW_SHELL_ORB_PI * 0.25)) < 1e-9);
  YW_TEST_ASSERT(fabs(yw_shell_orb_fan_angle_for_center(500.0, 40.0, &stWinWork, 95.0, 0) -
                      (YW_SHELL_ORB_PI * 0.75)) < 1e-9);
  YW_TEST_ASSERT(fabs(yw_shell_orb_fan_angle_for_center(40.0, 40.0, &stWinWork, 95.0, 0) -
                      (YW_SHELL_ORB_PI * 0.25)) < 1e-9);

  /* Mac Cocoa Y-up (bYAxisUp=1): 顶边为 dMaxY=900 */
  YW_TEST_ASSERT(fabs(yw_shell_orb_fan_angle_for_center(1414.0, 500.0, &stMacWork, 95.0, 1) -
                      (-YW_SHELL_ORB_PI * 0.75)) < 1e-9);
  YW_TEST_ASSERT(fabs(yw_shell_orb_fan_angle_for_center(26.0, 874.0, &stMacWork, 95.0, 1) -
                      (YW_SHELL_ORB_PI * 0.25)) < 1e-9);
  YW_TEST_ASSERT(fabs(yw_shell_orb_fan_angle_for_center(500.0, 850.0, &stMacWork, 95.0, 1) -
                      (YW_SHELL_ORB_PI * 0.75)) < 1e-9);
  YW_TEST_ASSERT(fabs(yw_shell_orb_fan_angle_for_center(26.0, 100.0, &stMacWork, 95.0, 1) -
                      (-YW_SHELL_ORB_PI * 0.25)) < 1e-9);
  YW_TEST_ASSERT(fabs(yw_shell_orb_fan_angle_for_center(0.0, 0.0, NULL, 95.0, 1) -
                      (-YW_SHELL_ORB_PI * 0.75)) < 1e-9);

  /* 2. 浮点矩形中心钳制（含多屏回拉 + NaN/Inf 安全回退中心） */
  dX = 2500.0;
  dY = 500.0;
  yw_shell_orb_clamp_center_f64(&stMacWork, (double)YW_SHELL_ORB_CLAMP_PAD_DIP, &dX, &dY);
  YW_TEST_ASSERT((fabs(dX - 1414.0) < 1e-6) && (fabs(dY - 500.0) < 1e-6));

  dX = -800.0;
  dY = 1400.0;
  yw_shell_orb_clamp_center_f64(&stMacWork, (double)YW_SHELL_ORB_CLAMP_PAD_DIP, &dX, &dY);
  YW_TEST_ASSERT((fabs(dX - 26.0) < 1e-6) && (fabs(dY - 874.0) < 1e-6));

  dX = NAN;
  dY = INFINITY;
  yw_shell_orb_clamp_center_f64(&stMacWork, (double)YW_SHELL_ORB_CLAMP_PAD_DIP, &dX, &dY);
  YW_TEST_ASSERT((fabs(dX - 720.0) < 1e-6) && (fabs(dY - 450.0) < 1e-6));

  /* 3. YW-087 右键/Afar-iPad 120ms 脉冲删词 vs >=120ms 65ms 连续删字 */
  yw_shell_orb_fsm_init(&stOrb);
  yw_shell_orb_fsm_set_ring_open(&stOrb, 1);
  YW_TEST_ASSERT(1 == stOrb.bRingOpen);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_AUTO_COLLAPSE == stOrb.eTimerMode);

  /* 3a. 42ms 脉冲 (<120ms)：按下不立即删字，松手返回 DEL_WORD 并恢复 AutoCollapse */
  yw_shell_orb_fsm_begin_right_del_hold(&stOrb);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_HOLD == stOrb.eTimerMode);
  YW_TEST_ASSERT(120u == stOrb.u32TimerMs);
  YW_TEST_ASSERT(1 == stOrb.bRightDelHold);
  YW_TEST_ASSERT(0 == stOrb.bRightDelRepeatFired);
  YW_TEST_ASSERT(YW_SHELL_ORB_RDEL_ACT_DEL_WORD == yw_shell_orb_fsm_end_right_del_hold(&stOrb, 42u));
  YW_TEST_ASSERT(0 == stOrb.bRightDelHold);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_AUTO_COLLAPSE == stOrb.eTimerMode);

  /* 3b. >=120ms 定时器尚未回调就松手：回退单字 DEL_CHAR 并恢复 AutoCollapse */
  yw_shell_orb_fsm_begin_right_del_hold(&stOrb);
  YW_TEST_ASSERT(YW_SHELL_ORB_RDEL_ACT_DEL_CHAR ==
                 yw_shell_orb_fsm_end_right_del_hold(&stOrb, 120u));
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_AUTO_COLLAPSE == stOrb.eTimerMode);

  /* 3c. 120ms 定时到期进入 65ms 连删 -> 连删多拍 -> 松手停止不误发 DEL_WORD */
  yw_shell_orb_fsm_begin_right_del_hold(&stOrb);
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_DEL_CHAR == yw_shell_orb_fsm_on_timer(&stOrb));
  YW_TEST_ASSERT(1 == stOrb.bRightDelRepeatFired);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_DEL_REPEAT == stOrb.eTimerMode);
  YW_TEST_ASSERT(65u == stOrb.u32TimerMs);
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_DEL_CHAR == yw_shell_orb_fsm_on_timer(&stOrb));
  YW_TEST_ASSERT(YW_SHELL_ORB_RDEL_ACT_NONE == yw_shell_orb_fsm_end_right_del_hold(&stOrb, 280u));
  YW_TEST_ASSERT(0 == stOrb.bRightDelHold);
  YW_TEST_ASSERT(0 == stOrb.bRightDelRepeatFired);
  YW_TEST_ASSERT(YW_SHELL_ORB_TMR_AUTO_COLLAPSE == stOrb.eTimerMode);

  /* 4. 自定义自动收起缩时 + 浮点欧氏拖拽阈值 */
  yw_shell_orb_fsm_set_auto_collapse_ms(&stOrb, 160u);
  YW_TEST_ASSERT(160u == stOrb.u32TimerMs);
  YW_TEST_ASSERT(YW_SHELL_ORB_ACT_COLLAPSED == yw_shell_orb_fsm_on_timer(&stOrb));
  YW_TEST_ASSERT((0 == stOrb.bRingOpen) && (0 == stOrb.bTimerActive));
  yw_shell_orb_fsm_set_auto_collapse_ms(&stOrb, 0u);
  yw_shell_orb_fsm_set_ring_open(&stOrb, 1);
  YW_TEST_ASSERT(60000u == stOrb.u32TimerMs);

  YW_TEST_ASSERT(0 == yw_shell_orb_exceeds_drag_f64(5.0, 5.0, 8.0));
  YW_TEST_ASSERT(1 == yw_shell_orb_exceeds_drag_f64(-6.0, 6.0, 8.0));
  YW_TEST_ASSERT(0 == yw_shell_orb_exceeds_drag_f64(NAN, 10.0, 8.0));
  YW_TEST_ASSERT(0 == yw_shell_orb_exceeds_drag_f64(10.0, 0.0, 0.0));
  return 0;
}

/* L1-B3-01 (YW-106): Windows 快捷键格式化、原生分组小工具菜单真值表与远端无损开关 DPAPI 密文保真 */
static int test_yw106_win_toolbox_menu_and_remote_toggle(void)
{
  /* 1. yw_win_menu_format_cap_hotkey 全格式转换与边界截断 */
  {
    wchar_t awHk[64];
    wchar_t awTiny[5];

    yw_win_menu_format_cap_hotkey(NULL, awHk, 64u);
    YW_TEST_ASSERT(0 == wcscmp(awHk, L"Ctrl+Shift+A"));
    yw_win_menu_format_cap_hotkey("", awHk, 64u);
    YW_TEST_ASSERT(0 == wcscmp(awHk, L"Ctrl+Shift+A"));
    yw_win_menu_format_cap_hotkey("   ", awHk, 64u);
    YW_TEST_ASSERT(0 == wcscmp(awHk, L"Ctrl+Shift+A"));
    yw_win_menu_format_cap_hotkey("shift+ctrl+a", awHk, 64u);
    YW_TEST_ASSERT(0 == wcscmp(awHk, L"Ctrl+Shift+A"));
    yw_win_menu_format_cap_hotkey("ctrl+alt+s", awHk, 64u);
    YW_TEST_ASSERT(0 == wcscmp(awHk, L"Ctrl+Alt+S"));
    yw_win_menu_format_cap_hotkey("ALT+SHIFT+f12", awHk, 64u);
    YW_TEST_ASSERT(0 == wcscmp(awHk, L"Alt+Shift+F12"));
    yw_win_menu_format_cap_hotkey("win+shift+s", awHk, 64u);
    YW_TEST_ASSERT(0 == wcscmp(awHk, L"Shift+Win+S"));
    yw_win_menu_format_cap_hotkey("  Ctrl + Shift + 1 ", awHk, 64u);
    YW_TEST_ASSERT(0 == wcscmp(awHk, L"Ctrl+Shift+1"));
    yw_win_menu_format_cap_hotkey("ctrl+space", awHk, 64u);
    YW_TEST_ASSERT(0 == wcscmp(awHk, L"Ctrl+Space"));

    yw_win_menu_format_cap_hotkey("shift+ctrl+a", awTiny, 1u);
    YW_TEST_ASSERT(L'\0' == awTiny[0]);
    yw_win_menu_format_cap_hotkey("shift+ctrl+a", awTiny, 5u);
    YW_TEST_ASSERT(0 == wcscmp(awTiny, L"Ctrl"));
  }

  /* 2. yw_win_menu_build_toolbox：分组标题禁用、子菜单项数、未下载灰显与本地/远端互斥勾选 */
  {
    yw_win_toolbox_menu_state_st stTb;
    HMENU hMenu = NULL;
    HMENU hMicSub = NULL;
    HMENU hModelSub = NULL;
    HMENU hLangSub = NULL;
    UINT uSt = 0u;
    wchar_t awTxt[128];

    YW_TEST_ASSERT(NULL == yw_win_menu_build_toolbox(NULL));

    /* 2a. 本地 Qwen3 选中且就绪，SenseVoice 未下载，远端未配置，识别语种=仅中文，含离线旧麦 */
    memset(&stTb, 0, sizeof(stTb));
    (void)snprintf(stTb.acCapHotkey, sizeof(stTb.acCapHotkey), "shift+ctrl+a");
    stTb.bCapEnabled = 1;
    stTb.u8VoiceLang = YW_WIN_VOICE_LANG_ZH;
    (void)snprintf(stTb.acMicDev, sizeof(stTb.acMicDev), "Old USB Mic");
    stTb.stMics.u32Count = 2u;
    (void)snprintf(stTb.stMics.astDevs[0].acName, sizeof(stTb.stMics.astDevs[0].acName),
                   "Realtek Array");
    stTb.stMics.astDevs[0].u8IsDefault = 1u;
    (void)snprintf(stTb.stMics.astDevs[1].acName, sizeof(stTb.stMics.astDevs[1].acName),
                   "USB Studio Mic");
    stTb.eLocalPref = YW_SHELL_ASR_PREF_QWEN3;
    stTb.bQwen3Ready = 1;
    stTb.bSenseVoiceReady = 0;
    stTb.bRemoteConfigured = 0;
    stTb.bRemoteEnabled = 0;

    hMenu = yw_win_menu_build_toolbox(&stTb);
    YW_TEST_ASSERT(NULL != hMenu);
    YW_TEST_ASSERT(7 == GetMenuItemCount(hMenu));

    /* 顶层分组标题禁用校验 */
    uSt = GetMenuState(hMenu, 0u, MF_BYPOSITION);
    YW_TEST_ASSERT(((UINT)-1 != uSt) && (0u != (uSt & MF_GRAYED)));
    awTxt[0] = L'\0';
    (void)GetMenuStringW(hMenu, 0u, awTxt, 128, MF_BYPOSITION);
    YW_TEST_ASSERT(0 == wcscmp(awTxt, L"快捷工具"));

    uSt = GetMenuState(hMenu, YW_WIN_IDM_TB_CAPTURE, MF_BYCOMMAND);
    YW_TEST_ASSERT(((UINT)-1 != uSt) && (0u == (uSt & MF_GRAYED)));
    awTxt[0] = L'\0';
    (void)GetMenuStringW(hMenu, YW_WIN_IDM_TB_CAPTURE, awTxt, 128, MF_BYCOMMAND);
    YW_TEST_ASSERT(0 == wcscmp(awTxt, L"截图\tCtrl+Shift+A"));

    uSt = GetMenuState(hMenu, 2u, MF_BYPOSITION);
    YW_TEST_ASSERT(((UINT)-1 != uSt) && (0u != (uSt & MF_SEPARATOR)));
    uSt = GetMenuState(hMenu, 3u, MF_BYPOSITION);
    YW_TEST_ASSERT(((UINT)-1 != uSt) && (0u != (uSt & MF_GRAYED)));
    awTxt[0] = L'\0';
    (void)GetMenuStringW(hMenu, 3u, awTxt, 128, MF_BYPOSITION);
    YW_TEST_ASSERT(0 == wcscmp(awTxt, L"语音设置"));

    /* 输入麦克风子菜单：自动 + 2 在线 + 1 离线 = 4 项 */
    hMicSub = GetSubMenu(hMenu, 4);
    YW_TEST_ASSERT(NULL != hMicSub);
    YW_TEST_ASSERT(4 == GetMenuItemCount(hMicSub));
    uSt = GetMenuState(hMicSub, YW_WIN_IDM_TB_MIC_OFFLINE, MF_BYCOMMAND);
    YW_TEST_ASSERT(((UINT)-1 != uSt) && (0u != (uSt & MF_CHECKED)));

    /* 语音模型子菜单：9 项（2 灰标题 + 3 本地 + 1 远端 + 1 管理 + 2 分隔线） */
    hModelSub = GetSubMenu(hMenu, 5);
    YW_TEST_ASSERT(NULL != hModelSub);
    YW_TEST_ASSERT(9 == GetMenuItemCount(hModelSub));
    uSt = GetMenuState(hModelSub, 0u, MF_BYPOSITION);
    YW_TEST_ASSERT(((UINT)-1 != uSt) && (0u != (uSt & MF_GRAYED)));
    uSt = GetMenuState(hModelSub, YW_WIN_IDM_TB_MODEL_AUTO, MF_BYCOMMAND);
    YW_TEST_ASSERT(((UINT)-1 != uSt) && (0u == (uSt & MF_CHECKED)) && (0u == (uSt & MF_GRAYED)));
    uSt = GetMenuState(hModelSub, YW_WIN_IDM_TB_MODEL_QWEN3, MF_BYCOMMAND);
    YW_TEST_ASSERT(((UINT)-1 != uSt) && (0u != (uSt & MF_CHECKED)) && (0u == (uSt & MF_GRAYED)));
    awTxt[0] = L'\0';
    (void)GetMenuStringW(hModelSub, YW_WIN_IDM_TB_MODEL_QWEN3, awTxt, 128, MF_BYCOMMAND);
    YW_TEST_ASSERT(0 == wcscmp(awTxt, L"Qwen3-ASR（高精度）"));

    uSt = GetMenuState(hModelSub, YW_WIN_IDM_TB_MODEL_SENSEVOICE, MF_BYCOMMAND);
    YW_TEST_ASSERT(((UINT)-1 != uSt) && (0u == (uSt & MF_CHECKED)) && (0u != (uSt & MF_GRAYED)));
    awTxt[0] = L'\0';
    (void)GetMenuStringW(hModelSub, YW_WIN_IDM_TB_MODEL_SENSEVOICE, awTxt, 128, MF_BYCOMMAND);
    YW_TEST_ASSERT(0 == wcscmp(awTxt, L"SenseVoice v2（未下载）"));

    uSt = GetMenuState(hModelSub, YW_WIN_IDM_TB_MODEL_REMOTE_CFG, MF_BYCOMMAND);
    YW_TEST_ASSERT(((UINT)-1 != uSt) && (0u == (uSt & MF_CHECKED)) && (0u == (uSt & MF_GRAYED)));
    YW_TEST_ASSERT((UINT)-1 == GetMenuState(hModelSub, YW_WIN_IDM_TB_MODEL_REMOTE, MF_BYCOMMAND));
    uSt = GetMenuState(hModelSub, YW_WIN_IDM_TB_MODEL_MANAGE, MF_BYCOMMAND);
    YW_TEST_ASSERT(((UINT)-1 != uSt) && (0u == (uSt & MF_GRAYED)));

    /* 识别语种子菜单：3 项，仅中文勾选 */
    hLangSub = GetSubMenu(hMenu, 6);
    YW_TEST_ASSERT(NULL != hLangSub);
    YW_TEST_ASSERT(3 == GetMenuItemCount(hLangSub));
    YW_TEST_ASSERT(0u == (GetMenuState(hLangSub, YW_WIN_IDM_TB_LANG_AUTO, MF_BYCOMMAND) & MF_CHECKED));
    YW_TEST_ASSERT(0u != (GetMenuState(hLangSub, YW_WIN_IDM_TB_LANG_ZH, MF_BYCOMMAND) & MF_CHECKED));
    YW_TEST_ASSERT(0u == (GetMenuState(hLangSub, YW_WIN_IDM_TB_LANG_EN, MF_BYCOMMAND) & MF_CHECKED));
    (void)DestroyMenu(hMenu);

    /* 2b. 远端已配置且启用 -> 本地三项全部取消勾选，远端项唯一勾选 */
    stTb.bSenseVoiceReady = 1;
    stTb.bRemoteConfigured = 1;
    stTb.bRemoteEnabled = 1;
    (void)snprintf(stTb.acRemoteLabel, sizeof(stTb.acRemoteLabel), "局域网服务（Qwen3-ASR）");
    hMenu = yw_win_menu_build_toolbox(&stTb);
    YW_TEST_ASSERT(NULL != hMenu);
    hModelSub = GetSubMenu(hMenu, 5);
    YW_TEST_ASSERT(NULL != hModelSub);
    YW_TEST_ASSERT(0u ==
                   (GetMenuState(hModelSub, YW_WIN_IDM_TB_MODEL_AUTO, MF_BYCOMMAND) & MF_CHECKED));
    YW_TEST_ASSERT(0u ==
                   (GetMenuState(hModelSub, YW_WIN_IDM_TB_MODEL_QWEN3, MF_BYCOMMAND) & MF_CHECKED));
    YW_TEST_ASSERT(0u == (GetMenuState(hModelSub, YW_WIN_IDM_TB_MODEL_SENSEVOICE, MF_BYCOMMAND) &
                          MF_CHECKED));
    uSt = GetMenuState(hModelSub, YW_WIN_IDM_TB_MODEL_REMOTE, MF_BYCOMMAND);
    YW_TEST_ASSERT(((UINT)-1 != uSt) && (0u != (uSt & MF_CHECKED)) && (0u == (uSt & MF_GRAYED)));
    awTxt[0] = L'\0';
    (void)GetMenuStringW(hModelSub, YW_WIN_IDM_TB_MODEL_REMOTE, awTxt, 128, MF_BYCOMMAND);
    YW_TEST_ASSERT(0 == wcscmp(awTxt, L"局域网服务（Qwen3-ASR）"));
    (void)DestroyMenu(hMenu);

    /* 2c. 偏好 Qwen3 但 Qwen3 被删（未下载）且远端关闭 -> 勾选 + 灰显禁用 */
    stTb.bQwen3Ready = 0;
    stTb.bRemoteConfigured = 0;
    stTb.bRemoteEnabled = 0;
    hMenu = yw_win_menu_build_toolbox(&stTb);
    YW_TEST_ASSERT(NULL != hMenu);
    hModelSub = GetSubMenu(hMenu, 5);
    YW_TEST_ASSERT(NULL != hModelSub);
    uSt = GetMenuState(hModelSub, YW_WIN_IDM_TB_MODEL_QWEN3, MF_BYCOMMAND);
    YW_TEST_ASSERT(((UINT)-1 != uSt) && (0u != (uSt & MF_CHECKED)) && (0u != (uSt & MF_GRAYED)));
    (void)DestroyMenu(hMenu);
  }

  /* 3. yw_tray_remote_asr_set_enabled_file 翻转 bEnabled 时 dpapi: 密文 100% 字节保真 */
  {
    wchar_t awTmpDir[MAX_PATH] = {0};
    wchar_t awTmpFile[MAX_PATH + 64] = {0};
    wchar_t awMissFile[MAX_PATH + 64] = {0};
    char acEnc[YW_REMOTE_ASR_KEY_ENC_MAX] = {0};
    char acDec[YW_REMOTE_ASR_KEY_MAX] = {0};
    yw_remote_asr_cfg_st stCfg;
    yw_remote_asr_cfg_st stReload;

    YW_TEST_ASSERT(GetTempPathW(MAX_PATH, awTmpDir) > 0u);
    (void)_snwprintf(awTmpFile, sizeof(awTmpFile) / sizeof(awTmpFile[0]),
                     L"%lsyiwei_test_rasr_yw106_%lu.json", awTmpDir,
                     (unsigned long)GetCurrentProcessId());
    awTmpFile[(sizeof(awTmpFile) / sizeof(awTmpFile[0])) - 1u] = L'\0';
    (void)_snwprintf(awMissFile, sizeof(awMissFile) / sizeof(awMissFile[0]),
                     L"%lsyiwei_test_rasr_yw106_miss_%lu.json", awTmpDir,
                     (unsigned long)GetCurrentProcessId());
    awMissFile[(sizeof(awMissFile) / sizeof(awMissFile[0])) - 1u] = L'\0';
    (void)DeleteFileW(awMissFile);

    /* 文件不存在：关闭幂等成功，启用失败 */
    YW_TEST_ASSERT(1 == yw_tray_remote_asr_set_enabled_file(awMissFile, 0));
    YW_TEST_ASSERT(0 == yw_tray_remote_asr_set_enabled_file(awMissFile, 1));

    YW_TEST_ASSERT(1 == yw_tray_remote_asr_protect_key("sk-test-dummy-yw106", acEnc, sizeof(acEnc)));
    YW_TEST_ASSERT(0 == strncmp(acEnc, "dpapi:", 6u));

    yw_tray_remote_asr_cfg_defaults(&stCfg);
    stCfg.bEnabled = 0;
    (void)snprintf(stCfg.acEndpointUrl, sizeof(stCfg.acEndpointUrl),
                   "https://api.openai.com/v1/audio/transcriptions");
    (void)snprintf(stCfg.acModel, sizeof(stCfg.acModel), "whisper-large-v3-turbo");
    (void)snprintf(stCfg.acPartialModel, sizeof(stCfg.acPartialModel), "sensevoice-small");
    (void)snprintf(stCfg.acApiKeyEnc, sizeof(stCfg.acApiKeyEnc), "%s", acEnc);
    stCfg.i32TimeoutMs = 12000;
    stCfg.bFallbackLocal = 0;
    YW_TEST_ASSERT(1 == yw_tray_remote_asr_save_file(awTmpFile, &stCfg));

    /* 翻转 0 -> 1：所有字段与 dpapi: 密文逐字节保真 */
    YW_TEST_ASSERT(1 == yw_tray_remote_asr_set_enabled_file(awTmpFile, 1));
    YW_TEST_ASSERT(1 == yw_tray_remote_asr_load_file(awTmpFile, &stReload));
    YW_TEST_ASSERT(1 == stReload.bEnabled);
    YW_TEST_ASSERT(0 == strcmp(stReload.acApiKeyEnc, acEnc));
    YW_TEST_ASSERT(0 == strcmp(stReload.acEndpointUrl, stCfg.acEndpointUrl));
    YW_TEST_ASSERT(0 == strcmp(stReload.acModel, stCfg.acModel));
    YW_TEST_ASSERT(0 == strcmp(stReload.acPartialModel, stCfg.acPartialModel));
    YW_TEST_ASSERT(12000 == stReload.i32TimeoutMs);
    YW_TEST_ASSERT(0 == stReload.bFallbackLocal);
    YW_TEST_ASSERT(1 == yw_tray_remote_asr_unprotect_key(stReload.acApiKeyEnc, acDec, sizeof(acDec)));
    YW_TEST_ASSERT(0 == strcmp(acDec, "sk-test-dummy-yw106"));

    /* 翻转 1 -> 0 -> 0（幂等）：dpapi: 密文依旧 100% 字节保真 */
    YW_TEST_ASSERT(1 == yw_tray_remote_asr_set_enabled_file(awTmpFile, 0));
    YW_TEST_ASSERT(1 == yw_tray_remote_asr_set_enabled_file(awTmpFile, 0));
    YW_TEST_ASSERT(1 == yw_tray_remote_asr_load_file(awTmpFile, &stReload));
    YW_TEST_ASSERT(0 == stReload.bEnabled);
    YW_TEST_ASSERT(0 == strcmp(stReload.acApiKeyEnc, acEnc));

    /* 空 URL 文件禁止启用 */
    yw_tray_remote_asr_cfg_defaults(&stCfg);
    YW_TEST_ASSERT(1 == yw_tray_remote_asr_save_file(awTmpFile, &stCfg));
    YW_TEST_ASSERT(0 == yw_tray_remote_asr_set_enabled_file(awTmpFile, 1));

    (void)DeleteFileW(awTmpFile);
    SecureZeroMemory(&stCfg, sizeof(stCfg));
    SecureZeroMemory(&stReload, sizeof(stReload));
    SecureZeroMemory(acEnc, sizeof(acEnc));
    SecureZeroMemory(acDec, sizeof(acDec));
  }
  return 0;
}

/* TC-108-01: 64 位无锁钩子配置快照精确位布局往返、边界值截断与字段隔离 */
static int test_tc108_01_hook_cfg_pack_unpack(void)
{
  yw_win_vc_hook_cfg_st stIn;
  yw_win_vc_hook_cfg_st stOut;
  uint64 u64Word = 0u;

  YW_TEST_ASSERT(4u == YW_WIN_MODA_TAP);
  YW_TEST_ASSERT(0u == yw_win_vc_hook_cfg_pack(NULL));
  yw_win_vc_hook_cfg_unpack(0u, NULL);

  /* 1. 全零往返 */
  memset(&stIn, 0, sizeof(stIn));
  u64Word = yw_win_vc_hook_cfg_pack(&stIn);
  YW_TEST_ASSERT(0u == u64Word);
  yw_win_vc_hook_cfg_unpack(u64Word, &stOut);
  YW_TEST_ASSERT(0 == memcmp(&stIn, &stOut, sizeof(stIn)));

  /* 2. 精确位域布局验证：bit0..3 布尔 | bits4..7 kind | bits8..11 mod | bits16..31 key | bits32..63 gen */
  stIn.bEnabled = 1u;
  stIn.bRecording = 1u;
  stIn.bVoiceActive = 1u;
  stIn.bKeyInterrupt = 1u;
  stIn.u8HkKind = (uint8)YW_SHELL_HK_COMBO;
  stIn.u8HkModMask = (uint8)YW_SHELL_MOD_ALL_MASK;
  stIn.u16HkKeycode = YW_SHELL_KEY_F24;
  stIn.u32ResetGen = 0xA55A1234u;
  u64Word = yw_win_vc_hook_cfg_pack(&stIn);
  YW_TEST_ASSERT((uint64)0x0Fu == (u64Word & (uint64)0x0Fu));
  YW_TEST_ASSERT((uint64)YW_SHELL_HK_COMBO == ((u64Word >> 4u) & (uint64)0x0Fu));
  YW_TEST_ASSERT((uint64)YW_SHELL_MOD_ALL_MASK == ((u64Word >> 8u) & (uint64)0x0Fu));
  YW_TEST_ASSERT((uint64)0u == ((u64Word >> 12u) & (uint64)0x0Fu));
  YW_TEST_ASSERT((uint64)YW_SHELL_KEY_F24 == ((u64Word >> 16u) & (uint64)0xFFFFu));
  YW_TEST_ASSERT((uint64)0xA55A1234u == ((u64Word >> 32u) & (uint64)0xFFFFFFFFu));

  yw_win_vc_hook_cfg_unpack(u64Word, &stOut);
  YW_TEST_ASSERT(1u == stOut.bEnabled);
  YW_TEST_ASSERT(1u == stOut.bRecording);
  YW_TEST_ASSERT(1u == stOut.bVoiceActive);
  YW_TEST_ASSERT(1u == stOut.bKeyInterrupt);
  YW_TEST_ASSERT((uint8)YW_SHELL_HK_COMBO == stOut.u8HkKind);
  YW_TEST_ASSERT((uint8)YW_SHELL_MOD_ALL_MASK == stOut.u8HkModMask);
  YW_TEST_ASSERT(YW_SHELL_KEY_F24 == stOut.u16HkKeycode);
  YW_TEST_ASSERT(0xA55A1234u == stOut.u32ResetGen);

  /* 3. 非规范输入归一化与高位掩码截断（防字段互串） */
  stIn.bEnabled = 7u;
  stIn.bRecording = 0u;
  stIn.bVoiceActive = 3u;
  stIn.bKeyInterrupt = 0u;
  stIn.u8HkKind = 0xFAu;
  stIn.u8HkModMask = 0xF5u;
  stIn.u16HkKeycode = 0xFFFFu;
  stIn.u32ResetGen = 0xFFFFFFFFu;
  u64Word = yw_win_vc_hook_cfg_pack(&stIn);
  yw_win_vc_hook_cfg_unpack(u64Word, &stOut);
  YW_TEST_ASSERT(1u == stOut.bEnabled);
  YW_TEST_ASSERT(0u == stOut.bRecording);
  YW_TEST_ASSERT(1u == stOut.bVoiceActive);
  YW_TEST_ASSERT(0u == stOut.bKeyInterrupt);
  YW_TEST_ASSERT(0x0Au == stOut.u8HkKind);
  YW_TEST_ASSERT(0x05u == stOut.u8HkModMask);
  YW_TEST_ASSERT(0xFFFFu == stOut.u16HkKeycode);
  YW_TEST_ASSERT(0xFFFFFFFFu == stOut.u32ResetGen);
  return 0;
}

/* TC-108-02: Shift/Caps 状态机丢 KEYUP (>2000ms/时钟回拨) 自愈 + 长按自动连发不误切 */
static int test_tc108_02_shift_fsm_self_heal_and_repeat(void)
{
  yw_win_shift_fsm_st stFsm;
  uint32 u32Dur = 0u;

  yw_win_shift_fsm_init(&stFsm);

  /* 1. 左 Shift 组合键后丢 KEYUP，超 2000ms 再次单击 -> 自动自愈并正常触发 TAP_L */
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA0u, 0x2Au, 0, 1000u, 0, &u32Dur));
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, (uint32)'A', 0x1Eu, 0, 1040u, 0, &u32Dur));
  YW_TEST_ASSERT(1 == stFsm.bDirty);
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, (uint32)'A', 0x1Eu, 1, 1080u, 0, &u32Dur));
  /* 丢 LSHIFT KEYUP；3500ms (>1000+2000) 再次按下 LSHIFT 自愈清脏并重置 u64DownMs */
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA0u, 0x2Au, 0, 3500u, 0, &u32Dur));
  YW_TEST_ASSERT(1 == stFsm.bDown);
  YW_TEST_ASSERT(0 == stFsm.bDirty);
  YW_TEST_ASSERT(3500u == stFsm.u64DownMs);
  YW_TEST_ASSERT(3500u == stFsm.u64LastDownMs);
  YW_TEST_ASSERT(YW_SHIFT_ACT_TAP_L ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA0u, 0x2Au, 1, 3620u, 0, &u32Dur));
  YW_TEST_ASSERT(120u == u32Dur);

  /* 2. 时钟回拨丢 KEYUP 自愈（右 Shift） */
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA1u, 0x36u, 0, 8000u, 0, &u32Dur));
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, (uint32)'B', 0x30u, 0, 8050u, 0, &u32Dur));
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA1u, 0x36u, 0, 2000u, 0, &u32Dur));
  YW_TEST_ASSERT(0 == stFsm.bDirty);
  YW_TEST_ASSERT(2000u == stFsm.u64DownMs);
  YW_TEST_ASSERT(YW_SHIFT_ACT_TAP_R ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA1u, 0x36u, 1, 2150u, 0, &u32Dur));
  YW_TEST_ASSERT(150u == u32Dur);

  /* 3. 长按 Shift 伴随 OS 自动连发（每 200ms <= 2000ms）：严禁重置 u64DownMs，松手 >=500ms 不误切 */
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA0u, 0x2Au, 0, 10000u, 0, &u32Dur));
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA0u, 0x2Au, 0, 10200u, 0, &u32Dur));
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA0u, 0x2Au, 0, 10400u, 0, &u32Dur));
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA0u, 0x2Au, 0, 10600u, 0, &u32Dur));
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA0u, 0x2Au, 0, 12400u, 0, &u32Dur));
  YW_TEST_ASSERT(10000u == stFsm.u64DownMs);
  YW_TEST_ASSERT(12400u == stFsm.u64LastDownMs);
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0xA0u, 0x2Au, 1, 12550u, 0, &u32Dur));
  YW_TEST_ASSERT(0 == stFsm.bDown);

  /* 4. CapsLock 短时连发抑制 + 丢 KEYUP >2000ms 与时钟回拨自愈 */
  YW_TEST_ASSERT(YW_SHIFT_ACT_CAPS_DOWN ==
                 yw_win_shift_fsm_feed(&stFsm, 0x14u, 0x3Au, 0, 20000u, 0, &u32Dur));
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0x14u, 0x3Au, 0, 20200u, 0, &u32Dur));
  YW_TEST_ASSERT(YW_SHIFT_ACT_CAPS_DOWN ==
                 yw_win_shift_fsm_feed(&stFsm, 0x14u, 0x3Au, 0, 22300u, 0, &u32Dur));
  YW_TEST_ASSERT(YW_SHIFT_ACT_CAPS_DOWN ==
                 yw_win_shift_fsm_feed(&stFsm, 0x14u, 0x3Au, 0, 1000u, 0, &u32Dur));
  YW_TEST_ASSERT(YW_SHIFT_ACT_NONE ==
                 yw_win_shift_fsm_feed(&stFsm, 0x14u, 0x3Au, 1, 1080u, 0, &u32Dur));
  YW_TEST_ASSERT(0 == stFsm.bCapsDown);
  return 0;
}

#if defined(_WIN32)
/* TC-108-03: _WIN32 专用钩子线程并发配置、重挂、复位、重试收敛与优雅销毁（0 死锁/UAF） */
static int test_tc108_03_win32_hook_thread_lifecycle(void)
{
  HWND hwndHost = CreateWindowExW(0u, L"STATIC", L"yw_tc108_host", 0u, 0, 0, 0, 0, HWND_MESSAGE,
                                  NULL, GetModuleHandleW(NULL), NULL);
  yw_win_voice_coord_t *pstCoord = yw_win_voice_coord_create(hwndHost);
  yw_shell_hotkey_st stHk;
  uint64 u64T0 = 0u;
  int iRound = 0;
  int bGotRehookRes = 0;

  YW_TEST_ASSERT(NULL != pstCoord);
  yw_shell_hotkey_init_default(&stHk);

  /* 并发高频发布配置快照 + 复位 + 重挂 */
  for (iRound = 0; iRound < 20; iRound++)
  {
    stHk.u8Kind = (uint8)((0 == (iRound % 3)) ? YW_SHELL_HK_SINGLE_MOD
                          : (1 == (iRound % 3)) ? YW_SHELL_HK_FKEY
                                                : YW_SHELL_HK_COMBO);
    stHk.u16Keycode = (YW_SHELL_HK_SINGLE_MOD == stHk.u8Kind)
                          ? YW_SHELL_KEY_RALT
                          : ((YW_SHELL_HK_FKEY == stHk.u8Kind) ? (uint16)(YW_SHELL_KEY_F1 + 4u)
                                                               : YW_SHELL_KEY_SPACE);
    stHk.u32ModMask =
        (YW_SHELL_HK_COMBO == stHk.u8Kind) ? (YW_WIN_MOD_CTRL | YW_WIN_MOD_ALT) : 0u;
    yw_win_voice_coord_sync_config(pstCoord, (0 != (iRound & 1)) ? 1 : 0, &stHk,
                                   (0 == (iRound % 5)) ? 1 : 0);
    yw_win_voice_coord_set_active(pstCoord, (0 == (iRound % 4)) ? 1 : 0);
    yw_win_voice_coord_set_stopping(pstCoord, (1 == (iRound % 4)) ? 1 : 0);
    yw_win_voice_coord_set_key_interrupt(pstCoord, (0 != (iRound & 1)) ? 1 : 0);
    if (0 == (iRound % 4))
    {
      yw_win_voice_coord_reset_input_state(pstCoord);
    }
  }

  yw_win_voice_coord_rehook(pstCoord);
  if (NULL != hwndHost)
  {
    uint64 u64WaitStart = GetTickCount64();
    while ((GetTickCount64() - u64WaitStart) < 500u)
    {
      MSG stMsg;
      if (PeekMessageW(&stMsg, hwndHost, WM_YW_VC_REHOOK_RES, WM_YW_VC_REHOOK_RES, PM_REMOVE))
      {
        yw_win_voice_coord_on_rehook_result(pstCoord, (0u != stMsg.wParam) ? 1 : 0);
        bGotRehookRes = 1;
        break;
      }
      Sleep(5u);
    }
    YW_TEST_ASSERT(1 == bGotRehookRes);
  }

  /* P2-3: 连续失败 6 次后重试计数精确封顶在 3u 且自动 KillTimer；成功回调后归零 0u 且 KillTimer 生效 */
  YW_TEST_ASSERT(0u == yw_win_voice_coord_rehook_retries_get(pstCoord));
  YW_TEST_ASSERT(0 == yw_win_voice_coord_rehook_timer_active(pstCoord));

  yw_win_voice_coord_on_rehook_result(pstCoord, 0);
  YW_TEST_ASSERT(1u == yw_win_voice_coord_rehook_retries_get(pstCoord));
  YW_TEST_ASSERT(1 == yw_win_voice_coord_rehook_timer_active(pstCoord));

  yw_win_voice_coord_on_rehook_timer(pstCoord);
  YW_TEST_ASSERT(0 == yw_win_voice_coord_rehook_timer_active(pstCoord));
  if (NULL != hwndHost)
  {
    YW_TEST_ASSERT(FALSE == KillTimer(hwndHost, YW_VOICE_REHOOK_TIMER_ID));
  }

  yw_win_voice_coord_on_rehook_result(pstCoord, 0);
  YW_TEST_ASSERT(2u == yw_win_voice_coord_rehook_retries_get(pstCoord));
  YW_TEST_ASSERT(1 == yw_win_voice_coord_rehook_timer_active(pstCoord));

  yw_win_voice_coord_on_rehook_result(pstCoord, 0);
  YW_TEST_ASSERT(3u == yw_win_voice_coord_rehook_retries_get(pstCoord));
  YW_TEST_ASSERT(1 == yw_win_voice_coord_rehook_timer_active(pstCoord));

  /* 第 4~6 次失败：封顶 3u 且主动停用定时器（KillTimer 已生效） */
  yw_win_voice_coord_on_rehook_result(pstCoord, 0);
  YW_TEST_ASSERT(3u == yw_win_voice_coord_rehook_retries_get(pstCoord));
  YW_TEST_ASSERT(0 == yw_win_voice_coord_rehook_timer_active(pstCoord));
  if (NULL != hwndHost)
  {
    YW_TEST_ASSERT(FALSE == KillTimer(hwndHost, YW_VOICE_REHOOK_TIMER_ID));
  }
  yw_win_voice_coord_on_rehook_result(pstCoord, 0);
  yw_win_voice_coord_on_rehook_result(pstCoord, 0);
  YW_TEST_ASSERT(3u == yw_win_voice_coord_rehook_retries_get(pstCoord));
  YW_TEST_ASSERT(0 == yw_win_voice_coord_rehook_timer_active(pstCoord));

  /* 成功回调归零 0u，并验证活跃定时器可被成功回调 KillTimer 停用 */
  yw_win_voice_coord_on_rehook_result(pstCoord, 1);
  YW_TEST_ASSERT(0u == yw_win_voice_coord_rehook_retries_get(pstCoord));
  YW_TEST_ASSERT(0 == yw_win_voice_coord_rehook_timer_active(pstCoord));

  yw_win_voice_coord_on_rehook_result(pstCoord, 0);
  YW_TEST_ASSERT(1u == yw_win_voice_coord_rehook_retries_get(pstCoord));
  YW_TEST_ASSERT(1 == yw_win_voice_coord_rehook_timer_active(pstCoord));
  yw_win_voice_coord_on_rehook_result(pstCoord, 1);
  YW_TEST_ASSERT(0u == yw_win_voice_coord_rehook_retries_get(pstCoord));
  YW_TEST_ASSERT(0 == yw_win_voice_coord_rehook_timer_active(pstCoord));
  if (NULL != hwndHost)
  {
    YW_TEST_ASSERT(FALSE == KillTimer(hwndHost, YW_VOICE_REHOOK_TIMER_ID));
  }

  u64T0 = GetTickCount64();
  yw_win_voice_coord_destroy(pstCoord);
  YW_TEST_ASSERT((GetTickCount64() - u64T0) < 1800u);
  if (NULL != hwndHost)
  {
    (void)DestroyWindow(hwndHost);
  }
  return 0;
}
#endif

/* TC-108-04: yw_shell_p1_decode_cand_page 解析 YW_T_LANG 与旧帧缺省 0 兼容 */
static int test_tc108_04_cand_page_lang_tlv_and_compat(void)
{
  uint8 au8Wire[512];
  dm_tlv_wr_st stWr;
  yw_shell_p1_cand_page_st stPage;

  /* 1. 携带 YW_T_LANG=ZH 的候选页 */
  dm_tlv_wr_init(&stWr, au8Wire, sizeof(au8Wire));
  YW_TEST_ASSERT(0 == dm_tlv_put_u8(&stWr, YW_T_HANDLED, 1u));
  YW_TEST_ASSERT(0 == dm_tlv_put_str(&stWr, YW_T_PREEDIT, "yiwei"));
  YW_TEST_ASSERT(0 == dm_tlv_put_str(&stWr, YW_T_CAND_TEXT, "一苇"));
  YW_TEST_ASSERT(0 == dm_tlv_put_u8(&stWr, YW_T_CAND_KIND, (uint8)YW_CAND_KIND_RIME));
  YW_TEST_ASSERT(0 == dm_tlv_put_u8(&stWr, YW_T_LANG, YW_WIN_LANG_ZH));
  YW_TEST_ASSERT(0 == yw_shell_p1_decode_cand_page(au8Wire, dm_tlv_wr_len(&stWr), &stPage));
  YW_TEST_ASSERT(1u == stPage.u8Handled);
  YW_TEST_ASSERT(1u == stPage.u8Count);
  YW_TEST_ASSERT(YW_WIN_LANG_ZH == stPage.u8Lang);

  /* 2. EN 快路径回包携带 YW_T_LANG=EN */
  dm_tlv_wr_init(&stWr, au8Wire, sizeof(au8Wire));
  YW_TEST_ASSERT(0 == dm_tlv_put_u8(&stWr, YW_T_HANDLED, 0u));
  YW_TEST_ASSERT(0 == dm_tlv_put_u8(&stWr, YW_T_LANG, YW_WIN_LANG_EN));
  YW_TEST_ASSERT(0 == yw_shell_p1_decode_cand_page(au8Wire, dm_tlv_wr_len(&stWr), &stPage));
  YW_TEST_ASSERT(0u == stPage.u8Handled);
  YW_TEST_ASSERT(YW_WIN_LANG_EN == stPage.u8Lang);

  /* 3. 旧帧未携带 YW_T_LANG：缺省解码为 0 不破坏兼容 */
  dm_tlv_wr_init(&stWr, au8Wire, sizeof(au8Wire));
  YW_TEST_ASSERT(0 == dm_tlv_put_u8(&stWr, YW_T_HANDLED, 1u));
  YW_TEST_ASSERT(0 == dm_tlv_put_str(&stWr, YW_T_PREEDIT, "ni"));
  YW_TEST_ASSERT(0 == yw_shell_p1_decode_cand_page(au8Wire, dm_tlv_wr_len(&stWr), &stPage));
  YW_TEST_ASSERT(0u == stPage.u8Lang);
  YW_TEST_ASSERT(0 == strcmp(stPage.acPreedit, "ni"));
  return 0;
}

int main(void)
{
  if (0 != test_vk_mapping_and_hotkey_codec())
  {
    return 1;
  }
  if (0 != test_tc_l1_10_unified_dto_and_audio_devs())
  {
    return 1;
  }
  if (0 != test_tc_l1_11_single_writer_and_multiseg())
  {
    return 1;
  }
  if (0 != test_tc_l1_12_hotkey_fsm())
  {
    return 1;
  }
  if (0 != test_tc_l1_13_voice_draft_ring())
  {
    return 1;
  }
  if (0 != test_tc_l1_14_badge_and_orb_fsm())
  {
    return 1;
  }
  if (0 != test_tsf_should_eat_key_truth_table())
  {
    return 1;
  }
  if (0 != test_mod_resp_decode())
  {
    return 1;
  }
  if (0 != test_ipc_fail_open_recovery())
  {
    return 1;
  }
  if (0 != test_shift_tap_fsm())
  {
    return 1;
  }
  if (0 != test_fkey_and_combo_dual_mode())
  {
    return 1;
  }
  if (0 != test_fkey_combo_unmatched_keyup_passthrough())
  {
    return 1;
  }
  if (0 != test_hotkey_recorder_fsm())
  {
    return 1;
  }
  if (0 != test_remote_asr_security())
  {
    return 1;
  }
  if (0 != test_yw032_stopping_stale_rec_guard())
  {
    return 1;
  }
  if (0 != test_yw046_decimal_point_passthrough())
  {
    return 1;
  }
  if (0 != test_yw039_voice_key_interrupt())
  {
    return 1;
  }
  if (0 != test_yw040_voice_enter_semantics())
  {
    return 1;
  }
  if (0 != test_yw036_local_asr_model_probe())
  {
    return 1;
  }
  if (0 != test_yw043_asr_orb_and_hotkey_keep_partial())
  {
    return 1;
  }
  if (0 != test_yw047_tsf_blur_preedit_commit())
  {
    return 1;
  }
  if (0 != test_yw051_orb_skill_release_and_timer_reset())
  {
    return 1;
  }
  if (0 != test_yw052_orb_enter_asr_keep_partial())
  {
    return 1;
  }
  if (0 != test_yw038_local_asr_model_delete())
  {
    return 1;
  }
  if (0 != test_yw044_voice_bar_dpi_drag_thresh())
  {
    return 1;
  }
  if (0 != test_yw053_orb_rec_only_glow_and_dpi_drag())
  {
    return 1;
  }
  if (0 != test_yw065_orb_del_repeat_and_hold_guard())
  {
    return 1;
  }
  if (0 != test_yw066_orb_del_capture_guard())
  {
    return 1;
  }
#if defined(_WIN32)
  if (0 != test_yw066_win32_orb_timer_repeat())
  {
    return 1;
  }
#endif
  if (0 != test_yw066_voice_bubble_dual_mode_and_accum())
  {
    return 1;
  }
  if (0 != test_yw068_shell_remote_asr_contract())
  {
    return 1;
  }
  if (0 != test_yw069_shell_voice_common_contract())
  {
    return 1;
  }
  if (0 != test_yw075_orb_touch_pointer_and_gesture_flags())
  {
    return 1;
  }
  if (0 != test_yw077_shell_common_contract())
  {
    return 1;
  }
  if (0 != test_slice1_multiscreen_dpi_and_relaunch_fsm())
  {
    return 1;
  }
  if (0 != test_yw090_shell_orb_fsm_contract())
  {
    return 1;
  }
  if (0 != test_yw106_win_toolbox_menu_and_remote_toggle())
  {
    return 1;
  }
  if (0 != test_tc108_01_hook_cfg_pack_unpack())
  {
    return 1;
  }
  if (0 != test_tc108_02_shift_fsm_self_heal_and_repeat())
  {
    return 1;
  }
#if defined(_WIN32)
  if (0 != test_tc108_03_win32_hook_thread_lifecycle())
  {
    return 1;
  }
#endif
  if (0 != test_tc108_04_cand_page_lang_tlv_and_compat())
  {
    return 1;
  }
  printf("PASS test_win_proto: all 41 suites (TC-L1-01..03 + TC-L1-10..14 + TSF/mod_resp/FAIL_OPEN/ShiftFSM/FKey/HotkeyRec/RemoteASR/YW032/YW046/YW039/YW040/YW036/YW043/YW047/YW051/YW052/YW038/YW044/YW053/YW065/YW066x3/YW068/YW069/YW075/YW077/Slice1/YW090/YW106/TC-108-01..04) passed\n");
  return 0;
}
