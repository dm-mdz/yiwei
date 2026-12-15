/**
 ******************************************************************************
 * @file    yw_mac_voice_menu.h
 * @brief   语音浮条与悬浮控台球共用的「语种勾选 + 麦克风 + 快捷小工具与语音配置分组菜单」及
 *          Yiwei.app -> YiweiTools.app 零权限越界截图桥接。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_MAC_VOICE_MENU_H
#define YW_MAC_VOICE_MENU_H

#import <Cocoa/Cocoa.h>
#import "yw_mac_uds_client.h"

NS_ASSUME_NONNULL_BEGIN

@interface YWMacVoiceMenuConfig : NSObject

@property(nonatomic, copy) NSString *title;
@property(nonatomic, assign) YWMacVoiceLang voiceLang;
@property(nonatomic, copy, nullable) NSString *voiceMicDevice;
@property(nonatomic, assign) BOOL includeMicSubmenu;
@property(nonatomic, copy, nullable) void (^onSelectVoiceLang)(YWMacVoiceLang lang);
@property(nonatomic, copy, nullable) NSArray<YWMacAudioDevice *> * (^onFetchAudioDevices)(void);
@property(nonatomic, copy, nullable) void (^onSelectMicDevice)(NSString *deviceName);
@property(nonatomic, copy, nullable) NSString *extraActionTitle;
@property(nonatomic, copy, nullable) void (^onExtraAction)(void);

@end

@interface YWMacToolboxMenuConfig : NSObject

@property(nonatomic, assign) YWMacVoiceLang voiceLang;
@property(nonatomic, copy, nullable) NSString *voiceMicDevice;
@property(nonatomic, copy, nullable) NSString *asrModel;
@property(nonatomic, copy, nullable) NSString *modelDir;
@property(nonatomic, copy, nullable) NSString *capHotkeyRaw;
@property(nonatomic, copy, nullable) void (^onTriggerCapture)(void);
@property(nonatomic, copy, nullable) NSArray<YWMacAudioDevice *> * (^onFetchAudioDevices)(void);
@property(nonatomic, copy, nullable) void (^onSelectMicDevice)(NSString *deviceName);
@property(nonatomic, copy, nullable) void (^onSelectLocalAsrModel)(NSString *modelToken);
@property(nonatomic, copy, nullable) void (^onSelectRemoteAsr)(void);
@property(nonatomic, copy, nullable) void (^onOpenRemoteAsrConfig)(void);
@property(nonatomic, copy, nullable) void (^onOpenSettings)(void);
@property(nonatomic, copy, nullable) void (^onSelectVoiceLang)(YWMacVoiceLang lang);

@end

/* 构建语音右键菜单（中英自动/仅中文/仅英文 + 可选麦克风子菜单 + 可选末尾自定义动作） */
NSMenu *yw_mac_voice_menu_build_context_menu(YWMacVoiceMenuConfig *config);

/* 构建悬浮球第 3 颗技能键的原生分组菜单（快捷工具 / 语音设置 -> 麦克风 / 语音模型 / 识别语种） */
NSMenu *yw_mac_voice_menu_build_toolbox_menu(YWMacToolboxMenuConfig *config);

/* 只读解析 ~/Library/Application Support/Yiwei/tools_config.json 中的 cap_hotkey（缺省回退 shift+ctrl+a） */
NSString *yw_mac_read_capture_hotkey_raw(void);

/* 后台串行队列触发 YiweiTools.app 截图（已运行直发 tools.sock，未运行零抢焦静默拉起后重试；
 * 失败或功能未启用通过主线程回调 onNotice 上报轻提示） */
void yw_mac_trigger_tools_capture_async(void (^_Nullable onNotice)(NSString *msg));

/* 单测注入钩子（离线覆盖已运行直发 / 未运行冷启重试 / 未安装提示与自定义 tools_config.json 路径） */
typedef BOOL (^YWMacToolsCaptureProbeHandler)(int32_t *outStatus);
typedef BOOL (^YWMacToolsAppLaunchHandler)(void);

/* YW_TEST_HOOK */
void yw_mac_set_tools_capture_hooks_for_testing(
    YWMacToolsCaptureProbeHandler _Nullable probeHandler,
    YWMacToolsAppLaunchHandler _Nullable launchHandler,
    uint32_t retryIntervalMs,
    uint32_t maxRetries);
/* YW_TEST_HOOK */
void yw_mac_set_tools_config_path_for_testing(NSString *_Nullable path);

NS_ASSUME_NONNULL_END

#endif /* YW_MAC_VOICE_MENU_H */
