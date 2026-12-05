// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <memory>
#include <string>
#include <winrt/Windows.Media.Core.h>

namespace winrt::CineEncoder::implementation
{
Windows::Foundation::IAsyncOperation<Windows::Media::Core::MediaSource> openPreviewStream(
    std::string path, std::shared_ptr<std::atomic<bool>> cancelled);
}
