/**
 ******************************************************************************
 * @file    yw_shell_p1.h
 * @brief   三端极薄外壳共用 P1 协议 12B 热键校验/编解码与 TLV DTO 编解码（纯 C11，0 dm_static/OS
 * 依赖）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_SHELL_P1_H
#define YW_SHELL_P1_H

#include "yw_err.h"
#include "yw_ipc_proto.h"
#include <dm/tlv.h>
#include <dm/type.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* ==================== 12B 语音热键跨端统一常量与结构体 ==================== */
#define YW_SHELL_HK_SINGLE_MOD 1u
#define YW_SHELL_HK_FKEY 2u
#define YW_SHELL_HK_COMBO 3u

#define YW_SHELL_HK_HOLD_MIN_LOW 150u
#define YW_SHELL_HK_HOLD_MIN_HIGH 600u
#define YW_SHELL_HK_HOLD_DEFAULT 250u

#define YW_SHELL_HK_DTAP_MIN_LOW 200u
#define YW_SHELL_HK_DTAP_MIN_HIGH 600u
#define YW_SHELL_HK_DTAP_DEFAULT 350u

#define YW_SHELL_KEY_SPACE 0x0020u
#define YW_SHELL_KEY_LSHIFT 0xE001u
#define YW_SHELL_KEY_RSHIFT 0xE002u
#define YW_SHELL_KEY_CAPSLOCK 0xE003u
#define YW_SHELL_KEY_LALT 0xE004u
#define YW_SHELL_KEY_RALT 0xE005u
#define YW_SHELL_KEY_LCTRL 0xE006u
#define YW_SHELL_KEY_RCTRL 0xE007u
#define YW_SHELL_KEY_LMETA 0xE008u
#define YW_SHELL_KEY_RMETA 0xE009u
#define YW_SHELL_KEY_FN 0xE00Au
#define YW_SHELL_KEY_F1 0xE101u
#define YW_SHELL_KEY_F24 0xE118u

#define YW_SHELL_MOD_SHIFT (1u << 0u)
#define YW_SHELL_MOD_CTRL (1u << 1u)
#define YW_SHELL_MOD_ALT (1u << 2u)
#define YW_SHELL_MOD_META (1u << 3u)
#define YW_SHELL_MOD_ALL_MASK                                                                      \
  (YW_SHELL_MOD_SHIFT | YW_SHELL_MOD_CTRL | YW_SHELL_MOD_ALT | YW_SHELL_MOD_META)

#define YW_SHELL_P1_HOTWORD_MAX YW_IPC_HOTWORD_MAX
#define YW_SHELL_P1_VOICE_TEXT_CAP 8193u

typedef struct yw_shell_hotkey
{
  uint8 u8Kind;
  uint8 u8AllowDoubleTap;
  uint16 u16HoldMinMs;
  uint16 u16DoubleTapMs;
  uint16 u16Keycode;
  uint32 u32ModMask;
} yw_shell_hotkey_st;

void yw_shell_hotkey_init_default(dm_out yw_shell_hotkey_st *pstHk);
int yw_shell_hotkey_validate(dm_in const yw_shell_hotkey_st *pstHk);
int yw_shell_hotkey_encode(dm_in const yw_shell_hotkey_st *pstHk, dm_out uint8 au8Out[12]);
int yw_shell_hotkey_decode(dm_in const uint8 au8In[12], dm_out yw_shell_hotkey_st *pstOut);
size_t yw_shell_hotkey_format_utf8(dm_in const yw_shell_hotkey_st *pstHk, dm_in uint8 u8ClientOs,
                                   dm_out char *pcOut, dm_in size_t uCap);

/* ==================== P1 公共 DTO 结构体 ==================== */
typedef struct yw_shell_p1_cand_page
{
  uint8 u8Handled;
  uint8 u8ClearCand;
  uint8 u8Count;
  uint8 u8FocusIdx;
  uint32 u32PageGen;
  char acCommit[4096];
  char acPreedit[256];
  char aacCand[YW_IPC_CAND_MAX][128];
  uint8 au8Kind[YW_IPC_CAND_MAX];
  uint8 u8Lang;
} yw_shell_p1_cand_page_st;

typedef struct yw_shell_p1_mod_resp
{
  uint8 u8Lang;
  uint8 u8ShowCapsule;
  uint8 u8CandClear;
  uint64 u64StateSeq;
  char acCommit[256];
} yw_shell_p1_mod_resp_st;

typedef struct yw_shell_p1_lang_ev
{
  uint8 u8Lang;
  uint8 u8ShowCapsule;
  uint64 u64StateSeq;
  uint64 u64SessionID;
} yw_shell_p1_lang_ev_st;

typedef struct yw_shell_p1_voice_ev
{
  uint64 u64UtterID;
  uint32 u32SegSeq;
  uint64 u64FocusedSessionID;
  uint8 u8State;
  uint8 u8AudioLevel;
  int32 i32WarnCode;
  char acRawText[YW_SHELL_P1_VOICE_TEXT_CAP];
  char acFinalText[YW_SHELL_P1_VOICE_TEXT_CAP];
} yw_shell_p1_voice_ev_st;

