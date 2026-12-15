/**
 ******************************************************************************
 * @file    yw_plat_secret.c
 * @brief   跨平台凭据本机加解密与系统钥匙串只读查询（Windows DPAPI、macOS Keychain、
 *          Linux libsecret）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.plat.secret"
#include "yw_plat_secret.h"
#include "yw_plat_rand.h"
#include "../service/yw_cfg.h"
#include <dm.h>
#include <dm/mem.h>

#include <string.h> /* memcpy / memset / strlen / strncmp */

#if defined(_WIN32)
#include <windows.h>
#include <wincrypt.h>
#elif defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#elif defined(__linux__) && defined(YW_HAVE_LIBSECRET)
#include <libsecret/secret.h>
#endif

#if defined(_WIN32)

#define YW__SECRET_PLAIN_MAX 4096u
#define YW__SECRET_BIN_MAX 16384u

int yw_plat_secret_protect(dm_in const char *pcPlain, dm_out char *pcEncOut, dm_in size_t uCap)
{
  size_t uPlainLen = 0u;
  DATA_BLOB stIn;
  DATA_BLOB stOut;
  DWORD dwB64Len = 0u;
  int iRc = DM_SUCCESS;

  if ((NULL == pcEncOut) || (0u == uCap))
  {
    return DM_INVALID;
  }
  pcEncOut[0] = '\0';
  if ((NULL == pcPlain) || ('\0' == pcPlain[0]))
  {
    return DM_SUCCESS;
  }
  uPlainLen = strlen(pcPlain);
  if (uPlainLen > YW__SECRET_PLAIN_MAX)
  {
    return DM_RANGE;
  }

  memset(&stIn, 0, sizeof(stIn));
  memset(&stOut, 0, sizeof(stOut));
  stIn.pbData = (BYTE *)(uintptr_t)pcPlain;
  stIn.cbData = (DWORD)uPlainLen;

  if (!CryptProtectData(&stIn, L"YiweiASR", NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &stOut))
  {
    return DM_IO;
  }

  if (!CryptBinaryToStringA(stOut.pbData, stOut.cbData, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF,
                            NULL, &dwB64Len) ||
      (0u == dwB64Len))
  {
    iRc = DM_IO;
  }
  else if ((YW_PLAT_SECRET_PREFIX_LEN + (size_t)dwB64Len) > uCap)
  {
    iRc = DM_RANGE;
  }
  else
  {
    memcpy(pcEncOut, YW_PLAT_SECRET_PREFIX, YW_PLAT_SECRET_PREFIX_LEN);
    if (!CryptBinaryToStringA(stOut.pbData, stOut.cbData, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF,
                              pcEncOut + YW_PLAT_SECRET_PREFIX_LEN, &dwB64Len))
    {
      pcEncOut[0] = '\0';
      iRc = DM_IO;
    }
  }

  if (NULL != stOut.pbData)
  {
    yw_plat_secure_zero(stOut.pbData, (size_t)stOut.cbData);
    (void)LocalFree(stOut.pbData);
  }
  return iRc;
}

