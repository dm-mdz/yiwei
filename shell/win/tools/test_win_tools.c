/**
 ******************************************************************************
 * @file    test_win_tools.c
 * @brief   TC-L1-17 单元测试：管道端点、剪贴板防回环/PNG/HDROP、拓扑自机去重、热键与发现裁剪。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "yw_tools_clip.h"
#include "yw_tools_topo.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static int g_iPass = 0;
static int g_iFail = 0;

#define YW_CHECK(expr)                                                                             \
  do                                                                                               \
  {                                                                                                \
    (expr) ? (void)(g_iPass++)                                                                     \
           : (void)(g_iFail++, fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr));    \
  } while (0)

/* 与 src/tools_svc.c:344-353 逐字节一致的参考 FNV-1a 实现 */
static uint32 yw__ref_fnv1a(const char *pcDir)
{
  uint32 u32H = 2166136261u;
  const char *p = pcDir;
  while ('\0' != *p)
  {
    u32H ^= (uint8)(*p);
    u32H *= 16777619u;
    p++;
  }
  return u32H;
}

static void test_pipe_endpoint_parity(void)
{
  char acEp[128];
  char acWant[128];
  const char *pcCustom = "C:/Users/tester/yiwei_custom_dir";

  YW_CHECK(1 == yw_win_tools_pipe_endpoint(NULL, acEp, sizeof(acEp)));
  YW_CHECK(0 == strcmp(acEp, "\\\\.\\pipe\\yiwei_tools"));

  YW_CHECK(1 == yw_win_tools_pipe_endpoint("", acEp, sizeof(acEp)));
  YW_CHECK(0 == strcmp(acEp, "\\\\.\\pipe\\yiwei_tools"));

  YW_CHECK(1 == yw_win_tools_pipe_endpoint(pcCustom, acEp, sizeof(acEp)));
  (void)snprintf(acWant, sizeof(acWant), "\\\\.\\pipe\\yiwei_tools_%08x", yw__ref_fnv1a(pcCustom));
  YW_CHECK(0 == strcmp(acEp, acWant));

  YW_CHECK(0 == yw_win_tools_pipe_endpoint(NULL, NULL, 64u));
  YW_CHECK(0 == yw_win_tools_pipe_endpoint(NULL, acEp, 8u));
}

typedef struct yw__mock_push
{
  uint32 u32PushCnt;
  uint8 u8LastBack;
  uint32 u32LastLen;
} yw__mock_push_st;

static void yw__mock_clip_push(dm_io void *pvUser, dm_in uint8 u8Back, dm_in const uint8 *pu8Utf8,
                               dm_in uint32 u32Len)
{
  yw__mock_push_st *pM = (yw__mock_push_st *)pvUser;
  (void)pu8Utf8;
  pM->u32PushCnt++;
  pM->u8LastBack = u8Back;
  pM->u32LastLen = u32Len;
}

static void test_clip_antiloop_and_wire_limit(void)
{
  yw_tools_clip_st stClip;
  yw__mock_push_st stPush;
  DWORD dwSeq = 42u;

  /* 1) 纯函数边界：同序号防乒乓 + 0 长度拒绝 + 262105B 临界放行 / 262106B 拦截 */
  YW_CHECK(0 == yw_win_tools_clip_should_push(dwSeq, dwSeq, 16u));
  YW_CHECK(1 == yw_win_tools_clip_should_push(dwSeq + 1u, dwSeq, 16u));
  YW_CHECK(0 == yw_win_tools_clip_should_push(dwSeq + 1u, dwSeq, 0u));
  YW_CHECK(1 == yw_win_tools_clip_should_push(dwSeq + 1u, dwSeq, YW_WIN_TOOLS_CLIP_WIRE_MAX));
  YW_CHECK(0 == yw_win_tools_clip_should_push(dwSeq + 1u, dwSeq, YW_WIN_TOOLS_CLIP_WIRE_MAX + 1u));

  /* 2) 模拟 CLIP_APPLY 写入 dwAppliedClipSeq 后立即收到同序号 WM_CLIPBOARDUPDATE -> 0 次 PUSH */
  yw_tools_clip_init(&stClip);
  memset(&stPush, 0, sizeof(stPush));
  stClip.bListenerAttached = 1;
  stClip.dwAppliedClipSeq = GetClipboardSequenceNumber();
  yw_tools_clip_on_update(&stClip, NULL, yw__mock_clip_push, &stPush);
  YW_CHECK(0u == stPush.u32PushCnt);
}

