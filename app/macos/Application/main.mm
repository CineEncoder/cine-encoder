// SPDX-License-Identifier: GPL-3.0-or-later
#import "EncoderAppDelegate.h"
#include "../../localization.h"

int main()
{
    @autoreleasepool
    {
        // Honor macOS's effective language preference for this app. English is
        // represented by Source and must not be skipped for a later preference.
        NSString *tag = NSBundle.mainBundle.preferredLocalizations.firstObject;
        cine::ui::language = cine::ui::matchLanguage(tag.UTF8String ?: "");
        NSApplication *app = NSApplication.sharedApplication;
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        __attribute__((objc_precise_lifetime)) EncoderAppDelegate *delegate = [[EncoderAppDelegate alloc] init];
        app.delegate = delegate;
        [app run];
    }
    return 0;
}
