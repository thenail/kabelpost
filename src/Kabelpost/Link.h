#pragma once

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include "Json.h"

/// The line between the host and the UI process (DESIGN.md section 3).
///
/// The host - what sits in the tray all day and, from M1, syncs the mail - is
/// plain Win32. The main window is WinUI, and WinUI cannot be unloaded once
/// it is in a process, so it runs in a process of its own (Kabelpost.exe
/// --ui) that the host starts when asked and that exits once its windows are
/// closed. The taskbar panel is the host's own, drawn with Direct2D
/// (Panel/PanelWindow.h), so that it opens without starting anything.
///
/// Messages are JSON objects with a "type", passed as WM_COPYDATA between two
/// message-only windows. Receiving one only queues it and posts a reminder to
/// itself; it is handled once the message loop is back at the top. Nothing
/// runs inside the other side's SendMessage, so neither side can be re-entered
/// halfway through something.
///
/// The same JSON messages will travel over a named pipe for the MCP process
/// (M7), which is a console process and has no message loop to speak of.
namespace Kabelpost::Link
{
    /// The host's window class, for a UI started by hand to find it.
    inline constexpr wchar_t HostClass[] = L"Kabelpost.Host";
    inline constexpr wchar_t UiClass[] = L"Kabelpost.Ui";

    /// Message types.
    namespace Type
    {
        // UI -> host
        inline constexpr wchar_t Hello[] = L"hello";               // { hwnd }
        inline constexpr wchar_t SaveSettings[] = L"saveSettings"; // { settings }
        inline constexpr wchar_t Seen[] = L"seen";                 // the user has looked at their mail
        inline constexpr wchar_t FetchBody[] = L"fetchBody";       // { id } - a message to be read now
        inline constexpr wchar_t SetFlag[] = L"setFlag";           // { ids, kind: "seen"|"flagged", value, record }
        inline constexpr wchar_t MarkAllRead[] = L"markAllRead";   // { folder, address, tag } - as the address sees it;
                                                                    // { account, promotionsOf, tag } - an address's Promotions
        inline constexpr wchar_t KeepSender[] = L"keepSender";     // { id } - its sender's mail is no promotion
        inline constexpr wchar_t PromotionsBack[] = L"promotionsBack"; // { account } - the Promotions folder back into the Inbox
        inline constexpr wchar_t MoveMessage[] = L"moveMessage";   // { moves: [[id, folder], ...] }
        inline constexpr wchar_t DeleteMessage[] = L"deleteMessage"; // { ids }
        inline constexpr wchar_t UndoHistory[] = L"undoHistory";   // { id } - a History page entry taken back
        inline constexpr wchar_t DeleteFolder[] = L"deleteFolder"; // { id } - on the server too
        inline constexpr wchar_t EmptyFolder[] = L"emptyFolder";   // { id } - Spam, Trash: all in it deleted for good
        inline constexpr wchar_t CreateFolder[] = L"createFolder"; // { account, raw, name, delimiter }
        inline constexpr wchar_t DetectSettings[] = L"detectSettings"; // { address }
        inline constexpr wchar_t AddAccount[] = L"addAccount";     // { account, password }
        inline constexpr wchar_t ChangePassword[] = L"changePassword"; // { id, password }
        inline constexpr wchar_t RemoveAccount[] = L"removeAccount"; // { id }
        inline constexpr wchar_t RetryAccount[] = L"retryAccount"; // { id } - signed in again
        inline constexpr wchar_t SyncNow[] = L"syncNow";
        inline constexpr wchar_t CalendarSync[] = L"calendarSync"; // the calendar fetched now
        inline constexpr wchar_t CalendarShown[] = L"calendarShown"; // { id, shown }
        inline constexpr wchar_t AddFeed[] = L"addFeed";           // { url, name } - a calendar feed subscribed to
        inline constexpr wchar_t RemoveFeed[] = L"removeFeed";     // { id }
        inline constexpr wchar_t SaveEvent[] = L"saveEvent";       // { request, calendar, before, after, remove, decline } -
                                                                    // an event written; before's key empty: new;
                                                                    // decline: before, an invitation, turned down
        inline constexpr wchar_t SearchServer[] = L"searchServer"; // { query }
        inline constexpr wchar_t SaveDraft[] = L"saveDraft";       // { request, draft, account, content } - draft 0: new
        inline constexpr wchar_t SendDraft[] = L"sendDraft";       // { request, draft, account, content }
        inline constexpr wchar_t DiscardDraft[] = L"discardDraft"; // { draft }
        inline constexpr wchar_t CancelOutgoing[] = L"cancelOutgoing"; // { outbox } - undo send
        inline constexpr wchar_t SaveIdentity[] = L"saveIdentity";   // { identity, password } - a forwarded address
        inline constexpr wchar_t RemoveIdentity[] = L"removeIdentity"; // { id }
        inline constexpr wchar_t DismissIdentity[] = L"dismissIdentity"; // { account, address } - not to be suggested
        inline constexpr wchar_t UndismissIdentity[] = L"undismissIdentity"; // { account, address } - may be suggested again
        inline constexpr wchar_t ConfirmResult[] = L"confirmResult"; // { request, ok, dontAsk } - the user on an MCP send
        // MCP -> host (Mcp/McpProcess.cpp), and the answer
        inline constexpr wchar_t McpChange[] = L"mcpChange"; // { request, hwnd, tool, arguments }
        inline constexpr wchar_t McpResult[] = L"mcpResult"; // { request, answer }
        inline constexpr wchar_t Quit[] = L"quit";
        // and OpenMain, from a second launch of the app (Main.cpp), and
        // AccountsChanged, from --add-account (AddAccount.cpp)
        inline constexpr wchar_t AccountsChanged[] = L"accountsChanged";
        // and OpenMailto, from an email link clicked anywhere (Main.cpp)
        inline constexpr wchar_t OpenMailto[] = L"openMailto"; // { url }

