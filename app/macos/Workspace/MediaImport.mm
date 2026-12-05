// SPDX-License-Identifier: GPL-3.0-or-later
#import "MediaImport.h"
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <dispatch/dispatch.h>

#include "DisplayUTF8.h"
#include "localization.h"
#include "media_browser.h"

#include <memory>
#include <set>
#include <stdexcept>
#include <utility>

namespace
{
namespace fs = std::filesystem;
NSString *text(const std::string &value)
{
    return [NSString stringWithUTF8String:value.c_str()] ?: @"";
}

NSString *localized(const char *key)
{
    return text(cine::ui::tr(key));
}

NSURL *url(const fs::path &file, bool directory)
{
    return [NSURL fileURLWithFileSystemRepresentation:file.c_str() isDirectory:directory relativeToURL:nil];
}

fs::path path(NSURL *file)
{
    const char *value = file.fileSystemRepresentation;
    return value ? cine::mediaFolderPath(fs::path(value)) : fs::path{};
}

NSArray<NSString *> *explicitVideoExtensions()
{
    return @[@"mkv", @"mk3d", @"webm", @"ts", @"m2ts", @"mts", @"avi", @"divx",
        @"flv", @"f4v", @"mpeg", @"mpg", @"mpe", @"vob", @"ogv", @"ogm", @"wmv", @"3g2", @"m4v"];
}

NSArray<UTType *> *mediaTypes()
{
    static NSArray<UTType *> *types;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        NSMutableArray<UTType *> *result = [NSMutableArray arrayWithArray:@[UTTypeAudio, UTTypeAudiovisualContent]];
        // GTK's video/* filter also covers these containers. An explicit
        // filename type works even if macOS does not classify it as audiovisual.
        for (NSString *ext in [explicitVideoExtensions()
                arrayByAddingObjectsFromArray:@[@"srt", @"vtt", @"ass", @"ssa", @"mka"]])
            if (UTType *type = [UTType typeWithFilenameExtension:ext]; type && ![result containsObject:type])
                [result addObject:type];
        types = [result copy];
    });
    return types;
}

NSStackView *stack(NSArray<NSView *> *views, NSUserInterfaceLayoutOrientation orientation)
{
    NSStackView *result = [NSStackView stackViewWithViews:views];
    result.orientation = orientation;
    result.distribution = NSStackViewDistributionFill;
    result.alignment = orientation == NSUserInterfaceLayoutOrientationHorizontal ? NSLayoutAttributeCenterY
                                                                                   : NSLayoutAttributeLeading;
    result.spacing = 5;
    return result;
}

NSButton *iconButton(NSString *symbol, NSString *label, id owner, SEL action)
{
    NSImage *image = [NSImage imageWithSystemSymbolName:symbol accessibilityDescription:label];
    NSButton *button = image ? [NSButton buttonWithImage:image target:owner action:action]
                             : [NSButton buttonWithTitle:label target:owner action:action];
    button.toolTip = label;
    [button setAccessibilityLabel:label];
    return button;
}

struct FolderResult
{
    fs::path directory;
    cine::MediaBrowserListing listing;
    std::string error;
};
} // namespace

@interface MediaFileTypeFilter : NSPopUpButton
@property (nonatomic, weak) NSOpenPanel *panel;
@end

@implementation MediaFileTypeFilter

- (void)applySelection:(id)sender
{
    NSOpenPanel *panel = self.panel;
    panel.allowedContentTypes = self.indexOfSelectedItem == 1 ? @[] : mediaTypes();
    [panel validateVisibleColumns];
}

@end

void CineConfigureMediaOpenPanel(NSOpenPanel *panel, BOOL showAll)
{
    panel.canChooseFiles = YES;
    panel.canChooseDirectories = NO;
    panel.canCreateDirectories = NO;
    panel.allowsMultipleSelection = YES;
    MediaFileTypeFilter *filter = [[MediaFileTypeFilter alloc] initWithFrame:NSMakeRect(0, 0, 225, 24) pullsDown:NO];
    [filter addItemsWithTitles:@[localized("Media and subtitle files"), localized("All files")]];
    [filter selectItemAtIndex:showAll ? 1 : 0];
    [filter setAccessibilityLabel:localized("File type")];
    filter.panel = panel;
    filter.target = filter;
    filter.action = @selector(applySelection:);
    panel.accessoryView = filter;
    panel.accessoryViewDisclosed = YES;
    panel.allowedContentTypes = showAll ? @[] : mediaTypes();
}

@interface MediaBrowserTable : NSTableView
@property (nonatomic, copy) BOOL (^handleBrowserKey)(NSEvent *);
@property (nonatomic, copy) BOOL (^prepareBrowserMenu)(NSInteger row);
@end

@implementation MediaBrowserTable
- (NSMenu *)menuForEvent:(NSEvent *)event
{
    const NSInteger row = [self rowAtPoint:[self convertPoint:event.locationInWindow fromView:nil]];
    return row >= 0 && self.prepareBrowserMenu && self.prepareBrowserMenu(row) ? self.menu : nil;
}

