#include "pch.h"
#include "App.xaml.h"
#include "CommandLine.h"
#include "Strings.h"
#include "Trace.h"
#include "Native/Crash.h"
#include "Ai/Engine.h"
#include "Ai/Features.h"
#include "Mime/Compose.h"

using namespace winrt;
using namespace Microsoft::UI::Xaml;
namespace Link = ::Kabelpost::Link;

namespace winrt::Kabelpost::implementation
{
    App::App()
    {
        // --theme=light|dark: look at a theme without switching the desktop.
        // Must be set before any resources load.
        if (auto theme = ::Kabelpost::CommandLine::Value(L"--theme"))
        {
            if (_wcsicmp(theme->c_str(), L"dark") == 0) RequestedTheme(ApplicationTheme::Dark);
            if (_wcsicmp(theme->c_str(), L"light") == 0) RequestedTheme(ApplicationTheme::Light);
        }

        // What brought the window down goes in the log, debugger or not.
        UnhandledException([](IInspectable const&, UnhandledExceptionEventArgs const& e)
        {
            wchar_t code[16];
            swprintf_s(code, L"0x%08X", static_cast<unsigned>(e.Exception()));
            ::Kabelpost::Trace::Log(std::wstring(L"ui: unhandled ") + code + L" " + std::wstring(e.Message()));
#if defined _DEBUG
            if (IsDebuggerPresent()) __debugbreak();
#endif
        });
    }

