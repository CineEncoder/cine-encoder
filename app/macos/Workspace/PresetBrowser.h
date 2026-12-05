// SPDX-License-Identifier: GPL-3.0-or-later
#import <AppKit/AppKit.h>

#include "core/settings.h"

typedef cine::EncodingSettings (^PresetReadSettings)(void);
typedef BOOL (^PresetApplySettings)(const cine::EncodingSettings &settings);
typedef void (^PresetReport)(NSString *message, BOOL error);

@interface PresetBrowser : NSObject <NSMenuItemValidation>
- (instancetype)initWithReadSettings:(PresetReadSettings)read
    applySettings:(PresetApplySettings)apply report:(PresetReport)report libraryURL:(NSURL *)libraryURL;
@property (nonatomic, readonly) NSView *view;
@property (nonatomic, readonly) BOOL hasAppliedPreset;
@property (nonatomic, copy) BOOL (^prepareSave)(void);
@property (nonatomic, copy) BOOL (^prepareSystemPreset)(void);
@property (nonatomic, copy) void (^appliedNameDidChange)(NSString *name);
@property (nonatomic, copy) void (^didImportPreset)(void);
@property (nonatomic, getter=isEnabled) BOOL enabled;
@property (nonatomic, readonly, getter=isWorking) BOOL working;
- (void)focusSearch;
- (void)selectSearchQuery;
- (void)revealAppliedPreset;
- (void)settingsDidChange:(const cine::EncodingSettings &)settings;
- (void)invalidate;
- (void)savePreset:(id)sender;
- (void)beginSavePresetForWindow:(NSWindow *)window;
- (void)deletePreset:(id)sender;
- (void)importPreset:(id)sender;
- (void)beginImportPresetForWindow:(NSWindow *)window;
- (void)exportPreset:(id)sender;
- (void)beginExportPresetForWindow:(NSWindow *)window sender:(id)sender;
- (void)applySelectedPreset:(id)sender;
@end
