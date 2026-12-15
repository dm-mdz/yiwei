/**
 ******************************************************************************
 * @file    test_linux_tray.c
 * @brief   YW-081 GTK4 托盘宿主 L1 独立单测（evdev 枚举/降级、SNI 菜单/图标、Wayland 双态复制卡与面板纯逻辑）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_linux_evdev.h"
#include "yw_tray_p2_bridge.h"
#include "yw_tray_panel.h"
#include "yw_tray_sni.h"
#include "yw_tray_voice_ui.h"

#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int s_iFailCount = 0;

#define YW_EXPECT(cond, msg)                                                                       \
  do                                                                                               \
  {                                                                                                \
    if (!(cond))                                                                                   \
    {                                                                                              \
      (void)fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, (msg));                      \
      s_iFailCount++;                                                                              \
    }                                                                                              \
  } while (0)

static void yw_test__create_file(dm_in const char *pcPath, dm_in mode_t uMode)
{
  int iFd = open(pcPath, O_CREAT | O_WRONLY | O_TRUNC, 0600);
  if (iFd >= 0)
  {
    (void)close(iFd);
    (void)chmod(pcPath, uMode);
  }
}

static void yw_test__evdev_probe_and_perm(void)
{
  char acDir[] = "/tmp/yw081_evdev_XXXXXX";
  char acF0[128];
  char acF100[128];
  char acF7[128];
  char acMouse[128];
  char acBad[128];
  yw_linux_evdev_status_st stProbe;
  yw_linux_evdev_t *pstEv = NULL;
  yw_shell_hotkey_st stHk;

  YW_EXPECT(NULL != mkdtemp(acDir), "mkdtemp for evdev probe failed");
  (void)snprintf(acF0, sizeof(acF0), "%s/event0", acDir);
  (void)snprintf(acF100, sizeof(acF100), "%s/event100", acDir);
  (void)snprintf(acF7, sizeof(acF7), "%s/event7", acDir);
  (void)snprintf(acMouse, sizeof(acMouse), "%s/mouse0", acDir);
  (void)snprintf(acBad, sizeof(acBad), "%s/eventabc", acDir);

  yw_test__create_file(acF0, 0644);
  yw_test__create_file(acF100, 0644);
  yw_test__create_file(acF7, 0000);
  yw_test__create_file(acMouse, 0644);
  yw_test__create_file(acBad, 0644);

  yw_linux_evdev_probe_dir(acDir, &stProbe);
  YW_EXPECT(3u == stProbe.u32ScannedNodes, "opendir must enumerate all event* including event100");
  YW_EXPECT(0u == stProbe.bAvailable, "regular files must not pass keyboard EVIOCGBIT check");
  YW_EXPECT(0u == stProbe.u32OpenDevs, "open keyboard count must be 0");
  if (0 != geteuid())
  {
    YW_EXPECT(1u == stProbe.bPermDenied, "chmod 0000 event7 must set bPermDenied");
    YW_EXPECT(1u == stProbe.u32PermDeniedCount, "perm denied count must be 1");
    YW_EXPECT(NULL != strstr(stProbe.acGuidanceUtf8, "usermod -aG input"),
              "guidance must include usermod -aG input");
  }

  yw_shell_hotkey_init_default(&stHk);
  pstEv = yw_linux_evdev_create_ex(acDir, &stHk, NULL, NULL, 0u);
  YW_EXPECT(NULL != pstEv, "evdev create_ex must succeed even when degraded");
  YW_EXPECT(0u == yw_linux_evdev_active_timer_count(pstEv), "idle evdev must have 0 timers");
  yw_linux_evdev_destroy(pstEv);

  (void)chmod(acF7, 0600);
  (void)unlink(acF0);
  (void)unlink(acF100);
  (void)unlink(acF7);
  (void)unlink(acMouse);
  (void)unlink(acBad);
  (void)rmdir(acDir);
}

static void yw_test__evdev_keymap_and_fsm(void)
{
  yw_shell_hotkey_st stHk;
  yw_linux_evdev_t *pstEv = NULL;

  YW_EXPECT(YW_SHELL_KEY_RALT == yw_linux_evdev_map_keycode(KEY_RIGHTALT), "KEY_RIGHTALT map");
  YW_EXPECT(YW_SHELL_KEY_F1 == yw_linux_evdev_map_keycode(KEY_F1), "KEY_F1 map");
  YW_EXPECT(YW_SHELL_KEY_F24 == yw_linux_evdev_map_keycode(KEY_F24), "KEY_F24 map");
  YW_EXPECT((uint16_t)'V' == yw_linux_evdev_map_keycode(KEY_V), "KEY_V map");
  YW_EXPECT(YW_SHELL_KEY_ESCAPE == yw_linux_evdev_map_keycode(KEY_ESC), "KEY_ESC map");
  YW_EXPECT(YW_SHELL_KEY_RETURN == yw_linux_evdev_map_keycode(KEY_ENTER), "KEY_ENTER map");

  yw_shell_hotkey_init_default(&stHk);
  pstEv = yw_linux_evdev_create_ex("/nonexistent_yw_input_dir", &stHk, NULL, NULL, 0u);
  YW_EXPECT(NULL != pstEv, "evdev fsm instance");

  /* 长按右 Alt 250ms 触发 START_HOLD，松手 STOP */
  YW_EXPECT(YW_SHELL_HK_ACT_NONE == yw_linux_evdev_feed_key(pstEv, KEY_RIGHTALT, 1, 1000u),
            "RAlt down initial");
  YW_EXPECT(YW_SHELL_HK_ACT_NONE == yw_linux_evdev_feed_key(pstEv, KEY_RIGHTALT, 2, 1100u),
            "RAlt repeat dedup");
  YW_EXPECT(YW_SHELL_HK_ACT_NONE == yw_linux_evdev_poll_hold(pstEv, 1249u), "before 250ms");
  YW_EXPECT(YW_SHELL_HK_ACT_START_HOLD == yw_linux_evdev_poll_hold(pstEv, 1250u),
            "at 250ms START_HOLD");
  YW_EXPECT(YW_SHELL_HK_ACT_STOP == yw_linux_evdev_feed_key(pstEv, KEY_RIGHTALT, 0, 1600u),
            "RAlt up STOP");
  (void)yw_linux_evdev_on_voice_state(pstEv, (uint8_t)YW_LNX_VST_IDLE, 1u, 1u);

  /* 脏键护栏：按住 Ctrl 再按右 Alt 不触发 */
  YW_EXPECT(YW_SHELL_HK_ACT_NONE == yw_linux_evdev_feed_key(pstEv, KEY_LEFTCTRL, 1, 2000u),
            "LCtrl down");
  YW_EXPECT(YW_SHELL_HK_ACT_NONE == yw_linux_evdev_feed_key(pstEv, KEY_RIGHTALT, 1, 2020u),
            "RAlt with LCtrl");
  YW_EXPECT(YW_SHELL_HK_ACT_NONE == yw_linux_evdev_poll_hold(pstEv, 2400u),
            "dirty guard blocks hold");
  (void)yw_linux_evdev_feed_key(pstEv, KEY_RIGHTALT, 0, 2450u);
  (void)yw_linux_evdev_feed_key(pstEv, KEY_LEFTCTRL, 0, 2460u);

  /* 双击免提锁 + Esc 取消 */
  YW_EXPECT(YW_SHELL_HK_ACT_NONE == yw_linux_evdev_feed_key(pstEv, KEY_RIGHTALT, 1, 3000u),
            "tap1 down");
  YW_EXPECT(YW_SHELL_HK_ACT_NONE == yw_linux_evdev_feed_key(pstEv, KEY_RIGHTALT, 0, 3080u),
            "tap1 up");
  YW_EXPECT(YW_SHELL_HK_ACT_START_LOCK == yw_linux_evdev_feed_key(pstEv, KEY_RIGHTALT, 1, 3220u),
            "tap2 down START_LOCK");
  YW_EXPECT(YW_SHELL_HK_ACT_NONE == yw_linux_evdev_feed_key(pstEv, KEY_RIGHTALT, 0, 3300u),
            "tap2 up suppressed");
  YW_EXPECT(YW_SHELL_HK_ACT_CANCEL == yw_linux_evdev_feed_key(pstEv, KEY_ESC, 1, 3500u),
            "Esc cancels locked voice");

  yw_linux_evdev_destroy(pstEv);
}

