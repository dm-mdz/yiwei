/**
 ******************************************************************************
 * @file    test_shell_ipc.c
 * @brief   外壳公共短超时 IPC 状态机全链路真实 UDS Socket 验收测试（零 libdm / 零 libuv 链接）。
 *
 * 覆盖场景（doubles=none，全真实本地 AF_UNIX Socket + 真实 yiwei_d 子进程）：
 *   1. 对接真实 yiwei_d 守护进程完成 SYNC_SNAPSHOT / KEY_EVENT / SELECT_CAND 全链路往返；
 *   2. >4 KB (16 KB) 大载荷堆路径无截断往返 + 超 1 MB 恶意帧拒收；
 *   3. 在途 NOTIFY 延迟派发（call 返回前 0 回调，pump_notify 顺序派发）+ 空闲主动 poll 收取；
 *   4. 共享 80 ms 截止时间（含写 50ms + 读 50ms 共享超时）+ dm_plug_request_cancel 防迟到串包；
 *   5. 连续 2 次超时进 Fail-Open（<1 ms 立即降级）、0.5s->1s->2s->4s->5s 指数退避、恢复自动退出；
 *   6. 链接层物理验证：本测试目标仅链 yw_shell_ipc -> dm_plug_static，0 dm_static / 0 libuv / 0
 * librime。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_shell_ipc.h"
#include "yw_shell_p1.h"
#include "yw_shell_remote_asr.h"
#include "yw_ipc_proto.h"
#include <dm/frame.h>
#include <dm/tlv.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int g_iPass = 0;
static int g_iFail = 0;

static void t_check(const char *pcName, int iOk)
{
  if (0 != iOk)
  {
    g_iPass++;
  }
  else
  {
    g_iFail++;
    fprintf(stderr, "FAIL: %s\n", pcName);
  }
  return;
}

static uint64 t_real_mono_ms(void)
{
  struct timespec stTs;

  memset(&stTs, 0, sizeof(stTs));
  (void)clock_gettime(CLOCK_MONOTONIC, &stTs);
  return ((uint64)stTs.tv_sec * 1000u) + ((uint64)stTs.tv_nsec / 1000000u);
}

static void t_sleep_ms(uint32 u32Ms)
{
  struct timespec stReq;

  stReq.tv_sec = (time_t)(u32Ms / 1000u);
  stReq.tv_nsec = (long)((u32Ms % 1000u) * 1000000u);
  while ((-1 == nanosleep(&stReq, &stReq)) && (EINTR == errno))
  {
  }
  return;
}

/* ==========================================================================
 * 真实 POSIX 非阻塞 AF_UNIX UDS 客户端适配器（参考三端 macOS/Linux 外壳实现）
 * ========================================================================== */

typedef struct t_uds_io
{
  int iFd;
  uint32 u32InjectWriteDelayMs; /* 仅用于共享截止时间测试：模拟写管道阻塞耗时 */
  int bUseFakeClock;
  uint64 u64FakeNowMs;
  uint32 u32ConnectCalls;
} t_uds_io_st;

static uint64 t_uds_mono_ms(dm_io void *pvOs)
{
  t_uds_io_st *pstUds = (t_uds_io_st *)pvOs;

  if ((NULL != pstUds) && (0 != pstUds->bUseFakeClock))
  {
    return pstUds->u64FakeNowMs;
  }
  return t_real_mono_ms();
}

static void t_uds_close(dm_io void *pvOs)
{
  t_uds_io_st *pstUds = (t_uds_io_st *)pvOs;

  if ((NULL != pstUds) && (pstUds->iFd >= 0))
  {
    (void)close(pstUds->iFd);
    pstUds->iFd = -1;
  }
  return;
}

static int t_uds_connect(dm_io void *pvOs, dm_in const char *pcEndpoint, dm_in uint32 u32TimeoutMs)
{
  t_uds_io_st *pstUds = (t_uds_io_st *)pvOs;
  struct sockaddr_un stAddr;
  int iFd = -1;
  int iFlags = 0;
  int iRc = 0;

  if ((NULL == pstUds) || (NULL == pcEndpoint))
  {
    return DM_PLUG_ERR_ARG;
  }
  pstUds->u32ConnectCalls++;
  t_uds_close(pvOs);

  if (strlen(pcEndpoint) >= sizeof(stAddr.sun_path))
  {
    return DM_PLUG_ERR_ARG;
  }
  iFd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (iFd < 0)
  {
    return DM_PLUG_ERR_NOT_CON;
  }
#ifdef SO_NOSIGPIPE
  {
    int iOne = 1;
    (void)setsockopt(iFd, SOL_SOCKET, SO_NOSIGPIPE, &iOne, sizeof(iOne));
  }
#endif
  iFlags = fcntl(iFd, F_GETFL, 0);
  if ((iFlags < 0) || (0 != fcntl(iFd, F_SETFL, iFlags | O_NONBLOCK)))
  {
    (void)close(iFd);
    return DM_PLUG_ERR_NOT_CON;
  }

  memset(&stAddr, 0, sizeof(stAddr));
  stAddr.sun_family = AF_UNIX;
  memcpy(stAddr.sun_path, pcEndpoint, strlen(pcEndpoint) + 1u);

  iRc = connect(iFd, (const struct sockaddr *)&stAddr, (socklen_t)sizeof(stAddr));
  if (0 != iRc)
  {
    if ((EINPROGRESS != errno) && (EAGAIN != errno))
    {
      (void)close(iFd);
      return DM_PLUG_ERR_NOT_CON;
    }
    {
      struct pollfd stPfd;
      int iSoErr = 0;
      socklen_t uSoLen = (socklen_t)sizeof(iSoErr);
      stPfd.fd = iFd;
      stPfd.events = POLLOUT;
      stPfd.revents = 0;
      iRc = poll(&stPfd, 1, (int)u32TimeoutMs);
      if (0 == iRc)
      {
        (void)close(iFd);
        return DM_PLUG_ERR_TIMEOUT;
      }
      if ((iRc < 0) || (0 != getsockopt(iFd, SOL_SOCKET, SO_ERROR, &iSoErr, &uSoLen)) ||
          (0 != iSoErr))
      {
        (void)close(iFd);
        return DM_PLUG_ERR_NOT_CON;
      }
    }
  }
  pstUds->iFd = iFd;
  return DM_PLUG_OK;
}

static int t_uds_write_all(dm_io void *pvOs, dm_in const yw_shell_write_io_st *pstW)
{
  t_uds_io_st *pstUds = (t_uds_io_st *)pvOs;
  uint64 u64StartMs = t_uds_mono_ms(pvOs);
  size_t uHeadOff = 0u;
  size_t uBodyOff = 0u;

  if ((NULL == pstUds) || (pstUds->iFd < 0) || (NULL == pstW))
  {
    return DM_PLUG_ERR_NOT_CON;
  }
  if (pstUds->u32InjectWriteDelayMs > 0u)
  {
    if (pstUds->u32InjectWriteDelayMs >= pstW->u32TimeoutMs)
    {
      t_sleep_ms(pstW->u32TimeoutMs);
      return DM_PLUG_ERR_TIMEOUT;
    }
    t_sleep_ms(pstUds->u32InjectWriteDelayMs);
  }

  while ((uHeadOff < pstW->uHeadLen) || (uBodyOff < pstW->uBodyLen))
  {
    struct iovec astIov[2];
    int iNiov = 0;
    ssize_t iWritten = 0;

    if (uHeadOff < pstW->uHeadLen)
    {
      astIov[iNiov].iov_base = (void *)((const uint8 *)pstW->pvHead + uHeadOff);
      astIov[iNiov].iov_len = pstW->uHeadLen - uHeadOff;
      iNiov++;
    }
    if (uBodyOff < pstW->uBodyLen)
    {
      astIov[iNiov].iov_base = (void *)((const uint8 *)pstW->pvBody + uBodyOff);
      astIov[iNiov].iov_len = pstW->uBodyLen - uBodyOff;
      iNiov++;
    }

    iWritten = writev(pstUds->iFd, astIov, iNiov);
    if (iWritten > 0)
    {
      size_t uAdv = (size_t)iWritten;
      if (uHeadOff < pstW->uHeadLen)
      {
        size_t uHRem = pstW->uHeadLen - uHeadOff;
        size_t uTake = (uAdv < uHRem) ? uAdv : uHRem;
        uHeadOff += uTake;
        uAdv -= uTake;
      }
      uBodyOff += uAdv;
      continue;
    }
    if ((iWritten < 0) && (EINTR == errno))
    {
      continue;
    }
    if ((iWritten < 0) && ((EAGAIN == errno) || (EWOULDBLOCK == errno)))
    {
      uint64 u64Elapsed = t_uds_mono_ms(pvOs) - u64StartMs;
      struct pollfd stPfd;
      int iPr = 0;
      if (u64Elapsed >= (uint64)pstW->u32TimeoutMs)
      {
        return DM_PLUG_ERR_TIMEOUT;
      }
      stPfd.fd = pstUds->iFd;
      stPfd.events = POLLOUT;
      stPfd.revents = 0;
      iPr = poll(&stPfd, 1, (int)((uint64)pstW->u32TimeoutMs - u64Elapsed));
      if (0 == iPr)
      {
        return DM_PLUG_ERR_TIMEOUT;
      }
      if (iPr < 0)
      {
        if (EINTR == errno)
        {
          continue;
        }
        return DM_PLUG_ERR_NOT_CON;
      }
      continue;
    }
    return DM_PLUG_ERR_NOT_CON;
  }
  return DM_PLUG_OK;
}

