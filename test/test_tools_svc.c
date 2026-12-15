/**
 ******************************************************************************
 * @file    test_tools_svc.c
 * @brief   YW-002 首刀实测：工具箱进程内嵌服务（dm_thread）、tools_config.json 独立隔离迁移、
 *          单实例锁与 macOS LaunchAgent 自启 plist 全链路验证。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "plat/yw_plat_proc.h"
#include "proto/yw_ipc_proto.h"
#include "service/yw_cfg.h"
#include "tools_svc.h"
#include "yw_shell_ipc.h"
#include <dm.h>
#include <dm/fs_util.h>
#include <dm/mem.h>
#include <dm/tlv.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
#include <errno.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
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
      (void)fprintf(stderr, "FAIL %d: %s\n", __LINE__, #expr);                                     \
    }                                                                                              \
  } while (0)

#if !defined(_WIN32)
typedef struct yw_test_uds_io
{
  int iFd;
} yw_test_uds_io_st;

static uint64 yw__test_mono_ms(dm_io void *pvOs)
{
  (void)pvOs;
  return dm_hrtime() / 1000000ULL;
}

static void yw__test_uds_close(dm_io void *pvOs)
{
  yw_test_uds_io_st *pstIo = (yw_test_uds_io_st *)pvOs;
  if ((NULL != pstIo) && (pstIo->iFd >= 0))
  {
    (void)close(pstIo->iFd);
    pstIo->iFd = -1;
  }
  return;
}

static int yw__test_uds_connect(dm_io void *pvOs, dm_in const char *pcEp, dm_in uint32 u32Ms)
{
  yw_test_uds_io_st *pstIo = (yw_test_uds_io_st *)pvOs;
  struct sockaddr_un stAddr;
  int iFd = -1;

  (void)u32Ms;
  if ((NULL == pstIo) || (NULL == pcEp))
  {
    return DM_PLUG_ERR_NOT_CON;
  }
  yw__test_uds_close(pstIo);
  iFd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (iFd < 0)
  {
    return DM_PLUG_ERR_NOT_CON;
  }
  memset(&stAddr, 0, sizeof(stAddr));
  stAddr.sun_family = AF_UNIX;
  if (strlen(pcEp) >= sizeof(stAddr.sun_path))
  {
    (void)close(iFd);
    return DM_PLUG_ERR_NOT_CON;
  }
  (void)snprintf(stAddr.sun_path, sizeof(stAddr.sun_path), "%s", pcEp);
  if (0 != connect(iFd, (struct sockaddr *)&stAddr, (socklen_t)sizeof(stAddr)))
  {
    (void)close(iFd);
    return DM_PLUG_ERR_NOT_CON;
  }
  pstIo->iFd = iFd;
  return DM_PLUG_OK;
}

static int yw__test_uds_write_buf(dm_in int iFd, dm_in const uint8 *pu8Data, dm_in size_t uLen)
{
  size_t uOff = 0u;
  while (uOff < uLen)
  {
    ssize_t iWr = send(iFd, pu8Data + uOff, uLen - uOff, 0);
    if (iWr <= 0)
    {
      if ((iWr < 0) && (EINTR == errno))
      {
        continue;
      }
      return DM_PLUG_ERR_NOT_CON;
    }
    uOff += (size_t)iWr;
  }
  return DM_PLUG_OK;
}

static int yw__test_uds_write_all(dm_io void *pvOs, dm_in const yw_shell_write_io_st *pstW)
{
  yw_test_uds_io_st *pstIo = (yw_test_uds_io_st *)pvOs;
  int iRc = DM_PLUG_OK;

  if ((NULL == pstIo) || (pstIo->iFd < 0) || (NULL == pstW))
  {
    return DM_PLUG_ERR_NOT_CON;
  }
  iRc = yw__test_uds_write_buf(pstIo->iFd, (const uint8 *)pstW->pvHead, pstW->uHeadLen);
  if ((DM_PLUG_OK == iRc) && (pstW->uBodyLen > 0u) && (NULL != pstW->pvBody))
  {
    iRc = yw__test_uds_write_buf(pstIo->iFd, (const uint8 *)pstW->pvBody, pstW->uBodyLen);
  }
  return iRc;
}

static int yw__test_uds_poll_read(dm_io void *pvOs, dm_out uint8 *pu8Buf, dm_in size_t uCap,
                                  dm_in uint32 u32Ms, dm_out size_t *puRead)
{
  yw_test_uds_io_st *pstIo = (yw_test_uds_io_st *)pvOs;
  struct pollfd stPfd;
  int iPr = 0;
  ssize_t iRd = 0;

  *puRead = 0u;
  if ((NULL == pstIo) || (pstIo->iFd < 0))
  {
    return DM_PLUG_ERR_NOT_CON;
  }
  memset(&stPfd, 0, sizeof(stPfd));
  stPfd.fd = pstIo->iFd;
  stPfd.events = POLLIN;
  iPr = poll(&stPfd, 1, (int)u32Ms);
  if (0 == iPr)
  {
    return DM_PLUG_ERR_TIMEOUT;
  }
  if (iPr < 0)
  {
    return DM_PLUG_ERR_NOT_CON;
  }
  iRd = recv(pstIo->iFd, pu8Buf, uCap, 0);
  if (iRd <= 0)
  {
    return DM_PLUG_ERR_NOT_CON;
  }
  *puRead = (size_t)iRd;
  return DM_PLUG_OK;
}
#endif

static void yw__test_tools_config_and_embedded_svc(dm_in const char *pcBaseDir)
{
  char acDataDir[384];
  char acLaunchDir[384];
  char acLegacyCfg[448];
  char acToolsCfg[448];
  char acIpcPath[448];
  char acLockPath[448];
  char acPlistPath[448];
  yw_cfg_st stLegacy;
  char *pcOrigLegacy = NULL;
  size_t uOrigLen = 0u;
  char *pcAfterLegacy = NULL;
  size_t uAfterLen = 0u;
  char *pcToolsJson = NULL;
  size_t uToolsLen = 0u;
  yw_tools_svc_opt_st stOpt;
  yw_tools_svc_t *pstSvc = NULL;
  yw_tools_svc_t *pstDup = NULL;

  (void)snprintf(acDataDir, sizeof(acDataDir), "%s/data", pcBaseDir);
  (void)snprintf(acLaunchDir, sizeof(acLaunchDir), "%s/launch_agents", pcBaseDir);
  (void)snprintf(acLegacyCfg, sizeof(acLegacyCfg), "%s/config.json", acDataDir);
  (void)snprintf(acToolsCfg, sizeof(acToolsCfg), "%s/tools_config.json", acDataDir);
#if defined(_WIN32)
  (void)snprintf(acIpcPath, sizeof(acIpcPath), "\\\\.\\pipe\\yiwei_tools_test_%d",
                 (int)dm_os_getpid());
#else
  (void)snprintf(acIpcPath, sizeof(acIpcPath), "%s/t.sock", pcBaseDir);
#endif
  (void)snprintf(acLockPath, sizeof(acLockPath), "%s/tools.lock", acDataDir);
  (void)snprintf(acPlistPath, sizeof(acPlistPath), "%s/org.yiwei.tools.YiweiTools.plist",
                 acLaunchDir);

  (void)dm_fs_rm_rf(pcBaseDir);
  YW_CHECK(DM_SUCCESS == dm_fs_mkdir_p(acDataDir, 0700));
  YW_CHECK(DM_SUCCESS == dm_fs_mkdir_p(acLaunchDir, 0700));

  /* 1. 构造含输入法字段 + P2 字段的旧 config.json，记录精确原字节 */
  yw_cfg_init_defaults(&stLegacy, "/tmp/fake_models");
  stLegacy.stVoiceHotkey.u8Kind = 2u;
  stLegacy.stVoiceHotkey.u16Keycode = 57620u;
  stLegacy.stVoiceHotkey.u32ModMask = 0u;
  stLegacy.bShareEnabled = DM_FALSE;
  stLegacy.u16SharePort = 48123u;
  (void)snprintf(stLegacy.acCapHotkey, sizeof(stLegacy.acCapHotkey), "%s", "ctrl+alt+s");
  stLegacy.bSysAutostart = DM_TRUE;
  YW_CHECK(DM_SUCCESS == yw_cfg_save(acLegacyCfg, &stLegacy));
  yw_cfg_wipe(&stLegacy);
  YW_CHECK(DM_SUCCESS == dm_fs_read_file(acLegacyCfg, 65536u, &pcOrigLegacy, &uOrigLen));