static void yw_test__sni_menu_and_icons(void)
{
  yw_linux_panel_model_st *pstModel =
      (yw_linux_panel_model_st *)calloc(1u, sizeof(*pstModel));
  yw_tray_sni_menu_snapshot_st stMenu;
  yw_linux_badge_state_st stBadge;
  char acIconDir[512];
  uint32_t uI = 0u;

  YW_EXPECT(NULL != pstModel, "heap alloc panel model");
  yw_linux_panel_init(pstModel);

  YW_EXPECT(0 == strcmp("yiwei-tray-symbolic", yw_tray_sni_icon_name(1u)),
            "dark theme uses symbolic icon name");
  YW_EXPECT(0 == strcmp("yiwei-tray-symbolic", yw_tray_sni_icon_name(0u)),
            "light theme uses symbolic icon name");
  YW_EXPECT(0 == yw_tray_sni_resolve_icon_dir(acIconDir, sizeof(acIconDir)),
            "resolve svg icon asset dir");
  {
    const size_t uPixels24 = (size_t)24u * (size_t)24u;
    const size_t uBytes24 = uPixels24 * (size_t)4u;
    const size_t uPixels48 = (size_t)48u * (size_t)48u;
    const size_t uBytes48 = uPixels48 * (size_t)4u;
    uint8_t *pu8Px24 = (uint8_t *)calloc(1u, uBytes24);
    uint8_t *pu8Px48 = (uint8_t *)calloc(1u, uBytes48);
    size_t uOpaque24 = 0u;
    size_t uBright24 = 0u;
    size_t uOpaque48 = 0u;
    size_t uIdx = 0u;

    YW_EXPECT((NULL != pu8Px24) && (NULL != pu8Px48), "alloc icon pixmap buffers");
    if ((NULL != pu8Px24) && (NULL != pu8Px48))
    {
      YW_EXPECT(0 == yw_tray_sni_build_icon_pixmap_data(acIconDir, 24, pu8Px24, uBytes24),
                "build 24x24 icon pixmap");
      YW_EXPECT(0 == yw_tray_sni_build_icon_pixmap_data(acIconDir, 48, pu8Px48, uBytes48),
                "build 48x48 icon pixmap");
      for (uIdx = 0u; uIdx < uPixels24; uIdx++)
      {
        uint8_t u8A = pu8Px24[uIdx * 4u + 0u];
        uint8_t u8R = pu8Px24[uIdx * 4u + 1u];
        uint8_t u8G = pu8Px24[uIdx * 4u + 2u];
        uint8_t u8B = pu8Px24[uIdx * 4u + 3u];
        if (u8A > 0u)
        {
          uOpaque24++;
          if ((u8R >= 200u) && (u8G >= 200u) && (u8B >= 200u))
          {
            uBright24++;
          }
        }
      }
      for (uIdx = 0u; uIdx < uPixels48; uIdx++)
      {
        if (pu8Px48[uIdx * 4u + 0u] > 0u)
        {
          uOpaque48++;
        }
      }
      YW_EXPECT(uOpaque24 > 16u, "24x24 IconPixmap must contain visible pixels");
      YW_EXPECT(uBright24 > 16u, "24x24 IconPixmap fallback must render white strokes");
      YW_EXPECT(uOpaque48 > 64u, "48x48 IconPixmap must contain visible pixels");
    }
    free(pu8Px24);
    free(pu8Px48);
  }

  yw_tray_sni_build_menu_snapshot(pstModel, 0u, &stMenu);
  YW_EXPECT(0u == stMenu.bCanCopyLast, "empty draft disables copy-last");
  YW_EXPECT(0u == stMenu.u8DraftCount, "empty draft count is 0");
  YW_EXPECT(0u == stMenu.bAutostart, "autostart initially 0");

  for (uI = 1u; uI <= 6u; uI++)
  {
    char acTxt[64];
    (void)snprintf(acTxt, sizeof(acTxt), "第%u条测试语音草稿", (unsigned int)uI);
    yw_shell_voice_draft_append(&pstModel->stDrafts, (uint64)uI, acTxt);
  }
  pstModel->stSnap.u8Lang = (uint8_t)YW_LNX_LANG_EN;
  pstModel->stSnap.u8VoiceState = (uint8_t)YW_LNX_VST_REC;
  yw_tray_sni_build_menu_snapshot(pstModel, 1u, &stMenu);
  YW_EXPECT(1u == stMenu.bCanCopyLast, "non-empty draft enables copy-last");
  YW_EXPECT(5u == stMenu.u8DraftCount, "draft ring caps at 5 items");
  YW_EXPECT(1u == stMenu.bAutostart, "autostart reflects 1");
  YW_EXPECT(NULL != strstr(stMenu.acLangLabel, "英文"), "EN lang menu label");
  YW_EXPECT(NULL != strstr(stMenu.acVoiceLabel, "停止"), "REC voice menu label");
  YW_EXPECT(NULL != strstr(stMenu.aacDraftLabels[0], "第6条"), "newest draft at top");

  /* 角标优先级：安全红 > 录音苇金 > 更新蓝 > 无 */
  stBadge = yw_linux_resolve_badge(1u, 1u, 1u, 0u);
  YW_EXPECT(YW_LNX_BADGE_SECURITY_RED == stBadge.ePrimaryBadge, "red beats gold and blue");
  stBadge = yw_linux_resolve_badge(0u, 1u, 1u, 0u);
  YW_EXPECT(YW_LNX_BADGE_RECORDING == stBadge.ePrimaryBadge, "gold beats blue");
  stBadge = yw_linux_resolve_badge(0u, 1u, 0u, 0u);
  YW_EXPECT(YW_LNX_BADGE_UPDATE_BLUE == stBadge.ePrimaryBadge, "blue when update available");

  yw_linux_panel_fini(pstModel);
  free(pstModel);
}

static void yw_test__voice_ui_honest_wayland_card(void)
{
  yw_linux_panel_model_st *pstModel =
      (yw_linux_panel_model_st *)calloc(1u, sizeof(*pstModel));
  yw_shell_p1_voice_ev_st *pstEv =
      (yw_shell_p1_voice_ev_st *)calloc(1u, sizeof(*pstEv));
  yw_tray_voice_decision_st stDec;

  YW_EXPECT((NULL != pstModel) && (NULL != pstEv), "heap alloc model and ev");
  if ((NULL == pstModel) || (NULL == pstEv))
  {
    free(pstEv);
    free(pstModel);
    return;
  }
  yw_linux_panel_init(pstModel);

  /* REC -> 33ms 音浪开启、纯聆听 0 白框；ASR -> 音浪立刻停、药丸文案「转写中…」且 0 白框 */
  memset(pstEv, 0, sizeof(*pstEv));
  pstEv->u8State = (uint8_t)YW_LNX_VST_REC;
  yw_tray_voice_ui_process_event(pstModel, pstEv, 1u, 1000u, &stDec);
  YW_EXPECT(1u == stDec.bWaveTimerActive, "REC enables wave timer");
  YW_EXPECT(1u == stDec.bShowPill, "REC shows pill");
  YW_EXPECT(0u == stDec.bShowBubble, "pure REC hides bubble (no listening box)");
  YW_EXPECT('\0' == stDec.acBubblePrimary[0], "pure REC has empty bubble primary");
  YW_EXPECT('\0' == stDec.acBubbleHint[0], "pure REC has empty bubble hint");

  pstEv->u8State = (uint8_t)YW_LNX_VST_ASR;
  yw_tray_voice_ui_process_event(pstModel, pstEv, 1u, 1500u, &stDec);
  YW_EXPECT(0u == stDec.bWaveTimerActive, "ASR stops wave timer");
  YW_EXPECT(1u == stDec.bShowPill, "ASR shows pill");
  YW_EXPECT(0u == stDec.bShowBubble, "textless ASR hides bubble");
  YW_EXPECT(0 == strcmp(stDec.stVm.acPillText, "转写中…"), "ASR pill text is 转写中…");
  YW_EXPECT('\0' == stDec.acBubblePrimary[0], "textless ASR has empty bubble primary");

  /* Wayland 无焦点出字：严禁虚报已复制，强制进 PENDING_CLICK 弹「点按复制」 */
  memset(pstEv, 0, sizeof(*pstEv));
  pstEv->u64UtterID = 11u;
  pstEv->u64FocusedSessionID = 0u;
  pstEv->u8State = (uint8_t)YW_LNX_VST_IDLE;
  (void)snprintf(pstEv->acFinalText, sizeof(pstEv->acFinalText),
                 "这是一段测试Wayland无焦点双态诚实复制卡片的语音结果");
  yw_tray_voice_ui_process_event(pstModel, pstEv, 1u, 2000u, &stDec);
  YW_EXPECT(1u == stDec.bShowCopyCard, "Wayland unfocused shows copy card");
  YW_EXPECT(0u == stDec.bNeedX11ImmediateCopy, "Wayland must not claim background copy");
  YW_EXPECT(0u == stDec.bStartHideTimer, "PENDING_CLICK must not auto-hide");
  YW_EXPECT(YW_LNX_CARD_PENDING_CLICK == pstModel->stCopyCard.eState, "state PENDING_CLICK");
  YW_EXPECT(0u == pstModel->stCopyCard.bClipVerified, "clip not verified before click");
  YW_EXPECT(0 == strcmp(pstModel->stCopyCard.acHintText, "点按复制"), "honest click hint");
  YW_EXPECT(1u == yw_shell_voice_draft_count(&pstModel->stDrafts), "draft ring appended");

  /* 用户点击卡片持 pointer serial 写入后，切 COPIED_2500MS 并 2.5s 隐藏 */
  yw_linux_copy_card_on_click(&pstModel->stCopyCard, 1u, 2500u);
  YW_EXPECT(YW_LNX_CARD_COPIED_2500MS == pstModel->stCopyCard.eState, "state COPIED_2500MS");
  YW_EXPECT(1u == pstModel->stCopyCard.bClipVerified, "clip verified after click");
  YW_EXPECT(1u == yw_linux_copy_card_tick(&pstModel->stCopyCard, 4999u), "still visible at 2499ms");
  YW_EXPECT(0u == yw_linux_copy_card_tick(&pstModel->stCopyCard, 5000u), "hidden at 2500ms");

  /* X11 无焦点可直接写入并 2.5s 自动隐藏 */
  pstEv->u64UtterID = 12u;
  yw_tray_voice_ui_process_event(pstModel, pstEv, 0u, 6000u, &stDec);
  YW_EXPECT(1u == stDec.bNeedX11ImmediateCopy, "X11 allows immediate copy");
  YW_EXPECT(1u == stDec.bStartHideTimer, "X11 starts 2.5s auto-hide");
  YW_EXPECT(YW_LNX_CARD_COPIED_2500MS == pstModel->stCopyCard.eState, "X11 enters COPIED_2500MS");

  /* 有 IBus 焦点：原生落框，终态直接隐窗零残留 */
  pstEv->u64UtterID = 13u;
  pstEv->u64FocusedSessionID = 99u;
  yw_tray_voice_ui_process_event(pstModel, pstEv, 1u, 7000u, &stDec);
  YW_EXPECT(0u == stDec.bShowCopyCard, "focused session does not show copy card");
  YW_EXPECT(1u == stDec.bHideWindow, "focused IDLE hides floating window");

  /* 无麦告警 */
  memset(pstEv, 0, sizeof(*pstEv));
  pstEv->u8State = (uint8_t)YW_LNX_VST_IDLE;
  pstEv->i32WarnCode = YW_ERR_MIC_BUSY;
  yw_tray_voice_ui_process_event(pstModel, pstEv, 1u, 8000u, &stDec);
  YW_EXPECT(NULL != strstr(stDec.acBubblePrimary, "BLOCKED_HW"), "no mic warn shows BLOCKED_HW");

  yw_linux_panel_fini(pstModel);
  free(pstEv);
  free(pstModel);
}

