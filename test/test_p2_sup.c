/**
 ******************************************************************************
 * @file    test_p2_sup.c
 * @brief   P2 进程总管与三端硬父亡单元测试（覆盖 TC-P2-002 .. TC-P2-006）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include <dm.h>
#include <dm/flock.h>
#include <dm/fs_util.h>
#include <dm/mem.h>
#include "plat/yw_plat_path.h"
#include "plat/yw_plat_proc.h"
#include "plat/yw_plat_rand.h"
#include "service/yw_p2_sup.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <process.h>
#include <windows.h>
#else
#include <errno.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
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

typedef struct yw_mock_hello_pkt
{
  int64 i64Pid;
  uint32 u32Slot;
  uint32 u32Reserved;
  uint8 au8Nonce[YW_P2_NONCE_LEN];
} yw_mock_hello_pkt_st;

static int64 yw__self_pid(void)
{
#if defined(_WIN32)
  return (int64)GetCurrentProcessId();
#else
  return (int64)getpid();
#endif
}

/* ==================== Mock Worker 侧实现 ==================== */

typedef struct yw_worker_cli
{
  dm_pipe_st stPipe;
  dm_connect_st stConn;
  dm_write_st stWr;
  yw_mock_hello_pkt_st stPkt;
  bool_t bIgnoreShutdown;
  bool_t bCleanDisc;
} yw_worker_cli_st;

static void yw__worker_alloc(dm_handle_st *pstHandle, size_t uSuggested, dm_buf_st *pstBuf)
{
  (void)pstHandle;
  (void)uSuggested;
  pstBuf->base = (char *)dm_malloc_tag(64u, YW_MEM_TAG_P2);
  pstBuf->len = (NULL != pstBuf->base) ? 64u : 0u;
  return;
}

static void yw__worker_disc_close_cb(dm_handle_st *pstHandle)
{
  (void)pstHandle;
  /* 模拟热池进程先断 IPC，再耗时 40ms 刷盘后正常 exit(0) */
  dm_sleep(40u);
  _exit(0);
}

static void yw__worker_on_read(dm_stream_st *pstStream, ssize_t iNread, const dm_buf_st *pstBuf)
{
  yw_worker_cli_st *pstCli = (yw_worker_cli_st *)dm_handle_get_data((dm_handle_st *)pstStream);

  if (iNread > 0)
  {
    ssize_t iIdx = 0;
    for (iIdx = 0; iIdx < iNread; iIdx++)
    {
      char cCmd = pstBuf->base[iIdx];
      if (('S' == cCmd) && (DM_FALSE == pstCli->bIgnoreShutdown))
      {
        if (NULL != pstBuf->base)
        {
          dm_free_tag(pstBuf->base);
        }
        _exit(0);
      }
      if (('D' == cCmd) && (DM_TRUE == pstCli->bCleanDisc))
      {
        if (NULL != pstBuf->base)
        {
          dm_free_tag(pstBuf->base);
        }
        (void)dm_read_stop(pstStream);
        dm_close((dm_handle_st *)pstStream, yw__worker_disc_close_cb);
        return;
      }
    }
  }
  else if (iNread < 0)
  {
    if (DM_FALSE == pstCli->bIgnoreShutdown)
    {
      if (NULL != pstBuf->base)
      {
        dm_free_tag(pstBuf->base);
      }
      _exit(0);
    }
  }
  if (NULL != pstBuf->base)
  {
    dm_free_tag(pstBuf->base);
  }
  return;
}

static void yw__worker_on_write(dm_write_st *pstReq, int iStatus)
{
  yw_worker_cli_st *pstCli = (yw_worker_cli_st *)pstReq->data;

  if ((NULL == pstCli) || (0 != iStatus))
  {
    _exit(4);
  }
  (void)dm_read_start((dm_stream_st *)&pstCli->stPipe, yw__worker_alloc, yw__worker_on_read);
  return;
}

static void yw__worker_on_connect(dm_connect_st *pstReq, int iStatus)
{
  yw_worker_cli_st *pstCli = (yw_worker_cli_st *)pstReq->data;

  if ((NULL == pstCli) || (0 != iStatus))
  {
    _exit(2);
  }
  {
    dm_buf_st stBuf =
        dm_buf_init((char *)(uintptr_t)&pstCli->stPkt, (unsigned int)sizeof(pstCli->stPkt));
    pstCli->stWr.data = pstCli;
    if (0 !=
        dm_write(&pstCli->stWr, (dm_stream_st *)&pstCli->stPipe, &stBuf, 1u, yw__worker_on_write))
    {
      _exit(3);
    }
  }
  return;
}

static int yw__write_pid_file(const char *pcPath, int64 i64Pid)
{
  char acBuf[64];
  FILE *pstFp = NULL;

  if ((NULL == pcPath) || ('\0' == pcPath[0]))
  {
    return DM_INVALID;
  }
  (void)snprintf(acBuf, sizeof(acBuf), "%lld\n", (long long)i64Pid);
  pstFp = fopen(pcPath, "wb");
  if (NULL == pstFp)
  {
    return DM_IO;
  }
  (void)fwrite(acBuf, 1u, strlen(acBuf), pstFp);
  (void)fflush(pstFp);
  (void)fclose(pstFp);
  return DM_SUCCESS;
}

