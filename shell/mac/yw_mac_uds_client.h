/**
 ******************************************************************************
 * @file    yw_mac_uds_client.h
 * @brief   macOS 非阻塞 UDS 客户端（仅链 yw_shell_ipc -> dm_plug_static，0 libdm/libuv/librime）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_MAC_UDS_CLIENT_H
#define YW_MAC_UDS_CLIENT_H

#import <Foundation/Foundation.h>
#include "yw_shell_ipc.h"
#include "yw_shell_p2.h"
#include "yw_ipc_proto.h"

NS_ASSUME_NONNULL_BEGIN

/* ==================== 与 yw_cfg.h / yw_ime_state.h / LLD-03/04 同源的纯协议枚举
 * ==================== */

/* 规范修饰键掩码（与 src/service/yw_cfg.h 一致） */
#define YW_MAC_MOD_SHIFT (1u << 0u)
#define YW_MAC_MOD_CTRL (1u << 1u)
#define YW_MAC_MOD_ALT (1u << 2u)
#define YW_MAC_MOD_META (1u << 3u)
#define YW_MAC_MOD_ALL_MASK (YW_MAC_MOD_SHIFT | YW_MAC_MOD_CTRL | YW_MAC_MOD_ALT | YW_MAC_MOD_META)

/* 规范键码常量（12B 热键线格式用，与 src/service/yw_cfg.h 一致） */
#define YW_MAC_KEY_LSHIFT 0xE001u
#define YW_MAC_KEY_RSHIFT 0xE002u
#define YW_MAC_KEY_CAPSLOCK 0xE003u
#define YW_MAC_KEY_LALT 0xE004u
#define YW_MAC_KEY_RALT 0xE005u
#define YW_MAC_KEY_LCTRL 0xE006u
#define YW_MAC_KEY_RCTRL 0xE007u
#define YW_MAC_KEY_LMETA 0xE008u
#define YW_MAC_KEY_RMETA 0xE009u
#define YW_MAC_KEY_FN 0xE00Au
#define YW_MAC_KEY_F1 0xE101u
#define YW_MAC_KEY_F2 0xE102u
#define YW_MAC_KEY_F3 0xE103u
#define YW_MAC_KEY_F4 0xE104u
#define YW_MAC_KEY_F5 0xE105u
#define YW_MAC_KEY_F6 0xE106u
#define YW_MAC_KEY_F7 0xE107u
#define YW_MAC_KEY_F8 0xE108u
#define YW_MAC_KEY_F9 0xE109u
#define YW_MAC_KEY_F10 0xE10Au
#define YW_MAC_KEY_F11 0xE10Bu
#define YW_MAC_KEY_F12 0xE10Cu
#define YW_MAC_KEY_F13 0xE10Du
#define YW_MAC_KEY_F14 0xE10Eu
#define YW_MAC_KEY_F15 0xE10Fu
#define YW_MAC_KEY_F16 0xE110u
#define YW_MAC_KEY_F17 0xE111u
#define YW_MAC_KEY_F18 0xE112u
#define YW_MAC_KEY_F19 0xE113u
#define YW_MAC_KEY_F20 0xE114u
#define YW_MAC_KEY_F21 0xE115u
#define YW_MAC_KEY_F22 0xE116u
#define YW_MAC_KEY_F23 0xE117u
#define YW_MAC_KEY_F24 0xE118u
#define YW_MAC_KEY_SPACE 0x0020u

#define YW_MAC_HK_HOLD_MIN_LOW 150u
#define YW_MAC_HK_HOLD_MIN_HIGH 600u
#define YW_MAC_HK_HOLD_DEFAULT 250u
#define YW_MAC_HK_DTAP_MIN_LOW 200u
#define YW_MAC_HK_DTAP_MIN_HIGH 600u
#define YW_MAC_HK_DTAP_DEFAULT 350u

typedef NS_ENUM(uint8_t, YWMacLang) {
  YWMacLangZH = 1,
  YWMacLangEN = 2
};

