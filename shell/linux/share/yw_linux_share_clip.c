/**
 ******************************************************************************
 * @file    yw_linux_share_clip.c
 * @brief   Linux 实时跨机剪贴板桥接实现（GTK4 GdkClipboard 事件驱动、0 轮询、防回环与文件复制粘贴）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "yw_linux_share_clip.h"
#include "yw_shell_p2.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#if !defined(YW_LINUX_SHARE_HEADLESS_TEST)
#include <gtk/gtk.h>
#endif

#define YW__CLIP_FNV64_OFFSET 14695981039346656037ULL
#define YW__CLIP_FNV64_PRIME 1099511628211ULL
#define YW__CLIP_PATH_LINE_MAX 2048u
#define YW__CLIP_URI_CHUNK_BYTES 8192u

/* ==================== 纯 C11 URI / GNOME 复制格式编解码 ==================== */

static bool_t yw__uri_is_unreserved(dm_in uint8 u8Ch)
{
  if (((u8Ch >= (uint8)'A') && (u8Ch <= (uint8)'Z')) ||
      ((u8Ch >= (uint8)'a') && (u8Ch <= (uint8)'z')) ||
      ((u8Ch >= (uint8)'0') && (u8Ch <= (uint8)'9')))
  {
    return DM_TRUE;
  }
  if (((uint8)'-' == u8Ch) || ((uint8)'.' == u8Ch) || ((uint8)'_' == u8Ch) ||
      ((uint8)'~' == u8Ch) || ((uint8)'/' == u8Ch))
  {
    return DM_TRUE;
  }
  return DM_FALSE;
}

static int yw__hex_val(dm_in char cCh)
{
  if ((cCh >= '0') && (cCh <= '9'))
  {
    return (int)(cCh - '0');
  }
  if ((cCh >= 'A') && (cCh <= 'F'))
  {
    return (int)(cCh - 'A') + 10;
  }
  if ((cCh >= 'a') && (cCh <= 'f'))
  {
    return (int)(cCh - 'a') + 10;
  }
  return -1;
}

int yw_linux_share_uri_encode_path(dm_in const char *pcPath, dm_out char *pcOut, dm_in size_t uCap)
{
  static const char s_acHex[] = "0123456789ABCDEF";
  size_t uOut = 0u;
  size_t uI = 0u;

  if ((NULL == pcPath) || ('/' != pcPath[0]) || (NULL == pcOut) || (uCap < 9u))
  {
    return -1;
  }
  memcpy(pcOut, "file://", 7u);
  uOut = 7u;
  for (uI = 0u; '\0' != pcPath[uI]; uI++)
  {
    uint8 u8B = (uint8)pcPath[uI];
    if (DM_TRUE == yw__uri_is_unreserved(u8B))
    {
      if ((uOut + 2u) > uCap)
      {
        pcOut[0] = '\0';
        return -1;
      }
      pcOut[uOut++] = (char)u8B;
    }
    else
    {
      if ((uOut + 4u) > uCap)
      {
        pcOut[0] = '\0';
        return -1;
      }
      pcOut[uOut++] = '%';
      pcOut[uOut++] = s_acHex[(u8B >> 4u) & 0x0Fu];
      pcOut[uOut++] = s_acHex[u8B & 0x0Fu];
    }
  }
  pcOut[uOut] = '\0';
  return 0;
}

static bool_t yw__ascii_starts_ci(dm_in const char *pcStr, dm_in const char *pcPrefix)
{
  size_t uI = 0u;
  for (uI = 0u; '\0' != pcPrefix[uI]; uI++)
  {
    char cA = pcStr[uI];
    char cB = pcPrefix[uI];
    if ((cA >= 'A') && (cA <= 'Z'))
    {
      cA = (char)(cA + ('a' - 'A'));
    }
    if ((cB >= 'A') && (cB <= 'Z'))
    {
      cB = (char)(cB + ('a' - 'A'));
    }
    if (cA != cB)
    {
      return DM_FALSE;
    }
  }
  return DM_TRUE;
}

int yw_linux_share_uri_decode_to_path(dm_in const char *pcUri, dm_out char *pcOut,
                                      dm_in size_t uCap)
{
  const char *pcP = NULL;
  size_t uOut = 0u;

  if ((NULL == pcUri) || (NULL == pcOut) || (uCap < 2u))
  {
    return -1;
  }
  pcOut[0] = '\0';
  if (DM_FALSE == yw__ascii_starts_ci(pcUri, "file://"))
  {
    return -1;
  }
  pcP = pcUri + 7u;
  if (DM_TRUE == yw__ascii_starts_ci(pcP, "localhost/"))
  {
    pcP += 9u;
  }
  if ('/' != *pcP)
  {
    return -1;
  }
  while (('\0' != *pcP) && ('\r' != *pcP) && ('\n' != *pcP))
  {
    char cOut = *pcP;
    if ('%' == *pcP)
    {
      int iHi = yw__hex_val(pcP[1]);
      int iLo = (iHi >= 0) ? yw__hex_val(pcP[2]) : -1;
      if ((iHi < 0) || (iLo < 0) || ((0 == iHi) && (0 == iLo)))
      {
        pcOut[0] = '\0';
        return -1;
      }
      cOut = (char)((iHi << 4) | iLo);
      pcP += 3u;
    }
    else
    {
      pcP++;
    }
    if ((uOut + 2u) > uCap)
    {
      pcOut[0] = '\0';
      return -1;
    }
    pcOut[uOut++] = cOut;
  }
  if ((0u == uOut) || ('/' != pcOut[0]))
  {
    pcOut[0] = '\0';
    return -1;
  }
  pcOut[uOut] = '\0';
  return 0;
}

typedef struct yw__uri_dst
{
  char *pcOut;
  size_t uCap;
  size_t uLen;
} yw__uri_dst_st;