static void test_clip_png_and_hdrop_roundtrip(void)
{
  /* 1) HDROP 序列化与反序列化（\n 分隔 UTF-8 路径，匹配 Mac 协议） */
  const char *pcLines = "C:\\Temp\\alpha.txt\nC:\\Temp\\dir\\beta.png";
  HGLOBAL hDrop = NULL;
  char acOut[512] = {0};
  uint32 uFileCnt = 0u;
  uint64 u64Total = 0u;

  YW_CHECK(1 == yw_tools_clip_build_hdrop(pcLines, strlen(pcLines), &hDrop));
  YW_CHECK(NULL != hDrop);
  if (NULL != hDrop)
  {
    YW_CHECK(1 == yw_tools_clip_parse_hdrop(hDrop, acOut, sizeof(acOut), &uFileCnt, &u64Total));
    YW_CHECK(2u == uFileCnt);
    YW_CHECK(0 == strcmp(acOut, pcLines));
    (void)GlobalFree(hDrop);
  }

  /* 1b) YW-088: 仅存在路径才构 CF_HDROP，远端不存在/Mac 路径绝不污染本机剪贴板 */
  {
    const char *pcGhost = "/Users/mac/ghost_088.txt\nC:\\NoSuchDir_YW088\\ghost.bin";
    HGLOBAL hGhost = NULL;
    wchar_t awDir[MAX_PATH] = {0};
    wchar_t awReal[MAX_PATH * 2] = {0};
    char acRealUtf8[MAX_PATH * 3] = {0};
    char acMixed[MAX_PATH * 4] = {0};
    FILE *fp = NULL;

    YW_CHECK(0 == yw_tools_clip_build_existing_hdrop(pcGhost, strlen(pcGhost), &hGhost));
    YW_CHECK(NULL == hGhost);

    YW_CHECK(GetTempPathW(MAX_PATH, awDir) > 0u);
    (void)_snwprintf(awReal, MAX_PATH * 2, L"%lsyw_test_088_%lu.txt", awDir,
                     (unsigned long)GetCurrentProcessId());
    awReal[(MAX_PATH * 2) - 1] = L'\0';
    fp = _wfopen(awReal, L"wb");
    YW_CHECK(NULL != fp);
    if (NULL != fp)
    {
      (void)fwrite("yw088", 1u, 5u, fp);
      (void)fclose(fp);
    }
    YW_CHECK(WideCharToMultiByte(CP_UTF8, 0u, awReal, -1, acRealUtf8, (int)sizeof(acRealUtf8),
                                 NULL, NULL) > 1);
    (void)snprintf(acMixed, sizeof(acMixed), "/Users/mac/nonexist.txt\n%s\nC:\\NoSuch\\x.dat",
                   acRealUtf8);
    hDrop = NULL;
    YW_CHECK(1 == yw_tools_clip_build_existing_hdrop(acMixed, strlen(acMixed), &hDrop));
    YW_CHECK(NULL != hDrop);
    if (NULL != hDrop)
    {
      memset(acOut, 0, sizeof(acOut));
      uFileCnt = 0u;
      u64Total = 0u;
      YW_CHECK(1 == yw_tools_clip_parse_hdrop(hDrop, acOut, sizeof(acOut), &uFileCnt, &u64Total));
      YW_CHECK((1u == uFileCnt) && (5u == u64Total) && (0 == strcmp(acOut, acRealUtf8)));
      (void)GlobalFree(hDrop);
    }
    (void)DeleteFileW(awReal);
  }

  /* 2) 32bpp DIB -> 临时 PNG -> 32bpp DIB 往返编码，并校验 >20MB 护栏 */
  {
    uint8 au8Dib[sizeof(BITMAPINFOHEADER) + (4u * 4u * 4u)];
    BITMAPINFOHEADER *pH = (BITMAPINFOHEADER *)au8Dib;
    uint8 *pPx = au8Dib + sizeof(BITMAPINFOHEADER);
    wchar_t awDir[MAX_PATH] = {0};
    wchar_t awPng[MAX_PATH * 2] = {0};
    HGLOBAL hDecoded = NULL;
    uint32 i = 0u;

    memset(au8Dib, 0, sizeof(au8Dib));
    pH->biSize = (DWORD)sizeof(BITMAPINFOHEADER);
    pH->biWidth = 4;
    pH->biHeight = 4;
    pH->biPlanes = 1u;
    pH->biBitCount = 32u;
    pH->biCompression = BI_RGB;
    pH->biSizeImage = 4u * 4u * 4u;
    for (i = 0u; i < 16u; i++)
    {
      pPx[i * 4u + 0u] = 0x11u; /* B */
      pPx[i * 4u + 1u] = 0x88u; /* G */
      pPx[i * 4u + 2u] = 0xEEu; /* R */
      pPx[i * 4u + 3u] = 0x00u; /* 传统 GDI 0 alpha 应自动转不透明 */
    }

    YW_CHECK(GetTempPathW(MAX_PATH, awDir) > 0u);
    (void)_snwprintf(awPng, MAX_PATH * 2, L"%lsyw_test_clip_%lu.png", awDir,
                     (unsigned long)GetCurrentProcessId());
    awPng[(MAX_PATH * 2) - 1] = L'\0';
    YW_CHECK(1 == yw_tools_clip_encode_dib_to_png_file(au8Dib, sizeof(au8Dib), awPng));
    YW_CHECK(1 == yw_tools_clip_decode_png_file_to_dib(awPng, &hDecoded));
    YW_CHECK(NULL != hDecoded);
    if (NULL != hDecoded)
    {
      const BITMAPINFOHEADER *pOutH = (const BITMAPINFOHEADER *)GlobalLock(hDecoded);
      YW_CHECK(NULL != pOutH);
      if (NULL != pOutH)
      {
        const uint8 *pOutPx = (const uint8 *)pOutH + sizeof(BITMAPINFOHEADER);
        YW_CHECK(4 == pOutH->biWidth);
        YW_CHECK(4 == pOutH->biHeight);
        YW_CHECK(32u == pOutH->biBitCount);
        YW_CHECK(0x11u == pOutPx[0]);
        YW_CHECK(0x88u == pOutPx[1]);
        YW_CHECK(0xEEu == pOutPx[2]);
        YW_CHECK(0xFFu == pOutPx[3]);
        (void)GlobalUnlock(hDecoded);
      }
      (void)GlobalFree(hDecoded);
    }
    (void)DeleteFileW(awPng);

    /* 超 20 MB 上限拦截 */
    YW_CHECK(0 == yw_tools_clip_encode_dib_to_png_file(au8Dib, YW_WIN_TOOLS_CLIP_IMG_MAX + 1u,
                                                       awPng));
  }
}

