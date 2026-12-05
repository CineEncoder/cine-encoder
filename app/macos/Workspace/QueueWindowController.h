// SPDX-License-Identifier: GPL-3.0-or-later
#import <AppKit/AppKit.h>

@interface QueueWindowController : NSObject
- (instancetype)initWithPresetLibraryURL:(NSURL *)libraryURL;
- (void)showWindow;
- (NSWindow *)workspaceWindow;
- (BOOL)openMediaURLs:(NSArray<NSURL *> *)urls;
- (NSApplicationTerminateReply)terminationReply;
- (void)shutdown;
@end