static int yw__build_uri_payload(dm_in const char *pcPathsNl, dm_in size_t uPathsLen,
                                 dm_in bool_t bGnomeCopy, dm_io yw__uri_dst_st *pstDst)
{
  size_t uPos = 0u;
  size_t uOut = 0u;
  uint32 u32Cnt = 0u;

  if ((NULL == pcPathsNl) || (0u == uPathsLen) || (NULL == pstDst) || (NULL == pstDst->pcOut) ||
      (pstDst->uCap < 16u))
  {
    return -1;
  }
  pstDst->pcOut[0] = '\0';
  pstDst->uLen = 0u;
  if (DM_TRUE == bGnomeCopy)
  {
    memcpy(pstDst->pcOut, "copy\n", 5u);
    uOut = 5u;
  }
  while ((uPos < uPathsLen) && (u32Cnt < YW_LINUX_SHARE_CLIP_FILE_MAX_CNT))
  {
    char acPath[YW__CLIP_PATH_LINE_MAX];
    char acUri[YW__CLIP_PATH_LINE_MAX * 3u];
    size_t uLineStart = uPos;
    size_t uLineEnd = 0u;
    size_t uLineLen = 0u;
    size_t uUriLen = 0u;

    while ((uPos < uPathsLen) && ('\n' != pcPathsNl[uPos]))
    {
      uPos++;
    }
    uLineEnd = uPos;
    if ((uPos < uPathsLen) && ('\n' == pcPathsNl[uPos]))
    {
      uPos++;
    }
    while ((uLineEnd > uLineStart) && ('\r' == pcPathsNl[uLineEnd - 1u]))
    {
      uLineEnd--;
    }
    uLineLen = uLineEnd - uLineStart;
    if ((0u == uLineLen) || (uLineLen >= sizeof(acPath)))
    {
      continue;
    }
    memcpy(acPath, pcPathsNl + uLineStart, uLineLen);
    acPath[uLineLen] = '\0';
    if (0 != yw_linux_share_uri_encode_path(acPath, acUri, sizeof(acUri)))
    {
      continue;
    }
    uUriLen = strlen(acUri);
    if (DM_TRUE == bGnomeCopy)
    {
      size_t uSep = (u32Cnt > 0u) ? 1u : 0u;
      if ((uOut + uSep + uUriLen + 1u) > pstDst->uCap)
      {
        pstDst->pcOut[0] = '\0';
        return -1;
      }
      if (uSep > 0u)
      {
        pstDst->pcOut[uOut++] = '\n';
      }
      memcpy(pstDst->pcOut + uOut, acUri, uUriLen);
      uOut += uUriLen;
    }
    else
    {
      if ((uOut + uUriLen + 3u) > pstDst->uCap)
      {
        pstDst->pcOut[0] = '\0';
        return -1;
      }
      memcpy(pstDst->pcOut + uOut, acUri, uUriLen);
      uOut += uUriLen;
      pstDst->pcOut[uOut++] = '\r';
      pstDst->pcOut[uOut++] = '\n';
    }
    u32Cnt++;
  }
  if (0u == u32Cnt)
  {
    pstDst->pcOut[0] = '\0';
    return -1;
  }
  pstDst->pcOut[uOut] = '\0';
  pstDst->uLen = uOut;
  return 0;
}

int yw_linux_share_build_uri_list(dm_in const char *pcPathsNl, dm_in size_t uPathsLen,
                                  dm_out char *pcOut, dm_in size_t uCap, dm_out size_t *puOutLen)
{
  yw__uri_dst_st stDst = {pcOut, uCap, 0u};
  int iRc = yw__build_uri_payload(pcPathsNl, uPathsLen, DM_FALSE, &stDst);
  if (NULL != puOutLen)
  {
    *puOutLen = (0 == iRc) ? stDst.uLen : 0u;
  }
  return iRc;
}

int yw_linux_share_build_gnome_copied_files(dm_in const char *pcPathsNl, dm_in size_t uPathsLen,
                                            dm_out char *pcOut, dm_in size_t uCap,
                                            dm_out size_t *puOutLen)
{
  yw__uri_dst_st stDst = {pcOut, uCap, 0u};
  int iRc = yw__build_uri_payload(pcPathsNl, uPathsLen, DM_TRUE, &stDst);
  if (NULL != puOutLen)
  {
    *puOutLen = (0 == iRc) ? stDst.uLen : 0u;
  }
  return iRc;
}

int yw_linux_share_parse_uri_list(dm_in const char *pcUriList, dm_in size_t uLen,
                                  dm_out char *pcPathsOut, dm_in size_t uCap,
                                  dm_out uint32 *pu32CntOut)
{
  size_t uPos = 0u;
  size_t uOut = 0u;
  uint32 u32Cnt = 0u;
  bool_t bFirstLine = DM_TRUE;

  if ((NULL == pcUriList) || (0u == uLen) || (NULL == pcPathsOut) || (uCap < 2u))
  {
    return -1;
  }
  pcPathsOut[0] = '\0';
  if (NULL != pu32CntOut)
  {
    *pu32CntOut = 0u;
  }
  while ((uPos < uLen) && (u32Cnt < YW_LINUX_SHARE_CLIP_FILE_MAX_CNT))
  {
    char acLine[YW__CLIP_PATH_LINE_MAX * 3u];
    char acPath[YW__CLIP_PATH_LINE_MAX];
    size_t uS = uPos;
    size_t uE = 0u;
    size_t uLineLen = 0u;
    size_t uPathLen = 0u;

    while ((uPos < uLen) && ('\n' != pcUriList[uPos]))
    {
      uPos++;
    }
    uE = uPos;
    if ((uPos < uLen) && ('\n' == pcUriList[uPos]))
    {
      uPos++;
    }
    while ((uE > uS) && (('\r' == pcUriList[uE - 1u]) || (' ' == pcUriList[uE - 1u]) ||
                         ('\t' == pcUriList[uE - 1u])))
    {
      uE--;
    }
    while ((uS < uE) && ((' ' == pcUriList[uS]) || ('\t' == pcUriList[uS])))
    {
      uS++;
    }
    uLineLen = uE - uS;
    if ((0u == uLineLen) || ('#' == pcUriList[uS]) || (uLineLen >= sizeof(acLine)))
    {
      bFirstLine = DM_FALSE;
      continue;
    }
    memcpy(acLine, pcUriList + uS, uLineLen);
    acLine[uLineLen] = '\0';
    if ((DM_TRUE == bFirstLine) &&
        ((0 == strcmp(acLine, "copy")) || (0 == strcmp(acLine, "cut"))))
    {
      bFirstLine = DM_FALSE;
      continue;
    }
    bFirstLine = DM_FALSE;
    if (0 != yw_linux_share_uri_decode_to_path(acLine, acPath, sizeof(acPath)))
    {
      continue;
    }
    uPathLen = strlen(acPath);
    if ((uOut + ((u32Cnt > 0u) ? 1u : 0u) + uPathLen + 1u) > uCap)
    {
      pcPathsOut[0] = '\0';
      return -1;
    }
    if (u32Cnt > 0u)
    {
      pcPathsOut[uOut++] = '\n';
    }
    memcpy(pcPathsOut + uOut, acPath, uPathLen);
    uOut += uPathLen;
    u32Cnt++;
  }
  if (0u == u32Cnt)
  {
    pcPathsOut[0] = '\0';
    return -1;
  }
  pcPathsOut[uOut] = '\0';
  if (NULL != pu32CntOut)
  {
    *pu32CntOut = u32Cnt;
  }
  return 0;
}

/* ==================== 防回环指纹与远端覆盖/恢复护栏 ==================== */

static bool_t yw__fp_equal(dm_in const yw_linux_share_clip_fp_st *pstA,
                           dm_in const yw_linux_share_clip_fp_st *pstB)
{
  if ((NULL == pstA) || (NULL == pstB) || (0u == pstA->bValid) || (0u == pstB->bValid))
  {
    return DM_FALSE;
  }
  return ((pstA->u8Kind == pstB->u8Kind) && (pstA->u32Len == pstB->u32Len) &&
          (pstA->u64Hash == pstB->u64Hash))
             ? DM_TRUE
             : DM_FALSE;
}

