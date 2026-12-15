/**
 ******************************************************************************
 * @file    yw_sc_ctrl.c
 * @brief   配置、专名热词、模型管理与自动更新统一控制面 IPC 场景实现（0x0301..0x0505）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define DM_LOG_MOD "yiwei.sc.ctrl"
#include "yw_sc_ctrl.h"
#include "yw_sc_util.h"
#include "../common/yw_str_util.h"
#include "../proto/yw_ipc_proto.h"
#include "../service/yw_audio_cap.h"
#include <dm.h>
#include <dm/link.h>
#include <dm/log.h>
#include <dm/mem.h>
#include <dm/tlv.h>

#include <string.h> /* memcpy / memset / strcmp / strlen / strncmp */

#define YW__CTRL_PATH_MAX 512u
#define YW__CTRL_HOTWORD_MAX_CP 32u

typedef struct yw__ctrl_model_ctx
{
  dm_conn_id_t u64ConnID;
  uint32 u32ReqID;
  char acModelID[64];
} yw__ctrl_model_ctx_st;

typedef struct yw__ctrl_route
{
  uint16 u16Op;
  int (*pfHandler)(dm_io void *pvArg);
} yw__ctrl_route_st;

struct yw_sc_ctrl
{
  char acCfgPath[YW__CTRL_PATH_MAX];
  char acDictMetaPath[YW__CTRL_PATH_MAX];
  yw_cfg_st *pstCfg;
  yw_dict_meta_st *pstDictMeta;
  yw_hotword_t *pstHotword;
  yw_dict_kind_changed_cb pfOnDictChanged;
  void *pvDictUser;
  yw_cfg_changed_cb pfOnCfgChanged;
  void *pvCfgUser;
  yw_manifest_t *pstManifest;
  yw_asr_svc_t *pstAsr;
  yw_updater_t *pstUpdater;

  char (*paacManualWords)[128];
  uint32 u32ManualCount;
  uint32 u32HotwordVer;
};

static yw_sc_ctrl_t *g_pstActiveCtrl = NULL;

/* ==================== 公共 TLV 编解码与回包/广播辅助 ==================== */

static void yw__ctrl_publish_tlv(dm_in uint16 u16Topic, dm_in const dm_tlv_wr_st *pstWr)
{
  if (dm_tlv_wr_ok(pstWr))
  {
    (void)dm_link_publish(u16Topic, pstWr->pu8Buf, (uint32)dm_tlv_wr_len(pstWr));
  }
  return;
}

static int yw__ctrl_read_single_cstr(dm_in const dm_link_msg_st *pstMsg, dm_in uint16 u16Tag,
                                     dm_out char *pcOut, dm_in size_t uCap)
{
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  bool_t bFound = DM_FALSE;
  int iNext = 0;

  memset(pcOut, 0, uCap);
  dm_tlv_rd_init(&stRd, pstMsg->pu8Data, (size_t)pstMsg->u32Len);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    if (u16Tag == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_cstr(&stItem, pcOut, uCap))
      {
        return DM_INVALID;
      }
      bFound = DM_TRUE;
    }
  }
  return ((iNext < 0) || (DM_FALSE == bFound)) ? DM_INVALID : DM_SUCCESS;
}

/* ==================== Settings & Hotword (0x0401..0x0405) ==================== */

static int yw__ctrl_validate_hotword(dm_in const char *pcWord)
{
  const uint8 *pu8P = NULL;
  uint32 u32Cp = 0u;

  if ((NULL == pcWord) || ('\0' == pcWord[0]))
  {
    return YW_ERR_HOTWORD_LIMIT;
  }
  for (pu8P = (const uint8 *)pcWord; 0u != *pu8P; pu8P++)
  {
    if ((*pu8P < 0x20u) || (0x7Fu == *pu8P))
    {
      return YW_ERR_HOTWORD_LIMIT;
    }
    if (0x80u != (*pu8P & 0xC0u))
    {
      u32Cp++;
      if (u32Cp > YW__CTRL_HOTWORD_MAX_CP)
      {
        return YW_ERR_HOTWORD_LIMIT;
      }
    }
  }
  return DM_SUCCESS;
}

static void yw__ctrl_encode_cfg_tlvs(dm_in const yw_cfg_st *pstCfg, dm_io dm_tlv_wr_st *pstWr)
{
  uint8 au8Hk[12];

  (void)dm_tlv_put_u32(pstWr, YW_T_CFG_VER, pstCfg->u32Version);
  (void)dm_tlv_put_u8(pstWr, YW_T_VOICE_ENABLED, (DM_TRUE == pstCfg->bVoiceEnabled) ? 1u : 0u);
  if (DM_SUCCESS == yw_hotkey_encode(&pstCfg->stVoiceHotkey, au8Hk))
  {
    (void)dm_tlv_put_bytes(pstWr, YW_T_HOTKEY_BLOB, au8Hk, 12u);
  }
  (void)dm_tlv_put_u16(pstWr, YW_T_IDLE_MIN, pstCfg->u16IdleUnloadMin);
  (void)dm_tlv_put_str(pstWr, YW_T_MODEL_DIR, pstCfg->acModelDir);
  (void)dm_tlv_put_u8(pstWr, YW_T_VOICE_LANG, pstCfg->u8VoiceLang);
  (void)dm_tlv_put_str(pstWr, YW_T_VOICE_MIC_DEV, pstCfg->acVoiceMicDevice);
  (void)dm_tlv_put_u8(pstWr, YW_T_VOICE_FLOAT_BTN, (DM_TRUE == pstCfg->bVoiceFloatBtn) ? 1u : 0u);
  (void)dm_tlv_put_str(pstWr, YW_T_ASR_MODEL, pstCfg->acAsrModel);
  return;
}

static int yw__ctrl_on_settings_get_all(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_ctrl_t *pstSc = g_pstActiveCtrl;
  uint8 au8Buf[2048];
  dm_tlv_wr_st stWr;

  if ((NULL == pstSc) || (NULL == pstMsg))
  {
    return DM_INVALID;
  }
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  yw__ctrl_encode_cfg_tlvs(pstSc->pstCfg, &stWr);
  if (NULL != pstSc->pstDictMeta)
  {
    (void)dm_tlv_put_u8(&stWr, YW_T_DICT_KIND, (uint8)pstSc->pstDictMeta->eKind);
    (void)dm_tlv_put_u32(&stWr, YW_T_VOCAB_APPROX, pstSc->pstDictMeta->u32VocabApprox);
  }
  yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, DM_SUCCESS, &stWr);
  return DM_SUCCESS;
}

static bool_t yw__ctrl_str_ieq(dm_in const char *pcA, dm_in const char *pcB)
{
  size_t uI = 0u;

  if ((NULL == pcA) || (NULL == pcB))
  {
    return DM_FALSE;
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
      return DM_FALSE;
    }
    uI++;
  }
  return (pcA[uI] == pcB[uI]) ? DM_TRUE : DM_FALSE;
}

