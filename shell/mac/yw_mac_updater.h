/**
 ******************************************************************************
 * @file    yw_mac_updater.h
 * @brief   macOS 原子升级辅助器（codesign -R + renamex_np(RENAME_SWAP) + 退出码 75
 * 协同与自动回滚）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_MAC_UPDATER_H
#define YW_MAC_UPDATER_H

#import <Foundation/Foundation.h>
#include <sys/types.h>

NS_ASSUME_NONNULL_BEGIN

/* 与 <dm/sys_proto.h> DM_EXIT_RESTART 对齐：yiwei_d 优雅排空冷升级退出码 */
#define YW_MAC_UPDATER_EXIT_RESTART 75

typedef NS_ENUM(NSInteger, YWMacUpdaterResult) {
  YWMacUpdaterResultOK = 0,
  YWMacUpdaterResultInvalidArgs = -1,
  YWMacUpdaterResultRequiresSystemInstaller =
      -2, /* 安装在 /Library/Input Methods/ 须走系统提权 .pkg */
  YWMacUpdaterResultSymlinkDenied = -3,
  YWMacUpdaterResultCodeSignFailed = -4,
  YWMacUpdaterResultDaemonDrainTimeout = -5,
  YWMacUpdaterResultSwapFailed = -6,
  YWMacUpdaterResultLaunchFailedRolledBack = -7
};

/* 可注入签名核验钩子（生产态默认走 /usr/bin/codesign --verify --deep --strict -R） */
typedef BOOL (^YWMacCodeSignVerifyHook)(NSString *stagedAppPath, NSString *requirement,
                                        NSError *_Nullable *_Nullable outError);

/* 可注入替换后拉起新进程钩子（返回 NO 触发自动 renamex_np(RENAME_SWAP) 回滚） */
typedef BOOL (^YWMacPostSwapLaunchHook)(NSString *targetAppPath,
                                        NSError *_Nullable *_Nullable outError);

@interface YWMacUpdater : NSObject

/* 默认用户态安装路径：~/Library/Input Methods/Yiwei.app（L2-Q2=A，免 root） */
+ (NSString *)defaultInstallPath;

/* 判断路径是否位于需提权的系统目录 /Library/Input Methods/ */
+ (BOOL)isSystemInstallPath:(nullable NSString *)appPath;

/* 构造默认 codesign -R 约束字符串（校验 TeamID 与 Bundle Identifier） */
+ (NSString *)defaultCodeSignRequirementForTeamID:(nullable NSString *)teamID
                                 bundleIdentifier:(NSString *)bundleID;

/* 调用系统 /usr/bin/codesign --verify --deep --strict -R 核验目标包签名 */
+ (BOOL)verifyBundleSignatureAtPath:(NSString *)appPath
                        requirement:(NSString *)requirement
                           outError:(NSError *_Nullable *_Nullable)outError;

/* 等待 yiwei_d (pid <= 0 跳过) 在指定超时内完成优雅排空退出（约定退出码 75） */
+ (BOOL)waitForDaemonExit:(pid_t)daemonPid timeoutMs:(uint32_t)timeoutMs;

/* 执行完整原子替换流程：
 *   1) 拦截 /Library/ 系统目录与符号链接；
 *   2) codesign -R 核验新包签名（或调用注入测试钩子）；
 *   3) 等待旧 yiwei_d 优雅排空退出（退出码 75）；
 *   4) 同卷调用 renamex_np(staged, target, RENAME_SWAP) 原子交换目录；
 *   5) 调用 postSwapLaunch 拉起新版；若失败则自动再次 renamex_np(RENAME_SWAP) 回滚旧包；
 *   6) 成功后清理交换出来的旧包残留。
 */
+ (YWMacUpdaterResult)applyAtomicSwapFromStagedApp:(NSString *)stagedAppPath
                                       toTargetApp:(NSString *)targetAppPath
                                       requirement:(NSString *)requirement
                                         daemonPid:(pid_t)daemonPid
                                       drainWaitMs:(uint32_t)drainWaitMs
                                        verifyHook:(nullable YWMacCodeSignVerifyHook)verifyHook
                                        launchHook:(nullable YWMacPostSwapLaunchHook)launchHook
                                          outError:(NSError *_Nullable *_Nullable)outError;

@end

NS_ASSUME_NONNULL_END

#endif /* YW_MAC_UPDATER_H */
