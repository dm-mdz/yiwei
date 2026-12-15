/**
 ******************************************************************************
 * @file    yw_cap_win_ocr.h
 * @brief   Windows 原生离线 OCR（Windows.Media.Ocr WinRT COM）纯 C 桥接契约。
 *
 * 约束（LLD-03 §2.3）：
 *   - 使用模块私有错误码，严禁修改冻结的 src/proto/yw_err.h；
 *   - 零额外 OCR 模型文件、零 C++/CX /ZW 扩展、零外部 NuGet 依赖。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_CAP_WIN_OCR_H
#define YW_CAP_WIN_OCR_H

#include <dm/type.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_WIN_OCR_OK 0
#define YW_WIN_OCR_ERR_NO_LANG (-101)  /* 系统未安装任何 Windows OCR 语言包 */
#define YW_WIN_OCR_ERR_TIMEOUT (-102)  /* 识别超时 (>5s) */
#define YW_WIN_OCR_ERR_FAILED (-103)   /* WinRT/COM 调用异常或非法入参 */

typedef struct yw_win_ocr_word
{
  int32 i32X;
  int32 i32Y;
  int32 i32W;
  int32 i32H;
  uint32 u32TextOff; /* 在 pcUtf8Pool 中的字节偏移 */
  uint32 u32TextLen;
} yw_win_ocr_word_st;

typedef struct yw_win_ocr_result
{
  char *pcUtf8Pool;             /* 全部识别词 UTF-8 缓冲（由 yw_win_ocr_free 释放） */
  size_t uPoolLen;
  yw_win_ocr_word_st *pstWords; /* 逐词包围盒数组 */
  uint32 u32WordCnt;
  char *pcFullText;             /* 按行换行拼接后的完整 UTF-8 文本 */
} yw_win_ocr_result_st;

/* 识别 32bpp top-down BGRA 位图；可在独立一次性工作线程安全调用 */
int yw_win_ocr_recognize_bgra(dm_in const uint8 *pu8Bgra, dm_in int32 i32W, dm_in int32 i32H,
                              dm_in int32 i32Stride, dm_out yw_win_ocr_result_st *pstOut);

/* 释放 yw_win_ocr_recognize_bgra 产出的全部堆内存并清零结构 */
void yw_win_ocr_free(dm_io yw_win_ocr_result_st *pstRes);

#ifdef __cplusplus
}
#endif

#endif /* YW_CAP_WIN_OCR_H */
