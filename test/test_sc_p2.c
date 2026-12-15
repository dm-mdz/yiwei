/**
 ******************************************************************************
 * @file    test_sc_p2.c
 * @brief   P2 场景代理鉴权与守护进程排空顺序端到端测试（覆盖 TC-P2-007 与 TC-P2-008）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "daemon.h"
#include "plat/yw_plat_proc.h"
#include "proto/yw_ipc_proto.h"
#include "scenario/yw_sc_p2.h"
#include "service/yw_cfg.h"
#include "service/yw_p2_sup.h"
#include <dm.h>
#include <dm/fs_util.h>
#include <dm/link.h>
#include <dm/mem.h>
#include <dm/sys_proto.h>
#include <dm/tlv.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <process.h>
#include <windows.h>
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
      (void)fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);                        \
    }                                                                                              \
  } while (0)

static int64 yw__self_pid(void)
{
#if defined(_WIN32)
  return (int64)GetCurrentProcessId();
#else
  return (int64)getpid();
#endif
}

static bool_t yw__pid_alive(dm_in int64 i64Pid)
{
  if (i64Pid <= 0)
  {
    return DM_FALSE;
  }
#if defined(_WIN32)
  {
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)i64Pid);
    DWORD dwCode = 0u;
    bool_t bAlive = DM_FALSE;
    if (NULL != hProc)
    {
      if (GetExitCodeProcess(hProc, &dwCode) && (STILL_ACTIVE == dwCode))
      {
        bAlive = DM_TRUE;
      }
      CloseHandle(hProc);
    }
    return bAlive;
  }
#else
  return (0 == kill((pid_t)i64Pid, 0)) ? DM_TRUE : DM_FALSE;
#endif
}

static void yw__write_marker(dm_in const char *pcPath, dm_in const char *pcText)
{
  FILE *pstFp = NULL;

  if ((NULL == pcPath) || ('\0' == pcPath[0]) || (NULL == pcText))
  {
    return;
  }
  pstFp = fopen(pcPath, "wb");
  if (NULL != pstFp)
  {
    (void)fwrite(pcText, 1u, strlen(pcText), pstFp);
    (void)fflush(pstFp);
    (void)fclose(pstFp);
  }
  return;
}

static void yw__make_tmp_dir(dm_in const char *pcSuffix, dm_out char *pcOut, dm_in size_t uCap)
{
  char acTmp[256] = {0};
  size_t uLen = sizeof(acTmp);

  YW_CHECK(0 == dm_os_tmpdir(acTmp, &uLen));
  (void)snprintf(pcOut, uCap, "%s/yiwei_scp2_%s_%lld", acTmp, pcSuffix, (long long)yw__self_pid());
  (void)dm_fs_rm_rf(pcOut);
  YW_CHECK(DM_OK == dm_fs_mkdir_p(pcOut, 0700));
  return;
}

static void yw__make_ipc_path(dm_in const char *pcDir, dm_in const char *pcTag, dm_out char *pcOut,
                              dm_in size_t uCap)
{
#if defined(_WIN32)
  (void)pcDir;
  (void)snprintf(pcOut, uCap, "\\\\.\\pipe\\yiwei_scp2_%s_%lld", pcTag, (long long)yw__self_pid());
#else
  (void)snprintf(pcOut, uCap, "%s/%s.sock", pcDir, pcTag);
#endif
  return;
}

/* ============================ 角色 1：Mock Worker 子进程 ============================ */

typedef struct yw_mw_ctx
{
  uint32 u32Slot;
  const char *pcMode;
  const char *pcMarker;
  bool_t bBadHelloFirst;
  bool_t bHelloOk;
  uint8 au8Nonce[YW_P2_NONCE_LEN];
  dm_conn_id_t u64ConnID;
  dm_timer_st stGraceTimer;
  dm_timer_st stGuardTimer;
  dm_conn_id_t u64ShutConn;
  uint32 u32ShutReq;
  uint32 u32RenewSeen;
} yw_mw_ctx_st;

static yw_mw_ctx_st g_stMw;

static void yw__mw_on_guard_timer(dm_timer_st *pstTimer)
{
  (void)pstTimer;
  _exit(99);
}

static void yw__mw_on_grace_timer(dm_timer_st *pstTimer)
{
  (void)pstTimer;
  (void)dm_link_response(g_stMw.u64ShutConn, g_stMw.u32ShutReq, DM_OK, NULL, 0u);
  dm_sleep(20u);
  _exit(0);
}

static int yw__mw_on_get_snapshot(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  uint8 au8Buf[512];
  dm_tlv_wr_st stWr;

  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_str(&stWr, YW_T_SHARE_IP, "192.168.1.9");
  (void)dm_tlv_put_u16(&stWr, YW_T_SHARE_PORT, 47800u);
  (void)dm_tlv_put_str(&stWr, YW_T_SHARE_CODE, "K7M4-P2XQ");
  (void)dm_tlv_put_str(&stWr, YW_T_SHARE_SNAPSHOT_JSON, "{\"peers\":1}");
  (void)dm_tlv_put_u8(&stWr, YW_T_SHARE_KM_TRUSTED, 1u);
  (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_OK, au8Buf,
                         (uint32)dm_tlv_wr_len(&stWr));
  return DM_SUCCESS;
}

static int yw__mw_on_send_files(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  uint8 au8Buf[64];
  dm_tlv_wr_st stWr;

  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u32(&stWr, YW_T_SHARE_XFER_ID, 77u);
  (void)dm_tlv_put_u32(&stWr, YW_T_SHARE_XFER_COUNT, 2u);
  (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_OK, au8Buf,
                         (uint32)dm_tlv_wr_len(&stWr));
  return DM_SUCCESS;
}

static int yw__mw_on_renew_code(dm_io void *pvArg)
{
  (void)pvArg;
  /* 收到 3 条并发在途请求后直接断连退出，验证服务端立即失败全部在途请求为 SHARE_NOT_RUNNING */
  g_stMw.u32RenewSeen++;
  if (g_stMw.u32RenewSeen >= 3u)
  {
    _exit(0);
  }
  return DM_SUCCESS;
}

static int yw__mw_on_cap_trigger(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  uint8 au8Buf[64];
  dm_tlv_wr_st stWr;

  /* P1-1 线协议硬核验：HELLO 响应必须严格先于业务请求到达 Worker */
  if (DM_FALSE == g_stMw.bHelloOk)
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_LINK_ERR_STATE, NULL, 0u);
    return DM_SUCCESS;
  }
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u8(&stWr, YW_T_P2_STATE, (uint8)YW_P2_STATE_READY);
  (void)dm_tlv_put_u16(&stWr, YW_T_CAP_PIN_CNT, 2u);
  (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_OK, au8Buf,
                         (uint32)dm_tlv_wr_len(&stWr));
  return DM_SUCCESS;
}

static int yw__mw_on_place_hold(dm_io void *pvArg)
{
  /* 故意挂起不回包，用于 64 槽满载压测 */
  (void)pvArg;
  return DM_SUCCESS;
}

static int yw__mw_on_set_opt(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  if ((0u == g_stMw.u32Slot) && (0 == strcmp(g_stMw.pcMode, "normal")) &&
      (NULL != g_stMw.pcMarker) && (NULL != pstMsg->pu8Data))
  {
    dm_tlv_rd_st stRd;
    dm_tlv_item_st stIt;
    uint8 u8Key = 0u;
    uint8 u8Val = 0u;
    static uint32 s_u32SyncMask = 0u;

    dm_tlv_rd_init(&stRd, pstMsg->pu8Data, pstMsg->u32Len);
    while (1 == dm_tlv_next(&stRd, &stIt))
    {
      if ((YW_T_P2_OPT_KEY == stIt.u16Tag) && (1u == stIt.u32Len))
      {
        u8Key = stIt.pu8Val[0];
      }
      else if ((YW_T_P2_BOOL_VAL == stIt.u16Tag) && (1u == stIt.u32Len))
      {
        u8Val = stIt.pu8Val[0];
      }
    }
    if ((uint8)YW_P2_OPT_SHARE_TAKE_BACK == u8Key)
    {
      s_u32SyncMask |= 1u;
    }
    else if ((uint8)YW_P2_OPT_SHARE_EDGE_GUARD == u8Key)
    {
      s_u32SyncMask |= 2u;
    }
    else if (((uint8)YW_P2_OPT_SHARE_KM == u8Key) && (3u == (s_u32SyncMask & 3u)))
    {
      char acTag[32];
      s_u32SyncMask |= 4u;
      (void)snprintf(acTag, sizeof(acTag), "SYNC_TB_EG_KM=%u", (unsigned int)u8Val);
      yw__write_marker(g_stMw.pcMarker, acTag);
    }
  }
  (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_OK, NULL, 0u);
  return DM_SUCCESS;
}