typedef struct yw_shell_p1_model_item
{
  char acModelID[64];
  uint8 u8State;
  uint64 u64DoneBytes;
  uint64 u64TotalBytes;
  int32 i32ErrCode;
  char acErrMsg[256];
} yw_shell_p1_model_item_st;

typedef struct yw_shell_p1_updater_info
{
  uint8 u8State;
  char acRemoteVer[32];
  char acNotes[512];
  uint64 u64DoneBytes;
  uint64 u64TotalBytes;
  uint64 u64LastCheckUnix;
  int32 i32ErrCode;
} yw_shell_p1_updater_info_st;

typedef struct yw_shell_p1_snapshot
{
  uint64 u64StateSeq;
  uint8 u8Lang;
  uint8 u8DictKind;
  uint8 u8InMaint;
  uint32 u32VocabApprox;
  uint32 u32CfgVer;
  uint8 u8VoiceLang;
  uint8 u8VoiceEnabled;
  uint8 u8VoiceFloatBtn;
  char acVoiceMicDev[128];
  char acAsrModel[64];
  yw_shell_hotkey_st stHotkey;
  uint16 u16IdleMin;
  char acModelDir[512];
  uint8 u8VoiceState;
  uint32 u32ModelCount;
  yw_shell_p1_model_item_st astModels[YW_IPC_MODEL_MAX];
  uint8 u8UpdState;
  char acUpdVer[32];
  char acUpdNotes[512];
  uint64 u64UpdDoneBytes;
  uint64 u64UpdTotalBytes;
  uint64 u64UpdLastCheck;
  int32 i32UpdErrCode;
} yw_shell_p1_snapshot_st;

typedef struct yw_shell_p1_hotword_list
{
  uint32 u32Ver;
  uint32 u32ManualCnt;
  uint32 u32AutoCnt;
  uint32 u32WordCount;
  char aacWords[YW_SHELL_P1_HOTWORD_MAX][64];
} yw_shell_p1_hotword_list_st;

typedef struct yw_shell_p1_hotword_ev
{
  uint32 u32Ver;
  uint32 u32ManualCnt;
  uint32 u32AutoCnt;
} yw_shell_p1_hotword_ev_st;

typedef struct yw_shell_p1_dict_ev
{
  uint8 u8DictKind;
  uint8 u8InMaint;
  uint32 u32VocabApprox;
} yw_shell_p1_dict_ev_st;

typedef struct yw_shell_p1_audio_dev
{
  char acName[128];
  uint8 u8IsDefault;
} yw_shell_p1_audio_dev_st;

typedef struct yw_shell_p1_audio_dev_list
{
  uint32 u32Count;
  yw_shell_p1_audio_dev_st astDevs[YW_IPC_AUDIO_DEV_MAX];
} yw_shell_p1_audio_dev_list_st;

/* ==================== P1 请求 TLV 编码 ==================== */

size_t yw_shell_p1_enc_tlv_u8(dm_out uint8 *pu8Buf, dm_in size_t uCap, dm_in uint16 u16Tag,
                              dm_in uint8 u8Val);
size_t yw_shell_p1_enc_tlv_u16(dm_out uint8 *pu8Buf, dm_in size_t uCap, dm_in uint16 u16Tag,
                               dm_in uint16 u16Val);
size_t yw_shell_p1_enc_tlv_str(dm_out uint8 *pu8Buf, dm_in size_t uCap, dm_in uint16 u16Tag,
                               dm_in const char *pcStr);
size_t yw_shell_p1_enc_tlv_bytes(dm_out uint8 *pu8Buf, dm_in size_t uCap, dm_in uint16 u16Tag,
                                 dm_in const uint8 *pu8Val, dm_in size_t uLen);

size_t yw_shell_p1_enc_sync_snapshot(dm_out uint8 *pu8Buf, dm_in size_t uCap,
                                     dm_in uint8 u8ClientOs, dm_in uint8 u8ClientRole,
                                     dm_in uint64 u64SessionID);
size_t yw_shell_p1_enc_key_event(dm_out uint8 *pu8Buf, dm_in size_t uCap, dm_in uint64 u64SessionID,
                                 dm_in uint32 u32Keycode, dm_in uint32 u32Mods, dm_in uint8 u8IsUp,
                                 dm_in uint8 u8SecureField);
size_t yw_shell_p1_enc_mod_event(dm_out uint8 *pu8Buf, dm_in size_t uCap, dm_in uint64 u64SessionID,
                                 dm_in uint8 u8ModKey, dm_in uint8 u8ModAction,
                                 dm_in uint64 u64MonoMs);
size_t yw_shell_p1_enc_select_cand(dm_out uint8 *pu8Buf, dm_in size_t uCap,
                                   dm_in uint64 u64SessionID, dm_in uint8 u8CandIdx,
                                   dm_in uint32 u32PageGen);
