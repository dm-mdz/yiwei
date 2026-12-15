/**
 ******************************************************************************
 * @file    yw_mac_p2_panel.m
 * @brief   macOS 300px 宣纸白单列竖向统一面板与实心单色剪影拓扑图实现（0 Swift，0 手写 TLV）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#import "yw_mac_p2_panel.h"
#import "yw_mac_theme.h"
#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>
#include <math.h>

/* ==================== 300px 非激活浮动面板子类（支持 Esc 与 ⌘V 发文件） ==================== */

@interface YWMacUnifiedWindow : NSPanel
@property(nonatomic, copy, nullable) BOOL (^onCommandV)(void);
@property(nonatomic, copy, nullable) void (^onEscape)(void);
@end

@implementation YWMacUnifiedWindow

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
  if (self.onEscape != nil)
  {
    self.onEscape();
  }
  else
  {
    [self orderOut:nil];
  }
}

- (BOOL)performKeyEquivalent:(NSEvent *)event
{
  NSEventModifierFlags mods = event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
  if ((mods == NSEventModifierFlagCommand) &&
      [[event.charactersIgnoringModifiers lowercaseString] isEqualToString:@"v"])
  {
    if (self.onCommandV != nil && self.onCommandV())
    {
      return YES;
    }
  }
  return [super performKeyEquivalent:event];
}

@end

/* ==================== 300px 单列竖向统一面板 ==================== */

static void yw_mac_run_on_main_modal_safe(dispatch_block_t block)
{
  CFRunLoopRef mainRl = CFRunLoopGetMain();
  NSArray<NSRunLoopMode> *modes =
      @[ NSDefaultRunLoopMode, NSRunLoopCommonModes, NSModalPanelRunLoopMode ];
  CFRunLoopPerformBlock(mainRl, (__bridge CFTypeRef)modes, block);
  CFRunLoopWakeUp(mainRl);
}

static void yw_mac_run_on_main_default_mode(dispatch_block_t block)
{
  CFRunLoopRef mainRl = CFRunLoopGetMain();
  CFRunLoopPerformBlock(mainRl, kCFRunLoopDefaultMode, block);
  CFRunLoopWakeUp(mainRl);
}

static NSView *yw_make_sep(BOOL dark)
{
  NSView *v = [[NSView alloc] initWithFrame:NSMakeRect(0.0, 0.0, 268.0, 1.0)];
  v.wantsLayer = YES;
  v.layer.backgroundColor = [YWMacTheme popoverLineForDark:dark].CGColor;
  [v.heightAnchor constraintEqualToConstant:1.0].active = YES;
  return v;
}

@implementation YWMacUnifiedPanel
{
  YWMacUnifiedWindow *_panel;
  NSView *_rootView;
  NSStackView *_stack;
  NSMutableArray<YWMacSharePeer *> *_peers;
  NSMutableArray<YWMacShareFound *> *_foundPeers;
  NSMutableArray<YWMacShareJob *> *_jobs;
  NSString *_selectedPeerId;
  NSString *_capHkErrHint;
  NSString *_autostartErr;
  BOOL _capsJustOff;
  id _capHkMonitor;
  NSAlert *_activeAskAlert;
  NSString *_activeAskPeerId;
  NSWindow *_activeAskWindow;
  NSMutableArray<NSDictionary<NSString *, NSString *> *> *_pendingAskQueue;
  BOOL _askDrainScheduled;
}

+ (instancetype)sharedPanel
{
  static YWMacUnifiedPanel *s_shared = nil;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    YWMacUdsClient *c = [[YWMacUdsClient alloc] initWithEndpoint:yw_mac_tools_ipc_endpoint()
                                                            role:YW_CLIENT_ROLE_TRAY_PANEL];
    c.autoLaunchDaemon = YES;
    c.isToolsDaemon = YES;
    [c startAsyncNotifyMonitor];
    s_shared = [[YWMacUnifiedPanel alloc] initWithClient:c];
  });
  return s_shared;
}

- (instancetype)initWithClient:(YWMacUdsClient *)client
{
  self = [super init];
  if (self != nil)
  {
    _client = client;
    _bridge = [[YWMacP2Bridge alloc] init];
    _peers = [NSMutableArray array];
    _foundPeers = [NSMutableArray array];
    _jobs = [NSMutableArray array];
    _pendingAskQueue = [NSMutableArray array];
    memset(&_p2State, 0, sizeof(_p2State));
    _p2State.u8Flags = (uint8_t)(YW_P2_CFG_FLAG_CAP_ENABLED | YW_P2_CFG_FLAG_SHARE_TAKE_BACK |
                                 YW_P2_CFG_FLAG_SHARE_EDGE_GUARD);
    strlcpy(_p2State.acCapHotkey, "shift+ctrl+a", sizeof(_p2State.acCapHotkey));
    strlcpy(_p2State.acCapSaveDir, "~/Desktop", sizeof(_p2State.acCapSaveDir));
    strlcpy(_p2State.acShareRecvDir, "~/Downloads/一苇", sizeof(_p2State.acShareRecvDir));

    /* 默认展示本机卡片（未连 share_d 时仍保证小图结构完整） */
    [self ensureDefaultSelfPeer];

    _mapView = [[YWMacShareMapView alloc] initWithFrame:NSMakeRect(0.0, 0.0, 264.0, 74.0)];
    __weak YWMacUnifiedPanel *weakSelf = self;
    _mapView.onSelectPeer = ^(NSString *peerId) {
      YWMacUnifiedPanel *s = weakSelf;
      if (s == nil)
      {
        return;
      }
      s->_selectedPeerId = [peerId copy];
      [s rebuildUI];
    };
    _mapView.onDropFiles = ^(NSString *peerId, NSArray<NSString *> *paths) {
      [weakSelf sendFiles:paths toPeer:peerId];
    };
    _mapView.onRequestSendFile = ^(NSString *peerId) {
      [weakSelf chooseAndSendFilesToPeer:peerId];
    };
    _mapView.onRequestChooseRecvDir = ^{
      [weakSelf chooseShareRecvDir];
    };
    _mapView.onRequestForgetPeer = ^(YWMacSharePeer *peer) {
      [weakSelf confirmForgetPeer:peer];
    };
    _mapView.onMovePeer = ^(NSString *peerId, int32_t gx, int32_t gy) {
      YWMacUnifiedPanel *s = weakSelf;
      if (s == nil)
      {
        return;
      }
      [s.client p2SharePlacePeer:peerId gx:gx gy:gy];
      [s rebuildUI];
    };

    _bridge.onCaptureHotkeyFired = ^{
      [weakSelf triggerCaptureMode:YW_CAP_MODE_SHOT];
    };
    [_bridge
        installWakeObserverWithClient:_client
                        enabledLookup:^BOOL {
                          YWMacUnifiedPanel *s = weakSelf;
                          return (s != nil) &&
                                 ((s->_p2State.u8Flags & YW_P2_CFG_FLAG_SYS_CAPS_NODELAY) != 0);
                        }];

    [_client addObserver:self];
    [self buildPanelWindow];
    [self rebuildUI];
  }
  return self;
}

- (void)dealloc
{
  [self stopRecordingCaptureHotkey];
  [_bridge setClipMonitorEnabled:NO handler:nil];
  [_bridge suspendCaptureHotkey];
  [_bridge removeWakeObserver];
  [_client removeObserver:self];
}

- (void)syncClipMonitorState
{
  BOOL shareOn = ((_p2State.u8Flags & YW_P2_CFG_FLAG_SHARE_ENABLED) != 0);
  BOOL kmOn = ((_p2State.u8Flags & YW_P2_CFG_FLAG_SHARE_KM) != 0);
  if (!(shareOn && kmOn))
  {
    [_bridge setClipMonitorEnabled:NO handler:nil];
    return;
  }
  __weak YWMacUnifiedPanel *weakSelf = self;
  [_bridge setClipMonitorEnabled:YES
                         handler:^(uint8_t kind, uint32_t fileCount, NSData *data,
                                   uint64_t totalBytes) {
                           YWMacUnifiedPanel *s = weakSelf;
                           if (s == nil || data.length == 0u)
                           {
                             return;
                           }
                           [s.client p2ShareClipPushKind:kind
                                                    back:0u
                                               fileCount:fileCount
                                                    data:data
                                              totalBytes:(totalBytes > 0u ? totalBytes
                                                                          : (uint64_t)data.length)
                                               outClipNo:NULL];
                         }];
}

- (CGFloat)panelWidth
{
  return YW_MAC_UNIFIED_PANEL_WIDTH;
}

- (BOOL)isVisible
{
  return _panel.isVisible;
}

- (BOOL)isPinned
{
  return _selectedPeerId.length > 0;
}

- (NSArray<YWMacSharePeer *> *)peers
{
  return [_peers copy];
}

- (NSArray<YWMacShareFound *> *)foundPeers
{
  return [_foundPeers copy];
}

- (NSArray<YWMacShareJob *> *)jobs
{
  return [_jobs copy];
}

- (NSString *)activeAskPeerId
{
  return [_activeAskPeerId copy];
}

- (NSUInteger)pendingAskCount
{
  return _pendingAskQueue.count;
}

