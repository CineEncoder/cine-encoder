// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#import <AppKit/AppKit.h>

namespace cine { struct EncodingSettings; struct QueueEntry; }

@interface ExportForm : NSObject
@property(nonatomic, readonly) NSView *view;
@property(nonatomic, copy) void (^changeHandler)(NSDictionary<NSString *, NSString *> *values);
@property(nonatomic, copy) void (^revealHandler)(void);
- (void)updateSettings:(const cine::EncodingSettings &)settings
    entry:(const cine::QueueEntry *)entry editable:(BOOL)editable;
- (BOOL)commitEdits;
- (void)discardEdits;
- (void)focusCategory;
- (void)focusSectionNamed:(NSString *)title;
- (void)focusCrop;
- (void)setQueuedCropWarning:(NSString *)message;
- (void)focusRateControl;
- (void)selectAudioSection;
- (void)focusAudioField:(NSString *)key;
@end
