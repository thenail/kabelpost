#pragma once

#include <functional>
#include <map>
#include <memory>
#include "Event.h"
#include "MailSummary.h"
#include "Settings.h"
#include "Store/MailStore.h"

namespace Kabelpost
{
    /// What the windows share in the UI process: copies of the host's
    /// settings and mail summary, kept current over the link (see Link.h).
    /// Owned by the App, reached by the windows through Services::Get().
    struct Services
    {
        Core::AppSettings Settings;
        Core::MailSummary Mail;

        /// The settings changed - here or in the host.
        Event<> SettingsChanged;

        /// The identities, folders or latest mail changed.
        Event<> MailChanged;

        /// The mail store, read-only: message lists and bodies are read here
        /// rather than sent over the link. Null until the host has created
        /// it - there is none before the first account.
        Core::Store::MailStore* Store();

        /// Marks messages read or unread ("seen"), or flags them ("flagged").
        /// record: the user's doing, for the History page - not a message
        /// read by opening it.
        std::function<void(std::vector<int64_t> const& ids, std::string const& kind, bool value, bool record)> SetFlags;

        /// Each to another folder of its account; or to the trash. One
        /// History entry for each folder and account they go to.
        std::function<void(std::vector<std::pair<int64_t, int64_t>> const& moves)> MoveMessages;
        std::function<void(std::vector<int64_t> const& ids)> DeleteMessages;

        /// A History page entry taken back (MailStore::UndoHistory).
        std::function<void(int64_t historyId)> UndoHistory;

        /// Asks the host to fetch a message's body now; BodyReady follows.
        std::function<void(int64_t)> FetchBody;
        Event<int64_t, bool> BodyReady;

        /// Asks every account's server for mail older than what is kept here;
        /// ServerSearchDone follows, with how many were found.
        std::function<void(std::wstring const&)> SearchServer;
        Event<int> ServerSearchDone;

        /// Account setup (AddAccountPage, Settings): the host looks settings
        /// up, tries them, and answers with SettingsDetected and AccountResult.
        std::function<void(std::wstring const& address)> DetectSettings;
        Event<Core::Json::Value const&> SettingsDetected;
        std::function<void(Core::Json::Value const& account, std::wstring const& password)> AddAccount;
        std::function<void(int64_t id, std::wstring const& password)> ChangePassword;
        std::function<void(int64_t id)> RemoveAccount;
        /// Try an account again: its user signed in to Microsoft again.
        std::function<void(int64_t id)> RetryAccount;

        /// The calendar (DESIGN.md section 18), as the host keeps it: fetched
        /// now, a calendar shown or hidden, a feed subscribed to or dropped.
        std::function<void()> CalendarSync;
        std::function<void(int64_t id, bool shown)> SetCalendarShown;
        std::function<void(std::wstring const& url, std::wstring const& name)> AddFeed;
        std::function<void(int64_t id)> RemoveFeed;
        /// An event written to its calendar's service - { request, calendar,
        /// before, after, remove, decline }, as Link's saveEvent - answered with
        /// EventWritten under request: { request, problem }, problem empty
        /// when it was written.
        std::function<void(Core::Json::Value const& write)> SaveEvent;
        Event<Core::Json::Value const&> EventWritten;
        Event<Core::Json::Value const&> AccountResult;

        /// Why an account is not syncing, by address; absent when it is.
        struct Problem
        {
            int64_t AccountId{ 0 };
            std::wstring Text;
            /// It waits for the user: a new password, or signing in again.
            bool NeedsUser{ false };
        };
        std::map<std::wstring, Problem> Problems;
        Event<> ProblemsChanged;

        /// What a compose window starts from (DESIGN.md section 10).
        struct ComposeStart
        {
            enum class Kind { New, Reply, ReplyAll, Forward, Draft, ServerDraft };
            Kind What{ Kind::New };
            /// The stored message replied to, forwarded, or - in Drafts on
            /// the server - edited.
            int64_t MessageId{ 0 };
            /// A local draft, for Kind::Draft.
            int64_t DraftId{ 0 };
            /// Who a new message is from, by default: an account, and maybe
            /// one of its forwarded addresses.
            int64_t AccountId{ 0 };
            std::wstring IdentityAddress;
            /// Why the message came back, shown as it opens.
            std::wstring Error;
            /// Written for the user already - by the assistant, or a report
            /// to send: the text (HTML), and for a new message who to and what.
            std::wstring Prefill;
            std::wstring PrefillTo;
            std::wstring PrefillCc;
            std::wstring PrefillBcc;
            std::wstring PrefillSubject;
            /// The caret into it as it opens. Not for a draft chosen in the
            /// message list: the list keeps the keyboard (Delete, arrows).
            bool Focus{ true };
        };
        std::function<void(ComposeStart const&)> Compose;

