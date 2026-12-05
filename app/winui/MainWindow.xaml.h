// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "MainWindow.g.h"
#include "core/queue.h"
#include "preferences.h"
#include <map>
#include <optional>
#include <unordered_set>
#include <winrt/Windows.UI.ViewManagement.h>

namespace winrt::CineEncoder::implementation
{
struct MainWindow : MainWindowT<MainWindow>
{
    explicit MainWindow(bool smoke = false);
    ~MainWindow();
    void AddFiles(const std::vector<std::string> &paths, bool focusQueue = false, std::size_t skipped = 0);
    void OpenFiles(std::vector<std::string> paths);
    bool IsClosing() const noexcept { return closePending || closed; }
    void StartSmokeTest();
    void CheckLocalization(std::string_view locale);
    void OnWorkspaceSizeChanged(winrt::Windows::Foundation::IInspectable const &,
        winrt::Microsoft::UI::Xaml::SizeChangedEventArgs const &args);
    void OnQueueToolbarSizeChanged(Windows::Foundation::IInspectable const &,
        Microsoft::UI::Xaml::SizeChangedEventArgs const &);
    void OnAction(
        Windows::Foundation::IInspectable const &, Microsoft::UI::Xaml::RoutedEventArgs const &);
    void OnSelectionChanged(Windows::Foundation::IInspectable const &,
        Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const &);
    void OnSettingCategory(Windows::Foundation::IInspectable const &,
        Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const &);
    void OnPresetSearch(Windows::Foundation::IInspectable const &,
        Microsoft::UI::Xaml::Controls::TextChangedEventArgs const &);
    void OnPresetSearchKeyDown(Windows::Foundation::IInspectable const &,
        Microsoft::UI::Xaml::Input::KeyRoutedEventArgs const &);
    void OnOutputPathChanged(Windows::Foundation::IInspectable const &,
        Microsoft::UI::Xaml::Controls::TextChangedEventArgs const &);
    void OnInputEnter(Windows::Foundation::IInspectable const &,
        Microsoft::UI::Xaml::Input::KeyRoutedEventArgs const &);
    void OnPresetSelectionChanged(Microsoft::UI::Xaml::Controls::TreeView const &,
        Microsoft::UI::Xaml::Controls::TreeViewSelectionChangedEventArgs const &);
    void OnPresetRowContextChanged(Microsoft::UI::Xaml::FrameworkElement const &,
        Microsoft::UI::Xaml::DataContextChangedEventArgs const &);
    void OnPresetInvoked(Microsoft::UI::Xaml::Controls::TreeView const &,
        Microsoft::UI::Xaml::Controls::TreeViewItemInvokedEventArgs const &);
    void OnSettingsChanged(
        Windows::Foundation::IInspectable const &, Microsoft::UI::Xaml::RoutedEventArgs const &);
    void OnQueueKeyDown(Windows::Foundation::IInspectable const &,
        Microsoft::UI::Xaml::Input::KeyRoutedEventArgs const &);
    void OnBrowserKeyDown(Windows::Foundation::IInspectable const &,
        Microsoft::UI::Xaml::Input::KeyRoutedEventArgs const &);
    void OnMediaBrowserSelectionChanged(Windows::Foundation::IInspectable const &,
        Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const &);
    void OnMediaListKeyDown(Windows::Foundation::IInspectable const &,
        Microsoft::UI::Xaml::Input::KeyRoutedEventArgs const &);
    void OnBrowserDoubleTapped(Windows::Foundation::IInspectable const &,
        Microsoft::UI::Xaml::Input::DoubleTappedRoutedEventArgs const &);
    void OnWorkspaceDrag(Windows::Foundation::IInspectable const &,
        Microsoft::UI::Xaml::Controls::Primitives::DragDeltaEventArgs const &);
    void OnSeek(Windows::Foundation::IInspectable const &,
        Microsoft::UI::Xaml::Controls::Primitives::RangeBaseValueChangedEventArgs const &);
    void OnTrimEnabled(
        Windows::Foundation::IInspectable const &, Microsoft::UI::Xaml::RoutedEventArgs const &);
    void OnTimeChanged(
        Windows::Foundation::IInspectable const &, Microsoft::UI::Xaml::RoutedEventArgs const &);
    void OnMediaDragStarting(Microsoft::UI::Xaml::UIElement const &,
        Microsoft::UI::Xaml::DragStartingEventArgs const &);
    void OnDragOver(
        Windows::Foundation::IInspectable const &, Microsoft::UI::Xaml::DragEventArgs const &);
    void OnQueueDragLeave(Windows::Foundation::IInspectable const &,
        Microsoft::UI::Xaml::DragEventArgs const &);
    fire_and_forget OnDrop(
        Windows::Foundation::IInspectable const &, Microsoft::UI::Xaml::DragEventArgs const &);

private:
    static void styleWorkspaceCheckBox(Microsoft::UI::Xaml::Controls::CheckBox const &checkBox);
    static void styleSingleLineInput(Microsoft::UI::Xaml::Controls::Control const &input,
                                     bool compact = false);

