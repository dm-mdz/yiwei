/**
 ******************************************************************************
 * @file    yw_shell_p1.c
 * @brief   三端极薄外壳共用 P1 协议 12B 热键校验/编解码与 TLV DTO 编解码实现（纯 C11）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_shell_p1.h"

#include <string.h> /* memcpy / memset / strcmp / strlen */

/* ==================== 12B 热键编解码与合法性校验 ==================== */

static int yw__sh_p1_is_single_mod(dm_in uint16 u16Key)
{
  return ((YW_SHELL_KEY_LALT == u16Key) || (YW_SHELL_KEY_RALT == u16Key) ||
          (YW_SHELL_KEY_LCTRL == u16Key) || (YW_SHELL_KEY_RCTRL == u16Key) ||
          (YW_SHELL_KEY_LMETA == u16Key) || (YW_SHELL_KEY_RMETA == u16Key) ||
          (YW_SHELL_KEY_FN == u16Key))
             ? 1
             : 0;
}

static int yw__sh_p1_is_combo_main_key(dm_in uint16 u16Key)
{
  if ((u16Key >= YW_SHELL_KEY_LSHIFT) && (u16Key <= YW_SHELL_KEY_FN))
  {
    return 0;
  }
  if ((u16Key >= YW_SHELL_KEY_F1) && (u16Key <= YW_SHELL_KEY_F24))
  {
    return 1;
  }
  if ((u16Key >= YW_SHELL_KEY_SPACE) && (u16Key <= 0x007Eu))
  {
    return 1;
  }
  if ((0x0008u == u16Key) || (0x0009u == u16Key) || (0x000Du == u16Key))
  {
    return 1;
  }
  return 0;
}

void yw_shell_hotkey_init_default(dm_out yw_shell_hotkey_st *pstHk)
{
  if (NULL == pstHk)
  {
    return;
  }
  memset(pstHk, 0, sizeof(*pstHk));
  pstHk->u8Kind = (uint8)YW_SHELL_HK_SINGLE_MOD;
  pstHk->u8AllowDoubleTap = 1u;
  pstHk->u16HoldMinMs = YW_SHELL_HK_HOLD_DEFAULT;
  pstHk->u16DoubleTapMs = YW_SHELL_HK_DTAP_DEFAULT;
  pstHk->u16Keycode = YW_SHELL_KEY_RALT;
  pstHk->u32ModMask = 0u;
  return;
}

int yw_shell_hotkey_validate(dm_in const yw_shell_hotkey_st *pstHk)
{
  if (NULL == pstHk)
  {
    return YW_ERR_HOTKEY_INVALID;
  }
  if ((pstHk->u8AllowDoubleTap > 1u) || (pstHk->u16HoldMinMs < YW_SHELL_HK_HOLD_MIN_LOW) ||
      (pstHk->u16HoldMinMs > YW_SHELL_HK_HOLD_MIN_HIGH) ||
      (pstHk->u16DoubleTapMs < YW_SHELL_HK_DTAP_MIN_LOW) ||
      (pstHk->u16DoubleTapMs > YW_SHELL_HK_DTAP_MIN_HIGH))
  {
    return YW_ERR_HOTKEY_INVALID;
  }
  switch (pstHk->u8Kind)
  {
  case YW_SHELL_HK_SINGLE_MOD:
    if ((0u != pstHk->u32ModMask) || (0 == yw__sh_p1_is_single_mod(pstHk->u16Keycode)))
    {
      return YW_ERR_HOTKEY_INVALID;
    }
    return YW_ERR_OK;
  case YW_SHELL_HK_FKEY:
    if ((0u != pstHk->u32ModMask) || (pstHk->u16Keycode < YW_SHELL_KEY_F1) ||
        (pstHk->u16Keycode > YW_SHELL_KEY_F24))
    {
      return YW_ERR_HOTKEY_INVALID;
    }
    return YW_ERR_OK;
  case YW_SHELL_HK_COMBO:
    if ((0u == pstHk->u32ModMask) || (0u != (pstHk->u32ModMask & ~YW_SHELL_MOD_ALL_MASK)) ||
        (0 == yw__sh_p1_is_combo_main_key(pstHk->u16Keycode)))
    {
      return YW_ERR_HOTKEY_INVALID;
    }
    return YW_ERR_OK;
  default:
    return YW_ERR_HOTKEY_INVALID;
  }
}

int yw_shell_hotkey_encode(dm_in const yw_shell_hotkey_st *pstHk, dm_out uint8 au8Out[12])
{
  int iRc = YW_ERR_OK;

  if ((NULL == pstHk) || (NULL == au8Out))
  {
    return YW_ERR_HOTKEY_INVALID;
  }
  iRc = yw_shell_hotkey_validate(pstHk);
  if (YW_ERR_OK != iRc)
  {
    return iRc;
  }
  au8Out[0] = pstHk->u8Kind;
  au8Out[1] = pstHk->u8AllowDoubleTap;
  au8Out[2] = (uint8)(pstHk->u16HoldMinMs >> 8u);
  au8Out[3] = (uint8)(pstHk->u16HoldMinMs & 0xFFu);
  au8Out[4] = (uint8)(pstHk->u16DoubleTapMs >> 8u);
  au8Out[5] = (uint8)(pstHk->u16DoubleTapMs & 0xFFu);
  au8Out[6] = (uint8)(pstHk->u16Keycode >> 8u);
  au8Out[7] = (uint8)(pstHk->u16Keycode & 0xFFu);
  au8Out[8] = (uint8)(pstHk->u32ModMask >> 24u);
  au8Out[9] = (uint8)((pstHk->u32ModMask >> 16u) & 0xFFu);
  au8Out[10] = (uint8)((pstHk->u32ModMask >> 8u) & 0xFFu);
  au8Out[11] = (uint8)(pstHk->u32ModMask & 0xFFu);
  return YW_ERR_OK;
}

int yw_shell_hotkey_decode(dm_in const uint8 au8In[12], dm_out yw_shell_hotkey_st *pstOut)
{
  yw_shell_hotkey_st stTmp;
  int iRc = YW_ERR_OK;

  if ((NULL == au8In) || (NULL == pstOut))
  {
    return YW_ERR_HOTKEY_INVALID;
  }
  memset(&stTmp, 0, sizeof(stTmp));
  stTmp.u8Kind = au8In[0];
  stTmp.u8AllowDoubleTap = au8In[1];
  stTmp.u16HoldMinMs = (uint16)(((uint32)au8In[2] << 8u) | (uint32)au8In[3]);
  stTmp.u16DoubleTapMs = (uint16)(((uint32)au8In[4] << 8u) | (uint32)au8In[5]);
  stTmp.u16Keycode = (uint16)(((uint32)au8In[6] << 8u) | (uint32)au8In[7]);
  stTmp.u32ModMask = ((uint32)au8In[8] << 24u) | ((uint32)au8In[9] << 16u) |
                     ((uint32)au8In[10] << 8u) | (uint32)au8In[11];
  iRc = yw_shell_hotkey_validate(&stTmp);
  if (YW_ERR_OK != iRc)
  {
    return iRc;
  }
  *pstOut = stTmp;
  return YW_ERR_OK;
}

