/**
 ******************************************************************************
 * @file    yw_mac_input_controller_menu.m
 * @brief   YiweiInputController 系统原生输入法单图标下拉菜单与菜单动作实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#import "yw_mac_cand_window.h"
#import "yw_mac_input_controller_internal.h"
#import "yw_mac_popover.h"
#import "yw_mac_voice_draft.h"

static NSString *yw_mac_menu_update_title(YWMacStatusPopover *popover)
{
  if (popover == nil)
  {
    return @"检查更新";
  }
  YWMacUpdaterInfo *upd = popover.updaterInfo;
  if (popover.hasSecurityAlert)
  {
    BOOL isUpdSigErr =
        (upd != nil && upd.state == YWMacUpdaterStateError &&
         (upd.errCode == YW_ERR_UPD_SIGNATURE || upd.errCode == YW_ERR_UPD_DOWNGRADE));
    BOOL hasModelTamper = NO;
    for (YWMacModelItem *m in popover.snapshot.models)
    {
      if (m.state == YWMacModelStateTampered || m.errCode == YW_ERR_MODEL_TAMPERED)
      {
        hasModelTamper = YES;
        break;
      }
    }
    if (!hasModelTamper && isUpdSigErr)
    {
      return @"安全告警：更新验签异常…";
    }
    return @"安全告警：模型验签异常…";
  }
  if (popover.hasUpdateAvailable)
  {
    NSString *ver = upd.remoteVersion;
    if (ver.length > 0)
    {
      if ([ver hasPrefix:@"v"] || [ver hasPrefix:@"V"])
      {
        return [NSString stringWithFormat:@"发现新版本 %@…", ver];
      }
      return [NSString stringWithFormat:@"发现新版本 v%@…", ver];
    }
    return @"发现新版本…";
  }
  return @"检查更新";
}

@implementation YiweiInputController (YWMacMenu)

/* ==================== 系统原生输入法单图标下拉菜单（IMKInputController -menu）
 * ==================== */