static int yw__ctrl_normalize_asr_model(dm_in const char *pcRaw, dm_out char acOut[64])
{
  if ((NULL == pcRaw) || (NULL == acOut))
  {
    return DM_INVALID;
  }
  if (('\0' == pcRaw[0]) || (DM_TRUE == yw__ctrl_str_ieq(pcRaw, "auto")))
  {
    acOut[0] = '\0';
    return DM_SUCCESS;
  }
  if ((DM_TRUE == yw__ctrl_str_ieq(pcRaw, "qwen3")) ||
      (DM_TRUE == yw__ctrl_str_ieq(pcRaw, "qwen3-asr")) ||
      (DM_TRUE == yw__ctrl_str_ieq(pcRaw, YW_ASR_MANIFEST_MODEL_ID)) ||
      (DM_TRUE == yw__ctrl_str_ieq(pcRaw, YW_ASR_QWEN3_DIR_NAME)))
  {
    yw_str_copy(acOut, 64u, "qwen3");
    return DM_SUCCESS;
  }
  if ((DM_TRUE == yw__ctrl_str_ieq(pcRaw, "sensevoice")) ||
      (DM_TRUE == yw__ctrl_str_ieq(pcRaw, "sensevoice-small")) ||
      (DM_TRUE == yw__ctrl_str_ieq(pcRaw, YW_ASR_SENSEVOICE_DIR_NAME)))
  {
    yw_str_copy(acOut, 64u, "sensevoice");
    return DM_SUCCESS;
  }
  return DM_INVALID;
}

static bool_t yw__ctrl_subop_valid(dm_in uint16 u16SubOp)
{
  return ((YW_SUBOP_SETTINGS_HOTKEY == u16SubOp) || (YW_SUBOP_SETTINGS_IDLE_MIN == u16SubOp) ||
          (YW_SUBOP_SETTINGS_MODEL_DIR == u16SubOp) || (YW_SUBOP_SETTINGS_DICT_MODE == u16SubOp) ||
          (YW_SUBOP_SETTINGS_VOICE_ENABLED == u16SubOp) ||
          (YW_SUBOP_SETTINGS_VOICE_LANG == u16SubOp) || (YW_SUBOP_SETTINGS_VOICE_MIC == u16SubOp) ||
          (YW_SUBOP_SETTINGS_VOICE_FLOAT_BTN == u16SubOp) ||
          (YW_SUBOP_SETTINGS_ASR_MODEL == u16SubOp))
             ? DM_TRUE
             : DM_FALSE;
}

static int yw__ctrl_apply_subop(dm_in uint16 u16SubOp, dm_in const dm_tlv_item_st *pstItem,
                                dm_io yw_cfg_st *pstNext, dm_io yw_dict_kind_et *peDictKind,
                                dm_out bool_t *pbMatched)
{
  uint8 u8Val = 0u;
  uint16 u16Val = 0u;

  if ((YW_SUBOP_SETTINGS_HOTKEY == u16SubOp) && (YW_T_HOTKEY_BLOB == pstItem->u16Tag))
  {
    if (YW_IPC_HOTKEY_BLOB_LEN != pstItem->u32Len)
    {
      return YW_ERR_HOTKEY_INVALID;
    }
    *pbMatched = DM_TRUE;
    return yw_hotkey_decode(pstItem->pu8Val, &pstNext->stVoiceHotkey);
  }
  if ((YW_SUBOP_SETTINGS_IDLE_MIN == u16SubOp) && (YW_T_IDLE_MIN == pstItem->u16Tag))
  {
    if (1 != dm_tlv_as_u16(pstItem, &u16Val))
    {
      return DM_INVALID;
    }
    pstNext->u16IdleUnloadMin = u16Val;
    *pbMatched = DM_TRUE;
    return DM_SUCCESS;
  }
  if ((YW_SUBOP_SETTINGS_MODEL_DIR == u16SubOp) && (YW_T_MODEL_DIR == pstItem->u16Tag))
  {
    if ((1 != dm_tlv_as_cstr(pstItem, pstNext->acModelDir, sizeof(pstNext->acModelDir))) ||
        ('\0' == pstNext->acModelDir[0]))
    {
      return DM_INVALID;
    }
    *pbMatched = DM_TRUE;
    return DM_SUCCESS;
  }
  if ((YW_SUBOP_SETTINGS_DICT_MODE == u16SubOp) && (YW_T_DICT_KIND == pstItem->u16Tag))
  {
    if ((1 != dm_tlv_as_u8(pstItem, &u8Val)) ||
        ((u8Val != (uint8)YW_DICT_COMPACT) && (u8Val != (uint8)YW_DICT_LARGE)))
    {
      return DM_INVALID;
    }
    *peDictKind = (yw_dict_kind_et)u8Val;
    *pbMatched = DM_TRUE;
    return DM_SUCCESS;
  }
  if ((YW_SUBOP_SETTINGS_VOICE_ENABLED == u16SubOp) && (YW_T_VOICE_ENABLED == pstItem->u16Tag))
  {
    if (1 != dm_tlv_as_u8(pstItem, &u8Val))
    {
      return DM_INVALID;
    }
    pstNext->bVoiceEnabled = (0u != u8Val) ? DM_TRUE : DM_FALSE;
    *pbMatched = DM_TRUE;
    return DM_SUCCESS;
  }
  if ((YW_SUBOP_SETTINGS_VOICE_LANG == u16SubOp) && (YW_T_VOICE_LANG == pstItem->u16Tag))
  {
    if ((1 != dm_tlv_as_u8(pstItem, &u8Val)) || (u8Val > YW_VOICE_LANG_EN))
    {
      return DM_INVALID;
    }
    pstNext->u8VoiceLang = u8Val;
    *pbMatched = DM_TRUE;
    return DM_SUCCESS;
  }
  if ((YW_SUBOP_SETTINGS_VOICE_MIC == u16SubOp) && (YW_T_VOICE_MIC_DEV == pstItem->u16Tag))
  {
    if (1 != dm_tlv_as_cstr(pstItem, pstNext->acVoiceMicDevice, sizeof(pstNext->acVoiceMicDevice)))
    {
      return DM_INVALID;
    }
    *pbMatched = DM_TRUE;
    return DM_SUCCESS;
  }
  if ((YW_SUBOP_SETTINGS_VOICE_FLOAT_BTN == u16SubOp) && (YW_T_VOICE_FLOAT_BTN == pstItem->u16Tag))
  {
    if (1 != dm_tlv_as_u8(pstItem, &u8Val))
    {
      return DM_INVALID;
    }
    pstNext->bVoiceFloatBtn = (0u != u8Val) ? DM_TRUE : DM_FALSE;
    *pbMatched = DM_TRUE;
    return DM_SUCCESS;
  }
  if ((YW_SUBOP_SETTINGS_ASR_MODEL == u16SubOp) && (YW_T_ASR_MODEL == pstItem->u16Tag))
  {
    char acRaw[64];
    if (1 != dm_tlv_as_cstr(pstItem, acRaw, sizeof(acRaw)))
    {
      return DM_INVALID;
    }
    if (DM_SUCCESS != yw__ctrl_normalize_asr_model(acRaw, pstNext->acAsrModel))
    {
      return DM_INVALID;
    }
    *pbMatched = DM_TRUE;
    return DM_SUCCESS;
  }
  return DM_SUCCESS;
}

