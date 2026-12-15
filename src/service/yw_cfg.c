/**
 ******************************************************************************
 * @file    yw_cfg.c
 * @brief   一苇全局配置原子持久化、12B 热键编解码与安全校验实现（零 OS 宏、全 SLUB 托管）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.svc.cfg"
#include "yw_cfg.h"
#include "yw_dict_meta.h"
#include "../common/yw_yyjson_alc.h"
#include "../plat/yw_plat_rand.h"
#include <dm.h>
#include <dm/fs_util.h>
#include <dm/log.h>
#include <dm/mem.h>
#include <yyjson.h>

#include <stdio.h>  /* snprintf */
#include <string.h> /* memset / strlen / strncmp / strcmp */

#define YW__CFG_FILE_MAX ((size_t)256u * 1024u)
#define YW__CFG_FILE_MODE 0600
#define YW__DICT_META_MAX ((size_t)64u * 1024u)
#define YW__DICT_META_MODE 0644

void yw_cfg_init_defaults(dm_out yw_cfg_st *pstCfg, dm_in const char *pcDefaultModelDir)
{
  if (NULL == pstCfg)
  {
    return;
  }
  memset(pstCfg, 0, sizeof(*pstCfg));
  pstCfg->u32Version = 1u;
  pstCfg->u8InitLang = 1u; /* YW_LANG_ZH */
  pstCfg->u8VoiceLang = YW_VOICE_LANG_AUTO;
  yw_hotkey_init_default(&pstCfg->stVoiceHotkey);
  pstCfg->u16IdleUnloadMin = YW_CFG_IDLE_MIN_DEFAULT;
  pstCfg->bVoiceEnabled = DM_TRUE;
  pstCfg->bVoiceFloatBtn = DM_TRUE;
  pstCfg->acVoiceMicDevice[0] = '\0';
  if ((NULL != pcDefaultModelDir) && ('\0' != pcDefaultModelDir[0]))
  {
    (void)snprintf(pstCfg->acModelDir, sizeof(pstCfg->acModelDir), "%s", pcDefaultModelDir);
  }
  pstCfg->bShareEnabled = DM_FALSE;
  pstCfg->bShareKmEnabled = DM_TRUE;
  pstCfg->bShareTakeBack = DM_TRUE;
  pstCfg->bShareEdgeGuard = DM_TRUE;
  pstCfg->u16SharePort = YW_CFG_SHARE_PORT_DEFAULT;
  pstCfg->bCapEnabled = DM_TRUE;
  (void)snprintf(pstCfg->acCapHotkey, sizeof(pstCfg->acCapHotkey), "%s", YW_CFG_CAP_HOTKEY_DEFAULT);
  pstCfg->bSysCapsNoDelay = DM_FALSE;
  pstCfg->bSysAutostart = DM_FALSE;
  return;
}

void yw_cfg_wipe(dm_io yw_cfg_st *pstCfg)
{
  if (NULL == pstCfg)
  {
    return;
  }
  yw_plat_secure_zero(pstCfg, sizeof(*pstCfg));
  return;
}

static int yw__cfg_str_has_nul(dm_in const char *pcStr, dm_in size_t uCap, dm_out size_t *puLen)
{
  const void *pvNul = NULL;

  if ((NULL == pcStr) || (0u == uCap) || (NULL == puLen))
  {
    return DM_INVALID;
  }
  pvNul = memchr(pcStr, '\0', uCap);
  if (NULL == pvNul)
  {
    return DM_INVALID;
  }
  *puLen = (size_t)((const char *)pvNul - pcStr);
  return DM_SUCCESS;
}

static int yw__cfg_check_dir_path(dm_in const char *pcDir, dm_in size_t uCap)
{
  size_t uLen = 0u;
  size_t uI = 0u;
  size_t uSegStart = 0u;
  bool_t bHasNonSpace = DM_FALSE;

  if (DM_SUCCESS != yw__cfg_str_has_nul(pcDir, uCap, &uLen))
  {
    return DM_INVALID;
  }
  if (0u == uLen)
  {
    return DM_SUCCESS;
  }
  for (uI = 0u; uI <= uLen; uI++)
  {
    unsigned char ucCh = (uI < uLen) ? (unsigned char)pcDir[uI] : (unsigned char)'/';
    if ((uI < uLen) && ((ucCh < 0x20u) || (0x7fu == ucCh)))
    {
      return DM_INVALID;
    }
    if ((uI < uLen) && (' ' != pcDir[uI]))
    {
      bHasNonSpace = DM_TRUE;
    }
    if (('/' == ucCh) || ('\\' == ucCh))
    {
      size_t uSegLen = uI - uSegStart;
      if ((2u == uSegLen) && ('.' == pcDir[uSegStart]) && ('.' == pcDir[uSegStart + 1u]))
      {
        return DM_INVALID;
      }
      uSegStart = uI + 1u;
    }
  }
  return (DM_TRUE == bHasNonSpace) ? DM_SUCCESS : DM_INVALID;
}

static char yw__cfg_ascii_lower(dm_in char cCh)
{
  if (('A' <= cCh) && (cCh <= 'Z'))
  {
    return (char)(cCh + ('a' - 'A'));
  }
  return cCh;
}

static bool_t yw__cfg_tok_ieq(dm_in const char *pcTok, dm_in size_t uLen, dm_in const char *pcLit)
{
  size_t uI = 0u;

  if (strlen(pcLit) != uLen)
  {
    return DM_FALSE;
  }
  for (uI = 0u; uI < uLen; uI++)
  {
    if (yw__cfg_ascii_lower(pcTok[uI]) != pcLit[uI])
    {
      return DM_FALSE;
    }
  }
  return DM_TRUE;
}

/* 返回值：0=非修饰键，1=shift，2=硬修饰键（ctrl/alt/cmd） */
static int yw__cfg_classify_mod(dm_in const char *pcTok, dm_in size_t uLen)
{
  if (DM_TRUE == yw__cfg_tok_ieq(pcTok, uLen, "shift"))
  {
    return 1;
  }
  if ((DM_TRUE == yw__cfg_tok_ieq(pcTok, uLen, "ctrl")) ||
      (DM_TRUE == yw__cfg_tok_ieq(pcTok, uLen, "control")) ||
      (DM_TRUE == yw__cfg_tok_ieq(pcTok, uLen, "alt")) ||
      (DM_TRUE == yw__cfg_tok_ieq(pcTok, uLen, "option")) ||
      (DM_TRUE == yw__cfg_tok_ieq(pcTok, uLen, "opt")) ||
      (DM_TRUE == yw__cfg_tok_ieq(pcTok, uLen, "cmd")) ||
      (DM_TRUE == yw__cfg_tok_ieq(pcTok, uLen, "meta")) ||
      (DM_TRUE == yw__cfg_tok_ieq(pcTok, uLen, "super")) ||
      (DM_TRUE == yw__cfg_tok_ieq(pcTok, uLen, "win")))
  {
    return 2;
  }
  return 0;
}