static size_t yw__sh_p1_append_utf8(dm_io char *pcDst, dm_in size_t uCap, dm_in size_t uPos,
                                    dm_in const char *pcSrc)
{
  size_t uLen = 0u;
  size_t uAvail = 0u;

  if ((NULL == pcDst) || (0u == uCap) || (uPos >= (uCap - 1u)) || (NULL == pcSrc))
  {
    return uPos;
  }
  uLen = strlen(pcSrc);
  uAvail = (uCap - 1u) - uPos;
  if (uLen > uAvail)
  {
    uLen = uAvail;
  }
  if (uLen > 0u)
  {
    memcpy(pcDst + uPos, pcSrc, uLen);
    uPos += uLen;
  }
  pcDst[uPos] = '\0';
  return uPos;
}

static size_t yw__sh_p1_append_fkey(dm_io char *pcDst, dm_in size_t uCap, dm_in size_t uPos,
                                    dm_in uint16 u16Keycode)
{
  char acBuf[8];
  unsigned int uNum = (unsigned int)(u16Keycode - YW_SHELL_KEY_F1 + 1u);

  acBuf[0] = 'F';
  if (uNum >= 10u)
  {
    acBuf[1] = (char)('0' + (uNum / 10u));
    acBuf[2] = (char)('0' + (uNum % 10u));
    acBuf[3] = '\0';
  }
  else
  {
    acBuf[1] = (char)('0' + uNum);
    acBuf[2] = '\0';
  }
  return yw__sh_p1_append_utf8(pcDst, uCap, uPos, acBuf);
}

static size_t yw__sh_p1_copy_utf8_safe(dm_in const char *pcSrc, dm_out char *pcOut,
                                       dm_in size_t uCap)
{
  size_t uLen = 0u;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return 0u;
  }
  pcOut[0] = '\0';
  if ((NULL == pcSrc) || ('\0' == pcSrc[0]))
  {
    return 0u;
  }
  uLen = strlen(pcSrc);
  if (uLen >= uCap)
  {
    uLen = uCap - 1u;
    while ((uLen > 0u) && (0x80u == (((uint8)pcSrc[uLen]) & 0xC0u)))
    {
      uLen--;
    }
  }
  if (uLen > 0u)
  {
    memcpy(pcOut, pcSrc, uLen);
  }
  pcOut[uLen] = '\0';
  return uLen;
}

size_t yw_shell_hotkey_format_utf8(dm_in const yw_shell_hotkey_st *pstHk, dm_in uint8 u8ClientOs,
                                   dm_out char *pcOut, dm_in size_t uCap)
{
  char acTmp[64];
  size_t uPos = 0u;
  int bMac = ((uint8)YW_CLIENT_OS_MACOS == u8ClientOs) ? 1 : 0;
  int bWin = ((uint8)YW_CLIENT_OS_WINDOWS == u8ClientOs) ? 1 : 0;
  const char *pcFallback = (0 != bMac) ? "右 Option" : "右 Alt";

  if ((NULL == pcOut) || (0u == uCap))
  {
    return 0u;
  }
  pcOut[0] = '\0';
  acTmp[0] = '\0';

  if (NULL == pstHk)
  {
    return yw__sh_p1_copy_utf8_safe(pcFallback, pcOut, uCap);
  }

  if ((YW_SHELL_HK_SINGLE_MOD == pstHk->u8Kind) && (0u == pstHk->u32ModMask))
  {
    const char *pcSingle = NULL;
    switch (pstHk->u16Keycode)
    {
    case YW_SHELL_KEY_RALT:
      pcSingle = (0 != bMac) ? "右 Option" : "右 Alt";
      break;
    case YW_SHELL_KEY_LALT:
      pcSingle = (0 != bMac) ? "左 Option" : "左 Alt";
      break;
    case YW_SHELL_KEY_RCTRL:
      pcSingle = "右 Ctrl";
      break;
    case YW_SHELL_KEY_LCTRL:
      pcSingle = "左 Ctrl";
      break;
    case YW_SHELL_KEY_LMETA:
      pcSingle = (0 != bMac) ? "左 Cmd" : ((0 != bWin) ? "左 Win" : "左 Super");
      break;
    case YW_SHELL_KEY_RMETA:
      pcSingle = (0 != bMac) ? "右 Cmd" : ((0 != bWin) ? "右 Win" : "右 Super");
      break;
    case YW_SHELL_KEY_FN:
      pcSingle = "Fn";
      break;
    default:
      pcSingle = NULL;
      break;
    }
    if (NULL != pcSingle)
    {
      return yw__sh_p1_copy_utf8_safe(pcSingle, pcOut, uCap);
    }
  }
  else if ((YW_SHELL_HK_FKEY == pstHk->u8Kind) && (0u == pstHk->u32ModMask) &&
           (pstHk->u16Keycode >= YW_SHELL_KEY_F1) && (pstHk->u16Keycode <= YW_SHELL_KEY_F24))
  {
    (void)yw__sh_p1_append_fkey(acTmp, sizeof(acTmp), 0u, pstHk->u16Keycode);
    return yw__sh_p1_copy_utf8_safe(acTmp, pcOut, uCap);
  }
  else if ((YW_SHELL_HK_COMBO == pstHk->u8Kind) && (0u != pstHk->u32ModMask) &&
           (0u == (pstHk->u32ModMask & ~YW_SHELL_MOD_ALL_MASK)) &&
           (0 != yw__sh_p1_is_combo_main_key(pstHk->u16Keycode)))
  {
    if (0u != (pstHk->u32ModMask & YW_SHELL_MOD_CTRL))
    {
      uPos = yw__sh_p1_append_utf8(acTmp, sizeof(acTmp), uPos, "Ctrl+");
    }
    if (0u != (pstHk->u32ModMask & YW_SHELL_MOD_META))
    {
      const char *pcMeta = (0 != bMac) ? "Cmd+" : ((0 != bWin) ? "Win+" : "Super+");
      uPos = yw__sh_p1_append_utf8(acTmp, sizeof(acTmp), uPos, pcMeta);
    }
    if (0u != (pstHk->u32ModMask & YW_SHELL_MOD_ALT))
    {
      uPos = yw__sh_p1_append_utf8(acTmp, sizeof(acTmp), uPos, (0 != bMac) ? "Option+" : "Alt+");
    }
    if (0u != (pstHk->u32ModMask & YW_SHELL_MOD_SHIFT))
    {
      uPos = yw__sh_p1_append_utf8(acTmp, sizeof(acTmp), uPos, "Shift+");
    }

    if ((pstHk->u16Keycode >= YW_SHELL_KEY_F1) && (pstHk->u16Keycode <= YW_SHELL_KEY_F24))
    {
      uPos = yw__sh_p1_append_fkey(acTmp, sizeof(acTmp), uPos, pstHk->u16Keycode);
    }
    else if (YW_SHELL_KEY_SPACE == pstHk->u16Keycode)
    {
      uPos = yw__sh_p1_append_utf8(acTmp, sizeof(acTmp), uPos, "Space");
    }
    else if (0x0008u == pstHk->u16Keycode)
    {
      uPos = yw__sh_p1_append_utf8(acTmp, sizeof(acTmp), uPos, "Backspace");
    }
    else if (0x0009u == pstHk->u16Keycode)
    {
      uPos = yw__sh_p1_append_utf8(acTmp, sizeof(acTmp), uPos, "Tab");
    }
    else if (0x000Du == pstHk->u16Keycode)
    {
      uPos = yw__sh_p1_append_utf8(acTmp, sizeof(acTmp), uPos, "Enter");
    }
    else
    {
      char acKey[2];
      uint16 u16Ch = pstHk->u16Keycode;
      if ((u16Ch >= (uint16)'a') && (u16Ch <= (uint16)'z'))
      {
        u16Ch = (uint16)(u16Ch - (uint16)('a' - 'A'));
      }
      acKey[0] = (char)u16Ch;
      acKey[1] = '\0';
      uPos = yw__sh_p1_append_utf8(acTmp, sizeof(acTmp), uPos, acKey);
    }
    (void)uPos;
    return yw__sh_p1_copy_utf8_safe(acTmp, pcOut, uCap);
  }

  return yw__sh_p1_copy_utf8_safe(pcFallback, pcOut, uCap);
}