- (void)scheduleDrainPendingAsks
{
  if (_askDrainScheduled || _activeAskAlert != nil || _pendingAskQueue.count == 0u)
  {
    return;
  }
  _askDrainScheduled = YES;
  __weak YWMacUnifiedPanel *weakSelf = self;
  yw_mac_run_on_main_default_mode(^{
    [weakSelf drainPendingAsks];
  });
}

- (void)drainPendingAsks
{
  _askDrainScheduled = NO;
  if (_activeAskAlert != nil || _pendingAskQueue.count == 0u)
  {
    return;
  }
  NSDictionary<NSString *, NSString *> *entry = _pendingAskQueue.firstObject;
  [_pendingAskQueue removeObjectAtIndex:0u];
  NSString *pid = entry[@"id"] ?: @"";
  NSString *pname = entry[@"name"] ?: @"";

  _activeAskPeerId = [pid copy];
  NSAlert *al = [[NSAlert alloc] init];
  al.messageText = [NSString stringWithFormat:@"「%@」想加入这一组", pname];
  al.informativeText = @"校验码已通过。同意后它可以共享键鼠、剪贴板和文件。";
  [al addButtonWithTitle:@"允许"];
  [al addButtonWithTitle:@"不允许"];
  _activeAskAlert = al;
  _activeAskWindow = al.window;
  [NSApp activateIgnoringOtherApps:YES];
  NSModalResponse resp = [al runModal];
  if (_activeAskAlert == al)
  {
    _activeAskAlert = nil;
    _activeAskWindow = nil;
  }
  if (_activeAskPeerId != nil && [_activeAskPeerId isEqualToString:pid])
  {
    [_client p2ShareConfirmPeer:pid allow:(resp == NSAlertFirstButtonReturn)];
    _activeAskPeerId = nil;
  }
  if (_pendingAskQueue.count > 0u)
  {
    [self scheduleDrainPendingAsks];
  }
}

- (void)ensureDefaultSelfPeer
{
  if (_peers.count == 0)
  {
    YWMacSharePeer *me = [[YWMacSharePeer alloc] init];
    me.peerId = @"self";
    me.name = [[NSHost currentHost] localizedName] ?: @"这台";
    me.osKind = 1u;
    me.online = YES;
    me.isSelf = YES;
    me.gx = 0;
    me.gy = 0;
    [_peers addObject:me];
  }
}

- (void)buildPanelWindow
{
  NSWindowStyleMask mask = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                           NSWindowStyleMaskFullSizeContentView |
                           NSWindowStyleMaskNonactivatingPanel;
  _panel = [[YWMacUnifiedWindow alloc]
      initWithContentRect:NSMakeRect(0.0, 0.0, YW_MAC_UNIFIED_PANEL_WIDTH, 420.0)
                styleMask:mask
                  backing:NSBackingStoreBuffered
                    defer:YES];
  _panel.titleVisibility = NSWindowTitleHidden;
  _panel.titlebarAppearsTransparent = YES;
  _panel.floatingPanel = YES;
  _panel.becomesKeyOnlyIfNeeded = NO;
  _panel.hidesOnDeactivate = NO;
  _panel.releasedWhenClosed = NO;
  _panel.level = NSFloatingWindowLevel;
  _panel.collectionBehavior =
      NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
  _panel.delegate = self;
  [_panel standardWindowButton:NSWindowCloseButton].hidden = YES;
  [_panel standardWindowButton:NSWindowMiniaturizeButton].hidden = YES;
  [_panel standardWindowButton:NSWindowZoomButton].hidden = YES;

  __weak YWMacUnifiedPanel *weakSelf = self;
  _panel.onEscape = ^{
    [weakSelf hidePanel];
  };
  _panel.onCommandV = ^BOOL {
    YWMacUnifiedPanel *s = weakSelf;
    return (s != nil)
               ? [s sendClipboardFilesToSelectedPeerFromPasteboard:[NSPasteboard generalPasteboard]]
               : NO;
  };

  _rootView =
      [[NSView alloc] initWithFrame:NSMakeRect(0.0, 0.0, YW_MAC_UNIFIED_PANEL_WIDTH, 420.0)];
  _rootView.wantsLayer = YES;
  _stack = [[NSStackView alloc] initWithFrame:_rootView.bounds];
  _stack.orientation = NSUserInterfaceLayoutOrientationVertical;
  _stack.alignment = NSLayoutAttributeLeading;
  _stack.spacing = 4.0;
  _stack.edgeInsets = NSEdgeInsetsMake(8.0, 8.0, 8.0, 8.0);
  _stack.translatesAutoresizingMaskIntoConstraints = NO;
  [_rootView addSubview:_stack];
  [NSLayoutConstraint activateConstraints:@[
    [_stack.leadingAnchor constraintEqualToAnchor:_rootView.leadingAnchor],
    [_stack.trailingAnchor constraintEqualToAnchor:_rootView.trailingAnchor],
    [_stack.topAnchor constraintEqualToAnchor:_rootView.topAnchor],
    [_stack.bottomAnchor constraintEqualToAnchor:_rootView.bottomAnchor],
  ]];
  _panel.contentView = _rootView;
}

- (void)windowDidResignKey:(NSNotification *)notification
{
  (void)notification;
  /* 选中某台电脑时固定面板（点别处不收起），未选中时失焦自动收起 */
  if (!self.isPinned && !_recordingCaptureHotkey && _activeAskWindow == nil)
  {
    [self hidePanel];
  }
}

- (void)showAnchoredToStatusButton:(nullable NSStatusBarButton *)button
{
  [self refreshFromDaemon];
  [self rebuildUI];
  NSRect f = _panel.frame;
  f.size.width = YW_MAC_UNIFIED_PANEL_WIDTH;
  NSScreen *scr =
      (button != nil && button.window != nil) ? button.window.screen : [NSScreen mainScreen];
  if (scr == nil)
  {
    scr = [NSScreen mainScreen];
  }
  if (scr != nil)
  {
    NSRect vis = scr.visibleFrame;
    if (button != nil && button.window != nil)
    {
      NSRect btnFrame = [button.window convertRectToScreen:[button convertRect:button.bounds
                                                                        toView:nil]];
      f.origin.x = round(NSMidX(btnFrame) - f.size.width / 2.0);
      f.origin.y = NSMinY(btnFrame) - f.size.height - 4.0;
    }
    else
    {
      f.origin.x = NSMaxX(vis) - f.size.width - 14.0;
      f.origin.y = NSMaxY(vis) - f.size.height - 8.0;
    }
    if (f.origin.x + f.size.width > NSMaxX(vis) - 8.0)
    {
      f.origin.x = NSMaxX(vis) - f.size.width - 8.0;
    }
    if (f.origin.x < NSMinX(vis) + 8.0)
    {
      f.origin.x = NSMinX(vis) + 8.0;
    }
    if (f.origin.y < NSMinY(vis) + 8.0)
    {
      f.origin.y = NSMinY(vis) + 8.0;
    }
    [_panel setFrame:f display:YES];
  }
  [NSApp activateIgnoringOtherApps:YES];
  [_panel orderFrontRegardless];
  [_panel makeKeyAndOrderFront:nil];
}

- (void)showPanel
{
  [self showAnchoredToStatusButton:nil];
}

- (void)hidePanel
{
  [self stopRecordingCaptureHotkey];
  _selectedPeerId = nil;
  [_panel orderOut:nil];
}

- (void)toggleAnchoredToStatusButton:(nullable NSStatusBarButton *)button
{
  if (_panel.isVisible)
  {
    [self hidePanel];
  }
  else
  {
    [self showAnchoredToStatusButton:button];
  }
}

- (void)togglePanel
{
  [self toggleAnchoredToStatusButton:nil];
}

- (void)refreshAppearance
{
  [self rebuildUI];
}

- (void)setShareExpanded:(BOOL)expanded
{
  _shareExpanded = expanded;
  [self rebuildUI];
}

- (void)refreshFromDaemon
{
  yw_shell_p2_state_st st;
  NSString *snap = nil;
  if ([_client p2GetState:&st outSnapJson:&snap])
  {
    _p2State = st;
    if (snap.length > 0)
    {
      [self applySnapshotJson:snap];
    }
    BOOL capOn = ((_p2State.u8Flags & YW_P2_CFG_FLAG_CAP_ENABLED) != 0);
    NSString *hkSpec = (_p2State.acCapHotkey[0] != '\0')
                           ? [NSString stringWithUTF8String:_p2State.acCapHotkey]
                           : @"shift+ctrl+a";
    [_bridge applyCaptureHotkeySpec:hkSpec enabled:capOn];
    [self syncClipMonitorState];
  }
  [self rebuildUI];
}