    void App::OnLaunched([[maybe_unused]] LaunchActivatedEventArgs const& e)
    {
        using ::Kabelpost::CommandLine::Has;

        // The windows close and open over this process's short life; only
        // ExitIfIdle and Quit end it.
        DispatcherShutdownMode(DispatcherShutdownMode::OnExplicitShutdown);
        // Again, now the framework is up: in case it put its own in place.
        ::Kabelpost::Native::Crash::Install(L"ui");

        ::Kabelpost::Trace::Log(std::wstring(L"ui: startup: ") + GetCommandLineW());

        // Before any window is built: each resolves its strings as it loads.
        ::Kabelpost::Strings::UseDisplayLanguage();

        m_services = std::make_unique<::Kabelpost::Services>();
        auto& services = *m_services;
        ::Kabelpost::Services::Set(&services);

        services.OpenMain = [this] { OpenMain(false); };
        services.OpenSettings = [this] { OpenMain(true); };
        services.OpenMessage = [this](int64_t id) { OpenMessage(id); };
        services.Quit = [this] { Quit(); };
        services.MarkSeen = [this] { Send(Link::Make(Link::Type::Seen)); };
        services.FetchBody = [this](int64_t id)
        {
            auto m = Link::Make(Link::Type::FetchBody);
            m.Set(L"id", static_cast<double>(id));
            Send(m);
        };
        auto idList = [](std::vector<int64_t> const& ids)
        {
            auto list = ::Kabelpost::Core::Json::Value::MakeArray();
            for (auto id : ids) list.Append(static_cast<double>(id));
            return list;
        };
        services.SetFlags = [this, idList](std::vector<int64_t> const& ids, std::string const& kind, bool value, bool record)
        {
            if (ids.empty()) return;
            auto m = Link::Make(Link::Type::SetFlag);
            m.Set(L"ids", idList(ids));
            m.Set(L"kind", ::Kabelpost::Core::Json::FromUtf8(kind));
            m.Set(L"value", value);
            m.Set(L"record", record);
            Send(m);
        };
        services.MoveMessages = [this](std::vector<std::pair<int64_t, int64_t>> const& moves)
        {
            if (moves.empty()) return;
            auto m = Link::Make(Link::Type::MoveMessage);
            auto list = ::Kabelpost::Core::Json::Value::MakeArray();
            for (auto const& [id, folder] : moves)
            {
                auto pair = ::Kabelpost::Core::Json::Value::MakeArray();
                pair.Append(static_cast<double>(id));
                pair.Append(static_cast<double>(folder));
                list.Append(pair);
            }
            m.Set(L"moves", list);
            Send(m);
        };
        services.DeleteMessages = [this, idList](std::vector<int64_t> const& ids)
        {
            if (ids.empty()) return;
            auto m = Link::Make(Link::Type::DeleteMessage);
            m.Set(L"ids", idList(ids));
            Send(m);
        };
        services.UndoHistory = [this](int64_t id)
        {
            auto m = Link::Make(Link::Type::UndoHistory);
            m.Set(L"id", static_cast<double>(id));
            Send(m);
        };
        services.SearchServer = [this](std::wstring const& query)
        {
            auto m = Link::Make(Link::Type::SearchServer);
            m.Set(L"query", query);
            Send(m);
        };
        services.DetectSettings = [this](std::wstring const& address)
        {
            auto m = Link::Make(Link::Type::DetectSettings);
            m.Set(L"address", address);
            Send(m);
        };
        services.AddAccount = [this](::Kabelpost::Core::Json::Value const& account, std::wstring const& password)
        {
            auto m = Link::Make(Link::Type::AddAccount);
            m.Set(L"account", account);
            m.Set(L"password", password);
            Send(m);
        };
        services.ChangePassword = [this](int64_t id, std::wstring const& password)
        {
            auto m = Link::Make(Link::Type::ChangePassword);
            m.Set(L"id", static_cast<double>(id));
            m.Set(L"password", password);
            Send(m);
        };
        services.RemoveAccount = [this](int64_t id)
        {
            auto m = Link::Make(Link::Type::RemoveAccount);
            m.Set(L"id", static_cast<double>(id));
            Send(m);
        };
        services.Compose = [this](::Kabelpost::Services::ComposeStart const& start) { OpenCompose(start); };
        services.SaveDraft = [this](std::wstring const& request, int64_t draftId, int64_t accountId,
                                    ::Kabelpost::Core::Json::Value const& content, std::string const& messageId, bool send)
        {
            auto m = Link::Make(send ? Link::Type::SendDraft : Link::Type::SaveDraft);
            m.Set(L"request", request);
            m.Set(L"draft", static_cast<double>(draftId));
            m.Set(L"account", static_cast<double>(accountId));
            m.Set(L"content", content);
            if (!messageId.empty()) m.Set(L"messageId", ::Kabelpost::Core::Json::FromUtf8(messageId));
            Send(m);
        };
        services.DiscardDraft = [this](int64_t id)
        {
            auto m = Link::Make(Link::Type::DiscardDraft);
            m.Set(L"draft", static_cast<double>(id));
            Send(m);
        };
        services.CancelOutgoing = [this](int64_t id)
        {
            auto m = Link::Make(Link::Type::CancelOutgoing);
            m.Set(L"outbox", static_cast<double>(id));
            Send(m);
        };
        services.SaveIdentity = [this](::Kabelpost::Core::Json::Value const& identity, std::wstring const& password)
        {
            auto m = Link::Make(Link::Type::SaveIdentity);
            m.Set(L"identity", identity);
            m.Set(L"password", password);
            Send(m);
        };
        services.CreateFolder = [this](int64_t accountId, std::string const& rawName, std::wstring const& name, wchar_t delimiter)
        {
            auto m = Link::Make(Link::Type::CreateFolder);
            m.Set(L"account", static_cast<double>(accountId));
            m.Set(L"raw", ::Kabelpost::Core::Json::FromUtf8(rawName));
            m.Set(L"name", name);
            m.Set(L"delimiter", std::wstring(1, delimiter));
            Send(m);
        };
        services.MarkAllRead = [this](int64_t folderId, std::wstring const& address, std::wstring const& tag)
        {
            auto m = Link::Make(Link::Type::MarkAllRead);
            m.Set(L"folder", static_cast<double>(folderId));
            m.Set(L"address", address);
            m.Set(L"tag", tag);
            Send(m);
        };
        services.MarkPromotionsRead = [this](int64_t accountId, std::wstring const& address, std::wstring const& tag)
        {
            auto m = Link::Make(Link::Type::MarkAllRead);
            m.Set(L"account", static_cast<double>(accountId));
            m.Set(L"promotionsOf", address);
            m.Set(L"tag", tag);
            Send(m);
        };
        services.MarkAddressRead = [this](int64_t accountId, std::wstring const& address, std::wstring const& tag)
        {
            auto m = Link::Make(Link::Type::MarkAllRead);
            m.Set(L"account", static_cast<double>(accountId));
            m.Set(L"address", address);
            m.Set(L"whole", true);
            m.Set(L"tag", tag);
            Send(m);
        };
        services.KeepSender = [this](int64_t id)
        {
            auto m = Link::Make(Link::Type::KeepSender);
            m.Set(L"id", static_cast<double>(id));
            Send(m);
        };
        services.PromotionsBack = [this](int64_t accountId)
        {
            auto m = Link::Make(Link::Type::PromotionsBack);
            m.Set(L"account", static_cast<double>(accountId));
            Send(m);
        };
        services.EmptyFolder = [this](int64_t id)
        {
            auto m = Link::Make(Link::Type::EmptyFolder);
            m.Set(L"id", static_cast<double>(id));
            Send(m);
        };
        services.DeleteFolder = [this](int64_t id)
        {
            auto m = Link::Make(Link::Type::DeleteFolder);
            m.Set(L"id", static_cast<double>(id));
            Send(m);
        };
        services.RemoveIdentity = [this](int64_t id)
        {
            auto m = Link::Make(Link::Type::RemoveIdentity);
            m.Set(L"id", static_cast<double>(id));
            Send(m);
        };
        services.DismissIdentity = [this](int64_t accountId, std::wstring const& address)
        {
            auto m = Link::Make(Link::Type::DismissIdentity);
            m.Set(L"account", static_cast<double>(accountId));
            m.Set(L"address", address);
            Send(m);
        };
        services.UndismissIdentity = [this](int64_t accountId, std::wstring const& address)
        {
            auto m = Link::Make(Link::Type::UndismissIdentity);
            m.Set(L"account", static_cast<double>(accountId));
            m.Set(L"address", address);
            Send(m);
        };
        services.ConfirmResult = [this](std::wstring const& request, bool ok, bool dontAsk)
        {
            auto m = Link::Make(Link::Type::ConfirmResult);
            m.Set(L"request", request);
            m.Set(L"ok", ok);
            m.Set(L"dontAsk", dontAsk);
            Send(m);
        };
        services.RetryAccount = [this](int64_t id)
        {
            auto m = Link::Make(Link::Type::RetryAccount);
            m.Set(L"id", static_cast<double>(id));
            Send(m);
        };
        services.CalendarSync = [this] { Send(Link::Make(Link::Type::CalendarSync)); };
        services.SetCalendarShown = [this](int64_t id, bool shown)
        {
            auto m = Link::Make(Link::Type::CalendarShown);
            m.Set(L"id", static_cast<double>(id));
            m.Set(L"shown", shown);
            Send(m);
        };
        services.AddFeed = [this](std::wstring const& url, std::wstring const& name)
        {
            auto m = Link::Make(Link::Type::AddFeed);
            m.Set(L"url", url);
            m.Set(L"name", name);
            Send(m);
        };
        services.RemoveFeed = [this](int64_t id)
        {
            auto m = Link::Make(Link::Type::RemoveFeed);
            m.Set(L"id", static_cast<double>(id));
            Send(m);
        };
        services.SaveEvent = [this](::Kabelpost::Core::Json::Value const& write)
        {
            auto m = write;
            m.Set(L"type", Link::Type::SaveEvent);
            Send(m);
        };

        // WebView2 keeps its profile beside the mail store, not beside the
        // exe, which an installed copy may not be able to write to.
        {
            auto folder = ::Kabelpost::Core::Store::MailStore::DefaultPath();
            folder = folder.substr(0, folder.find_last_of(L'\\')) + L"\\WebView2";
            SetEnvironmentVariableW(L"WEBVIEW2_USER_DATA_FOLDER", folder.c_str());
        }
        services.SaveSettings = [this]
        {
            auto m = Link::Make(Link::Type::SaveSettings);
            m.Set(L"settings", m_services->Settings.ToJson());
            Send(m);
        };

        m_action = Has(L"--settings") ? Action::Settings : Action::Main;

        m_link = std::make_unique<Link::Endpoint>(Link::UiClass, [this](Link::Message const& m) { OnMessage(m); });

        // The host passes its window; one started by hand looks for it.
        if (auto host = ::Kabelpost::CommandLine::Value(L"--host"))
            m_host = reinterpret_cast<HWND>(static_cast<UINT_PTR>(_wcstoui64(host->c_str(), nullptr, 10)));
        if (!m_host)
            m_host = FindWindowExW(HWND_MESSAGE, nullptr, Link::HostClass, nullptr);

        auto hello = Link::Make(Link::Type::Hello);
        hello.Set(L"hwnd", static_cast<double>(reinterpret_cast<UINT_PTR>(m_link->Hwnd())));
        if (!m_link->Send(m_host, hello))
        {
            ::Kabelpost::Trace::Log(L"ui: no host to talk to - exiting");
            Exit();
            return;
        }

        m_helloTimeout = Microsoft::UI::Dispatching::DispatcherQueue::GetForCurrentThread().CreateTimer();
        m_helloTimeout.Interval(std::chrono::seconds(5));
        m_helloTimeout.IsRepeating(false);
        m_helloTimeout.Tick([this](auto&&, auto&&)
        {
            if (m_ready) return;
            ::Kabelpost::Trace::Log(L"ui: the host never answered - exiting");
            Exit();
        });
        m_helloTimeout.Start();
    }

