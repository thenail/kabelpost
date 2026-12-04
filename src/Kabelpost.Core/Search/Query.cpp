#include "pch.h"
#include "Search/Query.h"

namespace Kabelpost::Core::Search
{
    namespace
    {
        std::wstring Lower(std::wstring_view text)
        {
            std::wstring out(text);
            CharLowerBuffW(out.data(), static_cast<DWORD>(out.size()));
            return out;
        }

        /// Splits into tokens, keeping "quoted phrases" whole: the quotes are
        /// dropped, a prefix before them kept (from:"Anna Lind").
        std::vector<std::wstring> Tokens(std::wstring_view text)
        {
            std::vector<std::wstring> tokens;
            std::wstring current;
            bool quoted = false;
            for (wchar_t c : text)
            {
                if (c == L'"') { quoted = !quoted; continue; }
                if (!quoted && iswspace(c))
                {
                    if (!current.empty()) tokens.push_back(std::exchange(current, {}));
                    continue;
                }
                current.push_back(c);
            }
            if (!current.empty()) tokens.push_back(current);
            return tokens;
        }

        /// "2026-11-01" (or with slashes) to local midnight, Unix seconds.
        std::optional<long long> ParseDay(std::wstring const& text)
        {
            int year = 0, month = 0, day = 0;
            if (swscanf_s(text.c_str(), L"%d-%d-%d", &year, &month, &day) != 3 &&
                swscanf_s(text.c_str(), L"%d/%d/%d", &year, &month, &day) != 3)
                return std::nullopt;
            if (year < 1970 || month < 1 || month > 12 || day < 1 || day > 31) return std::nullopt;

            SYSTEMTIME local{ static_cast<WORD>(year), static_cast<WORD>(month), 0, static_cast<WORD>(day) };
            SYSTEMTIME utc{};
            if (!TzSpecificLocalTimeToSystemTime(nullptr, &local, &utc)) return std::nullopt;
            FILETIME file{};
            if (!SystemTimeToFileTime(&utc, &file)) return std::nullopt;
            ULARGE_INTEGER ticks{ { file.dwLowDateTime, file.dwHighDateTime } };
            return static_cast<long long>(ticks.QuadPart / 10'000'000ULL) - 11'644'473'600LL;
        }

        /// One term for FTS5: quoted (so nothing in it is syntax), and
        /// matching as the start of a word.
        std::wstring Term(std::wstring const& word)
        {
            std::wstring escaped;
            for (wchar_t c : word)
            {
                if (c == L'"') escaped += L"\"\"";
                else escaped.push_back(c);
            }
            return L"\"" + escaped + L"\"*";
        }
    }

    bool Query::Empty() const
    {
        return Words.empty() && From.empty() && To.empty() && Subject.empty() && !HasAttachment && !Unread &&
               !Flagged && In.empty() && !Before && !After;
    }

    Query Parse(std::wstring_view text)
    {
        static const std::pair<wchar_t const*, char const*> Folders[] = {
            { L"inbox", "inbox" }, { L"inkorg", "inbox" }, { L"sent", "sent" }, { L"skickat", "sent" },
            { L"drafts", "drafts" }, { L"utkast", "drafts" }, { L"archive", "archive" }, { L"arkiv", "archive" },
            { L"trash", "trash" }, { L"papperskorg", "trash" }, { L"deleted", "trash" }, { L"junk", "junk" },
            { L"spam", "junk" }, { L"skräppost", "junk" } };

        Query query;
        for (auto const& token : Tokens(text))
        {
            auto colon = token.find(L':');
            auto key = colon == std::wstring::npos ? std::wstring() : Lower(token.substr(0, colon));
            auto value = colon == std::wstring::npos ? token : token.substr(colon + 1);
            auto lowered = Lower(value);
            bool known = true;

            if (key == L"from" || key == L"från") { if (!value.empty()) query.From.push_back(value); }
            else if (key == L"to" || key == L"till") { if (!value.empty()) query.To.push_back(value); }
            else if (key == L"subject" || key == L"ämne") { if (!value.empty()) query.Subject.push_back(value); }
            else if ((key == L"has" || key == L"har") && (lowered == L"attachment" || lowered == L"bilaga")) query.HasAttachment = true;
            else if ((key == L"is" || key == L"är") && (lowered == L"unread" || lowered == L"oläst")) query.Unread = true;
            else if ((key == L"is" || key == L"är") && (lowered == L"read" || lowered == L"läst")) query.Unread = false;
            else if ((key == L"is" || key == L"är") && (lowered == L"flagged" || lowered == L"flaggad")) query.Flagged = true;
            else if (key == L"before" || key == L"före")
            {
                query.Before = ParseDay(value);
                known = query.Before.has_value();
            }
            else if (key == L"after" || key == L"efter")
            {
                query.After = ParseDay(value);
                known = query.After.has_value();
            }
            else if (key == L"in" || key == L"i")
            {
                known = false;
                for (auto const& [name, role] : Folders)
                    if (lowered == name) { query.In = role; known = true; }
            }
            else known = false;

            // Not a filter after all: words, as typed ("kl:15" finds "kl" and "15").
            if (!known) query.Words.push_back(token);
        }
        return query;
    }

    std::wstring MatchExpression(Query const& query)
    {
        std::vector<std::wstring> parts;

        // A phrase's words each match a word's start, in any column.
        auto words = [](std::wstring const& phrase)
        {
            std::vector<std::wstring> out;
            std::wstring current;
            for (wchar_t c : phrase)
            {
                // FTS5's unicode61 tokenizer splits on everything that is
                // not a letter or digit; so does this, so "anna.lind@x"
                // becomes the terms the index holds.
                if (iswalnum(c) || c > 0x7F) current.push_back(c);
                else if (!current.empty()) out.push_back(std::exchange(current, {}));
            }
            if (!current.empty()) out.push_back(current);
            return out;
        };

        for (auto const& w : query.Words)
            for (auto const& term : words(w)) parts.push_back(Term(term));

        auto column = [&](wchar_t const* name, std::vector<std::wstring> const& values)
        {
            for (auto const& v : values)
            {
                auto terms = words(v);
                if (terms.empty()) continue;
                std::wstring group;
                for (auto const& t : terms) group += (group.empty() ? L"" : L" ") + Term(t);
                parts.push_back(std::wstring(name) + L" : (" + group + L")");
            }
        };
        column(L"sender", query.From);
        column(L"recipients", query.To);
        column(L"subject", query.Subject);

        std::wstring expression;
        for (auto const& p : parts) expression += (expression.empty() ? L"" : L" AND ") + p;
        return expression;
    }
}