- (void)applySnapshotJson:(NSString *)jsonStr
{
  if (jsonStr.length == 0)
  {
    [self ensureDefaultSelfPeer];
    return;
  }
  NSData *data = [jsonStr dataUsingEncoding:NSUTF8StringEncoding];
  id obj = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
  if (![obj isKindOfClass:[NSDictionary class]])
  {
    return;
  }
  NSDictionary *dict = (NSDictionary *)obj;
  NSString *selfId = [dict[@"self_id"] isKindOfClass:[NSString class]] ? dict[@"self_id"] : @"";
  NSString *code = [dict[@"code"] isKindOfClass:[NSString class]] ? dict[@"code"] : @"";
  if (code.length > 0)
  {
    strlcpy(_p2State.acShareCode, code.UTF8String, sizeof(_p2State.acShareCode));
  }
  NSArray *members = [dict[@"members"] isKindOfClass:[NSArray class]] ? dict[@"members"] : @[];
  [_peers removeAllObjects];
  BOOL hasSelf = NO;
  for (id item in members)
  {
    if (![item isKindOfClass:[NSDictionary class]])
    {
      continue;
    }
    NSDictionary *m = (NSDictionary *)item;
    YWMacSharePeer *p = [[YWMacSharePeer alloc] init];
    p.peerId = [m[@"id"] isKindOfClass:[NSString class]] ? m[@"id"] : @"";
    p.name = [m[@"name"] isKindOfClass:[NSString class]] ? m[@"name"] : @"电脑";
    p.ip = [m[@"ip"] isKindOfClass:[NSString class]] ? m[@"ip"] : @"";
    p.port = (uint16_t)[m[@"port"] unsignedIntValue];
    p.osKind = (uint8_t)[m[@"os"] unsignedIntValue];
    p.online = [m[@"online"] boolValue];
    p.gx = (int32_t)[m[@"gx"] intValue];
    p.gy = (int32_t)[m[@"gy"] intValue];
    p.isSelf = (selfId.length > 0 && [p.peerId isEqualToString:selfId]);
    if (p.isSelf)
    {
      hasSelf = YES;
      p.online = YES;
    }
    [_peers addObject:p];
  }
  if (!hasSelf)
  {
    YWMacSharePeer *me = [[YWMacSharePeer alloc] init];
    me.peerId = selfId.length > 0 ? selfId : @"self";
    me.name = [dict[@"name"] isKindOfClass:[NSString class]] ? dict[@"name"] : @"这台";
    me.osKind = 1u;
    me.online = YES;
    me.isSelf = YES;
    me.gx = 0;
    me.gy = 0;
    [_peers insertObject:me atIndex:0];
  }
  /* P2-3: 剔除 _foundPeers 中已入组设备，防止小红点残留 */
  NSMutableSet<NSString *> *memberIds = [NSMutableSet setWithCapacity:_peers.count];
  for (YWMacSharePeer *p in _peers)
  {
    if (p.peerId.length > 0)
    {
      [memberIds addObject:p.peerId];
    }
  }
  if (_foundPeers.count > 0 && memberIds.count > 0)
  {
    NSIndexSet *dropIdx = [_foundPeers
        indexesOfObjectsPassingTest:^BOOL(YWMacShareFound *f, NSUInteger idx, BOOL *stop) {
          (void)idx;
          (void)stop;
          return (f.peerId.length > 0 && [memberIds containsObject:f.peerId]);
        }];
    if (dropIdx.count > 0)
    {
      [_foundPeers removeObjectsAtIndexes:dropIdx];
    }
  }
  _mapView.peers = _peers;
  [_mapView setNeedsDisplay:YES];
}

/* ==================== UI 构建（1:1 对齐 300px 锁定原型） ==================== */

- (NSView *)makeSwitchRowTitle:(NSString *)title
                      subtitle:(nullable NSString *)subtitle
                            on:(BOOL)on
                        action:(SEL)action
                          dark:(BOOL)dark
{
  NSView *row = [[NSView alloc] initWithFrame:NSZeroRect];
  row.translatesAutoresizingMaskIntoConstraints = NO;
  NSTextField *t = [NSTextField labelWithString:title];
  t.font = [NSFont systemFontOfSize:13.5 weight:NSFontWeightSemibold];
  t.textColor = [YWMacTheme popoverPrimaryTextForDark:dark];

  NSStackView *txt = [[NSStackView alloc] initWithFrame:NSZeroRect];
  txt.orientation = NSUserInterfaceLayoutOrientationVertical;
  txt.alignment = NSLayoutAttributeLeading;
  txt.spacing = 1.0;
  [txt addArrangedSubview:t];
  if (subtitle.length > 0)
  {
    NSTextField *sub = [NSTextField labelWithString:subtitle];
    sub.font = [NSFont systemFontOfSize:12.0];
    sub.textColor = [YWMacTheme popoverSecondaryTextForDark:dark];
    sub.maximumNumberOfLines = 2;
    sub.preferredMaxLayoutWidth = 220.0;
    [txt addArrangedSubview:sub];
  }

  NSSwitch *sw = [[NSSwitch alloc] initWithFrame:NSZeroRect];
  sw.controlSize = NSControlSizeSmall;
  sw.state = on ? NSControlStateValueOn : NSControlStateValueOff;
  sw.target = self;
  sw.action = action;

  NSStackView *h = [NSStackView stackViewWithViews:@[ txt, sw ]];
  h.orientation = NSUserInterfaceLayoutOrientationHorizontal;
  h.alignment = NSLayoutAttributeCenterY;
  h.distribution = NSStackViewDistributionFill;
  h.edgeInsets = NSEdgeInsetsMake(5.0, 6.0, 5.0, 6.0);
  h.translatesAutoresizingMaskIntoConstraints = NO;
  [txt setContentHuggingPriority:NSLayoutPriorityDefaultLow
                  forOrientation:NSLayoutConstraintOrientationHorizontal];
  [sw setContentHuggingPriority:NSLayoutPriorityRequired
                 forOrientation:NSLayoutConstraintOrientationHorizontal];
  [row addSubview:h];
  [NSLayoutConstraint activateConstraints:@[
    [h.leadingAnchor constraintEqualToAnchor:row.leadingAnchor],
    [h.trailingAnchor constraintEqualToAnchor:row.trailingAnchor],
    [h.topAnchor constraintEqualToAnchor:row.topAnchor],
    [h.bottomAnchor constraintEqualToAnchor:row.bottomAnchor],
  ]];
  return row;
}

- (NSButton *)makeLinkButton:(NSString *)title
                      action:(SEL)action
                        dark:(BOOL)dark
                        size:(CGFloat)fontSize
{
  NSButton *b = [NSButton buttonWithTitle:title target:self action:action];
  b.bordered = NO;
  b.font = [NSFont systemFontOfSize:fontSize weight:NSFontWeightSemibold];
  b.contentTintColor = [YWMacTheme popoverPrimaryTextForDark:dark];
  return b;
}

- (NSView *)makeItemRowTitle:(NSString *)title
                      detail:(nullable NSString *)detail
                      action:(SEL)action
                      isPerm:(BOOL)isPerm
                        dark:(BOOL)dark
{
  NSButton *btn = [NSButton buttonWithTitle:@"" target:self action:action];
  btn.bordered = NO;
  btn.translatesAutoresizingMaskIntoConstraints = NO;
  [btn.heightAnchor constraintEqualToConstant:26.0].active = YES;

  NSTextField *l = [NSTextField labelWithString:title];
  l.font = [NSFont systemFontOfSize:13.0
                             weight:(isPerm ? NSFontWeightMedium : NSFontWeightRegular)];
  l.textColor =
      isPerm ? [YWMacTheme alertRedColorForDark:dark] : [YWMacTheme popoverPrimaryTextForDark:dark];

  NSTextField *r = [NSTextField labelWithString:(detail ?: @"")];
  r.font = [NSFont systemFontOfSize:12.5
                             weight:(isPerm ? NSFontWeightSemibold : NSFontWeightRegular)];
  r.textColor = isPerm ? [YWMacTheme updateBlueColorForDark:dark]
                       : [YWMacTheme popoverSecondaryTextForDark:dark];
  r.alignment = NSTextAlignmentRight;
  r.lineBreakMode = NSLineBreakByTruncatingMiddle;

  NSStackView *h = [NSStackView stackViewWithViews:@[ l, r ]];
  h.orientation = NSUserInterfaceLayoutOrientationHorizontal;
  h.alignment = NSLayoutAttributeCenterY;
  h.edgeInsets = NSEdgeInsetsMake(3.0, 6.0, 3.0, 6.0);
  h.translatesAutoresizingMaskIntoConstraints = NO;
  [l setContentHuggingPriority:NSLayoutPriorityDefaultHigh
                forOrientation:NSLayoutConstraintOrientationHorizontal];
  [r setContentHuggingPriority:NSLayoutPriorityDefaultLow
                forOrientation:NSLayoutConstraintOrientationHorizontal];
  [btn addSubview:h];
  [NSLayoutConstraint activateConstraints:@[
    [h.leadingAnchor constraintEqualToAnchor:btn.leadingAnchor],
    [h.trailingAnchor constraintEqualToAnchor:btn.trailingAnchor],
    [h.topAnchor constraintEqualToAnchor:btn.topAnchor],
    [h.bottomAnchor constraintEqualToAnchor:btn.bottomAnchor],
  ]];
  return btn;
}