static bool_t yw__cfg_is_hk_char(dm_in char cCh)
{
  return ((('a' <= cCh) && (cCh <= 'z')) || (('A' <= cCh) && (cCh <= 'Z')) ||
          (('0' <= cCh) && (cCh <= '9')) || ('+' == cCh) || ('_' == cCh) || ('-' == cCh))
             ? DM_TRUE
             : DM_FALSE;
}

static int yw__cfg_check_cap_hotkey(dm_in const char *pcHk, dm_in size_t uCap)
{
  size_t uLen = 0u;
  size_t uI = 0u;
  size_t auStart[5] = {0};
  size_t auSegLen[5] = {0};
  size_t uSegCnt = 0u;
  size_t uCurStart = 0u;
  bool_t bHasHardMod = DM_FALSE;

  if ((DM_SUCCESS != yw__cfg_str_has_nul(pcHk, uCap, &uLen)) || (0u == uLen))
  {
    return DM_INVALID;
  }
  for (uI = 0u; uI <= uLen; uI++)
  {
    if ((uI < uLen) && (DM_FALSE == yw__cfg_is_hk_char(pcHk[uI])))
    {
      return DM_INVALID;
    }
    if ((uI == uLen) || ('+' == pcHk[uI]))
    {
      size_t uSLen = uI - uCurStart;
      if ((0u == uSLen) || (uSegCnt >= 5u))
      {
        return DM_INVALID;
      }
      auStart[uSegCnt] = uCurStart;
      auSegLen[uSegCnt] = uSLen;
      uSegCnt++;
      uCurStart = uI + 1u;
    }
  }
  if (uSegCnt < 2u)
  {
    return DM_INVALID;
  }
  for (uI = 0u; uI + 1u < uSegCnt; uI++)
  {
    int iCls = yw__cfg_classify_mod(pcHk + auStart[uI], auSegLen[uI]);
    if (0 == iCls)
    {
      return DM_INVALID;
    }
    if (2 == iCls)
    {
      bHasHardMod = DM_TRUE;
    }
  }
  if (DM_FALSE == bHasHardMod)
  {
    return DM_INVALID;
  }
  /* 主键不可为空、不可过长、不可为修饰键或保留键 Esc */
  if ((auSegLen[uSegCnt - 1u] > 16u) ||
      (0 != yw__cfg_classify_mod(pcHk + auStart[uSegCnt - 1u], auSegLen[uSegCnt - 1u])) ||
      (DM_TRUE == yw__cfg_tok_ieq(pcHk + auStart[uSegCnt - 1u], auSegLen[uSegCnt - 1u], "esc")) ||
      (DM_TRUE == yw__cfg_tok_ieq(pcHk + auStart[uSegCnt - 1u], auSegLen[uSegCnt - 1u], "escape")))
  {
    return DM_INVALID;
  }
  return DM_SUCCESS;
}

static int yw__cfg_validate_p2(dm_in const yw_cfg_st *pstCfg)
{
  int iRc = DM_SUCCESS;

  if (pstCfg->u16SharePort < YW_CFG_SHARE_PORT_MIN)
  {
    return DM_RANGE;
  }
  iRc = yw__cfg_check_dir_path(pstCfg->acShareRecvDir, sizeof(pstCfg->acShareRecvDir));
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  iRc = yw__cfg_check_dir_path(pstCfg->acCapSaveDir, sizeof(pstCfg->acCapSaveDir));
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  iRc = yw__cfg_check_cap_hotkey(pstCfg->acCapHotkey, sizeof(pstCfg->acCapHotkey));
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  return DM_SUCCESS;
}

static int yw__cfg_check_asr_token(dm_in const char *pcStr, dm_in size_t uCap)
{
  size_t uLen = 0u;
  size_t uI = 0u;

  if (DM_SUCCESS != yw__cfg_str_has_nul(pcStr, uCap, &uLen))
  {
    return DM_INVALID;
  }
  for (uI = 0u; uI < uLen; uI++)
  {
    char cCh = pcStr[uI];
    bool_t bOk = ((('a' <= cCh) && (cCh <= 'z')) || (('A' <= cCh) && (cCh <= 'Z')) ||
                  (('0' <= cCh) && (cCh <= '9')) || ('-' == cCh) || ('_' == cCh) || ('.' == cCh))
                     ? DM_TRUE
                     : DM_FALSE;
    if (DM_FALSE == bOk)
    {
      return DM_INVALID;
    }
    if (('.' == cCh) && ((uI + 1u) < uLen) && ('.' == pcStr[uI + 1u]))
    {
      return DM_INVALID;
    }
  }
  return DM_SUCCESS;
}

int yw_cfg_validate(dm_in const yw_cfg_st *pstCfg)
{
  int iRc = DM_SUCCESS;

  if (NULL == pstCfg)
  {
    return DM_INVALID;
  }
  if ((1u != pstCfg->u8InitLang) && (2u != pstCfg->u8InitLang))
  {
    return DM_INVALID;
  }
  if (pstCfg->u8VoiceLang > YW_VOICE_LANG_EN)
  {
    return DM_INVALID;
  }
  iRc = yw_hotkey_validate(&pstCfg->stVoiceHotkey);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  if ((pstCfg->u16IdleUnloadMin < YW_CFG_IDLE_MIN_LOW) ||
      (pstCfg->u16IdleUnloadMin > YW_CFG_IDLE_MIN_HIGH))
  {
    return DM_RANGE;
  }
  if (pstCfg->u16AsrThreads > YW_CFG_ASR_THREADS_MAX)
  {
    return DM_RANGE;
  }
  iRc = yw__cfg_check_asr_token(pstCfg->acAsrModel, sizeof(pstCfg->acAsrModel));
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  iRc = yw__cfg_check_asr_token(pstCfg->acAsrProvider, sizeof(pstCfg->acAsrProvider));
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  return yw__cfg_validate_p2(pstCfg);
}