static void test_clip_hdrop_existing_bounds(void)
{
  wchar_t awDir[MAX_PATH] = {0};
  wchar_t awReal1[MAX_PATH * 2] = {0};
  wchar_t awReal2[MAX_PATH * 2] = {0};
  char acReal1[MAX_PATH * 3] = {0};
  char acReal2[MAX_PATH * 3] = {0};
  char acLongGhost[1200] = {0};
  char acCase[4096] = {0};
  char acOut[8192] = {0};
  FILE *fp = NULL;
  HGLOBAL hDrop = NULL;
  uint32 uFileCnt = 0u;
  uint64 u64Total = 0u;
  size_t uOff = 0u;
  uint32 i = 0u;

  YW_CHECK(GetTempPathW(MAX_PATH, awDir) > 0u);
  (void)_snwprintf(awReal1, MAX_PATH * 2, L"%lsyw_088_a_%lu.txt", awDir,
                   (unsigned long)GetCurrentProcessId());
  awReal1[(MAX_PATH * 2) - 1] = L'\0';
  (void)_snwprintf(awReal2, MAX_PATH * 2, L"%lsyw_088_b_%lu.txt", awDir,
                   (unsigned long)GetCurrentProcessId());
  awReal2[(MAX_PATH * 2) - 1] = L'\0';

  fp = _wfopen(awReal1, L"wb");
  YW_CHECK(NULL != fp);
  if (NULL != fp)
  {
    (void)fwrite("hello", 1u, 5u, fp);
    (void)fclose(fp);
  }
  fp = _wfopen(awReal2, L"wb");
  YW_CHECK(NULL != fp);
  if (NULL != fp)
  {
    (void)fwrite("yiwei88", 1u, 7u, fp);
    (void)fclose(fp);
  }
  YW_CHECK(WideCharToMultiByte(CP_UTF8, 0u, awReal1, -1, acReal1, (int)sizeof(acReal1), NULL,
                               NULL) > 1);
  YW_CHECK(WideCharToMultiByte(CP_UTF8, 0u, awReal2, -1, acReal2, (int)sizeof(acReal2), NULL,
                               NULL) > 1);

  /* 构造 ~987 字节的超长不存在路径（远大于有效短路径，旧两趟实现必触发堆尾越界写） */
  uOff = (size_t)snprintf(acLongGhost, sizeof(acLongGhost), "C:\\NoSuchDir_YW088_Boundary");
  for (i = 0u; (i < 40u) && (uOff + 36u < sizeof(acLongGhost)); i++)
  {
    int iWr = snprintf(acLongGhost + uOff, sizeof(acLongGhost) - uOff, "\\seg_%02u_abcdefghijklmnop",
                       (unsigned int)i);
    if (iWr > 0)
    {
      uOff += (size_t)iWr;
    }
  }
  YW_CHECK(uOff > 800u);

  /* 1) 长不存在路径位于有效短路径之前 */
  (void)snprintf(acCase, sizeof(acCase), "%s\n%s", acLongGhost, acReal1);
  hDrop = NULL;
  YW_CHECK(1 == yw_tools_clip_build_existing_hdrop(acCase, strlen(acCase), &hDrop));
  YW_CHECK(NULL != hDrop);
  if (NULL != hDrop)
  {
    memset(acOut, 0, sizeof(acOut));
    uFileCnt = 0u;
    u64Total = 0u;
    YW_CHECK(1 == yw_tools_clip_parse_hdrop(hDrop, acOut, sizeof(acOut), &uFileCnt, &u64Total));
    YW_CHECK((1u == uFileCnt) && (5u == u64Total) && (0 == strcmp(acOut, acReal1)));
    (void)GlobalFree(hDrop);
  }

  /* 2) 长不存在路径位于有效短路径之后 */
  (void)snprintf(acCase, sizeof(acCase), "%s\n%s", acReal1, acLongGhost);
  hDrop = NULL;
  YW_CHECK(1 == yw_tools_clip_build_existing_hdrop(acCase, strlen(acCase), &hDrop));
  YW_CHECK(NULL != hDrop);
  if (NULL != hDrop)
  {
    memset(acOut, 0, sizeof(acOut));
    uFileCnt = 0u;
    u64Total = 0u;
    YW_CHECK(1 == yw_tools_clip_parse_hdrop(hDrop, acOut, sizeof(acOut), &uFileCnt, &u64Total));
    YW_CHECK((1u == uFileCnt) && (5u == u64Total) && (0 == strcmp(acOut, acReal1)));
    (void)GlobalFree(hDrop);
  }

  /* 3) 全部不存在路径（含多条超长路径） */
  (void)snprintf(acCase, sizeof(acCase), "%s\n%s\\tail.bin\n/Users/mac/none.txt", acLongGhost,
                 acLongGhost);
  hDrop = NULL;
  YW_CHECK(0 == yw_tools_clip_build_existing_hdrop(acCase, strlen(acCase), &hDrop));
  YW_CHECK(NULL == hDrop);

  /* 4) 超长混合列表（穿插大量长不存在路径 + 多条有效路径触发宽缓冲多次扩容） */
  {
    size_t uMixCap = 32768u;
    char *pcMix = (char *)malloc(uMixCap);
    char *pcWant = (char *)malloc(8192u);
    size_t uMixLen = 0u;
    size_t uWantLen = 0u;
    YW_CHECK((NULL != pcMix) && (NULL != pcWant));
    if ((NULL != pcMix) && (NULL != pcWant))
    {
      pcMix[0] = '\0';
      pcWant[0] = '\0';
      for (i = 0u; i < 12u; i++)
      {
        const char *pcReal = (0u == (i % 2u)) ? acReal1 : acReal2;
        int iWrM = snprintf(pcMix + uMixLen, uMixCap - uMixLen, "%s\\g%u\r\n%s\n%s\\t%u\n",
                            acLongGhost, (unsigned int)i, pcReal, acLongGhost, (unsigned int)i);
        int iWrW = snprintf(pcWant + uWantLen, 8192u - uWantLen, "%s%s",
                            (uWantLen > 0u) ? "\n" : "", pcReal);
        if (iWrM > 0)
        {
          uMixLen += (size_t)iWrM;
        }
        if (iWrW > 0)
        {
          uWantLen += (size_t)iWrW;
        }
      }
      YW_CHECK(uMixLen > 20000u);
      hDrop = NULL;
      YW_CHECK(1 == yw_tools_clip_build_existing_hdrop(pcMix, uMixLen, &hDrop));
      YW_CHECK(NULL != hDrop);
      if (NULL != hDrop)
      {
        memset(acOut, 0, sizeof(acOut));
        uFileCnt = 0u;
        u64Total = 0u;
        YW_CHECK(1 == yw_tools_clip_parse_hdrop(hDrop, acOut, sizeof(acOut), &uFileCnt, &u64Total));
        YW_CHECK((12u == uFileCnt) && (72u == u64Total) && (0 == strcmp(acOut, pcWant)));
        (void)GlobalFree(hDrop);
      }
    }
    free(pcWant);
    free(pcMix);
  }

  (void)DeleteFileW(awReal1);
  (void)DeleteFileW(awReal2);
}

