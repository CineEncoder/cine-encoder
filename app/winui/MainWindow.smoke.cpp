// SPDX-License-Identifier: GPL-3.0-or-later
#include "pch.h"
#include "MainWindow.xaml.h"
#include "about.h"
#include "core/encoding_choices.h"
#include "preset_browser.h"
#include "media_browser.h"
#include "queue_feedback.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>
#include <winrt/Microsoft.UI.Input.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Automation.Peers.h>
#include <winrt/Microsoft.UI.Xaml.Automation.Provider.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.UI.ViewManagement.h>

using namespace winrt;
using namespace Windows::Storage;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
namespace fs = std::filesystem;

namespace winrt::CineEncoder::implementation
{
namespace
{
FrameworkElement presetSurface(DependencyObject const &parent, std::wstring_view name)
{
    using Media::VisualTreeHelper;
    for (int i = 0; i < VisualTreeHelper::GetChildrenCount(parent); ++i)
    {
        const auto child = VisualTreeHelper::GetChild(parent, i);
        if (auto element = child.try_as<FrameworkElement>();
            element && std::wstring_view(element.Name()) == name)
            return element;
        if (auto element = presetSurface(child, name))
            return element;
    }
    return nullptr;
}

Windows::Foundation::IAsyncAction saveWorkspaceImage(
    Media::Imaging::RenderTargetBitmap bitmap, fs::path path)
{
    const auto buffer = co_await bitmap.GetPixelsAsync();
    std::vector<uint8_t> pixels(buffer.Length());
    Windows::Storage::Streams::DataReader::FromBuffer(buffer).ReadBytes(pixels);
    auto folder = co_await StorageFolder::GetFolderFromPathAsync(path.parent_path().wstring());
    auto file = co_await folder.CreateFileAsync(
        path.filename().wstring(), CreationCollisionOption::ReplaceExisting);
    auto stream = co_await file.OpenAsync(FileAccessMode::ReadWrite);
    auto encoder = co_await Windows::Graphics::Imaging::BitmapEncoder::CreateAsync(
        Windows::Graphics::Imaging::BitmapEncoder::PngEncoderId(), stream);
    encoder.SetPixelData(Windows::Graphics::Imaging::BitmapPixelFormat::Bgra8,
        Windows::Graphics::Imaging::BitmapAlphaMode::Premultiplied, bitmap.PixelWidth(),
        bitmap.PixelHeight(), 96, 96, pixels);
    co_await encoder.FlushAsync();
}
} // namespace

void MainWindow::checkBatchSmoke()
{
    const hstring exportTrackTitle(L"Комментарий режиссёра — внешняя дорожка");
    const auto fail = [&](const char *reason)
    {
        std::fprintf(stderr, "WinUI queue smoke test: %s\n%s\n", reason, logText.c_str());
        ExitProcess(1);
    };
    const auto &entries = queue.entries();
    if (smokeRemoveAfterPreview)
    {
        if (smokeTicks >= 150)
            fail("The preview switching and removal test timed out");
        if (smokePreviewRemovalStep == 3)
        {
            if (entries.size() != 1 || selectedId != smokePreviewFailureId || previewId != selectedId ||
                QueueList().SelectedIndex() != 0 || QueueList().Items().Size() != 1)
                fail("Removing the first source after switching previews lost the remaining source");
            if (!mediaReady && PreviewRetryButton().Visibility() != Visibility::Visible)
                return;
            allowClose = true;
            Close();
            return;
        }
        if (entries.size() != 2)
            fail("Provide two media files for the preview removal test");
        if (std::any_of(entries.begin(), entries.end(), [](const auto &entry) { return entry->loading; }))
            return;
        if (smokePreviewRemovalStep == 0)
        {
            smokePreviewFailureId = entries.back()->id;
            QueueList().SelectedIndex(1);
        }
        else if (smokePreviewRemovalStep == 1)
        {
            const bool unavailable = PreviewRetryButton().Visibility() == Visibility::Visible;
            if (!unavailable && (smokePreviewUnavailable || !mediaReady))
                return;
            if (unavailable && player)
                fail("An unavailable preview left a media player attached");
            std::fprintf(stdout, "Second source preview: %s\n", unavailable ? "unavailable" : "ready");
            QueueList().SelectedIndex(0);
        }
        else
        {
            RemoveButton().Focus(FocusState::Programmatic);
            OnAction(RemoveButton(), nullptr);
            if (smokePreviewUnavailable && (PreviewRetryButton().Visibility() != Visibility::Visible ||
                mediaReady || player))
                fail("Selecting the remaining source reopened a preview that had already failed");
        }
        ++smokePreviewRemovalStep;
        return;
    }
    if (smokeRemoveFirst)
    {
        if (smokeBatchStarted)
        {
            if (smokeRemoveFirstFromMenu && entries.size() == 2 && smokeTicks < 100)
                return;
            if (entries.size() != 1 || !selected() || selectedId != entries.front()->id ||
                QueueList().SelectedIndex() != 0 || QueueList().Items().Size() != 1)
                fail("The selection or rows changed after removing the first source");
            allowClose = true;
            Close();
            return;
        }
        if (entries.size() != 2)
            fail("Provide two sources for the first-row removal test");
        if (std::any_of(entries.begin(), entries.end(), [](const auto &entry) { return entry->loading; }))
            return;
        const auto removed = entries.front()->id;
        const auto survivor = entries.back()->id;
        QueueList().SelectedIndex(0);
        focusQueueSelection(FocusState::Keyboard);
        if (smokeRemoveFirstFromMenu)
        {
            const auto row = QueueList().SelectedItem().as<ListViewItem>();
            const auto menu = row.ContextFlyout().as<MenuFlyout>();
            menu.ShowAt(row);
            for (const auto &item : menu.Items())
                if (unbox_value<hstring>(item.Tag()) == L"remove")
                {
                    Automation::Peers::MenuFlyoutItemAutomationPeer(item.as<MenuFlyoutItem>())
                        .GetPattern(Automation::Peers::PatternInterface::Invoke)
                        .as<Automation::Provider::IInvokeProvider>().Invoke();
                    smokeBatchStarted = true;
                    return;
                }
            fail("The first row did not offer a remove command");
        }
        OnAction(RemoveButton(), nullptr);
        if (entries.size() != 1 || queue.find(removed) || selectedId != survivor ||
            Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != QueueList().SelectedItem())
            fail("Removing the first source did not select and focus the next row");
        smokeBatchStarted = true;
        return;
    }
    if (entries.size() < 2)
        fail("Provide at least two disposable media inputs");
    if (smokeTicks >= 600)
        fail("The batch did not finish in time");
    if (!smokeBatchStarted)
    {
        if (smokeRemoveUnreadable)
        {
            if (std::any_of(entries.begin(), entries.end(), [](const auto &entry) { return entry->loading; }))
                return;
            const auto unreadable = cine::findUnreadableSource(entries);
            if (unreadable == entries.end() || !SelectUnreadableMenuItem().IsEnabled() || StartMenuItem().IsEnabled())
                fail("The unreadable source did not block the batch");
            const auto id = (*unreadable)->id;
            if (QueueStartTrackAction().Visibility() != Visibility::Visible ||
                unbox_value<hstring>(QueueStartTrackAction().Content()) != L"Review source" ||
                QueueStartHint().Text().empty() ||
                Automation::AutomationProperties::GetHelpText(QueueStartTrackAction()) != QueueStartHint().Text())
                fail("The unreadable source did not offer an inline review action");
            OnAction(QueueStartTrackAction(), nullptr);
            if (selectedId != id || EditorTabs().SelectedItem() != SourceTracksTab())
                fail("The unreadable source was not selected with its Source panel");
            const auto row = QueueList().SelectedItem().as<ListViewItem>();
            const auto tooltip = ToolTipService::GetToolTip(row).try_as<TextBlock>();
            if (!tooltip || tooltip.Text() != to_hstring((*unreadable)->path) ||
                queueRows.at(id).details.Children().GetAt(2).as<UIElement>().Visibility() != Visibility::Collapsed)
                fail("The unreadable source showed a planned output");
            const auto explanation = Automation::AutomationProperties::GetHelpText(row);
            if (explanation.empty() || TracksEmptyHint().Text() != explanation ||
                !TracksEmptyHint().IsTextSelectionEnabled())
                fail("The source inspection error was not available from the queue and Source panel");
            OnAction(RemoveSourceMenuItem(), nullptr);
            if (queue.find(id) || !StartMenuItem().IsEnabled())
                fail("The remaining jobs were not ready after removing the unreadable source");
            QueueList().SelectedIndex(0);
            smokeRemoveUnreadable = false;
            return;
        }
        if (!StartButton().IsEnabled())
            return;
        if (smokeExternalTracks)
        {
            if (!smokeExternalQueued)
            {
                queue.addExternal(entries.front()->id, {entries[1]->path});
                smokeExternalQueued = true;
                refreshQueue();
                return;
            }
            if (entries.front()->loading)
                return;
            const auto source = to_hstring("External: " +
                fs::u8path(entries[1]->path).filename().u8string());
            bool found = false;
            for (const auto &element : TracksPanel().Children())
            {
                const auto enabled = element.as<Grid>().Children().GetAt(0).as<CheckBox>();
                if (const auto label = enabled.Content().try_as<StackPanel>())
                    found = found || label.Children().GetAt(1).as<TextBlock>().Text() == source;
            }
            if (!found)
                fail("The external audio row did not identify its source file");
            const auto previousTab = EditorTabs().SelectedItem();
            EditorTabs().SelectedItem(SourceTracksTab());
            Root().UpdateLayout();
            const auto checkbox = TracksPanel().Children().GetAt(0).as<Grid>()
                                      .Children().GetAt(0).as<CheckBox>();
            const bool wasEnabled = checkbox.IsChecked().Value();
            const auto beforeToggle = TracksEmptyHint().Text();
            checkbox.Focus(FocusState::Programmatic);
            checkbox.IsChecked(!wasEnabled);
            if (TracksEmptyHint().Text() == beforeToggle ||
                entries.front()->tracks.front().enabled == wasEnabled ||
                Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != checkbox)
                fail("Toggling a track left the export summary stale or moved focus");
            checkbox.IsChecked(wasEnabled);
            const auto preferred = TracksPanel().Children().GetAt(0).as<Grid>()
                                       .Children().GetAt(3).as<CheckBox>();
            const auto disposition = entries.front()->tracks.front().track.disposition;
            const bool wasDefault = preferred.IsChecked().Value();
            preferred.IsChecked(!wasDefault);
            if (entries.front()->tracks.front().track.disposition != (disposition ^ 1))
                fail("Changing the Default checkbox did not update the track disposition");
            preferred.IsChecked(wasDefault);
            if (entries.front()->tracks.front().track.disposition != disposition)
                fail("Restoring the Default checkbox did not restore the track disposition");
            EditorTabs().SelectedItem(previousTab);

            const auto originalTracks = entries.front()->tracks;
            for (auto &track : entries.front()->tracks)
                track.enabled = track.track.type == cine::Job::MediaType::Audio;
            const auto savedAudioMode = settings.audio;
            const auto savedContainer = settings.container;
            settings.audio = "aac";
            settings.container = "webm";
            updateSourceTrackSummary(*entries.front());
            updateQueueProgress(*entries.front());
            const auto &audioRow = queueRows.at(entries.front()->id);
            const auto warningSource = to_hstring("For " +
                fs::u8path(entries.front()->path).filename().u8string() + "\n");
            if (audioRow.state.Text() != L"Check audio" ||
                std::wstring_view(Automation::AutomationProperties::GetHelpText(audioRow.item))
                    .find(L"cannot store AAC audio") == std::wstring_view::npos)
                fail("The audio compatibility warning was missing from the queue row");
            if (audioExportHint.Visibility() != Visibility::Visible ||
                std::wstring_view(audioExportHint.Text()).find(warningSource) != 0 ||
                std::wstring_view(audioExportHint.Text()).find(L"cannot store AAC audio") == std::wstring_view::npos ||
                TrackExportSettingsButton().Visibility() != Visibility::Visible)
                fail("Incompatible audio did not surface its warning in Export Settings");
            for (const auto &action : audioRow.item.ContextFlyout().as<MenuFlyout>().Items())
                if (unbox_value<hstring>(action.Tag()) == L"audio-subtitles-settings")
                    OnAction(action, nullptr);
            if (Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != settingControls.at("audio"))
                fail("The queue menu did not focus the incompatible audio setting");
            if (audioContainerLink.Visibility() != Visibility::Visible)
                fail("The audio compatibility warning did not offer container settings");
            const auto originalWarning = audioExportHint.Text();
            audioExportHint.Measure({210, 1000});
            const auto originalHeight = audioExportHint.DesiredSize().Height;
            audioExportHint.Text(L"For " + hstring(std::wstring(120, L'M')) + L".mp4\n" + originalWarning);
            audioExportHint.Measure({210, 1000});
            const auto longWarningSize = audioExportHint.DesiredSize();
            audioExportHint.Text(originalWarning);
            if (originalHeight <= 0 || longWarningSize.Width > 210 ||
                longWarningSize.Height <= originalHeight || audioExportHint.TextWrapping() != TextWrapping::Wrap)
                fail("A long source name did not fit the narrow audio compatibility warning");
            OnAction(audioContainerLink, nullptr);
            if (Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != settingControls.at("container"))
                fail("The audio compatibility warning did not focus the container setting");
            settings.container = "mkv";
            updateSourceTrackSummary(*entries.front());
            if (audioExportHint.Visibility() != Visibility::Collapsed ||
                audioContainerLink.Visibility() != Visibility::Collapsed)
                fail("A compatible container did not clear its audio warning");
            settings.audio = savedAudioMode;
            settings.container = savedContainer;
            const auto previousTwoPass = settings.twoPass;
            const auto previousRateMode = settings.rateMode;
            settings.rateMode = "bitrate";
            settings.twoPass = true;
            writeSettings();
            refreshQueue();
            if (StartButton().IsEnabled() || StartMenuItem().IsEnabled() ||
                queueRows.at(entries.front()->id).state.Text() != L"Video track needed")
                fail("Two-pass encoding without video did not block Start");
            if (unbox_value<hstring>(QueueStartTrackAction().Content()) != L"Edit tracks")
                fail("The two-pass warning did not offer to enable an available video track");
            auto &audioOnlyTracks = entries.front()->tracks;
            audioOnlyTracks.erase(std::remove_if(audioOnlyTracks.begin(), audioOnlyTracks.end(), [](const auto &selection)
                { return selection.track.type == cine::Job::MediaType::Video; }), audioOnlyTracks.end());
            refreshQueue();
            if (QueueStartTrackAction().Visibility() != Visibility::Visible ||
                unbox_value<hstring>(QueueStartTrackAction().Content()) != L"Edit rate control")
                fail("A source with no video did not offer to edit two-pass settings");
            const auto twoPassStatus = queueRows.at(entries.front()->id).state;
            const auto twoPassTooltip = unbox_value<hstring>(ToolTipService::GetToolTip(twoPassStatus));
            if (twoPassStatus.Text() != L"Check two-pass" ||
                std::wstring_view(twoPassTooltip).find(to_hstring(cine::twoPassRateControlHint)) == std::wstring_view::npos)
                fail("The queue row did not explain the two-pass conflict for a source without video");
            OnAction(QueueStartTrackAction(), nullptr);
            if (unbox_value<hstring>(SettingCategory().SelectedItem()) != L"Rate control" ||
                Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != settingControls.at("twoPass"))
                fail("The two-pass shortcut did not focus Two passes in Rate control");
            entries.front()->tracks = originalTracks;
            refreshQueue();
            if (!StartButton().IsEnabled() || !StartMenuItem().IsEnabled() ||
                queueRows.at(entries.front()->id).state.Text() != L"Ready")
                fail("Restoring video did not unblock two-pass encoding");
            settings.twoPass = previousTwoPass;
            settings.rateMode = previousRateMode;
            writeSettings();
            for (auto &track : entries.front()->tracks)
                track.enabled = track.track.type == cine::Job::MediaType::Audio;
            const auto audio = fields.at("audio").read();
            const auto filter = fields.at("audioFilter").read();
            fields.at("audio").write("copy");
            fields.at("audioFilter").write("volume=1");
            OnSettingsChanged(nullptr, nullptr);
            if (StartButton().IsEnabled() || StartMenuItem().IsEnabled() ||
                audioCopyHint.Visibility() != Visibility::Visible)
                fail("Audio processing with stream copy did not block Start");
            if (TrackExportSettingsButton().Visibility() != Visibility::Visible)
                fail("The source panel did not offer a shortcut to fix audio stream copy");
            if (std::wstring_view(TracksEmptyHint().Text()).find(to_hstring(cine::audioCopyProcessingHint)) ==
                std::wstring_view::npos)
                fail("The source panel did not explain the audio stream copy conflict");
            const auto queueAudioAction = QueueStartTrackAction();
            if (queueAudioAction.Visibility() != Visibility::Visible ||
                unbox_value<hstring>(queueAudioAction.Content()) != L"Edit audio")
                fail("The queue did not offer to edit the blocked job's audio settings");
            OnAction(queueAudioAction, nullptr);
            if (selectedId != entries.front()->id ||
                Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != settingControls.at("audio"))
                fail("The queue audio shortcut did not focus Audio codec for the blocked job");
            OnAction(TrackExportSettingsButton(), nullptr);
            if (Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != settingControls.at("audio"))
                fail("The audio stream copy shortcut did not focus Audio codec");
            OnAction(resetAudioProcessing, nullptr);
            if (!settings.audioFilter.empty() || settings.sampleRate || settings.channels ||
                settings.audio != "copy" || audioCopyHint.Visibility() != Visibility::Collapsed)
                fail("Reset audio processing did not clear the copy conflict");
            if (!StartButton().IsEnabled() || !StartMenuItem().IsEnabled() ||
                queueAudioAction.Visibility() != Visibility::Collapsed ||
                TrackExportSettingsButton().Visibility() != Visibility::Collapsed ||
                Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != settingControls.at("audio"))
                fail("Reset audio processing did not restore Start, clear its shortcuts and retain focus");
            fields.at("audioFilter").write(filter);
            fields.at("audio").write("none");
            OnSettingsChanged(nullptr, nullptr);
            const auto exportSummary = Automation::AutomationProperties::GetName(ExportContainerLabel());
            if (std::wstring_view(exportSummary).find(L"Audio: No audio") == std::wstring_view::npos)
                fail("The accessible export summary did not reflect the audio mode");
            if (TracksEmptyHint().Text() !=
                L"No tracks will be exported. Include a selected track type in Export Settings.")
                fail("The source track summary counted tracks excluded from export");
            if (TrackExportSettingsButton().Visibility() != Visibility::Visible)
                fail("The track warning did not offer to open Audio & subtitles");
            if (queueAudioAction.Visibility() != Visibility::Visible ||
                unbox_value<hstring>(queueAudioAction.Content()) != L"Edit audio")
                fail("A job with excluded audio did not offer to edit its audio in the queue");
            OnAction(queueAudioAction, nullptr);
            if (Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != settingControls.at("audio"))
                fail("The queue shortcut did not focus the excluded audio setting");
            OnAction(TrackExportSettingsButton(), nullptr);
            if (unbox_value<hstring>(SettingCategory().SelectedItem()) != L"Audio & subtitles" ||
                Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != settingControls.at("audio"))
                fail("The track warning did not focus the excluded audio setting");
            if (audioCopyHint.Visibility() != Visibility::Collapsed)
                fail("Correcting the audio copy conflict left its warning visible");
            const std::array audioFields{"audioBitrate", "sampleRate", "channels", "audioFilter"};
            if (std::any_of(audioFields.begin(), audioFields.end(), [&](const char *key)
                {
                    const auto control = settingControls.at(key);
                    return control.IsEnabled() || control.Visibility() != Visibility::Collapsed;
                }))
                fail("Disabling audio left unused audio controls enabled");
            const auto row = TracksPanel().Children().GetAt(
                TracksPanel().Children().Size() - 1).as<Grid>();
            const auto enabled = row.Children().GetAt(0).as<CheckBox>();
            const auto title = row.Children().GetAt(2).as<TextBox>();
            const auto oldTitle = title.Text();
            const hstring longTitle(L"Комментарий режиссёра — полное название звуковой дорожки");
            title.Text(longTitle);
            if (unbox_value_or<hstring>(ToolTipService::GetToolTip(title), L"") != longTitle)
                fail("The track title field did not expose its full edited value");
            if (entries.front()->tracks.back().track.title != to_string(longTitle))
                fail("Editing the title did not update export metadata before leaving the field");
            title.Text(oldTitle);
            const auto details = enabled.Content().as<StackPanel>();
            if (std::wstring_view(details.Children().GetAt(0).as<TextBlock>().Text()).find(L" channel") ==
                std::wstring_view::npos)
                fail("The audio track row did not show its channel count");
            const auto trackTooltip = ToolTipService::GetToolTip(enabled).try_as<TextBlock>();
            const auto &sourcePath = entries.front()->inputs.at(entries.front()->tracks.back().input);
            if (!trackTooltip || trackTooltip.TextWrapping() != TextWrapping::Wrap ||
                std::wstring_view(trackTooltip.Text()).find(to_hstring(sourcePath)) == std::wstring_view::npos ||
                std::wstring_view(trackTooltip.Text()).find(L" Hz") == std::wstring_view::npos)
                fail("The track tooltip did not expose the full source path and audio sample rate");
            if (!enabled.IsChecked().Value() ||
                details.Children().GetAt(2).as<TextBlock>().Text() != L"Off in export")
                fail("Disabling audio export did not identify the excluded external track");
            const auto status = queueRows.at(entries.front()->id).state;
            const auto hint = unbox_value<hstring>(ToolTipService::GetToolTip(status));
            if (status.Text() != L"No output tracks" || StartButton().IsEnabled() ||
                std::wstring_view(hint).find(L"Export Settings") == std::wstring_view::npos)
                fail("An excluded track type did not point to Export Settings");
            const auto subtitleMode = fields.at("subtitle").read();
            auto subtitle = entries.front()->tracks.back();
            subtitle.track.type = cine::Job::MediaType::Subtitle;
            subtitle.track.codec = "subrip";
            subtitle.enabled = true;
            entries.front()->tracks = {subtitle};
            fields.at("container").write("mkv");
            fields.at("subtitle").write("none");
            OnSettingsChanged(nullptr, nullptr);
            if (TrackExportSettingsButton().Visibility() != Visibility::Visible)
                fail("The subtitle warning did not offer to open its export setting");
            if (QueueStartTrackAction().Visibility() != Visibility::Visible ||
                unbox_value<hstring>(QueueStartTrackAction().Content()) != L"Edit subtitles")
                fail("The queue did not offer to edit excluded subtitles");
            QueueList().SelectedIndex(1);
            OnAction(QueueStartTrackAction(), nullptr);
            if (selectedId != entries.front()->id ||
                Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != settingControls.at("subtitle"))
                fail("The queue shortcut did not focus Subtitles for the blocked job");
            OnAction(TrackExportSettingsButton(), nullptr);
            if (Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != settingControls.at("subtitle"))
                fail("The track warning did not focus the excluded subtitle setting");
            fields.at("subtitle").write("copy");
            OnSettingsChanged(nullptr, nullptr);
            if (TrackExportSettingsButton().Visibility() != Visibility::Collapsed ||
                QueueStartTrackAction().Visibility() != Visibility::Collapsed ||
                TracksEmptyHint().Text() != L"In export · Video: 0 · Audio: 0 · Subtitles: 1")
                fail("Enabling subtitle export did not clear the warning");
            const auto container = fields.at("container").read();
            fields.at("container").write("mp4");
            OnSettingsChanged(nullptr, nullptr);
            if (queueRows.at(entries.front()->id).state.Text() != L"Check subtitles")
                fail("The queue row did not identify incompatible subtitle copy");
            if (TrackExportSettingsButton().Visibility() != Visibility::Visible ||
                std::wstring_view(TracksEmptyHint().Text()).find(L"cannot copy SubRip (SRT)") == std::wstring_view::npos ||
                subtitleExportHint.Visibility() != Visibility::Visible ||
                std::wstring_view(subtitleExportHint.Text()).find(warningSource) != 0 ||
                std::wstring_view(subtitleExportHint.Text()).find(L"cannot copy SubRip (SRT)") == std::wstring_view::npos)
                fail("Incompatible subtitle copy did not offer to open its export setting");
            OnAction(TrackExportSettingsButton(), nullptr);
            if (Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != settingControls.at("subtitle"))
                fail("Incompatible subtitle copy did not focus the subtitle setting");
            fields.at("container").write(container);
            OnSettingsChanged(nullptr, nullptr);
            if (subtitleExportHint.Visibility() != Visibility::Collapsed)
                fail("A compatible container did not clear its subtitle warning");
            entries.front()->tracks = originalTracks;
            fields.at("subtitle").write(subtitleMode);
            for (const auto *mode : {"copy", "flac", "pcm_s16le", "aac"})
            {
                fields.at("audio").write(mode);
                OnSettingsChanged(nullptr, nullptr);
                const auto bitrate = settingControls.at("audioBitrate");
                const bool usesBitrate = std::string_view(mode) == "aac";
                if (bitrate.IsEnabled() != usesBitrate ||
                    (bitrate.Visibility() == Visibility::Visible) != usesBitrate)
                    fail("Audio bitrate availability did not match the selected codec");
            }
            fields.at("audio").write(audio);
            OnSettingsChanged(nullptr, nullptr);
            const auto previous = settings;
            settings.container = "wav";
            settings.audio = "pcm_s16le";
            writeSettings();
            refreshQueue();
            const auto &tracks = entries.front()->tracks;
            const auto firstAudio = std::find_if(tracks.begin(), tracks.end(),
                [](const auto &track) { return track.track.type == cine::Job::MediaType::Audio; });
            if (firstAudio == tracks.end())
                fail("The source tracks focus fixture has no audio track");
            const auto commands = queueRows.at(entries.front()->id).item.ContextFlyout().as<MenuFlyout>().Items();
            for (const auto &action : commands)
                if (unbox_value<hstring>(action.Tag()) == L"source-tracks")
                    OnAction(action, nullptr);
            const auto rowIndex = uint32_t(firstAudio - tracks.begin());
            const auto toggle = TracksPanel().Children().GetAt(rowIndex).as<Grid>().Children().GetAt(0);
            if (EditorTabs().SelectedItem() != SourceTracksTab() ||
                Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != toggle)
                fail("Audio-only Edit source tracks did not focus the first audio track");
            settings = previous;
            writeSettings();
            refreshQueue();
        }
        const auto firstId = entries.front()->id;
        const auto firstRow = QueueList().Items().GetAt(0).as<ListViewItem>();
        const auto commands = firstRow.ContextFlyout().as<MenuFlyout>().Items();
        const auto previousCategory = SettingCategory().SelectedItem();
        for (const auto &action : commands)
            if (unbox_value<hstring>(action.Tag()) == L"audio-subtitles-settings")
                OnAction(action, nullptr);
        if (unbox_value<hstring>(SettingCategory().SelectedItem()) != L"Audio & subtitles")
            fail("The queue menu did not open audio and subtitle export settings");
        for (const auto &action : commands)
            if (unbox_value<hstring>(action.Tag()) == L"rate-control-settings")
                OnAction(action, nullptr);
        if (unbox_value<hstring>(SettingCategory().SelectedItem()) != L"Rate control")
            fail("The queue menu did not open rate control settings");
        SettingCategory().SelectedItem(previousCategory);
        for (const auto &action : commands)
            if (unbox_value<hstring>(action.Tag()) == L"source-tracks")
                OnAction(action, nullptr);
        if (EditorTabs().SelectedItem() != SourceTracksTab() || selectedId != firstId ||
            TracksPanel().Children().Size() != entries.front()->tracks.size())
            fail("The source tracks command did not open the editor for the selected file");
        for (const auto &action : commands)
            if (unbox_value<hstring>(action.Tag()) == L"source-range")
                OnAction(action, nullptr);
        if (EditorTabs().SelectedItem() != SourceRangeTab() || selectedId != firstId)
            fail("The source range command did not open the editor for the selected file");
        UseRange().IsChecked(true);
        OnTrimEnabled(nullptr, nullptr);
        if (std::wstring_view(queueRows.at(firstId).metadata.Text()).substr(0, 5) != L"Range")
            fail("The enabled source range did not appear in the queue row");
        const auto end = entries.front()->trimEnd;
        entries.front()->trimEnd = entries.front()->trimStart;
        refreshQueue();
        if (StartButton().IsEnabled() || StartMenuItem().IsEnabled() ||
            queueRows.at(firstId).state.Text() != L"Invalid range" ||
            QueueStartTrackAction().Visibility() != Visibility::Visible ||
            unbox_value<hstring>(QueueStartTrackAction().Content()) != L"Edit range" ||
            std::wstring_view(Automation::AutomationProperties::GetHelpText(StartButton())).find(
                L"Out must be after In.") == std::wstring_view::npos)
            fail("An invalid source range did not mark the job and block Start");
        QueueList().SelectedIndex(int(entries.size()) - 1);
        OnAction(QueueStartTrackAction(), nullptr);
        if (selectedId != firstId || EditorTabs().SelectedItem() != SourceRangeTab())
            fail("Edit range did not open the source that blocks the queue");
        if (Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != EndInput() ||
            EndInput().SelectionStart() != 0 ||
            EndInput().SelectionLength() != int32_t(EndInput().Text().size()) ||
            Automation::AutomationProperties::GetHelpText(EndInput()) != L"Out must be after In.")
            fail("Edit range did not select the value of Out for the source that blocks the queue");
        EndInput().Text(to_hstring(cine::timecode(end)));
        OnTimeChanged(EndInput(), nullptr);
        if (!StartButton().IsEnabled() || !StartMenuItem().IsEnabled() ||
            QueueStartTrackAction().Visibility() != Visibility::Collapsed ||
            Automation::AutomationProperties::GetHelpText(EndInput()) != L"HH:MM:SS.mmm, MM:SS.mmm or seconds")
            fail("Correcting the source range did not restore Start");
        UseRange().IsChecked(false);
        OnTrimEnabled(nullptr, nullptr);
        const auto previous = settings;
        fields.at("cropLeft").write("16384");
        OnSettingsChanged(nullptr, nullptr);
        if (StartButton().IsEnabled() || StartMenuItem().IsEnabled() ||
            queueRows.at(firstId).state.Text() != L"Invalid crop" ||
            cropErrorHint.Visibility() != Visibility::Visible ||
            std::wstring_view(cropErrorHint.Text()).find(to_hstring(fs::u8path(entries.front()->path).filename().u8string()))
                == std::wstring_view::npos ||
            std::wstring_view(Automation::AutomationProperties::GetHelpText(StartButton())).find(
                L"Crop removes the entire frame") == std::wstring_view::npos)
            fail("An invalid crop did not mark the job and block Start");
        if (resetCrop.Visibility() != Visibility::Visible)
            fail("Invalid crop did not expose the crop reset");
        if (QueueStartTrackAction().Visibility() != Visibility::Visible ||
            unbox_value<hstring>(QueueStartTrackAction().Content()) != L"Edit crop")
            fail("The invalid crop did not offer a link to Crop & trim");
        const auto sectionBeforeCrop = SettingCategory().SelectedIndex();
        OnAction(QueueStartTrackAction(), nullptr);
        if (unbox_value_or<hstring>(SettingCategory().SelectedItem(), L"") != L"Crop & trim")
            fail("Edit crop did not open Crop & trim");
        SettingCategory().SelectedIndex(sectionBeforeCrop);
        OnAction(resetCrop, nullptr);
        if (!StartButton().IsEnabled() || !StartMenuItem().IsEnabled() || settings.hasCrop() ||
            settings.width != previous.width || settings.height != previous.height ||
            cropErrorHint.Visibility() != Visibility::Collapsed || resetCrop.Visibility() != Visibility::Collapsed)
            fail("Resetting crop did not clear the warning and restore Start");
        settings = previous;
        writeSettings();
        refreshQueue();
        if (std::wstring_view(queueRows.at(firstId).metadata.Text()).substr(0, 5) == L"Range")
            fail("Disabling the source range left the queue row marked");
        auto &source = *entries.front();
        source.cursor = source.info.duration / 3;
        const double playhead = source.cursor;
        source.trimStart = playhead;
        source.trimEnabled = true;
        OnAction(ResetRangeButton(), nullptr);
        if (source.trimEnabled || source.trimStart != 0 || source.trimEnd != source.info.duration ||
            source.cursor != playhead)
            fail("Reset Range changed the playhead or left a range override");
        const auto previousStart = settings.start, previousDuration = settings.duration;
        settings.start = 0.25;
        settings.duration = 1.5;
        refreshTrim();
        if (RangeSummary().Text() != L"Queue defaults · Start at 00:00:00.250 · Duration 00:00:01.500")
            fail("The source range panel did not identify the queue trim defaults");
        settings.start = previousStart;
        settings.duration = previousDuration;
        refreshTrim();
        OnTimeChanged(StartInput(), nullptr);
        if (source.trimEnabled)
            fail("Leaving an untouched In field enabled the source range");
        Root().UpdateLayout();
        if (!StartInput().Focus(FocusState::Programmatic))
            fail("Could not focus the In field for keyboard start validation");
        StartInput().Text(L"invalid time");
        OnAction(StartMenuItem(), nullptr);
        if (queue.busy() || source.trimEnabled || !Notice().IsOpen())
            fail("Starting with an invalid uncommitted In field did not stop encoding");
        const auto errorMessage = Notice().Message();
        const auto maxTime = to_hstring(cine::timecode(source.info.duration));
        if (std::wstring_view(errorMessage).find(L"Enter a time for In") == std::wstring_view::npos ||
            std::wstring_view(errorMessage).find(maxTime) == std::wstring_view::npos)
            fail("Invalid timecode feedback did not identify the field and valid range");
        Notice().IsOpen(false);
        StartInput().Text(L"0.125");
        if (!commitTimeInput(StartInput()) || source.trimStart != 0.125 || !source.trimEnabled ||
            StartInput().Text() != L"00:00:00.125" ||
            Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != StartInput())
            fail("Confirming a valid timecode did not apply it in place");
        if (RangeSummary().Text() != to_hstring("00:00:00.125 – " +
                cine::timecode(source.trimEnd) + " · Duration " + cine::timecode(source.trimEnd - 0.125)))
            fail("The source range summary did not show both endpoints and the duration");
        const auto rowMetadata = queueRows.at(source.id).metadata;
        const auto rangeTooltip = unbox_value_or<hstring>(ToolTipService::GetToolTip(rowMetadata), L"");
        const auto expectedRange = to_hstring("Range: 00:00:00.125 – " + cine::timecode(source.trimEnd) +
            "\nSelected duration: " + cine::timecode(source.trimEnd - 0.125));
        if (std::wstring_view(rangeTooltip).find(expectedRange) == std::wstring_view::npos)
            fail("The queue tooltip did not show the selected range and duration");
        OnAction(ResetRangeButton(), nullptr);
        const auto resetTooltip = unbox_value_or<hstring>(ToolTipService::GetToolTip(rowMetadata), L"");
        if (std::wstring_view(resetTooltip).find(L"Selected duration:") != std::wstring_view::npos)
            fail("Resetting the range left the selected duration in the queue tooltip");
        if (selectedId != firstId || !MoveDownButton().IsEnabled() ||
            !MoveDownMenuItem().IsEnabled() || MoveUpMenuItem().IsEnabled())
            fail("The first queue item cannot be moved down");
        const auto movingRow = QueueList().SelectedItem();
        OnAction(MoveDownButton(), nullptr);
        if (entries[1]->id != firstId || selectedId != firstId || QueueList().SelectedIndex() != 1 ||
            QueueList().SelectedItem() != movingRow)
            fail("Moving a queue item did not preserve its selection");
        MoveUpButton().Focus(FocusState::Programmatic);
        OnAction(MoveUpButton(), nullptr);
        if (entries.front()->id != firstId || QueueList().SelectedIndex() != 0 ||
            MoveUpButton().IsEnabled() ||
            Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != QueueList().SelectedItem())
            fail("Moving a queue item back did not restore its position and available actions");
        const auto firstTracks = entries.front()->tracks;
        for (auto &track : entries.front()->tracks)
            track.enabled = false;
        refreshQueue();
        if (StartButton().IsEnabled() || StartMenuItem().IsEnabled() ||
            queueRows.at(firstId).state.Text() != L"No output tracks" ||
            QueueStartHint().Visibility() != Visibility::Visible ||
            QueueStartTrackAction().Visibility() != Visibility::Visible ||
            QueueStartHint().Text() != Automation::AutomationProperties::GetHelpText(StartButton()))
            fail("A job without enabled tracks did not block Start");
        QueueList().SelectedIndex(int(entries.size()) - 1);
        OnAction(QueueStartTrackAction(), nullptr);
        if (selectedId != firstId || EditorTabs().SelectedItem() != SourceTracksTab())
            fail("Edit tracks did not open the source that blocks the queue");
        entries.front()->tracks = firstTracks;
        refreshQueue();
        if (!StartButton().IsEnabled() || !StartMenuItem().IsEnabled() ||
            queueRows.at(firstId).state.Text() != L"Ready" ||
            QueueStartHint().Visibility() != Visibility::Collapsed ||
            QueueStartTrackAction().Visibility() != Visibility::Collapsed)
            fail("Restoring output tracks did not enable Start");
        const auto outputFolder = OutputDirectory().Text();
        const auto startShortcuts = StartMenuItem().KeyboardAccelerators();
        if (startShortcuts.Size() != 1 ||
            startShortcuts.GetAt(0).Key() != Windows::System::VirtualKey::Enter ||
            startShortcuts.GetAt(0).Modifiers() != Windows::System::VirtualKeyModifiers::Control)
            fail("The Start Queue menu did not register Ctrl+Enter");
        OutputDirectory().Text(to_hstring(entries.front()->path));
        OnAction(StartMenuItem(), nullptr);
        if (queue.busy() || OutputFolderHint().Visibility() != Visibility::Visible)
            fail("An invalid output folder did not stop Start with inline feedback");
        if (Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != OutputDirectory() ||
            OutputDirectory().SelectionStart() != 0 ||
            OutputDirectory().SelectionLength() != int32_t(OutputDirectory().Text().size()))
            fail("An invalid output folder was not selected for replacement");
        OutputDirectory().Text(outputFolder);
        if (smokeBatchFailure)
            fields.at("videoOptions").write("cine_missing_option=1");
        if (smokeExternalTracks)
        {
            QueueList().SelectedIndex(0);
            const auto tracks = TracksPanel().Children();
            const auto external = tracks.GetAt(tracks.Size() - 1).as<Grid>();
            external.Children().GetAt(2).as<TextBox>().Text(exportTrackTitle);
        }
        StartButton().Focus(FocusState::Programmatic);
        OnAction(StartButton(), nullptr);
        if (!queue.busy() || StartButton().IsEnabled() || !PauseButton().IsEnabled() ||
            !PauseMenuItem().IsEnabled() || !StopMenuItem().IsEnabled() ||
            OutputFolderMenuItem().IsEnabled() || UseSourceFoldersMenuItem().IsEnabled() ||
            AppSettingsMenuItem().IsEnabled() ||
            AddFilesMenuItem().IsEnabled() || RemoveSourceMenuItem().IsEnabled() ||
            MoveUpMenuItem().IsEnabled() || MoveDownMenuItem().IsEnabled() ||
            ApplyPresetMenuItem().IsEnabled() || SavePresetMenuItem().IsEnabled() ||
            ImportPresetMenuItem().IsEnabled() || PresetTransferButton().IsEnabled())
            fail("Starting the batch did not update the queue controls");
        const auto expectedPosition = to_hstring(cine::queueJobPosition(queue.activeBatchSize(), queue.waitingJobs()));
        if (std::wstring_view(StatusLabel().Text()).find(expectedPosition) != 0 ||
            std::wstring_view(StatusLabel().Text()).find(L"%") == std::wstring_view::npos)
            fail("Starting the batch did not immediately show its position and progress");
        if (Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != PauseButton())
            fail("Starting the batch did not move focus from Start to Pause");
        const auto originalSection = SettingCategory().SelectedIndex();
        SettingCategory().SelectedIndex(SettingCategory().Items().Size() - 1);
        if (!SettingCategory().IsEnabled() ||
            settingGroups.back().Parent() != SettingsHost() ||
            settingControls.at("videoOptions").IsEnabled() ||
            ExportSettingsState().Text() != L"Locked while encoding")
            fail("A running queue did not allow browsing locked export settings");
        SettingCategory().SelectedIndex(originalSection);
        if (PresetSearch().IsEnabled() || PresetSearchIcon().Opacity() >= 1)
            fail("The preset search did not dim its icon while disabled");
        const auto searchHelp = Automation::AutomationProperties::GetHelpText(PresetSearch());
        if (std::wstring_view(searchHelp).find(L"queue is running") == std::wstring_view::npos)
            fail("The disabled preset search did not explain its state");
        const auto browserFolder = fs::u8path(entries.front()->path).parent_path();
        const auto previousBrowserFolder = fs::u8path(workspace.mediaDirectory);
        refreshMediaBrowser(browserFolder);
        OnAction(BrowserUpButton(), nullptr);
        if (fs::u8path(workspace.mediaDirectory) != browserFolder.parent_path())
            fail("The media browser could not navigate to the parent folder during encoding");
        const auto returnFolder = MediaBrowserList().SelectedItem().try_as<ListViewItem>();
        if (!returnFolder)
            fail("Parent navigation did not select the previous folder during encoding");
        activateBrowserSelection(returnFolder);
        if (fs::u8path(workspace.mediaDirectory) != browserFolder)
            fail("The media browser could not open a folder during encoding");
        const auto browser = MediaBrowserList();
        for (const auto &row : browser.Items())
            if (!unbox_value<bool>(row.as<ListViewItem>().DataContext()))
            {
                browser.SelectedItem(row);
                break;
            }
        if (selectedBrowserFiles().empty() || BrowserAddButton().IsEnabled())
            fail("Selecting a media file during encoding enabled Add to Queue");
        if (Automation::AutomationProperties::GetHelpText(BrowserAddButton()) !=
                L"Files can be added after the queue stops.")
            fail("The disabled Add to Queue button did not explain its state");
        const auto entryCount = entries.size();
        activateBrowserSelection(browser.SelectedItem().as<ListViewItem>());
        if (entries.size() != entryCount)
            fail("Activating a media file during encoding changed the queue");
        refreshMediaBrowser(previousBrowserFolder);
        auto *active = queue.find(queue.activeId());
        if (!active)
            fail("The batch did not expose its active job");
        QueueList().SelectedIndex(int(entries.size()) - 1);
        if (!FocusActiveJobMenuItem().IsEnabled())
            fail("The running queue did not enable Go to Active Job");
        OnAction(FocusActiveJobMenuItem(), nullptr);
        if (selectedId != active->id ||
            Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != QueueList().SelectedItem())
            fail("Go to Active Job did not focus the encoding row");
        PauseButton().Focus(FocusState::Programmatic);
        const auto eta = queueRows.at(active->id).eta;
        if (eta.Visibility() != Visibility::Visible || std::wstring_view(eta.Text()).find(L"Estimating…") != 0)
            fail("The active job did not indicate that its ETA was being calculated");
        active->remaining = 6.2;
        updateQueueProgress(*active);
        if (eta.Visibility() != Visibility::Visible || std::wstring_view(eta.Text()).find(L"ETA 00:00:07") != 0)
            fail("The active job did not show its ETA in the queue");
        OnAction(PauseButton(), nullptr);
        const auto rowStatus = [&]
        {
            return to_string(Automation::AutomationProperties::GetItemStatus(queueRows.at(active->id).item));
        };
        if (eta.Visibility() != Visibility::Collapsed || !queueRows.at(active->id).progress.ShowPaused())
            fail("The paused job still showed an ETA");
        if (rowStatus().rfind("Paused · ", 0) != 0 ||
            std::wstring_view(StatusLabel().Text()).find(L"Paused") == std::wstring_view::npos)
            fail("The paused job did not expose its state and progress to assistive technology");
        if (!queue.paused() || unbox_value<hstring>(PauseButton().Content()) != L"Resume" ||
            PauseMenuItem().Text() != L"Resume Queue" ||
            Automation::AutomationProperties::GetHelpText(PauseButton()) != PauseMenuItem().Text())
            fail("Pausing the batch did not update the queue controls");
        if (smokeStopBatch)
        {
            StopButton().Focus(FocusState::Programmatic);
            OnAction(StopButton(), nullptr);
            if (rowStatus().rfind("Stopping… · ", 0) != 0 ||
                std::wstring_view(StatusLabel().Text()).find(L"Stopping…") == std::wstring_view::npos ||
                queueRows.at(active->id).progress.ShowPaused() || eta.Visibility() != Visibility::Collapsed)
                fail("Stopping a paused job left stale progress visuals or accessibility state");
            if (!queue.stopping() || PauseButton().IsEnabled() || StopButton().IsEnabled() ||
                Automation::AutomationProperties::GetHelpText(PauseButton()) != L"The queue is stopping." ||
                Automation::AutomationProperties::GetHelpText(StopButton()) != L"The queue is stopping." ||
                Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != QueueList().SelectedItem())
                fail("Stopping the batch did not return focus to the queue");
            smokeBatchStarted = true;
            return;
        }
        OnAction(PauseButton(), nullptr);
        if (rowStatus().rfind("Paused", 0) == 0 || queueRows.at(active->id).progress.ShowPaused() ||
            eta.Visibility() != Visibility::Visible)
            fail("Resuming a job did not restore live progress and ETA");
        if (queue.paused() || unbox_value<hstring>(PauseButton().Content()) != L"Pause" ||
            Automation::AutomationProperties::GetHelpText(PauseButton()) != L"Pause Queue")
            fail("Resuming the batch did not update the queue controls");
        smokeBatchStarted = true;
        return;
    }
    if (queue.busy())
    {
        const auto completed = std::count_if(entries.begin(), entries.end(),
            [](const auto &entry) { return entry->complete; });
        if (completed && QueueHeading().Text() != to_hstring("Queue · " +
                std::to_string(completed) + " of " + std::to_string(entries.size()) + " complete"))
            fail("The queue heading did not report progress between jobs");
        if (completed && !smokeCompletedOutputMenuChecked)
        {
            const auto finished = std::find_if(entries.begin(), entries.end(),
                [](const auto &entry) { return entry->complete; });
            const auto row = queueRows.at((*finished)->id).item;
            const auto menu = row.ContextFlyout().as<MenuFlyout>();
            menu.ShowAt(row);
            for (const auto &command : menu.Items())
            {
                const auto tag = unbox_value<hstring>(command.Tag());
                if ((tag == L"open-output" || tag == L"show-output" || tag == L"copy-output-path") &&
                    !command.IsEnabled())
                    fail("An output command became unavailable while another job was encoding");
                if (tag == L"remove" && command.IsEnabled())
                    fail("The active queue allowed removing a source from its context menu");
            }
            menu.Hide();
            smokeCompletedOutputMenuChecked = true;
        }
        return;
    }

    if (smokeStopBatch)
    {
        if (entries.front()->state != "Cancelled" || entries.front()->complete ||
            fs::exists(fs::u8path(entries.front()->output)) || !StartButton().IsEnabled() ||
            QueueHeading().Text() != to_hstring("Queue · " + std::to_string(entries.size()) + " jobs · 1 job cancelled"))
            fail("Stopping the batch did not expose the cancelled job and allow restarting");
        if (std::any_of(std::next(entries.begin()), entries.end(),
                [](const auto &entry) { return entry->state != "Ready"; }))
            fail("Stopping the batch changed the waiting jobs");
        const auto waiting = entries.size() - 1;
        const auto summary = "Queue stopped · 1 job cancelled · " + std::to_string(waiting) +
            (waiting == 1 ? " job waiting" : " jobs waiting");
        if (StatusLabel().Text() != to_hstring(summary))
            fail("The stopped batch did not distinguish its cancelled and waiting jobs");
        smokeStopBatch = false;
        StartButton().Focus(FocusState::Programmatic);
        OnAction(StartButton(), nullptr);
        if (!queue.busy() || QueueHeading().Text() != to_hstring("Queue · " + std::to_string(entries.size()) + " jobs"))
            fail("Restarting the batch left the cancelled count visible");
        return;
    }

    const auto expectedFocus = StartButton().IsEnabled() ? StartButton().as<IInspectable>()
                                                        : QueueList().SelectedItem();
    if (Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != expectedFocus)
        fail("Finishing the batch did not restore focus from the run controls");
    if (!PresetSearch().IsEnabled() || PresetSearchIcon().Opacity() != 1)
        fail("Finishing the batch did not restore the preset search appearance");
    if (!AppSettingsMenuItem().IsEnabled())
        fail("Finishing the batch did not restore access to Settings");
    const auto searchHelp = Automation::AutomationProperties::GetHelpText(PresetSearch());
    if (std::wstring_view(searchHelp).find(L"Esc clears the search") == std::wstring_view::npos)
        fail("Finishing the batch did not restore the preset search help");

    if (smokeBatchFailure)
    {
        for (const auto &entry : entries)
            if (entry->state != "Failed" || entry->complete || entry->output.empty() ||
                fs::exists(fs::u8path(entry->output)))
                fail("A failed queue item published output or has the wrong state");
        const auto expected = to_hstring("Queue finished · " + std::to_string(entries.size()) +
                                         " jobs failed");
        if (!Notice().IsOpen() || Notice().Message() != expected || StatusLabel().Text() != expected)
            fail("The failed batch did not show its error summary");
        if (QueueHeading().Text() != to_hstring("Queue · " + std::to_string(entries.size()) +
                " jobs · " + std::to_string(entries.size()) + " jobs failed"))
            fail("The queue heading did not report the failed jobs");
        if (!StartButton().IsEnabled() || StopButton().IsEnabled())
            fail("The failed batch did not restore the retry controls");
        if (logText.find("cine_missing_option") == std::string::npos)
            fail("The original encoder error is missing from the log");
        for (const auto &entry : entries)
            if (logText.find("Encoding failed for " + entry->path) == std::string::npos)
                fail("An encoder error did not identify its source file");
        QueueList().SelectedIndex(int(entries.size()) - 1);
        if (!SelectFailedMenuItem().IsEnabled())
            fail("The failed batch did not enable Select Failed Job");
        OnAction(SelectFailedMenuItem(), nullptr);
        if (selectedId != entries.front()->id ||
            Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != QueueList().SelectedItem())
            fail("Select Failed Job did not move focus to the failed row");
        QueueList().SelectedIndex(int(entries.size()) - 1);
        if (unbox_value<hstring>(Notice().ActionButton().as<Button>().Content()) != L"Review failures")
            fail("The error banner did not offer to review failed jobs");
        const auto bannerMessage = presetSurface(Notice(), L"Message").try_as<TextBlock>();
        if (!bannerMessage || bannerMessage.MaxLines() != 3 ||
            unbox_value<hstring>(ToolTipService::GetToolTip(bannerMessage)) != Notice().Message())
            fail("The error banner did not limit its height and preserve the full message");
        OnAction(Notice().ActionButton(), nullptr);
        if (Notice().IsOpen() || EditorTabs().SelectedIndex() != 3 || selectedId != entries.front()->id ||
            Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != QueueList().SelectedItem())
            fail("Review failures did not open the log and focus the failed job");
        if (LogText().SelectedText() != to_hstring("Encoding failed for " + entries.front()->path))
            fail("Review failures did not locate the selected job's diagnostic");
        QueueList().SelectedIndex(int(entries.size()) - 1);
        const auto row = QueueList().SelectedItem().as<ListViewItem>();
        for (const auto &item : row.ContextFlyout().as<MenuFlyout>().Items())
            if (unbox_value<hstring>(item.Tag()) == L"job-log")
                OnAction(item, nullptr);
        if (LogText().SelectedText() != to_hstring("Encoding failed for " + entries.back()->path))
            fail("The row's log command did not locate that job's diagnostic");
        std::fprintf(stdout, "PASS: WinUI reported %zu failures and opened the log\n", entries.size());
        allowClose = true;
        Close();
        return;
    }

    for (const auto &entry : entries)
    {
        if (!entry->complete || entry->progress != 1 || entry->output.empty() ||
            !fs::is_regular_file(fs::u8path(entry->output)))
            fail("A queue item did not reach 100% and publish its output");
        const auto row = queueRows.at(entry->id).item;
        const auto tooltip = ToolTipService::GetToolTip(row).try_as<TextBlock>();
        const auto paths = to_hstring(entry->path + "\nOutput: " + entry->output);
        if (!tooltip || tooltip.Text() != paths || Automation::AutomationProperties::GetHelpText(row) != paths)
            fail("A completed queue item did not identify its published output");
    }
    if (!smokeExternalTracks && !smokeRemoveUnreadable && !smokeCompletedOutputMenuChecked)
        fail("The batch finished before the completed output menu was checked during encoding");
    if (StartButton().IsEnabled() || StopButton().IsEnabled())
        fail("The completed batch left a queue command enabled");
    if (SelectFailedMenuItem().IsEnabled())
        fail("A successful batch enabled Select Failed Job");
    if (smokeExternalTracks)
    {
        const auto exported = cine::probe(entries.front()->output);
        if (std::none_of(exported.tracks.begin(), exported.tracks.end(),
                [&](const auto &track)
                {
                    return track.type == cine::Job::MediaType::Audio && track.title == to_string(exportTrackTitle);
                }))
            fail("The published output did not preserve the edited external track title");
    }
    const auto count = std::to_string(entries.size());
    if (QueueHeading().Text() != to_hstring("Queue · " + count + " of " + count + " complete"))
        fail("The queue heading did not report the completed jobs");
    if (StatusLabel().Text() != to_hstring("Queue finished · " + count + " jobs completed"))
        fail("The status bar did not retain the batch completion summary");
    std::fprintf(stdout, "PASS: WinUI batch started, encoded and published %zu items\n", entries.size());
    allowClose = true;
    Close();
}

void MainWindow::CheckLocalization(std::string_view locale)
{
    if (!Root().IsLoaded())
    {
        Root().Loaded([weak = get_weak(), language = std::string(locale)](auto const &, auto const &)
            {
                if (const auto self = weak.get())
                {
                    try
                    {
                        self->CheckLocalization(language);
                    }
                    catch (const std::exception &error)
                    {
                        std::fprintf(stderr, "WinUI localization smoke test: %s\n", error.what());
                        ExitProcess(1);
                    }
                }
            });
        return;
    }
    struct Expectation
    {
        std::string_view locale;
        std::wstring_view file, search, rateControl, rateMode, invalidOutput, output, hardwareQuery, matrixChoice, externalError;
    };
    static constexpr Expectation expectations[] = {
        {"de-DE", L"Datei", L"Voreinstellungen suchen", L"Bitratensteuerung", L"Modus der Bitratensteuerung",
            L"Der Ausgabepfad verweist auf eine Datei.", L"Ausgabe: .", L"HARDWAREKODIERUNG",
            L"BT.2020 (nicht konstante Luminanz)",
            L"Externe Spuren aus озвучка.mkv konnten nicht hinzugefügt werden. Diese Datei enthält keine Audio- oder Untertitelspuren."},
        {"nl", L"Bestand", L"Voorinstellingen zoeken", L"Bitratebeheer", L"Modus voor bitratebeheer",
            L"Het uitvoerpad verwijst naar een bestand.", L"Uitvoer: .", L"HARDWARECODERING",
            L"BT.2020 (niet-constante luminantie)",
            L"Kan geen externe sporen toevoegen uit озвучка.mkv. Dit bestand bevat geen audio- of ondertitelsporen."},
        {"ru-RU", L"Файл", L"Поиск пресетов", L"Управление битрейтом", L"Режим управления битрейтом",
            L"Путь вывода указывает на файл.", L"Вывод: .", L"АППАРАТНОЕ КОДИРОВАНИЕ",
            L"BT.2020 (непостоянная яркость)",
            L"Не удалось добавить внешние дорожки из файла озвучка.mkv. В этом файле нет аудиодорожек или субтитров."},
        {"zh-CN", L"文件", L"搜索预设", L"码率控制", L"码率控制模式", L"输出路径指向文件。", L"输出：.", L"硬件编码",
            L"BT.2020（非恒定亮度）", L"无法从 озвучка.mkv 添加外部轨道。 此文件不含音频或字幕轨道。"},
        {"zh-Hant-TW", L"File", L"Search presets", L"Rate control", L"Rate control mode",
            L"Output path points to a file.", L"Output: .", L"HARDWARE ENCODING", L"BT.2020 non-constant",
            L"Could not add external tracks from озвучка.mkv. This file contains no audio or subtitle tracks."},
        {"fr-FR", L"File", L"Search presets", L"Rate control", L"Rate control mode",
            L"Output path points to a file.", L"Output: .", L"HARDWARE ENCODING", L"BT.2020 non-constant",
            L"Could not add external tracks from озвучка.mkv. This file contains no audio or subtitle tracks."},
    };
    const auto expected = std::find_if(std::begin(expectations), std::end(expectations),
        [&](const auto &test) { return test.locale == locale; });
    if (expected == std::end(expectations))
        throw std::runtime_error("Unknown locale for the WinUI smoke test");
    if (Automation::AutomationProperties::GetName(SavePresetButton()) != SavePresetMenuItem().Text() ||
        Automation::AutomationProperties::GetName(DeletePresetButton()) != to_hstring(cine::ui::tr("Delete the selected user preset")))
        throw std::runtime_error("The preset toolbar icons lost their localized action names");
    if (cine::localizedCodecUnavailableReason("The .m4a container cannot store flac audio.") !=
        cine::ui::formatText("The .{} container cannot store {} audio.", {"m4a", "flac"}))
        throw std::runtime_error("The unavailable audio preset reason did not apply the locale");
    if (std::wstring_view(MainMenu().Items().GetAt(0).Title()) != expected->file ||
        std::wstring_view(PresetSearch().PlaceholderText()) != expected->search)
        throw std::runtime_error("The main menu or preset search did not apply the locale");
    const auto hardwarePresets = std::count_if(cine::codecs().begin(), cine::codecs().end(),
        [](const auto &preset) { return std::string_view(cine::presetGroup(preset)) == "Hardware Encoding"; });
    const auto terms = cine::presetSearchTerms(to_string(hstring(expected->hardwareQuery)));
    const auto systemResults = std::count_if(cine::codecs().begin(), cine::codecs().end(), [&](const auto &preset)
        { return presetSearchMatches(cine::presetSearchText(preset, cine::presetGroup(preset)), terms); });
    if (hardwarePresets == 0 || systemResults != hardwarePresets)
        throw std::runtime_error("Preset search did not find the localized hardware category");
    const auto outputCaption = ExportContainerLabel().Text();
    const auto exportDetails = Automation::AutomationProperties::GetName(ExportContainerLabel());
    const auto sizeLabel = to_hstring(cine::ui::formatText("Size: {}", {cine::ui::tr("No resize requested")}));
    if (std::wstring_view(outputCaption).substr(0, expected->output.size()) != expected->output ||
        expected->output.size() == outputCaption.size() ||
        std::wstring_view(exportDetails).find(outputCaption.c_str()) == std::wstring_view::npos ||
        std::wstring_view(exportDetails).find(sizeLabel.c_str()) == std::wstring_view::npos)
        throw std::runtime_error("The output format caption or export details did not apply the locale or were inaccessible");
    selectExportSection("Rate control");
    const auto header = settingControls.at("rateMode").as<ComboBox>().Header();
    if (workspace.exportSection != "Rate control" ||
        std::wstring_view(unbox_value<hstring>(SettingCategory().SelectedItem())) != expected->rateControl ||
        std::wstring_view(unbox_value<hstring>(header)) != expected->rateMode)
        throw std::runtime_error("Localized export settings lost their labels or canonical section identifier");
    const auto matrixItems = settingControls.at("colorSpace").as<ComboBox>().Items();
    const auto matrixChoice = std::find_if(matrixItems.begin(), matrixItems.end(), [](const auto &item)
    {
        return unbox_value<hstring>(item.template as<ComboBoxItem>().Tag()) == L"bt2020nc";
    });
    if (matrixChoice == matrixItems.end() ||
        std::wstring_view(unbox_value<hstring>((*matrixChoice).as<ComboBoxItem>().Content())) != expected->matrixChoice)
        throw std::runtime_error("The BT.2020 matrix lost its localized label or canonical setting value");
    wchar_t executable[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(nullptr, executable, DWORD(std::size(executable)));
    if (!length || length >= std::size(executable))
        throw std::runtime_error("Could not get a file path for the localized output-folder test");
    const auto currentMediaFolder = fs::u8path(workspace.mediaDirectory);
    refreshMediaBrowser(fs::path(executable), true);
    const auto browserHelp = Automation::AutomationProperties::GetHelpText(BrowserPath());
    if (std::wstring_view(browserHelp).find(to_hstring(cine::ui::tr("Choose an existing media folder")).c_str()) ==
        std::wstring_view::npos)
        throw std::runtime_error("The localized Media Browser error was missing from the path field");
    if (!currentMediaFolder.empty())
        refreshMediaBrowser(currentMediaFolder);
    OutputDirectory().Text(hstring(executable, length));
    OnSettingsChanged(nullptr, nullptr);
    const auto outputHint = OutputFolderHint().Text();
    if (OutputFolderHint().Visibility() != Visibility::Visible ||
        std::wstring_view(outputHint).substr(0, expected->invalidOutput.size()) != expected->invalidOutput ||
        Automation::AutomationProperties::GetHelpText(OutputDirectory()) != outputHint)
        throw std::runtime_error("The localized output-folder warning was missing or inaccessible");
    const auto toolbar = QueueToolbar();
    using Microsoft::UI::Input::InputSystemCursor;
    using Microsoft::UI::Input::InputSystemCursorShape;
    for (const auto &divider : {BrowserDivider(), SettingsDivider(), QueueDivider(), BrowserSplitDivider()})
    {
        const auto cursor = divider.as<IUIElementProtected>().ProtectedCursor().as<InputSystemCursor>();
        const auto expected = divider == BrowserDivider() || divider == SettingsDivider()
            ? InputSystemCursorShape::SizeWestEast : InputSystemCursorShape::SizeNorthSouth;
        if (cursor.CursorShape() != expected)
            throw std::runtime_error("A workspace divider did not expose its resize cursor");
    }
    Root().UpdateLayout();
    if (BrowserPanel().Visibility() == Visibility::Visible && BrowserSplitDivider().IsEnabled())
    {
        const auto media = MediaBrowserRow();
        const auto presets = PresetBrowserRow();
        const auto mediaHeight = media.Height();
        const auto presetHeight = presets.Height();
        const auto initial = media.ActualHeight();
        const auto initialPresets = presets.ActualHeight();
        const auto delta = initialPresets - presets.MinHeight() > 12 ? 12.0 : -12.0;
        OnWorkspaceDrag(BrowserSplitDivider(), Controls::Primitives::DragDeltaEventArgs(0, delta));
        Root().UpdateLayout();
        if (std::abs(media.ActualHeight() - std::clamp(initial + delta, media.MinHeight(),
                initial + initialPresets - presets.MinHeight())) > 1 ||
            std::abs(media.ActualHeight() + presets.ActualHeight() - initial - initialPresets) > 1)
            throw std::runtime_error("Dragging the browser divider did not resize both browser panels");
        media.Height(mediaHeight);
        presets.Height(presetHeight);
        Root().UpdateLayout();
    }
    const auto files = FileActions();
    const auto run = QueueRunActions();
    toolbar.Width(640);
    Root().UpdateLayout();
    const auto fileOrigin = files.TransformToVisual(toolbar).TransformPoint({0, 0});
    const auto runOrigin = run.TransformToVisual(toolbar).TransformPoint({0, 0});
    if (run.Parent() != toolbar || fileOrigin.X + files.ActualWidth() > runOrigin.X + 1 ||
        std::abs(fileOrigin.Y - runOrigin.Y) > 1)
        throw std::runtime_error("The localized queue toolbar did not fit side by side");
    const std::string diagnostic = "озвучка.mkv: This file contains no audio or subtitle tracks.";
    appendLog(diagnostic + "\nA later diagnostic");
    displayError(cine::externalTrackErrorMessage("озвучка.mkv", "This file contains no audio or subtitle tracks."),
        false, diagnostic);
    if (!Notice().IsOpen() || std::wstring_view(Notice().Message()) != expected->externalError)
        throw std::runtime_error("The external track notice did not preserve the filename and apply the locale");
    const auto editorPage = EditorTabs().SelectedItem();
    OnAction(Notice().ActionButton(), nullptr);
    if (EditorTabs().SelectedIndex() != 3 || LogText().SelectedText() != to_hstring(diagnostic))
        throw std::runtime_error("The external track notice did not reveal its diagnostic in the log");
    EditorTabs().SelectedItem(editorPage);
    std::fprintf(stdout, "PASS: WinUI localization for %s\n", std::string(locale).c_str());
    wchar_t capture[32768];
    const auto captureLength = GetEnvironmentVariableW(L"CINE_WINUI_SCREENSHOT", capture, DWORD(std::size(capture)));
    if (captureLength && captureLength < std::size(capture))
    {
        smokeInteractive = true;
        toolbar.Width(std::numeric_limits<double>::quiet_NaN());
        OutputDirectory().Text(L"");
        OnSettingsChanged(nullptr, nullptr);
        captureLocalizedWorkspace(fs::absolute(fs::path(capture)));
        return;
    }
    smokeInteractive = true;
    checkLocalizedPresetSearch(hstring(expected->hardwareQuery), std::size_t(hardwarePresets));
}

fire_and_forget MainWindow::checkLocalizedPresetSearch(hstring query, std::size_t expectedCount)
{
    auto lifetime = get_strong();
    const apartment_context ui;
    const auto fixture = fs::temp_directory_path() /
        (L"cine-preset-tree-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    const auto folder = fixture / L"presets";
    const auto shortPreset = folder / L"45.xml";
    const auto longPreset = folder / L"Экспорт для монтажа — длинное имя пользовательского пресета.xml";
    const auto previousConfig = configDirectory;
    const auto cleanup = [&]
    {
        configDirectory = previousConfig;
        std::error_code error;
        fs::remove(shortPreset, error);
        fs::remove(longPreset, error);
        fs::remove(folder, error);
        fs::remove(fixture, error);
    };
    try
    {
        co_await resume_after(std::chrono::milliseconds(100));
        co_await ui;
        PresetSearch().Text(L"unmatched test query");
        PresetSearch().Text(query);
        co_await resume_after(std::chrono::milliseconds(100));
        co_await ui;
        const auto systemResults = std::count_if(presetNodes.begin(), presetNodes.end(),
            [](const auto &node) { return node.second.rfind("codec:", 0) == 0; });
        if (renderedPresetQuery != query || std::size_t(systemResults) != expectedCount ||
            PresetTree().Visibility() != Visibility::Visible)
            throw std::runtime_error("Preset Browser did not render the latest localized filter");
        const auto tree = PresetTree();
        const auto system = tree.RootNodes().GetAt(tree.RootNodes().Size() - 1);
        if (system.Children().Size() != 1)
            throw std::runtime_error("The localized filter did not isolate a single system preset category");
        const auto group = system.Children().GetAt(0);
        std::vector<TreeViewNode> visibleRows;
        const auto rowLabel = [&](const TreeViewNode &node) -> TextBlock
        {
            const auto container = tree.ContainerFromNode(node);
            return container ? presetSurface(container, L"PresetRowLabel").try_as<TextBlock>() : nullptr;
        };
        for (const auto &node : group.Children())
            if (const auto label = rowLabel(node); label && label.ActualHeight() > 0)
                visibleRows.push_back(node);
        if (visibleRows.empty())
            throw std::runtime_error("The localized preset category has no visible rows");
        for (int cycle = 0; cycle < 3; ++cycle)
        {
            group.IsExpanded(false);
            co_await resume_after(std::chrono::milliseconds(70));
            co_await ui;
            group.IsExpanded(true);
            const auto rowsRestored = [&]
            {
                return std::all_of(visibleRows.begin(), visibleRows.end(), [&](const auto &node)
                {
                    const auto label = rowLabel(node);
                    return label && label.ActualHeight() > 0 && label.Text() == node.Content().template as<TextBlock>().Text();
                });
            };
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            while (!rowsRestored())
            {
                if (std::chrono::steady_clock::now() >= deadline)
                    throw std::runtime_error("Reopening a localized preset category hid or relabeled a visible row");
                co_await resume_after(std::chrono::milliseconds(25));
                co_await ui;
                tree.UpdateLayout();
            }
        }
        fs::create_directories(folder);
        auto obsoleteSettings = settings;
        obsoleteSettings.codec = int(cine::codecs().size());
        obsoleteSettings.save(shortPreset.u8string());
        settings.save(longPreset.u8string());
        configDirectory = fixture;
        PresetSearch().Text(L"");
        co_await resume_after(std::chrono::milliseconds(100));
        co_await ui;
        if (presetsFiltered || PresetTree().Visibility() != Visibility::Visible)
            throw std::runtime_error("Preset Browser did not restore the unfiltered tree");
        if (tree.RootNodes().Size() != 2)
            throw std::runtime_error("The unfiltered tree did not restore both preset libraries");
        const auto userPresets = tree.RootNodes().GetAt(0);
        const auto allSystemPresets = tree.RootNodes().GetAt(1);
        const auto list = presetSurface(tree, L"ListControl").try_as<ListView>();
        if (!list || allSystemPresets.Children().Size() == 0)
            throw std::runtime_error("The unfiltered system presets did not render a category list");
        allSystemPresets.IsExpanded(true);
        std::vector<TreeViewNode> categories{userPresets};
        for (const auto &category : allSystemPresets.Children())
            categories.push_back(category);
        for (const auto &category : categories)
            category.IsExpanded(false);
        if (userPresets.Children().Size() != 2)
            throw std::runtime_error("The temporary user presets did not appear in the tree");
        std::size_t checkedPresets = 0;
        for (const auto &category : categories)
        {
            category.IsExpanded(true);
            category.IsExpanded(false);
            co_await resume_after(std::chrono::milliseconds(70));
            co_await ui;
            category.IsExpanded(true);
            co_await resume_after(std::chrono::milliseconds(70));
            co_await ui;
            for (const auto &node : category.Children())
            {
                uint32_t index = 0;
                if (!list.Items().IndexOf(node, index))
                    throw std::runtime_error("Reopening a category omitted a preset from the tree list");
                list.ScrollIntoView(node);
                co_await resume_after(std::chrono::milliseconds(70));
                co_await ui;
                const auto label = rowLabel(node);
                if (!label || label.ActualHeight() <= 0 || label.Text() != node.Content().as<TextBlock>().Text())
                    throw std::runtime_error("Reopening a category hid or relabeled a preset");
                ++checkedPresets;
            }
            category.IsExpanded(false);
        }
        if (checkedPresets != cine::codecs().size() + 2)
            throw std::runtime_error("The unfiltered tree did not expose every preset");
        const auto obsolete = std::find_if(presetNodes.begin(), presetNodes.end(),
            [&](const auto &node) { return node.second == shortPreset.u8string(); });
        if (obsolete == presetNodes.end())
            throw std::runtime_error("The obsolete preset was missing from the user library");
        const auto obsoleteNode = obsolete->first;
        userPresets.IsExpanded(true);
        co_await resume_after(std::chrono::milliseconds(100));
        co_await ui;
        readSettings();
        tree.SelectedNode(obsoleteNode);
        co_await resume_after(std::chrono::milliseconds(100));
        co_await ui;
        const auto originalSettings = settings.values();
        bool rejected = false;
        try
        {
            loadPreset();
        }
        catch (const std::runtime_error &error)
        {
            if (std::string_view(error.what()) != "Invalid codec preset")
                throw;
            rejected = true;
        }
        if (!rejected)
            throw std::runtime_error("Applying a preset with an obsolete codec was not rejected");
        if (settings.values() != originalSettings)
            throw std::runtime_error("Rejecting an obsolete preset changed the export settings");
        if (tree.SelectedNode() != obsoleteNode || !DeletePresetButton().IsEnabled())
            throw std::runtime_error("Rejecting an obsolete preset removed its selection or disabled Delete");
        deleteUserPreset(shortPreset);
        if (fs::exists(shortPreset) || !fs::exists(longPreset) || settings.values() != originalSettings ||
            tree.RootNodes().GetAt(0).Children().Size() != 1)
            throw std::runtime_error("Deleting the obsolete preset did not preserve its neighboring preset and export settings");
        cleanup();
        allowClose = true;
        Close();
    }
    catch (const std::exception &error)
    {
        cleanup();
        std::fprintf(stderr, "WinUI localized preset search: %s\n", error.what());
        ExitProcess(1);
    }
}

fire_and_forget MainWindow::captureLocalizedWorkspace(fs::path path)
{
    auto lifetime = get_strong();
    try
    {
        const auto root = Content().as<Grid>();
        root.UpdateLayout();
        Media::Imaging::RenderTargetBitmap bitmap;
        co_await bitmap.RenderAsync(root);
        co_await saveWorkspaceImage(bitmap, path);

        const auto previousCodec = settings.codec;
        selectExportSection("Video");
        for (const int codec : {2, 3, previousCodec})
        {
            const auto key = "codec:" + std::to_string(codec);
            const auto preset = std::find_if(presetNodes.begin(), presetNodes.end(),
                [&](const auto &entry) { return entry.second == key; });
            if (preset == presetNodes.end())
                throw std::runtime_error("The Video codec test preset is missing");
            PresetTree().SelectedNode(preset->first);
            loadPreset();
            root.UpdateLayout();
            const auto input = settingControls.at("codec").as<ComboBox>();
            const auto caption = presetSurface(input, L"ExportChoiceText").try_as<TextBlock>();
            if (!caption || caption.Text() != to_hstring(cine::ui::tr(cine::codecs().at(codec).name.c_str())))
                throw std::runtime_error("Applying a preset did not update the visible Video codec");
        }

        selectExportSection("Rate control");
        const auto rateMode = settingControls.at("rateMode").as<ComboBox>();
        const auto group = rateMode.Parent().as<StackPanel>();
        const auto originalWidth = group.Width();
        const auto originalBackground = group.Background();
        const auto originalTheme = root.RequestedTheme();
        group.Width(180);
        const apartment_context fieldUi;
        for (const auto theme : {ElementTheme::Light, ElementTheme::Dark})
        {
            root.RequestedTheme(theme);
            co_await resume_after(std::chrono::milliseconds(150));
            co_await fieldUi;
            root.UpdateLayout();
            group.Background(SettingsPane().Background());
            const auto frame = presetSurface(rateMode, L"Background").as<Border>();
            const auto pathFrame = presetSurface(BrowserPath(), L"BorderElement").as<Border>();
            const auto outline = frame.BorderBrush().try_as<Media::SolidColorBrush>();
            const auto pathOutline = pathFrame.BorderBrush().try_as<Media::SolidColorBrush>();
            if (!outline || !pathOutline || outline.Color() != pathOutline.Color() ||
                frame.CornerRadius().TopLeft != pathFrame.CornerRadius().TopLeft)
                throw std::runtime_error("Export choices and text inputs have inconsistent outlines");
            const auto label = presetSurface(rateMode, L"ExportChoiceText").as<TextBlock>();
            if (!label || label.ActualHeight() <= 0 || label.TextWrapping() != TextWrapping::Wrap ||
                label.ActualHeight() > frame.ActualHeight() || label.ActualWidth() > frame.ActualWidth())
                throw std::runtime_error("The selected export option does not support wrapped text");
            Media::Imaging::RenderTargetBitmap fieldImage;
            co_await fieldImage.RenderAsync(group);
            co_await saveWorkspaceImage(fieldImage, path.parent_path() /
                (path.stem().wstring() + (theme == ElementTheme::Dark ? L"-choice-dark" : L"-choice-light") +
                    path.extension().wstring()));
        }
        const auto selectedRate = rateMode.SelectedItem();
        rateMode.Focus(FocusState::Keyboard);
        rateMode.IsDropDownOpen(true);
        co_await resume_after(std::chrono::milliseconds(150));
        co_await fieldUi;
        const auto option = selectedRate.as<ComboBoxItem>();
        const auto openLabel = presetSurface(option, L"ExportChoiceText").as<TextBlock>();
        if (!rateMode.IsDropDownOpen() || !openLabel || openLabel.ActualHeight() <= 0 ||
            openLabel.TextWrapping() != TextWrapping::Wrap || openLabel.ActualHeight() > option.ActualHeight())
            throw std::runtime_error("The open export list does not show its selected option in full");
        rateMode.IsDropDownOpen(false);
        if (rateMode.SelectedItem() != selectedRate)
            throw std::runtime_error("Closing the export list changed the selection");
        root.RequestedTheme(originalTheme);
        group.Background(originalBackground);
        group.Width(originalWidth);

        const auto header = CompactHeader();
        const auto run = QueueRunActions();
        const double scale = Root().XamlRoot().RasterizationScale();
        AppWindow().ResizeClient({int(640 * scale), int(640 * scale)});
        const apartment_context ui;
        co_await resume_after(std::chrono::milliseconds(150));
        co_await ui;
        root.UpdateLayout();
        const auto titleMenu = TitleMenuScroll();
        if (AppTitleBar().Content() != titleMenu || titleMenu.Content() != MainMenu() ||
            MainMenu().Items().Size() != 6 || titleMenu.ScrollableWidth() <= 0 ||
            titleMenu.ActualHeight() > AppTitleBar().ActualHeight() + 1)
            throw std::runtime_error("The narrow main menu did not stay scrollable in the title bar");
        const auto insets = header.Padding();
        const auto navigationViewport = CompactNavigationScroll();
        const auto navOrigin = navigationViewport.TransformToVisual(header).TransformPoint({0, 0});
        const auto runOrigin = run.TransformToVisual(header).TransformPoint({0, 0});
        if (run.Parent() != header || std::abs(runOrigin.Y - navOrigin.Y) > 1 ||
            navOrigin.X + navigationViewport.ActualWidth() > runOrigin.X + 1 ||
            runOrigin.X + run.ActualWidth() + insets.Right > header.ActualWidth() + 1)
            throw std::runtime_error("The localized compact header does not fit its queue controls on one row");
        Media::Imaging::RenderTargetBitmap compact;
        co_await compact.RenderAsync(root);
        co_await saveWorkspaceImage(compact, path.parent_path() /
            (path.stem().wstring() + L"-compact" + path.extension().wstring()));
        OnAction(AboutMenuItem(), nullptr);
        co_await resume_after(std::chrono::milliseconds(200));
        co_await ui;
        const auto about = AboutDialog();
        // A ContentDialog declared in the window presents its visible template in a popup.
        FrameworkElement aboutSurface{nullptr};
        for (const auto &popup : Media::VisualTreeHelper::GetOpenPopupsForXamlRoot(about.XamlRoot()))
            if (const auto surface = presetSurface(popup.Child(), L"BackgroundElement"); surface && surface.IsLoaded())
            {
                aboutSurface = surface;
                break;
            }
        if (!aboutSurface || aboutSurface.ActualWidth() <= 0)
            throw std::runtime_error("The About dialog has no visible popup surface");
        const auto closeAbout = presetSurface(aboutSurface, L"CloseButton").as<Button>();
        if (!dialogOpen || AboutHeading().Text() != AboutMenuItem().Text() ||
            AboutLicense().Text() != to_hstring(CINE_ENCODER_LICENSE) ||
            AboutGitHub().NavigateUri().RawUri() != to_hstring(CINE_ENCODER_WEBSITE_URL) ||
            AboutSupport().NavigateUri().RawUri() != to_hstring(CINE_ENCODER_DONATE_URL) ||
            AboutDescription().IsTextTrimmed() || AboutSupportLabel().IsTextTrimmed())
            throw std::runtime_error("The compact About dialog lost its localized content or links");
        for (const auto &action : {AboutGitHub().as<Control>(), AboutSupport().as<Control>(), closeAbout.as<Control>()})
            if (!action.IsTabStop() || !action.Focus(FocusState::Keyboard) ||
                Input::FocusManager::GetFocusedElement(about.XamlRoot()) != action)
                throw std::runtime_error("An About action cannot receive keyboard focus");
        for (const auto theme : {ElementTheme::Dark, ElementTheme::Light})
        {
            about.RequestedTheme(theme);
            co_await resume_after(std::chrono::milliseconds(200));
            co_await ui;
            about.UpdateLayout();
            Media::Imaging::RenderTargetBitmap aboutImage;
            co_await aboutImage.RenderAsync(aboutSurface);
            co_await saveWorkspaceImage(aboutImage, path.parent_path() /
                (path.stem().wstring() + (theme == ElementTheme::Dark ? L"-about-dark" : L"-about-light") +
                    path.extension().wstring()));
        }
        AppWindow().ResizeClient({int(360 * scale), int(480 * scale)});
        co_await resume_after(std::chrono::milliseconds(150));
        co_await ui;
        const auto bounds = about.XamlRoot().Size();
        if (aboutSurface.ActualWidth() > bounds.Width || aboutSurface.ActualHeight() > bounds.Height ||
            AboutHeading().IsTextTrimmed() || AboutDescription().IsTextTrimmed() ||
            AboutCopyright().IsTextTrimmed() || AboutSupportLabel().IsTextTrimmed())
            throw std::runtime_error("The About dialog clips its content when the window narrows");
        AppWindow().ResizeClient({int(640 * scale), int(640 * scale)});
        Automation::Peers::ButtonAutomationPeer(closeAbout)
            .GetPattern(Automation::Peers::PatternInterface::Invoke)
            .as<Automation::Provider::IInvokeProvider>().Invoke();
        const auto aboutDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (dialogOpen && std::chrono::steady_clock::now() < aboutDeadline)
        {
            co_await resume_after(std::chrono::milliseconds(25));
            co_await ui;
        }
        if (dialogOpen)
            throw std::runtime_error("The About dialog did not dismiss");
        const auto originalConfig = configDirectory;
        const auto namingFixture = cine::temporaryDirectory(path.parent_path());
        configDirectory = namingFixture;
        const auto namingFile = namingFixture / L"output-naming.xml";
        Notice().IsOpen(false);
        OnAction(AppSettingsMenuItem(), nullptr);
        co_await resume_after(std::chrono::milliseconds(150));
        co_await ui;
        const auto findNamingDialog = [&]() -> ContentDialog
        {
            for (const auto &popup : Media::VisualTreeHelper::GetOpenPopupsForXamlRoot(root.XamlRoot()))
                if (const auto child = popup.Child())
                {
                    if (const auto dialog = child.try_as<ContentDialog>())
                        return dialog;
                    if (const auto dialog = presetSurface(child, L"OutputNamingDialog").try_as<ContentDialog>())
                        return dialog;
                }
            return nullptr;
        };
        const auto namingDialog = findNamingDialog();
        if (!namingDialog)
            throw std::runtime_error("File > Settings did not open the output naming dialog");
        const auto shortcuts = AppSettingsMenuItem().KeyboardAccelerators();
        if (shortcuts.Size() != 1 ||
            shortcuts.GetAt(0).Key() != static_cast<Windows::System::VirtualKey>(VK_OEM_COMMA) ||
            shortcuts.GetAt(0).Modifiers() != Windows::System::VirtualKeyModifiers::Control ||
            namingDialog.DefaultButton() != ContentDialogButton::Primary)
            throw std::runtime_error("Settings lost its keyboard shortcut or default save action");
        const auto form = namingDialog.Content().as<StackPanel>();
        const auto nameMode = presetSurface(form, L"OutputNameMode").as<ComboBox>();
        if (Input::FocusManager::GetFocusedElement(root.XamlRoot()) != nameMode)
            throw std::runtime_error("Initial focus in Settings did not land on the filename mode");
        const auto name = presetSurface(form, L"OutputCustomName").as<TextBox>();
        const auto suffixMode = presetSurface(form, L"OutputSuffixMode").as<ComboBox>();
        const auto suffix = presetSurface(form, L"OutputManualSuffix").as<TextBox>();
        const auto timestamp = presetSurface(form, L"OutputTimestampFormat").as<TextBox>();
        nameMode.SelectedIndex(1);
        if (name.Text() != L"output" || !name.IsEnabled())
            throw std::runtime_error("The custom filename field did not show its default");
        name.Text(L"../invalid");
        if (namingDialog.IsPrimaryButtonEnabled())
            throw std::runtime_error("The Settings dialog accepted a path as a filename");
        name.Text(L"output");
        suffix.Text(L"_custom");
        suffixMode.SelectedIndex(1);
        if (timestamp.Visibility() != Visibility::Visible || timestamp.Text() != L"_hhmmss_MMddyyyy" ||
            suffix.Visibility() != Visibility::Collapsed || !namingDialog.IsPrimaryButtonEnabled())
            throw std::runtime_error("The timestamp mode did not show its read-only format");
        Media::Imaging::RenderTargetBitmap namingImage;
        co_await namingImage.RenderAsync(namingDialog);
        co_await saveWorkspaceImage(namingImage, path.parent_path() /
            (path.stem().wstring() + L"-settings" + path.extension().wstring()));
        namingDialog.RequestedTheme(ElementTheme::Light);
        name.Focus(FocusState::Keyboard);
        namingDialog.UpdateLayout();
        if (name.ActualTheme() != ElementTheme::Light || name.FocusState() != FocusState::Keyboard ||
            timestamp.IsEnabled())
            throw std::runtime_error("Settings lost its focused or disabled editor state in light theme");
        co_await namingImage.RenderAsync(namingDialog);
        co_await saveWorkspaceImage(namingImage, path.parent_path() /
            (path.stem().wstring() + L"-settings-light" + path.extension().wstring()));
        suffixMode.SelectedIndex(0);
        if (suffix.Text() != L"_custom" || suffix.Visibility() != Visibility::Visible)
            throw std::runtime_error("The Settings dialog lost the manual suffix");
        namingDialog.Hide();
        const auto closeDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (dialogOpen && std::chrono::steady_clock::now() < closeDeadline)
        {
            co_await resume_after(std::chrono::milliseconds(25));
            co_await ui;
        }
        if (dialogOpen || settings.outputNaming.suffix == "_custom" || fs::exists(namingFile))
            throw std::runtime_error("Closing Settings without saving changed output naming");
        OnAction(AppSettingsMenuItem(), nullptr);
        co_await resume_after(std::chrono::milliseconds(150));
        co_await ui;
        const auto saveDialog = findNamingDialog();
        if (!saveDialog)
            throw std::runtime_error("Settings did not reopen after cancel");
        const auto saveForm = saveDialog.Content().as<StackPanel>();
        presetSurface(saveForm, L"OutputNameMode").as<ComboBox>().SelectedIndex(1);
        presetSurface(saveForm, L"OutputCustomName").as<TextBox>().Text(L"export");
        presetSurface(saveForm, L"OutputManualSuffix").as<TextBox>().Text(L"_checked");
        const auto saveButton = presetSurface(saveDialog, L"PrimaryButton").as<Button>();
        Automation::Peers::ButtonAutomationPeer(saveButton)
            .GetPattern(Automation::Peers::PatternInterface::Invoke)
            .as<Automation::Provider::IInvokeProvider>().Invoke();
        const auto saveDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (dialogOpen && std::chrono::steady_clock::now() < saveDeadline)
        {
            co_await resume_after(std::chrono::milliseconds(25));
            co_await ui;
        }
        if (dialogOpen || !settings.outputNaming.useCustomName ||
            settings.outputNaming.customName != "export" || settings.outputNaming.suffix != "_checked")
            throw std::runtime_error("Saving Settings did not apply output naming");
        cine::OutputNaming loaded;
        loaded.load(namingFile.u8string());
        if (!loaded.useCustomName || loaded.customName != "export" || loaded.suffix != "_checked")
            throw std::runtime_error("Saving Settings did not write reloadable output naming preferences");
        settings.outputNaming = std::move(loaded);
        OnAction(AppSettingsMenuItem(), nullptr);
        co_await resume_after(std::chrono::milliseconds(150));
        co_await ui;
        const auto reopened = findNamingDialog();
        if (!reopened || presetSurface(reopened.Content().as<StackPanel>(), L"OutputCustomName").as<TextBox>().Text() != L"export")
            throw std::runtime_error("Reopening Settings did not restore the saved custom name");
        reopened.Hide();
        configDirectory = originalConfig;
        fs::remove(namingFile);
        fs::remove(namingFixture);
        allowClose = true;
        Close();
    }
    catch (const std::exception &error)
    {
        std::fprintf(stderr, "WinUI localization screenshot: %s\n", error.what());
        ExitProcess(1);
    }
    catch (const winrt::hresult_error &error)
    {
        std::fprintf(stderr, "WinUI localization screenshot: %s\n", to_string(error.message()).c_str());
        ExitProcess(1);
    }
}

void MainWindow::StartSmokeTest()
{
    std::array<cine::QueueEntry, 4> namedSources;
    namedSources[0].path = "batch/a/camera/clip.mp4";
    namedSources[1].path = "batch/b/camera/clip.mp4";
    namedSources[2].path = "batch/c/drone/clip.mp4";
    namedSources[3].path = "batch/a/camera/unique.mp4";
    for (unsigned index = 0; index < namedSources.size(); ++index)
        namedSources[index].id = index + 1;
    const auto labels = cine::queueSourceFolders(
        std::array{&namedSources[0], &namedSources[1], &namedSources[2], &namedSources[3]});
    if (labels.size() != 3 || fs::u8path(labels.at(1)) != fs::path("a") / "camera" ||
        fs::u8path(labels.at(2)) != fs::path("b") / "camera" || labels.at(3) != "drone")
        throw std::runtime_error("Queue source folders did not distinguish matching filenames");

    smokeTest = true;
    if (!queue.entries().empty())
    {
        const auto count = queue.entries().size();
        const auto source = queue.entries().front()->path;
        const auto folder = fs::u8path(source).parent_path().u8string();
        AddFiles({source, source, folder}, false, 1);
        tick();
        const hstring feedback = L"Skipped 2 files already in the queue · 1 file unavailable · 1 non-file item skipped";
        if (queue.entries().size() != count || StatusLabel().Text() != feedback)
            throw std::runtime_error("Skipped sources did not produce the expected queue feedback");
        transientStatusUntil = std::chrono::steady_clock::now();
        tick();
        if (StatusLabel().Text() == feedback)
            throw std::runtime_error("Source import feedback obscured the queue status after expiring");
    }
    const auto mediaDirectory = workspace.mediaDirectory;
    const auto visibleItems = MediaBrowserList().Items().Size();
    const auto browserCountStyle = BrowserCount().Style();
    wchar_t module[32768]{};
    if (const auto length = GetModuleFileNameW(nullptr, module, DWORD(std::size(module)));
        length && length < std::size(module) && !mediaDirectory.empty())
    {
        BrowserPath().Text(module);
        refreshMediaBrowser(fs::path(module));
        if (BrowserPath().Text() != to_hstring(mediaDirectory) ||
            BrowserCount().Text() != L"Could not open folder" ||
            MediaBrowserList().Items().Size() != visibleItems)
            throw std::runtime_error("An invalid media folder did not preserve the browser location");
        BrowserPath().Text(module);
        refreshMediaBrowser(fs::path(module), true);
        if (BrowserPath().Text() != hstring(module) || workspace.mediaDirectory != mediaDirectory ||
            BrowserCount().Text() != L"Could not open folder" ||
            BrowserCount().Style() == browserCountStyle ||
            Automation::AutomationProperties::GetHelpText(BrowserPath()).empty() ||
            MediaBrowserList().Items().Size() != visibleItems)
            throw std::runtime_error("An invalid typed path was not kept available for correction");
        reloadMediaBrowser(false);
        if (BrowserPath().Text() != to_hstring(mediaDirectory) ||
            MediaBrowserList().Items().Size() != visibleItems ||
            BrowserCount().Style() != browserCountStyle ||
            !Automation::AutomationProperties::GetHelpText(BrowserPath()).empty())
            throw std::runtime_error("Restoring the current folder did not clear its error presentation");
        const auto moduleFolder = fs::path(module).parent_path();
        const auto pathTooltip = ToolTipService::GetToolTip(BrowserPath()).as<StackPanel>();
        const auto tooltipPath = pathTooltip.Children().GetAt(0).as<TextBlock>();
        refreshMediaBrowser(moduleFolder / L"");
        if (workspace.mediaDirectory != moduleFolder.u8string() ||
            BrowserUpButton().IsEnabled() != (moduleFolder != moduleFolder.root_path()))
            throw std::runtime_error("A trailing separator changed parent folder navigation");
        if (tooltipPath.Text() != BrowserPath().Text())
            throw std::runtime_error("The media browser tooltip does not show the full folder path");
        if (BrowserCount().Style() != browserCountStyle ||
            !Automation::AutomationProperties::GetHelpText(BrowserPath()).empty())
            throw std::runtime_error("Opening a valid folder did not clear its error presentation");
        if (BrowserAddButton().IsEnabled())
            throw std::runtime_error("Add to Queue is enabled with an empty selection");
        const auto mediaIcon = [](ListViewItem const &row)
        {
            return row.Content().as<Grid>().Children().GetAt(0).as<Viewbox>().Child();
        };
        const auto files = MediaBrowserList().Items();
        for (const auto &item : files)
        {
            const auto row = item.as<ListViewItem>();
            if (fs::u8path(to_string(unbox_value<hstring>(row.Tag()))) == fs::path(module))
            {
                const auto label = row.Content().as<Grid>().Children().GetAt(1).as<Grid>();
                const auto stem = label.Children().GetAt(0).as<TextBlock>().Text();
                const auto ending = label.Children().GetAt(1).as<TextBlock>().Text();
                if (stem + ending != to_hstring(fs::path(module).filename().u8string()) ||
                    Automation::AutomationProperties::GetName(row) != stem + ending)
                    throw std::runtime_error("The media browser did not preserve the accessible filename");
                if (mediaIcon(row).as<SymbolIcon>().Symbol() != Symbol::Document)
                    throw std::runtime_error("An ordinary file did not use the document icon");
                const auto menu = row.ContextFlyout().try_as<MenuFlyout>();
                if (!menu || menu.Items().Size() != 2 ||
                    menu.Items().GetAt(0).as<MenuFlyoutItem>().Text() != L"Add to Queue" ||
                    menu.Items().GetAt(1).as<MenuFlyoutItem>().Text() != L"Show in File Explorer")
                    throw std::runtime_error("A media file is missing a context menu action");
                MediaBrowserList().SelectedItems().Append(row);
                break;
            }
        }
        if (!BrowserAddButton().IsEnabled())
            throw std::runtime_error("A selected file did not enable Add to Queue");
        const auto child = fs::path(module).parent_path();
        OnAction(BrowserUpButton(), nullptr);
        const auto previousFolder = MediaBrowserList().SelectedItem().try_as<ListViewItem>();
        if (!previousFolder || fs::u8path(to_string(unbox_value<hstring>(previousFolder.Tag()))) != child ||
            BrowserAddButton().IsEnabled())
            throw std::runtime_error("Going up did not select the previous folder");
        if (tooltipPath.Text() != to_hstring(child.parent_path().u8string()))
            throw std::runtime_error("The media browser tooltip did not follow parent folder navigation");

        const auto largeFolder = fs::temp_directory_path() /
            (L"cine-media-browser-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                std::to_wstring(GetTickCount64()));
        const auto subfolder = largeFolder / L"zz-folder";
        fs::create_directories(subfolder);
        for (int index = 2000; index >= 1000; --index)
            std::ofstream(largeFolder / (std::to_wstring(index) + L".mp4"));
        const auto showsExpectedRows = [&]()
        {
            const auto rows = MediaBrowserList().Items();
            if (rows.Size() != 1000 || BrowserCount().Text() != L"Showing 1000 of 1002 items" ||
                BrowserAllFilesButton().Visibility() != Visibility::Visible)
                return false;
            constexpr std::array indices{0u, 1u, 999u};
            const std::array expected{subfolder, largeFolder / L"1000.mp4", largeFolder / L"1998.mp4"};
            for (std::size_t index = 0; index < indices.size(); ++index)
            {
                const auto row = rows.GetAt(indices[index]).as<ListViewItem>();
                const auto icon = mediaIcon(row);
                const auto tooltip = ToolTipService::GetToolTip(row).try_as<TextBlock>();
                const bool expectedIcon = index == 0 ? bool(icon.as<PathIcon>().Data()) :
                    icon.as<SymbolIcon>().Symbol() == Symbol::Video;
                if (fs::u8path(to_string(unbox_value<hstring>(row.Tag()))) != expected[index] || !expectedIcon ||
                    !tooltip || tooltip.Text() != to_hstring(expected[index].u8string()) ||
                    tooltip.TextWrapping() != TextWrapping::Wrap || tooltip.MaxWidth() > 420)
                    return false;
            }
            return true;
        };
        refreshMediaBrowser(largeFolder);
        const bool firstListingCorrect = showsExpectedRows();
        auto browserRows = MediaBrowserList().Items();
        bool countLabelCorrect = false;
        if (firstListingCorrect)
        {
            auto selection = MediaBrowserList().SelectedItems();
            selection.Append(browserRows.GetAt(1));
            selection.Append(browserRows.GetAt(2));
            selection.Append(browserRows.GetAt(0));
            const auto add = BrowserAddButton();
            const auto padding = add.Padding();
            countLabelCorrect = add.IsEnabled() && padding.Left >= 8 && padding.Right >= 8 &&
                unbox_value<hstring>(add.Content()) == L"Add 2 files" &&
                Automation::AutomationProperties::GetName(add) == L"Add 2 files to queue" &&
                cine::browserDropCaption(selectedBrowserFiles().size()) == "Add 2 files to queue";
        }
        if (firstListingCorrect)
        {
            if (MediaBrowserList().SelectedItem() == browserRows.GetAt(0))
                throw std::runtime_error("The folder activation fixture did not keep a file as the primary selection");
            activateBrowserSelection(browserRows.GetAt(0).as<ListViewItem>());
        }
        else
            refreshMediaBrowser(subfolder);
        const bool emptyListingCorrect =
            MediaBrowserList().Items().Size() == 0 && BrowserCount().Text() == L"No visible items" &&
            BrowserEmptyHint().Visibility() == Visibility::Visible &&
            BrowserAllFilesButton().Visibility() == Visibility::Collapsed;
        const auto audioFile = subfolder / L"Track.WAV";
        std::ofstream{audioFile};
        refreshMediaBrowser(subfolder);
        const auto audioRows = MediaBrowserList().Items();
        const bool audioIconCorrect = audioRows.Size() == 1 &&
            mediaIcon(audioRows.GetAt(0).as<ListViewItem>()).as<SymbolIcon>().Symbol() == Symbol::MusicInfo;
        fs::remove(audioFile);
        OnAction(BrowserUpButton(), nullptr);
        const auto selectedFolder = MediaBrowserList().SelectedItem().try_as<ListViewItem>();
        const bool selectedPreviousFolder = selectedFolder &&
            unbox_value<hstring>(selectedFolder.Tag()) == to_hstring(subfolder.u8string());
        const auto attributes = GetFileAttributesW(subfolder.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES ||
            !SetFileAttributesW(subfolder.c_str(), attributes | FILE_ATTRIBUTE_HIDDEN))
            throw std::runtime_error("Could not hide the folder fixture");
        refreshMediaBrowser(subfolder);
        OnAction(BrowserUpButton(), nullptr);
        const auto fallbackRow = MediaBrowserList().SelectedItem().try_as<ListViewItem>();
        const bool selectedFirstVisible = fallbackRow &&
            unbox_value<hstring>(fallbackRow.Tag()) == to_hstring((largeFolder / L"1000.mp4").u8string());
        if (!SetFileAttributesW(subfolder.c_str(), attributes))
            throw std::runtime_error("Could not restore the folder fixture attributes");
        refreshMediaBrowser(largeFolder);
        const bool secondListingCorrect = showsExpectedRows();
        bool retainsMissingSelection = false;
        bool reloadRestoredSelection = false;
        if (secondListingCorrect)
        {
            const auto missingFile = largeFolder / L"1000.mp4";
            fs::remove(missingFile);
            MediaBrowserList().SelectedItems().Append(MediaBrowserList().Items().GetAt(1));
            retainsMissingSelection = selectedBrowserFiles() == std::vector<std::string>{missingFile.u8string()};
            const auto remainingFile = largeFolder / L"1998.mp4";
            MediaBrowserList().SelectedItems().Append(MediaBrowserList().Items().GetAt(999));
            reloadMediaBrowser(false);
            reloadRestoredSelection = selectedBrowserFiles() == std::vector<std::string>{remainingFile.u8string()} &&
                BrowserAddButton().IsEnabled();
        }
        const auto crowded = largeFolder / L"crowded";
        const auto lastFolder = crowded / L"zz-previous-folder";
        fs::create_directories(lastFolder);
        for (int index = 1000; index < 2000; ++index)
            fs::create_directory(crowded / std::to_wstring(index));
        refreshMediaBrowser(lastFolder);
        OnAction(BrowserUpButton(), nullptr);
        const auto previousFolderSelected = [&]
        {
            const auto restoredFolder = MediaBrowserList().SelectedItem().try_as<ListViewItem>();
            return MediaBrowserList().Items().Size() == 1000 && restoredFolder &&
                unbox_value<hstring>(restoredFolder.Tag()) == to_hstring(lastFolder.u8string());
        };
        const bool retainedFolder = previousFolderSelected();
        reloadMediaBrowser(false);
        const bool refreshedFolder = previousFolderSelected();
        refreshMediaBrowser(fs::u8path(mediaDirectory));
        for (int index = 1000; index < 2000; ++index)
            fs::remove(crowded / std::to_wstring(index));
        fs::remove(lastFolder);
        fs::remove(crowded);
        if (!retainedFolder || !refreshedFolder)
            throw std::runtime_error("Going up or refreshing lost the previous folder in a bounded listing");
        for (int index = 1000; index <= 2000; ++index)
            fs::remove(largeFolder / (std::to_wstring(index) + L".mp4"));
        fs::remove(subfolder);
        fs::remove(largeFolder);
        if (!audioIconCorrect)
            throw std::runtime_error("An uppercase audio extension did not use the audio icon");
        if (!selectedPreviousFolder || !selectedFirstVisible)
            throw std::runtime_error("Parent navigation did not select the previous folder or the first visible item");
        if (!firstListingCorrect || !secondListingCorrect || !emptyListingCorrect || !countLabelCorrect)
            throw std::runtime_error("The media browser did not preserve large and empty folder listings");
        if (!retainsMissingSelection)
            throw std::runtime_error("A file removed after listing was silently dropped from the import selection");
        if (!reloadRestoredSelection)
            throw std::runtime_error("Refreshing the folder did not preserve the surviving selected file");
        if (BrowserAddButton().IsEnabled())
            throw std::runtime_error("Changing folders did not clear Add to Queue availability");
    }
    const auto previousLog = logText;
    const auto previousDisplay = LogText().Text();
    const auto previousTab = EditorTabs().SelectedIndex();
    EditorTabs().SelectedIndex(3);
    logText.clear();
    appendLog("First diagnostic");
    LogText().Select(0, 5);
    appendLog("Second diagnostic");
    if (LogText().SelectedText() != L"First")
        throw std::runtime_error("Incoming diagnostics cleared the log selection");
    logText = previousLog;
    LogText().Text(previousDisplay);
    EditorTabs().SelectedIndex(previousTab);

    auto verify = [&](bool checkInitialExpansion = false)
    {
        const auto selected = PresetTree().SelectedNode();
        if (!selected || to_string(selected.Content().as<TextBlock>().Text()) != activePreset)
            throw std::runtime_error("Active preset is not highlighted");
        if (ActivePresetLabel().Text() != to_hstring("Preset: " + activePreset) ||
            ExportContainerLabel().Text() != to_hstring("Output: ." + settings.container))
            throw std::runtime_error("Export settings does not show the active preset and container");
        for (const auto &root : PresetTree().RootNodes())
            if (root.Content().as<TextBlock>().Text() == L"System Presets")
                for (const auto &group : root.Children())
                {
                    bool containsSelected = false;
                    for (const auto &node : group.Children())
                        containsSelected = containsSelected || node == selected;
                    if (containsSelected && !group.IsExpanded())
                        throw std::runtime_error("The active preset group is collapsed");
                    if (checkInitialExpansion && !containsSelected && group.IsExpanded())
                        throw std::runtime_error("An unselected preset group starts expanded");
                }
    };
    if (workspace.selectedPreset != workspace.systemPreset(cine::EncodingSettings{}.codec))
        throw std::runtime_error("Default H.264 preset is not selected");
    verify(true);
    const auto &systemPresets = cine::codecs();
    for (size_t index = 0; index < systemPresets.size(); ++index)
    {
        const auto key = "codec:" + std::to_string(index);
        const auto isPreset = [&](const auto &item) { return item.second == key; };
        const auto entry = std::find_if(presetNodes.begin(), presetNodes.end(), isPreset);
        const auto &preset = systemPresets[index];
        const auto suffix = cine::codecUnavailableReason(int(index)).empty() ? "" : " (unavailable)";
        if (entry == presetNodes.end() || std::find_if(std::next(entry), presetNodes.end(), isPreset) != presetNodes.end() ||
            entry->first.Content().as<TextBlock>().Text() != to_hstring(preset.name + suffix) ||
            entry->first.Parent().Content().as<TextBlock>().Text() != to_hstring(cine::presetGroup(preset)))
            throw std::runtime_error("Preset Browser has a missing, duplicate or mislabeled row for " + preset.name);
    }
    if (DeletePresetButton().IsEnabled() || !SavePresetButton().IsEnabled() ||
        !PresetTransferButton().IsEnabled() || !ImportPresetMenuItem().IsEnabled() ||
        ExportPresetMenuItem().IsEnabled() || ExportPresetPanelItem().IsEnabled())
        throw std::runtime_error("Preset actions were wrong with a system preset selected");
    TreeViewNode userPreset;
    TextBlock userPresetLabel;
    userPresetLabel.Text(L"Smoke test user preset");
    userPreset.Content(userPresetLabel);
    PresetTree().RootNodes().GetAt(0).Children().Append(userPreset);
    presetNodes.emplace_back(userPreset, "smoke-user-preset.xml");
    PresetTree().SelectedNode(userPreset);
    OnPresetSelectionChanged(nullptr, nullptr);
    if (!DeletePresetButton().IsEnabled() ||
        !ExportPresetMenuItem().IsEnabled() || !ExportPresetPanelItem().IsEnabled())
        throw std::runtime_error("A selected user preset did not enable deletion and export");
    const auto transferButton = PresetTransferButton();
    const auto transferMenu = transferButton.Flyout().as<MenuFlyout>();
    const auto transferItems = transferMenu.Items();
    const bool transferCommandsAvailable = transferItems.Size() == 2 &&
        transferItems.GetAt(0).as<MenuFlyoutItem>().Tag().as<hstring>() == L"import-preset" &&
        transferItems.GetAt(0).IsEnabled() && transferItems.GetAt(1) == ExportPresetPanelItem() &&
        ExportPresetPanelItem().Tag().as<hstring>() == L"export-preset";
    if (!transferCommandsAvailable)
        throw std::runtime_error("The preset file menu did not expose both actions for the selected preset");
    refreshPresets();
    if (DeletePresetButton().IsEnabled() ||
        ExportPresetMenuItem().IsEnabled() || ExportPresetPanelItem().IsEnabled())
        throw std::runtime_error("Restoring the system preset did not disable deletion and export");
    auto apply = [&](int codec, bool checkExpansion = true)
    {
        const auto key = "codec:" + std::to_string(codec);
        const auto found = std::find_if(presetNodes.begin(), presetNodes.end(),
            [&](const auto &item)
            {
                return item.second == key;
            });
        if (found == presetNodes.end())
            throw std::runtime_error("Smoke test preset is missing");
        // The preset row is visible before it can be selected by the user.
        found->first.Parent().IsExpanded(true);
        PresetTree().SelectedNode(found->first);
        loadPreset();
        refreshPresets();
        if (checkExpansion)
            verify();
    };
    if (module[0])
    {
        const auto output = OutputDirectory().Text();
        const auto preset = workspace.selectedPreset;
        OutputDirectory().Text(module);
        OnSettingsChanged(nullptr, nullptr);
        if (OutputFolderHint().Visibility() != Visibility::Visible ||
            OutputFolderErrorOutline().Visibility() != Visibility::Visible ||
            OutputFolderErrorOutline().CornerRadius() != OutputDirectory().CornerRadius() ||
            std::wstring_view(OutputFolderHint().Text()).find(L"points to a file") == std::wstring_view::npos ||
            Automation::AutomationProperties::GetHelpText(OutputDirectory()) != OutputFolderHint().Text())
            throw std::runtime_error("An invalid output folder did not show its hint");
        if (workspace.selectedPreset != preset || !PresetTree().SelectedNode())
            throw std::runtime_error("Editing the output folder cleared the selected system preset");
        OnOutputPathChanged(nullptr, nullptr);
        const auto pathTooltip = ToolTipService::GetToolTip(OutputDirectory()).try_as<TextBlock>();
        if (!ResetOutputFolderButton().IsEnabled() ||
            !pathTooltip || pathTooltip.Text() != hstring(module) ||
            pathTooltip.TextWrapping() != TextWrapping::Wrap || pathTooltip.MaxWidth() > 420)
            throw std::runtime_error("The output field did not offer the full path or a reset");
        const hstring longPath(L"D:\\Готовые файлы\\" + std::wstring(180, L'W') + L"\\Экспорт");
        OutputDirectory().Text(longPath);
        OnOutputPathChanged(nullptr, nullptr);
        const auto longTooltip = ToolTipService::GetToolTip(OutputDirectory()).as<TextBlock>();
        longTooltip.Measure({420, 1000});
        TextBlock singleLine;
        singleLine.Text(longPath);
        singleLine.Measure({420, 1000});
        if (longTooltip.Text() != longPath || longTooltip.DesiredSize().Width > 420 ||
            longTooltip.DesiredSize().Height <= singleLine.DesiredSize().Height)
            throw std::runtime_error("The long edited output path did not wrap in its tooltip");
        OnAction(ResetOutputFolderButton(), nullptr);
        if (!OutputDirectory().Text().empty() || !settings.outputDirectory.empty() ||
            ResetOutputFolderButton().IsEnabled() || OutputFolderHint().Visibility() != Visibility::Collapsed ||
            OutputFolderErrorOutline().Visibility() != Visibility::Collapsed)
            throw std::runtime_error("Resetting output did not restore source folders");
        OutputDirectory().Text(output);
        OnSettingsChanged(nullptr, nullptr);
        if (OutputFolderHint().Visibility() != Visibility::Collapsed)
            throw std::runtime_error("Correcting an output folder left its hint visible");
        apply(cine::EncodingSettings{}.codec);
    }
    const auto checkPresetGroup = [&](const char *name, const wchar_t *group, const wchar_t *query)
    {
        const auto &codecs = cine::codecs();
        const auto codec = std::find_if(codecs.begin(), codecs.end(),
            [&](const auto &preset) { return preset.name == name; });
        if (codec == codecs.end())
            throw std::runtime_error(std::string("Missing system preset: ") + name);
        PresetSearch().Text(query);
        OnPresetSearch(nullptr, nullptr);
        const auto key = "codec:" + std::to_string(codec - codecs.begin());
        const auto found = std::find_if(presetNodes.begin(), presetNodes.end(),
            [&](const auto &item) { return item.second == key; });
        if (found == presetNodes.end() || found->first.Parent().Content().as<TextBlock>().Text() != group)
            throw std::runtime_error(std::string("Preset group search did not show ") + name);
        if (codec->audioContainer.empty() && codec->video.mode == cine::Job::StreamMode::Copy &&
            Automation::AutomationProperties::GetHelpText(found->first.Content().as<TextBlock>()) !=
                L"Copies the video stream without re-encoding.")
            throw std::runtime_error("The Source preset did not explain stream copy");
        if (!codec->audioContainer.empty())
        {
            const auto label = found->first.Content().as<TextBlock>();
            const auto tooltip = ToolTipService::GetToolTip(label).as<TextBlock>();
            const auto expectedFormat = to_hstring("Audio-only export to ." + codec->audioContainer);
            if (std::wstring_view(tooltip.Text()).find(std::wstring_view(expectedFormat)) == std::wstring_view::npos)
                throw std::runtime_error("An audio preset did not show its output format");
        }
    };
    checkPresetGroup("XAVC 4:2:2", L"Broadcast & Production", L"Broadcast & Production");
    checkPresetGroup("XAVC 4:2:2", L"Broadcast & Production", L"  broadcast   XAVC ");
    checkPresetGroup("Source", L"Stream Copy", L"Stream Copy");
    checkPresetGroup("VP9 4:2:0 10 bit", L"Web Video", L"VP9 .webm opus");
    checkPresetGroup("Source", L"Stream Copy", L"passthrough");
    checkPresetGroup("Source", L"Stream Copy", L"stream-copy");
    checkPresetGroup("WAV PCM 16-bit", L"Audio Only", L"audio-only .wav");
    checkPresetGroup("FLAC Lossless", L"Audio Only", L"audio only flac");
    checkPresetGroup("AAC 192 kbps", L"Audio Only", L"audio only .m4a");
    PresetSearch().Text(L"");
    OnPresetSearch(nullptr, nullptr);
    const auto previousExportSection = SettingCategory().SelectedIndex();
    for (size_t index = 0; index < cine::codecs().size(); ++index)
    {
        const auto &preset = cine::codecs()[index];
        if (preset.audioContainer.empty() || !cine::codecUnavailableReason(int(index)).empty())
            continue;
        const auto directory = settings.outputDirectory;
        PresetSearch().Text(to_hstring(preset.name));
        OnPresetSearch(nullptr, nullptr);
        apply(int(index), false);
        PresetSearch().Text(L"");
        OnPresetSearch(nullptr, nullptr);
        if (settings.container != preset.audioContainer || settings.audio != preset.audioEncoder ||
            settings.includesTrack(cine::Job::MediaType::Video) ||
            settings.includesTrack(cine::Job::MediaType::Subtitle) ||
            settings.outputDirectory != directory ||
            workspace.selectedPreset != workspace.systemPreset(int(index)) ||
            !PresetTree().SelectedNode() || !PresetTree().SelectedNode().Parent().IsExpanded())
            throw std::runtime_error("Applying " + preset.name + " left container " + settings.container +
                ", audio " + settings.audio + ", preset " + workspace.selectedPreset +
                ", selection " + (PresetTree().SelectedNode() ? "present" : "missing") +
                ", output directory " + (settings.outputDirectory == directory ? "unchanged" : "changed"));
        if (settingControls.at("codec").Visibility() != Visibility::Collapsed ||
            settingControls.at("subtitle").Visibility() != Visibility::Collapsed ||
            settingControls.at("container").Visibility() != Visibility::Visible ||
            ExportContainerLabel().Text() != to_hstring("Audio · ." + preset.audioContainer) ||
            unbox_value<hstring>(SettingCategory().SelectedItem()) != L"Audio & subtitles")
            throw std::runtime_error("Audio-only export did not hide the unused codec fields");
        const auto exportSummary = Automation::AutomationProperties::GetName(ExportContainerLabel());
        const auto summary = std::wstring_view(exportSummary);
        if (preset.audioEncoder == "pcm_s16le" && summary.find(L"Audio: PCM 16-bit") == std::wstring_view::npos)
            throw std::runtime_error("The WAV preset did not use the PCM 16-bit label in the export summary");
        const auto bitrate = to_hstring(std::to_string(settings.audioBitrate) + " kbit/s");
        if (preset.audioEncoder == "aac" ? summary.find(bitrate) == std::wstring_view::npos
                                         : summary.find(L"kbit/s") != std::wstring_view::npos)
            throw std::runtime_error("The export summary showed the wrong audio bitrate for " + preset.name);
        PresetTree().SelectedNode().Parent().IsExpanded(false);
    }
    apply(cine::EncodingSettings{}.codec);
    SettingCategory().SelectedIndex(previousExportSection);
    if (settingControls.at("codec").Visibility() != Visibility::Visible ||
        settingControls.at("subtitle").Visibility() != Visibility::Visible)
        throw std::runtime_error("Switching to video did not restore codec fields");

    const auto hardware = std::find_if(cine::codecs().begin(), cine::codecs().end(),
        [](const auto &preset)
        {
            return preset.video.codec == "hevc_nvenc";
        });
    if (hardware == cine::codecs().end())
        throw std::runtime_error("Hardware preset is missing");
    const auto hardwareIndex = int(std::distance(cine::codecs().begin(), hardware));
    if (const auto reason = cine::codecUnavailableReason(hardwareIndex); reason.empty())
        apply(hardwareIndex);
    else
    {
        const auto key = "codec:" + std::to_string(hardwareIndex);
        const auto found = std::find_if(presetNodes.begin(), presetNodes.end(),
            [&](const auto &item) { return item.second == key; });
        if (found == presetNodes.end())
            throw std::runtime_error("Unavailable hardware preset is missing");
        const auto node = found->first;
        const auto label = node.Content().as<TextBlock>();
        const auto tooltip = ToolTipService::GetToolTip(label).as<TextBlock>();
        const auto presetHelp = cine::presetUnavailableHelp(*hardware, reason);
        if (tooltip.Text() !=
                to_hstring(hardware->name + "\nEncoder: " + hardware->video.codec + " · Output: ." + hardware->videoContainer + "\n" + presetHelp) ||
            tooltip.TextWrapping() != TextWrapping::Wrap ||
            Automation::AutomationProperties::GetHelpText(label) != to_hstring(presetHelp))
            throw std::runtime_error("Unavailable preset is missing its tooltip or accessibility text");
        const auto original = settings.values();
        PresetTree().SelectedNode(node);
        updatePresetActions();
        if (ApplyPresetMenuItem().IsEnabled() ||
            Automation::AutomationProperties::GetHelpText(ApplyPresetMenuItem()) != to_hstring(reason))
            throw std::runtime_error("An unavailable preset did not disable Apply and explain why");
        loadPreset();
        if (PresetTree().SelectedNode() != node || settings.values() != original ||
            !Notice().IsOpen() ||
            Notice().Message() != to_hstring(cine::presetUnavailableHelp(*hardware, reason, true)))
            throw std::runtime_error("Rejecting an unavailable preset changed the selection or settings");
        Notice().IsOpen(false);
        PresetSearch().Text(to_hstring(hardware->name));
        OnPresetSearch(nullptr, nullptr);
        if (presetNodes.size() != 1 || unbox_value<hstring>(ToolTipService::GetToolTip(PresetSearch())) !=
            to_hstring("The only matching preset is unavailable. " + presetHelp))
            throw std::runtime_error("The search field did not show the unavailable preset's help");
        applySinglePresetSearchResult();
        if (!Notice().IsOpen() || settings.values() != original ||
            Notice().Message() != to_hstring(cine::presetUnavailableHelp(*hardware, reason, true)))
            throw std::runtime_error("An unavailable hardware search result did not show its recovery message");
        Notice().IsOpen(false);
        PresetSearch().Text(L"");
        refreshPresets();
    }
    const auto before = settings.values();
    PresetTree().RootNodes().GetAt(0).IsExpanded(false);
    PresetSearch().Text(L"  X265  ");
    OnPresetSearch(nullptr, nullptr);
    applySinglePresetSearchResult();
    const auto encoderMatches = std::count_if(cine::codecs().begin(), cine::codecs().end(),
        [](const auto &preset) { return preset.video.codec == "libx265"; });
    if (encoderMatches == 0 || presetNodes.size() != std::size_t(encoderMatches) ||
        PresetTree().RootNodes().Size() != 1 ||
        PresetTree().RootNodes().GetAt(0).Content().as<TextBlock>().Text() != L"System Presets" ||
        settings.values() != before)
        throw std::runtime_error("Searching by encoder did not find the expected preset variants");
    if (encoderMatches > 1 && Automation::AutomationProperties::GetHelpText(PresetSearch()) !=
        to_hstring(std::to_string(encoderMatches) + " presets match. Press Down to move to results. Esc clears the search."))
        throw std::runtime_error("Preset search did not announce its result count and navigation");
    PresetSearch().Text(L"10  X265 bit WEB");
    OnPresetSearch(nullptr, nullptr);
    const auto &codecs = cine::codecs();
    const auto expectedPreset = std::find_if(codecs.begin(), codecs.end(),
        [](const auto &preset) { return preset.name == "H.265/HEVC 4:2:0 10 bit"; });
    if (expectedPreset == codecs.end() || presetNodes.size() != 1 ||
        presetNodes.front().second != "codec:" + std::to_string(expectedPreset - codecs.begin()) ||
        settings.values() != before)
        throw std::runtime_error("Searching by category, encoder and bit depth did not find the expected preset");
    if (const auto reason = cine::codecUnavailableReason(int(expectedPreset - codecs.begin())); !reason.empty())
    {
        const auto previous = PresetTree().SelectedNode();
        applySinglePresetSearchResult();
        if (!Notice().IsOpen() || Notice().Message() != to_hstring(reason + ". Select a supported codec variant.") ||
            settings.values() != before || PresetTree().SelectedNode() != previous)
            throw std::runtime_error("An unavailable search result did not explain why it could not be applied");
        Notice().IsOpen(false);
    }
    PresetSearch().Text(L"no matching preset");
    OnPresetSearch(nullptr, nullptr);
    if (PresetEmpty().Visibility() != Visibility::Visible ||
        PresetTree().Visibility() != Visibility::Collapsed || !ClearPresetSearchButton().IsEnabled())
        throw std::runtime_error("A preset search with no results did not explain the empty state");
    OnAction(ClearPresetSearchButton(), nullptr);
    OnPresetSearch(nullptr, nullptr);
    if (!PresetSearch().Text().empty() || PresetEmpty().Visibility() != Visibility::Collapsed)
        throw std::runtime_error("The clear search action did not restore the preset browser");
    PresetSearch().Text(L"   ");
    OnPresetSearch(nullptr, nullptr);
    if (PresetEmpty().Visibility() != Visibility::Collapsed ||
        PresetTree().Visibility() != Visibility::Visible)
        throw std::runtime_error("Clearing the search did not restore the preset tree");
    if (PresetTree().RootNodes().GetAt(0).IsExpanded())
        throw std::runtime_error("Clearing the search expanded a previously collapsed preset group");
    verify();
    if (settings.values() != before)
        throw std::runtime_error("Restoring the preset highlight overwrote encoding settings");
    PresetSearch().Text(L"");
    const auto fixture = fs::temp_directory_path() /
        (L"cine-preset-search-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
            std::to_wstring(GetTickCount64()));
    const auto folder = fixture / L"presets";
    const auto preset = folder / L"Экспорт для монтажа.xml";
    fs::create_directories(folder);
    auto presetSettings = settings;
    presetSettings.outputDirectory = (fixture / L"missing-output").u8string();
    presetSettings.audio = "aac";
    presetSettings.audioBitrate = 6144;
    presetSettings.sampleRate = 384000;
    presetSettings.channels = 32;
    presetSettings.save(preset.u8string());
    const auto previousConfig = std::exchange(configDirectory, fixture);
    PresetSearch().Text(L"user presets ЭКСПОРТ");
    OnPresetSearch(nullptr, nullptr);
    const bool foundPreset = presetNodes.size() == 1 && presetNodes.front().second == preset.u8string();
    const bool unchangedBySearch = settings.values() == before;
    const auto searchHelp = Automation::AutomationProperties::GetHelpText(PresetSearch());
    if (foundPreset && std::wstring_view(searchHelp).find(L"Press Enter") == std::wstring_view::npos)
        throw std::runtime_error("A single matching preset did not explain its keyboard action");
    bool restoredDestination = false;
    bool restoredAudioControls = false;
    if (foundPreset)
    {
        applySinglePresetSearchResult();
        restoredDestination = settings.outputDirectory == presetSettings.outputDirectory &&
            OutputDirectory().Text() == to_hstring(presetSettings.outputDirectory) &&
            OutputFolderHint().Visibility() == Visibility::Visible &&
            std::wstring_view(OutputFolderHint().Text()).find(L"does not exist") != std::wstring_view::npos;
        const auto missingFolder = fs::u8path(presetSettings.outputDirectory);
        fs::create_directory(missingFolder);
        OnSettingsChanged(OutputDirectory(), nullptr);
        restoredDestination = restoredDestination && OutputFolderHint().Visibility() == Visibility::Collapsed;
        restoredAudioControls = settings.audioBitrate == presetSettings.audioBitrate &&
            settings.sampleRate == presetSettings.sampleRate && settings.channels == presetSettings.channels &&
            fields.at("audioBitrate").read() == "6144" && fields.at("sampleRate").read() == "384000" &&
            fields.at("channels").read() == "32";
        fs::remove(missingFolder);
        settings.assign(before);
        workspace.selectedPreset.clear();
        writeSettings();
    }
    const auto saved = folder / L"Visible after save.xml";
    PresetSearch().Text(L"unmatched text before saving");
    OnPresetSearch(nullptr, nullptr);
    saveUserPreset(saved);
    const auto savedNode = PresetTree().SelectedNode();
    const auto savedGroup = savedNode ? savedNode.Parent() : TreeViewNode{nullptr};
    auto savedSettings = cine::EncodingSettings{};
    savedSettings.load(saved.u8string());
    const bool revealedSaved = PresetSearch().Text().empty() && savedGroup && savedGroup.IsExpanded() &&
        workspace.selectedPreset == workspace.userPreset(saved) && savedSettings.values() == before &&
        settings.values() == before;
    savedGroup.IsExpanded(false);
    PresetSearch().Text(L"unmatched text before revealing");
    OnPresetSearch(nullptr, nullptr);
    if (!ShowAppliedPresetMenuItem().IsEnabled())
        throw std::runtime_error("The applied preset cannot be revealed while its row is filtered");
    OnAction(ShowAppliedPresetMenuItem(), nullptr);
    const auto revealed = PresetTree().SelectedNode();
    if (!PresetSearch().Text().empty() || !revealed || !revealed.Parent().IsExpanded() ||
        workspace.selectedPreset != workspace.userPreset(saved) || settings.values() != before)
        throw std::runtime_error("Showing the applied preset did not reveal its row and retain settings");
    deleteUserPreset(saved);
    const bool removedSaved = !fs::exists(saved) && workspace.selectedPreset.empty() &&
        settings.values() == before && !DeletePresetButton().IsEnabled();
    configDirectory = previousConfig;
    PresetSearch().Text(L"");
    OnPresetSearch(nullptr, nullptr);
    fs::remove(preset);
    fs::remove(folder);
    fs::remove(fixture);
    if (!foundPreset || !unchangedBySearch)
        throw std::runtime_error("Unicode preset search did not match the name case-insensitively");
    if (!restoredDestination)
        throw std::runtime_error("Loading a user preset did not restore and validate its output folder");
    if (!restoredAudioControls)
        throw std::runtime_error("Loading a user preset changed its audio bitrate, sample rate or channel count");
    if (!revealedSaved)
        throw std::runtime_error("Saving a preset did not reveal its row or preserve encoding settings");
    if (!removedSaved)
        throw std::runtime_error("Deleting a preset did not preserve settings or clear the active preset");
    apply(cine::EncodingSettings{}.codec);
    auto choose = [&](const char *key, const char *value)
    {
        fields.at(key).write(value);
        if (fields.at(key).read() != value)
            throw std::runtime_error(std::string("Encoding choice did not retain its value: ") + key);
    };
    auto hasChoice = [&](const char *key, const char *value)
    {
        for (auto object : settingControls.at(key).as<ComboBox>().Items())
            if (to_string(unbox_value<hstring>(object.as<ComboBoxItem>().Tag())) == value)
                return true;
        return false;
    };
    for (const auto *key : {"profile", "level", "pixelFormat", "speed", "rateMode",
             "quality", "bitrate", "minRate", "maxRate", "bufferSize"})
        if (settingControls.at(key).as<ComboBox>().IsEditable())
            throw std::runtime_error("Encoding choice allows arbitrary text");
    choose("speed", "medium");
    choose("profile", "high");
    choose("level", "4.1");
    choose("rateMode", "bitrate");
    choose("twoPass", "1");
    choose("codec", "16"); // ProRes Proxy
    if (!settings.profile.empty() || !settings.speed.empty() || !settings.level.empty() ||
        settings.twoPass || hasChoice("rateMode", "crf") || settingControls.at("level").IsEnabled())
        throw std::runtime_error("Changing codec retained incompatible encoding choices");
    if (hasChoice("pixelFormat", "yuv444p10le"))
    {
        choose("pixelFormat", "yuv444p10le");
        if (settings.profile != "4" || hasChoice("profile", "0"))
            throw std::runtime_error("ProRes chroma change retained a 4:2:2 profile");
    }
    choose("codec", "5"); // VP9 8-bit, supported even by an 8-bit-only libvpx build
    if (hasChoice("rateMode", "qp") || settingControls.at("level").IsEnabled())
        throw std::runtime_error("VP9 offers unsupported QP or level controls");
    choose("codec", "29"); // Source / stream copy
    if (VideoCopyHint().Visibility() != Visibility::Visible)
        throw std::runtime_error("Stream copy did not explain the disabled video controls");
    if (settingControls.at("width").IsEnabled() || settingControls.at("profile").IsEnabled())
        throw std::runtime_error("Stream copy offers video encoding controls");
    apply(cine::EncodingSettings{}.codec);
    for (auto object : settingControls.at("codec").as<ComboBox>().Items())
    {
        auto item = object.as<ComboBoxItem>();
        const int index = std::stoi(to_string(unbox_value<hstring>(item.Tag())));
        if (item.IsEnabled() != cine::codecUnavailableReason(index).empty())
            throw std::runtime_error("Unavailable encoder or bit-depth variant is selectable");
    }
    if (!cine::codecUnavailableReason(4).empty())
    {
        const auto beforeUnavailable = settings.values();
        fields.at("codec").write("4");
        if (settings.values() != beforeUnavailable || fields.at("codec").read() != std::to_string(settings.codec))
            throw std::runtime_error("Selecting an unsupported VP9 variant changed settings");
        auto unavailable = settings;
        unavailable.codec = 4;
        settings = unavailable;
        writeSettings();
        if (fields.at("codec").read() != "4" || !Notice().IsOpen())
            throw std::runtime_error("Unavailable saved VP9 settings were silently changed");
        choose("codec", "5");
        if (settings.codec != 5 || !settings.pixelFormat.empty() || !settings.profile.empty())
            throw std::runtime_error("Selecting supported VP9 did not clear stale 10-bit overrides");
        apply(cine::EncodingSettings{}.codec);
        Notice().IsOpen(false);
    }
    auto speed = settingControls.at("speed").as<ComboBox>();
    speed.Focus(FocusState::Programmatic);
    speed.IsDropDownOpen(true);
    const auto firstSpeed = speed.Items().GetAt(0);
    const auto selectedSpeed = speed.SelectedItem();
    // Popup focus changes and timer ticks must not replace or close its items.
    OnSettingsChanged(nullptr, nullptr);
    setBusy();
    if (!speed.IsDropDownOpen() || speed.Items().GetAt(0) != firstSpeed ||
        speed.SelectedItem() != selectedSpeed)
        throw std::runtime_error("Reading settings rebuilt or closed an unchanged ComboBox popup");
    choose("speed", "slow");
    if (settings.speed != "slow" || speed.Items().GetAt(0) != firstSpeed)
        throw std::runtime_error("Selecting a speed rebuilt the popup or lost the selected value");
    speed.IsDropDownOpen(false);
    apply(cine::EncodingSettings{}.codec);
    SettingCategory().SelectedIndex(1);
    choose("quality", "23.5");
    choose("rateMode", "qp");
    if (settings.quality != 24 || hasChoice("quality", "23.5") ||
        settingControls.at("bitrate").IsEnabled() || settingControls.at("bufferSize").IsEnabled())
        throw std::runtime_error("Constant QP offers fractional quality or bitrate controls");
    choose("rateMode", "cbr");
    choose("bitrate", "20");
    choose("bufferSize", "40");
    if (settings.bitrate != 20 || settings.bufferSize != 40 || settingControls.at("quality").IsEnabled() ||
        settingControls.at("minRate").IsEnabled() || settingControls.at("maxRate").IsEnabled() ||
        settingControls.at("twoPass").IsEnabled())
        throw std::runtime_error("CBR offers incompatible numeric fields or loses its selected bitrate");
    for (const auto *key : {"rateMode", "bitrate", "bufferSize"})
    {
        auto input = settingControls.at(key).as<ComboBox>();
        input.Focus(FocusState::Programmatic);
        input.IsDropDownOpen(true);
        const auto first = input.Items().GetAt(0);
        const auto selected = input.SelectedItem();
        OnSettingsChanged(nullptr, nullptr);
        setBusy();
        if (!input.IsDropDownOpen() || input.Items().GetAt(0) != first || input.SelectedItem() != selected)
            throw std::runtime_error(std::string("Rate control popup was rebuilt on focus change: ") + key);
        input.IsDropDownOpen(false);
    }
    choose("codec", "16");
    for (const auto *key : {"rateMode", "quality", "bitrate", "minRate", "maxRate", "bufferSize"})
        if (settingControls.at(key).IsEnabled())
            throw std::runtime_error("ProRes exposes unsupported rate control fields");
    apply(cine::EncodingSettings{}.codec);
    SettingCategory().SelectedIndex(0);
    rememberWindowGeometry();
    const auto normal = workspace.geometry;
    ShowWindow(hwnd, SW_MAXIMIZE);
    rememberWindowGeometry();
    auto maximized = normal;
    maximized.maximized = true;
    if (workspace.geometry.values() != maximized.values())
        throw std::runtime_error("Maximizing overwrote normal window bounds");
    workspace.geometry = normal;
    restoreWindowGeometry();
    rememberWindowGeometry();
    if (workspace.geometry.values() != normal.values())
        throw std::runtime_error("Normal window bounds did not restore");
}

fire_and_forget MainWindow::captureWorkspace()
{
    auto lifetime = get_strong();
    fs::path screenshot;
    try
    {
        wchar_t capture[32768];
        const auto length =
            GetEnvironmentVariableW(L"CINE_WINUI_SCREENSHOT", capture, DWORD(std::size(capture)));
        if (length && length < std::size(capture))
            screenshot = fs::absolute(fs::path(capture));

        const auto root = Content().as<Grid>();
        const auto exportState = ExportSettingsState();
        const auto exportHeader = exportState.Parent().as<Grid>();
        const auto exportTitle = exportHeader.Children().GetAt(0).as<TextBlock>();
        const auto originalTitleFont = exportTitle.FontSize();
        const auto originalStateFont = exportState.FontSize();
        const auto originalState = exportState.Text();
        exportTitle.FontSize(24);
        exportState.FontSize(24);
        exportState.Text(L"Locked while encoding");
        root.UpdateLayout();
        const auto titleEnd = exportTitle.TransformToVisual(exportHeader).TransformPoint(
            {float(exportTitle.ActualWidth()), 0}).X;
        const auto stateStart = exportState.TransformToVisual(exportHeader).TransformPoint({0, 0}).X;
        if (titleEnd > stateStart || exportTitle.ActualWidth() <= 0 || exportState.ActualWidth() <= 0 ||
            unbox_value<hstring>(ToolTipService::GetToolTip(exportState)) != exportState.Text())
            throw std::runtime_error("The export heading and status overlap or lost the full tooltip");
        if (!screenshot.empty())
        {
            Media::Imaging::RenderTargetBitmap heading;
            co_await heading.RenderAsync(exportHeader.Parent().as<Border>());
            co_await saveWorkspaceImage(heading, screenshot.parent_path() /
                (screenshot.stem().wstring() + L"-heading" + screenshot.extension().wstring()));
        }
        exportTitle.FontSize(originalTitleFont);
        exportState.FontSize(originalStateFont);
        exportState.Text(originalState);
        root.UpdateLayout();

        const auto statusTooltip = ToolTipService::GetToolTip(StatusLabel()).as<TextBlock>();
        if (statusTooltip.Text() != StatusLabel().Text() || statusTooltip.TextWrapping() != TextWrapping::Wrap)
            throw std::runtime_error("The workspace status tooltip lost its live text or wrapping");

        const auto originalPresetQuery = PresetSearch().Text();
        const apartment_context presetLayoutUi;
        const auto checkFirstPresetRow = [&](const wchar_t *query, std::wstring_view expected)
            -> Windows::Foundation::IAsyncAction
        {
            PresetSearch().Text(query);
            co_await resume_after(std::chrono::milliseconds(100));
            co_await presetLayoutUi;
            const auto tree = PresetTree();
            if (tree.RootNodes().Size() != 1 || tree.RootNodes().GetAt(0).Children().Size() != 1)
                throw std::runtime_error("Preset search did not isolate the expected group");
            const auto group = tree.RootNodes().GetAt(0).Children().GetAt(0);
            if (group.Children().Size() == 0)
                throw std::runtime_error("The matching preset group was empty");
            for (int attempt = 0; attempt < 3; ++attempt)
            {
                for (const auto &child : group.Children())
                {
                    const auto row = tree.ContainerFromNode(child);
                    if (!row && child != group.Children().GetAt(0))
                        continue;
                    const auto label = row ? presetSurface(row, L"PresetRowLabel").try_as<TextBlock>() : nullptr;
                    const auto title = child.Content().as<TextBlock>().Text();
                    if (!label || label.ActualHeight() <= 0 || label.Text() != title ||
                        (child == group.Children().GetAt(0) &&
                            std::wstring_view(title).substr(0, expected.size()) != expected))
                        throw std::runtime_error("A reopened preset group displayed a missing or incorrect row");
                }
                if (attempt == 2)
                    break;
                group.IsExpanded(false);
                root.UpdateLayout();
                co_await resume_after(std::chrono::milliseconds(100));
                co_await presetLayoutUi;
                group.IsExpanded(true);
                root.UpdateLayout();
                co_await resume_after(std::chrono::milliseconds(100));
                co_await presetLayoutUi;
            }
        };
        co_await checkFirstPresetRow(L"Stream Copy", L"Source");
        co_await checkFirstPresetRow(L"Hardware Encoding", L"Intel QSV H.265/HEVC 4:2:0 10 bit");
        PresetSearch().Text(originalPresetQuery);
        co_await resume_after(std::chrono::milliseconds(100));
        co_await presetLayoutUi;

        const auto checkPresetSurfaces = [&](const char *layout)
        {
            const auto row = PresetSearch().Parent().as<FrameworkElement>();
            const auto bounds = [&](Control const &control, std::wstring_view name)
            {
                control.ApplyTemplate();
                const auto surface = presetSurface(control, name);
                if (!surface)
                    throw std::runtime_error("Preset toolbar surface is missing");
                return surface.TransformToVisual(row).TransformBounds(
                    {0, 0, float(surface.ActualWidth()), float(surface.ActualHeight())});
            };
            const auto field = bounds(PresetSearch(), L"BorderElement");
            const auto icon = PresetSearchIcon();
            const auto glyph = icon.TransformToVisual(row).TransformBounds(
                {0, 0, float(icon.ActualWidth()), float(icon.ActualHeight())});
            if (glyph.Width <= 0 || glyph.Height <= 0 || glyph.X < field.X ||
                glyph.X + glyph.Width > field.X + PresetSearch().Padding().Left ||
                glyph.Y < field.Y || glyph.Y + glyph.Height > field.Y + field.Height)
                throw std::runtime_error("The search icon does not fit inside the preset search field");
            const auto save = bounds(SavePresetButton(), L"ContentPresenter");
            const auto remove = bounds(DeletePresetButton(), L"ContentPresenter");
            if (field.Height < 28 || field.Width <= 0 || save.Width <= 0 || remove.Width <= 0 ||
                std::abs(field.Y - save.Y) > 0.1 || std::abs(field.Y - remove.Y) > 0.1 ||
                std::abs(field.Height - save.Height) > 0.1 || std::abs(field.Height - remove.Height) > 0.1)
                throw std::runtime_error("Preset search, Save and Delete surfaces do not line up");
            if (field.X < -0.5 || field.Width < PresetSearch().Padding().Left + PresetSearch().Padding().Right ||
                field.X + field.Width > save.X + 0.5 || save.X + save.Width > remove.X + 0.5 ||
                remove.X + remove.Width > row.ActualWidth() + 0.5)
                throw std::runtime_error("Preset search, Save or Delete is clipped or overlaps another control");
            if (!screenshot.empty())
            {
                std::fprintf(stderr, "Preset toolbar %s: scale %.3f; search y/h %.2f/%.2f; "
                    "Save %.2f/%.2f; Delete %.2f/%.2f (enabled=%d)\n",
                    layout, root.XamlRoot().RasterizationScale(), field.Y, field.Height,
                    save.Y, save.Height, remove.Y, remove.Height, int(DeletePresetButton().IsEnabled()));
            }
        };
        checkPresetSurfaces("initial");
        const auto sections = SettingCategory();
        const auto scroll = SettingsScroll();
        const auto previousSection = sections.SelectedIndex();
        const auto previousHeight = scroll.Height();
        const apartment_context settingsUi;
        auto settleScroll = [&]() -> Windows::Foundation::IAsyncAction
        {
            co_await resume_after(std::chrono::milliseconds(80));
            co_await settingsUi;
        };
        const auto previousWidth = sections.Width();
        const double textScale = std::max(1.0, Windows::UI::ViewManagement::UISettings().TextScaleFactor());
        const int twoColumns = int(std::ceil(220 * textScale));
        const int threeColumns = int(std::ceil(330 * textScale));
        struct TabLayout
        {
            int width;
            int columns;
        };
        const int oneColumn = int(std::ceil(110 * textScale));
        for (const auto [width, columns] : {TabLayout{oneColumn, 1}, TabLayout{twoColumns - 1, 1},
                 TabLayout{twoColumns, 2}, TabLayout{threeColumns - 1, 2},
                 TabLayout{threeColumns, 3}, TabLayout{threeColumns + 120, 3}})
        {
            sections.Width(width);
            root.UpdateLayout();
            co_await settleScroll();
            const auto first = sections.ContainerFromIndex(0).as<ListViewItem>();
            const auto nextRow = sections.ContainerFromIndex(columns).as<ListViewItem>();
            const auto lastInRow = sections.ContainerFromIndex(columns - 1).as<ListViewItem>();
            const auto firstOrigin = first.TransformToVisual(sections).TransformPoint({0, 0});
            const auto nextOrigin = nextRow.TransformToVisual(sections).TransformPoint({0, 0});
            const auto lastOrigin = lastInRow.TransformToVisual(sections).TransformPoint({0, 0});
            const double rightGap = sections.ActualWidth() - lastOrigin.X - lastInRow.ActualWidth();
            if (std::abs(firstOrigin.Y - lastOrigin.Y) > 1 || nextOrigin.Y <= firstOrigin.Y ||
                std::abs(firstOrigin.X - nextOrigin.X) > 1 || rightGap < -1 || rightGap > 8)
                throw std::runtime_error("Export settings tabs did not fit the expected column layout");
            for (uint32_t index = 0; index < sections.Items().Size(); ++index)
            {
                const auto item = sections.ContainerFromIndex(index).try_as<ListViewItem>();
                const auto caption = item ? presetSurface(item, L"SettingsSectionCaption").try_as<TextBlock>() : nullptr;
                if (!caption || caption.IsTextTrimmed() || caption.ActualHeight() > item.ActualHeight() + 1 ||
                    caption.Text() != unbox_value<hstring>(sections.Items().GetAt(index)))
                    throw std::runtime_error("An export settings section title was clipped or displayed incorrectly");
            }
            if (!screenshot.empty() && width == int(std::ceil(110 * columns * textScale)))
            {
                const auto originalBackground = sections.Background();
                sections.Background(root.Background());
                Media::Imaging::RenderTargetBitmap tabs;
                co_await tabs.RenderAsync(sections);
                sections.Background(originalBackground);
                co_await saveWorkspaceImage(tabs, screenshot.parent_path() /
                    (screenshot.stem().wstring() + L"-tabs-" + std::to_wstring(columns) +
                        screenshot.extension().wstring()));
            }
        }
        sections.Width(previousWidth);
        root.UpdateLayout();
        for (const auto &section : sections.Items())
            if (unbox_value<hstring>(section) == L"Metadata")
                sections.SelectedItem(section);
        root.UpdateLayout();
        co_await settleScroll();
        const auto checkCheckBox = [&](CheckBox const &checkBox)
        {
            const auto indicator = presetSurface(checkBox, L"NormalRectangle");
            const auto caption = presetSurface(checkBox, L"ContentPresenter");
            if (!indicator || !caption)
                throw std::runtime_error("The workspace checkbox template is missing its indicator or caption");
            const auto boundsInCheckBox = [&](FrameworkElement const &element)
            {
                return element.TransformToVisual(checkBox).TransformBounds(
                    {0, 0, float(element.ActualWidth()), float(element.ActualHeight())});
            };
            const auto indicatorBounds = boundsInCheckBox(indicator);
            const auto captionBounds = boundsInCheckBox(caption);
            const auto indicatorCenter = indicatorBounds.Y + indicatorBounds.Height / 2;
            const auto expectedCenter = checkBox.Content() ? captionBounds.Y + captionBounds.Height / 2
                                                           : float(checkBox.ActualHeight() / 2);
            if (std::abs(indicatorBounds.Width - 14) > 0.5 || std::abs(indicatorBounds.Height - 14) > 0.5 ||
                std::abs(indicatorCenter - expectedCenter) > 1 || checkBox.ActualHeight() < 28)
                throw std::runtime_error("Workspace checkbox indicator " + std::to_string(indicatorBounds.Width) +
                    " × " + std::to_string(indicatorBounds.Height) + ", center " + std::to_string(indicatorCenter) +
                    ", expected center " + std::to_string(expectedCenter) + ", height " +
                    std::to_string(checkBox.ActualHeight()));
            if (!checkBox.Content() && (checkBox.ActualWidth() < 28 ||
                std::abs(indicatorBounds.X + indicatorBounds.Width / 2 - checkBox.ActualWidth() / 2) > 1))
                throw std::runtime_error("The unlabeled track checkbox is not centered in its click target, width " +
                    std::to_string(checkBox.ActualWidth()) + ", indicator center " +
                    std::to_string(indicatorBounds.X + indicatorBounds.Width / 2));
        };
        checkCheckBox(settingControls.at("copyMetadata").as<CheckBox>());

        const auto referenceEditor = presetSurface(settingControls.at("title"), L"BorderElement");
        if (!referenceEditor || referenceEditor.ActualHeight() <= 0)
            throw std::runtime_error("The Export Settings reference field is not visible");
        const auto fieldHeight = referenceEditor.ActualHeight();
        const auto checkEditorHeight = [fieldHeight](TextBox const &field)
        {
            const auto border = presetSurface(field, L"BorderElement");
            if (!border || std::abs(border.ActualHeight() - fieldHeight) > 1)
                throw std::runtime_error("A source editor does not match the Export Settings field height");
        };
        const auto captureSourcePanel = [&](Panel panel, std::wstring suffix)
            -> Windows::Foundation::IAsyncAction
        {
            if (screenshot.empty())
                co_return;
            const auto background = panel.Background();
            panel.Background(root.Background());
            Media::Imaging::RenderTargetBitmap bitmap;
            co_await bitmap.RenderAsync(panel);
            panel.Background(background);
            co_await saveWorkspaceImage(bitmap, screenshot.parent_path() /
                (screenshot.stem().wstring() + suffix + screenshot.extension().wstring()));
        };
        if (BrowserPanel().Visibility() == Visibility::Visible)
        {
            const auto allFiles = BrowserAllFilesButton();
            const auto browserLayout = allFiles.Parent().as<Grid>();
            const auto savedWidth = browserLayout.Width();
            const auto savedVisibility = allFiles.Visibility();
            browserLayout.Width(BrowserPanel().MinWidth());
            allFiles.Visibility(Visibility::Visible);
            root.UpdateLayout();
            co_await settleScroll();
            const auto buttonRight = allFiles.TransformToVisual(browserLayout).TransformPoint(
                {float(allFiles.ActualWidth()), 0}).X;
            if (BrowserPath().ActualWidth() < 64 || allFiles.ActualWidth() <= 0 ||
                buttonRight > browserLayout.ActualWidth() + 1)
                throw std::runtime_error("The narrow media browser did not fit the path and All files controls");
            co_await captureSourcePanel(browserLayout, L"-narrow-media-browser");
            allFiles.Visibility(savedVisibility);
            browserLayout.Width(savedWidth);
            root.UpdateLayout();
        }
        const auto previousEditorTab = EditorTabs().SelectedIndex();
        const auto &sources = queue.entries();
        const auto rangeSource = std::find_if(sources.begin(), sources.end(), [](const auto &entry)
        {
            return entry->ready && entry->info.duration > 0;
        });
        if (rangeSource != sources.end())
        {
            QueueList().SelectedIndex(int(std::distance(sources.begin(), rangeSource)));
            OnSelectionChanged(nullptr, nullptr);
        }
        EditorTabs().SelectedItem(SourceRangeTab());
        root.UpdateLayout();
        co_await settleScroll();
        checkCheckBox(UseRange());
        const auto rangeToggle = UseRange();
        const auto rangeCaption = rangeToggle.Content().as<TextBlock>();
        const auto rangeWidth = rangeToggle.Width();
        const auto rangeFont = rangeCaption.FontSize();
        rangeToggle.Width(180);
        rangeCaption.FontSize(24);
        root.UpdateLayout();
        co_await settleScroll();
        checkCheckBox(rangeToggle);
        if (rangeCaption.IsTextTrimmed() || rangeCaption.ActualHeight() <= 32)
            throw std::runtime_error("The Source Range checkbox caption did not wrap with large text");
        co_await captureSourcePanel(TrimPanel(), L"-range-wrapped-checkbox");
        rangeToggle.Width(rangeWidth);
        rangeCaption.FontSize(rangeFont);
        root.UpdateLayout();
        if (rangeSource != sources.end() &&
            (!UseRange().IsEnabled() || !StartInput().IsEnabled() || !EndInput().IsEnabled()))
            throw std::runtime_error("The selected video did not enable Source Range controls");
        for (const auto &field : {PositionInput(), StartInput(), EndInput()})
            checkEditorHeight(field);
        if (std::abs(ResetRangeButton().ActualHeight() - fieldHeight) > 1)
            throw std::runtime_error("The Source Range action does not match the Export Settings field height");
        co_await captureSourcePanel(TrimPanel(), L"-range-controls");
        if (TracksPanel().Children().Size())
        {
            EditorTabs().SelectedItem(SourceTracksTab());
            root.UpdateLayout();
            co_await settleScroll();
            const auto copyButton = CopySourcePathButton();
            if (!copyButton.IsEnabled() ||
                Automation::AutomationProperties::GetName(copyButton) != L"Copy source path" ||
                std::abs(copyButton.ActualHeight() - fieldHeight) > 1 ||
                std::abs(copyButton.ActualHeight() - AddTracksButton().ActualHeight()) > 1)
                throw std::runtime_error("Source copy button is unavailable, unlabeled or inconsistent in height");
            for (const auto &track : TracksPanel().Children())
                for (const auto &field : track.as<Grid>().Children())
                    if (const auto checkBox = field.try_as<CheckBox>())
                        checkCheckBox(checkBox);
                    else if (const auto editor = field.try_as<TextBox>())
                        checkEditorHeight(editor);
            co_await captureSourcePanel(TracksPage(), L"-track-controls");
            const auto firstRow = TracksPanel().Children().GetAt(0).as<Grid>();
            const auto trackToggle = firstRow.Children().GetAt(0).as<CheckBox>();
            const auto originalCaption = trackToggle.Content();
            StackPanel externalCaption;
            for (const auto line : {L"Audio · Stereo", L"External: commentary.wav", L"Off in export"})
            {
                TextBlock text;
                text.Style(Application::Current().Resources().Lookup(box_value(L"ColumnTitle")).as<Style>());
                text.Text(line);
                externalCaption.Children().Append(text);
            }
            trackToggle.Content(externalCaption);
            root.UpdateLayout();
            co_await settleScroll();
            checkCheckBox(trackToggle);
            co_await captureSourcePanel(TracksPage(), L"-multiline-track-controls");
            trackToggle.Content(originalCaption);
            root.UpdateLayout();
            const auto actions = copyButton.Parent().as<Grid>();
            const auto addCaption = AddTracksButton().Content().as<TextBlock>();
            const auto folderCaption = SourceFolderButton().Content().as<TextBlock>();
            const auto addFont = addCaption.FontSize(), folderFont = folderCaption.FontSize();
            addCaption.FontSize(24);
            folderCaption.FontSize(24);
            root.UpdateLayout();
            const auto copyRight = copyButton.TransformToVisual(actions).TransformPoint(
                {float(copyButton.ActualWidth()), 0}).X;
            if (addCaption.IsTextTrimmed() || folderCaption.IsTextTrimmed() ||
                copyRight > actions.ActualWidth() + 1 || AddTracksButton().ActualHeight() <= fieldHeight)
                throw std::runtime_error("Large text clipped the Source toolbar actions");
            co_await captureSourcePanel(actions, L"-large-track-actions");
            addCaption.FontSize(addFont);
            folderCaption.FontSize(folderFont);
            root.UpdateLayout();
        }
        EditorTabs().SelectedIndex(previousEditorTab);
        int hdrIndex = -1;
        for (uint32_t index = 0; index < sections.Items().Size(); ++index)
            if (unbox_value<hstring>(sections.Items().GetAt(index)) == L"HDR mastering")
                hdrIndex = int(index);
        if (hdrIndex < 0)
            throw std::runtime_error("HDR mastering is missing from the export settings");
        scroll.Height(160);
        sections.SelectedIndex(0);
        root.UpdateLayout();
        scroll.ChangeView(nullptr, 48.0, nullptr, true);
        co_await settleScroll();
        const auto videoOffset = scroll.VerticalOffset();
        sections.SelectedIndex(hdrIndex);
        co_await settleScroll();
        if (videoOffset < 1 || scroll.VerticalOffset() > 0.5)
            throw std::runtime_error("A newly opened export section did not start at the top");
        scroll.ChangeView(nullptr, 24.0, nullptr, true);
        co_await settleScroll();
        const auto hdrOffset = scroll.VerticalOffset();
        sections.SelectedIndex(0);
        co_await settleScroll();
        if (hdrOffset < 1 || std::abs(scroll.VerticalOffset() - videoOffset) > 0.5)
            throw std::runtime_error("Returning to Video did not restore its scroll position");
        sections.SelectedIndex(hdrIndex);
        co_await settleScroll();
        if (std::abs(scroll.VerticalOffset() - hdrOffset) > 0.5)
            throw std::runtime_error("Returning to HDR mastering did not restore its scroll position");
        scroll.ChangeView(nullptr, 0.0, nullptr, true);
        co_await settleScroll();
        sections.SelectedIndex(0);
        scroll.ChangeView(nullptr, 0.0, nullptr, true);
        co_await settleScroll();
        sections.SelectedIndex(previousSection);
        scroll.Height(previousHeight);
        root.UpdateLayout();
        OnAction(FocusExportSettingsMenuItem(), nullptr);
        const auto selectedTab = sections.ContainerFromIndex(sections.SelectedIndex());
        if (!selectedTab || Input::FocusManager::GetFocusedElement(root.XamlRoot()) != selectedTab)
            throw std::runtime_error("Focusing export settings did not focus the selected tab");
        const auto &entries = queue.entries();
        const auto folderLabels = cine::queueSourceFolders(entries);
        for (const auto &entry : entries)
        {
            const auto filename = fs::u8path(entry->path).filename().u8string();
            const auto folder = folderLabels.find(entry->id);
            const auto expected = filename + (folder == folderLabels.end() ? "" : ", " + folder->second);
            if (Automation::AutomationProperties::GetName(queueRows.at(entry->id).item) != to_hstring(expected))
                throw std::runtime_error("Queue row accessibility did not identify its source");
        }
        if (entries.size() > 1 && std::all_of(entries.begin(), entries.end(), [](const auto &entry)
            { return entry->ready && !entry->complete && entry->output.empty(); }))
        {
            const auto previousFolder = OutputDirectory().Text();
            const auto selection = QueueList().SelectedItem();
            std::vector<std::pair<ListViewItem, hstring>> originalRows;
            for (const auto &entry : entries)
            {
                const auto item = queueRows.at(entry->id).item;
                originalRows.emplace_back(item, ToolTipService::GetToolTip(item).as<TextBlock>().Text());
            }
            const auto destinationFolder = fs::temp_directory_path();
            OutputDirectory().Text(to_hstring(destinationFolder.u8string()));
            OnSettingsChanged(OutputDirectory(), nullptr);
            bool updated = QueueList().SelectedItem() == selection;
            for (std::size_t index = 0; index < entries.size(); ++index)
            {
                const auto &entry = entries[index];
                const auto &row = queueRows.at(entry->id);
                const auto destination = destinationFolder / fs::u8path(
                    fs::u8path(entry->path).stem().u8string() + "_encoded." + settings.container);
                updated = updated && row.item == originalRows[index].first &&
                    ToolTipService::GetToolTip(row.item).as<TextBlock>().Text() ==
                        to_hstring(entry->path + "\nPlanned output: " + destination.u8string());
            }
            OutputDirectory().Text(previousFolder);
            OnSettingsChanged(OutputDirectory(), nullptr);
            for (const auto &[item, tooltip] : originalRows)
                updated = updated && ToolTipService::GetToolTip(item).as<TextBlock>().Text() == tooltip;
            if (!updated || QueueList().SelectedItem() != selection)
                throw std::runtime_error("Changing the output folder did not preserve queue rows and update their paths");
        }
        const auto unreadable = std::find_if(entries.begin(), entries.end(),
            [](const auto &entry) { return !entry->loading && !entry->ready; });
        const bool inspectedWithFailure = unreadable != entries.end();
        if (ClearQueueMenuItem().IsEnabled() == entries.empty())
            throw std::runtime_error("Clear queue availability does not match the queue");
        if ((entries.empty() || inspectedWithFailure) &&
            (StartButton().IsEnabled() || StartMenuItem().IsEnabled()))
            throw std::runtime_error("Start queue is enabled when the queue cannot run");
        if (inspectedWithFailure &&
            QueueStartHint().Text() != to_hstring("Remove unreadable sources to start the queue. · " +
                fs::u8path((*unreadable)->path).filename().u8string()))
            throw std::runtime_error("Queue does not explain how to recover from an unreadable source");

        if (root.RequestedTheme() != ElementTheme::Default)
            throw std::runtime_error("Workspace does not follow the system theme");
        const auto originalTheme = root.RequestedTheme();
        const bool highContrast =
            Windows::UI::ViewManagement::AccessibilitySettings().HighContrast();
        const std::array<ElementTheme, 3> themes{
            ElementTheme::Light, ElementTheme::Dark, ElementTheme::Light};
        std::array<int, 3> backgrounds{}, foregrounds{};
        const auto browser = MediaBrowserList();
        const auto previousBrowserHeight = browser.Height();
        const auto previousBrowserFolder = workspace.mediaDirectory;
        const auto iconFixture = fs::temp_directory_path() /
            (L"cine-browser-icons-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                std::to_wstring(GetTickCount64()));
        if (!screenshot.empty())
        {
            fs::create_directories(iconFixture / L"Clips");
            for (const auto *name : {L"Interview.mp4", L"Narration.wav", L"Notes.txt"})
                std::ofstream{iconFixture / name};
            refreshMediaBrowser(iconFixture);
            browser.Height(136);
            root.UpdateLayout();
            co_await settleScroll();
            if (browser.Items().Size() != 4)
                throw std::runtime_error("The media browser icon fixture did not load");
            const auto emptyFolder = iconFixture / L"Clips";
            browser.SelectedItems().Clear();
            if (!browser.Focus(FocusState::Keyboard))
                throw std::runtime_error("Could not focus the media browser before refreshing it");
            reloadMediaBrowser(true);
            const auto folderRow = browser.Items().GetAt(0).as<ListViewItem>();
            if (browser.SelectedItems().Size() != 0 ||
                Input::FocusManager::GetFocusedElement(root.XamlRoot()) != folderRow)
                throw std::runtime_error("Refreshing the media list did not leave focus on its first unselected row");
            activateBrowserSelection();
            if (fs::u8path(workspace.mediaDirectory) != emptyFolder)
                throw std::runtime_error("The focused folder did not open without a selection");
            const auto disappearingFile = emptyFolder / L"Temporary.mp4";
            std::ofstream{disappearingFile};
            refreshMediaBrowser(emptyFolder);
            root.UpdateLayout();
            co_await settleScroll();
            const auto row = browser.Items().GetAt(0).as<ListViewItem>();
            if (!row.Focus(FocusState::Keyboard))
                throw std::runtime_error("Could not focus the temporary browser row");
            fs::remove(disappearingFile);
            reloadMediaBrowser(true);
            if (browser.Items().Size() != 0 ||
                Input::FocusManager::GetFocusedElement(root.XamlRoot()) != BrowserPath())
                throw std::runtime_error("Refreshing an empty media folder did not focus its path field");
            refreshMediaBrowser(iconFixture);
            root.UpdateLayout();
            co_await settleScroll();
            const auto selectedFile = browser.Items().GetAt(1).as<ListViewItem>();
            const auto otherSelectedFile = browser.Items().GetAt(2).as<ListViewItem>();
            const auto otherFile = browser.Items().GetAt(3).as<ListViewItem>();
            browser.SelectedItems().Append(selectedFile);
            browser.SelectedItems().Append(otherSelectedFile);
            const auto checkMediaMenu = [&](ListViewItem const &file, const wchar_t *expected)
            {
                const auto menu = file.ContextFlyout().as<MenuFlyout>();
                menu.ShowAt(file);
                const auto command = menu.Items().GetAt(0).as<MenuFlyoutItem>();
                const bool correct = command.IsEnabled() && command.Text() == expected &&
                    browser.SelectedItems().Size() == 2 && selectedFile.IsSelected() && otherSelectedFile.IsSelected();
                menu.Hide();
                if (!correct)
                    throw std::runtime_error("The media context menu did not reflect the selection without changing it");
            };
            checkMediaMenu(selectedFile, L"Add 2 files");
            checkMediaMenu(otherFile, L"Add to Queue");
            browser.SelectedItems().Clear();
        }
        auto brightness = [](Windows::UI::Color color)
        {
            return int(color.R) + int(color.G) + int(color.B);
        };
        for (std::size_t n = 0; n < themes.size(); ++n)
        {
            root.RequestedTheme(themes[n]);
            root.UpdateLayout();
            Media::Imaging::RenderTargetBitmap bitmap;
            co_await bitmap.RenderAsync(root);
            if (root.ActualTheme() != themes[n])
                throw std::runtime_error("Workspace theme did not update without restarting");
            backgrounds[n] = brightness(root.Background().as<Media::SolidColorBrush>().Color());
            foregrounds[n] =
                brightness(StatusLabel().Foreground().as<Media::SolidColorBrush>().Color());
            if (!screenshot.empty() && n < 2)
            {
                auto path = screenshot.parent_path() /
                            (screenshot.stem().wstring() + (n == 0 ? L"-light" : L"-dark") +
                                screenshot.extension().wstring());
                co_await saveWorkspaceImage(bitmap, path);

                const auto originalBackground = sections.Background();
                sections.Background(root.Background());
                Media::Imaging::RenderTargetBitmap tabs;
                co_await tabs.RenderAsync(sections);
                sections.Background(originalBackground);
                const auto tabsPath = screenshot.parent_path() /
                    (screenshot.stem().wstring() + (n == 0 ? L"-tabs-light" : L"-tabs-dark") +
                        screenshot.extension().wstring());
                co_await saveWorkspaceImage(tabs, tabsPath);

                const auto browserBackground = browser.Background();
                browser.Background(root.Background());
                Media::Imaging::RenderTargetBitmap browserIcons;
                co_await browserIcons.RenderAsync(browser);
                browser.Background(browserBackground);
                co_await saveWorkspaceImage(browserIcons, screenshot.parent_path() /
                    (screenshot.stem().wstring() + (n == 0 ? L"-media-light" : L"-media-dark") +
                        screenshot.extension().wstring()));
            }
        }
        if (!screenshot.empty())
        {
            browser.Height(previousBrowserHeight);
            refreshMediaBrowser(fs::u8path(previousBrowserFolder));
            for (const auto *name : {L"Clips", L"Interview.mp4", L"Narration.wav", L"Notes.txt"})
                fs::remove(iconFixture / name);
            fs::remove(iconFixture);
        }
        if (!screenshot.empty())
        {
            const auto actions = BrowserOpenFolderButton().Parent().as<StackPanel>();
            const auto heading = actions.Parent().as<Grid>();
            const auto title = heading.Children().GetAt(0).as<TextBlock>();
            const auto pane = BrowserPanel();
            const auto fontSize = title.FontSize(), paneWidth = pane.Width();
            pane.Width(pane.MinWidth());
            title.FontSize(fontSize * 2);
            root.UpdateLayout();
            const auto titleEdge = title.TransformToVisual(heading).TransformPoint(
                {float(title.ActualWidth()), 0}).X;
            const auto buttonsEdge = actions.TransformToVisual(heading).TransformPoint(
                {float(actions.ActualWidth()), 0}).X;
            if (titleEdge > actions.TransformToVisual(heading).TransformPoint({0, 0}).X ||
                buttonsEdge > heading.ActualWidth() + 1 || title.IsTextTrimmed())
                throw std::runtime_error("Large text clipped the Media Browser header or its controls");
            Media::Imaging::RenderTargetBitmap mediaHeading;
            co_await mediaHeading.RenderAsync(heading.Parent().as<Border>());
            co_await saveWorkspaceImage(mediaHeading, screenshot.parent_path() /
                (screenshot.stem().wstring() + L"-media-heading" + screenshot.extension().wstring()));
            title.FontSize(fontSize);
            pane.Width(paneWidth);
            root.UpdateLayout();
        }
        if (!highContrast &&
            (backgrounds[0] <= backgrounds[1] || foregrounds[0] >= foregrounds[1] ||
                backgrounds[0] != backgrounds[2] || foregrounds[0] != foregrounds[2]))
            throw std::runtime_error("Theme resources did not update on light/dark/light switching");
        root.RequestedTheme(originalTheme);
        root.UpdateLayout();
        if (!screenshot.empty())
        {
            Media::Imaging::RenderTargetBitmap bitmap;
            co_await bitmap.RenderAsync(root);
            co_await saveWorkspaceImage(bitmap, screenshot);

            const double scale = Root().XamlRoot().RasterizationScale();
            const auto wideClient = AppWindow().ClientSize();
            const bool checkToolbarFocus = CompactNavigation().Visibility() == Visibility::Collapsed;
            const auto startWasEnabled = StartButton().IsEnabled();
            if (checkToolbarFocus)
            {
                StartButton().IsEnabled(true);
                if (!StartButton().Focus(FocusState::Keyboard))
                    throw std::runtime_error("Could not focus the wide queue start button");
            }
            AppWindow().ResizeClient({int(1024 * scale), int(680 * scale)});
            const apartment_context compactUi;
            co_await resume_after(std::chrono::milliseconds(150));
            co_await compactUi;
            if (checkToolbarFocus)
            {
                if (Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != StartButton())
                    throw std::runtime_error("Queue start lost keyboard focus when entering compact mode");
                AppWindow().ResizeClient(wideClient);
                co_await resume_after(std::chrono::milliseconds(150));
                co_await compactUi;
                if (CompactNavigation().Visibility() != Visibility::Collapsed ||
                    BrowserPanel().Visibility() != Visibility::Visible ||
                    QueuePane().Visibility() != Visibility::Visible ||
                    SettingsPane().Visibility() != Visibility::Visible ||
                    QueueRunActions().Parent() != QueueToolbar() ||
                    Input::FocusManager::GetFocusedElement(Root().XamlRoot()) != StartButton())
                    throw std::runtime_error("The wide workspace did not restore its panels and queue start focus");
                AppWindow().ResizeClient({int(1024 * scale), int(680 * scale)});
                co_await resume_after(std::chrono::milliseconds(150));
                co_await compactUi;
                StartButton().IsEnabled(startWasEnabled);
            }
            root.RequestedTheme(ElementTheme::Dark);
            root.UpdateLayout();
            showCompactPage(CompactPage::Browsers);
            checkPresetSurfaces("compact");
            showCompactPage(CompactPage::Queue);
            Media::Imaging::RenderTargetBitmap compact;
            co_await compact.RenderAsync(root);
            if (std::abs(Root().ActualWidth() - 1024) > 2 ||
                std::abs(QueuePane().ActualWidth() - (Root().ActualWidth() - 10)) > 2 ||
                BrowserPanel().Visibility() != Visibility::Collapsed ||
                SettingsPane().Visibility() != Visibility::Collapsed || QueueRunActions().Parent() != CompactHeader())
                throw std::runtime_error("Workspace columns do not fit the compact window (workspace " +
                    std::to_string(Root().ActualWidth()) + ", queue " + std::to_string(QueuePane().ActualWidth()) + ")");
            if (EditorTabs().SelectedIndex() == 0)
            {
                const auto toolbar = PlaybackControls().Parent().as<Grid>();
                const auto playbackEdge = PlaybackControls().TransformToVisual(toolbar).TransformPoint(
                    {float(PlaybackControls().ActualWidth()), 0}).X;
                const auto positionStart = PositionLabel().TransformToVisual(toolbar).TransformPoint({0, 0}).X;
                if (playbackEdge > positionStart || PositionLabel().ActualWidth() <= 0 ||
                    unbox_value<hstring>(ToolTipService::GetToolTip(PositionLabel())) != PositionLabel().Text())
                    throw std::runtime_error("The compact Preview toolbar overlaps its timecode or loses its full value");
            }
            const auto compactPath = screenshot.parent_path() /
                (screenshot.stem().wstring() + L"-compact" + screenshot.extension().wstring());
            co_await saveWorkspaceImage(compact, compactPath);

            if (auto *entry = selected(); entry && entry->ready)
            {
                const auto previousTracks = entry->tracks;
                for (auto &track : entry->tracks)
                    track.enabled = false;
                refreshQueue();
                co_await resume_after(std::chrono::milliseconds(150));
                co_await presetLayoutUi;
                root.UpdateLayout();
                const auto hint = QueueStartHint();
                const auto list = QueueList();
                const auto hintBottom = hint.TransformToVisual(list.Parent().as<Grid>()).TransformPoint(
                    {0, float(hint.ActualHeight())}).Y;
                const auto listTop = list.TransformToVisual(list.Parent().as<Grid>()).TransformPoint({0, 0}).Y;
                if (hint.Visibility() != Visibility::Visible || hint.ActualHeight() <= 0 ||
                    hintBottom > listTop || list.ActualHeight() < 80)
                    throw std::runtime_error("The queue start hint overlaps the compact queue");
                const auto action = QueueStartTrackAction();
                const auto line = hint.Parent().as<Grid>();
                const auto hintCenter = hint.TransformToVisual(line).TransformPoint(
                    {float(hint.ActualWidth()), float(hint.ActualHeight() / 2)});
                const auto actionCenter = action.TransformToVisual(line).TransformPoint(
                    {0, float(action.ActualHeight() / 2)});
                if (action.Visibility() != Visibility::Visible || action.ActualWidth() <= 0 ||
                    hintCenter.X > actionCenter.X || std::abs(hintCenter.Y - actionCenter.Y) > 1)
                    throw std::runtime_error("The queue start hint and Edit tracks button do not align");
                Media::Imaging::RenderTargetBitmap blockedQueue;
                co_await blockedQueue.RenderAsync(root);
                co_await saveWorkspaceImage(blockedQueue, screenshot.parent_path() /
                    (screenshot.stem().wstring() + L"-blocked-queue" + screenshot.extension().wstring()));
                entry->tracks = previousTracks;
                refreshQueue();
                root.UpdateLayout();
            }

            const auto notice = Notice();
            const auto previousNoticeWidth = notice.Width();
            notice.Width(320);
            displayError("Could not save the encoded file to the selected folder. The destination "
                         "path is D:/Exports/" + std::string(120, 'X') +
                         "/interview-final.mkv. Open the log for the full diagnostic.");
            root.UpdateLayout();
            const auto noticeAction = notice.ActionButton().as<Button>();
            const auto actionBounds = noticeAction.TransformToVisual(notice).TransformBounds(
                {0, 0, float(noticeAction.ActualWidth()), float(noticeAction.ActualHeight())});
            if (actionBounds.Width <= 0 || actionBounds.Height <= 0 || actionBounds.X < 0 ||
                actionBounds.X + actionBounds.Width > notice.ActualWidth() + 1 ||
                actionBounds.Y + actionBounds.Height > notice.ActualHeight() + 1)
                throw std::runtime_error("View log does not fit inside the narrow error banner");
            Media::Imaging::RenderTargetBitmap errorBanner;
            co_await errorBanner.RenderAsync(notice);
            co_await saveWorkspaceImage(errorBanner, screenshot.parent_path() /
                (screenshot.stem().wstring() + L"-error-banner" + screenshot.extension().wstring()));
            notice.IsOpen(false);
            notice.Width(previousNoticeWidth);
            root.UpdateLayout();

            const auto presetPanel = PresetSelectionBar().Parent().as<Grid>().Parent().as<Border>();
            const auto appliedPreset = PresetSelectionLabel().Text();
            OnAction(FocusPresetSearchMenuItem(), nullptr);
            PresetSearch().Text(L"no matching preset");
            OnPresetSearch(nullptr, nullptr);
            root.UpdateLayout();
            checkPresetSurfaces("compact, focused with text");
            if (Input::FocusManager::GetFocusedElement(root.XamlRoot()) != PresetSearch() ||
                PresetEmpty().Visibility() != Visibility::Visible ||
                PresetSelectionBar().Visibility() != Visibility::Visible ||
                PresetSelectionLabel().Text() != appliedPreset ||
                ClearPresetSearchButton().ActualWidth() <= 0)
                throw std::runtime_error("Compact preset search did not show its recovery action");
            const auto capturePresets = [&](const wchar_t *suffix)
                -> Windows::Foundation::IAsyncAction
            {
                const auto scroll = WorkspaceScroll();
                const auto top = presetPanel.TransformToVisual(scroll).TransformPoint({0, 0}).Y;
                scroll.ChangeView(nullptr, std::clamp(scroll.VerticalOffset() + top, 0.0,
                    scroll.ScrollableHeight()), nullptr, true);
                const apartment_context ui;
                co_await resume_after(std::chrono::milliseconds(250));
                co_await ui;
                Media::Imaging::RenderTargetBitmap bitmap;
                co_await bitmap.RenderAsync(presetPanel);
                co_await saveWorkspaceImage(bitmap, screenshot.parent_path() /
                    (screenshot.stem().wstring() + suffix + screenshot.extension().wstring()));
            };
            co_await capturePresets(L"-presets-empty");
            if (!ClearPresetSearchButton().Focus(FocusState::Keyboard))
                throw std::runtime_error("Clear preset search cannot receive keyboard focus");
            OnAction(ClearPresetSearchButton(), nullptr);
            OnPresetSearch(nullptr, nullptr);
            root.UpdateLayout();
            if (Input::FocusManager::GetFocusedElement(root.XamlRoot()) != PresetSearch() ||
                PresetSelectionBar().Visibility() != Visibility::Visible ||
                PresetSelectionLabel().Text().empty() || DeletePresetButton().IsEnabled())
                throw std::runtime_error("Clearing compact preset search did not restore focus and selection");
            co_await capturePresets(L"-presets-selected");
            const auto panelWidth = presetPanel.Width();
            presetPanel.Width(BrowserPanel().MinWidth());
            for (const auto theme : {ElementTheme::Light, ElementTheme::Dark})
            {
                presetPanel.RequestedTheme(theme);
                root.UpdateLayout();
                checkPresetSurfaces("minimum browser width");
                if (PresetSearch().ActualWidth() < 120)
                    throw std::runtime_error("Preset actions crowd out the search field in the narrow browser");
                co_await capturePresets(theme == ElementTheme::Dark ? L"-presets-narrow-dark" : L"-presets-narrow-light");
            }
            presetPanel.RequestedTheme(ElementTheme::Default);
            co_await checkFirstPresetRow(L"Hardware Encoding", L"Intel QSV H.265/HEVC 4:2:0 10 bit");
            co_await capturePresets(L"-presets-hardware");
            PresetSearch().Text(L"");
            co_await settleScroll();
            root.UpdateLayout();
            const auto transferButton = PresetTransferButton();
            const auto transferMenu = transferButton.Flyout().as<MenuFlyout>();
            auto transferMenuOpened = std::make_shared<bool>(false);
            const auto opened = transferMenu.Opened([transferMenuOpened](auto const &, auto const &)
            {
                *transferMenuOpened = true;
            });
            transferMenu.ShowAt(transferButton);
            co_await settleScroll();
            transferMenu.Opened(opened);
            transferMenu.Hide();
            co_await settleScroll();
            if (!*transferMenuOpened)
                throw std::runtime_error("The preset file menu did not open in the compact workspace");

            const auto presetFixture = fs::temp_directory_path() /
                (L"cine-preset-scroll-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                    std::to_wstring(GetTickCount64()));
            const auto presetFolder = presetFixture / L"presets";
            fs::create_directories(presetFolder);
            std::vector<fs::path> presetFiles;
            for (int number = 100; number < 145; ++number)
            {
                presetFiles.push_back(presetFolder / (L"Preset " + std::to_wstring(number) + L".xml"));
                settings.save(presetFiles.back().u8string());
            }
            const auto previousPresetConfig = std::exchange(configDirectory, presetFixture);
            const auto previousPresetKey = workspace.selectedPreset;
            const auto previousPresetName = activePreset;
            const auto longPresetName = L"Z " + std::wstring(94, L'W') + L" Mix";
            const auto latest = presetFolder / (longPresetName + L".xml");
            saveUserPreset(latest);
            const apartment_context presetUi;
            co_await resume_after(std::chrono::milliseconds(200));
            co_await presetUi;
            const auto tree = PresetTree();
            co_await capturePresets(L"-presets-saved");
            const auto savedNode = tree.SelectedNode();
            const auto savedRow = savedNode ? tree.ContainerFromNode(savedNode).try_as<FrameworkElement>() : nullptr;
            const auto savedLabel = savedRow ? presetSurface(savedRow, L"PresetRowLabel").try_as<TextBlock>() : nullptr;
            const double savedY = savedRow ? savedRow.TransformToVisual(tree).TransformPoint({0, 0}).Y : -1;
            const bool visibleSavedRow = savedRow && savedRow.ActualHeight() > 0 && savedY >= -1 &&
                savedY + savedRow.ActualHeight() <= tree.ActualHeight() + 1;
            const auto savedTooltip = savedLabel ? ToolTipService::GetToolTip(savedLabel).try_as<TextBlock>() : nullptr;
            const bool readableLongName = savedLabel && savedLabel.IsTextTrimmed() &&
                savedLabel.ActualHeight() > savedLabel.FontSize() * 2 &&
                savedLabel.ActualHeight() <= savedRow.ActualHeight() &&
                savedLabel.Text() == hstring(longPresetName) &&
                savedTooltip && savedTooltip.Text() == hstring(longPresetName) &&
                savedTooltip.TextWrapping() == TextWrapping::Wrap && savedTooltip.MaxWidth() <= 420;
            const auto userGroup = savedNode ? savedNode.Parent() : nullptr;
            bool reopenedUserGroup = userGroup && PresetSearch().Text().empty();
            if (reopenedUserGroup)
            {
                userGroup.IsExpanded(false);
                root.UpdateLayout();
                co_await settleScroll();
                userGroup.IsExpanded(true);
                root.UpdateLayout();
                co_await settleScroll();
                const auto first = userGroup.Children().GetAt(0);
                const auto firstRow = tree.ContainerFromNode(first);
                const auto firstLabel = firstRow ? presetSurface(firstRow, L"PresetRowLabel").try_as<TextBlock>() : nullptr;
                const bool intactGroup = userGroup.Children().Size() == presetFiles.size() + 1 &&
                    firstLabel && firstLabel.Text() == first.Content().as<TextBlock>().Text();
                OnAction(ShowAppliedPresetMenuItem(), nullptr);
                co_await resume_after(std::chrono::milliseconds(200));
                co_await presetUi;
                const auto selected = tree.SelectedNode();
                const auto row = selected ? tree.ContainerFromNode(selected).try_as<FrameworkElement>() : nullptr;
                const auto label = row ? presetSurface(row, L"PresetRowLabel").try_as<TextBlock>() : nullptr;
                const auto y = row ? row.TransformToVisual(tree).TransformPoint({0, 0}).Y : -1;
                reopenedUserGroup = intactGroup && workspace.selectedPreset == workspace.userPreset(latest) &&
                    label && label.Text() == hstring(longPresetName) && y >= -1 &&
                    y + row.ActualHeight() <= tree.ActualHeight() + 1;
            }
            if (!visibleSavedRow || !readableLongName)
                std::fprintf(stderr, "Long preset row: realized=%d y=%.1f height=%.1f tree=%.1f trimmed=%d\n",
                    bool(savedRow), savedY, savedRow ? savedRow.ActualHeight() : 0,
                    tree.ActualHeight(), savedLabel && savedLabel.IsTextTrimmed());
            configDirectory = previousPresetConfig;
            workspace.selectedPreset = previousPresetKey;
            activePreset = previousPresetName;
            presetPanel.Width(panelWidth);
            refreshPresets();
            for (const auto &path : presetFiles)
                fs::remove(path);
            fs::remove(latest);
            fs::remove(presetFolder);
            fs::remove(presetFixture);
            if (!visibleSavedRow)
                throw std::runtime_error("The last saved preset did not scroll into the compact preset list");
            if (!readableLongName)
                throw std::runtime_error("A long preset name did not fit its row or preserve its tooltip");
            if (!reopenedUserGroup)
                throw std::runtime_error("Reopening the unfiltered user presets did not restore the last applied row");

            showCompactPage(CompactPage::Queue);
            for (const auto &entry : queue.entries())
            {
                const auto path = fs::u8path(entry->path);
                const auto filenameStem = to_hstring(path.stem().u8string());
                if (filenameStem.size() <= 24)
                    continue;
                const auto label = queueRows.at(entry->id).details.Children().GetAt(0).as<Grid>();
                const auto beginning = label.Children().GetAt(0).as<TextBlock>().Text();
                const auto ending = label.Children().GetAt(1).as<TextBlock>().Text();
                if (beginning + ending != to_hstring(path.filename().u8string()) ||
                    ending.size() < to_hstring(path.extension().u8string()).size() + 5)
                    throw std::runtime_error("A long source name lost its distinguishing suffix");
                const auto &row = queueRows.at(entry->id);
                const auto output = row.details.Children().GetAt(2).as<Grid>();
                const auto endingBlock = output.Children().GetAt(1).as<TextBlock>();
                const auto expected = to_hstring(path.stem().u8string()) + L"_encoded.mkv";
                const auto tail = std::wstring_view(filenameStem).substr(filenameStem.size() - 5);
                if (row.destination.filename().u8string() == to_string(expected) &&
                    (std::wstring_view(endingBlock.Text()).find(tail) == std::wstring_view::npos ||
                        endingBlock.IsTextTrimmed()))
                    throw std::runtime_error("An output name lost the source suffix before _encoded");
            }

            if (const auto scroll = queueScrollViewer(); scroll && scroll.ScrollableHeight() > 200)
            {
                OutputDirectory().Focus(FocusState::Programmatic);
                const auto before = scroll.VerticalOffset();
                const auto midpoint = scroll.ScrollableHeight() / 2;
                const apartment_context ui;
                scroll.ChangeView(nullptr, midpoint, nullptr, true);
                co_await resume_after(std::chrono::milliseconds(100));
                co_await ui;
                if (std::abs(scroll.VerticalOffset() - midpoint) > 1)
                    throw std::runtime_error("Could not scroll the long queue to its midpoint");
                refreshQueue();
                co_await resume_after(std::chrono::milliseconds(100));
                co_await ui;
                if (std::abs(scroll.VerticalOffset() - midpoint) > 1)
                    throw std::runtime_error("Refreshing the queue moved its reading position");
                scroll.ChangeView(nullptr, before, nullptr, true);
            }

            if (auto *entry = selected(); entry && entry->ready)
            {
                const auto previousState = entry->state;
                const auto previousOutput = entry->output;
                const auto existingRow = queueRows.at(entry->id).item;
                const auto retained = fs::u8path(entry->path).parent_path() /
                    ".cine-encoder-test" / std::string(120, 'x') / "encoded.mkv";
                entry->state = "Save failed";
                entry->output = retained.u8string();
                refreshQueue();
                const apartment_context ui;
                co_await resume_after(std::chrono::milliseconds(150));
                co_await ui;
                root.UpdateLayout();
                const auto row = queueRows.at(entry->id);
                if (row.item != existingRow || QueueList().SelectedItem() != existingRow)
                    throw std::runtime_error("Changing the output path replaced the selected queue row");
                const auto panel = row.item.Content().as<Grid>();
                const auto details = panel.Children().GetAt(1).as<StackPanel>();
                const auto output = details.Children().GetAt(2).as<Grid>();
                const auto stem = output.Children().GetAt(0).as<TextBlock>();
                const auto expectedHelp = to_hstring("Encoded file kept at: " + entry->output);
                const auto tooltip = ToolTipService::GetToolTip(row.item).as<TextBlock>();
                if (stem.Text() != L"Kept: encoded" || stem.IsTextTrimmed() ||
                    ToolTipService::GetToolTip(output).as<TextBlock>().Text() != to_hstring(entry->output) ||
                    tooltip.Text() !=
                        to_hstring(entry->path + "\nEncoded file kept at: " + entry->output) ||
                    Automation::AutomationProperties::GetHelpText(row.item) != expectedHelp)
                    throw std::runtime_error("Retained output is not identifiable in the compact queue");
                const auto menu = row.item.ContextFlyout().as<MenuFlyout>();
                menu.ShowAt(row.item);
                const auto checkOutputCommand = [&](const wchar_t *tag, const wchar_t *title)
                {
                    for (const auto &command : menu.Items())
                    {
                        if (unbox_value<hstring>(command.Tag()) != tag)
                            continue;
                        if (command.IsEnabled() && command.as<MenuFlyoutItem>().Text() == title)
                            return;
                        break;
                    }
                    menu.Hide();
                    throw std::runtime_error("The retained output context menu did not identify its file action");
                };
                checkOutputCommand(L"open-output", L"Open recovered file");
                checkOutputCommand(L"show-output", L"Show recovered file in folder");
                checkOutputCommand(L"copy-output-path", L"Copy recovered file path");
                menu.Hide();
                tooltip.Measure({420, 1000});
                const auto wrappedSize = tooltip.DesiredSize();
                TextBlock unwrapped;
                unwrapped.Text(tooltip.Text());
                unwrapped.FontSize(tooltip.FontSize());
                unwrapped.Measure({420, 1000});
                if (wrappedSize.Width > 420 || wrappedSize.Height <= unwrapped.DesiredSize().Height)
                    throw std::runtime_error("The long output path did not wrap in the queue tooltip");
                Media::Imaging::RenderTargetBitmap kept;
                co_await kept.RenderAsync(root);
                const auto keptPath = screenshot.parent_path() /
                    (screenshot.stem().wstring() + L"-kept-output" + screenshot.extension().wstring());
                co_await saveWorkspaceImage(kept, keptPath);
                entry->state = previousState;
                entry->output = previousOutput;
                refreshQueue();
            }

            if (const auto *entry = selected(); entry && queue.entries().size() > 1)
            {
                const auto row = queueRows.at(entry->id);
                row.state.Text(L"Pass 2/2 · 58%");
                row.progress.Visibility(Visibility::Visible);
                row.progress.Value(58);
                row.eta.Text(L"Pass ETA 01:23:45");
                row.eta.Visibility(Visibility::Visible);
                root.UpdateLayout();
                if (row.eta.ActualWidth() <= 0 ||
                    row.eta.ActualHeight() <= 0 || row.eta.IsTextTrimmed() || row.state.IsTextTrimmed())
                    throw std::runtime_error("Pass status or ETA does not fit the compact queue");
                const apartment_context ui;
                co_await resume_after(std::chrono::milliseconds(250));
                co_await ui;
                Media::Imaging::RenderTargetBitmap progress;
                co_await progress.RenderAsync(root);
                const auto progressPath = screenshot.parent_path() /
                    (screenshot.stem().wstring() + L"-progress" + screenshot.extension().wstring());
                co_await saveWorkspaceImage(progress, progressPath);
                updateQueueProgress(*entry);
            }

            const bool stackedBrowsers = CompactNavigation().Visibility() == Visibility::Visible;
            const auto restoredWidth = stackedBrowsers ? QueuePane().ActualWidth() : BrowserPanel().ActualWidth();
            const auto queueWidth = QueuePane().ActualWidth();
            ShowBrowsers().IsChecked(false);
            OnAction(ShowBrowsers(), nullptr);
            root.UpdateLayout();
            if (BrowserPanel().Visibility() != Visibility::Collapsed ||
                (stackedBrowsers ? QueuePane().Visibility() != Visibility::Visible
                                 : QueuePane().ActualWidth() <= queueWidth))
                throw std::runtime_error("Hiding the browsers did not reclaim workspace space");
            OnAction(FocusMediaPathMenuItem(), nullptr);
            root.UpdateLayout();
            if (!ShowBrowsers().IsChecked() ||
                std::abs(BrowserPanel().ActualWidth() - restoredWidth) > 1 ||
                (stackedBrowsers && (QueuePane().Visibility() != Visibility::Collapsed ||
                    SettingsPane().Visibility() != Visibility::Collapsed || !CompactBrowsersButton().IsChecked().Value())) ||
                Input::FocusManager::GetFocusedElement(root.XamlRoot()) != BrowserPath() ||
                BrowserPath().SelectedText() != BrowserPath().Text())
                throw std::runtime_error("Focusing the media address did not restore the browser and select its path");
            OnAction(FocusPresetSearchMenuItem(), nullptr);
            if (Input::FocusManager::GetFocusedElement(root.XamlRoot()) != PresetSearch() ||
                PresetSearch().SelectedText() != PresetSearch().Text())
                throw std::runtime_error("The preset search command did not focus its search field");
            if (stackedBrowsers)
            {
                const apartment_context ui;
                co_await resume_after(std::chrono::milliseconds(200));
                co_await ui;
                const auto scroll = WorkspaceScroll();
                const double y = PresetSearch().TransformToVisual(root).TransformPoint({0, 0}).Y;
                if (y < scroll.VerticalOffset() - 1 ||
                    y + PresetSearch().ActualHeight() > scroll.VerticalOffset() + scroll.ViewportHeight() + 1)
                    throw std::runtime_error("The compact preset search is outside the workspace viewport");
                const auto selectedRow = QueueList().SelectedItem();
                OnAction(CompactSettingsButton(), nullptr);
                if (SettingsPane().Visibility() != Visibility::Visible ||
                    QueuePane().Visibility() != Visibility::Collapsed ||
                    BrowserPanel().Visibility() != Visibility::Collapsed ||
                    QueueRunActions().Parent() != CompactHeader() ||
                    !CompactSettingsButton().IsChecked().Value())
                    throw std::runtime_error("Compact export settings did not replace the browser page");
                OnAction(FocusQueueMenuItem(), nullptr);
                co_await resume_after(std::chrono::milliseconds(200));
                co_await ui;
                const auto expectedFocus = selectedRow ? selectedRow : QueueAddButton();
                if (scroll.VerticalOffset() > 1 || QueueList().SelectedItem() != selectedRow ||
                    SettingsPane().Visibility() != Visibility::Collapsed || !CompactQueueButton().IsChecked().Value() ||
                    Input::FocusManager::GetFocusedElement(root.XamlRoot()) != expectedFocus)
                    throw std::runtime_error("The queue command did not restore compact scroll position and focus");
            }
            if (TracksPanel().Children().Size())
            {
                EditorTabs().SelectedIndex(1);
                root.UpdateLayout();
                const auto track = TracksPanel().Children().GetAt(0).as<Grid>();
                if (track.ActualWidth() <= 0 || track.ActualWidth() > TracksPage().ActualWidth())
                    throw std::runtime_error("Source tracks do not fit the compact window");
                const auto copy = CopySourcePathButton();
                const auto copyBounds = copy.TransformToVisual(TracksPage()).TransformBounds(
                    {0, 0, float(copy.ActualWidth()), float(copy.ActualHeight())});
                if (copyBounds.Width <= 0 || copyBounds.X < 0 ||
                    copyBounds.X + copyBounds.Width > TracksPage().ActualWidth() + 1)
                    throw std::runtime_error("The copy path button does not fit the compact Source tab");
                Media::Imaging::RenderTargetBitmap source;
                co_await source.RenderAsync(root);
                const auto sourcePath = screenshot.parent_path() /
                    (screenshot.stem().wstring() + L"-source" + screenshot.extension().wstring());
                co_await saveWorkspaceImage(source, sourcePath);

                EditorTabs().SelectedIndex(2);
                root.UpdateLayout();
                const auto edge = ResetRangeButton().TransformToVisual(TrimPanel()).TransformPoint(
                    {float(ResetRangeButton().ActualWidth()), 0});
                if (StartInput().ActualWidth() < 80 || EndInput().ActualWidth() < 80 ||
                    edge.X > TrimPanel().ActualWidth() + 1)
                    throw std::runtime_error("Source range controls do not fit the compact window");
                Media::Imaging::RenderTargetBitmap range;
                co_await range.RenderAsync(root);
                const auto rangePath = screenshot.parent_path() /
                    (screenshot.stem().wstring() + L"-range" + screenshot.extension().wstring());
                co_await saveWorkspaceImage(range, rangePath);

                if (auto *entry = selected(); entry && entry->ready && entry->info.duration > 0)
                {
                    const auto id = entry->id;
                    const auto previousEnd = entry->trimEnd;
                    const auto previousEnabled = entry->trimEnabled;
                    entry->trimEnabled = true;
                    entry->trimEnd = entry->trimStart;
                    refreshQueue();
                    root.UpdateLayout();
                    if (RangeSummary().Text() != L"Out must be after In." ||
                        RangeSummary().ActualHeight() <= 0 || StartButton().IsEnabled())
                        throw std::runtime_error("An invalid source range did not show its inline warning");
                    Media::Imaging::RenderTargetBitmap invalidRange;
                    co_await invalidRange.RenderAsync(root);
                    if (auto *original = queue.find(id))
                    {
                        original->trimEnd = previousEnd;
                        original->trimEnabled = previousEnabled;
                        refreshQueue();
                    }
                    const auto invalidRangePath = screenshot.parent_path() /
                        (screenshot.stem().wstring() + L"-range-error" + screenshot.extension().wstring());
                    co_await saveWorkspaceImage(invalidRange, invalidRangePath);
                }
            }
            showCompactPage(CompactPage::Settings);
            const auto previousCategory = SettingCategory().SelectedItem();
            for (const auto &category : SettingCategory().Items())
                if (unbox_value<hstring>(category) == L"Rate control")
                    SettingCategory().SelectedItem(category);
            root.UpdateLayout();
            Media::Imaging::RenderTargetBitmap rateControl;
            co_await rateControl.RenderAsync(root);
            const auto ratePath = screenshot.parent_path() /
                (screenshot.stem().wstring() + L"-rate-control" + screenshot.extension().wstring());
            co_await saveWorkspaceImage(rateControl, ratePath);
            const auto previousRateMode = fields.at("rateMode").read();
            const auto previousBitrateVisibility = settingControls.at("bitrate").Visibility();
            fields.at("rateMode").write("bitrate");
            OnSettingsChanged(nullptr, nullptr);
            root.UpdateLayout();
            if (settings.rateMode != "bitrate" ||
                settingControls.at("bitrate").Visibility() != Visibility::Visible ||
                settingControls.at("bitrate").ActualHeight() <= 0)
                throw std::runtime_error("Average bitrate did not lay out its bitrate control");
            fields.at("rateMode").write(previousRateMode);
            OnSettingsChanged(nullptr, nullptr);
            if (settingControls.at("bitrate").Visibility() != previousBitrateVisibility)
                throw std::runtime_error("Restoring rate mode did not restore its original controls");
            const auto previousAudio = fields.at("audio").read();
            const auto previousFilter = fields.at("audioFilter").read();
            MenuFlyoutItem settingsSection;
            settingsSection.Tag(box_value(L"audio-subtitles-settings"));
            OnAction(settingsSection, nullptr);
            fields.at("audio").write("copy");
            fields.at("audioFilter").write("volume=1");
            OnSettingsChanged(nullptr, nullptr);
            root.UpdateLayout();
            if (audioCopyHint.Visibility() != Visibility::Visible || audioCopyHint.ActualHeight() <= 0 ||
                audioCopyHint.IsTextTrimmed())
                throw std::runtime_error("The audio copy warning does not fit the compact settings pane");
            Media::Imaging::RenderTargetBitmap audioWarning;
            co_await audioWarning.RenderAsync(root);
            const auto audioWarningPath = screenshot.parent_path() /
                (screenshot.stem().wstring() + L"-audio-warning" + screenshot.extension().wstring());
            co_await saveWorkspaceImage(audioWarning, audioWarningPath);
            fields.at("audio").write(previousAudio);
            fields.at("audioFilter").write(previousFilter);
            OnSettingsChanged(nullptr, nullptr);
            SettingCategory().SelectedItem(previousCategory);

            const auto resolution = settingControls.at("resolution").as<ComboBox>();
            MenuFlyoutItem sizeCommand{nullptr};
            if (const auto row = QueueList().SelectedItem().try_as<ListViewItem>())
                for (const auto &item : row.ContextFlyout().as<MenuFlyout>().Items())
                    if (unbox_value<hstring>(item.Tag()) == L"size-filters-settings")
                        sizeCommand = item.as<MenuFlyoutItem>();
            if (sizeCommand)
                OnAction(sizeCommand, nullptr);
            else if (!queue.entries().empty())
                throw std::runtime_error("The queue context menu is missing Size & filters settings");
            else
            {
                MenuFlyoutItem command;
                command.Tag(box_value(L"size-filters-settings"));
                OnAction(command, nullptr);
            }
            if (unbox_value<hstring>(SettingCategory().SelectedItem()) != L"Size & filters")
                throw std::runtime_error("The queue command did not open Size & filters");
            const auto previousWidth = fields.at("width").read();
            const auto previousHeight = fields.at("height").read();
            const auto previousFps = fields.at("fps").read();
            const auto conversion = settingControls.at("frameRateMode");
            fields.at("fps").write("0");
            OnSettingsChanged(nullptr, nullptr);
            if (conversion.IsEnabled())
                throw std::runtime_error("Frame-rate conversion is enabled at source FPS");
            fields.at("fps").write("30");
            OnSettingsChanged(nullptr, nullptr);
            if (!conversion.IsEnabled())
                throw std::runtime_error("Frame-rate conversion is disabled at explicit FPS");
            const auto fpsSummary = Automation::AutomationProperties::GetName(ExportContainerLabel());
            if (std::wstring_view(fpsSummary).find(L"Frame rate: 30 fps") == std::wstring_view::npos)
                throw std::runtime_error("The export summary did not show the configured FPS");
            fields.at("fps").write(previousFps);
            OnSettingsChanged(nullptr, nullptr);
            resolution.SelectedIndex(3);
            if (settings.width != 1920 || settings.height != 1080 || resolution.SelectedIndex() != 0)
                throw std::runtime_error("The Full HD resolution preset did not set both dimensions");
            const auto exportSummary = Automation::AutomationProperties::GetName(ExportContainerLabel());
            if (std::wstring_view(exportSummary).find(L"Size: 1920 × 1080 px") == std::wstring_view::npos)
                throw std::runtime_error("The export summary did not show the Full HD dimensions");
            root.UpdateLayout();
            if (resolution.ActualHeight() <= 0 || settingControls.at("width").ActualHeight() <= 0 ||
                settingControls.at("height").ActualHeight() <= 0)
                throw std::runtime_error("Resolution controls do not lay out in the compact settings pane");
            // Applying dimensions rebuilds the queue. Capture after the row transitions settle.
            const apartment_context sizeSettingsUi;
            co_await resume_after(std::chrono::milliseconds(250));
            co_await sizeSettingsUi;
            Media::Imaging::RenderTargetBitmap sizeSettings;
            co_await sizeSettings.RenderAsync(root);
            const auto sizePath = screenshot.parent_path() /
                (screenshot.stem().wstring() + L"-size-filters" + screenshot.extension().wstring());
            co_await saveWorkspaceImage(sizeSettings, sizePath);
            resolution.SelectedIndex(int(resolution.Items().Size()) - 1);
            if (settings.width != 0 || settings.height != 0 || resolution.SelectedIndex() != 0)
                throw std::runtime_error("Reset dimensions did not clear both overrides");
            fields.at("width").write(previousWidth);
            fields.at("height").write(previousHeight);
            OnSettingsChanged(nullptr, nullptr);
            SettingCategory().SelectedItem(previousCategory);

            showCompactPage(CompactPage::Queue);
            EditorTabs().SelectedIndex(3);
            std::string sample;
            for (int line = 0; line < 100; ++line)
                sample += "Diagnostic line " + std::to_string(line) + "\n";
            appendLog(sample);
            root.UpdateLayout();
            const auto scroll = LogScroll();
            const double midpoint = scroll.ScrollableHeight() / 2;
            const apartment_context ui;
            scroll.ChangeView(nullptr, midpoint, nullptr, true);
            co_await resume_after(std::chrono::milliseconds(100));
            co_await ui;
            if (midpoint < 10 || std::abs(scroll.VerticalOffset() - midpoint) > 1)
                throw std::runtime_error("Could not scroll to the middle of the diagnostic log");
            appendLog("New diagnostic while reading");
            co_await resume_after(std::chrono::milliseconds(100));
            co_await ui;
            if (std::abs(scroll.VerticalOffset() - midpoint) > 1)
                throw std::runtime_error("New diagnostics moved the log away from the reading position");
            if (!LatestLogButton().IsEnabled())
                throw std::runtime_error("The populated log did not enable Latest");
            OnAction(LatestLogButton(), nullptr);
            co_await resume_after(std::chrono::milliseconds(100));
            co_await ui;
            if (scroll.VerticalOffset() < scroll.ScrollableHeight() - 1)
                throw std::runtime_error("Latest did not scroll to the end of the log");
            const auto target = QueueList().SelectedItem().try_as<Control>();
            OnAction(FocusQueueMenuItem(), nullptr);
            const auto expected = target ? target : QueueAddButton().as<Control>();
            if (Input::FocusManager::GetFocusedElement(root.XamlRoot()) != expected)
                throw std::runtime_error("The queue command did not restore keyboard focus");
            if (inspectedWithFailure)
            {
                const auto unreadableId = (*unreadable)->id;
                if (!SelectUnreadableMenuItem().IsEnabled())
                    throw std::runtime_error("The queue did not offer to select the unreadable source");
                OnAction(SelectUnreadableMenuItem(), nullptr);
                if (selectedId != unreadableId ||
                    Input::FocusManager::GetFocusedElement(root.XamlRoot()) != QueueList().SelectedItem())
                    throw std::runtime_error("The queue command did not select the unreadable source");
                root.UpdateLayout();
                if (TracksEmptyHint().ActualHeight() <= 0 || TracksEmptyHint().IsTextTrimmed())
                    throw std::runtime_error("The source inspection error did not fit its panel");
                Media::Imaging::RenderTargetBitmap sourceError;
                co_await sourceError.RenderAsync(root);
                const auto sourceErrorPath = screenshot.parent_path() /
                    (screenshot.stem().wstring() + L"-source-error" + screenshot.extension().wstring());
                co_await saveWorkspaceImage(sourceError, sourceErrorPath);
                const auto count = entries.size();
                OnAction(RemoveSourceMenuItem(), nullptr);
                if (queue.find(unreadableId) || entries.size() + 1 != count)
                    throw std::runtime_error("Removing the unreadable source changed the wrong jobs");
                const bool allReady = !entries.empty() &&
                    std::all_of(entries.begin(), entries.end(),
                        [](const auto &entry) { return entry->ready && !entry->loading; });
                if (allReady && (!StartButton().IsEnabled() || !StartMenuItem().IsEnabled() ||
                                    SelectUnreadableMenuItem().IsEnabled()))
                    throw std::runtime_error("Removing the unreadable source did not restore the queue controls");
            }
            if (!entries.empty())
            {
                const auto firstSource = entries.front()->path;
                if (const auto *entry = selected(); entry && entry->ready)
                {
                    seekTarget = 0.5;
                    seekStarted = std::chrono::steady_clock::now() - std::chrono::seconds(11);
                    seeking = true;
                    tick();
                    if (seeking || Notice().Message() !=
                            L"Preview could not seek to 00:00:00.500. Try another position." ||
                        logText.find("Source: " + entry->path) == std::string::npos)
                        throw std::runtime_error("A seek timeout did not identify its target and source");
                    Notice().IsOpen(false);
                }
                const auto secondSource = entries.size() > 1 ? entries.back()->path : std::string{};
                while (entries.size() > 1)
                {
                    const auto count = entries.size();
                    const auto neighbour = std::min(QueueList().SelectedIndex(), int(count) - 2);
                    const auto survivingRow = QueueList().Items().GetAt(
                        uint32_t(neighbour + (neighbour == QueueList().SelectedIndex())));
                    OnAction(RemoveButton(), nullptr);
                    if (entries.size() + 1 != count || QueueList().SelectedItem() != survivingRow)
                        throw std::runtime_error("Removing a job did not select a remaining source");
                }
                RemoveButton().Focus(FocusState::Programmatic);
                OnAction(RemoveButton(), nullptr);
                if (!entries.empty() || Input::FocusManager::GetFocusedElement(root.XamlRoot()) != QueueAddButton() ||
                    QueueEmpty().Visibility() != Visibility::Visible || QueueHeading().Text() != L"Queue")
                    throw std::runtime_error("Removing the last job did not restore the empty queue and focus Add files");
                if (!secondSource.empty())
                {
                    const auto previousMediaFolder = workspace.mediaDirectory;
                    refreshMediaBrowser(fs::u8path(firstSource).parent_path());
                    const auto mediaList = MediaBrowserList();
                    for (const auto &item : mediaList.Items())
                        if (unbox_value<hstring>(item.as<ListViewItem>().Tag()) == to_hstring(firstSource))
                        {
                            mediaList.SelectedItem(item);
                            break;
                        }
                    addBrowserSelection();
                    refreshMediaBrowser(fs::u8path(previousMediaFolder));
                    const auto existing = QueueList().SelectedItem();
                    if (!existing || QueueEmpty().Visibility() != Visibility::Collapsed ||
                        QueueHeading().Text() != L"Queue · 1 job" ||
                        Input::FocusManager::GetFocusedElement(root.XamlRoot()) != existing)
                        throw std::runtime_error("Adding the first job did not update the queue and focus its row");
                    const auto missingSource = fs::u8path(firstSource).parent_path() / L"missing import fixture.mp4";
                    AddFiles({secondSource, firstSource, missingSource.u8string()}, false, 1);
                    if (entries.size() != 2 || QueueList().SelectedItem() != existing)
                        throw std::runtime_error("A mixed import replaced the selected queue row");
                    if (StatusLabel().Text() !=
                        L"Added 1 file · Skipped 1 file already in the queue · 1 file unavailable · 1 non-file item skipped")
                        throw std::runtime_error("A mixed import did not report each result in the queue status");
                }
            }

            auto diagnostic = screenshot;
            diagnostic += ".log";
            std::ofstream(diagnostic)
                << "PASS: light/dark/light theme switching, compact layout and log scroll retention\n"
                << logText;
        }
    }
    catch (...)
    {
        reportException("Theme smoke test: ");
        if (!screenshot.empty())
        {
            auto diagnostic = screenshot;
            diagnostic += ".log";
            std::ofstream(diagnostic) << logText;
        }
        ExitProcess(1);
    }
    allowClose = true;
    Close();
}
} // namespace winrt::CineEncoder::implementation