    struct Field
    {
        std::function<std::string()> read;
        std::function<void(const std::string &)> write;
    };

    cine::Queue queue;
    cine::EncodingSettings settings;
    cine::winui::WorkspacePreferences workspace;
    std::map<std::string, Field> fields;
    std::map<std::string, Microsoft::UI::Xaml::Controls::Control> settingControls;
    std::vector<Microsoft::UI::Xaml::Controls::StackPanel> settingGroups;
    std::vector<std::string> settingSectionIds;
    void selectExportSection(std::string_view id);
    std::vector<double> settingScrollOffsets;
    Microsoft::UI::Xaml::Controls::TextBlock resizeHint{nullptr}, cropErrorHint{nullptr};
    Microsoft::UI::Xaml::Controls::Button audioContainerLink{nullptr}, subtitleContainerLink{nullptr};
    Microsoft::UI::Xaml::Controls::Button resetCrop{nullptr};
    Microsoft::UI::Xaml::Controls::TextBlock audioCopyHint{nullptr}, audioExportHint{nullptr}, subtitleExportHint{nullptr};
    Microsoft::UI::Xaml::Controls::Button resetAudioProcessing{nullptr};
    std::vector<std::pair<Microsoft::UI::Xaml::Controls::TreeViewNode, std::string>> presetNodes;
    std::map<winrt::hstring, bool> presetExpansion;
    bool presetsFiltered = false;
    bool presetSearchQueued = false;
    hstring renderedPresetQuery;
    bool revealPresetAfterSearch = false;
    struct QueueRowControls
    {
        Microsoft::UI::Xaml::Controls::ListViewItem item;
        Microsoft::UI::Xaml::Controls::ProgressBar progress;
        Microsoft::UI::Xaml::Controls::TextBlock state, metadata, eta;
        Microsoft::UI::Xaml::Controls::StackPanel details;
        std::filesystem::path destination;
        bool retainedOutput, sourceReady;
        std::string sourceFolder;
    };
    std::map<unsigned, QueueRowControls> queueRows;
    double preferredBrowserWidth = 326;
    double preferredSettingsWidth = 360;
    void fitWorkspaceColumns(double viewportWidth);
    enum class CompactPage { Browsers, Queue, Settings };
    CompactPage compactPage = CompactPage::Queue;
    double queueToolbarMinimumWidth = 0;
    void showCompactPage(CompactPage page);
    void setBrowsersVisible(bool visible);
    std::string activePreset = "Custom settings";
    bool writingSettings = false;
    Microsoft::UI::Dispatching::DispatcherQueueTimer timer{nullptr};
    Windows::Media::Playback::MediaPlayer player{nullptr};
    std::filesystem::path configDirectory;
    std::shared_ptr<std::atomic<bool>> previewCancellation;
    bool streamingPreview = false;
    HWND hwnd = nullptr;
    std::vector<std::string> filesOpenedDuringBatch;
    unsigned selectedId = 0, previewId = 0, previewRevision = 0;
    std::unordered_set<unsigned> failedPreviews;
    unsigned queueStartJob = 0;
    bool refreshing = false, updatingTime = false, mediaReady = false, mediaEnded = false,
         seeking = false, previewMuted = false;
    bool closed = false, allowClose = false, closePending = false, dialogOpen = false,
         pickerOpen = false;
    bool smokeTest = false, smokePlayback = false, smokePreviewUnavailable = false;
    bool smokeBatch = false, smokeBatchFailure = false, smokeBatchStarted = false;
    bool smokeStopBatch = false;
    bool smokeCompletedOutputMenuChecked = false;
    bool smokePreviewRetried = false;
    bool smokeRemoveUnreadable = false;
    bool smokeRemoveFirst = false, smokeRemoveFirstFromMenu = false;
    bool smokeRemoveAfterPreview = false;
    unsigned smokePreviewRemovalStep = 0, smokePreviewFailureId = 0;
    bool smokeInteractive = false, smokeExternalTracks = false, smokeExternalQueued = false;
    bool playAfterSeek = false;
    std::chrono::steady_clock::time_point seekStarted{};
    double seekTarget = 0;
    unsigned smokeTicks = 0;
    std::optional<double> smokeSeekTarget;
    std::optional<double> pendingSeek;
    std::string logText;
    bool batchSummaryPending = false;
    std::size_t completedBeforeBatch = 0;
    std::string lastBatchSummary;
    std::string transientStatus;
    std::chrono::steady_clock::time_point transientStatusUntil{};
    void showTransientStatus(std::string message, hstring const &activity);