static int t_uds_poll_read(dm_io void *pvOs, dm_out uint8 *pu8Buf, dm_in size_t uCap,
                           dm_in uint32 u32TimeoutMs, dm_out size_t *puRead)
{
  t_uds_io_st *pstUds = (t_uds_io_st *)pvOs;
  uint64 u64StartMs = t_uds_mono_ms(pvOs);

  if ((NULL == pstUds) || (pstUds->iFd < 0) || (NULL == pu8Buf) || (NULL == puRead))
  {
    return DM_PLUG_ERR_NOT_CON;
  }
  *puRead = 0u;

  for (;;)
  {
    struct pollfd stPfd;
    int iPr = 0;
    ssize_t iNr = 0;
    uint64 u64Elapsed = t_uds_mono_ms(pvOs) - u64StartMs;
    int iWait = 0;

    if (0u == u32TimeoutMs)
    {
      iWait = 0;
    }
    else if (u64Elapsed >= (uint64)u32TimeoutMs)
    {
      return DM_PLUG_ERR_TIMEOUT;
    }
    else
    {
      iWait = (int)((uint64)u32TimeoutMs - u64Elapsed);
    }

    stPfd.fd = pstUds->iFd;
    stPfd.events = POLLIN;
    stPfd.revents = 0;
    iPr = poll(&stPfd, 1, iWait);
    if (0 == iPr)
    {
      return DM_PLUG_ERR_TIMEOUT;
    }
    if (iPr < 0)
    {
      if (EINTR == errno)
      {
        continue;
      }
      return DM_PLUG_ERR_NOT_CON;
    }
    iNr = read(pstUds->iFd, pu8Buf, uCap);
    if (iNr > 0)
    {
      *puRead = (size_t)iNr;
      return DM_PLUG_OK;
    }
    if (0 == iNr)
    {
      return DM_PLUG_ERR_NOT_CON;
    }
    if (EINTR == errno)
    {
      continue;
    }
    if ((EAGAIN == errno) || (EWOULDBLOCK == errno))
    {
      if (0u == u32TimeoutMs)
      {
        return DM_PLUG_ERR_TIMEOUT;
      }
      continue;
    }
    return DM_PLUG_ERR_NOT_CON;
  }
}

static void t_uds_ops_init(t_uds_io_st *pstUds, yw_shell_io_ops_st *pstOps)
{
  memset(pstUds, 0, sizeof(*pstUds));
  pstUds->iFd = -1;
  memset(pstOps, 0, sizeof(*pstOps));
  pstOps->pfConnect = t_uds_connect;
  pstOps->pfClose = t_uds_close;
  pstOps->pfWriteAll = t_uds_write_all;
  pstOps->pfPollRead = t_uds_poll_read;
  pstOps->pfMonoMs = t_uds_mono_ms;
  pstOps->pvOs = pstUds;
  return;
}

/* ==========================================================================
 * 真实本地 UDS 测试服务端（多线程真实 socket，用于慢包/大包/在途 NOTIFY/超长恶意帧）
 * ========================================================================== */

typedef enum t_srv_mode
{
  T_SRV_ECHO = 0,
  T_SRV_OVERSIZE_FRAME = 1,
  T_SRV_INFLIGHT_NOTIFY = 2,
  T_SRV_SLOW_THEN_FAST = 3,
  T_SRV_DELAY_50MS = 4,
  T_SRV_HANG_ALL = 5
} t_srv_mode_et;

typedef struct t_uds_server
{
  char acPath[96];
  int iListenFd;
  pthread_t stTid;
  _Atomic int iStop;
  _Atomic int iMode;
  _Atomic int iSendIdleNotify;
  _Atomic int iIdleNotifySent;
  _Atomic uint32 u32ReqCount;
} t_uds_server_st;

static int t_fd_read_exact(int iFd, uint8 *pu8Buf, size_t uLen, _Atomic int *piStop)
{
  size_t uOff = 0u;

  while ((uOff < uLen) && (0 == atomic_load(piStop)))
  {
    struct pollfd stPfd;
    ssize_t iNr = 0;
    stPfd.fd = iFd;
    stPfd.events = POLLIN;
    stPfd.revents = 0;
    if (poll(&stPfd, 1, 50) <= 0)
    {
      continue;
    }
    iNr = read(iFd, pu8Buf + uOff, uLen - uOff);
    if (iNr <= 0)
    {
      if ((iNr < 0) && (EINTR == errno))
      {
        continue;
      }
      return -1;
    }
    uOff += (size_t)iNr;
  }
  return (uOff == uLen) ? 0 : -1;
}

static int t_fd_write_exact(int iFd, const uint8 *pu8Buf, size_t uLen)
{
  size_t uOff = 0u;

  while (uOff < uLen)
  {
    ssize_t iNw = write(iFd, pu8Buf + uOff, uLen - uOff);
    if (iNw <= 0)
    {
      if ((iNw < 0) && (EINTR == errno))
      {
        continue;
      }
      return -1;
    }
    uOff += (size_t)iNw;
  }
  return 0;
}

static int t_srv_send_resp(int iFd, uint32 u32ReqID, int32 i32Status, const void *pvBody,
                           size_t uBodyLen)
{
  dm_frame_head_st stHead;
  uint8 au8Hdr[DM_FRAME_HEAD];

  memset(&stHead, 0, sizeof(stHead));
  stHead.u16Magic = (uint16)DM_FRAME_MAGIC;
  stHead.u8Ver = (uint8)DM_FRAME_VER;
  stHead.u8Hlen = (uint8)DM_FRAME_HLEN_MIN;
  stHead.u8Type = (uint8)DM_FRAME_T_RESP;
  stHead.u.stResp.i32Status = i32Status;
  stHead.u.stResp.u32ReqID = u32ReqID;
  stHead.u32Len = (uint32)uBodyLen;
  (void)dm_frame_put(au8Hdr, &stHead);
  if (0 != t_fd_write_exact(iFd, au8Hdr, sizeof(au8Hdr)))
  {
    return -1;
  }
  if ((uBodyLen > 0u) && (NULL != pvBody))
  {
    return t_fd_write_exact(iFd, (const uint8 *)pvBody, uBodyLen);
  }
  return 0;
}

static int t_srv_send_notify(int iFd, uint16 u16Topic, uint32 u32Seq, const char *pcText)
{
  dm_frame_head_st stHead;
  uint8 au8Hdr[DM_FRAME_HEAD];
  size_t uLen = (NULL != pcText) ? strlen(pcText) : 0u;

  memset(&stHead, 0, sizeof(stHead));
  stHead.u16Magic = (uint16)DM_FRAME_MAGIC;
  stHead.u8Ver = (uint8)DM_FRAME_VER;
  stHead.u8Hlen = (uint8)DM_FRAME_HLEN_MIN;
  stHead.u8Type = (uint8)DM_FRAME_T_NOTIFY;
  stHead.u.stNotify.u16TopicID = u16Topic;
  stHead.u.stNotify.u16SubID = 0u;
  stHead.u.stNotify.u32Seq = u32Seq;
  stHead.u32Len = (uint32)uLen;
  (void)dm_frame_put(au8Hdr, &stHead);
  if (0 != t_fd_write_exact(iFd, au8Hdr, sizeof(au8Hdr)))
  {
    return -1;
  }
  if (uLen > 0u)
  {
    return t_fd_write_exact(iFd, (const uint8 *)pcText, uLen);
  }
  return 0;
}

static void t_srv_handle_req(t_uds_server_st *pstSrv, int iClientFd,
                             const dm_frame_head_st *pstHead, const uint8 *pu8Body)
{
  uint32 u32ReqID = pstHead->u.stReq.u32ReqID;
  uint32 u32Seq = atomic_fetch_add(&pstSrv->u32ReqCount, 1u) + 1u;
  int iMode = atomic_load(&pstSrv->iMode);

  if (T_SRV_ECHO == iMode)
  {
    (void)t_srv_send_resp(iClientFd, u32ReqID, 0, pu8Body, (size_t)pstHead->u32Len);
    return;
  }
  if (T_SRV_OVERSIZE_FRAME == iMode)
  {
    dm_frame_head_st stBad;
    uint8 au8Hdr[DM_FRAME_HEAD];
    memset(&stBad, 0, sizeof(stBad));
    stBad.u16Magic = (uint16)DM_FRAME_MAGIC;
    stBad.u8Ver = (uint8)DM_FRAME_VER;
    stBad.u8Hlen = (uint8)DM_FRAME_HLEN_MIN;
    stBad.u8Type = (uint8)DM_FRAME_T_RESP;
    stBad.u.stResp.i32Status = 0;
    stBad.u.stResp.u32ReqID = u32ReqID;
    stBad.u32Len = DM_PLUG_FRAME_MAX + 128u;
    (void)dm_frame_put(au8Hdr, &stBad);
    (void)t_fd_write_exact(iClientFd, au8Hdr, sizeof(au8Hdr));
    return;
  }
  if (T_SRV_INFLIGHT_NOTIFY == iMode)
  {
    (void)t_srv_send_notify(iClientFd, YW_TOPIC_IME_LANG_CHANGED, 101u, "note-1");
    (void)t_srv_send_notify(iClientFd, YW_TOPIC_CONFIG_CHANGED, 102u, "note-2");
    (void)t_srv_send_resp(iClientFd, u32ReqID, 0, "resp-ok", 7u);
    return;
  }
  if (T_SRV_SLOW_THEN_FAST == iMode)
  {
    if (1u == u32Seq)
    {
      t_sleep_ms(140u);
      (void)t_srv_send_resp(iClientFd, u32ReqID, 0, "stale-resp", 10u);
    }
    else
    {
      (void)t_srv_send_resp(iClientFd, u32ReqID, 0, "fresh-resp", 10u);
    }
    return;
  }
  if (T_SRV_DELAY_50MS == iMode)
  {
    t_sleep_ms(50u);
    (void)t_srv_send_resp(iClientFd, u32ReqID, 0, "delayed-ok", 10u);
    return;
  }
  /* T_SRV_HANG_ALL: 刻意不回包 */
  return;
}