static void yw_test__panel_pure_logic(void)
{
  char acHost[64];
  uint16_t u16Port = 0u;
  yw_tray_share_peer_st astPeers[4];
  size_t uCnt = 0u;
  const char *pcSnap =
      "{\"self_id\":\"00112233\",\"name\":\"Peer-C\",\"port\":47800,\"code\":\"A1B2-C3D4\","
      "\"members\":["
      "{\"id\":\"aa01\",\"name\":\"Peer-A\",\"ip\":\"192.168.1.10\",\"port\":47800,\"os\":2,"
      "\"online\":true,\"gx\":1,\"gy\":0},"
      "{\"id\":\"bb02\",\"name\":\"Peer-B\",\"ip\":\"192.168.1.11\",\"port\":47801,\"os\":1,"
      "\"online\":false,\"gx\":-1,\"gy\":0}]}";
  char acCfgPath[] = "/tmp/yw081_cfg_XXXXXX";
  int iFd = -1;
  char acModel[64];
  char acProv[32];
  yw_linux_gpu_status_st stGpu;
  yw_linux_share_model_st stShare;
  char acHint[128];

  YW_EXPECT(0 == yw_tray_panel_parse_host_port("192.168.1.10", acHost, sizeof(acHost), &u16Port),
            "parse bare ipv4");
  YW_EXPECT((0 == strcmp(acHost, "192.168.1.10")) && (47800u == u16Port), "default port 47800");
  YW_EXPECT(0 == yw_tray_panel_parse_host_port("192.168.1.10:48000", acHost, sizeof(acHost),
                                               &u16Port),
            "parse ipv4:port");
  YW_EXPECT((0 == strcmp(acHost, "192.168.1.10")) && (48000u == u16Port), "custom port 48000");
  YW_EXPECT(0 == yw_tray_panel_parse_host_port("[::1]:47805", acHost, sizeof(acHost), &u16Port),
            "parse ipv6:port");
  YW_EXPECT((0 == strcmp(acHost, "::1")) && (47805u == u16Port), "ipv6 host & port");
  YW_EXPECT(0 != yw_tray_panel_parse_host_port("192.168.1.10:0", acHost, sizeof(acHost), &u16Port),
            "reject port 0");

  uCnt = yw_tray_panel_parse_share_snapshot(pcSnap, astPeers, 4u);
  YW_EXPECT(2u == uCnt, "parse 2 share members");
  YW_EXPECT((0 == strcmp(astPeers[0].acId, "aa01")) && (1u == astPeers[0].bOnline) &&
                (47800u == astPeers[0].u16Port),
            "peer 0 fields");
  YW_EXPECT((0 == strcmp(astPeers[1].acName, "Peer-B")) && (0u == astPeers[1].bOnline) &&
                (47801u == astPeers[1].u16Port),
            "peer 1 fields");

  iFd = mkstemp(acCfgPath);
  YW_EXPECT(iFd >= 0, "mkstemp config.json");
  if (iFd >= 0)
  {
    const char *pcJson = "{\"asr_model\":\"qwen3-asr-0.6b-int8\",\"asr_provider\":\"cuda\"}";
    ssize_t nWr = write(iFd, pcJson, strlen(pcJson));
    YW_EXPECT(nWr == (ssize_t)strlen(pcJson), "write config.json");
    (void)close(iFd);
    yw_tray_panel_read_gpu_prefs(acCfgPath, acModel, sizeof(acModel), acProv, sizeof(acProv));
    YW_EXPECT(0 == strcmp(acModel, "qwen3-asr-0.6b-int8"), "read asr_model pref");
    YW_EXPECT(0 == strcmp(acProv, "cuda"), "read asr_provider pref");
    yw_linux_gpu_status_probe(&stGpu, acModel, acProv, "/nonexistent_lib_dir");
    YW_EXPECT(NULL != strstr(stGpu.acSummaryUtf8, "yiwei_d 日志为准"), "honest GPU probe wording");
    (void)unlink(acCfgPath);
  }

  yw_linux_share_model_init(&stShare);
  YW_EXPECT(YW_LNX_ERR_RANGE == yw_linux_share_check_send_count(&stShare, 257u, acHint,
                                                                sizeof(acHint)),
            ">256 paths returns DM_RANGE");
  YW_EXPECT(NULL != strstr(acHint, "文件夹"), ">256 hint guides folder send");
  YW_EXPECT(0 == strcmp(YW_SHELL_REMOTE_ASR_KEYCHAIN_SVC, "com.yiwei.inputmethod.remote_asr"),
            "keychain service constant");

  /* 默认收件目录解析与 yiwei_share_d 实际落盘路径一致（$XDG_DATA_HOME/yiwei/recv 或 ~/.local/share/yiwei/recv） */
  {
    const char *pcOrigXdg = getenv("XDG_DATA_HOME");
    const char *pcOrigHome = getenv("HOME");
    char acSavedXdg[512];
    char acSavedHome[512];
    int bHadXdg = 0;
    int bHadHome = 0;
    char acRecv[512];

    acSavedXdg[0] = '\0';
    acSavedHome[0] = '\0';
    if (NULL != pcOrigXdg)
    {
      (void)snprintf(acSavedXdg, sizeof(acSavedXdg), "%s", pcOrigXdg);
      bHadXdg = 1;
    }
    if (NULL != pcOrigHome)
    {
      (void)snprintf(acSavedHome, sizeof(acSavedHome), "%s", pcOrigHome);
      bHadHome = 1;
    }

    (void)unsetenv("XDG_DATA_HOME");
    (void)setenv("HOME", "/tmp/yw_test_home", 1);
    YW_EXPECT(0 == yw_tray_panel_data_file_path("recv", acRecv, sizeof(acRecv)),
              "default recv dir resolves under HOME");
    YW_EXPECT(0 == strcmp(acRecv, "/tmp/yw_test_home/.local/share/yiwei/recv"),
              "default recv dir matches yiwei_share_d ~/.local/share/yiwei/recv");
    YW_EXPECT(NULL == strstr(acRecv, "Downloads"),
              "default recv dir must not point to Downloads");

    (void)setenv("XDG_DATA_HOME", "/tmp/yw_test_xdg", 1);
    YW_EXPECT(0 == yw_tray_panel_data_file_path("recv", acRecv, sizeof(acRecv)),
              "default recv dir resolves under XDG_DATA_HOME");
    YW_EXPECT(0 == strcmp(acRecv, "/tmp/yw_test_xdg/yiwei/recv"),
              "default recv dir matches yiwei_share_d $XDG_DATA_HOME/yiwei/recv");

    (void)setenv("XDG_DATA_HOME", "", 1);
    YW_EXPECT(0 == yw_tray_panel_data_file_path("recv", acRecv, sizeof(acRecv)),
              "empty XDG_DATA_HOME falls back to HOME");
    YW_EXPECT(0 == strcmp(acRecv, "/tmp/yw_test_home/.local/share/yiwei/recv"),
              "empty XDG_DATA_HOME recv dir matches ~/.local/share/yiwei/recv");

    if (0 != bHadXdg)
    {
      (void)setenv("XDG_DATA_HOME", acSavedXdg, 1);
    }
    else
    {
      (void)unsetenv("XDG_DATA_HOME");
    }
    if (0 != bHadHome)
    {
      (void)setenv("HOME", acSavedHome, 1);
    }
    else
    {
      (void)unsetenv("HOME");
    }
  }
}

