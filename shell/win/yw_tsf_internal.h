/**
 ******************************************************************************
 * @file    yw_tsf_internal.h
 * @brief   yiwei_tsf.dll 内部共享类型与跨单元声明（yw_tsf_dll.c / yw_tsf_edit.c）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#ifndef YW_TSF_INTERNAL_H
#define YW_TSF_INTERNAL_H

#include "yw_tsf_guid.h"
#include "yw_tsf_langbar.h"
#include "yw_win_cand_wnd.h"
#include "yw_win_common.h"
#include "yw_win_pipe.h"

#include <stddef.h>

#define YW__CONTAINER_OF(ptr, type, member) ((type *)((char *)(ptr) - offsetof(type, member)))

typedef enum yw_edit_kind
{
  YW_EDIT_UPDATE_COMP = 1,
  YW_EDIT_COMMIT_VOICE = 2,
  YW_EDIT_FINALIZE_COMP = 3
} yw_edit_kind_et;

typedef struct yw_tsf_svc
{
  ITfTextInputProcessorEx stTip;
  ITfKeyEventSink stKeySink;
  ITfThreadMgrEventSink stTmSink;
  ITfThreadFocusSink stTfSink;
  ITfCompositionSink stCompSink;
  ITfDisplayAttributeProvider stDispAttrProv;

  LONG lRef;
  ITfThreadMgr *pThreadMgr;
  TfClientId uClientId;
  DWORD dwActivateFlags;
  DWORD dwTmSinkCookie;
  DWORD dwTfSinkCookie;
  ITfContext *pFocusedCtx;
  ITfComposition *pComposition;
  TfGuidAtom uInputAttrAtom;

  yw_win_pipe_st stPipe;
  yw_shell_io_ops_st stIoOps;
  yw_shell_ipc_t *pstIpc;
  yw_win_cand_wnd_t *pstCandWnd;
  yw_tsf_langbar_t *pstLangBar;

  uint64 u64SessionID;
  uint8 u8Lang;
  int bConnSynced;
  int bFocusSynced;
  int bSyncedFocusGain;
  int bSyncedSecure;
  int bFocused;
  int bSecureField;
  int bImeDisabled;
  int bHasPreedit;
  char acLastPreedit[256];
  int bLastKeyWasDigit;
  int bShiftDown;
  uint8 u8ShiftModKey;
  int bVoiceRecActive;
  uint8 u8VoiceState;
  uint64 u64VoiceUtterID;

  yw_win_voice_arb_st stVoiceArb;
  POINT ptLastCaret;
} yw_tsf_svc_st;

extern LONG g_lTsfDllRef;
extern const GUID g_stYwGuidDispAttrInput;
extern CONST_VTBL ITfDisplayAttributeProviderVtbl g_stYwDispAttrProvVtbl;

HRESULT yw_tsf_qi_impl(dm_io yw_tsf_svc_st *pstSvc, dm_in REFIID riid, dm_out void **ppv);
ULONG yw_tsf_addref_impl(dm_io yw_tsf_svc_st *pstSvc);
ULONG yw_tsf_release_impl(dm_io yw_tsf_svc_st *pstSvc);

void yw_tsf_request_edit(dm_io yw_tsf_svc_st *pstSvc, dm_in ITfContext *pCtx,
                         dm_in yw_edit_kind_et eKind, dm_in const char *pcCommitUtf8,
                         dm_in const char *pcPreeditUtf8, dm_in uint32 u32Reserved);
/* YW-047: 接管 pOwnedComp 所有权，优先同步（锁冲突退化异步）落盘提交并规范 EndComposition，保证零泄漏 */
void yw_tsf_finalize_composition(dm_io yw_tsf_svc_st *pstSvc, dm_in ITfContext *pCtx,
                                 dm_in ITfComposition *pOwnedComp, dm_in const char *pcCommitUtf8);

#endif /* YW_TSF_INTERNAL_H */
