/**
 ******************************************************************************
 * @file    yw_mac_daemon_launcher.m
 * @brief   macOS 同包守护进程路径解析与非阻塞防抖拉起 + 12B 热键编解码 + IPC DTO 模型实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#import "yw_mac_uds_client.h"
#include "yw_shell_p1.h"
#include "yw_shell_uds_posix.h"

#include <fcntl.h>
#include <limits.h>
#include <os/lock.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

/* ==================== 12B 热键编解码与合法性校验（复用 shell/common/yw_shell_p1）
 * ==================== */

static yw_shell_hotkey_st yw_mac_to_shell_hk(const yw_mac_hotkey_st *pstHk)
{
  yw_shell_hotkey_st out;
  memset(&out, 0, sizeof(out));
  if (pstHk != NULL)
  {
    out.u8Kind = pstHk->u8Kind;
    out.u8AllowDoubleTap = pstHk->u8AllowDoubleTap;
    out.u16HoldMinMs = pstHk->u16HoldMinMs;
    out.u16DoubleTapMs = pstHk->u16DoubleTapMs;
    out.u16Keycode = pstHk->u16Keycode;
    out.u32ModMask = pstHk->u32ModMask;
  }
  return out;
}

static yw_mac_hotkey_st yw_shell_to_mac_hk(const yw_shell_hotkey_st *pstHk)
{
  yw_mac_hotkey_st out;
  memset(&out, 0, sizeof(out));
  if (pstHk != NULL)
  {
    out.u8Kind = pstHk->u8Kind;
    out.u8AllowDoubleTap = pstHk->u8AllowDoubleTap;
    out.u16HoldMinMs = pstHk->u16HoldMinMs;
    out.u16DoubleTapMs = pstHk->u16DoubleTapMs;
    out.u16Keycode = pstHk->u16Keycode;
    out.u32ModMask = pstHk->u32ModMask;
  }
  return out;
}

yw_mac_hotkey_st yw_mac_hotkey_default(void)
{
  yw_shell_hotkey_st hk;
  yw_shell_hotkey_init_default(&hk);
  return yw_shell_to_mac_hk(&hk);
}

int yw_mac_hotkey_validate(const yw_mac_hotkey_st *pstHk)
{
  if (pstHk == NULL)
  {
    return YW_ERR_HOTKEY_INVALID;
  }
  yw_shell_hotkey_st sh = yw_mac_to_shell_hk(pstHk);
  return yw_shell_hotkey_validate(&sh);
}

int yw_mac_hotkey_encode(const yw_mac_hotkey_st *pstHk, uint8_t au8Out[12])
{
  if (pstHk == NULL || au8Out == NULL)
  {
    return YW_ERR_HOTKEY_INVALID;
  }
  yw_shell_hotkey_st sh = yw_mac_to_shell_hk(pstHk);
  return yw_shell_hotkey_encode(&sh, au8Out);
}

int yw_mac_hotkey_decode(const uint8_t au8In[12], yw_mac_hotkey_st *pstOut)
{
  if (au8In == NULL || pstOut == NULL)
  {
    return YW_ERR_HOTKEY_INVALID;
  }
  yw_shell_hotkey_st sh;
  int rc = yw_shell_hotkey_decode(au8In, &sh);
  if (rc != YW_ERR_OK)
  {
    return rc;
  }
  *pstOut = yw_shell_to_mac_hk(&sh);
  return YW_ERR_OK;
}