static void t_srv_serve_client(t_uds_server_st *pstSrv, int iClientFd)
{
  while (0 == atomic_load(&pstSrv->iStop))
  {
    struct pollfd stPfd;
    uint8 au8Hdr[DM_FRAME_HEAD];
    dm_frame_head_st stHead;
    uint8 *pu8Body = NULL;

    if ((0 != atomic_load(&pstSrv->iSendIdleNotify)) &&
        (0 == atomic_load(&pstSrv->iIdleNotifySent)))
    {
      (void)t_srv_send_notify(iClientFd, YW_TOPIC_VOICE_STATE, 103u, "idle-note");
      atomic_store(&pstSrv->iIdleNotifySent, 1);
    }

    stPfd.fd = iClientFd;
    stPfd.events = POLLIN;
    stPfd.revents = 0;
    if (poll(&stPfd, 1, 20) <= 0)
    {
      continue;
    }
    if (0 != t_fd_read_exact(iClientFd, au8Hdr, sizeof(au8Hdr), &pstSrv->iStop))
    {
      break;
    }
    if ((0 != dm_frame_get(au8Hdr, &stHead)) || (stHead.u32Len > DM_PLUG_FRAME_MAX))
    {
      break;
    }
    if (stHead.u32Len > 0u)
    {
      pu8Body = (uint8 *)malloc((size_t)stHead.u32Len);
      if ((NULL == pu8Body) ||
          (0 != t_fd_read_exact(iClientFd, pu8Body, (size_t)stHead.u32Len, &pstSrv->iStop)))
      {
        free(pu8Body);
        break;
      }
    }
    t_srv_handle_req(pstSrv, iClientFd, &stHead, pu8Body);
    free(pu8Body);
    pu8Body = NULL;
  }
  return;
}

static void *t_srv_thread(void *pvArg)
{
  t_uds_server_st *pstSrv = (t_uds_server_st *)pvArg;

  while (0 == atomic_load(&pstSrv->iStop))
  {
    struct pollfd stPfd;
    int iClientFd = -1;

    stPfd.fd = pstSrv->iListenFd;
    stPfd.events = POLLIN;
    stPfd.revents = 0;
    if (poll(&stPfd, 1, 30) <= 0)
    {
      continue;
    }
    iClientFd = accept(pstSrv->iListenFd, NULL, NULL);
    if (iClientFd < 0)
    {
      continue;
    }
#ifdef SO_NOSIGPIPE
    {
      int iOne = 1;
      (void)setsockopt(iClientFd, SOL_SOCKET, SO_NOSIGPIPE, &iOne, sizeof(iOne));
    }
#endif
    t_srv_serve_client(pstSrv, iClientFd);
    (void)close(iClientFd);
  }
  return NULL;
}

static int t_srv_start(t_uds_server_st *pstSrv, const char *pcSockPath, t_srv_mode_et eMode)
{
  struct sockaddr_un stAddr;
  int iFd = -1;

  memset(pstSrv, 0, sizeof(*pstSrv));
  pstSrv->iListenFd = -1;
  atomic_init(&pstSrv->iStop, 0);
  atomic_init(&pstSrv->iMode, (int)eMode);
  atomic_init(&pstSrv->iSendIdleNotify, 0);
  atomic_init(&pstSrv->iIdleNotifySent, 0);
  atomic_init(&pstSrv->u32ReqCount, 0u);
  (void)snprintf(pstSrv->acPath, sizeof(pstSrv->acPath), "%s", pcSockPath);
  (void)unlink(pstSrv->acPath);

  iFd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (iFd < 0)
  {
    return -1;
  }
  memset(&stAddr, 0, sizeof(stAddr));
  stAddr.sun_family = AF_UNIX;
  memcpy(stAddr.sun_path, pstSrv->acPath, strlen(pstSrv->acPath) + 1u);
  if ((0 != bind(iFd, (const struct sockaddr *)&stAddr, (socklen_t)sizeof(stAddr))) ||
      (0 != listen(iFd, 8)))
  {
    (void)close(iFd);
    return -1;
  }
  pstSrv->iListenFd = iFd;
  if (0 != pthread_create(&pstSrv->stTid, NULL, t_srv_thread, pstSrv))
  {
    (void)close(iFd);
    pstSrv->iListenFd = -1;
    return -1;
  }
  return 0;
}

static void t_srv_stop(t_uds_server_st *pstSrv)
{
  if (pstSrv->iListenFd >= 0)
  {
    atomic_store(&pstSrv->iStop, 1);
    (void)pthread_join(pstSrv->stTid, NULL);
    (void)close(pstSrv->iListenFd);
    pstSrv->iListenFd = -1;
  }
  if ('\0' != pstSrv->acPath[0])
  {
    (void)unlink(pstSrv->acPath);
  }
  return;
}

/* ==========================================================================
 * 场景 1：真实 yiwei_d 守护进程 SYNC_SNAPSHOT + KEY_EVENT + SELECT_CAND 全链路
 * ========================================================================== */

static void t_mkdir_p(const char *pcDir)
{
  char acBuf[512];
  size_t uLen = 0u;
  size_t uI = 0u;

  if ((NULL == pcDir) || ('\0' == pcDir[0]))
  {
    return;
  }
  uLen = strlen(pcDir);
  if (uLen >= sizeof(acBuf))
  {
    return;
  }
  memcpy(acBuf, pcDir, uLen + 1u);
  for (uI = 1u; uI < uLen; uI++)
  {
    if ('/' == acBuf[uI])
    {
      acBuf[uI] = '\0';
      (void)mkdir(acBuf, 0700);
      acBuf[uI] = '/';
    }
  }
  (void)mkdir(acBuf, 0700);
  return;
}

static void test_scene1_real_daemon(const char *pcDaemonBin, const char *pcRimeDir,
                                    const char *pcWorkDir)
{
  char acSockPath[96];
  char acLockPath[512];
  pid_t iPid = -1;
  t_uds_io_st stUds;
  yw_shell_io_ops_st stOps;
  yw_shell_ipc_opt_st stOpt;
  yw_shell_ipc_t *pstIpc = NULL;
  uint8 au8Req[256];
  uint8 au8Resp[4096];
  yw_shell_rpc_io_st stRpc;
  dm_tlv_wr_st stWr;
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stIt;
  int iReady = 0;
  int iRc = 0;
  uint32 u32PageGen = 0u;
  int iGotNihaoCand = 0;
  char acPreedit[128] = "";
  char acCommit[128] = "";
  uint8 u8Lang = 99u;
  int iWaitIdx = 0;

  t_mkdir_p(pcWorkDir);
  (void)snprintf(acSockPath, sizeof(acSockPath), "/tmp/yw_w3ipc_%d_d.sock", (int)getpid());
  (void)snprintf(acLockPath, sizeof(acLockPath), "%s/yiwei_d.lock", pcWorkDir);
  (void)unlink(acSockPath);

  iPid = fork();
  t_check("scene1: fork yiwei_d succeeded", iPid >= 0);
  if (iPid < 0)
  {
    return;
  }
  if (0 == iPid)
  {
    char *apcArgv[11];
    apcArgv[0] = (char *)pcDaemonBin;
    apcArgv[1] = (char *)"--data-dir";
    apcArgv[2] = (char *)pcWorkDir;
    apcArgv[3] = (char *)"--rime-dir";
    apcArgv[4] = (char *)pcRimeDir;
    apcArgv[5] = (char *)"--ipc-path";
    apcArgv[6] = acSockPath;
    apcArgv[7] = (char *)"--lock-path";
    apcArgv[8] = acLockPath;
    apcArgv[9] = (char *)"--no-signals";
    apcArgv[10] = NULL;
    (void)execv(pcDaemonBin, apcArgv);
    _exit(127);
  }

  for (iWaitIdx = 0; iWaitIdx < 250; iWaitIdx++)
  {
    if (0 == access(acSockPath, F_OK))
    {
      iReady = 1;
      break;
    }
    t_sleep_ms(20u);
  }
  t_check("scene1: yiwei_d UDS socket ready", 1 == iReady);

  t_uds_ops_init(&stUds, &stOps);
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pcEndpoint = acSockPath;
  stOpt.u8ClientOs = YW_CLIENT_OS_MACOS;
  stOpt.u8ClientRole = YW_CLIENT_ROLE_IME_SHELL;
  stOpt.pstIo = &stOps;

  pstIpc = yw_shell_ipc_create(&stOpt);
  t_check("scene1: yw_shell_ipc_create", NULL != pstIpc);
  if ((NULL == pstIpc) || (0 == iReady))
  {
    (void)kill(iPid, SIGKILL);
    (void)waitpid(iPid, NULL, 0);
    yw_shell_ipc_destroy(pstIpc);
    (void)unlink(acSockPath);
    return;
  }

  /* 1. SYNC_SNAPSHOT */
  dm_tlv_wr_init(&stWr, au8Req, sizeof(au8Req));
  (void)dm_tlv_put_u8(&stWr, YW_T_CLIENT_OS, YW_CLIENT_OS_MACOS);
  (void)dm_tlv_put_u8(&stWr, YW_T_CLIENT_ROLE, YW_CLIENT_ROLE_IME_SHELL);
  memset(&stRpc, 0, sizeof(stRpc));
  stRpc.u16OpID = YW_OP_IME_SYNC_SNAPSHOT;
  stRpc.pu8Req = au8Req;
  stRpc.uReqLen = dm_tlv_wr_len(&stWr);
  stRpc.pu8RespBuf = au8Resp;
  stRpc.uRespCap = sizeof(au8Resp);
  stRpc.u32TimeoutMs = 2000u; /* 首次 Rime 冷启动允许稍宽握手窗 */
  iRc = yw_shell_ipc_call(pstIpc, &stRpc);
  dm_tlv_rd_init(&stRd, au8Resp, stRpc.uRespLen);
  while (1 == dm_tlv_next(&stRd, &stIt))
  {
    if (YW_T_LANG == stIt.u16Tag)
    {
      (void)dm_tlv_as_u8(&stIt, &u8Lang);
    }
  }
  t_check("scene1: SYNC_SNAPSHOT over real UDS returns ZH (1)",
          (DM_PLUG_OK == iRc) && (0 == stRpc.i32RespStatus) && (1u == u8Lang) &&
              (YW_IPC_ST_CONNECTED == yw_shell_ipc_state_get(pstIpc)));

  /* 2. KEY_EVENT: n-i-h-a-o (默认 80ms 超时) */
  {
    const char *pcWord = "nihao";
    size_t uIdx = 0u;
    int iAllKeysOk = 1;
    for (uIdx = 0u; uIdx < 5u; uIdx++)
    {
      dm_tlv_wr_init(&stWr, au8Req, sizeof(au8Req));
      (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, 42u);
      (void)dm_tlv_put_u32(&stWr, YW_T_KEYCODE, (uint32)(uint8)pcWord[uIdx]);
      (void)dm_tlv_put_u32(&stWr, YW_T_MODS, 0u);
      memset(&stRpc, 0, sizeof(stRpc));
      stRpc.u16OpID = YW_OP_IME_KEY_EVENT;
      stRpc.pu8Req = au8Req;
      stRpc.uReqLen = dm_tlv_wr_len(&stWr);
      stRpc.pu8RespBuf = au8Resp;
      stRpc.uRespCap = sizeof(au8Resp);
      stRpc.u32TimeoutMs = 0u; /* 使用默认 80 ms */
      iRc = yw_shell_ipc_call(pstIpc, &stRpc);
      if ((DM_PLUG_OK != iRc) || (0 != stRpc.i32RespStatus))
      {
        iAllKeysOk = 0;
      }
    }
    dm_tlv_rd_init(&stRd, au8Resp, stRpc.uRespLen);
    while (1 == dm_tlv_next(&stRd, &stIt))
    {
      if (YW_T_PREEDIT == stIt.u16Tag)
      {
        (void)dm_tlv_as_cstr(&stIt, acPreedit, sizeof(acPreedit));
      }
      else if (YW_T_PAGE_GEN == stIt.u16Tag)
      {
        (void)dm_tlv_as_u32(&stIt, &u32PageGen);
      }
      else if (YW_T_CAND_TEXT == stIt.u16Tag)
      {
        char acCand[128] = "";
        if ((1 == dm_tlv_as_cstr(&stIt, acCand, sizeof(acCand))) && (0 == strcmp(acCand, "你好")))
        {
          iGotNihaoCand = 1;
        }
      }
    }
    t_check("scene1: KEY_EVENT nihao within 80ms produces preedit 'ni hao' & 你好",
            (1 == iAllKeysOk) && (0 == strcmp(acPreedit, "ni hao")) && (1 == iGotNihaoCand) &&
                (u32PageGen > 0u));
  }

  /* 3. SELECT_CAND: 选中第 0 项上屏 "你好" */
  dm_tlv_wr_init(&stWr, au8Req, sizeof(au8Req));
  (void)dm_tlv_put_u8(&stWr, YW_T_CAND_IDX, 0u);
  (void)dm_tlv_put_u32(&stWr, YW_T_PAGE_GEN, u32PageGen);
  memset(&stRpc, 0, sizeof(stRpc));
  stRpc.u16OpID = YW_OP_IME_SELECT_CAND;
  stRpc.pu8Req = au8Req;
  stRpc.uReqLen = dm_tlv_wr_len(&stWr);
  stRpc.pu8RespBuf = au8Resp;
  stRpc.uRespCap = sizeof(au8Resp);
  iRc = yw_shell_ipc_call(pstIpc, &stRpc);
  dm_tlv_rd_init(&stRd, au8Resp, stRpc.uRespLen);
  while (1 == dm_tlv_next(&stRd, &stIt))
  {
    if (YW_T_COMMIT_TEXT == stIt.u16Tag)
    {
      (void)dm_tlv_as_cstr(&stIt, acCommit, sizeof(acCommit));
    }
  }
  t_check("scene1: SELECT_CAND commits 你好",
          (DM_PLUG_OK == iRc) && (0 == stRpc.i32RespStatus) && (0 == strcmp(acCommit, "你好")));

  /* 4. 停止 yiwei_d 后下一次按键立刻切入 Fail-Open */
  (void)kill(iPid, SIGKILL);
  (void)waitpid(iPid, NULL, 0);
  memset(&stRpc, 0, sizeof(stRpc));
  stRpc.u16OpID = YW_OP_IME_KEY_EVENT;
  stRpc.pu8Req = au8Req;
  stRpc.uReqLen = dm_tlv_wr_len(&stWr);
  stRpc.pu8RespBuf = au8Resp;
  stRpc.uRespCap = sizeof(au8Resp);
  iRc = yw_shell_ipc_call(pstIpc, &stRpc);
  t_check("scene1: daemon exit immediately transitions to FAIL_OPEN",
          (DM_PLUG_OK != iRc) && (YW_IPC_ST_FAIL_OPEN == yw_shell_ipc_state_get(pstIpc)));

  yw_shell_ipc_destroy(pstIpc);
  (void)unlink(acSockPath);
  return;
}

