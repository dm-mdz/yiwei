/**
 ******************************************************************************
 * @file    yw_linux_autostart.c
 * @brief   Linux ~/.config/autostart/yiwei-tray.desktop 原子写入/探查/删除实现（纯 POSIX libc）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define _POSIX_C_SOURCE 200809L

#include "yw_linux_autostart.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int yw_lnx_as__resolve_base_dir(dm_in const char *pcOverride, dm_out char *pcOut,
                                       dm_in size_t uCap)
{
  const char *pcXdg = NULL;
  const char *pcHome = NULL;
  int iWr = 0;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return YW_LNX_AUTOSTART_ERR_ARG;
  }
  if ((NULL != pcOverride) && ('\0' != pcOverride[0]))
  {
    iWr = snprintf(pcOut, uCap, "%s", pcOverride);
  }
  else
  {
    pcXdg = getenv("XDG_CONFIG_HOME");
    pcHome = getenv("HOME");
    if ((NULL != pcXdg) && ('/' == pcXdg[0]))
    {
      iWr = snprintf(pcOut, uCap, "%s", pcXdg);
    }
    else if ((NULL != pcHome) && ('/' == pcHome[0]))
    {
      iWr = snprintf(pcOut, uCap, "%s/.config", pcHome);
    }
    else
    {
      pcOut[0] = '\0';
      return YW_LNX_AUTOSTART_ERR_ARG;
    }
  }
  if ((iWr <= 0) || ((size_t)iWr >= uCap))
  {
    pcOut[0] = '\0';
    return YW_LNX_AUTOSTART_ERR_ARG;
  }
  return YW_LNX_AUTOSTART_OK;
}

static int yw_lnx_as__validate_exec_abs(dm_in const char *pcExec)
{
  const unsigned char *pu8P = NULL;

  if ((NULL == pcExec) || ('/' != pcExec[0]))
  {
    return 0;
  }
  if (strlen(pcExec) >= 480u)
  {
    return 0;
  }
  for (pu8P = (const unsigned char *)pcExec; 0u != *pu8P; pu8P++)
  {
    if ((*pu8P < 0x20u) || (0x7Fu == *pu8P) || ('"' == *pu8P) || ('`' == *pu8P) ||
        ('$' == *pu8P) || (';' == *pu8P))
    {
      return 0;
    }
  }
  return 1;
}

static int yw_lnx_as__ensure_dir(dm_in const char *pcDir)
{
  if (0 == mkdir(pcDir, 0755))
  {
    return YW_LNX_AUTOSTART_OK;
  }
  if (EEXIST == errno)
  {
    struct stat st;
    if ((0 == stat(pcDir, &st)) && S_ISDIR(st.st_mode))
    {
      return YW_LNX_AUTOSTART_OK;
    }
  }
  return YW_LNX_AUTOSTART_ERR_IO;
}

static int yw_lnx_as__write_all(dm_in int iFd, dm_in const char *pcData, dm_in size_t uLen)
{
  size_t uOff = 0u;

  while (uOff < uLen)
  {
    ssize_t nWr = write(iFd, pcData + uOff, uLen - uOff);
    if (nWr > 0)
    {
      uOff += (size_t)nWr;
    }
    else if ((nWr < 0) && (EINTR == errno))
    {
      continue;
    }
    else
    {
      return YW_LNX_AUTOSTART_ERR_IO;
    }
  }
  return YW_LNX_AUTOSTART_OK;
}

int yw_linux_autostart_desktop_path(dm_in const char *pcConfigDirOverride, dm_out char *pcOut,
                                    dm_in size_t uCap)
{
  char acBase[448];
  int iWr = 0;

  if (YW_LNX_AUTOSTART_OK != yw_lnx_as__resolve_base_dir(pcConfigDirOverride, acBase, sizeof(acBase)))
  {
    return YW_LNX_AUTOSTART_ERR_ARG;
  }
  iWr = snprintf(pcOut, uCap, "%s/autostart/yiwei-tray.desktop", acBase);
  if ((iWr <= 0) || ((size_t)iWr >= uCap))
  {
    pcOut[0] = '\0';
    return YW_LNX_AUTOSTART_ERR_ARG;
  }
  return YW_LNX_AUTOSTART_OK;
}

int yw_linux_autostart_is_enabled(dm_in const char *pcConfigDirOverride)
{
  char acPath[512];
  struct stat st;

  if (YW_LNX_AUTOSTART_OK !=
      yw_linux_autostart_desktop_path(pcConfigDirOverride, acPath, sizeof(acPath)))
  {
    return 0;
  }
  if ((0 == lstat(acPath, &st)) && S_ISREG(st.st_mode))
  {
    return 1;
  }
  return 0;
}

int yw_linux_autostart_set(dm_in const char *pcConfigDirOverride, dm_in uint8_t bEnable,
                           dm_in const char *pcTrayExecAbsPath)
{
  char acBase[448];
  char acDir[512];
  char acPath[576];
  char acTmp[640];
  char acBody[1024];
  int iFd = -1;
  int iWr = 0;
  int iRc = YW_LNX_AUTOSTART_OK;

  if (YW_LNX_AUTOSTART_OK != yw_lnx_as__resolve_base_dir(pcConfigDirOverride, acBase, sizeof(acBase)))
  {
    return YW_LNX_AUTOSTART_ERR_ARG;
  }
  iWr = snprintf(acDir, sizeof(acDir), "%s/autostart", acBase);
  if ((iWr <= 0) || ((size_t)iWr >= sizeof(acDir)))
  {
    return YW_LNX_AUTOSTART_ERR_ARG;
  }
  iWr = snprintf(acPath, sizeof(acPath), "%s/yiwei-tray.desktop", acDir);
  if ((iWr <= 0) || ((size_t)iWr >= sizeof(acPath)))
  {
    return YW_LNX_AUTOSTART_ERR_ARG;
  }

  if (0u == bEnable)
  {
    if ((0 == unlink(acPath)) || (ENOENT == errno))
    {
      return YW_LNX_AUTOSTART_OK;
    }
    return YW_LNX_AUTOSTART_ERR_IO;
  }

  if (0 == yw_lnx_as__validate_exec_abs(pcTrayExecAbsPath))
  {
    return YW_LNX_AUTOSTART_ERR_ARG;
  }
  if ((YW_LNX_AUTOSTART_OK != yw_lnx_as__ensure_dir(acBase)) ||
      (YW_LNX_AUTOSTART_OK != yw_lnx_as__ensure_dir(acDir)))
  {
    return YW_LNX_AUTOSTART_ERR_IO;
  }

  iWr = snprintf(acBody, sizeof(acBody),
                 "[Desktop Entry]\n"
                 "Type=Application\n"
                 "Version=1.0\n"
                 "Name=一苇输入法\n"
                 "Comment=一苇中文输入与本地语音托盘\n"
                 "Exec=%s\n"
                 "Terminal=false\n"
                 "StartupNotify=false\n"
                 "X-GNOME-Autostart-enabled=true\n",
                 pcTrayExecAbsPath);
  if ((iWr <= 0) || ((size_t)iWr >= sizeof(acBody)))
  {
    return YW_LNX_AUTOSTART_ERR_ARG;
  }

  iWr = snprintf(acTmp, sizeof(acTmp), "%s/.yiwei-tray.desktop.tmp.%ld", acDir, (long)getpid());
  if ((iWr <= 0) || ((size_t)iWr >= sizeof(acTmp)))
  {
    return YW_LNX_AUTOSTART_ERR_ARG;
  }

  iFd = open(acTmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0644);
  if (iFd < 0)
  {
    return YW_LNX_AUTOSTART_ERR_IO;
  }
  iRc = yw_lnx_as__write_all(iFd, acBody, strlen(acBody));
  if (YW_LNX_AUTOSTART_OK == iRc)
  {
    if ((0 != fchmod(iFd, 0644)) || (0 != fsync(iFd)))
    {
      iRc = YW_LNX_AUTOSTART_ERR_IO;
    }
  }
  if (0 != close(iFd))
  {
    iRc = YW_LNX_AUTOSTART_ERR_IO;
  }
  if (YW_LNX_AUTOSTART_OK != iRc)
  {
    (void)unlink(acTmp);
    return iRc;
  }
  if (0 != rename(acTmp, acPath))
  {
    (void)unlink(acTmp);
    return YW_LNX_AUTOSTART_ERR_IO;
  }
  return YW_LNX_AUTOSTART_OK;
}
