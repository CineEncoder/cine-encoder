// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "App.xaml.g.h"

namespace winrt::CineEncoder::implementation
{
struct App : AppT<App>
{
    App();
    void OnLaunched(Microsoft::UI::Xaml::LaunchActivatedEventArgs const &);

private:
    Microsoft::UI::Xaml::Window window{nullptr};
    winrt::handle instanceOwnership;
};
} // namespace winrt::CineEncoder::implementation