static int yw__mw_on_shutdown(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;

  if (0 == strcmp(g_stMw.pcMode, "graceful"))
  {
    yw__write_marker(g_stMw.pcMarker, "GOT_SHUTDOWN");
    g_stMw.u64ShutConn = pstMsg->u64ConnID;
    g_stMw.u32ShutReq = pstMsg->u32Seq;
    (void)dm_timer_start(&g_stMw.stGraceTimer, yw__mw_on_grace_timer, 120u, 0u);
    return DM_SUCCESS;
  }
  if (0 == strcmp(g_stMw.pcMode, "stubborn"))
  {
    yw__write_marker(g_stMw.pcMarker, "GOT_SHUTDOWN_STUBBORN");
    /* 故意忽略不退，等待 yw_p2_sup 停机超时强杀 */
    return DM_SUCCESS;
  }
  if (0 == strcmp(g_stMw.pcMode, "full64"))
  {
    yw__write_marker(g_stMw.pcMarker, "GOT_SHUTDOWN_FULL");
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_OK, NULL, 0u);
    dm_sleep(20u);
    _exit(0);
  }
  (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_OK, NULL, 0u);
  _exit(0);
}

static void yw__mw_send_hello(dm_in bool_t bCorrupt);

static void yw__mw_on_hello_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  bool_t bWasCorrupt = (NULL != pvUser) ? DM_TRUE : DM_FALSE;

  if (DM_TRUE == bWasCorrupt)
  {
    if (DM_PERM != pstResp->i32Status)
    {
      _exit(11);
    }
    yw__mw_send_hello(DM_FALSE);
    return;
  }
  if (DM_OK != pstResp->i32Status)
  {
    _exit(12);
  }
  g_stMw.bHelloOk = DM_TRUE;
  if (0 == strcmp(g_stMw.pcMode, "normal"))
  {
    uint8 au8Buf[128];
    dm_tlv_wr_st stWr;

    if (0u == g_stMw.u32Slot)
    {
      dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
      (void)dm_tlv_put_u8(&stWr, YW_T_SHARE_EV_KIND, (uint8)YW_SHARE_EV_ASK);
      (void)dm_tlv_put_str(&stWr, YW_T_SHARE_PEER_NAME, "PeerMac");
      (void)dm_link_notify(g_stMw.u64ConnID, YW_TOPIC_SHARE_EVENT, au8Buf,
                           (uint32)dm_tlv_wr_len(&stWr));

      dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
      (void)dm_tlv_put_u32(&stWr, YW_T_SHARE_XFER_ID, 77u);
      (void)dm_tlv_put_u8(&stWr, YW_T_SHARE_XFER_STATE, (uint8)YW_SHARE_XFER_ACTIVE);
      (void)dm_link_notify(g_stMw.u64ConnID, YW_TOPIC_SHARE_XFER, au8Buf,
                           (uint32)dm_tlv_wr_len(&stWr));
    }
    else
    {
      dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
      (void)dm_tlv_put_u8(&stWr, YW_T_CAP_EV_KIND, (uint8)YW_CAP_EV_PIN_COUNT);
      (void)dm_tlv_put_u16(&stWr, YW_T_CAP_PIN_CNT, 2u);
      (void)dm_tlv_put_u16(&stWr, YW_T_P2_WARM_SEC, 55u);
      (void)dm_link_notify(g_stMw.u64ConnID, YW_TOPIC_CAPTURE_EVENT, au8Buf,
                           (uint32)dm_tlv_wr_len(&stWr));
    }
  }
  return;
}

static void yw__mw_send_hello(dm_in bool_t bCorrupt)
{
  uint8 au8Nonce[YW_P2_NONCE_LEN];
  uint8 au8Buf[128];
  dm_tlv_wr_st stWr;
  dm_link_req_opt_st stOpt;
  uint8 u8Role = (0u == g_stMw.u32Slot) ? (uint8)YW_CLIENT_ROLE_SHARE_DAEMON
                                        : (uint8)YW_CLIENT_ROLE_CAPTURE_WORKER;

  memcpy(au8Nonce, g_stMw.au8Nonce, YW_P2_NONCE_LEN);
  if (DM_TRUE == bCorrupt)
  {
    au8Nonce[0] ^= 0xFFu;
  }
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u8(&stWr, YW_T_P2_SLOT, (uint8)g_stMw.u32Slot);
  (void)dm_tlv_put_i64(&stWr, YW_T_P2_PID, yw__self_pid());
  (void)dm_tlv_put_bytes(&stWr, YW_T_P2_NONCE, au8Nonce, YW_P2_NONCE_LEN);
  (void)dm_tlv_put_u8(&stWr, YW_T_CLIENT_ROLE, u8Role);

  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.u64ConnID = g_stMw.u64ConnID;
  stOpt.u16OpID = YW_OP_P2_WORKER_HELLO;
  stOpt.pvData = au8Buf;
  stOpt.u32Len = (uint32)dm_tlv_wr_len(&stWr);
  stOpt.pfOnResp = yw__mw_on_hello_resp;
  stOpt.pvUser = (DM_TRUE == bCorrupt) ? (void *)&g_stMw : NULL;
  (void)dm_link_request(&stOpt);
  return;
}

static void yw__mw_on_conn(dm_in dm_link_conn_ev_et eEv, dm_in dm_conn_id_t u64ConnID,
                           dm_in int iErr, dm_io void *pvUser)
{
  (void)iErr;
  (void)pvUser;
  if (DM_LINK_EV_OPEN == eEv)
  {
    g_stMw.u64ConnID = u64ConnID;
    yw__mw_send_hello(g_stMw.bBadHelloFirst);
  }
  else if (DM_LINK_EV_OPEN_FAIL == eEv)
  {
    _exit(10);
  }
  return;
}

static int yw__run_mock_worker(int argc, char **argv)
{
  const char *pcIpc = NULL;
  int iI = 0;

  memset(&g_stMw, 0, sizeof(g_stMw));
  g_stMw.pcMode = "normal";
  for (iI = 1; iI < argc; iI++)
  {
    if ((0 == strcmp(argv[iI], "--ipc")) && ((iI + 1) < argc))
    {
      pcIpc = argv[++iI];
    }
    else if ((0 == strcmp(argv[iI], "--slot")) && ((iI + 1) < argc))
    {
      g_stMw.u32Slot = (uint32)strtoul(argv[++iI], NULL, 10);
    }
    else if ((0 == strcmp(argv[iI], "--mode")) && ((iI + 1) < argc))
    {
      g_stMw.pcMode = argv[++iI];
    }
    else if ((0 == strcmp(argv[iI], "--marker")) && ((iI + 1) < argc))
    {
      g_stMw.pcMarker = argv[++iI];
    }
    else if (0 == strcmp(argv[iI], "--bad-hello-first"))
    {
      g_stMw.bBadHelloFirst = DM_TRUE;
    }
  }
  if ((NULL == pcIpc) ||
      (DM_SUCCESS != yw_plat_proc_worker_read_nonce_and_arm_watchdog(g_stMw.au8Nonce)))
  {
    return 2;
  }

  dm_mem_tag_init();
  (void)dm_link_init();
  (void)dm_timer_init(dm_default_loop(), &g_stMw.stGraceTimer);
  (void)dm_timer_init(dm_default_loop(), &g_stMw.stGuardTimer);
  (void)dm_timer_start(&g_stMw.stGuardTimer, yw__mw_on_guard_timer, 15000u, 0u);

  (void)dm_link_request_register(YW_OP_SHARE_GET_SNAPSHOT, yw__mw_on_get_snapshot, NULL, NULL);
  (void)dm_link_request_register(YW_OP_SHARE_SEND_FILES, yw__mw_on_send_files, NULL, NULL);
  (void)dm_link_request_register(YW_OP_SHARE_RENEW_CODE, yw__mw_on_renew_code, NULL, NULL);
  (void)dm_link_request_register(YW_OP_SHARE_PLACE, yw__mw_on_place_hold, NULL, NULL);
  (void)dm_link_request_register(YW_OP_SHARE_SET_OPT, yw__mw_on_set_opt, NULL, NULL);
  (void)dm_link_request_register(YW_OP_CAPTURE_TRIGGER, yw__mw_on_cap_trigger, NULL, NULL);
  (void)dm_link_request_register(YW_OP_CAPTURE_SET_OPT, yw__mw_on_set_opt, NULL, NULL);
  (void)dm_link_request_register(YW_OP_P2_WORKER_SHUTDOWN, yw__mw_on_shutdown, NULL, NULL);

  dm_link_conn_cb_set(yw__mw_on_conn, NULL);
  (void)dm_link_dial(DM_LINK_PROTO_IPC, pcIpc, 0u, NULL);
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  return 0;
}

/* ============================ 角色 2：Mock Panel 子进程 ============================ */

typedef struct yw_mp_ctx
{
  dm_conn_id_t u64ConnID;
  dm_timer_st stStepTimer;
  dm_timer_st stGuardTimer;
  const char *pcIpc;
  const char *pcRunDir;
  uint32 u32DialRetries;
  uint32 u32ShareEvCnt;
  uint32 u32ShareXferCnt;
  uint32 u32CapEvCnt;
  uint32 u32P2StateCnt;
  bool_t bShareReadySeen;
  uint32 u32DropFailCnt;
  uint32 u32DropTotalCnt;
} yw_mp_ctx_st;

static yw_mp_ctx_st g_stMp;