void yw_linux_share_clip_fingerprint(dm_in uint8 u8Kind, dm_in const uint8 *pu8Data,
                                     dm_in size_t uLen, dm_out yw_linux_share_clip_fp_st *pstFp)
{
  uint64 u64H = YW__CLIP_FNV64_OFFSET;
  size_t uI = 0u;

  if (NULL == pstFp)
  {
    return;
  }
  memset(pstFp, 0, sizeof(*pstFp));
  u64H ^= (uint64)u8Kind;
  u64H *= YW__CLIP_FNV64_PRIME;
  for (uI = 0u; (NULL != pu8Data) && (uI < uLen); uI++)
  {
    u64H ^= (uint64)pu8Data[uI];
    u64H *= YW__CLIP_FNV64_PRIME;
  }
  pstFp->u64Hash = u64H;
  pstFp->u32Len = (uint32)uLen;
  pstFp->u8Kind = u8Kind;
  pstFp->bValid = 1u;
}

void yw_linux_share_clip_guard_init(dm_out yw_linux_share_clip_guard_st *pstGuard)
{
  if (NULL != pstGuard)
  {
    memset(pstGuard, 0, sizeof(*pstGuard));
  }
}

void yw_linux_share_clip_guard_fini(dm_io yw_linux_share_clip_guard_st *pstGuard)
{
  if (NULL != pstGuard)
  {
    free(pstGuard->pu8SavedData);
    memset(pstGuard, 0, sizeof(*pstGuard));
  }
}

void yw_linux_share_clip_guard_save_local(dm_io yw_linux_share_clip_guard_st *pstGuard,
                                          dm_in uint8 u8Kind, dm_in const uint8 *pu8Data,
                                          dm_in uint32 u32Len)
{
  uint8 *pu8Copy = NULL;

  if ((NULL == pstGuard) || (DM_TRUE == pstGuard->bGuestClipActive))
  {
    return;
  }
  if ((NULL == pu8Data) || (0u == u32Len) || (u32Len > YW_LINUX_SHARE_CLIP_WIRE_MAX))
  {
    return;
  }
  pu8Copy = (uint8 *)malloc((size_t)u32Len + 1u);
  if (NULL == pu8Copy)
  {
    return;
  }
  memcpy(pu8Copy, pu8Data, u32Len);
  pu8Copy[u32Len] = 0u;
  free(pstGuard->pu8SavedData);
  pstGuard->pu8SavedData = pu8Copy;
  pstGuard->u32SavedLen = u32Len;
  pstGuard->u8SavedKind = u8Kind;
}

bool_t yw_linux_share_clip_guard_should_push(dm_io yw_linux_share_clip_guard_st *pstGuard,
                                             dm_in uint8 u8Kind, dm_in const uint8 *pu8Data,
                                             dm_in size_t uLen)
{
  yw_linux_share_clip_fp_st stFp;

  if ((NULL == pstGuard) || (DM_TRUE == pstGuard->bSuppressLocal) || (NULL == pu8Data) ||
      (0u == uLen) || (uLen > YW_LINUX_SHARE_CLIP_WIRE_MAX))
  {
    return DM_FALSE;
  }
  yw_linux_share_clip_fingerprint(u8Kind, pu8Data, uLen, &stFp);
  if (DM_TRUE == yw__fp_equal(&stFp, &pstGuard->stAppliedRemoteFp))
  {
    return DM_FALSE;
  }
  if (DM_TRUE == yw__fp_equal(&stFp, &pstGuard->stLastPushedFp))
  {
    return DM_FALSE;
  }
  pstGuard->stLastPushedFp = stFp;
  return DM_TRUE;
}

bool_t yw_linux_share_clip_guard_on_remote(dm_io yw_linux_share_clip_guard_st *pstGuard,
                                           dm_in uint32 u32ClipNo, dm_in uint8 u8Kind,
                                           dm_in const uint8 *pu8Data, dm_in size_t uLen)
{
  if (NULL == pstGuard)
  {
    return DM_FALSE;
  }
  if ((0u != u32ClipNo) && (u32ClipNo <= pstGuard->u32LastRemoteClipNo))
  {
    return DM_FALSE;
  }
  if (((uint8)YW_SHARE_CLIP_CLEAR != u8Kind) &&
      ((NULL == pu8Data) || (0u == uLen) || (uLen > YW_LINUX_SHARE_CLIP_WIRE_MAX)))
  {
    return DM_FALSE;
  }
  if (0u != u32ClipNo)
  {
    pstGuard->u32LastRemoteClipNo = u32ClipNo;
  }
  yw_linux_share_clip_fingerprint(u8Kind, pu8Data, uLen, &pstGuard->stAppliedRemoteFp);
  pstGuard->bGuestClipActive = DM_TRUE;
  return DM_TRUE;
}

bool_t yw_linux_share_clip_guard_on_restore(dm_io yw_linux_share_clip_guard_st *pstGuard,
                                            dm_out uint8 *pu8KindOut,
                                            dm_out const uint8 **ppu8DataOut,
                                            dm_out uint32 *pu32LenOut)
{
  if (NULL != pu8KindOut)
  {
    *pu8KindOut = 0u;
  }
  if (NULL != ppu8DataOut)
  {
    *ppu8DataOut = NULL;
  }
  if (NULL != pu32LenOut)
  {
    *pu32LenOut = 0u;
  }
  if ((NULL == pstGuard) || (DM_FALSE == pstGuard->bGuestClipActive))
  {
    return DM_FALSE;
  }
  pstGuard->bGuestClipActive = DM_FALSE;
  if ((NULL != pstGuard->pu8SavedData) && (pstGuard->u32SavedLen > 0u))
  {
    yw_linux_share_clip_fingerprint(pstGuard->u8SavedKind, pstGuard->pu8SavedData,
                                    pstGuard->u32SavedLen, &pstGuard->stAppliedRemoteFp);
    if (NULL != pu8KindOut)
    {
      *pu8KindOut = pstGuard->u8SavedKind;
    }
    if (NULL != ppu8DataOut)
    {
      *ppu8DataOut = pstGuard->pu8SavedData;
    }
    if (NULL != pu32LenOut)
    {
      *pu32LenOut = pstGuard->u32SavedLen;
    }
    return DM_TRUE;
  }
  memset(&pstGuard->stAppliedRemoteFp, 0, sizeof(pstGuard->stAppliedRemoteFp));
  return DM_FALSE;
}

void yw_linux_share_clip_guard_reset_remote(dm_io yw_linux_share_clip_guard_st *pstGuard)
{
  if (NULL != pstGuard)
  {
    pstGuard->u32LastRemoteClipNo = 0u;
  }
}

