// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "presets.h"
#include "playback.h"
#include "core/media.h"
#include "core/worker.h"
#include "queue_feedback.h"
#include <gtk/gtk.h>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

namespace cine::gtk
{
class Window
{
public:
    explicit Window(GtkApplication *app);
    ~Window();

    GtkWidget *widget() const
    {
        return window;
    }

    void addFiles(const std::vector<std::string> &paths, std::size_t skipped = 0);
    void openFiles(std::vector<std::string> paths);

private:
    struct Selection
    {
        Track track;
        int input = 0;
        bool enabled = true;
    };

    struct Entry
    {
        unsigned id;
        std::string path, state = "Reading…", output;
        std::string inspectionError;
        MediaInfo info;
        Image poster;
        std::vector<std::string> inputs;
        std::vector<double> inputDurations;
        std::vector<Selection> tracks;
        bool ready = false, done = false;
        bool trimEnabled = false;
        double trimStart = 0, trimEnd = 0, cursor = 0;
        double progress = 0;
        float remaining = 0;
        unsigned loading = 0;
    };

    struct Inspection
    {
        unsigned id;
        std::string path;
        bool external;
    };

    struct Inspected
    {
        Inspection request;
        MediaInfo info;
        Image poster;
        std::string error;
    };

    struct Pending
    {
        unsigned id;
        Job job;
        std::string output, directory;
        bool twoPass;
    };

