// SPDX-License-Identifier: GPL-3.0-or-later
#include "pch.h"
#include "MainWindow.xaml.h"
#include "core/timecode.h"
#include "queue_feedback.h"
#include "PreviewStream.h"
#include <algorithm>
#include <cmath>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
using namespace winrt;
using namespace Windows::Foundation;
using namespace Windows::Storage;
using namespace Windows::Media::Core;
using namespace Windows::Media::Playback;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;

namespace winrt::CineEncoder::implementation
{
void MainWindow::closePlayer()
{
    ++previewRevision;
    if (auto cancelled = std::exchange(previewCancellation, nullptr))
        *cancelled = true;
    streamingPreview = false;
    previewId = 0;
    mediaReady = mediaEnded = seeking = playAfterSeek = false;
    pendingSeek.reset();
    if (auto oldPlayer = std::exchange(player, nullptr))
    {
        try
        {
            oldPlayer.Pause();
        }
        catch (hresult_error const &)
        {
        }
        if (!closed)
            Preview().SetMediaPlayer(nullptr);
        // WinUI can still be processing events from the detached player.
        // Let it release its references before Media Foundation shuts down.
    }
    if (!closed)
    {
        updatePlayButton(false);
        PreviewMessage().Text(to_hstring(cine::ui::tr("Select a source to preview")));
        PreviewMessage().Visibility(Visibility::Visible);
        PreviewLogButton().Visibility(Visibility::Collapsed);
        PreviewRetryButton().Visibility(Visibility::Collapsed);
    }
}

void MainWindow::startStreamingPreview(std::string path, unsigned id)
{
    closePlayer();
    previewId = id;
    streamingPreview = true;
    loadPreview(std::move(path), id, previewRevision, true);
}

fire_and_forget MainWindow::loadPreview(
    std::string path, unsigned id, unsigned revision, bool fallback)
{
    auto lifetime = get_strong();
    PreviewMessage().Text(to_hstring(cine::ui::tr(fallback ? "Opening FFmpeg preview…" : "Opening preview…")));
    try
    {
        if (smokePreviewUnavailable && (!smokeRemoveAfterPreview || id == smokePreviewFailureId))
        {
            const apartment_context ui;
            co_await resume_background();
            co_await ui;
            throw hresult_error(E_FAIL, L"Simulated preview failure");
        }
        MediaSource source{nullptr};
        if (fallback)
        {
            auto cancelled = std::make_shared<std::atomic<bool>>(false);
            previewCancellation = cancelled;
            source = co_await openPreviewStream(path, cancelled);
        }
        else
        {
            auto file = co_await StorageFile::GetFileFromPathAsync(to_hstring(path));
            source = MediaSource::CreateFromStorageFile(file);
        }
        if (closed || previewId != id || previewRevision != revision)
            co_return;
        player = MediaPlayer();
        player.AutoPlay(false);
        player.IsMuted(previewMuted);
        auto weak = get_weak();
        auto dispatcher = DispatcherQueue();
        player.MediaOpened(
            [weak, dispatcher, id, revision, fallback](auto const &, auto const &)
            {
                dispatcher.TryEnqueue(
                    [weak, id, revision, fallback]
                    {
                        if (auto self = weak.get(); self && !self->closed &&
                                                    self->previewId == id &&
                                                    self->previewRevision == revision)
                        {
                            try
                            {
                                const auto session = self->player.PlaybackSession();
                                const bool hasPicture = session.NaturalVideoWidth() > 0;
                                if (const auto *entry = self->selected();
                                    entry && !fallback &&
                                    !hasPicture &&
                                    std::any_of(entry->info.tracks.begin(), entry->info.tracks.end(),
                                        [](const auto &track)
                                        {
                                            return track.type == cine::Job::MediaType::Video &&
                                                   track.width > 0 && track.height > 0;
                                        }))
                                {
                                    self->startStreamingPreview(entry->path, id);
                                    return;
                                }
                                self->mediaReady = true;
                                self->PreviewMessage().Text(to_hstring(hasPicture ? "" : cine::ui::tr("No video to display")));
                                self->PreviewMessage().Visibility(
                                    hasPicture ? Visibility::Collapsed : Visibility::Visible);
                                if (auto *entry = self->selected())
                                {
                                    if (entry->info.duration <= 0)
                                    {
                                        entry->info.duration = double(session.NaturalDuration().count()) /
                                                               10000000;
                                        entry->trimEnd = entry->info.duration;
                                    }
                                    if (entry->cursor > 0)
                                        self->seek(entry->cursor);
                                    self->refreshTrim();
                                    self->setBusy();
                                }
                            }
                            catch (...)
                            {
                                self->handlePreviewException();
                            }
                        }
                    });
            });
        player.MediaFailed(
            [weak, dispatcher, id, revision, fallback](auto const &, MediaPlayerFailedEventArgs const &args)
            {
                const auto message = args.ErrorMessage();
                dispatcher.TryEnqueue(
                    [weak, id, revision, message, fallback]
                    {
                        if (auto self = weak.get(); self && !self->closed &&
                                                    self->previewId == id &&
                                                    self->previewRevision == revision)
                        {
                            try
                            {
                                if (const auto *entry = self->selected();
                                    entry && !fallback &&
                                    std::any_of(entry->info.tracks.begin(), entry->info.tracks.end(),
                                        [](const auto &track)
                                        {
                                            return track.type == cine::Job::MediaType::Video &&
                                                   track.width > 0 && track.height > 0;
                                        }))
                                {
                                    self->startStreamingPreview(entry->path, id);
                                    return;
                                }
                                const auto detail = message.empty()
                                    ? std::string("The selected source could not be played.")
                                    : to_string(message);
                                const auto *entry = self->selected();
                                self->appendLog(cine::previewFailureHeading(entry ? entry->path : "") +
                                    "\n" + detail);
                                self->rememberPreviewFailure();
                            }
                            catch (...)
                            {
                                self->handlePreviewException();
                            }
                        }
                    });
            });
        player.MediaEnded(
            [weak, dispatcher, id, revision](auto const &, auto const &)
            {
                dispatcher.TryEnqueue(
                    [weak, id, revision]
                    {
                        if (auto self = weak.get(); self && !self->closed &&
                                                    self->previewId == id &&
                                                    self->previewRevision == revision &&
                                                    !self->pendingSeek && !self->seeking)
                        {
                            self->mediaEnded = true;
                            if (auto *entry = self->selected())
                            {
                                entry->cursor = entry->info.duration;
                                self->updatePosition(entry->cursor);
                            }
                            self->updatePlayButton(false);
                        }
                    });
            });
        player.PlaybackSession().SeekCompleted(
            [weak, dispatcher, id, revision](auto const &, auto const &)
            {
                dispatcher.TryEnqueue(
                    [weak, id, revision]
                    {
                        if (auto self = weak.get();
                            self && self->previewId == id && self->previewRevision == revision)
                            self->seeking = false;
                    });
            });
        Preview().SetMediaPlayer(player);
        player.Source(source);
    }
    catch (...)
    {
        if (!closed && previewId == id && previewRevision == revision)
        {
            handlePreviewException();
        }
    }
}

void MainWindow::handlePreviewException()
{
    const auto *source = selected();
    reportException(cine::previewFailureHeading(source ? source->path : "") + "\n");
    rememberPreviewFailure();
}

void MainWindow::rememberPreviewFailure()
{
    const auto id = selectedId;
    closePlayer();
    if (id)
        failedPreviews.insert(id);
    previewId = id;
    showPreviewUnavailable();
    setBusy();
}

void MainWindow::showPreviewUnavailable()
{
    PreviewMessage().Text(to_hstring(cine::ui::tr("Preview unavailable")));
    PreviewMessage().Visibility(Visibility::Visible);
    PreviewLogButton().Visibility(Visibility::Visible);
    PreviewRetryButton().Visibility(Visibility::Visible);
}

void MainWindow::updatePlayButton(bool playing)
{
    const auto icon = playing ? Symbol::Pause : Symbol::Play;
    if (PlayIcon().Symbol() == icon)
        return;
    const auto label = to_hstring(cine::ui::tr(playing ? "Pause" : "Play"));
    PlayIcon().Symbol(icon);
    ToolTipService::SetToolTip(PlayButton(), box_value(label));
    Automation::AutomationProperties::SetName(PlayButton(), label);
}

void MainWindow::updatePosition(double seconds)
{
    updatingTime = true;
    Timeline().Value(seconds);
    const auto *entry = selected();
    PositionLabel().Text(to_hstring(
        cine::timecode(seconds) + " / " + cine::timecode(entry ? entry->info.duration : 0)));
    if (PositionInput().FocusState() == FocusState::Unfocused)
        PositionInput().Text(to_hstring(cine::timecode(seconds)));
    updatingTime = false;
}

void MainWindow::refreshTrim()
{
    auto *entry = selected();
    const double duration = entry ? entry->info.duration : 0;
    updatingTime = true;
    Timeline().Maximum(std::max(0.001, duration));
    UseRange().IsChecked(entry && entry->trimEnabled);
    StartInput().Text(to_hstring(cine::timecode(entry ? entry->trimStart : 0)));
    EndInput().Text(to_hstring(cine::timecode(entry ? entry->trimEnd : 0)));
    const bool available = entry && entry->ready && duration > 0;
    const bool invalid = available && entry->trimEnabled && entry->trimEnd <= entry->trimStart;
    const auto style = Application::Current().Resources().Lookup(
        box_value(hstring(invalid ? L"RangeSummaryErrorText" : L"RangeSummaryText"))).as<Style>();
    RangeSummary().Style(style);
    RangeSummary().Text(
        to_hstring(available && entry->trimEnabled
                       ? (invalid ? cine::ui::tr("Out must be after In.")
                                  : cine::sourceSelectedRangeSummary(entry->trimStart, entry->trimEnd))
                       : available ? cine::sourceDefaultRangeSummary(settings)
                                   : cine::sourceRangeHint(entry != nullptr, entry && entry->loading, available)));
    const auto outIssue = invalid ? RangeSummary().Text() : unbox_value<hstring>(ToolTipService::GetToolTip(EndInput()));
    if (Automation::AutomationProperties::GetHelpText(EndInput()) != outIssue)
        Automation::AutomationProperties::SetHelpText(EndInput(), outIssue);
    updatingTime = false;
    if (entry)
    {
        updateQueueRowMetadata(*entry);
        updateQueueProgress(*entry);
    }
    updatePosition(entry ? entry->cursor : 0);
}

void MainWindow::seek(double seconds)
{
    auto *entry = selected();
    if (!entry || !entry->ready || queue.busy() || !std::isfinite(seconds))
        return;
    entry->cursor = std::clamp(seconds, 0.0, std::max(0.0, entry->info.duration));
    pendingSeek = entry->cursor;
    mediaEnded = false;
    updatePosition(entry->cursor);
}

void MainWindow::OnSeek(Windows::Foundation::IInspectable const &,
    Controls::Primitives::RangeBaseValueChangedEventArgs const &args)
{
    if (!updatingTime)
        seek(args.NewValue());
}

void MainWindow::OnTrimEnabled(Windows::Foundation::IInspectable const &, RoutedEventArgs const &)
{
    if (updatingTime || queue.busy())
        return;
    if (auto *entry = selected())
    {
        entry->trimEnabled = UseRange().IsChecked().Value();
        refreshTrim();
        refreshQueue();
    }
}

void MainWindow::OnTimeChanged(
    Windows::Foundation::IInspectable const &sender, RoutedEventArgs const &)
{
    commitTimeInput(sender.as<TextBox>());
}

bool MainWindow::commitTimeInput(TextBox const &input)
{
    if (updatingTime || queue.busy())
        return true;
    auto *entry = selected();
    if (!entry)
        return true;
    const double previous = input == PositionInput() ? entry->cursor
                          : input == StartInput() ? entry->trimStart : entry->trimEnd;
    if (input.Text() == to_hstring(cine::timecode(previous)))
        return true;
    double seconds;
    if (!cine::parseTimecode(to_string(input.Text()), seconds) || seconds > entry->info.duration)
    {
        const auto field = input == PositionInput() ? "Playhead" : input == StartInput() ? "In" : "Out";
        showError(cine::timecodeInputHint(field, entry->info.duration));
        refreshTrim();
        return false;
    }
    if (input == PositionInput())
        seek(seconds);
    else
    {
        if (input == StartInput())
            entry->trimStart = seconds;
        else
            entry->trimEnd = seconds;
        entry->trimEnabled = true;
        refreshTrim();
        refreshQueue();
    }
    return true;
}
} // namespace winrt::CineEncoder::implementation