- (NSView *)makeMiniSubSwitch:(NSString *)title on:(BOOL)on action:(SEL)action dark:(BOOL)dark
{
  NSTextField *l = [NSTextField labelWithString:title];
  l.font = [NSFont systemFontOfSize:12.0];
  l.textColor = [YWMacTheme popoverPrimaryTextForDark:dark];
  NSSwitch *sw = [[NSSwitch alloc] initWithFrame:NSZeroRect];
  sw.controlSize = NSControlSizeMini;
  sw.state = on ? NSControlStateValueOn : NSControlStateValueOff;
  sw.target = self;
  sw.action = action;
  NSStackView *h = [NSStackView stackViewWithViews:@[ l, sw ]];
  h.orientation = NSUserInterfaceLayoutOrientationHorizontal;
  h.alignment = NSLayoutAttributeCenterY;
  [l setContentHuggingPriority:NSLayoutPriorityDefaultLow
                forOrientation:NSLayoutConstraintOrientationHorizontal];
  return h;
}

- (void)addRow:(NSView *)v
{
  [_stack addArrangedSubview:v];
  [v.widthAnchor constraintEqualToAnchor:_stack.widthAnchor constant:-16.0].active = YES;
}

- (void)buildCaptureSectionWithDark:(BOOL)dark
{
  BOOL capOn = ((_p2State.u8Flags & YW_P2_CFG_FLAG_CAP_ENABLED) != 0);
  [self
      addRow:[self makeSwitchRowTitle:@"截图"
                             subtitle:(capOn ? @"回车复制 · 贴图与离线提取文字" : @"已关闭")on:capOn
                               action:@selector(onToggleCapture:)
                                 dark:dark]];
  if (!capOn)
  {
    return;
  }
  NSString *hkSpec = (_p2State.acCapHotkey[0] != '\0')
                         ? [NSString stringWithUTF8String:_p2State.acCapHotkey]
                         : @"shift+ctrl+a";
  /* P2-1: 退出录制态后若存在占用错误提示则继续展示，下次重录或关闭面板清除 */
  NSString *hkVal =
      _recordingCaptureHotkey
          ? (_capHkErrHint ?: @"请按新快捷键 (Esc 取消)")
          : (_capHkErrHint.length > 0 ? _capHkErrHint : yw_mac_cap_hotkey_display(hkSpec));
  [self addRow:[self makeItemRowTitle:@"截图快捷键"
                               detail:hkVal
                               action:@selector(onToggleRecordCapHotkey:)
                               isPerm:NO
                                 dark:dark]];

  NSString *rawDir = (_p2State.acCapSaveDir[0] != '\0')
                         ? [NSString stringWithUTF8String:_p2State.acCapSaveDir]
                         : @"~/Desktop";
  NSString *dispDir =
      [[NSFileManager defaultManager] displayNameAtPath:[rawDir stringByExpandingTildeInPath]];
  [self addRow:[self makeItemRowTitle:@"截图保存到"
                               detail:(dispDir.length > 0 ? dispDir : @"桌面")
                               action:@selector(onChooseCapSaveDir:)
                               isPerm:NO
                                 dark:dark]];
}

- (void)appendExpandedShareControlsToStack:(NSStackView *)ws
                                      dark:(BOOL)dark
                                      kmOn:(BOOL)kmOn
                                takeBackOn:(BOOL)takeBackOn
                               edgeGuardOn:(BOOL)edgeGuardOn
{
  /* 孤立卡片行内红字警示 */
  NSArray<YWMacSharePeer *> *lonely = [_mapView lonelyPeers];
  if (lonely.count > 0)
  {
    NSMutableArray<NSString *> *names = [NSMutableArray array];
    for (YWMacSharePeer *lp in lonely)
    {
      [names addObject:(lp.isSelf ? @"这台电脑" : lp.name)];
    }
    NSString *warnTxt = [NSString
        stringWithFormat:@"%@ 没挨着别的电脑，鼠标到不了", [names componentsJoinedByString:@"、"]];
    NSTextField *warn = [NSTextField labelWithString:warnTxt];
    warn.font = [NSFont systemFontOfSize:11.5];
    warn.textColor = [YWMacTheme alertRedColorForDark:dark];
    warn.maximumNumberOfLines = 2;
    warn.preferredMaxLayoutWidth = 260.0;
    [ws addArrangedSubview:warn];
  }

  /* 8 位校验码 + 换一个 */
  NSString *code = (_p2State.acShareCode[0] != '\0')
                       ? [NSString stringWithUTF8String:_p2State.acShareCode]
                       : @"----";
  NSTextField *codeLbl =
      [NSTextField labelWithString:[NSString stringWithFormat:@"校验码 %@", code]];
  codeLbl.font = [NSFont monospacedSystemFontOfSize:11.5 weight:NSFontWeightRegular];
  codeLbl.textColor = [YWMacTheme popoverSecondaryTextForDark:dark];
  codeLbl.selectable = YES;
  NSButton *renewBtn = [self makeLinkButton:@"换一个"
                                     action:@selector(onRenewCode:)
                                       dark:dark
                                       size:11.5];
  NSStackView *codeRow = [NSStackView stackViewWithViews:@[ codeLbl, renewBtn ]];
  [codeLbl setContentHuggingPriority:NSLayoutPriorityDefaultLow
                      forOrientation:NSLayoutConstraintOrientationHorizontal];
  [ws addArrangedSubview:codeRow];
  [codeRow.widthAnchor constraintEqualToAnchor:ws.widthAnchor constant:-20.0].active = YES;

  /* 发现的新电脑列表 + 加入按钮 */
  for (NSUInteger idx = 0; idx < _foundPeers.count; idx++)
  {
    YWMacShareFound *fp = _foundPeers[idx];
    NSTextField *fn = [NSTextField labelWithString:(fp.name.length > 0 ? fp.name : fp.ip)];
    fn.font = [NSFont systemFontOfSize:12.0];
    fn.textColor = [YWMacTheme popoverPrimaryTextForDark:dark];
    NSButton *jb = [NSButton buttonWithTitle:(fp.joining ? @"等待…" : @"加入")
                                      target:self
                                      action:@selector(onJoinFoundPeer:)];
    jb.bezelStyle = NSBezelStyleRounded;
    jb.controlSize = NSControlSizeSmall;
    jb.tag = (NSInteger)idx;
    jb.enabled = !fp.joining;
    NSStackView *fr = [NSStackView stackViewWithViews:@[ fn, jb ]];
    [fn setContentHuggingPriority:NSLayoutPriorityDefaultLow
                   forOrientation:NSLayoutConstraintOrientationHorizontal];
    [ws addArrangedSubview:fr];
    [fr.widthAnchor constraintEqualToAnchor:ws.widthAnchor constant:-20.0].active = YES;
  }

  /* 本机 IP + 手动添加 */
  NSString *ipStr = (_p2State.acShareIp[0] != '\0')
                        ? [NSString stringWithUTF8String:_p2State.acShareIp]
                        : yw_mac_local_lan_ipv4();
  NSTextField *ipLbl = [NSTextField labelWithString:[NSString stringWithFormat:@"本机 %@", ipStr]];
  ipLbl.font = [NSFont systemFontOfSize:11.5];
  ipLbl.textColor = [YWMacTheme popoverSecondaryTextForDark:dark];
  NSButton *addBtn = [self makeLinkButton:@"手动添加"
                                   action:@selector(onManualAddPeer:)
                                     dark:dark
                                     size:11.5];
  NSStackView *ipRow = [NSStackView stackViewWithViews:@[ ipLbl, addBtn ]];
  [ipLbl setContentHuggingPriority:NSLayoutPriorityDefaultLow
                    forOrientation:NSLayoutConstraintOrientationHorizontal];
  [ws addArrangedSubview:ipRow];
  [ipRow.widthAnchor constraintEqualToAnchor:ws.widthAnchor constant:-20.0].active = YES;

  NSView *subSep = yw_make_sep(dark);
  [ws addArrangedSubview:subSep];
  [subSep.widthAnchor constraintEqualToAnchor:ws.widthAnchor constant:-20.0].active = YES;

  /* 3 个互联子开关 */
  NSView *s1 = [self makeMiniSubSwitch:@"键鼠跨屏控制"
                                    on:kmOn
                                action:@selector(onToggleShareKm:)
                                  dark:dark];
  NSView *s2 = [self makeMiniSubSwitch:@"鼠标被控切回"
                                    on:takeBackOn
                                action:@selector(onToggleShareTakeBack:)
                                  dark:dark];
  NSView *s3 = [self makeMiniSubSwitch:@"边缘防误触（80ms / 3×Esc）"
                                    on:edgeGuardOn
                                action:@selector(onToggleShareEdgeGuard:)
                                  dark:dark];
  for (NSView *sv in @[ s1, s2, s3 ])
  {
    [ws addArrangedSubview:sv];
    [sv.widthAnchor constraintEqualToAnchor:ws.widthAnchor constant:-20.0].active = YES;
  }
}

