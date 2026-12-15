/**
 ******************************************************************************
 * @file    yw_mac_updater.m
 * @brief   macOS 原子升级辅助器实现（codesign -R + renamex_np(RENAME_SWAP) + 自动回滚）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#import "yw_mac_updater.h"
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static BOOL yw_is_system_prefix(NSString *path)
{
  if (path == nil || path.length == 0)
  {
    return NO;
  }
  return ([path isEqualToString:@"/Library/Input Methods"] ||
          [path hasPrefix:@"/Library/Input Methods/"] ||
          [path isEqualToString:@"/System/Library/Input Methods"] ||
          [path hasPrefix:@"/System/Library/Input Methods/"]);
}

static NSString *_Nullable yw_realpath_existing_or_parent(NSString *path)
{
  if (path == nil || path.length == 0)
  {
    return nil;
  }
  char resolved[PATH_MAX];
  if (realpath(path.fileSystemRepresentation, resolved) != NULL)
  {
    return [NSString stringWithUTF8String:resolved];
  }
  NSString *parent = [path stringByDeletingLastPathComponent];
  NSString *leaf = [path lastPathComponent];
  if (parent.length > 0 && ![parent isEqualToString:path] &&
      realpath(parent.fileSystemRepresentation, resolved) != NULL)
  {
    NSString *rp = [NSString stringWithUTF8String:resolved];
    return [rp stringByAppendingPathComponent:leaf];
  }
  return nil;
}

static NSError *yw_upd_err(YWMacUpdaterResult code, NSString *msg)
{
  return [NSError errorWithDomain:@"org.yiwei.updater"
                             code:(NSInteger)code
                         userInfo:@{NSLocalizedDescriptionKey : msg ?: @"update error"}];
}

static BOOL yw_is_non_symlink_dir(NSString *path)
{
  struct stat st;
  if (path == nil || path.length == 0)
  {
    return NO;
  }
  if (lstat(path.fileSystemRepresentation, &st) != 0)
  {
    return NO;
  }
  return (S_ISDIR(st.st_mode) && !S_ISLNK(st.st_mode)) ? YES : NO;
}

@implementation YWMacUpdater

+ (NSString *)defaultInstallPath
{
  return [NSHomeDirectory() stringByAppendingPathComponent:@"Library/Input Methods/Yiwei.app"];
}

+ (BOOL)isSystemInstallPath:(NSString *)appPath
{
  if (appPath == nil || appPath.length == 0)
  {
    return NO;
  }
  NSString *std = [appPath stringByStandardizingPath];
  if (yw_is_system_prefix(appPath) || yw_is_system_prefix(std))
  {
    return YES;
  }
  NSString *resOrig = [[appPath stringByResolvingSymlinksInPath] stringByStandardizingPath];
  NSString *resStd = [[std stringByResolvingSymlinksInPath] stringByStandardizingPath];
  if (yw_is_system_prefix(resOrig) || yw_is_system_prefix(resStd))
  {
    return YES;
  }
  NSString *rpOrig = yw_realpath_existing_or_parent(appPath);
  NSString *rpStd = yw_realpath_existing_or_parent(std);
  if (yw_is_system_prefix(rpOrig) || yw_is_system_prefix(rpStd))
  {
    return YES;
  }
  return NO;
}

+ (NSString *)defaultCodeSignRequirementForTeamID:(nullable NSString *)teamID
                                 bundleIdentifier:(NSString *)bundleID
{
  NSString *bid = (bundleID.length > 0) ? bundleID : @"org.yiwei.inputmethod.Yiwei";
  if (teamID != nil && teamID.length > 0)
  {
    return [NSString stringWithFormat:@"anchor apple generic and identifier \"%@\" and "
                                      @"certificate leaf[subject.OU] = \"%@\"",
                                      bid, teamID];
  }
  return [NSString stringWithFormat:@"anchor apple generic and identifier \"%@\"", bid];
}

+ (BOOL)verifyBundleSignatureAtPath:(NSString *)appPath
                        requirement:(NSString *)requirement
                           outError:(NSError *_Nullable *_Nullable)outError
{
  if (!yw_is_non_symlink_dir(appPath))
  {
    if (outError != NULL)
    {
      *outError = yw_upd_err(YWMacUpdaterResultSymlinkDenied,
                             @"Staged bundle is missing or is a symbolic link");
    }
    return NO;
  }

  NSString *trimmedReq = [requirement
      stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
  if (trimmedReq == nil || trimmedReq.length == 0)
  {
    if (outError != NULL)
    {
      *outError = yw_upd_err(YWMacUpdaterResultCodeSignFailed,
                             @"codesign requirement (-R) must not be nil or empty");
    }
    return NO;
  }

  NSTask *task = [[NSTask alloc] init];
  task.executableURL = [NSURL fileURLWithPath:@"/usr/bin/codesign"];
  task.arguments = @[ @"--verify", @"--deep", @"--strict", @"-R", trimmedReq, @"--", appPath ];

  NSPipe *errPipe = [NSPipe pipe];
  task.standardError = errPipe;
  task.standardOutput = [NSFileHandle fileHandleWithNullDevice];

  NSError *launchErr = nil;
  if (![task launchAndReturnError:&launchErr])
  {
    if (outError != NULL)
    {
      *outError = launchErr
                      ?: yw_upd_err(YWMacUpdaterResultCodeSignFailed,
                                    @"Failed to launch /usr/bin/codesign");
    }
    return NO;
  }
  /* 必须在 waitUntilExit 之前读尽 stderr 管道，彻底杜绝 64KB 缓冲区写满死锁 */
  NSData *errData = [[errPipe fileHandleForReading] readDataToEndOfFile];
  [task waitUntilExit];
  if (task.terminationStatus != 0)
  {
    NSString *detail = [[NSString alloc] initWithData:errData encoding:NSUTF8StringEncoding];
    if (outError != NULL)
    {
      NSString *msg = detail.length > 0
                          ? [NSString stringWithFormat:@"codesign -R failed: %@", detail]
                          : @"codesign -R verification failed";
      *outError = yw_upd_err(YWMacUpdaterResultCodeSignFailed, msg);
    }
    return NO;
  }
  return YES;
}

