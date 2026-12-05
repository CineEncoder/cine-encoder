// SPDX-License-Identifier: GPL-3.0-or-later
#import "../Workspace/QueueTable.h"
#import "../Workspace/WorkspaceDivider.h"
#import "../Workspace/QueueWindowController.h"
#import "../Workspace/ExportForm.h"
#include "../Workspace/ExportSettingsStore.h"
#import "../Workspace/SourceInspector.h"
#import "../Workspace/MediaImport.h"
#import "../Workspace/MediaPreview.h"
#import "../Workspace/PresetBrowser.h"
#import "../Diagnostics/EncodingLogWindow.h"
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include "core/encoding_choices.h"
#include "core/files.h"
#include "core/queue.h"
#include "localization.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <initializer_list>
#include <stdexcept>

// The drop paths read only these three NSDraggingInfo properties.
@interface WorkspaceSmokeDrag : NSObject
@property(nonatomic, strong) NSPasteboard *draggingPasteboard;
@property(nonatomic) NSDragOperation draggingSourceOperationMask;
@property(nonatomic, strong) id draggingSource;
@end
@implementation WorkspaceSmokeDrag
@end

@interface WorkspaceSmokeSliderTarget : NSObject
@property(nonatomic) NSUInteger updates;
- (void)changed:(NSSlider *)sender;
@end
@implementation WorkspaceSmokeSliderTarget
- (void)changed:(NSSlider *)sender { ++_updates; }
@end

@interface MediaPreview (WorkspaceSmokeFailure)
- (void)failWithDetail:(NSString *)detail;
- (void)handleNativeFailure:(NSString *)detail;
@end

@interface MediaImport (WorkspaceSmokeStartup)
- (instancetype)initWithImportHandler:(void (^)(NSArray<NSURL *> *, BOOL))handler
    moviesFolder:(NSURL *)movies homeFolder:(NSURL *)home;
- (void)applyPickedBrowserFolder:(NSURL *)folder;
@end

@interface PresetBrowser (WorkspaceSmokeStorage)
- (void)persistPreset:(const std::string &)name overwrite:(BOOL)overwrite;
@end

@interface WorkspaceSmokeController : QueueWindowController
@property(nonatomic) NSUInteger terminationReplies;
@property(nonatomic) NSUInteger cancelledTerminationReplies;
@property(nonatomic) BOOL holdQueuePoll;
@property(nonatomic) NSUInteger controlUpdates;
@property(nonatomic, copy) NSString *copiedQueuePath;
@property(nonatomic, copy) NSString *copiedQueueMessage;
- (void)pollOnce;
@end

@interface QueueWindowController (WorkspaceSmokePolling)
- (void)pollQueue:(NSTimer *)sender;
- (void)updateControls;
- (void)copyQueuePath:(const std::string &)value message:(NSString *)message;
@end
@implementation WorkspaceSmokeController
- (void)copyQueuePath:(const std::string &)value message:(NSString *)message
{
    // Record the command's payload without changing the user's pasteboard.
    self.copiedQueuePath = [NSString stringWithUTF8String:value.c_str()];
    self.copiedQueueMessage = message;
}

- (void)updateControls
{
    self.controlUpdates += 1;
    [super updateControls];
}

- (void)pollQueue:(NSTimer *)sender
{
    if (!self.holdQueuePoll)
        [super pollQueue:sender];
}
- (void)pollOnce
{
    [super pollQueue:nil];
}

- (void)replyToTermination:(NSNumber *)confirmed
{
    if (confirmed.boolValue)
        self.terminationReplies += 1;
    else
        self.cancelledTerminationReplies += 1;
}
@end

@interface QueueWindowController (WorkspaceSmokeInspection)
- (const cine::QueueEntry *)selectedEntry;
- (void)editRangeOfSource:(unsigned)identifier enabled:(BOOL)enabled start:(double)start end:(double)end;
- (void)addExternalTracks:(NSArray<NSURL *> *)urls toSource:(unsigned)identifier;
- (void)showSourceTracks:(id)sender;
@end

namespace
{
CineWorkspaceDivider *findWorkspaceDivider(NSView *view, NSString *identifier)
{
    if (view.hidden)
        return nil;
    if ([view isKindOfClass:CineWorkspaceDivider.class] &&
        [view.accessibilityIdentifier isEqualToString:identifier])
        return (CineWorkspaceDivider *)view;
    for (NSView *child in view.subviews)
        if (auto *divider = findWorkspaceDivider(child, identifier))
            return divider;
    return nil;
}

NSButton *findButton(NSView *view, NSString *title, bool byToolTip = false)
{
    if (view.hidden)
        return nil;
    if ([view isKindOfClass:NSButton.class] && [(byToolTip ? view.toolTip : ((NSButton *)view).title) isEqualToString:title])
        return (NSButton *)view;
    for (NSView *child in view.subviews)
        if (NSButton *match = findButton(child, title, byToolTip))
            return match;
    return nil;
}

QueueTable *findQueue(NSView *view)
{
    if (view.hidden)
        return nil;
    if ([view isKindOfClass:QueueTable.class])
        return (QueueTable *)view;
    for (NSView *child in view.subviews)
        if (QueueTable *match = findQueue(child))
            return match;
    return nil;
}

NSProgressIndicator *findProgress(NSView *view, NSString *label)
{
    if ([view isKindOfClass:NSProgressIndicator.class] && [[view accessibilityLabel] isEqualToString:label])
        return (NSProgressIndicator *)view;
    for (NSView *child in view.subviews)
        if (NSProgressIndicator *match = findProgress(child, label))
            return match;
    return nil;
}

bool hasLabel(NSView *view, NSString *value, bool prefix = false)
{
    if (view.hidden)
        return false;
    if ([view isKindOfClass:NSTextField.class])
    {
        NSString *label = ((NSTextField *)view).stringValue;
        if (prefix ? [label hasPrefix:value] : [label isEqualToString:value])
            return true;
    }
    for (NSView *child in view.subviews)
        if (hasLabel(child, value, prefix))
            return true;
    return false;
}

NSSegmentedControl *findWorkspaceNavigation(NSView *view)
{
    if (view.hidden)
        return nil;
    if ([view isKindOfClass:NSSegmentedControl.class])
    {
        NSSegmentedControl *control = (NSSegmentedControl *)view;
        if (control.segmentCount == 3 && [[control labelForSegment:1] isEqualToString:@"Queue"])
            return control;
    }
    for (NSView *child in view.subviews)
        if (NSSegmentedControl *match = findWorkspaceNavigation(child))
            return match;
    return nil;
}

NSStepper *findStepper(NSView *view, NSString *label)
{
    if ([view isKindOfClass:NSStepper.class] && [view.accessibilityLabel isEqualToString:label])
        return (NSStepper *)view;
    for (NSView *child in view.subviews)
        if (NSStepper *match = findStepper(child, label))
            return match;
    return nil;
}

void require(bool condition, const char *message)
{
    if (!condition)
        throw std::runtime_error(message);
}

void captureWorkspace(NSWindow *window, NSString *name)
{
    NSString *directory = NSProcessInfo.processInfo.environment[@"CINE_APPKIT_SCREENSHOTS"];
    if (!directory.length)
        return;
    NSView *content = window.contentView;
    [content layoutSubtreeIfNeeded];
    NSBitmapImageRep *bitmap = [content bitmapImageRepForCachingDisplayInRect:content.bounds];
    require(bitmap != nil, "Could not allocate a workspace screenshot");
    [content cacheDisplayInRect:content.bounds toBitmapImageRep:bitmap];
    NSData *png = [bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    NSString *file = [directory stringByAppendingPathComponent:[name stringByAppendingPathExtension:@"png"]];
    require([png writeToFile:file atomically:YES], "Could not write a workspace screenshot");
}

void pump()
{
    [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
}

NSEvent *keyDownEvent(unichar key, NSEventModifierFlags flags = 0)
{
    NSString *characters = [NSString stringWithCharacters:&key length:1];
    return [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:flags
        timestamp:0 windowNumber:0 context:nil characters:characters
        charactersIgnoringModifiers:characters isARepeat:NO keyCode:0];
}

NSPopUpButton *findExportCategory(NSView *view, NSString *itemTitle = @"Rate control")
{
    if ([view isKindOfClass:NSPopUpButton.class] &&
        [((NSPopUpButton *)view) indexOfItemWithTitle:itemTitle] >= 0)
        return (NSPopUpButton *)view;
    for (NSView *child in view.subviews)
        if (NSPopUpButton *match = findExportCategory(child, itemTitle))
            return match;
    return nil;
}

NSTextField *findField(NSView *view, NSString *label);
NSTextView *findTextView(NSView *view);

void verifyExportSection(NSUserDefaults *defaults, NSString *key)
{
    [defaults setObject:@"Unknown section" forKey:key];
    ExportForm *form = [[ExportForm alloc] init];
    NSButton *metadataTile = findButton(form.view, @"Metadata");
    NSButton *videoTile = findButton(form.view, @"Video");
    require(videoTile.state == NSControlStateValueOn && metadataTile.state == NSControlStateValueOff,
        "Unknown export section did not fall back to Video");
    NSWindow *gridWindow = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 360, 480)
        styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:NO];
    gridWindow.releasedWhenClosed = NO;
    gridWindow.contentView = form.view;
    [form focusCategory];
    NSButton *rateTile = findButton(form.view, @"Rate control");
    NSButton *trimTile = findButton(form.view, @"Crop & trim");
    [videoTile keyDown:keyDownEvent(NSRightArrowFunctionKey)];
    require(rateTile.state == NSControlStateValueOn && gridWindow.firstResponder == rateTile,
        "Right Arrow did not select and focus the next export category");
    [rateTile keyDown:keyDownEvent(NSRightArrowFunctionKey)];
    require(rateTile.state == NSControlStateValueOn && gridWindow.firstResponder == rateTile,
        "Right Arrow wrapped past the edge of the category grid");
    [rateTile keyDown:keyDownEvent(NSDownArrowFunctionKey)];
    require(trimTile.state == NSControlStateValueOn && gridWindow.firstResponder == trimTile,
        "Down Arrow did not select the next row in the same column");
    require([metadataTile sendAction:metadataTile.action to:metadataTile.target] &&
        metadataTile.state == NSControlStateValueOn && videoTile.state == NSControlStateValueOff,
        "Selecting an export category did not update the grid");
    [gridWindow close];
    ExportForm *reopened = [[ExportForm alloc] init];
    require(findButton(reopened.view, @"Metadata").state == NSControlStateValueOn,
        "Export form did not restore the section chosen from the grid");
    __block BOOL revealed = NO;
    reopened.revealHandler = ^{ revealed = YES; };
    [reopened selectAudioSection];
    require(!revealed && findButton(reopened.view, @"Audio & subtitles").state == NSControlStateValueOn,
        "Audio-only preset should select audio without stealing focus");
    [reopened focusCrop];
    [reopened setQueuedCropWarning:@"Crop removes the frame for clip.mov."];
    require(hasLabel(reopened.view, @"Crop removes the frame for clip.mov."), "Crop warning is not visible");
    [reopened setQueuedCropWarning:@""];
    require(!hasLabel(reopened.view, @"Crop removes the frame for clip.mov."), "Old crop warning is still visible");
    cine::EncodingSettings cropSettings;
    [reopened updateSettings:cropSettings entry:nullptr editable:YES];
    require(!findButton(reopened.view, @"Reset crop"), "Reset crop should be hidden for zero crop");
    cropSettings.cropLeft = 6;
    cropSettings.cropBottom = 8;
    [reopened updateSettings:cropSettings entry:nullptr editable:YES];
    NSButton *resetCrop = findButton(reopened.view, @"Reset crop");
    __block NSDictionary<NSString *, NSString *> *resetValues = nil;
    reopened.changeHandler = ^(NSDictionary<NSString *, NSString *> *values) { resetValues = values; };
    require(resetCrop.enabled, "Reset Crop is unavailable for nonzero crop");
    [resetCrop performClick:nil];
    require([resetValues isEqualToDictionary:@{@"cropLeft": @"0", @"cropTop": @"0",
        @"cropRight": @"0", @"cropBottom": @"0"}], "Reset Crop did not reset all four edges together");
    [reopened focusSectionNamed:@"Size & filters"];
    NSPopUpButton *resolution = findExportCategory(reopened.view, @"Full HD 1920 × 1080");
    require(resolution.enabled, "Resolution preset picker is unavailable");
    __block NSUInteger resizeUpdates = 0;
    reopened.changeHandler = ^(NSDictionary<NSString *, NSString *> *values) {
        ++resizeUpdates;
        resetValues = values;
    };
    [resolution selectItemWithTitle:@"Full HD 1920 × 1080"];
    require([resolution sendAction:resolution.action to:resolution.target] &&
        resizeUpdates == 1 && resolution.indexOfSelectedItem == 0 &&
        [resetValues isEqualToDictionary:@{@"width": @"1920", @"height": @"1080"}],
        "Resolution preset did not publish both dimensions as one command");
    [resolution selectItemWithTitle:@"Reset dimensions (Auto)"];
    require([resolution sendAction:resolution.action to:resolution.target] &&
        resizeUpdates == 2 && resolution.indexOfSelectedItem == 0 &&
        [resetValues isEqualToDictionary:@{@"width": @"0", @"height": @"0"}],
        "Auto resolution did not reset both dimensions");
    cropSettings.width = 1920;
    [reopened updateSettings:cropSettings entry:nullptr editable:YES];
    require(hasLabel(reopened.view, @"Width: 1920 px. Height follows the aspect ratio after cropping."),
        "Width-only resize did not explain proportional height");
    cropSettings.height = 1080;
    [reopened updateSettings:cropSettings entry:nullptr editable:YES];
    require(hasLabel(reopened.view, @"Resize to 1920 × 1080 px."), "Fixed-size resize summary is missing");
    cropSettings.width = 0;
    [reopened updateSettings:cropSettings entry:nullptr editable:YES];
    require(hasLabel(reopened.view, @"Height: 1080 px. Width follows the aspect ratio after cropping."),
        "Height-only resize did not explain proportional width");
    cropSettings.height = 0;
    [reopened updateSettings:cropSettings entry:nullptr editable:YES];
    require(hasLabel(reopened.view, @"No resizing.", true), "Auto resize summary is missing");
    NSPopUpButton *conversion = findExportCategory(reopened.view, @"Interpolated");
    require(conversion && !conversion.enabled, "Source FPS should disable frame-rate conversion");
    cropSettings.fps = 25;
    cropSettings.frameRateMode = "mci";
    [reopened updateSettings:cropSettings entry:nullptr editable:YES];
    require(conversion.enabled && [conversion.selectedItem.representedObject isEqual:@"mci"],
        "Explicit output FPS did not restore the selected frame-rate conversion");
    cropSettings.fps = 0;
    [reopened updateSettings:cropSettings entry:nullptr editable:YES];
    require(!conversion.enabled && [conversion.selectedItem.representedObject isEqual:@"mci"],
        "Zero output FPS did not lock conversion or discarded the saved mode");
    [reopened focusRateControl];
    ExportForm *afterReview = [[ExportForm alloc] init];
    require(findButton(afterReview.view, @"Rate control").state == NSControlStateValueOn,
        "Export form did not restore the section opened by the review action");
    [reopened focusAudioField:@"audioFilter"];
    NSTextField *filter = findField(reopened.view, @"Audio filters");
    require(filter.enabled, "Audio filters field is unavailable");
    NSString *savedFilter = filter.stringValue;
    resetValues = nil;
    filter.stringValue = @"uncommitted";
    [filter.delegate controlTextDidEndEditing:
        [NSNotification notificationWithName:NSControlTextDidEndEditingNotification object:filter
            userInfo:@{@"NSTextMovement": @(NSCancelTextMovement)}]];
    require(!resetValues && [filter.stringValue isEqualToString:savedFilter],
        "Cancelling the audio filter edit published an uncommitted value");
    cropSettings.audio = "copy";
    cropSettings.audioFilter = "loudnorm";
    cropSettings.sampleRate = 48000;
    cropSettings.channels = 2;
    [reopened updateSettings:cropSettings entry:nullptr editable:YES];
    NSButton *resetAudio = findButton(reopened.view, @"Reset audio processing");
    __block NSUInteger audioUpdates = 0;
    reopened.changeHandler = ^(NSDictionary<NSString *, NSString *> *values) {
        ++audioUpdates;
        resetValues = values;
    };
    require(resetAudio.enabled, "Reset Audio Processing is unavailable for conflicting Audio Copy settings");
    [resetAudio performClick:nil];
    require(audioUpdates == 1 && [resetValues isEqualToDictionary:
        @{@"audioFilter": @"", @"sampleRate": @"0", @"channels": @"0"}],
        "Audio processing reset did not publish its three values together");
    cine::QueueEntry incompatible;
    incompatible.path = "/tmp/clip-" + std::string(1, char(0xff)) + ".wav";
    incompatible.ready = true;
    decltype(incompatible.tracks)::value_type pcm;
    pcm.enabled = true;
    pcm.track.type = cine::Job::MediaType::Audio;
    pcm.track.codec = "pcm_s16le";
    incompatible.tracks.push_back(pcm);
    cropSettings.container = "flac";
    [reopened updateSettings:cropSettings entry:&incompatible editable:YES];
    require(hasLabel(reopened.view, @"For clip-�.wav\nThe .flac container cannot copy", true),
        "A malformed source name suppressed the incompatible audio warning");
    NSButton *containerLink = findButton(reopened.view, @"Choose container");
    require(containerLink.enabled && [containerLink.accessibilityLabel isEqualToString:@"Choose container for audio"] &&
        [containerLink.toolTip containsString:@"The .flac container cannot copy"],
        "The audio container action did not identify its associated warning");
    [reopened updateSettings:cropSettings entry:nullptr editable:YES];
    require(!findButton(reopened.view, @"Choose container") && !containerLink.toolTip,
        "The container action kept a warning after the source was deselected");
    [reopened focusSectionNamed:@"Video"];
    require(hasLabel(reopened.view, @"This container exports audio only."),
        "Video section did not explain the audio-only container");
    cropSettings.container = "mkv";
    for (std::size_t i = 0; i < cine::codecs().size(); ++i)
        if (cine::isVideoCodecPreset(static_cast<int>(i)) &&
            cine::codecs()[i].video.mode == cine::Job::StreamMode::Copy)
        {
            cropSettings.codec = static_cast<int>(i);
            [reopened updateSettings:cropSettings entry:nullptr editable:YES];
            require(hasLabel(reopened.view, @"Video stream copy preserves source quality and bitrate.", true),
                "Video stream copy did not explain why encoding controls are unavailable");
            [reopened focusSectionNamed:@"Color"];
            NSButton *convertPrimaries = findButton(reopened.view, @"Convert Primaries (otherwise only set tag)");
            require(convertPrimaries && !convertPrimaries.enabled,
                "Stream copy did not disable primary color conversion");
            [reopened focusSectionNamed:@"HDR mastering"];
            NSPopUpButton *mastering = findExportCategory(reopened.view, @"Display P3 (D65)");
            require(mastering.enabled, "Stream copy incorrectly disabled HDR mastering metadata");
            [mastering selectItemWithTitle:@"Display P3 (D65)"];
            require([mastering sendAction:mastering.action to:mastering.target] &&
                [resetValues isEqualToDictionary:@{@"masteringPreset": @"display-p3"}],
                "HDR mastering preset did not publish its identifier");
            cropSettings.masteringPreset = "display-p3";
            cropSettings.minLuminance = 2;
            cropSettings.maxLuminance = 1;
            [reopened updateSettings:cropSettings entry:nullptr editable:YES];
            require(hasLabel(reopened.view, @"Minimum mastering luminance exceeds maximum luminance") &&
                ![reopened commitEdits], "Inverted HDR luminance bounds were accepted");
            cropSettings.maxLuminance = 1000;
            [reopened updateSettings:cropSettings entry:nullptr editable:YES];
            require(!hasLabel(reopened.view, @"Minimum mastering luminance exceeds maximum luminance") &&
                [reopened commitEdits], "Correcting HDR luminance did not clear the warning");
            cropSettings.maxLuminance = 1;
            cropSettings.masteringPreset.clear();
            [reopened updateSettings:cropSettings entry:nullptr editable:YES];
            require(!hasLabel(reopened.view, @"Minimum mastering luminance exceeds maximum luminance") &&
                [reopened commitEdits], "Unused preset luminance blocked source HDR metadata");
            cropSettings.masteringPreset = "display-p3";
            [reopened updateSettings:cropSettings entry:nullptr editable:YES];
            require(![reopened commitEdits], "Restoring the preset did not revalidate its luminance");
            cropSettings.minLuminance = 0.00504;
            cropSettings.maxLuminance = 1000;
            [reopened updateSettings:cropSettings entry:nullptr editable:YES];
            NSTextField *minimum = findField(reopened.view, @"Minimum Luminance (cd/m²)");
            require(minimum.enabled && [minimum.stringValue isEqualToString:@"0.0050"],
                "HDR minimum did not render at the GTK precision");
            resetValues = nil;
            [minimum.delegate controlTextDidEndEditing:
                [NSNotification notificationWithName:NSControlTextDidEndEditingNotification object:minimum]];
            require(!resetValues, "Leaving an unchanged HDR field rounded its stored precision");
            minimum.stringValue = @"0.00604";
            [minimum.delegate controlTextDidEndEditing:
                [NSNotification notificationWithName:NSControlTextDidEndEditingNotification object:minimum]];
            require([resetValues[@"minLuminance"] doubleValue] == 0.00604,
                "An explicit HDR minimum edit lost precision");
            break;
        }
    cine::EncodingSettings optionSettings;
    [reopened updateSettings:optionSettings entry:nullptr editable:YES];
    [reopened focusSectionNamed:@"Advanced"];
    NSWindow *optionWindow = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 450, 450)
        styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:NO];
    optionWindow.releasedWhenClosed = NO;
    optionWindow.contentView = reopened.view;
    NSTextView *options = findTextView(reopened.view);
    require(options.editable, "Encoder options editor is unavailable");
    NSString *draft = @"label=é😀\nmissing-separator\nkey=value";
    options.string = draft;
    [options.delegate textDidChange:
        [NSNotification notificationWithName:NSTextDidChangeNotification object:options]];
    [reopened focusSectionNamed:@"Video"];
    require(![reopened commitEdits] && optionWindow.firstResponder == options &&
        NSEqualRanges(options.selectedRange, [draft rangeOfString:@"missing-separator"]),
        "Export validation did not reopen Advanced and select the invalid line after Unicode");
    NSString *corrected = @"label=é😀\nrestored=value\nkey=value";
    __block NSUInteger optionUpdates = 0;
    reopened.changeHandler = ^(NSDictionary<NSString *, NSString *> *values) {
        ++optionUpdates;
        resetValues = values;
    };
    options.string = corrected;
    [options.delegate textDidChange:
        [NSNotification notificationWithName:NSTextDidChangeNotification object:options]];
    require([reopened commitEdits] && optionUpdates == 1 &&
        [resetValues isEqualToDictionary:@{@"videoOptions": corrected}] &&
        !hasLabel(reopened.view, @"Use name=value for each advanced encoder option"),
        "Corrected encoder options did not clear the warning and publish the exact text");
    const unichar zero = 0;
    NSString *invalidLine = [NSString stringWithFormat:@"key=value%@suffix",
        [NSString stringWithCharacters:&zero length:1]];
    options.string = [@"label=é😀\n" stringByAppendingString:invalidLine];
    [options.delegate textDidChange:
        [NSNotification notificationWithName:NSTextDidChangeNotification object:options]];
    require(![reopened commitEdits] && optionUpdates == 1 &&
        NSEqualRanges(options.selectedRange, [options.string rangeOfString:invalidLine options:NSLiteralSearch]),
        "An encoder option with a hidden NUL was published or not selected");
    [optionWindow close];
}

NSTableView *findTable(NSView *view, NSString *label = nil)
{
    if ([view isKindOfClass:NSTableView.class] && (!label || [view.accessibilityLabel isEqualToString:label]))
        return (NSTableView *)view;
    for (NSView *child in view.subviews)
        if (NSTableView *match = findTable(child, label))
            return match;
    return nil;
}

void verifyTrackPresentation()
{
    SourceInspector *inspector = [[SourceInspector alloc] init];
    cine::EncodingSettings settings;
    cine::QueueEntry entry;
    entry.id = 1;
    entry.path = "/tmp/source.mov";
    entry.info.format = "QuickTime";
    entry.inputs = {entry.path, "/tmp/dialogue.wav"};
    entry.ready = true;
    cine::TrackSelection audio;
    audio.track.type = cine::Job::MediaType::Audio;
    audio.track.title = "Dialogue";
    audio.track.language = "eng";
    audio.input = 1;
    entry.tracks.push_back(audio);
    [inspector updateEntry:&entry settings:settings editable:YES];
    [inspector showTracks];
    require(hasLabel(inspector.view, @"source.mov") && hasLabel(inspector.view, @"QuickTime"),
        "Source name and format are not presented separately");
    NSTableView *table = findTable(inspector.view);
    require(table && table.numberOfRows == 1, "Expected one inspected track");
    __block NSUInteger keyboardToggleCount = 0;
    __block NSString *keyboardUse = nil;
    inspector.editTrackHandler = ^(unsigned source, NSUInteger index, SourceTrackField field, NSString *value) {
        if (source == 1 && index == 0 && field == SourceTrackFieldEnabled)
        {
            ++keyboardToggleCount;
            keyboardUse = value;
        }
    };
    [table selectRowIndexes:[NSIndexSet indexSetWithIndex:0] byExtendingSelection:NO];
    [table keyDown:keyDownEvent(' ')];
    require(keyboardToggleCount == 1 && [keyboardUse isEqualToString:audio.enabled ? @"0" : @"1"] &&
        table.selectedRow == 0, "Space did not toggle Use for the selected track");
    NSTableColumn *column = [table tableColumnWithIdentifier:@"Track"];
    require(column != nil && !table.allowsColumnReordering, "Source Tracks lacks its fixed column order");
    for (NSTableColumn *candidate in table.tableColumns)
        require(bool(candidate.resizingMask & NSTableColumnAutoresizingMask) == (candidate == column),
            "Only Track should expand with the table");
    id<NSTableViewDelegate> delegate = table.delegate;
    NSView *external = [delegate tableView:table viewForTableColumn:column row:0];
    require(external && hasLabel(external, @"External: dialogue.wav"), "External track lacks its second label");
    const CGFloat externalHeight = [delegate tableView:table heightOfRow:0];
    settings.audio = "none";
    [inspector updateEntry:&entry settings:settings editable:YES];
    NSView *excluded = [delegate tableView:table viewForTableColumn:column row:0];
    require(hasLabel(excluded, @"Audio 1 · Off in export", true) &&
        [excluded.toolTip containsString:@"\n/tmp/dialogue.wav\nOff in export\nLanguage: eng\nTitle: Dialogue"],
        "Excluded external track tooltip does not identify the path and export state separately");
    for (NSTableColumn *candidate in table.tableColumns)
        require([[delegate tableView:table viewForTableColumn:candidate row:0].toolTip isEqualToString:excluded.toolTip],
            "A track column does not expose the row's full track details");
    [inspector updateEntry:&entry settings:settings editable:NO];
    NSTextField *lockedLanguage = (NSTextField *)[delegate tableView:table
        viewForTableColumn:[table tableColumnWithIdentifier:@"Language"] row:0];
    require(!lockedLanguage.editable, "Track metadata stayed editable when the inspector was locked");
    __block BOOL publishedWhileLocked = NO;
    inspector.editTrackHandler = ^(unsigned, NSUInteger, SourceTrackField, NSString *) {
        publishedWhileLocked = YES;
    };
    [table keyDown:keyDownEvent(' ')];
    require(!publishedWhileLocked, "Space changed track selection while editing was locked");
    lockedLanguage.stringValue = @"draft";
    [lockedLanguage.delegate controlTextDidEndEditing:
        [NSNotification notificationWithName:NSControlTextDidEndEditingNotification object:lockedLanguage]];
    require(!publishedWhileLocked && [lockedLanguage.stringValue isEqualToString:@"eng"],
        "A late edit changed the displayed or stored language while locked");
    for (NSString *identifier in @[@"Use", @"Default"])
    {
        NSButton *toggle = (NSButton *)[delegate tableView:table
            viewForTableColumn:[table tableColumnWithIdentifier:identifier] row:0];
        require([toggle isKindOfClass:NSButton.class] && !toggle.enabled, "Track toggle was not locked");
        const auto previous = toggle.state;
        toggle.state = previous == NSControlStateValueOn ? NSControlStateValueOff : NSControlStateValueOn;
        require([NSApp sendAction:toggle.action to:toggle.target from:toggle] &&
            !publishedWhileLocked && toggle.state == previous,
            "A late toggle changed the displayed or stored track state while locked");
    }

    entry.id = 2;
    entry.tracks.front().input = 0;
    [inspector updateEntry:&entry settings:settings editable:YES];
    NSView *internal = [delegate tableView:table viewForTableColumn:column row:0];
    require(internal && !hasLabel(internal, @"External: dialogue.wav") &&
        [delegate tableView:table heightOfRow:0] < externalHeight,
        "Internal track retained the external label or row height");
    entry.tracks.front().track.title = "Camera " + std::string(1, char(0xff)) + " A";
    [inspector updateEntry:&entry settings:settings editable:YES];
    NSTextField *repairedTitle = (NSTextField *)[delegate tableView:table
        viewForTableColumn:[table tableColumnWithIdentifier:@"Track Title"] row:0];
    require([repairedTitle.stringValue isEqualToString:@"Camera � A"],
        "Malformed track metadata discarded valid surrounding text");
    [repairedTitle.delegate controlTextDidEndEditing:
        [NSNotification notificationWithName:NSControlTextDidEndEditingNotification object:repairedTitle]];
    require(!publishedWhileLocked && entry.tracks.front().track.title == "Camera " + std::string(1, char(0xff)) + " A",
        "Leaving an untouched repaired title rewrote its source metadata");
}

