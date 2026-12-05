// SPDX-License-Identifier: GPL-3.0-or-later
#import <AppKit/AppKit.h>

@interface EncodingLogWindow : NSObject
@property(nonatomic, readonly) NSView *contentView;
- (void)appendMessages:(NSString *)messages;
- (void)refreshIfVisible;
- (void)revealHeading:(NSString *)heading;
- (void)showWindow;
- (void)showHeading:(NSString *)heading;
@end
