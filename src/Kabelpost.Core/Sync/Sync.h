#pragma once

#include <string>
#include <string_view>
#include "Imap/Imap.h"
#include "Mime/Mime.h"
#include "Search/Query.h"
#include "Store/MailStore.h"

/// Bringing the store up to date with a server over one IMAP session
/// (DESIGN.md section 6). M1: the folder list, and the Inbox newest first -
/// headers, then whole messages for previews and reading. Flag changes,
/// deletions, IDLE and the other folders' contents follow in M2.
namespace Kabelpost::Core::Sync
{
    struct Options
    {
        /// How many of the newest messages a first sync takes.
        uint32_t InitialMessages{ 200 };
        /// Whole messages fetched per run, newest first, for previews: more
        /// for the Inbox, where they are read, than for other folders.
        int BodiesPerRun{ 50 };
        int OtherBodiesPerRun{ 10 };

        /// Every folder, or only the Inbox - what IDLE reported on.
        bool AllFolders{ true };

        /// Mail older than this (Unix seconds) is not kept on this PC; 0
        /// keeps everything.
        long long KeepSince{ 0 };

        /// Older mail fetched per folder per sync, until all of it is here;
        /// 0 fetches none.
        uint32_t BackfillBatch{ 500 };

        /// How many of the newest messages have their flags read back each
        /// sync. Older ones keep theirs until CONDSTORE (RFC 7162) can say
        /// cheaply what changed.
        int FlagRefreshLimit{ 1000 };
        /// Messages stored before their addresses were kept, collected again
        /// per folder per sync; 0 collects none.
        int AddressBatch{ 500 };
        /// Addresses that may be the user's, looked at on the server per
        /// sync - whether their mail came in through them; 0 looks at none.
        int SuggestionChecks{ 20 };
        /// Inbox messages told promotion or not per sync (Gmail asks the
        /// server, a thousand to a search).
        int PromotionChecks{ 5000 };
        /// The Inbox's promotions moved into the Promotions folder on the
        /// server - and how many per sync.
        bool MovePromotions{ false };
        /// The account's promotions marked read as they come.
        bool ReadPromotions{ false };
        /// The account's Spam marked read as it comes.
        bool ReadSpam{ false };
        int PromotionMoves{ 2000 };
        /// Larger messages are fetched only when opened.
        uint64_t MaxBodySize{ 2u * 1024 * 1024 };
    };

    struct Result
    {
        int NewMessages{ 0 };
        int Bodies{ 0 };
        /// Flags changed elsewhere, and messages gone from the server.
        int FlagChanges{ 0 };
        int Removed{ 0 };
        /// Changes made here, now on the server.
        int Applied{ 0 };
        int Folders{ 0 };
        /// Older mail fetched, and mail let go for being older than kept.
        int Backfilled{ 0 };
        int Pruned{ 0 };
        /// Older messages whose addresses were collected.
        int Addressed{ 0 };
        /// Addresses that may be the user's, looked at on the server.
        int SuggestionsChecked{ 0 };
        /// Inbox messages told promotion or not, and promotions moved out.
        int Classified{ 0 };
        int PromotionsMoved{ 0 };
        /// Promotions marked read, wanted so.
        int PromotionsRead{ 0 };
        /// Spam marked read, wanted so.
        int SpamRead{ 0 };
        /// Sent mail come in unread, marked read: always.
        int SentRead{ 0 };

        /// The folder list itself changed: added, gone, renamed or given
        /// another role.
        bool FoldersChanged{ false };

        bool Changed() const
        {
            return NewMessages || Bodies || FlagChanges || Removed || FoldersChanged || SuggestionsChecked || Classified ||
                   PromotionsMoved || PromotionsRead || SpamRead || SentRead;
        }
    };

    /// Puts on the server what the store has waiting: sent messages into
    /// Sent, drafts into Drafts (replacing their older copies), and drafts
    /// sent or discarded out of Drafts. The folders changed are added to
    /// touched, to be synced.
    int ApplyUploads(Imap::Session& session, Store::MailStore& store, int64_t accountId,
                     std::set<int64_t>* touched = nullptr);

    /// Who mail in these headers came from - or for Sent, went to - for
    /// completing addresses.
    void CollectContacts(Store::MailStore& store, Store::FolderRecord const& folder,
                         std::vector<Imap::FetchedMessage> const& fetched);