NSTextField *findField(NSView *view, NSString *label)
{
    if ([view isKindOfClass:NSTextField.class] && [[view accessibilityLabel] isEqualToString:label])
        return (NSTextField *)view;
    for (NSView *child in view.subviews)
        if (NSTextField *match = findField(child, label))
            return match;
    return nil;
}

NSView *findView(NSView *view, Class type, NSString *label, NSString *identifier = nil)
{
    if ([view isKindOfClass:type] && (identifier ? [view.identifier isEqualToString:identifier] :
            [view.accessibilityLabel isEqualToString:label]))
        return view;
    for (NSView *child in view.subviews)
        if (NSView *match = findView(child, type, label, identifier))
            return match;
    return nil;
}

void verifyOutputNamingDialog(QueueWindowController *workspace)
{
    NSMenu *file = [NSApp.mainMenu itemWithTitle:@"File"].submenu;
    NSMenuItem *settings = [file itemWithTitle:@"Settings…"];
    const NSInteger index = [file indexOfItem:settings];
    require(settings && index > 0 && index + 1 < file.numberOfItems &&
        [file itemAtIndex:index - 1].isSeparatorItem &&
        [[file itemAtIndex:index + 1].title isEqualToString:@"Close Window"] &&
        [settings.keyEquivalent isEqualToString:@","] &&
        [(id<NSMenuItemValidation>)workspace validateMenuItem:settings],
        "File > Settings placement, shortcut or availability differs from the desktop workflow");

    NSDictionary *savedNaming = [NSUserDefaults.standardUserDefaults dictionaryForKey:@"OutputNaming"];
    __block BOOL passed = NO;
    NSTimer *inspect = [NSTimer timerWithTimeInterval:0.05 repeats:NO block:^(NSTimer *timer) {
        NSView *content = NSApp.modalWindow.contentView;
        NSPopUpButton *mode = (NSPopUpButton *)findView(content, NSPopUpButton.class, @"Filename");
        NSTextField *name = findField(content, @"Custom filename");
        NSPopUpButton *suffixMode = (NSPopUpButton *)findView(content, NSPopUpButton.class, @"Suffix");
        NSTextField *suffix = findField(content, @"Custom suffix");
        NSTextField *preview = (NSTextField *)findView(content, NSTextField.class, nil, @"OutputNamingPreview");
        NSButton *save = findButton(content, @"Save");
        if (mode && name && suffixMode && suffix && preview && save)
        {
            [mode selectItemAtIndex:1];
            [mode sendAction:mode.action to:mode.target];
            const auto changeName = ^(NSString *value) {
                name.stringValue = value;
                [name.delegate controlTextDidChange:
                    [NSNotification notificationWithName:NSControlTextDidChangeNotification object:name]];
            };
            changeName(@"../bad");
            const BOOL rejected = name.enabled && !save.enabled && ![preview.stringValue hasPrefix:@"Example:"];
            changeName(@"compact-test");
            const auto selectSuffix = ^(NSInteger option) {
                [suffixMode selectItemAtIndex:option];
                [suffixMode sendAction:suffixMode.action to:suffixMode.target];
            };
            selectSuffix(0);
            suffix.stringValue = @"_manual";
            selectSuffix(1);
            const BOOL timestamp = !suffix.enabled && [suffix.stringValue isEqualToString:@"_hhmmss_MMddyyyy"] &&
                ![preview.stringValue containsString:@"_manual"];
            selectSuffix(0);
            passed = rejected && timestamp && suffix.enabled && [suffix.stringValue isEqualToString:@"_manual"] &&
                save.enabled && [preview.stringValue containsString:@"compact-test_manual."];
        }
        [NSApp stopModalWithCode:NSAlertSecondButtonReturn];
    }];
    [NSRunLoop.mainRunLoop addTimer:inspect forMode:NSModalPanelRunLoopMode];
    [NSApp sendAction:settings.action to:settings.target from:settings];
    [inspect invalidate];
    require(passed, "Settings did not update its example and Save state while editing the filename");
    NSDictionary *afterCancel = [NSUserDefaults.standardUserDefaults dictionaryForKey:@"OutputNaming"];
    require(afterCancel == savedNaming || [afterCancel isEqualToDictionary:savedNaming],
        "Cancelling Settings persisted the draft output naming values");
}

NSSlider *findPreviewTimeline(NSView *view)
{
    if ([view isKindOfClass:NSSlider.class] && [view.accessibilityLabel isEqualToString:@"Preview timeline"])
        return (NSSlider *)view;
    for (NSView *child in view.subviews)
        if (NSSlider *match = findPreviewTimeline(child))
            return match;
    return nil;
}

NSView *findPreviewSurface(NSView *view)
{
    if ([view.accessibilityLabel isEqualToString:@"Media preview"])
        return view;
    for (NSView *child in view.subviews)
        if (NSView *match = findPreviewSurface(child))
            return match;
    return nil;
}

bool showsHDPreviewFrame(NSImageView *view, bool opening)
{
    if (view.isHiddenOrHasHiddenAncestor || !view.image)
        return false;
    CGImageRef image = [view.image CGImageForProposedRect:nullptr context:nil hints:nil];
    if (!image)
        return false;
    NSBitmapImageRep *bitmap = [[NSBitmapImageRep alloc] initWithCGImage:image];
    NSColor *color = [[bitmap colorAtX:bitmap.pixelsWide / 2 y:bitmap.pixelsHigh / 2]
        colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    return opening ? color.redComponent > 0.8 && color.blueComponent < 0.2 :
        color.blueComponent > 0.8 && color.redComponent < 0.2;
}

void verifyFallbackPlayback()
{
    NSString *path = NSProcessInfo.processInfo.environment[@"CINE_MACOS_PREVIEW_FIXTURE"];
    if (!path.length)
        return;
    MediaPreview *preview = [[MediaPreview alloc] init];
    cine::QueueEntry entry;
    entry.id = 98;
    entry.ready = true;
    entry.path = path.fileSystemRepresentation;
    entry.info.duration = 2.0;
    entry.info.tracks.emplace_back();
    entry.info.tracks.back().type = cine::Job::MediaType::Video;
    entry.info.tracks.back().fps = 10;
    entry.info.tracks.emplace_back();
    entry.info.tracks.back().type = cine::Job::MediaType::Audio;
    __block NSString *failure = nil;
    preview.reportFailure = ^(NSString *, NSString *detail) { failure = detail; };
    [preview updateEntry:&entry];
    [preview setActive:YES];
    // Exercise the same switch as the native failure path, independently of
    // which codecs AVFoundation supports on this particular Mac.
    [preview handleNativeFailure:@"Forced native failure"];
    require(hasLabel(preview.view, @"Opening preview…"), "The opening fallback did not show its loading badge");
    [preview.view setFrameSize:NSMakeSize(440, 300)];
    [preview.view layoutSubtreeIfNeeded];
    NSView *surface = findPreviewSurface(preview.view);
    NSView *badge = nil;
    require(surface, "The loading preview had no video surface");
    for (NSView *child in surface.superview.subviews)
        if (hasLabel(child, @"Opening preview…"))
            badge = child;
    require(badge && NSContainsRect(surface.frame, badge.frame) &&
        NSWidth(badge.frame) < NSWidth(surface.frame) / 2 &&
        std::abs(NSMidX(badge.frame) - NSMidX(surface.frame)) < 1 &&
        std::abs(NSMidY(badge.frame) - NSMidY(surface.frame)) < 1,
        "The loading badge was not compact and centered inside the video surface");
    __block BOOL loadingAtDeferredSeek = NO;
    preview.positionHandler = ^(unsigned, double seconds) {
        if (std::abs(seconds - 0.1) < 0.001)
            loadingAtDeferredSeek = !badge.hidden;
    };
    [preview seekWhenVisibleForSource:entry.id seconds:0.1];
    NSString *(^currentFailure)(void) = ^{ return failure; };
    const auto wait = [currentFailure](auto condition, const char *description) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!condition() && !currentFailure() && std::chrono::steady_clock::now() < deadline)
            [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
        if (NSString *detail = currentFailure())
            throw std::runtime_error(detail.UTF8String);
        require(condition(), description);
    };
    NSSlider *timeline = findPreviewTimeline(preview.view);
    NSButton *mute = findButton(preview.view, @"Mute");
    require(timeline && mute, "Fallback fixture has no preview controls");
    wait([&] { return badge.hidden && timeline.enabled && mute.enabled && std::abs(timeline.doubleValue - 0.1) < 0.001; },
        "Fallback did not finish opening at the deferred seek position");
    require(loadingAtDeferredSeek, "The loading badge disappeared before the deferred seek supplied its frame");
    preview.positionHandler = nil;
    [mute performClick:nil];
    require([mute.title isEqualToString:@"Unmute"], "Fallback preview did not accept Mute");
    NSButton *play = findButton(preview.view, @"Play", true);
    require(play && play.enabled, "Fallback preview did not enable Play");
    [play performClick:nil];
    wait([&] { return timeline.doubleValue >= 0.2; }, "Fallback playback clock did not advance");
    [play performClick:nil];
    const double paused = timeline.doubleValue;
    [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.15]];
    require(std::abs(timeline.doubleValue - paused) < 0.001, "Fallback playback clock did not pause");
    [preview seekWhenVisibleForSource:entry.id seconds:1.0];
    require(badge.hidden && mute.enabled && std::abs(timeline.doubleValue - 1.0) < 0.001,
        "An ordinary seek showed the loading badge, disabled Mute, or did not update the playhead");
    NSButton *previous = findButton(preview.view, @"Previous Frame", true);
    NSButton *next = findButton(preview.view, @"Next Frame", true);
    require(previous && next && previous.enabled && next.enabled, "Fallback frame controls were unavailable");
    __block double reportedPlayhead = -1;
    __block unsigned reportedSource = 0;
    preview.positionHandler = ^(unsigned source, double seconds) {
        reportedSource = source;
        reportedPlayhead = seconds;
    };
    [next performClick:nil];
    [next performClick:nil];
    [previous performClick:nil];
    require(std::abs(timeline.doubleValue - 1.1) < 0.001 &&
        reportedSource == entry.id && std::abs(reportedPlayhead - 1.1) < 0.001,
        "Repeated frame steps did not accumulate at the selected source's playhead");
    preview.positionHandler = nil;
    [play performClick:nil];
    wait([&] { return timeline.doubleValue >= 1.2; }, "Fallback clock did not resume after seeking");
    wait([&] { return timeline.doubleValue == entry.info.duration &&
        [play.toolTip isEqualToString:@"Play"]; }, "Fallback did not stop at the end of the clip");
    [play performClick:nil];
    require(timeline.doubleValue < 0.2, "Play after end did not rewind before resuming");
    wait([&] { return timeline.doubleValue >= 0.2 && [play.toolTip isEqualToString:@"Pause"]; },
        "Fallback did not resume after rewinding at end of clip");
    NSButton *stop = findButton(preview.view, @"Stop", true);
    require(stop && stop.enabled, "Fallback preview did not enable Stop");
    [preview seekWhenVisibleForSource:entry.id seconds:1.4];
    [stop performClick:nil];
    [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.15]];
    require(timeline.doubleValue == 0 && [play.toolTip isEqualToString:@"Play"],
        "Stop did not supersede a seek and leave playback paused at the start");
    [preview handleNativeFailure:@"Forced preview failure"];
    require(badge.hidden && hasLabel(preview.view, @"Preview unavailable") &&
        findButton(preview.view, @"Retry preview"), "A preview error left the loading badge visible or lost Retry");
    failure = nil;
    ++entry.id;
    [preview updateEntry:&entry];
    [preview handleNativeFailure:@"Forced native failure after source switch"];
    require(!badge.hidden && !findButton(preview.view, @"Retry preview"),
        "A new source did not replace the old error with its own loading state");
    [preview updateEntry:nullptr];
    require(badge.hidden && !timeline.enabled && hasLabel(preview.view, @"Select a source to preview"),
        "Removing the source did not clear the opening fallback preview");
    NSString *silentPath = NSProcessInfo.processInfo.environment[@"CINE_MACOS_PREVIEW_SILENT_FIXTURE"];
    if (silentPath.length)
    {
        SourceInspector *inspector = [[SourceInspector alloc] init];
        [inspector installPreviewView:preview.view selectionChanged:nil];
        [inspector installLogView:[[NSView alloc] init]];
        NSWindow *window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 560, 200)
            styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:NO];
        window.contentView = inspector.view;
        [window.contentView layoutSubtreeIfNeeded];
        NSView *tabs = findView(inspector.view, NSSegmentedControl.class, @"Source inspector tabs");
        NSView *surface = findPreviewSurface(inspector.view);
        require(tabs && surface, "Missing inspector tabs or video surface");
        const NSRect tabRect = [inspector.view convertRect:tabs.bounds fromView:tabs];
        const NSRect surfaceRect = [inspector.view convertRect:surface.bounds fromView:surface];
        require(NSHeight([tabs alignmentRectForFrame:tabs.frame]) >= tabs.intrinsicContentSize.height &&
            NSContainsRect(inspector.view.bounds, tabRect) &&
            NSHeight(surfaceRect) > 0, "The empty preview did not leave room for the inspector tabs");
        const auto layoutUnchanged = [&] {
            [window.contentView layoutSubtreeIfNeeded];
            return NSEqualRects(tabRect, [inspector.view convertRect:tabs.bounds fromView:tabs]) &&
                NSEqualRects(surfaceRect, [inspector.view convertRect:surface.bounds fromView:surface]);
        };
        cine::QueueEntry silent = entry;
        silent.id = 97;
        silent.path = silentPath.fileSystemRepresentation;
        silent.info.tracks.pop_back();
        silent.poster.width = 1280;
        silent.poster.height = 720;
        silent.poster.pixels.resize(silent.poster.width * silent.poster.height * 3);
        [window orderFront:nil];
        [preview updateEntry:&silent];
        require(layoutUnchanged(), "The source poster displaced the video surface or inspector tabs");
        NSImageView *poster = (NSImageView *)findView(preview.view, NSImageView.class, @"Source thumbnail");
        wait([&] { return play.enabled && badge.hidden; }, "Native HD video did not become ready");
        [play performClick:nil];
        wait([&] { return timeline.doubleValue >= 0.3; }, "Native HD playback did not reach the blue frames");
        [stop performClick:nil];
        wait([&] { return timeline.doubleValue == 0 && showsHDPreviewFrame(poster, true); },
            "Native Stop did not show the red first frame");
        [play performClick:nil];
        wait([&] { return timeline.doubleValue >= 0.3 && poster.hidden; },
            "The stopped frame stayed over resumed native playback");
        [stop performClick:nil];
        require(showsHDPreviewFrame(poster, true), "Repeated Stop did not restore the cached first frame");
        [preview handleNativeFailure:@"Forced native failure"];
        wait([&] { return timeline.enabled; }, "Silent video fallback did not become ready");
        require(layoutUnchanged(), "The first FFmpeg frame displaced the video surface or inspector tabs");
        require(mute.enabled && [mute.title isEqualToString:@"Unmute"],
            "Silent video fallback did not retain the Mute preference");
        [mute performClick:nil];
        require([mute.title isEqualToString:@"Mute"], "Silent video fallback could not change the Mute preference");
        NSImageView *decoded = (NSImageView *)findView(preview.view, NSImageView.class, nil, @"DecodedPreviewFrame");
        [play performClick:nil];
        wait([&] { return showsHDPreviewFrame(decoded, false); }, "FFmpeg did not display a blue playback frame");
        [stop performClick:nil];
        require(timeline.doubleValue == 0 && showsHDPreviewFrame(decoded, true),
            "FFmpeg Stop did not restore the red first frame");
        [window orderOut:nil];
    }
    // CTest supplies an actual audio-only file. Keep standalone runs with
    // only the combined fixture useful for the controller branch as well.
    NSString *audioPath = NSProcessInfo.processInfo.environment[@"CINE_MACOS_PREVIEW_AUDIO_FIXTURE"];
    if (audioPath.length)
        entry.path = audioPath.fileSystemRepresentation;
    entry.id++;
    entry.info.tracks.erase(entry.info.tracks.begin());
    [preview updateEntry:&entry];
    [preview handleNativeFailure:@"Forced native failure"];
    wait([&] { return timeline.enabled && mute.enabled; }, "Audio-only fallback did not become ready");
    if (silentPath.length)
        require([mute.title isEqualToString:@"Mute"], "Audio preview did not inherit the silent clip's Mute preference");
    require(badge.hidden && hasLabel(preview.view, @"No video to display"),
        "The audio-only preview kept waiting for a video frame or lost its caption");
    [play performClick:nil];
    wait([&] { return timeline.doubleValue >= 0.2; }, "Audio-only fallback clock did not advance");
    NSString *coverPath = NSProcessInfo.processInfo.environment[@"CINE_MACOS_PREVIEW_COVER_FIXTURE"];
    if (coverPath.length)
    {
        entry.id++;
        entry.path = coverPath.fileSystemRepresentation;
        entry.info = cine::probe(entry.path);
        bool hasCoverTrack = false;
        for (const auto &track : entry.info.tracks)
            hasCoverTrack |= track.type == cine::Job::MediaType::Video;
        require(hasCoverTrack && !cine::primaryVideoTrack(entry.info),
            "Cover-art fixture did not expose attached art without motion video");
        [preview updateEntry:&entry];
        [preview handleNativeFailure:@"Forced native failure"];
        wait([&] { return timeline.enabled && mute.enabled; }, "Fallback could not open audio with cover art");
        require(hasLabel(preview.view, @"No video to display"), "Attached cover art was treated as motion video");
    }
    entry.id++;
    entry.path += ".missing";
    [preview updateEntry:&entry];
    require(!failure && !badge.hidden && !findButton(preview.view, @"Retry preview"),
        "The missing file did not start with a visible loading badge");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!failure && std::chrono::steady_clock::now() < deadline)
        [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
    require([failure containsString:@"AVFoundation: "] && [failure containsString:@"FFmpeg: Open preview"],
        "Opening the missing file did not report both decoder failures");
    require(badge.hidden && hasLabel(preview.view, @"Preview unavailable") && findButton(preview.view, @"Retry preview"),
        "The opening failure did not replace the loading badge with Retry");
    [preview invalidate];
}

