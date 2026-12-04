#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include "Net/Transport.h"

/// IMAP4rev1 (RFC 3501) - the part of it a mail client needs - over any
/// Transport. M1: log in, list folders, select, fetch headers and whole
/// messages. IDLE, CONDSTORE/QRESYNC, MOVE and STORE follow in M2.
namespace Kabelpost::Core::Imap
{
    /// One element of a server response.
    struct Value
    {
        enum class Kind { Atom, String, List, Code, Nil };

        Kind Type{ Kind::Atom };
        std::string Text;          // Atom, String
        std::vector<Value> Items;  // List "( )", Code "[ ]"

        bool Is(std::string_view atom) const; // case-insensitive atom match
        std::optional<uint64_t> Number() const;
        /// Atom or String text; empty for NIL.
        std::string const& Str() const { return Text; }
    };

    struct Response
    {
        /// "*" untagged, "+" continuation, or the command's tag.
        std::string Tag;
        /// Everything after the tag, parsed - except the human-readable text
        /// of a status response (OK, NO, BAD, BYE, PREAUTH), which is in Text.
        std::vector<Value> Items;
        std::string Text;

        /// "OK", "NO", ... when this is a status response; otherwise empty.
        std::string Status() const;
        /// The [CODE ...] of a status response, if any.
        Value const* Code() const;
    };

    /// Parses one complete response. Literals have already been read and
    /// stand in the text as "\x01<index>\x02".
    Response ParseResponse(std::string_view text, std::vector<std::string> const& literals);

    /// RFC 3501 5.1.3: folder names travel in a modified UTF-7.
    std::wstring DecodeFolderName(std::string_view name);
    std::string EncodeFolderName(std::wstring_view name);

    /// "17-Jul-1996 02:44:25 -0700" to Unix seconds.
    std::optional<long long> ParseInternalDate(std::string_view value);

    struct Folder
    {
        std::string RawName;   // as the server names it, for commands
        std::wstring Name;     // full path, decoded
        char Delimiter{ '/' };
        std::set<std::string> Attributes; // lower case, "\\noselect", "\\sent", ...
        /// "inbox", "sent", "drafts", "trash", "junk", "archive", "all",
        /// "flagged" - or empty for an ordinary folder.
        std::string Role;
        bool Selectable() const;
    };

    struct Mailbox
    {
        uint32_t Exists{ 0 };
        uint32_t UidValidity{ 0 };
        uint32_t UidNext{ 0 };
    };

    struct FetchedMessage
    {
        uint32_t Sequence{ 0 };
        uint32_t Uid{ 0 };
        std::vector<std::string> Flags;  // as sent: "\\Seen", "$Forwarded", ...
        long long InternalDate{ 0 };
        uint64_t Size{ 0 };
        /// BODY[HEADER.FIELDS (...)] or BODY[] - whichever was asked for.
        std::string Content;

        bool HasFlag(std::string_view flag) const;
    };

    struct ImapError
    {
        std::wstring Message;
        /// The server said the user name or password is wrong, as opposed
        /// to the connection failing.
        bool AuthenticationFailed{ false };
    };

    class Session
    {
    public:
        explicit Session(Transport& transport) : m_transport(transport) {}

        /// The server's first words. Throws if it is not OK or PREAUTH.
        void ReadGreeting();

        std::set<std::string> const& Capabilities();
        bool Has(std::string_view capability);

        /// STARTTLS, for a server on port 143.
        void StartTls();

        /// AUTHENTICATE PLAIN where offered, LOGIN otherwise.
        void Login(std::string const& user, std::string const& password);
        void LoginXOAuth2(std::string const& user, std::string const& accessToken);

        std::vector<Folder> ListFolders();
        Mailbox Select(std::string const& rawName);

        /// Envelope headers, flags, date and size for a sequence set - by
        /// UID ("100:*") or by message number ("1:50").
        std::vector<FetchedMessage> FetchHeaders(std::string const& set, bool byUid);

        /// The whole message, without marking it read.
        std::optional<std::string> FetchMessage(uint32_t uid);

