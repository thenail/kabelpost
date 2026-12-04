#pragma once

#include <memory>
#include "Link.h"
#include "MailSummary.h"
#include "Mail/OutboxService.h"
#include "Mail/SyncService.h"
#include "Mail/CalendarService.h"
#include "Panel/PanelWindow.h"
#include "Settings.h"
#include "TrayIcon.h"

namespace Kabelpost
{
    /// The process that lives in the tray: the settings, the tray icon and its
    /// new-mail dot, and - from M1 - the sync engine and the only writer to
    /// the mail store. No WinUI; see Link.h.
    ///
    /// Owns the settings file: the UI sends its edits here rather than
    /// writing them itself, so there is one writer and nothing to race.
    class Host
    {
    public:
        explicit Host(winrt::Windows::System::DispatcherQueue const& dispatcher);
        ~Host();

        Host(Host const&) = delete;
        Host& operator=(Host const&) = delete;

    private:
        enum class UiState { None, Starting, Connected };

        void OnTrayClick();
        void OnTrayRightClick();

        /// Opens a window: --show the taskbar panel, which is the host's
        /// own; --main or --settings in the UI process, starting it if need
        /// be.
        void Open(wchar_t const* action);
        void LaunchUi(wchar_t const* action);
        void OnUiConnected(HWND hwnd);
        void OnUiGone();

        void OnMessage(Link::Message const& message);
        void Send(Link::Message const& message);
        Link::Message MakeState() const;

        /// The dot on the tray icon follows the mail and the settings.
        void UpdateBadge();
        /// The user has looked at their mail: the dot goes.
        void MarkSeen();
        /// The panel shows the mail and settings as they are now.
        void RefreshPanel();

        /// Rereads the summary from the store and tells the UI - on a thread
        /// of its own, as it can take a second, and this thread moves the
        /// panel and answers the tray. Changes meanwhile make one more read.
        void OnStoreChanged();
        /// The same, here and now: at startup, so the first windows have it.
        void SummarizeNow();
        void OnSummary(Core::MailSummary mail, double ms);

        void Quit();

        /// Windows notifications for new mail (DESIGN.md section 9): off
        /// unless asked for, for the addresses the panel shows, with Mark
        /// read and Archive.
        void SetupNotifications();
        void Notify();
        void OnNotification(std::wstring const& action, int64_t messageId);

        /// Opens the main window at a message, starting the UI if need be.
        void OpenMessage(int64_t messageId);
        /// A new message from an email link, likewise.
        void OpenMailto(std::wstring const& url);

        /// Compose (DESIGN.md section 10): saves a draft the compose window
        /// sent, and for Send, builds the message and queues it.
        struct DraftOutcome
        {
            bool Ok{ false };
            std::wstring Error;
            int64_t DraftId{ 0 };
            int64_t OutboxId{ 0 };
        };
        DraftOutcome OnDraft(Link::Message const& message, bool send);

        /// MCP (DESIGN.md section 12): a change a client asks for, checked
        /// against the settings again, carried out, logged, and answered.
        void OnMcpChange(Link::Message const& message);
        void AnswerMcp(HWND client, std::wstring const& request, Core::Json::Value const& answer);
        void LogMcp(std::wstring const& tool, std::wstring const& summary);
        /// An MCP send, once the user has said yes (or is not asked).
        Core::Json::Value SendForMcp(int64_t draftId);
        void OnConfirmResult(Link::Message const& message);
        void OnOutgoingResult(Mail::OutboxService::News const& news);

        winrt::Windows::System::DispatcherQueue m_dispatcher;

        Core::AppSettings m_settings;
        Core::MailSummary m_mail;
        std::thread m_summarizer;
        bool m_summarizing{ false };
        bool m_summaryAgain{ false };
        /// Cleared as the host goes: a read still running drops its result.
        std::shared_ptr<std::atomic<bool>> m_alive{ std::make_shared<std::atomic<bool>>(true) };
        std::unique_ptr<TrayIcon> m_tray;
        /// The taskbar panel (DESIGN.md section 9), drawn here rather than
        /// in the UI process, so a click on the tray opens it at once.
        std::unique_ptr<Panel::Window> m_panel;
        std::unique_ptr<Mail::SyncService> m_sync;
        std::unique_ptr<Mail::CalendarService> m_calendar;
        std::unique_ptr<Mail::OutboxService> m_outbox;
        winrt::event_token m_networkChanged{};
        bool m_simulated{ false };

        /// Accounts still searching their servers, and what they found.
        int m_serverSearches{ 0 };
        int m_serverFound{ 0 };
        std::unique_ptr<Link::Endpoint> m_link;

        UiState m_uiState{ UiState::None };
        HWND m_uiHwnd{};
        HANDLE m_uiProcess{};
        DWORD m_uiProcessId{};
        HANDLE m_uiWait{};

        /// What to open once a UI that is still starting has connected: a
        /// second request while it starts replaces the first.
        std::wstring m_pendingAction;
        int64_t m_pendingMessage{ 0 };
        std::wstring m_pendingMailto;

        /// MCP requests waiting: bodies being fetched, by message, and sends
        /// waiting for the user, by request - with whom to answer.
        struct McpWaiting
        {
            HWND Client{};
            std::wstring Request;
            int64_t Id{ 0 };
        };
        std::multimap<int64_t, McpWaiting> m_mcpFetches;
        std::map<std::wstring, McpWaiting> m_mcpConfirms;
        /// Confirmations to show once a starting UI has connected.
        std::vector<Link::Message> m_pendingConfirms;

        /// Mail up to this time (Unix seconds) has been notified of, or was
        /// there when Kabelpost started.
        long long m_notifiedUpTo{ 0 };
        bool m_notificationsReady{ false };
    };
}