static void yw__cfg_read_str(dm_in yyjson_val *pstObj, dm_in const char *pcKey, dm_out char *pcDst,
                             dm_in size_t uCap)
{
  yyjson_val *pstVal = yyjson_obj_get(pstObj, pcKey);
  if ((NULL != pstVal) && yyjson_is_str(pstVal))
  {
    const char *pcStr = yyjson_get_str(pstVal);
    if (NULL != pcStr)
    {
      (void)snprintf(pcDst, uCap, "%s", pcStr);
    }
  }
  return;
}

static int yw__cfg_read_bool_opt(dm_in yyjson_val *pstObj, dm_in const char *pcKey,
                                 dm_io bool_t *pbDst)
{
  yyjson_val *pstVal = yyjson_obj_get(pstObj, pcKey);
  if (NULL == pstVal)
  {
    return DM_SUCCESS;
  }
  if (!yyjson_is_bool(pstVal))
  {
    return DM_INVALID;
  }
  *pbDst = yyjson_get_bool(pstVal) ? DM_TRUE : DM_FALSE;
  return DM_SUCCESS;
}

static int yw__cfg_read_str_opt(dm_in yyjson_val *pstObj, dm_in const char *pcKey,
                                dm_io char *pcDst, dm_in size_t uCap)
{
  yyjson_val *pstVal = yyjson_obj_get(pstObj, pcKey);
  const char *pcStr = NULL;
  size_t uLen = 0u;

  if (NULL == pstVal)
  {
    return DM_SUCCESS;
  }
  if (!yyjson_is_str(pstVal))
  {
    return DM_INVALID;
  }
  pcStr = yyjson_get_str(pstVal);
  uLen = yyjson_get_len(pstVal);
  if ((NULL == pcStr) || (uLen >= uCap))
  {
    return DM_RANGE;
  }
  memcpy(pcDst, pcStr, uLen);
  pcDst[uLen] = '\0';
  return DM_SUCCESS;
}

static int yw__cfg_parse_p2(dm_in yyjson_val *pstRoot, dm_io yw_cfg_st *pstCfg)
{
  yyjson_val *pstV = NULL;

  if ((DM_SUCCESS != yw__cfg_read_bool_opt(pstRoot, "share_enabled", &pstCfg->bShareEnabled)) ||
      (DM_SUCCESS !=
       yw__cfg_read_bool_opt(pstRoot, "share_km_enabled", &pstCfg->bShareKmEnabled)) ||
      (DM_SUCCESS != yw__cfg_read_bool_opt(pstRoot, "share_take_back", &pstCfg->bShareTakeBack)) ||
      (DM_SUCCESS !=
       yw__cfg_read_bool_opt(pstRoot, "share_edge_guard", &pstCfg->bShareEdgeGuard)) ||
      (DM_SUCCESS != yw__cfg_read_bool_opt(pstRoot, "cap_enabled", &pstCfg->bCapEnabled)) ||
      (DM_SUCCESS !=
       yw__cfg_read_bool_opt(pstRoot, "sys_caps_no_delay", &pstCfg->bSysCapsNoDelay)) ||
      (DM_SUCCESS != yw__cfg_read_bool_opt(pstRoot, "sys_autostart", &pstCfg->bSysAutostart)))
  {
    return DM_INVALID;
  }
  if ((DM_SUCCESS != yw__cfg_read_str_opt(pstRoot, "share_recv_dir", pstCfg->acShareRecvDir,
                                          sizeof(pstCfg->acShareRecvDir))) ||
      (DM_SUCCESS != yw__cfg_read_str_opt(pstRoot, "cap_hotkey", pstCfg->acCapHotkey,
                                          sizeof(pstCfg->acCapHotkey))) ||
      (DM_SUCCESS != yw__cfg_read_str_opt(pstRoot, "cap_save_dir", pstCfg->acCapSaveDir,
                                          sizeof(pstCfg->acCapSaveDir))))
  {
    return DM_INVALID;
  }
  pstV = yyjson_obj_get(pstRoot, "share_port");
  if (NULL != pstV)
  {
    uint64 u64Port = 0u;
    if (!yyjson_is_uint(pstV))
    {
      return DM_INVALID;
    }
    u64Port = (uint64)yyjson_get_uint(pstV);
    if ((u64Port < (uint64)YW_CFG_SHARE_PORT_MIN) || (u64Port > (uint64)YW_CFG_SHARE_PORT_MAX))
    {
      return DM_RANGE;
    }
    pstCfg->u16SharePort = (uint16)u64Port;
  }
  return DM_SUCCESS;
}

static void yw__cfg_parse_hotkey(dm_in yyjson_val *pstRoot, dm_io yw_hotkey_st *pstHk)
{
  yyjson_val *pstObj = yyjson_obj_get(pstRoot, "voice_hotkey");
  yw_hotkey_st stParsed;

  if ((NULL == pstObj) || (!yyjson_is_obj(pstObj)))
  {
    return;
  }
  stParsed = *pstHk;
  if (yyjson_is_uint(yyjson_obj_get(pstObj, "kind")))
  {
    stParsed.u8Kind = (uint8)yyjson_get_uint(yyjson_obj_get(pstObj, "kind"));
  }
  if (yyjson_is_uint(yyjson_obj_get(pstObj, "allow_double_tap")))
  {
    stParsed.u8AllowDoubleTap = (uint8)yyjson_get_uint(yyjson_obj_get(pstObj, "allow_double_tap"));
  }
  if (yyjson_is_uint(yyjson_obj_get(pstObj, "hold_min_ms")))
  {
    stParsed.u16HoldMinMs = (uint16)yyjson_get_uint(yyjson_obj_get(pstObj, "hold_min_ms"));
  }
  if (yyjson_is_uint(yyjson_obj_get(pstObj, "double_tap_ms")))
  {
    stParsed.u16DoubleTapMs = (uint16)yyjson_get_uint(yyjson_obj_get(pstObj, "double_tap_ms"));
  }
  if (yyjson_is_uint(yyjson_obj_get(pstObj, "keycode")))
  {
    stParsed.u16Keycode = (uint16)yyjson_get_uint(yyjson_obj_get(pstObj, "keycode"));
  }
  if (yyjson_is_uint(yyjson_obj_get(pstObj, "mod_mask")))
  {
    stParsed.u32ModMask = (uint32)yyjson_get_uint(yyjson_obj_get(pstObj, "mod_mask"));
  }
  if (DM_SUCCESS == yw_hotkey_validate(&stParsed))
  {
    *pstHk = stParsed;
  }
  return;
}

