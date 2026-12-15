/**
 ******************************************************************************
 * @file    yw_win_voice_bar.c
 * @brief   1:1 Mac 双层语音底药丸 (108x38) + 6px 上方顶气泡（带 10x5 下三角）实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_win_voice_bar.h"
#include "yw_shell_voice_text.h"
#include "yw_win_gfx.h"
#include "yw_win_menu.h"
#include "yw_win_voice_coord.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define YW__VBAR_CLASS L"YiweiWinVoiceBarClass"
#define YW__VBAR_MENU_CLASS L"YiweiWinVoiceBarMenuClass"
#define YW__VBAR_REG_PATH L"Software\\Yiwei"
#define YW__VBAR_REG_REL_X L"VoiceBarRelX1000"
#define YW__VBAR_REG_BOT_DIP L"VoiceBarBotDip"
#define YW__VBAR_REG_X L"VoiceBarX"
#define YW__VBAR_REG_Y L"VoiceBarY"
#define YW__VBAR_TOAST_TIMER_ID 1u
#define YW__VBAR_TAIL_MAX_CHARS 16u
#define YW__VBAR_COPY_MAX_BYTES 32768u
#define YW__VBAR_COPIED_MS 2500u
#define YW__VBAR_RECOPIED_MS 1500u

#define YW__VBAR_IDM_LANG_AUTO 6100u
#define YW__VBAR_IDM_LANG_ZH 6101u
#define YW__VBAR_IDM_LANG_EN 6102u
#define YW__VBAR_IDM_CANCEL 6103u
#define YW__VBAR_IDM_MIC_BASE 6200u
#define YW__VBAR_IDM_MIC_OFFLINE 6299u

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0u
#endif

struct yw_win_voice_bar
{
  HINSTANCE hInst;
  HWND hwnd;
  HWND hwndMenu;
  yw_win_voice_bar_ops_st stOps;

  uint8 u8VoiceState;
  uint8 u8VoiceLang;
  uint64 u64LastUtterID;
  char acMicDev[128];
  int bAppsLight;
  int bVisible;

  float fSmoothedEnv;
  float afBars[4];
  uint32 u32WaveTick;

  wchar_t awBubble[192];
  char *pcCopyUtf8;
  size_t uCopyLen;
  int bCopiedBtn;
  int bHasCopyBtn;
  RECT rcPill;
  RECT rcBubble;
  RECT rcCopyBtn;

  yw_win_vbar_rel_pos_st stRelPos; /* 屏内相对水平比例 (0..1000) + 距底 DIP 偏移 */
  HMONITOR hTargetMon;             /* 当前锁定目标显示器（连续显示与拖拽期间不跳屏） */
  uint32 u32RenderedDpi;           /* 最近一次渲染所使用的目标屏真实 DPI */
  int bRendering;                  /* UpdateLayeredWindow 期间重入保护 */
  POINT ptAnchor;                  /* 药丸底部中点屏幕物理坐标（气泡弹起时底部药丸纹丝不动） */
  int iWndW;
  int iWndH;
  int iMarginPx;

  int bDragging;
  int bDidDrag;
  POINT ptDragStart;
  POINT ptAnchorStart;
};

static void yw__vb_utf8_to_tail_clamped(dm_in const char *pcUtf8, dm_in size_t uMaxChars,
                                        dm_out wchar_t *pwOut, dm_in size_t uCap)
{
  char acStack[512];
  char *pcBuf = acStack;
  size_t uNeed = (uMaxChars * 4u) + 8u;

  if ((NULL == pwOut) || (0u == uCap))
  {
    return;
  }
  pwOut[0] = L'\0';
  if ((NULL == pcUtf8) || ('\0' == pcUtf8[0]) || (0u == uMaxChars))
  {
    return;
  }
  if (uNeed > sizeof(acStack))
  {
    pcBuf = (char *)malloc(uNeed);
    if (NULL == pcBuf)
    {
      return;
    }
  }
  else
  {
    uNeed = sizeof(acStack);
  }
  if (yw_shell_voice_tail_clamp_utf8(pcUtf8, uMaxChars, pcBuf, uNeed) > 0u)
  {
    (void)yw_win_utf8_to_wide(pcBuf, pwOut, uCap);
  }
  if (pcBuf != acStack)
  {
    free(pcBuf);
  }
}

static size_t yw__vb_utf8_cap_len(dm_in const char *pcSrc, dm_in size_t uSrcLen,
                                  dm_in size_t uMaxBytes)
{
  size_t uKeep = (uSrcLen <= uMaxBytes) ? uSrcLen : uMaxBytes;

  if ((NULL == pcSrc) || (0u == uKeep))
  {
    return 0u;
  }
  if (uKeep < uSrcLen)
  {
    while ((uKeep > 0u) && (0x80u == ((uint8)pcSrc[uKeep] & 0xC0u)))
    {
      uKeep--;
    }
  }
  if (uKeep > 0u)
  {
    size_t uPos = uKeep - 1u;
    size_t uCont = 0u;
    while ((uPos > 0u) && (0x80u == ((uint8)pcSrc[uPos] & 0xC0u)))
    {
      uPos--;
      uCont++;
    }
    if (0x80u == ((uint8)pcSrc[uPos] & 0xC0u))
    {
      return 0u;
    }
    {
      uint8 u8Lead = (uint8)pcSrc[uPos];
      size_t uNeed = 1u;
      if (0xC0u == (u8Lead & 0xE0u))
      {
        uNeed = 2u;
      }
      else if (0xE0u == (u8Lead & 0xF0u))
      {
        uNeed = 3u;
      }
      else if (0xF0u == (u8Lead & 0xF8u))
      {
        uNeed = 4u;
      }
      if ((uCont + 1u) < uNeed)
      {
        uKeep = uPos;
      }
    }
  }
  return uKeep;
}

static size_t yw__vb_utf8_tail_start(dm_in const char *pcSrc, dm_in size_t uSrcLen,
                                     dm_in size_t uMaxBytes)
{
  size_t uStart = 0u;

  if ((NULL == pcSrc) || (0u == uSrcLen) || (uSrcLen <= uMaxBytes))
  {
    return 0u;
  }
  if (0u == uMaxBytes)
  {
    return uSrcLen;
  }
  uStart = uSrcLen - uMaxBytes;
  while ((uStart < uSrcLen) && (0x80u == ((uint8)pcSrc[uStart] & 0xC0u)))
  {
    uStart++;
  }
  return uStart;
}

size_t yw_win_voice_accum_append(dm_io char *pcAccum, dm_in size_t uAccumCap,
                                 dm_in const char *pcSeg)
{
  size_t uCurLen = 0u;
  size_t uSegLen = 0u;
  size_t uAvail = 0u;
  size_t uAdd = 0u;

  if ((NULL == pcAccum) || (0u == uAccumCap))
  {
    return 0u;
  }
  pcAccum[uAccumCap - 1u] = '\0';
  uCurLen = strlen(pcAccum);
  if ((NULL == pcSeg) || ('\0' == pcSeg[0]))
  {
    return uCurLen;
  }
  if (uCurLen >= (uAccumCap - 1u))
  {
    return uCurLen;
  }
  uSegLen = strlen(pcSeg);
  uAvail = (uAccumCap - 1u) - uCurLen;
  uAdd = yw__vb_utf8_cap_len(pcSeg, uSegLen, uAvail);
  if (uAdd > 0u)
  {
    memcpy(pcAccum + uCurLen, pcSeg, uAdd);
    uCurLen += uAdd;
    pcAccum[uCurLen] = '\0';
  }
  return uCurLen;
}

size_t yw_win_voice_accum_compose_preview(dm_in const char *pcAccum, dm_in const char *pcRaw,
                                          dm_out char *pcOut, dm_in size_t uOutCap)
{
  size_t uMax = 0u;
  size_t uAccLen = ((NULL != pcAccum) && ('\0' != pcAccum[0])) ? strlen(pcAccum) : 0u;
  size_t uRawLen = ((NULL != pcRaw) && ('\0' != pcRaw[0])) ? strlen(pcRaw) : 0u;
  size_t uOutLen = 0u;

  if ((NULL == pcOut) || (0u == uOutCap))
  {
    return 0u;
  }
  pcOut[0] = '\0';
  uMax = uOutCap - 1u;
  if (0u == uMax)
  {
    return 0u;
  }
  if ((uAccLen + uRawLen) <= uMax)
  {
    if (uAccLen > 0u)
    {
      memcpy(pcOut, pcAccum, uAccLen);
      uOutLen += uAccLen;
    }
    if (uRawLen > 0u)
    {
      memcpy(pcOut + uOutLen, pcRaw, uRawLen);
      uOutLen += uRawLen;
    }
    pcOut[uOutLen] = '\0';
    return uOutLen;
  }
  /* 超过预览缓冲上限时优先保尾部流式文本（按 UTF-8 码点边界截齐） */
  if (uRawLen >= uMax)
  {
    size_t uStart = yw__vb_utf8_tail_start(pcRaw, uRawLen, uMax);
    uOutLen = uRawLen - uStart;
    if (uOutLen > 0u)
    {
      memcpy(pcOut, pcRaw + uStart, uOutLen);
    }
    pcOut[uOutLen] = '\0';
    return uOutLen;
  }
  {
    size_t uAccBudget = uMax - uRawLen;
    size_t uStart = yw__vb_utf8_tail_start(pcAccum, uAccLen, uAccBudget);
    size_t uAccTake = uAccLen - uStart;
    if (uAccTake > 0u)
    {
      memcpy(pcOut, pcAccum + uStart, uAccTake);
      uOutLen += uAccTake;
    }
    if (uRawLen > 0u)
    {
      memcpy(pcOut + uOutLen, pcRaw, uRawLen);
      uOutLen += uRawLen;
    }
    pcOut[uOutLen] = '\0';
  }
  return uOutLen;
}

