/**
 ******************************************************************************
 * @file    yw_mac_remote_asr.m
 * @brief   macOS 远端/局域网自定义 ASR Keychain 存取、0600 原子落盘、测速与 Cocoa 配置面板实现。
 *          URL/Origin/canonical_origin/API Key 校验与 JSON 编解码统一委托 shell/common/yw_shell_remote_asr。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#import "yw_mac_remote_asr.h"
#import "yw_mac_popover.h"
#import "yw_mac_theme.h"
#import "yw_mac_uds_client.h"
#include "yw_shell_remote_asr.h"
#import <Security/Security.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define YW_MAC_RASR_PANEL_WIDTH 388.0

static NSString *const kYWRemoteAsrKeychainService = @YW_SHELL_REMOTE_ASR_KEYCHAIN_SVC;

static NSString *g_ywRemoteAsrTestConfigPath = nil;
static BOOL g_ywRemoteAsrKeychainMemMode = NO;
static NSMutableDictionary<NSString *, NSString *> *g_ywRemoteAsrMemKeychain = nil;
static YWMacRemoteAsrProbeHandler g_ywRemoteAsrTestProbeHandler = nil;

static void yw_mac_rasr_secure_zero(void *ptr, size_t len)
{
  volatile unsigned char *p = (volatile unsigned char *)ptr;
  if (p == NULL)
  {
    return;
  }
  while (len-- > 0u)
  {
    *p++ = 0u;
  }
}

static void yw_mac_rasr_copy_cstr(NSString *_Nullable src, char *dst, size_t cap)
{
  if (dst == NULL || cap == 0u)
  {
    return;
  }
  dst[0] = '\0';
  if (src == nil || src.length == 0u)
  {
    return;
  }
  const char *cStr = src.UTF8String;
  if (cStr == NULL)
  {
    return;
  }
  size_t len = strlen(cStr);
  if (len >= cap)
  {
    len = cap - 1u;
  }
  memcpy(dst, cStr, len);
  dst[len] = '\0';
}

/* ==================== 校验与规范化 Origin（薄桥接 yw_shell_remote_asr） ==================== */

BOOL yw_mac_remote_asr_validate_url(NSString *_Nullable url, NSString *_Nullable *_Nullable outError)
{
  if (outError != NULL)
  {
    *outError = nil;
  }
  const char *cUrl = (url != nil && url.length > 0u) ? url.UTF8String : "";
  char errBuf[256];
  errBuf[0] = '\0';
  if (0 != yw_shell_remote_asr_validate_url(cUrl, errBuf, sizeof(errBuf)))
  {
    return YES;
  }
  if (outError != NULL)
  {
    *outError = [NSString stringWithUTF8String:errBuf] ?: @"接口地址格式无效。";
  }
  return NO;
}

BOOL yw_mac_remote_asr_validate_api_key(NSString *_Nullable key,
                                        NSString *_Nullable *_Nullable outError)
{
  if (outError != NULL)
  {
    *outError = nil;
  }
  if (key == nil || key.length == 0u)
  {
    return YES;
  }
  NSData *utf8 = [key dataUsingEncoding:NSUTF8StringEncoding];
  if (utf8 == nil)
  {
    if (outError != NULL)
    {
      *outError = @"API Key 编码无效。";
    }
    return NO;
  }
  if (utf8.length > 0u && memchr(utf8.bytes, 0, utf8.length) != NULL)
  {
    if (outError != NULL)
    {
      *outError = @"API Key 不能包含换行或控制字符。";
    }
    return NO;
  }
  const char *cKey = key.UTF8String;
  char errBuf[160];
  errBuf[0] = '\0';
  if (0 != yw_shell_remote_asr_validate_api_key(cKey, errBuf, sizeof(errBuf)))
  {
    return YES;
  }
  if (outError != NULL)
  {
    *outError = [NSString stringWithUTF8String:errBuf] ?: @"API Key 格式无效。";
  }
  return NO;
}

BOOL yw_mac_remote_asr_same_origin(NSString *_Nullable urlA, NSString *_Nullable urlB)
{
  const char *cA = (urlA != nil) ? urlA.UTF8String : NULL;
  const char *cB = (urlB != nil) ? urlB.UTF8String : NULL;
  return (0 != yw_shell_remote_asr_same_origin(cA, cB)) ? YES : NO;
}

NSString *yw_mac_rasr_canonical_origin(NSString *_Nullable url)
{
  if (url == nil || url.length == 0u)
  {
    return @"";
  }
  char outBuf[300];
  outBuf[0] = '\0';
  if (0 == yw_shell_remote_asr_canonical_origin(url.UTF8String, outBuf, sizeof(outBuf)))
  {
    return @"";
  }
  return [NSString stringWithUTF8String:outBuf] ?: @"";
}

static NSString *yw_mac_rasr_origin_key(NSString *_Nullable url)
{
  return yw_mac_rasr_canonical_origin(url);
}

NSString *yw_mac_remote_asr_derive_models_path(NSString *_Nullable urlPath)
{
  if (urlPath.length > 0u)
  {
    NSRange r = [urlPath rangeOfString:@"/audio/transcriptions"];
    if (r.location != NSNotFound && r.location > 0u)
    {
      return [[urlPath substringToIndex:r.location] stringByAppendingString:@"/models"];
    }
  }
  return @"/v1/models";
}

static NSString *yw_mac_remote_asr_default_config_path(void)
{
  if (g_ywRemoteAsrTestConfigPath.length > 0u)
  {
    return g_ywRemoteAsrTestConfigPath;
  }
  return [NSHomeDirectory()
      stringByAppendingPathComponent:@"Library/Application Support/Yiwei/asr_remote.json"];
}

void yw_mac_remote_asr_set_config_path_for_testing(NSString *_Nullable path)
{
  g_ywRemoteAsrTestConfigPath = [path copy];
}

void yw_mac_remote_asr_set_keychain_memory_mode_for_testing(BOOL enabled)
{
  g_ywRemoteAsrKeychainMemMode = enabled;
  if (enabled && g_ywRemoteAsrMemKeychain == nil)
  {
    g_ywRemoteAsrMemKeychain = [NSMutableDictionary dictionary];
  }
}

void yw_mac_remote_asr_clear_memory_keychain_for_testing(void)
{
  if (g_ywRemoteAsrMemKeychain != nil)
  {
    [g_ywRemoteAsrMemKeychain removeAllObjects];
  }
}

void yw_mac_remote_asr_set_probe_handler_for_testing(YWMacRemoteAsrProbeHandler _Nullable handler)
{
  g_ywRemoteAsrTestProbeHandler = [handler copy];
}

/* ==================== Keychain API Key 安全存取（0 明文落盘 / 0 日志打印） ==================== */

