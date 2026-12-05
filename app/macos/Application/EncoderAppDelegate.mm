// SPDX-License-Identifier: GPL-3.0-or-later
#import "EncoderAppDelegate.h"
#import "../Workspace/QueueWindowController.h"
#include "../../about.h"
#include "../../localization.h"

#include <cstdio>

@implementation EncoderAppDelegate
{
    QueueWindowController *workspace;
    NSMutableArray<NSURL *> *launchMedia;
}

- (void)applicationDidFinishLaunching:(NSNotification *)notification
{
    @try
    {
        workspace = [[QueueWindowController alloc] init];
        [workspace showWindow];
    }
    @catch (NSException *exception)
    {
        // AppKit may report only the exception reason to stderr. Keep the
        // original stack before its application event handler unwinds it.
        NSString *stack = [exception.callStackSymbols componentsJoinedByString:@"\n"];
        std::fprintf(stderr, "Cine Encoder workspace startup: %s\n%s\n",
            exception.reason.UTF8String ?: "Objective-C exception", stack.UTF8String ?: "");
        @throw;
    }
    if (launchMedia.count)
        [workspace openMediaURLs:launchMedia];
    launchMedia = nil;
}

- (void)showAboutCineEncoder:(id)sender
{
    NSWindow *parent = [workspace workspaceWindow];
    if (!parent.isVisible || parent.attachedSheet)
        return;
    const std::string description = std::string(cine::ui::tr(CINE_ENCODER_DESCRIPTION)) +
        "\n\n" CINE_ENCODER_COPYRIGHT "\n" CINE_ENCODER_LICENSE;
    NSMutableAttributedString *credits = [[NSMutableAttributedString alloc] init];
    NSURL *website = [NSURL URLWithString:[NSString stringWithUTF8String:CINE_ENCODER_WEBSITE_URL]];
    [credits appendAttributedString:[[NSAttributedString alloc]
        initWithString:@"GitHub" attributes:@{NSLinkAttributeName: website}]];
    [credits appendAttributedString:[[NSAttributedString alloc] initWithString:@"\n"]];
    NSURL *donate = [NSURL URLWithString:[NSString stringWithUTF8String:CINE_ENCODER_DONATE_URL]];
    [credits appendAttributedString:[[NSAttributedString alloc]
        initWithString:[NSString stringWithUTF8String:cine::ui::tr("Support development")]
        attributes:@{NSLinkAttributeName: donate}]];
    [credits addAttribute:NSFontAttributeName value:[NSFont systemFontOfSize:NSFont.systemFontSize]
        range:NSMakeRange(0, credits.length)];
    NSTextView *links = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 260, 46)];
    links.editable = NO;
    links.selectable = YES;
    links.drawsBackground = NO;
    links.textContainer.lineFragmentPadding = 0;
    [links.textStorage setAttributedString:credits];

    NSAlert *about = [[NSAlert alloc] init];
    about.messageText = [NSString stringWithFormat:@"Cine Encoder %s", CINE_ENCODER_VERSION];
    about.informativeText = [NSString stringWithUTF8String:description.c_str()];
    about.icon = NSApp.applicationIconImage;
    about.accessoryView = links;
    [about addButtonWithTitle:[NSString stringWithUTF8String:cine::ui::tr("OK")]];
    [about beginSheetModalForWindow:parent completionHandler:nil];
}

- (void)application:(NSApplication *)sender openFiles:(NSArray<NSString *> *)filenames
{
    NSMutableArray<NSURL *> *urls = [NSMutableArray arrayWithCapacity:filenames.count];
    for (NSString *file in filenames)
        if (file.length)
            [urls addObject:[NSURL fileURLWithPath:file]];
    if (!workspace && urls.count)
    {
        if (!launchMedia)
            launchMedia = [NSMutableArray array];
        [launchMedia addObjectsFromArray:urls];
        [sender replyToOpenOrPrint:NSApplicationDelegateReplySuccess];
        return;
    }
    const BOOL opened = [workspace openMediaURLs:urls];
    [sender replyToOpenOrPrint:opened ? NSApplicationDelegateReplySuccess : NSApplicationDelegateReplyFailure];
}

- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)sender
{
    return workspace ? [workspace terminationReply] : NSTerminateNow;
}

- (void)applicationWillTerminate:(NSNotification *)notification
{
    [workspace shutdown];
    workspace = nil;
}
@end
