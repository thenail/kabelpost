#include "pch.h"
#include "Mime/Draft.h"
#include "Store/MailStore.h"

namespace Kabelpost::Core::Drafts
{
    namespace
    {
        std::wstring Text(Json::Value const& value, wchar_t const* name)
        {
            auto v = value.Find(name);
            return v ? v->AsString().value_or(L"") : L"";
        }

        /// The addresses typed, and those among them that are not addresses.
        std::vector<Mime::Address> Addresses(std::wstring const& typed, std::vector<std::wstring>& invalid)
        {
            auto parsed = Mime::ParseTypedAddresses(typed);
            std::vector<Mime::Address> valid;
            for (auto& a : parsed)
            {
                if (Mime::IsValidAddress(a.Address)) valid.push_back(std::move(a));
                else invalid.push_back(a.Address);
            }
            return valid;
        }
    }

    Json::Value Content::ToJson() const
    {
        auto v = Json::Value::MakeObject();
        v.Set(L"to", To);
        v.Set(L"cc", Cc);
        v.Set(L"bcc", Bcc);
        v.Set(L"subject", Subject);
        v.Set(L"html", Html);
        v.Set(L"inReplyTo", Json::FromUtf8(InReplyTo));
        v.Set(L"references", Json::FromUtf8(References));
        v.Set(L"answers", static_cast<double>(Answers));
        if (!Identity.empty()) v.Set(L"identity", Identity);
        auto list = Json::Value::MakeArray();
        for (auto const& a : Attachments)
        {
            auto item = Json::Value::MakeObject();
            item.Set(L"path", a.Path);
            item.Set(L"name", a.Name);
            list.Append(std::move(item));
        }
        v.Set(L"attachments", std::move(list));
        return v;
    }

    Content Content::FromJson(Json::Value const& v)
    {
        Content c;
        c.To = Text(v, L"to");
        c.Cc = Text(v, L"cc");
        c.Bcc = Text(v, L"bcc");
        c.Subject = Text(v, L"subject");
        c.Html = Text(v, L"html");
        c.InReplyTo = Json::ToUtf8(Text(v, L"inReplyTo"));
        c.References = Json::ToUtf8(Text(v, L"references"));
        c.Identity = Text(v, L"identity");
        if (auto answers = v.Find(L"answers")) c.Answers = static_cast<int64_t>(answers->AsNumber().value_or(0));
        if (auto list = v.Find(L"attachments"))
            for (auto const& item : list->Items())
                c.Attachments.push_back({ Text(item, L"path"), Text(item, L"name") });
        return c;
    }

    std::string Content::ToText() const
    {
        return Json::ToUtf8(Json::Write(ToJson()));
    }

    Content Content::FromText(std::string const& utf8)
    {
        auto parsed = Json::Parse(Json::FromUtf8(utf8));
        return parsed ? FromJson(*parsed) : Content{};
    }

    std::wstring ParagraphsAsWritten(std::wstring html)
    {
        // Each <p> or <p ...> - not <pre>, <param> - without a style of its
        // own gets one.
        for (size_t at = 0; (at = html.find(L'<', at)) != std::wstring::npos; ++at)
        {
            if (at + 2 >= html.size() || towlower(html[at + 1]) != L'p') continue;
            wchar_t next = html[at + 2];
            if (next != L'>' && !iswspace(next)) continue;
            auto close = html.find(L'>', at);
            if (close == std::wstring::npos) break;
            std::wstring tag = html.substr(at, close - at);
            for (auto& c : tag) c = static_cast<wchar_t>(towlower(c));
            if (tag.find(L"style=") != std::wstring::npos) continue;
            html.insert(at + 2, L" style=\"margin:0\"");
        }
        return html;
    }

    std::wstring Content::Preview(size_t maxLength) const
    {
        std::wstring preview;
        for (wchar_t c : Mime::HtmlToPlainText(Html))
        {
            if (preview.size() >= maxLength) break;
            bool space = c == L' ' || c == L'\n' || c == L'\r' || c == L'\t' || c == 0xA0;
            if (space && (preview.empty() || preview.back() == L' ')) continue;
            preview.push_back(space ? L' ' : c);
        }
        while (!preview.empty() && preview.back() == L' ') preview.pop_back();
        return preview;
    }

    bool Content::Empty() const
    {
        auto blank = [](std::wstring const& s) { return s.find_first_not_of(L" \t\r\n") == std::wstring::npos; };
        // The editor leaves a bare paragraph behind when emptied.
        auto text = Mime::HtmlToPlainText(Html);
        return blank(To) && blank(Cc) && blank(Bcc) && blank(Subject) && blank(text) && Attachments.empty() &&
               Html.find(L"<img") == std::wstring::npos;
    }

    std::wstring FilesRoot()
    {
        auto store = Store::MailStore::DefaultPath();
        return store.substr(0, store.find_last_of(L'\\')) + L"\\Drafts";
    }

    void RemoveFiles(Content const& content)
    {
        auto root = FilesRoot() + L"\\";
        std::set<std::wstring> folders;
        for (auto const& a : content.Attachments)
        {
            // Only what Kabelpost put there itself.
            if (_wcsnicmp(a.Path.c_str(), root.c_str(), root.size()) != 0 || a.Path.find(L"..") != std::wstring::npos)
                continue;
            DeleteFileW(a.Path.c_str());
            folders.insert(a.Path.substr(0, a.Path.find_last_of(L'\\')));
        }
        for (auto const& folder : folders) RemoveDirectoryW(folder.c_str()); // only if empty
    }

    Built Build(Content const& content, Mime::Address const& from, std::string const& messageId,
                std::function<std::optional<std::string>(std::wstring const&)> const& readFile)
    {
        Built built;
        auto& m = built.Message;
        m.From = from;
        m.To = Addresses(content.To, built.Invalid);
        m.Cc = Addresses(content.Cc, built.Invalid);
        m.Bcc = Addresses(content.Bcc, built.Invalid);
        m.Subject = content.Subject;
        m.Html = ParagraphsAsWritten(content.Html);
        m.InReplyTo = content.InReplyTo;
        m.References = content.References;
        m.MessageId = messageId;
        m.Date = static_cast<long long>(time(nullptr));

        TIME_ZONE_INFORMATION zone{};
        auto which = GetTimeZoneInformation(&zone);
        long bias = zone.Bias + (which == TIME_ZONE_ID_DAYLIGHT ? zone.DaylightBias : which == TIME_ZONE_ID_STANDARD ? zone.StandardBias : 0);
        m.UtcOffsetMinutes = -static_cast<int>(bias);

        for (auto const& a : content.Attachments)
        {
            auto bytes = readFile ? readFile(a.Path) : std::nullopt;
            if (!bytes)
            {
                built.Missing.push_back(a.Name);
                continue;
            }
            m.Attachments.push_back({ a.Name, "", std::move(*bytes) });
        }
        return built;
    }
}