static int yw__ctrl_commit_dict_mode(dm_io yw_sc_ctrl_t *pstSc, dm_in yw_dict_kind_et eDictKind)
{
  uint8 au8Buf[128];
  dm_tlv_wr_st stWr;
  int iRc = DM_SUCCESS;

  if (NULL != pstSc->pstDictMeta)
  {
    yw_dict_kind_et eOld = pstSc->pstDictMeta->eKind;
    pstSc->pstDictMeta->eKind = eDictKind;
    iRc = yw_dict_meta_save(pstSc->acDictMetaPath, pstSc->pstDictMeta);
    if (DM_SUCCESS != iRc)
    {
      pstSc->pstDictMeta->eKind = eOld;
      return iRc;
    }
  }
  if (NULL != pstSc->pfOnDictChanged)
  {
    pstSc->pfOnDictChanged(eDictKind, pstSc->pvDictUser);
  }
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u8(&stWr, YW_T_DICT_KIND, (uint8)eDictKind);
  (void)dm_tlv_put_u8(&stWr, YW_T_IN_MAINT, 0u);
  (void)dm_tlv_put_u32(&stWr, YW_T_VOCAB_APPROX,
                       (NULL != pstSc->pstDictMeta) ? pstSc->pstDictMeta->u32VocabApprox : 0u);
  yw__ctrl_publish_tlv(YW_TOPIC_DICT_MODE_CHANGED, &stWr);
  return DM_SUCCESS;
}

static int yw__ctrl_on_settings_update(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_ctrl_t *pstSc = g_pstActiveCtrl;
  yw_cfg_st stNext;
  yw_dict_kind_et eDictKind = YW_DICT_COMPACT;
  bool_t bMatched = DM_FALSE;
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  uint8 au8Buf[2048];
  dm_tlv_wr_st stWr;
  int iNext = 0;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSc) || (NULL == pstMsg))
  {
    return DM_INVALID;
  }
  if (DM_FALSE == yw__ctrl_subop_valid(pstMsg->u16SubID))
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }
  stNext = *pstSc->pstCfg;
  if (NULL != pstSc->pstDictMeta)
  {
    eDictKind = pstSc->pstDictMeta->eKind;
  }
  dm_tlv_rd_init(&stRd, pstMsg->pu8Data, (size_t)pstMsg->u32Len);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    iRc = yw__ctrl_apply_subop(pstMsg->u16SubID, &stItem, &stNext, &eDictKind, &bMatched);
    if (DM_SUCCESS != iRc)
    {
      yw_cfg_wipe(&stNext);
      (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, iRc, NULL, 0u);
      return DM_SUCCESS;
    }
  }
  if ((iNext < 0) || (DM_FALSE == bMatched))
  {
    yw_cfg_wipe(&stNext);
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }
  if (YW_SUBOP_SETTINGS_DICT_MODE == pstMsg->u16SubID)
  {
    iRc = yw__ctrl_commit_dict_mode(pstSc, eDictKind);
  }
  else
  {
    iRc = yw_cfg_validate(&stNext);
    if (DM_SUCCESS == iRc)
    {
      stNext.u32Version++;
      iRc = yw_cfg_save(pstSc->acCfgPath, &stNext);
    }
    if (DM_SUCCESS == iRc)
    {
      yw_cfg_wipe(pstSc->pstCfg);
      *pstSc->pstCfg = stNext;
      if (NULL != pstSc->pfOnCfgChanged)
      {
        pstSc->pfOnCfgChanged(pstMsg->u16SubID, pstSc->pstCfg, pstSc->pvCfgUser);
      }
      dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
      yw__ctrl_encode_cfg_tlvs(pstSc->pstCfg, &stWr);
      yw__ctrl_publish_tlv(YW_TOPIC_CONFIG_CHANGED, &stWr);
    }
  }
  yw_cfg_wipe(&stNext);
  if (DM_SUCCESS != iRc)
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, iRc, NULL, 0u);
    return DM_SUCCESS;
  }
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u32(&stWr, YW_T_CFG_VER, pstSc->pstCfg->u32Version);
  yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, DM_SUCCESS, &stWr);
  return DM_SUCCESS;
}

static void yw__ctrl_hotword_stats(dm_in const yw_sc_ctrl_t *pstSc, dm_out uint32 *pu32Ver,
                                   dm_out uint32 *pu32Man, dm_out uint32 *pu32Auto)
{
  *pu32Ver =
      (NULL != pstSc->pstHotword) ? yw_hotword_version(pstSc->pstHotword) : pstSc->u32HotwordVer;
  *pu32Man = (NULL != pstSc->pstHotword) ? yw_hotword_manual_count(pstSc->pstHotword)
                                         : pstSc->u32ManualCount;
  if (NULL != pu32Auto)
  {
    *pu32Auto = (NULL != pstSc->pstHotword) ? yw_hotword_auto_count(pstSc->pstHotword) : 0u;
  }
  return;
}

static void yw__ctrl_publish_hotword(dm_in const yw_sc_ctrl_t *pstSc)
{
  uint8 au8Buf[64];
  dm_tlv_wr_st stWr;
  uint32 u32Ver = 0u;
  uint32 u32Man = 0u;
  uint32 u32Auto = 0u;

  yw__ctrl_hotword_stats(pstSc, &u32Ver, &u32Man, &u32Auto);
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u32(&stWr, YW_T_HOTWORD_VER, u32Ver);
  (void)dm_tlv_put_u32(&stWr, YW_T_MANUAL_CNT, u32Man);
  (void)dm_tlv_put_u32(&stWr, YW_T_AUTO_CNT, u32Auto);
  yw__ctrl_publish_tlv(YW_TOPIC_HOTWORD_CHANGED, &stWr);
  return;
}

static void yw__ctrl_reply_hotword_meta(dm_in dm_conn_id_t u64ConnID, dm_in uint32 u32ReqID,
                                        dm_in const yw_sc_ctrl_t *pstSc)
{
  uint8 au8Buf[64];
  dm_tlv_wr_st stWr;
  uint32 u32Ver = 0u;
  uint32 u32Man = 0u;

  yw__ctrl_hotword_stats(pstSc, &u32Ver, &u32Man, NULL);
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u32(&stWr, YW_T_HOTWORD_VER, u32Ver);
  (void)dm_tlv_put_u32(&stWr, YW_T_MANUAL_CNT, u32Man);
  yw_sc_reply_tlv(u64ConnID, u32ReqID, DM_SUCCESS, &stWr);
  return;
}