uint32 yw_linux_share_clip_filter_existing_paths(dm_in const char *pcRawNl, dm_in size_t uRawLen,
                                                 dm_out char *pcOutNl, dm_in size_t uOutCap,
                                                 dm_out uint64 *pu64BytesOut)
{
  size_t uPos = 0u;
  size_t uOut = 0u;
  uint32 u32Cnt = 0u;
  uint64 u64Tot = 0u;

  if ((NULL == pcRawNl) || (0u == uRawLen) || (NULL == pcOutNl) || (uOutCap < 2u))
  {
    return 0u;
  }
  pcOutNl[0] = '\0';
  while ((uPos < uRawLen) && (u32Cnt < YW_LINUX_SHARE_CLIP_FILE_MAX_CNT))
  {
    char acPath[YW__CLIP_PATH_LINE_MAX];
    struct stat stSb;
    size_t uS = uPos;
    size_t uE = 0u;
    size_t uLen = 0u;

    while ((uPos < uRawLen) && ('\n' != pcRawNl[uPos]))
    {
      uPos++;
    }
    uE = uPos;
    if ((uPos < uRawLen) && ('\n' == pcRawNl[uPos]))
    {
      uPos++;
    }
    while ((uE > uS) && ('\r' == pcRawNl[uE - 1u]))
    {
      uE--;
    }
    uLen = uE - uS;
    if ((0u == uLen) || (uLen >= sizeof(acPath)))
    {
      continue;
    }
    memcpy(acPath, pcRawNl + uS, uLen);
    acPath[uLen] = '\0';
    if (0 != stat(acPath, &stSb))
    {
      continue;
    }
    if ((uOut + ((u32Cnt > 0u) ? 1u : 0u) + uLen + 1u) > uOutCap)
    {
      break;
    }
    if (u32Cnt > 0u)
    {
      pcOutNl[uOut++] = '\n';
    }
    memcpy(pcOutNl + uOut, acPath, uLen);
    uOut += uLen;
    if (S_ISREG(stSb.st_mode) && (stSb.st_size > 0))
    {
      u64Tot += (uint64)stSb.st_size;
    }
    u32Cnt++;
  }
  pcOutNl[uOut] = '\0';
  if (NULL != pu64BytesOut)
  {
    *pu64BytesOut = (u64Tot > 0u) ? u64Tot : (uint64)uOut;
  }
  return u32Cnt;
}

/* ==================== GTK4 GdkClipboard 事件驱动桥接 ==================== */

#if !defined(YW_LINUX_SHARE_HEADLESS_TEST)
typedef struct yw_clip_box
{
  uint32 u32Ref;
  bool_t bDead;
  uint8 au8Pad[3];
  yw_linux_share_clip_t *pstOwner;
} yw_clip_box_st;

typedef struct yw__clip_uri_read_ctx
{
  yw_clip_box_st *pstBox;
  GInputStream *pstStream;
  GCancellable *pstCancel;
  char *pcRaw;
  size_t uTotalRd;
} yw__clip_uri_read_ctx_st;
#endif

struct yw_linux_share_clip
{
  yw_linux_ipc_t *pstIpc;
  yw_linux_share_clip_ops_st stOps;
  yw_linux_share_clip_guard_st stGuard;
  bool_t bEnabled;
  uint8 au8Pad[3];
#if !defined(YW_LINUX_SHARE_HEADLESS_TEST)
  yw_clip_box_st *pstBox;
  GdkClipboard *pstClipboard;
  GCancellable *pstCancel;
  gulong ulChangedSigId;
#endif
};

#if !defined(YW_LINUX_SHARE_HEADLESS_TEST)

static yw_clip_box_st *yw__clip_box_new(dm_io yw_linux_share_clip_t *pstOwner)
{
  yw_clip_box_st *pstBox = (yw_clip_box_st *)calloc(1u, sizeof(*pstBox));
  if (NULL != pstBox)
  {
    pstBox->u32Ref = 1u;
    pstBox->bDead = DM_FALSE;
    pstBox->pstOwner = pstOwner;
  }
  return pstBox;
}

static yw_clip_box_st *yw__clip_box_ref(dm_io yw_clip_box_st *pstBox)
{
  if (NULL != pstBox)
  {
    pstBox->u32Ref++;
  }
  return pstBox;
}

static void yw__clip_box_unref(dm_io yw_clip_box_st *pstBox)
{
  if (NULL == pstBox)
  {
    return;
  }
  if (pstBox->u32Ref > 1u)
  {
    pstBox->u32Ref--;
    return;
  }
  free(pstBox);
}

static void yw__clip_dispatch_push(dm_io yw_linux_share_clip_t *pstClip,
                                   dm_in const yw_linux_share_clip_push_st *pstPush)
{
  if ((NULL == pstClip) || (NULL == pstPush))
  {
    return;
  }
  if (NULL != pstClip->stOps.pfOnPush)
  {
    pstClip->stOps.pfOnPush(pstClip->stOps.pvUser, pstPush);
    return;
  }
  if (NULL != pstClip->pstIpc)
  {
    uint32 u32No = 0u;
    int32 i32St = 0;
    (void)yw_shell_p2_share_clip_push(yw_linux_ipc_raw(pstClip->pstIpc), pstPush->u8Kind,
                                      pstPush->u8Back, pstPush->u32FileCnt, pstPush->pu8Data,
                                      pstPush->u32DataLen, pstPush->u64TotalBytes, &u32No, &i32St,
                                      YW_SHELL_P2_TIMEOUT_MS);
  }
}

static bool_t yw__clip_write_text_gtk(dm_io yw_linux_share_clip_t *pstClip,
                                      dm_in const uint8 *pu8Utf8, dm_in uint32 u32Len)
{
  GBytes *pstBytes = NULL;
  GdkContentProvider *pstProv = NULL;

  if ((NULL == pstClip) || (NULL == pstClip->pstClipboard) || (NULL == pu8Utf8))
  {
    return DM_FALSE;
  }
  pstBytes = g_bytes_new(pu8Utf8, (gsize)u32Len);
  if (NULL == pstBytes)
  {
    return DM_FALSE;
  }
  pstProv = gdk_content_provider_new_for_bytes("text/plain;charset=utf-8", pstBytes);
  g_bytes_unref(pstBytes);
  if (NULL == pstProv)
  {
    return DM_FALSE;
  }
  pstClip->stGuard.bSuppressLocal = DM_TRUE;
  (void)gdk_clipboard_set_content(pstClip->pstClipboard, pstProv);
  pstClip->stGuard.bSuppressLocal = DM_FALSE;
  g_object_unref(pstProv);
  return DM_TRUE;
}

