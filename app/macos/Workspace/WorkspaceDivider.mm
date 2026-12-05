// SPDX-License-Identifier: GPL-3.0-or-later
#import "WorkspaceDivider.h"

#include <cmath>

@implementation CineWorkspaceDivider
{
    CGFloat grabOffset;
    NSTrackingArea *hoverTracking;
    BOOL pointerInside;
    BOOL dragging;
}
- (void)drawRect:(NSRect)dirtyRect
{
    NSRect line = self.bounds;
    if (pointerInside || dragging || self.window.firstResponder == self)
        [NSColor.controlAccentColor setFill];
    else
    {
        line.origin.x = std::floor(NSMidX(line));
        line.size.width = 1;
        [NSColor.separatorColor setFill];
    }
    NSRectFill(line);
}

- (BOOL)acceptsFirstResponder
{
    return YES;
}

- (BOOL)becomeFirstResponder
{
    self.needsDisplay = YES;
    return [super becomeFirstResponder];
}

- (BOOL)resignFirstResponder
{
    self.needsDisplay = YES;
    return [super resignFirstResponder];
}

- (BOOL)resizeByStep:(CGFloat)delta
{
    if (!self.dragBy || !self.window || self.isHiddenOrHasHiddenAncestor)
        return NO;
    if (!self.dragBy(delta))
        return NO;
    NSAccessibilityPostNotification(self, NSAccessibilityValueChangedNotification);
    return YES;
}

- (void)keyDown:(NSEvent *)event
{
    const auto modifiers = event.modifierFlags & (NSEventModifierFlagCommand |
        NSEventModifierFlagOption | NSEventModifierFlagControl | NSEventModifierFlagShift);
    if (!modifiers && event.charactersIgnoringModifiers.length)
    {
        const auto key = [event.charactersIgnoringModifiers characterAtIndex:0];
        if (key == NSLeftArrowFunctionKey || key == NSRightArrowFunctionKey)
        {
            [self resizeByStep:key == NSLeftArrowFunctionKey ? -12 : 12];
            return;
        }
    }
    [super keyDown:event];
}

- (id)accessibilityValue
{
    return @(NSMidX(self.frame));
}

- (BOOL)accessibilityPerformIncrement { return [self resizeByStep:12]; }
- (BOOL)accessibilityPerformDecrement { return [self resizeByStep:-12]; }

- (void)updateTrackingAreas
{
    [super updateTrackingAreas];
    if (hoverTracking)
        [self removeTrackingArea:hoverTracking];
    hoverTracking = [[NSTrackingArea alloc] initWithRect:NSZeroRect
        options:NSTrackingMouseEnteredAndExited | NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect
        owner:self userInfo:nil];
    [self addTrackingArea:hoverTracking];
}

- (void)mouseEntered:(NSEvent *)event
{
    pointerInside = YES;
    self.needsDisplay = YES;
}

- (void)mouseExited:(NSEvent *)event
{
    pointerInside = NO;
    self.needsDisplay = YES;
}

- (void)resetCursorRects
{
    [self addCursorRect:self.bounds cursor:NSCursor.resizeLeftRightCursor];
}

- (void)mouseDragged:(NSEvent *)event
{
    if (dragging && self.dragBy)
    {
        // Measure against the handle, not the last mouse event: hitting a
        // width limit must not let the divider drift away from the pointer.
        const NSPoint cursor = [self convertPoint:event.locationInWindow fromView:nil];
        self.dragBy(cursor.x - NSMidX(self.bounds) - grabOffset);
    }
}

- (void)mouseDown:(NSEvent *)event
{
    const NSPoint cursor = [self convertPoint:event.locationInWindow fromView:nil];
    grabOffset = cursor.x - NSMidX(self.bounds);
    dragging = YES;
    self.needsDisplay = YES;
}

- (void)mouseUp:(NSEvent *)event
{
    dragging = NO;
    pointerInside = NSMouseInRect([self convertPoint:event.locationInWindow fromView:nil],
        self.bounds, self.flipped);
    self.needsDisplay = YES;
}
@end