static int yw__ctrl_on_hotword_list(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_ctrl_t *pstSc = g_pstActiveCtrl;
  size_t uNeed = 64u;
  uint8 *pu8Buf = NULL;
  dm_tlv_wr_st stWr;
  uint32 u32ManCnt = 0u;
  uint32 u32AutoCnt = 0u;
  uint32 u32Ver = 0u;
  uint32 u32I = 0u;

  if ((NULL == pstSc) || (NULL == pstMsg))
  {
    return DM_INVALID;
  }
  yw__ctrl_hotword_stats(pstSc, &u32Ver, &u32ManCnt, &u32AutoCnt);
  for (u32I = 0u; u32I < u32ManCnt; u32I++)
  {
    const char *pcWord = (NULL != pstSc->pstHotword) ? yw_hotword_manual_at(pstSc->pstHotword, u32I)
                                                     : pstSc->paacManualWords[u32I];
    if (NULL != pcWord)
    {
      uNeed += DM_TLV_HEAD + strlen(pcWord);
    }
  }
  if (uNeed > YW_IPC_PAYLOAD_MAX_DEFAULT)
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_OVERFLOW, NULL, 0u);
    return DM_SUCCESS;
  }
  pu8Buf = (uint8 *)dm_malloc_tag(uNeed, DM_MEM_TAG_SCENARIO);
  if (NULL == pu8Buf)
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_ALLOC, NULL, 0u);
    return DM_SUCCESS;
  }
  dm_tlv_wr_init(&stWr, pu8Buf, uNeed);
  (void)dm_tlv_put_u32(&stWr, YW_T_HOTWORD_VER, u32Ver);
  (void)dm_tlv_put_u32(&stWr, YW_T_MANUAL_CNT, u32ManCnt);
  (void)dm_tlv_put_u32(&stWr, YW_T_AUTO_CNT, u32AutoCnt);
  for (u32I = 0u; u32I < u32ManCnt; u32I++)
  {
    const char *pcWord = (NULL != pstSc->pstHotword) ? yw_hotword_manual_at(pstSc->pstHotword, u32I)
                                                     : pstSc->paacManualWords[u32I];
    if (NULL != pcWord)
    {
      (void)dm_tlv_put_str(&stWr, YW_T_WORD_UTF8, pcWord);
    }
  }
  yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, DM_SUCCESS, &stWr);
  dm_free_tag(pu8Buf);
  return DM_SUCCESS;
}

static int yw__ctrl_on_hotword_upsert(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_ctrl_t *pstSc = g_pstActiveCtrl;
  char acWord[128];
  uint32 u32I = 0u;

  if ((NULL == pstSc) || (NULL == pstMsg))
  {
    return DM_INVALID;
  }
  if (DM_SUCCESS != yw__ctrl_read_single_cstr(pstMsg, YW_T_WORD_UTF8, acWord, sizeof(acWord)))
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }
  if (NULL != pstSc->pstHotword)
  {
    uint32 u32OldVer = yw_hotword_version(pstSc->pstHotword);
    uint32 u32NewVer = u32OldVer;
    int iRc = yw_hotword_upsert(pstSc->pstHotword, acWord, &u32NewVer);
    if (DM_SUCCESS != iRc)
    {
      (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, (int32)iRc, NULL, 0u);
      return DM_SUCCESS;
    }
    if (u32NewVer != u32OldVer)
    {
      yw__ctrl_publish_hotword(pstSc);
    }
    yw__ctrl_reply_hotword_meta(pstMsg->u64ConnID, pstMsg->u32Seq, pstSc);
    return DM_SUCCESS;
  }
  if (DM_SUCCESS != yw__ctrl_validate_hotword(acWord))
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, YW_ERR_HOTWORD_LIMIT, NULL, 0u);
    return DM_SUCCESS;
  }
  for (u32I = 0u; u32I < pstSc->u32ManualCount; u32I++)
  {
    if (0 == strcmp(pstSc->paacManualWords[u32I], acWord))
    {
      yw__ctrl_reply_hotword_meta(pstMsg->u64ConnID, pstMsg->u32Seq, pstSc);
      return DM_SUCCESS;
    }
  }
  if (pstSc->u32ManualCount >= YW_IPC_HOTWORD_MAX)
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, YW_ERR_HOTWORD_LIMIT, NULL, 0u);
    return DM_SUCCESS;
  }
  yw_str_copy(pstSc->paacManualWords[pstSc->u32ManualCount], 128u, acWord);
  pstSc->u32ManualCount++;
  pstSc->u32HotwordVer++;
  yw__ctrl_publish_hotword(pstSc);
  yw__ctrl_reply_hotword_meta(pstMsg->u64ConnID, pstMsg->u32Seq, pstSc);
  return DM_SUCCESS;
}

static int yw__ctrl_on_hotword_delete(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_ctrl_t *pstSc = g_pstActiveCtrl;
  char acWord[128];
  uint32 u32I = 0u;

  if ((NULL == pstSc) || (NULL == pstMsg))
  {
    return DM_INVALID;
  }
  if (DM_SUCCESS != yw__ctrl_read_single_cstr(pstMsg, YW_T_WORD_UTF8, acWord, sizeof(acWord)))
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }
  if (NULL != pstSc->pstHotword)
  {
    uint32 u32NewVer = 0u;
    int iRc = yw_hotword_delete(pstSc->pstHotword, acWord, &u32NewVer);
    if (DM_SUCCESS == iRc)
    {
      yw__ctrl_publish_hotword(pstSc);
    }
    else if (DM_NOT_FOUND != iRc)
    {
      (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, (int32)iRc, NULL, 0u);
      return DM_SUCCESS;
    }
    yw__ctrl_reply_hotword_meta(pstMsg->u64ConnID, pstMsg->u32Seq, pstSc);
    return DM_SUCCESS;
  }
  for (u32I = 0u; u32I < pstSc->u32ManualCount; u32I++)
  {
    if (0 == strcmp(pstSc->paacManualWords[u32I], acWord))
    {
      uint32 u32Last = pstSc->u32ManualCount - 1u;
      if (u32I != u32Last)
      {
        memcpy(pstSc->paacManualWords[u32I], pstSc->paacManualWords[u32Last], 128u);
      }
      pstSc->paacManualWords[u32Last][0] = '\0';
      pstSc->u32ManualCount--;
      pstSc->u32HotwordVer++;
      yw__ctrl_publish_hotword(pstSc);
      break;
    }
  }
  yw__ctrl_reply_hotword_meta(pstMsg->u64ConnID, pstMsg->u32Seq, pstSc);
  return DM_SUCCESS;
}