static BOOL yw_mac_rasr_keychain_has_key(NSString *originKey)
{
  if (originKey.length == 0u)
  {
    return NO;
  }
  if (g_ywRemoteAsrKeychainMemMode)
  {
    return (g_ywRemoteAsrMemKeychain[originKey].length > 0u);
  }
  NSDictionary *query = @{
    (__bridge id)kSecClass : (__bridge id)kSecClassGenericPassword,
    (__bridge id)kSecAttrService : kYWRemoteAsrKeychainService,
    (__bridge id)kSecAttrAccount : originKey,
    (__bridge id)kSecReturnAttributes : @YES,
    (__bridge id)kSecMatchLimit : (__bridge id)kSecMatchLimitOne
  };
  CFTypeRef res = NULL;
  OSStatus st = SecItemCopyMatching((__bridge CFDictionaryRef)query, &res);
  if (res != NULL)
  {
    CFRelease(res);
  }
  return (st == errSecSuccess);
}

static NSString *_Nullable yw_mac_rasr_keychain_load_key(NSString *originKey)
{
  if (originKey.length == 0u)
  {
    return nil;
  }
  if (g_ywRemoteAsrKeychainMemMode)
  {
    return [g_ywRemoteAsrMemKeychain[originKey] copy];
  }
  NSDictionary *query = @{
    (__bridge id)kSecClass : (__bridge id)kSecClassGenericPassword,
    (__bridge id)kSecAttrService : kYWRemoteAsrKeychainService,
    (__bridge id)kSecAttrAccount : originKey,
    (__bridge id)kSecReturnData : @YES,
    (__bridge id)kSecMatchLimit : (__bridge id)kSecMatchLimitOne
  };
  CFTypeRef res = NULL;
  OSStatus st = SecItemCopyMatching((__bridge CFDictionaryRef)query, &res);
  if (st != errSecSuccess || res == NULL)
  {
    if (res != NULL)
    {
      CFRelease(res);
    }
    return nil;
  }
  NSData *data = (NSData *)CFBridgingRelease(res);
  if (![data isKindOfClass:[NSData class]] || data.length == 0u)
  {
    return nil;
  }
  return [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
}

static void yw_mac_rasr_keychain_delete_key(NSString *originKey)
{
  if (originKey.length == 0u)
  {
    return;
  }
  if (g_ywRemoteAsrKeychainMemMode)
  {
    [g_ywRemoteAsrMemKeychain removeObjectForKey:originKey];
    return;
  }
  NSDictionary *query = @{
    (__bridge id)kSecClass : (__bridge id)kSecClassGenericPassword,
    (__bridge id)kSecAttrService : kYWRemoteAsrKeychainService,
    (__bridge id)kSecAttrAccount : originKey
  };
  (void)SecItemDelete((__bridge CFDictionaryRef)query);
}

static BOOL yw_mac_rasr_keychain_save_key(NSString *originKey, NSString *plainKey)
{
  if (originKey.length == 0u || plainKey.length == 0u)
  {
    return NO;
  }
  if (!yw_mac_remote_asr_validate_api_key(plainKey, NULL))
  {
    return NO;
  }
  if (g_ywRemoteAsrKeychainMemMode)
  {
    if (g_ywRemoteAsrMemKeychain == nil)
    {
      g_ywRemoteAsrMemKeychain = [NSMutableDictionary dictionary];
    }
    g_ywRemoteAsrMemKeychain[originKey] = [plainKey copy];
    return YES;
  }
  NSData *secretData = [plainKey dataUsingEncoding:NSUTF8StringEncoding];
  if (secretData == nil || secretData.length == 0u)
  {
    return NO;
  }
  yw_mac_rasr_keychain_delete_key(originKey);
  NSMutableDictionary *addQuery = [@{
    (__bridge id)kSecClass : (__bridge id)kSecClassGenericPassword,
    (__bridge id)kSecAttrService : kYWRemoteAsrKeychainService,
    (__bridge id)kSecAttrAccount : originKey,
    (__bridge id)kSecAttrAccessible :
        (__bridge id)kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly,
    (__bridge id)kSecValueData : secretData
  } mutableCopy];

  SecAccessRef accessRef = NULL;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
  {
    SecTrustedApplicationRef selfApp = NULL;
    SecTrustedApplicationRef daemonApp = NULL;
    NSString *daemonPath = nil;
    (void)yw_mac_resolve_bundled_daemon(nil, &daemonPath, NULL);
    OSStatus stSelf = SecTrustedApplicationCreateFromPath(NULL, &selfApp);
    OSStatus stDaemon = errSecParam;
    if (daemonPath.length > 0u)
    {
      const char *cDaemon = daemonPath.fileSystemRepresentation;
      if (cDaemon != NULL && cDaemon[0] != '\0')
      {
        stDaemon = SecTrustedApplicationCreateFromPath(cDaemon, &daemonApp);
      }
    }
    if (stSelf == errSecSuccess && selfApp != NULL)
    {
      const void *apps[2] = {NULL, NULL};
      CFIndex appCount = 0;
      apps[appCount++] = selfApp;
      if (stDaemon == errSecSuccess && daemonApp != NULL)
      {
        apps[appCount++] = daemonApp;
      }
      CFArrayRef trustedList =
          CFArrayCreate(kCFAllocatorDefault, apps, appCount, &kCFTypeArrayCallBacks);
      if (trustedList != NULL)
      {
        OSStatus stAcc =
            SecAccessCreate(CFSTR("Yiwei Remote ASR API Key"), trustedList, &accessRef);
        if (stAcc != errSecSuccess && accessRef != NULL)
        {
          CFRelease(accessRef);
          accessRef = NULL;
        }
        CFRelease(trustedList);
      }
    }
    if (daemonApp != NULL)
    {
      CFRelease(daemonApp);
    }
    if (selfApp != NULL)
    {
      CFRelease(selfApp);
    }
    if (accessRef != NULL)
    {
      addQuery[(__bridge id)kSecAttrAccess] = (__bridge id)accessRef;
    }
  }
  OSStatus st = SecItemAdd((__bridge CFDictionaryRef)addQuery, NULL);
  if (st != errSecSuccess && accessRef != NULL)
  {
    [addQuery removeObjectForKey:(__bridge id)kSecAttrAccess];
    st = SecItemAdd((__bridge CFDictionaryRef)addQuery, NULL);
  }
  if (accessRef != NULL)
  {
    [addQuery removeObjectForKey:(__bridge id)kSecAttrAccess];
    CFRelease(accessRef);
  }
#pragma clang diagnostic pop
  return (st == errSecSuccess);
}

/* ==================== 远端 ASR JSON 配置读写（0600 原子落盘，委托 yw_shell_remote_asr） ==================== */

@interface YWMacRemoteAsrConfig : NSObject
@property(nonatomic, assign) BOOL enabled;
@property(nonatomic, copy) NSString *endpointUrl;
@property(nonatomic, copy) NSString *model;
@property(nonatomic, copy) NSString *partialModel;
@property(nonatomic, assign) uint32_t timeoutMs;
@property(nonatomic, assign) BOOL fallbackLocal;
@end

@implementation YWMacRemoteAsrConfig

- (instancetype)init
{
  self = [super init];
  if (self != nil)
  {
    _enabled = NO;
    _endpointUrl = @"";
    _model = @"";
    _partialModel = @"";
    _timeoutMs = (uint32_t)YW_SHELL_REMOTE_ASR_DEFAULT_TIMEOUT_MS;
    _fallbackLocal = YES;
  }
  return self;
}

@end

static YWMacRemoteAsrConfig *yw_mac_rasr_load_config(void)
{
  YWMacRemoteAsrConfig *cfg = [[YWMacRemoteAsrConfig alloc] init];
  NSString *path = yw_mac_remote_asr_default_config_path();
  NSData *data = [NSData dataWithContentsOfFile:path];
  if (data == nil || data.length == 0u || data.length > YW_SHELL_REMOTE_ASR_JSON_MAX)
  {
    return cfg;
  }
  yw_shell_remote_asr_cfg_st stCfg;
  if (0 == yw_shell_remote_asr_parse_json((const char *)data.bytes, (size_t)data.length, &stCfg))
  {
    return cfg;
  }
  cfg.enabled = (0 != stCfg.bEnabled) ? YES : NO;
  cfg.endpointUrl = [NSString stringWithUTF8String:stCfg.acEndpointUrl] ?: @"";
  cfg.model = [NSString stringWithUTF8String:stCfg.acModel] ?: @"";
  cfg.partialModel = [NSString stringWithUTF8String:stCfg.acPartialModel] ?: @"";
  cfg.timeoutMs = (uint32_t)yw_shell_remote_asr_clamp_timeout_ms(stCfg.i32TimeoutMs);
  cfg.fallbackLocal = (0 != stCfg.bFallbackLocal) ? YES : NO;
  yw_mac_rasr_secure_zero(&stCfg, sizeof(stCfg));
  return cfg;
}

static BOOL yw_mac_rasr_write_atomic_0600(NSString *destPath, NSData *payload)
{
  if (destPath.length == 0u || payload == nil)
  {
    return NO;
  }
  NSString *parentDir = [destPath stringByDeletingLastPathComponent];
  if (parentDir.length > 0u)
  {
    NSFileManager *fm = [NSFileManager defaultManager];
    if (![fm fileExistsAtPath:parentDir])
    {
      (void)[fm createDirectoryAtPath:parentDir
          withIntermediateDirectories:YES
                           attributes:@{NSFilePosixPermissions : @(0700)}
                                error:nil];
    }
  }
  NSString *tmpPath = [NSString stringWithFormat:@"%@.tmp.%d", destPath, (int)getpid()];
  const char *cTmp = tmpPath.fileSystemRepresentation;
  const char *cDst = destPath.fileSystemRepresentation;
  if (cTmp == NULL || cDst == NULL)
  {
    return NO;
  }
  int fd = open(cTmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (fd < 0)
  {
    return NO;
  }
  (void)fchmod(fd, 0600);
  const uint8_t *buf = (const uint8_t *)payload.bytes;
  size_t left = (size_t)payload.length;
  BOOL writeOk = YES;
  while (left > 0u)
  {
    ssize_t n = write(fd, buf, left);
    if (n > 0)
    {
      buf += (size_t)n;
      left -= (size_t)n;
    }
    else if (n < 0 && errno == EINTR)
    {
      continue;
    }
    else
    {
      writeOk = NO;
      break;
    }
  }
  if (writeOk)
  {
    (void)fsync(fd);
  }
  (void)close(fd);
  if (!writeOk)
  {
    (void)unlink(cTmp);
    return NO;
  }
  if (rename(cTmp, cDst) != 0)
  {
    (void)unlink(cTmp);
    return NO;
  }
  return YES;
}

static BOOL yw_mac_rasr_save_config(YWMacRemoteAsrConfig *cfg,
                                    NSString *_Nullable *_Nullable outError)
{
  if (outError != NULL)
  {
    *outError = nil;
  }
  if (cfg == nil)
  {
    return NO;
  }
  if (cfg.enabled || cfg.endpointUrl.length > 0u)
  {
    if (!yw_mac_remote_asr_validate_url(cfg.endpointUrl, outError))
    {
      return NO;
    }
  }
  yw_shell_remote_asr_cfg_st stCfg;
  yw_shell_remote_asr_cfg_defaults(&stCfg);
  stCfg.bEnabled = cfg.enabled ? 1 : 0;
  yw_mac_rasr_copy_cstr(cfg.endpointUrl, stCfg.acEndpointUrl, sizeof(stCfg.acEndpointUrl));
  yw_mac_rasr_copy_cstr(cfg.model, stCfg.acModel, sizeof(stCfg.acModel));
  yw_mac_rasr_copy_cstr(cfg.partialModel, stCfg.acPartialModel, sizeof(stCfg.acPartialModel));
  stCfg.acApiKeyEnc[0] = '\0';
  stCfg.i32TimeoutMs = yw_shell_remote_asr_clamp_timeout_ms((int32)cfg.timeoutMs);
  stCfg.bFallbackLocal = cfg.fallbackLocal ? 1 : 0;

  char jsonBuf[8192];
  if (0 == yw_shell_remote_asr_format_json(&stCfg, jsonBuf, sizeof(jsonBuf)))
  {
    yw_mac_rasr_secure_zero(&stCfg, sizeof(stCfg));
    yw_mac_rasr_secure_zero(jsonBuf, sizeof(jsonBuf));
    if (outError != NULL)
    {
      *outError = @"序列化远端语音配置失败。";
    }
    return NO;
  }
  yw_mac_rasr_secure_zero(&stCfg, sizeof(stCfg));

  NSData *outData = [NSData dataWithBytes:jsonBuf length:strlen(jsonBuf)];
  yw_mac_rasr_secure_zero(jsonBuf, sizeof(jsonBuf));
  BOOL ok = yw_mac_rasr_write_atomic_0600(yw_mac_remote_asr_default_config_path(), outData);
  if (!ok && outError != NULL)
  {
    *outError = @"写入配置文件失败，请检查本地目录权限。";
  }
  return ok;
}

BOOL yw_mac_remote_asr_get_summary(NSString *_Nullable *_Nullable outSummary,
                                   NSString *_Nullable modelDir)
{
  YWMacRemoteAsrConfig *cfg = yw_mac_rasr_load_config();
  NSString *summary = nil;
  if (!cfg.enabled)
  {
    BOOL qwenReady = yw_mac_probe_qwen3_asr_ready(modelDir);
    BOOL svReady = (!qwenReady) && yw_mac_probe_sensevoice_asr_ready(modelDir);
    summary = svReady ? @"本地离线 · SenseVoice" : @"本地离线 · Qwen3-ASR";
  }
  else
  {
    NSString *tag = cfg.model;
    if (tag.length == 0u)
    {
      yw_shell_remote_asr_origin_st orig;
      if (0 != yw_shell_remote_asr_parse_url(cfg.endpointUrl.UTF8String, &orig, NULL, 0u))
      {
        tag = [NSString stringWithUTF8String:orig.acHostLow];
      }
    }
    summary = (tag.length > 0u) ? [NSString stringWithFormat:@"远端 · %@", tag] : @"远端 · 已启用";
  }
  if (outSummary != NULL)
  {
    *outSummary = summary;
  }
  return cfg.enabled;
}

BOOL yw_mac_remote_asr_get_menu_info(BOOL *_Nullable outConfigured,
                                     BOOL *_Nullable outEnabled,
                                     BOOL *_Nullable outIsLan,
                                     NSString *_Nullable *_Nullable outLabel)
{
  YWMacRemoteAsrConfig *cfg = yw_mac_rasr_load_config();
  yw_shell_remote_asr_cfg_st stCfg;
  yw_shell_remote_asr_cfg_defaults(&stCfg);
  stCfg.bEnabled = cfg.enabled ? 1 : 0;
  yw_mac_rasr_copy_cstr(cfg.endpointUrl, stCfg.acEndpointUrl, sizeof(stCfg.acEndpointUrl));
  yw_mac_rasr_copy_cstr(cfg.model, stCfg.acModel, sizeof(stCfg.acModel));
  yw_mac_rasr_copy_cstr(cfg.partialModel, stCfg.acPartialModel, sizeof(stCfg.acPartialModel));
  stCfg.i32TimeoutMs = (int32)cfg.timeoutMs;
  stCfg.bFallbackLocal = cfg.fallbackLocal ? 1 : 0;

  int isLan = 0;
  char labelBuf[160];
  labelBuf[0] = '\0';
  int configured = yw_shell_remote_asr_format_menu_label(&stCfg, &isLan, labelBuf, sizeof(labelBuf));
  yw_mac_rasr_secure_zero(&stCfg, sizeof(stCfg));

  BOOL isConf = (configured != 0);
  if (outConfigured != NULL)
  {
    *outConfigured = isConf;
  }
  if (outEnabled != NULL)
  {
    *outEnabled = (isConf && cfg.enabled);
  }
  if (outIsLan != NULL)
  {
    *outIsLan = (isConf && isLan != 0);
  }
  if (outLabel != NULL)
  {
    *outLabel = isConf ? ([NSString stringWithUTF8String:labelBuf] ?: @"") : @"";
  }
  return isConf;
}

BOOL yw_mac_remote_asr_set_enabled(BOOL enabled, NSString *_Nullable *_Nullable outError)
{
  if (outError != NULL)
  {
    *outError = nil;
  }
  NSString *path = yw_mac_remote_asr_default_config_path();
  NSData *data = [NSData dataWithContentsOfFile:path];
  if (data == nil || data.length == 0u || data.length > YW_SHELL_REMOTE_ASR_JSON_MAX)
  {
    if (!enabled)
    {
      return YES;
    }
    if (outError != NULL)
    {
      *outError = @"尚未配置远端语音服务地址。";
    }
    return NO;
  }

  yw_shell_remote_asr_cfg_st stCfg;
  if (0 == yw_shell_remote_asr_parse_json((const char *)data.bytes, (size_t)data.length, &stCfg))
  {
    yw_mac_rasr_secure_zero(&stCfg, sizeof(stCfg));
    if (outError != NULL)
    {
      *outError = @"读取远端语音配置失败。";
    }
    return NO;
  }

  if (!enabled && stCfg.bEnabled == 0)
  {
    yw_mac_rasr_secure_zero(&stCfg, sizeof(stCfg));
    return YES;
  }
  if (enabled)
  {
    char errBuf[256];
    errBuf[0] = '\0';
    if (stCfg.acEndpointUrl[0] == '\0' ||
        0 == yw_shell_remote_asr_validate_url(stCfg.acEndpointUrl, errBuf, sizeof(errBuf)))
    {
      yw_mac_rasr_secure_zero(&stCfg, sizeof(stCfg));
      if (outError != NULL)
      {
        *outError = (errBuf[0] != '\0') ? ([NSString stringWithUTF8String:errBuf] ?: @"接口地址无效。")
                                        : @"请先配置合法的远端语音服务地址。";
      }
      return NO;
    }
    if (stCfg.bEnabled != 0)
    {
      yw_mac_rasr_secure_zero(&stCfg, sizeof(stCfg));
      return YES;
    }
  }

  stCfg.bEnabled = enabled ? 1 : 0;
  char jsonBuf[8192];
  if (0 == yw_shell_remote_asr_format_json(&stCfg, jsonBuf, sizeof(jsonBuf)))
  {
    yw_mac_rasr_secure_zero(&stCfg, sizeof(stCfg));
    yw_mac_rasr_secure_zero(jsonBuf, sizeof(jsonBuf));
    if (outError != NULL)
    {
      *outError = @"序列化远端语音配置失败。";
    }
    return NO;
  }
  yw_mac_rasr_secure_zero(&stCfg, sizeof(stCfg));

  NSData *outData = [NSData dataWithBytes:jsonBuf length:strlen(jsonBuf)];
  yw_mac_rasr_secure_zero(jsonBuf, sizeof(jsonBuf));
  BOOL ok = yw_mac_rasr_write_atomic_0600(path, outData);
  if (!ok && outError != NULL)
  {
    *outError = @"写入配置文件失败，请检查本地目录权限。";
  }
  return ok;
}

/* ==================== NSURLSession 连通性与延迟测速（禁重定向 + 局域网直连） ==================== */

@interface YWMacRemoteAsrProbeDelegate : NSObject <NSURLSessionTaskDelegate>
@property(nonatomic, assign) BOOL blockedRedirect;
@property(nonatomic, assign) NSInteger redirectStatus;
@end

@implementation YWMacRemoteAsrProbeDelegate

- (void)URLSession:(NSURLSession *)session
                          task:(NSURLSessionTask *)task
    willPerformHTTPRedirection:(NSHTTPURLResponse *)response
                    newRequest:(NSURLRequest *)request
             completionHandler:(void (^)(NSURLRequest *_Nullable))completionHandler
{
  (void)session;
  (void)task;
  (void)request;
  self.blockedRedirect = YES;
  self.redirectStatus = response.statusCode;
  completionHandler(nil);
}

@end

static BOOL yw_mac_rasr_probe_once(NSURL *probeUrl, BOOL isHttps, NSString *_Nullable apiKey,
                                   NSInteger *outStatus, NSError *_Nullable *_Nullable outErr,
                                   BOOL *outRedirectBlocked, uint64_t *outElapsedMs)
{
  *outStatus = 0;
  *outRedirectBlocked = NO;
  *outElapsedMs = 0u;
  if (outErr != NULL)
  {
    *outErr = nil;
  }

  NSURLSessionConfiguration *cfg = [NSURLSessionConfiguration ephemeralSessionConfiguration];
  cfg.timeoutIntervalForRequest = 1.5;
  cfg.timeoutIntervalForResource = 1.5;
  cfg.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
  if (!isHttps)
  {
    cfg.connectionProxyDictionary = @{};
  }

  YWMacRemoteAsrProbeDelegate *del = [[YWMacRemoteAsrProbeDelegate alloc] init];
  NSURLSession *session = [NSURLSession sessionWithConfiguration:cfg delegate:del delegateQueue:nil];
  NSMutableURLRequest *req = [NSMutableURLRequest requestWithURL:probeUrl];
  req.HTTPMethod = @"GET";
  [req setValue:@"Yiwei/0.1" forHTTPHeaderField:@"User-Agent"];
  if (apiKey.length > 0u)
  {
    [req setValue:[NSString stringWithFormat:@"Bearer %@", apiKey]
        forHTTPHeaderField:@"Authorization"];
  }

  dispatch_semaphore_t sem = dispatch_semaphore_create(0);
  __block NSInteger statusCode = 0;
  __block NSError *respErr = nil;
  __block BOOL gotHttp = NO;
  uint64_t t0 = yw_mac_mono_ms();

  NSURLSessionDataTask *task =
      [session dataTaskWithRequest:req
                 completionHandler:^(NSData *_Nullable data, NSURLResponse *_Nullable response,
                                     NSError *_Nullable error) {
                   (void)data;
                   if ([response isKindOfClass:[NSHTTPURLResponse class]])
                   {
                     statusCode = ((NSHTTPURLResponse *)response).statusCode;
                     gotHttp = YES;
                   }
                   respErr = error;
                   dispatch_semaphore_signal(sem);
                 }];
  [task resume];
  long waitRc = dispatch_semaphore_wait(
      sem, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(2.0 * NSEC_PER_SEC)));
  uint64_t dt = yw_mac_mono_ms() - t0;
  if (waitRc != 0)
  {
    [session invalidateAndCancel];
    if (outErr != NULL)
    {
      *outErr = [NSError errorWithDomain:NSURLErrorDomain code:NSURLErrorTimedOut userInfo:nil];
    }
    return NO;
  }
  [session finishTasksAndInvalidate];

  *outElapsedMs = dt;
  if (del.blockedRedirect)
  {
    *outRedirectBlocked = YES;
    *outStatus = del.redirectStatus;
    return YES;
  }
  if (gotHttp)
  {
    *outStatus = statusCode;
    return YES;
  }
  if (outErr != NULL)
  {
    *outErr = respErr;
  }
  return NO;
}

static NSString *yw_mac_rasr_format_probe_result(BOOL gotResp, NSInteger statusCode,
                                                 BOOL redirectBlocked, NSError *_Nullable err,
                                                 uint64_t elapsedMs, BOOL *outOk)
{
  *outOk = NO;
  if (gotResp)
  {
    if (redirectBlocked || statusCode == 301 || statusCode == 302 || statusCode == 303 ||
        statusCode == 307 || statusCode == 308)
    {
      return [NSString stringWithFormat:@"服务端返回重定向（HTTP %ld，已安全拦截）",
                                        (long)statusCode];
    }
    if (statusCode >= 200 && statusCode < 300)
    {
      *outOk = YES;
      return [NSString stringWithFormat:@"已连通（%llu ms）", (unsigned long long)elapsedMs];
    }
    if (statusCode == 401 || statusCode == 403)
    {
      return [NSString stringWithFormat:@"鉴权失败（HTTP %ld，请检查 API Key）", (long)statusCode];
    }
    if (statusCode == 404 || statusCode == 405)
    {
      return [NSString stringWithFormat:@"服务可达但探测路径返回 HTTP %ld", (long)statusCode];
    }
    return [NSString stringWithFormat:@"服务返回异常（HTTP %ld）", (long)statusCode];
  }
  if (err != nil)
  {
    if (err.code == NSURLErrorTimedOut)
    {
      return @"连接超时（>1.5s，请检查服务是否已启动）";
    }
    if (err.code == NSURLErrorCannotConnectToHost)
    {
      return @"无法连接到服务器（请检查地址与端口）";
    }
    if (err.code == NSURLErrorCannotFindHost || err.code == NSURLErrorDNSLookupFailed)
    {
      return @"域名或主机名无法解析";
    }
    if (err.code == NSURLErrorSecureConnectionFailed ||
        err.code == NSURLErrorServerCertificateHasBadDate ||
        err.code == NSURLErrorServerCertificateUntrusted ||
        err.code == NSURLErrorServerCertificateHasUnknownRoot ||
        err.code == NSURLErrorServerCertificateNotYetValid)
    {
      return @"HTTPS 证书校验失败";
    }
    return [NSString stringWithFormat:@"连接失败（错误码 %ld）", (long)err.code];
  }
  return @"连接失败";
}

static NSURL *_Nullable yw_mac_rasr_build_probe_url(const yw_shell_remote_asr_origin_st *orig,
                                                    NSString *path)
{
  NSURLComponents *comp = [[NSURLComponents alloc] init];
  BOOL isHttps = (0 != orig->bHttps) ? YES : NO;
  comp.scheme = isHttps ? @"https" : @"http";
  comp.host = [NSString stringWithUTF8String:orig->acHostLow];
  BOOL isDefaultPort =
      (isHttps && orig->u16Port == 443u) || (!isHttps && orig->u16Port == 80u);
  if (!isDefaultPort)
  {
    comp.port = @(orig->u16Port);
  }
  comp.path = (path.length > 0u) ? path : @"/health";
  return comp.URL;
}

static void yw_mac_rasr_run_probe_async(NSString *urlStr, NSString *_Nullable apiKey,
                                        void (^completion)(BOOL ok, NSString *message))
{
  if (g_ywRemoteAsrTestProbeHandler != nil)
  {
    g_ywRemoteAsrTestProbeHandler(urlStr, apiKey, completion);
    return;
  }
  NSString *urlCopy = [urlStr copy];
  NSString *keyCopy = [apiKey copy];
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    yw_shell_remote_asr_origin_st orig;
    char errBuf[256];
    errBuf[0] = '\0';
    if (0 == yw_shell_remote_asr_parse_url(urlCopy.UTF8String, &orig, errBuf, sizeof(errBuf)))
    {
      NSString *msg = [NSString stringWithUTF8String:errBuf] ?: @"接口地址无效。";
      dispatch_async(dispatch_get_main_queue(), ^{
        completion(NO, msg);
      });
      return;
    }
    NSString *errMsg = nil;
    if (keyCopy.length > 0u && !yw_mac_remote_asr_validate_api_key(keyCopy, &errMsg))
    {
      NSString *msg = errMsg ?: @"API Key 无效。";
      dispatch_async(dispatch_get_main_queue(), ^{
        completion(NO, msg);
      });
      return;
    }

    BOOL isHttps = (0 != orig.bHttps) ? YES : NO;
    NSURLComponents *parsed = [NSURLComponents componentsWithString:urlCopy];
    NSString *modelsPath = yw_mac_remote_asr_derive_models_path(parsed.path);
    NSURL *healthUrl = yw_mac_rasr_build_probe_url(&orig, @"/health");
    NSURL *modelsUrl = yw_mac_rasr_build_probe_url(&orig, modelsPath);
    NSURL *v1ModelsUrl = yw_mac_rasr_build_probe_url(&orig, @"/v1/models");

    NSInteger statusCode = 0;
    NSError *err = nil;
    BOOL redirectBlocked = NO;
    uint64_t elapsedMs = 0u;
    BOOL gotResp = NO;

    if (healthUrl != nil)
    {
      gotResp = yw_mac_rasr_probe_once(healthUrl, isHttps, keyCopy, &statusCode, &err,
                                       &redirectBlocked, &elapsedMs);
    }
    if (gotResp && !redirectBlocked && (statusCode == 404 || statusCode == 405) && modelsUrl != nil)
    {
      gotResp = yw_mac_rasr_probe_once(modelsUrl, isHttps, keyCopy, &statusCode, &err,
                                       &redirectBlocked, &elapsedMs);
      if (gotResp && !redirectBlocked && (statusCode == 404 || statusCode == 405) &&
          ![modelsPath isEqualToString:@"/v1/models"] && v1ModelsUrl != nil)
      {
        gotResp = yw_mac_rasr_probe_once(v1ModelsUrl, isHttps, keyCopy, &statusCode, &err,
                                         &redirectBlocked, &elapsedMs);
      }
    }

    BOOL ok = NO;
    NSString *msg =
        yw_mac_rasr_format_probe_result(gotResp, statusCode, redirectBlocked, err, elapsedMs, &ok);
    dispatch_async(dispatch_get_main_queue(), ^{
      completion(ok, msg);
    });
  });
}

