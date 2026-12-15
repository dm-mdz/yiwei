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
      " voice-dismiss | toggle-lang | panel | panel-settings | panel-toolbox | status |"
      " capture | capture-long | orb-del | orb-del-word | orb-undo | orb-enter | orb-toggle |"
      " orb-hide | orb-state | restart | quit | ctx [terms...]>\n");
}

int main(int iArgc, char **ppcArgv)
{
  const char *pcSock = NULL;
  const char *pcCmd = NULL;
  char acReply[YW_LNX_CTL_RESP_MAX];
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

  if (YW_LNX_CTL_CMD_UNKNOWN != yw_linux_ctl_parse_cmd_name(pcCmd))
  {
    if ((iIdx + 1) != iArgc)
    {
      yw_lnx_ctl_cli__usage();
      return 2;
    }
    iRc = yw_linux_ctl_send_cmd(pcSock, pcCmd, acReply, sizeof(acReply),
                                YW_LNX_CTL_DEFAULT_TIMEOUT_MS);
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
