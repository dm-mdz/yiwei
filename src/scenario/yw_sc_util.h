/**
 ******************************************************************************
 * @file    yw_sc_util.h
 * @brief   IPC 场景公共 TLV 应答内联辅助。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_SC_UTIL_H
#define YW_SC_UTIL_H

#include <dm.h>
#include <dm/link.h>
#include <dm/tlv.h>

#ifdef __cplusplus
extern "C"
{
#endif

static inline void yw_sc_reply_tlv(dm_in dm_conn_id_t u64ConnID, dm_in uint32 u32ReqID,
                                   dm_in int32 i32Status, dm_in const dm_tlv_wr_st *pstWr)
{
  if (!dm_tlv_wr_ok(pstWr))
  {
    (void)dm_link_response(u64ConnID, u32ReqID, DM_OVERFLOW, NULL, 0u);
    return;
  }
  (void)dm_link_response(u64ConnID, u32ReqID, i32Status, pstWr->pu8Buf,
                         (uint32)dm_tlv_wr_len(pstWr));
  return;
}

#ifdef __cplusplus
}
#endif

#endif /* YW_SC_UTIL_H */