static int yw__cfg_parse_doc(dm_in yyjson_val *pstRoot, dm_io yw_cfg_st *pstCfg)
{
  yyjson_val *pstV = NULL;

  pstV = yyjson_obj_get(pstRoot, "version");
  if ((NULL != pstV) && yyjson_is_uint(pstV))
  {
    pstCfg->u32Version = (uint32)yyjson_get_uint(pstV);
  }
  pstV = yyjson_obj_get(pstRoot, "init_lang");
  if ((NULL != pstV) && yyjson_is_uint(pstV))
  {
    pstCfg->u8InitLang = (uint8)yyjson_get_uint(pstV);
  }
  /* 兼容历史 config.json：polish_mode / cloud_* / local_model 等旧字段静默忽略 */
  pstV = yyjson_obj_get(pstRoot, "voice_lang");
  if ((NULL != pstV) && yyjson_is_uint(pstV))
  {
    pstCfg->u8VoiceLang = (uint8)yyjson_get_uint(pstV);
  }
  pstV = yyjson_obj_get(pstRoot, "idle_unload_min");
  if ((NULL != pstV) && yyjson_is_uint(pstV))
  {
    pstCfg->u16IdleUnloadMin = (uint16)yyjson_get_uint(pstV);
  }
  pstV = yyjson_obj_get(pstRoot, "voice_enabled");
  if ((NULL != pstV) && yyjson_is_bool(pstV))
  {
    pstCfg->bVoiceEnabled = yyjson_get_bool(pstV) ? DM_TRUE : DM_FALSE;
  }
  pstV = yyjson_obj_get(pstRoot, "voice_float_btn");
  if ((NULL != pstV) && yyjson_is_bool(pstV))
  {
    pstCfg->bVoiceFloatBtn = yyjson_get_bool(pstV) ? DM_TRUE : DM_FALSE;
  }
  yw__cfg_read_str(pstRoot, "voice_mic_device", pstCfg->acVoiceMicDevice,
                   sizeof(pstCfg->acVoiceMicDevice));
  pstV = yyjson_obj_get(pstRoot, "last_update_check_sec");
  if ((NULL != pstV) && yyjson_is_uint(pstV))
  {
    pstCfg->u64LastUpdateCheckSec = (uint64)yyjson_get_uint(pstV);
  }
  yw__cfg_read_str(pstRoot, "model_dir", pstCfg->acModelDir, sizeof(pstCfg->acModelDir));
  if ((DM_SUCCESS != yw__cfg_read_str_opt(pstRoot, "asr_model", pstCfg->acAsrModel,
                                          sizeof(pstCfg->acAsrModel))) ||
      (DM_SUCCESS != yw__cfg_read_str_opt(pstRoot, "asr_provider", pstCfg->acAsrProvider,
                                          sizeof(pstCfg->acAsrProvider))))
  {
    return DM_INVALID;
  }
  pstV = yyjson_obj_get(pstRoot, "asr_threads");
  if (NULL != pstV)
  {
    uint64 u64Threads = 0u;
    if (!yyjson_is_uint(pstV))
    {
      return DM_INVALID;
    }
    u64Threads = (uint64)yyjson_get_uint(pstV);
    if (u64Threads > (uint64)YW_CFG_ASR_THREADS_MAX)
    {
      return DM_RANGE;
    }
    pstCfg->u16AsrThreads = (uint16)u64Threads;
  }
  yw__cfg_parse_hotkey(pstRoot, &pstCfg->stVoiceHotkey);
  return yw__cfg_parse_p2(pstRoot, pstCfg);
}

int yw_cfg_load(dm_in const char *pcPath, dm_in const char *pcDefaultModelDir,
                dm_out yw_cfg_st *pstOut)
{
  char *pcRaw = NULL;
  size_t uLen = 0u;
  yyjson_alc stAlc;
  yyjson_doc *pstDoc = NULL;
  yyjson_val *pstRoot = NULL;
  yw_cfg_st stTmp;
  int iRc = DM_SUCCESS;

  if ((NULL == pcPath) || ('\0' == pcPath[0]) || (NULL == pstOut))
  {
    return DM_INVALID;
  }
  yw_cfg_init_defaults(pstOut, pcDefaultModelDir);

  iRc = dm_fs_read_file(pcPath, YW__CFG_FILE_MAX, &pcRaw, &uLen);
  if (DM_NOT_FOUND == iRc)
  {
    return DM_SUCCESS;
  }
  if (DM_SUCCESS != iRc)
  {
    DM_LOG_WARN("config read failed (%d), using defaults", iRc);
    return DM_SUCCESS;
  }

  yw_yyjson_alc_init(&stAlc, YW_MEM_TAG_CFG);
  pstDoc = yyjson_read_opts(pcRaw, uLen, 0u, &stAlc, NULL);
  yw_plat_secure_zero(pcRaw, uLen);
  dm_free(pcRaw);
  if (NULL == pstDoc)
  {
    DM_LOG_WARN("config json corrupt, using defaults");
    return DM_SUCCESS;
  }

  pstRoot = yyjson_doc_get_root(pstDoc);
  if ((NULL != pstRoot) && yyjson_is_obj(pstRoot))
  {
    yw_cfg_init_defaults(&stTmp, pcDefaultModelDir);
    if ((DM_SUCCESS == yw__cfg_parse_doc(pstRoot, &stTmp)) &&
        (DM_SUCCESS == yw_cfg_validate(&stTmp)))
    {
      *pstOut = stTmp;
    }
    else
    {
      DM_LOG_WARN("config values invalid, using defaults");
    }
    yw_cfg_wipe(&stTmp);
  }
  yyjson_doc_free(pstDoc);
  return DM_SUCCESS;
}

