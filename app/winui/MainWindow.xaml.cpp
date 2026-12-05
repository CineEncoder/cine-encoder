// SPDX-License-Identifier: GPL-3.0-or-later
#include "pch.h"
#include "MainWindow.xaml.h"
#if __has_include("MainWindow.g.cpp")
#include "MainWindow.g.cpp"
#endif
#include "core/timecode.h"
#include "about.h"
#include "localization.h"
#include "media_browser.h"
#include "queue_feedback.h"
#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <iomanip>
#include <locale>
#include <sstream>
#include <string_view>
#include <winrt/Microsoft.UI.Input.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Automation.Peers.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Microsoft.Windows.Storage.Pickers.h>
#include <winrt/Windows.Storage.Streams.h>

using namespace winrt;
using namespace Windows::Foundation;
using namespace Windows::Storage;
using namespace Windows::Storage::Pickers;
using namespace Windows::Media::Core;
using namespace Windows::Media::Playback;
using namespace Windows::ApplicationModel::DataTransfer;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
namespace fs = std::filesystem;

namespace winrt::CineEncoder::implementation
{
namespace
{
hstring translate(hstring const &source)
{
    const auto utf8 = to_string(source);
    return to_hstring(cine::ui::tr(utf8.c_str()));
}

bool isQueuePathAction(std::string_view action)
{
    return action == "source-folder" || action == "copy-source-path" ||
           action == "open-output" || action == "show-output" || action == "copy-output-path";
}

std::wstring displayText(std::string_view bytes)
{
    if (bytes.empty())
        return {};
    // FFmpeg can report invalid UTF-8. Replace it for display without changing source data.
    const int length = int(bytes.size());
    const int size = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), length, nullptr, 0);
    std::wstring text(size, L' ');
    MultiByteToWideChar(CP_UTF8, 0, bytes.data(), length, text.data(), size);
    return text;
}

Style themeStyle(const wchar_t *key)
{
    return Application::Current().Resources().Lookup(box_value(key)).as<Style>();
}

FrameworkElement findTemplatePart(DependencyObject const &parent, std::wstring_view name)
{
    using Media::VisualTreeHelper;
    const auto count = VisualTreeHelper::GetChildrenCount(parent);
    for (int i = 0; i < count; ++i)
    {
        auto child = VisualTreeHelper::GetChild(parent, i);
        if (auto element = child.try_as<FrameworkElement>();
            element && std::wstring_view(element.Name()) == name)
            return element;
        if (auto part = findTemplatePart(child, name))
            return part;
    }
    return nullptr;
}

bool isEncodingPass(const cine::QueueEntry &entry)
{
    return entry.state.compare(0, 5, "Pass ") == 0;
}

UIElement queuePoster(const cine::QueueEntry &entry)
{
    if (!entry.poster.pixels.empty())
    {
        const auto &poster = entry.poster;
        Media::Imaging::WriteableBitmap bitmap(poster.width, poster.height);
        auto buffer = bitmap.PixelBuffer();
        auto *bgra = buffer.data();
        for (size_t pixel = 0; pixel < poster.pixels.size() / 3; ++pixel)
        {
            bgra[pixel * 4] = poster.pixels[pixel * 3 + 2];
            bgra[pixel * 4 + 1] = poster.pixels[pixel * 3 + 1];
            bgra[pixel * 4 + 2] = poster.pixels[pixel * 3];
            bgra[pixel * 4 + 3] = 255;
        }
        buffer.Length(uint32_t(poster.pixels.size() / 3 * 4));
        bitmap.Invalidate();
        Controls::Image preview;
        preview.Source(bitmap);
        preview.Height(48);
        preview.Stretch(Media::Stretch::Uniform);
        return preview;
    }
    else
    {
        const bool noVideo = entry.info.sourceVideoFormat == "No video";
        const bool hasAudio = std::any_of(entry.info.tracks.begin(), entry.info.tracks.end(),
            [](const auto &track) { return track.type == cine::Job::MediaType::Audio; });
        SymbolIcon placeholder(noVideo ? (hasAudio ? Symbol::MusicInfo : Symbol::Document)
                                       : Symbol::Video);
        placeholder.Style(themeStyle(L"BrowserFileIcon"));
        placeholder.VerticalAlignment(VerticalAlignment::Center);
        return placeholder;
    }
}

Symbol browserFileSymbol(const fs::path &path)
{
    auto extension = path.extension().native();
    for (auto &character : extension)
        character = wchar_t(std::towlower(character));
    const auto matches = [&](std::initializer_list<std::wstring_view> extensions)
    {
        return std::find(extensions.begin(), extensions.end(), extension) != extensions.end();
    };
    if (matches({L".mp4", L".mkv", L".mov", L".webm", L".avi", L".mxf", L".m4v", L".ts", L".m2ts",
            L".mpg", L".mpeg", L".wmv", L".flv"}))
        return Symbol::Video;
    if (matches({L".wav", L".flac", L".mp3", L".m4a", L".aac", L".opus", L".ogg", L".aiff", L".ac3",
            L".eac3", L".wma"}))
        return Symbol::MusicInfo;
    return Symbol::Document;
}

Grid queueFileLabel(const fs::path &path, Style const &style, const hstring &prefix = {})
{
    Grid label;
    label.HorizontalAlignment(HorizontalAlignment::Left);
    ColumnDefinition stemColumn;
    stemColumn.Width({1, GridUnitType::Star});
    label.ColumnDefinitions().Append(stemColumn);
    ColumnDefinition extensionColumn;
    extensionColumn.Width({0, GridUnitType::Auto});
    label.ColumnDefinitions().Append(extensionColumn);

    const auto filenameStem = to_hstring(path.stem().u8string());
    const std::wstring_view name(filenameStem);
    auto split = name.size() > 24 ? name.size() - 5 : name.size();
    const auto exportSuffix = !prefix.empty() ? name.rfind(L"_encoded") : std::wstring_view::npos;
    const bool keepExportSuffix = name.size() > 24 && exportSuffix != std::wstring_view::npos &&
                                  exportSuffix >= 5 && name.size() - exportSuffix <= 13;
    if (keepExportSuffix)
        split = exportSuffix - 5;
    // Keep a supplementary Unicode character together at the split.
    if (split < name.size() && name[split] >= 0xdc00 && name[split] <= 0xdfff)
        --split;
    TextBlock stem;
    stem.Text(prefix + hstring(name.substr(0, split)));
    stem.Style(style);
    stem.TextTrimming(TextTrimming::CharacterEllipsis);
    label.Children().Append(stem);

    TextBlock extension;
    extension.Text(hstring(name.substr(split)) + to_hstring(path.extension().u8string()));
    extension.Style(style);
    extension.MaxWidth(keepExportSuffix ? 112 : 84);
    extension.TextTrimming(TextTrimming::CharacterEllipsis);
    Grid::SetColumn(extension, 1);
    label.Children().Append(extension);
    TextBlock tooltip;
    tooltip.Text(to_hstring(path.u8string()));
    tooltip.MaxWidth(420);
    tooltip.TextWrapping(TextWrapping::Wrap);
    ToolTipService::SetToolTip(label, tooltip);
    return label;
}

void enable(UIElement const &widget, bool enabled)
{
    if (auto control = widget.try_as<Control>())
        control.IsEnabled(enabled);
    else if (auto panel = widget.try_as<Panel>())
        for (auto child : panel.Children())
            enable(child, enabled);
}
void configureTrackColumns(Grid const &grid)
{
    grid.ColumnSpacing(8);
    for (const auto width : {GridLength{1, GridUnitType::Star},
             GridLength{76, GridUnitType::Pixel}, GridLength{1, GridUnitType::Star},
             GridLength{76, GridUnitType::Pixel}})
    {
        ColumnDefinition column;
        column.Width(width);
        grid.ColumnDefinitions().Append(column);
    }
}
} // namespace

void MainWindow::styleWorkspaceCheckBox(CheckBox const &checkBox)
{
    checkBox.Loaded([](IInspectable const &sender, RoutedEventArgs const &)
        {
            const auto control = sender.as<CheckBox>();
            control.ApplyTemplate();
            if (const auto caption = findTemplatePart(control, L"ContentPresenter"))
                caption.VerticalAlignment(VerticalAlignment::Center);
            const auto rectangle = findTemplatePart(control, L"NormalRectangle");
            if (const auto mark = rectangle ? rectangle.Parent().try_as<Grid>() : nullptr)
            {
                mark.VerticalAlignment(VerticalAlignment::Center);
                Media::CompositeTransform scale;
                scale.ScaleX(0.7);
                scale.ScaleY(0.7);
                if (!control.Content())
                    scale.TranslateX(4);
                mark.RenderTransformOrigin({0.5f, 0.5f});
                mark.RenderTransform(scale);
            }
        });
}

void MainWindow::styleSingleLineInput(Control const &input, bool compact)
{
    ResourceDictionary resources;
    resources.Source(Uri(L"ms-appx:///WorkspaceInputResources.xaml"));
    input.Resources().MergedDictionaries().Append(resources);
    input.Loaded([compact](IInspectable const &sender, RoutedEventArgs const &)
        {
            auto editor = sender.as<Control>();
            if (editor.try_as<NumberBox>())
            {
                editor = findTemplatePart(editor, L"InputBox").try_as<TextBox>();
                if (!editor)
                    return;
                editor.ApplyTemplate();
            }
            // The native border has its own 32 DIP minimum. Let compact rows
            // use the editor's minimum without limiting growth for larger text.
            if (compact)
                if (auto border = findTemplatePart(editor, L"BorderElement"))
                    border.MinHeight(editor.MinHeight());
            // The SDK's TextBox and NumberBox templates do not bind these parts'
            // vertical alignment. Center the native parts without replacing them.
            for (const auto name : {L"ContentElement", L"PlaceholderTextContentPresenter"})
                if (auto part = findTemplatePart(editor, name))
                    part.VerticalAlignment(VerticalAlignment::Center);
        });
}