- (void)appendShareJobsToStack:(NSStackView *)ws dark:(BOOL)dark
{
  /* 内联传输进度行（最多 3 条，带 ✕ 取消） */
  NSUInteger maxJobs = MIN(_jobs.count, (NSUInteger)3u);
  for (NSUInteger j = 0; j < maxJobs; j++)
  {
    YWMacShareJob *job = _jobs[j];
    double pct = (job.totalBytes > 0) ? ((double)job.doneBytes / (double)job.totalBytes) : 0.0;
    NSString *pctStr = (job.state == YW_SHARE_XFER_DONE)
                           ? @"已完成"
                           : ((job.state == YW_SHARE_XFER_FAILED)
                                  ? @"已取消"
                                  : [NSString stringWithFormat:@"%d%%", (int)(pct * 100.0)]);
    NSTextField *jt = [NSTextField labelWithString:(job.title.length > 0 ? job.title : @"传输中")];
    jt.font = [NSFont systemFontOfSize:11.5];
    jt.textColor = [YWMacTheme popoverPrimaryTextForDark:dark];
    jt.lineBreakMode = NSLineBreakByTruncatingMiddle;
    NSTextField *jp = [NSTextField labelWithString:pctStr];
    jp.font = [NSFont monospacedDigitSystemFontOfSize:11.0 weight:NSFontWeightRegular];
    jp.textColor = (job.state == YW_SHARE_XFER_FAILED)
                       ? [YWMacTheme alertRedColorForDark:dark]
                       : [YWMacTheme popoverSecondaryTextForDark:dark];
    NSButton *xb = [self makeLinkButton:@"✕" action:@selector(onCancelJob:) dark:dark size:11.0];
    xb.tag = (NSInteger)job.xferId;
    NSStackView *jTop = [NSStackView stackViewWithViews:@[ jt, jp, xb ]];
    jTop.spacing = 4.0;
    [jt setContentHuggingPriority:NSLayoutPriorityDefaultLow
                   forOrientation:NSLayoutConstraintOrientationHorizontal];
    [ws addArrangedSubview:jTop];
    [jTop.widthAnchor constraintEqualToAnchor:ws.widthAnchor constant:-20.0].active = YES;

    NSView *bar = [[NSView alloc] initWithFrame:NSMakeRect(0.0, 0.0, 260.0, 4.0)];
    bar.wantsLayer = YES;
    bar.layer.backgroundColor = [NSColor colorWithWhite:0.5 alpha:0.2].CGColor;
    bar.layer.cornerRadius = 2.0;
    [bar.heightAnchor constraintEqualToConstant:4.0].active = YES;
    NSView *fill =
        [[NSView alloc] initWithFrame:NSMakeRect(0.0, 0.0, 260.0 * MIN(1.0, MAX(0.0, pct)), 4.0)];
    fill.wantsLayer = YES;
    fill.layer.backgroundColor = (job.state == YW_SHARE_XFER_FAILED)
                                     ? [YWMacTheme alertRedColorForDark:dark].CGColor
                                     : [YWMacTheme reedGoldColor].CGColor;
    fill.layer.cornerRadius = 2.0;
    [bar addSubview:fill];
    [ws addArrangedSubview:bar];
    [bar.widthAnchor constraintEqualToAnchor:ws.widthAnchor constant:-20.0].active = YES;
  }
}

- (void)buildShareSectionWithDark:(BOOL)dark
{
  BOOL shareOn = ((_p2State.u8Flags & YW_P2_CFG_FLAG_SHARE_ENABLED) != 0);
  BOOL kmOn = ((_p2State.u8Flags & YW_P2_CFG_FLAG_SHARE_KM) != 0);
  BOOL takeBackOn = ((_p2State.u8Flags & YW_P2_CFG_FLAG_SHARE_TAKE_BACK) != 0);
  BOOL edgeGuardOn = ((_p2State.u8Flags & YW_P2_CFG_FLAG_SHARE_EDGE_GUARD) != 0);
  NSUInteger onlineOthers = 0u;
  for (YWMacSharePeer *p in _peers)
  {
    if (!p.isSelf && p.online)
    {
      onlineOthers++;
    }
  }
  NSString *shareSub = @"已关闭";
  if (shareOn)
  {
    shareSub = (onlineOthers > 0)
                   ? [NSString stringWithFormat:@"已连接 %lu 台（文件与剪贴板随时可收）",
                                                (unsigned long)onlineOthers]
                   : @"已开启（文件与剪贴板随时可收）";
  }
  [self addRow:[self makeSwitchRowTitle:@"键鼠共享"
                               subtitle:shareSub
                                     on:shareOn
                                 action:@selector(onToggleShare:)
                                   dark:dark]];

  /* P2-2: yiwei_share_d READY 态严格以 u8ShareKmTrusted==0 为准，未就绪再回退 AXIsProcessTrusted()
   */
  BOOL kmUntrusted = (_p2State.u8ShareState == 2u)
                         ? (_p2State.u8ShareKmTrusted == 0u)
                         : ((_p2State.u8ShareKmTrusted == 0u) && !AXIsProcessTrusted());
  if (shareOn && kmOn && kmUntrusted)
  {
    [self addRow:[self makeItemRowTitle:@"键鼠跨屏需要辅助功能权限"
                                 detail:@"去设置 ›"
                                 action:@selector(onOpenAccessibilityPrefs:)
                                 isPerm:YES
                                   dark:dark]];
  }
  if (!shareOn)
  {
    return;
  }

  NSView *well = [[NSView alloc] initWithFrame:NSZeroRect];
  well.wantsLayer = YES;
  well.layer.backgroundColor = [YWMacTheme popoverWellBackgroundForDark:dark].CGColor;
  well.layer.cornerRadius = 8.0;
  NSStackView *ws = [[NSStackView alloc] initWithFrame:NSZeroRect];
  ws.orientation = NSUserInterfaceLayoutOrientationVertical;
  ws.alignment = NSLayoutAttributeLeading;
  ws.spacing = 6.0;
  ws.edgeInsets = NSEdgeInsetsMake(10.0, 10.0, 8.0, 10.0);
  ws.translatesAutoresizingMaskIntoConstraints = NO;
  [well addSubview:ws];
  [NSLayoutConstraint activateConstraints:@[
    [ws.leadingAnchor constraintEqualToAnchor:well.leadingAnchor],
    [ws.trailingAnchor constraintEqualToAnchor:well.trailingAnchor],
    [ws.topAnchor constraintEqualToAnchor:well.topAnchor],
    [ws.bottomAnchor constraintEqualToAnchor:well.bottomAnchor],
  ]];

  _mapView.peers = _peers;
  _mapView.expanded = _shareExpanded;
  _mapView.darkMode = dark;
  _mapView.selectedPeerId = _selectedPeerId;
  _mapView.translatesAutoresizingMaskIntoConstraints = NO;
  for (NSLayoutConstraint *c in [_mapView.constraints copy])
  {
    if (c.firstAttribute == NSLayoutAttributeHeight)
    {
      [_mapView removeConstraint:c];
    }
  }
  [_mapView.heightAnchor constraintEqualToConstant:(_shareExpanded ? 240.0 : 74.0)].active = YES;
  [ws addArrangedSubview:_mapView];
  [_mapView.widthAnchor constraintEqualToAnchor:ws.widthAnchor constant:-20.0].active = YES;
  [_mapView setNeedsDisplay:YES];

  /* 提示语 + 展开/收起按钮（有发现新电脑时旁亮 6px 红点 ●） */
  NSString *hintStr =
      _shareExpanded ? @"拖动卡片摆放位置，右键可请出" : @"点选电脑按 ⌘V 或拖文件发送";
  NSTextField *hint = [NSTextField labelWithString:hintStr];
  hint.font = [NSFont systemFontOfSize:11.5];
  hint.textColor = [YWMacTheme popoverSecondaryTextForDark:dark];
  NSButton *expBtn = [self makeLinkButton:(_shareExpanded ? @"收起" : @"展开")
                                   action:@selector(onToggleShareExpand:)
                                     dark:dark
                                     size:12.0];
  NSMutableArray<NSView *> *capItems = [NSMutableArray arrayWithObjects:hint, expBtn, nil];
  if (!_shareExpanded && _foundPeers.count > 0)
  {
    NSView *dot = [[NSView alloc] initWithFrame:NSMakeRect(0.0, 0.0, 6.0, 6.0)];
    dot.wantsLayer = YES;
    dot.layer.backgroundColor = [NSColor systemRedColor].CGColor;
    dot.layer.cornerRadius = 3.0;
    [dot.widthAnchor constraintEqualToConstant:6.0].active = YES;
    [dot.heightAnchor constraintEqualToConstant:6.0].active = YES;
    [capItems addObject:dot];
  }
  NSStackView *capRow = [NSStackView stackViewWithViews:capItems];
  capRow.orientation = NSUserInterfaceLayoutOrientationHorizontal;
  capRow.alignment = NSLayoutAttributeCenterY;
  capRow.spacing = 4.0;
  [hint setContentHuggingPriority:NSLayoutPriorityDefaultLow
                   forOrientation:NSLayoutConstraintOrientationHorizontal];
  [ws addArrangedSubview:capRow];
  [capRow.widthAnchor constraintEqualToAnchor:ws.widthAnchor constant:-20.0].active = YES;

  if (_shareExpanded)
  {
    [self appendExpandedShareControlsToStack:ws
                                        dark:dark
                                        kmOn:kmOn
                                  takeBackOn:takeBackOn
                                 edgeGuardOn:edgeGuardOn];
  }
  [self appendShareJobsToStack:ws dark:dark];
  [self addRow:well];
}

