#include "pch.h"
#include "Mcp/McpProcess.h"
#include "Json.h"
#include "Link.h"
#include "Mcp/McpServer.h"
#include "Native/Shell.h"
#include "Settings.h"
#include "Store/MailStore.h"
#include "Trace.h"

#include <deque>
#include <map>
#include <mutex>

namespace Kabelpost::McpProcess
{
    namespace
    {
        constexpr UINT LineArrived = WM_APP + 20;

        /// What stdin's reader hands the main thread.
        struct Inbox
        {
            std::mutex Lock;
            std::deque<std::string> Lines;
        };

        void WriteLine(std::string const& line)
        {
            static std::mutex lock;
            std::lock_guard guard(lock);
            HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
            std::string text = line + "\n";
            DWORD written = 0;
            WriteFile(out, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
            FlushFileBuffers(out);
        }

        /// The host, for changes: found by its window, started if need be.
        class HostBridge : public Core::Mcp::Host
        {
        public:
            HostBridge()
                : m_link(L"Kabelpost.Mcp", [this](Link::Message const& m) { OnMessage(m); })
            {
            }

            Core::Json::Value Change(std::wstring const& tool, Core::Json::Value const& arguments) override
            {
                auto failed = [](std::wstring const& error)
                {
                    auto answer = Core::Json::Value::MakeObject();
                    answer.Set(L"ok", false);
                    answer.Set(L"error", error);
                    return answer;
                };

                HWND host = FindHost();
                if (!host) return failed(L"Kabelpost could not be started.");

                auto request = L"mcp-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(++m_requests);
                auto message = Link::Make(Link::Type::McpChange);
                message.Set(L"request", request);
                message.Set(L"hwnd", static_cast<double>(reinterpret_cast<UINT_PTR>(m_link.Hwnd())));
                message.Set(L"tool", tool);
                message.Set(L"arguments", arguments);
                if (!m_link.Send(host, message)) return failed(L"Kabelpost did not answer.");

                // Sending waits for the user's yes; fetching for the server.
                DWORD wait = tool == L"send_draft" ? 5 * 60 * 1000 : tool == L"fetch_body" ? 60 * 1000 : 30 * 1000;
                auto deadline = GetTickCount64() + wait;
                while (!m_answers.contains(request))
                {
                    if (GetTickCount64() >= deadline) return failed(L"Kabelpost did not answer in time.");
                    MsgWaitForMultipleObjects(0, nullptr, FALSE, 200, QS_ALLINPUT);
                    // Only the link's own messages: a new request from stdin
                    // waits its turn in the outer loop.
                    MSG msg;
                    while (PeekMessageW(&msg, m_link.Hwnd(), 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
                }
                auto answer = m_answers[request];
                m_answers.erase(request);
                return answer;
            }

        private:
            HWND FindHost()
            {
                if (HWND host = FindWindowExW(HWND_MESSAGE, nullptr, Link::HostClass, nullptr)) return host;

                // Not running: started in the tray, as at sign-in.
                auto exe = Native::Shell::ExecutablePath();
                std::wstring command = L"\"" + exe + L"\" --background";
                STARTUPINFOW startup{ sizeof(startup) };
                PROCESS_INFORMATION process{};
                if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr, nullptr,
                                    &startup, &process))
                    return nullptr;
                CloseHandle(process.hThread);
                CloseHandle(process.hProcess);
                Trace::Log(L"mcp: started the host");
                for (int i = 0; i < 100; ++i)
                {
                    Sleep(150);
                    if (HWND host = FindWindowExW(HWND_MESSAGE, nullptr, Link::HostClass, nullptr)) return host;
                }
                return nullptr;
            }

            void OnMessage(Link::Message const& message)
            {
                if (Link::TypeOf(message) != Link::Type::McpResult) return;
                auto request = message.Find(L"request");
                auto answer = message.Find(L"answer");
                if (request && answer) m_answers[request->AsString().value_or(L"")] = *answer;
            }

            Link::Endpoint m_link;
            std::map<std::wstring, Core::Json::Value> m_answers;
            int m_requests{ 0 };
        };
    }

    int Run()
    {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        Trace::Log(L"mcp: started by a client");

        // The store is opened when there is one, read-only; a later request
        // tries again if it is not there yet.
        std::unique_ptr<Core::Store::MailStore> store;
        auto openStore = [&]() -> Core::Store::MailStore*
        {
            if (!store)
            {
                try
                {
                    store = std::make_unique<Core::Store::MailStore>(Core::Store::MailStore::DefaultPath(), true);
                }
                catch (Core::Store::StoreError const&)
                {
                    return nullptr;
                }
            }
            return store.get();
        };

        HostBridge host;
        Core::Mcp::Server server(openStore, host,
                                 [] { return Core::Mcp::Permissions::From(Core::AppSettings::LoadDefault()); },
                                 Native::Shell::Version());

        // stdin on a thread of its own, a line at a time; this thread keeps
        // the message loop, which the link needs.
        Inbox inbox;
        DWORD mainThread = GetCurrentThreadId();
        std::thread reader([&inbox, mainThread]
        {
            HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
            std::string pending;
            char buffer[65536];
            DWORD read = 0;
            while (ReadFile(in, buffer, sizeof(buffer), &read, nullptr) && read > 0)
            {
                pending.append(buffer, read);
                size_t end;
                while ((end = pending.find('\n')) != std::string::npos)
                {
                    auto line = pending.substr(0, end);
                    pending.erase(0, end + 1);
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    if (line.empty()) continue;
                    {
                        std::lock_guard guard(inbox.Lock);
                        inbox.Lines.push_back(std::move(line));
                    }
                    PostThreadMessageW(mainThread, LineArrived, 0, 0);
                }
            }
            // The client has gone.
            PostThreadMessageW(mainThread, WM_QUIT, 0, 0);
        });
        reader.detach();

        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0))
        {
            if (msg.message == LineArrived)
            {
                for (;;)
                {
                    std::string line;
                    {
                        std::lock_guard guard(inbox.Lock);
                        if (inbox.Lines.empty()) break;
                        line = std::move(inbox.Lines.front());
                        inbox.Lines.pop_front();
                    }
                    if (auto answer = server.Handle(line)) WriteLine(*answer);
                }
                continue;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Trace::Log(L"mcp: the client went away");
        return 0;
    }
}
