#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>
#include "Calendar/Event.h"
#include "MailSummary.h"
#include "Search/Query.h"

struct sqlite3;

/// The local copy of the mail (DESIGN.md section 7): one SQLite database in
/// WAL mode. The host is the only writer; the UI and the MCP server open it
/// read-only and see each committed change whole.
///
/// One MailStore per thread: SQLite connections are not shared.
namespace Kabelpost::Core::Store
{
    struct AccountRecord
    {
        int64_t Id{ 0 };
        std::wstring Address;
        std::wstring DisplayName;
        std::string ImapHost;
        int ImapPort{ 993 };
        /// "tls" (implicit, 993) or "starttls" (143).
        std::string ImapSecurity{ "tls" };
        std::string UserName;
        /// "password" or "microsoft" (XOAUTH2 via Windows).
        std::string Auth{ "password" };

        /// Where mail is sent; empty until known (accounts from before M4
        /// are given their provider's on the host's start).
        std::string SmtpHost;
        int SmtpPort{ 465 };
        /// "tls" (implicit, 465) or "starttls" (587).
        std::string SmtpSecurity{ "tls" };
        /// The server keeps a copy of what is sent in Sent by itself (Gmail,
        /// Outlook.com); otherwise Kabelpost puts it there.
        bool ServerSavesSent{ false };
    };

    struct FolderRecord
    {
        int64_t Id{ 0 };
        int64_t AccountId{ 0 };
        std::string RawName;
        std::wstring Name;
        std::string Role;
        wchar_t Delimiter{ L'/' };
        bool Selectable{ true };
        uint32_t UidValidity{ 0 };
        uint32_t UidNext{ 0 };
        int Total{ 0 };
        int Unread{ 0 };

        /// The key the UI uses: the role for special folders, else the raw name.
        std::string Key() const { return Role.empty() ? RawName : Role; }
        /// The last element of the path, for display.
        std::wstring Leaf() const;
    };

    /// An address that may be one of the user's, to be looked at on the
    /// server: does its mail show it came in through it?
    struct SuggestionToCheck
    {
        std::wstring Address;
        /// How many messages count for it now.
        int Count{ 0 };
        struct Sample
        {
            int64_t Id{ 0 };
            int64_t FolderId{ 0 };
            uint32_t Uid{ 0 };
        };
        /// The newest of them.
        std::vector<Sample> Messages;
    };

    /// An address in a message's headers that ties it to one of the user's
    /// addresses (Identities.h).
    struct MessageAddress
    {
        std::wstring Address;
        /// 'd' delivered to, 't' written to (To, Cc), 'f' from (From, Reply-To).
        char Kind{ 't' };
    };

    /// An address the user gets mail at that is not an account's own: one
    /// forwarded into an account (DESIGN.md section 5).
    struct IdentityRecord
    {
        int64_t Id{ 0 };
        /// The account its mail arrives in.
        int64_t AccountId{ 0 };
        std::wstring Address;
        std::wstring DisplayName;
        /// Its mail is left out of the account's own folders.
        bool HideInPrimary{ true };
        /// "host": sent through the account, the alias as Reply-To; "relay":
        /// through its own SMTP server, really from the alias.
        std::string SendRoute{ "host" };
        std::string RelayHost;
        int RelayPort{ 587 };
        std::string RelaySecurity{ "starttls" };
        std::string RelayUser;
    };

    /// Which of a folder's messages a view of it shows.
    struct IdentityFilter
    {
        /// Only mail for this address - to it, or in Sent, from it.
        std::wstring Only;
        /// No mail for these addresses, unless it was also written to Own.
        std::vector<std::wstring> Hide;
        std::wstring Own;
        /// The folder is Sent or Drafts: mail is matched by who it is from.
        bool Sent{ false };

        bool Empty() const { return Only.empty() && Hide.empty(); }
    };