static int yw__run_mock_worker(int argc, char **argv)
{
  const char *pcIpc = NULL;
  const char *pcMode = "ok";
  const char *pcLock = NULL;
  const char *pcReady = NULL;
  uint32 u32Slot = 0u;
  uint8 au8Nonce[YW_P2_NONCE_LEN];
  int iI = 0;

  for (iI = 1; iI < argc; iI++)
  {
    if ((0 == strcmp(argv[iI], "--ipc")) && ((iI + 1) < argc))
    {
      pcIpc = argv[++iI];
    }
    else if ((0 == strcmp(argv[iI], "--slot")) && ((iI + 1) < argc))
    {
      u32Slot = (uint32)strtoul(argv[++iI], NULL, 10);
    }
    else if ((0 == strcmp(argv[iI], "--mode")) && ((iI + 1) < argc))
    {
      pcMode = argv[++iI];
    }
    else if ((0 == strcmp(argv[iI], "--lock-file")) && ((iI + 1) < argc))
    {
      pcLock = argv[++iI];
    }
    else if ((0 == strcmp(argv[iI], "--ready-file")) && ((iI + 1) < argc))
    {
      pcReady = argv[++iI];
    }
  }

  /* 先测试 dm_flock 防双开专用退码 42 */
  if (0 == strcmp(pcMode, "lock"))
  {
    dm_flock_t *pstLock = NULL;
    int iRc = dm_flock_open(pcLock, &pstLock);
    if (DM_OK != iRc)
    {
      _exit(5);
    }
    iRc = dm_flock_try_lock(pstLock, DM_FLOCK_EXCLUSIVE);
    if (DM_BUSY == iRc)
    {
      dm_flock_close(pstLock);
      _exit(YW_P2_EXIT_LOCK_BUSY);
    }
    dm_flock_close(pstLock);
    _exit(0);
  }

  /* 所有受管工作进程统一先读满 16B Nonce 再独占移交 fd 0 启动硬父亡看门狗 */
  if (DM_SUCCESS != yw_plat_proc_worker_read_nonce_and_arm_watchdog(au8Nonce))
  {
    _exit(9);
  }

  if (0 == strcmp(pcMode, "crash"))
  {
    _exit(7);
  }

  if (0 == strcmp(pcMode, "block-wd"))
  {
    if (NULL != pcReady)
    {
      (void)yw__write_pid_file(pcReady, yw__self_pid());
    }
    /* 故意永久阻塞模拟主循环死锁，验证仅靠硬父亡看门狗即可 <=300ms 自杀 */
    for (;;)
    {
      dm_sleep(500u);
    }
  }

  if (0 == strcmp(pcMode, "no-hello"))
  {
    /* 故意不发 HELLO，验证握手超时清理与 YW_ERR_P2_HANDSHAKE_TIMEOUT */
    for (;;)
    {
      dm_sleep(200u);
    }
  }

  if ((NULL != pcIpc) && ('\0' != pcIpc[0]))
  {
    yw_worker_cli_st stCli;
    memset(&stCli, 0, sizeof(stCli));
    stCli.stPkt.i64Pid = yw__self_pid();
    stCli.stPkt.u32Slot = u32Slot;
    memcpy(stCli.stPkt.au8Nonce, au8Nonce, YW_P2_NONCE_LEN);
    stCli.bIgnoreShutdown = (0 == strcmp(pcMode, "ignore-shutdown")) ? DM_TRUE : DM_FALSE;
    stCli.bCleanDisc = (0 == strcmp(pcMode, "clean-disc")) ? DM_TRUE : DM_FALSE;

    (void)dm_pipe_init(dm_default_loop(), &stCli.stPipe, 0);
    dm_handle_set_data((dm_handle_st *)&stCli.stPipe, &stCli);
    stCli.stConn.data = &stCli;
    dm_pipe_connect(&stCli.stConn, &stCli.stPipe, pcIpc, yw__worker_on_connect);
    (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  }

  /* 保持存活，待父进程关闭看门狗管道写端触发 EOF 看门狗立即退出 */
  {
    volatile int iStayAlive = 1;
    while (0 != iStayAlive)
    {
      dm_sleep(200u);
    }
  }
  return 0;
}

static int yw__run_mock_parent(int argc, char **argv)
{
  const char *pcReadyFile = NULL;
  char acSelfExe[1024];
  char acSelfSha[65];
  yw_p2_sup_t *pstSup = NULL;
  yw_p2_slot_cfg_st stCfg;
  const char *apcExtra[6];
  int iI = 0;

  for (iI = 1; iI < argc; iI++)
  {
    if ((0 == strcmp(argv[iI], "--ready-file")) && ((iI + 1) < argc))
    {
      pcReadyFile = argv[++iI];
    }
  }
  if (NULL == pcReadyFile)
  {
    return 2;
  }
  if ((DM_SUCCESS != yw_plat_proc_exe_path(acSelfExe, sizeof(acSelfExe))) ||
      (DM_SUCCESS != yw_plat_proc_sha256_file_safe(acSelfExe, NULL, acSelfSha)))
  {
    return 3;
  }
  if (DM_SUCCESS != yw_p2_sup_create(NULL, NULL, &pstSup))
  {
    return 4;
  }
  apcExtra[0] = "--mock-worker";
  apcExtra[1] = "--mode";
  apcExtra[2] = "block-wd";
  apcExtra[3] = "--ready-file";
  apcExtra[4] = pcReadyFile;
  apcExtra[5] = NULL;

  memset(&stCfg, 0, sizeof(stCfg));
  stCfg.pcBinPath = acSelfExe;
  stCfg.pcExpectedSha256Hex = acSelfSha;
  stCfg.ppcExtraArgs = apcExtra;
  stCfg.u32StartTimeoutMs = 30000u;
  stCfg.u32StopTimeoutMs = 1500u;

  if ((DM_SUCCESS != yw_p2_sup_configure_slot(pstSup, YW_P2_SLOT_SHARE, &stCfg)) ||
      (DM_SUCCESS != yw_p2_sup_ensure(pstSup, YW_P2_SLOT_SHARE, NULL, NULL)))
  {
    return 5;
  }
  /* 运行事件循环确保 16B Nonce 管道写完并保持父进程存活，直到外部 SIGKILL */
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  return 0;
}

/* ==================== 测试桩本地 Pipe Hello 服务器 ==================== */

typedef struct yw_test_srv yw_test_srv_st;

typedef struct yw_test_conn
{
  dm_pipe_st stPipe;
  yw_test_srv_st *pstSrv;
  uint8 au8Buf[sizeof(yw_mock_hello_pkt_st)];
  size_t uGot;
  uint64 u64Token;
  bool_t bHelloDone;
  bool_t bClosing;
  struct yw_test_conn *pstNext;
} yw_test_conn_st;

struct yw_test_srv
{
  dm_pipe_st stListen;
  yw_p2_sup_t *pstSup;
  char acPipePath[512];
  uint64 u64NextToken;
  uint32 u32HelloCount;
  bool_t bRejectBadFirst;
  bool_t bBadTested;
  bool_t bNotifyDisconnect;
  yw_test_conn_st *pstConns;
};

typedef struct yw_srv_cmd_req
{
  dm_write_st stWr;
  char cCmd;
} yw_srv_cmd_req_st;

static void yw__srv_cmd_write_cb(dm_write_st *pstReq, int iStatus)
{
  yw_srv_cmd_req_st *pstCmd = (yw_srv_cmd_req_st *)pstReq->data;
  (void)iStatus;
  if (NULL != pstCmd)
  {
    dm_free_tag(pstCmd);
  }
  return;
}

static void yw__srv_unlink_conn(yw_test_srv_st *pstSrv, yw_test_conn_st *pstConn)
{
  yw_test_conn_st **ppstCur = NULL;

  if ((NULL == pstSrv) || (NULL == pstConn))
  {
    return;
  }
  ppstCur = &pstSrv->pstConns;
  while (NULL != *ppstCur)
  {
    if (*ppstCur == pstConn)
    {
      *ppstCur = pstConn->pstNext;
      pstConn->pstNext = NULL;
      return;
    }
    ppstCur = &(*ppstCur)->pstNext;
  }
  return;
}

static void yw__srv_send_cmd(yw_test_srv_st *pstSrv, uint64 u64Token, char cCmd)
{
  yw_test_conn_st *pstCur = NULL;

  if ((NULL == pstSrv) || (0u == u64Token))
  {
    return;
  }
  for (pstCur = pstSrv->pstConns; NULL != pstCur; pstCur = pstCur->pstNext)
  {
    if ((pstCur->u64Token == u64Token) && (DM_FALSE == pstCur->bClosing))
    {
      yw_srv_cmd_req_st *pstReq =
          (yw_srv_cmd_req_st *)dm_malloc_tag(sizeof(yw_srv_cmd_req_st), YW_MEM_TAG_P2);
      if (NULL != pstReq)
      {
        dm_buf_st stBuf;
        memset(pstReq, 0, sizeof(*pstReq));
        pstReq->cCmd = cCmd;
        pstReq->stWr.data = pstReq;
        stBuf = dm_buf_init(&pstReq->cCmd, 1u);
        if (0 != dm_write(&pstReq->stWr, (dm_stream_st *)&pstCur->stPipe, &stBuf, 1u,
                          yw__srv_cmd_write_cb))
        {
          dm_free_tag(pstReq);
        }
      }
      return;
    }
  }
  return;
}

static void yw__srv_alloc(dm_handle_st *pstHandle, size_t uSuggested, dm_buf_st *pstBuf)
{
  (void)pstHandle;
  (void)uSuggested;
  pstBuf->base = (char *)dm_malloc_tag(256u, YW_MEM_TAG_P2);
  pstBuf->len = (NULL != pstBuf->base) ? 256u : 0u;
  return;
}

static void yw__srv_conn_close_cb(dm_handle_st *pstHandle)
{
  yw_test_conn_st *pstConn = (yw_test_conn_st *)dm_handle_get_data(pstHandle);
  if (NULL != pstConn)
  {
    yw__srv_unlink_conn(pstConn->pstSrv, pstConn);
    dm_free_tag(pstConn);
  }
  return;
}

static void yw__srv_on_read(dm_stream_st *pstStream, ssize_t iNread, const dm_buf_st *pstBuf)
{
  yw_test_conn_st *pstConn = (yw_test_conn_st *)dm_handle_get_data((dm_handle_st *)pstStream);

  if (iNread > 0)
  {
    if (DM_FALSE == pstConn->bHelloDone)
    {
      size_t uNeed = sizeof(pstConn->au8Buf) - pstConn->uGot;
      size_t uCopy = ((size_t)iNread < uNeed) ? (size_t)iNread : uNeed;
      if (uCopy > 0u)
      {
        memcpy(pstConn->au8Buf + pstConn->uGot, pstBuf->base, uCopy);
        pstConn->uGot += uCopy;
      }
      if (sizeof(pstConn->au8Buf) == pstConn->uGot)
      {
        yw_mock_hello_pkt_st stPkt;
        yw_test_srv_st *pstSrv = pstConn->pstSrv;

        pstConn->bHelloDone = DM_TRUE;
        memcpy(&stPkt, pstConn->au8Buf, sizeof(stPkt));
        pstSrv->u32HelloCount++;

        /* 验证错误 Nonce / 错误 PID 必须被拒绝 */
        if ((DM_TRUE == pstSrv->bRejectBadFirst) && (DM_FALSE == pstSrv->bBadTested))
        {
          uint8 au8BadNonce[YW_P2_NONCE_LEN];
          memcpy(au8BadNonce, stPkt.au8Nonce, sizeof(au8BadNonce));
          au8BadNonce[0] ^= 0xFFu;
          YW_CHECK(DM_PERM == yw_p2_sup_on_hello(pstSrv->pstSup, (yw_p2_slot_et)stPkt.u32Slot,
                                                 stPkt.i64Pid, au8BadNonce, pstConn->u64Token));
          YW_CHECK(DM_PERM == yw_p2_sup_on_hello(pstSrv->pstSup, (yw_p2_slot_et)stPkt.u32Slot,
                                                 stPkt.i64Pid + 99999, stPkt.au8Nonce,
                                                 pstConn->u64Token));
          pstSrv->bBadTested = DM_TRUE;
        }

        YW_CHECK(DM_SUCCESS == yw_p2_sup_on_hello(pstSrv->pstSup, (yw_p2_slot_et)stPkt.u32Slot,
                                                  stPkt.i64Pid, stPkt.au8Nonce, pstConn->u64Token));
      }
    }
  }
  else if (iNread < 0)
  {
    yw_test_srv_st *pstSrv = pstConn->pstSrv;
    uint64 u64Tok = pstConn->u64Token;

    if (DM_FALSE == pstConn->bClosing)
    {
      pstConn->bClosing = DM_TRUE;
      dm_close((dm_handle_st *)pstStream, yw__srv_conn_close_cb);
    }
    if ((NULL != pstSrv) && (DM_TRUE == pstSrv->bNotifyDisconnect))
    {
      yw_p2_sup_on_disconnect(pstSrv->pstSup, u64Tok);
    }
  }
  if (NULL != pstBuf->base)
  {
    dm_free_tag(pstBuf->base);
  }
  return;
}

static void yw__srv_on_conn(dm_stream_st *pstServer, int iStatus)
{
  yw_test_srv_st *pstSrv = (yw_test_srv_st *)dm_handle_get_data((dm_handle_st *)pstServer);
  yw_test_conn_st *pstConn = NULL;

  if ((iStatus < 0) || (NULL == pstSrv))
  {
    return;
  }
  pstConn = (yw_test_conn_st *)dm_malloc_tag(sizeof(yw_test_conn_st), YW_MEM_TAG_P2);
  if (NULL == pstConn)
  {
    return;
  }
  memset(pstConn, 0, sizeof(*pstConn));
  pstConn->pstSrv = pstSrv;
  pstConn->u64Token = ++pstSrv->u64NextToken;
  (void)dm_pipe_init(dm_default_loop(), &pstConn->stPipe, 0);
  dm_handle_set_data((dm_handle_st *)&pstConn->stPipe, pstConn);
  if (0 == dm_accept(pstServer, (dm_stream_st *)&pstConn->stPipe))
  {
    pstConn->pstNext = pstSrv->pstConns;
    pstSrv->pstConns = pstConn;
    (void)dm_read_start((dm_stream_st *)&pstConn->stPipe, yw__srv_alloc, yw__srv_on_read);
  }
  else
  {
    pstConn->bClosing = DM_TRUE;
    dm_close((dm_handle_st *)&pstConn->stPipe, yw__srv_conn_close_cb);
  }
  return;
}

static int yw__srv_start(yw_test_srv_st *pstSrv, const char *pcPipePath, yw_p2_sup_t *pstSup)
{
  memset(pstSrv, 0, sizeof(*pstSrv));
  pstSrv->pstSup = pstSup;
  pstSrv->u64NextToken = 100u;
  (void)snprintf(pstSrv->acPipePath, sizeof(pstSrv->acPipePath), "%s", pcPipePath);
#if !defined(_WIN32)
  (void)unlink(pcPipePath);
#endif
  if (0 != dm_pipe_init(dm_default_loop(), &pstSrv->stListen, 0))
  {
    return DM_IO;
  }
  dm_handle_set_data((dm_handle_st *)&pstSrv->stListen, pstSrv);
  if (0 != dm_pipe_bind(&pstSrv->stListen, pcPipePath))
  {
    dm_close((dm_handle_st *)&pstSrv->stListen, NULL);
    return DM_IO;
  }
  if (0 != dm_listen((dm_stream_st *)&pstSrv->stListen, 16, yw__srv_on_conn))
  {
    dm_close((dm_handle_st *)&pstSrv->stListen, NULL);
    return DM_IO;
  }
  return DM_SUCCESS;
}

static void yw__srv_stop(yw_test_srv_st *pstSrv)
{
  yw_test_conn_st *pstCur = pstSrv->pstConns;

  pstSrv->bNotifyDisconnect = DM_FALSE;
  while (NULL != pstCur)
  {
    yw_test_conn_st *pstNext = pstCur->pstNext;
    if (DM_FALSE == pstCur->bClosing)
    {
      pstCur->bClosing = DM_TRUE;
      dm_close((dm_handle_st *)&pstCur->stPipe, yw__srv_conn_close_cb);
    }
    pstCur = pstNext;
  }
  dm_close((dm_handle_st *)&pstSrv->stListen, NULL);
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
#if !defined(_WIN32)
  if ('\0' != pstSrv->acPipePath[0])
  {
    (void)unlink(pstSrv->acPipePath);
  }
#endif
  return;
}

/* ==================== TC-P2-002 .. TC-P2-006 ==================== */

typedef struct yw_cb_rec
{
  yw_test_srv_st *pstSrv;
  uint32 u32Called;
  int aiStatus[16];
  uint64 au64Tokens[16];
  uint32 u32ShutdownSent;
  uint32 u32AllStopped;
  int32 i32LastStateErr;
  yw_p2_state_et eLastState;
} yw_cb_rec_st;

static void yw__rec_ready_cb(dm_in int iStatus, dm_in uint64 u64Token, dm_io void *pvUser)
{
  yw_cb_rec_st *pstRec = (yw_cb_rec_st *)pvUser;
  if (pstRec->u32Called < 16u)
  {
    pstRec->aiStatus[pstRec->u32Called] = iStatus;
    pstRec->au64Tokens[pstRec->u32Called] = u64Token;
  }
  pstRec->u32Called++;
  return;
}

static void yw__rec_send_shutdown(dm_in yw_p2_slot_et eSlot, dm_in uint64 u64Token,
                                  dm_io void *pvUser)
{
  yw_cb_rec_st *pstRec = (yw_cb_rec_st *)pvUser;
  (void)eSlot;
  pstRec->u32ShutdownSent++;
  yw__srv_send_cmd(pstRec->pstSrv, u64Token, 'S');
  return;
}

static void yw__rec_state_changed(dm_in yw_p2_slot_et eSlot, dm_in yw_p2_state_et eState,
                                  dm_in int32 i32Err, dm_io void *pvUser)
{
  yw_cb_rec_st *pstRec = (yw_cb_rec_st *)pvUser;
  (void)eSlot;
  pstRec->eLastState = eState;
  pstRec->i32LastStateErr = i32Err;
  return;
}

static void yw__rec_all_stopped(dm_io void *pvUser)
{
  yw_cb_rec_st *pstRec = (yw_cb_rec_st *)pvUser;
  pstRec->u32AllStopped++;
  return;
}

static void yw__run_until(bool_t (*pfPred)(void *), void *pvArg, uint32 u32MaxMs)
{
  uint64 u64Deadline = dm_hrtime() + ((uint64)u32MaxMs * 1000000ULL);
  while (DM_FALSE == pfPred(pvArg))
  {
    (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
    if (DM_TRUE == pfPred(pvArg))
    {
      break;
    }
    if (dm_hrtime() >= u64Deadline)
    {
      break;
    }
    dm_sleep(2u);
  }
  return;
}

typedef struct yw_wait_pred
{
  const yw_cb_rec_st *pstRec;
  uint32 u32WantCalled;
  uint32 u32WantStopped;
} yw_wait_pred_st;

static bool_t yw__pred_wait_called(void *pvArg)
{
  const yw_wait_pred_st *pstP = (const yw_wait_pred_st *)pvArg;
  return (pstP->pstRec->u32Called >= pstP->u32WantCalled) ? DM_TRUE : DM_FALSE;
}

static bool_t yw__pred_wait_stopped(void *pvArg)
{
  const yw_wait_pred_st *pstP = (const yw_wait_pred_st *)pvArg;
  return (pstP->pstRec->u32AllStopped >= pstP->u32WantStopped) ? DM_TRUE : DM_FALSE;
}

static void yw__make_ipc_path(char *pcOut, size_t uCap, const char *pcSuffix)
{
#if defined(_WIN32)
  (void)snprintf(pcOut, uCap, "\\\\.\\pipe\\yw_p2_test_%lld_%s", (long long)yw__self_pid(),
                 pcSuffix);
#else
  (void)snprintf(pcOut, uCap, "/tmp/yw_p2_t_%lld_%s.sock", (long long)yw__self_pid(), pcSuffix);
#endif
  return;
}

/* TC-P2-002: 四态单飞并发合并（5 次并发 ensure 仅 spawn 1 次 + 同 token + 验签拦截） */
static void yw__test_tc_p2_002_singleflight(const char *pcExe, const char *pcSha)
{
  char acPipe[512];
  char acBadSha[65];
  yw_p2_sup_ops_st stOps;
  yw_cb_rec_st stRec;
  yw_p2_sup_t *pstSup = NULL;
  yw_test_srv_st stSrv;
  yw_p2_slot_cfg_st stCfg;
  const char *apcExtra[4] = {"--mock-worker", "--mode", "ok", NULL};
  yw_p2_state_et eSt = YW_P2_STATE_STOPPED;
  int64 i64Pid = 0;
  uint64 u64Tok = 0u;
  uint32 u32I = 0u;
  yw_wait_pred_st stPred;

  /* 核验错误 SHA-256 必须被 yw_plat_proc_verify_binary 拒绝 */
  memcpy(acBadSha, pcSha, 65u);
  acBadSha[0] = ('0' == acBadSha[0]) ? '1' : '0';
  YW_CHECK(DM_PERM == yw_plat_proc_verify_binary(pcExe, acBadSha));
  YW_CHECK(DM_SUCCESS == yw_plat_proc_verify_binary(pcExe, pcSha));

  yw__make_ipc_path(acPipe, sizeof(acPipe), "sf");
  memset(&stRec, 0, sizeof(stRec));
  memset(&stOps, 0, sizeof(stOps));
  stOps.pfOnSendShutdown = yw__rec_send_shutdown;
  stOps.pfOnStateChanged = yw__rec_state_changed;
  stOps.pfOnAllStopped = yw__rec_all_stopped;
  stOps.pvUser = &stRec;

  YW_CHECK(DM_SUCCESS == yw_p2_sup_create(acPipe, &stOps, &pstSup));
  YW_CHECK(DM_SUCCESS == yw__srv_start(&stSrv, acPipe, pstSup));
  stRec.pstSrv = &stSrv;
  stSrv.bRejectBadFirst = DM_TRUE;

  memset(&stCfg, 0, sizeof(stCfg));
  stCfg.pcBinPath = pcExe;
  stCfg.pcExpectedSha256Hex = pcSha;
  stCfg.ppcExtraArgs = apcExtra;
  YW_CHECK(DM_SUCCESS == yw_p2_sup_configure_slot(pstSup, YW_P2_SLOT_SHARE, &stCfg));

  /* 并发 5 次 ensure，单飞合并 */
  for (u32I = 0u; u32I < 5u; u32I++)
  {
    YW_CHECK(DM_SUCCESS == yw_p2_sup_ensure(pstSup, YW_P2_SLOT_SHARE, yw__rec_ready_cb, &stRec));
  }
  YW_CHECK(DM_SUCCESS == yw_p2_sup_get_state(pstSup, YW_P2_SLOT_SHARE, &eSt, &i64Pid, &u64Tok));
  YW_CHECK((YW_P2_STATE_STARTING == eSt) && (i64Pid > 0) && (0u == u64Tok));

  /* 补满 8 槽后第 9 个并发应返回 DM_BUSY */
  for (u32I = 0u; u32I < 3u; u32I++)
  {
    YW_CHECK(DM_SUCCESS == yw_p2_sup_ensure(pstSup, YW_P2_SLOT_SHARE, yw__rec_ready_cb, &stRec));
  }
  YW_CHECK(DM_BUSY == yw_p2_sup_ensure(pstSup, YW_P2_SLOT_SHARE, yw__rec_ready_cb, &stRec));

  stPred.pstRec = &stRec;
  stPred.u32WantCalled = 8u;
  stPred.u32WantStopped = 0u;
  yw__run_until(yw__pred_wait_called, &stPred, 3000u);

  YW_CHECK(1u == stSrv.u32HelloCount);
  YW_CHECK(DM_TRUE == stSrv.bBadTested);
  YW_CHECK(8u == stRec.u32Called);
  YW_CHECK(DM_SUCCESS == yw_p2_sup_get_state(pstSup, YW_P2_SLOT_SHARE, &eSt, &i64Pid, &u64Tok));
  YW_CHECK((YW_P2_STATE_READY == eSt) && (u64Tok > 0u));
  for (u32I = 0u; u32I < 8u; u32I++)
  {
    YW_CHECK(DM_OK == stRec.aiStatus[u32I]);
    YW_CHECK(u64Tok == stRec.au64Tokens[u32I]);
  }

  /* READY 态再次 ensure 立即同步回调同 token，绝不再 spawn */
  YW_CHECK(DM_SUCCESS == yw_p2_sup_ensure(pstSup, YW_P2_SLOT_SHARE, yw__rec_ready_cb, &stRec));
  YW_CHECK((9u == stRec.u32Called) && (u64Tok == stRec.au64Tokens[8]));
  YW_CHECK(1u == stSrv.u32HelloCount);

  /* stop_all 优雅停机并触发 pfOnAllStopped */
  yw_p2_sup_stop_all(pstSup);
  stPred.u32WantStopped = 1u;
  yw__run_until(yw__pred_wait_stopped, &stPred, 3000u);
  YW_CHECK(1u == stRec.u32ShutdownSent);
  YW_CHECK(1u == stRec.u32AllStopped);

  yw_p2_sup_destroy(pstSup);
  yw__srv_stop(&stSrv);
  return;
}

/* TC-P2-003: STOPPING -> STARTING 异步 dm_close 未完成时立刻重入，零 UAF / 零泄漏 */
static void yw__test_tc_p2_003_reenter_zero_uaf(const char *pcExe, const char *pcSha)
{
  char acPipe[512];
  yw_p2_sup_ops_st stOps;
  yw_cb_rec_st stRec;
  yw_p2_sup_t *pstSup = NULL;
  yw_test_srv_st stSrv;
  yw_p2_slot_cfg_st stCfg;
  const char *apcExtra[4] = {"--mock-worker", "--mode", "ok", NULL};
  yw_p2_state_et eSt = YW_P2_STATE_STOPPED;
  int64 i64Pid1 = 0;
  int64 i64Pid2 = 0;
  uint64 u64Tok1 = 0u;
  uint64 u64Tok2 = 0u;
  yw_wait_pred_st stPred;

  yw__make_ipc_path(acPipe, sizeof(acPipe), "reenter");
  memset(&stRec, 0, sizeof(stRec));
  memset(&stOps, 0, sizeof(stOps));
  stOps.pfOnSendShutdown = yw__rec_send_shutdown;
  stOps.pfOnStateChanged = yw__rec_state_changed;
  stOps.pfOnAllStopped = yw__rec_all_stopped;
  stOps.pvUser = &stRec;

  YW_CHECK(DM_SUCCESS == yw_p2_sup_create(acPipe, &stOps, &pstSup));
  YW_CHECK(DM_SUCCESS == yw__srv_start(&stSrv, acPipe, pstSup));
  stRec.pstSrv = &stSrv;

  memset(&stCfg, 0, sizeof(stCfg));
  stCfg.pcBinPath = pcExe;
  stCfg.pcExpectedSha256Hex = pcSha;
  stCfg.ppcExtraArgs = apcExtra;
  YW_CHECK(DM_SUCCESS == yw_p2_sup_configure_slot(pstSup, YW_P2_SLOT_SHARE, &stCfg));

  /* 第 1 次拉起到 READY */
  YW_CHECK(DM_SUCCESS == yw_p2_sup_ensure(pstSup, YW_P2_SLOT_SHARE, yw__rec_ready_cb, &stRec));
  stPred.pstRec = &stRec;
  stPred.u32WantCalled = 1u;
  stPred.u32WantStopped = 0u;
  yw__run_until(yw__pred_wait_called, &stPred, 3000u);
  YW_CHECK(DM_SUCCESS == yw_p2_sup_get_state(pstSup, YW_P2_SLOT_SHARE, &eSt, &i64Pid1, &u64Tok1));
  YW_CHECK((YW_P2_STATE_READY == eSt) && (i64Pid1 > 0) && (u64Tok1 > 0u));

  /* 立刻 stop 进入 STOPPING，在异步 dm_close 尚未完成时紧接着再次 ensure！ */
  YW_CHECK(DM_SUCCESS == yw_p2_sup_stop(pstSup, YW_P2_SLOT_SHARE));
  YW_CHECK(DM_SUCCESS == yw_p2_sup_get_state(pstSup, YW_P2_SLOT_SHARE, &eSt, NULL, NULL));
  YW_CHECK(YW_P2_STATE_STOPPING == eSt);

  YW_CHECK(DM_SUCCESS == yw_p2_sup_ensure(pstSup, YW_P2_SLOT_SHARE, yw__rec_ready_cb, &stRec));
  YW_CHECK(DM_SUCCESS == yw_p2_sup_get_state(pstSup, YW_P2_SLOT_SHARE, &eSt, &i64Pid2, NULL));
  YW_CHECK((YW_P2_STATE_STARTING == eSt) && (i64Pid2 > 0) && (i64Pid2 != i64Pid1));

  stPred.u32WantCalled = 2u;
  yw__run_until(yw__pred_wait_called, &stPred, 3000u);
  YW_CHECK(2u == stRec.u32Called);
  YW_CHECK(DM_OK == stRec.aiStatus[1]);
  YW_CHECK(DM_SUCCESS == yw_p2_sup_get_state(pstSup, YW_P2_SLOT_SHARE, &eSt, &i64Pid2, &u64Tok2));
  YW_CHECK((YW_P2_STATE_READY == eSt) && (u64Tok2 > 0u) && (u64Tok2 != u64Tok1));

  yw_p2_sup_stop_all(pstSup);
  stPred.u32WantStopped = 1u;
  yw__run_until(yw__pred_wait_stopped, &stPred, 3000u);
  YW_CHECK(1u == stRec.u32AllStopped);

  yw_p2_sup_destroy(pstSup);
  yw__srv_stop(&stSrv);
  return;
}

/* TC-P2-004: 防双开 dm_flock 抢锁失败返回专用退码 42，不计入异常崩溃熔断 */
static void yw__test_tc_p2_004_lock_busy_42(const char *pcExe, const char *pcSha)
{
  char acLockPath[512];
  char acPipe[512];
  dm_flock_t *pstHeldLock = NULL;
  yw_p2_sup_ops_st stOps;
  yw_cb_rec_st stRec;
  yw_p2_sup_t *pstSup = NULL;
  yw_test_srv_st stSrv;
  yw_p2_slot_cfg_st stCfg;
  const char *apcLockArgs[6];
  const char *apcOkArgs[4] = {"--mock-worker", "--mode", "ok", NULL};
  yw_wait_pred_st stPred;
  uint32 u32I = 0u;

  (void)snprintf(acLockPath, sizeof(acLockPath), "/tmp/yw_p2_lock_%lld.lock",
                 (long long)yw__self_pid());
  yw__make_ipc_path(acPipe, sizeof(acPipe), "lock42");

  YW_CHECK(DM_OK == dm_flock_open(acLockPath, &pstHeldLock));
  YW_CHECK(DM_OK == dm_flock_try_lock(pstHeldLock, DM_FLOCK_EXCLUSIVE));
  YW_CHECK(DM_OK == dm_flock_write_info(pstHeldLock, "holder\n"));

  memset(&stRec, 0, sizeof(stRec));
  memset(&stOps, 0, sizeof(stOps));
  stOps.pfOnSendShutdown = yw__rec_send_shutdown;
  stOps.pfOnStateChanged = yw__rec_state_changed;
  stOps.pfOnAllStopped = yw__rec_all_stopped;
  stOps.pvUser = &stRec;

  YW_CHECK(DM_SUCCESS == yw_p2_sup_create(acPipe, &stOps, &pstSup));
  YW_CHECK(DM_SUCCESS == yw__srv_start(&stSrv, acPipe, pstSup));
  stRec.pstSrv = &stSrv;

  apcLockArgs[0] = "--mock-worker";
  apcLockArgs[1] = "--mode";
  apcLockArgs[2] = "lock";
  apcLockArgs[3] = "--lock-file";
  apcLockArgs[4] = acLockPath;
  apcLockArgs[5] = NULL;

  memset(&stCfg, 0, sizeof(stCfg));
  stCfg.pcBinPath = pcExe;
  stCfg.pcExpectedSha256Hex = pcSha;
  stCfg.ppcExtraArgs = apcLockArgs;
  YW_CHECK(DM_SUCCESS == yw_p2_sup_configure_slot(pstSup, YW_P2_SLOT_CAPTURE, &stCfg));

  /* 连续 4 次退码 42（超过崩溃阈值 3 次），绝不可触发崩溃熔断 */
  for (u32I = 0u; u32I < 4u; u32I++)
  {
    YW_CHECK(DM_SUCCESS == yw_p2_sup_ensure(pstSup, YW_P2_SLOT_CAPTURE, yw__rec_ready_cb, &stRec));
    stPred.pstRec = &stRec;
    stPred.u32WantCalled = u32I + 1u;
    stPred.u32WantStopped = 0u;
    yw__run_until(yw__pred_wait_called, &stPred, 3000u);
    YW_CHECK((u32I + 1u) == stRec.u32Called);
    YW_CHECK(DM_BUSY == stRec.aiStatus[u32I]);
  }

  /* 第 5 次改回正常模式无需 reset 即可直接拉起，证明退码 42 未触发熔断 */
  dm_flock_close(pstHeldLock);
  stCfg.ppcExtraArgs = apcOkArgs;
  YW_CHECK(DM_SUCCESS == yw_p2_sup_configure_slot(pstSup, YW_P2_SLOT_CAPTURE, &stCfg));
  YW_CHECK(DM_SUCCESS == yw_p2_sup_ensure(pstSup, YW_P2_SLOT_CAPTURE, yw__rec_ready_cb, &stRec));
  stPred.u32WantCalled = 5u;
  yw__run_until(yw__pred_wait_called, &stPred, 3000u);
  YW_CHECK((5u == stRec.u32Called) && (DM_OK == stRec.aiStatus[4]));

  yw_p2_sup_stop_all(pstSup);
  stPred.u32WantStopped = 1u;
  yw__run_until(yw__pred_wait_stopped, &stPred, 3000u);
  yw_p2_sup_destroy(pstSup);
  yw__srv_stop(&stSrv);
#if !defined(_WIN32)
  (void)unlink(acLockPath);
#endif
  return;
}

/* TC-P2-005: 60s 内 3 次异常退出触发 YW_ERR_P2_CRASH_LIMIT 与手动清零恢复 */
static void yw__test_tc_p2_005_crash_circuit(const char *pcExe, const char *pcSha)
{
  char acPipe[512];
  yw_p2_sup_ops_st stOps;
  yw_cb_rec_st stRec;
  yw_p2_sup_t *pstSup = NULL;
  yw_test_srv_st stSrv;
  yw_p2_slot_cfg_st stCfg;
  const char *apcCrashArgs[4] = {"--mock-worker", "--mode", "crash", NULL};
  const char *apcOkArgs[4] = {"--mock-worker", "--mode", "ok", NULL};
  yw_wait_pred_st stPred;
  uint32 u32I = 0u;

  yw__make_ipc_path(acPipe, sizeof(acPipe), "crash");
  memset(&stRec, 0, sizeof(stRec));
  memset(&stOps, 0, sizeof(stOps));
  stOps.pfOnSendShutdown = yw__rec_send_shutdown;
  stOps.pfOnStateChanged = yw__rec_state_changed;
  stOps.pfOnAllStopped = yw__rec_all_stopped;
  stOps.pvUser = &stRec;

  YW_CHECK(DM_SUCCESS == yw_p2_sup_create(acPipe, &stOps, &pstSup));
  YW_CHECK(DM_SUCCESS == yw__srv_start(&stSrv, acPipe, pstSup));
  stRec.pstSrv = &stSrv;

  memset(&stCfg, 0, sizeof(stCfg));
  stCfg.pcBinPath = pcExe;
  stCfg.pcExpectedSha256Hex = pcSha;
  stCfg.ppcExtraArgs = apcCrashArgs;
  YW_CHECK(DM_SUCCESS == yw_p2_sup_configure_slot(pstSup, YW_P2_SLOT_CAPTURE, &stCfg));

  for (u32I = 0u; u32I < 3u; u32I++)
  {
    YW_CHECK(DM_SUCCESS == yw_p2_sup_ensure(pstSup, YW_P2_SLOT_CAPTURE, yw__rec_ready_cb, &stRec));
    stPred.pstRec = &stRec;
    stPred.u32WantCalled = u32I + 1u;
    stPred.u32WantStopped = 0u;
    yw__run_until(yw__pred_wait_called, &stPred, 3000u);
    YW_CHECK((u32I + 1u) == stRec.u32Called);
  }
  YW_CHECK(YW_ERR_P2_SPAWN_FAIL == stRec.aiStatus[0]);
  YW_CHECK(YW_ERR_P2_SPAWN_FAIL == stRec.aiStatus[1]);
  YW_CHECK(YW_ERR_P2_CRASH_LIMIT == stRec.aiStatus[2]);

  /* 熔断后再次自动 ensure 立即返回 YW_ERR_P2_CRASH_LIMIT，不再 spawn */
  YW_CHECK(YW_ERR_P2_CRASH_LIMIT ==
           yw_p2_sup_ensure(pstSup, YW_P2_SLOT_CAPTURE, yw__rec_ready_cb, &stRec));
  YW_CHECK(3u == stRec.u32Called);

  /* 用户手动重触发清零后恢复拉起 */
  YW_CHECK(DM_SUCCESS == yw_p2_sup_reset_crash_limit(pstSup, YW_P2_SLOT_CAPTURE));
  stCfg.ppcExtraArgs = apcOkArgs;
  YW_CHECK(DM_SUCCESS == yw_p2_sup_configure_slot(pstSup, YW_P2_SLOT_CAPTURE, &stCfg));
  YW_CHECK(DM_SUCCESS == yw_p2_sup_ensure(pstSup, YW_P2_SLOT_CAPTURE, yw__rec_ready_cb, &stRec));
  stPred.u32WantCalled = 4u;
  yw__run_until(yw__pred_wait_called, &stPred, 3000u);
  YW_CHECK((4u == stRec.u32Called) && (DM_OK == stRec.aiStatus[3]));

  yw_p2_sup_stop_all(pstSup);
  stPred.u32WantStopped = 1u;
  yw__run_until(yw__pred_wait_stopped, &stPred, 3000u);
  yw_p2_sup_destroy(pstSup);
  yw__srv_stop(&stSrv);
  return;
}

/* TC-P2-006: SIGKILL 杀掉模拟父进程后，子进程 <= 300ms 内自动退出零孤儿 */
static void yw__test_tc_p2_006_hard_parent_death(const char *pcExe)
{
#if defined(_WIN32)
  (void)pcExe;
  return;
#else
  char acReadyFile[512];
  yw_plat_proc_opt_st stOpt;
  yw_plat_pipe_proc_t *pstParent = NULL;
  const char *apcArgs[5];
  int64 i64ParentPid = 0;
  int64 i64ChildPid = 0;
  uint64 u64WaitStart = 0u;
  uint64 u64KillNs = 0u;
  uint64 u64ElapsedMs = 9999u;
  bool_t bChildDead = DM_FALSE;

  (void)snprintf(acReadyFile, sizeof(acReadyFile), "/tmp/yw_p2_wd_pid_%lld.txt",
                 (long long)yw__self_pid());
  (void)unlink(acReadyFile);

  apcArgs[0] = pcExe;
  apcArgs[1] = "--mock-parent";
  apcArgs[2] = "--ready-file";
  apcArgs[3] = acReadyFile;
  apcArgs[4] = NULL;

  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pcExePath = pcExe;
  stOpt.ppcArgv = apcArgs;
  stOpt.bKillWithParent = DM_FALSE;
  stOpt.bRedirectNull = DM_TRUE;
  stOpt.iWatchdogChildFd = -1;

  YW_CHECK(DM_SUCCESS == yw_plat_pipe_proc_spawn(&stOpt, &pstParent));
  if (NULL == pstParent)
  {
    return;
  }
  YW_CHECK(DM_SUCCESS == yw_plat_pipe_proc_pid(pstParent, &i64ParentPid));

  /* 等待孙进程读完 16B Nonce、启动看门狗并写出 PID 文件 */
  u64WaitStart = dm_hrtime();
  while ((dm_hrtime() - u64WaitStart) < 3000000000ULL)
  {
    FILE *pstFp = fopen(acReadyFile, "rb");
    if (NULL != pstFp)
    {
      char acBuf[64];
      size_t uRd = fread(acBuf, 1u, sizeof(acBuf) - 1u, pstFp);
      (void)fclose(pstFp);
      if (uRd > 0u)
      {
        acBuf[uRd] = '\0';
        i64ChildPid = (int64)strtoll(acBuf, NULL, 10);
        if (i64ChildPid > 1)
        {
          break;
        }
      }
    }
    dm_sleep(10u);
  }
  YW_CHECK((i64ChildPid > 1) && (0 == kill((pid_t)i64ChildPid, 0)));

  /* SIGKILL 直接强杀模拟父进程，测试子进程硬父亡 <= 300ms 自动退出 */
  u64KillNs = dm_hrtime();
  (void)kill((pid_t)i64ParentPid, SIGKILL);
  {
    int iStat = 0;
    (void)waitpid((pid_t)i64ParentPid, &iStat, 0);
  }

  while ((dm_hrtime() - u64KillNs) < 1000000000ULL)
  {
    if ((0 != kill((pid_t)i64ChildPid, 0)) && (ESRCH == errno))
    {
      u64ElapsedMs = (dm_hrtime() - u64KillNs) / 1000000ULL;
      bChildDead = DM_TRUE;
      break;
    }
    dm_sleep(5u);
  }
  if (DM_FALSE == bChildDead)
  {
    (void)kill((pid_t)i64ChildPid, SIGKILL);
  }
  (void)fprintf(stderr, "[TC-P2-006] child pid=%lld exited after parent SIGKILL in %llu ms\n",
                (long long)i64ChildPid, (unsigned long long)u64ElapsedMs);
  YW_CHECK((DM_TRUE == bChildDead) && (u64ElapsedMs <= 300u));

  yw_plat_pipe_proc_destroy(pstParent);
  (void)unlink(acReadyFile);
  return;
#endif
}

static bool_t yw__pred_sup_inactive(void *pvArg)
{
  const yw_p2_sup_t *pstSup = (const yw_p2_sup_t *)pvArg;
  return (DM_FALSE == yw_p2_sup_has_active(pstSup)) ? DM_TRUE : DM_FALSE;
}

/* 覆盖 P0-1(优雅停机不提前杀管 + on_disconnect 不误杀)、P1-3(STOPPING->spawn fail) 与
 * P2-2(握手超时) */
static void yw__test_tc_p2_graceful_and_timeout(const char *pcExe, const char *pcSha)
{
  char acPipe[512];
  char acBadSha[65];
  yw_p2_sup_ops_st stOps;
  yw_cb_rec_st stRec;
  yw_p2_sup_t *pstSup = NULL;
  yw_test_srv_st stSrv;
  yw_p2_slot_cfg_st stCfg;
  const char *apcNoHelloArgs[4] = {"--mock-worker", "--mode", "no-hello", NULL};
  const char *apcIgnArgs[4] = {"--mock-worker", "--mode", "ignore-shutdown", NULL};
  const char *apcDiscArgs[4] = {"--mock-worker", "--mode", "clean-disc", NULL};
  yw_p2_state_et eSt = YW_P2_STATE_STOPPED;
  uint64 u64Tok = 0u;
  yw_wait_pred_st stPred;

  yw__make_ipc_path(acPipe, sizeof(acPipe), "grace");
  memset(&stRec, 0, sizeof(stRec));
  memset(&stOps, 0, sizeof(stOps));
  stOps.pfOnSendShutdown = yw__rec_send_shutdown;
  stOps.pfOnStateChanged = yw__rec_state_changed;
  stOps.pfOnAllStopped = yw__rec_all_stopped;
  stOps.pvUser = &stRec;

  YW_CHECK(DM_SUCCESS == yw_p2_sup_create(acPipe, &stOps, &pstSup));
  YW_CHECK(DM_FALSE == yw_p2_sup_has_active(pstSup));
  YW_CHECK(DM_SUCCESS == yw__srv_start(&stSrv, acPipe, pstSup));
  stRec.pstSrv = &stSrv;

  /* 1) P2-2: 握手超时（150ms）返回 YW_ERR_P2_HANDSHAKE_TIMEOUT 并强杀清理 */
  memset(&stCfg, 0, sizeof(stCfg));
  stCfg.pcBinPath = pcExe;
  stCfg.pcExpectedSha256Hex = pcSha;
  stCfg.ppcExtraArgs = apcNoHelloArgs;
  stCfg.u32StartTimeoutMs = 150u;
  stCfg.u32StopTimeoutMs = 200u;
  YW_CHECK(DM_SUCCESS == yw_p2_sup_configure_slot(pstSup, YW_P2_SLOT_CAPTURE, &stCfg));
  YW_CHECK(DM_SUCCESS == yw_p2_sup_ensure(pstSup, YW_P2_SLOT_CAPTURE, yw__rec_ready_cb, &stRec));
  YW_CHECK(DM_TRUE == yw_p2_sup_has_active(pstSup));

  stPred.pstRec = &stRec;
  stPred.u32WantCalled = 1u;
  stPred.u32WantStopped = 0u;
  yw__run_until(yw__pred_wait_called, &stPred, 2000u);
  YW_CHECK((1u == stRec.u32Called) && (YW_ERR_P2_HANDSHAKE_TIMEOUT == stRec.aiStatus[0]));
  yw__run_until(yw__pred_sup_inactive, pstSup, 2000u);
  YW_CHECK(DM_FALSE == yw_p2_sup_has_active(pstSup));
  YW_CHECK(DM_SUCCESS == yw_p2_sup_reset_crash_limit(pstSup, YW_P2_SLOT_CAPTURE));

  /* 2) P0-1: READY 态 stop() 严禁提前关 stWdPipe 秒杀，须待 180ms 强杀超时兜底 */
  stCfg.ppcExtraArgs = apcIgnArgs;
  stCfg.u32StartTimeoutMs = 3000u;
  stCfg.u32StopTimeoutMs = 180u;
  YW_CHECK(DM_SUCCESS == yw_p2_sup_configure_slot(pstSup, YW_P2_SLOT_SHARE, &stCfg));
  YW_CHECK(DM_SUCCESS == yw_p2_sup_ensure(pstSup, YW_P2_SLOT_SHARE, yw__rec_ready_cb, &stRec));
  stPred.u32WantCalled = 2u;
  yw__run_until(yw__pred_wait_called, &stPred, 3000u);
  YW_CHECK((2u == stRec.u32Called) && (DM_OK == stRec.aiStatus[1]));

  YW_CHECK(DM_SUCCESS == yw_p2_sup_stop(pstSup, YW_P2_SLOT_SHARE));
  dm_sleep(60u);
  (void)dm_run(dm_default_loop(), DM_RUN_NOWAIT);
  YW_CHECK(DM_SUCCESS == yw_p2_sup_get_state(pstSup, YW_P2_SLOT_SHARE, &eSt, NULL, NULL));
  /* 60ms < 180ms：进程仍处于 STOPPING，证明 stWdPipe 未被提前关闭触发看门狗秒杀 */
  YW_CHECK((YW_P2_STATE_STOPPING == eSt) && (DM_TRUE == yw_p2_sup_has_active(pstSup)));
  yw__run_until(yw__pred_sup_inactive, pstSup, 2000u);
  YW_CHECK(DM_FALSE == yw_p2_sup_has_active(pstSup));

  /* 3) P0-1: on_disconnect() 严禁提前关管，允许热池进程先断 IPC 40ms 后正常 exit(0) 不计崩溃 */
  stSrv.bNotifyDisconnect = DM_TRUE;
  stCfg.ppcExtraArgs = apcDiscArgs;
  stCfg.u32StopTimeoutMs = YW_P2_STOP_TIMEOUT_MS;
  YW_CHECK(DM_SUCCESS == yw_p2_sup_configure_slot(pstSup, YW_P2_SLOT_CAPTURE, &stCfg));
  YW_CHECK(DM_SUCCESS == yw_p2_sup_ensure(pstSup, YW_P2_SLOT_CAPTURE, yw__rec_ready_cb, &stRec));
  stPred.u32WantCalled = 3u;
  yw__run_until(yw__pred_wait_called, &stPred, 3000u);
  YW_CHECK((3u == stRec.u32Called) && (DM_OK == stRec.aiStatus[2]));
  u64Tok = stRec.au64Tokens[2];
  yw__srv_send_cmd(&stSrv, u64Tok, 'D');
  yw__run_until(yw__pred_sup_inactive, pstSup, 3000u);
  YW_CHECK(DM_FALSE == yw_p2_sup_has_active(pstSup));
  YW_CHECK((YW_P2_STATE_STOPPED == stRec.eLastState) && (DM_OK == stRec.i32LastStateErr));
  stSrv.bNotifyDisconnect = DM_FALSE;

  /* 4) P1-3: STOPPING 态脱槽重拉失败时，仍须触发状态通知且保留旧实例强杀定时器 */
  stCfg.ppcExtraArgs = apcIgnArgs;
  stCfg.u32StopTimeoutMs = 150u;
  YW_CHECK(DM_SUCCESS == yw_p2_sup_configure_slot(pstSup, YW_P2_SLOT_SHARE, &stCfg));
  YW_CHECK(DM_SUCCESS == yw_p2_sup_ensure(pstSup, YW_P2_SLOT_SHARE, yw__rec_ready_cb, &stRec));
  stPred.u32WantCalled = 4u;
  yw__run_until(yw__pred_wait_called, &stPred, 3000u);
  YW_CHECK((4u == stRec.u32Called) && (DM_OK == stRec.aiStatus[3]));
  YW_CHECK(DM_SUCCESS == yw_p2_sup_stop(pstSup, YW_P2_SLOT_SHARE));

  memcpy(acBadSha, pcSha, 65u);
  acBadSha[0] = ('0' == acBadSha[0]) ? '1' : '0';
  stCfg.pcExpectedSha256Hex = acBadSha;
  YW_CHECK(DM_SUCCESS == yw_p2_sup_configure_slot(pstSup, YW_P2_SLOT_SHARE, &stCfg));
  YW_CHECK(YW_ERR_P2_SPAWN_FAIL ==
           yw_p2_sup_ensure(pstSup, YW_P2_SLOT_SHARE, yw__rec_ready_cb, &stRec));
  YW_CHECK((YW_P2_STATE_STOPPED == stRec.eLastState) &&
           (YW_ERR_P2_SPAWN_FAIL == stRec.i32LastStateErr));
  YW_CHECK(DM_TRUE == yw_p2_sup_has_active(pstSup));
  yw__run_until(yw__pred_sup_inactive, pstSup, 2000u);
  YW_CHECK(DM_FALSE == yw_p2_sup_has_active(pstSup));

  yw_p2_sup_destroy(pstSup);
  yw__srv_stop(&stSrv);
  return;
}

/* #473 (BF-425): 自编译同目录子进程安全放行 + 异目录/非法路径/软链硬拒绝 */
static void yw__test_verify_binary_policy(const char *pcExe, const char *pcSha)
{
  char acTmpDir[512];
  char acForeign[640];
  char acBadSha[65];
  static const char s_acFake[] = "#!/bin/sh\necho foreign\n";
#if defined(_WIN32)
  const char *pcTmp = getenv("TEMP");
#endif

  /* 1) 显式 SHA-256 严格匹配与篡改拒载 */
  memcpy(acBadSha, pcSha, 65u);
  acBadSha[0] = ('0' == acBadSha[0]) ? '1' : '0';
  YW_CHECK(DM_SUCCESS == yw_plat_proc_verify_binary(pcExe, pcSha));
  YW_CHECK(DM_PERM == yw_plat_proc_verify_binary(pcExe, acBadSha));

  /* 2) 同目录自编译可执行文件（macOS 签发 / Win & Linux 同目录安全策略）应通过 */
  YW_CHECK(DM_SUCCESS == yw_plat_proc_verify_binary(pcExe, NULL));

  /* 3) 异目录未签名普通文件必须硬拒绝 DM_PERM */
#if defined(_WIN32)
  (void)snprintf(acTmpDir, sizeof(acTmpDir), "%s\\yw_p2_verify_%lld",
                 ((NULL != pcTmp) && ('\0' != pcTmp[0])) ? pcTmp : ".", (long long)yw__self_pid());
  (void)snprintf(acForeign, sizeof(acForeign), "%s\\foreign_worker.exe", acTmpDir);
#else
  (void)snprintf(acTmpDir, sizeof(acTmpDir), "/tmp/yw_p2_verify_%lld", (long long)yw__self_pid());
  (void)snprintf(acForeign, sizeof(acForeign), "%s/foreign_worker", acTmpDir);
#endif
  (void)dm_fs_rm_rf(acTmpDir);
  YW_CHECK(DM_OK == dm_fs_mkdir_p(acTmpDir, 0700));
  YW_CHECK(DM_OK == dm_fs_write_atomic(acForeign, s_acFake, sizeof(s_acFake) - 1u, 0700));
  YW_CHECK(DM_PERM == yw_plat_proc_verify_binary(acForeign, NULL));
  /* 4) 非存在路径与软链必须硬拒绝 */
  YW_CHECK(DM_SUCCESS != yw_plat_proc_verify_binary("/nonexistent/yiwei_worker_bin", NULL));
#if !defined(_WIN32)
  {
    char acLink[640];
    (void)snprintf(acLink, sizeof(acLink), "%s/link_to_self", acTmpDir);
    YW_CHECK(0 == symlink(pcExe, acLink));
    YW_CHECK(DM_SUCCESS != yw_plat_proc_verify_binary(acLink, NULL));
  }
#endif
  (void)dm_fs_rm_rf(acTmpDir);
  return;
}

int main(int argc, char **argv)
{
  char acSelfExe[1024];
  char acSelfSha[65];
  dm_mem_tag_stat_st stStat;
  int iI = 0;

  for (iI = 1; iI < argc; iI++)
  {
    if (0 == strcmp(argv[iI], "--mock-worker"))
    {
      return yw__run_mock_worker(argc, argv);
    }
    if (0 == strcmp(argv[iI], "--mock-parent"))
    {
      return yw__run_mock_parent(argc, argv);
    }
  }

  dm_mem_tag_init();
  YW_CHECK(DM_SUCCESS == yw_plat_proc_exe_path(acSelfExe, sizeof(acSelfExe)));
  YW_CHECK(DM_SUCCESS == yw_plat_proc_sha256_file_safe(acSelfExe, NULL, acSelfSha));

  yw__test_verify_binary_policy(acSelfExe, acSelfSha);
  yw__test_tc_p2_002_singleflight(acSelfExe, acSelfSha);
  yw__test_tc_p2_003_reenter_zero_uaf(acSelfExe, acSelfSha);
  yw__test_tc_p2_004_lock_busy_42(acSelfExe, acSelfSha);
  yw__test_tc_p2_005_crash_circuit(acSelfExe, acSelfSha);
  yw__test_tc_p2_graceful_and_timeout(acSelfExe, acSelfSha);
  yw__test_tc_p2_006_hard_parent_death(acSelfExe);

  /* 排空残余 libuv close 回调后校验 YW_MEM_TAG_P2 零泄漏 */
  (void)dm_run(dm_default_loop(), DM_RUN_DEFAULT);
  memset(&stStat, 0, sizeof(stStat));
  dm_mem_tag_stat(YW_MEM_TAG_P2, &stStat);
  YW_CHECK(0u == stStat.u64LiveBlocks);
  YW_CHECK(0u == dm_mem_bad_free_count());
  dm_mem_trim();

  (void)fprintf(stderr, "==== test_p2_sup: %d passed, %d failed ====\n", g_iPass, g_iFail);
  return (g_iFail > 0) ? 1 : 0;
}
