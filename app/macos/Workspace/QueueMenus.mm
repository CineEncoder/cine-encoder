// SPDX-License-Identifier: GPL-3.0-or-later
#import "QueueMenus.h"
#import "../Application/EncoderAppDelegate.h"
#include "../../localization.h"

static NSString *localizedMenuTitle(NSString *title)
{
    return [NSString stringWithUTF8String:cine::ui::tr(title.UTF8String)];
}

@interface QueueMenuBuilder : NSObject
@property(nonatomic, weak) id actionTarget;
@end

@implementation QueueMenuBuilder

- (NSMenu *)addMenu:(NSString *)title toMenu:(NSMenu *)mainMenu
{
    NSMenuItem *item = [[NSMenuItem alloc] init];
    [mainMenu addItem:item];
    item.submenu = [[NSMenu alloc] initWithTitle:localizedMenuTitle(title)];
    return item.submenu;
}

- (NSMenuItem *)addCommand:(NSString *)title action:(SEL)action key:(NSString *)key toMenu:(NSMenu *)menu
{
    NSMenuItem *item = [menu addItemWithTitle:localizedMenuTitle(title) action:action keyEquivalent:key];
    item.target = self.actionTarget;
    return item;
}

@end

NSMenu *CineBuildMainMenu(id<QueueMenuActions> target)
{
    QueueMenuBuilder *builder = [[QueueMenuBuilder alloc] init];
    builder.actionTarget = target;
    NSMenu *mainMenu = [[NSMenu alloc] init];
    NSMenu *appMenu = [builder addMenu:@"Cine Encoder" toMenu:mainMenu];
    NSMenuItem *about = [appMenu addItemWithTitle:localizedMenuTitle(@"About Cine Encoder")
        action:@selector(showAboutCineEncoder:) keyEquivalent:@""];
    about.target = NSApp.delegate;
    [appMenu addItem:NSMenuItem.separatorItem];
    [appMenu addItemWithTitle:localizedMenuTitle(@"Quit Cine Encoder") action:@selector(terminate:) keyEquivalent:@"q"];
    NSMenu *fileMenu = [builder addMenu:@"File" toMenu:mainMenu];
    [builder addCommand:@"Add Files…" action:@selector(addFiles:) key:@"o" toMenu:fileMenu];
    [builder addCommand:@"Choose Output Folder…" action:@selector(chooseFolder:) key:@"l" toMenu:fileMenu];
    [builder addCommand:@"Use Source Folders" action:@selector(resetFolder:) key:@"" toMenu:fileMenu];
    [fileMenu addItem:NSMenuItem.separatorItem];
    [builder addCommand:@"Settings…" action:@selector(showAppSettings:) key:@"," toMenu:fileMenu];
    [fileMenu addItemWithTitle:localizedMenuTitle(@"Close Window") action:@selector(performClose:) keyEquivalent:@"w"];

    NSMenu *editMenu = [builder addMenu:@"Edit" toMenu:mainMenu];
    [editMenu addItemWithTitle:localizedMenuTitle(@"Copy") action:@selector(copy:) keyEquivalent:@"c"];
    [editMenu addItemWithTitle:localizedMenuTitle(@"Select All") action:@selector(selectAll:) keyEquivalent:@"a"];

    [editMenu addItem:NSMenuItem.separatorItem];
    [builder addCommand:@"Remove Source" action:@selector(removeSource:) key:@"" toMenu:editMenu];
    [builder addCommand:@"Remove Completed Jobs" action:@selector(removeCompleted:) key:@"" toMenu:editMenu]
        .toolTip = localizedMenuTitle(@"Remove completed jobs from the list and keep their exported files.");
    [builder addCommand:@"Clear Queue…" action:@selector(clearQueue:) key:@"" toMenu:editMenu];
    [builder addCommand:@"Select Unreadable Source" action:@selector(selectUnreadable:) key:@"" toMenu:editMenu];
    [builder addCommand:@"Select Failed Job" action:@selector(selectFailed:) key:@"" toMenu:editMenu];
    [builder addCommand:@"Move Up" action:@selector(moveSourceUp:) key:@"" toMenu:editMenu];
    [builder addCommand:@"Move Down" action:@selector(moveSourceDown:) key:@"" toMenu:editMenu];
    NSMenu *presetMenu = [builder addMenu:@"Preset" toMenu:mainMenu];
    const auto shifted = NSEventModifierFlagCommand | NSEventModifierFlagShift;
    [builder addCommand:@"Search Presets" action:@selector(focusPresets:) key:@"p" toMenu:presetMenu]
        .keyEquivalentModifierMask = shifted;
    [builder addCommand:@"Show Applied Preset" action:@selector(revealPreset:) key:@"a" toMenu:presetMenu]
        .keyEquivalentModifierMask = shifted;
    [presetMenu addItem:NSMenuItem.separatorItem];
    [builder addCommand:@"Apply Selected Preset" action:@selector(applySelectedPreset:) key:@"" toMenu:presetMenu];
    [builder addCommand:@"Save Encoding Preset…" action:@selector(savePreset:) key:@"s" toMenu:presetMenu];
    [builder addCommand:@"Import Preset…" action:@selector(importPreset:) key:@"" toMenu:presetMenu];
    [builder addCommand:@"Export Selected Preset…" action:@selector(exportPreset:) key:@"" toMenu:presetMenu];
    NSMenu *queueMenu = [builder addMenu:@"Queue" toMenu:mainMenu];
    [builder addCommand:@"Go to Active Job" action:@selector(selectActive:) key:@"" toMenu:queueMenu];
    [builder addCommand:@"Start Queue" action:@selector(startQueue:) key:@"\r" toMenu:queueMenu];
    [builder addCommand:@"Pause Queue" action:@selector(togglePause:) key:@"" toMenu:queueMenu];
    [builder addCommand:@"Stop Queue" action:@selector(stopQueue:) key:@"" toMenu:queueMenu];
    [queueMenu addItem:NSMenuItem.separatorItem];
    [builder addCommand:@"Review Source" action:@selector(reviewSource:) key:@"" toMenu:queueMenu];
    [builder addCommand:@"Open Output" action:@selector(openOutput:) key:@"" toMenu:queueMenu];

    NSMenu *windowMenu = [builder addMenu:@"Window" toMenu:mainMenu];
    [windowMenu addItemWithTitle:localizedMenuTitle(@"Minimize") action:@selector(performMiniaturize:) keyEquivalent:@"m"];
    [windowMenu addItemWithTitle:localizedMenuTitle(@"Zoom") action:@selector(performZoom:) keyEquivalent:@""];
    [builder addCommand:@"Media Browser Address" action:@selector(focusMediaAddress:) key:@"l" toMenu:windowMenu]
        .keyEquivalentModifierMask = shifted;
    [builder addCommand:@"Show Media and Preset Browsers" action:@selector(toggleMediaBrowsers:) key:@"b" toMenu:windowMenu];
    [builder addCommand:@"Reset Workspace" action:@selector(resetWorkspace:) key:@"" toMenu:windowMenu];
    [builder addCommand:@"Encoding Queue" action:@selector(focusQueue:) key:@"1" toMenu:windowMenu];
    [builder addCommand:@"Export Settings" action:@selector(focusExport:) key:@"e" toMenu:windowMenu];
    [builder addCommand:@"Preview" action:@selector(showPreview:) key:@"" toMenu:windowMenu];
    [builder addCommand:@"Source Tracks" action:@selector(showSourceTracks:) key:@"" toMenu:windowMenu];
    [builder addCommand:@"Source Range" action:@selector(showSourceRange:) key:@"" toMenu:windowMenu];
    [builder addCommand:@"Log" action:@selector(showLog:) key:@"j" toMenu:windowMenu];
    NSApp.windowsMenu = windowMenu;
    return mainMenu;
}


