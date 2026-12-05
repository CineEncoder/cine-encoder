// SPDX-License-Identifier: GPL-3.0-or-later
#import <AppKit/AppKit.h>

FOUNDATION_EXPORT void CineConfigureMediaOpenPanel(NSOpenPanel *panel, BOOL showAll);

@interface MediaImport : NSObject
- (instancetype)initWithImportHandler:(void (^)(NSArray<NSURL *> *urls, BOOL focusFirstJob))handler;
@property (nonatomic, readonly) NSView *view;
@property (nonatomic, copy) void (^reportFolderError)(NSString *detail, BOOL openingInFinder);
@property (nonatomic, getter=isEnabled) BOOL enabled;
- (void)chooseFilesForWindow:(NSWindow *)window focusFirstJob:(BOOL)focusFirstJob;
- (BOOL)isBrowserDragSource:(id)source;
- (void)focusBrowser;
- (void)focusLocation;
- (void)invalidate;
@end
