// SPDX-License-Identifier: GPL-3.0-or-later
#import "AdvancedExportSettings.h"

#include "core/encoding_choices.h"
#include "core/timecode.h"
#include "localization.h"
#include "queue_feedback.h"

#include <iomanip>
#include <limits>

namespace
{
NSString *string(const std::string &value)
{
    return [NSString stringWithUTF8String:value.c_str()] ?: @"";
}

std::string utf8(NSString *value)
{
    return value.UTF8String ?: "";
}

NSString *localized(NSString *value)
{
    return string(cine::ui::tr(value.UTF8String ?: ""));
}

bool readNumber(const std::string &text, double &value)
{
    std::istringstream input(text);
    input.imbue(std::locale::classic());
    return (input >> value) && (input >> std::ws).eof() && std::isfinite(value);
}

bool readBounded(const std::string &text, bool time, bool integral, double maximum, double &value)
{
    return (time ? cine::parseTimecode(text, value) : readNumber(text, value)) &&
        value >= 0 && value <= maximum && (!integral || value == std::floor(value));
}

std::string serialize(double value)
{
    std::ostringstream output;
    output.imbue(std::locale::classic());
    output << std::setprecision(std::numeric_limits<double>::max_digits10) << value;
    return output.str();
}

std::string displayNumber(double value, int precision)
{
    std::ostringstream output;
    output.imbue(std::locale::classic());
    output << std::fixed << std::setprecision(precision) << value;
    return output.str();
}

enum class Kind : NSInteger { Text, Number, Time, Check, Choice };

NSStackView *column()
{
    NSStackView *view = [[NSStackView alloc] init];
    view.orientation = NSUserInterfaceLayoutOrientationVertical;
    view.alignment = NSLayoutAttributeLeading;
    view.spacing = 6;
    return view;
}

bool hasEmbeddedNul(NSString *value)
{
    const unichar zero = 0;
    return [value rangeOfString:[NSString stringWithCharacters:&zero length:1]
        options:NSLiteralSearch].location != NSNotFound;
}

NSRange invalidEncoderOptionRange(NSString *value)
{
    NSUInteger offset = 0;
    for (NSString *line in [value componentsSeparatedByString:@"\n"])
    {
        if (line.length && (hasEmbeddedNul(line) ||
            [line rangeOfString:@"=" options:NSLiteralSearch].location == NSNotFound ||
            [line hasPrefix:@"="]))
            return NSMakeRange(offset, line.length);
        offset += line.length + 1;
    }
    return NSMakeRange(NSNotFound, 0);
}
}

@interface CineAdvancedDocument : NSView
@end
@implementation CineAdvancedDocument
- (BOOL)isFlipped { return YES; }
@end

@interface CineAdvancedField : NSObject
@property(nonatomic, copy) NSString *key;
@property(nonatomic, copy) NSString *title;
@property(nonatomic) Kind kind;
@property(nonatomic) BOOL needsEncoding;
@property(nonatomic) double maximum;
@property(nonatomic) int precision;
@property(nonatomic) NSInteger category;
@property(nonatomic, strong) NSControl *control;
@property(nonatomic, strong) NSStepper *stepper;
@property(nonatomic, copy) NSString *modelValue;
@property(nonatomic, copy) NSString *error;
@end
@implementation CineAdvancedField
@end

@interface AdvancedExportSettings () <NSTextFieldDelegate, NSTextViewDelegate>
@end

@implementation AdvancedExportSettings
{
    NSStackView *root;
    NSPopUpButton *categories;
    NSTabView *pages;
    NSMutableArray<CineAdvancedField *> *fields;
    NSStackView *section;
    NSInteger currentBuildSection;
    NSTextField *resizeHint;
    NSTextField *queuedCropWarning;
    NSButton *resetCrop;
    NSTextView *options;
    NSTextField *validation;
    NSLayoutConstraint *emptyValidationHeight;
    NSString *optionModelValue;
    NSString *optionsError;
    BOOL settingsEditable;
    BOOL configuring;
    bool initializedModel;
    cine::Job::Options renderedValues;
}

