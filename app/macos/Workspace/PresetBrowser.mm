// SPDX-License-Identifier: GPL-3.0-or-later
#import "PresetBrowser.h"
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <dispatch/dispatch.h>

#include "DisplayUTF8.h"
#include "localization.h"
#include "preset_browser.h"

#include <algorithm>
#include <functional>
#include <memory>
#include <stdexcept>
#include <utility>

namespace
{
namespace fs = std::filesystem;
using StorageOperation = std::function<std::string(cine::SavedPresets &, const std::string &)>;
using StorageCompletion = void (^)(const std::string &);
enum class LibraryUpdate { RefreshBrowser, KeepBrowser };

constexpr auto userPrefix = "user:";
constexpr auto systemPrefix = "system:";

NSString *text(const std::string &value)
{
    return [NSString stringWithUTF8String:value.c_str()] ?: @"";
}

NSString *localized(const char *key)
{
    return text(cine::ui::tr(key));
}

std::string bytes(NSString *value)
{
    const char *result = value.UTF8String;
    return result ? result : "";
}

std::string path(NSURL *url)
{
    const char *result = url.fileSystemRepresentation;
    return result ? result : "";
}

NSString *foldSearchTerm(const std::string &term)
{
    return [text(term) stringByFoldingWithOptions:NSCaseInsensitiveSearch locale:nil];
}

bool matches(const std::string &document, NSArray<NSString *> *foldedTerms)
{
    if (!foldedTerms.count)
        return true;
    NSString *haystack = foldSearchTerm(document);
    for (NSString *term in foldedTerms)
        if ([haystack rangeOfString:term options:NSLiteralSearch].location == NSNotFound)
            return false;
    return true;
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

struct StorageResult
{
    cine::SavedPresets presets;
    std::string value;
    std::string error;
};
} // namespace

@interface PresetItem : NSObject
@property (nonatomic, copy) NSString *title;
@property (nonatomic, copy) NSString *identifier;
@property (nonatomic, copy) NSString *details;
@property (nonatomic, copy) NSString *unavailable;
@property (nonatomic, strong) NSMutableArray<PresetItem *> *children;
@property (nonatomic) int codec;
@end

@implementation PresetItem
@end

@interface PresetOutline : NSOutlineView
@property(nonatomic, copy) BOOL (^clearSearch)(void);
@property(nonatomic, copy) BOOL (^activateSelection)(void);
@end

@implementation PresetOutline
- (void)keyDown:(NSEvent *)event
{
    const auto modifiers = NSEventModifierFlagCommand | NSEventModifierFlagOption |
        NSEventModifierFlagControl | NSEventModifierFlagShift;
    if (!(event.modifierFlags & modifiers) && event.charactersIgnoringModifiers.length)
    {
        const auto key = [event.charactersIgnoringModifiers characterAtIndex:0];
        if (key == 0x1b && self.clearSearch && self.clearSearch())
            return;
        if ((key == '\r' || key == NSEnterCharacter) && self.activateSelection && self.activateSelection())
            return;
    }
    [super keyDown:event];
}
@end

namespace
{
PresetItem *group(NSString *title)
{
    PresetItem *item = [[PresetItem alloc] init];
    item.title = title;
    item.children = [NSMutableArray array];
    item.codec = -1;
    return item;
}
} // namespace

@interface PresetBrowser () <NSOutlineViewDataSource, NSOutlineViewDelegate, NSSearchFieldDelegate, NSMenuItemValidation>
- (void)loadLibrary:(StorageOperation)operation update:(LibraryUpdate)update completion:(StorageCompletion)completion;
- (void)finishLibrary:(const std::shared_ptr<StorageResult> &)result
    update:(LibraryUpdate)update completion:(StorageCompletion)completion;
- (void)rebuildResults;
- (void)updateActions;
- (void)resetSearchQuery;
- (NSString *)currentSearchText;
- (BOOL)clearSearchAndFocus;
- (BOOL)activateSelectedRow;
@end

@implementation PresetBrowser
{
    PresetReadSettings readSettings;
    PresetApplySettings applySettings;
    PresetReport report;
    NSStackView *content;
    NSSearchField *search;
    PresetOutline *outline;
    NSTextField *caption;
    NSTextField *notice;
    NSScrollView *resultsScroll;
    NSStackView *emptyResults;
    NSButton *clearSearchButton;
    NSButton *saveButton;
    __weak NSTextField *presetNameField;
    __weak NSButton *confirmSaveButton;
    NSButton *deleteButton;
    NSPopUpButton *transfer;
    NSArray<PresetItem *> *roots;
    NSArray<PresetItem *> *matchesList;
    NSMutableDictionary<NSString *, NSNumber *> *expansion;
    cine::SavedPresets saved;
    cine::Job::Options appliedValues;
    std::string applied;
    std::string libraryFile;
    BOOL loading;
    BOOL displayingFilteredResults;
    BOOL restoring;
    BOOL applying;
    BOOL invalidated;
    BOOL browserEnabled;
}

- (instancetype)initWithReadSettings:(PresetReadSettings)read
    applySettings:(PresetApplySettings)apply report:(PresetReport)reporter libraryURL:(NSURL *)libraryURL
{
    self = [super init];
    if (!self)
        return nil;
    readSettings = [read copy];
    applySettings = [apply copy];
    report = [reporter copy];
    browserEnabled = YES;
    expansion = [NSMutableDictionary dictionary];
    if (!libraryURL)
    {
        NSURL *support = [NSFileManager.defaultManager URLsForDirectory:NSApplicationSupportDirectory
            inDomains:NSUserDomainMask].firstObject;
        NSURL *folder = [support URLByAppendingPathComponent:@"Cine Encoder" isDirectory:YES];
        libraryURL = [folder URLByAppendingPathComponent:@"Presets.xml" isDirectory:NO];
    }
    libraryFile = path(libraryURL);

    NSTextField *heading = [NSTextField labelWithString:localized("Preset Browser")];
    heading.font = [NSFont systemFontOfSize:13 weight:NSFontWeightSemibold];
    [heading setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    transfer = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:YES];
    [transfer setContentHuggingPriority:NSLayoutPriorityDefaultHigh
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    [transfer addItemWithTitle:@"…"];
    transfer.toolTip = localized("Import or export a user preset");
    [transfer setAccessibilityLabel:localized("Preset file actions")];
    [transfer.menu addItemWithTitle:localized("Import Preset…") action:@selector(importPreset:) keyEquivalent:@""].target = self;
    [transfer.menu addItemWithTitle:localized("Export Selected Preset…") action:@selector(exportPreset:) keyEquivalent:@""].target = self;

    search = [[NSSearchField alloc] init];
    search.placeholderString = localized("Search presets");
    search.sendsWholeSearchString = YES;
    search.delegate = self;
    search.target = self;
    search.action = @selector(activateSearch:);
    [search setAccessibilityLabel:localized("Search presets")];
    [search setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    [search setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    saveButton = [NSButton buttonWithTitle:localized("Save") target:self action:@selector(savePreset:)];
    deleteButton = [NSButton buttonWithTitle:localized("Delete") target:self action:@selector(deletePreset:)];
    saveButton.toolTip = localized("Save encoding preset (⌘S)");
    deleteButton.toolTip = localized("Delete the selected user preset");
    NSStackView *header = stack(@[heading, transfer], NSUserInterfaceLayoutOrientationHorizontal);
    NSStackView *actions = stack(@[search, saveButton, deleteButton], NSUserInterfaceLayoutOrientationHorizontal);

    outline = [[PresetOutline alloc] init];
    __weak PresetBrowser *weakBrowser = self;
    outline.clearSearch = ^BOOL {
        return [weakBrowser clearSearchAndFocus];
    };
    outline.activateSelection = ^BOOL {
        return [weakBrowser activateSelectedRow];
    };
    outline.rowHeight = 21;
    outline.headerView = nil;
    outline.usesAlternatingRowBackgroundColors = YES;
    outline.allowsEmptySelection = YES;
    outline.dataSource = self;
    outline.delegate = self;
    outline.target = self;
    outline.doubleAction = @selector(activateRow:);
    outline.columnAutoresizingStyle = NSTableViewLastColumnOnlyAutoresizingStyle;
    [outline setAccessibilityLabel:localized("System and user presets")];
    NSTableColumn *name = [[NSTableColumn alloc] initWithIdentifier:@"Preset"];
    name.resizingMask = NSTableColumnAutoresizingMask;
    [outline addTableColumn:name];
    outline.outlineTableColumn = name;
    NSMenu *menu = [[NSMenu alloc] init];
    [menu addItemWithTitle:localized("Apply Preset") action:@selector(applySelectedPreset:) keyEquivalent:@""].target = self;
    [menu addItemWithTitle:localized("Export Selected Preset…") action:@selector(exportPreset:) keyEquivalent:@""].target = self;
    [menu addItemWithTitle:localized("Delete Preset…") action:@selector(deletePreset:) keyEquivalent:@""].target = self;
    outline.menu = menu;

    NSScrollView *scroll = [[NSScrollView alloc] init];
    scroll.documentView = outline;
    scroll.hasVerticalScroller = YES;
    scroll.autohidesScrollers = YES;
    scroll.borderType = NSBezelBorder;
    resultsScroll = scroll;
    NSView *results = [[NSView alloc] init];
    NSTextField *noMatches = [NSTextField wrappingLabelWithString:localized("No presets match your search.")];
    noMatches.alignment = NSTextAlignmentCenter;
    noMatches.textColor = NSColor.secondaryLabelColor;
    clearSearchButton = [NSButton buttonWithTitle:localized("Clear Search") target:self action:@selector(clearEmptySearch:)];
    emptyResults = stack(@[noMatches, clearSearchButton], NSUserInterfaceLayoutOrientationVertical);
    emptyResults.alignment = NSLayoutAttributeCenterX;
    scroll.translatesAutoresizingMaskIntoConstraints = NO;
    emptyResults.translatesAutoresizingMaskIntoConstraints = NO;
    [results addSubview:scroll];
    [results addSubview:emptyResults];
    caption = [NSTextField labelWithString:@""];
    notice = [NSTextField labelWithString:@""];
    for (NSTextField *label in @[caption, notice])
    {
        label.textColor = NSColor.secondaryLabelColor;
        label.lineBreakMode = NSLineBreakByTruncatingTail;
        [label setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
            forOrientation:NSLayoutConstraintOrientationHorizontal];
        label.hidden = YES;
    }
    content = stack(@[header, actions, results, caption, notice], NSUserInterfaceLayoutOrientationVertical);
    [NSLayoutConstraint activateConstraints:@[
        [header.widthAnchor constraintEqualToAnchor:content.widthAnchor],
        [actions.widthAnchor constraintEqualToAnchor:content.widthAnchor],
        [results.widthAnchor constraintEqualToAnchor:content.widthAnchor],
        [results.heightAnchor constraintGreaterThanOrEqualToConstant:80],
        [scroll.leadingAnchor constraintEqualToAnchor:results.leadingAnchor],
        [scroll.trailingAnchor constraintEqualToAnchor:results.trailingAnchor],
        [scroll.topAnchor constraintEqualToAnchor:results.topAnchor],
        [scroll.bottomAnchor constraintEqualToAnchor:results.bottomAnchor],
        [emptyResults.centerXAnchor constraintEqualToAnchor:results.centerXAnchor],
        [emptyResults.centerYAnchor constraintEqualToAnchor:results.centerYAnchor],
        [emptyResults.widthAnchor constraintLessThanOrEqualToAnchor:results.widthAnchor constant:-12],
        [caption.widthAnchor constraintEqualToAnchor:content.widthAnchor],
        [notice.widthAnchor constraintEqualToAnchor:content.widthAnchor]
    ]];

    [self rebuildResults];
    __weak PresetBrowser *owner = self;
    [self loadLibrary:StorageOperation{} update:LibraryUpdate::RefreshBrowser completion:^(const std::string &) {
        [owner restoreAppliedPreset];
    }];
    return self;
}

- (NSView *)view { return content; }
- (BOOL)isEnabled { return browserEnabled && !invalidated; }
- (BOOL)isWorking { return loading && !invalidated; }

- (void)setEnabled:(BOOL)enabled
{
    if (browserEnabled != enabled)
    {
        browserEnabled = enabled;
        [self updateActions];
    }
}

- (void)invalidate
{
    invalidated = YES;
    outline.delegate = nil;
    outline.dataSource = nil;
    outline.target = nil;
    outline.clearSearch = nil;
    outline.activateSelection = nil;
    search.delegate = nil;
    readSettings = nil;
    applySettings = nil;
    self.prepareSystemPreset = nil;
    self.didImportPreset = nil;
    report = nil;
    [self updateActions];
}

- (void)setNotice:(NSString *)message error:(BOOL)error
{
    notice.stringValue = message ?: @"";
    notice.toolTip = message;
    notice.textColor = error ? NSColor.systemRedColor : NSColor.secondaryLabelColor;
    notice.hidden = !message.length;
    if (message.length && report)
        report(message, error);
}

- (void)updateCaption
{
    const auto separator = applied.find(':');
    const auto name = separator == std::string::npos ? std::string{} : applied.substr(separator + 1);
    caption.stringValue = name.empty() ? @"" : text("Applied: " + name);
    caption.toolTip = caption.stringValue;
    caption.hidden = !caption.stringValue.length;
    if (self.appliedNameDidChange)
        self.appliedNameDidChange(text(name));
}

- (void)markApplied:(const std::string &)key values:(const cine::Job::Options &)values
{
    applied = key;
    appliedValues = values;
    NSUserDefaults *defaults = NSUserDefaults.standardUserDefaults;
    if (applied.empty())
        [defaults removeObjectForKey:@"AppliedExportPresetState"];
    else
    {
        NSMutableDictionary<NSString *, NSString *> *fields = [NSMutableDictionary dictionary];
        for (const auto &[field, value] : values)
            fields[text(field)] = text(value);
        [defaults setObject:@{@"id": text(applied), @"settings": fields} forKey:@"AppliedExportPresetState"];
    }
    [self updateCaption];
}

- (void)restoreAppliedPreset
{
    if (!readSettings || !applied.empty())
        return;
    NSDictionary *stored = [NSUserDefaults.standardUserDefaults dictionaryForKey:@"AppliedExportPresetState"];
    const auto currentSettings = readSettings();
    const auto current = currentSettings.values();
    if (!stored)
    {
        // GTK marks the default system preset only for untouched settings.
        if (current == cine::EncodingSettings{}.values() &&
            cine::codecUnavailableReason(currentSettings.codec).empty())
            [self markApplied:systemPrefix + cine::codecs().at(currentSettings.codec).name values:current];
        return;
    }
    NSString *identifier = stored[@"id"];
    NSDictionary *fields = stored[@"settings"];
    if (![identifier isKindOfClass:NSString.class] || ![fields isKindOfClass:NSDictionary.class])
        return;
    const auto key = bytes(identifier);
    bool exists = false;
    if (key.rfind(userPrefix, 0) == 0)
        exists = saved.count(key.substr(5)) != 0;
    else if (key.rfind(systemPrefix, 0) == 0)
    {
        const auto name = key.substr(7);
        const auto &catalog = cine::codecs();
        const auto found = std::find_if(catalog.begin(), catalog.end(),
            [&](const auto &item) { return item.name == name; });
        exists = found != catalog.end() &&
            cine::codecUnavailableReason(static_cast<int>(found - catalog.begin())).empty();
    }
    cine::Job::Options previous;
    for (id field in fields)
        if ([field isKindOfClass:NSString.class] && [fields[field] isKindOfClass:NSString.class])
            previous.emplace(bytes(field), bytes(fields[field]));
    if (exists && previous.count("outputDirectory") && current.size() == previous.size() &&
        !cine::presetSettingsChanged(previous, current, key))
        [self markApplied:key values:current];
    else
        [self markApplied:{} values:{}];
}

- (void)settingsDidChange:(const cine::EncodingSettings &)settings
{
    if (applying || applied.empty())
        return;
    if (cine::presetSettingsChanged(appliedValues, settings.values(), applied))
    {
        [self markApplied:{} values:{}];
        restoring = YES;
        [outline deselectAll:nil];
        restoring = NO;
    }
}

- (void)focusSearch
{
    if (self.enabled)
        [content.window makeFirstResponder:search];
}

- (void)selectSearchQuery
{
    if (self.enabled && [content.window makeFirstResponder:search])
        [search selectText:nil];
}

- (void)revealAppliedPreset
{
    if (!self.enabled || applied.empty())
        return;
    [self resetSearchQuery];
    if (applied.rfind(userPrefix, 0) == 0)
        expansion[@"User Presets"] = @YES;
    else
    {
        expansion[@"System Presets"] = @YES;
        const auto name = applied.substr(7);
        for (const auto &preset : cine::codecs())
            if (preset.name == name)
                expansion[@(cine::presetGroup(preset))] = @YES;
    }
    [self rebuildResults];
    [content.window makeFirstResponder:outline];
    const NSInteger row = outline.selectedRow;
    if (row >= 0)
    {
        // GTK centers the applied preset when explicitly revealing it.
        // Clamp at the ends of the list without moving keyboard focus.
        [content layoutSubtreeIfNeeded];
        NSClipView *clip = resultsScroll.contentView;
        const NSRect selected = [outline convertRect:[outline rectOfRow:row] toView:clip];
        NSRect proposed = clip.bounds;
        proposed.origin.y = NSMidY(selected) - NSHeight(proposed) / 2;
        [clip scrollToPoint:[clip constrainBoundsRect:proposed].origin];
        [resultsScroll reflectScrolledClipView:clip];
    }
}

- (void)rebuildResults
{
    restoring = YES;
    const auto terms = cine::presetSearchTerms(bytes([self currentSearchText]));
    NSMutableArray<NSString *> *foldedTerms = [NSMutableArray arrayWithCapacity:terms.size()];
    for (const auto &term : terms)
        [foldedTerms addObject:foldSearchTerm(term)];
    displayingFilteredResults = !terms.empty();
    NSMutableArray<PresetItem *> *matched = [NSMutableArray array];
    PresetItem *users = group(@"User Presets");
    for (const auto &[name, values] : saved)
    {
        if (!matches(name + " User Presets " + cine::ui::tr("User Presets"), foldedTerms))
            continue;
        PresetItem *item = group(text(name));
        item.identifier = text(userPrefix + name);
        item.details = item.title;
        [users.children addObject:item];
        [matched addObject:item];
    }
    PresetItem *systems = group(@"System Presets");
    NSMutableDictionary<NSString *, PresetItem *> *categories = [NSMutableDictionary dictionary];
    const auto &presets = cine::codecs();
    for (std::size_t index = 0; index < presets.size(); ++index)
    {
        const auto &preset = presets[index];
        const std::string category = cine::presetGroup(preset);
        if (!matches(cine::presetSearchText(preset, category), foldedTerms))
            continue;
        NSString *categoryLabel = text(category);
        PresetItem *section = categories[categoryLabel];
        if (!section)
        {
            section = categories[categoryLabel] = group(categoryLabel);
            [systems.children addObject:section];
        }
        PresetItem *item = group(text(preset.name));
        item.identifier = text(systemPrefix + preset.name);
        item.codec = static_cast<int>(index);
        const auto unavailable = cine::presetUnavailableHelp(preset, cine::codecUnavailableReason(item.codec));
        item.unavailable = text(unavailable);
        item.details = text(preset.name + "\n" + cine::presetEncoderDescription(preset) +
            (unavailable.empty() ? "" : "\n" + unavailable));
        if (!unavailable.empty())
            item.title = text(preset.name + " (" + cine::ui::tr("unavailable") + ")");
        [section.children addObject:item];
        [matched addObject:item];
    }

    NSMutableArray<PresetItem *> *visible = [NSMutableArray array];
    for (PresetItem *section in @[users, systems])
        if (terms.empty() || section.children.count)
            [visible addObject:section];
    roots = visible;
    matchesList = matched;
    [outline reloadData];
    for (PresetItem *section in roots)
    {
        NSNumber *expanded = expansion[section.title];
        if (!terms.empty() || !expanded || expanded.boolValue)
            [outline expandItem:section];
    }
    for (PresetItem *section in systems.children)
    {
        NSNumber *expanded = expansion[section.title];
        const BOOL groupContainsApplied = !applied.empty() &&
            [section.children indexOfObjectPassingTest:^BOOL(PresetItem *item, NSUInteger index, BOOL *stop) {
                return [item.identifier isEqualToString:text(applied)];
            }] != NSNotFound;
        if ([outline isItemExpanded:systems] &&
            (!terms.empty() || (expanded ? expanded.boolValue : groupContainsApplied)))
            [outline expandItem:section];
    }
    [outline deselectAll:nil];
    if (!applied.empty())
        for (PresetItem *entry in matchesList)
            if (!entry.unavailable.length && [entry.identifier isEqualToString:text(applied)])
            {
                NSInteger row = [outline rowForItem:entry];
                if (row >= 0)
                {
                    [outline selectRowIndexes:[NSIndexSet indexSetWithIndex:row] byExtendingSelection:NO];
                    [outline scrollRowToVisible:row];
                }
                break;
            }
    search.toolTip = text(cine::presetSearchHelp(!terms.empty(), matchesList.count,
        matchesList.count == 1 ? bytes(matchesList.firstObject.unavailable) : std::string{}));
    [search setAccessibilityHelp:search.toolTip];
    const BOOL noMatches = !terms.empty() && !matchesList.count;
    resultsScroll.hidden = noMatches;
    emptyResults.hidden = !noMatches;
    restoring = NO;
    [self updateActions];
}

- (PresetItem *)selectedItem
{
    NSInteger row = outline.selectedRow;
    return row >= 0 ? [outline itemAtRow:row] : nil;
}

- (PresetItem *)itemForSender:(id)sender
{
    if ([sender isKindOfClass:NSMenuItem.class] && [(NSMenuItem *)sender menu] == outline.menu)
    {
        const NSInteger clicked = outline.clickedRow;
        return clicked >= 0 ? [outline itemAtRow:clicked] : nil;
    }
    return [self selectedItem];
}

- (void)updateActions
{
    const BOOL editable = self.enabled && !loading;
    const BOOL user = [[self selectedItem].identifier hasPrefix:@"user:"];
    saveButton.enabled = editable;
    deleteButton.enabled = editable && user;
    NSString *unavailable = !self.enabled ? localized("Preset controls are unavailable while the queue is running.") :
        loading ? localized("Wait for the preset library to finish loading.") : nil;
    [saveButton setAccessibilityHelp:unavailable ?: localized("Save current export settings as a preset.")];
    [deleteButton setAccessibilityHelp:unavailable ?: localized(user ? "Delete the selected user preset" :
        "Select a user preset to delete")];
    search.enabled = self.enabled;
    clearSearchButton.enabled = self.enabled;
    transfer.enabled = editable;
}

- (void)controlTextDidChange:(NSNotification *)notification
{
    if (notification.object == search && self.enabled)
        [self rebuildResults];
    else if (notification.object == presetNameField)
    {
        NSString *name = presetNameField.currentEditor.string ?: presetNameField.stringValue;
        confirmSaveButton.enabled = !cine::trimPresetSearch(bytes(name)).empty();
    }
}

- (NSString *)currentSearchText
{
    return search.currentEditor.string ?: search.stringValue;
}

- (void)resetSearchQuery
{
    // The editor may still hold a draft while the control value is reset.
    search.currentEditor.string = @"";
    search.stringValue = @"";
}

- (BOOL)clearSearchAndFocus
{
    if (!self.enabled || ![self currentSearchText].length || content.window.attachedSheet)
        return NO;
    [self resetSearchQuery];
    [self rebuildResults];
    [self focusSearch];
    return YES;
}

- (void)clearEmptySearch:(id)sender
{
    [self clearSearchAndFocus];
}

- (BOOL)control:(NSControl *)control textView:(NSTextView *)view doCommandBySelector:(SEL)command
{
    if (control != search || !self.enabled || ![self currentSearchText].length)
        return NO;
    if (command == @selector(cancelOperation:))
        return [self clearSearchAndFocus];
    if (command == @selector(moveDown:) && !cine::trimPresetSearch(bytes([self currentSearchText])).empty())
    {
        [self rebuildResults];
        if (matchesList.count)
            return [content.window makeFirstResponder:outline];
    }
    return NO;
}

- (void)activateSearch:(id)sender
{
    if (!self.enabled || content.window.attachedSheet)
        return;
    if (cine::trimPresetSearch(bytes([self currentSearchText])).empty())
    {
        // NSSearchField's cancel button can send an action for the cleared
        // value. Restore the unfiltered list without rebuilding on blank Enter.
        if (displayingFilteredResults)
            [self rebuildResults];
        return;
    }
    if (loading)
        return;
    [self rebuildResults];
    if (matchesList.count == 1)
        [self applyItem:matchesList.firstObject];
}

- (void)activateRow:(id)sender
{
    if (outline.clickedRow >= 0)
        [self applyItem:[outline itemAtRow:outline.clickedRow]];
}

- (BOOL)activateSelectedRow
{
    if (!self.enabled || content.window.attachedSheet)
        return NO;
    PresetItem *item = [self selectedItem];
    if (!item.identifier.length)
        return NO;
    [self applyItem:item];
    return YES;
}

- (void)applySelectedPreset:(id)sender
{
    [self applyItem:[self itemForSender:sender]];
}

- (void)applyItem:(PresetItem *)item
{
    if (!self.enabled || loading || restoring || applying || content.window.attachedSheet ||
        !item.identifier.length || !readSettings || !applySettings)
        return;
    try
    {
        if (item.codec >= 0)
        {
            if (const auto reason = cine::codecUnavailableReason(item.codec); !reason.empty())
                throw std::runtime_error(cine::presetUnavailableHelp(cine::codecs().at(item.codec), reason, true));
            if (self.prepareSystemPreset && !self.prepareSystemPreset())
                return;
        }
        auto next = readSettings();
        if (item.codec >= 0)
            next.selectSystemPreset(item.codec);
        else
            next.assign(saved.at(bytes(item.identifier).substr(5)));
        const auto unavailable = cine::codecUnavailableReason(next.codec);
        if (!unavailable.empty())
            throw std::runtime_error(cine::presetUnavailableHelp(cine::codecs().at(next.codec), unavailable, true));
        applying = YES;
        const BOOL accepted = applySettings(next);
        applying = NO;
        if (accepted)
        {
            [self markApplied:bytes(item.identifier) values:readSettings().values()];
            if (!cine::trimPresetSearch(bytes([self currentSearchText])).empty())
            {
                if (item.codec >= 0)
                {
                    expansion[@"System Presets"] = @YES;
                    expansion[@(cine::presetGroup(cine::codecs().at(item.codec)))] = @YES;
                }
                else
                    expansion[@"User Presets"] = @YES;
            }
            const NSInteger row = [outline rowForItem:item];
            if (row >= 0 && row != outline.selectedRow)
            {
                restoring = YES;
                [outline selectRowIndexes:[NSIndexSet indexSetWithIndex:row] byExtendingSelection:NO];
                restoring = NO;
            }
            [self setNotice:nil error:NO];
        }
    }
    catch (const std::exception &error)
    {
        applying = NO;
        [self setNotice:CineDisplayUTF8(error.what()) error:YES];
    }
}

- (void)loadLibrary:(StorageOperation)operation update:(LibraryUpdate)update completion:(StorageCompletion)completion
{
    if (loading || invalidated)
        return;
    if (libraryFile.empty())
    {
        [self setNotice:@"Could not locate the user preset library." error:YES];
        return;
    }
    const auto file = libraryFile;
    loading = YES;
    [self updateActions];
    __weak PresetBrowser *weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        auto result = std::make_shared<StorageResult>();
        try
        {
            result->presets = cine::loadPresets(file);
            if (operation)
                result->value = operation(result->presets, file);
        }
        catch (const std::exception &error)
        {
            result->error = error.what();
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            PresetBrowser *owner = weakSelf;
            if (owner)
                [owner finishLibrary:result update:update completion:completion];
        });
    });
}

- (void)finishLibrary:(const std::shared_ptr<StorageResult> &)result
    update:(LibraryUpdate)update completion:(StorageCompletion)completion
{
    loading = NO;
    if (invalidated)
        return;
    if (result->error.empty())
    {
        if (update == LibraryUpdate::RefreshBrowser)
            saved = std::move(result->presets);
        if (completion)
            completion(result->value);
        if (update == LibraryUpdate::RefreshBrowser)
            [self rebuildResults];
    }
    else
        [self setNotice:CineDisplayUTF8(result->error) error:YES];
    [self updateActions];
}

- (void)persistPreset:(const std::string &)name overwrite:(BOOL)overwrite
{
    if (!self.enabled || loading || !readSettings || (self.prepareSave && !self.prepareSave()))
        return;
    const auto values = readSettings().values();
    NSString *queryAtSave = [[self currentSearchText] copy];
    __weak PresetBrowser *owner = self;
    [self loadLibrary:[name, values, overwrite](auto &presets, const std::string &file) {
        if (!overwrite && presets.count(name))
            throw std::runtime_error("A preset already uses this name. Choose another name or confirm replacement.");
        presets[name] = values;
        cine::savePresets(file, presets);
        return name;
    } update:LibraryUpdate::RefreshBrowser completion:^(const std::string &stored) {
        PresetBrowser *browser = owner;
        if (browser && browser->readSettings && browser->readSettings().values() == values)
            [browser markApplied:userPrefix + stored values:values];
        if (browser)
        {
            if (browser.enabled && [[browser currentSearchText] isEqualToString:queryAtSave])
                [browser resetSearchQuery];
            browser->expansion[@"User Presets"] = @YES;
            [browser setNotice:text("Saved preset: " + stored) error:NO];
        }
    }];
}

- (BOOL)hasAppliedPreset
{
    return !applied.empty();
}

- (void)savePreset:(id)sender
{
    [self beginSavePresetForWindow:content.window];
}

- (void)beginSavePresetForWindow:(NSWindow *)window
{
    if (!self.enabled || loading || !window || window.attachedSheet)
        return;
    NSAlert *alert = [[NSAlert alloc] init];
    alert.messageText = localized("Save preset");
    NSButton *confirmSave = [alert addButtonWithTitle:localized("Save")];
    confirmSave.enabled = NO;
    [alert addButtonWithTitle:localized("Cancel")];
    NSTextField *field = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 290, 24)];
    field.placeholderString = localized("Preset name");
    [field setAccessibilityLabel:localized("Preset name")];
    presetNameField = field;
    confirmSaveButton = confirmSave;
    field.delegate = self;
    alert.accessoryView = field;
    alert.window.initialFirstResponder = field;
    __weak PresetBrowser *weakSelf = self;
    [alert beginSheetModalForWindow:window completionHandler:^(NSModalResponse response) {
        PresetBrowser *owner = weakSelf;
        if (owner && owner->presetNameField == field)
        {
            owner->presetNameField = nil;
            owner->confirmSaveButton = nil;
        }
        if (!owner || !owner.enabled || response != NSAlertFirstButtonReturn)
            return;
        const std::string name = bytes(field.stringValue);
        if (cine::trimPresetSearch(name).empty() || name.find_first_of("\r\n") != std::string::npos)
            [owner setNotice:localized("Enter a preset name without newlines.") error:YES];
        else if (!owner->saved.count(name))
            [owner persistPreset:name overwrite:NO];
        else
        {
            NSAlert *replace = [[NSAlert alloc] init];
            replace.messageText = localized("Replace this preset?");
            replace.informativeText = text(name);
            [replace addButtonWithTitle:localized("Cancel")].keyEquivalent = @"\r";
            NSButton *confirm = [replace addButtonWithTitle:localized("Replace")];
            confirm.keyEquivalent = @"";
            confirm.hasDestructiveAction = YES;
            [replace beginSheetModalForWindow:window completionHandler:^(NSModalResponse confirmation) {
                if (confirmation == NSAlertSecondButtonReturn)
                    [weakSelf persistPreset:name overwrite:YES];
            }];
        }
    }];
}