NSString *yw_mac_hotkey_display_name(const yw_mac_hotkey_st *pstHk)
{
  yw_shell_hotkey_st sh;
  const yw_shell_hotkey_st *pSh = NULL;
  if (pstHk != NULL)
  {
    sh = yw_mac_to_shell_hk(pstHk);
    pSh = &sh;
  }
  char acBuf[64];
  (void)yw_shell_hotkey_format_utf8(pSh, (uint8)YW_CLIENT_OS_MACOS, acBuf, sizeof(acBuf));
  NSString *formatted = [NSString stringWithUTF8String:acBuf] ?: @"右 Option";
  if (pstHk != NULL && pstHk->u8Kind == YWMacHotkeyKindCombo)
  {
    /* 将公共层 "Ctrl+Cmd+Option+Shift+Key" 映射为 macOS 原生紧凑符号 "⌃⌥⇧⌘Key" */
    NSString *keyPart = formatted;
    NSString *const kModPrefixes[4] = {@"Ctrl+", @"Cmd+", @"Option+", @"Shift+"};
    BOOL strippedAny = NO;
    for (NSUInteger i = 0u; i < 4u; i++)
    {
      if ([keyPart hasPrefix:kModPrefixes[i]])
      {
        keyPart = [keyPart substringFromIndex:kModPrefixes[i].length];
        strippedAny = YES;
      }
    }
    if (strippedAny && keyPart.length > 0u)
    {
      NSMutableString *mac = [NSMutableString string];
      if ((pstHk->u32ModMask & YW_MAC_MOD_CTRL) != 0u)
      {
        [mac appendString:@"⌃"];
      }
      if ((pstHk->u32ModMask & YW_MAC_MOD_ALT) != 0u)
      {
        [mac appendString:@"⌥"];
      }
      if ((pstHk->u32ModMask & YW_MAC_MOD_SHIFT) != 0u)
      {
        [mac appendString:@"⇧"];
      }
      if ((pstHk->u32ModMask & YW_MAC_MOD_META) != 0u)
      {
        [mac appendString:@"⌘"];
      }
      if (mac.length > 0u)
      {
        [mac appendString:keyPart];
        return mac;
      }
    }
  }
  return formatted;
}

NSString *yw_mac_default_ipc_endpoint(void)
{
  const char *home = getenv("HOME");
  if (home == NULL || home[0] == '\0')
  {
    home = NSHomeDirectory().UTF8String;
  }
  if (home == NULL)
  {
    return @"/tmp/yiwei.sock";
  }
  return [NSString stringWithFormat:@"%s/Library/Application Support/Yiwei/yiwei.sock", home];
}

NSString *yw_mac_tools_ipc_endpoint(void)
{
  const char *home = getenv("HOME");
  if (home == NULL || home[0] == '\0')
  {
    home = NSHomeDirectory().UTF8String;
  }
  if (home == NULL)
  {
    return @"/tmp/yiwei_tools.sock";
  }
  return [NSString stringWithFormat:@"%s/Library/Application Support/Yiwei/tools.sock", home];
}

uint64_t yw_mac_mono_ms(void)
{
  return (uint64_t)yw_shell_uds_mono_ms();
}

/* ==================== 同包 yiwei_d 路径解析与非阻塞防抖自动拉起 ==================== */

static os_unfair_lock g_daemonSpawnLock = OS_UNFAIR_LOCK_INIT;
static BOOL g_hasLastDaemonSpawnMs = NO;
static uint64_t g_lastDaemonSpawnMs = 0u;
static YWMacDaemonSpawnHandler g_daemonSpawnHandlerForTest = nil;

static BOOL yw_mac_verify_bundled_exec(NSString *bundlePath, NSString *daemonPath)
{
  if (daemonPath.length == 0 || bundlePath.length == 0 ||
      ![[NSFileManager defaultManager] isExecutableFileAtPath:daemonPath])
  {
    return NO;
  }
  /* 纵深防御：lstat 拒收符号链接与非常规文件，且 realpath 必须严格落在规范化 bundlePath 之内 */
  const char *cDaemonPath = daemonPath.fileSystemRepresentation;
  const char *cBundlePath = bundlePath.fileSystemRepresentation;
  struct stat stDaemon;
  char daemonReal[PATH_MAX];
  char bundleReal[PATH_MAX];
  memset(&stDaemon, 0, sizeof(stDaemon));
  if (cDaemonPath == NULL || cBundlePath == NULL || 0 != lstat(cDaemonPath, &stDaemon) ||
      !S_ISREG(stDaemon.st_mode))
  {
    return NO;
  }
  if (NULL == realpath(cDaemonPath, daemonReal) || NULL == realpath(cBundlePath, bundleReal))
  {
    return NO;
  }
  size_t bundleRealLen = strlen(bundleReal);
  while (bundleRealLen > 1u && bundleReal[bundleRealLen - 1u] == '/')
  {
    bundleReal[--bundleRealLen] = '\0';
  }
  if (bundleRealLen == 0u || 0 != strncmp(daemonReal, bundleReal, bundleRealLen) ||
      daemonReal[bundleRealLen] != '/')
  {
    return NO;
  }
  return YES;
}