- (instancetype)init
{
    self = [super init];
    if (!self)
        return nil;
    fields = [NSMutableArray array];
    root = column();
    categories = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    [categories setAccessibilityLabel:localized(@"Advanced export category")];
    categories.target = self;
    categories.action = @selector(categoryChanged:);
    pages = [[NSTabView alloc] init];
    pages.tabViewType = NSNoTabsNoBorder;
    validation = [NSTextField wrappingLabelWithString:@""];
    validation.textColor = NSColor.systemRedColor;
    root.detachesHiddenViews = NO;
    [root addArrangedSubview:categories];
    [root addArrangedSubview:pages];
    [root addArrangedSubview:validation];
    [categories.widthAnchor constraintEqualToAnchor:root.widthAnchor].active = YES;
    [pages.widthAnchor constraintEqualToAnchor:root.widthAnchor].active = YES;
    [pages setContentHuggingPriority:NSLayoutPriorityDefaultLow
        forOrientation:NSLayoutConstraintOrientationVertical];
    [validation.widthAnchor constraintEqualToAnchor:root.widthAnchor].active = YES;
    emptyValidationHeight = [validation.heightAnchor constraintEqualToConstant:0];
    [self buildSections];
    [self showCategoryAtIndex:0];
    [self updateSettings:cine::EncodingSettings{} editable:NO];
    return self;
}

- (NSView *)view { return root; }
- (NSInteger)categoryIndex { return [pages indexOfTabViewItem:pages.selectedTabViewItem]; }
- (BOOL)showsCategoryChooser { return !categories.hidden; }
- (void)setShowsCategoryChooser:(BOOL)shown
{
    // Remove the arranged view (and restore its constraint when showing it)
    // so the externally navigated export pane has no empty chooser row.
    if (shown == !categories.hidden)
        return;
    categories.hidden = !shown;
    if (shown)
    {
        [root insertArrangedSubview:categories atIndex:0];
        [categories.widthAnchor constraintEqualToAnchor:root.widthAnchor].active = YES;
    }
    else
    {
        [root removeArrangedSubview:categories];
        [categories removeFromSuperview];
    }
}

- (void)showCategoryAtIndex:(NSInteger)index
{
    if (index >= 0 && index < pages.numberOfTabViewItems && self.categoryIndex != index)
        [pages selectTabViewItemAtIndex:index];
    if (index >= 0 && index < categories.numberOfItems)
        [categories selectItemAtIndex:index];
}

- (BOOL)focusCrop
{
    if (self.requestCategoryHandler)
        self.requestCategoryHandler(1);
    [self showCategoryAtIndex:1];
    [root layoutSubtreeIfNeeded];
    for (CineAdvancedField *field in fields)
        if ([field.key isEqualToString:@"cropLeft"] && field.control.enabled)
        {
            [field.control scrollRectToVisible:field.control.bounds];
            return [root.window makeFirstResponder:field.control];
        }
    return NO;
}

- (void)categoryChanged:(NSPopUpButton *)sender
{
    const NSInteger target = sender.indexOfSelectedItem;
    if ([self commitEdits])
        [self showCategoryAtIndex:target];
    else
        [sender selectItemAtIndex:self.categoryIndex];
}

- (void)beginSection:(NSString *)title
{
    currentBuildSection = pages.numberOfTabViewItems;
    [categories addItemWithTitle:localized(title)];
    NSTabViewItem *tab = [[NSTabViewItem alloc] initWithIdentifier:title];
    tab.label = localized(title);
    NSScrollView *scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 0, 250, 200)];
    scroll.hasVerticalScroller = YES;
    scroll.autohidesScrollers = YES;
    scroll.borderType = NSNoBorder;
    CineAdvancedDocument *document = [[CineAdvancedDocument alloc] initWithFrame:scroll.contentView.bounds];
    document.translatesAutoresizingMaskIntoConstraints = NO;
    scroll.documentView = document;
    section = column();
    section.translatesAutoresizingMaskIntoConstraints = NO;
    [document addSubview:section];
    [NSLayoutConstraint activateConstraints:@[
        [document.leadingAnchor constraintEqualToAnchor:scroll.contentView.leadingAnchor],
        [document.topAnchor constraintEqualToAnchor:scroll.contentView.topAnchor],
        [document.widthAnchor constraintEqualToAnchor:scroll.contentView.widthAnchor],
        [section.leadingAnchor constraintEqualToAnchor:document.leadingAnchor constant:2],
        [section.trailingAnchor constraintEqualToAnchor:document.trailingAnchor constant:-2],
        [section.topAnchor constraintEqualToAnchor:document.topAnchor constant:3],
        [section.bottomAnchor constraintEqualToAnchor:document.bottomAnchor constant:-3],
    ]];
    tab.view = scroll;
    [pages addTabViewItem:tab];
}