- (void)deletePreset:(id)sender
{
    NSWindow *window = content.window;
    NSString *key = [self itemForSender:sender].identifier;
    if (!self.enabled || loading || ![key hasPrefix:@"user:"] || !window || window.attachedSheet)
        return;
    const auto name = bytes(key).substr(5);
    NSAlert *alert = [[NSAlert alloc] init];
    alert.messageText = localized("Delete this preset?");
    alert.informativeText = text(name + "\n" + cine::ui::tr("Current export settings will be kept."));
    [alert addButtonWithTitle:localized("Cancel")].keyEquivalent = @"\r";
    NSButton *confirm = [alert addButtonWithTitle:localized("Delete")];
    confirm.keyEquivalent = @"";
    confirm.hasDestructiveAction = YES;
    __weak PresetBrowser *weakSelf = self;
    [alert beginSheetModalForWindow:window completionHandler:^(NSModalResponse response) {
        PresetBrowser *owner = weakSelf;
        if (!owner.enabled || response != NSAlertSecondButtonReturn)
            return;
        __weak NSResponder *previousFocus = owner->content.window.firstResponder;
        [owner loadLibrary:[name](auto &presets, const std::string &file) {
            if (presets.erase(name))
                cine::savePresets(file, presets);
            return name;
        } update:LibraryUpdate::RefreshBrowser completion:^(const std::string &removed) {
            PresetBrowser *browser = weakSelf;
            if (browser && browser->applied == userPrefix + removed)
                [browser markApplied:{} values:{}];
            [browser setNotice:text("Deleted preset: " + removed) error:NO];
            // GTK returns to Search after deletion. An asynchronous result
            // must not pull focus back from a workspace the user moved to.
            if (browser.enabled && !browser->content.isHiddenOrHasHiddenAncestor)
            {
                NSWindow *host = browser->content.window;
                if (host && !host.attachedSheet && (host.firstResponder == previousFocus || host.firstResponder == host))
                    [browser focusSearch];
            }
        }];
    }];
}