static int yw__ctrl_on_audio_list_devices(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_ctrl_t *pstSc = g_pstActiveCtrl;
  yw_audio_dev_info_st astDevs[YW_AUDIO_DEV_MAX];
  uint32 u32Cnt = 0u;
  uint32 u32I = 0u;
  uint8 *pu8Buf = NULL;
  dm_tlv_wr_st stWr;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSc) || (NULL == pstMsg))
  {
    return DM_INVALID;
  }
  memset(astDevs, 0, sizeof(astDevs));
  iRc = yw_audio_cap_list_devices(astDevs, YW_AUDIO_DEV_MAX, &u32Cnt);
  if (DM_SUCCESS != iRc)
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, (int32)iRc, NULL, 0u);
    return DM_SUCCESS;
  }
  pu8Buf = (uint8 *)dm_malloc_tag(8192u, DM_MEM_TAG_SCENARIO);
  if (NULL == pu8Buf)
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_ALLOC, NULL, 0u);
    return DM_SUCCESS;
  }
  dm_tlv_wr_init(&stWr, pu8Buf, 8192u);
  for (u32I = 0u; u32I < u32Cnt; u32I++)
  {
    (void)dm_tlv_put_str(&stWr, YW_T_AUDIO_DEV_NAME, astDevs[u32I].acName);
    (void)dm_tlv_put_u8(&stWr, YW_T_AUDIO_DEV_DEFAULT,
                        (DM_TRUE == astDevs[u32I].bIsDefault) ? 1u : 0u);
  }
  yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, DM_SUCCESS, &stWr);
  dm_free_tag(pu8Buf);
  return DM_SUCCESS;
}

/* ==================== Model Management (0x0301..0x0305) ==================== */

static void yw__ctrl_pub_model_state(dm_in const char *pcModelID, dm_in yw_model_state_et eState,
                                     dm_in int32 i32Err, dm_in const char *pcErrMsg)
{
  uint8 au8Buf[512];
  dm_tlv_wr_st stWr;

  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_str(&stWr, YW_T_MODEL_ID, (NULL != pcModelID) ? pcModelID : "");
  (void)dm_tlv_put_u8(&stWr, YW_T_MODEL_STATE, (uint8)eState);
  (void)dm_tlv_put_i32(&stWr, YW_T_ERR_CODE, i32Err);
  if ((NULL != pcErrMsg) && ('\0' != pcErrMsg[0]))
  {
    (void)dm_tlv_put_str(&stWr, YW_T_ERR_MSG, pcErrMsg);
  }
  yw__ctrl_publish_tlv(YW_TOPIC_MODEL_STATE, &stWr);
  return;
}

static void yw__ctrl_reply_model_state(dm_in dm_conn_id_t u64ConnID, dm_in uint32 u32ReqID,
                                       dm_in int32 i32Err, dm_in yw_model_state_et eState)
{
  uint8 au8Buf[32];
  dm_tlv_wr_st stWr;

  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u8(&stWr, YW_T_MODEL_STATE, (uint8)eState);
  yw_sc_reply_tlv(u64ConnID, u32ReqID, i32Err, &stWr);
  return;
}

static yw_model_state_et yw__ctrl_model_lookup_state(dm_in const yw_manifest_t *pstMf,
                                                     dm_in const char *pcModelID)
{
  yw_model_info_st astList[YW_MODEL_CATALOG_MAX];
  uint32 u32Cnt = 0u;
  uint32 u32I = 0u;

  if (DM_SUCCESS != yw_manifest_list(pstMf, astList, YW_MODEL_CATALOG_MAX, &u32Cnt))
  {
    return YW_MODEL_NONE;
  }
  for (u32I = 0u; u32I < u32Cnt; u32I++)
  {
    if (0 == strcmp(astList[u32I].acModelID, pcModelID))
    {
      return astList[u32I].eState;
    }
  }
  return YW_MODEL_NONE;
}

static void yw__ctrl_on_model_prog(dm_in const yw_model_info_st *pstInfo, dm_io void *pvUser)
{
  yw_sc_ctrl_t *pstSc = (yw_sc_ctrl_t *)pvUser;
  uint8 au8Buf[256];
  dm_tlv_wr_st stWr;

  if ((NULL == pstInfo) || (NULL == pstSc) || (g_pstActiveCtrl != pstSc))
  {
    return;
  }
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_str(&stWr, YW_T_MODEL_ID, pstInfo->acModelID);
  (void)dm_tlv_put_u8(&stWr, YW_T_MODEL_STATE, (uint8)pstInfo->eState);
  (void)dm_tlv_put_u64(&stWr, YW_T_DONE_BYTES, pstInfo->u64DoneBytes);
  (void)dm_tlv_put_u64(&stWr, YW_T_TOTAL_BYTES, pstInfo->u64TotalBytes);
  yw__ctrl_publish_tlv(YW_TOPIC_MODEL_PROGRESS, &stWr);
  if ((YW_MODEL_STANDBY == pstInfo->eState) || (YW_MODEL_TAMPERED == pstInfo->eState) ||
      (YW_MODEL_NONE == pstInfo->eState))
  {
    int iLastErr = yw_manifest_last_download_err(pstSc->pstManifest);
    yw__ctrl_pub_model_state(pstInfo->acModelID, pstInfo->eState, (int32)iLastErr,
                             (DM_SUCCESS != iLastErr) ? dm_errno_str(iLastErr) : NULL);
  }
  return;
}

static bool_t yw__ctrl_model_is_asr(dm_in const char *pcModelID)
{
  return ((0 == strcmp(pcModelID, "silero-vad")) ||
          (0 == strcmp(pcModelID, YW_ASR_MANIFEST_MODEL_ID)))
             ? DM_TRUE
             : DM_FALSE;
}

static yw__ctrl_model_ctx_st *yw__ctrl_alloc_model_ctx(dm_in const dm_link_msg_st *pstMsg,
                                                       dm_in const char acModelID[64])
{
  yw__ctrl_model_ctx_st *pstCtx = (yw__ctrl_model_ctx_st *)dm_calloc_tag(
      1u, sizeof(yw__ctrl_model_ctx_st), DM_MEM_TAG_SCENARIO);

  if (NULL == pstCtx)
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_ALLOC, NULL, 0u);
    return NULL;
  }
  pstCtx->u64ConnID = pstMsg->u64ConnID;
  pstCtx->u32ReqID = pstMsg->u32Seq;
  memcpy(pstCtx->acModelID, acModelID, sizeof(pstCtx->acModelID));
  return pstCtx;
}

