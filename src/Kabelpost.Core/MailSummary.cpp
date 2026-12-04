#include "pch.h"
#include "MailSummary.h"

namespace Kabelpost::Core
{
    namespace
    {
        std::wstring ReadString(Json::Value const& object, wchar_t const* name)
        {
            auto value = object.Find(name);
            return value ? value->AsString().value_or(L"") : L"";
        }

        int ReadInt(Json::Value const& object, wchar_t const* name)
        {
            auto value = object.Find(name);
            return value ? value->AsInt().value_or(0) : 0;
        }

        long long ReadTime(Json::Value const& object, wchar_t const* name)
        {
            auto value = object.Find(name);
            auto number = value ? value->AsNumber() : std::nullopt;
            return number ? static_cast<long long>(*number) : 0;
        }

        bool ReadBool(Json::Value const& object, wchar_t const* name)
        {
            auto value = object.Find(name);
            return value && value->AsBool().value_or(false);
        }

        Json::Value const* FindArray(Json::Value const& object, wchar_t const* name)
        {
            auto value = object.Find(name);
            return value && value->GetKind() == Json::Value::Kind::Array ? value : nullptr;
        }
    }

    int IdentitySummary::Unread() const
    {
        if (UnreadTotal >= 0) return UnreadTotal;
        int total = 0;
        for (auto const& folder : Folders)
            total += folder.Unread;
        return total;
    }

    std::vector<MessageSummary> MailSummary::LatestFor(std::set<std::wstring> const& hidden, size_t count) const
    {
        std::vector<MessageSummary> result;
        for (auto const& message : Latest)
        {
            if (result.size() == count) break;
            if (!hidden.contains(message.Identity))
                result.push_back(message);
        }
        return result;
    }

    std::vector<size_t> MailSummary::InOrder(std::vector<std::wstring> const& order) const
    {
        std::vector<size_t> indexes;
        std::vector<bool> placed(Identities.size(), false);
        for (auto const& address : order)
            for (size_t i = 0; i < Identities.size(); ++i)
                if (!placed[i] && Identities[i].Address == address)
                {
                    indexes.push_back(i);
                    placed[i] = true;
                    break;
                }
        for (size_t i = 0; i < Identities.size(); ++i)
            if (!placed[i]) indexes.push_back(i);
        return indexes;
    }

    bool MailSummary::HasNewSince(long long lastSeen, std::set<std::wstring> const& hidden) const
    {
        return std::any_of(Latest.begin(), Latest.end(), [&](MessageSummary const& m)
        {
            return m.Received > lastSeen && !hidden.contains(m.Identity);
        });
    }

    MailSummary MailSummary::FromJson(Json::Value const& value)
    {
        MailSummary summary;
        if (value.GetKind() != Json::Value::Kind::Object) return summary;
        summary.Flagged = ReadInt(value, L"flagged");

        if (auto identities = FindArray(value, L"identities"))
        {
            for (auto const& item : identities->Items())
            {
                IdentitySummary identity;
                identity.Address = ReadString(item, L"address");
                if (identity.Address.empty()) continue;

                identity.DisplayName = ReadString(item, L"name");
                identity.Kind = ReadString(item, L"kind") == L"forwarded" ? IdentityKind::Forwarded
                                                                          : IdentityKind::Primary;
                identity.Via = ReadString(item, L"via");
                if (item.Find(L"unreadTotal"))
                    identity.UnreadTotal = ReadInt(item, L"unreadTotal");

                if (auto folders = FindArray(item, L"folders"))
                    for (auto const& f : folders->Items())
                        identity.Folders.push_back({ ReadString(f, L"key"), ReadString(f, L"name"),
                                                     ReadInt(f, L"unread"), ReadString(f, L"parent"),
                                                     ReadInt(f, L"total") });

                summary.Identities.push_back(std::move(identity));
            }
        }

        if (auto latest = FindArray(value, L"latest"))
            for (auto const& m : latest->Items())
            {
                MessageSummary message{ ReadString(m, L"identity"), ReadString(m, L"from"),
                                        ReadString(m, L"subject"), ReadTime(m, L"received"),
                                        ReadBool(m, L"unread"), static_cast<int64_t>(ReadTime(m, L"id")),
                                        ReadString(m, L"address"), Json::ToUtf8(ReadString(m, L"brand")) };
                message.Preview = ReadString(m, L"preview");
                message.To = ReadString(m, L"to");
                message.Flagged = ReadBool(m, L"flagged");
                message.HasAttachments = ReadBool(m, L"attachments");
                message.Size = static_cast<uint64_t>(ReadTime(m, L"size"));
                summary.Latest.push_back(std::move(message));
            }

        return summary;
    }