BOOL yw_mac_resolve_bundled_daemon(NSBundle *_Nullable bundle,
                                   NSString *_Nullable *_Nullable outDaemonPath,
                                   NSString *_Nullable *_Nullable outRimeDir)
{
  if (outDaemonPath != NULL)
  {
    *outDaemonPath = nil;
  }
  if (outRimeDir != NULL)
  {
    *outRimeDir = nil;
  }

  NSBundle *targetBundle = (bundle != nil) ? bundle : [NSBundle mainBundle];
  if (targetBundle == nil)
  {
    return NO;
  }

  NSFileManager *fm = [NSFileManager defaultManager];
  NSString *bundlePath = targetBundle.bundlePath;
  NSString *daemonPath = [targetBundle pathForAuxiliaryExecutable:@"yiwei_d"];
  if (daemonPath.length == 0 && bundlePath.length > 0)
  {
    daemonPath = [bundlePath stringByAppendingPathComponent:@"Contents/MacOS/yiwei_d"];
  }
  if (!yw_mac_verify_bundled_exec(bundlePath, daemonPath))
  {
    return NO;
  }

  NSString *resPath = targetBundle.resourcePath;
  if (resPath.length == 0 && targetBundle.bundlePath.length > 0)
  {
    resPath = [targetBundle.bundlePath stringByAppendingPathComponent:@"Contents/Resources"];
  }
  NSString *rimeDir = nil;
  if (resPath.length > 0)
  {
    NSString *candRime = [resPath stringByAppendingPathComponent:@"rime"];
    BOOL isDir = NO;
    if ([fm fileExistsAtPath:candRime isDirectory:&isDir] && isDir)
    {
      rimeDir = candRime;
    }
  }

  if (outDaemonPath != NULL)
  {
    *outDaemonPath = daemonPath;
  }
  if (outRimeDir != NULL)
  {
    *outRimeDir = rimeDir;
  }
  return YES;
}

static BOOL yw_mac_resolve_bundled_tools_daemon(NSBundle *_Nullable bundle,
                                                NSString *_Nullable *_Nullable outDaemonPath)
{
  if (outDaemonPath != NULL)
  {
    *outDaemonPath = nil;
  }
  NSBundle *targetBundle = (bundle != nil) ? bundle : [NSBundle mainBundle];
  if (targetBundle == nil)
  {
    return NO;
  }
  NSString *bundlePath = targetBundle.bundlePath;
  NSString *daemonPath = [targetBundle pathForAuxiliaryExecutable:@"yiwei_tools_d"];
  if (daemonPath.length == 0 && bundlePath.length > 0)
  {
    daemonPath = [bundlePath stringByAppendingPathComponent:@"Contents/MacOS/yiwei_tools_d"];
  }
  if (!yw_mac_verify_bundled_exec(bundlePath, daemonPath))
  {
    return NO;
  }
  if (outDaemonPath != NULL)
  {
    *outDaemonPath = daemonPath;
  }
  return YES;
}