int yw_cfg_save(dm_in const char *pcPath, dm_in const yw_cfg_st *pstCfg)
{
  yyjson_alc stAlc;
  yyjson_mut_doc *pstDoc = NULL;
  yyjson_mut_val *pstRoot = NULL;
  yyjson_mut_val *pstHk = NULL;
  char *pcJson = NULL;
  size_t uJsonLen = 0u;
  int iRc = DM_SUCCESS;

  if ((NULL == pcPath) || ('\0' == pcPath[0]) || (NULL == pstCfg))
  {
    return DM_INVALID;
  }
  iRc = yw_cfg_validate(pstCfg);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }

  yw_yyjson_alc_init(&stAlc, YW_MEM_TAG_CFG);
  pstDoc = yyjson_mut_doc_new(&stAlc);
  if (NULL == pstDoc)
  {
    return DM_ALLOC;
  }
  pstRoot = yyjson_mut_obj(pstDoc);
  pstHk = yyjson_mut_obj(pstDoc);
  if ((NULL == pstRoot) || (NULL == pstHk))
  {
    yyjson_mut_doc_free(pstDoc);
    return DM_ALLOC;
  }
  yyjson_mut_doc_set_root(pstDoc, pstRoot);

  (void)yyjson_mut_obj_add_uint(pstDoc, pstRoot, "version", pstCfg->u32Version);
  (void)yyjson_mut_obj_add_uint(pstDoc, pstRoot, "init_lang", pstCfg->u8InitLang);
  (void)yyjson_mut_obj_add_uint(pstDoc, pstRoot, "voice_lang", (uint64)pstCfg->u8VoiceLang);
  (void)yyjson_mut_obj_add_uint(pstDoc, pstRoot, "idle_unload_min", pstCfg->u16IdleUnloadMin);
  (void)yyjson_mut_obj_add_bool(pstDoc, pstRoot, "voice_enabled",
                                (DM_TRUE == pstCfg->bVoiceEnabled));
  (void)yyjson_mut_obj_add_bool(pstDoc, pstRoot, "voice_float_btn",
                                (DM_TRUE == pstCfg->bVoiceFloatBtn));
  (void)yyjson_mut_obj_add_str(pstDoc, pstRoot, "voice_mic_device", pstCfg->acVoiceMicDevice);
  (void)yyjson_mut_obj_add_str(pstDoc, pstRoot, "model_dir", pstCfg->acModelDir);
  if ('\0' != pstCfg->acAsrModel[0])
  {
    (void)yyjson_mut_obj_add_str(pstDoc, pstRoot, "asr_model", pstCfg->acAsrModel);
  }
  if ('\0' != pstCfg->acAsrProvider[0])
  {
    (void)yyjson_mut_obj_add_str(pstDoc, pstRoot, "asr_provider", pstCfg->acAsrProvider);
  }
  if (pstCfg->u16AsrThreads > 0u)
  {
    (void)yyjson_mut_obj_add_uint(pstDoc, pstRoot, "asr_threads", pstCfg->u16AsrThreads);
  }
  (void)yyjson_mut_obj_add_uint(pstDoc, pstRoot, "last_update_check_sec",
                                pstCfg->u64LastUpdateCheckSec);

  (void)yyjson_mut_obj_add_uint(pstDoc, pstHk, "kind", pstCfg->stVoiceHotkey.u8Kind);
  (void)yyjson_mut_obj_add_uint(pstDoc, pstHk, "allow_double_tap",
                                pstCfg->stVoiceHotkey.u8AllowDoubleTap);
  (void)yyjson_mut_obj_add_uint(pstDoc, pstHk, "hold_min_ms", pstCfg->stVoiceHotkey.u16HoldMinMs);
  (void)yyjson_mut_obj_add_uint(pstDoc, pstHk, "double_tap_ms",
                                pstCfg->stVoiceHotkey.u16DoubleTapMs);
  (void)yyjson_mut_obj_add_uint(pstDoc, pstHk, "keycode", pstCfg->stVoiceHotkey.u16Keycode);
  (void)yyjson_mut_obj_add_uint(pstDoc, pstHk, "mod_mask", pstCfg->stVoiceHotkey.u32ModMask);
  (void)yyjson_mut_obj_add_val(pstDoc, pstRoot, "voice_hotkey", pstHk);

  (void)yyjson_mut_obj_add_bool(pstDoc, pstRoot, "share_enabled",
                                (DM_TRUE == pstCfg->bShareEnabled));
  (void)yyjson_mut_obj_add_bool(pstDoc, pstRoot, "share_km_enabled",
                                (DM_TRUE == pstCfg->bShareKmEnabled));
  (void)yyjson_mut_obj_add_bool(pstDoc, pstRoot, "share_take_back",
                                (DM_TRUE == pstCfg->bShareTakeBack));
  (void)yyjson_mut_obj_add_bool(pstDoc, pstRoot, "share_edge_guard",
                                (DM_TRUE == pstCfg->bShareEdgeGuard));
  (void)yyjson_mut_obj_add_str(pstDoc, pstRoot, "share_recv_dir", pstCfg->acShareRecvDir);
  (void)yyjson_mut_obj_add_uint(pstDoc, pstRoot, "share_port", pstCfg->u16SharePort);
  (void)yyjson_mut_obj_add_bool(pstDoc, pstRoot, "cap_enabled", (DM_TRUE == pstCfg->bCapEnabled));
  (void)yyjson_mut_obj_add_str(pstDoc, pstRoot, "cap_hotkey", pstCfg->acCapHotkey);
  (void)yyjson_mut_obj_add_str(pstDoc, pstRoot, "cap_save_dir", pstCfg->acCapSaveDir);
  (void)yyjson_mut_obj_add_bool(pstDoc, pstRoot, "sys_caps_no_delay",
                                (DM_TRUE == pstCfg->bSysCapsNoDelay));
  (void)yyjson_mut_obj_add_bool(pstDoc, pstRoot, "sys_autostart",
                                (DM_TRUE == pstCfg->bSysAutostart));

  pcJson = yyjson_mut_write_opts(pstDoc, YYJSON_WRITE_PRETTY, &stAlc, &uJsonLen, NULL);
  yyjson_mut_doc_free(pstDoc);
  if (NULL == pcJson)
  {
    return DM_ALLOC;
  }
  iRc = dm_fs_write_atomic(pcPath, pcJson, uJsonLen, YW__CFG_FILE_MODE);
  yw_plat_secure_zero(pcJson, uJsonLen);
  dm_free_tag(pcJson);
  return iRc;
}