MainWindow::MainWindow(bool smoke)
    : smokeTest(smoke)
{
    if (smokeTest)
    {
        smokeInteractive = GetEnvironmentVariableW(L"CINE_WINUI_CHECK_INTERACTION", nullptr, 0) > 0;
        wchar_t batchCheck[24]{};
        const auto batchLength = GetEnvironmentVariableW(
            L"CINE_WINUI_CHECK_BATCH", batchCheck, DWORD(std::size(batchCheck)));
        smokeBatch = batchLength > 0;
        smokeStopBatch = batchLength < std::size(batchCheck) &&
                         std::wstring_view(batchCheck) == L"stop";
        smokeBatchFailure = batchLength < std::size(batchCheck) &&
                            std::wstring_view(batchCheck) == L"failure";
        smokeRemoveUnreadable = batchLength < std::size(batchCheck) &&
                                std::wstring_view(batchCheck) == L"recovery";
        smokeRemoveFirstFromMenu = batchLength < std::size(batchCheck) &&
                                   std::wstring_view(batchCheck) == L"remove-first-menu";
        smokeRemoveAfterPreview = batchLength < std::size(batchCheck) &&
                                  std::wstring_view(batchCheck) == L"remove-after-preview";
        smokeRemoveFirst = smokeRemoveFirstFromMenu || (batchLength < std::size(batchCheck) &&
                           std::wstring_view(batchCheck) == L"remove-first");
        smokeExternalTracks = batchLength < std::size(batchCheck) &&
                              std::wstring_view(batchCheck) == L"external";
        wchar_t previewCheck[24]{};
        const auto length = GetEnvironmentVariableW(
            L"CINE_WINUI_CHECK_FALLBACK", previewCheck, DWORD(std::size(previewCheck)));
        smokePlayback = length > 0 || smokeRemoveAfterPreview;
        smokePreviewUnavailable = length < std::size(previewCheck) &&
                                  std::wstring_view(previewCheck) == L"unavailable";
    }
    InitializeComponent();
    using Microsoft::UI::Input::InputSystemCursor;
    using Microsoft::UI::Input::InputSystemCursorShape;
    for (const auto &divider : {BrowserDivider(), SettingsDivider()})
        divider.as<IUIElementProtected>().ProtectedCursor(InputSystemCursor::Create(InputSystemCursorShape::SizeWestEast));
    for (const auto &divider : {QueueDivider(), BrowserSplitDivider()})
        divider.as<IUIElementProtected>().ProtectedCursor(InputSystemCursor::Create(InputSystemCursorShape::SizeNorthSouth));
    Input::KeyboardAccelerator settingsShortcut;
    settingsShortcut.Key(static_cast<Windows::System::VirtualKey>(VK_OEM_COMMA));
    settingsShortcut.Modifiers(Windows::System::VirtualKeyModifiers::Control);
    AppSettingsMenuItem().KeyboardAccelerators().Append(settingsShortcut);
    AppSettingsMenuItem().KeyboardAcceleratorTextOverride(L"Ctrl+,");
    for (const auto &menu : MainMenu().Items())
    {
        menu.Title(translate(menu.Title()));
        for (const auto &item : menu.Items())
        {
            if (const auto command = item.try_as<MenuFlyoutItem>())
                command.Text(translate(command.Text()));
            else if (const auto toggle = item.try_as<ToggleMenuFlyoutItem>())
                toggle.Text(translate(toggle.Text()));
        }
    }
    configureTrackColumns(TrackColumnHeaders());
    ToolTipService::SetToolTip(RemoveCompletedMenuItem(),
        box_value(translate(unbox_value<hstring>(ToolTipService::GetToolTip(RemoveCompletedMenuItem())))));
    OutputDirectory().PlaceholderText(translate(OutputDirectory().PlaceholderText()));
    Automation::AutomationProperties::SetName(OutputDirectory(), translate(L"Output folder"));
    Automation::AutomationProperties::SetName(QueueList(), translate(L"Encoding queue"));
    for (const auto &child : QueueEmpty().Children())
    {
        if (const auto label = child.try_as<TextBlock>())
            label.Text(translate(label.Text()));
        else if (const auto button = child.try_as<Button>())
        {
            button.Content(box_value(translate(unbox_value<hstring>(button.Content()))));
            ToolTipService::SetToolTip(button, box_value(translate(L"Add files (Ctrl+O)")));
            Automation::AutomationProperties::SetName(button, translate(L"Add source files"));
        }
    }
    for (const auto &button : {QueueAddButton(), StopButton(), PauseButton(), StartButton(), BrowseOutputButton()})
        button.Content(box_value(translate(unbox_value<hstring>(button.Content()))));
    for (const auto &button : {QueueAddButton(), RemoveButton(), MoveUpButton(), MoveDownButton(),
             StopButton(), StartButton(), ResetOutputFolderButton(), BrowseOutputButton()})
    {
        ToolTipService::SetToolTip(button,
            box_value(translate(unbox_value<hstring>(ToolTipService::GetToolTip(button)))));
        const auto name = Automation::AutomationProperties::GetName(button);
        if (!name.empty())
            Automation::AutomationProperties::SetName(button, translate(name));
    }
    for (const auto &text : {PlayheadLabel(), RangeInLabel(), RangeOutLabel(), SourceRangeHint(),
             AddTracksButton().Content().as<TextBlock>(), SourceFolderButton().Content().as<TextBlock>(),
             UseRange().Content().as<TextBlock>()})
        text.Text(translate(text.Text()));
    for (const auto &header : TrackColumnHeaders().Children())
        if (const auto text = header.try_as<TextBlock>())
            text.Text(translate(text.Text()));
    for (const auto &button : {ResetRangeButton(), MarkInButton(), MarkOutButton(), TrackExportSettingsButton(),
             CopyLogButton(), LatestLogButton(), PreviewRetryButton(), PreviewLogButton(), QueueStartTrackAction()})
        button.Content(box_value(translate(unbox_value<hstring>(button.Content()))));
    for (const auto &button : {ResetRangeButton(), MarkInButton(), MarkOutButton(), CopySourcePathButton()})
        ToolTipService::SetToolTip(button,
            box_value(translate(unbox_value<hstring>(ToolTipService::GetToolTip(button)))));
    for (const auto &element : {PositionInput().as<FrameworkElement>(), StartInput().as<FrameworkElement>(),
             EndInput().as<FrameworkElement>(), UseRange().as<FrameworkElement>(),
             CopySourcePathButton().as<FrameworkElement>(), LatestLogButton().as<FrameworkElement>(),
             LogText().as<FrameworkElement>()})
        Automation::AutomationProperties::SetName(element, translate(Automation::AutomationProperties::GetName(element)));
    LogText().PlaceholderText(translate(LogText().PlaceholderText()));
    const auto timecodeHelp = translate(L"HH:MM:SS.mmm, MM:SS.mmm or seconds");
    for (const auto &input : {PositionInput(), StartInput(), EndInput()})
    {
        ToolTipService::SetToolTip(input, box_value(timecodeHelp));
        Automation::AutomationProperties::SetHelpText(input, timecodeHelp);
    }
    PreviewMessage().Text(translate(PreviewMessage().Text()));
    BrowserCount().Text(translate(BrowserCount().Text()));
    BrowserPath().PlaceholderText(translate(BrowserPath().PlaceholderText()));
    BrowserPathInstructions().Text(translate(BrowserPathInstructions().Text()));
    BrowserAllFilesButton().Content(box_value(translate(unbox_value<hstring>(BrowserAllFilesButton().Content()))));
    for (const auto &button : {BrowserOpenFolderButton(), BrowserRefreshButton(), BrowserUpButton(),
             BrowserChooseFolderButton(), BrowserAllFilesButton()})
    {
        const auto tooltip = unbox_value<hstring>(ToolTipService::GetToolTip(button));
        ToolTipService::SetToolTip(button, box_value(translate(tooltip)));
        const auto name = Automation::AutomationProperties::GetName(button);
        if (!name.empty())
            Automation::AutomationProperties::SetName(button, translate(name));
    }
    Automation::AutomationProperties::SetName(BrowserPath(), translate(Automation::AutomationProperties::GetName(BrowserPath())));
    Automation::AutomationProperties::SetName(MediaBrowserList(), translate(Automation::AutomationProperties::GetName(MediaBrowserList())));
    Automation::AutomationProperties::SetHelpText(MediaBrowserList(), translate(Automation::AutomationProperties::GetHelpText(MediaBrowserList())));
    PresetSearch().PlaceholderText(translate(PresetSearch().PlaceholderText()));
    Automation::AutomationProperties::SetName(PresetSearch(), PresetSearch().PlaceholderText());
    Automation::AutomationProperties::SetName(PresetTree(), translate(Automation::AutomationProperties::GetName(PresetTree())));
    PresetNoResults().Text(translate(PresetNoResults().Text()));
    ClearPresetSearchButton().Content(box_value(translate(L"Clear search")));
    for (const auto &button : {SavePresetButton(), DeletePresetButton()})
    {
        Automation::AutomationProperties::SetName(button, translate(Automation::AutomationProperties::GetName(button)));
        ToolTipService::SetToolTip(button, box_value(translate(unbox_value<hstring>(ToolTipService::GetToolTip(button)))));
    }
    Automation::AutomationProperties::SetName(PresetTransferButton(), translate(L"Preset file actions"));
    ToolTipService::SetToolTip(PresetTransferButton(), box_value(translate(L"Import or export a user preset")));
    for (const auto &item : PresetTransferButton().Flyout().as<MenuFlyout>().Items())
        if (const auto command = item.try_as<MenuFlyoutItem>())
            command.Text(translate(command.Text()));
    for (const auto &title : {MediaBrowserTitle(), PresetBrowserTitle(), OutputFolderTitle(), ExportSettingsTitle()})
        title.Text(translate(title.Text()));
    for (const auto &control : {SettingCategory().as<FrameworkElement>(), BrowserDivider().as<FrameworkElement>(),
             QueueDivider().as<FrameworkElement>(), SettingsDivider().as<FrameworkElement>(),
             BrowserSplitDivider().as<FrameworkElement>()})
        Automation::AutomationProperties::SetName(control, translate(Automation::AutomationProperties::GetName(control)));
    for (const auto &item : CompactNavigation().Children())
        if (const auto button = item.try_as<RadioButton>())
            button.Content(box_value(translate(unbox_value<hstring>(button.Content()))));
    for (const auto &item : EditorTabs().TabItems())
        if (const auto tab = item.try_as<TabViewItem>())
            tab.Header(box_value(translate(unbox_value<hstring>(tab.Header()))));
    for (const auto &item : PlaybackControls().Children())
        if (const auto button = item.try_as<Button>(); button && button != MuteButton())
        {
            const auto name = translate(Automation::AutomationProperties::GetName(button));
            Automation::AutomationProperties::SetName(button, name);
            ToolTipService::SetToolTip(button, box_value(name));
        }
    MuteButton().Content(box_value(translate(L"Mute")));
    Automation::AutomationProperties::SetName(Timeline(), translate(L"Preview timeline"));
    for (const auto &input : {BrowserPath(), PresetSearch(), OutputDirectory(), PositionInput(), StartInput(), EndInput()})
        styleSingleLineInput(input, true);
    ExtendsContentIntoTitleBar(true);
    SetTitleBar(AppTitleBar());
    if (Microsoft::UI::Windowing::AppWindowTitleBar::IsCustomizationSupported())
        AppWindow().TitleBar().PreferredTheme(
            Microsoft::UI::Windowing::TitleBarTheme::UseDefaultAppMode);
    check_hresult(m_inner.as<IWindowNative>()->get_WindowHandle(&hwnd));
    const double scale = double(GetDpiForWindow(hwnd)) / 96;
    MONITORINFO monitor{sizeof(MONITORINFO)};
    if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor))
    {
        const int width = std::min(
            int(1440 * scale), int(monitor.rcWork.right - monitor.rcWork.left - 24 * scale));
        const int height = std::min(
            int(900 * scale), int(monitor.rcWork.bottom - monitor.rcWork.top - 24 * scale));
        AppWindow().Resize({width, height});
        AppWindow().Move(
            {monitor.rcWork.left + (monitor.rcWork.right - monitor.rcWork.left - width) / 2,
                monitor.rcWork.top + (monitor.rcWork.bottom - monitor.rcWork.top - height) / 2});
    }
    else
        AppWindow().Resize({int(1440 * scale), int(900 * scale)});
    wchar_t module[32768];
    if (GetModuleFileNameW(nullptr, module, DWORD(std::size(module))))
    {
        auto icon = fs::path(module).parent_path() / L"cine-encoder.ico";
        if (fs::exists(icon))
            AppWindow().SetIcon(icon.wstring());
    }
    if (!smokeTest)
        try
        {
            PWSTR folder = nullptr;
            check_hresult(
                SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &folder));
            configDirectory = fs::path(folder) / L"CineEncoder" / L"WinUI";
            CoTaskMemFree(folder);
            workspace.load((configDirectory / L"settings.xml").u8string(), settings);
            settings.outputNaming.load((configDirectory / L"output-naming.xml").u8string());
        }
        catch (...)
        {
            reportException("Configuration: ");
        }
    workspace.selectDefaultPreset(settings);
    styleWorkspaceCheckBox(UseRange());
    buildSettings();
    writeSettings();
    refreshPresets();
    fs::path mediaFolder = fs::current_path();
    for (const auto &id : {FOLDERID_Profile, FOLDERID_Videos})
    {
        PWSTR folder = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &folder)))
        {
            std::error_code ignored;
            if (fs::is_directory(fs::path(folder), ignored))
                mediaFolder = fs::path(folder);
            CoTaskMemFree(folder);
        }
    }
    refreshMediaBrowser(workspace.mediaFolder(mediaFolder));
    auto weak = get_weak();
    AppWindow().Changed(
        [weak](auto const &, auto const &)
        {
            if (auto self = weak.get(); self && !self->closed)
                try
                {
                    self->rememberWindowGeometry();
                }
                catch (...)
                {
                    self->reportException();
                }
        });
    timer = DispatcherQueue().CreateTimer();
    timer.Interval(std::chrono::milliseconds(50));
    timer.Tick(
        [weak](auto const &, auto const &)
        {
            if (auto self = weak.get())
                self->tick();
        });
    timer.Start();
    AppWindow().Closing(
        [weak](auto const &, Microsoft::UI::Windowing::AppWindowClosingEventArgs const &args)
        {
            if (auto self = weak.get())
            {
                if (self->allowClose)
                    return;
                if (self->dialogOpen || self->pickerOpen)
                {
                    args.Cancel(true);
                    return;
                }
                if (self->queue.busy())
                {
                    args.Cancel(true);
                    self->confirmClose();
                }
                else
                    self->savePreferences();
            }
        });
    Closed(
        [weak](auto const &, auto const &)
        {
            if (auto self = weak.get())
            {
                self->closed = true;
                self->timer.Stop();
                self->closePlayer();
                self->queue.stop();
            }
        });
    setBusy();
    restoreWindowGeometry();
}

MainWindow::~MainWindow()
{
    closed = true;
    try
    {
        if (timer)
            timer.Stop();
        closePlayer();
    }
    catch (hresult_error const &)
    {
    }
}

void MainWindow::appendLog(const std::string &message)
{
    if (message.empty())
        return;
    const auto view = LogText();
    const int selectionStart = view.SelectionStart();
    const int selectionLength = view.SelectionLength();
    const auto scroll = LogScroll();
    const double readingOffset = scroll.VerticalOffset();
    const bool logVisible = EditorTabs().SelectedIndex() == 3;
    const bool follow = logVisible && !selectionLength &&
                        readingOffset >= scroll.ScrollableHeight() - 1;

    logText += message;
    if (message.back() != '\n')
        logText += '\n';
    size_t removed = 0;
    if (logText.size() > 256 * 1024)
    {
        const size_t cutoff = logText.size() - 128 * 1024;
        const size_t newline = logText.find('\n', cutoff);
        removed = newline != std::string::npos && newline - cutoff < 4096 ? newline + 1 : cutoff;
        while (removed < logText.size() && (static_cast<unsigned char>(logText[removed]) & 0xc0) == 0x80)
            ++removed;
        logText.erase(0, removed);
    }
    view.Text(displayText(logText));
    CopyLogButton().IsEnabled(true);
    LatestLogButton().IsEnabled(true);
    if (!LogCopyStatus().Text().empty())
        LogCopyStatus().Text(L"");
    if (!removed && selectionLength)
        view.Select(selectionStart, selectionLength);
    if (logVisible && (follow || !removed))
    {
        scroll.UpdateLayout();
        const double offset = follow ? scroll.ScrollableHeight() : readingOffset;
        if (std::abs(scroll.VerticalOffset() - offset) > 0.5)
            scroll.ChangeView(nullptr, offset, nullptr, true);
    }
}

void MainWindow::showError(const std::string &message)
{
    appendLog(message);
    displayError(message, false, message);
}

void MainWindow::displayError(const std::string &message, bool batchFailure, std::string_view logEntry)
{
    noticeLogHeading = displayText(logEntry.substr(0, logEntry.find_first_of("\r\n")));
    const auto action = Notice().ActionButton().as<Button>();
    action.Content(box_value(translate(batchFailure ? L"Review failures" : L"View log")));
    action.Tag(box_value(batchFailure ? L"review-failures" : L"notice-log"));
    Notice().Message(displayText(cine::ui::tr(message.c_str())));
    Notice().IsOpen(true);
    Notice().ApplyTemplate();
    if (const auto label = findTemplatePart(Notice(), L"Message").try_as<TextBlock>())
    {
        label.TextWrapping(TextWrapping::Wrap);
        label.MaxLines(3);
        label.TextTrimming(TextTrimming::CharacterEllipsis);
        ToolTipService::SetToolTip(label, box_value(Notice().Message()));
    }
}

void MainWindow::reportException(const std::string &context)
{
    try
    {
        throw;
    }
    catch (hresult_error const &error)
    {
        showError(context + to_string(error.message()));
    }
    catch (std::exception const &error)
    {
        showError(context + cine::queueStartErrorText(error.what()));
    }
    catch (...)
    {
        showError("An unexpected operation failed");
    }
}

void MainWindow::OpenFiles(std::vector<std::string> paths)
{
    if (!queue.busy())
    {
        AddFiles(paths);
        return;
    }
    filesOpenedDuringBatch.insert(filesOpenedDuringBatch.end(),
        std::make_move_iterator(paths.begin()), std::make_move_iterator(paths.end()));
    updateActiveQueueStatus();
}

void MainWindow::AddFiles(const std::vector<std::string> &paths, bool focusQueue, std::size_t skipped)
{
    try
    {
        transientStatus.clear();
        const auto previousCount = queue.entries().size();
        const auto duplicates = queue.addFiles(paths);
        const auto added = queue.entries().size() - previousCount;
        refreshQueue(focusQueue && added != 0);
        showTransientStatus(cine::sourceAddSummary(added, duplicates, paths.size() - added - duplicates, skipped),
            L"QueueImport");
    }
    catch (...)
    {
        reportException();
    }
}

void MainWindow::showTransientStatus(std::string message, hstring const &activity)
{
    if (message.empty())
        return;
    transientStatus = std::move(message);
    transientStatusUntil = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    const auto text = to_hstring(transientStatus);
    StatusLabel().Text(text);
    if (StatusLabel().XamlRoot())
    {
        using namespace Automation::Peers;
        if (const auto peer = FrameworkElementAutomationPeer::CreatePeerForElement(StatusLabel()))
            peer.RaiseNotificationEvent(AutomationNotificationKind::Other,
                AutomationNotificationProcessing::MostRecent, text, activity);
    }
}

ScrollViewer MainWindow::queueScrollViewer()
{
    const auto findScroll = [](auto &&find, DependencyObject const &element) -> ScrollViewer
    {
        if (const auto scroll = element.try_as<ScrollViewer>())
            return scroll;
        const auto count = Media::VisualTreeHelper::GetChildrenCount(element);
        for (int i = 0; i < count; ++i)
            if (const auto scroll = find(find, Media::VisualTreeHelper::GetChild(element, i)))
                return scroll;
        return nullptr;
    };
    return findScroll(findScroll, QueueList());
}