    struct MessageRecord
    {
        int64_t Id{ 0 };
        int64_t FolderId{ 0 };
        uint32_t Uid{ 0 };
        bool Seen{ false };
        bool Flagged{ false };
        bool Answered{ false };
        /// When the server received it, Unix seconds - the list's order.
        long long Received{ 0 };
        /// The Date header, Unix seconds; 0 when missing.
        long long Date{ 0 };
        std::wstring FromName;
        std::wstring FromAddress;
        std::wstring To;
        std::wstring Subject;
        std::string MessageId;
        /// The message it answers (In-Reply-To), without the brackets, as
        /// MessageId; empty for none.
        std::string InReplyTo;
        uint64_t Size{ 0 };
        std::wstring Preview;
        bool HasAttachments{ false };
        bool HasBody{ false };
        /// Older than the mail kept on this PC, here because a search on the
        /// server found it: kept until then (Unix seconds), then pruned.
        long long KeepUntil{ 0 };

        /// From its headers, for forwarded addresses; stored when Addressed.
        std::vector<MessageAddress> Addresses;
        bool List{ false };
        bool Addressed{ false };

        /// The sender's domain when the receiving server says the mail passed
        /// DMARC as it (Render::Bimi::VerifiedDomain) - the domain whose logo
        /// the message may wear; "" for none; nothing until looked at.
        std::optional<std::string> Brand;
    };

    /// A change made here that the server has yet to hear of - kept in the
    /// store, so it survives a restart or a spell offline (DESIGN.md
    /// section 6, outbox_ops).
    struct Operation
    {
        int64_t Id{ 0 };
        int64_t FolderId{ 0 };
        uint32_t Uid{ 0 };
        /// "seen", "flagged", "move", "expunge", "deleteFolder",
        /// "createFolder" or "moveBack" (Undo: a message moved, found in
        /// FolderId by its Message-ID - Header - and moved back).
        std::string Kind;
        bool Value{ false };
        int64_t MessageId{ 0 };
        /// For "move" and "moveBack": where to.
        int64_t TargetFolderId{ 0 };
        std::string Header;
    };

    /// Something done to mail, kept for the History page: what, to which
    /// messages, and whether Undo can still take it back.
    struct HistoryRecord
    {
        int64_t Id{ 0 };
        long long At{ 0 };
        int64_t AccountId{ 0 };
        /// "move", "delete" (to the trash), "expunge" (for good), "seen",
        /// "unseen", "flag", "unflag", "markAllRead", "send", "empty",
        /// "deleteFolder", "createFolder" or "keepSender".
        std::string Kind;
        /// Where the messages went ("move", "delete"), and its role.
        int64_t Target{ 0 };
        std::string TargetRole;
        /// The role of the folder they were in (the first one's): out of
        /// Spam is "not spam".
        std::string FromRole;
        /// A folder's name as it was - moved to, emptied, made, deleted - or
        /// the address or folder marked read.
        std::wstring Place;
        /// The first message's subject and sender; sent, its recipients.
        std::wstring Subject;
        std::wstring Who;
        int Count{ 0 };
        /// Empty: the user; "mcp": an AI assistant connected over MCP.
        std::string By;
        bool Undone{ false };
        /// Not undone yet, and something Undo can still take back.
        bool CanUndo{ false };
    };

    /// A message's flags as the server has them.
    struct FlagState
    {
        uint32_t Uid{ 0 };
        bool Seen{ false };
        bool Flagged{ false };
        bool Answered{ false };
    };

    /// A message found by a search, with where it is.
    struct SearchHit
    {
        MessageRecord Message;
        std::wstring Address;
        std::string FolderRole;
        std::wstring FolderName;
    };

    /// Someone mail has gone to or come from, for completing addresses.
    struct Contact
    {
        std::wstring Name;
        std::wstring Address;
    };