/* ==================== YWMacRemoteAsrPanelController ==================== */

typedef NS_ENUM(NSInteger, YWMacRasrStatusKind) {
  YWMacRasrStatusNone = 0,
  YWMacRasrStatusInfo = 1,
  YWMacRasrStatusOk = 2,
  YWMacRasrStatusErr = 3
};

@implementation YWMacRemoteAsrPanelController
{
  YWMacRemoteAsrConfig *_loadedCfg;
  NSButton *_enabledCheck;
  NSTextField *_urlField;
  NSTextField *_modelField;
  NSButton *_clearKeyBtn;
  NSSecureTextField *_apiKeyField;
  NSButton *_fallbackCheck;
  NSTextField *_statusLabel;
  NSButton *_testBtn;
  NSButton *_saveBtn;
  NSButton *_cancelBtn;
  BOOL _hasSavedKey;
  BOOL _clearSavedKey;
  BOOL _probing;
  uint32_t _probeSeq;
  YWMacRasrStatusKind _statusKind;
  NSString *_statusText;
}

- (void)loadView
{
  NSView *root = [[NSView alloc] initWithFrame:NSMakeRect(0.0, 0.0, YW_MAC_RASR_PANEL_WIDTH, 326.0)];
  root.wantsLayer = YES;
  self.view = root;
  [self reloadFromDiskAndRebuild];
}

