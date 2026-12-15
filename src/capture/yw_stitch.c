/**
 ******************************************************************************
 * @file    yw_stitch.c
 * @brief   纯 C11 长截屏分块条带拼接引擎实现（1024px 条带、滚动列、抗纯色顶/底栏）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#define DM_LOG_MOD "yiwei.cap.stitch"
#include "yw_stitch.h"
#include <dm/errno.h>
#include <dm/mem.h>
#include <string.h>

#define YW__ST_COLS 16u
#define YW__ST_VAR_MIN 36u
#define YW__ST_BG_TOL 10

struct yw_stitch
{
  uint8 *apu8Stripes[YW_STITCH_MAX_STRIPES];
  uint32 u32StripeCnt, u32FrameW, u32FrameH, u32OutW, u32BodyH, u32MaxH;
  uint32 u32ColL, u32ColR, u32HeaderH, u32FooterH, u32LastDelta;
  bool_t bHasFirst, bRegionLocked, bBarsLocked;
  uint8 *pu8Footer, *pu8PrevSig, *pu8FirstRgba, *pu8FirstGray;
};

static uint8 yw__st_luma(const uint8 *p)
{
  return (uint8)((((uint32)p[0] * 77u) + ((uint32)p[1] * 150u) + ((uint32)p[2] * 29u)) >> 8u);
}

static uint32 yw__st_max_h(uint32 uW)
{
  uint64 uCap = (0u == uW) ? 0ULL : (YW_STITCH_MAX_PIXELS / (uint64)uW);
  return (uCap > (uint64)YW_STITCH_MAX_HEIGHT) ? YW_STITCH_MAX_HEIGHT : (uint32)uCap;
}

static int yw__st_abs(int iV)
{
  return (iV < 0) ? -iV : iV;
}

static void yw__st_free_stripes(yw_stitch_t *pS)
{
  uint32 i = 0u;
  for (i = 0u; i < YW_STITCH_MAX_STRIPES; i++)
  {
    dm_free_tag(pS->apu8Stripes[i]);
    pS->apu8Stripes[i] = NULL;
  }
  pS->u32StripeCnt = 0u;
}

static int yw__st_append_rows(yw_stitch_t *pS, const yw_stitch_frame_st *pF, uint32 uColL,
                              uint32 uRow0, uint32 uCnt)
{
  uint32 i = 0u;
  size_t uRB = (size_t)pS->u32OutW * 4u;
  for (i = 0u; i < uCnt; i++)
  {
    uint32 uY = pS->u32BodyH + i;
    uint32 uIdx = uY / YW_STITCH_STRIPE_H;
    uint8 *pBuf = (uIdx < YW_STITCH_MAX_STRIPES) ? pS->apu8Stripes[uIdx] : NULL;
    if ((NULL == pBuf) && (uIdx < YW_STITCH_MAX_STRIPES) && (pS->u32OutW > 0u))
    {
      pBuf = (uint8 *)dm_malloc_tag(uRB * (size_t)YW_STITCH_STRIPE_H, YW_MEM_TAG_CAP);
      pS->apu8Stripes[uIdx] = pBuf;
      pS->u32StripeCnt += (NULL != pBuf) ? 1u : 0u;
    }
    if (NULL == pBuf)
    {
      return DM_ALLOC;
    }
    memcpy(pBuf + ((size_t)(uY % YW_STITCH_STRIPE_H) * uRB),
           pF->pu8Rgba + ((size_t)(uRow0 + i) * pF->u32Stride) + ((size_t)uColL * 4u), uRB);
  }
  pS->u32BodyH += uCnt;
  return DM_SUCCESS;
}

static void yw__st_gray(const yw_stitch_frame_st *pF, uint8 *pOut)
{
  for (uint32 r = 0u; r < pF->u32Height; r++)
  {
    const uint8 *pRow = pF->pu8Rgba + ((size_t)r * pF->u32Stride);
    uint8 *pDst = pOut + ((size_t)r * pF->u32Width);
    for (uint32 c = 0u; c < pF->u32Width; c++)
    {
      pDst[c] = yw__st_luma(pRow + ((size_t)c * 4u));
    }
  }
}

static void yw__st_sig(const yw_stitch_frame_st *pF, uint32 uL, uint32 uR, uint8 *pSig)
{
  uint32 uSpan = uR - uL;
  for (uint32 r = 0u; r < pF->u32Height; r++)
  {
    const uint8 *pRow = pF->pu8Rgba + ((size_t)r * pF->u32Stride);
    uint8 *pOut = pSig + ((size_t)r * YW__ST_COLS);
    for (uint32 b = 0u; b < YW__ST_COLS; b++)
    {
      uint32 x0 = uL + ((b * uSpan) / YW__ST_COLS);
      uint32 x1 = uL + (((b + 1u) * uSpan) / YW__ST_COLS);
      uint32 sum = 0u;
      x1 = (x1 <= x0) ? ((x0 < uR) ? (x0 + 1u) : uR) : x1;
      for (uint32 x = x0; x < x1; x++)
      {
        sum += (uint32)yw__st_luma(pRow + ((size_t)x * 4u));
      }
      pOut[b] = (uint8)((x1 > x0) ? (sum / (x1 - x0)) : 0u);
    }
  }
}

static void yw__st_col_stat(const uint8 *pG, uint32 uW, uint32 uR0, uint32 uR1, uint32 uC,
                            int *pMean, bool_t *pFlat)
{
  uint32 mn = 255u;
  uint32 mx = 0u;
  uint32 sum = 0u;
  uint32 n = 0u;
  for (uint32 r = uR0; r < uR1; r += 3u)
  {
    uint32 v = (uint32)pG[((size_t)r * uW) + uC];
    mn = (v < mn) ? v : mn;
    mx = (v > mx) ? v : mx;
    sum += v;
    n++;
  }
  *pMean = (n > 0u) ? (int)(sum / n) : 0;
  *pFlat = ((mx - mn) <= 6u) ? DM_TRUE : DM_FALSE;
}

static uint32 yw__st_expand_edge(const uint8 *pB, uint32 uW, uint32 uH, uint32 uBound, bool_t bLeft)
{
  uint32 uR0 = uH / 10u;
  uint32 uR1 = uH - (uH / 10u);
  int iEM = 0;
  int iM = 0;
  bool_t bF = DM_FALSE;
  uint32 uCur = 0u;
  if ((bLeft && (0u == uBound)) || ((!bLeft) && (uBound >= uW)))
  {
    return uBound;
  }
  uCur = bLeft ? (uBound - 1u) : uBound;
  yw__st_col_stat(pB, uW, uR0, uR1, uCur, &iEM, &bF);
  if (DM_FALSE == bF)
  {
    return uBound;
  }
  for (;;)
  {
    yw__st_col_stat(pB, uW, uR0, uR1, uCur, &iM, &bF);
    if ((DM_FALSE == bF) || (yw__st_abs(iM - iEM) > 6))
    {
      uCur += bLeft ? 1u : 0u;
      break;
    }
    if ((bLeft && (0u == uCur)) || ((!bLeft) && ((uCur + 1u) >= uW)))
    {
      uCur += bLeft ? 0u : 1u;
      break;
    }
    uCur = bLeft ? (uCur - 1u) : (uCur + 1u);
  }
  return (bLeft ? ((uBound - uCur) >= 4u) : ((uCur - uBound) >= 4u)) ? uCur : uBound;
}

static bool_t yw__st_scroll_cols(const uint8 *pA, const uint8 *pB, uint32 uW, uint32 uH,
                                 uint32 *pOutL, uint32 *pOutR)
{
  uint32 uR0 = uH / 10u;
  uint32 uR1 = uH - (uH / 10u);
  int iFirst = -1;
  int iLast = -1;
  for (uint32 c = 0u; c < uW; c++)
  {
    uint32 sum = 0u;
    uint32 n = 0u;
    for (uint32 r = uR0; r < uR1; r += 3u)
    {
      sum += (uint32)yw__st_abs((int)pA[((size_t)r * uW) + c] - (int)pB[((size_t)r * uW) + c]);
      n++;
    }
    if (sum > (n * 2u))
    {
      iFirst = (iFirst < 0) ? (int)c : iFirst;
      iLast = (int)c;
    }
  }
  if (iFirst < 0)
  {
    return DM_FALSE;
  }
  {
    uint32 uLo = (uint32)iFirst;
    uint32 uHi = (uint32)iLast + 1u;
    if ((uHi - uLo) >= ((uW * 9u) / 10u))
    {
      *pOutL = 0u;
      *pOutR = uW;
      return DM_TRUE;
    }
    *pOutL = yw__st_expand_edge(pB, uW, uH, uLo, DM_TRUE);
    *pOutR = yw__st_expand_edge(pB, uW, uH, uHi, DM_FALSE);
    return DM_TRUE;
  }
}

static uint32 yw__st_row_var(const yw_stitch_frame_st *pF, uint32 uL, uint32 uR, uint32 uRow,
                             int *pMean)
{
  const uint8 *pRow = pF->pu8Rgba + ((size_t)uRow * pF->u32Stride);
  uint32 uStep = ((uR - uL) > 256u) ? ((uR - uL) / 128u) : 1u;
  uint64 uG2 = 0ULL;
  uint64 uSum = 0ULL;
  uint64 uS2 = 0ULL;
  uint32 uCnt = 0u;
  int iPrev = -1;
  for (uint32 x = uL; x < uR; x += uStep)
  {
    int iL = (int)yw__st_luma(pRow + ((size_t)x * 4u));
    uG2 += (iPrev >= 0) ? (uint64)((iL - iPrev) * (iL - iPrev)) : 0ULL;
    iPrev = iL;
    uSum += (uint64)iL;
    uS2 += (uint64)(iL * iL);
    uCnt++;
  }
  *pMean = (uCnt > 0u) ? (int)(uSum / (uint64)uCnt) : 0;
  if (0u == uCnt)
  {
    return 0u;
  }
  {
    uint64 uM = uSum / (uint64)uCnt;
    uint64 uV = (uS2 / (uint64)uCnt) - (uM * uM);
    uint64 uGm = (uCnt > 1u) ? (uG2 / (uint64)(uCnt - 1u)) : 0ULL;
    return (uint32)((uV > uGm) ? uV : uGm);
  }
}

static uint32 yw__st_sig_diff(const uint8 *pOld, const uint8 *pNew, uint32 uRa, uint32 uRb)
{
  uint32 sum = 0u;
  const uint8 *pA = pOld + ((size_t)uRa * YW__ST_COLS);
  const uint8 *pB = pNew + ((size_t)uRb * YW__ST_COLS);
  for (uint32 c = 1u; c < (YW__ST_COLS - 1u); c++)
  {
    sum += (uint32)yw__st_abs((int)pA[c] - (int)pB[c]);
  }
  return sum;
}

static uint32 yw__st_detect_bar(const yw_stitch_frame_st *pF, const uint8 *pOld, const uint8 *pNew,
                                uint32 uL, uint32 uR, bool_t bBot)
{
  uint32 uH = pF->u32Height;
  uint32 uMax = uH / 4u;
  uint32 uRaw = 0u;
  uint32 uFirstT = 0u;
  uint32 uLastT = 0u;
  uint32 uKeep = 0u;
  bool_t bHasT = DM_FALSE;
  int iBgM = 0;
  int iAfterM = 0;
  int iMean = 0;

  while ((uRaw < uMax) && (yw__st_sig_diff(pOld, pNew, bBot ? (uH - 1u - uRaw) : uRaw,
                                           bBot ? (uH - 1u - uRaw) : uRaw) <= (YW__ST_COLS - 2u)))
  {
    uRaw++;
  }
  for (uint32 k = 0u; k < uRaw; k++)
  {
    uint32 uV = yw__st_row_var(pF, uL, uR, bBot ? (uH - 1u - k) : k, &iMean);
    iBgM = (0u == k) ? iMean : iBgM;
    if (uV >= YW__ST_VAR_MIN)
    {
      uFirstT = (DM_FALSE == bHasT) ? k : uFirstT;
      bHasT = DM_TRUE;
      uLastT = k;
    }
  }
  if (DM_FALSE == bHasT)
  {
    return 0u;
  }
  (void)yw__st_row_var(pF, uL, uR, bBot ? (uH - 1u - uRaw) : uRaw, &iAfterM);
  uKeep = uLastT + 1u;
  for (uint32 k = uKeep; k < uRaw; k++)
  {
    bool_t bSamePageBg = (yw__st_abs(iBgM - iAfterM) <= YW__ST_BG_TOL) ? DM_TRUE : DM_FALSE;
    (void)yw__st_row_var(pF, uL, uR, bBot ? (uH - 1u - k) : k, &iMean);
    if ((yw__st_abs(iMean - iBgM) > YW__ST_BG_TOL) ||
        ((DM_TRUE == bSamePageBg) && (k >= (uLastT + 1u + uFirstT + 4u))))
    {
      break;
    }
    uKeep = k + 1u;
  }
  return uKeep;
}

static double yw__st_cost(const uint8 *pOld, const uint8 *pNew, uint32 uH, uint32 uLo, uint32 uPad,
                          uint32 uD, bool_t bDown)
{
  uint64 uSum = 0ULL;
  uint32 n = 0u;
  uint32 uEnd = (uH > (uD + uPad)) ? (uH - uD - uPad) : 0u;
  for (uint32 r = uLo; r < uEnd; r += 2u)
  {
    uSum += (uint64)yw__st_sig_diff(pOld, pNew, (DM_TRUE == bDown) ? (r + uD) : r,
                                    (DM_TRUE == bDown) ? r : (r + uD));
    n++;
  }
  return (0u == n) ? 1e9 : ((double)uSum / (double)((uint64)n * (uint64)(YW__ST_COLS - 2u)));
}

static bool_t yw__st_find_shift(const uint8 *pOld, const uint8 *pNew, uint32 uH, uint32 uTop,
                                uint32 uBot, yw_stitch_step_et *pFail, uint32 *pShift)
{
  uint32 uLo = ((uH / 10u) > uTop) ? (uH / 10u) : uTop;
  uint32 uPad = ((uH / 10u) > uBot) ? (uH / 10u) : uBot;
  uint32 uMinOv = ((uH / 6u) > 24u) ? (uH / 6u) : 24u;
  uint32 uMaxD = 0u;
  double dStill = 0.0;
  double dBest = 1e9;
  double *pC = NULL;

  if (uH <= (uLo + uPad + uMinOv))
  {
    *pFail = YW_STITCH_LOST;
    return DM_FALSE;
  }
  uMaxD = uH - uLo - uPad - uMinOv;
  dStill = yw__st_cost(pOld, pNew, uH, uLo, uPad, 0u, DM_TRUE);
  if (dStill < 0.6)
  {
    *pFail = YW_STITCH_SAME;
    return DM_FALSE;
  }
  pC = (double *)dm_malloc_tag(((size_t)uMaxD + 1u) * sizeof(double), YW_MEM_TAG_CAP);
  if (NULL == pC)
  {
    *pFail = YW_STITCH_LOST;
    return DM_FALSE;
  }
  for (uint32 d = 1u; d <= uMaxD; d++)
  {
    pC[d] = yw__st_cost(pOld, pNew, uH, uLo, uPad, d, DM_TRUE);
    dBest = (pC[d] < dBest) ? pC[d] : dBest;
  }
  if ((dBest < 2.5) && (dBest < (dStill * 0.5)))
  {
    for (uint32 d = 1u; d <= uMaxD; d++)
    {
      if (pC[d] <= (dBest + 0.3))
      {
        *pShift = d;
        dm_free_tag(pC);
        return DM_TRUE;
      }
    }
  }
  dm_free_tag(pC);
  for (uint32 d = 1u; d <= uMaxD; d++)
  {
    double dUp = yw__st_cost(pOld, pNew, uH, uLo, uPad, d, DM_FALSE);
    if ((dUp < 2.5) && (dUp < (dStill * 0.5)))
    {
      *pFail = YW_STITCH_ABOVE;
      return DM_FALSE;
    }
  }
  *pFail = YW_STITCH_LOST;
  return DM_FALSE;
}

static int yw__st_save_footer(yw_stitch_t *pS, const yw_stitch_frame_st *pF)
{
  size_t uRB = (size_t)pS->u32OutW * 4u;
  uint32 r = 0u;
  if (0u == pS->u32FooterH)
  {
    return DM_SUCCESS;
  }
  if (NULL == pS->pu8Footer)
  {
    pS->pu8Footer = (uint8 *)dm_malloc_tag(uRB * (size_t)pS->u32FooterH, YW_MEM_TAG_CAP);
    if (NULL == pS->pu8Footer)
    {
      return DM_ALLOC;
    }
  }
  for (r = 0u; r < pS->u32FooterH; r++)
  {
    const uint8 *pSrc = pF->pu8Rgba +
                        ((size_t)(pS->u32FrameH - pS->u32FooterH + r) * pF->u32Stride) +
                        ((size_t)pS->u32ColL * 4u);
    memcpy(pS->pu8Footer + ((size_t)r * uRB), pSrc, uRB);
  }
  return DM_SUCCESS;
}

static yw_stitch_step_et yw__st_first(yw_stitch_t *pS, const yw_stitch_frame_st *pF)
{
  uint32 r = 0u;
  pS->u32FrameW = pS->u32ColR = pS->u32OutW = pF->u32Width;
  pS->u32FrameH = pF->u32Height;
  pS->u32MaxH = yw__st_max_h(pS->u32OutW);
  if (pF->u32Height > pS->u32MaxH)
  {
    return YW_STITCH_FULL;
  }
  pS->pu8PrevSig = (uint8 *)dm_malloc_tag((size_t)pF->u32Height * YW__ST_COLS, YW_MEM_TAG_CAP);
  pS->pu8FirstRgba =
      (uint8 *)dm_malloc_tag((size_t)pF->u32Width * pF->u32Height * 4u, YW_MEM_TAG_CAP);
  pS->pu8FirstGray = (uint8 *)dm_malloc_tag((size_t)pF->u32Width * pF->u32Height, YW_MEM_TAG_CAP);
  if ((NULL == pS->pu8PrevSig) || (NULL == pS->pu8FirstRgba) || (NULL == pS->pu8FirstGray))
  {
    return YW_STITCH_LOST;
  }
  for (r = 0u; r < pF->u32Height; r++)
  {
    memcpy(pS->pu8FirstRgba + ((size_t)r * pF->u32Width * 4u),
           pF->pu8Rgba + ((size_t)r * pF->u32Stride), (size_t)pF->u32Width * 4u);
  }
  yw__st_gray(pF, pS->pu8FirstGray);
  yw__st_sig(pF, 0u, pF->u32Width, pS->pu8PrevSig);
  if (DM_SUCCESS != yw__st_append_rows(pS, pF, 0u, 0u, pF->u32Height))
  {
    return YW_STITCH_LOST;
  }
  pS->bHasFirst = DM_TRUE;
  return YW_STITCH_FIRST;
}

int yw_stitch_create(dm_out yw_stitch_t **ppOut)
{
  yw_stitch_t *pS = ppOut ? (yw_stitch_t *)dm_calloc_tag(1u, sizeof(*pS), YW_MEM_TAG_CAP) : NULL;
  if (NULL == ppOut)
  {
    return DM_INVALID;
  }
  *ppOut = pS;
  return pS ? DM_SUCCESS : DM_ALLOC;
}

void yw_stitch_destroy(dm_io yw_stitch_t *pS)
{
  if (NULL != pS)
  {
    yw__st_free_stripes(pS);
    dm_free_tag(pS->pu8Footer);
    dm_free_tag(pS->pu8PrevSig);
    dm_free_tag(pS->pu8FirstRgba);
    dm_free_tag(pS->pu8FirstGray);
    dm_free_tag(pS);
  }
}

yw_stitch_step_et yw_stitch_add_frame(dm_io yw_stitch_t *pS, dm_in const yw_stitch_frame_st *pF,
                                      dm_out uint32 *pDelta)
{
  uint32 uL = 0u;
  uint32 uR = 0u;
  uint32 uTop = 0u;
  uint32 uBot = 0u;
  uint32 uShift = 0u;
  uint8 *pCurSig = NULL;
  uint8 *pAltOld = NULL;
  const uint8 *pOldSig = NULL;
  yw_stitch_step_et eFail = YW_STITCH_LOST;

  (void)(pDelta ? (*pDelta = 0u) : 0u);
  if ((NULL == pS) || (NULL == pF) || (NULL == pF->pu8Rgba) || (pF->u32Width < 16u) ||
      (pF->u32Height < 32u) || (pF->u32Stride < (pF->u32Width * 4u)))
  {
    return YW_STITCH_LOST;
  }
  if (DM_FALSE == pS->bHasFirst)
  {
    return yw__st_first(pS, pF);
  }
  if ((pF->u32Width != pS->u32FrameW) || (pF->u32Height != pS->u32FrameH))
  {
    return YW_STITCH_LOST;
  }
  uL = pS->u32ColL;
  uR = pS->u32ColR;
  pOldSig = pS->pu8PrevSig;
  if (DM_FALSE == pS->bRegionLocked)
  {
    uint32 uMinSpan = ((pS->u32FrameW / 20u) > 60u) ? (pS->u32FrameW / 20u) : 60u;
    uint8 *pG = (uint8 *)dm_malloc_tag((size_t)pS->u32FrameW * pS->u32FrameH, YW_MEM_TAG_CAP);
    bool_t bOk = DM_FALSE;
    if (NULL == pG)
    {
      return YW_STITCH_LOST;
    }
    yw__st_gray(pF, pG);
    bOk = yw__st_scroll_cols(pS->pu8FirstGray, pG, pS->u32FrameW, pS->u32FrameH, &uL, &uR);
    dm_free_tag(pG);
    if ((DM_FALSE == bOk) || ((uR - uL) < uMinSpan))
    {
      return YW_STITCH_SAME;
    }
    if ((uR - uL) < pS->u32FrameW)
    {
      yw_stitch_frame_st stF0 = {pS->pu8FirstRgba, pS->u32FrameW, pS->u32FrameH,
                                 pS->u32FrameW * 4u};
      pAltOld = (uint8 *)dm_malloc_tag((size_t)pS->u32FrameH * YW__ST_COLS, YW_MEM_TAG_CAP);
      if (NULL == pAltOld)
      {
        return YW_STITCH_LOST;
      }
      yw__st_sig(&stF0, uL, uR, pAltOld);
      pOldSig = pAltOld;
    }
  }
  pCurSig = (uint8 *)dm_malloc_tag((size_t)pS->u32FrameH * YW__ST_COLS, YW_MEM_TAG_CAP);
  if (NULL == pCurSig)
  {
    dm_free_tag(pAltOld);
    return YW_STITCH_LOST;
  }
  yw__st_sig(pF, uL, uR, pCurSig);
  uTop =
      pS->bBarsLocked ? pS->u32HeaderH : yw__st_detect_bar(pF, pOldSig, pCurSig, uL, uR, DM_FALSE);
  uBot =
      pS->bBarsLocked ? pS->u32FooterH : yw__st_detect_bar(pF, pOldSig, pCurSig, uL, uR, DM_TRUE);
  if (DM_FALSE == yw__st_find_shift(pOldSig, pCurSig, pS->u32FrameH, uTop, uBot, &eFail, &uShift))
  {
    dm_free_tag(pAltOld);
    dm_free_tag(pCurSig);
    return eFail;
  }
  dm_free_tag(pAltOld);
  if ((pS->u32BodyH + pS->u32FooterH + uShift) >
      yw__st_max_h(pS->bRegionLocked ? pS->u32OutW : (uR - uL)))
  {
    dm_free_tag(pCurSig);
    return YW_STITCH_FULL;
  }
  if (DM_FALSE == pS->bRegionLocked)
  {
    pS->bRegionLocked = DM_TRUE;
    if ((uR - uL) < pS->u32FrameW)
    {
      yw_stitch_frame_st stF0 = {pS->pu8FirstRgba, pS->u32FrameW, pS->u32FrameH,
                                 pS->u32FrameW * 4u};
      yw__st_free_stripes(pS);
      pS->u32ColL = uL;
      pS->u32ColR = uR;
      pS->u32OutW = uR - uL;
      pS->u32MaxH = yw__st_max_h(pS->u32OutW);
      pS->u32BodyH = 0u;
      if (DM_SUCCESS != yw__st_append_rows(pS, &stF0, uL, 0u, pS->u32FrameH))
      {
        dm_free_tag(pCurSig);
        return YW_STITCH_LOST;
      }
    }
    dm_free_tag(pS->pu8FirstRgba);
    dm_free_tag(pS->pu8FirstGray);
    pS->pu8FirstRgba = pS->pu8FirstGray = NULL;
  }
  if (DM_FALSE == pS->bBarsLocked)
  {
    pS->bBarsLocked = DM_TRUE;
    pS->u32HeaderH = uTop;
    pS->u32FooterH = ((uBot > 0u) && (pS->u32BodyH > uBot)) ? (pS->u32BodyH -= uBot, uBot) : 0u;
  }
  if ((DM_SUCCESS !=
       yw__st_append_rows(pS, pF, pS->u32ColL, pS->u32FrameH - pS->u32FooterH - uShift, uShift)) ||
      (DM_SUCCESS != yw__st_save_footer(pS, pF)))
  {
    dm_free_tag(pCurSig);
    return YW_STITCH_LOST;
  }
  memcpy(pS->pu8PrevSig, pCurSig, (size_t)pS->u32FrameH * YW__ST_COLS);
  dm_free_tag(pCurSig);
  pS->u32LastDelta = uShift;
  (void)(pDelta ? (*pDelta = uShift) : 0u);
  return YW_STITCH_ADDED;
}

void yw_stitch_get_info(dm_in const yw_stitch_t *pS, dm_out yw_stitch_info_st *pOut)
{
  if (NULL != pOut)
  {
    memset(pOut, 0, sizeof(*pOut));
    if (NULL != pS)
    {
      pOut->u32Width = pS->u32OutW;
      pOut->u32TotalHeight = pS->u32BodyH + pS->u32FooterH;
      pOut->u32MaxAllowedHeight = pS->u32MaxH;
      pOut->u32HeaderH = pS->u32HeaderH;
      pOut->u32FooterH = pS->u32FooterH;
      pOut->u32ColL = pS->u32ColL;
      pOut->u32ColR = pS->u32ColR;
      pOut->u32LastDelta = pS->u32LastDelta;
      pOut->u32StripeCount = pS->u32StripeCnt;
      pOut->bNarrowed = (pS->bRegionLocked && (pS->u32OutW < pS->u32FrameW)) ? DM_TRUE : DM_FALSE;
    }
  }
}

static int yw__st_emit(const yw_stitch_t *pS, uint32 uY0, yw_stitch_row_cb pfRow, void *pUser)
{
  uint32 uTot = pS->u32BodyH + pS->u32FooterH;
  size_t uRB = (size_t)pS->u32OutW * 4u;
  for (uint32 y = uY0; y < uTot; y++)
  {
    const uint8 *pRow =
        (y < pS->u32BodyH)
            ? (((y / YW_STITCH_STRIPE_H) < YW_STITCH_MAX_STRIPES) &&
                       (NULL != pS->apu8Stripes[y / YW_STITCH_STRIPE_H])
                   ? (pS->apu8Stripes[y / YW_STITCH_STRIPE_H] +
                      ((size_t)(y % YW_STITCH_STRIPE_H) * uRB))
                   : NULL)
            : (pS->pu8Footer ? (pS->pu8Footer + ((size_t)(y - pS->u32BodyH) * uRB)) : NULL);
    int iRc = pRow ? pfRow(y - uY0, pRow, pS->u32OutW, pUser) : DM_IO;
    if (0 != iRc)
    {
      return iRc;
    }
  }
  return DM_SUCCESS;
}

int yw_stitch_export_rows(dm_in const yw_stitch_t *pS, dm_in yw_stitch_row_cb pfRow,
                          dm_io void *pUser)
{
  return (pS && pfRow && pS->bHasFirst && ((pS->u32BodyH + pS->u32FooterH) > 0u))
             ? yw__st_emit(pS, 0u, pfRow, pUser)
             : DM_INVALID;
}

int yw_stitch_export_tail(dm_in const yw_stitch_t *pS, dm_in uint32 uMaxRows,
                          dm_in yw_stitch_row_cb pfRow, dm_io void *pUser)
{
  uint32 uTot = pS ? (pS->u32BodyH + pS->u32FooterH) : 0u;
  return (pS && pfRow && pS->bHasFirst && (uMaxRows > 0u) && (uTot > 0u))
             ? yw__st_emit(pS, (uTot > uMaxRows) ? (uTot - uMaxRows) : 0u, pfRow, pUser)
             : DM_INVALID;
}