int yw_plat_secret_unprotect(dm_in const char *pcEnc, dm_out char *pcPlainOut, dm_in size_t uCap)
{
  const char *pcB64 = NULL;
  DWORD dwBinLen = 0u;
  uint8 *pu8Bin = NULL;
  DATA_BLOB stIn;
  DATA_BLOB stOut;
  int iRc = DM_SUCCESS;

  if ((NULL == pcPlainOut) || (0u == uCap))
  {
    return DM_INVALID;
  }
  pcPlainOut[0] = '\0';
  if ((NULL == pcEnc) || ('\0' == pcEnc[0]))
  {
    return DM_SUCCESS;
  }
  if (0 != strncmp(pcEnc, YW_PLAT_SECRET_PREFIX, YW_PLAT_SECRET_PREFIX_LEN))
  {
    return DM_INVALID;
  }
  pcB64 = pcEnc + YW_PLAT_SECRET_PREFIX_LEN;
  if ('\0' == pcB64[0])
  {
    return DM_INVALID;
  }

  if (!CryptStringToBinaryA(pcB64, 0u, CRYPT_STRING_BASE64, NULL, &dwBinLen, NULL, NULL) ||
      (0u == dwBinLen) || ((size_t)dwBinLen > YW__SECRET_BIN_MAX))
  {
    return DM_INVALID;
  }
  pu8Bin = (uint8 *)dm_malloc_tag((size_t)dwBinLen, YW_MEM_TAG_PLAT);
  if (NULL == pu8Bin)
  {
    return DM_ALLOC;
  }
  if (!CryptStringToBinaryA(pcB64, 0u, CRYPT_STRING_BASE64, pu8Bin, &dwBinLen, NULL, NULL))
  {
    yw_plat_secure_zero(pu8Bin, (size_t)dwBinLen);
    dm_free_tag(pu8Bin);
    return DM_INVALID;
  }

  memset(&stIn, 0, sizeof(stIn));
  memset(&stOut, 0, sizeof(stOut));
  stIn.pbData = pu8Bin;
  stIn.cbData = dwBinLen;

  if (!CryptUnprotectData(&stIn, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &stOut))
  {
    iRc = DM_PERM;
  }
  else
  {
    size_t uPlainLen = (size_t)stOut.cbData;
    while ((uPlainLen > 0u) && (0u == stOut.pbData[uPlainLen - 1u]))
    {
      uPlainLen--;
    }
    if (uPlainLen >= uCap)
    {
      iRc = DM_RANGE;
    }
    else
    {
      if (uPlainLen > 0u)
      {
        memcpy(pcPlainOut, stOut.pbData, uPlainLen);
      }
      pcPlainOut[uPlainLen] = '\0';
      iRc = DM_SUCCESS;
    }
  }

  yw_plat_secure_zero(pu8Bin, (size_t)dwBinLen);
  dm_free_tag(pu8Bin);
  if (NULL != stOut.pbData)
  {
    yw_plat_secure_zero(stOut.pbData, (size_t)stOut.cbData);
    (void)LocalFree(stOut.pbData);
  }
  return iRc;
}
#else
int yw_plat_secret_protect(dm_in const char *pcPlain, dm_out char *pcEncOut, dm_in size_t uCap)
{
  if ((NULL == pcEncOut) || (0u == uCap))
  {
    return DM_INVALID;
  }
  pcEncOut[0] = '\0';
  if ((NULL == pcPlain) || ('\0' == pcPlain[0]))
  {
    return DM_SUCCESS;
  }
  return DM_UNSUPPORTED;
}

int yw_plat_secret_unprotect(dm_in const char *pcEnc, dm_out char *pcPlainOut, dm_in size_t uCap)
{
  if ((NULL == pcPlainOut) || (0u == uCap))
  {
    return DM_INVALID;
  }
  pcPlainOut[0] = '\0';
  if ((NULL == pcEnc) || ('\0' == pcEnc[0]))
  {
    return DM_SUCCESS;
  }
  return DM_UNSUPPORTED;
}
#endif

#if defined(__linux__) && defined(YW_HAVE_LIBSECRET)
#define YW__SECRET_KEYRING_SCHEMA_NAME "com.yiwei.inputmethod.remote_asr"

static int yw__secret_map_gerror(dm_in const GError *pstErr)
{
  if (NULL == pstErr)
  {
    return DM_IO;
  }
  if (SECRET_ERROR == pstErr->domain)
  {
    if (SECRET_ERROR_IS_LOCKED == pstErr->code)
    {
      return DM_PERM;
    }
    if (SECRET_ERROR_NO_SUCH_OBJECT == pstErr->code)
    {
      return DM_NOT_FOUND;
    }
    return DM_IO;
  }
  if (G_IO_ERROR == pstErr->domain)
  {
    if ((G_IO_ERROR_PERMISSION_DENIED == pstErr->code) || (G_IO_ERROR_CANCELLED == pstErr->code))
    {
      return DM_PERM;
    }
    return DM_UNSUPPORTED;
  }
  if (G_DBUS_ERROR == pstErr->domain)
  {
    if ((G_DBUS_ERROR_ACCESS_DENIED == pstErr->code) || (G_DBUS_ERROR_AUTH_FAILED == pstErr->code))
    {
      return DM_PERM;
    }
    return DM_UNSUPPORTED;
  }
  if (G_SPAWN_ERROR == pstErr->domain)
  {
    return DM_UNSUPPORTED;
  }
  return DM_IO;
}

static int yw__secret_copy_plain(dm_in const char *pcSrc, dm_in size_t uSrcLen,
                                 dm_out char *pcPlainOut, dm_in size_t uCap)
{
  size_t uPlainLen = uSrcLen;

  while ((uPlainLen > 0u) && ('\0' == pcSrc[uPlainLen - 1u]))
  {
    uPlainLen--;
  }
  if (uPlainLen >= uCap)
  {
    pcPlainOut[0] = '\0';
    return DM_RANGE;
  }
  if (uPlainLen > 0u)
  {
    memcpy(pcPlainOut, pcSrc, uPlainLen);
  }
  pcPlainOut[uPlainLen] = '\0';
  return DM_SUCCESS;
}

