/**
 ******************************************************************************
 * @file    test_ibus_key.c
 * @brief   YW-080 纯 C11 单元测试：覆盖 TC-L1-13..16（修饰键映射、Shift 三段协议、
 *          CapsLock、小数点直通、密码框硬拦截、Shift+Backspace 与语音分段去重）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_ibus_key.h"

#include <stdio.h>
#include <string.h>

static int s_iPassed = 0;
static int s_iFailed = 0;

static void yw_t__check(dm_in int bCond, dm_in const char *pcName, dm_in int iLine)
{
  if (0 != bCond)
  {
    s_iPassed++;
  }
  else
  {
    s_iFailed++;
    fprintf(stderr, "FAIL [line %d]: %s\n", iLine, pcName);
  }
}

#define YW_CHECK(cond, name) yw_t__check((cond) ? 1 : 0, (name), __LINE__)

/* TC-L1-13: 精确位映射 CTRL/ALT/SUPER/SHIFT + Shift 三段 DOWN / CANCEL_AND_KEY / UP 闭合 */
static void test_tc_l1_13_mods_and_shift_three_phase(void)
{
  yw_ibus_key_ctx_st stCtx;
  uint32_t u32Key = 0u;
  uint32_t u32Mods = 0u;
  uint8_t u8ModKey = 0u;
  uint8_t u8ModAct = 0u;
  yw_ibus_key_route_et eRoute = YW_IBUS_ROUTE_PASS;

  /* 1. 精确逐位映射 IBusModifierType -> YW_SHELL_MOD_* */
  YW_CHECK(YW_SHELL_MOD_SHIFT == yw_ibus_map_mods(YW_IBUS_SHIFT_MASK), "map SHIFT (1<<0 -> 1<<0)");
  YW_CHECK(YW_SHELL_MOD_CTRL == yw_ibus_map_mods(YW_IBUS_CONTROL_MASK), "map CTRL (1<<2 -> 1<<1)");
  YW_CHECK(YW_SHELL_MOD_ALT == yw_ibus_map_mods(YW_IBUS_MOD1_MASK), "map ALT (1<<3 -> 1<<2)");
  YW_CHECK(YW_SHELL_MOD_META == yw_ibus_map_mods(YW_IBUS_SUPER_MASK), "map SUPER (1<<26 -> 1<<3)");
  YW_CHECK(YW_SHELL_MOD_ALL_MASK ==
               yw_ibus_map_mods(YW_IBUS_SHIFT_MASK | YW_IBUS_CONTROL_MASK | YW_IBUS_MOD1_MASK |
                                YW_IBUS_SUPER_MASK | YW_IBUS_LOCK_MASK),
           "map combined mods ignoring LOCK_MASK");

  /* 2. 组合中 Ctrl/Alt/Super 键转发携带精确映射位以便服务端清 preedit */
  yw_ibus_key_ctx_init(&stCtx);
  stCtx.bComposing = 1u;
  eRoute = yw_ibus_key_decide(&stCtx, (uint32_t)'c', YW_IBUS_CONTROL_MASK, &u32Key, &u32Mods,
                              &u8ModKey, &u8ModAct);
  YW_CHECK(YW_IBUS_ROUTE_KEY_RPC == eRoute, "composing Ctrl+C routes KEY_RPC");
  YW_CHECK(((uint32_t)'c' == u32Key) && (YW_SHELL_MOD_CTRL == u32Mods),
           "composing Ctrl+C preserves YW_SHELL_MOD_CTRL");

  eRoute = yw_ibus_key_decide(&stCtx, (uint32_t)'a', YW_IBUS_MOD1_MASK, &u32Key, &u32Mods,
                              &u8ModKey, &u8ModAct);
  YW_CHECK((YW_IBUS_ROUTE_KEY_RPC == eRoute) && (YW_SHELL_MOD_ALT == u32Mods),
           "composing Alt+A preserves YW_SHELL_MOD_ALT");

  eRoute = yw_ibus_key_decide(&stCtx, (uint32_t)'v', YW_IBUS_SUPER_MASK, &u32Key, &u32Mods,
                              &u8ModKey, &u8ModAct);
  YW_CHECK((YW_IBUS_ROUTE_KEY_RPC == eRoute) && (YW_SHELL_MOD_META == u32Mods),
           "composing Super+V preserves YW_SHELL_MOD_META");

  /* 3. Shift 单击干净两段：LSHIFT DOWN -> LSHIFT UP（连发自动忽略） */
  yw_ibus_key_ctx_init(&stCtx);
  eRoute = yw_ibus_key_decide(&stCtx, YW_IBUS_KEY_SHIFT_L, 0u, &u32Key, &u32Mods, &u8ModKey,
                              &u8ModAct);
  YW_CHECK((YW_IBUS_ROUTE_MOD_RPC == eRoute) && (YW_LNX_MODK_LSHIFT == u8ModKey) &&
               (YW_LNX_MODA_DOWN == u8ModAct),
           "Shift_L DOWN -> MOD_RPC(LSHIFT, DOWN)");

  eRoute = yw_ibus_key_decide(&stCtx, YW_IBUS_KEY_SHIFT_L, YW_IBUS_SHIFT_MASK, &u32Key, &u32Mods,
                              &u8ModKey, &u8ModAct);
  YW_CHECK(YW_IBUS_ROUTE_PASS == eRoute, "Shift_L auto-repeat ignored");

  eRoute = yw_ibus_key_decide(&stCtx, YW_IBUS_KEY_SHIFT_L, YW_IBUS_SHIFT_MASK | YW_IBUS_RELEASE_MASK,
                              &u32Key, &u32Mods, &u8ModKey, &u8ModAct);
  YW_CHECK((YW_IBUS_ROUTE_MOD_RPC == eRoute) && (YW_LNX_MODK_LSHIFT == u8ModKey) &&
               (YW_LNX_MODA_UP == u8ModAct),
           "Shift_L UP -> MOD_RPC(LSHIFT, UP)");

  /* 4. Shift 三段协议：RSHIFT DOWN -> 组合中穿插 'A' CANCEL_AND_KEY -> RSHIFT UP */
  yw_ibus_key_ctx_init(&stCtx);
  stCtx.bComposing = 1u;
  eRoute = yw_ibus_key_decide(&stCtx, YW_IBUS_KEY_SHIFT_R, 0u, &u32Key, &u32Mods, &u8ModKey,
                              &u8ModAct);
  YW_CHECK((YW_IBUS_ROUTE_MOD_RPC == eRoute) && (YW_LNX_MODK_RSHIFT == u8ModKey) &&
               (YW_LNX_MODA_DOWN == u8ModAct),
           "Shift_R DOWN -> MOD_RPC(RSHIFT, DOWN)");

  eRoute = yw_ibus_key_decide(&stCtx, (uint32_t)'A', YW_IBUS_SHIFT_MASK, &u32Key, &u32Mods,
                              &u8ModKey, &u8ModAct);
  YW_CHECK((YW_IBUS_ROUTE_CANCEL_AND_KEY == eRoute) && (YW_LNX_MODK_RSHIFT == u8ModKey) &&
               (YW_LNX_MODA_CANCEL == u8ModAct) && ((uint32_t)'A' == u32Key) &&
               (YW_SHELL_MOD_SHIFT == u32Mods),
           "Shift_R + 'A' composing -> CANCEL_AND_KEY");

  /* 已置脏后继续按 'B' 不重复发 CANCEL，直接 KEY_RPC */
  eRoute = yw_ibus_key_decide(&stCtx, (uint32_t)'B', YW_IBUS_SHIFT_MASK, &u32Key, &u32Mods,
                              &u8ModKey, &u8ModAct);
  YW_CHECK((YW_IBUS_ROUTE_KEY_RPC == eRoute) && ((uint32_t)'B' == u32Key) &&
               (YW_SHELL_MOD_SHIFT == u32Mods),
           "Shift_R dirty + 'B' -> KEY_RPC without duplicate CANCEL");

  eRoute = yw_ibus_key_decide(&stCtx, YW_IBUS_KEY_SHIFT_R, YW_IBUS_SHIFT_MASK | YW_IBUS_RELEASE_MASK,
                              &u32Key, &u32Mods, &u8ModKey, &u8ModAct);
  YW_CHECK((YW_IBUS_ROUTE_MOD_RPC == eRoute) && (YW_LNX_MODK_RSHIFT == u8ModKey) &&
               (YW_LNX_MODA_UP == u8ModAct),
           "Shift_R UP closes three-phase protocol");

  /* 5. 非组合态 Shift_L + 'A' 仍发 CANCEL 解武装并放行大写 A */
  yw_ibus_key_ctx_init(&stCtx);
  (void)yw_ibus_key_decide(&stCtx, YW_IBUS_KEY_SHIFT_L, 0u, &u32Key, &u32Mods, &u8ModKey, &u8ModAct);
  eRoute = yw_ibus_key_decide(&stCtx, (uint32_t)'A', YW_IBUS_SHIFT_MASK, &u32Key, &u32Mods,
                              &u8ModKey, &u8ModAct);
  YW_CHECK((YW_IBUS_ROUTE_MOD_RPC == eRoute) && (YW_LNX_MODK_LSHIFT == u8ModKey) &&
               (YW_LNX_MODA_CANCEL == u8ModAct),
           "non-composing Shift_L + 'A' disarms Shift via MOD_RPC(CANCEL)");
}