typedef NS_ENUM(uint8_t, YWMacModKey) {
  YWMacModKeyLShift = 1,
  YWMacModKeyRShift = 2,
  YWMacModKeyCapsLock = 3,
  YWMacModKeyMouseDown = 4
};

typedef NS_ENUM(uint8_t, YWMacModAction) {
  YWMacModActionDown = 1,
  YWMacModActionUp = 2,
  YWMacModActionCancel = 3
};

typedef NS_ENUM(uint8_t, YWMacDictKind) {
  YWMacDictKindCompact = 1,
  YWMacDictKindLarge = 2
};

typedef NS_ENUM(uint8_t, YWMacVoiceLang) {
  YWMacVoiceLangAuto = 0,
  YWMacVoiceLangZH = 1,
  YWMacVoiceLangEN = 2
};

typedef NS_ENUM(uint8_t, YWMacHotkeyKind) {
  YWMacHotkeyKindSingleMod = 1,
  YWMacHotkeyKindFKey = 2,
  YWMacHotkeyKindCombo = 3
};

typedef NS_ENUM(uint8_t, YWMacVoiceState) {
  YWMacVoiceStateIdle = 0,
  YWMacVoiceStateRec = 1,
  YWMacVoiceStateAsr = 2
};

typedef NS_ENUM(uint8_t, YWMacModelState) {
  YWMacModelStateNone = 0,
  YWMacModelStateDownloading = 1,
  YWMacModelStateVerifying = 2,
  YWMacModelStateStandby = 3,
  YWMacModelStateLoaded = 4,
  YWMacModelStateTampered = 5
};

typedef NS_ENUM(uint8_t, YWMacUpdaterState) {
  YWMacUpdaterStateIdle = 0,
  YWMacUpdaterStateChecking = 1,
  YWMacUpdaterStateAvailable = 2,
  YWMacUpdaterStateDownloading = 3,
  YWMacUpdaterStateVerifying = 4,
  YWMacUpdaterStateReadyToApply = 5,
  YWMacUpdaterStateDraining = 6,
  YWMacUpdaterStateError = 7
};

/* 固定 12B 语音自定义热键结构（与 yw_hotkey_st 逐字节同源） */
typedef struct yw_mac_hotkey
{
  uint8_t u8Kind;
  uint8_t u8AllowDoubleTap;
  uint16_t u16HoldMinMs;
  uint16_t u16DoubleTapMs;
  uint16_t u16Keycode;
  uint32_t u32ModMask;
} yw_mac_hotkey_st;

_Static_assert(sizeof(yw_mac_hotkey_st) == 12u, "yw_mac_hotkey_st must be exactly 12 bytes");

yw_mac_hotkey_st yw_mac_hotkey_default(void);
/* YW_TEST_HOOK */
int yw_mac_hotkey_validate(const yw_mac_hotkey_st *_Nullable pstHk);
int yw_mac_hotkey_encode(const yw_mac_hotkey_st *_Nullable pstHk, uint8_t au8Out[_Nullable 12]);
/* YW_TEST_HOOK */
int yw_mac_hotkey_decode(const uint8_t au8In[_Nullable 12], yw_mac_hotkey_st *_Nullable pstOut);
NSString *yw_mac_hotkey_display_name(const yw_mac_hotkey_st *_Nullable pstHk);

/* 默认本机 UDS 路径：~/Library/Application Support/Yiwei/yiwei.sock */
NSString *yw_mac_default_ipc_endpoint(void);
/* 独立小工具守护进程 UDS 路径：~/Library/Application Support/Yiwei/tools.sock */
NSString *yw_mac_tools_ipc_endpoint(void);

/* 单调毫秒时钟（供 Shift 单击与热键按住检测使用） */
uint64_t yw_mac_mono_ms(void);

/* 同包守护进程自动拉起最小防抖间隔（毫秒） */
#define YW_MAC_DAEMON_SPAWN_MIN_INTERVAL_MS 2000u