static int yw__secret_linux_read(dm_in const char *pcService, dm_in const char *pcAccount,
                                 dm_out char *pcPlainOut, dm_in size_t uCap)
{
  static const SecretSchema s_stKeyringSchema = {
      .name = YW__SECRET_KEYRING_SCHEMA_NAME,
      .flags = SECRET_SCHEMA_NONE,
      .attributes =
          {
              {"service", SECRET_SCHEMA_ATTRIBUTE_STRING},
              {"account", SECRET_SCHEMA_ATTRIBUTE_STRING},
              {NULL, SECRET_SCHEMA_ATTRIBUTE_STRING},
          },
  };
  GHashTable *pstAttrs = NULL;
  GError *pstErr = NULL;
  GList *pstItems = NULL;
  GList *pstNode = NULL;
  bool_t bSawLocked = DM_FALSE;
  bool_t bFoundUnlocked = DM_FALSE;
  int iRc = DM_NOT_FOUND;

  pstAttrs = g_hash_table_new(g_str_hash, g_str_equal);
  if (NULL == pstAttrs)
  {
    return DM_ALLOC;
  }
  (void)g_hash_table_insert(pstAttrs, (gpointer)(uintptr_t)"service",
                            (gpointer)(uintptr_t)pcService);
  (void)g_hash_table_insert(pstAttrs, (gpointer)(uintptr_t)"account",
                            (gpointer)(uintptr_t)pcAccount);

  /* 仅查已解锁条目，不传 SECRET_SEARCH_UNLOCK，禁止在守护进程触发交互解锁弹窗 */
  {
    /* NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) */
    SecretSearchFlags eFlags = (SecretSearchFlags)((unsigned int)SECRET_SEARCH_ALL |
                                                   (unsigned int)SECRET_SEARCH_LOAD_SECRETS);
    pstItems =
        secret_service_search_sync(NULL, &s_stKeyringSchema, pstAttrs, eFlags, NULL, &pstErr);
  }
  g_hash_table_unref(pstAttrs);
  if (NULL != pstErr)
  {
    iRc = yw__secret_map_gerror(pstErr);
    g_error_free(pstErr);
    if (NULL != pstItems)
    {
      g_list_free_full(pstItems, g_object_unref);
    }
    return iRc;
  }
  if (NULL == pstItems)
  {
    return DM_NOT_FOUND;
  }

  for (pstNode = pstItems; NULL != pstNode; pstNode = pstNode->next)
  {
    SecretItem *pstItem = (SecretItem *)pstNode->data;
    SecretValue *pstVal = NULL;

    if (NULL == pstItem)
    {
      continue;
    }
    if (FALSE != secret_item_get_locked(pstItem))
    {
      bSawLocked = DM_TRUE;
      continue;
    }
    bFoundUnlocked = DM_TRUE;
    pstVal = secret_item_get_secret(pstItem);
    if (NULL != pstVal)
    {
      gsize uValLen = 0u;
      const gchar *pcVal = secret_value_get(pstVal, &uValLen);

      if (NULL != pcVal)
      {
        iRc = yw__secret_copy_plain(pcVal, (size_t)uValLen, pcPlainOut, uCap);
      }
      else
      {
        iRc = DM_IO;
      }
      secret_value_unref(pstVal);
      break;
    }
  }
  g_list_free_full(pstItems, g_object_unref);

  if ((DM_FALSE == bFoundUnlocked) && (DM_TRUE == bSawLocked))
  {
    return DM_PERM;
  }
  if ((DM_TRUE == bFoundUnlocked) && (DM_NOT_FOUND == iRc))
  {
    gchar *pcPass = secret_password_lookup_sync(&s_stKeyringSchema, NULL, &pstErr, "service",
                                                pcService, "account", pcAccount, NULL);
    if (NULL != pstErr)
    {
      iRc = yw__secret_map_gerror(pstErr);
      g_error_free(pstErr);
      if (NULL != pcPass)
      {
        yw_plat_secure_zero(pcPass, strlen(pcPass));
        secret_password_free(pcPass);
      }
    }
    else if (NULL == pcPass)
    {
      iRc = DM_NOT_FOUND;
    }
    else
    {
      size_t uPassLen = strlen(pcPass);
      iRc = yw__secret_copy_plain(pcPass, uPassLen, pcPlainOut, uCap);
      yw_plat_secure_zero(pcPass, uPassLen);
      secret_password_free(pcPass);
    }
  }
  return iRc;
}
#endif

