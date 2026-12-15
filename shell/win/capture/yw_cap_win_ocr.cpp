/**
 * @file    yw_cap_win_ocr.cpp
 * @brief   Windows 原生 Windows.Media.Ocr WinRT COM 极薄桥接实现（纯标准 C++17/20）。
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "yw_cap_win_ocr.h"

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4265 4458 4996)
#endif
#include <windows.h>
#include <roapi.h>
#include <robuffer.h>
#include <winstring.h>
#include <wrl/client.h>
#include <windows.foundation.h>
#include <windows.foundation.collections.h>
#include <windows.graphics.imaging.h>
#include <windows.media.ocr.h>
#include <windows.storage.streams.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace
{
using Microsoft::WRL::ComPtr;
using ABI::Windows::Foundation::IAsyncInfo;
using ABI::Windows::Foundation::IAsyncOperation;
using ABI::Windows::Foundation::IAsyncOperationCompletedHandler;
using ABI::Windows::Foundation::Rect;
using ABI::Windows::Foundation::Collections::IVectorView;
using ABI::Windows::Graphics::Imaging::BitmapAlphaMode_Premultiplied;
using ABI::Windows::Graphics::Imaging::BitmapPixelFormat_Bgra8;
using ABI::Windows::Graphics::Imaging::ISoftwareBitmap;
using ABI::Windows::Graphics::Imaging::ISoftwareBitmapStatics;
using ABI::Windows::Media::Ocr::IOcrEngine;
using ABI::Windows::Media::Ocr::IOcrEngineStatics;
using ABI::Windows::Media::Ocr::IOcrLine;
using ABI::Windows::Media::Ocr::IOcrResult;
using ABI::Windows::Media::Ocr::IOcrWord;
using ABI::Windows::Media::Ocr::OcrLine;
using ABI::Windows::Media::Ocr::OcrResult;
using ABI::Windows::Media::Ocr::OcrWord;
using ABI::Windows::Storage::Streams::IBuffer;
using Windows::Storage::Streams::IBufferByteAccess;

static constexpr DWORD kOcrTimeoutMs = 5000u;

struct CombaseApi
{
  using FnRoInit = HRESULT(WINAPI *)(RO_INIT_TYPE);
  using FnRoUninit = void(WINAPI *)();
  using FnRoGetFactory = HRESULT(WINAPI *)(HSTRING, REFIID, void **);
  using FnCreateStrRef = HRESULT(WINAPI *)(PCWSTR, UINT32, HSTRING_HEADER *, HSTRING *);
  using FnGetStrBuf = PCWSTR(WINAPI *)(HSTRING, UINT32 *);
  using FnDeleteStr = HRESULT(WINAPI *)(HSTRING);

  HMODULE hMod = nullptr;
  FnRoInit pRoInit = nullptr;
  FnRoUninit pRoUninit = nullptr;
  FnRoGetFactory pRoGetFactory = nullptr;
  FnCreateStrRef pCreateStrRef = nullptr;
  FnGetStrBuf pGetStrBuf = nullptr;
  FnDeleteStr pDeleteStr = nullptr;

  bool Load()
  {
    hMod = LoadLibraryW(L"combase.dll");
    if (nullptr == hMod) return false;
    pRoInit = reinterpret_cast<FnRoInit>(GetProcAddress(hMod, "RoInitialize"));
    pRoUninit = reinterpret_cast<FnRoUninit>(GetProcAddress(hMod, "RoUninitialize"));
    pRoGetFactory = reinterpret_cast<FnRoGetFactory>(GetProcAddress(hMod, "RoGetActivationFactory"));
    pCreateStrRef = reinterpret_cast<FnCreateStrRef>(GetProcAddress(hMod, "WindowsCreateStringReference"));
    pGetStrBuf = reinterpret_cast<FnGetStrBuf>(GetProcAddress(hMod, "WindowsGetStringRawBuffer"));
    pDeleteStr = reinterpret_cast<FnDeleteStr>(GetProcAddress(hMod, "WindowsDeleteString"));
    return pRoInit && pRoUninit && pRoGetFactory && pCreateStrRef && pGetStrBuf && pDeleteStr;
  }
  ~CombaseApi() { if (nullptr != hMod) FreeLibrary(hMod); }
};

class YwWinOcrBuffer final : public IBuffer, public IBufferByteAccess, public IAgileObject
{
public:
  explicit YwWinOcrBuffer(std::vector<uint8> &&vBytes) : m_vData(std::move(vBytes)) {}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override
  {
    if (nullptr == ppv) return E_POINTER;
    if ((riid == __uuidof(IUnknown)) || (riid == __uuidof(IInspectable)) || (riid == __uuidof(IBuffer)))
      *ppv = static_cast<IBuffer *>(this);
    else if (riid == __uuidof(IBufferByteAccess))
      *ppv = static_cast<IBufferByteAccess *>(this);
    else if (riid == __uuidof(IAgileObject))
      *ppv = static_cast<IAgileObject *>(this);
    else { *ppv = nullptr; return E_NOINTERFACE; }
    AddRef();
    return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++m_uRef; }
  ULONG STDMETHODCALLTYPE Release() override
  {
    ULONG uRem = --m_uRef;
    if (0u == uRem) delete this;
    return uRem;
  }
  HRESULT STDMETHODCALLTYPE GetIids(ULONG *pu, IID **pp) override { if (pu) *pu = 0u; if (pp) *pp = nullptr; return S_OK; }
  HRESULT STDMETHODCALLTYPE GetRuntimeClassName(HSTRING *ph) override { if (ph) *ph = nullptr; return S_OK; }
  HRESULT STDMETHODCALLTYPE GetTrustLevel(TrustLevel *pe) override { if (pe) *pe = BaseTrust; return S_OK; }
  HRESULT STDMETHODCALLTYPE get_Capacity(UINT32 *pu) override { *pu = static_cast<UINT32>(m_vData.size()); return S_OK; }
  HRESULT STDMETHODCALLTYPE get_Length(UINT32 *pu) override { *pu = static_cast<UINT32>(m_vData.size()); return S_OK; }
  HRESULT STDMETHODCALLTYPE put_Length(UINT32 u) override { return (u <= m_vData.size()) ? S_OK : E_INVALIDARG; }
  HRESULT STDMETHODCALLTYPE Buffer(byte **pp) override { *pp = m_vData.empty() ? nullptr : m_vData.data(); return S_OK; }

private:
  std::atomic<ULONG> m_uRef{1u};
  std::vector<uint8> m_vData;
};

class YwWinOcrHandler final : public IAsyncOperationCompletedHandler<OcrResult *>, public IAgileObject
{
public:
  YwWinOcrHandler() : m_hEvt(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
  ~YwWinOcrHandler()
  {
    if (nullptr != m_hEvt)
    {
      CloseHandle(m_hEvt);
      m_hEvt = nullptr;
    }
  }
  HANDLE Event() const { return m_hEvt; }
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override
  {
    if (nullptr == ppv) return E_POINTER;
    if ((riid == __uuidof(IUnknown)) || (riid == __uuidof(IAsyncOperationCompletedHandler<OcrResult *>)))
      *ppv = static_cast<IAsyncOperationCompletedHandler<OcrResult *> *>(this);
    else if (riid == __uuidof(IAgileObject))
      *ppv = static_cast<IAgileObject *>(this);
    else { *ppv = nullptr; return E_NOINTERFACE; }
    AddRef();
    return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++m_uRef; }
  ULONG STDMETHODCALLTYPE Release() override
  {
    ULONG uRem = --m_uRef;
    if (0u == uRem) delete this;
    return uRem;
  }
  HRESULT STDMETHODCALLTYPE Invoke(IAsyncOperation<OcrResult *> *,
                                   ABI::Windows::Foundation::AsyncStatus eStatus) override
  {
    m_eStatus.store(static_cast<int>(eStatus), std::memory_order_release);
    if (nullptr != m_hEvt) (void)SetEvent(m_hEvt);
    return S_OK;
  }
  int Status() const { return m_eStatus.load(std::memory_order_acquire); }

private:
  std::atomic<ULONG> m_uRef{1u};
  std::atomic<int> m_eStatus{0};
  HANDLE m_hEvt = nullptr;
};

struct RawWord
{
  int32 x = 0;
  int32 y = 0;
  int32 w = 1;
  int32 h = 1;
  std::string text;
};

static std::string HStringToUtf8(const CombaseApi &api, HSTRING hStr)
{
  UINT32 uLen = 0u;
  PCWSTR pw = api.pGetStrBuf(hStr, &uLen);
  if ((nullptr == pw) || (0u == uLen)) return std::string();
  int iNeed = WideCharToMultiByte(CP_UTF8, 0u, pw, static_cast<int>(uLen), nullptr, 0, nullptr, nullptr);
  if (iNeed <= 0) return std::string();
  std::string sOut(static_cast<size_t>(iNeed), '\0');
  (void)WideCharToMultiByte(CP_UTF8, 0u, pw, static_cast<int>(uLen), sOut.data(), iNeed, nullptr, nullptr);
  return sOut;
}

static bool IsAsciiAlnum(unsigned char c)
{
  return ((c >= '0') && (c <= '9')) || ((c >= 'A') && (c <= 'Z')) || ((c >= 'a') && (c <= 'z'));
}

static int ExtractOcrResult(const CombaseApi &api, IOcrResult *pRes, int32 i32ImgW, int32 i32ImgH,
                            yw_win_ocr_result_st *pstOut)
{
  ComPtr<IVectorView<OcrLine *>> spLines;
  UINT32 uLineCnt = 0u;
  if (FAILED(pRes->get_Lines(&spLines)) || (!spLines) || FAILED(spLines->get_Size(&uLineCnt)))
    return YW_WIN_OCR_ERR_FAILED;

  std::vector<RawWord> vRaw;
  for (UINT32 li = 0u; li < uLineCnt; li++)
  {
    ComPtr<IOcrLine> spLine;
    ComPtr<IVectorView<OcrWord *>> spWords;
    UINT32 uWordCnt = 0u;
    if (FAILED(spLines->GetAt(li, &spLine)) || (!spLine) || FAILED(spLine->get_Words(&spWords)) ||
        (!spWords) || FAILED(spWords->get_Size(&uWordCnt)))
      continue;
    for (UINT32 wi = 0u; wi < uWordCnt; wi++)
    {
      ComPtr<IOcrWord> spWord;
      HSTRING hText = nullptr;
      Rect rc = {};
      if (FAILED(spWords->GetAt(wi, &spWord)) || (!spWord)) continue;
      if (FAILED(spWord->get_Text(&hText)) || FAILED(spWord->get_BoundingRect(&rc)))
      {
        if (nullptr != hText) (void)api.pDeleteStr(hText);
        continue;
      }
      std::string sWord = HStringToUtf8(api, hText);
      (void)api.pDeleteStr(hText);
      if (sWord.empty()) continue;

      int32 x0 = static_cast<int32>(std::lround(rc.X));
      int32 y0 = static_cast<int32>(std::lround(rc.Y));
      int32 x1 = static_cast<int32>(std::lround(rc.X + rc.Width));
      int32 y1 = static_cast<int32>(std::lround(rc.Y + rc.Height));
      if (x0 < 0) x0 = 0;
      if (y0 < 0) y0 = 0;
      if (x0 >= i32ImgW) x0 = i32ImgW - 1;
      if (y0 >= i32ImgH) y0 = i32ImgH - 1;
      if (x1 <= x0) x1 = x0 + 1;
      if (y1 <= y0) y1 = y0 + 1;
      if (x1 > i32ImgW) x1 = i32ImgW;
      if (y1 > i32ImgH) y1 = i32ImgH;

      RawWord rw;
      rw.x = x0;
      rw.y = y0;
      rw.w = x1 - x0;
      rw.h = y1 - y0;
      rw.text = std::move(sWord);
      vRaw.push_back(std::move(rw));
    }
  }

  /* 按阅读顺序排序：先按纵中心聚类视觉行（与 macOS Vision OCR 对齐），行内按 X 从左到右 */
  std::sort(vRaw.begin(), vRaw.end(), [](const RawWord &a, const RawWord &b) {
    double ma = static_cast<double>(a.y) + static_cast<double>(a.h) * 0.5;
    double mb = static_cast<double>(b.y) + static_cast<double>(b.h) * 0.5;
    if (std::fabs(ma - mb) > 0.5) return ma < mb;
    return a.x < b.x;
  });

  std::vector<std::vector<RawWord>> vRows;
  for (auto &rw : vRaw)
  {
    if (!vRows.empty())
    {
      const RawWord &lead = vRows.back().front();
      double mLead = static_cast<double>(lead.y) + static_cast<double>(lead.h) * 0.5;
      double mCur = static_cast<double>(rw.y) + static_cast<double>(rw.h) * 0.5;
      double minH = static_cast<double>(std::min(lead.h, rw.h));
      if (std::fabs(mLead - mCur) < (minH * 0.55))
      {
        vRows.back().push_back(std::move(rw));
        continue;
      }
    }
    std::vector<RawWord> vNewRow;
    vNewRow.push_back(std::move(rw));
    vRows.push_back(std::move(vNewRow));
  }

  std::string sPool;
  std::string sFull;
  std::vector<yw_win_ocr_word_st> vWords;
  for (size_t ri = 0u; ri < vRows.size(); ri++)
  {
    auto &row = vRows[ri];
    std::sort(row.begin(), row.end(), [](const RawWord &a, const RawWord &b) { return a.x < b.x; });
    if ((ri > 0u) && (!sFull.empty())) sFull.push_back('\n');
    bool bLineHasWord = false;
    for (const auto &rw : row)
    {
      if (bLineHasWord && IsAsciiAlnum(static_cast<unsigned char>(sFull.back())) &&
          IsAsciiAlnum(static_cast<unsigned char>(rw.text.front())))
      {
        sFull.push_back(' ');
      }
      sFull.append(rw.text);
      bLineHasWord = true;
      yw_win_ocr_word_st stW = {rw.x,
                                rw.y,
                                rw.w,
                                rw.h,
                                static_cast<uint32>(sPool.size()),
                                static_cast<uint32>(rw.text.size())};
      sPool.append(rw.text);
      sPool.push_back('\0');
      vWords.push_back(stW);
    }
  }

  pstOut->pcUtf8Pool = static_cast<char *>(std::malloc(sPool.size() + 1u));
  pstOut->pcFullText = static_cast<char *>(std::malloc(sFull.size() + 1u));
  pstOut->pstWords = vWords.empty()
                         ? nullptr
                         : static_cast<yw_win_ocr_word_st *>(
                               std::malloc(vWords.size() * sizeof(yw_win_ocr_word_st)));
  if ((!pstOut->pcUtf8Pool) || (!pstOut->pcFullText) || ((!vWords.empty()) && (!pstOut->pstWords)))
  {
    yw_win_ocr_free(pstOut);
    return YW_WIN_OCR_ERR_FAILED;
  }
  if (!sPool.empty()) std::memcpy(pstOut->pcUtf8Pool, sPool.data(), sPool.size());
  pstOut->pcUtf8Pool[sPool.size()] = '\0';
  pstOut->uPoolLen = sPool.size();
  if (!sFull.empty()) std::memcpy(pstOut->pcFullText, sFull.data(), sFull.size());
  pstOut->pcFullText[sFull.size()] = '\0';
  if (!vWords.empty()) std::memcpy(pstOut->pstWords, vWords.data(), vWords.size() * sizeof(yw_win_ocr_word_st));
  pstOut->u32WordCnt = static_cast<uint32>(vWords.size());
  return YW_WIN_OCR_OK;
}