        /// The host saves a draft (and with send, queues it) and answers with
        /// DraftSaved, then OutgoingQueued or OutgoingResult, under request.
        std::function<void(std::wstring const& request, int64_t draftId, int64_t accountId,
                           Core::Json::Value const& content, std::string const& messageId, bool send)> SaveDraft;
        std::function<void(int64_t draftId)> DiscardDraft;
        /// Undo send: OutgoingCancelled follows.
        std::function<void(int64_t outboxId)> CancelOutgoing;
        Event<Core::Json::Value const&> DraftSaved;
        Event<Core::Json::Value const&> OutgoingQueued;
        Event<Core::Json::Value const&> OutgoingResult;
        Event<Core::Json::Value const&> OutgoingCancelled;

        /// Forwarded addresses (DESIGN.md section 5): the host saves one -
        /// trying its relay first, if it has one - and answers with
        /// IdentityResult.
        std::function<void(Core::Json::Value const& identity, std::wstring const& password)> SaveIdentity;
        std::function<void(int64_t id)> RemoveIdentity;
        /// A folder deleted, here and on the server.
        std::function<void(int64_t folderId)> DeleteFolder;
        /// Spam or Trash emptied, for good, here and on the server.
        std::function<void(int64_t folderId)> EmptyFolder;
        /// Every unread message in a folder, as an address sees it, read.
        std::function<void(int64_t folderId, std::wstring const& address, std::wstring const& tag)> MarkAllRead;
        /// The same for an account's Promotions entry.
        /// address: whose Promotions - the account's own, or a forwarded one's.
        std::function<void(int64_t accountId, std::wstring const& address, std::wstring const& tag)> MarkPromotionsRead;
        /// All of an address's mail that its unread count counts.
        std::function<void(int64_t accountId, std::wstring const& address, std::wstring const& tag)> MarkAddressRead;
        /// A message's sender is no advertiser: kept in the Inbox from now on.
        std::function<void(int64_t messageId)> KeepSender;
        /// An account's Promotions folder moved back into its Inbox.
        std::function<void(int64_t accountId)> PromotionsBack;
        /// The host has it stored and the new counts sent: the folder's tag.
        Event<std::wstring const&> MarkAllReadDone;
        /// A folder made, here and on the server: its server name, what the
        /// user sees, and the server's separator.
        std::function<void(int64_t accountId, std::string const& rawName, std::wstring const& name, wchar_t delimiter)>
            CreateFolder;
        std::function<void(int64_t accountId, std::wstring const& address)> DismissIdentity;
        std::function<void(int64_t accountId, std::wstring const& address)> UndismissIdentity;

        /// The user's answer to an MCP client's send.
        std::function<void(std::wstring const& request, bool ok, bool dontAsk)> ConfirmResult;
        Event<Core::Json::Value const&> IdentityResult;

        /// "Report this answer" (DESIGN.md section 11; Store policy 11.16): a
        /// message to the developer with what was asked and answered, for the
        /// user to look over and send - or not.
        void ReportAi(std::wstring const& feature, std::wstring const& question, std::wstring const& answer);

        /// The App owns the windows; these open them from anywhere.
        std::function<void()> OpenMain;
        std::function<void()> OpenSettings;
        /// The main window, at a message: from the panel or a notification.
        std::function<void(int64_t messageId)> OpenMessage;

        /// The user has looked at their mail: clears the tray icon's dot.
        std::function<void()> MarkSeen;

        /// Quit, from Settings: the host and the UI both.
        std::function<void()> Quit;

        /// Hands the settings to the host, which owns the file.
        std::function<void()> SaveSettings;

        /// Persists the settings and tells everyone who cares.
        void SaveAndNotify()
        {
            if (SaveSettings) SaveSettings();
            SettingsChanged();
        }

        static Services& Get();
        static void Set(Services* services);

    private:
        std::unique_ptr<Core::Store::MailStore> m_store;
    };
}