    /// A message being written (DESIGN.md section 10), saved as the user
    /// types; a copy goes to the server's Drafts when the typing pauses.
    struct DraftRecord
    {
        int64_t Id{ 0 };
        int64_t AccountId{ 0 };
        /// Unix seconds of the last change.
        long long Updated{ 0 };
        /// What the compose window holds, as JSON.
        std::string Content;
        /// The same for every version, so older copies on the server can be
        /// found and replaced: "<...@domain>".
        std::string MessageId;
        /// The version on the server, by its Updated; 0 for none.
        long long UploadedVersion{ 0 };
        /// In the outbox, and not to be edited.
        bool Sending{ false };
    };

    /// A message on its way: composed, waiting out the undo delay, then
    /// handed to the server. Kept until it is sent, through a restart or a
    /// spell offline.
    struct OutgoingRecord
    {
        int64_t Id{ 0 };
        int64_t AccountId{ 0 };
        int64_t DraftId{ 0 };
        /// Not before this (Unix seconds): the undo delay, or after a
        /// failure, the next try.
        long long SendAt{ 0 };
        /// As it goes out, and as Sent keeps it (with Bcc).
        std::string Raw;
        std::string SentCopy;
        std::string From;
        std::vector<std::string> Recipients;
        std::wstring Subject;
        int Attempts{ 0 };
        std::wstring Error;
        /// Refused for good: waits for the user, who finds it back as a draft.
        bool Failed{ false };
        /// Sent as a forwarded address through its own server; 0 otherwise.
        int64_t IdentityId{ 0 };
        /// A copy goes in the account's Sent: its server does not keep one
        /// itself, or the message went through another server.
        bool SaveCopy{ true };
        /// The message this answers, flagged \Answered once sent; 0 for none.
        int64_t Answers{ 0 };
    };

    /// Something to put on the server or take off it that is not a change
    /// to a message already there: a sent message for Sent, a draft for
    /// Drafts, or a draft's older copies to remove.
    struct UploadRecord
    {
        int64_t Id{ 0 };
        int64_t AccountId{ 0 };
        /// "sent", "draft" or "remove-draft".
        std::string Kind;
        std::string Raw;
        /// For drafts: the draft's Message-ID, to find its older copies.
        std::string MessageId;
    };

    /// A stored message whose text is not in the search index yet.
    struct Unindexed
    {
        int64_t MessageId{ 0 };
        std::string Raw;
    };

    struct StoreError
    {
        std::wstring Message;
    };

    /// A calendar on show in the calendar (DESIGN.md section 18): one of an
    /// account's, or a feed subscribed to by its address.
    struct CalendarRecord
    {
        int64_t Id{ 0 };
        /// 0 for a feed.
        int64_t AccountId{ 0 };
        /// The service's id for it; a feed's address.
        std::string RemoteId;
        std::wstring Name;
        /// "#rrggbb"; empty for the one Kabelpost gives it.
        std::wstring Colour;
        bool Shown{ true };
        /// Events may be added to it and changed (an account's, as its
        /// service says; never a feed).
        bool Writable{ false };
        /// When it was last fetched (Unix seconds), and what went wrong
        /// then - empty when nothing did.
        int64_t Synced{ 0 };
        std::wstring Problem;
    };

    struct EventRecord : Calendar::Event
    {
        int64_t Id{ 0 };
        int64_t CalendarId{ 0 };
    };

    class MailStore
    {
    public:
        /// %LOCALAPPDATA%\Kabelpost\mail.db (a package's LocalState when packaged).
        static std::wstring DefaultPath();

        /// Opens or creates the database; ":memory:" for tests. Read-only
        /// opens fail if the file does not exist yet.
        MailStore(std::wstring const& path, bool readOnly);
        ~MailStore();

        MailStore(MailStore const&) = delete;
        MailStore& operator=(MailStore const&) = delete;

        // -- accounts
        int64_t SaveAccount(AccountRecord const& account);
        std::vector<AccountRecord> Accounts();
        std::optional<AccountRecord> Account(int64_t id);
        /// The account and everything stored for it: folders, messages,
        /// bodies, queued changes, its part of the search index.
        void RemoveAccount(int64_t id);

