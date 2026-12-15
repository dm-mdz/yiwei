/**
 ******************************************************************************
 * @file    yw_shell_voice_text.h
 * @brief   三端外壳共用 UTF-8 / Unicode 语音文本算法（纯 C11，0 OS 依赖）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_SHELL_VOICE_TEXT_H
#define YW_SHELL_VOICE_TEXT_H

#include <dm/type.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_SHELL_VOICE_CTX_TERM_MAX 8u
#define YW_SHELL_VOICE_CTX_TERM_CAP 32u

/* 判断紧随光标后的 Unicode 码点是否属于句中位置（汉字/字母数字/中英文逗号顿号分号） */
int yw_shell_voice_is_mid_sentence_char(dm_in uint32 u32Cp);

/* 句中插话时剥离末尾中文句号（。），返回剥离后的字节长度 */
size_t yw_shell_voice_trim_mid_sentence(dm_io char *pcUtf8, dm_in int bMidSentence);

/* 从光标前 UTF-8 窗口（末 100 码点）逆序去重提取最多 8 个邻近技术术语 */
uint32 yw_shell_voice_extract_context_terms_utf8(
    dm_in const char *pcPrecedingUtf8, dm_in size_t uByteLen,
    dm_out char aacTerms[YW_SHELL_VOICE_CTX_TERM_MAX][YW_SHELL_VOICE_CTX_TERM_CAP],
    dm_in uint32 u32MaxTerms);

/* 单行末 N 码点截尾：换行(\r\n/\r/\n)压平为单空格，超 uMaxChars 保留末 N 码点并前置 '…' */
size_t yw_shell_voice_tail_clamp_utf8(dm_in const char *pcUtf8, dm_in size_t uMaxChars,
                                      dm_out char *pcOut, dm_in size_t uCap);

#ifdef __cplusplus
}
#endif

#endif /* YW_SHELL_VOICE_TEXT_H */