- (void)importPreset:(id)sender
{
    [self beginImportPresetForWindow:content.window];
}

- (void)beginImportPresetForWindow:(NSWindow *)window
{
    if (!self.enabled || loading || !window || window.attachedSheet)
        return;
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.title = localized("Import Preset");
    panel.prompt = localized("Import");
    panel.allowedContentTypes = @[UTTypeXML];
    panel.canChooseFiles = YES;
    panel.canChooseDirectories = NO;
    panel.allowsMultipleSelection = NO;
    __weak PresetBrowser *weakSelf = self;
    [panel beginSheetModalForWindow:window completionHandler:^(NSModalResponse response) {
        PresetBrowser *owner = weakSelf;
        if (!owner.enabled || response != NSModalResponseOK || !panel.URL)
            return;
        const auto source = path(panel.URL);
        NSString *queryAtImport = [[owner currentSearchText] copy];
        [owner loadLibrary:[source](auto &presets, const std::string &file) {
            const auto preset = cine::readUserPresetFile(source);
            const auto stem = fs::u8path(source).stem().u8string();
            auto name = stem;
            for (unsigned suffix = 2; presets.count(name); ++suffix)
                name = stem + " (" + std::to_string(suffix) + ")";
            presets.emplace(name, preset.values());
            cine::savePresets(file, presets);
            return name;
        } update:LibraryUpdate::RefreshBrowser completion:^(const std::string &imported) {
            PresetBrowser *browser = weakSelf;
            if (browser)
            {
                const BOOL unchangedQuery = [[browser currentSearchText] isEqualToString:queryAtImport];
                if (browser.enabled && unchangedQuery)
                    [browser resetSearchQuery];
                browser->expansion[@"User Presets"] = @YES;
                if (browser.enabled && unchangedQuery && browser.didImportPreset)
                    browser.didImportPreset();
                [browser setNotice:text(cine::ui::formatText("Imported preset: {}", {imported})) error:NO];
                if (browser.enabled && unchangedQuery)
                    [browser focusSearch];
            }
        }];
    }];
}

