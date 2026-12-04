#include "pch.h"
#include "Render/Bimi.h"

namespace Kabelpost::Core::Render::Bimi
{
    namespace
    {
        constexpr wchar_t SvgPrefix[] = L"data:image/svg+xml;base64,";
        /// BIMI asks for 32 KB; some logos are larger. Past this, none.
        constexpr size_t MaxLogo = 128 * 1024;

        std::string Lower(std::string_view text)
        {
            std::string out(text);
            for (auto& c : out) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
            return out;
        }

        std::string_view Trim(std::string_view text)
        {
            while (!text.empty() && isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
            while (!text.empty() && isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
            return text;
        }

        /// RFC 8601 comments - "(p=REJECT sp=REJECT)" - out of the way.
        std::string WithoutComments(std::string_view text)
        {
            std::string out;
            int depth = 0;
            for (char c : text)
            {
                if (c == '(') ++depth;
                else if (c == ')' && depth > 0) --depth;
                else if (depth == 0) out.push_back(c);
            }
            return out;
        }

        bool IsDomain(std::string_view domain)
        {
            if (domain.empty() || domain.size() > 253 || domain.front() == '.' || domain.back() == '.') return false;
            for (char c : domain)
                if (!(isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '.')) return false;
            return domain.find('.') != std::string_view::npos && domain.find("..") == std::string_view::npos;
        }
    }

    std::optional<std::string> VerifiedDomain(std::vector<Mime::Header> const& headers, std::wstring_view fromAddress)
    {
        auto at = fromAddress.rfind(L'@');
        if (at == std::wstring_view::npos) return std::nullopt;
        std::string domain;
        for (wchar_t c : fromAddress.substr(at + 1))
        {
            if (c > 0x7f) return std::nullopt; // an international name: not looked up
            domain.push_back(static_cast<char>(tolower(c)));
        }
        if (!IsDomain(domain)) return std::nullopt;

        // The topmost only: what this side's server found.
        auto results = std::find_if(headers.begin(), headers.end(), [](Mime::Header const& h)
        {
            return _stricmp(h.Name.c_str(), "Authentication-Results") == 0;
        });
        if (results == headers.end()) return std::nullopt;

        auto text = WithoutComments(results->Value);
        std::string_view rest{ text };
        while (!rest.empty())
        {
            auto end = rest.find(';');
            auto part = Trim(rest.substr(0, end));
            rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
            auto lower = Lower(part);
            if (!lower.starts_with("dmarc=")) continue;
            // "dmarc=pass action=none header.from=linkedin.com"
            std::string_view words{ lower };
            bool pass = words.substr(6).starts_with("pass") &&
                        (words.size() == 10 || isspace(static_cast<unsigned char>(words[10])));
            auto from = words.find("header.from=");
            if (!pass || from == std::string_view::npos) return std::nullopt;
            auto value = words.substr(from + 12);
            value = value.substr(0, value.find_first_of(" \t"));
            return value == domain ? std::optional<std::string>(domain) : std::nullopt;
        }
        return std::nullopt;
    }

    std::vector<std::string> LookupNames(std::string_view domain)
    {
        std::vector<std::string> names;
        if (!IsDomain(domain)) return names;
        auto lower = Lower(domain);
        names.push_back("default._bimi." + lower);

        // The organisation's: the last two labels - three where the second
        // last is a registry's own (co.uk, com.au, ac.jp), short of a full
        // public suffix list.
        std::vector<std::string_view> labels;
        std::string_view rest{ lower };
        while (true)
        {
            auto dot = rest.find('.');
            labels.push_back(rest.substr(0, dot));
            if (dot == std::string_view::npos) break;
            rest = rest.substr(dot + 1);
        }
        size_t keep = 2;
        if (labels.size() >= 3 && labels.back().size() == 2)
        {
            static constexpr std::string_view Registry[] = { "co", "com", "net", "org", "ac", "gov", "edu", "ne", "or", "go" };
            auto second = labels[labels.size() - 2];
            if (std::find(std::begin(Registry), std::end(Registry), second) != std::end(Registry)) keep = 3;
        }
        if (labels.size() > keep)
        {
            std::string organisation;
            for (size_t i = labels.size() - keep; i < labels.size(); ++i)
                organisation += (organisation.empty() ? "" : ".") + std::string(labels[i]);
            names.push_back("default._bimi." + organisation);
        }
        return names;
    }

    std::optional<std::wstring> LogoAddress(std::string_view record)
    {
        std::string_view rest = record;
        bool version = false;
        std::optional<std::wstring> logo;
        while (!rest.empty())
        {
            auto end = rest.find(';');
            auto part = Trim(rest.substr(0, end));
            rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
            auto equals = part.find('=');
            if (equals == std::string_view::npos) continue;
            auto name = Lower(Trim(part.substr(0, equals)));
            auto value = Trim(part.substr(equals + 1));
            if (name == "v") version = value == "BIMI1";
            else if (name == "l")
            {
                // Several may be listed, comma separated: the first.
                value = Trim(value.substr(0, value.find(',')));
                if (Lower(value).starts_with("https://") && value.size() < 2048 &&
                    std::all_of(value.begin(), value.end(), [](char c) { return c > 0x20 && c < 0x7f && c != '"' && c != '\''; }))
                    logo = std::wstring(value.begin(), value.end());
            }
        }
        return version ? logo : std::nullopt;
    }

    std::wstring LogoData(std::string_view svg)
    {
        if (svg.empty() || svg.size() > MaxLogo) return {};
        auto start = Lower(svg.substr(0, std::min<size_t>(svg.size(), 2048)));
        if (start.find("<svg") == std::string::npos) return {};
        auto encoded = Mime::EncodeBase64(svg);
        std::wstring out = SvgPrefix;
        for (char c : encoded)
            if (c != '\r' && c != '\n') out.push_back(static_cast<wchar_t>(c));
        return out;
    }

    std::wstring LogoScript(std::wstring_view logo)
    {
        if (!logo.starts_with(SvgPrefix)) return {};
        for (wchar_t c : logo.substr(std::size(SvgPrefix) - 1))
            if (!(iswalnum(c) && c < 0x80) && c != L'+' && c != L'/' && c != L'=') return {};
        return L"(() => { const a = document.getElementById('kp-avatar'); if (!a) return; "
               L"const i = document.createElement('img'); i.id = 'kp-avatar'; i.className = 'kp-avatar'; i.alt = ''; "
               L"i.src = '" + std::wstring(logo) + L"'; a.replaceWith(i); })()";
    }
}