static int RunWinRtOcr(const CombaseApi &api, const uint8 *pu8Bgra, int32 i32W, int32 i32H,
                       int32 i32Stride, yw_win_ocr_result_st *pstOut)
{
  const size_t uRow = static_cast<size_t>(i32W) * 4u;
  std::vector<uint8> vTight(uRow * static_cast<size_t>(i32H));
  for (int32 y = 0; y < i32H; y++)
  {
    const uint8 *pSrc = pu8Bgra + static_cast<size_t>(y) * static_cast<size_t>(i32Stride);
    uint8 *pDst = vTight.data() + static_cast<size_t>(y) * uRow;
    for (int32 x = 0; x < i32W; x++)
    {
      pDst[(x * 4) + 0] = pSrc[(x * 4) + 0];
      pDst[(x * 4) + 1] = pSrc[(x * 4) + 1];
      pDst[(x * 4) + 2] = pSrc[(x * 4) + 2];
      pDst[(x * 4) + 3] = 0xFFu;
    }
  }
  HSTRING_HEADER stHdrOcr = {}, stHdrBmp = {};
  HSTRING hOcrCls = nullptr, hBmpCls = nullptr;
  const wchar_t kOcrCls[] = L"Windows.Media.Ocr.OcrEngine";
  const wchar_t kBmpCls[] = L"Windows.Graphics.Imaging.SoftwareBitmap";
  ComPtr<IOcrEngineStatics> spOcrStatics;
  ComPtr<IOcrEngine> spEngine;
  ComPtr<ISoftwareBitmapStatics> spBmpFac;
  ComPtr<IBuffer> spBuf;
  ComPtr<ISoftwareBitmap> spBmp;
  ComPtr<IAsyncOperation<OcrResult *>> spOp;

  if (FAILED(api.pCreateStrRef(kOcrCls, static_cast<UINT32>(wcslen(kOcrCls)), &stHdrOcr, &hOcrCls)) ||
      FAILED(api.pRoGetFactory(hOcrCls, __uuidof(IOcrEngineStatics), &spOcrStatics)) || (!spOcrStatics))
    return YW_WIN_OCR_ERR_FAILED;
  if (FAILED(spOcrStatics->TryCreateFromUserProfileLanguages(&spEngine)) || (!spEngine))
    return YW_WIN_OCR_ERR_NO_LANG;
  if (FAILED(api.pCreateStrRef(kBmpCls, static_cast<UINT32>(wcslen(kBmpCls)), &stHdrBmp, &hBmpCls)) ||
      FAILED(api.pRoGetFactory(hBmpCls, __uuidof(ISoftwareBitmapStatics), &spBmpFac)) || (!spBmpFac))
    return YW_WIN_OCR_ERR_FAILED;

  spBuf.Attach(new YwWinOcrBuffer(std::move(vTight)));
  if (FAILED(spBmpFac->CreateCopyWithAlphaFromBuffer(spBuf.Get(), BitmapPixelFormat_Bgra8, i32W,
                                                     i32H, BitmapAlphaMode_Premultiplied, &spBmp)) ||
      (!spBmp) || FAILED(spEngine->RecognizeAsync(spBmp.Get(), &spOp)) || (!spOp))
    return YW_WIN_OCR_ERR_FAILED;

  ComPtr<YwWinOcrHandler> spHandler;
  spHandler.Attach(new YwWinOcrHandler());
  if (nullptr == spHandler->Event()) return YW_WIN_OCR_ERR_FAILED;
  if (FAILED(spOp->put_Completed(spHandler.Get()))) return YW_WIN_OCR_ERR_FAILED;
  DWORD dwWait = WaitForSingleObject(spHandler->Event(), kOcrTimeoutMs);
  if (WAIT_OBJECT_0 != dwWait)
  {
    ComPtr<IAsyncInfo> spInfo;
    if (SUCCEEDED(spOp.As(&spInfo)) && spInfo) (void)spInfo->Cancel();
    return YW_WIN_OCR_ERR_TIMEOUT;
  }
  if (static_cast<int>(ABI::Windows::Foundation::AsyncStatus::Completed) != spHandler->Status())
    return YW_WIN_OCR_ERR_FAILED;
  ComPtr<IOcrResult> spResult;
  if (FAILED(spOp->GetResults(&spResult)) || (!spResult)) return YW_WIN_OCR_ERR_FAILED;
  return ExtractOcrResult(api, spResult.Get(), i32W, i32H, pstOut);
}
} /* namespace */

