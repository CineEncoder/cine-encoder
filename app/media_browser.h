// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "localization.h"

#include <algorithm>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace cine
{
inline std::string browserAddLabel(std::size_t fileCount)
{
    return fileCount < 2 ? ui::tr("Add to Queue") : ui::format("Add {} files", {fileCount});
}

inline const char *browserAddHelp(std::size_t files, std::size_t selected, bool busy)
{
    if (busy)
        return ui::tr("Files can be added after the queue stops.");
    if (!files)
        return ui::tr(selected ? "Open a folder with Enter, or select files to add to the queue." :
                                "Select one or more files to add to the queue.");
    if (files < selected)
        return ui::tr("Press Enter to add the selected files. Folders are skipped.");
    return ui::tr("Press Enter in the file list to add the selected files.");
}

inline std::string browserDropCaption(std::size_t fileCount)
{
    if (!fileCount)
        return ui::tr("Add files to queue");
    return ui::format(fileCount == 1 ? "Add {} file to queue" : "Add {} files to queue", {fileCount});
}

inline std::filesystem::path mediaFolderPath(std::filesystem::path folder)
{
    if (folder.has_relative_path() && folder.filename().empty())
        return folder.parent_path();
    return folder;
}

struct MediaBrowserListing
{
    struct Item
    {
        std::filesystem::path path;
        bool directory;
    };

    std::vector<Item> items;
    std::size_t total = 0;
};

inline std::string mediaFolderSummary(const std::vector<MediaBrowserListing::Item> &items, std::size_t total)
{
    if (items.empty())
        return ui::tr("No visible items");
    if (items.size() < total)
        return ui::format("Showing {} of {} items", {items.size(), total});
    const auto directories = static_cast<std::size_t>(std::count_if(items.begin(), items.end(),
        [](const auto &item) { return item.directory; }));
    const auto files = items.size() - directories;
    const auto folderLabel = ui::format(directories == 1 ? "{} folder" : "{} folders", {directories});
    const auto fileLabel = ui::format(files == 1 ? "{} file" : "{} files", {files});
    if (!directories)
        return fileLabel;
    if (!files)
        return folderLabel;
    return folderLabel + ", " + fileLabel;
}

inline std::string mediaFolderSummaryHelp(const std::string &summary, bool empty, bool truncated)
{
    if (empty)
        return ui::tr("This folder has no visible files or subfolders.");
    if (truncated)
        return summary + "\n" + ui::tr("Use All files… to find items outside this list.");
    return summary;
}

template <typename IsVisible>
MediaBrowserListing listMediaFolder(const std::filesystem::path &folder, IsVisible visible,
    const std::filesystem::path &previousFolder = {})
{
    constexpr std::size_t rowLimit = 1000;
    MediaBrowserListing listing;
    auto &items = listing.items;
    const auto before = [](const auto &a, const auto &b)
    {
        if (a.directory != b.directory)
            return a.directory;
        return a.path < b.path;
    };
    const auto preferPrevious = [&](const auto &a, const auto &b)
    {
        const bool aPrevious = a.directory && a.path == previousFolder;
        const bool bPrevious = b.directory && b.path == previousFolder;
        return aPrevious != bPrevious ? aPrevious : before(a, b);
    };
    for (const auto &entry : std::filesystem::directory_iterator(folder))
    {
        if (!visible(entry.path()))
            continue;
        std::error_code itemError;
        const auto status = entry.status(itemError);
        if (itemError)
            continue;
        const bool directory = std::filesystem::is_directory(status);
        if (!directory && !std::filesystem::is_regular_file(status))
            continue;
        ++listing.total;
        MediaBrowserListing::Item item{entry.path(), directory};
        if (items.size() < rowLimit)
        {
            items.push_back(std::move(item));
            std::push_heap(items.begin(), items.end(), preferPrevious);
        }
        else if (preferPrevious(item, items.front()))
        {
            std::pop_heap(items.begin(), items.end(), preferPrevious);
            items.back() = std::move(item);
            std::push_heap(items.begin(), items.end(), preferPrevious);
        }
    }
    std::sort(items.begin(), items.end(), before);
    return listing;
}
} // namespace cine