#if !defined(_WIN32)
  (void)setenv("YW_LAUNCH_AGENTS_DIR", acLaunchDir, 1);
#endif

  /* 2. 以内嵌异步线程模式启动工具箱 P2 服务（dm_thread_create），验证迁移、自启与单实例锁 */
  memset(&stOpt, 0, sizeof(stOpt));
  stOpt.pcDataDir = acDataDir;
  stOpt.pcIpcPath = acIpcPath;
  stOpt.pcLockPath = acLockPath;
  stOpt.bInstallSignals = DM_FALSE;
  stOpt.bApplyAutostart = DM_TRUE;
  YW_CHECK(DM_SUCCESS == yw_tools_svc_start_async(&stOpt, &pstSvc));
  YW_CHECK(NULL != pstSvc);

  /* 单实例锁：重复启动必须返回 DM_BUSY */
  YW_CHECK(DM_BUSY == yw_tools_svc_start_async(&stOpt, &pstDup));
  YW_CHECK(NULL == pstDup);

  /* 验证 tools_config.json 已只读迁移生成且不含输入法敏感字段，旧 config.json 字节级未变 */
  YW_CHECK(DM_SUCCESS == dm_fs_read_file(acToolsCfg, 65536u, &pcToolsJson, &uToolsLen));
  if (NULL != pcToolsJson)
  {
    YW_CHECK(NULL != strstr(pcToolsJson, "\"share_port\": 48123"));
    YW_CHECK(NULL != strstr(pcToolsJson, "\"cap_hotkey\": \"ctrl+alt+s\""));
    YW_CHECK(NULL != strstr(pcToolsJson, "\"sys_autostart\": true"));
    YW_CHECK(NULL == strstr(pcToolsJson, "sk-secret-ime-only"));
    YW_CHECK(NULL == strstr(pcToolsJson, "voice_hotkey"));
    dm_free(pcToolsJson);
    pcToolsJson = NULL;
  }

  YW_CHECK(DM_SUCCESS == dm_fs_read_file(acLegacyCfg, 65536u, &pcAfterLegacy, &uAfterLen));
  YW_CHECK((uOrigLen == uAfterLen) && (NULL != pcAfterLegacy) &&
           (0 == memcmp(pcOrigLegacy, pcAfterLegacy, uOrigLen)));
  dm_free(pcAfterLegacy);
  pcAfterLegacy = NULL;

