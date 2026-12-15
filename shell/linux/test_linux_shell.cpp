/**
 ******************************************************************************
 * @file    test_linux_shell.cpp
 * @brief   Linux 外壳跨平台核心全量自动化单测（UDS 0600/Fail-Open/7候选/面板与角标状态机）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_linux_autostart.h"
#include "yw_linux_ctl.h"
#include "yw_linux_ipc.h"
#include "yw_linux_ui_model.h"
#include "yw_shell_brand.h"

#include <dm/frame.h>
#include <dm/tlv.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <poll.h>
#include <pthread.h>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace
{

int g_iPass = 0;
int g_iFail = 0;

void t_check(const char *name, bool ok)
{
  if (ok)
  {
    g_iPass++;
  }
  else
  {
    g_iFail++;
    std::fprintf(stderr, "FAIL: %s\n", name);
  }
}

/* ==================== 1. 色板与角标优先级测试 ==================== */

void test_theme_and_badge()
{
  /* 锁① 规范色板 */
  t_check("palette: paper #FFFFFF", YW_LNX_COLOR_PAPER_HEX == 0xFFFFFFu);
  t_check("palette: warm gray #F7F7F5", YW_LNX_COLOR_WARM_GRAY_HEX == 0xF7F7F5u);
  t_check("palette: ink #1A1A1A", YW_LNX_COLOR_INK_HEX == 0x1A1A1Au);
  t_check("palette: reed gold #F2B705", YW_LNX_COLOR_REED_GOLD_HEX == 0xF2B705u);
  t_check("palette: alert red #C24A32", YW_LNX_COLOR_ALERT_RED_HEX == 0xC24A32u);
  t_check("palette: update blue #2B6EF2", YW_LNX_COLOR_UPDATE_BLUE_HEX == 0x2B6EF2u);
  t_check("palette: update blue != alert red",
          YW_LNX_COLOR_UPDATE_BLUE_HEX != YW_LNX_COLOR_ALERT_RED_HEX);

  /* 角标优先级状态机 */
  auto stIdle = yw_linux_resolve_badge(0u, 0u, 0u, 0u);
  t_check("badge idle: NONE", stIdle.eDotBadge == YW_LNX_BADGE_NONE &&
                                  stIdle.ePrimaryBadge == YW_LNX_BADGE_NONE &&
                                  stIdle.bIsRecording == 0u);

  auto stUpd = yw_linux_resolve_badge(0u, 1u, 0u, 0u);
  t_check("badge update: BLUE #2B6EF2 (never red)",
          stUpd.eDotBadge == YW_LNX_BADGE_UPDATE_BLUE &&
              stUpd.ePrimaryBadge == YW_LNX_BADGE_UPDATE_BLUE &&
              stUpd.u32DotHex == YW_LNX_COLOR_UPDATE_BLUE_HEX);

  auto stSec = yw_linux_resolve_badge(1u, 1u, 0u, 0u);
  t_check("badge security overrides update blue -> RED #C24A32",
          stSec.eDotBadge == YW_LNX_BADGE_SECURITY_RED &&
              stSec.ePrimaryBadge == YW_LNX_BADGE_SECURITY_RED &&
              stSec.u32DotHex == YW_LNX_COLOR_ALERT_RED_HEX);

  auto stRec = yw_linux_resolve_badge(0u, 0u, 1u, 0u);
  t_check("badge recording: isRecording=1 primary=RECORDING",
          stRec.bIsRecording == 1u && stRec.ePrimaryBadge == YW_LNX_BADGE_RECORDING);
}

/* ==================== 2. 7 候选、312px 面板与 12B 热键测试 ==================== */

void test_ui_model_and_hotkey()
{
  t_check("cand clamp: 12 -> 7", yw_linux_clamp_cand_count(12u) == 7u);
  t_check("cand clamp: 5 -> 5", yw_linux_clamp_cand_count(5u) == 5u);

  /* 312px 面板模型初始化（堆分配，防 500 词结构占大栈帧） */
  auto panel = std::make_unique<yw_linux_panel_model_st>();
  yw_linux_panel_init(panel.get());
  t_check("panel width == 312px & default voice float btn enabled",
          panel->u32WidthPx == 312u && panel->stSnap.u8VoiceFloatBtn == 1u);
  yw_linux_panel_fini(panel.get());

  /* 12B 热键校验（直用 yw_shell_p1 原生结构体与编解码） */
  constexpr uint16_t kKeyF18 = static_cast<uint16_t>(YW_SHELL_KEY_F1 + 17u);
  yw_shell_hotkey_st hk;
  yw_shell_hotkey_init_default(&hk);
  uint8_t blob[12];
  yw_shell_hotkey_st dec;
  t_check("hotkey: default Right Alt 12B roundtrip",
          yw_shell_hotkey_encode(&hk, blob) == YW_ERR_OK &&
              yw_shell_hotkey_decode(blob, &dec) == YW_ERR_OK && dec.u16Keycode == YW_SHELL_KEY_RALT);

  auto badShift = hk;
  badShift.u16Keycode = YW_SHELL_KEY_LSHIFT;
  t_check("hotkey: reject single Shift",
          yw_shell_hotkey_validate(&badShift) == YW_ERR_HOTKEY_INVALID);
  auto badCaps = hk;
  badCaps.u16Keycode = YW_SHELL_KEY_CAPSLOCK;
  t_check("hotkey: reject single CapsLock",
          yw_shell_hotkey_validate(&badCaps) == YW_ERR_HOTKEY_INVALID);

  /* 扩展功能键 F18/F24 校验、12B 编解码、组合键与 X11 keysym 0xFFBE..0xFFD5 映射，拒绝越界 0xE119u
   */
  t_check("hotkey: X11 F18(0xFFCF) -> F18 & F24(0xFFD5) -> YW_SHELL_KEY_F24",
          yw_linux_x11_keysym_to_hotkey_code(0xFFCFu) == kKeyF18 &&
              yw_linux_x11_keysym_to_hotkey_code(0xFFD5u) == YW_SHELL_KEY_F24 &&
              yw_linux_x11_keysym_to_hotkey_code(0xFFD6u) == 0u);

  auto hkF18 = hk;
  hkF18.u8Kind = YW_SHELL_HK_FKEY;
  hkF18.u32ModMask = 0u;
  hkF18.u16Keycode = kKeyF18;
  t_check("hotkey: F18 12B roundtrip", yw_shell_hotkey_encode(&hkF18, blob) == YW_ERR_OK &&
                                           yw_shell_hotkey_decode(blob, &dec) == YW_ERR_OK &&
                                           dec.u16Keycode == kKeyF18);

  auto hkF24 = hkF18;
  hkF24.u16Keycode = YW_SHELL_KEY_F24;
  t_check("hotkey: F24 12B roundtrip", yw_shell_hotkey_encode(&hkF24, blob) == YW_ERR_OK &&
                                           yw_shell_hotkey_decode(blob, &dec) == YW_ERR_OK &&
                                           dec.u16Keycode == YW_SHELL_KEY_F24);

  auto hkComboF18 = hk;
  hkComboF18.u8Kind = YW_SHELL_HK_COMBO;
  hkComboF18.u32ModMask = YW_SHELL_MOD_ALT;
  hkComboF18.u16Keycode = kKeyF18;
  t_check("hotkey: Alt+F18 combo valid", yw_shell_hotkey_validate(&hkComboF18) == YW_ERR_OK);

  auto badF25 = hkF18;
  badF25.u16Keycode = 0xE119u;
  t_check("hotkey: reject out-of-range F25 (0xE119)",
          yw_shell_hotkey_validate(&badF25) == YW_ERR_HOTKEY_INVALID);
  hkComboF18.u16Keycode = 0xE119u;
  t_check("hotkey: reject combo out-of-range F25 (0xE119)",
          yw_shell_hotkey_validate(&hkComboF18) == YW_ERR_HOTKEY_INVALID);
}

/* ==================== 3. 真实 UDS 0600 + yw_shell_ipc + Fail-Open + 退避恢复联调
 * ==================== */

struct MockSrv
{
  int listenFd;
  volatile int stop;
  volatile int hangMode;
  volatile uint8_t lastSyncRole;
  volatile uint32_t lastCtxTermCnt;
  volatile uint16_t lastSettingsSubOp;
  volatile uint32_t lastSendFileCnt;
  char sockPath[104];
  pthread_t tid;
};

int fd_write_all(int fd, const void *buf, size_t len)
{
  const auto *p = static_cast<const uint8_t *>(buf);
  size_t off = 0u;
  while (off < len)
  {
    ssize_t n = write(fd, p + off, len - off);
    if (n > 0)
    {
      off += static_cast<size_t>(n);
    }
    else if (n < 0 && errno == EINTR)
    {
      continue;
    }
    else
    {
      return -1;
    }
  }
  return 0;
}

int fd_read_exact(int fd, void *buf, size_t len, volatile int *stop)
{
  auto *p = static_cast<uint8_t *>(buf);
  size_t off = 0u;
  while (off < len && *stop == 0)
  {
    struct pollfd pfd = {fd, POLLIN, 0};
    int pr = poll(&pfd, 1, 20);
    if (pr == 0)
    {
      continue;
    }
    if (pr < 0)
    {
      return -1;
    }
    ssize_t n = read(fd, p + off, len - off);
    if (n <= 0)
    {
      return -1;
    }
    off += static_cast<size_t>(n);
  }
  return (off == len) ? 0 : -1;
}

