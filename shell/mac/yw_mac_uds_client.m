/**
 ******************************************************************************
 * @file    yw_mac_uds_client.m
 * @brief   macOS 非阻塞 UDS 传输适配器 + yw_shell_ipc 状态机 + TLV 编解码 + DispatchSource 广播。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#import "yw_mac_uds_client.h"
#include "yw_shell_p1.h"
#include "yw_shell_uds_posix.h"

#include <stdlib.h>
#include <string.h>

#define YW_MAC_RPC_SMALL_BUF 4096u
#define YW_MAC_RPC_LARGE_BUF 65536u
#define YW_MAC_PANEL_TIMEOUT_MS 500u

/* ==================== POSIX 非阻塞 UDS I/O 适配层（复用 shell/common/yw_shell_uds_posix）
 * ==================== */

@interface YWMacUdsClient ()
- (void)attachMonitorForFd:(int)fd;
- (void)detachMonitor;
- (void)handleNotify:(const dm_plug_notify_st *)note;
@end

static void yw_mac_uds_on_fd(dm_io void *pvUser, dm_in int iFd)
{
  YWMacUdsClient *owner = (__bridge YWMacUdsClient *)pvUser;
  if (owner == nil)
  {
    return;
  }
  if (iFd >= 0)
  {
    [owner attachMonitorForFd:iFd];
  }
  else
  {
    [owner detachMonitor];
  }
}

static void yw_mac_uds_on_connect_fail(dm_io void *pvUser)
{
  YWMacUdsClient *owner = (__bridge YWMacUdsClient *)pvUser;
  if (owner == nil || !owner.autoLaunchDaemon)
  {
    return;
  }
  if (owner.isToolsDaemon)
  {
    (void)yw_mac_try_autolaunch_tools_daemon(owner.daemonBundle, yw_mac_mono_ms());
  }
  else
  {
    (void)yw_mac_try_autolaunch_daemon(owner.daemonBundle, yw_mac_mono_ms());
  }
}

static void yw_mac_on_plug_notify(dm_io void *pvUser, dm_in const dm_plug_notify_st *pstNote)
{
  YWMacUdsClient *client = (__bridge YWMacUdsClient *)pvUser;
  if (client != nil && pstNote != NULL)
  {
    [client handleNotify:pstNote];
  }
}

/* ==================== UTF-8 字符串安全解码辅助（复用 shell/common/yw_shell_p1） ====================
 */

static NSString *yw_cstr_to_nsstring(const char *pcStr)
{
  if (pcStr == NULL || pcStr[0] == '\0')
  {
    return @"";
  }
  NSString *s = [NSString stringWithUTF8String:pcStr];
  return (s != nil) ? s : @"";
}