        // -- folders
        /// Makes the account's folders match the server's list: adds new
        /// ones, updates names and roles, removes those that are gone. True
        /// if anything the left side shows changed.
        bool ReplaceFolders(int64_t accountId, std::vector<FolderRecord> const& folders);
        /// counted: with each folder's Total and Unread - which on a large
        /// mailbox takes a while (a quarter second for a 100,000-message
        /// Inbox); most callers need only names and roles, so it is asked for.
        std::vector<FolderRecord> Folders(int64_t accountId, bool counted = false);
        /// counted: as Folders.
        std::optional<FolderRecord> Folder(int64_t id, bool counted = false);
        /// By account address and key, as the UI names folders.
        std::optional<FolderRecord> FindFolder(std::wstring const& address, std::string const& key);
        void SetFolderState(int64_t folderId, uint32_t uidValidity, uint32_t uidNext);
        /// UIDVALIDITY changed: everything known about the folder is void.
        void ClearFolder(int64_t folderId);

        // -- messages
        /// Adds or updates by (folder, UID); a stored body is kept.
        void AddMessages(int64_t folderId, std::vector<MessageRecord> const& messages);
        uint32_t MaxUid(int64_t folderId);
        /// Newest first; with a filter, only the mail of one address, or
        /// without that of others.
        /// withoutPromotions: not the promotions (IsPromotion) - the Inbox
        /// when they are shown apart.
        std::vector<MessageRecord> Messages(int64_t folderId, int limit, int offset = 0,
                                            IdentityFilter const* filter = nullptr, bool withoutPromotions = false);
        /// How many messages a view of a folder shows, and how many unread.
        std::pair<int, int> Count(int64_t folderId, IdentityFilter const& filter);
        std::optional<MessageRecord> Message(int64_t id);
        /// The newest messages without a stored body, up to maxSize each.
        std::vector<MessageRecord> MessagesWithoutBody(int64_t folderId, int limit, uint64_t maxSize);

        uint32_t MinUid(int64_t folderId);

        /// The UID of the count-th newest message (or the oldest, if fewer).
        uint32_t RecentUidFloor(int64_t folderId, int count);

        /// Whether a folder's older mail is all here, down to keepSince (0:
        /// everything). Set when the backfill finds nothing more to fetch.
        bool HistoryComplete(int64_t folderId, long long keepSince);
        void SetHistoryComplete(int64_t folderId, long long keepSince);

        /// Messages older than keepSince go - those a server search brought
        /// in and that are not due yet excepted, and those with a change still
        /// queued. Returns how many.
        int Prune(int64_t folderId, long long keepSince);

        /// Read, flagged or answered, here and now; queued for the server. A second
        /// change of the same kind replaces the first, so toggling twice
        /// offline sends one command, or none that matters.
        void SetFlag(int64_t messageId, std::string const& kind, bool value);
        std::vector<Operation> PendingOperations(int64_t accountId);

        /// Every unread message in a folder - those an address's filter
        /// lets through - read, here at once and queued for the server. With
        /// copiesToo (Gmail), the same message under the account's other
        /// labels reads as read here too, as the server will have it.
        /// Returns how many; marked, if given, has them added.
        int MarkAllRead(int64_t folderId, IdentityFilter const* filter, bool copiesToo,
                        std::vector<int64_t>* marked = nullptr);
        /// The same for the Promotions entry: the Inbox's promotions and the
        /// Promotions folder's unread mail. Returns how many.
        /// filter: one address's (FilterFor its Inbox); none, the account's all.
        int MarkPromotionsRead(int64_t accountId, bool copiesToo, std::vector<int64_t>* marked = nullptr,
                               IdentityFilter const* filter = nullptr);
        /// The same for an address: every folder its unread count counts
        /// (not Spam, Trash, Sent, Drafts), only its own mail for an address
        /// kept apart (FilterFor). Returns how many.
        int MarkAddressRead(int64_t accountId, std::wstring const& address, bool copiesToo,
                            std::vector<int64_t>* marked = nullptr);