int yw_plat_secret_keychain_read(dm_in const char *pcService, dm_in const char *pcAccount,
                                 dm_out char *pcPlainOut, dm_in size_t uCap)
{
  if ((NULL == pcPlainOut) || (0u == uCap))
  {
    return DM_INVALID;
  }
  pcPlainOut[0] = '\0';
  if ((NULL == pcService) || ('\0' == pcService[0]) || (NULL == pcAccount) ||
      ('\0' == pcAccount[0]))
  {
    return DM_INVALID;
  }

#if defined(__APPLE__)
  {
    CFStringRef cfService =
        CFStringCreateWithCString(kCFAllocatorDefault, pcService, kCFStringEncodingUTF8);
    CFStringRef cfAccount =
        CFStringCreateWithCString(kCFAllocatorDefault, pcAccount, kCFStringEncodingUTF8);
    CFDictionaryRef cfQuery = NULL;
    CFTypeRef cfRes = NULL;
    OSStatus iSt = errSecSuccess;
    int iRc = DM_IO;

    if ((NULL == cfService) || (NULL == cfAccount))
    {
      if (NULL != cfAccount)
      {
        CFRelease(cfAccount);
      }
      if (NULL != cfService)
      {
        CFRelease(cfService);
      }
      return DM_ALLOC;
    }

    {
      const void *apvKeys[5] = {kSecClass, kSecAttrService, kSecAttrAccount, kSecReturnData,
                                kSecMatchLimit};
      const void *apvVals[5] = {kSecClassGenericPassword, cfService, cfAccount, kCFBooleanTrue,
                                kSecMatchLimitOne};
      cfQuery = CFDictionaryCreate(kCFAllocatorDefault, apvKeys, apvVals, 5,
                                   &kCFTypeDictionaryKeyCallBacks,
                                   &kCFTypeDictionaryValueCallBacks);
    }
    CFRelease(cfAccount);
    CFRelease(cfService);
    if (NULL == cfQuery)
    {
      return DM_ALLOC;
    }

    iSt = SecItemCopyMatching(cfQuery, &cfRes);
    CFRelease(cfQuery);

    if (errSecItemNotFound == iSt)
    {
      if (NULL != cfRes)
      {
        CFRelease(cfRes);
      }
      return DM_NOT_FOUND;
    }
    if ((errSecAuthFailed == iSt) || (errSecInteractionNotAllowed == iSt) ||
        (errSecUserCanceled == iSt))
    {
      if (NULL != cfRes)
      {
        CFRelease(cfRes);
      }
      return DM_PERM;
    }
    if ((errSecSuccess != iSt) || (NULL == cfRes))
    {
      if (NULL != cfRes)
      {
        CFRelease(cfRes);
      }
      return DM_IO;
    }
    if (CFGetTypeID(cfRes) == CFDataGetTypeID())
    {
      CFDataRef cfData = (CFDataRef)cfRes;
      CFIndex iLen = CFDataGetLength(cfData);
      const UInt8 *pu8Bytes = CFDataGetBytePtr(cfData);

      if (iLen >= 0)
      {
        size_t uPlainLen = (size_t)iLen;
        while ((uPlainLen > 0u) && (NULL != pu8Bytes) && (0u == pu8Bytes[uPlainLen - 1u]))
        {
          uPlainLen--;
        }
        if ((uPlainLen > 0u) && (NULL == pu8Bytes))
        {
          iRc = DM_IO;
        }
        else if (uPlainLen >= uCap)
        {
          iRc = DM_RANGE;
        }
        else
        {
          if (uPlainLen > 0u)
          {
            memcpy(pcPlainOut, pu8Bytes, uPlainLen);
          }
          pcPlainOut[uPlainLen] = '\0';
          iRc = DM_SUCCESS;
        }
      }
    }
    CFRelease(cfRes);
    return iRc;
  }
#elif defined(__linux__) && defined(YW_HAVE_LIBSECRET)
  return yw__secret_linux_read(pcService, pcAccount, pcPlainOut, uCap);
#else
  return DM_NOT_FOUND;
#endif
}