/* ==========================================================================
 * 场景 2：>4 KB (16 KB) 大载荷堆路径无截断往返 + 超 1 MB 恶意帧拒收
 * ========================================================================== */

static void test_scene2_large_payload_and_oversize(void)
{
  char acSock[96];
  t_uds_server_st stSrv;
  t_uds_io_st stUds;
  yw_shell_io_ops_st stOps;
  yw_shell_ipc_opt_st stOpt;
  yw_shell_ipc_t *pstIpc = NULL;
  uint8 *pu8BigReq = NULL;
  uint8 *pu8BigResp = NULL;
  yw_shell_rpc_io_st stRpc;
  size_t uI = 0u;
  int iRc = 0;

  (void)snprintf(acSock, sizeof(acSock), "/tmp/yw_w3ipc_%d_big.sock", (int)getpid());
  t_check("scene2: start UDS echo server", 0 == t_srv_start(&stSrv, acSock, T_SRV_ECHO));

  t_uds_ops_init(&stUds, &stOps);
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pcEndpoint = acSock;
  stOpt.u8ClientOs = YW_CLIENT_OS_MACOS;
  stOpt.u8ClientRole = YW_CLIENT_ROLE_TRAY_PANEL;
  stOpt.pstIo = &stOps;
  pstIpc = yw_shell_ipc_create(&stOpt);
  t_check("scene2: create client", NULL != pstIpc);

  pu8BigReq = (uint8 *)malloc(16384u);
  pu8BigResp = (uint8 *)malloc(20480u);
  t_check("scene2: alloc 16KB buffers", (NULL != pu8BigReq) && (NULL != pu8BigResp));
  if ((NULL != pstIpc) && (NULL != pu8BigReq) && (NULL != pu8BigResp))
  {
    for (uI = 0u; uI < 16384u; uI++)
    {
      pu8BigReq[uI] = (uint8)((uI * 131u + 17u) & 0xFFu);
    }
    memset(pu8BigResp, 0, 20480u);
    memset(&stRpc, 0, sizeof(stRpc));
    stRpc.u16OpID = YW_OP_HOTWORD_LIST;
    stRpc.pu8Req = pu8BigReq;
    stRpc.uReqLen = 16384u;
    stRpc.pu8RespBuf = pu8BigResp;
    stRpc.uRespCap = 20480u;
    stRpc.u32TimeoutMs = 500u;

    iRc = yw_shell_ipc_call(pstIpc, &stRpc);
    t_check("scene2: 16KB heap path round-trip exact match",
            (DM_PLUG_OK == iRc) && (0 == stRpc.i32RespStatus) && (16384u == stRpc.uRespLen) &&
                (0 == memcmp(pu8BigReq, pu8BigResp, 16384u)));

    /* 入口拒收超过 1 MB (YW_IPC_PAYLOAD_MAX_DEFAULT) 的出站请求 */
    memset(&stRpc, 0, sizeof(stRpc));
    stRpc.u16OpID = YW_OP_HOTWORD_LIST;
    stRpc.pu8Req = pu8BigReq;
    stRpc.uReqLen = YW_IPC_PAYLOAD_MAX_DEFAULT + 1u;
    stRpc.pu8RespBuf = pu8BigResp;
    stRpc.uRespCap = 20480u;
    iRc = yw_shell_ipc_call(pstIpc, &stRpc);
    t_check("scene2: >1MB outbound payload rejected with DM_PLUG_ERR_ARG", DM_PLUG_ERR_ARG == iRc);

    /* 恶意服务端回传 >1 MB 超大帧头，客户端拒收返回 DM_PLUG_ERR_WIRE 并熔断 */
    atomic_store(&stSrv.iMode, T_SRV_OVERSIZE_FRAME);
    memset(&stRpc, 0, sizeof(stRpc));
    stRpc.u16OpID = YW_OP_HOTWORD_LIST;
    stRpc.pu8Req = pu8BigReq;
    stRpc.uReqLen = 16u;
    stRpc.pu8RespBuf = pu8BigResp;
    stRpc.uRespCap = 4096u;
    iRc = yw_shell_ipc_call(pstIpc, &stRpc);
    t_check("scene2: >1MB malicious inbound frame rejected with DM_PLUG_ERR_WIRE",
            (DM_PLUG_ERR_WIRE == iRc) && (YW_IPC_ST_FAIL_OPEN == yw_shell_ipc_state_get(pstIpc)));
  }

  free(pu8BigReq);
  free(pu8BigResp);
  yw_shell_ipc_destroy(pstIpc);
  t_srv_stop(&stSrv);
  return;
}

/* ==========================================================================
 * 场景 3：在途 NOTIFY 延迟派发（不重入同步栈）+ 空闲主动 poll 收取
 * ========================================================================== */

typedef struct t_notify_log
{
  uint32 u32Count;
  uint16 au16Topics[8];
  uint32 au32Seqs[8];
  char aacPayloads[8][32];
} t_notify_log_st;

static void t_on_notify(dm_io void *pvUser, dm_in const dm_plug_notify_st *pstNote)
{
  t_notify_log_st *pstLog = (t_notify_log_st *)pvUser;
  uint32 u32Idx = 0u;

  if ((NULL == pstLog) || (NULL == pstNote) || (pstLog->u32Count >= 8u))
  {
    return;
  }
  u32Idx = pstLog->u32Count++;
  pstLog->au16Topics[u32Idx] = pstNote->u16TopicID;
  pstLog->au32Seqs[u32Idx] = pstNote->u32Seq;
  if ((pstNote->uLen > 0u) && (NULL != pstNote->pu8Data))
  {
    size_t uCopy = (pstNote->uLen < 31u) ? pstNote->uLen : 31u;
    memcpy(pstLog->aacPayloads[u32Idx], pstNote->pu8Data, uCopy);
    pstLog->aacPayloads[u32Idx][uCopy] = '\0';
  }
  return;
}

