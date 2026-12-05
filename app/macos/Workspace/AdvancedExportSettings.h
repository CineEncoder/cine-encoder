// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#import <AppKit/AppKit.h>

namespace cine
{
struct EncodingSettings;
}

// Main-thread editor for queue-wide settings. Uses EncodingSettings serialization keys.
@interface AdvancedExportSettings : NSObject
@property(nonatomic, readonly) NSView *view;
@property(nonatomic) BOOL showsCategoryChooser;
@property(nonatomic, readonly) NSInteger categoryIndex;
@property(nonatomic, copy) void (^changeHandler)(NSString *key, NSString *value);
@property(nonatomic, copy) void (^changeValuesHandler)(NSDictionary<NSString *, NSString *> *values);
@property(nonatomic, copy) void (^requestCategoryHandler)(NSInteger categoryIndex);
- (void)updateSettings:(const cine::EncodingSettings &)settings editable:(BOOL)editable;
- (void)showCategoryAtIndex:(NSInteger)index;
- (BOOL)focusCrop;
- (void)setQueuedCropWarning:(NSString *)message;
- (BOOL)commitEdits;
// Clear uncommitted drafts before replacing the settings with a preset.
- (void)discardEdits;
@end