extern "C" int yw_win_ocr_recognize_bgra(dm_in const uint8 *pu8Bgra, dm_in int32 i32W,
                                         dm_in int32 i32H, dm_in int32 i32Stride,
                                         dm_out yw_win_ocr_result_st *pstOut)
{
  if (nullptr != pstOut) std::memset(pstOut, 0, sizeof(*pstOut));
  if ((!pu8Bgra) || (!pstOut) || (i32W < 4) || (i32H < 4) || (i32Stride < (i32W * 4)))
    return YW_WIN_OCR_ERR_FAILED;
  CombaseApi api;
  if (!api.Load()) return YW_WIN_OCR_ERR_FAILED;
  HRESULT hrInit = api.pRoInit(RO_INIT_MULTITHREADED);
  bool bNeedUninit = SUCCEEDED(hrInit);
  if (FAILED(hrInit) && (RPC_E_CHANGED_MODE != hrInit)) return YW_WIN_OCR_ERR_FAILED;
  int iRc = RunWinRtOcr(api, pu8Bgra, i32W, i32H, i32Stride, pstOut);
  if (bNeedUninit) api.pRoUninit();
  return iRc;
}

extern "C" void yw_win_ocr_free(dm_io yw_win_ocr_result_st *pstRes)
{
  if (nullptr == pstRes) return;
  std::free(pstRes->pcUtf8Pool);
  std::free(pstRes->pstWords);
  std::free(pstRes->pcFullText);
  std::memset(pstRes, 0, sizeof(*pstRes));
}