static void test_file_send_256_guard_and_topo(void)
{
  wchar_t awMsg[128];
  yw_tools_topo_st stTopo;
  const char *pcSnap =
      "{\"self_id\":\"aaaa\",\"name\":\"Peer-A\",\"port\":47800,\"code\":\"K7M4-P2XQ\","
      "\"members\":[{\"id\":\"bbbb\",\"name\":\"MacBook\",\"ip\":\"192.168.1.9\","
      "\"port\":47800,\"os\":1,\"online\":true,\"gx\":1,\"gy\":0}]}";

  YW_CHECK(0 == yw_win_tools_validate_send_count(0u, awMsg, 128u));
  YW_CHECK(1 == yw_win_tools_validate_send_count(1u, awMsg, 128u));
  YW_CHECK(1 == yw_win_tools_validate_send_count(256u, awMsg, 128u));
  YW_CHECK(0 == yw_win_tools_validate_send_count(257u, awMsg, 128u));
  YW_CHECK(0 == wcscmp(awMsg,
                       L"\x8BF7\x628A\x6587\x4EF6\x653E\x8FDB\x6587\x4EF6\x5939\x540E"
                       L"\x76F4\x63A5\x53D1\x9001\x6587\x4EF6\x5939"));

  yw_tools_topo_init(&stTopo);
  yw_tools_topo_parse_snapshot(&stTopo, pcSnap);
  YW_CHECK(2u == stTopo.u32PeerCnt);
  YW_CHECK(1u == yw_tools_topo_online_peer_count(&stTopo));
  YW_CHECK(0 == strcmp(stTopo.acCode, "K7M4-P2XQ"));
  YW_CHECK(0 == yw_tools_topo_is_lonely_pos(&stTopo, 1, 1, 0));
  YW_CHECK(1 == yw_tools_topo_is_lonely_pos(&stTopo, 1, 3, 0));
  YW_CHECK(0 == yw_tools_topo_has_lonely_online(&stTopo));
}