- (void)addView:(NSView *)view
{
    [view setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    [section addArrangedSubview:view];
    [view.widthAnchor constraintEqualToAnchor:section.widthAnchor].active = YES;
}

- (NSTextField *)addHint:(NSString *)title
{
    NSTextField *hint = [NSTextField wrappingLabelWithString:localized(title)];
    hint.textColor = NSColor.secondaryLabelColor;
    [self addView:hint];
    return hint;
}

- (CineAdvancedField *)field:(NSString *)key title:(NSString *)title kind:(Kind)kind
    encoding:(BOOL)encoding control:(NSControl *)control
{
    title = localized(title);
    if (kind != Kind::Check)
        [self addView:[NSTextField wrappingLabelWithString:title]];
    [control setAccessibilityLabel:title];
    CineAdvancedField *field = [[CineAdvancedField alloc] init];
    field.key = key;
    field.title = title;
    field.kind = kind;
    field.needsEncoding = encoding;
    field.category = currentBuildSection;
    field.control = control;
    [fields addObject:field];
    return field;
}

- (void)check:(NSString *)key title:(NSString *)title encoding:(BOOL)encoding
{
    NSButton *button = [NSButton checkboxWithTitle:localized(title) target:self action:@selector(controlChanged:)];
    button.cell.wraps = YES;
    [self field:key title:title kind:Kind::Check encoding:encoding control:button];
    [self addView:button];
}

- (void)text:(NSString *)key title:(NSString *)title placeholder:(NSString *)placeholder encoding:(BOOL)encoding
{
    NSTextField *entry = [NSTextField textFieldWithString:@""];
    entry.placeholderString = localized(placeholder);
    entry.delegate = self;
    [self field:key title:title kind:Kind::Text encoding:encoding control:entry];
    [self addView:entry];
}

- (void)number:(NSString *)key title:(NSString *)title maximum:(double)maximum step:(double)step
    precision:(int)precision time:(BOOL)time encoding:(BOOL)encoding
{
    NSTextField *entry = [NSTextField textFieldWithString:@""];
    entry.delegate = self;
    if (time)
        entry.toolTip = localized(@"HH:MM:SS.mmm, MM:SS.mmm or seconds");
    CineAdvancedField *field = [self field:key title:title kind:time ? Kind::Time : Kind::Number
        encoding:encoding control:entry];
    field.maximum = maximum;
    field.precision = precision;
    NSStepper *stepper = [[NSStepper alloc] init];
    stepper.minValue = 0;
    stepper.maxValue = maximum;
    stepper.increment = step;
    stepper.valueWraps = NO;
    stepper.target = self;
    stepper.action = @selector(stepperChanged:);
    [stepper setAccessibilityLabel:string(cine::ui::formatText("Adjust {}", {utf8(field.title)}))];
    field.stepper = stepper;
    NSStackView *row = [NSStackView stackViewWithViews:@[entry, stepper]];
    row.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    row.alignment = NSLayoutAttributeCenterY;
    row.spacing = 4;
    [entry setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    [self addView:row];
}

- (void)choice:(NSString *)key title:(NSString *)title choices:(const cine::SettingChoices &)choices
    encoding:(BOOL)encoding
{
    NSPopUpButton *popup = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    popup.target = self;
    popup.action = @selector(controlChanged:);
    for (const auto &[value, label] : choices)
    {
        [popup addItemWithTitle:string(cine::ui::tr(label.c_str()))];
        popup.lastItem.representedObject = string(value);
    }
    [self field:key title:title kind:Kind::Choice encoding:encoding control:popup];
    [self addView:popup];
}

- (void)buildSections
{
    [self beginSection:@"Size & filters"];
    [self choice:@"resolution" title:@"Apply resolution preset" choices:
        {{"", "Choose dimensions…"}, {"3840x2160", "UHD 3840 × 2160"}, {"2560x1440", "QHD 2560 × 1440"},
         {"1920x1080", "Full HD 1920 × 1080"}, {"1280x720", "HD 1280 × 720"}, {"720x576", "PAL 720 × 576"},
         {"720x480", "NTSC 720 × 480"}, {"1080x1920", "Portrait 1080 × 1920"},
         {"1080x1080", "Square 1080 × 1080"}, {"0x0", "Reset dimensions (Auto)"}} encoding:YES];
    [self number:@"width" title:@"Width (px)" maximum:16384 step:2 precision:0 time:NO encoding:YES];
    [self number:@"height" title:@"Height (px)" maximum:16384 step:2 precision:0 time:NO encoding:YES];
    resizeHint = [self addHint:@""];
    [self check:@"squarePixels" title:@"Square pixels (SAR 1:1)" encoding:YES];
    [self number:@"fps" title:@"Frame rate (0 = source)" maximum:240 step:0.001 precision:3 time:NO encoding:YES];
    [self choice:@"frameRateMode" title:@"Frame-rate conversion (requires output FPS)" choices:
        {{"simple","Simple (drop / duplicate)"}, {"interpolate","Interpolated"},
         {"mci","Motion compensated (MCI)"}, {"blend","Blend"}} encoding:YES];
    [self text:@"videoFilter" title:@"Video filters" placeholder:@"e.g. yadif,eq=contrast=1.1" encoding:YES];

    [self beginSection:@"Crop & trim"];
    [self number:@"cropLeft" title:@"Crop left (pixels)" maximum:16384 step:2 precision:0 time:NO encoding:YES];
    [self number:@"cropRight" title:@"Crop right (pixels)" maximum:16384 step:2 precision:0 time:NO encoding:YES];
    [self number:@"cropTop" title:@"Crop top (pixels)" maximum:16384 step:2 precision:0 time:NO encoding:YES];
    [self number:@"cropBottom" title:@"Crop bottom (pixels)" maximum:16384 step:2 precision:0 time:NO encoding:YES];
    queuedCropWarning = [self addHint:@""];
    queuedCropWarning.textColor = NSColor.systemRedColor;
    queuedCropWarning.hidden = YES;
    resetCrop = [NSButton buttonWithTitle:localized(@"Reset crop") target:self action:@selector(resetCrop:)];
    [section addArrangedSubview:resetCrop];
    [self addHint:@"Crop removes edges before resizing. All zeroes keep the full frame. Use Source Range to select a separate time range for each file."];
    [self number:@"start" title:@"Queue default start" maximum:864000 step:0.04 precision:3 time:YES encoding:NO];
    [self number:@"duration" title:@"Queue default duration (0 = to end)" maximum:864000 step:0.04
        precision:3 time:YES encoding:NO];
    [self check:@"cutToShortest" title:@"Limit duration to the shortest selected audio/video source" encoding:NO];

    [self beginSection:@"Metadata"];
    [self text:@"title" title:@"Output title" placeholder:@"Keep source title" encoding:NO];
    [self check:@"copyMetadata" title:@"Copy source metadata" encoding:NO];
    [self check:@"copyChapters" title:@"Copy chapters" encoding:NO];
    [self text:@"author" title:@"Author / artist" placeholder:@"Keep source metadata" encoding:NO];
    [self text:@"performer" title:@"Performer" placeholder:@"Keep source metadata" encoding:NO];
    [self text:@"year" title:@"Year / date" placeholder:@"Keep source metadata" encoding:NO];
    [self text:@"description" title:@"Description" placeholder:@"Keep source metadata" encoding:NO];

    [self beginSection:@"Color"];
    [self choice:@"colorPrimaries" title:@"Color primaries" choices:
        {{"", "Source"}, {"bt709", "BT.709"}, {"bt2020", "BT.2020"}, {"bt470m", "BT.470M"},
         {"bt470bg", "BT.470BG"}, {"smpte170m", "SMPTE 170M"}, {"smpte240m", "SMPTE 240M"},
         {"smpte428", "SMPTE 428"}, {"smpte431", "DCI-P3"}, {"smpte432", "Display P3"}, {"film", "Film"}}
        encoding:YES];
    [self check:@"convertPrimaries" title:@"Convert primaries (otherwise only set tag)" encoding:YES];
    [self choice:@"colorTransfer" title:@"Transfer characteristic" choices:
        {{"", "Source"}, {"bt709", "BT.709"}, {"smpte2084", "PQ / SMPTE 2084"},
         {"arib-std-b67", "HLG / ARIB STD-B67"}, {"bt2020-10", "BT.2020 10-bit"},
         {"bt2020-12", "BT.2020 12-bit"}, {"bt470m", "Gamma 2.2"}, {"bt470bg", "Gamma 2.8"},
         {"smpte170m", "SMPTE 170M"}, {"smpte240m", "SMPTE 240M"}, {"smpte428", "SMPTE 428"},
         {"linear", "Linear"}, {"iec61966-2-1", "sRGB"}, {"iec61966-2-4", "IEC 61966-2-4"},
         {"bt1361e", "BT.1361"}, {"log100", "Log 100"}, {"log316", "Log 316"}} encoding:YES];
    [self check:@"convertTransfer" title:@"Convert transfer (otherwise only set tag)" encoding:YES];
    [self choice:@"colorSpace" title:@"Color matrix" choices:
        {{"", "Source"}, {"bt709", "BT.709"}, {"bt2020nc", "BT.2020 non-constant"},
         {"bt2020c", "BT.2020 constant"}, {"bt470bg", "BT.470BG"}, {"smpte170m", "SMPTE 170M"},
         {"smpte240m", "SMPTE 240M"}, {"smpte2085", "SMPTE 2085"},
         {"chroma-derived-nc", "Chroma-derived non-constant"}, {"chroma-derived-c", "Chroma-derived constant"},
         {"fcc", "FCC"}, {"gbr", "GBR"}, {"ictcp", "ICtCp"}, {"ycgco", "YCgCo"}} encoding:YES];
    [self check:@"convertSpace" title:@"Convert matrix (otherwise only set tag)" encoding:YES];
    [self choice:@"colorRange" title:@"Color range tag" choices:{{"", "Source"}, {"pc", "Full"}, {"tv", "Limited"}}
        encoding:YES];

    [self beginSection:@"HDR mastering"];
    [self addHint:@"Mastering metadata is written to supported containers and encoders. Leave display and light levels unset to preserve source metadata."];
    [self choice:@"masteringPreset" title:@"Mastering display" choices:
        {{"", "Source / custom coordinates below"}, {"display-p3", "Display P3 (D65)"},
         {"dci-p3", "DCI-P3"}, {"bt2020", "BT.2020"}, {"bt709", "BT.709"}} encoding:NO];
    [self number:@"minLuminance" title:@"Minimum luminance (cd/m²)" maximum:10000 step:0.0001
        precision:4 time:NO encoding:NO];
    [self number:@"maxLuminance" title:@"Maximum luminance (cd/m²)" maximum:10000 step:1
        precision:0 time:NO encoding:NO];
    [self number:@"maxContentLight" title:@"MaxCLL (cd/m², 0 = source / custom)" maximum:65535 step:1
        precision:0 time:NO encoding:NO];
    [self number:@"maxFrameLight" title:@"MaxFALL (cd/m², 0 = source / custom)" maximum:65535 step:1
        precision:0 time:NO encoding:NO];
    [self text:@"masteringDisplay" title:@"Custom mastering coordinates"
        placeholder:@"G(13250,34500)B(7500,3000)R(34000,16000)WP(15635,16450)L(10000000,50)" encoding:NO];
    [self text:@"maxCll" title:@"Custom MaxCLL, MaxFALL" placeholder:@"1000,400" encoding:NO];

    [self beginSection:@"Advanced"];
    [self addHint:@"Encoder options (one name=value per line)"];
    NSScrollView *editor = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 0, 240, 110)];
    editor.hasVerticalScroller = YES;
    editor.borderType = NSBezelBorder;
    editor.autohidesScrollers = YES;
    options = [[NSTextView alloc] initWithFrame:editor.bounds];
    options.font = [NSFont monospacedSystemFontOfSize:12 weight:NSFontWeightRegular];
    options.delegate = self;
    options.richText = NO;
    options.automaticQuoteSubstitutionEnabled = NO;
    options.automaticDashSubstitutionEnabled = NO;
    // These are literal encoder arguments, not prose. Match GTK's text
    // editor and keep system substitutions out of the stored values.
    options.automaticTextReplacementEnabled = NO;
    options.automaticSpellingCorrectionEnabled = NO;
    options.automaticLinkDetectionEnabled = NO;
    options.continuousSpellCheckingEnabled = NO;
    options.verticallyResizable = YES;
    options.autoresizingMask = NSViewWidthSizable;
    options.textContainer.widthTracksTextView = YES;
    options.textContainerInset = NSMakeSize(6, 4);
    [options setAccessibilityLabel:localized(@"Encoder options")];
    editor.documentView = options;
    [self addView:editor];
    [editor.heightAnchor constraintEqualToConstant:120].active = YES;
}

