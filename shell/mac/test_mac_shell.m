/**
 ******************************************************************************
 * @file    test_mac_shell.m
 * @brief   macOS 14+ IMKit
 * 极薄外壳全量自动化单测（色板/角标/候选条/0.8s小块/6苇图标/原子升级/UDS联调）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#import <Cocoa/Cocoa.h>
#import <AVFoundation/AVFoundation.h>
#import <Carbon/Carbon.h>

#import "yw_mac_cand_window.h"
#import "yw_mac_float_orb.h"
#import "yw_mac_icon.h"
#import "yw_mac_input_controller.h"
#import "yw_mac_p2_bridge.h"
#import "yw_mac_p2_panel.h"
#import "yw_mac_popover.h"
#import "yw_mac_popover_content.h"
#import "yw_mac_theme.h"
#import "yw_mac_uds_client.h"
#import "yw_mac_updater.h"
#import "yw_mac_voice_draft.h"
#import "yw_mac_voice_inject.h"
#import "yw_mac_voice_menu.h"

#include <dm/errno.h>
#include <dm/frame.h>
#include <dm/tlv.h>

#include <errno.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

static int g_iPass = 0;
static int g_iFail = 0;

static void t_check(const char *name, BOOL ok)
{
  if (ok)
  {
    g_iPass++;
  }
  else
  {
    g_iFail++;
    fprintf(stderr, "FAIL: %s\n", name);
  }
}

/* ==================== 1. 色板常量与蓝点/红点角标状态机测试 ==================== */

static void test_theme_and_badge_machine(void)
{
  /* 锁① 规范色板精确核验 */
  t_check("palette: paper white #FFFFFF", YW_COLOR_PAPER_HEX == 0xFFFFFFu);
  t_check("palette: warm gray #F7F7F5", YW_COLOR_WARM_GRAY_HEX == 0xF7F7F5u);
  t_check("palette: ink black #1A1A1A", YW_COLOR_INK_HEX == 0x1A1A1Au);
  t_check("palette: reed gold #F2B705", YW_COLOR_REED_GOLD_HEX == 0xF2B705u);
  t_check("palette: alert red #C24A32", YW_COLOR_ALERT_RED_HEX == 0xC24A32u);
  t_check("palette: update blue #2B6EF2", YW_COLOR_UPDATE_BLUE_HEX == 0x2B6EF2u);
  t_check("palette: update blue != alert red", YW_COLOR_UPDATE_BLUE_HEX != YW_COLOR_ALERT_RED_HEX);

  /* 1:1 main.swift 浅/深色候选色板 */
  t_check("cand light bg=#FFFFFF hiBg=#1A1A1A",
          YW_COLOR_CAND_LIGHT_BG_HEX == 0xFFFFFFu && YW_COLOR_CAND_LIGHT_HI_BG_HEX == 0x1A1A1Au);
  t_check("cand dark bg=#262C2F hiBg=#F2B705",
          YW_COLOR_CAND_DARK_BG_HEX == 0x262C2Fu && YW_COLOR_CAND_DARK_HI_BG_HEX == 0xF2B705u);

  /* 状态机 1：正常待机 */
  yw_mac_badge_state_st stIdle = yw_mac_resolve_badge(NO, NO, NO, NO);
  t_check("badge idle: dot=None primary=None recording=NO",
          stIdle.dotBadge == YWMacBadgeKindNone && stIdle.primaryBadge == YWMacBadgeKindNone &&
              !stIdle.isRecording && stIdle.dotHex == 0u);

  /* 状态机 2：有新版本更新 -> 必须为更新蓝点 #2B6EF2，严禁红点！ */
  yw_mac_badge_state_st stUpd = yw_mac_resolve_badge(NO, YES, NO, NO);
  t_check("badge update: dot=UpdateAvailable blue #2B6EF2 (NOT red)",
          stUpd.dotBadge == YWMacBadgeKindUpdateAvailable &&
              stUpd.primaryBadge == YWMacBadgeKindUpdateAvailable &&
              stUpd.dotHex == YW_COLOR_UPDATE_BLUE_HEX && stUpd.dotHex != YW_COLOR_ALERT_RED_HEX);

  /* 状态机 3：深色模式下更新蓝点为 #4D8BFF */
  yw_mac_badge_state_st stUpdDark = yw_mac_resolve_badge(NO, YES, NO, YES);
  t_check("badge update dark: #4D8BFF", stUpdDark.dotHex == YW_COLOR_UPDATE_BLUE_DARK_HEX);

  /* 状态机 4：安全篡改/验签失败 -> 红点 #C24A32，优先级高于更新蓝点（自动覆盖蓝点） */
  yw_mac_badge_state_st stSec = yw_mac_resolve_badge(YES, YES, NO, NO);
  t_check("badge security overrides update blue -> red #C24A32",
          stSec.dotBadge == YWMacBadgeKindSecurityAlert &&
              stSec.primaryBadge == YWMacBadgeKindSecurityAlert &&
              stSec.dotHex == YW_COLOR_ALERT_RED_HEX);

  /* 状态机 5：录音态 -> 苇金底条标记，同时保留独立更新蓝点 */
  yw_mac_badge_state_st stRec = yw_mac_resolve_badge(NO, YES, YES, NO);
  t_check("badge recording + update: isRecording=YES primary=Recording dot=Blue",
          stRec.isRecording && stRec.primaryBadge == YWMacBadgeKindRecording &&
              stRec.dotBadge == YWMacBadgeKindUpdateAvailable &&
              stRec.dotHex == YW_COLOR_UPDATE_BLUE_HEX);
}

/* ==================== 2. 7 候选与 0.8s 独立中/英小块逻辑测试 ==================== */

static void test_candidate_and_capsule(void)
{
  /* 候选数量硬上限 7 项 */
  NSArray<NSString *> *nine = @[ @"一", @"二", @"三", @"四", @"五", @"六", @"七", @"八", @"九" ];
  NSArray<NSString *> *clamped = yw_mac_clamp_candidates(nine);
  t_check("cand clamp: 9 items clamped strictly to 7", clamped.count == 7 &&
                                                           [clamped[0] isEqualToString:@"一"] &&
                                                           [clamped[6] isEqualToString:@"七"]);

  /* 候选条测量、点击命中与浅/深色离屏渲染 */
  YWMacCandidateView *v = [[YWMacCandidateView alloc] initWithFrame:NSZeroRect];
  v.forcedDarkAppearance = @NO;
  v.items = nine;
  v.highlightedIndex = 1;
  t_check("cand view items capped to 7", v.items.count == 7);
  NSSize sz = [v measureFittingSize];
  t_check("cand view fittingSize valid", sz.width > 120.0 && sz.height > 40.0);

  v.frame = NSMakeRect(0, 0, sz.width, sz.height);
  NSBitmapImageRep *repLight = [v bitmapImageRepForCachingDisplayInRect:v.bounds];
  t_check("cand view light bitmap rep created", repLight != nil);
  if (repLight != nil)
  {
    [v cacheDisplayInRect:v.bounds toBitmapImageRep:repLight];
    t_check("cand view light bitmap non-empty", repLight.pixelsWide > 0 && repLight.pixelsHigh > 0);
  }

  /* 点击命中第 1 项（索引 0） */
  NSInteger hit0 = [v candidateIndexAtPoint:NSMakePoint(v.shadowMargin + 20.0, sz.height / 2.0)];
  t_check("cand view hit-test index 0", hit0 == 0);

  /* 深色外观渲染 */
  v.forcedDarkAppearance = @YES;
  NSBitmapImageRep *repDark = [v bitmapImageRepForCachingDisplayInRect:v.bounds];
  if (repDark != nil)
  {
    [v cacheDisplayInRect:v.bounds toBitmapImageRep:repDark];
  }
  t_check("cand view dark bitmap rendered", repDark != nil);

  /* 0.8s 独立中/英模式小块 */
  YWMacCandidateView *cap = [[YWMacCandidateView alloc] initWithFrame:NSZeroRect];
  cap.forcedDarkAppearance = @NO;
  cap.modeLabel = @"中";
  NSSize capSz = [cap measureFittingSize];
  t_check("mode capsule compact single-pill geometry",
          capSz.width > 30.0 && capSz.width < 90.0 && capSz.height > 30.0 && capSz.height < 80.0);
  t_check("mode capsule ignores candidate click",
          [cap candidateIndexAtPoint:NSMakePoint(capSz.width / 2.0, capSz.height / 2.0)] == -1);
  t_check("capsule duration strictly 0.8s",
          fabs([YWMacCandidateWindow sharedWindow].capsuleDurationSec - 0.8) < 0.001);

  /* 语音浮条尺寸测量 */
  YWMacVoiceBarView *vb = [[YWMacVoiceBarView alloc] initWithFrame:NSZeroRect];
  vb.voiceState = YWMacVoiceStateRec;
  vb.audioLevel = 72u;
  NSSize vbSz = [vb measureFittingSize];
  t_check("voice bar REC fittingSize valid", vbSz.width > 120.0 && vbSz.height > 40.0);
}

/* ==================== 3. 6 苇模板图标与三态角标像素核验 + Yiwei.icns 资产校验 ====================
 */

static BOOL yw_image_has_pixel_matching(NSImage *img, NSInteger xMin, NSInteger xMax,
                                        NSInteger yMin, NSInteger yMax,
                                        BOOL (^predicate)(CGFloat r, CGFloat g, CGFloat b,
                                                          CGFloat a))
{
  NSBitmapImageRep *rep = nil;
  for (NSImageRep *r in img.representations)
  {
    if ([r isKindOfClass:[NSBitmapImageRep class]])
    {
      rep = (NSBitmapImageRep *)r;
      break;
    }
  }
  if (rep == nil)
  {
    return NO;
  }
  NSInteger w = rep.pixelsWide;
  NSInteger h = rep.pixelsHigh;
  for (NSInteger y = MAX(0, yMin); y < MIN(h, yMax); y++)
  {
    for (NSInteger x = MAX(0, xMin); x < MIN(w, xMax); x++)
    {
      NSColor *c = [[rep colorAtX:x y:y] colorUsingColorSpace:[NSColorSpace sRGBColorSpace]];
      if (c != nil &&
          predicate(c.redComponent, c.greenComponent, c.blueComponent, c.alphaComponent))
      {
        return YES;
      }
    }
  }
  return NO;
}

static BOOL yw_bitmap_rep_corners_transparent(NSBitmapImageRep *rep)
{
  if (rep == nil || rep.pixelsWide < 2 || rep.pixelsHigh < 2)
  {
    return NO;
  }
  NSInteger w = rep.pixelsWide;
  NSInteger h = rep.pixelsHigh;
  NSInteger xs[4] = {0, w - 1, 0, w - 1};
  NSInteger ys[4] = {0, 0, h - 1, h - 1};
  for (int i = 0; i < 4; i++)
  {
    NSColor *c = [[rep colorAtX:xs[i] y:ys[i]] colorUsingColorSpace:[NSColorSpace sRGBColorSpace]];
    if (c == nil || c.alphaComponent > 0.01)
    {
      return NO;
    }
  }
  return YES;
}

static BOOL yw_image_corners_transparent(NSImage *img)
{
  NSBitmapImageRep *rep = nil;
  for (NSImageRep *r in img.representations)
  {
    if ([r isKindOfClass:[NSBitmapImageRep class]])
    {
      rep = (NSBitmapImageRep *)r;
      break;
    }
  }
  return yw_bitmap_rep_corners_transparent(rep);
}

static void test_six_reed_icon_and_icns(void)
{
  /* 1) 待机纯单色模板图标：isTemplate == YES，透明背景（四角 alpha==0）且含有效墨迹像素 */
  NSImage *idleImg = [YWMacIcon statusBarImageWithSecurityAlert:NO
                                                updateAvailable:NO
                                                      recording:NO
                                                 darkAppearance:NO];
  t_check("icon idle: isTemplate == YES", idleImg != nil && idleImg.isTemplate);
  BOOL hasInk = yw_image_has_pixel_matching(idleImg, 0, 36, 0, 36,
                                            ^BOOL(CGFloat r, CGFloat g, CGFloat b, CGFloat a) {
                                              (void)r;
                                              (void)g;
                                              (void)b;
                                              return a > 0.5;
                                            });
  BOOL cornersClear = yw_image_corners_transparent(idleImg);
  t_check("icon idle: derived ime_icon.pdf rendered non-empty with transparent corners",
          hasInk && cornersClear);

  /* 2) 录音态：底部叠苇金 #F2B705（NSBitmapImageRep y=0 在顶，底部为 y in [28,36)） */
  NSImage *recImg = [YWMacIcon statusBarImageWithSecurityAlert:NO
                                               updateAvailable:NO
                                                     recording:YES
                                                darkAppearance:NO];
  t_check("icon recording: isTemplate == NO (color overlay)", recImg != nil && !recImg.isTemplate);
  BOOL hasGoldBar = yw_image_has_pixel_matching(
      recImg, 4, 32, 28, 36, ^BOOL(CGFloat r, CGFloat g, CGFloat b, CGFloat a) {
        return (a > 0.8 && r > 0.85 && g > 0.60 && b < 0.20);
      });
  t_check("icon recording: reed gold #F2B705 bottom bar rendered", hasGoldBar);

  /* 3) 有更新态：右上角叠蓝点 #2B6EF2（x in [24,36), y in [0,12)），严禁出现红点！ */
  NSImage *updImg = [YWMacIcon statusBarImageWithSecurityAlert:NO
                                               updateAvailable:YES
                                                     recording:NO
                                                darkAppearance:NO];
  BOOL hasBlueDot = yw_image_has_pixel_matching(updImg, 24, 36, 0, 12,
                                                ^BOOL(CGFloat r, CGFloat g, CGFloat b, CGFloat a) {
                                                  (void)g;
                                                  return (a > 0.8 && b > 0.80 && r < 0.35);
                                                });
  BOOL updHasRed = yw_image_has_pixel_matching(
      updImg, 24, 36, 0, 12, ^BOOL(CGFloat r, CGFloat g, CGFloat b, CGFloat a) {
        return (a > 0.8 && r > 0.65 && g < 0.40 && b < 0.30);
      });
  t_check("icon update: top-right blue dot #2B6EF2 rendered and zero red",
          hasBlueDot && !updHasRed);

  /* 4) 安全异常 + 有更新共存：红点 #C24A32 覆盖蓝点 */
  NSImage *secImg = [YWMacIcon statusBarImageWithSecurityAlert:YES
                                               updateAvailable:YES
                                                     recording:NO
                                                darkAppearance:NO];
  BOOL hasRedDot = yw_image_has_pixel_matching(
      secImg, 24, 36, 0, 12, ^BOOL(CGFloat r, CGFloat g, CGFloat b, CGFloat a) {
        return (a > 0.8 && r > 0.65 && g < 0.40 && b < 0.35);
      });
  BOOL secHasBlue = yw_image_has_pixel_matching(secImg, 24, 36, 0, 12,
                                                ^BOOL(CGFloat r, CGFloat g, CGFloat b, CGFloat a) {
                                                  (void)g;
                                                  return (a > 0.8 && b > 0.80 && r < 0.35);
                                                });
  t_check("icon security alert: top-right red dot #C24A32 overrides blue dot",
          hasRedDot && !secHasBlue);

  /* 5) Yiwei.icns 与矢量模板 ime_icon.pdf 资产存在、非空且魔数合法 */
  NSString *icnsPath = [@YW_MAC_ASSETS_DIR stringByAppendingPathComponent:@"Yiwei.icns"];
  NSData *icnsData = [NSData dataWithContentsOfFile:icnsPath];
  BOOL validIcns = (icnsData.length > 1024u && memcmp(icnsData.bytes, "icns", 4u) == 0);
  t_check("asset Yiwei.icns exists and has valid 'icns' header", validIcns);

  NSString *pdfPath = [@YW_MAC_ASSETS_DIR stringByAppendingPathComponent:@"ime_icon.pdf"];
  NSData *pdfData = [NSData dataWithContentsOfFile:pdfPath];
  BOOL validPdf = (pdfData.length > 128u && memcmp(pdfData.bytes, "%PDF-", 5u) == 0);
  t_check("asset ime_icon.pdf exists and has valid '%PDF-' header", validPdf);

  NSData *tiffData = [NSData dataWithContentsOfFile:@YW_MAC_IME_ICON_TIFF];
  BOOL validTiffHdr = (tiffData.length > 128u &&
                       (memcmp(tiffData.bytes, "II*\0", 4u) == 0 ||
                        memcmp(tiffData.bytes, "MM\0*", 4u) == 0));
  t_check("asset ime_icon.tiff generated from ime_icon.pdf with valid TIFF header", validTiffHdr);

  /* 6) #505: brandAppIconImage 返回非空正式彩色品牌图标（isTemplate == NO） */
  NSImage *brandImg = [YWMacIcon brandAppIconImage];
  t_check("icon brandAppIconImage: non-nil colored brand icon (isTemplate == NO)",
          brandImg != nil && !brandImg.isTemplate && brandImg.size.width >= 32.0 &&
              brandImg.size.height >= 32.0);
}

/* ==================== 4. 12B 热键编解码与合法性校验测试 ==================== */

static void test_hotkey_codec(void)
{
  yw_mac_hotkey_st defHk = yw_mac_hotkey_default();
  uint8_t blob[12];
  yw_mac_hotkey_st decoded;
  t_check("hotkey: default Right Option valid & 12B roundtrip",
          yw_mac_hotkey_encode(&defHk, blob) == YW_ERR_OK &&
              yw_mac_hotkey_decode(blob, &decoded) == YW_ERR_OK && decoded.u8Kind == defHk.u8Kind &&
              decoded.u16Keycode == YW_MAC_KEY_RALT);

  /* 硬拒绝单 Shift / 单 CapsLock / 单可打印键 */
  yw_mac_hotkey_st badShift = defHk;
  badShift.u16Keycode = YW_MAC_KEY_LSHIFT;
  t_check("hotkey: reject single Left Shift",
          yw_mac_hotkey_validate(&badShift) == YW_ERR_HOTKEY_INVALID);

  yw_mac_hotkey_st badCaps = defHk;
  badCaps.u16Keycode = YW_MAC_KEY_CAPSLOCK;
  t_check("hotkey: reject single CapsLock",
          yw_mac_hotkey_validate(&badCaps) == YW_ERR_HOTKEY_INVALID);

  yw_mac_hotkey_st badChar = defHk;
  badChar.u8Kind = YWMacHotkeyKindCombo;
  badChar.u16Keycode = 'a';
  badChar.u32ModMask = 0u;
  t_check("hotkey: reject bare printable 'a'",
          yw_mac_hotkey_validate(&badChar) == YW_ERR_HOTKEY_INVALID);

  /* 放行 Option+Space 组合键 */
  yw_mac_hotkey_st goodCombo = defHk;
  goodCombo.u8Kind = YWMacHotkeyKindCombo;
  goodCombo.u16Keycode = YW_MAC_KEY_SPACE;
  goodCombo.u32ModMask = YW_MAC_MOD_ALT;
  t_check("hotkey: allow Option+Space combo", yw_mac_hotkey_validate(&goodCombo) == YW_ERR_OK);

  /* 扩展功能键 F13/F18/F20/F24 校验、12B 编解码往返与显示名，拒绝越界 0xE119u */
  const uint16_t extFKeys[4] = {YW_MAC_KEY_F13, YW_MAC_KEY_F18, YW_MAC_KEY_F20, YW_MAC_KEY_F24};
  NSArray<NSString *> *extNames = @[ @"F13", @"F18", @"F20", @"F24" ];
  for (NSUInteger i = 0; i < 4; i++)
  {
    yw_mac_hotkey_st fk = defHk;
    fk.u8Kind = YWMacHotkeyKindFKey;
    fk.u32ModMask = 0u;
    fk.u16Keycode = extFKeys[i];
    memset(&decoded, 0, sizeof(decoded));
    t_check("hotkey: ext FKey valid, 12B roundtrip & display name",
            yw_mac_hotkey_validate(&fk) == YW_ERR_OK &&
                yw_mac_hotkey_encode(&fk, blob) == YW_ERR_OK &&
                yw_mac_hotkey_decode(blob, &decoded) == YW_ERR_OK &&
                decoded.u16Keycode == extFKeys[i] &&
                [yw_mac_hotkey_display_name(&decoded) isEqualToString:extNames[i]]);
  }

  yw_mac_hotkey_st optF18 = defHk;
  optF18.u8Kind = YWMacHotkeyKindCombo;
  optF18.u32ModMask = YW_MAC_MOD_ALT;
  optF18.u16Keycode = YW_MAC_KEY_F18;
  memset(&decoded, 0, sizeof(decoded));
  t_check("hotkey: Option+F18 valid, 12B roundtrip & display '⌥F18'",
          yw_mac_hotkey_encode(&optF18, blob) == YW_ERR_OK &&
              yw_mac_hotkey_decode(blob, &decoded) == YW_ERR_OK &&
              decoded.u16Keycode == YW_MAC_KEY_F18 &&
              [yw_mac_hotkey_display_name(&decoded) isEqualToString:@"⌥F18"]);

  yw_mac_hotkey_st cmdF18 = optF18;
  cmdF18.u32ModMask = YW_MAC_MOD_META;
  t_check("hotkey: Command+F18 display '⌘F18'",
          yw_mac_hotkey_validate(&cmdF18) == YW_ERR_OK &&
              [yw_mac_hotkey_display_name(&cmdF18) isEqualToString:@"⌘F18"]);

  yw_mac_hotkey_st badF25 = defHk;
  badF25.u8Kind = YWMacHotkeyKindFKey;
  badF25.u32ModMask = 0u;
  badF25.u16Keycode = 0xE119u;
  t_check("hotkey: reject out-of-range FKey 0xE119",
          yw_mac_hotkey_validate(&badF25) == YW_ERR_HOTKEY_INVALID);
  badF25.u8Kind = YWMacHotkeyKindCombo;
  badF25.u32ModMask = YW_MAC_MOD_ALT;
  t_check("hotkey: reject out-of-range Combo FKey 0xE119",
          yw_mac_hotkey_validate(&badF25) == YW_ERR_HOTKEY_INVALID);
}

/* ==================== 5. 原子升级辅助器（codesign -R + renamex_np RENAME_SWAP）实测
 * ==================== */

static void test_atomic_updater(void)
{
  t_check("updater: exit code restart == 75", YW_MAC_UPDATER_EXIT_RESTART == 75);
  t_check("updater: default path is ~/Library/Input Methods/Yiwei.app",
          [[YWMacUpdater defaultInstallPath] hasSuffix:@"/Library/Input Methods/Yiwei.app"]);
  t_check("updater: detects /Library/Input Methods/Yiwei.app as system path",
          [YWMacUpdater isSystemInstallPath:@"/Library/Input Methods/Yiwei.app"]);
  t_check("updater: default codesign requirement embeds TeamID & bundle ID",
          [[YWMacUpdater defaultCodeSignRequirementForTeamID:@"TEAM123456"
                                            bundleIdentifier:@"org.yiwei.inputmethod.Yiwei"]
              containsString:@"TEAM123456"]);

  char tmpl[] = "/tmp/yw_mac_upd_test_XXXXXX";
  char *dirC = mkdtemp(tmpl);
  t_check("updater: mkdtemp succeeded", dirC != NULL);
  if (dirC == NULL)
  {
    return;
  }
  NSString *root = [NSString stringWithUTF8String:dirC];
  NSFileManager *fm = [NSFileManager defaultManager];

  NSString *targetApp = [root stringByAppendingPathComponent:@"Yiwei.app"];
  NSString *stagedApp = [root stringByAppendingPathComponent:@"Yiwei.staged.app"];
  [fm createDirectoryAtPath:[targetApp stringByAppendingPathComponent:@"Contents"]
      withIntermediateDirectories:YES
                       attributes:nil
                            error:nil];
  [fm createDirectoryAtPath:[stagedApp stringByAppendingPathComponent:@"Contents"]
      withIntermediateDirectories:YES
                       attributes:nil
                            error:nil];
  [@"v1-old" writeToFile:[targetApp stringByAppendingPathComponent:@"Contents/version.txt"]
              atomically:YES
                encoding:NSUTF8StringEncoding
                   error:nil];
  [@"v2-new" writeToFile:[stagedApp stringByAppendingPathComponent:@"Contents/version.txt"]
              atomically:YES
                encoding:NSUTF8StringEncoding
                   error:nil];

  /* 5.1 真实调用系统 /usr/bin/codesign 核验未签名临时目录应明确拒绝 */
  NSError *err = nil;
  BOOL realSig = [YWMacUpdater verifyBundleSignatureAtPath:stagedApp
                                               requirement:@"anchor apple generic"
                                                  outError:&err];
  t_check("updater: real /usr/bin/codesign rejects unsigned temp bundle", !realSig && err != nil);

  /* 5.1b 空 requirement 硬拒绝（绝不跳过 -R）；路径穿越与 symlink 指向系统目录必拦截 */
  err = nil;
  BOOL emptyReq = [YWMacUpdater verifyBundleSignatureAtPath:stagedApp
                                                requirement:@""
                                                   outError:&err];
  t_check("updater: empty requirement rejected with CodeSignFailed",
          !emptyReq && err != nil && err.code == YWMacUpdaterResultCodeSignFailed);

  err = nil;
  YWMacUpdaterResult rEmptyReq = [YWMacUpdater applyAtomicSwapFromStagedApp:stagedApp
                                                                toTargetApp:targetApp
                                                                requirement:@""
                                                                  daemonPid:0
                                                                drainWaitMs:100u
                                                                 verifyHook:nil
                                                                 launchHook:nil
                                                                   outError:&err];
  t_check("updater: applyAtomicSwap rejects empty requirement when verifyHook is nil",
          rEmptyReq == YWMacUpdaterResultCodeSignFailed);

  t_check("updater: blocks .. traversal to /Library/Input Methods/",
          [YWMacUpdater isSystemInstallPath:@"/tmp/../Library/Input Methods/Yiwei.app"]);

  NSString *sysLink = [root stringByAppendingPathComponent:@"sys_link"];
  (void)[fm createSymbolicLinkAtPath:sysLink
                 withDestinationPath:@"/Library/Input Methods"
                               error:nil];
  t_check("updater: blocks symlink pointing to /Library/Input Methods/",
          [YWMacUpdater isSystemInstallPath:[sysLink stringByAppendingPathComponent:@"Yiwei.app"]]);

  /* 5.2 签名钩子失败时严禁交换，原包完好 */
  YWMacUpdaterResult rDeny =
      [YWMacUpdater applyAtomicSwapFromStagedApp:stagedApp
                                     toTargetApp:targetApp
                                     requirement:@"test-req"
                                       daemonPid:0
                                     drainWaitMs:100u
                                      verifyHook:^BOOL(NSString *p, NSString *req, NSError **outE) {
                                        (void)p;
                                        (void)req;
                                        (void)outE;
                                        return NO;
                                      }
                                      launchHook:nil
                                        outError:&err];
  NSString *vAfterDeny = [NSString
      stringWithContentsOfFile:[targetApp stringByAppendingPathComponent:@"Contents/version.txt"]
                      encoding:NSUTF8StringEncoding
                         error:nil];
  t_check("updater: bad signature aborts swap and keeps v1",
          rDeny == YWMacUpdaterResultCodeSignFailed && [vAfterDeny isEqualToString:@"v1-old"]);

  /* 5.3 拉起新版失败时自动二次 renamex_np(RENAME_SWAP) 回滚回旧包 v1 */
  YWMacUpdaterResult rRollback = [YWMacUpdater applyAtomicSwapFromStagedApp:stagedApp
      toTargetApp:targetApp
      requirement:@"test-req"
      daemonPid:0
      drainWaitMs:100u
      verifyHook:^BOOL(NSString *p, NSString *req, NSError **outE) {
        (void)p;
        (void)req;
        (void)outE;
        return YES;
      }
      launchHook:^BOOL(NSString *tPath, NSError **outE) {
        (void)outE;
        /* 校验此刻目标确实已原子交换成 v2，随后模拟拉起失败触发回滚 */
        NSString *cur = [NSString
            stringWithContentsOfFile:[tPath stringByAppendingPathComponent:@"Contents/version.txt"]
                            encoding:NSUTF8StringEncoding
                               error:nil];
        t_check("updater rollback hook observed swapped v2 before rollback",
                [cur isEqualToString:@"v2-new"]);
        return NO;
      }
      outError:&err];
  NSString *vAfterRollback = [NSString
      stringWithContentsOfFile:[targetApp stringByAppendingPathComponent:@"Contents/version.txt"]
                      encoding:NSUTF8StringEncoding
                         error:nil];
  t_check("updater: launch failure atomically rolls back to v1-old",
          rRollback == YWMacUpdaterResultLaunchFailedRolledBack &&
              [vAfterRollback isEqualToString:@"v1-old"]);

  /* 5.4 完整成功路径：renamex_np(RENAME_SWAP) 原子替换成 v2 并清理旧 staged 目录 */
  YWMacUpdaterResult rOk = [YWMacUpdater applyAtomicSwapFromStagedApp:stagedApp
      toTargetApp:targetApp
      requirement:@"test-req"
      daemonPid:0
      drainWaitMs:100u
      verifyHook:^BOOL(NSString *p, NSString *req, NSError **outE) {
        (void)p;
        (void)req;
        (void)outE;
        return YES;
      }
      launchHook:^BOOL(NSString *tPath, NSError **outE) {
        (void)tPath;
        (void)outE;
        return YES;
      }
      outError:&err];
  NSString *vAfterOk = [NSString
      stringWithContentsOfFile:[targetApp stringByAppendingPathComponent:@"Contents/version.txt"]
                      encoding:NSUTF8StringEncoding
                         error:nil];
  t_check("updater: atomic RENAME_SWAP succeeds -> v2-new and old staged removed",
          rOk == YWMacUpdaterResultOK && [vAfterOk isEqualToString:@"v2-new"] &&
              ![fm fileExistsAtPath:stagedApp]);

  [fm removeItemAtPath:root error:nil];
}

/* ==================== 6. 真实本地 UDS Socket Mock 服务端 + yw_shell_ipc 联调测试
 * ==================== */

typedef struct t_mock_srv
{
  int iListenFd;
  _Atomic int iStop;
  _Atomic int iHangMode;
  _Atomic uint8_t u8Lang;
  _Atomic uint8_t u8VoiceLang;
  _Atomic uint8_t u8VoiceEnabled;
  _Atomic uint8_t u8VoiceFloatBtn;
  char acVoiceMicDev[128];
  _Atomic int iVoiceOverride;
  _Atomic int iSetLangCommit;
  _Atomic int iPushLangChangedOnSetLang;
  _Atomic int iHasCustomHotkey;
  uint8_t au8HotkeyBlob[12];
  _Atomic uint64_t u64NextUtterId;
  _Atomic int iVoiceStartCount;
  _Atomic int iVoiceStopCount;
  _Atomic int iVoiceCancelCount;
  _Atomic int iKeyEventCount;
  _Atomic int iModEventCount;
  _Atomic int iPushFinalOnStop;
  _Atomic int iStopRespVoiceStateMode; /* 0=legacy empty, 1=IDLE(0), 2=ASR(2) */
  _Atomic int iStatefulPreedit;
  _Atomic int iEscClearCount;
  char acPreeditBuf[64];
  char aacHotwords[16][64];
  _Atomic int iHotwordCount;
  _Atomic int iStatefulModel;
  _Atomic int iModelListOnlyVad;
  _Atomic int iModelDeleteStatus;
  _Atomic uint8_t u8QwenModelState;
  _Atomic uint64_t u64QwenDoneBytes;
  _Atomic int iModelDownloadCount;
  _Atomic int iModelCancelCount;
  _Atomic int iModelDeleteCount;
  _Atomic int iDeletedSileroVadCount;
  char acCustomModelDir[256];
  char acLastDeletedModelId[64];
  char acSockPath[104];
  pthread_t stTid;
} t_mock_srv_st;

static int t_write_all_fd(int fd, const void *buf, size_t len)
{
  const uint8_t *p = (const uint8_t *)buf;
  size_t off = 0u;
  while (off < len)
  {
    ssize_t n = write(fd, p + off, len - off);
    if (n > 0)
    {
      off += (size_t)n;
    }
    else if (n < 0 && errno == EINTR)
    {
      continue;
    }
    else
    {
      return -1;
    }
  }
  return 0;
}

static int t_read_exact_fd(int fd, void *buf, size_t len, _Atomic int *stop)
{
  uint8_t *p = (uint8_t *)buf;
  size_t off = 0u;
  while (off < len && atomic_load(stop) == 0)
  {
    struct pollfd pfd = {fd, POLLIN, 0};
    int pr = poll(&pfd, 1, 20);
    if (pr == 0)
    {
      continue;
    }
    if (pr < 0)
    {
      return -1;
    }
    ssize_t n = read(fd, p + off, len - off);
    if (n <= 0)
    {
      return -1;
    }
    off += (size_t)n;
  }
  return (off == len) ? 0 : -1;
}

static void t_send_resp(int fd, uint32_t reqId, int32_t status, const uint8_t *body, size_t len)
{
  uint8_t hdr[DM_FRAME_HEAD];
  dm_frame_head_st h;
  memset(&h, 0, sizeof(h));
  h.u16Magic = DM_FRAME_MAGIC;
  h.u8Ver = DM_FRAME_VER;
  h.u8Hlen = DM_FRAME_HLEN_MIN;
  h.u8Type = DM_FRAME_T_RESP;
  h.u.stResp.i32Status = status;
  h.u.stResp.u32ReqID = reqId;
  h.u32Len = (uint32_t)len;
  (void)dm_frame_put(hdr, &h);
  (void)t_write_all_fd(fd, hdr, sizeof(hdr));
  if (len > 0u && body != NULL)
  {
    (void)t_write_all_fd(fd, body, len);
  }
}

static void t_send_notify(int fd, uint16_t topic, uint32_t seq, const uint8_t *body, size_t len)
{
  uint8_t hdr[DM_FRAME_HEAD];
  dm_frame_head_st h;
  memset(&h, 0, sizeof(h));
  h.u16Magic = DM_FRAME_MAGIC;
  h.u8Ver = DM_FRAME_VER;
  h.u8Hlen = DM_FRAME_HLEN_MIN;
  h.u8Type = DM_FRAME_T_NOTIFY;
  h.u.stNotify.u16TopicID = topic;
  h.u.stNotify.u16SubID = 0u;
  h.u.stNotify.u32Seq = seq;
  h.u32Len = (uint32_t)len;
  (void)dm_frame_put(hdr, &h);
  (void)t_write_all_fd(fd, hdr, sizeof(hdr));
  if (len > 0u && body != NULL)
  {
    (void)t_write_all_fd(fd, body, len);
  }
}

static void *t_mock_srv_main(void *arg)
{
  t_mock_srv_st *srv = (t_mock_srv_st *)arg;
  while (atomic_load(&srv->iStop) == 0)
  {
    struct pollfd lpfd = {srv->iListenFd, POLLIN, 0};
    if (poll(&lpfd, 1, 20) <= 0)
    {
      continue;
    }
    int cfd = accept(srv->iListenFd, NULL, NULL);
    if (cfd < 0)
    {
      continue;
    }
    while (atomic_load(&srv->iStop) == 0)
    {
      uint8_t hdr[DM_FRAME_HEAD];
      dm_frame_head_st h;
      if (t_read_exact_fd(cfd, hdr, sizeof(hdr), &srv->iStop) != 0)
      {
        break;
      }
      if (dm_frame_get(hdr, &h) != 0 || h.u32Len > DM_PLUG_FRAME_MAX)
      {
        break;
      }
      uint8_t *reqBody = NULL;
      if (h.u32Len > 0u)
      {
        reqBody = (uint8_t *)malloc(h.u32Len);
        if (reqBody == NULL || t_read_exact_fd(cfd, reqBody, h.u32Len, &srv->iStop) != 0)
        {
          free(reqBody);
          break;
        }
      }
      if (atomic_load(&srv->iHangMode) != 0)
      {
        /* 模拟守护进程卡死：故意不回包触发 80ms Fail-Open */
        free(reqBody);
        usleep(120000u);
        continue;
      }

      uint8_t resp[1024];
      dm_tlv_wr_st wr;
      dm_tlv_wr_init(&wr, resp, sizeof(resp));
      uint16_t op = h.u.stReq.u16OpID;
      uint32_t rid = h.u.stReq.u32ReqID;

      if (op == YW_OP_IME_SYNC_SNAPSHOT)
      {
        uint8_t curLang = atomic_load(&srv->u8Lang);
        uint8_t curVoice =
            (atomic_load(&srv->iVoiceOverride) != 0) ? atomic_load(&srv->u8VoiceEnabled) : 1u;
        if (curLang == 0u)
        {
          curLang = YWMacLangZH;
        }
        (void)dm_tlv_put_u64(&wr, YW_T_STATE_SEQ, 7u);
        (void)dm_tlv_put_u8(&wr, YW_T_LANG, curLang);
        (void)dm_tlv_put_u8(&wr, YW_T_VOICE_LANG, atomic_load(&srv->u8VoiceLang));
        (void)dm_tlv_put_u8(&wr, YW_T_VOICE_ENABLED, curVoice);
        (void)dm_tlv_put_str(&wr, YW_T_VOICE_MIC_DEV, srv->acVoiceMicDev);
        (void)dm_tlv_put_u8(&wr, YW_T_VOICE_FLOAT_BTN, atomic_load(&srv->u8VoiceFloatBtn));
        if (atomic_load(&srv->iHasCustomHotkey) != 0)
        {
          (void)dm_tlv_put_bytes(&wr, YW_T_HOTKEY_BLOB, srv->au8HotkeyBlob, 12u);
        }
        (void)dm_tlv_put_u16(&wr, YW_T_IDLE_MIN, 5u);
        t_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
      }
      else if (op == YW_OP_IME_SET_LANG && reqBody != NULL)
      {
        dm_tlv_rd_st rd;
        dm_tlv_item_st it;
        dm_tlv_rd_init(&rd, reqBody, h.u32Len);
        while (1 == dm_tlv_next(&rd, &it))
        {
          uint8_t v = 0u;
          if (it.u16Tag == YW_T_LANG && dm_tlv_as_u8(&it, &v))
          {
            atomic_store(&srv->u8Lang, v);
          }
        }
        if (atomic_load(&srv->iPushLangChangedOnSetLang) != 0)
        {
          uint8_t nbuf[256];
          dm_tlv_wr_st nwr;
          dm_tlv_wr_init(&nwr, nbuf, sizeof(nbuf));
          (void)dm_tlv_put_u64(&nwr, YW_T_STATE_SEQ, 42u);
          (void)dm_tlv_put_u8(&nwr, YW_T_LANG, YWMacLangEN);
          (void)dm_tlv_put_u8(&nwr, YW_T_SHOW_CAPSULE, 0u);
          (void)dm_tlv_put_u64(&nwr, YW_T_SESSION_ID, 0u);
          (void)dm_tlv_put_str(&nwr, YW_T_COMMIT_TEXT, "yiwei");
          (void)dm_tlv_put_u8(&nwr, YW_T_CAND_CLEAR, 1u);
          t_send_notify(cfd, YW_TOPIC_IME_LANG_CHANGED, 42u, nbuf, dm_tlv_wr_len(&nwr));
        }
        if (atomic_load(&srv->iSetLangCommit) != 0)
        {
          (void)dm_tlv_put_str(&wr, YW_T_COMMIT_TEXT, "yiwei");
          t_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
        }
        else
        {
          t_send_resp(cfd, rid, 0, NULL, 0u);
        }
      }
      else if (op == YW_OP_AUDIO_LIST_DEVICES)
      {
        (void)dm_tlv_put_str(&wr, YW_T_AUDIO_DEV_NAME, "Mac mini 麦克风");
        (void)dm_tlv_put_u8(&wr, YW_T_AUDIO_DEV_DEFAULT, 1u);
        (void)dm_tlv_put_str(&wr, YW_T_AUDIO_DEV_NAME, "DJI Mic");
        (void)dm_tlv_put_u8(&wr, YW_T_AUDIO_DEV_DEFAULT, 0u);
        t_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
      }
      else if (op == YW_OP_SETTINGS_GET_ALL)
      {
        (void)dm_tlv_put_u32(&wr, YW_T_CFG_VER, 3u);
        (void)dm_tlv_put_u8(&wr, YW_T_VOICE_LANG, atomic_load(&srv->u8VoiceLang));
        (void)dm_tlv_put_u8(
            &wr, YW_T_VOICE_ENABLED,
            (atomic_load(&srv->iVoiceOverride) != 0) ? atomic_load(&srv->u8VoiceEnabled) : 1u);
        (void)dm_tlv_put_str(&wr, YW_T_VOICE_MIC_DEV, srv->acVoiceMicDev);
        (void)dm_tlv_put_u8(&wr, YW_T_VOICE_FLOAT_BTN, atomic_load(&srv->u8VoiceFloatBtn));
        t_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
      }
      else if (op == YW_OP_SETTINGS_UPDATE &&
               (h.u.stReq.u16SubOp == YW_SUBOP_SETTINGS_VOICE_ENABLED ||
                h.u.stReq.u16SubOp == YW_SUBOP_SETTINGS_VOICE_LANG ||
                h.u.stReq.u16SubOp == YW_SUBOP_SETTINGS_VOICE_MIC ||
                h.u.stReq.u16SubOp == YW_SUBOP_SETTINGS_VOICE_FLOAT_BTN ||
                h.u.stReq.u16SubOp == YW_SUBOP_SETTINGS_HOTKEY) &&
               reqBody != NULL)
      {
        int32_t hkStatus = 0;
        dm_tlv_rd_st rd;
        dm_tlv_item_st it;
        dm_tlv_rd_init(&rd, reqBody, h.u32Len);
        while (1 == dm_tlv_next(&rd, &it))
        {
          uint8_t v = 0u;
          if (it.u16Tag == YW_T_VOICE_ENABLED && dm_tlv_as_u8(&it, &v))
          {
            atomic_store(&srv->u8VoiceEnabled, v);
            atomic_store(&srv->iVoiceOverride, 1);
          }
          else if (it.u16Tag == YW_T_VOICE_LANG && dm_tlv_as_u8(&it, &v))
          {
            atomic_store(&srv->u8VoiceLang, v);
          }
          else if (it.u16Tag == YW_T_VOICE_MIC_DEV)
          {
            (void)dm_tlv_as_cstr(&it, srv->acVoiceMicDev, sizeof(srv->acVoiceMicDev));
          }
          else if (it.u16Tag == YW_T_VOICE_FLOAT_BTN && dm_tlv_as_u8(&it, &v))
          {
            atomic_store(&srv->u8VoiceFloatBtn, v);
          }
          else if (it.u16Tag == YW_T_HOTKEY_BLOB && it.u32Len == 12u && it.pu8Val != NULL)
          {
            yw_mac_hotkey_st decHk;
            if (yw_mac_hotkey_decode(it.pu8Val, &decHk) == YW_ERR_OK)
            {
              memcpy(srv->au8HotkeyBlob, it.pu8Val, 12u);
              atomic_store(&srv->iHasCustomHotkey, 1);
            }
            else
            {
              hkStatus = YW_ERR_HOTKEY_INVALID;
            }
          }
        }
        t_send_resp(cfd, rid, hkStatus, NULL, 0u);
      }
      else if (op == YW_OP_VOICE_START)
      {
        uint64_t uid = atomic_fetch_add(&srv->u64NextUtterId, 1u) + 1u;
        atomic_fetch_add(&srv->iVoiceStartCount, 1);
        (void)dm_tlv_put_u64(&wr, YW_T_UTTER_ID, uid);
        t_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
      }
      else if (op == YW_OP_VOICE_STOP)
      {
        atomic_fetch_add(&srv->iVoiceStopCount, 1);
        uint64_t uid = 1u;
        if (reqBody != NULL)
        {
          dm_tlv_rd_st rd;
          dm_tlv_item_st it;
          dm_tlv_rd_init(&rd, reqBody, h.u32Len);
          while (1 == dm_tlv_next(&rd, &it))
          {
            if (it.u16Tag == YW_T_UTTER_ID)
            {
              (void)dm_tlv_as_u64(&it, &uid);
            }
          }
        }
        if (atomic_load(&srv->iPushFinalOnStop) != 0)
        {
          uint8_t nbuf[256];
          dm_tlv_wr_st nwr;
          dm_tlv_wr_init(&nwr, nbuf, sizeof(nbuf));
          (void)dm_tlv_put_u64(&nwr, YW_T_UTTER_ID, uid);
          (void)dm_tlv_put_u8(&nwr, YW_T_VOICE_STATE, YWMacVoiceStateIdle);
          (void)dm_tlv_put_str(&nwr, YW_T_RAW_TEXT, "语音识别上屏");
          (void)dm_tlv_put_str(&nwr, YW_T_FINAL_TEXT, "语音识别上屏");
          t_send_notify(cfd, YW_TOPIC_VOICE_STATE, (uint32_t)uid, nbuf, dm_tlv_wr_len(&nwr));
        }
        int stopStateMode = atomic_load(&srv->iStopRespVoiceStateMode);
        if (stopStateMode == 1)
        {
          (void)dm_tlv_put_u8(&wr, YW_T_VOICE_STATE, YWMacVoiceStateIdle);
          t_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
        }
        else if (stopStateMode == 2)
        {
          (void)dm_tlv_put_u8(&wr, YW_T_VOICE_STATE, YWMacVoiceStateAsr);
          t_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
        }
        else
        {
          t_send_resp(cfd, rid, 0, NULL, 0u);
        }
      }
      else if (op == YW_OP_VOICE_CANCEL)
      {
        atomic_fetch_add(&srv->iVoiceCancelCount, 1);
        t_send_resp(cfd, rid, 0, NULL, 0u);
      }
      else if (op == YW_OP_MODEL_LIST)
      {
        const char *mDir =
            (srv->acCustomModelDir[0] != '\0') ? srv->acCustomModelDir : "/tmp/yw_models";
        uint8_t qSt = (atomic_load(&srv->iStatefulModel) != 0)
                          ? atomic_load(&srv->u8QwenModelState)
                          : (uint8_t)YWMacModelStateStandby;
        uint64_t qDone = (atomic_load(&srv->iStatefulModel) != 0)
                             ? atomic_load(&srv->u64QwenDoneBytes)
                             : 580000000u;
        (void)dm_tlv_put_str(&wr, YW_T_MODEL_DIR, mDir);
        (void)dm_tlv_put_str(&wr, YW_T_MODEL_ID, "silero-vad");
        (void)dm_tlv_put_u8(&wr, YW_T_MODEL_STATE, YWMacModelStateStandby);
        (void)dm_tlv_put_u64(&wr, YW_T_TOTAL_BYTES, 2327524u);
        (void)dm_tlv_put_u64(&wr, YW_T_DONE_BYTES, 2327524u);
        if (atomic_load(&srv->iModelListOnlyVad) == 0)
        {
          (void)dm_tlv_put_str(&wr, YW_T_MODEL_ID, "qwen3-asr-0.6b-int8");
          (void)dm_tlv_put_u8(&wr, YW_T_MODEL_STATE, qSt);
          (void)dm_tlv_put_u64(&wr, YW_T_TOTAL_BYTES, 580000000u);
          (void)dm_tlv_put_u64(&wr, YW_T_DONE_BYTES, qDone);
        }
        t_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
      }
      else if (op == YW_OP_MODEL_DOWNLOAD)
      {
        atomic_fetch_add(&srv->iModelDownloadCount, 1);
        if (atomic_load(&srv->iStatefulModel) != 0)
        {
          atomic_store(&srv->u8QwenModelState, YWMacModelStateDownloading);
          atomic_store(&srv->u64QwenDoneBytes, 290000000u);
        }
        t_send_resp(cfd, rid, 0, NULL, 0u);
      }
      else if (op == YW_OP_MODEL_CANCEL)
      {
        atomic_fetch_add(&srv->iModelCancelCount, 1);
        if (atomic_load(&srv->iStatefulModel) != 0)
        {
          atomic_store(&srv->u8QwenModelState, YWMacModelStateNone);
          atomic_store(&srv->u64QwenDoneBytes, 0u);
        }
        t_send_resp(cfd, rid, 0, NULL, 0u);
      }
      else if (op == YW_OP_MODEL_DELETE)
      {
        char delId[64];
        delId[0] = '\0';
        if (reqBody != NULL)
        {
          dm_tlv_rd_st rd;
          dm_tlv_item_st it;
          dm_tlv_rd_init(&rd, reqBody, h.u32Len);
          while (1 == dm_tlv_next(&rd, &it))
          {
            if (it.u16Tag == YW_T_MODEL_ID)
            {
              (void)dm_tlv_as_cstr(&it, delId, sizeof(delId));
            }
          }
        }
        (void)snprintf(srv->acLastDeletedModelId, sizeof(srv->acLastDeletedModelId), "%s", delId);
        if (strcmp(delId, "silero-vad") == 0)
        {
          atomic_fetch_add(&srv->iDeletedSileroVadCount, 1);
        }
        atomic_fetch_add(&srv->iModelDeleteCount, 1);
        if (atomic_load(&srv->iStatefulModel) != 0)
        {
          atomic_store(&srv->u8QwenModelState, YWMacModelStateNone);
          atomic_store(&srv->u64QwenDoneBytes, 0u);
        }
        t_send_resp(cfd, rid, atomic_load(&srv->iModelDeleteStatus), NULL, 0u);
      }
      else if (op == YW_OP_IME_KEY_EVENT)
      {
        atomic_fetch_add(&srv->iKeyEventCount, 1);
        if (atomic_load(&srv->iStatefulPreedit) != 0 && reqBody != NULL)
        {
          uint32_t kc = 0u;
          dm_tlv_rd_st rd;
          dm_tlv_item_st it;
          dm_tlv_rd_init(&rd, reqBody, h.u32Len);
          while (1 == dm_tlv_next(&rd, &it))
          {
            if (it.u16Tag == YW_T_KEYCODE)
            {
              (void)dm_tlv_as_u32(&it, &kc);
            }
          }
          if (kc == 0xFF1Bu)
          {
            atomic_fetch_add(&srv->iEscClearCount, 1);
            srv->acPreeditBuf[0] = '\0';
            (void)dm_tlv_put_u8(&wr, YW_T_HANDLED, 1u);
            (void)dm_tlv_put_u8(&wr, YW_T_CAND_CLEAR, 1u);
            (void)dm_tlv_put_u32(&wr, YW_T_PAGE_GEN, 20u);
            t_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
          }
          else if (kc >= 'a' && kc <= 'z')
          {
            size_t curLen = strlen(srv->acPreeditBuf);
            if (curLen + 1u < sizeof(srv->acPreeditBuf))
            {
              srv->acPreeditBuf[curLen] = (char)kc;
              srv->acPreeditBuf[curLen + 1u] = '\0';
            }
            (void)dm_tlv_put_u8(&wr, YW_T_HANDLED, 1u);
            (void)dm_tlv_put_str(&wr, YW_T_PREEDIT, srv->acPreeditBuf);
            (void)dm_tlv_put_u32(&wr, YW_T_PAGE_GEN, 21u);
            (void)dm_tlv_put_u8(&wr, YW_T_FOCUS_IDX, 0u);
            (void)dm_tlv_put_str(&wr, YW_T_CAND_TEXT, "你好");
            (void)dm_tlv_put_u8(&wr, YW_T_CAND_KIND, (uint8_t)YW_CAND_KIND_RIME);
            t_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
          }
          else
          {
            (void)dm_tlv_put_u8(&wr, YW_T_HANDLED, 0u);
            t_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
          }
        }
        else
        {
          (void)dm_tlv_put_u8(&wr, YW_T_HANDLED, 1u);
          (void)dm_tlv_put_str(&wr, YW_T_PREEDIT, "yi'wei");
          (void)dm_tlv_put_u32(&wr, YW_T_PAGE_GEN, 19u);
          (void)dm_tlv_put_u8(&wr, YW_T_FOCUS_IDX, 0u);
          const char *cands[7] = {"一苇", "以为", "依偎", "一味", "一维", "一位", "遗忘"};
          for (int i = 0; i < 7; i++)
          {
            (void)dm_tlv_put_str(&wr, YW_T_CAND_TEXT, cands[i]);
            (void)dm_tlv_put_u8(&wr, YW_T_CAND_KIND, (uint8_t)YW_CAND_KIND_RIME);
          }
          t_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
        }
      }
      else if (op == YW_OP_IME_MOD_EVENT)
      {
        atomic_fetch_add(&srv->iModEventCount, 1);
        (void)dm_tlv_put_u8(&wr, YW_T_LANG, YWMacLangEN);
        (void)dm_tlv_put_u8(&wr, YW_T_SHOW_CAPSULE, 1u);
        t_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
      }
      else if (op == YW_OP_UPDATER_CHECK)
      {
        /* 顺带在 RESP 前发送 NOTIFY（测试延迟派发：发现新版蓝点 + 语音状态 + 模型篡改红点） */
        uint8_t nbuf[256];
        dm_tlv_wr_st nwr;
        dm_tlv_wr_init(&nwr, nbuf, sizeof(nbuf));
        (void)dm_tlv_put_u8(&nwr, YW_T_UPD_STATE, YWMacUpdaterStateAvailable);
        (void)dm_tlv_put_str(&nwr, YW_T_UPD_VER, "0.2.0");
        t_send_notify(cfd, YW_TOPIC_UPDATER_STATE, 1u, nbuf, dm_tlv_wr_len(&nwr));

        dm_tlv_wr_init(&nwr, nbuf, sizeof(nbuf));
        (void)dm_tlv_put_u64(&nwr, YW_T_UTTER_ID, 99u);
        (void)dm_tlv_put_u8(&nwr, YW_T_VOICE_STATE, YWMacVoiceStateIdle);
        (void)dm_tlv_put_str(&nwr, YW_T_RAW_TEXT, "一苇");
        (void)dm_tlv_put_str(&nwr, YW_T_FINAL_TEXT, "一苇");
        t_send_notify(cfd, YW_TOPIC_VOICE_STATE, 2u, nbuf, dm_tlv_wr_len(&nwr));

        (void)dm_tlv_put_u8(&wr, YW_T_UPD_STATE, YWMacUpdaterStateAvailable);
        t_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
      }
      else if (op == YW_OP_MODEL_VERIFY_NOW)
      {
        uint8_t nbuf[256];
        dm_tlv_wr_st nwr;
        dm_tlv_wr_init(&nwr, nbuf, sizeof(nbuf));
        (void)dm_tlv_put_str(&nwr, YW_T_MODEL_ID, "qwen3-asr-0.6b-int8");
        (void)dm_tlv_put_u8(&nwr, YW_T_MODEL_STATE, YWMacModelStateTampered);
        (void)dm_tlv_put_i32(&nwr, YW_T_ERR_CODE, YW_ERR_MODEL_TAMPERED);
        t_send_notify(cfd, YW_TOPIC_MODEL_STATE, 3u, nbuf, dm_tlv_wr_len(&nwr));

        (void)dm_tlv_put_u8(&wr, YW_T_MODEL_STATE, YWMacModelStateTampered);
        t_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
      }
      else if (op == YW_OP_HOTWORD_LIST)
      {
        int cnt = atomic_load(&srv->iHotwordCount);
        if (cnt > 16)
        {
          cnt = 16;
        }
        for (int i = 0; i < cnt; i++)
        {
          if (srv->aacHotwords[i][0] != '\0')
          {
            (void)dm_tlv_put_str(&wr, YW_T_WORD_UTF8, srv->aacHotwords[i]);
          }
        }
        (void)dm_tlv_put_u32(&wr, YW_T_AUTO_CNT, 0u);
        t_send_resp(cfd, rid, 0, resp, dm_tlv_wr_len(&wr));
      }
      else if (op == YW_OP_HOTWORD_DELETE && reqBody != NULL)
      {
        char target[64];
        target[0] = '\0';
        dm_tlv_rd_st rd;
        dm_tlv_item_st it;
        dm_tlv_rd_init(&rd, reqBody, h.u32Len);
        while (1 == dm_tlv_next(&rd, &it))
        {
          if (it.u16Tag == YW_T_WORD_UTF8)
          {
            (void)dm_tlv_as_cstr(&it, target, sizeof(target));
          }
        }
        int cnt = atomic_load(&srv->iHotwordCount);
        if (cnt > 16)
        {
          cnt = 16;
        }
        for (int i = 0; i < cnt; i++)
        {
          if (strcmp(srv->aacHotwords[i], target) == 0)
          {
            for (int j = i; j + 1 < cnt; j++)
            {
              memcpy(srv->aacHotwords[j], srv->aacHotwords[j + 1], sizeof(srv->aacHotwords[j]));
            }
            cnt--;
            srv->aacHotwords[cnt][0] = '\0';
            atomic_store(&srv->iHotwordCount, cnt);
            break;
          }
        }
        t_send_resp(cfd, rid, 0, NULL, 0u);
      }
      else
      {
        t_send_resp(cfd, rid, 0, NULL, 0u);
      }
      free(reqBody);
    }
    close(cfd);
  }
  return NULL;
}

@interface YWTestObserver : NSObject <YWMacUdsClientObserver>
@property(nonatomic, assign) NSInteger voiceEvents;
@property(nonatomic, copy, nullable) NSString *lastFinalText;
@property(nonatomic, assign) NSInteger updaterEvents;
@property(nonatomic, assign) YWMacUpdaterState lastUpdState;
@end

@implementation YWTestObserver
- (void)udsClient:(YWMacUdsClient *)client didReceiveVoiceEvent:(YWMacVoiceEvent *)event
{
  (void)client;
  _voiceEvents++;
  _lastFinalText = event.finalText;
}
- (void)udsClient:(YWMacUdsClient *)client didUpdateUpdaterInfo:(YWMacUpdaterInfo *)info
{
  (void)client;
  _updaterEvents++;
  _lastUpdState = info.state;
}
@end

static void test_uds_ipc_and_popover_integration(void)
{
  t_mock_srv_st srv;
  memset(&srv, 0, sizeof(srv));
  srv.iListenFd = -1;
  atomic_init(&srv.iStop, 0);
  atomic_init(&srv.iHangMode, 0);
  (void)snprintf(srv.acSockPath, sizeof(srv.acSockPath), "/tmp/yw_mac_test_%d.sock", (int)getpid());
  (void)unlink(srv.acSockPath);

  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un addr;
  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  memcpy(addr.sun_path, srv.acSockPath, strlen(srv.acSockPath) + 1u);
  int okBind = (fd >= 0 && bind(fd, (const struct sockaddr *)&addr, (socklen_t)sizeof(addr)) == 0 &&
                listen(fd, 4) == 0);
  t_check("uds mock server bind/listen", okBind != 0);
  if (!okBind)
  {
    if (fd >= 0)
    {
      close(fd);
    }
    return;
  }
  srv.iListenFd = fd;
  pthread_create(&srv.stTid, NULL, t_mock_srv_main, &srv);

  NSString *ep = [NSString stringWithUTF8String:srv.acSockPath];
  YWMacUdsClient *client = [[YWMacUdsClient alloc] initWithEndpoint:ep
                                                               role:YW_CLIENT_ROLE_TRAY_PANEL];
  YWTestObserver *obs = [[YWTestObserver alloc] init];
  [client addObserver:obs];

  /* 312px 下拉面板实例（不安装系统状态栏图标以便无头测试） */
  YWMacStatusPopover *pop = [[YWMacStatusPopover alloc] initWithClient:client installStatusItem:NO];
  t_check("popover width strictly 312px", fabs(pop.popoverWidth - 312.0) < 0.01);
  [pop toggleExpanded];
  t_check("popover in-place expand toggles", pop.expanded);

  /* 1. SYNC_SNAPSHOT */
  YWMacSettingsSnapshot *snap = nil;
  t_check("uds: SYNC_SNAPSHOT returns ZH & idle=5",
          [client syncSnapshotWithSessionId:1u timeoutMs:500u outSnapshot:&snap] && snap != nil &&
              snap.lang == YWMacLangZH && snap.idleMin == 5u &&
              client.ipcState == YW_IPC_ST_CONNECTED);

  /* 1b. 模型列表 + 模型下载/取消/删除 RPC */
  NSArray<YWMacModelItem *> *models = nil;
  NSString *modelDir = nil;
  t_check("uds: MODEL_LIST returns silero-vad & qwen3-asr-0.6b-int8 standby models",
          [client fetchModelList:&models outModelDir:&modelDir] && models.count == 2 &&
              [models[0].modelId isEqualToString:@"silero-vad"] &&
              [models[1].modelId isEqualToString:@"qwen3-asr-0.6b-int8"]);
  [pop refreshFromDaemon];
  (void)[client pumpNotify];
  t_check("uds: download/cancel/delete model RPCs succeed",
          [client downloadModel:@"silero-vad" mirrorIdx:0u] &&
              [client cancelModelDownload:@"silero-vad"] && [client deleteModel:@"silero-vad"]);

  /* 2. KEY_EVENT -> 7 candidates + preedit + pageGen */
  YWMacCandPage *page = nil;
  t_check("uds: KEY_EVENT returns 7 candidates & pageGen=19",
          [client sendKeyEventWithSessionId:1u
                                    keycode:'y'
                                       mods:0u
                                       isUp:NO
                                secureField:NO
                                    outPage:&page] &&
              page != nil && page.handled && page.candidates.count == 7 && page.pageGen == 19u &&
              [page.preedit isEqualToString:@"yi'wei"]);

  /* 3. MOD_EVENT -> Shift tap switches to EN with showCapsule=YES */
  YWMacLang outLang = YWMacLangZH;
  BOOL showCap = NO;
  t_check("uds: MOD_EVENT returns EN + showCapsule=YES",
          [client sendModEventWithSessionId:1u
                                     modKey:YWMacModKeyLShift
                                     action:YWMacModActionUp
                                     monoMs:200u
                                    outLang:&outLang
                             outShowCapsule:&showCap
                                  outCommit:NULL] &&
              outLang == YWMacLangEN && showCap);

  /* 4. UPDATER_CHECK -> 触发在途 NOTIFY（更新蓝点 + 语音上屏），pumpNotify 后派发 */
  t_check("uds: UPDATER_CHECK succeeds", [client checkUpdaterNow]);
  NSInteger pumped = [client pumpNotify];
  t_check("uds: pumpNotify dispatches UPDATER_STATE & VOICE_STATE",
          pumped >= 2 && obs.updaterEvents == 1 && obs.lastUpdState == YWMacUpdaterStateAvailable &&
              obs.voiceEvents == 1 && [obs.lastFinalText isEqualToString:@"一苇"]);
  t_check("popover: update available activates BLUE dot (#2B6EF2), NOT red",
          pop.hasUpdateAvailable && !pop.hasSecurityAlert &&
              pop.currentBadgeState.dotBadge == YWMacBadgeKindUpdateAvailable &&
              pop.currentBadgeState.dotHex == YW_COLOR_UPDATE_BLUE_HEX);

  /* 5. MODEL_VERIFY_NOW 触发篡改广播 -> 面板升级为 RED dot (#C24A32) 覆盖蓝点 */
  t_check("uds: MODEL_VERIFY_NOW succeeds", [client verifyModelNow:@"qwen3-asr-0.6b-int8"]);
  (void)[client pumpNotify];
  t_check("popover: model tamper activates RED dot (#C24A32) overriding blue dot",
          pop.hasSecurityAlert && pop.hasUpdateAvailable &&
              pop.currentBadgeState.dotBadge == YWMacBadgeKindSecurityAlert &&
              pop.currentBadgeState.dotHex == YW_COLOR_ALERT_RED_HEX);

  /* 7. Fail-Open 80ms 超时熔断实测（服务端挂起，连败 2 次切入 FAIL_OPEN） */
  atomic_store(&srv.iHangMode, 1);
  uint64_t t0 = yw_mac_mono_ms();
  BOOL k1 = [client sendKeyEventWithSessionId:1u
                                      keycode:'a'
                                         mods:0u
                                         isUp:NO
                                  secureField:NO
                                      outPage:NULL];
  uint64_t dt1 = yw_mac_mono_ms() - t0;
  t_check("uds fail-open: 1st timeout <= 160ms -> DEGRADED",
          !k1 && dt1 < 160u && client.ipcState == YW_IPC_ST_DEGRADED);

  BOOL k2 = [client sendKeyEventWithSessionId:1u
                                      keycode:'b'
                                         mods:0u
                                         isUp:NO
                                  secureField:NO
                                      outPage:NULL];
  t_check("uds fail-open: 2nd timeout -> FAIL_OPEN",
          !k2 && client.ipcState == YW_IPC_ST_FAIL_OPEN && client.isFailOpen);

  /* Fail-Open 退避期内第 3 次按键 O(1) < 10ms 立即直通返回 */
  uint64_t t2 = yw_mac_mono_ms();
  BOOL k3 = [client sendKeyEventWithSessionId:1u
                                      keycode:'c'
                                         mods:0u
                                         isUp:NO
                                  secureField:NO
                                      outPage:NULL];
  uint64_t dt3 = yw_mac_mono_ms() - t2;
  t_check("uds fail-open: 3rd key O(1) instant pass-through (<10ms)", !k3 && dt3 < 10u);

  atomic_store(&srv.iStop, 1);
  pthread_join(srv.stTid, NULL);
  close(srv.iListenFd);
  (void)unlink(srv.acSockPath);
}

static void test_bundled_daemon_autolaunch(void)
{
  NSFileManager *fm = [NSFileManager defaultManager];
  NSString *tmpRoot = [NSString stringWithFormat:@"/tmp/yw_mac_bundle_test_%d", (int)getpid()];
  NSString *appDir = [tmpRoot stringByAppendingPathComponent:@"Yiwei.app"];
  NSString *contentsDir = [appDir stringByAppendingPathComponent:@"Contents"];
  NSString *macosDir = [contentsDir stringByAppendingPathComponent:@"MacOS"];
  NSString *resDir = [contentsDir stringByAppendingPathComponent:@"Resources"];
  NSString *rimeDir = [resDir stringByAppendingPathComponent:@"rime"];
  NSString *daemonBin = [macosDir stringByAppendingPathComponent:@"yiwei_d"];
  NSString *plistPath = [contentsDir stringByAppendingPathComponent:@"Info.plist"];

  [fm removeItemAtPath:tmpRoot error:nil];
  [fm createDirectoryAtPath:macosDir withIntermediateDirectories:YES attributes:nil error:nil];
  [fm createDirectoryAtPath:rimeDir withIntermediateDirectories:YES attributes:nil error:nil];

  NSString *plistXml = @"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                        "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
                        "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                        "<plist version=\"1.0\"><dict>"
                        "<key>CFBundleIdentifier</key><string>org.yiwei.test.bundle</string>"
                        "<key>CFBundleExecutable</key><string>Yiwei</string>"
                        "</dict></plist>\n";
  [plistXml writeToFile:plistPath atomically:YES encoding:NSUTF8StringEncoding error:nil];
  [@"#!/bin/sh\nexit 0\n" writeToFile:daemonBin
                           atomically:YES
                             encoding:NSUTF8StringEncoding
                                error:nil];
  (void)chmod(daemonBin.fileSystemRepresentation, 0755);

  NSBundle *fakeBundle = [NSBundle bundleWithPath:appDir];
  t_check("autolaunch: fake bundle loaded", fakeBundle != nil);

  /* 1. 同包 yiwei_d 与 Contents/Resources/rime 路径解析 */
  NSString *resolvedDaemon = nil;
  NSString *resolvedRime = nil;
  BOOL okResolve = yw_mac_resolve_bundled_daemon(fakeBundle, &resolvedDaemon, &resolvedRime);
  t_check("autolaunch: resolves bundled Contents/MacOS/yiwei_d & Contents/Resources/rime",
          okResolve && [resolvedDaemon hasSuffix:@"/Contents/MacOS/yiwei_d"] &&
              [resolvedRime hasSuffix:@"/Contents/Resources/rime"]);

  /* 2. 防抖节流与命令行参数校验 */
  __block int spawnCalls = 0;
  __block NSString *lastExe = nil;
  __block NSArray<NSString *> *lastArgs = nil;
  yw_mac_reset_daemon_autolaunch_for_testing();
  yw_mac_set_daemon_spawn_handler_for_testing(^BOOL(NSString *exe, NSArray<NSString *> *args) {
    spawnCalls++;
    lastExe = [exe copy];
    lastArgs = [args copy];
    return YES;
  });

  BOOL s1 = yw_mac_try_autolaunch_daemon(fakeBundle, 10000u);
  t_check("autolaunch: first spawn triggers with --rime-dir & --no-p2",
          s1 && spawnCalls == 1 && [lastExe isEqualToString:resolvedDaemon] &&
              lastArgs.count == 4u && [lastArgs[0] isEqualToString:resolvedDaemon] &&
              [lastArgs[1] isEqualToString:@"--rime-dir"] &&
              [lastArgs[2] isEqualToString:resolvedRime] &&
              [lastArgs[3] isEqualToString:@"--no-p2"]);

  BOOL s2 = yw_mac_try_autolaunch_daemon(fakeBundle, 10500u);
  BOOL s3 = yw_mac_try_autolaunch_daemon(fakeBundle, 11999u);
  t_check("autolaunch: throttles calls within 2000ms debounce window",
          !s2 && !s3 && spawnCalls == 1);

  BOOL s4 = yw_mac_try_autolaunch_daemon(fakeBundle, 12000u);
  t_check("autolaunch: allows spawn once >=2000ms elapsed", s4 && spawnCalls == 2);

  /* 3. UDS 建连失败自动触发非阻塞拉起且不阻塞 80ms 按键通路 */
  yw_mac_reset_daemon_autolaunch_for_testing();
  spawnCalls = 0;
  NSString *missingSock = [tmpRoot stringByAppendingPathComponent:@"nonexistent.sock"];
  YWMacUdsClient *client = [[YWMacUdsClient alloc] initWithEndpoint:missingSock
                                                               role:YW_CLIENT_ROLE_IME_SHELL];
  client.autoLaunchDaemon = YES;
  client.daemonBundle = fakeBundle;

  uint64_t t0 = yw_mac_mono_ms();
  BOOL keyOk = [client sendKeyEventWithSessionId:1u
                                         keycode:'a'
                                            mods:0u
                                            isUp:NO
                                     secureField:NO
                                         outPage:NULL];
  uint64_t dt = yw_mac_mono_ms() - t0;
  t_check("autolaunch: UDS connect failure triggers non-blocking autolaunch (<20ms)",
          !keyOk && dt < 20u && spawnCalls == 1 && lastArgs.count == 4u &&
              [lastArgs[1] isEqualToString:@"--rime-dir"] &&
              [lastArgs[3] isEqualToString:@"--no-p2"]);

  /* 连续按键在防抖期内不重复拉起 */
  (void)[client sendKeyEventWithSessionId:1u
                                  keycode:'b'
                                     mods:0u
                                     isUp:NO
                              secureField:NO
                                  outPage:NULL];
  t_check("autolaunch: second key inside debounce window does not re-spawn", spawnCalls == 1);

  /* 4. 缺失 yiwei_d 的 bundle 返回 NO */
  NSString *emptyApp = [tmpRoot stringByAppendingPathComponent:@"Empty.app"];
  [fm createDirectoryAtPath:[emptyApp stringByAppendingPathComponent:@"Contents/MacOS"]
      withIntermediateDirectories:YES
                       attributes:nil
                            error:nil];
  [plistXml writeToFile:[emptyApp stringByAppendingPathComponent:@"Contents/Info.plist"]
             atomically:YES
               encoding:NSUTF8StringEncoding
                  error:nil];
  NSBundle *emptyBundle = [NSBundle bundleWithPath:emptyApp];
  NSString *emptyDaemon = nil;
  NSString *emptyRime = nil;
  t_check("autolaunch: missing yiwei_d bundle returns NO",
          !yw_mac_resolve_bundled_daemon(emptyBundle, &emptyDaemon, &emptyRime) &&
              emptyDaemon == nil);

  /* 5. symlink 替换 yiwei_d 必须被 lstat/realpath 纵深校验拒绝 */
  NSString *symApp = [tmpRoot stringByAppendingPathComponent:@"Symlink.app"];
  NSString *symMacos = [symApp stringByAppendingPathComponent:@"Contents/MacOS"];
  [fm createDirectoryAtPath:symMacos withIntermediateDirectories:YES attributes:nil error:nil];
  [plistXml writeToFile:[symApp stringByAppendingPathComponent:@"Contents/Info.plist"]
             atomically:YES
               encoding:NSUTF8StringEncoding
                  error:nil];
  NSString *symDaemon = [symMacos stringByAppendingPathComponent:@"yiwei_d"];
  (void)symlink(daemonBin.fileSystemRepresentation, symDaemon.fileSystemRepresentation);
  NSBundle *symBundle = [NSBundle bundleWithPath:symApp];
  NSString *symResolved = nil;
  t_check("autolaunch: symlink yiwei_d rejected by lstat/realpath guard",
          !yw_mac_resolve_bundled_daemon(symBundle, &symResolved, NULL) && symResolved == nil);

  yw_mac_set_daemon_spawn_handler_for_testing(nil);
  yw_mac_reset_daemon_autolaunch_for_testing();
  [fm removeItemAtPath:tmpRoot error:nil];
}

static void test_cold_start_backoff_retry_recovery(void)
{
  t_mock_srv_st srv;
  memset(&srv, 0, sizeof(srv));
  srv.iListenFd = -1;
  atomic_init(&srv.iStop, 0);
  atomic_init(&srv.iHangMode, 0);
  (void)snprintf(srv.acSockPath, sizeof(srv.acSockPath), "/tmp/yw_mac_cold_%d.sock", (int)getpid());
  (void)unlink(srv.acSockPath);

  NSString *ep = [NSString stringWithUTF8String:srv.acSockPath];
  YWMacUdsClient *client = [[YWMacUdsClient alloc] initWithEndpoint:ep
                                                               role:YW_CLIENT_ROLE_TRAY_PANEL];
  YWMacStatusPopover *pop = [[YWMacStatusPopover alloc] initWithClient:client installStatusItem:NO];

  /* 1. 首次冷启动服务端尚未就绪：connect() 失败进入 Fail-Open (500ms 退避窗) */
  [pop refreshFromDaemon];
  t_check("cold-start: initial refresh without daemon enters FAIL_OPEN",
          client.ipcState == YW_IPC_ST_FAIL_OPEN && client.isFailOpen);

  /* 2. 服务端随后就绪监听，但在 500ms 退避窗内立刻补刷不会建连（仍维持 FAIL_OPEN） */
  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un addr;
  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  memcpy(addr.sun_path, srv.acSockPath, strlen(srv.acSockPath) + 1u);
  int okBind = (fd >= 0 && bind(fd, (const struct sockaddr *)&addr, (socklen_t)sizeof(addr)) == 0 &&
                listen(fd, 4) == 0);
  t_check("cold-start: delayed mock server bind/listen", okBind != 0);
  if (!okBind)
  {
    if (fd >= 0)
    {
      close(fd);
    }
    return;
  }
  srv.iListenFd = fd;
  pthread_create(&srv.stTid, NULL, t_mock_srv_main, &srv);

  YWMacSettingsSnapshot *earlySnap = nil;
  BOOL earlyOk = [client syncSnapshotWithSessionId:1u timeoutMs:500u outSnapshot:&earlySnap];
  t_check("cold-start: retry inside <500ms backoff stays FAIL_OPEN", !earlyOk && client.isFailOpen);

  /* 3. 等待严格超过 YW_SHELL_BACKOFF_MIN_MS (500ms) 后补刷：成功建连并退出 Fail-Open */
  usleep((YW_SHELL_BACKOFF_MIN_MS + 100u) * 1000u);
  [pop refreshFromDaemon];
  YWMacSettingsSnapshot *snap = nil;
  BOOL okRecover = [client syncSnapshotWithSessionId:1u timeoutMs:500u outSnapshot:&snap];
  t_check("cold-start: retry after >500ms backoff connects & exits FAIL_OPEN",
          okRecover && snap != nil && snap.lang == YWMacLangZH &&
              client.ipcState == YW_IPC_ST_CONNECTED && !client.isFailOpen);

  /* 4. P2-2: popover.client 仍处 FAIL_OPEN 时，YiweiInputController 切语/配置通知触发异步恢复 */
  NSString *ep2 = [NSString stringWithFormat:@"/tmp/yw_mac_cold_p2_%d.sock", (int)getpid()];
  (void)unlink(ep2.fileSystemRepresentation);
  YWMacUdsClient *popClient2 = [[YWMacUdsClient alloc] initWithEndpoint:ep2
                                                                   role:YW_CLIENT_ROLE_TRAY_PANEL];
  YWMacStatusPopover *pop2 = [[YWMacStatusPopover alloc] initWithClient:popClient2
                                                      installStatusItem:NO];
  [pop2 refreshFromDaemon];
  t_check("cold-start P2-2: pop2 initially enters FAIL_OPEN", popClient2.isFailOpen);

  /* 把 ep2 软链到已就绪的 mock server（使用独立监听 socket） */
  int fd2 = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un addr2;
  memset(&addr2, 0, sizeof(addr2));
  addr2.sun_family = AF_UNIX;
  memcpy(addr2.sun_path, ep2.fileSystemRepresentation, strlen(ep2.fileSystemRepresentation) + 1u);
  int okBind2 =
      (fd2 >= 0 && bind(fd2, (const struct sockaddr *)&addr2, (socklen_t)sizeof(addr2)) == 0 &&
       listen(fd2, 4) == 0);
  t_mock_srv_st srv2;
  memset(&srv2, 0, sizeof(srv2));
  srv2.iListenFd = fd2;
  atomic_init(&srv2.iStop, 0);
  atomic_init(&srv2.iHangMode, 0);
  if (okBind2)
  {
    pthread_create(&srv2.stTid, NULL, t_mock_srv_main, &srv2);
    usleep((YW_SHELL_BACKOFF_MIN_MS + 100u) * 1000u);
    [YiweiInputController setSharedImeClientForTesting:client];
    [YiweiInputController setSharedStatusPopoverForTesting:pop2];
    YiweiInputController *p2Ctrl = [[YiweiInputController alloc] initWithServer:nil
                                                                       delegate:nil
                                                                         client:nil];
    [p2Ctrl udsClient:client didChangeLang:YWMacLangEN stateSeq:12u showCapsule:NO sessionId:1u];
    for (int waitIdx = 0; waitIdx < 50 && popClient2.isFailOpen; waitIdx++)
    {
      [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
    }
    t_check("cold-start P2-2: controller didChangeLang triggers async popover refresh",
            !popClient2.isFailOpen && popClient2.ipcState == YW_IPC_ST_CONNECTED);
    [YiweiInputController setSharedStatusPopoverForTesting:nil];
    [YiweiInputController setSharedImeClientForTesting:nil];
    atomic_store(&srv2.iStop, 1);
    pthread_join(srv2.stTid, NULL);
    close(fd2);
  }
  else
  {
    if (fd2 >= 0)
    {
      close(fd2);
    }
    t_check("cold-start P2-2: bind ep2", 0);
  }
  (void)unlink(ep2.fileSystemRepresentation);

  atomic_store(&srv.iStop, 1);
  pthread_join(srv.stTid, NULL);
  close(srv.iListenFd);
  (void)unlink(srv.acSockPath);
}

@interface YWTestMockIMKClient : NSObject
@property(nonatomic, strong) NSMutableString *buffer;
@property(nonatomic, copy, nullable) NSString *lastInsertedText;
@property(nonatomic, copy, nullable) NSString *lastMarkedText;
@property(nonatomic, assign) NSInteger insertCount;
@property(nonatomic, assign) NSInteger markedCount;
@property(nonatomic, assign) NSInteger caretQueryCount;
@property(nonatomic, assign) NSRange selectedRangeValue;
@property(nonatomic, assign) NSRange lastReplacementRange;
@property(nonatomic, assign) BOOL emptyCaretForTesting;
@property(nonatomic, copy, nullable) NSString *bundleIdentifierForTesting;
@end

@implementation YWTestMockIMKClient
- (instancetype)init
{
  self = [super init];
  if (self != nil)
  {
    _buffer = [[NSMutableString alloc] init];
  }
  return self;
}

- (void)insertText:(id)string replacementRange:(NSRange)replacementRange
{
  _lastReplacementRange = replacementRange;
  _insertCount++;
  NSString *ins = @"";
  if ([string isKindOfClass:[NSAttributedString class]])
  {
    ins = [[(NSAttributedString *)string string] copy];
  }
  else if ([string isKindOfClass:[NSString class]])
  {
    ins = [(NSString *)string copy];
  }
  _lastInsertedText = ins;
  if (replacementRange.location != NSNotFound &&
      (replacementRange.location + replacementRange.length) <= _buffer.length)
  {
    [_buffer replaceCharactersInRange:replacementRange withString:ins];
    _selectedRangeValue = NSMakeRange(replacementRange.location + ins.length, 0u);
  }
  else
  {
    NSUInteger pos = MIN(_selectedRangeValue.location, _buffer.length);
    [_buffer insertString:ins atIndex:pos];
    _selectedRangeValue = NSMakeRange(pos + ins.length, 0u);
  }
}

- (void)setMarkedText:(id)string
       selectionRange:(NSRange)selectionRange
     replacementRange:(NSRange)replacementRange
{
  (void)selectionRange;
  (void)replacementRange;
  _markedCount++;
  if ([string isKindOfClass:[NSAttributedString class]])
  {
    _lastMarkedText = [[(NSAttributedString *)string string] copy];
  }
  else if ([string isKindOfClass:[NSString class]])
  {
    _lastMarkedText = [(NSString *)string copy];
  }
  else
  {
    _lastMarkedText = @"";
  }
}

- (NSRange)selectedRange
{
  return _selectedRangeValue;
}

- (nullable NSString *)bundleIdentifier
{
  return _bundleIdentifierForTesting;
}

- (NSDictionary *)attributesForCharacterIndex:(NSUInteger)index
                          lineHeightRectangle:(NSRect *)lineRect
{
  (void)index;
  _caretQueryCount++;
  if (lineRect != NULL)
  {
    *lineRect = _emptyCaretForTesting ? NSZeroRect : NSMakeRect(200.0, 200.0, 2.0, 18.0);
  }
  return @{};
}
@end

static BOOL t_all_menu_targets_nil(NSMenu *menu)
{
  if (menu == nil)
  {
    return NO;
  }
  for (NSMenuItem *item in menu.itemArray)
  {
    if (item.submenu != nil)
    {
      /* AppKit setSubmenu: 会把父项 target 置为 submenu 自身，绝不可指向 controller */
      if (item.target != nil && item.target != item.submenu)
      {
        return NO;
      }
      if (!t_all_menu_targets_nil(item.submenu))
      {
        return NO;
      }
      continue;
    }
    if (item.target != nil)
    {
      return NO;
    }
  }
  return YES;
}

static NSTextField *t_find_hotword_input(NSView *root)
{
  if (root == nil)
  {
    return nil;
  }
  if ([root isKindOfClass:[NSTextField class]] &&
      [root.identifier isEqualToString:@"yw.hotwordInput"])
  {
    return (NSTextField *)root;
  }
  for (NSView *sub in root.subviews)
  {
    NSTextField *found = t_find_hotword_input(sub);
    if (found != nil)
    {
      return found;
    }
  }
  return nil;
}

static void t_invoke_menu_item_on_ctrl(NSMenuItem *item, YiweiInputController *ctrl,
                                       id _Nullable mockClient)
{
  if (item == nil || ctrl == nil || item.action == NULL)
  {
    return;
  }
  id senderObj = item;
  if (mockClient != nil)
  {
    senderObj = @{
      (id)kIMKCommandMenuItemName : item,
      (id)kIMKCommandClientName : mockClient,
    };
  }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Warc-performSelector-leaks"
  [ctrl performSelector:item.action withObject:senderObj];
#pragma clang diagnostic pop
}

static void test_single_icon_menu_and_settings_window(void)
{
  /* 1. 生产态单图标铁律：sharedPopover 默认绝不安装额外 NSStatusItem */
  YWMacStatusPopover *shared = [YWMacStatusPopover sharedPopover];
  t_check("single-icon: sharedPopover installs zero extra NSStatusItem",
          shared != nil && !shared.hasInstalledStatusItem);

  /* 2. 起本地 UDS mock server 联调菜单构建、三态文案、动作切换与独立宣纸白设置窗 */
  t_mock_srv_st srv;
  memset(&srv, 0, sizeof(srv));
  srv.iListenFd = -1;
  atomic_init(&srv.iStop, 0);
  atomic_init(&srv.iHangMode, 0);
  atomic_init(&srv.iSetLangCommit, 1);
  (void)snprintf(srv.acSockPath, sizeof(srv.acSockPath), "/tmp/yw_mac_menu_%d.sock", (int)getpid());
  (void)unlink(srv.acSockPath);

  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un addr;
  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  memcpy(addr.sun_path, srv.acSockPath, strlen(srv.acSockPath) + 1u);
  int okBind = (fd >= 0 && bind(fd, (const struct sockaddr *)&addr, (socklen_t)sizeof(addr)) == 0 &&
                listen(fd, 4) == 0);
  t_check("menu-test: mock server bind/listen", okBind != 0);
  if (!okBind)
  {
    if (fd >= 0)
    {
      close(fd);
    }
    return;
  }
  srv.iListenFd = fd;
  pthread_create(&srv.stTid, NULL, t_mock_srv_main, &srv);

  NSString *ep = [NSString stringWithUTF8String:srv.acSockPath];
  YWMacUdsClient *client = [[YWMacUdsClient alloc] initWithEndpoint:ep
                                                               role:YW_CLIENT_ROLE_TRAY_PANEL];
  YWMacStatusPopover *pop = [[YWMacStatusPopover alloc] initWithClient:client installStatusItem:NO];
  t_check("settings-window: NonactivatingPanel key-capable & non-main floating panel",
          !pop.hasInstalledStatusItem && pop.settingsWindow != nil &&
              ((pop.settingsWindow.styleMask & NSWindowStyleMaskNonactivatingPanel) != 0u) &&
              !pop.settingsWindow.becomesKeyOnlyIfNeeded && pop.settingsWindow.floatingPanel &&
              [pop.settingsWindow canBecomeKeyWindow] && ![pop.settingsWindow canBecomeMainWindow]);

  [pop refreshFromDaemon];

  /* 3. P0-1: 独立宣纸白设置窗成为 Key Window + P1-2 专名草稿保留 + P2-3 底边钳制 + Esc 关闭 */
  [pop showSettingsWindowExpanded:YES focusHotwordInput:YES];
  [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
  t_check("settings-window: showSettingsWindowExpanded opens expanded key window",
          pop.expanded && pop.isSettingsWindowVisible && pop.settingsWindow.isKeyWindow);

  NSTextField *hwField = t_find_hotword_input(pop.settingsWindow.contentView);
  t_check("hotword-draft: input field exists when hotword drawer opened", hwField != nil);
  if (hwField != nil)
  {
    hwField.stringValue = @"一苇Yiwei";
    [pop.settingsWindow makeFirstResponder:hwField];
    [pop udsClient:client didChangeLang:YWMacLangEN stateSeq:10u showCapsule:YES sessionId:1u];
    NSTextField *hwFieldAfter = t_find_hotword_input(pop.settingsWindow.contentView);
    t_check("hotword-draft P1-2: survives didChangeLang rebuildUI",
            hwFieldAfter != nil && [hwFieldAfter.stringValue isEqualToString:@"一苇Yiwei"]);
    /* 恢复 ZH 状态，避免影响后续菜单初始态断言 */
    [pop udsClient:client didChangeLang:YWMacLangZH stateSeq:11u showCapsule:NO sessionId:1u];
  }

  NSScreen *mainScr = pop.settingsWindow.screen ?: [NSScreen mainScreen];
  if (mainScr != nil)
  {
    NSRect vis = mainScr.visibleFrame;
    [pop setExpanded:NO];
    NSRect lowFrame = pop.settingsWindow.frame;
    lowFrame.origin.y = NSMinY(vis) + 8.0;
    [pop.settingsWindow setFrame:lowFrame display:YES];
    [pop setExpanded:YES];
    NSRect clamped = pop.settingsWindow.frame;
    t_check("settings-window P2-3: expand clamps bottom/top inside visibleFrame",
            NSMinY(clamped) >= NSMinY(vis) - 0.5 && NSMaxY(clamped) <= NSMaxY(vis) + 0.5);
  }

  [pop.settingsWindow cancelOperation:nil];
  t_check("settings-window P0-1: cancelOperation/Esc closes window", !pop.isSettingsWindowVisible);

  [pop showAboutPanel];
  [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
  t_check("about-panel P0-1: NonactivatingPanel key window",
          pop.aboutPanel != nil &&
              ((pop.aboutPanel.styleMask & NSWindowStyleMaskNonactivatingPanel) != 0u) &&
              !pop.aboutPanel.becomesKeyOnlyIfNeeded && pop.aboutPanel.floatingPanel &&
              [pop.aboutPanel canBecomeKeyWindow] && ![pop.aboutPanel canBecomeMainWindow] &&
              pop.aboutPanel.isKeyWindow);
  {
    NSImageView *aboutIconView = nil;
    BOOL hasVoiceInputCopy = NO;
    BOOL hasLegacyPolishCopy = NO;
    NSMutableArray<NSView *> *queue = [NSMutableArray array];
    if (pop.aboutPanel.contentView != nil)
    {
      [queue addObject:pop.aboutPanel.contentView];
    }
    while (queue.count > 0u)
    {
      NSView *v = queue.firstObject;
      [queue removeObjectAtIndex:0u];
      if ([v isKindOfClass:[NSImageView class]] && aboutIconView == nil)
      {
        aboutIconView = (NSImageView *)v;
      }
      if ([v isKindOfClass:[NSTextField class]])
      {
        NSString *txt = ((NSTextField *)v).stringValue ?: @"";
        if ([txt containsString:@"100% 本地离线拼音与语音输入"])
        {
          hasVoiceInputCopy = YES;
        }
        if ([txt containsString:@"语音整理"])
        {
          hasLegacyPolishCopy = YES;
        }
      }
      for (NSView *sub in v.subviews)
      {
        [queue addObject:sub];
      }
    }
    t_check("about-panel #505: uses non-template brandAppIconImage (56x56)",
            aboutIconView != nil && aboutIconView.image != nil && !aboutIconView.image.isTemplate &&
                aboutIconView.frame.size.width >= 55.5 && aboutIconView.frame.size.height >= 55.5);
    t_check("about-panel #505: copy updated to '语音输入' without legacy '语音整理'",
            hasVoiceInputCopy && !hasLegacyPolishCopy);
  }
  [pop.aboutPanel cancelOperation:nil];
  t_check("about-panel P0-1: cancelOperation/Esc closes panel", !pop.aboutPanel.isVisible);

  /* 4. P1-1: 验证 -menu 全部 target==nil，且原 controller 释放后新活跃 controller 仍可完整执行 */
  [YiweiInputController setSharedImeClientForTesting:client];
  [YiweiInputController setSharedStatusPopoverForTesting:pop];

  NSMenu *mNormal = nil;
  @autoreleasepool
  {
    YiweiInputController *oldCtrl = [[YiweiInputController alloc] initWithServer:nil
                                                                        delegate:nil
                                                                          client:nil];
    t_check("menu: transient YiweiInputController instantiated", oldCtrl != nil);
    mNormal = [oldCtrl menu];
  }
  t_check("menu P1-1: all NSMenuItem targets are nil (no dangling controller ref)",
          t_all_menu_targets_nil(mNormal));

  YiweiInputController *ctrl = [[YiweiInputController alloc] initWithServer:nil
                                                                   delegate:nil
                                                                     client:nil];
  t_check("menu: active YiweiInputController instantiated", ctrl != nil);

  NSArray<NSMenuItem *> *items = mNormal.itemArray;
  t_check("menu: exactly 9 items in pure single-model IME + Voice menu (no polish submenu)",
          items.count == 9);
  if (items.count == 9)
  {
    t_check("menu[0]: 一苇设置与模型…", [items[0].title isEqualToString:@"一苇设置与模型…"]);
    t_check("menu[1]: 语音输入（右 Option） checked",
            [items[1].title isEqualToString:@"语音输入（右 Option）"] &&
                items[1].state == NSControlStateValueOn);
    t_check("menu[2]: 桌面悬浮语音钮 unchecked by default",
            [items[2].title isEqualToString:@"桌面悬浮语音钮"] &&
                items[2].state == NSControlStateValueOff);
    t_check("menu[3]: 专名保护表… (no redundant polish submenu)",
            [items[3].title isEqualToString:@"专名保护表…"]);
    t_check("menu[4]: separator", items[4].isSeparatorItem);
    t_check("menu[5]: 切换至英文输入 with ⇧ hint",
            [items[5].title isEqualToString:@"切换至英文输入"] &&
                [items[5].keyEquivalent isEqualToString:@"⇧"]);
    t_check("menu[6]: separator", items[6].isSeparatorItem);
    t_check("menu[7]: 检查更新 (normal state)", [items[7].title isEqualToString:@"检查更新"]);
    t_check("menu[8]: 关于一苇", [items[8].title isEqualToString:@"关于一苇"]);

    /* 5. 原 controller 释放后，由新活跃 controller 执行菜单动作，含 kIMKCommandClientName */
    YWTestMockIMKClient *mockClient = [[YWTestMockIMKClient alloc] init];
    t_invoke_menu_item_on_ctrl(items[5], ctrl, mockClient); /* ZH -> EN */
    t_check("menu P1-1: onMenuToggleLang uses kIMKCommandClientName to commit & flash",
            mockClient.insertCount == 1 && [mockClient.lastInsertedText isEqualToString:@"yiwei"] &&
                mockClient.caretQueryCount >= 1);

    t_invoke_menu_item_on_ctrl(items[1], ctrl, nil); /* voice ON -> OFF */
    t_invoke_menu_item_on_ctrl(items[3], ctrl, nil); /* 专名保护表… */
    t_check("menu action: hotword opens settings window", pop.isSettingsWindowVisible);
    [pop closeSettingsWindow];

    NSMenu *mAfterToggle = [ctrl menu];
    NSArray<NSMenuItem *> *tItems = mAfterToggle.itemArray;
    t_check("menu after actions: lang->中文提示, voice->OFF",
            tItems.count == 9 && [tItems[5].title isEqualToString:@"切换至中文输入"] &&
                tItems[1].state == NSControlStateValueOff);

    /* 打开关于窗验证无崩溃 */
    t_invoke_menu_item_on_ctrl(tItems[8], ctrl, nil);
    [pop closeAboutPanel];
  }

  /* 6. 检查更新动态三态：发现新版本 v0.2.0… & 安全告警：模型验签异常… */
  t_check("menu update state: trigger UPDATER_CHECK", [client checkUpdaterNow]);
  (void)[client pumpNotify];
  NSMenu *mUpd = [ctrl menu];
  t_check("menu[7]: update available title",
          mUpd.itemArray.count == 9 &&
              [mUpd.itemArray[7].title isEqualToString:@"发现新版本 v0.2.0…"]);

  t_check("menu security state: trigger MODEL_VERIFY_NOW tamper",
          [client verifyModelNow:@"qwen3-asr-0.6b-int8"]);
  (void)[client pumpNotify];
  NSMenu *mAlert = [ctrl menu];
  t_check("menu[7]: security alert title overrides update",
          mAlert.itemArray.count == 9 &&
              [mAlert.itemArray[7].title isEqualToString:@"安全告警：模型验签异常…"]);

  /* 清理测试覆盖与线程 */
  [[YWMacVoiceWindow sharedWindow] hide];
  [pop closeSettingsWindow];
  [pop closeAboutPanel];
  [YiweiInputController setSharedStatusPopoverForTesting:nil];
  [YiweiInputController setSharedImeClientForTesting:nil];

  atomic_store(&srv.iStop, 1);
  pthread_join(srv.stTid, NULL);
  close(srv.iListenFd);
  (void)unlink(srv.acSockPath);
}

static NSEvent *t_make_key_event(NSEventType type, uint16_t keyCode, NSEventModifierFlags mods,
                                 NSString *chars, BOOL isRepeat)
{
  if (type == NSEventTypeFlagsChanged)
  {
    CGEventRef cg = CGEventCreateKeyboardEvent(NULL, (CGKeyCode)keyCode, true);
    if (cg != NULL)
    {
      CGEventSetType(cg, kCGEventFlagsChanged);
      CGEventSetFlags(cg, (CGEventFlags)mods);
      NSEvent *ev = [NSEvent eventWithCGEvent:cg];
      CFRelease(cg);
      if (ev != nil)
      {
        return ev;
      }
    }
  }
  return [NSEvent
      keyEventWithType:type
              location:NSZeroPoint
         modifierFlags:mods
             timestamp:0.0
          windowNumber:0
               context:nil
            characters:(chars ?: @"")charactersIgnoringModifiers:(chars ?: @"")isARepeat:isRepeat
               keyCode:keyCode];
}

static void test_hotkey_recorder_and_f18_voice_flow(void)
{
  t_mock_srv_st srv;
  memset(&srv, 0, sizeof(srv));
  srv.iListenFd = -1;
  atomic_init(&srv.iStop, 0);
  atomic_init(&srv.iHangMode, 0);
  atomic_init(&srv.u8Lang, YWMacLangZH);
  atomic_init(&srv.iPushFinalOnStop, 1);
  (void)snprintf(srv.acSockPath, sizeof(srv.acSockPath), "/tmp/yw_mac_f18_%d.sock", (int)getpid());
  (void)unlink(srv.acSockPath);

  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un addr;
  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  memcpy(addr.sun_path, srv.acSockPath, strlen(srv.acSockPath) + 1u);
  int okBind = (fd >= 0 && bind(fd, (const struct sockaddr *)&addr, (socklen_t)sizeof(addr)) == 0 &&
                listen(fd, 4) == 0);
  t_check("f18-flow: mock server bind/listen", okBind != 0);
  if (!okBind)
  {
    if (fd >= 0)
    {
      close(fd);
    }
    return;
  }
  srv.iListenFd = fd;
  pthread_create(&srv.stTid, NULL, t_mock_srv_main, &srv);

  NSString *ep = [NSString stringWithUTF8String:srv.acSockPath];
  YWMacUdsClient *client = [[YWMacUdsClient alloc] initWithEndpoint:ep
                                                               role:YW_CLIENT_ROLE_IME_SHELL];
  YWMacStatusPopover *pop = [[YWMacStatusPopover alloc] initWithClient:client installStatusItem:NO];
  [pop refreshFromDaemon];

  /* ---- 1. 热键录制器：按下 Fn/Option 绝不提前提交；支持 Fn+F18 / 直按 F18 / 单 Option /
   * Option+Space / 拒单 Shift ---- */
  [pop beginRecordingHotkey];
  t_check("recorder: entered recording state", pop.recordingHotkey);

  /* 1a. 按下 Fn 不提前提交，再按住 Fn 按 F18 录成 F18 (YWMacHotkeyKindFKey) */
  [pop handleHotkeyRecordEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_Function,
                                                NSEventModifierFlagFunction, @"", NO)];
  t_check("recorder: pressing Fn does NOT prematurely commit", pop.recordingHotkey);
  [pop handleHotkeyRecordEvent:t_make_key_event(NSEventTypeKeyDown, kVK_F18,
                                                NSEventModifierFlagFunction, @"", NO)];
  t_check("recorder: Fn+F18 records F18 FKey and finishes",
          !pop.recordingHotkey && pop.snapshot.voiceHotkey.u8Kind == YWMacHotkeyKindFKey &&
              pop.snapshot.voiceHotkey.u16Keycode == YW_MAC_KEY_F18 &&
              pop.snapshot.voiceHotkey.u32ModMask == 0u);

  /* 1b. 按下 Option 不提前提交，再按 Space 录成 ⌥Space */
  [pop beginRecordingHotkey];
  [pop handleHotkeyRecordEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_Option,
                                                NSEventModifierFlagOption, @"", NO)];
  t_check("recorder: pressing Option does NOT prematurely commit", pop.recordingHotkey);
  [pop handleHotkeyRecordEvent:t_make_key_event(NSEventTypeKeyDown, kVK_Space,
                                                NSEventModifierFlagOption, @" ", NO)];
  t_check("recorder: Option+Space records Combo ⌥Space",
          !pop.recordingHotkey && pop.snapshot.voiceHotkey.u8Kind == YWMacHotkeyKindCombo &&
              pop.snapshot.voiceHotkey.u16Keycode == YW_MAC_KEY_SPACE &&
              pop.snapshot.voiceHotkey.u32ModMask == YW_MAC_MOD_ALT);

  /* 1c. 按下 Option 再松开（期间未按主键）录成单 Left Option */
  [pop beginRecordingHotkey];
  [pop handleHotkeyRecordEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_Option,
                                                NSEventModifierFlagOption, @"", NO)];
  t_check("recorder: Option down stays recording", pop.recordingHotkey);
  [pop handleHotkeyRecordEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_Option, 0, @"", NO)];
  t_check("recorder: Option up without main key records SingleMod LALT",
          !pop.recordingHotkey && pop.snapshot.voiceHotkey.u8Kind == YWMacHotkeyKindSingleMod &&
              pop.snapshot.voiceHotkey.u16Keycode == YW_MAC_KEY_LALT &&
              pop.snapshot.voiceHotkey.u32ModMask == 0u);

  /* 1d. 按下 Shift 再松开（单 Shift）与孤立 'a' 均被拒绝且保持录制态，直接按 F18 录成 F18 */
  [pop beginRecordingHotkey];
  [pop handleHotkeyRecordEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_Shift,
                                                NSEventModifierFlagShift, @"", NO)];
  [pop handleHotkeyRecordEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_Shift, 0, @"", NO)];
  t_check("recorder: single Shift press+release is rejected & stays recording",
          pop.recordingHotkey && pop.snapshot.voiceHotkey.u16Keycode == YW_MAC_KEY_LALT);
  [pop handleHotkeyRecordEvent:t_make_key_event(NSEventTypeKeyDown, kVK_ANSI_A, 0, @"a", NO)];
  t_check("recorder: bare printable 'a' rejected & stays recording", pop.recordingHotkey);
  [pop handleHotkeyRecordEvent:t_make_key_event(NSEventTypeKeyDown, kVK_F18, 0, @"", NO)];
  t_check("recorder: direct F18 records FKey F18",
          !pop.recordingHotkey && pop.snapshot.voiceHotkey.u8Kind == YWMacHotkeyKindFKey &&
              pop.snapshot.voiceHotkey.u16Keycode == YW_MAC_KEY_F18 &&
              pop.snapshot.voiceHotkey.u32ModMask == 0u);

  /* 1e. Esc 取消录制恢复原热键 (F18) */
  [pop beginRecordingHotkey];
  [pop handleHotkeyRecordEvent:t_make_key_event(NSEventTypeKeyDown, kVK_Escape, 0, @"", NO)];
  t_check("recorder: Esc cancels recording & keeps F18",
          !pop.recordingHotkey && pop.snapshot.voiceHotkey.u16Keycode == YW_MAC_KEY_F18);

  /* ---- 2. YiweiInputController: recognizedEvents + F18 单按免提 / 长按松手停 / Esc 取消 / 英文态
   * / 密码框 ---- */
  __block uint64_t fakeNowMs = 1000u;
  [YiweiInputController setSharedImeClientForTesting:client];
  [YiweiInputController setSharedStatusPopoverForTesting:pop];
  [YiweiInputController setSecureInputOverrideForTesting:@NO];
  [YiweiInputController setMicAuthStatusOverrideForTesting:@(AVAuthorizationStatusAuthorized)];
  [YiweiInputController setMonoClockOverrideForTesting:^uint64_t {
    return fakeNowMs;
  }];

  YWTestMockIMKClient *mockClient = [[YWTestMockIMKClient alloc] init];
  YiweiInputController *ctrl = [[YiweiInputController alloc] initWithServer:nil
                                                                   delegate:nil
                                                                     client:nil];
  NSUInteger recEvents = [ctrl recognizedEvents:nil];
  t_check("controller: recognizedEvents includes KeyDown | KeyUp | FlagsChanged",
          (recEvents & NSEventMaskKeyDown) != 0u && (recEvents & NSEventMaskKeyUp) != 0u &&
              (recEvents & NSEventMaskFlagsChanged) != 0u);

  [ctrl activateServer:mockClient];

  /* 2a. F18 单按（80ms < 250ms）切入免提态绝不取消 -> 忽略自动重复 -> 再按 F18 停录并整理上屏 */
  fakeNowMs = 1000u;
  BOOL d1 = [ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_F18, 0, @"", NO)
                       client:mockClient];
  fakeNowMs = 1040u;
  BOOL d1Rep = [ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_F18, 0, @"", YES)
                          client:mockClient];
  fakeNowMs = 1080u;
  BOOL u1 = [ctrl handleEvent:t_make_key_event(NSEventTypeKeyUp, kVK_F18, 0, @"", NO)
                       client:mockClient];
  t_check("f18 tap: 80ms tap wakes voice & enters hands-free without cancel",
          d1 && d1Rep && u1 && atomic_load(&srv.iVoiceStartCount) == 1 &&
              atomic_load(&srv.iVoiceStopCount) == 0 && atomic_load(&srv.iVoiceCancelCount) == 0 &&
              ctrl.isVoiceActive && ctrl.isVoiceHandsFree);

  /* 免提态再按 F18 立即停录，且随后的 KeyUp 被抑制不二次触发，pumpNotify 后整理结果上屏 */
  fakeNowMs = 2500u;
  BOOL d2 = [ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_F18, 0, @"", NO)
                       client:mockClient];
  fakeNowMs = 2560u;
  BOOL u2 = [ctrl handleEvent:t_make_key_event(NSEventTypeKeyUp, kVK_F18, 0, @"", NO)
                       client:mockClient];
  (void)[client pumpNotify];
  t_check("f18 hands-free stop: 2nd F18 stops & commits text, KeyUp suppressed",
          d2 && u2 && atomic_load(&srv.iVoiceStopCount) == 1 &&
              atomic_load(&srv.iVoiceCancelCount) == 0 && !ctrl.isVoiceActive &&
              !ctrl.isVoiceHandsFree && mockClient.insertCount == 1 &&
              [mockClient.lastInsertedText isEqualToString:@"语音识别上屏"]);

  /* 2b. F18 长按 380ms (>=350ms) 松手直接停录并整理上屏 */
  fakeNowMs = 5000u;
  BOOL d3 = [ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_F18, 0, @"", NO)
                       client:mockClient];
  fakeNowMs = 5380u;
  BOOL u3 = [ctrl handleEvent:t_make_key_event(NSEventTypeKeyUp, kVK_F18, 0, @"", NO)
                       client:mockClient];
  (void)[client pumpNotify];
  t_check("f18 hold: 380ms hold-to-talk stops on release & commits text",
          d3 && u3 && atomic_load(&srv.iVoiceStartCount) == 2 &&
              atomic_load(&srv.iVoiceStopCount) == 2 && atomic_load(&srv.iVoiceCancelCount) == 0 &&
              !ctrl.isVoiceActive && !ctrl.isVoiceHandsFree && mockClient.insertCount == 2);

  /* 2c. F18 免提态按 Esc 取消 */
  fakeNowMs = 7000u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_F18, 0, @"", NO)
                   client:mockClient];
  fakeNowMs = 7090u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyUp, kVK_F18, 0, @"", NO)
                   client:mockClient];
  t_check("f18 esc: entered hands-free before Esc", ctrl.isVoiceActive && ctrl.isVoiceHandsFree);
  fakeNowMs = 7500u;
  BOOL escOk = [ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_Escape, 0, @"", NO)
                          client:mockClient];
  t_check("f18 esc: Esc cancels active hands-free voice session",
          escOk && atomic_load(&srv.iVoiceCancelCount) == 1 && !ctrl.isVoiceActive &&
              !ctrl.isVoiceHandsFree);

  /* 2d. 一苇英文态 (YWMacLangEN) 下按 F18（及 Fn+F18）正常唤醒录音 */
  t_check("f18 EN mode: switch daemon lang to YWMacLangEN",
          [client setLangWithSessionId:ctrl.sessionId
                                  lang:YWMacLangEN
                           showCapsule:NO
                             outCommit:NULL]);
  fakeNowMs = 9000u;
  BOOL enDown = [ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_F18,
                                                   NSEventModifierFlagFunction, @"", NO)
                           client:mockClient];
  fakeNowMs = 9080u;
  BOOL enUp = [ctrl
      handleEvent:t_make_key_event(NSEventTypeKeyUp, kVK_F18, NSEventModifierFlagFunction, @"", NO)
           client:mockClient];
  t_check("f18 EN mode: F18 wakes voice & enters hands-free in English mode",
          enDown && enUp && atomic_load(&srv.iVoiceStartCount) == 4 && ctrl.isVoiceActive &&
              ctrl.isVoiceHandsFree);
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_Escape, 0, @"", NO)
                   client:mockClient];

  /* 2e. 密码框 (isSecureInputActive==YES) 下按 F18 严格拒绝并直通（返回 NO） */
  [YiweiInputController setSecureInputOverrideForTesting:@YES];
  int startsBeforeSecure = atomic_load(&srv.iVoiceStartCount);
  fakeNowMs = 11000u;
  BOOL secHandled = [ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_F18, 0, @"", NO)
                               client:mockClient];
  t_check("f18 secure field: strictly passes through without starting voice",
          !secHandled && atomic_load(&srv.iVoiceStartCount) == startsBeforeSecure &&
              !ctrl.isVoiceActive);

  /* 2f. YW-045 单修饰键 (右 Option) 延迟起录防短按闪烁：单击 <250ms 零起录零闪烁，双击进入免提锁定 */
  [YiweiInputController setSecureInputOverrideForTesting:@NO];
  YWMacSettingsSnapshot *modSnap = [[YWMacSettingsSnapshot alloc] init];
  modSnap.voiceEnabled = YES;
  modSnap.voiceHotkey = yw_mac_hotkey_default();
  [ctrl udsClient:client didChangeConfig:modSnap];
  [[YWMacVoiceWindow sharedWindow] hide];
  int cancelBeforeMod = atomic_load(&srv.iVoiceCancelCount);
  int startBeforeMod = atomic_load(&srv.iVoiceStartCount);
  fakeNowMs = 13000u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_RightOption,
                                           NSEventModifierFlagOption, @"", NO)
                   client:mockClient];
  fakeNowMs = 13080u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_RightOption, 0, @"", NO)
                   client:mockClient];
  t_check("single-mod ROpt: single short tap <250ms does NOT start or flash capsule",
          atomic_load(&srv.iVoiceStartCount) == startBeforeMod &&
              atomic_load(&srv.iVoiceCancelCount) == cancelBeforeMod && !ctrl.isVoiceActive &&
              !ctrl.isVoiceHandsFree && ![YWMacVoiceWindow sharedWindow].isVisible);
  fakeNowMs = 13200u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_RightOption,
                                           NSEventModifierFlagOption, @"", NO)
                   client:mockClient];
  fakeNowMs = 13260u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_RightOption, 0, @"", NO)
                   client:mockClient];
  t_check("single-mod ROpt: double-tap <350ms locks hands-free",
          atomic_load(&srv.iVoiceStartCount) == startBeforeMod + 1 && ctrl.isVoiceActive &&
              ctrl.isVoiceHandsFree);
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_Escape, 0, @"", NO)
                   client:mockClient];

  /* 2g. 组合键 (Option+Space) 同样支持单按直接唤醒进入免提 + 再按停止 */
  YWMacSettingsSnapshot *comboSnap = [[YWMacSettingsSnapshot alloc] init];
  comboSnap.voiceEnabled = YES;
  yw_mac_hotkey_st comboHk = yw_mac_hotkey_default();
  comboHk.u8Kind = YWMacHotkeyKindCombo;
  comboHk.u16Keycode = YW_MAC_KEY_SPACE;
  comboHk.u32ModMask = YW_MAC_MOD_ALT;
  comboSnap.voiceHotkey = comboHk;
  [ctrl udsClient:client didChangeConfig:comboSnap];
  int startBeforeCombo = atomic_load(&srv.iVoiceStartCount);
  int stopBeforeCombo = atomic_load(&srv.iVoiceStopCount);
  fakeNowMs = 15000u;
  BOOL cDown = [ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_Space,
                                                  NSEventModifierFlagOption, @" ", NO)
                          client:mockClient];
  fakeNowMs = 15070u;
  BOOL cUp = [ctrl
      handleEvent:t_make_key_event(NSEventTypeKeyUp, kVK_Space, NSEventModifierFlagOption, @" ", NO)
           client:mockClient];
  t_check("combo Opt+Space: 70ms tap wakes voice & locks hands-free",
          cDown && cUp && atomic_load(&srv.iVoiceStartCount) == startBeforeCombo + 1 &&
              ctrl.isVoiceActive && ctrl.isVoiceHandsFree);
  fakeNowMs = 16000u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_Space, NSEventModifierFlagOption,
                                           @" ", NO)
                   client:mockClient];
  fakeNowMs = 16050u;
  (void)[ctrl
      handleEvent:t_make_key_event(NSEventTypeKeyUp, kVK_Space, NSEventModifierFlagOption, @" ", NO)
           client:mockClient];
  (void)[client pumpNotify];
  t_check("combo Opt+Space: 2nd press stops & commits",
          atomic_load(&srv.iVoiceStopCount) == stopBeforeCombo + 1 && !ctrl.isVoiceActive &&
              !ctrl.isVoiceHandsFree);

  /* 2h. Bug2 回归：麦克风被拒时不静默且不发 VOICE_START；Idle 携带 warnCode 弹出可读中文提示 */
  [YiweiInputController setMicAuthStatusOverrideForTesting:@(AVAuthorizationStatusDenied)];
  int startsBeforeDenied = atomic_load(&srv.iVoiceStartCount);
  fakeNowMs = 17000u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_Space, NSEventModifierFlagOption,
                                           @" ", NO)
                   client:mockClient];
  t_check("voice mic-denied: shows visible warning & blocks voiceStart",
          atomic_load(&srv.iVoiceStartCount) == startsBeforeDenied && !ctrl.isVoiceActive &&
              [YWMacVoiceWindow sharedWindow].isVisible &&
              [YWMacVoiceWindow sharedWindow].voiceView.warnText.length > 0);
  [[YWMacVoiceWindow sharedWindow] hide];

  YWMacVoiceEvent *errEv = [[YWMacVoiceEvent alloc] init];
  errEv.utterId = 123u;
  errEv.state = YWMacVoiceStateIdle;
  errEv.warnCode = YW_ERR_VOICE_EMPTY;
  [ctrl udsClient:client didReceiveVoiceEvent:errEv];
  t_check(
      "voice idle-warn: non-zero warnCode displays visible Chinese hint instead of hiding",
      [YWMacVoiceWindow sharedWindow].isVisible &&
          [[YWMacVoiceWindow sharedWindow].voiceView.warnText containsString:@"未检测到有效语音"]);
  [[YWMacVoiceWindow sharedWindow] hide];

  YWMacVoiceEvent *idleMicBusyEv = [[YWMacVoiceEvent alloc] init];
  idleMicBusyEv.utterId = 1231u;
  idleMicBusyEv.state = YWMacVoiceStateIdle;
  idleMicBusyEv.warnCode = YW_ERR_MIC_BUSY;
  [ctrl udsClient:client didReceiveVoiceEvent:idleMicBusyEv];
  t_check("YW-064 idle-warn: IDLE YW_ERR_MIC_BUSY keeps original occupied/open-failed error text",
          [YWMacVoiceWindow sharedWindow].isVisible &&
              [[YWMacVoiceWindow sharedWindow].voiceView.warnText containsString:@"被占用"]);
  [[YWMacVoiceWindow sharedWindow] hide];

  /* 2i. P0-2 回归：YWMacVoiceStateIdle 携带 finalText 必须先上屏 */
  YWMacVoiceEvent *rawIdleEv = [[YWMacVoiceEvent alloc] init];
  rawIdleEv.utterId = 124u;
  rawIdleEv.state = YWMacVoiceStateIdle;
  rawIdleEv.finalText = @"原文直出测试";
  rawIdleEv.warnCode = 0;
  [ctrl udsClient:client didReceiveVoiceEvent:rawIdleEv];
  t_check("voice P0-2 raw-idle: commits finalText and hides window",
          [mockClient.lastInsertedText isEqualToString:@"原文直出测试"] &&
              ![YWMacVoiceWindow sharedWindow].isVisible);

  /* 2j. P0-3 回归：Electron 吞掉 KeyUp 时，首次 KeyDown 0ms 立即显露浮条，二次 KeyDown 直接
   * VOICE_STOP */
  [YiweiInputController setMicAuthStatusOverrideForTesting:@(AVAuthorizationStatusAuthorized)];
  YWMacSettingsSnapshot *f18Snap = [[YWMacSettingsSnapshot alloc] init];
  f18Snap.voiceEnabled = YES;
  yw_mac_hotkey_st f18Hk2 = yw_mac_hotkey_default();
  f18Hk2.u8Kind = YWMacHotkeyKindFKey;
  f18Hk2.u16Keycode = YW_MAC_KEY_F18;
  f18Hk2.u32ModMask = 0u;
  f18Snap.voiceHotkey = f18Hk2;
  [ctrl udsClient:client didChangeConfig:f18Snap];
  int startBeforeNoUp = atomic_load(&srv.iVoiceStartCount);
  int stopBeforeNoUp = atomic_load(&srv.iVoiceStopCount);
  fakeNowMs = 18000u;
  BOOL kd1 = [ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_F18, 0, @"", NO)
                        client:mockClient];
  t_check(
      "voice P0-3 0ms-bar: VOICE_START immediately shows Rec floating bar without waiting notify",
      kd1 && atomic_load(&srv.iVoiceStartCount) == startBeforeNoUp + 1 && ctrl.isVoiceActive &&
          [YWMacVoiceWindow sharedWindow].isVisible &&
          [YWMacVoiceWindow sharedWindow].currentState == YWMacVoiceStateRec);
  /* 模拟重复 KeyDown 被忽略，且完全缺失 KeyUp 时第二次非重复 KeyDown 立即 VOICE_STOP */
  fakeNowMs = 18200u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_F18, 0, @"", YES)
                   client:mockClient];
  t_check("voice P0-3 repeat: auto-repeat KeyDown does not trigger stop",
          atomic_load(&srv.iVoiceStopCount) == stopBeforeNoUp);
  fakeNowMs = 19000u;
  BOOL kd2 = [ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_F18, 0, @"", NO)
                        client:mockClient];
  (void)[client pumpNotify];
  t_check("voice P0-3 missing-KeyUp: 2nd KeyDown without prior KeyUp triggers VOICE_STOP",
          kd2 && atomic_load(&srv.iVoiceStopCount) == stopBeforeNoUp + 1 && !ctrl.isVoiceActive);

  /* 2k. P0-1 回归：新控制器 ctrlB 先 activateServer 并起录后，旧控制器 ctrl 迟到 deactivateServer
   * 绝不关浮条 */
  YWTestMockIMKClient *mockClientB = [[YWTestMockIMKClient alloc] init];
  YiweiInputController *ctrlB = [[YiweiInputController alloc] initWithServer:nil
                                                                    delegate:nil
                                                                      client:nil];
  [ctrlB activateServer:mockClientB];
  [ctrlB udsClient:client didChangeConfig:f18Snap];
  fakeNowMs = 20000u;
  (void)[ctrlB handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_F18, 0, @"", NO)
                    client:mockClientB];
  /* 旧控制器 ctrl 迟到失焦 */
  [ctrl deactivateServer:mockClient];
  t_check("voice P0-1 ooo-deactivate: stale ctrl deactivate does NOT hide ctrlB voice bar",
          ctrlB.isVoiceActive && [YWMacVoiceWindow sharedWindow].isVisible &&
              [YWMacVoiceWindow sharedWindow].currentState == YWMacVoiceStateRec);
  (void)[ctrlB handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_Escape, 0, @"", NO)
                    client:mockClientB];
  [ctrlB deactivateServer:mockClientB];

  /* 2l. #490 全应用统一气泡预览回归：Rec+rawText 走药丸气泡（0 setMarkedText）-> Idle
   * 干净落框；空 Idle 清气泡预览 */
  [ctrl activateServer:mockClient];
  [ctrl udsClient:client didChangeConfig:f18Snap];
  NSInteger markedPreLive = mockClient.markedCount;
  YWMacVoiceEvent *liveEv = [[YWMacVoiceEvent alloc] init];
  liveEv.utterId = 201u;
  liveEv.state = YWMacVoiceStateRec;
  liveEv.rawText = @"实时边说边出字";
  [ctrl udsClient:client didReceiveVoiceEvent:liveEv];
  t_check("voice live-stream (#490): Rec+rawText previews in bubble with 0 setMarkedText",
          !ctrl.hasPreedit && mockClient.markedCount == markedPreLive &&
              [YWMacVoiceWindow sharedWindow].voiceView.showLivePreviewInRec &&
              [[YWMacVoiceWindow sharedWindow].voiceView.previewText
                  isEqualToString:@"实时边说边出字"]);
  YWMacVoiceEvent *liveFinEv = [[YWMacVoiceEvent alloc] init];
  liveFinEv.utterId = 201u;
  liveFinEv.state = YWMacVoiceStateIdle;
  liveFinEv.finalText = @"实时边说边出字。";
  [ctrl udsClient:client didReceiveVoiceEvent:liveFinEv];
  t_check("voice live-stream: Idle commits finalText cleanly",
          !ctrl.hasPreedit && mockClient.markedCount == markedPreLive &&
              [mockClient.lastInsertedText isEqualToString:@"实时边说边出字。"]);

  YWMacVoiceEvent *liveEv2 = [[YWMacVoiceEvent alloc] init];
  liveEv2.utterId = 202u;
  liveEv2.state = YWMacVoiceStateRec;
  liveEv2.rawText = @"中途取消文字";
  [ctrl udsClient:client didReceiveVoiceEvent:liveEv2];
  t_check(
      "voice live-stream cancel (#490): bubble preview set before empty Idle (0 markedText)",
      !ctrl.hasPreedit && mockClient.markedCount == markedPreLive &&
          [[YWMacVoiceWindow sharedWindow].voiceView.previewText isEqualToString:@"中途取消文字"]);
  YWMacVoiceEvent *emptyIdle = [[YWMacVoiceEvent alloc] init];
  emptyIdle.utterId = 202u;
  emptyIdle.state = YWMacVoiceStateIdle;
  [ctrl udsClient:client didReceiveVoiceEvent:emptyIdle];
  t_check("voice live-stream cancel (#490): empty Idle clears bubble preview cleanly",
          !ctrl.hasPreedit && [YWMacVoiceWindow sharedWindow].voiceView.previewText == nil &&
              ![YWMacVoiceWindow sharedWindow].isVisible);

  /* 2m. 无输入框全局 F18 唤醒 + 实时浮条预览 + 点一下就复制 + 有焦点 60ms 防重触发 */
  YWMacGlobalVoiceCoordinator *coord = [[YWMacGlobalVoiceCoordinator alloc] init];
  NSPasteboard *tmpPb = [NSPasteboard pasteboardWithUniqueName];
  __block NSString *copiedCbText = nil;
  coord.pasteboardForTesting = tmpPb;
  coord.axEditableOverrideForTesting = @NO;
  coord.onCopyForTesting = ^(NSString *txt) {
    copiedCbText = [txt copy];
  };
  [coord startWithClient:client popover:pop];
  [coord syncHotkeyFromSnapshot:f18Snap];

  /* 有焦点且 Carbon 全局热键已注册时：单源防重（handleEvent 同键 180ms 后不二次触发停录）+ <350ms
   * 短按松手不误停录 + 300ms 去抖 */
  int startBeforeDedup = atomic_load(&srv.iVoiceStartCount);
  int stopBeforeDedup = atomic_load(&srv.iVoiceStopCount);
  fakeNowMs = 25000u;
  [coord handleGlobalHotkeyTriggered];
  fakeNowMs = 25180u;
  BOOL dupSwallowed = [ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_F18, 0, @"", NO)
                                 client:mockClient];
  fakeNowMs = 25260u;
  [coord handleGlobalHotkeyReleased];
  fakeNowMs = 25280u;
  [coord handleGlobalHotkeyTriggered];
  t_check("voice global-hk single-source + 300ms debounce + <350ms tap stays recording",
          dupSwallowed && atomic_load(&srv.iVoiceStartCount) == startBeforeDedup + 1 &&
              atomic_load(&srv.iVoiceStopCount) == stopBeforeDedup && ctrl.isVoiceActive &&
              ctrl.isVoiceHandsFree);
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_Escape, 0, @"", NO)
                   client:mockClient];
  [ctrl deactivateServer:mockClient];

  /* 无焦点（桌面/PDF）：按 F18 起录 -> Rec+rawText 在浮条实时预览 -> 再按停录 -> RevertWin/Idle
   * 进待复制态 -> 点击浮条写入剪贴板并变「已复制」 */
  int startBeforeFrameless = atomic_load(&srv.iVoiceStartCount);
  int stopBeforeFrameless = atomic_load(&srv.iVoiceStopCount);
  fakeNowMs = 26000u;
  [coord handleGlobalHotkeyTriggered];
  t_check("voice frameless: 1st global F18 starts voice & shows Rec bar with live preview flag",
          coord.isFramelessActive &&
              atomic_load(&srv.iVoiceStartCount) == startBeforeFrameless + 1 &&
              [YWMacVoiceWindow sharedWindow].isVisible &&
              [YWMacVoiceWindow sharedWindow].voiceView.showLivePreviewInRec);

  uint64_t flUid = coord.framelessUtterId;
  YWMacVoiceEvent *flLive = [[YWMacVoiceEvent alloc] init];
  flLive.utterId = flUid;
  flLive.state = YWMacVoiceStateRec;
  flLive.rawText = @"无输入框实时识别中";
  [coord udsClient:client didReceiveVoiceEvent:flLive];
  t_check("voice frameless: Rec+rawText updates floating bar preview directly",
          [[YWMacVoiceWindow sharedWindow].voiceView.previewText
              isEqualToString:@"无输入框实时识别中"]);

  fakeNowMs = 27000u;
  [coord handleGlobalHotkeyTriggered];
  t_check("voice frameless: 2nd global F18 triggers voiceStop",
          atomic_load(&srv.iVoiceStopCount) == stopBeforeFrameless + 1);

  YWMacVoiceEvent *flDone = [[YWMacVoiceEvent alloc] init];
  flDone.utterId = flUid;
  flDone.state = YWMacVoiceStateIdle;
  flDone.finalText = @"这是整理好的无输入框复制结果。";
  [coord udsClient:client didReceiveVoiceEvent:flDone];
  YWMacVoiceWindow *vw = [YWMacVoiceWindow sharedWindow];
  t_check("voice frameless: Idle copies fullText & shows 2.5s copyable tail-16 preview card",
          !coord.isFramelessActive && vw.isVisible && vw.isCopyableMode &&
              vw.voiceView.copiedFeedback &&
              [vw.voiceView.copyableText isEqualToString:@"这是整理好的无输入框复制结果。"] &&
              [vw.voiceView.renderedBubbleText isEqualToString:@"这是整理好的无输入框复制结果。"] &&
              vw.voiceView.warnText == nil && fabs(vw.pendingAutoHideDurationSec - 2.5) < 0.01 &&
              fabs(vw.voiceView.frame.size.height - 58.0) < 0.5 &&
              [copiedCbText isEqualToString:@"这是整理好的无输入框复制结果。"] &&
              [[tmpPb stringForType:NSPasteboardTypeString]
                  isEqualToString:@"这是整理好的无输入框复制结果。"]);

  /* 2.5s 复制兜底卡片期间再次按语音热键：立刻打断卡片并无缝进入新录音，不得残留或阻塞 */
  fakeNowMs = 27500u;
  [coord handleGlobalHotkeyTriggered];
  t_check("voice frameless: pressing hotkey during 2.5s copyable card interrupts into new recording",
          coord.isFramelessActive && vw.isVisible && vw.currentState == YWMacVoiceStateRec &&
              !vw.isCopyableMode && vw.voiceView.pillToastText == nil &&
              vw.pendingAutoHideDurationSec == 0.0);
  [coord resetFramelessState];
  [vw hide];

  /* 显式兼容单测：YWMacVoiceWindow showCopyableResult: API 仍可供调用方使用且点击可重复制 */
  copiedCbText = nil;
  [vw showCopyableResult:@"显式复制条兼容文本"
                   caret:NSZeroRect
              pasteboard:tmpPb
                  onCopy:^(NSString *txt) {
                    copiedCbText = [txt copy];
                  }];
  NSEvent *clickEv = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
                                        location:NSMakePoint(12.0, 12.0)
                                   modifierFlags:0
                                       timestamp:0.0
                                    windowNumber:0
                                         context:nil
                                     eventNumber:0
                                      clickCount:1
                                        pressure:1.0];
  copiedCbText = nil;
  [vw.voiceView mouseDown:clickEv];
  t_check(
      "voice window showCopyableResult: explicit API click re-copies cleanly",
      [copiedCbText isEqualToString:@"显式复制条兼容文本"] &&
          [[tmpPb stringForType:NSPasteboardTypeString] isEqualToString:@"显式复制条兼容文本"] &&
          vw.voiceView.copiedFeedback);
  [vw hide];

  /* 2n. 跨输入法（系统英文/第三方输入法）选中任意可编辑框直打注入：RAW 分句即贴 / LIGHT
   * 整段收官一次贴 / 密码框硬拒 */
  NSMutableArray<NSString *> *injectedTexts = [NSMutableArray array];
  coord.pasteInjectHandlerForTesting = ^(NSString *txt) {
    [injectedTexts addObject:txt];
  };

  /* 2n-1: 跨输入法选中输入框 -> 极简 108x38 药丸 + 实时上方气泡开关开启 + Rec 分句直打 +
   * Idle 尾段直打并隐藏 */
  [coord syncHotkeyFromSnapshot:f18Snap];
  coord.axEditableOverrideForTesting = @YES;
  [injectedTexts removeAllObjects];
  fakeNowMs = 28000u;
  [coord handleGlobalHotkeyTriggered];
  t_check("voice cross-IME: editable focus sets targetEditable & minimal 108x38 pill",
          coord.isFramelessActive && coord.isFramelessTargetEditable && vw.isVisible &&
              vw.voiceView.showLivePreviewInRec &&
              fabs(vw.voiceView.frame.size.height - 58.0) < 0.5 &&
              fabs(vw.voiceView.frame.size.width - 128.0) < 0.5);

  uint64_t xRawUid = coord.framelessUtterId;
  YWMacVoiceEvent *xRawSeg = [[YWMacVoiceEvent alloc] init];
  xRawSeg.utterId = xRawUid;
  xRawSeg.state = YWMacVoiceStateRec;
  xRawSeg.finalText = @"第一句跨输入法直打，";
  [coord udsClient:client didReceiveVoiceEvent:xRawSeg];
  t_check("voice cross-IME: Rec+finalText injects sentence immediately",
          injectedTexts.count == 1u && [injectedTexts[0] isEqualToString:@"第一句跨输入法直打，"] &&
              !vw.isCopyableMode);

  YWMacVoiceEvent *xRawTail = [[YWMacVoiceEvent alloc] init];
  xRawTail.utterId = xRawUid;
  xRawTail.state = YWMacVoiceStateIdle;
  xRawTail.finalText = @"第二句收尾。";
  [coord udsClient:client didReceiveVoiceEvent:xRawTail];
  t_check("voice cross-IME: Idle+finalText injects tail & hides bar without copyable card",
          !coord.isFramelessActive && injectedTexts.count == 2u &&
              [injectedTexts[1] isEqualToString:@"第二句收尾。"] && !vw.isVisible &&
              !vw.isCopyableMode);

  /* 2n-2: 跨输入法选中输入框 -> 流式自动分段 Rec+finalText 立即贴入并清空上方气泡，Idle
   * 贴尾段并隐藏 */
  [coord syncHotkeyFromSnapshot:f18Snap];
  coord.axEditableOverrideForTesting = @YES;
  [injectedTexts removeAllObjects];
  fakeNowMs = 29000u;
  [coord handleGlobalHotkeyTriggered];
  uint64_t xLightUid = coord.framelessUtterId;
  YWMacVoiceEvent *xLightRec = [[YWMacVoiceEvent alloc] init];
  xLightRec.utterId = xLightUid;
  xLightRec.state = YWMacVoiceStateRec;
  xLightRec.finalText = @"自动分段第一段。";
  [coord udsClient:client didReceiveVoiceEvent:xLightRec];
  t_check("voice cross-IME seg: Rec+finalText injects immediately & keeps recording",
          coord.isFramelessActive && injectedTexts.count == 1u &&
              [injectedTexts[0] isEqualToString:@"自动分段第一段。"] &&
              vw.voiceView.previewText == nil);

  YWMacVoiceEvent *xLightDone = [[YWMacVoiceEvent alloc] init];
  xLightDone.utterId = xLightUid;
  xLightDone.state = YWMacVoiceStateIdle;
  xLightDone.finalText = @"最后尾段完成。";
  [coord udsClient:client didReceiveVoiceEvent:xLightDone];
  t_check("voice cross-IME seg: Idle injects tail text & hides bar",
          !coord.isFramelessActive && injectedTexts.count == 2u &&
              [injectedTexts[1] isEqualToString:@"最后尾段完成。"] && !vw.isVisible &&
              !vw.isCopyableMode);

  /* 2n-3: 跨输入法选中密码框 -> 硬拒录音并弹安全警示 */
  coord.axEditableOverrideForTesting = @(2);
  int startBeforeSec = atomic_load(&srv.iVoiceStartCount);
  fakeNowMs = 30000u;
  [coord handleGlobalHotkeyTriggered];
  t_check("voice cross-IME secure field: refuses voiceStart & shows security warning",
          !coord.isFramelessActive && atomic_load(&srv.iVoiceStartCount) == startBeforeSec &&
              vw.isVisible && [vw.voiceView.warnText containsString:@"密码"]);
  [vw hide];

  /* 2n-4: 双状态机串台物理隔离 — 非活跃态收到外来 utterId + finalText
   * 必须彻底忽略，不乱贴也不乱弹已复制 */
  [injectedTexts removeAllObjects];
  copiedCbText = nil;
  YWMacVoiceEvent *strayEv = [[YWMacVoiceEvent alloc] init];
  strayEv.utterId = 9999u;
  strayEv.state = YWMacVoiceStateIdle;
  strayEv.finalText = @"外来串台文字绝不能被劫持";
  [coord udsClient:client didReceiveVoiceEvent:strayEv];
  t_check("voice isolation: idle coordinator ignores foreign utterId+finalText without hijack",
          injectedTexts.count == 0u && copiedCbText == nil && !vw.isVisible && !vw.isCopyableMode);

  /* 2n-5: 未授辅助功能权限时无框终态写入剪贴板并展示 2.5s 复制预览卡片，绝不催促开辅助功能 */
  coord.axEditableOverrideForTesting = @(3);
  copiedCbText = nil;
  fakeNowMs = 31000u;
  [coord handleGlobalHotkeyTriggered];
  uint64_t noAxUid = coord.framelessUtterId;
  YWMacVoiceEvent *noAxDone = [[YWMacVoiceEvent alloc] init];
  noAxDone.utterId = noAxUid;
  noAxDone.state = YWMacVoiceStateIdle;
  noAxDone.finalText = @"未开辅助功能时的自动复制文本";
  [coord udsClient:client didReceiveVoiceEvent:noAxDone];
  t_check("voice missing-AX fallback: copies & shows 2.5s copyable preview without Accessibility nag",
          [copiedCbText isEqualToString:@"未开辅助功能时的自动复制文本"] &&
              [[tmpPb stringForType:NSPasteboardTypeString]
                  isEqualToString:@"未开辅助功能时的自动复制文本"] &&
              vw.isVisible && vw.isCopyableMode && vw.voiceView.copiedFeedback &&
              [vw.voiceView.copyableText isEqualToString:@"未开辅助功能时的自动复制文本"] &&
              vw.voiceView.copiedFeedbackLabel == nil &&
              vw.voiceView.warnText == nil && fabs(vw.pendingAutoHideDurationSec - 2.5) < 0.01);
  [vw hide];

  /* 2n-6: Carbon 全局热键 kEventHotKeyReleased 长按说 (>=350ms 松手停) vs 短按切 (<350ms 锁免提) */
  coord.axEditableOverrideForTesting = @YES;
  int stopBeforeHold = atomic_load(&srv.iVoiceStopCount);
  fakeNowMs = 32000u;
  [coord handleGlobalHotkeyTriggered];
  fakeNowMs = 32400u;
  [coord handleGlobalHotkeyReleased];
  t_check("voice global-hk hold-to-talk: release after 400ms (>=350ms) immediately stops",
          !coord.isFramelessActive && atomic_load(&srv.iVoiceStopCount) == stopBeforeHold + 1);
  [coord resetFramelessState];

  int stopBeforeTap = atomic_load(&srv.iVoiceStopCount);
  fakeNowMs = 33000u;
  [coord handleGlobalHotkeyTriggered];
  fakeNowMs = 33100u;
  [coord handleGlobalHotkeyReleased];
  BOOL stillRecAfterShortTap =
      (coord.isFramelessActive && atomic_load(&srv.iVoiceStopCount) == stopBeforeTap);
  fakeNowMs = 34000u;
  [coord handleGlobalHotkeyTriggered];
  t_check("voice global-hk tap-to-toggle: 100ms release locks hands-free, 2nd press stops",
          stillRecAfterShortTap && !coord.isFramelessActive &&
              atomic_load(&srv.iVoiceStopCount) == stopBeforeTap + 1);
  [coord resetFramelessState];
  [vw hide];

  /* 2n-6b (P0 Bug1 回归): Frameless editable=1 与 IMKit 严格单归属互斥 + 相同整理稿零重复粘贴 */
  [injectedTexts removeAllObjects];
  coord.axEditableOverrideForTesting = @YES;
  fakeNowMs = 34500u;
  [coord handleGlobalHotkeyTriggered];
  uint64_t dupUid = coord.framelessUtterId;
  /* 模拟中途 IMKit 被激活但绝不可劫持 Frameless 拥有的 dupUid */
  [ctrl activateServer:mockClient];
  NSInteger insBeforeDup = mockClient.insertCount;
  YWMacVoiceEvent *dupSeg = [[YWMacVoiceEvent alloc] init];
  dupSeg.utterId = dupUid;
  dupSeg.state = YWMacVoiceStateRec;
  dupSeg.rawText = @"还有一个问题我发现一个爸爸";
  dupSeg.finalText = @"还有一个问题，我发现一个爸爸。";
  [ctrl udsClient:client didReceiveVoiceEvent:dupSeg];
  [coord udsClient:client didReceiveVoiceEvent:dupSeg];
  YWMacVoiceEvent *dupEnd = [[YWMacVoiceEvent alloc] init];
  dupEnd.utterId = dupUid;
  dupEnd.state = YWMacVoiceStateIdle;
  dupEnd.rawText = @"还有一个问题，我发现一个爸爸。";
  dupEnd.finalText = @"还有一个问题，我发现一个爸爸。";
  [ctrl udsClient:client didReceiveVoiceEvent:dupEnd];
  [coord udsClient:client didReceiveVoiceEvent:dupEnd];
  t_check("voice P0 no-dup: frameless uid isolated from IMKit & identical final skipped (strictly "
          "1 commit)",
          injectedTexts.count == 1u &&
              [injectedTexts[0] isEqualToString:@"还有一个问题，我发现一个爸爸。"] &&
              mockClient.insertCount == insBeforeDup && !ctrl.isVoiceActive);
  [ctrl deactivateServer:mockClient];
  [coord resetFramelessState];
  [vw hide];

  /* 2n-7: #490 IMKit 统一气泡预览：REC->ASR 全程气泡展示（0 markedText）-> Idle 一次性落框 */
  [ctrl activateServer:mockClient];
  NSInteger insBeforeStream = mockClient.insertCount;
  NSInteger markedBeforeStream = mockClient.markedCount;
  YWMacVoiceEvent *stRec = [[YWMacVoiceEvent alloc] init];
  stRec.utterId = 501u;
  stRec.state = YWMacVoiceStateRec;
  stRec.rawText = @"正在流式出字";
  [ctrl udsClient:client didReceiveVoiceEvent:stRec];
  BOOL stMarked1 =
      (!ctrl.hasPreedit && mockClient.markedCount == markedBeforeStream &&
       [[YWMacVoiceWindow sharedWindow].voiceView.previewText isEqualToString:@"正在流式出字"] &&
       mockClient.insertCount == insBeforeStream);
  YWMacVoiceEvent *stAsr = [[YWMacVoiceEvent alloc] init];
  stAsr.utterId = 501u;
  stAsr.state = YWMacVoiceStateAsr;
  stAsr.rawText = @"正在流式出字尾字";
  [ctrl udsClient:client didReceiveVoiceEvent:stAsr];
  BOOL stMarked2 = (!ctrl.hasPreedit && mockClient.markedCount == markedBeforeStream &&
                    [[YWMacVoiceWindow sharedWindow].voiceView.previewText
                        isEqualToString:@"正在流式出字尾字"] &&
                    mockClient.insertCount == insBeforeStream);
  YWMacVoiceEvent *stDone = [[YWMacVoiceEvent alloc] init];
  stDone.utterId = 501u;
  stDone.state = YWMacVoiceStateIdle;
  stDone.finalText = @"正在流式出字尾字。";
  [ctrl udsClient:client didReceiveVoiceEvent:stDone];
  t_check("voice streaming IMKit (#490): REC->ASR previews in bubble (0 markedText), "
          "IDLE commits once",
          stMarked1 && stMarked2 && !ctrl.hasPreedit &&
              mockClient.markedCount == markedBeforeStream &&
              mockClient.insertCount == insBeforeStream + 1 &&
              [mockClient.lastInsertedText isEqualToString:@"正在流式出字尾字。"]);

  /* 2n-8: IMKit 录音期不断麦自动分段：REC(raw1)->REC(final1
   * 原子落永久文本)->REC(raw2)->IDLE(final2 绝不误删第一段) */
  [mockClient.buffer setString:@""];
  mockClient.selectedRangeValue = NSMakeRange(0u, 0u);
  YWMacVoiceEvent *asRaw1 = [[YWMacVoiceEvent alloc] init];
  asRaw1.utterId = 502u;
  asRaw1.state = YWMacVoiceStateRec;
  asRaw1.rawText = @"第一段流式草稿";
  [ctrl udsClient:client didReceiveVoiceEvent:asRaw1];
  YWMacVoiceEvent *asFin1 = [[YWMacVoiceEvent alloc] init];
  asFin1.utterId = 502u;
  asFin1.state = YWMacVoiceStateRec;
  asFin1.finalText = @"第一段已识别。";
  [ctrl udsClient:client didReceiveVoiceEvent:asFin1];
  BOOL asSeg1Ok = (!ctrl.hasPreedit && [mockClient.buffer isEqualToString:@"第一段已识别。"]);
  YWMacVoiceEvent *asRaw2 = [[YWMacVoiceEvent alloc] init];
  asRaw2.utterId = 502u;
  asRaw2.state = YWMacVoiceStateRec;
  asRaw2.rawText = @"第二段流式草稿";
  [ctrl udsClient:client didReceiveVoiceEvent:asRaw2];
  YWMacVoiceEvent *asFin2 = [[YWMacVoiceEvent alloc] init];
  asFin2.utterId = 502u;
  asFin2.state = YWMacVoiceStateIdle;
  asFin2.finalText = @"第二段已识别。";
  [ctrl udsClient:client didReceiveVoiceEvent:asFin2];
  t_check("voice streaming auto-segment IMKit: seg1 stays permanent & seg2 appends cleanly",
          asSeg1Ok && !ctrl.hasPreedit &&
              [mockClient.buffer isEqualToString:@"第一段已识别。第二段已识别。"]);
  [ctrl deactivateServer:mockClient];
  [vw hide];

  [coord suspendGlobalHotkey];
  [tmpPb releaseGlobally];

  /* 清理测试覆盖与服务端线程 */
  [YiweiInputController setMicAuthStatusOverrideForTesting:nil];
  [YiweiInputController setMonoClockOverrideForTesting:nil];
  [YiweiInputController setSecureInputOverrideForTesting:nil];
  [YiweiInputController setSharedStatusPopoverForTesting:nil];
  [YiweiInputController setSharedImeClientForTesting:nil];

  atomic_store(&srv.iStop, 1);
  pthread_join(srv.stTid, NULL);
  close(srv.iListenFd);
  (void)unlink(srv.acSockPath);
}

static void test_r1_preedit_clear_fn_synth_and_voice_edge_cases(void)
{
  t_mock_srv_st srv;
  memset(&srv, 0, sizeof(srv));
  srv.iListenFd = -1;
  atomic_init(&srv.iStop, 0);
  atomic_init(&srv.iHangMode, 0);
  atomic_init(&srv.u8Lang, YWMacLangZH);
  atomic_init(&srv.iPushFinalOnStop, 1);
  atomic_init(&srv.iStatefulPreedit, 1);
  (void)snprintf(srv.acSockPath, sizeof(srv.acSockPath), "/tmp/yw_mac_r1_%d.sock", (int)getpid());
  (void)unlink(srv.acSockPath);

  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un addr;
  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  memcpy(addr.sun_path, srv.acSockPath, strlen(srv.acSockPath) + 1u);
  int okBind = (fd >= 0 && bind(fd, (const struct sockaddr *)&addr, (socklen_t)sizeof(addr)) == 0 &&
                listen(fd, 4) == 0);
  t_check("r1-reg: mock server bind/listen", okBind != 0);
  if (!okBind)
  {
    if (fd >= 0)
    {
      close(fd);
    }
    return;
  }
  srv.iListenFd = fd;
  pthread_create(&srv.stTid, NULL, t_mock_srv_main, &srv);

  NSString *ep = [NSString stringWithUTF8String:srv.acSockPath];
  YWMacUdsClient *client = [[YWMacUdsClient alloc] initWithEndpoint:ep
                                                               role:YW_CLIENT_ROLE_IME_SHELL];
  YWMacStatusPopover *pop = [[YWMacStatusPopover alloc] initWithClient:client installStatusItem:NO];
  [pop refreshFromDaemon];

  /* ---- 1. P1-2: 方向键/ForwardDelete 合成 NSEventModifierFlagFunction 不污染后续单修饰录制 ----
   */
  [pop beginRecordingHotkey];
  [pop handleHotkeyRecordEvent:t_make_key_event(NSEventTypeKeyDown, kVK_LeftArrow,
                                                NSEventModifierFlagFunction, @"", NO)];
  t_check("r1 P1-2: LeftArrow with synthesized Fn flag rejected & stays recording",
          pop.recordingHotkey);
  [pop handleHotkeyRecordEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_RightOption,
                                                NSEventModifierFlagOption, @"", NO)];
  [pop handleHotkeyRecordEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_RightOption, 0, @"",
                                                NO)];
  t_check("r1 P1-2: RightOption succeeds on FIRST try immediately after LeftArrow",
          !pop.recordingHotkey && pop.snapshot.voiceHotkey.u8Kind == YWMacHotkeyKindSingleMod &&
              pop.snapshot.voiceHotkey.u16Keycode == YW_MAC_KEY_RALT &&
              pop.snapshot.voiceHotkey.u32ModMask == 0u);

  /* ForwardDelete 同理不污染；而物理按住 Fn + LeftArrow 再松 Fn 不应误录单 Fn */
  [pop beginRecordingHotkey];
  [pop handleHotkeyRecordEvent:t_make_key_event(NSEventTypeKeyDown, kVK_ForwardDelete,
                                                NSEventModifierFlagFunction, @"", NO)];
  [pop handleHotkeyRecordEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_Option,
                                                NSEventModifierFlagOption, @"", NO)];
  [pop handleHotkeyRecordEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_Option, 0, @"", NO)];
  t_check("r1 P1-2: LeftOption succeeds on FIRST try immediately after ForwardDelete",
          !pop.recordingHotkey && pop.snapshot.voiceHotkey.u8Kind == YWMacHotkeyKindSingleMod &&
              pop.snapshot.voiceHotkey.u16Keycode == YW_MAC_KEY_LALT);

  [pop beginRecordingHotkey];
  [pop handleHotkeyRecordEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_Function,
                                                NSEventModifierFlagFunction, @"", NO)];
  [pop handleHotkeyRecordEvent:t_make_key_event(NSEventTypeKeyDown, kVK_LeftArrow,
                                                NSEventModifierFlagFunction, @"", NO)];
  [pop handleHotkeyRecordEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_Function, 0, @"", NO)];
  t_check("r1 P1-2: physical Fn+LeftArrow then release Fn stays recording (no false single Fn)",
          pop.recordingHotkey);
  [pop handleHotkeyRecordEvent:t_make_key_event(NSEventTypeKeyDown, kVK_F18, 0, @"", NO)];
  t_check("r1 P1-2: F18 recorded cleanly after physical Fn release",
          !pop.recordingHotkey && pop.snapshot.voiceHotkey.u8Kind == YWMacHotkeyKindFKey &&
              pop.snapshot.voiceHotkey.u16Keycode == YW_MAC_KEY_F18);

  /* ---- 2. P1-1: 中文拼音预编辑态按 F18 唤醒语音，先发 0xFF1B 清服务端与前端候选，无鬼影残留 ----
   */
  __block uint64_t fakeNowMs = 20000u;
  [YiweiInputController setSharedImeClientForTesting:client];
  [YiweiInputController setSharedStatusPopoverForTesting:pop];
  [YiweiInputController setSecureInputOverrideForTesting:@NO];
  [YiweiInputController setMicAuthStatusOverrideForTesting:@(AVAuthorizationStatusAuthorized)];
  [YiweiInputController setMonoClockOverrideForTesting:^uint64_t {
    return fakeNowMs;
  }];

  YWTestMockIMKClient *mockClient = [[YWTestMockIMKClient alloc] init];
  YiweiInputController *ctrl = [[YiweiInputController alloc] initWithServer:nil
                                                                   delegate:nil
                                                                     client:nil];
  [ctrl activateServer:mockClient];

  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_ANSI_N, 0, @"n", NO)
                   client:mockClient];
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_ANSI_I, 0, @"i", NO)
                   client:mockClient];
  t_check("r1 P1-1: typing 'ni' shows preedit & candidate window before voice wake",
          ctrl.hasPreedit && [mockClient.lastMarkedText isEqualToString:@"ni"] &&
              [YWMacCandidateWindow sharedWindow].isVisible);

  /* 按 F18 短按唤醒语音：必须先同步发 0xFF1B 清空服务端 Rime 缓冲，并清前端 markedText + 隐藏候选窗
   */
  fakeNowMs = 20100u;
  BOOL f18Down = [ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_F18, 0, @"", NO)
                            client:mockClient];
  fakeNowMs = 20180u;
  BOOL f18Up = [ctrl handleEvent:t_make_key_event(NSEventTypeKeyUp, kVK_F18, 0, @"", NO)
                          client:mockClient];
  t_check("r1 P1-1: F18 wake sends 0xFF1B Esc to daemon, clears preedit & hides cand window",
          f18Down && f18Up && atomic_load(&srv.iEscClearCount) == 1 && !ctrl.hasPreedit &&
              [mockClient.lastMarkedText isEqualToString:@""] &&
              ![YWMacCandidateWindow sharedWindow].isVisible && ctrl.isVoiceActive &&
              ctrl.isVoiceHandsFree);

  /* 再按 F18 停录并上屏整理结果 */
  fakeNowMs = 21500u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_F18, 0, @"", NO)
                   client:mockClient];
  fakeNowMs = 21560u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyUp, kVK_F18, 0, @"", NO)
                   client:mockClient];
  (void)[client pumpNotify];
  t_check("r1 P1-1: voice commits text cleanly",
          !ctrl.isVoiceActive && mockClient.insertCount == 1 &&
              [mockClient.lastInsertedText isEqualToString:@"语音识别上屏"]);

  /* 语音完成后输入新字母 'h'：服务端无旧 'ni' 鬼影残留，preedit 严格仅为 'h' */
  fakeNowMs = 22000u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_ANSI_H, 0, @"h", NO)
                   client:mockClient];
  t_check("r1 P1-1: typing 'h' after voice commit produces clean 'h' (no 'nih' ghost preedit)",
          ctrl.hasPreedit && [mockClient.lastMarkedText isEqualToString:@"h"]);
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_Escape, 0, @"", NO)
                   client:mockClient];

  /* ---- 3. P2-1: _voiceStopping 期间短按不重入误置 handsFree + onRevert 使用单调时钟与
   * _lastTextClient ---- */
  atomic_store(&srv.iPushFinalOnStop, 0);
  int startsBeforeStop = atomic_load(&srv.iVoiceStartCount);
  int stopsBeforeStop = atomic_load(&srv.iVoiceStopCount);
  fakeNowMs = 25000u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_F18, 0, @"", NO)
                   client:mockClient];
  /* 录音期流式写入预编辑文字 */
  YWMacVoiceEvent *preStopRec = [[YWMacVoiceEvent alloc] init];
  preStopRec.utterId = 76u;
  preStopRec.state = YWMacVoiceStateRec;
  preStopRec.rawText = @"已说出的原话";
  [ctrl udsClient:client didReceiveVoiceEvent:preStopRec];
  fakeNowMs = 25380u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyUp, kVK_F18, 0, @"", NO)
                   client:mockClient];
  t_check("r1 P2-1: hold-to-talk sent voiceStop & waiting for ASR/Polish",
          atomic_load(&srv.iVoiceStartCount) == startsBeforeStop + 1 &&
              atomic_load(&srv.iVoiceStopCount) == stopsBeforeStop + 1 && ctrl.isVoiceActive &&
              !ctrl.isVoiceHandsFree);

  /* 等待 ASR/Polish 期间再次按 F18：保留已说原话落框并立即收起药丸，绝不清空文字也不重入 handsFree
   */
  int cancelsBeforeAbort = atomic_load(&srv.iVoiceCancelCount);
  fakeNowMs = 25450u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_F18, 0, @"", NO)
                   client:mockClient];
  fakeNowMs = 25510u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyUp, kVK_F18, 0, @"", NO)
                   client:mockClient];
  t_check("r1 P2-1: pressing F18 during _voiceStopping keeps raw text & closes cleanly",
          !ctrl.isVoiceActive && !ctrl.isVoiceHandsFree && !ctrl.hasPreedit &&
              [mockClient.lastInsertedText isEqualToString:@"已说出的原话"] &&
              atomic_load(&srv.iVoiceCancelCount) == cancelsBeforeAbort + 1 &&
              atomic_load(&srv.iVoiceStartCount) == startsBeforeStop + 1 &&
              atomic_load(&srv.iVoiceStopCount) == stopsBeforeStop + 1);

  /* 服务端推送 Idle 终态，重置活跃态并收起浮条、提交终稿 */
  YWMacVoiceEvent *revEv = [[YWMacVoiceEvent alloc] init];
  revEv.utterId = 77u;
  revEv.state = YWMacVoiceStateIdle;
  revEv.rawText = @"一苇输入法";
  revEv.finalText = @"一苇输入法";
  fakeNowMs = 26000u;
  [ctrl udsClient:client didReceiveVoiceEvent:revEv];
  t_check("r1 P2-1: Idle terminal event resets active state, hides pill & commits finalText",
          !ctrl.isVoiceActive && !ctrl.isVoiceHandsFree &&
              ![YWMacVoiceWindow sharedWindow].isVisible &&
              [mockClient.lastInsertedText isEqualToString:@"一苇输入法"]);

  /* isSecureInputActive 期间清空未完结 _voiceKeyDownActive */
  fakeNowMs = 30000u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_F18, 0, @"", NO)
                   client:mockClient];
  [YiweiInputController setSecureInputOverrideForTesting:@YES];
  BOOL secPass = [ctrl handleEvent:t_make_key_event(NSEventTypeKeyUp, kVK_F18, 0, @"", NO)
                            client:mockClient];
  [YiweiInputController setSecureInputOverrideForTesting:@NO];
  BOOL strayUp = [ctrl handleEvent:t_make_key_event(NSEventTypeKeyUp, kVK_F18, 0, @"", NO)
                            client:mockClient];
  t_check("r1 P2-1: secure input clears stale _voiceKeyDownActive so later KeyUp passes through",
          !secPass && !strayUp);
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_Escape, 0, @"", NO)
                   client:mockClient];

  [YiweiInputController setMicAuthStatusOverrideForTesting:nil];
  [YiweiInputController setMonoClockOverrideForTesting:nil];
  [YiweiInputController setSecureInputOverrideForTesting:nil];
  [YiweiInputController setSharedStatusPopoverForTesting:nil];
  [YiweiInputController setSharedImeClientForTesting:nil];

  atomic_store(&srv.iStop, 1);
  pthread_join(srv.stTid, NULL);
  close(srv.iListenFd);
  (void)unlink(srv.acSockPath);
}

static void test_r2_unfocused_voice_stopping_reset(void)
{
  t_mock_srv_st srv;
  memset(&srv, 0, sizeof(srv));
  srv.iListenFd = -1;
  atomic_init(&srv.iStop, 0);
  atomic_init(&srv.iHangMode, 0);
  atomic_init(&srv.u8Lang, YWMacLangZH);
  atomic_init(&srv.iPushFinalOnStop, 0);
  (void)snprintf(srv.acSockPath, sizeof(srv.acSockPath), "/tmp/yw_mac_r2_%d.sock", (int)getpid());
  (void)unlink(srv.acSockPath);

  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un addr;
  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  memcpy(addr.sun_path, srv.acSockPath, strlen(srv.acSockPath) + 1u);
  int okBind = (fd >= 0 && bind(fd, (const struct sockaddr *)&addr, (socklen_t)sizeof(addr)) == 0 &&
                listen(fd, 4) == 0);
  t_check("r2-reg: mock server bind/listen", okBind != 0);
  if (!okBind)
  {
    if (fd >= 0)
    {
      close(fd);
    }
    return;
  }
  srv.iListenFd = fd;
  pthread_create(&srv.stTid, NULL, t_mock_srv_main, &srv);

  NSString *ep = [NSString stringWithUTF8String:srv.acSockPath];
  YWMacUdsClient *client = [[YWMacUdsClient alloc] initWithEndpoint:ep
                                                               role:YW_CLIENT_ROLE_IME_SHELL];
  YWMacStatusPopover *pop = [[YWMacStatusPopover alloc] initWithClient:client installStatusItem:NO];
  [pop refreshFromDaemon];

  __block uint64_t fakeNowMs = 40000u;
  [YiweiInputController setSharedImeClientForTesting:client];
  [YiweiInputController setSharedStatusPopoverForTesting:pop];
  [YiweiInputController setSecureInputOverrideForTesting:@NO];
  [YiweiInputController setMicAuthStatusOverrideForTesting:@(AVAuthorizationStatusAuthorized)];
  [YiweiInputController setMonoClockOverrideForTesting:^uint64_t {
    return fakeNowMs;
  }];

  YWTestMockIMKClient *winA = [[YWTestMockIMKClient alloc] init];
  YiweiInputController *ctrl = [[YiweiInputController alloc] initWithServer:nil
                                                                   delegate:nil
                                                                     client:nil];
  yw_mac_hotkey_st f18Hk = yw_mac_hotkey_default();
  f18Hk.u8Kind = YWMacHotkeyKindFKey;
  f18Hk.u16Keycode = YW_MAC_KEY_F18;
  f18Hk.u32ModMask = 0u;
  t_check("r2-reg: update mock daemon hotkey to F18", [client updateVoiceHotkey:f18Hk
                                                                      outStatus:NULL]);
  [ctrl activateServer:winA];

  /* 1. 窗口 A 按 F18 唤醒免提 -> 再按 F18 停录进入 _voiceStopping == YES */
  fakeNowMs = 40100u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_F18, 0, @"", NO) client:winA];
  fakeNowMs = 40180u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyUp, kVK_F18, 0, @"", NO) client:winA];
  fakeNowMs = 41000u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_F18, 0, @"", NO) client:winA];
  fakeNowMs = 41060u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyUp, kVK_F18, 0, @"", NO) client:winA];
  t_check("r2 P1-NEW: F18 stop enters _voiceStopping waiting for ASR/Polish",
          atomic_load(&srv.iVoiceStartCount) == 1 && atomic_load(&srv.iVoiceStopCount) == 1 &&
              ctrl.isVoiceActive && !ctrl.isVoiceHandsFree);

  /* 2. 切去窗口 B 失焦 -> 服务端推送 Idle 终态：绝不错窗上屏且语音停录状态彻底清零 */
  [ctrl deactivateServer:winA];
  YWMacVoiceEvent *revA = [[YWMacVoiceEvent alloc] init];
  revA.utterId = 88u;
  revA.state = YWMacVoiceStateIdle;
  revA.rawText = @"原文A";
  revA.finalText = @"绝不错窗上屏A";
  [ctrl udsClient:client didReceiveVoiceEvent:revA];
  t_check("r2 P1-NEW: unfocused Idle does NOT commit to winA & clears voice state",
          winA.insertCount == 0 && !ctrl.isVoiceActive && !ctrl.isVoiceHandsFree);

  /* 3. 切回窗口 A 再按 F18：必须立即正常唤醒语音，无 _voiceStopping 热键死锁 */
  [ctrl activateServer:winA];
  fakeNowMs = 43000u;
  BOOL wakeDown = [ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_F18, 0, @"", NO)
                             client:winA];
  fakeNowMs = 43080u;
  BOOL wakeUp = [ctrl handleEvent:t_make_key_event(NSEventTypeKeyUp, kVK_F18, 0, @"", NO)
                           client:winA];
  t_check("r2 P1-NEW: returning to winA and pressing F18 immediately wakes voice",
          wakeDown && wakeUp && atomic_load(&srv.iVoiceStartCount) == 2 && ctrl.isVoiceActive &&
              ctrl.isVoiceHandsFree);

  /* 3b. 80ms 音量心跳（rawText=nil）仅刷新声波电平、全程 0 setMarkedText 且保留气泡预览 */
  NSInteger markedBeforePart = winA.markedCount;
  YWMacVoiceEvent *partEv = [[YWMacVoiceEvent alloc] init];
  partEv.utterId = 89u;
  partEv.state = YWMacVoiceStateRec;
  partEv.audioLevel = 45u;
  partEv.rawText = @"实时增量预览";
  [ctrl udsClient:client didReceiveVoiceEvent:partEv];
  YWMacVoiceEvent *hbEv = [[YWMacVoiceEvent alloc] init];
  hbEv.utterId = 89u;
  hbEv.state = YWMacVoiceStateRec;
  hbEv.audioLevel = 78u;
  hbEv.rawText = nil;
  [ctrl udsClient:client didReceiveVoiceEvent:hbEv];
  YWMacVoiceEvent *samePartEv = [[YWMacVoiceEvent alloc] init];
  samePartEv.utterId = 89u;
  samePartEv.state = YWMacVoiceStateRec;
  samePartEv.audioLevel = 82u;
  samePartEv.rawText = @"实时增量预览";
  [ctrl udsClient:client didReceiveVoiceEvent:samePartEv];
  t_check(
      "voice heartbeat (#490): updates audioLevel with 0 setMarkedText and preserves bubble "
      "preview",
      winA.markedCount == markedBeforePart &&
          [YWMacVoiceWindow sharedWindow].voiceView.showLivePreviewInRec &&
          [YWMacVoiceWindow sharedWindow].voiceView.audioLevel == 82u &&
          [[YWMacVoiceWindow sharedWindow].voiceView.previewText isEqualToString:@"实时增量预览"]);

  /* 3c. 原文极速分句落字：REC 态带 finalText 直接永久 insertText 上屏 */
  NSInteger insBeforeSeg = winA.insertCount;
  YWMacVoiceEvent *segEv = [[YWMacVoiceEvent alloc] init];
  segEv.utterId = 89u;
  segEv.state = YWMacVoiceStateRec;
  segEv.audioLevel = 12u;
  segEv.finalText = @"第一句落屏，";
  [ctrl udsClient:client didReceiveVoiceEvent:segEv];
  t_check("voice raw segment: REC + finalText commits directly via insertText",
          winA.insertCount == insBeforeSeg + 1 &&
              [winA.lastInsertedText isEqualToString:@"第一句落屏，"]);

  /* 3d. 语音语种三档 IPC 切换与浮条模式/语种胶囊文案 */
  t_check("voice lang: updateVoiceLang ZH roundtrip",
          [client updateVoiceLang:YWMacVoiceLangZH] &&
              atomic_load(&srv.u8VoiceLang) == YWMacVoiceLangZH);
  YWMacVoiceBarView *bar = [YWMacVoiceWindow sharedWindow].voiceView;
  bar.voiceLang = YWMacVoiceLangZH;
  t_check("voice bar capsule (#472): hides polish-mode capsule in single-model mode & shows "
          "language only",
          ![bar showsModeCapsule] && [[bar modeCapsuleLabel] isEqualToString:@"中文 ▾"]);

  /* 3e. 语音态 Return：录音中首按停录收尾；停录识别中连发吞掉，再次主动按 Return
   * 则立即放行发送并取消待决识别 */
  int stopBeforeRet = atomic_load(&srv.iVoiceStopCount);
  int cancelBeforeRet = atomic_load(&srv.iVoiceCancelCount);
  BOOL retHandled = [ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_Return, 0, @"\r", NO)
                               client:winA];
  BOOL retRepeat = [ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_Return, 0, @"\r", YES)
                              client:winA];
  t_check("voice OK key: Return stops recording cleanly and swallows key-repeat while stopping",
          retHandled && retRepeat && atomic_load(&srv.iVoiceStopCount) == stopBeforeRet + 1 &&
              ctrl.isVoiceActive && ctrl.isVoiceStopping && winA.insertCount == insBeforeSeg + 1);
  BOOL retSendNow = [ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_Return, 0, @"\r", NO)
                               client:winA];
  t_check("voice P0 Enter-during-asr: fresh Return dismisses pending ASR and passes through",
          !retSendNow && !ctrl.isVoiceActive && !ctrl.isVoiceStopping &&
              atomic_load(&srv.iVoiceCancelCount) == cancelBeforeRet + 1);
  /* 3f. #490 统一分段落字管线：2 段 REC 干净落框 + ASR 气泡预览（不插框）-> Idle 干净补落尾段 */
  [winA.buffer setString:@""];
  winA.selectedRangeValue = NSMakeRange(0u, 0u);
  NSInteger insPreWeChat = winA.insertCount;
  NSInteger markedPreWeChat = winA.markedCount;

  YWMacVoiceEvent *seg1 = [[YWMacVoiceEvent alloc] init];
  seg1.utterId = 191u;
  seg1.state = YWMacVoiceStateRec;
  seg1.finalText = @"第一句，";
  [ctrl udsClient:client didReceiveVoiceEvent:seg1];

  YWMacVoiceEvent *seg2 = [[YWMacVoiceEvent alloc] init];
  seg2.utterId = 191u;
  seg2.state = YWMacVoiceStateRec;
  seg2.finalText = @"今天下午";
  [ctrl udsClient:client didReceiveVoiceEvent:seg2];

  YWMacVoiceEvent *asrRaw = [[YWMacVoiceEvent alloc] init];
  asrRaw.utterId = 191u;
  asrRaw.state = YWMacVoiceStateAsr;
  asrRaw.rawText = @"开个会";
  [ctrl udsClient:client didReceiveVoiceEvent:asrRaw];
  BOOL segsLandedBubbleTail =
      (winA.insertCount == insPreWeChat + 2 && winA.markedCount == markedPreWeChat &&
       [winA.buffer isEqualToString:@"第一句，今天下午"] &&
       [[YWMacVoiceWindow sharedWindow].voiceView.previewText isEqualToString:@"开个会"]);

  YWMacVoiceEvent *asrDone = [[YWMacVoiceEvent alloc] init];
  asrDone.utterId = 191u;
  asrDone.state = YWMacVoiceStateIdle;
  asrDone.rawText = @"开个会";
  asrDone.finalText = @"开会。";
  [ctrl udsClient:client didReceiveVoiceEvent:asrDone];
  BOOL tailCommittedCleanly =
      (winA.insertCount == insPreWeChat + 3 && winA.markedCount == markedPreWeChat &&
       [winA.buffer isEqualToString:@"第一句，今天下午开会。"]);
  t_check("voice segment pipeline (#490): 2 REC segments + ASR bubble -> Idle appends "
          "tail cleanly with 0 setMarkedText",
          segsLandedBubbleTail && tailCommittedCleanly);

  /* 3g. 固定锚点 + 紧凑宽度：多次不同 caret 与超长文案更新，midX/minY 纹丝不动且宽 <= 420px */
  [YWMacVoiceWindow setPersistAnchorForTesting:NO];
  [[YWMacVoiceWindow sharedWindow] resetAnchorForTesting];
  YWMacVoiceEvent *anc1 = [[YWMacVoiceEvent alloc] init];
  anc1.utterId = 195u;
  anc1.state = YWMacVoiceStateRec;
  anc1.audioLevel = 30u;
  [[YWMacVoiceWindow sharedWindow] updateWithVoiceEvent:anc1
                                                  caret:NSMakeRect(100, 100, 2, 18)
                                               onCancel:nil];
  NSRect f1 = [YWMacVoiceWindow sharedWindow].panelFrame;

  YWMacVoiceEvent *anc2 = [[YWMacVoiceEvent alloc] init];
  anc2.utterId = 195u;
  anc2.state = YWMacVoiceStateAsr;
  anc2.rawText = @"这是一段超级长超过二十个字的语音转写测试文本用来验证浮条宽度不会撑爆屏幕";
  [YWMacVoiceWindow sharedWindow].voiceView.showLivePreviewInRec = YES;
  [[YWMacVoiceWindow sharedWindow] updateWithVoiceEvent:anc2
                                                  caret:NSMakeRect(900, 700, 2, 18)
                                               onCancel:nil];
  NSRect f2 = [YWMacVoiceWindow sharedWindow].panelFrame;
  t_check("voice bar anchor: midX & minY stay locked across caret jumps and width stays compact",
          fabs(NSMidX(f1) - NSMidX(f2)) <= 1.0 && fabs(NSMinY(f1) - NSMinY(f2)) <= 1.0 &&
              f2.size.width <= 420.0);
  [YWMacVoiceWindow sharedWindow].voiceView.showLivePreviewInRec = NO;
  [YWMacVoiceWindow setPersistAnchorForTesting:YES];

  /* ASR 气泡预览后 Idle 落字一次不重复 */
  [winA.buffer setString:@""];
  winA.selectedRangeValue = NSMakeRange(0u, 0u);
  NSInteger insPreFb = winA.insertCount;
  YWMacVoiceEvent *asrFb = [[YWMacVoiceEvent alloc] init];
  asrFb.utterId = 192u;
  asrFb.state = YWMacVoiceStateAsr;
  asrFb.rawText = @"收尾直出原话";
  [ctrl udsClient:client didReceiveVoiceEvent:asrFb];
  YWMacVoiceEvent *idleFb = [[YWMacVoiceEvent alloc] init];
  idleFb.utterId = 192u;
  idleFb.state = YWMacVoiceStateIdle;
  idleFb.finalText = @"收尾直出原话";
  [ctrl udsClient:client didReceiveVoiceEvent:idleFb];
  t_check("voice asr->idle: Idle after ASR preview commits once without duplicate text",
          winA.insertCount == insPreFb + 1 && [winA.buffer isEqualToString:@"收尾直出原话"]);

  /* 3h. 录音中按普通字母键：立即取消后台语音并置 _dismissedUtterId 防滞后 33ms REC
   * 心跳诈尸，绝不丢已落框文字且正常打字 */
  atomic_store(&srv.iStatefulPreedit, 1);
  srv.acPreeditBuf[0] = '\0';
  [winA.buffer setString:@"已落框文字"];
  winA.selectedRangeValue = NSMakeRange(5u, 0u);
  YWMacVoiceEvent *recForType = [[YWMacVoiceEvent alloc] init];
  recForType.utterId = 196u;
  recForType.state = YWMacVoiceStateRec;
  [ctrl udsClient:client didReceiveVoiceEvent:recForType];
  int cancelBeforeType = atomic_load(&srv.iVoiceCancelCount);
  BOOL keyDuringRec =
      [ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_ANSI_N, 0, @"n", NO) client:winA];
  /* 模拟 10ms 后到达的滞后 33ms REC 心跳：必须被 _dismissedUtterId 硬栅栏拦截，绝不诈尸复活！ */
  YWMacVoiceEvent *staleRec = [[YWMacVoiceEvent alloc] init];
  staleRec.utterId = 196u;
  staleRec.state = YWMacVoiceStateRec;
  staleRec.audioLevel = 65u;
  [ctrl udsClient:client didReceiveVoiceEvent:staleRec];
  t_check("voice smooth typing exit: normal key cancels voice, blocks stale REC zombie, & types",
          keyDuringRec && !ctrl.isVoiceActive && ![YWMacVoiceWindow sharedWindow].isVisible &&
              atomic_load(&srv.iVoiceCancelCount) == cancelBeforeType + 1 &&
              [winA.buffer isEqualToString:@"已落框文字"] &&
              [winA.lastMarkedText isEqualToString:@"n"]);

  /* 3h-2. _stoppingUtterId 栅栏 + 单击录音小药丸停录：滞后 REC 心跳绝不把「整理中…」重置回录音态 */
  YWMacVoiceEvent *recForClick = [[YWMacVoiceEvent alloc] init];
  recForClick.utterId = 197u;
  recForClick.state = YWMacVoiceStateRec;
  [ctrl udsClient:client didReceiveVoiceEvent:recForClick];
  int stopBeforePillClick = atomic_load(&srv.iVoiceStopCount);
  void (^stopCb)(void) = [YWMacVoiceWindow sharedWindow].voiceView.onStop;
  if (stopCb != nil)
  {
    stopCb();
  }
  YWMacVoiceEvent *staleRec2 = [[YWMacVoiceEvent alloc] init];
  staleRec2.utterId = 197u;
  staleRec2.state = YWMacVoiceStateRec;
  staleRec2.audioLevel = 80u;
  [ctrl udsClient:client didReceiveVoiceEvent:staleRec2];
  t_check("voice pill click-to-stop & stopping fence: stale REC heartbeat cannot revert ASR",
          stopCb != nil && atomic_load(&srv.iVoiceStopCount) == stopBeforePillClick + 1 &&
              [YWMacVoiceWindow sharedWindow].currentState == YWMacVoiceStateAsr);
  YWMacVoiceEvent *done197 = [[YWMacVoiceEvent alloc] init];
  done197.utterId = 197u;
  done197.state = YWMacVoiceStateIdle;
  [ctrl udsClient:client didReceiveVoiceEvent:done197];
  /* 恢复 preedit 为 n 以无缝衔接 3i 连续打字测试 */
  srv.acPreeditBuf[0] = '\0';
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_ANSI_N, 0, @"n", NO)
                   client:winA];

  /* 3i. 同串预编辑连打光标 XPC 缓存：连敲 i、h 只查询 1 次 caret（已在首字 n 查询过） */
  NSInteger caretBeforeStreak = winA.caretQueryCount;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_ANSI_I, 0, @"i", NO)
                   client:winA];
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_ANSI_H, 0, @"h", NO)
                   client:winA];
  t_check("caret XPC cache: multi-key pinyin streak reuses cached caret (0 extra XPC calls)",
          winA.caretQueryCount == caretBeforeStreak &&
              [winA.lastMarkedText isEqualToString:@"nih"]);

  /* 清空预编辑后测试：无预编辑态普通 Backspace 0 IPC 直通，而 Shift+Backspace 仍走 IPC */
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_Escape, 0, @"", NO) client:winA];
  int keyIpcBeforeDel = atomic_load(&srv.iKeyEventCount);
  BOOL bareDel = [ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_Delete, 0, @"", NO)
                            client:winA];
  int keyIpcAfterBareDel = atomic_load(&srv.iKeyEventCount);
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_Delete, NSEventModifierFlagShift,
                                           @"", NO)
                   client:winA];
  int keyIpcAfterShiftDel = atomic_load(&srv.iKeyEventCount);
  t_check("fast delete: bare Backspace bypasses IPC (0ns), Shift+Backspace still reaches daemon",
          !bareDel && keyIpcAfterBareDel == keyIpcBeforeDel &&
              keyIpcAfterShiftDel == keyIpcBeforeDel + 1);
  atomic_store(&srv.iStatefulPreedit, 0);

  /* 还原到正常免提态供后续第 4 步测试 */
  YWMacVoiceEvent *resetRec = [[YWMacVoiceEvent alloc] init];
  resetRec.utterId = 89u;
  resetRec.state = YWMacVoiceStateRec;
  [ctrl udsClient:client didReceiveVoiceEvent:resetRec];

  /* 4. 仍在免提录音态（_voiceStopping==NO）失焦时收到终态
   * Idle：同样无条件清零且不错窗上屏 */
  NSInteger insBeforeUnfocused = winA.insertCount;
  [ctrl deactivateServer:winA];
  YWMacVoiceEvent *revB = [[YWMacVoiceEvent alloc] init];
  revB.utterId = 89u;
  revB.state = YWMacVoiceStateIdle;
  revB.finalText = @"绝不错窗上屏B";
  [ctrl udsClient:client didReceiveVoiceEvent:revB];
  t_check(
      "r2 P1-NEW: unfocused terminal event resets active hands-free without cross-window commit",
      winA.insertCount == insBeforeUnfocused && !ctrl.isVoiceActive && !ctrl.isVoiceHandsFree);

  [ctrl activateServer:winA];
  fakeNowMs = 45000u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_F18, 0, @"", NO) client:winA];
  fakeNowMs = 45080u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyUp, kVK_F18, 0, @"", NO) client:winA];
  [ctrl deactivateServer:winA];
  YWMacVoiceEvent *idleEv = [[YWMacVoiceEvent alloc] init];
  idleEv.utterId = 90u;
  idleEv.state = YWMacVoiceStateIdle;
  [ctrl udsClient:client didReceiveVoiceEvent:idleEv];
  t_check("r2 P1-NEW: unfocused Idle resets voice active state cleanly",
          atomic_load(&srv.iVoiceStartCount) == 3 && !ctrl.isVoiceActive && !ctrl.isVoiceHandsFree);

  [YiweiInputController setMicAuthStatusOverrideForTesting:nil];
  [YiweiInputController setMonoClockOverrideForTesting:nil];
  [YiweiInputController setSecureInputOverrideForTesting:nil];
  [YiweiInputController setSharedStatusPopoverForTesting:nil];
  [YiweiInputController setSharedImeClientForTesting:nil];

  atomic_store(&srv.iStop, 1);
  pthread_join(srv.stTid, NULL);
  close(srv.iListenFd);
  (void)unlink(srv.acSockPath);
}

static void test_p2_unified_panel_and_bridge(void)
{
  /* 1. 独立小工具 300px 面板（YiweiTools.app 专用，0 输入法/语音耦合） */
  YWMacUdsClient *client = [[YWMacUdsClient alloc] initWithEndpoint:@"/tmp/yw_p2_unused.sock"
                                                               role:YW_CLIENT_ROLE_TRAY_PANEL];
  YWMacUnifiedPanel *up = [[YWMacUnifiedPanel alloc] initWithClient:client];
  t_check("p2-panel: width strictly 300px & NonactivatingPanel",
          fabs(up.panelWidth - 300.0) < 0.01 &&
              ((up.panel.styleMask & NSWindowStyleMaskNonactivatingPanel) != 0u));

  /* 2. 实心单色系统剪影（苹果/视窗/企鹅）与拓扑快照孤立检测 */
  NSRect box = NSMakeRect(0.0, 0.0, 24.0, 24.0);
  NSBezierPath *pMac = [YWMacShareMapView solidSilhouettePathForOS:1u inRect:box];
  NSBezierPath *pWin = [YWMacShareMapView solidSilhouettePathForOS:2u inRect:box];
  NSBezierPath *pLin = [YWMacShareMapView solidSilhouettePathForOS:3u inRect:box];
  t_check("p2-map: 3 solid OS silhouette paths non-empty",
          pMac.elementCount > 5 && pWin.elementCount > 10 && pLin.elementCount > 10);

  NSString *snap =
      @"{\"self_id\":\"aaa\",\"name\":\"Mac\",\"port\":47800,\"code\":\"K7M4-P2XQ\","
       "\"members\":[{\"id\":\"aaa\",\"name\":\"Mac\",\"ip\":\"192.168.1.12\",\"port\":47800,"
       "\"os\":1,\"online\":true,\"gx\":0,\"gy\":0},"
       "{\"id\":\"bbb\",\"name\":\"Win\",\"ip\":\"192.168.1.20\",\"port\":47800,"
       "\"os\":2,\"online\":true,\"gx\":1,\"gy\":0},"
       "{\"id\":\"ccc\",\"name\":\"Linux\",\"ip\":\"192.168.1.25\",\"port\":47800,"
       "\"os\":3,\"online\":true,\"gx\":3,\"gy\":2}]}";
  [up applySnapshotJson:snap];
  [up setShareExpanded:YES];
  NSArray<YWMacSharePeer *> *lonely = [up.mapView lonelyPeers];
  t_check("p2-map: detects isolated Linux peer at (3,2)",
          up.peers.count == 3 && lonely.count == 1 && [lonely[0].peerId isEqualToString:@"ccc"]);

  /* P2-3 & P1-3 回归核验：发现设备入组后自动清红点；语音热键结束录制即时同步统一面板 */
  yw_shell_share_ev_st fev;
  memset(&fev, 0, sizeof(fev));
  fev.u8Kind = YW_SHARE_EV_FOUND;
  strlcpy(fev.acPeerId, "ddd", sizeof(fev.acPeerId));
  strlcpy(fev.acPeerName, "NewPC", sizeof(fev.acPeerName));
  [up udsClient:client didReceiveShareEvent:&fev];
  t_check("p2-found: adds unknown peer to foundPeers", up.foundPeers.count == 1);
  NSString *snapJoined =
      @"{\"self_id\":\"aaa\",\"name\":\"Mac\",\"port\":47800,\"code\":\"K7M4-P2XQ\","
       "\"members\":[{\"id\":\"aaa\",\"name\":\"Mac\",\"os\":1,\"online\":true,\"gx\":0,\"gy\":0},"
       "{\"id\":\"ddd\",\"name\":\"NewPC\",\"os\":2,\"online\":true,\"gx\":1,\"gy\":0}]}";
  [up applySnapshotJson:snapJoined];
  t_check("p2-found P2-3: removes joined peer from foundPeers", up.foundPeers.count == 0);

  /* 3. 截图快捷键解析/格式化 + TransientType 剪贴板快照还原桥接（独立临时剪贴板零污染） */
  uint32_t kc = 0u, mods = 0u;
  t_check("p2-hk: parse & display shift+ctrl+a -> ⇧⌃A",
          yw_mac_cap_hotkey_parse(@"shift+ctrl+a", &kc, &mods) && kc == 0u && mods != 0u &&
              [yw_mac_cap_hotkey_display(@"shift+ctrl+a") isEqualToString:@"⇧⌃A"]);

  NSPasteboard *tmpPb = [NSPasteboard pasteboardWithUniqueName];
  [tmpPb clearContents];
  [tmpPb setString:@"host-original-secret" forType:NSPasteboardTypeString];
  YWMacClipBridge *cb = [[YWMacClipBridge alloc] initWithPasteboard:tmpPb];
  NSData *remoteData = [@"guest-carried-text" dataUsingEncoding:NSUTF8StringEncoding];
  t_check(
      "p2-clip: apply remote clip marks org.nspasteboard.TransientType",
      [cb applyRemoteClipKind:YW_SHARE_CLIP_TEXT data:remoteData] &&
          [[tmpPb stringForType:NSPasteboardTypeString] isEqualToString:@"guest-carried-text"] &&
          [tmpPb dataForType:@"org.nspasteboard.TransientType"] != nil);

  /* 模拟客端在本机新复制一段文本，离开后应带回并还原宿主原剪贴板 */
  [tmpPb clearContents];
  [tmpPb setString:@"guest-copied-back" forType:NSPasteboardTypeString];
  uint8_t backKind = 0u;
  NSData *backData = nil;
  BOOL changed = [cb restoreOwnClipAndCollectBackKind:&backKind outData:&backData];
  NSString *backStr =
      backData ? [[NSString alloc] initWithData:backData encoding:NSUTF8StringEncoding] : nil;
  t_check(
      "p2-clip: restore recovers host clip and collects guest copy back",
      changed && backKind == YW_SHARE_CLIP_TEXT && [backStr isEqualToString:@"guest-copied-back"] &&
          [[tmpPb stringForType:NSPasteboardTypeString] isEqualToString:@"host-original-secret"] &&
          !cb.guestClipActive);

  /* 3b. YW-088: 不存在路径绝不清空宿主剪贴板 + 真实 fileURL 读写优先于文件名 + 防回环实时轮询 */
  NSData *ghostFileData = [@"C:\\Users\\nobody\\ghost_088.txt" dataUsingEncoding:NSUTF8StringEncoding];
  t_check("p2-clip YW-088: nonexistent FILE_PATHS returns NO and preserves host clip",
          ![cb applyRemoteClipKind:YW_SHARE_CLIP_FILE_PATHS data:ghostFileData] &&
              [[tmpPb stringForType:NSPasteboardTypeString] isEqualToString:@"host-original-secret"] &&
              !cb.guestClipActive);

  NSString *tmpFile =
      [NSTemporaryDirectory() stringByAppendingPathComponent:@"yw_mac_clip_088_demo.txt"];
  [@"yw088-payload" writeToFile:tmpFile atomically:YES encoding:NSUTF8StringEncoding error:nil];
  NSData *realFileData = [tmpFile dataUsingEncoding:NSUTF8StringEncoding];
  BOOL appliedReal = [cb applyRemoteClipKind:YW_SHARE_CLIP_FILE_PATHS data:realFileData];
  NSArray<NSURL *> *appliedUrls =
      [tmpPb readObjectsForClasses:@[ [NSURL class] ]
                           options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
  t_check("p2-clip YW-088: existing FILE_PATHS writes FileURL + TransientType",
          appliedReal && [tmpPb dataForType:@"org.nspasteboard.TransientType"] != nil &&
              appliedUrls.count == 1u && [appliedUrls.firstObject.path isEqualToString:tmpFile]);

  /* 自写 changeCount 不触发回环推送 */
  uint8_t pollKind = 0u;
  uint32_t pollFiles = 0u;
  uint64_t pollBytes = 0u;
  NSData *pollData = nil;
  t_check("p2-clip YW-088: poll skips self-written changeCount",
          ![cb pollLocalClipChangeKind:&pollKind
                               outData:&pollData
                          outFileCount:&pollFiles
                         outTotalBytes:&pollBytes]);

  /* 模拟本机复制文本 -> poll 实时检出 TEXT */
  [tmpPb clearContents];
  [tmpPb setString:@"mac-live-text-088" forType:NSPasteboardTypeString];
  t_check("p2-clip YW-088: poll detects live Mac text copy",
          [cb pollLocalClipChangeKind:&pollKind
                               outData:&pollData
                          outFileCount:&pollFiles
                         outTotalBytes:&pollBytes] &&
              pollKind == YW_SHARE_CLIP_TEXT &&
              [[[NSString alloc] initWithData:pollData encoding:NSUTF8StringEncoding]
                  isEqualToString:@"mac-live-text-088"]);

  /* 模拟 Finder 复制文件（同时含 FileURL 与文件名 String）-> poll 优先检出 FILE_PATHS */
  [tmpPb clearContents];
  NSPasteboardItem *finderItem = [[NSPasteboardItem alloc] init];
  [finderItem setString:[NSURL fileURLWithPath:tmpFile].absoluteString
                forType:NSPasteboardTypeFileURL];
  [finderItem setString:@"yw_mac_clip_088_demo.txt" forType:NSPasteboardTypeString];
  [tmpPb writeObjects:@[ finderItem ]];
  t_check("p2-clip YW-088: poll prioritizes FileURL over filename String",
          [cb pollLocalClipChangeKind:&pollKind
                               outData:&pollData
                          outFileCount:&pollFiles
                         outTotalBytes:&pollBytes] &&
              pollKind == YW_SHARE_CLIP_FILE_PATHS && pollFiles == 1u && pollBytes > 0u &&
              [[[NSString alloc] initWithData:pollData encoding:NSUTF8StringEncoding]
                  isEqualToString:tmpFile]);

  /* 带 TransientType 的外部写入绝不触发推送 */
  [tmpPb clearContents];
  NSPasteboardItem *transItem = [[NSPasteboardItem alloc] init];
  [transItem setData:[NSData data] forType:@"org.nspasteboard.TransientType"];
  [transItem setString:@"transient-ignore" forType:NSPasteboardTypeString];
  [tmpPb writeObjects:@[ transItem ]];
  t_check("p2-clip YW-088: poll ignores TransientType pasteboard items",
          ![cb pollLocalClipChangeKind:&pollKind
                               outData:&pollData
                          outFileCount:&pollFiles
                         outTotalBytes:&pollBytes]);

  /* YWMacP2Bridge 监听定时器开关契约：开即激活、关即零定时器 */
  YWMacP2Bridge *monBridge = [[YWMacP2Bridge alloc] init];
  t_check("p2-clip YW-088: monitor starts inactive", !monBridge.clipMonitorActive);
  [monBridge setClipMonitorEnabled:YES
                           handler:^(uint8_t k, uint32_t fc, NSData *d, uint64_t tb) {
                             (void)k;
                             (void)fc;
                             (void)d;
                             (void)tb;
                           }];
  t_check("p2-clip YW-088: monitor activates when enabled", monBridge.clipMonitorActive);
  [monBridge setClipMonitorEnabled:NO handler:nil];
  t_check("p2-clip YW-088: monitor stops immediately when disabled", !monBridge.clipMonitorActive);

  [[NSFileManager defaultManager] removeItemAtPath:tmpFile error:nil];
  [tmpPb releaseGlobally];

  /* 4. 公共 yw_shell_p2 解码器零堆分配核验 */
  uint8_t buf[96];
  dm_tlv_wr_st wr;
  dm_tlv_wr_init(&wr, buf, sizeof(buf));
  (void)dm_tlv_put_u32(&wr, YW_T_SHARE_XFER_ID, 7u);
  (void)dm_tlv_put_u8(&wr, YW_T_SHARE_XFER_IS_SEND, 1u);
  (void)dm_tlv_put_u8(&wr, YW_T_SHARE_XFER_STATE, YW_SHARE_XFER_ACTIVE);
  (void)dm_tlv_put_u64(&wr, YW_T_DONE_BYTES, 512u);
  (void)dm_tlv_put_u64(&wr, YW_T_TOTAL_BYTES, 1024u);
  (void)dm_tlv_put_str(&wr, YW_T_SHARE_XFER_TITLE, "demo.pdf");
  yw_shell_share_xfer_ev_st xev;
  t_check("p2-proto: yw_shell_p2_decode_share_xfer roundtrip",
          yw_shell_p2_decode_share_xfer(buf, dm_tlv_wr_len(&wr), &xev) == DM_PLUG_OK &&
              xev.u32XferId == 7u && xev.u8IsSend == 1u && xev.u64DoneBytes == 512u &&
              strcmp(xev.acTitle, "demo.pdf") == 0);
}

static void test_mic_device_and_floating_voice_button(void)
{
  t_mock_srv_st srv;
  memset(&srv, 0, sizeof(srv));
  srv.iListenFd = -1;
  atomic_init(&srv.iStop, 0);
  (void)snprintf(srv.acSockPath, sizeof(srv.acSockPath), "/tmp/yw_mac_micfloat_%d.sock",
                 (int)getpid());
  (void)unlink(srv.acSockPath);
  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un addr;
  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  memcpy(addr.sun_path, srv.acSockPath, strlen(srv.acSockPath) + 1u);
  int okBind = (fd >= 0 && bind(fd, (const struct sockaddr *)&addr, (socklen_t)sizeof(addr)) == 0 &&
                listen(fd, 4) == 0);
  t_check("mic/float: start mock UDS server", okBind != 0);
  if (!okBind)
  {
    if (fd >= 0)
    {
      close(fd);
    }
    return;
  }
  srv.iListenFd = fd;
  pthread_create(&srv.stTid, NULL, t_mock_srv_main, &srv);

  NSString *ep = [NSString stringWithUTF8String:srv.acSockPath];
  YWMacUdsClient *client = [[YWMacUdsClient alloc] initWithEndpoint:ep
                                                               role:YW_CLIENT_ROLE_TRAY_PANEL];
  YWMacStatusPopover *pop = [[YWMacStatusPopover alloc] initWithClient:client installStatusItem:NO];
  [YWMacVoiceWindow setPersistAnchorForTesting:NO];
  [[YWMacVoiceWindow sharedWindow] resetAnchorForTesting];
  [YiweiInputController setMicAuthStatusOverrideForTesting:@(AVAuthorizationStatusAuthorized)];
  [YiweiInputController setSecureInputOverrideForTesting:@NO];

  __block uint64_t fakeNowMs = 90000u;
  [YiweiInputController setMonoClockOverrideForTesting:^uint64_t {
    return fakeNowMs;
  }];

  YWMacGlobalVoiceCoordinator *coord = [YWMacGlobalVoiceCoordinator sharedCoordinator];
  coord.axEditableOverrideForTesting = @NO;
  [coord startWithClient:client popover:pop];
  [pop refreshFromDaemon];

  /* 1. 麦克风列表拉取、锁定 DJI Mic 与回读一致 */
  t_check("mic: fetchAudioDevices returns 2 mock devices with DJI Mic",
          pop.audioDevices.count == 2 &&
              [pop.audioDevices[0].name isEqualToString:@"Mac mini 麦克风"] &&
              pop.audioDevices[0].isDefault &&
              [pop.audioDevices[1].name isEqualToString:@"DJI Mic"] &&
              !pop.audioDevices[1].isDefault);
  t_check("mic: updateVoiceMicDevice('DJI Mic') persists to daemon",
          [client updateVoiceMicDevice:@"DJI Mic"]);
  YWMacSettingsSnapshot *snap = nil;
  t_check("mic: fetchSettingsAll reflects locked DJI Mic",
          [client fetchSettingsAll:&snap] && snap != nil &&
              [snap.voiceMicDevice isEqualToString:@"DJI Mic"]);
  [pop applyVoiceMicFromMenu:@"DJI Mic"];
  t_check("mic: YWMacVoiceBarView synced with locked DJI Mic",
          [[YWMacVoiceWindow sharedWindow].voiceView.voiceMicDevice isEqualToString:@"DJI Mic"]);

  /* 2.
   * 分体双窗架构验证：独立桌面悬浮控台球（YWMacFloatOrbWindow）与独立底部录音胶囊（YWMacVoiceWindow）
   */
  YWMacVoiceWindow *win = [YWMacVoiceWindow sharedWindow];
  YWMacFloatOrbWindow *orb = [YWMacFloatOrbWindow sharedWindow];
  [YWMacFloatOrbWindow setPersistAnchorForTesting:NO];
  [orb resetForTesting];

  t_check("float-orb: disabled by default and hidden", !orb.enabled && !orb.isVisible);
  t_check("float-orb: updateVoiceFloatBtn(YES) succeeds", [client updateVoiceFloatBtn:YES]);
  [pop applyVoiceFloatBtnFromMenu:YES];
  t_check(
      "float-orb: enabled shows independent 40x40 orb (66x66 canvas) without showing bottom pill",
      orb.enabled && orb.isVisible && !orb.ringOpen && !win.isVisible && orb.panel != win.panel &&
          fabs(orb.orbView.mainOrbDiameter - 40.0) < 0.5 &&
          fabs(orb.panelFrame.size.width - 66.0) < 0.5 &&
          fabs(orb.panelFrame.size.height - 66.0) < 0.5);
  t_check("float-orb: both NonactivatingPanels use becomesKeyOnlyIfNeeded=YES (zero focus steal)",
          orb.panel != nil && win.panel != nil &&
              ((orb.panel.styleMask & NSWindowStyleMaskNonactivatingPanel) != 0u) &&
              orb.panel.becomesKeyOnlyIfNeeded &&
              ((win.panel.styleMask & NSWindowStyleMaskNonactivatingPanel) != 0u) &&
              win.panel.becomesKeyOnlyIfNeeded);

  /* 3. 关闭态第 1 下轻点主球：一步到位展开 46x46 主球 + 52pt 4 技能键 +
   * 立即开始录音并弹出底部录音胶囊（录音期暂停 60s 空闲倒计时） */
  fakeNowMs = 90000u;
  [orb.orbView simulateMainOrbClick];
  NSPoint mc = NSMakePoint(round(NSMidX(orb.orbView.bounds)), round(NSMidY(orb.orbView.bounds)));
  BOOL radiiOk = (orb.orbView.skillCount == 4);
  for (NSInteger si = 0; si < 4; si++)
  {
    NSPoint sc = [orb.orbView centerForSkillIndex:si];
    CGFloat dist = hypot(sc.x - mc.x, sc.y - mc.y);
    if (fabs(dist - 52.0) > 1.5)
    {
      radiiOk = NO;
    }
  }
  NSScreen *mainScr = [NSScreen mainScreen] ?: [NSScreen screens].firstObject;
  BOOL pillBottomOk = YES;
  if (mainScr != nil)
  {
    NSRect vf = mainScr.visibleFrame;
    pillBottomOk = (fabs(NSMidX(win.panelFrame) - NSMidX(vf)) < 2.0 &&
                    fabs(NSMinY(win.panelFrame) - (NSMinY(vf) + 8.0)) < 2.0);
  }
  t_check("float-orb: 1st tap from collapsed expands 46x46 orb, immediately starts recording & "
          "pauses 60s auto-collapse",
          orb.ringOpen && coord.isFramelessActive && win.isVisible &&
              win.currentState == YWMacVoiceStateRec && pillBottomOk && orb.recording &&
              !orb.orbView.hasActiveTimer && fabs(orb.orbView.mainOrbDiameter - 46.0) < 0.5 &&
              fabs(orb.panelFrame.size.width - 164.0) < 0.5 && radiiOk);

  /* 3b. 展开态录音中再点 1 下停止录音（保持展开并恢复 60s 倒计时）；长按主球折叠回 40x40 且 0
   * 活跃定时器 */
  fakeNowMs = 90500u;
  [orb.orbView simulateMainOrbClick];
  [coord resetFramelessState];
  [win hide];
  BOOL stoppedStillExpandedOk =
      (orb.ringOpen && !orb.recording && !coord.isFramelessActive && orb.orbView.hasActiveTimer &&
       orb.orbView.activeTimerMode == YWOrbTimerModeAutoCollapse);
  [orb.orbView simulateMainOrbLongPress];
  t_check("float-orb: tap while recording stops (rearms 60s timer), long-press collapses to 40x40 "
          "with 0 timer",
          stoppedStillExpandedOk && !orb.ringOpen &&
              !orb.orbView.hasActiveTimer && fabs(orb.orbView.mainOrbDiameter - 40.0) < 0.5 &&
              !coord.isFramelessActive);

  /* 4. 折叠态再次轻点主球：一步重新展开并立即开录；YW-050 移除外部点击强收环后录音态保持展开 */
  fakeNowMs = 91000u;
  [orb.orbView simulateMainOrbClick];
  t_check("float-orb: re-tap from collapsed expands & starts recording pill cleanly",
          orb.ringOpen && coord.isFramelessActive && win.isVisible &&
              win.currentState == YWMacVoiceStateRec && orb.recording && orb.isVisible);

  /* 录音中长按主球收起技能环时，绝不打断底部胶囊录音 */
  [orb.orbView simulateMainOrbLongPress];
  t_check("float-orb: long-press collapses ring while keeping recording pill live",
          !orb.ringOpen && fabs(orb.orbView.mainOrbDiameter - 40.0) < 0.5 &&
              coord.isFramelessActive && win.isVisible && orb.recording);

  /* 5. 底部胶囊独立拖动改位与主球拖动改位互不串台 */
  NSRect draggedPill =
      NSMakeRect(420.0, 220.0, win.panelFrame.size.width, win.panelFrame.size.height);
  if (win.voiceView.onDragEnded != nil)
  {
    win.voiceView.onDragEnded(draggedPill);
  }
  [coord resetFramelessState];
  [win hide];
  t_check("float-orb: stop/hide closes bottom pill cleanly while orb stays idle & unhighlighted",
          !win.isVisible && !orb.recording && orb.isVisible);

  NSPoint orbBeforeDrag = orb.orbCenterScreen;
  if (orb.orbView.onDragDelta != nil)
  {
    orb.orbView.onDragDelta(-40.0, 30.0);
  }
  t_check("float-orb: orb drag updates orbCenterScreen independently",
          hypot(orb.orbCenterScreen.x - orbBeforeDrag.x, orb.orbCenterScreen.y - orbBeforeDrag.y) >
              10.0);

  /* 5b. 固定扇形方位（0 连续旋转晃动）+ 仅贴左/上边 <95pt 离散翻转 */
  if (mainScr != nil)
  {
    NSRect vf = mainScr.visibleFrame;
    const CGFloat kUpperLeft = -3.0 * (CGFloat)M_PI / 4.0;
    const CGFloat kUpperRight = -(CGFloat)M_PI / 4.0;
    const CGFloat kLowerLeft = 3.0 * (CGFloat)M_PI / 4.0;
    const CGFloat kLowerRight = (CGFloat)M_PI / 4.0;

    [orb setRingOpen:YES];
    /* 移至屏幕中部与中偏右两个常规位置：角度必须纹丝不动严格保持 -3π/4 */
    NSPoint cur = orb.orbCenterScreen;
    orb.orbView.onDragDelta((NSMidX(vf) - cur.x), (NSMidY(vf) - cur.y));
    orb.orbView.onDragEnded();
    CGFloat angCenter = orb.orbView.fanBaseAngleRad;
    orb.orbView.onDragDelta(120.0, -60.0);
    orb.orbView.onDragEnded();
    CGFloat angRight = orb.orbView.fanBaseAngleRad;
    [orb setRecording:YES];
    [orb setRecording:NO];
    CGFloat angAfterRec = orb.orbView.fanBaseAngleRad;
    BOOL interiorFixedOk =
        (fabs(angCenter - kUpperLeft) < 0.001 && fabs(angRight - kUpperLeft) < 0.001 &&
         fabs(angAfterRec - kUpperLeft) < 0.001);

    /* 贴左边 (<95pt) 离散翻右上 (-π/4) */
    cur = orb.orbCenterScreen;
    orb.orbView.onDragDelta((NSMinX(vf) + 40.0 - cur.x), (NSMidY(vf) - cur.y));
    orb.orbView.onDragEnded();
    BOOL flipLeftOk = (fabs(orb.orbView.fanBaseAngleRad - kUpperRight) < 0.001);

    /* 贴上边 (<95pt) 离散翻左下 (+3π/4) */
    cur = orb.orbCenterScreen;
    orb.orbView.onDragDelta((NSMidX(vf) - cur.x), (NSMaxY(vf) - 40.0 - cur.y));
    orb.orbView.onDragEnded();
    BOOL flipTopOk = (fabs(orb.orbView.fanBaseAngleRad - kLowerLeft) < 0.001);

    /* 左上角双贴边 (<95pt) 离散翻右下 (+π/4) */
    cur = orb.orbCenterScreen;
    orb.orbView.onDragDelta((NSMinX(vf) + 40.0 - cur.x), (NSMaxY(vf) - 40.0 - cur.y));
    orb.orbView.onDragEnded();
    BOOL flipCornerOk = (fabs(orb.orbView.fanBaseAngleRad - kLowerRight) < 0.001);

    /* 移回常规右下区域恢复固定左上 */
    cur = orb.orbCenterScreen;
    orb.orbView.onDragDelta((NSMaxX(vf) - 60.0 - cur.x), (NSMinY(vf) + 60.0 - cur.y));
    orb.orbView.onDragEnded();
    BOOL backNormalOk = (fabs(orb.orbView.fanBaseAngleRad - kUpperLeft) < 0.001);

    t_check("float-orb: fixed -3pi/4 muscle memory in normal area & discrete flip only within 95pt "
            "of left/top",
            interiorFixedOk && flipLeftOk && flipTopOk && flipCornerOk && backNormalOk);
  }

  /* 5c. NSRunLoopCommonModes 实测：NSEventTrackingRunLoopMode 下按住主球 >=0.38s
   * 定时器正常触发折叠且松手不误开录 */
  [orb setRingOpen:YES];
  NSPoint winMid = NSMakePoint(NSMidX(orb.orbView.bounds), NSMidY(orb.orbView.bounds));
  NSEvent *downEv = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
                                       location:winMid
                                  modifierFlags:0
                                      timestamp:0
                                   windowNumber:orb.panel.windowNumber
                                        context:nil
                                    eventNumber:1
                                     clickCount:1
                                       pressure:1.0];
  NSEvent *upEv = [NSEvent mouseEventWithType:NSEventTypeLeftMouseUp
                                     location:winMid
                                modifierFlags:0
                                    timestamp:0
                                 windowNumber:orb.panel.windowNumber
                                      context:nil
                                  eventNumber:2
                                   clickCount:1
                                     pressure:0.0];
  [orb.orbView mouseDown:downEv];
  NSDate *lpDeadline = [NSDate dateWithTimeIntervalSinceNow:0.50];
  while (orb.ringOpen && [lpDeadline timeIntervalSinceNow] > 0.0)
  {
    [[NSRunLoop mainRunLoop] runMode:NSEventTrackingRunLoopMode
                          beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
  }
  BOOL firedInTrackingMode = !orb.ringOpen;
  [orb.orbView mouseUp:upEv];
  t_check("float-orb: long-press timer fires in NSEventTrackingRunLoopMode & mouseUp does NOT "
          "start recording",
          firedInTrackingMode && !orb.ringOpen && !coord.isFramelessActive && !win.isVisible);

  /* 5d. YW-050 回归单测：移除外部点击强收监听后，展开态仅由 60s 自动/长按/右键收起，无外部点击监听 */
  [orb setRingOpen:YES];
  BOOL expandedArmsAutoCollapse =
      (orb.ringOpen && orb.orbView.hasActiveTimer &&
       orb.orbView.activeTimerMode == YWOrbTimerModeAutoCollapse &&
       ![orb respondsToSelector:NSSelectorFromString(@"handleOutsideClickAtScreenPoint:")]);
  [orb setRingOpen:NO];
  t_check("YW-050: ring collapse relies solely on 60s auto/long-press/right-click (no outside-click "
          "monitor)",
          expandedArmsAutoCollapse && !orb.ringOpen && !orb.orbView.hasActiveTimer);

  /* 5e. Bug2 回归单测：收起态误按住主球 >=0.35s 松手绝不误当短点展开或录音 */
  NSPoint collapsedMid = NSMakePoint(NSMidX(orb.orbView.bounds), NSMidY(orb.orbView.bounds));
  NSEvent *colDown = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
                                        location:collapsedMid
                                   modifierFlags:0
                                       timestamp:0
                                    windowNumber:orb.panel.windowNumber
                                         context:nil
                                     eventNumber:11
                                      clickCount:1
                                        pressure:1.0];
  NSEvent *colUp = [NSEvent mouseEventWithType:NSEventTypeLeftMouseUp
                                      location:collapsedMid
                                 modifierFlags:0
                                     timestamp:0
                                  windowNumber:orb.panel.windowNumber
                                       context:nil
                                   eventNumber:12
                                    clickCount:1
                                      pressure:0.0];
  [orb.orbView mouseDown:colDown];
  NSDate *colDeadline = [NSDate dateWithTimeIntervalSinceNow:0.38];
  while ([colDeadline timeIntervalSinceNow] > 0.0)
  {
    [[NSRunLoop mainRunLoop] runMode:NSEventTrackingRunLoopMode
                          beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
  }
  [orb.orbView mouseUp:colUp];
  t_check("float-orb: long-pressing collapsed orb >=0.35s does NOT accidentally expand on mouseUp",
          !orb.ringOpen && !coord.isFramelessActive && !win.isVisible);

  /* 5f. iPad 触控长按 / Mac 右键在展开态触发 rightMouseDown: 立刻折叠缩回 40x40
   * 单球且绝不弹设置菜单 */
  [orb setRingOpen:YES];
  NSPoint expMid = NSMakePoint(NSMidX(orb.orbView.bounds), NSMidY(orb.orbView.bounds));
  NSEvent *rDown = [NSEvent mouseEventWithType:NSEventTypeRightMouseDown
                                      location:expMid
                                 modifierFlags:0
                                     timestamp:0
                                  windowNumber:orb.panel.windowNumber
                                       context:nil
                                   eventNumber:13
                                    clickCount:1
                                      pressure:1.0];
  [orb.orbView rightMouseDown:rDown];
  t_check("float-orb: rightMouseDown (incl. iPad long-press) while ringOpen immediately collapses "
          "without menu",
          !orb.ringOpen && !orb.orbView.isMenuShowing && !coord.isFramelessActive);

  /* 5g. 单定时器槽位 + 60s 展开态无操作自动收起 + 录音暂停 + 点击技能键重置 + 折叠态 0 活跃定时器
   */
  BOOL defaultIdle60Ok = (fabs(orb.orbView.autoCollapseIntervalSec - 60.0) < 0.001);
  BOOL collapsedZeroTimerOk =
      (!orb.orbView.hasActiveTimer && orb.orbView.activeTimerMode == YWOrbTimerModeNone);
  orb.orbView.autoCollapseIntervalSec = 0.16;
  [orb setRingOpen:YES];
  BOOL expandedArmedOk =
      (orb.orbView.hasActiveTimer && orb.orbView.activeTimerMode == YWOrbTimerModeAutoCollapse);
  /* 录音中必须暂停自动收起，等待超过阈值绝不收起 */
  [orb setRecording:YES];
  BOOL recPausedTimerOk = (!orb.orbView.hasActiveTimer);
  NSDate *recWait = [NSDate dateWithTimeIntervalSinceNow:0.22];
  while ([recWait timeIntervalSinceNow] > 0.0)
  {
    [[NSRunLoop mainRunLoop] runMode:NSDefaultRunLoopMode
                          beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
  }
  BOOL recStillOpenOk = orb.ringOpen;
  /* 录音结束恢复 60s 计时；中途点一次技能键重置计时，超时后自动收起并彻底清零定时器 */
  [orb setRecording:NO];
  BOOL postRecRearmedOk =
      (orb.orbView.hasActiveTimer && orb.orbView.activeTimerMode == YWOrbTimerModeAutoCollapse);
  NSDate *midWait = [NSDate dateWithTimeIntervalSinceNow:0.09];
  while ([midWait timeIntervalSinceNow] > 0.0)
  {
    [[NSRunLoop mainRunLoop] runMode:NSDefaultRunLoopMode
                          beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
  }
  [orb.orbView refreshAutoCollapseTimer]; /* 模拟点击技能键/拖动完成重置计时 */
  NSDate *afterResetWait = [NSDate dateWithTimeIntervalSinceNow:0.09];
  while ([afterResetWait timeIntervalSinceNow] > 0.0)
  {
    [[NSRunLoop mainRunLoop] runMode:NSDefaultRunLoopMode
                          beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
  }
  BOOL resetKeptOpenOk = orb.ringOpen;
  NSDate *expireWait = [NSDate dateWithTimeIntervalSinceNow:0.22];
  while (orb.ringOpen && [expireWait timeIntervalSinceNow] > 0.0)
  {
    [[NSRunLoop mainRunLoop] runMode:NSDefaultRunLoopMode
                          beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
  }
  BOOL autoCollapsedZeroTimerOk = (!orb.ringOpen && !orb.orbView.hasActiveTimer &&
                                   orb.orbView.activeTimerMode == YWOrbTimerModeNone);
  orb.orbView.autoCollapseIntervalSec = 60.0;
  t_check("float-orb: single dispatch_source timer handles 60s auto-collapse, pauses in rec, "
          "resets on action, 0 timer when collapsed",
          defaultIdle60Ok && collapsedZeroTimerOk && expandedArmedOk && recPausedTimerOk &&
              recStillOpenOk && postRecRearmedOk && resetKeptOpenOk && autoCollapsedZeroTimerOk);

  /* 5h (Bug2 / YW-065 / YW-087 回归): 长按非主球技能键绝不收起；
   * - 右键/Afar-iPad 触控 <120ms 瞬时脉冲 ⌫ -> 触发 1 次 ⌥⌫ 删词且绝不先删字、绝不收起；
   * - 右键持续按住 >250ms ⌫ -> 120ms 后转 65ms 纯 Backspace(kVK_Delete, flags=0) 连续逐字删且松手即停；
   * - 左键长按 >=320ms ⌫ -> 首下删 1 字 + 320ms 后 65ms 纯 Backspace 连删。 */
  __block int bug2CharDelCnt = 0;
  __block int bug2WordDelCnt = 0;
  __block NSMutableArray<NSNumber *> *longPressedSkills = [NSMutableArray array];
  coord.axTrustedOverrideForTesting = @YES;
  coord.orbKeyEventHandlerForTesting = ^(uint16_t vk, uint64_t flags) {
    if (vk == kVK_Delete && flags == 0u)
    {
      bug2CharDelCnt++;
    }
    else if (vk == kVK_Delete && flags == kCGEventFlagMaskAlternate)
    {
      bug2WordDelCnt++;
    }
  };
  orb.orbView.onSkillLongPress = ^(YWMacFloatSkill sk) {
    [longPressedSkills addObject:@(sk)];
  };
  [orb setRingOpen:YES];

  /* 对 ↩(1) / 🎙⇄(2) / ↵(3) 分别发 rightMouseDown（模拟 iPad
   * 长按非主球键）：绝不收起，走预留长按入口 */
  BOOL nonMainNeverCollapse = YES;
  for (NSInteger sk = 1; sk < orb.orbView.skillCount; sk++)
  {
    NSPoint localFlipped = [orb.orbView centerForSkillIndex:sk];
    NSPoint winPt = NSMakePoint(localFlipped.x, orb.orbView.bounds.size.height - localFlipped.y);
    NSEvent *skRDown = [NSEvent mouseEventWithType:NSEventTypeRightMouseDown
                                          location:winPt
                                     modifierFlags:0
                                         timestamp:0
                                      windowNumber:orb.panel.windowNumber
                                           context:nil
                                       eventNumber:30 + sk
                                        clickCount:1
                                          pressure:1.0];
    [orb.orbView rightMouseDown:skRDown];
    if (!orb.ringOpen)
    {
      nonMainNeverCollapse = NO;
    }
  }
  BOOL nonMainCallbackOk =
      (longPressedSkills.count == 3u && orb.orbView.activeTimerMode == YWOrbTimerModeAutoCollapse);

  NSPoint delFlipped = [orb.orbView centerForSkillIndex:YWMacFloatSkillDelete];
  NSPoint delWinPt = NSMakePoint(delFlipped.x, orb.orbView.bounds.size.height - delFlipped.y);
  NSEvent *delRDown = [NSEvent mouseEventWithType:NSEventTypeRightMouseDown
                                         location:delWinPt
                                    modifierFlags:0
                                        timestamp:0
                                     windowNumber:orb.panel.windowNumber
                                          context:nil
                                      eventNumber:40
                                       clickCount:1
                                         pressure:1.0];
  NSEvent *delRUp = [NSEvent mouseEventWithType:NSEventTypeRightMouseUp
                                       location:delWinPt
                                  modifierFlags:0
                                      timestamp:0
                                   windowNumber:orb.panel.windowNumber
                                        context:nil
                                    eventNumber:41
                                     clickCount:1
                                       pressure:0.0];

  /* (a) YW-087: Afar/iPad 42ms 瞬时右键脉冲 (<120ms)：按下不立即删字，松手立刻触发 1 次 ⌥⌫ 删词，
   * 绝不收起悬浮球，且松手后再等 140ms 绝无残留连删 */
  bug2CharDelCnt = 0;
  bug2WordDelCnt = 0;
  [orb.orbView rightMouseDown:delRDown];
  BOOL rightPulseSilentOnDown =
      (bug2CharDelCnt == 0 && bug2WordDelCnt == 0 &&
       orb.orbView.activeTimerMode == YWOrbTimerModeDeleteHold);
  NSDate *pulseWait = [NSDate dateWithTimeIntervalSinceNow:0.042];
  while ([pulseWait timeIntervalSinceNow] > 0.0)
  {
    [[NSRunLoop mainRunLoop] runMode:NSDefaultRunLoopMode
                          beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
  }
  [orb.orbView rightMouseUp:delRUp];
  BOOL rightPulseWordImmediateOk =
      (orb.ringOpen && bug2WordDelCnt == 1 && bug2CharDelCnt == 0 &&
       orb.orbView.activeTimerMode == YWOrbTimerModeAutoCollapse);
  NSDate *pulseQuietWait = [NSDate dateWithTimeIntervalSinceNow:0.14];
  while ([pulseQuietWait timeIntervalSinceNow] > 0.0)
  {
    [[NSRunLoop mainRunLoop] runMode:NSDefaultRunLoopMode
                          beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
  }
  BOOL rightPulseWordDelOk =
      (rightPulseSilentOnDown && rightPulseWordImmediateOk && bug2WordDelCnt == 1 &&
       bug2CharDelCnt == 0 && orb.ringOpen);

  /* (b) YW-087: 持续按住右键 >250ms（0.28s）：120ms 后触发纯 kVK_Delete(flags=0) 65ms 连续逐字删，
   * 绝不发 ⌥⌫，松手即停（松手后再等 120ms 计数不变） */
  bug2CharDelCnt = 0;
  bug2WordDelCnt = 0;
  [orb.orbView rightMouseDown:delRDown];
  NSDate *rDelWait = [NSDate dateWithTimeIntervalSinceNow:0.28];
  while ([rDelWait timeIntervalSinceNow] > 0.0)
  {
    [[NSRunLoop mainRunLoop] runMode:NSDefaultRunLoopMode
                          beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
  }
  [orb.orbView rightMouseUp:delRUp];
  int rightHoldCountAtUp = bug2CharDelCnt;
  NSDate *rDelStopWait = [NSDate dateWithTimeIntervalSinceNow:0.12];
  while ([rDelStopWait timeIntervalSinceNow] > 0.0)
  {
    [[NSRunLoop mainRunLoop] runMode:NSDefaultRunLoopMode
                          beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
  }
  BOOL rightHoldCharDelOk =
      (orb.ringOpen && rightHoldCountAtUp >= 2 && bug2CharDelCnt == rightHoldCountAtUp &&
       bug2WordDelCnt == 0 && orb.orbView.activeTimerMode == YWOrbTimerModeAutoCollapse);

  /* (c) 左键按住 ⌫(0) >=0.40s：首下删1字(flags=0)，超过 0.32s 转纯 kVK_Delete 65ms 连删，绝不发 ⌥⌫，
   * 松手停连删恢复 AutoCollapse */
  bug2CharDelCnt = 0;
  bug2WordDelCnt = 0;
  NSEvent *delLDown = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
                                         location:delWinPt
                                    modifierFlags:0
                                        timestamp:0
                                     windowNumber:orb.panel.windowNumber
                                          context:nil
                                      eventNumber:42
                                       clickCount:1
                                         pressure:1.0];
  NSEvent *delLUp = [NSEvent mouseEventWithType:NSEventTypeLeftMouseUp
                                       location:delWinPt
                                  modifierFlags:0
                                      timestamp:0
                                   windowNumber:orb.panel.windowNumber
                                        context:nil
                                    eventNumber:43
                                     clickCount:1
                                       pressure:0.0];
  [orb.orbView mouseDown:delLDown];
  NSDate *lDelWait = [NSDate dateWithTimeIntervalSinceNow:0.42];
  while ([lDelWait timeIntervalSinceNow] > 0.0)
  {
    [[NSRunLoop mainRunLoop] runMode:NSEventTrackingRunLoopMode
                          beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
  }
  [orb.orbView mouseUp:delLUp];
  BOOL leftHoldCharDelOk = (orb.ringOpen && bug2CharDelCnt >= 2 && bug2WordDelCnt == 0 &&
                            orb.orbView.activeTimerMode == YWOrbTimerModeAutoCollapse);
  orb.orbView.onSkillLongPress = nil;
  coord.orbKeyEventHandlerForTesting = nil;
  coord.axTrustedOverrideForTesting = nil;
  [orb setRingOpen:NO];
  t_check("float-orb (YW-065/YW-087): non-main long-press never collapses; 42ms right pulse sends "
          "1x Option+Delete; >250ms right hold & left hold send pure kVK_Delete repeat and stop on "
          "release",
          nonMainNeverCollapse && nonMainCallbackOk && rightPulseWordDelOk && rightHoldCharDelOk &&
              leftHoldCharDelOk && !orb.orbView.hasActiveTimer);

  /* 6. 4 个技能键满血验收（#472）：AX 授权下 ⌫/↵/↩ 直发系统原生键（↩ 直接发 ⌘Z
   * 撤销，不再依赖整理槽） */
  __block uint16_t lastSynthVk = 0u;
  __block uint64_t lastSynthFlags = 0u;
  __block int synthCount = 0;
  __block int synthDelCount = 0;
  __block int synthCmdZCount = 0;
  coord.axTrustedOverrideForTesting = @YES;
  coord.orbKeyEventHandlerForTesting = ^(uint16_t vk, uint64_t flags) {
    lastSynthVk = vk;
    lastSynthFlags = flags;
    synthCount++;
    if (vk == kVK_Delete && flags == 0u)
    {
      synthDelCount++;
    }
    if (vk == kVK_ANSI_Z && flags == (uint64_t)kCGEventFlagMaskCommand)
    {
      synthCmdZCount++;
    }
  };
  [orb setRingOpen:YES];

  /* 6a. 悬浮球 ↩ 直接发系统原生 ⌘Z（撤销），即使无整理记录也直接生效、不弹「无可撤回的整理」 */
  [orb.orbView simulateSkillClick:YWMacFloatSkillUndo];
  t_check("float-orb (#472): Undo tooltip is '撤销 (⌘Z)' and sends native Cmd+Z regardless of "
          "polish slot",
          synthCmdZCount == 1 && lastSynthVk == kVK_ANSI_Z &&
              lastSynthFlags == (uint64_t)kCGEventFlagMaskCommand && !win.isVisible);

  /* 6b. 聚焦 IMKit 框 + AX 已授权：点 ⌫ 优先直发系统原生 kVK_Delete，点 ↵ 发真 kVK_Return，点 ↩
   * 发真 ⌘Z */
  yw_mac_hotkey_st p0Hk = yw_mac_hotkey_default();
  p0Hk.u8Kind = YWMacHotkeyKindFKey;
  p0Hk.u16Keycode = YW_MAC_KEY_F18;
  p0Hk.u32ModMask = 0u;
  (void)[client updateVoiceHotkey:p0Hk outStatus:NULL];
  YWTestMockIMKClient *orbClient = [[YWTestMockIMKClient alloc] init];
  [orbClient.buffer setString:@"前缀"];
  orbClient.selectedRangeValue = NSMakeRange(2u, 0u);
  [YiweiInputController setSharedImeClientForTesting:client];
  YiweiInputController *orbCtrl = [[YiweiInputController alloc] initWithServer:nil
                                                                      delegate:nil
                                                                        client:nil];
  [orbCtrl activateServer:orbClient];

  [orb.orbView simulateSkillClick:YWMacFloatSkillDelete];
  BOOL delNativeFirstOk = (synthDelCount == 1 && lastSynthVk == kVK_Delete && lastSynthFlags == 0u);
  [orb.orbView simulateSkillClick:YWMacFloatSkillEnter];
  BOOL enterNativeFirstOk = (lastSynthVk == kVK_Return && lastSynthFlags == 0u);
  [orb.orbView simulateSkillClick:YWMacFloatSkillUndo];
  BOOL undoNativeCmdZOk = (synthCmdZCount == 2 && lastSynthVk == kVK_ANSI_Z &&
                           lastSynthFlags == (uint64_t)kCGEventFlagMaskCommand && synthCount == 4);
  t_check("float-orb: when AX trusted, Delete/Return/Undo(Cmd+Z) prioritize native CGEvent even "
          "with IMKit focused",
          delNativeFirstOk && enterNativeFirstOk && undoNativeCmdZOk);

  /* 6c. 未授 AX 权限：点 ↩ 自动引导辅助功能入表（30s 节流）并提示；点 ⌫ 仍降级 IMKit 原地删 1 字 */
  __block int axPromptCount = 0;
  coord.axPromptHandlerForTesting = ^{
    axPromptCount++;
  };
  coord.axTrustedOverrideForTesting = @NO;
  coord.orbKeyEventHandlerForTesting = nil;
  coord.pasteInjectHandlerForTesting = nil;
  [orbClient.buffer setString:@"前缀测试"];
  orbClient.selectedRangeValue = NSMakeRange(4u, 0u);
  [win hide];
  fakeNowMs = 115000u;
  [orb.orbView simulateSkillClick:YWMacFloatSkillUndo];
  BOOL undoNoAxPromptOk =
      (axPromptCount == 1 && win.isVisible &&
       [win.voiceView.pillToastText isEqualToString:@"需在「辅助功能」勾选 Yiwei"]);
  [win hide];
  [orb.orbView simulateSkillClick:YWMacFloatSkillDelete];
  BOOL imkDelFallbackOk = ([orbClient.buffer isEqualToString:@"前缀测"] && axPromptCount == 1);
  t_check(
      "float-orb: without AX, Undo prompts AX auto-register & Delete falls back to IMKit delete",
      undoNoAxPromptOk && imkDelFallbackOk);

  /* 6d. 30s 节流期过后未授 AX 权限再次点 ⌫/↩：重新引导入表但底部药丸防刷屏 */
  orbClient.selectedRangeValue = NSMakeRange(NSNotFound, 0u);
  [win hide];
  fakeNowMs = 147000u; /* +32s 超过 30s 节流期 */
  [orb.orbView simulateSkillClick:YWMacFloatSkillDelete];
  BOOL axHintNotSpammed = (!win.isVisible);
  BOOL axPromptReTriggered = (axPromptCount == 2);
  t_check(
      "float-orb: without AX after 30s throttle, re-triggers AX prompt without spamming pill toast",
      axHintNotSpammed && axPromptReTriggered);
  coord.axPromptHandlerForTesting = nil;
  coord.axTrustedOverrideForTesting = nil;

  /* 7. P0 回归单测：停录进入识别中 -> 用户按 Return 或 commitComposition: 发走原文 -> 迟到
   * Idle 绝不二次吐字 */
  atomic_store(&srv.iPushFinalOnStop, 0);
  fakeNowMs = 120000u;
  [orbClient.buffer setString:@""];
  orbClient.selectedRangeValue = NSMakeRange(0u, 0u);
  orbClient.insertCount = 0;
  [orbCtrl handleGlobalVoiceHotkeyPressed];
  fakeNowMs = 120120u;
  [orbCtrl handleGlobalVoiceHotkeyReleased];
  YWMacVoiceEvent *p0Part1 = [[YWMacVoiceEvent alloc] init];
  p0Part1.utterId = 302u;
  p0Part1.state = YWMacVoiceStateRec;
  p0Part1.rawText = @"帮我查一下今天天气";
  [orbCtrl udsClient:client didReceiveVoiceEvent:p0Part1];
  /* 停录进入 _voiceStopping（模拟后台 ASR 收尾处理中） */
  fakeNowMs = 121000u;
  [orbCtrl handleGlobalVoiceHotkeyPressed];
  fakeNowMs = 121080u;
  [orbCtrl handleGlobalVoiceHotkeyReleased];
  t_check("p0-late-asr (Enter, #490): entered _voiceStopping with bubble preview active",
          orbCtrl.isVoiceStopping && !orbCtrl.hasPreedit &&
              [win.voiceView.previewText isEqualToString:@"帮我查一下今天天气"]);
  /* 用户不等收尾直接按 Enter 发送 */
  int cancelsBeforeP0Enter = atomic_load(&srv.iVoiceCancelCount);
  BOOL p0RetSwallowed =
      [orbCtrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_Return, 0, @"\r", NO)
                    client:orbClient];
  NSInteger insAfterP0Enter = orbClient.insertCount;
  /* 模拟宿主发走后输入框已清空 */
  [orbClient.buffer setString:@""];
  orbClient.selectedRangeValue = NSMakeRange(0u, 0u);
  /* 迟到的 ASR 终态回包抵达 */
  YWMacVoiceEvent *p0Late1 = [[YWMacVoiceEvent alloc] init];
  p0Late1.utterId = 302u;
  p0Late1.state = YWMacVoiceStateIdle;
  p0Late1.rawText = @"帮我查一下今天天气";
  p0Late1.finalText = @"帮我查一下今天的天气。";
  [orbCtrl udsClient:client didReceiveVoiceEvent:p0Late1];
  t_check("p0-late-asr (Enter): late Idle dropped with ZERO duplicate insertText",
          !p0RetSwallowed && !orbCtrl.isVoiceStopping && !orbCtrl.isVoiceActive && !win.isVisible &&
              atomic_load(&srv.iVoiceCancelCount) == cancelsBeforeP0Enter + 1 &&
              orbClient.insertCount == insAfterP0Enter && orbClient.buffer.length == 0);

  /* 同场景路径 B：Electron 触发 commitComposition: 发走原文后，迟到 Idle 同样绝不二次插字 */
  fakeNowMs = 125000u;
  orbClient.insertCount = 0;
  [orbCtrl handleGlobalVoiceHotkeyPressed];
  fakeNowMs = 125100u;
  [orbCtrl handleGlobalVoiceHotkeyReleased];
  YWMacVoiceEvent *p0Part2 = [[YWMacVoiceEvent alloc] init];
  p0Part2.utterId = 303u;
  p0Part2.state = YWMacVoiceStateRec;
  p0Part2.rawText = @"这个方案可以";
  [orbCtrl udsClient:client didReceiveVoiceEvent:p0Part2];
  fakeNowMs = 126000u;
  [orbCtrl handleGlobalVoiceHotkeyPressed];
  fakeNowMs = 126080u;
  [orbCtrl handleGlobalVoiceHotkeyReleased];
  t_check("p0-late-asr (commitComposition, #490): entered _voiceStopping with bubble preview "
          "active",
          orbCtrl.isVoiceStopping && !orbCtrl.hasPreedit &&
              [win.voiceView.previewText isEqualToString:@"这个方案可以"]);
  int cancelsBeforeP0Commit = atomic_load(&srv.iVoiceCancelCount);
  [orbCtrl commitComposition:orbClient];
  NSInteger insAfterP0Commit = orbClient.insertCount;
  [orbClient.buffer setString:@""];
  orbClient.selectedRangeValue = NSMakeRange(0u, 0u);
  YWMacVoiceEvent *p0Late2 = [[YWMacVoiceEvent alloc] init];
  p0Late2.utterId = 303u;
  p0Late2.state = YWMacVoiceStateIdle;
  p0Late2.rawText = @"这个方案可以";
  p0Late2.finalText = @"这个方案可以。";
  [orbCtrl udsClient:client didReceiveVoiceEvent:p0Late2];
  t_check("p0-late-asr (commitComposition): late Idle dropped with ZERO duplicate insertText",
          !orbCtrl.isVoiceStopping && !orbCtrl.isVoiceActive && !win.isVisible &&
              atomic_load(&srv.iVoiceCancelCount) == cancelsBeforeP0Commit + 1 &&
              orbClient.insertCount == insAfterP0Commit && orbClient.buffer.length == 0);

  /* 7c. Electron 假聚焦兜底单测：selectedRange=NSNotFound + caret=NSZeroRect ->
   * 录音期自动开上方气泡，终态写剪贴板并弹「已复制 · ⌘V 粘贴」 */
  __block NSString *fakeFocusCopied = nil;
  coord.onCopyForTesting = ^(NSString *copiedText) {
    fakeFocusCopied = [copiedText copy];
  };
  orbClient.selectedRangeValue = NSMakeRange(NSNotFound, 0u);
  orbClient.emptyCaretForTesting = YES;
  orbClient.insertCount = 0;
  [orbClient.buffer setString:@""];
  fakeNowMs = 130000u;
  [orbCtrl handleGlobalVoiceHotkeyPressed];
  fakeNowMs = 130100u;
  [orbCtrl handleGlobalVoiceHotkeyReleased];
  YWMacVoiceEvent *ffPart = [[YWMacVoiceEvent alloc] init];
  ffPart.utterId = 305u;
  ffPart.state = YWMacVoiceStateRec;
  ffPart.rawText = @"空白区说的一句话";
  [orbCtrl udsClient:client didReceiveVoiceEvent:ffPart];
  BOOL ffBubbleOn = (win.isVisible && win.voiceView.showLivePreviewInRec &&
                     [win.voiceView.previewText isEqualToString:@"空白区说的一句话"] &&
                     orbClient.insertCount == 0);
  /* 7d. 假聚焦分段事件（同时含 rawText 与 finalText）：上方气泡不重复拼接 rawText */
  YWMacVoiceEvent *ffSeg = [[YWMacVoiceEvent alloc] init];
  ffSeg.utterId = 305u;
  ffSeg.state = YWMacVoiceStateRec;
  ffSeg.rawText = @"空白区说的一句话";
  ffSeg.finalText = @"空白区说的一句话。";
  [orbCtrl udsClient:client didReceiveVoiceEvent:ffSeg];
  BOOL ffSegNoDup = [win.voiceView.previewText isEqualToString:@"空白区说的一句话。"];
  YWMacVoiceEvent *ffDone = [[YWMacVoiceEvent alloc] init];
  ffDone.utterId = 305u;
  ffDone.state = YWMacVoiceStateIdle;
  ffDone.rawText = @"第二段";
  ffDone.finalText = @"第二段。";
  [orbCtrl udsClient:client didReceiveVoiceEvent:ffDone];
  t_check("electron fake-focus: shows live preview bubble & copies final text with 2.5s copyable card",
          ffBubbleOn && ffSegNoDup && orbClient.insertCount == 0 &&
              [fakeFocusCopied isEqualToString:@"空白区说的一句话。第二段。"] && win.isVisible &&
              win.isCopyableMode && win.voiceView.copiedFeedback &&
              fabs(win.pendingAutoHideDurationSec - 2.5) < 0.01);

  /* 7e (场景 A - 说话中点非编辑/留白窗体):
   *     控制器 A 开录 -> deactivateServer -> 绝不 voiceStop/voiceCancel、胶囊仍可见、悬浮球仍录音
   * -> 后续分段由 coord 接管实时落剪贴板 -> 手动停录完整复制且 0 重复 */
  NSPasteboard *ffTestPb = [NSPasteboard pasteboardWithUniqueName];
  coord.pasteboardForTesting = ffTestPb;
  fakeFocusCopied = nil;
  [win hide];
  fakeNowMs = 132000u;
  [orbCtrl handleGlobalVoiceHotkeyPressed];
  fakeNowMs = 132100u;
  [orbCtrl handleGlobalVoiceHotkeyReleased];
  uint64_t liveUidA = atomic_load(&srv.u64NextUtterId);
  YWMacVoiceEvent *ffDeactSeg = [[YWMacVoiceEvent alloc] init];
  ffDeactSeg.utterId = liveUidA;
  ffDeactSeg.state = YWMacVoiceStateRec;
  ffDeactSeg.finalText = @"第一段三十秒的话。";
  [orbCtrl udsClient:client didReceiveVoiceEvent:ffDeactSeg];
  NSString *pbAfterSeg = [ffTestPb stringForType:NSPasteboardTypeString];
  YWMacVoiceEvent *ffDeactPrev = [[YWMacVoiceEvent alloc] init];
  ffDeactPrev.utterId = liveUidA;
  ffDeactPrev.state = YWMacVoiceStateRec;
  ffDeactPrev.rawText = @"正在说的尾巴";
  [orbCtrl udsClient:client didReceiveVoiceEvent:ffDeactPrev];

  int stopBeforeA = atomic_load(&srv.iVoiceStopCount);
  int cancelBeforeA = atomic_load(&srv.iVoiceCancelCount);
  /* 用户点其他非编辑窗体 -> deactivateServer 触发，绝不中断录音、绝不关胶囊 */
  [orbCtrl deactivateServer:orbClient];
  BOOL stillRecordingUnfocused =
      (atomic_load(&srv.iVoiceStopCount) == stopBeforeA &&
       atomic_load(&srv.iVoiceCancelCount) == cancelBeforeA && win.isVisible &&
       win.currentState == YWMacVoiceStateRec && orb.recording && coord.isFramelessActive &&
       coord.framelessUtterId == liveUidA && !orbCtrl.isVoiceActive &&
       [pbAfterSeg isEqualToString:@"第一段三十秒的话。"]);

  /* 失焦续录期间新分段到达 -> coord 接管追加并实时落剪贴板 */
  YWMacVoiceEvent *coordSeg2 = [[YWMacVoiceEvent alloc] init];
  coordSeg2.utterId = liveUidA;
  coordSeg2.state = YWMacVoiceStateRec;
  coordSeg2.finalText = @"第二段继续说。";
  [orbCtrl udsClient:client didReceiveVoiceEvent:coordSeg2];
  [coord udsClient:client didReceiveVoiceEvent:coordSeg2];
  NSString *pbAfterSeg2 = [ffTestPb stringForType:NSPasteboardTypeString];

  /* 用户手动停录 -> coord 触发 voiceStop 并完整复制终态（0 重复） */
  fakeNowMs = 133000u;
  [coord handleGlobalHotkeyTriggered];
  YWMacVoiceEvent *ffTailEnd = [[YWMacVoiceEvent alloc] init];
  ffTailEnd.utterId = liveUidA;
  ffTailEnd.state = YWMacVoiceStateIdle;
  ffTailEnd.finalText = @"第三段收尾。";
  [orbCtrl udsClient:client didReceiveVoiceEvent:ffTailEnd];
  [coord udsClient:client didReceiveVoiceEvent:ffTailEnd];
  NSString *pbAfterTail = [ffTestPb stringForType:NSPasteboardTypeString];
  t_check("cross-window A (unfocused): deactivate keeps recording/capsule alive, coord syncs & "
          "copies on manual stop",
          stillRecordingUnfocused &&
              [pbAfterSeg2 isEqualToString:@"第一段三十秒的话。第二段继续说。"] &&
              atomic_load(&srv.iVoiceStopCount) == stopBeforeA + 1 &&
              atomic_load(&srv.iVoiceCancelCount) == cancelBeforeA &&
              [pbAfterTail isEqualToString:@"第一段三十秒的话。第二段继续说。第三段收尾。"] &&
              [fakeFocusCopied isEqualToString:@"第一段三十秒的话。第二段继续说。第三段收尾。"] &&
              win.isVisible && win.isCopyableMode && win.voiceView.copiedFeedback &&
              fabs(win.pendingAutoHideDurationSec - 2.5) < 0.01);
  [win hide];

  /* 7f (场景 B - 说话中切换到另一个真实可编辑框 B):
   *     A 开录 -> A deactivate -> B activate(可编辑) -> 未中断录音且胶囊持续可见 ->
   *     定稿直接上屏进 B，A 的 insertCount==0，coord 零重复粘贴 */
  __block int coordPasteCntB = 0;
  coord.pasteInjectHandlerForTesting = ^(NSString *text) {
    (void)text;
    coordPasteCntB++;
  };
  YWTestMockIMKClient *clientA = [[YWTestMockIMKClient alloc] init];
  clientA.selectedRangeValue = NSMakeRange(0u, 0u);
  clientA.emptyCaretForTesting = NO;
  YiweiInputController *ctrlA = [[YiweiInputController alloc] initWithServer:nil
                                                                    delegate:nil
                                                                      client:nil];
  [ctrlA activateServer:clientA];
  fakeNowMs = 135000u;
  [ctrlA handleGlobalVoiceHotkeyPressed];
  fakeNowMs = 135100u;
  [ctrlA handleGlobalVoiceHotkeyReleased];
  uint64_t liveUidB = atomic_load(&srv.u64NextUtterId);
  int stopBeforeB = atomic_load(&srv.iVoiceStopCount);
  int cancelBeforeB = atomic_load(&srv.iVoiceCancelCount);

  /* A 失焦 -> B 获焦（真实可编辑框） */
  [ctrlA deactivateServer:clientA];
  YWTestMockIMKClient *clientB = [[YWTestMockIMKClient alloc] init];
  clientB.selectedRangeValue = NSMakeRange(0u, 0u);
  clientB.emptyCaretForTesting = NO;
  YiweiInputController *ctrlB = [[YiweiInputController alloc] initWithServer:nil
                                                                    delegate:nil
                                                                      client:nil];
  [ctrlB activateServer:clientB];
  BOOL seamlessTakeoverB =
      (atomic_load(&srv.iVoiceStopCount) == stopBeforeB &&
       atomic_load(&srv.iVoiceCancelCount) == cancelBeforeB && win.isVisible &&
       win.currentState == YWMacVoiceStateRec && orb.recording && ctrlB.isVoiceActive &&
       !ctrlA.isVoiceActive && !coord.isFramelessActive && coord.framelessUtterId == 0u);

  /* 后续定稿直接插进 B，A 与 coord 均零重复 */
  YWMacVoiceEvent *finalToB = [[YWMacVoiceEvent alloc] init];
  finalToB.utterId = liveUidB;
  finalToB.state = YWMacVoiceStateIdle;
  finalToB.finalText = @"直接上屏到新输入框B。";
  [ctrlA udsClient:client didReceiveVoiceEvent:finalToB];
  [ctrlB udsClient:client didReceiveVoiceEvent:finalToB];
  [coord udsClient:client didReceiveVoiceEvent:finalToB];
  t_check("cross-window B (editable switch): A->B keeps recording alive & commits solely into B "
          "with 0 dup",
          seamlessTakeoverB && clientA.insertCount == 0 && coordPasteCntB == 0 &&
              [clientB.buffer isEqualToString:@"直接上屏到新输入框B。"]);

  /* 7g (YW-012): 含 \n 多行语音上屏在 Electron/聊天框下自动切分并用 ⇧↵（绝不误发送）可靠换行 */
  __block int shiftRetCnt = 0;
  __block BOOL shiftRetOnly = YES;
  coord.orbKeyEventHandlerForTesting = ^(uint16_t vk, uint64_t flags) {
    if (vk == kVK_Return && flags == (uint64_t)kCGEventFlagMaskShift)
    {
      shiftRetCnt++;
      [clientB.buffer appendString:@"\n"];
      clientB.selectedRangeValue = NSMakeRange(clientB.buffer.length, 0u);
    }
    else
    {
      shiftRetOnly = NO;
    }
  };
  [clientB.buffer setString:@""];
  fakeNowMs = 138000u;
  [ctrlB handleGlobalVoiceHotkeyPressed];
  fakeNowMs = 138100u;
  [ctrlB handleGlobalVoiceHotkeyReleased];
  uint64_t mlUid = atomic_load(&srv.u64NextUtterId);
  YWMacVoiceEvent *mlSeg1 = [[YWMacVoiceEvent alloc] init];
  mlSeg1.utterId = mlUid;
  mlSeg1.state = YWMacVoiceStateRec;
  mlSeg1.finalText = @"第一个，嗯，换行不好使。\n第二个。";
  [ctrlB udsClient:client didReceiveVoiceEvent:mlSeg1];
  YWMacVoiceEvent *mlSeg2 = [[YWMacVoiceEvent alloc] init];
  mlSeg2.utterId = mlUid;
  mlSeg2.state = YWMacVoiceStateIdle;
  mlSeg2.finalText = @"\n第三个。";
  [ctrlB udsClient:client didReceiveVoiceEvent:mlSeg2];
  t_check("YW-012 multiline voice commit: sends Shift+Return (never raw Return) for intra & "
          "cross-seg \\n",
          shiftRetOnly && shiftRetCnt == 2 &&
              [clientB.buffer isEqualToString:@"第一个，嗯，换行不好使。\n第二个。\n第三个。"]);

  /* 7h (YW-014 #1): 活跃录音中收到 commitComposition:（点击空白前 IMKit
   * 先触发）绝不杀录、不藏胶囊， 随后 deactivateServer: 将未落框预览平滑移交 coord，绝不丢字 */
  [clientB.buffer setString:@""];
  [ffTestPb clearContents];
  fakeFocusCopied = nil;
  fakeNowMs = 140000u;
  [ctrlB handleGlobalVoiceHotkeyPressed];
  fakeNowMs = 140100u;
  [ctrlB handleGlobalVoiceHotkeyReleased];
  uint64_t liveUidH = atomic_load(&srv.u64NextUtterId);
  YWMacVoiceEvent *evHPrev = [[YWMacVoiceEvent alloc] init];
  evHPrev.utterId = liveUidH;
  evHPrev.state = YWMacVoiceStateRec;
  evHPrev.rawText = @"点击空白不能杀掉这段话";
  [ctrlB udsClient:client didReceiveVoiceEvent:evHPrev];
  int cancelBeforeH = atomic_load(&srv.iVoiceCancelCount);
  int stopBeforeH = atomic_load(&srv.iVoiceStopCount);
  [ctrlB commitComposition:clientB];
  BOOL keptAliveOnCommit =
      (atomic_load(&srv.iVoiceCancelCount) == cancelBeforeH &&
       atomic_load(&srv.iVoiceStopCount) == stopBeforeH && ctrlB.isVoiceActive && win.isVisible &&
       win.currentState == YWMacVoiceStateRec && orb.recording);
  /* 紧接着系统发 deactivateServer: -> 平滑移交 coord 且不丢失 _lastVoicePreedit */
  [ctrlB deactivateServer:clientB];
  BOOL handedOverWithPreview =
      (atomic_load(&srv.iVoiceCancelCount) == cancelBeforeH &&
       atomic_load(&srv.iVoiceStopCount) == stopBeforeH && coord.isFramelessActive &&
       coord.framelessUtterId == liveUidH && win.isVisible && orb.recording &&
       [win.voiceView.previewText isEqualToString:@"点击空白不能杀掉这段话"]);
  fakeNowMs = 141000u;
  [coord handleGlobalHotkeyTriggered];
  YWMacVoiceEvent *evHEnd = [[YWMacVoiceEvent alloc] init];
  evHEnd.utterId = liveUidH;
  evHEnd.state = YWMacVoiceStateIdle;
  evHEnd.finalText = @"点击空白不能杀掉这段话。";
  [coord udsClient:client didReceiveVoiceEvent:evHEnd];
  t_check("YW-014 #1 commitComposition during live rec: never kills rec, preserves preview across "
          "deactivate",
          keptAliveOnCommit && handedOverWithPreview &&
              [[ffTestPb stringForType:NSPasteboardTypeString]
                  isEqualToString:@"点击空白不能杀掉这段话。"]);
  [win hide];

  /* 7i (YW-014 #2): Frameless 无框气泡积累多段 + 尾巴预览后，切入真实可编辑框 B，
   *     activateServer: 接管录音时绝不丢弃 carriedAccum 与 carriedPreview */
  [clientB.buffer setString:@""];
  clientB.lastMarkedText = @"";
  [ffTestPb clearContents];
  coord.axEditableOverrideForTesting = @NO;
  fakeNowMs = 143000u;
  [coord handleGlobalHotkeyTriggered];
  fakeNowMs = 143100u;
  [coord handleGlobalHotkeyReleased];
  uint64_t liveUidI = coord.framelessUtterId;
  YWMacVoiceEvent *evISeg = [[YWMacVoiceEvent alloc] init];
  evISeg.utterId = liveUidI;
  evISeg.state = YWMacVoiceStateRec;
  evISeg.finalText = @"气泡第一段。";
  [coord udsClient:client didReceiveVoiceEvent:evISeg];
  YWMacVoiceEvent *evIPrev = [[YWMacVoiceEvent alloc] init];
  evIPrev.utterId = liveUidI;
  evIPrev.state = YWMacVoiceStateRec;
  evIPrev.rawText = @"尾巴预览";
  [coord udsClient:client didReceiveVoiceEvent:evIPrev];
  /* 切入真实可编辑框 B -> 自动接管并将气泡累计上屏进 B，同时保留尾巴预览 */
  [ctrlB activateServer:clientB];
  BOOL reclaimPreserved =
      (ctrlB.isVoiceActive && !coord.isFramelessActive && win.isVisible &&
       win.voiceView.showLivePreviewInRec && [clientB.buffer isEqualToString:@"气泡第一段。"] &&
       clientB.lastMarkedText.length == 0u &&
       [win.voiceView.previewText isEqualToString:@"尾巴预览"]);
  YWMacVoiceEvent *evIEnd = [[YWMacVoiceEvent alloc] init];
  evIEnd.utterId = liveUidI;
  evIEnd.state = YWMacVoiceStateIdle;
  evIEnd.finalText = @"尾巴预览定稿。";
  [ctrlB udsClient:client didReceiveVoiceEvent:evIEnd];
  t_check(
      "YW-014 #2 activateServer reclaim: preserves carriedAccum & carriedPreview with zero loss",
      reclaimPreserved && [clientB.buffer isEqualToString:@"气泡第一段。尾巴预览定稿。"]);
  [ctrlB deactivateServer:clientB];
  [win hide];

  /* 7j (YW-014 #3): Frameless 启动时 editable=YES，但在出字前焦点已滑出到空白区（editable=NO），
   *     落框前二次实时核验自动降级为气泡 + 剪贴板保底，0 次盲粘贴 */
  __block int blindPasteCntJ = 0;
  coord.pasteInjectHandlerForTesting = ^(NSString *text) {
    (void)text;
    blindPasteCntJ++;
  };
  [ffTestPb clearContents];
  fakeFocusCopied = nil;
  coord.axEditableOverrideForTesting = @YES;
  fakeNowMs = 145000u;
  [coord handleGlobalHotkeyTriggered];
  fakeNowMs = 145100u;
  [coord handleGlobalHotkeyReleased];
  uint64_t liveUidJ = coord.framelessUtterId;
  BOOL startedEditableJ = (coord.isFramelessActive && coord.isFramelessTargetEditable);
  /* 说话中用户点到了 Electron 空白区 -> AX 实时探测变为不可编辑 */
  coord.axEditableOverrideForTesting = @NO;
  YWMacVoiceEvent *evJSeg = [[YWMacVoiceEvent alloc] init];
  evJSeg.utterId = liveUidJ;
  evJSeg.state = YWMacVoiceStateRec;
  evJSeg.finalText = @"切去空白区";
  [coord udsClient:client didReceiveVoiceEvent:evJSeg];
  YWMacVoiceEvent *evJEnd = [[YWMacVoiceEvent alloc] init];
  evJEnd.utterId = liveUidJ;
  evJEnd.state = YWMacVoiceStateIdle;
  evJEnd.finalText = @"也要保住。";
  [coord udsClient:client didReceiveVoiceEvent:evJEnd];
  t_check(
      "YW-014 #3 Frameless editable->blank downgrade: 0 blind paste, copies full text with toast",
      startedEditableJ && !coord.isFramelessTargetEditable && blindPasteCntJ == 0 &&
          [[ffTestPb stringForType:NSPasteboardTypeString]
              isEqualToString:@"切去空白区也要保住。"] &&
          [fakeFocusCopied isEqualToString:@"切去空白区也要保住。"] && win.isVisible &&
          win.isCopyableMode && win.voiceView.copiedFeedback &&
          fabs(win.pendingAutoHideDurationSec - 2.5) < 0.01);
  [win hide];

  /* 7k (YW-014 #4): fake-focus 模式下停录等待期间收到 commitComposition / cancel(keepPreedit=YES)，
   *     必须把累计/预览文本写入剪贴板并弹「已复制 · ⌘V 粘贴」提示，绝不静默丢弃 */
  [ffTestPb clearContents];
  fakeFocusCopied = nil;
  coord.axEditableOverrideForTesting = @NO;
  [orbCtrl activateServer:orbClient];
  fakeNowMs = 147000u;
  [orbCtrl handleGlobalVoiceHotkeyPressed];
  fakeNowMs = 147100u;
  [orbCtrl handleGlobalVoiceHotkeyReleased];
  uint64_t liveUidK = atomic_load(&srv.u64NextUtterId);
  YWMacVoiceEvent *evKSeg = [[YWMacVoiceEvent alloc] init];
  evKSeg.utterId = liveUidK;
  evKSeg.state = YWMacVoiceStateRec;
  evKSeg.finalText = @"假聚焦保底内容。";
  [orbCtrl udsClient:client didReceiveVoiceEvent:evKSeg];
  /* 停录进入 _voiceStopping -> 宿主触发 commitComposition: */
  fakeNowMs = 148000u;
  [orbCtrl handleGlobalVoiceHotkeyPressed];
  [orbCtrl commitComposition:orbClient];
  t_check(
      "YW-014 #4 fake-focus stopping commitComposition: preserves text to pasteboard with toast",
      [[ffTestPb stringForType:NSPasteboardTypeString] isEqualToString:@"假聚焦保底内容。"] &&
          [fakeFocusCopied isEqualToString:@"假聚焦保底内容。"] && win.isVisible &&
          win.isCopyableMode && win.voiceView.copiedFeedback &&
          fabs(win.pendingAutoHideDurationSec - 2.5) < 0.01);
  [orbCtrl deactivateServer:orbClient];
  [win hide];

  /* 7l (YW-015): Esc / 胶囊 ✕ 彻底弃录（清预览、写栅栏、绝不落框不覆盖剪贴板）+ 300ms 跨路径防抖 */
  [clientB.buffer setString:@""];
  clientB.lastMarkedText = @"";
  [ctrlB activateServer:clientB];
  fakeNowMs = 150000u;
  [ctrlB handleGlobalVoiceHotkeyPressed];
  /* 5ms 后 Carbon 误连发 -> 必须被 300ms 跨路径防抖吞掉（不触发 voiceStop/双启） */
  int stopBeforeDeb = atomic_load(&srv.iVoiceStopCount);
  fakeNowMs = 150005u;
  [coord handleGlobalHotkeyTriggered];
  BOOL crossPathDebounced =
      (atomic_load(&srv.iVoiceStopCount) == stopBeforeDeb && ctrlB.isVoiceActive);
  fakeNowMs = 150100u;
  [ctrlB handleGlobalVoiceHotkeyReleased];
  uint64_t liveUidL1 = atomic_load(&srv.u64NextUtterId);
  YWMacVoiceEvent *evL1Prev = [[YWMacVoiceEvent alloc] init];
  evL1Prev.utterId = liveUidL1;
  evL1Prev.state = YWMacVoiceStateRec;
  evL1Prev.rawText = @"不要落框的误录预览";
  [ctrlB udsClient:client didReceiveVoiceEvent:evL1Prev];
  int cancelBeforeL1 = atomic_load(&srv.iVoiceCancelCount);
  /* 点击胶囊 ✕ -> 立即 voiceCancel、清 markedText & previewText、后续迟到 Idle 彻底屏蔽 */
  if (win.voiceView.onCancel != nil)
  {
    win.voiceView.onCancel();
  }
  YWMacVoiceEvent *evL1Late = [[YWMacVoiceEvent alloc] init];
  evL1Late.utterId = liveUidL1;
  evL1Late.state = YWMacVoiceStateIdle;
  evL1Late.finalText = @"迟到的误录文本";
  [ctrlB udsClient:client didReceiveVoiceEvent:evL1Late];
  BOOL imkitCancelClean = (atomic_load(&srv.iVoiceCancelCount) == cancelBeforeL1 + 1 &&
                           !ctrlB.isVoiceActive && clientB.buffer.length == 0u &&
                           clientB.lastMarkedText.length == 0u && win.voiceView.previewText == nil);
  [ctrlB deactivateServer:clientB];

  /* Frameless Esc 弃录 -> 绝不覆盖用户原剪贴板、清 previewText、屏蔽迟到 Idle */
  [ffTestPb clearContents];
  [ffTestPb setString:@"用户原有剪贴板" forType:NSPasteboardTypeString];
  fakeFocusCopied = nil;
  coord.axEditableOverrideForTesting = @NO;
  fakeNowMs = 152000u;
  [coord handleGlobalHotkeyTriggered];
  fakeNowMs = 152100u;
  [coord handleGlobalHotkeyReleased];
  uint64_t liveUidL2 = coord.framelessUtterId;
  YWMacVoiceEvent *evL2Prev = [[YWMacVoiceEvent alloc] init];
  evL2Prev.utterId = liveUidL2;
  evL2Prev.state = YWMacVoiceStateRec;
  evL2Prev.rawText = @"无框弃录预览";
  [coord udsClient:client didReceiveVoiceEvent:evL2Prev];
  int cancelBeforeL2 = atomic_load(&srv.iVoiceCancelCount);
  [coord handleGlobalEscapePressed];
  YWMacVoiceEvent *evL2Late = [[YWMacVoiceEvent alloc] init];
  evL2Late.utterId = liveUidL2;
  evL2Late.state = YWMacVoiceStateIdle;
  evL2Late.finalText = @"迟到的无框误录";
  [coord udsClient:client didReceiveVoiceEvent:evL2Late];
  BOOL framelessCancelClean =
      (atomic_load(&srv.iVoiceCancelCount) == cancelBeforeL2 + 1 && !coord.isFramelessActive &&
       win.voiceView.previewText == nil && fakeFocusCopied == nil &&
       [[ffTestPb stringForType:NSPasteboardTypeString] isEqualToString:@"用户原有剪贴板"]);
  t_check("YW-015 Esc/X clean discard (IMKit + Frameless) & 300ms cross-path debounce",
          crossPathDebounced && imkitCancelClean && framelessCancelClean);

  /* 7m (Electron/飞书点空白区 100ms 后重发 activateServer 携带旧非零 rawRect):
   *     AX 显式报非编辑容器(@(4)) 时，isClientRealEditableForVoice 必须返回 NO，
   *     activateServer 绝不抢走 Frameless 活录、绝不关气泡，文字持续打在气泡并落剪贴板 */
  [clientB.buffer setString:@""];
  clientB.selectedRangeValue = NSMakeRange(0u, 0u);
  clientB.emptyCaretForTesting = NO; /* 模拟 Electron 返回上次旧非零 rawRect */
  [ffTestPb clearContents];
  fakeFocusCopied = nil;
  coord.axEditableOverrideForTesting = @(4); /* YWMacAxFocusExplicitNonEditable */
  fakeNowMs = 154000u;
  [coord handleGlobalHotkeyTriggered];
  fakeNowMs = 154100u;
  [coord handleGlobalHotkeyReleased];
  uint64_t liveUidM = coord.framelessUtterId;
  YWMacVoiceEvent *evMPrev = [[YWMacVoiceEvent alloc] init];
  evMPrev.utterId = liveUidM;
  evMPrev.state = YWMacVoiceStateRec;
  evMPrev.rawText = @"空白区继续气泡显示";
  [coord udsClient:client didReceiveVoiceEvent:evMPrev];
  /* 模拟 100ms 后 Electron 偷偷发 activateServer: 并带旧非零 rawRect */
  [ctrlB activateServer:clientB];
  BOOL keptFramelessBubbleM =
      (coord.isFramelessActive && coord.framelessUtterId == liveUidM && !ctrlB.isVoiceActive &&
       win.isVisible && win.voiceView.showLivePreviewInRec &&
       [win.voiceView.previewText isEqualToString:@"空白区继续气泡显示"]);
  YWMacVoiceEvent *evMEnd = [[YWMacVoiceEvent alloc] init];
  evMEnd.utterId = liveUidM;
  evMEnd.state = YWMacVoiceStateIdle;
  evMEnd.finalText = @"空白区继续气泡显示。";
  [ctrlB udsClient:client didReceiveVoiceEvent:evMEnd];
  [coord udsClient:client didReceiveVoiceEvent:evMEnd];
  t_check("Electron blank-click stale rawRect + AX non-editable: activateServer never steals "
          "Frameless bubble",
          keptFramelessBubbleM && clientB.buffer.length == 0u &&
              [[ffTestPb stringForType:NSPasteboardTypeString]
                  isEqualToString:@"空白区继续气泡显示。"] &&
              [fakeFocusCopied isEqualToString:@"空白区继续气泡显示。"]);

  [ctrlB deactivateServer:clientB];
  coord.pasteInjectHandlerForTesting = nil;
  coord.pasteboardForTesting = nil;
  coord.onCopyForTesting = nil;
  [win hide];

  [YiweiInputController setSharedImeClientForTesting:nil];
  coord.orbKeyEventHandlerForTesting = nil;

  /* 8. 关闭开关立即隐藏悬浮球并卸载监听 */
  t_check("float-orb: updateVoiceFloatBtn(NO) hides floating orb immediately",
          [client updateVoiceFloatBtn:NO]);
  [pop applyVoiceFloatBtnFromMenu:NO];
  t_check("float-orb: panel hidden after disabling switch",
          !orb.enabled && !orb.isVisible && !orb.ringOpen);

  coord.axEditableOverrideForTesting = nil;
  [coord suspendGlobalHotkey];
  [orb resetForTesting];
  [win resetAnchorForTesting];
  [win hide];
  [YiweiInputController setMonoClockOverrideForTesting:nil];
  [YiweiInputController setMicAuthStatusOverrideForTesting:nil];
  [YiweiInputController setSecureInputOverrideForTesting:nil];

  atomic_store(&srv.iStop, 1);
  pthread_join(srv.stTid, NULL);
  close(srv.iListenFd);
  (void)unlink(srv.acSockPath);
}

static void test_micro_context_and_wave_breathing(void)
{
  /* 1. 句中插字判断：后接汉字/英文/数字 -> YES；空白/换行/标点 -> NO */
  t_check("micro-ctx: following CJK/ASCII alnum triggers mid-sentence insert",
          yw_mac_is_mid_sentence_following_char(0x6D4B) && /* '测' */
              yw_mac_is_mid_sentence_following_char('A') &&
              yw_mac_is_mid_sentence_following_char('9') &&
              !yw_mac_is_mid_sentence_following_char(' ') &&
              !yw_mac_is_mid_sentence_following_char('\n') &&
              !yw_mac_is_mid_sentence_following_char(0x3002)); /* '。' */

  /* 2. 句中插字仅去尾句号「。」，坚决保留「？」/「！」与句末正常句号 */
  t_check("micro-ctx: trims trailing '。' only on mid-sentence insert, preserves '？'/'！'",
          [yw_mac_apply_mid_sentence_trim(@"这是测试。", YES) isEqualToString:@"这是测试"] &&
              [yw_mac_apply_mid_sentence_trim(@"这是测试？", YES) isEqualToString:@"这是测试？"] &&
              [yw_mac_apply_mid_sentence_trim(@"这是测试！", YES) isEqualToString:@"这是测试！"] &&
              [yw_mac_apply_mid_sentence_trim(@"这是测试。", NO) isEqualToString:@"这是测试。"]);

  /* 3. 光标前 100 字符内提取技术/英文词（去重、限 <= 8 词、过滤纯数字与单字符） */
  NSString *longPrefix =
      @"OldIgnoredWord01 很久以前的 OldIgnoredWord02 "
       "前面这段用来填充超过一百个字符的中文上下文内容确保只取最后一百个字符"
       "我们正在用 F20 调试 BotFlow 和 kqueue，底层复用 DM_simple，语音切到 Qwen3-ASR，"
       "参考 2026 年的 macOS、Clang、CMake、Swift、F20、a 测试";
  NSArray<NSString *> *terms = yw_mac_extract_context_terms(longPrefix, 8u);
  t_check("micro-ctx: extracts <= 8 unique nearby tech terms & ignores pure digits/1-char/old",
          terms.count == 8u && [terms containsObject:@"F20"] &&
              [terms containsObject:@"Qwen3-ASR"] && [terms containsObject:@"DM_simple"] &&
              [terms containsObject:@"Swift"] && ![terms containsObject:@"2026"] &&
              ![terms containsObject:@"a"] && ![terms containsObject:@"OldIgnoredWord01"]);

  /* 4. 胶囊音浪：高电平快速抬升 -> 闭嘴后平滑指数回落（绝不卡死在峰值）+ 聆听态柔和呼吸微律动 */
  YWMacVoiceBarView *bar = [[YWMacVoiceBarView alloc] initWithFrame:NSMakeRect(0, 0, 120, 40)];
  bar.voiceState = YWMacVoiceStateRec;
  [bar resetLevelHistory];
  bar.audioLevel = 88u;
  bar.audioLevel = 92u;
  CGFloat peakH = [bar barHeightAtIndex:0u];
  CGFloat peakEnv = bar.smoothedEnvelope;
  for (int i = 0; i < 12; i++)
  {
    bar.audioLevel = 0u;
  }
  CGFloat decayedH = [bar barHeightAtIndex:0u];
  CGFloat decayedEnv = bar.smoothedEnvelope;
  /* 再走几个静音帧验证柔和正弦微律动（高度在 3.5..7.2pt 之间轻微起伏，而非死板一条线） */
  CGFloat breathMin = 999.0;
  CGFloat breathMax = 0.0;
  for (int i = 0; i < 20; i++)
  {
    bar.audioLevel = 0u;
    CGFloat h = [bar barHeightAtIndex:0u];
    if (h < breathMin)
    {
      breathMin = h;
    }
    if (h > breathMax)
    {
      breathMax = h;
    }
  }
  [bar resetLevelHistory];
  t_check("voice-wave: decays smoothly after silence (no freeze) & breathes gently in listening",
          peakH > 16.0 && peakEnv > 60.0 && decayedEnv < 5.0 && decayedH < 8.0 &&
              breathMin >= 3.5 && breathMax <= 7.2 && (breathMax - breathMin) > 1.5 &&
              bar.smoothedEnvelope == 0.0);

  /* 5. YW-007: Qwen3-ASR-0.6B INT8 真实目录探测（缺文件=NO，齐备4件=YES） */
  NSString *tmpM = [NSTemporaryDirectory()
      stringByAppendingPathComponent:[NSString
                                         stringWithFormat:@"yw_qwen_probe_%d", (int)getpid()]];
  NSFileManager *fm = [NSFileManager defaultManager];
  [fm removeItemAtPath:tmpM error:nil];
  NSString *tokDir = [tmpM stringByAppendingPathComponent:@"qwen3-asr-0.6b-int8-yiwei/tokenizer"];
  [fm createDirectoryAtPath:tokDir withIntermediateDirectories:YES attributes:nil error:nil];
  BOOL probeMissing = !yw_mac_probe_qwen3_asr_ready(tmpM);
  NSData *dummy = [@"yw" dataUsingEncoding:NSUTF8StringEncoding];
  [dummy writeToFile:
             [tmpM stringByAppendingPathComponent:@"qwen3-asr-0.6b-int8-yiwei/conv_frontend.onnx"]
          atomically:YES];
  [dummy
      writeToFile:[tmpM
                      stringByAppendingPathComponent:@"qwen3-asr-0.6b-int8-yiwei/encoder.int8.onnx"]
       atomically:YES];
  [dummy
      writeToFile:[tmpM
                      stringByAppendingPathComponent:@"qwen3-asr-0.6b-int8-yiwei/decoder.int8.onnx"]
       atomically:YES];
  [dummy writeToFile:[tokDir stringByAppendingPathComponent:@"vocab.json"] atomically:YES];
  BOOL probeReady = yw_mac_probe_qwen3_asr_ready(tmpM);
  [fm removeItemAtPath:tmpM error:nil];
  t_check(
      "YW-007: qwen3-asr-0.6b-int8-yiwei probe returns NO when missing & YES when 4 files ready",
      probeMissing && probeReady);

  /* 6. YW-031: SenseVoice-Small 单模型目录探测（缺文件=NO，model.onnx/model.int8.onnx+tokens=YES） */
  NSString *tmpSv = [NSTemporaryDirectory()
      stringByAppendingPathComponent:[NSString stringWithFormat:@"yw_sv_probe_%d", (int)getpid()]];
  [fm removeItemAtPath:tmpSv error:nil];
  NSString *svDir = [tmpSv stringByAppendingPathComponent:@"sensevoice-small-yiwei"];
  [fm createDirectoryAtPath:svDir withIntermediateDirectories:YES attributes:nil error:nil];
  BOOL svMissing = !yw_mac_probe_sensevoice_asr_ready(tmpSv);
  [dummy writeToFile:[svDir stringByAppendingPathComponent:@"tokens.txt"] atomically:YES];
  BOOL svOnlyTok = !yw_mac_probe_sensevoice_asr_ready(tmpSv);
  [dummy writeToFile:[svDir stringByAppendingPathComponent:@"model.onnx"] atomically:YES];
  BOOL svFp32Ok = yw_mac_probe_sensevoice_asr_ready(tmpSv);
  [fm removeItemAtPath:[svDir stringByAppendingPathComponent:@"model.onnx"] error:nil];
  [dummy writeToFile:[svDir stringByAppendingPathComponent:@"model.int8.onnx"] atomically:YES];
  BOOL svInt8Ok = yw_mac_probe_sensevoice_asr_ready(tmpSv);
  [fm removeItemAtPath:tmpSv error:nil];
  t_check("YW-031: sensevoice-small-yiwei probe supports model.int8.onnx and model.onnx + tokens",
          svMissing && svOnlyTok && svFp32Ok && svInt8Ok);
}

static void test_bf432_caret_cache_chromium_and_voice_drafts(void)
{
  YWMacVoiceDraftStore *store = [YWMacVoiceDraftStore sharedStore];
  [store clearAll];

  /* 0. #490 统一两态：取消按软件白名单分流，普通 App（TextEdit / Gemini）与 Antigravity
   *    100% 走同一条「气泡预览 + 0 setMarkedText + 干净落字」路径 */

  /* 启动轻量本地 mock server 供 YiweiInputController 测试 */
  t_mock_srv_st srv;
  memset(&srv, 0, sizeof(srv));
  srv.iListenFd = -1;
  atomic_init(&srv.iStop, 0);
  (void)snprintf(srv.acSockPath, sizeof(srv.acSockPath), "/tmp/yw_mac_bf432_%d.sock",
                 (int)getpid());
  (void)unlink(srv.acSockPath);

  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un addr;
  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  memcpy(addr.sun_path, srv.acSockPath, strlen(srv.acSockPath) + 1u);
  int okBind = (fd >= 0 && bind(fd, (const struct sockaddr *)&addr, (socklen_t)sizeof(addr)) == 0 &&
                listen(fd, 4) == 0);
  t_check("BF-432: mock server bind/listen", okBind != 0);
  if (!okBind)
  {
    if (fd >= 0)
    {
      close(fd);
    }
    return;
  }
  srv.iListenFd = fd;
  pthread_create(&srv.stTid, NULL, t_mock_srv_main, &srv);

  NSString *ep = [NSString stringWithUTF8String:srv.acSockPath];
  YWMacUdsClient *ipc = [[YWMacUdsClient alloc] initWithEndpoint:ep role:YW_CLIENT_ROLE_IME_SHELL];
  YWMacStatusPopover *pop = [[YWMacStatusPopover alloc] initWithClient:ipc installStatusItem:NO];
  [YiweiInputController setSharedImeClientForTesting:ipc];
  [YiweiInputController setSharedStatusPopoverForTesting:pop];
  [YiweiInputController setMicAuthStatusOverrideForTesting:@(AVAuthorizationStatusAuthorized)];

  /* 1. 80ms 心跳减频测试：连续 20 次 REC 音量心跳期间，光标 IPC 查询计数严格 <= 2 */
  YWTestMockIMKClient *nativeClient = [[YWTestMockIMKClient alloc] init];
  YiweiInputController *ctrl = [[YiweiInputController alloc] initWithServer:nil
                                                                   delegate:nil
                                                                     client:nil];
  [ctrl activateServer:nativeClient];
  nativeClient.caretQueryCount = 0;
  for (int i = 0; i < 20; i++)
  {
    YWMacVoiceEvent *hb = [[YWMacVoiceEvent alloc] init];
    hb.utterId = 48800u;
    hb.state = YWMacVoiceStateRec;
    hb.audioLevel = (uint8_t)(20 + (i % 60));
    [ctrl udsClient:ipc didReceiveVoiceEvent:hb];
  }
  t_check("BF-432-1: 20 consecutive 80ms REC heartbeats trigger <= 2 caret IPC queries",
          nativeClient.caretQueryCount >= 1 && nativeClient.caretQueryCount <= 2);

  /* 2. Electron (com.google.antigravity) 无合成态流式测试：
   *    多段预览 + 3 段 finalText 上屏期间 setMarkedText == 0，showLivePreviewInRec == YES，
   *    3 段顺序落框，_pendingPolishUtterId == 0 */
  [store clearAll];
  YWTestMockIMKClient *agClient = [[YWTestMockIMKClient alloc] init];
  agClient.bundleIdentifierForTesting = @"com.google.antigravity";
  YiweiInputController *agCtrl = [[YiweiInputController alloc] initWithServer:nil
                                                                     delegate:nil
                                                                       client:nil];
  [agCtrl activateServer:agClient];
  agClient.caretQueryCount = 0;
  agClient.markedCount = 0;
  agClient.insertCount = 0;

  NSArray<NSString *> *segs = @[ @"第一段测试。", @"第二段继续说。", @"第三段收尾。" ];
  BOOL bubbleLiveInRec = NO;
  for (NSUInteger s = 0; s < segs.count; s++)
  {
    YWMacVoiceEvent *prev = [[YWMacVoiceEvent alloc] init];
    prev.utterId = 48801u;
    prev.state = YWMacVoiceStateRec;
    prev.audioLevel = 55u;
    prev.rawText = segs[s];
    [agCtrl udsClient:ipc didReceiveVoiceEvent:prev];
    if ([YWMacVoiceWindow sharedWindow].voiceView.showLivePreviewInRec)
    {
      bubbleLiveInRec = YES;
    }

    for (int h = 0; h < 3; h++)
    {
      YWMacVoiceEvent *hb = [[YWMacVoiceEvent alloc] init];
      hb.utterId = 48801u;
      hb.state = YWMacVoiceStateRec;
      hb.audioLevel = (uint8_t)(30 + h * 10);
      [agCtrl udsClient:ipc didReceiveVoiceEvent:hb];
    }

    YWMacVoiceEvent *segDone = [[YWMacVoiceEvent alloc] init];
    segDone.utterId = 48801u;
    segDone.state = YWMacVoiceStateRec;
    segDone.audioLevel = 10u;
    segDone.rawText = segs[s];
    segDone.finalText = segs[s];
    [agCtrl udsClient:ipc didReceiveVoiceEvent:segDone];
  }
  YWMacVoiceEvent *idleEnd = [[YWMacVoiceEvent alloc] init];
  idleEnd.utterId = 48801u;
  idleEnd.state = YWMacVoiceStateIdle;
  [agCtrl udsClient:ipc didReceiveVoiceEvent:idleEnd];

  t_check("BF-432-2: Electron Antigravity uses live bubble, 0 setMarkedText, 3 clean inserts",
          bubbleLiveInRec && agClient.markedCount == 0 && agClient.insertCount == 3 &&
              [agClient.buffer isEqualToString:@"第一段测试。第二段继续说。第三段收尾。"]);

  /* 2b. #490 全应用一致性回归：TextEdit 与 Gemini 客户端与 Antigravity 行为 100% 一致 */
  NSArray<NSString *> *parityHosts = @[ @"com.apple.TextEdit", @"com.google.gemini" ];
  BOOL allParityOk = YES;
  for (NSUInteger hIdx = 0; hIdx < parityHosts.count; hIdx++)
  {
    [store clearAll];
    YWTestMockIMKClient *pClient = [[YWTestMockIMKClient alloc] init];
    pClient.bundleIdentifierForTesting = parityHosts[hIdx];
    YiweiInputController *pCtrl = [[YiweiInputController alloc] initWithServer:nil
                                                                      delegate:nil
                                                                        client:nil];
    [pCtrl activateServer:pClient];
    pClient.markedCount = 0;
    pClient.insertCount = 0;
    uint64_t pUid = 49010u + (uint64_t)hIdx;
    BOOL pBubbleOk = YES;
    for (NSUInteger s = 0; s < segs.count; s++)
    {
      YWMacVoiceEvent *prev = [[YWMacVoiceEvent alloc] init];
      prev.utterId = pUid;
      prev.state = YWMacVoiceStateRec;
      prev.audioLevel = 50u;
      prev.rawText = segs[s];
      [pCtrl udsClient:ipc didReceiveVoiceEvent:prev];
      YWMacVoiceBarView *vv = [YWMacVoiceWindow sharedWindow].voiceView;
      if (!vv.showLivePreviewInRec || ![vv.previewText isEqualToString:segs[s]])
      {
        pBubbleOk = NO;
      }
      YWMacVoiceEvent *segDone = [[YWMacVoiceEvent alloc] init];
      segDone.utterId = pUid;
      segDone.state = YWMacVoiceStateRec;
      segDone.audioLevel = 10u;
      segDone.rawText = segs[s];
      segDone.finalText = segs[s];
      [pCtrl udsClient:ipc didReceiveVoiceEvent:segDone];
    }
    YWMacVoiceEvent *pIdle = [[YWMacVoiceEvent alloc] init];
    pIdle.utterId = pUid;
    pIdle.state = YWMacVoiceStateIdle;
    [pCtrl udsClient:ipc didReceiveVoiceEvent:pIdle];
    NSArray<YWMacVoiceDraftEntry *> *pDrafts = [store entries];
    if (!pBubbleOk || pClient.markedCount != 0 || pClient.insertCount != 3 ||
        ![pClient.buffer isEqualToString:@"第一段测试。第二段继续说。第三段收尾。"] ||
        pDrafts.count != 1 ||
        ![pDrafts[0].text isEqualToString:@"第一段测试。第二段继续说。第三段收尾。"])
    {
      allParityOk = NO;
    }
    [pCtrl deactivateServer:pClient];
  }
  t_check("BF-433 (#490): TextEdit & Gemini match Antigravity 100% (bubble preview, 0 "
          "setMarkedText, clean inserts, draft saved)",
          allParityOk);
  [store clearAll];
  [agCtrl activateServer:agClient];
  for (NSUInteger s = 0; s < segs.count; s++)
  {
    [store appendSegment:segs[s] forUtterId:48801u];
  }

  /* 3. 纯内存最近语音防丢草稿（同 utterId 累加、7 次仅留 5 条、顶栏菜单一键复制 & 清空隐藏） */
  NSArray<YWMacVoiceDraftEntry *> *afterAg = [store entries];
  t_check("BF-432-3a: same utterId 3 segments merged into 1 full draft entry",
          afterAg.count == 1 && afterAg[0].utterId == 48801u &&
              [afterAg[0].text isEqualToString:@"第一段测试。第二段继续说。第三段收尾。"]);

  [store clearAll];
  for (uint64_t u = 1u; u <= 7u; u++)
  {
    [store appendSegment:[NSString stringWithFormat:@"会话%llu首段。", (unsigned long long)u]
              forUtterId:(50000u + u)];
  }
  [store appendSegment:@"第二段补充。" forUtterId:50007u];
  [store appendSegment:@"第三段结束。" forUtterId:50007u];
  NSArray<YWMacVoiceDraftEntry *> *ring = [store entries];
  NSString *expectLatest = @"会话7首段。第二段补充。第三段结束。";
  t_check("BF-432-3b: 7 utterances retain latest 5, newest merges 3 segments",
          ring.count == 5 && ring[0].utterId == 50007u && ring[4].utterId == 50003u &&
              [ring[0].text isEqualToString:expectLatest]);

  NSPasteboard *testPb = [NSPasteboard pasteboardWithUniqueName];
  YWMacGlobalVoiceCoordinator *coord = [YWMacGlobalVoiceCoordinator sharedCoordinator];
  coord.pasteboardForTesting = testPb;

  NSMenu *mDraft = [agCtrl menu];
  t_check("BF-432-3c: menu with drafts keeps all targets nil", t_all_menu_targets_nil(mDraft));
  NSMenuItem *copyLastItem = nil;
  NSMenuItem *subRootItem = nil;
  for (NSMenuItem *mi in mDraft.itemArray)
  {
    if ([mi.title hasPrefix:@"复制上次语音（共 "])
    {
      copyLastItem = mi;
    }
    else if ([mi.title isEqualToString:@"最近语音草稿"])
    {
      subRootItem = mi;
    }
  }
  t_check("BF-432-3d: menu exposes copy-last item and drafts submenu with 5 entries + sep + clear",
          copyLastItem != nil && subRootItem != nil && subRootItem.submenu != nil &&
              subRootItem.submenu.itemArray.count == 7);
  if (copyLastItem != nil && subRootItem != nil && subRootItem.submenu != nil)
  {
    t_invoke_menu_item_on_ctrl(copyLastItem, agCtrl, agClient);
    NSString *pbLatest = [testPb stringForType:NSPasteboardTypeString];
    t_check("BF-432-3e: copy-last writes full 3-segment text to pasteboard",
            [pbLatest isEqualToString:expectLatest]);

    NSMenuItem *secondDraft = subRootItem.submenu.itemArray[1];
    t_invoke_menu_item_on_ctrl(secondDraft, agCtrl, agClient);
    NSString *pbSecond = [testPb stringForType:NSPasteboardTypeString];
    t_check("BF-432-3f: submenu item copies selected historical draft (utter 50006)",
            [pbSecond isEqualToString:@"会话6首段。"]);

    NSMenuItem *clearItem = subRootItem.submenu.itemArray.lastObject;
    t_invoke_menu_item_on_ctrl(clearItem, agCtrl, agClient);
    NSMenu *mCleared = [agCtrl menu];
    BOOL anyDraftItem = NO;
    for (NSMenuItem *mi in mCleared.itemArray)
    {
      if ([mi.title hasPrefix:@"复制上次语音"] || [mi.title isEqualToString:@"最近语音草稿"] ||
          [mi.title isEqualToString:@"清空语音草稿"])
      {
        anyDraftItem = YES;
      }
    }
    t_check("BF-432-3g: clear removes all drafts and hides draft menu items",
            [store entries].count == 0 && !anyDraftItem && mCleared.itemArray.count == 9);
  }

  coord.pasteboardForTesting = nil;
  [store clearAll];
  [[YWMacVoiceWindow sharedWindow] hide];
  [YiweiInputController setMicAuthStatusOverrideForTesting:nil];
  [YiweiInputController setSharedStatusPopoverForTesting:nil];
  [YiweiInputController setSharedImeClientForTesting:nil];

  atomic_store(&srv.iStop, 1);
  pthread_join(srv.stTid, NULL);
  close(srv.iListenFd);
  (void)unlink(srv.acSockPath);
}

static void test_yw041_voice_stop_sync_idle_no_asr_flash(void)
{
  t_mock_srv_st srv;
  memset(&srv, 0, sizeof(srv));
  srv.iListenFd = -1;
  atomic_init(&srv.iStop, 0);
  atomic_init(&srv.u8VoiceEnabled, 1u);
  atomic_init(&srv.iVoiceOverride, 1);
  yw_mac_hotkey_st f18Hk = yw_mac_hotkey_default();
  f18Hk.u8Kind = YWMacHotkeyKindFKey;
  f18Hk.u16Keycode = YW_MAC_KEY_F18;
  f18Hk.u32ModMask = 0u;
  (void)yw_mac_hotkey_encode(&f18Hk, srv.au8HotkeyBlob);
  atomic_init(&srv.iHasCustomHotkey, 1);
  (void)snprintf(srv.acSockPath, sizeof(srv.acSockPath), "/tmp/yw_mac_yw041_%d.sock",
                 (int)getpid());
  (void)unlink(srv.acSockPath);

  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un addr;
  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  memcpy(addr.sun_path, srv.acSockPath, strlen(srv.acSockPath) + 1u);
  int okBind = (fd >= 0 && bind(fd, (const struct sockaddr *)&addr, (socklen_t)sizeof(addr)) == 0 &&
                listen(fd, 4) == 0);
  t_check("YW-041: mock server bind/listen", okBind != 0);
  if (!okBind)
  {
    if (fd >= 0)
    {
      close(fd);
    }
    return;
  }
  srv.iListenFd = fd;
  pthread_create(&srv.stTid, NULL, t_mock_srv_main, &srv);

  NSString *ep = [NSString stringWithUTF8String:srv.acSockPath];
  YWMacUdsClient *ipc = [[YWMacUdsClient alloc] initWithEndpoint:ep role:YW_CLIENT_ROLE_IME_SHELL];
  YWMacStatusPopover *pop = [[YWMacStatusPopover alloc] initWithClient:ipc installStatusItem:NO];
  [YiweiInputController setSharedImeClientForTesting:ipc];
  [YiweiInputController setSharedStatusPopoverForTesting:pop];
  [YiweiInputController setMicAuthStatusOverrideForTesting:@(AVAuthorizationStatusAuthorized)];
  [YiweiInputController setSecureInputOverrideForTesting:@NO];

  __block uint64_t fakeNow = 200000u;
  [YiweiInputController setMonoClockOverrideForTesting:^uint64_t {
    return fakeNow;
  }];

  /* 1. UDS client 同步解码 YW_T_VOICE_STATE（IDLE / ASR / 缺省回退 ASR） */
  atomic_store(&srv.iStopRespVoiceStateMode, 1);
  YWMacVoiceState stIdle = YWMacVoiceStateRec;
  BOOL okIdle = [ipc voiceStopWithSessionId:1u utterId:10u outVoiceState:&stIdle];
  atomic_store(&srv.iStopRespVoiceStateMode, 2);
  YWMacVoiceState stAsr = YWMacVoiceStateIdle;
  BOOL okAsr = [ipc voiceStopWithSessionId:1u utterId:11u outVoiceState:&stAsr];
  atomic_store(&srv.iStopRespVoiceStateMode, 0);
  YWMacVoiceState stLegacy = YWMacVoiceStateIdle;
  BOOL okLegacy = [ipc voiceStopWithSessionId:1u utterId:12u outVoiceState:&stLegacy];
  t_check("YW-041-1: voiceStop decodes sync IDLE/ASR and keeps legacy empty fallback ASR",
          okIdle && stIdle == YWMacVoiceStateIdle && okAsr && stAsr == YWMacVoiceStateAsr &&
              okLegacy && stLegacy == YWMacVoiceStateAsr);

  /* 2. IMKit 态空录 0ms 秒关：服务端同步回 IDLE 时直接复位静默隐藏，绝不抢画 ASR */
  [pop refreshFromDaemon];
  YWMacVoiceWindow *vWin = [YWMacVoiceWindow sharedWindow];
  [vWin hide];
  YWTestMockIMKClient *imkClient = [[YWTestMockIMKClient alloc] init];
  YiweiInputController *ctrl = [[YiweiInputController alloc] initWithServer:nil
                                                                   delegate:nil
                                                                     client:nil];
  [ctrl udsClient:ipc didChangeConfig:pop.snapshot];
  [ctrl activateServer:imkClient];
  fakeNow += 500u;
  [ctrl handleGlobalVoiceHotkeyPressed];
  fakeNow += 100u;
  [ctrl handleGlobalVoiceHotkeyReleased];
  BOOL imkStartedRec = (ctrl.isVoiceActive && vWin.isVisible &&
                        vWin.currentState == YWMacVoiceStateRec);

  atomic_store(&srv.iStopRespVoiceStateMode, 1);
  fakeNow += 500u;
  [ctrl handleGlobalVoiceHotkeyPressed];
  fakeNow += 50u;
  [ctrl handleGlobalVoiceHotkeyReleased];
  BOOL imkSilentCloseOk =
      (!ctrl.isVoiceActive && !ctrl.isVoiceStopping && !vWin.isVisible &&
       vWin.currentState != YWMacVoiceStateAsr);
  t_check("YW-041-2: IMKit empty stop sync IDLE resets and hides without ASR flash",
          imkStartedRec && imkSilentCloseOk);

  /* 3. IMKit 态正常有声停录：服务端同步回 ASR 时正常进入转写提示 */
  atomic_store(&srv.iStopRespVoiceStateMode, 2);
  fakeNow += 500u;
  [ctrl handleGlobalVoiceHotkeyPressed];
  fakeNow += 100u;
  [ctrl handleGlobalVoiceHotkeyReleased];
  fakeNow += 500u;
  [ctrl handleGlobalVoiceHotkeyPressed];
  fakeNow += 50u;
  [ctrl handleGlobalVoiceHotkeyReleased];
  BOOL imkAsrOk =
      (ctrl.isVoiceActive && ctrl.isVoiceStopping && vWin.isVisible &&
       vWin.currentState == YWMacVoiceStateAsr);
  t_check("YW-041-3: IMKit normal stop sync ASR still displays ASR pill", imkAsrOk);
  [ctrl deactivateServer:imkClient];
  [vWin hide];

  /* 4. 无框态空录 0ms 秒关：服务端同步回 IDLE 时直接复位静默隐藏，绝不抢画 ASR */
  YWMacGlobalVoiceCoordinator *coord = [YWMacGlobalVoiceCoordinator sharedCoordinator];
  [coord resetFramelessState];
  [coord startWithClient:ipc popover:pop];
  coord.axEditableOverrideForTesting = @YES;
  coord.axTrustedOverrideForTesting = @NO;

  fakeNow += 500u;
  [coord handleGlobalHotkeyTriggered];
  fakeNow += 100u;
  [coord handleGlobalHotkeyReleased];
  BOOL flStartedRec = (coord.isFramelessActive && vWin.isVisible &&
                       vWin.currentState == YWMacVoiceStateRec);

  atomic_store(&srv.iStopRespVoiceStateMode, 1);
  fakeNow += 500u;
  [coord handleGlobalHotkeyTriggered];
  BOOL flSilentCloseOk =
      (!coord.isFramelessActive && !vWin.isVisible && vWin.currentState != YWMacVoiceStateAsr);
  t_check("YW-041-4: Frameless empty stop sync IDLE resets and hides without ASR flash",
          flStartedRec && flSilentCloseOk);

  [coord resetFramelessState];
  [coord suspendGlobalHotkey];
  coord.axEditableOverrideForTesting = nil;
  coord.axTrustedOverrideForTesting = nil;
  [vWin hide];
  [YiweiInputController setMonoClockOverrideForTesting:nil];
  [YiweiInputController setSecureInputOverrideForTesting:nil];
  [YiweiInputController setMicAuthStatusOverrideForTesting:nil];
  [YiweiInputController setSharedStatusPopoverForTesting:nil];
  [YiweiInputController setSharedImeClientForTesting:nil];

  atomic_store(&srv.iStop, 1);
  pthread_join(srv.stTid, NULL);
  close(srv.iListenFd);
  (void)unlink(srv.acSockPath);
}

static NSView *_Nullable t_find_view_by_id(NSView *root, NSString *ident)
{
  if (root == nil || ident.length == 0)
  {
    return nil;
  }
  if ([root.identifier isEqualToString:ident])
  {
    return root;
  }
  for (NSView *sub in root.subviews)
  {
    NSView *hit = t_find_view_by_id(sub, ident);
    if (hit != nil)
    {
      return hit;
    }
  }
  return nil;
}

static void test_yw039_voice_key_interrupt_and_shortcut_guard(void)
{
  NSUserDefaults *ud = [NSUserDefaults standardUserDefaults];
  id savedPref = [ud objectForKey:YWMacVoiceKeyInterruptDefaultsKey];
  [ud removeObjectForKey:YWMacVoiceKeyInterruptDefaultsKey];

  t_mock_srv_st srv;
  memset(&srv, 0, sizeof(srv));
  srv.iListenFd = -1;
  atomic_init(&srv.iStop, 0);
  atomic_init(&srv.u8VoiceEnabled, 1u);
  atomic_init(&srv.iVoiceOverride, 1);
  atomic_init(&srv.iStopRespVoiceStateMode, 2);
  yw_mac_hotkey_st f18Hk = yw_mac_hotkey_default();
  f18Hk.u8Kind = YWMacHotkeyKindFKey;
  f18Hk.u16Keycode = YW_MAC_KEY_F18;
  f18Hk.u32ModMask = 0u;
  (void)yw_mac_hotkey_encode(&f18Hk, srv.au8HotkeyBlob);
  atomic_init(&srv.iHasCustomHotkey, 1);
  (void)snprintf(srv.acSockPath, sizeof(srv.acSockPath), "/tmp/yw_mac_yw039_%d.sock",
                 (int)getpid());
  (void)unlink(srv.acSockPath);

  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un addr;
  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  memcpy(addr.sun_path, srv.acSockPath, strlen(srv.acSockPath) + 1u);
  int okBind = (fd >= 0 && bind(fd, (const struct sockaddr *)&addr, (socklen_t)sizeof(addr)) == 0 &&
                listen(fd, 4) == 0);
  t_check("YW-039: mock server bind/listen", okBind != 0);
  if (!okBind)
  {
    if (fd >= 0)
    {
      close(fd);
    }
    if (savedPref != nil)
    {
      [ud setObject:savedPref forKey:YWMacVoiceKeyInterruptDefaultsKey];
    }
    return;
  }
  srv.iListenFd = fd;
  pthread_create(&srv.stTid, NULL, t_mock_srv_main, &srv);

  NSString *ep = [NSString stringWithUTF8String:srv.acSockPath];
  YWMacUdsClient *ipc = [[YWMacUdsClient alloc] initWithEndpoint:ep role:YW_CLIENT_ROLE_IME_SHELL];
  YWMacStatusPopover *pop = [[YWMacStatusPopover alloc] initWithClient:ipc installStatusItem:NO];
  [YiweiInputController setSharedImeClientForTesting:ipc];
  [YiweiInputController setSharedStatusPopoverForTesting:pop];
  [YiweiInputController setMicAuthStatusOverrideForTesting:@(AVAuthorizationStatusAuthorized)];
  [YiweiInputController setSecureInputOverrideForTesting:@NO];

  __block uint64_t fakeNow = 300000u;
  [YiweiInputController setMonoClockOverrideForTesting:^uint64_t {
    return fakeNow;
  }];

  /* 1. 默认值 YES + 设置窗「按键打断语音」开关与 NSUserDefaults 实时同步 */
  [pop refreshFromDaemon];
  NSView *swView = t_find_view_by_id(pop.settingsWindow.contentView, @"yw.voiceKeyInterruptSwitch");
  NSSwitch *keyIntSw = [swView isKindOfClass:[NSSwitch class]] ? (NSSwitch *)swView : nil;
  BOOL defaultOnOk = (yw_mac_voice_key_interrupt_enabled() && pop.voiceKeyInterruptEnabled &&
                      keyIntSw != nil && keyIntSw.state == NSControlStateValueOn);
  BOOL toggleOffOk = NO;
  BOOL toggleOnOk = NO;
  if (keyIntSw != nil)
  {
    keyIntSw.state = NSControlStateValueOff;
    [keyIntSw sendAction:keyIntSw.action to:keyIntSw.target];
    toggleOffOk = (!yw_mac_voice_key_interrupt_enabled() && !pop.voiceKeyInterruptEnabled &&
                   [ud objectForKey:YWMacVoiceKeyInterruptDefaultsKey] != nil &&
                   ![ud boolForKey:YWMacVoiceKeyInterruptDefaultsKey]);
    keyIntSw.state = NSControlStateValueOn;
    [keyIntSw sendAction:keyIntSw.action to:keyIntSw.target];
    toggleOnOk = (yw_mac_voice_key_interrupt_enabled() && pop.voiceKeyInterruptEnabled &&
                  [ud boolForKey:YWMacVoiceKeyInterruptDefaultsKey]);
  }
  t_check("YW-039-1: YWVoiceKeyInterrupt defaults YES and popover switch persists live",
          defaultOnOk && toggleOffOk && toggleOnOk);

  /* 2. IMKit 态：Cmd+C / Cmd+V / Cmd+Tab 绝不误打断语音（开关 YES/NO 均生效） */
  YWTestMockIMKClient *imkClient = [[YWTestMockIMKClient alloc] init];
  YiweiInputController *ctrl = [[YiweiInputController alloc] initWithServer:nil
                                                                   delegate:nil
                                                                     client:nil];
  [ctrl udsClient:ipc didChangeConfig:pop.snapshot];
  [ctrl activateServer:imkClient];
  fakeNow += 500u;
  [ctrl handleGlobalVoiceHotkeyPressed];
  fakeNow += 100u;
  [ctrl handleGlobalVoiceHotkeyReleased];
  int cancelBeforeCmd = atomic_load(&srv.iVoiceCancelCount);
  BOOL cmdCHandled =
      [ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_ANSI_C, NSEventModifierFlagCommand,
                                         @"c", NO)
                 client:imkClient];
  BOOL cmdVHandled =
      [ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_ANSI_V, NSEventModifierFlagCommand,
                                         @"v", NO)
                 client:imkClient];
  BOOL cmdTabHandled =
      [ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_Tab, NSEventModifierFlagCommand,
                                         @"\t", NO)
                 client:imkClient];
  BOOL ctrlCHandled =
      [ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_ANSI_C, NSEventModifierFlagControl,
                                         @"c", NO)
                 client:imkClient];
  t_check("YW-039-2: IMKit Cmd+C/Cmd+V/Cmd+Tab/Ctrl+C pass through without interrupting voice",
          !cmdCHandled && !cmdVHandled && !cmdTabHandled && !ctrlCHandled && ctrl.isVoiceActive &&
              atomic_load(&srv.iVoiceCancelCount) == cancelBeforeCmd);

  /* 3. IMKit 态开关 = NO（不打断模式）：按普通键不打断 REC/ASR 语音 */
  yw_mac_set_voice_key_interrupt_enabled(NO);
  int cancelBeforeNoInt = atomic_load(&srv.iVoiceCancelCount);
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_ANSI_A, 0, @"a", NO)
                   client:imkClient];
  BOOL noIntInRecOk =
      (ctrl.isVoiceActive && atomic_load(&srv.iVoiceCancelCount) == cancelBeforeNoInt);
  /* 切至 ASR 再按普通键仍不打断 */
  fakeNow += 500u;
  [ctrl handleGlobalVoiceHotkeyPressed];
  fakeNow += 50u;
  [ctrl handleGlobalVoiceHotkeyReleased];
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_ANSI_B, 0, @"b", NO)
                   client:imkClient];
  BOOL noIntInAsrOk = (ctrl.isVoiceActive && ctrl.isVoiceStopping &&
                       atomic_load(&srv.iVoiceCancelCount) == cancelBeforeNoInt);
  t_check("YW-039-3: IMKit switch=NO keeps REC and ASR alive on normal keyDown",
          noIntInRecOk && noIntInAsrOk);

  /* 4. IMKit 态开关 = YES（打断模式）：先保留已出流式文本，再取消后台语音并放行按键 */
  yw_mac_set_voice_key_interrupt_enabled(YES);
  [imkClient.buffer setString:@""];
  imkClient.insertCount = 0;
  YWMacVoiceEvent *asrPreview = [[YWMacVoiceEvent alloc] init];
  asrPreview.utterId = atomic_load(&srv.u64NextUtterId);
  asrPreview.state = YWMacVoiceStateAsr;
  asrPreview.rawText = @"先保留这段";
  [ctrl udsClient:ipc didReceiveVoiceEvent:asrPreview];
  int cancelBeforeYesInt = atomic_load(&srv.iVoiceCancelCount);
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_ANSI_A, 0, @"a", NO)
                   client:imkClient];
  t_check("YW-039-4: IMKit switch=YES preserves streaming text then cancels voice on normal key",
          !ctrl.isVoiceActive && !ctrl.isVoiceStopping &&
              atomic_load(&srv.iVoiceCancelCount) == cancelBeforeYesInt + 1 &&
              [imkClient.buffer containsString:@"先保留这段"]);
  [ctrl deactivateServer:imkClient];

  /* 5. 无框态：Cmd+C/V 不误打断，开关 NO 不打断，开关 YES 先保底交付流式文本再取消收起 */
  YWMacGlobalVoiceCoordinator *coord = [YWMacGlobalVoiceCoordinator sharedCoordinator];
  [coord resetFramelessState];
  [coord startWithClient:ipc popover:pop];
  coord.axEditableOverrideForTesting = @YES;
  coord.axTrustedOverrideForTesting = @YES;
  __block NSMutableArray<NSString *> *pastedTexts = [NSMutableArray array];
  coord.pasteInjectHandlerForTesting = ^(NSString *text) {
    [pastedTexts addObject:text];
  };

  fakeNow += 500u;
  [coord handleGlobalHotkeyTriggered];
  fakeNow += 100u;
  [coord handleGlobalHotkeyReleased];
  YWMacVoiceEvent *flPreview = [[YWMacVoiceEvent alloc] init];
  flPreview.utterId = coord.framelessUtterId;
  flPreview.state = YWMacVoiceStateRec;
  flPreview.rawText = @"无框流式保底";
  [coord udsClient:ipc didReceiveVoiceEvent:flPreview];

  /* 5a. Cmd+C / Cmd+V 不打断无框语音 */
  BOOL flCmdC = [coord handleFramelessKeyDownKeyCode:kVK_ANSI_C
                                               flags:NSEventModifierFlagCommand
                                            isRepeat:NO
                                          canSwallow:YES];
  BOOL flCmdV = [coord handleFramelessKeyDownKeyCode:kVK_ANSI_V
                                               flags:NSEventModifierFlagCommand
                                            isRepeat:NO
                                          canSwallow:YES];
  BOOL flCmdGuardOk = (!flCmdC && !flCmdV && coord.isFramelessActive && pastedTexts.count == 0);

  /* 5b. 开关 = NO：普通键不打断无框语音 */
  yw_mac_set_voice_key_interrupt_enabled(NO);
  BOOL flNoInt = [coord handleFramelessKeyDownKeyCode:kVK_ANSI_A
                                                flags:0
                                             isRepeat:NO
                                           canSwallow:YES];
  BOOL flNoIntOk = (!flNoInt && coord.isFramelessActive && pastedTexts.count == 0);

  /* 5c. 开关 = YES：普通键先保底交付流式文本再取消收起，并放行按键 */
  yw_mac_set_voice_key_interrupt_enabled(YES);
  int flCancelBefore = atomic_load(&srv.iVoiceCancelCount);
  BOOL flYesInt = [coord handleFramelessKeyDownKeyCode:kVK_ANSI_A
                                                 flags:0
                                              isRepeat:NO
                                            canSwallow:YES];
  BOOL flYesIntOk = (!flYesInt && !coord.isFramelessActive && !coord.isFramelessAwaitingFinal &&
                     atomic_load(&srv.iVoiceCancelCount) == flCancelBefore + 1 &&
                     pastedTexts.count == 1 && [pastedTexts[0] isEqualToString:@"无框流式保底"]);
  t_check("YW-039-5: Frameless guards Cmd+C/V, respects switch=NO, and switch=YES preserves text",
          flCmdGuardOk && flNoIntOk && flYesIntOk);

  [coord resetFramelessState];
  [coord suspendGlobalHotkey];
  coord.pasteInjectHandlerForTesting = nil;
  coord.axEditableOverrideForTesting = nil;
  coord.axTrustedOverrideForTesting = nil;
  [[YWMacVoiceWindow sharedWindow] hide];
  [YiweiInputController setMonoClockOverrideForTesting:nil];
  [YiweiInputController setSecureInputOverrideForTesting:nil];
  [YiweiInputController setMicAuthStatusOverrideForTesting:nil];
  [YiweiInputController setSharedStatusPopoverForTesting:nil];
  [YiweiInputController setSharedImeClientForTesting:nil];
  if (savedPref != nil)
  {
    [ud setObject:savedPref forKey:YWMacVoiceKeyInterruptDefaultsKey];
  }
  else
  {
    [ud removeObjectForKey:YWMacVoiceKeyInterruptDefaultsKey];
  }

  atomic_store(&srv.iStop, 1);
  pthread_join(srv.stTid, NULL);
  close(srv.iListenFd);
  (void)unlink(srv.acSockPath);
}

static void test_yw040_frameless_enter_swallow_and_asr_commit(void)
{
  t_mock_srv_st srv;
  memset(&srv, 0, sizeof(srv));
  srv.iListenFd = -1;
  atomic_init(&srv.iStop, 0);
  atomic_init(&srv.u8VoiceEnabled, 1u);
  atomic_init(&srv.iVoiceOverride, 1);
  atomic_init(&srv.iStopRespVoiceStateMode, 2);
  (void)snprintf(srv.acSockPath, sizeof(srv.acSockPath), "/tmp/yw_mac_yw040_%d.sock",
                 (int)getpid());
  (void)unlink(srv.acSockPath);

  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un addr;
  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  memcpy(addr.sun_path, srv.acSockPath, strlen(srv.acSockPath) + 1u);
  int okBind = (fd >= 0 && bind(fd, (const struct sockaddr *)&addr, (socklen_t)sizeof(addr)) == 0 &&
                listen(fd, 4) == 0);
  t_check("YW-040: mock server bind/listen", okBind != 0);
  if (!okBind)
  {
    if (fd >= 0)
    {
      close(fd);
    }
    return;
  }
  srv.iListenFd = fd;
  pthread_create(&srv.stTid, NULL, t_mock_srv_main, &srv);

  NSString *ep = [NSString stringWithUTF8String:srv.acSockPath];
  YWMacUdsClient *ipc = [[YWMacUdsClient alloc] initWithEndpoint:ep role:YW_CLIENT_ROLE_IME_SHELL];
  YWMacStatusPopover *pop = [[YWMacStatusPopover alloc] initWithClient:ipc installStatusItem:NO];
  [YiweiInputController setSharedImeClientForTesting:ipc];
  [YiweiInputController setSharedStatusPopoverForTesting:pop];
  [YiweiInputController setMicAuthStatusOverrideForTesting:@(AVAuthorizationStatusAuthorized)];
  [YiweiInputController setSecureInputOverrideForTesting:@NO];

  __block uint64_t fakeNow = 400000u;
  [YiweiInputController setMonoClockOverrideForTesting:^uint64_t {
    return fakeNow;
  }];

  YWMacGlobalVoiceCoordinator *coord = [YWMacGlobalVoiceCoordinator sharedCoordinator];
  [coord resetFramelessState];
  [coord startWithClient:ipc popover:pop];
  NSPasteboard *testPb = [NSPasteboard pasteboardWithUniqueName];
  coord.pasteboardForTesting = testPb;
  coord.axEditableOverrideForTesting = @YES;
  coord.axTrustedOverrideForTesting = @YES;

  __block NSMutableArray<NSString *> *opLog = [NSMutableArray array];
  coord.pasteInjectHandlerForTesting = ^(NSString *text) {
    [opLog addObject:[NSString stringWithFormat:@"paste:%@", text]];
  };
  coord.orbKeyEventHandlerForTesting = ^(uint16_t vk, uint64_t flags) {
    [opLog addObject:[NSString stringWithFormat:@"key:%u:%llu", (unsigned)vk,
                                                (unsigned long long)flags]];
  };

  /* 1. 空闲态 0 监听；开启无框可编辑录音后激活监听；Shift+Return / Cmd+Return 放行且不误停录 */
  BOOL idleZeroMon = !coord.isKeyMonitorActive;
  fakeNow += 500u;
  [coord handleGlobalHotkeyTriggered];
  fakeNow += 100u;
  [coord handleGlobalHotkeyReleased];
  BOOL activeMon = (coord.isFramelessActive && coord.isKeyMonitorActive);
  int stopBeforeModRet = atomic_load(&srv.iVoiceStopCount);
  BOOL shiftRetSwallowed = [coord handleFramelessKeyDownKeyCode:kVK_Return
                                                          flags:NSEventModifierFlagShift
                                                       isRepeat:NO
                                                     canSwallow:YES];
  BOOL cmdRetSwallowed = [coord handleFramelessKeyDownKeyCode:kVK_Return
                                                        flags:NSEventModifierFlagCommand
                                                     isRepeat:NO
                                                   canSwallow:YES];
  t_check("YW-040-1: idle has 0 monitor, active mounts monitor, Shift/Cmd+Return pass through",
          idleZeroMon && activeMon && !shiftRetSwallowed && !cmdRetSwallowed &&
              coord.isFramelessActive && atomic_load(&srv.iVoiceStopCount) == stopBeforeModRet);

  /* 2. 无框 REC 态按无修饰 Return：吞掉回车并停录进入 ASR，绝不透传误发半句话 */
  YWMacVoiceEvent *prevEv = [[YWMacVoiceEvent alloc] init];
  prevEv.utterId = coord.framelessUtterId;
  prevEv.state = YWMacVoiceStateRec;
  prevEv.rawText = @"先说完这半句";
  [coord udsClient:ipc didReceiveVoiceEvent:prevEv];

  int stopBeforeRet = atomic_load(&srv.iVoiceStopCount);
  BOOL recRetSwallowed = [coord handleFramelessKeyDownKeyCode:kVK_Return
                                                        flags:0
                                                     isRepeat:NO
                                                   canSwallow:YES];
  BOOL recRetRepeatSwallowed = [coord handleFramelessKeyDownKeyCode:kVK_Return
                                                              flags:0
                                                           isRepeat:YES
                                                         canSwallow:YES];
  t_check("YW-040-2: frameless REC swallows Return, enters ASR, keeps monitor, swallows repeat",
          recRetSwallowed && recRetRepeatSwallowed &&
              atomic_load(&srv.iVoiceStopCount) == stopBeforeRet + 1 && !coord.isFramelessActive &&
              coord.isFramelessAwaitingFinal && coord.isKeyMonitorActive && opLog.count == 0);

  /* 3. 无框 ASR 态有未落框流式文本时按 Return：吞原 0ms 回车 -> 先粘贴落字 -> 再补发 Return */
  int cancelBeforeAsrRet = atomic_load(&srv.iVoiceCancelCount);
  BOOL asrRetSwallowed = [coord handleFramelessKeyDownKeyCode:kVK_Return
                                                        flags:0
                                                     isRepeat:NO
                                                   canSwallow:YES];
  t_check("YW-040-3: frameless ASR with pending text pastes first then posts Return and cleans up",
          asrRetSwallowed && atomic_load(&srv.iVoiceCancelCount) == cancelBeforeAsrRet + 1 &&
              !coord.isFramelessActive && !coord.isFramelessAwaitingFinal &&
              !coord.isKeyMonitorActive && opLog.count == 2 &&
              [opLog[0] isEqualToString:@"paste:先说完这半句"] &&
              [opLog[1] isEqualToString:[NSString stringWithFormat:@"key:%u:0",
                                                                   (unsigned)kVK_Return]]);

  /* 4. 无框 ASR 态已无未落框文本时按 KeypadEnter：取消后台 ASR 并直接放行原回车 */
  [opLog removeAllObjects];
  fakeNow += 500u;
  [coord handleGlobalHotkeyTriggered];
  fakeNow += 100u;
  [coord handleGlobalHotkeyReleased];
  YWMacVoiceEvent *segDone = [[YWMacVoiceEvent alloc] init];
  segDone.utterId = coord.framelessUtterId;
  segDone.state = YWMacVoiceStateRec;
  segDone.finalText = @"已落框句子";
  [coord udsClient:ipc didReceiveVoiceEvent:segDone];
  BOOL recKpSwallowed = [coord handleFramelessKeyDownKeyCode:kVK_ANSI_KeypadEnter
                                                       flags:0
                                                    isRepeat:NO
                                                  canSwallow:YES];
  BOOL asrKpSwallowed = [coord handleFramelessKeyDownKeyCode:kVK_ANSI_KeypadEnter
                                                       flags:0
                                                    isRepeat:NO
                                                  canSwallow:YES];
  t_check("YW-040-4: frameless KeypadEnter swallows REC and passes through ASR when already pasted",
          recKpSwallowed && !asrKpSwallowed && !coord.isFramelessAwaitingFinal &&
              !coord.isKeyMonitorActive && opLog.count == 1 &&
              [opLog[0] isEqualToString:@"paste:已落框句子"]);

  /* 5. 无框非编辑态 + 无辅助功能权限降级安全不崩溃：ASR 按 Return 保底复制并放行 */
  [opLog removeAllObjects];
  coord.axEditableOverrideForTesting = @(4); /* YWMacAxFocusExplicitNonEditable */
  coord.axTrustedOverrideForTesting = @NO;
  __block NSString *copiedText = nil;
  coord.onCopyForTesting = ^(NSString *txt) {
    copiedText = txt;
  };
  fakeNow += 500u;
  [coord handleGlobalHotkeyTriggered];
  fakeNow += 100u;
  [coord handleGlobalHotkeyReleased];
  YWMacVoiceEvent *nonEdPrev = [[YWMacVoiceEvent alloc] init];
  nonEdPrev.utterId = coord.framelessUtterId;
  nonEdPrev.state = YWMacVoiceStateRec;
  nonEdPrev.rawText = @"无框非编辑保底文本";
  [coord udsClient:ipc didReceiveVoiceEvent:nonEdPrev];
  BOOL nonEdRecEnter = [coord handleFramelessKeyDownKeyCode:kVK_Return
                                                      flags:0
                                                   isRepeat:NO
                                                 canSwallow:NO];
  BOOL nonEdAsrEnter = [coord handleFramelessKeyDownKeyCode:kVK_Return
                                                      flags:0
                                                   isRepeat:NO
                                                 canSwallow:NO];
  t_check("YW-040-5: no-AX fallback safe & non-editable ASR Enter copies fallback text cleanly",
          nonEdRecEnter && !nonEdAsrEnter && !coord.isFramelessAwaitingFinal &&
              !coord.isKeyMonitorActive && [copiedText isEqualToString:@"无框非编辑保底文本"]);

  [coord resetFramelessState];
  [coord suspendGlobalHotkey];
  coord.pasteboardForTesting = nil;
  coord.onCopyForTesting = nil;
  coord.pasteInjectHandlerForTesting = nil;
  coord.orbKeyEventHandlerForTesting = nil;
  coord.axEditableOverrideForTesting = nil;
  coord.axTrustedOverrideForTesting = nil;
  [[YWMacVoiceWindow sharedWindow] hide];
  [YiweiInputController setMonoClockOverrideForTesting:nil];
  [YiweiInputController setSecureInputOverrideForTesting:nil];
  [YiweiInputController setMicAuthStatusOverrideForTesting:nil];
  [YiweiInputController setSharedStatusPopoverForTesting:nil];
  [YiweiInputController setSharedImeClientForTesting:nil];

  atomic_store(&srv.iStop, 1);
  pthread_join(srv.stTid, NULL);
  close(srv.iListenFd);
  (void)unlink(srv.acSockPath);
}

static NSView *t_find_view_by_identifier(NSView *root, NSString *identifier)
{
  if (root == nil || identifier.length == 0)
  {
    return nil;
  }
  if ([root.identifier isEqualToString:identifier])
  {
    return root;
  }
  for (NSView *sub in root.subviews)
  {
    NSView *found = t_find_view_by_identifier(sub, identifier);
    if (found != nil)
    {
      return found;
    }
  }
  return nil;
}

static NSScrollView *t_find_scroll_view(NSView *root)
{
  if (root == nil)
  {
    return nil;
  }
  if ([root isKindOfClass:[NSScrollView class]])
  {
    return (NSScrollView *)root;
  }
  for (NSView *sub in root.subviews)
  {
    NSScrollView *found = t_find_scroll_view(sub);
    if (found != nil)
    {
      return found;
    }
  }
  return nil;
}

static void test_yw035_hotword_drawer_full_scrollable_list(void)
{
  t_mock_srv_st srv;
  memset(&srv, 0, sizeof(srv));
  srv.iListenFd = -1;
  atomic_init(&srv.iStop, 0);
  atomic_init(&srv.iHangMode, 0);
  atomic_init(&srv.u8Lang, YWMacLangZH);
  atomic_init(&srv.iHotwordCount, 12);
  for (int i = 0; i < 12; i++)
  {
    (void)snprintf(srv.aacHotwords[i], sizeof(srv.aacHotwords[i]), "Hotword_%02d", i + 1);
  }
  (void)snprintf(srv.acSockPath, sizeof(srv.acSockPath), "/tmp/yw_mac_yw035_%d.sock", (int)getpid());
  (void)unlink(srv.acSockPath);

  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un addr;
  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  memcpy(addr.sun_path, srv.acSockPath, strlen(srv.acSockPath) + 1u);
  int okBind = (fd >= 0 && bind(fd, (const struct sockaddr *)&addr, (socklen_t)sizeof(addr)) == 0 &&
                listen(fd, 4) == 0);
  t_check("YW-035: mock server bind/listen", okBind != 0);
  if (!okBind)
  {
    if (fd >= 0)
    {
      close(fd);
    }
    return;
  }
  srv.iListenFd = fd;
  pthread_create(&srv.stTid, NULL, t_mock_srv_main, &srv);

  NSString *ep = [NSString stringWithUTF8String:srv.acSockPath];
  YWMacUdsClient *client = [[YWMacUdsClient alloc] initWithEndpoint:ep
                                                               role:YW_CLIENT_ROLE_TRAY_PANEL];
  YWMacStatusPopover *pop = [[YWMacStatusPopover alloc] initWithClient:client installStatusItem:NO];
  [pop showSettingsWindowExpanded:NO focusHotwordInput:YES];

  NSView *root = pop.settingsWindow.contentView;
  BOOL all12Rendered = (pop.hotwords.count == 12u);
  for (NSUInteger i = 0u; i < 12u && all12Rendered; i++)
  {
    NSString *lblId = [NSString stringWithFormat:@"yw.hotwordItem.%lu", (unsigned long)i];
    NSString *delId = [NSString stringWithFormat:@"yw.hotwordDelete.%lu", (unsigned long)i];
    NSView *lblV = t_find_view_by_identifier(root, lblId);
    NSView *delV = t_find_view_by_identifier(root, delId);
    if (![lblV isKindOfClass:[NSTextField class]] || ![delV isKindOfClass:[NSButton class]])
    {
      all12Rendered = NO;
    }
  }
  NSScrollView *sv = t_find_scroll_view(root);
  BOOL scrollableOk = (sv != nil && sv.hasVerticalScroller && sv.documentView != nil &&
                       sv.documentView.isFlipped && sv.documentView.frame.size.height > 620.0);
  t_check("YW-035-1: renders all 12 hotwords (>8) inside flipped vertical NSScrollView",
          all12Rendered && scrollableOk);

  /* 删除第 12 条（索引 11，旧 8 条上限下不可达） */
  NSButton *del11 = (NSButton *)t_find_view_by_identifier(root, @"yw.hotwordDelete.11");
  if ([del11 isKindOfClass:[NSButton class]])
  {
    [del11 performClick:nil];
  }
  NSView *afterRoot = pop.settingsWindow.contentView;
  BOOL deleted12th = (pop.hotwords.count == 11u &&
                      t_find_view_by_identifier(afterRoot, @"yw.hotwordItem.10") != nil &&
                      t_find_view_by_identifier(afterRoot, @"yw.hotwordItem.11") == nil);
  t_check("YW-035-2: deleting item beyond index 8 removes it cleanly and refreshes list",
          deleted12th);

  [pop closeSettingsWindow];
  atomic_store(&srv.iStop, 1);
  pthread_join(srv.stTid, NULL);
  close(srv.iListenFd);
  (void)unlink(srv.acSockPath);
}

static void test_yw042_copy_fallback_tail16_and_warn_duration(void)
{
  /* 1. 末 16 字按字素安全截断（中文 / 多字节 / Emoji 代理对不劈半 / 换行压平） */
  t_check("YW-042-1: tail preview keeps <=16 chars unchanged and flattens newlines",
          [yw_mac_tail_preview_text(@"短句\r\n第二行", 16u) isEqualToString:@"短句 第二行"] &&
              [yw_mac_tail_preview_text(@"一二三四五六七八九十十一十二十三", 16u)
                  isEqualToString:@"一二三四五六七八九十十一十二十三"]);

  NSString *longZh = @"前面多余的话一二三四五六七八九十甲乙丙丁戊己";
  NSString *clampedZh = yw_mac_tail_preview_text(longZh, 16u);
  t_check("YW-042-2: tail preview clamps >16 Chinese chars to ellipsis + last 16 chars",
          [clampedZh isEqualToString:@"…一二三四五六七八九十甲乙丙丁戊己"]);

  /* 18 个 Emoji（每个占 2 个 UTF-16 单元 / 4 字节 UTF-8）：截断后必须为 … + 末 16 个完整 Emoji */
  NSString *emoji18 = @"😀😁😂😃😄😅😆😇😈😉😊😋😌😍😎😏😐😑";
  NSString *clampedEmoji = yw_mac_tail_preview_text(emoji18, 16u);
  t_check("YW-042-3: tail preview never splits UTF-16 surrogate pairs / 4-byte UTF-8 emoji",
          [clampedEmoji isEqualToString:@"…😂😃😄😅😆😇😈😉😊😋😌😍😎😏😐😑"]);

  /* 2. 复制兜底卡片：展示末 16 字预览 + 点击重复制 + 自动收起 2.5s */
  YWMacVoiceWindow *vw = [YWMacVoiceWindow sharedWindow];
  [YWMacVoiceWindow setPersistAnchorForTesting:NO];
  [vw resetAnchorForTesting];
  NSPasteboard *pb = [NSPasteboard pasteboardWithUniqueName];
  __block int copyCount = 0;
  __block NSString *lastCopied = nil;
  [vw showCopyableResult:longZh
                   caret:NSZeroRect
              pasteboard:pb
                  onCopy:^(NSString *txt) {
                    copyCount++;
                    lastCopied = [txt copy];
                  }];
  BOOL initOk = (vw.isVisible && vw.isCopyableMode && vw.voiceView.copiedFeedback &&
                 [vw.voiceView.renderedBubbleText isEqualToString:@"…一二三四五六七八九十甲乙丙丁戊己"] &&
                 fabs(vw.pendingAutoHideDurationSec - 2.5) < 0.01 && copyCount == 1 &&
                 [lastCopied isEqualToString:longZh] &&
                 [[pb stringForType:NSPasteboardTypeString] isEqualToString:longZh]);
  /* 清空剪贴板后模拟点击卡片：必须重新写入完整原文并重置 2.5s 自动收起 */
  [pb clearContents];
  NSEvent *clickEv = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
                                        location:NSMakePoint(16.0, 16.0)
                                   modifierFlags:0
                                       timestamp:0.0
                                    windowNumber:0
                                         context:nil
                                     eventNumber:0
                                      clickCount:1
                                        pressure:1.0];
  [vw.voiceView mouseDown:clickEv];
  BOOL recopyOk = (copyCount == 2 && [[pb stringForType:NSPasteboardTypeString] isEqualToString:longZh] &&
                   vw.isCopyableMode && vw.voiceView.copiedFeedback &&
                   fabs(vw.pendingAutoHideDurationSec - 2.5) < 0.01);
  t_check("YW-042-4: copyable card shows tail-16, re-copies full text on click, auto-hides in 2.5s",
          initOk && recopyOk);

  /* 3. WARN 气泡默认与统一自动收起均为 2.5s，且完整保留告警文案 */
  [vw showTemporaryWarning:@"需要麦克风权限，请在系统设置中允许「一苇」访问麦克风"
                     caret:NSZeroRect
               durationSec:0.0];
  t_check("YW-042-5: WARN bubble defaults to 2.5s auto-hide and preserves full warning message",
          vw.isVisible && !vw.isCopyableMode && fabs(vw.pendingAutoHideDurationSec - 2.5) < 0.01 &&
              [vw.voiceView.renderedBubbleText
                  isEqualToString:@"需要麦克风权限，请在系统设置中允许「一苇」访问麦克风"]);
  [vw hide];
}

static void test_yw043_asr_hotkey_and_orb_keep_partial(void)
{
  t_mock_srv_st srv;
  memset(&srv, 0, sizeof(srv));
  srv.iListenFd = -1;
  atomic_init(&srv.iStop, 0);
  atomic_init(&srv.iHangMode, 0);
  atomic_init(&srv.u8Lang, YWMacLangZH);
  atomic_init(&srv.iStopRespVoiceStateMode, 2); /* VOICE_STOP 返回 ASR 态 */
  (void)snprintf(srv.acSockPath, sizeof(srv.acSockPath), "/tmp/yw_mac_yw043_%d.sock", (int)getpid());
  (void)unlink(srv.acSockPath);

  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un addr;
  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  memcpy(addr.sun_path, srv.acSockPath, strlen(srv.acSockPath) + 1u);
  int okBind = (fd >= 0 && bind(fd, (const struct sockaddr *)&addr, (socklen_t)sizeof(addr)) == 0 &&
                listen(fd, 4) == 0);
  t_check("YW-043: mock server bind/listen", okBind != 0);
  if (!okBind)
  {
    if (fd >= 0)
    {
      close(fd);
    }
    return;
  }
  srv.iListenFd = fd;
  pthread_create(&srv.stTid, NULL, t_mock_srv_main, &srv);

  NSString *ep = [NSString stringWithUTF8String:srv.acSockPath];
  YWMacUdsClient *ipc = [[YWMacUdsClient alloc] initWithEndpoint:ep role:YW_CLIENT_ROLE_IME_SHELL];
  YWMacStatusPopover *pop = [[YWMacStatusPopover alloc] initWithClient:ipc installStatusItem:NO];
  yw_mac_hotkey_st f18 = yw_mac_hotkey_default();
  f18.u8Kind = YWMacHotkeyKindFKey;
  f18.u16Keycode = YW_MAC_KEY_F18;
  f18.u32ModMask = 0u;
  (void)[ipc updateVoiceHotkey:f18 outStatus:NULL];
  [pop refreshFromDaemon];

  __block uint64_t fakeNowMs = 500000u;
  [YiweiInputController setSharedImeClientForTesting:ipc];
  [YiweiInputController setSharedStatusPopoverForTesting:pop];
  [YiweiInputController setSecureInputOverrideForTesting:@NO];
  [YiweiInputController setMicAuthStatusOverrideForTesting:@(AVAuthorizationStatusAuthorized)];
  [YiweiInputController setMonoClockOverrideForTesting:^uint64_t {
    return fakeNowMs;
  }];

  YWMacGlobalVoiceCoordinator *coord = [YWMacGlobalVoiceCoordinator sharedCoordinator];
  [coord startWithClient:ipc popover:pop];
  YWMacSettingsSnapshot *snap = [[YWMacSettingsSnapshot alloc] init];
  snap.voiceEnabled = YES;
  snap.voiceFloatBtn = YES;
  snap.voiceHotkey = f18;
  [coord syncHotkeyFromSnapshot:snap];

  YWMacVoiceWindow *vw = [YWMacVoiceWindow sharedWindow];
  [YWMacVoiceWindow setPersistAnchorForTesting:NO];
  [vw resetAnchorForTesting];
  YWMacFloatOrbWindow *orb = [YWMacFloatOrbWindow sharedWindow];
  [YWMacFloatOrbWindow setPersistAnchorForTesting:NO];

  NSPasteboard *pb = [NSPasteboard pasteboardWithUniqueName];
  __block NSString *copiedText = nil;
  __block NSMutableArray<NSString *> *pastedTexts = [NSMutableArray array];
  coord.pasteboardForTesting = pb;
  coord.onCopyForTesting = ^(NSString *txt) {
    copiedText = [txt copy];
  };
  coord.pasteInjectHandlerForTesting = ^(NSString *txt) {
    [pastedTexts addObject:txt];
  };

  /* 1. 无框可编辑 ASR 态再按热键 -> 保底粘贴流式文字再取消收起 */
  coord.axEditableOverrideForTesting = @YES;
  coord.axTrustedOverrideForTesting = @YES;
  [pastedTexts removeAllObjects];
  fakeNowMs = 501000u;
  [coord handleGlobalHotkeyTriggered];
  fakeNowMs = 501060u;
  [coord handleGlobalHotkeyReleased];
  uint64_t uid1 = coord.framelessUtterId;
  YWMacVoiceEvent *ev1 = [[YWMacVoiceEvent alloc] init];
  ev1.utterId = uid1;
  ev1.state = YWMacVoiceStateRec;
  ev1.rawText = @"无框编辑流式保底";
  [coord udsClient:ipc didReceiveVoiceEvent:ev1];
  fakeNowMs = 501500u;
  [coord handleGlobalHotkeyTriggered]; /* 停录进 ASR */
  int cancelBefore1 = atomic_load(&srv.iVoiceCancelCount);
  fakeNowMs = 502000u;
  [coord handleGlobalHotkeyTriggered]; /* ASR 再按热键 -> 保底落框 */
  t_check("YW-043-1: frameless editable ASR hotkey pastes partial text then cancels",
          !coord.isFramelessActive && !coord.isFramelessAwaitingFinal &&
              pastedTexts.count == 1u && [pastedTexts[0] isEqualToString:@"无框编辑流式保底"] &&
              atomic_load(&srv.iVoiceCancelCount) == cancelBefore1 + 1);

  /* 2. 无框非编辑 ASR 态再按热键 -> 走 YW-042 剪贴板复制兜底（末 16 字卡片 2.5s） */
  coord.axEditableOverrideForTesting = @NO;
  copiedText = nil;
  [pb clearContents];
  fakeNowMs = 503000u;
  [coord handleGlobalHotkeyTriggered];
  fakeNowMs = 503060u;
  [coord handleGlobalHotkeyReleased];
  uint64_t uid2 = coord.framelessUtterId;
  YWMacVoiceEvent *ev2 = [[YWMacVoiceEvent alloc] init];
  ev2.utterId = uid2;
  ev2.state = YWMacVoiceStateRec;
  ev2.rawText = @"无框失焦热键保底文案";
  [coord udsClient:ipc didReceiveVoiceEvent:ev2];
  fakeNowMs = 503500u;
  [coord handleGlobalHotkeyTriggered]; /* 停录进 ASR */
  fakeNowMs = 504000u;
  [coord handleGlobalHotkeyTriggered]; /* ASR 再按热键 -> 复制兜底 */
  t_check("YW-043-2: frameless non-editable ASR hotkey copies partial via YW-042 card",
          !coord.isFramelessAwaitingFinal && [copiedText isEqualToString:@"无框失焦热键保底文案"] &&
              [[pb stringForType:NSPasteboardTypeString] isEqualToString:@"无框失焦热键保底文案"] &&
              vw.isVisible && vw.isCopyableMode && fabs(vw.pendingAutoHideDurationSec - 2.5) < 0.01);
  [vw hide];

  /* 3. 无框 ASR 态点击悬浮球主球 -> 保底复制不丢稿 */
  copiedText = nil;
  [pb clearContents];
  fakeNowMs = 505000u;
  [orb.orbView simulateMainOrbClick]; /* 开始无框录音 */
  uint64_t uid3 = coord.framelessUtterId;
  YWMacVoiceEvent *ev3 = [[YWMacVoiceEvent alloc] init];
  ev3.utterId = uid3;
  ev3.state = YWMacVoiceStateRec;
  ev3.rawText = @"悬浮球无框保底文案";
  [coord udsClient:ipc didReceiveVoiceEvent:ev3];
  fakeNowMs = 505500u;
  [orb.orbView simulateMainOrbClick]; /* 停录进 ASR */
  fakeNowMs = 505650u;                /* 即使仅间隔 150ms 点击主球也立即生效 */
  [orb.orbView simulateMainOrbClick]; /* ASR 点击主球 -> 复制兜底 */
  t_check("YW-043-3: frameless ASR floating orb tap copies partial text cleanly",
          !coord.isFramelessAwaitingFinal && [copiedText isEqualToString:@"悬浮球无框保底文案"] &&
              vw.isVisible && vw.isCopyableMode);
  [vw hide];

  /* 4. IMKit 态由服务端推入 ASR（未走本地 voiceStop）-> 再按热键与点悬浮球均保底落框 */
  YWTestMockIMKClient *mockClient = [[YWTestMockIMKClient alloc] init];
  mockClient.selectedRangeValue = NSMakeRange(0u, 0u);
  mockClient.emptyCaretForTesting = NO;
  coord.axEditableOverrideForTesting = @YES;
  YiweiInputController *ctrl = [[YiweiInputController alloc] initWithServer:nil
                                                                   delegate:nil
                                                                     client:nil];
  [ctrl udsClient:ipc didChangeConfig:snap];
  [ctrl activateServer:mockClient];

  fakeNowMs = 507000u;
  [ctrl handleGlobalVoiceHotkeyPressed];
  fakeNowMs = 507060u;
  [ctrl handleGlobalVoiceHotkeyReleased];
  uint64_t uid4 = atomic_load(&srv.u64NextUtterId);
  YWMacVoiceEvent *ev4 = [[YWMacVoiceEvent alloc] init];
  ev4.utterId = uid4;
  ev4.state = YWMacVoiceStateAsr;
  ev4.rawText = @"IMKit服务端转写保底";
  [ctrl udsClient:ipc didReceiveVoiceEvent:ev4];
  BOOL imkAsrFlagSet = ctrl.isVoiceStopping;
  fakeNowMs = 507500u;
  [ctrl handleGlobalVoiceHotkeyPressed];
  t_check("YW-043-4: IMKit server-pushed ASR hotkey commits partial text and cancels",
          imkAsrFlagSet && !ctrl.isVoiceActive && !ctrl.isVoiceStopping &&
              [mockClient.buffer isEqualToString:@"IMKit服务端转写保底"]);

  /* 5. IMKit ASR 态点击悬浮球主球 -> 保底落框 */
  [mockClient.buffer setString:@""];
  fakeNowMs = 508000u;
  [orb.orbView simulateMainOrbClick]; /* IMKit 开录 */
  uint64_t uid5 = atomic_load(&srv.u64NextUtterId);
  YWMacVoiceEvent *ev5 = [[YWMacVoiceEvent alloc] init];
  ev5.utterId = uid5;
  ev5.state = YWMacVoiceStateRec;
  ev5.rawText = @"悬浮球IMKit保底";
  [ctrl udsClient:ipc didReceiveVoiceEvent:ev5];
  fakeNowMs = 508500u;
  [orb.orbView simulateMainOrbClick]; /* 停录进 ASR */
  fakeNowMs = 508650u;
  [orb.orbView simulateMainOrbClick]; /* ASR 点击主球 -> 保底落框 */
  t_check("YW-043-5: IMKit ASR floating orb tap commits partial text without loss",
          !ctrl.isVoiceActive && !ctrl.isVoiceStopping &&
              [mockClient.buffer isEqualToString:@"悬浮球IMKit保底"]);

  [ctrl deactivateServer:mockClient];
  [orb resetForTesting];
  [coord resetFramelessState];
  [coord suspendGlobalHotkey];
  coord.pasteboardForTesting = nil;
  coord.onCopyForTesting = nil;
  coord.pasteInjectHandlerForTesting = nil;
  coord.axEditableOverrideForTesting = nil;
  coord.axTrustedOverrideForTesting = nil;
  [vw hide];
  [YiweiInputController setMonoClockOverrideForTesting:nil];
  [YiweiInputController setSecureInputOverrideForTesting:nil];
  [YiweiInputController setMicAuthStatusOverrideForTesting:nil];
  [YiweiInputController setSharedStatusPopoverForTesting:nil];
  [YiweiInputController setSharedImeClientForTesting:nil];

  atomic_store(&srv.iStop, 1);
  pthread_join(srv.stTid, NULL);
  close(srv.iListenFd);
  (void)unlink(srv.acSockPath);
}

static void test_yw045_single_mod_delayed_start_and_mid_sentence_punct(void)
{
  /* 1. 句中插话后继标点集合对齐 Win：中英文逗号、中文顿号、中英文分号均去尾句号 */
  t_check("YW-045-1: mid-sentence following char includes , / ， / 、 / ; / ；",
          yw_mac_is_mid_sentence_following_char(',') &&
              yw_mac_is_mid_sentence_following_char(0xFF0C) && /* ， */
              yw_mac_is_mid_sentence_following_char(0x3001) && /* 、 */
              yw_mac_is_mid_sentence_following_char(';') &&
              yw_mac_is_mid_sentence_following_char(0xFF1B) && /* ； */
              !yw_mac_is_mid_sentence_following_char('.') &&
              !yw_mac_is_mid_sentence_following_char(0x3002) && /* 。 */
              !yw_mac_is_mid_sentence_following_char(0xFF01) && /* ！ */
              !yw_mac_is_mid_sentence_following_char(0xFF1F) && /* ？ */
              [yw_mac_apply_mid_sentence_trim(@"插话内容。",
                                              yw_mac_is_mid_sentence_following_char(0xFF0C))
                  isEqualToString:@"插话内容"]);

  t_mock_srv_st srv;
  memset(&srv, 0, sizeof(srv));
  srv.iListenFd = -1;
  atomic_init(&srv.iStop, 0);
  atomic_init(&srv.iHangMode, 0);
  atomic_init(&srv.u8Lang, YWMacLangZH);
  atomic_init(&srv.iStopRespVoiceStateMode, 2);
  (void)snprintf(srv.acSockPath, sizeof(srv.acSockPath), "/tmp/yw_mac_yw045_%d.sock", (int)getpid());
  (void)unlink(srv.acSockPath);

  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un addr;
  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  memcpy(addr.sun_path, srv.acSockPath, strlen(srv.acSockPath) + 1u);
  int okBind = (fd >= 0 && bind(fd, (const struct sockaddr *)&addr, (socklen_t)sizeof(addr)) == 0 &&
                listen(fd, 4) == 0);
  t_check("YW-045: mock server bind/listen", okBind != 0);
  if (!okBind)
  {
    if (fd >= 0)
    {
      close(fd);
    }
    return;
  }
  srv.iListenFd = fd;
  pthread_create(&srv.stTid, NULL, t_mock_srv_main, &srv);

  NSString *ep = [NSString stringWithUTF8String:srv.acSockPath];
  YWMacUdsClient *ipc = [[YWMacUdsClient alloc] initWithEndpoint:ep role:YW_CLIENT_ROLE_IME_SHELL];
  YWMacStatusPopover *pop = [[YWMacStatusPopover alloc] initWithClient:ipc installStatusItem:NO];
  yw_mac_hotkey_st raltHk = yw_mac_hotkey_default(); /* SingleMod RALT, holdMin=250, dtap=350 */
  (void)[ipc updateVoiceHotkey:raltHk outStatus:NULL];
  [pop refreshFromDaemon];

  __block uint64_t fakeNowMs = 600000u;
  [YiweiInputController setSharedImeClientForTesting:ipc];
  [YiweiInputController setSharedStatusPopoverForTesting:pop];
  [YiweiInputController setSecureInputOverrideForTesting:@NO];
  [YiweiInputController setMicAuthStatusOverrideForTesting:@(AVAuthorizationStatusAuthorized)];
  [YiweiInputController setMonoClockOverrideForTesting:^uint64_t {
    return fakeNowMs;
  }];

  YWMacVoiceWindow *vw = [YWMacVoiceWindow sharedWindow];
  [YWMacVoiceWindow setPersistAnchorForTesting:NO];
  [vw resetAnchorForTesting];
  [vw hide];

  YWMacGlobalVoiceCoordinator *coord = [YWMacGlobalVoiceCoordinator sharedCoordinator];
  [coord startWithClient:ipc popover:pop];
  YWMacSettingsSnapshot *modSnap = [[YWMacSettingsSnapshot alloc] init];
  modSnap.voiceEnabled = YES;
  modSnap.voiceFloatBtn = NO;
  modSnap.voiceHotkey = raltHk;
  [coord syncHotkeyFromSnapshot:modSnap];
  coord.axEditableOverrideForTesting = @NO;

  /* 2. 无框/英文态挂载全局单修饰监听；短按 <250ms 零起录、零胶囊闪烁 */
  int starts0 = atomic_load(&srv.iVoiceStartCount);
  fakeNowMs = 601000u;
  [coord handleGlobalFlagsChangedKeyCode:kVK_RightOption flags:NSEventModifierFlagOption];
  BOOL noImmediateFlash = (atomic_load(&srv.iVoiceStartCount) == starts0 &&
                           !coord.isFramelessActive && !vw.isVisible);
  fakeNowMs = 601080u;
  [coord handleGlobalFlagsChangedKeyCode:kVK_RightOption flags:0];
  t_check("YW-045-2: frameless single-mod short tap <250ms triggers 0 voiceStart and 0 capsule flash",
          coord.isSingleModMonitorActive && noImmediateFlash &&
              atomic_load(&srv.iVoiceStartCount) == starts0 && !coord.isFramelessActive &&
              !vw.isVisible);

  /* 3. 无框单修饰双击 (<350ms) 进入免提，再按停录 */
  fakeNowMs = 601220u;
  [coord handleGlobalFlagsChangedKeyCode:kVK_RightOption flags:NSEventModifierFlagOption];
  fakeNowMs = 601280u;
  [coord handleGlobalFlagsChangedKeyCode:kVK_RightOption flags:0];
  BOOL flDoubleTapStarted =
      (atomic_load(&srv.iVoiceStartCount) == starts0 + 1 && coord.isFramelessActive && vw.isVisible);
  int stopsBeforeDtap = atomic_load(&srv.iVoiceStopCount);
  fakeNowMs = 602000u;
  [coord handleGlobalFlagsChangedKeyCode:kVK_RightOption flags:NSEventModifierFlagOption];
  fakeNowMs = 602060u;
  [coord handleGlobalFlagsChangedKeyCode:kVK_RightOption flags:0];
  t_check("YW-045-3: frameless single-mod double-tap locks hands-free and next press stops to ASR",
          flDoubleTapStarted && !coord.isFramelessActive && coord.isFramelessAwaitingFinal &&
              atomic_load(&srv.iVoiceStopCount) == stopsBeforeDtap + 1);
  [coord resetFramelessState];
  [vw hide];

  /* 4. 无框单修饰按住满 250ms 延迟起录，松开停录；期间按其他键置脏绝不误录 */
  int startsHold = atomic_load(&srv.iVoiceStartCount);
  fakeNowMs = 605000u;
  [coord handleGlobalFlagsChangedKeyCode:kVK_RightOption flags:NSEventModifierFlagOption];
  fakeNowMs = 605150u;
  BOOL earlyPoll = [coord pollSingleModHoldIfDue];
  fakeNowMs = 605260u;
  BOOL duePoll = [coord pollSingleModHoldIfDue];
  BOOL holdStartedOk = (!earlyPoll && duePoll && coord.isFramelessActive &&
                        atomic_load(&srv.iVoiceStartCount) == startsHold + 1);
  int stopsBeforeRel = atomic_load(&srv.iVoiceStopCount);
  fakeNowMs = 605600u;
  [coord handleGlobalFlagsChangedKeyCode:kVK_RightOption flags:0];
  BOOL relStoppedOk = (!coord.isFramelessActive && coord.isFramelessAwaitingFinal &&
                       atomic_load(&srv.iVoiceStopCount) == stopsBeforeRel + 1);
  [coord resetFramelessState];
  [vw hide];

  /* 置脏保护：按住右 Option 期间按下其他键 -> 到 300ms 也不起录 */
  int startsDirty = atomic_load(&srv.iVoiceStartCount);
  fakeNowMs = 607000u;
  [coord handleGlobalFlagsChangedKeyCode:kVK_RightOption flags:NSEventModifierFlagOption];
  fakeNowMs = 607060u;
  [coord handleGlobalSingleModTaintKeyDown];
  fakeNowMs = 607320u;
  BOOL dirtyPoll = [coord pollSingleModHoldIfDue];
  [coord handleGlobalFlagsChangedKeyCode:kVK_RightOption flags:0];
  t_check("YW-045-4: frameless single-mod hold >=250ms starts/stops cleanly & taint key aborts start",
          holdStartedOk && relStoppedOk && !dirtyPoll &&
              atomic_load(&srv.iVoiceStartCount) == startsDirty && !coord.isFramelessActive);

  /* 5. IMKit 态单修饰延迟起录 + 组合键脏标记保护 */
  YWTestMockIMKClient *mockClient = [[YWTestMockIMKClient alloc] init];
  mockClient.selectedRangeValue = NSMakeRange(0u, 0u);
  mockClient.emptyCaretForTesting = NO;
  YiweiInputController *ctrl = [[YiweiInputController alloc] initWithServer:nil
                                                                   delegate:nil
                                                                     client:nil];
  [ctrl udsClient:ipc didChangeConfig:modSnap];
  [ctrl activateServer:mockClient];
  int startsImk = atomic_load(&srv.iVoiceStartCount);
  fakeNowMs = 610000u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_RightOption,
                                           NSEventModifierFlagOption, @"", NO)
                   client:mockClient];
  fakeNowMs = 610120u;
  BOOL imkEarly = [ctrl pollSingleModHoldIfDue];
  fakeNowMs = 610260u;
  BOOL imkDue = [ctrl pollSingleModHoldIfDue];
  BOOL imkHoldStarted = (!imkEarly && imkDue && ctrl.isVoiceActive && !ctrl.isVoiceHandsFree &&
                         atomic_load(&srv.iVoiceStartCount) == startsImk + 1);
  fakeNowMs = 610500u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_RightOption, 0, @"", NO)
                   client:mockClient];
  BOOL imkRelStopped = (ctrl.isVoiceStopping && !ctrl.isVoiceHandsFree);
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_Escape, 0, @"", NO)
                   client:mockClient];

  /* IMKit 脏标记保护 */
  int startsImkDirty = atomic_load(&srv.iVoiceStartCount);
  fakeNowMs = 612000u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_RightOption,
                                           NSEventModifierFlagOption, @"", NO)
                   client:mockClient];
  fakeNowMs = 612050u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_ANSI_A,
                                           NSEventModifierFlagOption, @"a", NO)
                   client:mockClient];
  fakeNowMs = 612300u;
  BOOL imkDirtyPoll = [ctrl pollSingleModHoldIfDue];
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_RightOption, 0, @"", NO)
                   client:mockClient];
  t_check("YW-045-5: IMKit single-mod delayed hold >=250ms starts/stops & combo key taints cleanly",
          imkHoldStarted && imkRelStopped && !imkDirtyPoll &&
              atomic_load(&srv.iVoiceStartCount) == startsImkDirty && !ctrl.isVoiceActive);

  /* 5b. 无框单修饰录音/等待终稿期间切入 IMKit：IMKit 单修饰入口必须让权，绝不竞争起录 */
  [ctrl deactivateServer:mockClient];
  [coord resetFramelessState];
  [vw hide];
  coord.axEditableOverrideForTesting = @(4); /* YWMacAxFocusExplicitNonEditable */
  int startsYield = atomic_load(&srv.iVoiceStartCount);
  fakeNowMs = 615000u;
  [coord handleGlobalFlagsChangedKeyCode:kVK_RightOption flags:NSEventModifierFlagOption];
  fakeNowMs = 615060u;
  [coord handleGlobalFlagsChangedKeyCode:kVK_RightOption flags:0];
  fakeNowMs = 615180u;
  [coord handleGlobalFlagsChangedKeyCode:kVK_RightOption flags:NSEventModifierFlagOption];
  fakeNowMs = 615240u;
  [coord handleGlobalFlagsChangedKeyCode:kVK_RightOption flags:0];
  BOOL flActiveBeforeSwitch =
      (coord.isFramelessActive && atomic_load(&srv.iVoiceStartCount) == startsYield + 1);
  [ctrl activateServer:mockClient];
  fakeNowMs = 616000u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_RightOption,
                                           NSEventModifierFlagOption, @"", NO)
                   client:mockClient];
  fakeNowMs = 616300u;
  BOOL imkYieldActivePoll = [ctrl pollSingleModHoldIfDue];
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_RightOption, 0, @"", NO)
                   client:mockClient];
  BOOL yieldWhileActiveOk =
      (flActiveBeforeSwitch && !imkYieldActivePoll && !ctrl.isVoiceActive &&
       coord.isFramelessActive && atomic_load(&srv.iVoiceStartCount) == startsYield + 1);
  fakeNowMs = 617000u;
  [coord handleGlobalFlagsChangedKeyCode:kVK_RightOption flags:NSEventModifierFlagOption];
  fakeNowMs = 617060u;
  [coord handleGlobalFlagsChangedKeyCode:kVK_RightOption flags:0];
  BOOL awaitingFinalNow = (!coord.isFramelessActive && coord.isFramelessAwaitingFinal);
  fakeNowMs = 617500u;
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_RightOption,
                                           NSEventModifierFlagOption, @"", NO)
                   client:mockClient];
  fakeNowMs = 617800u;
  BOOL imkYieldAwaitingPoll = [ctrl pollSingleModHoldIfDue];
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_RightOption, 0, @"", NO)
                   client:mockClient];
  t_check("YW-045-5b: IMKit yields single-mod hotkey & hold poll while frameless active or "
          "awaiting final",
          yieldWhileActiveOk && awaitingFinalNow && !imkYieldAwaitingPoll && !ctrl.isVoiceActive &&
              coord.isFramelessAwaitingFinal &&
              atomic_load(&srv.iVoiceStartCount) == startsYield + 1);

  [ctrl deactivateServer:mockClient];
  [coord resetFramelessState];
  [coord suspendGlobalHotkey];
  t_check("YW-045-6: suspendGlobalHotkey removes single-mod global monitor cleanly",
          !coord.isSingleModMonitorActive);
  coord.axEditableOverrideForTesting = nil;
  [vw hide];
  [YiweiInputController setMonoClockOverrideForTesting:nil];
  [YiweiInputController setSecureInputOverrideForTesting:nil];
  [YiweiInputController setMicAuthStatusOverrideForTesting:nil];
  [YiweiInputController setSharedStatusPopoverForTesting:nil];
  [YiweiInputController setSharedImeClientForTesting:nil];

  atomic_store(&srv.iStop, 1);
  pthread_join(srv.stTid, NULL);
  close(srv.iListenFd);
  (void)unlink(srv.acSockPath);
}

static void test_yw048_external_lang_changed_commit_and_clear(void)
{
  t_mock_srv_st srv;
  memset(&srv, 0, sizeof(srv));
  srv.iListenFd = -1;
  atomic_init(&srv.iStop, 0);
  atomic_init(&srv.iHangMode, 0);
  atomic_init(&srv.u8Lang, YWMacLangZH);
  atomic_init(&srv.iPushLangChangedOnSetLang, 1);
  (void)snprintf(srv.acSockPath, sizeof(srv.acSockPath), "/tmp/yw_mac_yw048_%d.sock", (int)getpid());
  (void)unlink(srv.acSockPath);

  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un addr;
  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  memcpy(addr.sun_path, srv.acSockPath, strlen(srv.acSockPath) + 1u);
  int okBind = (fd >= 0 && bind(fd, (const struct sockaddr *)&addr, (socklen_t)sizeof(addr)) == 0 &&
                listen(fd, 4) == 0);
  t_check("YW-048: mock server bind/listen", okBind != 0);
  if (!okBind)
  {
    if (fd >= 0)
    {
      close(fd);
    }
    return;
  }
  srv.iListenFd = fd;
  pthread_create(&srv.stTid, NULL, t_mock_srv_main, &srv);

  NSString *ep = [NSString stringWithUTF8String:srv.acSockPath];
  YWMacUdsClient *ipc = [[YWMacUdsClient alloc] initWithEndpoint:ep role:YW_CLIENT_ROLE_IME_SHELL];
  YWMacStatusPopover *pop = [[YWMacStatusPopover alloc] initWithClient:ipc installStatusItem:NO];
  [YiweiInputController setSharedImeClientForTesting:ipc];
  [YiweiInputController setSharedStatusPopoverForTesting:pop];
  [YiweiInputController setSecureInputOverrideForTesting:@NO];

  YWTestMockIMKClient *mockClient = [[YWTestMockIMKClient alloc] init];
  YiweiInputController *ctrl = [[YiweiInputController alloc] initWithServer:nil
                                                                   delegate:nil
                                                                     client:nil];
  [ctrl activateServer:mockClient];

  /* 1. 先进入预编辑 + 展示候选窗 */
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_ANSI_Y, 0, @"y", NO)
                   client:mockClient];
  YWMacCandidateWindow *candWin = [YWMacCandidateWindow sharedWindow];
  BOOL hadPreeditAndCand = (ctrl.hasPreedit && candWin.isVisible &&
                            [mockClient.lastMarkedText isEqualToString:@"yi'wei"]);

  /* 触发 mock 守护进程下发带 YW_T_COMMIT_TEXT="yiwei" + YW_T_CAND_CLEAR=1 的 IME_LANG_CHANGED 广播 */
  (void)[ipc setLangWithSessionId:0u lang:YWMacLangEN showCapsule:NO outCommit:NULL];
  (void)[ipc pumpNotify];
  t_check("YW-048-1: external IME_LANG_CHANGED TLV commits raw preedit, clears markedText & hides cand",
          hadPreeditAndCand && !ctrl.hasPreedit && !candWin.isVisible &&
              [mockClient.buffer isEqualToString:@"yiwei"] &&
              mockClient.lastMarkedText.length == 0u);

  /* 2. 外部切英文广播不含 YW_T_COMMIT_TEXT 时，同样提交残余 _lastImePreedit 并清空候选窗 */
  [mockClient.buffer setString:@""];
  (void)[ctrl handleEvent:t_make_key_event(NSEventTypeKeyDown, kVK_ANSI_Y, 0, @"y", NO)
                   client:mockClient];
  BOOL hadPreedit2 = (ctrl.hasPreedit && candWin.isVisible);
  [ctrl udsClient:ipc
      didChangeLang:YWMacLangEN
           stateSeq:43u
        showCapsule:NO
          sessionId:0u
         commitText:nil
          candClear:NO];
  t_check("YW-048-2: external EN switch without commitText still commits residual preedit & hides cand",
          hadPreedit2 && !ctrl.hasPreedit && !candWin.isVisible &&
              [mockClient.buffer isEqualToString:@"yi'wei"] &&
              mockClient.lastMarkedText.length == 0u);

  /* 3. 本会话已同步提交后收到同 sessionId 广播不重复上屏；失焦控制器不误操作 */
  NSInteger insBefore = mockClient.insertCount;
  [ctrl udsClient:ipc
      didChangeLang:YWMacLangEN
           stateSeq:44u
        showCapsule:NO
          sessionId:ctrl.sessionId
         commitText:@"dup"
          candClear:YES];
  BOOL noSelfDup = (mockClient.insertCount == insBefore);
  [ctrl deactivateServer:mockClient];
  [ctrl udsClient:ipc
      didChangeLang:YWMacLangEN
           stateSeq:45u
        showCapsule:NO
          sessionId:0u
         commitText:@"unfocused"
          candClear:YES];
  t_check("YW-048-3: no double-commit for same-session already-cleared & unfocused ignores broadcast",
          noSelfDup && mockClient.insertCount == insBefore);

  [candWin hide];
  [YiweiInputController setSecureInputOverrideForTesting:nil];
  [YiweiInputController setSharedStatusPopoverForTesting:nil];
  [YiweiInputController setSharedImeClientForTesting:nil];

  atomic_store(&srv.iStop, 1);
  pthread_join(srv.stTid, NULL);
  close(srv.iListenFd);
  (void)unlink(srv.acSockPath);
}

static void test_yw037_remote_asr_config_and_probe(void)
{
  /* 1. 严格 URL 校验（与 Core yw_plat_http_check_asr_url 100% 同构） */
  NSString *err = nil;
  t_check("YW-037-1a: reject empty, public http, octal IPv4, userinfo, IPv6, uppercase, CRLF",
          !yw_mac_remote_asr_validate_url(@"", &err) && err.length > 0 &&
              !yw_mac_remote_asr_validate_url(@"http://api.openai.com/v1/audio/transcriptions",
                                              &err) &&
              !yw_mac_remote_asr_validate_url(@"http://010.8.8.8/v1/audio/transcriptions", &err) &&
              !yw_mac_remote_asr_validate_url(@"http://@127.0.0.1/v1/audio/transcriptions", &err) &&
              !yw_mac_remote_asr_validate_url(@"https://@api.openai.com/v1/audio/transcriptions",
                                              &err) &&
              !yw_mac_remote_asr_validate_url(@"http://[::1]:8765/v1/audio/transcriptions", &err) &&
              !yw_mac_remote_asr_validate_url(@"http://192.168.evil.com/v1/audio/transcriptions",
                                              &err) &&
              !yw_mac_remote_asr_validate_url(@"http://172.32.0.1/v1/audio/transcriptions", &err) &&
              !yw_mac_remote_asr_validate_url(@"HTTP://192.168.1.100:8000/v1/audio/transcriptions",
                                              &err) &&
              !yw_mac_remote_asr_validate_url(@"http://192.168.1.100/a\r\nb", &err) &&
              !yw_mac_remote_asr_validate_url(@"http://localhost:70000/v1/audio/transcriptions",
                                              &err));

  t_check("YW-037-1b: accept public https and loopback/LAN/mDNS http",
          yw_mac_remote_asr_validate_url(@"https://api.openai.com/v1/audio/transcriptions", &err) &&
              yw_mac_remote_asr_validate_url(@"http://localhost:8765/v1/audio/transcriptions",
                                             &err) &&
              yw_mac_remote_asr_validate_url(@"http://127.0.0.1:8765/v1/audio/transcriptions",
                                             &err) &&
              yw_mac_remote_asr_validate_url(@"http://192.168.1.100:8000/v1/audio/transcriptions",
                                             &err) &&
              yw_mac_remote_asr_validate_url(@"http://10.0.0.5:8080/v1/audio/transcriptions",
                                             &err) &&
              yw_mac_remote_asr_validate_url(@"http://172.16.1.2:8765/v1/audio/transcriptions",
                                             &err) &&
              yw_mac_remote_asr_validate_url(@"http://mac.local:8765/v1/audio/transcriptions",
                                             &err));

  /* 2. API Key 校验、同源判定与 /models 路径推导 */
  NSMutableString *key512 = [NSMutableString stringWithCapacity:512u];
  for (NSUInteger i = 0u; i < 512u; i++)
  {
    [key512 appendString:@"a"];
  }
  NSString *key511 = [key512 substringToIndex:511u];
  t_check("YW-037-2: API key CRLF/tab/length guard and origin/models path helpers",
          !yw_mac_remote_asr_validate_api_key(@"sk-test-dummy\r\nX-Inject: 1", &err) &&
              !yw_mac_remote_asr_validate_api_key(@"sk-test-dummy\tval", &err) &&
              !yw_mac_remote_asr_validate_api_key(key512, &err) &&
              yw_mac_remote_asr_validate_api_key(key511, &err) &&
              yw_mac_remote_asr_validate_api_key(@"", &err) &&
              yw_mac_remote_asr_same_origin(@"https://API.OpenAI.com/v1/a",
                                            @"https://api.openai.com:443/v2/b") &&
              !yw_mac_remote_asr_same_origin(@"https://api.openai.com/v1/a",
                                             @"http://192.168.1.100:8000/v1/a") &&
              [yw_mac_remote_asr_derive_models_path(@"/v1/audio/transcriptions")
                  isEqualToString:@"/v1/models"] &&
              [yw_mac_remote_asr_derive_models_path(@"/proxy/v2/audio/transcriptions")
                  isEqualToString:@"/proxy/v2/models"] &&
              [yw_mac_remote_asr_derive_models_path(@"/custom") isEqualToString:@"/v1/models"]);

  /* 2b. P0-1: yw_mac_rasr_canonical_origin 与 Core yw_asr_remote_canonical_origin 100% 同构 */
  t_check("YW-037-2b: canonical origin matches Core contract (default port, lowercase, IPv6, invalid)",
          [yw_mac_rasr_canonical_origin(@"https://API.OpenAI.com/v1/audio/transcriptions")
              isEqualToString:@"https://api.openai.com:443"] &&
              [yw_mac_rasr_canonical_origin(@"https://API.OpenAI.com:8443/v1/audio/transcriptions")
                  isEqualToString:@"https://api.openai.com:8443"] &&
              [yw_mac_rasr_canonical_origin(@"http://LOCALHOST/v1/audio/transcriptions")
                  isEqualToString:@"http://localhost:80"] &&
              [yw_mac_rasr_canonical_origin(@"http://192.168.1.100:8000/v1/audio/transcriptions?x=1")
                  isEqualToString:@"http://192.168.1.100:8000"] &&
              [yw_mac_rasr_canonical_origin(@"http://[::1]:8765/v1/audio/transcriptions")
                  isEqualToString:@"http://[::1]:8765"] &&
              [yw_mac_rasr_canonical_origin(@"https://[2001:DB8::1]/v1/audio/transcriptions")
                  isEqualToString:@"https://[2001:db8::1]:443"] &&
              yw_mac_rasr_canonical_origin(@"").length == 0u &&
              yw_mac_rasr_canonical_origin(@"ftp://127.0.0.1/v1").length == 0u &&
              yw_mac_rasr_canonical_origin(@"https://user@api.openai.com/v1").length == 0u &&
              yw_mac_rasr_canonical_origin(@"http://localhost:0/v1").length == 0u &&
              yw_mac_rasr_canonical_origin(@"http://[::1]bad/v1").length == 0u);

  /* 3. 设置面板进阶区入口、配置弹窗交互、0600 落盘零明文 Key、测速状态更新与换源隔离 */
  NSString *tmpCfg =
      [NSString stringWithFormat:@"/tmp/yw_mac_yw037_%d/asr_remote.json", (int)getpid()];
  NSString *tmpDir = [tmpCfg stringByDeletingLastPathComponent];
  NSFileManager *fm = [NSFileManager defaultManager];
  [fm removeItemAtPath:tmpDir error:nil];

  yw_mac_remote_asr_set_config_path_for_testing(tmpCfg);
  yw_mac_remote_asr_set_keychain_memory_mode_for_testing(YES);
  yw_mac_remote_asr_clear_memory_keychain_for_testing();

  __block NSString *lastProbeUrl = nil;
  __block NSString *lastProbeKey = nil;
  __block int probeCount = 0;
  yw_mac_remote_asr_set_probe_handler_for_testing(
      ^(NSString *url, NSString *_Nullable apiKey, void (^completion)(BOOL ok, NSString *message)) {
        probeCount++;
        lastProbeUrl = [url copy];
        lastProbeKey = [apiKey copy];
        completion(YES, @"已连通（42 ms）");
      });

  YWMacUdsClient *client = [[YWMacUdsClient alloc] initWithEndpoint:@"/tmp/yw_mac_yw037_none.sock"
                                                               role:YW_CLIENT_ROLE_TRAY_PANEL];
  YWMacStatusPopover *pop = [[YWMacStatusPopover alloc] initWithClient:client installStatusItem:NO];
  [pop showSettingsWindowExpanded:YES focusHotwordInput:NO];

  NSView *settingsRoot = pop.settingsWindow.contentView;
  NSButton *cfgBtn = (NSButton *)t_find_view_by_identifier(settingsRoot, @"yw.remoteAsrConfigBtn");
  NSTextField *sumLbl =
      (NSTextField *)t_find_view_by_identifier(settingsRoot, @"yw.remoteAsrSummary");
  BOOL entryOk = ([cfgBtn isKindOfClass:[NSButton class]] &&
                  [sumLbl isKindOfClass:[NSTextField class]] && !pop.isRemoteAsrEnabled &&
                  [sumLbl.stringValue containsString:@"本地离线"]);
  t_check("YW-037-3: expanded settings renders Remote ASR entry and local summary", entryOk);

  /* 点击配置按钮打开原生配置面板 */
  if ([cfgBtn isKindOfClass:[NSButton class]])
  {
    [cfgBtn performClick:nil];
  }
  BOOL panelOpened = (pop.remoteAsrPanel != nil && pop.remoteAsrPanel.isVisible);
  NSView *pRoot = pop.remoteAsrPanel.contentView;
  NSButton *enChk = (NSButton *)t_find_view_by_identifier(pRoot, @"yw.remoteAsrEnabled");
  NSTextField *urlTf = (NSTextField *)t_find_view_by_identifier(pRoot, @"yw.remoteAsrUrl");
  NSTextField *modelTf = (NSTextField *)t_find_view_by_identifier(pRoot, @"yw.remoteAsrModel");
  NSSecureTextField *keyTf =
      (NSSecureTextField *)t_find_view_by_identifier(pRoot, @"yw.remoteAsrApiKey");
  NSButton *clearKeyBtn = (NSButton *)t_find_view_by_identifier(pRoot, @"yw.remoteAsrClearKey");
  NSButton *fbChk = (NSButton *)t_find_view_by_identifier(pRoot, @"yw.remoteAsrFallback");
  NSTextField *stLbl = (NSTextField *)t_find_view_by_identifier(pRoot, @"yw.remoteAsrStatus");
  NSButton *testBtn = (NSButton *)t_find_view_by_identifier(pRoot, @"yw.remoteAsrTestBtn");
  NSButton *saveBtn = (NSButton *)t_find_view_by_identifier(pRoot, @"yw.remoteAsrSaveBtn");
  t_check("YW-037-4: remote ASR config panel opens with all required controls",
          panelOpened && [enChk isKindOfClass:[NSButton class]] &&
              [urlTf isKindOfClass:[NSTextField class]] &&
              [modelTf isKindOfClass:[NSTextField class]] &&
              [keyTf isKindOfClass:[NSSecureTextField class]] &&
              [clearKeyBtn isKindOfClass:[NSButton class]] && clearKeyBtn.hidden &&
              [fbChk isKindOfClass:[NSButton class]] && fbChk.state == NSControlStateValueOn &&
              [stLbl isKindOfClass:[NSTextField class]] &&
              [testBtn isKindOfClass:[NSButton class]] &&
              [saveBtn isKindOfClass:[NSButton class]]);

  /* 输入非法公网 http:// -> 拒绝保存并原地报错 */
  enChk.state = NSControlStateValueOn;
  urlTf.stringValue = @"http://api.openai.com/v1/audio/transcriptions";
  [saveBtn performClick:nil];
  t_check("YW-037-5: invalid public http URL blocked on Save with inline error",
          pop.remoteAsrPanel.isVisible && [stLbl.stringValue containsString:@"https://"] &&
              ![fm fileExistsAtPath:tmpCfg]);

  /* 输入合法 https:// + Model + API Key -> 测速展示毫秒延迟 + 保存 0600 落盘且绝不落明文 Key */
  urlTf.stringValue = @"https://api.openai.com/v1/audio/transcriptions";
  modelTf.stringValue = @"whisper-1";
  keyTf.stringValue = @"sk-test-dummy-0008";
  [testBtn performClick:nil];
  BOOL probeOk = (probeCount == 1 &&
                  [lastProbeUrl isEqualToString:@"https://api.openai.com/v1/audio/transcriptions"] &&
                  [lastProbeKey isEqualToString:@"sk-test-dummy-0008"] &&
                  [stLbl.stringValue isEqualToString:@"已连通（42 ms）"] && testBtn.enabled);
  t_check("YW-037-6: connectivity probe updates status with latency ms and re-enables button",
          probeOk);

  [saveBtn performClick:nil];
  struct stat stCfg;
  memset(&stCfg, 0, sizeof(stCfg));
  BOOL statOk = (stat(tmpCfg.fileSystemRepresentation, &stCfg) == 0);
  NSData *rawData = [NSData dataWithContentsOfFile:tmpCfg];
  NSString *rawJson =
      (rawData != nil) ? [[NSString alloc] initWithData:rawData encoding:NSUTF8StringEncoding]
                       : nil;
  id parsedObj = (rawData != nil)
                     ? [NSJSONSerialization JSONObjectWithData:rawData options:0 error:nil]
                     : nil;
  NSDictionary *parsedDict =
      [parsedObj isKindOfClass:[NSDictionary class]] ? (NSDictionary *)parsedObj : nil;
  BOOL saveOk =
      (!pop.remoteAsrPanel.isVisible && statOk && ((stCfg.st_mode & 0777) == 0600) &&
       rawJson != nil && parsedDict != nil && [parsedDict[@"enabled"] boolValue] &&
       [parsedDict[@"endpoint_url"]
           isEqualToString:@"https://api.openai.com/v1/audio/transcriptions"] &&
       [parsedDict[@"model"] isEqualToString:@"whisper-1"] &&
       [parsedDict[@"api_key_enc"] isEqualToString:@""] &&
       [parsedDict[@"fallback_local"] boolValue] &&
       ![rawJson containsString:@"sk-test-dummy-0008"] && pop.isRemoteAsrEnabled &&
       [pop.remoteAsrSummaryText isEqualToString:@"远端 · whisper-1"]);
  t_check("YW-037-7: Save writes 0600 JSON without plaintext key and updates summary", saveOk);

  /* 3b. P2-1: 写盘失败时保留旧 origin Keychain 凭据并回滚新写入的 origin 凭据 */
  [pop showRemoteAsrPanel];
  NSString *failCfgDir = [tmpDir stringByAppendingPathComponent:@"unwritable_dir_as_file"];
  [fm createDirectoryAtPath:failCfgDir withIntermediateDirectories:YES attributes:nil error:nil];
  yw_mac_remote_asr_set_config_path_for_testing(failCfgDir);

  NSView *pRootFail = pop.remoteAsrPanel.contentView;
  NSTextField *urlTfFail = (NSTextField *)t_find_view_by_identifier(pRootFail, @"yw.remoteAsrUrl");
  NSSecureTextField *keyTfFail =
      (NSSecureTextField *)t_find_view_by_identifier(pRootFail, @"yw.remoteAsrApiKey");
  NSButton *saveBtnFail = (NSButton *)t_find_view_by_identifier(pRootFail, @"yw.remoteAsrSaveBtn");
  urlTfFail.stringValue = @"https://backup.example.com/v1/audio/transcriptions";
  keyTfFail.stringValue = @"sk-test-dummy-0009";
  [saveBtnFail performClick:nil];
  BOOL failedStaysOpen = pop.remoteAsrPanel.isVisible;
  [pop closeRemoteAsrPanel];

  /* 验证新 origin 已被回滚：指向 backup.example.com 配置加载时 clearKeyBtn 必为 hidden */
  NSString *backupCfg = [tmpDir stringByAppendingPathComponent:@"asr_backup.json"];
  [@"{\"enabled\":true,\"endpoint_url\":\"https://backup.example.com/v1/audio/transcriptions\","
    "\"model\":\"whisper-1\",\"api_key_enc\":\"\",\"timeout_ms\":8000,\"fallback_local\":true}\n"
      writeToFile:backupCfg
       atomically:YES
         encoding:NSUTF8StringEncoding
            error:nil];
  yw_mac_remote_asr_set_config_path_for_testing(backupCfg);
  [pop showRemoteAsrPanel];
  NSButton *backupClearBtn =
      (NSButton *)t_find_view_by_identifier(pop.remoteAsrPanel.contentView, @"yw.remoteAsrClearKey");
  BOOL newKeyRolledBack = (backupClearBtn != nil && backupClearBtn.hidden);
  [pop closeRemoteAsrPanel];
  yw_mac_remote_asr_set_config_path_for_testing(tmpCfg);

  /* 重新打开面板：旧 origin Key 必须完好，同源留空沿用钥匙串 Key；换局域网源绝不泄漏旧云端 Key；清除 Key 生效 */
  [pop showRemoteAsrPanel];
  NSView *pRoot2 = pop.remoteAsrPanel.contentView;
  NSTextField *urlTf2 = (NSTextField *)t_find_view_by_identifier(pRoot2, @"yw.remoteAsrUrl");
  NSButton *clearBtn2 = (NSButton *)t_find_view_by_identifier(pRoot2, @"yw.remoteAsrClearKey");
  NSButton *testBtn2 = (NSButton *)t_find_view_by_identifier(pRoot2, @"yw.remoteAsrTestBtn");
  NSButton *saveBtn2 = (NSButton *)t_find_view_by_identifier(pRoot2, @"yw.remoteAsrSaveBtn");
  BOOL reopenHasKey = (!clearBtn2.hidden);

  [testBtn2 performClick:nil];
  BOOL sameOriginReusesKey =
      (probeCount == 2 && [lastProbeKey isEqualToString:@"sk-test-dummy-0008"]);
  t_check("YW-037-7b: Save disk failure keeps old origin key intact and rolls back new origin key",
          failedStaysOpen && newKeyRolledBack && reopenHasKey && sameOriginReusesKey);

  urlTf2.stringValue = @"http://192.168.1.100:8000/v1/audio/transcriptions";
  [testBtn2 performClick:nil];
  BOOL crossOriginIsolatesKey = (probeCount == 3 && lastProbeKey.length == 0u);

  [clearBtn2 performClick:nil];
  BOOL clearMarked = clearBtn2.hidden;
  [saveBtn2 performClick:nil];
  [pop showRemoteAsrPanel];
  NSButton *clearBtn3 =
      (NSButton *)t_find_view_by_identifier(pop.remoteAsrPanel.contentView, @"yw.remoteAsrClearKey");
  BOOL clearedPersisted = (clearBtn3 != nil && clearBtn3.hidden);
  t_check("YW-037-8: Keychain reuses key on same origin, isolates cross-origin, and clears on Save",
          reopenHasKey && sameOriginReusesKey && crossOriginIsolatesKey && clearMarked &&
              clearedPersisted);

  [pop closeRemoteAsrPanel];
  [pop closeSettingsWindow];
  yw_mac_remote_asr_set_probe_handler_for_testing(nil);
  yw_mac_remote_asr_clear_memory_keychain_for_testing();
  yw_mac_remote_asr_set_keychain_memory_mode_for_testing(NO);
  yw_mac_remote_asr_set_config_path_for_testing(nil);
  [fm removeItemAtPath:tmpDir error:nil];
}

static void test_yw038_model_download_cancel_and_delete(void)
{
  t_mock_srv_st srv;
  memset(&srv, 0, sizeof(srv));
  srv.iListenFd = -1;
  atomic_init(&srv.iStop, 0);
  atomic_init(&srv.iHangMode, 0);
  atomic_init(&srv.u8Lang, YWMacLangZH);
  atomic_init(&srv.iStatefulModel, 1);
  atomic_init(&srv.u8QwenModelState, YWMacModelStateNone);
  atomic_init(&srv.u64QwenDoneBytes, 0u);
  (void)snprintf(srv.acSockPath, sizeof(srv.acSockPath), "/tmp/yw_mac_yw038_%d.sock", (int)getpid());
  (void)unlink(srv.acSockPath);

  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un addr;
  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  memcpy(addr.sun_path, srv.acSockPath, strlen(srv.acSockPath) + 1u);
  int okBind = (fd >= 0 && bind(fd, (const struct sockaddr *)&addr, (socklen_t)sizeof(addr)) == 0 &&
                listen(fd, 4) == 0);
  t_check("YW-038: mock server bind/listen", okBind != 0);
  if (!okBind)
  {
    if (fd >= 0)
    {
      close(fd);
    }
    return;
  }
  srv.iListenFd = fd;
  pthread_create(&srv.stTid, NULL, t_mock_srv_main, &srv);

  NSString *ep = [NSString stringWithUTF8String:srv.acSockPath];
  NSString *isolatedDefDir =
      [NSString stringWithFormat:@"/tmp/yw_mac_yw038_def_%d", (int)getpid()];
  NSFileManager *fm = [NSFileManager defaultManager];
  [fm removeItemAtPath:isolatedDefDir error:nil];
  yw_mac_set_default_model_dir_for_testing(isolatedDefDir);

  YWMacUdsClient *client = [[YWMacUdsClient alloc] initWithEndpoint:ep
                                                               role:YW_CLIENT_ROLE_TRAY_PANEL];
  YWMacStatusPopover *pop = [[YWMacStatusPopover alloc] initWithClient:client installStatusItem:NO];
  [pop showSettingsWindowExpanded:YES focusHotwordInput:NO];

  /* 1. 未下载态展示「下载」按钮并绑定 onDownloadModel: */
  NSView *root1 = pop.settingsWindow.contentView;
  NSButton *dlBtn = (NSButton *)t_find_view_by_identifier(root1, @"yw.modelDownloadBtn");
  BOOL initNoneOk =
      ([dlBtn isKindOfClass:[NSButton class]] && [dlBtn.title isEqualToString:@"下载"] &&
       dlBtn.target == pop && dlBtn.action == @selector(onDownloadModel:) &&
       t_find_view_by_identifier(root1, @"yw.modelCancelBtn") == nil &&
       t_find_view_by_identifier(root1, @"yw.modelDeleteBtn") == nil);
  t_check("YW-038-1: missing model shows Download button bound to onDownloadModel:", initNoneOk);

  /* 2. 点击「下载」后切至下载中态：展示 50% 进度条与「取消」按钮并绑定 onCancelModel: */
  if ([dlBtn isKindOfClass:[NSButton class]])
  {
    [dlBtn performClick:nil];
  }
  NSView *root2 = pop.settingsWindow.contentView;
  NSButton *cancelBtn = (NSButton *)t_find_view_by_identifier(root2, @"yw.modelCancelBtn");
  NSTextField *stLbl = (NSTextField *)t_find_view_by_identifier(root2, @"yw.modelStatusLabel");
  YWMacProgressBar *progBar =
      (YWMacProgressBar *)t_find_view_by_identifier(root2, @"yw.modelProgressBar");
  BOOL downloadingOk =
      (atomic_load(&srv.iModelDownloadCount) == 1 && [cancelBtn isKindOfClass:[NSButton class]] &&
       [cancelBtn.title isEqualToString:@"取消"] && cancelBtn.target == pop &&
       cancelBtn.action == @selector(onCancelModel:) && [stLbl isKindOfClass:[NSTextField class]] &&
       [stLbl.stringValue containsString:@"50%"] &&
       [progBar isKindOfClass:[YWMacProgressBar class]] && fabs(progBar.progress - 0.5) < 0.02 &&
       !progBar.isError);
  t_check("YW-038-2: downloading model shows progress bar and Cancel button bound to onCancelModel:",
          downloadingOk);

  /* 3. 点击「取消」触发 YW_OP_MODEL_CANCEL 并回退展示「下载」按钮 */
  if ([cancelBtn isKindOfClass:[NSButton class]])
  {
    [cancelBtn performClick:nil];
  }
  NSView *root3 = pop.settingsWindow.contentView;
  BOOL canceledOk = (atomic_load(&srv.iModelCancelCount) == 1 &&
                     t_find_view_by_identifier(root3, @"yw.modelDownloadBtn") != nil &&
                     t_find_view_by_identifier(root3, @"yw.modelCancelBtn") == nil);
  t_check("YW-038-3: clicking Cancel sends YW_OP_MODEL_CANCEL and restores Download button",
          canceledOk);

  /* 4. 已就绪态展示「删除」按钮；二次确认取消不删除，确认后发送 YW_OP_MODEL_DELETE 并刷新 */
  atomic_store(&srv.u8QwenModelState, YWMacModelStateStandby);
  atomic_store(&srv.u64QwenDoneBytes, 580000000u);
  [pop refreshFromDaemon];
  NSView *root4 = pop.settingsWindow.contentView;
  NSButton *delBtn = (NSButton *)t_find_view_by_identifier(root4, @"yw.modelDeleteBtn");
  BOOL readyDelOk =
      ([delBtn isKindOfClass:[NSButton class]] && [delBtn.title isEqualToString:@"删除"] &&
       delBtn.target == pop && delBtn.action == @selector(onDeleteModel:));
  t_check("YW-038-4: ready model shows Delete button bound to onDeleteModel:", readyDelOk);

  __block NSString *confirmedModelId = nil;
  __block int confirmPrompts = 0;
  pop.confirmModelDeleteHandler = ^BOOL(NSString *modelId) {
    confirmPrompts++;
    confirmedModelId = [modelId copy];
    return NO;
  };
  if ([delBtn isKindOfClass:[NSButton class]])
  {
    [delBtn performClick:nil];
  }
  BOOL rejectCancelOk =
      (confirmPrompts == 1 && [confirmedModelId isEqualToString:@"qwen3-asr-0.6b-int8"] &&
       atomic_load(&srv.iModelDeleteCount) == 0 &&
       t_find_view_by_identifier(pop.settingsWindow.contentView, @"yw.modelDeleteBtn") != nil);
  t_check("YW-038-5: cancelling delete confirmation aborts YW_OP_MODEL_DELETE", rejectCancelOk);

  pop.confirmModelDeleteHandler = ^BOOL(NSString *modelId) {
    confirmPrompts++;
    confirmedModelId = [modelId copy];
    return YES;
  };
  NSButton *delBtn2 =
      (NSButton *)t_find_view_by_identifier(pop.settingsWindow.contentView, @"yw.modelDeleteBtn");
  if ([delBtn2 isKindOfClass:[NSButton class]])
  {
    [delBtn2 performClick:nil];
  }
  NSView *root5 = pop.settingsWindow.contentView;
  BOOL deletedOk = (confirmPrompts == 2 && atomic_load(&srv.iModelDeleteCount) == 1 &&
                    t_find_view_by_identifier(root5, @"yw.modelDownloadBtn") != nil &&
                    t_find_view_by_identifier(root5, @"yw.modelDeleteBtn") == nil);
  t_check("YW-038-6: confirming delete sends YW_OP_MODEL_DELETE and refreshes model card to Download",
          deletedOk);

  /* 5. P0-2: 清单仅含 silero-vad + 磁盘同时含 silero_vad.onnx / sensevoice-small-yiwei / 外部符号链接；
   * 绝不把 silero-vad 当作 ASR，删除后清净 sensevoice-small-yiwei、保留 silero_vad.onnx 与外部目标、
   * 且绝不向守护进程发 silero-vad 删除请求（即使 daemon 返回 DM_NOT_FOUND 亦完整清盘并刷新 UI） */
  NSString *tmpRoot = [NSString stringWithFormat:@"/tmp/yw_mac_yw038_p02_%d", (int)getpid()];
  NSString *tmpModels = [tmpRoot stringByAppendingPathComponent:@"models"];
  NSString *tmpSvDir = [tmpModels stringByAppendingPathComponent:@"sensevoice-small-yiwei"];
  NSString *tmpExtDir = [tmpRoot stringByAppendingPathComponent:@"external_precious"];
  NSString *vadFile = [tmpModels stringByAppendingPathComponent:@"silero_vad.onnx"];
  NSString *svModelFile = [tmpSvDir stringByAppendingPathComponent:@"model.int8.onnx"];
  NSString *svTokFile = [tmpSvDir stringByAppendingPathComponent:@"tokens.txt"];
  NSString *extFile = [tmpExtDir stringByAppendingPathComponent:@"precious.txt"];
  NSString *symInSv = [tmpSvDir stringByAppendingPathComponent:@"escape_link"];

  [fm removeItemAtPath:tmpRoot error:nil];
  [fm createDirectoryAtPath:tmpSvDir withIntermediateDirectories:YES attributes:nil error:nil];
  [fm createDirectoryAtPath:tmpExtDir withIntermediateDirectories:YES attributes:nil error:nil];
  [@"vad-weights" writeToFile:vadFile atomically:YES encoding:NSUTF8StringEncoding error:nil];
  [@"sv-onnx" writeToFile:svModelFile atomically:YES encoding:NSUTF8StringEncoding error:nil];
  [@"sv-tokens" writeToFile:svTokFile atomically:YES encoding:NSUTF8StringEncoding error:nil];
  [@"do-not-delete" writeToFile:extFile atomically:YES encoding:NSUTF8StringEncoding error:nil];
  (void)symlink(tmpExtDir.fileSystemRepresentation, symInSv.fileSystemRepresentation);

  atomic_store(&srv.iModelListOnlyVad, 1);
  atomic_store(&srv.iModelDeleteStatus, -4); /* DM_NOT_FOUND */
  atomic_store(&srv.iModelDeleteCount, 0);
  atomic_store(&srv.iDeletedSileroVadCount, 0);
  srv.acLastDeletedModelId[0] = '\0';
  (void)snprintf(srv.acCustomModelDir, sizeof(srv.acCustomModelDir), "%s",
                 tmpModels.fileSystemRepresentation);

  [pop refreshFromDaemon];
  BOOL noVadFallback = ([pop primaryAsrModelIndex] == -1);
  NSButton *svDelBtn =
      (NSButton *)t_find_view_by_identifier(pop.settingsWindow.contentView, @"yw.modelDeleteBtn");
  BOOL svDetectedReady = ([svDelBtn isKindOfClass:[NSButton class]]);
  t_check("YW-038-7: silero-vad-only manifest returns primaryAsrModelIndex=-1 and probes local SenseVoice",
          noVadFallback && svDetectedReady);

  if ([svDelBtn isKindOfClass:[NSButton class]])
  {
    [svDelBtn performClick:nil];
  }
  NSView *root6 = pop.settingsWindow.contentView;
  BOOL p02SafeDelOk =
      (atomic_load(&srv.iModelDeleteCount) == 1 &&
       atomic_load(&srv.iDeletedSileroVadCount) == 0 &&
       strcmp(srv.acLastDeletedModelId, "qwen3-asr-0.6b-int8") == 0 &&
       ![fm fileExistsAtPath:tmpSvDir] && [fm fileExistsAtPath:vadFile] &&
       [fm fileExistsAtPath:extFile] &&
       t_find_view_by_identifier(root6, @"yw.modelDownloadBtn") != nil &&
       t_find_view_by_identifier(root6, @"yw.modelDeleteBtn") == nil);
  t_check("YW-038-8: safe whitelist delete removes SenseVoice only, preserves silero_vad & symlink target, never deletes silero-vad via RPC",
          p02SafeDelOk);

  pop.confirmModelDeleteHandler = nil;
  [pop closeSettingsWindow];
  yw_mac_set_default_model_dir_for_testing(nil);
  [fm removeItemAtPath:tmpRoot error:nil];
  [fm removeItemAtPath:isolatedDefDir error:nil];
  atomic_store(&srv.iStop, 1);
  pthread_join(srv.stTid, NULL);
  close(srv.iListenFd);
  (void)unlink(srv.acSockPath);
}

static void test_yw044_voice_capsule_right_click_dismiss(void)
{
  YWMacVoiceWindow *vw = [YWMacVoiceWindow sharedWindow];
  [YWMacVoiceWindow setPersistAnchorForTesting:NO];
  [vw resetAnchorForTesting];

  NSEvent *rClick = [NSEvent mouseEventWithType:NSEventTypeRightMouseDown
                                       location:NSMakePoint(20.0, 20.0)
                                  modifierFlags:0
                                      timestamp:0.0
                                   windowNumber:0
                                        context:nil
                                    eventNumber:0
                                     clickCount:1
                                       pressure:1.0];

  /* 1. 复制兜底卡（空闲态）右键直接关闭收起，不弹菜单 */
  NSPasteboard *pb = [NSPasteboard pasteboardWithUniqueName];
  [vw showCopyableResult:@"测试右键关闭复制兜底卡" caret:NSZeroRect pasteboard:pb onCopy:nil];
  BOOL copyVisBefore = (vw.isVisible && vw.voiceView.shouldDismissOnRightClick);
  if (rClick != nil)
  {
    [vw.voiceView rightMouseDown:rClick];
  }
  t_check("YW-044-1: copyable idle capsule right-click closes directly without menu",
          rClick != nil && copyVisBefore && !vw.isVisible);

  /* 2. WARN 警告气泡右键直接关闭收起，不弹菜单 */
  [vw showTemporaryWarning:@"未检测到有效语音" caret:NSZeroRect durationSec:2.5];
  BOOL warnVisBefore = (vw.isVisible && vw.voiceView.shouldDismissOnRightClick);
  if (rClick != nil)
  {
    [vw.voiceView rightMouseDown:rClick];
  }
  t_check("YW-044-2: WARN capsule right-click closes directly without menu",
          warnVisBefore && !vw.isVisible);

  /* 3. Pill toast 轻提示右键直接关闭收起 */
  [vw showPillToast:@"已复制 · ⌘V 粘贴" caret:NSZeroRect durationSec:1.5];
  BOOL toastVisBefore = (vw.isVisible && vw.voiceView.shouldDismissOnRightClick);
  if (rClick != nil)
  {
    [vw.voiceView rightMouseDown:rClick];
  }
  t_check("YW-044-3: pill toast idle capsule right-click closes directly",
          toastVisBefore && !vw.isVisible);

  /* 4. 裸 Idle 视图即使未绑定 onDismiss 也绝不跌落到语音设置菜单 */
  YWMacVoiceBarView *bareIdle = [[YWMacVoiceBarView alloc] initWithFrame:NSMakeRect(0, 0, 140, 48)];
  bareIdle.voiceState = YWMacVoiceStateIdle;
  bareIdle.onDismiss = nil;
  BOOL bareDismiss = bareIdle.shouldDismissOnRightClick;
  if (rClick != nil)
  {
    [bareIdle rightMouseDown:rClick];
  }
  t_check("YW-044-4: bare idle voice view without onDismiss never falls through to context menu",
          bareDismiss && [bareIdle menuForEvent:rClick] == nil);

  /* 5. REC 与 ASR 活跃态（含 30 分钟录音告警）保留原有右键菜单逻辑 */
  YWMacVoiceEvent *recEv = [[YWMacVoiceEvent alloc] init];
  recEv.utterId = 4401u;
  recEv.state = YWMacVoiceStateRec;
  recEv.audioLevel = 40u;
  recEv.warnCode = YW_ERR_VOICE_TIME_WARN;
  [vw updateWithVoiceEvent:recEv caret:NSZeroRect onCancel:nil];
  BOOL recKeepsMenu = (vw.isVisible && !vw.voiceView.shouldDismissOnRightClick);

  YWMacVoiceEvent *asrEv = [[YWMacVoiceEvent alloc] init];
  asrEv.utterId = 4401u;
  asrEv.state = YWMacVoiceStateAsr;
  [vw updateWithVoiceEvent:asrEv caret:NSZeroRect onCancel:nil];
  BOOL asrKeepsMenu = (vw.isVisible && !vw.voiceView.shouldDismissOnRightClick);
  [vw hide];
  t_check("YW-044-5: REC (incl. 30-min warn) and ASR states preserve right-click voice menu",
          recKeepsMenu && asrKeepsMenu);

  /* 6. YW-064: REC 态携带 YW_ERR_MIC_BUSY 显示非阻塞回退轻提示，心跳保留、新预览替换 */
  YWMacVoiceEvent *micWarnEv = [[YWMacVoiceEvent alloc] init];
  micWarnEv.utterId = 4402u;
  micWarnEv.state = YWMacVoiceStateRec;
  micWarnEv.audioLevel = 25u;
  micWarnEv.warnCode = YW_ERR_MIC_BUSY;
  [vw updateWithVoiceEvent:micWarnEv caret:NSZeroRect onCancel:nil];
  BOOL recMicWarnOk =
      (vw.isVisible && vw.voiceView.voiceState == YWMacVoiceStateRec &&
       [vw.voiceView.warnText isEqualToString:@"所选麦克风不可用，已切回系统默认"]);
  YWMacVoiceEvent *micHbEv = [[YWMacVoiceEvent alloc] init];
  micHbEv.utterId = 4402u;
  micHbEv.state = YWMacVoiceStateRec;
  micHbEv.audioLevel = 10u;
  [vw updateWithVoiceEvent:micHbEv caret:NSZeroRect onCancel:nil];
  BOOL recMicWarnKeptOnHb =
      [vw.voiceView.warnText isEqualToString:@"所选麦克风不可用，已切回系统默认"];
  YWMacVoiceEvent *micPreviewEv = [[YWMacVoiceEvent alloc] init];
  micPreviewEv.utterId = 4402u;
  micPreviewEv.state = YWMacVoiceStateRec;
  micPreviewEv.audioLevel = 35u;
  micPreviewEv.rawText = @"开口预览";
  [vw updateWithVoiceEvent:micPreviewEv caret:NSZeroRect onCancel:nil];
  BOOL recMicWarnClearsOnSpeech =
      (vw.voiceView.warnText == nil && [vw.voiceView.previewText isEqualToString:@"开口预览"]);
  [vw hide];
  t_check("YW-064: REC YW_ERR_MIC_BUSY shows non-blocking fallback hint and clears on new preview",
          recMicWarnOk && recMicWarnKeptOnHb && recMicWarnClearsOnSpeech);
}

static void test_yw049_candidate_hover_feedback(void)
{
  YWMacCandidateView *v = [[YWMacCandidateView alloc] initWithFrame:NSZeroRect];
  v.forcedDarkAppearance = @NO;
  v.items = @[ @"一苇", @"以为", @"依偎" ];
  v.highlightedIndex = 0u;
  NSSize sz = [v measureFittingSize];
  v.frame = NSMakeRect(0.0, 0.0, sz.width, sz.height);

  BOOL hasTrackingArea = NO;
  NSTrackingAreaOptions wantOpts =
      (NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways |
       NSTrackingInVisibleRect);
  for (NSTrackingArea *ta in v.trackingAreas)
  {
    if ((ta.options & wantOpts) == wantOpts)
    {
      hasTrackingArea = YES;
      break;
    }
  }
  t_check("YW-049-1: candidate view installs NSTrackingArea with MouseMoved+EnteredExited+ActiveAlways+InVisibleRect",
          hasTrackingArea && v.hoveredIndex == -1);

  /* 定位第 2 个候选（索引 1）的命中点 */
  CGFloat midY = sz.height / 2.0;
  NSPoint ptIdx1 = NSZeroPoint;
  BOOL foundIdx1 = NO;
  for (CGFloat x = v.shadowMargin; x < sz.width - v.shadowMargin; x += 2.0)
  {
    if ([v candidateIndexAtPoint:NSMakePoint(x, midY)] == 1)
    {
      ptIdx1 = NSMakePoint(x + 2.0, midY);
      foundIdx1 = YES;
      break;
    }
  }
  t_check("YW-049-2: locate candidate index 1 point", foundIdx1);

  NSEvent *move1 = [NSEvent mouseEventWithType:NSEventTypeMouseMoved
                                      location:ptIdx1
                                 modifierFlags:0
                                     timestamp:0.0
                                  windowNumber:0
                                       context:nil
                                   eventNumber:0
                                    clickCount:0
                                      pressure:0.0];
  if (move1 != nil)
  {
    [v mouseMoved:move1];
  }
  t_check("YW-049-3: mouseMoved updates hoveredIndex to 1", move1 != nil && v.hoveredIndex == 1);

  /* 浅色/深色模式下离屏绘制非选中悬停轻灰底高亮不崩溃且产出非空位图 */
  NSBitmapImageRep *repLight = [v bitmapImageRepForCachingDisplayInRect:v.bounds];
  if (repLight != nil)
  {
    [v cacheDisplayInRect:v.bounds toBitmapImageRep:repLight];
  }
  v.forcedDarkAppearance = @YES;
  NSBitmapImageRep *repDark = [v bitmapImageRepForCachingDisplayInRect:v.bounds];
  if (repDark != nil)
  {
    [v cacheDisplayInRect:v.bounds toBitmapImageRep:repDark];
  }
  t_check("YW-049-4: hover highlight renders cleanly in both light and dark modes",
          repLight != nil && repLight.pixelsWide > 0 && repDark != nil && repDark.pixelsWide > 0);

  /* 鼠标移出后悬停索引清零 */
  NSEvent *exitEv = [NSEvent enterExitEventWithType:NSEventTypeMouseExited
                                           location:NSZeroPoint
                                      modifierFlags:0
                                          timestamp:0.0
                                       windowNumber:0
                                            context:nil
                                        eventNumber:0
                                     trackingNumber:0
                                           userData:NULL];
  if (exitEv != nil)
  {
    [v mouseExited:exitEv];
  }
  t_check("YW-049-5: mouseExited resets hoveredIndex to -1", exitEv != nil && v.hoveredIndex == -1);

  /* 候选刷新时清空悬停索引 */
  if (move1 != nil)
  {
    [v mouseMoved:move1];
  }
  t_check("YW-049-6a: re-hover sets hoveredIndex to 1", v.hoveredIndex == 1);
  v.items = @[ @"苹果", @"平果" ];
  t_check("YW-049-6b: candidate items refresh clears hoveredIndex to -1", v.hoveredIndex == -1);

  /* 窗口级 showCandidates / hide 同步清空悬停索引 */
  YWMacCandidateWindow *cw = [YWMacCandidateWindow sharedWindow];
  [cw showCandidates:@[ @"一苇", @"以为", @"依偎" ]
         highlighted:0u
               caret:NSMakeRect(200.0, 200.0, 2.0, 18.0)
            onSelect:^(NSUInteger idx) {
              (void)idx;
            }];
  CGFloat wMidY = cw.candidateView.contentSize.height / 2.0;
  NSPoint wPt1 = NSZeroPoint;
  for (CGFloat x = cw.candidateView.shadowMargin;
       x < cw.candidateView.contentSize.width - cw.candidateView.shadowMargin; x += 2.0)
  {
    if ([cw.candidateView candidateIndexAtPoint:NSMakePoint(x, wMidY)] == 1)
    {
      wPt1 = NSMakePoint(x + 2.0, wMidY);
      break;
    }
  }
  NSEvent *wMove = [NSEvent mouseEventWithType:NSEventTypeMouseMoved
                                      location:wPt1
                                 modifierFlags:0
                                     timestamp:0.0
                                  windowNumber:0
                                       context:nil
                                   eventNumber:0
                                    clickCount:0
                                      pressure:0.0];
  if (wMove != nil)
  {
    [cw.candidateView mouseMoved:wMove];
  }
  BOOL hoveredOnWin = (wMove != nil && cw.candidateView.hoveredIndex == 1);
  [cw hide];
  t_check("YW-049-7: candidate window hide clears hoveredIndex to -1",
          hoveredOnWin && cw.candidateView.hoveredIndex == -1);
}

static void test_p0_p2_synthetic_event_userdata_skip(void)
{
  CGEventRef ev = CGEventCreateKeyboardEvent(NULL, (CGKeyCode)kVK_Return, true);
  BOOL createdOk = (ev != NULL);
  BOOL untaggedNotSkipped = createdOk && !yw_mac_is_synthetic_tap_event(ev);
  if (ev != NULL)
  {
    CGEventSetIntegerValueField(ev, kCGEventSourceUserData,
                                yw_mac_synthetic_event_user_data_tag());
  }
  BOOL taggedSkipped = createdOk && yw_mac_is_synthetic_tap_event(ev);
  if (ev != NULL)
  {
    CFRelease(ev);
  }
  t_check("P0-P2: synthetic CGEvent tagged with kCGEventSourceUserData is skipped in frameless tap",
          createdOk && untaggedNotSkipped && taggedSkipped && !yw_mac_is_synthetic_tap_event(NULL));
}

static void test_yw076_vector_icon_settings_clamp_and_voice_toast(void)
{
  /* 1) ime_icon.pdf 纯矢量合法性与非模糊校验（18x18 MediaBox、零嵌入式位图、锐利墨迹、四角透明） */
  NSString *pdfPath = [@YW_MAC_ASSETS_DIR stringByAppendingPathComponent:@"ime_icon.pdf"];
  NSData *pdfData = [NSData dataWithContentsOfFile:pdfPath];
  BOOL hasPdfHdr = (pdfData.length > 128u && memcmp(pdfData.bytes, "%PDF-", 5u) == 0);
  NSData *imgTok = [@"/Subtype /Image" dataUsingEncoding:NSASCIIStringEncoding];
  NSData *xobjTok = [@"/XObject" dataUsingEncoding:NSASCIIStringEncoding];
  NSData *mbTok = [@"/MediaBox [0 0 18 18]" dataUsingEncoding:NSASCIIStringEncoding];
  BOOL noRasterImg =
      (pdfData != nil && [pdfData rangeOfData:imgTok options:0 range:NSMakeRange(0u, pdfData.length)].location == NSNotFound &&
       [pdfData rangeOfData:xobjTok options:0 range:NSMakeRange(0u, pdfData.length)].location == NSNotFound);
  BOOL hasMediaBox18 =
      (pdfData != nil && [pdfData rangeOfData:mbTok options:0 range:NSMakeRange(0u, pdfData.length)].location != NSNotFound);
  t_check("YW-076-1a: ime_icon.pdf is pure vector 18x18 PDF without /Subtype /Image or /XObject",
          hasPdfHdr && noRasterImg && hasMediaBox18);

  BOOL cgPdfOk = NO;
  if (pdfData != nil)
  {
    CGDataProviderRef prov = CGDataProviderCreateWithCFData((__bridge CFDataRef)pdfData);
    CGPDFDocumentRef doc = (prov != NULL) ? CGPDFDocumentCreateWithProvider(prov) : NULL;
    if (doc != NULL && CGPDFDocumentGetNumberOfPages(doc) == 1u)
    {
      CGPDFPageRef page = CGPDFDocumentGetPage(doc, 1u);
      if (page != NULL)
      {
        CGRect box = CGPDFPageGetBoxRect(page, kCGPDFMediaBox);
        cgPdfOk = (fabs(box.size.width - 18.0) < 0.01 && fabs(box.size.height - 18.0) < 0.01);
      }
    }
    if (doc != NULL)
    {
      CGPDFDocumentRelease(doc);
    }
    if (prov != NULL)
    {
      CGDataProviderRelease(prov);
    }
  }
  t_check("YW-076-1b: CoreGraphics CGPDFDocument opens 1-page 18x18 MediaBox vector PDF", cgPdfOk);

  NSImage *idleImg = [YWMacIcon statusBarImageWithSecurityAlert:NO
                                                updateAvailable:NO
                                                      recording:NO
                                                 darkAppearance:NO];
  BOOL cornersClear = yw_image_corners_transparent(idleImg);
  NSInteger crispInkPx = 0;
  NSInteger midInkPx = 0;
  NSBitmapImageRep *rep = nil;
  for (NSImageRep *r in idleImg.representations)
  {
    if ([r isKindOfClass:[NSBitmapImageRep class]])
    {
      rep = (NSBitmapImageRep *)r;
      break;
    }
  }
  if (rep != nil)
  {
    for (NSInteger y = 0; y < rep.pixelsHigh; y++)
    {
      for (NSInteger x = 0; x < rep.pixelsWide; x++)
      {
        NSColor *c = [[rep colorAtX:x y:y] colorUsingColorSpace:[NSColorSpace sRGBColorSpace]];
        if (c != nil)
        {
          if (c.alphaComponent > 0.5)
          {
            midInkPx++;
          }
          if (c.alphaComponent >= 0.95)
          {
            crispInkPx++;
          }
        }
      }
    }
  }
  NSInteger totalPx = (rep != nil) ? (rep.pixelsWide * rep.pixelsHigh) : 0;
  t_check("YW-076-1c: vector ime_icon.pdf renders crisp @2x template with transparent corners",
          idleImg != nil && idleImg.isTemplate && cornersClear && totalPx == 36 * 36 &&
              crispInkPx >= 100 && midInkPx >= 130 && midInkPx <= 650);

  /* 1d) YW-087: Info.plist 指向 ime_icon.tiff，且多分辨率 TIFF 含 @1x(18px) + @2x(>=36px)
   * 纯黑单色透明模板帧 */
  NSDictionary *infoPlist = [NSDictionary dictionaryWithContentsOfFile:@YW_MAC_INFO_PLIST];
  BOOL plistUsesTiff =
      ([infoPlist[@"tsInputMethodIconFileKey"] isKindOfClass:[NSString class]] &&
       [(NSString *)infoPlist[@"tsInputMethodIconFileKey"] isEqualToString:@"ime_icon.tiff"]);
  t_check("YW-087-1a: Info.plist tsInputMethodIconFileKey is ime_icon.tiff", plistUsesTiff);

  NSImage *tiffImg = [[NSImage alloc] initWithContentsOfFile:@YW_MAC_IME_ICON_TIFF];
  NSBitmapImageRep *tiff1x = nil;
  NSBitmapImageRep *tiff2x = nil;
  for (NSImageRep *r in tiffImg.representations)
  {
    if (![r isKindOfClass:[NSBitmapImageRep class]])
    {
      continue;
    }
    NSBitmapImageRep *br = (NSBitmapImageRep *)r;
    if (br.pixelsWide == 18 && br.pixelsHigh == 18 && tiff1x == nil)
    {
      tiff1x = br;
    }
    else if (br.pixelsWide >= 36 && br.pixelsHigh >= 36 && tiff2x == nil)
    {
      tiff2x = br;
    }
  }
  BOOL tiff1xOk = (tiff1x != nil && fabs(tiff1x.size.width - 18.0) < 0.5 &&
                   fabs(tiff1x.size.height - 18.0) < 0.5 &&
                   yw_bitmap_rep_corners_transparent(tiff1x));
  BOOL tiff2xCornersOk = (tiff2x != nil && fabs(tiff2x.size.width - 18.0) < 0.5 &&
                          fabs(tiff2x.size.height - 18.0) < 0.5 &&
                          yw_bitmap_rep_corners_transparent(tiff2x));
  NSInteger tiff2xCrispInk = 0;
  NSInteger tiff2xMidInk = 0;
  BOOL tiff2xMonochrome = YES;
  if (tiff2x != nil)
  {
    for (NSInteger y = 0; y < tiff2x.pixelsHigh; y++)
    {
      for (NSInteger x = 0; x < tiff2x.pixelsWide; x++)
      {
        NSColor *c =
            [[tiff2x colorAtX:x y:y] colorUsingColorSpace:[NSColorSpace sRGBColorSpace]];
        if (c != nil)
        {
          if (c.alphaComponent > 0.5)
          {
            tiff2xMidInk++;
          }
          if (c.alphaComponent >= 0.95)
          {
            tiff2xCrispInk++;
          }
          if (c.alphaComponent > 0.05 &&
              (c.redComponent > 0.02 || c.greenComponent > 0.02 || c.blueComponent > 0.02))
          {
            tiff2xMonochrome = NO;
          }
        }
      }
    }
  }
  t_check("YW-087-1b: ime_icon.tiff has @1x(18px) + @2x(>=36px) 18pt monochrome reps with "
          "transparent corners and crisp ink",
          tiffImg != nil && tiffImg.representations.count >= 2u && tiff1xOk && tiff2xCornersOk &&
              tiff2xMonochrome && tiff2xCrispInk >= 100 && tiff2xMidInk >= 130 &&
              tiff2xMidInk <= 650);

  /* 2) 设置窗多屏/跨空间钳制 + 3) 菜单切换语音输入 1.5s 轻提示 */
  t_mock_srv_st srv;
  memset(&srv, 0, sizeof(srv));
  srv.iListenFd = -1;
  atomic_init(&srv.iStop, 0);
  atomic_init(&srv.iHangMode, 0);
  (void)snprintf(srv.acSockPath, sizeof(srv.acSockPath), "/tmp/yw_mac_yw076_%d.sock", (int)getpid());
  (void)unlink(srv.acSockPath);

  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un addr;
  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  memcpy(addr.sun_path, srv.acSockPath, strlen(srv.acSockPath) + 1u);
  int okBind = (fd >= 0 && bind(fd, (const struct sockaddr *)&addr, (socklen_t)sizeof(addr)) == 0 &&
                listen(fd, 4) == 0);
  t_check("YW-076: mock server bind/listen", okBind != 0);
  if (!okBind)
  {
    if (fd >= 0)
    {
      close(fd);
    }
    return;
  }
  srv.iListenFd = fd;
  pthread_create(&srv.stTid, NULL, t_mock_srv_main, &srv);

  NSString *ep = [NSString stringWithUTF8String:srv.acSockPath];
  YWMacUdsClient *client = [[YWMacUdsClient alloc] initWithEndpoint:ep
                                                               role:YW_CLIENT_ROLE_TRAY_PANEL];
  YWMacStatusPopover *pop = [[YWMacStatusPopover alloc] initWithClient:client installStatusItem:NO];
  [pop refreshFromDaemon];

  t_check("YW-076-2a: settingsWindow has MoveToActiveSpace collectionBehavior",
          pop.settingsWindow != nil &&
              ((pop.settingsWindow.collectionBehavior & NSWindowCollectionBehaviorMoveToActiveSpace) !=
               0u));

  /* 首次显示设置 _hasPositionedSettingsWindow = YES，再模拟显示器重配被甩到 (-5000, -5000) */
  [pop showSettingsWindow];
  [pop closeSettingsWindow];
  [pop.settingsWindow setFrameOrigin:NSMakePoint(-5000.0, -5000.0)];
  [pop showSettingsWindow];
  [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.03]];

  NSArray<NSScreen *> *screens = [NSScreen screens];
  if (screens.count > 0u)
  {
    NSRect recovered = pop.settingsWindow.frame;
    CGFloat winArea = recovered.size.width * recovered.size.height;
    CGFloat bestArea = 0.0;
    for (NSScreen *scr in screens)
    {
      NSRect inter = NSIntersectionRect(recovered, scr.visibleFrame);
      CGFloat area = inter.size.width * inter.size.height;
      if (area > bestArea)
      {
        bestArea = area;
      }
    }
    t_check("YW-076-2b: offscreen (-5000,-5000) settingsWindow clamped back into active screen",
            pop.isSettingsWindowVisible && winArea > 1.0 && bestArea >= winArea * 0.99 &&
                recovered.origin.x > -4000.0 && recovered.origin.y > -4000.0);

    /* 再测部分越界（贴右侧几乎出屏）-> showSettingsWindow 自动钳回屏内 */
    NSScreen *refScr = pop.settingsWindow.screen ?: screens.firstObject;
    if (refScr != nil)
    {
      NSRect vis = refScr.visibleFrame;
      [pop closeSettingsWindow];
      [pop.settingsWindow setFrameOrigin:NSMakePoint(NSMaxX(vis) - 24.0, NSMinY(vis) + 60.0)];
      [pop showSettingsWindow];
      NSRect clamped = pop.settingsWindow.frame;
      t_check("YW-076-2c: partially offscreen settingsWindow clamped inside visibleFrame",
              pop.isSettingsWindowVisible && NSMaxX(clamped) <= NSMaxX(vis) + 0.5 &&
                  NSMinX(clamped) >= NSMinX(vis) - 0.5);
    }
  }
  [pop closeSettingsWindow];

  /* 3) 菜单切换语音输入（开 -> 关 -> 开）触发 1.5s 轻提示且无崩溃 */
  [YiweiInputController setSharedImeClientForTesting:client];
  [YiweiInputController setSharedStatusPopoverForTesting:pop];
  YiweiInputController *ctrl = [[YiweiInputController alloc] initWithServer:nil
                                                                   delegate:nil
                                                                     client:nil];
  NSMenu *menu = [ctrl menu];
  NSMenuItem *voiceItem = nil;
  for (NSMenuItem *it in menu.itemArray)
  {
    if (it.action == @selector(onMenuToggleVoice:))
    {
      voiceItem = it;
      break;
    }
  }
  t_check("YW-076-3a: voice toggle menu item located",
          voiceItem != nil && voiceItem.action == @selector(onMenuToggleVoice:));
  if (voiceItem != nil)
  {
    YWMacVoiceWindow *vw = [YWMacVoiceWindow sharedWindow];
    [vw hide];

    t_invoke_menu_item_on_ctrl(voiceItem, ctrl, nil); /* ON -> OFF */
    t_check("YW-076-3b: menu toggle voice OFF updates state and shows 1.5s pill toast",
            !pop.snapshot.voiceEnabled && vw.isVisible &&
                [vw.voiceView.pillToastText isEqualToString:@"语音输入已关闭"] &&
                fabs(vw.pendingAutoHideDurationSec - 1.5) < 0.05);

    t_invoke_menu_item_on_ctrl(voiceItem, ctrl, nil); /* OFF -> ON */
    t_check("YW-076-3c: menu toggle voice ON updates state and shows 1.5s pill toast",
            pop.snapshot.voiceEnabled && vw.isVisible &&
                [vw.voiceView.pillToastText isEqualToString:@"语音输入已开启"] &&
                fabs(vw.pendingAutoHideDurationSec - 1.5) < 0.05);

    [vw hide];
  }

  [YiweiInputController setSharedStatusPopoverForTesting:nil];
  [YiweiInputController setSharedImeClientForTesting:nil];
  atomic_store(&srv.iStop, 1);
  pthread_join(srv.stTid, NULL);
  close(srv.iListenFd);
  (void)unlink(srv.acSockPath);
}

@interface YWTest083ConfirmSpyClient : YWMacUdsClient
@property(nonatomic, strong, readonly) NSMutableArray<NSDictionary *> *confirmCalls;
@end

@implementation YWTest083ConfirmSpyClient
- (instancetype)initWithEndpoint:(NSString *)endpoint role:(yw_client_role_et)role
{
  self = [super initWithEndpoint:endpoint role:role];
  if (self != nil)
  {
    _confirmCalls = [NSMutableArray array];
  }
  return self;
}
- (BOOL)p2ShareConfirmPeer:(NSString *)peerId allow:(BOOL)allow
{
  [_confirmCalls addObject:@{@"peerId" : (peerId ?: @""), @"allow" : @(allow)}];
  return YES;
}
@end

@interface YWTest083SyncFlags : NSObject
{
@public
  _Atomic int flagA;
  _Atomic int flagB;
  _Atomic int flagC;
  _Atomic int done;
}
@end

@implementation YWTest083SyncFlags
@end

static void t_yw083_stop_modal_with_code(NSModalResponse code)
{
  [NSApp stopModalWithCode:code];
  NSEvent *wake = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                     location:NSZeroPoint
                                modifierFlags:0
                                    timestamp:0
                                 windowNumber:0
                                      context:nil
                                      subtype:0
                                        data1:0
                                        data2:0];
  [NSApp postEvent:wake atStart:NO];
}

static BOOL t_yw083_sync_on_main_modal_safe(dispatch_block_t block, int64_t timeoutMs)
{
  dispatch_semaphore_t sem = dispatch_semaphore_create(0);
  NSArray<NSRunLoopMode> *modes =
      @[ NSDefaultRunLoopMode, NSRunLoopCommonModes, NSModalPanelRunLoopMode ];
  CFRunLoopPerformBlock(CFRunLoopGetMain(), (__bridge CFTypeRef)modes, ^{
    block();
    dispatch_semaphore_signal(sem);
  });
  CFRunLoopWakeUp(CFRunLoopGetMain());
  return (dispatch_semaphore_wait(
              sem, dispatch_time(DISPATCH_TIME_NOW, timeoutMs * NSEC_PER_MSEC)) == 0);
}

static BOOL t_yw083_wait_active_ask(YWMacUnifiedPanel *up, NSString *wantPeerId, int64_t timeoutMs)
{
  uint64_t deadline = yw_mac_mono_ms() + (uint64_t)timeoutMs;
  while (yw_mac_mono_ms() < deadline)
  {
    __block BOOL matched = NO;
    if (t_yw083_sync_on_main_modal_safe(
            ^{
              if (wantPeerId == nil)
              {
                matched = (up.activeAskPeerId == nil);
              }
              else
              {
                matched = [up.activeAskPeerId isEqualToString:wantPeerId];
              }
            },
            200))
    {
      if (matched)
      {
        return YES;
      }
    }
    usleep(10000u);
  }
  return NO;
}

static dispatch_source_t t_yw083_start_watchdog(YWMacUnifiedPanel *up, int64_t timeoutMs)
{
  dispatch_source_t tmr = dispatch_source_create(
      DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0));
  dispatch_source_set_timer(tmr, dispatch_time(DISPATCH_TIME_NOW, timeoutMs * NSEC_PER_MSEC),
                            DISPATCH_TIME_FOREVER, 50 * NSEC_PER_MSEC);
  dispatch_source_set_event_handler(tmr, ^{
    NSArray<NSRunLoopMode> *modes =
        @[ NSDefaultRunLoopMode, NSRunLoopCommonModes, NSModalPanelRunLoopMode ];
    CFRunLoopPerformBlock(CFRunLoopGetMain(), (__bridge CFTypeRef)modes, ^{
      if (up.activeAskPeerId != nil)
      {
        [NSApp abortModal];
      }
    });
    CFRunLoopWakeUp(CFRunLoopGetMain());
  });
  dispatch_resume(tmr);
  return tmr;
}

static void t_yw083_pump_until_done(YWTest083SyncFlags *flags, int64_t maxMs)
{
  uint64_t deadline = yw_mac_mono_ms() + (uint64_t)maxMs;
  while (atomic_load(&flags->done) == 0 && yw_mac_mono_ms() < deadline)
  {
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
  }
  [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
}

static void test_yw083_mac_ask_cancel_main_thread_and_peer_guard(void)
{
  /* Case 1: 后台线程不匹配 ASK_CANCEL 不误关，匹配 ASK_CANCEL 主线程安全 abortModal 清状态 */
  {
    YWTest083ConfirmSpyClient *client =
        [[YWTest083ConfirmSpyClient alloc] initWithEndpoint:@"/tmp/yw_p2_unused_083_1.sock"
                                                       role:YW_CLIENT_ROLE_TRAY_PANEL];
    YWMacUnifiedPanel *up = [[YWMacUnifiedPanel alloc] initWithClient:client];
    YWTest083SyncFlags *flags = [[YWTest083SyncFlags alloc] init];
    dispatch_semaphore_t bgDone = dispatch_semaphore_create(0);
    dispatch_source_t wd = t_yw083_start_watchdog(up, 2500);
    yw_shell_share_ev_st evAsk;
    yw_shell_share_ev_st evCancelWrong;
    yw_shell_share_ev_st evCancelMatch;

    memset(&evAsk, 0, sizeof(evAsk));
    evAsk.u8Kind = YW_SHARE_EV_ASK;
    strlcpy(evAsk.acPeerId, "peer-ask-083", sizeof(evAsk.acPeerId));
    strlcpy(evAsk.acPeerName, "Peer-A-083", sizeof(evAsk.acPeerName));

    memset(&evCancelWrong, 0, sizeof(evCancelWrong));
    evCancelWrong.u8Kind = YW_SHARE_EV_ASK_CANCEL;
    strlcpy(evCancelWrong.acPeerId, "peer-other-999", sizeof(evCancelWrong.acPeerId));

    memset(&evCancelMatch, 0, sizeof(evCancelMatch));
    evCancelMatch.u8Kind = YW_SHARE_EV_ASK_CANCEL;
    strlcpy(evCancelMatch.acPeerId, "peer-ask-083", sizeof(evCancelMatch.acPeerId));

    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
      if (t_yw083_wait_active_ask(up, @"peer-ask-083", 1200))
      {
        [up udsClient:client didReceiveShareEvent:&evCancelWrong];
        (void)t_yw083_sync_on_main_modal_safe(
            ^{
              if ([up.activeAskPeerId isEqualToString:@"peer-ask-083"])
              {
                atomic_store(&flags->flagA, 1);
              }
            },
            500);
        [up udsClient:client didReceiveShareEvent:&evCancelMatch];
        atomic_store(&flags->flagB, 1);
        (void)t_yw083_wait_active_ask(up, nil, 1200);
      }
      atomic_store(&flags->done, 1);
      dispatch_semaphore_signal(bgDone);
    });

    [up udsClient:client didReceiveShareEvent:&evAsk];
    t_yw083_pump_until_done(flags, 2000);
    (void)dispatch_semaphore_wait(
        bgDone, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(1000 * NSEC_PER_MSEC)));
    dispatch_source_cancel(wd);

    t_check("YW-083-Mac-1: mismatched peerId ASK_CANCEL does not close active ask modal",
            atomic_load(&flags->flagA) == 1);
    t_check(
        "YW-083-Mac-2: background-thread matching ASK_CANCEL safely aborts modal & clears state",
        atomic_load(&flags->flagB) == 1 && up.activeAskPeerId == nil &&
            client.confirmCalls.count == 0u);
  }

  /* Case 2: 双端并发 evAskA + evAskB 绝不重入覆写 _activeAskPeerId，串行弹出且双端 confirm 准确 */
  {
    YWTest083ConfirmSpyClient *client =
        [[YWTest083ConfirmSpyClient alloc] initWithEndpoint:@"/tmp/yw_p2_unused_083_2.sock"
                                                       role:YW_CLIENT_ROLE_TRAY_PANEL];
    YWMacUnifiedPanel *up = [[YWMacUnifiedPanel alloc] initWithClient:client];
    YWTest083SyncFlags *flags = [[YWTest083SyncFlags alloc] init];
    dispatch_semaphore_t bgDone = dispatch_semaphore_create(0);
    dispatch_source_t wd = t_yw083_start_watchdog(up, 3000);
    yw_shell_share_ev_st evAskA;
    yw_shell_share_ev_st evAskB;

    memset(&evAskA, 0, sizeof(evAskA));
    evAskA.u8Kind = YW_SHARE_EV_ASK;
    strlcpy(evAskA.acPeerId, "peer-conc-A", sizeof(evAskA.acPeerId));
    strlcpy(evAskA.acPeerName, "MacA", sizeof(evAskA.acPeerName));

    memset(&evAskB, 0, sizeof(evAskB));
    evAskB.u8Kind = YW_SHARE_EV_ASK;
    strlcpy(evAskB.acPeerId, "peer-conc-B", sizeof(evAskB.acPeerId));
    strlcpy(evAskB.acPeerName, "WinB", sizeof(evAskB.acPeerName));

    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
      if (t_yw083_wait_active_ask(up, @"peer-conc-A", 1200))
      {
        /* 在 Peer A 模态运行期间投递 Peer B 的 ASK */
        [up udsClient:client didReceiveShareEvent:&evAskB];
        (void)t_yw083_sync_on_main_modal_safe(
            ^{
              if ([up.activeAskPeerId isEqualToString:@"peer-conc-A"] && up.pendingAskCount == 1u)
              {
                atomic_store(&flags->flagA, 1);
              }
              t_yw083_stop_modal_with_code(NSAlertFirstButtonReturn);
            },
            500);
        if (t_yw083_wait_active_ask(up, @"peer-conc-B", 1500))
        {
          atomic_store(&flags->flagB, 1);
          (void)t_yw083_sync_on_main_modal_safe(
              ^{
                if (client.confirmCalls.count == 1u)
                {
                  atomic_store(&flags->flagC, 1);
                }
                t_yw083_stop_modal_with_code(NSAlertSecondButtonReturn);
              },
              500);
          (void)t_yw083_wait_active_ask(up, nil, 1500);
        }
      }
      atomic_store(&flags->done, 1);
      dispatch_semaphore_signal(bgDone);
    });

    [up udsClient:client didReceiveShareEvent:&evAskA];
    t_yw083_pump_until_done(flags, 2500);
    (void)dispatch_semaphore_wait(
        bgDone, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(1000 * NSEC_PER_MSEC)));
    dispatch_source_cancel(wd);

    BOOL confirmsOk = (client.confirmCalls.count == 2u &&
                       [client.confirmCalls[0][@"peerId"] isEqualToString:@"peer-conc-A"] &&
                       [client.confirmCalls[0][@"allow"] boolValue] &&
                       [client.confirmCalls[1][@"peerId"] isEqualToString:@"peer-conc-B"] &&
                       ![client.confirmCalls[1][@"allow"] boolValue]);
    t_check("YW-083-Mac-3: concurrent Peer B ASK queues without overwriting active Peer A modal",
            atomic_load(&flags->flagA) == 1);
    t_check(
        "YW-083-Mac-4: Peer B modal drains serially after Peer A & both confirms fire accurately",
        atomic_load(&flags->flagB) == 1 && atomic_load(&flags->flagC) == 1 &&
            up.activeAskPeerId == nil && up.pendingAskCount == 0u && confirmsOk);
  }

  /* Case 3: 排队期取消：Peer A 模态期间投递 Peer B ASK + ASK_CANCEL，Peer A 结束后 Peer B 不弹窗 */
  {
    YWTest083ConfirmSpyClient *client =
        [[YWTest083ConfirmSpyClient alloc] initWithEndpoint:@"/tmp/yw_p2_unused_083_3.sock"
                                                       role:YW_CLIENT_ROLE_TRAY_PANEL];
    YWMacUnifiedPanel *up = [[YWMacUnifiedPanel alloc] initWithClient:client];
    YWTest083SyncFlags *flags = [[YWTest083SyncFlags alloc] init];
    dispatch_semaphore_t bgDone = dispatch_semaphore_create(0);
    dispatch_source_t wd = t_yw083_start_watchdog(up, 2500);
    yw_shell_share_ev_st evAskA;
    yw_shell_share_ev_st evAskB;
    yw_shell_share_ev_st evCancelB;

    memset(&evAskA, 0, sizeof(evAskA));
    evAskA.u8Kind = YW_SHARE_EV_ASK;
    strlcpy(evAskA.acPeerId, "peer-qcancel-A", sizeof(evAskA.acPeerId));
    strlcpy(evAskA.acPeerName, "MacA2", sizeof(evAskA.acPeerName));

    memset(&evAskB, 0, sizeof(evAskB));
    evAskB.u8Kind = YW_SHARE_EV_ASK;
    strlcpy(evAskB.acPeerId, "peer-qcancel-B", sizeof(evAskB.acPeerId));
    strlcpy(evAskB.acPeerName, "WinB2", sizeof(evAskB.acPeerName));

    memset(&evCancelB, 0, sizeof(evCancelB));
    evCancelB.u8Kind = YW_SHARE_EV_ASK_CANCEL;
    strlcpy(evCancelB.acPeerId, "peer-qcancel-B", sizeof(evCancelB.acPeerId));

    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
      if (t_yw083_wait_active_ask(up, @"peer-qcancel-A", 1200))
      {
        [up udsClient:client didReceiveShareEvent:&evAskB];
        (void)t_yw083_sync_on_main_modal_safe(
            ^{
              if ([up.activeAskPeerId isEqualToString:@"peer-qcancel-A"] &&
                  up.pendingAskCount == 1u)
              {
                atomic_store(&flags->flagA, 1);
              }
            },
            500);
        [up udsClient:client didReceiveShareEvent:&evCancelB];
        (void)t_yw083_sync_on_main_modal_safe(
            ^{
              if ([up.activeAskPeerId isEqualToString:@"peer-qcancel-A"] &&
                  up.pendingAskCount == 0u)
              {
                atomic_store(&flags->flagB, 1);
              }
              t_yw083_stop_modal_with_code(NSAlertFirstButtonReturn);
            },
            500);
        (void)t_yw083_wait_active_ask(up, nil, 1200);
      }
      atomic_store(&flags->done, 1);
      dispatch_semaphore_signal(bgDone);
    });

    [up udsClient:client didReceiveShareEvent:&evAskA];
    t_yw083_pump_until_done(flags, 2000);
    (void)dispatch_semaphore_wait(
        bgDone, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(1000 * NSEC_PER_MSEC)));
    dispatch_source_cancel(wd);

    BOOL onlyPeerAConfirmed =
        (client.confirmCalls.count == 1u &&
         [client.confirmCalls[0][@"peerId"] isEqualToString:@"peer-qcancel-A"] &&
         [client.confirmCalls[0][@"allow"] boolValue]);
    t_check("YW-083-Mac-5: queued Peer B ASK_CANCEL removes queued ask without disturbing Peer A",
            atomic_load(&flags->flagA) == 1 && atomic_load(&flags->flagB) == 1);
    t_check("YW-083-Mac-6: canceled queued Peer B does not pop up after Peer A finishes",
            up.activeAskPeerId == nil && up.pendingAskCount == 0u && onlyPeerAConfirmed);
  }
}

static void test_mac_multiscreen_voice_and_orb_recovery(void)
{
  /* 1. 语音胶囊跨屏相对锚点映射（正/负坐标副屏 + 边界严格 clamp + NaN 防护） */
  NSRect vfA = NSMakeRect(0.0, 25.0, 1440.0, 875.0);
  NSRect vfRight = NSMakeRect(1440.0, 0.0, 1920.0, 1055.0);
  NSRect vfLeftNeg = NSMakeRect(-1920.0, 100.0, 1920.0, 980.0);
  NSRect vfShort = NSMakeRect(0.0, 25.0, 1280.0, 700.0);
  NSSize pillSz = NSMakeSize(128.0, 58.0);

  CGFloat relX = -1.0;
  CGFloat bottomInset = -1.0;
  yw_mac_voice_anchor_to_relative(NSMakePoint(360.0, 65.0), vfA, &relX, &bottomInset);
  t_check("multiscreen-voice-1: converts screen-A anchor to relX=0.25 bottomInset=40",
          fabs(relX - 0.25) < 0.001 && fabs(bottomInset - 40.0) < 0.001);

  NSRect fRight = yw_mac_voice_frame_for_relative_anchor(relX, bottomInset, pillSz, vfRight);
  t_check("multiscreen-voice-2: maps (0.25, 40) onto right secondary screen visibleFrame",
          fabs(NSMidX(fRight) - 1920.0) <= 1.0 && fabs(NSMinY(fRight) - 40.0) <= 1.0 &&
              NSContainsRect(vfRight, fRight));

  NSRect fLeft = yw_mac_voice_frame_for_relative_anchor(relX, bottomInset, pillSz, vfLeftNeg);
  t_check("multiscreen-voice-3: maps (0.25, 40) onto negative-origin left secondary screen",
          fabs(NSMidX(fLeft) - (-1440.0)) <= 1.0 && fabs(NSMinY(fLeft) - 140.0) <= 1.0 &&
              NSContainsRect(vfLeftNeg, fLeft));

  NSRect fClampL = yw_mac_voice_frame_for_relative_anchor(0.0, 8.0, pillSz, vfRight);
  NSRect fClampR = yw_mac_voice_frame_for_relative_anchor(1.0, 8.0, pillSz, vfRight);
  NSRect fClampTop = yw_mac_voice_frame_for_relative_anchor(0.5, 1100.0, pillSz, vfShort);
  NSRect fClampNaN =
      yw_mac_voice_frame_for_relative_anchor((CGFloat)NAN, (CGFloat)NAN, pillSz, vfA);
  t_check("multiscreen-voice-4: extreme relX/bottomInset/NaN strictly clamped inside visibleFrame",
          fabs(NSMinX(fClampL) - NSMinX(vfRight)) <= 1.0 && NSContainsRect(vfRight, fClampL) &&
              fabs(NSMaxX(fClampR) - NSMaxX(vfRight)) <= 1.0 && NSContainsRect(vfRight, fClampR) &&
              fabs(NSMaxY(fClampTop) - NSMaxY(vfShort)) <= 1.0 &&
              NSContainsRect(vfShort, fClampTop) && NSContainsRect(vfA, fClampNaN));

  /* 2. YWMacVoiceWindow 拖拽更新相对偏移 + 切屏通知自动拉回可见区 */
  YWMacVoiceWindow *vw = [YWMacVoiceWindow sharedWindow];
  [YWMacVoiceWindow setPersistAnchorForTesting:NO];
  [vw resetAnchorForTesting];
  [vw hide];

  YWMacVoiceEvent *recEv = [[YWMacVoiceEvent alloc] init];
  recEv.utterId = 8401u;
  recEv.state = YWMacVoiceStateRec;
  recEv.audioLevel = 45u;
  [vw updateWithVoiceEvent:recEv caret:NSZeroRect onCancel:nil];

  NSScreen *activeScr = nil;
  NSPoint curMouse = [NSEvent mouseLocation];
  for (NSScreen *scr in [NSScreen screens])
  {
    if (NSPointInRect(curMouse, scr.frame))
    {
      activeScr = scr;
      break;
    }
  }
  if (activeScr == nil)
  {
    activeScr = [NSScreen mainScreen] ?: [NSScreen screens].firstObject;
  }

  if (activeScr != nil)
  {
    NSRect vf = activeScr.visibleFrame;
    NSRect curF = vw.panelFrame;
    CGFloat wantMidX = round(NSMinX(vf) + NSWidth(vf) * 0.25);
    CGFloat wantMinY = round(NSMinY(vf) + 48.0);
    NSRect dragged =
        NSMakeRect(round(wantMidX - curF.size.width / 2.0), wantMinY, curF.size.width,
                   curF.size.height);
    if (vw.voiceView.onDragEnded != nil)
    {
      vw.voiceView.onDragEnded(dragged);
    }
    BOOL dragRelOk =
        (fabs(vw.anchorRelX - 0.25) < 0.02 && fabs(vw.anchorBottomInset - 48.0) < 2.0);

    /* 模拟副屏断开：将胶囊置于不存在的屏幕坐标后投递屏幕拓扑变化通知 */
    [vw setAnchorMidBottomForTesting:NSMakePoint(99999.0, 99999.0)];
    BOOL offscreenBefore = (NSMinX(vw.panelFrame) > 50000.0);
    [[NSNotificationCenter defaultCenter]
        postNotificationName:NSApplicationDidChangeScreenParametersNotification
                      object:NSApp];
    NSRect recoveredF = vw.panelFrame;
    BOOL recoveredOk = (NSContainsRect(vf, recoveredF) &&
                        fabs(NSMidX(recoveredF) - wantMidX) <= 2.0 &&
                        fabs(NSMinY(recoveredF) - wantMinY) <= 2.0);
    t_check("multiscreen-voice-5: drag updates relative anchor & screen-change pulls back cleanly",
            dragRelOk && offscreenBefore && recoveredOk);

    /* 隐藏再弹出（hidden -> visible）按相对偏移重新映射且严格落在可见区内 */
    [vw hide];
    [vw updateWithVoiceEvent:recEv caret:NSZeroRect onCancel:nil];
    NSRect reopenF = vw.panelFrame;
    t_check("multiscreen-voice-6: hidden->visible remaps relative anchor into active visibleFrame",
            vw.isVisible && NSContainsRect(vf, reopenF) &&
                fabs(NSMidX(reopenF) - wantMidX) <= 2.0 &&
                fabs(NSMinY(reopenF) - wantMinY) <= 2.0);

    /* P1 回归：高主屏大 _bottomInset 在较矮屏弹出后，连续 REC 心跳不跳屏且留在当前可见区 */
    CGFloat tallBottomInset = NSHeight(vf) + 600.0;
    [vw hide];
    [vw setRelativeAnchorForTestingRelX:0.5 bottomInset:tallBottomInset];
    [vw updateWithVoiceEvent:recEv caret:NSZeroRect onCancel:nil];
    NSRect clampedShowF = vw.panelFrame;
    NSPoint clampedAnchor = vw.anchorMidBottom;
    for (int i = 0; i < 4; i++)
    {
      YWMacVoiceEvent *hbEv = [[YWMacVoiceEvent alloc] init];
      hbEv.utterId = recEv.utterId;
      hbEv.state = YWMacVoiceStateRec;
      hbEv.audioLevel = (uint8_t)(20 + i * 20);
      [vw updateWithVoiceEvent:hbEv caret:NSZeroRect onCancel:nil];
    }
    NSRect afterHeartbeatF = vw.panelFrame;
    t_check("multiscreen-voice-7: large bottomInset clamps anchor & REC heartbeats stay on screen",
            vw.isVisible && NSContainsRect(vf, clampedShowF) &&
                NSPointInRect(clampedAnchor, vf) &&
                fabs(clampedAnchor.x - round(NSMidX(clampedShowF))) <= 1.0 &&
                fabs(clampedAnchor.y - round(NSMinY(clampedShowF))) <= 1.0 &&
                NSContainsRect(vf, afterHeartbeatF) &&
                NSEqualRects(clampedShowF, afterHeartbeatF) &&
                fabs(vw.anchorBottomInset - tallBottomInset) < 0.5);
  }
  [vw hide];
  [vw resetAnchorForTesting];
  [YWMacVoiceWindow setPersistAnchorForTesting:YES];

  /* 3. 悬浮控台球纯逻辑双屏切单屏回拉与贴边扇形方向重算 */
  NSPoint clampedRight = yw_mac_orb_clamp_center_in_rect(NSMakePoint(2500.0, 500.0), vfA);
  CGFloat angRight = yw_mac_orb_fan_angle_for_center(clampedRight, vfA);
  NSPoint clampedTopLeft = yw_mac_orb_clamp_center_in_rect(NSMakePoint(-800.0, 1400.0), vfA);
  CGFloat angTopLeft = yw_mac_orb_fan_angle_for_center(clampedTopLeft, vfA);
  t_check("multiscreen-orb-1: clamps disconnected screen centers & recomputes fan direction",
          fabs(clampedRight.x - 1414.0) < 0.5 && fabs(clampedRight.y - 500.0) < 0.5 &&
              fabs(angRight - (-3.0 * (CGFloat)M_PI / 4.0)) < 0.001 &&
              fabs(clampedTopLeft.x - 26.0) < 0.5 && fabs(clampedTopLeft.y - 874.0) < 0.5 &&
              fabs(angTopLeft - ((CGFloat)M_PI / 4.0)) < 0.001);

  /* 4. YWMacFloatOrbWindow 实测监听 NSApplicationDidChangeScreenParametersNotification 自动回拉 */
  YWMacFloatOrbWindow *orb = [YWMacFloatOrbWindow sharedWindow];
  [YWMacFloatOrbWindow setPersistAnchorForTesting:NO];
  [orb resetForTesting];
  [orb setEnabled:YES];
  [orb setRingOpen:YES];

  NSScreen *mainScr = [NSScreen mainScreen] ?: [NSScreen screens].firstObject;
  if (mainScr != nil)
  {
    NSRect mvf = mainScr.visibleFrame;
    [orb setOrbCenterForTesting:NSMakePoint(-99999.0, 99999.0)];
    BOOL orbOffBefore = (orb.orbCenterScreen.x < -50000.0);
    [[NSNotificationCenter defaultCenter]
        postNotificationName:NSApplicationDidChangeScreenParametersNotification
                      object:NSApp];
    NSPoint cAfter = orb.orbCenterScreen;
    NSRect pfAfter = orb.panelFrame;
    BOOL orbBackOk = (fabs(cAfter.x - round(NSMinX(mvf) + 26.0)) <= 1.0 &&
                      fabs(cAfter.y - round(NSMaxY(mvf) - 26.0)) <= 1.0 &&
                      fabs(NSMidX(pfAfter) - cAfter.x) <= 1.0 &&
                      fabs(NSMidY(pfAfter) - cAfter.y) <= 1.0 &&
                      fabs(orb.orbView.fanBaseAngleRad - ((CGFloat)M_PI / 4.0)) < 0.001);
    t_check("multiscreen-orb-2: screen-change pulls orb back to main screen & flips fan angle",
            orbOffBefore && orbBackOk);
  }
  [orb resetForTesting];
  [YWMacFloatOrbWindow setPersistAnchorForTesting:YES];
}

typedef struct
{
  CGEventTapLocation tap;
  CGEventType type;
  uint16_t vk;
  CGEventFlags flags;
  int64_t userData;
  BOOL isSynthetic;
  CGEventRef retainedEv;
} t_yw104_captured_ev_st;

static void t_yw104_release_captured(t_yw104_captured_ev_st *arr, NSUInteger count)
{
  for (NSUInteger i = 0u; i < count; i++)
  {
    if (arr[i].retainedEv != NULL)
    {
      CFRelease(arr[i].retainedEv);
      arr[i].retainedEv = NULL;
    }
  }
}

static void t_yw104_pump_until_count(const NSUInteger *countPtr, NSUInteger want, int64_t maxMs)
{
  uint64_t deadline = yw_mac_mono_ms() + (uint64_t)maxMs;
  while (*countPtr < want && yw_mac_mono_ms() < deadline)
  {
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.005]];
  }
}

static void t_yw104_pump_ms(int64_t ms)
{
  uint64_t deadline = yw_mac_mono_ms() + (uint64_t)ms;
  while (yw_mac_mono_ms() < deadline)
  {
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.005]];
  }
}

static void t_yw104_wait_in_flight_idle(int64_t maxMs)
{
  uint64_t deadline = yw_mac_mono_ms() + (uint64_t)maxMs;
  while (yw_mac_is_synthetic_key_in_flight() && yw_mac_mono_ms() < deadline)
  {
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.005]];
  }
}

static BOOL t_yw104_check_4step_combo(const t_yw104_captured_ev_st *evs, NSUInteger count,
                                      uint16_t modVk, uint16_t keyVk, CGEventFlags modFlags)
{
  if (count != 4u)
  {
    return NO;
  }
  const int64_t wantTag = yw_mac_synthetic_event_user_data_tag();
  for (NSUInteger i = 0u; i < 4u; i++)
  {
    if (evs[i].tap != kCGSessionEventTap || !evs[i].isSynthetic || evs[i].userData != wantTag)
    {
      return NO;
    }
  }
  return (evs[0].type == kCGEventFlagsChanged && evs[0].vk == modVk && evs[0].flags == modFlags &&
          evs[1].type == kCGEventKeyDown && evs[1].vk == keyVk && evs[1].flags == modFlags &&
          evs[2].type == kCGEventKeyUp && evs[2].vk == keyVk && evs[2].flags == modFlags &&
          evs[3].type == kCGEventFlagsChanged && evs[3].vk == modVk && evs[3].flags == 0u);
}

static void test_yw104_mac_synthetic_key_closed_sequence_and_guards(void)
{
  /* 确保初始无残留 in_flight */
  t_yw104_wait_in_flight_idle(300);

  /* ---- YW-104-T1: injectTextViaPaste 真实路径（无 pasteInjectHandlerForTesting，仅挂 cgEmitter） ---- */
  t_yw104_captured_ev_st t1Evs[8];
  memset(t1Evs, 0, sizeof(t1Evs));
  __block NSUInteger t1Count = 0u;
  t_yw104_captured_ev_st *t1Buf = t1Evs;
  yw_mac_set_synthetic_cg_emitter_for_testing(
      ^(CGEventTapLocation tap, CGEventRef ev) {
        if (t1Count < 8u && ev != NULL)
        {
          t1Buf[t1Count].tap = tap;
          t1Buf[t1Count].type = CGEventGetType(ev);
          t1Buf[t1Count].vk = (uint16_t)CGEventGetIntegerValueField(ev, kCGKeyboardEventKeycode);
          t1Buf[t1Count].flags = CGEventGetFlags(ev);
          t1Buf[t1Count].userData = CGEventGetIntegerValueField(ev, kCGEventSourceUserData);
          t1Buf[t1Count].isSynthetic = yw_mac_is_synthetic_tap_event(ev);
          t1Buf[t1Count].retainedEv = (CGEventRef)CFRetain(ev);
        }
        t1Count++;
      },
      @(YWMacPhysModNone), @YES);

  NSPasteboard *isoPb = [NSPasteboard pasteboardWithUniqueName];
  [isoPb clearContents];
  [isoPb setString:@"orig-clip" forType:NSPasteboardTypeString];

  YWMacVoiceInjector *inj = [[YWMacVoiceInjector alloc] init];
  [inj injectTextViaPaste:@"一苇语音粘贴测试" delayMs:30 pasteboard:isoPb testHandler:nil];

  NSPasteboardItem *firstItem = isoPb.pasteboardItems.firstObject;
  BOOL pbWriteOk = ([[isoPb stringForType:NSPasteboardTypeString] isEqualToString:@"一苇语音粘贴测试"] &&
                    firstItem != nil &&
                    [firstItem.types containsObject:@"org.nspasteboard.TransientType"] &&
                    [firstItem.types containsObject:@"org.nspasteboard.AutoGeneratedType"]);

  t_yw104_pump_until_count(&t1Count, 4u, 400);
  t_yw104_pump_ms(20);
  BOOL t1SeqOk = t_yw104_check_4step_combo(t1Evs, t1Count, (uint16_t)kVK_Command,
                                           (uint16_t)kVK_ANSI_V, (CGEventFlags)0x00100008u);
  t_check("YW-104-T1: injectTextViaPaste unified to closed 4-step Cmd+V on kCGSessionEventTap",
          pbWriteOk && t1SeqOk);

  /* ---- YW-104-T2: ⌘Z / ⌥⌫ / ⇧↵ 三个组合键精确 4 事件闭合序列与左右设备位 ---- */
  const struct
  {
    const char *label;
    uint16_t vk;
    CGEventFlags reqFlags;
    uint16_t modVk;
    CGEventFlags wantModFlags;
  } kT2Cases[3] = {
      {"Cmd+Z", (uint16_t)kVK_ANSI_Z, kCGEventFlagMaskCommand, (uint16_t)kVK_Command,
       (CGEventFlags)0x00100008u},
      {"Opt+Delete", (uint16_t)kVK_Delete, kCGEventFlagMaskAlternate, (uint16_t)kVK_Option,
       (CGEventFlags)0x00080020u},
      {"Shift+Return", (uint16_t)kVK_Return, kCGEventFlagMaskShift, (uint16_t)kVK_Shift,
       (CGEventFlags)0x00020002u},
  };
  t_yw104_captured_ev_st t2OptEvs[8];
  memset(t2OptEvs, 0, sizeof(t2OptEvs));
  NSUInteger t2OptCount = 0u;
  BOOL t2AllOk = YES;
  for (size_t ci = 0u; ci < 3u; ci++)
  {
    t_yw104_captured_ev_st cap[8];
    memset(cap, 0, sizeof(cap));
    __block NSUInteger cnt = 0u;
    t_yw104_captured_ev_st *capPtr = cap;
    yw_mac_set_synthetic_cg_emitter_for_testing(
        ^(CGEventTapLocation tap, CGEventRef ev) {
          if (cnt < 8u && ev != NULL)
          {
            capPtr[cnt].tap = tap;
            capPtr[cnt].type = CGEventGetType(ev);
            capPtr[cnt].vk = (uint16_t)CGEventGetIntegerValueField(ev, kCGKeyboardEventKeycode);
            capPtr[cnt].flags = CGEventGetFlags(ev);
            capPtr[cnt].userData = CGEventGetIntegerValueField(ev, kCGEventSourceUserData);
            capPtr[cnt].isSynthetic = yw_mac_is_synthetic_tap_event(ev);
            capPtr[cnt].retainedEv = (CGEventRef)CFRetain(ev);
          }
          cnt++;
        },
        @(YWMacPhysModNone), @YES);
    BOOL posted = yw_mac_post_synthetic_key_hold(kT2Cases[ci].vk, kT2Cases[ci].reqFlags, 12, nil);
    t_yw104_pump_until_count(&cnt, 4u, 300);
    t_yw104_pump_ms(15);
    if (!posted || !t_yw104_check_4step_combo(cap, cnt, kT2Cases[ci].modVk, kT2Cases[ci].vk,
                                              kT2Cases[ci].wantModFlags))
    {
      t2AllOk = NO;
    }
    if (ci == 1u)
    {
      memcpy(t2OptEvs, cap, sizeof(cap));
      t2OptCount = cnt;
    }
    else
    {
      t_yw104_release_captured(cap, (cnt < 8u) ? cnt : 8u);
    }
  }
  t_check("YW-104-T2: Cmd+Z / Opt+Delete / Shift+Return emit exact 4-step closed sequences",
          t2AllOk);

  /* ---- YW-104-T3: 纯无修饰键 Delete / Return 仅 2 事件，零 FlagsChanged ---- */
  t_yw104_wait_in_flight_idle(300);
  BOOL t3AllOk = YES;
  const uint16_t kT3Vks[2] = {(uint16_t)kVK_Delete, (uint16_t)kVK_Return};
  for (size_t ci = 0u; ci < 2u; ci++)
  {
    t_yw104_captured_ev_st cap[8];
    memset(cap, 0, sizeof(cap));
    __block NSUInteger cnt = 0u;
    t_yw104_captured_ev_st *capPtr = cap;
    yw_mac_set_synthetic_cg_emitter_for_testing(
        ^(CGEventTapLocation tap, CGEventRef ev) {
          if (cnt < 8u && ev != NULL)
          {
            capPtr[cnt].tap = tap;
            capPtr[cnt].type = CGEventGetType(ev);
            capPtr[cnt].vk = (uint16_t)CGEventGetIntegerValueField(ev, kCGKeyboardEventKeycode);
            capPtr[cnt].flags = CGEventGetFlags(ev);
            capPtr[cnt].userData = CGEventGetIntegerValueField(ev, kCGEventSourceUserData);
            capPtr[cnt].isSynthetic = yw_mac_is_synthetic_tap_event(ev);
          }
          cnt++;
        },
        @(YWMacPhysModLShift), @YES);
    BOOL posted = yw_mac_post_synthetic_key_hold(kT3Vks[ci], 0u, 10, nil);
    BOOL notInFlight = !yw_mac_is_synthetic_key_in_flight();
    t_yw104_pump_until_count(&cnt, 2u, 300);
    t_yw104_pump_ms(15);
    if (!posted || !notInFlight || cnt != 2u || cap[0].tap != kCGSessionEventTap ||
        cap[1].tap != kCGSessionEventTap || !cap[0].isSynthetic || !cap[1].isSynthetic ||
        cap[0].type != kCGEventKeyDown || cap[0].vk != kT3Vks[ci] || cap[0].flags != 0u ||
        cap[1].type != kCGEventKeyUp || cap[1].vk != kT3Vks[ci] || cap[1].flags != 0u)
    {
      t3AllOk = NO;
    }
  }
  t_check("YW-104-T3: unmodified Delete/Return emit 2 events only with flags=0 and no FlagsChanged",
          t3AllOk);

  /* ---- YW-104-T4: 多修饰键 ⌘⇧Z 严格 6 事件栈序（纯函数 + 实发射双验） ---- */
  {
    yw_mac_synth_event_step_st dSteps[6];
    yw_mac_synth_event_step_st uSteps[6];
    uint8_t added = 0u;
    size_t dn = yw_mac_plan_synthetic_key_down_steps(
        (uint16_t)kVK_ANSI_Z, (kCGEventFlagMaskCommand | kCGEventFlagMaskShift), YWMacPhysModNone,
        dSteps, &added);
    size_t un = yw_mac_plan_synthetic_key_up_steps(
        (uint16_t)kVK_ANSI_Z, (kCGEventFlagMaskCommand | kCGEventFlagMaskShift), YWMacPhysModNone,
        added, YWMacPhysModNone, uSteps);
    BOOL planOk = (dn == 3u && un == 3u &&
                   added == (uint8_t)(YWMacPhysModLShift | YWMacPhysModLCmd) &&
                   dSteps[0].type == kCGEventFlagsChanged && dSteps[0].vk == kVK_Shift &&
                   dSteps[0].flags == 0x00020002u && dSteps[1].type == kCGEventFlagsChanged &&
                   dSteps[1].vk == kVK_Command && dSteps[1].flags == 0x0012000au &&
                   dSteps[2].type == kCGEventKeyDown && dSteps[2].vk == kVK_ANSI_Z &&
                   dSteps[2].flags == 0x0012000au && uSteps[0].type == kCGEventKeyUp &&
                   uSteps[0].vk == kVK_ANSI_Z && uSteps[0].flags == 0x0012000au &&
                   uSteps[1].type == kCGEventFlagsChanged && uSteps[1].vk == kVK_Command &&
                   uSteps[1].flags == 0x00020002u && uSteps[2].type == kCGEventFlagsChanged &&
                   uSteps[2].vk == kVK_Shift && uSteps[2].flags == 0u);

    t_yw104_captured_ev_st cap[8];
    memset(cap, 0, sizeof(cap));
    __block NSUInteger cnt = 0u;
    t_yw104_captured_ev_st *capPtr = cap;
    yw_mac_set_synthetic_cg_emitter_for_testing(
        ^(CGEventTapLocation tap, CGEventRef ev) {
          if (cnt < 8u && ev != NULL)
          {
            capPtr[cnt].tap = tap;
            capPtr[cnt].type = CGEventGetType(ev);
            capPtr[cnt].vk = (uint16_t)CGEventGetIntegerValueField(ev, kCGKeyboardEventKeycode);
            capPtr[cnt].flags = CGEventGetFlags(ev);
            capPtr[cnt].isSynthetic = yw_mac_is_synthetic_tap_event(ev);
          }
          cnt++;
        },
        @(YWMacPhysModNone), @YES);
    (void)yw_mac_post_synthetic_key_hold((uint16_t)kVK_ANSI_Z,
                                         (kCGEventFlagMaskCommand | kCGEventFlagMaskShift), 10,
                                         nil);
    t_yw104_pump_until_count(&cnt, 6u, 300);
    t_yw104_pump_ms(15);
    BOOL emitOk = (cnt == 6u && cap[0].type == kCGEventFlagsChanged && cap[0].vk == kVK_Shift &&
                   cap[0].flags == 0x00020002u && cap[1].type == kCGEventFlagsChanged &&
                   cap[1].vk == kVK_Command && cap[1].flags == 0x0012000au &&
                   cap[2].type == kCGEventKeyDown && cap[2].vk == kVK_ANSI_Z &&
                   cap[2].flags == 0x0012000au && cap[3].type == kCGEventKeyUp &&
                   cap[3].vk == kVK_ANSI_Z && cap[3].flags == 0x0012000au &&
                   cap[4].type == kCGEventFlagsChanged && cap[4].vk == kVK_Command &&
                   cap[4].flags == 0x00020002u && cap[5].type == kCGEventFlagsChanged &&
                   cap[5].vk == kVK_Shift && cap[5].flags == 0u && cap[0].isSynthetic &&
                   cap[5].isSynthetic);
    t_check("YW-104-T4: Cmd+Shift+Z emits exact 6-step strict LIFO modifier stack",
            planOk && emitOk);
  }

  /* ---- YW-104-T5: 物理已按修饰键保护 + 15ms 窗口内并发物理按下跳过 up ---- */
  {
    yw_mac_synth_event_step_st dSteps[6];
    yw_mac_synth_event_step_st uSteps[6];
    uint8_t added = 0u;

    /* 场景 1: 已物理按住 R_Cmd(54) 时发 ⌘V -> addedMask==0，不按不抬 Cmd，主键带 0x00100010 */
    size_t dn1 = yw_mac_plan_synthetic_key_down_steps(
        (uint16_t)kVK_ANSI_V, kCGEventFlagMaskCommand, YWMacPhysModRCmd, dSteps, &added);
    size_t un1 = yw_mac_plan_synthetic_key_up_steps((uint16_t)kVK_ANSI_V, kCGEventFlagMaskCommand,
                                                    YWMacPhysModRCmd, added, YWMacPhysModRCmd,
                                                    uSteps);
    BOOL s1Ok = (added == YWMacPhysModNone && dn1 == 1u && un1 == 1u &&
                 dSteps[0].type == kCGEventKeyDown && dSteps[0].vk == kVK_ANSI_V &&
                 dSteps[0].flags == 0x00100010u && uSteps[0].type == kCGEventKeyUp &&
                 uSteps[0].vk == kVK_ANSI_V && uSteps[0].flags == 0x00100010u);

    /* 场景 2: 已物理按住 L_Shift(56) 时发 ⌘V -> 仅按/抬 L_Cmd(55)，抬起后精确还原 0x00020002 */
    size_t dn2 = yw_mac_plan_synthetic_key_down_steps(
        (uint16_t)kVK_ANSI_V, kCGEventFlagMaskCommand, YWMacPhysModLShift, dSteps, &added);
    size_t un2 = yw_mac_plan_synthetic_key_up_steps((uint16_t)kVK_ANSI_V, kCGEventFlagMaskCommand,
                                                    YWMacPhysModLShift, added, YWMacPhysModLShift,
                                                    uSteps);
    BOOL s2Ok = (added == YWMacPhysModLCmd && dn2 == 2u && un2 == 2u &&
                 dSteps[0].type == kCGEventFlagsChanged && dSteps[0].vk == kVK_Command &&
                 dSteps[0].flags == 0x0012000au && dSteps[1].type == kCGEventKeyDown &&
                 dSteps[1].vk == kVK_ANSI_V && dSteps[1].flags == 0x00100008u &&
                 uSteps[0].type == kCGEventKeyUp && uSteps[0].vk == kVK_ANSI_V &&
                 uSteps[0].flags == 0x00100008u && uSteps[1].type == kCGEventFlagsChanged &&
                 uSteps[1].vk == kVK_Command && uSteps[1].flags == 0x00020002u);

    /* 场景 3: 15ms 窗口内用户新物理按下 L_Ctrl(59) -> 抬 L_Cmd(55) 时保留 0x00040001 */
    size_t dn3 = yw_mac_plan_synthetic_key_down_steps(
        (uint16_t)kVK_ANSI_V, kCGEventFlagMaskCommand, YWMacPhysModNone, dSteps, &added);
    size_t un3 = yw_mac_plan_synthetic_key_up_steps((uint16_t)kVK_ANSI_V, kCGEventFlagMaskCommand,
                                                    YWMacPhysModNone, added, YWMacPhysModLCtrl,
                                                    uSteps);
    BOOL s3Ok = (added == YWMacPhysModLCmd && dn3 == 2u && un3 == 2u &&
                 uSteps[1].type == kCGEventFlagsChanged && uSteps[1].vk == kVK_Command &&
                 uSteps[1].flags == 0x00040001u);

    /* 场景 4（YW-107 修订）: 15ms 窗口内 HID 出现 L_Cmd(55) 升格 -> 无条件发出
     * Session FlagsChanged(55, up, 0) 并紧跟条件 HID 兜底 FlagsChanged(55, up, 0)，总计 5 步闭合 */
    t_yw104_captured_ev_st cap[8];
    memset(cap, 0, sizeof(cap));
    __block NSUInteger cnt = 0u;
    t_yw104_captured_ev_st *capPtr = cap;
    __block __weak YWMacSynthCgEmitBlock weakFollow = nil;
    YWMacSynthCgEmitBlock followEmit = ^(CGEventTapLocation tap, CGEventRef ev) {
      if (cnt < 8u && ev != NULL)
      {
        capPtr[cnt].tap = tap;
        capPtr[cnt].type = CGEventGetType(ev);
        capPtr[cnt].vk = (uint16_t)CGEventGetIntegerValueField(ev, kCGKeyboardEventKeycode);
        capPtr[cnt].flags = CGEventGetFlags(ev);
        capPtr[cnt].isSynthetic = yw_mac_is_synthetic_tap_event(ev);
      }
      cnt++;
      if (tap == kCGHIDEventTap && ev != NULL && CGEventGetType(ev) == kCGEventFlagsChanged &&
          (uint16_t)CGEventGetIntegerValueField(ev, kCGKeyboardEventKeycode) == kVK_Command)
      {
        YWMacSynthCgEmitBlock cur = weakFollow;
        yw_mac_set_synthetic_cg_emitter_for_testing(cur, @(YWMacPhysModNone), @YES);
      }
    };
    weakFollow = followEmit;
    yw_mac_set_synthetic_cg_emitter_for_testing(
        ^(CGEventTapLocation tap, CGEventRef ev) {
          followEmit(tap, ev);
          if (ev != NULL && CGEventGetType(ev) == kCGEventKeyDown)
          {
            /* 模拟 holdMs 窗口期间跨进程事件触发 HID 左 Command 升格 */
            yw_mac_set_synthetic_cg_emitter_for_testing(followEmit, @(YWMacPhysModLCmd), @YES);
          }
        },
        @(YWMacPhysModNone), @YES);
    (void)yw_mac_post_synthetic_key_hold((uint16_t)kVK_ANSI_V, kCGEventFlagMaskCommand, 15, nil);
    t_yw104_pump_until_count(&cnt, 5u, 300);
    t_yw104_wait_in_flight_idle(300);
    yw_mac_set_synthetic_cg_emitter_for_testing(nil, nil, nil);
    BOOL s4Ok = (cnt == 5u && cap[0].tap == kCGSessionEventTap &&
                 cap[0].type == kCGEventFlagsChanged && cap[0].vk == kVK_Command &&
                 cap[1].tap == kCGSessionEventTap && cap[1].type == kCGEventKeyDown &&
                 cap[1].vk == kVK_ANSI_V && cap[2].tap == kCGSessionEventTap &&
                 cap[2].type == kCGEventKeyUp && cap[2].vk == kVK_ANSI_V &&
                 cap[3].tap == kCGSessionEventTap && cap[3].type == kCGEventFlagsChanged &&
                 cap[3].vk == kVK_Command && cap[3].flags == 0u && cap[3].isSynthetic &&
                 cap[4].tap == kCGHIDEventTap && cap[4].type == kCGEventFlagsChanged &&
                 cap[4].vk == kVK_Command && cap[4].flags == 0u && cap[4].isSynthetic);
    t_check("YW-104-T5: physical mod preservation & HID escalation unconditionally releases + cleans",
            s1Ok && s2Ok && s3Ok && s4Ok);
  }

  /* ---- YW-104-T6: 双重 userData 打标零误触 + in_flight 并发引用计数屏蔽 Shift/单修饰热键 ---- */
  {
    /* 6a: 把 T1(⌘V) 与 T2(⌥⌫) 产出的全部 8 个真实 CGEventRef（含 FlagsChanged）喂给 tap 回调 */
    YWMacVoiceInjector *spyInj = [[YWMacVoiceInjector alloc] init];
    __block NSUInteger spyKeyDownHits = 0u;
    [spyInj installGlobalKeyMonitorWithAxOverride:@NO
                                           hotkey:yw_mac_hotkey_default()
                                        onKeyDown:^BOOL(uint16_t vk, NSEventModifierFlags flags,
                                                        BOOL isRepeat, BOOL canSwallow) {
                                          (void)vk;
                                          (void)flags;
                                          (void)isRepeat;
                                          (void)canSwallow;
                                          spyKeyDownHits++;
                                          return YES;
                                        }];
    BOOL tapAllSkipped = (t1Count == 4u && t2OptCount == 4u);
    for (NSUInteger i = 0u; i < t1Count && i < 8u; i++)
    {
      CGEventRef ev = t1Evs[i].retainedEv;
      if (ev == NULL || !yw_mac_is_synthetic_tap_event(ev) ||
          [spyInj handleTapType:CGEventGetType(ev) event:ev] != ev)
      {
        tapAllSkipped = NO;
      }
    }
    for (NSUInteger i = 0u; i < t2OptCount && i < 8u; i++)
    {
      CGEventRef ev = t2OptEvs[i].retainedEv;
      if (ev == NULL || !yw_mac_is_synthetic_tap_event(ev) ||
          [spyInj handleTapType:CGEventGetType(ev) event:ev] != ev)
      {
        tapAllSkipped = NO;
      }
    }
    [spyInj removeGlobalKeyMonitor];
    t_check("YW-104-T6a: all 8 captured Cmd+V & Opt+Delete CGEvents skip tap callback cleanly",
            tapAllSkipped && spyKeyDownHits == 0u);

    /* 6b: YiweiInputController 入口双重防护（userData 直接透传 + in_flight 并发引用计数屏蔽） */
    t_yw104_wait_in_flight_idle(300);

    t_mock_srv_st srv;
    memset(&srv, 0, sizeof(srv));
    srv.iListenFd = -1;
    atomic_init(&srv.iStop, 0);
    atomic_init(&srv.u8Lang, YWMacLangZH);
    /* 配置单修饰语音热键为左 Option（测 ⌥⌫ 不误启语音） */
    yw_mac_hotkey_st lAltHk = yw_mac_hotkey_default();
    lAltHk.u8Kind = YWMacHotkeyKindSingleMod;
    lAltHk.u16Keycode = YW_MAC_KEY_LALT;
    lAltHk.u32ModMask = 0u;
    (void)yw_mac_hotkey_encode(&lAltHk, srv.au8HotkeyBlob);
    atomic_init(&srv.iHasCustomHotkey, 1);
    (void)snprintf(srv.acSockPath, sizeof(srv.acSockPath), "/tmp/yw_mac_yw104_%d.sock",
                   (int)getpid());
    (void)unlink(srv.acSockPath);

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    memcpy(addr.sun_path, srv.acSockPath, strlen(srv.acSockPath) + 1u);
    int okBind =
        (fd >= 0 && bind(fd, (const struct sockaddr *)&addr, (socklen_t)sizeof(addr)) == 0 &&
         listen(fd, 4) == 0);
    if (okBind)
    {
      srv.iListenFd = fd;
      pthread_create(&srv.stTid, NULL, t_mock_srv_main, &srv);

      NSString *ep = [NSString stringWithUTF8String:srv.acSockPath];
      YWMacUdsClient *client = [[YWMacUdsClient alloc] initWithEndpoint:ep
                                                                   role:YW_CLIENT_ROLE_IME_SHELL];
      [YiweiInputController setSharedImeClientForTesting:client];
      [YiweiInputController setSecureInputOverrideForTesting:@NO];
      [YiweiInputController setMicAuthStatusOverrideForTesting:@(AVAuthorizationStatusAuthorized)];

      YWTestMockIMKClient *mockClient = [[YWTestMockIMKClient alloc] init];
      YiweiInputController *ctrl = [[YiweiInputController alloc] initWithServer:nil
                                                                       delegate:nil
                                                                         client:nil];
      [ctrl activateServer:mockClient];

      /* 1) in_flight==NO 时喂带 kYWSyntheticEventUserData 的真实 NSEvent -> handleEvent 直接透传 NO */
      NSEvent *taggedShiftNs =
          (t1Evs[0].retainedEv != NULL) ? [NSEvent eventWithCGEvent:t1Evs[0].retainedEv] : nil;
      BOOL taggedRet = (taggedShiftNs != nil) ? [ctrl handleEvent:taggedShiftNs client:mockClient]
                                              : YES;
      BOOL taggedGuardOk = (taggedShiftNs != nil && !taggedRet &&
                            atomic_load(&srv.iModEventCount) == 0 &&
                            atomic_load(&srv.iVoiceStartCount) == 0);

      /* 2) 连发两次带修饰键合成快捷键（hold=10ms 与 hold=80ms），验证引用计数不提前清零 */
      yw_mac_set_synthetic_cg_emitter_for_testing(
          ^(CGEventTapLocation tap, CGEventRef ev) {
            (void)tap;
            (void)ev;
          },
          @(YWMacPhysModNone), @YES);
      (void)yw_mac_post_synthetic_key_hold((uint16_t)kVK_Return, kCGEventFlagMaskShift, 10, nil);
      (void)yw_mac_post_synthetic_key_hold((uint16_t)kVK_Delete, kCGEventFlagMaskAlternate, 80,
                                           nil);
      BOOL inFlightStart = yw_mac_is_synthetic_key_in_flight();

      /* 在 in_flight 期间模拟 IMKit 失去 userData 的裸 Shift & L_Option FlagsChanged */
      (void)[ctrl handleEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_Shift,
                                               NSEventModifierFlagShift, @"", NO)
                       client:mockClient];
      (void)[ctrl handleEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_Shift, 0, @"", NO)
                       client:mockClient];
      (void)[ctrl handleEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_Option,
                                               NSEventModifierFlagOption, @"", NO)
                       client:mockClient];
      (void)[ctrl handleEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_Option, 0, @"", NO)
                       client:mockClient];
      BOOL suppressedDuringFlight = (atomic_load(&srv.iModEventCount) == 0 &&
                                     atomic_load(&srv.iVoiceStartCount) == 0 &&
                                     !ctrl.isVoiceActive);

      /* 65ms 后第 1 个（10+40=50ms）已释放，但第 2 个（80+40=120ms）仍在飞行，绝不提前清零 */
      t_yw104_pump_ms(65);
      BOOL stillInFlightMidway = yw_mac_is_synthetic_key_in_flight();

      /* 等待全部宽限窗结束，确认引用计数精确归零且正常 Shift 切中英恢复工作 */
      t_yw104_wait_in_flight_idle(300);
      BOOL inFlightCleared = !yw_mac_is_synthetic_key_in_flight();

      (void)[ctrl handleEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_Shift,
                                               NSEventModifierFlagShift, @"", NO)
                       client:mockClient];
      (void)[ctrl handleEvent:t_make_key_event(NSEventTypeFlagsChanged, kVK_Shift, 0, @"", NO)
                       client:mockClient];
      BOOL normalShiftRestored = (atomic_load(&srv.iModEventCount) >= 1);

      t_check("YW-104-T6b: userData guard & concurrent in_flight refcount shield IMKit Shift/Mod",
              taggedGuardOk && inFlightStart && suppressedDuringFlight && stillInFlightMidway &&
                  inFlightCleared && normalShiftRestored);

      [ctrl deactivateServer:mockClient];
      [YiweiInputController setMicAuthStatusOverrideForTesting:nil];
      [YiweiInputController setSecureInputOverrideForTesting:nil];
      [YiweiInputController setSharedImeClientForTesting:nil];
      atomic_store(&srv.iStop, 1);
      pthread_join(srv.stTid, NULL);
      close(srv.iListenFd);
      (void)unlink(srv.acSockPath);
    }
    else
    {
      if (fd >= 0)
      {
        close(fd);
      }
      t_check("YW-104-T6b: mock server bind/listen", NO);
    }
  }

  /* 清理测试钩子与隔离剪贴板，等待全部异步宽限回调落尽 */
  t_yw104_wait_in_flight_idle(300);
  yw_mac_set_synthetic_cg_emitter_for_testing(nil, nil, nil);
  t_yw104_release_captured(t1Evs, (t1Count < 8u) ? t1Count : 8u);
  t_yw104_release_captured(t2OptEvs, (t2OptCount < 8u) ? t2OptCount : 8u);
  [isoPb releaseGlobally];
}

static void test_yw107_mac_synthetic_mod_unconditional_release_and_hid_cleanup(void)
{
  t_yw104_wait_in_flight_idle(300);

  /* ---- YW-107-T1: 纯函数 up_steps 无条件释放矩阵 ---- */
  {
    yw_mac_synth_event_step_st uSteps[6];

    /* 1) 单键 ⌘V 升格 */
    size_t n1 = yw_mac_plan_synthetic_key_up_steps(
        (uint16_t)kVK_ANSI_V, kCGEventFlagMaskCommand, YWMacPhysModNone, YWMacPhysModLCmd,
        YWMacPhysModLCmd, uSteps);
    BOOL c1Ok = (n1 == 2u && uSteps[0].type == kCGEventKeyUp && uSteps[0].vk == kVK_ANSI_V &&
                 uSteps[0].flags == 0x00100008u && uSteps[1].type == kCGEventFlagsChanged &&
                 uSteps[1].vk == kVK_Command && !uSteps[1].keyDown && uSteps[1].flags == 0u);

    /* 2) 多键 ⌘⇧Z 升格 + 窗内新按 L_Ctrl */
    uint8_t added2 = (uint8_t)(YWMacPhysModLShift | YWMacPhysModLCmd);
    uint8_t rel2 = (uint8_t)(YWMacPhysModLCtrl | YWMacPhysModLShift | YWMacPhysModLCmd);
    size_t n2 = yw_mac_plan_synthetic_key_up_steps(
        (uint16_t)kVK_ANSI_Z, (kCGEventFlagMaskCommand | kCGEventFlagMaskShift), YWMacPhysModNone,
        added2, rel2, uSteps);
    BOOL c2Ok = (n2 == 3u && uSteps[0].type == kCGEventKeyUp && uSteps[0].vk == kVK_ANSI_Z &&
                 uSteps[0].flags == 0x0012000au && uSteps[1].type == kCGEventFlagsChanged &&
                 uSteps[1].vk == kVK_Command && !uSteps[1].keyDown &&
                 uSteps[1].flags == 0x00060003u && uSteps[2].type == kCGEventFlagsChanged &&
                 uSteps[2].vk == kVK_Shift && !uSteps[2].keyDown && uSteps[2].flags == 0x00040001u);

    /* 3) 物理已按 R_Cmd -> added=0 -> 1 步，零 FlagsChanged */
    size_t n3 = yw_mac_plan_synthetic_key_up_steps(
        (uint16_t)kVK_ANSI_V, kCGEventFlagMaskCommand, YWMacPhysModRCmd, YWMacPhysModNone,
        YWMacPhysModRCmd, uSteps);
    BOOL c3Ok = (n3 == 1u && uSteps[0].type == kCGEventKeyUp && uSteps[0].vk == kVK_ANSI_V &&
                 uSteps[0].flags == 0x00100010u);

    /* 4) 物理已按 L_Shift + L_Cmd 升格 -> 2 步且保留 L_Shift (0x00020002) */
    size_t n4 = yw_mac_plan_synthetic_key_up_steps(
        (uint16_t)kVK_ANSI_V, kCGEventFlagMaskCommand, YWMacPhysModLShift, YWMacPhysModLCmd,
        (uint8_t)(YWMacPhysModLShift | YWMacPhysModLCmd), uSteps);
    BOOL c4Ok = (n4 == 2u && uSteps[0].type == kCGEventKeyUp && uSteps[0].vk == kVK_ANSI_V &&
                 uSteps[0].flags == 0x00100008u && uSteps[1].type == kCGEventFlagsChanged &&
                 uSteps[1].vk == kVK_Command && !uSteps[1].keyDown &&
                 uSteps[1].flags == 0x00020002u);

    t_check("YW-107-T1: plan_synthetic_key_up_steps unconditionally releases addedMask matrix",
            c1Ok && c2Ok && c3Ok && c4Ok);
  }

  /* ---- YW-107-T2: 纯函数 hid_cleanup_steps 5 场景矩阵 ---- */
  {
    yw_mac_synth_event_step_st hSteps[4];

    /* 1) 未升格 -> 0 步 */
    size_t n1 = yw_mac_plan_synthetic_hid_cleanup_steps(YWMacPhysModNone, YWMacPhysModLCmd,
                                                        YWMacPhysModNone, hSteps);
    BOOL c1Ok = (n1 == 0u);

    /* 2) 单键 L_Cmd 升格 -> 1 步 FlagsChanged(55, 0) */
    size_t n2 = yw_mac_plan_synthetic_hid_cleanup_steps(YWMacPhysModNone, YWMacPhysModLCmd,
                                                        YWMacPhysModLCmd, hSteps);
    BOOL c2Ok = (n2 == 1u && hSteps[0].type == kCGEventFlagsChanged &&
                 hSteps[0].vk == kVK_Command && !hSteps[0].keyDown && hSteps[0].flags == 0u);

    /* 3) 物理 L_Shift + L_Cmd 升格 -> 1 步且保留 L_Shift (0x00020002) */
    size_t n3 = yw_mac_plan_synthetic_hid_cleanup_steps(
        YWMacPhysModLShift, YWMacPhysModLCmd, (uint8_t)(YWMacPhysModLShift | YWMacPhysModLCmd),
        hSteps);
    BOOL c3Ok = (n3 == 1u && hSteps[0].type == kCGEventFlagsChanged &&
                 hSteps[0].vk == kVK_Command && !hSteps[0].keyDown &&
                 hSteps[0].flags == 0x00020002u);

    /* 4) 窗内新按 L_Ctrl + L_Cmd 升格 -> 1 步且保留 L_Ctrl (0x00040001) */
    size_t n4 = yw_mac_plan_synthetic_hid_cleanup_steps(
        YWMacPhysModNone, YWMacPhysModLCmd, (uint8_t)(YWMacPhysModLCtrl | YWMacPhysModLCmd),
        hSteps);
    BOOL c4Ok = (n4 == 1u && hSteps[0].type == kCGEventFlagsChanged &&
                 hSteps[0].vk == kVK_Command && !hSteps[0].keyDown &&
                 hSteps[0].flags == 0x00040001u);

    /* 5) ⌘⇧Z 双键升格 -> 2 步 LIFO: Cmd(55)->LShift, Shift(56)->0 */
    uint8_t dual = (uint8_t)(YWMacPhysModLShift | YWMacPhysModLCmd);
    size_t n5 =
        yw_mac_plan_synthetic_hid_cleanup_steps(YWMacPhysModNone, dual, dual, hSteps);
    BOOL c5Ok = (n5 == 2u && hSteps[0].type == kCGEventFlagsChanged &&
                 hSteps[0].vk == kVK_Command && !hSteps[0].keyDown &&
                 hSteps[0].flags == 0x00020002u && hSteps[1].type == kCGEventFlagsChanged &&
                 hSteps[1].vk == kVK_Shift && !hSteps[1].keyDown && hSteps[1].flags == 0u);

    t_check("YW-107-T2: plan_synthetic_hid_cleanup_steps 5-scenario matrix",
            c1Ok && c2Ok && c3Ok && c4Ok && c5Ok);
  }

  /* ---- YW-107-T3: 端到端阶段 1 立即 HID 清理 + 阶段 2 幂等零重发 ---- */
  t_yw104_captured_ev_st t3Cap[8];
  memset(t3Cap, 0, sizeof(t3Cap));
  __block NSUInteger t3Cnt = 0u;
  {
    t_yw104_captured_ev_st *capPtr = t3Cap;
    __block __weak YWMacSynthCgEmitBlock weakT3Emit = nil;
    YWMacSynthCgEmitBlock t3Emit = ^(CGEventTapLocation tap, CGEventRef ev) {
      if (t3Cnt < 8u && ev != NULL)
      {
        capPtr[t3Cnt].tap = tap;
        capPtr[t3Cnt].type = CGEventGetType(ev);
        capPtr[t3Cnt].vk = (uint16_t)CGEventGetIntegerValueField(ev, kCGKeyboardEventKeycode);
        capPtr[t3Cnt].flags = CGEventGetFlags(ev);
        capPtr[t3Cnt].userData = CGEventGetIntegerValueField(ev, kCGEventSourceUserData);
        capPtr[t3Cnt].isSynthetic = yw_mac_is_synthetic_tap_event(ev);
        capPtr[t3Cnt].retainedEv = (CGEventRef)CFRetain(ev);
      }
      t3Cnt++;
      if (ev != NULL && tap == kCGSessionEventTap && CGEventGetType(ev) == kCGEventKeyDown)
      {
        YWMacSynthCgEmitBlock cur = weakT3Emit;
        yw_mac_set_synthetic_cg_emitter_for_testing(cur, @(YWMacPhysModLCmd), @YES);
      }
      else if (ev != NULL && tap == kCGHIDEventTap &&
               (uint16_t)CGEventGetIntegerValueField(ev, kCGKeyboardEventKeycode) == kVK_Command)
      {
        YWMacSynthCgEmitBlock cur = weakT3Emit;
        yw_mac_set_synthetic_cg_emitter_for_testing(cur, @(YWMacPhysModNone), @YES);
      }
    };
    weakT3Emit = t3Emit;
    yw_mac_set_synthetic_cg_emitter_for_testing(t3Emit, @(YWMacPhysModNone), @YES);
    BOOL posted =
        yw_mac_post_synthetic_key_hold((uint16_t)kVK_ANSI_V, kCGEventFlagMaskCommand, 15, nil);
    t_yw104_pump_ms(15 + 60);
    t_yw104_wait_in_flight_idle(300);
    yw_mac_set_synthetic_cg_emitter_for_testing(nil, nil, nil);

    BOOL t3Ok = (posted && t3Cnt == 5u && !yw_mac_is_synthetic_key_in_flight() &&
                 t3Cap[3].tap == kCGSessionEventTap && t3Cap[3].type == kCGEventFlagsChanged &&
                 t3Cap[3].vk == kVK_Command && t3Cap[3].flags == 0u && t3Cap[3].isSynthetic &&
                 t3Cap[4].tap == kCGHIDEventTap && t3Cap[4].type == kCGEventFlagsChanged &&
                 t3Cap[4].vk == kVK_Command && t3Cap[4].flags == 0u && t3Cap[4].isSynthetic);
    t_check("YW-107-T3: phase-1 immediate HID cleanup & phase-2 idempotent zero resend", t3Ok);
  }

  /* ---- YW-107-T4: 端到端阶段 2 (+15ms) 晚到升格竞态兜底（全程在 in_flight 保护期内） ---- */
  {
    t_yw104_captured_ev_st cap[8];
    memset(cap, 0, sizeof(cap));
    __block NSUInteger cnt = 0u;
    __block BOOL inFlightAtPhase2 = NO;
    __block NSUInteger countRightAfterStep4 = 0u;
    t_yw104_captured_ev_st *capPtr = cap;
    __block __weak YWMacSynthCgEmitBlock weakT4Emit = nil;
    YWMacSynthCgEmitBlock t4Emit = ^(CGEventTapLocation tap, CGEventRef ev) {
      if (cnt < 8u && ev != NULL)
      {
        capPtr[cnt].tap = tap;
        capPtr[cnt].type = CGEventGetType(ev);
        capPtr[cnt].vk = (uint16_t)CGEventGetIntegerValueField(ev, kCGKeyboardEventKeycode);
        capPtr[cnt].flags = CGEventGetFlags(ev);
        capPtr[cnt].isSynthetic = yw_mac_is_synthetic_tap_event(ev);
      }
      cnt++;
      if (cnt == 4u && tap == kCGSessionEventTap && ev != NULL &&
          CGEventGetType(ev) == kCGEventFlagsChanged && CGEventGetFlags(ev) == 0u)
      {
        countRightAfterStep4 = cnt;
        /* 模拟 Session UP 发出后 0.2ms IPC 晚到升格 */
        YWMacSynthCgEmitBlock cur = weakT4Emit;
        yw_mac_set_synthetic_cg_emitter_for_testing(cur, @(YWMacPhysModLCmd), @YES);
      }
      else if (tap == kCGHIDEventTap && ev != NULL &&
               (uint16_t)CGEventGetIntegerValueField(ev, kCGKeyboardEventKeycode) == kVK_Command)
      {
        inFlightAtPhase2 = yw_mac_is_synthetic_key_in_flight();
        YWMacSynthCgEmitBlock cur = weakT4Emit;
        yw_mac_set_synthetic_cg_emitter_for_testing(cur, @(YWMacPhysModNone), @YES);
      }
    };
    weakT4Emit = t4Emit;
    yw_mac_set_synthetic_cg_emitter_for_testing(t4Emit, @(YWMacPhysModNone), @YES);
    BOOL posted =
        yw_mac_post_synthetic_key_hold((uint16_t)kVK_ANSI_V, kCGEventFlagMaskCommand, 15, nil);
    t_yw104_pump_until_count(&cnt, 4u, 300);
    BOOL cnt4Immediately = (countRightAfterStep4 == 4u && cnt == 4u);
    t_yw104_pump_until_count(&cnt, 5u, 120);
    BOOL cnt5AfterRecheck = (cnt == 5u && inFlightAtPhase2);
    t_yw104_wait_in_flight_idle(300);
    yw_mac_set_synthetic_cg_emitter_for_testing(nil, nil, nil);

    BOOL t4Ok = (posted && cnt4Immediately && cnt5AfterRecheck && cnt == 5u &&
                 !yw_mac_is_synthetic_key_in_flight() && cap[4].tap == kCGHIDEventTap &&
                 cap[4].type == kCGEventFlagsChanged && cap[4].vk == kVK_Command &&
                 cap[4].flags == 0u && cap[4].isSynthetic);
    t_check("YW-107-T4: phase-2 +15ms recheck catches late HID escalation inside in_flight shield",
            t4Ok);
  }

  /* ---- YW-107-T5: 同键并发重叠 g_synthModHoldCount 防误伤 ---- */
  {
    __block NSUInteger sessionCmdUpCount = 0u;
    __block NSUInteger hidCmdUpCount = 0u;
    __block __weak YWMacSynthCgEmitBlock weakT5Emit = nil;
    YWMacSynthCgEmitBlock t5Emit = ^(CGEventTapLocation tap, CGEventRef ev) {
      if (ev == NULL)
      {
        return;
      }
      if (CGEventGetType(ev) == kCGEventFlagsChanged &&
          (uint16_t)CGEventGetIntegerValueField(ev, kCGKeyboardEventKeycode) == kVK_Command &&
          CGEventGetFlags(ev) == 0u)
      {
        if (tap == kCGSessionEventTap)
        {
          sessionCmdUpCount++;
        }
        else if (tap == kCGHIDEventTap)
        {
          hidCmdUpCount++;
          YWMacSynthCgEmitBlock cur = weakT5Emit;
          yw_mac_set_synthetic_cg_emitter_for_testing(cur, @(YWMacPhysModNone), @YES);
        }
      }
    };
    weakT5Emit = t5Emit;
    yw_mac_set_synthetic_cg_emitter_for_testing(t5Emit, @(YWMacPhysModNone), @YES);
    /* t=0 发 #1 (⌘Z, hold=12ms)，t=5ms 发 #2 (⌘Z, hold=55ms)，并发期间置 HID 升格态 */
    BOOL p1 =
        yw_mac_post_synthetic_key_hold((uint16_t)kVK_ANSI_Z, kCGEventFlagMaskCommand, 12, nil);
    t_yw104_pump_ms(5);
    BOOL p2 =
        yw_mac_post_synthetic_key_hold((uint16_t)kVK_ANSI_Z, kCGEventFlagMaskCommand, 55, nil);
    yw_mac_set_synthetic_cg_emitter_for_testing(t5Emit, @(YWMacPhysModLCmd), @YES);

    /* 等待 #1 释放并越过其 +15ms 阶段 2（总计约 t=34ms，仍早于 #2 在 t=60ms 释放） */
    t_yw104_pump_until_count(&sessionCmdUpCount, 1u, 150);
    t_yw104_pump_ms(22);
    BOOL noEarlyHidCleanup = (sessionCmdUpCount == 1u && hidCmdUpCount == 0u);

    /* 等待 #2 释放并完成唯一 1 次 HID 清理与全宽限归零 */
    t_yw104_pump_until_count(&hidCmdUpCount, 1u, 300);
    t_yw104_wait_in_flight_idle(300);
    yw_mac_set_synthetic_cg_emitter_for_testing(nil, nil, nil);

    BOOL t5Ok = (p1 && p2 && noEarlyHidCleanup && sessionCmdUpCount == 2u && hidCmdUpCount == 1u &&
                 !yw_mac_is_synthetic_key_in_flight());
    t_check("YW-107-T5: overlapping same-key calls defer HID cleanup via g_synthModHoldCount",
            t5Ok);
  }

  /* ---- YW-107-T6: kCGHIDEventTap 兜底事件 CGEventSetType 与 IMKit/Tap 零重入 ---- */
  {
    CGEventRef hidEv = (t3Cnt >= 5u) ? t3Cap[4].retainedEv : NULL;
    BOOL evPropsOk = (hidEv != NULL && CGEventGetType(hidEv) == kCGEventFlagsChanged &&
                      yw_mac_is_synthetic_tap_event(hidEv));

    YWMacVoiceInjector *spyInj = [[YWMacVoiceInjector alloc] init];
    __block NSUInteger spyKeyDownHits = 0u;
    [spyInj installGlobalKeyMonitorWithAxOverride:@NO
                                           hotkey:yw_mac_hotkey_default()
                                        onKeyDown:^BOOL(uint16_t vk, NSEventModifierFlags flags,
                                                        BOOL isRepeat, BOOL canSwallow) {
                                          (void)vk;
                                          (void)flags;
                                          (void)isRepeat;
                                          (void)canSwallow;
                                          spyKeyDownHits++;
                                          return YES;
                                        }];
    BOOL tapBypassOk = (hidEv != NULL &&
                        [spyInj handleTapType:CGEventGetType(hidEv) event:hidEv] == hidEv &&
                        spyKeyDownHits == 0u);
    [spyInj removeGlobalKeyMonitor];

    BOOL imkZeroReentryOk = NO;
    t_mock_srv_st srv;
    memset(&srv, 0, sizeof(srv));
    srv.iListenFd = -1;
    atomic_init(&srv.iStop, 0);
    atomic_init(&srv.u8Lang, YWMacLangZH);
    (void)snprintf(srv.acSockPath, sizeof(srv.acSockPath), "/tmp/yw_mac_yw107_%d.sock",
                   (int)getpid());
    (void)unlink(srv.acSockPath);

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    memcpy(addr.sun_path, srv.acSockPath, strlen(srv.acSockPath) + 1u);
    if (fd >= 0 && bind(fd, (const struct sockaddr *)&addr, (socklen_t)sizeof(addr)) == 0 &&
        listen(fd, 4) == 0)
    {
      srv.iListenFd = fd;
      pthread_create(&srv.stTid, NULL, t_mock_srv_main, &srv);

      NSString *ep = [NSString stringWithUTF8String:srv.acSockPath];
      YWMacUdsClient *client = [[YWMacUdsClient alloc] initWithEndpoint:ep
                                                                   role:YW_CLIENT_ROLE_IME_SHELL];
      [YiweiInputController setSharedImeClientForTesting:client];
      [YiweiInputController setSecureInputOverrideForTesting:@NO];
      [YiweiInputController setMicAuthStatusOverrideForTesting:@(AVAuthorizationStatusAuthorized)];

      YWTestMockIMKClient *mockClient = [[YWTestMockIMKClient alloc] init];
      YiweiInputController *ctrl = [[YiweiInputController alloc] initWithServer:nil
                                                                       delegate:nil
                                                                         client:nil];
      [ctrl activateServer:mockClient];

      NSEvent *hidNs = (hidEv != NULL) ? [NSEvent eventWithCGEvent:hidEv] : nil;
      BOOL handled = (hidNs != nil) ? [ctrl handleEvent:hidNs client:mockClient] : YES;
      imkZeroReentryOk = (hidNs != nil && !handled && atomic_load(&srv.iModEventCount) == 0 &&
                          atomic_load(&srv.iVoiceStartCount) == 0 && !ctrl.isVoiceActive);

      [ctrl deactivateServer:mockClient];
      [YiweiInputController setMicAuthStatusOverrideForTesting:nil];
      [YiweiInputController setSecureInputOverrideForTesting:nil];
      [YiweiInputController setSharedImeClientForTesting:nil];
      atomic_store(&srv.iStop, 1);
      pthread_join(srv.stTid, NULL);
      close(srv.iListenFd);
      (void)unlink(srv.acSockPath);
    }
    else if (fd >= 0)
    {
      close(fd);
    }

    t_check("YW-107-T6: HID cleanup CGEventSetType & zero reentry on CGEventTap and IMKit",
            evPropsOk && tapBypassOk && imkZeroReentryOk);
  }

  t_yw104_wait_in_flight_idle(300);
  yw_mac_set_synthetic_cg_emitter_for_testing(nil, nil, nil);
  t_yw104_release_captured(t3Cap, (t3Cnt < 8u) ? t3Cnt : 8u);
}

static void t_yw106_pump_main_until(BOOL (^cond)(void), int maxMs)
{
  int elapsed = 0;
  while (elapsed < maxMs && !cond())
  {
    [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode
                             beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
    elapsed += 10;
  }
}

static void test_yw106_orb_toolbox_menu_and_capture_bridge(void)
{
  NSFileManager *fm = [NSFileManager defaultManager];
  NSString *tmpDir = [NSTemporaryDirectory()
      stringByAppendingPathComponent:[NSString stringWithFormat:@"yw106_mac_test_%d_%u",
                                                                (int)getpid(), arc4random()]];
  [fm createDirectoryAtPath:tmpDir withIntermediateDirectories:YES attributes:nil error:nil];

  NSString *modelDir = [tmpDir stringByAppendingPathComponent:@"models"];
  [fm createDirectoryAtPath:modelDir withIntermediateDirectories:YES attributes:nil error:nil];
  NSString *remoteCfgPath = [tmpDir stringByAppendingPathComponent:@"asr_remote.json"];
  NSString *toolsCfgPath = [tmpDir stringByAppendingPathComponent:@"tools_config.json"];

  yw_mac_remote_asr_set_config_path_for_testing(remoteCfgPath);
  yw_mac_remote_asr_set_keychain_memory_mode_for_testing(YES);
  yw_mac_remote_asr_clear_memory_keychain_for_testing();
  yw_mac_set_tools_config_path_for_testing(toolsCfgPath);

  /* 1. 枚举别名兼容与四宫格线性图标渲染无崩溃 */
  YWMacFloatOrbView *orbView = [[YWMacFloatOrbView alloc] initWithFrame:NSMakeRect(0, 0, 164, 164)];
  orbView.ringOpen = YES;
  orbView.voiceLang = YWMacVoiceLangZH;
  orbView.voiceMicDevice = @"";
  orbView.asrModel = @"";
  orbView.modelDir = modelDir;
  NSBitmapImageRep *rep = [orbView bitmapImageRepForCachingDisplayInRect:orbView.bounds];
  [orbView cacheDisplayInRect:orbView.bounds toBitmapImageRep:rep];
  t_check("YW-106-1: YWMacFloatSkillToolbox aliases YWMacFloatSkillMic=2 and grid2x2 renders",
          (YWMacFloatSkillToolbox == YWMacFloatSkillMic) && (YWMacFloatSkillMic == 2) &&
              rep != nil && rep.pixelsWide > 0 && rep.pixelsHigh > 0);

  /* 2. 写入 tools_config.json，验证分组菜单结构、快捷键右对齐映射、未下载灰显、未配远端态与回调 */
  [@"{\"cap_hotkey\":\"shift+ctrl+a\"}" writeToFile:toolsCfgPath
                                          atomically:YES
                                            encoding:NSUTF8StringEncoding
                                               error:nil];

  __block BOOL collapsedOnCap = NO;
  __block BOOL capTriggered = NO;
  __block BOOL openRemoteCfgTriggered = NO;
  __block BOOL openSettingsTriggered = NO;
  __block NSString *selectedLocalModel = nil;
  __block YWMacVoiceLang selectedLang = YWMacVoiceLangAuto;

  orbView.onToggleRing = ^(BOOL open) {
    if (!open) collapsedOnCap = YES;
  };
  orbView.onTriggerCapture = ^{
    capTriggered = YES;
  };
  orbView.onFetchAudioDevices = ^NSArray<YWMacAudioDevice *> * {
    YWMacAudioDevice *d = [[YWMacAudioDevice alloc] init];
    d.name = @"MacBook Pro 麦克风";
    d.isDefault = YES;
    return @[ d ];
  };
  orbView.onSelectLocalAsrModel = ^(NSString *tok) {
    selectedLocalModel = [tok copy];
  };
  orbView.onOpenRemoteAsrConfig = ^{
    openRemoteCfgTriggered = YES;
  };
  orbView.onOpenSettings = ^{
    openSettingsTriggered = YES;
  };
  orbView.onSelectVoiceLang = ^(YWMacVoiceLang lang) {
    selectedLang = lang;
  };

  NSMenu *menuA = [orbView buildToolboxMenuForTesting];
  BOOL topStructOk =
      (menuA.numberOfItems == 7 &&
       [[menuA itemAtIndex:0].title isEqualToString:@"快捷工具"] && ![menuA itemAtIndex:0].enabled &&
       [[menuA itemAtIndex:1].title isEqualToString:@"截图"] && [menuA itemAtIndex:1].enabled &&
       [[menuA itemAtIndex:1].keyEquivalent isEqualToString:@"a"] &&
       [menuA itemAtIndex:1].keyEquivalentModifierMask ==
           (NSEventModifierFlagControl | NSEventModifierFlagShift) &&
       [menuA itemAtIndex:2].isSeparatorItem &&
       [[menuA itemAtIndex:3].title isEqualToString:@"语音设置"] && ![menuA itemAtIndex:3].enabled &&
       [[menuA itemAtIndex:4].title isEqualToString:@"输入麦克风"] && [menuA itemAtIndex:4].submenu != nil &&
       [[menuA itemAtIndex:5].title isEqualToString:@"语音模型"] && [menuA itemAtIndex:5].submenu != nil &&
       [[menuA itemAtIndex:6].title isEqualToString:@"识别语种"] && [menuA itemAtIndex:6].submenu != nil);
  t_check("YW-106-2: toolbox menu top-level groups, capture shortcut & submenus", topStructOk);

  /* 验证麦克风与语种子菜单 */
  NSMenu *micSub = [menuA itemAtIndex:4].submenu;
  NSMenu *langSub = [menuA itemAtIndex:6].submenu;
  BOOL micLangOk =
      (micSub.numberOfItems == 2 &&
       [[micSub itemAtIndex:0].title isEqualToString:@"自动（跟随系统）"] &&
       [micSub itemAtIndex:0].state == NSControlStateValueOn &&
       [[micSub itemAtIndex:1].title isEqualToString:@"MacBook Pro 麦克风（默认）"] &&
       langSub.numberOfItems == 3 &&
       [[langSub itemAtIndex:0].title isEqualToString:@"中英自动"] &&
       [[langSub itemAtIndex:1].title isEqualToString:@"仅中文"] &&
       [langSub itemAtIndex:1].state == NSControlStateValueOn &&
       [[langSub itemAtIndex:2].title isEqualToString:@"仅英文"]);
  t_check("YW-106-3: mic and language submenus reflect current state", micLangOk);

  /* 验证语音模型子菜单（双模型未下载 + 远端未配置） */
  NSMenu *modelSubA = [menuA itemAtIndex:5].submenu;
  BOOL modelUnreadyOk =
      (modelSubA.numberOfItems == 9 &&
       [[modelSubA itemAtIndex:0].title isEqualToString:@"本地离线模型"] &&
       ![modelSubA itemAtIndex:0].enabled &&
       [[modelSubA itemAtIndex:1].title isEqualToString:@"自动（默认偏好）"] &&
       [modelSubA itemAtIndex:1].enabled &&
       [modelSubA itemAtIndex:1].state == NSControlStateValueOn &&
       [[modelSubA itemAtIndex:2].title isEqualToString:@"Qwen3-ASR（未下载）"] &&
       ![modelSubA itemAtIndex:2].enabled &&
       [[modelSubA itemAtIndex:3].title isEqualToString:@"SenseVoice v2（未下载）"] &&
       ![modelSubA itemAtIndex:3].enabled &&
       [modelSubA itemAtIndex:4].isSeparatorItem &&
       [[modelSubA itemAtIndex:5].title isEqualToString:@"远端 / 局域网语音服务"] &&
       ![modelSubA itemAtIndex:5].enabled &&
       [[modelSubA itemAtIndex:6].title isEqualToString:@"配置远端语音服务…"] &&
       [modelSubA itemAtIndex:6].enabled &&
       [modelSubA itemAtIndex:7].isSeparatorItem &&
       [[modelSubA itemAtIndex:8].title isEqualToString:@"管理模型与远端配置…"] &&
       [modelSubA itemAtIndex:8].enabled);
  t_check("YW-106-4: unready local models disabled with tag & unconfigured remote action",
          modelUnreadyOk);

  /* 验证点击「截图」收起技能环 + 触发动作；点击配置远端/管理设置/选语种触发对应回调 */
  [menuA performActionForItemAtIndex:1];
  [modelSubA performActionForItemAtIndex:6];
  [modelSubA performActionForItemAtIndex:8];
  [langSub performActionForItemAtIndex:2];
  t_check("YW-106-5: menu actions collapse ring on capture and dispatch callbacks",
          collapsedOnCap && capTriggered && openRemoteCfgTriggered && openSettingsTriggered &&
              selectedLang == YWMacVoiceLangEN);

  /* 3. SenseVoice 就绪 + 局域网远端已配置：验证菜单标签与 yw_mac_remote_asr_set_enabled 零丢字段 */
  NSString *svDir = [modelDir stringByAppendingPathComponent:@"sensevoice-small-yiwei"];
  [fm createDirectoryAtPath:svDir withIntermediateDirectories:YES attributes:nil error:nil];
  [@"stub" writeToFile:[svDir stringByAppendingPathComponent:@"model.int8.onnx"]
            atomically:YES
              encoding:NSUTF8StringEncoding
                 error:nil];
  [@"stub" writeToFile:[svDir stringByAppendingPathComponent:@"tokens.txt"]
            atomically:YES
              encoding:NSUTF8StringEncoding
                 error:nil];

  NSString *err = nil;
  BOOL emptyEnableBlocked = !yw_mac_remote_asr_set_enabled(YES, &err) && (err.length > 0u);
  BOOL emptyDisableNoop =
      yw_mac_remote_asr_set_enabled(NO, &err) && ![fm fileExistsAtPath:remoteCfgPath];

  NSString *seedJson = @"{\n"
                       @"  \"enabled\": false,\n"
                       @"  \"endpoint_url\": \"http://192.168.1.50:8765/v1/audio/transcriptions\",\n"
                       @"  \"model\": \"Qwen3-ASR\",\n"
                       @"  \"partial_model\": \"sv-partial-keep\",\n"
                       @"  \"api_key_enc\": \"\",\n"
                       @"  \"timeout_ms\": 9500,\n"
                       @"  \"fallback_local\": false\n"
                       @"}\n";
  [seedJson writeToFile:remoteCfgPath atomically:YES encoding:NSUTF8StringEncoding error:nil];

  orbView.asrModel = @"sensevoice";
  NSMenu *menuB = [orbView buildToolboxMenuForTesting];
  NSMenu *modelSubB = [menuB itemAtIndex:5].submenu;
  BOOL svReadyRemoteOffOk =
      ([[modelSubB itemAtIndex:2].title isEqualToString:@"Qwen3-ASR（未下载）"] &&
       ![modelSubB itemAtIndex:2].enabled &&
       [[modelSubB itemAtIndex:3].title isEqualToString:@"SenseVoice v2（快速轻量）"] &&
       [modelSubB itemAtIndex:3].enabled &&
       [modelSubB itemAtIndex:3].state == NSControlStateValueOn &&
       [[modelSubB itemAtIndex:6].title isEqualToString:@"局域网服务（Qwen3-ASR）"] &&
       [modelSubB itemAtIndex:6].enabled &&
       [modelSubB itemAtIndex:6].state == NSControlStateValueOff);
  [modelSubB performActionForItemAtIndex:3];
  t_check("YW-106-6: SenseVoice ready checked, LAN remote label shown & local action fires",
          emptyEnableBlocked && emptyDisableNoop && svReadyRemoteOffOk &&
              [selectedLocalModel isEqualToString:@"sensevoice"]);

  /* 翻转远端 enabled=YES -> 0600 落盘、所有其他字段 0 丢失、菜单互斥勾选远端 */
  BOOL enableOk = yw_mac_remote_asr_set_enabled(YES, &err);
  struct stat stRemote;
  memset(&stRemote, 0, sizeof(stRemote));
  BOOL statRemoteOk = (stat(remoteCfgPath.fileSystemRepresentation, &stRemote) == 0 &&
                       ((stRemote.st_mode & 0777) == 0600));
  NSData *afterOnData = [NSData dataWithContentsOfFile:remoteCfgPath];
  NSDictionary *afterOn =
      (afterOnData != nil) ? [NSJSONSerialization JSONObjectWithData:afterOnData options:0 error:nil]
                           : nil;
  BOOL fieldsKeptOn =
      (enableOk && statRemoteOk && [afterOn isKindOfClass:[NSDictionary class]] &&
       [afterOn[@"enabled"] boolValue] &&
       [afterOn[@"endpoint_url"]
           isEqualToString:@"http://192.168.1.50:8765/v1/audio/transcriptions"] &&
       [afterOn[@"model"] isEqualToString:@"Qwen3-ASR"] &&
       [afterOn[@"partial_model"] isEqualToString:@"sv-partial-keep"] &&
       [afterOn[@"timeout_ms"] integerValue] == 9500 && ![afterOn[@"fallback_local"] boolValue]);

  NSMenu *menuC = [orbView buildToolboxMenuForTesting];
  NSMenu *modelSubC = [menuC itemAtIndex:5].submenu;
  BOOL remoteCheckedMutexOk =
      ([modelSubC itemAtIndex:1].state == NSControlStateValueOff &&
       [modelSubC itemAtIndex:2].state == NSControlStateValueOff &&
       [modelSubC itemAtIndex:3].state == NSControlStateValueOff &&
       [modelSubC itemAtIndex:6].state == NSControlStateValueOn);

  BOOL disableOk = yw_mac_remote_asr_set_enabled(NO, &err);
  NSData *afterOffData = [NSData dataWithContentsOfFile:remoteCfgPath];
  NSDictionary *afterOff =
      (afterOffData != nil)
          ? [NSJSONSerialization JSONObjectWithData:afterOffData options:0 error:nil]
          : nil;
  BOOL fieldsKeptOff =
      (disableOk && [afterOff isKindOfClass:[NSDictionary class]] &&
       ![afterOff[@"enabled"] boolValue] &&
       [afterOff[@"partial_model"] isEqualToString:@"sv-partial-keep"] &&
       [afterOff[@"timeout_ms"] integerValue] == 9500 && ![afterOff[@"fallback_local"] boolValue]);
  t_check("YW-106-7: yw_mac_remote_asr_set_enabled toggles 0600 JSON losslessly & mutex checkmarks",
          fieldsKeptOn && remoteCheckedMutexOk && fieldsKeptOff);

  /* 4. Popover applyAsrModelFromMenu 同步快照与摘要 */
  YWMacUdsClient *dummyCli =
      [[YWMacUdsClient alloc] initWithEndpoint:[tmpDir stringByAppendingPathComponent:@"none.sock"]
                                          role:YW_CLIENT_ROLE_TRAY_PANEL];
  dummyCli.autoLaunchDaemon = NO;
  YWMacStatusPopover *pop = [[YWMacStatusPopover alloc] initWithClient:dummyCli
                                                     installStatusItem:NO];
  BOOL snapInitEmpty = (pop.snapshot.asrModel != nil && pop.snapshot.asrModel.length == 0u);
  [pop applyAsrModelFromMenu:@"sensevoice"];
  BOOL popSyncOk = snapInitEmpty && [pop.snapshot.asrModel isEqualToString:@"sensevoice"] &&
                   [pop.remoteAsrSummaryText isEqualToString:@"本地离线 · SenseVoice v2"];
  t_check("YW-106-8: popover applyAsrModelFromMenu updates snapshot & local summary", popSyncOk);

  /* 5. 截图桥接 3+1 路径测试（已运行直发 / 未运行冷启重试 / 未安装提示 / DM_PERM 未开启） */
  __block atomic_int probeCnt = 0;
  __block atomic_int launchCnt = 0;
  __block NSString *lastNotice = nil;

  /* 路径 A：已运行直发 */
  yw_mac_set_tools_capture_hooks_for_testing(
      ^BOOL(int32_t *outSt) {
        if (outSt != NULL) *outSt = 0;
        atomic_fetch_add(&probeCnt, 1);
        return YES;
      },
      ^BOOL {
        atomic_fetch_add(&launchCnt, 1);
        return YES;
      },
      5u, 4u);
  yw_mac_trigger_tools_capture_async(^(NSString *msg) {
    lastNotice = [msg copy];
  });
  t_yw106_pump_main_until(^BOOL {
    return atomic_load(&probeCnt) >= 1;
  }, 500);
  usleep(20000);
  BOOL pathRunningOk = (atomic_load(&probeCnt) == 1 && atomic_load(&launchCnt) == 0 &&
                        lastNotice == nil);

  /* 路径 B：未运行 -> 静默冷启 -> 第 3 次重试成功 */
  atomic_store(&probeCnt, 0);
  atomic_store(&launchCnt, 0);
  lastNotice = nil;
  yw_mac_set_tools_capture_hooks_for_testing(
      ^BOOL(int32_t *outSt) {
        if (outSt != NULL) *outSt = 0;
        int n = atomic_fetch_add(&probeCnt, 1) + 1;
        return (n >= 3);
      },
      ^BOOL {
        atomic_fetch_add(&launchCnt, 1);
        return YES;
      },
      5u, 5u);
  yw_mac_trigger_tools_capture_async(^(NSString *msg) {
    lastNotice = [msg copy];
  });
  t_yw106_pump_main_until(^BOOL {
    return atomic_load(&probeCnt) >= 3;
  }, 800);
  usleep(20000);
  BOOL pathColdLaunchOk = (atomic_load(&launchCnt) == 1 && atomic_load(&probeCnt) == 3 &&
                           lastNotice == nil);

  /* 路径 C：未安装 YiweiTools.app -> 弹主线程轻提示 */
  atomic_store(&probeCnt, 0);
  atomic_store(&launchCnt, 0);
  lastNotice = nil;
  yw_mac_set_tools_capture_hooks_for_testing(
      ^BOOL(int32_t *outSt) {
        if (outSt != NULL) *outSt = 0;
        atomic_fetch_add(&probeCnt, 1);
        return NO;
      },
      ^BOOL {
        atomic_fetch_add(&launchCnt, 1);
        return NO;
      },
      5u, 3u);
  yw_mac_trigger_tools_capture_async(^(NSString *msg) {
    lastNotice = [msg copy];
  });
  t_yw106_pump_main_until(^BOOL {
    return lastNotice != nil;
  }, 800);
  BOOL pathNotInstalledOk = (atomic_load(&launchCnt) == 1 && lastNotice != nil &&
                             [lastNotice containsString:@"未找到"]);

  /* 路径 D：截图功能关闭 (DM__PERM) -> 不拉起、立即提示 */
  atomic_store(&probeCnt, 0);
  atomic_store(&launchCnt, 0);
  lastNotice = nil;
  yw_mac_set_tools_capture_hooks_for_testing(
      ^BOOL(int32_t *outSt) {
        if (outSt != NULL) *outSt = DM__PERM;
        atomic_fetch_add(&probeCnt, 1);
        return NO;
      },
      ^BOOL {
        atomic_fetch_add(&launchCnt, 1);
        return YES;
      },
      5u, 3u);
  yw_mac_trigger_tools_capture_async(^(NSString *msg) {
    lastNotice = [msg copy];
  });
  t_yw106_pump_main_until(^BOOL {
    return lastNotice != nil;
  }, 800);
  BOOL pathPermDeniedOk = (atomic_load(&probeCnt) == 1 && atomic_load(&launchCnt) == 0 &&
                           lastNotice != nil && [lastNotice containsString:@"截图功能未开启"]);

  t_check("YW-106-9: tools capture bridge covers running, cold-launch, not-installed & DM_PERM",
          pathRunningOk && pathColdLaunchOk && pathNotInstalledOk && pathPermDeniedOk);

  /* 清理测试钩子与临时文件 */
  yw_mac_set_tools_capture_hooks_for_testing(nil, nil, 0u, 0u);
  yw_mac_set_tools_config_path_for_testing(nil);
  yw_mac_remote_asr_clear_memory_keychain_for_testing();
  yw_mac_remote_asr_set_keychain_memory_mode_for_testing(NO);
  yw_mac_remote_asr_set_config_path_for_testing(nil);
  [fm removeItemAtPath:tmpDir error:nil];
}

int main(void)
{
  @autoreleasepool
  {
    [NSApplication sharedApplication];
    [YWMacIcon setAssetsFallbackDirectory:@YW_MAC_ASSETS_DIR];
    test_theme_and_badge_machine();
    test_candidate_and_capsule();
    test_six_reed_icon_and_icns();
    test_hotkey_codec();
    test_atomic_updater();
    test_uds_ipc_and_popover_integration();
    test_bundled_daemon_autolaunch();
    test_cold_start_backoff_retry_recovery();
    test_single_icon_menu_and_settings_window();
    test_hotkey_recorder_and_f18_voice_flow();
    test_r1_preedit_clear_fn_synth_and_voice_edge_cases();
    test_r2_unfocused_voice_stopping_reset();
    test_p2_unified_panel_and_bridge();
    test_mic_device_and_floating_voice_button();
    test_micro_context_and_wave_breathing();
    test_bf432_caret_cache_chromium_and_voice_drafts();
    test_yw041_voice_stop_sync_idle_no_asr_flash();
    test_yw039_voice_key_interrupt_and_shortcut_guard();
    test_yw040_frameless_enter_swallow_and_asr_commit();
    test_yw035_hotword_drawer_full_scrollable_list();
    test_yw042_copy_fallback_tail16_and_warn_duration();
    test_yw043_asr_hotkey_and_orb_keep_partial();
    test_yw045_single_mod_delayed_start_and_mid_sentence_punct();
    test_yw048_external_lang_changed_commit_and_clear();
    test_yw037_remote_asr_config_and_probe();
    test_yw038_model_download_cancel_and_delete();
    test_yw044_voice_capsule_right_click_dismiss();
    test_yw049_candidate_hover_feedback();
    test_p0_p2_synthetic_event_userdata_skip();
    test_yw076_vector_icon_settings_clamp_and_voice_toast();
    test_yw083_mac_ask_cancel_main_thread_and_peer_guard();
    test_mac_multiscreen_voice_and_orb_recovery();
    test_yw104_mac_synthetic_key_closed_sequence_and_guards();
    test_yw107_mac_synthetic_mod_unconditional_release_and_hid_cleanup();
    test_yw106_orb_toolbox_menu_and_capture_bridge();

    printf("test_mac_shell: %d passed, %d failed\n", g_iPass, g_iFail);
    return (g_iFail == 0) ? 0 : 1;
  }
}