/* ==================== UTF-8 安全拷贝与请求 TLV 编码 ==================== */

static void yw_shell_p1_copy_tlv_utf8(dm_in const dm_tlv_item_st *pstItem, dm_out char *pcOut,
                                      dm_in size_t uCap)
{
  size_t uCopy = 0u;

  if ((NULL == pcOut) || (0u == uCap))
  {
    return;
  }
  pcOut[0] = '\0';
  if ((NULL == pstItem) || (0u == pstItem->u32Len) || (NULL == pstItem->pu8Val))
  {
    return;
  }
  uCopy = (size_t)pstItem->u32Len;
  if (uCopy >= uCap)
  {
    uCopy = uCap - 1u;
    while ((uCopy > 0u) && (0x80u == (pstItem->pu8Val[uCopy] & 0xC0u)))
    {
      uCopy--;
    }
  }
  if (uCopy > 0u)
  {
    memcpy(pcOut, pstItem->pu8Val, uCopy);
  }
  pcOut[uCopy] = '\0';
  return;
}

size_t yw_shell_p1_enc_tlv_u8(dm_out uint8 *pu8Buf, dm_in size_t uCap, dm_in uint16 u16Tag,
                              dm_in uint8 u8Val)
{
  dm_tlv_wr_st stWr;
  dm_tlv_wr_init(&stWr, pu8Buf, uCap);
  (void)dm_tlv_put_u8(&stWr, u16Tag, u8Val);
  return dm_tlv_wr_len(&stWr);
}

size_t yw_shell_p1_enc_tlv_u16(dm_out uint8 *pu8Buf, dm_in size_t uCap, dm_in uint16 u16Tag,
                               dm_in uint16 u16Val)
{
  dm_tlv_wr_st stWr;
  dm_tlv_wr_init(&stWr, pu8Buf, uCap);
  (void)dm_tlv_put_u16(&stWr, u16Tag, u16Val);
  return dm_tlv_wr_len(&stWr);
}

size_t yw_shell_p1_enc_tlv_str(dm_out uint8 *pu8Buf, dm_in size_t uCap, dm_in uint16 u16Tag,
                               dm_in const char *pcStr)
{
  dm_tlv_wr_st stWr;
  dm_tlv_wr_init(&stWr, pu8Buf, uCap);
  (void)dm_tlv_put_str(&stWr, u16Tag, (NULL != pcStr) ? pcStr : "");
  return dm_tlv_wr_len(&stWr);
}

size_t yw_shell_p1_enc_tlv_bytes(dm_out uint8 *pu8Buf, dm_in size_t uCap, dm_in uint16 u16Tag,
                                 dm_in const uint8 *pu8Val, dm_in size_t uLen)
{
  dm_tlv_wr_st stWr;
  dm_tlv_wr_init(&stWr, pu8Buf, uCap);
  (void)dm_tlv_put_bytes(&stWr, u16Tag, pu8Val, (uint32)uLen);
  return dm_tlv_wr_len(&stWr);
}

size_t yw_shell_p1_enc_sync_snapshot(dm_out uint8 *pu8Buf, dm_in size_t uCap,
                                     dm_in uint8 u8ClientOs, dm_in uint8 u8ClientRole,
                                     dm_in uint64 u64SessionID)
{
  dm_tlv_wr_st stWr;
  dm_tlv_wr_init(&stWr, pu8Buf, uCap);
  (void)dm_tlv_put_u8(&stWr, YW_T_CLIENT_OS, u8ClientOs);
  (void)dm_tlv_put_u8(&stWr, YW_T_CLIENT_ROLE, u8ClientRole);
  (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, u64SessionID);
  return dm_tlv_wr_len(&stWr);
}

size_t yw_shell_p1_enc_key_event(dm_out uint8 *pu8Buf, dm_in size_t uCap, dm_in uint64 u64SessionID,
                                 dm_in uint32 u32Keycode, dm_in uint32 u32Mods, dm_in uint8 u8IsUp,
                                 dm_in uint8 u8SecureField)
{
  dm_tlv_wr_st stWr;
  dm_tlv_wr_init(&stWr, pu8Buf, uCap);
  (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, u64SessionID);
  (void)dm_tlv_put_u32(&stWr, YW_T_KEYCODE, u32Keycode);
  (void)dm_tlv_put_u32(&stWr, YW_T_MODS, u32Mods);
  (void)dm_tlv_put_u8(&stWr, YW_T_IS_UP, u8IsUp);
  (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, u8SecureField);
  return dm_tlv_wr_len(&stWr);
}