void MainWindow::refreshQueue(bool focusQueue)
{
    const int previousRow = QueueList().SelectedIndex();
    bool restoreFocus = false;
    if (const auto root = Root().XamlRoot())
    {
        const auto focused = Input::FocusManager::GetFocusedElement(root);
        const auto row = focused.try_as<ListViewItem>();
        restoreFocus = focused == QueueList() || (row && QueueList().IndexFromContainer(row) >= 0);
    }
    const auto readingScroll = !focusQueue && !restoreFocus ? queueScrollViewer() : nullptr;
    const double readingOffset = readingScroll ? readingScroll.VerticalOffset() : 0;
    refreshing = true;
    const auto rows = QueueList().Items();
    const auto &entries = queue.entries();
    for (auto failure = failedPreviews.begin(); failure != failedPreviews.end();)
        if (!queue.find(*failure))
            failure = failedPreviews.erase(failure);
        else
            ++failure;
    auto reusableRows = rows.Size();
    bool preserveRows = reusableRows <= entries.size();
    for (uint32_t i = 0; preserveRows && i < reusableRows; ++i)
    {
        const auto &entry = entries[i];
        const auto row = rows.GetAt(i).as<ListViewItem>();
        preserveRows = unbox_value<unsigned>(row.Tag()) == entry->id;
    }
    if (!preserveRows)
    {
        rows.Clear();
        queueRows.clear();
        reusableRows = 0;
    }
    int select = -1, index = 0;
    const auto sourceFolders = cine::queueSourceFolders(entries);
    const auto destinations = cine::queueDestinations(entries, settings, queue.busy(),
        [](const auto &entry) { return entry.complete; });
    for (const auto &entry : entries)
    {
        if (entry->id == selectedId)
            select = index;
        ++index;
        const auto folder = sourceFolders.find(entry->id);
        const auto sourceFolder = folder == sourceFolders.end() ? std::string{} : folder->second;
        const auto &destination = destinations.at(entry->id);
        const bool retainedOutput = cine::hasRetainedOutput(*entry);
        const bool showDestination = entry->ready || cine::hasOutputFile(*entry, entry->complete);
        const auto updateDestinationTooltip = [&](const ListViewItem &item)
        {
            const auto text = to_hstring(entry->path + (showDestination ? std::string("\n") +
                cine::queueOutputPathLabel(*entry, entry->complete) + destination.u8string() : ""));
            if (const auto existing = ToolTipService::GetToolTip(item).try_as<TextBlock>())
            {
                if (existing.Text() != text)
                    existing.Text(text);
                return;
            }
            TextBlock tooltip;
            tooltip.MaxWidth(420);
            tooltip.TextWrapping(TextWrapping::Wrap);
            tooltip.Text(text);
            ToolTipService::SetToolTip(item, tooltip);
        };
        if (uint32_t(index) <= reusableRows)
        {
            auto &row = queueRows.at(entry->id);
            if (row.sourceReady != entry->ready)
            {
                row.item.Content().as<Grid>().Children().SetAt(0, queuePoster(*entry));
                row.sourceReady = entry->ready;
            }
            if (row.destination != destination || row.retainedOutput != retainedOutput)
            {
                row.details.Children().SetAt(2, queueFileLabel(destination, themeStyle(L"QueueOutputText"),
                    retainedOutput ? L"Kept: " : L"→  "));
                row.destination = destination;
                row.retainedOutput = retainedOutput;
            }
            row.details.Children().GetAt(2).as<UIElement>().Visibility(
                showDestination ? Visibility::Visible : Visibility::Collapsed);
            updateDestinationTooltip(row.item);
            row.sourceFolder = sourceFolder;
            updateQueueRowMetadata(*entry);
            updateQueueProgress(*entry);
            continue;
        }
        ListViewItem row;
        row.Style(themeStyle(L"QueueRow"));
        row.Tag(box_value(entry->id));
        row.HorizontalContentAlignment(HorizontalAlignment::Stretch);
        Grid panel;
        panel.Padding({10, 8, 10, 8});
        panel.ColumnSpacing(12);
        ColumnDefinition previewColumn;
        previewColumn.Width({64, GridUnitType::Pixel});
        panel.ColumnDefinitions().Append(previewColumn);
        panel.ColumnDefinitions().Append(ColumnDefinition());

        panel.Children().Append(queuePoster(*entry));
        ColumnDefinition statusColumn;
        statusColumn.Width({118, GridUnitType::Pixel});
        panel.ColumnDefinitions().Append(statusColumn);

        StackPanel details;
        details.Spacing(3);
        const auto source = fs::u8path(entry->path);
        details.Children().Append(queueFileLabel(source, themeStyle(L"QueueSourceText")));

        TextBlock format;
        format.Style(themeStyle(L"ColumnTitle"));
        format.TextTrimming(TextTrimming::CharacterEllipsis);
        details.Children().Append(format);
        const auto destinationLabel = queueFileLabel(destination, themeStyle(L"QueueOutputText"),
            retainedOutput ? L"Kept: " : L"→  ");
        destinationLabel.Visibility(showDestination ? Visibility::Visible : Visibility::Collapsed);
        details.Children().Append(destinationLabel);
        Grid::SetColumn(details, 1);
        panel.Children().Append(details);
        TextBlock state;
        state.FontSize(11);
        state.TextTrimming(TextTrimming::CharacterEllipsis);
        state.VerticalAlignment(VerticalAlignment::Center);
        ProgressBar progress;
        progress.Minimum(0);
        progress.Maximum(100);
        progress.MinHeight(4);
        Automation::AutomationProperties::SetName(progress, L"Encoding progress");
        TextBlock eta;
        eta.Style(themeStyle(L"ColumnTitle"));
        eta.TextWrapping(TextWrapping::WrapWholeWords);
        eta.Visibility(Visibility::Collapsed);
        StackPanel progressCell;
        progressCell.Spacing(4);
        progressCell.VerticalAlignment(VerticalAlignment::Center);
        progressCell.Children().Append(state);
        progressCell.Children().Append(progress);
        progressCell.Children().Append(eta);
        Grid::SetColumn(progressCell, 2);
        panel.Children().Append(progressCell);
        queueRows.emplace(entry->id, QueueRowControls{row, progress, state, format, eta,
            details, destination, retainedOutput, entry->ready, sourceFolder});
        updateQueueRowMetadata(*entry);
        updateDestinationTooltip(row);
        MenuFlyout actions;
        auto addAction = [&](const wchar_t *title, const wchar_t *action)
        {
            MenuFlyoutItem item;
            item.Text(translate(title));
            item.Tag(box_value(hstring(action)));
            item.Click([weak = get_weak(), id = entry->id](auto const &sender, auto const &args)
                {
                    const auto command = sender.template as<MenuFlyoutItem>();
                    const auto action = to_string(unbox_value<hstring>(command.Tag()));
                    const auto invoke = [weak, id, command, args, action]
                    {
                        auto self = weak.get();
                        if (!self || self->closed || (self->queue.busy() && !isQueuePathAction(action)))
                            return;
                        for (auto const &candidate : self->QueueList().Items())
                        {
                            if (unbox_value<unsigned>(candidate.as<ListViewItem>().Tag()) != id)
                                continue;
                            self->QueueList().SelectedItem(candidate);
                            self->OnAction(command, args);
                            break;
                        }
                    };
                    // Removing the anchor from inside the menu's click event leaves XAML
                    // finishing that event against a row that no longer exists.
                    if (action == "remove")
                    {
                        if (auto self = weak.get())
                            self->QueueList().DispatcherQueue().TryEnqueue(invoke);
                    }
                    else
                        invoke();
                });
            actions.Items().Append(item);
        };
        addAction(L"Open source folder", L"source-folder");
        addAction(L"Copy source path", L"copy-source-path");
        addAction(L"Open output file", L"open-output");
        addAction(L"Show output in folder", L"show-output");
        addAction(L"Copy output path", L"copy-output-path");
        addAction(L"Edit source tracks", L"source-tracks");
        addAction(L"Edit source range", L"source-range");
        addAction(L"Export settings", L"settings");
        addAction(L"Rate control settings", L"rate-control-settings");
        addAction(L"Size & filters settings", L"size-filters-settings");
        addAction(L"Audio & subtitles settings", L"audio-subtitles-settings");
        addAction(L"View queue log", L"job-log");
        addAction(L"Remove source", L"remove");
        actions.Opening([weak = get_weak(), id = entry->id](auto const &sender, auto const &)
            {
                if (auto self = weak.get())
                {
                    const auto *job = self->queue.find(id);
                    const bool retained = job && cine::hasRetainedOutput(*job);
                    for (auto const &item : sender.as<MenuFlyout>().Items())
                    {
                        const auto action = unbox_value<hstring>(item.Tag());
                        bool available = job && (!self->queue.busy() || isQueuePathAction(to_string(action)));
                        const bool hasOutput = job && cine::hasOutputFile(*job, job->complete);
                        if (action == L"open-output" || action == L"show-output")
                        {
                            item.as<MenuFlyoutItem>().Text(translate(action == L"open-output"
                                ? (retained ? L"Open recovered file" : L"Open output file")
                                : (retained ? L"Show recovered file in folder" : L"Show output in folder")));
                            available = available && hasOutput;
                        }
                        if (action == L"copy-output-path")
                        {
                            if (job)
                                item.as<MenuFlyoutItem>().Text(to_hstring(cine::queueCopyOutputLabel(*job, job->complete)));
                            available = available && (hasOutput || (!self->queue.busy() && job->ready));
                        }
                        if (available && action == L"source-tracks")
                            available = job->ready;
                        if (available && action == L"source-range")
                            available = job->ready && job->info.duration > 0;
                        if (available && action == L"job-log")
                            available = cine::queueEntryHasError(job->state);
                        item.IsEnabled(available);
                    }
                }
            });
        row.ContextFlyout(actions);
        row.Content(panel);
        QueueList().Items().Append(row);
        updateQueueProgress(*entry);
    }
    if (select < 0 && index)
        select = std::clamp(previousRow, 0, index - 1);
    QueueList().SelectedIndex(select);
    refreshing = false;
    QueueHeading().Text(to_hstring(cine::queueHeadingText(queue.entries(),
        [](const auto &entry) { return entry.complete; })));
    QueueEmpty().Visibility(index ? Visibility::Collapsed : Visibility::Visible);
    OnSelectionChanged(nullptr, nullptr);
    if ((!preserveRows && restoreFocus) || (focusQueue && index > 0))
        focusQueueSelection();
    else if (!preserveRows && readingScroll && readingOffset > 0)
    {
        QueueList().UpdateLayout();
        readingScroll.ChangeView(nullptr, std::min(readingOffset, readingScroll.ScrollableHeight()),
            nullptr, true);
    }
}

void MainWindow::focusQueueSelection(FocusState state)
{
    const auto list = QueueList();
    if (const auto row = list.SelectedItem().try_as<ListViewItem>())
    {
        list.ScrollIntoView(row);
        list.UpdateLayout();
        if (!row.Focus(state))
            list.Focus(state);
    }
    else
        QueueAddButton().Focus(state);
}

void MainWindow::scrollToSelectedPreset()
{
    const auto tree = PresetTree();
    const auto node = tree.SelectedNode();
    if (!node)
        return;
    tree.UpdateLayout();
    if (const auto list = findTemplatePart(tree, L"ListControl").try_as<ListView>())
    {
        if (const auto row = tree.ContainerFromNode(node).try_as<FrameworkElement>())
        {
            const auto top = row.TransformToVisual(list).TransformPoint({0, 0}).Y;
            if (row.ActualHeight() > 0 && top >= 0 && top + row.ActualHeight() <= list.ActualHeight())
                return;
        }
        uint32_t index = 0;
        if (list.Items().IndexOf(node, index))
            list.ScrollIntoView(node, ScrollIntoViewAlignment::Leading);
    }
}

void MainWindow::updateQueueRowMetadata(const cine::QueueEntry &entry)
{
    const auto found = queueRows.find(entry.id);
    if (found == queueRows.end())
        return;
    const auto &label = found->second.metadata;
    const auto &sourceFolder = found->second.sourceFolder;
    auto text = cine::queueSourceFormat(entry.info);
    const auto accessibleName = to_hstring(fs::u8path(entry.path).filename().u8string() +
        (sourceFolder.empty() ? "" : ", " + sourceFolder) +
        (entry.ready && text != entry.info.sourceVideoFormat ? ", " + text : ""));
    const auto &row = found->second.item;
    if (Automation::AutomationProperties::GetName(row) != accessibleName)
        Automation::AutomationProperties::SetName(row, accessibleName);
    if (entry.ready && entry.info.duration > 0)
        text += (text.empty() ? "" : " · ") + cine::timecode(entry.info.duration);
    std::string tooltip = text;
    if (entry.trimEnabled)
    {
        text = cine::queueRangeSummary(entry.trimStart, entry.trimEnd) + " · " + text;
        tooltip = cine::queueRangeDetails(entry.trimStart, entry.trimEnd) + "\n" + tooltip;
    }
    if (!sourceFolder.empty())
    {
        text = sourceFolder + (text.empty() ? "" : " · " + text);
        tooltip = fs::u8path(entry.path).parent_path().u8string() + (tooltip.empty() ? "" : "\n" + tooltip);
    }
    label.Text(to_hstring(text));
    label.Visibility(text.empty() ? Visibility::Collapsed : Visibility::Visible);
    ToolTipService::SetToolTip(label, box_value(to_hstring(tooltip)));
}

void MainWindow::updateQueueProgress(const cine::QueueEntry &entry)
{
    const auto found = queueRows.find(entry.id);
    if (found == queueRows.end())
        return;
    const auto &bar = found->second.progress;
    const auto &label = found->second.state;
    const bool active = queue.activeId() == entry.id;
    const bool invalidRange = !queue.busy() && !entry.complete && entry.ready && entry.trimEnabled &&
                              entry.trimEnd <= entry.trimStart;
    const bool noOutput = !queue.busy() && !entry.complete && entry.ready && !entry.loading &&
                          !cine::hasEnabledOutputTrack(entry, settings);
    const bool needsVideo = !queue.busy() && !entry.complete && entry.ready && !entry.loading &&
                            cine::needsVideoForTwoPass(entry, settings);
    const bool canEnableVideo = needsVideo && cine::canEnableVideoForTwoPass(entry, settings);
    const bool validateTracks = !queue.busy() && !entry.complete && entry.ready && !entry.loading;
    const bool invalidCrop = validateTracks && cine::hasInvalidCrop(entry, settings);
    const auto audioIssue = validateTracks ? cine::audioContainerHint(entry, settings) : std::string{};
    const auto subtitleIssue = validateTracks ? cine::subtitleContainerHint(entry, settings) : std::string{};
    const auto progress = cine::queueDisplayProgress(entry.state, entry.progress);
    bar.Visibility(active || progress > 0 ? Visibility::Visible : Visibility::Collapsed);
    bar.Value(progress * 100);
    std::string state = active && queue.stopping() ? "Stopping…"
                        : active && queue.paused() ? "Paused"
                        : invalidRange            ? "Invalid range"
                        : invalidCrop             ? "Invalid crop"
                        : noOutput                ? "No output tracks"
                        : needsVideo              ? (canEnableVideo ? "Video track needed" : "Check two-pass")
                        : !audioIssue.empty()     ? "Check audio"
                        : !subtitleIssue.empty()  ? "Check subtitles"
                                                   : entry.state;
    state = cine::ui::tr(state.c_str());
    if (active || progress > 0)
        state += " · " + std::to_string(int(progress * 100)) + "%";
    const auto text = to_hstring((entry.complete ? "✓  " : "") + state);
    const auto itemStatus = to_hstring(state);
    if (Automation::AutomationProperties::GetItemStatus(found->second.item) != itemStatus)
        Automation::AutomationProperties::SetItemStatus(found->second.item, itemStatus);
    if (label.Text() != text)
        label.Text(text);
    const bool error = invalidRange || invalidCrop || noOutput || needsVideo || cine::queueEntryHasError(entry.state);
    bar.ShowError(error);
    bar.ShowPaused(active && queue.paused() && !queue.stopping());
    const bool trackWarning = !audioIssue.empty() || !subtitleIssue.empty();
    const auto style = themeStyle(entry.complete ? L"QueueCompleteText"
                                  : error || trackWarning ? L"QueueErrorText"
                                                          : L"QueueStateText");
    if (label.Style() != style)
        label.Style(style);
    const auto &eta = found->second.eta;
    const bool showEta = active && !queue.paused() && !queue.stopping();
    const auto etaText = showEta
        ? cine::queueTimingText(entry.remaining, isEncodingPass(entry), queue.encodingSpeed()) : std::string{};
    if (const auto text = to_hstring(etaText); eta.Text() != text)
        eta.Text(text);
    eta.Visibility(showEta ? Visibility::Visible : Visibility::Collapsed);
    if (showEta)
        state += "\n" + etaText;
    if (noOutput)
        state += std::string("\n") + cine::noOutputTracksHint(entry, settings);
    else if (needsVideo)
        state += std::string("\n") + cine::ui::tr(canEnableVideo ? cine::twoPassVideoHint : cine::twoPassRateControlHint);
    if (!audioIssue.empty())
        state += "\n" + audioIssue;
    if (!subtitleIssue.empty())
        state += "\n" + subtitleIssue;
    auto help = entry.inspectionError;
    if (cine::hasRetainedOutput(entry))
        help = "Encoded file kept at: " + entry.output;
    if (!help.empty())
        state += "\n" + help;
    const std::string cropIssue = invalidCrop ? cine::ui::tr(cine::invalidCropHint) : "";
    if (invalidCrop)
        state += "\n" + cropIssue;
    for (const auto *warning : {&audioIssue, &subtitleIssue, &cropIssue})
    {
        if (!warning->empty())
        {
            if (!help.empty())
                help += '\n';
            help += *warning;
        }
    }
    const auto paths = ToolTipService::GetToolTip(found->second.item).try_as<TextBlock>();
    const auto helpText = help.empty() && paths ? paths.Text() : hstring(displayText(help));
    if (Automation::AutomationProperties::GetHelpText(found->second.item) != helpText)
        Automation::AutomationProperties::SetHelpText(found->second.item, helpText);
    const hstring tooltip(displayText(state));
    const auto previous = ToolTipService::GetToolTip(label);
    if (!previous || unbox_value<hstring>(previous) != tooltip)
        ToolTipService::SetToolTip(label, box_value(tooltip));
}

void MainWindow::OnSelectionChanged(
    Windows::Foundation::IInspectable const &, SelectionChangedEventArgs const &)
{
    if (refreshing)
        return;
    const auto row = QueueList().SelectedItem().try_as<ListViewItem>();
    selectedId = row ? unbox_value<unsigned>(row.Tag()) : 0;
    selectionChanged();
}

void MainWindow::selectionChanged()
{
    auto *entry = selected();
    if (!entry)
    {
        closePlayer();
        SourceDetails().Text(L"");
        ToolTipService::SetToolTip(SourceDetails(), nullptr);
        refreshTracks();
        refreshTrim();
        setBusy();
        return;
    }
    const auto details = entry->ready ? cine::sourceFileDetails(entry->info) : entry->state;
    const auto filename = fs::u8path(entry->path).filename().u8string();
    SourceDetails().Text(displayText(filename + "\n" + details));
    TextBlock sourceTooltip;
    sourceTooltip.Text(displayText(entry->path + "\n" + details));
    sourceTooltip.TextWrapping(TextWrapping::Wrap);
    sourceTooltip.MaxWidth(420);
    ToolTipService::SetToolTip(SourceDetails(), sourceTooltip);
    if (previewId != entry->id && entry->ready)
    {
        closePlayer();
        previewId = entry->id;
        if (failedPreviews.count(entry->id))
            showPreviewUnavailable();
        else if (!smokeTest || smokeInteractive || smokePlayback)
        {
            const auto video = std::find_if(entry->info.tracks.begin(), entry->info.tracks.end(),
                [](const auto &track) { return track.type == cine::Job::MediaType::Video; });
            const bool av1 = video != entry->info.tracks.end() && video->codec == "av1";
            streamingPreview = av1;
            loadPreview(entry->path, entry->id, ++previewRevision, av1);
        }
        else
            PreviewMessage().Text(translate(L"Source preview"));
    }
    else if (!entry->ready)
    {
        closePlayer();
        PreviewMessage().Text(translate(entry->loading ? L"Inspecting source…" : L"Source preview unavailable"));
    }
    refreshTracks();
    refreshTrim();
    setBusy();
}

