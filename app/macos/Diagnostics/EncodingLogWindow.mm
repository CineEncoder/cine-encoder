// SPDX-License-Identifier: GPL-3.0-or-later
#import "EncodingLogWindow.h"
#include "LogLineBoundaries.h"
#include "localization.h"

#include <algorithm>

namespace
{
NSString *localized(const char *key)
{
    return [NSString stringWithUTF8String:cine::ui::tr(key)];
}

bool finishesLogLine(NSString *text, NSUInteger index)
{
    const auto c = [text characterAtIndex:index];
    return cine::macos::finishesLogLine(c,
        c == '\r' && index + 1 < text.length ? [text characterAtIndex:index + 1] : 0);
}

bool startsLogDelimiter(NSString *text, NSUInteger index)
{
    const auto c = [text characterAtIndex:index];
    return cine::macos::startsLogDelimiter(c,
        c == '\n' && index ? [text characterAtIndex:index - 1] : 0);
}
}

@interface CineLogEmptyLabel : NSTextField
@end

@implementation CineLogEmptyLabel
- (NSView *)hitTest:(NSPoint)point { return nil; }
@end

@implementation EncodingLogWindow
{
    NSMutableString *log;
    NSWindow *window;
    NSView *contentView;
    NSTextView *view;
    NSButton *copyLog;
    NSButton *latestLog;
    NSTextField *copyStatus;
    NSTextField *emptyLog;
    BOOL renderedLog;
    BOOL needsRender;
    BOOL receivedWhileHidden;
    NSUInteger trimmedSinceRender;
    NSUInteger logLines;
}

- (instancetype)init
{
    self = [super init];
    if (self)
    {
        log = [[NSMutableString alloc] init];
        logLines = 1;
        needsRender = YES;
    }
    return self;
}

- (void)appendMessages:(NSString *)messages
{
    if (!messages.length)
        return;
    const NSUInteger oldLength = log.length;
    [log appendString:messages];
    if (![messages hasSuffix:@"\n"])
        [log appendString:@"\n"];
    copyStatus.stringValue = @"";
    for (NSUInteger i = oldLength; i < log.length; ++i)
        logLines += finishesLogLine(log, i);
    NSUInteger removed = 0;
    if (logLines > 2500)
    {
        NSUInteger drop = logLines - 2000;
        while (drop)
            if (finishesLogLine(log, removed++))
                --drop;
        logLines = 2000;
    }
    constexpr NSUInteger maxLogLength = 1024 * 1024;
    if (log.length - removed > maxLogLength)
    {
        const auto cutoff = log.length - maxLogLength;
        // Keep whole records unless this single line is itself unusually long.
        const auto limit = cutoff + std::min<NSUInteger>(4096, log.length - cutoff);
        const auto boundary = cine::macos::firstLogDelimiter(cutoff, limit,
            [history = log](std::size_t index) { return finishesLogLine(history, index); });
        const auto cutoffEnd = boundary < limit ? boundary + 1 :
            NSMaxRange([log rangeOfComposedCharacterSequenceAtIndex:cutoff]);
        for (NSUInteger i = removed; i < cutoffEnd; ++i)
            logLines -= finishesLogLine(log, i);
        removed = cutoffEnd;
    }
    if (removed)
    {
        [log deleteCharactersInRange:NSMakeRange(0, removed)];
        // Once all previously rendered text has been discarded, we only
        // need to remember that there is no prefix left to reuse.
        const NSUInteger renderLimit = view.textStorage.length + 1;
        if (trimmedSinceRender < renderLimit)
            trimmedSinceRender += std::min(removed, renderLimit - trimmedSinceRender);
    }
    needsRender = YES;
    if (![self isLogVisible])
        receivedWhileHidden = YES;
    [self refreshIfVisible];
}

- (BOOL)isLogVisible
{
    return view.window.visible && !view.window.miniaturized && ![view isHiddenOrHasHiddenAncestor];
}

- (void)refreshIfVisible
{
    if ([self isLogVisible])
        [self updateView];
}