    cine::QueueEntry *selected()
    {
        return queue.find(selectedId);
    }

    void tick();
    void refreshQueue(bool focusQueue = false);
    winrt::fire_and_forget showAppSettings();
    Microsoft::UI::Xaml::Controls::ScrollViewer queueScrollViewer();
    void focusQueueSelection(Microsoft::UI::Xaml::FocusState state = Microsoft::UI::Xaml::FocusState::Programmatic);
    void updateQueueProgress(const cine::QueueEntry &entry);
    void updateActiveQueueStatus();
    Windows::UI::ViewManagement::UISettings::TextScaleFactorChanged_revoker exportTextScaleChanged;
    void selectionChanged();
    void refreshTracks();
    void updateSourceTrackSummary(const cine::QueueEntry &entry);
    void refreshTrim();
    bool commitTimeInput(Microsoft::UI::Xaml::Controls::TextBox const &input);
    void updateQueueRowMetadata(const cine::QueueEntry &entry);
    void updatePosition(double seconds);
    void updatePlayButton(bool playing);
    void setBusy();
    void seek(double seconds);
    void handlePreviewException();
    void rememberPreviewFailure();
    void showPreviewUnavailable();
    void closePlayer();
    fire_and_forget loadPreview(std::string path, unsigned id, unsigned revision,
        bool fallback = false);
    void startStreamingPreview(std::string path, unsigned id);
    fire_and_forget chooseFiles(bool external, bool fromBrowser = false);
    fire_and_forget chooseOutput();
    fire_and_forget chooseMediaFolder();
    fire_and_forget captureWorkspace();
    fire_and_forget captureLocalizedWorkspace(std::filesystem::path path);
    fire_and_forget checkLocalizedPresetSearch(hstring query, std::size_t expectedCount);
    void checkBatchSmoke();
    fire_and_forget confirmClose();
    fire_and_forget showAbout();
    fire_and_forget confirmClearQueue();
    fire_and_forget savePreset();
    fire_and_forget transferPreset(bool importing);
    void saveUserPreset(const std::filesystem::path &path);
    void deleteUserPreset(const std::filesystem::path &path);
    void scrollToSelectedPreset();
    fire_and_forget deletePreset();
    fire_and_forget openFolder(std::string directory, std::string selectedFile = {});
    fire_and_forget openOutputFile(std::string path);
    void buildSettings();
    void readSettings();
    void writeSettings();
    void refreshEncodingChoices(bool updateValues = true);
    void refreshPresets();
    static bool presetSearchMatches(const std::string &text, const std::vector<std::string> &terms);
    const std::string *selectedUserPreset();
    void updatePresetActions();
    void updatePresetSummary();
    bool updateOutputFolderHint();
    void loadPreset();
    void applySinglePresetSearchResult();
    void refreshMediaBrowser(const std::filesystem::path &path, bool keepPathOnError = false,
        const std::filesystem::path &previousFolder = {});
    void reloadMediaBrowser(bool restoreFocus);
    void showBrowserFolderError(const std::string &message, bool keepPathOnError);
    std::vector<std::string> selectedBrowserFiles();
    void addBrowserSelection();
    void activateBrowserSelection(Microsoft::UI::Xaml::Controls::ListViewItem const &item = nullptr);
    void savePreferences();
    void restoreWindowGeometry();
    void rememberWindowGeometry();
    void showError(const std::string &message);
    std::wstring noticeLogHeading;
    void displayError(const std::string &message, bool batchFailure = false, std::string_view logEntry = {});
    void reportException(const std::string &context = {});
    void appendLog(const std::string &message);
};
} // namespace winrt::CineEncoder::implementation

namespace winrt::CineEncoder::factory_implementation
{
struct MainWindow : MainWindowT<MainWindow, implementation::MainWindow>
{
};
} // namespace winrt::CineEncoder::factory_implementation
