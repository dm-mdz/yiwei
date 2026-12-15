/**
 ******************************************************************************
 * @file    yw_linux_share_clip.h
 * @brief   Linux 实时跨机剪贴板桥接（GTK4 GdkClipboard 事件驱动、防回环与双向文件复制粘贴）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_LINUX_SHARE_CLIP_H
#define YW_LINUX_SHARE_CLIP_H

#include "yw_ipc_proto.h"
#include "yw_linux_ipc.h"
#include <dm/type.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_LINUX_SHARE_CLIP_WIRE_MAX 262105u
#define YW_LINUX_SHARE_CLIP_FILE_MAX_CNT 64u
#define YW_LINUX_SHARE_CLIP_FILE_MAX_BYTES 52428800ULL /* 50 MB */
#define YW_LINUX_SHARE_CLIP_IMG_MAX_BYTES 67108864ULL  /* 64 MB */

typedef struct yw_linux_share_clip_fp
{
  uint64 u64Hash;
  uint32 u32Len;
  uint8 u8Kind;
  uint8 bValid;
  uint8 au8Pad[2];
} yw_linux_share_clip_fp_st;

typedef struct yw_linux_share_clip_guard
{
  yw_linux_share_clip_fp_st stAppliedRemoteFp;
  yw_linux_share_clip_fp_st stLastPushedFp;
  uint32 u32LastRemoteClipNo;
  bool_t bSuppressLocal;
  bool_t bGuestClipActive;
  uint8 u8SavedKind;
  uint8 u8Pad;
  uint8 *pu8SavedData;
  uint32 u32SavedLen;
} yw_linux_share_clip_guard_st;

typedef struct yw_linux_share_clip_push
{
  uint8 u8Kind;
  uint8 u8Back;
  uint8 au8Pad[2];
  uint32 u32FileCnt;
  const uint8 *pu8Data;
  uint32 u32DataLen;
  uint64 u64TotalBytes;
} yw_linux_share_clip_push_st;

typedef void (*yw_linux_share_clip_push_cb)(dm_io void *pvUser,
                                            dm_in const yw_linux_share_clip_push_st *pstPush);

typedef struct yw_linux_share_clip_ops
{
  yw_linux_share_clip_push_cb pfOnPush;
  void *pvUser;
} yw_linux_share_clip_ops_st;

typedef struct yw_linux_share_clip yw_linux_share_clip_t;

/* ==================== 纯 C11 URI / GNOME 复制格式编解码（L1 直测） ==================== */

/* YW_TEST_HOOK */
int yw_linux_share_uri_encode_path(dm_in const char *pcPath, dm_out char *pcOut,
                                   dm_in size_t uCap);
/* YW_TEST_HOOK */
int yw_linux_share_uri_decode_to_path(dm_in const char *pcUri, dm_out char *pcOut,
                                      dm_in size_t uCap);
/* YW_TEST_HOOK */
int yw_linux_share_build_uri_list(dm_in const char *pcPathsNl, dm_in size_t uPathsLen,
                                  dm_out char *pcOut, dm_in size_t uCap,
                                  dm_out size_t *puOutLen);
/* YW_TEST_HOOK */
int yw_linux_share_build_gnome_copied_files(dm_in const char *pcPathsNl, dm_in size_t uPathsLen,
                                            dm_out char *pcOut, dm_in size_t uCap,
                                            dm_out size_t *puOutLen);
/* YW_TEST_HOOK */
int yw_linux_share_parse_uri_list(dm_in const char *pcUriList, dm_in size_t uLen,
                                  dm_out char *pcPathsOut, dm_in size_t uCap,
                                  dm_out uint32 *pu32CntOut);

/* ==================== 防回环指纹与远端覆盖/恢复护栏（L1 直测） ==================== */

/* YW_TEST_HOOK */
void yw_linux_share_clip_fingerprint(dm_in uint8 u8Kind, dm_in const uint8 *pu8Data,
                                     dm_in size_t uLen,
                                     dm_out yw_linux_share_clip_fp_st *pstFp);
/* YW_TEST_HOOK */
void yw_linux_share_clip_guard_init(dm_out yw_linux_share_clip_guard_st *pstGuard);
/* YW_TEST_HOOK */
void yw_linux_share_clip_guard_fini(dm_io yw_linux_share_clip_guard_st *pstGuard);
/* YW_TEST_HOOK */
void yw_linux_share_clip_guard_save_local(dm_io yw_linux_share_clip_guard_st *pstGuard,
                                          dm_in uint8 u8Kind, dm_in const uint8 *pu8Data,
                                          dm_in uint32 u32Len);
/* YW_TEST_HOOK */
bool_t yw_linux_share_clip_guard_should_push(dm_io yw_linux_share_clip_guard_st *pstGuard,
                                             dm_in uint8 u8Kind, dm_in const uint8 *pu8Data,
                                             dm_in size_t uLen);
/* YW_TEST_HOOK */
bool_t yw_linux_share_clip_guard_on_remote(dm_io yw_linux_share_clip_guard_st *pstGuard,
                                           dm_in uint32 u32ClipNo, dm_in uint8 u8Kind,
                                           dm_in const uint8 *pu8Data, dm_in size_t uLen);
/* YW_TEST_HOOK */
bool_t yw_linux_share_clip_guard_on_restore(dm_io yw_linux_share_clip_guard_st *pstGuard,
                                            dm_out uint8 *pu8KindOut,
                                            dm_out const uint8 **ppu8DataOut,
                                            dm_out uint32 *pu32LenOut);
/* YW_TEST_HOOK */
void yw_linux_share_clip_guard_reset_remote(dm_io yw_linux_share_clip_guard_st *pstGuard);
/* YW_TEST_HOOK */
uint32 yw_linux_share_clip_filter_existing_paths(dm_in const char *pcRawNl, dm_in size_t uRawLen,
                                                 dm_out char *pcOutNl, dm_in size_t uOutCap,
                                                 dm_out uint64 *pu64BytesOut);

/* ==================== GTK4 GdkClipboard 事件驱动桥接生命周期 ==================== */

yw_linux_share_clip_t *yw_linux_share_clip_create(dm_io yw_linux_ipc_t *pstIpc,
                                                  dm_in const yw_linux_share_clip_ops_st *pstOps);
void yw_linux_share_clip_destroy(dm_io yw_linux_share_clip_t *pstClip);
void yw_linux_share_clip_set_enabled(dm_io yw_linux_share_clip_t *pstClip, dm_in bool_t bShareOn,
                                     dm_in bool_t bKmOn);
bool_t yw_linux_share_clip_is_enabled(dm_in const yw_linux_share_clip_t *pstClip);
void yw_linux_share_clip_on_share_event(dm_io yw_linux_share_clip_t *pstClip,
                                        dm_in const yw_shell_share_ev_st *pstEv);
/* YW_TEST_HOOK */
uint32 yw_linux_share_clip_last_remote_no(dm_in const yw_linux_share_clip_t *pstClip);
/* YW_TEST_HOOK */
bool_t yw_linux_share_clip_test_should_push(dm_io yw_linux_share_clip_t *pstClip,
                                            dm_in uint8 u8Kind, dm_in const uint8 *pu8Data,
                                            dm_in size_t uLen);

#ifdef __cplusplus
}
#endif

#endif /* YW_LINUX_SHARE_CLIP_H */