yw_win_vbar_dual_act_et yw_win_voice_bubble_decide_after_deliver(dm_in int iDeliverRes,
                                                                  dm_in uint8 u8VoiceState,
                                                                  dm_in int bHasCopyAccum)
{
  if (((int)YW_VC_DELIVER_TSF == iDeliverRes) || ((int)YW_VC_DELIVER_SENDINPUT == iDeliverRes))
  {
    return YW_VBAR_DUAL_CLEAR_BUBBLE;
  }
  if ((int)YW_VC_DELIVER_COPIED == iDeliverRes)
  {
    return ((uint8)YW_WIN_VST_IDLE == u8VoiceState) ? YW_VBAR_DUAL_SHOW_COPIED
                                                    : YW_VBAR_DUAL_UPDATE_PREVIEW;
  }
  if (0 == bHasCopyAccum)
  {
    return YW_VBAR_DUAL_CLEAR_BUBBLE;
  }
  if ((uint8)YW_WIN_VST_IDLE == u8VoiceState)
  {
    return YW_VBAR_DUAL_SHOW_COPIED;
  }
  return YW_VBAR_DUAL_NONE;
}

static void yw__vb_clear_copy_buf(dm_io yw_win_voice_bar_t *pstBar)
{
  if (NULL == pstBar)
  {
    return;
  }
  if (NULL != pstBar->pcCopyUtf8)
  {
    SecureZeroMemory(pstBar->pcCopyUtf8, pstBar->uCopyLen + 1u);
    free(pstBar->pcCopyUtf8);
    pstBar->pcCopyUtf8 = NULL;
  }
  pstBar->uCopyLen = 0u;
  return;
}

static void yw__vb_set_copy_buf(dm_io yw_win_voice_bar_t *pstBar, dm_in const char *pcUtf8)
{
  size_t uLen = 0u;
  size_t uKeep = 0u;
  char *pcNew = NULL;

  yw__vb_clear_copy_buf(pstBar);
  if ((NULL == pstBar) || (NULL == pcUtf8) || ('\0' == pcUtf8[0]))
  {
    return;
  }
  uLen = strlen(pcUtf8);
  uKeep = yw__vb_utf8_cap_len(pcUtf8, uLen, YW__VBAR_COPY_MAX_BYTES);
  if (0u == uKeep)
  {
    return;
  }
  pcNew = (char *)malloc(uKeep + 1u);
  if (NULL == pcNew)
  {
    return;
  }
  memcpy(pcNew, pcUtf8, uKeep);
  pcNew[uKeep] = '\0';
  pstBar->pcCopyUtf8 = pcNew;
  pstBar->uCopyLen = uKeep;
  return;
}

static int yw__vb_sc(dm_in float fScale, dm_in float fDip)
{
  return (int)lroundf(fDip * fScale);
}

void yw_win_voice_bar_clamp_anchor_in_rect(dm_in const yw_win_rect_i32_st *pstWork, dm_in int iWndW,
                                           dm_in int iWndH, dm_in int iMarginPx,
                                           dm_in int32 i32AnchorX, dm_in int32 i32AnchorY,
                                           dm_out int32 *pi32OutAnchorX,
                                           dm_out int32 *pi32OutAnchorY, dm_out int32 *pi32OutDstX,
                                           dm_out int32 *pi32OutDstY)
{
  int32 i32DstX = i32AnchorX - (int32)(iWndW / 2);
  int32 i32DstY = i32AnchorY - (int32)(iWndH - iMarginPx);
  int32 i32MaxX = 0;
  int32 i32MaxY = 0;

  if (NULL != pstWork)
  {
    i32MaxX = pstWork->i32Right - (int32)iWndW;
    i32MaxY = pstWork->i32Bottom - (int32)iWndH;
    if (i32MaxX < pstWork->i32Left)
    {
      i32MaxX = pstWork->i32Left;
    }
    if (i32MaxY < pstWork->i32Top)
    {
      i32MaxY = pstWork->i32Top;
    }
    if (i32DstX < pstWork->i32Left)
    {
      i32DstX = pstWork->i32Left;
    }
    else if (i32DstX > i32MaxX)
    {
      i32DstX = i32MaxX;
    }
    if (i32DstY < pstWork->i32Top)
    {
      i32DstY = pstWork->i32Top;
    }
    else if (i32DstY > i32MaxY)
    {
      i32DstY = i32MaxY;
    }
  }
  if (NULL != pi32OutDstX)
  {
    *pi32OutDstX = i32DstX;
  }
  if (NULL != pi32OutDstY)
  {
    *pi32OutDstY = i32DstY;
  }
  if (NULL != pi32OutAnchorX)
  {
    *pi32OutAnchorX = i32DstX + (int32)(iWndW / 2);
  }
  if (NULL != pi32OutAnchorY)
  {
    *pi32OutAnchorY = i32DstY + (int32)(iWndH - iMarginPx);
  }
  return;
}

void yw_win_voice_bar_map_rel_to_origin(dm_in const yw_win_vbar_rel_pos_st *pstRel,
                                        dm_in const yw_win_rect_i32_st *pstWork,
                                        dm_in uint32 u32Dpi, dm_in int iWndW, dm_in int iWndH,
                                        dm_in int iMarginPx, dm_out int32 *pi32OutAnchorX,
                                        dm_out int32 *pi32OutAnchorY, dm_out int32 *pi32OutDstX,
                                        dm_out int32 *pi32OutDstY)
{
  uint32 u32RelX = (NULL != pstRel) ? pstRel->u32RelX1000 : YW_WIN_VBAR_DEFAULT_REL_X1000;
  int32 i32BotDip = (NULL != pstRel) ? pstRel->i32BotDip : YW_WIN_VBAR_DEFAULT_BOT_DIP;
  int32 i32WorkW = 0;
  int32 i32AnchorX = 0;
  int32 i32AnchorY = 0;

  if (u32RelX > YW_WIN_VBAR_REL_X_MAX)
  {
    u32RelX = YW_WIN_VBAR_REL_X_MAX;
  }
  if (i32BotDip < 0)
  {
    i32BotDip = 0;
  }
  if (NULL != pstWork)
  {
    i32WorkW = pstWork->i32Right - pstWork->i32Left;
    if (i32WorkW < 0)
    {
      i32WorkW = 0;
    }
    i32AnchorX =
        pstWork->i32Left + (int32)(((int64)i32WorkW * (int64)u32RelX + 500) / 1000);
    i32AnchorY = pstWork->i32Bottom - (int32)yw_win_scale_dip((int)i32BotDip, u32Dpi);
  }
  yw_win_voice_bar_clamp_anchor_in_rect(pstWork, iWndW, iWndH, iMarginPx, i32AnchorX, i32AnchorY,
                                        pi32OutAnchorX, pi32OutAnchorY, pi32OutDstX, pi32OutDstY);
  return;
}

void yw_win_voice_bar_anchor_to_rel(dm_in int32 i32AnchorX, dm_in int32 i32AnchorY,
                                    dm_in const yw_win_rect_i32_st *pstWork, dm_in uint32 u32Dpi,
                                    dm_out yw_win_vbar_rel_pos_st *pstRelOut)
{
  uint32 u32SafeDpi = (u32Dpi >= 96u) ? u32Dpi : 96u;
  int32 i32WorkW = 0;
  int32 i32WorkH = 0;
  int64 i64Dx = 0;
  int64 i64BotPx = 0;
  uint32 u32RelX = YW_WIN_VBAR_DEFAULT_REL_X1000;
  int32 i32BotDip = YW_WIN_VBAR_DEFAULT_BOT_DIP;

  if (NULL == pstRelOut)
  {
    return;
  }
  if (NULL == pstWork)
  {
    pstRelOut->u32RelX1000 = YW_WIN_VBAR_DEFAULT_REL_X1000;
    pstRelOut->i32BotDip = YW_WIN_VBAR_DEFAULT_BOT_DIP;
    return;
  }
  i32WorkW = pstWork->i32Right - pstWork->i32Left;
  i32WorkH = pstWork->i32Bottom - pstWork->i32Top;
  if (i32WorkW > 0)
  {
    i64Dx = (int64)i32AnchorX - (int64)pstWork->i32Left;
    if (i64Dx < 0)
    {
      i64Dx = 0;
    }
    else if (i64Dx > (int64)i32WorkW)
    {
      i64Dx = (int64)i32WorkW;
    }
    u32RelX = (uint32)((i64Dx * 1000 + (int64)(i32WorkW / 2)) / (int64)i32WorkW);
    if (u32RelX > YW_WIN_VBAR_REL_X_MAX)
    {
      u32RelX = YW_WIN_VBAR_REL_X_MAX;
    }
  }
  i64BotPx = (int64)pstWork->i32Bottom - (int64)i32AnchorY;
  if (i64BotPx < 0)
  {
    i64BotPx = 0;
  }
  if ((i32WorkH > 0) && (i64BotPx > (int64)i32WorkH))
  {
    i64BotPx = (int64)i32WorkH;
  }
  i32BotDip = (int32)((i64BotPx * 96 + (int64)(u32SafeDpi / 2u)) / (int64)u32SafeDpi);
  if (i32BotDip < 0)
  {
    i32BotDip = 0;
  }
  pstRelOut->u32RelX1000 = u32RelX;
  pstRelOut->i32BotDip = i32BotDip;
  return;
}