- (BOOL)accessibilityPerformShowMenu
{
    const NSInteger row = self.selectedRow;
    if (row < 0 || !self.menu || !self.prepareBrowserMenu || !self.prepareBrowserMenu(row))
        return NO;
    [self scrollRowToVisible:row];
    const NSRect bounds = [self rectOfRow:row];
    [self.menu popUpMenuPositioningItem:nil atLocation:NSMakePoint(NSMinX(bounds) + 8, NSMaxY(bounds)) inView:self];
    return YES;
}

- (void)keyDown:(NSEvent *)event
{
    constexpr auto modifiers = NSEventModifierFlagCommand | NSEventModifierFlagOption |
        NSEventModifierFlagControl | NSEventModifierFlagShift;
    if ((event.modifierFlags & modifiers) == NSEventModifierFlagShift &&
        event.charactersIgnoringModifiers.length &&
        [event.charactersIgnoringModifiers characterAtIndex:0] == NSF10FunctionKey &&
        [self accessibilityPerformShowMenu])
        return;
    if (!self.handleBrowserKey || !self.handleBrowserKey(event))
        [super keyDown:event];
}
@end

@interface MediaBrowserEmptyHint : NSTextField
@end
@implementation MediaBrowserEmptyHint
- (NSView *)hitTest:(NSPoint)point { return nil; }
@end

@interface MediaImport () <NSTableViewDataSource, NSTableViewDelegate, NSTextFieldDelegate, NSMenuItemValidation>
- (instancetype)initWithImportHandler:(void (^)(NSArray<NSURL *> *, BOOL))handler
    moviesFolder:(NSURL *)movies homeFolder:(NSURL *)home;
- (void)loadFolder:(NSURL *)folder restoring:(NSArray<NSURL *> *)selection keepTypedPath:(BOOL)keep;
- (void)loadFolder:(NSURL *)folder restoring:(NSArray<NSURL *> *)selection keepTypedPath:(BOOL)keep
    selectFirstIfMissing:(BOOL)selectFirst;
- (NSArray<NSURL *> *)browserSelectionWithPreferredRow;
- (void)startPendingListing;
- (void)updateControls;
- (BOOL)handleFolderNavigationKey:(NSEvent *)event;
- (BOOL)prepareBrowserMenuForRow:(NSInteger)row;
- (void)applyPickedBrowserFolder:(NSURL *)folder;
@end

@implementation MediaImport
{
    void (^importHandler)(NSArray<NSURL *> *, BOOL);
    NSStackView *content;
    MediaBrowserTable *table;
    NSTextField *folderField;
    NSTextField *summary;
    NSTextField *emptyHint;
    NSButton *upButton;
    NSButton *chooseButton;
    NSButton *refreshButton;
    NSButton *finderButton;
    NSButton *addButton;
    NSButton *allFilesButton;
    NSStackView *allFilesRow;
    NSURL *currentFolder;
    NSMutableArray<NSURL *> *fallbackFolders;
    NSURL *pendingFolder;
    NSArray<NSURL *> *pendingSelection;
    NSString *pendingPathDraft;
    cine::MediaBrowserListing listing;
    NSUInteger generation;
    BOOL pendingKeepsPath;
    BOOL pendingSelectFirst;
    BOOL pendingRefresh;
    BOOL listingInFlight;
    BOOL importEnabled;
    BOOL invalidated;
}

- (instancetype)initWithImportHandler:(void (^)(NSArray<NSURL *> *, BOOL))handler
{
    NSURL *home = [NSURL fileURLWithPath:NSHomeDirectory() isDirectory:YES];
    NSURL *movies = [NSFileManager.defaultManager URLsForDirectory:NSMoviesDirectory inDomains:NSUserDomainMask].firstObject;
    return [self initWithImportHandler:handler moviesFolder:movies homeFolder:home];
}