static void yw__mp_finish(dm_in int iCode)
{
  (void)fprintf(stderr, "[mock_panel] passed=%d failed=%d\n", g_iPass, g_iFail);
  _exit((0 != iCode) ? iCode : ((g_iFail > 0) ? 1 : 0));
}

static void yw__mp_on_guard_timer(dm_timer_st *pstTimer)
{
  (void)pstTimer;
  (void)fprintf(stderr, "[mock_panel] TIMEOUT waiting for step\n");
  _exit(2);
}

static int yw__mp_on_notify(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;

  if (YW_TOPIC_SHARE_EVENT == pstMsg->u16ID)
  {
    g_stMp.u32ShareEvCnt++;
  }
  else if (YW_TOPIC_SHARE_XFER == pstMsg->u16ID)
  {
    g_stMp.u32ShareXferCnt++;
  }
  else if (YW_TOPIC_CAPTURE_EVENT == pstMsg->u16ID)
  {
    g_stMp.u32CapEvCnt++;
  }
  else if (YW_TOPIC_P2_STATE == pstMsg->u16ID)
  {
    dm_tlv_rd_st stRd;
    dm_tlv_item_st stItem;
    uint8 u8Slot = 99u;
    uint8 u8State = 99u;
    g_stMp.u32P2StateCnt++;
    dm_tlv_rd_init(&stRd, pstMsg->pu8Data, (size_t)pstMsg->u32Len);
    while (1 == dm_tlv_next(&stRd, &stItem))
    {
      if (YW_T_P2_SLOT == stItem.u16Tag)
      {
        (void)dm_tlv_as_u8(&stItem, &u8Slot);
      }
      else if (YW_T_P2_STATE == stItem.u16Tag)
      {
        (void)dm_tlv_as_u8(&stItem, &u8State);
      }
    }
    if (((uint8)YW_P2_SLOT_SHARE == u8Slot) && ((uint8)YW_P2_STATE_READY == u8State))
    {
      g_stMp.bShareReadySeen = DM_TRUE;
    }
  }
  return DM_SUCCESS;
}

static void yw__mp_req(dm_in uint16 u16OpID, dm_in const void *pvData, dm_in uint32 u32Len,
                       dm_in dm_link_resp_cb pfCb)
{
  dm_link_req_opt_st stOpt;
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.u64ConnID = g_stMp.u64ConnID;
  stOpt.u16OpID = u16OpID;
  stOpt.pvData = pvData;
  stOpt.u32Len = u32Len;
  stOpt.pfOnResp = pfCb;
  YW_CHECK(DM_SUCCESS == dm_link_request(&stOpt));
  return;
}

/* Step 10: 并发 3 条代理请求在 Worker 断连后全部返回 YW_ERR_SHARE_NOT_RUNNING */
static void yw__mp_on_drop_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  (void)pvUser;
  g_stMp.u32DropTotalCnt++;
  if (YW_ERR_SHARE_NOT_RUNNING == pstResp->i32Status)
  {
    g_stMp.u32DropFailCnt++;
  }
  if (g_stMp.u32DropTotalCnt >= 3u)
  {
    YW_CHECK(3u == g_stMp.u32DropFailCnt);
    yw__mp_finish(0);
  }
  return;
}

/* Step 9d: AUTOSTART 响应 -> 发起 Step 10 并发断连压测 */
static void yw__mp_on_autostart_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  uint32 u32I = 0u;
  (void)pvUser;
  YW_CHECK(DM_OK == pstResp->i32Status);
  for (u32I = 0u; u32I < 3u; u32I++)
  {
    yw__mp_req(YW_OP_SHARE_RENEW_CODE, NULL, 0u, yw__mp_on_drop_resp);
  }
  return;
}

/* Step 9c: CAPS_NODELAY -> AUTOSTART */
static void yw__mp_on_caps_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  uint8 au8Buf[16];
  dm_tlv_wr_st stWr;
  (void)pvUser;
  YW_CHECK(DM_OK == pstResp->i32Status);
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u8(&stWr, YW_T_P2_BOOL_VAL, 1u);
  yw__mp_req(YW_OP_SYS_SET_AUTOSTART, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             yw__mp_on_autostart_resp);
  return;
}

/* Step 9b-4: 清空 cap_save_dir 为空串 -> CAPS_NODELAY */
static void yw__mp_on_cap_dir_clear_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  uint8 au8Buf[16];
  dm_tlv_wr_st stWr;
  (void)pvUser;
  YW_CHECK(DM_OK == pstResp->i32Status);
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u8(&stWr, YW_T_P2_BOOL_VAL, 1u);
  yw__mp_req(YW_OP_SYS_SET_CAPS_NODELAY, au8Buf, (uint32)dm_tlv_wr_len(&stWr), yw__mp_on_caps_resp);
  return;
}

/* Step 9b-3: 设置非空 cap_save_dir -> 清空为空串 */
static void yw__mp_on_cap_dir_set_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  uint8 au8Buf[64];
  dm_tlv_wr_st stWr;
  (void)pvUser;
  YW_CHECK(DM_OK == pstResp->i32Status);
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u8(&stWr, YW_T_P2_OPT_KEY, (uint8)YW_P2_OPT_CAP_DIR);
  (void)dm_tlv_put_str(&stWr, YW_T_SHARE_PATH, "");
  yw__mp_req(YW_OP_CAPTURE_SET_OPT, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             yw__mp_on_cap_dir_clear_resp);
  return;
}

/* Step 9b-2: 清空 share_recv_dir 为空串 -> 设置 cap_save_dir */
static void yw__mp_on_recv_dir_clear_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  uint8 au8Buf[96];
  dm_tlv_wr_st stWr;
  (void)pvUser;
  YW_CHECK(DM_OK == pstResp->i32Status);
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u8(&stWr, YW_T_P2_OPT_KEY, (uint8)YW_P2_OPT_CAP_DIR);
  (void)dm_tlv_put_str(&stWr, YW_T_SHARE_PATH, "/tmp/demo_cap_dir");
  yw__mp_req(YW_OP_CAPTURE_SET_OPT, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             yw__mp_on_cap_dir_set_resp);
  return;
}

/* Step 9b-1: 设置非空 share_recv_dir -> 清空为空串 */
static void yw__mp_on_recv_dir_set_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  uint8 au8Buf[64];
  dm_tlv_wr_st stWr;
  (void)pvUser;
  YW_CHECK(DM_OK == pstResp->i32Status);
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u8(&stWr, YW_T_P2_OPT_KEY, (uint8)YW_P2_OPT_SHARE_RECV_DIR);
  (void)dm_tlv_put_str(&stWr, YW_T_SHARE_PATH, "");
  yw__mp_req(YW_OP_SHARE_SET_OPT, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             yw__mp_on_recv_dir_clear_resp);
  return;
}

/* Step 9b-0: 含内嵌 NUL 的 share_recv_dir 必须被 dm_tlv_as_cstr 拒收 DM_INVALID */
static void yw__mp_on_recv_dir_nul_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  uint8 au8Buf[96];
  dm_tlv_wr_st stWr;
  (void)pvUser;
  YW_CHECK(DM_INVALID == pstResp->i32Status);
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u8(&stWr, YW_T_P2_OPT_KEY, (uint8)YW_P2_OPT_SHARE_RECV_DIR);
  (void)dm_tlv_put_str(&stWr, YW_T_SHARE_PATH, "/tmp/demo_recv_dir");
  yw__mp_req(YW_OP_SHARE_SET_OPT, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             yw__mp_on_recv_dir_set_resp);
  return;
}

/* Step 9b: CAPTURE_SET_OPT -> 测内嵌 NUL 路径拦截与空串清目录 */
static void yw__mp_on_cap_opt_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  static const uint8 s_au8NulPath[] = {'/', 't', 'm', 'p', '\0', 'x'};
  uint8 au8Buf[64];
  dm_tlv_wr_st stWr;
  (void)pvUser;
  YW_CHECK(DM_OK == pstResp->i32Status);
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u8(&stWr, YW_T_P2_OPT_KEY, (uint8)YW_P2_OPT_SHARE_RECV_DIR);
  (void)dm_tlv_put_bytes(&stWr, YW_T_SHARE_PATH, s_au8NulPath, (uint32)sizeof(s_au8NulPath));
  yw__mp_req(YW_OP_SHARE_SET_OPT, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             yw__mp_on_recv_dir_nul_resp);
  return;
}

/* Step 9a: SHARE_SET_OPT -> CAPTURE_SET_OPT */
static void yw__mp_on_share_opt_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  uint8 au8Buf[96];
  dm_tlv_wr_st stWr;
  (void)pvUser;
  YW_CHECK(DM_OK == pstResp->i32Status);
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u8(&stWr, YW_T_P2_OPT_KEY, (uint8)YW_P2_OPT_CAP_HOTKEY);
  (void)dm_tlv_put_str(&stWr, YW_T_CAP_HOTKEY_STR, "cmd+shift+5");
  yw__mp_req(YW_OP_CAPTURE_SET_OPT, au8Buf, (uint32)dm_tlv_wr_len(&stWr), yw__mp_on_cap_opt_resp);
  return;
}