- (NSTextField *)makePanelLabel:(NSString *)text font:(NSFont *)font color:(NSColor *)color
{
  NSTextField *tf = [NSTextField labelWithString:(text ?: @"")];
  tf.font = font;
  tf.textColor = color;
  tf.lineBreakMode = NSLineBreakByTruncatingTail;
  tf.translatesAutoresizingMaskIntoConstraints = NO;
  return tf;
}

- (void)applyStatusKind:(YWMacRasrStatusKind)kind text:(NSString *)text
{
  _statusKind = kind;
  _statusText = [text copy] ?: @"";
  if (_statusLabel == nil)
  {
    return;
  }
  BOOL isDark = yw_mac_is_dark_appearance();
  NSColor *col = [YWMacTheme popoverSecondaryTextForDark:isDark];
  if (kind == YWMacRasrStatusOk)
  {
    col = isDark ? yw_mac_color_hex(0x4CC37Au, 1.0) : yw_mac_color_hex(0x238647u, 1.0);
  }
  else if (kind == YWMacRasrStatusErr)
  {
    col = [YWMacTheme alertRedColorForDark:isDark];
  }
  _statusLabel.textColor = col;
  _statusLabel.stringValue = _statusText;
}

- (void)cancelPendingProbe
{
  _probeSeq++;
  _probing = NO;
  if (_testBtn != nil)
  {
    _testBtn.enabled = YES;
    _testBtn.title = @"测试连接";
  }
}