    Json::Value MailSummary::ToJson() const
    {
        auto identities = Json::Value::MakeArray();
        for (auto const& identity : Identities)
        {
            auto folders = Json::Value::MakeArray();
            for (auto const& folder : identity.Folders)
            {
                auto f = Json::Value::MakeObject();
                f.Set(L"key", folder.Key);
                f.Set(L"name", folder.Name);
                f.Set(L"unread", folder.Unread);
                if (!folder.Parent.empty()) f.Set(L"parent", folder.Parent);
                if (folder.Total) f.Set(L"total", folder.Total);
                folders.Append(std::move(f));
            }

            auto item = Json::Value::MakeObject();
            item.Set(L"address", identity.Address);
            item.Set(L"name", identity.DisplayName);
            item.Set(L"kind", identity.Kind == IdentityKind::Forwarded ? L"forwarded" : L"primary");
            if (!identity.Via.empty()) item.Set(L"via", identity.Via);
            if (identity.UnreadTotal >= 0) item.Set(L"unreadTotal", identity.UnreadTotal);
            item.Set(L"folders", std::move(folders));
            identities.Append(std::move(item));
        }

        auto latest = Json::Value::MakeArray();
        for (auto const& message : Latest)
        {
            auto m = Json::Value::MakeObject();
            m.Set(L"identity", message.Identity);
            m.Set(L"from", message.From);
            m.Set(L"subject", message.Subject);
            m.Set(L"received", static_cast<double>(message.Received));
            m.Set(L"unread", message.Unread);
            if (message.Id) m.Set(L"id", static_cast<double>(message.Id));
            if (!message.FromAddress.empty()) m.Set(L"address", message.FromAddress);
            if (!message.Brand.empty()) m.Set(L"brand", Json::FromUtf8(message.Brand));
            if (!message.Preview.empty()) m.Set(L"preview", message.Preview);
            if (!message.To.empty()) m.Set(L"to", message.To);
            if (message.Flagged) m.Set(L"flagged", true);
            if (message.HasAttachments) m.Set(L"attachments", true);
            if (message.Size) m.Set(L"size", static_cast<double>(message.Size));
            latest.Append(std::move(m));
        }

        auto root = Json::Value::MakeObject();
        root.Set(L"identities", std::move(identities));
        root.Set(L"flagged", Flagged);
        root.Set(L"latest", std::move(latest));
        return root;
    }

    MailSummary MailSummary::Simulated(int accounts, long long now)
    {
        // example.* domains only (RFC 2606): nothing here can be a real
        // person's address.
        static constexpr wchar_t const* Addresses[] = {
            L"alex@example.com", L"alex.berg@example.org", L"a.berg@example.net", L"alex@example.se",
        };
        static constexpr wchar_t const* Senders[] = {
            L"Anna Lind", L"GitHub", L"Kommunen", L"Erik Ström", L"Cloudflare", L"Bokklubben",
        };
        static constexpr wchar_t const* Subjects[] = {
            L"Re: Styrelsemöte på torsdag", L"[kabelpost] New issue opened", L"Påminnelse: sophämtning",
            L"Bilder från helgen", L"Your domain renews in 30 days", L"Månadens bok",
        };

        MailSummary summary;
        accounts = std::clamp(accounts, 0, static_cast<int>(std::size(Addresses)));

        for (int i = 0; i < accounts; ++i)
        {
            IdentitySummary identity;
            identity.Address = Addresses[i];
            identity.DisplayName = L"Alex Berg";
            identity.Folders = { { L"inbox", L"", 3 - i % 3 }, { L"sent", L"", 0 }, { L"drafts", L"", 0 },
                                 { L"archive", L"", 0 } };
            summary.Identities.push_back(identity);

            // The second account has an address forwarded into it, as a
            // domain's mail routed to a personal mailbox is.
            if (i == 1)
            {
                IdentitySummary forwarded;
                forwarded.Address = L"shop@example.se";
                forwarded.Kind = IdentityKind::Forwarded;
                forwarded.Via = Addresses[i];
                forwarded.Folders = { { L"inbox", L"", 1 }, { L"sent", L"", 0 } };
                summary.Identities.push_back(forwarded);
            }
        }

        if (summary.Identities.empty()) return summary;

        for (int i = 0; i < 6; ++i)
        {
            auto const& identity = summary.Identities[i % summary.Identities.size()];
            summary.Latest.push_back({ identity.Address, Senders[i], Subjects[i], now - 60LL * (7 + 45 * i * i),
                                       i < 3 });
        }

        return summary;
    }
}