void MainWindow::refreshTracks()
{
    TracksPanel().Children().Clear();
    auto *entry = selected();
    const bool empty = !entry || entry->tracks.empty();
    TrackColumnHeaders().Visibility(empty ? Visibility::Collapsed : Visibility::Visible);
    if (empty)
    {
        TrackExportSettingsButton().Visibility(Visibility::Collapsed);
        audioExportHint.Visibility(Visibility::Collapsed);
        subtitleExportHint.Visibility(Visibility::Collapsed);
        audioContainerLink.Visibility(Visibility::Collapsed);
        subtitleContainerLink.Visibility(Visibility::Collapsed);
    }
    const bool inspectionFailed = entry && !entry->inspectionError.empty();
    TracksEmptyHint().IsTextSelectionEnabled(inspectionFailed);
    TracksEmptyHint().Style(themeStyle(inspectionFailed
                                           ? L"RangeSummaryErrorText" : L"RangeSummaryText"));
    if (empty && inspectionFailed)
        TracksEmptyHint().Text(hstring(displayText(entry->inspectionError)));
    else if (empty)
        TracksEmptyHint().Text(to_hstring(cine::sourceTracksHint(entry != nullptr, entry && entry->loading)));
    else
        updateSourceTrackSummary(*entry);
    TracksEmptyHint().Visibility(Visibility::Visible);
    if (!entry)
        return;
    for (size_t index = 0; index < entry->tracks.size(); ++index)
    {
        const auto &selection = entry->tracks[index];
        const auto &track = selection.track;
        const unsigned id = entry->id;
        Grid row;
        configureTrackColumns(row);
        CheckBox enabled;
        styleWorkspaceCheckBox(enabled);
        enabled.IsChecked(selection.enabled);
        enabled.MinWidth(0);
        const std::string type = track.type == cine::Job::MediaType::Video   ? "Video"
                                 : track.type == cine::Job::MediaType::Audio ? "Audio"
                                                                             : "Subtitle";
        const auto trackName = to_hstring(cine::ui::tr(type.c_str()) + (" " + std::to_string(track.ordinal + 1)));
        const auto &sourcePath = entry->inputs.at(selection.input);
        const auto sourceName = to_hstring(fs::u8path(sourcePath).filename().u8string());
        const auto accessibleName = selection.input ? trackName + translate(L" from ") + sourceName : trackName;
        const auto format = to_hstring(cine::sourceTrackFormat(track));
        const auto descriptor = trackName + L" · " + format;
        TextBlock caption;
        caption.Text(descriptor);
        caption.TextTrimming(TextTrimming::CharacterEllipsis);
        const bool excluded = !settings.includesTrack(track.type);
        if (selection.input || excluded)
        {
            StackPanel trackLabel;
            trackLabel.Children().Append(caption);
            if (selection.input)
            {
                TextBlock source;
                source.Style(themeStyle(L"ColumnTitle"));
                source.Text(translate(L"External: ") + sourceName);
                source.TextTrimming(TextTrimming::CharacterEllipsis);
                trackLabel.Children().Append(source);
            }
            if (excluded)
            {
                TextBlock note;
                note.Style(themeStyle(L"ColumnTitle"));
                note.Text(translate(L"Off in export"));
                trackLabel.Children().Append(note);
            }
            enabled.Content(trackLabel);
        }
        else
            enabled.Content(caption);
        const auto excludedLabel = excluded ? translate(L"Off in export") : hstring{};
        const auto trackDetails = excluded ? accessibleName + L" · " + format + L" · " + excludedLabel
                                           : accessibleName + L" · " + format;
        Automation::AutomationProperties::SetName(enabled, trackDetails);
        TextBlock trackTooltip;
        auto tooltip = descriptor + L"\n" + hstring(displayText(sourcePath));
        if (excluded)
            tooltip = tooltip + L"\n" + excludedLabel;
        trackTooltip.Text(tooltip);
        trackTooltip.TextWrapping(TextWrapping::Wrap);
        trackTooltip.MaxWidth(420);
        ToolTipService::SetToolTip(enabled, trackTooltip);
        const RoutedEventHandler updateTrack =
            [weak = get_weak(), id, index](IInspectable const &sender, RoutedEventArgs const &)
            {
                const auto enabled = sender.as<CheckBox>();
                if (auto self = weak.get(); self && !self->queue.busy())
                    if (auto *entry = self->queue.find(id))
                    {
                        entry->tracks.at(index).enabled = enabled.IsChecked().Value();
                        if (self->selectedId == id)
                            self->updateSourceTrackSummary(*entry);
                        self->updateQueueProgress(*entry);
                        self->setBusy();
                    }
            };
        enabled.Checked(updateTrack);
        enabled.Unchecked(updateTrack);
        row.Children().Append(enabled);
        const auto addMetadataField = [&](int column, const wchar_t *accessibleSuffix,
                                          std::string cine::Track::* member)
        {
            TextBox field;
            field.Style(themeStyle(L"SourceFieldEditor"));
            field.VerticalAlignment(VerticalAlignment::Center);
            styleSingleLineInput(field, true);
            Grid::SetColumn(field, column);
            Automation::AutomationProperties::SetName(field, accessibleName + accessibleSuffix);
            field.TextChanging([weak = get_weak(), id, index, member](
                                   TextBox const &control, TextBoxTextChangingEventArgs const &)
                {
                    const auto text = control.Text();
                    ToolTipService::SetToolTip(control, text.empty() ? nullptr : box_value(text));
                    if (auto self = weak.get(); self && !self->queue.busy())
                        if (auto *entry = self->queue.find(id); entry && index < entry->tracks.size())
                            entry->tracks[index].track.*member = to_string(text);
                });
            field.Text(to_hstring(track.*member));
            row.Children().Append(field);
        };
        addMetadataField(1, L" language", &cine::Track::language);
        addMetadataField(2, L" title", &cine::Track::title);
        CheckBox preferred;
        styleWorkspaceCheckBox(preferred);
        preferred.MinWidth(28);
        preferred.Padding({0, 0, 0, 0});
        preferred.HorizontalAlignment(HorizontalAlignment::Center);
        Grid::SetColumn(preferred, 3);
        Automation::AutomationProperties::SetName(preferred, accessibleName + L" default track");
        preferred.IsChecked((track.disposition & 1) != 0);
        const RoutedEventHandler updateDefaultTrack =
            [weak = get_weak(), id, index](IInspectable const &sender, RoutedEventArgs const &)
            {
                const auto preferred = sender.as<CheckBox>();
                if (auto self = weak.get(); self && !self->queue.busy())
                    if (auto *entry = self->queue.find(id); entry && index < entry->tracks.size())
                    {
                        auto &disposition = entry->tracks.at(index).track.disposition;
                        if (preferred.IsChecked().Value())
                            disposition |= 1;
                        else
                            disposition &= ~1;
                    }
            };
        preferred.Checked(updateDefaultTrack);
        preferred.Unchecked(updateDefaultTrack);
        row.Children().Append(preferred);
        ToolTipService::SetToolTip(row, box_value(to_hstring(sourcePath)));
        TracksPanel().Children().Append(row);
    }
}

void MainWindow::OnOutputPathChanged(IInspectable const &, TextChangedEventArgs const &)
{
    const auto path = OutputDirectory().Text();
    TextBlock tooltip;
    tooltip.Text(path.empty() ? translate(L"Same folder as source") : path);
    tooltip.TextWrapping(TextWrapping::Wrap);
    tooltip.MaxWidth(420);
    ToolTipService::SetToolTip(OutputDirectory(), tooltip);
    if (const auto reset = ResetOutputFolderButton())
        reset.IsEnabled(!queue.busy() && !path.empty());
}

void MainWindow::OnInputEnter(IInspectable const &sender, Input::KeyRoutedEventArgs const &args)
{
    if ((GetKeyState(VK_CONTROL) | GetKeyState(VK_SHIFT) | GetKeyState(VK_MENU)) & 0x8000)
        return;
    using Windows::System::VirtualKey;
    if (args.Key() == VirtualKey::Escape && sender == OutputDirectory())
    {
        const auto field = OutputDirectory();
        const auto committed = to_hstring(settings.outputDirectory);
        if (field.Text() != committed)
        {
            field.Text(committed);
            field.Select(int32_t(committed.size()), 0);
            args.Handled(true);
        }
        return;
    }
    if (args.Key() != VirtualKey::Enter)
        return;
    args.Handled(true);
    if (args.KeyStatus().WasKeyDown)
        return;
    if (sender == OutputDirectory())
        OnSettingsChanged(sender, nullptr);
    else
        OnTimeChanged(sender, nullptr);
}

bool MainWindow::updateOutputFolderHint()
{
    const auto *issue = cine::outputFolderIssue(settings.outputDirectory);
    if (issue)
        OutputFolderHint().Text(to_hstring(issue));
    Automation::AutomationProperties::SetHelpText(OutputDirectory(), to_hstring(issue ? issue :
        cine::ui::tr("Enter applies this path. Esc discards edits. An empty field uses each source folder.")));
    const auto visibility = issue ? Visibility::Visible : Visibility::Collapsed;
    OutputFolderErrorOutline().Visibility(visibility);
    OutputFolderHint().Visibility(visibility);
    return issue != nullptr;
}

void MainWindow::updateSourceTrackSummary(const cine::QueueEntry &entry)
{
    TrackExportSettingsButton().Visibility(cine::trackExportSettingsTarget(entry, settings) ?
        Visibility::Visible : Visibility::Collapsed);
    const auto audioWarning = cine::audioContainerHint(entry, settings);
    const auto subtitleWarning = cine::subtitleContainerHint(entry, settings);
    const auto warningForSource = [&](const std::string &warning)
    {
        return warning.empty() ? std::wstring{} :
            displayText("For " + fs::u8path(entry.path).filename().u8string() + "\n" + warning);
    };
    audioExportHint.Text(warningForSource(audioWarning));
    audioExportHint.Visibility(audioWarning.empty() ? Visibility::Collapsed : Visibility::Visible);
    subtitleExportHint.Text(warningForSource(subtitleWarning));
    subtitleExportHint.Visibility(subtitleWarning.empty() ? Visibility::Collapsed : Visibility::Visible);
    audioContainerLink.Visibility(audioExportHint.Visibility());
    subtitleContainerLink.Visibility(subtitleExportHint.Visibility());
    const bool compatible = audioWarning.empty() && subtitleWarning.empty();
    TracksEmptyHint().Style(themeStyle(compatible && cine::hasEnabledOutputTrack(entry, settings) ?
        L"RangeSummaryText" : L"RangeSummaryErrorText"));
    TracksEmptyHint().Text(to_hstring(cine::sourceTrackExportSummary(entry, settings)));
}

void MainWindow::setBusy()
{
    const bool busy = queue.busy();
    const bool canControlRun = busy && !queue.stopping();
    const auto root = Root().XamlRoot();
    const auto focused = !canControlRun && root ? Input::FocusManager::GetFocusedElement(root) : nullptr;
    const bool restoreRunFocus = focused && (focused == PauseButton() || focused == StopButton());
    auto *entry = selected();
    const bool ready = entry && entry->ready;
    enable(FileActions(), !busy);
    const auto row = QueueList().SelectedIndex();
    RemoveButton().IsEnabled(!busy && row >= 0);
    ClearQueueMenuItem().IsEnabled(!busy && !queue.entries().empty());
    RemoveCompletedMenuItem().IsEnabled(!busy && std::any_of(queue.entries().begin(), queue.entries().end(),
        [](const auto &entry) { return entry->complete; }));
    SelectUnreadableMenuItem().IsEnabled(!busy && cine::findUnreadableSource(queue.entries()) != queue.entries().end());
    SelectFailedMenuItem().IsEnabled(!busy && cine::findFailedJob(queue.entries()) != queue.entries().end());
    MoveUpButton().IsEnabled(!busy && row > 0);
    MoveDownButton().IsEnabled(!busy && row >= 0 && uint32_t(row + 1) < QueueList().Items().Size());
    AddFilesMenuItem().IsEnabled(!busy);
    RemoveSourceMenuItem().IsEnabled(RemoveButton().IsEnabled());
    MoveUpMenuItem().IsEnabled(MoveUpButton().IsEnabled());
    MoveDownMenuItem().IsEnabled(MoveDownButton().IsEnabled());
    for (const auto &group : settingGroups)
        enable(group, !busy);
    ExportSettingsState().Text(translate(busy ? L"Locked while encoding" : L"Queue defaults"));
    Automation::AutomationProperties::SetHelpText(SettingCategory(),
        busy ? translate(L"You can browse sections. Editing is locked while the queue is running.") : hstring{});
    refreshEncodingChoices(false);
    PresetTree().IsEnabled(!busy);
    PresetSearch().IsEnabled(!busy);
    PresetSearchIcon().Opacity(busy ? 0.45 : 1.0);
    FocusPresetSearchMenuItem().IsEnabled(!busy);
    updatePresetActions();
    OnMediaBrowserSelectionChanged(nullptr, nullptr);
    enable(OutputControls(), !busy);
    ResetOutputFolderButton().IsEnabled(!busy && !OutputDirectory().Text().empty());
    OutputFolderMenuItem().IsEnabled(!busy);
    AppSettingsMenuItem().IsEnabled(!busy);
    UseSourceFoldersMenuItem().IsEnabled(!busy);
    enable(TracksPage(), !busy);
    AddTracksButton().IsEnabled(!busy && ready && !entry->loading);
    SourceFolderButton().IsEnabled(!busy && entry);
    CopySourcePathButton().IsEnabled(!busy && entry);
    const auto completed = [](const auto &item) { return item.complete; };
    const auto cropHint = busy ? std::string{} : cine::queuedCropHint(queue.entries(), settings, completed);
    cropErrorHint.Text(to_hstring(cropHint));
    cropErrorHint.Visibility(cropHint.empty() ? Visibility::Collapsed : Visibility::Visible);
    resetCrop.Visibility(settings.hasCrop() ? Visibility::Visible : Visibility::Collapsed);
    resetCrop.IsEnabled(!busy);
    cine::QueueStartTarget startTarget;
    const auto startHint = cine::queueStartHint(queue.entries(), settings, completed, &startTarget);
    queueStartJob = startTarget.id;
    StartButton().IsEnabled(!busy && startHint.empty());
    const auto startReason = busy ? translate(L"The queue is already running.") : to_hstring(startHint);
    Automation::AutomationProperties::SetHelpText(StartButton(), startReason);
    ToolTipService::SetToolTip(StartActionArea(), startReason.empty() ? nullptr : box_value(startReason));
    const auto &entries = queue.entries();
    const bool showStartHint = !busy && !startHint.empty() &&
        std::any_of(entries.begin(), entries.end(), [&](const auto &entry) { return !completed(*entry); });
    const auto hint = showStartHint ? startReason : hstring{};
    if (QueueStartHint().Text() != hint)
        QueueStartHint().Text(hint);
    QueueStartHint().Visibility(showStartHint ? Visibility::Visible : Visibility::Collapsed);
    const auto fix = QueueStartTrackAction();
    const bool fixRange = startTarget.editor == cine::QueueStartEditor::Range;
    const bool fixCrop = startTarget.editor == cine::QueueStartEditor::Crop;
    const bool fixAudio = startTarget.editor == cine::QueueStartEditor::Audio;
    const bool fixSubtitle = startTarget.editor == cine::QueueStartEditor::Subtitle;
    const bool fixRate = startTarget.editor == cine::QueueStartEditor::RateControl;
    const bool reviewSource = startTarget.editor == cine::QueueStartEditor::Unreadable;
    fix.Visibility(showStartHint && queueStartJob ? Visibility::Visible : Visibility::Collapsed);
    const hstring fixTag = reviewSource ? L"select-unreadable" : fixCrop ? L"crop-settings"
        : fixAudio ? L"fix-queue-audio" : fixSubtitle ? L"fix-queue-subtitle" : fixRate ? L"fix-two-pass"
        : fixRange ? L"fix-queue-range" : L"fix-queue-tracks";
    if (unbox_value_or<hstring>(fix.Tag(), L"") != fixTag)
    {
        fix.Tag(box_value(fixTag));
        fix.Content(box_value(translate(reviewSource ? L"Review source" : fixCrop ? L"Edit crop" :
            fixAudio ? L"Edit audio" : fixSubtitle ? L"Edit subtitles" : fixRate ? L"Edit rate control"
            : fixRange ? L"Edit range" : L"Edit tracks")));
    }
    Automation::AutomationProperties::SetHelpText(fix, hint);
    StartMenuItem().IsEnabled(StartButton().IsEnabled());
    if (restoreRunFocus && !closePending)
    {
        if (StartButton().IsEnabled())
            StartButton().Focus(FocusState::Programmatic);
        else
            focusQueueSelection();
    }
    PauseButton().IsEnabled(canControlRun);
    StopButton().IsEnabled(canControlRun);
    PauseButton().Content(box_value(translate(queue.paused() ? L"Resume" : L"Pause")));
    const auto pauseAction = translate(queue.paused() ? L"Resume Queue" : L"Pause Queue");
    const auto stoppingHint = queue.stopping() ? translate(L"The queue is stopping.") : hstring{};
    const auto pauseHint = stoppingHint.empty() ? pauseAction : stoppingHint;
    const auto stopHint = stoppingHint.empty() ? translate(L"Stop queue") : stoppingHint;
    ToolTipService::SetToolTip(PauseButton(), box_value(pauseHint));
    ToolTipService::SetToolTip(StopButton(), box_value(stopHint));
    Automation::AutomationProperties::SetHelpText(PauseButton(), pauseHint);
    Automation::AutomationProperties::SetHelpText(StopButton(), stopHint);
    PauseMenuItem().IsEnabled(PauseButton().IsEnabled());
    StopMenuItem().IsEnabled(StopButton().IsEnabled());
    PreviewRetryButton().IsEnabled(!busy);
    FocusActiveJobMenuItem().IsEnabled(busy && queue.activeId());
    PauseMenuItem().Text(pauseAction);
    PlaybackControls().IsHitTestVisible(ready && mediaReady && !busy);
    PlaybackControls().Opacity(ready && mediaReady && !busy ? 1 : 0.5);
    enable(PlaybackControls(), ready && mediaReady && !busy);
    enable(TrimPanel(), ready && !busy && entry->info.duration > 0);
}

