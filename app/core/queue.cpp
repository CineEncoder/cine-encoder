// SPDX-License-Identifier: GPL-3.0-or-later
#include "queue.h"
#include "files.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <set>
#include <stdexcept>
#include <utility>
namespace fs = std::filesystem;

namespace cine
{
namespace
{
std::string basename(const std::string &path)
{
    return fs::u8path(path).filename().u8string();
}
} // namespace

Queue::Queue()
{
    worker.onProgress = [this](int value, float seconds)
    {
        percent = value;
        remaining = seconds;
    };
    worker.onLog = [this](const std::string &value)
    {
        appendLog(value);
    };
    inspector = std::thread(
        [this]
        {
            inspectLoop();
        });
}

Queue::~Queue()
{
    shutdown = true;
    condition.notify_all();
    worker.cancel();
    worker.wait();
    if (inspector.joinable())
        inspector.join();
    if (current)
        cleanup(*current);
}

QueueEntry *Queue::find(unsigned id)
{
    const auto it = std::find_if(items.begin(), items.end(),
        [id](const auto &entry)
        {
            return entry->id == id;
        });
    return it == items.end() ? nullptr : it->get();
}

void Queue::enqueue(unsigned id, const std::string &path, bool external)
{
    {
        std::lock_guard<std::mutex> lock(mutex);
        inspections.push_back({id, path, external});
    }
    condition.notify_one();
}

std::size_t Queue::addFiles(const std::vector<std::string> &paths)
{
    if (busy())
        throw std::runtime_error("Stop the queue before adding files");
    std::size_t duplicates = 0;
    for (const auto &path : paths)
    {
        const auto file = fs::absolute(fs::u8path(path)).lexically_normal();
        std::error_code error;
        if (!fs::is_regular_file(file, error))
        {
            appendLog("Not a readable media file: " + path + (error ? " (" + error.message() + ")" : ""));
            continue;
        }
        if (std::any_of(items.begin(), items.end(),
                [&](const auto &entry)
                {
                    std::error_code ignored;
                    return fs::equivalent(file, fs::u8path(entry->path), ignored);
                }))
        {
            ++duplicates;
            continue;
        }
        auto entry = std::make_unique<QueueEntry>();
        entry->id = nextId++;
        entry->path = file.u8string();
        entry->loading = 1;
        enqueue(entry->id, entry->path, false);
        items.push_back(std::move(entry));
    }
    return duplicates;
}

void Queue::addExternal(unsigned id, const std::vector<std::string> &paths)
{
    auto *entry = find(id);
    if (busy() || !entry || !entry->ready)
        throw std::runtime_error("Select a ready source before adding external tracks");
    for (const auto &path : paths)
    {
        const auto file = fs::absolute(fs::u8path(path)).lexically_normal();
        if (!fs::is_regular_file(file))
        {
            appendLog("Not a readable external track: " + path);
            continue;
        }
        ++entry->loading;
        enqueue(id, file.u8string(), true);
    }
}

void Queue::remove(unsigned id)
{
    if (busy())
        return;
    items.erase(std::remove_if(items.begin(), items.end(),
                    [id](const auto &entry)
                    {
                        return entry->id == id;
                    }),
        items.end());
}

void Queue::removeCompleted()
{
    if (!busy())
        items.erase(std::remove_if(items.begin(), items.end(),
            [](const auto &entry) { return entry->complete; }), items.end());
}

void Queue::clear()
{
    if (!busy())
        items.clear();
}

void Queue::move(unsigned id, int direction)
{
    if (busy() || !direction)
        return;
    auto it = std::find_if(items.begin(), items.end(),
        [id](const auto &entry)
        {
            return entry->id == id;
        });
    if (it == items.end() || (direction < 0 && it == items.begin()) ||
        (direction > 0 && it + 1 == items.end()))
        return;
    std::iter_swap(it, direction < 0 ? it - 1 : it + 1);
}

void Queue::inspectLoop()
{
    while (!shutdown)
    {
        Inspection request;
        {
            std::unique_lock<std::mutex> lock(mutex);
            condition.wait(lock,
                [this]
                {
                    return shutdown || !inspections.empty();
                });
            if (shutdown)
                return;
            request = std::move(inspections.front());
            inspections.pop_front();
        }
        Inspected event;
        event.request = request;
        try
        {
            event.info = probe(request.path, &shutdown);
            if (request.external)
                validateExternalTracks(event.info);
            else
                event.poster = queueThumbnail(request.path, event.info, &shutdown);
        }
        catch (const std::exception &error)
        {
            event.error = error.what();
        }
        {
            std::lock_guard<std::mutex> lock(mutex);
            inspected.push_back(std::move(event));
        }
    }
}

void Queue::appendLog(const std::string &value)
{
    std::lock_guard<std::mutex> lock(mutex);
    log += value;
    if (!value.empty() && value.back() != '\n')
        log += '\n';
    if (log.size() > 512 * 1024)
        log.erase(0, log.find('\n', log.size() - 256 * 1024) + 1);
}

std::string Queue::takeLog()
{
    std::lock_guard<std::mutex> lock(mutex);
    return std::exchange(log, {});
}

Queue::ExternalTrackError Queue::takeExternalTrackError()
{
    return std::exchange(externalTrackError, {});
}

bool Queue::poll()
{
    std::deque<Inspected> events;
    {
        std::lock_guard<std::mutex> lock(mutex);
        events.swap(inspected);
    }
    bool changed = !events.empty();
    for (auto &event : events)
    {
        auto *entry = find(event.request.id);
        if (!entry)
            continue;
        if (entry->loading)
            --entry->loading;
        if (!event.error.empty())
        {
            const auto detail = event.request.path + ": " + event.error;
            appendLog(detail);
            if (event.request.external)
                externalTrackError = {event.request.path, event.error};
            else
            {
                entry->state = "Unreadable";
                entry->inspectionError = event.error;
            }
            continue;
        }
        const int index = int(entry->inputs.size());
        entry->inputs.push_back(event.request.path);
        entry->inputDurations.push_back(event.info.duration);
        for (const auto &track : event.info.tracks)
        {
            if (event.request.external && track.type == Job::MediaType::Video)
                continue;
            entry->tracks.push_back(
                {track, index, track.type != Job::MediaType::Video || track.ordinal == 0});
        }
        if (!event.request.external)
        {
            entry->info = std::move(event.info);
            entry->poster = std::move(event.poster);
            entry->trimEnd = entry->info.duration;
            entry->ready = !entry->tracks.empty();
            entry->state = entry->ready ? "Ready" : "No media tracks";
        }
    }
    if (current)
    {
        auto *entry = find(current->id);
        entry->progress = std::clamp(progress(), 0.0, 1.0);
        entry->remaining = remaining.load();
        if (!worker.isRunning())
        {
            finish();
            changed = true;
        }
    }
    return changed;
}

void Queue::start(const EncodingSettings &settings)
{
    if (busy())
        return;
    // Validate serialized/UI values before allocating outputs or starting work.
    EncodingSettings validated;
    validated.assign(settings.values());
    std::set<std::string> reserved;
    for (const auto &entry : items)
        for (const auto &path : entry->inputs)
            reserved.insert(path);
    std::deque<Pending> jobs;
    for (const auto &entry : items)
    {
        if (entry->complete)
            continue;
        if (entry->loading)
            throw std::runtime_error("Wait for media inspection to finish");
        if (!entry->ready)
            throw std::runtime_error("Remove unreadable sources before starting");
        Job job;
        for (const auto &path : entry->inputs)
            job.inputs.emplace_back(path);
        for (const auto &selection : entry->tracks)
        {
            const auto &track = selection.track;
            if (!selection.enabled || !settings.includesTrack(track.type))
                continue;
            if (track.type == Job::MediaType::Video && settings.cropRemovesFrame(track.width, track.height))
                throw std::runtime_error("Crop removes the entire frame");
            Job::StreamMapping mapping(selection.input, track.type, track.ordinal);
            mapping.metadata = {{"language", track.language}, {"title", track.title}};
            mapping.disposition = track.disposition;
            job.streams.push_back(mapping);
        }
        settings.apply(job);
        if (entry->trimEnabled)
        {
            if (!std::isfinite(entry->trimStart) || !std::isfinite(entry->trimEnd) ||
                entry->trimStart < 0 || entry->trimEnd <= entry->trimStart ||
                (entry->info.duration > 0 && entry->trimEnd > entry->info.duration + 0.001))
                throw std::runtime_error("Invalid trim range: " + basename(entry->path));
            for (auto &input : job.inputs)
                input.start = entry->trimStart;
            job.duration = entry->trimEnd - entry->trimStart;
        }
        if (settings.cutToShortest)
        {
            double shortest = 0;
            for (const auto &stream : job.streams)
            {
                if (stream.type == Job::MediaType::Subtitle ||
                    entry->inputDurations.at(stream.input) <= 0)
                    continue;
                const double available =
                    entry->inputDurations.at(stream.input) - job.inputs.at(stream.input).start;
                if (available <= 0)
                    throw std::runtime_error("A selected track ends before the chosen start time");
                shortest = shortest > 0 ? std::min(shortest, available) : available;
            }
            if (shortest > 0)
                job.duration = job.duration > 0 ? std::min(job.duration, shortest) : shortest;
        }
        for (const auto &stream : job.streams)
        {
            const auto &options = stream.type == Job::MediaType::Video   ? job.video
                                  : stream.type == Job::MediaType::Audio ? job.audio
                                                                         : job.subtitle;
            if (options.mode == Job::StreamMode::Encode && !encoderAvailable(options.codec))
                throw std::runtime_error("Encoder is not installed: " + options.codec);
        }
        if (entry->info.duration > 0 && job.inputs.front().start >= entry->info.duration)
            throw std::runtime_error("Start time is past the end of the source");
        const auto folder = settings.outputDirectory.empty()
                                ? fs::u8path(entry->path).parent_path()
                                : fs::absolute(fs::u8path(settings.outputDirectory));
        if (!fs::is_directory(folder))
            throw std::runtime_error("Output folder does not exist");
        const auto output = reserveOutputPath(folder, fs::u8path(entry->path), settings.container, reserved, nullptr, settings.outputNaming);
        job.output = output;
        job.validate();
        if (settings.twoPass && std::none_of(job.streams.begin(), job.streams.end(),
                                    [](const auto &stream)
                                    {
                                        return stream.type == Job::MediaType::Video;
                                    }))
            throw std::runtime_error("Two-pass encoding needs a selected video track");
        jobs.push_back({entry->id, std::move(job), output, {}, settings.twoPass});
    }
    if (jobs.empty())
    {
        message = "Add unfinished sources to the queue";
        return;
    }
    batchSize = jobs.size();
    pending = std::move(jobs);
    for (const auto &job : pending)
    {
        auto *entry = find(job.id);
        entry->state = "Queued";
        entry->progress = 0;
        entry->remaining = 0;
        entry->output = job.output;
    }
    isPaused = isStopping = false;
    next();
}

void Queue::cleanup(Pending &job)
{
    if (job.directory.empty())
        return;
    std::error_code ignored;
    fs::remove_all(fs::u8path(job.directory), ignored);
    job.directory.clear();
}

void Queue::next()
{
    if (pending.empty() || isStopping)
    {
        for (auto &entry : items)
            if (entry->state == "Queued")
                entry->state = "Ready";
        pending.clear();
        current.reset();
        isPaused = false;
        message = isStopping ? "Queue stopped" : "Queue finished";
        return;
    }
    current = std::make_unique<Pending>(std::move(pending.front()));
    pending.pop_front();
    percent = 0;
    remaining = 0;
    secondPass = false;
    auto *entry = find(current->id);
    try
    {
        const auto folder = temporaryDirectory(fs::u8path(current->output).parent_path());
        current->directory = folder.u8string();
        current->job.output =
            (folder / fs::u8path("encoded" + fs::u8path(current->output).extension().u8string()))
                .u8string();
        current->job.passLogPrefix = (folder / "pass").u8string();
        Job job = current->job;
        if (current->twoPass)
        {
            job.format = "null";
            job.output.clear();
            job.video.pass = Job::Pass::First;
            job.streams.erase(std::remove_if(job.streams.begin(), job.streams.end(),
                                  [](const auto &s)
                                  {
                                      return s.type != Job::MediaType::Video;
                                  }),
                job.streams.end());
        }
        entry->state = current->twoPass ? "Pass 1/2" : "Encoding";
        message = entry->state + ": " + basename(entry->path);
        worker.startJob(job, isPaused);
    }
    catch (const std::exception &error)
    {
        entry->state = "Failed";
        appendLog("Encoding failed for " + entry->path + "\nCould not start encoding: " + error.what());
        cleanup(*current);
        current.reset();
        isStopping = true;
        next();
    }
}

void Queue::finish()
{
    worker.wait();
    auto *entry = find(current->id);
    if (worker.result() == Worker::Success && current->twoPass && !secondPass && !isStopping)
    {
        secondPass = true;
        percent = 0;
        current->job.video.pass = Job::Pass::Second;
        entry->state = "Pass 2/2";
        entry->progress = 0.5;
        entry->remaining = 0;
        message = entry->state + ": " + basename(entry->path);
        try
        {
            worker.startJob(current->job, isPaused);
            return;
        }
        catch (const std::exception &error)
        {
            appendLog("Encoding failed for " + entry->path + "\nCould not start the second pass: " + error.what());
            entry->state = "Failed";
            isStopping = true;
        }
    }
    else if (worker.result() == Worker::Success && !isStopping)
    {
        entry->progress = 1;
        try
        {
            publishFile(fs::u8path(current->job.output), fs::u8path(current->output));
            entry->complete = true;
            entry->state = "Completed";
        }
        catch (const std::exception &error)
        {
            entry->state = "Save failed";
            entry->output = current->job.output;
            appendLog("Could not save the export for " + entry->path + "\n" + error.what() +
                      "\nEncoded file kept at: " + entry->output);
            current->directory.clear();
        }
    }
    else
    {
        entry->state = isStopping || worker.result() == Worker::Cancelled ? "Cancelled" : "Failed";
        if (worker.result() == Worker::Failed)
            appendLog("Encoding failed for " + entry->path + "\n" + worker.errorString());
    }
    entry->remaining = 0;
    cleanup(*current);
    current.reset();
    next();
}

void Queue::pause(bool value)
{
    if (!busy() || isStopping)
        return;
    isPaused = value;
    if (value)
        worker.pause();
    else
        worker.resume();
    message = value ? "Paused" : "Encoding…";
}

void Queue::stop()
{
    if (busy())
    {
        isStopping = true;
        worker.cancel();
        message = "Stopping…";
    }
}

double Queue::progress() const
{
    double value = percent.load() / 100.0;
    return current && current->twoPass ? (value + (secondPass ? 1 : 0)) / 2 : value;
}
} // namespace cine