size_t yw_shell_p1_enc_mod_event(dm_out uint8 *pu8Buf, dm_in size_t uCap, dm_in uint64 u64SessionID,
                                 dm_in uint8 u8ModKey, dm_in uint8 u8ModAction,
                                 dm_in uint64 u64MonoMs)
{
  dm_tlv_wr_st stWr;
  dm_tlv_wr_init(&stWr, pu8Buf, uCap);
  (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, u64SessionID);
  (void)dm_tlv_put_u8(&stWr, YW_T_MOD_KEY, u8ModKey);
  (void)dm_tlv_put_u8(&stWr, YW_T_MOD_ACTION, u8ModAction);
  (void)dm_tlv_put_u64(&stWr, YW_T_MONO_MS, u64MonoMs);
  return dm_tlv_wr_len(&stWr);
}

size_t yw_shell_p1_enc_select_cand(dm_out uint8 *pu8Buf, dm_in size_t uCap,
                                   dm_in uint64 u64SessionID, dm_in uint8 u8CandIdx,
                                   dm_in uint32 u32PageGen)
{
  dm_tlv_wr_st stWr;
  dm_tlv_wr_init(&stWr, pu8Buf, uCap);
  (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, u64SessionID);
  (void)dm_tlv_put_u8(&stWr, YW_T_CAND_IDX, u8CandIdx);
  (void)dm_tlv_put_u32(&stWr, YW_T_PAGE_GEN, u32PageGen);
  return dm_tlv_wr_len(&stWr);
}

size_t yw_shell_p1_enc_focus_changed(dm_out uint8 *pu8Buf, dm_in size_t uCap,
                                     dm_in uint64 u64SessionID, dm_in uint8 u8FocusGain,
                                     dm_in uint8 u8SecureField)
{
  dm_tlv_wr_st stWr;
  dm_tlv_wr_init(&stWr, pu8Buf, uCap);
  (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, u64SessionID);
  (void)dm_tlv_put_u8(&stWr, YW_T_FOCUS_GAIN, u8FocusGain);
  (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, u8SecureField);
  return dm_tlv_wr_len(&stWr);
}

size_t yw_shell_p1_enc_set_lang(dm_out uint8 *pu8Buf, dm_in size_t uCap, dm_in uint64 u64SessionID,
                                dm_in uint8 u8Lang, dm_in uint8 u8ShowCapsule)
{
  dm_tlv_wr_st stWr;
  dm_tlv_wr_init(&stWr, pu8Buf, uCap);
  (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, u64SessionID);
  (void)dm_tlv_put_u8(&stWr, YW_T_LANG, u8Lang);
  (void)dm_tlv_put_u8(&stWr, YW_T_SHOW_CAPSULE, u8ShowCapsule);
  return dm_tlv_wr_len(&stWr);
}

size_t yw_shell_p1_enc_voice_start_ctx(dm_out uint8 *pu8Buf, dm_in size_t uCap,
                                       dm_in uint64 u64SessionID, dm_in uint8 u8TriggerMode,
                                       dm_in uint8 u8SecureField, dm_in const char *const *ppcTerms,
                                       dm_in size_t uTermCnt)
{
  dm_tlv_wr_st stWr;
  size_t uI = 0u;
  size_t uAdded = 0u;

  dm_tlv_wr_init(&stWr, pu8Buf, uCap);
  (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, u64SessionID);
  (void)dm_tlv_put_u8(&stWr, YW_T_TRIGGER_MODE, u8TriggerMode);
  (void)dm_tlv_put_u8(&stWr, YW_T_SECURE_FIELD, u8SecureField);
  if ((NULL != ppcTerms) && (uTermCnt > 0u))
  {
    for (uI = 0u; (uI < uTermCnt) && (uAdded < 8u); uI++)
    {
      const char *pcTerm = ppcTerms[uI];
      if ((NULL != pcTerm) && ('\0' != pcTerm[0]))
      {
        size_t uTLen = strlen(pcTerm);
        if ((uTLen >= 2u) && (uTLen <= 32u))
        {
          (void)dm_tlv_put_bytes(&stWr, YW_T_WORD_UTF8, pcTerm, (uint32)uTLen);
          uAdded++;
        }
      }
    }
  }
  return dm_tlv_wr_len(&stWr);
}

size_t yw_shell_p1_enc_voice_utter(dm_out uint8 *pu8Buf, dm_in size_t uCap,
                                   dm_in uint64 u64SessionID, dm_in uint64 u64UtterID)
{
  dm_tlv_wr_st stWr;
  dm_tlv_wr_init(&stWr, pu8Buf, uCap);
  (void)dm_tlv_put_u64(&stWr, YW_T_SESSION_ID, u64SessionID);
  (void)dm_tlv_put_u64(&stWr, YW_T_UTTER_ID, u64UtterID);
  return dm_tlv_wr_len(&stWr);
}

size_t yw_shell_p1_enc_model_id(dm_out uint8 *pu8Buf, dm_in size_t uCap,
                                dm_in const char *pcModelID, dm_in int bWithMirror,
                                dm_in uint8 u8MirrorIdx)
{
  dm_tlv_wr_st stWr;
  dm_tlv_wr_init(&stWr, pu8Buf, uCap);
  (void)dm_tlv_put_str(&stWr, YW_T_MODEL_ID, pcModelID);
  if (0 != bWithMirror)
  {
    (void)dm_tlv_put_u8(&stWr, YW_T_MIRROR_IDX, u8MirrorIdx);
  }
  return dm_tlv_wr_len(&stWr);
}

size_t yw_shell_p1_enc_word(dm_out uint8 *pu8Buf, dm_in size_t uCap, dm_in const char *pcWord)
{
  return yw_shell_p1_enc_tlv_str(pu8Buf, uCap, YW_T_WORD_UTF8, pcWord);
}

/* ==================== 单字段 TLV 查找 ==================== */

int yw_shell_p1_find_u8(dm_in const uint8 *pu8Buf, dm_in size_t uLen, dm_in uint16 u16Tag,
                        dm_out uint8 *pu8Out)
{
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  int iFound = 0;
  int iNext = 0;

  if ((NULL == pu8Out) || ((NULL == pu8Buf) && (uLen > 0u)))
  {
    return -1;
  }
  dm_tlv_rd_init(&stRd, pu8Buf, uLen);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    if ((u16Tag == stItem.u16Tag) && (1 == dm_tlv_as_u8(&stItem, pu8Out)))
    {
      iFound = 1;
    }
  }
  return (iNext < 0) ? -1 : iFound;
}