void MainWindow::updateActiveQueueStatus()
{
    if (!queue.busy())
        return;
    transientStatus.clear();
    const auto *entry = queue.find(queue.activeId());
    auto status = queue.status();
    if (entry)
    {
        updateQueueProgress(*entry);
        status = queue.stopping() ? "Stopping…" : queue.paused() ? "Paused" : entry->state;
    }
    status = cine::ui::tr(status.c_str());
    status += " · " + std::to_string(int(queue.progress() * 100)) + "%";
    if (entry)
        status = cine::queueJobPosition(queue.activeBatchSize(), queue.waitingJobs()) + " · " + status;
    if (!queue.paused() && !queue.stopping())
        status += " · " + cine::queueTimingText(queue.secondsRemaining(),
            entry && isEncodingPass(*entry), queue.encodingSpeed());
    if (!filesOpenedDuringBatch.empty())
        status += " · " + cine::deferredSourceSummary(filesOpenedDuringBatch.size());
    if (entry)
        status += " · " + fs::u8path(entry->path).filename().u8string();
    const auto text = to_hstring(status);
    if (StatusLabel().Text() != text)
        StatusLabel().Text(text);
}

void MainWindow::tick()
{
    if (closed)
        return;
    try
    {
        if (queue.poll())
            refreshQueue();
        appendLog(queue.takeLog());
        if (const auto error = queue.takeExternalTrackError(); !error.detail.empty())
            displayError(cine::externalTrackErrorMessage(fs::u8path(error.path).filename().u8string(), error.detail),
                false, error.path + ": " + error.detail);
        if (queue.busy())
            updateActiveQueueStatus();
        else
        {
            auto status = queue.status();
            const bool batchEnded = std::exchange(batchSummaryPending, false);
            const auto complete = [](const auto &item) { return item.complete; };
            const auto &jobs = queue.entries();
            if (batchEnded && (status == "Queue finished" || status == "Queue stopped"))
            {
                lastBatchSummary = cine::queueBatchSummary(status == "Queue stopped", jobs, completedBeforeBatch, complete);
                if (!closePending && cine::findFailedJob(jobs) != jobs.end())
                    displayError(lastBatchSummary, true);
            }
            if (!lastBatchSummary.empty() && !jobs.empty())
                status = lastBatchSummary;
            if (QueueStartHint().Visibility() == Visibility::Visible && lastBatchSummary.empty())
                status = "Queue needs attention";
            if (!transientStatus.empty() && std::chrono::steady_clock::now() < transientStatusUntil)
                status = transientStatus;
            const auto statusText = to_hstring(cine::ui::tr(status.c_str()));
            if (StatusLabel().Text() != statusText)
                StatusLabel().Text(statusText);
            if (!closePending && !filesOpenedDuringBatch.empty())
                AddFiles(std::exchange(filesOpenedDuringBatch, {}));
        }
        if (player && mediaReady && pendingSeek && !seeking)
        {
            const auto *entry = selected();
            const double end = entry ? entry->info.duration : 0;
            const double target = std::min(*pendingSeek, std::max(0.0, end - 0.001));
            pendingSeek.reset();
            auto session = player.PlaybackSession();
            const TimeSpan position{std::llround(target * 10000000)};
            if (session.Position() != position)
            {
                seekStarted = std::chrono::steady_clock::now();
                seekTarget = target;
                seeking = true;
                session.Position(position);
            }
        }
        if (seeking && std::chrono::steady_clock::now() - seekStarted > std::chrono::seconds(10))
        {
            seeking = playAfterSeek = false;
            const auto *entry = selected();
            const auto detail = cine::ui::formatText("Preview could not seek to {}.", {cine::timecode(seekTarget)});
            appendLog(entry ? detail + "\n" + cine::ui::formatText("Source: {}", {entry->path}) : detail);
            displayError(detail + " " + cine::ui::tr("Try another position."), false, detail);
        }
        if (player && mediaReady && !pendingSeek && !seeking)
        {
            if (playAfterSeek)
            {
                playAfterSeek = false;
                player.Play();
            }
            if (auto *entry = selected(); entry && entry->id == previewId)
            {
                const auto state = player.PlaybackSession().PlaybackState();
                if (state == MediaPlaybackState::Playing)
                {
                    entry->cursor = double(player.PlaybackSession().Position().count()) / 10000000;
                    updatePosition(entry->cursor);
                }
                updatePlayButton(state == MediaPlaybackState::Playing);
            }
        }
        if (closePending && !queue.busy())
        {
            savePreferences();
            allowClose = true;
            Close();
            return;
        }
        if (smokeTest && !smokeInteractive && ++smokeTicks >= 10)
        {
            if (smokeBatch)
                checkBatchSmoke();
            else if (smokePreviewUnavailable)
            {
                if (PreviewMessage().Text() == translate(L"Preview unavailable") && StartButton().IsEnabled())
                {
                    if (!smokePreviewRetried)
                    {
                        auto *entry = selected();
                        if (!entry || entry->info.duration <= 0 ||
                            PreviewRetryButton().Visibility() != Visibility::Visible)
                            ExitProcess(1);
                        const double cursor = entry->info.duration / 2;
                        entry->cursor = cursor;
                        const unsigned sourceId = entry->id;
                        smokePreviewRetried = true;
                        OnAction(PreviewRetryButton(), nullptr);
                        if (PreviewRetryButton().Visibility() != Visibility::Collapsed ||
                            !StartButton().IsEnabled() || !selected() || selectedId != sourceId ||
                            selected()->cursor != cursor)
                            ExitProcess(1);
                        return;
                    }
                    if (PreviewLogButton().Visibility() != Visibility::Visible)
                        ExitProcess(1);
                    OnAction(PreviewLogButton(), nullptr);
                    if (EditorTabs().SelectedIndex() != 3 || !StartButton().IsEnabled() || !selected() ||
                        LogText().SelectedText() != to_hstring(cine::previewFailureHeading(selected()->path)))
                        ExitProcess(1);
                    std::fprintf(stdout, "PASS: Retrying preview kept the source position and queue available\n");
                    allowClose = true;
                    Close();
                    return;
                }
                if (smokeTicks >= 200)
                {
                    std::fprintf(stderr, "WinUI smoke test did not observe the expected preview failure\n");
                    ExitProcess(1);
                }
            }
            else if (smokePlayback)
            {
                if (mediaReady && streamingPreview)
                {
                    auto session = player.PlaybackSession();
                    if (session.NaturalVideoWidth() > 0)
                    {
                        const double position = double(session.Position().count()) / 10000000;
                        if (!smokeSeekTarget && position > 0.1)
                        {
                            smokeSeekTarget = double(session.NaturalDuration().count()) / 20000000;
                            seek(*smokeSeekTarget);
                        }
                        else if (smokeSeekTarget && !seeking && !pendingSeek &&
                                 position > *smokeSeekTarget + 0.1)
                        {
                            const auto *entry = selected();
                            const auto timecode = PositionLabel().Text();
                            if (!entry || entry->cursor < *smokeSeekTarget ||
                                timecode != to_hstring(cine::timecode(entry->cursor) + " / " +
                                    cine::timecode(entry->info.duration)) ||
                                unbox_value_or<hstring>(ToolTipService::GetToolTip(PositionLabel()), L"") != timecode)
                            {
                                std::fprintf(stderr, "WinUI smoke test: Preview timecode or tooltip did not follow the seek\n");
                                ExitProcess(1);
                            }
                            closePlayer();
                            allowClose = true;
                            Close();
                            return;
                        }
                        if (!pendingSeek && !seeking &&
                            session.PlaybackState() != MediaPlaybackState::Playing)
                            player.Play();
                    }
                }
                if (smokeTicks >= 200)
                {
                    std::fprintf(stderr, "WinUI smoke test: FFmpeg preview did not finish playback and seek verification\n%s\n",
                        logText.c_str());
                    closePlayer();
                    ExitProcess(1);
                }
            }
            else if (smokeTicks == 10)
                captureWorkspace();
        }
    }
    catch (...)
    {
        reportException();
    }
}