static void test_scene3_inflight_and_idle_notify(void)
{
  char acSock[96];
  t_uds_server_st stSrv;
  t_uds_io_st stUds;
  yw_shell_io_ops_st stOps;
  yw_shell_ipc_opt_st stOpt;
  yw_shell_ipc_t *pstIpc = NULL;
  t_notify_log_st stLog;
  uint8 au8Resp[64];
  yw_shell_rpc_io_st stRpc;
  int iRc = 0;
  int iPumped = 0;

  memset(&stLog, 0, sizeof(stLog));
  (void)snprintf(acSock, sizeof(acSock), "/tmp/yw_w3ipc_%d_ntf.sock", (int)getpid());
  t_check("scene3: start notify UDS server",
          0 == t_srv_start(&stSrv, acSock, T_SRV_INFLIGHT_NOTIFY));

  t_uds_ops_init(&stUds, &stOps);
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pcEndpoint = acSock;
  stOpt.u8ClientOs = YW_CLIENT_OS_MACOS;
  stOpt.u8ClientRole = YW_CLIENT_ROLE_IME_SHELL;
  stOpt.pstIo = &stOps;
  stOpt.pfOnNotify = t_on_notify;
  stOpt.pvNotifyUser = &stLog;
  pstIpc = yw_shell_ipc_create(&stOpt);
  t_check("scene3: create client", NULL != pstIpc);

  if (NULL != pstIpc)
  {
    memset(&stRpc, 0, sizeof(stRpc));
    stRpc.u16OpID = YW_OP_IME_KEY_EVENT;
    stRpc.pu8Req = (const uint8 *)"k";
    stRpc.uReqLen = 1u;
    stRpc.pu8RespBuf = au8Resp;
    stRpc.uRespCap = sizeof(au8Resp);

    iRc = yw_shell_ipc_call(pstIpc, &stRpc);
    t_check("scene3: sync RESP intact while 2 in-flight NOTIFYs arrived",
            (DM_PLUG_OK == iRc) && (0 == stRpc.i32RespStatus) && (7u == stRpc.uRespLen) &&
                (0 == memcmp(au8Resp, "resp-ok", 7u)));
    /* 核心防重入断言：call 返回时用户回调尚未被触发 */
    t_check("scene3: 0 NOTIFY callbacks fired inside yw_shell_ipc_call stack",
            0u == stLog.u32Count);

    iPumped = yw_shell_ipc_pump_notify(pstIpc);
    t_check("scene3: pump_notify delivers 2 deferred NOTIFYs in exact order",
            (2 == iPumped) && (2u == stLog.u32Count) &&
                (YW_TOPIC_IME_LANG_CHANGED == stLog.au16Topics[0]) && (101u == stLog.au32Seqs[0]) &&
                (0 == strcmp(stLog.aacPayloads[0], "note-1")) &&
                (YW_TOPIC_CONFIG_CHANGED == stLog.au16Topics[1]) && (102u == stLog.au32Seqs[1]) &&
                (0 == strcmp(stLog.aacPayloads[1], "note-2")));

    /* 空闲态服务端主动推第 3 条 NOTIFY，由 pump_notify 非阻塞 poll 收取 */
    atomic_store(&stSrv.iSendIdleNotify, 1);
    t_sleep_ms(60u);
    iPumped = yw_shell_ipc_pump_notify(pstIpc);
    t_check("scene3: idle pump_notify polls and delivers 3rd NOTIFY",
            (1 == iPumped) && (3u == stLog.u32Count) &&
                (YW_TOPIC_VOICE_STATE == stLog.au16Topics[2]) && (103u == stLog.au32Seqs[2]) &&
                (0 == strcmp(stLog.aacPayloads[2], "idle-note")));
  }

  yw_shell_ipc_destroy(pstIpc);
  t_srv_stop(&stSrv);
  return;
}

/* ==========================================================================
 * 场景 4：共享 80 ms 超时 + dm_plug_request_cancel 防迟到回包串包
 * ========================================================================== */

static void test_scene4_shared_deadline_and_cancel(void)
{
  char acSock[96];
  t_uds_server_st stSrv;
  t_uds_io_st stUds;
  yw_shell_io_ops_st stOps;
  yw_shell_ipc_opt_st stOpt;
  yw_shell_ipc_t *pstIpc = NULL;
  uint8 au8Resp[64];
  yw_shell_rpc_io_st stRpc;
  uint64 u64T0 = 0u;
  uint64 u64Dur = 0u;
  int iRc = 0;

  /* 4a: 第 1 个慢请求 (140ms) 在 80ms 超时 cancel，迟到回包到达后第 2 个请求绝不串包 */
  (void)snprintf(acSock, sizeof(acSock), "/tmp/yw_w3ipc_%d_cnl.sock", (int)getpid());
  t_check("scene4a: start slow-then-fast server",
          0 == t_srv_start(&stSrv, acSock, T_SRV_SLOW_THEN_FAST));

  t_uds_ops_init(&stUds, &stOps);
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pcEndpoint = acSock;
  stOpt.u8ClientOs = YW_CLIENT_OS_MACOS;
  stOpt.u8ClientRole = YW_CLIENT_ROLE_IME_SHELL;
  stOpt.pstIo = &stOps;
  pstIpc = yw_shell_ipc_create(&stOpt);
  t_check("scene4a: create client", NULL != pstIpc);

  if (NULL != pstIpc)
  {
    memset(&stRpc, 0, sizeof(stRpc));
    stRpc.u16OpID = YW_OP_IME_KEY_EVENT;
    stRpc.pu8Req = (const uint8 *)"slow";
    stRpc.uReqLen = 4u;
    stRpc.pu8RespBuf = au8Resp;
    stRpc.uRespCap = sizeof(au8Resp);
    stRpc.u32TimeoutMs = 0u; /* 默认 80 ms */

    u64T0 = t_real_mono_ms();
    iRc = yw_shell_ipc_call(pstIpc, &stRpc);
    u64Dur = t_real_mono_ms() - u64T0;
    t_check("scene4a: slow req times out at ~80ms and enters DEGRADED",
            (DM_PLUG_ERR_TIMEOUT == iRc) && (u64Dur >= 65u) && (u64Dur <= 135u) &&
                (YW_IPC_ST_DEGRADED == yw_shell_ipc_state_get(pstIpc)));

    /* 等待 100ms 让服务端迟到的 "stale-resp" 彻底落入内核 UDS 接收缓冲区 */
    t_sleep_ms(100u);

    memset(au8Resp, 0, sizeof(au8Resp));
    memset(&stRpc, 0, sizeof(stRpc));
    stRpc.u16OpID = YW_OP_IME_KEY_EVENT;
    stRpc.pu8Req = (const uint8 *)"fast";
    stRpc.uReqLen = 4u;
    stRpc.pu8RespBuf = au8Resp;
    stRpc.uRespCap = sizeof(au8Resp);

    iRc = yw_shell_ipc_call(pstIpc, &stRpc);
    t_check("scene4a: next req ignores cancelled stale-resp and gets fresh-resp",
            (DM_PLUG_OK == iRc) && (10u == stRpc.uRespLen) &&
                (0 == memcmp(au8Resp, "fresh-resp", 10u)) &&
                (YW_IPC_ST_CONNECTED == yw_shell_ipc_state_get(pstIpc)));
  }

  yw_shell_ipc_destroy(pstIpc);
  pstIpc = NULL;
  t_srv_stop(&stSrv);

  /* 4b: 写阻塞 50ms + 服务端读延迟 50ms (总 100ms > 80ms) 必触发共享 80ms 截止时间超时 */
  t_check("scene4b: start 50ms-delay server", 0 == t_srv_start(&stSrv, acSock, T_SRV_DELAY_50MS));
  t_uds_ops_init(&stUds, &stOps);
  stUds.u32InjectWriteDelayMs = 50u;
  stOpt.pstIo = &stOps;
  pstIpc = yw_shell_ipc_create(&stOpt);
  if (NULL != pstIpc)
  {
    memset(&stRpc, 0, sizeof(stRpc));
    stRpc.u16OpID = YW_OP_IME_KEY_EVENT;
    stRpc.pu8Req = (const uint8 *)"sh";
    stRpc.uReqLen = 2u;
    stRpc.pu8RespBuf = au8Resp;
    stRpc.uRespCap = sizeof(au8Resp);
    stRpc.u32TimeoutMs = 80u;

    u64T0 = t_real_mono_ms();
    iRc = yw_shell_ipc_call(pstIpc, &stRpc);
    u64Dur = t_real_mono_ms() - u64T0;
    t_check("scene4b: 50ms write + 50ms read shares single 80ms deadline -> TIMEOUT",
            (DM_PLUG_ERR_TIMEOUT == iRc) && (u64Dur >= 70u) && (u64Dur <= 135u));
  }

  yw_shell_ipc_destroy(pstIpc);
  t_srv_stop(&stSrv);
  return;
}

/* ==========================================================================
 * 场景 5：连续 2 次超时进 Fail-Open（<1ms）、0.5s..5s 指数退避、恢复自动退出
 * ========================================================================== */