static void yw__vb_save_rel_pos_reg(dm_in const yw_win_voice_bar_t *pstBar)
{
  if (NULL != pstBar)
  {
    POINT ptRel;
    ptRel.x = (LONG)pstBar->stRelPos.u32RelX1000;
    ptRel.y = (LONG)pstBar->stRelPos.i32BotDip;
    yw_win_reg_save_xy(YW__VBAR_REG_PATH, YW__VBAR_REG_REL_X, YW__VBAR_REG_BOT_DIP, ptRel);
  }
  return;
}

static void yw__vb_load_rel_pos_reg(dm_io yw_win_voice_bar_t *pstBar)
{
  POINT ptSaved = {0, 0};

  if (NULL == pstBar)
  {
    return;
  }
  pstBar->stRelPos.u32RelX1000 = YW_WIN_VBAR_DEFAULT_REL_X1000;
  pstBar->stRelPos.i32BotDip = YW_WIN_VBAR_DEFAULT_BOT_DIP;

  if (0 !=
      yw_win_reg_load_xy(YW__VBAR_REG_PATH, YW__VBAR_REG_REL_X, YW__VBAR_REG_BOT_DIP, &ptSaved))
  {
    int32 i32RelX = (int32)ptSaved.x;
    int32 i32Bot = (int32)ptSaved.y;
    if (i32RelX < 0)
    {
      i32RelX = 0;
    }
    else if (i32RelX > (int32)YW_WIN_VBAR_REL_X_MAX)
    {
      i32RelX = (int32)YW_WIN_VBAR_REL_X_MAX;
    }
    if (i32Bot < 0)
    {
      i32Bot = 0;
    }
    else if (i32Bot > 10000)
    {
      i32Bot = 10000;
    }
    pstBar->stRelPos.u32RelX1000 = (uint32)i32RelX;
    pstBar->stRelPos.i32BotDip = i32Bot;
    return;
  }

  /* 兼容迁移老注册表项 (VoiceBarX, VoiceBarY) -> 相对坐标 (VoiceBarRelX1000, VoiceBarBotDip) */
  if (0 != yw_win_reg_load_xy(YW__VBAR_REG_PATH, YW__VBAR_REG_X, YW__VBAR_REG_Y, &ptSaved))
  {
    HMONITOR hMon = MonitorFromPoint(ptSaved, MONITOR_DEFAULTTONEAREST);
    MONITORINFO stMi;
    memset(&stMi, 0, sizeof(stMi));
    stMi.cbSize = (DWORD)sizeof(stMi);
    if ((NULL != hMon) && GetMonitorInfoW(hMon, &stMi) && PtInRect(&stMi.rcWork, ptSaved))
    {
      yw_win_rect_i32_st stWork;
      stWork.i32Left = (int32)stMi.rcWork.left;
      stWork.i32Top = (int32)stMi.rcWork.top;
      stWork.i32Right = (int32)stMi.rcWork.right;
      stWork.i32Bottom = (int32)stMi.rcWork.bottom;
      yw_win_voice_bar_anchor_to_rel((int32)ptSaved.x, (int32)ptSaved.y, &stWork,
                                     yw_win_monitor_dpi_u32(hMon), &pstBar->stRelPos);
      yw__vb_save_rel_pos_reg(pstBar);
    }
  }
  return;
}

static HMONITOR yw__vb_pick_active_monitor(void)
{
  HWND hwndFg = GetForegroundWindow();
  DWORD dwSelfPid = GetCurrentProcessId();
  DWORD dwFgPid = 0u;
  DWORD dwFgTid = 0u;
  HMONITOR hMon = NULL;

  /* 1. 优先解析外部前台窗口的输入光标所在屏；2. 次选该前台窗口所在屏 */
  if ((NULL != hwndFg) && IsWindow(hwndFg) && (hwndFg != GetShellWindow()) && !IsIconic(hwndFg))
  {
    dwFgTid = GetWindowThreadProcessId(hwndFg, &dwFgPid);
    if ((0u != dwFgTid) && (dwFgPid != dwSelfPid))
    {
      GUITHREADINFO stGti;
      memset(&stGti, 0, sizeof(stGti));
      stGti.cbSize = (DWORD)sizeof(stGti);
      if (GetGUIThreadInfo(dwFgTid, &stGti) && (NULL != stGti.hwndCaret) &&
          IsWindow(stGti.hwndCaret) &&
          ((stGti.rcCaret.right > stGti.rcCaret.left) ||
           (stGti.rcCaret.bottom > stGti.rcCaret.top)))
      {
        POINT ptCaret;
        ptCaret.x = (stGti.rcCaret.left + stGti.rcCaret.right) / 2;
        ptCaret.y = (stGti.rcCaret.top + stGti.rcCaret.bottom) / 2;
        if (ClientToScreen(stGti.hwndCaret, &ptCaret))
        {
          hMon = MonitorFromPoint(ptCaret, MONITOR_DEFAULTTONEAREST);
          if (NULL != hMon)
          {
            return hMon;
          }
        }
      }
      hMon = MonitorFromWindow(hwndFg, MONITOR_DEFAULTTONEAREST);
      if (NULL != hMon)
      {
        return hMon;
      }
    }
  }

  /* 3. 兜底当前鼠标指针所在屏 */
  {
    POINT ptCur = {0, 0};
    if (GetCursorPos(&ptCur))
    {
      hMon = MonitorFromPoint(ptCur, MONITOR_DEFAULTTONEAREST);
      if (NULL != hMon)
      {
        return hMon;
      }
    }
  }
  {
    POINT ptZero = {0, 0};
    return MonitorFromPoint(ptZero, MONITOR_DEFAULTTOPRIMARY);
  }
}

static void yw__vb_query_mon_work(dm_in HMONITOR hMon, dm_out yw_win_rect_i32_st *pstWorkOut)
{
  MONITORINFO stMi;

  memset(&stMi, 0, sizeof(stMi));
  stMi.cbSize = (DWORD)sizeof(stMi);
  if ((NULL == hMon) || !GetMonitorInfoW(hMon, &stMi))
  {
    memset(&stMi.rcWork, 0, sizeof(stMi.rcWork));
    (void)SystemParametersInfoW(SPI_GETWORKAREA, 0u, &stMi.rcWork, 0u);
  }
  pstWorkOut->i32Left = (int32)stMi.rcWork.left;
  pstWorkOut->i32Top = (int32)stMi.rcWork.top;
  pstWorkOut->i32Right = (int32)stMi.rcWork.right;
  pstWorkOut->i32Bottom = (int32)stMi.rcWork.bottom;
  return;
}

static void yw__vb_warn_text(dm_in uint8 u8State, dm_in int32 i32Warn, dm_out wchar_t *pwOut,
                             dm_in size_t uCap)
{
  const wchar_t *pwMsg = L"";
  if (((uint8)YW_WIN_VST_REC == u8State) && (YW_ERR_MIC_BUSY == i32Warn))
  {
    /* YW-064: REC 态非阻塞轻提示（所选麦克风不可用，已切回系统默认），不打断录音 */
    pwMsg = L"\x6240\x9009\x9EA6\x514B\x98CE\x4E0D\x53EF\x7528\xFF0C\x5DF2\x5207\x56DE\x7CFB\x7EDF\x9ED8\x8BA4";
    (void)lstrcpynW(pwOut, pwMsg, (int)uCap);
    return;
  }
  switch (i32Warn)
  {
  case YW_ERR_MIC_PERM:
    pwMsg = L"\x8BF7\x5728\x7CFB\x7EDF\x8BBE\x7F6E\x4E2D\x5141\x8BB8\x9EA6\x514B\x98CE\x6743\x9650";
    break;
  case YW_ERR_MIC_BUSY:
    pwMsg = L"\x9EA6\x514B\x98CE\x4E0D\x53EF\x7528\x6216\x88AB\x5360\x7528";
    break;
  case YW_ERR_VOICE_EMPTY:
    pwMsg = L"\x672A\x68C0\x6D4B\x5230\x6709\x6548\x8BED\x97F3";
    break;
  case YW_ERR_VOICE_NOISE:
    pwMsg = L"\x73AF\x5883\x566A\x97F3\x8F83\x5927\xFF0C\x8BF7\x91CD\x8BD5";
    break;
  case YW_ERR_VOICE_TIME_WARN:
    pwMsg = L"\x5355\x6B21\x5F55\x97F3\x63A5\x8FD1\x4E0A\x9650";
    break;
  case YW_ERR_MODEL_MISSING:
    pwMsg = L"\x8BF7\x5148\x5728\x8BBE\x7F6E\x9762\x677F\x4E0B\x8F7D\x8BED\x97F3\x6A21\x578B";
    break;
  case YW_ERR_MODEL_TAMPERED:
    pwMsg = L"\x8BED\x97F3\x6A21\x578B\x6821\x9A8C\x5931\x8D25\xFF0C\x8BF7\x91CD\x65B0\x4E0B\x8F7D";
    break;
  case YW_ERR_SECURE_FIELD:
    pwMsg = L"\x5BC6\x7801\x6846\x5185\x5DF2\x7981\x7528\x8BED\x97F3\x8F93\x5165";
    break;
  default:
    if (0 != i32Warn)
    {
      (void)_snwprintf(pwOut, uCap, L"\x8BED\x97F3\x5F02\x5E38 (%d)", (int)i32Warn);
      pwOut[uCap - 1u] = L'\0';
      return;
    }
    break;
  }
  (void)lstrcpynW(pwOut, pwMsg, (int)uCap);
  return;
}