void MainWindow::OnAction(Windows::Foundation::IInspectable const &sender, RoutedEventArgs const &)
{
    try
    {
        const auto action = to_string(unbox_value<hstring>(sender.as<FrameworkElement>().Tag()));
        if (action == "app-settings")
        {
            showAppSettings();
            return;
        }
        if (action == "about")
        {
            showAbout();
            return;
        }
        if (action == "exit")
        {
            if (queue.busy())
                confirmClose();
            else
            {
                savePreferences();
                Close();
            }
            return;
        }
        if (action == "focus-queue" || action == "focus-active-job" ||
            action == "select-unreadable" || action == "select-failed")
        {
            if (action != "focus-queue")
            {
                const auto &entries = queue.entries();
                const bool unreadable = action == "select-unreadable";
                const bool active = action == "focus-active-job";
                const auto found = active ? std::find_if(entries.begin(), entries.end(),
                    [&](const auto &entry) { return entry->id == queue.activeId(); })
                    : unreadable ? cine::findUnreadableSource(entries) : cine::findFailedJob(entries);
                if (queue.busy() != active || found == entries.end())
                    return;
                QueueList().SelectedIndex(int(std::distance(entries.begin(), found)));
                if (unreadable)
                    EditorTabs().SelectedItem(SourceTracksTab());
            }
            showCompactPage(CompactPage::Queue);
            focusQueueSelection();
            return;
        }
        if (action == "compact-queue" || action == "compact-browsers" || action == "compact-settings")
        {
            if (CompactNavigation().Visibility() != Visibility::Visible)
                return;
            if (action == "compact-browsers")
            {
                showCompactPage(CompactPage::Browsers);
                BrowserPath().Focus(FocusState::Keyboard);
            }
            else if (action == "compact-settings")
            {
                showCompactPage(CompactPage::Settings);
                SettingCategory().Focus(FocusState::Keyboard);
            }
            else
            {
                showCompactPage(CompactPage::Queue);
                focusQueueSelection(FocusState::Keyboard);
            }
            return;
        }
        if (action == "settings")
        {
            showCompactPage(CompactPage::Settings);
            const auto sections = SettingCategory();
            sections.UpdateLayout();
            const auto selectedTab = sections.ContainerFromIndex(sections.SelectedIndex()).try_as<ListViewItem>();
            if (selectedTab && selectedTab.Focus(FocusState::Keyboard))
            {
                BringIntoViewOptions options;
                options.AnimationDesired(false);
                selectedTab.StartBringIntoView(options);
            }
            else
                sections.Focus(FocusState::Keyboard);
            return;
        }
        if (action == "audio-subtitles-settings" || action == "rate-control-settings" || action == "crop-settings" ||
            action == "size-filters-settings" || action == "excluded-track-settings" || action == "container-settings" ||
            action == "fix-queue-audio" || action == "fix-queue-subtitle" || action == "fix-two-pass")
        {
            if (!queue.busy())
            {
                if (action == "fix-queue-audio" || action == "fix-queue-subtitle")
                {
                    if (!queueStartJob || !queueRows.count(queueStartJob))
                        return;
                    QueueList().SelectedItem(queueRows.at(queueStartJob).item);
                }
                showCompactPage(CompactPage::Settings);
                selectExportSection(action == "rate-control-settings" || action == "fix-two-pass" ? "Rate control"
                                  : action == "crop-settings" ? "Crop & trim"
                                  : action == "size-filters-settings" ? "Size & filters"
                                  : action == "container-settings" ? "Video" : "Audio & subtitles");
                const bool trackSettings = action == "excluded-track-settings" || action == "audio-subtitles-settings";
                const auto *entry = selected();
                const auto *field = action == "container-settings" ? "container" : action == "fix-queue-audio" ? "audio"
                    : action == "fix-queue-subtitle" ? "subtitle"
                    : action == "fix-two-pass" ? "twoPass"
                    : trackSettings && entry ? cine::trackExportSettingsTarget(*entry, settings) : nullptr;
                if (field)
                {
                    SettingsHost().UpdateLayout();
                    const auto control = settingControls.at(field);
                    if (control.Focus(FocusState::Programmatic))
                    {
                        BringIntoViewOptions options;
                        options.AnimationDesired(false);
                        control.StartBringIntoView(options);
                        return;
                    }
                }
                SettingCategory().Focus(FocusState::Programmatic);
            }
            return;
        }
        if (action == "fix-queue-tracks" || action == "fix-queue-range")
        {
            if (queue.busy() || !queueStartJob || !queueRows.count(queueStartJob))
                return;
            QueueList().SelectedItem(queueRows.at(queueStartJob).item);
        }
        if (action == "source-tracks" || action == "fix-queue-tracks")
        {
            if (const auto *entry = selected(); !queue.busy() && entry && entry->ready)
            {
                EditorTabs().SelectedItem(SourceTracksTab());
                if (settings.audioOnly() && settings.includesTrack(cine::Job::MediaType::Audio))
                {
                    const auto track = std::find_if(entry->tracks.begin(), entry->tracks.end(),
                        [](const auto &item) { return item.track.type == cine::Job::MediaType::Audio; });
                    const auto rows = TracksPanel().Children();
                    if (track != entry->tracks.end())
                    {
                        const auto index = uint32_t(track - entry->tracks.begin());
                        if (index < rows.Size())
                        {
                            const auto toggle = rows.GetAt(index).as<Grid>().Children().GetAt(0).as<CheckBox>();
                            TracksPanel().UpdateLayout();
                            if (toggle.Focus(FocusState::Programmatic))
                            {
                                toggle.StartBringIntoView();
                                return;
                            }
                        }
                    }
                }
                const auto focus = AddTracksButton().IsEnabled() ? AddTracksButton() : SourceFolderButton();
                focus.Focus(FocusState::Programmatic);
            }
            return;
        }
        if (action == "source-range" || action == "fix-queue-range")
        {
            if (const auto *entry = selected();
                !queue.busy() && entry && entry->ready && entry->info.duration > 0)
            {
                EditorTabs().SelectedItem(SourceRangeTab());
                if (action == "fix-queue-range")
                {
                    Root().UpdateLayout();
                    if (EndInput().Focus(FocusState::Programmatic))
                    {
                        EndInput().SelectAll();
                        EndInput().StartBringIntoView();
                        return;
                    }
                }
                UseRange().Focus(FocusState::Programmatic);
            }
            return;
        }
        if (action == "preview")
        {
            EditorTabs().SelectedIndex(0);
            return;
        }
        if (action == "show-source-tracks" || action == "show-source-range")
        {
            const auto tab = action == "show-source-tracks" ? SourceTracksTab() : SourceRangeTab();
            EditorTabs().SelectedItem(tab);
            tab.Focus(FocusState::Programmatic);
            return;
        }
        if (action == "copy-log")
        {
            DataPackage data;
            data.SetText(LogText().Text());
            Clipboard::SetContent(data);
            LogCopyStatus().Text(translate(L"Copied to clipboard"));
            return;
        }
        if (action == "preview-retry")
        {
            if (const auto *entry = selected(); entry && entry->ready && !queue.busy() &&
                PreviewRetryButton().Visibility() == Visibility::Visible)
            {
                if (const auto tab = EditorTabs().SelectedItem().try_as<Control>())
                    tab.Focus(FocusState::Programmatic);
                failedPreviews.erase(entry->id);
                closePlayer();
                selectionChanged();
            }
            return;
        }
        if (action == "log" || action == "notice-log" || action == "job-log" || action == "preview-log" ||
            action == "review-failures")
        {
            const bool review = action == "review-failures" && SelectFailedMenuItem().IsEnabled();
            const auto &entries = queue.entries();
            const auto failed = review ? cine::findFailedJob(entries) : entries.end();
            const auto *job = failed != entries.end() ? failed->get()
                            : action == "job-log" ? selected() : nullptr;
            const auto *previewSource = action == "preview-log" ? selected() : nullptr;
            const auto heading = previewSource ? displayText(cine::previewFailureHeading(previewSource->path))
                               : job ? displayText(cine::queueJobLogHeading(*job))
                               : action == "notice-log" ? noticeLogHeading : std::wstring{};
            if (review)
                OnAction(SelectFailedMenuItem(), nullptr);
            EditorTabs().SelectedIndex(3);
            if (action != "preview-log")
                Notice().IsOpen(false);
            LogText().Focus(FocusState::Programmatic);
            const auto log = LogText().Text();
            const std::wstring_view logView(log);
            const auto isLineBreak = [](wchar_t character) { return character == L'\n' || character == L'\r'; };
            auto position = heading.empty() ? std::wstring_view::npos : logView.rfind(heading);
            while (position != std::wstring_view::npos)
            {
                const auto end = position + heading.size();
                if ((position == 0 || isLineBreak(logView[position - 1])) &&
                    (end == logView.size() || isLineBreak(logView[end])))
                    break;
                position = position == 0 ? std::wstring_view::npos : logView.rfind(heading, position - 1);
            }
            LogScroll().UpdateLayout();
            if (position == std::wstring_view::npos)
            {
                LogText().Select(int(log.size()), 0);
                LogScroll().ChangeView(nullptr, LogScroll().ScrollableHeight(), nullptr, true);
            }
            else
            {
                LogText().Select(int(position), int(heading.size()));
                const auto line = LogText().GetRectFromCharacterIndex(int(position), false);
                LogScroll().ChangeView(nullptr, std::max(0.0, double(line.Y)), nullptr, true);
            }
            return;
        }
        if (action == "focus-media-path" || action == "focus-preset-search")
        {
            const auto field = action == "focus-media-path" ? BrowserPath() : PresetSearch();
            if (!field.IsEnabled())
                return;
            if (!ShowBrowsers().IsChecked())
            {
                ShowBrowsers().IsChecked(true);
                setBrowsersVisible(true);
                BrowserPanel().UpdateLayout();
            }
            showCompactPage(CompactPage::Browsers);
            field.Focus(FocusState::Programmatic);
            field.SelectAll();
            if (CompactNavigation().Visibility() == Visibility::Visible)
            {
                BringIntoViewOptions options;
                options.AnimationDesired(false);
                field.StartBringIntoView(options);
            }
            return;
        }
        if (action == "show-applied-preset")
        {
            if (queue.busy() || workspace.selectedPreset.empty())
                return;
            if (!ShowBrowsers().IsChecked())
            {
                ShowBrowsers().IsChecked(true);
                setBrowsersVisible(true);
            }
            showCompactPage(CompactPage::Browsers);
            PresetSearch().Text(L"");
            refreshPresets();
            const auto tree = PresetTree();
            if (const auto selected = tree.SelectedNode())
            {
                for (auto parent = selected.Parent(); parent; parent = parent.Parent())
                    parent.IsExpanded(true);
                const auto key = workspace.selectedPreset;
                tree.DispatcherQueue().TryEnqueue([weak = get_weak(), key]
                {
                    if (const auto self = weak.get(); self && self->workspace.selectedPreset == key)
                        self->scrollToSelectedPreset();
                });
            }
            return;
        }
        if (action == "toggle-browsers")
        {
            setBrowsersVisible(ShowBrowsers().IsChecked());
            if (ShowBrowsers().IsChecked())
                showCompactPage(CompactPage::Browsers);
            return;
        }
        if (action == "reset-workspace")
        {
            preferredBrowserWidth = 326;
            preferredSettingsWidth = 360;
            ShowBrowsers().IsChecked(true);
            setBrowsersVisible(true);
            QueueRowHeight().Height({6, GridUnitType::Star});
            MediaBrowserRow().Height({5, GridUnitType::Star});
            PresetBrowserRow().Height({6, GridUnitType::Star});
            EditorTabs().SelectedIndex(0);
            return;
        }
        if (action == "pause")
        {
            queue.pause(!queue.paused());
            setBusy();
            updateActiveQueueStatus();
            return;
        }
        if (action == "stop")
        {
            queue.stop();
            setBusy();
            updateActiveQueueStatus();
            return;
        }
        if (queue.busy() && action != "browser-open-folder" && action != "browser-up" &&
            action != "browse-media" && action != "browser-refresh" && !isQueuePathAction(action))
            return;
        if (action == "reset-crop")
        {
            for (const auto *key : {"cropLeft", "cropRight", "cropTop", "cropBottom"})
                fields.at(key).write("0");
            settingControls.at("cropLeft").Focus(FocusState::Programmatic);
            OnSettingsChanged(nullptr, nullptr);
            return;
        }
        if (action == "reset-audio-processing")
        {
            fields.at("audioFilter").write("");
            fields.at("sampleRate").write("0");
            fields.at("channels").write("0");
            settingControls.at("audio").Focus(FocusState::Programmatic);
            OnSettingsChanged(nullptr, nullptr);
            return;
        }
        if (action == "browser-open-folder")
        {
            if (!workspace.mediaDirectory.empty())
                openFolder(workspace.mediaDirectory);
            return;
        }
        if (action == "browser-up")
        {
            const auto previous = fs::u8path(workspace.mediaDirectory);
            const auto parent = previous.parent_path();
            if (parent.empty() || parent == previous)
                return;
            refreshMediaBrowser(parent, false, previous);
            if (fs::u8path(workspace.mediaDirectory) != parent)
                return;
            const auto list = MediaBrowserList();
            for (const auto &item : list.Items())
                if (fs::u8path(to_string(unbox_value<hstring>(item.as<ListViewItem>().Tag()))) == previous)
                {
                    list.SelectedItem(item);
                    list.ScrollIntoView(item);
                    break;
                }
            if (!list.SelectedItem() && list.Items().Size())
                list.SelectedIndex(0);
        }
        else if (action == "browse-media")
            chooseMediaFolder();
        else if (action == "browser-add")
            addBrowserSelection();
        else if (action == "browser-refresh")
            reloadMediaBrowser(false);
        else if (action == "browser-all-files")
            chooseFiles(false, true);
        else if (action == "add")
            chooseFiles(false);
        else if (action == "external")
            chooseFiles(true);
        else if (action == "output-folder")
            chooseOutput();
        else if (action == "use-source-folders")
        {
            OutputDirectory().Focus(FocusState::Programmatic);
            OutputDirectory().Text(L"");
            readSettings();
            refreshQueue();
        }
        else if (action == "source-folder")
        {
            if (const auto *entry = selected())
                openFolder(fs::u8path(entry->path).parent_path().u8string());
        }
        else if (action == "open-output")
        {
            if (const auto *entry = selected(); entry && cine::hasOutputFile(*entry, entry->complete))
                openOutputFile(entry->output);
        }
        else if (action == "show-output")
        {
            if (const auto *entry = selected();
                entry && cine::hasOutputFile(*entry, entry->complete))
                openFolder(fs::u8path(entry->output).parent_path().u8string(), entry->output);
        }
        else if (action == "copy-source-path" || action == "copy-output-path")
        {
            const bool copyOutput = action == "copy-output-path";
            if (const auto *entry = selected();
                entry && (!copyOutput || cine::hasOutputFile(*entry, entry->complete) ||
                    (!queue.busy() && entry->ready)))
            {
                const auto text = copyOutput ? queueRows.at(entry->id).destination.u8string()
                                             : entry->path;
                DataPackage path;
                path.SetText(to_hstring(text));
                Clipboard::SetContent(path);
                if (!queue.busy())
                    showTransientStatus(copyOutput ? cine::queueCopiedOutputStatus(*entry, entry->complete)
                                                   : cine::ui::tr("Source path copied"), L"CopyPath");
            }
        }
        else if (action == "clear-preset-search")
        {
            PresetSearch().Focus(FocusState::Keyboard);
            PresetSearch().Text(L"");
        }
        else if (action == "save-preset")
            savePreset();
        else if (action == "import-preset" || action == "export-preset")
            transferPreset(action == "import-preset");
        else if (action == "delete-preset")
            deletePreset();
        else if (action == "load-preset")
            loadPreset();
        else if (action == "remove")
        {
            const auto list = QueueList();
            const int index = list.SelectedIndex();
            const auto row = list.SelectedItem().try_as<ListViewItem>();
            if (queue.busy() || index < 0 || !row)
                return;
            const auto removedId = unbox_value<unsigned>(row.Tag());
            if (uint32_t(index) >= queue.entries().size() || queue.entries()[index]->id != removedId)
                return;
            const auto root = Root().XamlRoot();
            const auto focused = root ? Input::FocusManager::GetFocusedElement(root) : nullptr;
            const bool focusRow = focused == list || focused == row;
            if (previewId == removedId)
                closePlayer();
            refreshing = true;
            list.SelectedIndex(-1);
            queue.remove(removedId);
            list.Items().RemoveAt(uint32_t(index));
            queueRows.erase(removedId);
            list.SelectedIndex(std::min(index, int(list.Items().Size()) - 1));
            const auto survivor = list.SelectedItem().try_as<ListViewItem>();
            selectedId = survivor ? unbox_value<unsigned>(survivor.Tag()) : 0;
            refreshing = false;
            refreshQueue(focusRow);
            if (queue.entries().empty())
                QueueAddButton().Focus(FocusState::Programmatic);
        }
        else if (action == "remove-completed")
        {
            queue.removeCompleted();
            refreshQueue();
            if (queue.entries().empty())
                QueueAddButton().Focus(FocusState::Programmatic);
        }
        else if (action == "clear")
            confirmClearQueue();
        else if (action == "up" || action == "down")
        {
            const bool up = action == "up";
            const auto button = up ? MoveUpButton() : MoveDownButton();
            if (!button.IsEnabled())
                return;
            const auto list = QueueList();
            const int previous = list.SelectedIndex();
            const int next = previous + (up ? -1 : 1);
            const int edge = up ? 0 : int(queue.entries().size()) - 1;
            const auto root = Root().XamlRoot();
            const auto row = list.SelectedItem();
            const auto focused = root ? Input::FocusManager::GetFocusedElement(root) : nullptr;
            const bool focusRow = focused == row || (next == edge && focused == button);
            queue.move(selectedId, up ? -1 : 1);
            refreshing = true;
            const auto rows = list.Items();
            rows.RemoveAt(uint32_t(previous));
            rows.InsertAt(uint32_t(next), row);
            list.SelectedIndex(next);
            refreshing = false;
            refreshQueue(focusRow);
        }
        else if (action == "start")
        {
            const auto root = Root().XamlRoot();
            const auto focused = root ? Input::FocusManager::GetFocusedElement(root) : nullptr;
            const bool startFocused = focused == StartButton();
            if ((focused == StartInput() || focused == EndInput()) &&
                !commitTimeInput(focused.as<TextBox>()))
                return;
            readSettings();
            if (updateOutputFolderHint())
            {
                const auto folder = OutputDirectory();
                if (folder.Focus(FocusState::Programmatic))
                    folder.SelectAll();
                return;
            }
            playAfterSeek = false;
            if (player)
                player.Pause();
            completedBeforeBatch = std::count_if(queue.entries().begin(), queue.entries().end(),
                [](const auto &entry) { return entry->complete; });
            queue.start(settings);
            lastBatchSummary.clear();
            batchSummaryPending = queue.busy() || queue.status() == "Queue stopped";
            savePreferences();
            refreshQueue();
            updateActiveQueueStatus();
            if (startFocused && PauseButton().IsEnabled())
                PauseButton().Focus(FocusState::Programmatic);
        }
        else if (auto *entry = selected())
        {
            if (action == "play" && player && mediaReady)
            {
                if (playAfterSeek ||
                    player.PlaybackSession().PlaybackState() == MediaPlaybackState::Playing)
                {
                    playAfterSeek = false;
                    player.Pause();
                }
                else
                {
                    if (mediaEnded || entry->cursor >= entry->info.duration)
                        seek(0);
                    playAfterSeek = true;
                }
            }
            else if (action == "rewind")
            {
                playAfterSeek = false;
                if (player)
                    player.Pause();
                seek(0);
            }
            else if (action == "mute" && player)
            {
                previewMuted = !player.IsMuted();
                player.IsMuted(previewMuted);
                MuteButton().Content(box_value(translate(player.IsMuted() ? L"Unmute" : L"Mute")));
            }
            else if (action == "previous" || action == "next")
            {
                playAfterSeek = false;
                if (player)
                    player.Pause();
                double step = 0.04;
                for (auto const &track : entry->info.tracks)
                    if (track.type == cine::Job::MediaType::Video && track.fps > 0)
                    {
                        step = 1 / track.fps;
                        break;
                    }
                seek(entry->cursor + (action == "previous" ? -step : step));
            }
            else if (action == "mark-start" || action == "mark-end")
            {
                if (action == "mark-start")
                    entry->trimStart = entry->cursor;
                else
                    entry->trimEnd = entry->cursor;
                entry->trimEnabled = true;
                refreshTrim();
                refreshQueue();
            }
            else if (action == "reset-range")
            {
                entry->trimEnabled = false;
                entry->trimStart = 0;
                entry->trimEnd = entry->info.duration;
                refreshQueue();
            }
        }
    }
    catch (...)
    {
        reportException();
    }
}

fire_and_forget MainWindow::chooseFiles(bool external, bool fromBrowser)
{
    if (pickerOpen || dialogOpen || queue.busy() || (external && !selected()))
        co_return;
    auto lifetime = get_strong();
    const unsigned id = selectedId;
    pickerOpen = true;
    try
    {
        namespace AppPickers = winrt::Microsoft::Windows::Storage::Pickers;
        AppPickers::FileOpenPicker picker(AppWindow().Id());
        picker.FileTypeFilter().Append(L"*");
        picker.CommitButtonText(translate(external ? L"Add tracks" : L"Add files"));
        picker.SettingsIdentifier(external ? L"ExternalTracks" : fromBrowser ? L"BrowserFiles" : L"SourceFiles");
        picker.SuggestedStartLocation(AppPickers::PickerLocationId::VideosLibrary);
        picker.ViewMode(external ? AppPickers::PickerViewMode::List : AppPickers::PickerViewMode::Thumbnail);
        const auto folder = external ? fs::u8path(selected()->path).parent_path()
                                     : fs::u8path(workspace.mediaDirectory);
        std::error_code folderError;
        if (!folder.empty() && fs::is_directory(folder, folderError))
            picker.SuggestedFolder(to_hstring(folder.u8string()));
        const auto files = co_await picker.PickMultipleFilesAsync();
        if (!closed && !queue.busy() && files && files.Size())
        {
            const bool focusQueue = !external && queue.entries().empty();
            std::vector<std::string> paths;
            for (auto const &file : files)
                paths.push_back(to_string(file.Path()));
            if (external)
            {
                queue.addExternal(id, paths);
                refreshQueue();
            }
            else
                AddFiles(paths, focusQueue);
        }
    }
    catch (...)
    {
        if (!closed)
            reportException();
    }
    pickerOpen = false;
}

fire_and_forget MainWindow::chooseOutput()
{
    if (pickerOpen || dialogOpen || queue.busy())
        co_return;
    auto lifetime = get_strong();
    pickerOpen = true;
    try
    {
        namespace Pickers = Microsoft::Windows::Storage::Pickers;
        Pickers::FolderPicker picker(AppWindow().Id());
        picker.CommitButtonText(translate(L"Use this folder"));
        picker.SettingsIdentifier(L"OutputFolder");
        picker.SuggestedStartLocation(Pickers::PickerLocationId::VideosLibrary);
        const auto *entry = selected();
        const auto start = cine::outputPickerFolder(to_string(OutputDirectory().Text()), entry ? entry->path : "");
        if (!start.empty())
            picker.SuggestedFolder(to_hstring(start));
        if (auto folder = co_await picker.PickSingleFolderAsync();
            folder && !closed && !queue.busy())
        {
            OutputDirectory().Text(folder.Path());
            readSettings();
            refreshQueue();
        }
    }
    catch (...)
    {
        if (!closed)
            reportException();
    }
    pickerOpen = false;
}