- (void)updateSettings:(const cine::EncodingSettings &)settings editable:(BOOL)editable
{
    auto values = settings.values();
    if (initializedModel && settingsEditable == editable && renderedValues == values)
        return;
    initializedModel = true;
    settingsEditable = editable;
    renderedValues = std::move(values);
    const auto choices = cine::encodingChoices(settings);
    configuring = YES;
    for (CineAdvancedField *field in fields)
    {
        const bool applicable = (!field.needsEncoding || choices.encoding) &&
            (![field.key isEqualToString:@"frameRateMode"] || settings.fps > 0);
        if (!applicable && field.control.currentEditor)
            [field.control abortEditing];
        field.control.enabled = editable && applicable;
        field.stepper.enabled = field.control.enabled;
        if ([field.key isEqualToString:@"frameRateMode"])
        {
            NSString *help = choices.encoding && settings.fps <= 0
                ? localized(@"Set an output frame rate above 0 to choose a conversion mode.") : nil;
            field.control.toolTip = help;
            [field.control setAccessibilityHelp:help];
        }
        if (!applicable)
            field.error = nil;
        const auto value = renderedValues.find(utf8(field.key));
        if (value == renderedValues.end())
            continue; // Resolution is a command, not a persisted field.
        NSString *modelValue = string(value->second);
        const bool changed = ![field.modelValue isEqualToString:modelValue];
        field.modelValue = modelValue;
        if (changed)
            field.error = nil;
        switch (field.kind)
        {
            case Kind::Check:
                [(NSButton *)field.control setState:[modelValue isEqualToString:@"1"]
                    ? NSControlStateValueOn : NSControlStateValueOff];
                break;
            case Kind::Choice:
            {
                NSPopUpButton *popup = (NSPopUpButton *)field.control;
                if (changed)
                {
                    NSMenuItem *selected = nil;
                    for (NSMenuItem *item in popup.itemArray)
                        if ([item.representedObject isEqual:modelValue])
                        {
                            selected = item;
                            break;
                        }
                    [popup selectItem:selected];
                }
                break;
            }
            case Kind::Text:
            {
                if ((!applicable || changed) && ![field.control currentEditor])
                    field.control.stringValue = modelValue;
                break;
            }
            case Kind::Number:
            case Kind::Time:
            {
                double numeric = 0;
                if (!readNumber(value->second, numeric))
                    break;
                field.stepper.doubleValue = numeric;
                if ((!applicable || changed) && ![field.control currentEditor])
                    field.control.stringValue = string(field.kind == Kind::Time
                        ? cine::timecode(numeric) : displayNumber(numeric, field.precision));
                break;
            }
        }
    }
    resizeHint.stringValue = choices.encoding ? string(cine::resizeSettingsSummary(settings)) : @"";
    resizeHint.hidden = !choices.encoding;
    resetCrop.hidden = !settings.hasCrop();
    resetCrop.enabled = editable && choices.encoding && settings.hasCrop();
    options.editable = editable && choices.encoding;
    if (!choices.encoding)
        optionsError = nil;
    NSString *nextOptions = string(settings.videoOptions);
    const bool optionsChanged = ![optionModelValue isEqualToString:nextOptions];
    optionModelValue = nextOptions;
    if (optionsChanged)
        optionsError = nil;
    if ((optionsChanged || !choices.encoding) && ![options.string isEqualToString:nextOptions])
        options.string = nextOptions;
    configuring = NO;
    [self refreshValidation];
}