static void yw__vb_draw_white_mic(dm_io uint8 *pu8Buf, dm_in int iW, dm_in int iH, dm_in float fCx,
                                  dm_in float fCy, dm_in float fScale)
{
  static const yw_gfx_rgb_st s_stWhite = {255u, 255u, 255u};
  static const yw_gfx_rgb_st s_stZero = {0u, 0u, 0u};
  /* 居中纯白线性麦标（胶囊头 6.4x10 DIP + U 型托架弧 + 底座，1:1 对齐 Mac） */
  RECT rcHead = {(int)lroundf(fCx - 3.2f * fScale), (int)lroundf(fCy - 8.0f * fScale),
                 (int)lroundf(fCx + 3.2f * fScale), (int)lroundf(fCy + 2.0f * fScale)};
  int iY = 0;
  int iX = 0;
  float fArcR = 5.4f * fScale;
  float fArcY = fCy - 1.2f * fScale;

  yw_gfx_fill_rrect(pu8Buf, iW, iH, rcHead, 3.2f * fScale, s_stWhite, 0.96f, 0, s_stZero, 0.0f);
  /* 下半托架弧 */
  for (iY = (int)floorf(fArcY); iY <= (int)ceilf(fArcY + fArcR + 2.0f * fScale); iY++)
  {
    for (iX = (int)floorf(fCx - fArcR - 2.0f * fScale);
         iX <= (int)ceilf(fCx + fArcR + 2.0f * fScale); iX++)
    {
      float fD = fabsf(hypotf((float)iX + 0.5f - fCx, (float)iY + 0.5f - fArcY) - fArcR);
      float fCov = 0.85f * fScale + 0.5f - fD;
      if (fCov > 0.0f)
      {
        yw_gfx_blend_px(pu8Buf, iW, iH, iX, iY, s_stWhite,
                        0.96f * ((fCov > 1.0f) ? 1.0f : fCov));
      }
    }
  }
  /* 竖杆与横底 */
  {
    RECT rcStem = {(int)lroundf(fCx - 0.8f * fScale), (int)lroundf(fArcY + fArcR),
                   (int)lroundf(fCx + 0.8f * fScale), (int)lroundf(fCy + 7.2f * fScale)};
    RECT rcBase = {(int)lroundf(fCx - 3.2f * fScale), (int)lroundf(fCy + 6.2f * fScale),
                   (int)lroundf(fCx + 3.2f * fScale), (int)lroundf(fCy + 7.8f * fScale)};
    yw_gfx_fill_rrect(pu8Buf, iW, iH, rcStem, 0.8f * fScale, s_stWhite, 0.96f, 0, s_stZero, 0.0f);
    yw_gfx_fill_rrect(pu8Buf, iW, iH, rcBase, 0.8f * fScale, s_stWhite, 0.96f, 0, s_stZero, 0.0f);
  }
  return;
}

static const wchar_t *yw__vb_badge_label(dm_in const yw_win_voice_bar_t *pstBar)
{
  return (0 != pstBar->bCopiedBtn) ? L"\x5DF2\x590D\x5236" : L"\x590D\x5236";
}

static void yw__vb_paint_bubble(dm_io yw_win_voice_bar_t *pstBar, dm_in HDC hScreen,
                                dm_io uint8 *pu8Px, dm_in int iWndW, dm_in int iWndH,
                                dm_in int iMargin, dm_in int iBubW, dm_in int iBubH,
                                dm_in int iBadgeW, dm_in int bHasPill, dm_in int bDark,
                                dm_in float fScale)
{
  static const yw_gfx_rgb_st s_stGold = YW_GFX_RGB_INIT_HEX(YW_SHELL_COLOR_REED_GOLD_HEX);
  static const yw_gfx_rgb_st s_stZero = {0u, 0u, 0u};
  int iMidX = iWndW / 2;
  RECT rcBub = {iMidX - iBubW / 2, iMargin, iMidX + iBubW / 2, iMargin + iBubH};
  float fRad = (0 != bHasPill) ? (10.0f * fScale) : ((float)iBubH * 0.5f);
  yw_gfx_rgb_st stBg =
      bDark ? yw_gfx_rgb(0x26u, 0x2Cu, 0x2Fu) : yw_gfx_rgb_hex(YW_SHELL_COLOR_PAPER_HEX);
  yw_gfx_rgb_st stBd = bDark ? yw_gfx_rgb(0x40u, 0x47u, 0x4Bu) : yw_gfx_rgb(0xDCu, 0xDCu, 0xD8u);
  yw_gfx_rgb_st stFg =
      bDark ? yw_gfx_rgb(0xF2u, 0xF2u, 0xF0u) : yw_gfx_rgb_hex(YW_SHELL_COLOR_INK_HEX);
  int iRightPad = (0 != pstBar->bHasCopyBtn) ? (iBadgeW + yw__vb_sc(fScale, 18.0f))
                                             : yw__vb_sc(fScale, 12.0f);
  RECT rcTxt = {rcBub.left + yw__vb_sc(fScale, 25.0f), rcBub.top, rcBub.right - iRightPad,
                rcBub.bottom};

  pstBar->rcBubble = rcBub;
  yw_gfx_fill_rrect(pu8Px, iWndW, iWndH, rcBub, fRad, stBg, 0.98f, 1, stBd, 0.90f);
  if (0 != bHasPill)
  {
    int iTriH = yw__vb_sc(fScale, 5.0f);
    int iDy = 0;
    for (iDy = 0; iDy < iTriH; iDy++)
    {
      int iSpan = (int)lroundf((float)(iTriH - iDy) * (5.0f * fScale) / (float)iTriH);
      int iTx = 0;
      for (iTx = iMidX - iSpan; iTx <= iMidX + iSpan; iTx++)
      {
        yw_gfx_blend_px(pu8Px, iWndW, iWndH, iTx, rcBub.bottom + iDy, stBg, 0.98f);
      }
    }
  }
  yw_gfx_fill_circle(pu8Px, iWndW, iWndH, (float)(rcBub.left + yw__vb_sc(fScale, 14.0f)),
                     (float)((rcBub.top + rcBub.bottom) / 2), 3.5f * fScale, s_stGold, 1.0f);
  yw_gfx_draw_text_aa_once(hScreen, pu8Px, iWndW, iWndH, rcTxt, pstBar->awBubble,
                           yw__vb_sc(fScale, 13.0f), FW_NORMAL, stFg, 1.0f, DT_LEFT | DT_VCENTER);

  if (0 != pstBar->bHasCopyBtn)
  {
    int iBtnH = yw__vb_sc(fScale, 22.0f);
    int iBtnW = (iBadgeW > 0) ? iBadgeW : yw__vb_sc(fScale, 48.0f);
    int iCy = (rcBub.top + rcBub.bottom) / 2;
    yw_gfx_rgb_st stBtnBg = bDark ? s_stGold : yw_gfx_rgb_hex(YW_SHELL_COLOR_INK_HEX);
    yw_gfx_rgb_st stBtnFg =
        bDark ? yw_gfx_rgb(0x11u, 0x11u, 0x11u) : yw_gfx_rgb_hex(YW_SHELL_COLOR_PAPER_HEX);
    pstBar->rcCopyBtn.left = rcBub.right - yw__vb_sc(fScale, 10.0f) - iBtnW;
    pstBar->rcCopyBtn.top = iCy - iBtnH / 2;
    pstBar->rcCopyBtn.right = rcBub.right - yw__vb_sc(fScale, 10.0f);
    pstBar->rcCopyBtn.bottom = pstBar->rcCopyBtn.top + iBtnH;
    yw_gfx_fill_rrect(pu8Px, iWndW, iWndH, pstBar->rcCopyBtn, 5.0f * fScale, stBtnBg, 1.0f, 0,
                      s_stZero, 0.0f);
    yw_gfx_draw_text_aa_once(hScreen, pu8Px, iWndW, iWndH, pstBar->rcCopyBtn,
                             yw__vb_badge_label(pstBar), yw__vb_sc(fScale, 11.5f), FW_SEMIBOLD,
                             stBtnFg, 1.0f, DT_CENTER | DT_VCENTER);
  }
  return;
}