void verifyRangeEdits()
{
    SourceInspector *inspector = [[SourceInspector alloc] init];
    NSWindow *window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 560, 355)
        styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:NO];
    window.contentView = inspector.view;
    cine::EncodingSettings settings;
    cine::QueueEntry entry;
    entry.id = 7;
    entry.ready = true;
    entry.info.duration = 10;
    entry.trimEnabled = true;
    entry.trimStart = 2;
    entry.trimEnd = 8;
    [inspector updateEntry:&entry settings:settings editable:YES];
    MediaPreview *preview = [[MediaPreview alloc] init];
    require(hasLabel(preview.view, @"Select a source to preview"), "Preview did not show its empty state");
    [preview.view setFrameSize:NSMakeSize(440, 300)];
    [preview.view layoutSubtreeIfNeeded];
    NSSlider *previewTimeline = findPreviewTimeline(preview.view);
    NSRect previewTimelineFrame = [preview.view convertRect:previewTimeline.bounds fromView:previewTimeline];
    require(previewTimeline && NSMinY(previewTimelineFrame) < 55 && NSMaxY(previewTimelineFrame) > 20,
        "The preview timeline did not stay next to transport controls at the bottom");
    cine::QueueEntry unreadable;
    unreadable.id = entry.id;
    unreadable.loading = 1;
    [preview updateEntry:&unreadable];
    require(hasLabel(preview.view, @"Inspecting source…"), "Preview did not show inspection in progress");
    unreadable.loading = 0;
    [preview updateEntry:&unreadable];
    require(hasLabel(preview.view, @"Source preview unavailable") &&
        hasLabel(preview.view, @"00:00:00.000 / 00:00:00.000") &&
        !findButton(preview.view, @"Retry preview"),
        "An unreadable source was presented as a retryable decoder failure");
    [preview updateEntry:&entry];
    require(hasLabel(preview.view, @"No video to display"),
        "Ready audio-only preview did not explain the absence of video before opening the player");
    cine::QueueEntry damagedPreview;
    damagedPreview.id = 99;
    damagedPreview.ready = true;
    damagedPreview.info.duration = 2;
    damagedPreview.path = "/tmp/clip-" + std::string(1, char(0xff)) + ".mov";
    __block NSString *failureHeading = nil;
    __block NSString *failureDetail = nil;
    preview.reportFailure = ^(NSString *heading, NSString *detail) {
        failureHeading = heading;
        failureDetail = detail;
    };
    [preview updateEntry:&damagedPreview];
    [preview failWithDetail:@"Decoder failed"];
    require([failureHeading isEqualToString:@"Preview unavailable for /tmp/clip-�.mov"] &&
        [failureDetail isEqualToString:@"Decoder failed"] &&
        hasLabel(preview.view, @"Preview unavailable") && findButton(preview.view, @"Retry preview"),
        "Preview failure lost its source path, diagnostic detail, or retry action");
    __block NSString *requestedHeading = nil;
    preview.showFailureLog = ^(NSString *heading) { requestedHeading = heading; };
    NSButton *viewPreviewLog = findButton(preview.view, @"View log");
    NSButton *previewMute = findButton(preview.view, @"Mute");
    NSView *previewSurface = findPreviewSurface(preview.view);
    require(previewSurface && previewMute && viewPreviewLog, "Missing preview surface, transport, or inline error action");
    [preview.view layoutSubtreeIfNeeded];
    const NSRect failedSurface = [preview.view convertRect:previewSurface.bounds fromView:previewSurface];
    const NSRect logAction = [preview.view convertRect:viewPreviewLog.bounds fromView:viewPreviewLog];
    const NSRect failedTimeline = [preview.view convertRect:previewTimeline.bounds fromView:previewTimeline];
    const NSRect failedTransport = [preview.view convertRect:previewMute.bounds fromView:previewMute];
    require(NSHeight(failedSurface) > 150 &&
        NSMinY(failedSurface) >= NSMaxY(failedTimeline) &&
        NSMidY(failedTimeline) > NSMidY(failedTransport) &&
        NSMidY(failedTransport) > NSMidY(logAction) && NSMinY(logAction) >= 0,
        "Inline preview failure was not below the transport inside the preview panel");
    require(viewPreviewLog && [viewPreviewLog sendAction:viewPreviewLog.action to:viewPreviewLog.target] &&
        [requestedHeading isEqualToString:failureHeading],
        "The Preview panel could not open the log at its own failure");
    [preview updateEntry:&entry];
    require(!findButton(preview.view, @"Retry preview") && !findButton(preview.view, @"View log"),
        "A new source inherited the previous preview failure actions");
    [preview.view layoutSubtreeIfNeeded];
    const NSRect restoredTimeline = [preview.view convertRect:previewTimeline.bounds fromView:previewTimeline];
    require(std::abs(NSMinY(restoredTimeline) - NSMinY(previewTimelineFrame)) < 1.0,
        "Clearing the preview failure did not reclaim the banner space");
    preview.reportFailure = nil;
    preview.showFailureLog = nil;
    NSButton *mute = findButton(preview.view, @"Mute");
    require(mute && !mute.enabled && [mute.toolTip isEqualToString:@"Mute"] &&
        [mute.accessibilityLabel isEqualToString:@"Mute"],
        "Inactive preview does not expose the current audio action");
    NSSlider *timeline = findPreviewTimeline(preview.view);
    require(timeline && timeline.maxValue == 10, "Preview timeline did not use source duration");
    WorkspaceSmokeSliderTarget *sliderTarget = [[WorkspaceSmokeSliderTarget alloc] init];
    id originalTarget = timeline.target;
    SEL originalAction = timeline.action;
    timeline.enabled = YES;
    timeline.target = sliderTarget;
    timeline.action = @selector(changed:);
    [timeline keyDown:keyDownEvent(NSRightArrowFunctionKey)];
    require(std::abs(timeline.doubleValue - 0.04) < 1e-9 && sliderTarget.updates == 1,
        "Right Arrow did not advance the timeline by 40 ms");
    [timeline keyDown:keyDownEvent(NSLeftArrowFunctionKey)];
    [timeline keyDown:keyDownEvent(NSLeftArrowFunctionKey)];
    require(timeline.doubleValue == 0 && sliderTarget.updates == 2,
        "Left Arrow moved below zero or dispatched a redundant seek");
    [timeline keyDown:keyDownEvent(NSUpArrowFunctionKey)];
    require(std::abs(timeline.doubleValue - 0.04) < 1e-9 && sliderTarget.updates == 3,
        "Up Arrow did not use the GTK scale increment");
    [timeline keyDown:keyDownEvent(NSEndFunctionKey)];
    require(timeline.doubleValue == 10 && sliderTarget.updates == 4,
        "End did not seek to the source endpoint");
    [timeline keyDown:keyDownEvent(NSDownArrowFunctionKey)];
    require(std::abs(timeline.doubleValue - 9.96) < 1e-9 && sliderTarget.updates == 5,
        "Down Arrow did not use the GTK scale increment");
    [timeline keyDown:keyDownEvent(NSHomeFunctionKey)];
    require(timeline.doubleValue == 0 && sliderTarget.updates == 6,
        "Home did not return to the source start");
    timeline.target = originalTarget;
    timeline.action = originalAction;
    timeline.enabled = NO;
    [preview seekWhenVisibleForSource:entry.id seconds:4.125];
    require(timeline.doubleValue == 4.125, "Hidden preview did not retain and display the requested position");
    [preview seekWhenVisibleForSource:entry.id + 1 seconds:7];
    require(timeline.doubleValue == 4.125, "A seek for another source moved the preview");
    [preview seekWhenVisibleForSource:entry.id seconds:0.00005];
    require(timeline.doubleValue == 0.00005, "The preview rounded a submillisecond seek to zero");
    entry.info.duration = 12;
    [preview updateEntry:&entry];
    require(timeline.maxValue == 12, "Preview ignored a duration change on the same source");
    preview.positionHandler = ^(unsigned, double) {};
    preview.returnFocusToQueue = ^{};
    preview.reportFailure = ^(NSString *, NSString *) {};
    const double lastPreviewPosition = timeline.doubleValue;
    [preview invalidate];
    [preview seekWhenVisibleForSource:entry.id seconds:2];
    require(!timeline.enabled && timeline.doubleValue == lastPreviewPosition &&
        !preview.positionHandler && !preview.returnFocusToQueue && !preview.reportFailure,
        "Invalidated preview still accepts interaction or owns callbacks");
    entry.info.duration = 10;
    [inspector showRange];
    NSTextField *out = findField(inspector.view, @"Out (exclusive)");
    require(out && out.enabled, "Out field unavailable for a ready source");
    NSString *previousOut = out.stringValue;
    __block unsigned edits = 0;
    __block unsigned changedSource = 0;
    __block BOOL rangeEnabled = NO;
    __block double start = 0, end = 0;
    inspector.editRangeHandler = ^(unsigned source, BOOL enabled, double inPoint, double outPoint) {
        ++edits;
        changedSource = source;
        rangeEnabled = enabled;
        start = inPoint;
        end = outPoint;
    };

    out.stringValue = @"00:00:04.000";
    [out.delegate controlTextDidEndEditing:
        [NSNotification notificationWithName:NSControlTextDidEndEditingNotification object:out
            userInfo:@{@"NSTextMovement": @(NSCancelTextMovement)}]];
    require(edits == 0 && [out.stringValue isEqualToString:previousOut],
        "Cancelling Out accepted its draft rather than keeping the source range");
    out.stringValue = @"invalid";
    [out.delegate controlTextDidEndEditing:
        [NSNotification notificationWithName:NSControlTextDidEndEditingNotification object:out]];
    require([out.stringValue isEqualToString:previousOut] && edits == 0,
        "Ending the invalid edit did not restore the previous Out");
    NSTextField *position = findField(inspector.view, @"Playhead position");
    require(position.enabled, "Playhead was not enabled for an inspected source");
    [position.delegate controlTextDidEndEditing:
        [NSNotification notificationWithName:NSControlTextDidEndEditingNotification object:position
            userInfo:@{@"NSTextMovement": @(NSCancelTextMovement)}]];
    require(hasLabel(inspector.view, @"Enter a time for Out", true),
        "Cancelling a Playhead edit hid the unresolved Out warning");
    NSView *inspectorView = inspector.view;
    window.contentView = [[NSView alloc] init];
    __weak NSWindow *rangeHost = window;
    inspector.revealRangeHandler = ^{
        rangeHost.contentView = inspectorView;
    };
    require(![inspector commitEdits] && edits == 0 && [out.stringValue isEqualToString:previousOut],
        "Start accepted the restored Out after the invalid edit lost focus");
    inspector.revealRangeHandler = nil;
    NSTextView *editor = (NSTextView *)out.currentEditor;
    require(editor && editor == window.firstResponder &&
        NSEqualRanges(editor.selectedRange, NSMakeRange(0, previousOut.length)),
        "Range validation did not select the invalid Out field");
    require(![inspector commitEdits] && edits == 0 &&
        hasLabel(inspector.view, @"Enter a time for Out", true),
        "Retrying Start accepted the restored Out without a correction");
    editor = (NSTextView *)out.currentEditor;
    require(editor != nil, "Retrying Start did not return to the rejected Out field");
    editor.string = @"00:00:06.000";
    require([inspector commitEdits] && edits == 1 && changedSource == entry.id &&
        rangeEnabled && start == 2 && end == 6, "Corrected Out did not publish the expected range");
    __block unsigned seeks = 0;
    inspector.seekRangePlayhead = ^(unsigned, double) { ++seeks; };
    NSString *originalPosition = [position.stringValue copy];
    [position.delegate controlTextDidBeginEditing:
        [NSNotification notificationWithName:NSControlTextDidBeginEditingNotification object:position]];
    entry.cursor = 3;
    [inspector updateEntry:&entry settings:settings editable:YES];
    NSString *latestPosition = [position.stringValue copy];
    position.stringValue = originalPosition;
    [position.delegate controlTextDidEndEditing:
        [NSNotification notificationWithName:NSControlTextDidEndEditingNotification object:position]];
    require(seeks == 0 && [position.stringValue isEqualToString:latestPosition],
        "Leaving an unchanged Playhead draft rewound playback");
    position.stringValue = @"not a time";
    [position.delegate controlTextDidEndEditing:
        [NSNotification notificationWithName:NSControlTextDidEndEditingNotification object:position]];
    entry.info.duration = 0;
    [inspector updateEntry:&entry settings:settings editable:YES];
    require(!out.enabled && !position.enabled && !position.stringValue.length && edits == 1 &&
        hasLabel(inspector.view, @"A source duration is required to set a range."),
        "An unavailable range retained the previous playhead draft or warning");
    entry.info.duration = 10.0004;
    [inspector updateEntry:&entry settings:settings editable:YES];
    NSString *positionBeforeReset = [position.stringValue copy];
    position.stringValue = @"invalid playhead draft";
    [position.delegate controlTextDidEndEditing:
        [NSNotification notificationWithName:NSControlTextDidEndEditingNotification object:position]];
    NSButton *reset = findButton(inspector.view, @"Reset Range");
    require(reset.enabled && [reset sendAction:reset.action to:reset.target] &&
        edits == 2 && !rangeEnabled && start == 0 && end == entry.info.duration,
        "Reset Range rounded the source duration to the displayed millisecond boundary");
    require(seeks == 0 && [position.stringValue isEqualToString:positionBeforeReset],
        "Reset Range kept an invalid playhead draft or sought to a different position");
    out.stringValue = @"00:00:10.000";
    require([inspector commitEdits] && edits == 3 && end == entry.info.duration,
        "Entering the displayed source endpoint shortened a fractional duration");
    entry.cursor = 3.0004;
    [inspector updateEntry:&entry settings:settings editable:YES];
    __block double marker = -1;
    __block BOOL markedOut = NO;
    inspector.markRangePlayhead = ^(unsigned source, BOOL outPoint, double seconds) {
        if (source == 7)
        {
            marker = seconds;
            markedOut = outPoint;
        }
    };
    NSButton *setOut = findButton(inspector.view, @"Set Out Point");
    require(setOut.enabled && [setOut sendAction:setOut.action to:setOut.target] &&
        markedOut && marker == entry.cursor,
        "Set Out Point lost source identity or rounded the exact playhead position");
    __block double steppedPosition = -1;
    inspector.seekRangePlayhead = ^(unsigned source, double seconds) {
        if (source == entry.id)
        {
            ++seeks;
            steppedPosition = seconds;
        }
    };
    require([window makeFirstResponder:position], "Could not focus Playhead for keyboard stepping");
    NSTextView *positionEditor = (NSTextView *)position.currentEditor;
    entry.cursor = 3.1004;
    [inspector updatePlayheadForSource:entry.id seconds:entry.cursor];
    require(positionEditor &&
        [position.delegate control:position textView:positionEditor doCommandBySelector:@selector(moveUp:)] &&
        [positionEditor.string isEqualToString:@"00:00:03.140"] &&
        std::abs(steppedPosition - 3.1404) < 1e-9,
        "Playhead Up Arrow stepped from an old untouched draft instead of the current position");
    require([window makeFirstResponder:nil] && seeks == 1,
        "Leaving the stepped Playhead field performed an extra seek");
    NSStepper *positionStepper = findStepper(inspector.view, @"Adjust Playhead position");
    require(positionStepper.enabled, "The Playhead stepper is not available for a ready source");
    positionStepper.integerValue = -1;
    require([positionStepper sendAction:positionStepper.action to:positionStepper.target] &&
        positionStepper.integerValue == 0 && seeks == 2 && std::abs(steppedPosition - entry.cursor) < 1e-9,
        "Playhead stepper did not apply the same 40 ms step as the keyboard");

    entry.trimEnabled = true;
    entry.trimStart = 2.0004;
    entry.trimEnd = entry.info.duration;
    [inspector updateEntry:&entry settings:settings editable:YES];
    NSStepper *outStepper = findStepper(inspector.view, @"Adjust Out (exclusive)");
    require(outStepper.enabled, "The Out stepper is unavailable");
    outStepper.integerValue = -1;
    require([outStepper sendAction:outStepper.action to:outStepper.target] &&
        edits == 4 && rangeEnabled && start == entry.trimStart &&
        std::abs(end - (entry.info.duration - 0.04)) < 1e-9,
        "The Out stepper rounded the exact source range to displayed milliseconds");
    entry.trimEnd = end;
    [inspector updateEntry:&entry settings:settings editable:YES];
    outStepper.integerValue = 1;
    require([outStepper sendAction:outStepper.action to:outStepper.target] &&
        edits == 5 && std::abs(end - entry.info.duration) < 1e-9,
        "The Out stepper did not return to the fractional source endpoint");
    require([window makeFirstResponder:out], "Could not start editing Out before reset");
    NSText *outDraft = out.currentEditor;
    require(outDraft != nil, "Out did not acquire a field editor");
    outDraft.string = @"00:00:04.000";
    require([reset sendAction:reset.action to:reset.target] && edits == 6 &&
        !rangeEnabled && start == 0 && end == entry.info.duration &&
        [outDraft.string isEqualToString:@"00:00:10.000"],
        "Reset Range left the old Out draft in the active field editor");
    entry.trimStart = start;
    entry.trimEnd = end;
    entry.trimEnabled = rangeEnabled;
    [inspector updateEntry:&entry settings:settings editable:YES];
    require([window makeFirstResponder:nil] && edits == 6,
        "Leaving Out restored the boundary discarded by Reset Range");
    require([window makeFirstResponder:out], "Could not reopen Out for the mixed-input test");
    NSText *invalidOutEditor = out.currentEditor;
    require(invalidOutEditor != nil, "Out did not acquire the shared editor");
    const unichar zero = 0;
    invalidOutEditor.string = [NSString stringWithFormat:@"00:00:04.000%@suffix",
        [NSString stringWithCharacters:&zero length:1]];
    NSStepper *inStepper = findStepper(inspector.view, @"Adjust In");
    inStepper.integerValue = 1;
    require(inStepper.enabled && [inStepper sendAction:inStepper.action to:inStepper.target] &&
        edits == 6 && [invalidOutEditor.string isEqualToString:@"00:00:10.000"] &&
        hasLabel(inspector.view, @"Enter a time for Out", true),
        "The In step ignored an invalid draft in the active Out editor");
    invalidOutEditor.string = @"00:00:04.000";
    entry.id = 8;
    entry.info.duration = 12;
    entry.trimEnd = 12;
    [inspector updateEntry:&entry settings:settings editable:YES];
    require([invalidOutEditor.string isEqualToString:@"00:00:12.000"] &&
        [window makeFirstResponder:nil] && edits == 6,
        "Changing source while editing Out published the previous source's draft");
}

NSTextView *findTextView(NSView *view)
{
    if ([view isKindOfClass:NSTextView.class])
        return (NSTextView *)view;
    for (NSView *child in view.subviews)
        if (NSTextView *match = findTextView(child))
            return match;
    return nil;
}

NSTextView *findEncodingLog(NSView *view)
{
    if (!view || [view isHiddenOrHasHiddenAncestor])
        return nil;
    if ([view isKindOfClass:NSTextView.class] && [view.accessibilityLabel isEqualToString:@"Encoding log"])
        return (NSTextView *)view;
    for (NSView *child in view.subviews)
        if (NSTextView *match = findEncodingLog(child))
            return match;
    return nil;
}

void verifyLogNavigation()
{
    EncodingLogWindow *log = [[EncodingLogWindow alloc] init];
    NSString *heading = @"Preview unavailable for source.mov";
    NSString *padding = [@"" stringByPaddingToLength:2200 * 9 withString:@"log line\n" startingAtIndex:0];
    NSString *messages = [NSString stringWithFormat:@"%@\n%@\nold error\n%@\nnew error\n",
        heading, padding, heading];
    [log showWindow];
    NSWindow *window = nil;
    for (NSWindow *candidate in NSApp.windows)
        if (candidate.visible && [candidate.title isEqualToString:@"Encoding Log"])
        {
            window = candidate;
            break;
        }
    NSTextView *view = findTextView(window.contentView);
    require(view && [window.title isEqualToString:@"Encoding Log"], "Encoding Log did not open");
    NSButton *logCopy = findButton(window.contentView, @"Copy log");
    NSScrollView *logScroll = view.enclosingScrollView;
    require(logCopy && logScroll, "Log is missing its toolbar or scroll view");
    require(NSEqualSizes(view.textContainerInset, NSMakeSize(8, 6)) &&
        view.textContainer.lineFragmentPadding == 0 && view.textContainer.widthTracksTextView &&
        !view.horizontallyResizable && !logScroll.hasHorizontalScroller,
        "Log did not apply the GTK text margins or keep long lines within the viewport");
    const auto toolbarTopInset = [&]() {
        NSView *content = window.contentView;
        const NSRect frame = [content convertRect:logCopy.bounds fromView:logCopy];
        return NSMaxY(content.bounds) - NSMaxY(frame);
    };
    [window setContentSize:NSMakeSize(660, 260)];
    [window.contentView layoutSubtreeIfNeeded];
    const CGFloat logHeight = NSHeight(logScroll.frame);
    const CGFloat topInset = toolbarTopInset();
    [window setContentSize:NSMakeSize(660, 360)];
    [window.contentView layoutSubtreeIfNeeded];
    require(std::abs(toolbarTopInset() - topInset) < 1 &&
        std::abs(NSHeight(logScroll.frame) - logHeight - 100) < 2,
        "Resizing the log moved its toolbar instead of growing the scroll view");
    require(!view.string.length && hasLabel(window.contentView, @"No messages yet.") &&
        !findButton(window.contentView, @"Copy log").enabled && !findButton(window.contentView, @"Latest").enabled,
        "Empty log placeholder was copied into the text or its actions were enabled");
    [log appendMessages:[messages stringByAppendingFormat:@"%@.bak\nContext: %@\n", heading, heading]];
    [log revealHeading:nil];
    NSClipView *clip = logScroll.contentView;
    NSPoint nearEnd = clip.bounds.origin;
    nearEnd.y = NSMaxY(view.bounds) - NSHeight(clip.bounds) - 4;
    [clip scrollToPoint:nearEnd];
    [logScroll reflectScrolledClipView:clip];
    const CGFloat readingOffset = NSMinY(clip.bounds);
    [log refreshIfVisible];
    require(std::abs(NSMinY(clip.bounds) - readingOffset) < 1,
        "Refreshing an unchanged Log moved its scroll position");
    [log appendMessages:@"message while reading above the end"];
    require(std::abs(NSMinY(clip.bounds) - readingOffset) < 1,
        "Log followed incoming messages even though the reader scrolled above the end");
    [log appendMessages:[@"" stringByPaddingToLength:40 * 9 withString:@"log line\n" startingAtIndex:0]];
    [log showHeading:heading];
    require(!hasLabel(window.contentView, @"No messages yet.") &&
        findButton(window.contentView, @"Copy log").enabled && findButton(window.contentView, @"Latest").enabled,
        "First log messages did not replace the empty state");
    const NSRange selected = view.selectedRange;
    require(NSEqualRanges(selected, [messages rangeOfString:heading options:NSBackwardsSearch]),
        "Log did not select the latest matching heading");
    const NSUInteger headingGlyph = [view.layoutManager glyphIndexForCharacterAtIndex:selected.location];
    const CGFloat headingTop = view.textContainerOrigin.y +
        NSMinY([view.layoutManager lineFragmentRectForGlyphAtIndex:headingGlyph effectiveRange:nullptr]);
    require(std::abs(NSMinY(clip.bounds) - headingTop) < 2,
        "Log did not align the selected record at the top of the visible history");
    [log appendMessages:@"additional message"];
    require(NSEqualRanges(view.selectedRange, selected) &&
        [view.string hasSuffix:@"additional message\n"], "Appending log messages lost the current selection");
    [log appendMessages:[@"" stringByPaddingToLength:400 * 9 withString:@"new line\n" startingAtIndex:0]];
    require([view.string componentsSeparatedByString:@"\n"].count == 2000,
        "Log did not trim to the GTK history size");
    const NSRange remaining = view.selectedRange;
    require(remaining.location < selected.location && remaining.length == selected.length &&
        NSMaxRange(remaining) <= view.string.length &&
        [[view.string substringWithRange:remaining] isEqualToString:heading],
        "Trimming the log did not preserve a surviving selection");
    [view setSelectedRange:NSMakeRange(remaining.location, 0)];
    [log appendMessages:[@"" stringByPaddingToLength:501 * 9 withString:@"new line\n" startingAtIndex:0]];
    NSString *wholeLine = [NSString stringWithFormat:@"\n%@\n", heading];
    const NSRange headingAfterTrim = [view.string rangeOfString:wholeLine options:NSBackwardsSearch];
    require(headingAfterTrim.location != NSNotFound && headingAfterTrim.location + 1 < remaining.location &&
        NSEqualRanges(view.selectedRange, NSMakeRange(headingAfterTrim.location + 1, 0)),
        "Trimming the log moved a surviving caret away from its text");
    [log revealHeading:nil];
    const CGFloat beforeHidden = NSMinY(clip.bounds);
    [window orderOut:nil];
    [log appendMessages:@"one message while the log was hidden"];
    [window orderFront:nil];
    [log refreshIfVisible];
    require([view.string hasSuffix:@"one message while the log was hidden\n"] &&
        std::abs(NSMinY(clip.bounds) - beforeHidden) < 1,
        "Revealing the log followed messages received while it was hidden");
    [window orderOut:nil];
    [log appendMessages:[@"" stringByPaddingToLength:2800 * 12 withString:@"hidden line\n" startingAtIndex:0]];
    [log appendMessages:@"last line while hidden"];
    require([view.string containsString:heading], "Hidden log unexpectedly updated its text view");
    [log showWindow];
    require(![view.string containsString:heading] && [view.string hasSuffix:@"last line while hidden\n"] &&
        NSEqualRanges(view.selectedRange, NSMakeRange(view.string.length, 0)),
        "Reopened log did not discard stale rendered text or jump to the newest record");
    [view setSelectedRange:NSMakeRange(0, 5)];
    [log showHeading:heading];
    require(NSEqualRanges(view.selectedRange, NSMakeRange(view.string.length, 0)),
        "An evicted heading did not fall back to the latest entry");
    NSButton *latest = findButton(window.contentView, @"Latest");
    [view setSelectedRange:NSMakeRange(0, 5)];
    [window makeFirstResponder:nil];
    require(latest.enabled && [latest sendAction:latest.action to:latest.target] &&
        window.firstResponder == view && NSEqualRanges(view.selectedRange, NSMakeRange(view.string.length, 0)),
        "Latest did not focus the log and move the caret to the end");
    [log appendMessages:@"before\rMixed record\r\nafter\u2029Mixed record suffix\n"];
    [log showHeading:@"Mixed record"];
    NSRange mixedMatch = [view.string rangeOfString:@"\rMixed record\r\n" options:NSBackwardsSearch];
    require(mixedMatch.location != NSNotFound &&
        NSEqualRanges(view.selectedRange, NSMakeRange(mixedMatch.location + 1, [@"Mixed record" length])),
        "Log did not locate the whole heading delimited by CR and CRLF");
    [window orderOut:nil];
}

void verifyPresetSaveKeepsDraft(const std::filesystem::path &directory)
{
    const auto file = directory / "SmokeAsyncPresets.xml";
    cine::savePresets(file.u8string(), {});
    NSURL *library = [NSURL fileURLWithFileSystemRepresentation:file.c_str() isDirectory:NO relativeToURL:nil];
    PresetBrowser *browser = [[PresetBrowser alloc] initWithReadSettings:^cine::EncodingSettings {
        return {};
    } applySettings:^BOOL(const cine::EncodingSettings &) { return YES; } report:nil libraryURL:library];
    NSWindow *host = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 350, 430)
        styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:NO];
    host.contentView = browser.view;
    const auto waitForStorage = [&]() {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
        while (browser.working)
        {
            require(std::chrono::steady_clock::now() < deadline, "Preset library operation timed out");
            pump();
        }
    };
    waitForStorage();
    NSTextField *search = findField(browser.view, @"Search presets");
    require(search && [host makeFirstResponder:search] && search.currentEditor,
        "Could not focus search for asynchronous preset save");
    NSText *editor = search.currentEditor;
    editor.string = @"query before save";
    [browser persistPreset:"Background save" overwrite:NO];
    require(browser.working, "Preset save did not begin");
    editor.string = @"new query while saving";
    waitForStorage();
    require(search.currentEditor == editor && [editor.string isEqualToString:@"new query while saving"] &&
        cine::loadPresets(file.u8string()).count("Background save") == 1,
        "Saving a preset lost the newer query or did not persist the preset");
    [browser invalidate];
}