static void yw_mac_spawn_daemon_bg(NSString *daemonPath, NSArray<NSString *> *args)
{
  if (daemonPath.length == 0 || args.count == 0 || args.count > 7u)
  {
    return;
  }
  const char *exePath = daemonPath.fileSystemRepresentation;
  if (exePath == NULL || exePath[0] == '\0')
  {
    return;
  }

  char *argv[8];
  memset(argv, 0, sizeof(argv));
  NSUInteger argc = args.count;
  for (NSUInteger i = 0; i < argc; i++)
  {
    const char *cstr = args[i].fileSystemRepresentation;
    if (cstr == NULL)
    {
      return;
    }
    argv[i] = (char *)(uintptr_t)cstr;
  }
  argv[argc] = NULL;

  posix_spawn_file_actions_t actions;
  if (0 != posix_spawn_file_actions_init(&actions))
  {
    return;
  }
  (void)posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
  (void)posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
  (void)posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);

  posix_spawnattr_t attr;
  BOOL hasAttr = (0 == posix_spawnattr_init(&attr));
  if (hasAttr)
  {
    /* 严禁将 GCD 工作线程被屏蔽的 SIGTERM/SIGINT 掩码遗传给子守护进程（P0-4） */
    sigset_t emptyMask;
    sigset_t defSigs;
    sigemptyset(&emptyMask);
    sigfillset(&defSigs);
    (void)posix_spawnattr_setsigmask(&attr, &emptyMask);
    (void)posix_spawnattr_setsigdefault(&attr, &defSigs);
    (void)posix_spawnattr_setflags(&attr, (short)(POSIX_SPAWN_CLOEXEC_DEFAULT |
                                                  POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF));
  }

  pid_t pid = -1;
  int rc = posix_spawn(&pid, exePath, &actions, hasAttr ? &attr : NULL, argv, environ);
  (void)posix_spawn_file_actions_destroy(&actions);
  if (hasAttr)
  {
    (void)posix_spawnattr_destroy(&attr);
  }
  if (rc != 0 || pid <= 0)
  {
    return;
  }

  /* 异步收尸防僵尸进程（零阻塞线程） */
  dispatch_queue_t q = dispatch_get_global_queue(QOS_CLASS_UTILITY, 0);
  dispatch_source_t procSrc =
      dispatch_source_create(DISPATCH_SOURCE_TYPE_PROC, (uintptr_t)pid, DISPATCH_PROC_EXIT, q);
  if (procSrc != nil)
  {
    dispatch_source_set_event_handler(procSrc, ^{
      int status = 0;
      (void)waitpid(pid, &status, WNOHANG);
      dispatch_source_cancel(procSrc);
    });
    dispatch_resume(procSrc);
  }
  else
  {
    /* DISPATCH_SOURCE_TYPE_PROC 创建失败时的非阻塞延迟兜底收尸 */
    int status = 0;
    if (waitpid(pid, &status, WNOHANG) == 0)
    {
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(500 * NSEC_PER_MSEC)), q, ^{
        int stLater = 0;
        (void)waitpid(pid, &stLater, WNOHANG);
      });
    }
  }
}

BOOL yw_mac_try_autolaunch_daemon(NSBundle *_Nullable bundle, uint64_t nowMs)
{
  NSString *daemonPath = nil;
  NSString *rimeDir = nil;
  if (!yw_mac_resolve_bundled_daemon(bundle, &daemonPath, &rimeDir))
  {
    return NO;
  }

  YWMacDaemonSpawnHandler testHandler = nil;
  os_unfair_lock_lock(&g_daemonSpawnLock);
  if (g_hasLastDaemonSpawnMs && nowMs >= g_lastDaemonSpawnMs &&
      (nowMs - g_lastDaemonSpawnMs) < YW_MAC_DAEMON_SPAWN_MIN_INTERVAL_MS)
  {
    os_unfair_lock_unlock(&g_daemonSpawnLock);
    return NO;
  }
  g_hasLastDaemonSpawnMs = YES;
  g_lastDaemonSpawnMs = nowMs;
  testHandler = g_daemonSpawnHandlerForTest;
  os_unfair_lock_unlock(&g_daemonSpawnLock);

  NSMutableArray<NSString *> *args = [NSMutableArray arrayWithObject:daemonPath];
  if (rimeDir.length > 0)
  {
    [args addObject:@"--rime-dir"];
    [args addObject:rimeDir];
  }
  [args addObject:@"--no-p2"];
  NSArray<NSString *> *immutableArgs = [args copy];
  if (testHandler != nil)
  {
    return testHandler(daemonPath, immutableArgs);
  }

  dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
    yw_mac_spawn_daemon_bg(daemonPath, immutableArgs);
  });
  return YES;
}