- (CineAdvancedField *)fieldForControl:(NSControl *)control
{
    if (!control)
        return nil;
    for (CineAdvancedField *field in fields)
        if (field.control == control || field.stepper == control)
            return field;
    return nil;
}

- (void)publish:(NSDictionary<NSString *, NSString *> *)values
{
    if (self.changeValuesHandler)
        self.changeValuesHandler(values);
    else if (self.changeHandler)
        for (NSString *key in values)
            self.changeHandler(key, values[key]);
}

- (void)controlChanged:(NSControl *)sender
{
    CineAdvancedField *field = [self fieldForControl:sender];
    if (configuring || !settingsEditable || !field || !field.control.enabled)
        return;
    if (field.kind == Kind::Check)
    {
        NSString *value = ((NSButton *)sender).state == NSControlStateValueOn ? @"1" : @"0";
        if (![field.modelValue isEqualToString:value])
            [self publish:@{field.key: value}];
    }
    else if (field.kind == Kind::Choice)
    {
        NSPopUpButton *popup = (NSPopUpButton *)sender;
        NSString *value = popup.selectedItem.representedObject;
        if ([field.key isEqualToString:@"resolution"])
        {
            NSArray<NSString *> *dimensions = [value componentsSeparatedByString:@"x"];
            [popup selectItemAtIndex:0];
            if (dimensions.count == 2)
            {
                NSDictionary<NSString *, NSString *> *size = @{@"width": dimensions[0], @"height": dimensions[1]};
                // A preset replaces invalid drafts too, even if its size
                // already matches the last valid model values.
                configuring = YES;
                for (CineAdvancedField *dimension in fields)
                    if (NSString *replacement = size[dimension.key])
                    {
                        [dimension.control abortEditing];
                        dimension.error = nil;
                        dimension.control.stringValue = replacement;
                        dimension.stepper.integerValue = replacement.integerValue;
                    }
                configuring = NO;
                [self publish:size];
                [self refreshValidation];
            }
        }
        else if (value && ![field.modelValue isEqualToString:value])
            [self publish:@{field.key: value}];
    }
}