- (void)exportPreset:(id)sender
{
    [self beginExportPresetForWindow:content.window sender:sender];
}

- (void)beginExportPresetForWindow:(NSWindow *)window sender:(id)sender
{
    NSString *key = [self itemForSender:sender].identifier;
    if (!self.enabled || loading || ![key hasPrefix:@"user:"] || !window || window.attachedSheet)
        return;
    const auto name = bytes(key).substr(5);
    NSSavePanel *panel = [NSSavePanel savePanel];
    panel.title = localized("Export Preset");
    panel.prompt = localized("Export");
    panel.allowedContentTypes = @[UTTypeXML];
    panel.nameFieldStringValue = text(name + ".xml");
    __weak PresetBrowser *weakSelf = self;
    [panel beginSheetModalForWindow:window completionHandler:^(NSModalResponse response) {
        PresetBrowser *owner = weakSelf;
        if (!owner.enabled || response != NSModalResponseOK || !panel.URL)
            return;
        const auto target = path(panel.URL);
        [owner loadLibrary:[target, name](auto &presets, const std::string &file) {
            std::error_code error;
            if (fs::equivalent(fs::u8path(file), fs::u8path(target), error))
                throw std::runtime_error("Choose a file outside the preset library");
            const auto selected = presets.find(name);
            if (selected == presets.end())
                throw std::runtime_error("The selected preset is no longer in the library: " + name);
            cine::EncodingSettings preset;
            preset.assign(selected->second);
            cine::exportUserPresetFile(std::move(preset), target);
            return fs::u8path(target).filename().u8string();
        } update:LibraryUpdate::KeepBrowser completion:^(const std::string &exported) {
            [weakSelf setNotice:text(cine::ui::formatText("Exported preset: {}", {exported})) error:NO];
        }];
    }];
}

