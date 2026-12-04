#include "pch.h"
#include "Host.h"
#include "CommandLine.h"
#include "Calendar/Remote.h"
#include "Native/Shell.h"
#include "Store/MailStore.h"
#include "Ui/MainModel.h"
#include "Mail/AccountSetup.h"
#include "Mime/Draft.h"
#include "Native/Credentials.h"
#include "Native/Toasts.h"
#include "Native/BrowserSignIn.h"

#include <map>
#include <set>
#include <winrt/Windows.Networking.Connectivity.h>
#include "Strings.h"
#include "Trace.h"

namespace Kabelpost
{
    namespace
    {
        /// Segoe Fluent Icons / MDL2 "Mail".
        constexpr wchar_t MailGlyph = L'';

        enum MenuCommand : UINT { MenuOpen = 1, MenuSettings, MenuQuit };

        std::wstring Quote(std::wstring const& s)
        {
            return L"\"" + s + L"\"";
        }

        long long UnixNow()
        {
            FILETIME now{};
            GetSystemTimeAsFileTime(&now);
            ULARGE_INTEGER ticks{ { now.dwLowDateTime, now.dwHighDateTime } };
            // 100 ns ticks since 1601 to seconds since 1970.
            return static_cast<long long>(ticks.QuadPart / 10'000'000ULL) - 11'644'473'600LL;
        }

        /// A list of message ids from the window.
        std::vector<int64_t> IdsOf(Link::Message const& message, wchar_t const* name)
        {
            std::vector<int64_t> ids;
            if (auto list = message.Find(name))
                for (auto const& item : list->Items())
                    if (auto id = static_cast<int64_t>(item.AsNumber().value_or(0)); id > 0) ids.push_back(id);
            return ids;
        }

        /// Messages by their account: one History entry for each.
        std::map<int64_t, std::vector<int64_t>> ByAccount(Core::Store::MailStore& store, std::vector<int64_t> const& ids)
        {
            std::map<int64_t, std::vector<int64_t>> accounts;
            for (auto id : ids)
                if (auto m = store.Message(id))
                    if (auto folder = store.Folder(m->FolderId)) accounts[folder->AccountId].push_back(id);
            return accounts;
        }
    }

    Host::Host(winrt::Windows::System::DispatcherQueue const& dispatcher)
        : m_dispatcher(dispatcher)
    {
        m_settings = Core::AppSettings::LoadDefault();
        m_link = std::make_unique<Link::Endpoint>(Link::HostClass, [this](Link::Message const& m) { OnMessage(m); });

        // A first start has seen everything there is: mail that arrives in
        // the first sync is not "new" to someone who has never looked.
        if (m_settings.LastSeen == 0)
        {
            m_settings.LastSeen = UnixNow();
            m_settings.Save();
        }

        // --simulate-accounts=N: made-up mail for looking at the UI, and no
        // sync. Otherwise the store, kept current by the sync service.
        if (auto simulate = CommandLine::Value(L"--simulate-accounts"))
        {
            m_simulated = true;
            m_mail = Core::MailSummary::Simulated(_wtoi(simulate->c_str()), UnixNow());
        }
        // --demo=folder: made-up mail in a store of its own (Main.cpp), shown
        // as it is - nothing to sync it with.
        else if (CommandLine::Value(L"--demo"))
        {
            SummarizeNow();
        }
        else
        {
            Mail::SyncService::Callbacks callbacks;
            callbacks.Changed = [this] { OnStoreChanged(); };
            callbacks.BodyReady = [this](int64_t id, bool ok)
            {
                auto m = Link::Make(Link::Type::BodyReady);
                m.Set(L"id", static_cast<double>(id));
                m.Set(L"ok", ok);
                Send(m);
                auto [first, last] = m_mcpFetches.equal_range(id);
                for (auto it = first; it != last; ++it)
                {
                    auto answer = Core::Json::Value::MakeObject();
                    answer.Set(L"ok", ok);
                    AnswerMcp(it->second.Client, it->second.Request, answer);
                }
                m_mcpFetches.erase(first, last);
            };
            callbacks.Status = [this](int64_t accountId, std::wstring const& problem, bool needsUser)
            {
                std::wstring address;
                try
                {
                    Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), true);
                    if (auto account = store.Account(accountId)) address = account->Address;
                }
                catch (Core::Store::StoreError const&)
                {
                }
                auto m = Link::Make(Link::Type::AccountProblem);
                m.Set(L"address", address);
                m.Set(L"id", static_cast<double>(accountId));
                m.Set(L"text", problem);
                m.Set(L"needsUser", needsUser);
                Send(m);
            };
            callbacks.ServerSearchDone = [this](int found)
            {
                m_serverFound += found;
                if (m_serverSearches > 0 && --m_serverSearches == 0)
                {
                    auto m = Link::Make(Link::Type::ServerSearchDone);
                    m.Set(L"found", m_serverFound);
                    Send(m);
                }
            };
            m_sync = std::make_unique<Mail::SyncService>(dispatcher, std::move(callbacks));
            m_sync->SetKeepMonths(m_settings.KeepMonths);
            m_sync->SetMovePromotions(m_settings.MovePromotions);
            m_sync->SetReadPromotions(m_settings.ReadPromotions);
            m_sync->SetReadSpam(m_settings.ReadSpam);

            // Accounts from before sending was possible learn where to send.
            try
            {
                Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
                for (auto account : store.Accounts())
                {
                    if (!account.SmtpHost.empty()) continue;
                    Mail::AccountSetup::FillSmtp(account);
                    store.SaveAccount(account);
                    Trace::Log(L"setup: " + account.Address + L" sends through " + Core::Json::FromUtf8(account.SmtpHost));
                }
            }
            catch (Core::Store::StoreError const& e)
            {
                Trace::Log(L"store: " + e.Message);
            }

