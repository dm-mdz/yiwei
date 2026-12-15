/**
 ******************************************************************************
 * @file    yw_mac_voice_menu.h
 * @brief   语音浮条与悬浮控台球共用的「语种勾选 + 麦克风设备子菜单」构建辅助。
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

/* 构建独立麦克风选择菜单（含「自动（跟随系统）」+ 实时硬件设备 + 离线锁定项，回调强绑定至菜单生命周期） */
NSMenu *yw_mac_voice_menu_build_mic_menu(
    NSString *_Nullable currentMicDevice,
    NSArray<YWMacAudioDevice *> * (^_Nullable fetchDevices)(void),
    void (^_Nullable onSelectMic)(NSString *deviceName));

/* 构建语音右键菜单（中英自动/仅中文/仅英文 + 可选麦克风子菜单 + 可选末尾自定义动作） */
NSMenu *yw_mac_voice_menu_build_context_menu(YWMacVoiceMenuConfig *config);

NS_ASSUME_NONNULL_END

#endif /* YW_MAC_VOICE_MENU_H */
