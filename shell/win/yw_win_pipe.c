/**
 ******************************************************************************
 * @file    yw_win_pipe.c
 * @brief   Windows 零 libuv 持久 Overlapped Named Pipe 客户端与 CreateThreadpoolWait 实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_win_pipe.h"

#include <sddl.h>
#include <stdio.h>
#include <string.h>

static uint64 yw__win_mono_ms(dm_io void *pvOs)
{
  (void)pvOs;
  return (uint64)GetTickCount64();
}

static int yw__win_utf8_to_wide(dm_in const char *pcUtf8, dm_out wchar_t *pwOut, dm_in size_t uCap)
{
  int iNeed = 0;

  if ((NULL == pcUtf8) || (NULL == pwOut) || (0u == uCap))
  {
    return -1;
  }
  iNeed = MultiByteToWideChar(CP_UTF8, 0u, pcUtf8, -1, NULL, 0);
  if ((iNeed <= 0) || ((size_t)iNeed > uCap))
  {
    return -1;
  }
  if (0 == MultiByteToWideChar(CP_UTF8, 0u, pcUtf8, -1, pwOut, (int)uCap))
  {
    return -1;
  }
  return 0;
}

int yw_win_pipe_default_endpoint(dm_out char *pcOut, dm_in size_t uCap)
{
  HANDLE hToken = NULL;
  DWORD dwNeed = 0u;
  uint8 au8Buf[256];
  PTOKEN_USER pstUser = NULL;
  LPWSTR pwszSid = NULL;
  char acSid[128];
  int iWr = 0;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return -1;
  }
  pcOut[0] = '\0';
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken))
  {
    return -1;
  }
  (void)GetTokenInformation(hToken, TokenUser, NULL, 0u, &dwNeed);
  if ((0u == dwNeed) || (dwNeed > sizeof(au8Buf)))
  {
    (void)CloseHandle(hToken);
    return -1;
  }
  if (!GetTokenInformation(hToken, TokenUser, au8Buf, dwNeed, &dwNeed))
  {
    (void)CloseHandle(hToken);
    return -1;
  }
  pstUser = (PTOKEN_USER)au8Buf;
  if (!ConvertSidToStringSidW(pstUser->User.Sid, &pwszSid))
  {
    (void)CloseHandle(hToken);
    return -1;
  }
  memset(acSid, 0, sizeof(acSid));
  if (0 == WideCharToMultiByte(CP_UTF8, 0u, pwszSid, -1, acSid, (int)sizeof(acSid), NULL, NULL))
  {
    (void)LocalFree(pwszSid);
    (void)CloseHandle(hToken);
    return -1;
  }
  (void)LocalFree(pwszSid);
  (void)CloseHandle(hToken);

  iWr = snprintf(pcOut, uCap, "\\\\.\\pipe\\yiwei_ime_%s", acSid);
  if ((iWr < 0) || ((size_t)iWr >= uCap))
  {
    pcOut[0] = '\0';
    return -1;
  }
  return 0;
}

static VOID CALLBACK yw__win_tp_wait_cb(PTP_CALLBACK_INSTANCE pInst, PVOID pvCtx, PTP_WAIT pWait,
                                        TP_WAIT_RESULT uWaitRes)
{
  yw_win_pipe_st *pstPipe = (yw_win_pipe_st *)pvCtx;
  HWND hwndTarget = NULL;
  UINT uMsg = 0u;

  (void)pInst;
  (void)pWait;
  (void)uWaitRes;
  if (NULL == pstPipe)
  {
    return;
  }
  /* 绝不在线程池线程触碰 COM 或 UI 对象，仅安全投递消息唤醒宿主 UI 线程 */
  hwndTarget = pstPipe->hwndWake;
  uMsg = pstPipe->uMsgWake;
  if ((NULL != hwndTarget) && (0u != uMsg))
  {
    (void)PostMessageW(hwndTarget, uMsg, 0u, 0);
  }
  return;
}