static bool_t yw__clip_write_files_gtk(dm_io yw_linux_share_clip_t *pstClip,
                                       dm_in const char *pcPathsNl, dm_in uint32 u32Len)
{
  char *pcValid = NULL;
  char *pcUriList = NULL;
  char *pcGnome = NULL;
  size_t uUriLen = 0u;
  size_t uGnomeLen = 0u;
  uint64 u64Dummy = 0u;
  uint32 u32ValidCnt = 0u;
  GBytes *pstUriBytes = NULL;
  GBytes *pstGnomeBytes = NULL;
  GdkContentProvider *apstProvs[2] = {NULL, NULL};
  GdkContentProvider *pstUnion = NULL;
  bool_t bOk = DM_FALSE;

  if ((NULL == pstClip) || (NULL == pstClip->pstClipboard) || (NULL == pcPathsNl) || (0u == u32Len))
  {
    return DM_FALSE;
  }
  pcValid = (char *)malloc((size_t)u32Len + 2u);
  pcUriList = (char *)malloc(((size_t)u32Len * 3u) + 1024u);
  pcGnome = (char *)malloc(((size_t)u32Len * 3u) + 1024u);
  if ((NULL != pcValid) && (NULL != pcUriList) && (NULL != pcGnome))
  {
    u32ValidCnt = yw_linux_share_clip_filter_existing_paths(pcPathsNl, (size_t)u32Len, pcValid,
                                                            (size_t)u32Len + 2u, &u64Dummy);
    if ((u32ValidCnt > 0u) &&
        (0 == yw_linux_share_build_uri_list(pcValid, strlen(pcValid), pcUriList,
                                            ((size_t)u32Len * 3u) + 1024u, &uUriLen)) &&
        (0 == yw_linux_share_build_gnome_copied_files(pcValid, strlen(pcValid), pcGnome,
                                                      ((size_t)u32Len * 3u) + 1024u, &uGnomeLen)))
    {
      size_t uValidLen = strlen(pcValid);
      yw_linux_share_clip_fingerprint((uint8)YW_SHARE_CLIP_FILE_PATHS, (const uint8 *)pcValid,
                                      uValidLen, &pstClip->stGuard.stAppliedRemoteFp);
      pstUriBytes = g_bytes_new(pcUriList, (gsize)uUriLen);
      pstGnomeBytes = g_bytes_new(pcGnome, (gsize)uGnomeLen);
      if ((NULL != pstUriBytes) && (NULL != pstGnomeBytes))
      {
        apstProvs[0] = gdk_content_provider_new_for_bytes("text/uri-list", pstUriBytes);
        apstProvs[1] =
            gdk_content_provider_new_for_bytes("x-special/gnome-copied-files", pstGnomeBytes);
        if ((NULL != apstProvs[0]) && (NULL != apstProvs[1]))
        {
          pstUnion = gdk_content_provider_new_union(apstProvs, 2u);
          if (NULL != pstUnion)
          {
            pstClip->stGuard.bSuppressLocal = DM_TRUE;
            (void)gdk_clipboard_set_content(pstClip->pstClipboard, pstUnion);
            pstClip->stGuard.bSuppressLocal = DM_FALSE;
            g_object_unref(pstUnion);
            bOk = DM_TRUE;
          }
          else
          {
            g_object_unref(apstProvs[0]);
            g_object_unref(apstProvs[1]);
          }
        }
        else
        {
          if (NULL != apstProvs[0])
          {
            g_object_unref(apstProvs[0]);
          }
          if (NULL != apstProvs[1])
          {
            g_object_unref(apstProvs[1]);
          }
        }
      }
      if (NULL != pstUriBytes)
      {
        g_bytes_unref(pstUriBytes);
      }
      if (NULL != pstGnomeBytes)
      {
        g_bytes_unref(pstGnomeBytes);
      }
    }
  }
  free(pcValid);
  free(pcUriList);
  free(pcGnome);
  return bOk;
}

static bool_t yw__clip_write_image_gtk(dm_io yw_linux_share_clip_t *pstClip,
                                       dm_in const char *pcPngPath, dm_in uint32 u32Len)
{
  char acPath[YW__CLIP_PATH_LINE_MAX];
  struct stat stSb;
  FILE *pstFp = NULL;
  uint8 *pu8Buf = NULL;
  size_t uRd = 0u;
  GBytes *pstBytes = NULL;
  GdkContentProvider *pstProv = NULL;

  if ((NULL == pstClip) || (NULL == pstClip->pstClipboard) || (NULL == pcPngPath) ||
      (0u == u32Len) || (u32Len >= sizeof(acPath)))
  {
    return DM_FALSE;
  }
  memcpy(acPath, pcPngPath, u32Len);
  acPath[u32Len] = '\0';
  if ((0 != stat(acPath, &stSb)) || (!S_ISREG(stSb.st_mode)) || (stSb.st_size <= 0) ||
      ((uint64)stSb.st_size > YW_LINUX_SHARE_CLIP_IMG_MAX_BYTES))
  {
    return DM_FALSE;
  }
  pu8Buf = (uint8 *)malloc((size_t)stSb.st_size);
  if (NULL == pu8Buf)
  {
    return DM_FALSE;
  }
  pstFp = fopen(acPath, "rb");
  if (NULL == pstFp)
  {
    free(pu8Buf);
    return DM_FALSE;
  }
  uRd = fread(pu8Buf, 1u, (size_t)stSb.st_size, pstFp);
  (void)fclose(pstFp);
  if (uRd != (size_t)stSb.st_size)
  {
    free(pu8Buf);
    return DM_FALSE;
  }
  pstBytes = g_bytes_new_take(pu8Buf, (gsize)uRd);
  pstProv = gdk_content_provider_new_for_bytes("image/png", pstBytes);
  g_bytes_unref(pstBytes);
  if (NULL == pstProv)
  {
    return DM_FALSE;
  }
  pstClip->stGuard.bSuppressLocal = DM_TRUE;
  (void)gdk_clipboard_set_content(pstClip->pstClipboard, pstProv);
  pstClip->stGuard.bSuppressLocal = DM_FALSE;
  g_object_unref(pstProv);
  return DM_TRUE;
}

static void yw__clip_uri_ctx_free(dm_io yw__clip_uri_read_ctx_st *pstCtx)
{
  if (NULL == pstCtx)
  {
    return;
  }
  if (NULL != pstCtx->pstStream)
  {
    g_input_stream_close_async(pstCtx->pstStream, G_PRIORITY_DEFAULT, NULL, NULL, NULL);
    g_object_unref(pstCtx->pstStream);
    pstCtx->pstStream = NULL;
  }
  if (NULL != pstCtx->pstCancel)
  {
    g_object_unref(pstCtx->pstCancel);
    pstCtx->pstCancel = NULL;
  }
  free(pstCtx->pcRaw);
  pstCtx->pcRaw = NULL;
  yw__clip_box_unref(pstCtx->pstBox);
  pstCtx->pstBox = NULL;
  free(pstCtx);
}