/* 解析同包 Contents/MacOS/yiwei_d 与 Contents/Resources/rime（bundle==nil 取 mainBundle） */
BOOL yw_mac_resolve_bundled_daemon(NSBundle *_Nullable bundle,
                                   NSString *_Nullable *_Nullable outDaemonPath,
                                   NSString *_Nullable *_Nullable outRimeDir);

/* 非阻塞带防抖拉起同包 yiwei_d --no-p2（永不阻塞 80ms 按键通路；触发返 YES，防抖期内/无路径返 NO）
 */
BOOL yw_mac_try_autolaunch_daemon(NSBundle *_Nullable bundle, uint64_t nowMs);

/* 非阻塞带防抖拉起同包 yiwei_tools_d（独立小工具 App 专用） */
BOOL yw_mac_try_autolaunch_tools_daemon(NSBundle *_Nullable bundle, uint64_t nowMs);

/* 优雅停止本机 yiwei_tools_d（读取 tools.lock PID 发送 SIGTERM，严禁触碰 yiwei_d） */
void yw_mac_terminate_tools_daemon(void);

/* 单测注入与状态复位钩子（仅测试使用，传 nil 恢复真实 posix_spawn） */
typedef BOOL (^YWMacDaemonSpawnHandler)(NSString *daemonPath, NSArray<NSString *> *arguments);
/* YW_TEST_HOOK */
void yw_mac_set_daemon_spawn_handler_for_testing(YWMacDaemonSpawnHandler _Nullable handler);
/* YW_TEST_HOOK */
void yw_mac_reset_daemon_autolaunch_for_testing(void);

/* ==================== 数据传输对象 ==================== */

@interface YWMacCandPage : NSObject
@property(nonatomic, assign) BOOL handled;
@property(nonatomic, assign) BOOL clearCand;
@property(nonatomic, assign) uint32_t pageGen;
@property(nonatomic, assign) uint8_t focusIdx;
@property(nonatomic, copy, nullable) NSString *commitText;
@property(nonatomic, copy, nullable) NSString *preedit;
@property(nonatomic, copy) NSArray<NSString *> *candidates;
@property(nonatomic, copy) NSArray<NSNumber *> *candidateKinds;
@property(nonatomic, assign) int32_t statusCode;
@end

@interface YWMacVoiceEvent : NSObject
@property(nonatomic, assign) uint64_t utterId;
@property(nonatomic, assign) YWMacVoiceState state;
@property(nonatomic, assign) uint8_t audioLevel;
@property(nonatomic, assign) int32_t warnCode;
@property(nonatomic, copy, nullable) NSString *rawText;
@property(nonatomic, copy, nullable) NSString *finalText;
@end

@interface YWMacModelItem : NSObject
@property(nonatomic, copy) NSString *modelId;
@property(nonatomic, assign) YWMacModelState state;
@property(nonatomic, assign) uint64_t doneBytes;
@property(nonatomic, assign) uint64_t totalBytes;
@property(nonatomic, assign) int32_t errCode;
@property(nonatomic, copy, nullable) NSString *errMsg;
@end

@interface YWMacUpdaterInfo : NSObject
@property(nonatomic, assign) YWMacUpdaterState state;
@property(nonatomic, copy, nullable) NSString *remoteVersion;
@property(nonatomic, copy, nullable) NSString *releaseNotes;
@property(nonatomic, assign) uint64_t doneBytes;
@property(nonatomic, assign) uint64_t totalBytes;
@property(nonatomic, assign) uint64_t lastCheckUnix;
@property(nonatomic, assign) int32_t errCode;
@end

@interface YWMacAudioDevice : NSObject
@property(nonatomic, copy) NSString *name;
@property(nonatomic, assign) BOOL isDefault;
@end