static bool_t yw__cfg_read_p2_file(dm_in const char *pcPath, dm_in const char *pcDefaultModelDir,
                                   dm_out yw_cfg_st *pstOut)
{
  char *pcRaw = NULL;
  size_t uLen = 0u;
  yyjson_alc stAlc;
  yyjson_doc *pstDoc = NULL;
  yyjson_val *pstRoot = NULL;
  yw_cfg_st stTmp;
  bool_t bLoaded = DM_FALSE;

  if (DM_SUCCESS != dm_fs_read_file(pcPath, YW__CFG_FILE_MAX, &pcRaw, &uLen))
  {
    return DM_FALSE;
  }
  yw_yyjson_alc_init(&stAlc, YW_MEM_TAG_CFG);
  pstDoc = yyjson_read_opts(pcRaw, uLen, 0u, &stAlc, NULL);
  yw_plat_secure_zero(pcRaw, uLen);
  dm_free(pcRaw);
  if (NULL == pstDoc)
  {
    DM_LOG_WARN("tools config json corrupt (%s), using defaults", pcPath);
    return DM_FALSE;
  }
  pstRoot = yyjson_doc_get_root(pstDoc);
  if ((NULL != pstRoot) && yyjson_is_obj(pstRoot))
  {
    yyjson_val *pstVer = yyjson_obj_get(pstRoot, "version");
    yw_cfg_init_defaults(&stTmp, pcDefaultModelDir);
    if ((NULL != pstVer) && yyjson_is_uint(pstVer))
    {
      stTmp.u32Version = (uint32)yyjson_get_uint(pstVer);
    }
    if ((DM_SUCCESS == yw__cfg_parse_p2(pstRoot, &stTmp)) &&
        (DM_SUCCESS == yw__cfg_validate_p2(&stTmp)))
    {
      *pstOut = stTmp;
      bLoaded = DM_TRUE;
    }
    else
    {
      DM_LOG_WARN("tools config p2 values invalid (%s), using defaults", pcPath);
    }
    yw_cfg_wipe(&stTmp);
  }
  yyjson_doc_free(pstDoc);
  return bLoaded;
}

int yw_cfg_save_tools(dm_in const char *pcToolsPath, dm_in const yw_cfg_st *pstCfg)
{
  yyjson_alc stAlc;
  yyjson_mut_doc *pstDoc = NULL;
  yyjson_mut_val *pstRoot = NULL;
  char *pcJson = NULL;
  size_t uJsonLen = 0u;
  int iRc = DM_SUCCESS;

  if ((NULL == pcToolsPath) || ('\0' == pcToolsPath[0]) || (NULL == pstCfg))
  {
    return DM_INVALID;
  }
  iRc = yw__cfg_validate_p2(pstCfg);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }

  yw_yyjson_alc_init(&stAlc, YW_MEM_TAG_CFG);
  pstDoc = yyjson_mut_doc_new(&stAlc);
  if (NULL == pstDoc)
  {
    return DM_ALLOC;
  }
  pstRoot = yyjson_mut_obj(pstDoc);
  if (NULL == pstRoot)
  {
    yyjson_mut_doc_free(pstDoc);
    return DM_ALLOC;
  }
  yyjson_mut_doc_set_root(pstDoc, pstRoot);

  (void)yyjson_mut_obj_add_uint(pstDoc, pstRoot, "version", pstCfg->u32Version);
  (void)yyjson_mut_obj_add_bool(pstDoc, pstRoot, "share_enabled",
                                (DM_TRUE == pstCfg->bShareEnabled));
  (void)yyjson_mut_obj_add_bool(pstDoc, pstRoot, "share_km_enabled",
                                (DM_TRUE == pstCfg->bShareKmEnabled));
  (void)yyjson_mut_obj_add_bool(pstDoc, pstRoot, "share_take_back",
                                (DM_TRUE == pstCfg->bShareTakeBack));
  (void)yyjson_mut_obj_add_bool(pstDoc, pstRoot, "share_edge_guard",
                                (DM_TRUE == pstCfg->bShareEdgeGuard));
  (void)yyjson_mut_obj_add_str(pstDoc, pstRoot, "share_recv_dir", pstCfg->acShareRecvDir);
  (void)yyjson_mut_obj_add_uint(pstDoc, pstRoot, "share_port", pstCfg->u16SharePort);
  (void)yyjson_mut_obj_add_bool(pstDoc, pstRoot, "cap_enabled", (DM_TRUE == pstCfg->bCapEnabled));
  (void)yyjson_mut_obj_add_str(pstDoc, pstRoot, "cap_hotkey", pstCfg->acCapHotkey);
  (void)yyjson_mut_obj_add_str(pstDoc, pstRoot, "cap_save_dir", pstCfg->acCapSaveDir);
  (void)yyjson_mut_obj_add_bool(pstDoc, pstRoot, "sys_caps_no_delay",
                                (DM_TRUE == pstCfg->bSysCapsNoDelay));
  (void)yyjson_mut_obj_add_bool(pstDoc, pstRoot, "sys_autostart",
                                (DM_TRUE == pstCfg->bSysAutostart));

  pcJson = yyjson_mut_write_opts(pstDoc, YYJSON_WRITE_PRETTY, &stAlc, &uJsonLen, NULL);
  yyjson_mut_doc_free(pstDoc);
  if (NULL == pcJson)
  {
    return DM_ALLOC;
  }
  iRc = dm_fs_write_atomic(pcToolsPath, pcJson, uJsonLen, YW__CFG_FILE_MODE);
  yw_plat_secure_zero(pcJson, uJsonLen);
  dm_free_tag(pcJson);
  return iRc;
}

int yw_cfg_load_tools(dm_in const char *pcToolsPath, dm_in const char *pcLegacyCfgPath,
                      dm_in const char *pcDefaultModelDir, dm_out yw_cfg_st *pstOut)
{
  dm_fs_st stStat;
  bool_t bToolsExists = DM_FALSE;

  if ((NULL == pcToolsPath) || ('\0' == pcToolsPath[0]) || (NULL == pstOut))
  {
    return DM_INVALID;
  }
  yw_cfg_init_defaults(pstOut, pcDefaultModelDir);

  memset(&stStat, 0, sizeof(stStat));
  if (0 == dm_fs_stat(NULL, &stStat, pcToolsPath, NULL))
  {
    bToolsExists = DM_TRUE;
  }
  dm_fs_req_cleanup(&stStat);

  if (DM_TRUE == bToolsExists)
  {
    (void)yw__cfg_read_p2_file(pcToolsPath, pcDefaultModelDir, pstOut);
    return DM_SUCCESS;
  }

  /* 首次启动独立工具配置不存在：仅只读迁移旧 config.json 中的 P2 字段，绝不修改旧 config.json */
  if ((NULL != pcLegacyCfgPath) && ('\0' != pcLegacyCfgPath[0]))
  {
    if (DM_TRUE == yw__cfg_read_p2_file(pcLegacyCfgPath, pcDefaultModelDir, pstOut))
    {
      DM_LOG_INFO("migrated P2 settings read-only from legacy config to %s", pcToolsPath);
    }
  }
  (void)yw_cfg_save_tools(pcToolsPath, pstOut);
  return DM_SUCCESS;
}

