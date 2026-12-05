// SPDX-License-Identifier: GPL-3.0-or-later
#include "pch.h"
#include "MainWindow.xaml.h"
#include "core/encoding_choices.h"
#include "localization.h"
#include "preset_browser.h"
#include <winrt/Microsoft.Windows.Storage.Pickers.h>
#include "queue_feedback.h"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <string_view>
#include <utility>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
using namespace winrt;
using namespace Windows::Foundation;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
namespace fs = std::filesystem;

namespace winrt::CineEncoder::implementation
{
namespace
{
hstring settingCaption(const wchar_t *text)
{
    const auto source = to_string(text);
    return to_hstring(cine::ui::tr(source.c_str()));
}

std::string presetCodecUnavailableReason(const std::string &key)
{
    return key.rfind("codec:", 0) == 0
        ? cine::localizedCodecUnavailableReason(cine::codecUnavailableReason(std::stoi(key.substr(6)))) : "";
}

std::string number(double value)
{
    if (!std::isfinite(value))
        throw std::runtime_error(cine::ui::tr("Enter a valid number in each numeric field"));
    std::ostringstream text;
    text.imbue(std::locale::classic());
    text << std::setprecision(12) << value;
    return text.str();
}

double parseNumber(const std::string &value)
{
    std::istringstream text(value);
    text.imbue(std::locale::classic());
    double result;
    if (!(text >> result) || !(text >> std::ws).eof() || !std::isfinite(result))
        throw std::runtime_error(cine::ui::tr("Invalid number in preset"));
    return result;
}
} // namespace

void MainWindow::buildSettings()
{
    StackPanel panel{nullptr};
    auto group = [&](const wchar_t *title)
    {
        settingSectionIds.push_back(to_string(title));
        SettingCategory().Items().Append(box_value(settingCaption(title)));
        panel = StackPanel();
        panel.Spacing(12);
        settingGroups.push_back(panel);
        settingScrollOffsets.push_back(0);
    };
    auto text = [&](const char *key, const wchar_t *label, bool multiline = false)
    {
        TextBox input;
        input.Header(box_value(settingCaption(label)));
        input.HorizontalAlignment(HorizontalAlignment::Stretch);
        input.AcceptsReturn(multiline);
        input.TextWrapping(multiline ? TextWrapping::Wrap : TextWrapping::NoWrap);
        if (multiline)
            input.MinHeight(100);
        else
            styleSingleLineInput(input);
        panel.Children().Append(input);
        settingControls.emplace(key, input);
        fields[key] = {[input]
            {
                return to_string(input.Text());
            },
            [input](const std::string &value)
            {
                input.Text(to_hstring(value));
            }};
    };
    auto numeric = [&](const char *key, const wchar_t *label, double maximum, double step = 1)
    {
        NumberBox input;
        styleSingleLineInput(input);
        input.Header(box_value(settingCaption(label)));
        input.Minimum(0);
        input.Maximum(maximum);
        input.SmallChange(step);
        input.LargeChange(step * 10);
        input.SpinButtonPlacementMode(NumberBoxSpinButtonPlacementMode::Compact);
        input.HorizontalAlignment(HorizontalAlignment::Stretch);
        panel.Children().Append(input);
        settingControls.emplace(key, input);
        fields[key] = {[input]
            {
                return number(input.Value());
            },
            [input](const std::string &value)
            {
                input.Value(parseNumber(value));
            }};
    };
    auto flag = [&](const char *key, const wchar_t *label)
    {
        CheckBox input;
        styleWorkspaceCheckBox(input);
        TextBlock caption;
        caption.Text(settingCaption(label));
        caption.TextWrapping(TextWrapping::Wrap);
        input.Content(caption);
        input.HorizontalAlignment(HorizontalAlignment::Stretch);
        input.HorizontalContentAlignment(HorizontalAlignment::Stretch);
        panel.Children().Append(input);
        settingControls.emplace(key, input);
        fields[key] = {[input]
            {
                return input.IsChecked() && input.IsChecked().Value() ? "1" : "0";
            },
            [input](const std::string &value)
            {
                input.IsChecked(value == "1");
            }};
    };
    auto choice = [&](const char *key, const wchar_t *label,
                      const std::vector<std::pair<std::string, std::string>> &options)
    {
        ComboBox input;
        input.IsEditable(false);
        input.ItemTemplate(SettingsPage().Resources().Lookup(box_value(L"ExportChoiceLabel")).as<DataTemplate>());
        input.Header(box_value(settingCaption(label)));
        input.HorizontalAlignment(HorizontalAlignment::Stretch);
        for (const auto &[value, title] : options)
        {
            ComboBoxItem item;
            item.ContentTemplate(input.ItemTemplate());
            item.Content(box_value(to_hstring(cine::ui::tr(title.c_str()))));
            item.Tag(box_value(to_hstring(value)));
            if (std::string(key) == "codec")
            {
                const auto reason = cine::codecUnavailableReason(std::stoi(value));
                item.IsEnabled(reason.empty());
                if (!reason.empty())
                    ToolTipService::SetToolTip(item, box_value(to_hstring(cine::localizedCodecUnavailableReason(reason))));
            }
            input.Items().Append(item);
        }
        panel.Children().Append(input);
        settingControls.emplace(key, input);
        fields[key] = {[input]
            {
                auto item = input.SelectedItem().try_as<ComboBoxItem>();
                return item ? to_string(unbox_value<hstring>(item.Tag())) : std::string();
            },
            [input](const std::string &value)
            {
                for (auto object : input.Items())
                {
                    auto item = object.as<ComboBoxItem>();
                    if (to_string(unbox_value<hstring>(item.Tag())) == value)
                    {
                        input.SelectedItem(item);
                        return;
                    }
                }
                input.SelectedIndex(input.Items().Size() ? 0 : -1);
            }};
    };
    group(L"Video");
    std::vector<std::pair<std::string, std::string>> codecs;
    for (size_t i = 0; i < cine::codecs().size(); ++i)
    {
        const auto &preset = cine::codecs()[i];
        if (!preset.audioContainer.empty())
            continue;
        auto name = preset.name;
        if (!cine::codecUnavailableReason(int(i)).empty())
            name += std::string(" (") + cine::ui::tr("unavailable") + ")";
        codecs.emplace_back(std::to_string(i), name);
    }
    choice("codec", L"Video codec", codecs);
    choice("container", L"Container",
        {{"mkv", "Matroska (.mkv)"}, {"mp4", "MP4"}, {"mov", "QuickTime (.mov)"}, {"mxf", "MXF"},
            {"webm", "WebM"}, {"avi", "AVI"}, {"ts", "MPEG-TS"}, {"wav", "WAV (audio)"},
            {"flac", "FLAC (audio)"}, {"mp3", "MP3 (audio)"}, {"srt", "SRT (subtitles)"},
            {"ass", "ASS (subtitles)"}});
    choice("profile", L"Profile", {});
    choice("level", L"Level", {});
    choice("pixelFormat", L"Pixel format", {});
    choice("speed", L"Speed preset", {});
    group(L"Rate control");
    choice("rateMode", L"Rate control mode", {});
    flag("twoPass", L"Two passes (Average bitrate with software H.264, H.265 or VP9)");
    flag("nvencMultipass", L"NVENC full-resolution multipass");
    choice("quality", L"Quality / QP", {});
    choice("bitrate", L"Target video bitrate (Mbit/s)", {});
    choice("minRate", L"Minimum bitrate (Mbit/s)", {});
    choice("maxRate", L"Maximum bitrate (Mbit/s)", {});
    choice("bufferSize", L"Rate-control buffer (Mbit)", {});
    group(L"Crop & trim");
    numeric("cropLeft", L"Crop left (pixels)", 16384, 2);
    numeric("cropRight", L"Crop right (pixels)", 16384, 2);
    numeric("cropTop", L"Crop top (pixels)", 16384, 2);
    numeric("cropBottom", L"Crop bottom (pixels)", 16384, 2);
    cropErrorHint = TextBlock();
    cropErrorHint.TextWrapping(TextWrapping::Wrap);
    cropErrorHint.Visibility(Visibility::Collapsed);
    cropErrorHint.Style(Application::Current().Resources().Lookup(
        box_value(hstring(L"RangeSummaryErrorText"))).as<Style>());
    panel.Children().Append(cropErrorHint);
    resetCrop = Button();
    resetCrop.Content(box_value(settingCaption(L"Reset crop")));
    resetCrop.Tag(box_value(L"reset-crop"));
    resetCrop.Style(Application::Current().Resources().Lookup(box_value(hstring(L"LinkButton"))).as<Style>());
    resetCrop.Visibility(Visibility::Collapsed);
    resetCrop.Click({this, &MainWindow::OnAction});
    panel.Children().Append(resetCrop);
    numeric("start", L"Queue default start (seconds)", 864000, 0.04);
    numeric("duration", L"Queue default duration (seconds, 0: to end)", 864000, 0.04);
    flag("cutToShortest", L"Limit to the shortest selected audio/video source");
    group(L"Size & filters");
    choice("resolution", L"Apply resolution preset",
        {{"", "Choose dimensions…"}, {"3840x2160", "UHD 3840 × 2160"},
            {"2560x1440", "QHD 2560 × 1440"}, {"1920x1080", "Full HD 1920 × 1080"},
            {"1280x720", "HD 1280 × 720"}, {"720x576", "PAL 720 × 576"},
            {"720x480", "NTSC 720 × 480"}, {"1080x1920", "Portrait 1080 × 1920"},
            {"1080x1080", "Square 1080 × 1080"}, {"0x0", "Reset dimensions (Auto)"}});
    fields.erase("resolution"); // The preset edits width and height, which are the saved settings.
    const auto resolution = settingControls.at("resolution").as<ComboBox>();
    resolution.SelectedIndex(0);
    resolution.SelectionChanged([weak = get_weak()](auto const &sender, auto const &)
        {
            auto self = weak.get();
            const auto combo = sender.as<ComboBox>();
            if (!self || self->queue.busy() || combo.SelectedIndex() <= 0)
                return;
            const auto item = combo.SelectedItem().as<ComboBoxItem>();
            const auto dimensions = to_string(unbox_value<hstring>(item.Tag()));
            const auto separator = dimensions.find('x');
            self->fields.at("width").write(dimensions.substr(0, separator));
            self->fields.at("height").write(dimensions.substr(separator + 1));
            combo.SelectedIndex(0);
            self->OnSettingsChanged(nullptr, nullptr);
        });
    numeric("width", L"Width (px)", 16384, 2);
    numeric("height", L"Height (px)", 16384, 2);
    resizeHint = TextBlock();
    resizeHint.TextWrapping(TextWrapping::Wrap);
    resizeHint.Style(Application::Current().Resources().Lookup(box_value(hstring(L"ColumnTitle"))).as<Style>());
    panel.Children().Append(resizeHint);
    flag("squarePixels", L"Set square pixels (SAR 1:1)");
    numeric("fps", L"Output frame rate (0: source)", 240, 0.001);
    choice("frameRateMode", L"Frame-rate conversion (requires output FPS)",
        {{"simple", "Duplicate/drop"}, {"interpolate", "Interpolate"},
            {"mci", "Motion-compensated interpolation"}, {"blend", "Blend"}});
    text("videoFilter", L"Video filters (e.g. yadif,eq=contrast=1.1)");
    group(L"Audio & subtitles");
    choice("audio", L"Audio codec", cine::audioCodecChoices());
    ToolTipService::SetToolTip(settingControls.at("audio"),
        box_value(settingCaption(L"No audio excludes audio from export and keeps your track selections.")));
    audioCopyHint = TextBlock();
    audioCopyHint.Text(settingCaption(L"Audio filters, resampling and channel changes require an audio encoder."));
    audioCopyHint.TextWrapping(TextWrapping::Wrap);
    audioCopyHint.Visibility(Visibility::Collapsed);
    audioCopyHint.Style(Application::Current().Resources().Lookup(
        box_value(hstring(L"RangeSummaryErrorText"))).as<Style>());
    panel.Children().Append(audioCopyHint);
    audioExportHint = TextBlock();
    audioExportHint.TextWrapping(TextWrapping::Wrap);
    audioExportHint.Visibility(Visibility::Collapsed);
    audioExportHint.Style(audioCopyHint.Style());
    panel.Children().Append(audioExportHint);
    const auto containerLink = [&]
    {
        Button link;
        link.Content(box_value(settingCaption(L"Choose container")));
        link.Tag(box_value(L"container-settings"));
        link.Style(Application::Current().Resources().Lookup(box_value(hstring(L"LinkButton"))).as<Style>());
        link.Visibility(Visibility::Collapsed);
        link.Click({this, &MainWindow::OnAction});
        panel.Children().Append(link);
        return link;
    };
    audioContainerLink = containerLink();
    resetAudioProcessing = Button();
    resetAudioProcessing.Content(box_value(settingCaption(L"Reset audio processing")));
    resetAudioProcessing.Tag(box_value(L"reset-audio-processing"));
    resetAudioProcessing.Click({this, &MainWindow::OnAction});
    resetAudioProcessing.Visibility(Visibility::Collapsed);
    panel.Children().Append(resetAudioProcessing);
    numeric("audioBitrate", L"Audio bitrate (kbit/s)", 6144);
    numeric("sampleRate", L"Sample rate (Hz, 0: source)", 384000);
    numeric("channels", L"Channels (0: source)", 32);
    const auto audioFieldHelp = [&](const char *key, const wchar_t *help)
    {
        const auto control = settingControls.at(key);
        const auto caption = settingCaption(help);
        ToolTipService::SetToolTip(control, box_value(caption));
        Automation::AutomationProperties::SetHelpText(control, caption);
    };
    audioFieldHelp("sampleRate", L"Enter a sample rate supported by the selected audio encoder. Use 0 to keep the source rate.");
    audioFieldHelp("channels", L"Enter a channel count supported by the selected audio encoder. Use 0 to keep the source channel count.");
    text("audioFilter", L"Audio filters");
    choice("subtitle", L"Subtitles", cine::subtitleCodecChoices());
    ToolTipService::SetToolTip(settingControls.at("subtitle"),
        box_value(settingCaption(L"No subtitles excludes subtitles from export and keeps your track selections.")));
    subtitleExportHint = TextBlock();
    subtitleExportHint.TextWrapping(TextWrapping::Wrap);
    subtitleExportHint.Visibility(Visibility::Collapsed);
    subtitleExportHint.Style(audioCopyHint.Style());
    panel.Children().Append(subtitleExportHint);
    subtitleContainerLink = containerLink();
    group(L"Color");
    choice("colorPrimaries", L"Color primaries",
        {{"", "Source"}, {"bt709", "BT.709"}, {"bt2020", "BT.2020"}, {"smpte432", "Display P3"},
            {"smpte431", "DCI-P3"}});
    choice("colorTransfer", L"Transfer",
        {{"", "Source"}, {"bt709", "BT.709"}, {"smpte2084", "PQ (ST 2084)"},
            {"arib-std-b67", "HLG"}, {"linear", "Linear"}});
    choice("colorSpace", L"Matrix",
        {{"", "Source"}, {"bt709", "BT.709"}, {"bt2020nc", "BT.2020 non-constant"},
            {"bt2020c", "BT.2020 constant"}});
    choice("colorRange", L"Range tag", {{"", "Source"}, {"tv", "Limited"}, {"pc", "Full"}});
    flag("convertPrimaries", L"Convert primaries with zscale");
    flag("convertTransfer", L"Convert transfer with zscale");
    flag("convertSpace", L"Convert matrix with zscale");
    group(L"HDR mastering");
    choice("masteringPreset", L"Mastering display",
        {{"", "Source / custom"}, {"display-p3", "Display P3"}, {"dci-p3", "DCI-P3"},
            {"bt2020", "BT.2020"}, {"bt709", "BT.709"}});
    numeric("minLuminance", L"Minimum luminance (cd/m²)", 10000, 0.0001);
    numeric("maxLuminance", L"Maximum luminance (cd/m²)", 100000, 1);
    numeric("maxContentLight", L"MaxCLL (0: source)", 65535);
    numeric("maxFrameLight", L"MaxFALL (0: source)", 65535);
    text("masteringDisplay", L"Custom mastering display (x265 coordinate syntax)");
    text("maxCll", L"Custom light levels (MaxCLL,MaxFALL)");
    group(L"Metadata");
    flag("copyMetadata", L"Copy source metadata");
    flag("copyChapters", L"Copy source chapters");
    text("title", L"Title");
    text("author", L"Author / artist");
    text("performer", L"Performer");
    text("year", L"Year / date");
    text("description", L"Description", true);
    group(L"Advanced");
    text("videoOptions", L"Encoder options (one name=value per line)", true);
    for (const auto *key : {"codec", "pixelFormat", "profile", "rateMode", "speed", "level",
             "quality", "bitrate", "minRate", "maxRate", "bufferSize"})
        settingControls.at(key).as<ComboBox>().SelectionChanged(
            [weak = get_weak()](auto const &, auto const &)
            {
                if (auto self = weak.get())
                    self->OnSettingsChanged(nullptr, nullptr);
            });
    const auto sections = SettingCategory();
    const Windows::UI::ViewManagement::UISettings textSettings;
    const auto sizeTabs = [](ListView const &list, double scale)
    {
        if (const auto panel = list.ItemsPanelRoot().try_as<ItemsWrapGrid>())
        {
            const double available = list.ActualWidth();
            if (available < 1)
                return;
            const double textScale = std::max(1.0, scale);
            const double columns = std::clamp(std::floor(available / (110.0 * textScale)), 1.0, 3.0);
            panel.ItemWidth(std::floor(available / columns));
            panel.ItemHeight(std::ceil(36.0 * textScale));
        }
    };
    const auto onLayoutChanged = [textSettings, sizeTabs](auto const &sender, auto const &)
    {
        sizeTabs(sender.as<ListView>(), textSettings.TextScaleFactor());
    };
    sections.Loaded(onLayoutChanged);
    sections.SizeChanged(onLayoutChanged);
    exportTextScaleChanged = textSettings.TextScaleFactorChanged(auto_revoke,
        [list = make_weak(sections), dispatcher = sections.DispatcherQueue(), sizeTabs](
            auto const &sender, auto const &)
        {
            dispatcher.TryEnqueue([list, sizeTabs, scale = sender.TextScaleFactor()]
                {
                    if (const auto sections = list.get())
                        sizeTabs(sections, scale);
                });
        });
    selectExportSection(workspace.exportSection);
    if (sections.SelectedIndex() < 0)
        sections.SelectedIndex(0);
}

void MainWindow::selectExportSection(std::string_view id)
{
    const auto section = std::find(settingSectionIds.begin(), settingSectionIds.end(), id);
    if (section != settingSectionIds.end())
        SettingCategory().SelectedIndex(int(section - settingSectionIds.begin()));
}

void MainWindow::refreshEncodingChoices(bool updateValues)
{
    const bool wasWriting = writingSettings;
    writingSettings = true;
    try
    {
        if (updateValues)
            cine::constrainEncodingSettings(settings);
        const auto choices = cine::encodingChoices(settings);
        settingControls.at("resolution").IsEnabled(!queue.busy() && choices.encoding);
        resizeHint.Text(to_hstring(cine::resizeSettingsSummary(settings)));
        resizeHint.Visibility(choices.encoding ? Visibility::Visible : Visibility::Collapsed);
        const auto values = settings.values();
        for (const auto &[key, options] : choices.options)
        {
            auto input = settingControls.at(key).as<ComboBox>();
            if (updateValues)
            {
                // Opening a popup moves focus and calls readSettings. Replacing
                // unchanged items here closes the popup before the user can choose.
                bool changed = input.Items().Size() != options.size();
                for (uint32_t index = 0; !changed && index < input.Items().Size(); ++index)
                {
                    auto item = input.Items().GetAt(index).as<ComboBoxItem>();
                    changed = to_string(unbox_value<hstring>(item.Tag())) != options[index].first ||
                              to_string(unbox_value<hstring>(item.Content())) != cine::ui::tr(options[index].second.c_str());
                }
                if (changed)
                {
                    input.Items().Clear();
                    for (const auto &[value, title] : options)
                    {
                        ComboBoxItem item;
                        item.ContentTemplate(input.ItemTemplate());
                        item.Content(box_value(to_hstring(cine::ui::tr(title.c_str()))));
                        item.Tag(box_value(to_hstring(value)));
                        input.Items().Append(item);
                    }
                }
                if (changed || fields.at(key).read() != values.at(key))
                    fields.at(key).write(values.at(key));
            }
            input.IsEnabled(!queue.busy() && options.size() > 1);
        }
        for (const auto &[key, enabled] : std::vector<std::pair<std::string, bool>>{
                 {"quality", choices.quality}, {"bitrate", choices.bitrate},
                 {"minRate", choices.minimumRate}, {"maxRate", choices.maximumRate},
                 {"bufferSize", choices.buffer}, {"twoPass", choices.twoPass},
                 {"nvencMultipass", choices.nvencMultipass}})
            settingControls.at(key).IsEnabled(!queue.busy() && enabled);
        for (const auto &[key, applicable] : std::array<std::pair<const char *, bool>, 5>{{
                 {"quality", choices.quality}, {"bitrate", choices.bitrate},
                 {"minRate", choices.minimumRate}, {"maxRate", choices.maximumRate},
                 {"bufferSize", choices.buffer}}})
            settingControls.at(key).Visibility(applicable ? Visibility::Visible : Visibility::Collapsed);
        settingControls.at("quality").as<ComboBox>().Header(box_value(to_hstring(cine::ui::tr(choices.qualityLabel))));
        settingControls.at("bitrate").as<ComboBox>().Header(box_value(to_hstring(cine::ui::tr(choices.bitrateLabel))));
        const bool audioIncluded = settings.audio != "none";
        for (const auto *key : {"codec", "profile", "level", "pixelFormat", "speed", "subtitle"})
            settingControls.at(key).Visibility(settings.audioOnly() ? Visibility::Collapsed : Visibility::Visible);
        audioCopyHint.Visibility(settings.audioCopyConflictsWithProcessing() ? Visibility::Visible : Visibility::Collapsed);
        resetAudioProcessing.Visibility(audioCopyHint.Visibility());
        resetAudioProcessing.IsEnabled(!queue.busy());
        for (const auto &[key, applicable] : std::array<std::pair<const char *, bool>, 4>{{
                 {"audioBitrate", settings.usesAudioBitrate()}, {"sampleRate", audioIncluded},
                 {"channels", audioIncluded}, {"audioFilter", audioIncluded}}})
        {
            const auto field = settingControls.at(key);
            field.IsEnabled(!queue.busy() && applicable);
            field.Visibility(applicable ? Visibility::Visible : Visibility::Collapsed);
        }
        if (updateValues)
            for (const auto *key : {"twoPass", "nvencMultipass"})
                fields.at(key).write(values.at(key));
        for (const auto *key : {"width", "height", "fps", "frameRateMode", "squarePixels",
                 "cropLeft", "cropRight", "cropTop", "cropBottom", "videoFilter", "videoOptions",
                 "colorPrimaries", "colorTransfer", "colorSpace", "colorRange",
                 "convertPrimaries", "convertTransfer", "convertSpace"})
        {
            const bool applicable = std::string_view(key) != "frameRateMode" || settings.fps > 0;
            settingControls.at(key).IsEnabled(!queue.busy() && choices.encoding && applicable);
            if (updateValues && !choices.encoding)
                fields.at(key).write(values.at(key));
        }
    }
    catch (...)
    {
        writingSettings = wasWriting;
        throw;
    }
    writingSettings = wasWriting;
}

void MainWindow::OnSettingCategory(
    Windows::Foundation::IInspectable const &, SelectionChangedEventArgs const &args)
{
    const auto index = SettingCategory().SelectedIndex();
    if (index < 0 && args.RemovedItems().Size())
    {
        SettingCategory().SelectedItem(args.RemovedItems().GetAt(0));
        return;
    }
    if (index < 0 || size_t(index) >= settingGroups.size())
        return;
    workspace.exportSection = settingSectionIds[index];
    const auto host = SettingsHost();
    if (settingGroups[index].Parent() == host)
        return;

    const auto scroll = SettingsScroll();
    const auto previous = std::find_if(settingGroups.begin(), settingGroups.end(),
        [&](const auto &group) { return group.Parent() == host; });
    if (previous != settingGroups.end())
        settingScrollOffsets[std::distance(settingGroups.begin(), previous)] = scroll.VerticalOffset();
    host.Children().Clear();
    host.Children().Append(settingGroups[index]);
    const auto offset = settingScrollOffsets[index];
    if (scroll.XamlRoot())
        scroll.UpdateLayout();
    scroll.ChangeView(nullptr, offset, nullptr, true);
}

void MainWindow::readSettings()
{
    if (writingSettings)
        return;
    const auto previous = settings.values();
    auto values = settings.values();
    for (const auto &[key, field] : fields)
        values[key] = field.read();
    const auto requestedCodec = std::stoi(values.at("codec"));
    if (requestedCodec != settings.codec)
        if (const auto reason = cine::codecUnavailableReason(requestedCodec); !reason.empty())
        {
            writingSettings = true;
            fields.at("codec").write(std::to_string(settings.codec));
            writingSettings = false;
            showError(cine::presetUnavailableHelp(cine::codecs().at(requestedCodec), reason, true));
            return;
        }
    values["outputDirectory"] = to_string(OutputDirectory().Text());
    settings.assign(values);
    if (settings.outputDirectory != previous.at("outputDirectory"))
        updateOutputFolderHint();
    refreshEncodingChoices();
    if (cine::presetSettingsChanged(previous, settings.values(), workspace.selectedPreset))
    {
        activePreset = "Custom settings";
        workspace.selectedPreset.clear();
        PresetTree().SelectedNode(nullptr);
        updatePresetActions();
        updatePresetSummary();
    }
}

void MainWindow::updatePresetSummary()
{
    const auto summary = to_hstring(workspace.selectedPreset.empty()
                                       ? cine::ui::tr("Custom settings")
                                       : cine::ui::tr("Preset: ") + activePreset);
    ActivePresetLabel().Text(summary);
    const bool hasAppliedPreset = !workspace.selectedPreset.empty();
    const auto applied = hasAppliedPreset ? to_hstring(cine::ui::tr("Applied: ") + activePreset) : hstring{};
    PresetSelectionLabel().Text(applied);
    ToolTipService::SetToolTip(PresetSelectionLabel(), hasAppliedPreset ? box_value(applied) : nullptr);
    PresetSelectionBar().Visibility(hasAppliedPreset ? Visibility::Visible : Visibility::Collapsed);
    const auto container = to_hstring(cine::exportContainerCaption(settings));
    ExportContainerLabel().Text(container);
    const auto choiceLabel = [&](const char *key, const std::string &fallback)
    {
        const auto item = settingControls.at(key).as<ComboBox>().SelectedItem().try_as<ComboBoxItem>();
        return item ? unbox_value<hstring>(item.Content()) : to_hstring(fallback);
    };
    const auto &video = cine::codecs().at(settings.codec);
    const auto exportDetails = to_hstring(cine::exportSettingsDetails(settings, video.name,
        to_string(choiceLabel("audio", settings.audio)), to_string(choiceLabel("subtitle", settings.subtitle))));
    ToolTipService::SetToolTip(ExportContainerLabel(), box_value(exportDetails));
    Automation::AutomationProperties::SetName(ExportContainerLabel(), exportDetails);
    const bool copyVideo = video.video.mode == cine::Job::StreamMode::Copy;
    VideoCopyHint().Text(settingCaption(settings.audioOnly() ? L"This container exports audio only." :
        L"Video stream copy preserves source quality and bitrate. Choose a video encoder to adjust these or resize."));
    VideoCopyHint().Visibility(copyVideo || settings.audioOnly() ? Visibility::Visible : Visibility::Collapsed);
    ToolTipService::SetToolTip(ActivePresetLabel(), box_value(
        hasAppliedPreset ? summary + L"\n" + settingCaption(L"Show applied preset (Ctrl+Shift+A)") : summary));
}

void MainWindow::writeSettings()
{
    writingSettings = true;
    try
    {
        refreshEncodingChoices();
        const auto values = settings.values();
        for (const auto &[key, field] : fields)
            field.write(values.at(key));
        OutputDirectory().Text(to_hstring(settings.outputDirectory));
    }
    catch (...)
    {
        writingSettings = false;
        throw;
    }
    writingSettings = false;
    updateOutputFolderHint();
    updatePresetSummary();
    if (const auto reason = cine::codecUnavailableReason(settings.codec); !reason.empty())
        showError(reason + ". Select a supported codec variant in Video settings.");
}

bool MainWindow::presetSearchMatches(const std::string &text, const std::vector<std::string> &terms)
{
    if (terms.empty())
        return true;
    const auto name = to_hstring(text);
    return std::all_of(terms.begin(), terms.end(), [&](const auto &term)
    {
        const auto query = to_hstring(term);
        return FindNLSStringEx(LOCALE_NAME_INVARIANT, FIND_FROMSTART | NORM_IGNORECASE,
                   name.c_str(), int(name.size()), query.c_str(), int(query.size()),
                   nullptr, nullptr, nullptr, 0) >= 0;
    });
}

void MainWindow::refreshPresets()
{
    renderedPresetQuery = PresetSearch().Text();
    if (!presetsFiltered)
    {
        for (const auto &root : PresetTree().RootNodes())
        {
            const auto name = unbox_value<hstring>(root.Content().as<TextBlock>().Tag());
            presetExpansion[name] = root.IsExpanded();
            if (name == L"System Presets")
                for (const auto &group : root.Children())
                    presetExpansion[unbox_value<hstring>(group.Content().as<TextBlock>().Tag())] = group.IsExpanded();
        }
    }
    PresetTree().RootNodes().Clear();
    presetNodes.clear();
    try
    {
        const auto terms = cine::presetSearchTerms(to_string(renderedPresetQuery));
        presetsFiltered = !terms.empty();
        const auto expanded = [&](const hstring &name, bool defaultExpanded)
        {
            const auto previous = presetExpansion.find(name);
            return presetsFiltered || (previous == presetExpansion.end() ? defaultExpanded : previous->second);
        };
        const auto matches = [&](const std::string &text) { return presetSearchMatches(text, terms); };
        TreeViewNode selected{nullptr};
        const auto folder = configDirectory / L"presets";
        const auto presetLabel = [](const std::string &name, const std::string &reason,
                                     const std::string &description = {})
        {
            TextBlock label;
            label.Text(to_hstring(reason.empty() ? name : name + " (" + cine::ui::tr("unavailable") + ")"));
            label.TextTrimming(TextTrimming::CharacterEllipsis);
            auto details = name;
            if (!description.empty())
                details += "\n" + description;
            if (!reason.empty())
                details += "\n" + reason;
            TextBlock tooltip;
            tooltip.Text(to_hstring(details));
            tooltip.TextWrapping(TextWrapping::Wrap);
            tooltip.MaxWidth(420);
            ToolTipService::SetToolTip(label, tooltip);
            if (!reason.empty())
                label.Style(Application::Current().Resources().Lookup(box_value(L"UnavailablePresetText")).as<Style>());
            if (!reason.empty() || !description.empty())
                Automation::AutomationProperties::SetHelpText(label, to_hstring(reason.empty() ? description : reason));
            return label;
        };
        const auto groupLabel = [&](const char *id)
        {
            auto label = presetLabel(cine::ui::tr(id), "");
            label.Style(Application::Current().Resources().Lookup(box_value(L"PresetGroupText")).as<Style>());
            label.Tag(box_value(to_hstring(id)));
            return label;
        };
        TreeViewNode user;
        user.Content(groupLabel("User Presets"));
        user.IsExpanded(expanded(L"User Presets", true));
        std::vector<fs::path> paths;
        if (!configDirectory.empty() && fs::is_directory(folder))
            for (const auto &item : fs::directory_iterator(folder))
                if (item.is_regular_file() && item.path().extension() == L".xml")
                    paths.push_back(item.path());
        std::sort(paths.begin(), paths.end());
        for (const auto &path : paths)
        {
            if (!matches(path.stem().u8string() + " User Presets " + cine::ui::tr("User Presets")))
                continue;
            TreeViewNode item;
            item.Content(presetLabel(path.stem().u8string(), ""));
            user.Children().Append(item);
            presetNodes.emplace_back(item, path.u8string());
            if (workspace.selectedPreset == workspace.userPreset(path))
            {
                selected = item;
                activePreset = path.stem().u8string();
            }
        }
        if (!presetsFiltered || user.Children().Size() != 0)
            PresetTree().RootNodes().Append(user);
        TreeViewNode system;
        system.Content(groupLabel("System Presets"));
        system.IsExpanded(expanded(L"System Presets", true));
        std::map<std::string, TreeViewNode> groups;
        for (size_t index = 0; index < cine::codecs().size(); ++index)
        {
            const auto &preset = cine::codecs()[index];
            const std::string group = cine::presetGroup(preset);
            if (!matches(cine::presetSearchText(preset, group)))
                continue;
            if (!groups.count(group))
            {
                TreeViewNode node;
                node.Content(groupLabel(group.c_str()));
                node.IsExpanded(expanded(to_hstring(group), false));
                groups.emplace(group, node);
                system.Children().Append(node);
            }
            TreeViewNode item;
            const auto reason = cine::codecUnavailableReason(int(index));
            item.Content(presetLabel(preset.name, cine::presetUnavailableHelp(preset, reason),
                cine::presetEncoderDescription(preset)));
            groups.at(group).Children().Append(item);
            presetNodes.emplace_back(item, "codec:" + std::to_string(index));
            if (reason.empty() && workspace.selectedPreset == workspace.systemPreset(int(index)))
            {
                if (!presetExpansion.count(to_hstring(group)))
                    groups.at(group).IsExpanded(true);
                selected = item;
                activePreset = preset.name;
            }
        }
        if (!presetsFiltered || !groups.empty())
            PresetTree().RootNodes().Append(system);
        const bool noMatches = presetsFiltered && presetNodes.empty();
        PresetTree().Visibility(noMatches ? Visibility::Collapsed : Visibility::Visible);
        PresetEmpty().Visibility(noMatches ? Visibility::Visible : Visibility::Collapsed);
        std::string unavailableHelp;
        if (presetsFiltered && presetNodes.size() == 1 &&
            !presetCodecUnavailableReason(presetNodes.front().second).empty())
        {
            const auto label = presetNodes.front().first.Content().as<TextBlock>();
            unavailableHelp = to_string(Automation::AutomationProperties::GetHelpText(label));
        }
        const auto searchHelp = to_hstring(cine::presetSearchHelp(presetsFiltered, presetNodes.size(), unavailableHelp));
        ToolTipService::SetToolTip(PresetSearch(), box_value(searchHelp));
        // Highlighting a restored row must not reapply preset defaults.
        PresetTree().SelectedNode(selected);
        if (!presetsFiltered && std::exchange(revealPresetAfterSearch, false) && selected)
        {
            const auto key = workspace.selectedPreset;
            PresetTree().DispatcherQueue().TryEnqueue([weak = get_weak(), key]
            {
                if (const auto self = weak.get(); self && !self->presetsFiltered &&
                    self->workspace.selectedPreset == key)
                    self->scrollToSelectedPreset();
            });
        }
        if (!selected && !presetsFiltered)
        {
            workspace.selectedPreset.clear();
            activePreset = "Custom settings";
        }
        updatePresetActions();
        updatePresetSummary();
    }
    catch (...)
    {
        reportException("Preset Browser: ");
    }
}

void MainWindow::loadPreset()
{
    const auto selected = PresetTree().SelectedNode();
    const auto found = std::find_if(presetNodes.begin(), presetNodes.end(),
        [&](const auto &item)
        {
            return item.first == selected;
        });
    if (found == presetNodes.end())
    {
        showError("Select an encoding preset in the Preset Browser");
        return;
    }
    // readSettings may clear the old highlight when export fields were edited.
    const auto node = found->first;
    const auto key = found->second;
    const bool systemPreset = key.rfind("codec:", 0) == 0;
    const auto codec = systemPreset ? std::stoi(key.substr(6)) : -1;
    if (systemPreset)
        if (const auto reason = cine::codecUnavailableReason(codec); !reason.empty())
        {
            showError(cine::presetUnavailableHelp(cine::codecs().at(codec), reason, true));
            return;
        }
    readSettings();
    // Keep the requested row selected even if the preset cannot be applied.
    PresetTree().SelectedNode(node);
    auto next = settings;
    if (systemPreset)
    {
        next.selectSystemPreset(codec);
    }
    else
    {
        next.load(key);
    }
    if (const auto reason = cine::codecUnavailableReason(next.codec); !reason.empty())
        throw std::runtime_error(cine::presetUnavailableHelp(cine::codecs().at(next.codec), reason, true));
    settings = std::move(next);
    activePreset = systemPreset ? cine::codecs().at(codec).name : fs::u8path(key).stem().u8string();
    workspace.selectedPreset = systemPreset ? workspace.systemPreset(codec)
                                                        : workspace.userPreset(fs::u8path(key));
    writeSettings();
    PresetTree().SelectedNode(node);
    if (presetsFiltered)
    {
        revealPresetAfterSearch = true;
        presetExpansion[systemPreset ? L"System Presets" : L"User Presets"] = true;
        if (systemPreset)
            presetExpansion[to_hstring(cine::presetGroup(cine::codecs().at(codec)))] = true;
    }
    if (settings.audioOnly())
    {
        selectExportSection("Audio & subtitles");
    }
    refreshQueue();
}

void MainWindow::OnPresetSearch(
    Windows::Foundation::IInspectable const &sender, TextChangedEventArgs const &)
{
    if (fields.empty() || closed || renderedPresetQuery == PresetSearch().Text())
        return;
    if (!sender)
    {
        refreshPresets();
        return;
    }
    if (presetSearchQueued)
        return;
    // Coalesce text changes before replacing the TreeView's realized nodes.
    presetSearchQueued = DispatcherQueue().TryEnqueue([weak = get_weak()]
    {
        if (const auto self = weak.get(); self && !self->closed)
        {
            self->presetSearchQueued = false;
            if (self->renderedPresetQuery != self->PresetSearch().Text())
                self->refreshPresets();
        }
    });
}

void MainWindow::OnPresetSearchKeyDown(
    Windows::Foundation::IInspectable const &sender, Input::KeyRoutedEventArgs const &args)
{
    if (args.Key() == Windows::System::VirtualKey::Escape && !PresetSearch().Text().empty())
    {
        PresetSearch().Focus(FocusState::Keyboard);
        PresetSearch().Text(L"");
        args.Handled(true);
        return;
    }
    if (sender != PresetSearch() || queue.busy() ||
        ((GetKeyState(VK_CONTROL) | GetKeyState(VK_SHIFT) | GetKeyState(VK_MENU)) & 0x8000))
        return;
    if ((args.Key() == Windows::System::VirtualKey::Down || args.Key() == Windows::System::VirtualKey::Enter) &&
        renderedPresetQuery != PresetSearch().Text())
        refreshPresets();
    if (!presetsFiltered)
        return;
    if (args.Key() == Windows::System::VirtualKey::Down && !presetNodes.empty())
    {
        const auto tree = PresetTree();
        tree.UpdateLayout();
        if (const auto result = tree.ContainerFromNode(presetNodes.front().first).try_as<Control>();
            result && result.Focus(FocusState::Keyboard))
        {
            args.Handled(true);
            return;
        }
        if (const auto group = tree.ContainerFromNode(tree.RootNodes().GetAt(0)).try_as<Control>())
            args.Handled(group.Focus(FocusState::Keyboard));
        return;
    }
    if (args.Key() == Windows::System::VirtualKey::Enter && presetNodes.size() == 1)
    {
        args.Handled(true);
        if (!args.KeyStatus().WasKeyDown)
            applySinglePresetSearchResult();
    }
}

void MainWindow::applySinglePresetSearchResult()
{
    if (queue.busy() || !presetsFiltered || presetNodes.size() != 1)
        return;
    if (const auto reason = presetCodecUnavailableReason(presetNodes.front().second); !reason.empty())
    {
        const auto codec = std::stoi(presetNodes.front().second.substr(6));
        showError(cine::presetUnavailableHelp(cine::codecs().at(codec), reason, true));
        return;
    }
    PresetTree().SelectedNode(presetNodes.front().first);
    OnAction(ApplyPresetMenuItem(), nullptr);
}

void MainWindow::OnPresetRowContextChanged(FrameworkElement const &row, DataContextChangedEventArgs const &args)
{
    const auto node = args.NewValue().try_as<TreeViewNode>();
    const auto label = node ? node.Content().try_as<TextBlock>() : nullptr;
    const auto original = label ? ToolTipService::GetToolTip(label).try_as<TextBlock>() : nullptr;
    Automation::AutomationProperties::SetHelpText(row,
        label ? Automation::AutomationProperties::GetHelpText(label) : hstring{});
    if (!original)
    {
        ToolTipService::SetToolTip(row, nullptr);
        return;
    }
    TextBlock tooltip;
    tooltip.Text(original.Text());
    tooltip.TextWrapping(original.TextWrapping());
    tooltip.MaxWidth(original.MaxWidth());
    ToolTipService::SetToolTip(row, tooltip);
}

void MainWindow::OnPresetInvoked(TreeView const &, TreeViewItemInvokedEventArgs const &args)
{
    if (queue.busy())
        return;
    auto node = args.InvokedItem().try_as<TreeViewNode>();
    if (node && std::any_of(presetNodes.begin(), presetNodes.end(),
                    [&](const auto &item)
                    {
                        return item.first == node;
                    }))
    {
        PresetTree().SelectedNode(node);
        try
        {
            loadPreset();
        }
        catch (...)
        {
            reportException();
        }
    }
}

void MainWindow::OnSettingsChanged(
    Windows::Foundation::IInspectable const &sender, RoutedEventArgs const &)
{
    if (writingSettings || fields.empty() || queue.busy())
        return;
    try
    {
        const auto before = settings.values();
        readSettings();
        if (sender == OutputDirectory() && settings.outputDirectory == before.at("outputDirectory"))
            updateOutputFolderHint();
        if (before != settings.values())
            refreshQueue();
    }
    catch (...)
    {
        reportException();
    }
}

const std::string *MainWindow::selectedUserPreset()
{
    const auto selected = PresetTree().SelectedNode();
    const auto found = std::find_if(presetNodes.begin(), presetNodes.end(),
        [&](const auto &node)
        {
            return node.first == selected && node.second.rfind("codec:", 0) != 0;
        });
    return found == presetNodes.end() ? nullptr : &found->second;
}

void MainWindow::updatePresetActions()
{
    const bool editable = !queue.busy();
    const auto selected = PresetTree().SelectedNode();
    const auto item = std::find_if(presetNodes.begin(), presetNodes.end(),
        [&](const auto &entry) { return entry.first == selected; });
    const auto unavailable = item == presetNodes.end() ? std::string{} : presetCodecUnavailableReason(item->second);
    ApplyPresetMenuItem().IsEnabled(editable && item != presetNodes.end() && unavailable.empty());
    Automation::AutomationProperties::SetHelpText(ApplyPresetMenuItem(), to_hstring(unavailable));
    ShowAppliedPresetMenuItem().IsEnabled(editable && !workspace.selectedPreset.empty());
    ClearPresetSearchButton().IsEnabled(editable);
    SavePresetMenuItem().IsEnabled(editable);
    SavePresetButton().IsEnabled(editable);
    const bool userPresetSelected = selectedUserPreset() != nullptr;
    ImportPresetMenuItem().IsEnabled(editable);
    ExportPresetMenuItem().IsEnabled(editable && userPresetSelected);
    PresetTransferButton().IsEnabled(editable);
    ExportPresetPanelItem().IsEnabled(ExportPresetMenuItem().IsEnabled());
    DeletePresetButton().IsEnabled(editable && userPresetSelected);
    const auto locked = settingCaption(L"Preset controls are unavailable while the queue is running.");
    Automation::AutomationProperties::SetHelpText(PresetSearch(), editable ?
        unbox_value_or<hstring>(ToolTipService::GetToolTip(PresetSearch()), L"") : locked);
    Automation::AutomationProperties::SetHelpText(SavePresetButton(),
        editable ? settingCaption(L"Save current export settings as a preset.") : locked);
    Automation::AutomationProperties::SetHelpText(DeletePresetButton(),
        !editable ? locked : settingCaption(userPresetSelected ? L"Delete the selected user preset" : L"Select a user preset to delete"));
}

void MainWindow::OnPresetSelectionChanged(TreeView const &, TreeViewSelectionChangedEventArgs const &)
{
    updatePresetActions();
}

void MainWindow::deleteUserPreset(const fs::path &path)
{
    fs::remove(path);
    if (workspace.selectedPreset == workspace.userPreset(path))
    {
        workspace.selectedPreset.clear();
        activePreset = "Custom settings";
    }
    refreshPresets();
    refreshQueue();
    PresetSearch().Focus(FocusState::Programmatic);
}

fire_and_forget MainWindow::showAppSettings()
{
    if (dialogOpen || pickerOpen || queue.busy())
        co_return;
    auto lifetime = get_strong();
    dialogOpen = true;
    try
    {
        auto naming = settings.outputNaming;
        StackPanel form;
        form.Spacing(10);
        const auto choice = [&](const wchar_t *label, const wchar_t *first, const wchar_t *second, bool selected)
        {
            ComboBox control;
            control.Header(box_value(settingCaption(label)));
            control.Items().Append(box_value(settingCaption(first)));
            control.Items().Append(box_value(settingCaption(second)));
            control.SelectedIndex(selected ? 1 : 0);
            control.HorizontalAlignment(HorizontalAlignment::Stretch);
            form.Children().Append(control);
            return control;
        };
        const auto field = [&](const wchar_t *label, const std::string &value)
        {
            TextBox control;
            styleSingleLineInput(control);
            control.Header(box_value(settingCaption(label)));
            control.Text(to_hstring(value));
            form.Children().Append(control);
            return control;
        };
        const auto nameMode = choice(L"Filename", L"Current filename", L"Custom filename", naming.useCustomName);
        nameMode.Name(L"OutputNameMode");
        const auto customName = field(L"Custom filename", naming.customName);
        customName.Name(L"OutputCustomName");
        customName.IsEnabled(naming.useCustomName);
        nameMode.SelectionChanged([customName](auto const &sender, auto const &)
        {
            customName.IsEnabled(sender.template as<ComboBox>().SelectedIndex() == 1);
        });
        const auto suffixMode = choice(L"Suffix", L"By name and index", L"By time and date", naming.useTimestamp);
        suffixMode.Name(L"OutputSuffixMode");
        const auto suffix = field(L"Custom suffix", naming.suffix);
        suffix.Name(L"OutputManualSuffix");
        form.Children().RemoveAtEnd();
        Grid suffixFields;
        TextBox timestampFormat;
        styleSingleLineInput(timestampFormat);
        timestampFormat.Name(L"OutputTimestampFormat");
        timestampFormat.Header(box_value(settingCaption(L"Custom suffix")));
        timestampFormat.Text(L"_hhmmss_MMddyyyy");
        timestampFormat.IsEnabled(false);
        suffixFields.Children().Append(suffix);
        suffixFields.Children().Append(timestampFormat);
        form.Children().Append(suffixFields);
        TextBlock validation;
        validation.TextWrapping(TextWrapping::Wrap);
        Automation::AutomationProperties::SetLiveSetting(validation, Automation::Peers::AutomationLiveSetting::Polite);
        form.Children().Append(validation);
        ContentDialog dialog;
        dialog.Name(L"OutputNamingDialog");
        dialog.XamlRoot(Root().XamlRoot());
        dialog.Title(box_value(settingCaption(L"Settings")));
        dialog.Content(form);
        dialog.PrimaryButtonText(settingCaption(L"Save"));
        dialog.CloseButtonText(settingCaption(L"Cancel"));
        dialog.DefaultButton(ContentDialogButton::Primary);
        const auto opened = dialog.Opened(auto_revoke, [nameMode](auto const &, auto const &)
        {
            nameMode.Focus(FocusState::Programmatic);
        });
        const auto updatePreview = [&]
        {
            naming = {nameMode.SelectedIndex() == 1, suffixMode.SelectedIndex() == 1,
                to_string(customName.Text()), to_string(suffix.Text())};
            suffix.Visibility(naming.useTimestamp ? Visibility::Collapsed : Visibility::Visible);
            timestampFormat.Visibility(naming.useTimestamp ? Visibility::Visible : Visibility::Collapsed);
            const auto *issue = naming.validationError();
            dialog.IsPrimaryButtonEnabled(!issue);
            validation.Text(issue ? to_hstring(cine::ui::tr(issue)) : to_hstring(cine::ui::formatText("Example: {}",
                {naming.stem(fs::path("video.mp4")) + "." + settings.container})));
        };
        const auto nameModeChanged = nameMode.SelectionChanged(auto_revoke, [&](auto const &, auto const &) { updatePreview(); });
        const auto suffixModeChanged = suffixMode.SelectionChanged(auto_revoke, [&](auto const &, auto const &) { updatePreview(); });
        const auto nameChanged = customName.TextChanging(auto_revoke, [&](auto const &, auto const &) { updatePreview(); });
        const auto suffixChanged = suffix.TextChanging(auto_revoke, [&](auto const &, auto const &) { updatePreview(); });
        updatePreview();
        if (co_await dialog.ShowAsync() == ContentDialogResult::Primary)
        {
            if (!configDirectory.empty())
                naming.save((configDirectory / L"output-naming.xml").u8string());
            settings.outputNaming = std::move(naming);
            refreshQueue();
        }
    }
    catch (...)
    {
        reportException();
    }
    dialogOpen = false;
}

fire_and_forget MainWindow::deletePreset()
{
    if (dialogOpen || pickerOpen || queue.busy())
        co_return;
    auto lifetime = get_strong();
    dialogOpen = true;
    try
    {
        const auto *preset = selectedUserPreset();
        if (!preset)
            showError("Select a user preset to delete");
        else
        {
            const auto path = fs::u8path(*preset);
            ContentDialog dialog;
            dialog.XamlRoot(Root().XamlRoot());
            dialog.Title(box_value(settingCaption(L"Delete this preset?")));
            dialog.Content(box_value(to_hstring(path.stem().u8string()) +
                L"\n" + settingCaption(L"Current export settings will be kept.")));
            dialog.PrimaryButtonText(settingCaption(L"Delete"));
            dialog.CloseButtonText(settingCaption(L"Cancel"));
            dialog.DefaultButton(ContentDialogButton::Close);
            if (co_await dialog.ShowAsync() == ContentDialogResult::Primary)
                deleteUserPreset(path);
        }
    }
    catch (...)
    {
        reportException();
    }
    dialogOpen = false;
}

void MainWindow::saveUserPreset(const fs::path &path)
{
    settings.save(path.u8string());
    activePreset = path.stem().u8string();
    workspace.selectedPreset = workspace.userPreset(path);
    PresetSearch().Text(L"");
    refreshPresets();
    const auto tree = PresetTree();
    if (const auto selected = tree.SelectedNode())
    {
        if (const auto group = selected.Parent())
            group.IsExpanded(true);
        const auto key = workspace.selectedPreset;
        tree.DispatcherQueue().TryEnqueue([weak = get_weak(), key]
        {
            if (const auto self = weak.get(); self && self->workspace.selectedPreset == key)
                self->scrollToSelectedPreset();
        });
    }
    refreshQueue();
}

fire_and_forget MainWindow::transferPreset(bool importing)
{
    if (dialogOpen || pickerOpen || queue.busy() || configDirectory.empty())
        co_return;
    fs::path selectedPath;
    if (!importing)
    {
        const auto *selected = selectedUserPreset();
        if (!selected)
            co_return;
        selectedPath = fs::u8path(*selected);
    }
    auto lifetime = get_strong();
    pickerOpen = true;
    try
    {
        namespace Pickers = winrt::Microsoft::Windows::Storage::Pickers;
        if (importing)
        {
            Pickers::FileOpenPicker picker(AppWindow().Id());
            picker.FileTypeFilter().Append(L".xml");
            picker.CommitButtonText(settingCaption(L"Import"));
            const auto file = co_await picker.PickSingleFileAsync();
            if (file && !closed && !queue.busy())
            {
                const auto source = fs::u8path(to_string(file.Path()));
                const auto target = cine::importUserPresetFile(source, configDirectory / L"presets");
                if (!ShowBrowsers().IsChecked())
                {
                    ShowBrowsers().IsChecked(true);
                    setBrowsersVisible(true);
                }
                showCompactPage(CompactPage::Browsers);
                PresetSearch().Text(L"");
                refreshPresets();
                const auto importedNode = std::find_if(presetNodes.begin(), presetNodes.end(),
                    [&](const auto &entry) { return entry.second == target.u8string(); });
                if (importedNode != presetNodes.end())
                {
                    importedNode->first.Parent().IsExpanded(true);
                    const auto tree = PresetTree();
                    tree.SelectedNode(importedNode->first);
                    tree.DispatcherQueue().TryEnqueue([weak = get_weak(), node = importedNode->first]
                    {
                        if (const auto self = weak.get(); self && !self->closed &&
                            self->PresetTree().SelectedNode() == node)
                        {
                            self->PresetTree().Focus(FocusState::Programmatic);
                            self->scrollToSelectedPreset();
                        }
                    });
                }
                showTransientStatus(cine::ui::formatText("Imported preset: {}", {target.stem().u8string()}), L"PresetImport");
            }
        }
        else
        {
            cine::EncodingSettings exported;
            exported.load(selectedPath.u8string());
            Pickers::FileSavePicker picker(AppWindow().Id());
            picker.CommitButtonText(settingCaption(L"Export"));
            picker.DefaultFileExtension(L".xml");
            picker.SuggestedFileName(selectedPath.stem().wstring());
            picker.FileTypeChoices().Insert(settingCaption(L"Encoding preset"), single_threaded_vector<hstring>({L".xml"}));
            const auto file = co_await picker.PickSaveFileAsync();
            if (file && !closed && !queue.busy())
            {
                const auto target = fs::u8path(to_string(file.Path()));
                std::error_code error;
                if (fs::equivalent(selectedPath.parent_path(), target.parent_path(), error) ||
                    fs::equivalent(selectedPath, target, error))
                    throw std::runtime_error(cine::ui::tr("Choose a destination outside the Cine Encoder preset library."));
                cine::exportUserPresetFile(std::move(exported), target.u8string());
                showTransientStatus(cine::ui::formatText("Exported preset: {}", {target.filename().u8string()}), L"PresetExport");
            }
        }
    }
    catch (...)
    {
        if (!closed)
            reportException(cine::ui::tr(importing ? "Import preset: " : "Export preset: "));
    }
    pickerOpen = false;
}

fire_and_forget MainWindow::savePreset()
{
    if (dialogOpen || pickerOpen || queue.busy() || configDirectory.empty())
        co_return;
    auto lifetime = get_strong();
    dialogOpen = true;
    try
    {
        readSettings();
        TextBox name;
        styleSingleLineInput(name);
        name.PlaceholderText(settingCaption(L"Preset name"));
        Automation::AutomationProperties::SetName(name, name.PlaceholderText());
        TextBlock nameHint;
        nameHint.TextWrapping(TextWrapping::Wrap);
        nameHint.Visibility(Visibility::Collapsed);
        Automation::AutomationProperties::SetLiveSetting(nameHint, Automation::Peers::AutomationLiveSetting::Polite);
        StackPanel dialogBody;
        dialogBody.Spacing(6);
        dialogBody.Children().Append(name);
        dialogBody.Children().Append(nameHint);
        ContentDialog dialog;
        dialog.XamlRoot(Root().XamlRoot());
        dialog.Title(box_value(settingCaption(L"Save preset")));
        dialog.Content(dialogBody);
        dialog.PrimaryButtonText(settingCaption(L"Save"));
        dialog.CloseButtonText(settingCaption(L"Cancel"));
        dialog.DefaultButton(ContentDialogButton::Primary);
        dialog.IsPrimaryButtonEnabled(false);
        const auto nameIssue = [](const hstring &text) -> const wchar_t *
        {
            const std::wstring_view value(text);
            if (value.find_first_not_of(L" \t\r\n") == std::wstring_view::npos)
                return L"Enter a preset name.";
            if (value.size() > 100)
                return L"Use 100 characters or fewer.";
            if (value.find_first_of(L"<>:\"/\\|?*\r\n") != std::wstring_view::npos ||
                value.back() == L'.' || value.back() == L' ')
                return L"Remove filename punctuation, trailing spaces or dots.";
            return nullptr;
        };
        name.TextChanged([weakDialog = make_weak(dialog), weakHint = make_weak(nameHint), nameIssue]
            (const IInspectable &sender, const TextChangedEventArgs &)
        {
            const auto input = sender.as<TextBox>();
            const auto text = input.Text();
            const auto *issue = nameIssue(text);
            if (const auto current = weakDialog.get())
                current.IsPrimaryButtonEnabled(!issue);
            const auto message = issue ? settingCaption(issue) : hstring{};
            if (const auto hint = weakHint.get())
            {
                const bool show = issue && !text.empty();
                hint.Text(show ? message : hstring{});
                hint.Visibility(show ? Visibility::Visible : Visibility::Collapsed);
            }
            Automation::AutomationProperties::SetHelpText(input, message);
        });
        if (co_await dialog.ShowAsync() == ContentDialogResult::Primary)
        {
            const auto text = name.Text();
            if (const auto *issue = nameIssue(text))
                throw std::runtime_error(to_string(settingCaption(issue)));
            const std::wstring value(text);
            const auto path = configDirectory / L"presets" / (value + L".xml");
            if (fs::exists(path))
            {
                ContentDialog replace;
                replace.XamlRoot(Root().XamlRoot());
                replace.Title(box_value(settingCaption(L"Replace this preset?")));
                replace.Content(box_value(name.Text()));
                replace.PrimaryButtonText(settingCaption(L"Replace"));
                replace.CloseButtonText(settingCaption(L"Cancel"));
                replace.DefaultButton(ContentDialogButton::Close);
                if (co_await replace.ShowAsync() != ContentDialogResult::Primary)
                {
                    dialogOpen = false;
                    co_return;
                }
            }
            saveUserPreset(path);
        }
    }
    catch (...)
    {
        reportException();
    }
    dialogOpen = false;
}
} // namespace winrt::CineEncoder::implementation