static void yw__ctrl_on_asr_del_done(dm_in uint64 u64UtterID, dm_in int iErr,
                                     dm_in const char *pcRawText, dm_io void *pvUser)
{
  yw__ctrl_model_ctx_st *pstCtx = (yw__ctrl_model_ctx_st *)pvUser;

  (void)u64UtterID;
  (void)pcRawText;
  if (NULL == pstCtx)
  {
    return;
  }
  if (NULL != g_pstActiveCtrl)
  {
    yw_model_state_et eSt =
        yw__ctrl_model_lookup_state(g_pstActiveCtrl->pstManifest, pstCtx->acModelID);
    yw__ctrl_reply_model_state(pstCtx->u64ConnID, pstCtx->u32ReqID, (int32)iErr, eSt);
    yw__ctrl_pub_model_state(pstCtx->acModelID, eSt, (int32)iErr, NULL);
  }
  dm_free_tag(pstCtx);
  return;
}

static void yw__ctrl_on_verify_done(dm_in const char *pcModelID, dm_in int iErr,
                                    dm_in yw_model_state_et eState, dm_io void *pvUser)
{
  yw__ctrl_model_ctx_st *pstCtx = (yw__ctrl_model_ctx_st *)pvUser;

  if (NULL == pstCtx)
  {
    return;
  }
  if (NULL != g_pstActiveCtrl)
  {
    const char *pcId = (NULL != pcModelID) ? pcModelID : pstCtx->acModelID;
    yw__ctrl_reply_model_state(pstCtx->u64ConnID, pstCtx->u32ReqID, (int32)iErr, eState);
    yw__ctrl_pub_model_state(pcId, eState, (int32)iErr,
                             (DM_SUCCESS != iErr) ? dm_errno_str(iErr) : NULL);
  }
  dm_free_tag(pstCtx);
  return;
}

static int yw__ctrl_read_model_id(dm_in const dm_link_msg_st *pstMsg, dm_out char acModelID[64],
                                  dm_out uint8 *pu8MirrorOut)
{
  dm_tlv_rd_st stRd;
  dm_tlv_item_st stItem;
  bool_t bHasID = DM_FALSE;
  int iNext = 0;

  acModelID[0] = '\0';
  if (NULL != pu8MirrorOut)
  {
    *pu8MirrorOut = 0u;
  }
  dm_tlv_rd_init(&stRd, pstMsg->pu8Data, (size_t)pstMsg->u32Len);
  while (1 == (iNext = dm_tlv_next(&stRd, &stItem)))
  {
    if (YW_T_MODEL_ID == stItem.u16Tag)
    {
      if (1 != dm_tlv_as_cstr(&stItem, acModelID, 64u))
      {
        return DM_INVALID;
      }
      bHasID = DM_TRUE;
    }
    else if ((YW_T_MIRROR_IDX == stItem.u16Tag) && (NULL != pu8MirrorOut))
    {
      if (1 != dm_tlv_as_u8(&stItem, pu8MirrorOut))
      {
        return DM_INVALID;
      }
    }
  }
  return ((iNext < 0) || (DM_FALSE == bHasID) || ('\0' == acModelID[0])) ? DM_INVALID : DM_SUCCESS;
}

static int yw__ctrl_on_model_list(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_ctrl_t *pstSc = g_pstActiveCtrl;
  yw_model_info_st astList[YW_MODEL_CATALOG_MAX];
  uint32 u32Cnt = 0u;
  uint32 u32I = 0u;
  uint8 *pu8Buf = NULL;
  dm_tlv_wr_st stWr;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSc) || (NULL == pstMsg) || (NULL == pstSc->pstManifest))
  {
    return DM_INVALID;
  }
  iRc = yw_manifest_list(pstSc->pstManifest, astList, YW_MODEL_CATALOG_MAX, &u32Cnt);
  if (DM_SUCCESS != iRc)
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, (int32)iRc, NULL, 0u);
    return DM_SUCCESS;
  }
  pu8Buf = (uint8 *)dm_malloc_tag(4096u, DM_MEM_TAG_SCENARIO);
  if (NULL == pu8Buf)
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_ALLOC, NULL, 0u);
    return DM_SUCCESS;
  }
  dm_tlv_wr_init(&stWr, pu8Buf, 4096u);
  if (NULL != pstSc->pstCfg)
  {
    (void)dm_tlv_put_str(&stWr, YW_T_MODEL_DIR, pstSc->pstCfg->acModelDir);
  }
  for (u32I = 0u; u32I < u32Cnt; u32I++)
  {
    (void)dm_tlv_put_str(&stWr, YW_T_MODEL_ID, astList[u32I].acModelID);
    (void)dm_tlv_put_u8(&stWr, YW_T_MODEL_STATE, (uint8)astList[u32I].eState);
    (void)dm_tlv_put_u64(&stWr, YW_T_TOTAL_BYTES, astList[u32I].u64TotalBytes);
    (void)dm_tlv_put_u64(&stWr, YW_T_DONE_BYTES, astList[u32I].u64DoneBytes);
  }
  yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, DM_SUCCESS, &stWr);
  dm_free_tag(pu8Buf);
  return DM_SUCCESS;
}

static int yw__ctrl_on_model_download(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_ctrl_t *pstSc = g_pstActiveCtrl;
  char acModelID[64];
  uint8 u8Mirror = 0u;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSc) || (NULL == pstMsg) || (NULL == pstSc->pstManifest))
  {
    return DM_INVALID;
  }
  if (DM_SUCCESS != yw__ctrl_read_model_id(pstMsg, acModelID, &u8Mirror))
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }
  iRc = yw_manifest_download_async(pstSc->pstManifest, acModelID, u8Mirror, yw__ctrl_on_model_prog,
                                   pstSc);
  yw__ctrl_reply_model_state(pstMsg->u64ConnID, pstMsg->u32Seq, (int32)iRc,
                             yw__ctrl_model_lookup_state(pstSc->pstManifest, acModelID));
  return DM_SUCCESS;
}

static int yw__ctrl_on_model_cancel(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_ctrl_t *pstSc = g_pstActiveCtrl;
  char acModelID[64];
  int iRc = DM_SUCCESS;

  if ((NULL == pstSc) || (NULL == pstMsg) || (NULL == pstSc->pstManifest))
  {
    return DM_INVALID;
  }
  if (DM_SUCCESS != yw__ctrl_read_model_id(pstMsg, acModelID, NULL))
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }
  iRc = yw_manifest_cancel(pstSc->pstManifest, acModelID);
  yw__ctrl_reply_model_state(pstMsg->u64ConnID, pstMsg->u32Seq, (int32)iRc,
                             yw__ctrl_model_lookup_state(pstSc->pstManifest, acModelID));
  return DM_SUCCESS;
}