int yw_shell_p1_find_u64(dm_in const uint8 *pu8Buf, dm_in size_t uLen, dm_in uint16 u16Tag,
                         dm_out uint64 *pu64Out)
{
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  int iFound = 0;
  int iNext = 0;

  if ((NULL == pu64Out) || ((NULL == pu8Buf) && (uLen > 0u)))
  {
    return -1;
  }
  dm_tlv_rd_init(&stRd, pu8Buf, uLen);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    if ((u16Tag == stItem.u16Tag) && (1 == dm_tlv_as_u64(&stItem, pu64Out)))
    {
      iFound = 1;
    }
  }
  return (iNext < 0) ? -1 : iFound;
}

int yw_shell_p1_find_utf8(dm_in const uint8 *pu8Buf, dm_in size_t uLen, dm_in uint16 u16Tag,
                          dm_out char *pcOut, dm_in size_t uCap)
{
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  int iFound = 0;
  int iNext = 0;

  if ((NULL == pcOut) || (0u == uCap) || ((NULL == pu8Buf) && (uLen > 0u)))
  {
    return -1;
  }
  pcOut[0] = '\0';
  dm_tlv_rd_init(&stRd, pu8Buf, uLen);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    if (u16Tag == stItem.u16Tag)
    {
      yw_shell_p1_copy_tlv_utf8(&stItem, pcOut, uCap);
      iFound = 1;
    }
  }
  return (iNext < 0) ? -1 : iFound;
}

/* ==================== 响应/广播统一 TLV 解码 ==================== */

int yw_shell_p1_decode_cand_page(dm_in const uint8 *pu8Buf, dm_in size_t uLen,
                                 dm_out yw_shell_p1_cand_page_st *pstOut)
{
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  int iNext = 0;
  uint8 u8KindCnt = 0u;

  if ((NULL == pstOut) || ((NULL == pu8Buf) && (uLen > 0u)))
  {
    return -1;
  }
  memset(pstOut, 0, sizeof(*pstOut));
  dm_tlv_rd_init(&stRd, pu8Buf, uLen);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    switch (stItem.u16Tag)
    {
    case YW_T_HANDLED:
      if (1 != dm_tlv_as_u8(&stItem, &pstOut->u8Handled))
      {
        return -1;
      }
      break;
    case YW_T_CAND_CLEAR:
      if (1 != dm_tlv_as_u8(&stItem, &pstOut->u8ClearCand))
      {
        return -1;
      }
      break;
    case YW_T_PAGE_GEN:
      if (1 != dm_tlv_as_u32(&stItem, &pstOut->u32PageGen))
      {
        return -1;
      }
      break;
    case YW_T_FOCUS_IDX:
      if (1 != dm_tlv_as_u8(&stItem, &pstOut->u8FocusIdx))
      {
        return -1;
      }
      break;
    case YW_T_COMMIT_TEXT:
      if (1 != dm_tlv_as_cstr(&stItem, pstOut->acCommit, sizeof(pstOut->acCommit)))
      {
        return -1;
      }
      break;
    case YW_T_PREEDIT:
      if (1 != dm_tlv_as_cstr(&stItem, pstOut->acPreedit, sizeof(pstOut->acPreedit)))
      {
        return -1;
      }
      break;
    case YW_T_CAND_TEXT:
      if (pstOut->u8Count < YW_IPC_CAND_MAX)
      {
        if (1 !=
            dm_tlv_as_cstr(&stItem, pstOut->aacCand[pstOut->u8Count], sizeof(pstOut->aacCand[0])))
        {
          return -1;
        }
        pstOut->u8Count++;
      }
      break;
    case YW_T_CAND_KIND:
      if (u8KindCnt < YW_IPC_CAND_MAX)
      {
        if (1 != dm_tlv_as_u8(&stItem, &pstOut->au8Kind[u8KindCnt]))
        {
          return -1;
        }
        u8KindCnt++;
      }
      break;
    case YW_T_LANG:
      if (1 != dm_tlv_as_u8(&stItem, &pstOut->u8Lang))
      {
        return -1;
      }
      break;
    default:
      break;
    }
  }
  return (iNext < 0) ? -1 : 0;
}

int yw_shell_p1_decode_mod_resp(dm_in const uint8 *pu8Buf, dm_in size_t uLen,
                                dm_out yw_shell_p1_mod_resp_st *pstOut)
{
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  int iNext = 0;

  if ((NULL == pstOut) || ((NULL == pu8Buf) && (uLen > 0u)))
  {
    return -1;
  }
  memset(pstOut, 0, sizeof(*pstOut));
  dm_tlv_rd_init(&stRd, pu8Buf, uLen);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    switch (stItem.u16Tag)
    {
    case YW_T_LANG:
      if (1 != dm_tlv_as_u8(&stItem, &pstOut->u8Lang))
      {
        return -1;
      }
      break;
    case YW_T_SHOW_CAPSULE:
      if (1 != dm_tlv_as_u8(&stItem, &pstOut->u8ShowCapsule))
      {
        return -1;
      }
      break;
    case YW_T_CAND_CLEAR:
      if (1 != dm_tlv_as_u8(&stItem, &pstOut->u8CandClear))
      {
        return -1;
      }
      break;
    case YW_T_STATE_SEQ:
      if (1 != dm_tlv_as_u64(&stItem, &pstOut->u64StateSeq))
      {
        return -1;
      }
      break;
    case YW_T_COMMIT_TEXT:
      yw_shell_p1_copy_tlv_utf8(&stItem, pstOut->acCommit, sizeof(pstOut->acCommit));
      break;
    default:
      break;
    }
  }
  return (iNext < 0) ? -1 : 0;
}

int yw_shell_p1_decode_lang_ev(dm_in const uint8 *pu8Buf, dm_in size_t uLen,
                               dm_out yw_shell_p1_lang_ev_st *pstOut)
{
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  int iNext = 0;

  if ((NULL == pstOut) || ((NULL == pu8Buf) && (uLen > 0u)))
  {
    return -1;
  }
  memset(pstOut, 0, sizeof(*pstOut));
  pstOut->u8Lang = 1u;
  dm_tlv_rd_init(&stRd, pu8Buf, uLen);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    switch (stItem.u16Tag)
    {
    case YW_T_LANG:
      (void)dm_tlv_as_u8(&stItem, &pstOut->u8Lang);
      break;
    case YW_T_SHOW_CAPSULE:
      (void)dm_tlv_as_u8(&stItem, &pstOut->u8ShowCapsule);
      break;
    case YW_T_STATE_SEQ:
      (void)dm_tlv_as_u64(&stItem, &pstOut->u64StateSeq);
      break;
    case YW_T_SESSION_ID:
      (void)dm_tlv_as_u64(&stItem, &pstOut->u64SessionID);
      break;
    default:
      break;
    }
  }
  return (iNext < 0) ? -1 : 0;
}