- (NSMenu *)menu
{
  YWMacStatusPopover *popover = [YiweiInputController sharedStatusPopover];
  YWMacSettingsSnapshot *snap = popover.snapshot;

  NSMenu *menu = [[NSMenu alloc] initWithTitle:@"一苇"];
  menu.autoenablesItems = NO;

  /* IMKit 官方机制：NSMenuItem.target=nil，由系统通过 doCommandBySelector:commandDictionary:
   * 路由至当前活跃 controller */

  /* 1. 一苇设置与模型… */
  NSMenuItem *settingsItem = [[NSMenuItem alloc] initWithTitle:@"一苇设置与模型…"
                                                        action:@selector(onMenuOpenSettings:)
                                                 keyEquivalent:@""];
  settingsItem.target = nil;
  [menu addItem:settingsItem];

  /* 1b. 纯内存最近语音防丢草稿（仅非空时展示，一键复制找回，0 落盘） */
  NSArray<YWMacVoiceDraftEntry *> *drafts = [[YWMacVoiceDraftStore sharedStore] entries];
  if (drafts.count > 0)
  {
    YWMacVoiceDraftEntry *latest = drafts[0];
    NSMenuItem *copyLast = [[NSMenuItem alloc]
        initWithTitle:[NSString stringWithFormat:@"复制上次语音（共 %lu 字）",
                                                 (unsigned long)latest.charCount]
               action:@selector(onMenuCopyLastVoice:)
        keyEquivalent:@""];
    copyLast.target = nil;
    [menu addItem:copyLast];

    if (drafts.count >= 2)
    {
      NSMenuItem *draftsRoot = [[NSMenuItem alloc] initWithTitle:@"最近语音草稿"
                                                          action:nil
                                                   keyEquivalent:@""];
      draftsRoot.target = nil;
      NSMenu *draftsSub = [[NSMenu alloc] initWithTitle:@"最近语音草稿"];
      draftsSub.autoenablesItems = NO;
      for (NSUInteger i = 0; i < drafts.count; i++)
      {
        YWMacVoiceDraftEntry *d = drafts[i];
        NSString *snip = [YWMacVoiceDraftStore previewSnippetForText:d.text maxChars:18u];
        NSString *title = [NSString
            stringWithFormat:@"%@ · %lu字 · %@", d.timeLabel, (unsigned long)d.charCount, snip];
        NSMenuItem *di = [[NSMenuItem alloc] initWithTitle:title
                                                    action:@selector(onMenuCopyVoiceDraftAtTag:)
                                             keyEquivalent:@""];
        di.target = nil;
        di.tag = (NSInteger)i;
        [draftsSub addItem:di];
      }
      NSMenuItem *subSep = [NSMenuItem separatorItem];
      subSep.target = nil;
      [draftsSub addItem:subSep];
      NSMenuItem *clearItem = [[NSMenuItem alloc] initWithTitle:@"清空语音草稿"
                                                         action:@selector(onMenuClearVoiceDrafts:)
                                                  keyEquivalent:@""];
      clearItem.target = nil;
      [draftsSub addItem:clearItem];
      draftsRoot.submenu = draftsSub;
      [menu addItem:draftsRoot];
    }
    else
    {
      NSMenuItem *clearItem = [[NSMenuItem alloc] initWithTitle:@"清空语音草稿"
                                                         action:@selector(onMenuClearVoiceDrafts:)
                                                  keyEquivalent:@""];
      clearItem.target = nil;
      [menu addItem:clearItem];
    }
  }

  /* 2. 语音输入（<当前热键>） */
  yw_mac_hotkey_st hk = (snap != nil) ? snap.voiceHotkey : _voiceHotkey;
  NSString *hkName = yw_mac_hotkey_display_name(&hk);
  BOOL voiceOn = (snap != nil) ? snap.voiceEnabled : _voiceEnabled;
  NSMenuItem *voiceItem =
      [[NSMenuItem alloc] initWithTitle:[NSString stringWithFormat:@"语音输入（%@）", hkName]
                                 action:@selector(onMenuToggleVoice:)
                          keyEquivalent:@""];
  voiceItem.target = nil;
  voiceItem.state = voiceOn ? NSControlStateValueOn : NSControlStateValueOff;
  [menu addItem:voiceItem];

  /* 3. 桌面悬浮语音钮（轻量开关，适配触控与 iPad 随航） */
  BOOL floatOn = (snap != nil) ? snap.voiceFloatBtn : NO;
  NSMenuItem *floatItem = [[NSMenuItem alloc] initWithTitle:@"桌面悬浮语音钮"
                                                     action:@selector(onMenuToggleFloatBtn:)
                                              keyEquivalent:@""];
  floatItem.target = nil;
  floatItem.state = floatOn ? NSControlStateValueOn : NSControlStateValueOff;
  [menu addItem:floatItem];

  /* 4. 专名保护表… */
  NSMenuItem *hotwordItem = [[NSMenuItem alloc] initWithTitle:@"专名保护表…"
                                                       action:@selector(onMenuOpenHotwords:)
                                                keyEquivalent:@""];
  hotwordItem.target = nil;
  [menu addItem:hotwordItem];

  /* 6. 分隔线 */
  [menu addItem:[NSMenuItem separatorItem]];

  /* 7. 切换至英文输入 / 切换至中文输入（右侧提示 ⇧） */
  YWMacLang curLang = (snap != nil) ? snap.lang : YWMacLangZH;
  NSString *langTitle = (curLang == YWMacLangEN) ? @"切换至中文输入" : @"切换至英文输入";
  NSMenuItem *langItem = [[NSMenuItem alloc] initWithTitle:langTitle
                                                    action:@selector(onMenuToggleLang:)
                                             keyEquivalent:@"⇧"];
  langItem.keyEquivalentModifierMask = 0;
  langItem.target = nil;
  [menu addItem:langItem];

  /* 8. 分隔线 */
  [menu addItem:[NSMenuItem separatorItem]];

  /* 9. 检查更新（动态三态：正常 / 发现新版本 / 安全告警） */
  NSMenuItem *updItem = [[NSMenuItem alloc] initWithTitle:yw_mac_menu_update_title(popover)
                                                   action:@selector(onMenuCheckUpdates:)
                                            keyEquivalent:@""];
  updItem.target = nil;
  [menu addItem:updItem];

  /* 10. 关于一苇 */
  NSMenuItem *aboutItem = [[NSMenuItem alloc] initWithTitle:@"关于一苇"
                                                     action:@selector(onMenuShowAbout:)
                                              keyEquivalent:@""];
  aboutItem.target = nil;
  [menu addItem:aboutItem];

  return menu;
}

- (void)onMenuOpenSettings:(id)sender
{
  (void)sender;
  yw_mac_run_on_main(^{
    [[YiweiInputController sharedStatusPopover] showSettingsWindow];
  });
}

- (void)copyDraftTextToPasteboardWithToast:(NSString *)text
{
  if (text.length == 0)
  {
    return;
  }
  yw_mac_run_on_main(^{
    NSPasteboard *pb =
        yw_mac_active_global_voice_coord().pasteboardForTesting ?: [NSPasteboard generalPasteboard];
    [pb clearContents];
    [pb setString:text forType:NSPasteboardTypeString];
    if (yw_mac_active_global_voice_coord().onCopyForTesting != nil)
    {
      yw_mac_active_global_voice_coord().onCopyForTesting(text);
    }
    [[YWMacVoiceWindow sharedWindow] showPillToast:@"已复制 · ⌘V 粘贴"
                                             caret:NSZeroRect
                                       durationSec:1.5];
  });
}

- (void)onMenuCopyLastVoice:(id)sender
{
  (void)sender;
  NSString *txt = [[YWMacVoiceDraftStore sharedStore] textForIndex:0u];
  [self copyDraftTextToPasteboardWithToast:txt];
}