static void yw__clip_process_uri_payload(dm_io yw_linux_share_clip_t *pstClip,
                                         dm_in const char *pcRaw, dm_in size_t uRawLen)
{
  char *pcPaths = NULL;
  char *pcValid = NULL;
  uint32 u32ParsedCnt = 0u;

  if ((NULL == pstClip) || (DM_FALSE == pstClip->bEnabled) || (NULL == pcRaw) || (0u == uRawLen))
  {
    return;
  }
  pcPaths = (char *)malloc(YW_LINUX_SHARE_CLIP_WIRE_MAX + 1u);
  pcValid = (char *)malloc(YW_LINUX_SHARE_CLIP_WIRE_MAX + 1u);
  if ((NULL != pcPaths) && (NULL != pcValid) &&
      (0 == yw_linux_share_parse_uri_list(pcRaw, uRawLen, pcPaths,
                                          YW_LINUX_SHARE_CLIP_WIRE_MAX + 1u, &u32ParsedCnt)))
  {
    uint64 u64TotalBytes = 0u;
    uint32 u32ValidCnt = yw_linux_share_clip_filter_existing_paths(
        pcPaths, strlen(pcPaths), pcValid, YW_LINUX_SHARE_CLIP_WIRE_MAX + 1u, &u64TotalBytes);
    size_t uValidLen = strlen(pcValid);
    if ((u32ValidCnt > 0u) && (u32ValidCnt <= YW_LINUX_SHARE_CLIP_FILE_MAX_CNT) &&
        (u64TotalBytes <= YW_LINUX_SHARE_CLIP_FILE_MAX_BYTES) && (uValidLen > 0u) &&
        (uValidLen <= YW_LINUX_SHARE_CLIP_WIRE_MAX))
    {
      if (DM_TRUE == yw_linux_share_clip_guard_should_push(&pstClip->stGuard,
                                                           (uint8)YW_SHARE_CLIP_FILE_PATHS,
                                                           (const uint8 *)pcValid, uValidLen))
      {
        yw_linux_share_clip_push_st stPush;
        memset(&stPush, 0, sizeof(stPush));
        stPush.u8Kind = (uint8)YW_SHARE_CLIP_FILE_PATHS;
        stPush.u8Back = 0u;
        stPush.u32FileCnt = u32ValidCnt;
        stPush.pu8Data = (const uint8 *)pcValid;
        stPush.u32DataLen = (uint32)uValidLen;
        stPush.u64TotalBytes = u64TotalBytes;
        yw_linux_share_clip_guard_save_local(&pstClip->stGuard, (uint8)YW_SHARE_CLIP_FILE_PATHS,
                                             (const uint8 *)pcValid, (uint32)uValidLen);
        yw__clip_dispatch_push(pstClip, &stPush);
      }
    }
  }
  free(pcPaths);
  free(pcValid);
}

static void yw__clip_on_uri_chunk_done(dm_io GObject *pstSrc, dm_io GAsyncResult *pstRes,
                                       dm_io gpointer pvUser)
{
  yw__clip_uri_read_ctx_st *pstCtx = (yw__clip_uri_read_ctx_st *)pvUser;
  GError *pstErr = NULL;
  bool_t bHadErr = DM_FALSE;
  gssize nRd = 0;

  nRd = g_input_stream_read_finish(G_INPUT_STREAM(pstSrc), pstRes, &pstErr);
  if (NULL != pstErr)
  {
    bHadErr = DM_TRUE;
    g_error_free(pstErr);
  }
  if ((NULL == pstCtx) || (NULL == pstCtx->pstBox) || (DM_TRUE == pstCtx->pstBox->bDead) ||
      (NULL == pstCtx->pstBox->pstOwner) || (DM_FALSE == pstCtx->pstBox->pstOwner->bEnabled))
  {
    yw__clip_uri_ctx_free(pstCtx);
    return;
  }
  if ((DM_FALSE == bHadErr) && (nRd > 0))
  {
    pstCtx->uTotalRd += (size_t)nRd;
    if (pstCtx->uTotalRd < YW_LINUX_SHARE_CLIP_WIRE_MAX)
    {
      size_t uRem = YW_LINUX_SHARE_CLIP_WIRE_MAX - pstCtx->uTotalRd;
      size_t uWant = (uRem > YW__CLIP_URI_CHUNK_BYTES) ? YW__CLIP_URI_CHUNK_BYTES : uRem;
      yw_clip_box_st *pstBox = pstCtx->pstBox;
      pstCtx->pstBox = yw__clip_box_ref(pstBox);
      g_input_stream_read_async(pstCtx->pstStream, pstCtx->pcRaw + pstCtx->uTotalRd, uWant,
                                G_PRIORITY_DEFAULT, pstCtx->pstCancel, yw__clip_on_uri_chunk_done,
                                pstCtx);
      yw__clip_box_unref(pstBox);
      return;
    }
  }
  if ((DM_FALSE == bHadErr) && (pstCtx->uTotalRd > 0u))
  {
    pstCtx->pcRaw[pstCtx->uTotalRd] = '\0';
    yw__clip_process_uri_payload(pstCtx->pstBox->pstOwner, pstCtx->pcRaw, pstCtx->uTotalRd);
  }
  yw__clip_uri_ctx_free(pstCtx);
}

static void yw__clip_on_uri_read_done(dm_io GObject *pstSrc, dm_io GAsyncResult *pstRes,
                                      dm_io gpointer pvUser)
{
  yw_clip_box_st *pstBox = (yw_clip_box_st *)pvUser;
  yw_linux_share_clip_t *pstClip = NULL;
  const char *pcMime = NULL;
  GInputStream *pstStream = NULL;
  GError *pstErr = NULL;
  yw__clip_uri_read_ctx_st *pstCtx = NULL;
  char *pcRaw = NULL;

  pstStream = gdk_clipboard_read_finish(GDK_CLIPBOARD(pstSrc), pstRes, &pcMime, &pstErr);
  if (NULL != pstErr)
  {
    g_error_free(pstErr);
  }
  if ((NULL == pstBox) || (DM_TRUE == pstBox->bDead) || (NULL == pstBox->pstOwner) ||
      (NULL == pstStream) || (DM_FALSE == pstBox->pstOwner->bEnabled))
  {
    if (NULL != pstStream)
    {
      g_object_unref(pstStream);
    }
    yw__clip_box_unref(pstBox);
    return;
  }
  pstClip = pstBox->pstOwner;
  pstCtx = (yw__clip_uri_read_ctx_st *)calloc(1u, sizeof(*pstCtx));
  pcRaw = (char *)malloc(YW_LINUX_SHARE_CLIP_WIRE_MAX + 1u);
  if ((NULL == pstCtx) || (NULL == pcRaw))
  {
    free(pcRaw);
    free(pstCtx);
    g_object_unref(pstStream);
    yw__clip_box_unref(pstBox);
    return;
  }
  pstCtx->pstBox = yw__clip_box_ref(pstBox);
  pstCtx->pstStream = pstStream;
  pstCtx->pstCancel =
      (NULL != pstClip->pstCancel) ? G_CANCELLABLE(g_object_ref(pstClip->pstCancel)) : NULL;
  pstCtx->pcRaw = pcRaw;
  pstCtx->uTotalRd = 0u;
  g_input_stream_read_async(pstCtx->pstStream, pstCtx->pcRaw, YW__CLIP_URI_CHUNK_BYTES,
                            G_PRIORITY_DEFAULT, pstCtx->pstCancel, yw__clip_on_uri_chunk_done,
                            pstCtx);
  yw__clip_box_unref(pstBox);
}