void srv_send_resp(int fd, uint32_t rid, int32_t st, const uint8_t *body, size_t len)
{
  uint8_t hdr[DM_FRAME_HEAD];
  dm_frame_head_st h;
  std::memset(&h, 0, sizeof(h));
  h.u16Magic = DM_FRAME_MAGIC;
  h.u8Ver = DM_FRAME_VER;
  h.u8Hlen = DM_FRAME_HLEN_MIN;
  h.u8Type = DM_FRAME_T_RESP;
  h.u.stResp.i32Status = st;
  h.u.stResp.u32ReqID = rid;
  h.u32Len = static_cast<uint32_t>(len);
  (void)dm_frame_put(hdr, &h);
  (void)fd_write_all(fd, hdr, sizeof(hdr));
  if (len > 0u && body != nullptr)
  {
    (void)fd_write_all(fd, body, len);
  }
}

void srv_send_notify(int fd, uint16_t topic, uint32_t seq, const uint8_t *body, size_t len)
{
  uint8_t hdr[DM_FRAME_HEAD];
  dm_frame_head_st h;
  std::memset(&h, 0, sizeof(h));
  h.u16Magic = DM_FRAME_MAGIC;
  h.u8Ver = DM_FRAME_VER;
  h.u8Hlen = DM_FRAME_HLEN_MIN;
  h.u8Type = DM_FRAME_T_NOTIFY;
  h.u.stNotify.u16TopicID = topic;
  h.u.stNotify.u16SubID = 0u;
  h.u.stNotify.u32Seq = seq;
  h.u32Len = static_cast<uint32_t>(len);
  (void)dm_frame_put(hdr, &h);
  (void)fd_write_all(fd, hdr, sizeof(hdr));
  if (len > 0u && body != nullptr)
  {
    (void)fd_write_all(fd, body, len);
  }
}

void *mock_srv_main(void *arg)
{
  auto *srv = static_cast<MockSrv *>(arg);
  while (srv->stop == 0)
  {
    struct pollfd lpfd = {srv->listenFd, POLLIN, 0};
    if (poll(&lpfd, 1, 20) <= 0)
    {
      continue;
    }
    int cfd = accept(srv->listenFd, nullptr, nullptr);
    if (cfd < 0)
    {
      continue;
    }
    while (srv->stop == 0)
    {
      uint8_t hdr[DM_FRAME_HEAD];
      dm_frame_head_st h;
      if (fd_read_exact(cfd, hdr, sizeof(hdr), &srv->stop) != 0)
      {
        break;
      }
      if (dm_frame_get(hdr, &h) != 0 || h.u32Len > DM_PLUG_FRAME_MAX)
      {
        break;
      }
      std::vector<uint8_t> req(h.u32Len);
      if (h.u32Len > 0u && fd_read_exact(cfd, req.data(), h.u32Len, &srv->stop) != 0)
      {
        break;
      }
      if (srv->hangMode != 0)
      {
        /* 分片休眠等待，客户端断开或 hangMode 解除后立刻退出旧连接回到 accept() */
        for (int s = 0; s < 20 && srv->hangMode != 0 && srv->stop == 0; s++)
        {
          (void)usleep(10000u);
        }
        if (srv->hangMode == 0)
        {
          break;
        }
        continue;
      }
      uint8_t resp[1024];
      dm_tlv_wr_st wr;
      dm_tlv_wr_init(&wr, resp, sizeof(resp));
      uint16_t op = h.u.stReq.u16OpID;
      uint32_t rid = h.u.stReq.u32ReqID;

      if (op == YW_OP_IME_SYNC_SNAPSHOT)
      {
        dm_tlv_rd_st rrd;
        dm_tlv_item_st rit;
        dm_tlv_rd_init(&rrd, req.data(), req.size());
        while (1 == dm_tlv_next(&rrd, &rit))
        {
          uint8_t rval = 0u;
          if (rit.u16Tag == YW_T_CLIENT_ROLE && dm_tlv_as_u8(&rit, &rval))
          {
            srv->lastSyncRole = rval;
          }
        }
        (void)dm_tlv_put_u64(&wr, YW_T_STATE_SEQ, 11u);
        (void)dm_tlv_put_u8(&wr, YW_T_LANG, YW_LNX_LANG_ZH);
        (void)dm_tlv_put_u16(&wr, YW_T_IDLE_MIN, 5u);
        (void)dm_tlv_put_u8(&wr, YW_T_VOICE_LANG, 1u);
        (void)dm_tlv_put_u8(&wr, YW_T_VOICE_FLOAT_BTN, 1u);
        (void)dm_tlv_put_str(&wr, YW_T_VOICE_MIC_DEV, "pulse-default");
        srv_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
      }
      else if (op == YW_OP_IME_KEY_EVENT)
      {
        (void)dm_tlv_put_u8(&wr, YW_T_HANDLED, 1u);
        (void)dm_tlv_put_str(&wr, YW_T_PREEDIT, "yi'wei");
        (void)dm_tlv_put_u32(&wr, YW_T_PAGE_GEN, 33u);
        (void)dm_tlv_put_u8(&wr, YW_T_FOCUS_IDX, 0u);
        const char *cands[7] = {"一苇", "以为", "依偎", "一味", "一维", "一位", "遗忘"};
        for (int i = 0; i < 7; i++)
        {
          (void)dm_tlv_put_str(&wr, YW_T_CAND_TEXT, cands[i]);
          (void)dm_tlv_put_u8(&wr, YW_T_CAND_KIND, static_cast<uint8_t>(YW_CAND_KIND_RIME));
        }
        srv_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
      }
      else if (op == YW_OP_UPDATER_CHECK)
      {
        /* 在 RESP 前推送蓝点更新通知与语音上屏通知 */
        uint8_t nb[256];
        dm_tlv_wr_st nw;
        dm_tlv_wr_init(&nw, nb, sizeof(nb));
        (void)dm_tlv_put_u8(&nw, YW_T_UPD_STATE, YW_LNX_UPD_AVAILABLE);
        (void)dm_tlv_put_str(&nw, YW_T_UPD_VER, "0.2.0");
        srv_send_notify(cfd, YW_TOPIC_UPDATER_STATE, 1u, nb, dm_tlv_wr_len(&nw));

        dm_tlv_wr_init(&nw, nb, sizeof(nb));
        (void)dm_tlv_put_u64(&nw, YW_T_UTTER_ID, 77u);
        (void)dm_tlv_put_u8(&nw, YW_T_VOICE_STATE, YW_LNX_VST_IDLE);
        (void)dm_tlv_put_str(&nw, YW_T_FINAL_TEXT, "一苇输入");
        srv_send_notify(cfd, YW_TOPIC_VOICE_STATE, 2u, nb, dm_tlv_wr_len(&nw));

        (void)dm_tlv_put_u8(&wr, YW_T_UPD_STATE, YW_LNX_UPD_AVAILABLE);
        srv_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
      }
      else if (op == YW_OP_MODEL_VERIFY_NOW)
      {
        uint8_t nb[256];
        dm_tlv_wr_st nw;
        dm_tlv_wr_init(&nw, nb, sizeof(nb));
        (void)dm_tlv_put_str(&nw, YW_T_MODEL_ID, "silero-vad");
        (void)dm_tlv_put_u8(&nw, YW_T_MODEL_STATE, YW_LNX_MODEL_TAMPERED);
        (void)dm_tlv_put_i32(&nw, YW_T_ERR_CODE, YW_ERR_MODEL_TAMPERED);
        srv_send_notify(cfd, YW_TOPIC_MODEL_STATE, 3u, nb, dm_tlv_wr_len(&nw));

        srv_send_resp(cfd, rid, 0, nullptr, 0u);
      }
      else if (op == YW_OP_VOICE_START)
      {
        dm_tlv_rd_st rrd;
        dm_tlv_item_st rit;
        uint32_t termCnt = 0u;
        dm_tlv_rd_init(&rrd, req.data(), req.size());
        while (1 == dm_tlv_next(&rrd, &rit))
        {
          if (rit.u16Tag == YW_T_WORD_UTF8)
          {
            termCnt++;
          }
        }
        srv->lastCtxTermCnt = termCnt;
        (void)dm_tlv_put_u64(&wr, YW_T_UTTER_ID, 901u);
        (void)dm_tlv_put_u8(&wr, YW_T_VOICE_STATE, YW_LNX_VST_REC);
        srv_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
      }
      else if (op == YW_OP_VOICE_STOP)
      {
        dm_tlv_rd_st rrd;
        dm_tlv_item_st rit;
        uint64_t uid = 0u;
        dm_tlv_rd_init(&rrd, req.data(), req.size());
        while (1 == dm_tlv_next(&rrd, &rit))
        {
          if (rit.u16Tag == YW_T_UTTER_ID)
          {
            (void)dm_tlv_as_u64(&rit, &uid);
          }
        }
        uint8_t stVal = (uid == 901u) ? YW_LNX_VST_IDLE : YW_LNX_VST_ASR;
        (void)dm_tlv_put_u8(&wr, YW_T_VOICE_STATE, stVal);
        srv_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
      }
      else if (op == YW_OP_SETTINGS_UPDATE)
      {
        srv->lastSettingsSubOp = h.u.stReq.u16SubOp;
        (void)dm_tlv_put_u32(&wr, YW_T_CFG_VER, 9u);
        srv_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
      }
      else if (op == YW_OP_AUDIO_LIST_DEVICES)
      {
        (void)dm_tlv_put_str(&wr, YW_T_AUDIO_DEV_NAME, "PipeWire Default");
        (void)dm_tlv_put_u8(&wr, YW_T_AUDIO_DEV_DEFAULT, 1u);
        (void)dm_tlv_put_str(&wr, YW_T_AUDIO_DEV_NAME, "USB Studio Mic");
        (void)dm_tlv_put_u8(&wr, YW_T_AUDIO_DEV_DEFAULT, 0u);
        srv_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
      }
      else if (op == YW_OP_HOTWORD_LIST)
      {
        std::vector<uint8_t> big(32768u);
        dm_tlv_wr_st bw;
        dm_tlv_wr_init(&bw, big.data(), big.size());
        (void)dm_tlv_put_u32(&bw, YW_T_HOTWORD_VER, 42u);
        (void)dm_tlv_put_u32(&bw, YW_T_MANUAL_CNT, 120u);
        (void)dm_tlv_put_u32(&bw, YW_T_AUTO_CNT, 88u);
        for (uint32_t i = 0u; i < 120u; i++)
        {
          char wbuf[48];
          (void)std::snprintf(wbuf, sizeof(wbuf), "专名词条_%03u_YiweiCUDA", i);
          (void)dm_tlv_put_str(&bw, YW_T_WORD_UTF8, wbuf);
        }
        srv_send_resp(cfd, rid, 0, big.data(), dm_tlv_wr_len(&bw));
      }
      else if (op == YW_OP_SHARE_SET_ENABLED)
      {
        uint8_t nb[256];
        dm_tlv_wr_st nw;
        dm_tlv_wr_init(&nw, nb, sizeof(nb));
        (void)dm_tlv_put_u8(&nw, YW_T_P2_SLOT, 0u);
        (void)dm_tlv_put_u8(&nw, YW_T_P2_STATE, 2u);
        (void)dm_tlv_put_i64(&nw, YW_T_P2_PID, 4321);
        srv_send_notify(cfd, YW_TOPIC_P2_STATE, 10u, nb, dm_tlv_wr_len(&nw));

        dm_tlv_wr_init(&nw, nb, sizeof(nb));
        (void)dm_tlv_put_u8(&nw, YW_T_SHARE_EV_KIND, YW_SHARE_EV_ASK);
        (void)dm_tlv_put_str(&nw, YW_T_SHARE_PEER_ID, "0123456789abcdef0123456789abcdef");
        (void)dm_tlv_put_str(&nw, YW_T_SHARE_PEER_NAME, "Peer-A");
        srv_send_notify(cfd, YW_TOPIC_SHARE_EVENT, 11u, nb, dm_tlv_wr_len(&nw));

        dm_tlv_wr_init(&nw, nb, sizeof(nb));
        (void)dm_tlv_put_u32(&nw, YW_T_SHARE_XFER_ID, 77u);
        (void)dm_tlv_put_u8(&nw, YW_T_SHARE_XFER_IS_SEND, 1u);
        (void)dm_tlv_put_u8(&nw, YW_T_SHARE_XFER_STATE, YW_SHARE_XFER_ACTIVE);
        (void)dm_tlv_put_u64(&nw, YW_T_DONE_BYTES, 512u);
        (void)dm_tlv_put_u64(&nw, YW_T_TOTAL_BYTES, 1024u);
        (void)dm_tlv_put_str(&nw, YW_T_SHARE_XFER_TITLE, "demo.zip");
        srv_send_notify(cfd, YW_TOPIC_SHARE_XFER, 12u, nb, dm_tlv_wr_len(&nw));

        (void)dm_tlv_put_u8(&wr, YW_T_P2_STATE, 2u);
        (void)dm_tlv_put_u32(&wr, YW_T_CFG_VER, 15u);
        srv_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
      }
      else if (op == YW_OP_SHARE_RENEW_CODE)
      {
        (void)dm_tlv_put_str(&wr, YW_T_SHARE_CODE, "A9C4-M7K2");
        srv_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
      }
      else if (op == YW_OP_SHARE_SEND_FILES)
      {
        dm_tlv_rd_st rrd;
        dm_tlv_item_st rit;
        uint32_t pcnt = 0u;
        dm_tlv_rd_init(&rrd, req.data(), req.size());
        while (1 == dm_tlv_next(&rrd, &rit))
        {
          if (rit.u16Tag == YW_T_SHARE_PATH)
          {
            pcnt++;
          }
        }
        srv->lastSendFileCnt = pcnt;
        (void)dm_tlv_put_u32(&wr, YW_T_SHARE_XFER_ID, 55u);
        srv_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
      }
      else
      {
        srv_send_resp(cfd, rid, 0, nullptr, 0u);
      }
    }
    (void)close(cfd);
  }
  return nullptr;
}

