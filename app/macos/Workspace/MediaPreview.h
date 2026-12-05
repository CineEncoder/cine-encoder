// SPDX-License-Identifier: GPL-3.0-or-later
#import <AppKit/AppKit.h>

namespace cine { struct QueueEntry; }

// All calls and callbacks belong to the AppKit main thread. The preview copies
// source identity/metadata and never keeps a pointer to a queue entry.
@interface MediaPreview : NSObject
@property(nonatomic, readonly) NSView *view;
@property(nonatomic, getter=isPlaybackEnabled) BOOL playbackEnabled;
@property(nonatomic, copy) void (^positionHandler)(unsigned sourceID, double seconds);
@property(nonatomic, copy) void (^returnFocusToQueue)(void);
@property(nonatomic, copy) void (^reportFailure)(NSString *heading, NSString *detail);
@property(nonatomic, copy) void (^showFailureLog)(NSString *heading);

- (void)updateEntry:(const cine::QueueEntry *)entry;
- (void)seekWhenVisibleForSource:(unsigned)identifier seconds:(double)seconds;
- (void)setActive:(BOOL)active;
- (void)invalidate;
@end
