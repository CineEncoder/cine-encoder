// SPDX-License-Identifier: GPL-3.0-or-later
#import "ExportForm.h"
#import "BasicExportSettings.h"
#import "AdvancedExportSettings.h"
#include "core/settings.h"
#include "localization.h"

namespace
{
NSString *localized(const char *key)
{
    return [NSString stringWithUTF8String:cine::ui::tr(key)];
}

NSTabViewItem *tab(NSString *name, NSView *view)
{
    NSTabViewItem *item = [[NSTabViewItem alloc] initWithIdentifier:name];
    item.label = name;
    NSView *page = [[NSView alloc] init];
    view.translatesAutoresizingMaskIntoConstraints = NO;
    [page addSubview:view];
    [NSLayoutConstraint activateConstraints:@[
        [view.leadingAnchor constraintEqualToAnchor:page.leadingAnchor],
        [view.trailingAnchor constraintEqualToAnchor:page.trailingAnchor],
        [view.topAnchor constraintEqualToAnchor:page.topAnchor],
        [view.bottomAnchor constraintEqualToAnchor:page.bottomAnchor]
    ]];
    item.view = page;
    return item;
}
}

@interface ExportCategoryButton : NSButton
@property(nonatomic, copy) BOOL (^moveSelection)(unichar key);
@end

@implementation ExportCategoryButton
- (void)keyDown:(NSEvent *)event
{
    constexpr auto modifiers = NSEventModifierFlagCommand | NSEventModifierFlagOption |
        NSEventModifierFlagControl | NSEventModifierFlagShift;
    NSString *characters = event.charactersIgnoringModifiers;
    if (!(event.modifierFlags & modifiers) && characters.length && self.moveSelection &&
        self.moveSelection([characters characterAtIndex:0]))
        return;
    [super keyDown:event];
}
@end

@interface ExportForm ()
- (BOOL)moveCategoryFrom:(NSInteger)index key:(unichar)key;
@end

@implementation ExportForm
{
    NSStackView *content;
    BasicExportSettings *basic;
    AdvancedExportSettings *advanced;
    NSTabView *pages;
    NSGridView *categoryGrid;
    NSArray<NSButton *> *categoryButtons;
    NSArray<NSString *> *categoryIdentifiers;
    NSInteger selectedCategory;
    NSTextField *videoModeHint;
}

- (instancetype)init
{
    self = [super init];
    if (!self)
        return nil;
    basic = [[BasicExportSettings alloc] init];
    advanced = [[AdvancedExportSettings alloc] init];
    advanced.showsCategoryChooser = NO;

    __weak ExportForm *weakSelf = self;
    basic.changeValuesHandler = ^(NSDictionary<NSString *, NSString *> *values) {
        ExportForm *owner = weakSelf;
        if (owner.changeHandler)
            owner.changeHandler(values);
    };
    basic.chooseContainerHandler = ^{
        ExportForm *owner = weakSelf;
        if (owner)
        {
            [owner showCategory:0 reveal:YES];
            if (![owner->basic focusField:@"container"])
                [owner focusCategory];
        }
    };
    advanced.changeValuesHandler = basic.changeValuesHandler;
    advanced.requestCategoryHandler = ^(NSInteger index) {
        ExportForm *owner = weakSelf;
        constexpr NSInteger categories[] = {2, 3, 5, 6, 7, 8};
        if (owner && index >= 0 && index < 6)
            [owner showCategory:categories[index] reveal:YES];
    };

    pages = [[NSTabView alloc] init];
    pages.tabViewType = NSNoTabsNoBorder;
    [pages setContentHuggingPriority:NSLayoutPriorityDefaultLow - 1
        forOrientation:NSLayoutConstraintOrientationVertical];
    [pages addTabViewItem:tab(@"Basic", basic.view)];
    [pages addTabViewItem:tab(@"Advanced", advanced.view)];
    categoryIdentifiers = @[@"Video", @"Rate control", @"Size & filters", @"Crop & trim",
        @"Audio & subtitles", @"Metadata", @"Color", @"HDR mastering", @"Advanced"];
    NSMutableArray<NSButton *> *buttons = [NSMutableArray array];
    NSMutableArray<NSArray<NSView *> *> *rows = [NSMutableArray array];
    for (NSUInteger index = 0; index < categoryIdentifiers.count; ++index)
    {
        ExportCategoryButton *button = [[ExportCategoryButton alloc] init];
        button.identifier = categoryIdentifiers[index];
        button.title = localized(categoryIdentifiers[index].UTF8String);
        button.target = self;
        button.action = @selector(changeGridCategory:);
        button.tag = index;
        button.moveSelection = ^BOOL(unichar key) {
            return [weakSelf moveCategoryFrom:index key:key];
        };
        [button setButtonType:NSButtonTypePushOnPushOff];
        button.bezelStyle = NSBezelStyleRounded;
        [buttons addObject:button];
        if (index % 2)
            [rows addObject:@[buttons[index - 1], button]];
    }
    if (buttons.count % 2)
        [rows addObject:@[buttons.lastObject, NSGridCell.emptyContentView]];
    categoryButtons = [buttons copy];
    categoryGrid = [NSGridView gridViewWithViews:rows];
    categoryGrid.xPlacement = NSGridCellPlacementFill;
    categoryGrid.rowSpacing = 4;
    categoryGrid.columnSpacing = 6;
    [categoryGrid setAccessibilityLabel:localized("Export settings categories")];

    videoModeHint = [NSTextField wrappingLabelWithString:@""];
    videoModeHint.font = [NSFont systemFontOfSize:11];
    videoModeHint.textColor = NSColor.secondaryLabelColor;
    videoModeHint.hidden = YES;
    content = [NSStackView stackViewWithViews:@[categoryGrid, videoModeHint, pages]];
    content.orientation = NSUserInterfaceLayoutOrientationVertical;
    content.distribution = NSStackViewDistributionFill;
    content.alignment = NSLayoutAttributeLeading;
    content.spacing = 8;
    [NSLayoutConstraint activateConstraints:@[
        [categoryGrid.widthAnchor constraintEqualToAnchor:content.widthAnchor],
        [categoryButtons[0].widthAnchor constraintEqualToAnchor:categoryButtons[1].widthAnchor],
        [videoModeHint.widthAnchor constraintEqualToAnchor:content.widthAnchor],
        [pages.widthAnchor constraintEqualToAnchor:content.widthAnchor],
        [pages.heightAnchor constraintGreaterThanOrEqualToConstant:165]
    ]];
    NSString *savedSection = [NSUserDefaults.standardUserDefaults stringForKey:@"ExportWorkspaceSection"];
    const NSUInteger savedIndex = savedSection.length ? [categoryIdentifiers indexOfObject:savedSection] : NSNotFound;
    [self showCategory:savedIndex == NSNotFound ? 0 : savedIndex reveal:NO];
    return self;
}