static void yw__vb_paint_pill(dm_io yw_win_voice_bar_t *pstBar, dm_in HDC hScreen,
                              dm_io uint8 *pu8Px, dm_in int iWndW, dm_in int iWndH,
                              dm_in int iMargin, dm_in int iPillW, dm_in int iPillH, dm_in int bDark,
                              dm_in float fScale)
{
  static const yw_gfx_rgb_st s_stGold = YW_GFX_RGB_INIT_HEX(YW_SHELL_COLOR_REED_GOLD_HEX);
  static const yw_gfx_rgb_st s_stWhite = YW_GFX_RGB_INIT_HEX(YW_SHELL_COLOR_PAPER_HEX);
  static const yw_gfx_rgb_st s_stZero = {0u, 0u, 0u};
  int iMidX = iWndW / 2;
  int iPillTop = iWndH - iMargin - iPillH;
  RECT rcPill = {iMidX - iPillW / 2, iPillTop, iMidX + iPillW / 2, iPillTop + iPillH};
  float fPillMidY = 0.5f * (float)(rcPill.top + rcPill.bottom);
  int bRec = ((uint8)YW_WIN_VST_REC == pstBar->u8VoiceState) ? 1 : 0;
  yw_gfx_rgb_st stFill = bDark ? yw_gfx_rgb(38u, 41u, 48u) : yw_gfx_rgb(28u, 31u, 38u);
  yw_gfx_rgb_st stBd = (0 != bRec) ? s_stGold : s_stWhite;

  pstBar->rcPill = rcPill;
  yw_gfx_fill_rrect(pu8Px, iWndW, iWndH, rcPill, (float)iPillH * 0.5f, stFill,
                    bDark ? 0.96f : 0.95f, 1, stBd, (0 != bRec) ? 0.55f : 0.16f);

  if (0 != bRec)
  {
    static const float s_afW[4] = {1.00f, 0.88f, 0.72f, 0.56f};
    static const float s_afBreath[4] = {1.70f, 1.45f, 1.15f, 0.85f};
    int iK = 0;

    yw__vb_draw_white_mic(pu8Px, iWndW, iWndH, (float)iMidX, fPillMidY, fScale);
    for (iK = 0; iK < 4; iK++)
    {
      float fLvl = pstBar->afBars[iK];
      float fPhase = (float)pstBar->u32WaveTick * 0.20f - (float)iK * 0.85f;
      float fBreath = 3.6f + s_afBreath[iK] * (1.0f + sinf(fPhase));
      float fNorm = (fLvl < 0.0f) ? 0.0f : ((fLvl > 100.0f) ? 1.0f : (fLvl / 100.0f));
      float fSpeech = 4.0f + 22.0f * fNorm * s_afW[iK];
      float fBh = ((fSpeech > fBreath) ? fSpeech : fBreath) * fScale;
      float fBw = 3.5f * fScale;
      float fAlpha = (fLvl < 5.0f) ? 0.60f : 1.0f;
      float fRx = (float)iMidX + (10.0f + (float)iK * 6.5f) * fScale;
      float fLx = (float)iMidX - (10.0f + (float)iK * 6.5f) * fScale - fBw;
      RECT rcR = {(int)lroundf(fRx), (int)lroundf(fPillMidY - fBh * 0.5f),
                  (int)lroundf(fRx + fBw), (int)lroundf(fPillMidY + fBh * 0.5f)};
      RECT rcL = {(int)lroundf(fLx), (int)lroundf(fPillMidY - fBh * 0.5f),
                  (int)lroundf(fLx + fBw), (int)lroundf(fPillMidY + fBh * 0.5f)};
      yw_gfx_fill_rrect(pu8Px, iWndW, iWndH, rcR, 1.75f * fScale, s_stGold, fAlpha, 0, s_stZero,
                        0.0f);
      yw_gfx_fill_rrect(pu8Px, iWndW, iWndH, rcL, 1.75f * fScale, s_stGold, fAlpha, 0, s_stZero,
                        0.0f);
    }
  }
  else
  {
    /* VOI-07: ASR 态显示「转写中…」，苇金圆点 + 文案整体水平居中 */
    const wchar_t *pwAsr = L"\x8F6C\x5199\x4E2D\x2026";
    int iFontPx = yw__vb_sc(fScale, 12.0f);
    SIZE szAsr = yw_gfx_measure_text(hScreen, pwAsr, iFontPx, FW_SEMIBOLD);
    int iDotD = yw__vb_sc(fScale, 6.0f);
    int iDotGap = yw__vb_sc(fScale, 7.0f);
    int iTotalW = iDotD + iDotGap + szAsr.cx;
    int iStartX = iMidX - iTotalW / 2;
    RECT rcTxt = {iStartX + iDotD + iDotGap, rcPill.top, rcPill.right - yw__vb_sc(fScale, 6.0f),
                  rcPill.bottom};

    yw_gfx_fill_circle(pu8Px, iWndW, iWndH, (float)(iStartX + iDotD / 2), fPillMidY, 3.0f * fScale,
                       s_stGold, 1.0f);
    yw_gfx_draw_text_aa_once(hScreen, pu8Px, iWndW, iWndH, rcTxt, pwAsr, iFontPx, FW_SEMIBOLD,
                             s_stWhite, 1.0f, DT_LEFT | DT_VCENTER);
  }
  return;
}

static void yw__vb_render_ex(dm_io yw_win_voice_bar_t *pstBar, dm_in int bForceRepickMon)
{
  int bHasPill = (((uint8)YW_WIN_VST_REC == pstBar->u8VoiceState) ||
                  ((uint8)YW_WIN_VST_ASR == pstBar->u8VoiceState))
                     ? 1
                     : 0;
  int bHasBub = (L'\0' != pstBar->awBubble[0]) ? 1 : 0;
  HMONITOR hMon = NULL;
  MONITORINFO stMi;
  yw_win_rect_i32_st stWork;
  uint32 u32Dpi = 96u;
  float fScale = 1.0f;
  int iMargin = 0;
  int iPillW = 0;
  int iPillH = 0;
  int iBubW = 0;
  int iBubH = 0;
  int iBadgeW = 0;
  int iGap = 0;
  int iWndW = 0;
  int iWndH = 0;
  HDC hScreen = NULL;
  yw_gfx_surface_st stSurf;

  if ((NULL == pstBar->hwnd) || ((0 == bHasPill) && (0 == bHasBub)))
  {
    if (NULL != pstBar->hwnd)
    {
      (void)ShowWindow(pstBar->hwnd, SW_HIDE);
    }
    pstBar->bVisible = 0;
    pstBar->hTargetMon = NULL;
    pstBar->u32RenderedDpi = 0u;
    return;
  }
  if (0 != pstBar->bRendering)
  {
    return;
  }

  /* 渲染前先确定目标屏与目标屏真实 DPI，杜绝跨屏混 DPI 先按旧屏测量再挪屏导致的缩放失真 */
  if ((0 == pstBar->bDragging) &&
      ((0 != bForceRepickMon) || (0 == pstBar->bVisible) || (NULL == pstBar->hTargetMon)))
  {
    pstBar->hTargetMon = yw__vb_pick_active_monitor();
  }
  hMon = pstBar->hTargetMon;
  memset(&stMi, 0, sizeof(stMi));
  stMi.cbSize = (DWORD)sizeof(stMi);
  if ((NULL == hMon) || !GetMonitorInfoW(hMon, &stMi))
  {
    hMon = yw__vb_pick_active_monitor();
    pstBar->hTargetMon = hMon;
  }
  yw__vb_query_mon_work(hMon, &stWork);
  u32Dpi = (NULL != hMon) ? yw_win_monitor_dpi_u32(hMon) : yw_win_dpi_u32(pstBar->hwnd);
  fScale = (float)u32Dpi / 96.0f;
  iMargin = yw__vb_sc(fScale, 8.0f);
  iPillH = (0 != bHasPill) ? yw__vb_sc(fScale, 38.0f) : 0;

  hScreen = GetDC(NULL);
  if (NULL == hScreen)
  {
    return;
  }

  if (0 != bHasPill)
  {
    int iMinPillW = yw__vb_sc(fScale, 108.0f);
    if ((uint8)YW_WIN_VST_REC == pstBar->u8VoiceState)
    {
      iPillW = iMinPillW;
    }
    else
    {
      SIZE szAsr = yw_gfx_measure_text(hScreen, L"\x8F6C\x5199\x4E2D\x2026",
                                       yw__vb_sc(fScale, 12.0f), FW_SEMIBOLD);
      iPillW = szAsr.cx + yw__vb_sc(fScale, 36.0f);
      if (iPillW < iMinPillW) iPillW = iMinPillW;
    }
  }

  if (0 != bHasBub)
  {
    SIZE szTxt = yw_gfx_measure_text(hScreen, pstBar->awBubble, yw__vb_sc(fScale, 13.0f), FW_NORMAL);
    if (0 != pstBar->bHasCopyBtn)
    {
      SIZE szBadge = yw_gfx_measure_text(hScreen, yw__vb_badge_label(pstBar),
                                         yw__vb_sc(fScale, 11.5f), FW_SEMIBOLD);
      iBadgeW = szBadge.cx + yw__vb_sc(fScale, 16.0f);
      if (iBadgeW < yw__vb_sc(fScale, 42.0f)) iBadgeW = yw__vb_sc(fScale, 42.0f);
    }
    iBubW = yw__vb_sc(fScale, 38.0f) + szTxt.cx +
            ((0 != pstBar->bHasCopyBtn) ? (iBadgeW + yw__vb_sc(fScale, 14.0f)) : 0);
    if (iBubW > yw__vb_sc(fScale, 420.0f)) iBubW = yw__vb_sc(fScale, 420.0f);
    if (iBubW < yw__vb_sc(fScale, 116.0f)) iBubW = yw__vb_sc(fScale, 116.0f);
    iBubH = yw__vb_sc(fScale, (0 != bHasPill) ? 34.0f : 38.0f);
  }

  iGap = ((0 != bHasPill) && (0 != bHasBub)) ? yw__vb_sc(fScale, 6.0f) : 0;
  iWndW = ((iPillW > iBubW) ? iPillW : iBubW) + iMargin * 2;
  iWndH = iPillH + iGap + iBubH + iMargin * 2;
  pstBar->iWndW = iWndW;
  pstBar->iWndH = iWndH;
  pstBar->iMarginPx = iMargin;

  memset(&pstBar->rcPill, 0, sizeof(pstBar->rcPill));
  memset(&pstBar->rcBubble, 0, sizeof(pstBar->rcBubble));
  memset(&pstBar->rcCopyBtn, 0, sizeof(pstBar->rcCopyBtn));

  if (0 != yw_gfx_surface_init(&stSurf, hScreen, iWndW, iWndH))
  {
    int bDark = (0 == pstBar->bAppsLight) ? 1 : 0;
    int32 i32Ax = 0;
    int32 i32Ay = 0;
    int32 i32Dx = 0;
    int32 i32Dy = 0;
    POINT ptDst;

    if (0 != bHasBub)
    {
      yw__vb_paint_bubble(pstBar, hScreen, stSurf.pu8Bits, iWndW, iWndH, iMargin, iBubW, iBubH,
                          iBadgeW, bHasPill, bDark, fScale);
    }
    if (0 != bHasPill)
    {
      yw__vb_paint_pill(pstBar, hScreen, stSurf.pu8Bits, iWndW, iWndH, iMargin, iPillW, iPillH,
                        bDark, fScale);
    }

    yw_win_voice_bar_map_rel_to_origin(&pstBar->stRelPos, &stWork, u32Dpi, iWndW, iWndH, iMargin,
                                       &i32Ax, &i32Ay, &i32Dx, &i32Dy);
    pstBar->ptAnchor.x = (LONG)i32Ax;
    pstBar->ptAnchor.y = (LONG)i32Ay;
    ptDst.x = (LONG)i32Dx;
    ptDst.y = (LONG)i32Dy;

    pstBar->u32RenderedDpi = u32Dpi;
    pstBar->bRendering = 1;
    yw_gfx_present_layered(pstBar->hwnd, hScreen, &stSurf, ptDst);
    if (0 == pstBar->bVisible)
    {
      pstBar->bVisible = 1;
      (void)ShowWindow(pstBar->hwnd, SW_SHOWNOACTIVATE);
    }
    pstBar->bRendering = 0;
    yw_gfx_surface_fini(&stSurf);
  }
  (void)ReleaseDC(NULL, hScreen);
  return;
}