int yw_shell_p1_decode_voice_ev(dm_in const uint8 *pu8Buf, dm_in size_t uLen,
                                dm_out yw_shell_p1_voice_ev_st *pstOut)
{
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  int iNext = 0;

  if ((NULL == pstOut) || ((NULL == pu8Buf) && (uLen > 0u)))
  {
    return -1;
  }
  memset(pstOut, 0, sizeof(*pstOut));
  dm_tlv_rd_init(&stRd, pu8Buf, uLen);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    switch (stItem.u16Tag)
    {
    case YW_T_UTTER_ID:
      if (1 != dm_tlv_as_u64(&stItem, &pstOut->u64UtterID))
      {
        return -1;
      }
      break;
    case YW_T_STATE_SEQ:
    {
      uint64 u64Seq = 0u;
      if (1 != dm_tlv_as_u64(&stItem, &u64Seq))
      {
        return -1;
      }
      pstOut->u32SegSeq = (uint32)u64Seq;
      break;
    }
    case YW_T_SESSION_ID:
      if (1 != dm_tlv_as_u64(&stItem, &pstOut->u64FocusedSessionID))
      {
        return -1;
      }
      break;
    case YW_T_VOICE_STATE:
      if (1 != dm_tlv_as_u8(&stItem, &pstOut->u8State))
      {
        return -1;
      }
      break;
    case YW_T_AUDIO_LEVEL:
      if (1 != dm_tlv_as_u8(&stItem, &pstOut->u8AudioLevel))
      {
        return -1;
      }
      break;
    case YW_T_WARN_CODE:
      if (1 != dm_tlv_as_i32(&stItem, &pstOut->i32WarnCode))
      {
        return -1;
      }
      break;
    case YW_T_RAW_TEXT:
      yw_shell_p1_copy_tlv_utf8(&stItem, pstOut->acRawText, sizeof(pstOut->acRawText));
      break;
    case YW_T_FINAL_TEXT:
      yw_shell_p1_copy_tlv_utf8(&stItem, pstOut->acFinalText, sizeof(pstOut->acFinalText));
      break;
    default:
      break;
    }
  }
  return (iNext < 0) ? -1 : 0;
}

int yw_shell_p1_decode_model_ev(dm_in const uint8 *pu8Buf, dm_in size_t uLen,
                                dm_out yw_shell_p1_model_item_st *pstOut)
{
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  int iNext = 0;

  if ((NULL == pstOut) || ((NULL == pu8Buf) && (uLen > 0u)))
  {
    return -1;
  }
  memset(pstOut, 0, sizeof(*pstOut));
  dm_tlv_rd_init(&stRd, pu8Buf, uLen);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    switch (stItem.u16Tag)
    {
    case YW_T_MODEL_ID:
      yw_shell_p1_copy_tlv_utf8(&stItem, pstOut->acModelID, sizeof(pstOut->acModelID));
      break;
    case YW_T_MODEL_STATE:
      (void)dm_tlv_as_u8(&stItem, &pstOut->u8State);
      break;
    case YW_T_DONE_BYTES:
      (void)dm_tlv_as_u64(&stItem, &pstOut->u64DoneBytes);
      break;
    case YW_T_TOTAL_BYTES:
      (void)dm_tlv_as_u64(&stItem, &pstOut->u64TotalBytes);
      break;
    case YW_T_ERR_CODE:
      (void)dm_tlv_as_i32(&stItem, &pstOut->i32ErrCode);
      break;
    case YW_T_ERR_MSG:
      yw_shell_p1_copy_tlv_utf8(&stItem, pstOut->acErrMsg, sizeof(pstOut->acErrMsg));
      break;
    default:
      break;
    }
  }
  return (iNext < 0) ? -1 : 0;
}

int yw_shell_p1_decode_updater_info(dm_in const uint8 *pu8Buf, dm_in size_t uLen,
                                    dm_out yw_shell_p1_updater_info_st *pstOut)
{
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  int iNext = 0;

  if ((NULL == pstOut) || ((NULL == pu8Buf) && (uLen > 0u)))
  {
    return -1;
  }
  memset(pstOut, 0, sizeof(*pstOut));
  dm_tlv_rd_init(&stRd, pu8Buf, uLen);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    switch (stItem.u16Tag)
    {
    case YW_T_UPD_STATE:
      (void)dm_tlv_as_u8(&stItem, &pstOut->u8State);
      break;
    case YW_T_UPD_VER:
      yw_shell_p1_copy_tlv_utf8(&stItem, pstOut->acRemoteVer, sizeof(pstOut->acRemoteVer));
      break;
    case YW_T_UPD_NOTES:
      yw_shell_p1_copy_tlv_utf8(&stItem, pstOut->acNotes, sizeof(pstOut->acNotes));
      break;
    case YW_T_DONE_BYTES:
      (void)dm_tlv_as_u64(&stItem, &pstOut->u64DoneBytes);
      break;
    case YW_T_TOTAL_BYTES:
      (void)dm_tlv_as_u64(&stItem, &pstOut->u64TotalBytes);
      break;
    case YW_T_UPD_LAST_CHECK:
      (void)dm_tlv_as_u64(&stItem, &pstOut->u64LastCheckUnix);
      break;
    case YW_T_ERR_CODE:
      (void)dm_tlv_as_i32(&stItem, &pstOut->i32ErrCode);
      break;
    default:
      break;
    }
  }
  return (iNext < 0) ? -1 : 0;
}

static yw_shell_p1_model_item_st *
yw__sh_p1_find_or_add_model(dm_io yw_shell_p1_snapshot_st *pstSnap, dm_in const char *pcModelID)
{
  uint32 u32I = 0u;
  yw_shell_p1_model_item_st *pstItem = NULL;
  size_t uLen = 0u;

  for (u32I = 0u; u32I < pstSnap->u32ModelCount; u32I++)
  {
    if (0 == strcmp(pstSnap->astModels[u32I].acModelID, pcModelID))
    {
      return &pstSnap->astModels[u32I];
    }
  }
  if (pstSnap->u32ModelCount >= YW_IPC_MODEL_MAX)
  {
    return NULL;
  }
  pstItem = &pstSnap->astModels[pstSnap->u32ModelCount];
  memset(pstItem, 0, sizeof(*pstItem));
  uLen = strlen(pcModelID);
  if (uLen >= sizeof(pstItem->acModelID))
  {
    uLen = sizeof(pstItem->acModelID) - 1u;
  }
  memcpy(pstItem->acModelID, pcModelID, uLen);
  pstItem->acModelID[uLen] = '\0';
  pstSnap->u32ModelCount++;
  return pstItem;
}