NSMenu *CineBuildQueueContextMenu(id<QueueMenuActions> target)
{
    QueueMenuBuilder *builder = [[QueueMenuBuilder alloc] init];
    builder.actionTarget = target;
    NSMenu *menu = [[NSMenu alloc] initWithTitle:@"Queue"];
    [builder addCommand:@"Open Source Folder" action:@selector(openSourceFolder:) key:@"" toMenu:menu];
    [builder addCommand:@"Copy Source Path" action:@selector(copySourcePath:) key:@"" toMenu:menu];
    [menu addItem:NSMenuItem.separatorItem];
    [builder addCommand:@"Open Output File" action:@selector(openOutput:) key:@"" toMenu:menu];
    [builder addCommand:@"Open Output Folder" action:@selector(openOutputFolder:) key:@"" toMenu:menu];
    [builder addCommand:@"Copy Output Path" action:@selector(copyOutputPath:) key:@"" toMenu:menu];
    [builder addCommand:@"View Queue Log" action:@selector(showJobLog:) key:@"" toMenu:menu];
    [menu addItem:NSMenuItem.separatorItem];
    [builder addCommand:@"Edit Source Tracks" action:@selector(editTracks:) key:@"" toMenu:menu];
    [builder addCommand:@"Edit Source Range" action:@selector(editRange:) key:@"" toMenu:menu];
    [builder addCommand:@"Export Settings" action:@selector(focusExport:) key:@"" toMenu:menu];
    for (NSString *section in @[@"Rate control", @"Size & filters", @"Audio & subtitles"])
        [builder addCommand:[section stringByAppendingString:@" settings"]
            action:@selector(focusQueueExportSection:) key:@"" toMenu:menu].representedObject = section;
    [builder addCommand:@"Remove Source (Delete)" action:@selector(removeSource:) key:@"" toMenu:menu];
    return menu;
}