- (void)stepperChanged:(NSStepper *)sender
{
    CineAdvancedField *field = [self fieldForControl:sender];
    if (configuring || !settingsEditable || !field || !field.control.enabled)
        return;
    const double amount = sender.doubleValue;
    if (field.control.currentEditor)
    {
        // Some AppKit stepper clicks leave the text field editing.
        // Retire that editor before writing the explicit new value.
        configuring = YES;
        [field.control abortEditing];
        configuring = NO;
    }
    field.error = nil;
    field.control.stringValue = string(field.kind == Kind::Time
        ? cine::timecode(amount) : displayNumber(amount, field.precision));
    NSString *value = string(serialize(amount));
    double previous = 0;
    if (!readNumber(utf8(field.modelValue), previous) || previous != amount)
        [self publish:@{field.key: value}];
    [self refreshValidation];
}

- (BOOL)commitField:(CineAdvancedField *)field
{
    if (configuring || !settingsEditable || !field || !field.control.enabled)
        return YES;
    NSString *value = field.control.stringValue;
    if (hasEmbeddedNul(value))
    {
        field.error = [NSString stringWithFormat:@"%@ — remove the invalid character.", field.title];
        [self refreshValidation];
        return NO;
    }
    if (field.kind == Kind::Time || field.kind == Kind::Number)
    {
        // Do not round a loaded/preset value merely because the GTK-precision
        // display format was opened and closed without changing the text.
        double stored = 0;
        const bool unchangedDisplay = readNumber(utf8(field.modelValue), stored) &&
            [value isEqualToString:string(field.kind == Kind::Time ? cine::timecode(stored) :
                displayNumber(stored, field.precision))];
        if (unchangedDisplay)
            value = field.modelValue;
        else
        {
            double parsed = 0;
            if (!readBounded(utf8(value), field.kind == Kind::Time, field.precision == 0,
                    field.maximum, parsed))
            {
                NSString *upper = string(field.kind == Kind::Time ? cine::timecode(field.maximum)
                    : serialize(field.maximum));
                field.error = [NSString stringWithFormat:@"%@ — enter a value from 0 to %@.", field.title, upper];
                [self refreshValidation];
                return NO;
            }
            value = string(serialize(parsed));
        }
    }
    field.error = nil;
    if (![field.modelValue isEqualToString:value])
        [self publish:@{field.key: value}];
    [self refreshValidation];
    return YES;
}