        // host -> UI
        inline constexpr wchar_t State[] = L"state";       // { settings, mail }
        inline constexpr wchar_t Settings[] = L"settings"; // { settings }
        inline constexpr wchar_t Mail[] = L"mail";         // { mail } - Core::MailSummary
        inline constexpr wchar_t BodyReady[] = L"bodyReady"; // { id, ok }
        inline constexpr wchar_t ServerSearchDone[] = L"serverSearchDone"; // { found }
        inline constexpr wchar_t AccountProblem[] = L"accountProblem"; // { address, id, text, needsUser } - empty text: resolved
        inline constexpr wchar_t SettingsDetected[] = L"settingsDetected"; // { address, found, source, settings }
        inline constexpr wchar_t AccountResult[] = L"accountResult"; // { address, ok, error, authFailed }
        inline constexpr wchar_t DraftSaved[] = L"draftSaved"; // { request, draft }
        inline constexpr wchar_t OutgoingQueued[] = L"outgoingQueued"; // { request, outbox, draft, delay, subject }
        inline constexpr wchar_t OutgoingResult[] = L"outgoingResult"; // { request, outbox, draft, ok, permanent, subject, error }
        inline constexpr wchar_t OutgoingCancelled[] = L"outgoingCancelled"; // { outbox, draft }
        inline constexpr wchar_t IdentityResult[] = L"identityResult"; // { address, ok, error }
        inline constexpr wchar_t EventWritten[] = L"eventWritten"; // { request, problem } - empty problem: written
        inline constexpr wchar_t MarkAllReadDone[] = L"markAllReadDone"; // { tag } - stored, counts sent
        inline constexpr wchar_t ConfirmSend[] = L"confirmSend"; // { request, from, to, subject, text } - an MCP client would send
        inline constexpr wchar_t OpenMain[] = L"openMain";
        inline constexpr wchar_t OpenSettings[] = L"openSettings";
        inline constexpr wchar_t OpenMessage[] = L"openMessage"; // { id } - from a notification
        inline constexpr wchar_t ComposeMailto[] = L"composeMailto"; // { url } - a new message from an email link
        // and Quit, the other way
    }

    using Message = Core::Json::Value;

    /// A message of the given type, for the caller to add fields to.
    Message Make(wchar_t const* type);

    /// The message's type; empty when it has none.
    std::wstring TypeOf(Message const& message);

    /// One side's window: sends to the other side's, and hands what arrives
    /// to the callback on this thread, from the message loop.
    class Endpoint
    {
    public:
        Endpoint(wchar_t const* className, std::function<void(Message const&)> received);
        ~Endpoint();

        Endpoint(Endpoint const&) = delete;
        Endpoint& operator=(Endpoint const&) = delete;

        HWND Hwnd() const { return m_hwnd; }

        /// False when the other side is gone or did not take it within a
        /// second - a hung UI must not freeze the tray.
        bool Send(HWND to, Message const& message) const;

        /// The same, without waiting: handed to a thread of the endpoint's
        /// own that sends them one after another, in order. The caller's
        /// thread - the window's, the tray's - goes on at once, however busy
        /// the other side is.
        void Post(HWND to, Message const& message);

    private:
        void SendLoop();
        static LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
        void Drain();

        HWND m_hwnd{};
        std::function<void(Message const&)> m_received;
        std::deque<Message> m_inbox;
        bool m_drainPosted{ false };

        std::mutex m_outLock;
        std::condition_variable m_outWake;
        std::deque<std::pair<HWND, Message>> m_outbox;
        bool m_stopping{ false };
        std::thread m_sender;
    };
}
