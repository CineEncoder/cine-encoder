// SPDX-License-Identifier: GPL-3.0-or-later
#import "QueueWindowController.h"
#import "QueueTable.h"
#import "QueueMenus.h"
#import "MediaImport.h"
#import "PresetBrowser.h"
#import "ExportForm.h"
#include "ExportSettingsStore.h"
#include "ExportConfig.h"
#import "SourceInspector.h"
#import "MediaPreview.h"
#import "../Diagnostics/EncodingLogWindow.h"

#include "BatchProgress.h"
#include "DisplayUTF8.h"
#include "QueueRowFeedback.h"
#include "WorkspaceGeometry.h"
#import "WorkspaceDivider.h"
#include "core/encoding_choices.h"
#include "core/queue.h"
#include "queue_feedback.h"
#include "../../localization.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <memory>
#include <set>
#include <unordered_set>
#include <utility>
#include <vector>
#include <unistd.h>

@interface CineWorkspacePanel : NSView
@end

@implementation CineWorkspacePanel
- (void)drawRect:(NSRect)dirtyRect
{
    NSBezierPath *outline = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(self.bounds, 0.5, 0.5)
        xRadius:5 yRadius:5];
    [NSColor.controlBackgroundColor setFill];
    [outline fill];
    [NSColor.separatorColor setStroke];
    [outline stroke];
}
@end

// Feed the window's size into Auto Layout without giving the pane
// constraints a path back to the window's opposite edges.
@interface CineWorkspaceHost : NSView
- (void)installWorkspace:(NSView *)workspace;
@end

@implementation CineWorkspaceHost
{
    NSLayoutConstraint *workspaceWidth;
    NSLayoutConstraint *workspaceHeight;
}

- (void)installWorkspace:(NSView *)workspace
{
    [self addSubview:workspace];
    workspaceWidth = [workspace.widthAnchor constraintEqualToConstant:0];
    workspaceHeight = [workspace.heightAnchor constraintEqualToConstant:0];
    [self updateWorkspaceSize];
    [NSLayoutConstraint activateConstraints:@[
        [workspace.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:8],
        [workspace.topAnchor constraintEqualToAnchor:self.topAnchor constant:8],
        workspaceWidth,
        workspaceHeight
    ]];
}

- (void)resizeSubviewsWithOldSize:(NSSize)oldSize
{
    [self updateWorkspaceSize];
    [super resizeSubviewsWithOldSize:oldSize];
}

- (void)updateWorkspaceSize
{
    workspaceWidth.constant = std::max<CGFloat>(0, NSWidth(self.bounds) - 16);
    workspaceHeight.constant = std::max<CGFloat>(0, NSHeight(self.bounds) - 16);
}
@end

namespace
{
NSView *panel(NSView *content, CGFloat inset = 5)
{
    NSView *background = [[CineWorkspacePanel alloc] init];
    content.translatesAutoresizingMaskIntoConstraints = NO;
    [background addSubview:content];
    [NSLayoutConstraint activateConstraints:@[
        [content.leadingAnchor constraintEqualToAnchor:background.leadingAnchor constant:inset],
        [content.trailingAnchor constraintEqualToAnchor:background.trailingAnchor constant:-inset],
        [content.topAnchor constraintEqualToAnchor:background.topAnchor constant:inset],
        [content.bottomAnchor constraintEqualToAnchor:background.bottomAnchor constant:-inset]
    ]];
    return background;
}
enum class QueueImportOrigin { Open, BrowserDrop, ExternalDrop };

NSView *viewOwningFocus(NSResponder *responder)
{
    if (![responder isKindOfClass:NSView.class])
        return nil;
    NSView *view = (NSView *)responder;
    // A window's shared field editor can sit outside the pane it edits.
    if ([view isKindOfClass:NSTextView.class] && ((NSTextView *)view).fieldEditor)
    {
        id owner = ((NSTextView *)view).delegate;
        if ([owner isKindOfClass:NSControl.class] && ((NSControl *)owner).currentEditor == view)
            return (NSView *)owner;
    }
    return view;
}

NSString *text(const std::string &value)
{
    return [NSString stringWithUTF8String:value.c_str()] ?: @"";
}

NSString *localized(const char *key)
{
    return text(cine::ui::tr(key));
}

bool destinationPath(NSString *draft, std::string &result)
{
    const unichar zero = 0;
    NSString *nul = [NSString stringWithCharacters:&zero length:1];
    if ([draft rangeOfString:nul options:NSLiteralSearch].location != NSNotFound)
        return false;
    if (!draft.length)
    {
        result.clear();
        return true;
    }
    if (const char *pathValue = draft.stringByExpandingTildeInPath.fileSystemRepresentation)
    {
        result = pathValue;
        return true;
    }
    return false;
}

std::string path(NSURL *url)
{
    const char *value = url.fileSystemRepresentation;
    return value ? value : "";
}

bool complete(const cine::QueueEntry &entry)
{
    return entry.complete;
}

std::string exportChoiceLabel(const cine::SettingChoices &choices, const std::string &value)
{
    const auto item = std::find_if(choices.begin(), choices.end(),
        [&](const auto &option) { return option.first == value; });
    return item == choices.end() ? value : item->second;
}

NSString *reviewActionTitle(cine::QueueStartEditor editor)
{
    switch (editor)
    {
        case cine::QueueStartEditor::Tracks: return @"Edit Tracks";
        case cine::QueueStartEditor::Range: return @"Edit Range";
        case cine::QueueStartEditor::Crop: return @"Edit Crop";
        case cine::QueueStartEditor::Unreadable: return @"Review Source";
        case cine::QueueStartEditor::Audio: return @"Edit Audio";
        case cine::QueueStartEditor::Subtitle: return @"Edit Subtitles";
        case cine::QueueStartEditor::RateControl: return @"Edit Rate Control";
    }
    return @"Review Source";
}

NSString *reviewActionAccessibilityLabel(cine::QueueStartEditor editor)
{
    switch (editor)
    {
        case cine::QueueStartEditor::Tracks: return @"Edit source tracks for the blocked job";
        case cine::QueueStartEditor::Range: return @"Edit source range for the blocked job";
        case cine::QueueStartEditor::Crop: return @"Edit crop settings for the queue";
        case cine::QueueStartEditor::Unreadable: return @"Review unreadable source";
        case cine::QueueStartEditor::Audio: return @"Edit audio settings for the blocked job";
        case cine::QueueStartEditor::Subtitle: return @"Edit subtitle settings for the blocked job";
        case cine::QueueStartEditor::RateControl: return @"Edit two-pass encoding settings";
    }
    return reviewActionTitle(editor);
}

std::string outputIssue(const cine::Queue &queue, const cine::EncodingSettings &settings)
{
    namespace fs = std::filesystem;
    std::set<fs::path> checked;
    for (const auto &entry : queue.entries())
    {
        if (entry->complete)
            continue;
        const auto folder = settings.outputDirectory.empty() ? fs::u8path(entry->path).parent_path()
                                                            : fs::u8path(settings.outputDirectory);
        if (!checked.insert(folder).second)
            continue;
        std::error_code error;
        if (!fs::is_directory(folder, error) || ::access(folder.c_str(), W_OK | X_OK) != 0)
            return "Choose a writable output folder. · " + folder.u8string();
    }
    return {};
}

NSButton *button(NSString *title, id target, SEL action)
{
    return [NSButton buttonWithTitle:title target:target action:action];
}

void icon(NSButton *control, NSString *symbol)
{
    control.image = [NSImage imageWithSystemSymbolName:symbol accessibilityDescription:nil];
    control.imagePosition = NSImageLeft;
}

NSTextField *heading(NSString *title)
{
    NSTextField *label = [NSTextField labelWithString:title];
    label.font = [NSFont systemFontOfSize:13 weight:NSFontWeightSemibold];
    return label;
}

NSStackView *column(NSArray<NSView *> *views)
{
    NSStackView *stack = [NSStackView stackViewWithViews:views];
    stack.orientation = NSUserInterfaceLayoutOrientationVertical;
    stack.distribution = NSStackViewDistributionFill;
    stack.alignment = NSLayoutAttributeLeading;
    stack.spacing = 8;
    return stack;
}

NSStackView *row(NSArray<NSView *> *views)
{
    NSStackView *stack = [NSStackView stackViewWithViews:views];
    stack.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    stack.distribution = NSStackViewDistributionFill;
    stack.alignment = NSLayoutAttributeCenterY;
    stack.spacing = 8;
    return stack;
}

void resetVerticalDivider(NSSplitView *split, CGFloat fraction)
{
    const auto minimum = [split minPossiblePositionOfDividerAtIndex:0];
    const auto maximum = [split maxPossiblePositionOfDividerAtIndex:0];
    if (minimum <= maximum)
        [split setPosition:std::clamp<CGFloat>(NSHeight(split.bounds) * fraction, minimum, maximum)
            ofDividerAtIndex:0];
}

void fitWindowToScreen(NSWindow *window)
{
    NSScreen *screen = window.screen ?: NSScreen.mainScreen;
    if (!screen)
        return;
    const NSRect area = screen.visibleFrame;
    const NSSize minimum = [window frameRectForContentRect:NSMakeRect(0, 0,
        window.contentMinSize.width, window.contentMinSize.height)].size;
    const NSRect original = window.frame;
    const auto fitted = cine::macos::fitWorkspaceFrame(
        {NSMinX(original), NSMinY(original), NSWidth(original), NSHeight(original)},
        {NSMinX(area), NSMinY(area), NSWidth(area), NSHeight(area)}, minimum.width, minimum.height);
    const NSRect frame = NSMakeRect(fitted.x, fitted.y, fitted.width, fitted.height);
    if (!NSEqualRects(window.frame, frame))
        [window setFrame:frame display:NO];
}
}

@interface CineOutputNamingFields : NSObject <NSTextFieldDelegate>
@property(nonatomic, strong) NSTextField *name;
@property(nonatomic, strong) NSTextField *suffix;
@property(nonatomic, copy) NSString *manualSuffix;
@property(nonatomic, strong) NSPopUpButton *nameMode;
@property(nonatomic, strong) NSPopUpButton *suffixMode;
@property(nonatomic, strong) NSTextField *preview;
@property(nonatomic, strong) NSButton *save;
@property(nonatomic, copy) NSString *extension;
- (cine::OutputNaming)draft;
- (void)updatePreview;
- (void)nameModeChanged:(NSPopUpButton *)sender;
- (void)suffixModeChanged:(NSPopUpButton *)sender;
@end

@implementation CineOutputNamingFields
- (cine::OutputNaming)draft
{
    NSString *name = self.name.currentEditor.string ?: self.name.stringValue;
    NSString *suffix = self.suffix.enabled
        ? (self.suffix.currentEditor.string ?: self.suffix.stringValue) : self.manualSuffix;
    return {self.nameMode.indexOfSelectedItem == 1, self.suffixMode.indexOfSelectedItem == 1,
        name.UTF8String ?: "", suffix.UTF8String ?: ""};
}

- (void)updatePreview
{
    if (!self.preview)
        return;
    const auto value = [self draft];
    const auto *issue = value.validationError();
    self.save.enabled = issue == nullptr;
    self.preview.stringValue = issue ? localized(issue) : text(cine::ui::formatText("Example: {}",
        {value.stem(std::filesystem::path("video.mp4")) + "." + (self.extension.UTF8String ?: "")}));
}

- (void)controlTextDidChange:(NSNotification *)notification
{
    [self updatePreview];
}

- (void)nameModeChanged:(NSPopUpButton *)sender
{
    self.name.enabled = sender.indexOfSelectedItem == 1;
    [self updatePreview];
}

- (void)suffixModeChanged:(NSPopUpButton *)sender
{
    const BOOL timestamp = sender.indexOfSelectedItem == 1;
    if (timestamp && self.suffix.enabled)
        self.manualSuffix = self.suffix.currentEditor.string ?: self.suffix.stringValue;
    self.suffix.enabled = !timestamp;
    self.suffix.stringValue = timestamp ? @"_hhmmss_MMddyyyy" : self.manualSuffix;
    [self updatePreview];
}
@end

@interface QueueWindowController () <NSWindowDelegate, NSTableViewDataSource, NSTableViewDelegate, NSMenuItemValidation, NSTextFieldDelegate, QueueMenuActions>
- (const cine::QueueEntry *)selectedEntry;
- (const cine::QueueEntry *)displayedEntryForId:(unsigned)identifier;
- (void)reportWorkspaceFailure:(NSString *)message;
- (void)revealLogHeading:(NSString *)heading;
- (void)applyPickedOutputFolder:(NSURL *)folder;
- (void)selectLibraryPage:(NSInteger)page;
- (void)placeRunControls;
- (void)initializeQueueDividerIfVisible;
- (BOOL)resizeWidePane:(BOOL)library by:(CGFloat)delta;
- (void)updateWideDividers;
- (void)rememberWideLibraryDivider;
- (void)restoreWideLibraryDividerIfNeeded;
- (void)finishTermination;
- (void)replyToTermination:(NSNumber *)confirmed;
@end

@implementation QueueWindowController
{
    std::unique_ptr<cine::Queue> queue;
    NSURL *presetLibraryURL;
    bool quitPending;
    bool workspaceStopped;
    bool confirmingQuit;
    bool batchStarted;
    std::size_t completedBefore;
    std::string folderIssue;
    NSTextField *preflight;
    NSStackView *queueFeedback;
    cine::EncodingSettings settings;
    NSWindow *window;
    NSStackView *panes;
    CineWorkspaceDivider *libraryDivider;
    CineWorkspaceDivider *exportDivider;
    NSLayoutConstraint *libraryDividerHeight;
    NSLayoutConstraint *exportDividerHeight;
    NSStackView *queueToolbar;
    NSStackView *compactToolbar;
    NSStackView *runControls;
    NSView *queuePane;
    NSSplitView *queueSplit;
    BOOL queueDividerInitialized;
    NSView *exportPane;
    NSTextField *exportSettingsState;
    NSTextField *exportContainer;
    NSLayoutConstraint *wideExportWidth;
    NSLayoutConstraint *wideExportMinimum;
    NSLayoutConstraint *wideExportHeight;
    NSLayoutConstraint *wideQueueHeight;
    NSLayoutConstraint *wideQueueMinimum;
    NSLayoutConstraint *wideMediaWidth;
    NSLayoutConstraint *wideMediaMinimum;
    NSLayoutConstraint *wideMediaHeight;
    NSLayoutConstraint *compactWidth;
    NSLayoutConstraint *compactHeight;
    NSSegmentedControl *compactNavigation;
    NSInteger compactPage;
    BOOL isCompact;
    BOOL updatingWorkspaceLayout;
    BOOL showMediaBrowsers;
    MediaImport *mediaImport;
    PresetBrowser *presetBrowser;
    NSView *libraryPane;
    NSSplitViewController *librarySplit;
    NSInteger libraryPage;
    CGFloat wideLibraryFraction;
    BOOL restoreLibraryDivider;
    ExportForm *exportForm;
    SourceInspector *sourceInspector;
    MediaPreview *mediaPreview;
    NSTextField *queueHeading;
    NSButton *reviewButton;
    NSStackView *failureBanner;
    NSTextField *failureMessage;
    NSButton *failureAction;
    BOOL failureIsBatch;
    NSString *failureLogHeading;
    unsigned reviewId;
    cine::QueueStartEditor reviewEditor;
    NSButton *moveUpButton;
    NSButton *moveDownButton;
    NSView *emptyQueue;
    NSTableHeaderView *queueHeader;
    QueueDropContainer *queueList;
    NSButton *emptyAdd;
    NSMutableDictionary<NSNumber *, NSImage *> *posters;
    std::unordered_map<unsigned, std::string> sourceFolders;
    struct RowSnapshot
    {
        unsigned id;
        bool operator==(const RowSnapshot &other) const
        {
            return id == other.id && output == other.output &&
                state == other.state && error == other.error &&
                details == other.details && timing == other.timing && progress == other.progress &&
                showProgress == other.showProgress && showTiming == other.showTiming && hasPoster == other.hasPoster &&
                actualOutput == other.actualOutput && inspectionFailed == other.inspectionFailed;
        }
        std::string output, state, error, details, timing;
        double progress;
        bool showProgress, showTiming, hasPoster, actualOutput, inspectionFailed;
    };
    std::vector<RowSnapshot> displayedRows;
    std::unordered_map<unsigned, std::size_t> queueRowIndexes;
    bool updatingQueueTable;
    QueueTable *table;
    NSButton *addButton;
    NSButton *removeButton;
    NSButton *browseButton;
    NSButton *resetButton;
    NSButton *startButton;
    NSButton *pauseButton;
    NSButton *stopButton;
    NSButton *openOutputButton;
    NSStackView *outputActions;
    NSTextField *destination;
    NSTextField *destinationWarning;
    NSTextField *status;
    NSTimer *timer;
    EncodingLogWindow *encodingLog;
}

