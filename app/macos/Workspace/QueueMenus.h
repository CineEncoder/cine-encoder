// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#import <AppKit/AppKit.h>

@protocol QueueMenuActions
- (void)showAppSettings:(id)sender;
- (void)addFiles:(id)sender;
- (void)chooseFolder:(id)sender;
- (void)resetFolder:(id)sender;
- (void)removeCompleted:(id)sender;
- (void)clearQueue:(id)sender;
- (void)selectUnreadable:(id)sender;
- (void)selectFailed:(id)sender;
- (void)moveSourceUp:(id)sender;
- (void)moveSourceDown:(id)sender;
- (void)selectActive:(id)sender;
- (void)startQueue:(id)sender;
- (void)togglePause:(id)sender;
- (void)stopQueue:(id)sender;
- (void)reviewSource:(id)sender;
- (void)removeSource:(id)sender;
- (void)openOutput:(id)sender;
- (void)focusMediaAddress:(id)sender;
- (void)toggleMediaBrowsers:(id)sender;
- (void)resetWorkspace:(id)sender;
- (void)showPreview:(id)sender;
- (void)showSourceTracks:(id)sender;
- (void)showSourceRange:(id)sender;
- (void)focusMediaBrowser:(id)sender;
- (void)focusPresets:(id)sender;
- (void)revealPreset:(id)sender;
- (void)applySelectedPreset:(id)sender;
- (void)savePreset:(id)sender;
- (void)importPreset:(id)sender;
- (void)exportPreset:(id)sender;
- (void)focusQueue:(id)sender;
- (void)focusExport:(id)sender;
- (void)focusQueueExportSection:(NSMenuItem *)sender;
- (void)showLog:(id)sender;
- (void)openSourceFolder:(id)sender;
- (void)copySourcePath:(id)sender;
- (void)openOutputFolder:(id)sender;
- (void)copyOutputPath:(id)sender;
- (void)showJobLog:(id)sender;
- (void)editTracks:(id)sender;
- (void)editRange:(id)sender;
@end

NSMenu *CineBuildMainMenu(id<QueueMenuActions> target);
NSMenu *CineBuildQueueContextMenu(id<QueueMenuActions> target);