static void test_scene5_fail_open_backoff_recovery(void)
{
  char acSock[96];
  t_uds_server_st stSrv;
  t_uds_io_st stUds;
  yw_shell_io_ops_st stOps;
  yw_shell_ipc_opt_st stOpt;
  yw_shell_ipc_t *pstIpc = NULL;
  uint8 au8Resp[64];
  yw_shell_rpc_io_st stRpc;
  int iRc = 0;

  /* 5a: 真实挂起 UDS 服务端 -> 2 次超时进 Fail-Open -> 退避窗内 <1ms 降级 -> 恢复后自动退出 */
  (void)snprintf(acSock, sizeof(acSock), "/tmp/yw_w3ipc_%d_fo.sock", (int)getpid());
  t_check("scene5a: start hang UDS server", 0 == t_srv_start(&stSrv, acSock, T_SRV_HANG_ALL));

  t_uds_ops_init(&stUds, &stOps);
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pcEndpoint = acSock;
  stOpt.u8ClientOs = YW_CLIENT_OS_MACOS;
  stOpt.u8ClientRole = YW_CLIENT_ROLE_IME_SHELL;
  stOpt.pstIo = &stOps;
  pstIpc = yw_shell_ipc_create(&stOpt);
  t_check("scene5a: create client", NULL != pstIpc);

  if (NULL != pstIpc)
  {
    uint32 u32I = 0u;
    uint64 u64FastStart = 0u;
    uint64 u64FastDur = 0u;
    int iAllFastFailOpen = 1;

    memset(&stRpc, 0, sizeof(stRpc));
    stRpc.u16OpID = YW_OP_IME_KEY_EVENT;
    stRpc.pu8Req = (const uint8 *)"1";
    stRpc.uReqLen = 1u;
    stRpc.pu8RespBuf = au8Resp;
    stRpc.uRespCap = sizeof(au8Resp);

    /* 第 1 次超时 -> DEGRADED */
    iRc = yw_shell_ipc_call(pstIpc, &stRpc);
    t_check("scene5a: 1st timeout -> DEGRADED",
            (DM_PLUG_ERR_TIMEOUT == iRc) && (YW_IPC_ST_DEGRADED == yw_shell_ipc_state_get(pstIpc)));

    /* 第 2 次连续超时 -> FAIL_OPEN */
    iRc = yw_shell_ipc_call(pstIpc, &stRpc);
    t_check("scene5a: 2nd consecutive timeout -> FAIL_OPEN",
            (DM_PLUG_ERR_TIMEOUT == iRc) &&
                (YW_IPC_ST_FAIL_OPEN == yw_shell_ipc_state_get(pstIpc)));

    /* Fail-Open 窗内连发 10 次按键，单次耗时 < 1 ms 且零 connect 重试 */
    {
      uint32 u32ConnBefore = stUds.u32ConnectCalls;
      u64FastStart = t_real_mono_ms();
      for (u32I = 0u; u32I < 10u; u32I++)
      {
        iRc = yw_shell_ipc_call(pstIpc, &stRpc);
        if ((DM_PLUG_ERR_NOT_CON != iRc) || (YW_IPC_ST_FAIL_OPEN != yw_shell_ipc_state_get(pstIpc)))
        {
          iAllFastFailOpen = 0;
        }
      }
      u64FastDur = t_real_mono_ms() - u64FastStart;
      t_check("scene5a: 10 Fail-Open calls return O(1) (<5ms total, 0 reconnect)",
              (1 == iAllFastFailOpen) && (u64FastDur < 5u) &&
                  (u32ConnBefore == stUds.u32ConnectCalls));
    }

    /* 将服务端切换回正常回包，等待满 500ms 首个退避窗后验证自动重连恢复 */
    atomic_store(&stSrv.iMode, T_SRV_ECHO);
    t_sleep_ms(520u);
    memset(&stRpc, 0, sizeof(stRpc));
    stRpc.u16OpID = YW_OP_IME_KEY_EVENT;
    stRpc.pu8Req = (const uint8 *)"recover";
    stRpc.uReqLen = 7u;
    stRpc.pu8RespBuf = au8Resp;
    stRpc.uRespCap = sizeof(au8Resp);
    iRc = yw_shell_ipc_call(pstIpc, &stRpc);
    t_check("scene5a: auto-recovers from FAIL_OPEN after 500ms backoff",
            (DM_PLUG_OK == iRc) && (7u == stRpc.uRespLen) &&
                (0 == memcmp(au8Resp, "recover", 7u)) &&
                (YW_IPC_ST_CONNECTED == yw_shell_ipc_state_get(pstIpc)));
  }
  yw_shell_ipc_destroy(pstIpc);
  pstIpc = NULL;
  t_srv_stop(&stSrv);

  /* 5b: 精确验证 0.5s -> 1s -> 2s -> 4s -> 5s -> 5s 指数退避阶梯（真实不存在的 UDS 端点 +
   * 可控单调时钟） */
  {
    const uint32 au32ExpectedWindows[6] = {500u, 1000u, 2000u, 4000u, 5000u, 5000u};
    uint32 u32Step = 0u;
    int iBackoffExact = 1;

    (void)unlink(acSock);
    t_uds_ops_init(&stUds, &stOps);
    stUds.bUseFakeClock = 1;
    stUds.u64FakeNowMs = 10000u;
    stOpt.pcEndpoint = acSock;
    stOpt.pstIo = &stOps;
    pstIpc = yw_shell_ipc_create(&stOpt);
    t_check("scene5b: create client for backoff schedule", NULL != pstIpc);

    if (NULL != pstIpc)
    {
      memset(&stRpc, 0, sizeof(stRpc));
      stRpc.u16OpID = YW_OP_IME_KEY_EVENT;
      stRpc.pu8Req = (const uint8 *)"x";
      stRpc.uReqLen = 1u;
      stRpc.pu8RespBuf = au8Resp;
      stRpc.uRespCap = sizeof(au8Resp);

      /* 首次 connect 失败 -> 进入 FAIL_OPEN（首个退避窗 500 ms） */
      iRc = yw_shell_ipc_call(pstIpc, &stRpc);
      if ((DM_PLUG_ERR_NOT_CON != iRc) || (1u != stUds.u32ConnectCalls) ||
          (YW_IPC_ST_FAIL_OPEN != yw_shell_ipc_state_get(pstIpc)))
      {
        iBackoffExact = 0;
      }

      for (u32Step = 0u; u32Step < 6u; u32Step++)
      {
        uint32 u32Win = au32ExpectedWindows[u32Step];
        uint32 u32Before = stUds.u32ConnectCalls;

        /* 窗口到期前 1 ms：绝不触发探测重连 */
        stUds.u64FakeNowMs += (uint64)(u32Win - 1u);
        (void)yw_shell_ipc_call(pstIpc, &stRpc);
        if (stUds.u32ConnectCalls != u32Before)
        {
          iBackoffExact = 0;
        }

        /* 刚好满窗口 (+1 ms)：精确触发 1 次探测重连，失败后退避翻倍封顶 5000 ms */
        stUds.u64FakeNowMs += 1u;
        (void)yw_shell_ipc_call(pstIpc, &stRpc);
        if ((stUds.u32ConnectCalls != (u32Before + 1u)) ||
            (YW_IPC_ST_FAIL_OPEN != yw_shell_ipc_state_get(pstIpc)))
        {
          iBackoffExact = 0;
        }
      }
      t_check("scene5b: exponential backoff exact 500->1000->2000->4000->5000->5000 ms",
              1 == iBackoffExact);
    }
    yw_shell_ipc_destroy(pstIpc);
  }
  return;
}

/* ==========================================================================
 * 场景 6：TC-L1-01..03 (YW-077) 跨端 KEYCHAIN_SVC + 500 热词无截断 + 热键 UTF-8 格式化
 * ========================================================================== */