static void yw__vb_render(dm_io yw_win_voice_bar_t *pstBar)
{
  yw__vb_render_ex(pstBar, 0);
  return;
}

static void yw__vb_show_context_menu(dm_io yw_win_voice_bar_t *pstBar)
{
  yw_shell_p1_audio_dev_list_st stMics;
  HMENU hMenu = CreatePopupMenu();
  HMENU hMicSub = NULL;
  HWND hwndOwner = (NULL != pstBar->hwndMenu) ? pstBar->hwndMenu : pstBar->hwnd;
  POINT pt;
  UINT uCmd = 0u;
  int bActiveVoice = (((uint8)YW_WIN_VST_REC == pstBar->u8VoiceState) ||
                      ((uint8)YW_WIN_VST_ASR == pstBar->u8VoiceState))
                         ? 1
                         : 0;

  if (NULL == hMenu)
  {
    return;
  }
  (void)AppendMenuW(hMenu,
                    (YW_WIN_VOICE_LANG_AUTO == pstBar->u8VoiceLang) ? (MF_STRING | MF_CHECKED)
                                                                    : MF_STRING,
                    YW__VBAR_IDM_LANG_AUTO, L"\x4E2D\x82F1\x81EA\x52A8");
  (void)AppendMenuW(hMenu,
                    (YW_WIN_VOICE_LANG_ZH == pstBar->u8VoiceLang) ? (MF_STRING | MF_CHECKED)
                                                                  : MF_STRING,
                    YW__VBAR_IDM_LANG_ZH, L"\x4EC5\x4E2D\x6587");
  (void)AppendMenuW(hMenu,
                    (YW_WIN_VOICE_LANG_EN == pstBar->u8VoiceLang) ? (MF_STRING | MF_CHECKED)
                                                                  : MF_STRING,
                    YW__VBAR_IDM_LANG_EN, L"\x4EC5\x82F1\x6587");

  memset(&stMics, 0, sizeof(stMics));
  if (NULL != pstBar->stOps.pfSelectMic)
  {
    if (NULL != pstBar->stOps.pfQueryMics)
    {
      pstBar->stOps.pfQueryMics(pstBar->stOps.pvUser, &stMics);
    }
    hMicSub = yw_win_menu_build_mics(pstBar->acMicDev, &stMics, YW__VBAR_IDM_MIC_BASE,
                                     YW__VBAR_IDM_MIC_OFFLINE, 0);
    if (NULL != hMicSub)
    {
      (void)AppendMenuW(hMenu, MF_SEPARATOR, 0u, NULL);
      (void)AppendMenuW(hMenu, MF_POPUP, (UINT_PTR)hMicSub, L"\x9EA6\x514B\x98CE");
    }
  }

  if ((0 != bActiveVoice) && (NULL != pstBar->stOps.pfCancelVoice))
  {
    (void)AppendMenuW(hMenu, MF_SEPARATOR, 0u, NULL);
    (void)AppendMenuW(hMenu, MF_STRING, YW__VBAR_IDM_CANCEL, L"\x53D6\x6D88\x8BED\x97F3");
  }

  (void)GetCursorPos(&pt);
  uCmd = yw_win_menu_track(hwndOwner, hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt, 1);
  (void)DestroyMenu(hMenu);

  if ((YW__VBAR_IDM_LANG_AUTO == uCmd) || (YW__VBAR_IDM_LANG_ZH == uCmd) ||
      (YW__VBAR_IDM_LANG_EN == uCmd))
  {
    uint8 u8Lang = (uint8)(uCmd - YW__VBAR_IDM_LANG_AUTO);
    pstBar->u8VoiceLang = u8Lang;
    if (NULL != pstBar->stOps.pfSelectVoiceLang)
    {
      pstBar->stOps.pfSelectVoiceLang(pstBar->stOps.pvUser, u8Lang);
    }
  }
  else if (YW__VBAR_IDM_CANCEL == uCmd)
  {
    if (NULL != pstBar->stOps.pfCancelVoice)
    {
      pstBar->stOps.pfCancelVoice(pstBar->stOps.pvUser);
    }
  }
  else if (YW__VBAR_IDM_MIC_OFFLINE == uCmd)
  {
    if ((NULL != pstBar->stOps.pfSelectMic) && ('\0' != pstBar->acMicDev[0]))
    {
      pstBar->stOps.pfSelectMic(pstBar->stOps.pvUser, pstBar->acMicDev);
    }
  }
  else if ((uCmd >= YW__VBAR_IDM_MIC_BASE) && (NULL != pstBar->stOps.pfSelectMic))
  {
    if (YW__VBAR_IDM_MIC_BASE == uCmd)
    {
      pstBar->acMicDev[0] = '\0';
      pstBar->stOps.pfSelectMic(pstBar->stOps.pvUser, "");
    }
    else if ((uCmd - YW__VBAR_IDM_MIC_BASE - 1u) < stMics.u32Count)
    {
      const char *pcSel = stMics.astDevs[uCmd - YW__VBAR_IDM_MIC_BASE - 1u].acName;
      (void)snprintf(pstBar->acMicDev, sizeof(pstBar->acMicDev), "%s", pcSel);
      pstBar->stOps.pfSelectMic(pstBar->stOps.pvUser, pcSel);
    }
  }
  return;
}