/* Step 8: CAPTURE_TRIGGER 按需拉起返回 -> SHARE_SET_OPT */
static void yw__mp_on_cap_trigger_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  uint8 au8Buf[32];
  dm_tlv_wr_st stWr;
  (void)pvUser;
  YW_CHECK(DM_OK == pstResp->i32Status);
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u8(&stWr, YW_T_P2_OPT_KEY, (uint8)YW_P2_OPT_SHARE_KM);
  (void)dm_tlv_put_u8(&stWr, YW_T_P2_BOOL_VAL, 0u);
  yw__mp_req(YW_OP_SHARE_SET_OPT, au8Buf, (uint32)dm_tlv_wr_len(&stWr), yw__mp_on_share_opt_resp);
  return;
}

/* Step 7c: 合法清单路径 SEND_FILES -> Step 8 按需 CAPTURE_TRIGGER */
static void yw__mp_on_send_manifest_ok_resp(dm_in const dm_link_resp_st *pstResp,
                                            dm_io void *pvUser)
{
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  uint32 u32XferId = 0u;
  uint8 au8Buf[16];
  dm_tlv_wr_st stWr;
  (void)pvUser;

  YW_CHECK(DM_OK == pstResp->i32Status);
  dm_tlv_rd_init(&stRd, pstResp->pu8Data, (size_t)pstResp->u32Len);
  while (1 == dm_tlv_next(&stRd, &stItem))
  {
    if (YW_T_SHARE_XFER_ID == stItem.u16Tag)
    {
      (void)dm_tlv_as_u32(&stItem, &u32XferId);
    }
  }
  YW_CHECK(77u == u32XferId);

  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u8(&stWr, YW_T_CAP_MODE, (uint8)YW_CAP_MODE_SHOT);
  yw__mp_req(YW_OP_CAPTURE_TRIGGER, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             yw__mp_on_cap_trigger_resp);
  return;
}

/* Step 7g: 含内嵌 NUL 的 YW_T_SHARE_PATH 被拒 -> 发送合法直属 runDir 清单 send_list_1234.txt */
static void yw__mp_on_send_nul_path_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  char acManifest[512];
  uint8 au8Buf[600];
  dm_tlv_wr_st stWr;
  (void)pvUser;

  YW_CHECK(YW_ERR_SHARE_PATH_UNSAFE == pstResp->i32Status);
  (void)snprintf(acManifest, sizeof(acManifest), "%s/send_list_1234.txt", g_stMp.pcRunDir);
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_str(&stWr, YW_T_P2_MANIFEST_PATH, acManifest);
  yw__mp_req(YW_OP_SHARE_SEND_FILES, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             yw__mp_on_send_manifest_ok_resp);
  return;
}

/* Step 7f: MANIFEST 与 SHARE_PATH 混传被拒 DM_INVALID -> 测内嵌 NUL 路径 */
static void yw__mp_on_send_mixed_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  static const uint8 s_au8Nul[] = {'/', 't', 'm', 'p', '/', 'a', '\0', 'b'};
  uint8 au8Buf[64];
  dm_tlv_wr_st stWr;
  (void)pvUser;

  YW_CHECK(DM_INVALID == pstResp->i32Status);
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_bytes(&stWr, YW_T_SHARE_PATH, s_au8Nul, (uint32)sizeof(s_au8Nul));
  yw__mp_req(YW_OP_SHARE_SEND_FILES, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             yw__mp_on_send_nul_path_resp);
  return;
}

/* Step 7e: 子目录 send_list 被拒 -> 测 MANIFEST 与 SHARE_PATH 混传 */
static void yw__mp_on_send_subdir_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  char acManifest[512];
  uint8 au8Buf[640];
  dm_tlv_wr_st stWr;
  (void)pvUser;

  YW_CHECK(YW_ERR_SHARE_PATH_UNSAFE == pstResp->i32Status);
  (void)snprintf(acManifest, sizeof(acManifest), "%s/send_list_1234.txt", g_stMp.pcRunDir);
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_str(&stWr, YW_T_SHARE_PATH, "/tmp/f.txt");
  (void)dm_tlv_put_str(&stWr, YW_T_P2_MANIFEST_PATH, acManifest);
  yw__mp_req(YW_OP_SHARE_SEND_FILES, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             yw__mp_on_send_mixed_resp);
  return;
}

/* Step 7d: 文件名非 send_list_*.txt 被拒 -> 测子目录 <runDir>/sub/send_list_1.txt */
static void yw__mp_on_send_badname_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  char acManifest[512];
  uint8 au8Buf[600];
  dm_tlv_wr_st stWr;
  (void)pvUser;

  YW_CHECK(YW_ERR_SHARE_PATH_UNSAFE == pstResp->i32Status);
  (void)snprintf(acManifest, sizeof(acManifest), "%s/sub/send_list_1.txt", g_stMp.pcRunDir);
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_str(&stWr, YW_T_P2_MANIFEST_PATH, acManifest);
  yw__mp_req(YW_OP_SHARE_SEND_FILES, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             yw__mp_on_send_subdir_resp);
  return;
}

/* Step 7c-pre: 目录外绝对路径 /tmp/outside_send_list.txt 被拒 -> 测非法文件名 <runDir>/other.txt */
static void yw__mp_on_send_outside_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  char acManifest[512];
  uint8 au8Buf[600];
  dm_tlv_wr_st stWr;
  (void)pvUser;

  YW_CHECK(YW_ERR_SHARE_PATH_UNSAFE == pstResp->i32Status);
  (void)snprintf(acManifest, sizeof(acManifest), "%s/other.txt", g_stMp.pcRunDir);
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_str(&stWr, YW_T_P2_MANIFEST_PATH, acManifest);
  yw__mp_req(YW_OP_SHARE_SEND_FILES, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             yw__mp_on_send_badname_resp);
  return;
}

/* Step 7b: 恶意穿越清单路径被拒 -> 测目录外无 .. 绝对路径 /tmp/outside_send_list.txt */
static void yw__mp_on_send_manifest_bad_resp(dm_in const dm_link_resp_st *pstResp,
                                             dm_io void *pvUser)
{
  uint8 au8Buf[128];
  dm_tlv_wr_st stWr;
  (void)pvUser;

  YW_CHECK(YW_ERR_SHARE_PATH_UNSAFE == pstResp->i32Status);
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_str(&stWr, YW_T_P2_MANIFEST_PATH, "/tmp/outside_send_list.txt");
  yw__mp_req(YW_OP_SHARE_SEND_FILES, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             yw__mp_on_send_outside_resp);
  return;
}

/* Step 7a: 257 条路径被拒 DM_RANGE -> 测试非法清单路径 */
static void yw__mp_on_send_257_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  uint8 au8Buf[128];
  dm_tlv_wr_st stWr;
  (void)pvUser;

  YW_CHECK(DM_RANGE == pstResp->i32Status);
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_str(&stWr, YW_T_P2_MANIFEST_PATH, "/tmp/../evil.txt");
  yw__mp_req(YW_OP_SHARE_SEND_FILES, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             yw__mp_on_send_manifest_bad_resp);
  return;
}

/* Step 6: READY 态 GET_STATE 聚合快照校验 -> Step 7a 257 条路径拦拒 */
static void yw__mp_on_get_state_ready_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  bool_t bGotCode = DM_FALSE;
  bool_t bGotIp = DM_FALSE;
  uint8 u8Trusted = 0u;
  uint8 u8Flags = 0u;
  uint8 *pu8Buf = NULL;
  dm_tlv_wr_st stWr;
  uint32 u32I = 0u;
  (void)pvUser;

  YW_CHECK(DM_OK == pstResp->i32Status);
  dm_tlv_rd_init(&stRd, pstResp->pu8Data, (size_t)pstResp->u32Len);
  while (1 == dm_tlv_next(&stRd, &stItem))
  {
    if ((YW_T_SHARE_CODE == stItem.u16Tag) && (9u == stItem.u32Len) &&
        (0 == memcmp(stItem.pu8Val, "K7M4-P2XQ", 9u)))
    {
      bGotCode = DM_TRUE;
    }
    else if ((YW_T_SHARE_IP == stItem.u16Tag) && (11u == stItem.u32Len) &&
             (0 == memcmp(stItem.pu8Val, "192.168.1.9", 11u)))
    {
      bGotIp = DM_TRUE;
    }
    else if (YW_T_SHARE_KM_TRUSTED == stItem.u16Tag)
    {
      (void)dm_tlv_as_u8(&stItem, &u8Trusted);
    }
    else if (YW_T_P2_BOOL_VAL == stItem.u16Tag)
    {
      (void)dm_tlv_as_u8(&stItem, &u8Flags);
    }
  }
  YW_CHECK((DM_TRUE == bGotCode) && (DM_TRUE == bGotIp) && (1u == u8Trusted));
  YW_CHECK((0u != (u8Flags & YW_P2_CFG_FLAG_SHARE_ENABLED)) &&
           (0u != (u8Flags & YW_P2_CFG_FLAG_CAP_ENABLED)));

  pu8Buf = (uint8 *)dm_malloc_tag(8192u, YW_MEM_TAG_P2);
  YW_CHECK(NULL != pu8Buf);
  if (NULL != pu8Buf)
  {
    dm_tlv_wr_init(&stWr, pu8Buf, 8192u);
    for (u32I = 0u; u32I < 257u; u32I++)
    {
      (void)dm_tlv_put_str(&stWr, YW_T_SHARE_PATH, "/tmp/f.txt");
    }
    yw__mp_req(YW_OP_SHARE_SEND_FILES, pu8Buf, (uint32)dm_tlv_wr_len(&stWr),
               yw__mp_on_send_257_resp);
    dm_free_tag(pu8Buf);
  }
  return;
}