/* TC-L1-14: 组合中 CapsLock -> MOD_RPC(CAPSLOCK, DOWN)；释放键 PASS；数字后 '.' PASS（语音重置） */
static void test_tc_l1_14_caps_release_and_decimal(void)
{
  yw_ibus_key_ctx_st stCtx;
  uint32_t u32Key = 0u;
  uint32_t u32Mods = 0u;
  uint8_t u8ModKey = 0u;
  uint8_t u8ModAct = 0u;
  yw_ibus_key_route_et eRoute = YW_IBUS_ROUTE_PASS;

  /* 1. 组合中按 CapsLock -> MOD_RPC(CAPSLOCK, DOWN) */
  yw_ibus_key_ctx_init(&stCtx);
  stCtx.bComposing = 1u;
  eRoute = yw_ibus_key_decide(&stCtx, YW_IBUS_KEY_CAPS_LOCK, 0u, &u32Key, &u32Mods, &u8ModKey,
                              &u8ModAct);
  YW_CHECK((YW_IBUS_ROUTE_MOD_RPC == eRoute) && (YW_LNX_MODK_CAPSLOCK == u8ModKey) &&
               (YW_LNX_MODA_DOWN == u8ModAct),
           "composing CapsLock -> MOD_RPC(CAPSLOCK, DOWN)");

  /* 非组合态 CapsLock -> PASS */
  stCtx.bComposing = 0u;
  eRoute = yw_ibus_key_decide(&stCtx, YW_IBUS_KEY_CAPS_LOCK, 0u, &u32Key, &u32Mods, &u8ModKey,
                              &u8ModAct);
  YW_CHECK(YW_IBUS_ROUTE_PASS == eRoute, "non-composing CapsLock -> PASS");

  /* 2. 普通键释放（IBUS_RELEASE_MASK）一律 PASS */
  eRoute = yw_ibus_key_decide(&stCtx, (uint32_t)'a', YW_IBUS_RELEASE_MASK, &u32Key, &u32Mods,
                              &u8ModKey, &u8ModAct);
  YW_CHECK(YW_IBUS_ROUTE_PASS == eRoute, "ordinary key release -> PASS");
  eRoute = yw_ibus_key_decide(&stCtx, YW_IBUS_KEY_BACKSPACE,
                              YW_IBUS_SHIFT_MASK | YW_IBUS_RELEASE_MASK, &u32Key, &u32Mods,
                              &u8ModKey, &u8ModAct);
  YW_CHECK(YW_IBUS_ROUTE_PASS == eRoute, "Shift+Backspace release -> PASS");

  /* 3. 中文非组合态数字后 '.' 直通半角，连按第二个 '.' 回归中文句号 */
  yw_ibus_key_ctx_init(&stCtx);
  eRoute = yw_ibus_key_decide(&stCtx, (uint32_t)'3', 0u, &u32Key, &u32Mods, &u8ModKey, &u8ModAct);
  YW_CHECK((YW_IBUS_ROUTE_PASS == eRoute) && (1u == stCtx.bLastKeyWasDigit),
           "digit '3' PASS and sets bLastKeyWasDigit=1");

  eRoute = yw_ibus_key_decide(&stCtx, (uint32_t)'.', 0u, &u32Key, &u32Mods, &u8ModKey, &u8ModAct);
  YW_CHECK((YW_IBUS_ROUTE_PASS == eRoute) && (0u == stCtx.bLastKeyWasDigit),
           "'.' after digit -> PASS and resets bLastKeyWasDigit=0");

  eRoute = yw_ibus_key_decide(&stCtx, (uint32_t)'.', 0u, &u32Key, &u32Mods, &u8ModKey, &u8ModAct);
  YW_CHECK((YW_IBUS_ROUTE_KEY_RPC == eRoute) && ((uint32_t)'.' == u32Key),
           "second '.' routes KEY_RPC for Chinese period");

  /* 4. 语音提交后清空 bLastKeyWasDigit，后续 '.' 正常进入 KEY_RPC */
  eRoute = yw_ibus_key_decide(&stCtx, (uint32_t)'9', 0u, &u32Key, &u32Mods, &u8ModKey, &u8ModAct);
  YW_CHECK(1u == stCtx.bLastKeyWasDigit, "digit '9' sets bLastKeyWasDigit=1");
  yw_ibus_key_ctx_on_voice_commit(&stCtx);
  YW_CHECK(0u == stCtx.bLastKeyWasDigit, "voice commit resets bLastKeyWasDigit=0");
  eRoute = yw_ibus_key_decide(&stCtx, (uint32_t)'.', 0u, &u32Key, &u32Mods, &u8ModKey, &u8ModAct);
  YW_CHECK(YW_IBUS_ROUTE_KEY_RPC == eRoute, "'.' after voice commit routes KEY_RPC");
}