#if defined(__APPLE__)
  /* macOS LaunchAgent plist 应已按 sys_autostart=true 自动生成 */
  {
    char *pcPlist = NULL;
    size_t uPlistLen = 0u;
    YW_CHECK(DM_SUCCESS == dm_fs_read_file(acPlistPath, 65536u, &pcPlist, &uPlistLen));
    if (NULL != pcPlist)
    {
      YW_CHECK(NULL != strstr(pcPlist, "<string>org.yiwei.tools.YiweiTools</string>"));
      YW_CHECK(NULL != strstr(pcPlist, "YiweiTools.app/Contents/MacOS/YiweiTools"));
      YW_CHECK(NULL != strstr(pcPlist, "<key>RunAtLoad</key>\n\t<true/>"));
      YW_CHECK(NULL != strstr(pcPlist, "<key>KeepAlive</key>\n\t<false/>"));
      dm_free(pcPlist);
    }
  }
#endif

#if !defined(_WIN32)
  /* 3. 通过 yw_shell_ipc 直连进程内嵌 tools.sock，核验 GET_STATE 与关闭 AUTOSTART 移除 plist */
  {
    yw_test_uds_io_st stUds;
    yw_shell_io_ops_st stOps;
    yw_shell_ipc_opt_st stIpcOpt;
    yw_shell_ipc_t *pstCli = NULL;
    uint8 au8Resp[4096];
    yw_shell_rpc_io_st stRpc;

    stUds.iFd = -1;
    memset(&stOps, 0, sizeof(stOps));
    stOps.pfConnect = yw__test_uds_connect;
    stOps.pfClose = yw__test_uds_close;
    stOps.pfWriteAll = yw__test_uds_write_all;
    stOps.pfPollRead = yw__test_uds_poll_read;
    stOps.pfMonoMs = yw__test_mono_ms;
    stOps.pvOs = &stUds;

    memset(&stIpcOpt, 0, sizeof(stIpcOpt));
    stIpcOpt.pcEndpoint = acIpcPath;
    stIpcOpt.u8ClientOs = (uint8)YW_CLIENT_OS_MACOS;
    stIpcOpt.u8ClientRole = (uint8)YW_CLIENT_ROLE_TRAY_PANEL;
    stIpcOpt.pstIo = &stOps;

    pstCli = yw_shell_ipc_create(&stIpcOpt);
    YW_CHECK(NULL != pstCli);

    memset(&stRpc, 0, sizeof(stRpc));
    stRpc.u16OpID = (uint16)YW_OP_P2_GET_STATE;
    stRpc.pu8RespBuf = au8Resp;
    stRpc.uRespCap = sizeof(au8Resp);
    stRpc.u32TimeoutMs = 1000u;
    YW_CHECK(DM_PLUG_OK == yw_shell_ipc_call(pstCli, &stRpc));
    YW_CHECK(0 == stRpc.i32RespStatus);
    {
      dm_tlv_rd_st stRd;
      dm_tlv_item_st stIt;
      uint16 u16Port = 0u;
      uint8 u8Flags = 0u;
      dm_tlv_rd_init(&stRd, au8Resp, stRpc.uRespLen);
      while (1 == dm_tlv_next(&stRd, &stIt))
      {
        if (YW_T_SHARE_PORT == stIt.u16Tag)
        {
          (void)dm_tlv_as_u16(&stIt, &u16Port);
        }
        else if (YW_T_P2_BOOL_VAL == stIt.u16Tag)
        {
          (void)dm_tlv_as_u8(&stIt, &u8Flags);
        }
      }
      YW_CHECK(48123u == u16Port);
      YW_CHECK(0u != (u8Flags & (uint8)YW_P2_CFG_FLAG_SYS_AUTOSTART));
    }

    /* 关闭开机自启 -> 移除 plist、更新 tools_config.json、仍不碰 config.json */
    {
      uint8 au8Req[16];
      dm_tlv_wr_st stWr;
      dm_tlv_wr_init(&stWr, au8Req, sizeof(au8Req));
      (void)dm_tlv_put_u8(&stWr, YW_T_P2_BOOL_VAL, 0u);
      memset(&stRpc, 0, sizeof(stRpc));
      stRpc.u16OpID = (uint16)YW_OP_SYS_SET_AUTOSTART;
      stRpc.pu8Req = au8Req;
      stRpc.uReqLen = dm_tlv_wr_len(&stWr);
      stRpc.pu8RespBuf = au8Resp;
      stRpc.uRespCap = sizeof(au8Resp);
      stRpc.u32TimeoutMs = 1000u;
      YW_CHECK(DM_PLUG_OK == yw_shell_ipc_call(pstCli, &stRpc));
      YW_CHECK(0 == stRpc.i32RespStatus);
    }
    yw_shell_ipc_destroy(pstCli);
  }