/* Step 5b: 等待合法 Worker 就绪并收到合法反向 NOTIFY 后，二次验证伪造拦截并进入 Step 6 */
static void yw__mp_on_wait_worker_timer(dm_timer_st *pstTimer)
{
  static uint32 s_u32Polls = 0u;
  static bool_t s_bForge2Sent = DM_FALSE;
  static uint32 s_u32EvBeforeForge2 = 0u;

  if ((DM_FALSE == g_stMp.bShareReadySeen) || (0u == g_stMp.u32ShareEvCnt) ||
      (0u == g_stMp.u32ShareXferCnt))
  {
    s_u32Polls++;
    if (s_u32Polls > 80u)
    {
      YW_CHECK(DM_TRUE == g_stMp.bShareReadySeen);
      YW_CHECK(g_stMp.u32ShareEvCnt > 0u);
      YW_CHECK(g_stMp.u32ShareXferCnt > 0u);
      yw__mp_finish(1);
    }
    (void)dm_timer_start(pstTimer, yw__mp_on_wait_worker_timer, 50u, 0u);
    return;
  }
  if (DM_FALSE == s_bForge2Sent)
  {
    uint8 au8Fake[16];
    dm_tlv_wr_st stWr;
    s_bForge2Sent = DM_TRUE;
    s_u32EvBeforeForge2 = g_stMp.u32ShareEvCnt;
    dm_tlv_wr_init(&stWr, au8Fake, sizeof(au8Fake));
    (void)dm_tlv_put_u8(&stWr, YW_T_SHARE_EV_KIND, (uint8)YW_SHARE_EV_ASK);
    (void)dm_link_notify(g_stMp.u64ConnID, YW_TOPIC_SHARE_EVENT, au8Fake,
                         (uint32)dm_tlv_wr_len(&stWr));
    (void)dm_timer_start(pstTimer, yw__mp_on_wait_worker_timer, 80u, 0u);
    return;
  }
  /* 运行期面板伪造仍必须被白名单拒收（计数不增长） */
  YW_CHECK(g_stMp.u32ShareEvCnt == s_u32EvBeforeForge2);
  yw__mp_req(YW_OP_P2_GET_STATE, NULL, 0u, yw__mp_on_get_state_ready_resp);
  return;
}

static void yw__mp_on_share_enable_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  (void)pvUser;
  YW_CHECK(DM_OK == pstResp->i32Status);
  (void)dm_timer_start(&g_stMp.stStepTimer, yw__mp_on_wait_worker_timer, 50u, 0u);
  return;
}

static void yw__mp_on_get_state_stopped_resp(dm_in const dm_link_resp_st *pstResp,
                                             dm_io void *pvUser)
{
  uint8 au8Buf[16];
  dm_tlv_wr_st stWr;
  (void)pvUser;
  YW_CHECK(DM_OK == pstResp->i32Status);
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u8(&stWr, YW_T_P2_BOOL_VAL, 1u);
  yw__mp_req(YW_OP_SHARE_SET_ENABLED, au8Buf, (uint32)dm_tlv_wr_len(&stWr),
             yw__mp_on_share_enable_resp);
  return;
}

static void yw__mp_on_snap_stopped_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  (void)pvUser;
  YW_CHECK(YW_ERR_SHARE_NOT_RUNNING == pstResp->i32Status);
  yw__mp_req(YW_OP_P2_GET_STATE, NULL, 0u, yw__mp_on_get_state_stopped_resp);
  return;
}

static void yw__mp_on_bad_shutdown_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  (void)pvUser;
  YW_CHECK(DM_PERM == pstResp->i32Status);
  yw__mp_req(YW_OP_SHARE_GET_SNAPSHOT, NULL, 0u, yw__mp_on_snap_stopped_resp);
  return;
}

/* Step 2 延迟校验：伪造的 3 条反向 NOTIFY 必须 0 转发 */
static void yw__mp_after_forge_timer(dm_timer_st *pstTimer)
{
  (void)pstTimer;
  YW_CHECK(0u == g_stMp.u32ShareEvCnt);
  YW_CHECK(0u == g_stMp.u32ShareXferCnt);
  YW_CHECK(0u == g_stMp.u32CapEvCnt);
  yw__mp_req(YW_OP_P2_WORKER_SHUTDOWN, NULL, 0u, yw__mp_on_bad_shutdown_resp);
  return;
}

static void yw__mp_on_sync_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  uint8 au8Buf[32];
  dm_tlv_wr_st stWr;
  (void)pvUser;

  YW_CHECK(DM_OK == pstResp->i32Status);

  /* 面板伪造发送全部 3 类反向 Worker NOTIFY */
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u8(&stWr, YW_T_SHARE_EV_KIND, (uint8)YW_SHARE_EV_ASK);
  (void)dm_link_notify(g_stMp.u64ConnID, YW_TOPIC_SHARE_EVENT, au8Buf,
                       (uint32)dm_tlv_wr_len(&stWr));
  (void)dm_link_notify(g_stMp.u64ConnID, YW_TOPIC_SHARE_XFER, au8Buf, (uint32)dm_tlv_wr_len(&stWr));
  (void)dm_link_notify(g_stMp.u64ConnID, YW_TOPIC_CAPTURE_EVENT, au8Buf,
                       (uint32)dm_tlv_wr_len(&stWr));

  (void)dm_timer_start(&g_stMp.stStepTimer, yw__mp_after_forge_timer, 100u, 0u);
  return;
}

static void yw__mp_on_retry_dial(dm_timer_st *pstTimer)
{
  (void)pstTimer;
  (void)dm_link_dial(DM_LINK_PROTO_IPC, g_stMp.pcIpc, 0u, NULL);
  return;
}

static void yw__mp_on_conn(dm_in dm_link_conn_ev_et eEv, dm_in dm_conn_id_t u64ConnID,
                           dm_in int iErr, dm_io void *pvUser)
{
  (void)iErr;
  (void)pvUser;
  if (DM_LINK_EV_OPEN == eEv)
  {
    uint8 au8Buf[32];
    dm_tlv_wr_st stWr;
    g_stMp.u64ConnID = u64ConnID;
    dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
    (void)dm_tlv_put_u8(&stWr, YW_T_CLIENT_ROLE, (uint8)YW_CLIENT_ROLE_TRAY_PANEL);
    (void)dm_tlv_put_u8(&stWr, YW_T_CLIENT_OS, (uint8)YW_CLIENT_OS_MACOS);
    yw__mp_req(YW_OP_IME_SYNC_SNAPSHOT, au8Buf, (uint32)dm_tlv_wr_len(&stWr), yw__mp_on_sync_resp);
  }
  else if (DM_LINK_EV_OPEN_FAIL == eEv)
  {
    if (g_stMp.u32DialRetries < 15u)
    {
      g_stMp.u32DialRetries++;
      (void)dm_timer_start(&g_stMp.stStepTimer, yw__mp_on_retry_dial, 30u, 0u);
    }
    else
    {
      yw__mp_finish(3);
    }
  }
  return;
}

static int yw__run_mock_panel(int argc, char **argv)
{
  const char *pcIpc = NULL;
  int iI = 0;

  memset(&g_stMp, 0, sizeof(g_stMp));
  g_stMp.pcRunDir = "/tmp";
  for (iI = 1; iI < argc; iI++)
  {
    if ((0 == strcmp(argv[iI], "--ipc")) && ((iI + 1) < argc))
    {
      pcIpc = argv[++iI];
    }
    else if ((0 == strcmp(argv[iI], "--run-dir")) && ((iI + 1) < argc))
    {
      g_stMp.pcRunDir = argv[++iI];
    }
  }
  if (NULL == pcIpc)
  {
    return 2;
  }
  g_stMp.pcIpc = pcIpc;

  dm_mem_tag_init();
  (void)dm_link_init();
  (void)dm_timer_init(dm_default_loop(), &g_stMp.stStepTimer);
  (void)dm_timer_init(dm_default_loop(), &g_stMp.stGuardTimer);
  (void)dm_timer_start(&g_stMp.stGuardTimer, yw__mp_on_guard_timer, 12000u, 0u);

  (void)dm_link_notify_register(YW_TOPIC_P2_STATE, yw__mp_on_notify, NULL, NULL);
  (void)dm_link_notify_register(YW_TOPIC_SHARE_EVENT, yw__mp_on_notify, NULL, NULL);
  (void)dm_link_notify_register(YW_TOPIC_SHARE_XFER, yw__mp_on_notify, NULL, NULL);
  (void)dm_link_notify_register(YW_TOPIC_CAPTURE_EVENT, yw__mp_on_notify, NULL, NULL);

  dm_link_conn_cb_set(yw__mp_on_conn, NULL);
  (void)dm_link_dial(DM_LINK_PROTO_IPC, pcIpc, 0u, NULL);
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  return (g_iFail > 0) ? 1 : 0;
}