static void test_scene6_yw077_shell_common_contract(void)
{
  /* TC-L1-01: YW_SHELL_REMOTE_ASR_KEYCHAIN_SVC 单真源 */
  t_check("TC-L1-01: YW_SHELL_REMOTE_ASR_KEYCHAIN_SVC exact match",
          0 == strcmp(YW_SHELL_REMOTE_ASR_KEYCHAIN_SVC, "com.yiwei.inputmethod.remote_asr"));

  /* TC-L1-02: 500 条热词编解码无截断 + 超上限安全封顶（堆分配防大栈帧） */
  t_check("TC-L1-02: YW_SHELL_P1_HOTWORD_MAX aligned to YW_IPC_HOTWORD_MAX (500)",
          (500u == YW_SHELL_P1_HOTWORD_MAX) && (YW_IPC_HOTWORD_MAX == YW_SHELL_P1_HOTWORD_MAX));
  {
    uint8 *pu8Wire = (uint8 *)malloc(65536u);
    yw_shell_p1_hotword_list_st *pstList =
        (yw_shell_p1_hotword_list_st *)calloc(1u, sizeof(*pstList));
    dm_tlv_wr_st stWr;
    uint32 u32I = 0u;
    int bEncOk = 1;

    t_check("TC-L1-02: heap alloc 64KB wire & hotword list",
            (NULL != pu8Wire) && (NULL != pstList));
    if ((NULL != pu8Wire) && (NULL != pstList))
    {
      dm_tlv_wr_init(&stWr, pu8Wire, 65536u);
      if ((0 != dm_tlv_put_u32(&stWr, YW_T_HOTWORD_VER, 7u)) ||
          (0 != dm_tlv_put_u32(&stWr, YW_T_MANUAL_CNT, 500u)) ||
          (0 != dm_tlv_put_u32(&stWr, YW_T_AUTO_CNT, 200u)))
      {
        bEncOk = 0;
      }
      for (u32I = 0u; (u32I < 500u) && (0 != bEncOk); u32I++)
      {
        char acWord[32];
        (void)snprintf(acWord, sizeof(acWord), "Term_%03u", (unsigned)u32I);
        if (0 != dm_tlv_put_str(&stWr, YW_T_WORD_UTF8, acWord))
        {
          bEncOk = 0;
        }
      }
      t_check("TC-L1-02: 500 hotwords TLV encode & decode lossless",
              (1 == bEncOk) &&
                  (0 == yw_shell_p1_decode_hotword_list(pu8Wire, dm_tlv_wr_len(&stWr), pstList)) &&
                  (7u == pstList->u32Ver) && (500u == pstList->u32ManualCnt) &&
                  (200u == pstList->u32AutoCnt) && (500u == pstList->u32WordCount) &&
                  (0 == strcmp(pstList->aacWords[0], "Term_000")) &&
                  (0 == strcmp(pstList->aacWords[63], "Term_063")) &&
                  (0 == strcmp(pstList->aacWords[64], "Term_064")) &&
                  (0 == strcmp(pstList->aacWords[119], "Term_119")) &&
                  (0 == strcmp(pstList->aacWords[499], "Term_499")));

      for (u32I = 500u; (u32I < 505u) && (0 != bEncOk); u32I++)
      {
        char acExtra[32];
        (void)snprintf(acExtra, sizeof(acExtra), "Term_%03u", (unsigned)u32I);
        if (0 != dm_tlv_put_str(&stWr, YW_T_WORD_UTF8, acExtra))
        {
          bEncOk = 0;
        }
      }
      t_check("TC-L1-02: >500 hotwords safely capped at 500",
              (1 == bEncOk) &&
                  (0 == yw_shell_p1_decode_hotword_list(pu8Wire, dm_tlv_wr_len(&stWr), pstList)) &&
                  (500u == pstList->u32WordCount) &&
                  (0 == strcmp(pstList->aacWords[499], "Term_499")));
    }
    free(pstList);
    free(pu8Wire);
  }

  /* TC-L1-03: yw_shell_hotkey_format_utf8 覆盖 Mac/Win/Linux 单修饰/Fn/F1..F24/组合键/非法值/截断 */
  {
    yw_shell_hotkey_st stHk;
    char acOut[64];
    char acGuard[16];
    size_t uLen = 0u;

    yw_shell_hotkey_init_default(&stHk);
    uLen = yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_MACOS, acOut, sizeof(acOut));
    t_check("TC-L1-03: RALT macOS -> 右 Option",
            (uLen == strlen(acOut)) && (0 == strcmp(acOut, "右 Option")));
    uLen = yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_WINDOWS, acOut, sizeof(acOut));
    t_check("TC-L1-03: RALT Win -> 右 Alt",
            (uLen == strlen(acOut)) && (0 == strcmp(acOut, "右 Alt")));
    uLen = yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acOut, sizeof(acOut));
    t_check("TC-L1-03: RALT Linux -> 右 Alt",
            (uLen == strlen(acOut)) && (0 == strcmp(acOut, "右 Alt")));

    stHk.u16Keycode = YW_SHELL_KEY_LMETA;
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_MACOS, acOut, sizeof(acOut));
    t_check("TC-L1-03: LMETA macOS -> 左 Cmd", 0 == strcmp(acOut, "左 Cmd"));
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_WINDOWS, acOut, sizeof(acOut));
    t_check("TC-L1-03: LMETA Win -> 左 Win", 0 == strcmp(acOut, "左 Win"));
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acOut, sizeof(acOut));
    t_check("TC-L1-03: LMETA Linux -> 左 Super", 0 == strcmp(acOut, "左 Super"));

    stHk.u16Keycode = YW_SHELL_KEY_FN;
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_MACOS, acOut, sizeof(acOut));
    t_check("TC-L1-03: FN -> Fn", 0 == strcmp(acOut, "Fn"));

    yw_shell_hotkey_init_default(&stHk);
    stHk.u8Kind = (uint8)YW_SHELL_HK_FKEY;
    stHk.u16Keycode = YW_SHELL_KEY_F1;
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acOut, sizeof(acOut));
    t_check("TC-L1-03: F1 -> F1", 0 == strcmp(acOut, "F1"));
    stHk.u16Keycode = YW_SHELL_KEY_F24;
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acOut, sizeof(acOut));
    t_check("TC-L1-03: F24 -> F24", 0 == strcmp(acOut, "F24"));

    yw_shell_hotkey_init_default(&stHk);
    stHk.u8Kind = (uint8)YW_SHELL_HK_COMBO;
    stHk.u32ModMask = YW_SHELL_MOD_META | YW_SHELL_MOD_SHIFT;
    stHk.u16Keycode = (uint16)'v';
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_MACOS, acOut, sizeof(acOut));
    t_check("TC-L1-03: META+Shift+V macOS -> Cmd+Shift+V", 0 == strcmp(acOut, "Cmd+Shift+V"));
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_WINDOWS, acOut, sizeof(acOut));
    t_check("TC-L1-03: META+Shift+V Win -> Win+Shift+V", 0 == strcmp(acOut, "Win+Shift+V"));
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acOut, sizeof(acOut));
    t_check("TC-L1-03: META+Shift+V Linux -> Super+Shift+V", 0 == strcmp(acOut, "Super+Shift+V"));

    stHk.u32ModMask = YW_SHELL_MOD_CTRL | YW_SHELL_MOD_ALT;
    stHk.u16Keycode = YW_SHELL_KEY_SPACE;
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_MACOS, acOut, sizeof(acOut));
    t_check("TC-L1-03: Ctrl+Alt+Space macOS -> Ctrl+Option+Space",
            0 == strcmp(acOut, "Ctrl+Option+Space"));
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acOut, sizeof(acOut));
    t_check("TC-L1-03: Ctrl+Alt+Space Linux -> Ctrl+Alt+Space",
            0 == strcmp(acOut, "Ctrl+Alt+Space"));

    /* 非法值回落默认 */
    (void)yw_shell_hotkey_format_utf8(NULL, (uint8)YW_CLIENT_OS_MACOS, acOut, sizeof(acOut));
    t_check("TC-L1-03: NULL macOS fallback -> 右 Option", 0 == strcmp(acOut, "右 Option"));
    memset(&stHk, 0, sizeof(stHk));
    stHk.u8Kind = (uint8)YW_SHELL_HK_SINGLE_MOD;
    stHk.u16Keycode = YW_SHELL_KEY_LSHIFT;
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acOut, sizeof(acOut));
    t_check("TC-L1-03: invalid single mod fallback -> 右 Alt", 0 == strcmp(acOut, "右 Alt"));
    stHk.u8Kind = (uint8)YW_SHELL_HK_COMBO;
    stHk.u32ModMask = 0u;
    stHk.u16Keycode = (uint16)'v';
    (void)yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acOut, sizeof(acOut));
    t_check("TC-L1-03: combo zero mods fallback -> 右 Alt", 0 == strcmp(acOut, "右 Alt"));

    /* 小缓冲 UTF-8 安全截断无溢出 */
    yw_shell_hotkey_init_default(&stHk);
    t_check("TC-L1-03: NULL/0 cap returns 0",
            (0u == yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, NULL, 16u)) &&
                (0u == yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acOut, 0u)));

    memset(acGuard, 0x5A, sizeof(acGuard));
    uLen = yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acGuard, 3u);
    t_check("TC-L1-03: uCap=3 avoids splitting 3B UTF-8 char",
            (0u == uLen) && ('\0' == acGuard[0]) && (0x5A == acGuard[3]));

    memset(acGuard, 0x5A, sizeof(acGuard));
    uLen = yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acGuard, 4u);
    t_check("TC-L1-03: uCap=4 keeps complete UTF-8 char without overflow",
            (3u == uLen) && (0 == strcmp(acGuard, "右")) && (0x5A == acGuard[4]));

    stHk.u8Kind = (uint8)YW_SHELL_HK_COMBO;
    stHk.u32ModMask = YW_SHELL_MOD_META | YW_SHELL_MOD_SHIFT;
    stHk.u16Keycode = (uint16)'v';
    memset(acGuard, 0x5A, sizeof(acGuard));
    uLen = yw_shell_hotkey_format_utf8(&stHk, (uint8)YW_CLIENT_OS_LINUX, acGuard, 6u);
    t_check("TC-L1-03: uCap=6 truncates Super+Shift+V cleanly without overflow",
            (5u == uLen) && (0 == strcmp(acGuard, "Super")) && (0x5A == acGuard[6]));
  }
  return;
}

/* ==========================================================================
 * 场景 7：L1-B1-02 (YW-106) 快照 acAsrModel 解码 + 模型偏好解析 + 远端菜单标签格式化
 * ========================================================================== */