            Mail::OutboxService::Callbacks outbox;
            outbox.Result = [this](Mail::OutboxService::News const& news) { OnOutgoingResult(news); };
            outbox.UploadsWaiting = [this](int64_t accountId) { if (m_sync) m_sync->SyncAccount(accountId); };
            m_outbox = std::make_unique<Mail::OutboxService>(dispatcher, std::move(outbox));
            SummarizeNow();
            m_sync->Reload();
            m_calendar = std::make_unique<Mail::CalendarService>(
                dispatcher, [this] { OnStoreChanged(); },
                [this](int64_t request, std::wstring const& problem)
                {
                    auto m = Link::Make(Link::Type::EventWritten);
                    m.Set(L"request", static_cast<double>(request));
                    m.Set(L"problem", problem);
                    Send(m);
                });
        }

        m_tray = std::make_unique<TrayIcon>(MailGlyph, [this] { OnTrayClick(); }, [this] { OnTrayRightClick(); });

        Panel::Actions panel;
        panel.OpenMessage = [this](int64_t id) { OpenMessage(id); };
        panel.OpenMain = [this] { Open(L"--main"); };
        panel.OpenSettings = [this] { Open(L"--settings"); };
        panel.Seen = [this] { MarkSeen(); };
        m_panel = std::make_unique<Panel::Window>(std::move(panel));
        RefreshPanel();

        // Idle connections do not notice sleep or a new network: they are
        // made again whenever either happens.
        m_tray->Resumed = [this] { if (m_sync) m_sync->Reconnect(); };
        using winrt::Windows::Networking::Connectivity::NetworkInformation;
        m_networkChanged = NetworkInformation::NetworkStatusChanged([this](auto&&)
        {
            m_dispatcher.TryEnqueue([this]
            {
                auto profile = NetworkInformation::GetInternetConnectionProfile();
                Trace::Log(std::wstring(L"network: changed, ") + (profile ? L"online" : L"offline"));
                if (profile && m_sync) m_sync->Reconnect();
                if (profile && m_outbox) m_outbox->Wake();
            });
        });
        UpdateBadge();
        SetupNotifications();

        // Started by hand - from Start, or a shortcut - the main window opens.
        // Started with Windows (--background, as the Run key has it), only the
        // icon appears. The debugging switches open what they name.
        using CommandLine::Has;
        auto mailto = Native::Shell::MailtoLink();
        if (!mailto.empty())
            OpenMailto(mailto);
        else if (Has(L"--settings"))
            Open(L"--settings");
        else if (Has(L"--show"))
            Open(L"--show");
        else if (!Native::Shell::StartedAtSignIn())
            Open(L"--main");
    }

    Host::~Host()
    {
        // A summary still being read is waited for, and dropped.
        *m_alive = false;
        if (m_summarizer.joinable()) m_summarizer.join();
        if (m_networkChanged)
            winrt::Windows::Networking::Connectivity::NetworkInformation::NetworkStatusChanged(m_networkChanged);
        m_outbox.reset();
        m_sync.reset();
        if (m_uiWait) UnregisterWaitEx(m_uiWait, INVALID_HANDLE_VALUE);
        if (m_uiProcess) CloseHandle(m_uiProcess);
    }

    // ------------------------------------------------------------ tray

    void Host::OnTrayClick()
    {
        // The panel is this process's own window: nothing to start.
        if (m_panel) m_panel->Toggle();
    }

    void Host::OnTrayRightClick()
    {
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, MenuOpen, Strings::Get(L"MenuOpen").c_str());
        AppendMenuW(menu, MF_STRING, MenuSettings, Strings::Get(L"MenuSettings").c_str());
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, MenuQuit, Strings::Get(L"MenuQuit").c_str());
        SetMenuDefaultItem(menu, MenuOpen, FALSE);

        // The menu belongs to the icon's window, which must be foreground for
        // the menu to close when the user clicks elsewhere.
        POINT at{};
        GetCursorPos(&at);
        HWND owner = m_tray->Hwnd();
        SetForegroundWindow(owner);
        UINT flags = TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON |
                     (GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : TPM_LEFTALIGN);
        UINT command = TrackPopupMenuEx(menu, flags, at.x, at.y, owner, nullptr);
        PostMessageW(owner, WM_NULL, 0, 0);
        DestroyMenu(menu);

        switch (command)
        {
        case MenuOpen: Open(L"--main"); break;
        case MenuSettings: Open(L"--settings"); break;
        case MenuQuit: Quit(); break;
        }
    }

    namespace
    {
        /// The tray's summary of the store, for the settings as they are.
        std::optional<Core::MailSummary> Summarize(Core::AppSettings const& settings)
        {
            try
            {
                Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
                return store.Summary(Core::AppSettings::MaxPanelMessageCount, settings.HidePromotions,
                                     [&](std::wstring const& address) { return Core::Ui::PanelFoldersOf(settings, address); });
            }
            catch (Core::Store::StoreError const& e)
            {
                Trace::Log(L"store: " + e.Message);
                return std::nullopt;
            }
        }
    }

    void Host::SummarizeNow()
    {
        if (m_simulated) return;
        auto started = Trace::NowMs();
        if (auto mail = Summarize(m_settings)) OnSummary(std::move(*mail), Trace::NowMs() - started);
    }

    void Host::OnStoreChanged()
    {
        if (m_simulated) return;
        // One read at a time; whatever changes meanwhile is in the next.
        if (m_summarizing)
        {
            m_summaryAgain = true;
            return;
        }
        m_summarizing = true;
        if (m_summarizer.joinable()) m_summarizer.join(); // done already: it posted its result
        m_summarizer = std::thread([settings = m_settings, dispatcher = m_dispatcher, alive = m_alive, this]
        {
            auto started = Trace::NowMs();
            auto mail = Summarize(settings);
            double ms = Trace::NowMs() - started;
            dispatcher.TryEnqueue([alive, this, mail = std::move(mail), ms]() mutable
            {
                if (!*alive) return;
                m_summarizing = false;
                if (mail) OnSummary(std::move(*mail), ms);
                if (std::exchange(m_summaryAgain, false)) OnStoreChanged();
            });
        });
    }

    void Host::OnSummary(Core::MailSummary mail, double ms)
    {
        m_mail = std::move(mail);
        Trace::Log(L"store: summary in " + std::to_wstring(std::lround(ms)) + L" ms");
        UpdateBadge();
        RefreshPanel();
        Notify();
        auto m = Link::Make(Link::Type::Mail);
        m.Set(L"mail", m_mail.ToJson());
        Send(m);
    }

    // ------------------------------------------------------------ notifications

    void Host::SetupNotifications()
    {
        m_notificationsReady = Native::Toasts::Register();
        Trace::Log(m_notificationsReady ? L"notifications: registered" : L"notifications: could not register");
    }

    namespace
    {
        /// "action=read&id=5" to its parts.
        std::pair<std::wstring, int64_t> ParseToastArguments(std::wstring const& arguments)
        {
            std::wstring action = L"open";
            int64_t id = 0;
            size_t at = 0;
            while (at <= arguments.size())
            {
                auto end = arguments.find(L'&', at);
                if (end == std::wstring::npos) end = arguments.size();
                auto pair = arguments.substr(at, end - at);
                auto equals = pair.find(L'=');
                if (equals != std::wstring::npos)
                {
                    auto name = pair.substr(0, equals);
                    auto value = pair.substr(equals + 1);
                    if (name == L"action") action = value;
                    else if (name == L"id") id = _wtoi64(value.c_str());
                }
                at = end + 1;
            }
            return { action, id };
        }
    }

    void Host::Notify()
    {
        long long newest = m_notifiedUpTo;
        for (auto const& m : m_mail.Latest) newest = std::max(newest, m.Received);

        // What was there at the start is not news.
        if (m_notifiedUpTo == 0 || !m_notificationsReady || !m_settings.Notifications || m_simulated)
        {
            m_notifiedUpTo = newest;
            return;
        }

        // Unread, newly arrived, recent - not old mail a sync brought in - for
        // an address the panel shows.
        long long recent = UnixNow() - 15 * 60;
        std::vector<Core::MessageSummary> fresh;
        for (auto const& m : m_mail.Latest)
            if (m.Received > m_notifiedUpTo && m.Received > recent && m.Unread &&
                !m_settings.PanelHiddenIdentities.contains(m.Identity))
                fresh.push_back(m);
        m_notifiedUpTo = newest;
        if (fresh.empty()) return;

        // Clicks come on a pool thread; they are handled here.
        auto activated = [this](std::wstring const& arguments)
        {
            auto [action, id] = ParseToastArguments(arguments);
            m_dispatcher.TryEnqueue([this, action, id] { OnNotification(action, id); });
        };

        if (fresh.size() > 3)
        {
            // A burst is one notification, not a stack of them.
            Native::Toasts::Show({ Strings::Format(L"ToastMany", { std::to_wstring(fresh.size()) }),
                                   fresh.front().From + L": " + fresh.front().Subject },
                                 L"", L"action=main", {}, L"", activated);
            return;
        }
        bool several = m_mail.Identities.size() > 1;
        for (auto const& m : fresh)
        {
            auto id = std::to_wstring(m.Id);
            Native::Toasts::Show({ m.From, m.Subject.empty() ? Strings::Get(L"NoSubject") : m.Subject },
                                 several ? m.Identity : L"", L"action=open&id=" + id,
                                 { { Strings::Get(L"ToastMarkRead"), L"action=read&id=" + id },
                                   { Strings::Get(L"ToastArchive"), L"action=archive&id=" + id } },
                                 id, activated);
        }
        Trace::Log(L"notifications: " + std::to_wstring(fresh.size()) + L" shown");
    }

    void Host::OnNotification(std::wstring const& action, int64_t messageId)
    {
        Trace::Log(L"notifications: " + action);
        if (action == L"main" || messageId == 0)
        {
            Open(L"--main");
            return;
        }
        if (action == L"open")
        {
            OpenMessage(messageId);
            return;
        }

        // Read or archived from the notification: as from the window - here
        // at once, then to the server.
        try
        {
            Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
            if (action == L"read")
            {
                store.NoteHistory("seen", { messageId });
                store.SetFlag(messageId, "seen", true);
            }
            else if (action == L"archive")
            {
                if (auto message = store.Message(messageId))
                    if (auto folder = store.Folder(message->FolderId))
                        if (auto archive = store.FolderWithRole(folder->AccountId, "archive"); archive && archive->Id != folder->Id)
                        {
                            store.NoteHistory("move", { messageId }, archive->Id);
                            store.MoveMessage(messageId, archive->Id);
                        }
            }
        }
        catch (Core::Store::StoreError const& e)
        {
            Trace::Log(L"notifications: " + e.Message);
            return;
        }
        Native::Toasts::Remove(std::to_wstring(messageId));
        OnStoreChanged();
        if (m_sync) m_sync->SyncAccountOf(messageId);
    }

    void Host::OpenMailto(std::wstring const& url)
    {
        m_pendingMailto = url;
        if (m_uiState == UiState::Connected)
        {
            AllowSetForegroundWindow(m_uiProcessId);
            auto m = Link::Make(Link::Type::ComposeMailto);
            m.Set(L"url", std::exchange(m_pendingMailto, {}));
            Send(m);
            return;
        }
        Open(L"--main");
    }

    void Host::OpenMessage(int64_t messageId)
    {
        m_pendingMessage = messageId;
        if (m_uiState == UiState::Connected)
        {
            AllowSetForegroundWindow(m_uiProcessId);
            auto m = Link::Make(Link::Type::OpenMessage);
            m.Set(L"id", static_cast<double>(std::exchange(m_pendingMessage, 0)));
            Send(m);
            return;
        }
        // Sent once the UI is there (OnUiConnected).
        Open(L"--main");
    }

    void Host::UpdateBadge()
    {
        if (!m_tray) return; // the first read of the store comes before the icon
        bool badge = m_mail.HasNewSince(m_settings.LastSeen, m_settings.PanelHiddenIdentities);
        m_tray->SetBadge(badge, Strings::Get(badge ? L"TrayTipNewMail" : L"TrayTip"));
    }

    void Host::MarkSeen()
    {
        m_settings.LastSeen = UnixNow();
        m_settings.Save();
        UpdateBadge();
    }

    void Host::RefreshPanel()
    {
        if (m_panel) m_panel->SetContent(Panel::ContentOf(m_mail, m_settings));
    }

    // ------------------------------------------------------------ the UI process

    void Host::Open(wchar_t const* action)
    {
        if (std::wstring_view(action) == L"--show")
        {
            if (m_panel) m_panel->Show();
            return;
        }
        switch (m_uiState)
        {
        case UiState::Connected:
            AllowSetForegroundWindow(m_uiProcessId);
            Send(Link::Make(std::wstring_view(action) == L"--settings" ? Link::Type::OpenSettings : Link::Type::OpenMain));
            break;
        case UiState::Starting:
            m_pendingAction = action;
            break;
        case UiState::None:
            LaunchUi(action);
            break;
        }
    }

    void Host::LaunchUi(wchar_t const* action)
    {
        auto exe = Native::Shell::ExecutablePath();
        std::wstring command = Quote(exe) + L" --ui " + action;

        wchar_t hwnd[32];
        swprintf_s(hwnd, L" --host=%llu", static_cast<unsigned long long>(reinterpret_cast<UINT_PTR>(m_link->Hwnd())));
        command += hwnd;

        // What the host was started with that is really the UI's business.
        for (auto name : { L"--theme", L"--lang", L"--page", L"--hover" })
            if (auto value = CommandLine::Value(name))
                command += L" " + std::wstring(name) + L"=" + Quote(*value);

        Trace::Log(L"ui: starting (" + std::wstring(action) + L")");

        STARTUPINFOW startup{ sizeof(startup) };
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup,
                            &process))
        {
            Trace::Log(L"ui: could not start (" + std::to_wstring(GetLastError()) + L")");
            return;
        }

        CloseHandle(process.hThread);

        // Ours to pass on: the click that asked for the window.
        AllowSetForegroundWindow(process.dwProcessId);

        if (m_uiProcess) CloseHandle(m_uiProcess);
        m_uiProcess = process.hProcess;
        m_uiProcessId = process.dwProcessId;
        m_uiState = UiState::Starting;
        m_pendingAction.clear();

        // Its exit, however it comes - a quit, a close, a crash - arrives on
        // the thread pool and is handed back to this thread.
        RegisterWaitForSingleObject(&m_uiWait, m_uiProcess, [](void* context, BOOLEAN)
        {
            auto self = static_cast<Host*>(context);
            self->m_dispatcher.TryEnqueue([self] { self->OnUiGone(); });
        }, this, INFINITE, WT_EXECUTEONLYONCE);
    }

    void Host::OnUiConnected(HWND hwnd)
    {
        DWORD processId = 0;
        GetWindowThreadProcessId(hwnd, &processId);

        // Only the UI this host started. One started by hand finds the host
        // too, but a second copy of the windows would only confuse.
        if (processId != m_uiProcessId)
        {
            Trace::Log(L"ui: ignoring a UI this host did not start");
            return;
        }

        m_uiHwnd = hwnd;
        m_uiState = UiState::Connected;
        Trace::Log(L"ui: connected");

        Send(MakeState());

        if (!m_pendingAction.empty())
        {
            auto action = std::exchange(m_pendingAction, {});
            Open(action.c_str());
        }
        for (auto const& confirm : std::exchange(m_pendingConfirms, {})) Send(confirm);
        if (!m_pendingMailto.empty())
        {
            auto m = Link::Make(Link::Type::ComposeMailto);
            m.Set(L"url", std::exchange(m_pendingMailto, {}));
            Send(m);
        }
        if (m_pendingMessage)
        {
            auto m = Link::Make(Link::Type::OpenMessage);
            m.Set(L"id", static_cast<double>(std::exchange(m_pendingMessage, 0)));
            Send(m);
        }
    }

    void Host::OnUiGone()
    {
        if (m_uiWait)
        {
            UnregisterWaitEx(m_uiWait, nullptr);
            m_uiWait = nullptr;
        }
        if (m_uiProcess)
        {
            CloseHandle(m_uiProcess);
            m_uiProcess = nullptr;
        }

        m_uiProcessId = 0;
        m_uiHwnd = nullptr;
        m_uiState = UiState::None;
        Trace::Log(L"ui: gone");

        // Asked for while the UI was on its way out.
        if (!m_pendingAction.empty())
            LaunchUi(std::exchange(m_pendingAction, {}).c_str());
    }

    // ------------------------------------------------------------ messages

    void Host::OnMessage(Link::Message const& message)
    {
        auto type = Link::TypeOf(message);

        if (type == Link::Type::Hello)
        {
            auto hwnd = message.Find(L"hwnd");
            if (auto number = hwnd ? hwnd->AsNumber() : std::nullopt)
                OnUiConnected(reinterpret_cast<HWND>(static_cast<UINT_PTR>(*number)));
        }
        else if (type == Link::Type::SaveSettings)
        {
            auto settings = message.Find(L"settings");
            if (!settings) return;

            // When the user last looked is the host's to know: the UI's copy
            // may predate a "seen" it sent itself.
            auto lastSeen = m_settings.LastSeen;
            auto keepMonths = m_settings.KeepMonths;
            auto hidePromotions = m_settings.HidePromotions;
            auto panelFolders = m_settings.PanelFolders;
            auto panelHidden = m_settings.PanelHiddenIdentities;
            auto movePromotions = m_settings.MovePromotions;
            auto readPromotions = m_settings.ReadPromotions;
            auto readSpam = m_settings.ReadSpam;
            m_settings = Core::AppSettings::FromJson(*settings);
            m_settings.LastSeen = std::max(m_settings.LastSeen, lastSeen);
            m_settings.Save();
            UpdateBadge();
            RefreshPanel();

            // Less kept: the next sync lets older mail go. More kept: it
            // fetches it again.
            if (m_sync && keepMonths != m_settings.KeepMonths)
            {
                m_sync->SetKeepMonths(m_settings.KeepMonths);
                m_sync->SyncNow();
            }
            // Promotions shown apart, or moved on the server, now or no more.
            // Promotions apart, or the panel's folders, changed: the
            // summary made again.
            if (hidePromotions != m_settings.HidePromotions || panelFolders != m_settings.PanelFolders ||
                panelHidden != m_settings.PanelHiddenIdentities)
                OnStoreChanged();
            if (m_sync && (movePromotions != m_settings.MovePromotions || readPromotions != m_settings.ReadPromotions ||
                           readSpam != m_settings.ReadSpam))
            {
                m_sync->SetMovePromotions(m_settings.MovePromotions);
                m_sync->SetReadPromotions(m_settings.ReadPromotions);
                m_sync->SetReadSpam(m_settings.ReadSpam);
                m_sync->SyncNow();
            }
        }
        else if (type == Link::Type::Seen)
        {
            MarkSeen();
        }
        else if (type == Link::Type::FetchBody)
        {
            auto id = message.Find(L"id");
            if (auto number = id ? id->AsNumber() : std::nullopt; number && m_sync)
                m_sync->FetchBody(static_cast<int64_t>(*number));
        }
        else if (type == Link::Type::SetFlag)
        {
            auto ids = IdsOf(message, L"ids");
            auto kind = message.Find(L"kind");
            auto value = message.Find(L"value");
            auto record = message.Find(L"record");
            if (ids.empty() || !kind || !value) return;
            auto flag = Core::Json::ToUtf8(kind->AsString().value_or(L""));
            bool on = value->AsBool().value_or(false);

            // Here first - the change shows at once and survives a restart -
            // then to the server, by the account's sync.
            std::set<int64_t> accounts;
            try
            {
                Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
                if (record && record->AsBool().value_or(false))
                    for (auto const& [account, some] : ByAccount(store, ids))
                        store.NoteHistory(flag == "flagged" ? (on ? "flag" : "unflag") : (on ? "seen" : "unseen"), some);
                for (auto id : ids)
                {
                    if (auto m = store.Message(id))
                        if (auto folder = store.Folder(m->FolderId)) accounts.insert(folder->AccountId);
                    store.SetFlag(id, flag, on);
                }
            }
            catch (Core::Store::StoreError const& e)
            {
                Trace::Log(L"set flag: " + e.Message);
                return;
            }
            OnStoreChanged();
            if (m_sync)
                for (auto account : accounts) m_sync->SyncAccount(account);
        }
        else if (type == Link::Type::MoveMessage || type == Link::Type::DeleteMessage)
        {
            // Each with where it goes: to the trash (0), or a folder.
            std::vector<std::pair<int64_t, int64_t>> moves;
            if (type == Link::Type::DeleteMessage)
            {
                for (auto id : IdsOf(message, L"ids")) moves.emplace_back(id, 0);
            }
            else if (auto list = message.Find(L"moves"))
            {
                for (auto const& pair : list->Items())
                    if (pair.Items().size() == 2)
                        moves.emplace_back(static_cast<int64_t>(pair.Items()[0].AsNumber().value_or(0)),
                                           static_cast<int64_t>(pair.Items()[1].AsNumber().value_or(0)));
            }
            std::erase_if(moves, [](auto const& move) { return move.first <= 0; });
            if (moves.empty()) return;

            std::set<int64_t> accounts;
            try
            {
                Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
                // On the History page, as it was before: one entry for each
                // place they go, in each account.
                std::map<int64_t, std::vector<int64_t>> byTarget;
                for (auto const& [id, target] : moves) byTarget[target].push_back(id);
                for (auto const& [target, ids] : byTarget)
                    for (auto const& [account, some] : ByAccount(store, ids))
                    {
                        store.NoteHistory(target ? "move" : "delete", some, target);
                        accounts.insert(account);
                    }

                for (auto const& [messageId, target] : moves)
                {
                    // Out of Drafts: the draft written here goes with it - or
                    // Drafts would list it again, as not on the server.
                    if (auto m = store.Message(messageId); m && !m->MessageId.empty())
                        if (auto folder = store.Folder(m->FolderId); folder && folder->Role == "drafts")
                            if (auto local = store.DraftWithMessageId("<" + m->MessageId + ">"); local && !local->Sending)
                            {
                                Core::Drafts::RemoveFiles(Core::Drafts::Content::FromText(local->Content));
                                store.DeleteDraft(local->Id);
                            }
                    if (target) store.MoveMessage(messageId, target);
                    else store.DeleteMessage(messageId);
                }
            }
            catch (Core::Store::StoreError const& e)
            {
                Trace::Log(L"move: " + e.Message);
                return;
            }
            OnStoreChanged();
            if (m_sync)
                for (auto account : accounts) m_sync->SyncAccount(account);
        }
        else if (type == Link::Type::UndoHistory)
        {
            auto id = message.Find(L"id");
            auto historyId = id ? static_cast<int64_t>(id->AsNumber().value_or(0)) : 0;
            int64_t accountId = 0;
            try
            {
                Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
                for (auto const& entry : store.History())
                    if (entry.Id == historyId) accountId = entry.AccountId;
                Trace::Log(L"history: undone, " + std::to_wstring(store.UndoHistory(historyId)) + L" messages");
            }
            catch (Core::Store::StoreError const& e)
            {
                Trace::Log(L"history: " + e.Message);
                return;
            }
            OnStoreChanged();
            // Moved back on the server: every folder looked at again, so it is
            // where it was here too.
            if (m_sync && accountId) m_sync->SyncAccount(accountId, true);
        }
        else if (type == Link::Type::KeepSender)
        {
            auto id = message.Find(L"id");
            auto messageId = id ? static_cast<int64_t>(id->AsNumber().value_or(0)) : 0;
            try
            {
                Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
                auto m = store.Message(messageId);
                if (!m) return;
                auto folder = store.Folder(m->FolderId);
                if (!folder) return;
                store.NoteHistory("keepSender", { messageId });
                store.KeepSender(folder->AccountId, m->FromAddress);
                // Moved out already: back into the Inbox.
                if (folder->RawName == Core::Store::MailStore::PromotionsFolder)
                    if (auto inbox = store.FolderWithRole(folder->AccountId, "inbox")) store.MoveMessage(messageId, inbox->Id);
            }
            catch (Core::Store::StoreError const& e)
            {
                Trace::Log(L"promotions: " + e.Message);
                return;
            }
            OnStoreChanged();
            if (m_sync) m_sync->SyncAccountOf(messageId);
        }
        else if (type == Link::Type::PromotionsBack)
        {
            auto account = message.Find(L"account");
            auto accountId = account ? static_cast<int64_t>(account->AsNumber().value_or(0)) : 0;
            try
            {
                Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
                auto inbox = store.FolderWithRole(accountId, "inbox");
                for (auto const& f : store.Folders(accountId))
                    if (inbox && f.RawName == Core::Store::MailStore::PromotionsFolder)
                        Trace::Log(L"promotions: " + std::to_wstring(store.QueueMoveAll(f.Id, inbox->Id)) + L" back to the Inbox");
            }
            catch (Core::Store::StoreError const& e)
            {
                Trace::Log(L"promotions: " + e.Message);
                return;
            }
            OnStoreChanged();
            if (m_sync) m_sync->SyncAccount(accountId);
        }
        else if (type == Link::Type::MarkAllRead)
        {
            auto folder = message.Find(L"folder");
            auto address = message.Find(L"address");
            auto folderId = folder ? static_cast<int64_t>(folder->AsNumber().value_or(0)) : 0;
            int64_t accountId = 0;
            // Whatever happens, the window's spinner stops once the counts
            // have gone to it.
            auto tag = message.Find(L"tag");
            struct Done
            {
                Host* Self;
                std::wstring Tag;
                ~Done()
                {
                    auto m = Link::Make(Link::Type::MarkAllReadDone);
                    m.Set(L"tag", Tag);
                    Self->Send(m);
                }
            } done{ this, tag ? tag->AsString().value_or(L"") : L"" };
            try
            {
                Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
                // An account's Promotions: its Inbox's promotions and its
                // Promotions folder.
                // A whole address: every folder its unread count counts.
                if (auto whole = message.Find(L"whole"); whole && whole->AsBool().value_or(false))
                {
                    auto account = message.Find(L"account");
                    accountId = account ? static_cast<int64_t>(account->AsNumber().value_or(0)) : 0;
                    auto whose = address ? address->AsString().value_or(L"") : L"";
                    std::vector<int64_t> marked;
                    int count = store.MarkAddressRead(accountId, whose, Core::Ui::UsesLabels(store.Folders(accountId)), &marked);
                    store.NoteHistory("markAllRead", marked, 0, whose);
                    Trace::Log(L"mark all read: " + std::to_wstring(count) + L" of an address");
                    OnStoreChanged();
                    if (m_sync) m_sync->SyncAccount(accountId);
                    return;
                }
                if (auto account = message.Find(L"account"); account && !folderId)
                {
                    accountId = static_cast<int64_t>(account->AsNumber().value_or(0));
                    // One address's: as its Promotions entry lists them.
                    std::optional<Core::Store::IdentityFilter> filter;
                    if (auto whose = message.Find(L"promotionsOf"); whose && whose->AsString())
                        if (auto inbox = store.FolderWithRole(accountId, "inbox"))
                            filter = store.FilterFor(*whose->AsString(), *inbox);
                    std::vector<int64_t> marked;
                    int count = store.MarkPromotionsRead(accountId, Core::Ui::UsesLabels(store.Folders(accountId)), &marked,
                                                         filter && !filter->Empty() ? &*filter : nullptr);
                    store.NoteHistory("markAllRead", marked, 0, Core::Json::FromUtf8(Core::Store::MailStore::PromotionsFolder));
                    Trace::Log(L"mark all read: " + std::to_wstring(count) + L" promotions");
                    OnStoreChanged();
                    if (m_sync) m_sync->SyncAccount(accountId);
                    return;
                }
                auto record = store.Folder(folderId);
                if (!record) return;
                accountId = record->AccountId;
                // A forwarded address's view: only its own mail.
                auto filter = store.FilterFor(address ? address->AsString().value_or(L"") : L"", *record);
                bool labels = Core::Ui::UsesLabels(store.Folders(accountId));
                std::vector<int64_t> marked;
                int count = store.MarkAllRead(folderId, filter.Empty() ? nullptr : &filter, labels, &marked);
                store.NoteHistory("markAllRead", marked, 0, record->Leaf());
                Trace::Log(L"mark all read: " + std::to_wstring(count));
            }
            catch (Core::Store::StoreError const& e)
            {
                Trace::Log(L"mark all read: " + e.Message);
                return;
            }
            OnStoreChanged();
            if (m_sync) m_sync->SyncAccount(accountId);
        }
        else if (type == Link::Type::CreateFolder)
        {
            auto account = message.Find(L"account");
            auto raw = message.Find(L"raw");
            auto name = message.Find(L"name");
            auto delimiter = message.Find(L"delimiter");
            auto accountId = account ? static_cast<int64_t>(account->AsNumber().value_or(0)) : 0;
            std::wstring rawName = raw ? raw->AsString().value_or(L"") : std::wstring{};
            std::wstring separator = delimiter ? delimiter->AsString().value_or(L"/") : std::wstring{ L"/" };
            if (!accountId || rawName.empty()) return;
            try
            {
                Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
                auto shown = name ? name->AsString().value_or(rawName) : rawName;
                if (!store.CreateFolder(accountId, Core::Json::ToUtf8(rawName), shown, separator.empty() ? L'/' : separator[0]))
                    return;
                Core::Store::HistoryRecord created;
                created.AccountId = accountId;
                created.Kind = "createFolder";
                created.Place = shown;
                store.NoteHistory(created);
            }
            catch (Core::Store::StoreError const& e)
            {
                Trace::Log(L"folder: " + e.Message);
                return;
            }
            Trace::Log(L"folder: creating one");
            OnStoreChanged();
            if (m_sync) m_sync->SyncAccount(accountId);
        }
        else if (type == Link::Type::EmptyFolder)
        {
            auto id = message.Find(L"id");
            auto folderId = id ? static_cast<int64_t>(id->AsNumber().value_or(0)) : 0;
            int64_t accountId = 0;
            try
            {
                Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
                auto folder = store.Folder(folderId);
                // Spam and Trash only: nothing else is emptied for good.
                if (!folder || (folder->Role != "junk" && folder->Role != "trash")) return;
                accountId = folder->AccountId;
                int count = store.QueueEmptyFolder(folderId);
                Core::Store::HistoryRecord emptied;
                emptied.AccountId = accountId;
                emptied.Kind = "empty";
                emptied.TargetRole = folder->Role;
                emptied.Place = folder->Leaf();
                emptied.Count = count;
                if (count) store.NoteHistory(emptied);
                Trace::Log(L"folder: emptying " + std::to_wstring(count));
            }
            catch (Core::Store::StoreError const& e)
            {
                Trace::Log(L"folder: " + e.Message);
                return;
            }
            OnStoreChanged();
            if (m_sync) m_sync->SyncAccount(accountId);
        }
        else if (type == Link::Type::DeleteFolder)
        {
            auto id = message.Find(L"id");
            auto folderId = id ? static_cast<int64_t>(id->AsNumber().value_or(0)) : 0;
            int64_t accountId = 0;
            try
            {
                Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
                auto folder = store.Folder(folderId);
                if (!folder) return;
                accountId = folder->AccountId;
                Core::Store::HistoryRecord deleted;
                deleted.AccountId = accountId;
                deleted.Kind = "deleteFolder";
                deleted.Place = folder->Name;
                store.NoteHistory(deleted);
                store.DeleteFolder(folderId);
            }
            catch (Core::Store::StoreError const& e)
            {
                Trace::Log(L"folder: " + e.Message);
                return;
            }
            Trace::Log(L"folder: deleting one");
            OnStoreChanged();
            if (m_sync) m_sync->SyncAccount(accountId);
        }
        else if (type == Link::Type::DetectSettings)
        {
            // Off this thread: DNS and HTTPS take a moment, and the tray must
            // not stall meanwhile.
            auto address = message.Find(L"address");
            if (!address || !address->AsString()) return;
            std::thread([this, address = *address->AsString()]
            {
                winrt::init_apartment(winrt::apartment_type::multi_threaded);
                auto detected = Mail::AccountSetup::Detect(address);
                m_dispatcher.TryEnqueue([this, address, detected]
                {
                    auto const& p = detected.Settings;
                    auto settings = Link::Message::MakeObject();
                    settings.Set(L"name", p.Name);
                    settings.Set(L"imapHost", Core::Json::FromUtf8(p.ImapHost));
                    settings.Set(L"imapPort", p.ImapPort);
                    settings.Set(L"imapSecurity", Core::Json::FromUtf8(p.ImapSecurity));
                    settings.Set(L"userName", Core::Json::FromUtf8(p.UserName));
                    settings.Set(L"auth", Core::Json::FromUtf8(p.Auth));
                    // Signing in on the service's page, when Kabelpost can.
                    if (Native::BrowserSignIn::Available(p.SignIn))
                        settings.Set(L"signIn", Core::Json::FromUtf8(p.SignIn));
                    settings.Set(L"note", p.Note);
                    settings.Set(L"smtpHost", Core::Json::FromUtf8(p.SmtpHost));
                    settings.Set(L"smtpPort", p.SmtpPort);
                    settings.Set(L"smtpSecurity", Core::Json::FromUtf8(p.SmtpSecurity));
                    settings.Set(L"savesSent", p.SavesSent);
                    auto m = Link::Make(Link::Type::SettingsDetected);
                    m.Set(L"address", address);
                    m.Set(L"found", detected.Found);
                    m.Set(L"source", Core::Json::FromUtf8(detected.Source));
                    m.Set(L"settings", std::move(settings));
                    Send(m);
                });
            }).detach();
        }
        else if (type == Link::Type::AddAccount || type == Link::Type::ChangePassword)
        {
            auto password = message.Find(L"password");
            auto secret = Core::Json::ToUtf8(password ? password->AsString().value_or(L"") : L"");
            bool add = type == Link::Type::AddAccount;

            Core::Store::AccountRecord account;
            int64_t accountId = 0;
            if (add)
            {
                auto a = message.Find(L"account");
                if (!a) return;
                auto text = [&](wchar_t const* name) { auto v = a->Find(name); return v ? v->AsString().value_or(L"") : L""; };
                account.Address = text(L"address");
                account.DisplayName = text(L"displayName");
                account.ImapHost = Core::Json::ToUtf8(text(L"imapHost"));
                auto port = a->Find(L"imapPort");
                account.ImapPort = port ? port->AsInt().value_or(993) : 993;
                account.ImapSecurity = Core::Json::ToUtf8(text(L"imapSecurity"));
                account.UserName = Core::Json::ToUtf8(text(L"userName"));
                account.Auth = Core::Json::ToUtf8(text(L"auth"));
                account.SmtpHost = Core::Json::ToUtf8(text(L"smtpHost"));
                auto smtpPort = a->Find(L"smtpPort");
                account.SmtpPort = smtpPort ? smtpPort->AsInt().value_or(465) : 465;
                account.SmtpSecurity = Core::Json::ToUtf8(text(L"smtpSecurity"));
                if (account.SmtpSecurity.empty()) account.SmtpSecurity = "tls";
                auto saves = a->Find(L"savesSent");
                account.ServerSavesSent = saves && saves->AsBool().value_or(false);
                if (account.UserName.empty()) account.UserName = Core::Json::ToUtf8(account.Address);
            }
            else
            {
                auto id = message.Find(L"id");
                accountId = id ? static_cast<int64_t>(id->AsNumber().value_or(0)) : 0;
            }

            std::thread([this, add, account, accountId, secret]() mutable
            {
                winrt::init_apartment(winrt::apartment_type::multi_threaded);
                auto outcome = add ? Mail::AccountSetup::Add(account, secret)
                                   : Mail::AccountSetup::ChangePassword(accountId, secret);
                SecureZeroMemory(secret.data(), secret.size());
                m_dispatcher.TryEnqueue([this, add, address = account.Address, outcome]
                {
                    if (outcome.Ok)
                    {
                        OnStoreChanged();
                        if (m_sync)
                        {
                            if (add) m_sync->Reload();
                            else m_sync->Retry(outcome.AccountId);
                        }
                    }
                    auto m = Link::Make(Link::Type::AccountResult);
                    m.Set(L"address", address);
                    m.Set(L"ok", outcome.Ok);
                    m.Set(L"error", outcome.Error);
                    m.Set(L"authFailed", outcome.AuthenticationFailed);
                    Send(m);
                });
            }).detach();
        }
        else if (type == Link::Type::RemoveAccount)
        {
            auto id = message.Find(L"id");
            auto accountId = id ? static_cast<int64_t>(id->AsNumber().value_or(0)) : 0;
            if (!accountId) return;
            if (m_sync) m_sync->Remove(accountId);
            // Its mail goes with it - every message, body and search entry:
            // seconds on a large account, which would stall the tray and the
            // panel here. The window shows it going until the count, made
            // without it, takes it off.
            Trace::Log(L"setup: removing account " + std::to_wstring(accountId));
            std::thread([accountId, dispatcher = m_dispatcher, alive = m_alive, this]
            {
                winrt::init_apartment(winrt::apartment_type::multi_threaded);
                auto started = Trace::NowMs();
                Mail::AccountSetup::Remove(accountId);
                Trace::Log(L"setup: account " + std::to_wstring(accountId) + L" removed in " +
                           std::to_wstring(std::lround(Trace::NowMs() - started)) + L" ms");
                dispatcher.TryEnqueue([alive, this]
                {
                    if (*alive) OnStoreChanged();
                });
            }).detach();
        }
        else if (type == Link::Type::RetryAccount)
        {
            auto id = message.Find(L"id");
            if (id && m_sync) m_sync->Retry(static_cast<int64_t>(id->AsNumber().value_or(0)));
            // Signed in again: perhaps letting the calendar be read now.
            if (m_calendar) m_calendar->SyncNow();
        }
        else if (type == Link::Type::AccountsChanged)
        {
            Trace::Log(L"accounts changed");
            OnStoreChanged();
            if (m_sync) m_sync->Reload();
            if (m_calendar) m_calendar->SyncNow();
        }
        else if (type == Link::Type::CalendarSync)
        {
            if (m_calendar) m_calendar->SyncNow();
        }
        else if (type == Link::Type::SaveEvent)
        {
            Mail::CalendarService::Write write;
            auto number = [&](wchar_t const* name)
            {
                auto member = message.Find(name);
                return member ? static_cast<int64_t>(member->AsNumber().value_or(0)) : 0;
            };
            write.Request = number(L"request");
            write.CalendarId = number(L"calendar");
            if (auto before = message.Find(L"before")) write.Before = Core::Calendar::EventFromJson(*before);
            if (auto after = message.Find(L"after")) write.After = Core::Calendar::EventFromJson(*after);
            auto remove = message.Find(L"remove");
            write.Remove = remove && remove->AsBool().value_or(false);
            auto decline = message.Find(L"decline");
            write.Decline = decline && decline->AsBool().value_or(false);
            if (m_calendar)
                m_calendar->Save(std::move(write));
            else
            {
                // Nothing to write with - a demo, or made-up mail.
                auto m = Link::Make(Link::Type::EventWritten);
                m.Set(L"request", static_cast<double>(write.Request));
                m.Set(L"problem", L"no calendar service");
                Send(m);
            }
        }
        else if (type == Link::Type::CalendarShown || type == Link::Type::AddFeed || type == Link::Type::RemoveFeed)
        {
            // The store is the host's to write.
            try
            {
                Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
                auto id = message.Find(L"id");
                int64_t calendarId = id ? static_cast<int64_t>(id->AsNumber().value_or(0)) : 0;
                if (type == Link::Type::CalendarShown)
                {
                    auto shown = message.Find(L"shown");
                    store.SetCalendarShown(calendarId, shown && shown->AsBool().value_or(true));
                }
                else if (type == Link::Type::RemoveFeed)
                {
                    // Only a feed: an account's calendars go with the account.
                    if (auto calendar = store.Calendar(calendarId); calendar && calendar->AccountId == 0)
                        store.RemoveCalendar(calendarId);
                }
                else
                {
                    auto url = message.Find(L"url");
                    auto name = message.Find(L"name");
                    Core::Store::CalendarRecord feed;
                    feed.RemoteId = Core::Json::ToUtf8(url ? url->AsString().value_or(L"") : L"");
                    feed.Name = name ? name->AsString().value_or(L"") : L"";
                    auto lower = feed.RemoteId;
                    for (auto& c : lower) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
                    if (!lower.starts_with("https://") && !lower.starts_with("webcal://")) return;
                    store.SaveCalendar(feed);
                    if (m_calendar) m_calendar->SyncNow();
                    Trace::Log(L"calendar: a feed added");
                }
            }
            catch (Core::Store::StoreError const& e)
            {
                Trace::Log(L"calendar: " + e.Message);
                return;
            }
            OnStoreChanged();
        }
        else if (type == Link::Type::SearchServer)
        {
            auto query = message.Find(L"query");
            if (!query || !m_sync) return;
            m_serverFound = 0;
            m_serverSearches = m_sync->SearchServer(query->AsString().value_or(L""));
            if (m_serverSearches == 0)
            {
                auto m = Link::Make(Link::Type::ServerSearchDone);
                m.Set(L"found", 0);
                Send(m);
            }
        }
        else if (type == Link::Type::McpChange)
        {
            OnMcpChange(message);
        }
        else if (type == Link::Type::ConfirmResult)
        {
            OnConfirmResult(message);
        }
        else if (type == Link::Type::SaveDraft || type == Link::Type::SendDraft)
        {
            OnDraft(message, type == Link::Type::SendDraft);
        }
        else if (type == Link::Type::DiscardDraft)
        {
            auto draft = message.Find(L"draft");
            auto draftId = draft ? static_cast<int64_t>(draft->AsNumber().value_or(0)) : 0;
            if (!draftId) return;
            int64_t accountId = 0;
            try
            {
                Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
                if (auto d = store.Draft(draftId))
                {
                    accountId = d->AccountId;
                    Core::Drafts::RemoveFiles(Core::Drafts::Content::FromText(d->Content));
                }
                store.DeleteDraft(draftId);
            }
            catch (Core::Store::StoreError const& e)
            {
                Trace::Log(L"draft: " + e.Message);
            }
            OnStoreChanged();
            if (accountId && m_sync) m_sync->SyncAccount(accountId);
        }
        else if (type == Link::Type::SaveIdentity)
        {
            auto i = message.Find(L"identity");
            if (!i) return;
            auto text = [&](wchar_t const* name) { auto v = i->Find(name); return v ? v->AsString().value_or(L"") : L""; };
            auto number = [&](wchar_t const* name, double fallback) { auto v = i->Find(name); return v ? v->AsNumber().value_or(fallback) : fallback; };
            Core::Store::IdentityRecord identity;
            identity.Id = static_cast<int64_t>(number(L"id", 0));
            identity.AccountId = static_cast<int64_t>(number(L"account", 0));
            identity.Address = text(L"address");
            identity.DisplayName = text(L"displayName");
            auto hide = i->Find(L"hide");
            identity.HideInPrimary = !hide || hide->AsBool().value_or(true);
            identity.SendRoute = text(L"route") == L"relay" ? "relay" : "host";
            identity.RelayHost = Core::Json::ToUtf8(text(L"relayHost"));
            identity.RelayPort = static_cast<int>(number(L"relayPort", 587));
            identity.RelaySecurity = text(L"relaySecurity") == L"tls" ? "tls" : "starttls";
            identity.RelayUser = Core::Json::ToUtf8(text(L"relayUser"));
            auto password = message.Find(L"password");
            auto secret = Core::Json::ToUtf8(password ? password->AsString().value_or(L"") : L"");

            // Off this thread: a relay is tried before it is saved.
            std::thread([this, identity, secret]() mutable
            {
                winrt::init_apartment(winrt::apartment_type::multi_threaded);
                std::wstring error;
                if (!Core::Mime::IsValidAddress(identity.Address))
                    error = Strings::Format(L"SendInvalidAddress", { identity.Address });
                else if (identity.SendRoute == "relay")
                {
                    auto target = Native::Credentials::RelayTarget(identity.Address);
                    if (secret.empty())
                        if (auto saved = Native::Credentials::Read(target)) secret = *saved;
                    if (identity.RelayHost.empty() || secret.empty())
                        error = Strings::Get(L"RelayIncomplete");
                    else
                        error = Mail::OutboxService::TrySmtp(identity.RelayHost, identity.RelayPort, identity.RelaySecurity,
                                                             identity.RelayUser, secret);
                    if (error.empty() &&
                        !Native::Credentials::Save(target, Core::Json::FromUtf8(identity.RelayUser), secret))
                        error = L"Windows would not store the password";
                }
                SecureZeroMemory(secret.data(), secret.size());
                if (error.empty())
                {
                    try
                    {
                        Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
                        store.SaveIdentity(identity);
                    }
                    catch (Core::Store::StoreError const& e)
                    {
                        error = e.Message;
                    }
                }
                m_dispatcher.TryEnqueue([this, address = identity.Address, error]
                {
                    Trace::Log(L"identity: " + address + (error.empty() ? L" saved" : L" not saved: " + error));
                    if (error.empty()) OnStoreChanged();
                    auto m = Link::Make(Link::Type::IdentityResult);
                    m.Set(L"address", address);
                    m.Set(L"ok", error.empty());
                    m.Set(L"error", error);
                    Send(m);
                });
            }).detach();
        }
        else if (type == Link::Type::RemoveIdentity || type == Link::Type::DismissIdentity ||
                 type == Link::Type::UndismissIdentity)
        {
            try
            {
                Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
                if (type == Link::Type::RemoveIdentity)
                {
                    auto id = message.Find(L"id");
                    if (auto identity = store.Identity(id ? static_cast<int64_t>(id->AsNumber().value_or(0)) : 0))
                    {
                        Native::Credentials::Remove(Native::Credentials::RelayTarget(identity->Address));
                        store.RemoveIdentity(identity->Id);
                    }
                }
                else
                {
                    auto account = message.Find(L"account");
                    auto address = message.Find(L"address");
                    auto accountId = account ? static_cast<int64_t>(account->AsNumber().value_or(0)) : 0;
                    std::wstring text = address ? address->AsString().value_or(L"") : std::wstring{};
                    if (accountId && !text.empty())
                    {
                        if (type == Link::Type::DismissIdentity) store.DismissIdentity(accountId, text);
                        else store.UndismissIdentity(accountId, text);
                    }
                }
            }
            catch (Core::Store::StoreError const& e)
            {
                Trace::Log(L"identity: " + e.Message);
            }
            OnStoreChanged();
        }
        else if (type == Link::Type::CancelOutgoing)
        {
            auto outbox = message.Find(L"outbox");
            auto outboxId = outbox ? static_cast<int64_t>(outbox->AsNumber().value_or(0)) : 0;
            int64_t draftId = 0;
            try
            {
                Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
                draftId = store.CancelOutgoing(outboxId);
            }
            catch (Core::Store::StoreError const& e)
            {
                Trace::Log(L"outbox: " + e.Message);
            }
            Trace::Log(L"outbox: " + std::to_wstring(outboxId) + (draftId ? L" taken back" : L" already on its way"));
            auto m = Link::Make(Link::Type::OutgoingCancelled);
            m.Set(L"outbox", static_cast<double>(outboxId));
            m.Set(L"draft", static_cast<double>(draftId));
            Send(m);
        }
        else if (type == Link::Type::SyncNow)
        {
            if (m_sync) m_sync->SyncNow();
        }
        else if (type == Link::Type::OpenMailto)
        {
            auto url = message.Find(L"url");
            if (url) OpenMailto(url->AsString().value_or(L""));
        }
        else if (type == Link::Type::OpenMain)
        {
            // From a second launch of the app (see Main.cpp), not the UI.
            Open(L"--main");
        }
        else if (type == Link::Type::Quit)
        {
            Quit();
        }
    }

    Host::DraftOutcome Host::OnDraft(Link::Message const& message, bool send)
    {
        DraftOutcome outcome;
        auto number = [&](wchar_t const* name)
        {
            auto v = message.Find(name);
            return v ? static_cast<int64_t>(v->AsNumber().value_or(0)) : 0;
        };
        auto request = message.Find(L"request");
        auto requestText = request ? request->AsString().value_or(L"") : L"";
        auto content = message.Find(L"content");
        auto draftContent = content ? Core::Drafts::Content::FromJson(*content) : Core::Drafts::Content{};

        auto refuse = [&](int64_t draftId, std::wstring const& error)
        {
            outcome.Error = error;
            outcome.DraftId = draftId;
            auto m = Link::Make(Link::Type::OutgoingResult);
            m.Set(L"request", requestText);
            m.Set(L"draft", static_cast<double>(draftId));
            m.Set(L"ok", false);
            m.Set(L"permanent", true);
            m.Set(L"subject", draftContent.Subject);
            m.Set(L"error", error);
            Send(m);
        };

        int64_t draftId = number(L"draft");
        try
        {
            Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
            auto account = store.Account(number(L"account"));
            if (!account)
            {
                refuse(draftId, Strings::Get(L"SendNoAccount"));
                return outcome;
            }

            Core::Store::DraftRecord draft;
            if (draftId)
            {
                if (auto existing = store.Draft(draftId)) draft = *existing;
                else draftId = 0; // sent or discarded meanwhile: a new one
            }
            if (!draftId)
            {
                // A draft from the server's Drafts keeps its Message-ID, so
                // its copy there is the one replaced.
                auto given = message.Find(L"messageId");
                draft.MessageId = given ? Core::Json::ToUtf8(given->AsString().value_or(L"")) : "";
                if (draft.MessageId.empty()) draft.MessageId = Core::Mime::MakeMessageId(account->Address);
            }
            draft.Id = draftId;
            draft.AccountId = account->Id;
            draft.Updated = static_cast<long long>(time(nullptr));
            draft.Content = draftContent.ToText();
            draftId = store.SaveDraft(draft);
            outcome.DraftId = draftId;

            // Drafts shows it now: its copy there as it is now - its time,
            // subject and start - or, with none yet, the draft itself (the
            // window lists those too), not only once the copy is up and back.
            int touched = store.TouchDraftCopy(account->Id, draft.MessageId, draftContent.Subject, draftContent.To,
                                               draftContent.Preview(), draft.Updated);
            Trace::Log(L"draft: saved, " + std::to_wstring(touched) + L" copy in Drafts shown as it is now");
            if (!send) OnStoreChanged();

            auto saved = Link::Make(Link::Type::DraftSaved);
            saved.Set(L"request", requestText);
            saved.Set(L"draft", static_cast<double>(draftId));
            Send(saved);

            if (!send)
            {
                if (m_outbox) m_outbox->Wake();
                outcome.Ok = true;
                return outcome;
            }

            // As a forwarded address: through the account, the alias as
            // Reply-To; or through the alias's own relay, really from it.
            Core::Mime::Address from{ account->DisplayName, account->Address };
            std::vector<Core::Mime::Address> replyTo;
            std::optional<Core::Store::IdentityRecord> identity;
            if (!draftContent.Identity.empty()) identity = store.IdentityWithAddress(draftContent.Identity);
            if (identity && identity->AccountId != account->Id) identity.reset();
            bool relay = identity && identity->SendRoute == "relay";
            if (identity)
            {
                auto name = identity->DisplayName.empty() ? account->DisplayName : identity->DisplayName;
                if (relay)
                {
                    from = { name, identity->Address };
                }
                else
                {
                    from = { name, account->Address };
                    replyTo.push_back({ name, identity->Address });
                }
            }

            auto built = Core::Drafts::Build(draftContent, from, draft.MessageId,
                                             [](std::wstring const& path) -> std::optional<std::string>
                                             {
                                                 HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                                                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                                                 if (file == INVALID_HANDLE_VALUE) return std::nullopt;
                                                 LARGE_INTEGER size{};
                                                 GetFileSizeEx(file, &size);
                                                 std::string bytes(static_cast<size_t>(size.QuadPart), '\0');
                                                 DWORD read = 0;
                                                 bool ok = bytes.empty() ||
                                                           ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr);
                                                 CloseHandle(file);
                                                 if (!ok || read != bytes.size()) return std::nullopt;
                                                 return bytes;
                                             });
            built.Message.ReplyTo = replyTo;
            auto recipients = Core::Mime::Recipients(built.Message);
            if (!built.Invalid.empty())
            {
                std::wstring list;
                for (auto const& a : built.Invalid) list += (list.empty() ? L"" : L", ") + a;
                refuse(draftId, Strings::Format(L"SendInvalidAddress", { list }));
                return outcome;
            }
            if (recipients.empty())
            {
                refuse(draftId, Strings::Get(L"SendNoRecipients"));
                return outcome;
            }
            if (!built.Missing.empty())
            {
                refuse(draftId, Strings::Format(L"SendMissingAttachment", { built.Missing.front() }));
                return outcome;
            }

            Core::Store::OutgoingRecord outgoing;
            outgoing.AccountId = account->Id;
            outgoing.DraftId = draftId;
            outgoing.SendAt = static_cast<long long>(time(nullptr)) + m_settings.UndoSendSeconds;
            outgoing.Raw = Core::Mime::Compose(built.Message);
            outgoing.SentCopy = Core::Mime::Compose(built.Message, true);
            outgoing.From = Core::Json::ToUtf8(from.Address);
            outgoing.IdentityId = relay ? identity->Id : 0;
            outgoing.Recipients = recipients;
            outgoing.Subject = draftContent.Subject;
            outgoing.Answers = draftContent.Answers;
            outgoing.SaveCopy = relay || !account->ServerSavesSent;
            auto outboxId = store.QueueOutgoing(outgoing);
            Trace::Log(L"outbox: queued " + std::to_wstring(outboxId) + L", " + std::to_wstring(recipients.size()) +
                       L" recipients, " + std::to_wstring(outgoing.Raw.size() / 1024) + L" KB");

            auto queued = Link::Make(Link::Type::OutgoingQueued);
            queued.Set(L"request", requestText);
            queued.Set(L"outbox", static_cast<double>(outboxId));
            queued.Set(L"draft", static_cast<double>(draftId));
            queued.Set(L"delay", m_settings.UndoSendSeconds);
            queued.Set(L"subject", draftContent.Subject);
            Send(queued);
            if (m_outbox) m_outbox->Wake();
            outcome.Ok = true;
            outcome.OutboxId = outboxId;
        }
        catch (Core::Store::StoreError const& e)
        {
            Trace::Log(L"draft: " + e.Message);
            refuse(draftId, e.Message);
        }
        return outcome;
    }

    void Host::OnOutgoingResult(Mail::OutboxService::News const& news)
    {
        if (news.Ok) OnStoreChanged();
        // Sent: Gmail and Outlook.com file it in Sent themselves - fetched
        // now, not with the next round of every folder minutes later.
        if (news.Ok && m_sync && news.AccountId) m_sync->SyncAccount(news.AccountId, true);
        auto m = Link::Make(Link::Type::OutgoingResult);
        m.Set(L"outbox", static_cast<double>(news.OutboxId));
        m.Set(L"draft", static_cast<double>(news.DraftId));
        m.Set(L"ok", news.Ok);
        m.Set(L"permanent", news.Permanent);
        m.Set(L"subject", news.Subject);
        m.Set(L"error", news.Error);
        Send(m);
    }

    // ------------------------------------------------------------ MCP

    void Host::AnswerMcp(HWND client, std::wstring const& request, Core::Json::Value const& answer)
    {
        auto m = Link::Make(Link::Type::McpResult);
        m.Set(L"request", request);
        m.Set(L"answer", answer);
        m_link->Send(client, m);
    }

    void Host::LogMcp(std::wstring const& tool, std::wstring const& summary)
    {
        // Settings > MCP > Activity reads this: one JSON object a line, the
        // newest last, the oldest let go past a few hundred.
        auto store = Core::Store::MailStore::DefaultPath();
        auto path = store.substr(0, store.find_last_of(L'\\')) + L"\\mcp-activity.jsonl";
        auto entry = Core::Json::Value::MakeObject();
        entry.Set(L"time", static_cast<double>(UnixNow()));
        entry.Set(L"tool", tool);
        entry.Set(L"summary", summary);
        auto line = Core::Json::ToUtf8(Core::Json::WriteCompact(entry)) + "\n";

        std::string existing;
        if (HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            file != INVALID_HANDLE_VALUE)
        {
            LARGE_INTEGER size{};
            GetFileSizeEx(file, &size);
            if (size.QuadPart < 4 * 1024 * 1024)
            {
                existing.resize(static_cast<size_t>(size.QuadPart));
                DWORD read = 0;
                ReadFile(file, existing.data(), static_cast<DWORD>(existing.size()), &read, nullptr);
                existing.resize(read);
            }
            CloseHandle(file);
        }
        existing += line;
        size_t lines = std::count(existing.begin(), existing.end(), '\n');
        while (lines-- > 500) existing.erase(0, existing.find('\n') + 1);
        if (HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, 0, nullptr);
            file != INVALID_HANDLE_VALUE)
        {
            DWORD written = 0;
            WriteFile(file, existing.data(), static_cast<DWORD>(existing.size()), &written, nullptr);
            CloseHandle(file);
        }
        Trace::Log(L"mcp: " + tool + L": " + summary);
    }

    void Host::OnMcpChange(Link::Message const& message)
    {
        auto text = [&](Core::Json::Value const& v, wchar_t const* name)
        {
            auto f = v.Find(name);
            return f ? f->AsString().value_or(L"") : L"";
        };
        auto hwnd = message.Find(L"hwnd");
        HWND client = reinterpret_cast<HWND>(static_cast<UINT_PTR>(hwnd ? hwnd->AsNumber().value_or(0) : 0));
        auto request = text(message, L"request");
        auto tool = text(message, L"tool");
        auto argsValue = message.Find(L"arguments");
        auto args = argsValue ? *argsValue : Core::Json::Value::MakeObject();
        auto number = [&](wchar_t const* name)
        {
            auto f = args.Find(name);
            return f ? static_cast<int64_t>(f->AsNumber().value_or(0)) : 0;
        };
        auto answer = Core::Json::Value::MakeObject();
        auto fail = [&](std::wstring const& error)
        {
            answer.Set(L"ok", false);
            answer.Set(L"error", error);
            AnswerMcp(client, request, answer);
        };

        // The settings decide here too: the client's process read them, but
        // only the host's word counts.
        auto const& s = m_settings;
        bool allowed = s.McpEnabled && s.McpRead &&
                       (tool == L"fetch_body" ? true
                        : tool == L"create_draft" || tool == L"update_draft" ? s.McpDrafts
                        : tool == L"mark_read" || tool == L"flag" || tool == L"move_message" || tool == L"archive" ? s.McpOrganise
                        : tool == L"send_draft" ? s.McpDrafts && s.McpSend
                        : tool == L"delete_message" ? s.McpDelete
                                                    : false);
        if (!allowed)
        {
            fail(L"The user has not allowed " + tool + L" in Kabelpost (Settings > MCP).");
            return;
        }

        if (tool == L"fetch_body")
        {
            auto id = number(L"id");
            if (!m_sync || !id)
            {
                fail(L"Kabelpost is not syncing.");
                return;
            }
            m_mcpFetches.emplace(id, McpWaiting{ client, request, id });
            m_sync->FetchBody(id);
            return;
        }

        if (tool == L"create_draft" || tool == L"update_draft")
        {
            auto save = Link::Make(Link::Type::SaveDraft);
            save.Set(L"request", request);
            save.Set(L"draft", static_cast<double>(number(L"draft")));
            save.Set(L"account", static_cast<double>(number(L"account")));
            if (auto content = args.Find(L"content")) save.Set(L"content", *content);
            auto outcome = OnDraft(save, false);
            if (!outcome.Ok)
            {
                fail(outcome.Error);
                return;
            }
            auto content = args.Find(L"content");
            auto draft = content ? Core::Drafts::Content::FromJson(*content) : Core::Drafts::Content{};
            LogMcp(tool, Strings::Format(L"McpLogDraft", { draft.To, draft.Subject }));
            answer.Set(L"ok", true);
            answer.Set(L"draftId", static_cast<double>(outcome.DraftId));
            AnswerMcp(client, request, answer);
            return;
        }

        if (tool == L"send_draft")
        {
            auto draftId = number(L"draft");
            if (!s.McpSendConfirm)
            {
                AnswerMcp(client, request, SendForMcp(draftId));
                return;
            }
            // The user says yes or no in Kabelpost.
            std::optional<Core::Store::DraftRecord> draft;
            std::optional<Core::Store::AccountRecord> account;
            try
            {
                Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), true);
                draft = store.Draft(draftId);
                if (draft) account = store.Account(draft->AccountId);
            }
            catch (Core::Store::StoreError const& e)
            {
                fail(e.Message);
                return;
            }
            if (!draft || !account)
            {
                fail(L"No draft with that id.");
                return;
            }
            auto content = Core::Drafts::Content::FromText(draft->Content);
            m_mcpConfirms[request] = McpWaiting{ client, request, draftId };
            auto ask = Link::Make(Link::Type::ConfirmSend);
            ask.Set(L"request", request);
            ask.Set(L"from", content.Identity.empty() ? account->Address : content.Identity);
            ask.Set(L"to", content.To + (content.Cc.empty() ? L"" : L", " + content.Cc) + (content.Bcc.empty() ? L"" : L", " + content.Bcc));
            ask.Set(L"subject", content.Subject);
            ask.Set(L"text", Core::Mime::HtmlToPlainText(content.Html));
            if (m_uiState == UiState::Connected)
            {
                AllowSetForegroundWindow(m_uiProcessId);
                Send(ask);
            }
            else
            {
                m_pendingConfirms.push_back(ask);
                Open(L"--main");
            }
            return;
        }

        // Changes to a message: as the window makes them.
        auto id = number(L"id");
        try
        {
            Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
            auto message = store.Message(id);
            if (!message)
            {
                fail(L"No message with that id.");
                return;
            }
            auto summary = (message->FromName.empty() ? message->FromAddress : message->FromName) + L", \u201C" + message->Subject + L"\u201D";
            auto value = args.Find(L"value");
            bool on = !value || value->AsBool().value_or(true);
            // On the History page too, as done by an assistant.
            if (tool == L"mark_read")
            {
                store.NoteHistory(on ? "seen" : "unseen", { id }, 0, L"", "mcp");
                store.SetFlag(id, "seen", on);
            }
            else if (tool == L"flag")
            {
                store.NoteHistory(on ? "flag" : "unflag", { id }, 0, L"", "mcp");
                store.SetFlag(id, "flagged", on);
            }
            else if (tool == L"move_message")
            {
                if (auto target = store.Folder(number(L"folder")); target && target->Id != message->FolderId)
                    store.NoteHistory("move", { id }, target->Id, L"", "mcp");
                store.MoveMessage(id, number(L"folder"));
                if (auto folder = store.Folder(number(L"folder"))) summary += L" \u2192 " + folder->Leaf();
            }
            else if (tool == L"archive")
            {
                auto folder = store.Folder(message->FolderId);
                auto archive = folder ? store.FolderWithRole(folder->AccountId, "archive") : std::nullopt;
                if (!archive)
                {
                    fail(L"The message's account has no Archive folder.");
                    return;
                }
                if (archive->Id != message->FolderId) store.NoteHistory("move", { id }, archive->Id, L"", "mcp");
                store.MoveMessage(id, archive->Id);
            }
            else if (tool == L"delete_message")
            {
                store.NoteHistory("delete", { id }, 0, L"", "mcp");
                store.DeleteMessage(id);
            }
            LogMcp(tool == L"mark_read" && !on ? L"mark_unread" : tool == L"flag" && !on ? L"unflag" : tool, summary);
        }
        catch (Core::Store::StoreError const& e)
        {
            fail(e.Message);
            return;
        }
        OnStoreChanged();
        if (m_sync) m_sync->SyncAccountOf(id);
        answer.Set(L"ok", true);
        AnswerMcp(client, request, answer);
    }

    Core::Json::Value Host::SendForMcp(int64_t draftId)
    {
        auto answer = Core::Json::Value::MakeObject();
        std::optional<Core::Store::DraftRecord> draft;
        try
        {
            Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), true);
            draft = store.Draft(draftId);
        }
        catch (Core::Store::StoreError const&)
        {
        }
        if (!draft || draft->Sending)
        {
            answer.Set(L"ok", false);
            answer.Set(L"error", L"No draft with that id.");
            return answer;
        }
        auto send = Link::Make(Link::Type::SendDraft);
        send.Set(L"request", L"mcp");
        send.Set(L"draft", static_cast<double>(draftId));
        send.Set(L"account", static_cast<double>(draft->AccountId));
        auto content = Core::Drafts::Content::FromText(draft->Content);
        send.Set(L"content", content.ToJson());
        auto outcome = OnDraft(send, true);
        if (!outcome.Ok)
        {
            answer.Set(L"ok", false);
            answer.Set(L"error", outcome.Error);
            return answer;
        }
        LogMcp(L"send_draft", Strings::Format(L"McpLogDraft", { content.To, content.Subject }));
        answer.Set(L"ok", true);
        answer.Set(L"text", m_settings.UndoSendSeconds > 0
                                ? Strings::Format(L"McpSentAfter", { std::to_wstring(m_settings.UndoSendSeconds) })
                                : Strings::Get(L"McpSent"));
        return answer;
    }

    void Host::OnConfirmResult(Link::Message const& message)
    {
        auto request = message.Find(L"request");
        auto found = m_mcpConfirms.find(request ? request->AsString().value_or(L"") : L"");
        if (found == m_mcpConfirms.end()) return;
        auto waiting = found->second;
        m_mcpConfirms.erase(found);

        auto ok = message.Find(L"ok");
        auto dontAsk = message.Find(L"dontAsk");
        if (dontAsk && dontAsk->AsBool().value_or(false))
        {
            m_settings.McpSendConfirm = false;
            m_settings.Save();
            auto m = Link::Make(Link::Type::Settings);
            m.Set(L"settings", m_settings.ToJson());
            Send(m);
        }
        if (ok && ok->AsBool().value_or(false))
        {
            AnswerMcp(waiting.Client, waiting.Request, SendForMcp(waiting.Id));
            return;
        }
        LogMcp(L"send_draft", Strings::Get(L"McpLogRefused"));
        auto answer = Core::Json::Value::MakeObject();
        answer.Set(L"ok", false);
        answer.Set(L"error", L"The user chose not to send it. The draft is still there.");
        AnswerMcp(waiting.Client, waiting.Request, answer);
    }

    void Host::Send(Link::Message const& message)
    {
        if (m_uiState != UiState::Connected) return;
        // Not waited for: a busy window must not hold up the tray.
        m_link->Post(m_uiHwnd, message);
    }

    Link::Message Host::MakeState() const
    {
        auto m = Link::Make(Link::Type::State);
        m.Set(L"settings", m_settings.ToJson());
        m.Set(L"mail", m_mail.ToJson());
        return m;
    }

    void Host::Quit()
    {
        Trace::Log(L"quit");

        // The UI is told, not waited for: it closes its windows and goes.
        Send(Link::Make(Link::Type::Quit));

        m_tray.reset();
        PostQuitMessage(0);
    }
}