        // -- history
        /// How long the History page goes back.
        static constexpr int HistoryDays = 30;
        /// Notes what is about to be done to these messages - before it is,
        /// as they are now: where each is, its Message-ID to find it again.
        /// "delete" becomes "expunge" where there is no trash to go to, or it
        /// is there already. place: what the History page names (a folder,
        /// an address). The entry's id; 0 when none of them is here.
        int64_t NoteHistory(std::string const& kind, std::vector<int64_t> const& messageIds, int64_t target = 0,
                            std::wstring const& place = L"", std::string const& by = "");
        /// Notes something done to no message in particular: a folder
        /// emptied, made or deleted; a message sent.
        int64_t NoteHistory(HistoryRecord const& record);
        /// Newest first, as far back as HistoryDays.
        std::vector<HistoryRecord> History(int limit = 500);
        /// Takes back what an entry did, as far as it can: a move or delete
        /// not on the server yet is called off; one that is, moved back - the
        /// message as stored in the folder it went to, or found there on the
        /// server by its Message-ID ("moveBack"); read, unread, flagged put
        /// as it was. The entry is undone from then on. How many messages it
        /// took back.
        int UndoHistory(int64_t id);
        /// Whether a folder's unread mail counts towards its address's.
        static bool CountsAsUnread(FolderRecord const& folder);

        /// A folder the user deleted: gone from Folders at once, and queued
        /// to be deleted on the server ("deleteFolder").
        void DeleteFolder(int64_t folderId);
        /// Deleted on the server: gone here too, with its mail - or one
        /// made here that the server would not create.
        void RemoveFolder(int64_t folderId);
        /// A folder the user made: listed at once, kept while the server's
        /// list lacks it, and queued to be created there ("createFolder").
        /// Its id, or 0 when there is one by that name already.
        int64_t CreateFolder(int64_t accountId, std::string const& rawName, std::wstring const& name, wchar_t delimiter);
        /// Created on the server: from now on it is as the server lists it.
        void FolderCreated(int64_t folderId);
        /// The server refused: the folder is back.
        void KeepFolder(int64_t folderId);
        void CompleteOperations(std::vector<int64_t> const& ids);

        /// The server's flags for messages already known. Messages with a
        /// change still queued keep theirs: the server has not seen it yet.
        /// Returns how many changed.
        int ApplyServerFlags(int64_t folderId, std::vector<FlagState> const& flags);

        /// Messages from fromUid up that the server no longer has - deleted
        /// or moved elsewhere. Returns how many went.
        int RemoveMissing(int64_t folderId, uint32_t fromUid, std::set<uint32_t> const& present);

        /// The account's folder with this role ("trash", "archive", ...).
        std::optional<FolderRecord> FolderWithRole(int64_t accountId, std::string const& role);

        /// Moves a message to another folder of its account: hidden here at
        /// once, moved on the server by the next sync. Hidden rather than
        /// removed, so a sync before then cannot bring it back.
        void MoveMessage(int64_t messageId, int64_t targetFolderId);

        /// Into the trash; already there, or with no trash, gone for good.
        void DeleteMessage(int64_t messageId);

        /// The server refused a move: the message shows again.
        void Unhide(int64_t messageId);

        /// The whole message, its preview, and for search its text and the
        /// names of its attachments.
        void SaveBody(int64_t messageId, std::string const& raw, std::wstring const& preview, bool hasAttachments,
                      std::wstring const& text = {}, std::wstring const& attachmentNames = {});

        /// Messages stored before the search index had their text - what
        /// the upgrade to it left to do - a batch at a time.
        std::vector<Unindexed> UnindexedBodies(int limit);
        void IndexBody(int64_t messageId, std::wstring const& text, std::wstring const& attachmentNames);

        /// All mail, every account and folder: newest first.
        std::vector<SearchHit> Search(Search::Query const& query, int limit);
        std::optional<std::string> Body(int64_t messageId);

