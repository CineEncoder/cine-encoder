// SPDX-License-Identifier: GPL-3.0-or-later
#import "SourceInspector.h"
#import "MediaImport.h"

#include "DisplayUTF8.h"
#include "core/queue.h"
#include "localization.h"
#include "queue_feedback.h"
#include <algorithm>
#include <utility>

namespace
{
NSString *string(const std::string &value)
{
    return [NSString stringWithUTF8String:value.c_str()] ?: @"";
}

NSString *localized(const char *key)
{
    return string(cine::ui::tr(key));
}

NSStackView *stack(NSArray<NSView *> *views, NSUserInterfaceLayoutOrientation orientation)
{
    NSStackView *result = [NSStackView stackViewWithViews:views];
    result.orientation = orientation;
    result.distribution = NSStackViewDistributionFill;
    result.alignment = orientation == NSUserInterfaceLayoutOrientationHorizontal
        ? NSLayoutAttributeCenterY : NSLayoutAttributeLeading;
    result.spacing = 6;
    return result;
}

void fill(NSView *container, NSView *view)
{
    view.translatesAutoresizingMaskIntoConstraints = NO;
    [container addSubview:view];
    [NSLayoutConstraint activateConstraints:@[
        [view.leadingAnchor constraintEqualToAnchor:container.leadingAnchor constant:6],
        [view.trailingAnchor constraintEqualToAnchor:container.trailingAnchor constant:-6],
        [view.topAnchor constraintEqualToAnchor:container.topAnchor constant:6],
        [view.bottomAnchor constraintEqualToAnchor:container.bottomAnchor constant:-6]
    ]];
}

NSTextField *caption(NSString *title)
{
    NSTextField *label = [NSTextField labelWithString:title];
    label.lineBreakMode = NSLineBreakByTruncatingTail;
    [label setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    return label;
}

std::string timecodeDraft(NSString *value)
{
    NSData *bytes = [value dataUsingEncoding:NSUTF8StringEncoding];
    // Preserve embedded NUL so the parser rejects the whole value, not
    // silently accepting the valid-looking prefix.
    return bytes.length ? std::string(static_cast<const char *>(bytes.bytes), bytes.length) : std::string{};
}

bool parseRangePoint(const std::string &input, double duration, double exact, double &point)
{
    // Preserve the exact media duration if the user has not moved this field.
    // Also accept the rounded endpoint displayed by timecode at millisecond precision.
    if (input == cine::timecode(exact))
    {
        point = exact;
        return true;
    }
    const double maximum = std::max(duration, std::round(duration * 1000) / 1000);
    if (!cine::parseTimecode(input, point) || point > maximum)
        return false;
    point = std::min(point, duration);
    return true;
}

struct TrackRow
{
    std::string description, external, tooltip, language, title;
    bool enabled, isDefault;
    bool operator==(const TrackRow &other) const
    {
        return description == other.description && external == other.external &&
            tooltip == other.tooltip && language == other.language &&
            title == other.title && enabled == other.enabled && isDefault == other.isDefault;
    }
};
}

@interface SourceTrackToggle : NSButton
@property(nonatomic) unsigned sourceID;
@property(nonatomic) NSUInteger trackIndex;
@property(nonatomic) SourceTrackField field;
@end
@implementation SourceTrackToggle
@end

@interface SourceTracksTable : NSTableView
@property(nonatomic, copy) BOOL (^toggleSelection)(void);
@end

@implementation SourceTracksTable
- (void)keyDown:(NSEvent *)event
{
    constexpr auto modifiers = NSEventModifierFlagCommand | NSEventModifierFlagOption |
        NSEventModifierFlagControl | NSEventModifierFlagShift;
    if (!(event.modifierFlags & modifiers) && [event.charactersIgnoringModifiers isEqualToString:@" "] &&
        self.toggleSelection && self.toggleSelection())
        return;
    [super keyDown:event];
}
@end

@interface SourceTrackText : NSTextField
@property(nonatomic) unsigned sourceID;
@property(nonatomic) NSUInteger trackIndex;
@property(nonatomic) SourceTrackField field;
@end
@implementation SourceTrackText
@end

@interface SourceTrackDescription : NSTableCellView
@property(nonatomic, strong) NSTextField *formatLabel;
@property(nonatomic, strong) NSTextField *externalLabel;
@end
@implementation SourceTrackDescription
- (void)setBackgroundStyle:(NSBackgroundStyle)style
{
    [super setBackgroundStyle:style];
    const BOOL selected = style == NSBackgroundStyleEmphasized;
    self.formatLabel.textColor = selected ? NSColor.alternateSelectedControlTextColor : NSColor.labelColor;
    self.externalLabel.textColor = selected ? NSColor.alternateSelectedControlTextColor : NSColor.secondaryLabelColor;
}
@end

@interface SourceRangeDocument : NSView
@end
@implementation SourceRangeDocument
- (BOOL)isFlipped { return YES; }
@end

@interface SourceInspector () <NSTableViewDelegate, NSTableViewDataSource, NSTextFieldDelegate, NSTabViewDelegate>
- (BOOL)toggleSelectedTrackUse;
- (void)publishTrackToggle:(NSUInteger)index field:(SourceTrackField)field enabled:(BOOL)enabled;
- (BOOL)stepTimeField:(NSControl *)control editor:(NSTextView *)editor direction:(NSInteger)direction;
@end

@implementation SourceInspector
{
    NSTabView *tabs;
    NSView *inspectorContent;
    NSSegmentedControl *navigation;
    NSTabViewItem *tracksPage;
    NSTabViewItem *rangePage;
    NSTabViewItem *previewPage;
    void (^previewSelectionChanged)(void);
    NSTableView *trackTable;
    NSTextField *sourceLabel;
    NSTextField *sourceDetails;
    NSStackView *sourceHeading;
    NSTextField *trackSummary;
    NSButton *trackExportButton;
    NSString *trackExportField;
    NSButton *externalButton;
    NSButton *openFolderButton;
    NSButton *copyPathButton;
    NSButton *rangeToggle;
    NSButton *resetButton;
    NSTextField *inPoint;
    NSTextField *outPoint;
    NSTextField *playhead;
    NSArray<NSStepper *> *timeSteppers;
    NSButton *markInButton;
    NSButton *markOutButton;
    double playheadPosition;
    NSString *initialPlayheadText;
    BOOL invalidPlayheadDraft;
    NSTextField *rejectedRangeField;
    NSTextField *rangeSummary;
    std::vector<TrackRow> rows;
    std::string sourcePath;
    std::string defaultRange;
    unsigned sourceID;
    bool tracksEditable;
    bool rangeEditable;
    bool rangeAvailable;
    bool publishingEdit;
    bool publishingRange;
    bool committingRange;
    double duration;
    double modelStart;
    double modelEnd;
    bool modelEnabled;
}

- (instancetype)init
{
    self = [super init];
    if (self)
    {
        tabs = [[NSTabView alloc] init];
        tabs.tabViewType = NSNoTabsNoBorder;
        tabs.delegate = self;
        inspectorContent = [[NSView alloc] init];
        navigation = [NSSegmentedControl segmentedControlWithLabels:@[localized("Source"), localized("Source Range")]
            trackingMode:NSSegmentSwitchTrackingSelectOne target:self action:@selector(changeInspectorPage:)];
        [navigation setAccessibilityLabel:localized("Source inspector tabs")];
        [navigation setContentCompressionResistancePriority:NSLayoutPriorityRequired
            forOrientation:NSLayoutConstraintOrientationVertical];
        navigation.translatesAutoresizingMaskIntoConstraints = NO;
        tabs.translatesAutoresizingMaskIntoConstraints = NO;
        [inspectorContent addSubview:navigation];
        [inspectorContent addSubview:tabs];
        [NSLayoutConstraint activateConstraints:@[
            [navigation.topAnchor constraintEqualToAnchor:inspectorContent.topAnchor constant:6],
            [navigation.centerXAnchor constraintEqualToAnchor:inspectorContent.centerXAnchor],
            [tabs.topAnchor constraintEqualToAnchor:navigation.bottomAnchor constant:4],
            [tabs.leadingAnchor constraintEqualToAnchor:inspectorContent.leadingAnchor],
            [tabs.trailingAnchor constraintEqualToAnchor:inspectorContent.trailingAnchor],
            [tabs.bottomAnchor constraintEqualToAnchor:inspectorContent.bottomAnchor]
        ]];
        tracksPage = [self makeSourceTab];
        rangePage = [self makeRangeTab];
        [tabs addTabViewItem:tracksPage];
        [tabs addTabViewItem:rangePage];
        [self syncInspectorNavigation];
        [self updateEntry:nullptr settings:cine::EncodingSettings{} editable:NO];
    }
    return self;
}

- (NSView *)view
{
    return inspectorContent;
}

- (void)syncInspectorNavigation
{
    NSArray<NSTabViewItem *> *items = tabs.tabViewItems;
    navigation.segmentCount = items.count;
    for (NSUInteger index = 0; index < items.count; ++index)
        [navigation setLabel:items[index].label forSegment:index];
    if (tabs.selectedTabViewItem)
        navigation.selectedSegment = [tabs indexOfTabViewItem:tabs.selectedTabViewItem];
}

- (void)changeInspectorPage:(NSSegmentedControl *)sender
{
    const NSInteger index = sender.selectedSegment;
    if (index >= 0 && index < tabs.numberOfTabViewItems)
        [tabs selectTabViewItemAtIndex:index];
}

- (NSTabViewItem *)makeSourceTab
{
    NSTabViewItem *tab = [[NSTabViewItem alloc] initWithIdentifier:@"Source"];
    tab.label = localized("Source");
    tab.view = [[NSView alloc] init];
    sourceLabel = caption(@"");
    sourceLabel.font = [NSFont systemFontOfSize:NSFont.systemFontSize weight:NSFontWeightSemibold];
    sourceDetails = caption(@"");
    sourceDetails.textColor = NSColor.secondaryLabelColor;
    sourceHeading = stack(@[sourceLabel, sourceDetails], NSUserInterfaceLayoutOrientationVertical);
    sourceHeading.spacing = 2;
    [sourceLabel.widthAnchor constraintEqualToAnchor:sourceHeading.widthAnchor].active = YES;
    [sourceDetails.widthAnchor constraintEqualToAnchor:sourceHeading.widthAnchor].active = YES;
    trackSummary = [NSTextField wrappingLabelWithString:@""];
    trackSummary.maximumNumberOfLines = 3;
    trackSummary.lineBreakMode = NSLineBreakByTruncatingTail;
    [trackSummary setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    trackExportButton = [NSButton buttonWithTitle:localized("Audio & subtitles settings")
        target:self action:@selector(openTrackExportSettings:)];
    [trackExportButton setAccessibilityLabel:localized("Open audio and subtitle export settings")];
    trackExportButton.hidden = YES;
    externalButton = [NSButton buttonWithTitle:localized("Add External Tracks…") target:self action:@selector(addExternal:)];
    openFolderButton = [NSButton buttonWithTitle:localized("Open Source Folder") target:self action:@selector(openFolder:)];
    copyPathButton = [NSButton buttonWithTitle:@"" target:self action:@selector(copyPath:)];
    copyPathButton.image = [NSImage imageWithSystemSymbolName:@"doc.on.doc" accessibilityDescription:nil];
    copyPathButton.imagePosition = NSImageOnly;
    copyPathButton.toolTip = localized("Copy source path");
    [copyPathButton setAccessibilityLabel:copyPathButton.toolTip];
    NSStackView *actions = stack(@[externalButton, openFolderButton, copyPathButton],
        NSUserInterfaceLayoutOrientationHorizontal);
    SourceTracksTable *tracks = [[SourceTracksTable alloc] init];
    trackTable = tracks;
    __weak SourceInspector *weakSelf = self;
    tracks.toggleSelection = ^BOOL { return [weakSelf toggleSelectedTrackUse]; };
    trackTable.dataSource = self;
    trackTable.delegate = self;
    trackTable.usesAlternatingRowBackgroundColors = YES;
    trackTable.allowsColumnReordering = NO;
    trackTable.rowHeight = 22;
    trackTable.columnAutoresizingStyle = NSTableViewUniformColumnAutoresizingStyle;
    [trackTable setAccessibilityLabel:localized("Source tracks")];
    [trackTable setAccessibilityHelp:localized("Press Space to toggle Use for the selected track.")];
    const CGFloat widths[] = {44, 200, 75, 100, 53};
    const CGFloat minimums[] = {40, 95, 62, 70, 51};
    NSArray<NSString *> *names = @[@"Use", @"Track", @"Language", @"Track Title", @"Default"];
    for (NSUInteger index = 0; index < names.count; ++index)
    {
        NSTableColumn *column = [[NSTableColumn alloc] initWithIdentifier:names[index]];
        column.title = localized(names[index].UTF8String);
        const CGFloat headerWidth = column.headerCell.cellSize.width + 8;
        column.minWidth = std::max(minimums[index], headerWidth);
        column.width = std::max(widths[index], column.minWidth);
        column.resizingMask = index == 1 ? NSTableColumnAutoresizingMask | NSTableColumnUserResizingMask
            : index == 2 || index == 3 ? NSTableColumnUserResizingMask : NSTableColumnNoResizing;
        [trackTable addTableColumn:column];
    }
    NSScrollView *scroll = [[NSScrollView alloc] init];
    scroll.documentView = trackTable;
    scroll.hasVerticalScroller = YES;
    scroll.hasHorizontalScroller = YES;
    scroll.autohidesScrollers = YES;
    scroll.borderType = NSBezelBorder;
    NSStackView *header = stack(@[sourceHeading, actions, trackSummary, trackExportButton],
        NSUserInterfaceLayoutOrientationVertical);
    NSView *page = tab.view;
    header.translatesAutoresizingMaskIntoConstraints = NO;
    scroll.translatesAutoresizingMaskIntoConstraints = NO;
    [page addSubview:header];
    [page addSubview:scroll];
    NSLayoutConstraint *preferredTrackHeight = [scroll.heightAnchor constraintGreaterThanOrEqualToConstant:42];
    preferredTrackHeight.priority = NSLayoutPriorityDefaultHigh - 1;
    [NSLayoutConstraint activateConstraints:@[
        [header.leadingAnchor constraintEqualToAnchor:page.leadingAnchor constant:6],
        [header.trailingAnchor constraintEqualToAnchor:page.trailingAnchor constant:-6],
        [header.topAnchor constraintEqualToAnchor:page.topAnchor constant:6],
        [sourceHeading.widthAnchor constraintEqualToAnchor:header.widthAnchor],
        [trackSummary.widthAnchor constraintEqualToAnchor:header.widthAnchor],
        [scroll.leadingAnchor constraintEqualToAnchor:header.leadingAnchor],
        [scroll.trailingAnchor constraintEqualToAnchor:header.trailingAnchor],
        [scroll.topAnchor constraintEqualToAnchor:header.bottomAnchor constant:6],
        [scroll.bottomAnchor constraintEqualToAnchor:page.bottomAnchor constant:-6],
        preferredTrackHeight
    ]];
    return tab;
}

- (NSTabViewItem *)makeRangeTab
{
    NSTabViewItem *tab = [[NSTabViewItem alloc] initWithIdentifier:@"Range"];
    tab.label = localized("Source Range");
    tab.view = [[NSView alloc] init];
    rangeToggle = [NSButton checkboxWithTitle:localized("Use range for this file") target:self action:@selector(changeRange:)];
    resetButton = [NSButton buttonWithTitle:localized("Reset Range") target:self action:@selector(resetRange:)];
    playhead = [NSTextField textFieldWithString:@""];
    playhead.delegate = self;
    playhead.placeholderString = @"00:00:00.000";
    [playhead setAccessibilityLabel:localized("Playhead position")];
    playhead.toolTip = [NSString stringWithFormat:@"%@\n%@",
        localized("HH:MM:SS.mmm, MM:SS.mmm or seconds"), localized("Up/Down adjusts by 0.04 seconds.")];
    [playhead setAccessibilityHelp:playhead.toolTip];
    [playhead.widthAnchor constraintEqualToConstant:95].active = YES;
    markInButton = [NSButton buttonWithTitle:localized("Set In Point") target:self action:@selector(markPlayhead:)];
    markOutButton = [NSButton buttonWithTitle:localized("Set Out Point") target:self action:@selector(markPlayhead:)];
    markInButton.toolTip = localized("Set the In point to the current playhead position");
    markOutButton.toolTip = localized("Set the exclusive Out point to the current playhead position");
    resetButton.toolTip = localized("Restore the source boundaries and use queue defaults");
    inPoint = [NSTextField textFieldWithString:@""];
    outPoint = [NSTextField textFieldWithString:@""];
    inPoint.delegate = self;
    outPoint.delegate = self;
    inPoint.placeholderString = @"00:00:00.000";
    outPoint.placeholderString = inPoint.placeholderString;
    [inPoint setAccessibilityLabel:localized("In")];
    [outPoint setAccessibilityLabel:localized("Out (exclusive)")];
    inPoint.toolTip = outPoint.toolTip = playhead.toolTip;
    constexpr CGFloat boundaryFieldWidth = 95;
    [inPoint.widthAnchor constraintEqualToConstant:boundaryFieldWidth].active = YES;
    [outPoint.widthAnchor constraintEqualToConstant:boundaryFieldWidth].active = YES;
    NSMutableArray<NSStepper *> *steppers = [NSMutableArray array];
    NSMutableArray<NSStackView *> *inputs = [NSMutableArray array];
    for (NSTextField *field in @[playhead, inPoint, outPoint])
    {
        NSStepper *stepper = [[NSStepper alloc] init];
        stepper.minValue = -1;
        stepper.maxValue = 1;
        stepper.increment = 1;
        stepper.integerValue = 0;
        stepper.valueWraps = NO;
        stepper.autorepeat = YES;
        stepper.tag = steppers.count;
        stepper.target = self;
        stepper.action = @selector(stepTime:);
        stepper.toolTip = field.toolTip;
        [stepper setAccessibilityLabel:string(cine::ui::formatText("Adjust {}", {field.accessibilityLabel.UTF8String}))];
        [steppers addObject:stepper];
        NSStackView *input = stack(@[field, stepper], NSUserInterfaceLayoutOrientationHorizontal);
        input.spacing = 2;
        [inputs addObject:input];
    }
    timeSteppers = [steppers copy];
    NSTextField *inLabel = caption(localized("In"));
    NSTextField *outLabel = caption(localized("Out (exclusive)"));
    NSGridView *boundaries = [NSGridView gridViewWithViews:@[
        @[inLabel, inputs[1], markInButton],
        @[outLabel, inputs[2], markOutButton]
    ]];
    boundaries.columnSpacing = 8;
    boundaries.rowSpacing = 6;
    boundaries.xPlacement = NSGridCellPlacementLeading;
    boundaries.yPlacement = NSGridCellPlacementCenter;
    rangeSummary = [NSTextField wrappingLabelWithString:@""];
    NSTextField *hint = [NSTextField wrappingLabelWithString:[NSString stringWithFormat:@"%@\n%@",
        localized("The enabled range overrides the queue trim defaults for this file."),
        localized("Stream copy cuts at keyframes. Select a video encoder for precise cuts.")]];
    hint.textColor = NSColor.secondaryLabelColor;
    NSStackView *content = stack(@[
        stack(@[caption(localized("Playhead")), inputs[0]],
            NSUserInterfaceLayoutOrientationHorizontal),
        stack(@[rangeToggle, resetButton], NSUserInterfaceLayoutOrientationHorizontal),
        boundaries,
        rangeSummary, hint], NSUserInterfaceLayoutOrientationVertical);
    NSScrollView *scroll = [[NSScrollView alloc] init];
    scroll.hasVerticalScroller = YES;
    scroll.autohidesScrollers = YES;
    scroll.drawsBackground = NO;
    NSView *document = [[SourceRangeDocument alloc] init];
    scroll.documentView = document;
    document.translatesAutoresizingMaskIntoConstraints = NO;
    fill(tab.view, scroll);
    fill(document, content);
    [NSLayoutConstraint activateConstraints:@[
        [document.leadingAnchor constraintEqualToAnchor:scroll.contentView.leadingAnchor],
        [document.topAnchor constraintEqualToAnchor:scroll.contentView.topAnchor],
        [document.widthAnchor constraintEqualToAnchor:scroll.contentView.widthAnchor]
    ]];
    [rangeSummary.widthAnchor constraintEqualToAnchor:content.widthAnchor].active = YES;
    [hint.widthAnchor constraintEqualToAnchor:content.widthAnchor].active = YES;
    return tab;
}

- (void)installPreviewView:(NSView *)view selectionChanged:(void (^)(void))selectionChanged
{
    if (previewPage)
        return;
    previewSelectionChanged = [selectionChanged copy];
    previewPage = [[NSTabViewItem alloc] initWithIdentifier:@"preview"];
    previewPage.label = localized("Preview");
    NSView *page = [[NSView alloc] init];
    fill(page, view);
    previewPage.view = page;
    [tabs insertTabViewItem:previewPage atIndex:0];
    [tabs selectTabViewItem:previewPage];
    [self syncInspectorNavigation];
}

- (void)installLogView:(NSView *)view
{
    NSTabViewItem *item = [[NSTabViewItem alloc] initWithIdentifier:@"log"];
    item.label = localized("Log");
    NSView *page = [[NSView alloc] init];
    fill(page, view);
    item.view = page;
    [tabs addTabViewItem:item];
    [self syncInspectorNavigation];
}

- (void)showLog
{
    [tabs selectTabViewItemWithIdentifier:@"log"];
}

- (void)tabView:(NSTabView *)tabView didSelectTabViewItem:(NSTabViewItem *)item
{
    [self syncInspectorNavigation];
    if (previewSelectionChanged)
        previewSelectionChanged();
}

- (void)showPreview
{
    if (previewPage)
        [tabs selectTabViewItem:previewPage];
}

- (void)showTracks
{
    [tabs selectTabViewItem:tracksPage];
}

- (void)showRange
{
    [tabs selectTabViewItem:rangePage];
}

- (void)focusRangeToggle
{
    [self showRange];
    if (rangeToggle.enabled)
    {
        [rangeToggle scrollRectToVisible:rangeToggle.bounds];
        [tabs.window makeFirstResponder:rangeToggle];
    }
}

- (void)focusTrackEditorAtRow:(NSInteger)row
{
    [tabs selectTabViewItem:tracksPage];
    if (tracksEditable && row >= 0 && row < trackTable.numberOfRows &&
        [tabs.window makeFirstResponder:trackTable])
    {
        [trackTable selectRowIndexes:[NSIndexSet indexSetWithIndex:static_cast<NSUInteger>(row)]
            byExtendingSelection:NO];
        [trackTable scrollRowToVisible:row];
        return;
    }
    NSButton *target = externalButton.enabled ? externalButton : openFolderButton;
    if (target.enabled)
    {
        [target scrollRectToVisible:target.bounds];
        [tabs.window makeFirstResponder:target];
    }
}

- (void)focusRangeEnd
{
    [tabs selectTabViewItem:rangePage];
    if (outPoint.enabled && [tabs.window makeFirstResponder:outPoint])
    {
        [outPoint scrollRectToVisible:outPoint.bounds];
        [outPoint selectText:nil];
    }
}

- (void)updateEntry:(const cine::QueueEntry *)entry settings:(const cine::EncodingSettings &)settings
    editable:(BOOL)editable
{
    const unsigned id = entry ? entry->id : 0;
    const bool selectionChanged = id != sourceID;
    if (selectionChanged)
    {
        invalidPlayheadDraft = NO;
        initialPlayheadText = nil;
    }
    const bool nextTracksEditable = editable && entry && entry->ready;
    const bool editabilityChanged = nextTracksEditable != tracksEditable;
    sourceID = id;
    sourcePath = entry ? entry->path : "";
    const auto path = std::filesystem::u8path(sourcePath);
    const auto detail = !entry ? std::string{} : entry->ready ? cine::sourceFileDetails(entry->info) : entry->state;
    sourceHeading.hidden = !entry;
    sourceLabel.stringValue = entry ? CineDisplayUTF8(path.filename().u8string()) : @"";
    sourceDetails.stringValue = CineDisplayUTF8(detail);
    sourceDetails.hidden = detail.empty();
    sourceLabel.toolTip = entry ? CineDisplayUTF8(sourcePath + "\n" + detail) : nil;
    sourceDetails.toolTip = sourceLabel.toolTip;
    openFolderButton.enabled = entry != nullptr;
    copyPathButton.enabled = entry != nullptr;
    externalButton.enabled = nextTracksEditable && !entry->loading;
    tracksEditable = nextTracksEditable;
    std::vector<TrackRow> next;
    if (entry)
        for (const auto &selection : entry->tracks)
        {
            const auto &track = selection.track;
            const char *type = track.type == cine::Job::MediaType::Video ? "Video" :
                track.type == cine::Job::MediaType::Audio ? "Audio" : "Subtitle";
            const auto kind = std::string(type) + " " + std::to_string(track.ordinal + 1);
            const bool excluded = !settings.includesTrack(track.type);
            auto description = kind;
            if (excluded)
                description += " · Off in export";
            const auto format = cine::sourceTrackFormat(track);
            const auto formatSuffix = format.empty() ? std::string{} : " · " + format;
            description += formatSuffix;
            const auto input = static_cast<std::size_t>(selection.input);
            const std::string inputPath = input < entry->inputs.size() ? entry->inputs[input] : sourcePath;
            const auto external = input ? cine::ui::tr("External: ") + std::filesystem::u8path(inputPath).filename().u8string()
                                        : std::string{};
            auto tooltip = kind + formatSuffix + "\n" + inputPath;
            if (excluded)
                tooltip += "\nOff in export";
            if (!track.language.empty())
                tooltip += "\nLanguage: " + track.language;
            if (!track.title.empty())
                tooltip += "\nTitle: " + track.title;
            next.push_back({description, external, std::move(tooltip), track.language, track.title,
                selection.enabled, bool(track.disposition & 1)});
        }
    // An end-edit callback can synchronously refresh our model while AppKit is
    // still dismissing the field editor. The visible cell already has this value.
    if (selectionChanged || editabilityChanged || next != rows)
    {
        const auto previousCount = rows.size();
        const bool appendOnly = !selectionChanged && !editabilityChanged &&
            next.size() > previousCount && std::equal(rows.begin(), rows.end(), next.begin());
        const bool reload = selectionChanged || editabilityChanged || next.size() != rows.size() || !publishingEdit;
        // External inspections append tracks to the same source without
        // moving existing indexes. Preserve selection across that update.
        NSMutableIndexSet *selection = !selectionChanged ? [trackTable.selectedRowIndexes mutableCopy] : nil;
        if (selection.count && selection.lastIndex >= next.size())
            [selection removeIndexesInRange:NSMakeRange(next.size(), selection.lastIndex - next.size() + 1)];
        NSMutableIndexSet *newHeights = [NSMutableIndexSet indexSet];
        if (!reload)
            for (std::size_t i = 0; i < next.size(); ++i)
            {
                if (next[i].tooltip == rows[i].tooltip)
                    continue;
                NSString *help = CineDisplayUTF8(next[i].tooltip);
                for (NSInteger column = 0; column < trackTable.numberOfColumns; ++column)
                {
                    NSView *cell = [trackTable viewAtColumn:column row:static_cast<NSInteger>(i) makeIfNecessary:NO];
                    cell.toolTip = help;
                    NSView *accessible = [cell isKindOfClass:SourceTrackDescription.class]
                        ? ((SourceTrackDescription *)cell).formatLabel : cell;
                    [accessible setAccessibilityHelp:help];
                }
            }
        if (reload && !appendOnly)
            for (std::size_t i = 0; i < next.size() && i < rows.size(); ++i)
                if (next[i].external.empty() != rows[i].external.empty())
                    [newHeights addIndex:i];
        rows = std::move(next);
        if (appendOnly)
            [trackTable insertRowsAtIndexes:[NSIndexSet indexSetWithIndexesInRange:
                NSMakeRange(previousCount, rows.size() - previousCount)] withAnimation:NSTableViewAnimationEffectNone];
        else if (reload)
        {
            [trackTable reloadData];
            if (newHeights.count)
                [trackTable noteHeightOfRowsWithIndexesChanged:newHeights];
            if (selection.count)
                [trackTable selectRowIndexes:selection byExtendingSelection:NO];
            else if (trackTable.selectedRow >= 0)
                [trackTable deselectAll:nil];
        }
    }
    const auto summary = entry && !entry->inspectionError.empty() ? entry->inspectionError
        : !rows.empty() ? cine::sourceTrackExportSummary(*entry, settings)
        : cine::sourceTracksHint(entry != nullptr, entry && entry->loading);
    const bool warning = entry && (!entry->inspectionError.empty() ||
        (!rows.empty() && (!cine::hasEnabledOutputTrack(*entry, settings) ||
            !cine::audioContainerHint(*entry, settings).empty() ||
            !cine::subtitleContainerHint(*entry, settings).empty())));
    const char *field = entry ? cine::trackExportSettingsTarget(*entry, settings) : nullptr;
    trackExportField = field ? string(field) : nil;
    trackExportButton.hidden = !trackExportField;
    trackExportButton.enabled = editable && trackExportField != nil;
    trackSummary.stringValue = CineDisplayUTF8(summary);
    trackSummary.selectable = entry && !entry->inspectionError.empty();
    trackSummary.toolTip = trackSummary.stringValue;
    trackSummary.textColor = warning ? NSColor.systemRedColor : NSColor.labelColor;

    const bool available = entry && entry->ready && entry->info.duration > 0;
    rangeEditable = editable && available;
    if (!available)
        invalidPlayheadDraft = NO;
    rangeToggle.enabled = rangeEditable;
    resetButton.enabled = rangeEditable;
    inPoint.enabled = rangeEditable;
    outPoint.enabled = rangeEditable;
    playhead.enabled = markInButton.enabled = markOutButton.enabled = rangeEditable;
    for (NSStepper *stepper in timeSteppers)
        stepper.enabled = rangeEditable;
    if (available)
        [self updatePlayheadForSource:id seconds:entry->cursor];
    else
        playhead.stringValue = @"";
    if (selectionChanged)
        if (NSText *editor = playhead.currentEditor)
        {
            NSString *newPosition = available ? string(cine::timecode(playheadPosition)) : @"";
            playhead.stringValue = newPosition;
            editor.string = newPosition;
            initialPlayheadText = newPosition;
        }
    defaultRange = available ? cine::sourceDefaultRangeSummary(settings) :
        cine::sourceRangeHint(entry != nullptr, entry && entry->loading, false);
    const double nextDuration = available ? entry->info.duration : 0;
    const double nextStart = available ? entry->trimStart : 0;
    const double nextEnd = available ? entry->trimEnd : 0;
    const bool nextEnabled = available && entry->trimEnabled;
    const bool modelChanged = selectionChanged || available != rangeAvailable || duration != nextDuration ||
        modelStart != nextStart || modelEnd != nextEnd || modelEnabled != nextEnabled;
    duration = nextDuration;
    modelStart = nextStart;
    modelEnd = nextEnd;
    modelEnabled = nextEnabled;
    rangeAvailable = available;
    if (selectionChanged || (modelChanged && !publishingRange))
    {
        rejectedRangeField = nil;
        rangeToggle.state = modelEnabled ? NSControlStateValueOn : NSControlStateValueOff;
        inPoint.stringValue = available ? string(cine::timecode(modelStart)) : @"";
        outPoint.stringValue = available ? string(cine::timecode(modelEnd)) : @"";
        if (selectionChanged)
            for (NSTextField *boundary in @[inPoint, outPoint])
                if (NSText *editor = boundary.currentEditor)
                    editor.string = boundary.stringValue;
    }
    if (!publishingRange && !invalidPlayheadDraft && !rejectedRangeField)
    {
        const bool bad = modelEnabled && modelEnd <= modelStart;
        [self setRangeMessage:modelEnabled ? (bad ? "Out must be after In." :
            cine::sourceSelectedRangeSummary(modelStart, modelEnd)) : defaultRange error:bad];
    }
}

- (void)setRangeMessage:(const std::string &)message error:(BOOL)error
{
    rangeSummary.stringValue = localized(message.c_str());
    rangeSummary.hidden = message.empty();
    rangeSummary.toolTip = rangeSummary.stringValue;
    rangeSummary.textColor = error ? NSColor.systemRedColor : NSColor.labelColor;
}

- (void)restoreRangeMessage
{
    if (rejectedRangeField)
        [self setRangeMessage:cine::timecodeInputHint(rejectedRangeField == inPoint ? "In" : "Out", duration)
            error:YES];
    else if (invalidPlayheadDraft)
        [self setRangeMessage:cine::timecodeInputHint("Playhead", duration) error:YES];
    else
    {
        const bool bad = modelEnabled && modelEnd <= modelStart;
        [self setRangeMessage:modelEnabled ? (bad ? "Out must be after In." :
            cine::sourceSelectedRangeSummary(modelStart, modelEnd)) : defaultRange error:bad];
    }
}

- (NSInteger)numberOfRowsInTableView:(NSTableView *)table
{
    return static_cast<NSInteger>(rows.size());
}

- (CGFloat)tableView:(NSTableView *)table heightOfRow:(NSInteger)row
{
    return row >= 0 && static_cast<std::size_t>(row) < rows.size() && !rows[row].external.empty()
        ? 36 : 22;
}

- (NSView *)tableView:(NSTableView *)table viewForTableColumn:(NSTableColumn *)column row:(NSInteger)index
{
    if (index < 0 || static_cast<std::size_t>(index) >= rows.size())
        return nil;
    const auto &track = rows[static_cast<std::size_t>(index)];
    NSString *name = column.identifier;
    NSString *tooltip = CineDisplayUTF8(track.tooltip);
    if ([name isEqualToString:@"Use"] || [name isEqualToString:@"Default"])
    {
        const bool use = [name isEqualToString:@"Use"];
        SourceTrackToggle *cell = [table makeViewWithIdentifier:name owner:self];
        if (!cell)
        {
            cell = [[SourceTrackToggle alloc] init];
            [cell setButtonType:NSButtonTypeSwitch];
            cell.title = @"";
            cell.target = self;
            cell.action = @selector(toggleTrack:);
            cell.identifier = name;
        }
        cell.sourceID = sourceID;
        cell.trackIndex = static_cast<NSUInteger>(index);
        cell.field = use ? SourceTrackFieldEnabled : SourceTrackFieldDefault;
        cell.state = (use ? track.enabled : track.isDefault) ? NSControlStateValueOn : NSControlStateValueOff;
        cell.enabled = tracksEditable;
        [cell setAccessibilityLabel:[NSString stringWithFormat:@"%@ · %@", name, CineDisplayUTF8(track.description)]];
        cell.toolTip = tooltip;
        [cell setAccessibilityHelp:tooltip];
        return cell;
    }
    if ([name isEqualToString:@"Track"])
    {
        SourceTrackDescription *cell = [table makeViewWithIdentifier:name owner:self];
        if (!cell)
        {
            cell = [[SourceTrackDescription alloc] init];
            cell.identifier = name;
            cell.formatLabel = caption(@"");
            cell.externalLabel = caption(@"");
            cell.externalLabel.font = [NSFont systemFontOfSize:10];
            cell.externalLabel.textColor = NSColor.secondaryLabelColor;
            NSStackView *lines = stack(@[cell.formatLabel, cell.externalLabel], NSUserInterfaceLayoutOrientationVertical);
            lines.spacing = 0;
            lines.translatesAutoresizingMaskIntoConstraints = NO;
            [cell addSubview:lines];
            [NSLayoutConstraint activateConstraints:@[
                [lines.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor constant:2],
                [lines.trailingAnchor constraintEqualToAnchor:cell.trailingAnchor constant:-2],
                [lines.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor],
                [cell.formatLabel.widthAnchor constraintEqualToAnchor:lines.widthAnchor],
                [cell.externalLabel.widthAnchor constraintEqualToAnchor:lines.widthAnchor]
            ]];
        }
        cell.formatLabel.stringValue = CineDisplayUTF8(track.description);
        cell.externalLabel.stringValue = CineDisplayUTF8(track.external);
        cell.externalLabel.hidden = track.external.empty();
        cell.toolTip = tooltip;
        [cell.formatLabel setAccessibilityHelp:tooltip];
        return cell;
    }
    const bool language = [name isEqualToString:@"Language"];
    SourceTrackText *cell = [table makeViewWithIdentifier:name owner:self];
    if (!cell)
    {
        cell = [[SourceTrackText alloc] init];
        cell.identifier = name;
        cell.bezeled = NO;
        cell.drawsBackground = NO;
        cell.delegate = self;
    }
    cell.sourceID = sourceID;
    cell.trackIndex = static_cast<NSUInteger>(index);
    cell.field = language ? SourceTrackFieldLanguage : SourceTrackFieldTitle;
    cell.stringValue = CineDisplayUTF8(language ? track.language : track.title);
    cell.editable = tracksEditable;
    cell.selectable = YES;
    [cell setAccessibilityLabel:[NSString stringWithFormat:@"%@ · %@", name, CineDisplayUTF8(track.description)]];
    cell.toolTip = tooltip;
    [cell setAccessibilityHelp:tooltip];
    return cell;
}

- (void)openTrackExportSettings:(id)sender
{
    if (trackExportButton.enabled && !trackExportButton.hidden && trackExportField && self.showTrackExportSettings)
        self.showTrackExportSettings(trackExportField);
}

- (void)toggleTrack:(SourceTrackToggle *)sender
{
    if (sender.sourceID != sourceID || sender.trackIndex >= rows.size())
        return;
    const auto &row = rows[sender.trackIndex];
    const bool previous = sender.field == SourceTrackFieldEnabled ? row.enabled : row.isDefault;
    if (!tracksEditable || !self.editTrackHandler)
    {
        sender.state = previous ? NSControlStateValueOn : NSControlStateValueOff;
        return;
    }
    const bool enabled = sender.state == NSControlStateValueOn;
    if (previous == enabled)
        return;
    [self publishTrackToggle:sender.trackIndex field:sender.field enabled:enabled];
}

- (BOOL)toggleSelectedTrackUse
{
    const NSInteger row = trackTable.selectedRow;
    if (row < 0 || static_cast<std::size_t>(row) >= rows.size())
        return NO;
    if (tracksEditable && self.editTrackHandler)
        [self publishTrackToggle:static_cast<NSUInteger>(row) field:SourceTrackFieldEnabled enabled:!rows[row].enabled];
    return YES;
}

- (void)publishTrackToggle:(NSUInteger)index field:(SourceTrackField)field enabled:(BOOL)enabled
{
    publishingEdit = true;
    self.editTrackHandler(sourceID, index, field, enabled ? @"1" : @"0");
    publishingEdit = false;
}

- (void)updatePlayheadForSource:(unsigned)identifier seconds:(double)seconds
{
    if (sourceID != identifier)
        return;
    playheadPosition = seconds;
    if (!playhead.currentEditor && !invalidPlayheadDraft)
        playhead.stringValue = string(cine::timecode(seconds));
}

- (void)markPlayhead:(NSButton *)sender
{
    if (!rangeEditable || !self.markRangePlayhead)
        return;
    const unsigned target = sourceID;
    if (playhead.currentEditor && ![tabs.window makeFirstResponder:nil])
        return;
    if (sourceID != target || !rangeEditable || !self.markRangePlayhead)
        return;
    if (invalidPlayheadDraft)
    {
        [tabs.window makeFirstResponder:playhead];
        [playhead selectText:nil];
        return;
    }
    self.markRangePlayhead(target, sender == markOutButton, playheadPosition);
}

- (void)controlTextDidBeginEditing:(NSNotification *)notification
{
    if (notification.object == playhead)
        initialPlayheadText = [playhead.stringValue copy];
}

- (BOOL)control:(NSControl *)control textView:(NSTextView *)editor doCommandBySelector:(SEL)command
{
    if ((control != playhead && control != inPoint && control != outPoint) ||
        (command != @selector(moveUp:) && command != @selector(moveDown:)))
        return NO;
    return [self stepTimeField:control editor:editor direction:command == @selector(moveUp:) ? 1 : -1];
}

- (void)stepTime:(NSStepper *)sender
{
    const NSInteger direction = sender.integerValue;
    sender.integerValue = 0;
    if (!direction || sender.tag < 0 || sender.tag >= 3)
        return;
    NSTextField *field = (@[playhead, inPoint, outPoint])[sender.tag];
    [self stepTimeField:field editor:(NSTextView *)field.currentEditor direction:direction];
}

- (BOOL)stepTimeField:(NSControl *)control editor:(NSTextView *)editor direction:(NSInteger)direction
{
    if (!rangeEditable)
        return NO;
    const bool seeking = control == playhead;
    if (!seeking && !self.editRangeHandler)
        return NO;
    const double exact = seeking ? playheadPosition : control == inPoint ? modelStart : modelEnd;
    double point = 0;
    NSString *draft = editor ? editor.string : control.stringValue;
    if (seeking && editor && !invalidPlayheadDraft && [draft isEqualToString:initialPlayheadText])
        point = exact; // Playback may have advanced since the untouched editor opened.
    else if (!parseRangePoint(timecodeDraft(draft), duration, exact, point))
    {
        NSBeep();
        return YES;
    }
    // GTK uses the same 40 ms increment for each of its timecode spin buttons.
    const double stepped = std::clamp(point + direction * 0.04, 0.0, duration);
    NSString *formatted = string(cine::timecode(stepped));
    control.stringValue = formatted;
    editor.string = formatted;
    [editor setSelectedRange:NSMakeRange(formatted.length, 0)];
    if (seeking)
    {
        invalidPlayheadDraft = NO;
        initialPlayheadText = formatted;
        [self updatePlayheadForSource:sourceID seconds:stepped];
        [self restoreRangeMessage];
        if (self.seekRangePlayhead)
            self.seekRangePlayhead(sourceID, stepped);
    }
    else
        [self applyRangeWithSteppedField:control value:stepped];
    return YES;
}

- (void)controlTextDidEndEditing:(NSNotification *)notification
{
    id sender = notification.object;
    NSString *originalPlayhead = sender == playhead ? initialPlayheadText : nil;
    if (sender == playhead)
        initialPlayheadText = nil;
    const bool cancelled = [notification.userInfo[@"NSTextMovement"] integerValue] == NSCancelTextMovement;
    if ([sender isKindOfClass:SourceTrackText.class])
    {
        SourceTrackText *field = sender;
        if (field.sourceID == sourceID && field.trackIndex < rows.size())
        {
            const auto &row = rows[field.trackIndex];
            NSString *previous = CineDisplayUTF8(field.field == SourceTrackFieldLanguage ? row.language : row.title);
            if (!tracksEditable || !self.editTrackHandler || cancelled)
            {
                field.stringValue = previous;
                return;
            }
            if ([field.stringValue isEqualToString:previous])
                return;
            publishingEdit = true;
            self.editTrackHandler(field.sourceID, field.trackIndex, field.field, field.stringValue);
            publishingEdit = false;
        }
    }
    else if (cancelled && (sender == inPoint || sender == outPoint || sender == playhead))
    {
        if (sender == playhead)
            invalidPlayheadDraft = NO;
        NSTextField *field = sender;
        if (rejectedRangeField == field)
            rejectedRangeField = nil;
        const double value = sender == inPoint ? modelStart : sender == outPoint ? modelEnd : playheadPosition;
        field.stringValue = rangeAvailable ? string(cine::timecode(value)) : @"";
        [self restoreRangeMessage];
    }
    else if (sender == playhead && rangeEditable)
    {
        if (!invalidPlayheadDraft &&
            [playhead.stringValue isEqualToString:originalPlayhead ?: string(cine::timecode(playheadPosition))])
        {
            playhead.stringValue = string(cine::timecode(playheadPosition));
            return;
        }
        double target = 0;
        const BOOL wasInvalid = invalidPlayheadDraft;
        invalidPlayheadDraft = !parseRangePoint(timecodeDraft(playhead.stringValue),
            duration, playheadPosition, target);
        if (invalidPlayheadDraft)
        {
            [self restoreRangeMessage];
            return;
        }
        [self updatePlayheadForSource:sourceID seconds:target];
        if (wasInvalid)
            [self restoreRangeMessage];
        if (self.seekRangePlayhead)
            self.seekRangePlayhead(sourceID, target);
    }
    else if (!committingRange && (sender == inPoint || sender == outPoint))
        [self applyRange];
}

- (NSTextField *)applyRange
{
    return [self applyRangeWithSteppedField:nil value:0];
}

- (NSTextField *)applyRangeWithSteppedField:(NSControl *)field value:(double)value
{
    if (!rangeEditable || !self.editRangeHandler)
        return nil;
    const bool enabled = rangeToggle.state == NSControlStateValueOn;
    double start = 0, end = 0;
    const auto input = [](NSTextField *field) -> std::string {
        NSString *draft = field.currentEditor.string ?: field.stringValue;
        return timecodeDraft(draft);
    };
    bool startOK = true;
    if (field == inPoint)
        start = value;
    else
        startOK = parseRangePoint(input(inPoint), duration, modelStart, start);
    const auto outText = input(outPoint);
    bool endOK = true;
    if (field == outPoint)
        end = value;
    else if (outText == cine::timecode(duration) && outText != cine::timecode(modelEnd))
        end = duration;
    else
        endOK = parseRangePoint(outText, duration, modelEnd, end);
    if (!startOK || !endOK)
    {
        // A rejected edit must not replace the source's last valid timecodes.
        inPoint.stringValue = string(cine::timecode(modelStart));
        outPoint.stringValue = string(cine::timecode(modelEnd));
        for (NSTextField *boundary in @[inPoint, outPoint])
            if (NSText *editor = boundary.currentEditor)
                editor.string = boundary.stringValue;
        rangeToggle.state = modelEnabled ? NSControlStateValueOn : NSControlStateValueOff;
        [self setRangeMessage:cine::timecodeInputHint(startOK ? "Out" : "In", duration) error:YES];
        rejectedRangeField = startOK ? outPoint : inPoint;
        return rejectedRangeField;
    }
    rejectedRangeField = nil;
    const bool bad = enabled && end <= start;
    [self setRangeMessage:enabled ? (bad ? "Out must be after In." :
        cine::sourceSelectedRangeSummary(start, end)) : defaultRange error:bad];
    publishingRange = true;
    if (enabled != modelEnabled || start != modelStart || end != modelEnd)
        self.editRangeHandler(sourceID, enabled, start, end);
    publishingRange = false;
    return bad ? outPoint : nil;
}

- (BOOL)commitEdits
{
    NSWindow *window = tabs.window;
    NSResponder *responder = window.firstResponder;
    BOOL revisedRejectedField = NO;
    if ([responder isKindOfClass:NSTextView.class] && ((NSTextView *)responder).fieldEditor)
    {
        id owner = ((NSTextView *)responder).delegate;
        if (rejectedRangeField && owner == rejectedRangeField)
        {
            const auto previous = rejectedRangeField == inPoint ? modelStart : modelEnd;
            revisedRejectedField = ![((NSTextView *)responder).string
                isEqualToString:string(cine::timecode(previous))];
        }
        if ([owner isKindOfClass:SourceTrackText.class] || owner == inPoint || owner == outPoint)
        {
            committingRange = true;
            const BOOL ended = [window makeFirstResponder:nil];
            committingRange = false;
            if (!ended)
                return NO;
        }
    }
    // A click on Start can end editing before the action arrives. Don't
    // mistake the restored timecode for acceptance of a rejected draft.
    NSTextField *invalidField = rangeEditable && rejectedRangeField && !revisedRejectedField
        ? rejectedRangeField : [self applyRange];
    if (!invalidField)
        return YES;
    if (self.revealRangeHandler)
        self.revealRangeHandler();
    [tabs selectTabViewItem:rangePage];
    [tabs layoutSubtreeIfNeeded];
    [invalidField scrollRectToVisible:invalidField.bounds];
    if ([invalidField.window makeFirstResponder:invalidField])
        [invalidField selectText:nil];
    return NO;
}

- (void)changeRange:(id)sender
{
    [self applyRange];
}

- (void)resetRange:(id)sender
{
    if (!rangeEditable || !self.editRangeHandler)
        return;
    rangeToggle.state = NSControlStateValueOff;
    rejectedRangeField = nil;
    invalidPlayheadDraft = NO;
    NSString *position = string(cine::timecode(playheadPosition));
    playhead.stringValue = position;
    if (NSText *editor = playhead.currentEditor)
    {
        editor.string = position;
        initialPlayheadText = position;
    }
    inPoint.stringValue = string(cine::timecode(0));
    outPoint.stringValue = string(cine::timecode(duration));
    for (NSTextField *field in @[inPoint, outPoint])
        if (NSText *editor = field.currentEditor)
        {
            editor.string = field.stringValue;
            [editor setSelectedRange:NSMakeRange(editor.string.length, 0)];
        }
    [self setRangeMessage:defaultRange error:NO];
    publishingRange = true;
    if (modelEnabled || modelStart != 0 || modelEnd != duration)
        self.editRangeHandler(sourceID, NO, 0, duration);
    publishingRange = false;
}

- (void)addExternal:(id)sender
{
    NSWindow *window = tabs.window;
    if (!externalButton.enabled || !self.addExternalHandler || !window || window.attachedSheet)
        return;
    const unsigned target = sourceID;
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.title = localized("Add external audio or subtitles");
    panel.prompt = localized("Add");
    CineConfigureMediaOpenPanel(panel, NO);
    const auto folder = std::filesystem::u8path(sourcePath).parent_path().u8string();
    if (!folder.empty())
        panel.directoryURL = [NSURL fileURLWithFileSystemRepresentation:folder.c_str()
            isDirectory:YES relativeToURL:nil];
    __weak SourceInspector *weakSelf = self;
    [panel beginSheetModalForWindow:window completionHandler:^(NSModalResponse response) {
        SourceInspector *owner = weakSelf;
        if (response == NSModalResponseOK && owner.addExternalHandler)
            owner.addExternalHandler(target, panel.URLs);
    }];
}

- (void)openFolder:(id)sender
{
    if (!sourcePath.empty() && self.openSourceFolderHandler)
        self.openSourceFolderHandler();
}

- (void)copyPath:(id)sender
{
    if (!sourcePath.empty() && self.copySourcePathHandler)
        self.copySourcePathHandler();
}
@end