static void yw__clip_on_text_read_done(dm_io GObject *pstSrc, dm_io GAsyncResult *pstRes,
                                       dm_io gpointer pvUser)
{
  yw_clip_box_st *pstBox = (yw_clip_box_st *)pvUser;
  yw_linux_share_clip_t *pstClip = NULL;
  GError *pstErr = NULL;
  char *pcText = gdk_clipboard_read_text_finish(GDK_CLIPBOARD(pstSrc), pstRes, &pstErr);

  if (NULL != pstErr)
  {
    g_error_free(pstErr);
  }
  if ((NULL == pstBox) || (DM_TRUE == pstBox->bDead) || (NULL == pstBox->pstOwner) ||
      (NULL == pcText) || (DM_FALSE == pstBox->pstOwner->bEnabled))
  {
    g_free(pcText);
    yw__clip_box_unref(pstBox);
    return;
  }
  pstClip = pstBox->pstOwner;
  {
    size_t uLen = strlen(pcText);
    if ((uLen > 0u) && (uLen <= YW_LINUX_SHARE_CLIP_WIRE_MAX) &&
        (DM_TRUE == yw_linux_share_clip_guard_should_push(
                        &pstClip->stGuard, (uint8)YW_SHARE_CLIP_TEXT, (const uint8 *)pcText, uLen)))
    {
      yw_linux_share_clip_push_st stPush;
      memset(&stPush, 0, sizeof(stPush));
      stPush.u8Kind = (uint8)YW_SHARE_CLIP_TEXT;
      stPush.u8Back = 0u;
      stPush.u32FileCnt = 0u;
      stPush.pu8Data = (const uint8 *)pcText;
      stPush.u32DataLen = (uint32)uLen;
      stPush.u64TotalBytes = (uint64)uLen;
      yw_linux_share_clip_guard_save_local(&pstClip->stGuard, (uint8)YW_SHARE_CLIP_TEXT,
                                           (const uint8 *)pcText, (uint32)uLen);
      yw__clip_dispatch_push(pstClip, &stPush);
    }
  }
  g_free(pcText);
  yw__clip_box_unref(pstBox);
}

static void yw__clip_on_gdk_changed(dm_io GdkClipboard *pstCb, dm_io gpointer pvUser)
{
  yw_linux_share_clip_t *pstClip = (yw_linux_share_clip_t *)pvUser;
  GdkContentFormats *pstFmts = NULL;

  if ((NULL == pstClip) || (NULL == pstClip->pstBox) || (DM_TRUE == pstClip->pstBox->bDead) ||
      (NULL == pstCb) || (DM_FALSE == pstClip->bEnabled) ||
      (DM_TRUE == pstClip->stGuard.bSuppressLocal))
  {
    return;
  }
  pstFmts = gdk_clipboard_get_formats(pstCb);
  if (NULL == pstFmts)
  {
    return;
  }
  if (gdk_content_formats_contain_mime_type(pstFmts, "text/uri-list") ||
      gdk_content_formats_contain_mime_type(pstFmts, "x-special/gnome-copied-files"))
  {
    static const char *s_apcUriMimes[] = {"text/uri-list", "x-special/gnome-copied-files", NULL};
    gdk_clipboard_read_async(pstCb, s_apcUriMimes, G_PRIORITY_DEFAULT, pstClip->pstCancel,
                             yw__clip_on_uri_read_done, yw__clip_box_ref(pstClip->pstBox));
    return;
  }
  if (gdk_content_formats_contain_mime_type(pstFmts, "text/plain;charset=utf-8") ||
      gdk_content_formats_contain_mime_type(pstFmts, "text/plain"))
  {
    gdk_clipboard_read_text_async(pstCb, pstClip->pstCancel, yw__clip_on_text_read_done,
                                  yw__clip_box_ref(pstClip->pstBox));
  }
}

static void yw__clip_detach_gtk(dm_io yw_linux_share_clip_t *pstClip)
{
  if (NULL == pstClip)
  {
    return;
  }
  if (NULL != pstClip->pstCancel)
  {
    g_cancellable_cancel(pstClip->pstCancel);
    g_object_unref(pstClip->pstCancel);
    pstClip->pstCancel = NULL;
  }
  if ((NULL != pstClip->pstClipboard) && (0u != pstClip->ulChangedSigId))
  {
    g_signal_handler_disconnect(pstClip->pstClipboard, pstClip->ulChangedSigId);
    pstClip->ulChangedSigId = 0u;
  }
  pstClip->pstClipboard = NULL;
}

static void yw__clip_attach_gtk(dm_io yw_linux_share_clip_t *pstClip)
{
  GdkDisplay *pstDpy = NULL;

  if ((NULL == pstClip) || (0u != pstClip->ulChangedSigId))
  {
    return;
  }
  pstDpy = gdk_display_get_default();
  if (NULL == pstDpy)
  {
    return;
  }
  pstClip->pstClipboard = gdk_display_get_clipboard(pstDpy);
  if (NULL == pstClip->pstClipboard)
  {
    return;
  }
  pstClip->pstCancel = g_cancellable_new();
  pstClip->ulChangedSigId = g_signal_connect(pstClip->pstClipboard, "changed",
                                             G_CALLBACK(yw__clip_on_gdk_changed), pstClip);
}

#endif /* !YW_LINUX_SHARE_HEADLESS_TEST */

yw_linux_share_clip_t *yw_linux_share_clip_create(dm_io yw_linux_ipc_t *pstIpc,
                                                  dm_in const yw_linux_share_clip_ops_st *pstOps)
{
  yw_linux_share_clip_t *pstClip = (yw_linux_share_clip_t *)calloc(1u, sizeof(*pstClip));
  if (NULL == pstClip)
  {
    return NULL;
  }
#if !defined(YW_LINUX_SHARE_HEADLESS_TEST)
  pstClip->pstBox = yw__clip_box_new(pstClip);
  if (NULL == pstClip->pstBox)
  {
    free(pstClip);
    return NULL;
  }
#endif
  pstClip->pstIpc = pstIpc;
  if (NULL != pstOps)
  {
    pstClip->stOps = *pstOps;
  }
  yw_linux_share_clip_guard_init(&pstClip->stGuard);
  return pstClip;
}

void yw_linux_share_clip_destroy(dm_io yw_linux_share_clip_t *pstClip)
{
  if (NULL == pstClip)
  {
    return;
  }
#if !defined(YW_LINUX_SHARE_HEADLESS_TEST)
  if (NULL != pstClip->pstBox)
  {
    pstClip->pstBox->bDead = DM_TRUE;
    pstClip->pstBox->pstOwner = NULL;
  }
  yw__clip_detach_gtk(pstClip);
  yw__clip_box_unref(pstClip->pstBox);
  pstClip->pstBox = NULL;
#endif
  yw_linux_share_clip_guard_fini(&pstClip->stGuard);
  free(pstClip);
}