/* ==================== 语音自定义热键 12B 大端编解码与校验 ==================== */

static int yw__hotkey_is_allowed_single_mod(dm_in uint16 u16Key)
{
  return ((YW_KEY_LALT == u16Key) || (YW_KEY_RALT == u16Key) || (YW_KEY_LCTRL == u16Key) ||
          (YW_KEY_RCTRL == u16Key) || (YW_KEY_LMETA == u16Key) || (YW_KEY_RMETA == u16Key) ||
          (YW_KEY_FN == u16Key))
             ? 1
             : 0;
}

static int yw__hotkey_is_combo_main_key(dm_in uint16 u16Key)
{
  if ((u16Key >= YW_KEY_LSHIFT) && (u16Key <= YW_KEY_FN))
  {
    return 0;
  }
  if ((u16Key >= YW_KEY_F1) && (u16Key <= YW_KEY_F24))
  {
    return 1;
  }
  if ((u16Key >= YW_KEY_SPACE) && (u16Key <= 0x007Eu))
  {
    return 1;
  }
  if ((YW_KEY_BACKSPACE == u16Key) || (YW_KEY_TAB == u16Key) || (YW_KEY_ENTER == u16Key))
  {
    return 1;
  }
  return 0;
}

void yw_hotkey_init_default(dm_out yw_hotkey_st *pstOut)
{
  if (NULL == pstOut)
  {
    return;
  }
  memset(pstOut, 0, sizeof(*pstOut));
  pstOut->u8Kind = (uint8)YW_HK_SINGLE_MOD;
  pstOut->u8AllowDoubleTap = 1u;
  pstOut->u16HoldMinMs = YW_HK_HOLD_DEFAULT;
  pstOut->u16DoubleTapMs = YW_HK_DTAP_DEFAULT;
  pstOut->u16Keycode = YW_KEY_RALT;
  pstOut->u32ModMask = 0u;
  return;
}

int yw_hotkey_validate(dm_in const yw_hotkey_st *pstHk)
{
  if ((NULL == pstHk) || (pstHk->u8AllowDoubleTap > 1u) ||
      (pstHk->u16HoldMinMs < YW_HK_HOLD_MIN_LOW) || (pstHk->u16HoldMinMs > YW_HK_HOLD_MIN_HIGH) ||
      (pstHk->u16DoubleTapMs < YW_HK_DTAP_MIN_LOW) || (pstHk->u16DoubleTapMs > YW_HK_DTAP_MIN_HIGH))
  {
    return YW_ERR_HOTKEY_INVALID;
  }
  switch (pstHk->u8Kind)
  {
  case YW_HK_SINGLE_MOD:
    if ((0u != pstHk->u32ModMask) || (!yw__hotkey_is_allowed_single_mod(pstHk->u16Keycode)))
    {
      return YW_ERR_HOTKEY_INVALID;
    }
    return DM_SUCCESS;

  case YW_HK_FKEY:
    if ((0u != pstHk->u32ModMask) || (pstHk->u16Keycode < YW_KEY_F1) ||
        (pstHk->u16Keycode > YW_KEY_F24))
    {
      return YW_ERR_HOTKEY_INVALID;
    }
    return DM_SUCCESS;

  case YW_HK_COMBO:
    if ((0u == pstHk->u32ModMask) || (0u != (pstHk->u32ModMask & ~YW_MOD_ALL_MASK)) ||
        (!yw__hotkey_is_combo_main_key(pstHk->u16Keycode)))
    {
      return YW_ERR_HOTKEY_INVALID;
    }
    return DM_SUCCESS;

  default:
    return YW_ERR_HOTKEY_INVALID;
  }
}

int yw_hotkey_encode(dm_in const yw_hotkey_st *pstHk, dm_out uint8 au8Out[YW_HK_BLOB_SIZE])
{
  int iRc = DM_SUCCESS;

  if ((NULL == pstHk) || (NULL == au8Out))
  {
    return DM_INVALID;
  }
  iRc = yw_hotkey_validate(pstHk);
  if (DM_SUCCESS != iRc)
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
  return DM_SUCCESS;
}

int yw_hotkey_decode(dm_in const uint8 au8In[YW_HK_BLOB_SIZE], dm_out yw_hotkey_st *pstOut)
{
  yw_hotkey_st stTmp;
  int iRc = DM_SUCCESS;

  if ((NULL == au8In) || (NULL == pstOut))
  {
    return DM_INVALID;
  }
  memset(&stTmp, 0, sizeof(stTmp));
  stTmp.u8Kind = au8In[0];
  stTmp.u8AllowDoubleTap = au8In[1];
  stTmp.u16HoldMinMs = (uint16)(((uint32)au8In[2] << 8u) | (uint32)au8In[3]);
  stTmp.u16DoubleTapMs = (uint16)(((uint32)au8In[4] << 8u) | (uint32)au8In[5]);
  stTmp.u16Keycode = (uint16)(((uint32)au8In[6] << 8u) | (uint32)au8In[7]);
  stTmp.u32ModMask = ((uint32)au8In[8] << 24u) | ((uint32)au8In[9] << 16u) |
                     ((uint32)au8In[10] << 8u) | (uint32)au8In[11];
  iRc = yw_hotkey_validate(&stTmp);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }
  *pstOut = stTmp;
  return DM_SUCCESS;
}

/* ==================== 显式词库元数据原子读写 ==================== */

void yw_dict_meta_init_default(dm_out yw_dict_meta_st *pstOut)
{
  if (NULL == pstOut)
  {
    return;
  }
  memset(pstOut, 0, sizeof(*pstOut));
  pstOut->eKind = YW_DICT_COMPACT;
  pstOut->u32VocabApprox = YW_DICT_COMPACT_VOCAB_DEFAULT;
  (void)snprintf(pstOut->acSchemaID, sizeof(pstOut->acSchemaID), "%s", "yiwei");
  (void)snprintf(pstOut->acUserDict, sizeof(pstOut->acUserDict), "%s", "pinyin_simp");
  return;
}