static void yw__win_pipe_stash_prefetch(dm_io yw_win_pipe_st *pstPipe, dm_in const uint8 *pu8Data,
                                        dm_in size_t uLen)
{
  size_t uAvail = 0u;

  if ((NULL == pstPipe) || (NULL == pu8Data) || (0u == uLen))
  {
    return;
  }
  if (pstPipe->uPrefetchOff >= pstPipe->uPrefetchLen)
  {
    pstPipe->uPrefetchOff = 0u;
    pstPipe->uPrefetchLen = 0u;
  }
  else if (pstPipe->uPrefetchOff > 0u)
  {
    size_t uRem = pstPipe->uPrefetchLen - pstPipe->uPrefetchOff;
    memmove(pstPipe->au8Prefetch, pstPipe->au8Prefetch + pstPipe->uPrefetchOff, uRem);
    pstPipe->uPrefetchOff = 0u;
    pstPipe->uPrefetchLen = uRem;
  }
  uAvail = sizeof(pstPipe->au8Prefetch) - pstPipe->uPrefetchLen;
  if (uLen > uAvail)
  {
    uLen = uAvail;
  }
  if (uLen > 0u)
  {
    memcpy(pstPipe->au8Prefetch + pstPipe->uPrefetchLen, pu8Data, uLen);
    pstPipe->uPrefetchLen += uLen;
  }
  return;
}

void yw_win_pipe_disarm_wait(dm_io yw_win_pipe_st *pstPipe)
{
  DWORD dwXfer = 0u;

  if (NULL == pstPipe)
  {
    return;
  }
  /* R-03：先摘除线程池等待并等待在途回调完全结束，杜绝失焦后 UAF/悬挂回调 */
  if ((NULL != pstPipe->pTpWait) && (0 != pstPipe->bAsyncArmed))
  {
    SetThreadpoolWait(pstPipe->pTpWait, NULL, NULL);
    WaitForThreadpoolWaitCallbacks(pstPipe->pTpWait, TRUE);
    pstPipe->bAsyncArmed = 0;
  }
  if ((0 != pstPipe->bAsyncReadPending) && (INVALID_HANDLE_VALUE != pstPipe->hPipe))
  {
    (void)CancelIoEx(pstPipe->hPipe, &pstPipe->stAsyncOv);
    if (GetOverlappedResult(pstPipe->hPipe, &pstPipe->stAsyncOv, &dwXfer, TRUE) && (dwXfer > 0u))
    {
      yw__win_pipe_stash_prefetch(pstPipe, pstPipe->au8AsyncBuf, (size_t)dwXfer);
    }
    pstPipe->bAsyncReadPending = 0;
  }
  if (NULL != pstPipe->hAsyncEvt)
  {
    (void)ResetEvent(pstPipe->hAsyncEvt);
  }
  return;
}