- (void)refreshAppearance
{
  if (self.view == nil)
  {
    return;
  }
  BOOL isDark = yw_mac_is_dark_appearance();
  NSColor *bg = [YWMacTheme popoverBackgroundForDark:isDark];
  self.view.layer.backgroundColor = bg.CGColor;
  if (self.view.window != nil)
  {
    self.view.window.backgroundColor = bg;
  }
  [self applyStatusKind:_statusKind text:(_statusText ?: @"")];
}

- (void)reloadFromDiskAndRebuild
{
  [self cancelPendingProbe];
  _loadedCfg = yw_mac_rasr_load_config();
  _clearSavedKey = NO;
  NSString *loadedOrigin = yw_mac_rasr_origin_key(_loadedCfg.endpointUrl);
  _hasSavedKey = yw_mac_rasr_keychain_has_key(loadedOrigin);
  _statusKind = YWMacRasrStatusNone;
  _statusText = @"";

  if (self.view == nil)
  {
    return;
  }
  for (NSView *sub in [self.view.subviews copy])
  {
    [sub removeFromSuperview];
  }

  BOOL isDark = yw_mac_is_dark_appearance();
  NSColor *bg = [YWMacTheme popoverBackgroundForDark:isDark];
  NSColor *ink = [YWMacTheme popoverPrimaryTextForDark:isDark];
  NSColor *ink2 = [YWMacTheme popoverSecondaryTextForDark:isDark];
  NSFont *lblFont = [NSFont systemFontOfSize:12.0 weight:NSFontWeightMedium];
  NSFont *subFont = [NSFont systemFontOfSize:11.5];
  CGFloat ctrlW = YW_MAC_RASR_PANEL_WIDTH - 36.0;

  self.view.layer.backgroundColor = bg.CGColor;
  if (self.view.window != nil)
  {
    self.view.window.backgroundColor = bg;
  }

  NSStackView *stack = [[NSStackView alloc] initWithFrame:NSZeroRect];
  stack.orientation = NSUserInterfaceLayoutOrientationVertical;
  stack.alignment = NSLayoutAttributeLeading;
  stack.spacing = 8.0;
  stack.edgeInsets = NSEdgeInsetsMake(14.0, 18.0, 14.0, 18.0);
  stack.translatesAutoresizingMaskIntoConstraints = NO;

  /* 1. 启用远端 ASR 开关 */
  _enabledCheck =
      [NSButton checkboxWithTitle:@"启用远端 OpenAI 兼容语音服务（本机 0 显存/内存）"
                           target:self
                           action:@selector(onToggleEnabled:)];
  _enabledCheck.identifier = @"yw.remoteAsrEnabled";
  _enabledCheck.font = [NSFont systemFontOfSize:12.5 weight:NSFontWeightMedium];
  _enabledCheck.state = _loadedCfg.enabled ? NSControlStateValueOn : NSControlStateValueOff;
  [stack addArrangedSubview:_enabledCheck];

  /* 2. Endpoint URL */
  [stack addArrangedSubview:[self makePanelLabel:@"接口地址" font:lblFont color:ink]];
  _urlField = [[NSTextField alloc] initWithFrame:NSMakeRect(0.0, 0.0, ctrlW, 24.0)];
  _urlField.identifier = @"yw.remoteAsrUrl";
  _urlField.controlSize = NSControlSizeSmall;
  _urlField.font = [NSFont systemFontOfSize:12.0];
  _urlField.placeholderString = @"https://.../v1/audio/transcriptions 或 http://192.168.x.x:8765/...";
  _urlField.stringValue = _loadedCfg.endpointUrl ?: @"";
  _urlField.translatesAutoresizingMaskIntoConstraints = NO;
  [_urlField.widthAnchor constraintEqualToConstant:ctrlW].active = YES;
  [stack addArrangedSubview:_urlField];

  /* 3. Model 名称 */
  [stack addArrangedSubview:[self makePanelLabel:@"模型名称" font:lblFont color:ink]];
  _modelField = [[NSTextField alloc] initWithFrame:NSMakeRect(0.0, 0.0, ctrlW, 24.0)];
  _modelField.identifier = @"yw.remoteAsrModel";
  _modelField.controlSize = NSControlSizeSmall;
  _modelField.font = [NSFont systemFontOfSize:12.0];
  _modelField.placeholderString = @"whisper-1 / Qwen3-ASR（局域网可留空）";
  _modelField.stringValue = _loadedCfg.model ?: @"";
  _modelField.translatesAutoresizingMaskIntoConstraints = NO;
  [_modelField.widthAnchor constraintEqualToConstant:ctrlW].active = YES;
  [stack addArrangedSubview:_modelField];

  /* 4. API Key 标题行 + 清除按钮 */
  NSStackView *keyHdrRow = [[NSStackView alloc] initWithFrame:NSZeroRect];
  keyHdrRow.orientation = NSUserInterfaceLayoutOrientationHorizontal;
  keyHdrRow.alignment = NSLayoutAttributeCenterY;
  keyHdrRow.translatesAutoresizingMaskIntoConstraints = NO;
  [keyHdrRow.widthAnchor constraintEqualToConstant:ctrlW].active = YES;
  [keyHdrRow addArrangedSubview:[self makePanelLabel:@"API Key（局域网可留空）"
                                                font:lblFont
                                               color:ink]];
  NSView *keySp = [[NSView alloc] initWithFrame:NSZeroRect];
  [keySp setContentHuggingPriority:NSLayoutPriorityDefaultLow - 10.0
                    forOrientation:NSLayoutConstraintOrientationHorizontal];
  [keyHdrRow addArrangedSubview:keySp];
  _clearKeyBtn = [NSButton buttonWithTitle:@"清除 Key"
                                    target:self
                                    action:@selector(onClearSavedKey:)];
  _clearKeyBtn.identifier = @"yw.remoteAsrClearKey";
  _clearKeyBtn.bezelStyle = NSBezelStyleRounded;
  _clearKeyBtn.controlSize = NSControlSizeMini;
  _clearKeyBtn.font = [NSFont systemFontOfSize:11.0];
  _clearKeyBtn.hidden = !_hasSavedKey;
  [keyHdrRow addArrangedSubview:_clearKeyBtn];
  [stack addArrangedSubview:keyHdrRow];

  _apiKeyField = [[NSSecureTextField alloc] initWithFrame:NSMakeRect(0.0, 0.0, ctrlW, 24.0)];
  _apiKeyField.identifier = @"yw.remoteAsrApiKey";
  _apiKeyField.controlSize = NSControlSizeSmall;
  _apiKeyField.font = [NSFont systemFontOfSize:12.0];
  _apiKeyField.placeholderString =
      _hasSavedKey ? @"已安全存至系统钥匙串（留空沿用）" : @"sk-...（选填）";
  _apiKeyField.stringValue = @"";
  _apiKeyField.translatesAutoresizingMaskIntoConstraints = NO;
  [_apiKeyField.widthAnchor constraintEqualToConstant:ctrlW].active = YES;
  [stack addArrangedSubview:_apiKeyField];

  /* 5. 本地离线回退开关 */
  _fallbackCheck =
      [NSButton checkboxWithTitle:@"连接失败或超时自动回退本地离线模型"
                           target:self
                           action:@selector(onToggleFallback:)];
  _fallbackCheck.identifier = @"yw.remoteAsrFallback";
  _fallbackCheck.font = [NSFont systemFontOfSize:12.0];
  _fallbackCheck.state = _loadedCfg.fallbackLocal ? NSControlStateValueOn : NSControlStateValueOff;
  [stack addArrangedSubview:_fallbackCheck];

  /* 6. 状态与测速结果行 */
  _statusLabel = [self makePanelLabel:@"" font:subFont color:ink2];
  _statusLabel.identifier = @"yw.remoteAsrStatus";
  _statusLabel.maximumNumberOfLines = 2;
  _statusLabel.lineBreakMode = NSLineBreakByWordWrapping;
  _statusLabel.preferredMaxLayoutWidth = ctrlW;
  [_statusLabel.widthAnchor constraintEqualToConstant:ctrlW].active = YES;
  [_statusLabel.heightAnchor constraintGreaterThanOrEqualToConstant:18.0].active = YES;
  [stack addArrangedSubview:_statusLabel];

  /* 7. 底部动作按钮：测试连接 | 保存 / 取消 */
  NSStackView *btnRow = [[NSStackView alloc] initWithFrame:NSZeroRect];
  btnRow.orientation = NSUserInterfaceLayoutOrientationHorizontal;
  btnRow.alignment = NSLayoutAttributeCenterY;
  btnRow.spacing = 8.0;
  btnRow.translatesAutoresizingMaskIntoConstraints = NO;
  [btnRow.widthAnchor constraintEqualToConstant:ctrlW].active = YES;

  _testBtn = [NSButton buttonWithTitle:@"测试连接"
                                target:self
                                action:@selector(onTestConnection:)];
  _testBtn.identifier = @"yw.remoteAsrTestBtn";
  _testBtn.bezelStyle = NSBezelStyleRounded;
  _testBtn.controlSize = NSControlSizeSmall;
  [btnRow addArrangedSubview:_testBtn];

  NSView *btnSp = [[NSView alloc] initWithFrame:NSZeroRect];
  [btnSp setContentHuggingPriority:NSLayoutPriorityDefaultLow - 10.0
                    forOrientation:NSLayoutConstraintOrientationHorizontal];
  [btnRow addArrangedSubview:btnSp];

  _saveBtn = [NSButton buttonWithTitle:@"保存" target:self action:@selector(onSave:)];
  _saveBtn.identifier = @"yw.remoteAsrSaveBtn";
  _saveBtn.bezelStyle = NSBezelStyleRounded;
  _saveBtn.controlSize = NSControlSizeSmall;
  _saveBtn.keyEquivalent = @"\r";
  [btnRow addArrangedSubview:_saveBtn];

  _cancelBtn = [NSButton buttonWithTitle:@"取消" target:self action:@selector(onCancel:)];
  _cancelBtn.identifier = @"yw.remoteAsrCancelBtn";
  _cancelBtn.bezelStyle = NSBezelStyleRounded;
  _cancelBtn.controlSize = NSControlSizeSmall;
  [btnRow addArrangedSubview:_cancelBtn];
  [stack addArrangedSubview:btnRow];

  [self.view addSubview:stack];
  [NSLayoutConstraint activateConstraints:@[
    [stack.topAnchor constraintEqualToAnchor:self.view.topAnchor],
    [stack.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
    [stack.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
    [stack.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor]
  ]];
  [self.view layoutSubtreeIfNeeded];
  CGFloat h = MAX(308.0, stack.fittingSize.height);
  self.view.frame = NSMakeRect(0.0, 0.0, YW_MAC_RASR_PANEL_WIDTH, h);
  if (self.view.window != nil)
  {
    [self.view.window setContentSize:NSMakeSize(YW_MAC_RASR_PANEL_WIDTH, h)];
  }
}

- (void)onToggleEnabled:(id)sender
{
  (void)sender;
}

- (void)onToggleFallback:(id)sender
{
  (void)sender;
}

- (void)onClearSavedKey:(id)sender
{
  (void)sender;
  _clearSavedKey = YES;
  _apiKeyField.stringValue = @"";
  _apiKeyField.placeholderString = @"已标记清除（点保存生效）";
  _clearKeyBtn.hidden = YES;
  [self applyStatusKind:YWMacRasrStatusInfo text:@"已标记清除已存 API Key，点保存后生效"];
}

- (void)onTestConnection:(id)sender
{
  (void)sender;
  if (_probing)
  {
    return;
  }
  NSCharacterSet *ws = [NSCharacterSet whitespaceAndNewlineCharacterSet];
  NSString *url = [(_urlField.stringValue ?: @"") stringByTrimmingCharactersInSet:ws];
  NSString *errMsg = nil;
  if (!yw_mac_remote_asr_validate_url(url, &errMsg))
  {
    [self applyStatusKind:YWMacRasrStatusErr text:(errMsg ?: @"接口地址格式无效。")];
    return;
  }

  NSString *plainKey = [(_apiKeyField.stringValue ?: @"") stringByTrimmingCharactersInSet:ws];
  if (plainKey.length > 0u && !yw_mac_remote_asr_validate_api_key(plainKey, &errMsg))
  {
    [self applyStatusKind:YWMacRasrStatusErr text:(errMsg ?: @"API Key 格式无效。")];
    return;
  }

  NSString *effectiveKey = plainKey;
  if (effectiveKey.length == 0u && !_clearSavedKey && _hasSavedKey &&
      yw_mac_remote_asr_same_origin(_loadedCfg.endpointUrl, url))
  {
    effectiveKey = yw_mac_rasr_keychain_load_key(yw_mac_rasr_origin_key(_loadedCfg.endpointUrl));
  }

  _probing = YES;
  _probeSeq++;
  uint32_t seq = _probeSeq;
  _testBtn.enabled = NO;
  _testBtn.title = @"测试中…";
  [self applyStatusKind:YWMacRasrStatusInfo text:@"正在测试连接…"];

  __weak YWMacRemoteAsrPanelController *weakSelf = self;
  yw_mac_rasr_run_probe_async(url, effectiveKey, ^(BOOL ok, NSString *message) {
    YWMacRemoteAsrPanelController *strongSelf = weakSelf;
    if (strongSelf == nil || strongSelf->_probeSeq != seq)
    {
      return;
    }
    strongSelf->_probing = NO;
    strongSelf->_testBtn.enabled = YES;
    strongSelf->_testBtn.title = @"测试连接";
    [strongSelf applyStatusKind:(ok ? YWMacRasrStatusOk : YWMacRasrStatusErr)
                           text:(message ?: (ok ? @"已连通" : @"连接失败"))];
  });
}

- (void)onSave:(id)sender
{
  (void)sender;
  NSCharacterSet *ws = [NSCharacterSet whitespaceAndNewlineCharacterSet];
  BOOL enabled = (_enabledCheck.state == NSControlStateValueOn);
  BOOL fallback = (_fallbackCheck.state == NSControlStateValueOn);
  NSString *url = [(_urlField.stringValue ?: @"") stringByTrimmingCharactersInSet:ws];
  NSString *model = [(_modelField.stringValue ?: @"") stringByTrimmingCharactersInSet:ws];
  NSString *plainKey = [(_apiKeyField.stringValue ?: @"") stringByTrimmingCharactersInSet:ws];
  NSString *errMsg = nil;

  if ((enabled || url.length > 0u) && !yw_mac_remote_asr_validate_url(url, &errMsg))
  {
    [self applyStatusKind:YWMacRasrStatusErr text:(errMsg ?: @"接口地址格式无效。")];
    return;
  }
  if (plainKey.length > 0u && !yw_mac_remote_asr_validate_api_key(plainKey, &errMsg))
  {
    [self applyStatusKind:YWMacRasrStatusErr text:(errMsg ?: @"API Key 格式无效。")];
    return;
  }

  NSString *oldOrigin = yw_mac_rasr_origin_key(_loadedCfg.endpointUrl);
  NSString *newOrigin = yw_mac_rasr_origin_key(url);
  BOOL wroteNewKey = NO;
  NSString *prevNewOriginKey = nil;

  if (plainKey.length > 0u && newOrigin.length > 0u)
  {
    prevNewOriginKey = yw_mac_rasr_keychain_load_key(newOrigin);
    if (!yw_mac_rasr_keychain_save_key(newOrigin, plainKey))
    {
      [self applyStatusKind:YWMacRasrStatusErr text:@"保存 API Key 至系统钥匙串失败。"];
      return;
    }
    wroteNewKey = YES;
  }

  YWMacRemoteAsrConfig *nextCfg = [[YWMacRemoteAsrConfig alloc] init];
  nextCfg.enabled = enabled;
  nextCfg.endpointUrl = url;
  nextCfg.model = model;
  nextCfg.partialModel = _loadedCfg.partialModel ?: @"";
  nextCfg.timeoutMs = _loadedCfg.timeoutMs;
  nextCfg.fallbackLocal = fallback;

  if (!yw_mac_rasr_save_config(nextCfg, &errMsg))
  {
    /* 写盘失败回滚本次新写入的 Keychain 项，绝不提前删除旧 origin 凭据 */
    if (wroteNewKey && newOrigin.length > 0u)
    {
      if (prevNewOriginKey.length > 0u)
      {
        (void)yw_mac_rasr_keychain_save_key(newOrigin, prevNewOriginKey);
      }
      else
      {
        yw_mac_rasr_keychain_delete_key(newOrigin);
      }
    }
    [self applyStatusKind:YWMacRasrStatusErr text:(errMsg ?: @"保存远端语音配置失败。")];
    return;
  }

  /* 仅在配置原子写盘成功后，清理被替换的旧 origin 或显式清除的 Keychain 凭据 */
  if (plainKey.length > 0u)
  {
    if (oldOrigin.length > 0u && ![oldOrigin isEqualToString:newOrigin])
    {
      yw_mac_rasr_keychain_delete_key(oldOrigin);
    }
  }
  else if (_clearSavedKey)
  {
    if (oldOrigin.length > 0u)
    {
      yw_mac_rasr_keychain_delete_key(oldOrigin);
    }
    if (newOrigin.length > 0u && ![newOrigin isEqualToString:oldOrigin])
    {
      yw_mac_rasr_keychain_delete_key(newOrigin);
    }
  }
  else if (oldOrigin.length > 0u && ![oldOrigin isEqualToString:newOrigin])
  {
    /* 换 origin 绝不沿用旧服务器 API Key */
    yw_mac_rasr_keychain_delete_key(oldOrigin);
  }

  _loadedCfg = nextCfg;
  _apiKeyField.stringValue = @"";
  [self cancelPendingProbe];
  if (_onDidSave != nil)
  {
    _onDidSave();
  }
  if (_onRequestClose != nil)
  {
    _onRequestClose();
  }
}

- (void)onCancel:(id)sender
{
  (void)sender;
  [self cancelPendingProbe];
  if (_onRequestClose != nil)
  {
    _onRequestClose();
  }
}

@end
