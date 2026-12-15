/**
 ******************************************************************************
 * @file    test_w0_proto_smoke.c
 * @brief   W0-B 冻结协议契约、方案 A (dm_plug_static) 16B+TLV 往返与 link_ipc 配置冒烟测试。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include <dm.h>
#include <dm/frame.h>
#include <dm/link.h>
#include <dm/link_ipc.h>
#include <dm/mem.h>
#include <dm/sys_proto.h>
#include <dm/tlv.h>
#include <plug.h>
#include "yw_ipc_proto.h"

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

typedef struct yw_smoke_wire
{
  uint8 au8Buf[512];
  size_t uLen;
  int iReqSeen;
  uint16 u16SeenOp;
  uint32 u32SeenKeycode;
  uint32 u32SeenReqID;
  int iRespSeen;
  int32 i32RespStatus;
  uint8 u8RespHandled;
} yw_smoke_wire_st;

static int yw__smoke_send(dm_in void *pvUser, dm_in const void *pvHead, dm_in size_t uHeadLen,
                          dm_in const void *pvBody, dm_in size_t uBodyLen)
{
  yw_smoke_wire_st *pstWire = (yw_smoke_wire_st *)pvUser;
  if ((NULL == pstWire) || ((uHeadLen + uBodyLen) > sizeof(pstWire->au8Buf)))
  {
    return -1;
  }
  if (uHeadLen > 0u)
  {
    memcpy(pstWire->au8Buf, pvHead, uHeadLen);
  }
  if (uBodyLen > 0u)
  {
    memcpy(pstWire->au8Buf + uHeadLen, pvBody, uBodyLen);
  }
  pstWire->uLen = uHeadLen + uBodyLen;
  return 0;
}

static void yw__smoke_on_req(dm_io void *pvUser, dm_in const dm_plug_in_req_st *pstReq)
{
  yw_smoke_wire_st *pstWire = (yw_smoke_wire_st *)pvUser;
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  uint32 u32Code = 0u;

  pstWire->iReqSeen = 1;
  pstWire->u16SeenOp = pstReq->u16OpID;
  pstWire->u32SeenReqID = pstReq->u32ReqID;
  dm_tlv_rd_init(&stRd, pstReq->pu8Data, pstReq->uLen);
  while (1 == dm_tlv_next(&stRd, &stItem))
  {
    if ((YW_T_KEYCODE == stItem.u16Tag) && dm_tlv_as_u32(&stItem, &u32Code))
    {
      pstWire->u32SeenKeycode = u32Code;
    }
  }
  return;
}

static void yw__smoke_on_resp(dm_io void *pvUser, dm_in int iStatus, dm_in const uint8 *pu8Body,
                              dm_in size_t uBodyLen)
{
  yw_smoke_wire_st *pstWire = (yw_smoke_wire_st *)pvUser;
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  uint8 u8Handled = 0u;

  pstWire->iRespSeen = 1;
  pstWire->i32RespStatus = (int32)iStatus;
  dm_tlv_rd_init(&stRd, pu8Body, uBodyLen);
  while (1 == dm_tlv_next(&stRd, &stItem))
  {
    if ((YW_T_HANDLED == stItem.u16Tag) && dm_tlv_as_u8(&stItem, &u8Handled))
    {
      pstWire->u8RespHandled = u8Handled;
    }
  }
  return;
}

static void yw__test_proto_ranges(void)
{
  /* 45 OpID 避开 DM 系统段 0x00F0..0x00FF，12 TopicID 位于 0x8101..0x8701，103 Tag 与错误段无冲突
   */
  static const uint16 s_au16Ops[] = {
      YW_OP_IME_KEY_EVENT,        YW_OP_IME_MOD_EVENT,      YW_OP_IME_SELECT_CAND,
      YW_OP_IME_FOCUS_CHANGED,    YW_OP_IME_SET_LANG,       YW_OP_IME_SYNC_SNAPSHOT,
      YW_OP_VOICE_START,          YW_OP_VOICE_STOP,         YW_OP_VOICE_CANCEL,
      YW_OP_MODEL_LIST,           YW_OP_MODEL_DOWNLOAD,     YW_OP_MODEL_CANCEL,
      YW_OP_MODEL_DELETE,         YW_OP_MODEL_VERIFY_NOW,   YW_OP_SETTINGS_GET_ALL,
      YW_OP_SETTINGS_UPDATE,      YW_OP_HOTWORD_LIST,       YW_OP_HOTWORD_UPSERT,
      YW_OP_HOTWORD_DELETE,       YW_OP_AUDIO_LIST_DEVICES, YW_OP_UPDATER_GET_STATE,
      YW_OP_UPDATER_CHECK,        YW_OP_UPDATER_DOWNLOAD,   YW_OP_UPDATER_APPLY,
      YW_OP_UPDATER_CANCEL,       YW_OP_P2_WORKER_HELLO,    YW_OP_P2_WORKER_SHUTDOWN,
      YW_OP_P2_GET_STATE,         YW_OP_SHARE_SET_ENABLED,  YW_OP_SHARE_SET_OPT,
      YW_OP_SHARE_GET_SNAPSHOT,   YW_OP_SHARE_JOIN,         YW_OP_SHARE_CONFIRM,
      YW_OP_SHARE_RENEW_CODE,     YW_OP_SHARE_FORGET,       YW_OP_SHARE_PLACE,
      YW_OP_SHARE_SEND_FILES,     YW_OP_SHARE_CANCEL_XFER,  YW_OP_SHARE_CLIP_PUSH,
      YW_OP_CAPTURE_TRIGGER,      YW_OP_CAPTURE_SET_OPT,    YW_OP_CAPTURE_ABORT,
      YW_OP_SYS_SET_CAPS_NODELAY, YW_OP_SYS_SET_AUTOSTART,
  };
  static const uint16 s_au16Topics[12] = {
      YW_TOPIC_IME_LANG_CHANGED, YW_TOPIC_DICT_MODE_CHANGED, YW_TOPIC_VOICE_STATE,
      YW_TOPIC_MODEL_PROGRESS,   YW_TOPIC_MODEL_STATE,       YW_TOPIC_CONFIG_CHANGED,
      YW_TOPIC_HOTWORD_CHANGED,  YW_TOPIC_UPDATER_STATE,     YW_TOPIC_P2_STATE,
      YW_TOPIC_SHARE_EVENT,      YW_TOPIC_SHARE_XFER,        YW_TOPIC_CAPTURE_EVENT,
  };
  static const uint16 s_au16Tags[] = {
      YW_T_SESSION_ID,
      YW_T_STATE_SEQ,
      YW_T_MONO_MS,
      YW_T_ERR_CODE,
      YW_T_ERR_MSG,
      YW_T_CLIENT_OS,
      YW_T_CLIENT_ROLE,
      YW_T_KEYCODE,
      YW_T_MODS,
      YW_T_IS_UP,
      YW_T_MOD_KEY,
      YW_T_MOD_ACTION,
      YW_T_SECURE_FIELD,
      YW_T_LANG,
      YW_T_SHOW_CAPSULE,
      YW_T_HANDLED,
      YW_T_COMMIT_TEXT,
      YW_T_PREEDIT,
      YW_T_CAND_CLEAR,
      YW_T_PAGE_GEN,
      YW_T_FOCUS_IDX,
      YW_T_CAND_IDX,
      YW_T_CAND_TEXT,
      YW_T_CAND_KIND,
      YW_T_DICT_KIND,
      YW_T_IN_MAINT,
      YW_T_VOCAB_APPROX,
      YW_T_FOCUS_GAIN,
      YW_T_UTTER_ID,
      YW_T_TRIGGER_MODE,
      YW_T_VOICE_STATE,
      YW_T_AUDIO_LEVEL,
      YW_T_RAW_TEXT,
      YW_T_FINAL_TEXT,
      YW_T_WARN_CODE,
      YW_T_MODEL_ID,
      YW_T_MODEL_STATE,
      YW_T_DONE_BYTES,
      YW_T_TOTAL_BYTES,
      YW_T_MIRROR_IDX,
      YW_T_CFG_VER,
      YW_T_VOICE_ENABLED,
      YW_T_HOTKEY_BLOB,
      YW_T_IDLE_MIN,
      YW_T_MODEL_DIR,
      YW_T_HOTWORD_VER,
      YW_T_WORD_UTF8,
      YW_T_MANUAL_CNT,
      YW_T_AUTO_CNT,
      YW_T_VOICE_LANG,
      YW_T_VOICE_MIC_DEV,
      YW_T_VOICE_FLOAT_BTN,
      YW_T_AUDIO_DEV_NAME,
      YW_T_AUDIO_DEV_DEFAULT,
      YW_T_UPD_STATE,
      YW_T_UPD_VER,
      YW_T_UPD_NOTES,
      YW_T_UPD_LAST_CHECK,
      YW_T_P2_SLOT,
      YW_T_P2_STATE,
      YW_T_P2_PID,
      YW_T_P2_NONCE,
      YW_T_P2_WARM_SEC,
      YW_T_P2_BOOL_VAL,
      YW_T_P2_OPT_KEY,
      YW_T_SHARE_PEER_ID,
      YW_T_SHARE_PEER_NAME,
      YW_T_SHARE_PEER_OS,
      YW_T_SHARE_IP,
      YW_T_SHARE_PORT,
      YW_T_SHARE_CODE,
      YW_T_SHARE_GRID_X,
      YW_T_SHARE_GRID_Y,
      YW_T_SHARE_EV_KIND,
      YW_T_SHARE_SNAPSHOT_JSON,
      YW_T_SHARE_PROTO_VER,
      YW_T_SHARE_PEER_VER,
      YW_T_SHARE_JOIN_WHY,
      YW_T_SHARE_KM_TRUSTED,
      YW_T_SHARE_XFER_ID,
      YW_T_SHARE_XFER_IS_SEND,
      YW_T_SHARE_XFER_STATE,
      YW_T_SHARE_XFER_TITLE,
      YW_T_SHARE_XFER_COUNT,
      YW_T_SHARE_PATH,
      YW_T_P2_MANIFEST_PATH,
      YW_T_SHARE_CLIP_KIND,
      YW_T_SHARE_CLIP_BACK,
      YW_T_SHARE_CLIP_NO,
      YW_T_SHARE_CLIP_TEXT,
      YW_T_CAP_MODE,
      YW_T_CAP_EV_KIND,
      YW_T_CAP_HOTKEY_STR,
      YW_T_CAP_PIN_CNT,
  };
  size_t uI = 0u;
  size_t uJ = 0u;

  YW_CHECK((1u == YW_IPC_PROTO_VER_MAJOR) && (2u == YW_IPC_PROTO_VER_MINOR) &&
           (0u == YW_IPC_PROTO_VER_PATCH));
  YW_CHECK(3 == YW_CLIENT_ROLE_SHARE_DAEMON);
  YW_CHECK(4 == YW_CLIENT_ROLE_CAPTURE_WORKER);
  YW_CHECK(0x7Fu == (YW_P2_CFG_FLAG_SHARE_ENABLED | YW_P2_CFG_FLAG_SHARE_KM |
                     YW_P2_CFG_FLAG_SHARE_TAKE_BACK | YW_P2_CFG_FLAG_SHARE_EDGE_GUARD |
                     YW_P2_CFG_FLAG_CAP_ENABLED | YW_P2_CFG_FLAG_SYS_CAPS_NODELAY |
                     YW_P2_CFG_FLAG_SYS_AUTOSTART));
  for (uI = 0u; uI < ARRAY_SIZE(s_au16Ops); uI++)
  {
    YW_CHECK((s_au16Ops[uI] >= 0x0101u) && (s_au16Ops[uI] <= 0x0712u));
    YW_CHECK((s_au16Ops[uI] < 0x00F0u) || (s_au16Ops[uI] > 0x00FFu));
    for (uJ = uI + 1u; uJ < ARRAY_SIZE(s_au16Ops); uJ++)
    {
      YW_CHECK(s_au16Ops[uI] != s_au16Ops[uJ]);
    }
  }
  for (uI = 0u; uI < ARRAY_SIZE(s_au16Topics); uI++)
  {
    YW_CHECK((s_au16Topics[uI] >= 0x8101u) && (s_au16Topics[uI] <= 0x8701u));
    for (uJ = uI + 1u; uJ < ARRAY_SIZE(s_au16Topics); uJ++)
    {
      YW_CHECK(s_au16Topics[uI] != s_au16Topics[uJ]);
    }
  }
  for (uI = 0u; uI < ARRAY_SIZE(s_au16Tags); uI++)
  {
    YW_CHECK(s_au16Tags[uI] > 0u);
    for (uJ = uI + 1u; uJ < ARRAY_SIZE(s_au16Tags); uJ++)
    {
      YW_CHECK(s_au16Tags[uI] != s_au16Tags[uJ]);
    }
  }
  YW_CHECK(0 == YW_ERR_OK);
  YW_CHECK(YW_ERR_MAINT == -200001);
  YW_CHECK(YW_ERR_UPD_DOWNGRADE == -200041);
  YW_CHECK(YW_ERR_P2_SPAWN_FAIL == -200050);
  YW_CHECK(YW_ERR_P2_CRASH_LIMIT == -200052);
  YW_CHECK(YW_ERR_CAPTURE_BUSY == -200066);
  YW_CHECK(YW_ERR_MAINT < DM_PLUG_ERRNO_BASE);
  YW_CHECK(YW_ERR_MAINT < DM_ERRNO_BASE);
  return;
}

