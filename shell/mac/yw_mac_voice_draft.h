/**
 ******************************************************************************
 * @file    yw_mac_voice_draft.h
 * @brief   纯内存最近语音防丢草稿环形存储（最多 5 条、单条上限 32 KB、0 落盘、0 日志）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_MAC_VOICE_DRAFT_H
#define YW_MAC_VOICE_DRAFT_H

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

#define YW_MAC_VOICE_DRAFT_MAX_ITEMS 5u
#define YW_MAC_VOICE_DRAFT_MAX_BYTES 32768u

@interface YWMacVoiceDraftEntry : NSObject
@property(nonatomic, assign, readonly) uint64_t utterId;
@property(nonatomic, copy, readonly) NSString *timeLabel;
@property(nonatomic, copy, readonly) NSString *text;
@property(nonatomic, assign, readonly) NSUInteger charCount;
@end

@interface YWMacVoiceDraftStore : NSObject

+ (instancetype)sharedStore;

/* 按 utterId 累加分段文本（单条上限 32 KB 防 OOM，最多保留最新 5
 * 次非空会话，绝不写盘/不打明文日志） */
- (void)appendSegment:(nullable NSString *)segment forUtterId:(uint64_t)utterId;

/* 整句润色替换或终态汇总时更新该 utterId 全文 */
- (void)replaceFullText:(nullable NSString *)fullText forUtterId:(uint64_t)utterId;

/* 按最新优先返回只读草稿列表（0..5 条） */
- (NSArray<YWMacVoiceDraftEntry *> *)entries;
- (nullable YWMacVoiceDraftEntry *)latestEntry;
- (nullable NSString *)textForIndex:(NSUInteger)index;
- (void)clearAll;

/* 生成菜单子项预览摘要（压平换行、截断至最多 maxChars 个字符并附省略号） */
+ (NSString *)previewSnippetForText:(nullable NSString *)text maxChars:(NSUInteger)maxChars;

@end

NS_ASSUME_NONNULL_END

#endif /* YW_MAC_VOICE_DRAFT_H */