    GtkWidget *window = nullptr, *queueView, *tracksView, *trackSourceName, *preview, *notebook;
    GtkWidget *settingsBox, *fileButtons, *trackButtons, *startButton, *pauseButton, *stopButton,
        *status, *queueEmpty, *queueHint, *startMenuItem, *clearQueueMenuItem, *removeCompletedMenuItem;
    GtkWidget *outputPickerMenuItem, *useSourceFoldersMenuItem, *pauseMenuItem, *stopMenuItem;
    GtkWidget *appSettingsMenuItem;
    GtkWidget *resetOutputFolderButton = nullptr;
    GtkWidget *queueStartTrackAction = nullptr;
    QueueStartTarget queueStartTarget;
    GtkWidget *addFilesMenuItem, *removeSourceMenuItem, *moveUpMenuItem, *moveDownMenuItem;
    GtkWidget *selectUnreadableMenuItem, *selectFailedMenuItem, *focusActiveJobMenuItem;
    GtkWidget *applyPresetMenuItem, *savePresetMenuItem, *showAppliedPresetMenuItem;
    GtkWidget *importPresetMenuItem, *exportPresetMenuItem;
    GtkWidget *presetTransferButton, *exportPresetPanelItem;
    GtkWidget *activePresetLabel = nullptr, *showBrowsersMenu = nullptr, *exportContainerLabel = nullptr;
    GtkWidget *exportSettingsState = nullptr;
    GtkWidget *resizeHint = nullptr, *cropErrorHint = nullptr, *resetCrop = nullptr;
    GtkWidget *audioContainerLink = nullptr, *subtitleContainerLink = nullptr;
    GtkWidget *videoCopyHint = nullptr, *audioCopyHint = nullptr, *audioExportHint = nullptr, *subtitleExportHint = nullptr;
    GtkWidget *resetAudioProcessing = nullptr;
    GtkWidget *savePresetButton, *deletePresetButton;
    GtkWidget *appliedPresetCaption = nullptr;
    GtkWidget *outputFolderMenuItem = nullptr, *sourceRangeMenuItem = nullptr, *sourceTracksMenuItem = nullptr;
    GtkWidget *outputFileMenuItem = nullptr, *copyOutputPathMenuItem = nullptr;
    GtkWidget *queueLogMenuItem = nullptr;
    GtkWidget *addFilesButton, *removeButton, *moveUpButton, *moveDownButton;
    GtkWidget *addTracksButton, *openSourceButton, *copySourcePathButton;
    GtkWidget *browserAddButton, *browserAllFilesButton, *outputFolderHint, *presetEmpty, *presetScroll;
    GtkWidget *splitBox, *splitPosition, *splitStart, *splitEnd, *splitEnabled, *splitRangeSummary;
    GtkWidget *sourceTimeline, *sourcePosition, *sourcePlayback, *sourcePlay, *sourceMute;
    GtkWidget *previewRetryButton;
    GtkWidget *browserEmptyHint, *browserUpButton, *browserOpenFolderButton;
    GtkWidget *presetView, *presetSearch, *mediaBrowser, *browserPath, *browserCount, *queueHeading;
    GtkWidget *workspaceSplit, *rightSplit, *leftSplit, *settingsSplit, *settingsCategory;
    GtkWidget *workspaceScroll, *workspacePages, *workspaceNavigation, *exportPanel;
    bool compactWorkspace = false;
    guint workspaceFitTick = 0;
    GtkWidget *compactPage = nullptr;
    GtkWidget *compactButtons[3]{};
    bool syncingCompactButtons = false;
    GtkWidget *queueToolbar, *queueRunSlot, *runButtons;
    bool wideBrowsersVisible = true, syncingBrowsersMenu = false;
    int browserPaneWidth = 326, exportPaneWidth = 365;
    int savedWideToolbarOverhead = 0;
    int wideToolbarOverhead() const;
    bool needsCompactWorkspace(int width) const;
    void scheduleWorkspaceFit();
    void fitWorkspace(int width);
    void showWorkspaceSection(GtkWidget *section);
    GtkWidget *errorBanner, *errorMessage, *errorAction;
    bool errorShowsBatchFailure = false;
    std::string errorLogMessage;
    GtkTreeStore *presetModel = nullptr;
    GtkListStore *browserModel = nullptr;
    bool writingSettings = false, refreshingPresets = false, settingsPanePositioned = false;
    std::map<std::string, bool> presetExpansion;
    GtkListStore *queueModel = nullptr, *tracksModel = nullptr;
    GtkWidget *logView = nullptr;
    GtkWidget *logEmpty = nullptr;
    GtkWidget *tracksEmptyHint = nullptr;
    GtkWidget *copyLogButton = nullptr, *logCopyStatus = nullptr;
    GtkWidget *latestLogButton = nullptr;
    GtkTextBuffer *logBuffer = nullptr;
    GtkTextMark *logEnd = nullptr;
    std::map<std::string, GtkWidget *> controls;
    std::vector<std::unique_ptr<Entry>> entries;
    std::vector<std::string> filesOpenedDuringBatch;
    std::size_t batchSize = 0, completedBeforeBatch = 0;
    std::deque<Pending> pending;
    std::unique_ptr<Pending> current;
    Settings settings;
    WorkspaceState workspace;
    Worker worker;
    Playback playback;
    unsigned nextId = 1;
    unsigned splitId = 0;
    unsigned tracksSourceId = 0;
    GtkWidget *trackExportSettingsButton, *audioSubtitleSettingsMenuItem;
    guint timer = 0, playbackTimer = 0, geometryIdle = 0;
    bool updatingSplit = false, refreshingQueue = false;
    std::string previewError;
    bool paused = false, stopping = false, closing = false, secondPass = false;
    std::atomic<int> percent{0};
    std::atomic<float> remaining{0};
    std::mutex eventsMutex, inspectMutex;
    std::condition_variable inspectCondition;
    std::deque<Inspection> inspections;
    std::deque<Inspected> inspected;
    std::string logs;
    std::atomic<bool> shutdown{false};
    std::thread inspector;
    void build();
    void restoreWindowGeometry();
    void rememberWindowGeometry();
    GtkWidget *buildTitlebar();
    GtkWidget *buildErrorBanner();
    GtkWidget *buildMediaBrowser();
    GtkWidget *buildPresetBrowser();
    GtkWidget *buildMenu();
    void styleWorkspace();
    void refreshPresetBrowser(bool revealApplied = false);
    void applyBrowserPreset();
    void refreshMediaBrowser(const std::string &path, bool keepPathOnError = false,
        const std::filesystem::path &previousFolder = {});
    void reloadMediaBrowser();
    std::vector<std::string> selectedBrowserFiles();
    void updateBrowserAddAvailability();
    void addBrowserSelection();
    void chooseMediaFolder();
    void buildSettings(GtkWidget *tabs);
    void buildSplitter();
    void refreshSplitter();
    void seekPreview(double seconds);
    void stepPreview(int direction);
    void editTrim();
    void markTrim(bool end);
    GtkWidget *videoSurface(const char *name, int width, int height);
    GtkWidget *iconButton(const char *icon, const char *caption, GCallback callback);
    GtkWidget *playbackControls();
    void buildSourcePreview(GtkWidget *media);
    void pollPlayback();
    void updatePosition();
    void moveSelected(int direction);
    void inspectLoop();
    void enqueueInspection(unsigned id, const std::string &path, bool external);
    bool poll();
    void chooseFiles(bool external = false, bool fromBrowser = false);
    void chooseOutput();
    void buildQueueMenu();
    void openLocalPath(const std::string &path);
    void copySourcePath();
    void removeSelected();
    void clearQueue();
    void selectionChanged();
    void updateQueueEditActions(bool busy);
    void refreshQueue(int fallbackRow = -1);
    void updateQueueProgress();
    std::string queueProgressTiming(const Entry &entry) const;
    std::string queueProgressText(const Entry &entry, bool tooltip = false,
        const std::filesystem::path *destination = nullptr) const;
    void refreshTracks();
    Entry *selected();
    Entry *find(unsigned id);
    void readSettings();
    void showAppSettings();
    void commitSettingsEdits(bool recheckOutput = false);
    void writeSettings();
    void refreshEncodingChoices();
    void savePreset();
    void transferPreset(bool importing);
    void deletePreset();
    std::string selectedUserPreset();
    void updatePresetActions(bool busy);
    void start();
    void next();
    void finish();
    void stop();
    void togglePause();
    void updateQueueRunActions(bool busy);
    void setBusy(bool busy);
    void updateStartAvailability();
    void updatePresetSummary();
    void focusExportSettings();
    bool updateOutputFolderHint();
    void appendLog(const std::string &text);
    void showLog(const std::string &heading = {});
    void error(const std::string &message, bool batchFailure = false);
    bool close();
    void cleanup(Pending &job);
};
} // namespace cine::gtk