int yw_shell_p1_decode_snapshot(dm_in const uint8 *pu8Buf, dm_in size_t uLen,
                                dm_io yw_shell_p1_snapshot_st *pstSnap)
{
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  yw_shell_p1_model_item_st *pstCurModel = NULL;
  int bSeenUpdTag = 0;
  int iNext = 0;

  if ((NULL == pstSnap) || ((NULL == pu8Buf) && (uLen > 0u)))
  {
    return -1;
  }
  dm_tlv_rd_init(&stRd, pu8Buf, uLen);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    switch (stItem.u16Tag)
    {
    case YW_T_STATE_SEQ:
      (void)dm_tlv_as_u64(&stItem, &pstSnap->u64StateSeq);
      break;
    case YW_T_LANG:
      (void)dm_tlv_as_u8(&stItem, &pstSnap->u8Lang);
      break;
    case YW_T_DICT_KIND:
      (void)dm_tlv_as_u8(&stItem, &pstSnap->u8DictKind);
      break;
    case YW_T_IN_MAINT:
      (void)dm_tlv_as_u8(&stItem, &pstSnap->u8InMaint);
      break;
    case YW_T_VOCAB_APPROX:
      (void)dm_tlv_as_u32(&stItem, &pstSnap->u32VocabApprox);
      break;
    case YW_T_CFG_VER:
      (void)dm_tlv_as_u32(&stItem, &pstSnap->u32CfgVer);
      break;
    case YW_T_VOICE_LANG:
      (void)dm_tlv_as_u8(&stItem, &pstSnap->u8VoiceLang);
      break;
    case YW_T_VOICE_MIC_DEV:
      yw_shell_p1_copy_tlv_utf8(&stItem, pstSnap->acVoiceMicDev, sizeof(pstSnap->acVoiceMicDev));
      break;
    case YW_T_VOICE_FLOAT_BTN:
      (void)dm_tlv_as_u8(&stItem, &pstSnap->u8VoiceFloatBtn);
      break;
    case YW_T_ASR_MODEL:
      yw_shell_p1_copy_tlv_utf8(&stItem, pstSnap->acAsrModel, sizeof(pstSnap->acAsrModel));
      break;
    case YW_T_VOICE_ENABLED:
      (void)dm_tlv_as_u8(&stItem, &pstSnap->u8VoiceEnabled);
      break;
    case YW_T_HOTKEY_BLOB:
      if (YW_IPC_HOTKEY_BLOB_LEN == stItem.u32Len)
      {
        (void)yw_shell_hotkey_decode(stItem.pu8Val, &pstSnap->stHotkey);
      }
      break;
    case YW_T_IDLE_MIN:
      (void)dm_tlv_as_u16(&stItem, &pstSnap->u16IdleMin);
      break;
    case YW_T_MODEL_DIR:
      yw_shell_p1_copy_tlv_utf8(&stItem, pstSnap->acModelDir, sizeof(pstSnap->acModelDir));
      break;
    case YW_T_VOICE_STATE:
      (void)dm_tlv_as_u8(&stItem, &pstSnap->u8VoiceState);
      break;
    case YW_T_MODEL_ID:
    {
      char acMid[64];
      yw_shell_p1_copy_tlv_utf8(&stItem, acMid, sizeof(acMid));
      if ('\0' != acMid[0])
      {
        pstCurModel = yw__sh_p1_find_or_add_model(pstSnap, acMid);
        bSeenUpdTag = 0;
      }
      break;
    }
    case YW_T_MODEL_STATE:
      if (NULL != pstCurModel)
      {
        (void)dm_tlv_as_u8(&stItem, &pstCurModel->u8State);
      }
      break;
    case YW_T_DONE_BYTES:
      if (0 != bSeenUpdTag)
      {
        (void)dm_tlv_as_u64(&stItem, &pstSnap->u64UpdDoneBytes);
      }
      else if (NULL != pstCurModel)
      {
        (void)dm_tlv_as_u64(&stItem, &pstCurModel->u64DoneBytes);
      }
      break;
    case YW_T_TOTAL_BYTES:
      if (0 != bSeenUpdTag)
      {
        (void)dm_tlv_as_u64(&stItem, &pstSnap->u64UpdTotalBytes);
      }
      else if (NULL != pstCurModel)
      {
        (void)dm_tlv_as_u64(&stItem, &pstCurModel->u64TotalBytes);
      }
      break;
    case YW_T_ERR_CODE:
      if (0 != bSeenUpdTag)
      {
        (void)dm_tlv_as_i32(&stItem, &pstSnap->i32UpdErrCode);
      }
      else if (NULL != pstCurModel)
      {
        (void)dm_tlv_as_i32(&stItem, &pstCurModel->i32ErrCode);
      }
      break;
    case YW_T_ERR_MSG:
      if (NULL != pstCurModel)
      {
        yw_shell_p1_copy_tlv_utf8(&stItem, pstCurModel->acErrMsg, sizeof(pstCurModel->acErrMsg));
      }
      break;
    case YW_T_UPD_STATE:
      (void)dm_tlv_as_u8(&stItem, &pstSnap->u8UpdState);
      bSeenUpdTag = 1;
      break;
    case YW_T_UPD_VER:
      yw_shell_p1_copy_tlv_utf8(&stItem, pstSnap->acUpdVer, sizeof(pstSnap->acUpdVer));
      bSeenUpdTag = 1;
      break;
    case YW_T_UPD_NOTES:
      yw_shell_p1_copy_tlv_utf8(&stItem, pstSnap->acUpdNotes, sizeof(pstSnap->acUpdNotes));
      bSeenUpdTag = 1;
      break;
    case YW_T_UPD_LAST_CHECK:
      (void)dm_tlv_as_u64(&stItem, &pstSnap->u64UpdLastCheck);
      bSeenUpdTag = 1;
      break;
    default:
      break;
    }
  }
  return (iNext < 0) ? -1 : 0;
}

