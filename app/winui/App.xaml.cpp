// SPDX-License-Identifier: GPL-3.0-or-later
#include "pch.h"
#include "App.xaml.h"
#include "MainWindow.xaml.h"
#include "localization.h"
#include <cstdio>

namespace winrt::CineEncoder::implementation
{
namespace
{
constexpr wchar_t activationClass[] = L"CineEncoder.SingleInstance.Activation";
constexpr wchar_t instanceMutex[] = L"Local\\CineEncoder.SingleInstance";
constexpr LRESULT activationClosing = 2;

void selectInterfaceLanguage()
{
    ULONG count = 0, size = 0;
    if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, nullptr, &size) || !size)
        return;
    std::wstring tags(size, L'\0');
    if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, tags.data(), &size))
        return;
    for (auto *tag = tags.c_str(); *tag; tag += std::char_traits<wchar_t>::length(tag) + 1)
    {
        const auto language = cine::ui::matchLanguage(winrt::to_string(tag));
        if (language != cine::ui::Language::Source)
        {
            cine::ui::language = language;
            return;
        }
    }
}

LRESULT CALLBACK receiveActivation(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_NCCREATE)
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
            reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW *>(lparam)->lpCreateParams));
    if (message != WM_COPYDATA)
        return DefWindowProcW(hwnd, message, wparam, lparam);
    auto *target = reinterpret_cast<MainWindow *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    const auto *data = reinterpret_cast<const COPYDATASTRUCT *>(lparam);
    if (!target || !data || !data->lpData || data->cbData < sizeof(wchar_t) ||
        data->cbData % sizeof(wchar_t) != 0)
        return FALSE;
    if (target->IsClosing())
        return activationClosing;
    std::wstring_view paths(static_cast<const wchar_t *>(data->lpData), data->cbData / sizeof(wchar_t));
    if (paths.back() != L'\0')
        return FALSE;
    try
    {
        std::vector<std::string> files;
        while (!paths.empty())
        {
            const auto end = paths.find(L'\0');
            if (end != 0)
                files.push_back(winrt::to_string(paths.substr(0, end)));
            paths.remove_prefix(end + 1);
        }
        return target->DispatcherQueue().TryEnqueue(
            [controller = target->get_strong(), files = std::move(files)]() mutable
            {
                const auto window = controller.as<Microsoft::UI::Xaml::Window>();
                HWND mainWindow = nullptr;
                window.as<IWindowNative>()->get_WindowHandle(&mainWindow);
                if (IsIconic(mainWindow))
                    ShowWindow(mainWindow, SW_RESTORE);
                window.Activate();
                if (mainWindow)
                    SetForegroundWindow(mainWindow);
                if (!files.empty())
                    controller->OpenFiles(std::move(files));
            });
    }
    catch (...)
    {
        return FALSE;
    }
}

bool forwardActivation(HANDLE mutex, const std::wstring &paths)
{
    // A concurrent first launch may still be creating its window.
    for (unsigned attempt = 0; attempt < 200; ++attempt)
    {
        if (const HWND receiver = FindWindowExW(HWND_MESSAGE, nullptr, activationClass, nullptr))
        {
            DWORD pid = 0;
            GetWindowThreadProcessId(receiver, &pid);
            if (pid)
                AllowSetForegroundWindow(pid);
            COPYDATASTRUCT data{0, static_cast<DWORD>(paths.size() * sizeof(wchar_t)),
                const_cast<wchar_t *>(paths.data())};
            DWORD_PTR accepted = FALSE;
            const auto delivered = SendMessageTimeoutW(receiver, WM_COPYDATA, 0,
                reinterpret_cast<LPARAM>(&data), SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 5000, &accepted);
            if (delivered && accepted == TRUE)
                return true;
            // If the previous instance closed during activation, take its place.
            const auto state = WaitForSingleObject(mutex, delivered && accepted == activationClosing ? 10000 : 0);
            if (state == WAIT_OBJECT_0 || state == WAIT_ABANDONED)
                return false;
            if (state == WAIT_FAILED)
                winrt::throw_last_error();
            break;
        }
        const auto state = WaitForSingleObject(mutex, 50);
        if (state == WAIT_OBJECT_0 || state == WAIT_ABANDONED)
            return false;
        if (state == WAIT_FAILED)
            winrt::throw_last_error();
    }
    throw std::runtime_error("The running Cine Encoder window did not accept the launch.");
}
} // namespace