static void yw_test__voice_stop_three_pkt_sequence(void)
{
  yw_linux_panel_model_st *pstModel =
      (yw_linux_panel_model_st *)calloc(1u, sizeof(*pstModel));
  yw_shell_p1_voice_ev_st *pstEv =
      (yw_shell_p1_voice_ev_st *)calloc(1u, sizeof(*pstEv));
  yw_shell_hotkey_st stHk;
  yw_linux_evdev_t *pstEvdev = NULL;
  yw_tray_voice_decision_st stDec;
  const yw_shell_voice_draft_entry_st *pstDraft = NULL;
  int iFsmOk = 0;

  YW_EXPECT((NULL != pstModel) && (NULL != pstEv), "heap alloc for 3-pkt stop sequence");
  if ((NULL == pstModel) || (NULL == pstEv))
  {
    free(pstEv);
    free(pstModel);
    return;
  }
  yw_linux_panel_init(pstModel);
  yw_shell_hotkey_init_default(&stHk);
  pstEvdev = yw_linux_evdev_create_ex("/nonexistent_yw_input_dir", &stHk, NULL, NULL, 0u);
  YW_EXPECT(NULL != pstEvdev, "evdev instance for stop sequence");

  /* 模拟已开启录音 utter=42，随后点击停止置 bVoiceStopping=1 */
  (void)yw_linux_evdev_on_voice_state(pstEvdev, (uint8_t)YW_LNX_VST_REC, 42u, 42u);
  yw_linux_evdev_set_stopping(pstEvdev, 1);

  /* 纯过期 REC 心跳（seg=0, final=""）仍必须被拦截 */
  memset(pstEv, 0, sizeof(*pstEv));
  pstEv->u64UtterID = 42u;
  pstEv->u8State = (uint8_t)YW_LNX_VST_REC;
  pstEv->u32SegSeq = 0u;
  iFsmOk = yw_linux_evdev_on_voice_state(pstEvdev, pstEv->u8State, 42u, pstEv->u64UtterID);
  YW_EXPECT(0 == iFsmOk, "stopping rejects stale REC heartbeat in FSM");
  YW_EXPECT(1 == yw_tray_voice_ui_should_drop_event(iFsmOk, pstEv),
            "pure stale REC heartbeat must still be dropped");

  /* 包 1: (state=ASR, seg=0, final="") */
  memset(pstEv, 0, sizeof(*pstEv));
  pstEv->u64UtterID = 42u;
  pstEv->u8State = (uint8_t)YW_LNX_VST_ASR;
  pstEv->u32SegSeq = 0u;
  iFsmOk = yw_linux_evdev_on_voice_state(pstEvdev, pstEv->u8State, 42u, pstEv->u64UtterID);
  YW_EXPECT(0 == yw_tray_voice_ui_should_drop_event(iFsmOk, pstEv), "pkt1 ASR not dropped");
  yw_tray_voice_ui_process_event(pstModel, pstEv, 1u, 1000u, &stDec);
  YW_EXPECT(0u == stDec.bWaveTimerActive, "pkt1 ASR stops wave timer");

  /* 包 2: (state=REC, seg=1, focused_sid=0, final="测试文本") —— 绝不能被 bVoiceStopping 吞掉 */
  memset(pstEv, 0, sizeof(*pstEv));
  pstEv->u64UtterID = 42u;
  pstEv->u8State = (uint8_t)YW_LNX_VST_REC;
  pstEv->u32SegSeq = 1u;
  pstEv->u64FocusedSessionID = 0u;
  (void)snprintf(pstEv->acFinalText, sizeof(pstEv->acFinalText), "测试文本");
  iFsmOk = yw_linux_evdev_on_voice_state(pstEvdev, pstEv->u8State, 42u, pstEv->u64UtterID);
  YW_EXPECT(0 == iFsmOk, "pkt2 REC under bVoiceStopping returns 0 from FSM");
  YW_EXPECT(0 == yw_tray_voice_ui_should_drop_event(iFsmOk, pstEv),
            "pkt2 carrying final text and seg=1 must NOT be dropped");
  yw_tray_voice_ui_process_event(pstModel, pstEv, 1u, 1100u, &stDec);
  YW_EXPECT(1u == stDec.bShowCopyCard, "pkt2 shows Wayland honest copy card");
  YW_EXPECT(YW_LNX_CARD_PENDING_CLICK == pstModel->stCopyCard.eState,
            "pkt2 enters YW_LNX_CARD_PENDING_CLICK");

  /* 包 3: (state=IDLE, seg=0, final="") —— 复制卡须保持 PENDING_CLICK 且草稿环已收录 */
  memset(pstEv, 0, sizeof(*pstEv));
  pstEv->u64UtterID = 42u;
  pstEv->u8State = (uint8_t)YW_LNX_VST_IDLE;
  pstEv->u32SegSeq = 0u;
  iFsmOk = yw_linux_evdev_on_voice_state(pstEvdev, pstEv->u8State, 42u, pstEv->u64UtterID);
  YW_EXPECT(0 == yw_tray_voice_ui_should_drop_event(iFsmOk, pstEv), "pkt3 IDLE not dropped");
  yw_tray_voice_ui_process_event(pstModel, pstEv, 1u, 1200u, &stDec);
  YW_EXPECT(1u == stDec.bShowCopyCard, "pkt3 IDLE preserves copy card visibility");
  YW_EXPECT(0u == stDec.bHideWindow, "pkt3 IDLE must not hide pending copy card");
  YW_EXPECT(YW_LNX_CARD_PENDING_CLICK == pstModel->stCopyCard.eState,
            "copy card stays YW_LNX_CARD_PENDING_CLICK after IDLE");
  YW_EXPECT(1u == yw_shell_voice_draft_count(&pstModel->stDrafts), "draft ring has 1 item");
  pstDraft = yw_shell_voice_draft_get(&pstModel->stDrafts, 0u);
  YW_EXPECT((NULL != pstDraft) && (NULL != pstDraft->pcText) &&
                (0 == strcmp(pstDraft->pcText, "测试文本")),
            "draft ring recorded final text");

  yw_linux_evdev_destroy(pstEvdev);
  yw_linux_panel_fini(pstModel);
  free(pstEv);
  free(pstModel);
}

static void yw_test__panel_theme_and_voice_lang(void)
{
  const char *pcLight = yw_tray_panel_theme_css(0u);
  const char *pcDark = yw_tray_panel_theme_css(1u);

  YW_EXPECT((NULL != pcLight) && (NULL != pcDark), "light and dark CSS strings non-null");
  if ((NULL != pcLight) && (NULL != pcDark))
  {
    /* 浅色品牌色板与 36x20 胶囊开关 */
    YW_EXPECT(NULL != strstr(pcLight, "#FFFFFF"), "light CSS paper bg #FFFFFF");
    YW_EXPECT(NULL != strstr(pcLight, "#F7F7F5"), "light CSS warm gray card #F7F7F5");
    YW_EXPECT(NULL != strstr(pcLight, "#E3E3DE"), "light CSS 1px border #E3E3DE");
    YW_EXPECT(NULL != strstr(pcLight, "#1A1A1A"), "light CSS ink #1A1A1A");
    YW_EXPECT(NULL != strstr(pcLight, "#616469"), "light CSS muted text #616469");
    YW_EXPECT(NULL != strstr(pcLight, "#F1F0EC"), "light CSS hover #F1F0EC");
    YW_EXPECT(NULL != strstr(pcLight, "#F2B705"), "light CSS reed gold switch ON #F2B705");
    YW_EXPECT(NULL != strstr(pcLight, "#CCCBC6"), "light CSS switch OFF #CCCBC6");
    YW_EXPECT(NULL != strstr(pcLight, "min-width: 36px"), "light switch width 36px");
    YW_EXPECT(NULL != strstr(pcLight, "min-height: 20px"), "light switch height 20px");
    YW_EXPECT(NULL != strstr(pcLight, "border-radius: 10px"), "light switch radius 10px");
    YW_EXPECT(NULL != strstr(pcLight, "switch > slider"), "light switch slider rule");
    YW_EXPECT((NULL == strstr(pcLight, "#E95420")) && (NULL == strstr(pcLight, "#e95420")),
              "light CSS must not contain Yaru orange");

    /* 深色品牌色板与 36x20 胶囊开关 */
    YW_EXPECT(NULL != strstr(pcDark, "#262C2F"), "dark CSS window bg #262C2F");
    YW_EXPECT(NULL != strstr(pcDark, "#30373B"), "dark CSS card bg #30373B");
    YW_EXPECT(NULL != strstr(pcDark, "#40474B"), "dark CSS 1px border #40474B");
    YW_EXPECT(NULL != strstr(pcDark, "#F2F2F0"), "dark CSS primary text #F2F2F0");
    YW_EXPECT(NULL != strstr(pcDark, "#9DA4A9"), "dark CSS secondary text #9DA4A9");
    YW_EXPECT(NULL != strstr(pcDark, "#374045"), "dark CSS hover #374045");
    YW_EXPECT(NULL != strstr(pcDark, "#F2B705"), "dark CSS reed gold accent #F2B705");
    YW_EXPECT(NULL != strstr(pcDark, "#111111"), "dark CSS active segment ink #111111");
    YW_EXPECT(NULL != strstr(pcDark, "#52585C"), "dark CSS switch OFF #52585C");
    YW_EXPECT(NULL != strstr(pcDark, "min-width: 36px"), "dark switch width 36px");
    YW_EXPECT(NULL != strstr(pcDark, "min-height: 20px"), "dark switch height 20px");
    YW_EXPECT(NULL != strstr(pcDark, "border-radius: 10px"), "dark switch radius 10px");
    YW_EXPECT(NULL != strstr(pcDark, "switch > slider"), "dark switch slider rule");
    YW_EXPECT((NULL == strstr(pcDark, "#E95420")) && (NULL == strstr(pcDark, "#e95420")),
              "dark CSS must not contain Yaru orange");
  }

  /* 语音语种三段按钮状态归一化与标签 */
  YW_EXPECT(0u == yw_tray_panel_normalize_voice_lang(0u), "voice lang 0 -> 0");
  YW_EXPECT(1u == yw_tray_panel_normalize_voice_lang(1u), "voice lang 1 -> 1");
  YW_EXPECT(2u == yw_tray_panel_normalize_voice_lang(2u), "voice lang 2 -> 2");
  YW_EXPECT(0u == yw_tray_panel_normalize_voice_lang(99u), "out-of-range voice lang clamps to 0");
  YW_EXPECT(0 == strcmp("自动", yw_tray_panel_voice_lang_label(0u)), "voice lang 0 label 自动");
  YW_EXPECT(0 == strcmp("中文", yw_tray_panel_voice_lang_label(1u)), "voice lang 1 label 中文");
  YW_EXPECT(0 == strcmp("英文", yw_tray_panel_voice_lang_label(2u)), "voice lang 2 label 英文");

  /* 顶部分段页签标题 */
  YW_EXPECT(0 == strcmp("输入与语音", yw_tray_panel_tab_label(YW_LNX_TAB_IME_VOICE)),
            "tab 1 label 输入与语音");
  YW_EXPECT(0 == strcmp("工具箱", yw_tray_panel_tab_label(YW_LNX_TAB_FILE_SHARE)),
            "tab 2 label 工具箱");
}

