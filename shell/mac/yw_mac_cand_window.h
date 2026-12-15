/**
 ******************************************************************************
 * @file    yw_mac_cand_window.h
 * @brief   1:1 复刻 main.swift 的 7 候选精简条与 0.8s 独立中/英小块（兼容导入独立语音浮条头）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_MAC_CAND_WINDOW_H
#define YW_MAC_CAND_WINDOW_H

#import <Cocoa/Cocoa.h>
#import "yw_mac_theme.h"
#import "yw_mac_uds_client.h"
#import "yw_mac_voice_window.h"

NS_ASSUME_NONNULL_BEGIN

/* 纯静态候选数组截断函数（硬上限 7 项，零多余角标） */
/* YW_TEST_HOOK */
NSArray<NSString *> *yw_mac_clamp_candidates(NSArray<NSString *> *_Nullable items);

@interface YWMacCandidateView : NSView

@property(nonatomic, copy) NSArray<NSString *> *items;
@property(nonatomic, assign) NSUInteger highlightedIndex;
@property(nonatomic, assign, readonly) NSInteger hoveredIndex; /* -1 表示无鼠标悬停 */
@property(nonatomic, copy, nullable) NSString *modeLabel; /* 非 nil 时渲染独立 0.8s 中/英小块 */
@property(nonatomic, copy, nullable) void (^onSelect)(NSUInteger index);
@property(nonatomic, strong, nullable) NSNumber *forcedDarkAppearance; /* 供单测/快照固定深浅色 */
@property(nonatomic, assign, readonly) CGFloat shadowMargin;
@property(nonatomic, assign, readonly) NSSize contentSize;

- (NSSize)measureFittingSize;
- (NSInteger)candidateIndexAtPoint:(NSPoint)point;
- (void)clearHover;

@end

@interface YWMacCandidateWindow : NSObject

@property(nonatomic, assign, readonly) BOOL isVisible;
@property(nonatomic, assign, readonly) NSTimeInterval capsuleDurationSec;
@property(nonatomic, assign, readonly) NSUInteger flashToken;
@property(nonatomic, strong, readonly) YWMacCandidateView *candidateView;

+ (instancetype)sharedWindow;

- (void)showCandidates:(NSArray<NSString *> *)items
           highlighted:(NSUInteger)highlighted
                 caret:(NSRect)caret
              onSelect:(void (^)(NSUInteger index))onSelect;

/* 单击 Shift 后光标旁独立显示 0.8s「中」或「英」小块，自动淡出 */
- (void)flashModeLabel:(NSString *)label caret:(NSRect)caret;

- (void)hide;

@end

NS_ASSUME_NONNULL_END

#endif /* YW_MAC_CAND_WINDOW_H */
