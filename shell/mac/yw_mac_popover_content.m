/**
 ******************************************************************************
 * @file    yw_mac_popover_content.m
 * @brief   macOS 宣纸白设置窗浮动面板子类、进度/角标小控件与内容视图控制器实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#import "yw_mac_popover_content.h"
#import "yw_mac_theme.h"
#import <Carbon/Carbon.h>
#include <stdio.h>
#include <string.h>

@implementation YWMacSettingsPanel

- (BOOL)canBecomeKeyWindow
{
  return YES;
}

- (BOOL)canBecomeMainWindow
{
  return NO;
}

- (void)cancelOperation:(id)sender
{
  (void)sender;
  if (self.onEscapeClose != nil)
  {
    self.onEscapeClose();
  }
  else
  {
    [self orderOut:nil];
  }
}

- (void)keyDown:(NSEvent *)event
{
  if (event.keyCode == kVK_Escape)
  {
    [self cancelOperation:nil];
    return;
  }
  [super keyDown:event];
}

@end

@implementation YWMacProgressBar

- (void)drawRect:(NSRect)dirtyRect
{
  (void)dirtyRect;
  NSRect track = self.bounds;
  [[NSColor colorWithWhite:0.5 alpha:0.20] setFill];
  [[NSBezierPath bezierPathWithRoundedRect:track xRadius:2.0 yRadius:2.0] fill];

  double p = MIN(1.0, MAX(0.0, _progress));
  if (p > 0.0)
  {
    NSRect fillRect = NSMakeRect(0.0, 0.0, track.size.width * p, track.size.height);
    NSColor *col = _isError ? [YWMacTheme alertRedColorForDark:yw_mac_is_dark_appearance()]
                            : [YWMacTheme reedGoldColor];
    [col setFill];
    [[NSBezierPath bezierPathWithRoundedRect:fillRect xRadius:2.0 yRadius:2.0] fill];
  }
}

@end

@implementation YWMacDotView

- (void)drawRect:(NSRect)dirtyRect
{
  (void)dirtyRect;
  if (_dotColor == nil)
  {
    return;
  }
  [_dotColor setFill];
  [[NSBezierPath bezierPathWithOvalInRect:self.bounds] fill];
}

@end

@interface YWMacFlippedDocView : NSView
@end

@implementation YWMacFlippedDocView

- (BOOL)isFlipped
{
  return YES;
}

@end

@implementation YWMacPopoverContentController
{
  NSScrollView *_scrollView;
  NSStackView *_rootStack;
  NSTextField *_hotwordInput;
}

- (CGFloat)effectiveWidth
{
  return (_contentWidth >= YW_MAC_POPOVER_WIDTH) ? _contentWidth : YW_MAC_SETTINGS_WINDOW_WIDTH;
}

- (void)loadView
{
  CGFloat w = [self effectiveWidth];
  NSView *container = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, w, 340.0)];
  container.wantsLayer = YES;
  self.view = container;

  _scrollView = [[NSScrollView alloc] initWithFrame:container.bounds];
  _scrollView.drawsBackground = NO;
  _scrollView.hasVerticalScroller = YES;
  _scrollView.autohidesScrollers = YES;
  _scrollView.autoresizingMask = (NSViewWidthSizable | NSViewHeightSizable);
  [container addSubview:_scrollView];

  [self rebuildUI];
}

- (NSTextField *)makeLabel:(NSString *)text font:(NSFont *)font color:(NSColor *)color
{
  NSTextField *tf = [NSTextField labelWithString:(text ?: @"")];
  tf.font = font;
  tf.textColor = color;
  tf.lineBreakMode = NSLineBreakByTruncatingTail;
  tf.translatesAutoresizingMaskIntoConstraints = NO;
  return tf;
}

- (NSView *)makeSeparator:(BOOL)isDark
{
  CGFloat w = [self effectiveWidth];
  NSBox *line = [[NSBox alloc] initWithFrame:NSMakeRect(0, 0, w - 24.0, 1.0)];
  line.boxType = NSBoxCustom;
  line.borderWidth = 0.0;
  line.fillColor = [YWMacTheme popoverLineForDark:isDark];
  line.translatesAutoresizingMaskIntoConstraints = NO;
  [line.heightAnchor constraintEqualToConstant:1.0].active = YES;
  [line.widthAnchor constraintEqualToConstant:w - 24.0].active = YES;
  return line;
}

- (NSButton *)makeSmallButton:(NSString *)title
                       target:(id)target
                       action:(SEL)action
                          tag:(NSInteger)tag
{
  NSButton *btn = [NSButton buttonWithTitle:title target:target action:action];
  btn.bezelStyle = NSBezelStyleRounded;
  btn.controlSize = NSControlSizeSmall;
  btn.font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightMedium];
  btn.tag = tag;
  btn.translatesAutoresizingMaskIntoConstraints = NO;
  return btn;
}

- (NSStackView *)makeRowWithLeft:(NSView *)left right:(nullable NSView *)right
{
  CGFloat w = [self effectiveWidth];
  NSStackView *row = [[NSStackView alloc] initWithFrame:NSZeroRect];
  row.orientation = NSUserInterfaceLayoutOrientationHorizontal;
  row.alignment = NSLayoutAttributeCenterY;
  row.distribution = NSStackViewDistributionFill;
  row.spacing = 8.0;
  row.translatesAutoresizingMaskIntoConstraints = NO;
  [row.widthAnchor constraintEqualToConstant:w - 24.0].active = YES;

  [row addArrangedSubview:left];
  NSView *spacer = [[NSView alloc] initWithFrame:NSZeroRect];
  spacer.translatesAutoresizingMaskIntoConstraints = NO;
  [spacer setContentHuggingPriority:NSLayoutPriorityDefaultLow - 10.0
                     forOrientation:NSLayoutConstraintOrientationHorizontal];
  [row addArrangedSubview:spacer];
  if (right != nil)
  {
    [row addArrangedSubview:right];
  }
  return row;
}

- (void)captureHotwordDraft:(NSString *_Nonnull *_Nonnull)outDraft
                 wasFocused:(BOOL *)outFocused
                  selection:(NSRange *)outSelection
                 hostWindow:(NSWindow *_Nullable *_Nonnull)outWindow
{
  YWMacStatusPopover *owner = self.owner;
  NSWindow *hostWin = self.view.window;
  if (hostWin == nil && owner != nil && owner.isSettingsWindowVisible)
  {
    hostWin = owner.settingsWindow;
  }
  *outWindow = hostWin;
  *outDraft = @"";
  *outFocused = NO;
  *outSelection = NSMakeRange(NSNotFound, 0);
  if (_hotwordInput == nil)
  {
    return;
  }
  NSString *draft = [_hotwordInput.stringValue copy] ?: @"";
  if (hostWin != nil)
  {
    NSResponder *fr = hostWin.firstResponder;
    if (fr == _hotwordInput)
    {
      *outFocused = YES;
    }
    else if ([fr isKindOfClass:[NSTextView class]] &&
             (id)[(NSTextView *)fr delegate] == (id)_hotwordInput)
    {
      NSTextView *editor = (NSTextView *)fr;
      *outFocused = YES;
      if (editor.string != nil)
      {
        draft = [editor.string copy];
      }
      *outSelection = editor.selectedRange;
    }
  }
  *outDraft = draft;
}

- (void)restoreHotwordDraft:(NSString *)draft
                 wasFocused:(BOOL)wasFocused
                  selection:(NSRange)selection
                 hostWindow:(nullable NSWindow *)hostWin
{
  if (_hotwordInput == nil)
  {
    return;
  }
  if (draft.length > 0)
  {
    _hotwordInput.stringValue = draft;
  }
  if (wasFocused && hostWin != nil)
  {
    [hostWin makeFirstResponder:_hotwordInput];
    NSText *editor = [_hotwordInput currentEditor];
    if (editor != nil)
    {
      NSUInteger maxLen = editor.string.length;
      if (selection.location != NSNotFound)
      {
        NSUInteger loc = MIN(selection.location, maxLen);
        NSUInteger len = MIN(selection.length, maxLen - loc);
        editor.selectedRange = NSMakeRange(loc, len);
      }
      else
      {
        editor.selectedRange = NSMakeRange(maxLen, 0);
      }
    }
  }
}

- (void)appendHeaderSectionToStack:(NSStackView *)stack
                             owner:(YWMacStatusPopover *)owner
                            isDark:(BOOL)isDark
{
  NSColor *ink = [YWMacTheme popoverPrimaryTextForDark:isDark];
  NSColor *ink2 = [YWMacTheme popoverSecondaryTextForDark:isDark];
  NSFont *boldFont = [NSFont systemFontOfSize:13.0 weight:NSFontWeightSemibold];
  NSFont *subFont = [NSFont systemFontOfSize:11.0];

  BOOL connected = !owner.client.isFailOpen;
  NSString *langStr = (owner.snapshot.lang == YWMacLangEN) ? @"英文" : @"中文";
  NSString *connStr = connected ? @"yiwei_d 已连接" : @"直通模式 (Fail-Open)";
  NSStackView *hdrText = [[NSStackView alloc] initWithFrame:NSZeroRect];
  hdrText.orientation = NSUserInterfaceLayoutOrientationVertical;
  hdrText.alignment = NSLayoutAttributeLeading;
  hdrText.spacing = 2.0;
  [hdrText addArrangedSubview:[self makeLabel:@"一苇输入法" font:boldFont color:ink]];
  [hdrText
      addArrangedSubview:[self makeLabel:[NSString stringWithFormat:@"%@ · %@", langStr, connStr]
                                    font:subFont
                                   color:connected ? ink2
                                                   : [YWMacTheme alertRedColorForDark:isDark]]];
  NSButton *langBtn =
      [self makeSmallButton:(owner.snapshot.lang == YWMacLangEN ? @"切中文" : @"切英文")
                     target:owner
                     action:@selector(onToggleLang:)
                        tag:0];
  [stack addArrangedSubview:[self makeRowWithLeft:hdrText right:langBtn]];
}

- (void)appendVoiceSettingsToStack:(NSStackView *)stack
                             owner:(YWMacStatusPopover *)owner
                            isDark:(BOOL)isDark
{
  NSColor *ink = [YWMacTheme popoverPrimaryTextForDark:isDark];
  NSColor *ink2 = [YWMacTheme popoverSecondaryTextForDark:isDark];
  NSFont *boldFont = [NSFont systemFontOfSize:13.0 weight:NSFontWeightSemibold];
  NSFont *subFont = [NSFont systemFontOfSize:11.0];

  /* 2. 语音输入开关 */
  NSStackView *voiceText = [[NSStackView alloc] initWithFrame:NSZeroRect];
  voiceText.orientation = NSUserInterfaceLayoutOrientationVertical;
  voiceText.alignment = NSLayoutAttributeLeading;
  voiceText.spacing = 1.0;
  [voiceText addArrangedSubview:[self makeLabel:@"语音输入" font:boldFont color:ink]];
  NSString *voiceSub = [NSString
      stringWithFormat:@"空闲 %u 分钟自动卸载", (unsigned)MAX(1u, owner.snapshot.idleMin)];
  [voiceText addArrangedSubview:[self makeLabel:voiceSub font:subFont color:ink2]];
  NSSwitch *voiceSw = [[NSSwitch alloc] initWithFrame:NSZeroRect];
  voiceSw.controlSize = NSControlSizeMini;
  voiceSw.state = owner.snapshot.voiceEnabled ? NSControlStateValueOn : NSControlStateValueOff;
  voiceSw.target = owner;
  voiceSw.action = @selector(onToggleVoice:);
  [stack addArrangedSubview:[self makeRowWithLeft:voiceText right:voiceSw]];

  /* 3. 语音热键设置 */
  NSStackView *hkText = [[NSStackView alloc] initWithFrame:NSZeroRect];
  hkText.orientation = NSUserInterfaceLayoutOrientationVertical;
  hkText.alignment = NSLayoutAttributeLeading;
  hkText.spacing = 1.0;
  [hkText addArrangedSubview:[self makeLabel:@"语音热键" font:boldFont color:ink]];
  NSString *hkSub = owner.recordingHotkey ? (owner.hotkeyHint ?: @"请按下新热键（Esc 取消）")
                                          : @"支持单修饰键 / 功能键 / 组合键";
  [hkText addArrangedSubview:[self makeLabel:hkSub
                                        font:subFont
                                       color:owner.recordingHotkey ? [YWMacTheme reedGoldColor]
                                                                   : ink2]];
  yw_mac_hotkey_st hk = owner.snapshot.voiceHotkey;
  NSString *hkTitle = owner.recordingHotkey ? @"录入中…" : yw_mac_hotkey_display_name(&hk);
  NSButton *hkBtn = [self makeSmallButton:hkTitle
                                   target:owner
                                   action:@selector(onClickHotkeyRecord:)
                                      tag:0];
  [stack addArrangedSubview:[self makeRowWithLeft:hkText right:hkBtn]];

  /* 4. 语音语言分段控件（中英自动 / 中文 / 英文） */
  NSSegmentedControl *vLangSeg =
      [NSSegmentedControl segmentedControlWithLabels:@[ @"自动", @"中文", @"英文" ]
                                        trackingMode:NSSegmentSwitchTrackingSelectOne
                                              target:owner
                                              action:@selector(onVoiceLangChanged:)];
  vLangSeg.controlSize = NSControlSizeSmall;
  NSInteger vLangIdx = 0;
  if (owner.snapshot.voiceLang == YWMacVoiceLangZH)
  {
    vLangIdx = 1;
  }
  else if (owner.snapshot.voiceLang == YWMacVoiceLangEN)
  {
    vLangIdx = 2;
  }
  vLangSeg.selectedSegment = vLangIdx;
  [stack addArrangedSubview:[self makeRowWithLeft:[self makeLabel:@"语音语言"
                                                             font:boldFont
                                                            color:ink]
                                            right:vLangSeg]];

  /* 4c. 麦克风输入源下拉框（首项 自动跟随系统，其余动态拉取本机硬件麦） */
  NSPopUpButton *micPopup = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(0, 0, 168.0, 22.0)
                                                       pullsDown:NO];
  micPopup.identifier = @"yw.micPopup";
  micPopup.controlSize = NSControlSizeSmall;
  micPopup.font = [NSFont systemFontOfSize:11.5];
  micPopup.translatesAutoresizingMaskIntoConstraints = NO;
  [micPopup.widthAnchor constraintEqualToConstant:168.0].active = YES;
  [micPopup removeAllItems];
  [micPopup addItemWithTitle:@"自动（跟随系统）"];
  micPopup.lastItem.representedObject = @"";
  NSString *curMic = owner.snapshot.voiceMicDevice ?: @"";
  NSInteger selMicIdx = 0;
  BOOL matchedCurMic = (curMic.length == 0);
  for (YWMacAudioDevice *dev in owner.audioDevices)
  {
    if (dev.name.length == 0)
    {
      continue;
    }
    NSString *title =
        dev.isDefault ? [NSString stringWithFormat:@"%@（默认）", dev.name] : dev.name;
    [micPopup addItemWithTitle:title];
    micPopup.lastItem.representedObject = dev.name;
    if ([dev.name isEqualToString:curMic])
    {
      selMicIdx = micPopup.numberOfItems - 1;
      matchedCurMic = YES;
    }
  }
  if (!matchedCurMic && curMic.length > 0)
  {
    [micPopup addItemWithTitle:[NSString stringWithFormat:@"%@（未连接）", curMic]];
    micPopup.lastItem.representedObject = curMic;
    selMicIdx = micPopup.numberOfItems - 1;
  }
  [micPopup selectItemAtIndex:selMicIdx];
  micPopup.target = owner;
  micPopup.action = @selector(onVoiceMicChanged:);
  [stack addArrangedSubview:[self makeRowWithLeft:[self makeLabel:@"麦克风" font:boldFont color:ink]
                                            right:micPopup]];

  /* 4d. 桌面悬浮语音小钮开关（默认关闭，适配触控/iPad 随航，0 新进程） */
  NSStackView *floatText = [[NSStackView alloc] initWithFrame:NSZeroRect];
  floatText.orientation = NSUserInterfaceLayoutOrientationVertical;
  floatText.alignment = NSLayoutAttributeLeading;
  floatText.spacing = 1.0;
  [floatText addArrangedSubview:[self makeLabel:@"桌面悬浮语音钮" font:boldFont color:ink]];
  [floatText addArrangedSubview:[self makeLabel:@"可拖拽圆形浮球，点按即说"
                                           font:subFont
                                          color:ink2]];
  NSSwitch *floatSw = [[NSSwitch alloc] initWithFrame:NSZeroRect];
  floatSw.identifier = @"yw.floatBtnSwitch";
  floatSw.controlSize = NSControlSizeMini;
  floatSw.state = owner.snapshot.voiceFloatBtn ? NSControlStateValueOn : NSControlStateValueOff;
  floatSw.target = owner;
  floatSw.action = @selector(onToggleVoiceFloatBtn:);
  [stack addArrangedSubview:[self makeRowWithLeft:floatText right:floatSw]];

  /* 4e. YW-039: 按键打断语音开关（本地偏好，默认开启；关闭后录音中按普通键不打断） */
  NSStackView *keyIntText = [[NSStackView alloc] initWithFrame:NSZeroRect];
  keyIntText.orientation = NSUserInterfaceLayoutOrientationVertical;
  keyIntText.alignment = NSLayoutAttributeLeading;
  keyIntText.spacing = 1.0;
  [keyIntText addArrangedSubview:[self makeLabel:@"按键打断语音" font:boldFont color:ink]];
  [keyIntText addArrangedSubview:[self makeLabel:@"录音时按普通键自动结束并输入"
                                            font:subFont
                                           color:ink2]];
  NSSwitch *keyIntSw = [[NSSwitch alloc] initWithFrame:NSZeroRect];
  keyIntSw.identifier = @"yw.voiceKeyInterruptSwitch";
  keyIntSw.controlSize = NSControlSizeMini;
  keyIntSw.state = owner.voiceKeyInterruptEnabled ? NSControlStateValueOn : NSControlStateValueOff;
  keyIntSw.target = owner;
  keyIntSw.action = @selector(onToggleVoiceKeyInterrupt:);
  [stack addArrangedSubview:[self makeRowWithLeft:keyIntText right:keyIntSw]];
}