static void yw_test__vbar_viewmodel_7_modes(void)
{
  yw_shell_vbar_in_st stIn;
  yw_shell_vbar_vm_st stVm;

  /* 1. HIDDEN: IDLE 无告警无复制卡 */
  memset(&stIn, 0, sizeof(stIn));
  stIn.u8VoiceState = (uint8)YW_SHELL_VST_IDLE;
  yw_shell_vbar_resolve(&stIn, &stVm);
  YW_EXPECT((YW_SHELL_VBAR_MODE_HIDDEN == stVm.eMode) && (0u == stVm.bVisible) &&
                (0u == stVm.bShowPill) && (0u == stVm.bShowBubble),
            "vbar mode 1: HIDDEN");

  /* 2. REC_PILL: 纯聆听绝对 0 白框，零「正在聆听...」 */
  memset(&stIn, 0, sizeof(stIn));
  stIn.u8VoiceState = (uint8)YW_SHELL_VST_REC;
  stIn.u8AudioLevel = 120u;
  yw_shell_vbar_resolve(&stIn, &stVm);
  YW_EXPECT((YW_SHELL_VBAR_MODE_REC_PILL == stVm.eMode) && (1u == stVm.bVisible) &&
                (1u == stVm.bShowPill) && (0u == stVm.bShowBubble) && (1u == stVm.bWaveActive) &&
                (100u == stVm.u8AudioLevel) && ('\0' == stVm.acPillText[0]) &&
                ('\0' == stVm.acBubbleText[0]) && (NULL == strstr(stVm.acBubbleText, "正在聆听")),
            "vbar mode 2: REC_PILL has bShowBubble=0 and empty text");

  /* 3. REC_BUBBLE: 实时预览 16 码点截尾，且告警优先于预览 */
  memset(&stIn, 0, sizeof(stIn));
  stIn.u8VoiceState = (uint8)YW_SHELL_VST_REC;
  stIn.u8AudioLevel = 42u;
  stIn.pcPreviewUtf8 = "这是一段超过十六个码点的实时语音预览文本用来测试截尾效果";
  yw_shell_vbar_resolve(&stIn, &stVm);
  YW_EXPECT((YW_SHELL_VBAR_MODE_REC_BUBBLE == stVm.eMode) && (1u == stVm.bShowPill) &&
                (1u == stVm.bShowBubble) && (1u == stVm.bWaveActive) &&
                (0 == strncmp(stVm.acBubbleText, "…", strlen("…"))),
            "vbar mode 3: REC_BUBBLE clamps preview to 16 cp with ellipsis");

  stIn.pcWarnUtf8 = "密码框已拦截语音采集";
  yw_shell_vbar_resolve(&stIn, &stVm);
  YW_EXPECT((YW_SHELL_VBAR_MODE_REC_BUBBLE == stVm.eMode) && (1u == stVm.bShowBubble) &&
                (0 == strcmp(stVm.acBubbleText, "密码框已拦截语音采集")),
            "vbar mode 3b: warn overrides preview in REC");

  /* 4. ASR: 无文本 0 白框 + 药丸文案「转写中…」；有预览时显示气泡 */
  memset(&stIn, 0, sizeof(stIn));
  stIn.u8VoiceState = (uint8)YW_SHELL_VST_ASR;
  yw_shell_vbar_resolve(&stIn, &stVm);
  YW_EXPECT((YW_SHELL_VBAR_MODE_ASR == stVm.eMode) && (1u == stVm.bVisible) &&
                (1u == stVm.bShowPill) && (0u == stVm.bShowBubble) && (0u == stVm.bWaveActive) &&
                (0 == strcmp(stVm.acPillText, "转写中…")) && ('\0' == stVm.acBubbleText[0]) &&
                (NULL == strstr(stVm.acBubbleText, "正在识别")),
            "vbar mode 4: textless ASR has bShowBubble=0 and pill 转写中…");

  stIn.pcPreviewUtf8 = "转写实时草稿";
  yw_shell_vbar_resolve(&stIn, &stVm);
  YW_EXPECT((YW_SHELL_VBAR_MODE_ASR == stVm.eMode) && (1u == stVm.bShowBubble) &&
                (0 == strcmp(stVm.acBubbleText, "转写实时草稿")),
            "vbar mode 4b: ASR with preview shows bubble");

  /* 5. WARN_TOAST: IDLE 告警 2500ms 自动隐 */
  memset(&stIn, 0, sizeof(stIn));
  stIn.u8VoiceState = (uint8)YW_SHELL_VST_IDLE;
  stIn.pcWarnUtf8 = "未检测到可用麦克风 (BLOCKED_HW)";
  yw_shell_vbar_resolve(&stIn, &stVm);
  YW_EXPECT((YW_SHELL_VBAR_MODE_WARN_TOAST == stVm.eMode) && (1u == stVm.bVisible) &&
                (0u == stVm.bShowPill) && (1u == stVm.bShowBubble) && (1u == stVm.bAutoHide) &&
                (YW_SHELL_VBAR_AUTO_HIDE_MS == stVm.u32AutoHideMs),
            "vbar mode 5: WARN_TOAST auto-hides in 2500ms");

  /* 6. COPY_PENDING: 无焦点未确认复制，点按复制，不自动隐 */
  memset(&stIn, 0, sizeof(stIn));
  stIn.u8VoiceState = (uint8)YW_SHELL_VST_IDLE;
  stIn.bHasCopyCard = 1u;
  stIn.bCopyVerified = 0u;
  stIn.pcCopyUtf8 = "一苇语音测试正文";
  yw_shell_vbar_resolve(&stIn, &stVm);
  YW_EXPECT((YW_SHELL_VBAR_MODE_COPY_PENDING == stVm.eMode) && (0u == stVm.bShowPill) &&
                (1u == stVm.bShowBubble) && (1u == stVm.bCopyCard) && (0u == stVm.bCopyVerified) &&
                (0u == stVm.bAutoHide) && (0u == stVm.u32AutoHideMs) &&
                (0 == strcmp(stVm.acActionLabel, "点按复制")),
            "vbar mode 6: COPY_PENDING shows 点按复制 with bAutoHide=0");

  /* 7. COPY_COPIED: 已确认复制，已复制 + 2500ms 自动隐 */
  stIn.bCopyVerified = 1u;
  yw_shell_vbar_resolve(&stIn, &stVm);
  YW_EXPECT((YW_SHELL_VBAR_MODE_COPY_COPIED == stVm.eMode) && (0u == stVm.bShowPill) &&
                (1u == stVm.bShowBubble) && (1u == stVm.bCopyCard) && (1u == stVm.bCopyVerified) &&
                (1u == stVm.bAutoHide) && (YW_SHELL_VBAR_AUTO_HIDE_MS == stVm.u32AutoHideMs) &&
                (0 == strcmp(stVm.acActionLabel, "已复制")),
            "vbar mode 7: COPY_COPIED shows 已复制 with 2500ms auto-hide");
}

