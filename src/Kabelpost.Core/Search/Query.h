#pragma once

#include <optional>
#include <string>
#include <vector>

/// What the search box understands (DESIGN.md section 7): words, matched as
/// the start of words anywhere in the mail, and a few prefixes -
///
///   from:anna  to:erik  subject:möte   words in that part only
///   has:attachment  is:unread  is:read  is:flagged
///   in:inbox  in:sent  in:drafts  in:archive  in:trash  in:junk
///   before:2026-11-01  after:2026-10-01
///
/// "Quoted phrases" stay together. Anything the parser does not know is
/// searched for as words, so a stray colon never makes a search fail.
namespace Kabelpost::Core::Search
{
    struct Query
    {
        std::vector<std::wstring> Words;
        std::vector<std::wstring> From;
        std::vector<std::wstring> To;
        std::vector<std::wstring> Subject;
        bool HasAttachment{ false };
        std::optional<bool> Unread;
        bool Flagged{ false };
        /// A folder role: "inbox", "sent", ...
        std::string In;
        /// Unix seconds, local midnight of the date given.
        std::optional<long long> Before;
        std::optional<long long> After;

        bool Empty() const;
    };

    Query Parse(std::wstring_view text);

    /// The FTS5 MATCH expression for the query's words; empty when the query
    /// has none (only filters).
    std::wstring MatchExpression(Query const& query);
}