void MainWindow::refreshMediaBrowser(const fs::path &requested, bool keepPathOnError, const fs::path &previousFolder)
{
    try
    {
        if (requested.empty())
            throw std::runtime_error("Choose an existing media folder");
        const auto folder = cine::mediaFolderPath(fs::absolute(requested));
        if (!fs::is_directory(folder))
            throw std::runtime_error("Choose an existing media folder");
        const auto [files, total] = cine::listMediaFolder(folder,
            [](const fs::path &path)
            {
                const DWORD attributes = GetFileAttributesW(path.c_str());
                return attributes != INVALID_FILE_ATTRIBUTES &&
                    !(attributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM));
            }, previousFolder);
        const bool truncated = total > files.size();
        BrowserPath().Text(to_hstring(folder.u8string()));
        MediaBrowserList().Items().Clear();
        for (const auto &[path, directory] : files)
        {
            ListViewItem item;
            const auto filename = to_hstring(path.filename().u8string());
            item.Tag(box_value(to_hstring(path.u8string())));
            item.DataContext(box_value(directory));
            Automation::AutomationProperties::SetName(item, filename);
            item.HorizontalContentAlignment(HorizontalAlignment::Stretch);
            item.MinHeight(28);
            item.Padding({7, 3, 7, 3});
            Grid content;
            content.ColumnSpacing(8);
            ColumnDefinition iconColumn;
            iconColumn.Width({24, GridUnitType::Pixel});
            content.ColumnDefinitions().Append(iconColumn);
            ColumnDefinition nameColumn;
            nameColumn.Width({1, GridUnitType::Star});
            content.ColumnDefinitions().Append(nameColumn);
            IconElement icon{nullptr};
            if (directory)
            {
                PathIcon folderIcon;
                Media::PathGeometry outline;
                outline.FillRule(Media::FillRule::EvenOdd);
                const auto addContour = [&](Point start, std::initializer_list<Point> points)
                {
                    Media::PathFigure figure;
                    figure.StartPoint(start);
                    figure.IsClosed(true);
                    Media::PolyLineSegment segment;
                    for (const auto point : points)
                        segment.Points().Append(point);
                    figure.Segments().Append(segment);
                    outline.Figures().Append(figure);
                };
                addContour({0, 2}, {{5, 2}, {7, 4}, {14, 4}, {14, 12}, {0, 12}});
                addContour({1, 3}, {{1, 11}, {13, 11}, {13, 5}, {6.6f, 5}, {4.6f, 3}});
                folderIcon.Data(outline);
                icon = folderIcon;
            }
            else
                icon = SymbolIcon(browserFileSymbol(path));
            icon.Style(themeStyle(L"BrowserFileIcon"));
            Viewbox iconBox;
            iconBox.Style(themeStyle(L"ToolbarSymbol"));
            iconBox.Child(icon);
            content.Children().Append(iconBox);
            FrameworkElement name{nullptr};
            if (directory)
            {
                TextBlock label;
                label.Text(filename);
                label.TextTrimming(TextTrimming::CharacterEllipsis);
                name = label;
            }
            else
                name = queueFileLabel(path, nullptr);
            name.VerticalAlignment(VerticalAlignment::Center);
            Grid::SetColumn(name, 1);
            content.Children().Append(name);
            item.Content(content);
            TextBlock tooltip;
            tooltip.Text(unbox_value<hstring>(item.Tag()));
            tooltip.TextWrapping(TextWrapping::Wrap);
            tooltip.MaxWidth(420);
            ToolTipService::SetToolTip(item, tooltip);
            if (!directory)
            {
                item.CanDrag(true);
                item.DragStarting({get_weak(), &MainWindow::OnMediaDragStarting});
                MenuFlyout menu;
                MenuFlyoutItem add;
                add.Text(to_hstring(cine::browserAddLabel(1)));
                add.Click([weak = get_weak(), row = make_weak(item)](auto const &, auto const &)
                {
                    if (const auto self = weak.get(); self && !self->queue.busy())
                    {
                        if (const auto target = row.get())
                        {
                            if (!target.IsSelected())
                            {
                                const auto selection = self->MediaBrowserList().SelectedItems();
                                selection.Clear();
                                selection.Append(target);
                            }
                            self->addBrowserSelection();
                        }
                    }
                });
                menu.Items().Append(add);
                MenuFlyoutItem reveal;
                reveal.Text(translate(L"Show in File Explorer"));
                reveal.Click([weak = get_weak(), path](auto const &, auto const &)
                {
                    if (const auto self = weak.get())
                        self->openFolder(path.parent_path().u8string(), path.u8string());
                });
                menu.Items().Append(reveal);
                menu.Opening([weak = get_weak(), row = make_weak(item)](auto const &sender, auto const &)
                {
                    const auto self = weak.get();
                    const auto target = row.get();
                    const auto command = sender.as<MenuFlyout>().Items().GetAt(0).as<MenuFlyoutItem>();
                    command.IsEnabled(self && target && !self->queue.busy());
                    const auto count = self && target && target.IsSelected() ? self->selectedBrowserFiles().size() : 1;
                    command.Text(to_hstring(cine::browserAddLabel(count)));
                });
                item.ContextFlyout(menu);
            }
            MediaBrowserList().Items().Append(item);
        }
        BrowserEmptyHint().Visibility(files.empty() ? Visibility::Visible : Visibility::Collapsed);
        BrowserCount().Style(themeStyle(L"ColumnTitle"));
        Automation::AutomationProperties::SetHelpText(BrowserPath(), L"");
        const auto count = cine::mediaFolderSummary(files, total);
        const auto countHelp = to_hstring(cine::mediaFolderSummaryHelp(count, files.empty(), truncated));
        BrowserCount().Text(to_hstring(count));
        BrowserAllFilesButton().Visibility(truncated ? Visibility::Visible : Visibility::Collapsed);
        ToolTipService::SetToolTip(BrowserCount(), box_value(countHelp));
        const bool hasParent = folder != folder.root_path();
        BrowserUpButton().IsEnabled(hasParent);
        BrowserEmptyHint().Text(translate(hasParent ? L"No visible items. Go up or choose another folder."
                                                     : L"No visible items. Choose another folder."));
        workspace.mediaDirectory = folder.u8string();
        BrowserOpenFolderButton().IsEnabled(true);
    }
    catch (const fs::filesystem_error &error)
    {
        showBrowserFolderError(error.what(), keepPathOnError);
    }
    catch (const std::runtime_error &error)
    {
        showBrowserFolderError(error.what(), keepPathOnError);
    }
    catch (...)
    {
        reportException("Media browser: ");
    }
}

void MainWindow::showBrowserFolderError(const std::string &message, bool keepPathOnError)
{
    if (!keepPathOnError)
        BrowserPath().Text(displayText(workspace.mediaDirectory));
    const auto *localizedMessage = cine::ui::tr(message.c_str());
    auto reason = displayText(localizedMessage);
    if (keepPathOnError && !workspace.mediaDirectory.empty())
        reason += translate(L" Correct the path or press Esc to return to the current folder.").c_str();
    const hstring detail(reason);
    BrowserEmptyHint().Visibility(Visibility::Collapsed);
    BrowserCount().Style(themeStyle(L"QueueErrorText"));
    BrowserCount().Text(translate(L"Could not open folder"));
    ToolTipService::SetToolTip(BrowserCount(), box_value(detail));
    Automation::AutomationProperties::SetHelpText(BrowserPath(), translate(L"Could not open folder") + L". " + detail);
    appendLog(cine::ui::formatText("Media browser: {}", {localizedMessage}));
}

std::vector<std::string> MainWindow::selectedBrowserFiles()
{
    std::vector<std::string> paths;
    for (const auto &object : MediaBrowserList().SelectedItems())
    {
        const auto row = object.as<ListViewItem>();
        if (!unbox_value<bool>(row.DataContext()))
            paths.push_back(to_string(unbox_value<hstring>(row.Tag())));
    }
    return paths;
}

void MainWindow::OnMediaBrowserSelectionChanged(
    Windows::Foundation::IInspectable const &, SelectionChangedEventArgs const &)
{
    const auto count = selectedBrowserFiles().size();
    const auto add = BrowserAddButton();
    add.IsEnabled(!queue.busy() && count != 0);
    add.Content(box_value(to_hstring(cine::browserAddLabel(count))));
    Automation::AutomationProperties::SetName(add,
        to_hstring(count < 2 ? cine::browserAddLabel(count) : cine::browserDropCaption(count)));
    const auto help = to_hstring(cine::browserAddHelp(count, MediaBrowserList().SelectedItems().Size(), queue.busy()));
    Automation::AutomationProperties::SetHelpText(add, help);
    ToolTipService::SetToolTip(add, box_value(help));
    BrowserAllFilesButton().IsEnabled(!queue.busy());
}

void MainWindow::addBrowserSelection()
{
    if (!queue.busy())
        if (const auto paths = selectedBrowserFiles(); !paths.empty())
            AddFiles(paths, queue.entries().empty());
}

void MainWindow::reloadMediaBrowser(bool restoreFocus)
{
    const auto list = MediaBrowserList();
    const auto root = list.XamlRoot();
    const auto focused = restoreFocus && root
        ? Input::FocusManager::GetFocusedElement(root).try_as<ListViewItem>() : nullptr;
    uint32_t focusedIndex = 0;
    const auto focusedPath = focused && list.Items().IndexOf(focused, focusedIndex)
        ? unbox_value<hstring>(focused.Tag()) : hstring{};
    std::vector<hstring> selection;
    for (const auto &row : list.SelectedItems())
        selection.push_back(unbox_value<hstring>(row.as<ListViewItem>().Tag()));
    const auto selected = list.SelectedItem().try_as<ListViewItem>();
    const auto folderToKeep = !focusedPath.empty() ? focusedPath :
        selected ? unbox_value<hstring>(selected.Tag()) : hstring{};
    refreshMediaBrowser(fs::u8path(workspace.mediaDirectory), false, fs::u8path(to_string(folderToKeep)));
    ListViewItem focusTarget{nullptr};
    for (const auto &row : list.Items())
    {
        const auto item = row.as<ListViewItem>();
        const auto path = unbox_value<hstring>(item.Tag());
        if (path == focusedPath)
            focusTarget = item;
        if (std::find(selection.begin(), selection.end(), path) != selection.end())
        {
            auto selected = list.SelectedItems();
            uint32_t index = 0;
            if (!selected.IndexOf(row, index))
                selected.Append(row);
        }
    }
    if (!focusTarget)
        focusTarget = list.SelectedItem().try_as<ListViewItem>();
    if (!focusTarget && restoreFocus && list.Items().Size())
        focusTarget = list.Items().GetAt(0).as<ListViewItem>();
    if (focusTarget)
        list.ScrollIntoView(focusTarget);
    if (!restoreFocus)
        return;
    if (focusTarget)
    {
        list.UpdateLayout();
        focusTarget.Focus(FocusState::Keyboard);
    }
    else
        BrowserPath().Focus(FocusState::Keyboard);
}

void MainWindow::OnMediaListKeyDown(
    Windows::Foundation::IInspectable const &, Input::KeyRoutedEventArgs const &args)
{
    if (args.Key() == Windows::System::VirtualKey::F5 &&
        !(GetKeyState(VK_MENU) & 0x8000) && !(GetKeyState(VK_CONTROL) & 0x8000) &&
        !(GetKeyState(VK_SHIFT) & 0x8000))
    {
        args.Handled(true);
        if (!args.KeyStatus().WasKeyDown)
            reloadMediaBrowser(true);
        return;
    }
    if (args.Key() == Windows::System::VirtualKey::Up && (GetKeyState(VK_MENU) & 0x8000)
        && !(GetKeyState(VK_CONTROL) & 0x8000) && !(GetKeyState(VK_SHIFT) & 0x8000))
    {
        args.Handled(true);
        if (!args.KeyStatus().WasKeyDown)
        {
            const auto previousFolder = workspace.mediaDirectory;
            OnAction(BrowserUpButton(), nullptr);
            if (workspace.mediaDirectory == previousFolder)
                return;
            const auto list = MediaBrowserList();
            if (const auto item = list.SelectedItem().try_as<ListViewItem>())
            {
                list.UpdateLayout();
                item.Focus(FocusState::Keyboard);
            }
            else
                BrowserPath().Focus(FocusState::Keyboard);
        }
        return;
    }
    if (args.Key() != Windows::System::VirtualKey::Enter || (GetKeyState(VK_CONTROL) & 0x8000))
        return;
    args.Handled(true);
    if (!args.KeyStatus().WasKeyDown)
    {
        if (MediaBrowserList().SelectedItems().Size() > 1 && BrowserAddButton().IsEnabled())
            addBrowserSelection();
        else
            activateBrowserSelection();
    }
}

void MainWindow::OnBrowserDoubleTapped(
    Windows::Foundation::IInspectable const &, Input::DoubleTappedRoutedEventArgs const &args)
{
    const auto list = MediaBrowserList();
    for (auto element = args.OriginalSource().try_as<DependencyObject>(); element && element != list;
         element = Media::VisualTreeHelper::GetParent(element))
        if (const auto row = element.try_as<ListViewItem>())
        {
            args.Handled(true);
            activateBrowserSelection(row);
            return;
        }
}

void MainWindow::activateBrowserSelection(ListViewItem const &activatedItem)
{
    try
    {
        const auto list = MediaBrowserList();
        auto item = activatedItem;
        if (!item)
        {
            const auto root = list.XamlRoot();
            const auto focused = root ? Input::FocusManager::GetFocusedElement(root).try_as<ListViewItem>() : nullptr;
            uint32_t index = 0;
            item = focused && list.Items().IndexOf(focused, index)
                ? focused : list.SelectedItem().try_as<ListViewItem>();
        }
        if (!item)
            return;
        const auto path = fs::u8path(to_string(unbox_value<hstring>(item.Tag())));
        if (unbox_value<bool>(item.DataContext()))
        {
            refreshMediaBrowser(path);
            if (fs::u8path(workspace.mediaDirectory) != path)
                return;
            if (MediaBrowserList().Items().Size())
            {
                MediaBrowserList().SelectedIndex(0);
                MediaBrowserList().Items().GetAt(0).as<ListViewItem>().Focus(FocusState::Programmatic);
            }
            else
                BrowserPath().Focus(FocusState::Programmatic);
        }
        else
        {
            uint32_t selectionIndex = 0;
            if (!list.SelectedItems().IndexOf(item, selectionIndex))
                list.SelectedItem(item);
            addBrowserSelection();
        }
    }
    catch (...)
    {
        reportException();
    }
}

void MainWindow::OnQueueKeyDown(
    Windows::Foundation::IInspectable const &, Input::KeyRoutedEventArgs const &args)
{
    using Windows::System::VirtualKey;
    if ((GetKeyState(VK_SHIFT) & 0x8000) || (GetKeyState(VK_MENU) & 0x8000))
        return;
    const bool control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    Button command{nullptr};
    if (!control && args.Key() == VirtualKey::Delete)
        command = RemoveButton();
    else if (control && args.Key() == VirtualKey::Up)
        command = MoveUpButton();
    else if (control && args.Key() == VirtualKey::Down)
        command = MoveDownButton();
    if (!command)
        return;
    args.Handled(true);
    if (args.KeyStatus().WasKeyDown || !command.IsEnabled())
        return;
    OnAction(command, nullptr);
    focusQueueSelection(FocusState::Keyboard);
}

void MainWindow::OnBrowserKeyDown(
    Windows::Foundation::IInspectable const &, Input::KeyRoutedEventArgs const &args)
{
    const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    const bool ctrlOrShift = (GetKeyState(VK_CONTROL) & 0x8000) || (GetKeyState(VK_SHIFT) & 0x8000);
    using Windows::System::VirtualKey;
    if (!ctrlOrShift && ((args.Key() == VirtualKey::F5 && !alt) ||
                         (args.Key() == VirtualKey::Up && alt)))
    {
        args.Handled(true);
        if (!args.KeyStatus().WasKeyDown)
        {
            if (args.Key() == VirtualKey::F5)
                reloadMediaBrowser(false);
            else
                OnAction(BrowserUpButton(), nullptr);
            const auto path = BrowserPath();
            path.Select(int32_t(path.Text().size()), 0);
        }
        return;
    }
    if (args.Key() == VirtualKey::Escape)
    {
        const auto path = BrowserPath();
        const auto current = to_hstring(workspace.mediaDirectory);
        if (path.Text() != current)
        {
            if (!current.empty() && BrowserCount().Style() == themeStyle(L"QueueErrorText"))
                reloadMediaBrowser(false);
            else
                path.Text(current);
            path.Select(int32_t(path.Text().size()), 0);
            args.Handled(true);
        }
        return;
    }
    if (args.Key() == Windows::System::VirtualKey::Enter && !(GetKeyState(VK_CONTROL) & 0x8000))
    {
        refreshMediaBrowser(fs::u8path(to_string(BrowserPath().Text())), true);
        args.Handled(true);
    }
}

void MainWindow::OnQueueToolbarSizeChanged(
    Windows::Foundation::IInspectable const &, SizeChangedEventArgs const &)
{
    const auto toolbar = QueueToolbar();
    const auto files = FileActions();
    const auto run = QueueRunActions();
    if (!toolbar || !files || !run || files.ActualWidth() <= 0 || run.ActualWidth() <= 0)
        return;
    const auto padding = toolbar.Padding();
    const auto minimumWidth = files.ActualWidth() + run.ActualWidth() + padding.Left + padding.Right + 10;
    if (queueToolbarMinimumWidth != minimumWidth)
    {
        queueToolbarMinimumWidth = minimumWidth;
        fitWorkspaceColumns(WorkspaceScroll().ActualWidth());
    }
}

void MainWindow::OnWorkspaceSizeChanged(
    Windows::Foundation::IInspectable const &, SizeChangedEventArgs const &args)
{
    if (!Root() || !SettingsColumn())
        return;
    fitWorkspaceColumns(args.NewSize().Width);
    if (QueueRowHeight() && QueueRowHeight().Height().GridUnitType == GridUnitType::Pixel)
        QueueRowHeight().Height({std::min(QueueRowHeight().Height().Value,
                                    MainWorkspaceRow().Height().Value - 295),
            GridUnitType::Pixel});
}

void MainWindow::showCompactPage(CompactPage page)
{
    if (CompactNavigation().Visibility() != Visibility::Visible || compactPage == page)
        return;
    compactPage = page;
    fitWorkspaceColumns(WorkspaceScroll().ActualWidth());
    Root().UpdateLayout();
    WorkspaceScroll().ChangeView(nullptr, 0.0, nullptr, true);
}

void MainWindow::setBrowsersVisible(bool visible)
{
    ShowBrowsers().IsChecked(visible);
    if (!visible && compactPage == CompactPage::Browsers)
        compactPage = CompactPage::Queue;
    fitWorkspaceColumns(WorkspaceScroll().ActualWidth());
    if (!visible && QueuePane().Visibility() == Visibility::Visible)
        focusQueueSelection();
}