        /// Just the header, or the named fields of it ("RECEIVED
        /// DELIVERED-TO"), for a UID set - the content is the header block.
        std::vector<FetchedMessage> FetchHeaderFields(std::string const& uidSet, std::string const& fields);

        /// Just UIDs and flags, for seeing what changed elsewhere.
        std::vector<FetchedMessage> FetchFlags(std::string const& uidSet);

        /// Adds or removes flags ("\\Seen", "\\Flagged") on messages by UID.
        void StoreFlags(std::string const& uidSet, bool add, std::string const& flags);

        /// Moves one message from the selected folder: MOVE (RFC 6851)
        /// where the server has it, otherwise COPY, \\Deleted and an
        /// expunge of that one message.
        void Move(uint32_t uid, std::string const& targetRawName);
        /// Many at once, by a UID set ("3:9,12").
        void MoveUids(std::string const& uidSet, std::string const& targetRawName);

        /// APPEND (RFC 3501 6.3.11): stores a whole message in a folder -
        /// a sent message in Sent, a draft in Drafts. flags as IMAP writes
        /// them, "\\Seen \\Draft". Returns its UID where the server says
        /// (UIDPLUS, RFC 4315), else 0.
        uint32_t Append(std::string const& rawName, std::string const& flags, std::string_view message);

        /// Deletes one message from the selected folder for good.
        void Expunge(uint32_t uid);
        /// Many for good, by a UID set - a folder emptied: without UIDPLUS
        /// a plain EXPUNGE, which in a folder being emptied takes nothing
        /// that was to stay.
        void ExpungeUids(std::string const& uidSet);

        /// Deletes a folder on the server. Throws if the server refuses.
        void DeleteFolder(std::string const& rawName);
        /// Creates a folder on the server. Throws if the server refuses.
        void CreateFolder(std::string const& rawName);

        /// UID SEARCH in the selected folder; criteria as RFC 3501 has them
        /// ("UID 1:99 SINCE 1-Jan-2026"). With utf8, the criteria may hold
        /// UTF-8 text, and the server is told so (CHARSET UTF-8).
        std::vector<uint32_t> SearchUids(std::string const& criteria, bool utf8 = false);

        void Logout();

        /// IDLE (RFC 2177): the server reports changes to the selected
        /// folder as they happen. Start, then wait in short steps - so the
        /// caller can stop for its own reasons - then Done before any other
        /// command.
        void IdleStart();
        /// True when the server reported something worth a sync: new mail
        /// (EXISTS), a deletion (EXPUNGE), or changed flags (FETCH).
        bool IdleWait(int timeoutMs);
        void IdleDone();
        bool Idling() const { return !m_idleTag.empty(); }

        /// The headers FetchHeaders asks for.
        static constexpr char HeaderFields[] =
            "DATE FROM TO CC SUBJECT MESSAGE-ID IN-REPLY-TO REFERENCES CONTENT-TYPE DELIVERED-TO X-ORIGINAL-TO "
            "X-FORWARDED-TO ENVELOPE-TO REPLY-TO LIST-ID LIST-UNSUBSCRIBE LIST-POST PRECEDENCE AUTHENTICATION-RESULTS";

    private:
        Response ReadResponse();
        /// Sends a command and reads to its tagged reply, handing untagged
        /// responses to the callback. Throws ImapError on NO or BAD.
        Response Command(std::string const& text, std::function<void(Response const&)> const& untagged = {});
        void Remember(Response const& response);

        Transport& m_transport;
        std::set<std::string> m_capabilities;
        bool m_haveCapabilities{ false };
        int m_nextTag{ 1 };
        std::string m_idleTag;
    };

    /// A quoted IMAP string.
    std::string Quote(std::string_view text);

    /// UIDs as a compact set: "1:5,9,12:14". The UIDs need not be sorted.
    std::string UidSet(std::vector<uint32_t> uids);

    /// Unix seconds as an IMAP date, "1-Nov-2026" (UTC).
    std::string ImapDate(long long unixSeconds);
}