size_t yw_shell_p1_enc_focus_changed(dm_out uint8 *pu8Buf, dm_in size_t uCap,
                                     dm_in uint64 u64SessionID, dm_in uint8 u8FocusGain,
                                     dm_in uint8 u8SecureField);
size_t yw_shell_p1_enc_set_lang(dm_out uint8 *pu8Buf, dm_in size_t uCap, dm_in uint64 u64SessionID,
                                dm_in uint8 u8Lang, dm_in uint8 u8ShowCapsule);
size_t yw_shell_p1_enc_voice_start_ctx(dm_out uint8 *pu8Buf, dm_in size_t uCap,
                                       dm_in uint64 u64SessionID, dm_in uint8 u8TriggerMode,
                                       dm_in uint8 u8SecureField, dm_in const char *const *ppcTerms,
                                       dm_in size_t uTermCnt);
size_t yw_shell_p1_enc_voice_utter(dm_out uint8 *pu8Buf, dm_in size_t uCap,
                                   dm_in uint64 u64SessionID, dm_in uint64 u64UtterID);
size_t yw_shell_p1_enc_model_id(dm_out uint8 *pu8Buf, dm_in size_t uCap,
                                dm_in const char *pcModelID, dm_in int bWithMirror,
                                dm_in uint8 u8MirrorIdx);
size_t yw_shell_p1_enc_word(dm_out uint8 *pu8Buf, dm_in size_t uCap, dm_in const char *pcWord);

/* ==================== 单字段 TLV 查找（1=命中，0=缺省，-1=格式异常） ==================== */
int yw_shell_p1_find_u8(dm_in const uint8 *pu8Buf, dm_in size_t uLen, dm_in uint16 u16Tag,
                        dm_out uint8 *pu8Out);
int yw_shell_p1_find_u64(dm_in const uint8 *pu8Buf, dm_in size_t uLen, dm_in uint16 u16Tag,
                         dm_out uint64 *pu64Out);
int yw_shell_p1_find_utf8(dm_in const uint8 *pu8Buf, dm_in size_t uLen, dm_in uint16 u16Tag,
                          dm_out char *pcOut, dm_in size_t uCap);

/* ==================== P1 响应/广播统一 TLV 解码（0=成功，-1=格式异常） ==================== */
int yw_shell_p1_decode_cand_page(dm_in const uint8 *pu8Buf, dm_in size_t uLen,
                                 dm_out yw_shell_p1_cand_page_st *pstOut);
int yw_shell_p1_decode_mod_resp(dm_in const uint8 *pu8Buf, dm_in size_t uLen,
                                dm_out yw_shell_p1_mod_resp_st *pstOut);
int yw_shell_p1_decode_lang_ev(dm_in const uint8 *pu8Buf, dm_in size_t uLen,
                               dm_out yw_shell_p1_lang_ev_st *pstOut);
int yw_shell_p1_decode_voice_ev(dm_in const uint8 *pu8Buf, dm_in size_t uLen,
                                dm_out yw_shell_p1_voice_ev_st *pstOut);
int yw_shell_p1_decode_model_ev(dm_in const uint8 *pu8Buf, dm_in size_t uLen,
                                dm_out yw_shell_p1_model_item_st *pstOut);
int yw_shell_p1_decode_updater_info(dm_in const uint8 *pu8Buf, dm_in size_t uLen,
                                    dm_out yw_shell_p1_updater_info_st *pstOut);
int yw_shell_p1_decode_snapshot(dm_in const uint8 *pu8Buf, dm_in size_t uLen,
                                dm_io yw_shell_p1_snapshot_st *pstSnap);
int yw_shell_p1_decode_hotword_list(dm_in const uint8 *pu8Buf, dm_in size_t uLen,
                                    dm_out yw_shell_p1_hotword_list_st *pstOut);
int yw_shell_p1_decode_hotword_ev(dm_in const uint8 *pu8Buf, dm_in size_t uLen,
                                  dm_out yw_shell_p1_hotword_ev_st *pstOut);
int yw_shell_p1_decode_dict_ev(dm_in const uint8 *pu8Buf, dm_in size_t uLen,
                               dm_out yw_shell_p1_dict_ev_st *pstOut);
int yw_shell_p1_decode_audio_devs(dm_in const uint8 *pu8Buf, dm_in size_t uLen,
                                  dm_out yw_shell_p1_audio_dev_list_st *pstOut);

/* ==================== 本地离线 ASR 模型偏好唯一真相源解析 ==================== */
typedef enum yw_shell_asr_model_pref
{
  YW_SHELL_ASR_PREF_AUTO = 0,
  YW_SHELL_ASR_PREF_QWEN3 = 1,
  YW_SHELL_ASR_PREF_SENSEVOICE = 2
} yw_shell_asr_model_pref_et;

yw_shell_asr_model_pref_et yw_shell_p1_parse_asr_model_pref(dm_in const char *pcPref);

#ifdef __cplusplus
}
#endif

#endif /* YW_SHELL_P1_H */