struct IpcCbCtx
{
  yw_linux_panel_model_st panel;
  int fdEvents;
  int lastFd;
  int voiceEvents;
  int updaterEvents;
  int modelEvents;
  int p2StateEvents;
  int shareEvents;
  int shareXferEvents;
  int64_t lastP2Pid;
  std::string lastSharePeer;
  std::string lastVoiceFinal;
};

void cb_p2_state(dm_io void *u, dm_in const yw_shell_p2_state_ev_st *ev)
{
  auto *c = static_cast<IpcCbCtx *>(u);
  c->p2StateEvents++;
  c->lastP2Pid = ev->i64Pid;
}

void cb_share_ev(dm_io void *u, dm_in const yw_shell_share_ev_st *ev)
{
  auto *c = static_cast<IpcCbCtx *>(u);
  c->shareEvents++;
  c->lastSharePeer = ev->acPeerName;
}

void cb_share_xfer(dm_io void *u, dm_in const yw_shell_share_xfer_ev_st *ev)
{
  auto *c = static_cast<IpcCbCtx *>(u);
  c->shareXferEvents++;
  yw_linux_share_model_upsert_xfer(&c->panel.stShare, ev);
}

void cb_fd(dm_io void *u, dm_in int fd)
{
  auto *c = static_cast<IpcCbCtx *>(u);
  c->fdEvents++;
  c->lastFd = fd;
}

void cb_voice(dm_io void *u, dm_in const yw_shell_p1_voice_ev_st *ev)
{
  auto *c = static_cast<IpcCbCtx *>(u);
  c->voiceEvents++;
  c->lastVoiceFinal = ev->acFinalText;
  yw_linux_panel_apply_voice(&c->panel, ev);
}

void cb_model(dm_io void *u, dm_in const yw_shell_p1_model_item_st *m)
{
  auto *c = static_cast<IpcCbCtx *>(u);
  c->modelEvents++;
  yw_linux_panel_apply_model(&c->panel, m);
}

void cb_updater(dm_io void *u, dm_in const yw_shell_p1_updater_info_st *upd)
{
  auto *c = static_cast<IpcCbCtx *>(u);
  c->updaterEvents++;
  yw_linux_panel_apply_updater(&c->panel, upd);
}

