#pragma once

#include <set>
#include <string>
#include <vector>
#include "Json.h"

/// What the host tells the UI about the mail: the identities down the left
/// side with their folders and unread counts, and the latest messages for the
/// taskbar panel. A summary, not the store - the UI reads the store itself for
/// message lists and bodies (DESIGN.md section 3). Shared by both processes,
/// so its JSON form lives here, beside the tests that pin it.
namespace Kabelpost::Core
{
    enum class IdentityKind
    {
        /// The account's own address.
        Primary,
        /// An address forwarded into another account (DESIGN.md section 5).
        Forwarded,
    };

    struct FolderSummary
    {
        /// Stable within an account: the IMAP folder name, or the special-use
        /// role ("inbox", "sent", ...) for the folders every account has.
        std::wstring Key;
        /// What the user sees; for special-use folders, the UI translates.
        std::wstring Name;
        int Unread{ 0 };
        /// The key of the folder it is in, for one of the user's own folders
        /// inside another that is listed too; empty at the top.
        std::wstring Parent;
        /// How many it holds, read or not - Drafts shows this.
        int Total{ 0 };
    };

    struct IdentitySummary
    {
        std::wstring Address;
        std::wstring DisplayName;
        IdentityKind Kind{ IdentityKind::Primary };
        /// For a forwarded identity, the address it is forwarded to.
        std::wstring Via;
        std::vector<FolderSummary> Folders;
        /// Unread messages, each once however many folders (Gmail's labels)
        /// hold it, and not counting Junk and Trash; -1 when not counted,
        /// and the folders' sum stands in.
        int UnreadTotal{ -1 };

        int Unread() const;
    };

    struct MessageSummary
    {
        /// The identity the message belongs to.
        std::wstring Identity;
        std::wstring From;
        std::wstring Subject;
        /// When it arrived, in Unix seconds.
        long long Received{ 0 };
        bool Unread{ false };
        /// The stored message, to open it; 0 for made-up mail.
        int64_t Id{ 0 };
        /// For the sender's picture: their address (its colour), and the
        /// domain whose logo the mail may wear (MessageRecord::Brand).
        std::wstring FromAddress;
        std::string Brand;
        /// The rest of what a row of the message list shows, for the panel's
        /// rows to be the same (Rows::MakeMessageRow).
        std::wstring Preview;
        std::wstring To;
        bool Flagged{ false };
        bool HasAttachments{ false };
        uint64_t Size{ 0 };
    };

    struct MailSummary
    {
        std::vector<IdentitySummary> Identities;
        /// Flagged mail, each message once, not counting Junk and Trash.
        int Flagged{ 0 };
        /// Newest first, across every identity.
        std::vector<MessageSummary> Latest;

        /// The newest messages from the identities not hidden, at most count.
        std::vector<MessageSummary> LatestFor(std::set<std::wstring> const& hidden, size_t count) const;

        /// Whether mail has arrived since lastSeen in an identity not hidden:
        /// what puts the dot on the tray icon (DESIGN.md section 9).
        bool HasNewSince(long long lastSeen, std::set<std::wstring> const& hidden) const;

        /// The identities in the order the user put them in (addresses; see
        /// AppSettings::AddressOrder), as indexes into Identities: those named
        /// first, in that order, then the rest as they come. An index stays
        /// with its address, so what is keyed by it - its colour - moves too.
        std::vector<size_t> InOrder(std::vector<std::wstring> const& order) const;

        static MailSummary FromJson(Json::Value const& value);
        Json::Value ToJson() const;

        /// Made-up accounts and mail for looking at the UI without any
        /// (--simulate-accounts=N): N primary identities, the second with a
        /// forwarded address, and a handful of messages ending at now.
        static MailSummary Simulated(int accounts, long long now);
    };
}
