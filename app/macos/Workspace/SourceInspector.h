// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#import <AppKit/AppKit.h>

namespace cine
{
struct QueueEntry;
struct EncodingSettings;
}

typedef NS_ENUM(NSInteger, SourceTrackField)
{
    SourceTrackFieldEnabled,
    SourceTrackFieldLanguage,
    SourceTrackFieldTitle,
    SourceTrackFieldDefault
};

// Main-thread UI. The entry is borrowed only for the duration of updateEntry.
// Edits are routed back by stable queue ID; the owner rechecks availability.
@interface SourceInspector : NSObject
@property(nonatomic, readonly) NSView *view;
@property(nonatomic, copy) void (^seekRangePlayhead)(unsigned sourceID, double seconds);
@property(nonatomic, copy) void (^markRangePlayhead)(unsigned sourceID, BOOL markOut, double seconds);
@property(nonatomic, copy) void (^revealRangeHandler)(void);
- (void)updatePlayheadForSource:(unsigned)identifier seconds:(double)seconds;
@property(nonatomic, copy) void (^showTrackExportSettings)(NSString *field);
@property(nonatomic, copy) void (^openSourceFolderHandler)(void);
@property(nonatomic, copy) void (^copySourcePathHandler)(void);
@property(nonatomic, copy) void (^editTrackHandler)(unsigned sourceID, NSUInteger trackIndex,
    SourceTrackField field, NSString *value);
@property(nonatomic, copy) void (^editRangeHandler)(unsigned sourceID, BOOL enabled, double start, double end);
@property(nonatomic, copy) void (^addExternalHandler)(unsigned sourceID, NSArray<NSURL *> *urls);
- (void)updateEntry:(const cine::QueueEntry *)entry settings:(const cine::EncodingSettings &)settings
    editable:(BOOL)editable;
- (void)installPreviewView:(NSView *)view selectionChanged:(void (^)(void))selectionChanged;
- (void)installLogView:(NSView *)view;
- (void)showLog;
- (void)showPreview;
- (void)showTracks;
- (void)focusTrackEditorAtRow:(NSInteger)row;
- (void)showRange;
- (void)focusRangeToggle;
- (void)focusRangeEnd;
- (BOOL)commitEdits;
@end