        /// Messages by Message-ID (without angle brackets) or subject, for
        /// putting a thread together. Newest first.
        std::vector<MessageRecord> MessagesWithIds(std::vector<std::string> const& messageIds);
        std::vector<MessageRecord> MessagesWithSubjects(std::vector<std::wstring> const& subjects, int limit);

        // -- for the UI
        /// Identities (one per account in M1) with their folders and unread
        /// counts, and the newest Inbox messages across accounts.
        /// hidePromotions: the Inbox's count without its promotions, and
        /// those not in the address's total either.
        /// panelFolders: which folders' newest mail each address's Latest
        /// takes (Ui::PanelFoldersOf); none given, the Inbox.
        MailSummary Summary(size_t latest, bool hidePromotions = false,
                            std::function<std::vector<std::wstring>(std::wstring const&)> const& panelFolders = {});
        /// Where the last Summary's time went.
        std::wstring const& SummaryTimings() const { return m_summaryTimings; }
        /// Every statement from now on that takes longer than ms, told with
        /// its SQL (never the values bound to it) - for the probes.
        void ReportSlowStatements(double ms, std::function<void(std::string const& sql, double ms)> report);

        // ---- promotions: advertising and newsletters, kept apart

        /// The folder promotions are moved into on the server.
        static constexpr char PromotionsFolder[] = "Promotions";
        /// The key of the Promotions entry under an address: its Inbox's
        /// promotions and its Promotions folder together.
        static constexpr wchar_t PromotionsKey[] = L"*promotions";
        /// Inbox messages not yet told promotion or not: (id, uid).
        std::vector<std::pair<int64_t, uint32_t>> UnclassifiedPromotions(int64_t folderId, int limit);
        /// What the server (Gmail's own Promotions category) says of them.
        void SetPromotions(std::vector<std::pair<int64_t, bool>> const& verdicts);
        /// Elsewhere, by its headers: an unsubscribe header (List-
        /// Unsubscribe and the like) and no group's own address (List-Post):
        /// a newsletter, not a group the user is in. Returns how many.
        int ClassifyPromotionsByHeaders(int64_t folderId);
        /// A promotion, and not from someone the user keeps (KeepSender) or
        /// writes to - or in the Promotions folder.
        bool IsPromotion(int64_t messageId);
        /// The Promotions entry's messages: the Inbox's promotions and the
        /// Promotions folder's, newest first.
        std::vector<MessageRecord> Promotions(int64_t accountId, int limit, IdentityFilter const* filter = nullptr);
        /// The user says a sender's mail is not a promotion.
        void KeepSender(int64_t accountId, std::wstring const& address);
        /// Up to limit of the Inbox's promotions hidden and queued to move
        /// into target, many to a command ("moveMany"). Returns how many.
        int QueuePromotionMoves(int64_t accountId, int64_t targetFolderId, int limit);
        /// Every message of a folder hidden and queued to move to another,
        /// many to a command. Returns how many.
        int QueueMoveAll(int64_t fromFolderId, int64_t toFolderId);
        /// Every message of a folder - Spam, Trash - hidden and queued to be
        /// deleted for good, many to a command ("expungeMany"). Returns how
        /// many.
        int QueueEmptyFolder(int64_t folderId);

        // -- forwarded addresses
        int64_t SaveIdentity(IdentityRecord const& identity);
        /// Every account's, or one account's.
        std::vector<IdentityRecord> Identities(int64_t accountId = 0);
        std::optional<IdentityRecord> Identity(int64_t id);
        std::optional<IdentityRecord> IdentityWithAddress(std::wstring const& address);
        void RemoveIdentity(int64_t id);
        /// The view of a folder for an address: the identity's own mail, or
        /// for an account's own address, its mail without that of identities
        /// that are kept apart.
        IdentityFilter FilterFor(std::wstring const& address, FolderRecord const& folder);

