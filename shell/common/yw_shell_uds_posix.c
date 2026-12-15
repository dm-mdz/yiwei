/**
 ******************************************************************************
 * @file    yw_shell_uds_posix.c
 * @brief   macOS / Linux 外壳共用非阻塞 POSIX UDS 传输适配器与单调毫秒时钟实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_shell_uds_posix.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

uint64 yw_shell_uds_mono_ms(void)
{
  struct timespec stTs;
  memset(&stTs, 0, sizeof(stTs));
  (void)clock_gettime(CLOCK_MONOTONIC, &stTs);
  return ((uint64)stTs.tv_sec * 1000ULL) + ((uint64)stTs.tv_nsec / 1000000ULL);
}

static uint64 yw__uds_clock_ms(dm_io void *pvOs)
{
  yw_shell_uds_posix_st *pstUds = (yw_shell_uds_posix_st *)pvOs;
  if ((NULL != pstUds) && (NULL != pstUds->pfClockMs))
  {
    return pstUds->pfClockMs(pstUds->pvUser);
  }
  return yw_shell_uds_mono_ms();
}

void yw_shell_uds_posix_init(dm_out yw_shell_uds_posix_st *pstUds, dm_io void *pvUser)
{
  if (NULL == pstUds)
  {
    return;
  }
  memset(pstUds, 0, sizeof(*pstUds));
  pstUds->iFd = -1;
  pstUds->pvUser = pvUser;
  return;
}

static void yw_shell_uds_posix_close(dm_io yw_shell_uds_posix_st *pstUds)
{
  if (NULL == pstUds)
  {
    return;
  }
  if (pstUds->iFd >= 0)
  {
    if (NULL != pstUds->pfOnFdChanged)
    {
      pstUds->pfOnFdChanged(pstUds->pvUser, -1);
    }
    (void)close(pstUds->iFd);
    pstUds->iFd = -1;
  }
  return;
}

static void yw__uds_io_close(dm_io void *pvOs)
{
  yw_shell_uds_posix_close((yw_shell_uds_posix_st *)pvOs);
  return;
}

static int yw__uds_io_connect(dm_io void *pvOs, dm_in const char *pcEndpoint,
                              dm_in uint32 u32TimeoutMs)
{
  yw_shell_uds_posix_st *pstUds = (yw_shell_uds_posix_st *)pvOs;
  struct sockaddr_un stAddr;
  int iFd = -1;
  int iFlags = 0;
  int iRc = 0;

  if ((NULL == pstUds) || (NULL == pcEndpoint))
  {
    return DM_PLUG_ERR_ARG;
  }
  yw_shell_uds_posix_close(pstUds);

  if (strlen(pcEndpoint) >= sizeof(stAddr.sun_path))
  {
    return DM_PLUG_ERR_ARG;
  }
  if (0u != pstUds->u8CheckOwnerMode0600)
  {
    struct stat stSock;
    if (0 == lstat(pcEndpoint, &stSock))
    {
      if (!S_ISSOCK(stSock.st_mode) || (stSock.st_uid != geteuid()) ||
          (0u != ((unsigned int)stSock.st_mode & 0077u)))
      {
        return DM_PLUG_ERR_NOT_CON;
      }
    }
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
  if ((iFlags < 0) ||
      (0 != fcntl(iFd, F_SETFL, (int)((unsigned int)iFlags | (unsigned int)O_NONBLOCK))))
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
      if (NULL != pstUds->pfOnConnectFail)
      {
        pstUds->pfOnConnectFail(pstUds->pvUser);
      }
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
        if (NULL != pstUds->pfOnConnectFail)
        {
          pstUds->pfOnConnectFail(pstUds->pvUser);
        }
        return DM_PLUG_ERR_NOT_CON;
      }
    }
  }

  pstUds->iFd = iFd;
  if (NULL != pstUds->pfOnFdChanged)
  {
    pstUds->pfOnFdChanged(pstUds->pvUser, iFd);
  }
  return DM_PLUG_OK;
}

static int yw__uds_io_write_all(dm_io void *pvOs, dm_in const yw_shell_write_io_st *pstW)
{
  yw_shell_uds_posix_st *pstUds = (yw_shell_uds_posix_st *)pvOs;
  uint64 u64Start = yw__uds_clock_ms(pvOs);
  size_t uHeadOff = 0u;
  size_t uBodyOff = 0u;

  if ((NULL == pstUds) || (pstUds->iFd < 0) || (NULL == pstW))
  {
    return DM_PLUG_ERR_NOT_CON;
  }
  while ((uHeadOff < pstW->uHeadLen) || (uBodyOff < pstW->uBodyLen))
  {
    struct iovec astIov[2];
    int iNiov = 0;
    ssize_t iWritten = 0;

    if (uHeadOff < pstW->uHeadLen)
    {
      astIov[iNiov].iov_base = (void *)(uintptr_t)((const uint8 *)pstW->pvHead + uHeadOff);
      astIov[iNiov].iov_len = pstW->uHeadLen - uHeadOff;
      iNiov++;
    }
    if (uBodyOff < pstW->uBodyLen)
    {
      astIov[iNiov].iov_base = (void *)(uintptr_t)((const uint8 *)pstW->pvBody + uBodyOff);
      astIov[iNiov].iov_len = pstW->uBodyLen - uBodyOff;
      iNiov++;
    }
#ifdef MSG_NOSIGNAL
    {
      struct msghdr stMsg;
      memset(&stMsg, 0, sizeof(stMsg));
      stMsg.msg_iov = astIov;
#ifdef __APPLE__
      stMsg.msg_iovlen = iNiov;
#else
      stMsg.msg_iovlen = (size_t)iNiov;
#endif
      iWritten = sendmsg(pstUds->iFd, &stMsg, MSG_NOSIGNAL);
    }
#else
    iWritten = writev(pstUds->iFd, astIov, iNiov);
#endif
    if (iWritten > 0)
    {
      size_t uAdv = (size_t)iWritten;
      if (uHeadOff < pstW->uHeadLen)
      {
        size_t uRem = pstW->uHeadLen - uHeadOff;
        size_t uTake = (uAdv < uRem) ? uAdv : uRem;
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
      uint64 u64Elapsed = yw__uds_clock_ms(pvOs) - u64Start;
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

static int yw__uds_io_poll_read(dm_io void *pvOs, dm_out uint8 *pu8Buf, dm_in size_t uCap,
                                dm_in uint32 u32TimeoutMs, dm_out size_t *puRead)
{
  yw_shell_uds_posix_st *pstUds = (yw_shell_uds_posix_st *)pvOs;
  uint64 u64Start = yw__uds_clock_ms(pvOs);

  if ((NULL == pstUds) || (pstUds->iFd < 0) || (NULL == pu8Buf) || (NULL == puRead))
  {
    return DM_PLUG_ERR_NOT_CON;
  }
  *puRead = 0u;

  for (;;)
  {
    struct pollfd stPfd;
    uint64 u64Elapsed = yw__uds_clock_ms(pvOs) - u64Start;
    int iWait = 0;
    int iPr = 0;
    ssize_t iNr = 0;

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

void yw_shell_uds_posix_fill_ops(dm_io yw_shell_uds_posix_st *pstUds,
                                 dm_out yw_shell_io_ops_st *pstOps)
{
  if ((NULL == pstUds) || (NULL == pstOps))
  {
    return;
  }
  memset(pstOps, 0, sizeof(*pstOps));
  pstOps->pfConnect = yw__uds_io_connect;
  pstOps->pfClose = yw__uds_io_close;
  pstOps->pfWriteAll = yw__uds_io_write_all;
  pstOps->pfPollRead = yw__uds_io_poll_read;
  pstOps->pfMonoMs = yw__uds_clock_ms;
  pstOps->pvOs = pstUds;
  return;
}