BOOL yw_mac_try_autolaunch_tools_daemon(NSBundle *_Nullable bundle, uint64_t nowMs)
{
  NSString *daemonPath = nil;
  if (!yw_mac_resolve_bundled_tools_daemon(bundle, &daemonPath))
  {
    return NO;
  }

  YWMacDaemonSpawnHandler testHandler = nil;
  os_unfair_lock_lock(&g_daemonSpawnLock);
  if (g_hasLastDaemonSpawnMs && nowMs >= g_lastDaemonSpawnMs &&
      (nowMs - g_lastDaemonSpawnMs) < YW_MAC_DAEMON_SPAWN_MIN_INTERVAL_MS)
  {
    os_unfair_lock_unlock(&g_daemonSpawnLock);
    return NO;
  }
  g_hasLastDaemonSpawnMs = YES;
  g_lastDaemonSpawnMs = nowMs;
  testHandler = g_daemonSpawnHandlerForTest;
  os_unfair_lock_unlock(&g_daemonSpawnLock);

  NSArray<NSString *> *args = @[ daemonPath ];
  if (testHandler != nil)
  {
    return testHandler(daemonPath, args);
  }

  dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
    yw_mac_spawn_daemon_bg(daemonPath, args);
  });
  return YES;
}

void yw_mac_terminate_tools_daemon(void)
{
  const char *home = getenv("HOME");
  if (home == NULL || home[0] == '\0')
  {
    home = NSHomeDirectory().UTF8String;
  }
  if (home == NULL)
  {
    return;
  }
  NSString *lockPath =
      [NSString stringWithFormat:@"%s/Library/Application Support/Yiwei/tools.lock", home];
  NSString *content = [NSString stringWithContentsOfFile:lockPath
                                                encoding:NSUTF8StringEncoding
                                                   error:nil];
  if (content.length == 0)
  {
    return;
  }
  int pid = 0;
  if (sscanf(content.UTF8String, "pid %d", &pid) == 1 && pid > 1)
  {
    (void)kill((pid_t)pid, SIGTERM);
  }
}

void yw_mac_set_daemon_spawn_handler_for_testing(YWMacDaemonSpawnHandler _Nullable handler)
{
  os_unfair_lock_lock(&g_daemonSpawnLock);
  g_daemonSpawnHandlerForTest = [handler copy];
  os_unfair_lock_unlock(&g_daemonSpawnLock);
}

void yw_mac_reset_daemon_autolaunch_for_testing(void)
{
  os_unfair_lock_lock(&g_daemonSpawnLock);
  g_hasLastDaemonSpawnMs = NO;
  g_lastDaemonSpawnMs = 0u;
  os_unfair_lock_unlock(&g_daemonSpawnLock);
}

/* ==================== DTO 实现 ==================== */

@implementation YWMacCandPage
- (instancetype)init
{
  self = [super init];
  if (self != nil)
  {
    _candidates = @[];
    _candidateKinds = @[];
  }
  return self;
}
@end

@implementation YWMacVoiceEvent
@end

@implementation YWMacModelItem
@end

@implementation YWMacUpdaterInfo
@end

@implementation YWMacAudioDevice
@end

@implementation YWMacSettingsSnapshot
- (instancetype)init
{
  self = [super init];
  if (self != nil)
  {
    _lang = YWMacLangZH;
    _dictKind = YWMacDictKindCompact;
    _voiceLang = YWMacVoiceLangAuto;
    _voiceEnabled = YES;
    _voiceFloatBtn = NO;
    _voiceMicDevice = @"";
    _asrModel = @"";
    _voiceHotkey = yw_mac_hotkey_default();
    _idleMin = 5u;
    _modelDir = @"~/Library/Application Support/Yiwei/models";
    _models = @[];
  }
  return self;
}
@end