    /// Sends the changes queued in the store to the server. The folders
    /// that messages were moved into are added to touched, to be synced.
    int ApplyOperations(Imap::Session& session, Store::MailStore& store, int64_t accountId,
                        std::set<int64_t>* touched = nullptr);

    /// The folder list, then the Inbox, then - with AllFolders - every
    /// other folder that holds mail of its own.
    Result SyncAccount(Imap::Session& session, Store::MailStore& store, int64_t accountId, Options const& options = {});

    Result SyncFolder(Imap::Session& session, Store::MailStore& store, Store::FolderRecord const& folder,
                      Options const& options = {});

    /// Searches the servers' copies of mail older than what is kept here
    /// (keepSince), in every folder that syncs - or the query's own - and
    /// brings in up to perFolder of the newest matches, kept for a day.
    /// Returns how many it brought in.
    int SearchServer(Imap::Session& session, Store::MailStore& store, int64_t accountId, Search::Query const& query,
                     long long keepSince, int perFolder = 50);

    /// The IMAP SEARCH criteria for a query, older than keepSince.
    std::string ServerCriteria(Search::Query const& query, long long keepSince);

    /// Keeps the addresses of messages stored before they were: from the
    /// stored message where it is here, otherwise from its headers on the
    /// server. The folder must be selected. Returns how many.
    int CollectAddresses(Imap::Session& session, Store::MailStore& store, Store::FolderRecord const& folder, int batch);

    /// Tells the brand (MessageRecord::Brand) of messages stored before
    /// brands were kept, newest first: from the stored message where it is
    /// here, otherwise from its From and Authentication-Results on the
    /// server. The folder must be selected. Returns how many.
    int CollectBrands(Imap::Session& session, Store::MailStore& store, Store::FolderRecord const& folder, int batch);

    /// Looks at the mail of up to limit addresses that may be the user's
    /// (MailStore::SuggestionsToCheck): from the stored message where it is
    /// here, otherwise the header fields that show how it came
    /// (Identities::TraceFields) from the server. Selects folders as it
    /// goes. Returns how many addresses it looked at.
    int CheckSuggestions(Imap::Session& session, Store::MailStore& store, int64_t accountId, int limit);

    /// Tells up to batch of the Inbox's messages promotion or not: on
    /// Gmail, its own Promotions category (X-GM-RAW); elsewhere, by
    /// headers. Selects the Inbox on Gmail. Returns how many.
    int ClassifyPromotions(Imap::Session& session, Store::MailStore& store, int64_t accountId, int batch);

    /// The account's unread promotions - the Inbox's and the Promotions
    /// folder's - marked read here and, sent up at once, on the server
    /// (Gmail: their copies under other labels too). Returns how many.
    int ReadPromotions(Imap::Session& session, Store::MailStore& store, int64_t accountId);
    /// The account's unread Spam marked read here and, sent up at once, on
    /// the server. Returns how many.
    int ReadSpam(Imap::Session& session, Store::MailStore& store, int64_t accountId);
    /// The same for the account's folder with this role ("junk", "sent").
    int ReadFolder(Imap::Session& session, Store::MailStore& store, int64_t accountId, std::string const& role);

    /// Fetches and stores one whole message; the folder must be selected.
    bool FetchBody(Imap::Session& session, Store::MailStore& store, Store::MessageRecord const& message);

    /// A stored message from what FETCH returned for its headers.
    Store::MessageRecord FromHeaders(Imap::FetchedMessage const& fetched);

    /// The line of text a message list shows under the subject.
    std::wstring Preview(Mime::Message const& message, size_t maxLength = 200);

    /// Readable text from HTML: tags gone, entities decoded, whitespace
    /// collapsed. For previews and search, not for display.
    std::wstring HtmlToText(std::wstring_view html);

    /// What search knows of a message's content: its text (capped), and its
    /// attachments' names.
    std::wstring SearchText(Mime::Message const& message);
    std::wstring AttachmentNames(Mime::Message const& message);

    /// Indexes stored messages the search index lacks the text of - mail
    /// stored before there was search - a batch at a time. Returns how many.
    int IndexBacklog(Store::MailStore& store, int batch = 200);
}
