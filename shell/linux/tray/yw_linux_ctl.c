/**
 ******************************************************************************
 * @file    yw_linux_ctl.c
 * @brief   Linux 本地 0600 UDS 轻量控制通道服务端与客户端实现（纯 POSIX libc，0 GTK）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_linux_ctl.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define YW_LNX_CTL_BATCH_MAX 16u
#define YW_LNX_CTL_CLIENT_IO_MS 50u

struct yw_linux_ctl_srv
{
  int iListenFd;
  char acSockPath[108];
  yw_linux_ctl_handler_cb pfHandler;
  void *pvUser;
};

static uint64_t yw_lnx_ctl__mono_ms(void)
{
  struct timespec stTs;
  if (0 != clock_gettime(CLOCK_MONOTONIC, &stTs))
  {
    return 0u;
  }
  return ((uint64_t)stTs.tv_sec * 1000u) + ((uint64_t)stTs.tv_nsec / 1000000u);
}

static int yw_linux_ctl_default_path(dm_out char *pcOut, dm_in size_t uCap);

static int yw_lnx_ctl__resolve_path(dm_in const char *pcSockPath, dm_out char *pcOut,
                                    dm_in size_t uCap)
{
  int iWr = 0;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return YW_LNX_CTL_ERR_ARG;
  }
  if ((NULL != pcSockPath) && ('\0' != pcSockPath[0]))
  {
    iWr = snprintf(pcOut, uCap, "%s", pcSockPath);
    if ((iWr <= 0) || ((size_t)iWr >= uCap))
    {
      pcOut[0] = '\0';
      return YW_LNX_CTL_ERR_ARG;
    }
    return YW_LNX_CTL_OK;
  }
  return yw_linux_ctl_default_path(pcOut, uCap);
}

static int yw_lnx_ctl__line_is_safe(dm_in const char *pcLine, dm_in size_t uLen)
{
  size_t uI = 0u;

  if ((NULL == pcLine) || (0u == uLen) || (uLen >= YW_LNX_CTL_LINE_MAX))
  {
    return 0;
  }
  for (uI = 0u; uI < uLen; uI++)
  {
    unsigned char u8Ch = (unsigned char)pcLine[uI];
    if ((u8Ch < 0x20u) && ('\t' != u8Ch))
    {
      return 0;
    }
    if (0x7Fu == u8Ch)
    {
      return 0;
    }
  }
  return 1;
}

static int yw_lnx_ctl__arg_is_safe(dm_in const char *pcArg, dm_in size_t uLen)
{
  size_t uI = 0u;

  if ((NULL == pcArg) || (uLen >= YW_LNX_CTL_ARG_CAP))
  {
    return 0;
  }
  for (uI = 0u; uI < uLen; uI++)
  {
    unsigned char u8Ch = (unsigned char)pcArg[uI];
    if ((u8Ch < 0x20u) || (0x7Fu == u8Ch))
    {
      return 0;
    }
  }
  return 1;
}

static void yw_lnx_ctl__copy_utf8(dm_out char *pcDst, dm_in size_t uCap, dm_in const char *pcSrc,
                                  dm_in size_t uLen)
{
  size_t uCopy = uLen;

  if ((NULL == pcDst) || (0u == uCap))
  {
    return;
  }
  if (uCopy >= uCap)
  {
    uCopy = uCap - 1u;
    while ((uCopy > 0u) && (0x80u == (((uint8_t)pcSrc[uCopy]) & 0xC0u)))
    {
      uCopy--;
    }
  }
  if (uCopy > 0u)
  {
    memcpy(pcDst, pcSrc, uCopy);
  }
  pcDst[uCopy] = '\0';
}

typedef struct yw_lnx_ctl_cmd_entry
{
  const char *pcName;
  size_t uLen;
  yw_linux_ctl_cmd_et eCmd;
} yw_lnx_ctl_cmd_entry_st;

static const yw_lnx_ctl_cmd_entry_st s_astCtlCmds[] = {
    {"voice-toggle", 12u, YW_LNX_CTL_CMD_VOICE_TOGGLE},
    {"panel", 5u, YW_LNX_CTL_CMD_PANEL},
    {"status", 6u, YW_LNX_CTL_CMD_STATUS},
    {"orb-del", 7u, YW_LNX_CTL_CMD_ORB_DEL},
    {"orb-del-word", 12u, YW_LNX_CTL_CMD_ORB_DEL_WORD},
    {"orb-undo", 8u, YW_LNX_CTL_CMD_ORB_UNDO},
    {"orb-enter", 9u, YW_LNX_CTL_CMD_ORB_ENTER},
    {"orb-toggle", 10u, YW_LNX_CTL_CMD_ORB_TOGGLE},
    {"orb-hide", 8u, YW_LNX_CTL_CMD_ORB_HIDE},
    {"orb-state", 9u, YW_LNX_CTL_CMD_ORB_STATE},
    {"capture", 7u, YW_LNX_CTL_CMD_CAPTURE},
    {"capture-long", 12u, YW_LNX_CTL_CMD_CAPTURE_LONG},
    {"toggle-lang", 11u, YW_LNX_CTL_CMD_TOGGLE_LANG},
    {"panel-settings", 14u, YW_LNX_CTL_CMD_PANEL_SETTINGS},
    {"panel-toolbox", 13u, YW_LNX_CTL_CMD_PANEL_TOOLBOX},
    {"voice-cancel", 12u, YW_LNX_CTL_CMD_VOICE_CANCEL},
    {"voice-copy-done", 15u, YW_LNX_CTL_CMD_VOICE_COPY_DONE},
    {"voice-dismiss", 13u, YW_LNX_CTL_CMD_VOICE_DISMISS},
    {"restart", 7u, YW_LNX_CTL_CMD_RESTART},
    {"quit", 4u, YW_LNX_CTL_CMD_QUIT},
    {"orb-toolbox-state", 17u, YW_LNX_CTL_CMD_ORB_TOOLBOX_STATE},
    {"panel-remote-asr", 16u, YW_LNX_CTL_CMD_PANEL_REMOTE_ASR},
};

static yw_linux_ctl_cmd_et yw_lnx_ctl__match_simple(dm_in const char *pcLine, dm_in size_t uLen)
{
  size_t uI = 0u;
  const size_t uCnt = sizeof(s_astCtlCmds) / sizeof(s_astCtlCmds[0]);

  for (uI = 0u; uI < uCnt; uI++)
  {
    if ((s_astCtlCmds[uI].uLen == uLen) && (0 == memcmp(pcLine, s_astCtlCmds[uI].pcName, uLen)))
    {
      return s_astCtlCmds[uI].eCmd;
    }
  }
  return YW_LNX_CTL_CMD_UNKNOWN;
}

static int yw_lnx_ctl__parse_param_cmd(dm_in const char *pcLine, dm_in size_t uLen,
                                       dm_out yw_linux_ctl_req_st *pstReq)
{
  if ((16u == uLen) && (0 == memcmp(pcLine, "set-voice-lang ", 15u)))
  {
    char cLang = pcLine[15];
    if (('0' == cLang) || ('1' == cLang) || ('2' == cLang))
    {
      pstReq->eCmd = YW_LNX_CTL_CMD_SET_VOICE_LANG;
      pstReq->acArg[0] = cLang;
      pstReq->acArg[1] = '\0';
      return YW_LNX_CTL_OK;
    }
    return YW_LNX_CTL_ERR_PROTO;
  }
  if ((13u == uLen) && (0 == memcmp(pcLine, "set-voice-mic", 13u)))
  {
    pstReq->eCmd = YW_LNX_CTL_CMD_SET_VOICE_MIC;
    pstReq->acArg[0] = '\0';
    return YW_LNX_CTL_OK;
  }
  if ((uLen >= 14u) && (0 == memcmp(pcLine, "set-voice-mic ", 14u)))
  {
    const char *pcArg = pcLine + 14u;
    size_t uArgLen = uLen - 14u;
    if (0 == yw_lnx_ctl__arg_is_safe(pcArg, uArgLen))
    {
      return YW_LNX_CTL_ERR_PROTO;
    }
    pstReq->eCmd = YW_LNX_CTL_CMD_SET_VOICE_MIC;
    if (uArgLen > 0u)
    {
      memcpy(pstReq->acArg, pcArg, uArgLen);
    }
    pstReq->acArg[uArgLen] = '\0';
    return YW_LNX_CTL_OK;
  }
  if ((uLen > 14u) && (0 == memcmp(pcLine, "set-asr-model ", 14u)))
  {
    const char *pcArg = pcLine + 14u;
    size_t uArgLen = uLen - 14u;
    if (((4u == uArgLen) && (0 == memcmp(pcArg, "auto", 4u))) ||
        ((5u == uArgLen) && (0 == memcmp(pcArg, "qwen3", 5u))) ||
        ((10u == uArgLen) && (0 == memcmp(pcArg, "sensevoice", 10u))) ||
        ((6u == uArgLen) && (0 == memcmp(pcArg, "remote", 6u))))
    {
      pstReq->eCmd = YW_LNX_CTL_CMD_SET_ASR_MODEL;
      memcpy(pstReq->acArg, pcArg, uArgLen);
      pstReq->acArg[uArgLen] = '\0';
      return YW_LNX_CTL_OK;
    }
    return YW_LNX_CTL_ERR_PROTO;
  }
  return YW_LNX_CTL_ERR_PROTO;
}

int yw_linux_ctl_parse_line(dm_in const char *pcLine, dm_in size_t uLen,
                            dm_out yw_linux_ctl_req_st *pstReq)
{
  yw_linux_ctl_cmd_et eSimple = YW_LNX_CTL_CMD_UNKNOWN;

  if (NULL == pstReq)
  {
    return YW_LNX_CTL_ERR_ARG;
  }
  memset(pstReq, 0, sizeof(*pstReq));
  if (0 == yw_lnx_ctl__line_is_safe(pcLine, uLen))
  {
    return YW_LNX_CTL_ERR_PROTO;
  }
  eSimple = yw_lnx_ctl__match_simple(pcLine, uLen);
  if (YW_LNX_CTL_CMD_UNKNOWN != eSimple)
  {
    pstReq->eCmd = eSimple;
    return YW_LNX_CTL_OK;
  }
  if (YW_LNX_CTL_OK == yw_lnx_ctl__parse_param_cmd(pcLine, uLen, pstReq))
  {
    return YW_LNX_CTL_OK;
  }
  if ((3u == uLen) && (0 == memcmp(pcLine, "ctx", 3u)))
  {
    pstReq->eCmd = YW_LNX_CTL_CMD_CTX;
    pstReq->u32TermCount = 0u;
    return YW_LNX_CTL_OK;
  }
  if ((uLen >= 4u) && (0 == memcmp(pcLine, "ctx ", 4u)))
  {
    size_t uPos = 4u;
    pstReq->eCmd = YW_LNX_CTL_CMD_CTX;
    while ((uPos < uLen) && (pstReq->u32TermCount < YW_LNX_CTL_CTX_MAX))
    {
      size_t uStart = uPos;
      while ((uPos < uLen) && ('\t' != pcLine[uPos]))
      {
        uPos++;
      }
      if (uPos > uStart)
      {
        yw_lnx_ctl__copy_utf8(pstReq->aacTerms[pstReq->u32TermCount], YW_LNX_CTL_CTX_TERM_CAP,
                              pcLine + uStart, uPos - uStart);
        if ('\0' != pstReq->aacTerms[pstReq->u32TermCount][0])
        {
          pstReq->u32TermCount++;
        }
      }
      if ((uPos < uLen) && ('\t' == pcLine[uPos]))
      {
        uPos++;
      }
    }
    return YW_LNX_CTL_OK;
  }
  return YW_LNX_CTL_ERR_PROTO;
}

static int yw_lnx_ctl__write_timed(dm_in int iFd, dm_in const char *pcData, dm_in size_t uLen,
                                   dm_in uint64_t u64DeadlineMs)
{
  size_t uOff = 0u;

  while (uOff < uLen)
  {
    uint64_t u64Now = yw_lnx_ctl__mono_ms();
    int iWait = (u64Now < u64DeadlineMs) ? (int)(u64DeadlineMs - u64Now) : 0;
    struct pollfd stPfd;
    int iPr = 0;

    stPfd.fd = iFd;
    stPfd.events = POLLOUT;
    stPfd.revents = 0;
    iPr = poll(&stPfd, 1, iWait);
    if (0 == iPr)
    {
      return YW_LNX_CTL_ERR_TIMEOUT;
    }
    if (iPr < 0)
    {
      if (EINTR == errno)
      {
        continue;
      }
      return YW_LNX_CTL_ERR_IO;
    }
    {
      ssize_t nWr = send(iFd, pcData + uOff, uLen - uOff, MSG_NOSIGNAL);
      if (nWr > 0)
      {
        uOff += (size_t)nWr;
      }
      else if ((nWr < 0) && ((EINTR == errno) || (EAGAIN == errno) || (EWOULDBLOCK == errno)))
      {
        continue;
      }
      else
      {
        return YW_LNX_CTL_ERR_IO;
      }
    }
  }
  return YW_LNX_CTL_OK;
}

static int yw_lnx_ctl__read_line_timed(dm_in int iFd, dm_out char *pcBuf, dm_in size_t uCap,
                                       dm_out size_t *puLenOut, dm_in uint64_t u64DeadlineMs)
{
  size_t uLen = 0u;

  if ((NULL == pcBuf) || (uCap < 2u) || (NULL == puLenOut))
  {
    return YW_LNX_CTL_ERR_ARG;
  }
  *puLenOut = 0u;
  while (uLen < (uCap - 1u))
  {
    uint64_t u64Now = yw_lnx_ctl__mono_ms();
    int iWait = (u64Now < u64DeadlineMs) ? (int)(u64DeadlineMs - u64Now) : 0;
    struct pollfd stPfd;
    int iPr = 0;
    ssize_t nRd = 0;
    size_t uI = 0u;

    stPfd.fd = iFd;
    stPfd.events = POLLIN;
    stPfd.revents = 0;
    iPr = poll(&stPfd, 1, iWait);
    if (0 == iPr)
    {
      return YW_LNX_CTL_ERR_TIMEOUT;
    }
    if (iPr < 0)
    {
      if (EINTR == errno)
      {
        continue;
      }
      return YW_LNX_CTL_ERR_IO;
    }
    nRd = recv(iFd, pcBuf + uLen, (uCap - 1u) - uLen, 0);
    if (0 == nRd)
    {
      break;
    }
    if (nRd < 0)
    {
      if ((EINTR == errno) || (EAGAIN == errno) || (EWOULDBLOCK == errno))
      {
        continue;
      }
      return YW_LNX_CTL_ERR_IO;
    }
    for (uI = uLen; uI < (uLen + (size_t)nRd); uI++)
    {
      if ('\n' == pcBuf[uI])
      {
        pcBuf[uI] = '\0';
        *puLenOut = uI;
        return YW_LNX_CTL_OK;
      }
    }
    uLen += (size_t)nRd;
  }
  pcBuf[uLen] = '\0';
  *puLenOut = uLen;
  return (uLen > 0u) ? YW_LNX_CTL_OK : YW_LNX_CTL_ERR_IO;
}

static int yw_lnx_ctl__check_peer_uid(dm_in int iClientFd)
{
#ifdef SO_PEERCRED
  struct ucred stCred;
  socklen_t uLen = (socklen_t)sizeof(stCred);
  memset(&stCred, 0, sizeof(stCred));
  if (0 != getsockopt(iClientFd, SOL_SOCKET, SO_PEERCRED, &stCred, &uLen))
  {
    return YW_LNX_CTL_ERR_PERM;
  }
  if (stCred.uid != geteuid())
  {
    return YW_LNX_CTL_ERR_PERM;
  }
#else
  (void)iClientFd;
#endif
  return YW_LNX_CTL_OK;
}

static void yw_lnx_ctl__handle_client(dm_io yw_linux_ctl_srv_t *pstSrv, dm_in int iClientFd)
{
  char acLine[YW_LNX_CTL_LINE_MAX];
  char acReply[YW_LNX_CTL_RESP_MAX];
  char acWire[YW_LNX_CTL_RESP_MAX + 2u];
  yw_linux_ctl_req_st stReq;
  size_t uLineLen = 0u;
  uint64_t u64Deadline = yw_lnx_ctl__mono_ms() + (uint64_t)YW_LNX_CTL_CLIENT_IO_MS;
  int iRc = YW_LNX_CTL_OK;

  if (YW_LNX_CTL_OK != yw_lnx_ctl__check_peer_uid(iClientFd))
  {
    return;
  }
  iRc = yw_lnx_ctl__read_line_timed(iClientFd, acLine, sizeof(acLine), &uLineLen, u64Deadline);
  if (YW_LNX_CTL_OK != iRc)
  {
    return;
  }
  acReply[0] = '\0';
  if (YW_LNX_CTL_OK != yw_linux_ctl_parse_line(acLine, uLineLen, &stReq))
  {
    (void)snprintf(acWire, sizeof(acWire), "ERR invalid\n");
  }
  else
  {
    if (NULL != pstSrv->pfHandler)
    {
      pstSrv->pfHandler(pstSrv->pvUser, &stReq, acReply, sizeof(acReply));
    }
    if ('\0' == acReply[0])
    {
      (void)snprintf(acWire, sizeof(acWire), "OK\n");
    }
    else
    {
      size_t uRLen = strlen(acReply);
      while ((uRLen > 0u) && (('\n' == acReply[uRLen - 1u]) || ('\r' == acReply[uRLen - 1u])))
      {
        acReply[--uRLen] = '\0';
      }
      (void)snprintf(acWire, sizeof(acWire), "%s\n", acReply);
    }
  }
  u64Deadline = yw_lnx_ctl__mono_ms() + (uint64_t)YW_LNX_CTL_CLIENT_IO_MS;
  (void)yw_lnx_ctl__write_timed(iClientFd, acWire, strlen(acWire), u64Deadline);
}

static int yw_linux_ctl_default_path(dm_out char *pcOut, dm_in size_t uCap)
{
  const char *pcRun = NULL;
  int iWr = 0;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return YW_LNX_CTL_ERR_ARG;
  }
  pcRun = getenv("XDG_RUNTIME_DIR");
  if ((NULL != pcRun) && ('/' == pcRun[0]))
  {
    iWr = snprintf(pcOut, uCap, "%s/yiwei-tray-ctl.sock", pcRun);
  }
  else
  {
    iWr = snprintf(pcOut, uCap, "/tmp/yiwei-tray-ctl-%lu.sock", (unsigned long)geteuid());
  }
  if ((iWr <= 0) || ((size_t)iWr >= uCap))
  {
    pcOut[0] = '\0';
    return YW_LNX_CTL_ERR_ARG;
  }
  return YW_LNX_CTL_OK;
}

yw_linux_ctl_srv_t *yw_linux_ctl_srv_create(dm_in const char *pcSockPath,
                                            dm_in yw_linux_ctl_handler_cb pfHandler,
                                            dm_io void *pvUser)
{
  yw_linux_ctl_srv_t *pstSrv = NULL;
  struct sockaddr_un stAddr;
  struct stat st;
  int iFd = -1;

  pstSrv = (yw_linux_ctl_srv_t *)calloc(1u, sizeof(*pstSrv));
  if (NULL == pstSrv)
  {
    return NULL;
  }
  pstSrv->iListenFd = -1;
  pstSrv->pfHandler = pfHandler;
  pstSrv->pvUser = pvUser;
  if (YW_LNX_CTL_OK !=
      yw_lnx_ctl__resolve_path(pcSockPath, pstSrv->acSockPath, sizeof(pstSrv->acSockPath)))
  {
    free(pstSrv);
    return NULL;
  }
  if (0 == lstat(pstSrv->acSockPath, &st))
  {
    if (!S_ISSOCK(st.st_mode))
    {
      free(pstSrv);
      return NULL;
    }
    (void)unlink(pstSrv->acSockPath);
  }

  iFd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  if (iFd < 0)
  {
    free(pstSrv);
    return NULL;
  }
  memset(&stAddr, 0, sizeof(stAddr));
  stAddr.sun_family = AF_UNIX;
  memcpy(stAddr.sun_path, pstSrv->acSockPath, strlen(pstSrv->acSockPath) + 1u);

  if ((0 != bind(iFd, (const struct sockaddr *)&stAddr, (socklen_t)sizeof(stAddr))) ||
      (0 != chmod(pstSrv->acSockPath, 0600)) || (0 != listen(iFd, 8)))
  {
    (void)close(iFd);
    (void)unlink(pstSrv->acSockPath);
    free(pstSrv);
    return NULL;
  }
  pstSrv->iListenFd = iFd;
  return pstSrv;
}

void yw_linux_ctl_srv_destroy(dm_io yw_linux_ctl_srv_t *pstSrv)
{
  if (NULL == pstSrv)
  {
    return;
  }
  if (pstSrv->iListenFd >= 0)
  {
    (void)close(pstSrv->iListenFd);
    pstSrv->iListenFd = -1;
  }
  if ('\0' != pstSrv->acSockPath[0])
  {
    (void)unlink(pstSrv->acSockPath);
  }
  free(pstSrv);
}

int yw_linux_ctl_srv_fd(dm_in const yw_linux_ctl_srv_t *pstSrv)
{
  return (NULL != pstSrv) ? pstSrv->iListenFd : -1;
}

int yw_linux_ctl_srv_poll(dm_io yw_linux_ctl_srv_t *pstSrv)
{
  int iHandled = 0;

  if ((NULL == pstSrv) || (pstSrv->iListenFd < 0))
  {
    return YW_LNX_CTL_ERR_ARG;
  }
  while ((uint32_t)iHandled < YW_LNX_CTL_BATCH_MAX)
  {
    int iCfd = accept4(pstSrv->iListenFd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (iCfd < 0)
    {
      if ((EAGAIN == errno) || (EWOULDBLOCK == errno))
      {
        break;
      }
      if (EINTR == errno)
      {
        continue;
      }
      return YW_LNX_CTL_ERR_IO;
    }
    yw_lnx_ctl__handle_client(pstSrv, iCfd);
    (void)close(iCfd);
    iHandled++;
  }
  return iHandled;
}

int yw_linux_ctl_send_cmd(dm_in const char *pcSockPath, dm_in const char *pcCmdLine,
                          dm_out char *pcReply, dm_in size_t uReplyCap,
                          dm_in uint32_t u32TimeoutMs)
{
  char acPath[108];
  char acWire[YW_LNX_CTL_LINE_MAX + 2u];
  char acResp[YW_LNX_CTL_RESP_MAX];
  struct stat st;
  struct sockaddr_un stAddr;
  size_t uCmdLen = 0u;
  size_t uRespLen = 0u;
  uint64_t u64Deadline = 0u;
  int iFd = -1;
  int iRc = YW_LNX_CTL_OK;

  if ((NULL != pcReply) && (uReplyCap > 0u))
  {
    pcReply[0] = '\0';
  }
  if (NULL == pcCmdLine)
  {
    return YW_LNX_CTL_ERR_ARG;
  }
  uCmdLen = strlen(pcCmdLine);
  if (0 == yw_lnx_ctl__line_is_safe(pcCmdLine, uCmdLen))
  {
    return YW_LNX_CTL_ERR_PROTO;
  }
  if (YW_LNX_CTL_OK != yw_lnx_ctl__resolve_path(pcSockPath, acPath, sizeof(acPath)))
  {
    return YW_LNX_CTL_ERR_ARG;
  }
  if (0 != lstat(acPath, &st))
  {
    return YW_LNX_CTL_ERR_IO;
  }
  if ((!S_ISSOCK(st.st_mode)) || (st.st_uid != geteuid()) || (0600u != (st.st_mode & 0777u)))
  {
    return YW_LNX_CTL_ERR_PERM;
  }

  iFd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  if (iFd < 0)
  {
    return YW_LNX_CTL_ERR_IO;
  }
  memset(&stAddr, 0, sizeof(stAddr));
  stAddr.sun_family = AF_UNIX;
  memcpy(stAddr.sun_path, acPath, strlen(acPath) + 1u);

  u64Deadline = yw_lnx_ctl__mono_ms() +
                (uint64_t)((u32TimeoutMs > 0u) ? u32TimeoutMs : YW_LNX_CTL_DEFAULT_TIMEOUT_MS);
  if ((0 != connect(iFd, (const struct sockaddr *)&stAddr, (socklen_t)sizeof(stAddr))) &&
      (EINPROGRESS != errno))
  {
    (void)close(iFd);
    return YW_LNX_CTL_ERR_IO;
  }

  memcpy(acWire, pcCmdLine, uCmdLen);
  acWire[uCmdLen] = '\n';
  acWire[uCmdLen + 1u] = '\0';
  iRc = yw_lnx_ctl__write_timed(iFd, acWire, uCmdLen + 1u, u64Deadline);
  if (YW_LNX_CTL_OK == iRc)
  {
    iRc = yw_lnx_ctl__read_line_timed(iFd, acResp, sizeof(acResp), &uRespLen, u64Deadline);
  }
  (void)close(iFd);
  if ((YW_LNX_CTL_OK == iRc) && (NULL != pcReply) && (uReplyCap > 0u))
  {
    yw_lnx_ctl__copy_utf8(pcReply, uReplyCap, acResp, uRespLen);
  }
  return iRc;
}

int yw_linux_ctl_push_ctx(dm_in const char *pcSockPath, dm_in const char *const *ppcTerms,
                          dm_in size_t uTermCnt, dm_in uint32_t u32TimeoutMs)
{
  char acLine[YW_LNX_CTL_LINE_MAX];
  char acReply[64];
  size_t uPos = 0u;
  size_t uAdded = 0u;
  size_t uI = 0u;

  memcpy(acLine, "ctx", 4u);
  uPos = 3u;
  if ((NULL != ppcTerms) && (uTermCnt > 0u))
  {
    for (uI = 0u; (uI < uTermCnt) && (uAdded < YW_LNX_CTL_CTX_MAX); uI++)
    {
      const char *pcT = ppcTerms[uI];
      size_t uTLen = 0u;
      size_t uJ = 0u;
      int bClean = 1;

      if ((NULL == pcT) || ('\0' == pcT[0]))
      {
        continue;
      }
      uTLen = strlen(pcT);
      if (uTLen >= YW_LNX_CTL_CTX_TERM_CAP)
      {
        uTLen = YW_LNX_CTL_CTX_TERM_CAP - 1u;
        while ((uTLen > 0u) && (0x80u == (((uint8_t)pcT[uTLen]) & 0xC0u)))
        {
          uTLen--;
        }
      }
      for (uJ = 0u; uJ < uTLen; uJ++)
      {
        unsigned char u8Ch = (unsigned char)pcT[uJ];
        if ((u8Ch < 0x20u) || (0x7Fu == u8Ch))
        {
          bClean = 0;
          break;
        }
      }
      if ((0 == bClean) || ((uPos + 1u + uTLen) >= sizeof(acLine)))
      {
        continue;
      }
      acLine[uPos++] = (0u == uAdded) ? ' ' : '\t';
      memcpy(acLine + uPos, pcT, uTLen);
      uPos += uTLen;
      acLine[uPos] = '\0';
      uAdded++;
    }
  }
  return yw_linux_ctl_send_cmd(pcSockPath, acLine, acReply, sizeof(acReply), u32TimeoutMs);
}

yw_linux_ctl_cmd_et yw_linux_ctl_parse_cmd_name(dm_in const char *pcName)
{
  size_t uLen = 0u;

  if (NULL == pcName)
  {
    return YW_LNX_CTL_CMD_UNKNOWN;
  }
  uLen = strlen(pcName);
  if (0 == yw_lnx_ctl__line_is_safe(pcName, uLen))
  {
    return YW_LNX_CTL_CMD_UNKNOWN;
  }
  return yw_lnx_ctl__match_simple(pcName, uLen);
}

int yw_linux_ctl_format_status(dm_in const yw_linux_ctl_status_st *pstSt, dm_out char *pcOut,
                               dm_in size_t uCap)
{
  int iWr = 0;

  if ((NULL == pstSt) || (NULL == pcOut) || (0u == uCap))
  {
    return YW_LNX_CTL_ERR_ARG;
  }
  iWr = snprintf(pcOut, uCap, "OK lang=%u voice=%u evdev=%u sni=%u vlang=%u dark=%u float_btn=%u",
                 (unsigned int)pstSt->u8Lang, (unsigned int)pstSt->u8VoiceState,
                 (unsigned int)((0u != pstSt->bEvdevAvail) ? 1u : 0u),
                 (unsigned int)((0u != pstSt->bSniOnline) ? 1u : 0u),
                 (unsigned int)pstSt->u8VoiceLang,
                 (unsigned int)((0u != pstSt->bDarkTheme) ? 1u : 0u),
                 (unsigned int)((0u != pstSt->bFloatBtn) ? 1u : 0u));
  if ((iWr <= 0) || ((size_t)iWr >= uCap))
  {
    pcOut[0] = '\0';
    return YW_LNX_CTL_ERR_ARG;
  }
  return YW_LNX_CTL_OK;
}
