// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "media.h"
#include "settings.h"
#include "worker.h"
#include <deque>
#include <memory>

namespace cine
{
struct TrackSelection
{
    Track track;
    int input = 0;
    bool enabled = true;
};

struct QueueEntry
{
    unsigned id = 0;
    std::string path, state = "Reading…", output;
    std::string inspectionError;
    MediaInfo info;
    Image poster;
    std::vector<std::string> inputs;
    std::vector<double> inputDurations;
    std::vector<TrackSelection> tracks;
    bool ready = false, complete = false, trimEnabled = false;
    unsigned loading = 0;
    double trimStart = 0, trimEnd = 0, cursor = 0;
    double progress = 0;
    float remaining = 0;
};

// UI-independent controller. Public methods and entry edits belong to the UI
// thread; inspection and encoding only communicate through synchronized events.
class Queue
{
public:
    Queue();
    ~Queue();
    Queue(const Queue &) = delete;
    Queue &operator=(const Queue &) = delete;

    const std::vector<std::unique_ptr<QueueEntry>> &entries() const
    {
        return items;
    }

    QueueEntry *find(unsigned id);
    std::size_t addFiles(const std::vector<std::string> &paths);
    void addExternal(unsigned id, const std::vector<std::string> &paths);
    void remove(unsigned id);
    void clear();
    void removeCompleted();
    void move(unsigned id, int direction);
    void start(const EncodingSettings &settings);
    void pause(bool value);
    void stop();
    bool poll();

    bool busy() const
    {
        return current != nullptr;
    }

    bool paused() const
    {
        return isPaused;
    }

    bool stopping() const
    {
        return isStopping;
    }

    double progress() const;

    std::size_t activeBatchSize() const { return current ? batchSize : 0; }
    std::size_t waitingJobs() const { return pending.size(); }

    unsigned activeId() const
    {
        return current ? current->id : 0;
    }

    double encodingSpeed() const
    {
        return worker.encodingSpeed();
    }

    float secondsRemaining() const
    {
        return remaining.load();
    }

    std::string status() const
    {
        return message;
    }

    std::string takeLog();
    struct ExternalTrackError
    {
        std::string path;
        std::string detail;
    };
    ExternalTrackError takeExternalTrackError();

private:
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

    std::vector<std::unique_ptr<QueueEntry>> items;
    std::size_t batchSize = 0;
    std::deque<Pending> pending;
    std::unique_ptr<Pending> current;
    Worker worker;
    std::atomic<bool> shutdown{false};
    std::atomic<int> percent{0};
    std::atomic<float> remaining{0};
    std::mutex mutex;
    std::condition_variable condition;
    std::deque<Inspection> inspections;
    std::deque<Inspected> inspected;
    std::thread inspector;
    std::string log, message = "Ready";
    ExternalTrackError externalTrackError;
    unsigned nextId = 1;
    bool isPaused = false, isStopping = false, secondPass = false;
    void enqueue(unsigned id, const std::string &path, bool external);
    void inspectLoop();
    void appendLog(const std::string &value);
    void next();
    void finish();
    void cleanup(Pending &job);
};
} // namespace cine