/* TC-L1-15: bSecureField=1 全部 PASS；Shift+Backspace 保留修饰位传 KEY_RPC */
static void test_tc_l1_15_secure_field_and_shift_backspace(void)
{
  yw_ibus_key_ctx_st stCtx;
  uint32_t u32Key = 0u;
  uint32_t u32Mods = 0u;
  uint8_t u8ModKey = 0u;
  uint8_t u8ModAct = 0u;
  yw_ibus_key_route_et eRoute = YW_IBUS_ROUTE_PASS;

  /* 1. 密码框任意键（字母/标点/Shift/CapsLock/Shift+Backspace）100% PASS */
  yw_ibus_key_ctx_init(&stCtx);
  stCtx.bSecureField = 1u;
  YW_CHECK(YW_IBUS_ROUTE_PASS == yw_ibus_key_decide(&stCtx, (uint32_t)'a', 0u, &u32Key, &u32Mods,
                                                    &u8ModKey, &u8ModAct),
           "secure field 'a' -> PASS");
  YW_CHECK(YW_IBUS_ROUTE_PASS == yw_ibus_key_decide(&stCtx, YW_IBUS_KEY_SHIFT_L, 0u, &u32Key,
                                                    &u32Mods, &u8ModKey, &u8ModAct),
           "secure field Shift_L -> PASS");
  YW_CHECK(YW_IBUS_ROUTE_PASS == yw_ibus_key_decide(&stCtx, YW_IBUS_KEY_CAPS_LOCK, 0u, &u32Key,
                                                    &u32Mods, &u8ModKey, &u8ModAct),
           "secure field CapsLock -> PASS");
  YW_CHECK(YW_IBUS_ROUTE_PASS == yw_ibus_key_decide(&stCtx, YW_IBUS_KEY_BACKSPACE,
                                                    YW_IBUS_SHIFT_MASK, &u32Key, &u32Mods,
                                                    &u8ModKey, &u8ModAct),
           "secure field Shift+Backspace -> PASS");

  /* 2. 非密码框 Shift+Backspace（无组合态 & 组合态）均保留 YW_SHELL_MOD_SHIFT 走 KEY_RPC */
  yw_ibus_key_ctx_init(&stCtx);
  eRoute = yw_ibus_key_decide(&stCtx, YW_IBUS_KEY_BACKSPACE, YW_IBUS_SHIFT_MASK, &u32Key, &u32Mods,
                              &u8ModKey, &u8ModAct);
  YW_CHECK((YW_IBUS_ROUTE_KEY_RPC == eRoute) && (YW_IBUS_KEY_BACKSPACE == u32Key) &&
               (YW_SHELL_MOD_SHIFT == u32Mods),
           "non-composing Shift+Backspace -> KEY_RPC with YW_SHELL_MOD_SHIFT");

  stCtx.bComposing = 1u;
  eRoute = yw_ibus_key_decide(&stCtx, YW_IBUS_KEY_BACKSPACE, YW_IBUS_SHIFT_MASK, &u32Key, &u32Mods,
                              &u8ModKey, &u8ModAct);
  YW_CHECK((YW_IBUS_ROUTE_KEY_RPC == eRoute) && (YW_IBUS_KEY_BACKSPACE == u32Key) &&
               (YW_SHELL_MOD_SHIFT == u32Mods),
           "composing Shift+Backspace -> KEY_RPC with YW_SHELL_MOD_SHIFT");

  /* 3. 英文模式非组合态直通 PASS */
  yw_ibus_key_ctx_init(&stCtx);
  stCtx.u8Lang = (uint8_t)YW_LNX_LANG_EN;
  YW_CHECK(YW_IBUS_ROUTE_PASS == yw_ibus_key_decide(&stCtx, (uint32_t)'a', 0u, &u32Key, &u32Mods,
                                                    &u8ModKey, &u8ModAct),
           "EN non-composing 'a' -> PASS");
}