- (BOOL)validateMenuItem:(NSMenuItem *)item
{
    const SEL action = item.action;
    if (action == @selector(focusSearch))
        return self.enabled && !content.window.attachedSheet;
    if (!self.enabled || loading || content.window.attachedSheet)
        return NO;
    if (action == @selector(revealAppliedPreset))
        return !applied.empty();
    PresetItem *target = [self itemForSender:item];
    if (action == @selector(applySelectedPreset:))
        return target.identifier.length != 0;
    if (action == @selector(deletePreset:) || action == @selector(exportPreset:))
        return [target.identifier hasPrefix:@"user:"];
    return action == @selector(savePreset:) || action == @selector(importPreset:);
}

- (NSInteger)outlineView:(NSOutlineView *)view numberOfChildrenOfItem:(PresetItem *)item
{
    return item ? item.children.count : roots.count;
}

- (id)outlineView:(NSOutlineView *)view child:(NSInteger)index ofItem:(PresetItem *)item
{
    return (item ? item.children : roots)[index];
}

- (BOOL)outlineView:(NSOutlineView *)view isItemExpandable:(PresetItem *)item
{
    return item.children.count != 0;
}

- (id)outlineView:(NSOutlineView *)view objectValueForTableColumn:(NSTableColumn *)column byItem:(PresetItem *)item
{
    return item.identifier ? item.title : localized(item.title.UTF8String);
}

