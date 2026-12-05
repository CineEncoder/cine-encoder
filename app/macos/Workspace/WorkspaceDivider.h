// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#import <AppKit/AppKit.h>

// A vertical handle for the wide workspace. Keeping the panes in the same
// stack lets compact mode reuse their views without moving field editors.
@interface CineWorkspaceDivider : NSView
@property(nonatomic, copy) BOOL (^dragBy)(CGFloat delta);
- (BOOL)accessibilityPerformIncrement;
- (BOOL)accessibilityPerformDecrement;
@end