@interface YWMacSettingsSnapshot : NSObject
@property(nonatomic, assign) uint64_t stateSeq;
@property(nonatomic, assign) YWMacLang lang;
@property(nonatomic, assign) YWMacDictKind dictKind;
@property(nonatomic, assign) BOOL inMaint;
@property(nonatomic, assign) uint32_t vocabApprox;
@property(nonatomic, assign) uint32_t cfgVer;
@property(nonatomic, assign) YWMacVoiceLang voiceLang;
@property(nonatomic, assign) BOOL voiceEnabled;
@property(nonatomic, assign) BOOL voiceFloatBtn;
@property(nonatomic, copy) NSString *voiceMicDevice;
@property(nonatomic, copy) NSString *asrModel;
@property(nonatomic, assign) yw_mac_hotkey_st voiceHotkey;
@property(nonatomic, assign) uint16_t idleMin;
@property(nonatomic, copy) NSString *modelDir;
@property(nonatomic, assign) YWMacVoiceState voiceState;
@property(nonatomic, assign) YWMacUpdaterState updaterState;
@property(nonatomic, copy, nullable) NSString *updaterVer;
@property(nonatomic, copy) NSArray<YWMacModelItem *> *models;
@end

@class YWMacUdsClient;

@protocol YWMacUdsClientObserver <NSObject>
@optional
- (void)udsClient:(YWMacUdsClient *)client
    didChangeLang:(YWMacLang)lang
         stateSeq:(uint64_t)stateSeq
      showCapsule:(BOOL)showCapsule
        sessionId:(uint64_t)sessionId;

- (void)udsClient:(YWMacUdsClient *)client
    didChangeLang:(YWMacLang)lang
         stateSeq:(uint64_t)stateSeq
      showCapsule:(BOOL)showCapsule
        sessionId:(uint64_t)sessionId
       commitText:(nullable NSString *)commitText
        candClear:(BOOL)candClear;

- (void)udsClient:(YWMacUdsClient *)client didReceiveVoiceEvent:(YWMacVoiceEvent *)event;

- (void)udsClient:(YWMacUdsClient *)client didUpdateModelItem:(YWMacModelItem *)item;

- (void)udsClient:(YWMacUdsClient *)client didUpdateUpdaterInfo:(YWMacUpdaterInfo *)info;

- (void)udsClient:(YWMacUdsClient *)client didChangeConfig:(YWMacSettingsSnapshot *)snapshot;

- (void)udsClient:(YWMacUdsClient *)client
    didChangeHotwordsVer:(uint32_t)ver
             manualCount:(uint32_t)manualCount
               autoCount:(uint32_t)autoCount;

- (void)udsClient:(YWMacUdsClient *)client
    didChangeDictKind:(YWMacDictKind)dictKind
              inMaint:(BOOL)inMaint
          vocabApprox:(uint32_t)vocabApprox;

- (void)udsClient:(YWMacUdsClient *)client didReceiveP2State:(const yw_shell_p2_state_ev_st *)event;

- (void)udsClient:(YWMacUdsClient *)client didReceiveShareEvent:(const yw_shell_share_ev_st *)event;

- (void)udsClient:(YWMacUdsClient *)client
    didReceiveShareXfer:(const yw_shell_share_xfer_ev_st *)event;

- (void)udsClient:(YWMacUdsClient *)client didReceiveCaptureEvent:(const yw_shell_cap_ev_st *)event;
@end

@interface YWMacUdsClient : NSObject

@property(nonatomic, copy, readonly) NSString *endpoint;
@property(nonatomic, assign, readonly) yw_client_role_et clientRole;
@property(nonatomic, assign, readonly) yw_shell_ipc_state_et ipcState;
@property(nonatomic, assign, readonly) BOOL isFailOpen;
@property(nonatomic, assign) BOOL autoLaunchDaemon;
@property(nonatomic, assign) BOOL isToolsDaemon;
@property(nonatomic, strong, nullable) NSBundle *daemonBundle;

+ (instancetype)sharedClient;

- (instancetype)initWithEndpoint:(NSString *)endpoint role:(yw_client_role_et)role;

- (void)addObserver:(id<YWMacUdsClientObserver>)observer;
- (void)removeObserver:(id<YWMacUdsClientObserver>)observer;

/* 开启主 RunLoop DispatchSourceRead 零轮询监听广播（App 进程调用；单测可手动 pumpNotify） */
- (void)startAsyncNotifyMonitor;
- (void)stopAsyncNotifyMonitor;