static int yw__ctrl_on_model_delete(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_ctrl_t *pstSc = g_pstActiveCtrl;
  char acModelID[64];
  yw__ctrl_model_ctx_st *pstCtx = NULL;
  yw_model_state_et eSt = YW_MODEL_NONE;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSc) || (NULL == pstMsg) || (NULL == pstSc->pstManifest))
  {
    return DM_INVALID;
  }
  if (DM_SUCCESS != yw__ctrl_read_model_id(pstMsg, acModelID, NULL))
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }
  /* M-02：ASR 模型删除一律走专用单 ASR 线程串行卸载后删除，0 UAF */
  if ((DM_TRUE == yw__ctrl_model_is_asr(acModelID)) && (NULL != pstSc->pstAsr))
  {
    pstCtx = yw__ctrl_alloc_model_ctx(pstMsg, acModelID);
    if (NULL == pstCtx)
    {
      return DM_SUCCESS;
    }
    iRc = yw_asr_svc_on_model_delete_async(pstSc->pstAsr, acModelID, yw__ctrl_on_asr_del_done,
                                           pstCtx);
    if (DM_SUCCESS != iRc)
    {
      dm_free_tag(pstCtx);
      (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, (int32)iRc, NULL, 0u);
    }
    return DM_SUCCESS;
  }
  iRc = yw_manifest_delete(pstSc->pstManifest, acModelID);
  eSt = yw__ctrl_model_lookup_state(pstSc->pstManifest, acModelID);
  yw__ctrl_reply_model_state(pstMsg->u64ConnID, pstMsg->u32Seq, (int32)iRc, eSt);
  yw__ctrl_pub_model_state(acModelID, eSt, (int32)iRc, NULL);
  return DM_SUCCESS;
}

static int yw__ctrl_on_model_verify_now(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_ctrl_t *pstSc = g_pstActiveCtrl;
  char acModelID[64];
  yw__ctrl_model_ctx_st *pstCtx = NULL;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSc) || (NULL == pstMsg) || (NULL == pstSc->pstManifest))
  {
    return DM_INVALID;
  }
  if (DM_SUCCESS != yw__ctrl_read_model_id(pstMsg, acModelID, NULL))
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_INVALID, NULL, 0u);
    return DM_SUCCESS;
  }
  pstCtx = yw__ctrl_alloc_model_ctx(pstMsg, acModelID);
  if (NULL == pstCtx)
  {
    return DM_SUCCESS;
  }
  iRc = yw_manifest_verify_async(pstSc->pstManifest, acModelID, yw__ctrl_on_verify_done, pstCtx);
  if (DM_SUCCESS != iRc)
  {
    dm_free_tag(pstCtx);
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, (int32)iRc, NULL, 0u);
  }
  return DM_SUCCESS;
}

/* ==================== Auto Updater (0x0501..0x0505) ==================== */

static void yw__ctrl_encode_upd_info(dm_in const yw_upd_info_st *pstInfo, dm_in bool_t bWithCheck,
                                     dm_io dm_tlv_wr_st *pstWr)
{
  (void)dm_tlv_put_u8(pstWr, YW_T_UPD_STATE, (uint8)pstInfo->eState);
  (void)dm_tlv_put_str(pstWr, YW_T_UPD_VER, pstInfo->acRemoteVer);
  if ((DM_TRUE == bWithCheck) || ('\0' != pstInfo->acNotes[0]))
  {
    (void)dm_tlv_put_str(pstWr, YW_T_UPD_NOTES, pstInfo->acNotes);
  }
  if (DM_TRUE == bWithCheck)
  {
    (void)dm_tlv_put_u64(pstWr, YW_T_UPD_LAST_CHECK, pstInfo->u64LastCheckUnix);
  }
  (void)dm_tlv_put_u64(pstWr, YW_T_DONE_BYTES, pstInfo->u64DoneBytes);
  (void)dm_tlv_put_u64(pstWr, YW_T_TOTAL_BYTES, pstInfo->u64TotalBytes);
  (void)dm_tlv_put_i32(pstWr, YW_T_ERR_CODE, pstInfo->i32ErrCode);
  return;
}

static void yw__ctrl_reply_upd_state(dm_in const yw_sc_ctrl_t *pstSc, dm_in dm_conn_id_t u64ConnID,
                                     dm_in uint32 u32ReqID, dm_in int iRc)
{
  yw_upd_info_st stInfo;
  uint8 au8Buf[32];
  dm_tlv_wr_st stWr;

  memset(&stInfo, 0, sizeof(stInfo));
  (void)yw_updater_get_info(pstSc->pstUpdater, &stInfo);
  dm_tlv_wr_init(&stWr, au8Buf, sizeof(au8Buf));
  (void)dm_tlv_put_u8(&stWr, YW_T_UPD_STATE, (uint8)stInfo.eState);
  yw_sc_reply_tlv(u64ConnID, u32ReqID, (int32)iRc, &stWr);
  return;
}

static int yw__ctrl_on_upd_get_state(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_ctrl_t *pstSc = g_pstActiveCtrl;
  yw_upd_info_st stInfo;
  uint8 *pu8Buf = NULL;
  dm_tlv_wr_st stWr;
  int iRc = DM_SUCCESS;

  if ((NULL == pstSc) || (NULL == pstMsg) || (NULL == pstSc->pstUpdater))
  {
    return DM_INVALID;
  }
  memset(&stInfo, 0, sizeof(stInfo));
  iRc = yw_updater_get_info(pstSc->pstUpdater, &stInfo);
  if (DM_SUCCESS != iRc)
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, (int32)iRc, NULL, 0u);
    return DM_SUCCESS;
  }
  pu8Buf = (uint8 *)dm_malloc_tag(3072u, DM_MEM_TAG_SCENARIO);
  if (NULL == pu8Buf)
  {
    (void)dm_link_response(pstMsg->u64ConnID, pstMsg->u32Seq, DM_ALLOC, NULL, 0u);
    return DM_SUCCESS;
  }
  dm_tlv_wr_init(&stWr, pu8Buf, 3072u);
  yw__ctrl_encode_upd_info(&stInfo, DM_TRUE, &stWr);
  yw_sc_reply_tlv(pstMsg->u64ConnID, pstMsg->u32Seq, DM_SUCCESS, &stWr);
  dm_free_tag(pu8Buf);
  return DM_SUCCESS;
}

static int yw__ctrl_on_upd_check(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_ctrl_t *pstSc = g_pstActiveCtrl;

  if ((NULL == pstSc) || (NULL == pstMsg) || (NULL == pstSc->pstUpdater))
  {
    return DM_INVALID;
  }
  yw__ctrl_reply_upd_state(pstSc, pstMsg->u64ConnID, pstMsg->u32Seq,
                           yw_updater_check_now(pstSc->pstUpdater, DM_TRUE));
  return DM_SUCCESS;
}

static int yw__ctrl_on_upd_download(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_ctrl_t *pstSc = g_pstActiveCtrl;

  if ((NULL == pstSc) || (NULL == pstMsg) || (NULL == pstSc->pstUpdater))
  {
    return DM_INVALID;
  }
  yw__ctrl_reply_upd_state(pstSc, pstMsg->u64ConnID, pstMsg->u32Seq,
                           yw_updater_download(pstSc->pstUpdater));
  return DM_SUCCESS;
}