- (void)appendHotwordSectionToStack:(NSStackView *)stack
                              owner:(YWMacStatusPopover *)owner
                             panelW:(CGFloat)panelW
                             isDark:(BOOL)isDark
{
  NSColor *ink = [YWMacTheme popoverPrimaryTextForDark:isDark];
  NSFont *boldFont = [NSFont systemFontOfSize:13.0 weight:NSFontWeightSemibold];
  NSFont *valFont = [NSFont monospacedSystemFontOfSize:11.5 weight:NSFontWeightMedium];

  NSString *hwLabel =
      [NSString stringWithFormat:@"已保护 %lu 个词 %@", (unsigned long)owner.hotwords.count,
                                 owner.hotwordDrawerOpen ? @"▾" : @"›"];
  NSButton *hwBtn = [self makeSmallButton:hwLabel
                                   target:owner
                                   action:@selector(onToggleHotwords:)
                                      tag:0];
  [stack addArrangedSubview:[self makeRowWithLeft:[self makeLabel:@"专名保护表"
                                                             font:boldFont
                                                            color:ink]
                                            right:hwBtn]];
  if (!owner.hotwordDrawerOpen)
  {
    _hotwordInput = nil;
    return;
  }

  NSView *hwWell = [[NSView alloc] initWithFrame:NSZeroRect];
  hwWell.wantsLayer = YES;
  hwWell.layer.backgroundColor = [YWMacTheme popoverWellBackgroundForDark:isDark].CGColor;
  hwWell.layer.cornerRadius = 8.0;
  hwWell.translatesAutoresizingMaskIntoConstraints = NO;
  [hwWell.widthAnchor constraintEqualToConstant:panelW - 24.0].active = YES;

  NSStackView *hwStack = [[NSStackView alloc] initWithFrame:NSZeroRect];
  hwStack.orientation = NSUserInterfaceLayoutOrientationVertical;
  hwStack.alignment = NSLayoutAttributeLeading;
  hwStack.spacing = 6.0;
  hwStack.edgeInsets = NSEdgeInsetsMake(8.0, 8.0, 8.0, 8.0);
  hwStack.translatesAutoresizingMaskIntoConstraints = NO;

  NSStackView *addRow = [[NSStackView alloc] initWithFrame:NSZeroRect];
  addRow.orientation = NSUserInterfaceLayoutOrientationHorizontal;
  addRow.spacing = 6.0;
  _hotwordInput = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, panelW - 108.0, 22)];
  _hotwordInput.identifier = @"yw.hotwordInput";
  _hotwordInput.placeholderString = @"输入专名（如 Yiwei_C）";
  _hotwordInput.controlSize = NSControlSizeSmall;
  _hotwordInput.font = [NSFont systemFontOfSize:12.0];
  _hotwordInput.target = owner;
  _hotwordInput.action = @selector(onAddHotword:);
  [_hotwordInput.widthAnchor constraintEqualToConstant:panelW - 108.0].active = YES;
  NSButton *addBtn = [self makeSmallButton:@"添加"
                                    target:owner
                                    action:@selector(onAddHotword:)
                                       tag:0];
  [addRow addArrangedSubview:_hotwordInput];
  [addRow addArrangedSubview:addBtn];
  [hwStack addArrangedSubview:addRow];

  /* YW-035: 取消 8 条展示硬上限，复用外层 NSScrollView 全量滚动展示并支持逐条删除 */
  for (NSUInteger i = 0; i < owner.hotwords.count; i++)
  {
    NSString *w = owner.hotwords[i];
    NSButton *delBtn = [self makeSmallButton:@"删除"
                                      target:owner
                                      action:@selector(onDeleteHotword:)
                                         tag:(NSInteger)i];
    delBtn.identifier = [NSString stringWithFormat:@"yw.hotwordDelete.%lu", (unsigned long)i];
    NSStackView *wRow = [[NSStackView alloc] initWithFrame:NSZeroRect];
    wRow.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    [wRow.widthAnchor constraintEqualToConstant:panelW - 40.0].active = YES;
    NSTextField *wLbl = [self makeLabel:w font:valFont color:ink];
    wLbl.identifier = [NSString stringWithFormat:@"yw.hotwordItem.%lu", (unsigned long)i];
    [wLbl setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
                                   forOrientation:NSLayoutConstraintOrientationHorizontal];
    [wRow addArrangedSubview:wLbl];
    NSView *sp = [[NSView alloc] initWithFrame:NSZeroRect];
    [sp setContentHuggingPriority:NSLayoutPriorityDefaultLow - 10.0
                   forOrientation:NSLayoutConstraintOrientationHorizontal];
    [wRow addArrangedSubview:sp];
    [wRow addArrangedSubview:delBtn];
    [hwStack addArrangedSubview:wRow];
  }

  [hwWell addSubview:hwStack];
  [NSLayoutConstraint activateConstraints:@[
    [hwStack.topAnchor constraintEqualToAnchor:hwWell.topAnchor],
    [hwStack.bottomAnchor constraintEqualToAnchor:hwWell.bottomAnchor],
    [hwStack.leadingAnchor constraintEqualToAnchor:hwWell.leadingAnchor],
    [hwStack.trailingAnchor constraintEqualToAnchor:hwWell.trailingAnchor]
  ]];
  [stack addArrangedSubview:hwWell];
}