- (NSView *)view { return content; }

- (void)showCategory:(NSInteger)index reveal:(BOOL)reveal
{
    if (index < 0 || static_cast<NSUInteger>(index) >= categoryButtons.count)
        return;
    if (reveal && self.revealHandler)
        self.revealHandler();
    selectedCategory = index;
    for (NSButton *button in categoryButtons)
        button.state = button.tag == index ? NSControlStateValueOn : NSControlStateValueOff;
    NSString *section = categoryIdentifiers[index];
    NSUserDefaults *defaults = NSUserDefaults.standardUserDefaults;
    if (section.length && ![[defaults stringForKey:@"ExportWorkspaceSection"] isEqualToString:section])
        [defaults setObject:section forKey:@"ExportWorkspaceSection"];
    if (index == 0 || index == 1 || index == 4)
    {
        [pages selectTabViewItemAtIndex:0];
        [basic showCategoryAtIndex:index == 4 ? 2 : index];
    }
    else
    {
        [pages selectTabViewItemAtIndex:1];
        [advanced showCategoryAtIndex:index <= 3 ? index - 2 : index - 3];
    }
}

- (void)focusCategory
{
    NSView *target = categoryButtons[selectedCategory];
    [target.window makeFirstResponder:target];
}

- (void)changeGridCategory:(NSButton *)sender
{
    [self showCategory:sender.tag reveal:NO];
}

- (BOOL)moveCategoryFrom:(NSInteger)index key:(unichar)key
{
    NSInteger next = index;
    switch (key)
    {
        case NSLeftArrowFunctionKey: if (index % 2) --next; break;
        case NSRightArrowFunctionKey: if (!(index % 2)) ++next; break;
        case NSUpArrowFunctionKey: next -= 2; break;
        case NSDownArrowFunctionKey: next += 2; break;
        default: return NO;
    }
    if (next != index && next >= 0 && static_cast<NSUInteger>(next) < categoryButtons.count)
    {
        [self showCategory:next reveal:NO];
        [self focusCategory];
    }
    return YES;
}

- (void)focusSectionNamed:(NSString *)title
{
    for (NSButton *button in categoryButtons)
        if ([button.identifier isEqualToString:title])
        {
            [self showCategory:button.tag reveal:YES];
            [self focusCategory];
            break;
        }
}

- (void)focusCrop
{
    if (![advanced focusCrop])
        [self focusCategory];
}

- (void)setQueuedCropWarning:(NSString *)message
{
    [advanced setQueuedCropWarning:message];
}

- (void)focusRateControl
{
    [self showCategory:1 reveal:YES];
    if (![basic focusField:@"twoPass"] && ![basic focusField:@"rateMode"])
        [self focusCategory];
}

- (void)selectAudioSection
{
    [self showCategory:4 reveal:NO];
}

- (void)focusAudioField:(NSString *)key
{
    [self showCategory:4 reveal:YES];
    if (![basic focusField:key])
        [self focusCategory];
}

- (BOOL)commitEdits
{
    return [basic commitEdits] && [advanced commitEdits];
}

- (void)discardEdits
{
    [advanced discardEdits];
}

- (void)updateSettings:(const cine::EncodingSettings &)settings
    entry:(const cine::QueueEntry *)entry editable:(BOOL)editable
{
    NSString *help = editable ? nil : localized("You can browse sections. Editing is locked while the queue is running.");
    for (NSButton *button in categoryButtons)
        [button setAccessibilityHelp:help];
    const auto &codecs = cine::codecs();
    const auto codec = static_cast<std::size_t>(settings.codec);
    const bool copy = codec < codecs.size() && codecs[codec].video.mode == cine::Job::StreamMode::Copy;
    NSString *hint = settings.audioOnly() ? localized("This container exports audio only.") : copy
        ? localized("Video stream copy preserves source quality and bitrate. Choose a video encoder to adjust these or resize.")
        : @"";
    if (![videoModeHint.stringValue isEqualToString:hint])
        videoModeHint.stringValue = hint;
    videoModeHint.hidden = !hint.length;
    [basic updateSettings:settings entry:entry editable:editable];
    [advanced updateSettings:settings editable:editable];
}
@end