int yw_dict_meta_load(dm_in const char *pcPath, dm_out yw_dict_meta_st *pstOut)
{
  char *pcRaw = NULL;
  size_t uLen = 0u;
  yyjson_alc stAlc;
  yyjson_doc *pstDoc = NULL;
  yyjson_val *pstRoot = NULL;
  yyjson_val *pstV = NULL;
  int iRc = DM_SUCCESS;

  if ((NULL == pcPath) || ('\0' == pcPath[0]) || (NULL == pstOut))
  {
    return DM_INVALID;
  }
  yw_dict_meta_init_default(pstOut);
  iRc = dm_fs_read_file(pcPath, YW__DICT_META_MAX, &pcRaw, &uLen);
  if (DM_NOT_FOUND == iRc)
  {
    return DM_SUCCESS;
  }
  if (DM_SUCCESS != iRc)
  {
    DM_LOG_WARN("dict_meta read failed (%d), falling back to compact", iRc);
    return DM_SUCCESS;
  }
  yw_yyjson_alc_init(&stAlc, YW_MEM_TAG_CFG);
  pstDoc = yyjson_read_opts(pcRaw, uLen, 0u, &stAlc, NULL);
  dm_free(pcRaw);
  if (NULL == pstDoc)
  {
    DM_LOG_WARN("dict_meta json corrupt, falling back to compact");
    return DM_SUCCESS;
  }
  pstRoot = yyjson_doc_get_root(pstDoc);
  if ((NULL == pstRoot) || (!yyjson_is_obj(pstRoot)))
  {
    yyjson_doc_free(pstDoc);
    return DM_SUCCESS;
  }
  pstV = yyjson_obj_get(pstRoot, "dict_kind");
  if ((NULL != pstV) && yyjson_is_str(pstV))
  {
    const char *pcKind = yyjson_get_str(pstV);
    if ((NULL != pcKind) && (0 == strcmp(pcKind, "large")))
    {
      pstOut->eKind = YW_DICT_LARGE;
    }
    else if ((NULL != pcKind) && (0 == strcmp(pcKind, "compact")))
    {
      pstOut->eKind = YW_DICT_COMPACT;
    }
  }
  pstV = yyjson_obj_get(pstRoot, "vocab_approx");
  if ((NULL != pstV) && yyjson_is_uint(pstV))
  {
    pstOut->u32VocabApprox = (uint32)yyjson_get_uint(pstV);
  }
  pstV = yyjson_obj_get(pstRoot, "deployed_at_unix");
  if ((NULL != pstV) && yyjson_is_uint(pstV))
  {
    pstOut->u64DeployedAt = (uint64)yyjson_get_uint(pstV);
  }
  pstV = yyjson_obj_get(pstRoot, "schema_id");
  if ((NULL != pstV) && yyjson_is_str(pstV) && ('\0' != yyjson_get_str(pstV)[0]))
  {
    (void)snprintf(pstOut->acSchemaID, sizeof(pstOut->acSchemaID), "%s", yyjson_get_str(pstV));
  }
  pstV = yyjson_obj_get(pstRoot, "user_dict");
  if ((NULL != pstV) && yyjson_is_str(pstV) && ('\0' != yyjson_get_str(pstV)[0]))
  {
    (void)snprintf(pstOut->acUserDict, sizeof(pstOut->acUserDict), "%s", yyjson_get_str(pstV));
  }
  pstV = yyjson_obj_get(pstRoot, "fingerprint");
  if ((NULL != pstV) && yyjson_is_str(pstV))
  {
    (void)snprintf(pstOut->acFingerprint, sizeof(pstOut->acFingerprint), "%s",
                   yyjson_get_str(pstV));
  }
  yyjson_doc_free(pstDoc);
  return DM_SUCCESS;
}

int yw_dict_meta_save(dm_in const char *pcPath, dm_in const yw_dict_meta_st *pstMeta)
{
  yyjson_alc stAlc;
  yyjson_mut_doc *pstDoc = NULL;
  yyjson_mut_val *pstRoot = NULL;
  char *pcJson = NULL;
  size_t uJsonLen = 0u;
  const char *pcKind = NULL;
  int iRc = DM_SUCCESS;

  if ((NULL == pcPath) || ('\0' == pcPath[0]) || (NULL == pstMeta) ||
      ((YW_DICT_COMPACT != pstMeta->eKind) && (YW_DICT_LARGE != pstMeta->eKind)))
  {
    return DM_INVALID;
  }
  pcKind = (YW_DICT_LARGE == pstMeta->eKind) ? "large" : "compact";
  yw_yyjson_alc_init(&stAlc, YW_MEM_TAG_CFG);
  pstDoc = yyjson_mut_doc_new(&stAlc);
  if (NULL == pstDoc)
  {
    return DM_ALLOC;
  }
  pstRoot = yyjson_mut_obj(pstDoc);
  if (NULL == pstRoot)
  {
    yyjson_mut_doc_free(pstDoc);
    return DM_ALLOC;
  }
  yyjson_mut_doc_set_root(pstDoc, pstRoot);
  (void)yyjson_mut_obj_add_uint(pstDoc, pstRoot, "schema_version", 1u);
  (void)yyjson_mut_obj_add_str(pstDoc, pstRoot, "dict_kind", pcKind);
  (void)yyjson_mut_obj_add_str(pstDoc, pstRoot, "schema_id",
                               ('\0' != pstMeta->acSchemaID[0]) ? pstMeta->acSchemaID : "yiwei");
  (void)yyjson_mut_obj_add_str(pstDoc, pstRoot, "user_dict",
                               ('\0' != pstMeta->acUserDict[0]) ? pstMeta->acUserDict
                                                                : "pinyin_simp");
  (void)yyjson_mut_obj_add_uint(pstDoc, pstRoot, "vocab_approx", pstMeta->u32VocabApprox);
  (void)yyjson_mut_obj_add_uint(pstDoc, pstRoot, "deployed_at_unix", pstMeta->u64DeployedAt);
  (void)yyjson_mut_obj_add_str(pstDoc, pstRoot, "fingerprint", pstMeta->acFingerprint);
  pcJson = yyjson_mut_write_opts(pstDoc, YYJSON_WRITE_PRETTY, &stAlc, &uJsonLen, NULL);
  yyjson_mut_doc_free(pstDoc);
  if (NULL == pcJson)
  {
    return DM_ALLOC;
  }
  iRc = dm_fs_write_atomic(pcPath, pcJson, uJsonLen, YW__DICT_META_MODE);
  dm_free_tag(pcJson);
  return iRc;
}