void test_uds_0600_ipc_and_fail_open()
{
  MockSrv srv;
  std::memset(&srv, 0, sizeof(srv));
  srv.listenFd = -1;
  (void)std::snprintf(srv.sockPath, sizeof(srv.sockPath), "/tmp/yw_lnx_test_%d.sock",
                      static_cast<int>(getpid()));
  (void)unlink(srv.sockPath);

  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un addr;
  std::memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  std::memcpy(addr.sun_path, srv.sockPath, std::strlen(srv.sockPath) + 1u);
  bool okSrv = (fd >= 0 &&
                bind(fd, reinterpret_cast<const struct sockaddr *>(&addr),
                     static_cast<socklen_t>(sizeof(addr))) == 0 &&
                chmod(srv.sockPath, 0600) == 0 && listen(fd, 4) == 0);
  t_check("uds 0600 mock server bind/chmod/listen", okSrv);
  if (!okSrv)
  {
    if (fd >= 0)
    {
      (void)close(fd);
    }
    return;
  }
  srv.listenFd = fd;
  (void)pthread_create(&srv.tid, nullptr, mock_srv_main, &srv);

  auto cbCtx = std::make_unique<IpcCbCtx>();
  cbCtx->lastFd = -1;
  yw_linux_panel_init(&cbCtx->panel);

  yw_linux_ipc_opt_st opt;
  std::memset(&opt, 0, sizeof(opt));
  opt.pcEndpoint = srv.sockPath;
  opt.u8ClientRole = YW_CLIENT_ROLE_TRAY_PANEL;
  opt.stCbs.pfOnFdChanged = cb_fd;
  opt.stCbs.pfOnVoiceEvent = cb_voice;
  opt.stCbs.pfOnModelUpdate = cb_model;
  opt.stCbs.pfOnUpdaterUpdate = cb_updater;
  opt.stCbs.pfOnP2State = cb_p2_state;
  opt.stCbs.pfOnShareEvent = cb_share_ev;
  opt.stCbs.pfOnShareXfer = cb_share_xfer;
  opt.stCbs.pvUser = cbCtx.get();

  yw_linux_ipc_t *cli = yw_linux_ipc_create(&opt);
  t_check("uds: yw_linux_ipc_create succeeded", cli != nullptr);
  if (cli == nullptr)
  {
    srv.stop = 1;
    (void)pthread_join(srv.tid, nullptr);
    (void)close(srv.listenFd);
    (void)unlink(srv.sockPath);
    return;
  }

  /* 1. SYNC_SNAPSHOT + fd 挂接回调 + P1 新字段透传 */
  yw_shell_p1_snapshot_st snap;
  t_check("uds: SYNC_SNAPSHOT over 0600 socket -> CONNECTED & fd notified & P1 fields",
          yw_linux_ipc_sync_snapshot(cli, 1u, 500u, &snap) == 0 && snap.u8Lang == YW_LNX_LANG_ZH &&
              snap.u8VoiceLang == 1u && snap.u8VoiceFloatBtn == 1u &&
              std::strcmp(snap.acVoiceMicDev, "pulse-default") == 0 &&
              yw_linux_ipc_fd(cli) >= 0 && cbCtx->lastFd >= 0 &&
              yw_linux_ipc_state(cli) == YW_IPC_ST_CONNECTED);

  /* 2. KEY_EVENT -> 7 候选 + pageGen */
  yw_shell_p1_cand_page_st page;
  t_check("uds: KEY_EVENT returns 7 candidates & pageGen=33",
          yw_linux_ipc_key_event(cli, 1u, 'y', 0u, 0u, &page) == 0 && page.u8Handled == 1u &&
              page.u8Count == 7u && page.u32PageGen == 33u &&
              std::strcmp(page.aacCand[0], "一苇") == 0);

  /* 3. 在途 NOTIFY 延迟派发：call 返回前回调为 0，pump_notify 后派发更新蓝点与语音事件 */
  t_check("uds: UPDATER_CHECK succeeds",
          yw_linux_ipc_updater_cmd(cli, YW_OP_UPDATER_CHECK, nullptr) == 0);
  t_check("uds: in-flight NOTIFY deferred until pump_notify (zero reentrancy)",
          cbCtx->updaterEvents == 0 && cbCtx->voiceEvents == 0);
  int pumped = yw_linux_ipc_pump_notify(cli);
  auto bAfterUpd = yw_linux_panel_badge(&cbCtx->panel);
  t_check("uds: pump_notify delivers BLUE update dot & VOICE_STATE",
          pumped >= 2 && cbCtx->updaterEvents == 1 && cbCtx->voiceEvents == 1 &&
              cbCtx->lastVoiceFinal == "一苇输入" &&
              bAfterUpd.eDotBadge == YW_LNX_BADGE_UPDATE_BLUE &&
              bAfterUpd.u32DotHex == YW_LNX_COLOR_UPDATE_BLUE_HEX);

  /* 4. 模型篡改广播升级为安全红点（覆盖更新蓝点） */
  t_check("uds: MODEL_VERIFY_NOW triggers tamper notify",
          yw_linux_ipc_model_action(cli, YW_OP_MODEL_VERIFY_NOW, "silero-vad", 0u) == 0);
  (void)yw_linux_ipc_pump_notify(cli);
  auto bAfterTamper = yw_linux_panel_badge(&cbCtx->panel);
  t_check("uds: tamper broadcast upgrades badge to RED #C24A32 overriding blue",
          cbCtx->modelEvents == 1 && bAfterTamper.eDotBadge == YW_LNX_BADGE_SECURITY_RED &&
              bAfterTamper.u32DotHex == YW_LNX_COLOR_ALERT_RED_HEX);

  /* 5. TC-L1-07: P1 扩展 RPC（上下文语音、voice_stop_ex、设置/热键、麦设备、64KB 堆热词列表） */
  {
    const char *ctxTerms[3] = {"CUDA", "IBus", "Wayland"};
    uint64_t utterId = 0u;
    t_check("tc-l1-07: voice_start_ctx sends 3 terms & gets utterId=901",
            yw_linux_ipc_voice_start_ctx(cli, 1u, 2u, 0u, ctxTerms, 3u, &utterId) == 0 &&
                utterId == 901u && srv.lastCtxTermCnt == 3u);

    uint8_t stEmpty = 99u;
    uint8_t stNorm = 99u;
    t_check("tc-l1-07: voice_stop_ex parses sync IDLE (0ms empty) & ASR",
            yw_linux_ipc_voice_stop_ex(cli, 1u, 901u, &stEmpty) == 0 &&
                stEmpty == YW_LNX_VST_IDLE &&
                yw_linux_ipc_voice_stop_ex(cli, 1u, 902u, &stNorm) == 0 &&
                stNorm == YW_LNX_VST_ASR);

    t_check("tc-l1-07: settings u8/u16/str roundtrip",
            yw_linux_ipc_settings_u8(cli, YW_SUBOP_SETTINGS_VOICE_LANG, YW_T_VOICE_LANG, 2u) == 0 &&
                srv.lastSettingsSubOp == YW_SUBOP_SETTINGS_VOICE_LANG &&
                yw_linux_ipc_settings_u16(cli, YW_SUBOP_SETTINGS_IDLE_MIN, YW_T_IDLE_MIN, 10u) ==
                    0 &&
                srv.lastSettingsSubOp == YW_SUBOP_SETTINGS_IDLE_MIN &&
                yw_linux_ipc_settings_str(cli, YW_SUBOP_SETTINGS_VOICE_MIC, YW_T_VOICE_MIC_DEV,
                                          "usb-mic") == 0 &&
                srv.lastSettingsSubOp == YW_SUBOP_SETTINGS_VOICE_MIC);

    yw_shell_hotkey_st hkOk;
    yw_shell_hotkey_init_default(&hkOk);
    yw_shell_hotkey_st hkBad = hkOk;
    hkBad.u16Keycode = YW_SHELL_KEY_LSHIFT;
    t_check("tc-l1-07: settings_hotkey accepts RALT & rejects LSHIFT",
            yw_linux_ipc_settings_hotkey(cli, &hkOk) == 0 &&
                yw_linux_ipc_settings_hotkey(cli, &hkBad) == YW_ERR_HOTKEY_INVALID);

    yw_shell_p1_audio_dev_list_st devs;
    t_check("tc-l1-07: audio_list_devs decodes 2 devices with default flag",
            yw_linux_ipc_audio_list_devs(cli, &devs) == 0 && devs.u32Count == 2u &&
                devs.astDevs[0].u8IsDefault == 1u &&
                std::strcmp(devs.astDevs[1].acName, "USB Studio Mic") == 0);

    auto hwList = std::make_unique<yw_shell_p1_hotword_list_st>();
    uint32_t expectWords = (120u < YW_SHELL_P1_HOTWORD_MAX) ? 120u : YW_SHELL_P1_HOTWORD_MAX;
    t_check("tc-l1-07: hotword_list 64KB heap buf decodes large list without error",
            yw_linux_ipc_hotword_list(cli, hwList.get()) == 0 && hwList->u32Ver == 42u &&
                hwList->u32ManualCnt == 120u && hwList->u32AutoCnt == 88u &&
                hwList->u32WordCount == expectWords &&
                std::strcmp(hwList->aacWords[0], "专名词条_000_YiweiCUDA") == 0);

    t_check("tc-l1-07: hotword upsert & delete roundtrip",
            yw_linux_ipc_hotword_upsert(cli, "一苇输入法") == 0 &&
                yw_linux_ipc_hotword_delete(cli, "一苇输入法") == 0 &&
                yw_linux_ipc_hotword_upsert(cli, "") == DM_PLUG_ERR_ARG);
  }

  /* 5b. TC-L1-08: P2 广播回调 + yw_linux_ipc_raw 直调 yw_shell_p2_* + >256 项拦截 */
  {
    yw_shell_ipc_t *raw = yw_linux_ipc_raw(cli);
    uint8_t p2State = 0u;
    uint32_t cfgVer = 0u;
    int32_t status = -1;
    char code[24] = {0};
    t_check("tc-l1-08: yw_linux_ipc_raw + yw_shell_p2_set_bool_op & renew_code",
            raw != nullptr &&
                yw_shell_p2_set_bool_op(raw, YW_OP_SHARE_SET_ENABLED, 1u, &p2State, &cfgVer,
                                        &status, 500u) == DM_PLUG_OK &&
                status == 0 && p2State == 2u && cfgVer == 15u &&
                yw_shell_p2_share_renew_code(raw, code, sizeof(code), &status, 500u) ==
                    DM_PLUG_OK &&
                std::strcmp(code, "A9C4-M7K2") == 0);

    int p2Pumped = yw_linux_ipc_pump_notify(cli);
    t_check("tc-l1-08: 0x8601/0x8602/0x8603 P2 notifies dispatched",
            p2Pumped >= 3 && cbCtx->p2StateEvents == 1 && cbCtx->lastP2Pid == 4321 &&
                cbCtx->shareEvents == 1 && cbCtx->lastSharePeer == "Peer-A" &&
                cbCtx->shareXferEvents == 1 && cbCtx->panel.stShare.u32XferCount == 1u &&
                cbCtx->panel.stShare.astXfers[0].u32XferId == 77u);

    std::vector<const char *> tooMany(257u, "/tmp/demo.txt");
    char errMsg[128] = {0};
    uint32_t xid = 0u;
    t_check("tc-l1-08: share_send_files rejects >256 paths with DM_RANGE & hint",
            yw_linux_ipc_share_send_files(cli, "0123456789abcdef0123456789abcdef", tooMany.data(),
                                          257u, &xid, errMsg, sizeof(errMsg)) == YW_LNX_ERR_RANGE &&
                std::strcmp(errMsg, YW_LNX_SHARE_MANY_MSG) == 0);

    const char *twoFiles[2] = {"/tmp/a.txt", "/tmp/b.txt"};
    t_check("tc-l1-08: share_send_files sends <=256 paths & returns xferId=55",
            yw_linux_ipc_share_send_files(cli, "0123456789abcdef0123456789abcdef", twoFiles, 2u,
                                          &xid, errMsg, sizeof(errMsg)) == 0 &&
                xid == 55u && srv.lastSendFileCnt == 2u);
  }

  /* 6. 80ms Fail-Open 熔断 + 退避窗内 O(1) 直通 + 500ms 后自动恢复 */
  srv.hangMode = 1;
  uint64_t t0 = yw_linux_mono_ms();
  int rc1 = yw_linux_ipc_key_event(cli, 1u, 'a', 0u, 0u, &page);
  uint64_t dt1 = yw_linux_mono_ms() - t0;
  t_check("fail-open: 1st 80ms timeout -> DEGRADED",
          rc1 == DM_PLUG_ERR_TIMEOUT && dt1 < 160u &&
              yw_linux_ipc_state(cli) == YW_IPC_ST_DEGRADED);

  int rc2 = yw_linux_ipc_key_event(cli, 1u, 'b', 0u, 0u, &page);
  t_check("fail-open: 2nd timeout -> FAIL_OPEN",
          rc2 == DM_PLUG_ERR_TIMEOUT && yw_linux_ipc_state(cli) == YW_IPC_ST_FAIL_OPEN);

  /* 退避窗内 O(1) 立即降级 */
  uint64_t tFast = yw_linux_mono_ms();
  int rc3 = yw_linux_ipc_key_event(cli, 1u, 'c', 0u, 0u, &page);
  uint64_t dtFast = yw_linux_mono_ms() - tFast;
  t_check("fail-open: within 500ms backoff -> O(1) instant pass-through (<10ms)",
          rc3 == DM_PLUG_ERR_NOT_CON && dtFast < 10u);

  /* 服务端恢复 + 推进虚拟单调钟超过 500ms -> 自动重连恢复 CONNECTED */
  srv.hangMode = 0;
  (void)usleep(30000u);
  yw_linux_ipc_set_fake_clock(cli, 1, yw_linux_mono_ms() + 600u);
  int rcRecover = yw_linux_ipc_key_event(cli, 1u, 'y', 0u, 0u, &page);
  yw_linux_ipc_set_fake_clock(cli, 0, 0u);
  t_check("fail-open: recovers to CONNECTED after 500ms backoff",
          rcRecover == 0 && yw_linux_ipc_state(cli) == YW_IPC_ST_CONNECTED && page.u8Count == 7u);

  yw_linux_ipc_destroy(cli);
  yw_linux_panel_fini(&cbCtx->panel);

  /* 7. 验证 clientRole 动态透传（IME_SHELL 不被硬编码为 TRAY_PANEL，P1-8） */
  {
    yw_linux_ipc_opt_st imeOpt;
    std::memset(&imeOpt, 0, sizeof(imeOpt));
    imeOpt.pcEndpoint = srv.sockPath;
    imeOpt.u8ClientRole = YW_CLIENT_ROLE_IME_SHELL;
    yw_linux_ipc_t *imeCli = yw_linux_ipc_create(&imeOpt);
    srv.lastSyncRole = 0u;
    int rcIme = (imeCli != nullptr) ? yw_linux_ipc_sync_snapshot(imeCli, 2u, 500u, &snap) : -1;
    t_check("uds: sync_snapshot sends configured u8ClientRole (IME_SHELL)",
            rcIme == 0 && srv.lastSyncRole == YW_CLIENT_ROLE_IME_SHELL);
    yw_linux_ipc_destroy(imeCli);
  }

  /* 8. UDS 0600 强权限边界校验：0640 与 0644 socket 均必须拒连 (P0-3) */
  {
    const mode_t badModes[2] = {0640, 0644};
    const char *modeNames[2] = {"uds: rejects 0640 socket mode", "uds: rejects 0644 socket mode"};
    for (int m = 0; m < 2; m++)
    {
      (void)chmod(srv.sockPath, badModes[m]);
      yw_linux_ipc_opt_st badOpt;
      std::memset(&badOpt, 0, sizeof(badOpt));
      badOpt.pcEndpoint = srv.sockPath;
      badOpt.u8ClientRole = YW_CLIENT_ROLE_IME_SHELL;
      yw_linux_ipc_t *badCli = yw_linux_ipc_create(&badOpt);
      int rcBad = (badCli != nullptr) ? yw_linux_ipc_sync_snapshot(badCli, 3u, 200u, &snap) : 0;
      t_check(modeNames[m],
              badCli != nullptr && rcBad == DM_PLUG_ERR_NOT_CON && yw_linux_ipc_fd(badCli) < 0);
      yw_linux_ipc_destroy(badCli);
    }
    (void)chmod(srv.sockPath, 0600);
  }

  /* 9. 语音文本 8192B 协议上限对齐验证 (P2-3) */
  t_check("voice: acRawText/acFinalText aligned to 8192B protocol max",
          sizeof(yw_shell_p1_voice_ev_st::acRawText) >= 8193u &&
              sizeof(yw_shell_p1_voice_ev_st::acFinalText) >= 8193u);

  srv.stop = 1;
  (void)pthread_join(srv.tid, nullptr);
  (void)close(srv.listenFd);
  (void)unlink(srv.sockPath);
}