void verifyMediaBrowser(const std::filesystem::path &root, NSUserDefaults *defaults, NSString *key)
{
    NSOpenPanel *picker = [NSOpenPanel openPanel];
    picker.canChooseDirectories = YES;
    picker.canCreateDirectories = YES;
    picker.canChooseFiles = NO;
    picker.allowsMultipleSelection = NO;
    CineConfigureMediaOpenPanel(picker, YES);
    require(picker.canChooseFiles && !picker.canChooseDirectories && !picker.canCreateDirectories &&
        picker.allowsMultipleSelection, "Media and external track pickers must allow multiple files, not folders");
    NSPopUpButton *filter = (NSPopUpButton *)picker.accessoryView;
    require([filter isKindOfClass:NSPopUpButton.class] && filter.indexOfSelectedItem == 1 &&
        !picker.allowedContentTypes.count, "All files picker unexpectedly restricts file types");
    [filter selectItemAtIndex:0];
    require([filter sendAction:filter.action to:filter.target], "Could not enable the media filter");
    for (NSString *extension in @[@"srt", @"vtt", @"ass", @"ssa", @"mka", @"mk3d",
            @"avi", @"divx", @"flv", @"f4v", @"mpeg", @"mpg", @"mpe", @"vob", @"ogv",
            @"ogm", @"wmv", @"3g2", @"m4v"])
    {
        UTType *type = [UTType typeWithFilenameExtension:extension];
        require(type && [picker.allowedContentTypes containsObject:type],
            "Media picker does not allow a GTK media or subtitle type");
    }
    [filter selectItemAtIndex:1];
    require([filter sendAction:filter.action to:filter.target] && !picker.allowedContentTypes.count,
        "Switching back to All files did not clear the filter");
    namespace fs = std::filesystem;
    const auto empty = root / "browser-empty";
    const auto large = root / "browser-large";
    fs::create_directory(empty);
    fs::create_directory(large);
    require(bool(std::ofstream(empty / ".hidden")), "Could not create hidden fixture");
    NSURL *unavailableStartup = [NSURL fileURLWithFileSystemRepresentation:(root / "browser-missing").c_str()
        isDirectory:YES relativeToURL:nil];
    NSURL *testMovies = [NSURL fileURLWithFileSystemRepresentation:empty.c_str()
        isDirectory:YES relativeToURL:nil];
    NSURL *testHome = [NSURL fileURLWithFileSystemRepresentation:large.c_str()
        isDirectory:YES relativeToURL:nil];
    NSURL *unavailableMovies = [NSURL fileURLWithFileSystemRepresentation:(root / "movies-missing").c_str()
        isDirectory:YES relativeToURL:nil];
    for (NSURL *movies in @[testMovies, unavailableMovies])
    {
        NSURL *expected = movies == testMovies ? testMovies : testHome;
        [defaults setObject:unavailableStartup.path forKey:key];
        MediaImport *startupBrowser = [[MediaImport alloc] initWithImportHandler:nil
            moviesFolder:movies homeFolder:testHome];
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
        while (![[defaults stringForKey:key] isEqualToString:expected.path])
        {
            require(std::chrono::steady_clock::now() < deadline, "Browser did not restore its fallback folder");
            pump();
        }
        require([findField(startupBrowser.view, @"Media folder path").stringValue isEqualToString:expected.path] &&
            !hasLabel(startupBrowser.view, @"Could not open folder"), "Startup fallback showed a stale folder error");
        [startupBrowser invalidate];
    }
    [defaults setObject:unavailableStartup.path forKey:key];
    MediaImport *overriddenStartup = [[MediaImport alloc] initWithImportHandler:nil
        moviesFolder:testMovies homeFolder:testHome];
    // Submit the picker result before the main queue can deliver the launch scan.
    [overriddenStartup applyPickedBrowserFolder:unavailableMovies];
    const auto overrideDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (!hasLabel(overriddenStartup.view, @"Could not open folder"))
    {
        require(std::chrono::steady_clock::now() < overrideDeadline, "Explicit folder error was replaced by startup fallback");
        pump();
    }
    require([[defaults stringForKey:key] isEqualToString:unavailableStartup.path] &&
        !findField(overriddenStartup.view, @"Media folder path").stringValue.length,
        "Failed explicit selection persisted an unrelated startup fallback");
    [overriddenStartup invalidate];
    for (int i = 0; i < 1001; ++i)
        require(bool(std::ofstream(large / (std::to_string(i) + ".mov"))), "Could not create browser fixture");

    __block NSArray<NSURL *> *addedURLs = nil;
    __block BOOL addedFromBrowser = NO;
    void (^recordImport)(NSArray<NSURL *> *, BOOL) = ^(NSArray<NSURL *> *urls, BOOL fromBrowser) {
        addedURLs = urls;
        addedFromBrowser = fromBrowser;
    };
    const auto open = [&](const fs::path &folder, NSString *summary) {
        NSURL *url = [NSURL fileURLWithFileSystemRepresentation:folder.c_str() isDirectory:YES relativeToURL:nil];
        require(url.path.length != 0, "Could not address the browser fixture");
        [defaults setObject:url.path forKey:key];
        MediaImport *browser = [[MediaImport alloc] initWithImportHandler:recordImport];
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
        while (!hasLabel(browser.view, summary))
        {
            require(std::chrono::steady_clock::now() < deadline, "Browser did not load fixture");
            pump();
        }
        return browser;
    };
    MediaImport *emptyBrowser = open(empty, @"No visible items");
    require(hasLabel(emptyBrowser.view, @"No visible items. Go up or choose another folder.") &&
        !findButton(emptyBrowser.view, @"All files…"), "Empty browser has the wrong affordances");
    [emptyBrowser invalidate];
    MediaImport *largeBrowser = open(large, @"Showing 1000 of 1001 items");
    require(findButton(largeBrowser.view, @"All files…").enabled &&
        !hasLabel(largeBrowser.view, @"No visible items. Go up or choose another folder."),
        "Truncated browser lacks its All files action");
    NSTableView *table = findTable(largeBrowser.view);
    require(table && table.numberOfRows == 1000, "Truncated browser has an unexpected row count");
    NSTableCellView *firstBrowserCell = (NSTableCellView *)[table.delegate
        tableView:table viewForTableColumn:table.tableColumns.firstObject row:0];
    require([firstBrowserCell.textField.stringValue isEqualToString:@"0.mov"] &&
        [firstBrowserCell.toolTip hasSuffix:@"/browser-large/0.mov"] &&
        [firstBrowserCell.textField.accessibilityHelp isEqualToString:firstBrowserCell.toolTip],
        "Browser row lost its filename, full path tooltip or accessibility help");
    [table selectRowIndexes:[NSIndexSet indexSetWithIndex:2] byExtendingSelection:NO];
    [table selectRowIndexes:[NSIndexSet indexSetWithIndex:0] byExtendingSelection:YES];
    // A new folder sorts before all files and shifts both selected row indexes.
    fs::create_directory(large / "new-folder");
    NSEvent *refresh = keyDownEvent(NSF5FunctionKey);
    require(refresh != nil, "Could not create browser refresh event");
    [table keyDown:refresh];
    [table selectRowIndexes:[NSIndexSet indexSetWithIndex:4] byExtendingSelection:YES];
    const auto refreshDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (!hasLabel(largeBrowser.view, @"Showing 1000 of 1002 items"))
    {
        require(std::chrono::steady_clock::now() < refreshDeadline, "Browser did not refresh after F5");
        pump();
    }
    require(table.selectedRowIndexes.count == 3 && [table.selectedRowIndexes containsIndex:1] &&
        [table.selectedRowIndexes containsIndex:3] && [table.selectedRowIndexes containsIndex:5],
        "Browser refresh restored old indexes or lost a selection made during loading");
    [table deselectRow:5];
    // Extend the file selection with the folder at row zero. Return adds
    // the selected files without navigating into the selected folder.
    [table selectRowIndexes:[NSIndexSet indexSetWithIndex:0] byExtendingSelection:YES];
    NSTableColumn *nameColumn = table.tableColumns.firstObject;
    NSString *firstPath = [[table.delegate tableView:table viewForTableColumn:nameColumn row:1].toolTip copy];
    NSString *secondPath = [[table.delegate tableView:table viewForTableColumn:nameColumn row:3].toolTip copy];
    NSEvent *enter = keyDownEvent('\r');
    require(enter != nil, "Could not create Media Browser Return event");
    [table keyDown:enter];
    require(addedFromBrowser && addedURLs.count == 2 && table.selectedRowIndexes.count == 3 &&
        [addedURLs[0].path isEqualToString:firstPath] && [addedURLs[1].path isEqualToString:secondPath],
        "Return did not import the selected files in visible row order");
    addedURLs = nil;
    addedFromBrowser = NO;
    NSEvent *keypadEnter = keyDownEvent(NSEnterCharacter, NSEventModifierFlagNumericPad);
    require(keypadEnter != nil, "Could not create Media Browser keypad Enter event");
    [table keyDown:keypadEnter];
    require(addedFromBrowser && addedURLs.count == 2 && table.selectedRowIndexes.count == 3 &&
        [addedURLs[0].path isEqualToString:firstPath] && [addedURLs[1].path isEqualToString:secondPath],
        "Keypad Enter did not match Return for a mixed file and folder selection");
    NSTextField *address = findField(largeBrowser.view, @"Media folder path");
    require(address != nil, "Media Browser address unavailable");
    address.stringValue = [NSURL fileURLWithFileSystemRepresentation:empty.c_str()
        isDirectory:YES relativeToURL:nil].path;
    require([address sendAction:address.action to:address.target], "Could not start a new folder listing");
    address.stringValue = @"";
    require([address sendAction:address.action to:address.target], "Could not submit an empty folder");
    const auto recoveryDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (!findButton(largeBrowser.view, @"All files…").enabled)
    {
        require(std::chrono::steady_clock::now() < recoveryDeadline, "Superseded listing left the browser busy");
        pump();
    }
    require(hasLabel(largeBrowser.view, @"Could not open folder") && !address.stringValue.length &&
        table.numberOfRows == 1000 && table.selectedRowIndexes.count == 3,
        "Superseded listing overwrote the empty-path error or changed the current folder");
    NSURL *largeURL = [NSURL fileURLWithFileSystemRepresentation:large.c_str() isDirectory:YES relativeToURL:nil];
    const unichar zero = 0;
    NSString *invalidAddress = [NSString stringWithFormat:@"%@%@suffix", largeURL.path,
        [NSString stringWithCharacters:&zero length:1]];
    address.stringValue = invalidAddress;
    require([address sendAction:address.action to:address.target] &&
        [address.stringValue isEqualToString:invalidAddress] &&
        hasLabel(largeBrowser.view, @"Could not open folder") && table.selectedRowIndexes.count == 3,
        "An address containing NUL was not rejected without changing the listing");
    const auto missingFolder = root / "folder-that-does-not-exist";
    NSString *missingAddress = [NSURL fileURLWithFileSystemRepresentation:missingFolder.c_str()
        isDirectory:YES relativeToURL:nil].path;
    __block NSString *folderFailure = nil;
    largeBrowser.reportFolderError = ^(NSString *detail, BOOL openingInFinder) {
        if (!openingInFinder)
            folderFailure = detail;
    };
    address.stringValue = missingAddress;
    require([address sendAction:address.action to:address.target], "Could not submit a missing folder");
    const auto missingFolderDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (!folderFailure)
    {
        require(std::chrono::steady_clock::now() < missingFolderDeadline, "Missing folder was not reported");
        pump();
    }
    require([address.stringValue isEqualToString:missingAddress] &&
        [address.toolTip hasPrefix:missingAddress] && [address.toolTip containsString:@"F5"] &&
        hasLabel(largeBrowser.view, @"Could not open folder") &&
        findButton(largeBrowser.view, @"All files…").enabled && table.selectedRowIndexes.count == 3,
        "Invalid address replaced the working listing or lost its editable text");
    require([address.accessibilityHelp hasPrefix:@"Could not open folder."] &&
        [address.accessibilityHelp containsString:folderFailure] &&
        [address.accessibilityHelp containsString:@"press Esc"],
        "Media folder error did not expose its cause and recovery command on the address field");
    address.stringValue = [NSURL fileURLWithFileSystemRepresentation:empty.c_str()
        isDirectory:YES relativeToURL:nil].path;
    require([address sendAction:address.action to:address.target], "Could not queue another folder change");
    NSTextView *addressEditor = [[NSTextView alloc] initWithFrame:NSZeroRect];
    addressEditor.string = missingAddress;
    largeBrowser.enabled = NO;
    require(!address.enabled && !table.enabled &&
        ![address.delegate control:address textView:addressEditor doCommandBySelector:@selector(cancelOperation:)] &&
        [addressEditor.string isEqualToString:missingAddress],
        "A stale editor command changed the browser address while disabled");
    largeBrowser.enabled = YES;
    addressEditor.string = largeURL.path;
    require([address.delegate control:address textView:addressEditor doCommandBySelector:@selector(cancelOperation:)],
        "Esc did not cancel an in-flight address change when the editor already showed the original path");
    const auto escapedDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (!hasLabel(largeBrowser.view, @"Showing 1000 of 1002 items"))
    {
        require(std::chrono::steady_clock::now() < escapedDeadline, "Esc did not restore the browser listing");
        pump();
    }
    require([address.stringValue isEqualToString:largeURL.path] &&
        [address.toolTip hasPrefix:largeURL.path] && table.selectedRowIndexes.count == 3 &&
        !address.accessibilityHelp.length,
        "Esc lost the restored address or selection, or left stale accessibility help");
    NSWindow *browserWindow = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 360, 440)
        styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:NO];
    browserWindow.releasedWhenClosed = NO;
    browserWindow.contentView = largeBrowser.view;
    [browserWindow makeKeyAndOrderFront:nil];
    require([browserWindow makeFirstResponder:table], "Could not focus the Media Browser table");
    const auto contextForRow = [&](NSInteger row) {
        [table scrollRowToVisible:row];
        [largeBrowser.view layoutSubtreeIfNeeded];
        const NSRect bounds = [table rectOfRow:row];
        const NSPoint point = [table convertPoint:NSMakePoint(NSMidX(bounds), NSMidY(bounds)) toView:nil];
        NSEvent *click = [NSEvent mouseEventWithType:NSEventTypeRightMouseDown location:point modifierFlags:0
            timestamp:0 windowNumber:browserWindow.windowNumber context:nil eventNumber:0 clickCount:1 pressure:1.0];
        require(click != nil, "Could not create a Media Browser context click");
        return [table menuForEvent:click];
    };
    NSMenu *mixedMenu = contextForRow(0);
    NSMenuItem *addMixed = mixedMenu.itemArray.firstObject;
    [mixedMenu update];
    require(addMixed.enabled && table.selectedRowIndexes.count == 3 &&
        [addMixed.title isEqualToString:@"Add 2 files"],
        "Context click on a selected folder did not preserve the mixed selection and count only files");
    [table deselectRow:0];
    require(contextForRow(0) == nil && table.selectedRowIndexes.count == 1 && table.selectedRow == 0,
        "Context click on an unselected folder did not replace the selection without offering Add");
    [table selectRowIndexes:[NSIndexSet indexSetWithIndex:0] byExtendingSelection:NO];
    [table keyDown:enter];
    const auto childDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (!hasLabel(largeBrowser.view, @"No visible items"))
    {
        require(std::chrono::steady_clock::now() < childDeadline, "Return did not navigate into the selected folder");
        pump();
    }
    require([address.stringValue.lastPathComponent isEqualToString:@"new-folder"] && table.numberOfRows == 0,
        "Browser did not show the empty child folder");
    require(address.currentEditor && browserWindow.firstResponder == address.currentEditor,
        "Opening an empty folder did not move keyboard focus to the path field");
    NSEvent *parent = keyDownEvent(NSUpArrowFunctionKey, NSEventModifierFlagOption);
    require(parent != nil, "Could not create browser parent-folder shortcut");
    [table keyDown:parent];
    const auto parentDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (!hasLabel(largeBrowser.view, @"Showing 1000 of 1002 items"))
    {
        require(std::chrono::steady_clock::now() < parentDeadline, "Option–Up did not return to the parent folder");
        pump();
    }
    require([address.stringValue isEqualToString:largeURL.path] && table.selectedRowIndexes.count == 1 &&
        table.selectedRow == 0, "Returning to the parent did not select the folder just left");
    require([browserWindow makeFirstResponder:table], "Could not refocus the browser before refreshing");
    require(fs::remove(large / "new-folder"), "Could not remove the selected folder fixture");
    [table keyDown:refresh];
    const auto removedSelectionDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (!hasLabel(largeBrowser.view, @"Showing 1000 of 1001 items"))
    {
        require(std::chrono::steady_clock::now() < removedSelectionDeadline, "Browser did not refresh after removal");
        pump();
    }
    require(table.selectedRowIndexes.count == 0 && browserWindow.firstResponder == table &&
        !findButton(largeBrowser.view, @"Add to Queue").enabled,
        "Refreshing after the selected folder disappeared armed a different file or lost table focus");
    [table keyDown:refresh];
    const auto newSelection = [NSIndexSet indexSetWithIndexesInRange:NSMakeRange(1, 2)];
    [table selectRowIndexes:newSelection byExtendingSelection:NO];
    const auto refreshedWithSelectionDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (!hasLabel(largeBrowser.view, @"Showing 1000 of 1001 items"))
    {
        require(std::chrono::steady_clock::now() < refreshedWithSelectionDeadline,
            "Browser did not finish refreshing after the user selected files");
        pump();
    }
    require([table.selectedRowIndexes isEqualToIndexSet:newSelection] &&
        browserWindow.firstResponder == table && findButton(largeBrowser.view, @"Add 2 files").enabled,
        "Refresh discarded the newer user selection or its queue action");
    [table deselectAll:nil];
    require([browserWindow makeFirstResponder:address], "Could not focus the browser address");
    NSText *liveAddress = address.currentEditor;
    require(liveAddress != nil, "Browser address did not acquire a field editor");
    liveAddress.string = @"draft before refresh";
    const auto refreshAddress = [&](NSString *newDraft) {
        require([NSApp sendAction:NSSelectorFromString(@"refresh:") to:largeBrowser from:nil],
            "Could not refresh with an active address editor");
        if (newDraft)
        {
            liveAddress.string = newDraft;
            [liveAddress setSelectedRange:NSMakeRange(1, 0)];
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
        while (!hasLabel(largeBrowser.view, @"Showing 1000 of 1001 items"))
        {
            require(std::chrono::steady_clock::now() < deadline, "Address refresh did not complete");
            pump();
        }
    };
    refreshAddress(nil);
    require([liveAddress.string isEqualToString:largeURL.path], "Refresh did not replace the old address draft");
    refreshAddress(@"newer draft");
    require([liveAddress.string isEqualToString:@"newer draft"] &&
        NSEqualRanges(liveAddress.selectedRange, NSMakeRange(1, 0)) &&
        [[defaults stringForKey:key] isEqualToString:largeURL.path],
        "Refresh lost newer address edits or persisted an unconfirmed path");
    const auto moved = root / "browser-moved-during-refresh";
    fs::rename(large, moved);
    require([NSApp sendAction:NSSelectorFromString(@"refresh:") to:largeBrowser from:nil],
        "Could not refresh after moving the folder");
    liveAddress.string = @"draft during failed refresh";
    [liveAddress setSelectedRange:NSMakeRange(5, 0)];
    const auto failedRefreshDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (!hasLabel(largeBrowser.view, @"Could not open folder"))
    {
        require(std::chrono::steady_clock::now() < failedRefreshDeadline, "Missing folder did not report error");
        pump();
    }
    require([liveAddress.string isEqualToString:@"draft during failed refresh"] &&
        NSEqualRanges(liveAddress.selectedRange, NSMakeRange(5, 0)) &&
        table.selectedRow == -1 && [[defaults stringForKey:key] isEqualToString:largeURL.path],
        "Failed refresh discarded newer edits, selection or the last opened folder");
    fs::rename(moved, large);
    const auto nextFolder = root / "browser-next";
    fs::create_directory(nextFolder);
    for (int i = 0; i < 100; ++i)
        require(bool(std::ofstream(nextFolder / (std::to_string(i) + ".mov"))), "Could not create next browser fixture");
    [browserWindow makeFirstResponder:nil];
    [table scrollRowToVisible:80];
    require(NSMinY(table.visibleRect) > NSMaxY([table rectOfRow:0]), "Browser fixture did not scroll down");
    address.stringValue = [NSURL fileURLWithFileSystemRepresentation:nextFolder.c_str()
        isDirectory:YES relativeToURL:nil].path;
    require([address sendAction:address.action to:address.target], "Could not open another browser folder");
    const auto nextFolderDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (table.numberOfRows != 100)
    {
        require(std::chrono::steady_clock::now() < nextFolderDeadline, "Next browser folder did not open");
        pump();
    }
    require(table.selectedRow == -1 && NSMinY(table.visibleRect) <= NSMinY([table rectOfRow:0]) + 1,
        "A newly opened folder inherited the previous folder's scroll position or selection");
    [largeBrowser invalidate];
    [browserWindow close];

    const auto manyFolders = root / "many-folders";
    const auto lateFolder = manyFolders / "z-last";
    fs::create_directories(lateFolder);
    for (int index = 0; index < 1000; ++index)
        fs::create_directory(manyFolders / ("folder-" + std::to_string(index)));
    MediaImport *lateBrowser = open(lateFolder, @"No visible items");
    NSTableView *lateTable = findTable(lateBrowser.view);
    require(lateTable != nil, "Could not find the late-folder table");
    [lateTable keyDown:parent];
    const auto truncatedParentDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (!hasLabel(lateBrowser.view, @"Showing 1000 of 1001 items"))
    {
        require(std::chrono::steady_clock::now() < truncatedParentDeadline, "Large parent folder did not load");
        pump();
    }
    require(lateTable.numberOfRows == 1000 && lateTable.selectedRow == 999,
        "Truncation omitted the folder we came from");
    NSView *lateCell = [lateTable.delegate tableView:lateTable viewForTableColumn:lateTable.tableColumns[0] row:999];
    require(hasLabel(lateCell, @"z-last"), "Large parent selected the wrong folder");
    [lateBrowser invalidate];
}
}