void MainWindow::fitWorkspaceColumns(double viewportWidth)
{
    if (viewportWidth <= 0 || !CompactSettingsButton() || !CompactHeader())
        return;
    const bool showBrowser = ShowBrowsers().IsChecked();
    const auto browserMin = showBrowser ? BrowserPanel().MinWidth() : 0;
    constexpr double settingsMin = 296;
    constexpr double editorMin = 430;
    constexpr double workspacePadding = 10;
    const double dividerWidth = showBrowser ? 5 : 0;
    const auto extra = std::max(0.0, viewportWidth - browserMin - settingsMin - editorMin - 15 - dividerWidth);
    const auto browserExtra = showBrowser ? preferredBrowserWidth - browserMin : 0;
    const auto settingsExtra = preferredSettingsWidth - settingsMin;
    const auto requested = browserExtra + settingsExtra;
    const auto scale = requested > extra ? extra / requested : 1.0;
    const auto browserWidth = browserMin + browserExtra * scale;
    const auto settingsWidth = settingsMin + settingsExtra * scale;
    const auto wideEditorWidth = viewportWidth - browserWidth - settingsWidth - 15 - dividerWidth;
    const bool compact = viewportWidth < 1100 || wideEditorWidth < queueToolbarMinimumWidth;
    const bool wasCompact = CompactNavigation().Visibility() == Visibility::Visible;
    const auto xamlRoot = Root().XamlRoot();
    const auto focused = compact != wasCompact && xamlRoot
        ? Input::FocusManager::GetFocusedElement(xamlRoot).try_as<Control>() : nullptr;
    if (compact && !wasCompact)
    {
        for (DependencyObject ancestor = focused; ancestor; ancestor = Media::VisualTreeHelper::GetParent(ancestor))
        {
            if (ancestor == BrowserPanel())
                compactPage = CompactPage::Browsers;
            else if (ancestor == SettingsPane())
                compactPage = CompactPage::Settings;
            else if (ancestor == QueuePane())
                compactPage = CompactPage::Queue;
        }
    }
    if (compact != wasCompact)
    {
        const auto run = QueueRunActions();
        const auto from = compact ? QueueToolbar() : CompactHeader();
        const auto to = compact ? CompactHeader() : QueueToolbar();
        uint32_t index = 0;
        if (from.Children().IndexOf(run, index))
        {
            const bool restoreFocus = focused &&
                (focused == StartButton() || focused == PauseButton() || focused == StopButton());
            const auto focusState = restoreFocus ? focused.FocusState() : FocusState::Unfocused;
            from.Children().RemoveAt(index);
            Grid::SetColumn(run, compact ? 1 : 0);
            to.Children().Append(run);
            if (restoreFocus)
                to.DispatcherQueue().TryEnqueue([weak = get_weak(), control = make_weak(focused), compact, focusState]
                {
                    const auto self = weak.get();
                    const auto button = control.get();
                    if (self && button && button.IsEnabled() &&
                        (self->CompactHeader().Visibility() == Visibility::Visible) == compact)
                        button.Focus(focusState);
                });
        }
    }
    const bool browsersActive = compact && compactPage == CompactPage::Browsers;
    const bool settingsActive = compact && compactPage == CompactPage::Settings;
    const bool queueActive = compact && compactPage == CompactPage::Queue;
    const double minimumHeight = browsersActive ? 425 : settingsActive ? 500 : 590;
    const auto mainHeight = std::max(minimumHeight, WorkspaceScroll().ActualHeight() - workspacePadding);
    MainWorkspaceRow().Height({mainHeight, GridUnitType::Pixel});
    BrowserSplitDivider().IsEnabled(mainHeight >
        MediaBrowserRow().MinHeight() + BrowserSplitRow().Height().Value + PresetBrowserRow().MinHeight() + 1);
    Root().Height(mainHeight + workspacePadding);
    Root().Width(viewportWidth);
    CompactNavigation().Visibility(compact ? Visibility::Visible : Visibility::Collapsed);
    CompactHeader().Visibility(compact ? Visibility::Visible : Visibility::Collapsed);
    CompactBrowsersButton().IsChecked(browsersActive);
    CompactQueueButton().IsChecked(queueActive);
    CompactSettingsButton().IsChecked(settingsActive);
    BrowserPanel().Visibility((!compact && showBrowser) || browsersActive ? Visibility::Visible : Visibility::Collapsed);
    QueuePane().Visibility(!compact || queueActive ? Visibility::Visible : Visibility::Collapsed);
    SettingsPane().Visibility(!compact || settingsActive ? Visibility::Visible : Visibility::Collapsed);
    BrowserDivider().Visibility(!compact && showBrowser ? Visibility::Visible : Visibility::Collapsed);
    SettingsDivider().Visibility(compact ? Visibility::Collapsed : Visibility::Visible);
    SettingsDividerColumn().Width({compact ? 0.0 : 5.0, GridUnitType::Pixel});
    SettingsColumn().MinWidth(compact ? 0 : settingsMin);
    EditorColumn().MinWidth(compact ? 0 : editorMin);
    Grid::SetColumnSpan(BrowserPanel(), compact ? 5 : 1);
    Grid::SetColumn(SettingsPane(), compact ? 0 : 4);
    Grid::SetColumnSpan(SettingsPane(), compact ? 5 : 1);
    if (compact)
    {
        BrowserColumn().Width({0, GridUnitType::Pixel});
        BrowserDividerColumn().Width({0, GridUnitType::Pixel});
        SettingsColumn().Width({0, GridUnitType::Pixel});
        return;
    }
    BrowserDividerColumn().Width({dividerWidth, GridUnitType::Pixel});
    BrowserColumn().Width({browserWidth, GridUnitType::Pixel});
    SettingsColumn().Width({settingsWidth, GridUnitType::Pixel});
}

void MainWindow::OnWorkspaceDrag(Windows::Foundation::IInspectable const &sender,
    Controls::Primitives::DragDeltaEventArgs const &args)
{
    const auto pane = unbox_value<hstring>(sender.as<FrameworkElement>().Tag());
    if (pane == L"browser-split")
    {
        const auto media = MediaBrowserRow();
        const auto presets = PresetBrowserRow();
        const auto availableHeight = media.ActualHeight() + presets.ActualHeight();
        const auto maximum = availableHeight - presets.MinHeight();
        if (maximum <= media.MinHeight())
            return;
        const auto height = std::clamp(media.ActualHeight() + args.VerticalChange(), media.MinHeight(), maximum);
        media.Height({height, GridUnitType::Star});
        presets.Height({availableHeight - height, GridUnitType::Star});
        return;
    }
    const double availableWidth = Root().ActualWidth() - 15 - BrowserDividerColumn().ActualWidth();
    if (pane == L"queue")
    {
        QueueRowHeight().Height({std::clamp(QueueRowHeight().ActualHeight() + args.VerticalChange(),
                                     240.0, std::max(240.0, QueuePane().ActualHeight() - 285)),
            GridUnitType::Pixel});
        return;
    }
    const auto browserWidth = BrowserColumn().ActualWidth();
    if (BrowserPanel().Visibility() == Visibility::Visible)
        preferredBrowserWidth = browserWidth;
    preferredSettingsWidth = SettingsColumn().ActualWidth();
    if (pane == L"sidebar")
        preferredBrowserWidth = std::clamp(preferredBrowserWidth + args.HorizontalChange(),
            BrowserPanel().MinWidth(), std::max(BrowserPanel().MinWidth(),
                availableWidth - preferredSettingsWidth - EditorColumn().MinWidth()));
    else
        preferredSettingsWidth = std::clamp(preferredSettingsWidth - args.HorizontalChange(),
            SettingsColumn().MinWidth(), std::max(SettingsColumn().MinWidth(),
                availableWidth - browserWidth - EditorColumn().MinWidth()));
    fitWorkspaceColumns(WorkspaceScroll().ActualWidth());
}

fire_and_forget MainWindow::chooseMediaFolder()
{
    if (pickerOpen || dialogOpen)
        co_return;
    auto lifetime = get_strong();
    pickerOpen = true;
    try
    {
        FolderPicker picker;
        picker.FileTypeFilter().Append(L"*");
        check_hresult(picker.as<IInitializeWithWindow>()->Initialize(hwnd));
        if (auto folder = co_await picker.PickSingleFolderAsync(); folder && !closed)
            refreshMediaBrowser(fs::u8path(to_string(folder.Path())));
    }
    catch (...)
    {
        if (!closed)
            reportException();
    }
    pickerOpen = false;
}

namespace
{
constexpr wchar_t mediaBrowserDragFormat[] = L"CineEncoder.MediaBrowserPaths";
}

void MainWindow::OnMediaDragStarting(UIElement const &sender, DragStartingEventArgs const &args)
{
    if (queue.busy())
    {
        args.Cancel(true);
        return;
    }
    const auto row = sender.as<ListViewItem>();
    const auto files = row.IsSelected() ? selectedBrowserFiles()
                                       : std::vector<std::string>{to_string(unbox_value<hstring>(row.Tag()))};
    std::wstring paths;
    for (const auto &file : files)
    {
        paths += to_hstring(file);
        paths += L'\n';
    }
    if (paths.empty())
        args.Cancel(true);
    else
    {
        args.AllowedOperations(DataPackageOperation::Copy);
        args.Data().RequestedOperation(DataPackageOperation::Copy);
        args.Data().Properties().Title(to_hstring(cine::browserDropCaption(files.size())));
        args.Data().SetData(mediaBrowserDragFormat, box_value(hstring(paths)));
    }
}

void MainWindow::OnDragOver(Windows::Foundation::IInspectable const &, DragEventArgs const &args)
{
    const auto data = args.DataView();
    const bool fromBrowser = data.Contains(mediaBrowserDragFormat);
    const bool canAdd = !queue.busy() && (data.Contains(StandardDataFormats::StorageItems()) || fromBrowser);
    QueueDropOutline().Visibility(canAdd ? Visibility::Visible : Visibility::Collapsed);
    if (canAdd)
    {
        args.AcceptedOperation(DataPackageOperation::Copy);
        const auto caption = fromBrowser ? data.Properties().Title() : hstring{};
        args.DragUIOverride().Caption(caption.empty() ? to_hstring(cine::browserDropCaption(0)) : caption);
    }
    else
        args.AcceptedOperation(DataPackageOperation::None);
}

void MainWindow::OnQueueDragLeave(Windows::Foundation::IInspectable const &, DragEventArgs const &)
{
    QueueDropOutline().Visibility(Visibility::Collapsed);
}

fire_and_forget MainWindow::OnDrop(
    Windows::Foundation::IInspectable const &, DragEventArgs const &args)
{
    QueueDropOutline().Visibility(Visibility::Collapsed);
    const auto data = args.DataView();
    const bool fromBrowser = data.Contains(mediaBrowserDragFormat);
    if (queue.busy() || (!fromBrowser && !data.Contains(StandardDataFormats::StorageItems())))
        co_return;
    auto lifetime = get_strong();
    auto deferral = args.GetDeferral();
    try
    {
        std::vector<std::string> paths;
        std::size_t ignored = 0;
        if (fromBrowser)
        {
            const auto payload = unbox_value<hstring>(co_await data.GetDataAsync(mediaBrowserDragFormat));
            std::istringstream lines(to_string(payload));
            for (std::string path; std::getline(lines, path);)
                if (!path.empty())
                    paths.push_back(std::move(path));
        }
        else
        {
            const auto items = co_await data.GetStorageItemsAsync();
            for (const auto &item : items)
                if (item.IsOfType(StorageItemTypes::File))
                    paths.push_back(to_string(item.Path()));
            ignored = items.Size() - paths.size();
        }
        if (!closed && !queue.busy())
        {
            if (!paths.empty())
                AddFiles(paths, queue.entries().empty(), ignored);
            else
                showError(cine::ui::tr(cine::queueDropHint));
        }
    }
    catch (...)
    {
        if (!closed)
            reportException();
    }
    deferral.Complete();
}

fire_and_forget MainWindow::openOutputFile(std::string path)
{
    auto lifetime = get_strong();
    try
    {
        const auto file = co_await StorageFile::GetFileFromPathAsync(fs::u8path(path).wstring());
        if (!closed && !(co_await Windows::System::Launcher::LaunchFileAsync(file)))
            throw std::runtime_error(cine::ui::tr("Windows could not open the file."));
    }
    catch (...)
    {
        if (!closed)
            reportException(cine::ui::formatText("Could not open {}.", {path}) + "\n");
    }
}

fire_and_forget MainWindow::openFolder(std::string directory, std::string selectedFile)
{
    auto lifetime = get_strong();
    try
    {
        const auto folder = co_await StorageFolder::GetFolderFromPathAsync(fs::u8path(directory).wstring());
        Windows::System::FolderLauncherOptions options;
        if (!selectedFile.empty())
        {
            const auto item = co_await StorageFile::GetFileFromPathAsync(fs::u8path(selectedFile).wstring());
            options.ItemsToSelect().Append(item);
        }
        if (!closed && !(co_await Windows::System::Launcher::LaunchFolderAsync(folder, options)))
            throw std::runtime_error(cine::ui::tr("File Explorer could not open the folder."));
    }
    catch (...)
    {
        if (!closed)
            reportException((selectedFile.empty() ? cine::ui::formatText("Could not open {}.", {directory})
                : cine::ui::formatText("Could not show {} in its folder.", {selectedFile})) + "\n");
    }
}

fire_and_forget MainWindow::confirmClearQueue()
{
    if (dialogOpen || pickerOpen || queue.busy() || queue.entries().empty())
        co_return;
    auto lifetime = get_strong();
    dialogOpen = true;
    try
    {
        ContentDialog dialog;
        dialog.XamlRoot(Root().XamlRoot());
        dialog.Title(box_value(translate(L"Clear all queued jobs?")));
        dialog.Content(box_value(translate(L"This removes the jobs and their per-file settings from the queue.")));
        dialog.PrimaryButtonText(translate(L"Clear queue"));
        dialog.CloseButtonText(translate(L"Cancel"));
        dialog.DefaultButton(ContentDialogButton::Close);
        if (co_await dialog.ShowAsync() == ContentDialogResult::Primary && !closed && !queue.busy())
        {
            queue.clear();
            refreshQueue();
            QueueAddButton().Focus(FocusState::Programmatic);
        }
    }
    catch (...)
    {
        if (!closed)
            reportException();
    }
    dialogOpen = false;
}

fire_and_forget MainWindow::showAbout()
{
    if (dialogOpen || pickerOpen)
        co_return;
    auto lifetime = get_strong();
    dialogOpen = true;
    try
    {
        const auto dialog = AboutDialog();
        dialog.XamlRoot(Root().XamlRoot());
        const auto heading = translate(L"About Cine Encoder");
        AboutHeading().Text(heading);
        Automation::AutomationProperties::SetName(dialog, heading);
        AboutVersion().Text(to_hstring(std::string(cine::ui::tr("Version")) + " " CINE_ENCODER_VERSION));
        AboutDescription().Text(to_hstring(cine::ui::tr(CINE_ENCODER_DESCRIPTION)));
        AboutCopyright().Text(to_hstring(CINE_ENCODER_COPYRIGHT));
        AboutLicense().Text(to_hstring(CINE_ENCODER_LICENSE));
        AboutGitHub().NavigateUri(Uri(to_hstring(CINE_ENCODER_WEBSITE_URL)));
        AboutSupport().NavigateUri(Uri(to_hstring(CINE_ENCODER_DONATE_URL)));
        const auto support = translate(L"Support development");
        AboutSupportLabel().Text(support);
        Automation::AutomationProperties::SetName(AboutSupport(), support);
        dialog.CloseButtonText(translate(L"Close"));
        co_await dialog.ShowAsync();
    }
    catch (...)
    {
        if (!closed)
            reportException();
    }
    dialogOpen = false;
}

fire_and_forget MainWindow::confirmClose()
{
    if (dialogOpen)
        co_return;
    auto lifetime = get_strong();
    dialogOpen = true;
    try
    {
        ContentDialog dialog;
        dialog.XamlRoot(Root().XamlRoot());
        dialog.Title(box_value(translate(L"Stop encoding and close?")));
        dialog.Content(box_value(translate(
            L"The current unfinished output will be removed. Completed files will be kept.")));
        dialog.PrimaryButtonText(translate(L"Stop and close"));
        dialog.CloseButtonText(translate(L"Keep encoding"));
        if (co_await dialog.ShowAsync() == ContentDialogResult::Primary)
        {
            closePending = true;
            playAfterSeek = false;
            if (player)
                player.Pause();
            queue.stop();
            setBusy();
        }
    }
    catch (...)
    {
        reportException();
    }
    dialogOpen = false;
}

void MainWindow::savePreferences()
{
    if (configDirectory.empty() || smokeTest)
        return;
    try
    {
        rememberWindowGeometry();
        if (!queue.busy())
            readSettings();
        workspace.save((configDirectory / L"settings.xml").u8string(), settings);
    }
    catch (...)
    {
        reportException();
    }
}

void MainWindow::restoreWindowGeometry()
{
    const auto &bounds = workspace.geometry;
    if (!bounds.valid())
        return;
    WINDOWPLACEMENT placement{sizeof(WINDOWPLACEMENT)};
    placement.showCmd = bounds.maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
    placement.rcNormalPosition = {
        bounds.x, bounds.y, bounds.x + bounds.width, bounds.y + bounds.height};
    // Keep WINDOWPLACEMENT's workspace coordinates; Windows handles removed monitors.
    if (!SetWindowPlacement(hwnd, &placement))
        check_win32(false);
}

void MainWindow::rememberWindowGeometry()
{
    WINDOWPLACEMENT placement{sizeof(WINDOWPLACEMENT)};
    if (!GetWindowPlacement(hwnd, &placement))
        check_win32(false);
    const auto &rect = placement.rcNormalPosition;
    auto &bounds = workspace.geometry;
    bounds.x = rect.left;
    bounds.y = rect.top;
    bounds.width = rect.right - rect.left;
    bounds.height = rect.bottom - rect.top;
    if (placement.showCmd != SW_SHOWMINIMIZED)
        bounds.maximized = placement.showCmd == SW_SHOWMAXIMIZED;
}
} // namespace winrt::CineEncoder::implementation