- (void)onMenuCopyVoiceDraftAtTag:(id)sender
{
  NSMenuItem *menuItem = nil;
  if ([sender isKindOfClass:[NSMenuItem class]])
  {
    menuItem = (NSMenuItem *)sender;
  }
  else if ([sender isKindOfClass:[NSDictionary class]])
  {
    id obj = [(NSDictionary *)sender objectForKey:(id)kIMKCommandMenuItemName];
    if ([obj isKindOfClass:[NSMenuItem class]])
    {
      menuItem = (NSMenuItem *)obj;
    }
  }
  NSInteger idx = (menuItem != nil && menuItem.tag >= 0) ? menuItem.tag : 0;
  NSString *txt = [[YWMacVoiceDraftStore sharedStore] textForIndex:(NSUInteger)idx];
  [self copyDraftTextToPasteboardWithToast:txt];
}

- (void)onMenuClearVoiceDrafts:(id)sender
{
  (void)sender;
  [[YWMacVoiceDraftStore sharedStore] clearAll];
}

- (void)onMenuToggleVoice:(id)sender
{
  (void)sender;
  yw_mac_run_on_main(^{
    YWMacStatusPopover *popover = [YiweiInputController sharedStatusPopover];
    BOOL next = !popover.snapshot.voiceEnabled;
    BOOL ok = [popover.client updateVoiceEnabled:next];
    if (!ok && self->_ipc != nil && self->_ipc != popover.client)
    {
      ok = [self->_ipc updateVoiceEnabled:next];
    }
    if (ok)
    {
      self->_voiceEnabled = next;
      [popover applyVoiceEnabledFromMenu:next];
      [[YWMacVoiceWindow sharedWindow] showPillToast:(next ? @"语音输入已开启" : @"语音输入已关闭")
                                               caret:NSZeroRect
                                         durationSec:1.5];
    }
  });
}

- (void)onMenuToggleFloatBtn:(id)sender
{
  (void)sender;
  yw_mac_run_on_main(^{
    YWMacStatusPopover *popover = [YiweiInputController sharedStatusPopover];
    BOOL next = !popover.snapshot.voiceFloatBtn;
    BOOL ok = [popover.client updateVoiceFloatBtn:next];
    if (!ok && self->_ipc != nil && self->_ipc != popover.client)
    {
      ok = [self->_ipc updateVoiceFloatBtn:next];
    }
    if (ok)
    {
      [popover applyVoiceFloatBtnFromMenu:next];
    }
  });
}

- (void)onMenuOpenHotwords:(id)sender
{
  (void)sender;
  yw_mac_run_on_main(^{
    YWMacStatusPopover *popover = [YiweiInputController sharedStatusPopover];
    [popover showSettingsWindowExpanded:popover.expanded focusHotwordInput:YES];
  });
}

- (void)onMenuToggleLang:(id)sender
{
  id targetClient = nil;
  if ([sender isKindOfClass:[NSDictionary class]])
  {
    targetClient = [(NSDictionary *)sender objectForKey:(id)kIMKCommandClientName];
  }
  yw_mac_run_on_main(^{
    YWMacStatusPopover *popover = [YiweiInputController sharedStatusPopover];
    YWMacLang next = (popover.snapshot.lang == YWMacLangEN) ? YWMacLangZH : YWMacLangEN;
    NSString *commitStr = nil;
    BOOL ok = NO;
    if (self->_ipc != nil)
    {
      ok = [self->_ipc setLangWithSessionId:self->_sessionId
                                       lang:next
                                showCapsule:YES
                                  outCommit:&commitStr];
    }
    if (!ok && popover.client != nil && popover.client != self->_ipc)
    {
      ok = [popover.client setLangWithSessionId:0u lang:next showCapsule:YES outCommit:&commitStr];
    }
    if (ok)
    {
      id<IMKTextInput> curClient =
          (targetClient != nil &&
           [targetClient respondsToSelector:@selector(insertText:replacementRange:)])
              ? (id<IMKTextInput>)targetClient
              : [self client];
      if (commitStr.length > 0 && curClient != nil)
      {
        [curClient insertText:commitStr replacementRange:kYWNotFoundRange];
        [self clearPreeditOnClient:curClient];
      }
      [popover applyLanguageFromMenu:next];
      if (curClient != nil)
      {
        NSString *lbl = (next == YWMacLangEN) ? @"英" : @"中";
        [[YWMacCandidateWindow sharedWindow] flashModeLabel:lbl
                                                      caret:[self caretRectForClient:curClient]];
      }
    }
  });
}

- (void)onMenuCheckUpdates:(id)sender
{
  (void)sender;
  yw_mac_run_on_main(^{
    YWMacStatusPopover *popover = [YiweiInputController sharedStatusPopover];
    [popover.client checkUpdaterNow];
    [popover showSettingsWindowExpanded:YES focusHotwordInput:NO];
  });
}

- (void)onMenuShowAbout:(id)sender
{
  (void)sender;
  yw_mac_run_on_main(^{
    [[YiweiInputController sharedStatusPopover] showAboutPanel];
  });
}

@end