static LRESULT CALLBACK yw__vb_wnd_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  yw_win_voice_bar_t *pstBar =
      (yw_win_voice_bar_t *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

  switch (uMsg)
  {
  case WM_CREATE:
  {
    CREATESTRUCTW *pstCs = (CREATESTRUCTW *)lParam;
    if (NULL != pstCs)
    {
      (void)SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)pstCs->lpCreateParams);
    }
    return 0;
  }
  case WM_MOUSEACTIVATE:
    return MA_NOACTIVATE;
  case WM_DPICHANGED:
    if ((NULL != pstBar) && (0 == pstBar->bRendering) && (0 != pstBar->bVisible))
    {
      yw__vb_render_ex(pstBar, 0);
    }
    return 0;
  case WM_DISPLAYCHANGE:
    if (NULL != pstBar)
    {
      pstBar->hTargetMon = NULL;
      if (0 != pstBar->bVisible)
      {
        yw__vb_render_ex(pstBar, 1);
      }
    }
    return 0;
  case WM_CAPTURECHANGED:
    if (NULL != pstBar)
    {
      int bWasDrag = ((0 != pstBar->bDragging) && (0 != pstBar->bDidDrag)) ? 1 : 0;
      pstBar->bDragging = 0;
      pstBar->bDidDrag = 0;
      if (0 != bWasDrag)
      {
        yw__vb_save_rel_pos_reg(pstBar);
      }
    }
    return 0;
  case WM_TIMER:
    if ((YW__VBAR_TOAST_TIMER_ID == wParam) && (NULL != pstBar))
    {
      (void)KillTimer(hwnd, YW__VBAR_TOAST_TIMER_ID);
      pstBar->awBubble[0] = L'\0';
      pstBar->bHasCopyBtn = 0;
      pstBar->bCopiedBtn = 0;
      yw__vb_clear_copy_buf(pstBar);
      yw__vb_render(pstBar);
    }
    return 0;
  case WM_RBUTTONUP:
    if (NULL != pstBar)
    {
      /* VOI-07: COPIED / TOAST 空闲态右键直接关闭气泡，绝不展示「取消语音」 */
      if (((uint8)YW_WIN_VST_REC != pstBar->u8VoiceState) &&
          ((uint8)YW_WIN_VST_ASR != pstBar->u8VoiceState))
      {
        yw_win_voice_bar_hide(pstBar);
      }
      else
      {
        yw__vb_show_context_menu(pstBar);
      }
    }
    return 0;
  case WM_LBUTTONDOWN:
    if (NULL != pstBar)
    {
      pstBar->bDragging = 1;
      pstBar->bDidDrag = 0;
      (void)GetCursorPos(&pstBar->ptDragStart);
      pstBar->ptAnchorStart = pstBar->ptAnchor;
      (void)SetCapture(hwnd);
    }
    return 0;
  case WM_MOUSEMOVE:
    if ((NULL != pstBar) && (0 != pstBar->bDragging))
    {
      POINT ptCur;
      int iDx = 0;
      int iDy = 0;
      (void)GetCursorPos(&ptCur);
      iDx = ptCur.x - pstBar->ptDragStart.x;
      iDy = ptCur.y - pstBar->ptDragStart.y;
      /* YW-044: 拖拽阈值按当前窗口 DPI 缩放为 5 DIP，高分屏消除轻点误拖 */
      if ((0 == pstBar->bDidDrag) &&
          (0 != yw_win_voice_bar_exceeds_drag(
                    iDx, iDy,
                    (pstBar->u32RenderedDpi >= 96u) ? pstBar->u32RenderedDpi
                                                    : yw_win_dpi_u32(hwnd))))
      {
        pstBar->bDidDrag = 1;
      }
      if ((0 != pstBar->bDidDrag) && (pstBar->iWndW > 0) && (pstBar->iWndH > 0))
      {
        POINT ptRawAnchor;
        HMONITOR hDragMon = NULL;
        yw_win_rect_i32_st stWork;
        uint32 u32DragDpi = 96u;
        int32 i32Ax = 0;
        int32 i32Ay = 0;
        int32 i32Dx = 0;
        int32 i32Dy = 0;

        ptRawAnchor.x = pstBar->ptAnchorStart.x + iDx;
        ptRawAnchor.y = pstBar->ptAnchorStart.y + iDy;
        hDragMon = MonitorFromPoint(ptRawAnchor, MONITOR_DEFAULTTONEAREST);
        yw__vb_query_mon_work(hDragMon, &stWork);
        u32DragDpi = (NULL != hDragMon) ? yw_win_monitor_dpi_u32(hDragMon) : yw_win_dpi_u32(hwnd);

        pstBar->hTargetMon = hDragMon;
        yw_win_voice_bar_clamp_anchor_in_rect(&stWork, pstBar->iWndW, pstBar->iWndH,
                                              pstBar->iMarginPx, (int32)ptRawAnchor.x,
                                              (int32)ptRawAnchor.y, &i32Ax, &i32Ay, &i32Dx,
                                              &i32Dy);
        pstBar->ptAnchor.x = (LONG)i32Ax;
        pstBar->ptAnchor.y = (LONG)i32Ay;
        yw_win_voice_bar_anchor_to_rel(i32Ax, i32Ay, &stWork, u32DragDpi, &pstBar->stRelPos);
        if (u32DragDpi != pstBar->u32RenderedDpi)
        {
          yw__vb_render_ex(pstBar, 0);
        }
        else
        {
          (void)SetWindowPos(hwnd, NULL, (int)i32Dx, (int)i32Dy, 0, 0,
                             SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
      }
    }
    return 0;
  case WM_LBUTTONUP:
    if (NULL != pstBar)
    {
      int bWasDragging = pstBar->bDragging;
      int bDidDrag = pstBar->bDidDrag;
      pstBar->bDragging = 0;
      pstBar->bDidDrag = 0;
      if (GetCapture() == hwnd)
      {
        (void)ReleaseCapture();
      }
      if ((0 != bWasDragging) && (0 != bDidDrag))
      {
        yw__vb_save_rel_pos_reg(pstBar);
        return 0;
      }
      /* 未拖拽单击：复制气泡重复制完整文本；录音态左键单击药丸停止录音触发转写 */
      if ((0 != pstBar->bHasCopyBtn) && (NULL != pstBar->pcCopyUtf8) &&
          ('\0' != pstBar->pcCopyUtf8[0]) && (NULL != pstBar->stOps.pfCopyText))
      {
        pstBar->stOps.pfCopyText(pstBar->stOps.pvUser, pstBar->pcCopyUtf8);
        pstBar->bCopiedBtn = 1;
        yw__vb_render(pstBar);
        (void)SetTimer(hwnd, YW__VBAR_TOAST_TIMER_ID, YW__VBAR_RECOPIED_MS, NULL);
        return 0;
      }
      if (((uint8)YW_WIN_VST_REC == pstBar->u8VoiceState) &&
          (NULL != pstBar->stOps.pfOnStopVoice))
      {
        pstBar->stOps.pfOnStopVoice(pstBar->stOps.pvUser);
      }
    }
    return 0;
  default:
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
  }
}

yw_win_voice_bar_t *yw_win_voice_bar_create(dm_in HINSTANCE hInst,
                                            dm_in const yw_win_voice_bar_ops_st *pstOps)
{
  yw_win_voice_bar_t *pstBar = (yw_win_voice_bar_t *)calloc(1u, sizeof(*pstBar));
  WNDCLASSEXW stWc;

  if ((NULL == pstBar) || (NULL == pstOps))
  {
    free(pstBar);
    return NULL;
  }
  pstBar->hInst = hInst;
  pstBar->stOps = *pstOps;
  pstBar->bAppsLight = yw_win_is_apps_light();
  yw__vb_load_rel_pos_reg(pstBar);

  memset(&stWc, 0, sizeof(stWc));
  stWc.cbSize = (UINT)sizeof(stWc);
  stWc.lpfnWndProc = yw__vb_wnd_proc;
  stWc.hInstance = hInst;
  stWc.hCursor = LoadCursorW(NULL, IDC_ARROW);
  stWc.lpszClassName = YW__VBAR_CLASS;
  (void)RegisterClassExW(&stWc);
  stWc.lpfnWndProc = DefWindowProcW;
  stWc.lpszClassName = YW__VBAR_MENU_CLASS;
  (void)RegisterClassExW(&stWc);

  pstBar->hwnd = CreateWindowExW(
      WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, YW__VBAR_CLASS, L"",
      WS_POPUP, 0, 0, 128, 56, NULL, NULL, hInst, pstBar);
  if (NULL == pstBar->hwnd)
  {
    free(pstBar);
    return NULL;
  }
  pstBar->hwndMenu = CreateWindowExW(WS_EX_TOOLWINDOW, YW__VBAR_MENU_CLASS, L"", WS_OVERLAPPED, 0,
                                     0, 0, 0, NULL, NULL, hInst, NULL);
  return pstBar;
}

void yw_win_voice_bar_destroy(dm_io yw_win_voice_bar_t *pstBar)
{
  if (NULL == pstBar)
  {
    return;
  }
  if (NULL != pstBar->hwndMenu)
  {
    (void)DestroyWindow(pstBar->hwndMenu);
    pstBar->hwndMenu = NULL;
  }
  if (NULL != pstBar->hwnd)
  {
    (void)KillTimer(pstBar->hwnd, YW__VBAR_TOAST_TIMER_ID);
    (void)DestroyWindow(pstBar->hwnd);
    pstBar->hwnd = NULL;
  }
  yw__vb_clear_copy_buf(pstBar);
  free(pstBar);
  return;
}

void yw_win_voice_bar_set_prefs(dm_io yw_win_voice_bar_t *pstBar, dm_in uint8 u8VoiceLang,
                                dm_in const char *pcMicDev)
{
  if (NULL == pstBar)
  {
    return;
  }
  pstBar->u8VoiceLang = u8VoiceLang;
  (void)snprintf(pstBar->acMicDev, sizeof(pstBar->acMicDev), "%s",
                 (NULL != pcMicDev) ? pcMicDev : "");
  return;
}

void yw_win_voice_bar_on_theme_change(dm_io yw_win_voice_bar_t *pstBar)
{
  if (NULL == pstBar)
  {
    return;
  }
  pstBar->bAppsLight = yw_win_is_apps_light();
  if (0 != pstBar->bVisible)
  {
    yw__vb_render(pstBar);
  }
  return;
}