- (instancetype)initWithImportHandler:(void (^)(NSArray<NSURL *> *, BOOL))handler
    moviesFolder:(NSURL *)movies homeFolder:(NSURL *)home
{
    self = [super init];
    if (!self)
        return nil;
    importHandler = [handler copy];
    importEnabled = YES;

    NSTextField *title = [NSTextField labelWithString:localized("Media Browser")];
    title.font = [NSFont systemFontOfSize:13 weight:NSFontWeightSemibold];
    title.lineBreakMode = NSLineBreakByTruncatingTail;
    [title setContentHuggingPriority:NSLayoutPriorityDefaultLow
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    [title setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    finderButton = iconButton(@"folder", localized("Open current folder in Finder"), self, @selector(openInFinder:));
    refreshButton = iconButton(@"arrow.clockwise", localized("Refresh folder (F5)"), self, @selector(refresh:));
    NSStackView *header = stack(@[title, finderButton, refreshButton], NSUserInterfaceLayoutOrientationHorizontal);

    upButton = iconButton(@"arrow.up", localized("Parent folder (Option–Up Arrow)"), self, @selector(parentFolder:));
    folderField = [[NSTextField alloc] init];
    folderField.placeholderString = localized("Folder path");
    folderField.delegate = self;
    folderField.target = self;
    folderField.action = @selector(openTypedFolder:);
    [folderField setAccessibilityLabel:localized("Media folder path")];
    [folderField setContentHuggingPriority:NSLayoutPriorityDefaultLow
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    [folderField setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    chooseButton = iconButton(@"ellipsis", localized("Browse for a folder"), self, @selector(chooseFolder:));
    NSStackView *navigation = stack(@[upButton, folderField, chooseButton], NSUserInterfaceLayoutOrientationHorizontal);

    table = [[MediaBrowserTable alloc] init];
    table.allowsMultipleSelection = YES;
    table.allowsEmptySelection = YES;
    table.headerView = nil;
    table.rowHeight = 22;
    table.usesAlternatingRowBackgroundColors = YES;
    table.target = self;
    table.doubleAction = @selector(activateRow:);
    table.dataSource = self;
    table.delegate = self;
    table.columnAutoresizingStyle = NSTableViewLastColumnOnlyAutoresizingStyle;
    [table setDraggingSourceOperationMask:NSDragOperationCopy forLocal:YES];
    [table setAccessibilityLabel:localized("Media files and folders")];
    [table setAccessibilityHelp:localized("Enter opens the selected folder or adds selected files to the queue. F5 refreshes. Option–Up opens the parent folder.")];
    NSTableColumn *name = [[NSTableColumn alloc] initWithIdentifier:@"Name"];
    name.resizingMask = NSTableColumnAutoresizingMask;
    [table addTableColumn:name];
    NSMenu *menu = [[NSMenu alloc] init];
    NSMenuItem *action = [menu addItemWithTitle:localized("Add to Queue") action:@selector(addSelected:) keyEquivalent:@""];
    action.target = self;
    table.menu = menu;
    __weak MediaImport *weakSelf = self;
    table.handleBrowserKey = ^BOOL(NSEvent *event) {
        return [weakSelf handleKey:event];
    };
    table.prepareBrowserMenu = ^BOOL(NSInteger row) {
        return [weakSelf prepareBrowserMenuForRow:row];
    };

    NSScrollView *scroll = [[NSScrollView alloc] init];
    scroll.documentView = table;
    scroll.hasVerticalScroller = YES;
    scroll.autohidesScrollers = YES;
    scroll.borderType = NSBezelBorder;
    [scroll.heightAnchor constraintGreaterThanOrEqualToConstant:85].active = YES;
    NSView *listingArea = [[NSView alloc] init];
    emptyHint = [MediaBrowserEmptyHint wrappingLabelWithString:@""];
    emptyHint.alignment = NSTextAlignmentCenter;
    emptyHint.textColor = NSColor.secondaryLabelColor;
    emptyHint.hidden = YES;
    scroll.translatesAutoresizingMaskIntoConstraints = NO;
    emptyHint.translatesAutoresizingMaskIntoConstraints = NO;
    [listingArea addSubview:scroll];
    [listingArea addSubview:emptyHint];
    [NSLayoutConstraint activateConstraints:@[
        [scroll.leadingAnchor constraintEqualToAnchor:listingArea.leadingAnchor],
        [scroll.trailingAnchor constraintEqualToAnchor:listingArea.trailingAnchor],
        [scroll.topAnchor constraintEqualToAnchor:listingArea.topAnchor],
        [scroll.bottomAnchor constraintEqualToAnchor:listingArea.bottomAnchor],
        [emptyHint.leadingAnchor constraintEqualToAnchor:listingArea.leadingAnchor constant:12],
        [emptyHint.trailingAnchor constraintEqualToAnchor:listingArea.trailingAnchor constant:-12],
        [emptyHint.centerYAnchor constraintEqualToAnchor:listingArea.centerYAnchor]
    ]];

    summary = [NSTextField labelWithString:localized("Choose a folder")];
    summary.lineBreakMode = NSLineBreakByTruncatingTail;
    [summary setContentHuggingPriority:NSLayoutPriorityDefaultLow
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    [summary setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    addButton = [NSButton buttonWithTitle:localized("Add to Queue") target:self action:@selector(addSelected:)];
    [addButton setContentHuggingPriority:NSLayoutPriorityDefaultHigh
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSStackView *footer = stack(@[summary, addButton], NSUserInterfaceLayoutOrientationHorizontal);
    allFilesButton = [NSButton buttonWithTitle:localized("All files…") target:self action:@selector(chooseAllFiles:)];
    allFilesButton.toolTip = localized("Choose from all files in this folder");
    [allFilesButton setAccessibilityHelp:allFilesButton.toolTip];
    NSView *allFilesSpacer = [[NSView alloc] init];
    allFilesRow = stack(@[allFilesSpacer, allFilesButton], NSUserInterfaceLayoutOrientationHorizontal);
    allFilesRow.edgeInsets = NSEdgeInsetsMake(0, 0, 0, 7);
    allFilesRow.hidden = YES;
    content = stack(@[header, navigation, allFilesRow, listingArea, footer], NSUserInterfaceLayoutOrientationVertical);
    [NSLayoutConstraint activateConstraints:@[
        [header.widthAnchor constraintEqualToAnchor:content.widthAnchor],
        [navigation.widthAnchor constraintEqualToAnchor:content.widthAnchor],
        [allFilesRow.widthAnchor constraintEqualToAnchor:content.widthAnchor],
        [listingArea.widthAnchor constraintEqualToAnchor:content.widthAnchor],
        [footer.widthAnchor constraintEqualToAnchor:content.widthAnchor]
    ]];

    NSString *saved = [NSUserDefaults.standardUserDefaults stringForKey:@"MediaBrowserFolder"];
    NSURL *initial = saved.length ? [NSURL fileURLWithPath:saved isDirectory:YES] : (movies ?: home);
    fallbackFolders = [[NSMutableArray alloc] init];
    // GTK falls back from an unavailable saved path to Videos, then Home.
    for (NSURL *candidate in (movies ? @[movies, home] : @[home]))
        if (![candidate isEqual:initial] && ![fallbackFolders containsObject:candidate])
            [fallbackFolders addObject:candidate];
    [self loadFolder:initial restoring:@[] keepTypedPath:NO];
    return self;
}

- (NSView *)view
{
    return content;
}

- (BOOL)isEnabled
{
    return importEnabled && !invalidated;
}

- (void)setEnabled:(BOOL)enabled
{
    if (importEnabled != enabled)
    {
        importEnabled = enabled;
        [self updateControls];
    }
}

- (void)focusBrowser
{
    if (!self.enabled)
        return;
    [content.window makeFirstResponder:listing.items.empty() ? folderField : (NSResponder *)table];
}

- (void)focusLocation
{
    if (folderField.enabled && [content.window makeFirstResponder:folderField])
        [(NSTextView *)folderField.currentEditor selectAll:nil];
}

- (void)invalidate
{
    invalidated = YES;
    ++generation;
    pendingFolder = nil;
    pendingSelection = nil;
    importHandler = nil;
    self.reportFolderError = nil;
    table.target = nil;
    table.dataSource = nil;
    table.delegate = nil;
    table.handleBrowserKey = nil;
    table.prepareBrowserMenu = nil;
    [self updateControls];
}

- (void)loadFolder:(NSURL *)folder restoring:(NSArray<NSURL *> *)selection keepTypedPath:(BOOL)keep
{
    [self loadFolder:folder restoring:selection keepTypedPath:keep selectFirstIfMissing:NO];
}

- (void)loadFolder:(NSURL *)folder restoring:(NSArray<NSURL *> *)selection keepTypedPath:(BOOL)keep
    selectFirstIfMissing:(BOOL)selectFirst
{
    [self loadFolder:folder restoring:selection keepTypedPath:keep selectFirstIfMissing:selectFirst refresh:NO];
}

- (void)loadFolder:(NSURL *)folder restoring:(NSArray<NSURL *> *)selection keepTypedPath:(BOOL)keep
    selectFirstIfMissing:(BOOL)selectFirst refresh:(BOOL)refresh
{
    if (invalidated)
        return;
    pendingFolder = folder;
    pendingSelection = selection;
    pendingPathDraft = [folderField.currentEditor.string copy];
    pendingKeepsPath = keep;
    pendingSelectFirst = selectFirst;
    pendingRefresh = refresh;
    ++generation;
    summary.stringValue = localized("Opening folder…");
    emptyHint.hidden = YES;
    summary.toolTip = folder.path;
    [summary setAccessibilityHelp:summary.toolTip];
    [folderField setAccessibilityHelp:nil];
    summary.textColor = NSColor.secondaryLabelColor;
    [self startPendingListing];
    [self updateControls];
}

- (void)startPendingListing
{
    if (listingInFlight || !pendingFolder || invalidated)
        return;
    listingInFlight = YES;
    const NSUInteger revision = generation;
    const BOOL keepPath = pendingKeepsPath;
    const BOOL selectFirst = pendingSelectFirst;
    const BOOL refresh = pendingRefresh;
    const auto folder = path(pendingFolder);
    NSArray<NSURL *> *selection = pendingSelection;
    NSString *pathDraft = pendingPathDraft;
    const auto previous = path(selection.firstObject);
    pendingFolder = nil;
    pendingSelection = nil;
    pendingPathDraft = nil;
    __weak MediaImport *weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        auto result = std::make_shared<FolderResult>();
        try
        {
            if (folder.empty())
                throw std::runtime_error("Choose an existing media folder");
            result->directory = cine::mediaFolderPath(fs::absolute(folder));
            if (!fs::is_directory(result->directory))
                throw std::runtime_error("Choose an existing media folder");
            result->listing = cine::listMediaFolder(result->directory, [](const fs::path &file) {
                const auto name = file.filename().native();
                return !name.empty() && name.front() != '.';
            }, previous);
        }
        catch (const std::exception &error)
        {
            result->error = error.what();
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            MediaImport *owner = weakSelf;
            if (owner)
                [owner finishListing:result generation:revision selection:selection pathDraft:pathDraft keepTypedPath:keepPath
                    selectFirstIfMissing:selectFirst refresh:refresh];
        });
    });
}

- (void)displayFolderPath:(NSString *)newPath replacingDraft:(NSString *)pathDraft
{
    NSText *editor = folderField.currentEditor;
    NSString *draft = [editor.string copy];
    const BOOL preserve = editor && ![draft isEqualToString:pathDraft ?: (currentFolder.path ?: @"")];
    const NSRange selection = preserve ? editor.selectedRange : NSMakeRange(newPath.length, 0);
    folderField.stringValue = newPath;
    if (editor)
    {
        editor.string = preserve ? draft : newPath;
        [editor setSelectedRange:selection];
    }
}

- (void)finishListing:(const std::shared_ptr<FolderResult> &)result generation:(NSUInteger)revision
    selection:(NSArray<NSURL *> *)selection pathDraft:(NSString *)pathDraft
    keepTypedPath:(BOOL)keepPath selectFirstIfMissing:(BOOL)selectFirst refresh:(BOOL)refresh
{
    listingInFlight = NO;
    if (invalidated)
        return;
    if (generation != revision)
    {
        [self startPendingListing];
        [self updateControls];
        return;
    }
    if (!result->error.empty())
    {
        while (!currentFolder && !keepPath && fallbackFolders.count)
        {
            NSURL *fallback = fallbackFolders.firstObject;
            [fallbackFolders removeObjectAtIndex:0];
            if (path(fallback) == result->directory)
                continue;
            [self loadFolder:fallback restoring:@[] keepTypedPath:NO];
            return;
        }
        if (!keepPath)
            [self displayFolderPath:currentFolder.path ?: @"" replacingDraft:pathDraft];
        [self showFolderError:CineDisplayUTF8(result->error) keepTypedPath:keepPath];
        [self updateControls];
        return;
    }

    const BOOL refreshingFolder = path(currentFolder) == result->directory;
    // The old listing stays interactive during a refresh. Preserve the
    // user's latest selection, not the one captured before the async read.
    if (refresh && refreshingFolder)
        selection = [self browserSelectionWithPreferredRow];
    listing = std::move(result->listing);
    NSURL *openedFolder = url(result->directory, true);
    [self displayFolderPath:openedFolder.path ?: @"" replacingDraft:pathDraft];
    currentFolder = openedFolder;
    fallbackFolders = nil;
    [folderField setAccessibilityHelp:nil];
    [NSUserDefaults.standardUserDefaults setObject:currentFolder.path ?: @"" forKey:@"MediaBrowserFolder"];
    const auto count = cine::mediaFolderSummary(listing.items, listing.total);
    summary.stringValue = text(count);
    summary.toolTip = text(cine::mediaFolderSummaryHelp(count, listing.items.empty(),
        listing.total > listing.items.size()));
    [summary setAccessibilityHelp:summary.toolTip];
    summary.textColor = NSColor.secondaryLabelColor;
    emptyHint.stringValue = result->directory == result->directory.root_path()
        ? localized("No visible items. Choose another folder.")
        : localized("No visible items. Go up or choose another folder.");
    emptyHint.hidden = !listing.items.empty();
    [table reloadData];
    NSMutableIndexSet *restored = [NSMutableIndexSet indexSet];
    // Use the listing's native paths directly. A refresh should not allocate
    // a Foundation URL for every row just to restore a few selections.
    // Older Apple libc++ versions do not supply std::hash<fs::path>.
    std::set<fs::path> selected;
    for (NSURL *selectedURL in selection)
        if (auto selectedPath = path(selectedURL); !selectedPath.empty())
            selected.insert(std::move(selectedPath));
    const auto preferred = path(selection.firstObject);
    NSInteger preferredRow = -1;
    for (std::size_t index = 0; index < listing.items.size() && !selected.empty(); ++index)
    {
        const auto &item = listing.items[index];
        if (selected.erase(item.path))
        {
            [restored addIndex:index];
            if (item.path == preferred)
                preferredRow = static_cast<NSInteger>(index);
        }
    }
    const BOOL keepBrowserFocus = (selectFirst || refreshingFolder) &&
        self.enabled && table.window.firstResponder == table;
    // Explicit folder navigation can select a row. Refresh only restores
    // surviving selections, as GTK's cursor restoration does after clearing
    // the temporary selection. A vanished file must not select another file.
    if (selectFirst && !restored.count && !listing.items.empty())
        [restored addIndex:0];
    [table selectRowIndexes:restored byExtendingSelection:NO];
    if (restored.count)
        [table scrollRowToVisible:preferredRow >= 0 ? preferredRow : static_cast<NSInteger>(restored.firstIndex)];
    else
    {
        // A new folder starts at the top unless navigation restored a row,
        // for example the child folder just left via Parent.
        if ((!refreshingFolder || keepBrowserFocus) && !listing.items.empty())
            [table scrollRowToVisible:0];
        if (keepBrowserFocus && listing.items.empty())
            [self focusLocation];
    }
    [self updateControls];
}

- (NSArray<NSURL *> *)selectedItemsOnlyFiles:(BOOL)onlyFiles
{
    NSMutableArray<NSURL *> *items = [NSMutableArray array];
    NSIndexSet *selection = table.selectedRowIndexes;
    for (NSUInteger index = selection.firstIndex;
         index != NSNotFound && index < listing.items.size();
         index = [selection indexGreaterThanIndex:index])
    {
        const auto &item = listing.items[index];
        if (!onlyFiles || !item.directory)
            if (NSURL *itemURL = url(item.path, item.directory))
                [items addObject:itemURL];
    }
    return items;
}

- (void)updateFolderPathTooltip
{
    NSString *shown = folderField.currentEditor.string ?: folderField.stringValue;
    NSString *keys = localized("Return opens the folder. Escape restores the current path. Option–Up opens the parent folder. F5 refreshes.");
    folderField.toolTip = shown.length ? [NSString stringWithFormat:@"%@\n%@", shown, keys] : keys;
}

- (void)controlTextDidChange:(NSNotification *)notification
{
    if (notification.object == folderField)
        [self updateFolderPathTooltip];
}

- (void)updateControls
{
    [self updateFolderPathTooltip];
    const BOOL available = self.enabled;
    table.enabled = available;
    const auto count = listingInFlight ? 0 : [self selectedItemsOnlyFiles:YES].count;
    addButton.title = text(cine::browserAddLabel(count));
    addButton.toolTip = available && listingInFlight ? localized("Wait for the folder to finish opening.") :
        @(cine::browserAddHelp(count, table.selectedRowIndexes.count, !available));
    [addButton setAccessibilityLabel:count < 2 ? addButton.title : text(cine::browserDropCaption(count))];
    [addButton setAccessibilityHelp:addButton.toolTip];
    addButton.enabled = available && !listingInFlight && count != 0;
    allFilesRow.hidden = !currentFolder || listingInFlight || listing.total <= listing.items.size();
    allFilesButton.enabled = available && !allFilesRow.hidden;
    chooseButton.enabled = available;
    folderField.enabled = available;
    const auto folder = path(currentFolder);
    upButton.enabled = available && !folder.empty() && folder != folder.root_path();
    finderButton.enabled = available && !folder.empty();
    refreshButton.enabled = finderButton.enabled;
}

- (void)openTypedFolder:(id)sender
{
    if (!self.enabled || content.window.attachedSheet)
        return;
    NSString *address = folderField.stringValue;
    // An explicit address supersedes the launch-time recovery chain,
    // including a startup scan that has not finished yet.
    fallbackFolders = nil;
    const unichar zero = 0;
    NSString *nul = [NSString stringWithCharacters:&zero length:1];
    if (!address.length || [address rangeOfString:nul options:NSLiteralSearch].location != NSNotFound)
    {
        // An invalid submission supersedes earlier requests. A pasted NUL
        // must not truncate the address when converted to a filesystem path.
        ++generation;
        pendingFolder = nil;
        pendingSelection = nil;
        pendingPathDraft = nil;
        [self showFolderError:@"Choose an existing media folder" keepTypedPath:YES];
        [self updateControls];
        return;
    }
    [self loadFolder:[NSURL fileURLWithPath:address.stringByExpandingTildeInPath isDirectory:YES]
        restoring:@[] keepTypedPath:YES];
}

- (void)showFolderError:(NSString *)detail keepTypedPath:(BOOL)keep
{
    detail = text(cine::ui::tr(detail.UTF8String ?: ""));
    emptyHint.hidden = YES;
    summary.stringValue = text(cine::ui::tr("Could not open folder"));
    summary.textColor = NSColor.systemRedColor;
    summary.toolTip = keep && currentFolder
        ? [detail stringByAppendingString:text(cine::ui::tr(" Correct the path or press Esc to return to the current folder."))]
        : detail;
    [summary setAccessibilityHelp:summary.toolTip];
    [folderField setAccessibilityHelp:[NSString stringWithFormat:@"%@. %@", summary.stringValue, summary.toolTip]];
    if (self.reportFolderError)
        self.reportFolderError(detail, NO);
}

- (BOOL)control:(NSControl *)control textView:(NSTextView *)view doCommandBySelector:(SEL)command
{
    if (control != folderField || !self.enabled || content.window.attachedSheet)
        return NO;
    NSEvent *event = NSApp.currentEvent;
    if (event.type == NSEventTypeKeyDown && [self handleFolderNavigationKey:event])
    {
        [view setSelectedRange:NSMakeRange(view.string.length, 0)];
        return YES;
    }
    if (command == @selector(cancelOperation:))
    {
        NSString *current = currentFolder.path ?: @"";
        const BOOL restoreListing = current.length &&
            (listingInFlight || [summary.textColor isEqual:NSColor.systemRedColor]);
        if ([view.string isEqualToString:current] && !restoreListing)
            return NO;
        view.string = current;
        folderField.stringValue = current;
        [view setSelectedRange:NSMakeRange(current.length, 0)];
        [self updateFolderPathTooltip];
        if (restoreListing)
            [self refresh:nil];
        return YES;
    }
    return NO;
}

- (BOOL)handleFolderNavigationKey:(NSEvent *)event
{
    if (!self.enabled || !event.charactersIgnoringModifiers.length)
        return NO;
    const NSUInteger modifiers = event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagOption |
        NSEventModifierFlagControl | NSEventModifierFlagShift);
    const unichar key = [event.charactersIgnoringModifiers characterAtIndex:0];
    if (!modifiers && key == NSF5FunctionKey)
        [self refresh:nil];
    else if (modifiers == NSEventModifierFlagOption && key == NSUpArrowFunctionKey)
        [self parentFolder:nil];
    else
        return NO;
    return YES;
}

- (NSArray<NSURL *> *)browserSelectionWithPreferredRow
{
    NSMutableArray<NSURL *> *selection = [[self selectedItemsOnlyFiles:NO] mutableCopy];
    const NSInteger row = table.selectedRow;
    if (row >= 0 && static_cast<std::size_t>(row) < listing.items.size())
    {
        const auto &item = listing.items[static_cast<std::size_t>(row)];
        if (NSURL *preferred = url(item.path, item.directory))
        {
            [selection removeObject:preferred];
            [selection insertObject:preferred atIndex:0];
        }
    }
    return selection;
}

- (void)refresh:(id)sender
{
    if (self.enabled && currentFolder)
        [self loadFolder:currentFolder restoring:[self browserSelectionWithPreferredRow]
            keepTypedPath:NO selectFirstIfMissing:NO refresh:YES];
}

- (void)parentFolder:(id)sender
{
    if (!upButton.enabled)
        return;
    [self loadFolder:[currentFolder URLByDeletingLastPathComponent] restoring:@[currentFolder]
        keepTypedPath:NO selectFirstIfMissing:YES];
}

- (void)chooseFolder:(id)sender
{
    NSWindow *window = content.window;
    if (!self.enabled || !window || window.attachedSheet)
        return;
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.title = localized("Media Browser Folder");
    panel.prompt = localized("Open");
    panel.canChooseDirectories = YES;
    panel.canChooseFiles = NO;
    panel.canCreateDirectories = YES;
    panel.directoryURL = currentFolder;
    __weak MediaImport *weakSelf = self;
    [panel beginSheetModalForWindow:window completionHandler:^(NSModalResponse response) {
        if (response == NSModalResponseOK)
            [weakSelf applyPickedBrowserFolder:panel.URL];
    }];
}

- (void)applyPickedBrowserFolder:(NSURL *)folder
{
    if (!self.enabled || !folder.isFileURL)
        return;
    fallbackFolders = nil;
    // Keep the last valid address until the confirmed folder loads.
    NSString *committed = currentFolder.path ?: @"";
    folderField.currentEditor.string = committed;
    folderField.stringValue = committed;
    [self loadFolder:folder restoring:@[] keepTypedPath:NO];
}

- (void)openInFinder:(id)sender
{
    if (finderButton.enabled && !content.window.attachedSheet && ![NSWorkspace.sharedWorkspace openURL:currentFolder] &&
        self.reportFolderError)
        self.reportFolderError([NSString stringWithFormat:@"Could not open folder in Finder. · %@",
            currentFolder.path ?: @""], YES);
}

- (void)addSelected:(id)sender
{
    if (!self.enabled || listingInFlight || content.window.attachedSheet)
        return;
    NSArray<NSURL *> *files = [self selectedItemsOnlyFiles:YES];
    if (files.count && importHandler)
        importHandler(files, YES);
}

- (BOOL)handleKey:(NSEvent *)event
{
    if (!self.enabled || content.window.attachedSheet || !event.charactersIgnoringModifiers.length)
        return NO;
    if ([self handleFolderNavigationKey:event])
        return YES;
    const NSUInteger modifiers = event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagOption |
        NSEventModifierFlagControl | NSEventModifierFlagShift);
    const unichar key = [event.charactersIgnoringModifiers characterAtIndex:0];
    if (!modifiers && (key == '\r' || key == NSEnterCharacter))
    {
        // GTK treats Enter on a multi-selection as Add when it contains files.
        // A double-click instead activates the particular row under the pointer.
        if (table.selectedRowIndexes.count > 1 && addButton.enabled)
            [self addSelected:nil];
        else
            [self activateSelection:table.selectedRow];
    }
    else
        return NO;
    return YES;
}

- (void)activateRow:(id)sender
{
    [self activateSelection:table.clickedRow];
}

- (void)activateSelection:(NSInteger)index
{
    if (!self.enabled || listingInFlight || content.window.attachedSheet ||
        index < 0 || static_cast<std::size_t>(index) >= listing.items.size())
        return;
    const auto &item = listing.items[static_cast<std::size_t>(index)];
    if (item.directory)
    {
        if (NSURL *folder = url(item.path, true))
            [self loadFolder:folder restoring:@[] keepTypedPath:NO selectFirstIfMissing:YES];
    }
    else
        [self addSelected:nil];
}

- (void)chooseFilesForWindow:(NSWindow *)window focusFirstJob:(BOOL)focusFirstJob
{
    [self chooseFilesForWindow:window showAll:NO focusFirstJob:focusFirstJob];
}

- (void)chooseAllFiles:(id)sender
{
    if (allFilesButton.enabled)
        [self chooseFilesForWindow:content.window showAll:YES focusFirstJob:NO];
}

- (void)chooseFilesForWindow:(NSWindow *)window showAll:(BOOL)showAll focusFirstJob:(BOOL)focusFirstJob
{
    if (!self.enabled || !window || window.attachedSheet)
        return;
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.title = localized("Add media files");
    panel.prompt = localized("Add");
    panel.directoryURL = currentFolder;
    CineConfigureMediaOpenPanel(panel, showAll);
    __weak MediaImport *weakSelf = self;
    [panel beginSheetModalForWindow:window completionHandler:^(NSModalResponse response) {
        MediaImport *owner = weakSelf;
        if (!owner)
            return;
        if (response == NSModalResponseOK && owner.isEnabled && owner->importHandler)
            owner->importHandler(panel.URLs, focusFirstJob);
    }];
}

- (NSInteger)numberOfRowsInTableView:(NSTableView *)view
{
    return static_cast<NSInteger>(listing.items.size());
}

- (NSView *)tableView:(NSTableView *)view viewForTableColumn:(NSTableColumn *)column row:(NSInteger)index
{
    if (index < 0 || static_cast<std::size_t>(index) >= listing.items.size())
        return nil;
    const auto &item = listing.items[static_cast<std::size_t>(index)];
    NSTableCellView *cell = [view makeViewWithIdentifier:@"BrowserItem" owner:self];
    if (!cell)
    {
        cell = [[NSTableCellView alloc] init];
        cell.identifier = @"BrowserItem";
        NSImageView *image = [[NSImageView alloc] init];
        [image setAccessibilityElement:NO];
        NSTextField *name = [NSTextField labelWithString:@""];
        name.lineBreakMode = NSLineBreakByTruncatingMiddle;
        [name setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
            forOrientation:NSLayoutConstraintOrientationHorizontal];
        NSStackView *row = stack(@[image, name], NSUserInterfaceLayoutOrientationHorizontal);
        row.translatesAutoresizingMaskIntoConstraints = NO;
        [cell addSubview:row];
        cell.imageView = image;
        cell.textField = name;
        [NSLayoutConstraint activateConstraints:@[
            [row.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor constant:3],
            [row.trailingAnchor constraintEqualToAnchor:cell.trailingAnchor constant:-3],
            [row.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor],
            [cell.imageView.widthAnchor constraintEqualToConstant:15],
            [cell.imageView.heightAnchor constraintEqualToConstant:15]
        ]];
    }
    NSString *symbol = @"doc";
    if (item.directory)
        symbol = @"folder";
    else if (NSString *ext = CineDisplayUTF8(item.path.extension().native()).lowercaseString; ext.length > 1)
    {
        ext = [ext substringFromIndex:1];
        UTType *type = [UTType typeWithFilenameExtension:ext];
        if ([explicitVideoExtensions() containsObject:ext])
            symbol = @"film";
        else if ([ext isEqualToString:@"mka"] || [type conformsToType:UTTypeAudio])
            symbol = @"waveform";
        else if ([type conformsToType:UTTypeAudiovisualContent])
            symbol = @"film";
    }
    cell.imageView.image = [NSImage imageWithSystemSymbolName:symbol accessibilityDescription:nil];
    // Render the listing's native path directly. URL conversion belongs
    // to actions and must not make the name or tooltip disappear.
    cell.textField.stringValue = CineDisplayUTF8(item.path.filename().native());
    cell.toolTip = CineDisplayUTF8(item.path.native());
    [cell.textField setAccessibilityHelp:cell.toolTip];
    return cell;
}

- (void)tableViewSelectionDidChange:(NSNotification *)notification
{
    [self updateControls];
}

- (BOOL)isBrowserDragSource:(id)source
{
    return table != nil && source == table;
}

- (id<NSPasteboardWriting>)tableView:(NSTableView *)view pasteboardWriterForRow:(NSInteger)index
{
    if (!self.enabled || listingInFlight || index < 0 || static_cast<std::size_t>(index) >= listing.items.size())
        return nil;
    const auto &item = listing.items[static_cast<std::size_t>(index)];
    return item.directory ? nil : url(item.path, false);
}

- (BOOL)prepareBrowserMenuForRow:(NSInteger)row
{
    if (!self.enabled || listingInFlight || content.window.attachedSheet || row < 0 || row >= table.numberOfRows)
        return NO;
    if (![table.selectedRowIndexes containsIndex:static_cast<NSUInteger>(row)])
        [table selectRowIndexes:[NSIndexSet indexSetWithIndex:static_cast<NSUInteger>(row)] byExtendingSelection:NO];
    return addButton.enabled;
}

- (BOOL)validateMenuItem:(NSMenuItem *)item
{
    if (item.action != @selector(addSelected:) || !self.enabled || listingInFlight || content.window.attachedSheet)
        return NO;
    item.title = addButton.title;
    return addButton.enabled;
}
@end
