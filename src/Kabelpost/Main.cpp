#include "pch.h"
#include "App.xaml.h"
#include "CommandLine.h"
#include "Host.h"
#include "Link.h"
#include "AddAccount.h"
#include "Probes.h"
#include "Mcp/McpProcess.h"
#include "Ai/Worker.h"
#include "Native/Shell.h"
#include "Providers/Providers.h"
#include "Demo.h"
#include "Settings.h"
#include "Store/MailStore.h"
#include "Strings.h"
#include "Trace.h"
#include "Native/Crash.h"

#include <DispatcherQueue.h>
#pragma comment(lib, "CoreMessaging.lib")

namespace
{
    /// The main window and the taskbar panel. What XAML would generate as the
    /// entry point, written out: the generated one, renamed under
    /// DISABLE_XAML_GENERATED_MAIN, decides whether to create the App by a
    /// check C++/WinRT types fail, and then starts XAML with no application.
    int RunUi()
    {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        winrt::Microsoft::UI::Xaml::Application::Start([](auto&&)
        {
            winrt::make<winrt::Kabelpost::implementation::App>();
        });
        return 0;
    }

    void PumpMessages()
    {
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    /// A second launch - Start clicked while Kabelpost is already in the
    /// tray - asks the running host to show the main window, then exits. The
    /// launch is what the user did, so it may hand the foreground on.
    /// Run as kabelpost-mcp.exe, the package's alias for MCP clients.
    bool RunAsMcpAlias()
    {
        int count = 0;
        auto args = CommandLineToArgvW(GetCommandLineW(), &count);
        std::wstring first = args && count > 0 ? args[0] : L"";
        LocalFree(args);
        auto name = first.substr(first.find_last_of(L"\\/") + 1);
        return _wcsnicmp(name.c_str(), L"kabelpost-mcp", 13) == 0;
    }

    void ForwardToRunningHost()
    {
        HWND host = FindWindowExW(HWND_MESSAGE, nullptr, Kabelpost::Link::HostClass, nullptr);
        if (!host) return;

        DWORD hostProcess = 0;
        GetWindowThreadProcessId(host, &hostProcess);
        AllowSetForegroundWindow(hostProcess);

        Kabelpost::Link::Endpoint sender(L"Kabelpost.Launcher", nullptr);
        if (auto mailto = Kabelpost::Native::Shell::MailtoLink(); !mailto.empty())
        {
            auto message = Kabelpost::Link::Make(Kabelpost::Link::Type::OpenMailto);
            message.Set(L"url", mailto);
            sender.Send(host, message);
            return;
        }
        sender.Send(host, Kabelpost::Link::Make(Kabelpost::Link::Type::OpenMain));
    }

    /// The tray process: a Win32 message loop and the dispatcher queue
    /// Windows itself provides - not WinUI's, which would load WinUI.
    int RunHost()
    {
        using Kabelpost::CommandLine::Has;

        winrt::init_apartment(winrt::apartment_type::single_threaded);

        // One host per session. Before the trace is touched, so the running
        // instance keeps its log. The handle stays open for the life of the
        // process.
        // A --demo host is one per demo folder instead, beside the user's own:
        // pictures of made-up mail need no one's mail closed.
        std::wstring lock = L"Local\\Kabelpost.Host";
        if (wchar_t data[MAX_PATH]{}; Kabelpost::CommandLine::Value(L"--demo") &&
                                      GetEnvironmentVariableW(L"KABELPOST_DATA", data, MAX_PATH) > 0)
            lock += L"." + std::to_wstring(std::hash<std::wstring>{}(data));
        CreateMutexW(nullptr, FALSE, lock.c_str());
        if (GetLastError() == ERROR_ALREADY_EXISTS)
        {
            if (!Kabelpost::Native::Shell::StartedAtSignIn())
                ForwardToRunningHost();
            return 0;
        }

        DispatcherQueueOptions options{ sizeof(options), DQTYPE_THREAD_CURRENT, DQTAT_COM_NONE };
        winrt::Windows::System::DispatcherQueueController controller{ nullptr };
        winrt::check_hresult(CreateDispatcherQueueController(
            options, reinterpret_cast<ABI::Windows::System::IDispatcherQueueController**>(winrt::put_abi(controller))));

        Kabelpost::Trace::Clear();
        Kabelpost::Trace::Log(std::wstring(L"startup: ") + GetCommandLineW());

        Kabelpost::Strings::UseDisplayLanguage();

        {
            Kabelpost::Host host(controller.DispatcherQueue());
            PumpMessages();
        }

        // Anything still queued runs down before the thread goes.
        DWORD thread = GetCurrentThreadId();
        controller.ShutdownQueueAsync().Completed([thread](auto&&, auto&&) { PostThreadMessageW(thread, WM_QUIT, 0, 0); });
        PumpMessages();
        return 0;
    }
}

int __stdcall wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    // A crash written down, whichever process it is (Native/Crash.h).
    Kabelpost::Native::Crash::Install(Kabelpost::CommandLine::Has(L"--ui")    ? L"ui"
                                      : Kabelpost::CommandLine::Has(L"--ai")  ? L"ai"
                                      : Kabelpost::CommandLine::Has(L"--mcp") ? L"mcp"
                                                                              : L"host");
    // --demo=folder: Kabelpost on made-up mail (Demo.h), for pictures of it -
    // the folder its store and settings, filled the first time. The windows
    // and workers it starts inherit the folder with the environment.
    if (auto demo = Kabelpost::CommandLine::Value(L"--demo"); demo && !demo->empty())
    {
        wchar_t full[MAX_PATH]{};
        if (GetFullPathNameW(demo->c_str(), MAX_PATH, full, nullptr) == 0) return 1;
        SetEnvironmentVariableW(L"KABELPOST_DATA", full);
        auto path = Kabelpost::Core::Store::MailStore::DefaultPath();
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
        {
            int64_t open = 0;
            {
                Kabelpost::Core::Store::MailStore store(path, false);
                open = Kabelpost::Core::Demo::Fill(store, static_cast<long long>(time(nullptr)));
            }
            Kabelpost::Core::AppSettings settings;
            settings.LastMessage = open;
            settings.LastSeen = static_cast<long long>(time(nullptr));
            settings.Save();
        }
    }

