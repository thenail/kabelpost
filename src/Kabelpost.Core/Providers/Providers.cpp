#include "pch.h"
#include "Providers/Providers.h"
#include "Json.h"

namespace Kabelpost::Core::Providers
{
    namespace
    {
        struct Entry
        {
            std::vector<std::wstring> Domains;
            Provider Settings;
        };

        std::vector<Entry>& Table()
        {
            static std::vector<Entry> table;
            return table;
        }

        std::string Text(Json::Value const* object, wchar_t const* name, std::string const& fallback = {})
        {
            auto value = object ? object->Find(name) : nullptr;
            auto text = value ? value->AsString() : std::nullopt;
            return text ? Json::ToUtf8(*text) : fallback;
        }

        int Number(Json::Value const* object, wchar_t const* name, int fallback)
        {
            auto value = object ? object->Find(name) : nullptr;
            auto number = value ? value->AsInt() : std::nullopt;
            return number.value_or(fallback);
        }
    }

    bool LoadTable(std::string_view json)
    {
        auto root = Json::Parse(Json::FromUtf8(json));
        auto list = root ? root->Find(L"providers") : nullptr;
        if (!list || list->GetKind() != Json::Value::Kind::Array) return false;

        std::vector<Entry> table;
        for (auto const& item : list->Items())
        {
            Entry entry;
            if (auto domains = item.Find(L"domains"))
                for (auto const& d : domains->Items())
                    if (auto text = d.AsString()) entry.Domains.push_back(*text);

            auto& p = entry.Settings;
            p.Name = Json::FromUtf8(Text(&item, L"name"));
            auto imap = item.Find(L"imap");
            p.ImapHost = Text(imap, L"host");
            p.ImapPort = Number(imap, L"port", 993);
            p.ImapSecurity = Text(imap, L"security", "tls");
            auto smtp = item.Find(L"smtp");
            p.SmtpHost = Text(smtp, L"host");
            p.SmtpPort = Number(smtp, L"port", 465);
            p.SmtpSecurity = Text(smtp, L"security", "tls");
            p.Auth = Text(&item, L"auth", "password");
            p.SignIn = Text(&item, L"signIn");
            p.Note = Json::FromUtf8(Text(&item, L"note"));
            if (auto saves = item.Find(L"savesSent")) p.SavesSent = saves->AsBool().value_or(false);

            if (!entry.Domains.empty() && !p.ImapHost.empty())
                table.push_back(std::move(entry));
        }
        Table() = std::move(table);
        return true;
    }

    bool LoadTableFile(std::wstring const& path)
    {
        HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER size{};
        std::string bytes;
        if (GetFileSizeEx(file, &size) && size.QuadPart < 4 * 1024 * 1024)
        {
            bytes.resize(static_cast<size_t>(size.QuadPart));
            DWORD read = 0;
            if (!ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr)) bytes.clear();
            bytes.resize(read);
        }
        CloseHandle(file);
        return !bytes.empty() && LoadTable(bytes);
    }

    std::wstring DomainOf(std::wstring_view address)
    {
        auto at = address.rfind(L'@');
        std::wstring domain(at == std::wstring_view::npos ? std::wstring_view{} : address.substr(at + 1));
        for (auto& c : domain) c = static_cast<wchar_t>(towlower(c));
        return domain;
    }

    std::optional<Provider> Find(std::wstring_view address)
    {
        auto domain = DomainOf(address);
        if (domain.empty()) return std::nullopt;
        for (auto const& entry : Table())
            for (auto const& d : entry.Domains)
                if (d == domain) return entry.Settings;
        return std::nullopt;
    }
}