#if defined(__APPLE__)
  YW_CHECK(0 != access(acPlistPath, F_OK));
#endif
  YW_CHECK(DM_SUCCESS == dm_fs_read_file(acToolsCfg, 65536u, &pcToolsJson, &uToolsLen));
  if (NULL != pcToolsJson)
  {
    YW_CHECK(NULL != strstr(pcToolsJson, "\"sys_autostart\": false"));
    dm_free(pcToolsJson);
  }
  YW_CHECK(DM_SUCCESS == dm_fs_read_file(acLegacyCfg, 65536u, &pcAfterLegacy, &uAfterLen));
  YW_CHECK((uOrigLen == uAfterLen) && (NULL != pcAfterLegacy) &&
           (0 == memcmp(pcOrigLegacy, pcAfterLegacy, uOrigLen)));
  dm_free(pcAfterLegacy);
  (void)unsetenv("YW_LAUNCH_AGENTS_DIR");
#endif

  /* 4. 优雅停止并销毁内嵌服务（跨线程唤醒 + join） */
  yw_tools_svc_stop_and_destroy(pstSvc);
  dm_free(pcOrigLegacy);
  (void)dm_fs_rm_rf(pcBaseDir);
  return;
}

int main(int argc, char **argv)
{
  char acTmp[256] = {0};
  char acDefaultDir[320] = {0};
  const char *pcWorkDir = NULL;

  if (argc >= 2)
  {
    pcWorkDir = argv[1];
  }
  else
  {
    size_t uLen = sizeof(acTmp);
    if (0 == dm_os_tmpdir(acTmp, &uLen))
    {
      (void)snprintf(acDefaultDir, sizeof(acDefaultDir), "%s/yw_test_tools_svc_%d", acTmp,
                     (int)dm_os_getpid());
      pcWorkDir = acDefaultDir;
    }
    else
    {
      pcWorkDir = "/tmp/yw_test_tools_svc";
    }
  }

  dm_mem_tag_init();
  yw__test_tools_config_and_embedded_svc(pcWorkDir);
  YW_CHECK(0u == dm_mem_bad_free_count());

  (void)printf("[test_tools_svc] passed=%d failed=%d\n", g_iPass, g_iFail);
  return (0 == g_iFail) ? 0 : 1;
}