static void test_topo_duplicate_self_dedup_and_drag(void)
{
  yw_tools_topo_st stTopo;
  uint32 i = 0u;
  uint32 uSelfCnt = 0u;
  char acMovedId[40] = {0};
  int32 iGx = 0;
  int32 iGy = 0;
  RECT rcCanvas = {0, 0, 288, 240};
  POINT ptLabelHit;

  /* members 已包含 self_id 时，严禁重复合成兜底本机卡片 */
  const char *pcSnapWithSelf =
      "{\"self_id\":\"aaaa\",\"self_name\":\"MyWin\",\"self_os\":2,\"port\":47800,"
      "\"code\":\"A1B2-C3D4\",\"members\":["
      "{\"id\":\"bbbb\",\"name\":\"MacBook\",\"ip\":\"192.168.1.9\",\"port\":47800,"
      "\"os\":1,\"online\":true,\"gx\":1,\"gy\":0},"
      "{\"id\":\"aaaa\",\"name\":\"MyWin\",\"ip\":\"192.168.1.10\",\"port\":47800,"
      "\"os\":2,\"online\":true,\"gx\":0,\"gy\":0}"
      "]}";

  yw_tools_topo_init(&stTopo);
  yw_tools_topo_parse_snapshot(&stTopo, pcSnapWithSelf);
  YW_CHECK(2u == stTopo.u32PeerCnt);
  YW_CHECK(1u == yw_tools_topo_online_peer_count(&stTopo));
  for (i = 0u; i < stTopo.u32PeerCnt; i++)
  {
    if (0 != stTopo.astPeers[i].bIsSelf)
    {
      uSelfCnt++;
      YW_CHECK(0 == strcmp(stTopo.astPeers[i].acId, "aaaa"));
      YW_CHECK(2u == stTopo.astPeers[i].u8Os);
    }
  }
  YW_CHECK(1u == uSelfCnt);

  /* 展开态允许拖拽本机卡片，且命中区覆盖名称标签 */
  stTopo.bExpanded = 1;
  ptLabelHit.x = 144 - 35;
  ptLabelHit.y = 108 + 26 + 10; /* 卡片底边以下名称标签区域 */
  YW_CHECK(1 == yw_tools_topo_hit_test(&rcCanvas, &stTopo, ptLabelHit, 96));

  stTopo.bDragging = 1;
  stTopo.iDragPeerIdx = 1; /* bIsSelf */
  stTopo.i32HoverGx = 1;
  stTopo.i32HoverGy = 1;
  YW_CHECK(1 == yw_tools_topo_drag_commit(&stTopo, acMovedId, sizeof(acMovedId), &iGx, &iGy));
  YW_CHECK(0 == strcmp(acMovedId, "aaaa"));
  YW_CHECK((1 == iGx) && (1 == iGy));

  /* 孤立在线设备检测 */
  stTopo.bDragging = 0;
  stTopo.astPeers[0].i32Gx = 3;
  stTopo.astPeers[0].i32Gy = 0;
  YW_CHECK(1 == yw_tools_topo_has_lonely_online(&stTopo));
}