- (void)appendExpandedAdvancedSectionToStack:(NSStackView *)stack
                                       owner:(YWMacStatusPopover *)owner
                                      panelW:(CGFloat)panelW
                                      isDark:(BOOL)isDark
{
  NSColor *ink = [YWMacTheme popoverPrimaryTextForDark:isDark];
  NSColor *ink2 = [YWMacTheme popoverSecondaryTextForDark:isDark];
  NSFont *boldFont = [NSFont systemFontOfSize:13.0 weight:NSFontWeightSemibold];
  NSFont *subFont = [NSFont systemFontOfSize:11.0];
  NSFont *valFont = [NSFont monospacedSystemFontOfSize:11.5 weight:NSFontWeightMedium];

  NSView *modelWell = [[NSView alloc] initWithFrame:NSZeroRect];
  modelWell.wantsLayer = YES;
  modelWell.layer.backgroundColor = [YWMacTheme popoverWellBackgroundForDark:isDark].CGColor;
  modelWell.layer.cornerRadius = 8.0;
  modelWell.translatesAutoresizingMaskIntoConstraints = NO;
  [modelWell.widthAnchor constraintEqualToConstant:panelW - 24.0].active = YES;

  NSStackView *mStack = [[NSStackView alloc] initWithFrame:NSZeroRect];
  mStack.orientation = NSUserInterfaceLayoutOrientationVertical;
  mStack.alignment = NSLayoutAttributeLeading;
  mStack.spacing = 6.0;
  mStack.edgeInsets = NSEdgeInsetsMake(8.0, 8.0, 8.0, 8.0);
  mStack.translatesAutoresizingMaskIntoConstraints = NO;

  [mStack addArrangedSubview:[self makeLabel:@"模型安全管理（仅 .onnx + SHA-256）"
                                        font:subFont
                                       color:ink2]];

  NSInteger primaryIdx = [owner primaryAsrModelIndex];
  YWMacModelItem *primaryModel =
      (primaryIdx >= 0 && (NSUInteger)primaryIdx < owner.snapshot.models.count)
          ? owner.snapshot.models[(NSUInteger)primaryIdx]
          : nil;
  BOOL qwenReady = yw_mac_probe_qwen3_asr_ready(owner.snapshot.modelDir);
  BOOL svReady = (!qwenReady) && yw_mac_probe_sensevoice_asr_ready(owner.snapshot.modelDir);
  BOOL isDownloading = (primaryModel != nil &&
                        (primaryModel.state == YWMacModelStateDownloading ||
                         primaryModel.state == YWMacModelStateVerifying));
  BOOL isTampered = (primaryModel != nil &&
                     (primaryModel.state == YWMacModelStateTampered ||
                      primaryModel.errCode == YW_ERR_MODEL_TAMPERED));
  BOOL daemonReady = (primaryIdx >= 0 && primaryModel != nil &&
                      (primaryModel.state == YWMacModelStateStandby ||
                       primaryModel.state == YWMacModelStateLoaded));
  BOOL localReady = (!isDownloading && !isTampered && (qwenReady || svReady || daemonReady));

  NSString *modelTitle = svReady ? @"端到端离线语音（SenseVoice-Small INT8）"
                                 : @"端到端离线语音（Qwen3-ASR-0.6B INT8）";
  NSString *modelSub = @"未下载 · 941 MB";
  NSColor *modelSubColor = ink2;
  double dlProgress = 0.0;
  if (isDownloading)
  {
    if (primaryModel.state == YWMacModelStateVerifying)
    {
      modelSub = @"正在校验 SHA-256…";
      dlProgress = 1.0;
    }
    else
    {
      unsigned int pct = 0u;
      if (primaryModel.totalBytes > 0u)
      {
        uint64_t capped = MIN(primaryModel.doneBytes, primaryModel.totalBytes);
        pct = (unsigned int)((capped * 100u) / primaryModel.totalBytes);
        dlProgress = (double)capped / (double)primaryModel.totalBytes;
      }
      modelSub = [NSString stringWithFormat:@"正在下载 · %u%%", pct];
    }
    modelSubColor = [YWMacTheme reedGoldColor];
  }
  else if (isTampered)
  {
    modelSub = @"校验失败已拦截 · 请重新下载";
    modelSubColor = [YWMacTheme alertRedColorForDark:isDark];
    dlProgress = 1.0;
  }
  else if (localReady)
  {
    if (qwenReady)
    {
      modelSub = @"已就绪 · 941 MB";
    }
    else if (svReady)
    {
      modelSub = @"已就绪 · 228 MB";
    }
    else if (primaryModel != nil && primaryModel.totalBytes > 0u)
    {
      unsigned long long mb =
          (unsigned long long)((primaryModel.totalBytes + 524288u) / 1048576u);
      modelSub = [NSString stringWithFormat:@"已就绪 · %llu MB", (mb > 0u ? mb : 1u)];
    }
    else
    {
      modelSub = @"已就绪";
    }
    modelSubColor = [YWMacTheme reedGoldColor];
  }

  NSStackView *mInfo = [[NSStackView alloc] initWithFrame:NSZeroRect];
  mInfo.orientation = NSUserInterfaceLayoutOrientationVertical;
  mInfo.alignment = NSLayoutAttributeLeading;
  mInfo.spacing = 1.0;
  NSTextField *mTitleLbl = [self makeLabel:modelTitle font:valFont color:ink];
  [mTitleLbl setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
                                      forOrientation:NSLayoutConstraintOrientationHorizontal];
  NSTextField *mSubLbl = [self makeLabel:modelSub font:subFont color:modelSubColor];
  mSubLbl.identifier = @"yw.modelStatusLabel";
  [mSubLbl setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
                                    forOrientation:NSLayoutConstraintOrientationHorizontal];
  [mInfo addArrangedSubview:mTitleLbl];
  [mInfo addArrangedSubview:mSubLbl];

  NSButton *modelActionBtn = nil;
  if (isDownloading)
  {
    modelActionBtn = [self makeSmallButton:@"取消"
                                    target:owner
                                    action:@selector(onCancelModel:)
                                       tag:primaryIdx];
    modelActionBtn.identifier = @"yw.modelCancelBtn";
    modelActionBtn.toolTip = @"取消当前模型下载";
  }
  else if (localReady)
  {
    modelActionBtn = [self makeSmallButton:@"删除"
                                    target:owner
                                    action:@selector(onDeleteModel:)
                                       tag:primaryIdx];
    modelActionBtn.identifier = @"yw.modelDeleteBtn";
    modelActionBtn.toolTip = @"删除本地语音模型释放磁盘空间";
  }
  else
  {
    modelActionBtn = [self makeSmallButton:@"下载"
                                    target:owner
                                    action:@selector(onDownloadModel:)
                                       tag:primaryIdx];
    modelActionBtn.identifier = @"yw.modelDownloadBtn";
    modelActionBtn.toolTip = @"下载离线语音模型";
  }

  NSStackView *mRow = [[NSStackView alloc] initWithFrame:NSZeroRect];
  mRow.orientation = NSUserInterfaceLayoutOrientationHorizontal;
  mRow.alignment = NSLayoutAttributeCenterY;
  [mRow.widthAnchor constraintEqualToConstant:panelW - 40.0].active = YES;
  [mRow addArrangedSubview:mInfo];
  NSView *sp = [[NSView alloc] initWithFrame:NSZeroRect];
  [sp setContentHuggingPriority:NSLayoutPriorityDefaultLow - 10.0
                 forOrientation:NSLayoutConstraintOrientationHorizontal];
  [mRow addArrangedSubview:sp];
  [mRow addArrangedSubview:modelActionBtn];
  [mStack addArrangedSubview:mRow];

  if (isDownloading || isTampered)
  {
    YWMacProgressBar *progBar =
        [[YWMacProgressBar alloc] initWithFrame:NSMakeRect(0.0, 0.0, panelW - 40.0, 4.0)];
    progBar.identifier = @"yw.modelProgressBar";
    progBar.progress = dlProgress;
    progBar.isError = isTampered;
    progBar.translatesAutoresizingMaskIntoConstraints = NO;
    [progBar.widthAnchor constraintEqualToConstant:panelW - 40.0].active = YES;
    [progBar.heightAnchor constraintEqualToConstant:4.0].active = YES;
    [mStack addArrangedSubview:progBar];
  }

  if (owner.tamperWarningText.length > 0)
  {
    NSTextField *warnLbl = [self makeLabel:owner.tamperWarningText
                                      font:subFont
                                     color:[YWMacTheme alertRedColorForDark:isDark]];
    warnLbl.maximumNumberOfLines = 3;
    warnLbl.lineBreakMode = NSLineBreakByWordWrapping;
    warnLbl.preferredMaxLayoutWidth = panelW - 40.0;
    [mStack addArrangedSubview:warnLbl];
  }

  [modelWell addSubview:mStack];
  [NSLayoutConstraint activateConstraints:@[
    [mStack.topAnchor constraintEqualToAnchor:modelWell.topAnchor],
    [mStack.bottomAnchor constraintEqualToAnchor:modelWell.bottomAnchor],
    [mStack.leadingAnchor constraintEqualToAnchor:modelWell.leadingAnchor],
    [mStack.trailingAnchor constraintEqualToAnchor:modelWell.trailingAnchor]
  ]];
  [stack addArrangedSubview:modelWell];

  /* YW-037: 远端/局域网自定义语音识别配置入口 */
  NSStackView *rasrText = [[NSStackView alloc] initWithFrame:NSZeroRect];
  rasrText.orientation = NSUserInterfaceLayoutOrientationVertical;
  rasrText.alignment = NSLayoutAttributeLeading;
  rasrText.spacing = 1.0;
  [rasrText addArrangedSubview:[self makeLabel:@"远端/局域网语音识别" font:boldFont color:ink]];
  BOOL rasrEnabled = owner.isRemoteAsrEnabled;
  NSTextField *rasrSub = [self makeLabel:owner.remoteAsrSummaryText
                                    font:subFont
                                   color:(rasrEnabled ? [YWMacTheme reedGoldColor] : ink2)];
  rasrSub.identifier = @"yw.remoteAsrSummary";
  [rasrSub setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
                                    forOrientation:NSLayoutConstraintOrientationHorizontal];
  [rasrText addArrangedSubview:rasrSub];
  NSButton *rasrBtn = [self makeSmallButton:@"配置…"
                                     target:owner
                                     action:@selector(onOpenRemoteAsr:)
                                        tag:0];
  rasrBtn.identifier = @"yw.remoteAsrConfigBtn";
  [stack addArrangedSubview:[self makeRowWithLeft:rasrText right:rasrBtn]];

  /* 词库模式 + 空闲卸载 */
  NSString *dictStr =
      (owner.snapshot.dictKind == YWMacDictKindLarge) ? @"大词库" : @"内置 6.5 万词";
  NSButton *dictBtn = [self makeSmallButton:dictStr
                                     target:owner
                                     action:@selector(onToggleDict:)
                                        tag:0];
  [stack addArrangedSubview:[self makeRowWithLeft:[self makeLabel:@"词库模式"
                                                             font:boldFont
                                                            color:ink]
                                            right:dictBtn]];

  NSButton *idleBtn =
      [self makeSmallButton:[NSString stringWithFormat:@"%u 分钟", (unsigned)owner.snapshot.idleMin]
                     target:owner
                     action:@selector(onCycleIdleMin:)
                        tag:0];
  [stack addArrangedSubview:[self makeRowWithLeft:[self makeLabel:@"空闲自动卸载"
                                                             font:boldFont
                                                            color:ink]
                                            right:idleBtn]];

  /* 检查更新行（含手动刷新 ↻ 与下载安装入口） */
  NSStackView *updText = [[NSStackView alloc] initWithFrame:NSZeroRect];
  updText.orientation = NSUserInterfaceLayoutOrientationVertical;
  updText.alignment = NSLayoutAttributeLeading;
  updText.spacing = 1.0;
  [updText addArrangedSubview:[self makeLabel:@"检查更新（GitHub）" font:boldFont color:ink]];
  NSString *updSub = @"已是最新版本";
  if (owner.updaterInfo.state == YWMacUpdaterStateChecking)
  {
    updSub = @"正在检查新版本…";
  }
  else if (owner.updaterInfo.state == YWMacUpdaterStateAvailable)
  {
    updSub = [NSString stringWithFormat:@"发现新版本 %@", owner.updaterInfo.remoteVersion ?: @""];
  }
  else if (owner.updaterInfo.state == YWMacUpdaterStateDownloading)
  {
    updSub = @"正在下载并验签…";
  }
  else if (owner.updaterInfo.state == YWMacUpdaterStateReadyToApply)
  {
    updSub = [NSString stringWithFormat:@"%@ 已验签就绪", owner.updaterInfo.remoteVersion ?: @""];
  }
  else if (owner.updaterInfo.state == YWMacUpdaterStateError)
  {
    updSub = (owner.updaterInfo.errCode == YW_ERR_UPD_SIGNATURE) ? @"更新签名校验失败（已拒装）"
                                                                 : @"检查更新失败";
  }
  NSColor *updColor = (owner.updaterInfo.state == YWMacUpdaterStateError)
                          ? [YWMacTheme alertRedColorForDark:isDark]
                          : ((owner.updaterInfo.state == YWMacUpdaterStateAvailable ||
                              owner.updaterInfo.state == YWMacUpdaterStateReadyToApply)
                                 ? [YWMacTheme updateBlueColorForDark:isDark]
                                 : ink2);
  [updText addArrangedSubview:[self makeLabel:updSub font:subFont color:updColor]];

  NSStackView *updBtns = [[NSStackView alloc] initWithFrame:NSZeroRect];
  updBtns.orientation = NSUserInterfaceLayoutOrientationHorizontal;
  updBtns.spacing = 4.0;
  if (owner.updaterInfo.state == YWMacUpdaterStateAvailable)
  {
    [updBtns addArrangedSubview:[self makeSmallButton:@"下载"
                                               target:owner
                                               action:@selector(onDownloadUpdate:)
                                                  tag:0]];
  }
  else if (owner.updaterInfo.state == YWMacUpdaterStateReadyToApply)
  {
    [updBtns addArrangedSubview:[self makeSmallButton:@"安装重启"
                                               target:owner
                                               action:@selector(onApplyUpdate:)
                                                  tag:0]];
  }
  NSButton *refreshBtn = [self makeSmallButton:@"↻"
                                        target:owner
                                        action:@selector(onRefreshUpdate:)
                                           tag:0];
  refreshBtn.toolTip = @"手动检查 GitHub Releases 更新";
  [updBtns addArrangedSubview:refreshBtn];
  [stack addArrangedSubview:[self makeRowWithLeft:updText right:updBtns]];
}