static void yw__test_plug_plan_a_roundtrip(void)
{
  yw_smoke_wire_st stCliWire;
  yw_smoke_wire_st stSrvWire;
  dm_plug_transport_st stCliTr;
  dm_plug_transport_st stSrvTr;
  dm_plug_t *pstCli = NULL;
  dm_plug_t *pstSrv = NULL;
  uint8 au8ReqBody[64];
  uint8 au8RespBody[32];
  dm_tlv_wr_st stWr;
  dm_plug_req_opt_st stReq;
  uint32 u32ReqID = 0u;

  memset(&stCliWire, 0, sizeof(stCliWire));
  memset(&stSrvWire, 0, sizeof(stSrvWire));
  memset(&stCliTr, 0, sizeof(stCliTr));
  memset(&stSrvTr, 0, sizeof(stSrvTr));

  stCliTr.pfSend = yw__smoke_send;
  stCliTr.pvUserdata = &stCliWire;
  stSrvTr.pfSend = yw__smoke_send;
  stSrvTr.pfOnReq = yw__smoke_on_req;
  stSrvTr.pvUserdata = &stSrvWire;

  pstCli = dm_plug_create(&stCliTr);
  pstSrv = dm_plug_create(&stSrvTr);
  YW_CHECK((NULL != pstCli) && (NULL != pstSrv));
  if ((NULL == pstCli) || (NULL == pstSrv))
  {
    dm_plug_destroy(pstCli);
    dm_plug_destroy(pstSrv);
    return;
  }
  YW_CHECK(DM_PLUG_OK == dm_plug_on_connected(pstCli));
  YW_CHECK(DM_PLUG_OK == dm_plug_on_connected(pstSrv));

  dm_tlv_wr_init(&stWr, au8ReqBody, sizeof(au8ReqBody));
  YW_CHECK(0 == dm_tlv_put_u32(&stWr, YW_T_KEYCODE, 0x0041u));
  memset(&stReq, 0, sizeof(stReq));
  stReq.u16OpID = YW_OP_IME_KEY_EVENT;
  stReq.pvBody = au8ReqBody;
  stReq.uBodyLen = dm_tlv_wr_len(&stWr);
  stReq.u32TimeoutMs = YW_IPC_FAIL_OPEN_TIMEOUT_MS;
  stReq.pfOnResp = yw__smoke_on_resp;
  stReq.pvUserdata = &stCliWire;

  YW_CHECK(DM_PLUG_OK == dm_plug_request(pstCli, &stReq, &u32ReqID));
  YW_CHECK((u32ReqID > 0u) && (stCliWire.uLen > DM_FRAME_HEAD));

  YW_CHECK(stCliWire.uLen == dm_plug_on_bytes(pstSrv, stCliWire.au8Buf, stCliWire.uLen));
  YW_CHECK((1 == stSrvWire.iReqSeen) && (YW_OP_IME_KEY_EVENT == stSrvWire.u16SeenOp) &&
           (0x0041u == stSrvWire.u32SeenKeycode) && (u32ReqID == stSrvWire.u32SeenReqID));

  dm_tlv_wr_init(&stWr, au8RespBody, sizeof(au8RespBody));
  YW_CHECK(0 == dm_tlv_put_u8(&stWr, YW_T_HANDLED, 1u));
  YW_CHECK(DM_PLUG_OK == dm_plug_response(pstSrv, stSrvWire.u32SeenReqID, YW_ERR_OK, au8RespBody,
                                          dm_tlv_wr_len(&stWr)));
  YW_CHECK(stSrvWire.uLen == dm_plug_on_bytes(pstCli, stSrvWire.au8Buf, stSrvWire.uLen));
  YW_CHECK((1 == stCliWire.iRespSeen) && (YW_ERR_OK == stCliWire.i32RespStatus) &&
           (1u == stCliWire.u8RespHandled));

  dm_plug_destroy(pstCli);
  dm_plug_destroy(pstSrv);
  return;
}