static void test_hotkey_digits_and_format(void)
{
  char acSpec[64];
  wchar_t awDisp[64];

  /* 录制数字键 0-9 与字母键 A-Z */
  YW_CHECK(1 == yw_win_tools_hotkey_from_vk('A', 1, 1, 0, acSpec, sizeof(acSpec)));
  YW_CHECK(0 == strcmp(acSpec, "ctrl+shift+a"));

  YW_CHECK(1 == yw_win_tools_hotkey_from_vk('0', 1, 0, 1, acSpec, sizeof(acSpec)));
  YW_CHECK(0 == strcmp(acSpec, "ctrl+alt+0"));

  YW_CHECK(1 == yw_win_tools_hotkey_from_vk('9', 0, 1, 1, acSpec, sizeof(acSpec)));
  YW_CHECK(0 == strcmp(acSpec, "shift+alt+9"));

  /* 仅 Shift 或非字母数字应拒绝 */
  YW_CHECK(0 == yw_win_tools_hotkey_from_vk('5', 0, 1, 0, acSpec, sizeof(acSpec)));
  YW_CHECK(0 == yw_win_tools_hotkey_from_vk(VK_SPACE, 1, 0, 0, acSpec, sizeof(acSpec)));

  /* 规范展示格式化（Ctrl+Shift+A 而非 raw shift+ctrl+a） */
  yw_win_tools_hotkey_format("shift+ctrl+a", awDisp, 64u);
  YW_CHECK(0 == wcscmp(awDisp, L"Ctrl+Shift+A"));

  yw_win_tools_hotkey_format("alt+ctrl+9", awDisp, 64u);
  YW_CHECK(0 == wcscmp(awDisp, L"Ctrl+Alt+9"));

  yw_win_tools_hotkey_format("shift+alt+0", awDisp, 64u);
  YW_CHECK(0 == wcscmp(awDisp, L"Shift+Alt+0"));

  yw_win_tools_hotkey_format("", awDisp, 64u);
  YW_CHECK(0 == wcscmp(awDisp, L"Ctrl+Shift+A"));
}