int yw_shell_p1_decode_hotword_list(dm_in const uint8 *pu8Buf, dm_in size_t uLen,
                                    dm_out yw_shell_p1_hotword_list_st *pstOut)
{
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  int iNext = 0;

  if ((NULL == pstOut) || ((NULL == pu8Buf) && (uLen > 0u)))
  {
    return -1;
  }
  memset(pstOut, 0, sizeof(*pstOut));
  dm_tlv_rd_init(&stRd, pu8Buf, uLen);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    switch (stItem.u16Tag)
    {
    case YW_T_HOTWORD_VER:
      (void)dm_tlv_as_u32(&stItem, &pstOut->u32Ver);
      break;
    case YW_T_MANUAL_CNT:
      (void)dm_tlv_as_u32(&stItem, &pstOut->u32ManualCnt);
      break;
    case YW_T_AUTO_CNT:
      (void)dm_tlv_as_u32(&stItem, &pstOut->u32AutoCnt);
      break;
    case YW_T_WORD_UTF8:
      if (pstOut->u32WordCount < YW_SHELL_P1_HOTWORD_MAX)
      {
        if (1 == dm_tlv_as_cstr(&stItem, pstOut->aacWords[pstOut->u32WordCount],
                                sizeof(pstOut->aacWords[0])))
        {
          pstOut->u32WordCount++;
        }
      }
      break;
    default:
      break;
    }
  }
  return (iNext < 0) ? -1 : 0;
}

int yw_shell_p1_decode_hotword_ev(dm_in const uint8 *pu8Buf, dm_in size_t uLen,
                                  dm_out yw_shell_p1_hotword_ev_st *pstOut)
{
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  int iNext = 0;

  if ((NULL == pstOut) || ((NULL == pu8Buf) && (uLen > 0u)))
  {
    return -1;
  }
  memset(pstOut, 0, sizeof(*pstOut));
  dm_tlv_rd_init(&stRd, pu8Buf, uLen);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    if (YW_T_HOTWORD_VER == stItem.u16Tag)
    {
      (void)dm_tlv_as_u32(&stItem, &pstOut->u32Ver);
    }
    else if (YW_T_MANUAL_CNT == stItem.u16Tag)
    {
      (void)dm_tlv_as_u32(&stItem, &pstOut->u32ManualCnt);
    }
    else if (YW_T_AUTO_CNT == stItem.u16Tag)
    {
      (void)dm_tlv_as_u32(&stItem, &pstOut->u32AutoCnt);
    }
  }
  return (iNext < 0) ? -1 : 0;
}

int yw_shell_p1_decode_dict_ev(dm_in const uint8 *pu8Buf, dm_in size_t uLen,
                               dm_out yw_shell_p1_dict_ev_st *pstOut)
{
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  int iNext = 0;

  if ((NULL == pstOut) || ((NULL == pu8Buf) && (uLen > 0u)))
  {
    return -1;
  }
  memset(pstOut, 0, sizeof(*pstOut));
  dm_tlv_rd_init(&stRd, pu8Buf, uLen);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    if (YW_T_DICT_KIND == stItem.u16Tag)
    {
      (void)dm_tlv_as_u8(&stItem, &pstOut->u8DictKind);
    }
    else if (YW_T_IN_MAINT == stItem.u16Tag)
    {
      (void)dm_tlv_as_u8(&stItem, &pstOut->u8InMaint);
    }
    else if (YW_T_VOCAB_APPROX == stItem.u16Tag)
    {
      (void)dm_tlv_as_u32(&stItem, &pstOut->u32VocabApprox);
    }
  }
  return (iNext < 0) ? -1 : 0;
}

int yw_shell_p1_decode_audio_devs(dm_in const uint8 *pu8Buf, dm_in size_t uLen,
                                  dm_out yw_shell_p1_audio_dev_list_st *pstOut)
{
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  int iNext = 0;

  if (NULL == pstOut)
  {
    return -1;
  }
  memset(pstOut, 0, sizeof(*pstOut));
  dm_tlv_rd_init(&stRd, pu8Buf, uLen);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    if (YW_T_AUDIO_DEV_NAME == stItem.u16Tag)
    {
      if (pstOut->u32Count < YW_IPC_AUDIO_DEV_MAX)
      {
        yw_shell_p1_copy_tlv_utf8(&stItem, pstOut->astDevs[pstOut->u32Count].acName,
                                  sizeof(pstOut->astDevs[pstOut->u32Count].acName));
        pstOut->astDevs[pstOut->u32Count].u8IsDefault = 0u;
        pstOut->u32Count++;
      }
    }
    else if ((YW_T_AUDIO_DEV_DEFAULT == stItem.u16Tag) && (pstOut->u32Count > 0u))
    {
      uint8 u8Def = 0u;
      if (1 == dm_tlv_as_u8(&stItem, &u8Def))
      {
        pstOut->astDevs[pstOut->u32Count - 1u].u8IsDefault = (0u != u8Def) ? 1u : 0u;
      }
    }
  }
  return (iNext < 0) ? -1 : 0;
}

static int yw__sh_p1_str_ieq(dm_in const char *pcA, dm_in const char *pcB)
{
  size_t uI = 0u;

  if ((NULL == pcA) || (NULL == pcB))
  {
    return 0;
  }
  while (('\0' != pcA[uI]) && ('\0' != pcB[uI]))
  {
    char cA = pcA[uI];
    char cB = pcB[uI];
    if (('A' <= cA) && (cA <= 'Z'))
    {
      cA = (char)(cA + ('a' - 'A'));
    }
    if (('A' <= cB) && (cB <= 'Z'))
    {
      cB = (char)(cB + ('a' - 'A'));
    }
    if (cA != cB)
    {
      return 0;
    }
    uI++;
  }
  return (pcA[uI] == pcB[uI]) ? 1 : 0;
}

yw_shell_asr_model_pref_et yw_shell_p1_parse_asr_model_pref(dm_in const char *pcPref)
{
  if ((NULL == pcPref) || ('\0' == pcPref[0]) || (0 != yw__sh_p1_str_ieq(pcPref, "auto")))
  {
    return YW_SHELL_ASR_PREF_AUTO;
  }
  if ((0 != yw__sh_p1_str_ieq(pcPref, "qwen3")) || (0 != yw__sh_p1_str_ieq(pcPref, "qwen3-asr")) ||
      (0 != yw__sh_p1_str_ieq(pcPref, "qwen3-asr-0.6b-int8")) ||
      (0 != yw__sh_p1_str_ieq(pcPref, "qwen3-asr-0.6b-int8-yiwei")))
  {
    return YW_SHELL_ASR_PREF_QWEN3;
  }
  if ((0 != yw__sh_p1_str_ieq(pcPref, "sensevoice")) ||
      (0 != yw__sh_p1_str_ieq(pcPref, "sensevoice-small")) ||
      (0 != yw__sh_p1_str_ieq(pcPref, "sensevoice-small-yiwei")))
  {
    return YW_SHELL_ASR_PREF_SENSEVOICE;
  }
  return YW_SHELL_ASR_PREF_AUTO;
}
