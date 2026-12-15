/**
 ******************************************************************************
 * @file    yw_linux_ctl_main.c
 * @brief   yiwei-ctl 独立轻量控制 CLI（0 GTK / 0 dm_static / 0 libuv / 0 librime）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_linux_ctl.h"

#include <stdio.h>
#include <string.h>

static void yw_lnx_ctl_cli__usage(void)
{
  (void)fprintf(
      stderr,
      "Usage: yiwei-ctl [--socket <path>] <voice-toggle | voice-cancel | voice-copy-done |"
      " voice-dismiss | toggle-lang | panel | panel-settings | panel-toolbox | panel-remote-asr |"
      " status | capture | capture-long | orb-del | orb-del-word | orb-undo | orb-enter |"
      " orb-toggle | orb-hide | orb-state | orb-toolbox-state | set-voice-lang <0|1|2> |"
      " set-voice-mic [name] | set-asr-model <auto|qwen3|sensevoice|remote> | restart | quit |"
      " ctx [terms...]>\n");
}

static int yw_lnx_ctl_cli__send_and_print(dm_in const char *pcSock, dm_in const char *pcLine,
                                          dm_in uint32_t u32TimeoutMs)
{
  char acReply[YW_LNX_CTL_RESP_MAX];
  int iRc = yw_linux_ctl_send_cmd(pcSock, pcLine, acReply, sizeof(acReply), u32TimeoutMs);

  if (YW_LNX_CTL_OK != iRc)
  {
    (void)fprintf(stderr, "yiwei-ctl: failed (%d)\n", iRc);
    return 1;
  }
  if ('\0' != acReply[0])
  {
    (void)printf("%s\n", acReply);
  }
  return 0;
}

int main(int iArgc, char **ppcArgv)
{
  const char *pcSock = NULL;
  const char *pcCmd = NULL;
  yw_linux_ctl_cmd_et eSimple = YW_LNX_CTL_CMD_UNKNOWN;
  int iIdx = 1;
  int iRc = YW_LNX_CTL_OK;

  if (iArgc < 2)
  {
    yw_lnx_ctl_cli__usage();
    return 2;
  }
  if ((0 == strcmp(ppcArgv[iIdx], "--socket")) && ((iIdx + 1) < iArgc))
  {
    pcSock = ppcArgv[iIdx + 1];
    iIdx += 2;
  }
  if (iIdx >= iArgc)
  {
    yw_lnx_ctl_cli__usage();
    return 2;
  }
  pcCmd = ppcArgv[iIdx];

  eSimple = yw_linux_ctl_parse_cmd_name(pcCmd);
  if (YW_LNX_CTL_CMD_UNKNOWN != eSimple)
  {
    uint32_t u32Ms = (YW_LNX_CTL_CMD_ORB_TOOLBOX_STATE == eSimple)
                         ? 500u
                         : (uint32_t)YW_LNX_CTL_DEFAULT_TIMEOUT_MS;
    if ((iIdx + 1) != iArgc)
    {
      yw_lnx_ctl_cli__usage();
      return 2;
    }
    return yw_lnx_ctl_cli__send_and_print(pcSock, pcCmd, u32Ms);
  }

  if ((0 == strcmp(pcCmd, "set-voice-lang")) || (0 == strcmp(pcCmd, "set-asr-model")) ||
      (0 == strcmp(pcCmd, "set-voice-mic")))
  {
    char acLine[YW_LNX_CTL_LINE_MAX];
    yw_linux_ctl_req_st stReq;
    int iWr = 0;

    if ((0 == strcmp(pcCmd, "set-voice-mic")) && ((iIdx + 1) == iArgc))
    {
      iWr = snprintf(acLine, sizeof(acLine), "%s", pcCmd);
    }
    else if ((iIdx + 2) == iArgc)
    {
      if ((0 == strcmp(pcCmd, "set-voice-mic")) && ('\0' == ppcArgv[iIdx + 1][0]))
      {
        iWr = snprintf(acLine, sizeof(acLine), "%s", pcCmd);
      }
      else
      {
        iWr = snprintf(acLine, sizeof(acLine), "%s %s", pcCmd, ppcArgv[iIdx + 1]);
      }
    }
    else
    {
      yw_lnx_ctl_cli__usage();
      return 2;
    }
    if ((iWr <= 0) || ((size_t)iWr >= sizeof(acLine)) ||
        (YW_LNX_CTL_OK != yw_linux_ctl_parse_line(acLine, (size_t)iWr, &stReq)))
    {
      yw_lnx_ctl_cli__usage();
      return 2;
    }
    return yw_lnx_ctl_cli__send_and_print(pcSock, acLine, 500u);
  }

  if (0 == strcmp(pcCmd, "ctx"))
  {
    const char *apcTerms[YW_LNX_CTL_CTX_MAX];
    size_t uCnt = 0u;
    int iArg = 0;

    for (iArg = iIdx + 1; (iArg < iArgc) && (uCnt < YW_LNX_CTL_CTX_MAX); iArg++)
    {
      apcTerms[uCnt++] = ppcArgv[iArg];
    }
    iRc = yw_linux_ctl_push_ctx(pcSock, (uCnt > 0u) ? apcTerms : NULL, uCnt,
                                YW_LNX_CTL_DEFAULT_TIMEOUT_MS);
    if (YW_LNX_CTL_OK != iRc)
    {
      (void)fprintf(stderr, "yiwei-ctl: ctx failed (%d)\n", iRc);
      return 1;
    }
    return 0;
  }

  yw_lnx_ctl_cli__usage();
  return 2;
}