- (void)buildSystemFooterSectionWithDark:(BOOL)dark
{
  BOOL capsOn = ((_p2State.u8Flags & YW_P2_CFG_FLAG_SYS_CAPS_NODELAY) != 0);
  NSString *capsSub =
      capsOn ? @"按一下就生效" : (_capsJustOff ? @"已关闭，重启后恢复原样" : @"去掉防误触延迟");
  [self addRow:[self makeSwitchRowTitle:@"大写锁定键不延迟"
                               subtitle:capsSub
                                     on:capsOn
                                 action:@selector(onToggleCapsNoDelay:)
                                   dark:dark]];

  BOOL autoOn = ((_p2State.u8Flags & YW_P2_CFG_FLAG_SYS_AUTOSTART) != 0) ||
                [YWMacP2Bridge isAutostartEnabled];
  [self addRow:[self makeSwitchRowTitle:@"开机时自动启动"
                               subtitle:_autostartErr
                                     on:autoOn
                                 action:@selector(onToggleAutostart:)
                                   dark:dark]];

  [self addRow:[self makeItemRowTitle:@"退出一苇工具"
                               detail:nil
                               action:@selector(onQuitYiwei:)
                               isPerm:NO
                                 dark:dark]];
}

- (void)rebuildUI
{
  BOOL dark = yw_mac_is_dark_appearance();
  _rootView.layer.backgroundColor = [YWMacTheme popoverBackgroundForDark:dark].CGColor;
  _rootView.layer.cornerRadius = 12.0;
  _rootView.layer.borderWidth = self.isPinned ? 2.0 : 1.0;
  _rootView.layer.borderColor = self.isPinned ? [YWMacTheme updateBlueColorForDark:dark].CGColor
                                              : [YWMacTheme popoverLineForDark:dark].CGColor;

  for (NSView *sub in [_stack.arrangedSubviews copy])
  {
    [_stack removeArrangedSubview:sub];
    [sub removeFromSuperview];
  }

  /* 固定提示条（选中某台电脑待发送时） */
  if (self.isPinned)
  {
    NSTextField *pin = [NSTextField labelWithString:@"已固定 · 可拖文件到卡片或按 ⌘V"];
    pin.font = [NSFont systemFontOfSize:11.0 weight:NSFontWeightSemibold];
    pin.textColor = [YWMacTheme updateBlueColorForDark:dark];
    pin.alignment = NSTextAlignmentCenter;
    [self addRow:pin];
  }

  [self buildCaptureSectionWithDark:dark];
  [self addRow:yw_make_sep(dark)];
  [self buildShareSectionWithDark:dark];
  [self addRow:yw_make_sep(dark)];
  [self buildSystemFooterSectionWithDark:dark];

  /* 动态计算面板高度并钳制屏幕边界 */
  [_rootView layoutSubtreeIfNeeded];
  CGFloat h = _stack.fittingSize.height;
  if (h < 180.0)
  {
    h = 180.0;
  }
  NSRect f = _panel.frame;
  CGFloat topY = NSMaxY(f);
  f.size = NSMakeSize(YW_MAC_UNIFIED_PANEL_WIDTH, ceil(h));
  if (_panel.isVisible)
  {
    f.origin.y = topY - f.size.height;
    NSScreen *scr = _panel.screen ?: [NSScreen mainScreen];
    if (scr != nil && f.origin.y < NSMinY(scr.visibleFrame) + 8.0)
    {
      f.origin.y = NSMinY(scr.visibleFrame) + 8.0;
    }
  }
  [_panel setFrame:f display:YES];
}

/* ==================== 交互动作 ==================== */

- (void)onToggleCapture:(NSSwitch *)sender
{
  BOOL on = (sender.state == NSControlStateValueOn);
  if (on)
  {
    _p2State.u8Flags |= (uint8_t)YW_P2_CFG_FLAG_CAP_ENABLED;
  }
  else
  {
    _p2State.u8Flags &= (uint8_t)~YW_P2_CFG_FLAG_CAP_ENABLED;
  }
  [_client p2CapSetOptKey:YW_P2_OPT_CAP_ENABLED boolVal:on];
  NSString *spec = (_p2State.acCapHotkey[0] != '\0')
                       ? [NSString stringWithUTF8String:_p2State.acCapHotkey]
                       : @"shift+ctrl+a";
  [_bridge applyCaptureHotkeySpec:spec enabled:on];
  [self rebuildUI];
}

- (void)stopRecordingCaptureHotkey
{
  if (_capHkMonitor != nil)
  {
    [NSEvent removeMonitor:_capHkMonitor];
    _capHkMonitor = nil;
  }
  _recordingCaptureHotkey = NO;
  _capHkErrHint = nil;
}

- (void)onToggleRecordCapHotkey:(id)sender
{
  (void)sender;
  if (_recordingCaptureHotkey)
  {
    [self stopRecordingCaptureHotkey];
    NSString *spec = [NSString stringWithUTF8String:_p2State.acCapHotkey];
    [_bridge applyCaptureHotkeySpec:spec enabled:YES];
    [self rebuildUI];
    return;
  }
  [_bridge suspendCaptureHotkey];
  _recordingCaptureHotkey = YES;
  _capHkErrHint = nil;
  __weak YWMacUnifiedPanel *weakSelf = self;
  _capHkMonitor = [NSEvent
      addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown
                                   handler:^NSEvent *(NSEvent *e) {
                                     YWMacUnifiedPanel *s = weakSelf;
                                     if (s == nil)
                                     {
                                       return e;
                                     }
                                     if (e.keyCode == kVK_Escape)
                                     {
                                       [s stopRecordingCaptureHotkey];
                                       NSString *spec =
                                           [NSString stringWithUTF8String:s->_p2State.acCapHotkey];
                                       [s->_bridge applyCaptureHotkeySpec:spec enabled:YES];
                                       [s rebuildUI];
                                       return nil;
                                     }
                                     NSString *err = nil;
                                     NSString *spec = yw_mac_cap_hotkey_spec_from_event(e, &err);
                                     if (spec == nil)
                                     {
                                       s->_capHkErrHint = err;
                                       [s rebuildUI];
                                       return nil;
                                     }
                                     [s stopRecordingCaptureHotkey];
                                     if ([s->_bridge applyCaptureHotkeySpec:spec enabled:YES])
                                     {
                                       strlcpy(s->_p2State.acCapHotkey, spec.UTF8String,
                                               sizeof(s->_p2State.acCapHotkey));
                                       [s->_client p2CapSetOptKey:YW_P2_OPT_CAP_HOTKEY strVal:spec];
                                     }
                                     else
                                     {
                                       NSString *old =
                                           [NSString stringWithUTF8String:s->_p2State.acCapHotkey];
                                       [s->_bridge applyCaptureHotkeySpec:old enabled:YES];
                                       s->_capHkErrHint = [NSString
                                           stringWithFormat:@"%@ 被占用，没改",
                                                            yw_mac_cap_hotkey_display(spec)];
                                     }
                                     [s rebuildUI];
                                     return nil;
                                   }];
  [self rebuildUI];
}

- (void)onChooseCapSaveDir:(id)sender
{
  (void)sender;
  NSOpenPanel *p = [NSOpenPanel openPanel];
  p.canChooseDirectories = YES;
  p.canChooseFiles = NO;
  p.canCreateDirectories = YES;
  p.prompt = @"保存到这里";
  NSString *cur = (_p2State.acCapSaveDir[0] != '\0')
                      ? [NSString stringWithUTF8String:_p2State.acCapSaveDir]
                      : @"~/Desktop";
  p.directoryURL = [NSURL fileURLWithPath:[cur stringByExpandingTildeInPath]];
  [NSApp activateIgnoringOtherApps:YES];
  if ([p runModal] == NSModalResponseOK && p.URL != nil)
  {
    /* P1-1: 下发给纯 C 后端的目录必须为绝对路径，避免 '~' 未展开 */
    NSString *absPath = p.URL.path;
    strlcpy(_p2State.acCapSaveDir, absPath.UTF8String, sizeof(_p2State.acCapSaveDir));
    [_client p2CapSetOptKey:YW_P2_OPT_CAP_DIR strVal:absPath];
    [self rebuildUI];
  }
}

- (void)onToggleShare:(NSSwitch *)sender
{
  BOOL on = (sender.state == NSControlStateValueOn);
  if (on)
  {
    _p2State.u8Flags |= (uint8_t)YW_P2_CFG_FLAG_SHARE_ENABLED;
  }
  else
  {
    _p2State.u8Flags &= (uint8_t)~YW_P2_CFG_FLAG_SHARE_ENABLED;
    _selectedPeerId = nil;
  }
  uint8_t st = 0u;
  [_client p2ShareSetEnabled:on outState:&st];
  _p2State.u8ShareState = st;
  [self syncClipMonitorState];
  [self rebuildUI];
}

- (void)onToggleShareExpand:(id)sender
{
  (void)sender;
  [self setShareExpanded:!_shareExpanded];
}

- (void)onOpenAccessibilityPrefs:(id)sender
{
  (void)sender;
  NSDictionary *opts = @{(__bridge NSString *)kAXTrustedCheckOptionPrompt : @YES};
  (void)AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)opts);
  NSURL *u =
      [NSURL URLWithString:
                 @"x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility"];
  if (u != nil)
  {
    [[NSWorkspace sharedWorkspace] openURL:u];
  }
}

