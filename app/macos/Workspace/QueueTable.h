// SPDX-License-Identifier: GPL-3.0-or-later
#import <AppKit/AppKit.h>

namespace cine { struct Image; }

@interface QueueDropContainer : NSView
@property(nonatomic, readonly, getter=isDropHighlighted) BOOL dropHighlighted;
@property(nonatomic, copy) BOOL (^canDrop)(void);
@property(nonatomic, copy) BOOL (^dropURLs)(NSArray<NSURL *> *urls, id source);
- (void)clearDropHighlight;
@end

@interface QueueTable : NSTableView
@property(nonatomic, copy) BOOL (^showContextForRow)(NSInteger row);
@property(nonatomic, copy) BOOL (^handleQueueKey)(NSEvent *event);
@end

@interface QueueSourceCell : NSTableCellView
- (void)showName:(NSString *)name details:(NSString *)details output:(NSString *)output
    poster:(NSImage *)poster;
@end

@interface QueueStatusCell : NSTableCellView
- (void)showState:(NSString *)state timing:(NSString *)timing fraction:(double)fraction
    showProgress:(BOOL)showProgress showTiming:(BOOL)showTiming;
@end

NSImage *CineQueuePoster(const cine::Image &image);

NSSplitView *CineQueueSplit(NSView *queue, NSView *inspector);
