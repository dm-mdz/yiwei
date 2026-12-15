/**
 ******************************************************************************
 * @file    yw_plat_http_mac.m
 * @brief   macOS 原生 NSURLSession HTTPS 实现（防 POST 重定向泄漏、逐跳白名单与大文件超时）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#import <Foundation/Foundation.h>

#define DM_LOG_MOD "yiwei.plat.http.mac"
#include "yw_plat_http_common.h"
#include "../proto/yw_err.h"
#include <dm.h>
#include <dm/log.h>

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#define YW__MAC_DL_RESOURCE_SEC 86400.0
#ifndef YW_VERSION_STR
#define YW_VERSION_STR "0.2.0"
#endif

@interface YWHttpDelegate : NSObject <NSURLSessionDataDelegate>
@property(nonatomic, assign) const char *const *allowHosts;
@property(nonatomic, assign) uint32 allowHostCnt;
@property(nonatomic, assign) BOOL blockRedirect;
@property(nonatomic, assign) uint32 hopCount;
@property(nonatomic, assign) yw_http_prog_cb progCb;
@property(nonatomic, assign) void *progUser;
@property(nonatomic, assign) int partFd;
@property(nonatomic, assign) uint64 doneBytes;
@property(nonatomic, assign) uint64 totalBytes;
@property(nonatomic, assign) int32 httpStatus;
@property(nonatomic, assign) int errCode;
@property(nonatomic, copy) NSString *respEtag;
@property(nonatomic, strong) NSMutableData *respBuf;
@property(nonatomic, assign) size_t respCap;
@property(nonatomic, strong) dispatch_semaphore_t doneSem;
@end

@implementation YWHttpDelegate

- (void)URLSession:(NSURLSession *)session
                          task:(NSURLSessionTask *)task
    willPerformHTTPRedirection:(NSHTTPURLResponse *)response
                    newRequest:(NSURLRequest *)request
             completionHandler:(void (^)(NSURLRequest *_Nullable))completionHandler
{
  (void)session;
  (void)response;
  if (self.blockRedirect || (self.hopCount >= YW_PLAT_HTTP_MAX_HOPS))
  {
    self.errCode = YW_ERR_MODEL_HOST_DENY;
    completionHandler(nil);
    [task cancel];
    return;
  }
  self.hopCount++;
  const char *pcNextUrl = request.URL.absoluteString.UTF8String;
  int iRc = yw_plat_http_check_url(pcNextUrl, self.allowHosts, self.allowHostCnt);
  if (DM_SUCCESS != iRc)
  {
    self.errCode = iRc;
    completionHandler(nil);
    [task cancel];
    return;
  }
  completionHandler(request);
}

- (void)URLSession:(NSURLSession *)session
              dataTask:(NSURLSessionDataTask *)dataTask
    didReceiveResponse:(NSURLResponse *)response
     completionHandler:(void (^)(NSURLSessionResponseDisposition))completionHandler
{
  (void)session;
  (void)dataTask;
  if ([response isKindOfClass:[NSHTTPURLResponse class]])
  {
    NSHTTPURLResponse *httpResp = (NSHTTPURLResponse *)response;
    self.httpStatus = (int32)httpResp.statusCode;
    self.respEtag = [httpResp valueForHTTPHeaderField:@"ETag"];
    if (httpResp.expectedContentLength > 0)
    {
      self.totalBytes = (uint64)httpResp.expectedContentLength;
    }
  }
  completionHandler(NSURLSessionResponseAllow);
}

- (void)URLSession:(NSURLSession *)session
          dataTask:(NSURLSessionDataTask *)dataTask
    didReceiveData:(NSData *)data
{
  (void)session;
  if (DM_SUCCESS != self.errCode)
  {
    [dataTask cancel];
    return;
  }
  if (self.partFd >= 0)
  {
    const uint8 *pu8Cur = (const uint8 *)data.bytes;
    size_t uLeft = (size_t)data.length;
    while (uLeft > 0u)
    {
      ssize_t iWr = write(self.partFd, pu8Cur, uLeft);
      if (iWr > 0)
      {
        pu8Cur += (size_t)iWr;
        uLeft -= (size_t)iWr;
      }
      else if ((iWr < 0) && (EINTR == errno))
      {
        continue;
      }
      else
      {
        self.errCode = DM_IO;
        [dataTask cancel];
        return;
      }
    }
    self.doneBytes += (uint64)data.length;
    if (NULL != self.progCb)
    {
      if (0 != self.progCb(self.doneBytes, self.totalBytes, self.progUser))
      {
        self.errCode = DM_BUSY;
        [dataTask cancel];
      }
    }
  }
  else if (nil != self.respBuf)
  {
    if ((data.length >= self.respCap) || (self.respBuf.length > (self.respCap - 1u - data.length)))
    {
      self.errCode = DM_OVERFLOW;
      [dataTask cancel];
      return;
    }
    [self.respBuf appendData:data];
  }
}

- (void)URLSession:(NSURLSession *)session
                    task:(NSURLSessionTask *)task
    didCompleteWithError:(NSError *)error
{
  (void)session;
  (void)task;
  if ((nil != error) && (DM_SUCCESS == self.errCode))
  {
    if (NSURLErrorTimedOut == error.code)
    {
      self.errCode = DM_TIMEOUT;
    }
    else
    {
      self.errCode = DM_IO;
    }
  }
  dispatch_semaphore_signal(self.doneSem);
}

@end

static int yw__mac_run_request(NSMutableURLRequest *req, YWHttpDelegate *delegate,
                               uint32 u32TimeoutMs, BOOL isDownload)
{
  NSURLSessionConfiguration *cfg = [NSURLSessionConfiguration ephemeralSessionConfiguration];
  NSTimeInterval sec =
      (NSTimeInterval)((0u == u32TimeoutMs) ? YW_PLAT_HTTP_TIMEOUT_DEFAULT_MS : u32TimeoutMs) /
      1000.0;
  cfg.timeoutIntervalForRequest = sec;
  cfg.timeoutIntervalForResource = isDownload ? YW__MAC_DL_RESOURCE_SEC : (sec * 2.0);
  cfg.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;

  NSURLSession *session = [NSURLSession sessionWithConfiguration:cfg
                                                        delegate:delegate
                                                   delegateQueue:nil];
  NSURLSessionDataTask *task = [session dataTaskWithRequest:req];
  [task resume];
  dispatch_semaphore_wait(delegate.doneSem, DISPATCH_TIME_FOREVER);
  [session finishTasksAndInvalidate];
  return delegate.errCode;
}

int yw_plat_http_download(dm_in const yw_http_dl_opt_st *pstOpt)
{
  int iRc = DM_SUCCESS;
  int iFd = -1;

  iRc = yw_plat_http_prep_download(pstOpt);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }

  iFd = open(pstOpt->pcDestPartPath, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (iFd < 0)
  {
    return (ELOOP == errno) ? DM_PERM : DM_IO;
  }

  @autoreleasepool
  {
    NSString *nsUrl = [NSString stringWithUTF8String:pstOpt->pcUrl];
    NSURL *url = (nil != nsUrl) ? [NSURL URLWithString:nsUrl] : nil;
    if (nil == url)
    {
      iRc = DM_INVALID;
    }
    else
    {
      NSMutableURLRequest *req = [NSMutableURLRequest requestWithURL:url];
      req.HTTPMethod = @"GET";

      YWHttpDelegate *del = [[YWHttpDelegate alloc] init];
      del.allowHosts = pstOpt->ppcAllowHost;
      del.allowHostCnt = pstOpt->u32AllowHostCnt;
      del.blockRedirect = NO;
      del.progCb = pstOpt->pfProg;
      del.progUser = pstOpt->pvUser;
      del.partFd = iFd;
      del.doneSem = dispatch_semaphore_create(0);

      iRc = yw__mac_run_request(req, del, pstOpt->u32TimeoutMs, YES);
      if ((DM_SUCCESS == iRc) && ((del.httpStatus < 200) || (del.httpStatus >= 300)))
      {
        iRc = DM_IO;
      }
    }
  }

  if (DM_SUCCESS == iRc)
  {
    (void)fsync(iFd);
  }
  (void)close(iFd);
  if (DM_SUCCESS != iRc)
  {
    (void)unlink(pstOpt->pcDestPartPath);
  }
  return iRc;
}

int yw_plat_http_get_ex(dm_in const yw_http_get_opt_st *pstOpt, dm_out uint8 *pu8RespOut,
                        dm_in size_t uRespCap, dm_out yw_http_resp_meta_st *pstMetaOut)
{
  int iRc = DM_SUCCESS;

  iRc = yw_plat_http_prep_get(pstOpt, pu8RespOut, uRespCap, pstMetaOut);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }

  @autoreleasepool
  {
    NSString *nsUrl = [NSString stringWithUTF8String:pstOpt->pcUrl];
    NSURL *url = (nil != nsUrl) ? [NSURL URLWithString:nsUrl] : nil;
    if (nil == url)
    {
      return DM_INVALID;
    }
    NSMutableURLRequest *req = [NSMutableURLRequest requestWithURL:url];
    req.HTTPMethod = @"GET";
    [req setValue:@"Yiwei_C/" YW_VERSION_STR forHTTPHeaderField:@"User-Agent"];
    if ((NULL != pstOpt->pcIfNoneMatch) && ('\0' != pstOpt->pcIfNoneMatch[0]))
    {
      NSString *etag = [NSString stringWithUTF8String:pstOpt->pcIfNoneMatch];
      if (nil != etag)
      {
        [req setValue:etag forHTTPHeaderField:@"If-None-Match"];
      }
    }

    YWHttpDelegate *del = [[YWHttpDelegate alloc] init];
    del.allowHosts = pstOpt->ppcAllowHost;
    del.allowHostCnt = pstOpt->u32AllowHostCnt;
    del.blockRedirect = NO;
    del.partFd = -1;
    del.respBuf = [NSMutableData data];
    del.respCap = uRespCap;
    del.doneSem = dispatch_semaphore_create(0);

    iRc = yw__mac_run_request(req, del, pstOpt->u32TimeoutMs, NO);
    if (NULL != pstMetaOut)
    {
      pstMetaOut->i32HttpStatus = del.httpStatus;
      if (nil != del.respEtag)
      {
        const char *pcEt = del.respEtag.UTF8String;
        if (NULL != pcEt)
        {
          size_t uEtLen = strlen(pcEt);
          if (uEtLen >= sizeof(pstMetaOut->acEtag))
          {
            uEtLen = sizeof(pstMetaOut->acEtag) - 1u;
          }
          memcpy(pstMetaOut->acEtag, pcEt, uEtLen);
          pstMetaOut->acEtag[uEtLen] = '\0';
        }
      }
    }
    if ((DM_SUCCESS == iRc) && (del.respBuf.length > 0u))
    {
      size_t uBodyLen = (size_t)del.respBuf.length;
      memcpy(pu8RespOut, del.respBuf.bytes, uBodyLen);
      pu8RespOut[uBodyLen] = 0u;
      if (NULL != pstMetaOut)
      {
        pstMetaOut->uBodyLen = uBodyLen;
      }
    }
  }
  return iRc;
}

int yw_plat_http_post_multipart(dm_in const yw_http_mp_opt_st *pstOpt, dm_out char *pcRespOut,
                                dm_in size_t uRespCap, dm_out int32 *pi32HttpStatus)
{
  uint32 u32ReqTo = 0u;
  int iRc = DM_SUCCESS;

  iRc = yw_plat_http_prep_post_multipart(pstOpt, pcRespOut, uRespCap, pi32HttpStatus, NULL,
                                         &u32ReqTo);
  if (DM_SUCCESS != iRc)
  {
    return iRc;
  }

  @autoreleasepool
  {
    NSString *nsUrl = [NSString stringWithUTF8String:pstOpt->pcUrl];
    NSString *nsCt = [NSString stringWithUTF8String:pstOpt->pcContentType];
    NSURL *url = (nil != nsUrl) ? [NSURL URLWithString:nsUrl] : nil;
    if ((nil == url) || (nil == nsCt))
    {
      return DM_INVALID;
    }
    NSMutableURLRequest *req = [NSMutableURLRequest requestWithURL:url];
    req.HTTPMethod = @"POST";
    [req setValue:nsCt forHTTPHeaderField:@"Content-Type"];
    if ((NULL != pstOpt->pcBearerAuth) && ('\0' != pstOpt->pcBearerAuth[0]))
    {
      NSString *tok = [NSString stringWithUTF8String:pstOpt->pcBearerAuth];
      if (nil != tok)
      {
        [req setValue:[NSString stringWithFormat:@"Bearer %@", tok]
            forHTTPHeaderField:@"Authorization"];
      }
    }
    if (pstOpt->uBodyLen > 0u)
    {
      req.HTTPBody = [NSData dataWithBytes:pstOpt->pvBody length:pstOpt->uBodyLen];
    }

    YWHttpDelegate *del = [[YWHttpDelegate alloc] init];
    del.blockRedirect = YES;
    del.partFd = -1;
    del.respBuf = [NSMutableData data];
    del.respCap = uRespCap;
    del.doneSem = dispatch_semaphore_create(0);

    iRc = yw__mac_run_request(req, del, u32ReqTo, NO);
    if (NULL != pi32HttpStatus)
    {
      *pi32HttpStatus = del.httpStatus;
    }
    if ((DM_SUCCESS == iRc) && (del.respBuf.length > 0u))
    {
      memcpy(pcRespOut, del.respBuf.bytes, (size_t)del.respBuf.length);
      pcRespOut[del.respBuf.length] = '\0';
    }
  }
  return iRc;
}
