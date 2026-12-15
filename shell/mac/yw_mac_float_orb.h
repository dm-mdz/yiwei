/**
 ******************************************************************************
 * @file    yw_mac_float_orb.h
 * @brief   独立桌面悬浮语音控台球（王者荣耀技能环风格，0 新进程，NonactivatingPanel 绝不抢焦点）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_MAC_FLOAT_ORB_H
#define YW_MAC_FLOAT_ORB_H

#import <Cocoa/Cocoa.h>
#import "yw_mac_theme.h"
#import "yw_mac_uds_client.h"

NS_ASSUME_NONNULL_BEGIN

/* 悬浮控台球屏幕可见区回拉与贴边扇形朝向纯逻辑辅助 */
/* YW_TEST_HOOK */
NSPoint yw_mac_orb_clamp_center_in_rect(NSPoint center, NSRect visibleFrame);
/* YW_TEST_HOOK */
CGFloat yw_mac_orb_fan_angle_for_center(NSPoint center, NSRect visibleFrame);

typedef NS_ENUM(NSInteger, YWMacFloatSkill) {
  YWMacFloatSkillNone = -1,
  YWMacFloatSkillDelete = 0, /* 退格删字（左短点删1字 / 左长按>=0.32s连删 / 右键<0.12s删词 / 右键>=0.12s连删） */
  YWMacFloatSkillUndo = 1,   /* 撤回整理（恢复原语音） */
  YWMacFloatSkillMic = 2,      /* 兼容既有单测别名：快捷小工具与语音设置 */
  YWMacFloatSkillToolbox = 2,  /* 快捷小工具与语音设置（四宫格图标 + 原生分组菜单） */
  YWMacFloatSkillEnter = 3,    /* 回车发送 / 换行 */
  YWMacFloatSkillMainOrb = 99
};

typedef NS_ENUM(NSInteger, YWOrbTimerMode) {
  YWOrbTimerModeNone = 0,
  YWOrbTimerModeLongPress = 1,
  YWOrbTimerModeDeleteHold = 2,
  YWOrbTimerModeDeleteRepeat = 3,
  YWOrbTimerModeAutoCollapse = 4
};

@interface YWMacFloatOrbView : NSView

@property(nonatomic, assign) BOOL ringOpen;
@property(nonatomic, assign) BOOL recording;
@property(nonatomic, assign) CGFloat fanBaseAngleRad; /* 指向屏幕中心方向弧度（isFlipped 坐标系） */
@property(nonatomic, assign) YWMacVoiceLang voiceLang;
@property(nonatomic, copy) NSString *voiceMicDevice;
@property(nonatomic, copy) NSString *asrModel;
@property(nonatomic, copy, nullable) NSString *modelDir;
@property(nonatomic, assign, readonly) CGFloat mainOrbDiameter;
@property(nonatomic, assign, readonly) CGFloat skillRingRadius;
@property(nonatomic, assign, readonly) CGFloat skillButtonDiameter;
@property(nonatomic, assign, readonly) NSInteger skillCount;
@property(nonatomic, assign, readonly) BOOL isMenuShowing;
@property(nonatomic, assign) NSTimeInterval autoCollapseIntervalSec; /* 默认 60s，可注入测试缩时 */
@property(nonatomic, assign, readonly) YWOrbTimerMode activeTimerMode;
@property(nonatomic, assign, readonly) BOOL hasActiveTimer;

@property(nonatomic, copy, nullable) void (^onToggleRing)(BOOL open);
@property(nonatomic, copy, nullable) void (^onToggleVoice)(void);
@property(nonatomic, copy, nullable) void (^onDeleteChar)(void);
@property(nonatomic, copy, nullable) void (^onDeleteWord)(void);
@property(nonatomic, copy, nullable) void (^onSkillLongPress)(YWMacFloatSkill skill);
@property(nonatomic, copy, nullable) void (^onUndoLastSentence)(void);
@property(nonatomic, copy, nullable) void (^onSendReturn)(void);
@property(nonatomic, copy, nullable) NSArray<YWMacAudioDevice *> * (^onFetchAudioDevices)(void);
@property(nonatomic, copy, nullable) void (^onSelectMicDevice)(NSString *deviceName);
@property(nonatomic, copy, nullable) void (^onSelectVoiceLang)(YWMacVoiceLang lang);
@property(nonatomic, copy, nullable) void (^onTriggerCapture)(void);
@property(nonatomic, copy, nullable) void (^onSelectLocalAsrModel)(NSString *modelToken);
@property(nonatomic, copy, nullable) void (^onSelectRemoteAsr)(void);
@property(nonatomic, copy, nullable) void (^onOpenRemoteAsrConfig)(void);
@property(nonatomic, copy, nullable) void (^onOpenSettings)(void);
@property(nonatomic, copy, nullable) void (^onDisableFloatingOrb)(void);
@property(nonatomic, copy, nullable) void (^onDragDelta)(CGFloat dx, CGFloat dy);
@property(nonatomic, copy, nullable) void (^onDragEnded)(void);

/* 计算第 idx (0..3) 个技能键中心在当前视图局部坐标系中的位置 */
- (NSPoint)centerForSkillIndex:(NSInteger)idx;

/* 判定当前视图局部坐标系（isFlipped=YES）下命中的目标 */
- (YWMacFloatSkill)targetAtLocalPoint:(NSPoint)pt;

/* 编程式点击/长按命中辅助（供自动化单测直接验证交互状态机，零模拟真实系统点击） */
- (void)simulateMainOrbClick;
- (void)simulateMainOrbLongPress;
- (void)simulateSkillClick:(YWMacFloatSkill)skill;
- (void)stopDeleteRepeatTimers;
- (void)refreshAutoCollapseTimer;

/* YW_TEST_HOOK */
- (NSMenu *)buildToolboxMenuForTesting;

@end

@interface YWMacFloatOrbWindow : NSObject

@property(nonatomic, assign, readonly) BOOL enabled;
@property(nonatomic, assign, readonly) BOOL isVisible;
@property(nonatomic, assign, readonly) BOOL ringOpen;
@property(nonatomic, assign, readonly) BOOL recording;
@property(nonatomic, assign, readonly) NSRect panelFrame;
@property(nonatomic, assign, readonly) NSPoint orbCenterScreen;
@property(nonatomic, strong, readonly) NSPanel *panel;
@property(nonatomic, strong, readonly) YWMacFloatOrbView *orbView;

+ (instancetype)sharedWindow;
+ (void)setPersistAnchorForTesting:(BOOL)persist;
- (void)resetForTesting;
- (void)setOrbCenterForTesting:(NSPoint)center;

/* 开启或关闭悬浮控台球（仅 voice_float_btn == YES 时显示） */
- (void)setEnabled:(BOOL)enabled;

/* 同步录音高亮状态（不改变技能环展开/收起状态，球本身绝不变形成胶囊） */
- (void)setRecording:(BOOL)recording;

/* 展开或收起 4 键纯图标技能环（YW-050: 统一 60s 空闲自动/长按/右键收起，0 全局鼠标监听开销） */
- (void)setRingOpen:(BOOL)open;

/* 更新配置与动作回调 */
- (void)syncVoiceLang:(YWMacVoiceLang)voiceLang micDevice:(nullable NSString *)micDevice;

- (void)hide;

@end

NS_ASSUME_NONNULL_END

#endif /* YW_MAC_FLOAT_ORB_H */