/* ==================== 4. TC-L1-09 & TC-L1-12: 复制卡/草稿/GPU/互传模型 ==================== */

void test_copy_card_drafts_gpu_and_share()
{
  /* Wayland 双态诚实复制卡：无聚焦强制 bClipVerified=0 -> PENDING_CLICK，点按后切 2.5s */
  auto card = std::make_unique<yw_linux_copy_card_st>();
  yw_linux_copy_card_init(card.get());
  t_check("tc-l1-09: copy card starts HIDDEN", card->eState == YW_LNX_CARD_HIDDEN);

  const char *longText = "今天天气很好我们在Ubuntu上测试一苇语音输入法双态诚实复制功能";
  yw_linux_copy_card_on_unfocused(card.get(), longText, 1u, 1u, 1000u);
  t_check("tc-l1-09: Wayland unfocused forces PENDING_CLICK (never fake COPIED)",
          card->eState == YW_LNX_CARD_PENDING_CLICK && card->bClipVerified == 0u &&
              std::strcmp(card->acHintText, "点按复制") == 0 &&
              yw_linux_copy_card_tick(card.get(), 99999u) == 1u);

  t_check("tc-l1-09: tail preview clamped with leading ellipsis",
          std::strncmp(card->acTailPreview, "…", std::strlen("…")) == 0);

  yw_linux_copy_card_on_click(card.get(), 1u, 2000u);
  t_check("tc-l1-09: click enters COPIED_2500MS & auto-hides at +2500ms",
          card->eState == YW_LNX_CARD_COPIED_2500MS && card->bClipVerified == 1u &&
              yw_linux_copy_card_tick(card.get(), 4499u) == 1u &&
              yw_linux_copy_card_tick(card.get(), 4500u) == 0u &&
              card->eState == YW_LNX_CARD_HIDDEN);

  yw_linux_copy_card_on_unfocused(card.get(), "短句测试", 0u, 1u, 5000u);
  t_check("tc-l1-09: X11 verified clip enters COPIED_2500MS directly",
          card->eState == YW_LNX_CARD_COPIED_2500MS && card->bClipVerified == 1u &&
              yw_linux_copy_card_tick(card.get(), 7500u) == 0u);

  /* 5 条内存语音草稿环 */
  auto panel = std::make_unique<yw_linux_panel_model_st>();
  yw_linux_panel_init(panel.get());
  auto ev = std::make_unique<yw_shell_p1_voice_ev_st>();
  for (uint64_t i = 1u; i <= 6u; i++)
  {
    std::memset(ev.get(), 0, sizeof(*ev));
    ev->u64UtterID = i;
    ev->u8State = YW_LNX_VST_IDLE;
    (void)std::snprintf(ev->acFinalText, sizeof(ev->acFinalText), "草稿_%llu",
                        static_cast<unsigned long long>(i));
    yw_linux_panel_apply_voice(panel.get(), ev.get());
  }
  const yw_shell_voice_draft_entry_st *last = yw_shell_voice_draft_get(&panel->stDrafts, 0u);
  t_check("tc-l1-09: 5 voice drafts ring keeps newest 5",
          yw_shell_voice_draft_count(&panel->stDrafts) == 5u && last != nullptr &&
              std::strcmp(last->pcText, "草稿_6") == 0);
  yw_linux_panel_clear_drafts(panel.get());
  t_check("tc-l1-09: clear_drafts empties ring",
          yw_shell_voice_draft_count(&panel->stDrafts) == 0u);

  /* 诚实 GPU 偏好 + 本地 CUDA 运行库探测 */
  char gpuDir[128];
  (void)std::snprintf(gpuDir, sizeof(gpuDir), "/tmp/yw_lnx_gpu_%d", static_cast<int>(getpid()));
  (void)mkdir(gpuDir, 0755);
  yw_linux_gpu_status_probe(&panel->stGpu, "sensevoice-small", "cuda", gpuDir);
  t_check("tc-l1-09: GPU probe reports missing libs honestly",
          panel->stGpu.bProbeDone == 1u && panel->stGpu.bHasOrtCudaSo == 0u &&
              panel->stGpu.bHasCudartSo == 0u &&
              std::strstr(panel->stGpu.acSummaryUtf8, "yiwei_d") != nullptr);

  std::string fOrt = std::string(gpuDir) + "/libonnxruntime_providers_cuda.so";
  std::string fCuda = std::string(gpuDir) + "/libcudart.so.12";
  {
    std::ofstream o1(fOrt);
    std::ofstream o2(fCuda);
    o1 << "stub";
    o2 << "stub";
  }
  yw_linux_gpu_status_probe(&panel->stGpu, "sensevoice-small", "cuda", gpuDir);
  t_check("tc-l1-09: GPU probe detects both CUDA shared libs",
          panel->stGpu.bHasOrtCudaSo == 1u && panel->stGpu.bHasCudartSo == 1u);
  (void)unlink(fOrt.c_str());
  (void)unlink(fCuda.c_str());
  (void)rmdir(gpuDir);

  /* TC-L1-12: P2 互传视图模型（保留最新 3 条 + 同 ID 原位更新 + >256 提示） */
  yw_linux_share_model_st share;
  yw_linux_share_model_init(&share);
  for (uint32_t id = 10u; id <= 40u; id += 10u)
  {
    yw_shell_share_xfer_ev_st x{};
    x.u32XferId = id;
    x.u8IsSend = 1u;
    x.u8State = YW_SHARE_XFER_ACTIVE;
    x.u64DoneBytes = id;
    x.u64TotalBytes = 100u;
    yw_linux_share_model_upsert_xfer(&share, &x);
  }
  t_check("tc-l1-12: share model retains newest 3 xfers (20,30,40)",
          share.u32XferCount == 3u && share.astXfers[0].u32XferId == 20u &&
              share.astXfers[1].u32XferId == 30u && share.astXfers[2].u32XferId == 40u);

  yw_shell_share_xfer_ev_st upd30{};
  upd30.u32XferId = 30u;
  upd30.u8IsSend = 1u;
  upd30.u8State = YW_SHARE_XFER_DONE;
  upd30.u64DoneBytes = 100u;
  upd30.u64TotalBytes = 100u;
  yw_linux_share_model_upsert_xfer(&share, &upd30);
  t_check("tc-l1-12: same xferId updates in-place",
          share.u32XferCount == 3u && share.astXfers[1].u32XferId == 30u &&
              share.astXfers[1].u8State == YW_SHARE_XFER_DONE &&
              share.astXfers[1].u64DoneBytes == 100u);

  char hint[128] = {0};
  t_check("tc-l1-12: share_check_send_count >256 -> DM_RANGE & <=256 -> OK",
          yw_linux_share_check_send_count(&share, 257u, hint, sizeof(hint)) == YW_LNX_ERR_RANGE &&
              std::strcmp(hint, YW_LNX_SHARE_MANY_MSG) == 0 &&
              yw_linux_share_check_send_count(&share, 256u, hint, sizeof(hint)) == DM_PLUG_OK);

  yw_linux_panel_fini(panel.get());

  /* 远端 ASR 配置原子读写（拒绝公网 http://，磁盘 0 api_key_enc） */
  char asrPath[128];
  (void)std::snprintf(asrPath, sizeof(asrPath), "/tmp/yw_lnx_asr_%d.json",
                      static_cast<int>(getpid()));
  yw_shell_remote_asr_cfg_st cfgIn;
  yw_shell_remote_asr_cfg_defaults(&cfgIn);
  cfgIn.bEnabled = 1;
  (void)std::snprintf(cfgIn.acEndpointUrl, sizeof(cfgIn.acEndpointUrl),
                      "http://example.com/v1/audio/transcriptions");
  char asrErr[128] = {0};
  t_check("remote-asr: rejects public http:// URL",
          yw_linux_ipc_remote_asr_save_file(asrPath, &cfgIn, asrErr, sizeof(asrErr)) ==
              DM_PLUG_ERR_ARG);

  (void)std::snprintf(cfgIn.acEndpointUrl, sizeof(cfgIn.acEndpointUrl),
                      "https://api.example.com/v1/audio/transcriptions");
  (void)std::snprintf(cfgIn.acModel, sizeof(cfgIn.acModel), "whisper-1");
  (void)std::snprintf(cfgIn.acApiKeyEnc, sizeof(cfgIn.acApiKeyEnc), "dpapi:should-strip");
  yw_shell_remote_asr_cfg_st cfgOut;
  t_check("remote-asr: atomic save strips api_key_enc & roundtrips",
          yw_linux_ipc_remote_asr_save_file(asrPath, &cfgIn, asrErr, sizeof(asrErr)) ==
                  DM_PLUG_OK &&
              yw_linux_ipc_remote_asr_load_file(asrPath, &cfgOut) == DM_PLUG_OK &&
              cfgOut.bEnabled == 1 && std::strcmp(cfgOut.acModel, "whisper-1") == 0 &&
              cfgOut.acApiKeyEnc[0] == '\0');
  (void)unlink(asrPath);
}