static void test_found_peer_pruning(void)
{
  yw_tools_topo_st stTopo;
  yw_tools_found_st astFound[YW_TOOLS_FOUND_MAX];
  uint32 uFoundCnt = 3u;
  uint32 uRemoved = 0u;
  const char *pcSnap =
      "{\"self_id\":\"self1\",\"name\":\"Win\",\"port\":47800,\"code\":\"1111-2222\","
      "\"members\":["
      "{\"id\":\"self1\",\"name\":\"Win\",\"ip\":\"192.168.1.2\",\"port\":47800,\"os\":2,"
      "\"online\":true,\"gx\":0,\"gy\":0},"
      "{\"id\":\"peer_joined\",\"name\":\"Mac\",\"ip\":\"192.168.1.3\",\"port\":47800,\"os\":1,"
      "\"online\":true,\"gx\":1,\"gy\":0}"
      "]}";

  yw_tools_topo_init(&stTopo);
  yw_tools_topo_parse_snapshot(&stTopo, pcSnap);

  memset(astFound, 0, sizeof(astFound));
  (void)snprintf(astFound[0].acId, sizeof(astFound[0].acId), "peer_joined");
  (void)snprintf(astFound[0].acName, sizeof(astFound[0].acName), "Mac");
  (void)snprintf(astFound[1].acId, sizeof(astFound[1].acId), "peer_new");
  (void)snprintf(astFound[1].acName, sizeof(astFound[1].acName), "LinuxBox");
  (void)snprintf(astFound[2].acId, sizeof(astFound[2].acId), "self1");
  (void)snprintf(astFound[2].acName, sizeof(astFound[2].acName), "Win");

  uRemoved = yw_tools_topo_prune_found(&stTopo, astFound, &uFoundCnt);
  YW_CHECK(2u == uRemoved);
  YW_CHECK(1u == uFoundCnt);
  YW_CHECK(0 == strcmp(astFound[0].acId, "peer_new"));
  YW_CHECK(0 == strcmp(astFound[0].acName, "LinuxBox"));
}

int main(void)
{
  test_pipe_endpoint_parity();
  test_clip_antiloop_and_wire_limit();
  test_clip_png_and_hdrop_roundtrip();
  test_clip_hdrop_existing_bounds();
  test_file_send_256_guard_and_topo();
  test_topo_duplicate_self_dedup_and_drag();
  test_hotkey_digits_and_format();
  test_found_peer_pruning();
  (void)fprintf(stdout, "test_win_tools: %d passed, %d failed\n", g_iPass, g_iFail);
  return (0 == g_iFail) ? 0 : 1;
}
