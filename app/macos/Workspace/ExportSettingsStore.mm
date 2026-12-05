// SPDX-License-Identifier: GPL-3.0-or-later
#import <Foundation/Foundation.h>

#include "ExportSettingsStore.h"
#include "core/encoding_choices.h"

namespace
{
NSString *text(const std::string &value)
{
    return [NSString stringWithUTF8String:value.c_str()] ?: @"";
}
}

namespace cine::macos
{
EncodingSettings loadExportSettings()
{
    EncodingSettings settings;
    NSUserDefaults *defaults = NSUserDefaults.standardUserDefaults;
    if ([defaults objectForKey:@"SystemPreset"])
    {
        const auto legacy = [defaults integerForKey:@"SystemPreset"];
        if (legacy >= 0 && static_cast<std::size_t>(legacy) < codecs().size())
            settings.selectSystemPreset(static_cast<int>(legacy));
    }
    bool restoredOutput = false;
    if (NSDictionary *saved = [defaults dictionaryForKey:@"ExportSettingsValuesV1"])
    {
        Job::Options values;
        for (id key in saved)
            if ([key isKindOfClass:NSString.class] && [saved[key] isKindOfClass:NSString.class])
                values[((NSString *)key).UTF8String ?: ""] = ((NSString *)saved[key]).UTF8String ?: "";
        try
        {
            settings.assign(values);
            restoredOutput = values.count("outputDirectory");
        }
        catch (const std::exception &)
        {
            // Keep legacy defaults and leave saved data intact until an explicit edit.
        }
    }
    if (!restoredOutput)
        if (NSString *folder = [defaults stringForKey:@"OutputFolder"])
            settings.outputDirectory = folder.fileSystemRepresentation;
    if (NSDictionary *saved = [defaults dictionaryForKey:@"OutputNaming"])
    {
        OutputNaming naming;
        naming.useCustomName = [saved[@"custom"] boolValue];
        naming.useTimestamp = [saved[@"timestamp"] boolValue];
        if ([saved[@"name"] isKindOfClass:NSString.class] && [saved[@"name"] length] > 0)
            naming.customName = [saved[@"name"] UTF8String] ?: "";
        if ([saved[@"suffix"] isKindOfClass:NSString.class])
            naming.suffix = [saved[@"suffix"] UTF8String] ?: "";
        if (naming.valid())
            settings.outputNaming = std::move(naming);
    }
    constrainEncodingSettings(settings);
    return settings;
}

void saveExportSettings(const EncodingSettings &settings)
{
    // Keep the old key readable by prior AppKit builds. Save a full snapshot for
    // current builds, so a system or user preset never loses manual edits.
    NSUserDefaults *defaults = NSUserDefaults.standardUserDefaults;
    if (settings.outputDirectory.empty())
        [defaults removeObjectForKey:@"OutputFolder"];
    else
        [defaults setObject:text(settings.outputDirectory) forKey:@"OutputFolder"];
    NSMutableDictionary<NSString *, NSString *> *values = [NSMutableDictionary dictionary];
    for (const auto &[key, value] : settings.values())
        values[text(key)] = text(value);
    [defaults setObject:values forKey:@"ExportSettingsValuesV1"];
    const auto &naming = settings.outputNaming;
    [defaults setObject:@{@"custom": @(naming.useCustomName), @"timestamp": @(naming.useTimestamp),
        @"name": text(naming.customName), @"suffix": text(naming.suffix)} forKey:@"OutputNaming"];
}
}
