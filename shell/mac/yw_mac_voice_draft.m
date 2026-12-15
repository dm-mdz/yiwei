/**
 ******************************************************************************
 * @file    yw_mac_voice_draft.m
 * @brief   macOS 语音防丢草稿环薄 ObjC 桥接（委托 shell/common/yw_shell_voice_draft，保留线程锁与快照拷贝）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#import "yw_mac_voice_draft.h"
#include "yw_shell_voice_draft.h"
#include <stdlib.h>

@interface YWMacVoiceDraftEntry ()
@property(nonatomic, assign, readwrite) uint64_t utterId;
@property(nonatomic, copy, readwrite) NSString *timeLabel;
@property(nonatomic, copy, readwrite) NSString *text;
@end

@implementation YWMacVoiceDraftEntry

- (NSUInteger)charCount
{
  return _text.length;
}

@end

static YWMacVoiceDraftEntry *yw_mac_draft_snapshot(const yw_shell_voice_draft_entry_st *e)
{
  YWMacVoiceDraftEntry *out = [[YWMacVoiceDraftEntry alloc] init];
  out.utterId = e->u64UtterID;
  out.timeLabel = [NSString stringWithUTF8String:e->acTimeHHMM] ?: @"00:00";
  out.text = (e->pcText != NULL) ? ([NSString stringWithUTF8String:e->pcText] ?: @"") : @"";
  return out;
}

@implementation YWMacVoiceDraftStore
{
  yw_shell_voice_draft_ring_st _ring;
}

+ (instancetype)sharedStore
{
  static YWMacVoiceDraftStore *s_store = nil;
  static dispatch_once_t s_once;
  dispatch_once(&s_once, ^{
    s_store = [[YWMacVoiceDraftStore alloc] init];
  });
  return s_store;
}

- (instancetype)init
{
  self = [super init];
  if (self != nil)
  {
    yw_shell_voice_draft_init(&_ring);
  }
  return self;
}

- (void)dealloc
{
  yw_shell_voice_draft_fini(&_ring);
}

- (void)appendSegment:(nullable NSString *)segment forUtterId:(uint64_t)utterId
{
  if (segment.length == 0u)
  {
    return;
  }
  const char *cSeg = segment.UTF8String;
  if (cSeg == NULL || cSeg[0] == '\0')
  {
    return;
  }
  @synchronized(self)
  {
    yw_shell_voice_draft_append(&_ring, utterId, cSeg);
  }
}

- (void)replaceFullText:(nullable NSString *)fullText forUtterId:(uint64_t)utterId
{
  if (fullText.length == 0u)
  {
    return;
  }
  const char *cFull = fullText.UTF8String;
  if (cFull == NULL || cFull[0] == '\0')
  {
    return;
  }
  @synchronized(self)
  {
    yw_shell_voice_draft_replace_full(&_ring, utterId, cFull);
  }
}

- (NSArray<YWMacVoiceDraftEntry *> *)entries
{
  @synchronized(self)
  {
    uint32 cnt = yw_shell_voice_draft_count(&_ring);
    NSMutableArray<YWMacVoiceDraftEntry *> *out = [NSMutableArray arrayWithCapacity:cnt];
    for (uint32 i = 0u; i < cnt; i++)
    {
      const yw_shell_voice_draft_entry_st *ent = yw_shell_voice_draft_get(&_ring, i);
      if (ent != NULL)
      {
        [out addObject:yw_mac_draft_snapshot(ent)];
      }
    }
    return [out copy];
  }
}

- (nullable YWMacVoiceDraftEntry *)latestEntry
{
  @synchronized(self)
  {
    const yw_shell_voice_draft_entry_st *ent = yw_shell_voice_draft_get(&_ring, 0u);
    return (ent != NULL) ? yw_mac_draft_snapshot(ent) : nil;
  }
}

- (nullable NSString *)textForIndex:(NSUInteger)index
{
  @synchronized(self)
  {
    if (index >= (NSUInteger)yw_shell_voice_draft_count(&_ring))
    {
      return nil;
    }
    const yw_shell_voice_draft_entry_st *ent = yw_shell_voice_draft_get(&_ring, (uint32)index);
    if (ent == NULL || ent->pcText == NULL)
    {
      return nil;
    }
    return [NSString stringWithUTF8String:ent->pcText];
  }
}

- (void)clearAll
{
  @synchronized(self)
  {
    yw_shell_voice_draft_clear(&_ring);
  }
}

+ (NSString *)previewSnippetForText:(nullable NSString *)text maxChars:(NSUInteger)maxChars
{
  if (text.length == 0u || maxChars == 0u)
  {
    return @"";
  }
  const char *cText = text.UTF8String;
  if (cText == NULL || cText[0] == '\0')
  {
    return @"";
  }
  char stackBuf[512];
  char *buf = stackBuf;
  size_t cap = sizeof(stackBuf);
  size_t need = ((size_t)maxChars * 4u) + 16u;
  if (need > cap)
  {
    buf = (char *)malloc(need);
    if (buf == NULL)
    {
      return @"";
    }
    cap = need;
  }
  yw_shell_voice_draft_preview(cText, buf, cap, (size_t)maxChars, 1);
  NSString *res = [NSString stringWithUTF8String:buf] ?: @"";
  if (buf != stackBuf)
  {
    free(buf);
  }
  return res;
}

@end