- (void)controlTextDidEndEditing:(NSNotification *)note
{
    CineAdvancedField *field = [self fieldForControl:note.object];
    if (field && !configuring && [note.userInfo[@"NSTextMovement"] integerValue] == NSCancelTextMovement)
    {
        NSString *value = field.modelValue ?: @"";
        double number = 0;
        if ((field.kind == Kind::Time || field.kind == Kind::Number) && readNumber(utf8(value), number))
            value = string(field.kind == Kind::Time ? cine::timecode(number) : displayNumber(number, field.precision));
        field.control.stringValue = value;
        field.error = nil;
        [self refreshValidation];
        return;
    }
    [self commitField:field];
}

- (void)validateOptions
{
    optionsError = invalidEncoderOptionRange(options.string).location == NSNotFound ? nil :
        localized(@"Use name=value for each advanced encoder option");
    [self refreshValidation];
}

- (BOOL)commitOptions
{
    if (configuring || !settingsEditable || !options.editable)
        return YES;
    [self validateOptions];
    if (optionsError)
        return NO;
    if (![optionModelValue isEqualToString:options.string])
        [self publish:@{@"videoOptions": options.string}];
    return YES;
}

- (void)textDidChange:(NSNotification *)note
{
    if (note.object == options && !configuring && options.editable)
        [self validateOptions];
}

- (void)textDidEndEditing:(NSNotification *)note
{
    if (note.object == options)
        [self commitOptions];
}

- (CineAdvancedField *)firstInvalidField
{
    for (CineAdvancedField *field in fields)
        if (field.error.length && field.control.enabled)
            return field;
    return nil;
}