    void App::Send(Link::Message const& message)
    {
        // Not waited for: the host may be busy a moment, the window not.
        m_link->Post(m_host, message);
    }

    void App::OnMessage(Link::Message const& message)
    {
        auto type = Link::TypeOf(message);
        auto& services = *m_services;

        if (type == Link::Type::State)
        {
            OnState(message);
            return;
        }

        // Nothing is shown before the state arrives, so nothing needs to
        // follow a change before then.
        if (!m_ready || m_exiting) return;

        if (type == Link::Type::Settings)
        {
            if (auto settings = message.Find(L"settings"))
                services.Settings = ::Kabelpost::Core::AppSettings::FromJson(*settings);
            services.SettingsChanged();
        }
        else if (type == Link::Type::Mail)
        {
            if (auto mail = message.Find(L"mail"))
                services.Mail = ::Kabelpost::Core::MailSummary::FromJson(*mail);
            services.MailChanged();
        }
        else if (type == Link::Type::BodyReady)
        {
            auto id = message.Find(L"id");
            auto ok = message.Find(L"ok");
            if (auto number = id ? id->AsNumber() : std::nullopt)
                services.BodyReady(static_cast<int64_t>(*number), ok && ok->AsBool().value_or(false));
        }
        else if (type == Link::Type::ServerSearchDone)
        {
            auto found = message.Find(L"found");
            services.ServerSearchDone(found ? found->AsInt().value_or(0) : 0);
        }
        else if (type == Link::Type::AccountProblem)
        {
            auto address = message.Find(L"address");
            auto text = message.Find(L"text");
            auto id = message.Find(L"id");
            auto needsUser = message.Find(L"needsUser");
            auto a = address ? address->AsString().value_or(L"") : L"";
            auto t = text ? text->AsString().value_or(L"") : L"";
            if (t.empty()) services.Problems.erase(a);
            else services.Problems[a] = { id ? static_cast<int64_t>(id->AsNumber().value_or(0)) : 0, t,
                                          needsUser && needsUser->AsBool().value_or(false) };
            services.ProblemsChanged();
        }
        else if (type == Link::Type::SettingsDetected)
        {
            services.SettingsDetected(message);
        }
        else if (type == Link::Type::AccountResult)
        {
            services.AccountResult(message);
        }
        else if (type == Link::Type::IdentityResult)
        {
            services.IdentityResult(message);
        }
        else if (type == Link::Type::EventWritten)
        {
            services.EventWritten(message);
        }
        else if (type == Link::Type::MarkAllReadDone)
        {
            auto tag = message.Find(L"tag");
            services.MarkAllReadDone(tag ? tag->AsString().value_or(L"") : L"");
        }
        else if (type == Link::Type::DraftSaved)
        {
            services.DraftSaved(message);
        }
        else if (type == Link::Type::OutgoingQueued)
        {
            services.OutgoingQueued(message);
        }
        else if (type == Link::Type::OutgoingResult)
        {
            services.OutgoingResult(message);
        }
        else if (type == Link::Type::OutgoingCancelled)
        {
            services.OutgoingCancelled(message);
            // Taken back: the message opens again, as it was.
            auto draft = message.Find(L"draft");
            if (auto id = draft ? static_cast<int64_t>(draft->AsNumber().value_or(0)) : 0)
            {
                ::Kabelpost::Services::ComposeStart start;
                start.What = ::Kabelpost::Services::ComposeStart::Kind::Draft;
                start.DraftId = id;
                OpenCompose(start);
            }
        }
        else if (type == Link::Type::OpenMain)
        {
            OpenMain(false);
        }
        else if (type == Link::Type::OpenSettings)
        {
            OpenMain(true);
        }
        else if (type == Link::Type::ComposeMailto)
        {
            auto url = message.Find(L"url");
            if (auto link = ::Kabelpost::Core::Mime::ParseMailto(url ? url->AsString().value_or(L"") : L""))
            {
                ::Kabelpost::Services::ComposeStart start;
                start.PrefillTo = link->To;
                start.PrefillCc = link->Cc;
                start.PrefillBcc = link->Bcc;
                start.PrefillSubject = link->Subject;
                if (!link->Body.empty()) start.Prefill = ::Kabelpost::Ai::Features::ToHtml(link->Body);
                OpenCompose(start);
            }
        }
        else if (type == Link::Type::ConfirmSend)
        {
            OpenMain(false);
            m_main->ConfirmSend(message);
        }
        else if (type == Link::Type::OpenMessage)
        {
            auto id = message.Find(L"id");
            OpenMessage(id ? static_cast<int64_t>(id->AsNumber().value_or(0)) : 0);
        }
        else if (type == Link::Type::Quit)
        {
            ::Kabelpost::Trace::Log(L"ui: the host is quitting");
            Close();
        }
    }