static void yw__test_dm_link_ipc_config(void)
{
  dm_link_ipc_opts_st stOpts;
  dm_link_ipc_opts_st stGot;

  YW_CHECK(DM_SUCCESS == dm_link_init());

  memset(&stOpts, 0, sizeof(stOpts));
  stOpts.eAcl = DM_IPC_ACL_OWNER_ONLY;
  stOpts.u32UnixMode = 0600u;
  stOpts.bRejectRemote = 1u;
  YW_CHECK(DM_SUCCESS == dm_link_ipc_config_set(&stOpts));
  YW_CHECK(DM_SUCCESS == dm_link_ipc_config_get(&stGot));
  YW_CHECK((DM_IPC_ACL_OWNER_ONLY == stGot.eAcl) && (0600u == stGot.u32UnixMode) &&
           (1u == stGot.bRejectRemote));

  memset(&stOpts, 0, sizeof(stOpts));
  stOpts.eAcl = DM_IPC_ACL_APPCONTAINER;
  stOpts.u32UnixMode = 0u;
  stOpts.bRejectRemote = 1u;
  YW_CHECK(DM_SUCCESS == dm_link_ipc_config_set(&stOpts));
  YW_CHECK(DM_SUCCESS == dm_link_ipc_config_get(&stGot));
  YW_CHECK((DM_IPC_ACL_APPCONTAINER == stGot.eAcl) && (0600u == stGot.u32UnixMode) &&
           (1u == stGot.bRejectRemote));

  dm_link_fini();
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  return;
}

int main(void)
{
  static const int s_aiTags[] = {
      DM_MEM_TAG_LINK_CALLBACK, DM_MEM_TAG_LINK_CONN, DM_MEM_TAG_LINK_SESSION,
      DM_MEM_TAG_LINK_FRAME,    DM_MEM_TAG_LINK_TX,   DM_MEM_TAG_LINK_RX,
  };
  size_t uI = 0u;
  uint64 u64Live = 0u;

  dm_mem_tag_init();
  yw__test_proto_ranges();
  yw__test_plug_plan_a_roundtrip();
  yw__test_dm_link_ipc_config();

  for (uI = 0u; uI < ARRAY_SIZE(s_aiTags); uI++)
  {
    dm_mem_tag_stat_st stStat;
    memset(&stStat, 0, sizeof(stStat));
    dm_mem_tag_stat(s_aiTags[uI], &stStat);
    u64Live += stStat.u64LiveBlocks;
  }
  YW_CHECK(0u == u64Live);
  YW_CHECK(0u == dm_mem_bad_free_count());
  dm_mem_trim();

  (void)fprintf(stderr, "==== w0 proto smoke: %d passed, %d failed ====\n", g_iPass, g_iFail);
  return (g_iFail > 0) ? 1 : 0;
}
