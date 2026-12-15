/**
 ******************************************************************************
 * @file    yw_asr_internal.h
 * @brief   ASR 父进程服务与 --voice-worker 子进程共享的内部协议与辅助声明。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_ASR_INTERNAL_H
#define YW_ASR_INTERNAL_H

#include "yw_asr_svc.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define YW__ASR_PATH_CAP 512u
#define YW__ASR_HW_CAP 1024u
#define YW__ASR_VW_MAGIC 0x59575657u /* "YWVW" */
#define YW__ASR_VW_OP_PREWARM 1u
#define YW__ASR_VW_OP_TRANSCRIBE 2u
#define YW__ASR_VW_OP_SHUTDOWN 3u
#define YW__ASR_VW_FLAG_PARTIAL 0x01u /* bit 0: 1=预览局部段, 0=定稿段 */
#define YW__ASR_VW_LANG_SHIFT 1u      /* bit 1..2: 0=Auto, 1=ZH, 2=EN */
#define YW__ASR_VW_LANG_MASK 0x06u
#define YW__ASR_VW_REQ_HDR_LEN 20u
#define YW__ASR_VW_RESP_HDR_LEN 12u
#define YW__ASR_VW_MAX_SAMPLES ((uint32)YW_AUDIO_MAX_SAMPLES)
#define YW__ASR_VW_MAX_HW_BYTES 4096u
#define YW__ASR_VW_MAX_TEXT_BYTES ((uint32)YW_ASR_TEXT_MAX)

static inline void yw__asr_put_u32(dm_out uint8 *pu8Dst, dm_in uint32 u32Val)
{
  pu8Dst[0] = (uint8)(u32Val & 0xFFu);
  pu8Dst[1] = (uint8)((u32Val >> 8u) & 0xFFu);
  pu8Dst[2] = (uint8)((u32Val >> 16u) & 0xFFu);
  pu8Dst[3] = (uint8)((u32Val >> 24u) & 0xFFu);
  return;
}

static inline uint32 yw__asr_get_u32(dm_in const uint8 *pu8Src)
{
  return ((uint32)pu8Src[0]) | ((uint32)pu8Src[1] << 8u) | ((uint32)pu8Src[2] << 16u) |
         ((uint32)pu8Src[3] << 24u);
}

static inline uint32 yw__asr_vw_pack_flags(dm_in bool_t bPartial, dm_in uint8 u8VoiceLang)
{
  uint32 u32F = (DM_TRUE == bPartial) ? YW__ASR_VW_FLAG_PARTIAL : 0u;
  uint32 u32L = (u8VoiceLang <= 2u) ? (uint32)u8VoiceLang : 0u;

  return u32F | ((u32L << YW__ASR_VW_LANG_SHIFT) & YW__ASR_VW_LANG_MASK);
}

static inline uint8 yw__asr_vw_unpack_lang(dm_in uint32 u32Flags)
{
  uint8 u8L = (uint8)((u32Flags & YW__ASR_VW_LANG_MASK) >> YW__ASR_VW_LANG_SHIFT);

  return (u8L <= 2u) ? u8L : 0u;
}

int yw__asr_has_voice_energy(dm_in const yw_pcm_buf_st *pstPcm);
int yw__asr_strip_special_tags(dm_io char *pcText);

#ifdef __cplusplus
}
#endif

#endif /* YW_ASR_INTERNAL_H */