/* ============================ 主进程测试驱动（TC-P2-007 & TC-P2-008） ============================
 */

typedef struct yw_panel_runner
{
  dm_process_st stProc;
  yw_daemon_t *pstDaemon;
  int64 i64ExitCode;
  bool_t bExited;
} yw_panel_runner_st;

static void yw__on_panel_exit(dm_process_st *pstProc, int64 i64Status, int iTermSig)
{
  yw_panel_runner_st *pstRun = (yw_panel_runner_st *)pstProc->data;
  (void)iTermSig;
  if (NULL != pstRun)
  {
    pstRun->i64ExitCode = i64Status;
    pstRun->bExited = DM_TRUE;
    dm_close((dm_handle_st *)pstProc, NULL);
    /* 等待连接关闭事件清零在途槽后再优雅排空 daemon */
    YW_CHECK(0u == yw_daemon_p2_inflight(pstRun->pstDaemon));
    yw_daemon_request_drain(pstRun->pstDaemon, 0, 2000u);
  }
  return;
}

static void yw__test_tc_p2_007(dm_in const char *pcRimeDir, dm_in const char *pcSelfExe,
                               dm_in const char *pcSelfSha)
{
  char acDir[512] = {0};
  char acLock[576] = {0};
  char acIpc[576] = {0};
  char acCfg[576] = {0};
  char acRunDir[576] = {0};
  char acSyncMarker[576] = {0};
  yw_daemon_opt_st stOpt;
  yw_daemon_t *pstDaemon = NULL;
  yw_p2_sup_t *pstSup = NULL;
  yw_p2_slot_cfg_st stShareCfg;
  yw_p2_slot_cfg_st stCapCfg;
  const char *apcShareArgs[7];
  const char *apcCapArgs[] = {"--mock-worker", "--mode", "normal", NULL};
  yw_panel_runner_st stPanel;
  dm_process_options_st stPopt;
  char *apcPanelArgv[7];
  int iExit = -1;

  yw__make_tmp_dir("007", acDir, sizeof(acDir));
  (void)snprintf(acLock, sizeof(acLock), "%s/yiwei.lock", acDir);
  (void)snprintf(acCfg, sizeof(acCfg), "%s/config.json", acDir);
  (void)snprintf(acRunDir, sizeof(acRunDir), "%s/run", acDir);
  (void)snprintf(acSyncMarker, sizeof(acSyncMarker), "%s/share_sync.marker", acDir);
  apcShareArgs[0] = "--mock-worker";
  apcShareArgs[1] = "--mode";
  apcShareArgs[2] = "normal";
  apcShareArgs[3] = "--bad-hello-first";
  apcShareArgs[4] = "--marker";
  apcShareArgs[5] = acSyncMarker;
  apcShareArgs[6] = NULL;
  yw__make_ipc_path(acDir, "007", acIpc, sizeof(acIpc));

  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pcDataDir = acDir;
  stOpt.pcLockPath = acLock;
  stOpt.pcIpcPath = acIpc;
  stOpt.pcRimeSharedDir = pcRimeDir;
  stOpt.bInstallSignals = DM_FALSE;
  stOpt.bUseAppContainerAcl = yw_plat_is_windows();

  YW_CHECK(DM_SUCCESS == yw_daemon_start(&stOpt, &pstDaemon));
  if (NULL == pstDaemon)
  {
    (void)dm_fs_rm_rf(acDir);
    return;
  }

  pstSup = yw_daemon_p2_sup(pstDaemon);
  YW_CHECK(NULL != pstSup);

  memset(&stShareCfg, 0, sizeof(stShareCfg));
  stShareCfg.pcBinPath = pcSelfExe;
  stShareCfg.pcExpectedSha256Hex = pcSelfSha;
  stShareCfg.ppcExtraArgs = apcShareArgs;
  stShareCfg.u32StartTimeoutMs = 5000u;
  stShareCfg.u32StopTimeoutMs = 500u;
  YW_CHECK(DM_SUCCESS == yw_p2_sup_configure_slot(pstSup, YW_P2_SLOT_SHARE, &stShareCfg));

  memset(&stCapCfg, 0, sizeof(stCapCfg));
  stCapCfg.pcBinPath = pcSelfExe;
  stCapCfg.pcExpectedSha256Hex = pcSelfSha;
  stCapCfg.ppcExtraArgs = apcCapArgs;
  stCapCfg.u32StartTimeoutMs = 5000u;
  stCapCfg.u32StopTimeoutMs = 500u;
  YW_CHECK(DM_SUCCESS == yw_p2_sup_configure_slot(pstSup, YW_P2_SLOT_CAPTURE, &stCapCfg));

  memset(&stPanel, 0, sizeof(stPanel));
  stPanel.pstDaemon = pstDaemon;
  memset(&stPopt, 0, sizeof(stPopt));
  apcPanelArgv[0] = (char *)(uintptr_t)pcSelfExe;
  apcPanelArgv[1] = (char *)(uintptr_t)"--mock-panel";
  apcPanelArgv[2] = (char *)(uintptr_t)"--ipc";
  apcPanelArgv[3] = acIpc;
  apcPanelArgv[4] = (char *)(uintptr_t)"--run-dir";
  apcPanelArgv[5] = acRunDir;
  apcPanelArgv[6] = NULL;
  stPopt.file = pcSelfExe;
  stPopt.args = apcPanelArgv;
  stPopt.exit_cb = yw__on_panel_exit;
  stPanel.stProc.data = &stPanel;
  YW_CHECK(0 == dm_spawn(dm_default_loop(), &stPanel.stProc, &stPopt));

  iExit = yw_daemon_run(pstDaemon);
  YW_CHECK(0 == iExit);
  YW_CHECK((DM_TRUE == stPanel.bExited) && (0 == stPanel.i64ExitCode));
  yw_daemon_destroy(pstDaemon);

  /* 验证 HELLO 握手后 yiwei_share_d 收到了持久化的 TAKE_BACK / EDGE_GUARD / KM 顺序同步包 */
  {
    char *pcMark = NULL;
    size_t uMarkLen = 0u;
    YW_CHECK((DM_OK == dm_fs_read_file(acSyncMarker, 128u, &pcMark, &uMarkLen)) &&
             (NULL != pcMark) && (NULL != strstr(pcMark, "SYNC_TB_EG_KM=")));
    dm_free(pcMark);
  }
  /* 验证 P2 配置与系统项已以 0600 原子落盘，且目录已支持空串清空 */
  {
    yw_cfg_st stReload;
    YW_CHECK(DM_SUCCESS == yw_cfg_load(acCfg, acDir, &stReload));
    YW_CHECK((DM_TRUE == stReload.bShareEnabled) && (DM_FALSE == stReload.bShareKmEnabled) &&
             ('\0' == stReload.acShareRecvDir[0]) && ('\0' == stReload.acCapSaveDir[0]) &&
             (0 == strcmp(stReload.acCapHotkey, "cmd+shift+5")) &&
             (DM_TRUE == stReload.bSysCapsNoDelay) && (DM_TRUE == stReload.bSysAutostart));
    yw_cfg_wipe(&stReload);
  }
  (void)dm_fs_rm_rf(acDir);
  return;
}

/* ============================ 角色 3：64 槽满载 + 满槽停机专项测试 ============================ */

typedef struct yw_full64_panel
{
  dm_conn_id_t u64ConnID;
  dm_timer_st stPollTimer;
  dm_timer_st stGuardTimer;
  const char *pcIpc;
  uint32 u32DialRetries;
  bool_t bReady;
  bool_t bGot65Busy;
  uint32 u32HeldDone;
  uint32 u32HeldNotRunning;
} yw_full64_panel_st;

static yw_full64_panel_st g_stF64;

static void yw__f64_on_guard(dm_timer_st *pstTimer)
{
  (void)pstTimer;
  (void)fprintf(stderr, "[mock_panel_full64] TIMEOUT\n");
  _exit(2);
}

static void yw__f64_on_stop_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  (void)pvUser;
  YW_CHECK(DM_OK == pstResp->i32Status);
  return;
}

static void yw__f64_on_65th_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  uint8 au8Buf[16];
  dm_tlv_wr_st stWr;
  dm_link_req_opt_st stOpt;
  (void)pvUser;

  YW_CHECK(DM_BUSY == pstResp->i32Status);
  g_stF64.bGot65Busy = (DM_BUSY == pstResp->i32Status) ? DM_TRUE : DM_FALSE;

  /* 在 64 槽全满状态下停机：验证 yw_sc_p2_send_shutdown 不抢 64 槽且 100% 送达 Worker */
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u8(&stWr, YW_T_P2_BOOL_VAL, 0u);
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.u64ConnID = g_stF64.u64ConnID;
  stOpt.u16OpID = YW_OP_SHARE_SET_ENABLED;
  stOpt.pvData = au8Buf;
  stOpt.u32Len = (uint32)dm_tlv_wr_len(&stWr);
  stOpt.pfOnResp = yw__f64_on_stop_resp;
  (void)dm_link_request(&stOpt);
  return;
}