- (void)rebuildUI
{
  YWMacStatusPopover *owner = self.owner;
  if (owner == nil || self.view == nil)
  {
    return;
  }
  NSString *savedHotwordDraft = @"";
  BOOL hotwordWasFocused = NO;
  NSRange savedSelection = NSMakeRange(NSNotFound, 0);
  NSWindow *hostWindow = nil;
  [self captureHotwordDraft:&savedHotwordDraft
                 wasFocused:&hotwordWasFocused
                  selection:&savedSelection
                 hostWindow:&hostWindow];

  CGFloat panelW = [self effectiveWidth];
  BOOL isDark = yw_mac_is_dark_appearance();
  NSColor *ink = [YWMacTheme popoverPrimaryTextForDark:isDark];
  NSColor *ink2 = [YWMacTheme popoverSecondaryTextForDark:isDark];
  NSFont *boldFont = [NSFont systemFontOfSize:13.0 weight:NSFontWeightSemibold];
  NSFont *subFont = [NSFont systemFontOfSize:11.0];

  self.view.layer.backgroundColor = [YWMacTheme popoverBackgroundForDark:isDark].CGColor;

  NSStackView *stack = [[NSStackView alloc] initWithFrame:NSZeroRect];
  stack.orientation = NSUserInterfaceLayoutOrientationVertical;
  stack.alignment = NSLayoutAttributeLeading;
  stack.spacing = 8.0;
  stack.edgeInsets = NSEdgeInsetsMake(12.0, 12.0, 12.0, 12.0);
  stack.translatesAutoresizingMaskIntoConstraints = NO;

  [self appendHeaderSectionToStack:stack owner:owner isDark:isDark];
  [stack addArrangedSubview:[self makeSeparator:isDark]];
  [self appendVoiceSettingsToStack:stack owner:owner isDark:isDark];
  [self appendHotwordSectionToStack:stack owner:owner panelW:panelW isDark:isDark];
  [stack addArrangedSubview:[self makeSeparator:isDark]];

  /* 6. 就地「展开」行（带角标点：安全红点优先于更新蓝点） */
  NSStackView *expLeft = [[NSStackView alloc] initWithFrame:NSZeroRect];
  expLeft.orientation = NSUserInterfaceLayoutOrientationHorizontal;
  expLeft.alignment = NSLayoutAttributeCenterY;
  expLeft.spacing = 6.0;
  [expLeft addArrangedSubview:[self makeLabel:(owner.expanded ? @"收起进阶" : @"展开")
                                         font:boldFont
                                        color:ink]];
  yw_mac_badge_state_st bState = owner.currentBadgeState;
  if (bState.dotBadge != YWMacBadgeKindNone)
  {
    YWMacDotView *dot = [[YWMacDotView alloc] initWithFrame:NSMakeRect(0, 0, 6.0, 6.0)];
    dot.translatesAutoresizingMaskIntoConstraints = NO;
    [dot.widthAnchor constraintEqualToConstant:6.0].active = YES;
    [dot.heightAnchor constraintEqualToConstant:6.0].active = YES;
    dot.dotColor = (bState.dotBadge == YWMacBadgeKindSecurityAlert)
                       ? [YWMacTheme alertRedColorForDark:isDark]
                       : [YWMacTheme updateBlueColorForDark:isDark];
    [expLeft addArrangedSubview:dot];
  }
  NSButton *expBtn = [self makeSmallButton:(owner.expanded ? @"收起 ▴" : @"模型与更新 ▾")
                                    target:owner
                                    action:@selector(onToggleExpand:)
                                       tag:0];
  [stack addArrangedSubview:[self makeRowWithLeft:expLeft right:expBtn]];

  if (owner.expanded)
  {
    [self appendExpandedAdvancedSectionToStack:stack owner:owner panelW:panelW isDark:isDark];
  }

  [stack addArrangedSubview:[self makeSeparator:isDark]];

  /* 8. 底部版本信息与关闭按钮 */
  NSButton *closeBtn = [self makeSmallButton:@"关闭"
                                      target:owner
                                      action:@selector(onCloseSettingsWindow:)
                                         tag:0];
  NSString *appVer = NSBundle.mainBundle.infoDictionary[@"CFBundleShortVersionString"];
  if (![appVer isKindOfClass:[NSString class]] || appVer.length == 0)
  {
    appVer = @"0.2.0";
  }
  NSString *verFooter = [NSString stringWithFormat:@"%@ · Apache-2.0 · 100%% 本地离线", appVer];
  [stack addArrangedSubview:[self makeRowWithLeft:[self makeLabel:verFooter
                                                             font:subFont
                                                            color:ink2]
                                            right:closeBtn]];

  BOOL hadDocView = (_scrollView.documentView != nil);
  NSPoint prevScrollOrigin = _scrollView.contentView.bounds.origin;

  _rootStack = stack;
  YWMacFlippedDocView *docView =
      [[YWMacFlippedDocView alloc] initWithFrame:NSMakeRect(0, 0, panelW, 10)];
  [docView addSubview:stack];
  [NSLayoutConstraint activateConstraints:@[
    [stack.topAnchor constraintEqualToAnchor:docView.topAnchor],
    [stack.leadingAnchor constraintEqualToAnchor:docView.leadingAnchor],
    [stack.trailingAnchor constraintEqualToAnchor:docView.trailingAnchor],
    [stack.bottomAnchor constraintEqualToAnchor:docView.bottomAnchor]
  ]];
  [docView layoutSubtreeIfNeeded];
  CGFloat totalH = stack.fittingSize.height;
  CGFloat h = MIN(620.0, MAX(240.0, totalH));
  docView.frame = NSMakeRect(0, 0, panelW, totalH);
  _scrollView.documentView = docView;
  [self restoreHotwordDraft:savedHotwordDraft
                 wasFocused:hotwordWasFocused
                  selection:savedSelection
                 hostWindow:hostWindow];
  owner.popover.contentSize = NSMakeSize(YW_MAC_POPOVER_WIDTH, MIN(560.0, h));
  [owner updateSettingsWindowContentHeight:h isDark:isDark];
  if (hadDocView)
  {
    CGFloat maxScrollY = MAX(0.0, totalH - h);
    CGFloat clampedY = MIN(maxScrollY, MAX(0.0, prevScrollOrigin.y));
    [_scrollView.contentView scrollToPoint:NSMakePoint(0.0, clampedY)];
    [_scrollView reflectScrolledClipView:_scrollView.contentView];
  }
}

- (NSString *)currentHotwordInputText
{
  if (_hotwordInput == nil)
  {
    return @"";
  }
  NSText *editor = [_hotwordInput currentEditor];
  if (editor != nil && editor.string != nil)
  {
    return [editor.string copy];
  }
  return _hotwordInput.stringValue ?: @"";
}

- (void)clearHotwordInput
{
  if (_hotwordInput != nil)
  {
    NSText *editor = [_hotwordInput currentEditor];
    if (editor != nil)
    {
      editor.string = @"";
    }
    _hotwordInput.stringValue = @"";
  }
}

- (void)focusHotwordInputInWindow:(nullable NSWindow *)window
{
  if (_hotwordInput != nil && window != nil)
  {
    [window makeFirstResponder:_hotwordInput];
  }
}

@end