- (CineAdvancedField *)invalidMasteringField
{
    const auto preset = renderedValues.find("masteringPreset");
    const auto minimum = renderedValues.find("minLuminance");
    const auto maximum = renderedValues.find("maxLuminance");
    double low = 0, high = 0;
    if (!settingsEditable || preset == renderedValues.end() || preset->second.empty() ||
        minimum == renderedValues.end() || maximum == renderedValues.end() ||
        !readNumber(minimum->second, low) || !readNumber(maximum->second, high) || low <= high)
        return nil;
    for (CineAdvancedField *field in fields)
        if ([field.key isEqualToString:@"minLuminance"] && field.control.enabled)
            return field;
    return nil;
}

- (void)refreshValidation
{
    CineAdvancedField *field = [self firstInvalidField];
    [options setAccessibilityHelp:(options.editable ? optionsError : nil) ?: localized(@"Enter one name=value pair per line.")];
    NSString *masteringError = [self invalidMasteringField]
        ? localized(@"Minimum mastering luminance exceeds maximum luminance") : nil;
    validation.stringValue = field.error ?: masteringError ?: (options.editable ? optionsError : nil) ?: @"";
    validation.toolTip = validation.stringValue.length ? validation.stringValue : nil;
    [validation setAccessibilityHelp:validation.toolTip];
    validation.hidden = !validation.stringValue.length;
    emptyValidationHeight.active = validation.hidden;
}

- (void)discardEdits
{
    configuring = YES;
    for (CineAdvancedField *field in fields)
    {
        if ([field.control currentEditor])
            [field.control abortEditing];
        field.modelValue = nil;
        field.error = nil;
    }
    if (root.window.firstResponder == options)
        [root.window makeFirstResponder:nil];
    optionModelValue = nil;
    optionsError = nil;
    initializedModel = false;
    configuring = NO;
    [self refreshValidation];
}

- (BOOL)commitEdits
{
    if (!settingsEditable)
        return YES;
    NSWindow *window = root.window;
    NSResponder *first = window.firstResponder;
    bool ownsEditor = first == options;
    if (!ownsEditor && first)
        for (CineAdvancedField *field in fields)
            if ([field.control currentEditor] == first)
            {
                ownsEditor = true;
                break;
            }
    if (ownsEditor && ![window makeFirstResponder:nil])
        return NO;
    if (CineAdvancedField *field = [self firstInvalidField] ?: [self invalidMasteringField])
    {
        if (self.requestCategoryHandler)
            self.requestCategoryHandler(field.category);
        [self showCategoryAtIndex:field.category];
        [root layoutSubtreeIfNeeded];
        [field.control scrollRectToVisible:field.control.bounds];
        // The advanced tab may not have had a window until the reveal.
        if ([field.control.window makeFirstResponder:field.control] && [field.control isKindOfClass:NSTextField.class])
            [(NSTextField *)field.control selectText:nil];
        return NO;
    }
    if (optionsError && options.editable)
    {
        if (self.requestCategoryHandler)
            self.requestCategoryHandler(5);
        [self showCategoryAtIndex:5];
        [root layoutSubtreeIfNeeded];
        const NSRange invalid = invalidEncoderOptionRange(options.string);
        if ([options.window makeFirstResponder:options] && invalid.location != NSNotFound)
        {
            [options setSelectedRange:invalid];
            [options scrollRangeToVisible:invalid];
        }
        return NO;
    }
    return YES;
}

- (void)setQueuedCropWarning:(NSString *)message
{
    queuedCropWarning.stringValue = message;
    queuedCropWarning.toolTip = message;
    queuedCropWarning.hidden = !message.length;
}

- (void)resetCrop:(id)sender
{
    if (!settingsEditable || !resetCrop.enabled)
        return;
    const NSArray<NSString *> *keys = @[@"cropLeft", @"cropRight", @"cropTop", @"cropBottom"];
    // End any crop field editor before setting all four values, so it
    // cannot publish its old draft when focus returns to Crop Left.
    const bool wasConfiguring = configuring;
    configuring = true;
    for (CineAdvancedField *field in fields)
        if ([keys containsObject:field.key] && field.control.currentEditor)
            [field.control abortEditing];
    configuring = wasConfiguring;
    for (CineAdvancedField *field in fields)
        if ([keys containsObject:field.key])
        {
            field.error = nil;
            field.control.stringValue = @"0";
        }
    [self publish:@{@"cropLeft": @"0", @"cropRight": @"0", @"cropTop": @"0", @"cropBottom": @"0"}];
    [self refreshValidation];
    [self focusCrop];
}
@end