static void yw__f64_on_held_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  (void)pvUser;
  g_stF64.u32HeldDone++;
  if (YW_ERR_SHARE_NOT_RUNNING == pstResp->i32Status)
  {
    g_stF64.u32HeldNotRunning++;
  }
  if (g_stF64.u32HeldDone >= YW_SC_P2_PROXY_MAX)
  {
    YW_CHECK(DM_TRUE == g_stF64.bGot65Busy);
    YW_CHECK(YW_SC_P2_PROXY_MAX == g_stF64.u32HeldNotRunning);
    yw__mp_finish(0);
  }
  return;
}

static void yw__f64_launch_burst(void)
{
  uint32 u32I = 0u;
  dm_link_req_opt_st stOpt;

  for (u32I = 0u; u32I < YW_SC_P2_PROXY_MAX; u32I++)
  {
    memset(&stOpt, 0, sizeof(stOpt));
    stOpt.u64ConnID = g_stF64.u64ConnID;
    stOpt.u16OpID = YW_OP_SHARE_PLACE;
    stOpt.pfOnResp = yw__f64_on_held_resp;
    YW_CHECK(DM_SUCCESS == dm_link_request(&stOpt));
  }
  /* 第 65 个请求必须在 64 槽满时立刻返回 DM_BUSY */
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.u64ConnID = g_stF64.u64ConnID;
  stOpt.u16OpID = YW_OP_SHARE_PLACE;
  stOpt.pfOnResp = yw__f64_on_65th_resp;
  YW_CHECK(DM_SUCCESS == dm_link_request(&stOpt));
  return;
}

static int yw__f64_on_p2_state(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  uint8 u8Slot = 99u;
  uint8 u8State = 99u;

  dm_tlv_rd_init(&stRd, pstMsg->pu8Data, (size_t)pstMsg->u32Len);
  while (1 == dm_tlv_next(&stRd, &stItem))
  {
    if (YW_T_P2_SLOT == stItem.u16Tag)
    {
      (void)dm_tlv_as_u8(&stItem, &u8Slot);
    }
    else if (YW_T_P2_STATE == stItem.u16Tag)
    {
      (void)dm_tlv_as_u8(&stItem, &u8State);
    }
  }
  if ((DM_FALSE == g_stF64.bReady) && ((uint8)YW_P2_SLOT_SHARE == u8Slot) &&
      ((uint8)YW_P2_STATE_READY == u8State))
  {
    g_stF64.bReady = DM_TRUE;
    yw__f64_launch_burst();
  }
  return DM_SUCCESS;
}

static void yw__f64_on_enable_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  (void)pvUser;
  YW_CHECK(DM_OK == pstResp->i32Status);
  return;
}

static void yw__f64_on_get_state_resp(dm_in const dm_link_resp_st *pstResp, dm_io void *pvUser)
{
  uint8 au8Buf[16];
  dm_tlv_wr_st stWr;
  dm_link_req_opt_st stOpt;
  (void)pvUser;
  YW_CHECK(DM_OK == pstResp->i32Status);
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u8(&stWr, YW_T_P2_BOOL_VAL, 1u);
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.u64ConnID = g_stF64.u64ConnID;
  stOpt.u16OpID = YW_OP_SHARE_SET_ENABLED;
  stOpt.pvData = au8Buf;
  stOpt.u32Len = (uint32)dm_tlv_wr_len(&stWr);
  stOpt.pfOnResp = yw__f64_on_enable_resp;
  (void)dm_link_request(&stOpt);
  return;
}

static void yw__f64_on_retry_dial(dm_timer_st *pstTimer)
{
  (void)pstTimer;
  (void)dm_link_dial(DM_LINK_PROTO_IPC, g_stF64.pcIpc, 0u, NULL);
  return;
}

static void yw__f64_on_conn(dm_in dm_link_conn_ev_et eEv, dm_in dm_conn_id_t u64ConnID,
                            dm_in int iErr, dm_io void *pvUser)
{
  (void)iErr;
  (void)pvUser;
  if (DM_LINK_EV_OPEN == eEv)
  {
    uint8 au8Buf[16];
    dm_tlv_wr_st stWr;
    dm_link_req_opt_st stOpt;
    g_stF64.u64ConnID = u64ConnID;
    dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
    (void)dm_tlv_put_u8(&stWr, YW_T_CLIENT_ROLE, (uint8)YW_CLIENT_ROLE_TRAY_PANEL);
    memset(&stOpt, 0, sizeof(stOpt));
    stOpt.u64ConnID = u64ConnID;
    stOpt.u16OpID = YW_OP_P2_GET_STATE;
    stOpt.pvData = au8Buf;
    stOpt.u32Len = (uint32)dm_tlv_wr_len(&stWr);
    stOpt.pfOnResp = yw__f64_on_get_state_resp;
    (void)dm_link_request(&stOpt);
  }
  else if (DM_LINK_EV_OPEN_FAIL == eEv)
  {
    if (g_stF64.u32DialRetries < 15u)
    {
      g_stF64.u32DialRetries++;
      (void)dm_timer_start(&g_stF64.stPollTimer, yw__f64_on_retry_dial, 30u, 0u);
    }
    else
    {
      yw__mp_finish(3);
    }
  }
  return;
}

static int yw__run_mock_panel_full64(int argc, char **argv)
{
  const char *pcIpc = NULL;
  int iI = 0;

  memset(&g_stF64, 0, sizeof(g_stF64));
  for (iI = 1; iI < argc; iI++)
  {
    if ((0 == strcmp(argv[iI], "--ipc")) && ((iI + 1) < argc))
    {
      pcIpc = argv[++iI];
    }
  }
  if (NULL == pcIpc)
  {
    return 2;
  }
  g_stF64.pcIpc = pcIpc;
  dm_mem_tag_init();
  (void)dm_link_init();
  (void)dm_timer_init(dm_default_loop(), &g_stF64.stPollTimer);
  (void)dm_timer_init(dm_default_loop(), &g_stF64.stGuardTimer);
  (void)dm_timer_start(&g_stF64.stGuardTimer, yw__f64_on_guard, 12000u, 0u);
  (void)dm_link_notify_register(YW_TOPIC_P2_STATE, yw__f64_on_p2_state, NULL, NULL);
  dm_link_conn_cb_set(yw__f64_on_conn, NULL);
  (void)dm_link_dial(DM_LINK_PROTO_IPC, pcIpc, 0u, NULL);
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  return (g_iFail > 0) ? 1 : 0;
}

static void yw__test_64_slots_and_shutdown(dm_in const char *pcSelfExe, dm_in const char *pcSelfSha)
{
  char acDir[512] = {0};
  char acLock[576] = {0};
  char acIpc[576] = {0};
  char acMarker[576] = {0};
  yw_daemon_opt_st stOpt;
  yw_daemon_t *pstDaemon = NULL;
  yw_p2_sup_t *pstSup = NULL;
  yw_p2_slot_cfg_st stShareCfg;
  const char *apcShareArgs[6];
  yw_panel_runner_st stPanel;
  dm_process_options_st stPopt;
  char *apcPanelArgv[5];
  char *pcRead = NULL;
  size_t uReadLen = 0u;
  int iExit = -1;

  yw__make_tmp_dir("full64", acDir, sizeof(acDir));
  (void)snprintf(acLock, sizeof(acLock), "%s/yiwei.lock", acDir);
  (void)snprintf(acMarker, sizeof(acMarker), "%s/full64_shut.txt", acDir);
  yw__make_ipc_path(acDir, "full64", acIpc, sizeof(acIpc));

  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pcDataDir = acDir;
  stOpt.pcLockPath = acLock;
  stOpt.pcIpcPath = acIpc;
  stOpt.bInstallSignals = DM_FALSE;
  stOpt.bUseAppContainerAcl = yw_plat_is_windows();

  YW_CHECK(DM_SUCCESS == yw_daemon_start(&stOpt, &pstDaemon));
  if (NULL == pstDaemon)
  {
    (void)dm_fs_rm_rf(acDir);
    return;
  }
  pstSup = yw_daemon_p2_sup(pstDaemon);

  apcShareArgs[0] = "--mock-worker";
  apcShareArgs[1] = "--mode";
  apcShareArgs[2] = "full64";
  apcShareArgs[3] = "--marker";
  apcShareArgs[4] = acMarker;
  apcShareArgs[5] = NULL;

  memset(&stShareCfg, 0, sizeof(stShareCfg));
  stShareCfg.pcBinPath = pcSelfExe;
  stShareCfg.pcExpectedSha256Hex = pcSelfSha;
  stShareCfg.ppcExtraArgs = apcShareArgs;
  stShareCfg.u32StartTimeoutMs = 5000u;
  stShareCfg.u32StopTimeoutMs = 1500u;
  YW_CHECK(DM_SUCCESS == yw_p2_sup_configure_slot(pstSup, YW_P2_SLOT_SHARE, &stShareCfg));

  memset(&stPanel, 0, sizeof(stPanel));
  stPanel.pstDaemon = pstDaemon;
  memset(&stPopt, 0, sizeof(stPopt));
  apcPanelArgv[0] = (char *)(uintptr_t)pcSelfExe;
  apcPanelArgv[1] = (char *)(uintptr_t)"--mock-panel-full64";
  apcPanelArgv[2] = (char *)(uintptr_t)"--ipc";
  apcPanelArgv[3] = acIpc;
  apcPanelArgv[4] = NULL;
  stPopt.file = pcSelfExe;
  stPopt.args = apcPanelArgv;
  stPopt.exit_cb = yw__on_panel_exit;
  stPanel.stProc.data = &stPanel;
  YW_CHECK(0 == dm_spawn(dm_default_loop(), &stPanel.stProc, &stPopt));

  iExit = yw_daemon_run(pstDaemon);
  YW_CHECK(0 == iExit);
  YW_CHECK((DM_TRUE == stPanel.bExited) && (0 == stPanel.i64ExitCode));
  YW_CHECK(DM_OK == dm_fs_read_file(acMarker, 128u, &pcRead, &uReadLen));
  if (NULL != pcRead)
  {
    YW_CHECK((17u == uReadLen) && (0 == memcmp(pcRead, "GOT_SHUTDOWN_FULL", 17u)));
    dm_free(pcRead);
  }
  yw_daemon_destroy(pstDaemon);
  (void)dm_fs_rm_rf(acDir);
  return;
}

