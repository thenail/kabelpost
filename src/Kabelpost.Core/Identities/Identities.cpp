#include "pch.h"
#include "Identities/Identities.h"

namespace Kabelpost::Core::Identities
{
    namespace
    {
        bool NameIs(std::string const& name, std::string_view wanted)
        {
            return name.size() == wanted.size() && _strnicmp(name.c_str(), wanted.data(), wanted.size()) == 0;
        }
    }

    std::vector<Store::MessageAddress> AddressesOf(Mime::Message const& headers)
    {
        std::vector<Store::MessageAddress> out;
        auto add = [&](std::wstring address, char kind)
        {
            for (auto& c : address) c = static_cast<wchar_t>(towlower(c));
            if (address.find(L'@') == std::wstring::npos) return;
            for (auto const& existing : out)
                if (existing.Kind == kind && existing.Address == address) return;
            out.push_back({ std::move(address), kind });
        };

        // Every header of these names: a message forwarded twice has two
        // Delivered-To lines, and either may be the user's address.
        for (auto const& header : headers.Root.Headers)
        {
            char kind = 0;
            if (NameIs(header.Name, "Delivered-To") || NameIs(header.Name, "X-Original-To") ||
                NameIs(header.Name, "X-Forwarded-To") || NameIs(header.Name, "Envelope-To"))
                kind = 'd';
            else if (NameIs(header.Name, "To") || NameIs(header.Name, "Cc"))
                kind = 't';
            else if (NameIs(header.Name, "From") || NameIs(header.Name, "Reply-To"))
                kind = 'f';
            // A list's own address, where its members write to it all:
            // "List-Post: <mailto:alla@example.se>".
            if (NameIs(header.Name, "List-Post"))
            {
                std::string value = header.Value;
                for (auto& c : value) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
                for (auto at = value.find("mailto:"); at != std::string::npos; at = value.find("mailto:", at + 7))
                {
                    auto start = at + 7;
                    auto end = value.find_first_of(">?, \t", start);
                    auto address = value.substr(start, end == std::string::npos ? std::string::npos : end - start);
                    add(std::wstring(address.begin(), address.end()), 'l');
                }
                continue;
            }
            if (!kind) continue;
            for (auto const& a : Mime::ParseAddresses(header.Value)) add(a.Address, kind);
        }
        return out;
    }

    bool CameThrough(Mime::Message const& headers, std::wstring const& address)
    {
        std::string wanted;
        for (wchar_t c : address) wanted += static_cast<char>(c < 128 ? tolower(static_cast<int>(c)) : '?');
        if (wanted.empty()) return false;
        auto lower = [](std::string text)
        {
            for (auto& c : text) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
            return text;
        };
        // The words of a value, split where an address ends.
        auto words = [](std::string const& value)
        {
            std::vector<std::string> out;
            std::string word;
            for (char c : value)
            {
                if (c == ' ' || c == '\t' || c == ',' || c == ';' || c == '<' || c == '>' || c == '(' || c == ')' ||
                    c == '"' || c == '\r' || c == '\n')
                {
                    if (!word.empty()) out.push_back(std::move(word));
                    word.clear();
                }
                else
                {
                    word += c;
                }
            }
            if (!word.empty()) out.push_back(std::move(word));
            return out;
        };

        for (auto const& header : headers.Root.Headers)
        {
            if (NameIs(header.Name, "Delivered-To") || NameIs(header.Name, "X-Original-To") ||
                NameIs(header.Name, "X-Forwarded-To") || NameIs(header.Name, "X-Forwarded-For") ||
                NameIs(header.Name, "Envelope-To"))
            {
                for (auto const& word : words(lower(header.Value)))
                    if (word == wanted) return true;
            }
            else if (NameIs(header.Name, "Received"))
            {
                // "... for <address>; date" - the one recipient that hop
                // took it for.
                auto list = words(lower(header.Value));
                for (size_t i = 0; i + 1 < list.size(); ++i)
                    if (list[i] == "for" && list[i + 1] == wanted) return true;
            }
        }
        return false;
    }

    bool IsList(Mime::Message const& headers)
    {
        if (headers.Root.Find("list-id") || headers.Root.Find("list-unsubscribe")) return true;
        if (auto precedence = headers.Root.Find("precedence"))
        {
            std::string value = *precedence;
            for (auto& c : value) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
            return value.find("bulk") != std::string::npos || value.find("list") != std::string::npos;
        }
        return false;
    }

    Mime::Message HeadersOf(std::string_view raw)
    {
        auto end = raw.find("\r\n\r\n");
        if (end == std::string_view::npos) end = raw.find("\n\n");
        return Mime::Parse(end == std::string_view::npos ? raw : raw.substr(0, end + 2));
    }
}