- (void)onRenewCode:(id)sender
{
  (void)sender;
  NSString *code = nil;
  if ([_client p2ShareRenewCode:&code] && code.length > 0)
  {
    strlcpy(_p2State.acShareCode, code.UTF8String, sizeof(_p2State.acShareCode));
    [self rebuildUI];
  }
}

- (void)promptJoinHost:(nullable NSString *)prefillIp port:(uint16_t)port title:(NSString *)title
{
  NSAlert *al = [[NSAlert alloc] init];
  al.messageText = title;
  al.informativeText = @"输入对方「展开」后显示的 8 位校验码。";
  [al addButtonWithTitle:@"加入"];
  [al addButtonWithTitle:@"取消"];

  NSStackView *box = [[NSStackView alloc] initWithFrame:NSMakeRect(0.0, 0.0, 240.0, 60.0)];
  box.orientation = NSUserInterfaceLayoutOrientationVertical;
  box.spacing = 6.0;

  NSTextField *ipField = nil;
  if (prefillIp == nil)
  {
    ipField = [[NSTextField alloc] initWithFrame:NSMakeRect(0.0, 0.0, 240.0, 24.0)];
    ipField.placeholderString = @"对方 IP 地址（如 192.168.1.30）";
    [box addArrangedSubview:ipField];
  }
  NSTextField *codeField = [[NSTextField alloc] initWithFrame:NSMakeRect(0.0, 0.0, 240.0, 24.0)];
  codeField.placeholderString = @"8 位校验码（如 K7M4-P2XQ）";
  codeField.font = [NSFont monospacedSystemFontOfSize:13.0 weight:NSFontWeightSemibold];
  [box addArrangedSubview:codeField];
  al.accessoryView = box;

  [NSApp activateIgnoringOtherApps:YES];
  if ([al runModal] == NSAlertFirstButtonReturn)
  {
    NSString *ip =
        prefillIp
            ?: [ipField.stringValue
                   stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    NSString *code = [codeField.stringValue
        stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    if (ip.length > 0 && code.length > 0)
    {
      int32_t st = 0;
      [_client p2ShareJoinIp:ip port:(port ? port : 47800u)code:code outStatus:&st];
    }
  }
}

- (void)onJoinFoundPeer:(NSButton *)sender
{
  NSUInteger idx = (NSUInteger)sender.tag;
  if (idx >= _foundPeers.count)
  {
    return;
  }
  YWMacShareFound *fp = _foundPeers[idx];
  [self promptJoinHost:fp.ip
                  port:fp.port
                 title:[NSString stringWithFormat:@"加入「%@」所在的组", fp.name]];
}

- (void)onManualAddPeer:(id)sender
{
  (void)sender;
  [self promptJoinHost:nil port:47800u title:@"手动添加：加入另一台电脑所在的组"];
}

- (void)onToggleShareKm:(NSSwitch *)sender
{
  BOOL on = (sender.state == NSControlStateValueOn);
  if (on)
  {
    _p2State.u8Flags |= (uint8_t)YW_P2_CFG_FLAG_SHARE_KM;
  }
  else
  {
    _p2State.u8Flags &= (uint8_t)~YW_P2_CFG_FLAG_SHARE_KM;
  }
  [_client p2ShareSetOptKey:YW_P2_OPT_SHARE_KM boolVal:on];
  [self syncClipMonitorState];
  [self rebuildUI];
}

- (void)onToggleShareTakeBack:(NSSwitch *)sender
{
  BOOL on = (sender.state == NSControlStateValueOn);
  if (on)
  {
    _p2State.u8Flags |= (uint8_t)YW_P2_CFG_FLAG_SHARE_TAKE_BACK;
  }
  else
  {
    _p2State.u8Flags &= (uint8_t)~YW_P2_CFG_FLAG_SHARE_TAKE_BACK;
  }
  [_client p2ShareSetOptKey:YW_P2_OPT_SHARE_TAKE_BACK boolVal:on];
  [self rebuildUI];
}

- (void)onToggleShareEdgeGuard:(NSSwitch *)sender
{
  BOOL on = (sender.state == NSControlStateValueOn);
  if (on)
  {
    _p2State.u8Flags |= (uint8_t)YW_P2_CFG_FLAG_SHARE_EDGE_GUARD;
  }
  else
  {
    _p2State.u8Flags &= (uint8_t)~YW_P2_CFG_FLAG_SHARE_EDGE_GUARD;
  }
  [_client p2ShareSetOptKey:YW_P2_OPT_SHARE_EDGE_GUARD boolVal:on];
  [self rebuildUI];
}

- (void)onCancelJob:(NSButton *)sender
{
  uint32_t xid = (uint32_t)sender.tag;
  [_client p2ShareCancelXfer:xid];
}

- (void)onToggleCapsNoDelay:(NSSwitch *)sender
{
  BOOL on = (sender.state == NSControlStateValueOn);
  if (on)
  {
    _p2State.u8Flags |= (uint8_t)YW_P2_CFG_FLAG_SYS_CAPS_NODELAY;
  }
  else
  {
    _p2State.u8Flags &= (uint8_t)~YW_P2_CFG_FLAG_SYS_CAPS_NODELAY;
  }
  _capsJustOff = !on;
  [_client p2SysSetCapsNoDelay:on];
  [self rebuildUI];
}

- (void)onToggleAutostart:(NSSwitch *)sender
{
  BOOL on = (sender.state == NSControlStateValueOn);
  NSString *err = nil;
  BOOL ok = [YWMacP2Bridge setAutostartEnabled:on outErrorMsg:&err];
  _autostartErr = ok ? nil : err;
  if (ok)
  {
    if (on)
    {
      _p2State.u8Flags |= (uint8_t)YW_P2_CFG_FLAG_SYS_AUTOSTART;
    }
    else
    {
      _p2State.u8Flags &= (uint8_t)~YW_P2_CFG_FLAG_SYS_AUTOSTART;
    }
    [_client p2SysSetAutostart:on];
  }
  [self rebuildUI];
}

- (void)onQuitYiwei:(id)sender
{
  (void)sender;
  [self hidePanel];
  if (_onQuitRequested != nil)
  {
    _onQuitRequested();
    return;
  }
  yw_mac_terminate_tools_daemon();
  [NSApp terminate:nil];
}

/* ---- 发文件 / 选接收目录 / 请出组 / 触发截图 ---- */

- (void)sendFiles:(NSArray<NSString *> *)paths toPeer:(NSString *)peerId
{
  if (paths.count == 0 || peerId.length == 0)
  {
    return;
  }
  uint32_t xid = 0u;
  NSString *err = nil;
  [_client p2ShareSendFilesToPeer:peerId paths:paths outXferId:&xid outErrMsg:&err];
}

- (void)chooseAndSendFilesToPeer:(NSString *)peerId
{
  NSOpenPanel *p = [NSOpenPanel openPanel];
  p.canChooseFiles = YES;
  p.canChooseDirectories = YES;
  p.allowsMultipleSelection = YES;
  p.prompt = @"发送";
  [NSApp activateIgnoringOtherApps:YES];
  if ([p runModal] == NSModalResponseOK && p.URLs.count > 0)
  {
    NSMutableArray<NSString *> *paths = [NSMutableArray array];
    for (NSURL *u in p.URLs)
    {
      if (u.path.length > 0)
      {
        [paths addObject:u.path];
      }
    }
    [self sendFiles:paths toPeer:peerId];
  }
}

- (void)chooseShareRecvDir
{
  NSOpenPanel *p = [NSOpenPanel openPanel];
  p.canChooseDirectories = YES;
  p.canChooseFiles = NO;
  p.canCreateDirectories = YES;
  p.prompt = @"保存到这里";
  NSString *cur = (_p2State.acShareRecvDir[0] != '\0')
                      ? [NSString stringWithUTF8String:_p2State.acShareRecvDir]
                      : @"~/Downloads/一苇";
  p.directoryURL = [NSURL fileURLWithPath:[cur stringByExpandingTildeInPath]];
  [NSApp activateIgnoringOtherApps:YES];
  if ([p runModal] == NSModalResponseOK && p.URL != nil)
  {
    /* P1-1: 下发给纯 C 后端的目录必须为绝对路径，避免 '~' 未展开 */
    NSString *absPath = p.URL.path;
    strlcpy(_p2State.acShareRecvDir, absPath.UTF8String, sizeof(_p2State.acShareRecvDir));
    [_client p2ShareSetOptKey:YW_P2_OPT_SHARE_RECV_DIR strVal:absPath];
  }
}

- (void)confirmForgetPeer:(YWMacSharePeer *)peer
{
  NSAlert *al = [[NSAlert alloc] init];
  al.messageText = [NSString stringWithFormat:@"把「%@」请出这一组？", peer.name];
  al.informativeText = @"请出后这台电脑无法再共享键鼠和发文件，之后需要重新验证才能加入。";
  [al addButtonWithTitle:@"请出"];
  [al addButtonWithTitle:@"取消"];
  [NSApp activateIgnoringOtherApps:YES];
  if ([al runModal] == NSAlertFirstButtonReturn)
  {
    [_client p2ShareForgetPeer:peer.peerId];
    [self refreshFromDaemon];
  }
}

- (BOOL)sendClipboardFilesToSelectedPeerFromPasteboard:(NSPasteboard *)pb
{
  if (_selectedPeerId.length == 0 || pb == nil)
  {
    return NO;
  }
  NSArray<NSURL *> *urls =
      [pb readObjectsForClasses:@[ [NSURL class] ]
                        options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
  NSMutableArray<NSString *> *paths = [NSMutableArray array];
  for (NSURL *u in urls)
  {
    if (u.isFileURL && u.path.length > 0)
    {
      [paths addObject:u.path];
    }
  }
  if (paths.count == 0)
  {
    return NO;
  }
  [self sendFiles:paths toPeer:_selectedPeerId];
  return YES;
}

- (void)triggerCaptureMode:(yw_cap_mode_et)mode
{
  [self hidePanel];
  int32_t st = 0;
  [_client p2CapTriggerMode:(uint8_t)mode outStatus:&st];
}

/* ==================== P2 异步事件回调 ==================== */

- (void)udsClient:(YWMacUdsClient *)client didChangeConfig:(YWMacSettingsSnapshot *)snapshot
{
  (void)client;
  (void)snapshot;
  /* P1-3: 配置变更时同步刷新语音热键/口语整理档位显示 */
  [self rebuildUI];
}

- (void)udsClient:(YWMacUdsClient *)client didReceiveP2State:(const yw_shell_p2_state_ev_st *)ev
{
  (void)client;
  if (ev == NULL)
  {
    return;
  }
  if (ev->u8Slot == 0u)
  {
    _p2State.u8ShareState = ev->u8State;
    _p2State.i64SharePid = ev->i64Pid;
    [self syncClipMonitorState];
  }
  else
  {
    _p2State.u8CapState = ev->u8State;
    _p2State.i64CapPid = ev->i64Pid;
    _p2State.u16CapWarmSec = ev->u16WarmSec;
  }
  if (_panel.isVisible)
  {
    [self rebuildUI];
  }
}

- (void)udsClient:(YWMacUdsClient *)client didReceiveShareEvent:(const yw_shell_share_ev_st *)ev
{
  (void)client;
  if (ev == NULL)
  {
    return;
  }
  if (ev->u8Kind == YW_SHARE_EV_CLIP_APPLY)
  {
    NSData *d = (ev->pu8ClipData != NULL && ev->u32ClipLen > 0u)
                    ? [NSData dataWithBytes:ev->pu8ClipData length:ev->u32ClipLen]
                    : nil;
    [_bridge.clipBridge applyRemoteClipKind:ev->u8ClipKind data:d];
    return;
  }
  if (ev->u8Kind == YW_SHARE_EV_CLIP_RESTORE)
  {
    uint8_t backKind = 0u;
    uint32_t backFiles = 0u;
    uint64_t backTotal = 0u;
    NSData *backData = nil;
    if ([_bridge.clipBridge restoreOwnClipAndCollectBackKind:&backKind
                                                     outData:&backData
                                                outFileCount:&backFiles
                                               outTotalBytes:&backTotal] &&
        backKind != 0u && backData.length > 0u)
    {
      [_client p2ShareClipPushKind:backKind
                              back:1u
                         fileCount:backFiles
                              data:backData
                        totalBytes:(backTotal > 0u ? backTotal : (uint64_t)backData.length)
                         outClipNo:NULL];
    }
    return;
  }
  if (ev->u8Kind == YW_SHARE_EV_PERM_STATE)
  {
    _p2State.u8ShareKmTrusted = ev->u8KmTrusted;
    [self rebuildUI];
    return;
  }
  if (ev->u8Kind == YW_SHARE_EV_FOUND)
  {
    NSString *pid = [NSString stringWithUTF8String:ev->acPeerId];
    BOOL exists = NO;
    for (YWMacSharePeer *p in _peers)
    {
      if ([p.peerId isEqualToString:pid])
      {
        exists = YES;
        break;
      }
    }
    for (YWMacShareFound *f in _foundPeers)
    {
      if ([f.peerId isEqualToString:pid])
      {
        exists = YES;
        break;
      }
    }
    if (!exists && pid.length > 0)
    {
      YWMacShareFound *f = [[YWMacShareFound alloc] init];
      f.peerId = pid;
      f.name = [NSString stringWithUTF8String:ev->acPeerName];
      f.ip = [NSString stringWithUTF8String:ev->acIp];
      f.port = ev->u16Port;
      [_foundPeers addObject:f];
      [self rebuildUI];
    }
    return;
  }
  if (ev->u8Kind == YW_SHARE_EV_ASK)
  {
    NSString *pid = [NSString stringWithUTF8String:ev->acPeerId];
    NSString *pname = [NSString stringWithUTF8String:ev->acPeerName];
    yw_mac_run_on_main_modal_safe(^{
      if (self->_activeAskPeerId != nil && [self->_activeAskPeerId isEqualToString:pid])
      {
        return;
      }
      for (NSDictionary<NSString *, NSString *> *existing in self->_pendingAskQueue)
      {
        if ([existing[@"id"] isEqualToString:pid])
        {
          return;
        }
      }
      [self->_pendingAskQueue addObject:@{@"id" : pid, @"name" : pname}];
      [self scheduleDrainPendingAsks];
    });
    return;
  }
  if (ev->u8Kind == YW_SHARE_EV_ASK_CANCEL)
  {
    NSString *cancelPid = [NSString stringWithUTF8String:ev->acPeerId];
    yw_mac_run_on_main_modal_safe(^{
      if (cancelPid.length == 0u)
      {
        [self->_pendingAskQueue removeAllObjects];
      }
      else
      {
        NSIndexSet *dropIdx = [self->_pendingAskQueue
            indexesOfObjectsPassingTest:^BOOL(NSDictionary<NSString *, NSString *> *item,
                                              NSUInteger idx, BOOL *stop) {
              (void)idx;
              (void)stop;
              return [item[@"id"] isEqualToString:cancelPid];
            }];
        if (dropIdx.count > 0u)
        {
          [self->_pendingAskQueue removeObjectsAtIndexes:dropIdx];
        }
      }
      if (self->_activeAskPeerId != nil &&
          (cancelPid.length == 0u || [self->_activeAskPeerId isEqualToString:cancelPid]))
      {
        self->_activeAskPeerId = nil;
        if (self->_activeAskWindow != nil)
        {
          NSWindow *win = self->_activeAskWindow;
          self->_activeAskWindow = nil;
          self->_activeAskAlert = nil;
          [win orderOut:nil];
          [NSApp abortModal];
        }
      }
    });
    return;
  }
  if (ev->u8Kind == YW_SHARE_EV_GROUP || ev->u8Kind == YW_SHARE_EV_CONN ||
      ev->u8Kind == YW_SHARE_EV_DISC || ev->u8Kind == YW_SHARE_EV_LAYOUT)
  {
    if (_panel.isVisible)
    {
      [self refreshFromDaemon];
    }
  }
}

- (void)udsClient:(YWMacUdsClient *)client didReceiveShareXfer:(const yw_shell_share_xfer_ev_st *)ev
{
  (void)client;
  if (ev == NULL)
  {
    return;
  }
  YWMacShareJob *found = nil;
  for (YWMacShareJob *j in _jobs)
  {
    if (j.xferId == ev->u32XferId)
    {
      found = j;
      break;
    }
  }
  if (found == nil)
  {
    found = [[YWMacShareJob alloc] init];
    found.xferId = ev->u32XferId;
    [_jobs insertObject:found atIndex:0];
    while (_jobs.count > 6u)
    {
      [_jobs removeLastObject];
    }
  }
  found.isSend = (ev->u8IsSend != 0u);
  found.state = ev->u8State;
  found.doneBytes = ev->u64DoneBytes;
  found.totalBytes = ev->u64TotalBytes;
  found.errCode = ev->i32ErrCode;
  found.peerId = [NSString stringWithUTF8String:ev->acPeerId];
  found.title = [NSString stringWithUTF8String:ev->acTitle];

  if (!found.isSend && found.state == YW_SHARE_XFER_DONE)
  {
    NSString *dir =
        (_p2State.acShareRecvDir[0] != '\0')
            ? [[NSString stringWithUTF8String:_p2State.acShareRecvDir] stringByExpandingTildeInPath]
            : [NSHomeDirectory() stringByAppendingPathComponent:@"Downloads/一苇"];
    NSString *fullPath = [dir stringByAppendingPathComponent:found.title];
    [YWMacP2Bridge postFileReceivedNotificationWithTitle:found.title filePath:fullPath];
  }
  if (_panel.isVisible)
  {
    [self rebuildUI];
  }
}

- (void)udsClient:(YWMacUdsClient *)client didReceiveCaptureEvent:(const yw_shell_cap_ev_st *)ev
{
  (void)client;
  if (ev == NULL)
  {
    return;
  }
  _p2State.u16CapPinCnt = ev->u16PinCnt;
  _p2State.u16CapWarmSec = ev->u16WarmSec;
  /* 录屏权限弹窗与系统设置跳转由 yiwei_capture 统一触发一次，避免面板重复跳转 */
}

@end