static YWMacCandPage *yw_parse_cand_page(const uint8_t *buf, size_t len, int32_t status)
{
  YWMacCandPage *page = [[YWMacCandPage alloc] init];
  page.statusCode = status;
  yw_shell_p1_cand_page_st cPage;
  (void)yw_shell_p1_decode_cand_page(buf, len, &cPage);
  page.handled = (cPage.u8Handled != 0u);
  page.clearCand = (cPage.u8ClearCand != 0u);
  page.pageGen = cPage.u32PageGen;
  page.focusIdx = cPage.u8FocusIdx;
  if (cPage.acCommit[0] != '\0')
  {
    page.commitText = yw_cstr_to_nsstring(cPage.acCommit);
  }
  if (cPage.acPreedit[0] != '\0')
  {
    page.preedit = yw_cstr_to_nsstring(cPage.acPreedit);
  }
  NSMutableArray<NSString *> *cands = [NSMutableArray arrayWithCapacity:cPage.u8Count];
  NSMutableArray<NSNumber *> *kinds = [NSMutableArray arrayWithCapacity:cPage.u8Count];
  for (uint8_t i = 0u; i < cPage.u8Count; i++)
  {
    [cands addObject:yw_cstr_to_nsstring(cPage.aacCand[i])];
    [kinds addObject:@(cPage.au8Kind[i])];
  }
  page.candidates = cands;
  page.candidateKinds = kinds;
  return page;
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

static YWMacSettingsSnapshot *yw_parse_settings_snapshot(const uint8_t *buf, size_t len)
{
  YWMacSettingsSnapshot *snap = [[YWMacSettingsSnapshot alloc] init];
  yw_shell_p1_snapshot_st cSnap;
  memset(&cSnap, 0, sizeof(cSnap));
  cSnap.u8Lang = (uint8_t)YWMacLangZH;
  cSnap.u8DictKind = (uint8_t)YWMacDictKindCompact;
  cSnap.u8VoiceLang = (uint8_t)YWMacVoiceLangAuto;
  cSnap.u8VoiceEnabled = 1u;
  cSnap.u16IdleMin = 5u;
  yw_shell_hotkey_init_default(&cSnap.stHotkey);
  (void)yw_shell_p1_decode_snapshot(buf, len, &cSnap);

  snap.stateSeq = cSnap.u64StateSeq;
  snap.lang = (YWMacLang)cSnap.u8Lang;
  snap.dictKind = (YWMacDictKind)cSnap.u8DictKind;
  snap.inMaint = (cSnap.u8InMaint != 0u);
  snap.vocabApprox = cSnap.u32VocabApprox;
  snap.cfgVer = cSnap.u32CfgVer;
  snap.voiceLang = (YWMacVoiceLang)cSnap.u8VoiceLang;
  snap.voiceEnabled = (cSnap.u8VoiceEnabled != 0u);
  snap.voiceFloatBtn = (cSnap.u8VoiceFloatBtn != 0u);
  snap.voiceMicDevice = (cSnap.acVoiceMicDev[0] != '\0')
                            ? ([NSString stringWithUTF8String:cSnap.acVoiceMicDev] ?: @"")
                            : @"";
  snap.asrModel = yw_cstr_to_nsstring(cSnap.acAsrModel);
  snap.voiceHotkey = yw_shell_to_mac_hk(&cSnap.stHotkey);
  snap.idleMin = cSnap.u16IdleMin;
  if (cSnap.acModelDir[0] != '\0')
  {
    snap.modelDir = yw_cstr_to_nsstring(cSnap.acModelDir);
  }
  snap.voiceState = (YWMacVoiceState)cSnap.u8VoiceState;
  snap.updaterState = (YWMacUpdaterState)cSnap.u8UpdState;
  if (cSnap.acUpdVer[0] != '\0')
  {
    snap.updaterVer = yw_cstr_to_nsstring(cSnap.acUpdVer);
  }
  NSMutableArray<YWMacModelItem *> *models = [NSMutableArray arrayWithCapacity:cSnap.u32ModelCount];
  for (uint32_t i = 0u; i < cSnap.u32ModelCount; i++)
  {
    YWMacModelItem *item = [[YWMacModelItem alloc] init];
    item.modelId = yw_cstr_to_nsstring(cSnap.astModels[i].acModelID);
    item.state = (YWMacModelState)cSnap.astModels[i].u8State;
    item.doneBytes = cSnap.astModels[i].u64DoneBytes;
    item.totalBytes = cSnap.astModels[i].u64TotalBytes;
    [models addObject:item];
  }
  snap.models = models;
  return snap;
}

/* ==================== YWMacUdsClient 实现 ==================== */

@implementation YWMacUdsClient
{
  yw_shell_uds_posix_st _stUds;
  yw_shell_ipc_t *_pstIpc;
  NSHashTable<id<YWMacUdsClientObserver>> *_observers;
  BOOL _monitorEnabled;
  dispatch_source_t _readSource;
}

+ (instancetype)sharedClient
{
  static YWMacUdsClient *s_shared = nil;
  static dispatch_once_t s_once;
  dispatch_once(&s_once, ^{
    s_shared = [[YWMacUdsClient alloc] initWithEndpoint:yw_mac_default_ipc_endpoint()
                                                   role:YW_CLIENT_ROLE_TRAY_PANEL];
  });
  return s_shared;
}

- (instancetype)initWithEndpoint:(NSString *)endpoint role:(yw_client_role_et)role
{
  self = [super init];
  if (self != nil)
  {
    _endpoint = [endpoint copy];
    _clientRole = role;
    _autoLaunchDaemon = [endpoint isEqualToString:yw_mac_default_ipc_endpoint()];
    _observers = [NSHashTable weakObjectsHashTable];
    yw_shell_uds_posix_init(&_stUds, (__bridge void *)self);
    _stUds.pfOnFdChanged = yw_mac_uds_on_fd;
    _stUds.pfOnConnectFail = yw_mac_uds_on_connect_fail;

    yw_shell_io_ops_st stOps;
    yw_shell_uds_posix_fill_ops(&_stUds, &stOps);

    yw_shell_ipc_opt_st stOpt;
    memset(&stOpt, 0, sizeof(stOpt));
    stOpt.pcEndpoint = _endpoint.UTF8String;
    stOpt.u8ClientOs = YW_CLIENT_OS_MACOS;
    stOpt.u8ClientRole = (uint8_t)role;
    stOpt.pstIo = &stOps;
    stOpt.pfOnNotify = yw_mac_on_plug_notify;
    stOpt.pvNotifyUser = (__bridge void *)self;

    _pstIpc = yw_shell_ipc_create(&stOpt);
  }
  return self;
}

- (void)dealloc
{
  [self stopAsyncNotifyMonitor];
  _stUds.pvUser = NULL;
  _stUds.pfOnFdChanged = NULL;
  _stUds.pfOnConnectFail = NULL;
  if (_pstIpc != NULL)
  {
    yw_shell_ipc_destroy(_pstIpc);
    _pstIpc = NULL;
  }
}

- (yw_shell_ipc_state_et)ipcState
{
  return yw_shell_ipc_state_get(_pstIpc);
}

- (BOOL)isFailOpen
{
  yw_shell_ipc_state_et st = self.ipcState;
  return (st == YW_IPC_ST_FAIL_OPEN || st == YW_IPC_ST_DISCONNECTED);
}

- (void)addObserver:(id<YWMacUdsClientObserver>)observer
{
  if (observer != nil)
  {
    [_observers addObject:observer];
  }
}

- (void)removeObserver:(id<YWMacUdsClientObserver>)observer
{
  if (observer != nil)
  {
    [_observers removeObject:observer];
  }
}

- (void)attachMonitorForFd:(int)fd
{
  if (!_monitorEnabled || fd < 0)
  {
    return;
  }
  [self detachMonitor];
  /* 使用 dup(fd) 交由 DispatchSourceRead 独占生命周期，避免 pfClose 立即 close(fd) 与异步 cancel
   * 竞态 */
  int dupFd = dup(fd);
  if (dupFd < 0)
  {
    return;
  }
  dispatch_source_t src = dispatch_source_create(DISPATCH_SOURCE_TYPE_READ, (uintptr_t)dupFd, 0,
                                                 dispatch_get_main_queue());
  if (src == nil)
  {
    (void)close(dupFd);
    return;
  }
  __weak YWMacUdsClient *weakSelf = self;
  dispatch_source_set_event_handler(src, ^{
    YWMacUdsClient *strongSelf = weakSelf;
    if (strongSelf != nil)
    {
      [strongSelf pumpNotify];
    }
  });
  dispatch_source_set_cancel_handler(src, ^{
    (void)close(dupFd);
  });
  _readSource = src;
  dispatch_resume(src);
}

- (void)detachMonitor
{
  if (_readSource != nil)
  {
    dispatch_source_cancel(_readSource);
    _readSource = nil;
  }
}

- (void)startAsyncNotifyMonitor
{
  _monitorEnabled = YES;
  if (_stUds.iFd >= 0 && _readSource == nil)
  {
    [self attachMonitorForFd:_stUds.iFd];
  }
}

- (void)stopAsyncNotifyMonitor
{
  _monitorEnabled = NO;
  [self detachMonitor];
}

- (NSInteger)pumpNotify
{
  if (_pstIpc == NULL)
  {
    return 0;
  }
  return (NSInteger)yw_shell_ipc_pump_notify(_pstIpc);
}

- (void)dispatchP1Notify:(const dm_plug_notify_st *)note
             toObservers:(NSArray<id<YWMacUdsClientObserver>> *)obsList
{
  switch (note->u16TopicID)
  {
  case YW_TOPIC_IME_LANG_CHANGED:
  {
    yw_shell_p1_lang_ev_st ev;
    yw_shell_p1_mod_resp_st modEv;
    (void)yw_shell_p1_decode_lang_ev(note->pu8Data, note->uLen, &ev);
    (void)yw_shell_p1_decode_mod_resp(note->pu8Data, note->uLen, &modEv);
    NSString *commitText =
        (modEv.acCommit[0] != '\0') ? yw_cstr_to_nsstring(modEv.acCommit) : nil;
    BOOL candClear = (modEv.u8CandClear != 0u);
    SEL fullSel = @selector(udsClient:didChangeLang:stateSeq:showCapsule:sessionId:commitText:candClear:);
    SEL baseSel = @selector(udsClient:didChangeLang:stateSeq:showCapsule:sessionId:);
    for (id<YWMacUdsClientObserver> obs in obsList)
    {
      if ([obs respondsToSelector:fullSel])
      {
        [obs udsClient:self
            didChangeLang:(YWMacLang)ev.u8Lang
                 stateSeq:ev.u64StateSeq
              showCapsule:(ev.u8ShowCapsule != 0u)
                sessionId:ev.u64SessionID
               commitText:commitText
                candClear:candClear];
      }
      else if ([obs respondsToSelector:baseSel])
      {
        [obs udsClient:self
            didChangeLang:(YWMacLang)ev.u8Lang
                 stateSeq:ev.u64StateSeq
              showCapsule:(ev.u8ShowCapsule != 0u)
                sessionId:ev.u64SessionID];
      }
    }
    break;
  }

  case YW_TOPIC_VOICE_STATE:
  {
    yw_shell_p1_voice_ev_st cEv;
    (void)yw_shell_p1_decode_voice_ev(note->pu8Data, note->uLen, &cEv);
    YWMacVoiceEvent *ev = [[YWMacVoiceEvent alloc] init];
    ev.utterId = cEv.u64UtterID;
    ev.state = (YWMacVoiceState)cEv.u8State;
    ev.audioLevel = cEv.u8AudioLevel;
    ev.warnCode = cEv.i32WarnCode;
    if (cEv.acRawText[0] != '\0')
    {
      ev.rawText = yw_cstr_to_nsstring(cEv.acRawText);
    }
    if (cEv.acFinalText[0] != '\0')
    {
      ev.finalText = yw_cstr_to_nsstring(cEv.acFinalText);
    }
    for (id<YWMacUdsClientObserver> obs in obsList)
    {
      if ([obs respondsToSelector:@selector(udsClient:didReceiveVoiceEvent:)])
      {
        [obs udsClient:self didReceiveVoiceEvent:ev];
      }
    }
    break;
  }

  case YW_TOPIC_MODEL_PROGRESS:
  case YW_TOPIC_MODEL_STATE:
  {
    yw_shell_p1_model_item_st cItem;
    (void)yw_shell_p1_decode_model_ev(note->pu8Data, note->uLen, &cItem);
    YWMacModelItem *item = [[YWMacModelItem alloc] init];
    item.modelId = yw_cstr_to_nsstring(cItem.acModelID);
    item.state = (YWMacModelState)cItem.u8State;
    item.doneBytes = cItem.u64DoneBytes;
    item.totalBytes = cItem.u64TotalBytes;
    item.errCode = cItem.i32ErrCode;
    if (cItem.acErrMsg[0] != '\0')
    {
      item.errMsg = yw_cstr_to_nsstring(cItem.acErrMsg);
    }
    for (id<YWMacUdsClientObserver> obs in obsList)
    {
      if ([obs respondsToSelector:@selector(udsClient:didUpdateModelItem:)])
      {
        [obs udsClient:self didUpdateModelItem:item];
      }
    }
    break;
  }

  case YW_TOPIC_UPDATER_STATE:
  {
    yw_shell_p1_updater_info_st cInfo;
    (void)yw_shell_p1_decode_updater_info(note->pu8Data, note->uLen, &cInfo);
    YWMacUpdaterInfo *info = [[YWMacUpdaterInfo alloc] init];
    info.state = (YWMacUpdaterState)cInfo.u8State;
    if (cInfo.acRemoteVer[0] != '\0')
    {
      info.remoteVersion = yw_cstr_to_nsstring(cInfo.acRemoteVer);
    }
    if (cInfo.acNotes[0] != '\0')
    {
      info.releaseNotes = yw_cstr_to_nsstring(cInfo.acNotes);
    }
    info.doneBytes = cInfo.u64DoneBytes;
    info.totalBytes = cInfo.u64TotalBytes;
    info.errCode = cInfo.i32ErrCode;
    for (id<YWMacUdsClientObserver> obs in obsList)
    {
      if ([obs respondsToSelector:@selector(udsClient:didUpdateUpdaterInfo:)])
      {
        [obs udsClient:self didUpdateUpdaterInfo:info];
      }
    }
    break;
  }

  case YW_TOPIC_CONFIG_CHANGED:
  {
    YWMacSettingsSnapshot *snap = yw_parse_settings_snapshot(note->pu8Data, note->uLen);
    for (id<YWMacUdsClientObserver> obs in obsList)
    {
      if ([obs respondsToSelector:@selector(udsClient:didChangeConfig:)])
      {
        [obs udsClient:self didChangeConfig:snap];
      }
    }
    break;
  }

  case YW_TOPIC_HOTWORD_CHANGED:
  {
    yw_shell_p1_hotword_ev_st ev;
    (void)yw_shell_p1_decode_hotword_ev(note->pu8Data, note->uLen, &ev);
    for (id<YWMacUdsClientObserver> obs in obsList)
    {
      if ([obs respondsToSelector:@selector(udsClient:didChangeHotwordsVer:manualCount:autoCount:)])
      {
        [obs udsClient:self
            didChangeHotwordsVer:ev.u32Ver
                     manualCount:ev.u32ManualCnt
                       autoCount:ev.u32AutoCnt];
      }
    }
    break;
  }

  case YW_TOPIC_DICT_MODE_CHANGED:
  {
    yw_shell_p1_dict_ev_st ev;
    (void)yw_shell_p1_decode_dict_ev(note->pu8Data, note->uLen, &ev);
    for (id<YWMacUdsClientObserver> obs in obsList)
    {
      if ([obs respondsToSelector:@selector(udsClient:didChangeDictKind:inMaint:vocabApprox:)])
      {
        [obs udsClient:self
            didChangeDictKind:(YWMacDictKind)ev.u8DictKind
                      inMaint:(ev.u8InMaint != 0u)
                  vocabApprox:ev.u32VocabApprox];
      }
    }
    break;
  }

  default:
    break;
  }
}

- (void)dispatchP2Notify:(const dm_plug_notify_st *)note
             toObservers:(NSArray<id<YWMacUdsClientObserver>> *)obsList
{
  switch (note->u16TopicID)
  {
  case YW_TOPIC_P2_STATE:
  {
    yw_shell_p2_state_ev_st ev;
    if (yw_shell_p2_decode_state_ev(note->pu8Data, note->uLen, &ev) == DM_PLUG_OK)
    {
      for (id<YWMacUdsClientObserver> obs in obsList)
      {
        if ([obs respondsToSelector:@selector(udsClient:didReceiveP2State:)])
        {
          [obs udsClient:self didReceiveP2State:&ev];
        }
      }
    }
    break;
  }

  case YW_TOPIC_SHARE_EVENT:
  {
    yw_shell_share_ev_st ev;
    if (yw_shell_p2_decode_share_ev(note->pu8Data, note->uLen, &ev) == DM_PLUG_OK)
    {
      for (id<YWMacUdsClientObserver> obs in obsList)
      {
        if ([obs respondsToSelector:@selector(udsClient:didReceiveShareEvent:)])
        {
          [obs udsClient:self didReceiveShareEvent:&ev];
        }
      }
    }
    break;
  }

  case YW_TOPIC_SHARE_XFER:
  {
    yw_shell_share_xfer_ev_st ev;
    if (yw_shell_p2_decode_share_xfer(note->pu8Data, note->uLen, &ev) == DM_PLUG_OK)
    {
      for (id<YWMacUdsClientObserver> obs in obsList)
      {
        if ([obs respondsToSelector:@selector(udsClient:didReceiveShareXfer:)])
        {
          [obs udsClient:self didReceiveShareXfer:&ev];
        }
      }
    }
    break;
  }

  case YW_TOPIC_CAPTURE_EVENT:
  {
    yw_shell_cap_ev_st ev;
    if (yw_shell_p2_decode_cap_ev(note->pu8Data, note->uLen, &ev) == DM_PLUG_OK)
    {
      for (id<YWMacUdsClientObserver> obs in obsList)
      {
        if ([obs respondsToSelector:@selector(udsClient:didReceiveCaptureEvent:)])
        {
          [obs udsClient:self didReceiveCaptureEvent:&ev];
        }
      }
    }
    break;
  }

  default:
    break;
  }
}

- (void)handleNotify:(const dm_plug_notify_st *)note
{
  NSArray<id<YWMacUdsClientObserver>> *obsList = _observers.allObjects;
  if (obsList.count == 0)
  {
    return;
  }
  switch (note->u16TopicID)
  {
  case YW_TOPIC_P2_STATE:
  case YW_TOPIC_SHARE_EVENT:
  case YW_TOPIC_SHARE_XFER:
  case YW_TOPIC_CAPTURE_EVENT:
    [self dispatchP2Notify:note toObservers:obsList];
    break;
  default:
    [self dispatchP1Notify:note toObservers:obsList];
    break;
  }
}

/* ==================== 内部统一 RPC 封装 ==================== */

- (int)callOp:(uint16_t)opId
         subOp:(uint16_t)subOp
           req:(const uint8_t *)req
        reqLen:(size_t)reqLen
       respBuf:(uint8_t *)respBuf
       respCap:(size_t)respCap
    outRespLen:(size_t *)outRespLen
     outStatus:(int32_t *)outStatus
     timeoutMs:(uint32_t)timeoutMs
{
  if (_pstIpc == NULL)
  {
    return DM_PLUG_ERR_NOT_CON;
  }
  yw_shell_rpc_io_st stRpc;
  memset(&stRpc, 0, sizeof(stRpc));
  stRpc.u16OpID = opId;
  stRpc.u16SubOp = subOp;
  stRpc.pu8Req = req;
  stRpc.uReqLen = reqLen;
  stRpc.pu8RespBuf = respBuf;
  stRpc.uRespCap = respCap;
  stRpc.u32TimeoutMs = timeoutMs;

  int rc = yw_shell_ipc_call(_pstIpc, &stRpc);
  if (outRespLen != NULL)
  {
    *outRespLen = stRpc.uRespLen;
  }
  if (outStatus != NULL)
  {
    *outStatus = stRpc.i32RespStatus;
  }
  /* 同步调用完全返回后再异步排空期间暂存的 NOTIFY，严禁重入调用栈 */
  if (rc == DM_PLUG_OK && _monitorEnabled)
  {
    __weak YWMacUdsClient *weakSelf = self;
    dispatch_async(dispatch_get_main_queue(), ^{
      YWMacUdsClient *strongSelf = weakSelf;
      if (strongSelf != nil)
      {
        [strongSelf pumpNotify];
      }
    });
  }
  return rc;
}

/* ==================== IME 域 ==================== */

- (BOOL)syncSnapshotWithSessionId:(uint64_t)sessionId
                        timeoutMs:(uint32_t)timeoutMs
                      outSnapshot:(YWMacSettingsSnapshot *_Nullable *_Nullable)outSnapshot
{
  uint8_t req[64];
  uint8_t resp[YW_MAC_RPC_SMALL_BUF];
  size_t reqLen = yw_shell_p1_enc_sync_snapshot(req, sizeof(req), YW_CLIENT_OS_MACOS,
                                                (uint8_t)_clientRole, sessionId);
  size_t respLen = 0u;
  int32_t status = 0;

  int rc = [self callOp:YW_OP_IME_SYNC_SNAPSHOT
                  subOp:0u
                    req:req
                 reqLen:reqLen
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:&respLen
              outStatus:&status
              timeoutMs:timeoutMs];
  if (rc != DM_PLUG_OK || status != 0)
  {
    return NO;
  }
  if (outSnapshot != NULL)
  {
    *outSnapshot = yw_parse_settings_snapshot(resp, respLen);
  }
  return YES;
}

- (BOOL)sendKeyEventWithSessionId:(uint64_t)sessionId
                          keycode:(uint32_t)keycode
                             mods:(uint32_t)mods
                             isUp:(BOOL)isUp
                      secureField:(BOOL)secureField
                          outPage:(YWMacCandPage *_Nullable *_Nullable)outPage
{
  uint8_t req[128];
  uint8_t resp[YW_MAC_RPC_SMALL_BUF];
  size_t reqLen = yw_shell_p1_enc_key_event(req, sizeof(req), sessionId, keycode, mods,
                                            isUp ? 1u : 0u, secureField ? 1u : 0u);
  size_t respLen = 0u;
  int32_t status = 0;

  /* 默认 0u 严格采用 80ms 写+读共享超时 Fail-Open */
  int rc = [self callOp:YW_OP_IME_KEY_EVENT
                  subOp:0u
                    req:req
                 reqLen:reqLen
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:&respLen
              outStatus:&status
              timeoutMs:0u];
  if (rc != DM_PLUG_OK)
  {
    return NO;
  }
  if (outPage != NULL)
  {
    *outPage = yw_parse_cand_page(resp, respLen, status);
  }
  return (status == YW_ERR_OK || status == YW_ERR_PINYIN_LIMIT);
}

- (BOOL)sendModEventWithSessionId:(uint64_t)sessionId
                           modKey:(YWMacModKey)modKey
                           action:(YWMacModAction)action
                           monoMs:(uint64_t)monoMs
                          outLang:(YWMacLang *_Nullable)outLang
                   outShowCapsule:(BOOL *_Nullable)outShowCapsule
                        outCommit:(NSString *_Nullable *_Nullable)outCommit
{
  uint8_t req[128];
  uint8_t resp[1024];
  size_t reqLen = yw_shell_p1_enc_mod_event(req, sizeof(req), sessionId, (uint8_t)modKey,
                                            (uint8_t)action, monoMs);
  size_t respLen = 0u;
  int32_t status = 0;

  int rc = [self callOp:YW_OP_IME_MOD_EVENT
                  subOp:0u
                    req:req
                 reqLen:reqLen
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:&respLen
              outStatus:&status
              timeoutMs:0u];
  if (rc != DM_PLUG_OK || status != 0)
  {
    return NO;
  }
  yw_shell_p1_mod_resp_st cResp;
  if (0 == yw_shell_p1_decode_mod_resp(resp, respLen, &cResp))
  {
    if (outLang != NULL)
    {
      *outLang = (YWMacLang)cResp.u8Lang;
    }
    if (outShowCapsule != NULL)
    {
      *outShowCapsule = (cResp.u8ShowCapsule != 0u);
    }
    if (outCommit != NULL && cResp.acCommit[0] != '\0')
    {
      *outCommit = yw_cstr_to_nsstring(cResp.acCommit);
    }
  }
  return YES;
}

- (BOOL)selectCandidateWithSessionId:(uint64_t)sessionId
                               index:(uint8_t)index
                             pageGen:(uint32_t)pageGen
                             outPage:(YWMacCandPage *_Nullable *_Nullable)outPage
{
  uint8_t req[64];
  uint8_t resp[YW_MAC_RPC_SMALL_BUF];
  size_t reqLen = yw_shell_p1_enc_select_cand(req, sizeof(req), sessionId, index, pageGen);
  size_t respLen = 0u;
  int32_t status = 0;

  int rc = [self callOp:YW_OP_IME_SELECT_CAND
                  subOp:0u
                    req:req
                 reqLen:reqLen
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:&respLen
              outStatus:&status
              timeoutMs:0u];
  if (rc != DM_PLUG_OK || status != 0)
  {
    return NO;
  }
  if (outPage != NULL)
  {
    *outPage = yw_parse_cand_page(resp, respLen, status);
  }
  return YES;
}

- (BOOL)sendFocusChangedWithSessionId:(uint64_t)sessionId
                                 gain:(BOOL)gain
                          secureField:(BOOL)secureField
                              outLang:(YWMacLang *_Nullable)outLang
{
  uint8_t req[64];
  uint8_t resp[256];
  size_t reqLen = yw_shell_p1_enc_focus_changed(req, sizeof(req), sessionId, gain ? 1u : 0u,
                                                secureField ? 1u : 0u);
  size_t respLen = 0u;
  int32_t status = 0;

  int rc = [self callOp:YW_OP_IME_FOCUS_CHANGED
                  subOp:0u
                    req:req
                 reqLen:reqLen
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:&respLen
              outStatus:&status
              timeoutMs:0u];
  if (rc != DM_PLUG_OK || status != 0)
  {
    return NO;
  }
  if (outLang != NULL)
  {
    uint8_t u8v = 0u;
    if (1 == yw_shell_p1_find_u8(resp, respLen, YW_T_LANG, &u8v))
    {
      *outLang = (YWMacLang)u8v;
    }
  }
  return YES;
}

- (BOOL)setLangWithSessionId:(uint64_t)sessionId
                        lang:(YWMacLang)lang
                 showCapsule:(BOOL)showCapsule
                   outCommit:(NSString *_Nullable *_Nullable)outCommit
{
  uint8_t req[64];
  uint8_t resp[1024];
  size_t reqLen =
      yw_shell_p1_enc_set_lang(req, sizeof(req), sessionId, (uint8_t)lang, showCapsule ? 1u : 0u);
  size_t respLen = 0u;
  int32_t status = 0;

  int rc = [self callOp:YW_OP_IME_SET_LANG
                  subOp:0u
                    req:req
                 reqLen:reqLen
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:&respLen
              outStatus:&status
              timeoutMs:0u];
  if (rc != DM_PLUG_OK || status != 0)
  {
    return NO;
  }
  if (outCommit != NULL)
  {
    char acCommit[1024];
    if (1 == yw_shell_p1_find_utf8(resp, respLen, YW_T_COMMIT_TEXT, acCommit, sizeof(acCommit)))
    {
      *outCommit = yw_cstr_to_nsstring(acCommit);
    }
  }
  return YES;
}

/* ==================== Voice 域 ==================== */

- (BOOL)voiceStartWithSessionId:(uint64_t)sessionId
                    triggerMode:(uint8_t)triggerMode
                    secureField:(BOOL)secureField
                     outUtterId:(uint64_t *_Nullable)outUtterId
                      outStatus:(int32_t *_Nullable)outStatus
{
  return [self voiceStartWithSessionId:sessionId
                           triggerMode:triggerMode
                           secureField:secureField
                          contextTerms:nil
                            outUtterId:outUtterId
                             outStatus:outStatus];
}

- (BOOL)voiceStartWithSessionId:(uint64_t)sessionId
                    triggerMode:(uint8_t)triggerMode
                    secureField:(BOOL)secureField
                   contextTerms:(nullable NSArray<NSString *> *)contextTerms
                     outUtterId:(uint64_t *_Nullable)outUtterId
                      outStatus:(int32_t *_Nullable)outStatus
{
  uint8_t req[512];
  uint8_t resp[256];
  const char *apcTerms[8];
  size_t termCnt = 0u;
  size_t respLen = 0u;
  int32_t status = 0;

  for (NSString *term in contextTerms)
  {
    if (termCnt >= 8u)
    {
      break;
    }
    const char *utf8 = term.UTF8String;
    if (utf8 != NULL && utf8[0] != '\0')
    {
      apcTerms[termCnt++] = utf8;
    }
  }
  size_t reqLen = yw_shell_p1_enc_voice_start_ctx(
      req, sizeof(req), sessionId, triggerMode, secureField ? 1u : 0u,
      (termCnt > 0u) ? apcTerms : NULL, termCnt);

  int rc = [self callOp:YW_OP_VOICE_START
                  subOp:0u
                    req:req
                 reqLen:reqLen
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:&respLen
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  if (outStatus != NULL)
  {
    *outStatus = status;
  }
  if (rc != DM_PLUG_OK || status != 0)
  {
    return NO;
  }
  if (outUtterId != NULL)
  {
    uint64_t u64v = 0u;
    if (1 == yw_shell_p1_find_u64(resp, respLen, YW_T_UTTER_ID, &u64v))
    {
      *outUtterId = u64v;
    }
  }
  return YES;
}

- (BOOL)voiceStopWithSessionId:(uint64_t)sessionId
                       utterId:(uint64_t)utterId
                 outVoiceState:(YWMacVoiceState *_Nullable)outVoiceState
{
  uint8_t req[64];
  uint8_t resp[128];
  size_t reqLen = yw_shell_p1_enc_voice_utter(req, sizeof(req), sessionId, utterId);
  size_t respLen = 0u;
  int32_t status = 0;

  int rc = [self callOp:YW_OP_VOICE_STOP
                  subOp:0u
                    req:req
                 reqLen:reqLen
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:&respLen
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  if (rc != DM_PLUG_OK || status != 0)
  {
    if (outVoiceState != NULL)
    {
      *outVoiceState = YWMacVoiceStateIdle;
    }
    return NO;
  }
  if (outVoiceState != NULL)
  {
    uint8_t u8State = (uint8_t)YWMacVoiceStateAsr;
    if (respLen > 0u && 1 == yw_shell_p1_find_u8(resp, respLen, YW_T_VOICE_STATE, &u8State))
    {
      *outVoiceState = (YWMacVoiceState)u8State;
    }
    else
    {
      *outVoiceState = YWMacVoiceStateAsr;
    }
  }
  return YES;
}

- (BOOL)voiceStopWithSessionId:(uint64_t)sessionId utterId:(uint64_t)utterId
{
  return [self voiceStopWithSessionId:sessionId utterId:utterId outVoiceState:NULL];
}

- (BOOL)voiceCancelWithSessionId:(uint64_t)sessionId utterId:(uint64_t)utterId
{
  uint8_t req[64];
  uint8_t resp[128];
  size_t reqLen = yw_shell_p1_enc_voice_utter(req, sizeof(req), sessionId, utterId);
  int32_t status = 0;

  int rc = [self callOp:YW_OP_VOICE_CANCEL
                  subOp:0u
                    req:req
                 reqLen:reqLen
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:NULL
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  return (rc == DM_PLUG_OK && status == 0);
}

/* ==================== Model 域 ==================== */

- (BOOL)fetchModelList:(NSArray<YWMacModelItem *> *_Nullable *_Nullable)outModels
           outModelDir:(NSString *_Nullable *_Nullable)outModelDir
{
  uint8_t resp[YW_MAC_RPC_SMALL_BUF];
  size_t respLen = 0u;
  int32_t status = 0;

  int rc = [self callOp:YW_OP_MODEL_LIST
                  subOp:0u
                    req:NULL
                 reqLen:0u
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:&respLen
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  if (rc != DM_PLUG_OK || status != 0)
  {
    return NO;
  }
  YWMacSettingsSnapshot *snap = yw_parse_settings_snapshot(resp, respLen);
  if (outModels != NULL)
  {
    *outModels = snap.models;
  }
  if (outModelDir != NULL)
  {
    *outModelDir = snap.modelDir;
  }
  return YES;
}

- (BOOL)downloadModel:(NSString *)modelId mirrorIdx:(uint8_t)mirrorIdx
{
  uint8_t req[128];
  uint8_t resp[128];
  size_t reqLen = yw_shell_p1_enc_model_id(req, sizeof(req), modelId.UTF8String, 1, mirrorIdx);
  int32_t status = 0;

  int rc = [self callOp:YW_OP_MODEL_DOWNLOAD
                  subOp:0u
                    req:req
                 reqLen:reqLen
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:NULL
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)cancelModelDownload:(NSString *)modelId
{
  uint8_t req[128];
  uint8_t resp[128];
  size_t reqLen = yw_shell_p1_enc_model_id(req, sizeof(req), modelId.UTF8String, 0, 0u);
  int32_t status = 0;

  int rc = [self callOp:YW_OP_MODEL_CANCEL
                  subOp:0u
                    req:req
                 reqLen:reqLen
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:NULL
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)deleteModel:(NSString *)modelId
{
  uint8_t req[128];
  uint8_t resp[128];
  size_t reqLen = yw_shell_p1_enc_model_id(req, sizeof(req), modelId.UTF8String, 0, 0u);
  int32_t status = 0;

  int rc = [self callOp:YW_OP_MODEL_DELETE
                  subOp:0u
                    req:req
                 reqLen:reqLen
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:NULL
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)verifyModelNow:(NSString *)modelId
{
  uint8_t req[128];
  uint8_t resp[128];
  size_t reqLen = yw_shell_p1_enc_model_id(req, sizeof(req), modelId.UTF8String, 0, 0u);
  int32_t status = 0;

  int rc = [self callOp:YW_OP_MODEL_VERIFY_NOW
                  subOp:0u
                    req:req
                 reqLen:reqLen
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:NULL
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  return (rc == DM_PLUG_OK && status == 0);
}

/* ==================== Settings & Hotword 域 ==================== */

- (BOOL)fetchSettingsAll:(YWMacSettingsSnapshot *_Nullable *_Nullable)outSnapshot
{
  uint8_t resp[YW_MAC_RPC_SMALL_BUF];
  size_t respLen = 0u;
  int32_t status = 0;

  int rc = [self callOp:YW_OP_SETTINGS_GET_ALL
                  subOp:0u
                    req:NULL
                 reqLen:0u
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:&respLen
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  if (rc != DM_PLUG_OK || status != 0)
  {
    return NO;
  }
  if (outSnapshot != NULL)
  {
    *outSnapshot = yw_parse_settings_snapshot(resp, respLen);
  }
  return YES;
}

- (BOOL)updateVoiceLang:(YWMacVoiceLang)lang
{
  uint8_t req[32];
  uint8_t resp[64];
  size_t reqLen = yw_shell_p1_enc_tlv_u8(req, sizeof(req), YW_T_VOICE_LANG, (uint8_t)lang);
  int32_t status = 0;

  int rc = [self callOp:YW_OP_SETTINGS_UPDATE
                  subOp:YW_SUBOP_SETTINGS_VOICE_LANG
                    req:req
                 reqLen:reqLen
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:NULL
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)updateVoiceMicDevice:(NSString *)deviceName
{
  uint8_t req[256];
  uint8_t resp[64];
  size_t reqLen = yw_shell_p1_enc_tlv_str(req, sizeof(req), YW_T_VOICE_MIC_DEV,
                                          (deviceName != nil) ? deviceName.UTF8String : "");
  int32_t status = 0;

  int rc = [self callOp:YW_OP_SETTINGS_UPDATE
                  subOp:YW_SUBOP_SETTINGS_VOICE_MIC
                    req:req
                 reqLen:reqLen
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:NULL
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)updateAsrModel:(NSString *)modelToken
{
  uint8_t req[128], resp[64];
  size_t reqLen = yw_shell_p1_enc_tlv_str(req, sizeof(req), YW_T_ASR_MODEL,
                                          (modelToken != nil) ? modelToken.UTF8String : "");
  int32_t status = 0;
  int rc = [self callOp:YW_OP_SETTINGS_UPDATE subOp:YW_SUBOP_SETTINGS_ASR_MODEL req:req reqLen:reqLen
                respBuf:resp respCap:sizeof(resp) outRespLen:NULL outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)updateVoiceFloatBtn:(BOOL)enabled
{
  uint8_t req[32];
  uint8_t resp[64];
  size_t reqLen = yw_shell_p1_enc_tlv_u8(req, sizeof(req), YW_T_VOICE_FLOAT_BTN, enabled ? 1u : 0u);
  int32_t status = 0;

  int rc = [self callOp:YW_OP_SETTINGS_UPDATE
                  subOp:YW_SUBOP_SETTINGS_VOICE_FLOAT_BTN
                    req:req
                 reqLen:reqLen
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:NULL
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)fetchAudioDevices:(NSArray<YWMacAudioDevice *> *_Nullable *_Nullable)outDevices
{
  uint8_t resp[8192];
  size_t respLen = 0u;
  int32_t status = 0;

  int rc = [self callOp:YW_OP_AUDIO_LIST_DEVICES
                  subOp:0u
                    req:NULL
                 reqLen:0u
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:&respLen
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  if (rc != DM_PLUG_OK || status != 0)
  {
    return NO;
  }
  yw_shell_p1_audio_dev_list_st cList;
  if (0 != yw_shell_p1_decode_audio_devs(resp, respLen, &cList))
  {
    return NO;
  }
  NSMutableArray<YWMacAudioDevice *> *arr =
      [NSMutableArray arrayWithCapacity:(NSUInteger)cList.u32Count];
  for (uint32_t i = 0u; i < cList.u32Count; i++)
  {
    NSString *name = [NSString stringWithUTF8String:cList.astDevs[i].acName];
    if (name.length == 0)
    {
      continue;
    }
    YWMacAudioDevice *dev = [[YWMacAudioDevice alloc] init];
    dev.name = name;
    dev.isDefault = (cList.astDevs[i].u8IsDefault != 0u);
    [arr addObject:dev];
  }
  if (outDevices != NULL)
  {
    *outDevices = [arr copy];
  }
  return YES;
}

- (BOOL)updateVoiceEnabled:(BOOL)enabled
{
  uint8_t req[32];
  uint8_t resp[64];
  size_t reqLen = yw_shell_p1_enc_tlv_u8(req, sizeof(req), YW_T_VOICE_ENABLED, enabled ? 1u : 0u);
  int32_t status = 0;

  int rc = [self callOp:YW_OP_SETTINGS_UPDATE
                  subOp:YW_SUBOP_SETTINGS_VOICE_ENABLED
                    req:req
                 reqLen:reqLen
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:NULL
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)updateVoiceHotkey:(yw_mac_hotkey_st)hotkey outStatus:(int32_t *_Nullable)outStatus
{
  uint8_t blob[12];
  int valRc = yw_mac_hotkey_encode(&hotkey, blob);
  if (valRc != YW_ERR_OK)
  {
    if (outStatus != NULL)
    {
      *outStatus = valRc;
    }
    return NO;
  }
  uint8_t req[64];
  uint8_t resp[64];
  size_t reqLen = yw_shell_p1_enc_tlv_bytes(req, sizeof(req), YW_T_HOTKEY_BLOB, blob, 12u);
  int32_t status = 0;

  int rc = [self callOp:YW_OP_SETTINGS_UPDATE
                  subOp:YW_SUBOP_SETTINGS_HOTKEY
                    req:req
                 reqLen:reqLen
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:NULL
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  if (outStatus != NULL)
  {
    *outStatus = status;
  }
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)updateIdleMin:(uint16_t)idleMin
{
  uint8_t req[32];
  uint8_t resp[64];
  size_t reqLen = yw_shell_p1_enc_tlv_u16(req, sizeof(req), YW_T_IDLE_MIN, idleMin);
  int32_t status = 0;

  int rc = [self callOp:YW_OP_SETTINGS_UPDATE
                  subOp:YW_SUBOP_SETTINGS_IDLE_MIN
                    req:req
                 reqLen:reqLen
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:NULL
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)updateModelDir:(NSString *)modelDir
{
  uint8_t req[600];
  uint8_t resp[64];
  size_t reqLen = yw_shell_p1_enc_tlv_str(req, sizeof(req), YW_T_MODEL_DIR, modelDir.UTF8String);
  int32_t status = 0;

  int rc = [self callOp:YW_OP_SETTINGS_UPDATE
                  subOp:YW_SUBOP_SETTINGS_MODEL_DIR
                    req:req
                 reqLen:reqLen
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:NULL
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)updateDictKind:(YWMacDictKind)dictKind
{
  uint8_t req[32];
  uint8_t resp[64];
  size_t reqLen = yw_shell_p1_enc_tlv_u8(req, sizeof(req), YW_T_DICT_KIND, (uint8_t)dictKind);
  int32_t status = 0;

  int rc = [self callOp:YW_OP_SETTINGS_UPDATE
                  subOp:YW_SUBOP_SETTINGS_DICT_MODE
                    req:req
                 reqLen:reqLen
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:NULL
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)fetchHotwordList:(NSArray<NSString *> *_Nullable *_Nullable)outWords
              outAutoCnt:(uint32_t *_Nullable)outAutoCnt
{
  uint8_t *resp = (uint8_t *)malloc(YW_MAC_RPC_LARGE_BUF);
  if (resp == NULL)
  {
    return NO;
  }
  size_t respLen = 0u;
  int32_t status = 0;

  int rc = [self callOp:YW_OP_HOTWORD_LIST
                  subOp:0u
                    req:NULL
                 reqLen:0u
                respBuf:resp
                respCap:YW_MAC_RPC_LARGE_BUF
             outRespLen:&respLen
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  if (rc != DM_PLUG_OK || status != 0)
  {
    free(resp);
    return NO;
  }
  yw_shell_p1_hotword_list_st *cList =
      (yw_shell_p1_hotword_list_st *)calloc(1u, sizeof(*cList));
  if (cList == NULL)
  {
    free(resp);
    return NO;
  }
  (void)yw_shell_p1_decode_hotword_list(resp, respLen, cList);
  free(resp);
  NSMutableArray<NSString *> *words = [NSMutableArray arrayWithCapacity:cList->u32WordCount];
  for (uint32_t i = 0u; i < cList->u32WordCount && i < YW_SHELL_P1_HOTWORD_MAX; i++)
  {
    [words addObject:yw_cstr_to_nsstring(cList->aacWords[i])];
  }
  if (outAutoCnt != NULL)
  {
    *outAutoCnt = cList->u32AutoCnt;
  }
  if (outWords != NULL)
  {
    *outWords = words;
  }
  free(cList);
  return YES;
}

- (BOOL)upsertHotword:(NSString *)word outStatus:(int32_t *_Nullable)outStatus
{
  uint8_t req[192];
  uint8_t resp[128];
  size_t reqLen = yw_shell_p1_enc_word(req, sizeof(req), word.UTF8String);
  int32_t status = 0;

  int rc = [self callOp:YW_OP_HOTWORD_UPSERT
                  subOp:0u
                    req:req
                 reqLen:reqLen
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:NULL
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  if (outStatus != NULL)
  {
    *outStatus = status;
  }
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)deleteHotword:(NSString *)word
{
  uint8_t req[192];
  uint8_t resp[128];
  size_t reqLen = yw_shell_p1_enc_word(req, sizeof(req), word.UTF8String);
  int32_t status = 0;

  int rc = [self callOp:YW_OP_HOTWORD_DELETE
                  subOp:0u
                    req:req
                 reqLen:reqLen
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:NULL
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  return (rc == DM_PLUG_OK && status == 0);
}

/* ==================== Updater 域 ==================== */

- (BOOL)fetchUpdaterState:(YWMacUpdaterInfo *_Nullable *_Nullable)outInfo
{
  uint8_t resp[YW_MAC_RPC_SMALL_BUF];
  size_t respLen = 0u;
  int32_t status = 0;

  int rc = [self callOp:YW_OP_UPDATER_GET_STATE
                  subOp:0u
                    req:NULL
                 reqLen:0u
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:&respLen
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  if (rc != DM_PLUG_OK || status != 0)
  {
    return NO;
  }
  if (outInfo != NULL)
  {
    yw_shell_p1_updater_info_st cInfo;
    (void)yw_shell_p1_decode_updater_info(resp, respLen, &cInfo);
    YWMacUpdaterInfo *info = [[YWMacUpdaterInfo alloc] init];
    info.state = (YWMacUpdaterState)cInfo.u8State;
    if (cInfo.acRemoteVer[0] != '\0')
    {
      info.remoteVersion = yw_cstr_to_nsstring(cInfo.acRemoteVer);
    }
    if (cInfo.acNotes[0] != '\0')
    {
      info.releaseNotes = yw_cstr_to_nsstring(cInfo.acNotes);
    }
    info.lastCheckUnix = cInfo.u64LastCheckUnix;
    info.doneBytes = cInfo.u64DoneBytes;
    info.totalBytes = cInfo.u64TotalBytes;
    info.errCode = cInfo.i32ErrCode;
    *outInfo = info;
  }
  return YES;
}

- (BOOL)checkUpdaterNow
{
  uint8_t resp[64];
  int32_t status = 0;
  int rc = [self callOp:YW_OP_UPDATER_CHECK
                  subOp:0u
                    req:NULL
                 reqLen:0u
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:NULL
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)downloadUpdate
{
  uint8_t resp[64];
  int32_t status = 0;
  int rc = [self callOp:YW_OP_UPDATER_DOWNLOAD
                  subOp:0u
                    req:NULL
                 reqLen:0u
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:NULL
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)applyUpdate
{
  uint8_t resp[64];
  int32_t status = 0;
  int rc = [self callOp:YW_OP_UPDATER_APPLY
                  subOp:0u
                    req:NULL
                 reqLen:0u
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:NULL
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)cancelUpdate
{
  uint8_t resp[64];
  int32_t status = 0;
  int rc = [self callOp:YW_OP_UPDATER_CANCEL
                  subOp:0u
                    req:NULL
                 reqLen:0u
                respBuf:resp
                respCap:sizeof(resp)
             outRespLen:NULL
              outStatus:&status
              timeoutMs:YW_MAC_PANEL_TIMEOUT_MS];
  return (rc == DM_PLUG_OK && status == 0);
}

/* ==================== P2 统一域（委托 yw_shell_p2，零 TLV） ==================== */

- (void)schedulePumpIfConnected:(int)rc
{
  if (rc == DM_PLUG_OK && _monitorEnabled)
  {
    __weak YWMacUdsClient *weakSelf = self;
    dispatch_async(dispatch_get_main_queue(), ^{
      YWMacUdsClient *strongSelf = weakSelf;
      if (strongSelf != nil)
      {
        [strongSelf pumpNotify];
      }
    });
  }
}

- (BOOL)p2GetState:(yw_shell_p2_state_st *)outState outSnapJson:(NSString **)outSnapJson
{
  if (_pstIpc == NULL)
  {
    return NO;
  }
  char *snap = (outSnapJson != NULL) ? (char *)calloc(1u, 65536u) : NULL;
  int32_t status = 0;
  int rc = yw_shell_p2_get_state(_pstIpc, (uint8_t)_clientRole, outState, snap, snap ? 65536u : 0u,
                                 &status, YW_SHELL_P2_TIMEOUT_MS);
  if (outSnapJson != NULL)
  {
    *outSnapJson = (snap != NULL && snap[0] != '\0') ? [NSString stringWithUTF8String:snap] : nil;
  }
  free(snap);
  [self schedulePumpIfConnected:rc];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)p2ShareSetEnabled:(BOOL)enabled outState:(uint8_t *)outState
{
  int32_t status = 0;
  int rc = yw_shell_p2_set_bool_op(_pstIpc, YW_OP_SHARE_SET_ENABLED, enabled ? 1u : 0u, outState,
                                   NULL, &status, 3500u);
  [self schedulePumpIfConnected:rc];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)p2ShareSetOptKey:(uint8_t)optKey boolVal:(BOOL)val
{
  int32_t status = 0;
  int rc = yw_shell_p2_set_opt(_pstIpc, YW_OP_SHARE_SET_OPT, optKey, val ? 1u : 0u, NULL, NULL,
                               &status, YW_SHELL_P2_TIMEOUT_MS);
  [self schedulePumpIfConnected:rc];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)p2ShareSetOptKey:(uint8_t)optKey strVal:(NSString *)val
{
  int32_t status = 0;
  int rc = yw_shell_p2_set_opt(_pstIpc, YW_OP_SHARE_SET_OPT, optKey, 0u, val.UTF8String ?: "", NULL,
                               &status, YW_SHELL_P2_TIMEOUT_MS);
  [self schedulePumpIfConnected:rc];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)p2ShareJoinIp:(NSString *)ip
                 port:(uint16_t)port
                 code:(NSString *)code
            outStatus:(int32_t *)outStatus
{
  int32_t status = 0;
  int rc = yw_shell_p2_share_join(_pstIpc, ip.UTF8String ?: "", port, code.UTF8String ?: "",
                                  &status, YW_SHELL_P2_TIMEOUT_MS);
  if (outStatus != NULL)
  {
    *outStatus = status;
  }
  [self schedulePumpIfConnected:rc];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)p2ShareConfirmPeer:(NSString *)peerId allow:(BOOL)allow
{
  int32_t status = 0;
  int rc = yw_shell_p2_share_confirm(_pstIpc, peerId.UTF8String ?: "", allow ? 1u : 0u, &status,
                                     YW_SHELL_P2_TIMEOUT_MS);
  [self schedulePumpIfConnected:rc];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)p2ShareRenewCode:(NSString **)outCode
{
  char acCode[32] = {0};
  int32_t status = 0;
  int rc = yw_shell_p2_share_renew_code(_pstIpc, acCode, sizeof(acCode), &status,
                                        YW_SHELL_P2_TIMEOUT_MS);
  if (outCode != NULL)
  {
    *outCode = (acCode[0] != '\0') ? [NSString stringWithUTF8String:acCode] : nil;
  }
  [self schedulePumpIfConnected:rc];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)p2ShareForgetPeer:(NSString *)peerId
{
  int32_t status = 0;
  int rc =
      yw_shell_p2_share_forget(_pstIpc, peerId.UTF8String ?: "", &status, YW_SHELL_P2_TIMEOUT_MS);
  [self schedulePumpIfConnected:rc];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)p2SharePlacePeer:(NSString *)peerId gx:(int32_t)gx gy:(int32_t)gy
{
  int32_t status = 0;
  int rc = yw_shell_p2_share_place(_pstIpc, peerId.UTF8String ?: "", gx, gy, &status,
                                   YW_SHELL_P2_TIMEOUT_MS);
  [self schedulePumpIfConnected:rc];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)p2ShareSendFilesToPeer:(NSString *)peerId
                         paths:(NSArray<NSString *> *)paths
                     outXferId:(uint32_t *)outXferId
                     outErrMsg:(NSString **)outErrMsg
{
  NSUInteger cnt = MIN(paths.count, (NSUInteger)YW_IPC_SHARE_PATH_MAX);
  if (cnt == 0u)
  {
    return NO;
  }
  const char **cpaths = (const char **)calloc(cnt, sizeof(const char *));
  if (cpaths == NULL)
  {
    return NO;
  }
  for (NSUInteger i = 0u; i < cnt; i++)
  {
    cpaths[i] = paths[i].UTF8String ?: "";
  }
  char acErr[YW_SHELL_P2_ERR_MAX] = {0};
  int32_t status = 0;
  int rc = yw_shell_p2_share_send_files(_pstIpc, peerId.UTF8String ?: "", cpaths, (uint32_t)cnt,
                                        outXferId, acErr, sizeof(acErr), &status,
                                        YW_SHELL_P2_TIMEOUT_MS);
  free(cpaths);
  if (outErrMsg != NULL)
  {
    *outErrMsg = (acErr[0] != '\0') ? [NSString stringWithUTF8String:acErr] : nil;
  }
  [self schedulePumpIfConnected:rc];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)p2ShareCancelXfer:(uint32_t)xferId
{
  int32_t status = 0;
  int rc = yw_shell_p2_share_cancel_xfer(_pstIpc, xferId, &status, YW_SHELL_P2_TIMEOUT_MS);
  [self schedulePumpIfConnected:rc];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)p2ShareClipPushKind:(uint8_t)kind
                       back:(uint8_t)back
                  fileCount:(uint32_t)fileCount
                       data:(NSData *)data
                 totalBytes:(uint64_t)totalBytes
                  outClipNo:(uint32_t *)outClipNo
{
  int32_t status = 0;
  int rc = yw_shell_p2_share_clip_push(_pstIpc, kind, back, fileCount, (const uint8_t *)data.bytes,
                                       (uint32_t)data.length, totalBytes, outClipNo, &status,
                                       YW_SHELL_P2_TIMEOUT_MS);
  [self schedulePumpIfConnected:rc];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)p2CapTriggerMode:(uint8_t)mode outStatus:(int32_t *)outStatus
{
  int32_t status = 0;
  int rc = yw_shell_p2_cap_trigger(_pstIpc, mode, &status, 4000u);
  if (outStatus != NULL)
  {
    *outStatus = status;
  }
  [self schedulePumpIfConnected:rc];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)p2CapSetOptKey:(uint8_t)optKey boolVal:(BOOL)val
{
  int32_t status = 0;
  int rc = yw_shell_p2_set_opt(_pstIpc, YW_OP_CAPTURE_SET_OPT, optKey, val ? 1u : 0u, NULL, NULL,
                               &status, YW_SHELL_P2_TIMEOUT_MS);
  [self schedulePumpIfConnected:rc];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)p2CapSetOptKey:(uint8_t)optKey strVal:(NSString *)val
{
  int32_t status = 0;
  int rc = yw_shell_p2_set_opt(_pstIpc, YW_OP_CAPTURE_SET_OPT, optKey, 0u, val.UTF8String ?: "",
                               NULL, &status, YW_SHELL_P2_TIMEOUT_MS);
  [self schedulePumpIfConnected:rc];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)p2CapAbortOutPinCount:(uint16_t *)outPinCount
{
  int32_t status = 0;
  int rc = yw_shell_p2_cap_abort(_pstIpc, outPinCount, &status, YW_SHELL_P2_TIMEOUT_MS);
  [self schedulePumpIfConnected:rc];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)p2SysSetCapsNoDelay:(BOOL)enabled
{
  int32_t status = 0;
  int rc = yw_shell_p2_set_bool_op(_pstIpc, YW_OP_SYS_SET_CAPS_NODELAY, enabled ? 1u : 0u, NULL,
                                   NULL, &status, YW_SHELL_P2_TIMEOUT_MS);
  [self schedulePumpIfConnected:rc];
  return (rc == DM_PLUG_OK && status == 0);
}

- (BOOL)p2SysSetAutostart:(BOOL)enabled
{
  int32_t status = 0;
  int rc = yw_shell_p2_set_bool_op(_pstIpc, YW_OP_SYS_SET_AUTOSTART, enabled ? 1u : 0u, NULL, NULL,
                                   &status, YW_SHELL_P2_TIMEOUT_MS);
  [self schedulePumpIfConnected:rc];
  return (rc == DM_PLUG_OK && status == 0);
}

@end
