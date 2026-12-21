#include "header.h"
#import <AppKit/AppKit.h>
#import <QuickLookThumbnailing/QuickLookThumbnailing.h>
#import <QuickLookUI/QuickLookUI.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

static NSData *readPreview(NSURL *url) {
  NSFileHandle *file = [NSFileHandle fileHandleForReadingFromURL:url error:nil];
  NSData *header = [file readDataUpToLength:8 error:nil];
  if (header.length != 8)
    return nil;
  unsigned n = Preview::length(header.bytes);
  if (!n)
    return nil;
  NSData *png = [file readDataUpToLength:n error:nil];
  return png.length == n && Preview::valid(png.bytes) ? png : nil;
}
static NSError *invalidFile() {
  return [NSError errorWithDomain:NSCocoaErrorDomain
                             code:NSFileReadCorruptFileError
                         userInfo:nil];
}
#ifdef THUMBNAIL
@interface StudioThumbnail : QLThumbnailProvider
@end
@implementation StudioThumbnail
- (void)provideThumbnailForFileRequest:(QLFileThumbnailRequest *)request
                     completionHandler:
                         (void (^)(QLThumbnailReply *, NSError *))done {
  NSData *png = readPreview(request.fileURL);
  NSImage *image = png ? [[NSImage alloc] initWithData:png] : nil;
  if (!image) {
    done(nil, invalidFile());
    return;
  }
  CGSize size = image.size;
  CGFloat ratio = MIN(request.maximumSize.width / size.width,
                      request.maximumSize.height / size.height);
  CGSize dest = CGSizeMake(size.width * ratio, size.height * ratio);
  done([QLThumbnailReply replyWithContextSize:dest
                   currentContextDrawingBlock:^BOOL {
                     [image
                         drawInRect:NSMakeRect(0, 0, dest.width, dest.height)];
                     return YES;
                   }],
       nil);
}
@end
#else
@interface StudioPreview : QLPreviewProvider <QLPreviewingController>
@end
@implementation StudioPreview
- (void)providePreviewForFileRequest:(QLFilePreviewRequest *)request
                   completionHandler:
                       (void (^)(QLPreviewReply *, NSError *))done {
  NSData *png = readPreview(request.fileURL);
  if (!png) {
    done(nil, invalidFile());
    return;
  }
  auto p = static_cast<const unsigned char *>(png.bytes);
  CGSize size = CGSizeMake(Preview::number(p + 16), Preview::number(p + 20));
  done([[QLPreviewReply alloc]
           initWithDataOfContentType:UTTypePNG
                         contentSize:size
                   dataCreationBlock:^NSData *(QLPreviewReply *, NSError **) {
                     return png;
                   }],
       nil);
}
@end
#endif