+ (BOOL)waitForDaemonExit:(pid_t)daemonPid timeoutMs:(uint32_t)timeoutMs
{
  if (daemonPid <= 0)
  {
    return YES;
  }
  uint32_t waited = 0u;
  const uint32_t stepMs = 20u;
  while (waited <= timeoutMs)
  {
    if (kill(daemonPid, 0) != 0 && errno == ESRCH)
    {
      return YES;
    }
    usleep(stepMs * 1000u);
    waited += stepMs;
  }
  return NO;
}

+ (YWMacUpdaterResult)applyAtomicSwapFromStagedApp:(NSString *)stagedAppPath
                                       toTargetApp:(NSString *)targetAppPath
                                       requirement:(NSString *)requirement
                                         daemonPid:(pid_t)daemonPid
                                       drainWaitMs:(uint32_t)drainWaitMs
                                        verifyHook:(nullable YWMacCodeSignVerifyHook)verifyHook
                                        launchHook:(nullable YWMacPostSwapLaunchHook)launchHook
                                          outError:(NSError *_Nullable *_Nullable)outError
{
  if (stagedAppPath.length == 0 || targetAppPath.length == 0)
  {
    if (outError != NULL)
    {
      *outError = yw_upd_err(YWMacUpdaterResultInvalidArgs, @"staged/target path cannot be empty");
    }
    return YWMacUpdaterResultInvalidArgs;
  }
  if ([self isSystemInstallPath:targetAppPath])
  {
    if (outError != NULL)
    {
      *outError = yw_upd_err(YWMacUpdaterResultRequiresSystemInstaller,
                             @"System /Library/Input Methods/ install requires elevated .pkg");
    }
    return YWMacUpdaterResultRequiresSystemInstaller;
  }
  if (!yw_is_non_symlink_dir(stagedAppPath) || !yw_is_non_symlink_dir(targetAppPath))
  {
    if (outError != NULL)
    {
      *outError = yw_upd_err(YWMacUpdaterResultSymlinkDenied,
                             @"Both staged and target bundles must be regular non-symlink dirs");
    }
    return YWMacUpdaterResultSymlinkDenied;
  }

  /* 1. 替换前强制 codesign -R 核验（未提供 verifyHook 时硬拒 nil/空 requirement） */
  NSError *sigErr = nil;
  BOOL sigOk = NO;
  if (verifyHook != nil)
  {
    sigOk = verifyHook(stagedAppPath, requirement ?: @"", &sigErr);
  }
  else
  {
    NSString *trimmedReq = [requirement
        stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    if (trimmedReq == nil || trimmedReq.length == 0)
    {
      if (outError != NULL)
      {
        *outError = yw_upd_err(YWMacUpdaterResultCodeSignFailed,
                               @"codesign requirement (-R) must not be nil or empty");
      }
      return YWMacUpdaterResultCodeSignFailed;
    }
    sigOk = [self verifyBundleSignatureAtPath:stagedAppPath
                                  requirement:trimmedReq
                                     outError:&sigErr];
  }
  if (!sigOk)
  {
    if (outError != NULL)
    {
      *outError = sigErr ?: yw_upd_err(YWMacUpdaterResultCodeSignFailed, @"Signature check failed");
    }
    return YWMacUpdaterResultCodeSignFailed;
  }

  /* 2. 等待旧 yiwei_d 完成退出码 75 优雅排空 */
  if (![self waitForDaemonExit:daemonPid timeoutMs:drainWaitMs])
  {
    if (outError != NULL)
    {
      *outError = yw_upd_err(YWMacUpdaterResultDaemonDrainTimeout,
                             @"Timed out waiting for yiwei_d graceful drain (exit 75)");
    }
    return YWMacUpdaterResultDaemonDrainTimeout;
  }

  /* 3. 同卷使用 renamex_np(..., RENAME_SWAP) 原子交换目录（严禁对非空目录调 rename()） */
  const char *cStaged = stagedAppPath.fileSystemRepresentation;
  const char *cTarget = targetAppPath.fileSystemRepresentation;
  if (renamex_np(cStaged, cTarget, RENAME_SWAP) != 0)
  {
    int savedErrno = errno;
    if (outError != NULL)
    {
      *outError = yw_upd_err(
          YWMacUpdaterResultSwapFailed,
          [NSString stringWithFormat:@"renamex_np(RENAME_SWAP) failed: %s", strerror(savedErrno)]);
    }
    return YWMacUpdaterResultSwapFailed;
  }

  /* 4. 校验/拉起新版进程；若异常立即再次 RENAME_SWAP 原子回滚至旧包 */
  BOOL launchOk = YES;
  NSError *launchErr = nil;
  if (launchHook != nil)
  {
    launchOk = launchHook(targetAppPath, &launchErr);
  }
  else
  {
    /* 默认拉起新 .app（lsopen / open -n） */
    NSString *execPath = [targetAppPath stringByAppendingPathComponent:@"Contents/MacOS/Yiwei"];
    launchOk = [[NSFileManager defaultManager] isExecutableFileAtPath:execPath];
    if (!launchOk)
    {
      launchErr = yw_upd_err(YWMacUpdaterResultLaunchFailedRolledBack,
                             @"New bundle executable missing after swap");
    }
  }

  if (!launchOk)
  {
    (void)renamex_np(cStaged, cTarget, RENAME_SWAP);
    if (outError != NULL)
    {
      *outError = launchErr
                      ?: yw_upd_err(YWMacUpdaterResultLaunchFailedRolledBack,
                                    @"Post-swap launch failed; rolled back to previous app");
    }
    return YWMacUpdaterResultLaunchFailedRolledBack;
  }

  /* 5. 交换成功后清理原旧包（现位于 stagedAppPath） */
  (void)[[NSFileManager defaultManager] removeItemAtPath:stagedAppPath error:nil];
  return YWMacUpdaterResultOK;
}

@end