- (NSView *)outlineView:(NSOutlineView *)view viewForTableColumn:(NSTableColumn *)column item:(PresetItem *)item
{
    NSTextField *label = [view makeViewWithIdentifier:@"PresetLabel" owner:self];
    if (!label)
    {
        label = [NSTextField labelWithString:@""];
        label.identifier = @"PresetLabel";
        label.lineBreakMode = NSLineBreakByTruncatingTail;
    }
    label.font = item.identifier ? [NSFont systemFontOfSize:12] : [NSFont systemFontOfSize:12 weight:NSFontWeightSemibold];
    label.textColor = item.unavailable.length ? NSColor.disabledControlTextColor : NSColor.labelColor;
    label.stringValue = item.identifier ? item.title : localized(item.title.UTF8String);
    label.toolTip = item.details;
    [label setAccessibilityHelp:item.unavailable.length ? item.unavailable : nil];
    return label;
}

- (BOOL)outlineView:(NSOutlineView *)view shouldSelectItem:(PresetItem *)item
{
    return (self.enabled || restoring) && !item.unavailable.length;
}

- (BOOL)outlineView:(NSOutlineView *)view shouldExpandItem:(PresetItem *)item
{
    return self.enabled || restoring;
}

- (BOOL)outlineView:(NSOutlineView *)view shouldCollapseItem:(PresetItem *)item
{
    return self.enabled || restoring;
}

- (void)outlineViewSelectionDidChange:(NSNotification *)notification
{
    [self updateActions];
    if (!restoring)
        [self applySelectedPreset:nil];
}

- (void)rememberExpansion:(NSNotification *)notification expanded:(BOOL)expanded
{
    if (restoring || !cine::trimPresetSearch(bytes([self currentSearchText])).empty())
        return;
    PresetItem *item = notification.userInfo[@"NSObject"];
    if (item.title.length)
        expansion[item.title] = @(expanded);
}

- (void)outlineViewItemDidExpand:(NSNotification *)notification
{
    [self rememberExpansion:notification expanded:YES];
    if (restoring || !cine::trimPresetSearch(bytes([self currentSearchText])).empty())
        return;
    PresetItem *item = notification.userInfo[@"NSObject"];
    if (![item.title isEqualToString:@"System Presets"])
        return;
    // The system group can have been closed when the outline was rebuilt.
    // Restore only the categories explicitly remembered as open.
    for (PresetItem *section in item.children)
        if ([expansion[section.title] boolValue])
            [outline expandItem:section];
}

- (void)outlineViewItemDidCollapse:(NSNotification *)notification
{
    [self rememberExpansion:notification expanded:NO];
}
@end