static int yw__ctrl_on_upd_apply(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_ctrl_t *pstSc = g_pstActiveCtrl;

  if ((NULL == pstSc) || (NULL == pstMsg) || (NULL == pstSc->pstUpdater))
  {
    return DM_INVALID;
  }
  yw__ctrl_reply_upd_state(pstSc, pstMsg->u64ConnID, pstMsg->u32Seq,
                           yw_updater_prepare_apply(pstSc->pstUpdater));
  return DM_SUCCESS;
}

static int yw__ctrl_on_upd_cancel(dm_io void *pvArg)
{
  dm_link_msg_st *pstMsg = (dm_link_msg_st *)pvArg;
  yw_sc_ctrl_t *pstSc = g_pstActiveCtrl;

  if ((NULL == pstSc) || (NULL == pstMsg) || (NULL == pstSc->pstUpdater))
  {
    return DM_INVALID;
  }
  yw__ctrl_reply_upd_state(pstSc, pstMsg->u64ConnID, pstMsg->u32Seq,
                           yw_updater_cancel(pstSc->pstUpdater));
  return DM_SUCCESS;
}

/* ==================== 生命周期与表驱动路由注册 ==================== */

static const yw__ctrl_route_st g_astCtrlRoutes[] = {
    {YW_OP_SETTINGS_GET_ALL, yw__ctrl_on_settings_get_all},
    {YW_OP_SETTINGS_UPDATE, yw__ctrl_on_settings_update},
    {YW_OP_HOTWORD_LIST, yw__ctrl_on_hotword_list},
    {YW_OP_HOTWORD_UPSERT, yw__ctrl_on_hotword_upsert},
    {YW_OP_HOTWORD_DELETE, yw__ctrl_on_hotword_delete},
    {YW_OP_AUDIO_LIST_DEVICES, yw__ctrl_on_audio_list_devices},
    {YW_OP_MODEL_LIST, yw__ctrl_on_model_list},
    {YW_OP_MODEL_DOWNLOAD, yw__ctrl_on_model_download},
    {YW_OP_MODEL_CANCEL, yw__ctrl_on_model_cancel},
    {YW_OP_MODEL_DELETE, yw__ctrl_on_model_delete},
    {YW_OP_MODEL_VERIFY_NOW, yw__ctrl_on_model_verify_now},
    {YW_OP_UPDATER_GET_STATE, yw__ctrl_on_upd_get_state},
    {YW_OP_UPDATER_CHECK, yw__ctrl_on_upd_check},
    {YW_OP_UPDATER_DOWNLOAD, yw__ctrl_on_upd_download},
    {YW_OP_UPDATER_APPLY, yw__ctrl_on_upd_apply},
    {YW_OP_UPDATER_CANCEL, yw__ctrl_on_upd_cancel},
};

int yw_sc_ctrl_create(dm_in const yw_sc_ctrl_opt_st *pstOpt, dm_out yw_sc_ctrl_t **ppstOut)
{
  yw_sc_ctrl_t *pstSc = NULL;
  size_t uI = 0u;

  if ((NULL == pstOpt) || (NULL == ppstOut) || (NULL == pstOpt->pcCfgPath) ||
      (NULL == pstOpt->pstCfg))
  {
    return DM_INVALID;
  }
  *ppstOut = NULL;
  pstSc = (yw_sc_ctrl_t *)dm_calloc_tag(1u, sizeof(yw_sc_ctrl_t), DM_MEM_TAG_SCENARIO);
  if (NULL == pstSc)
  {
    return DM_ALLOC;
  }
  pstSc->paacManualWords =
      (char (*)[128])dm_calloc_tag(YW_IPC_HOTWORD_MAX, 128u, DM_MEM_TAG_SCENARIO);
  if (NULL == pstSc->paacManualWords)
  {
    dm_free_tag(pstSc);
    return DM_ALLOC;
  }
  yw_str_copy(pstSc->acCfgPath, sizeof(pstSc->acCfgPath), pstOpt->pcCfgPath);
  yw_str_copy(pstSc->acDictMetaPath, sizeof(pstSc->acDictMetaPath), pstOpt->pcDictMetaPath);
  pstSc->pstCfg = pstOpt->pstCfg;
  pstSc->pstDictMeta = pstOpt->pstDictMeta;
  pstSc->pstHotword = pstOpt->pstHotword;
  pstSc->pfOnDictChanged = pstOpt->pfOnDictChanged;
  pstSc->pvDictUser = pstOpt->pvDictUser;
  pstSc->pfOnCfgChanged = pstOpt->pfOnCfgChanged;
  pstSc->pvCfgUser = pstOpt->pvCfgUser;
  pstSc->pstManifest = pstOpt->pstManifest;
  pstSc->pstAsr = pstOpt->pstAsr;
  pstSc->pstUpdater = pstOpt->pstUpdater;
  pstSc->u32HotwordVer = 1u;

  g_pstActiveCtrl = pstSc;
  for (uI = 0u; uI < (sizeof(g_astCtrlRoutes) / sizeof(g_astCtrlRoutes[0])); uI++)
  {
    (void)dm_link_request_register(g_astCtrlRoutes[uI].u16Op, g_astCtrlRoutes[uI].pfHandler, NULL,
                                   NULL);
  }
  *ppstOut = pstSc;
  return DM_SUCCESS;
}

void yw_sc_ctrl_destroy(dm_io yw_sc_ctrl_t *pstSc)
{
  if (NULL == pstSc)
  {
    return;
  }
  if (g_pstActiveCtrl == pstSc)
  {
    g_pstActiveCtrl = NULL;
  }
  if (NULL != pstSc->paacManualWords)
  {
    dm_free_tag(pstSc->paacManualWords);
    pstSc->paacManualWords = NULL;
  }
  dm_free_tag(pstSc);
  return;
}

void yw_sc_ctrl_emit_updater_state(dm_io yw_sc_ctrl_t *pstSc, dm_in const yw_upd_info_st *pstInfo)
{
  uint8 *pu8Buf = NULL;
  dm_tlv_wr_st stWr;

  if ((NULL == pstSc) || (NULL == pstInfo))
  {
    return;
  }
  pu8Buf = (uint8 *)dm_malloc_tag(3072u, DM_MEM_TAG_SCENARIO);
  if (NULL == pu8Buf)
  {
    return;
  }
  dm_tlv_wr_init(&stWr, pu8Buf, 3072u);
  yw__ctrl_encode_upd_info(pstInfo, DM_FALSE, &stWr);
  yw__ctrl_publish_tlv(YW_TOPIC_UPDATER_STATE, &stWr);
  dm_free_tag(pu8Buf);
  return;
}