typedef struct yw_drain_ctx
{
  yw_daemon_t *pstDaemon;
  int iTargetExit;
  uint64 u64DrainStartNs;
  int64 i64WorkerPid;
  bool_t bReadyOk;
} yw_drain_ctx_st;

static void yw__on_drain_worker_ready(dm_in int iStatus, dm_in uint64 u64Token, dm_io void *pvUser)
{
  yw_drain_ctx_st *pstCtx = (yw_drain_ctx_st *)pvUser;
  (void)u64Token;

  if ((NULL == pstCtx) || (DM_OK != iStatus))
  {
    return;
  }
  pstCtx->bReadyOk = DM_TRUE;
  (void)yw_p2_sup_get_state(yw_daemon_p2_sup(pstCtx->pstDaemon), YW_P2_SLOT_SHARE, NULL,
                            &pstCtx->i64WorkerPid, NULL);
  pstCtx->u64DrainStartNs = dm_hrtime();
  yw_daemon_request_drain(pstCtx->pstDaemon, pstCtx->iTargetExit, 3000u);
  return;
}

static void yw__run_tc_p2_008_case(dm_in const char *pcTag, dm_in const char *pcMode,
                                   dm_in int iTargetExit, dm_in uint32 u32StopMs,
                                   dm_in const char *pcExpectMarker)
{
  char acSelfExe[1024] = {0};
  char acSelfSha[65] = {0};
  char acDir[512] = {0};
  char acLock[576] = {0};
  char acIpc[576] = {0};
  char acMarker[576] = {0};
  yw_daemon_opt_st stOpt;
  yw_daemon_t *pstDaemon = NULL;
  yw_p2_sup_t *pstSup = NULL;
  yw_p2_slot_cfg_st stCfg;
  const char *apcArgs[6];
  yw_drain_ctx_st stDrain;
  uint64 u64ElapsedMs = 0u;
  char *pcRead = NULL;
  size_t uReadLen = 0u;
  int iExit = -1;

  YW_CHECK(DM_SUCCESS == yw_plat_proc_exe_path(acSelfExe, sizeof(acSelfExe)));
  YW_CHECK(DM_SUCCESS == yw_plat_proc_sha256_file_safe(acSelfExe, NULL, acSelfSha));

  yw__make_tmp_dir(pcTag, acDir, sizeof(acDir));
  (void)snprintf(acLock, sizeof(acLock), "%s/yiwei.lock", acDir);
  (void)snprintf(acMarker, sizeof(acMarker), "%s/marker.txt", acDir);
  yw__make_ipc_path(acDir, pcTag, acIpc, sizeof(acIpc));

  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pcDataDir = acDir;
  stOpt.pcLockPath = acLock;
  stOpt.pcIpcPath = acIpc;
  stOpt.bInstallSignals = DM_FALSE;
  stOpt.bUseAppContainerAcl = yw_plat_is_windows();

  YW_CHECK(DM_SUCCESS == yw_daemon_start(&stOpt, &pstDaemon));
  if (NULL == pstDaemon)
  {
    (void)dm_fs_rm_rf(acDir);
    return;
  }
  pstSup = yw_daemon_p2_sup(pstDaemon);

  apcArgs[0] = "--mock-worker";
  apcArgs[1] = "--mode";
  apcArgs[2] = pcMode;
  apcArgs[3] = "--marker";
  apcArgs[4] = acMarker;
  apcArgs[5] = NULL;

  memset(&stCfg, 0, sizeof(stCfg));
  stCfg.pcBinPath = acSelfExe;
  stCfg.pcExpectedSha256Hex = acSelfSha;
  stCfg.ppcExtraArgs = apcArgs;
  stCfg.u32StartTimeoutMs = 5000u;
  stCfg.u32StopTimeoutMs = u32StopMs;
  YW_CHECK(DM_SUCCESS == yw_p2_sup_configure_slot(pstSup, YW_P2_SLOT_SHARE, &stCfg));

  memset(&stDrain, 0, sizeof(stDrain));
  stDrain.pstDaemon = pstDaemon;
  stDrain.iTargetExit = iTargetExit;
  YW_CHECK(DM_SUCCESS ==
           yw_p2_sup_ensure(pstSup, YW_P2_SLOT_SHARE, yw__on_drain_worker_ready, &stDrain));

  iExit = yw_daemon_run(pstDaemon);
  u64ElapsedMs =
      (stDrain.u64DrainStartNs > 0u) ? ((dm_hrtime() - stDrain.u64DrainStartNs) / 1000000ULL) : 0u;

  YW_CHECK(DM_TRUE == stDrain.bReadyOk);
  YW_CHECK(iTargetExit == iExit);
  /* 物理证明未在 5ms 提前销毁 dm_link（graceful >= 100ms，stubborn >= 180ms） */
  YW_CHECK(u64ElapsedMs >= ((0 == iTargetExit) ? 90u : 180u));
  YW_CHECK(DM_FALSE == yw__pid_alive(stDrain.i64WorkerPid));

  YW_CHECK(DM_OK == dm_fs_read_file(acMarker, 128u, &pcRead, &uReadLen));
  if (NULL != pcRead)
  {
    YW_CHECK((uReadLen == strlen(pcExpectMarker)) &&
             (0 == memcmp(pcRead, pcExpectMarker, uReadLen)));
    dm_free(pcRead);
  }

  yw_daemon_destroy(pstDaemon);
  (void)dm_fs_rm_rf(acDir);
  return;
}

int main(int argc, char **argv)
{
  static const int s_aiCheckTags[] = {
      YW_MEM_TAG_P2,        YW_MEM_TAG_DAEMON,       YW_MEM_TAG_CFG,
      YW_MEM_TAG_PLAT,      DM_MEM_TAG_INFRA_FLOCK,  DM_MEM_TAG_LINK_CALLBACK,
      DM_MEM_TAG_LINK_CONN, DM_MEM_TAG_LINK_SESSION, DM_MEM_TAG_LINK_FRAME,
      DM_MEM_TAG_LINK_TX,   DM_MEM_TAG_LINK_RX,
  };
  char acSelfExe[1024] = {0};
  char acSelfSha[65] = {0};
  const char *pcRimeDir = NULL;
  size_t uI = 0u;
  uint64 u64Live = 0u;

#if !defined(_WIN32)
  (void)signal(SIGPIPE, SIG_IGN);
#endif
  {
    int iA = 0;
    for (iA = 1; iA < argc; iA++)
    {
      if (0 == strcmp(argv[iA], "--mock-worker"))
      {
        return yw__run_mock_worker(argc, argv);
      }
      if (0 == strcmp(argv[iA], "--mock-panel"))
      {
        return yw__run_mock_panel(argc, argv);
      }
      if (0 == strcmp(argv[iA], "--mock-panel-full64"))
      {
        return yw__run_mock_panel_full64(argc, argv);
      }
    }
  }
  if (argc > 1)
  {
    pcRimeDir = argv[1];
  }

  dm_mem_tag_init();
  YW_CHECK(DM_SUCCESS == yw_plat_proc_exe_path(acSelfExe, sizeof(acSelfExe)));
  YW_CHECK(DM_SUCCESS == yw_plat_proc_sha256_file_safe(acSelfExe, NULL, acSelfSha));

  yw__test_tc_p2_007(pcRimeDir, acSelfExe, acSelfSha);
  yw__test_64_slots_and_shutdown(acSelfExe, acSelfSha);
  yw__run_tc_p2_008_case("008_grace", "graceful", 0, 1500u, "GOT_SHUTDOWN");
  yw__run_tc_p2_008_case("008_kill", "stubborn", DM_EXIT_RESTART, 250u, "GOT_SHUTDOWN_STUBBORN");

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

  (void)fprintf(stderr, "==== sc_p2 tests: %d passed, %d failed ====\n", g_iPass, g_iFail);
  return (g_iFail > 0) ? 1 : 0;
}
