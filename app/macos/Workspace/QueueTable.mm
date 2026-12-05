// SPDX-License-Identifier: GPL-3.0-or-later
#import "QueueTable.h"
#include "WorkspaceGeometry.h"

#include "core/media.h"
#include <algorithm>
#include <cstring>

namespace
{
NSTextField *label(CGFloat size, NSFontWeight weight, NSColor *color)
{
    NSTextField *result = [NSTextField labelWithString:@""];
    result.font = [NSFont systemFontOfSize:size weight:weight];
    result.textColor = color;
    result.lineBreakMode = NSLineBreakByTruncatingTail;
    [result setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    return result;
}

NSStackView *stack(NSArray<NSView *> *views)
{
    NSStackView *result = [NSStackView stackViewWithViews:views];
    result.orientation = NSUserInterfaceLayoutOrientationVertical;
    result.alignment = NSLayoutAttributeLeading;
    result.spacing = 2;
    return result;
}

void install(NSView *container, NSView *view)
{
    view.translatesAutoresizingMaskIntoConstraints = NO;
    [container addSubview:view];
    [NSLayoutConstraint activateConstraints:@[
        [view.leadingAnchor constraintEqualToAnchor:container.leadingAnchor constant:6],
        [view.trailingAnchor constraintEqualToAnchor:container.trailingAnchor constant:-6],
        [view.centerYAnchor constraintEqualToAnchor:container.centerYAnchor]
    ]];
}
}

@interface QueueDropOutline : NSView
@end

@implementation QueueDropOutline
- (NSView *)hitTest:(NSPoint)point
{
    return nil;
}

- (void)drawRect:(NSRect)dirtyRect
{
    [NSColor.controlAccentColor setStroke];
    NSBezierPath *border = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(self.bounds, 2, 2)
        xRadius:4 yRadius:4];
    border.lineWidth = 2;
    [border stroke];
}
@end

@implementation QueueDropContainer
{
    QueueDropOutline *dropOutline;
}

- (BOOL)isDropHighlighted
{
    return dropOutline != nil;
}

- (void)updateDropHighlight:(BOOL)highlighted
{
    if (highlighted && !dropOutline)
    {
        dropOutline = [[QueueDropOutline alloc] initWithFrame:self.bounds];
        dropOutline.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        [self addSubview:dropOutline positioned:NSWindowAbove relativeTo:nil];
    }
    else if (!highlighted && dropOutline)
    {
        [dropOutline removeFromSuperview];
        dropOutline = nil;
    }
}

- (BOOL)allowsCopyDrop:(id<NSDraggingInfo>)sender
{
    return (sender.draggingSourceOperationMask & NSDragOperationCopy) && self.canDrop && self.canDrop();
}

- (void)clearDropHighlight
{
    [self updateDropHighlight:NO];
}

- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender
{
    const BOOL allowed = [self allowsCopyDrop:sender];
    [self updateDropHighlight:allowed];
    return allowed ? NSDragOperationCopy : NSDragOperationNone;
}

- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)sender
{
    return [self draggingEntered:sender];
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender
{
    [self clearDropHighlight];
    if (![self allowsCopyDrop:sender] || !self.dropURLs)
        return NO;
    NSArray<NSURL *> *urls = [sender.draggingPasteboard readObjectsForClasses:@[NSURL.class] options:nil];
    return self.dropURLs(urls, sender.draggingSource);
}

- (void)draggingExited:(id<NSDraggingInfo>)sender
{
    [self clearDropHighlight];
}

- (void)draggingEnded:(id<NSDraggingInfo>)sender
{
    [self clearDropHighlight];
}
@end

@implementation QueueTable

- (NSMenu *)menuForEvent:(NSEvent *)event
{
    const NSInteger row = [self rowAtPoint:[self convertPoint:event.locationInWindow fromView:nil]];
    if (!self.showContextForRow || !self.showContextForRow(row))
        return nil;
    return self.menu;
}

- (BOOL)accessibilityPerformShowMenu
{
    const NSInteger index = self.selectedRow;
    if (index < 0 || !self.menu || !self.showContextForRow || !self.showContextForRow(index))
        return NO;
    // Committing a field edit while preparing the menu can refresh and
    // move the selected job. Anchor the menu to its current visible row.
    const NSInteger selected = self.selectedRow;
    if (selected < 0 || selected >= self.numberOfRows)
        return NO;
    [self scrollRowToVisible:selected];
    const NSRect target = [self rectOfRow:selected];
    [self.menu popUpMenuPositioningItem:nil
        atLocation:NSMakePoint(NSMinX(target) + 12, NSMaxY(target)) inView:self];
    return YES;
}

- (void)keyDown:(NSEvent *)event
{
    constexpr auto modifiers = NSEventModifierFlagCommand | NSEventModifierFlagOption |
        NSEventModifierFlagControl | NSEventModifierFlagShift;
    if ((event.modifierFlags & modifiers) == NSEventModifierFlagShift &&
        event.charactersIgnoringModifiers.length && [event.charactersIgnoringModifiers characterAtIndex:0] == NSF10FunctionKey &&
        [self accessibilityPerformShowMenu])
        return;
    if (!self.handleQueueKey || !self.handleQueueKey(event))
        [super keyDown:event];
}
@end

@implementation QueueSourceCell
{
    NSTextField *nameLabel;
    NSTextField *detailsLabel;
    NSTextField *outputLabel;
    NSImageView *posterView;
    NSImage *placeholder;
}

- (instancetype)initWithFrame:(NSRect)frame
{
    self = [super initWithFrame:frame];
    if (!self)
        return nil;
    nameLabel = label(13, NSFontWeightSemibold, NSColor.labelColor);
    nameLabel.lineBreakMode = NSLineBreakByTruncatingMiddle;
    detailsLabel = label(11, NSFontWeightRegular, NSColor.secondaryLabelColor);
    outputLabel = label(11, NSFontWeightRegular, NSColor.secondaryLabelColor);
    outputLabel.lineBreakMode = NSLineBreakByTruncatingMiddle;
    posterView = [[NSImageView alloc] initWithFrame:NSZeroRect];
    posterView.imageScaling = NSImageScaleProportionallyUpOrDown;
    placeholder = [NSImage imageWithSystemSymbolName:@"film" accessibilityDescription:nil];
    [posterView setAccessibilityElement:NO];
    NSStackView *textStack = stack(@[nameLabel, detailsLabel, outputLabel]);
    // GTK gives the expanding renderer all space left after the poster.
    // Pin the text column explicitly so its intrinsic width cannot leave
    // an unused gap before the Status column.
    for (NSView *part in @[posterView, textStack])
    {
        part.translatesAutoresizingMaskIntoConstraints = NO;
        [self addSubview:part];
    }
    [NSLayoutConstraint activateConstraints:@[
        [posterView.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:6],
        [posterView.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],
        [posterView.widthAnchor constraintEqualToConstant:64],
        [posterView.heightAnchor constraintEqualToConstant:36],
        [textStack.leadingAnchor constraintEqualToAnchor:posterView.trailingAnchor constant:8],
        [textStack.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-6],
        [textStack.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],
        [nameLabel.widthAnchor constraintEqualToAnchor:textStack.widthAnchor],
        [detailsLabel.widthAnchor constraintEqualToAnchor:textStack.widthAnchor],
        [outputLabel.widthAnchor constraintEqualToAnchor:textStack.widthAnchor]
    ]];
    return self;
}

- (void)showName:(NSString *)name details:(NSString *)details output:(NSString *)output poster:(NSImage *)poster
{
    nameLabel.stringValue = name;
    detailsLabel.stringValue = details;
    detailsLabel.hidden = !details.length;
    outputLabel.stringValue = output.length ? [@"→  " stringByAppendingString:output] : @"";
    outputLabel.hidden = !output.length;
    // GTK uses a small symbolic fallback rather than enlarging it to fill
    // the thumbnail area. Real frames still scale to the reserved box.
    posterView.imageScaling = poster ? NSImageScaleProportionallyUpOrDown : NSImageScaleProportionallyDown;
    posterView.image = poster ?: placeholder;
}

- (void)setBackgroundStyle:(NSBackgroundStyle)style
{
    [super setBackgroundStyle:style];
    const BOOL selected = style == NSBackgroundStyleEmphasized;
    nameLabel.textColor = selected ? NSColor.alternateSelectedControlTextColor : NSColor.labelColor;
    detailsLabel.textColor = outputLabel.textColor =
        selected ? NSColor.alternateSelectedControlTextColor : NSColor.secondaryLabelColor;
}
@end

@implementation QueueStatusCell
{
    NSTextField *stateLabel;
    NSTextField *timingLabel;
    NSProgressIndicator *meter;
}

- (instancetype)initWithFrame:(NSRect)frame
{
    self = [super initWithFrame:frame];
    if (!self)
        return nil;
    stateLabel = label(12, NSFontWeightRegular, NSColor.labelColor);
    timingLabel = label(11, NSFontWeightRegular, NSColor.secondaryLabelColor);
    meter = [[NSProgressIndicator alloc] initWithFrame:NSZeroRect];
    meter.style = NSProgressIndicatorStyleBar;
    meter.controlSize = NSControlSizeSmall;
    meter.indeterminate = NO;
    meter.minValue = 0;
    meter.maxValue = 1;
    [meter setAccessibilityLabel:@"Job progress"];
    NSStackView *content = stack(@[stateLabel, meter, timingLabel]);
    install(self, content);
    [NSLayoutConstraint activateConstraints:@[
        [stateLabel.widthAnchor constraintEqualToAnchor:content.widthAnchor],
        [timingLabel.widthAnchor constraintEqualToAnchor:content.widthAnchor],
        [meter.widthAnchor constraintEqualToAnchor:content.widthAnchor]
    ]];
    return self;
}

- (void)showState:(NSString *)state timing:(NSString *)timing fraction:(double)fraction
    showProgress:(BOOL)showProgress showTiming:(BOOL)showTiming
{
    stateLabel.stringValue = state;
    // Keep the active row's timing line the same height while paused or stopping.
    timingLabel.stringValue = timing.length ? timing : @" ";
    timingLabel.hidden = !showTiming;
    [timingLabel setAccessibilityElement:showTiming && timing.length != 0];
    meter.doubleValue = fraction;
    meter.hidden = !showProgress;
}

- (void)setBackgroundStyle:(NSBackgroundStyle)style
{
    [super setBackgroundStyle:style];
    const BOOL selected = style == NSBackgroundStyleEmphasized;
    stateLabel.textColor = selected ? NSColor.alternateSelectedControlTextColor : NSColor.labelColor;
    timingLabel.textColor = selected ? NSColor.alternateSelectedControlTextColor : NSColor.secondaryLabelColor;
}
@end

NSImage *CineQueuePoster(const cine::Image &image)
{
    if (image.width <= 0 || image.height <= 0)
        return nil;
    const auto stride = static_cast<std::size_t>(image.width) * 3;
    if (image.pixels.size() / stride != static_cast<std::size_t>(image.height))
        return nil;
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr
        pixelsWide:image.width pixelsHigh:image.height bitsPerSample:8 samplesPerPixel:3
        hasAlpha:NO isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:stride bitsPerPixel:24];
    if (!rep.bitmapData)
        return nil;
    std::memcpy(rep.bitmapData, image.pixels.data(), stride * static_cast<std::size_t>(image.height));
    NSImage *result = [[NSImage alloc] initWithSize:rep.size];
    [result addRepresentation:rep];
    return result;
}