/* 主动派发待决 NOTIFY 并在空闲态非阻塞读取新广播 */
- (NSInteger)pumpNotify;

/* ---- IME 域 (0x0101..0x0106) ---- */
- (BOOL)syncSnapshotWithSessionId:(uint64_t)sessionId
                        timeoutMs:(uint32_t)timeoutMs
                      outSnapshot:(YWMacSettingsSnapshot *_Nullable *_Nullable)outSnapshot;

- (BOOL)sendKeyEventWithSessionId:(uint64_t)sessionId
                          keycode:(uint32_t)keycode
                             mods:(uint32_t)mods
                             isUp:(BOOL)isUp
                      secureField:(BOOL)secureField
                          outPage:(YWMacCandPage *_Nullable *_Nullable)outPage;

- (BOOL)sendModEventWithSessionId:(uint64_t)sessionId
                           modKey:(YWMacModKey)modKey
                           action:(YWMacModAction)action
                           monoMs:(uint64_t)monoMs
                          outLang:(YWMacLang *_Nullable)outLang
                   outShowCapsule:(BOOL *_Nullable)outShowCapsule
                        outCommit:(NSString *_Nullable *_Nullable)outCommit;

- (BOOL)selectCandidateWithSessionId:(uint64_t)sessionId
                               index:(uint8_t)index
                             pageGen:(uint32_t)pageGen
                             outPage:(YWMacCandPage *_Nullable *_Nullable)outPage;

- (BOOL)sendFocusChangedWithSessionId:(uint64_t)sessionId
                                 gain:(BOOL)gain
                          secureField:(BOOL)secureField
                              outLang:(YWMacLang *_Nullable)outLang;

- (BOOL)setLangWithSessionId:(uint64_t)sessionId
                        lang:(YWMacLang)lang
                 showCapsule:(BOOL)showCapsule
                   outCommit:(NSString *_Nullable *_Nullable)outCommit;

/* ---- Voice 域 (0x0201..0x0204) ---- */
- (BOOL)voiceStartWithSessionId:(uint64_t)sessionId
                    triggerMode:(uint8_t)triggerMode
                    secureField:(BOOL)secureField
                     outUtterId:(uint64_t *_Nullable)outUtterId
                      outStatus:(int32_t *_Nullable)outStatus;

- (BOOL)voiceStartWithSessionId:(uint64_t)sessionId
                    triggerMode:(uint8_t)triggerMode
                    secureField:(BOOL)secureField
                   contextTerms:(nullable NSArray<NSString *> *)contextTerms
                     outUtterId:(uint64_t *_Nullable)outUtterId
                      outStatus:(int32_t *_Nullable)outStatus;

- (BOOL)voiceStopWithSessionId:(uint64_t)sessionId utterId:(uint64_t)utterId;
- (BOOL)voiceStopWithSessionId:(uint64_t)sessionId
                       utterId:(uint64_t)utterId
                 outVoiceState:(YWMacVoiceState *_Nullable)outVoiceState;
- (BOOL)voiceCancelWithSessionId:(uint64_t)sessionId utterId:(uint64_t)utterId;

/* ---- Model 域 (0x0301..0x0305) ---- */
- (BOOL)fetchModelList:(NSArray<YWMacModelItem *> *_Nullable *_Nullable)outModels
           outModelDir:(NSString *_Nullable *_Nullable)outModelDir;
- (BOOL)downloadModel:(NSString *)modelId mirrorIdx:(uint8_t)mirrorIdx;
- (BOOL)cancelModelDownload:(NSString *)modelId;
- (BOOL)deleteModel:(NSString *)modelId;
- (BOOL)verifyModelNow:(NSString *)modelId;