- (instancetype)init
{
    return [self initWithPresetLibraryURL:nil];
}

- (instancetype)initWithPresetLibraryURL:(NSURL *)libraryURL
{
    self = [super init];
    if (self)
    {
        presetLibraryURL = libraryURL;
        queue = std::make_unique<cine::Queue>();
    }
    return self;
}

- (NSWindow *)workspaceWindow { return window; }

- (void)showWindow
{
    window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 1160, 610)
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable |
            NSWindowStyleMaskResizable backing:NSBackingStoreBuffered defer:NO];
    window.title = @"Cine Encoder";
    window.titlebarAppearsTransparent = YES;
    window.contentMinSize = NSMakeSize(620, 540);
    encodingLog = [[EncodingLogWindow alloc] init];

    addButton = button(localized("Add Files…"), self, @selector(addFiles:));
    removeButton = button(localized("Remove"), self, @selector(removeSource:));
    startButton = button(localized("Start Queue"), self, @selector(startQueue:));
    pauseButton = button(localized("Pause"), self, @selector(togglePause:));
    stopButton = button(localized("Stop"), self, @selector(stopQueue:));
    openOutputButton = button(localized("Open Output"), self, @selector(openOutput:));
    reviewButton = button(@"Review Source", self, @selector(reviewSource:));
    icon(addButton, @"plus");
    icon(removeButton, @"minus");
    icon(startButton, @"play.fill");
    icon(pauseButton, @"pause.fill");
    icon(stopButton, @"stop.fill");
    startButton.toolTip = localized("Start Queue (⌘↩)");
    pauseButton.toolTip = localized("Pause Queue");
    stopButton.toolTip = localized("Stop Queue");

    settings = cine::macos::loadExportSettings();
    NSUserDefaults *defaults = NSUserDefaults.standardUserDefaults;
    showMediaBrowsers = ![defaults objectForKey:@"ShowMediaBrowsers"] || [defaults boolForKey:@"ShowMediaBrowsers"];
    [self updateDestinationIssue];

    destination = [[NSTextField alloc] init];
    destination.placeholderString = @"Same folder as source";
    destination.delegate = self;
    destination.target = self;
    destination.action = @selector(commitDestination:);
    destination.lineBreakMode = NSLineBreakByTruncatingMiddle;
    [destination setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    [destination setContentHuggingPriority:NSLayoutPriorityDefaultLow - 1
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    browseButton = button(localized("Browse…"), self, @selector(chooseFolder:));
    resetButton = button(localized("Use Source Folders"), self, @selector(resetFolder:));

    posters = [[NSMutableDictionary alloc] init];
    table = [[QueueTable alloc] init];
    __weak QueueWindowController *weakWorkspace = self;
    table.showContextForRow = ^BOOL(NSInteger rowIndex) {
        return [weakWorkspace selectContextRow:rowIndex];
    };
    table.handleQueueKey = ^BOOL(NSEvent *event) {
        return [weakWorkspace handleQueueKey:event];
    };
    table.dataSource = self;
    table.delegate = self;
    // The GTK empty state sits on a single continuous background.
    table.usesAlternatingRowBackgroundColors = NO;
    [table setAccessibilityLabel:localized("Encoding queue")];
    table.rowHeight = 59;
    table.allowsMultipleSelection = NO;
    table.allowsEmptySelection = YES;
    table.allowsColumnReordering = NO;
    table.target = self;
    table.doubleAction = @selector(activateQueueRow:);
    NSArray<NSString *> *headers = @[@"Source", @"Status"];
    NSArray<NSNumber *> *widths = @[@285, @145];
    NSArray<NSNumber *> *minimums = @[@185, @130];
    for (NSString *title in headers)
    {
        NSTableColumn *column = [[NSTableColumn alloc] initWithIdentifier:title];
        column.title = title;
        NSUInteger index = [headers indexOfObject:title];
        column.width = widths[index].doubleValue;
        column.minWidth = minimums[index].doubleValue;
        // Both headers are draggable, but only Source absorbs changes
        // in the queue viewport width, as in GTK3.
        column.resizingMask = NSTableColumnUserResizingMask |
            (index == 0 ? NSTableColumnAutoresizingMask : 0);
        [table addTableColumn:column];
    }
    // Preserve the native header for populated queues and its resize handles.
    queueHeader = table.headerView;
    table.headerView = nil;
    [table registerForDraggedTypes:@[NSPasteboardTypeFileURL, NSPasteboardTypeURL]];
    table.columnAutoresizingStyle = NSTableViewFirstColumnOnlyAutoresizingStyle;
    NSScrollView *scroll = [[NSScrollView alloc] init];
    scroll.documentView = table;
    scroll.hasVerticalScroller = YES;
    scroll.hasHorizontalScroller = YES;
    scroll.autohidesScrollers = YES;
    scroll.borderType = NSBezelBorder;
    queueList = [[QueueDropContainer alloc] initWithFrame:NSZeroRect];
    [queueList registerForDraggedTypes:@[NSPasteboardTypeFileURL, NSPasteboardTypeURL]];
    queueList.canDrop = ^BOOL {
        return [weakWorkspace canEditQueue];
    };
    queueList.dropURLs = ^BOOL(NSArray<NSURL *> *urls, id source) {
        return [weakWorkspace acceptDroppedURLs:urls source:source];
    };
    scroll.translatesAutoresizingMaskIntoConstraints = NO;
    [queueList addSubview:scroll];
    emptyAdd = button(localized("Add Files…"), self, @selector(addFiles:));
    icon(emptyAdd, @"plus");
    emptyAdd.toolTip = @"Add files (⌘O)";
    NSTextField *emptyHint = [NSTextField wrappingLabelWithString:
        localized("Drop files from the Media Browser or Finder.")];
    [emptyHint setAccessibilityLabel:emptyHint.stringValue];
    emptyHint.alignment = NSTextAlignmentCenter;
    // Match GTK's compact, centered hint rather than stretching it across
    // the whole queue. The inequality still lets narrower panes wrap more.
    emptyHint.preferredMaxLayoutWidth = 240;
    NSStackView *empty = column(@[heading(localized("Queue is empty")), emptyHint, emptyAdd]);
    empty.spacing = 6;
    empty.alignment = NSLayoutAttributeCenterX;
    empty.translatesAutoresizingMaskIntoConstraints = NO;
    emptyQueue = empty;
    [queueList addSubview:emptyQueue];
    // At minimum window height, let the scroll viewport yield before the
    // output folder or its warning is squeezed out of the queue pane.
    NSLayoutConstraint *preferredQueueHeight = [queueList.heightAnchor constraintGreaterThanOrEqualToConstant:125];
    preferredQueueHeight.priority = NSLayoutPriorityDefaultHigh - 1;
    NSLayoutConstraint *emptyCenter = [emptyQueue.centerYAnchor
        constraintEqualToAnchor:queueList.centerYAnchor];
    emptyCenter.priority = NSLayoutPriorityDefaultHigh - 1;
    NSLayoutConstraint *emptyBottom = [emptyQueue.bottomAnchor constraintLessThanOrEqualToAnchor:queueList.bottomAnchor
        constant:-2];
    emptyBottom.priority = NSLayoutPriorityDefaultHigh;
    [NSLayoutConstraint activateConstraints:@[
        [scroll.leadingAnchor constraintEqualToAnchor:queueList.leadingAnchor],
        [scroll.trailingAnchor constraintEqualToAnchor:queueList.trailingAnchor],
        [scroll.topAnchor constraintEqualToAnchor:queueList.topAnchor],
        [scroll.bottomAnchor constraintEqualToAnchor:queueList.bottomAnchor],
        [queueList.heightAnchor constraintGreaterThanOrEqualToConstant:82],
        preferredQueueHeight,
        [emptyQueue.leadingAnchor constraintGreaterThanOrEqualToAnchor:queueList.leadingAnchor constant:12],
        [emptyQueue.trailingAnchor constraintLessThanOrEqualToAnchor:queueList.trailingAnchor constant:-12],
        [emptyHint.widthAnchor constraintLessThanOrEqualToConstant:240],
        [emptyQueue.centerXAnchor constraintEqualToAnchor:queueList.centerXAnchor],
        emptyCenter, emptyBottom
    ]];

    preflight = [NSTextField labelWithString:@""];
    preflight.lineBreakMode = NSLineBreakByTruncatingTail;
    [preflight setAccessibilityLabel:localized("Queue readiness")];
    status = [NSTextField labelWithString:localized("Ready")];
    status.lineBreakMode = NSLineBreakByTruncatingTail;
    status.toolTip = status.stringValue;
    [status setAccessibilityLabel:localized("Queue status")];

    queueHeading = heading(@"Queue");
    queueHeading.toolTip = queueHeading.stringValue;
    queueHeading.lineBreakMode = NSLineBreakByTruncatingTail;
    [queueHeading setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    moveUpButton = button(@"", self, @selector(moveSourceUp:));
    moveDownButton = button(@"", self, @selector(moveSourceDown:));
    icon(moveUpButton, @"arrow.up");
    icon(moveDownButton, @"arrow.down");
    moveUpButton.imagePosition = NSImageOnly;
    moveDownButton.imagePosition = NSImageOnly;
    moveUpButton.toolTip = @"Move up (⌘↑)";
    moveDownButton.toolTip = @"Move down (⌘↓)";
    [moveUpButton setAccessibilityLabel:@"Move up"];
    [moveDownButton setAccessibilityLabel:@"Move down"];
    // Keep the spacer in both layouts so the last button never fills the row.
    NSView *queueToolbarSpacer = [[NSView alloc] init];
    queueToolbar = row(@[addButton, removeButton, moveUpButton, moveDownButton, queueToolbarSpacer]);
    queueToolbar.spacing = 5;
    [removeButton setAccessibilityLabel:localized("Remove Source")];
    removeButton.toolTip = localized("Remove Source (Delete)");
    runControls = row(@[stopButton, pauseButton, startButton]);
    runControls.spacing = 5;
    queueFeedback = row(@[preflight, reviewButton]);
    queueFeedback.hidden = YES;
    failureMessage = [NSTextField wrappingLabelWithString:@""];
    failureMessage.textColor = NSColor.systemRedColor;
    failureMessage.maximumNumberOfLines = 3;
    failureMessage.lineBreakMode = NSLineBreakByTruncatingTail;
    [failureMessage setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    failureAction = button(@"Review Failures", self, @selector(reviewBatchFailures:));
    NSButton *dismissFailures = button(@"Dismiss", self, @selector(dismissBatchFailures:));
    failureBanner = row(@[failureMessage, failureAction, dismissFailures]);
    failureBanner.edgeInsets = NSEdgeInsetsMake(4, 6, 4, 6);
    [failureBanner setAccessibilityIdentifier:@"WorkspaceFailureBanner"];
    // A wrapping label inside a horizontal stack can absorb the vertical
    // surplus of the workspace. Bound the banner, not the usable panes.
    [failureBanner.heightAnchor constraintLessThanOrEqualToConstant:56].active = YES;
    failureBanner.hidden = YES;
    outputActions = row(@[openOutputButton]);
    outputActions.hidden = YES;
    mediaImport = [[MediaImport alloc] initWithImportHandler:^(NSArray<NSURL *> *urls, BOOL focusFirstJob) {
        QueueWindowController *owner = weakWorkspace;
        if (!owner || !owner->queue)
            return;
        const bool wasEmpty = owner->queue->entries().empty();
        if ([owner enqueueURLs:urls origin:QueueImportOrigin::Open] && focusFirstJob && wasEmpty && !owner->queue->entries().empty())
        {
            if (!owner->window.attachedSheet)
                [owner focusQueue:nil];
            else
                dispatch_async(dispatch_get_main_queue(), ^{
                    QueueWindowController *activeOwner = weakWorkspace;
                    if ([activeOwner canEditQueue] && activeOwner->table.numberOfRows)
                        [activeOwner focusQueue:nil];
                });
        }
    }];
    mediaImport.reportFolderError = ^(NSString *detail, BOOL openingInFinder) {
        QueueWindowController *owner = weakWorkspace;
        if (!owner || owner->quitPending)
            return;
        NSString *message = [@"Media browser: " stringByAppendingString:detail];
        if (openingInFinder)
            [owner reportWorkspaceFailure:message];
        else
            [owner->encodingLog appendMessages:message];
    };
    sourceInspector = [[SourceInspector alloc] init];
    mediaPreview = [[MediaPreview alloc] init];
    mediaPreview.reportFailure = ^(NSString *heading, NSString *detail) {
        QueueWindowController *owner = weakWorkspace;
        if (owner && !owner->quitPending)
        {
            NSString *message = [NSString stringWithFormat:@"%@\n%@", heading, detail];
            [owner->encodingLog appendMessages:[message stringByAppendingString:@"\n"]];
        }
    };
    mediaPreview.showFailureLog = ^(NSString *heading) {
        [weakWorkspace revealLogHeading:heading];
    };
    mediaPreview.returnFocusToQueue = ^{
        [weakWorkspace focusQueue:nil];
    };
    mediaPreview.positionHandler = ^(unsigned identifier, double seconds) {
        QueueWindowController *owner = weakWorkspace;
        if (owner && owner->queue && !owner->quitPending)
            if (auto *entry = owner->queue->find(identifier))
            {
                entry->cursor = seconds;
                [owner->sourceInspector updatePlayheadForSource:identifier seconds:seconds];
            }
    };
    sourceInspector.markRangePlayhead = ^(unsigned identifier, BOOL markOut, double seconds) {
        [weakWorkspace markRangeOfSource:identifier outPoint:markOut seconds:seconds];
    };
    sourceInspector.revealRangeHandler = ^{
        [weakWorkspace switchToPage:1];
    };
    sourceInspector.seekRangePlayhead = ^(unsigned identifier, double seconds) {
        QueueWindowController *owner = weakWorkspace;
        if ([owner canEditQueue])
            if (auto *entry = owner->queue->find(identifier))
            {
                entry->cursor = seconds;
                [owner->mediaPreview seekWhenVisibleForSource:identifier seconds:seconds];
            }
    };
    [sourceInspector installPreviewView:mediaPreview.view selectionChanged:^{
        QueueWindowController *owner = weakWorkspace;
        if (owner)
            [owner->encodingLog refreshIfVisible];
    }];
    [sourceInspector installLogView:encodingLog.contentView];
    sourceInspector.editTrackHandler = ^(unsigned idValue, NSUInteger trackIndex, SourceTrackField field,
        NSString *value) {
        [weakWorkspace editTrackOfSource:idValue index:trackIndex field:field value:value];
    };
    sourceInspector.editRangeHandler = ^(unsigned idValue, BOOL enabled, double start, double end) {
        [weakWorkspace editRangeOfSource:idValue enabled:enabled start:start end:end];
    };
    sourceInspector.addExternalHandler = ^(unsigned idValue, NSArray<NSURL *> *urls) {
        [weakWorkspace addExternalTracks:urls toSource:idValue];
    };
    sourceInspector.openSourceFolderHandler = ^{
        [weakWorkspace openSourceFolder:nil];
    };
    sourceInspector.copySourcePathHandler = ^{
        [weakWorkspace copySourcePath:nil];
    };
    sourceInspector.showTrackExportSettings = ^(NSString *field) {
        QueueWindowController *owner = weakWorkspace;
        if ([owner canEditQueue])
            [owner->exportForm focusAudioField:field];
    };
    [destination setAccessibilityLabel:localized("Output folder")];
    [destination setAccessibilityHelp:@"Return applies the path. Escape discards edits. An empty field uses source folders."];
    browseButton.toolTip = @"Choose output folder (⌘L)";
    icon(resetButton, @"xmark.circle");
    resetButton.imagePosition = NSImageOnly;
    resetButton.toolTip = @"Use source folders";
    [resetButton setAccessibilityLabel:@"Use source folders"];
    NSStackView *outputRow = row(@[heading(text(cine::ui::tr("Output folder"))), destination, resetButton, browseButton]);
    destinationWarning = [NSTextField wrappingLabelWithString:@""];
    destinationWarning.maximumNumberOfLines = 2;
    destinationWarning.lineBreakMode = NSLineBreakByTruncatingTail;
    [destinationWarning setAccessibilityLabel:localized("Output folder warning")];
    destinationWarning.textColor = NSColor.systemRedColor;
    [destinationWarning setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSStackView *queueHeader = column(@[queueHeading, queueToolbar]);
    NSStackView *queueFooter = column(@[queueFeedback, outputRow, destinationWarning, outputActions]);
    NSView *queueControls = [[NSView alloc] init];
    for (NSView *part in @[queueHeader, queueList, queueFooter])
    {
        part.translatesAutoresizingMaskIntoConstraints = NO;
        [queueControls addSubview:part];
    }
    [NSLayoutConstraint activateConstraints:@[
        [queueHeader.leadingAnchor constraintEqualToAnchor:queueControls.leadingAnchor],
        [queueHeader.widthAnchor constraintEqualToAnchor:queueControls.widthAnchor],
        [queueHeader.topAnchor constraintEqualToAnchor:queueControls.topAnchor],
        [queueList.leadingAnchor constraintEqualToAnchor:queueControls.leadingAnchor],
        [queueList.widthAnchor constraintEqualToAnchor:queueControls.widthAnchor],
        [queueList.topAnchor constraintEqualToAnchor:queueHeader.bottomAnchor constant:8],
        [queueList.bottomAnchor constraintEqualToAnchor:queueFooter.topAnchor constant:-8],
        [queueFooter.leadingAnchor constraintEqualToAnchor:queueControls.leadingAnchor],
        [queueFooter.widthAnchor constraintEqualToAnchor:queueControls.widthAnchor],
        [queueFooter.bottomAnchor constraintEqualToAnchor:queueControls.bottomAnchor constant:-4],
        [queueToolbar.widthAnchor constraintEqualToAnchor:queueHeader.widthAnchor],
        [queueFeedback.widthAnchor constraintEqualToAnchor:queueFooter.widthAnchor],
        [outputRow.widthAnchor constraintEqualToAnchor:queueFooter.widthAnchor],
        [destinationWarning.widthAnchor constraintEqualToAnchor:queueFooter.widthAnchor]
    ]];
    // The native tab bezel is inset from its frame. Give this pane the
    // same outer border as its neighbors without adding another content inset.
    NSView *inspectorPanel = panel(sourceInspector.view, 0);
    [inspectorPanel setAccessibilityIdentifier:@"WorkspaceInspectorPanel"];
    queueSplit = CineQueueSplit(panel(queueControls), inspectorPanel);
    queuePane = queueSplit;

    presetBrowser = [[PresetBrowser alloc] initWithReadSettings:^cine::EncodingSettings {
        QueueWindowController *owner = weakWorkspace;
        return owner ? owner->settings : cine::EncodingSettings{};
    } applySettings:^BOOL(const cine::EncodingSettings &next) {
        QueueWindowController *owner = weakWorkspace;
        if (!owner)
            return NO;
        [owner->exportForm discardEdits];
        const BOOL applied = [owner applyEncodingSettings:next];
        if (applied && owner->settings.audioOnly())
            [owner->exportForm selectAudioSection];
        return applied;
    } report:^(NSString *message, BOOL error) {
        QueueWindowController *owner = weakWorkspace;
        if (!owner || owner->quitPending)
            return;
        if (error)
            [owner reportWorkspaceFailure:message];
        else if (!owner->queue->busy())
            [owner setStatusMessage:message];
    } libraryURL:presetLibraryURL];
    presetBrowser.didImportPreset = ^{
        [weakWorkspace showPresets];
    };
    librarySplit = [[NSSplitViewController alloc] init];
    wideLibraryFraction = 0.49;
    // The split view can first lay out at zero height. Apply the initial
    // position once the wide layout has a real visible extent.
    restoreLibraryDivider = YES;
    librarySplit.splitView.vertical = NO;
    librarySplit.splitView.dividerStyle = NSSplitViewDividerStyleThick;
    for (NSView *browser in @[mediaImport.view, presetBrowser.view])
    {
        NSViewController *child = [[NSViewController alloc] init];
        child.view = panel(browser);
        NSSplitViewItem *item = [NSSplitViewItem splitViewItemWithViewController:child];
        item.minimumThickness = 145;
        if (!librarySplit.splitViewItems.count)
            item.preferredThicknessFraction = wideLibraryFraction;
        [librarySplit addSplitViewItem:item];
    }
    libraryPage = [defaults integerForKey:@"LibraryWorkspacePage"] == 1 ? 1 : 0;
    libraryPane = librarySplit.view;
    exportForm = [[ExportForm alloc] init];
    exportForm.changeHandler = ^(NSDictionary<NSString *, NSString *> *values) {
        [weakWorkspace changeExportValues:values];
    };
    presetBrowser.prepareSave = ^BOOL {
        QueueWindowController *owner = weakWorkspace;
        return owner && [owner->exportForm commitEdits] && [owner commitDestinationIfEditing];
    };
    presetBrowser.prepareSystemPreset = ^BOOL {
        return [weakWorkspace commitDestinationIfEditing];
    };
    exportForm.revealHandler = ^{
        [weakWorkspace switchToPage:2];
    };
    NSView *form = exportForm.view;

    exportSettingsState = [NSTextField labelWithString:text(cine::ui::tr("Queue defaults"))];
    exportSettingsState.font = [NSFont systemFontOfSize:11];
    exportSettingsState.textColor = NSColor.secondaryLabelColor;
    exportSettingsState.alignment = NSTextAlignmentRight;
    exportSettingsState.lineBreakMode = NSLineBreakByTruncatingTail;
    [exportSettingsState setContentHuggingPriority:NSLayoutPriorityDefaultLow - 1
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSStackView *exportHeader = row(@[heading(text(cine::ui::tr("Export Settings"))), exportSettingsState]);
    NSTextField *exportPreset = [NSTextField labelWithString:text(cine::ui::tr("Custom settings"))];
    exportContainer = [NSTextField labelWithString:@""];
    for (NSTextField *label in @[exportPreset, exportContainer])
    {
        label.font = [NSFont systemFontOfSize:11];
        label.textColor = NSColor.secondaryLabelColor;
        label.lineBreakMode = NSLineBreakByTruncatingTail;
    }
    [exportPreset setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    [exportPreset setContentHuggingPriority:NSLayoutPriorityDefaultLow - 1
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    exportContainer.alignment = NSTextAlignmentRight;
    presetBrowser.appliedNameDidChange = ^(NSString *name) {
        exportPreset.stringValue = name.length ? [text(cine::ui::tr("Preset: ")) stringByAppendingString:name]
            : text(cine::ui::tr("Custom settings"));
        exportPreset.toolTip = name.length
            ? [NSString stringWithFormat:@"%@\n%@", exportPreset.stringValue, text(cine::ui::tr("Show Applied Preset (⌘⇧A)"))]
            : exportPreset.stringValue;
    };
    NSStackView *exportSummary = row(@[exportPreset, exportContainer]);
    NSStackView *exportContent = column(@[exportHeader, exportSummary, form]);
    exportPane = panel(exportContent);
    [form setContentHuggingPriority:NSLayoutPriorityDefaultLow - 1
        forOrientation:NSLayoutConstraintOrientationVertical];
    libraryDivider = [[CineWorkspaceDivider alloc] init];
    exportDivider = [[CineWorkspaceDivider alloc] init];
    [libraryDivider setAccessibilityIdentifier:@"WorkspaceLibraryDivider"];
    [exportDivider setAccessibilityIdentifier:@"WorkspaceExportDivider"];
    for (CineWorkspaceDivider *divider in @[libraryDivider, exportDivider])
    {
        [divider setAccessibilityElement:YES];
        [divider setAccessibilityRole:NSAccessibilitySplitterRole];
        [divider setAccessibilityHelp:@"Use the Left and Right Arrow keys to move the divider."];
    }
    [libraryDivider setAccessibilityLabel:@"Media and Preset Browser divider"];
    [exportDivider setAccessibilityLabel:@"Export Settings divider"];
    libraryDivider.dragBy = ^BOOL(CGFloat delta) { return [weakWorkspace resizeWidePane:YES by:delta]; };
    exportDivider.dragBy = ^BOOL(CGFloat delta) { return [weakWorkspace resizeWidePane:NO by:-delta]; };
    panes = row(@[libraryPane, libraryDivider, queuePane, exportDivider, exportPane]);
    panes.detachesHiddenViews = YES;
    panes.alignment = NSLayoutAttributeTop;
    panes.spacing = 0;
    [panes setContentHuggingPriority:NSLayoutPriorityDefaultLow - 1
        forOrientation:NSLayoutConstraintOrientationVertical];
    compactNavigation = [NSSegmentedControl segmentedControlWithLabels:@[@"Media & Presets", @"Queue", @"Export Settings"]
        trackingMode:NSSegmentSwitchTrackingSelectOne target:self action:@selector(changeCompactPage:)];
    compactPage = [defaults objectForKey:@"CompactWorkspacePage"]
        ? std::clamp<NSInteger>([defaults integerForKey:@"CompactWorkspacePage"], 0, 2) : 1;
    compactNavigation.selectedSegment = compactPage;
    [compactNavigation setAccessibilityLabel:@"Workspace area"];
    NSView *compactSpacer = [[NSView alloc] init];
    compactToolbar = row(@[compactNavigation, compactSpacer]);
    // The spacer is horizontal only. Keep surplus height in the pane below.
    [compactSpacer.heightAnchor constraintEqualToConstant:0].active = YES;
    [compactToolbar.heightAnchor constraintEqualToConstant:compactNavigation.intrinsicContentSize.height + 4].active = YES;
    NSBox *statusSeparator = [[NSBox alloc] init];
    statusSeparator.boxType = NSBoxSeparator;
    [statusSeparator setAccessibilityElement:NO];
    NSStackView *workspace = column(@[compactToolbar, panes, failureBanner,
        statusSeparator, status]);
    [workspace setCustomSpacing:5 afterView:statusSeparator];
    workspace.translatesAutoresizingMaskIntoConstraints = NO;
    [workspace setAccessibilityIdentifier:@"WorkspaceLayout"];
    wideExportWidth = [exportPane.widthAnchor constraintEqualToConstant:265];
    wideExportHeight = [exportPane.heightAnchor constraintEqualToAnchor:panes.heightAnchor];
    wideQueueHeight = [queuePane.heightAnchor constraintEqualToAnchor:panes.heightAnchor];
    wideQueueMinimum = [queuePane.widthAnchor constraintGreaterThanOrEqualToConstant:cine::macos::wideQueueMinimumWidth];
    wideQueueMinimum.priority = NSLayoutPriorityDefaultHigh;
    wideMediaWidth = [libraryPane.widthAnchor constraintEqualToConstant:260];
    wideMediaMinimum = [libraryPane.widthAnchor constraintGreaterThanOrEqualToConstant:cine::macos::wideLibraryMinimum];
    wideExportMinimum = [exportPane.widthAnchor constraintGreaterThanOrEqualToConstant:cine::macos::wideExportMinimum];
    wideMediaMinimum.priority = wideExportMinimum.priority = NSLayoutPriorityDefaultHigh + 1;
    wideMediaHeight = [libraryPane.heightAnchor constraintEqualToAnchor:panes.heightAnchor];
    // The wide layout must yield during live resize so it can cross the
    // compact breakpoint even when the side panes are both visible.
    wideMediaWidth.priority = NSLayoutPriorityDefaultHigh - 1;
    // Keep the browser column stable first, as in GTK's outer split.
    // Export yields to the center and its own minimum before the browser shrinks.
    wideExportWidth.priority = NSLayoutPriorityDefaultHigh - 2;
    CineWorkspaceHost *host = [[CineWorkspaceHost alloc] initWithFrame:window.contentView.bounds];
    window.contentView = host;
    [host installWorkspace:workspace];
    [NSLayoutConstraint activateConstraints:@[
        [compactToolbar.widthAnchor constraintEqualToAnchor:workspace.widthAnchor],
        [panes.widthAnchor constraintEqualToAnchor:workspace.widthAnchor],
        [failureBanner.widthAnchor constraintEqualToAnchor:workspace.widthAnchor],
        [statusSeparator.widthAnchor constraintEqualToAnchor:workspace.widthAnchor],
        [status.widthAnchor constraintEqualToAnchor:workspace.widthAnchor],
        [form.widthAnchor constraintEqualToAnchor:exportContent.widthAnchor],
        [exportHeader.widthAnchor constraintEqualToAnchor:exportContent.widthAnchor],
        [exportSummary.widthAnchor constraintEqualToAnchor:exportContent.widthAnchor]
    ]];
    for (CineWorkspaceDivider *divider in @[libraryDivider, exportDivider])
        [divider.widthAnchor constraintEqualToConstant:queueSplit.dividerThickness].active = YES;
    libraryDividerHeight = [libraryDivider.heightAnchor constraintEqualToAnchor:panes.heightAnchor];
    exportDividerHeight = [exportDivider.heightAnchor constraintEqualToAnchor:panes.heightAnchor];
    for (NSTextField *label in @[preflight, status, queueHeading])
    {
        label.lineBreakMode = NSLineBreakByTruncatingTail;
        [label setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
            forOrientation:NSLayoutConstraintOrientationHorizontal];
    }
    NSApp.mainMenu = CineBuildMainMenu(self);
    table.menu = CineBuildQueueContextMenu(self);
    if (![window setFrameUsingName:@"CineEncoderWorkspace"])
        [window center];
    fitWindowToScreen(window);
    [window setFrameAutosaveName:@"CineEncoderWorkspace"];
    [self updateWorkspaceLayoutForWidth:NSWidth([window contentRectForFrameRect:window.frame])];
    window.delegate = self;
    [self updateControls];
    [window recalculateKeyViewLoop];
    [window makeKeyAndOrderFront:nil];
    [self initializeQueueDividerIfVisible];
    [self updatePreviewActivity];
    if (!isCompact || compactPage == 1)
        [window makeFirstResponder:addButton];
    else if (compactPage == 2)
        [exportForm focusCategory];
    else if (libraryPage == 1)
        [presetBrowser focusSearch];
    else
        [mediaImport focusBrowser];
    timer = [NSTimer timerWithTimeInterval:0.15 target:self selector:@selector(pollQueue:) userInfo:nil repeats:YES];
    [NSRunLoop.mainRunLoop addTimer:timer forMode:NSRunLoopCommonModes];
    [NSRunLoop.mainRunLoop addTimer:timer forMode:NSModalPanelRunLoopMode];
}

- (void)initializeQueueDividerIfVisible
{
    if (queueDividerInitialized || !window.visible || queuePane.hidden)
        return;
    [window.contentView layoutSubtreeIfNeeded];
    if (NSHeight(queueSplit.bounds) <= queueSplit.dividerThickness)
        return;
    queueDividerInitialized = YES;
    resetVerticalDivider(queueSplit, 0.46);
}

- (void)applyCompactPage
{
    if (!isCompact)
        return;
    [NSLayoutConstraint deactivateConstraints:compactWidth ? @[compactWidth, compactHeight] : @[]];
    NSView *page = compactPage == 0 ? libraryPane : compactPage == 1 ? queuePane : exportPane;
    // Keep at least one arranged pane attached throughout the transition.
    page.hidden = NO;
    libraryPane.hidden = compactPage != 0;
    queuePane.hidden = compactPage != 1;
    exportPane.hidden = compactPage != 2;
    compactWidth = [page.widthAnchor constraintEqualToAnchor:panes.widthAnchor];
    compactHeight = [page.heightAnchor constraintEqualToAnchor:panes.heightAnchor];
    [NSLayoutConstraint activateConstraints:@[compactWidth, compactHeight]];
    [self initializeQueueDividerIfVisible];
    [self updatePreviewActivity];
    [encodingLog refreshIfVisible];
}

- (void)switchToPage:(NSInteger)page
{
    if (page < 0 || page >= compactNavigation.segmentCount)
        return;
    if (page != compactPage)
    {
        compactPage = page;
        compactNavigation.selectedSegment = page;
        [NSUserDefaults.standardUserDefaults setInteger:page forKey:@"CompactWorkspacePage"];
        [self applyCompactPage];
    }
}

- (void)changeCompactPage:(NSSegmentedControl *)sender
{
    if (sender.selectedSegment < 0 || sender.selectedSegment >= compactNavigation.segmentCount)
        return;
    [self switchToPage:sender.selectedSegment];
    if (compactPage == 0)
    {
        if (libraryPage == 1)
            [presetBrowser focusSearch];
        else
            [mediaImport focusBrowser];
    }
    else if (compactPage == 1)
        [window makeFirstResponder:table.numberOfRows ? (NSView *)table : addButton];
    else
        [exportForm focusCategory];
}

- (void)updateWorkspaceLayoutForWidth:(CGFloat)width
{
    const BOOL compact = cine::macos::usesCompactWorkspace(width);
    if (updatingWorkspaceLayout || (compact ? compactWidth.active : wideExportWidth.active))
        return;
    updatingWorkspaceLayout = YES;
    // Hiding a divider can move firstResponder immediately. Keep its
    // identity long enough to select the matching compact page.
    NSResponder *previousFocus = window.firstResponder;
    const BOOL focusedDivider = previousFocus == libraryDivider || previousFocus == exportDivider;
    if (compact)
        [self rememberWideLibraryDivider];
    isCompact = compact;
    compactNavigation.hidden = !compact;
    [self updateWideDividers];
    if (compact)
    {
        NSView *focused = viewOwningFocus(previousFocus);
        if (previousFocus == libraryDivider)
            compactPage = 0;
        else if (previousFocus == exportDivider)
            compactPage = 2;
        else if ([focused isDescendantOf:libraryPane])
        {
            compactPage = 0;
            if ([focused isDescendantOf:presetBrowser.view])
                [self selectLibraryPage:1];
            else if ([focused isDescendantOf:mediaImport.view])
                [self selectLibraryPage:0];
        }
        else if ([focused isDescendantOf:exportPane]) compactPage = 2;
        else if ([focused isDescendantOf:queuePane]) compactPage = 1;
        compactNavigation.selectedSegment = compactPage;
        [NSLayoutConstraint deactivateConstraints:@[wideExportWidth, wideExportHeight, wideQueueHeight,
            wideQueueMinimum, wideExportMinimum, wideMediaWidth, wideMediaHeight, wideMediaMinimum]];
        [self applyCompactPage];
    }
    else
    {
        [NSLayoutConstraint deactivateConstraints:compactWidth ? @[compactWidth, compactHeight] : @[]];
        queuePane.hidden = NO;
        exportPane.hidden = NO;
        [NSLayoutConstraint activateConstraints:@[wideExportWidth, wideExportHeight, wideQueueHeight,
            wideQueueMinimum, wideExportMinimum]];
        [self updateWideMediaVisibility];
    }
    [self placeRunControls];
    [self restoreWideLibraryDividerIfNeeded];
    [self initializeQueueDividerIfVisible];
    [window recalculateKeyViewLoop];
    if (compact && focusedDivider)
        [window makeFirstResponder:compactNavigation];
    else if (!compact && previousFocus == compactNavigation)
    {
        // The compact selector is now hidden. Keep keyboard navigation
        // in the corresponding wide pane without changing its visibility.
        if (compactPage == 2)
            [exportForm focusCategory];
        else if (compactPage == 0 && !libraryPane.hidden)
        {
            if (libraryPage == 1)
                [presetBrowser focusSearch];
            else
                [mediaImport focusBrowser];
        }
        else
            [window makeFirstResponder:table.numberOfRows ? (NSView *)table : addButton];
    }
    [self updatePreviewActivity];
    updatingWorkspaceLayout = NO;
}

- (void)rememberWideLibraryDivider
{
    if (wideMediaHeight.active && !restoreLibraryDivider)
    {
        const CGFloat height = NSHeight(librarySplit.splitView.bounds);
        const CGFloat top = NSHeight(librarySplit.splitView.subviews.firstObject.frame);
        if (top > 0 && top < height)
            wideLibraryFraction = top / height;
    }
    restoreLibraryDivider = YES;
}

- (void)restoreWideLibraryDividerIfNeeded
{
    if (!restoreLibraryDivider || isCompact || !showMediaBrowsers)
        return;
    [window.contentView layoutSubtreeIfNeeded];
    if (NSHeight(librarySplit.splitView.bounds) <= 0)
        return;
    restoreLibraryDivider = NO;
    resetVerticalDivider(librarySplit.splitView, wideLibraryFraction);
}

- (void)placeRunControls
{
    NSStackView *newToolbar = isCompact ? compactToolbar : queueToolbar;
    NSResponder *focused = window.firstResponder;
    if (![newToolbar.arrangedSubviews containsObject:runControls])
    {
        NSStackView *oldToolbar = isCompact ? queueToolbar : compactToolbar;
        if ([oldToolbar.arrangedSubviews containsObject:runControls])
        {
            [oldToolbar removeArrangedSubview:runControls];
            if (runControls.superview)
                [runControls removeFromSuperview];
        }
        // On launch the controls are unparented. Install them directly
        // in the final toolbar instead of moving a partly laid-out stack.
        [newToolbar addArrangedSubview:runControls];
    }
    compactToolbar.hidden = !isCompact;
    removeButton.imagePosition = isCompact ? NSImageLeft : NSImageOnly;
    for (NSButton *button in @[stopButton, pauseButton, startButton])
        button.controlSize = isCompact ? NSControlSizeRegular : NSControlSizeSmall;
    if (focused == stopButton || focused == pauseButton || focused == startButton)
        [window makeFirstResponder:focused];
}

- (void)windowDidResize:(NSNotification *)notification
{
    if (panes)
        [self updateWorkspaceLayoutForWidth:NSWidth([window contentRectForFrameRect:window.frame])];
}

- (NSSize)windowWillResize:(NSWindow *)sender toSize:(NSSize)frameSize
{
    // Switch before AppKit lays out the proposed frame. Waiting for didResize
    // alone lets the wide panes participate in sizing the first compact frame.
    if (panes)
    {
        const NSRect proposedFrame = NSMakeRect(0, 0, frameSize.width, frameSize.height);
        [self updateWorkspaceLayoutForWidth:NSWidth([sender contentRectForFrameRect:proposedFrame])];
    }
    return frameSize;
}

- (BOOL)canEditQueue
{
    return queue && !quitPending && !queue->busy() && !window.attachedSheet;
}

- (BOOL)selectContextRow:(NSInteger)index
{
    if (![self canEditQueue] || index < 0 || static_cast<std::size_t>(index) >= displayedRows.size())
        return NO;
    const unsigned identifier = displayedRows[static_cast<std::size_t>(index)].id;
    // Committing a field edit on the focus change can refresh the rows.
    if (![window makeFirstResponder:table] || ![self canEditQueue])
        return NO;
    const auto row = queueRowIndexes.find(identifier);
    if (row == queueRowIndexes.end())
        return NO;
    [table selectRowIndexes:[NSIndexSet indexSetWithIndex:row->second] byExtendingSelection:NO];
    return YES;
}

- (BOOL)handleQueueKey:(NSEvent *)event
{
    if (!queue || quitPending || window.attachedSheet || ![self selectedEntry] ||
        !event.charactersIgnoringModifiers.length)
        return NO;
    const auto key = [event.charactersIgnoringModifiers characterAtIndex:0];
    const auto modifiers = event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagOption |
        NSEventModifierFlagControl | NSEventModifierFlagShift);
    if (!modifiers && (key == '\r' || key == NSEnterCharacter))
    {
        [self focusExport:nil];
        return YES;
    }
    if (![self canEditQueue])
        return NO;
    if (modifiers == NSEventModifierFlagCommand && key == NSUpArrowFunctionKey)
        [self moveSourceUp:nil];
    else if (modifiers == NSEventModifierFlagCommand && key == NSDownArrowFunctionKey)
        [self moveSourceDown:nil];
    else if (!modifiers && (key == NSDeleteCharacter || key == NSDeleteFunctionKey))
        [self removeSource:nil];
    else
        return NO;
    return YES;
}

- (BOOL)validateMenuItem:(NSMenuItem *)item
{
    const SEL action = item.action;
    if (action == @selector(togglePause:))
        item.title = text(cine::ui::tr(queue && queue->paused() ? "Resume Queue" : "Pause Queue"));
    if (!queue || quitPending || window.attachedSheet)
        return NO;
    if (action == @selector(showAppSettings:))
        return !queue->busy();
    const auto *entry = [self selectedEntry];
    const bool editable = [self canEditQueue];
    const auto &entries = queue->entries();
    if (action == @selector(moveSourceUp:)) return moveUpButton.enabled;
    if (action == @selector(moveSourceDown:)) return moveDownButton.enabled;
    if (action == @selector(selectActive:)) return queue->activeId() != 0;
    if (action == @selector(removeCompleted:))
        return editable && std::any_of(entries.begin(), entries.end(),
            [](const auto &row) { return row->complete; });
    if (action == @selector(clearQueue:)) return editable && !entries.empty();
    if (action == @selector(selectUnreadable:))
        return editable && cine::findUnreadableSource(entries) != entries.end();
    if (action == @selector(selectFailed:))
        return editable && cine::findFailedJob(entries) != entries.end();
    if (action == @selector(openSourceFolder:) || action == @selector(copySourcePath:))
        return entry != nullptr;
    if (action == @selector(openOutputFolder:))
    {
        item.title = entry && cine::hasRetainedOutput(*entry) ? localized("Open Recovered File Folder") : localized("Open Output Folder");
        return entry && cine::hasOutputFile(*entry, entry->complete);
    }
    if (action == @selector(copyOutputPath:))
    {
        item.title = text(entry ? cine::queueCopyOutputLabel(*entry, entry->complete) :
            cine::ui::tr("Copy planned output path"));
        return entry && (cine::hasOutputFile(*entry, entry->complete) || (editable && entry->ready));
    }
    if (action == @selector(showJobLog:))
        return entry && cine::queueEntryHasError(entry->state);
    if (action == @selector(editTracks:)) return editable && entry && entry->ready;
    if (action == @selector(editRange:)) return editable && entry && entry->ready && entry->info.duration > 0;
    if (action == @selector(focusQueueExportSection:)) return editable && entry;
    if (action == @selector(toggleMediaBrowsers:))
    {
        item.state = (isCompact ? compactPage == 0 : showMediaBrowsers) ? NSControlStateValueOn : NSControlStateValueOff;
        return YES;
    }
    if (action == @selector(focusMediaAddress:)) return editable;
    if (action == @selector(focusExport:) || action == @selector(focusQueue:) ||
        action == @selector(focusMediaBrowser:) || action == @selector(showPreview:) ||
        action == @selector(showSourceTracks:) || action == @selector(showSourceRange:) ||
        action == @selector(resetWorkspace:)) return YES;
    if (action == @selector(focusPresets:))
        return !quitPending && !window.attachedSheet;
    if (action == @selector(revealPreset:)) return presetBrowser.enabled && presetBrowser.hasAppliedPreset;
    if ((action == @selector(importPreset:) || action == @selector(exportPreset:) ||
        action == @selector(savePreset:) || action == @selector(applySelectedPreset:)) &&
        window.attachedSheet) return NO;
    if (action == @selector(applySelectedPreset:) || action == @selector(savePreset:) ||
        action == @selector(importPreset:) || action == @selector(exportPreset:))
        return [presetBrowser validateMenuItem:item];
    if (action == @selector(addFiles:)) return addButton.enabled;
    if (action == @selector(chooseFolder:)) return browseButton.enabled;
    // GTK keeps the File command available while idle, even when the
    // empty field disables the inline clear button.
    if (action == @selector(resetFolder:)) return editable;
    if (action == @selector(startQueue:)) return startButton.enabled;
    if (action == @selector(togglePause:)) return pauseButton.enabled;
    if (action == @selector(stopQueue:)) return stopButton.enabled;
    if (action == @selector(removeSource:)) return removeButton.enabled;
    if (action == @selector(reviewSource:))
    {
        item.title = reviewButton.enabled ? reviewButton.title : @"Review Source";
        return reviewButton.enabled;
    }
    if (action == @selector(openOutput:))
    {
        item.title = entry && cine::hasRetainedOutput(*entry) ? localized("Open Recovered File") : localized("Open Output File");
        return openOutputButton.enabled;
    }
    return action == @selector(showLog:);
}

- (std::string)startIssue
{
    reviewId = 0;
    cine::QueueStartTarget target;
    auto issue = cine::queueStartHint(queue->entries(), settings, complete, &target);
    reviewId = target.id;
    reviewEditor = target.editor;
    if (issue.empty())
        if (const auto unavailable = cine::codecUnavailableReason(settings.codec);
            !unavailable.empty() && (!cine::isVideoCodecPreset(settings.codec) ||
                cine::macos::queueUsesVideoCodec(queue->entries(), settings)))
            return std::string(settings.audioOnly() ? "Choose an available audio preset. · " :
                "Choose an available video codec. · ") + unavailable;
    return issue;
}

- (void)updateControls
{
    if (!queue)
        return;
    if (![self canEditQueue])
        [queueList clearDropHighlight];
    const bool busy = queue->busy();
    const bool editable = !busy && !quitPending;
    const auto issue = editable ? [self startIssue] : std::string{};
    addButton.enabled = editable;
    emptyAdd.enabled = editable;
    const BOOL hasEntries = !queue->entries().empty();
    NSTableHeaderView *visibleHeader = hasEntries ? queueHeader : nil;
    if (table.headerView != visibleHeader)
        table.headerView = visibleHeader;
    emptyQueue.hidden = hasEntries;
    if (table.usesAlternatingRowBackgroundColors != hasEntries)
        table.usesAlternatingRowBackgroundColors = hasEntries;
    moveUpButton.enabled = editable && table.selectedRow > 0;
    moveDownButton.enabled = editable && table.selectedRow >= 0 && table.selectedRow + 1 < table.numberOfRows;
    removeButton.enabled = editable && table.selectedRow >= 0;
    const auto *entry = [self selectedEntry];
    openOutputButton.enabled = !quitPending && entry && cine::hasOutputFile(*entry, entry->complete);
    outputActions.hidden = !openOutputButton.enabled;
    openOutputButton.title = entry && cine::hasRetainedOutput(*entry) ? localized("Open Recovered File") : localized("Open Output");
    startButton.enabled = editable && issue.empty();
    // A custom bezel color remains visible even when AppKit dims the label.
    // Use the native disabled bezel until the action becomes available.
    startButton.bezelColor = startButton.enabled ? NSColor.controlAccentColor : nil;
    const bool canControlBatch = busy && !queue->stopping() && !quitPending;
    // An explicit stop moves focus away while cancellation drains. If a
    // batch ends on its own and can be retried, GTK returns focus to Start.
    NSResponder *focused = window.firstResponder;
    if (!canControlBatch && !quitPending && (focused == stopButton || focused == pauseButton))
    {
        if (busy || !startButton.enabled || ![window makeFirstResponder:startButton])
        {
            NSView *target = isCompact && compactPage != 1 ? (NSView *)compactNavigation : table;
            [window makeFirstResponder:target];
        }
    }
    stopButton.enabled = canControlBatch;
    pauseButton.enabled = stopButton.enabled;
    NSString *pauseTitle = queue->paused() ? localized("Resume") : localized("Pause");
    if (![pauseButton.title isEqualToString:pauseTitle])
    {
        pauseButton.title = pauseTitle;
        pauseButton.toolTip = queue->paused() ? localized("Resume Queue") : localized("Pause Queue");
        icon(pauseButton, queue->paused() ? @"play.fill" : @"pause.fill");
    }
    browseButton.enabled = editable;
    destination.enabled = editable;
    if (!destination.currentEditor)
        destination.stringValue = text(settings.outputDirectory);
    [self updateDestinationDraftButtons];
    NSString *startIssueText = CineDisplayUTF8(issue);
    preflight.stringValue = editable && !queue->entries().empty() ? startIssueText : @"";
    preflight.toolTip = preflight.stringValue;
    destinationWarning.stringValue = text(folderIssue);
    destinationWarning.toolTip = destinationWarning.stringValue;
    [destinationWarning setAccessibilityValue:destinationWarning.stringValue];
    destinationWarning.hidden = folderIssue.empty();
    preflight.hidden = !preflight.stringValue.length;
    queueFeedback.hidden = preflight.hidden;
    reviewButton.enabled = !preflight.hidden && reviewId != 0;
    if (reviewButton.enabled)
    {
        reviewButton.title = reviewActionTitle(reviewEditor);
        [reviewButton setAccessibilityLabel:reviewActionAccessibilityLabel(reviewEditor)];
        [reviewButton setAccessibilityHelp:startIssueText];
    }
    else
    {
        [reviewButton setAccessibilityLabel:nil];
        [reviewButton setAccessibilityHelp:nil];
    }
    reviewButton.hidden = !reviewButton.enabled;
    NSString *headingText = text(cine::queueHeadingText(queue->entries(), complete));
    if (![queueHeading.stringValue isEqualToString:headingText])
    {
        queueHeading.stringValue = headingText;
        queueHeading.toolTip = headingText;
    }
    NSString *startHelp = quitPending ? localized("Cine Encoder is closing.") :
        busy ? localized("The queue is already running.") : startIssueText;
    startButton.toolTip = startButton.enabled ? localized("Start Queue (⌘↩)") : startHelp;
    [startButton setAccessibilityHelp:startButton.toolTip];
    mediaImport.enabled = editable;
    presetBrowser.enabled = editable;
    [presetBrowser settingsDidChange:settings];
    NSString *settingsState = text(cine::ui::tr(busy ? "Locked while encoding" : "Queue defaults"));
    if (![exportSettingsState.stringValue isEqualToString:settingsState])
        exportSettingsState.stringValue = settingsState;
    if (![exportSettingsState.toolTip isEqualToString:settingsState])
        exportSettingsState.toolTip = settingsState;
    const auto container = cine::exportContainerCaption(settings);
    exportContainer.stringValue = text(container);
    const auto &codecs = cine::codecs();
    const std::string_view video = static_cast<std::size_t>(settings.codec) < codecs.size()
        ? std::string_view(codecs[settings.codec].name) : std::string_view{};
    const auto exportDetails = cine::exportSettingsDetails(settings, video,
        exportChoiceLabel(cine::audioCodecChoices(), settings.audio),
        exportChoiceLabel(cine::subtitleCodecChoices(), settings.subtitle));
    exportContainer.toolTip = text(exportDetails);
    [exportContainer setAccessibilityHelp:exportContainer.toolTip];
    [exportForm updateSettings:settings entry:entry editable:editable];
    [exportForm setQueuedCropWarning:editable && settings.hasCrop()
        ? CineDisplayUTF8(cine::queuedCropHint(queue->entries(), settings, complete)) : @""];
    [sourceInspector updateEntry:entry settings:settings editable:editable];
    mediaPreview.playbackEnabled = editable;
    [mediaPreview updateEntry:entry];
}

- (void)setStatusMessage:(NSString *)message
{
    if (![status.stringValue isEqualToString:message])
    {
        status.stringValue = message;
        status.toolTip = message;
    }
}

- (std::string)activeQueueTiming
{
    if (queue->paused() || queue->stopping())
        return {};
    return cine::queueTimingText(queue->secondsRemaining(), settings.twoPass, queue->encodingSpeed());
}

- (BOOL)updateStatusOfSnapshot:(RowSnapshot &)snapshot entry:(const cine::QueueEntry &)entry
{
    const bool active = queue->activeId() == entry.id;
    auto [state, feedback] = cine::macos::queueRowFeedback(entry, settings, queue->busy(), active,
        queue->stopping(), queue->paused());
    const auto value = cine::queueDisplayProgress(entry.state, entry.progress);
    if (active || value > 0)
        state += " · " + std::to_string(static_cast<int>(value * 100)) + "%";
    auto timing = active ? [self activeQueueTiming] : std::string{};
    const bool showProgress = active || value > 0;
    if (snapshot.state == state && snapshot.error == feedback && snapshot.timing == timing &&
        snapshot.progress == value && snapshot.showProgress == showProgress && snapshot.showTiming == active)
        return NO;
    snapshot.state = std::move(state);
    snapshot.error = std::move(feedback);
    snapshot.timing = std::move(timing);
    snapshot.progress = value;
    snapshot.showProgress = showProgress;
    snapshot.showTiming = active;
    return YES;
}

- (RowSnapshot)snapshotForEntry:(const cine::QueueEntry &)entry output:(const std::filesystem::path &)output
{
    const auto folder = sourceFolders.find(entry.id);
    const bool actualOutput = cine::hasOutputFile(entry, entry.complete);
    RowSnapshot snapshot{};
    snapshot.id = entry.id;
    if (entry.ready || actualOutput)
        snapshot.output = output.u8string();
    snapshot.details = cine::macos::queueSourceDetails(entry, folder == sourceFolders.end() ? std::string{} : folder->second);
    snapshot.hasPoster = !entry.poster.pixels.empty();
    snapshot.actualOutput = actualOutput;
    snapshot.inspectionFailed = !entry.inspectionError.empty();
    [self updateStatusOfSnapshot:snapshot entry:entry];
    return snapshot;
}

- (void)reloadQueue
{
    [self reloadQueueSelectingFallback:-1];
}

- (void)reloadQueueSelectingFallback:(NSInteger)fallback
{
    const NSInteger selected = table.selectedRow;
    const unsigned selectedId = selected >= 0 && static_cast<std::size_t>(selected) < displayedRows.size()
        ? displayedRows[static_cast<std::size_t>(selected)].id : 0;
    const auto &entries = queue->entries();
    // There is no visible plan until a source is ready. Avoid probing output
    // names during the first render of a large, entirely uninspected import.
    const bool showAnyOutput = std::any_of(entries.begin(), entries.end(), [](const auto &entry) {
        return entry->ready || cine::hasOutputFile(*entry, entry->complete);
    });
    const auto destinations = showAnyOutput ? cine::queueDestinations(entries, settings, queue->busy(), complete)
                                            : std::unordered_map<unsigned, std::filesystem::path>{};
    const std::filesystem::path noOutput;
    std::vector<RowSnapshot> next;
    next.reserve(entries.size());
    NSMutableIndexSet *changed = [NSMutableIndexSet indexSet];
    const auto previousCount = displayedRows.size();
    const bool samePrefix = previousCount <= entries.size() &&
        std::equal(displayedRows.begin(), displayedRows.end(), entries.begin(),
            [](const auto &row, const auto &entry) { return row.id == entry->id; });
    const bool appendOnly = samePrefix && previousCount < entries.size();
    const bool structureChanged = !samePrefix || appendOnly;
    if (structureChanged)
    {
        sourceFolders = cine::queueSourceFolders(entries);
        queueRowIndexes.clear();
        queueRowIndexes.reserve(entries.size());
        for (std::size_t index = 0; index < entries.size(); ++index)
            queueRowIndexes.emplace(entries[index]->id, index);
        for (NSNumber *key in posters.allKeys)
            if (!queueRowIndexes.count(key.unsignedIntValue))
                [posters removeObjectForKey:key];
    }
    NSInteger selectedIndex = -1;
    for (const auto &entry : entries)
    {
        const auto index = next.size();
        if (entry->id == selectedId)
            selectedIndex = static_cast<NSInteger>(index);
        next.push_back([self snapshotForEntry:*entry output:(showAnyOutput ? destinations.at(entry->id) : noOutput)]);
        if (samePrefix && index < previousCount && !(displayedRows[index] == next.back()))
            [changed addIndex:index];
    }
    bool adjacentMove = !samePrefix && previousCount == next.size() && selected >= 0 && selectedIndex >= 0 &&
        (selectedIndex == selected + 1 || selectedIndex == selected - 1);
    if (adjacentMove)
    {
        const auto oldRow = static_cast<std::size_t>(selected);
        const auto newRow = static_cast<std::size_t>(selectedIndex);
        for (std::size_t index = 0; index < next.size(); ++index)
        {
            const auto previous = index == newRow ? oldRow : index == oldRow ? newRow : index;
            if (displayedRows[previous].id != next[index].id)
            {
                adjacentMove = false;
                [changed removeAllIndexes];
                break;
            }
            if (!(displayedRows[previous] == next[index]))
                [changed addIndex:index];
        }
    }
    NSMutableIndexSet *removed = nil;
    if (previousCount > next.size())
    {
        removed = [NSMutableIndexSet indexSet];
        std::size_t survivor = 0;
        for (std::size_t index = 0; index < previousCount; ++index)
        {
            if (survivor == next.size() || displayedRows[index].id != next[survivor].id)
                [removed addIndex:index];
            else
            {
                if (!(displayedRows[index] == next[survivor]))
                    [changed addIndex:survivor];
                ++survivor;
            }
        }
        if (survivor != next.size())
        {
            removed = nil;
            [changed removeAllIndexes];
        }
    }
    displayedRows = std::move(next);
    updatingQueueTable = true;
    if (structureChanged)
    {
        if (appendOnly)
            [table insertRowsAtIndexes:[NSIndexSet indexSetWithIndexesInRange:
                NSMakeRange(previousCount, entries.size() - previousCount)] withAnimation:NSTableViewAnimationEffectNone];
        else if (adjacentMove)
            [table moveRowAtIndex:selected toIndex:selectedIndex];
        else if (removed)
            [table removeRowsAtIndexes:removed withAnimation:NSTableViewAnimationEffectNone];
        else
            [table reloadData];
    }
    // Import selects the first row when nothing is selected, even if all
    // inputs were duplicates and there was no structural table update.
    if (selectedIndex < 0 && fallback >= 0 && !entries.empty())
        selectedIndex = std::min(fallback, static_cast<NSInteger>(entries.size()) - 1);
    if (selectedIndex >= 0 && table.selectedRow != selectedIndex)
        [table selectRowIndexes:[NSIndexSet indexSetWithIndex:selectedIndex] byExtendingSelection:NO];
    else if (structureChanged && selectedIndex < 0)
        [table deselectAll:nil];
    if (changed.count)
        [table reloadDataForRowIndexes:changed columnIndexes:[NSIndexSet indexSetWithIndexesInRange:
            NSMakeRange(0, table.numberOfColumns)]];
    updatingQueueTable = false;
    [self updateControls];
}

- (NSString *)queueTooltipForEntry:(const cine::QueueEntry &)entry snapshot:(const RowSnapshot &)snapshot
{
    auto tooltip = entry.path;
    if (const auto format = cine::queueSourceFormat(entry.info); !format.empty())
        tooltip += "\n" + format;
    tooltip += "\n" + snapshot.state;
    if (entry.trimEnabled)
        tooltip += "\n" + cine::queueRangeDetails(entry.trimStart, entry.trimEnd);
    if (!snapshot.timing.empty())
        tooltip += "\n" + snapshot.timing;
    if (!snapshot.error.empty())
        tooltip += "\n" + snapshot.error;
    if (!snapshot.output.empty())
        tooltip += std::string("\n") + cine::queueOutputPathLabel(entry, entry.complete) + snapshot.output;
    return CineDisplayUTF8(tooltip);
}

- (void)refreshActiveRow
{
    const auto idValue = queue->activeId();
    const auto at = queueRowIndexes.find(idValue);
    if (at == queueRowIndexes.end())
        return;
    const auto index = at->second;
    const auto &entries = queue->entries();
    if (index >= displayedRows.size() || index >= entries.size() || entries[index]->id != idValue)
        return;
    if (![self updateStatusOfSnapshot:displayedRows[index] entry:*entries[index]])
        return;
    const auto &snapshot = displayedRows[index];
    const NSInteger row = static_cast<NSInteger>(index);
    const NSInteger statusColumn = [table columnWithIdentifier:@"Status"];
    const NSInteger sourceColumn = [table columnWithIdentifier:@"Source"];
    // Like GTK, update the active row in place. Offscreen cells read the
    // updated snapshot from the data source when they become visible.
    QueueStatusCell *statusCell = statusColumn < 0 ? nil :
        (QueueStatusCell *)[table viewAtColumn:statusColumn row:row makeIfNecessary:NO];
    NSView *sourceCell = sourceColumn < 0 ? nil :
        [table viewAtColumn:sourceColumn row:row makeIfNecessary:NO];
    if (!statusCell && !sourceCell)
        return;
    NSString *tooltip = [self queueTooltipForEntry:*entries[index] snapshot:snapshot];
    if (statusCell)
        [self renderStatusCell:statusCell entry:*entries[index] snapshot:snapshot tooltip:tooltip];
    sourceCell.toolTip = tooltip;
    [sourceCell setAccessibilityHelp:tooltip];
}

- (void)renderStatusCell:(QueueStatusCell *)cell entry:(const cine::QueueEntry &)entry
    snapshot:(const RowSnapshot &)snapshot tooltip:(NSString *)tooltip
{
    [cell showState:CineDisplayUTF8(entry.complete ? "✓  " + snapshot.state : snapshot.state)
        timing:CineDisplayUTF8(snapshot.timing) fraction:snapshot.progress
        showProgress:snapshot.showProgress showTiming:snapshot.showTiming];
    cell.toolTip = tooltip;
}

- (void)reviewSource:(id)sender
{
    if (!queue || quitPending || window.attachedSheet || !reviewButton.enabled)
        return;
    // Ending a field edit can synchronously change the blocking issue.
    NSResponder *focused = window.firstResponder;
    if ([focused isKindOfClass:NSTextView.class] && ((NSTextView *)focused).fieldEditor)
    {
        if (![window makeFirstResponder:nil])
            return;
        [self updateControls];
        if (!reviewButton.enabled)
            return;
    }
    const auto editor = reviewEditor;
    if (editor == cine::QueueStartEditor::Unreadable)
    {
        [self selectUnreadable:sender];
        return;
    }
    if (editor != cine::QueueStartEditor::Crop && editor != cine::QueueStartEditor::RateControl &&
        ![self selectEntryId:reviewId])
        return;
    switch (editor)
    {
        case cine::QueueStartEditor::Tracks: [self editTracks:nil]; break;
        case cine::QueueStartEditor::Range: [sourceInspector focusRangeEnd]; break;
        case cine::QueueStartEditor::Unreadable: break;
        case cine::QueueStartEditor::Crop:
            [exportForm focusCrop];
            break;
        case cine::QueueStartEditor::Audio:
        case cine::QueueStartEditor::Subtitle:
            [exportForm focusAudioField:editor == cine::QueueStartEditor::Audio ? @"audio" : @"subtitle"];
            break;
        case cine::QueueStartEditor::RateControl:
            [exportForm focusRateControl];
            break;
    }
}

- (void)pollQueue:(NSTimer *)sender
{
    if (!queue)
        return;
    const bool changed = queue->poll();
    const bool busy = queue->busy();
    const bool batchEnded = batchStarted && !busy;
    NSString *batchResult = nil;
    BOOL batchHasFailures = NO;
    const auto messages = queue->takeLog();
    if (!messages.empty())
        [encodingLog appendMessages:CineDisplayUTF8(messages)];
    if (batchStarted)
    {
        auto message = queue->status();
        if (busy)
        {
            if (const auto *entry = [self displayedEntryForId:queue->activeId()])
            {
                const bool stopping = queue->stopping();
                const bool paused = queue->paused();
                message = cine::macos::activeJobSummary(
                    cine::queueJobPosition(queue->activeBatchSize(), queue->waitingJobs()),
                    cine::ui::tr(stopping ? "Stopping…" : paused ? "Paused" : entry->state.c_str()),
                    cine::queueDisplayProgress(entry->state, entry->progress), [self activeQueueTiming],
                    std::filesystem::u8path(entry->path).filename().u8string());
            }
        }
        else
        {
            message = cine::queueBatchSummary(message == "Queue stopped", queue->entries(), completedBefore, complete);
            const auto &entries = queue->entries();
            batchHasFailures = cine::findFailedJob(entries) != entries.end();
            batchStarted = false;
        }
        NSString *displayMessage = CineDisplayUTF8(message);
        if (batchEnded)
            batchResult = displayMessage;
        else
            [self setStatusMessage:displayMessage];
    }
    if (changed && !quitPending)
    {
        const auto &entries = queue->entries();
        // Poll updates inspection results without inserting or moving rows.
        // Only announce new failures so Dismiss survives later polling.
        std::string latestHeading;
        std::unordered_set<std::string> inspectionHeadings;
        for (std::size_t i = 0; i < entries.size(); ++i)
        {
            const auto &entry = *entries[i];
            if (entry.inspectionError.empty() ||
                (i < displayedRows.size() && displayedRows[i].id == entry.id && displayedRows[i].inspectionFailed))
                continue;
            if (auto heading = cine::queueJobLogHeading(entry); !heading.empty())
            {
                inspectionHeadings.insert(heading);
                latestHeading = std::move(heading);
            }
        }
        latestHeading = cine::macos::latestInspectionHeading(messages, inspectionHeadings, std::move(latestHeading));
        if (!latestHeading.empty())
        {
            NSString *heading = CineDisplayUTF8(latestHeading);
            [self presentFailure:heading batch:NO];
            failureLogHeading = heading;
        }
    }
    if (const auto external = queue->takeExternalTrackError(); !external.detail.empty() && !quitPending)
        [self reportWorkspaceFailure:CineDisplayUTF8(
            cine::externalTrackErrorMessage(std::filesystem::u8path(external.path).filename().u8string(), external.detail))];
    if (quitPending && !busy)
    {
        [self finishTermination];
        return;
    }
    if (changed || batchEnded)
        [self reloadQueue];
    else if (busy)
        [self refreshActiveRow];
    // GTK handles inspection results before announcing the end of a batch.
    // Refreshing the inspector can also report a preview failure synchronously.
    if (batchResult && !quitPending)
    {
        [self setStatusMessage:batchResult];
        if (batchHasFailures)
        {
            [self presentFailure:batchResult batch:YES];
            [encodingLog appendMessages:batchResult];
        }
        NSAccessibilityPostNotificationWithUserInfo(window, NSAccessibilityAnnouncementRequestedNotification,
            @{NSAccessibilityAnnouncementKey: batchResult, NSAccessibilityPriorityKey: @(NSAccessibilityPriorityMedium)});
    }
}

- (const cine::QueueEntry *)displayedEntryForId:(unsigned)identifier
{
    const auto at = queueRowIndexes.find(identifier);
    const auto &entries = queue->entries();
    if (at == queueRowIndexes.end() || at->second >= entries.size() || entries[at->second]->id != identifier)
        return nullptr;
    return entries[at->second].get();
}

- (const cine::QueueEntry *)selectedEntry
{
    if (!queue)
        return nullptr;
    const NSInteger index = table.selectedRow;
    if (index < 0 || static_cast<std::size_t>(index) >= queue->entries().size())
        return nullptr;
    return queue->entries()[static_cast<std::size_t>(index)].get();
}

- (NSInteger)numberOfRowsInTableView:(NSTableView *)view
{
    return queue ? static_cast<NSInteger>(queue->entries().size()) : 0;
}

- (NSView *)tableView:(NSTableView *)view viewForTableColumn:(NSTableColumn *)column row:(NSInteger)index
{
    if (!queue || index < 0 || static_cast<std::size_t>(index) >= displayedRows.size())
        return nil;
    const auto rowIndex = static_cast<std::size_t>(index);
    if (rowIndex >= queue->entries().size())
        return nil;
    const auto &entry = *queue->entries()[rowIndex];
    const auto &snapshot = displayedRows[rowIndex];
    if ([column.identifier isEqualToString:@"Source"])
    {
        QueueSourceCell *cell = [view makeViewWithIdentifier:column.identifier owner:self];
        if (!cell)
        {
            cell = [[QueueSourceCell alloc] initWithFrame:NSZeroRect];
            cell.identifier = column.identifier;
        }
        NSImage *poster = posters[@(entry.id)];
        if (!poster && snapshot.hasPoster)
        {
            poster = CineQueuePoster(entry.poster);
            if (poster)
                posters[@(entry.id)] = poster;
        }
        const auto name = std::filesystem::u8path(entry.path).filename().u8string();
        const auto output = snapshot.output.empty() ? std::string{}
            : (cine::hasRetainedOutput(entry) ? std::string("Kept: ") : std::string{}) +
                std::filesystem::u8path(snapshot.output).filename().u8string();
        [cell showName:CineDisplayUTF8(name) details:CineDisplayUTF8(snapshot.details) output:CineDisplayUTF8(output) poster:poster];
        cell.toolTip = [self queueTooltipForEntry:entry snapshot:snapshot];
        // Keep the full source name and path available when the cell is
        // reached via the keyboard or VoiceOver rather than the pointer.
        [cell setAccessibilityHelp:cell.toolTip];
        return cell;
    }
    QueueStatusCell *cell = [view makeViewWithIdentifier:column.identifier owner:self];
    if (!cell)
    {
        cell = [[QueueStatusCell alloc] initWithFrame:NSZeroRect];
        cell.identifier = column.identifier;
    }
    [self renderStatusCell:cell entry:entry snapshot:snapshot tooltip:[self queueTooltipForEntry:entry snapshot:snapshot]];
    return cell;
}

- (void)tableViewSelectionDidChange:(NSNotification *)notification
{
    if (notification.object == table && !updatingQueueTable)
        [self updateControls];
}

- (BOOL)openMediaURLs:(NSArray<NSURL *> *)urls
{
    if (![self canEditQueue])
    {
        if (queue && !queue->busy() && !quitPending)
            [self setStatusMessage:@"Close the current dialog before adding files."];
        return NO;
    }
    [window makeKeyAndOrderFront:nil];
    const BOOL opened = [self enqueueURLs:urls origin:QueueImportOrigin::Open];
    if (opened)
        [self focusQueue:nil];
    return opened;
}

- (BOOL)enqueueURLs:(NSArray<NSURL *> *)urls origin:(QueueImportOrigin)origin
{
    // A confirmed open-panel completion may run before AppKit detaches the sheet.
    if (!queue || quitPending || queue->busy())
        return NO;
    const bool isDrop = origin != QueueImportOrigin::Open;
    std::vector<std::string> files;
    for (NSURL *url in urls)
    {
        if (!url.isFileURL)
            continue;
        const auto localPath = path(url);
        std::error_code error;
        if (!localPath.empty() &&
            (origin != QueueImportOrigin::ExternalDrop ||
                std::filesystem::is_regular_file(std::filesystem::u8path(localPath), error)))
            files.push_back(localPath);
    }
    if (files.empty() && isDrop)
        return NO;
    [self updateDestinationIssue];
    const auto before = queue->entries().size();
    BOOL accepted = NO;
    try
    {
        const auto duplicates = queue->addFiles(files);
        const auto added = queue->entries().size() - before;
        const auto summary = cine::sourceAddSummary(added, duplicates, files.size() - added - duplicates,
            urls.count - files.size());
        if (!summary.empty())
            [self setStatusMessage:text(summary)];
        accepted = isDrop || added || duplicates;
    }
    catch (const std::exception &error)
    {
        [self reportWorkspaceFailure:CineDisplayUTF8(std::string("Could not add media files.\n") + error.what())];
        accepted = isDrop;
    }
    [self reloadQueueSelectingFallback:0];
    return accepted;
}

- (NSDragOperation)tableView:(NSTableView *)view validateDrop:(id<NSDraggingInfo>)info
    proposedRow:(NSInteger)rowIndex proposedDropOperation:(NSTableViewDropOperation)operation
{
    if (![self canEditQueue] || !(info.draggingSourceOperationMask & NSDragOperationCopy))
        return NSDragOperationNone;
    [view setDropRow:-1 dropOperation:NSTableViewDropOn];
    return NSDragOperationCopy;
}

- (BOOL)tableView:(NSTableView *)view acceptDrop:(id<NSDraggingInfo>)info
    row:(NSInteger)rowIndex dropOperation:(NSTableViewDropOperation)operation
{
    if (![self canEditQueue] || !(info.draggingSourceOperationMask & NSDragOperationCopy))
        return NO;
    NSArray<NSURL *> *urls = [info.draggingPasteboard readObjectsForClasses:@[NSURL.class] options:nil];
    return [self acceptDroppedURLs:urls source:info.draggingSource];
}

- (BOOL)acceptDroppedURLs:(NSArray<NSURL *> *)urls source:(id)source
{
    if (![self canEditQueue])
        return NO;
    const bool wasEmpty = queue->entries().empty();
    const BOOL fromBrowser = [mediaImport isBrowserDragSource:source];
    // Browser drags may contain a file that vanished after listing. GTK
    // acknowledges its local path and reports the skip in the import summary.
    const BOOL accepted = [self enqueueURLs:urls origin:
        (fromBrowser ? QueueImportOrigin::BrowserDrop : QueueImportOrigin::ExternalDrop)];
    if (!accepted)
    {
        NSString *hint = text(cine::ui::tr(cine::queueDropHint));
        [encodingLog appendMessages:hint];
        [self presentFailure:hint batch:NO];
        failureLogHeading = hint;
    }
    else if (wasEmpty && !queue->entries().empty())
        [window makeFirstResponder:table];
    return accepted;
}

- (void)showAppSettings:(id)sender
{
    if (!queue || queue->busy() || quitPending || window.attachedSheet)
        return;
    const auto &current = settings.outputNaming;
    NSPopUpButton *nameMode = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    [nameMode addItemsWithTitles:@[localized("Current filename"), localized("Custom filename")]];
    [nameMode selectItemAtIndex:current.useCustomName ? 1 : 0];
    NSTextField *name = [NSTextField textFieldWithString:CineDisplayUTF8(current.customName)];
    NSPopUpButton *suffixMode = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    [suffixMode addItemsWithTitles:@[localized("By name and index"), localized("By time and date")]];
    [suffixMode selectItemAtIndex:current.useTimestamp ? 1 : 0];
    NSTextField *suffix = [NSTextField textFieldWithString:CineDisplayUTF8(current.suffix)];
    __attribute__((objc_precise_lifetime)) CineOutputNamingFields *fields = [CineOutputNamingFields new];
    fields.name = name;
    fields.suffix = suffix;
    fields.manualSuffix = suffix.stringValue;
    fields.nameMode = nameMode;
    fields.suffixMode = suffixMode;
    fields.extension = text(settings.container);
    name.delegate = suffix.delegate = fields;
    nameMode.target = suffixMode.target = fields;
    nameMode.action = @selector(nameModeChanged:);
    suffixMode.action = @selector(suffixModeChanged:);
    [fields nameModeChanged:nameMode];
    [fields suffixModeChanged:suffixMode];
    for (NSControl *control in @[nameMode, name, suffixMode, suffix])
        [control.widthAnchor constraintGreaterThanOrEqualToConstant:200].active = YES;
    [nameMode setAccessibilityLabel:localized("Filename")];
    [name setAccessibilityLabel:localized("Custom filename")];
    [suffixMode setAccessibilityLabel:localized("Suffix")];
    [suffix setAccessibilityLabel:localized("Custom suffix")];
    NSGridView *form = [NSGridView gridViewWithViews:@[
        @[[NSTextField labelWithString:localized("Filename")], nameMode],
        @[[NSTextField labelWithString:localized("Custom filename")], name],
        @[[NSTextField labelWithString:localized("Suffix")], suffixMode],
        @[[NSTextField labelWithString:localized("Custom suffix")], suffix]]];
    form.rowSpacing = 8;
    form.columnSpacing = 10;
    NSTextField *preview = [NSTextField wrappingLabelWithString:@""];
    preview.identifier = @"OutputNamingPreview";
    preview.maximumNumberOfLines = 2;
    [preview setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSStackView *content = column(@[form, preview]);
    content.alignment = NSLayoutAttributeLeading;
    content.spacing = 10;
    [preview.widthAnchor constraintEqualToAnchor:form.widthAnchor].active = YES;
    NSAlert *dialog = [[NSAlert alloc] init];
    dialog.messageText = localized("Settings");
    fields.preview = preview;
    fields.save = [dialog addButtonWithTitle:localized("Save")];
    [dialog addButtonWithTitle:localized("Cancel")];
    [fields updatePreview];
    const NSSize size = content.fittingSize;
    content.frame = NSMakeRect(0, 0, size.width, size.height);
    dialog.accessoryView = content;
    [dialog layout];
    dialog.window.initialFirstResponder = nameMode;
    while ([dialog runModal] == NSAlertFirstButtonReturn)
    {
        auto naming = [fields draft];
        if (const auto *issue = naming.validationError())
        {
            dialog.informativeText = localized(issue);
            continue;
        }
        settings.outputNaming = std::move(naming);
        cine::macos::saveExportSettings(settings);
        [self reloadQueue];
        break;
    }
}

- (void)addFiles:(id)sender
{
    if (!queue || quitPending || queue->busy() || window.attachedSheet)
        return;
    [mediaImport chooseFilesForWindow:window focusFirstJob:sender == emptyAdd];
}

- (void)removeSource:(id)sender
{
    if (const auto *entry = [self selectedEntry]; entry && [self canEditQueue])
    {
        const NSInteger removed = table.selectedRow;
        queue->remove(entry->id);
        [self updateDestinationIssue];
        [self reloadQueueSelectingFallback:removed];
        if (queue->entries().empty())
            [self focusQueue:nil];
        else if (table.selectedRow >= 0)
            [table scrollRowToVisible:table.selectedRow];
    }
}

- (void)moveSource:(int)direction
{
    if (const auto *entry = [self selectedEntry]; entry && [self canEditQueue])
    {
        const NSInteger targetRow = table.selectedRow + direction;
        if (targetRow < 0 || targetRow >= table.numberOfRows)
            return;
        NSButton *button = direction < 0 ? moveUpButton : moveDownButton;
        const BOOL buttonHadFocus = window.firstResponder == button;
        queue->move(entry->id, direction);
        [self reloadQueue];
        if (table.selectedRow >= 0)
            [table scrollRowToVisible:table.selectedRow];
        if (buttonHadFocus && !button.enabled)
            [window makeFirstResponder:table];
    }
}
- (void)moveSourceUp:(id)sender { [self moveSource:-1]; }
- (void)moveSourceDown:(id)sender { [self moveSource:1]; }

- (void)removeCompleted:(id)sender
{
    if (![self canEditQueue])
        return;
    const auto previousCount = queue->entries().size();
    queue->removeCompleted();
    if (queue->entries().size() == previousCount)
        return;
    [self updateDestinationIssue];
    [self reloadQueue];
    if (queue->entries().empty())
        [self focusQueue:nil];
    else if (!queuePane.hidden && table.selectedRow >= 0)
        [table scrollRowToVisible:table.selectedRow];
}

- (void)clearQueue:(id)sender
{
    if (![self canEditQueue] || queue->entries().empty())
        return;
    NSAlert *dialog = [[NSAlert alloc] init];
    dialog.messageText = @"Clear all queued jobs?";
    dialog.informativeText = @"This removes the jobs and their per-file settings from the queue.";
    NSButton *cancel = [dialog addButtonWithTitle:@"Cancel"];
    cancel.keyEquivalent = @"\r";
    NSButton *clear = [dialog addButtonWithTitle:@"Clear Queue"];
    clear.keyEquivalent = @"";
    clear.hasDestructiveAction = YES;
    [dialog beginSheetModalForWindow:window completionHandler:^(NSModalResponse response) {
        if (response == NSAlertSecondButtonReturn && self->queue && !self->quitPending && !self->queue->busy())
        {
            self->queue->clear();
            [self updateDestinationIssue];
            [self reloadQueue];
            [self focusQueue:nil];
        }
    }];
}

- (BOOL)selectEntryId:(unsigned)identifier
{
    if (!identifier || !queueRowIndexes.count(identifier))
        return NO;
    [self switchToPage:1];
    // Ending field editing can synchronously refresh displayedRows.
    if (![window makeFirstResponder:table])
        return NO;
    const auto at = queueRowIndexes.find(identifier);
    if (at == queueRowIndexes.end())
        return NO;
    const auto index = at->second;
    [table selectRowIndexes:[NSIndexSet indexSetWithIndex:index] byExtendingSelection:NO];
    [table scrollRowToVisible:index];
    return YES;
}
- (void)selectActive:(id)sender
{
    if (queue && queue->busy() && !quitPending && !window.attachedSheet)
        [self selectEntryId:queue->activeId()];
}
- (void)selectUnreadable:(id)sender
{
    if (![self canEditQueue]) return;
    const auto &entries = queue->entries();
    const auto at = cine::findUnreadableSource(entries);
    if (at != entries.end() && [self selectEntryId:(*at)->id])
    {
        [sourceInspector showTracks];
        [window makeFirstResponder:table];
    }
}
- (void)selectFailed:(id)sender
{
    if (![self canEditQueue]) return;
    const auto &entries = queue->entries();
    const auto at = cine::findFailedJob(entries);
    if (at != entries.end()) [self selectEntryId:(*at)->id];
}

- (void)presentFailure:(NSString *)message batch:(BOOL)batch
{
    failureIsBatch = batch;
    failureLogHeading = nil;
    failureMessage.stringValue = message;
    failureMessage.toolTip = message;
    [failureMessage setAccessibilityHelp:nil];
    failureAction.title = batch ? @"Review Failures" : @"View Log";
    failureBanner.hidden = NO;
}

- (void)dismissBatchFailures:(id)sender
{
    NSResponder *focused = window.firstResponder;
    const BOOL focusInBanner = !failureBanner.hidden && [focused isKindOfClass:NSView.class] &&
        [(NSView *)focused isDescendantOf:failureBanner];
    if (focusInBanner)
    {
        NSView *target = isCompact && compactPage != 1 ? (NSView *)compactNavigation
            : table.numberOfRows ? (NSView *)table : addButton;
        if (![window makeFirstResponder:target])
            [window makeFirstResponder:nil];
    }
    failureBanner.hidden = YES;
}

- (void)reportWorkspaceFailure:(NSString *)message
{
    // Like GTK, keep the live batch summary visible when a separate
    // operation fails (for example, opening an earlier job's output).
    if (!queue || !queue->busy())
        [self setStatusMessage:message];
    [self presentFailure:message batch:NO];
    [encodingLog appendMessages:message];
    failureLogHeading = message;
}

- (void)reviewBatchFailures:(id)sender
{
    if (!queue || quitPending || window.attachedSheet || failureBanner.hidden)
        return;
    NSString *heading = failureLogHeading;
    const BOOL reviewFailedJob = failureIsBatch && !queue->busy();
    // Consume only the banner that was acted on. Selecting the failed row
    // can synchronously report another error while updating its inspector.
    [self dismissBatchFailures:nil];
    if (reviewFailedJob)
    {
        const auto &entries = queue->entries();
        const auto failed = cine::findFailedJob(entries);
        if (failed != entries.end())
        {
            const auto idValue = (*failed)->id;
            heading = CineDisplayUTF8(cine::queueJobLogHeading(**failed));
            [self selectEntryId:idValue];
        }
    }
    [self revealLogHeading:heading];
}

- (void)openFolderForPath:(const std::string &)file
{
    const auto folder = std::filesystem::u8path(file).parent_path().u8string();
    NSURL *url = [NSURL fileURLWithFileSystemRepresentation:folder.c_str() isDirectory:YES relativeToURL:nil];
    if (!url || ![NSWorkspace.sharedWorkspace openURL:url])
        [self reportWorkspaceFailure:CineDisplayUTF8("Could not open folder. · " + folder)];
}
- (void)openSourceFolder:(id)sender
{
    if (const auto *entry = [self selectedEntry]; entry && !quitPending && !window.attachedSheet)
        [self openFolderForPath:entry->path];
}
- (void)openOutputFolder:(id)sender
{
    if (const auto *entry = [self selectedEntry]; entry && !quitPending && !window.attachedSheet &&
        cine::hasOutputFile(*entry, entry->complete))
        [self openFolderForPath:entry->output];
}
- (void)copyQueuePath:(const std::string &)value message:(NSString *)message
{
    if (value.empty())
        return;
    NSPasteboard *clipboard = NSPasteboard.generalPasteboard;
    [clipboard clearContents];
    if ([clipboard setString:text(value) forType:NSPasteboardTypeString] && message.length)
        [self setStatusMessage:message];
}
- (void)copySourcePath:(id)sender
{
    if (const auto *entry = [self selectedEntry]; entry && !quitPending && !window.attachedSheet)
        [self copyQueuePath:entry->path message:queue->busy() ? nil : text(cine::ui::tr("Source path copied"))];
}
- (void)copyOutputPath:(id)sender
{
    if (const auto *entry = [self selectedEntry]; entry && !quitPending && !window.attachedSheet)
    {
        // Match GTK: resolve a planned path against the filesystem at the time of copying.
        const auto actual = cine::hasOutputFile(*entry, entry->complete);
        if (!actual && (queue->busy() || !entry->ready))
            return;
        const auto output = actual ? entry->output :
            cine::queueDestinations(queue->entries(), settings, false, complete).at(entry->id).u8string();
        [self copyQueuePath:output message:queue->busy() ? nil : text(cine::queueCopiedOutputStatus(*entry, entry->complete))];
    }
}
- (void)selectLibraryPage:(NSInteger)page
{
    libraryPage = page;
    [NSUserDefaults.standardUserDefaults setInteger:page forKey:@"LibraryWorkspacePage"];
}

- (void)updateWideMediaVisibility
{
    if (isCompact)
        return;
    [self updateWideDividers];
    if (showMediaBrowsers)
    {
        libraryPane.hidden = NO;
        [NSLayoutConstraint activateConstraints:@[wideMediaWidth, wideMediaHeight, wideMediaMinimum]];
    }
    else
    {
        [NSLayoutConstraint deactivateConstraints:@[wideMediaWidth, wideMediaHeight, wideMediaMinimum]];
        libraryPane.hidden = YES;
    }
}

- (void)updateWideDividers
{
    if (isCompact)
        exportDividerHeight.active = NO;
    if (isCompact || !showMediaBrowsers)
        libraryDividerHeight.active = NO;
    exportDivider.hidden = isCompact;
    libraryDivider.hidden = isCompact || !showMediaBrowsers;
    if (!exportDivider.hidden)
        exportDividerHeight.active = YES;
    if (!libraryDivider.hidden)
        libraryDividerHeight.active = YES;
}

- (BOOL)resizeWidePane:(BOOL)library by:(CGFloat)delta
{
    if (isCompact || (library && !showMediaBrowsers) || delta == 0)
        return NO;
    NSLayoutConstraint *width = library ? wideMediaWidth : wideExportWidth;
    const CGFloat current = NSWidth((library ? libraryPane : exportPane).frame);
    const CGFloat minimum = library ? wideMediaMinimum.constant : wideExportMinimum.constant;
    const CGFloat desired = cine::macos::widePaneDragWidth(current, NSWidth(queuePane.frame), delta,
        minimum, wideQueueMinimum.constant);
    if (desired == current)
        return NO;
    width.constant = desired;
    [window.contentView layoutSubtreeIfNeeded];
    return YES;
}

- (void)setMediaBrowserVisible:(BOOL)visible
{
    if (!visible && showMediaBrowsers && !isCompact)
        [self rememberWideLibraryDivider];
    showMediaBrowsers = visible;
    [NSUserDefaults.standardUserDefaults setBool:visible forKey:@"ShowMediaBrowsers"];
    [self updateWideMediaVisibility];
    [self restoreWideLibraryDividerIfNeeded];
    [window recalculateKeyViewLoop];
}

- (void)toggleMediaBrowsers:(id)sender
{
    if (isCompact)
    {
        if (compactPage == 0)
            [self focusQueue:nil];
        else
            [self focusMediaBrowser:nil];
    }
    else
    {
        [self setMediaBrowserVisible:!showMediaBrowsers];
        if (!showMediaBrowsers)
            [self focusQueue:nil];
    }
}

- (void)focusMediaAddress:(id)sender
{
    [self focusMediaBrowser:nil];
    [mediaImport focusLocation];
}

- (void)showPreview:(id)sender
{
    [self switchToPage:1];
    [sourceInspector showPreview];
}

- (void)showSourceTracks:(id)sender
{
    [self switchToPage:1];
    [sourceInspector showTracks];
}

- (void)showSourceRange:(id)sender
{
    [self switchToPage:1];
    [sourceInspector showRange];
}

- (void)resetWorkspace:(id)sender
{
    const BOOL focusInInspector = [viewOwningFocus(window.firstResponder) isDescendantOf:sourceInspector.view];
    wideMediaWidth.constant = 260;
    wideExportWidth.constant = 265;
    wideLibraryFraction = 0.49;
    [self setMediaBrowserVisible:YES];
    [self selectLibraryPage:0];
    // Resetting wide dividers does not interrupt an editor in another pane.
    // In compact mode the Queue page must be revealed to show Preview.
    if (isCompact || focusInInspector)
        [self focusQueue:nil];
    [sourceInspector showPreview];
    [window.contentView layoutSubtreeIfNeeded];
    resetVerticalDivider(queueSplit, 0.46);
    if (!isCompact)
        resetVerticalDivider(librarySplit.splitView, wideLibraryFraction);
}

- (void)focusMediaBrowser:(id)sender
{
    [self switchToPage:0];
    if (!isCompact && !showMediaBrowsers)
        [self setMediaBrowserVisible:YES];
    [self selectLibraryPage:0];
    [mediaImport focusBrowser];
}

- (void)focusQueue:(id)sender
{
    [self switchToPage:1];
    [window makeFirstResponder:table.numberOfRows ? (NSView *)table : addButton];
}

- (void)focusExport:(id)sender
{
    [self switchToPage:2];
    [exportForm focusCategory];
}

- (void)activateQueueRow:(NSTableView *)sender
{
    if (queue && !quitPending && !window.attachedSheet &&
        sender.clickedRow >= 0 && sender.clickedRow < sender.numberOfRows)
        [self focusExport:sender];
}

- (void)focusQueueExportSection:(NSMenuItem *)sender
{
    if (![self canEditQueue])
        return;
    NSString *section = sender.representedObject;
    if ([section isEqualToString:@"Audio & subtitles"])
        if (const auto *entry = [self selectedEntry])
            if (const char *field = cine::trackExportSettingsTarget(*entry, settings))
            {
                [exportForm focusAudioField:text(field)];
                return;
            }
    [exportForm focusSectionNamed:section];
}

- (void)editTracks:(id)sender
{
    const auto *entry = [self selectedEntry];
    if (!entry || !entry->ready || ![self canEditQueue])
        return;
    NSInteger row = -1;
    if (!entry->loading && settings.audioOnly() && settings.includesTrack(cine::Job::MediaType::Audio))
    {
        const auto at = std::find_if(entry->tracks.begin(), entry->tracks.end(),
            [](const auto &selection) { return selection.track.type == cine::Job::MediaType::Audio; });
        if (at != entry->tracks.end())
            row = std::distance(entry->tracks.begin(), at);
    }
    [self switchToPage:1];
    [sourceInspector focusTrackEditorAtRow:row];
}

- (void)editRange:(id)sender
{
    if (const auto *entry = [self selectedEntry]; entry && entry->ready && entry->info.duration > 0 &&
        [self canEditQueue])
    {
        [self switchToPage:1];
        [sourceInspector focusRangeToggle];
    }
}

- (void)editTrackOfSource:(unsigned)identifier index:(NSUInteger)index field:(SourceTrackField)field
    value:(NSString *)value
{
    if (![self canEditQueue])
        return;
    if (auto *entry = queue->find(identifier); entry && entry->ready && index < entry->tracks.size())
    {
        auto &selection = entry->tracks[index];
        switch (field)
        {
            case SourceTrackFieldEnabled: selection.enabled = value.boolValue; break;
            case SourceTrackFieldLanguage: selection.track.language = value.UTF8String ?: ""; break;
            case SourceTrackFieldTitle: selection.track.title = value.UTF8String ?: ""; break;
            case SourceTrackFieldDefault:
                if (value.boolValue)
                    selection.track.disposition |= 1;
                else
                    selection.track.disposition &= ~1;
                break;
        }
        [self reloadQueue];
    }
}

- (void)updatePreviewActivity
{
    // GTK's iconified state changes geometry bookkeeping, not playback.
    // A minimized window is still an open workspace with a live playhead.
    const BOOL openOnDesktop = (window.visible || window.miniaturized) && !NSApp.hidden;
    [mediaPreview setActive:openOnDesktop && !quitPending];
}

- (void)windowDidChangeOcclusionState:(NSNotification *)notification
{
    [self updatePreviewActivity];
    [encodingLog refreshIfVisible];
}

- (void)windowDidMiniaturize:(NSNotification *)notification
{
    [self updatePreviewActivity];
}

- (void)windowDidDeminiaturize:(NSNotification *)notification
{
    [self updatePreviewActivity];
    [encodingLog refreshIfVisible];
}

- (void)markRangeOfSource:(unsigned)identifier outPoint:(BOOL)outPoint seconds:(double)seconds
{
    if (![self canEditQueue] || !std::isfinite(seconds))
        return;
    if (auto *entry = queue->find(identifier); entry && entry->ready && entry->info.duration > 0)
    {
        const auto point = std::clamp(seconds, 0.0, entry->info.duration);
        [self editRangeOfSource:identifier enabled:YES start:outPoint ? entry->trimStart : point
            end:outPoint ? point : entry->trimEnd];
    }
}

- (void)editRangeOfSource:(unsigned)identifier enabled:(BOOL)enabled start:(double)start end:(double)end
{
    if (![self canEditQueue] || !std::isfinite(start) || !std::isfinite(end))
        return;
    if (auto *entry = queue->find(identifier); entry && entry->ready && entry->info.duration > 0)
    {
        if (entry->trimEnabled == static_cast<bool>(enabled) && entry->trimStart == start && entry->trimEnd == end)
            return;
        entry->trimEnabled = enabled;
        entry->trimStart = start;
        entry->trimEnd = end;
        [self reloadQueue];
    }
}

- (void)addExternalTracks:(NSArray<NSURL *> *)urls toSource:(unsigned)identifier
{
    if (!queue || quitPending || queue->busy())
        return;
    // Revalidate the captured source when the picker returns, rather than
    // reusing the current selection or starting another inspection on it.
    const auto *entry = queue->find(identifier);
    if (!entry || !entry->ready || entry->loading)
        return;
    std::vector<std::string> files;
    NSMutableArray<NSString *> *unavailable = [NSMutableArray array];
    for (NSURL *url in urls)
    {
        if (!url.isFileURL)
            continue;
        auto file = path(url);
        std::error_code error;
        if (!file.empty() && std::filesystem::is_regular_file(std::filesystem::u8path(file), error))
            files.emplace_back(std::move(file));
        else
            [unavailable addObject:url.path ?: url.absoluteString];
    }
    if (unavailable.count)
        [self reportWorkspaceFailure:[NSString stringWithFormat:@"Not a readable external track: %@",
            [unavailable componentsJoinedByString:@"\n"]]];
    if (files.empty())
        return;
    try
    {
        queue->addExternal(identifier, files);
        [self reloadQueue];
    }
    catch (const std::exception &error)
    {
        [self reportWorkspaceFailure:CineDisplayUTF8(error.what())];
    }
}

- (void)openOutput:(id)sender
{
    const auto *entry = [self selectedEntry];
    if (quitPending || window.attachedSheet || !entry || !cine::hasOutputFile(*entry, entry->complete))
        return;
    std::error_code error;
    if (!std::filesystem::is_regular_file(std::filesystem::u8path(entry->output), error))
    {
        [self reportWorkspaceFailure:CineDisplayUTF8("Output file is no longer available. · " + entry->output)];
        return;
    }
    NSURL *url = [NSURL fileURLWithFileSystemRepresentation:entry->output.c_str() isDirectory:NO relativeToURL:nil];
    if (!url || ![NSWorkspace.sharedWorkspace openURL:url])
        [self reportWorkspaceFailure:CineDisplayUTF8("Could not open the output file. · " + entry->output)];
}

- (void)showLog:(id)sender
{
    [self revealLogHeading:nil];
}

- (void)revealLogHeading:(NSString *)heading
{
    if (quitPending || window.attachedSheet)
        return;
    [self switchToPage:1];
    [sourceInspector showLog];
    [encodingLog revealHeading:heading];
}

- (void)showJobLog:(id)sender
{
    if (const auto *entry = [self selectedEntry]; entry && !quitPending && !window.attachedSheet &&
        cine::queueEntryHasError(entry->state))
        [self revealLogHeading:CineDisplayUTF8(cine::queueJobLogHeading(*entry))];
}

- (void)focusPresets:(id)sender
{
    if (quitPending || window.attachedSheet)
        return;
    [self showPresets];
    [presetBrowser selectSearchQuery];
}

- (void)revealPreset:(id)sender
{
    [self showPresets];
    [presetBrowser revealAppliedPreset];
}

- (void)showPresets
{
    [self switchToPage:0];
    if (!isCompact && !showMediaBrowsers)
        [self setMediaBrowserVisible:YES];
    [self selectLibraryPage:1];
}
- (void)applySelectedPreset:(id)sender
{
    if (!window.attachedSheet)
        [presetBrowser applySelectedPreset:sender];
}
- (void)savePreset:(id)sender { [presetBrowser beginSavePresetForWindow:window]; }
- (void)importPreset:(id)sender { [presetBrowser beginImportPresetForWindow:window]; }
- (void)exportPreset:(id)sender { [presetBrowser beginExportPresetForWindow:window sender:sender]; }

- (BOOL)applyEncodingSettings:(const cine::EncodingSettings &)next
{
    if (!queue || quitPending || queue->busy())
        return NO;
    auto constrained = next;
    cine::constrainEncodingSettings(constrained);
    settings = std::move(constrained);
    [self updateDestinationIssue];
    cine::macos::saveExportSettings(settings);
    [self reloadQueue];
    return YES;
}

- (void)changeExportValues:(NSDictionary<NSString *, NSString *> *)changes
{
    if (!queue || quitPending || queue->busy())
        return;
    try
    {
        cine::Job::Options values;
        for (NSString *key in changes)
            values[key.UTF8String ?: ""] = changes[key].UTF8String ?: "";
        const auto next = cine::macos::editedExportSettings(settings, values);
        if (next.values() != settings.values())
            [self applyEncodingSettings:next];
    }
    catch (const std::exception &error)
    {
        [self setStatusMessage:text(error.what())];
        [self updateControls];
    }
}

- (void)updateDestinationIssue
{
    const char *issue = cine::outputFolderIssue(settings.outputDirectory);
    folderIssue = issue ? issue : "";
}

- (void)commitDestination:(NSTextField *)sender
{
    if (!queue || quitPending || queue->busy())
        return;
    std::string folder;
    if (!destinationPath(sender.currentEditor ? sender.currentEditor.string : sender.stringValue, folder))
    {
        [self setStatusMessage:@"Enter a valid output folder path."];
        return;
    }
    if (folder == settings.outputDirectory)
    {
        // A directory or a file reserving an output name may have changed
        // outside Cine Encoder, even when the text did not change.
        [self updateDestinationIssue];
        [self reloadQueue];
        return;
    }
    auto next = settings;
    next.outputDirectory = folder;
    [self applyEncodingSettings:next];
}

- (void)focusDestinationForCorrection
{
    [self switchToPage:1];
    if ([window makeFirstResponder:destination])
        [destination selectText:nil];
}

- (BOOL)commitDestinationIfEditing
{
    NSText *editor = destination.currentEditor;
    std::string ignored;
    if (!destinationPath(editor ? editor.string : destination.stringValue, ignored))
    {
        [self setStatusMessage:@"Enter a valid output folder path."];
        [self focusDestinationForCorrection];
        return NO;
    }
    return !editor || [window makeFirstResponder:nil];
}

- (void)updateDestinationDraftButtons
{
    NSText *editor = destination.currentEditor;
    NSString *draft = editor ? editor.string : destination.stringValue;
    resetButton.enabled = destination.enabled && draft.length != 0;
    const BOOL showError = !folderIssue.empty() && [draft isEqualToString:text(settings.outputDirectory)];
    NSString *pathHelp = draft.length ? draft : @"Same folder as source";
    NSString *instructions = @"Return applies this path. Esc discards edits. An empty field uses each source folder.";
    destination.textColor = showError ? NSColor.systemRedColor : NSColor.controlTextColor;
    destination.toolTip = showError ? [NSString stringWithFormat:@"%@\n%@", pathHelp, text(folderIssue)] : pathHelp;
    [destination setAccessibilityHelp:showError ? text(folderIssue) : instructions];
}

- (void)controlTextDidChange:(NSNotification *)notification
{
    if (notification.object == destination)
        [self updateDestinationDraftButtons];
}

- (void)controlTextDidEndEditing:(NSNotification *)notification
{
    if (notification.object != destination)
        return;
    if ([notification.userInfo[@"NSTextMovement"] integerValue] == NSCancelTextMovement)
    {
        destination.stringValue = text(settings.outputDirectory);
        [self updateDestinationDraftButtons];
        return;
    }
    [self commitDestination:destination];
}

- (BOOL)control:(NSControl *)control textView:(NSTextView *)editor doCommandBySelector:(SEL)command
{
    if (control != destination || !destination.enabled || command != @selector(cancelOperation:))
        return NO;
    NSString *committed = text(settings.outputDirectory);
    if ([editor.string isEqualToString:committed])
        return NO;
    editor.string = committed;
    destination.stringValue = committed;
    [editor setSelectedRange:NSMakeRange(committed.length, 0)];
    [self updateDestinationDraftButtons];
    return YES;
}

- (void)chooseFolder:(id)sender
{
    if (!queue || quitPending || queue->busy() || window.attachedSheet)
        return;
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.canChooseFiles = NO;
    panel.canChooseDirectories = YES;
    panel.canCreateDirectories = YES;
    panel.allowsMultipleSelection = NO;
    panel.title = localized("Output Folder");
    panel.prompt = @"Use This Folder";
    const auto *entry = [self selectedEntry];
    NSText *editor = destination.currentEditor;
    NSString *draft = editor ? editor.string : destination.stringValue;
    std::string draftPath;
    if (!destinationPath(draft, draftPath))
        draftPath = settings.outputDirectory;
    const auto folder = cine::outputPickerFolder(draftPath, entry ? entry->path : "");
    if (!folder.empty())
        panel.directoryURL = [NSURL fileURLWithFileSystemRepresentation:folder.c_str()
            isDirectory:YES relativeToURL:nil];
    [panel beginSheetModalForWindow:window completionHandler:^(NSModalResponse response) {
        if (response == NSModalResponseOK)
            [self applyPickedOutputFolder:panel.URL];
    }];
}

- (void)applyPickedOutputFolder:(NSURL *)folder
{
    if (!queue || quitPending || queue->busy() || !folder)
        return;
    auto selectedPath = folder.isFileURL ? path(folder) : std::string{};
    if (selectedPath.empty())
    {
        // An unusable chooser result must not activate Use Source Folders.
        [self setStatusMessage:@"Enter a valid output folder path."];
        return;
    }
    auto next = settings;
    next.outputDirectory = std::move(selectedPath);
    // A field editor restored after the sheet must not commit the old draft.
    if (NSText *activeEditor = destination.currentEditor)
        activeEditor.string = folder.path ?: @"";
    [self applyEncodingSettings:next];
}

- (void)resetFolder:(id)sender
{
    if (!queue || quitPending || queue->busy() || window.attachedSheet)
        return;
    auto next = settings;
    next.outputDirectory.clear();
    destination.stringValue = @"";
    if (NSText *editor = destination.currentEditor)
        editor.string = @"";
    [self applyEncodingSettings:next];
    // GTK's inline reset returns focus to the path. The File command
    // clears the same setting without navigating away from the active pane.
    if (sender == resetButton)
    {
        [self switchToPage:1];
        [window makeFirstResponder:destination];
    }
}

- (void)startQueue:(id)sender
{
    if (!queue || quitPending || queue->busy() || window.attachedSheet)
        return;
    if (![self commitDestinationIfEditing] || ![exportForm commitEdits] || ![sourceInspector commitEdits])
        return;
    if (const auto issue = [self startIssue]; !issue.empty())
    {
        [self updateControls];
        return;
    }
    try
    {
        [self updateDestinationIssue];
        if (folderIssue.empty())
            folderIssue = outputIssue(*queue, settings);
        if (!folderIssue.empty())
        {
            [self updateControls];
            [self focusDestinationForCorrection];
            return;
        }
        const auto &entries = queue->entries();
        completedBefore = std::count_if(entries.begin(), entries.end(),
            [](const auto &entry) { return entry->complete; });
        const bool startHadFocus = window.firstResponder == startButton;
        queue->start(settings);
        [self dismissBatchFailures:nil];
        batchStarted = true;
        [self reloadQueue];
        if (startHadFocus && pauseButton.enabled)
            [window makeFirstResponder:pauseButton];
        [self pollQueue:nil];
    }
    catch (const std::exception &error)
    {
        NSString *message = CineDisplayUTF8(std::string(cine::ui::tr("Could not start encoding.")) +
            "\n" + cine::queueStartErrorText(error.what()));
        [self reportWorkspaceFailure:message];
    }
}

- (void)togglePause:(id)sender
{
    if (!queue || quitPending || !queue->busy() || queue->stopping())
        return;
    queue->pause(!queue->paused());
    [self updateControls];
    [self refreshActiveRow];
    [self pollQueue:nil];
}

- (void)stopQueue:(id)sender
{
    if (!queue || quitPending || !queue->busy() || queue->stopping())
        return;
    queue->stop();
    [self updateControls];
    [self refreshActiveRow];
    [self pollQueue:nil];
}

- (BOOL)windowShouldClose:(NSWindow *)sender
{
    [NSApp terminate:self];
    return NO;
}

- (void)finishTermination
{
    if (!queue)
        return;
    if (presetBrowser.working)
    {
        // Leave the main-loop poll running until the accepted XML operation
        // returns. Invalidating its completion now could lose a save at quit.
        [self setStatusMessage:@"Finishing the preset operation before quitting…"];
        return;
    }
    [self setStatusMessage:@"Closing Cine Encoder…"];
    [self shutdown];
    // The inspector can still own a request for a removed row. The queue
    // destructor requests its cancellation and joins it off the AppKit thread.
    cine::Queue *drainingQueue = queue.release();
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        delete drainingQueue;
        [self performSelectorOnMainThread:@selector(replyToTermination:) withObject:@YES
            waitUntilDone:NO modes:@[NSModalPanelRunLoopMode, NSDefaultRunLoopMode]];
    });
}

- (void)replyToTermination:(NSNumber *)confirmed
{
    [NSApp replyToApplicationShouldTerminate:confirmed.boolValue];
}

- (void)beginConfirmedTermination
{
    if (quitPending || !queue)
        return;
    quitPending = true;
    const bool needsStop = queue->busy();
    if (needsStop)
        queue->stop();
    [self updateControls];
    if (needsStop)
        [self pollQueue:nil];
    else
        [self finishTermination];
}

- (NSApplicationTerminateReply)terminationReply
{
    if (quitPending || confirmingQuit)
        return NSTerminateLater;
    if (window.attachedSheet)
        return NSTerminateCancel;
    if (!queue)
        return NSTerminateNow;
    if (!queue->busy())
    {
        // Persist valid edits before disabling the controls. As in GTK, an
        // invalid draft does not prevent closing or overwrite saved settings.
        [self commitDestinationIfEditing];
        [exportForm commitEdits];
        [self beginConfirmedTermination];
        return NSTerminateLater;
    }

    NSAlert *alert = [[NSAlert alloc] init];
    alert.messageText = @"Stop encoding and quit?";
    NSButton *keepEncoding = [alert addButtonWithTitle:@"Keep Encoding"];
    keepEncoding.keyEquivalent = @"\r";
    NSButton *stopAndQuit = [alert addButtonWithTitle:@"Stop and Quit"];
    stopAndQuit.hasDestructiveAction = YES;
    stopAndQuit.keyEquivalent = @"";
    confirmingQuit = true;
    // Leave polling active while the confirmation sheet is visible.
    [alert beginSheetModalForWindow:window completionHandler:^(NSModalResponse response) {
        self->confirmingQuit = false;
        if (response != NSAlertSecondButtonReturn)
        {
            [self replyToTermination:@NO];
            return;
        }
        // The last job may have finished while the sheet was open.
        [self beginConfirmedTermination];
    }];
    return NSTerminateLater;
}

- (void)shutdown
{
    if (workspaceStopped)
        return;
    workspaceStopped = true;
    [timer invalidate];
    timer = nil;
    [mediaImport invalidate];
    [mediaPreview invalidate];
    [presetBrowser invalidate];
    [sourceInspector updateEntry:nullptr settings:settings editable:NO];
    table.delegate = nil;
    table.dataSource = nil;
}
@end