/* TC-L1-16: 聚焦语音 u32SegSeq 分段去重（同 u64UtterID seg 1,2,3 放行，重复 seg 2 拦截） + 句中去 。 */
static void test_tc_l1_16_voice_seg_dedup_and_mid_sentence(void)
{
  yw_ibus_voice_dedup_st stDedup;
  yw_shell_p1_voice_ev_st stEv;
  char acOut[128];
  const uint64_t u64Sid = 0x100000001ULL;

  yw_ibus_voice_dedup_reset(&stDedup);
  memset(&stEv, 0, sizeof(stEv));
  stEv.u64UtterID = 42u;
  stEv.u64FocusedSessionID = u64Sid;
  stEv.u8State = (uint8_t)YW_LNX_VST_REC;
  memcpy(stEv.acFinalText, "第一段。", 13u);

  stEv.u32SegSeq = 1u;
  YW_CHECK(1 == yw_ibus_voice_should_commit(&stDedup, &stEv, u64Sid, 1, 0),
           "utter=42 seg=1 allowed");
  stEv.u32SegSeq = 2u;
  YW_CHECK(1 == yw_ibus_voice_should_commit(&stDedup, &stEv, u64Sid, 1, 0),
           "utter=42 seg=2 allowed");
  stEv.u32SegSeq = 2u;
  YW_CHECK(0 == yw_ibus_voice_should_commit(&stDedup, &stEv, u64Sid, 1, 0),
           "utter=42 duplicate seg=2 blocked");
  stEv.u32SegSeq = 3u;
  YW_CHECK(1 == yw_ibus_voice_should_commit(&stDedup, &stEv, u64Sid, 1, 0),
           "utter=42 seg=3 allowed");
  stEv.u32SegSeq = 2u;
  YW_CHECK(0 == yw_ibus_voice_should_commit(&stDedup, &stEv, u64Sid, 1, 0),
           "utter=42 stale seg=2 blocked after seg=3");

  /* 新 u64UtterID 复位分段计数，seg=1 再次放行 */
  stEv.u64UtterID = 43u;
  stEv.u32SegSeq = 1u;
  YW_CHECK(1 == yw_ibus_voice_should_commit(&stDedup, &stEv, u64Sid, 1, 0),
           "new utter=43 seg=1 allowed");

  /* 密码框 / 失焦 / 非本会话拦截 */
  stEv.u32SegSeq = 2u;
  YW_CHECK(0 == yw_ibus_voice_should_commit(&stDedup, &stEv, u64Sid, 1, 1),
           "secure field blocks voice commit");
  YW_CHECK(0 == yw_ibus_voice_should_commit(&stDedup, &stEv, u64Sid, 0, 0),
           "unfocused blocks voice commit");
  stEv.u64FocusedSessionID = u64Sid + 1u;
  YW_CHECK(0 == yw_ibus_voice_should_commit(&stDedup, &stEv, u64Sid, 1, 0),
           "mismatched session blocks voice commit");

  /* 句中插话去末尾中文句号，句尾保留句号 */
  (void)yw_ibus_format_voice_commit("测试文本。", 0x4E2Du /* '中' */, acOut, sizeof(acOut));
  YW_CHECK(0 == strcmp(acOut, "测试文本"), "mid-sentence trims trailing Chinese period");
  (void)yw_ibus_format_voice_commit("测试文本。", 0u, acOut, sizeof(acOut));
  YW_CHECK(0 == strcmp(acOut, "测试文本。"), "end-of-line preserves trailing Chinese period");
}

int main(void)
{
  test_tc_l1_13_mods_and_shift_three_phase();
  test_tc_l1_14_caps_release_and_decimal();
  test_tc_l1_15_secure_field_and_shift_backspace();
  test_tc_l1_16_voice_seg_dedup_and_mid_sentence();

  if (0 != s_iFailed)
  {
    fprintf(stderr, "test_ibus_key: FAILED (%d passed, %d failed)\n", s_iPassed, s_iFailed);
    return 1;
  }
  fprintf(stdout, "test_ibus_key: PASS (%d/%d assertions)\n", s_iPassed, s_iPassed);
  return 0;
}
