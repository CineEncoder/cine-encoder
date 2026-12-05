// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#import <AppKit/AppKit.h>

namespace cine { struct EncodingSettings; struct QueueEntry; }

@interface BasicExportSettings : NSObject
@property(nonatomic, readonly) NSView *view;
@property(nonatomic, copy) void (^changeValuesHandler)(NSDictionary<NSString *, NSString *> *values);
@property(nonatomic, copy) void (^chooseContainerHandler)(void);
- (void)showCategoryAtIndex:(NSInteger)index;
- (BOOL)focusField:(NSString *)key;
- (BOOL)commitEdits;
- (void)updateSettings:(const cine::EncodingSettings &)settings
    entry:(const cine::QueueEntry *)entry editable:(BOOL)editable;
@end