void yw_win_pipe_arm_wait(dm_io yw_win_pipe_st *pstPipe)
{
  DWORD dwRead = 0u;
  BOOL bOk = FALSE;

  if ((NULL == pstPipe) || (INVALID_HANDLE_VALUE == pstPipe->hPipe) || (NULL == pstPipe->pTpWait) ||
      (NULL == pstPipe->hAsyncEvt) || (NULL == pstPipe->hwndWake))
  {
    return;
  }
  if (0 != pstPipe->bAsyncArmed)
  {
    return;
  }
  /* 若预取缓存里已有待处理字节或已锁存异步断连错误，立即投递唤醒消息而不重新阻塞等待 */
  if ((pstPipe->uPrefetchOff < pstPipe->uPrefetchLen) || (0 != pstPipe->bAsyncErr))
  {
    (void)PostMessageW(pstPipe->hwndWake, pstPipe->uMsgWake, 0u, 0);
    return;
  }

  (void)ResetEvent(pstPipe->hAsyncEvt);
  memset(&pstPipe->stAsyncOv, 0, sizeof(pstPipe->stAsyncOv));
  pstPipe->stAsyncOv.hEvent = pstPipe->hAsyncEvt;

  bOk = ReadFile(pstPipe->hPipe, pstPipe->au8AsyncBuf, (DWORD)sizeof(pstPipe->au8AsyncBuf), &dwRead,
                 &pstPipe->stAsyncOv);
  if (bOk)
  {
    if (dwRead > 0u)
    {
      yw__win_pipe_stash_prefetch(pstPipe, pstPipe->au8AsyncBuf, (size_t)dwRead);
    }
    else
    {
      pstPipe->bAsyncErr = 1;
    }
    /* 同步读到字节或同步 EOF (0 == dwRead) 均投递唤醒，防异步监听静默熄火 */
    (void)PostMessageW(pstPipe->hwndWake, pstPipe->uMsgWake, 0u, 0);
    return;
  }
  if (ERROR_IO_PENDING == GetLastError())
  {
    pstPipe->bAsyncReadPending = 1;
    pstPipe->bAsyncArmed = 1;
    SetThreadpoolWait(pstPipe->pTpWait, pstPipe->hAsyncEvt, NULL);
  }
  else
  {
    /* 非 ERROR_IO_PENDING 断连错误锁存并投递唤醒，确保单次唤醒即收敛断连状态 */
    pstPipe->bAsyncErr = 1;
    (void)PostMessageW(pstPipe->hwndWake, pstPipe->uMsgWake, 0u, 0);
  }
  return;
}

void yw_win_pipe_set_wake_target(dm_io yw_win_pipe_st *pstPipe, dm_in HWND hwndWake,
                                 dm_in UINT uMsgWake)
{
  if (NULL == pstPipe)
  {
    return;
  }
  if ((NULL == hwndWake) || (0u == uMsgWake))
  {
    yw_win_pipe_disarm_wait(pstPipe);
  }
  pstPipe->hwndWake = hwndWake;
  pstPipe->uMsgWake = uMsgWake;
  return;
}

static void yw__win_pipe_close(dm_io void *pvOs)
{
  yw_win_pipe_st *pstPipe = (yw_win_pipe_st *)pvOs;

  if (NULL == pstPipe)
  {
    return;
  }
  yw_win_pipe_disarm_wait(pstPipe);
  if (INVALID_HANDLE_VALUE != pstPipe->hPipe)
  {
    (void)CancelIoEx(pstPipe->hPipe, NULL);
    (void)CloseHandle(pstPipe->hPipe);
    pstPipe->hPipe = INVALID_HANDLE_VALUE;
  }
  pstPipe->uPrefetchOff = 0u;
  pstPipe->uPrefetchLen = 0u;
  pstPipe->bAsyncErr = 0;
  return;
}