static void yw_test__sni_gnome_ext_probe_and_orb_json(void)
{
  char acDir[] = "/tmp/yw102_ext_XXXXXX";
  char acGood[192];
  char acDead[192];
  char acLoose[192];
  char acLink[192];
  char acComm[64];
  char acBody[160];
  int iFd = -1;
  ssize_t nRd = 0;

  YW_EXPECT(NULL != mkdtemp(acDir), "mkdtemp for gnome ext active probe");
  acComm[0] = '\0';
  iFd = open("/proc/self/comm", O_RDONLY);
  if (iFd >= 0)
  {
    nRd = read(iFd, acComm, sizeof(acComm) - 1u);
    (void)close(iFd);
    if (nRd > 0)
    {
      acComm[(size_t)nRd] = '\0';
      while ((nRd > 0) && (('\n' == acComm[nRd - 1]) || ('\r' == acComm[nRd - 1])))
      {
        acComm[--nRd] = '\0';
      }
    }
  }

  (void)snprintf(acGood, sizeof(acGood), "%s/good.active", acDir);
  (void)snprintf(acDead, sizeof(acDead), "%s/dead.active", acDir);
  (void)snprintf(acLoose, sizeof(acLoose), "%s/loose.active", acDir);
  (void)snprintf(acLink, sizeof(acLink), "%s/link.active", acDir);

  /* 1. 合法 PID + 0600 常规文件 */
  (void)snprintf(acBody, sizeof(acBody),
                 "{\"pid\":%ld,\"ts\":1700000000,\"uuid\":\"yiwei-candidate-style@yiwei.im\"}\n",
                 (long)getpid());
  iFd = open(acGood, O_CREAT | O_WRONLY | O_TRUNC, 0600);
  if (iFd >= 0)
  {
    YW_EXPECT(write(iFd, acBody, strlen(acBody)) == (ssize_t)strlen(acBody), "write good active");
    (void)close(iFd);
    (void)chmod(acGood, 0600);
  }
  YW_EXPECT(1 == yw_tray_sni_probe_gnome_ext_active_ex(acGood, acComm),
            "valid live PID + 0600 regular file passes probe");
  YW_EXPECT(0 == yw_tray_sni_probe_gnome_ext_active(acGood),
            "non-gnome-shell PID rejected by strict gnome-shell probe");

  /* 2. 死 PID 拒绝 */
  (void)snprintf(acBody, sizeof(acBody), "{\"pid\":4194303,\"ts\":1}\n");
  iFd = open(acDead, O_CREAT | O_WRONLY | O_TRUNC, 0600);
  if (iFd >= 0)
  {
    YW_EXPECT(write(iFd, acBody, strlen(acBody)) == (ssize_t)strlen(acBody), "write dead active");
    (void)close(iFd);
    (void)chmod(acDead, 0600);
  }
  YW_EXPECT(0 == yw_tray_sni_probe_gnome_ext_active_ex(acDead, acComm), "dead PID rejected");

  /* 3. symlink 拒绝 */
  YW_EXPECT(0 == symlink(acGood, acLink), "create symlink to good active");
  YW_EXPECT(0 == yw_tray_sni_probe_gnome_ext_active_ex(acLink, acComm), "symlink rejected");

  /* 4. 宽松权限 0644 拒绝 */
  (void)snprintf(acBody, sizeof(acBody), "{\"pid\":%ld,\"ts\":1}\n", (long)getpid());
  iFd = open(acLoose, O_CREAT | O_WRONLY | O_TRUNC, 0644);
  if (iFd >= 0)
  {
    YW_EXPECT(write(iFd, acBody, strlen(acBody)) == (ssize_t)strlen(acBody), "write loose active");
    (void)close(iFd);
    (void)chmod(acLoose, 0644);
  }
  YW_EXPECT(0 == yw_tray_sni_probe_gnome_ext_active_ex(acLoose, acComm),
            "loose 0644 mode rejected");

  (void)unlink(acLink);
  (void)unlink(acLoose);
  (void)unlink(acDead);
  (void)unlink(acGood);

  /* 5. orb_state.json 完整原子落盘（0600、JSON 转义、非复制态清空 copy_full_text） */
  {
    const char *pcOrigXdg = getenv("XDG_DATA_HOME");
    char acSavedXdg[512];
    char acOrbPath[512];
    char acReadBuf[8192];
    struct stat stOrb;
    yw_tray_orb_state_st stOrbState;
    int bHadXdg = 0;

    acSavedXdg[0] = '\0';
    if (NULL != pcOrigXdg)
    {
      (void)snprintf(acSavedXdg, sizeof(acSavedXdg), "%s", pcOrigXdg);
      bHadXdg = 1;
    }
    (void)setenv("XDG_DATA_HOME", acDir, 1);

    memset(&stOrbState, 0, sizeof(stOrbState));
    stOrbState.bVisible = 1u;
    stOrbState.u8Lang = 1u;
    stOrbState.u8VoiceState = (uint8_t)YW_LNX_VST_REC;
    stOrbState.u8AudioLevel = 42u;
    stOrbState.stVbar.eMode = YW_SHELL_VBAR_MODE_REC_PILL;
    stOrbState.stVbar.bShowPill = 1u;
    stOrbState.stVbar.bShowBubble = 0u;
    stOrbState.pcCopyFullText = "should-be-cleared-in-rec";
    YW_EXPECT(0 == yw_tray_p2_bridge_write_orb_state(&stOrbState), "write REC orb_state.json");

    (void)snprintf(acOrbPath, sizeof(acOrbPath), "%s/yiwei/orb_state.json", acDir);
    YW_EXPECT((0 == lstat(acOrbPath, &stOrb)) && (0600u == (stOrb.st_mode & 0777u)),
              "orb_state.json created with 0600 mode");
    iFd = open(acOrbPath, O_RDONLY);
    if (iFd >= 0)
    {
      nRd = read(iFd, acReadBuf, sizeof(acReadBuf) - 1u);
      (void)close(iFd);
      acReadBuf[(nRd > 0) ? (size_t)nRd : 0u] = '\0';
      YW_EXPECT(NULL != strstr(acReadBuf, "\"lang\":1"), "orb_state has lang");
      YW_EXPECT(NULL != strstr(acReadBuf, "\"audio_level\":42"), "orb_state has audio_level");
      YW_EXPECT(NULL != strstr(acReadBuf, "\"show_bubble\":false"), "orb_state REC show_bubble=false");
      YW_EXPECT(NULL != strstr(acReadBuf, "\"copy_full_text\":\"\""),
                "orb_state clears copy_full_text in REC");
    }

    memset(&stOrbState, 0, sizeof(stOrbState));
    stOrbState.bVisible = 1u;
    stOrbState.u8Lang = 2u;
    stOrbState.u8BadgePrimary = 2u;
    (void)snprintf(stOrbState.acBadgeDotHex, sizeof(stOrbState.acBadgeDotHex), "#2B6EF2");
    stOrbState.stVbar.eMode = YW_SHELL_VBAR_MODE_COPY_PENDING;
    stOrbState.stVbar.bShowBubble = 1u;
    (void)snprintf(stOrbState.stVbar.acActionLabel, sizeof(stOrbState.stVbar.acActionLabel),
                   "点按复制");
    stOrbState.pcCopyFullText = "Line1\n\"Quoted\"\\Path";
    YW_EXPECT(0 == yw_tray_p2_bridge_write_orb_state(&stOrbState), "write COPY orb_state.json");
    iFd = open(acOrbPath, O_RDONLY);
    if (iFd >= 0)
    {
      nRd = read(iFd, acReadBuf, sizeof(acReadBuf) - 1u);
      (void)close(iFd);
      acReadBuf[(nRd > 0) ? (size_t)nRd : 0u] = '\0';
      YW_EXPECT(NULL != strstr(acReadBuf, "\"badge_dot_hex\":\"#2B6EF2\""),
                "orb_state has badge_dot_hex");
      YW_EXPECT(NULL != strstr(acReadBuf, "\"copy_full_text\":\"Line1\\n\\\"Quoted\\\"\\\\Path\""),
                "orb_state escapes copy_full_text JSON cleanly");
    }

    (void)unlink(acOrbPath);
    {
      /* O_NOFOLLOW 拒绝预置的 tmp symlink 写穿攻击 */
      char acTmpLink[560];
      char acVictim[560];
      (void)snprintf(acTmpLink, sizeof(acTmpLink), "%s.tmp.%lu", acOrbPath, (unsigned long)getpid());
      (void)snprintf(acVictim, sizeof(acVictim), "%s/victim.txt", acDir);
      yw_test__create_file(acVictim, 0600);
      YW_EXPECT(0 == symlink(acVictim, acTmpLink), "create tmp symlink for O_NOFOLLOW test");
      YW_EXPECT(0 != yw_tray_p2_bridge_write_orb_state(&stOrbState),
                "orb_state write must reject symlink tmp via O_NOFOLLOW");
      (void)unlink(acTmpLink);
      (void)unlink(acVictim);
    }
    {
      char acYiweiDir[512];
      (void)snprintf(acYiweiDir, sizeof(acYiweiDir), "%s/yiwei", acDir);
      (void)rmdir(acYiweiDir);
    }
    if (0 != bHadXdg)
    {
      (void)setenv("XDG_DATA_HOME", acSavedXdg, 1);
    }
    else
    {
      (void)unsetenv("XDG_DATA_HOME");
    }
  }

  (void)rmdir(acDir);
}

static void yw_test__sni_bus_name_and_hot_toggle_fsm(void)
{
  char acName[96];
  char acSmall[16];
  char acExpect1[96];
  char acExpect2[96];
  yw_tray_sni_t *pstSni = NULL;

  /* 1. 纯总线名格式化与边界校验 */
  YW_EXPECT(0 == yw_tray_sni_format_bus_name(12345ul, 1u, acName, sizeof(acName)),
            "format SNI bus name seq 1");
  YW_EXPECT(0 == strcmp(acName, "org.kde.StatusNotifierItem-12345-1"),
            "SNI bus name exact format seq 1");
  YW_EXPECT(0 == yw_tray_sni_format_bus_name(12345ul, 2u, acName, sizeof(acName)),
            "format SNI bus name seq 2");
  YW_EXPECT(0 == strcmp(acName, "org.kde.StatusNotifierItem-12345-2"),
            "SNI bus name exact format seq 2");
  YW_EXPECT(0 != yw_tray_sni_format_bus_name(0ul, 1u, acName, sizeof(acName)), "reject pid=0");
  YW_EXPECT(0 != yw_tray_sni_format_bus_name(12345ul, 0u, acName, sizeof(acName)), "reject seq=0");
  YW_EXPECT(0 != yw_tray_sni_format_bus_name(12345ul, 1u, acSmall, sizeof(acSmall)),
            "reject truncated bus name buffer");

  /* 2. 禁用 -> 启用 -> 幂等启用 -> 禁用 -> 再启用 -> 再禁用 状态机与序号递增 */
  pstSni = yw_tray_sni_create_offline(NULL);
  YW_EXPECT(NULL != pstSni, "yw_tray_sni_create_offline instance");
  if (NULL != pstSni)
  {
    (void)snprintf(acExpect1, sizeof(acExpect1), "org.kde.StatusNotifierItem-%lu-1",
                   (unsigned long)getpid());
    (void)snprintf(acExpect2, sizeof(acExpect2), "org.kde.StatusNotifierItem-%lu-2",
                   (unsigned long)getpid());

    YW_EXPECT(0u == yw_tray_sni_is_registered(pstSni), "initial unregistered");
    YW_EXPECT(0u == yw_tray_sni_bus_seq(pstSni), "initial bus seq is 0");
    YW_EXPECT('\0' == yw_tray_sni_bus_name(pstSni)[0], "initial bus name is empty");

    /* 禁用态幂等 */
    yw_tray_sni_set_registered(pstSni, 0u);
    YW_EXPECT(0u == yw_tray_sni_is_registered(pstSni), "disable idempotent");
    YW_EXPECT(0u == yw_tray_sni_bus_seq(pstSni), "disable does not increment seq");

    /* 首次启用（模拟扩展禁用/锁屏 -> AppIndicator 接管） */
    yw_tray_sni_set_registered(pstSni, 1u);
    YW_EXPECT(1u == yw_tray_sni_is_registered(pstSni), "first enable sets registered");
    YW_EXPECT(1u == yw_tray_sni_bus_seq(pstSni), "first enable increments seq to 1");
    YW_EXPECT(0 == strcmp(yw_tray_sni_bus_name(pstSni), acExpect1),
              "first enable assigns pid-1 bus name");

    /* 重复启用幂等，不重分配序号 */
    yw_tray_sni_set_registered(pstSni, 1u);
    YW_EXPECT(1u == yw_tray_sni_bus_seq(pstSni), "repeated enable keeps seq 1");

    /* 再次禁用（模拟扩展重启用/解锁 -> 释放总线名清旧标） */
    yw_tray_sni_set_registered(pstSni, 0u);
    YW_EXPECT(0u == yw_tray_sni_is_registered(pstSni), "disable clears registered");
    YW_EXPECT(1u == yw_tray_sni_bus_seq(pstSni), "disable preserves seq counter");
    YW_EXPECT('\0' == yw_tray_sni_bus_name(pstSni)[0], "disable clears active bus name");

    /* 再次启用（第二次锁屏 -> 序号递增为 2） */
    yw_tray_sni_set_registered(pstSni, 1u);
    YW_EXPECT(1u == yw_tray_sni_is_registered(pstSni), "re-enable sets registered");
    YW_EXPECT(2u == yw_tray_sni_bus_seq(pstSni), "re-enable increments seq to 2");
    YW_EXPECT(0 == strcmp(yw_tray_sni_bus_name(pstSni), acExpect2),
              "re-enable assigns pid-2 bus name");

    /* 终态禁用 */
    yw_tray_sni_set_registered(pstSni, 0u);
    YW_EXPECT(0u == yw_tray_sni_is_registered(pstSni), "final disable clears registered");
    YW_EXPECT('\0' == yw_tray_sni_bus_name(pstSni)[0], "final disable clears bus name");

    yw_tray_sni_destroy(pstSni);
  }
}