@interface CineQueueSplitView : NSSplitView <NSSplitViewDelegate>
@end

@implementation CineQueueSplitView

- (void)splitView:(NSSplitView *)split resizeSubviewsWithOldSize:(NSSize)oldSize
{
    if (split.subviews.count != 2)
    {
        [split adjustSubviews];
        return;
    }
    NSView *queue = split.subviews.firstObject;
    NSView *preview = split.subviews.lastObject;
    const NSRect bounds = split.bounds;
    const CGFloat divider = std::min(split.dividerThickness, NSHeight(bounds));
    const CGFloat upper = cine::macos::resizedQueueDivider(NSHeight(queue.frame), oldSize.height,
        NSHeight(bounds), divider);
    const CGFloat lower = NSHeight(bounds) - upper - divider;
    [queue setFrame:NSMakeRect(NSMinX(bounds), split.flipped ? NSMinY(bounds) : NSMaxY(bounds) - upper,
        NSWidth(bounds), upper)];
    [preview setFrame:NSMakeRect(NSMinX(bounds), split.flipped ? NSMinY(bounds) + upper + divider : NSMinY(bounds),
        NSWidth(bounds), lower)];
}

- (NSRect)splitView:(NSSplitView *)split effectiveRect:(NSRect)proposed
    forDrawnRect:(NSRect)drawn ofDividerAtIndex:(NSInteger)index
{
    if (index != 0 || NSIsEmptyRect(drawn))
        return proposed;
    return NSIntersectionRect(split.bounds,
        NSMakeRect(NSMinX(split.bounds), NSMinY(drawn), NSWidth(split.bounds), NSHeight(drawn)));
}

- (CGFloat)splitView:(NSSplitView *)split constrainMinCoordinate:(CGFloat)proposed
    ofSubviewAt:(NSInteger)index
{
    const auto limits = cine::macos::queueDividerLimits(NSHeight(split.bounds), split.dividerThickness);
    return index == 0 ? std::max<CGFloat>(proposed, limits.minimum) : proposed;
}

- (CGFloat)splitView:(NSSplitView *)split constrainMaxCoordinate:(CGFloat)proposed
    ofSubviewAt:(NSInteger)index
{
    const auto limits = cine::macos::queueDividerLimits(NSHeight(split.bounds), split.dividerThickness);
    return index == 0 ? std::min<CGFloat>(proposed, limits.maximum) : proposed;
}

@end

NSSplitView *CineQueueSplit(NSView *queue, NSView *inspector)
{
    CineQueueSplitView *split = [[CineQueueSplitView alloc] initWithFrame:NSMakeRect(0, 0, 590, 520)];
    split.vertical = NO;
    split.dividerStyle = NSSplitViewDividerStyleThick;
    const CGFloat top = 240;
    const CGFloat lower = top + split.dividerThickness;
    queue.frame = NSMakeRect(0, split.flipped ? 0 : 520 - top, 590, top);
    inspector.frame = NSMakeRect(0, split.flipped ? lower : 0, 590, 520 - lower);
    [split addSubview:queue];
    [split addSubview:inspector];
    split.delegate = split;
    return split;
}