        /// Addresses that look forwarded into an account: mail came to them,
        /// not to the account's address and not from a list, minMessages
        /// times or more - and the server's copies of it, looked at, show it
        /// came in through them (SaveSuggestionCheck). Not those already
        /// identities, nor those the user said no to, nor a list's own
        /// address (a group the user is in), nor someone who writes to the
        /// user or whom the user writes to. Only mail naming the address in
        /// a delivery header, or written to MaxForwardedRecipients people at
        /// most, counts. With how many.
        static constexpr int MaxForwardedRecipients = 3;
        std::vector<std::pair<std::wstring, int>> SuggestedIdentities(int64_t accountId, int minMessages = 1, int limit = 50);
        /// Addresses that would be suggested, not looked at on the server yet
        /// - or last looked at with half the mail they have now - with up to
        /// samples of their newest messages.
        std::vector<SuggestionToCheck> SuggestionsToCheck(int64_t accountId, int limit = 20, int samples = 8);
        /// What looking showed: of checked messages, traced came in through
        /// the address; messages is how many it had.
        void SaveSuggestionCheck(int64_t accountId, std::wstring const& address, int messages, int checked, int traced);
        void DismissIdentity(int64_t accountId, std::wstring const& address);
        /// The addresses the user said were not theirs, to be looked over.
        std::vector<std::wstring> DismissedIdentities(int64_t accountId);
        /// Taken back: the address may be suggested again.
        void UndismissIdentity(int64_t accountId, std::wstring const& address);

        /// A folder's unread messages, by Message-ID where there is one -
        /// to count each once across folders that hold the same message.
        void UnreadKeys(int64_t folderId, IdentityFilter const& filter, std::set<std::string>& keys);

        /// A message's addresses, for one stored before they were kept.
        void SetAddresses(int64_t messageId, std::vector<MessageAddress> const& addresses, bool list);
        /// A folder's addresses to be collected again - as the upgrade to
        /// keeping them does for all mail.
        void MarkUnaddressed(int64_t folderId);
        /// Messages whose addresses are not kept yet, a batch at a time.
        std::vector<MessageRecord> Unaddressed(int64_t folderId, int limit);
        /// A message's Brand, once looked at; and the newest not looked at
        /// yet, those stored before brands were kept (a record stored
        /// without one has none). MarkUnbranded: a folder's to be looked at
        /// again.
        void SetBrand(int64_t messageId, std::string const& domain);
        void MarkUnbranded(int64_t folderId);
        std::vector<MessageRecord> Unbranded(int64_t folderId, int limit);
        std::vector<MessageAddress> Addresses(int64_t messageId);
        /// The forwarded address a message came in through, if any.
        std::optional<IdentityRecord> IdentityOf(int64_t messageId);

        // -- contacts
        /// Mail went to these (sent) or came from them.
        void AddContacts(std::vector<Contact> const& contacts, bool sent, long long when);
        /// Those whose address or name starts with the text - people written
        /// to first, then those who write most.
        std::vector<Contact> Contacts(std::wstring const& prefix, int limit);
        /// Whether a Sent folder's recipients are among the contacts yet:
        /// mail sent before Kabelpost counts too.
        bool ContactsCollected(int64_t folderId);
        void SetContactsCollected(int64_t folderId);

        // -- drafts and the outbox
        /// Saves a draft; a new one (Id 0) gets its id.
        int64_t SaveDraft(DraftRecord const& draft);
        std::optional<DraftRecord> Draft(int64_t id);
        /// The draft whose versions carry this Message-ID, if it is here.
        std::optional<DraftRecord> DraftWithMessageId(std::string const& messageId);
        /// The user's own answer to a message: in the account's Sent, or from
        /// the account's address - the newest, if more than one. None when
        /// it has not been answered (that the store knows of).
        std::optional<MessageRecord> ReplyTo(int64_t messageId);
        /// What each message kept in Sent answers, from its stored text, for
        /// those stored before that was kept (up to limit). Returns how many.
        int FillInReplyTo(int limit = 5000);
        /// A draft saved here: its copy in the account's Drafts (by
        /// Message-ID) shows it as it is now - when, what about, to whom and
        /// how it starts - until the server's own new copy takes its place.
        /// Returns how many copies changed.
        int TouchDraftCopy(int64_t accountId, std::string const& messageId, std::wstring const& subject,
                           std::wstring const& to, std::wstring const& preview, long long when);
        /// Drafts not in the outbox, newest first.
        std::vector<DraftRecord> Drafts();
        /// An account's drafts written here that its Drafts folder does not
        /// hold yet - not uploaded, or not synced back - newest first; and
        /// how many.
        std::vector<DraftRecord> DraftsNotOnServer(int64_t accountId);
        int CountDraftsNotOnServer(int64_t accountId);
        /// Gone - discarded or sent - and its copies on the server with it.
        void DeleteDraft(int64_t id);
        /// Drafts changed since their copy on the server and left alone
        /// since before quietSince.
        std::vector<DraftRecord> DraftsToUpload(long long quietSince);
        void SetDraftUploaded(int64_t id, long long version);