    // The provider table, beside the exe; every process may need it.
    {
        auto exe = Kabelpost::Native::Shell::ExecutablePath();
        Kabelpost::Core::Providers::LoadTableFile(exe.substr(0, exe.find_last_of(L'\\') + 1) + L"providers.json");
    }

    // --ui: the windows, started by the host when they are asked for. See
    // Link.h for why they are a process of their own.
    if (Kabelpost::CommandLine::Has(L"--ui"))
        return RunUi();

    // --ai: the local model's worker, started by the UI (Ai/Worker.h).
    if (Kabelpost::CommandLine::Has(L"--ai"))
        return Kabelpost::Ai::RunWorker();

    // --mcp, or the kabelpost-mcp alias: an MCP client's server, on its stdin
    // and stdout. Beside a running host - it is one of the host's clients.
    if (Kabelpost::CommandLine::Has(L"--mcp") || RunAsMcpAlias())
        return Kabelpost::McpProcess::Run();

    // --probe=host:port: a TLS and capability check of a mail server, then
    // exit. Before the host's single-instance check, so it runs beside one.
    if (auto target = Kabelpost::CommandLine::Value(L"--probe"))
        return Kabelpost::Probes::RunMailProbe(*target);
    if (auto address = Kabelpost::CommandLine::Value(L"--add-account"))
        return Kabelpost::AddAccount::Run(*address);
    if (auto address = Kabelpost::CommandLine::Value(L"--probe-setup"))
        return Kabelpost::Probes::RunSetupProbe(*address);
    if (auto question = Kabelpost::CommandLine::Value(L"--probe-ai"))
        return Kabelpost::Probes::RunAiProbe(*question);
    if (Kabelpost::CommandLine::Has(L"--probe-ai"))
        return Kabelpost::Probes::RunAiProbe(L"");
    if (Kabelpost::CommandLine::Has(L"--probe-accounts"))
        return Kabelpost::Probes::RunAccountsProbe();
    if (Kabelpost::CommandLine::Has(L"--probe-calendar-write"))
        return Kabelpost::Probes::RunCalendarWriteProbe();
    if (auto address = Kabelpost::CommandLine::Value(L"--probe-headers"))
        return Kabelpost::Probes::RunHeadersProbe(*address);
    if (auto text = Kabelpost::CommandLine::Value(L"--probe-mentions"))
        return Kabelpost::Probes::RunMentionsProbe(*text);
    if (Kabelpost::CommandLine::Has(L"--probe-summary"))
        return Kabelpost::Probes::RunSummaryProbe();
    if (Kabelpost::CommandLine::Has(L"--probe-groups"))
        return Kabelpost::Probes::RunGroupsProbe();
    if (Kabelpost::CommandLine::Has(L"--probe-folders"))
        return Kabelpost::Probes::RunFoldersProbe();
    if (auto folder = Kabelpost::CommandLine::Value(L"--probe-panel-window"))
        return Kabelpost::Probes::RunPanelWindowProbe(*folder);
    if (auto folder = Kabelpost::CommandLine::Value(L"--probe-panel"))
        return Kabelpost::Probes::RunPanelProbe(*folder);
    if (Kabelpost::CommandLine::Has(L"--probe-toast"))
        return Kabelpost::Probes::RunToastProbe();
    if (Kabelpost::CommandLine::Has(L"--probe-signin"))
        return Kabelpost::Probes::RunSignInProbe(L"consumers");
    if (auto authority = Kabelpost::CommandLine::Value(L"--probe-signin"))
        return Kabelpost::Probes::RunSignInProbe(*authority);

    return RunHost();
}