void yw_linux_share_clip_set_enabled(dm_io yw_linux_share_clip_t *pstClip, dm_in bool_t bShareOn,
                                     dm_in bool_t bKmOn)
{
  bool_t bTarget = ((DM_TRUE == bShareOn) && (DM_TRUE == bKmOn)) ? DM_TRUE : DM_FALSE;

  if (NULL == pstClip)
  {
    return;
  }
  if (DM_FALSE == bTarget)
  {
    pstClip->stGuard.bGuestClipActive = DM_FALSE;
    yw_linux_share_clip_guard_reset_remote(&pstClip->stGuard);
  }
  if (pstClip->bEnabled == bTarget)
  {
    return;
  }
  pstClip->bEnabled = bTarget;
#if !defined(YW_LINUX_SHARE_HEADLESS_TEST)
  if (DM_TRUE == bTarget)
  {
    yw__clip_attach_gtk(pstClip);
  }
  else
  {
    yw__clip_detach_gtk(pstClip);
  }
#endif
}

bool_t yw_linux_share_clip_is_enabled(dm_in const yw_linux_share_clip_t *pstClip)
{
  return (NULL != pstClip) ? pstClip->bEnabled : DM_FALSE;
}

uint32 yw_linux_share_clip_last_remote_no(dm_in const yw_linux_share_clip_t *pstClip)
{
  return (NULL != pstClip) ? pstClip->stGuard.u32LastRemoteClipNo : 0u;
}

bool_t yw_linux_share_clip_test_should_push(dm_io yw_linux_share_clip_t *pstClip,
                                            dm_in uint8 u8Kind, dm_in const uint8 *pu8Data,
                                            dm_in size_t uLen)
{
  if (NULL == pstClip)
  {
    return DM_FALSE;
  }
  return yw_linux_share_clip_guard_should_push(&pstClip->stGuard, u8Kind, pu8Data, uLen);
}

void yw_linux_share_clip_on_share_event(dm_io yw_linux_share_clip_t *pstClip,
                                        dm_in const yw_shell_share_ev_st *pstEv)
{
  if ((NULL == pstClip) || (NULL == pstEv))
  {
    return;
  }
  if ((uint8)YW_SHARE_EV_DISC == pstEv->u8Kind)
  {
    yw_linux_share_clip_guard_reset_remote(&pstClip->stGuard);
    return;
  }
  if ((uint8)YW_SHARE_EV_CLIP_APPLY == pstEv->u8Kind)
  {
    if ((uint8)YW_SHARE_CLIP_FILE_PATHS == pstEv->u8ClipKind)
    {
      char *pcValid = NULL;
      uint64 u64Dummy = 0u;
      uint32 u32ValidCnt = 0u;
      size_t uValidLen = 0u;

      if ((NULL == pstEv->pu8ClipData) || (0u == pstEv->u32ClipLen) ||
          (pstEv->u32ClipLen > YW_LINUX_SHARE_CLIP_WIRE_MAX))
      {
        return;
      }
      if ((0u != pstEv->u32ClipNo) && (pstEv->u32ClipNo <= pstClip->stGuard.u32LastRemoteClipNo))
      {
        return;
      }
      pcValid = (char *)malloc((size_t)pstEv->u32ClipLen + 2u);
      if (NULL == pcValid)
      {
        return;
      }
      u32ValidCnt = yw_linux_share_clip_filter_existing_paths(
          (const char *)pstEv->pu8ClipData, (size_t)pstEv->u32ClipLen, pcValid,
          (size_t)pstEv->u32ClipLen + 2u, &u64Dummy);
      uValidLen = (u32ValidCnt > 0u) ? strlen(pcValid) : 0u;
      if ((u32ValidCnt > 0u) && (uValidLen > 0u) &&
          (DM_TRUE == yw_linux_share_clip_guard_on_remote(&pstClip->stGuard, pstEv->u32ClipNo,
                                                          (uint8)YW_SHARE_CLIP_FILE_PATHS,
                                                          (const uint8 *)pcValid, uValidLen)))
      {
#if !defined(YW_LINUX_SHARE_HEADLESS_TEST)
        if (NULL == pstClip->pstClipboard)
        {
          yw__clip_attach_gtk(pstClip);
        }
        (void)yw__clip_write_files_gtk(pstClip, pcValid, (uint32)uValidLen);
#endif
      }
      free(pcValid);
      return;
    }

    if (DM_FALSE == yw_linux_share_clip_guard_on_remote(&pstClip->stGuard, pstEv->u32ClipNo,
                                                        pstEv->u8ClipKind, pstEv->pu8ClipData,
                                                        (size_t)pstEv->u32ClipLen))
    {
      return;
    }
#if !defined(YW_LINUX_SHARE_HEADLESS_TEST)
    if (NULL == pstClip->pstClipboard)
    {
      yw__clip_attach_gtk(pstClip);
    }
    if ((uint8)YW_SHARE_CLIP_CLEAR == pstEv->u8ClipKind)
    {
      if (NULL != pstClip->pstClipboard)
      {
        pstClip->stGuard.bSuppressLocal = DM_TRUE;
        (void)gdk_clipboard_set_content(pstClip->pstClipboard, NULL);
        pstClip->stGuard.bSuppressLocal = DM_FALSE;
      }
    }
    else if ((uint8)YW_SHARE_CLIP_TEXT == pstEv->u8ClipKind)
    {
      (void)yw__clip_write_text_gtk(pstClip, pstEv->pu8ClipData, pstEv->u32ClipLen);
    }
    else if ((uint8)YW_SHARE_CLIP_IMAGE_PATH == pstEv->u8ClipKind)
    {
      (void)yw__clip_write_image_gtk(pstClip, (const char *)pstEv->pu8ClipData, pstEv->u32ClipLen);
    }
#endif
    return;
  }

  if ((uint8)YW_SHARE_EV_CLIP_RESTORE == pstEv->u8Kind)
  {
    uint8 u8Kind = 0u;
    const uint8 *pu8Data = NULL;
    uint32 u32Len = 0u;

    if (DM_TRUE ==
        yw_linux_share_clip_guard_on_restore(&pstClip->stGuard, &u8Kind, &pu8Data, &u32Len))
    {
#if !defined(YW_LINUX_SHARE_HEADLESS_TEST)
      if ((uint8)YW_SHARE_CLIP_TEXT == u8Kind)
      {
        (void)yw__clip_write_text_gtk(pstClip, pu8Data, u32Len);
      }
      else if ((uint8)YW_SHARE_CLIP_FILE_PATHS == u8Kind)
      {
        (void)yw__clip_write_files_gtk(pstClip, (const char *)pu8Data, u32Len);
      }
#else
      (void)u8Kind;
      (void)pu8Data;
      (void)u32Len;
#endif
    }
  }
}