static void yw_test__write_nonempty_file(dm_in const char *pcPath)
{
  int iFd = open(pcPath, O_CREAT | O_WRONLY | O_TRUNC, 0600);
  if (iFd >= 0)
  {
    const char acStub[] = "yw";
    ssize_t iWr = write(iFd, acStub, sizeof(acStub) - 1u);
    YW_EXPECT(iWr == (ssize_t)(sizeof(acStub) - 1u), "write stub bytes");
    (void)close(iFd);
  }
}

static void yw_test__orb_toolbox_ctl_json_and_remote(void)
{
  yw_linux_ctl_req_st stReq;
  char acLongMic[160];
  char acDir[] = "/tmp/yw106_tb_XXXXXX";
  char acModelDir[256];
  char acQ3Dir[320];
  char acQ3TokDir[360];
  char acSvDir[320];
  char acFile[400];
  char acJson[YW_LNX_CTL_RESP_MAX];
  char acRemPath[320];
  char acErr[128];
  const char *pcOrigXdg = getenv("XDG_DATA_HOME");
  char acSavedXdg[512];
  int bHadXdg = 0;

  /* 1. 协议容量与 5 条新命令解析 + 换行/控制字符注入拒止 */
  YW_EXPECT(4096u == YW_LNX_CTL_RESP_MAX, "YW_LNX_CTL_RESP_MAX must be 4096");
  YW_EXPECT(YW_LNX_CTL_CMD_ORB_TOOLBOX_STATE == yw_linux_ctl_parse_cmd_name("orb-toolbox-state"),
            "parse_cmd_name orb-toolbox-state");
  YW_EXPECT(YW_LNX_CTL_CMD_PANEL_REMOTE_ASR == yw_linux_ctl_parse_cmd_name("panel-remote-asr"),
            "parse_cmd_name panel-remote-asr");

  YW_EXPECT((YW_LNX_CTL_OK == yw_linux_ctl_parse_line("orb-toolbox-state", 17u, &stReq)) &&
                (YW_LNX_CTL_CMD_ORB_TOOLBOX_STATE == stReq.eCmd),
            "parse_line orb-toolbox-state");
  YW_EXPECT((YW_LNX_CTL_OK == yw_linux_ctl_parse_line("panel-remote-asr", 16u, &stReq)) &&
                (YW_LNX_CTL_CMD_PANEL_REMOTE_ASR == stReq.eCmd),
            "parse_line panel-remote-asr");

  YW_EXPECT((YW_LNX_CTL_OK == yw_linux_ctl_parse_line("set-voice-lang 0", 16u, &stReq)) &&
                (YW_LNX_CTL_CMD_SET_VOICE_LANG == stReq.eCmd) && (0 == strcmp(stReq.acArg, "0")),
            "parse_line set-voice-lang 0");
  YW_EXPECT((YW_LNX_CTL_OK == yw_linux_ctl_parse_line("set-voice-lang 2", 16u, &stReq)) &&
                (YW_LNX_CTL_CMD_SET_VOICE_LANG == stReq.eCmd) && (0 == strcmp(stReq.acArg, "2")),
            "parse_line set-voice-lang 2");
  YW_EXPECT(YW_LNX_CTL_OK != yw_linux_ctl_parse_line("set-voice-lang 3", 16u, &stReq),
            "reject out-of-range voice lang 3");
  YW_EXPECT(YW_LNX_CTL_OK != yw_linux_ctl_parse_line("set-voice-lang 1\nquit", 21u, &stReq),
            "reject newline injection in set-voice-lang");

  YW_EXPECT((YW_LNX_CTL_OK == yw_linux_ctl_parse_line("set-voice-mic", 13u, &stReq)) &&
                (YW_LNX_CTL_CMD_SET_VOICE_MIC == stReq.eCmd) && ('\0' == stReq.acArg[0]),
            "parse_line empty set-voice-mic (auto)");
  YW_EXPECT((YW_LNX_CTL_OK ==
             yw_linux_ctl_parse_line("set-voice-mic USB Condenser Mic", 31u, &stReq)) &&
                (YW_LNX_CTL_CMD_SET_VOICE_MIC == stReq.eCmd) &&
                (0 == strcmp(stReq.acArg, "USB Condenser Mic")),
            "parse_line set-voice-mic with spaces");
  YW_EXPECT(YW_LNX_CTL_OK != yw_linux_ctl_parse_line("set-voice-mic bad\nmic", 21u, &stReq),
            "reject newline injection in set-voice-mic");
  YW_EXPECT(YW_LNX_CTL_OK != yw_linux_ctl_parse_line("set-voice-mic bad\tmic", 21u, &stReq),
            "reject tab control char in set-voice-mic");
  memset(acLongMic, 'a', sizeof(acLongMic));
  memcpy(acLongMic, "set-voice-mic ", 14u);
  acLongMic[sizeof(acLongMic) - 1u] = '\0';
  YW_EXPECT(YW_LNX_CTL_OK != yw_linux_ctl_parse_line(acLongMic, strlen(acLongMic), &stReq),
            "reject overlong mic name >= 128 bytes");

  YW_EXPECT((YW_LNX_CTL_OK == yw_linux_ctl_parse_line("set-asr-model auto", 18u, &stReq)) &&
                (YW_LNX_CTL_CMD_SET_ASR_MODEL == stReq.eCmd) && (0 == strcmp(stReq.acArg, "auto")),
            "parse_line set-asr-model auto");
  YW_EXPECT((YW_LNX_CTL_OK == yw_linux_ctl_parse_line("set-asr-model qwen3", 19u, &stReq)) &&
                (0 == strcmp(stReq.acArg, "qwen3")),
            "parse_line set-asr-model qwen3");
  YW_EXPECT((YW_LNX_CTL_OK == yw_linux_ctl_parse_line("set-asr-model sensevoice", 24u, &stReq)) &&
                (0 == strcmp(stReq.acArg, "sensevoice")),
            "parse_line set-asr-model sensevoice");
  YW_EXPECT((YW_LNX_CTL_OK == yw_linux_ctl_parse_line("set-asr-model remote", 20u, &stReq)) &&
                (0 == strcmp(stReq.acArg, "remote")),
            "parse_line set-asr-model remote");
  YW_EXPECT(YW_LNX_CTL_OK != yw_linux_ctl_parse_line("set-asr-model unknown", 21u, &stReq),
            "reject unknown asr model token");
  YW_EXPECT(YW_LNX_CTL_OK != yw_linux_ctl_parse_line("set-asr-model qwen3\r", 20u, &stReq),
            "reject CR injection in set-asr-model");

  /* 2. format_toolbox_json + 目录探针 + set_remote_asr_enabled 无损 0600 翻转 */
  YW_EXPECT(NULL != mkdtemp(acDir), "mkdtemp for YW-106 toolbox test");
  acSavedXdg[0] = '\0';
  if (NULL != pcOrigXdg)
  {
    (void)snprintf(acSavedXdg, sizeof(acSavedXdg), "%s", pcOrigXdg);
    bHadXdg = 1;
  }
  (void)setenv("XDG_DATA_HOME", acDir, 1);

  (void)snprintf(acModelDir, sizeof(acModelDir), "%s/models", acDir);
  (void)mkdir(acModelDir, 0700);
  (void)snprintf(acFile, sizeof(acFile), "%s/yiwei", acDir);
  (void)mkdir(acFile, 0700);

  /* 未配置 asr_remote.json 时：启用返 NOT_CFG，关闭返 OK 且不建文件 */
  YW_EXPECT(YW_TRAY_REM_ERR_NOT_CFG == yw_tray_p2_bridge_set_remote_asr_enabled(1u),
            "enable remote without asr_remote.json returns NOT_CFG");
  YW_EXPECT(YW_TRAY_REM_OK == yw_tray_p2_bridge_set_remote_asr_enabled(0u),
            "disable remote without asr_remote.json is no-op OK");

  {
    yw_shell_p1_audio_dev_list_st stMics;
    yw_tray_toolbox_state_in_st stIn;

    memset(&stMics, 0, sizeof(stMics));
    stMics.u32Count = 2u;
    (void)snprintf(stMics.astDevs[0].acName, sizeof(stMics.astDevs[0].acName), "Built-in Mic");
    stMics.astDevs[0].u8IsDefault = 1u;
    (void)snprintf(stMics.astDevs[1].acName, sizeof(stMics.astDevs[1].acName), "USB \"Pro\"\\Mic");
    stMics.astDevs[1].u8IsDefault = 0u;

    memset(&stIn, 0, sizeof(stIn));
    stIn.bCapEnabled = 1u;
    stIn.u8VoiceLang = 1u;
    stIn.pcCapHotkey = "shift+ctrl+a";
    stIn.pcMicDev = "USB \"Pro\"\\Mic";
    stIn.pcAsrModel = "";
    stIn.pcModelDir = acModelDir;
    stIn.pstMics = &stMics;

    YW_EXPECT(0 == yw_tray_p2_bridge_format_toolbox_json(&stIn, acJson, sizeof(acJson)),
              "format_toolbox_json succeeds with empty model dir");
    YW_EXPECT(NULL == strchr(acJson, '\n'), "toolbox json is strictly single line");
    YW_EXPECT(NULL != strstr(acJson, "\"cap_enabled\":true"), "json has cap_enabled");
    YW_EXPECT(NULL != strstr(acJson, "\"cap_hotkey\":\"shift+ctrl+a\""), "json has cap_hotkey");
    YW_EXPECT(NULL != strstr(acJson, "\"voice_lang\":1"), "json has voice_lang");
    YW_EXPECT(NULL != strstr(acJson, "\"mic_dev\":\"USB \\\"Pro\\\"\\\\Mic\""),
              "json escapes quotes and backslash in mic_dev");
    YW_EXPECT(NULL != strstr(acJson, "\"name\":\"USB \\\"Pro\\\"\\\\Mic\",\"default\":false"),
              "json escapes mic name in mics array");
    YW_EXPECT(NULL != strstr(acJson, "\"asr_model\":\"auto\""), "json normalizes empty model to auto");
    YW_EXPECT(NULL != strstr(acJson, "\"qwen3_ready\":false"), "qwen3_ready false when empty");
    YW_EXPECT(NULL != strstr(acJson, "\"sensevoice_ready\":false"),
              "sensevoice_ready false when empty");
    YW_EXPECT(NULL != strstr(acJson, "\"remote_configured\":false"),
              "remote_configured false when missing");

    /* 写入完整模型文件 + 合法局域网 asr_remote.json */
    (void)snprintf(acQ3Dir, sizeof(acQ3Dir), "%s/%s", acModelDir, YW_SHELL_MODEL_DIR_QWEN3);
    (void)snprintf(acQ3TokDir, sizeof(acQ3TokDir), "%s/tokenizer", acQ3Dir);
    (void)snprintf(acSvDir, sizeof(acSvDir), "%s/%s", acModelDir, YW_SHELL_MODEL_DIR_SENSEVOICE);
    (void)mkdir(acQ3Dir, 0700);
    (void)mkdir(acQ3TokDir, 0700);
    (void)mkdir(acSvDir, 0700);
    (void)snprintf(acFile, sizeof(acFile), "%s/conv_frontend.onnx", acQ3Dir);
    yw_test__write_nonempty_file(acFile);
    (void)snprintf(acFile, sizeof(acFile), "%s/encoder.int8.onnx", acQ3Dir);
    yw_test__write_nonempty_file(acFile);
    (void)snprintf(acFile, sizeof(acFile), "%s/decoder.int8.onnx", acQ3Dir);
    yw_test__write_nonempty_file(acFile);
    (void)snprintf(acFile, sizeof(acFile), "%s/vocab.json", acQ3TokDir);
    yw_test__write_nonempty_file(acFile);
    (void)snprintf(acFile, sizeof(acFile), "%s/tokens.txt", acSvDir);
    yw_test__write_nonempty_file(acFile);
    (void)snprintf(acFile, sizeof(acFile), "%s/model.int8.onnx", acSvDir);
    yw_test__write_nonempty_file(acFile);

    {
      yw_shell_remote_asr_cfg_st stRem;
      yw_shell_remote_asr_cfg_st stReload;
      struct stat stRemStat;

      yw_shell_remote_asr_cfg_defaults(&stRem);
      stRem.bEnabled = 0;
      (void)snprintf(stRem.acEndpointUrl, sizeof(stRem.acEndpointUrl),
                     "http://192.168.1.50:8765/v1/audio/transcriptions");
      (void)snprintf(stRem.acModel, sizeof(stRem.acModel), "Qwen3-ASR");
      (void)snprintf(stRem.acPartialModel, sizeof(stRem.acPartialModel), "Qwen3-Fast");
      stRem.i32TimeoutMs = 9500;
      stRem.bFallbackLocal = 0;

      (void)snprintf(acRemPath, sizeof(acRemPath), "%s/yiwei/asr_remote.json", acDir);
      YW_EXPECT(DM_PLUG_OK == yw_linux_ipc_remote_asr_save_file(acRemPath, &stRem, acErr,
                                                                sizeof(acErr)),
                "save initial asr_remote.json");

      stIn.pcAsrModel = "qwen3";
      YW_EXPECT(0 == yw_tray_p2_bridge_format_toolbox_json(&stIn, acJson, sizeof(acJson)),
                "format_toolbox_json succeeds with ready models & LAN remote");
      YW_EXPECT(NULL != strstr(acJson, "\"asr_model\":\"qwen3\""), "json has asr_model qwen3");
      YW_EXPECT(NULL != strstr(acJson, "\"qwen3_ready\":true"), "qwen3_ready true");
      YW_EXPECT(NULL != strstr(acJson, "\"sensevoice_ready\":true"), "sensevoice_ready true");
      YW_EXPECT(NULL != strstr(acJson, "\"remote_configured\":true"), "remote_configured true");
      YW_EXPECT(NULL != strstr(acJson, "\"remote_enabled\":false"), "remote_enabled false");
      YW_EXPECT(NULL != strstr(acJson, "\"remote_label\":\"局域网服务（Qwen3-ASR）\""),
                "remote_label uses yw_shell_remote_asr_format_menu_label");

      /* 翻转启用 -> 校验 0600 权限 + 全字段无损保留 */
      YW_EXPECT(YW_TRAY_REM_OK == yw_tray_p2_bridge_set_remote_asr_enabled(1u),
                "set_remote_asr_enabled(1) succeeds");
      YW_EXPECT((0 == lstat(acRemPath, &stRemStat)) && (0600u == (stRemStat.st_mode & 0777u)),
                "asr_remote.json retains 0600 mode after enable");
      YW_EXPECT(DM_PLUG_OK == yw_linux_ipc_remote_asr_load_file(acRemPath, &stReload),
                "reload asr_remote.json after enable");
      YW_EXPECT((1 == stReload.bEnabled) &&
                    (0 == strcmp(stReload.acEndpointUrl, stRem.acEndpointUrl)) &&
                    (0 == strcmp(stReload.acModel, "Qwen3-ASR")) &&
                    (0 == strcmp(stReload.acPartialModel, "Qwen3-Fast")) &&
                    (9500 == stReload.i32TimeoutMs) && (0 == stReload.bFallbackLocal),
                "enable preserves all remote ASR fields losslessly");

      /* 翻转关闭 -> 校验 0600 权限 + 全字段无损保留 */
      YW_EXPECT(YW_TRAY_REM_OK == yw_tray_p2_bridge_set_remote_asr_enabled(0u),
                "set_remote_asr_enabled(0) succeeds");
      YW_EXPECT((0 == lstat(acRemPath, &stRemStat)) && (0600u == (stRemStat.st_mode & 0777u)),
                "asr_remote.json retains 0600 mode after disable");
      YW_EXPECT(DM_PLUG_OK == yw_linux_ipc_remote_asr_load_file(acRemPath, &stReload),
                "reload asr_remote.json after disable");
      YW_EXPECT((0 == stReload.bEnabled) &&
                    (0 == strcmp(stReload.acEndpointUrl, stRem.acEndpointUrl)) &&
                    (0 == strcmp(stReload.acModel, "Qwen3-ASR")) &&
                    (0 == strcmp(stReload.acPartialModel, "Qwen3-Fast")) &&
                    (9500 == stReload.i32TimeoutMs) && (0 == stReload.bFallbackLocal),
                "disable preserves all remote ASR fields losslessly");

      (void)unlink(acRemPath);
    }

    (void)snprintf(acFile, sizeof(acFile), "%s/conv_frontend.onnx", acQ3Dir);
    (void)unlink(acFile);
    (void)snprintf(acFile, sizeof(acFile), "%s/encoder.int8.onnx", acQ3Dir);
    (void)unlink(acFile);
    (void)snprintf(acFile, sizeof(acFile), "%s/decoder.int8.onnx", acQ3Dir);
    (void)unlink(acFile);
    (void)snprintf(acFile, sizeof(acFile), "%s/vocab.json", acQ3TokDir);
    (void)unlink(acFile);
    (void)snprintf(acFile, sizeof(acFile), "%s/tokens.txt", acSvDir);
    (void)unlink(acFile);
    (void)snprintf(acFile, sizeof(acFile), "%s/model.int8.onnx", acSvDir);
    (void)unlink(acFile);
    (void)rmdir(acQ3TokDir);
    (void)rmdir(acQ3Dir);
    (void)rmdir(acSvDir);
    (void)rmdir(acModelDir);
    (void)snprintf(acFile, sizeof(acFile), "%s/yiwei", acDir);
    (void)rmdir(acFile);
  }

  if (0 != bHadXdg)
  {
    (void)setenv("XDG_DATA_HOME", acSavedXdg, 1);
  }
  else
  {
    (void)unsetenv("XDG_DATA_HOME");
  }
  (void)rmdir(acDir);
}

int main(void)
{
  yw_test__evdev_probe_and_perm();
  yw_test__evdev_keymap_and_fsm();
  yw_test__sni_menu_and_icons();
  yw_test__voice_ui_honest_wayland_card();
  yw_test__panel_pure_logic();
  yw_test__voice_stop_three_pkt_sequence();
  yw_test__panel_theme_and_voice_lang();
  yw_test__vbar_viewmodel_7_modes();
  yw_test__sni_gnome_ext_probe_and_orb_json();
  yw_test__sni_bus_name_and_hot_toggle_fsm();
  yw_test__orb_toolbox_ctl_json_and_remote();

  if (0 != s_iFailCount)
  {
    (void)fprintf(stderr, "test_linux_tray: %d failures\n", s_iFailCount);
    return 1;
  }
  (void)printf("test_linux_tray: ALL 11 TEST GROUPS PASSED\n");
  return 0;
}
