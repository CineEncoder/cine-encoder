// SPDX-License-Identifier: GPL-3.0-or-later
#import "BasicExportSettings.h"

#include "DisplayUTF8.h"
#include "core/encoding_choices.h"
#include "core/queue.h"
#include "queue_feedback.h"

@interface ExportScrollDocument : NSView
@end
@implementation ExportScrollDocument
- (BOOL)isFlipped { return YES; }
@end

namespace
{
NSString *text(const std::string &value)
{
    return [NSString stringWithUTF8String:value.c_str()] ?: @"";
}

NSTextField *caption(NSString *value)
{
    NSTextField *label = [NSTextField wrappingLabelWithString:value];
    label.font = [NSFont systemFontOfSize:NSFont.smallSystemFontSize];
    label.textColor = NSColor.secondaryLabelColor;
    [label setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    return label;
}

NSStackView *stack(NSArray<NSView *> *views)
{
    NSStackView *result = [NSStackView stackViewWithViews:views];
    result.orientation = NSUserInterfaceLayoutOrientationVertical;
    result.alignment = NSLayoutAttributeLeading;
    result.spacing = 5;
    return result;
}

void pinColumn(NSStackView *form, NSView *field)
{
    [form addArrangedSubview:field];
    [field.widthAnchor constraintEqualToAnchor:form.widthAnchor].active = YES;
}

NSScrollView *wrap(NSStackView *form)
{
    NSScrollView *scroll = [[NSScrollView alloc] init];
    scroll.hasVerticalScroller = YES;
    scroll.autohidesScrollers = YES;
    scroll.drawsBackground = NO;
    // An explicitly flipped container makes each section start at the top.
    NSView *document = [[ExportScrollDocument alloc] init];
    scroll.documentView = document;
    document.translatesAutoresizingMaskIntoConstraints = NO;
    form.translatesAutoresizingMaskIntoConstraints = NO;
    [document addSubview:form];
    [NSLayoutConstraint activateConstraints:@[
        [document.leadingAnchor constraintEqualToAnchor:scroll.contentView.leadingAnchor],
        [document.topAnchor constraintEqualToAnchor:scroll.contentView.topAnchor],
        [document.widthAnchor constraintEqualToAnchor:scroll.contentView.widthAnchor],
        [form.leadingAnchor constraintEqualToAnchor:document.leadingAnchor constant:2],
        [form.trailingAnchor constraintEqualToAnchor:document.trailingAnchor constant:-6],
        [form.topAnchor constraintEqualToAnchor:document.topAnchor constant:3],
        [form.bottomAnchor constraintEqualToAnchor:document.bottomAnchor constant:-6]
    ]];
    return scroll;
}
}

@interface BasicExportSettings () <NSTextFieldDelegate>
@end

@implementation BasicExportSettings
{
    NSDictionary<NSString *, NSString *> *audioFieldValues;
    NSTabView *pages;
    NSMutableDictionary<NSString *, NSControl *> *fields;
    NSMutableDictionary<NSString *, NSView *> *fieldRows;
    NSMutableDictionary<NSString *, NSTextField *> *titles;
    NSTextField *audioWarning;
    NSTextField *subtitleWarning;
    NSTextField *audioProcessingWarning;
    NSButton *audioContainerLink;
    NSButton *subtitleContainerLink;
    NSTextField *codecWarning;
    NSButton *resetAudio;
    BOOL syncing;
}

- (instancetype)init
{
    self = [super init];
    if (!self)
        return nil;
    fields = [[NSMutableDictionary alloc] init];
    fieldRows = [[NSMutableDictionary alloc] init];
    titles = [[NSMutableDictionary alloc] init];
    pages = [[NSTabView alloc] init];
    pages.tabViewType = NSNoTabsNoBorder;
    [pages addTabViewItem:[self videoPage]];
    [pages addTabViewItem:[self ratePage]];
    [pages addTabViewItem:[self audioPage]];
    return self;
}

- (NSView *)view { return pages; }

- (NSTabViewItem *)page:(NSString *)title form:(NSStackView *)form
{
    NSTabViewItem *item = [[NSTabViewItem alloc] initWithIdentifier:title];
    item.label = title;
    item.view = wrap(form);
    return item;
}

- (void)addField:(NSControl *)control key:(NSString *)key title:(NSString *)title form:(NSStackView *)form
{
    fields[key] = control;
    control.identifier = key;
    control.target = self;
    control.action = @selector(valueChanged:);
    title = text(cine::ui::tr(title.UTF8String));
    [control setAccessibilityLabel:title];
    [control setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    if ([control isKindOfClass:NSButton.class] && ![control isKindOfClass:NSPopUpButton.class])
    {
        ((NSButton *)control).title = title;
        fieldRows[key] = control;
        pinColumn(form, control);
        return;
    }
    NSTextField *name = caption(title);
    titles[key] = name;
    NSStackView *row = stack(@[name, control]);
    fieldRows[key] = row;
    pinColumn(form, row);
    [name.widthAnchor constraintEqualToAnchor:row.widthAnchor].active = YES;
    [control.widthAnchor constraintEqualToAnchor:row.widthAnchor].active = YES;
}

- (void)addChoice:(NSString *)key title:(NSString *)title form:(NSStackView *)form
{
    NSPopUpButton *popup = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    popup.menu.autoenablesItems = NO;
    [self addField:popup key:key title:title form:form];
}

- (void)addSwitch:(NSString *)key title:(NSString *)title form:(NSStackView *)form
{
    NSButton *check = [NSButton checkboxWithTitle:title target:self action:@selector(valueChanged:)];
    [self addField:check key:key title:title form:form];
}

- (void)addNumber:(NSString *)key title:(NSString *)title maximum:(NSInteger)maximum form:(NSStackView *)form
{
    NSTextField *field = [[NSTextField alloc] init];
    NSNumberFormatter *number = [[NSNumberFormatter alloc] init];
    number.numberStyle = NSNumberFormatterDecimalStyle;
    number.usesGroupingSeparator = NO;
    number.allowsFloats = NO;
    number.minimum = @0;
    number.maximum = @(maximum);
    field.formatter = number;
    field.delegate = self;
    [self addField:field key:key title:title form:form];
}

- (NSTabViewItem *)videoPage
{
    NSStackView *form = stack(@[]);
    [self addChoice:@"codec" title:@"Video codec" form:form];
    [self addChoice:@"container" title:@"Container" form:form];
    [self addChoice:@"speed" title:@"Encoder preset" form:form];
    [self addChoice:@"profile" title:@"Profile" form:form];
    [self addChoice:@"level" title:@"Level" form:form];
    [self addChoice:@"pixelFormat" title:@"Pixel format" form:form];
    codecWarning = caption(@"");
    codecWarning.textColor = NSColor.systemRedColor;
    pinColumn(form, codecWarning);
    return [self page:@"Video" form:form];
}

- (NSTabViewItem *)ratePage
{
    NSStackView *form = stack(@[]);
    [self addChoice:@"rateMode" title:@"Rate control mode" form:form];
    [self addSwitch:@"twoPass" title:@"Two passes" form:form];
    fields[@"twoPass"].toolTip = text(cine::ui::tr("Two passes (Average bitrate with software H.264, H.265 or VP9)"));
    [self addSwitch:@"nvencMultipass" title:@"NVENC multipass" form:form];
    fields[@"nvencMultipass"].toolTip = text(cine::ui::tr("NVENC full-resolution multipass"));
    [self addChoice:@"quality" title:@"Quality / quantizer" form:form];
    [self addChoice:@"bitrate" title:@"Target video bitrate (Mbit/s)" form:form];
    [self addChoice:@"minRate" title:@"Minimum bitrate (Mbit/s)" form:form];
    [self addChoice:@"maxRate" title:@"Maximum bitrate (Mbit/s)" form:form];
    [self addChoice:@"bufferSize" title:@"Rate-control buffer (Mbit)" form:form];
    return [self page:@"Rate control" form:form];
}

- (NSTabViewItem *)audioPage
{
    NSStackView *form = stack(@[]);
    [self addChoice:@"audio" title:@"Audio" form:form];
    [self addNumber:@"audioBitrate" title:@"Audio bitrate (kbit/s)" maximum:6144 form:form];
    [self addNumber:@"sampleRate" title:@"Sample rate (Hz, 0: source)" maximum:384000 form:form];
    [self addNumber:@"channels" title:@"Channels (0: source)" maximum:32 form:form];
    NSTextField *filter = [[NSTextField alloc] init];
    filter.delegate = self;
    filter.placeholderString = @"e.g. loudnorm";
    [self addField:filter key:@"audioFilter" title:@"Audio filters" form:form];
    audioWarning = caption(@"");
    audioProcessingWarning = caption(@"");
    subtitleWarning = caption(@"");
    for (NSTextField *warning in @[audioWarning, audioProcessingWarning, subtitleWarning])
        warning.textColor = NSColor.systemRedColor;
    NSString *chooseContainerTitle = text(cine::ui::tr("Choose container"));
    audioContainerLink = [NSButton buttonWithTitle:chooseContainerTitle target:self action:@selector(chooseContainer:)];
    subtitleContainerLink = [NSButton buttonWithTitle:chooseContainerTitle target:self action:@selector(chooseContainer:)];
    [audioContainerLink setAccessibilityLabel:text(cine::ui::tr("Choose container for audio"))];
    [subtitleContainerLink setAccessibilityLabel:text(cine::ui::tr("Choose container for subtitles"))];
    pinColumn(form, audioWarning);
    pinColumn(form, audioContainerLink);
    pinColumn(form, audioProcessingWarning);
    resetAudio = [NSButton buttonWithTitle:text(cine::ui::tr("Reset audio processing")) target:self action:@selector(resetAudio:)];
    pinColumn(form, resetAudio);
    [self addChoice:@"subtitle" title:@"Subtitles" form:form];
    pinColumn(form, subtitleWarning);
    pinColumn(form, subtitleContainerLink);
    pinColumn(form, caption(text(cine::ui::tr("Select tracks and edit their language and title in Source."))));
    return [self page:@"Audio & subtitles" form:form];
}

- (void)showCategoryAtIndex:(NSInteger)index
{
    if (index >= 0 && index < pages.numberOfTabViewItems)
        [pages selectTabViewItemAtIndex:index];
}

- (BOOL)focusField:(NSString *)key
{
    NSControl *field = fields[key];
    if (!field.enabled || !field.window)
        return NO;
    [pages layoutSubtreeIfNeeded];
    [field scrollRectToVisible:field.bounds];
    return [field.window makeFirstResponder:field];
}

- (BOOL)commitEdits
{
    NSWindow *window = pages.window;
    NSResponder *responder = window.firstResponder;
    for (NSControl *field in fields.allValues)
        if (responder && field.currentEditor == responder)
            return [window makeFirstResponder:nil];
    return YES;
}

- (void)valueChanged:(NSControl *)sender
{
    if (syncing || !sender.enabled || !self.changeValuesHandler)
        return;
    NSString *key = sender.identifier;
    if (!key)
        return;
    NSString *value = nil;
    if ([sender isKindOfClass:NSPopUpButton.class])
    {
        NSMenuItem *item = ((NSPopUpButton *)sender).selectedItem;
        if (item.enabled)
            value = item.representedObject;
    }
    else if ([sender isKindOfClass:NSButton.class])
        value = ((NSButton *)sender).state == NSControlStateValueOn ? @"1" : @"0";
    else if (sender.formatter)
    {
        if ([sender.objectValue isKindOfClass:NSNumber.class])
            value = [sender.objectValue stringValue];
    }
    else
        value = sender.stringValue;
    if (value && ![audioFieldValues[key] isEqualToString:value])
        self.changeValuesHandler(@{key: value});
}

- (void)controlTextDidEndEditing:(NSNotification *)notification
{
    NSTextField *field = notification.object;
    NSString *saved = field.identifier ? audioFieldValues[field.identifier] : nil;
    if (saved && [notification.userInfo[@"NSTextMovement"] integerValue] == NSCancelTextMovement)
    {
        if (field.formatter)
            field.integerValue = saved.integerValue;
        else
            field.stringValue = saved;
        return;
    }
    [self valueChanged:field];
}

- (void)chooseContainer:(NSButton *)sender
{
    if (sender.enabled && !sender.hidden && self.chooseContainerHandler)
        self.chooseContainerHandler();
}

- (void)resetAudio:(id)sender
{
    if (!resetAudio.enabled || !self.changeValuesHandler)
        return;
    const BOOL wasSyncing = syncing;
    syncing = YES;
    for (NSString *key in @[@"audioFilter", @"sampleRate", @"channels"])
        if (fields[key].currentEditor)
            [fields[key] abortEditing];
    syncing = wasSyncing;
    self.changeValuesHandler(@{@"audioFilter": @"", @"sampleRate": @"0", @"channels": @"0"});
    [self focusField:@"audio"];
}

- (void)populate:(NSString *)key options:(const cine::SettingChoices &)options selected:(const std::string &)value
    enabled:(BOOL)enabled disabled:(NSDictionary<NSString *, NSString *> *)disabled
{
    NSPopUpButton *popup = (NSPopUpButton *)fields[key];
    bool same = popup.numberOfItems == static_cast<NSInteger>(options.size());
    for (NSUInteger index = 0; same && index < options.size(); ++index)
    {
        NSMenuItem *existing = [popup itemAtIndex:index];
        const auto &[idValue, title] = options[index];
        same = [existing.title isEqualToString:text(title)] &&
            [existing.representedObject isEqual:text(idValue)] &&
            existing.enabled == (disabled[text(idValue)] == nil);
    }
    if (!same)
    {
        [popup removeAllItems];
        for (const auto &[idValue, title] : options)
        {
            NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:text(title) action:nil keyEquivalent:@""];
            item.representedObject = text(idValue);
            item.enabled = disabled[item.representedObject] == nil;
            [popup.menu addItem:item];
        }
    }
    if (disabled)
        for (NSMenuItem *item in popup.itemArray)
            item.toolTip = disabled[item.representedObject];
    const NSInteger index = [popup.menu indexOfItemWithRepresentedObject:text(value)];
    if (popup.indexOfSelectedItem != index)
        [popup selectItem:index >= 0 ? [popup itemAtIndex:index] : nil];
    popup.enabled = enabled && options.size() > 1;
}

- (void)updateSettings:(const cine::EncodingSettings &)settings
    entry:(const cine::QueueEntry *)entry editable:(BOOL)editable
{
    syncing = YES;
    const auto choices = cine::encodingChoices(settings);
    const auto values = settings.values();
    audioFieldValues = @{@"audioBitrate": text(values.at("audioBitrate")),
        @"sampleRate": text(values.at("sampleRate")), @"channels": text(values.at("channels")),
        @"audioFilter": text(values.at("audioFilter"))};
    for (const auto &[key, options] : choices.options)
        if (fields[text(key)])
            [self populate:text(key) options:options selected:values.at(key) enabled:editable disabled:nil];

    cine::SettingChoices codecs;
    NSMutableDictionary<NSString *, NSString *> *unavailable = [NSMutableDictionary dictionary];
    for (std::size_t i = 0; i < cine::codecs().size(); ++i)
    {
        if (!cine::isVideoCodecPreset(static_cast<int>(i)))
            continue;
        const auto reason = cine::codecUnavailableReason(static_cast<int>(i));
        const auto idValue = std::to_string(i);
        codecs.emplace_back(idValue, cine::codecs()[i].name + (reason.empty() ? "" : " (unavailable)"));
        if (!reason.empty())
            unavailable[text(idValue)] = CineDisplayUTF8(reason);
    }
    [self populate:@"codec" options:codecs selected:values.at("codec") enabled:editable disabled:unavailable];
    [self populate:@"audio" options:cine::audioCodecChoices() selected:settings.audio enabled:editable disabled:nil];
    [self populate:@"subtitle" options:cine::subtitleCodecChoices() selected:settings.subtitle enabled:editable disabled:nil];

    for (NSString *key in @[@"codec", @"profile", @"level", @"pixelFormat", @"speed", @"subtitle"])
        fieldRows[key].hidden = settings.audioOnly();
    fieldRows[@"quality"].hidden = !choices.quality;
    fieldRows[@"bitrate"].hidden = !choices.bitrate;
    fieldRows[@"minRate"].hidden = !choices.minimumRate;
    fieldRows[@"maxRate"].hidden = !choices.maximumRate;
    fieldRows[@"bufferSize"].hidden = !choices.buffer;
    titles[@"quality"].stringValue = text(cine::ui::tr(choices.qualityLabel));
    titles[@"bitrate"].stringValue = text(cine::ui::tr(choices.bitrateLabel));
    [fields[@"quality"] setAccessibilityLabel:titles[@"quality"].stringValue];
    [fields[@"bitrate"] setAccessibilityLabel:titles[@"bitrate"].stringValue];

    NSButton *twoPass = (NSButton *)fields[@"twoPass"];
    twoPass.enabled = editable && choices.twoPass;
    twoPass.state = settings.twoPass ? NSControlStateValueOn : NSControlStateValueOff;
    NSButton *nvenc = (NSButton *)fields[@"nvencMultipass"];
    nvenc.enabled = editable && choices.nvencMultipass;
    nvenc.state = settings.nvencMultipass ? NSControlStateValueOn : NSControlStateValueOff;
    const bool audioIncluded = settings.audio != "none";
    for (NSString *key in @[@"audioBitrate", @"sampleRate", @"channels", @"audioFilter"])
    {
        NSControl *field = fields[key];
        const bool visible = [key isEqualToString:@"audioBitrate"] ? settings.usesAudioBitrate() : audioIncluded;
        fieldRows[key].hidden = !visible;
        field.enabled = editable && visible;
        if (field.currentEditor)
            continue;
        const auto &value = values.at(key.UTF8String);
        if (field.formatter)
            field.integerValue = text(value).integerValue;
        else
            field.stringValue = text(value);
    }
    const auto unavailableReason = settings.audioOnly() && cine::isVideoCodecPreset(settings.codec)
        ? std::string{} : cine::codecUnavailableReason(settings.codec);
    if (!unavailableReason.empty())
        codecWarning.stringValue = CineDisplayUTF8(unavailableReason);
    else if (settings.audioOnly())
        codecWarning.stringValue = text(cine::ui::tr("This container exports audio only."));
    else if (cine::codecs().at(settings.codec).video.mode == cine::Job::StreamMode::Copy)
        codecWarning.stringValue = text(cine::ui::tr(
            "Video stream copy preserves source quality and bitrate. Choose a video encoder to adjust these or resize."));
    else
        codecWarning.stringValue = @"";
    codecWarning.textColor = unavailableReason.empty() ? NSColor.secondaryLabelColor : NSColor.systemRedColor;
    codecWarning.hidden = !codecWarning.stringValue.length;
    fields[@"codec"].toolTip = unavailableReason.empty() ? nil : codecWarning.stringValue;
    [fields[@"codec"] setAccessibilityHelp:fields[@"codec"].toolTip];
    resetAudio.hidden = !settings.audioCopyConflictsWithProcessing();
    resetAudio.enabled = editable && !resetAudio.hidden;
    audioProcessingWarning.stringValue = resetAudio.hidden ? @"" : text(cine::audioCopyProcessingHint);
    audioProcessingWarning.hidden = resetAudio.hidden;
    const auto audio = entry ? cine::audioContainerHint(*entry, settings) : std::string{};
    const auto subtitle = entry ? cine::subtitleContainerHint(*entry, settings) : std::string{};
    const auto showWarning = [&](NSTextField *label, NSButton *link, const std::string &message) {
        label.stringValue = message.empty() ? @"" : CineDisplayUTF8("For " +
            std::filesystem::u8path(entry->path).filename().u8string() + "\n" + message);
        label.toolTip = label.stringValue;
        [label setAccessibilityHelp:message.empty() ? nil : label.stringValue];
        label.hidden = message.empty();
        link.hidden = message.empty();
        link.enabled = editable && !message.empty() && fields[@"container"].enabled;
        link.toolTip = message.empty() ? nil : label.stringValue;
        [link setAccessibilityHelp:link.toolTip];
    };
    showWarning(audioWarning, audioContainerLink, audio);
    showWarning(subtitleWarning, subtitleContainerLink, subtitle);
    syncing = NO;
}
@end