        /// Into the outbox; the draft is marked as sending.
        int64_t QueueOutgoing(OutgoingRecord const& message);
        std::vector<OutgoingRecord> Outbox();
        /// Waiting and due by now.
        std::vector<OutgoingRecord> DueOutgoing(long long now);
        /// When the next waiting message is due; 0 for none.
        long long NextOutgoingAt();
        /// Taken for sending: true if it was still waiting, and so not
        /// cancelled meanwhile.
        bool ClaimOutgoing(int64_t id);
        /// Undo: out of the outbox while it still waits. Returns its draft,
        /// editable again; 0 if it is already on its way.
        int64_t CancelOutgoing(int64_t id);
        /// Sent: out of the outbox, its draft gone, its copy queued for Sent
        /// when SaveCopy, its recipients remembered.
        void OutgoingSent(int64_t id);
        /// Not sent. permanent: waits for the user, the draft editable
        /// again; otherwise tried again at retryAt.
        void OutgoingFailed(int64_t id, std::wstring const& error, bool permanent, long long retryAt);

        void QueueUpload(UploadRecord const& upload);
        std::vector<UploadRecord> PendingUploads(int64_t accountId);
        void CompleteUpload(int64_t id);

        /// Bumped by every write; the UI compares to know when to reload.
        int64_t ChangeCount();

        // -- the calendar
        std::vector<CalendarRecord> Calendars();
        std::optional<CalendarRecord> Calendar(int64_t id);
        /// An account's calendar as its service lists it now, by its id, or
        /// a feed by its address: added, or its name and colour brought up
        /// to date - whether it is shown stays the user's. Returns its id.
        int64_t SaveCalendar(CalendarRecord const& calendar);
        /// An account's calendars the service no longer lists, gone.
        void RemoveCalendarsExcept(int64_t accountId, std::vector<std::string> const& remoteIds);
        void RemoveCalendar(int64_t id);
        void SetCalendarShown(int64_t id, bool shown);
        void SetCalendarSynced(int64_t id, int64_t at, std::wstring const& problem);
        /// A calendar's events between from and to, as fetched now, in place
        /// of those it had there.
        void ReplaceEvents(int64_t calendarId, std::vector<Calendar::Event> const& events, int64_t from, int64_t to);
        /// The events on between from and to - of the calendars shown, or
        /// of all - by start.
        std::vector<EventRecord> Events(int64_t from, int64_t to, bool shownOnly = true);
        /// One event written to its service, kept here as the service
        /// answered, ahead of the next fetch: in place of the calendar's
        /// event with key (empty for a new one). By key, not id: a fetch
        /// stores the events afresh, with new ids. Returns its id.
        int64_t SaveEvent(int64_t calendarId, std::string const& key, Calendar::Event const& event);
        void RemoveEvent(int64_t calendarId, std::string const& key);

    private:
        std::wstring m_summaryTimings;
        double m_slowMs{ 0 };
        std::function<void(std::string const&, double)> m_slowReport;
        void Migrate();
        void Execute(char const* sql);

        sqlite3* m_db{};
        bool m_readOnly{ false };
    };
}