- (void)updateView
{
    if (!view || !needsRender)
        return;
    needsRender = NO;
    NSScrollView *scroll = view.enclosingScrollView;
    const NSPoint previousOrigin = scroll.contentView.bounds.origin;
    const NSRange previousSelection = renderedLog ? view.selectedRange : NSMakeRange(NSNotFound, 0);
    // Like GTK, only follow when the reader is at the bottom, not merely nearby.
    const bool followsLatest = !receivedWhileHidden && !previousSelection.length &&
        NSMaxY(scroll.documentVisibleRect) >= NSMaxY(view.bounds) - 1;
    receivedWhileHidden = NO;
    NSLayoutManager *layout = view.layoutManager;
    NSTextContainer *container = view.textContainer;
    const NSPoint textOrigin = view.textContainerOrigin;
    NSUInteger anchor = NSNotFound;
    CGFloat offsetInLine = 0;
    if (renderedLog && trimmedSinceRender && !followsLatest &&
        layout && container && layout.numberOfGlyphs)
    {
        const NSPoint point = NSMakePoint(0, std::max<CGFloat>(0, previousOrigin.y - textOrigin.y));
        const NSUInteger glyph = [layout glyphIndexForPoint:point inTextContainer:container];
        if (glyph < layout.numberOfGlyphs)
        {
            anchor = [layout characterIndexForGlyphAtIndex:glyph];
            offsetInLine = point.y - NSMinY([layout lineFragmentRectForGlyphAtIndex:glyph effectiveRange:nullptr]);
        }
    }
    // Keep the laid-out prefix intact when new FFmpeg messages arrive.
    NSTextStorage *storage = view.textStorage;
    const NSUInteger previousLength = storage.length;
    if (renderedLog && log.length && trimmedSinceRender <= previousLength &&
        previousLength - trimmedSinceRender <= log.length)
    {
        const NSUInteger retained = previousLength - trimmedSinceRender;
        if (trimmedSinceRender || retained < log.length)
        {
            [storage beginEditing];
            if (trimmedSinceRender)
                [storage deleteCharactersInRange:NSMakeRange(0, trimmedSinceRender)];
            if (retained < log.length)
                [storage replaceCharactersInRange:NSMakeRange(retained, 0)
                    withString:[log substringFromIndex:retained]];
            [storage endEditing];
        }
    }
    else
        view.string = log;
    renderedLog = log.length != 0;
    emptyLog.hidden = renderedLog;
    latestLog.enabled = copyLog.enabled = renderedLog;
    if (previousSelection.length && previousSelection.location != NSNotFound)
    {
        const auto offset = previousSelection.location > trimmedSinceRender
            ? previousSelection.location - trimmedSinceRender : 0;
        const auto end = NSMaxRange(previousSelection) > trimmedSinceRender
            ? NSMaxRange(previousSelection) - trimmedSinceRender : 0;
        if (offset < end && end <= view.string.length)
            [view setSelectedRange:NSMakeRange(offset, end - offset)];
        else
            [view setSelectedRange:NSMakeRange(0, 0)];
    }
    else if (previousSelection.location != NSNotFound)
    {
        // GTK's insertion mark stays with the text while the log appends.
        const NSUInteger caret = previousSelection.location > trimmedSinceRender
            ? previousSelection.location - trimmedSinceRender : 0;
        [view setSelectedRange:NSMakeRange(std::min(caret, storage.length), 0)];
    }
    const NSUInteger removed = trimmedSinceRender;
    trimmedSinceRender = 0;
    if (followsLatest)
        [view scrollRangeToVisible:NSMakeRange(view.string.length, 0)];
    else
    {
        NSPoint target = previousOrigin;
        if (anchor != NSNotFound)
        {
            target.y = 0;
            if (anchor >= removed && anchor - removed < storage.length)
            {
                const NSUInteger glyph = [layout glyphIndexForCharacterAtIndex:anchor - removed];
                target.y = view.textContainerOrigin.y + offsetInLine +
                    NSMinY([layout lineFragmentRectForGlyphAtIndex:glyph effectiveRange:nullptr]);
            }
        }
        [scroll.contentView scrollToPoint:target];
        [scroll reflectScrolledClipView:scroll.contentView];
    }
}