App::App()
{
    InitializeComponent();
}

void App::OnLaunched(Microsoft::UI::Xaml::LaunchActivatedEventArgs const &)
{
    int count = 0;
    auto args = CommandLineToArgvW(GetCommandLineW(), &count);
    std::vector<std::string> files;
    std::wstring forwardedPaths;
    std::string smokeLocale;
    bool smokeTest = false;
    if (args)
    {
        for (int i = 1; i < count; ++i)
        {
            const std::wstring_view argument(args[i]);
            constexpr std::wstring_view localeOption = L"--smoke-locale=";
            if (argument == L"--smoke-test")
                smokeTest = true;
            else if (argument.substr(0, localeOption.size()) == localeOption)
            {
                smokeTest = true;
                smokeLocale = winrt::to_string(argument.substr(localeOption.size()));
            }
            else if (*args[i])
            {
                std::error_code error;
                const auto absolute = std::filesystem::absolute(args[i], error);
                const auto path = error ? std::wstring(args[i]) : absolute.wstring();
                files.push_back(winrt::to_string(path));
                forwardedPaths.append(path);
                forwardedPaths.push_back(L'\0');
            }
        }
        LocalFree(args);
    }
    winrt::handle mutex;
    if (!smokeTest)
    {
        try
        {
            mutex.attach(CreateMutexW(nullptr, TRUE, instanceMutex));
            if (!mutex)
                winrt::throw_last_error();
            const bool alreadyRunning = GetLastError() == ERROR_ALREADY_EXISTS;
            if (forwardedPaths.empty())
                forwardedPaths.push_back(L'\0');
            if (alreadyRunning && forwardActivation(mutex.get(), forwardedPaths))
            {
                Exit();
                return;
            }
        }
        catch (const std::exception &error)
        {
            MessageBoxA(nullptr, error.what(), "Cine Encoder", MB_OK | MB_ICONERROR);
            Exit();
            return;
        }
    }
    if (!smokeTest)
        selectInterfaceLanguage();
    else if (!smokeLocale.empty())
        cine::ui::language = cine::ui::matchLanguage(smokeLocale);
    auto controller = winrt::make_self<MainWindow>(smokeTest);
    window = controller.as<Microsoft::UI::Xaml::Window>();
    window.Activate();
    if (smokeTest)
        UnhandledException([](auto const &, auto const &event)
            {
                std::fprintf(stderr, "WinUI smoke test: %s (0x%08X)\n",
                    winrt::to_string(event.Message()).c_str(), unsigned(event.Exception().value));
            });
    controller->AddFiles(files);
    if (mutex)
    {
        const auto module = GetModuleHandleW(nullptr);
        WNDCLASSW registration{};
        registration.hInstance = module;
        registration.lpfnWndProc = receiveActivation;
        registration.lpszClassName = activationClass;
        if (!RegisterClassW(&registration))
            winrt::throw_last_error();
        const auto receiver = CreateWindowExW(0, activationClass, L"", 0, 0, 0, 0, 0,
            HWND_MESSAGE, nullptr, module, controller.get());
        if (!receiver)
            winrt::throw_last_error();
        instanceOwnership = std::move(mutex);
        window.Closed([this, receiver](auto const &, auto const &)
            {
                DestroyWindow(receiver);
                ReleaseMutex(instanceOwnership.get());
                instanceOwnership.close();
            });
    }
    if (smokeTest)
        try
        {
            if (smokeLocale.empty())
                controller->StartSmokeTest();
            else
                controller->CheckLocalization(smokeLocale);
        }
        catch (const winrt::hresult_error &error)
        {
            std::fprintf(stderr, "WinUI smoke test setup: %s\n",
                winrt::to_string(error.message()).c_str());
            ExitProcess(1);
        }
        catch (const std::exception &error)
        {
            std::fprintf(stderr, "WinUI smoke test setup: %s\n", error.what());
            ExitProcess(1);
        }
}
} // namespace winrt::CineEncoder::implementation