static void test_scene7_yw106_b1_shell_common_contract(void)
{
  /* 1. yw_shell_p1_decode_snapshot 解码 YW_T_ASR_MODEL */
  {
    uint8 au8Wire[256];
    dm_tlv_wr_st stWr;
    yw_shell_p1_snapshot_st stSnap;

    memset(&stSnap, 0, sizeof(stSnap));
    dm_tlv_wr_init(&stWr, au8Wire, sizeof(au8Wire));
    (void)dm_tlv_put_u8(&stWr, YW_T_VOICE_LANG, 1u);
    (void)dm_tlv_put_str(&stWr, YW_T_ASR_MODEL, "sensevoice");
    t_check("L1-B1-02: decode_snapshot decodes YW_T_ASR_MODEL='sensevoice'",
            (0 == yw_shell_p1_decode_snapshot(au8Wire, dm_tlv_wr_len(&stWr), &stSnap)) &&
                (1u == stSnap.u8VoiceLang) && (0 == strcmp(stSnap.acAsrModel, "sensevoice")));

    dm_tlv_wr_init(&stWr, au8Wire, sizeof(au8Wire));
    (void)dm_tlv_put_str(&stWr, YW_T_ASR_MODEL, "");
    t_check("L1-B1-02: decode_snapshot clears acAsrModel on empty TLV",
            (0 == yw_shell_p1_decode_snapshot(au8Wire, dm_tlv_wr_len(&stWr), &stSnap)) &&
                ('\0' == stSnap.acAsrModel[0]));
  }

  /* 2. yw_shell_p1_parse_asr_model_pref 全真值表 */
  t_check("L1-B1-02: parse_asr_model_pref auto/empty/NULL/unknown",
          (YW_SHELL_ASR_PREF_AUTO == yw_shell_p1_parse_asr_model_pref(NULL)) &&
              (YW_SHELL_ASR_PREF_AUTO == yw_shell_p1_parse_asr_model_pref("")) &&
              (YW_SHELL_ASR_PREF_AUTO == yw_shell_p1_parse_asr_model_pref("auto")) &&
              (YW_SHELL_ASR_PREF_AUTO == yw_shell_p1_parse_asr_model_pref("AUTO")) &&
              (YW_SHELL_ASR_PREF_AUTO == yw_shell_p1_parse_asr_model_pref("unknown-model")));
  t_check(
      "L1-B1-02: parse_asr_model_pref qwen3 aliases",
      (YW_SHELL_ASR_PREF_QWEN3 == yw_shell_p1_parse_asr_model_pref("qwen3")) &&
          (YW_SHELL_ASR_PREF_QWEN3 == yw_shell_p1_parse_asr_model_pref("QWEN3-ASR")) &&
          (YW_SHELL_ASR_PREF_QWEN3 == yw_shell_p1_parse_asr_model_pref("qwen3-asr-0.6b-int8")) &&
          (YW_SHELL_ASR_PREF_QWEN3 ==
           yw_shell_p1_parse_asr_model_pref("qwen3-asr-0.6b-int8-yiwei")));
  t_check(
      "L1-B1-02: parse_asr_model_pref sensevoice aliases",
      (YW_SHELL_ASR_PREF_SENSEVOICE == yw_shell_p1_parse_asr_model_pref("sensevoice")) &&
          (YW_SHELL_ASR_PREF_SENSEVOICE == yw_shell_p1_parse_asr_model_pref("SenseVoice-Small")) &&
          (YW_SHELL_ASR_PREF_SENSEVOICE ==
           yw_shell_p1_parse_asr_model_pref("sensevoice-small-yiwei")));

  /* 3. yw_shell_remote_asr_format_menu_label LAN/公网/空model/UTF-8截断/零密钥泄露 */
  {
    yw_shell_remote_asr_cfg_st stCfg;
    char acOut[128];
    char acGuard[16];
    int bIsLan = -1;

    yw_shell_remote_asr_cfg_defaults(&stCfg);
    t_check("L1-B1-02: format_menu_label rejects NULL/empty/zero-cap",
            (0 == yw_shell_remote_asr_format_menu_label(NULL, &bIsLan, acOut, sizeof(acOut))) &&
                (0 == bIsLan) &&
                (0 == yw_shell_remote_asr_format_menu_label(&stCfg, &bIsLan, acOut, sizeof(acOut))) &&
                ('\0' == acOut[0]) &&
                (0 == yw_shell_remote_asr_format_menu_label(&stCfg, NULL, acOut, 0u)));

    (void)snprintf(stCfg.acEndpointUrl, sizeof(stCfg.acEndpointUrl), "%s",
                   "http://api.example.com/v1/audio/transcriptions");
    t_check("L1-B1-02: format_menu_label rejects public http URL",
            (0 == yw_shell_remote_asr_format_menu_label(&stCfg, &bIsLan, acOut, sizeof(acOut))) &&
                (0 == bIsLan) && ('\0' == acOut[0]));

    (void)snprintf(stCfg.acEndpointUrl, sizeof(stCfg.acEndpointUrl), "%s",
                   "http://127.0.0.1:8765/v1/audio/transcriptions");
    (void)snprintf(stCfg.acModel, sizeof(stCfg.acModel), "%s", "Qwen3-ASR");
    (void)snprintf(stCfg.acApiKeyEnc, sizeof(stCfg.acApiKeyEnc), "%s",
                   "dpapi:SECRET_KEY_NEVER_PRINT");
    t_check("L1-B1-02: format_menu_label LAN 127.0.0.1 with model + no key leak",
            (1 == yw_shell_remote_asr_format_menu_label(&stCfg, &bIsLan, acOut, sizeof(acOut))) &&
                (1 == bIsLan) && (0 == strcmp(acOut, "局域网服务（Qwen3-ASR）")) &&
                (NULL == strstr(acOut, "SECRET")) && (NULL == strstr(acOut, "dpapi:")));

    (void)snprintf(stCfg.acEndpointUrl, sizeof(stCfg.acEndpointUrl), "%s",
                   "http://192.168.1.50:8765/v1/audio/transcriptions");
    (void)snprintf(stCfg.acModel, sizeof(stCfg.acModel), "%s", "   ");
    t_check("L1-B1-02: format_menu_label LAN 192.168.x.x empty/blank model falls back to host",
            (1 == yw_shell_remote_asr_format_menu_label(&stCfg, &bIsLan, acOut, sizeof(acOut))) &&
                (1 == bIsLan) && (0 == strcmp(acOut, "局域网服务（192.168.1.50）")));

    (void)snprintf(stCfg.acEndpointUrl, sizeof(stCfg.acEndpointUrl), "%s",
                   "http://mac-studio.local:8080/v1");
    stCfg.acModel[0] = '\0';
    t_check("L1-B1-02: format_menu_label LAN .local falls back to host",
            (1 == yw_shell_remote_asr_format_menu_label(&stCfg, &bIsLan, acOut, sizeof(acOut))) &&
                (1 == bIsLan) && (0 == strcmp(acOut, "局域网服务（mac-studio.local）")));

    (void)snprintf(stCfg.acEndpointUrl, sizeof(stCfg.acEndpointUrl), "%s",
                   "https://API.Example.COM/v1/audio/transcriptions");
    stCfg.acModel[0] = '\0';
    t_check("L1-B1-02: format_menu_label public HTTPS empty model falls back to lowercase host",
            (1 == yw_shell_remote_asr_format_menu_label(&stCfg, &bIsLan, acOut, sizeof(acOut))) &&
                (0 == bIsLan) && (0 == strcmp(acOut, "云端服务（api.example.com）")));

    (void)snprintf(stCfg.acModel, sizeof(stCfg.acModel), "%s", "whisper-large-v3-turbo");
    t_check("L1-B1-02: format_menu_label public HTTPS with model (<=24 chars)",
            (1 == yw_shell_remote_asr_format_menu_label(&stCfg, &bIsLan, acOut, sizeof(acOut))) &&
                (0 == bIsLan) && (0 == strcmp(acOut, "云端服务（whisper-large-v3-turbo）")));

    /* 精确 24 UTF-8 字符不截断 */
    (void)snprintf(stCfg.acModel, sizeof(stCfg.acModel), "%s", "123456789012345678901234");
    t_check("L1-B1-02: format_menu_label exact 24 chars not truncated",
            (1 == yw_shell_remote_asr_format_menu_label(&stCfg, &bIsLan, acOut, sizeof(acOut))) &&
                (0 == strcmp(acOut, "云端服务（123456789012345678901234）")));

    /* 超 24 ASCII 字符截断加 "…" */
    (void)snprintf(stCfg.acModel, sizeof(stCfg.acModel), "%s", "abcdefghijklmnopqrstuvwxyz0123");
    t_check("L1-B1-02: format_menu_label >24 ASCII chars truncated with ellipsis",
            (1 == yw_shell_remote_asr_format_menu_label(&stCfg, &bIsLan, acOut, sizeof(acOut))) &&
                (0 == strcmp(acOut, "云端服务（abcdefghijklmnopqrstuvwx…）")));

    /* 超 24 中文 UTF-8 字符安全截断加 "…" */
    (void)snprintf(stCfg.acEndpointUrl, sizeof(stCfg.acEndpointUrl), "%s",
                   "http://localhost:8765/v1");
    (void)snprintf(stCfg.acModel, sizeof(stCfg.acModel), "%s",
                   "一二三四五六七八九十一二三四五六七八九十一二三四五六");
    t_check("L1-B1-02: format_menu_label >24 UTF-8 CJK chars truncated safely",
            (1 == yw_shell_remote_asr_format_menu_label(&stCfg, &bIsLan, acOut, sizeof(acOut))) &&
                (1 == bIsLan) &&
                (0 == strcmp(acOut, "局域网服务（一二三四五六七八九十一二三四五六七八九十一二三四…）")));

    /* 小缓冲 UTF-8 安全截断无溢出（"局域网服务" 每个字 3B，uCap=11 -> 留 9B "局域网"） */
    memset(acGuard, 0x5A, sizeof(acGuard));
    t_check("L1-B1-02: format_menu_label small cap avoids splitting UTF-8 char",
            (1 == yw_shell_remote_asr_format_menu_label(&stCfg, &bIsLan, acGuard, 11u)) &&
                (0 == strcmp(acGuard, "局域网")) && (0x5A == acGuard[11]));
  }
  return;
}

int main(int argc, char **argv)
{
  const char *pcDaemonBin = (argc >= 2) ? argv[1] : NULL;
  const char *pcRimeDir = (argc >= 3) ? argv[2] : NULL;
  const char *pcWorkDir = (argc >= 4) ? argv[3] : NULL;

  (void)signal(SIGPIPE, SIG_IGN);

  /* 参数边界校验 */
  t_check("edge: create(NULL) returns NULL", NULL == yw_shell_ipc_create(NULL));
  t_check("edge: state_get(NULL) returns DISCONNECTED",
          YW_IPC_ST_DISCONNECTED == yw_shell_ipc_state_get(NULL));
  t_check("edge: pump_notify(NULL) returns DM_PLUG_ERR_ARG",
          DM_PLUG_ERR_ARG == yw_shell_ipc_pump_notify(NULL));
  t_check("edge: call(NULL, NULL) returns DM_PLUG_ERR_ARG",
          DM_PLUG_ERR_ARG == yw_shell_ipc_call(NULL, NULL));
  yw_shell_ipc_destroy(NULL);

  if ((NULL != pcDaemonBin) && (NULL != pcRimeDir) && (NULL != pcWorkDir))
  {
    test_scene1_real_daemon(pcDaemonBin, pcRimeDir, pcWorkDir);
  }
  else
  {
    t_check("scene1: daemon CLI args provided", 0);
  }

  test_scene2_large_payload_and_oversize();
  test_scene3_inflight_and_idle_notify();
  test_scene4_shared_deadline_and_cancel();
  test_scene5_fail_open_backoff_recovery();
  test_scene6_yw077_shell_common_contract();
  test_scene7_yw106_b1_shell_common_contract();

  printf("[test_shell_ipc] pass=%d fail=%d\n", g_iPass, g_iFail);
  return (0 == g_iFail) ? 0 : 1;
}