/* ==================== 5. TC-L1-10: ~/.config/autostart 原子写/探/删 ==================== */

void test_autostart_desktop()
{
  char cfgDir[128];
  char desktopPath[256];
  (void)std::snprintf(cfgDir, sizeof(cfgDir), "/tmp/yw_lnx_cfg_%d", static_cast<int>(getpid()));
  t_check("tc-l1-10: initially disabled & rejects relative exec",
          yw_linux_autostart_is_enabled(cfgDir) == 0 &&
              yw_linux_autostart_set(cfgDir, 1u, "relative/yiwei_tray") == YW_LNX_AUTOSTART_ERR_ARG);

  const char *absExec = "/home/user/.local/bin/yiwei_tray";
  t_check("tc-l1-10: atomic write creates enabled 0644 desktop file",
          yw_linux_autostart_set(cfgDir, 1u, absExec) == YW_LNX_AUTOSTART_OK &&
              yw_linux_autostart_is_enabled(cfgDir) == 1 &&
              yw_linux_autostart_desktop_path(cfgDir, desktopPath, sizeof(desktopPath)) ==
                  YW_LNX_AUTOSTART_OK);

  struct stat st;
  bool modeOk = (lstat(desktopPath, &st) == 0 && (st.st_mode & 0777u) == 0644u);
  std::ifstream ifs(desktopPath);
  std::string body((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
  t_check("tc-l1-10: desktop file mode 0644 & contains absolute Exec",
          modeOk && body.find("Exec=/home/user/.local/bin/yiwei_tray\n") != std::string::npos);

  t_check("tc-l1-10: disable deletes file & is idempotent",
          yw_linux_autostart_set(cfgDir, 0u, nullptr) == YW_LNX_AUTOSTART_OK &&
              yw_linux_autostart_is_enabled(cfgDir) == 0 &&
              yw_linux_autostart_set(cfgDir, 0u, nullptr) == YW_LNX_AUTOSTART_OK);

  std::string autoDir = std::string(cfgDir) + "/autostart";
  (void)rmdir(autoDir.c_str());
  (void)rmdir(cfgDir);
}

/* ==================== 6. TC-L1-11: yw_linux_ctl 0600 UDS 控制通道 ==================== */

struct CtlTestCtx
{
  yw_linux_ctl_srv_t *srv;
  std::atomic<int> stop{0};
  std::atomic<int> voiceToggles{0};
  std::atomic<int> panels{0};
  std::atomic<int> ctxCalls{0};
  uint32_t lastTermCnt{0};
  char lastTerm0[32]{};
};

void ctl_handler(dm_io void *pvUser, dm_in const yw_linux_ctl_req_st *pstReq, dm_out char *pcReply,
                 dm_in size_t uReplyCap)
{
  auto *c = static_cast<CtlTestCtx *>(pvUser);
  if (pstReq->eCmd == YW_LNX_CTL_CMD_VOICE_TOGGLE)
  {
    c->voiceToggles++;
    (void)std::snprintf(pcReply, uReplyCap, "OK voice");
  }
  else if (pstReq->eCmd == YW_LNX_CTL_CMD_PANEL)
  {
    c->panels++;
    (void)std::snprintf(pcReply, uReplyCap, "OK panel");
  }
  else if (pstReq->eCmd == YW_LNX_CTL_CMD_STATUS)
  {
    (void)std::snprintf(pcReply, uReplyCap, "OK ready");
  }
  else if (pstReq->eCmd == YW_LNX_CTL_CMD_TOGGLE_LANG)
  {
    (void)std::snprintf(pcReply, uReplyCap, "OK lang=2");
  }
  else if (pstReq->eCmd == YW_LNX_CTL_CMD_PANEL_SETTINGS)
  {
    (void)std::snprintf(pcReply, uReplyCap, "OK panel-settings");
  }
  else if (pstReq->eCmd == YW_LNX_CTL_CMD_PANEL_TOOLBOX)
  {
    (void)std::snprintf(pcReply, uReplyCap, "OK panel-toolbox");
  }
  else if (pstReq->eCmd == YW_LNX_CTL_CMD_VOICE_CANCEL)
  {
    (void)std::snprintf(pcReply, uReplyCap, "OK voice-cancel");
  }
  else if (pstReq->eCmd == YW_LNX_CTL_CMD_VOICE_COPY_DONE)
  {
    (void)std::snprintf(pcReply, uReplyCap, "OK voice-copy-done");
  }
  else if (pstReq->eCmd == YW_LNX_CTL_CMD_VOICE_DISMISS)
  {
    (void)std::snprintf(pcReply, uReplyCap, "OK voice-dismiss");
  }
  else if (pstReq->eCmd == YW_LNX_CTL_CMD_RESTART)
  {
    (void)std::snprintf(pcReply, uReplyCap, "OK restart");
  }
  else if (pstReq->eCmd == YW_LNX_CTL_CMD_QUIT)
  {
    (void)std::snprintf(pcReply, uReplyCap, "OK quit");
  }
  else if (pstReq->eCmd == YW_LNX_CTL_CMD_CTX)
  {
    c->ctxCalls++;
    c->lastTermCnt = pstReq->u32TermCount;
    if (pstReq->u32TermCount > 0u)
    {
      (void)std::snprintf(c->lastTerm0, sizeof(c->lastTerm0), "%s", pstReq->aacTerms[0]);
    }
    else
    {
      c->lastTerm0[0] = '\0';
    }
    (void)std::snprintf(pcReply, uReplyCap, "OK ctx");
  }
}

void *ctl_srv_thread(void *arg)
{
  auto *c = static_cast<CtlTestCtx *>(arg);
  while (c->stop.load() == 0)
  {
    struct pollfd pfd = {yw_linux_ctl_srv_fd(c->srv), POLLIN, 0};
    if (poll(&pfd, 1, 10) > 0)
    {
      (void)yw_linux_ctl_srv_poll(c->srv);
    }
  }
  return nullptr;
}

void test_ctl_uds_channel()
{
  char sockPath[104];
  (void)std::snprintf(sockPath, sizeof(sockPath), "/tmp/yw_lnx_ctl_%d.sock",
                      static_cast<int>(getpid()));
  CtlTestCtx ctx{};
  ctx.srv = yw_linux_ctl_srv_create(sockPath, ctl_handler, &ctx);
  struct stat st;
  t_check("tc-l1-11: ctl server creates 0600 UDS",
          ctx.srv != nullptr && yw_linux_ctl_srv_fd(ctx.srv) >= 0 &&
              lstat(sockPath, &st) == 0 && (st.st_mode & 0777u) == 0600u);
  if (ctx.srv == nullptr)
  {
    return;
  }

  pthread_t tid;
  (void)pthread_create(&tid, nullptr, ctl_srv_thread, &ctx);

  char reply[128] = {0};
  uint64_t t0 = yw_linux_mono_ms();
  int r1 = yw_linux_ctl_send_cmd(sockPath, "voice-toggle", reply, sizeof(reply), 200u);
  uint64_t dt = yw_linux_mono_ms() - t0;
  t_check("tc-l1-11: voice-toggle roundtrip < 50ms & reply OK",
          r1 == YW_LNX_CTL_OK && std::strcmp(reply, "OK voice") == 0 && dt < 50u);

  int r2 = yw_linux_ctl_send_cmd(sockPath, "panel", reply, sizeof(reply), 200u);
  t_check("tc-l1-11: panel roundtrip OK",
          r2 == YW_LNX_CTL_OK && std::strcmp(reply, "OK panel") == 0);

  int r3 = yw_linux_ctl_send_cmd(sockPath, "status", reply, sizeof(reply), 200u);
  t_check("tc-l1-11: status roundtrip OK",
          r3 == YW_LNX_CTL_OK && std::strcmp(reply, "OK ready") == 0);

  yw_linux_ctl_status_st stFmt{};
  stFmt.u8Lang = 1u;
  stFmt.bFloatBtn = 1u;
  char fmtBuf[128] = {0};
  t_check("tc-l1-11: parse_cmd_name & format_status support orb-*, capture and YW-102 cmds",
          yw_linux_ctl_parse_cmd_name("orb-del") == YW_LNX_CTL_CMD_ORB_DEL &&
              yw_linux_ctl_parse_cmd_name("orb-del-word") == YW_LNX_CTL_CMD_ORB_DEL_WORD &&
              yw_linux_ctl_parse_cmd_name("orb-undo") == YW_LNX_CTL_CMD_ORB_UNDO &&
              yw_linux_ctl_parse_cmd_name("orb-enter") == YW_LNX_CTL_CMD_ORB_ENTER &&
              yw_linux_ctl_parse_cmd_name("orb-toggle") == YW_LNX_CTL_CMD_ORB_TOGGLE &&
              yw_linux_ctl_parse_cmd_name("orb-hide") == YW_LNX_CTL_CMD_ORB_HIDE &&
              yw_linux_ctl_parse_cmd_name("orb-state") == YW_LNX_CTL_CMD_ORB_STATE &&
              yw_linux_ctl_parse_cmd_name("capture") == YW_LNX_CTL_CMD_CAPTURE &&
              yw_linux_ctl_parse_cmd_name("capture-long") == YW_LNX_CTL_CMD_CAPTURE_LONG &&
              yw_linux_ctl_parse_cmd_name("toggle-lang") == YW_LNX_CTL_CMD_TOGGLE_LANG &&
              yw_linux_ctl_parse_cmd_name("panel-settings") == YW_LNX_CTL_CMD_PANEL_SETTINGS &&
              yw_linux_ctl_parse_cmd_name("panel-toolbox") == YW_LNX_CTL_CMD_PANEL_TOOLBOX &&
              yw_linux_ctl_parse_cmd_name("voice-cancel") == YW_LNX_CTL_CMD_VOICE_CANCEL &&
              yw_linux_ctl_parse_cmd_name("voice-copy-done") == YW_LNX_CTL_CMD_VOICE_COPY_DONE &&
              yw_linux_ctl_parse_cmd_name("voice-dismiss") == YW_LNX_CTL_CMD_VOICE_DISMISS &&
              yw_linux_ctl_parse_cmd_name("restart") == YW_LNX_CTL_CMD_RESTART &&
              yw_linux_ctl_parse_cmd_name("quit") == YW_LNX_CTL_CMD_QUIT &&
              yw_linux_ctl_format_status(&stFmt, fmtBuf, sizeof(fmtBuf)) == YW_LNX_CTL_OK &&
              std::strstr(fmtBuf, "float_btn=1") != nullptr);

  t_check("tc-l1-11: YW-102 8 new UDS cmds roundtrip OK",
          yw_linux_ctl_send_cmd(sockPath, "toggle-lang", reply, sizeof(reply), 200u) ==
                  YW_LNX_CTL_OK &&
              std::strcmp(reply, "OK lang=2") == 0 &&
              yw_linux_ctl_send_cmd(sockPath, "panel-settings", reply, sizeof(reply), 200u) ==
                  YW_LNX_CTL_OK &&
              std::strcmp(reply, "OK panel-settings") == 0 &&
              yw_linux_ctl_send_cmd(sockPath, "panel-toolbox", reply, sizeof(reply), 200u) ==
                  YW_LNX_CTL_OK &&
              std::strcmp(reply, "OK panel-toolbox") == 0 &&
              yw_linux_ctl_send_cmd(sockPath, "voice-cancel", reply, sizeof(reply), 200u) ==
                  YW_LNX_CTL_OK &&
              std::strcmp(reply, "OK voice-cancel") == 0 &&
              yw_linux_ctl_send_cmd(sockPath, "voice-copy-done", reply, sizeof(reply), 200u) ==
                  YW_LNX_CTL_OK &&
              std::strcmp(reply, "OK voice-copy-done") == 0 &&
              yw_linux_ctl_send_cmd(sockPath, "voice-dismiss", reply, sizeof(reply), 200u) ==
                  YW_LNX_CTL_OK &&
              std::strcmp(reply, "OK voice-dismiss") == 0 &&
              yw_linux_ctl_send_cmd(sockPath, "restart", reply, sizeof(reply), 200u) ==
                  YW_LNX_CTL_OK &&
              std::strcmp(reply, "OK restart") == 0 &&
              yw_linux_ctl_send_cmd(sockPath, "quit", reply, sizeof(reply), 200u) ==
                  YW_LNX_CTL_OK &&
              std::strcmp(reply, "OK quit") == 0);

  const char *terms[3] = {"CUDA", "IBus", "Wayland"};
  int r4 = yw_linux_ctl_push_ctx(sockPath, terms, 3u, 200u);
  t_check("tc-l1-11: ctx push 3 terms OK",
          r4 == YW_LNX_CTL_OK && ctx.lastTermCnt == 3u && std::strcmp(ctx.lastTerm0, "CUDA") == 0);

  int r5 = yw_linux_ctl_push_ctx(sockPath, nullptr, 0u, 200u);
  t_check("tc-l1-11: empty ctx clears terms", r5 == YW_LNX_CTL_OK && ctx.lastTermCnt == 0u);

  t_check("tc-l1-11: rejects newline injection",
          yw_linux_ctl_send_cmd(sockPath, "voice-toggle\npanel", reply, sizeof(reply), 200u) ==
              YW_LNX_CTL_ERR_PROTO);

  (void)chmod(sockPath, 0644);
  t_check("tc-l1-11: rejects loose 0644 socket mode",
          yw_linux_ctl_send_cmd(sockPath, "status", reply, sizeof(reply), 200u) ==
              YW_LNX_CTL_ERR_PERM);
  (void)chmod(sockPath, 0600);

  ctx.stop.store(1);
  (void)pthread_join(tid, nullptr);
  yw_linux_ctl_srv_destroy(ctx.srv);
}

/* ==================== 7. GNOME Shell 候选框伴生扩展与安装卸载闭环 ==================== */

std::string read_text_file(const std::filesystem::path &path)
{
  std::ifstream ifs(path);
  if (!ifs.is_open())
  {
    return {};
  }
  return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

std::string to_lower_ascii(std::string s)
{
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

bool run_shell_ok(const std::string &cmd)
{
  int rc = std::system(cmd.c_str());
  return (rc != -1 && WIFEXITED(rc) && WEXITSTATUS(rc) == 0);
}

void test_gnome_candidate_style_extension()
{
  namespace fs = std::filesystem;
#ifdef YW_REPO_ROOT
  const fs::path repoRoot(YW_REPO_ROOT);
#else
  const fs::path repoRoot(".");
#endif
  const fs::path extDir =
      repoRoot / "shell" / "linux" / "gnome-extension" / "yiwei-candidate-style@yiwei.im";
  const fs::path metaPath = extDir / "metadata.json";
  const fs::path jsPath = extDir / "extension.js";
  const fs::path ctlPath = extDir / "ctl.js";
  const fs::path trayPath = extDir / "tray.js";
  const fs::path vbarPath = extDir / "voicebar.js";
  const fs::path orbPath = extDir / "orb.js";
  const fs::path toolboxMenuPath = extDir / "toolboxMenu.js";
  const fs::path cssPath = extDir / "stylesheet.css";

  t_check("gnome-ext: metadata/extension/ctl/tray/voicebar/orb/toolboxMenu/stylesheet exist",
          fs::is_regular_file(metaPath) && fs::is_regular_file(jsPath) &&
              fs::is_regular_file(ctlPath) && fs::is_regular_file(trayPath) &&
              fs::is_regular_file(vbarPath) && fs::is_regular_file(orbPath) &&
              fs::is_regular_file(toolboxMenuPath) && fs::is_regular_file(cssPath));

  const std::string meta = read_text_file(metaPath);
  const std::string js = read_text_file(jsPath);
  const std::string css = read_text_file(cssPath);
  const std::string cssLower = to_lower_ascii(css);

  t_check("gnome-ext: metadata.json valid JSON with uuid and GNOME 50",
          meta.find("\"uuid\": \"yiwei-candidate-style@yiwei.im\"") != std::string::npos &&
              meta.find("\"shell-version\"") != std::string::npos &&
              meta.find("\"50\"") != std::string::npos &&
              run_shell_ok("python3 -m json.tool \"" + metaPath.string() + "\" >/dev/null 2>&1"));

  t_check("gnome-ext: stylesheet.css matches yw_shell_brand.h tokens and scopes light/dark",
          css.find("SPDX-License-Identifier: Apache-2.0") != std::string::npos &&
              css.find(".candidate-popup-boxpointer.yiwei-candidate-popup.yiwei-candidate-light") !=
                  std::string::npos &&
              css.find(".candidate-popup-boxpointer.yiwei-candidate-popup.yiwei-candidate-dark") !=
                  std::string::npos &&
              css.find(YW_SHELL_CSS_PAPER) != std::string::npos &&
              css.find(YW_SHELL_CSS_INK) != std::string::npos &&
              css.find(YW_SHELL_CSS_LIGHT_BORDER) != std::string::npos &&
              css.find(YW_SHELL_CSS_LIGHT_HOVER) != std::string::npos &&
              css.find(YW_SHELL_CSS_LIGHT_MUTED) != std::string::npos &&
              css.find(YW_SHELL_CSS_DARK_BG) != std::string::npos &&
              css.find(YW_SHELL_CSS_DARK_BORDER) != std::string::npos &&
              css.find(YW_SHELL_CSS_DARK_HOVER) != std::string::npos &&
              css.find(YW_SHELL_CSS_DARK_TEXT) != std::string::npos &&
              css.find(YW_SHELL_CSS_DARK_MUTED) != std::string::npos &&
              css.find(YW_SHELL_CSS_REED_GOLD) != std::string::npos &&
              css.find(YW_SHELL_CSS_DARK_ON_GOLD) != std::string::npos);

  t_check("gnome-ext: stylesheet.css has zero #E95420 / -st-accent-color / unsupported St props",
          cssLower.find("#e95420") == std::string::npos &&
              cssLower.find("-st-accent-color") == std::string::npos &&
              cssLower.find("transition:") == std::string::npos &&
              cssLower.find("gap:") == std::string::npos);

  t_check("gnome-ext: extension.js scopes popup classes & cleans up in disable()",
          js.find("SPDX-License-Identifier: Apache-2.0") != std::string::npos &&
              js.find("getInputSourceManager") != std::string::npos &&
              js.find("current-source-changed") != std::string::npos &&
              js.find("getIBusManager") != std::string::npos &&
              js.find("org.gnome.desktop.interface") != std::string::npos &&
              js.find("changed::color-scheme") != std::string::npos &&
              js.find("changed::gtk-theme") != std::string::npos &&
              js.find("prefer-dark") != std::string::npos &&
              js.find("prefer-light") != std::string::npos &&
              js.find("yiwei-candidate-popup") != std::string::npos &&
              js.find("yiwei-candidate-light") != std::string::npos &&
              js.find("yiwei-candidate-dark") != std::string::npos &&
              js.find("disable()") != std::string::npos &&
              js.find("remove_style_class_name") != std::string::npos &&
              js.find("disconnect(") != std::string::npos);

  /* install.sh / uninstall.sh 临时 --prefix 闭环测试 */
  const fs::path tmpRoot =
      fs::path("/tmp") / ("yw_lnx_ext_pkg_" + std::to_string(static_cast<int>(getpid())));
  std::error_code ec;
  fs::remove_all(tmpRoot, ec);
  const fs::path tmpBuild = tmpRoot / "build";
  const fs::path tmpPrefix = tmpRoot / "prefix";
  const fs::path tmpCfg = tmpRoot / "config";
  const fs::path tmpHome = tmpRoot / "home";
  const fs::path tmpCache = tmpRoot / "cache";
  const fs::path tmpData = tmpRoot / "data";
  fs::create_directories(tmpBuild, ec);
  fs::create_directories(tmpPrefix, ec);
  fs::create_directories(tmpCfg, ec);
  fs::create_directories(tmpHome, ec);
  fs::create_directories(tmpCache, ec);
  fs::create_directories(tmpData, ec);

  const char *stubBins[5] = {"yiwei_d", "yiwei_share_d", "yiwei_tray", "yiwei-ctl",
                             "ibus-engine-yiwei"};
  for (const char *binName : stubBins)
  {
    fs::path p = tmpBuild / binName;
    std::ofstream ofs(p);
    ofs << "#!/bin/sh\nexit 0\n";
    ofs.close();
    (void)chmod(p.c_str(), 0755);
  }

  const fs::path installSh = repoRoot / "packaging" / "linux" / "install.sh";
  const fs::path uninstallSh = repoRoot / "packaging" / "linux" / "uninstall.sh";
  const fs::path installedExtDir =
      tmpPrefix / "share" / "gnome-shell" / "extensions" / "yiwei-candidate-style@yiwei.im";

  const std::string envPrefix = "HOME=\"" + tmpHome.string() + "\" XDG_CACHE_HOME=\"" +
                                tmpCache.string() + "\" XDG_DATA_HOME=\"" + tmpData.string() +
                                "\" ";
  const std::string baseInstallCmd =
      envPrefix + "bash \"" + installSh.string() + "\" --build-dir \"" + tmpBuild.string() +
      "\" --prefix \"" + tmpPrefix.string() + "\" --config-dir \"" + tmpCfg.string() +
      "\" --no-autostart --no-gnome-input-source --no-restart";
  const std::string uninstallCmd =
      envPrefix + "bash \"" + uninstallSh.string() + "\" --prefix \"" + tmpPrefix.string() +
      "\" --config-dir \"" + tmpCfg.string() + "\" --keep-gnome-input-source >/dev/null 2>&1";

  bool instOk = run_shell_ok(baseInstallCmd + " >/dev/null 2>&1");
  t_check("gnome-ext: install.sh installs all 9 extension assets under --prefix",
          instOk && fs::is_regular_file(installedExtDir / "metadata.json") &&
              fs::is_regular_file(installedExtDir / "extension.js") &&
              fs::is_regular_file(installedExtDir / "ctl.js") &&
              fs::is_regular_file(installedExtDir / "tray.js") &&
              fs::is_regular_file(installedExtDir / "voicebar.js") &&
              fs::is_regular_file(installedExtDir / "orb.js") &&
              fs::is_regular_file(installedExtDir / "toolboxMenu.js") &&
              fs::is_regular_file(installedExtDir / "stylesheet.css") &&
              fs::is_regular_file(installedExtDir / "yiwei-tray-symbolic.svg"));

  bool uninstOk = run_shell_ok(uninstallCmd);
  t_check("gnome-ext: uninstall.sh removes extension directory cleanly",
          uninstOk && !fs::exists(installedExtDir));

  bool noExtOk = run_shell_ok(baseInstallCmd + " --no-gnome-extension >/dev/null 2>&1");
  t_check("gnome-ext: install.sh --no-gnome-extension skips extension install",
          noExtOk && !fs::exists(installedExtDir));

  (void)run_shell_ok(uninstallCmd);
  fs::remove_all(tmpRoot, ec);
}

} // namespace

int main()
{
  test_theme_and_badge();
  test_ui_model_and_hotkey();
  test_uds_0600_ipc_and_fail_open();
  test_copy_card_drafts_gpu_and_share();
  test_autostart_desktop();
  test_ctl_uds_channel();
  test_gnome_candidate_style_extension();

  std::printf("test_linux_shell: %d passed, %d failed\n", g_iPass, g_iFail);
  return (g_iFail == 0) ? 0 : 1;
}