int main()
{
    @autoreleasepool
    {
        if (![NSBundle.mainBundle.bundleIdentifier isEqualToString:@"org.cineencoder.workspace-smoke"])
        {
            std::fputs("Run the smoke test from its dedicated CMake bundle to isolate preferences.\n", stderr);
            return 1;
        }
        namespace fs = std::filesystem;
        fs::path directory;
        WorkspaceSmokeController *workspace = nil;
        WorkspaceSmokeController *quittingWorkspace = nil;
        WorkspaceSmokeController *savingWorkspace = nil;
        NSUserDefaults *defaults = NSUserDefaults.standardUserDefaults;
        NSString *sectionKey = @"ExportWorkspaceSection";
        id savedSection = [defaults objectForKey:sectionKey];
        NSString *browserKey = @"MediaBrowserFolder";
        id savedBrowser = [defaults objectForKey:browserKey];
        NSArray<NSString *> *exportKeys = @[@"OutputFolder", @"ExportSettingsValuesV1", @"AppliedExportPresetState",
            @"CompactWorkspacePage", @"LibraryWorkspacePage", @"ShowMediaBrowsers",
            @"NSWindow Frame CineEncoderWorkspace"];
        NSMutableDictionary *savedExport = [NSMutableDictionary dictionary];
        for (NSString *key in exportKeys)
            if (id value = [defaults objectForKey:key])
                savedExport[key] = value;
        int result = 0;
        try
        {
            NSApplication *app = NSApplication.sharedApplication;
            [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
            [app finishLaunching];
            const auto originalLanguage = cine::ui::language;
            cine::ui::language = cine::ui::matchLanguage("ru-RU");
            MediaPreview *localizedPreview = [[MediaPreview alloc] init];
            require(hasLabel(localizedPreview.view, @"Выберите источник для предпросмотра") &&
                findButton(localizedPreview.view, @"Воспроизвести", true) &&
                findButton(localizedPreview.view, @"Выключить звук"),
                "The AppKit preview did not apply the Russian locale");
            EncodingLogWindow *localizedLog = [[EncodingLogWindow alloc] init];
            require(hasLabel(localizedLog.contentView, @"Сообщений пока нет.") &&
                findButton(localizedLog.contentView, @"Копировать журнал"),
                "The AppKit encoding log did not apply the Russian locale");
            ExportForm *localizedExport = [[ExportForm alloc] init];
            NSButton *localizedRateControl = findButton(localizedExport.view, @"Управление битрейтом");
            require([localizedRateControl.identifier isEqualToString:@"Rate control"],
                "The AppKit export category did not keep its identifier after translation");
            cine::ui::language = cine::ui::matchLanguage("fr-FR");
            MediaPreview *fallbackPreview = [[MediaPreview alloc] init];
            require(hasLabel(fallbackPreview.view, @"Select a source to preview") &&
                findButton(fallbackPreview.view, @"Mute"), "The AppKit preview did not fall back to English");
            EncodingLogWindow *fallbackLog = [[EncodingLogWindow alloc] init];
            require(hasLabel(fallbackLog.contentView, @"No messages yet.") &&
                findButton(fallbackLog.contentView, @"Copy log"),
                "The AppKit encoding log did not fall back to English");
            cine::ui::language = originalLanguage;
            // Keep Queue visible even when the test window opens in compact mode.
            // The dedicated bundle keeps preferences separate from the app.
            [NSUserDefaults.standardUserDefaults setVolatileDomain:@{@"CompactWorkspacePage": @1}
                forName:NSArgumentDomain];
            [defaults removeObjectForKey:@"NSWindow Frame CineEncoderWorkspace"];
            directory = cine::temporaryDirectory(fs::temp_directory_path());
            const auto broken = directory / "unreadable.y4m";
            require(bool(std::ofstream(broken) << "not a media file"), "Could not write the corrupt fixture");
            // Use the same software H.264 encoder as the GTK integration test,
            // regardless of export settings left by a previous smoke run.
            [defaults removeObjectForKey:@"AppliedExportPresetState"];
            cine::macos::saveExportSettings(cine::EncodingSettings{});
            const auto testLibrary = directory / "SmokePresets.xml";
            cine::EncodingSettings storedPreset;
            storedPreset.quality = 19;
            cine::savePresets(testLibrary.u8string(), {{"Smoke Straße preset", storedPreset.values()}});
            NSURL *libraryURL = [NSURL fileURLWithFileSystemRepresentation:testLibrary.c_str()
                isDirectory:NO relativeToURL:nil];
            require(libraryURL != nil, "Could not isolate the preset library");
            [defaults setVolatileDomain:@{@"CompactWorkspacePage": @0} forName:NSArgumentDomain];
            NSWindow *frameFixture = [[NSWindow alloc] initWithContentRect:NSMakeRect(40, 80, 700, 610)
                styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:YES];
            [frameFixture saveFrameUsingName:@"CineEncoderWorkspace"];
            {
                WorkspaceSmokeController *compactStartup = [[WorkspaceSmokeController alloc]
                    initWithPresetLibraryURL:libraryURL];
                [compactStartup showWindow];
                NSWindow *compactWindow = app.keyWindow;
                // Accessory apps need not become key immediately during a noninteractive smoke run.
                if (!compactWindow.visible)
                    for (NSWindow *candidate in app.windows)
                        if (candidate.visible && [candidate.title isEqualToString:@"Cine Encoder"])
                        {
                            compactWindow = candidate;
                            break;
                        }
                [compactWindow.contentView layoutSubtreeIfNeeded];
                NSSegmentedControl *compactTabs = findWorkspaceNavigation(compactWindow.contentView);
                require(compactTabs && compactTabs.selectedSegment == 0 &&
                    hasLabel(compactWindow.contentView, @"Media Browser") &&
                    hasLabel(compactWindow.contentView, @"Preset Browser") &&
                    findButton(compactWindow.contentView, @"Start Queue"),
                    "Restoring a compact window at launch did not show the saved browser page");
                captureWorkspace(compactWindow, @"00-restored-compact-startup");
                [compactStartup shutdown];
                compactWindow.releasedWhenClosed = NO;
                [compactWindow close];
            }
            [defaults setVolatileDomain:@{@"CompactWorkspacePage": @1} forName:NSArgumentDomain];
            [defaults removeObjectForKey:@"NSWindow Frame CineEncoderWorkspace"];
            workspace = [[WorkspaceSmokeController alloc] initWithPresetLibraryURL:libraryURL];
            [workspace showWindow];
            NSWindow *window = nil;
            for (NSWindow *candidate in app.windows)
                if (candidate.visible && [candidate.title isEqualToString:@"Cine Encoder"])
                {
                    window = candidate;
                    break;
                }
            require(window != nil, "Workspace did not create a window");
            auto requireWorkspaceFillsWindow = [window] {
                for (NSView *view in window.contentView.subviews)
                    if ([view.accessibilityIdentifier isEqualToString:@"WorkspaceLayout"])
                    {
                        const NSRect expected = NSInsetRect(window.contentView.bounds, 8, 8);
                        require(NSEqualRects(view.frame, expected),
                            "Workspace does not fill the window with the expected insets");
                        return;
                    }
                require(false, "Workspace layout is missing");
            };
            requireWorkspaceFillsWindow();
            captureWorkspace(window, @"01-startup");
            QueueTable *table = findQueue(window.contentView);
            require(table && table.numberOfRows == 0 && !table.allowsMultipleSelection,
                "Expected the empty single-selection queue");
            require(!table.usesAlternatingRowBackgroundColors && hasLabel(window.contentView, @"Queue is empty"),
                "The empty queue did not use a continuous background");
            NSTextField *emptyHint = findField(window.contentView, @"Drop files from the Media Browser or Finder.");
            NSClipView *queueViewport = table.enclosingScrollView.contentView;
            NSView *emptyOverlay = emptyHint.superview;
            require(emptyOverlay && queueViewport, "Missing empty queue overlay or row viewport");
            [window.contentView layoutSubtreeIfNeeded];
            NSRect viewportFrame = [window.contentView convertRect:queueViewport.bounds fromView:queueViewport];
            NSRect overlayFrame = [window.contentView convertRect:emptyOverlay.bounds fromView:emptyOverlay];
            require(std::abs(NSMidY(overlayFrame) - NSMidY(viewportFrame)) < 8,
                "Empty queue message was not centered in the row viewport below the header");
            require([[table.tableColumns valueForKey:@"title"] isEqual:@[@"Source", @"Status"]],
                "Unexpected queue columns");
            const NSInteger emptyCopyOutputIndex = [table.menu indexOfItemWithTarget:workspace
                andAction:NSSelectorFromString(@"copyOutputPath:")];
            require(emptyCopyOutputIndex >= 0, "Queue menu is missing the output path command");
            NSMenuItem *emptyCopyOutput = [table.menu itemAtIndex:emptyCopyOutputIndex];
            require(![(id<NSMenuItemValidation>)workspace validateMenuItem:emptyCopyOutput] &&
                [emptyCopyOutput.title isEqualToString:@"Copy planned output path"],
                "A queue with no selection did not reset its disabled output command to the GTK label");
            NSButton *remove = findButton(window.contentView, @"Remove");
            require(remove && !remove.enabled, "Remove must be disabled for an empty queue");
            NSMenu *editMenu = [NSApp.mainMenu itemWithTitle:@"Edit"].submenu;
            verifyOutputNamingDialog(workspace);
            NSMenuItem *removeSourceItem = [editMenu itemWithTitle:@"Remove Source"];
            require(removeSourceItem.action == NSSelectorFromString(@"removeSource:") &&
                removeSourceItem.keyEquivalent.length == 0 &&
                ![(id<NSMenuItemValidation>)workspace validateMenuItem:removeSourceItem],
                "Edit > Remove Source did not mirror GTK placement or native contextual Delete handling");
            NSButton *start = findButton(window.contentView, @"Start Queue");
            require(start && !start.enabled && !start.bezelColor &&
                [start.toolTip isEqualToString:@"Add files to start the queue."],
                "Empty queue lacks its disabled Start Queue appearance or explanation");
            NSTextField *queueStatus = findField(window.contentView, @"Queue status");
            require([queueStatus.stringValue isEqualToString:@"Ready"],
                "The queue status bar did not start in the GTK Ready state");
            NSView *inspectorAncestor = findPreviewTimeline(window.contentView);
            while (inspectorAncestor && ![inspectorAncestor isKindOfClass:NSTabView.class])
                inspectorAncestor = inspectorAncestor.superview;
            NSTabView *inspectorTabs = (NSTabView *)inspectorAncestor;
            require([[inspectorTabs.tabViewItems valueForKey:@"label"]
                isEqual:@[@"Preview", @"Source", @"Source Range", @"Log"]],
                "Inspector tabs did not use the GTK labels and ordering");
            NSSegmentedControl *inspectorNavigation = nil;
            for (NSView *view in inspectorTabs.superview.subviews)
                if ([view isKindOfClass:NSSegmentedControl.class])
                    inspectorNavigation = (NSSegmentedControl *)view;
            require(inspectorTabs.tabViewType == NSNoTabsNoBorder && inspectorNavigation.segmentCount == 4 &&
                [[inspectorNavigation labelForSegment:3] isEqualToString:@"Log"] &&
                inspectorNavigation.selectedSegment == 0,
                "Inspector pages did not use the borderless selector");
            inspectorNavigation.selectedSegment = 3;
            [inspectorNavigation sendAction:inspectorNavigation.action to:inspectorNavigation.target];
            require([inspectorTabs.selectedTabViewItem.identifier isEqual:@"log"],
                "The borderless selector did not open Log");
            [inspectorTabs selectTabViewItemAtIndex:0];
            require(inspectorNavigation.selectedSegment == 0,
                "Programmatic navigation did not update the borderless selector");
            NSView *previewSurface = findPreviewSurface(inspectorTabs);
            NSSlider *previewTimeline = findPreviewTimeline(inspectorTabs);
            require(previewSurface && previewTimeline, "The Preview tab did not install its surface and controls");
            const NSRect originalWindowFrame = window.frame;
            const CGFloat originalPreviewHeight = NSHeight(previewSurface.bounds);
            [window setContentSize:NSMakeSize(NSWidth(window.contentView.bounds),
                NSHeight(window.contentView.bounds) + 120)];
            [window.contentView layoutSubtreeIfNeeded];
            require(NSHeight(previewSurface.bounds) > originalPreviewHeight + 20,
                "The preview did not use the extra vertical space");
            [window setFrame:originalWindowFrame display:NO];
            [window.contentView layoutSubtreeIfNeeded];

            NSView *listAncestor = table;
            while (listAncestor && ![listAncestor isKindOfClass:QueueDropContainer.class])
                listAncestor = listAncestor.superview;
            NSView *queueSplitAncestor = listAncestor;
            while (queueSplitAncestor && ![queueSplitAncestor isKindOfClass:NSSplitView.class])
                queueSplitAncestor = queueSplitAncestor.superview;
            NSSplitView *emptyQueueSplit = (NSSplitView *)queueSplitAncestor;
            NSButton *emptyAdd = findButton(listAncestor, @"Add Files…");
            NSTextField *emptyOutput = findField(window.contentView, @"Output folder");
            require(emptyQueueSplit && emptyAdd && emptyOutput, "Could not locate the empty queue layout");
            const CGFloat initialQueueHeight = NSHeight(emptyQueueSplit.subviews.firstObject.frame);
            const CGFloat startupMin = [emptyQueueSplit minPossiblePositionOfDividerAtIndex:0];
            const CGFloat startupMax = [emptyQueueSplit maxPossiblePositionOfDividerAtIndex:0];
            require(startupMin <= startupMax, "The initial Queue/Preview divider has invalid limits");
            const CGFloat startupDivider = std::clamp<CGFloat>(NSHeight(emptyQueueSplit.bounds) * 0.46,
                startupMin, startupMax);
            require(std::abs(initialQueueHeight - startupDivider) < 2,
                "The initial queue divider did not reserve the default space for Preview");
            [emptyQueueSplit setPosition:[emptyQueueSplit minPossiblePositionOfDividerAtIndex:0] ofDividerAtIndex:0];
            [window.contentView layoutSubtreeIfNeeded];
            const NSRect addInList = [listAncestor convertRect:emptyAdd.bounds fromView:emptyAdd];
            const NSRect outputInList = [listAncestor convertRect:emptyOutput.bounds fromView:emptyOutput];
            require(!NSIsEmptyRect(addInList) && NSContainsRect(NSInsetRect(listAncestor.bounds, -1, -1), addInList) &&
                !NSIntersectsRect(addInList, outputInList),
                "Lowering the divider clipped the empty Add Files button or overlapped Output folder");
            [emptyQueueSplit setPosition:initialQueueHeight ofDividerAtIndex:0];
            [window.contentView layoutSubtreeIfNeeded];

            NSURL *url = [NSURL fileURLWithFileSystemRepresentation:broken.c_str() isDirectory:NO relativeToURL:nil];
            const auto missing = directory / "missing.y4m";
            NSURL *missingURL = [NSURL fileURLWithFileSystemRepresentation:missing.c_str() isDirectory:NO relativeToURL:nil];
            require([workspace openMediaURLs:@[url, missingURL, url]], "Import did not accept an existing file");
            require(table.numberOfRows == 1 && table.selectedRow == 0,
                "Duplicate or unavailable source was inserted, or first insert did not select the row");
            require(table.usesAlternatingRowBackgroundColors && !hasLabel(window.contentView, @"Queue is empty"),
                "The first import did not replace the empty queue's presentation");
            require(!start.enabled && [start.toolTip isEqualToString:@"Inspecting sources…"],
                "Start Queue did not explain the pending inspection");
            NSString *importSummary = @"Added 1 file · Skipped 1 file already in the queue · 1 file unavailable";
            require(hasLabel(window.contentView, importSummary),
                "Mixed import did not distinguish the duplicate from the unavailable input");

            const NSSize compactMinimum = window.contentMinSize;
            const NSSize compactFrameSize = [window frameRectForContentRect:
                NSMakeRect(0, 0, compactMinimum.width, compactMinimum.height)].size;
            const NSSize proposedCompactFrame = [window.delegate windowWillResize:window toSize:compactFrameSize];
            require(NSEqualSizes(proposedCompactFrame, compactFrameSize),
                "The resize delegate clamped the compact frame");
            NSSegmentedControl *proposedNavigation = findWorkspaceNavigation(window.contentView);
            require(proposedNavigation && !proposedNavigation.hidden,
                "The resize delegate did not switch to compact before applying the frame");
            [window setContentSize:compactMinimum];
            [window.contentView layoutSubtreeIfNeeded];
            requireWorkspaceFillsWindow();
            NSSegmentedControl *navigation = findWorkspaceNavigation(window.contentView);
            require(navigation && !navigation.hidden && NSWidth(window.contentView.bounds) <= 621 &&
                NSHeight(window.contentView.bounds) <= 541, "The window could not reach its compact minimum");
            for (NSInteger page : {0, 2, 1})
            {
                navigation.selectedSegment = page;
                require([navigation sendAction:navigation.action to:navigation.target],
                    "Compact navigation did not dispatch its action");
                [window.contentView layoutSubtreeIfNeeded];
                captureWorkspace(window, @[@"02-compact-browsers", @"03-compact-queue", @"04-compact-export"][page]);
                require((findQueue(window.contentView) != nil) == (page == 1),
                    "Queue visibility does not follow compact navigation");
                if (page == 1)
                {
                    NSButton *moveDown = findButton(window.contentView, @"Move down (⌘↓)", true);
                    require(moveDown && NSWidth(moveDown.frame) <= moveDown.intrinsicContentSize.width + 1,
                        "Move Down stretches to fill the compact queue toolbar");
                }
                require(findButton(window.contentView, @"Start Queue") &&
                    findButton(window.contentView, @"Pause") && findButton(window.contentView, @"Stop"),
                    "Compact page hides global encoding controls");
                const NSRect navFrame = [window.contentView convertRect:navigation.bounds fromView:navigation];
                const NSRect stopFrame = [window.contentView convertRect:
                    findButton(window.contentView, @"Stop").bounds fromView:findButton(window.contentView, @"Stop")];
                const CGFloat topInset = window.contentView.flipped ? NSMinY(navFrame) :
                    NSMaxY(window.contentView.bounds) - NSMaxY(navFrame);
                require(topInset >= 0 && topInset < 28 && std::abs(NSMidY(navFrame) - NSMidY(stopFrame)) < 2 &&
                    NSMaxX(navFrame) <= NSMinX(stopFrame), "Compact navigation and run controls are not in one top row");
                require(hasLabel(window.contentView, importSummary), "Compact page hides global status");
            }
            require(table.selectedRow == 0, "Compact navigation lost the queue selection");
            const SEL searchPresets = NSSelectorFromString(@"focusPresets:");
            require([NSApp sendAction:searchPresets to:workspace from:nil] && navigation.selectedSegment == 0,
                "Search Presets did not reveal the library");
            NSTextField *searchField = findField(window.contentView, @"Search presets");
            require(searchField != nil, "Search Presets field is unavailable");
            [window makeFirstResponder:nil];
            searchField.stringValue = @"previous query";
            require([NSApp sendAction:searchPresets to:workspace from:nil], "Search Presets did not dispatch");
            NSTextView *searchEditor = (NSTextView *)searchField.currentEditor;
            require(searchEditor && [searchEditor.string isEqualToString:@"previous query"] &&
                NSEqualRanges(searchEditor.selectedRange, NSMakeRange(0, searchEditor.string.length)),
                "Search Presets did not select the existing query");
            navigation.selectedSegment = 1;
            require([navigation sendAction:navigation.action to:navigation.target], "Could not leave the search pane");
            [window setContentSize:NSMakeSize(1099, 610)];
            [window.contentView layoutSubtreeIfNeeded];
            require(!navigation.hidden, "The compact controls disappeared below the GTK workspace breakpoint");
            NSTableColumn *queueSourceColumn = table.tableColumns[0];
            NSTableColumn *queueStatusColumn = table.tableColumns[1];
            const CGFloat compactSourceWidth = queueSourceColumn.width;
            const CGFloat compactStatusWidth = queueStatusColumn.width;
            require([window makeFirstResponder:navigation], "Could not focus the compact page selector before widening");
            [window setContentSize:NSMakeSize(1101, 610)];
            [window.contentView layoutSubtreeIfNeeded];
            require(navigation.hidden && window.firstResponder == table,
                "Widening did not hide the compact selector and move focus to the selected Queue pane");
            [window setContentSize:NSMakeSize(1150, 610)];
            [window.contentView layoutSubtreeIfNeeded];
            require((queueSourceColumn.resizingMask & NSTableColumnUserResizingMask) &&
                (queueStatusColumn.resizingMask & NSTableColumnUserResizingMask) &&
                std::abs(queueStatusColumn.width - compactStatusWidth) < 1 &&
                queueSourceColumn.width < compactSourceWidth,
                "Changing the queue viewport did not preserve Status while resizing Source");
            captureWorkspace(window, @"05-wide");
            NSTableView *wideMedia = findTable(window.contentView, @"Media files and folders");
            NSTableView *widePresets = findTable(window.contentView, @"System and user presets");
            require(wideMedia.window == window && widePresets.window == window &&
                !NSIsEmptyRect(wideMedia.enclosingScrollView.visibleRect) &&
                !NSIsEmptyRect(widePresets.enclosingScrollView.visibleRect),
                "Wide workspace did not show both browsers at once");
            NSView *splitAncestor = wideMedia.superview;
            while (splitAncestor && ![splitAncestor isKindOfClass:NSSplitView.class])
                splitAncestor = splitAncestor.superview;
            NSSplitView *browserSplit = (NSSplitView *)splitAncestor;
            require(browserSplit.subviews.count == 2, "Could not locate the browser divider");
            NSView *inspectorPanel = emptyQueueSplit.subviews.lastObject;
            require([inspectorPanel.accessibilityIdentifier isEqualToString:@"WorkspaceInspectorPanel"] &&
                std::abs(NSMinY([inspectorPanel convertRect:inspectorPanel.bounds toView:nil]) -
                    NSMinY([browserSplit convertRect:browserSplit.bounds toView:nil])) < 1,
                "Preview panel bottom did not align with the browser column");
            CineWorkspaceDivider *libraryHandle = findWorkspaceDivider(window.contentView, @"WorkspaceLibraryDivider");
            CineWorkspaceDivider *exportHandle = findWorkspaceDivider(window.contentView, @"WorkspaceExportDivider");
            require(libraryHandle && exportHandle && browserSplit.dividerThickness > 1 &&
                std::abs(NSWidth(libraryHandle.frame) - browserSplit.dividerThickness) < 1 &&
                std::abs(NSWidth(exportHandle.frame) - browserSplit.dividerThickness) < 1,
                "Workspace handles do not share the native thick divider width");
            const CGFloat originalLibraryWidth = NSWidth(browserSplit.frame);
            const CGFloat originalExportX = NSMinX(exportHandle.frame);
            require([libraryHandle.accessibilityRole isEqualToString:NSAccessibilitySplitterRole] &&
                [window makeFirstResponder:libraryHandle], "The library divider is not keyboard-accessible");
            const double originalAccessiblePosition = [libraryHandle.accessibilityValue doubleValue];
            [libraryHandle keyDown:keyDownEvent(NSRightArrowFunctionKey)];
            require(NSWidth(browserSplit.frame) > originalLibraryWidth + 5 &&
                [libraryHandle.accessibilityValue doubleValue] > originalAccessiblePosition + 5,
                "Right Arrow did not resize the focused divider or update its accessibility value");
            require([libraryHandle accessibilityPerformDecrement] &&
                std::abs(NSWidth(browserSplit.frame) - originalLibraryWidth) < 1,
                "Accessibility decrement did not restore the library width");
            const NSSize wideDividerSize = window.contentView.bounds.size;
            require([window makeFirstResponder:exportHandle],
                "Could not focus the Export Settings divider before compact resize");
            [window setContentSize:NSMakeSize(700, wideDividerSize.height)];
            [window.contentView layoutSubtreeIfNeeded];
            require(!navigation.hidden && navigation.selectedSegment == 2 &&
                window.firstResponder == navigation,
                "Hiding the focused export divider did not select and focus compact navigation");
            [window setContentSize:wideDividerSize];
            [window.contentView layoutSubtreeIfNeeded];
            NSResponder *wideExportFocus = window.firstResponder;
            require(navigation.hidden && [wideExportFocus isKindOfClass:NSButton.class] &&
                ((NSButton *)wideExportFocus).state == NSControlStateValueOn,
                "Widening from the compact Export Settings page did not focus its selected category");
            require([window makeFirstResponder:table], "Could not return focus to the queue after divider resize");
            const auto mouse = [&](NSEventType type, NSPoint location) {
                NSEvent *event = [NSEvent mouseEventWithType:type location:location modifierFlags:0
                    timestamp:0 windowNumber:window.windowNumber context:nil eventNumber:1 clickCount:1 pressure:1.0];
                require(event != nil, "Could not create workspace divider mouse event");
                return event;
            };
            const auto grab = [](CineWorkspaceDivider *handle) {
                return [handle convertPoint:NSMakePoint(NSMinX(handle.bounds) + 1, NSMidY(handle.bounds)) toView:nil];
            };
            const NSPoint libraryGrab = grab(libraryHandle);
            [libraryHandle mouseDown:mouse(NSEventTypeLeftMouseDown, libraryGrab)];
            [libraryHandle mouseDragged:mouse(NSEventTypeLeftMouseDragged, libraryGrab)];
            require(std::abs(NSWidth(browserSplit.frame) - originalLibraryWidth) < 1,
                "Grabbing the divider off center moved it without pointer motion");
            const NSPoint libraryTarget = NSMakePoint(libraryGrab.x + 60, libraryGrab.y);
            [libraryHandle mouseDragged:mouse(NSEventTypeLeftMouseDragged, libraryTarget)];
            [libraryHandle mouseUp:mouse(NSEventTypeLeftMouseUp, libraryTarget)];
            const NSPoint exportGrab = grab(exportHandle);
            const NSPoint exportTarget = NSMakePoint(exportGrab.x - 60, exportGrab.y);
            [exportHandle mouseDown:mouse(NSEventTypeLeftMouseDown, exportGrab)];
            [exportHandle mouseDragged:mouse(NSEventTypeLeftMouseDragged, exportTarget)];
            [exportHandle mouseUp:mouse(NSEventTypeLeftMouseUp, exportTarget)];
            require(NSWidth(browserSplit.frame) > originalLibraryWidth + 5 &&
                NSMinX(exportHandle.frame) < originalExportX - 5,
                "Dragging the vertical divider did not resize its side pane");
            const auto exportWidth = [&]() {
                return NSMaxX(exportHandle.superview.bounds) - NSMaxX(exportHandle.frame);
            };
            const CGFloat userLibraryWidth = NSWidth(browserSplit.frame);
            const CGFloat userExportWidth = exportWidth();
            [window setContentSize:NSMakeSize(1101, 610)];
            [window.contentView layoutSubtreeIfNeeded];
            const CGFloat roomForExport = exportWidth();
            require(navigation.hidden && NSWidth(browserSplit.frame) >= 199 && roomForExport >= 224 &&
                NSMinX(exportHandle.frame) - NSMaxX(libraryHandle.frame) >= 459,
                "Narrowing the wide layout squeezed a panel below its usable width");
            require(roomForExport < userExportWidth - 5 &&
                std::abs(NSWidth(browserSplit.frame) - userLibraryWidth) < 1,
                "When the queue reached its minimum, the wrong side pane yielded");
            [window setContentSize:NSMakeSize(1150, 610)];
            [window.contentView layoutSubtreeIfNeeded];
            require(std::abs(exportWidth() - userExportWidth) < 1 &&
                std::abs(NSWidth(browserSplit.frame) - userLibraryWidth) < 1,
                "Expanding the window did not restore the user-adjusted widths");
            const auto dividerMin = [browserSplit minPossiblePositionOfDividerAtIndex:0];
            const auto dividerMax = [browserSplit maxPossiblePositionOfDividerAtIndex:0];
            require(dividerMax - dividerMin > 20, "Browser divider cannot be moved");
            require(std::abs(NSHeight(browserSplit.subviews.firstObject.frame) /
                NSHeight(browserSplit.bounds) - 0.49) < 0.03,
                "Media Browser did not receive approximately half the initial browser column");
            [browserSplit setPosition:dividerMin + (dividerMax - dividerMin) * 0.7 ofDividerAtIndex:0];
            [window.contentView layoutSubtreeIfNeeded];
            const auto browserFraction = [&]() {
                return NSHeight(browserSplit.subviews.firstObject.frame) / NSHeight(browserSplit.bounds);
            };
            const auto wideFraction = browserFraction();
            const auto startCenter = [start convertPoint:NSMakePoint(NSMidX(start.bounds), NSMidY(start.bounds))
                toView:window.contentView];
            const auto removeCenter = [remove convertPoint:NSMakePoint(NSMidX(remove.bounds), NSMidY(remove.bounds))
                toView:window.contentView];
            require(std::abs(startCenter.y - removeCenter.y) < 2 && startCenter.x > removeCenter.x,
                "Wide workspace did not place run controls in the queue toolbar");
            require(navigation.hidden && [window makeFirstResponder:searchField] && searchField.currentEditor,
                "Could not edit preset search in the wide layout");
            NSText *wideSearchEditor = searchField.currentEditor;
            wideSearchEditor.string = @"query during resize";
            [window setContentSize:NSMakeSize(700, 610)];
            [window.contentView layoutSubtreeIfNeeded];
            require(!navigation.hidden && navigation.selectedSegment == 0 &&
                window.firstResponder == wideSearchEditor && searchField.currentEditor == wideSearchEditor &&
                !NSIsEmptyRect(wideMedia.enclosingScrollView.visibleRect) &&
                !NSIsEmptyRect(widePresets.enclosingScrollView.visibleRect) &&
                [wideSearchEditor.string isEqualToString:@"query during resize"] && table.selectedRow == 0,
                "The compact browser page did not preserve both lists, the editor and the selected job");
            require(!findWorkspaceDivider(window.contentView, @"WorkspaceLibraryDivider") &&
                !findWorkspaceDivider(window.contentView, @"WorkspaceExportDivider"),
                "Compact mode retained wide workspace dividers");
            [window setContentSize:NSMakeSize(1150, 610)];
            [window.contentView layoutSubtreeIfNeeded];
            require(navigation.hidden && std::abs(browserFraction() - wideFraction) < 0.015 &&
                !NSIsEmptyRect(wideMedia.enclosingScrollView.visibleRect),
                "Widening the window did not restore the adjusted browser divider");
            const SEL toggleBrowsers = NSSelectorFromString(@"toggleMediaBrowsers:");
            NSMenuItem *browserVisibilityItem = [[NSApp.mainMenu itemWithTitle:@"Window"].submenu
                itemWithTitle:@"Show Media and Preset Browsers"];
            id<NSMenuItemValidation> browserMenuValidator = (id<NSMenuItemValidation>)workspace;
            require(browserVisibilityItem && [browserMenuValidator validateMenuItem:browserVisibilityItem] &&
                browserVisibilityItem.state == NSControlStateValueOn, "The visible browsers were not checked in Window");
            require([NSApp sendAction:toggleBrowsers to:workspace from:nil] &&
                (!wideMedia.window || wideMedia.isHiddenOrHasHiddenAncestor) && window.firstResponder == table &&
                [browserMenuValidator validateMenuItem:browserVisibilityItem] &&
                browserVisibilityItem.state == NSControlStateValueOff,
                "Hiding the wide browsers did not move focus to Queue and clear the Window menu check");
            [window setContentSize:NSMakeSize(1150, 700)];
            [window.contentView layoutSubtreeIfNeeded];
            require([NSApp sendAction:toggleBrowsers to:workspace from:nil],
                "Could not show the browsers after resizing the window");
            [window.contentView layoutSubtreeIfNeeded];
            require(wideMedia.window == window && !wideMedia.isHiddenOrHasHiddenAncestor &&
                std::abs(browserFraction() - wideFraction) < 0.015,
                "Hiding and reopening the browsers lost the adjusted divider");
            require(window.firstResponder == table && table.selectedRow == 0,
                "Showing the wide browser column stole focus or changed the selection in Queue");
            [window setContentSize:NSMakeSize(1150, 610)];
            [window.contentView layoutSubtreeIfNeeded];
            require([NSApp sendAction:NSSelectorFromString(@"toggleMediaBrowsers:") to:workspace from:nil],
                "Could not hide browsers before Reset Workspace");
            [window.contentView layoutSubtreeIfNeeded];
            require(!wideMedia.window || [wideMedia isHiddenOrHasHiddenAncestor],
                "Wide workspace did not hide its browser column");
            require([NSApp sendAction:NSSelectorFromString(@"focusExport:") to:workspace from:nil] &&
                window.firstResponder != table, "Could not focus Export Settings before resetting the layout");
            NSResponder *focusBeforeReset = window.firstResponder;
            const auto settingsBeforeReset = cine::macos::loadExportSettings();
            require([NSApp sendAction:NSSelectorFromString(@"resetWorkspace:") to:workspace from:nil],
                "Could not reset the wide workspace");
            [window.contentView layoutSubtreeIfNeeded];
            NSSlider *resetTimeline = findPreviewTimeline(window.contentView);
            require(!NSIsEmptyRect(wideMedia.enclosingScrollView.visibleRect) &&
                !NSIsEmptyRect(widePresets.enclosingScrollView.visibleRect) &&
                std::abs(browserFraction() - 0.49) < 0.015 && table.selectedRow == 0 &&
                resetTimeline.window == window && ![resetTimeline isHiddenOrHasHiddenAncestor] &&
                window.firstResponder == focusBeforeReset,
                "Reset Workspace did not show both browsers, reset the divider and select Preview");
            const auto settingsAfterReset = cine::macos::loadExportSettings();
            require(settingsAfterReset.values() == settingsBeforeReset.values() &&
                settingsAfterReset.outputDirectory == settingsBeforeReset.outputDirectory,
                "Reset Workspace altered the encoding settings or the output folder");
            NSView *queueAncestor = table.superview;
            while (queueAncestor && ![queueAncestor isKindOfClass:NSSplitView.class])
                queueAncestor = queueAncestor.superview;
            NSSplitView *centerSplit = (NSSplitView *)queueAncestor;
            NSTextField *destinationField = findField(window.contentView, @"Output folder");
            require(centerSplit.subviews.count == 2 && destinationField.window == window,
                "Queue or Output Folder is missing from the center split");
            require(std::abs(centerSplit.dividerThickness - browserSplit.dividerThickness) < 1,
                "The horizontal dividers have inconsistent thickness");
            NSView *upperQueue = centerSplit.subviews.firstObject;
            const CGFloat originalDivider = NSHeight(upperQueue.frame);
            const NSSize originalSplitWindowSize = window.contentView.bounds.size;
            const CGFloat beforeSplitResize = NSHeight(centerSplit.bounds);
            [window setContentSize:NSMakeSize(originalSplitWindowSize.width, originalSplitWindowSize.height + 80)];
            [window.contentView layoutSubtreeIfNeeded];
            const CGFloat splitGrowth = NSHeight(centerSplit.bounds) - beforeSplitResize;
            const CGFloat queueGrowth = NSHeight(upperQueue.frame) - originalDivider;
            require(splitGrowth > 50 && queueGrowth > 10 && splitGrowth - queueGrowth > 10,
                "Resizing the window did not share extra height between Queue and Preview");
            [window setContentSize:originalSplitWindowSize];
            [window.contentView layoutSubtreeIfNeeded];
            const CGFloat minimum = [centerSplit minPossiblePositionOfDividerAtIndex:0];
            const CGFloat maximum = [centerSplit maxPossiblePositionOfDividerAtIndex:0];
            require(maximum - minimum >= 30, "Queue divider has no room to move");
            require(minimum >= 214 && maximum <= NSHeight(centerSplit.bounds) - centerSplit.dividerThickness - 164,
                "The divider did not preserve the minimum heights of Queue and Preview");
            const NSRect drawnDivider = NSMakeRect(0, minimum, NSWidth(centerSplit.bounds), centerSplit.dividerThickness);
            const NSRect centralGrabber = NSMakeRect(NSMidX(drawnDivider) - 4, minimum, 8, NSHeight(drawnDivider));
            require(NSEqualRects([centerSplit.delegate splitView:centerSplit effectiveRect:centralGrabber
                forDrawnRect:drawnDivider ofDividerAtIndex:0], drawnDivider),
                "The Queue/Preview separator was not grabbable across its width");
            const auto currentFooterInset = [&]() {
                const NSRect field = [upperQueue convertRect:destinationField.bounds fromView:destinationField];
                return upperQueue.flipped ? NSMaxY(upperQueue.bounds) - NSMaxY(field) : NSMinY(field);
            };
            [centerSplit setPosition:minimum + 5 ofDividerAtIndex:0];
            [window.contentView layoutSubtreeIfNeeded];
            const CGFloat initialInset = currentFooterInset();
            const CGFloat initialListHeight = NSHeight(table.enclosingScrollView.frame);
            const CGFloat initialPaneHeight = NSHeight(upperQueue.frame);
            const CGFloat gapY = std::min(NSMaxY(upperQueue.frame), NSMaxY(centerSplit.subviews.lastObject.frame));
            const NSPoint grabInSplit = NSMakePoint(NSMinX(centerSplit.bounds) + 12,
                gapY + centerSplit.dividerThickness / 2);
            const NSPoint grabInWindow = [centerSplit convertPoint:grabInSplit toView:nil];
            const NSPoint targetInWindow = [centerSplit convertPoint:NSMakePoint(grabInSplit.x,
                grabInSplit.y + (centerSplit.flipped ? 20 : -20)) toView:nil];
            const NSPoint grabForHitTest = [centerSplit convertPoint:grabInSplit toView:window.contentView.superview];
            require([window.contentView hitTest:grabForHitTest] == centerSplit,
                "Another view covers the Queue/Preview divider near its edge");
            // NSSplitView tracks inside mouseDown. Queue the remaining
            // events first so the native tracking loop can consume them.
            [app postEvent:mouse(NSEventTypeLeftMouseUp, targetInWindow) atStart:YES];
            [app postEvent:mouse(NSEventTypeLeftMouseDragged, targetInWindow) atStart:YES];
            [window sendEvent:mouse(NSEventTypeLeftMouseDown, grabInWindow)];
            [window.contentView layoutSubtreeIfNeeded];
            const CGFloat paneGrowth = NSHeight(upperQueue.frame) - initialPaneHeight;
            require(paneGrowth >= 15 && std::abs(currentFooterInset() - initialInset) < 2 &&
                std::abs(NSHeight(table.enclosingScrollView.frame) - initialListHeight - paneGrowth) < 2,
                "Queue divider growth was not assigned to the table or displaced the output footer");
            [centerSplit setPosition:originalDivider ofDividerAtIndex:0];
            require([window makeFirstResponder:searchField], "Could not return to preset search after reset");
            [window setContentSize:NSMakeSize(700, 610)];
            [window.contentView layoutSubtreeIfNeeded];
            [window makeFirstResponder:nil];
            searchField.stringValue = @"cine-parity-no-such-preset-5814";
            [NSNotificationCenter.defaultCenter postNotificationName:NSControlTextDidChangeNotification object:searchField];
            require(hasLabel(window.contentView, @"No presets match your search."),
                "Preset Browser did not show its empty result state");
            NSButton *clearSearch = findButton(window.contentView, @"Clear Search");
            require(clearSearch.enabled, "Empty preset results have no Clear Search action");
            [clearSearch performClick:nil];
            require(!searchField.stringValue.length && searchField.currentEditor &&
                !hasLabel(window.contentView, @"No presets match your search."),
                "Clear Search did not restore the library and focus the search field");
            [window makeFirstResponder:nil];
            searchField.stringValue = @"cine-parity-no-such-preset-5814";
            [NSNotificationCenter.defaultCenter postNotificationName:NSControlTextDidChangeNotification object:searchField];
            require(hasLabel(window.contentView, @"No presets match your search."),
                "Preset search did not show its empty result state before native clear");
            searchField.stringValue = @"";
            require([searchField sendAction:searchField.action to:searchField.target] &&
                !hasLabel(window.contentView, @"No presets match your search."),
                "A native clear action without a text-change notification did not reset the preset list");
            const auto presetLoadDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (!findButton(window.contentView, @"Save").enabled)
            {
                require(std::chrono::steady_clock::now() < presetLoadDeadline, "Isolated preset library did not load");
                pump();
            }
            const auto initialSettings = cine::macos::loadExportSettings();
            if (initialSettings.values() == cine::EncodingSettings{}.values() &&
                cine::codecUnavailableReason(initialSettings.codec).empty())
            {
                const auto initialID = "system:" + cine::codecs().at(initialSettings.codec).name;
                require([[defaults dictionaryForKey:@"AppliedExportPresetState"][@"id"]
                    isEqualToString:[NSString stringWithUTF8String:initialID.c_str()]],
                    "Untouched settings did not identify the default system preset");
            }
            require([window makeFirstResponder:searchField] && searchField.currentEditor,
                "Preset search did not open its field editor");
            searchField.currentEditor.string = @"PRESET STRAS SMOKE";
            require([searchField sendAction:searchField.action to:searchField.target] &&
                cine::macos::loadExportSettings().quality == 19,
                "Activating a unique live search draft did not apply the stored preset");
            [window makeFirstResponder:nil];
            NSDictionary *appliedPreset = [defaults dictionaryForKey:@"AppliedExportPresetState"];
            require([appliedPreset[@"id"] isEqual:@"user:Smoke Straße preset"],
                "Preset activation did not persist its applied identity");
            NSOutlineView *presetOutline = (NSOutlineView *)findTable(window.contentView, @"System and user presets");
            require([presetOutline isKindOfClass:NSOutlineView.class], "Preset result outline is missing");
            for (NSString *blank in @[@"", @"   "])
            {
                searchField.stringValue = blank;
                [NSNotificationCenter.defaultCenter postNotificationName:NSControlTextDidChangeNotification object:searchField];
                const NSInteger row = presetOutline.selectedRow;
                require(row >= 0, "Clearing the filter did not retain the applied preset");
                id item = [presetOutline itemAtRow:row];
                require([searchField sendAction:searchField.action to:searchField.target] &&
                    presetOutline.selectedRow == row && [presetOutline itemAtRow:row] == item &&
                    [appliedPreset isEqual:[defaults dictionaryForKey:@"AppliedExportPresetState"]],
                    "Enter with a blank search rebuilt the preset list or changed the applied preset");
            }
            navigation.selectedSegment = 1;
            require([navigation sendAction:navigation.action to:navigation.target],
                "Could not return to Queue after opening preset search");
            for (unichar key : {unichar('\r'), unichar(NSEnterCharacter)})
            {
                NSEvent *activate = keyDownEvent(key);
                require(activate != nil, "Could not create queue activation key");
                [table keyDown:activate];
                require(navigation.selectedSegment == 2 && findQueue(window.contentView) == nil &&
                    table.selectedRow == 0, "Queue activation did not reveal Export Settings");
                navigation.selectedSegment = 1;
                require([navigation sendAction:navigation.action to:navigation.target],
                    "Could not return to Queue after row activation");
            }

            // Unlike GTK's lexical path comparison, the shared Queue resolves file identity.
            require([workspace selectedEntry] != nullptr, "No original source for the alias import check");
            const auto originalImportPath = [workspace selectedEntry]->path;
            const auto alias = directory / "hard-link.y4m";
            fs::create_hard_link(broken, alias);
            NSURL *aliasURL = [NSURL fileURLWithFileSystemRepresentation:alias.c_str() isDirectory:NO relativeToURL:nil];
            require(aliasURL && [workspace openMediaURLs:@[aliasURL]] && table.numberOfRows == 1 &&
                table.selectedRow == 0 &&
                hasLabel(window.contentView, @"Skipped 1 file already in the queue"),
                "Import through a second path did not retain the original queue row");
            const auto symbolicAlias = directory / "symbolic-link.y4m";
            fs::create_symlink(broken.filename(), symbolicAlias);
            NSURL *symbolicAliasURL = [NSURL fileURLWithFileSystemRepresentation:symbolicAlias.c_str()
                isDirectory:NO relativeToURL:nil];
            require(symbolicAliasURL && [workspace openMediaURLs:@[aliasURL, symbolicAliasURL]] &&
                table.numberOfRows == 1 && table.selectedRow == 0 &&
                [workspace selectedEntry] && [workspace selectedEntry]->path == originalImportPath &&
                hasLabel(window.contentView, @"Skipped 2 files already in the queue"),
                "A mixed hard-link and symlink import did not preserve the initial source and count both duplicates");

            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (!findButton(window.contentView, @"Dismiss"))
            {
                require(std::chrono::steady_clock::now() < deadline, "Inspector did not show the unreadable-source banner");
                pump();
            }
            navigation.selectedSegment = 2;
            require([navigation sendAction:navigation.action to:navigation.target],
                "Could not leave Queue to check the global error banner");
            NSButton *dismiss = findButton(window.contentView, @"Dismiss");
            require(dismiss && findButton(dismiss.superview, @"View Log"),
                "Inspection banner or its View Log action disappeared outside Queue");
            [window.contentView layoutSubtreeIfNeeded];
            NSView *banner = dismiss.superview;
            while (banner && ![banner.accessibilityIdentifier isEqualToString:@"WorkspaceFailureBanner"])
                banner = banner.superview;
            require(banner && NSHeight(banner.bounds) > 0 && NSHeight(banner.bounds) <= 57,
                "The error banner consumed the workspace's vertical space");
            const BOOL focusedDismiss = [window makeFirstResponder:dismiss];
            [dismiss performClick:nil];
            require(navigation.selectedSegment == 2 && (!focusedDismiss || window.firstResponder != dismiss),
                "Dismiss kept focus on the hidden warning or changed the compact page");
            for (int i = 0; i < 5; ++i)
                pump();
            require(!findButton(window.contentView, @"Dismiss"), "Dismissed error reappeared during polling");
            navigation.selectedSegment = 1;
            require([navigation sendAction:navigation.action to:navigation.target], "Could not return to Queue");
            NSButton *reviewUnreadable = findButton(window.contentView, @"Review Source");
            require(reviewUnreadable.enabled &&
                [reviewUnreadable.accessibilityLabel isEqualToString:@"Review unreadable source"] &&
                [reviewUnreadable.accessibilityHelp hasPrefix:@"Remove unreadable sources to start the queue."],
                "Review Source did not expose the blocked queue reason to accessibility");
            [table deselectAll:nil];
            require([reviewUnreadable sendAction:reviewUnreadable.action to:reviewUnreadable.target] &&
                table.selectedRow == 0 && window.firstResponder == table,
                "Review Source did not select and focus the unreadable job");
            require(remove.enabled, "Remove must be available after an inspection failure");
            require([window makeFirstResponder:remove] && [remove sendAction:remove.action to:remove.target],
                "Could not remove the failed job from the focused Remove button");
            id focusAfterFailureRemoval = window.firstResponder;
            require(table.numberOfRows == 0 && table.selectedRow == -1 && !remove.enabled &&
                [focusAfterFailureRemoval isKindOfClass:NSButton.class] &&
                [((NSButton *)focusAfterFailureRemoval).title isEqualToString:@"Add Files…"] &&
                reviewUnreadable.hidden && !reviewUnreadable.enabled && !reviewUnreadable.accessibilityHelp.length,
                "Removing the final source did not restore the empty queue and focus Add Files");
            WorkspaceSmokeDrag *folderDrag = [[WorkspaceSmokeDrag alloc] init];
            folderDrag.draggingPasteboard = [NSPasteboard pasteboardWithUniqueName];
            folderDrag.draggingSourceOperationMask = NSDragOperationCopy;
            NSURL *folder = [NSURL fileURLWithFileSystemRepresentation:directory.c_str() isDirectory:YES relativeToURL:nil];
            require([folderDrag.draggingPasteboard writeObjects:@[folder]], "Could not create folder drop fixture");
            id<NSDraggingInfo> drop = (id<NSDraggingInfo>)folderDrag;
            id<NSTableViewDelegate> delegate = table.delegate;
            id<NSTableViewDataSource> dataSource = table.dataSource;
            require(![dataSource tableView:table acceptDrop:drop row:-1 dropOperation:NSTableViewDropOn] &&
                table.numberOfRows == 0, "Dropping a folder unexpectedly changed the queue");
            NSButton *dismissDrop = findButton(window.contentView, @"Dismiss");
            require(dismissDrop && findButton(dismissDrop.superview, @"View Log"),
                "Rejected folder drop did not show a diagnostic banner");
            [dismissDrop performClick:nil];
            NSView *parent = table.superview;
            while (parent && ![parent isKindOfClass:QueueDropContainer.class])
                parent = parent.superview;
            QueueDropContainer *emptyDrop = (QueueDropContainer *)parent;
            require(emptyDrop && [emptyDrop draggingEntered:drop] == NSDragOperationCopy &&
                emptyDrop.isDropHighlighted, "Empty queue did not show its drop target");
            [emptyDrop draggingExited:drop];
            require(!emptyDrop.isDropHighlighted, "Leaving the queue kept its drop highlight");
            folderDrag.draggingSourceOperationMask = NSDragOperationMove;
            require([emptyDrop draggingUpdated:drop] == NSDragOperationNone &&
                !emptyDrop.isDropHighlighted, "Move-only drag highlighted the queue");
            folderDrag.draggingSourceOperationMask = NSDragOperationCopy;
            require(emptyDrop && [emptyDrop draggingEntered:drop] == NSDragOperationCopy &&
                ![emptyDrop performDragOperation:drop] && !emptyDrop.isDropHighlighted && table.numberOfRows == 0,
                "Empty queue did not reject the folder drop");
            dismissDrop = findButton(window.contentView, @"Dismiss");
            require(dismissDrop && findButton(dismissDrop.superview, @"View Log"),
                "Empty queue drop did not show the same diagnostic");
            [dismissDrop performClick:nil];
            [folderDrag.draggingPasteboard clearContents];
            NSURL *webLink = [NSURL URLWithString:@"https://example.invalid/media.mov"];
            require([folderDrag.draggingPasteboard writeObjects:@[folder, webLink, url]],
                "Could not create mixed drop fixture");
            require([emptyDrop performDragOperation:drop] && table.numberOfRows == 1 &&
                table.selectedRow == 0 &&
                hasLabel(window.contentView, @"Added 1 file · 2 non-file items skipped"),
                "Mixed drop did not add and select only the local file");
            [remove performClick:nil];
            require(table.numberOfRows == 0, "Could not remove the mixed-drop fixture");
            require([NSApp sendAction:NSSelectorFromString(@"focusMediaBrowser:") to:workspace from:nil],
                "Could not reveal Media Browser for the stale-drop fixture");
            NSTableView *browserDragSource = findTable(window.contentView, @"Media files and folders");
            require(browserDragSource != nil, "Media Browser drag source is missing");
            navigation.selectedSegment = 1;
            require([navigation sendAction:navigation.action to:navigation.target], "Could not reveal Queue for drop");
            folderDrag.draggingSource = browserDragSource;
            [folderDrag.draggingPasteboard clearContents];
            require([folderDrag.draggingPasteboard writeObjects:@[webLink]] &&
                ![emptyDrop performDragOperation:drop] && table.numberOfRows == 0 &&
                hasLabel(window.contentView, @"Added 1 file · 2 non-file items skipped"),
                "Rejected browser URL replaced the previous import summary or changed the queue");
            NSButton *dismissBrowserDrop = findButton(window.contentView, @"Dismiss");
            require(dismissBrowserDrop != nil, "Rejected browser URL did not show the drop hint");
            [dismissBrowserDrop performClick:nil];
            [folderDrag.draggingPasteboard clearContents];
            require([folderDrag.draggingPasteboard writeObjects:@[missingURL]] &&
                [emptyDrop performDragOperation:drop] && table.numberOfRows == 0 &&
                hasLabel(window.contentView, @"1 file unavailable"),
                "Stale browser drag did not acknowledge the drop and report the missing file");
            [workspace pollOnce];
            NSMenuItem *logCommand = [NSApp.windowsMenu itemWithTitle:@"Log"];
            require(logCommand.action == NSSelectorFromString(@"showLog:") &&
                [logCommand.keyEquivalent isEqualToString:@"j"] &&
                logCommand.keyEquivalentModifierMask == NSEventModifierFlagCommand &&
                [NSApp.mainMenu performKeyEquivalent:keyDownEvent('j', NSEventModifierFlagCommand)],
                "Command-J did not open the import diagnostic log through Window > Log");
            NSTextView *importLogView = findEncodingLog(window.contentView);
            require(window.firstResponder == importLogView &&
                [importLogView.string containsString:[@"Not a readable media file: "
                stringByAppendingString:missingURL.path]],
                "The focused import log did not show the affected path");
            [window makeKeyAndOrderFront:nil];
            folderDrag.draggingSource = nil;
            [folderDrag.draggingPasteboard releaseGlobally];
            const auto first = directory / "camera-a" / "footage" / "clip.y4m";
            const auto second = directory / "camera-b" / "footage" / "clip.y4m";
            fs::create_directories(first.parent_path());
            fs::create_directories(second.parent_path());
            const auto writeClip = [](const fs::path &file, char luminance) {
                std::ofstream source(file, std::ios::binary);
                source << "YUV4MPEG2 W96 H64 F25:1 Ip A1:1 C420jpeg\nFRAME\n"
                       << std::string(96 * 64, luminance) << std::string(96 * 32, char(128));
                require(bool(source), "Could not create same-name video fixture");
            };
            writeClip(first, 32);
            writeClip(second, 64);
            NSURL *firstURL = [NSURL fileURLWithFileSystemRepresentation:first.c_str() isDirectory:NO relativeToURL:nil];
            NSURL *secondURL = [NSURL fileURLWithFileSystemRepresentation:second.c_str() isDirectory:NO relativeToURL:nil];
            require(firstURL && secondURL &&
                [NSApp sendAction:NSSelectorFromString(@"focusMediaBrowser:") to:workspace from:nil],
                "Could not reveal Media Browser for the first same-name file");
            NSTextField *fixtureAddress = findField(window.contentView, @"Media folder path");
            require(fixtureAddress != nil, "Could not find the media folder address");
            fixtureAddress.stringValue = [firstURL URLByDeletingLastPathComponent].path;
            require([fixtureAddress sendAction:fixtureAddress.action to:fixtureAddress.target],
                "Could not open the fixture folder");
            const auto firstBrowserDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (browserDragSource.numberOfRows != 1 ||
                !hasLabel(window.contentView, @"1 file"))
            {
                require(std::chrono::steady_clock::now() < firstBrowserDeadline, "The fixture folder did not load");
                pump();
            }
            [browserDragSource selectRowIndexes:[NSIndexSet indexSetWithIndex:0] byExtendingSelection:NO];
            NSButton *addFixture = findButton(window.contentView, @"Add to Queue");
            require(addFixture.enabled && [addFixture sendAction:addFixture.action to:addFixture.target] &&
                navigation.selectedSegment == 1 && table.numberOfRows == 1 && table.selectedRow == 0 &&
                window.firstResponder == table, "The first browser import did not reveal and focus the selected queue row");
            require([NSApp sendAction:NSSelectorFromString(@"focusMediaBrowser:") to:workspace from:nil],
                "Could not return to Media Browser for the second same-name file");
            fixtureAddress.stringValue = [secondURL URLByDeletingLastPathComponent].path;
            require([fixtureAddress sendAction:fixtureAddress.action to:fixtureAddress.target],
                "Could not open the second fixture folder");
            const auto secondBrowserDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (!hasLabel(window.contentView, @"1 file") ||
                ![[browserDragSource.delegate tableView:browserDragSource
                    viewForTableColumn:browserDragSource.tableColumns.firstObject row:0].toolTip
                    hasSuffix:@"/camera-b/footage/clip.y4m"])
            {
                require(std::chrono::steady_clock::now() < secondBrowserDeadline, "The second fixture folder did not load");
                pump();
            }
            [browserDragSource selectRowIndexes:[NSIndexSet indexSetWithIndex:0] byExtendingSelection:NO];
            require([window makeFirstResponder:browserDragSource], "Could not focus the second browser entry");
            [browserDragSource keyDown:keyDownEvent('\r')];
            require(table.numberOfRows == 2 && table.selectedRow == 0 && navigation.selectedSegment == 0 &&
                window.firstResponder == browserDragSource,
                "Appending from Media Browser changed the selected job or stole browser focus");
            require([NSApp sendAction:NSSelectorFromString(@"focusQueue:") to:workspace from:nil],
                "Could not return to the queue after the second browser import");
            NSTableColumn *sourceColumn = [table tableColumnWithIdentifier:@"Source"];
            require(sourceColumn != nil, "Queue lacks its Source column");
            NSView *firstRow = [delegate tableView:table viewForTableColumn:sourceColumn row:0];
            NSView *secondRow = [delegate tableView:table viewForTableColumn:sourceColumn row:1];
            require(firstRow && secondRow && hasLabel(firstRow, @"clip.y4m") && hasLabel(secondRow, @"clip.y4m") &&
                hasLabel(firstRow, @"camera-a/footage", true) && hasLabel(secondRow, @"camera-b/footage", true),
                "Same-name rows are not distinguishable");
            require([firstRow.toolTip containsString:firstURL.path] && [secondRow.toolTip containsString:secondURL.path],
                "Same-name source tooltips lack the full file paths");
            [table selectRowIndexes:[NSIndexSet indexSetWithIndex:0] byExtendingSelection:NO];
            require(table.showContextForRow && !table.showContextForRow(-1) && table.selectedRow == 0,
                "Opening the context menu outside a row changed selection");
            require(table.showContextForRow(1) && table.selectedRow == 1 && window.firstResponder == table,
                "Opening the context menu did not select and focus the clicked row");
            const SEL copySource = NSSelectorFromString(@"copySourcePath:");
            const NSInteger copyItemIndex = [table.menu indexOfItemWithTarget:workspace andAction:copySource];
            require(copyItemIndex >= 0, "Queue context menu lacks Copy Source Path");
            NSMenuItem *copyItem = [table.menu itemAtIndex:copyItemIndex];
            require([(id<NSMenuItemValidation>)workspace validateMenuItem:copyItem] &&
                [NSApp sendAction:copyItem.action to:copyItem.target from:copyItem] &&
                [workspace.copiedQueuePath isEqualToString:secondURL.path],
                "Copy Source Path did not use the context-selected file with a duplicate basename");
            require([table.menu.itemArray.lastObject.title isEqualToString:@"Remove Source (Delete)"] &&
                !table.menu.itemArray.lastObject.keyEquivalent.length,
                "Remove Source does not show its table-only Delete shortcut");
            for (NSString *section in @[@"Rate control", @"Size & filters", @"Audio & subtitles"])
            {
                NSMenuItem *sectionItem = [table.menu itemWithTitle:[section stringByAppendingString:@" settings"]];
                require(sectionItem && [(id<NSMenuItemValidation>)workspace validateMenuItem:sectionItem] &&
                    [NSApp sendAction:sectionItem.action to:sectionItem.target from:sectionItem],
                    "Queue context menu could not open an export section");
                NSButton *tile = findButton(window.contentView, section);
                require(navigation.selectedSegment == 2 && tile.state == NSControlStateValueOn,
                    "Queue context menu did not reveal the requested compact export section");
                require([NSApp sendAction:NSSelectorFromString(@"focusQueue:") to:workspace from:nil] &&
                    navigation.selectedSegment == 1 && table.selectedRow == 1 &&
                    window.firstResponder == table, "Returning from Export Settings lost the context-selected row");
            }
            const auto commonOutput = directory / "same-name-output";
            fs::create_directory(commonOutput);
            NSURL *commonURL = [NSURL fileURLWithFileSystemRepresentation:commonOutput.c_str()
                isDirectory:YES relativeToURL:nil];
            NSTextField *commonFolderField = findField(window.contentView, @"Output folder");
            require(commonURL && commonFolderField, "Common output folder field unavailable");
            commonFolderField.stringValue = commonURL.path;
            require([commonFolderField sendAction:commonFolderField.action to:commonFolderField.target],
                "Could not set the shared output folder");
            require(![defaults objectForKey:@"AppliedExportPresetState"] &&
                cine::macos::loadExportSettings().outputDirectory == commonURL.fileSystemRepresentation &&
                cine::macos::loadExportSettings().quality == 19 &&
                cine::loadPresets(testLibrary.u8string()).at("Smoke Straße preset") == storedPreset.values(),
                "Editing a preset-derived folder did not clear the identity or changed the saved preset");
            const SEL applyPickedFolder = NSSelectorFromString(@"applyPickedOutputFolder:");
            require([window makeFirstResponder:commonFolderField] && commonFolderField.currentEditor,
                "Could not start an output draft before choosing a folder");
            commonFolderField.currentEditor.string = @"/unconfirmed-folder-draft";
            require([NSApp sendAction:applyPickedFolder to:workspace from:[NSURL URLWithString:@"https://example.invalid/"]] &&
                cine::macos::loadExportSettings().outputDirectory == commonURL.fileSystemRepresentation &&
                [commonFolderField.currentEditor.string isEqualToString:@"/unconfirmed-folder-draft"],
                "An invalid folder chooser result modified the committed folder or draft");
            require([NSApp sendAction:applyPickedFolder to:workspace from:commonURL] &&
                [commonFolderField.currentEditor.string isEqualToString:commonURL.path] &&
                [window makeFirstResponder:nil] &&
                cine::macos::loadExportSettings().outputDirectory == commonURL.fileSystemRepresentation,
                "A confirmed folder did not supersede the active draft");
            require([NSApp sendAction:searchPresets to:workspace from:nil] && [window makeFirstResponder:nil],
                "Could not reopen preset search");
            searchField.stringValue = @"H.264/AVC 4:2:0 8 bit libx264";
            require([searchField sendAction:searchField.action to:searchField.target] &&
                cine::macos::loadExportSettings().outputDirectory == commonURL.fileSystemRepresentation,
                "Applying a system preset changed the output folder");
            NSString *systemPresetID = @"system:H.264/AVC 4:2:0 8 bit";
            require([[defaults dictionaryForKey:@"AppliedExportPresetState"][@"id"] isEqual:systemPresetID],
                "The unique system preset was not applied");
            searchField.stringValue = @"";
            [NSNotificationCenter.defaultCenter postNotificationName:NSControlTextDidChangeNotification object:searchField];
            id systemGroup = [presetOutline.dataSource outlineView:presetOutline child:1 ofItem:nil];
            require([presetOutline isItemExpanded:systemGroup], "Applied preset's system group is not open");
            [presetOutline collapseItem:systemGroup];
            require(![presetOutline isItemExpanded:systemGroup], "Could not collapse the system group");
            searchField.stringValue = @"cine-parity-no-such-preset-5814";
            [NSNotificationCenter.defaultCenter postNotificationName:NSControlTextDidChangeNotification object:searchField];
            require(hasLabel(window.contentView, @"No presets match your search."),
                "The query did not hide the applied preset");
            NSDictionary *systemState = [defaults dictionaryForKey:@"AppliedExportPresetState"];
            require([NSApp sendAction:NSSelectorFromString(@"revealPreset:") to:workspace from:nil] &&
                !searchField.stringValue.length && presetOutline.selectedRow >= 0 &&
                window.firstResponder == presetOutline &&
                [presetOutline isItemExpanded:[presetOutline.dataSource outlineView:presetOutline child:1 ofItem:nil]] &&
                [systemState isEqual:[defaults dictionaryForKey:@"AppliedExportPresetState"]] &&
                cine::macos::loadExportSettings().outputDirectory == commonURL.fileSystemRepresentation,
                "Show Applied Preset did not reveal and focus the preset without changing settings");
            NSClipView *presetClip = presetOutline.enclosingScrollView.contentView;
            const NSRect appliedPresetRow = [presetOutline
                convertRect:[presetOutline rectOfRow:presetOutline.selectedRow] toView:presetClip];
            NSRect centeredPreset = presetClip.bounds;
            centeredPreset.origin.y = NSMidY(appliedPresetRow) - NSHeight(centeredPreset) / 2;
            require(std::abs(NSMinY(presetClip.bounds) -
                NSMinY([presetClip constrainBoundsRect:centeredPreset])) < 1.0,
                "Show Applied Preset did not center the row within the scroll limits");
            navigation.selectedSegment = 1;
            require([navigation sendAction:navigation.action to:navigation.target],
                "Could not return to Queue after applying the system preset");
            const auto nameDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (!start.enabled)
            {
                require(std::chrono::steady_clock::now() < nameDeadline, "Same-name fixtures did not become ready");
                pump();
            }
            const auto plannedName = [&](NSInteger row, NSString *name) {
                NSView *cell = [table viewAtColumn:0 row:row makeIfNecessary:YES];
                return [cell.toolTip hasSuffix:[commonURL.path stringByAppendingPathComponent:name]];
            };
            require(plannedName(0, @"clip_encoded.mkv") && plannedName(1, @"clip_encoded_2.mkv"),
                "Initial same-name plans did not follow queue order");
            NSEvent *up = keyDownEvent(NSUpArrowFunctionKey, NSEventModifierFlagCommand);
            NSEvent *down = keyDownEvent(NSDownArrowFunctionKey, NSEventModifierFlagCommand);
            require(up && down, "Could not create queue reorder events");
            const auto updatesBeforeMove = workspace.controlUpdates;
            [table keyDown:up];
            NSView *moved = [delegate tableView:table viewForTableColumn:sourceColumn row:0];
            require(table.selectedRow == 0 && [moved.toolTip containsString:secondURL.path] &&
                plannedName(0, @"clip_encoded.mkv") && plannedName(1, @"clip_encoded_2.mkv"),
                "Moving up did not preserve selection of the moved source");
            require(workspace.controlUpdates == updatesBeforeMove + 1,
                "Moving a row refreshed the inspector before selection stabilized");
            [table keyDown:up];
            require(table.selectedRow == 0 && table.numberOfRows == 2 &&
                workspace.controlUpdates == updatesBeforeMove + 1,
                "Moving the first row changed or refreshed the queue");
            NSButton *moveDown = findButton(window.contentView, @"Move down (⌘↓)", true);
            require(moveDown.enabled && [window makeFirstResponder:moveDown] &&
                [moveDown sendAction:moveDown.action to:moveDown.target] &&
                !moveDown.enabled && window.firstResponder == table,
                "Moving to the last row did not restore focus from the disabled button to the queue");
            moved = [delegate tableView:table viewForTableColumn:sourceColumn row:1];
            require(table.selectedRow == 1 && [moved.toolTip containsString:secondURL.path],
                "Moving down did not preserve selection of the moved source");
            [table keyDown:up];
            [table keyDown:down];
            require(table.selectedRow == 1, "Command–Down did not move the selected source back");
            const auto updatesAtLastRow = workspace.controlUpdates;
            [table keyDown:down];
            require(table.selectedRow == 1 && workspace.controlUpdates == updatesAtLastRow,
                "Moving the last row changed or refreshed the queue");
            NSEvent *returnToExport = keyDownEvent('\r');
            require(returnToExport != nil, "Could not create the queue activation event");
            [table keyDown:returnToExport];
            require(navigation.selectedSegment == 2 && table.selectedRow == 1,
                "Return did not open Export Settings without changing the selected job");
            navigation.selectedSegment = 1;
            require([navigation sendAction:navigation.action to:navigation.target] &&
                table.selectedRow == 1, "Returning from Export Settings lost the selected job");
            NSButton *useSourceFolders = findButton(window.contentView, @"Use Source Folders");
            require(useSourceFolders.enabled && [window makeFirstResponder:commonFolderField],
                "Could not begin resetting the common output folder");
            NSText *commonEditor = commonFolderField.currentEditor;
            require(commonEditor != nil, "Common output folder did not start editing");
            const auto previousOutputFolder = cine::macos::loadExportSettings().outputDirectory;
            const unichar nulCharacter = 0;
            commonEditor.string = [NSString stringWithFormat:@"/unintended-output%@suffix",
                [NSString stringWithCharacters:&nulCharacter length:1]];
            require([commonFolderField sendAction:commonFolderField.action to:commonFolderField.target] &&
                cine::macos::loadExportSettings().outputDirectory == previousOutputFolder &&
                hasLabel(window.contentView, @"Enter a valid output folder path."),
                "A malformed output path was accepted as its C-string prefix");
            commonEditor.string = @"/unapplied-output-draft";
            require([useSourceFolders sendAction:useSourceFolders.action to:useSourceFolders.target] &&
                commonFolderField.currentEditor && !commonFolderField.currentEditor.string.length &&
                !useSourceFolders.enabled && table.selectedRow == 1,
                "Use Source Folders did not clear the active draft or preserve queue selection");
            require([window makeFirstResponder:table] && !commonFolderField.stringValue.length &&
                cine::macos::loadExportSettings().outputDirectory.empty(),
                "Leaving the destination field restored the path cleared by Use Source Folders");
            NSString *firstOutput = [[firstURL.path stringByDeletingLastPathComponent]
                stringByAppendingPathComponent:@"clip_encoded.mkv"];
            NSString *secondOutput = [[secondURL.path stringByDeletingLastPathComponent]
                stringByAppendingPathComponent:@"clip_encoded.mkv"];
            require([[table viewAtColumn:0 row:0 makeIfNecessary:YES].toolTip hasSuffix:firstOutput] &&
                [[table viewAtColumn:0 row:1 makeIfNecessary:YES].toolTip hasSuffix:secondOutput],
                "Reset did not plan each output in its source directory");
            require([[defaults dictionaryForKey:@"AppliedExportPresetState"][@"id"] isEqual:systemPresetID],
                "Resetting the output folder detached the system preset");
            require([NSApp sendAction:applyPickedFolder to:workspace from:commonURL] &&
                [NSApp sendAction:NSSelectorFromString(@"focusExport:") to:workspace from:nil] &&
                navigation.selectedSegment == 2, "Could not prepare the File menu reset from Export Settings");
            NSResponder *exportFocus = window.firstResponder;
            NSMenuItem *resetOutputItem = [[NSApp.mainMenu itemWithTitle:@"File"].submenu
                itemWithTitle:@"Use Source Folders"];
            require(resetOutputItem && [(id<NSMenuItemValidation>)workspace validateMenuItem:resetOutputItem] &&
                [NSApp sendAction:resetOutputItem.action to:resetOutputItem.target from:resetOutputItem] &&
                cine::macos::loadExportSettings().outputDirectory.empty() && navigation.selectedSegment == 2 &&
                window.firstResponder == exportFocus && table.selectedRow == 1,
                "File > Use Source Folders switched panes, moved focus or failed to clear the path");
            require(!useSourceFolders.enabled &&
                [(id<NSMenuItemValidation>)workspace validateMenuItem:resetOutputItem],
                "An empty output field must disable only the inline reset, not the File menu command");
            require([workspace openMediaURLs:@[url]] && table.numberOfRows == 3 && table.selectedRow == 1,
                "Adding a third source did not retain selection");
            NSEvent *deleteKey = keyDownEvent(NSDeleteCharacter);
            require(deleteKey != nil, "Could not create queue Delete event");
            [table keyDown:deleteKey];
            NSView *neighbor = [delegate tableView:table viewForTableColumn:sourceColumn row:1];
            require(table.numberOfRows == 2 && table.selectedRow == 1 && [neighbor.toolTip containsString:url.path],
                "Deleting the middle row did not select its successor");
            [table keyDown:deleteKey];
            require(table.numberOfRows == 1 && table.selectedRow == 0,
                "Deleting the last row did not select its predecessor");
            NSView *remaining = [delegate tableView:table viewForTableColumn:sourceColumn row:0];
            require(remaining && hasLabel(remaining, @"clip.y4m") && !hasLabel(remaining, @"camera-a/footage", true),
                "Single remaining row kept an obsolete folder suffix");
            const SEL clearQueue = NSSelectorFromString(@"clearQueue:");
            const auto respondToClear = [&](NSString *title) {
                require([NSApp sendAction:clearQueue to:workspace from:nil], "Clear Queue did not dispatch");
                NSWindow *sheet = window.attachedSheet;
                NSButton *cancel = findButton(sheet.contentView, @"Cancel");
                NSButton *clear = findButton(sheet.contentView, @"Clear Queue");
                require(cancel && clear && [cancel.keyEquivalent isEqualToString:@"\r"] && clear.hasDestructiveAction,
                    "Clear Queue does not default to the safe action");
                [([title isEqualToString:@"Cancel"] ? cancel : clear) performClick:nil];
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
                while (window.attachedSheet)
                {
                    require(std::chrono::steady_clock::now() < deadline, "Clear Queue sheet did not close");
                    pump();
                }
            };
            respondToClear(@"Cancel");
            require(table.numberOfRows == 1 && table.selectedRow == 0, "Cancelling Clear Queue lost a source");
            respondToClear(@"Clear Queue");
            id focusAfterClear = window.firstResponder;
            require(table.numberOfRows == 0 && !remove.enabled && fs::is_regular_file(first) &&
                [focusAfterClear isKindOfClass:NSButton.class] &&
                [((NSButton *)focusAfterClear).title isEqualToString:@"Add Files…"],
                "Clear Queue did not clear only the queued jobs");
            require([workspace openMediaURLs:@[firstURL]] && table.numberOfRows == 1 &&
                table.selectedRow == 0 && [window makeFirstResponder:table],
                "Could not restore one selected job for the last-row Delete check");
            [table keyDown:deleteKey];
            require(table.numberOfRows == 0 && table.selectedRow == -1 && !remove.enabled &&
                window.firstResponder == focusAfterClear && hasLabel(window.contentView, @"Queue is empty") &&
                fs::is_regular_file(first),
                "Deleting the final job did not restore Add Files focus and preserve the source file");
            verifyExportSection(defaults, sectionKey);
            verifyTrackPresentation();
            verifyRangeEdits();
            verifyFallbackPlayback();
            verifyLogNavigation();
            verifyPresetSaveKeepsDraft(directory);
            verifyMediaBrowser(directory, defaults, browserKey);

            NSTextField *outputFolder = findField(window.contentView, @"Output folder");
            require(outputFolder && outputFolder.enabled, "Output Folder field unavailable");
            const auto repairedFolder = directory / "repaired-output";
            NSURL *repairedURL = [NSURL fileURLWithFileSystemRepresentation:repairedFolder.c_str()
                isDirectory:YES relativeToURL:nil];
            outputFolder.stringValue = repairedURL.path;
            require([outputFolder sendAction:outputFolder.action to:outputFolder.target] &&
                hasLabel(window.contentView, @"Output folder does not exist. Choose another folder or use source folders."),
                "Missing output folder did not show its warning");
            fs::create_directory(repairedFolder);
            require([outputFolder sendAction:outputFolder.action to:outputFolder.target] &&
                !hasLabel(window.contentView, @"Output folder does not exist. Choose another folder or use source folders."),
                "Reconfirming the repaired output folder did not clear its warning");
            require([window makeFirstResponder:outputFolder], "Could not focus Output Folder");
            NSTextView *outputEditor = (NSTextView *)outputFolder.currentEditor;
            require(outputEditor != nil, "Output Folder did not install its field editor");
            const unichar invalidPathCharacters[] = {'/', 'a', 0, 'b'};
            NSString *invalidPath = [NSString stringWithCharacters:invalidPathCharacters length:4];
            outputEditor.string = invalidPath;
            require([NSApp sendAction:start.action to:workspace from:nil],
                "Could not dispatch Start with an invalid Output Folder draft");
            outputEditor = (NSTextView *)outputFolder.currentEditor;
            require([outputEditor.string isEqualToString:invalidPath],
                "Start did not retain the invalid Output Folder draft");
            require(NSEqualRanges(outputEditor.selectedRange, NSMakeRange(0, invalidPath.length)),
                "Start did not select the invalid Output Folder draft for replacement");
            outputEditor.string = @"/uncommitted/output-path";
            id<NSTextFieldDelegate> outputDelegate = outputFolder.delegate;
            require([outputDelegate control:outputFolder textView:outputEditor
                doCommandBySelector:@selector(cancelOperation:)] &&
                [outputEditor.string isEqualToString:repairedURL.path] &&
                NSEqualRanges(outputEditor.selectedRange, NSMakeRange(repairedURL.path.length, 0)),
                "Esc did not restore Output Folder and its insertion point");
            require([window makeFirstResponder:nil] && [outputFolder.stringValue isEqualToString:repairedURL.path],
                "An escaped Output Folder draft was committed on focus loss");
            outputFolder.stringValue = @"/uncommitted/output-path";
            [outputDelegate controlTextDidEndEditing:
                [NSNotification notificationWithName:NSControlTextDidEndEditingNotification object:outputFolder
                    userInfo:@{@"NSTextMovement": @(NSCancelTextMovement)}]];
            require([outputFolder.stringValue isEqualToString:repairedURL.path] &&
                cine::macos::loadExportSettings().outputDirectory == repairedURL.fileSystemRepresentation,
                "A native cancellation notification changed the saved output folder");

            const auto readySource = directory / "plan.y4m";
            writeClip(readySource, 48);
            NSURL *readyURL = [NSURL fileURLWithFileSystemRepresentation:readySource.c_str()
                isDirectory:NO relativeToURL:nil];
            require([workspace openMediaURLs:@[readyURL]] && table.numberOfRows == 1,
                "Could not enqueue the planned-output fixture");
            const auto plannedOutput = [&]() -> NSString * {
                NSView *cell = [delegate tableView:table viewForTableColumn:sourceColumn row:0];
                return cell.toolTip;
            };
            NSString *oldPrefix = [NSString stringWithFormat:@"Planned output: %@/", repairedURL.path];
            const auto inspectionDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (![plannedOutput() containsString:oldPrefix])
            {
                require(std::chrono::steady_clock::now() < inspectionDeadline, "Readable source has no planned output");
                pump();
            }
            // Use the same video-only file as an external input. The asynchronous
            // rejection must leave the original source available for export.
            require([window makeFirstResponder:table], "Could not focus Queue before switching inspector tabs");
            require([NSApp sendAction:NSSelectorFromString(@"editRange:") to:workspace from:nil],
                "Edit Source Range did not dispatch");
            NSButton *rangeToggle = findButton(window.contentView, @"Use range for this file");
            require(rangeToggle.enabled && window.firstResponder == rangeToggle && table.selectedRow == 0,
                "Edit Source Range did not focus the checkbox for the selected job");
            const auto *rangeEntry = [workspace selectedEntry];
            require(rangeEntry && rangeEntry->ready, "Range validation needs an inspected source");
            const auto rangeUpdates = workspace.controlUpdates;
            const auto priorIn = rangeEntry->trimStart;
            [workspace editRangeOfSource:rangeEntry->id enabled:rangeEntry->trimEnabled
                start:priorIn end:rangeEntry->trimEnd];
            [workspace editRangeOfSource:rangeEntry->id enabled:YES start:std::nan("") end:rangeEntry->trimEnd];
            require(workspace.controlUpdates == rangeUpdates && rangeEntry->trimStart == priorIn,
                "An unchanged or non-finite range refreshed or altered the queue");
            const unsigned rangeSourceID = rangeEntry->id;
            const double priorOut = rangeEntry->trimEnd;
            const BOOL priorRangeEnabled = rangeEntry->trimEnabled;
            [workspace editRangeOfSource:rangeSourceID enabled:YES start:priorIn end:priorIn];
            NSButton *repairRange = findButton(window.contentView, @"Edit Range");
            require(repairRange.enabled &&
                [repairRange.accessibilityLabel isEqualToString:@"Edit source range for the blocked job"],
                "Invalid source range did not expose its repair action to VoiceOver");
            [repairRange performClick:nil];
            NSTextField *invalidOut = findField(window.contentView, @"Out (exclusive)");
            require(invalidOut.currentEditor && window.firstResponder == invalidOut.currentEditor &&
                table.selectedRow == 0, "Edit Range did not focus the blocked job's Out point");
            require([window makeFirstResponder:nil], "Could not leave the range recovery field");
            [workspace editRangeOfSource:rangeSourceID enabled:priorRangeEnabled start:priorIn end:priorOut];
            require([NSApp sendAction:NSSelectorFromString(@"editTracks:") to:workspace from:nil],
                "Edit Source Tracks did not dispatch");
            NSButton *addTracks = findButton(window.contentView, @"Add External Tracks…");
            require(addTracks.enabled && window.firstResponder == addTracks && table.selectedRow == 0,
                "Edit Source Tracks did not focus Add External Tracks for the selected job");
            require([window makeFirstResponder:table], "Could not return focus to Queue");
            [workspace showSourceTracks:nil];
            require(window.firstResponder == table, "Source Tracks menu stole focus from Queue");
            const auto *readyEntry = [workspace selectedEntry];
            require(readyEntry && readyEntry->ready, "External track test has no ready source");
            const auto sourceID = readyEntry->id;
            const auto corruptExternal = directory / "corrupt-external.y4m";
            fs::copy_file(broken, corruptExternal);
            NSURL *corruptExternalURL = [NSURL fileURLWithFileSystemRepresentation:corruptExternal.c_str()
                isDirectory:NO relativeToURL:nil];
            require(corruptExternalURL != nil, "Could not address the corrupt external fixture");
            [workspace addExternalTracks:@[missingURL, corruptExternalURL, readyURL] toSource:sourceID];
            NSString *missingExternal = [NSString stringWithFormat:@"Not a readable external track: %@", missingURL.path];
            require(hasLabel(window.contentView, missingExternal) && [workspace selectedEntry]->loading == 2,
                "A missing external file was not reported, or prevented inspection of the remaining file");
            [workspace addExternalTracks:@[corruptExternalURL] toSource:sourceID];
            require([workspace selectedEntry]->loading == 2,
                "An overlapping external-track request started another inspection for the same source");
            NSString *externalError = @"Could not add external tracks from plan.y4m. This file contains no audio or subtitle tracks.";
            const auto externalDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (!hasLabel(window.contentView, externalError))
            {
                require(std::chrono::steady_clock::now() < externalDeadline, "External track rejection was not shown");
                pump();
            }
            NSButton *dismissExternal = findButton(window.contentView, @"Dismiss");
            NSButton *externalLog = findButton(dismissExternal.superview, @"View Log");
            require(externalLog != nil, "External track rejection has no View Log action");
            [externalLog performClick:nil];
            NSTextView *logView = findEncodingLog(window.contentView);
            require(logView && NSEqualRanges(logView.selectedRange, [logView.string rangeOfString:externalError
                options:NSBackwardsSearch]) && logView.selectedRange.length == externalError.length,
                "View Log did not select the external-track diagnostic");
            require([logView.string containsString:missingExternal] &&
                [logView.string containsString:[corruptExternalURL.path stringByAppendingString:@": "]] &&
                [logView.string containsString:[readyURL.path stringByAppendingString:
                    @": This file contains no audio or subtitle tracks."]],
                "Multiple rejected external files did not keep their diagnostics in the log");
            [window makeKeyAndOrderFront:nil];
            readyEntry = [workspace selectedEntry];
            require(readyEntry && readyEntry->id == sourceID && readyEntry->inputs.size() == 1 &&
                !readyEntry->loading && start.enabled, "External track rejection changed the ready source");
            const auto audioSource = directory / "dialogue.wav";
            {
                // PCM16 mono, 8 kHz, 320 samples (the duration of one 25 fps frame).
                constexpr char header[] = "RIFF\xa4\x02\x00\x00" "WAVEfmt "
                    "\x10\x00\x00\x00\x01\x00\x01\x00\x40\x1f\x00\x00\x80\x3e\x00\x00"
                    "\x02\x00\x10\x00" "data\x80\x02\x00\x00";
                static_assert(sizeof(header) - 1 == 44);
                std::ofstream audio(audioSource, std::ios::binary);
                audio.write(header, sizeof(header) - 1);
                audio << std::string(640, '\0');
                require(bool(audio), "Could not write the external audio fixture");
            }
            NSURL *audioURL = [NSURL fileURLWithFileSystemRepresentation:audioSource.c_str()
                isDirectory:NO relativeToURL:nil];
            require(audioURL != nil, "Could not address the external audio fixture");
            [workspace showSourceTracks:nil];
            NSTableView *tracks = findTable(window.contentView, @"Source tracks");
            require(tracks && tracks.numberOfRows == 1, "Source Tracks did not show its video");
            [tracks selectRowIndexes:[NSIndexSet indexSetWithIndex:0] byExtendingSelection:NO];
            const NSInteger titleColumn = [tracks columnWithIdentifier:@"Track Title"];
            require(titleColumn >= 0, "Track Title column is missing");
            [tracks scrollColumnToVisible:titleColumn];
            [window.contentView layoutSubtreeIfNeeded];
            NSTextField *videoTitle = (NSTextField *)[tracks viewAtColumn:titleColumn row:0 makeIfNecessary:YES];
            require([videoTitle isKindOfClass:NSTextField.class] && videoTitle.editable &&
                [window makeFirstResponder:videoTitle], "Could not focus the video title cell");
            NSTextView *titleEditor = (NSTextView *)videoTitle.currentEditor;
            require(titleEditor && titleEditor == window.firstResponder, "Video title did not enter editing");
            titleEditor.string = @"Primary camera";
            const NSRange titleSelection = NSMakeRange(0, 7);
            titleEditor.selectedRange = titleSelection;
            NSButton *addExternalButton = findButton(window.contentView, @"Add External Tracks…");
            require(addExternalButton.enabled && start.enabled, "Ready source did not expose external-track controls");
            [workspace addExternalTracks:@[audioURL] toSource:sourceID];
            require(!addExternalButton.enabled && !start.enabled &&
                [start.toolTip isEqualToString:@"Inspecting sources…"],
                "Pending external inspection did not lock the relevant commands");
            const auto audioDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while ([workspace selectedEntry] && [workspace selectedEntry]->loading)
            {
                require(std::chrono::steady_clock::now() < audioDeadline, "External audio inspection did not complete");
                pump();
            }
            readyEntry = [workspace selectedEntry];
            require(readyEntry && readyEntry->id == sourceID && readyEntry->inputs.size() == 2 &&
                readyEntry->tracks.size() == 2 && readyEntry->tracks.back().input == 1 &&
                readyEntry->tracks.back().enabled &&
                readyEntry->tracks.back().track.type == cine::Job::MediaType::Audio && start.enabled,
                "External audio was not enabled on the selected source");
            require(tracks.numberOfRows == 2 && tracks.selectedRow == 0 && addExternalButton.enabled,
                "Source Tracks did not show the added audio or lost the selected video");
            require(videoTitle.currentEditor == titleEditor && window.firstResponder == titleEditor &&
                [titleEditor.string isEqualToString:@"Primary camera"] &&
                NSEqualRanges(titleEditor.selectedRange, titleSelection),
                "Attaching audio interrupted an existing field editor or changed its draft");
            require([window makeFirstResponder:tracks] &&
                [workspace selectedEntry]->tracks.front().track.title == "Primary camera",
                "Video title draft was not committed to the original track");
            const auto trackCell = [&](NSString *column) -> NSView * {
                NSTableColumn *field = [tracks tableColumnWithIdentifier:column];
                return field ? [tracks.delegate tableView:tracks viewForTableColumn:field row:1] : nil;
            };
            const auto editTrackText = [&](NSString *column, NSString *value) {
                NSTextField *field = (NSTextField *)trackCell(column);
                require([field isKindOfClass:NSTextField.class] && field.editable, "Track metadata field is not editable");
                field.stringValue = value;
                [field.delegate controlTextDidEndEditing:[NSNotification notificationWithName:NSControlTextDidEndEditingNotification
                    object:field]];
            };
            editTrackText(@"Language", @"eng");
            editTrackText(@"Track Title", @"Dialogue");
            NSTextField *cancelledTitle = (NSTextField *)trackCell(@"Track Title");
            cancelledTitle.stringValue = @"Uncommitted title";
            [cancelledTitle.delegate controlTextDidEndEditing:
                [NSNotification notificationWithName:NSControlTextDidEndEditingNotification object:cancelledTitle
                    userInfo:@{@"NSTextMovement": @(NSCancelTextMovement)}]];
            require([cancelledTitle.stringValue isEqualToString:@"Dialogue"] &&
                [workspace selectedEntry]->tracks.back().track.title == "Dialogue",
                "Cancelling a track title edit changed its stored metadata");
            NSButton *defaultTrack = (NSButton *)trackCell(@"Default");
            require([defaultTrack isKindOfClass:NSButton.class] && defaultTrack.enabled, "Default track control is unavailable");
            defaultTrack.state = NSControlStateValueOn;
            require([defaultTrack sendAction:defaultTrack.action to:defaultTrack.target],
                "Could not change the attached audio disposition");
            [table deselectAll:nil];
            require(table.selectedRow == -1, "Could not clear selection before duplicate-only import");
            require([workspace openMediaURLs:@[readyURL]] && table.numberOfRows == 1 && table.selectedRow == 0 &&
                hasLabel(window.contentView, @"Skipped 1 file already in the queue"),
                "Reimporting an inspected source did not preserve its row");
            const auto *afterDuplicate = [workspace selectedEntry];
            require(afterDuplicate && afterDuplicate->id == sourceID && !afterDuplicate->loading &&
                afterDuplicate->inputs.size() == 2 && afterDuplicate->tracks.size() == 2 &&
                afterDuplicate->tracks.front().track.title == "Primary camera" &&
                afterDuplicate->tracks.back().track.title == "Dialogue" &&
                afterDuplicate->tracks.back().track.language == "eng" &&
                (afterDuplicate->tracks.back().track.disposition & 1),
                "Duplicate import changed the existing source or its edited tracks");
            const auto newFolder = directory / "new-output";
            fs::create_directory(newFolder);
            NSURL *newURL = [NSURL fileURLWithFileSystemRepresentation:newFolder.c_str() isDirectory:YES relativeToURL:nil];
            outputFolder.stringValue = newURL.path;
            require([outputFolder sendAction:outputFolder.action to:outputFolder.target],
                "Could not change Output Folder");
            NSString *newPrefix = [NSString stringWithFormat:@"Planned output: %@/", newURL.path];
            require([plannedOutput() containsString:newPrefix] && ![plannedOutput() containsString:oldPrefix] &&
                table.selectedRow == 0, "Changing Output Folder did not update the selected row's plan");
            require(fs::remove(newFolder), "Could not simulate the output folder disappearing");
            require([NSApp sendAction:NSSelectorFromString(@"applyPickedOutputFolder:") to:workspace from:newURL] &&
                cine::macos::loadExportSettings().outputDirectory == newURL.fileSystemRepresentation &&
                [outputFolder.stringValue isEqualToString:newURL.path] &&
                hasLabel(window.contentView, @"Output folder does not exist. Choose another folder or use source folders."),
                "A folder removed before chooser completion did not keep its path and show a warning");
            require([plannedOutput() containsString:newPrefix] &&
                [NSApp sendAction:NSSelectorFromString(@"copyOutputPath:") to:workspace from:nil] &&
                [workspace.copiedQueuePath hasPrefix:[newURL.path stringByAppendingString:@"/"]] &&
                [plannedOutput() hasSuffix:workspace.copiedQueuePath],
                "A missing output folder made the planned tooltip and clipboard path disagree");
            const NSSize beforeMissingFolder = window.contentView.bounds.size;
            [window setContentSize:NSMakeSize(620, 540)];
            navigation.selectedSegment = 2;
            require([navigation sendAction:navigation.action to:navigation.target] &&
                [start sendAction:start.action to:start.target], "Could not attempt Start from Export Settings");
            NSTextView *missingFolderEditor = (NSTextView *)outputFolder.currentEditor;
            [window.contentView layoutSubtreeIfNeeded];
            NSTextField *folderWarning = findField(window.contentView, @"Output folder warning");
            require(navigation.selectedSegment == 1 && missingFolderEditor &&
                NSEqualRanges(missingFolderEditor.selectedRange, NSMakeRange(0, newURL.path.length)) &&
                hasLabel(window.contentView, @"Output folder does not exist. Choose another folder or use source folders.") &&
                !findButton(window.contentView, @"Stop").enabled,
                "Start did not route the missing folder error back to the output field");
            require(folderWarning && !NSIsEmptyRect(folderWarning.visibleRect) &&
                !NSIsEmptyRect(outputFolder.visibleRect) && NSHeight(table.enclosingScrollView.visibleRect) >= 80 &&
                [folderWarning.toolTip isEqualToString:folderWarning.stringValue],
                "The compact minimum clipped the queue, output field or missing-folder warning");
            require(fs::create_directory(newFolder) && [window makeFirstResponder:nil] &&
                [outputFolder sendAction:outputFolder.action to:outputFolder.target] &&
                !hasLabel(window.contentView, @"Output folder does not exist. Choose another folder or use source folders."),
                "Repairing the output folder did not clear the launch warning");
            [window setContentSize:beforeMissingFolder];
            NSString *unoccupiedPlan = plannedOutput();
            NSRange planMarker = [unoccupiedPlan rangeOfString:@"\nPlanned output: " options:NSBackwardsSearch];
            require(planMarker.location != NSNotFound, "No planned path in source tooltip");
            NSString *plannedPath = [unoccupiedPlan substringFromIndex:NSMaxRange(planMarker)];
            const auto reservation = fs::u8path(plannedPath.fileSystemRepresentation);
            require(fs::equivalent(reservation.parent_path(), newFolder) && bool(std::ofstream(reservation) << "reserved"),
                "Could not simulate an externally reserved output name");
            const SEL copyOutput = NSSelectorFromString(@"copyOutputPath:");
            require([NSApp sendAction:copyOutput to:workspace from:nil] &&
                [workspace.copiedQueuePath hasPrefix:[newURL.path stringByAppendingString:@"/"]] &&
                ![workspace.copiedQueuePath isEqualToString:plannedPath] &&
                [workspace.copiedQueueMessage isEqualToString:@"Planned output path copied"],
                "Copy Output Path reused a stale plan after an external file occupied its name");
            NSString *recomputedPlan = workspace.copiedQueuePath;
            require([outputFolder sendAction:outputFolder.action to:outputFolder.target] &&
                [plannedOutput() containsString:newPrefix] && ![plannedOutput() isEqualToString:unoccupiedPlan] &&
                [plannedOutput() hasSuffix:recomputedPlan] &&
                table.selectedRow == 0, "Reconfirming Output Folder did not refresh the occupied output name");
            require(fs::remove(reservation) && [outputFolder sendAction:outputFolder.action to:outputFolder.target] &&
                [plannedOutput() isEqualToString:unoccupiedPlan], "Released output name was not restored");
            require(start.enabled && start.bezelColor && !window.attachedSheet,
                "Readable source could not start encoding or Start Queue lacked its accent");
            // Stop before the first completion poll so short fixtures do not
            // race publication on fast Macs. Stop itself uses the real poll.
            workspace.holdQueuePoll = YES;
            WorkspaceSmokeDrag *busyDrag = [[WorkspaceSmokeDrag alloc] init];
            busyDrag.draggingPasteboard = [NSPasteboard pasteboardWithUniqueName];
            busyDrag.draggingSourceOperationMask = NSDragOperationCopy;
            require([busyDrag.draggingPasteboard writeObjects:@[url]], "Could not create active queue drop fixture");
            id<NSDraggingInfo> activeDrop = (id<NSDraggingInfo>)busyDrag;
            require([emptyDrop draggingEntered:activeDrop] == NSDragOperationCopy && emptyDrop.isDropHighlighted,
                "Editable queue did not highlight URL drag");
            require([start sendAction:start.action to:start.target] && !start.enabled,
                "Could not start the cancellable batch");
            require([workspace terminationReply] == NSTerminateLater &&
                [workspace terminationReply] == NSTerminateLater, "Quit did not request a single confirmation");
            NSWindow *quitSheet = window.attachedSheet;
            NSButton *keepEncoding = findButton(quitSheet.contentView, @"Keep Encoding");
            NSButton *stopAndQuit = findButton(quitSheet.contentView, @"Stop and Quit");
            require([keepEncoding.keyEquivalent isEqualToString:@"\r"] &&
                stopAndQuit.hasDestructiveAction && !stopAndQuit.keyEquivalent.length,
                "Quit did not default to keeping the encode running");
            [keepEncoding performClick:nil];
            const auto keepDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            while (window.attachedSheet || !workspace.cancelledTerminationReplies)
            {
                require(std::chrono::steady_clock::now() < keepDeadline, "Keep Encoding did not resolve Quit");
                pump();
            }
            require(workspace.cancelledTerminationReplies == 1 && !workspace.terminationReplies &&
                !start.enabled && findButton(window.contentView, @"Stop").enabled,
                "Cancelling Quit changed the active batch");
            require(!emptyDrop.isDropHighlighted &&
                [emptyDrop draggingUpdated:activeDrop] == NSDragOperationNone &&
                [dataSource tableView:table validateDrop:activeDrop proposedRow:0
                    proposedDropOperation:NSTableViewDropOn] == NSDragOperationNone &&
                ![emptyDrop performDragOperation:activeDrop] &&
                ![dataSource tableView:table acceptDrop:activeDrop row:0 dropOperation:NSTableViewDropOn],
                "Starting encoding did not clear the highlight and reject drops on both queue targets");
            require(![workspace openMediaURLs:@[url]] && table.numberOfRows == 1 && table.selectedRow == 0,
                "An open-file request changed the active queue");
            NSDictionary *presetBeforeBusySearch = [defaults dictionaryForKey:@"AppliedExportPresetState"];
            require([NSApp sendAction:searchPresets to:workspace from:nil] &&
                navigation.selectedSegment == 0 && !searchField.enabled && !searchField.currentEditor,
                "The preset panel could not be revealed read-only while encoding");
            id busyGroup = [presetOutline.dataSource outlineView:presetOutline child:1 ofItem:nil];
            require(![presetOutline.delegate outlineView:presetOutline shouldSelectItem:busyGroup] &&
                ![presetOutline.delegate outlineView:presetOutline shouldCollapseItem:busyGroup] &&
                [(presetBeforeBusySearch ?: @{}) isEqual:([defaults dictionaryForKey:@"AppliedExportPresetState"] ?: @{})],
                "The preset tree was editable while encoding");
            navigation.selectedSegment = 1;
            require([navigation sendAction:navigation.action to:navigation.target],
                "Could not return to Queue after browsing presets during encoding");
            NSButton *pause = findButton(window.contentView, @"Pause");
            [table scrollRowToVisible:0];
            NSView *liveStatusCell = [table viewAtColumn:1 row:0 makeIfNecessary:YES];
            require(pause.enabled && [pause sendAction:pause.action to:pause.target] &&
                [pause.title isEqualToString:@"Resume"], "Pause did not switch to Resume");
            require(liveStatusCell && [table viewAtColumn:1 row:0 makeIfNecessary:NO] == liveStatusCell &&
                hasLabel(liveStatusCell, @"Paused · ", true),
                "A progress update replaced the live status cell or failed to update it");
            NSView *pausedCell = [delegate tableView:table viewForTableColumn:table.tableColumns[1] row:0];
            require(hasLabel(pausedCell, @"Paused · ", true) && hasLabel(pausedCell, @" "),
                "Paused row did not retain its timing line");
            require([pausedCell.toolTip isEqualToString:liveStatusCell.toolTip],
                "Recreating a paused status cell did not reproduce its live tooltip");
            NSView *pausedSource = [delegate tableView:table viewForTableColumn:table.tableColumns[0] row:0];
            require([pausedSource.toolTip containsString:@"Paused · "] &&
                [pausedSource.toolTip isEqualToString:pausedCell.toolTip],
                "Source and Status did not expose the same paused job tooltip");
            NSView *livePausedSource = [table viewAtColumn:0 row:0 makeIfNecessary:NO];
            require(livePausedSource && [livePausedSource.accessibilityHelp isEqualToString:pausedCell.toolTip],
                "The live Source cell did not expose its full path and status to accessibility");
            navigation.selectedSegment = 2;
            require([navigation sendAction:navigation.action to:navigation.target] &&
                findButton(window.contentView, @"Resume") == pause && pause.enabled,
                "The compact Export Settings page hid the active Resume control");
            NSButton *lockedVideo = findButton(window.contentView, @"Video");
            require(lockedVideo.enabled && hasLabel(window.contentView, @"Locked while encoding") &&
                [lockedVideo.accessibilityHelp hasPrefix:@"You can browse sections."],
                "Paused export settings did not explain the edit lock or allowed no section navigation");
            NSMenu *batchQueueMenu = [NSApp.mainMenu itemWithTitle:@"Queue"].submenu;
            const NSInteger pauseMenuIndex = [batchQueueMenu indexOfItemWithTarget:workspace andAction:pause.action];
            require(pauseMenuIndex >= 0, "The Queue menu is missing Pause/Resume");
            NSMenuItem *pauseCommand = [batchQueueMenu itemAtIndex:pauseMenuIndex];
            id<NSMenuItemValidation> pauseMenuValidator = (id<NSMenuItemValidation>)workspace;
            require([pauseMenuValidator validateMenuItem:pauseCommand] &&
                [pauseCommand.title isEqualToString:@"Resume Queue"] &&
                [NSApp sendAction:pauseCommand.action to:pauseCommand.target from:pauseCommand] &&
                [pause.title isEqualToString:@"Pause"] && navigation.selectedSegment == 2 &&
                [pauseMenuValidator validateMenuItem:pauseCommand] && [pauseCommand.title isEqualToString:@"Pause Queue"],
                "Resume from the Queue menu changed the active page or failed to synchronize the controls");
            navigation.selectedSegment = 1;
            require([navigation sendAction:navigation.action to:navigation.target],
                "Could not return to the active queue after resuming");
            NSButton *stop = findButton(window.contentView, @"Stop");
            require(stop.enabled && [window makeFirstResponder:stop] &&
                [stop sendAction:stop.action to:stop.target], "Could not stop the batch");
            NSView *stoppingCell = [delegate tableView:table viewForTableColumn:table.tableColumns[1] row:0];
            require(hasLabel(stoppingCell, @"Stopping… · ", true) && hasLabel(stoppingCell, @" ") &&
                !pause.enabled && !stop.enabled && window.firstResponder == table,
                "Stop did not show the transition, lock the run controls and return focus to the queue");
            NSMenuItem *addWhileStopping = [[NSApp.mainMenu itemWithTitle:@"File"].submenu itemWithTitle:@"Add Files…"];
            NSMenuItem *removeWhileStopping = [[NSApp.mainMenu itemWithTitle:@"Edit"].submenu itemWithTitle:@"Remove Source"];
            require(addWhileStopping && removeWhileStopping &&
                ![pauseMenuValidator validateMenuItem:addWhileStopping] &&
                ![pauseMenuValidator validateMenuItem:removeWhileStopping] &&
                ![pauseMenuValidator validateMenuItem:pauseCommand],
                "Menus allowed importing, removing or resuming before cancellation completed");
            require([emptyDrop draggingUpdated:activeDrop] == NSDragOperationNone &&
                [dataSource tableView:table validateDrop:activeDrop proposedRow:0
                    proposedDropOperation:NSTableViewDropOn] == NSDragOperationNone,
                "Queue accepted drag feedback before cancellation completed");
            workspace.holdQueuePoll = NO;
            const auto cancelDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (!start.enabled)
            {
                require(std::chrono::steady_clock::now() < cancelDeadline, "Stopped batch did not become retryable");
                pump();
            }
            NSView *cancelledCell = [delegate tableView:table viewForTableColumn:table.tableColumns[1] row:0];
            require(hasLabel(cancelledCell, @"Cancelled") && !hasLabel(cancelledCell, @" ") &&
                findProgress(cancelledCell, @"Job progress").hidden && table.selectedRow == 0 &&
                fs::is_empty(newFolder), "Stopped batch kept a progress state, lost selection or published a file");
            require(hasLabel(window.contentView, @"Queue stopped · 1 job cancelled") &&
                !findButton(window.contentView, @"Review Failures") &&
                [pauseMenuValidator validateMenuItem:addWhileStopping] &&
                [pauseMenuValidator validateMenuItem:removeWhileStopping] &&
                ![pauseMenuValidator validateMenuItem:pauseCommand],
                "A clean cancellation did not report the stop or was presented as an error");
            const auto followUp = directory / "follow-up.y4m";
            fs::copy_file(readySource, followUp);
            NSURL *followUpURL = [NSURL fileURLWithFileSystemRepresentation:followUp.c_str()
                isDirectory:NO relativeToURL:nil];
            [busyDrag.draggingPasteboard clearContents];
            require([busyDrag.draggingPasteboard writeObjects:@[followUpURL]], "Could not create the retry drop fixture");
            require([emptyDrop draggingEntered:activeDrop] == NSDragOperationCopy && emptyDrop.isDropHighlighted &&
                [dataSource tableView:table validateDrop:activeDrop proposedRow:0
                    proposedDropOperation:NSTableViewDropOn] == NSDragOperationCopy,
                "Queue did not regain both drop targets after cancellation");
            [emptyDrop draggingExited:activeDrop];
            require([dataSource tableView:table acceptDrop:activeDrop row:0 dropOperation:NSTableViewDropOn] &&
                table.numberOfRows == 2 && table.selectedRow == 0,
                "Dropping onto the cancelled row did not append a second job and preserve selection");
            [busyDrag.draggingPasteboard releaseGlobally];
            const auto secondDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (!start.enabled)
            {
                require(std::chrono::steady_clock::now() < secondDeadline, "Second job did not become ready");
                pump();
            }
            workspace.holdQueuePoll = YES;
            require([start sendAction:start.action to:start.target], "Could not retry the batch");
            const auto nextJobDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            [workspace pollOnce];
            while (!hasLabel(window.contentView, @"Job 2/2", true))
            {
                require(std::chrono::steady_clock::now() < nextJobDeadline, "Batch did not advance to its second job");
                pump();
                [workspace pollOnce];
            }
            require(table.selectedRow == 0 && fs::is_regular_file(reservation),
                "Advancing the active job changed the user's selection or lost the first output");
            NSResponder *focusBeforeBusyContext = window.firstResponder;
            require(table.showContextForRow && !table.showContextForRow(1) &&
                table.selectedRow == 0 && window.firstResponder == focusBeforeBusyContext,
                "Opening a queue context menu while encoding changed selection or focus");
            for (NSMenuItem *item in table.menu.itemArray)
                if (item.action == NSSelectorFromString(@"editTracks:") ||
                    item.action == NSSelectorFromString(@"editRange:") ||
                    item.action == NSSelectorFromString(@"removeSource:"))
                    require(![(id<NSMenuItemValidation>)workspace validateMenuItem:item],
                        "A queue mutation command was enabled while encoding");
            const auto hiddenFirstOutput = newFolder / "temporarily-moved.mkv";
            fs::rename(reservation, hiddenFirstOutput);
            workspace.copiedQueuePath = nil;
            workspace.copiedQueueMessage = @"unexpected progress overwrite";
            require([NSApp sendAction:copyOutput to:workspace from:nil] &&
                [workspace.copiedQueuePath isEqualToString:plannedPath] &&
                workspace.copiedQueueMessage == nil,
                "Copying a completed job's recorded path during a batch changed progress or lost the path");
            require([NSApp sendAction:NSSelectorFromString(@"openOutput:") to:workspace from:nil] &&
                findButton(window.contentView, @"Dismiss") &&
                hasLabel(window.contentView, @"Output file is no longer available.", true) &&
                hasLabel(window.contentView, @"Job 2/2", true),
                "An output-opening error replaced the live batch status");
            fs::rename(hiddenFirstOutput, reservation);
            NSButton *busyLogAction = findButton(findButton(window.contentView, @"Dismiss").superview, @"View Log");
            require(busyLogAction.enabled, "View Log was unavailable during encoding");
            [busyLogAction performClick:nil];
            NSTextView *busyLogView = findEncodingLog(window.contentView);
            require(busyLogView && busyLogView.selectedRange.length &&
                [[busyLogView.string substringWithRange:busyLogView.selectedRange]
                    hasPrefix:@"Output file is no longer available."] &&
                table.selectedRow == 0 && stop.enabled && !window.attachedSheet &&
                hasLabel(window.contentView, @"Job 2/2", true),
                "View Log did not reveal the error nonmodally while preserving the active batch");
            [window makeKeyAndOrderFront:nil];
            NSView *activeJobStatus = [delegate tableView:table viewForTableColumn:table.tableColumns[1] row:1];
            NSProgressIndicator *activeJobProgress = findProgress(activeJobStatus, @"Job progress");
            require(!findProgress(window.contentView, @"Encoding progress") &&
                activeJobProgress && !activeJobProgress.hidden,
                "Encoding must show row progress without a separate batch progress bar");
            captureWorkspace(window, @"06-active-queue-log");
            NSMenuItem *windowLogCommand = [[NSApp.mainMenu itemWithTitle:@"Window"].submenu itemWithTitle:@"Log"];
            require(windowLogCommand && [pauseMenuValidator validateMenuItem:windowLogCommand] &&
                [NSApp sendAction:windowLogCommand.action to:windowLogCommand.target from:windowLogCommand] &&
                window.firstResponder == busyLogView &&
                NSEqualRanges(busyLogView.selectedRange, NSMakeRange(busyLogView.string.length, 0)) &&
                table.selectedRow == 0 && stop.enabled && hasLabel(window.contentView, @"Job 2/2", true),
                "Window > Log did not focus the latest record while preserving the active batch");
            NSView *firstJobStatus = [delegate tableView:table viewForTableColumn:table.tableColumns[1] row:0];
            NSProgressIndicator *firstJobProgress = findProgress(firstJobStatus, @"Job progress");
            require(firstJobProgress && !firstJobProgress.hidden && firstJobProgress.doubleValue == 1,
                "Finished job did not retain its separate full progress meter");
            NSMenuItem *goToActive = [[NSMenuItem alloc] initWithTitle:@"Go to Active Job"
                action:NSSelectorFromString(@"selectActive:") keyEquivalent:@""];
            id<NSMenuItemValidation> menuValidator = (id<NSMenuItemValidation>)workspace;
            navigation.selectedSegment = 2;
            require([navigation sendAction:navigation.action to:navigation.target] &&
                [menuValidator validateMenuItem:goToActive], "Active Job command is not enabled during encoding");
            require([NSApp sendAction:goToActive.action to:workspace from:goToActive] &&
                navigation.selectedSegment == 1 && table.selectedRow == 1 && window.firstResponder == table,
                "Go to Active Job did not reveal and select the second row");
            [table selectRowIndexes:[NSIndexSet indexSetWithIndex:0] byExtendingSelection:NO];
            workspace.holdQueuePoll = NO;
            NSString *finishedPrefix = [NSString stringWithFormat:@"\nOutput: %@/", newURL.path];
            const auto encodeDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (stop.enabled)
            {
                require(!window.attachedSheet, "Starting the software export opened an error sheet");
                require(!hasLabel(window.contentView, @"Could not start encoding.", true),
                    "Starting the software export reported a preflight failure");
                require(std::chrono::steady_clock::now() < encodeDeadline, "Software export did not complete");
                pump();
            }
            NSView *statusCell = [delegate tableView:table viewForTableColumn:table.tableColumns[1] row:0];
            NSProgressIndicator *completedProgress = findProgress(statusCell, @"Job progress");
            require(hasLabel(statusCell, @"✓  Completed · 100%") &&
                [statusCell.toolTip containsString:@"\nCompleted · 100%\n"] &&
                completedProgress && !completedProgress.hidden && completedProgress.doubleValue == completedProgress.maxValue &&
                !hasLabel(statusCell, @"ETA", true) &&
                findButton(window.contentView, @"Open Output").enabled &&
                ![menuValidator validateMenuItem:goToActive] &&
                !findProgress(window.contentView, @"Encoding progress") &&
                !start.enabled && !findButton(window.contentView, @"Pause").enabled &&
                !findButton(window.contentView, @"Stop").enabled && table.selectedRow == 0,
                "Completed export did not restore the terminal queue controls and selection");
            const auto publishedPath = reservation;
            const auto followUpOutput = newFolder / "follow-up_encoded.mkv";
            require(fs::is_regular_file(publishedPath) && fs::file_size(publishedPath) > 0 &&
                fs::is_regular_file(followUpOutput) && fs::file_size(followUpOutput) > 0,
                "Completed batch did not publish both Matroska files");
            require([NSApp sendAction:copyOutput to:workspace from:nil] &&
                [workspace.copiedQueuePath isEqualToString:plannedPath] &&
                [workspace.copiedQueueMessage isEqualToString:@"Output path copied"],
                "Copy Output Path after completion did not use the published file");
            const auto encoded = cine::probe(publishedPath.u8string());
            require(encoded.tracks.size() == 2 &&
                encoded.tracks[0].type == cine::Job::MediaType::Video &&
                encoded.tracks[1].type == cine::Job::MediaType::Audio,
                "Published Matroska file does not contain video and the attached audio track");
            require(encoded.tracks[1].language == "eng" && encoded.tracks[1].title == "Dialogue" &&
                (encoded.tracks[1].disposition & 1), "Export did not preserve the edited language, title and default flag");
            const auto movedOutput = newFolder / "moved-output.mkv";
            fs::rename(publishedPath, movedOutput);
            require([NSApp sendAction:NSSelectorFromString(@"openOutput:") to:workspace from:nil] &&
                hasLabel(window.contentView, @"Output file is no longer available.", true) &&
                !window.attachedSheet && table.selectedRow == 0 &&
                [plannedOutput() containsString:finishedPrefix],
                "A missing output did not report its error or changed the completed job");
            fs::rename(movedOutput, publishedPath);
            const auto laterSource = first.parent_path() / readySource.filename();
            fs::copy_file(readySource, laterSource);
            NSURL *laterURL = [NSURL fileURLWithFileSystemRepresentation:laterSource.c_str()
                isDirectory:NO relativeToURL:nil];
            require(laterURL && [workspace openMediaURLs:@[laterURL]] &&
                table.numberOfRows == 3 && table.selectedRow == 0,
                "Adding an unfinished row did not keep the completed row selected");
            const auto laterPlan = [&](NSInteger row) {
                return [[delegate tableView:table viewForTableColumn:sourceColumn row:row].toolTip
                    hasSuffix:@"/plan_encoded_2.mkv"];
            };
            const auto laterDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (!laterPlan(2))
            {
                require(std::chrono::steady_clock::now() < laterDeadline, "Existing output did not reserve its name");
                pump();
            }
            require([NSApp sendAction:NSSelectorFromString(@"removeCompleted:") to:workspace from:nil] &&
                table.numberOfRows == 1 && table.selectedRow == -1 && !remove.enabled &&
                fs::is_regular_file(publishedPath) && laterPlan(0),
                "Remove Completed Jobs changed selection, the previous export or the remaining plan");
            [table selectRowIndexes:[NSIndexSet indexSetWithIndex:0] byExtendingSelection:NO];
            const auto updatesBeforeNoOp = workspace.controlUpdates;
            require([NSApp sendAction:NSSelectorFromString(@"removeCompleted:") to:workspace from:nil] &&
                table.numberOfRows == 1 && table.selectedRow == 0 && laterPlan(0) &&
                workspace.controlUpdates == updatesBeforeNoOp,
                "Removing completed jobs with none left refreshed or changed the queue");
            [table keyDown:deleteKey];
            id emptyFocus = window.firstResponder;
            require(table.numberOfRows == 0 && [emptyFocus isKindOfClass:NSButton.class] &&
                [((NSButton *)emptyFocus).title isEqualToString:@"Add Files…"],
                "Removing the final row did not return focus to Add Files");

            // Invalidate one input after both rows pass inspection. This
            // exercises a worker failure, not rejection during import.
            const auto failsAtEncode = directory / "fails-at-encode.y4m";
            const auto survivesFailure = directory / "survives-failure.y4m";
            fs::copy_file(readySource, failsAtEncode);
            fs::copy_file(readySource, survivesFailure);
            NSURL *failingURL = [NSURL fileURLWithFileSystemRepresentation:failsAtEncode.c_str()
                isDirectory:NO relativeToURL:nil];
            NSURL *survivingURL = [NSURL fileURLWithFileSystemRepresentation:survivesFailure.c_str()
                isDirectory:NO relativeToURL:nil];
            require(failingURL && survivingURL && [workspace openMediaURLs:@[failingURL, survivingURL]],
                "Could not add the mixed-result batch");
            const auto mixedDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (!start.enabled)
            {
                require(std::chrono::steady_clock::now() < mixedDeadline, "Mixed-result inputs did not become ready");
                pump();
            }
            require(bool(std::ofstream(failsAtEncode, std::ios::trunc) << "not media anymore"),
                "Could not invalidate the inspected source");
            require([start sendAction:start.action to:start.target], "Could not start the mixed-result batch");
            const auto failureDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (!findButton(window.contentView, @"Review Failures"))
            {
                require(std::chrono::steady_clock::now() < failureDeadline, "Completed mixed batch had no failure review");
                pump();
            }
            require(hasLabel(window.contentView, @"Queue finished · 1 job completed", true) &&
                fs::is_regular_file(newFolder / "survives-failure_encoded.mkv") &&
                !fs::exists(newFolder / "fails-at-encode_encoded.mkv"),
                "A failed job prevented the next successful publication or reported the wrong batch result");
            [table selectRowIndexes:[NSIndexSet indexSetWithIndex:1] byExtendingSelection:NO];
            require([NSApp sendAction:NSSelectorFromString(@"selectFailed:") to:workspace from:nil] &&
                table.selectedRow == 0 && window.firstResponder == table &&
                [workspace selectedEntry]->state == "Failed",
                "Select Failed Job did not select and focus the failed queue row");
            [table selectRowIndexes:[NSIndexSet indexSetWithIndex:1] byExtendingSelection:NO];
            [findButton(window.contentView, @"Review Failures") performClick:nil];
            require(table.selectedRow == 0 && [workspace selectedEntry]->state == "Failed",
                "Review Failures did not select the failed job");
            NSTextView *failureLogView = findEncodingLog(window.contentView);
            NSString *failureHeading = [@"Encoding failed for " stringByAppendingString:
                [NSString stringWithUTF8String:failsAtEncode.c_str()]];
            require(!findButton(window.contentView, @"Review Failures") &&
                failureLogView && failureLogView.selectedRange.length == failureHeading.length &&
                NSEqualRanges(failureLogView.selectedRange, [failureLogView.string
                    rangeOfString:failureHeading options:NSBackwardsSearch]),
                "Review Failures did not hide the banner and locate the encoding error in Log");
            [window makeKeyAndOrderFront:nil];
            [table keyDown:deleteKey];
            [table keyDown:deleteKey];
            require(table.numberOfRows == 0, "Could not clear the mixed-result fixtures");

            const auto publishSource = directory / "publish-collision.y4m";
            const auto occupiedOutput = newFolder / "publish-collision_encoded.mkv";
            fs::copy_file(readySource, publishSource);
            NSURL *publishURL = [NSURL fileURLWithFileSystemRepresentation:publishSource.c_str()
                isDirectory:NO relativeToURL:nil];
            require(publishURL && [workspace openMediaURLs:@[publishURL]], "Could not add the publication fixture");
            const auto publishReadyDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (!start.enabled)
            {
                require(std::chrono::steady_clock::now() < publishReadyDeadline, "Publication fixture did not become ready");
                pump();
            }
            workspace.holdQueuePoll = YES;
            require([start sendAction:start.action to:start.target] && stop.enabled,
                "Could not reserve an output for the publication fixture");
            require(bool(std::ofstream(occupiedOutput) << "occupied"), "Could not occupy the reserved output path");
            workspace.holdQueuePoll = NO;
            const auto publishDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (stop.enabled)
            {
                require(std::chrono::steady_clock::now() < publishDeadline, "Publication failure did not settle");
                pump();
            }
            const auto *retainedJob = [workspace selectedEntry];
            require(retainedJob && retainedJob->state == "Save failed" && !retainedJob->complete &&
                fs::is_regular_file(fs::u8path(retainedJob->output)), "Save failure did not retain the encoded file");
            require(cine::probe(retainedJob->output).tracks.size() == 1 &&
                fs::file_size(occupiedOutput) == 8 && findButton(window.contentView, @"Open Recovered File").enabled &&
                [plannedOutput() containsString:@"Encoded file kept at: "],
                "Recovery did not expose playable media or overwrote the occupied destination");
            const auto retainedPath = fs::u8path(retainedJob->output);
            const auto recoveryItem = [&](SEL action) {
                const NSInteger index = [table.menu indexOfItemWithTarget:workspace andAction:action];
                require(index >= 0, "Queue context menu lacks a recovery command");
                NSMenuItem *item = [table.menu itemAtIndex:index];
                require([(id<NSMenuItemValidation>)workspace validateMenuItem:item], "Recovery command is disabled");
                return item;
            };
            require([recoveryItem(NSSelectorFromString(@"openOutput:")).title isEqualToString:@"Open Recovered File"] &&
                [recoveryItem(NSSelectorFromString(@"openOutputFolder:")).title
                    isEqualToString:@"Open Recovered File Folder"], "Recovery menu did not distinguish the retained file");
            NSMenuItem *copyRecovery = recoveryItem(copyOutput);
            require([copyRecovery.title isEqualToString:@"Copy recovered file path"] &&
                [NSApp sendAction:copyRecovery.action to:copyRecovery.target from:copyRecovery] &&
                workspace.copiedQueuePath.fileSystemRepresentation &&
                fs::u8path(workspace.copiedQueuePath.fileSystemRepresentation) == retainedPath &&
                [workspace.copiedQueueMessage isEqualToString:@"Recovered file path copied"],
                "Recovery menu copied the occupied destination instead of the retained file");
            NSButton *reviewPublication = findButton(window.contentView, @"Review Failures");
            require(reviewPublication.enabled, "Save failure has no Review Failures action");
            [reviewPublication performClick:nil];
            NSTextView *publicationLogView = findEncodingLog(window.contentView);
            NSString *publicationHeading = [@"Could not save the export for " stringByAppendingString:
                [NSString stringWithUTF8String:retainedJob->path.c_str()]];
            NSString *retainedRecord = [@"Encoded file kept at: " stringByAppendingString:
                [NSString stringWithUTF8String:retainedPath.c_str()]];
            require(publicationLogView && publicationLogView.selectedRange.length == publicationHeading.length &&
                NSEqualRanges(publicationLogView.selectedRange, [publicationLogView.string
                    rangeOfString:publicationHeading options:NSBackwardsSearch]) &&
                [publicationLogView.string containsString:retainedRecord],
                "Review Failures did not locate the save error and its retained path");
            [window makeKeyAndOrderFront:nil];
            const auto retryOutput = newFolder / "publish-collision_encoded_2.mkv";
            require(start.enabled && [start sendAction:start.action to:start.target],
                "Publication failure did not allow retry");
            const auto publishRetryDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (stop.enabled)
            {
                require(std::chrono::steady_clock::now() < publishRetryDeadline, "Publication retry did not settle");
                pump();
            }
            const auto *retriedJob = [workspace selectedEntry];
            require(retriedJob && retriedJob->complete && fs::is_regular_file(retryOutput) &&
                fs::equivalent(retryOutput, fs::u8path(retriedJob->output)) &&
                fs::is_regular_file(retainedPath) && fs::file_size(occupiedOutput) == 8,
                "Publication retry did not use a new name or preserve the existing files");
            require([recoveryItem(NSSelectorFromString(@"openOutput:")).title isEqualToString:@"Open Output File"] &&
                [recoveryItem(NSSelectorFromString(@"openOutputFolder:")).title isEqualToString:@"Open Output Folder"] &&
                [recoveryItem(copyOutput).title isEqualToString:@"Copy output path"] &&
                [NSApp sendAction:copyRecovery.action to:copyRecovery.target from:copyRecovery] &&
                workspace.copiedQueuePath.fileSystemRepresentation &&
                fs::u8path(workspace.copiedQueuePath.fileSystemRepresentation) == retryOutput &&
                [workspace.copiedQueueMessage isEqualToString:@"Output path copied"],
                "Successful retry kept recovery commands or copied the old retained file");
            [table keyDown:deleteKey];
            require(table.numberOfRows == 0 && fs::is_regular_file(retainedPath) && fs::is_regular_file(retryOutput),
                "Deleting the retried job removed a recovered or published file");

            // Enter termination with a newly queued inspection, without
            // letting the polling timer deliver its result to the UI.
            require([workspace openMediaURLs:@[url]], "Could not enqueue shutdown fixture");
            require([workspace terminationReply] == NSTerminateLater &&
                [workspace terminationReply] == NSTerminateLater, "Termination did not wait for queue drain");
            const auto drainDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (!workspace.terminationReplies)
            {
                require(std::chrono::steady_clock::now() < drainDeadline, "Queue drain did not reply on exit");
                pump();
            }
            pump();
            require(workspace.terminationReplies == 1, "Queue drain replied more than once");

            [window orderOut:nil];
            quittingWorkspace = [[WorkspaceSmokeController alloc] initWithPresetLibraryURL:libraryURL];
            [quittingWorkspace showWindow];
            NSWindow *quitWindow = nil;
            for (NSWindow *candidate in app.windows)
                if (candidate.visible && [candidate.title isEqualToString:@"Cine Encoder"])
                {
                    quitWindow = candidate;
                    break;
                }
            require(quitWindow != nil, "Could not open a workspace for the active quit test");
            const auto quitInput = directory / "quit-during-export.y4m";
            const auto quitOutput = directory / "quit-during-export_encoded.mkv";
            fs::copy_file(readySource, quitInput);
            NSURL *quitURL = [NSURL fileURLWithFileSystemRepresentation:quitInput.c_str()
                isDirectory:NO relativeToURL:nil];
            NSTextField *quitDestination = findField(quitWindow.contentView, @"Output folder");
            quitDestination.stringValue = @"";
            require(quitDestination && [quitDestination sendAction:quitDestination.action to:quitDestination.target] &&
                [quittingWorkspace openMediaURLs:@[quitURL]], "Could not enqueue the active quit fixture");
            NSButton *quitStart = findButton(quitWindow.contentView, @"Start Queue");
            const auto quitReadyDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (!quitStart.enabled)
            {
                require(std::chrono::steady_clock::now() < quitReadyDeadline, "Quit fixture did not become ready");
                pump();
            }
            quittingWorkspace.holdQueuePoll = YES;
            require([quitStart sendAction:quitStart.action to:quitStart.target] && !quitStart.enabled &&
                [quittingWorkspace terminationReply] == NSTerminateLater,
                "Could not request quit during an active encode");
            NSButton *confirmQuit = findButton(quitWindow.attachedSheet.contentView, @"Stop and Quit");
            require(confirmQuit != nil, "Quit confirmation did not offer Stop and Quit");
            [confirmQuit performClick:nil];
            const auto confirmedDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (quitWindow.attachedSheet)
            {
                require(std::chrono::steady_clock::now() < confirmedDeadline, "Quit confirmation did not close");
                pump();
            }
            quittingWorkspace.holdQueuePoll = NO;
            while (!quittingWorkspace.terminationReplies)
            {
                require(std::chrono::steady_clock::now() < confirmedDeadline, "Confirmed Quit did not drain the active queue");
                pump();
            }
            require(quittingWorkspace.terminationReplies == 1 && !quittingWorkspace.cancelledTerminationReplies &&
                fs::is_regular_file(quitInput) && !fs::exists(quitOutput),
                "Confirmed Quit did not preserve the source or published the interrupted encode");

            const auto quitPresetFile = directory / "SmokeQuitPresets.xml";
            cine::savePresets(quitPresetFile.u8string(), {});
            NSURL *quitPresetURL = [NSURL fileURLWithFileSystemRepresentation:quitPresetFile.c_str()
                isDirectory:NO relativeToURL:nil];
            savingWorkspace = [[WorkspaceSmokeController alloc] initWithPresetLibraryURL:quitPresetURL];
            [savingWorkspace showWindow];
            PresetBrowser *savingBrowser = [savingWorkspace valueForKey:@"presetBrowser"];
            const auto quitSaveDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (savingBrowser.working)
            {
                require(std::chrono::steady_clock::now() < quitSaveDeadline, "Quit preset fixture did not load");
                pump();
            }
            [savingBrowser persistPreset:"Save before quit" overwrite:NO];
            require(savingBrowser.working && [savingWorkspace terminationReply] == NSTerminateLater &&
                !savingWorkspace.terminationReplies, "Quit did not wait for the in-flight preset save");
            while (!savingWorkspace.terminationReplies)
            {
                require(std::chrono::steady_clock::now() < quitSaveDeadline, "Quit did not resume after preset save");
                pump();
            }
            require(savingWorkspace.terminationReplies == 1 && !savingWorkspace.cancelledTerminationReplies &&
                cine::loadPresets(quitPresetFile.u8string()).count("Save before quit") == 1,
                "Quit did not complete exactly once with the accepted preset on disk");
        }
        catch (const std::exception &error)
        {
            std::fprintf(stderr, "%s\n", error.what());
            result = 1;
        }
        [workspace shutdown];
        [quittingWorkspace shutdown];
        [savingWorkspace shutdown];
        if (savedSection)
            [defaults setObject:savedSection forKey:sectionKey];
        else
            [defaults removeObjectForKey:sectionKey];
        if (savedBrowser)
            [defaults setObject:savedBrowser forKey:browserKey];
        else
            [defaults removeObjectForKey:browserKey];
        for (NSString *key in exportKeys)
        {
            id value = savedExport[key];
            if (value)
                [defaults setObject:value forKey:key];
            else
                [defaults removeObjectForKey:key];
        }
        std::error_code ignored;
        if (!directory.empty())
            fs::remove_all(directory, ignored);
        return result;
    }
}