/* ---- Settings & Hotword 域 (0x0401..0x0406) ---- */
- (BOOL)fetchSettingsAll:(YWMacSettingsSnapshot *_Nullable *_Nullable)outSnapshot;
- (BOOL)updateVoiceLang:(YWMacVoiceLang)lang;
- (BOOL)updateVoiceMicDevice:(NSString *)deviceName;
- (BOOL)updateAsrModel:(NSString *)modelToken;
- (BOOL)updateVoiceFloatBtn:(BOOL)enabled;
- (BOOL)fetchAudioDevices:(NSArray<YWMacAudioDevice *> *_Nullable *_Nullable)outDevices;
- (BOOL)updateVoiceEnabled:(BOOL)enabled;
- (BOOL)updateVoiceHotkey:(yw_mac_hotkey_st)hotkey outStatus:(int32_t *_Nullable)outStatus;
- (BOOL)updateIdleMin:(uint16_t)idleMin;
- (BOOL)updateModelDir:(NSString *)modelDir;
- (BOOL)updateDictKind:(YWMacDictKind)dictKind;

- (BOOL)fetchHotwordList:(NSArray<NSString *> *_Nullable *_Nullable)outWords
              outAutoCnt:(uint32_t *_Nullable)outAutoCnt;
- (BOOL)upsertHotword:(NSString *)word outStatus:(int32_t *_Nullable)outStatus;
- (BOOL)deleteHotword:(NSString *)word;

/* ---- Updater 域 (0x0501..0x0505) ---- */
- (BOOL)fetchUpdaterState:(YWMacUpdaterInfo *_Nullable *_Nullable)outInfo;
- (BOOL)checkUpdaterNow;
- (BOOL)downloadUpdate;
- (BOOL)applyUpdate;
- (BOOL)cancelUpdate;

/* ---- P2 统一域（0 手写 TLV，全部转发至 shell/common/yw_shell_p2） ---- */
- (BOOL)p2GetState:(yw_shell_p2_state_st *_Nullable)outState
       outSnapJson:(NSString *_Nullable *_Nullable)outSnapJson;
- (BOOL)p2ShareSetEnabled:(BOOL)enabled outState:(uint8_t *_Nullable)outState;
- (BOOL)p2ShareSetOptKey:(uint8_t)optKey boolVal:(BOOL)val;
- (BOOL)p2ShareSetOptKey:(uint8_t)optKey strVal:(NSString *)val;
- (BOOL)p2ShareJoinIp:(NSString *)ip
                 port:(uint16_t)port
                 code:(NSString *)code
            outStatus:(int32_t *_Nullable)outStatus;
- (BOOL)p2ShareConfirmPeer:(NSString *)peerId allow:(BOOL)allow;
- (BOOL)p2ShareRenewCode:(NSString *_Nullable *_Nullable)outCode;
- (BOOL)p2ShareForgetPeer:(NSString *)peerId;
- (BOOL)p2SharePlacePeer:(NSString *)peerId gx:(int32_t)gx gy:(int32_t)gy;
- (BOOL)p2ShareSendFilesToPeer:(NSString *)peerId
                         paths:(NSArray<NSString *> *)paths
                     outXferId:(uint32_t *_Nullable)outXferId
                     outErrMsg:(NSString *_Nullable *_Nullable)outErrMsg;
- (BOOL)p2ShareCancelXfer:(uint32_t)xferId;
- (BOOL)p2ShareClipPushKind:(uint8_t)kind
                       back:(uint8_t)back
                  fileCount:(uint32_t)fileCount
                       data:(nullable NSData *)data
                 totalBytes:(uint64_t)totalBytes
                  outClipNo:(uint32_t *_Nullable)outClipNo;
- (BOOL)p2CapTriggerMode:(uint8_t)mode outStatus:(int32_t *_Nullable)outStatus;
- (BOOL)p2CapSetOptKey:(uint8_t)optKey boolVal:(BOOL)val;
- (BOOL)p2CapSetOptKey:(uint8_t)optKey strVal:(NSString *)val;
- (BOOL)p2CapAbortOutPinCount:(uint16_t *_Nullable)outPinCount;
- (BOOL)p2SysSetCapsNoDelay:(BOOL)enabled;
- (BOOL)p2SysSetAutostart:(BOOL)enabled;

@end

NS_ASSUME_NONNULL_END

#endif /* YW_MAC_UDS_CLIENT_H */