void yw_win_voice_bar_update_event(dm_io yw_win_voice_bar_t *pstBar,
                                   dm_in const yw_shell_p1_voice_ev_st *pstEv)
{
  int bSameRecHeartbeat = 0;

  if ((NULL == pstBar) || (NULL == pstEv))
  {
    return;
  }
  bSameRecHeartbeat = (((uint8)YW_WIN_VST_REC == pstEv->u8State) &&
                       ((uint8)YW_WIN_VST_REC == pstBar->u8VoiceState) &&
                       (pstEv->u64UtterID == pstBar->u64LastUtterID))
                          ? 1
                          : 0;
  pstBar->u8VoiceState = pstEv->u8State;
  pstBar->u64LastUtterID = pstEv->u64UtterID;

  if ((uint8)YW_WIN_VST_REC == pstEv->u8State)
  {
    float fTarget = (float)pstEv->u8AudioLevel;
    if (0 == bSameRecHeartbeat)
    {
      memset(pstBar->afBars, 0, sizeof(pstBar->afBars));
      pstBar->fSmoothedEnv = 0.0f;
      pstBar->u32WaveTick = 0u;
    }
    pstBar->fSmoothedEnv = (fTarget >= pstBar->fSmoothedEnv)
                               ? (pstBar->fSmoothedEnv + (fTarget - pstBar->fSmoothedEnv) * 0.68f)
                               : (fTarget + (pstBar->fSmoothedEnv - fTarget) * 0.72f);
    if ((pstBar->fSmoothedEnv < 0.5f) && (fTarget < 0.5f))
    {
      pstBar->fSmoothedEnv = 0.0f;
    }
    pstBar->afBars[3] = pstBar->afBars[2] * 0.90f;
    pstBar->afBars[2] = pstBar->afBars[1] * 0.92f;
    pstBar->afBars[1] = pstBar->afBars[0] * 0.94f;
    pstBar->afBars[0] = pstBar->fSmoothedEnv;
    pstBar->u32WaveTick++;
    (void)KillTimer(pstBar->hwnd, YW__VBAR_TOAST_TIMER_ID);
    pstBar->bHasCopyBtn = 0;
    pstBar->bCopiedBtn = 0;
    yw__vb_clear_copy_buf(pstBar);
    if (0 != pstEv->i32WarnCode)
    {
      yw__vb_warn_text(pstEv->u8State, pstEv->i32WarnCode, pstBar->awBubble, 192u);
    }
    else if ('\0' != pstEv->acRawText[0])
    {
      yw__vb_utf8_to_tail_clamped(pstEv->acRawText, YW__VBAR_TAIL_MAX_CHARS, pstBar->awBubble, 192u);
    }
    else if (0 == bSameRecHeartbeat)
    {
      pstBar->awBubble[0] = L'\0';
    }
    yw__vb_render(pstBar);
    return;
  }
  if ((uint8)YW_WIN_VST_ASR == pstEv->u8State)
  {
    (void)KillTimer(pstBar->hwnd, YW__VBAR_TOAST_TIMER_ID);
    pstBar->bHasCopyBtn = 0;
    pstBar->bCopiedBtn = 0;
    if (0 != pstEv->i32WarnCode)
    {
      yw__vb_warn_text(pstEv->u8State, pstEv->i32WarnCode, pstBar->awBubble, 192u);
    }
    else if ('\0' != pstEv->acRawText[0])
    {
      yw__vb_utf8_to_tail_clamped(pstEv->acRawText, YW__VBAR_TAIL_MAX_CHARS, pstBar->awBubble, 192u);
    }
    yw__vb_render(pstBar);
    return;
  }
  /* IDLE：重置音浪历史；若有 i32WarnCode 显性展示 3s 轻提示，绝不静默吞错 */
  pstBar->u64LastUtterID = 0u;
  memset(pstBar->afBars, 0, sizeof(pstBar->afBars));
  pstBar->fSmoothedEnv = 0.0f;
  pstBar->u32WaveTick = 0u;
  if (0 != pstEv->i32WarnCode)
  {
    wchar_t awWarn[192];
    yw__vb_warn_text(pstEv->u8State, pstEv->i32WarnCode, awWarn, 192u);
    if (L'\0' != awWarn[0])
    {
      yw_win_voice_bar_show_toast(pstBar, awWarn, 3000u);
      return;
    }
  }
  /* 若当前无独立复制反馈提示则隐藏 */
  if (0 == pstBar->bHasCopyBtn)
  {
    pstBar->awBubble[0] = L'\0';
    yw__vb_render(pstBar);
  }
  return;
}

void yw_win_voice_bar_clear_bubble(dm_io yw_win_voice_bar_t *pstBar)
{
  if ((NULL == pstBar) || (NULL == pstBar->hwnd))
  {
    return;
  }
  if ((0 == pstBar->bHasCopyBtn) && (L'\0' != pstBar->awBubble[0]))
  {
    pstBar->awBubble[0] = L'\0';
    yw__vb_render(pstBar);
  }
  return;
}

void yw_win_voice_bar_set_preview(dm_io yw_win_voice_bar_t *pstBar, dm_in const char *pcUtf8)
{
  if ((NULL == pstBar) || (NULL == pstBar->hwnd))
  {
    return;
  }
  if (0 == pstBar->bHasCopyBtn)
  {
    if ((NULL != pcUtf8) && ('\0' != pcUtf8[0]))
    {
      yw__vb_utf8_to_tail_clamped(pcUtf8, YW__VBAR_TAIL_MAX_CHARS, pstBar->awBubble, 192u);
    }
    else
    {
      pstBar->awBubble[0] = L'\0';
    }
    yw__vb_render(pstBar);
  }
  return;
}

void yw_win_voice_bar_show_copied(dm_io yw_win_voice_bar_t *pstBar, dm_in const char *pcCopiedUtf8)
{
  if ((NULL == pstBar) || (NULL == pstBar->hwnd))
  {
    return;
  }
  if ((NULL == pcCopiedUtf8) || ('\0' == pcCopiedUtf8[0]))
  {
    yw_win_voice_bar_hide(pstBar);
    return;
  }
  pstBar->u8VoiceState = (uint8)YW_WIN_VST_IDLE;
  pstBar->u64LastUtterID = 0u;
  memset(pstBar->afBars, 0, sizeof(pstBar->afBars));
  pstBar->fSmoothedEnv = 0.0f;
  pstBar->u32WaveTick = 0u;
  yw__vb_set_copy_buf(pstBar, pcCopiedUtf8);
  yw__vb_utf8_to_tail_clamped(pcCopiedUtf8, YW__VBAR_TAIL_MAX_CHARS, pstBar->awBubble, 192u);
  if (L'\0' == pstBar->awBubble[0])
  {
    (void)lstrcpynW(pstBar->awBubble, L"\x5DF2\x590D\x5236", 192);
  }
  pstBar->bHasCopyBtn = 1;
  pstBar->bCopiedBtn = 1;
  yw__vb_render(pstBar);
  (void)SetTimer(pstBar->hwnd, YW__VBAR_TOAST_TIMER_ID, YW__VBAR_COPIED_MS, NULL);
  return;
}

void yw_win_voice_bar_show_toast(dm_io yw_win_voice_bar_t *pstBar, dm_in const wchar_t *pwMsg,
                                 dm_in uint32 u32DurationMs)
{
  if ((NULL == pstBar) || (NULL == pstBar->hwnd) || (NULL == pwMsg) || (L'\0' == pwMsg[0]))
  {
    return;
  }
  pstBar->u8VoiceState = (uint8)YW_WIN_VST_IDLE;
  pstBar->bHasCopyBtn = 0;
  pstBar->bCopiedBtn = 0;
  yw__vb_clear_copy_buf(pstBar);
  (void)lstrcpynW(pstBar->awBubble, pwMsg, 192);
  yw__vb_render(pstBar);
  (void)SetTimer(pstBar->hwnd, YW__VBAR_TOAST_TIMER_ID,
                 (u32DurationMs > 0u) ? u32DurationMs : YW__VBAR_COPIED_MS, NULL);
  return;
}

void yw_win_voice_bar_hide(dm_io yw_win_voice_bar_t *pstBar)
{
  if ((NULL == pstBar) || (NULL == pstBar->hwnd))
  {
    return;
  }
  (void)KillTimer(pstBar->hwnd, YW__VBAR_TOAST_TIMER_ID);
  pstBar->u8VoiceState = (uint8)YW_WIN_VST_IDLE;
  pstBar->u64LastUtterID = 0u;
  memset(pstBar->afBars, 0, sizeof(pstBar->afBars));
  pstBar->fSmoothedEnv = 0.0f;
  pstBar->u32WaveTick = 0u;
  pstBar->awBubble[0] = L'\0';
  pstBar->bHasCopyBtn = 0;
  pstBar->bCopiedBtn = 0;
  yw__vb_clear_copy_buf(pstBar);
  pstBar->bVisible = 0;
  pstBar->hTargetMon = NULL;
  pstBar->u32RenderedDpi = 0u;
  (void)ShowWindow(pstBar->hwnd, SW_HIDE);
  return;
}