- (NSView *)contentView
{
    if (!contentView)
    {
        NSScrollView *scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 0, 600, 300)];
        scroll.hasVerticalScroller = YES;
        view = [[NSTextView alloc] initWithFrame:scroll.contentView.bounds];
        view.editable = NO;
        view.selectable = YES;
        view.font = [NSFont monospacedSystemFontOfSize:12 weight:NSFontWeightRegular];
        view.textContainerInset = NSMakeSize(8, 6);
        view.textContainer.lineFragmentPadding = 0;
        view.horizontallyResizable = NO;
        view.verticallyResizable = YES;
        view.autoresizingMask = NSViewWidthSizable;
        view.textContainer.widthTracksTextView = YES;
        [view setAccessibilityLabel:localized("Encoding log")];
        scroll.documentView = view;
        copyLog = [NSButton buttonWithTitle:localized("Copy log") target:self action:@selector(copyMessages:)];
        latestLog = [NSButton buttonWithTitle:localized("Latest") target:self action:@selector(jumpToLatest:)];
        [latestLog setAccessibilityLabel:localized("Jump to latest log entry")];
        copyStatus = [NSTextField labelWithString:@""];
        copyStatus.textColor = NSColor.secondaryLabelColor;
        copyStatus.lineBreakMode = NSLineBreakByTruncatingTail;
        [copyStatus setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
            forOrientation:NSLayoutConstraintOrientationHorizontal];
        NSStackView *actions = [NSStackView stackViewWithViews:@[copyLog, latestLog, copyStatus]];
        actions.orientation = NSUserInterfaceLayoutOrientationHorizontal;
        actions.distribution = NSStackViewDistributionFill;
        actions.alignment = NSLayoutAttributeCenterY;
        actions.spacing = 8;
        NSView *logArea = [[NSView alloc] init];
        // Like the GTK overlay, this caption must not intercept a click
        // intended for the log underneath.
        emptyLog = [[CineLogEmptyLabel alloc] initWithFrame:NSZeroRect];
        emptyLog.stringValue = localized("No messages yet.");
        emptyLog.editable = NO;
        emptyLog.bordered = NO;
        emptyLog.drawsBackground = NO;
        emptyLog.textColor = NSColor.secondaryLabelColor;
        emptyLog.selectable = NO;
        scroll.translatesAutoresizingMaskIntoConstraints = NO;
        emptyLog.translatesAutoresizingMaskIntoConstraints = NO;
        [logArea addSubview:scroll];
        [logArea addSubview:emptyLog];
        NSView *content = [[NSView alloc] init];
        actions.translatesAutoresizingMaskIntoConstraints = NO;
        logArea.translatesAutoresizingMaskIntoConstraints = NO;
        [content addSubview:actions];
        [content addSubview:logArea];
        [NSLayoutConstraint activateConstraints:@[
            [actions.leadingAnchor constraintEqualToAnchor:content.leadingAnchor constant:4],
            [actions.trailingAnchor constraintLessThanOrEqualToAnchor:content.trailingAnchor constant:-4],
            [actions.topAnchor constraintEqualToAnchor:content.topAnchor constant:4],
            [logArea.leadingAnchor constraintEqualToAnchor:actions.leadingAnchor],
            [logArea.trailingAnchor constraintEqualToAnchor:content.trailingAnchor constant:-4],
            [logArea.topAnchor constraintEqualToAnchor:actions.bottomAnchor constant:4],
            [logArea.bottomAnchor constraintEqualToAnchor:content.bottomAnchor constant:-4],
            [scroll.leadingAnchor constraintEqualToAnchor:logArea.leadingAnchor],
            [scroll.trailingAnchor constraintEqualToAnchor:logArea.trailingAnchor],
            [scroll.topAnchor constraintEqualToAnchor:logArea.topAnchor],
            [scroll.bottomAnchor constraintEqualToAnchor:logArea.bottomAnchor],
            [emptyLog.centerXAnchor constraintEqualToAnchor:logArea.centerXAnchor],
            [emptyLog.centerYAnchor constraintEqualToAnchor:logArea.centerYAnchor]
        ]];
        contentView = content;
    }
    return contentView;
}

- (void)revealWindow
{
    if (!window)
    {
        window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 660, 370)
            styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable
            backing:NSBackingStoreBuffered defer:NO];
        window.title = localized("Encoding Log");
        window.releasedWhenClosed = NO;
        window.contentView = self.contentView;
        window.contentMinSize = NSMakeSize(360, 210);
        [window center];
    }
    [self updateView];
    [window makeKeyAndOrderFront:nil];
    [window makeFirstResponder:view];
}

- (void)showWindow
{
    [self revealWindow];
    [self jumpToLatest:nil];
}
- (void)copyMessages:(id)sender
{
    if (!log.length)
        return;
    NSPasteboard *clipboard = NSPasteboard.generalPasteboard;
    [clipboard clearContents];
    if ([clipboard setString:log forType:NSPasteboardTypeString])
        copyStatus.stringValue = localized("Copied to clipboard");
}

- (void)jumpToLatest:(id)sender
{
    [view.window makeFirstResponder:view];
    NSRange end = NSMakeRange(view.string.length, 0);
    [view setSelectedRange:end];
    [view scrollRangeToVisible:end];
}

- (void)showHeading:(NSString *)heading
{
    [self revealWindow];
    [self revealHeading:heading];
}

- (void)revealHeading:(NSString *)heading
{
    [self updateView];
    [view.window makeFirstResponder:view];
    if (heading.length)
    {
        NSString *history = view.string;
        NSRange search = NSMakeRange(0, history.length);
        while (search.length >= heading.length)
        {
            const NSRange match = [history rangeOfString:heading options:NSBackwardsSearch | NSLiteralSearch range:search];
            if (match.location == NSNotFound)
                break;
            const NSUInteger end = NSMaxRange(match);
            const bool startsLine = match.location == 0 || finishesLogLine(history, match.location - 1);
            const bool endsLine = [heading hasSuffix:@"\n"] || end == history.length ||
                startsLogDelimiter(history, end);
            if (startsLine && endsLine)
            {
                [view setSelectedRange:match];
                [view scrollRangeToVisible:match];
                // GTK positions the start of the selected record at the top
                // so the diagnostic lines that follow are immediately visible.
                NSLayoutManager *layout = view.layoutManager;
                [layout ensureLayoutForCharacterRange:match];
                const NSUInteger glyph = [layout glyphIndexForCharacterAtIndex:match.location];
                if (layout && glyph < layout.numberOfGlyphs)
                {
                    NSScrollView *scroll = view.enclosingScrollView;
                    NSRect bounds = scroll.contentView.bounds;
                    bounds.origin.y = view.textContainerOrigin.y +
                        NSMinY([layout lineFragmentRectForGlyphAtIndex:glyph effectiveRange:nullptr]);
                    [scroll.contentView scrollToPoint:[scroll.contentView constrainBoundsRect:bounds].origin];
                    [scroll reflectScrolledClipView:scroll.contentView];
                }
                return;
            }
            search.length = match.location;
        }
    }
    [self jumpToLatest:nil];
}
@end