    void App::OnState(Link::Message const& message)
    {
        if (m_ready) return;
        m_ready = true;
        m_helloTimeout.Stop();

        auto& services = *m_services;
        if (auto settings = message.Find(L"settings"))
            services.Settings = ::Kabelpost::Core::AppSettings::FromJson(*settings);
        if (auto mail = message.Find(L"mail"))
            services.Mail = ::Kabelpost::Core::MailSummary::FromJson(*mail);

        switch (m_action)
        {
        case Action::Main: OpenMain(false); break;
        case Action::Settings: OpenMain(true); break;
        }
    }

    void App::OpenMain(bool settings)
    {
        // Reuse the open window rather than stacking copies.
        if (!m_main)
        {
            m_main = make_self<MainWindow>();
            m_main->Closed([this](auto&&, auto&&)
            {
                m_main = nullptr;
                // Closing the window ends the assistant at once (DESIGN.md
                // section 11).
                ::Kabelpost::Ai::Engine::Get().Release();
                ExitIfIdle();
            });
        }

        if (settings)
            m_main->ShowSettings();
        m_main->RestoreAndActivate();
    }

    void App::OpenCompose(::Kabelpost::Services::ComposeStart const& start)
    {
        // Written in the main window, where a message is read.
        OpenMain(false);
        m_main->Compose(start);
    }

    void App::OpenMessage(int64_t messageId)
    {
        OpenMain(false);
        if (messageId) m_main->OpenMessage(messageId);
    }

    void App::ExitIfIdle()
    {
        if (m_exiting || m_main) return;

        // Nothing left to show: the process goes, and WinUI with it. The
        // next click on the tray starts a fresh one.
        ::Kabelpost::Trace::Log(L"ui: nothing open - exiting");
        m_exiting = true;

        // Not from inside the window's own event.
        Microsoft::UI::Dispatching::DispatcherQueue::GetForCurrentThread().TryEnqueue([this] { Exit(); });
    }

    void App::Quit()
    {
        // A removal waiting out its Undo reaches the host first; then the
        // host goes too - it is the one in the tray.
        if (auto main = m_main) main->FlushPending();
        Send(Link::Make(Link::Type::Quit));
        Close();
    }

    void App::Close()
    {
        if (m_exiting) return;

        m_exiting = true;
        if (auto main = m_main) main->Close();
        Exit();
    }
}
