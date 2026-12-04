#include "pch.h"
#include "Providers/Autoconfig.h"
#include "Json.h"

namespace Kabelpost::Core::Providers
{
    namespace
    {
        std::string Lower(std::string_view s)
        {
            std::string out(s);
            for (auto& c : out) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
            return out;
        }

        std::string Trim(std::string_view s)
        {
            while (!s.empty() && isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
            while (!s.empty() && isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
            return std::string(s);
        }

        /// The text of the first <tag>...</tag> inside block, entities
        /// decoded; empty if absent. Autoconfig files are simple enough that
        /// this is all the XML reading they need.
        std::string Element(std::string_view block, std::string const& tag)
        {
            auto open = block.find("<" + tag);
            if (open == std::string_view::npos) return {};
            auto start = block.find('>', open);
            if (start == std::string_view::npos || block[start - 1] == '/') return {};
            auto close = block.find("</" + tag, start);
            if (close == std::string_view::npos) return {};
            auto text = Trim(block.substr(start + 1, close - start - 1));

            static const std::pair<char const*, char const*> Entities[] = {
                { "&amp;", "&" }, { "&lt;", "<" }, { "&gt;", ">" }, { "&quot;", "\"" }, { "&apos;", "'" } };
            for (auto const& [entity, plain] : Entities)
                for (size_t at = text.find(entity); at != std::string::npos; at = text.find(entity, at + 1))
                    text.replace(at, strlen(entity), plain);
            return text;
        }

        /// %EMAILADDRESS%, %EMAILLOCALPART% and %EMAILDOMAIN% filled in.
        std::string Expand(std::string text, std::string const& address)
        {
            auto at = address.rfind('@');
            std::string local = at == std::string::npos ? address : address.substr(0, at);
            std::string domain = at == std::string::npos ? std::string() : address.substr(at + 1);
            static const char* Names[] = { "%EMAILADDRESS%", "%EMAILLOCALPART%", "%EMAILDOMAIN%" };
            std::string const* Values[] = { &address, &local, &domain };
            for (int i = 0; i < 3; ++i)
                for (size_t p = text.find(Names[i]); p != std::string::npos; p = text.find(Names[i], p + Values[i]->size()))
                    text.replace(p, strlen(Names[i]), *Values[i]);
            return text;
        }

        /// The first <tag type="kind">...</tag> block, or empty.
        std::string_view Block(std::string_view xml, std::string const& tag, std::string const& kind)
        {
            size_t from = 0;
            for (;;)
            {
                auto open = xml.find("<" + tag, from);
                if (open == std::string_view::npos) return {};
                auto headerEnd = xml.find('>', open);
                auto close = xml.find("</" + tag, open);
                if (headerEnd == std::string_view::npos || close == std::string_view::npos) return {};
                auto header = Lower(xml.substr(open, headerEnd - open));
                if (header.find("type=\"" + kind + "\"") != std::string::npos ||
                    header.find("type='" + kind + "'") != std::string::npos)
                    return xml.substr(headerEnd + 1, close - headerEnd - 1);
                from = close + 1;
            }
        }
    }

    std::optional<Provider> ParseAutoconfig(std::string_view xml, std::wstring_view address)
    {
        auto imap = Block(xml, "incomingServer", "imap");
        if (imap.empty()) return std::nullopt;

        auto addressUtf8 = Json::ToUtf8(address);
        Provider provider;
        auto name = Element(xml, "displayName");
        provider.Name = Json::FromUtf8(name.empty() ? Element(xml, "displayShortName") : name);

        provider.ImapHost = Lower(Expand(Element(imap, "hostname"), addressUtf8));
        if (provider.ImapHost.empty()) return std::nullopt;
        provider.ImapPort = std::atoi(Element(imap, "port").c_str());
        auto socket = Lower(Element(imap, "socketType"));
        // Plain IMAP is not offered: Kabelpost never sends a password in the
        // clear (DESIGN.md section 14).
        if (socket == "plain") return std::nullopt;
        provider.ImapSecurity = socket == "starttls" ? "starttls" : "tls";
        if (provider.ImapPort <= 0) provider.ImapPort = provider.ImapSecurity == "starttls" ? 143 : 993;
        provider.UserName = Expand(Element(imap, "username"), addressUtf8);
        if (provider.UserName.empty()) provider.UserName = addressUtf8;

        auto auth = Lower(Element(imap, "authentication"));
        provider.Auth = auth == "oauth2" ? "oauth" : "password";

        auto smtp = Block(xml, "outgoingServer", "smtp");
        if (!smtp.empty())
        {
            provider.SmtpHost = Lower(Expand(Element(smtp, "hostname"), addressUtf8));
            provider.SmtpPort = std::atoi(Element(smtp, "port").c_str());
            auto smtpSocket = Lower(Element(smtp, "socketType"));
            provider.SmtpSecurity = smtpSocket == "starttls" ? "starttls" : "tls";
            if (provider.SmtpPort <= 0) provider.SmtpPort = provider.SmtpSecurity == "starttls" ? 587 : 465;
        }
        return provider;
    }

    std::wstring BaseDomain(std::wstring_view host)
    {
        std::wstring h(host);
        while (!h.empty() && h.back() == L'.') h.pop_back();
        for (auto& c : h) c = static_cast<wchar_t>(towlower(c));

        // The last two labels - three where the second-last is a common
        // second-level suffix ("example.co.uk").
        std::vector<std::wstring> labels;
        for (size_t start = 0;;)
        {
            auto dot = h.find(L'.', start);
            labels.push_back(h.substr(start, dot - start));
            if (dot == std::wstring::npos) break;
            start = dot + 1;
        }
        if (labels.size() <= 2) return h;
        static const wchar_t* SecondLevel[] = { L"co", L"com", L"org", L"net", L"ac", L"gov", L"edu" };
        size_t keep = 2;
        for (auto s : SecondLevel)
            if (labels[labels.size() - 2] == s && labels.back().size() == 2) keep = 3;
        std::wstring base;
        for (size_t i = labels.size() - keep; i < labels.size(); ++i)
            base += (base.empty() ? L"" : L".") + labels[i];
        return base;
    }

    std::optional<Provider> FromMailExchanger(std::wstring_view mxHost)
    {
        auto base = BaseDomain(mxHost);
        std::wstring host(mxHost);
        for (auto& c : host) c = static_cast<wchar_t>(towlower(c));

        if (base == L"google.com" || base == L"googlemail.com")
            return Provider{ L"Google Workspace", "imap.gmail.com", 993, "tls", "smtp.gmail.com", 465, "tls", "app-password",
                             L"Turn on 2-Step Verification for the Google account, then create an app password at myaccount.google.com/apppasswords.",
                             "", true, "google" };
        if (host.ends_with(L".mail.protection.outlook.com") || base == L"outlook.com")
            return Provider{ L"Microsoft 365", "outlook.office365.com", 993, "tls", "smtp.office365.com", 587, "starttls",
                             "microsoft", L"", "", true };
        return std::nullopt;
    }

    Provider Guess(std::wstring_view address)
    {
        auto domain = Json::ToUtf8(DomainOf(address));
        Provider provider;
        provider.ImapHost = "imap." + domain;
        provider.SmtpHost = "smtp." + domain;
        provider.SmtpPort = 587;
        provider.SmtpSecurity = "starttls";
        provider.UserName = Json::ToUtf8(address);
        return provider;
    }
}