static int yw__win_pipe_connect(dm_io void *pvOs, dm_in const char *pcEndpoint,
                                dm_in uint32 u32TimeoutMs)
{
  yw_win_pipe_st *pstPipe = (yw_win_pipe_st *)pvOs;
  wchar_t awPath[512];
  HANDLE hPipe = INVALID_HANDLE_VALUE;
  uint64 u64Deadline = 0u;

  if ((NULL == pstPipe) || (NULL == pcEndpoint) || ('\0' == pcEndpoint[0]))
  {
    return DM_PLUG_ERR_ARG;
  }
  if (0 != yw__win_utf8_to_wide(pcEndpoint, awPath, sizeof(awPath) / sizeof(awPath[0])))
  {
    return DM_PLUG_ERR_ARG;
  }

  yw__win_pipe_close(pstPipe);
  u64Deadline = yw__win_mono_ms(pstPipe) + (uint64)u32TimeoutMs;

  for (;;)
  {
    DWORD dwErr = 0u;
    uint64 u64Now = 0u;
    DWORD dwWaitMs = 0u;

    /* 持久字节流长连 + FILE_FLAG_OVERLAPPED + 防服务端提权模拟（SECURITY_IDENTIFICATION） */
    hPipe =
        CreateFileW(awPath, GENERIC_READ | GENERIC_WRITE, 0u, NULL, OPEN_EXISTING,
                    FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
    if (INVALID_HANDLE_VALUE != hPipe)
    {
      pstPipe->hPipe = hPipe;
      pstPipe->uPrefetchOff = 0u;
      pstPipe->uPrefetchLen = 0u;
      pstPipe->bAsyncErr = 0;
      return DM_PLUG_OK;
    }

    dwErr = GetLastError();
    if (ERROR_PIPE_BUSY != dwErr)
    {
      return DM_PLUG_ERR_NOT_CON;
    }
    u64Now = yw__win_mono_ms(pstPipe);
    if (u64Now >= u64Deadline)
    {
      return DM_PLUG_ERR_TIMEOUT;
    }
    dwWaitMs = (DWORD)(u64Deadline - u64Now);
    if (dwWaitMs > 20u)
    {
      dwWaitMs = 20u;
    }
    if (!WaitNamedPipeW(awPath, dwWaitMs))
    {
      if (yw__win_mono_ms(pstPipe) >= u64Deadline)
      {
        return DM_PLUG_ERR_TIMEOUT;
      }
      return DM_PLUG_ERR_NOT_CON;
    }
  }
}

static int yw__win_pipe_write_chunk(dm_io yw_win_pipe_st *pstPipe, dm_in const uint8 *pu8Buf,
                                    dm_in size_t uLen, dm_in uint64 u64Deadline)
{
  size_t uOff = 0u;

  while (uOff < uLen)
  {
    OVERLAPPED stOv;
    DWORD dwChunk = 0u;
    DWORD dwWritten = 0u;
    DWORD dwRem = 0u;
    uint64 u64Now = yw__win_mono_ms(pstPipe);

    if (u64Now >= u64Deadline)
    {
      return DM_PLUG_ERR_TIMEOUT;
    }
    dwRem = (DWORD)(u64Deadline - u64Now);
    dwChunk = ((uLen - uOff) > 65536u) ? 65536u : (DWORD)(uLen - uOff);

    (void)ResetEvent(pstPipe->hWriteEvt);
    memset(&stOv, 0, sizeof(stOv));
    stOv.hEvent = pstPipe->hWriteEvt;

    if (!WriteFile(pstPipe->hPipe, pu8Buf + uOff, dwChunk, &dwWritten, &stOv))
    {
      DWORD dwErr = GetLastError();
      DWORD dwWait = 0u;
      if (ERROR_IO_PENDING != dwErr)
      {
        return DM_PLUG_ERR_NOT_CON;
      }
      dwWait = WaitForSingleObject(pstPipe->hWriteEvt, dwRem);
      if (WAIT_OBJECT_0 != dwWait)
      {
        /* 超时必调 CancelIoEx 并等待内核完成取消，杜绝栈 OVERLAPPED UAF */
        (void)CancelIoEx(pstPipe->hPipe, &stOv);
        (void)GetOverlappedResult(pstPipe->hPipe, &stOv, &dwWritten, TRUE);
        return (WAIT_TIMEOUT == dwWait) ? DM_PLUG_ERR_TIMEOUT : DM_PLUG_ERR_NOT_CON;
      }
      if (!GetOverlappedResult(pstPipe->hPipe, &stOv, &dwWritten, FALSE))
      {
        return DM_PLUG_ERR_NOT_CON;
      }
    }
    if (0u == dwWritten)
    {
      return DM_PLUG_ERR_NOT_CON;
    }
    uOff += (size_t)dwWritten;
  }
  return DM_PLUG_OK;
}

static int yw__win_pipe_write_all(dm_io void *pvOs, dm_in const yw_shell_write_io_st *pstW)
{
  yw_win_pipe_st *pstPipe = (yw_win_pipe_st *)pvOs;
  uint64 u64Deadline = 0u;
  int iRc = DM_PLUG_OK;

  if ((NULL == pstPipe) || (NULL == pstW) || (INVALID_HANDLE_VALUE == pstPipe->hPipe))
  {
    return DM_PLUG_ERR_NOT_CON;
  }
  /* 发起同步写前确保解除线程池异步等待，避免与后续同步读竞争 */
  yw_win_pipe_disarm_wait(pstPipe);
  u64Deadline = yw__win_mono_ms(pstPipe) + (uint64)pstW->u32TimeoutMs;

  if ((pstW->uHeadLen > 0u) && (NULL != pstW->pvHead))
  {
    iRc =
        yw__win_pipe_write_chunk(pstPipe, (const uint8 *)pstW->pvHead, pstW->uHeadLen, u64Deadline);
    if (DM_PLUG_OK != iRc)
    {
      return iRc;
    }
  }
  if ((pstW->uBodyLen > 0u) && (NULL != pstW->pvBody))
  {
    iRc =
        yw__win_pipe_write_chunk(pstPipe, (const uint8 *)pstW->pvBody, pstW->uBodyLen, u64Deadline);
    if (DM_PLUG_OK != iRc)
    {
      return iRc;
    }
  }
  return DM_PLUG_OK;
}

static int yw__win_pipe_poll_read(dm_io void *pvOs, dm_out uint8 *pu8Buf, dm_in size_t uCap,
                                  dm_in uint32 u32TimeoutMs, dm_out size_t *puRead)
{
  yw_win_pipe_st *pstPipe = (yw_win_pipe_st *)pvOs;
  OVERLAPPED stOv;
  DWORD dwRead = 0u;
  DWORD dwAvail = 0u;

  if ((NULL == pstPipe) || (NULL == pu8Buf) || (0u == uCap) || (NULL == puRead))
  {
    return DM_PLUG_ERR_ARG;
  }
  *puRead = 0u;
  if (INVALID_HANDLE_VALUE == pstPipe->hPipe)
  {
    return DM_PLUG_ERR_NOT_CON;
  }
  yw_win_pipe_disarm_wait(pstPipe);

  /* 1. 优先消费 disarm 阶段回收的预取字节，零字节丢失 */
  if (pstPipe->uPrefetchOff < pstPipe->uPrefetchLen)
  {
    size_t uCopy = pstPipe->uPrefetchLen - pstPipe->uPrefetchOff;
    if (uCopy > uCap)
    {
      uCopy = uCap;
    }
    memcpy(pu8Buf, pstPipe->au8Prefetch + pstPipe->uPrefetchOff, uCopy);
    pstPipe->uPrefetchOff += uCopy;
    if (pstPipe->uPrefetchOff >= pstPipe->uPrefetchLen)
    {
      pstPipe->uPrefetchOff = 0u;
      pstPipe->uPrefetchLen = 0u;
    }
    *puRead = uCopy;
    return DM_PLUG_OK;
  }
  if ((0u == pstPipe->uPrefetchLen) && (0 != pstPipe->bAsyncErr))
  {
    pstPipe->bAsyncErr = 0;
    return DM_PLUG_ERR_NOT_CON;
  }

  /* 2. u32TimeoutMs == 0 表示非阻塞探查（来自 pump_notify），先 PeekNamedPipe 避免卡顿 */
  if (0u == u32TimeoutMs)
  {
    if (!PeekNamedPipe(pstPipe->hPipe, NULL, 0u, NULL, &dwAvail, NULL))
    {
      return DM_PLUG_ERR_NOT_CON;
    }
    if (0u == dwAvail)
    {
      return DM_PLUG_ERR_TIMEOUT;
    }
    if ((size_t)dwAvail < uCap)
    {
      uCap = (size_t)dwAvail;
    }
  }

  (void)ResetEvent(pstPipe->hReadEvt);
  memset(&stOv, 0, sizeof(stOv));
  stOv.hEvent = pstPipe->hReadEvt;

  if (!ReadFile(pstPipe->hPipe, pu8Buf, (DWORD)((uCap > 65536u) ? 65536u : uCap), &dwRead, &stOv))
  {
    DWORD dwErr = GetLastError();
    DWORD dwWait = 0u;
    if (ERROR_IO_PENDING != dwErr)
    {
      return DM_PLUG_ERR_NOT_CON;
    }
    dwWait = WaitForSingleObject(pstPipe->hReadEvt, (DWORD)u32TimeoutMs);
    if (WAIT_OBJECT_0 != dwWait)
    {
      /* 超时立即 CancelIoEx 并等待完成，绝不遗留挂起栈 OVERLAPPED */
      (void)CancelIoEx(pstPipe->hPipe, &stOv);
      if (GetOverlappedResult(pstPipe->hPipe, &stOv, &dwRead, TRUE) && (dwRead > 0u))
      {
        *puRead = (size_t)dwRead;
        return DM_PLUG_OK;
      }
      return (WAIT_TIMEOUT == dwWait) ? DM_PLUG_ERR_TIMEOUT : DM_PLUG_ERR_NOT_CON;
    }
    if (!GetOverlappedResult(pstPipe->hPipe, &stOv, &dwRead, FALSE))
    {
      return DM_PLUG_ERR_NOT_CON;
    }
  }
  if (0u == dwRead)
  {
    return DM_PLUG_ERR_NOT_CON;
  }
  *puRead = (size_t)dwRead;
  return DM_PLUG_OK;
}

int yw_win_pipe_init(dm_out yw_win_pipe_st *pstPipe, dm_out yw_shell_io_ops_st *pstIoOps)
{
  if ((NULL == pstPipe) || (NULL == pstIoOps))
  {
    return -1;
  }
  memset(pstPipe, 0, sizeof(*pstPipe));
  pstPipe->hPipe = INVALID_HANDLE_VALUE;
  pstPipe->bAsyncErr = 0;

  pstPipe->hWriteEvt = CreateEventW(NULL, TRUE, FALSE, NULL);
  pstPipe->hReadEvt = CreateEventW(NULL, TRUE, FALSE, NULL);
  pstPipe->hAsyncEvt = CreateEventW(NULL, TRUE, FALSE, NULL);
  pstPipe->pTpWait = CreateThreadpoolWait(yw__win_tp_wait_cb, pstPipe, NULL);
  if ((NULL == pstPipe->hWriteEvt) || (NULL == pstPipe->hReadEvt) || (NULL == pstPipe->hAsyncEvt) ||
      (NULL == pstPipe->pTpWait))
  {
    yw_win_pipe_fini(pstPipe);
    return -1;
  }

  memset(pstIoOps, 0, sizeof(*pstIoOps));
  pstIoOps->pfConnect = yw__win_pipe_connect;
  pstIoOps->pfClose = yw__win_pipe_close;
  pstIoOps->pfWriteAll = yw__win_pipe_write_all;
  pstIoOps->pfPollRead = yw__win_pipe_poll_read;
  pstIoOps->pfMonoMs = yw__win_mono_ms;
  pstIoOps->pvOs = pstPipe;
  return 0;
}

void yw_win_pipe_fini(dm_io yw_win_pipe_st *pstPipe)
{
  if (NULL == pstPipe)
  {
    return;
  }
  yw__win_pipe_close(pstPipe);
  if (NULL != pstPipe->pTpWait)
  {
    CloseThreadpoolWait(pstPipe->pTpWait);
    pstPipe->pTpWait = NULL;
  }
  if (NULL != pstPipe->hAsyncEvt)
  {
    (void)CloseHandle(pstPipe->hAsyncEvt);
    pstPipe->hAsyncEvt = NULL;
  }
  if (NULL != pstPipe->hReadEvt)
  {
    (void)CloseHandle(pstPipe->hReadEvt);
    pstPipe->hReadEvt = NULL;
  }
  if (NULL != pstPipe->hWriteEvt)
  {
    (void)CloseHandle(pstPipe->hWriteEvt);
    pstPipe->hWriteEvt = NULL;
  }
  return;
}

int yw_win_pipe_is_open(dm_in const yw_win_pipe_st *pstPipe)
{
  return ((NULL != pstPipe) && (INVALID_HANDLE_VALUE != pstPipe->hPipe)) ? 1 : 0;
}
