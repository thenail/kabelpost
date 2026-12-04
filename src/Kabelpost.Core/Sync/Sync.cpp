#include "pch.h"
#include "Sync/Sync.h"
#include "Identities/Identities.h"
#include "Render/Bimi.h"

namespace Kabelpost::Core::Sync
{
    namespace
    {
        std::wstring JoinAddresses(std::vector<Mime::Address> const& addresses)
        {
            std::wstring text;
            for (auto const& a : addresses)
            {
                if (!text.empty()) text += L", ";
                text += a.Name.empty() ? a.Address : a.Name;
            }
            return text;
        }

        std::wstring CollapseWhitespace(std::wstring_view text, size_t maxLength)
        {
            std::wstring out;
            bool space = false;
            for (wchar_t c : text)
            {
                if (iswspace(c) || c == 0xA0)
                {
                    space = !out.empty();
                    continue;
                }
                if (space) out.push_back(L' ');
                space = false;
                out.push_back(c);
                if (out.size() >= maxLength) break;
            }
            return out;
        }

        bool StartsWithNoCase(std::wstring_view text, size_t at, std::wstring_view word)
        {
            if (at + word.size() > text.size()) return false;
            return _wcsnicmp(text.data() + at, word.data(), word.size()) == 0;
        }

        std::wstring DecodeEntity(std::wstring_view entity)
        {
            static const std::pair<wchar_t const*, wchar_t const*> Named[] = {
                { L"nbsp", L" " }, { L"amp", L"&" }, { L"lt", L"<" }, { L"gt", L">" }, { L"quot", L"\"" },
                { L"apos", L"'" }, { L"auml", L"ä" }, { L"aring", L"å" }, { L"ouml", L"ö" }, { L"Auml", L"Ä" },
                { L"Aring", L"Å" }, { L"Ouml", L"Ö" }, { L"eacute", L"é" }, { L"uuml", L"ü" }, { L"hellip", L"…" },
                { L"ndash", L"–" }, { L"mdash", L"—" }, { L"rsquo", L"’" }, { L"lsquo", L"‘" }, { L"rdquo", L"”" },
                { L"ldquo", L"“" }, { L"euro", L"€" }, { L"copy", L"©" }, { L"zwnj", L"" }, { L"shy", L"" } };

            if (!entity.empty() && entity[0] == L'#')
            {
                bool hex = entity.size() > 1 && (entity[1] == L'x' || entity[1] == L'X');
                unsigned long code = std::wcstoul(std::wstring(entity.substr(hex ? 2 : 1)).c_str(), nullptr, hex ? 16 : 10);
                if (code == 0 || code > 0x10FFFF) return {};
                if (code < 0x10000) return std::wstring(1, static_cast<wchar_t>(code));
                code -= 0x10000;
                return { static_cast<wchar_t>(0xD800 + (code >> 10)), static_cast<wchar_t>(0xDC00 + (code & 0x3FF)) };
            }
            for (auto const& [name, value] : Named)
                if (entity == name) return value;
            return std::wstring(L"&") + std::wstring(entity) + L";";
        }
    }

    std::wstring HtmlToText(std::wstring_view html)
    {
        std::wstring out;
        size_t i = 0;
        while (i < html.size())
        {
            wchar_t c = html[i];
            if (c == L'<')
            {
                // Whole elements whose content is not text.
                bool skipped = false;
                for (auto element : { L"style", L"script", L"head", L"title" })
                {
                    std::wstring open = std::wstring(element);
                    if (StartsWithNoCase(html, i + 1, open) &&
                        (i + 1 + open.size() >= html.size() || !iswalnum(html[i + 1 + open.size()])))
                    {
                        std::wstring close = L"</" + open;
                        size_t at = i;
                        while (at < html.size() && !StartsWithNoCase(html, at, close)) ++at;
                        auto end = html.find(L'>', at);
                        i = end == std::wstring_view::npos ? html.size() : end + 1;
                        skipped = true;
                        break;
                    }
                }
                if (skipped) continue;

                if (StartsWithNoCase(html, i, L"<!--"))
                {
                    auto end = html.find(L"-->", i);
                    i = end == std::wstring_view::npos ? html.size() : end + 3;
                    continue;
                }

                auto end = html.find(L'>', i);
                if (end == std::wstring_view::npos) break;
                // Tags separate words - <td>a</td><td>b</td> - except those
                // inside a line of text: "<b>Ember</b>, smoky" stays "Ember,".
                size_t name = i + 1 + (i + 1 < html.size() && html[i + 1] == L'/' ? 1 : 0);
                bool inline_ = false;
                for (auto tag : { L"b", L"i", L"u", L"s", L"a", L"em", L"strong", L"span", L"font", L"small", L"big",
                                  L"sub", L"sup", L"mark", L"code", L"abbr" })
                {
                    std::wstring_view t{ tag };
                    if (StartsWithNoCase(html, name, t) && name + t.size() < html.size() &&
                        !iswalnum(html[name + t.size()]))
                    {
                        inline_ = true;
                        break;
                    }
                }
                if (!inline_) out.push_back(L' ');
                i = end + 1;
                continue;
            }
            if (c == L'&')
            {
                auto end = html.find(L';', i);
                if (end != std::wstring_view::npos && end - i <= 10)
                {
                    out += DecodeEntity(html.substr(i + 1, end - i - 1));
                    i = end + 1;
                    continue;
                }
            }
            out.push_back(c);
            ++i;
        }
        return CollapseWhitespace(out, std::wstring::npos);
    }

    std::wstring Preview(Mime::Message const& message, size_t maxLength)
    {
        std::wstring text;
        if (auto plain = message.TextBody())
            text = plain->Text();
        else if (auto html = message.HtmlBody())
            text = HtmlToText(html->Text());

        // Quoted earlier messages say nothing new; the reply above them does.
        std::wstring kept;
        size_t at = 0;
        while (at <= text.size())
        {
            auto end = text.find(L'\n', at);
            if (end == std::wstring::npos) end = text.size();
            auto line = std::wstring_view(text).substr(at, end - at);
            size_t first = line.find_first_not_of(L" \t");
            if (first == std::wstring_view::npos || line[first] != L'>')
            {
                kept += line;
                kept += L' ';
            }
            at = end + 1;
            if (kept.size() > maxLength * 2) break;
        }
        return CollapseWhitespace(kept, maxLength);
    }

    std::wstring SearchText(Mime::Message const& message)
    {
        // Enough of any message to find it by; a newsletter's tail adds
        // nothing but index.
        constexpr size_t MaxText = 64 * 1024;
        std::wstring text;
        if (auto plain = message.TextBody())
            text = plain->Text();
        else if (auto html = message.HtmlBody())
            text = HtmlToText(html->Text());
        if (text.size() > MaxText) text.resize(MaxText);
        return text;
    }

    std::wstring AttachmentNames(Mime::Message const& message)
    {
        std::wstring names;
        for (auto const* part : message.Attachments())
        {
            auto name = part->FileName();
            if (name.empty()) continue;
            if (!names.empty()) names += L' ';
            names += name;
        }
        return names;
    }

    int IndexBacklog(Store::MailStore& store, int batch)
    {
        auto bodies = store.UnindexedBodies(batch);
        for (auto const& body : bodies)
        {
            auto parsed = Mime::Parse(body.Raw);
            store.IndexBody(body.MessageId, SearchText(parsed), AttachmentNames(parsed));
        }
        return static_cast<int>(bodies.size());
    }

    Store::MessageRecord FromHeaders(Imap::FetchedMessage const& fetched)
    {
        auto headers = Mime::Parse(fetched.Content);

        Store::MessageRecord record;
        record.Uid = fetched.Uid;
        record.Seen = fetched.HasFlag("\\Seen");
        record.Flagged = fetched.HasFlag("\\Flagged");
        record.Answered = fetched.HasFlag("\\Answered");
        record.Size = fetched.Size;
        // Without a Date header (imported mail, some notices), when the
        // server got it.
        record.Date = headers.Date().value_or(fetched.InternalDate);
        record.Received = fetched.InternalDate ? fetched.InternalDate : record.Date;

        auto from = headers.From();
        if (!from.empty())
        {
            record.FromName = from[0].Name;
            record.FromAddress = from[0].Address;
        }
        record.To = JoinAddresses(headers.To());
        record.Subject = headers.Subject();
        record.MessageId = headers.MessageId();
        // What it answers: the first id In-Reply-To names, brackets off.
        if (auto answers = headers.Root.Find("in-reply-to"))
        {
            auto open = answers->find('<');
            auto close = open == std::string::npos ? std::string::npos : answers->find('>', open);
            if (open != std::string::npos && close != std::string::npos)
                record.InReplyTo = answers->substr(open + 1, close - open - 1);
        }
        record.Addresses = Identities::AddressesOf(headers);
        record.List = Identities::IsList(headers);
        record.Addressed = true;
        record.Brand = Render::Bimi::VerifiedDomain(headers.Root.Headers, record.FromAddress).value_or("");

        // Until the whole message is here, mixed content is the best guess
        // at attachments.
        record.HasAttachments = headers.Root.ContentType == "multipart/mixed";
        return record;
    }

    std::string ServerCriteria(Search::Query const& query, long long keepSince)
    {
        std::string criteria;
        auto add = [&](std::string const& c) { criteria += (criteria.empty() ? "" : " ") + c; };
        auto text = [](std::wstring const& w) { return Imap::Quote(Json::ToUtf8(w)); };

        for (auto const& w : query.Words) add("TEXT " + text(w));
        for (auto const& w : query.From) add("FROM " + text(w));
        for (auto const& w : query.To) add("TO " + text(w));
        for (auto const& w : query.Subject) add("SUBJECT " + text(w));
        if (query.Unread) add(*query.Unread ? "UNSEEN" : "SEEN");
        if (query.Flagged) add("FLAGGED");
        if (query.After) add("SINCE " + Imap::ImapDate(*query.After));

        // Only what is not kept here - the store has the rest already.
        long long before = keepSince;
        if (query.Before && *query.Before < before) before = *query.Before;
        add("BEFORE " + Imap::ImapDate(before));
        return criteria;
    }

    int SearchServer(Imap::Session& session, Store::MailStore& store, int64_t accountId, Search::Query const& query,
                     long long keepSince, int perFolder)
    {
        if (keepSince <= 0 || query.Empty()) return 0;
        auto criteria = ServerCriteria(query, keepSince);
        bool utf8 = std::any_of(criteria.begin(), criteria.end(), [](char c) { return static_cast<unsigned char>(c) > 0x7F; });

        // Kept a day, so the result can be read, then let go again.
        long long keepUntil = static_cast<long long>(time(nullptr)) + 86400;

        int found = 0;
        for (auto const& folder : store.Folders(accountId))
        {
            if (!folder.Selectable || folder.Role == "all" || folder.Role == "flagged") continue;
            if (!query.In.empty() && folder.Role != query.In) continue;

            session.Select(folder.RawName);
            auto uids = session.SearchUids(criteria, utf8);
            if (uids.empty()) continue;
            if (uids.size() > static_cast<size_t>(perFolder))
                uids.erase(uids.begin(), uids.end() - perFolder);

            std::vector<Store::MessageRecord> records;
            for (auto const& m : session.FetchHeaders(Imap::UidSet(uids), true))
            {
                if (m.Uid == 0) continue;
                auto record = FromHeaders(m);
                record.KeepUntil = keepUntil;
                records.push_back(std::move(record));
            }
            store.AddMessages(folder.Id, records);
            found += static_cast<int>(records.size());
        }
        return found;
    }

    int CollectAddresses(Imap::Session& session, Store::MailStore& store, Store::FolderRecord const& folder, int batch)
    {
        if (batch <= 0) return 0;
        auto pending = store.Unaddressed(folder.Id, batch);
        if (pending.empty()) return 0;

        std::map<uint32_t, int64_t> byUid;
        for (auto const& m : pending)
        {
            std::optional<std::string> raw;
            if (m.HasBody) raw = store.Body(m.Id);
            if (raw)
            {
                auto headers = Identities::HeadersOf(*raw);
                store.SetAddresses(m.Id, Identities::AddressesOf(headers), Identities::IsList(headers));
            }
            else
            {
                byUid[m.Uid] = m.Id;
            }
        }
        if (!byUid.empty())
        {
            std::vector<uint32_t> uids;
            for (auto const& [uid, id] : byUid) uids.push_back(uid);
            for (auto const& fetched : session.FetchHeaders(Imap::UidSet(uids), true))
            {
                auto found = byUid.find(fetched.Uid);
                if (found == byUid.end()) continue;
                auto headers = Mime::Parse(fetched.Content);
                store.SetAddresses(found->second, Identities::AddressesOf(headers), Identities::IsList(headers));
                byUid.erase(found);
            }
            // Gone from the server meanwhile: nothing to collect, and not
            // to be asked for again.
            for (auto const& [uid, id] : byUid) store.SetAddresses(id, {}, false);
        }
        return static_cast<int>(pending.size());
    }

    int CollectBrands(Imap::Session& session, Store::MailStore& store, Store::FolderRecord const& folder, int batch)
    {
        if (batch <= 0) return 0;
        auto pending = store.Unbranded(folder.Id, batch);
        if (pending.empty()) return 0;

        std::map<uint32_t, Store::MessageRecord const*> byUid;
        for (auto const& m : pending)
        {
            std::optional<std::string> raw;
            if (m.HasBody) raw = store.Body(m.Id);
            if (raw)
                store.SetBrand(m.Id, Render::Bimi::VerifiedDomain(Identities::HeadersOf(*raw).Root.Headers, m.FromAddress)
                                         .value_or(""));
            else if (m.Uid != 0)
                byUid[m.Uid] = &m;
            else
                store.SetBrand(m.Id, "");
        }
        if (!byUid.empty())
        {
            std::vector<uint32_t> uids;
            for (auto const& [uid, m] : byUid) uids.push_back(uid);
            for (auto const& fetched : session.FetchHeaderFields(Imap::UidSet(uids), "FROM AUTHENTICATION-RESULTS"))
            {
                auto found = byUid.find(fetched.Uid);
                if (found == byUid.end()) continue;
                auto headers = Mime::Parse(fetched.Content);
                store.SetBrand(found->second->Id,
                               Render::Bimi::VerifiedDomain(headers.Root.Headers, found->second->FromAddress).value_or(""));
                byUid.erase(found);
            }
            // Gone from the server meanwhile: none, and not asked for again.
            for (auto const& [uid, m] : byUid) store.SetBrand(m->Id, "");
        }
        return static_cast<int>(pending.size());
    }

    int CheckSuggestions(Imap::Session& session, Store::MailStore& store, int64_t accountId, int limit)
    {
        if (limit <= 0) return 0;
        auto candidates = store.SuggestionsToCheck(accountId, limit);
        if (candidates.empty()) return 0;

        // Message by message: whether it came in through the address. From
        // the stored copy where there is one; the rest from the server, a
        // folder at a time.
        struct Tally
        {
            int Checked{ 0 };
            int Traced{ 0 };
        };
        std::vector<Tally> tallies(candidates.size());
        std::map<int64_t, std::map<uint32_t, std::vector<size_t>>> wanted; // folder -> uid -> candidates
        for (size_t i = 0; i < candidates.size(); ++i)
        {
            for (auto const& sample : candidates[i].Messages)
            {
                if (auto raw = store.Body(sample.Id))
                {
                    ++tallies[i].Checked;
                    tallies[i].Traced += Identities::CameThrough(Identities::HeadersOf(*raw), candidates[i].Address);
                }
                else
                {
                    wanted[sample.FolderId][sample.Uid].push_back(i);
                }
            }
        }
        for (auto const& [folderId, byUid] : wanted)
        {
            auto folder = store.Folder(folderId);
            if (!folder) continue;
            session.Select(folder->RawName);
            std::vector<uint32_t> uids;
            for (auto const& [uid, which] : byUid) uids.push_back(uid);
            for (auto const& fetched : session.FetchHeaderFields(Imap::UidSet(uids), Identities::TraceFields))
            {
                auto found = byUid.find(fetched.Uid);
                if (found == byUid.end()) continue;
                auto headers = Mime::Parse(fetched.Content);
                for (size_t i : found->second)
                {
                    ++tallies[i].Checked;
                    tallies[i].Traced += Identities::CameThrough(headers, candidates[i].Address);
                }
            }
        }
        for (size_t i = 0; i < candidates.size(); ++i)
            store.SaveSuggestionCheck(accountId, candidates[i].Address, candidates[i].Count, tallies[i].Checked, tallies[i].Traced);
        return static_cast<int>(candidates.size());
    }

    int ReadPromotions(Imap::Session& session, Store::MailStore& store, int64_t accountId)
    {
        auto folders = store.Folders(accountId);
        bool gmail = std::any_of(folders.begin(), folders.end(), [](auto const& f) { return f.Role == "all"; });
        int read = store.MarkPromotionsRead(accountId, gmail);
        if (read) ApplyOperations(session, store, accountId);
        return read;
    }

    int ReadFolder(Imap::Session& session, Store::MailStore& store, int64_t accountId, std::string const& role)
    {
        auto folders = store.Folders(accountId);
        auto folder = std::find_if(folders.begin(), folders.end(), [&](auto const& f) { return f.Role == role; });
        if (folder == folders.end()) return 0;
        bool gmail = std::any_of(folders.begin(), folders.end(), [](auto const& f) { return f.Role == "all"; });
        int read = store.MarkAllRead(folder->Id, nullptr, gmail);
        if (read) ApplyOperations(session, store, accountId);
        return read;
    }

    int ReadSpam(Imap::Session& session, Store::MailStore& store, int64_t accountId)
    {
        return ReadFolder(session, store, accountId, "junk");
    }

    int ClassifyPromotions(Imap::Session& session, Store::MailStore& store, int64_t accountId, int batch)
    {
        if (batch <= 0) return 0;
        auto folders = store.Folders(accountId);
        auto inbox = std::find_if(folders.begin(), folders.end(), [](auto const& f) { return f.Role == "inbox"; });
        if (inbox == folders.end()) return 0;
        bool gmail = std::any_of(folders.begin(), folders.end(), [](auto const& f) { return f.Role == "all"; });
        if (!gmail || !session.Has("X-GM-EXT-1")) return store.ClassifyPromotionsByHeaders(inbox->Id);

        // Gmail sorts them itself: what it puts under Promotions is one.
        auto pending = store.UnclassifiedPromotions(inbox->Id, batch);
        if (pending.empty()) return 0;
        session.Select(inbox->RawName);
        std::vector<std::pair<int64_t, bool>> verdicts;
        for (size_t at = 0; at < pending.size(); at += 1000)
        {
            std::vector<uint32_t> uids;
            for (size_t i = at; i < std::min(pending.size(), at + 1000); ++i) uids.push_back(pending[i].second);
            auto found = session.SearchUids("UID " + Imap::UidSet(uids) + " X-GM-RAW \"category:promotions\"");
            std::set<uint32_t> promo(found.begin(), found.end());
            for (size_t i = at; i < std::min(pending.size(), at + 1000); ++i)
                verdicts.emplace_back(pending[i].first, promo.contains(pending[i].second));
        }
        store.SetPromotions(verdicts);
        return static_cast<int>(verdicts.size());
    }

    bool FetchBody(Imap::Session& session, Store::MailStore& store, Store::MessageRecord const& message)
    {
        auto raw = session.FetchMessage(message.Uid);
        if (!raw) return false;

        auto parsed = Mime::Parse(*raw);
        store.SaveBody(message.Id, *raw, Preview(parsed), !parsed.Attachments().empty(), SearchText(parsed),
                       AttachmentNames(parsed));
        return true;
    }

    void CollectContacts(Store::MailStore& store, Store::FolderRecord const& folder,
                         std::vector<Imap::FetchedMessage> const& fetched)
    {
        if (fetched.empty() || folder.Role == "drafts" || folder.Role == "junk" || folder.Role == "trash") return;
        bool sent = folder.Role == "sent";
        std::vector<Store::Contact> contacts;
        for (auto const& m : fetched)
        {
            auto headers = Mime::Parse(m.Content);
            if (sent)
            {
                for (auto const& a : headers.To()) contacts.push_back({ a.Name, a.Address });
                for (auto const& a : headers.Cc()) contacts.push_back({ a.Name, a.Address });
            }
            else
            {
                auto from = headers.From();
                if (!from.empty()) contacts.push_back({ from[0].Name, from[0].Address });
            }
        }
        store.AddContacts(contacts, sent, static_cast<long long>(time(nullptr)));
    }

    int ApplyUploads(Imap::Session& session, Store::MailStore& store, int64_t accountId, std::set<int64_t>* touched)
    {
        auto uploads = store.PendingUploads(accountId);
        int done = 0;
        for (auto const& upload : uploads)
        {
            auto role = upload.Kind == "sent" ? "sent" : "drafts";
            auto folder = store.FolderWithRole(accountId, role);
            if (!folder)
            {
                // No such folder on this server: nowhere to put it.
                store.CompleteUpload(upload.Id);
                continue;
            }
            try
            {
                // A draft's older copies, found by the Message-ID all its
                // versions share - before the new one is added, so it is not
                // among them even on a server that does not say its UID.
                std::vector<uint32_t> older;
                if (upload.Kind != "sent" && !upload.MessageId.empty())
                {
                    session.Select(folder->RawName);
                    older = session.SearchUids("HEADER Message-ID " + Imap::Quote(upload.MessageId));
                }
                if (upload.Kind == "sent") session.Append(folder->RawName, "\\Seen", upload.Raw);
                else if (upload.Kind == "draft") session.Append(folder->RawName, "\\Seen \\Draft", upload.Raw);
                if (!older.empty())
                {
                    session.Select(folder->RawName);
                    for (auto uid : older) session.Expunge(uid);
                }
                if (touched) touched->insert(folder->Id);
            }
            catch (Imap::ImapError const&)
            {
                // Refused - over quota, say. Not tried again and again: a
                // copy in Sent is a convenience, the message itself is sent.
            }
            store.CompleteUpload(upload.Id);
            ++done;
        }
        return done;
    }

    int ApplyOperations(Imap::Session& session, Store::MailStore& store, int64_t accountId, std::set<int64_t>* touched)
    {
        auto operations = store.PendingOperations(accountId);
        if (operations.empty()) return 0;

        std::vector<int64_t> done;
        int64_t selected = 0;
        for (size_t i = 0; i < operations.size(); ++i)
        {
            auto const& op = operations[i];
            if (op.Kind == "expungeMany")
            {
                // A folder emptied: a few hundred to a command, for good.
                std::vector<uint32_t> uids{ op.Uid };
                std::vector<int64_t> messages{ op.MessageId };
                std::vector<int64_t> ids{ op.Id };
                while (i + 1 < operations.size() && uids.size() < 500)
                {
                    auto const& next = operations[i + 1];
                    if (next.Kind != op.Kind || next.FolderId != op.FolderId) break;
                    uids.push_back(next.Uid);
                    messages.push_back(next.MessageId);
                    ids.push_back(next.Id);
                    ++i;
                }
                try
                {
                    auto folder = store.Folder(op.FolderId);
                    if (!folder) throw Imap::ImapError{ L"The folder is gone" };
                    if (selected != op.FolderId)
                    {
                        session.Select(folder->RawName);
                        selected = op.FolderId;
                    }
                    session.ExpungeUids(Imap::UidSet(uids));
                }
                catch (Imap::ImapError const&)
                {
                    for (auto id : messages)
                        if (id) store.Unhide(id);
                }
                done.insert(done.end(), ids.begin(), ids.end());
                continue;
            }
            if (op.Kind == "moveMany")
            {
                // Many to one folder, a few hundred to a command.
                std::vector<uint32_t> uids{ op.Uid };
                std::vector<int64_t> messages{ op.MessageId };
                std::vector<int64_t> ids{ op.Id };
                while (i + 1 < operations.size() && uids.size() < 500)
                {
                    auto const& next = operations[i + 1];
                    if (next.Kind != op.Kind || next.FolderId != op.FolderId || next.TargetFolderId != op.TargetFolderId) break;
                    uids.push_back(next.Uid);
                    messages.push_back(next.MessageId);
                    ids.push_back(next.Id);
                    ++i;
                }
                auto from = store.Folder(op.FolderId);
                auto target = store.Folder(op.TargetFolderId);
                try
                {
                    if (!from || !target) throw Imap::ImapError{ L"The folder is gone" };
                    if (selected != op.FolderId)
                    {
                        session.Select(from->RawName);
                        selected = op.FolderId;
                    }
                    session.MoveUids(Imap::UidSet(uids), target->RawName);
                    if (touched) touched->insert(target->Id);
                }
                catch (Imap::ImapError const&)
                {
                    for (auto id : messages)
                        if (id) store.Unhide(id);
                }
                done.insert(done.end(), ids.begin(), ids.end());
                continue;
            }
            if (op.Kind == "moveBack")
            {
                // Undo of a move the server has had: the message found where
                // it went by its Message-ID, and moved back.
                auto from = store.Folder(op.FolderId);
                auto target = store.Folder(op.TargetFolderId);
                try
                {
                    if (!from || !target || op.Header.empty()) throw Imap::ImapError{ L"Nothing to move back" };
                    session.Select(from->RawName);
                    selected = op.FolderId;
                    auto found = session.SearchUids("HEADER Message-ID " + Imap::Quote("<" + op.Header + ">"));
                    if (!found.empty())
                    {
                        session.MoveUids(Imap::UidSet(found), target->RawName);
                        if (touched)
                        {
                            touched->insert(target->Id);
                            touched->insert(from->Id);
                        }
                    }
                }
                catch (Imap::ImapError const&)
                {
                    // Gone from there meanwhile: nothing to take back.
                }
                done.push_back(op.Id);
                continue;
            }
            if (op.Kind == "createFolder")
            {
                if (auto folder = store.Folder(op.FolderId))
                {
                    try
                    {
                        session.CreateFolder(folder->RawName);
                        store.FolderCreated(folder->Id);
                    }
                    catch (Imap::ImapError const&)
                    {
                        store.RemoveFolder(folder->Id);
                    }
                }
                done.push_back(op.Id);
                continue;
            }
            if (op.Kind == "deleteFolder")
            {
                // Not while it is selected: some servers refuse that.
                if (auto folder = store.Folder(op.FolderId))
                {
                    try
                    {
                        session.Select("INBOX");
                        session.DeleteFolder(folder->RawName);
                        store.RemoveFolder(folder->Id);
                    }
                    catch (Imap::ImapError const&)
                    {
                        store.KeepFolder(folder->Id);
                    }
                }
                selected = 0;
                done.push_back(op.Id);
                continue;
            }
            if (op.FolderId != selected)
            {
                auto folder = store.Folder(op.FolderId);
                if (!folder)
                {
                    done.push_back(op.Id); // the folder is gone, and the change with it
                    continue;
                }
                session.Select(folder->RawName);
                selected = op.FolderId;
            }

            char const* flag = op.Kind == "seen"       ? "\\Seen"
                             : op.Kind == "flagged"    ? "\\Flagged"
                             : op.Kind == "answered"   ? "\\Answered"
                                                       : nullptr;
            try
            {
                if (flag)
                {
                    // The same change to more messages of this folder goes
                    // up together - Mark all as read makes thousands - a few
                    // hundred to a command.
                    std::vector<uint32_t> uids{ op.Uid };
                    while (i + 1 < operations.size() && uids.size() < 500)
                    {
                        auto const& next = operations[i + 1];
                        if (next.FolderId != op.FolderId || next.Kind != op.Kind || next.Value != op.Value) break;
                        uids.push_back(next.Uid);
                        done.push_back(next.Id);
                        ++i;
                    }
                    session.StoreFlags(Imap::UidSet(uids), op.Value, flag);
                }
                else if (op.Kind == "move")
                {
                    auto target = store.Folder(op.TargetFolderId);
                    if (!target) throw Imap::ImapError{ L"The folder is gone" };
                    session.Move(op.Uid, target->RawName);
                    if (touched) touched->insert(target->Id);
                }
                else if (op.Kind == "expunge")
                {
                    session.Expunge(op.Uid);
                }
            }
            catch (Imap::ImapError const&)
            {
                // Refused - the message was deleted elsewhere, say. A flag
                // change is dropped (the next refresh brings the store in line
                // with the server); a move or deletion that did not happen
                // shows the message again.
                if (op.MessageId && (op.Kind == "move" || op.Kind == "expunge"))
                    store.Unhide(op.MessageId);
            }
            done.push_back(op.Id);
        }
        store.CompleteOperations(done);
        return static_cast<int>(done.size());
    }

    Result SyncFolder(Imap::Session& session, Store::MailStore& store, Store::FolderRecord const& folder,
                      Options const& options)
    {
        Result result;
        auto mailbox = session.Select(folder.RawName);

        // A new UIDVALIDITY means the server renumbered the folder: what is
        // stored no longer matches anything there.
        if (folder.UidValidity != 0 && mailbox.UidValidity != folder.UidValidity)
            store.ClearFolder(folder.Id);

        uint32_t known = store.MaxUid(folder.Id);
        std::vector<Imap::FetchedMessage> fetched;

        // The people written to before Kabelpost: Sent's recent recipients,
        // once, for completing addresses.
        bool contactsCollected = store.ContactsCollected(folder.Id);
        if (!contactsCollected && folder.Role == "sent")
        {
            if (mailbox.Exists > 0)
            {
                constexpr uint32_t Recent = 2000;
                uint32_t first = mailbox.Exists > Recent ? mailbox.Exists - Recent + 1 : 1;
                CollectContacts(store, folder, session.FetchHeaders(std::to_string(first) + ":*", false));
            }
            store.SetContactsCollected(folder.Id);
        }

        if (mailbox.Exists > 0)
        {
            if (known == 0)
            {
                // First time: the newest, by position.
                uint32_t first = mailbox.Exists > options.InitialMessages ? mailbox.Exists - options.InitialMessages + 1 : 1;
                fetched = session.FetchHeaders(std::to_string(first) + ":*", false);
            }
            else if (mailbox.UidNext == 0 || mailbox.UidNext > known + 1)
            {
                // "n:*" returns the last message even when its UID is below
                // n, so what is already known is filtered out.
                fetched = session.FetchHeaders(std::to_string(known + 1) + ":*", true);
                std::erase_if(fetched, [known](auto const& m) { return m.Uid <= known; });
            }
        }

        // What changed elsewhere among the messages already here: flags set
        // or cleared on another device, and messages deleted or moved away.
        if (known > 0)
        {
            uint32_t lowest = store.RecentUidFloor(folder.Id, options.FlagRefreshLimit);
            auto current = session.FetchFlags(std::to_string(lowest) + ":" + std::to_string(known));
            std::vector<Store::FlagState> flags;
            std::set<uint32_t> present;
            for (auto const& m : current)
            {
                if (m.Uid < lowest || m.Uid > known) continue;
                flags.push_back({ m.Uid, m.HasFlag("\\Seen"), m.HasFlag("\\Flagged"), m.HasFlag("\\Answered") });
                present.insert(m.Uid);
            }
            result.FlagChanges = store.ApplyServerFlags(folder.Id, flags);
            result.Removed = store.RemoveMissing(folder.Id, lowest, present);
        }

        std::vector<Store::MessageRecord> records;
        records.reserve(fetched.size());
        for (auto const& message : fetched)
            if (message.Uid != 0) records.push_back(FromHeaders(message));
        store.AddMessages(folder.Id, records);
        if (contactsCollected || folder.Role != "sent") CollectContacts(store, folder, fetched);
        store.SetFolderState(folder.Id, mailbox.UidValidity, mailbox.UidNext);
        result.NewMessages = static_cast<int>(records.size());

        // Older mail, a batch at a time, until it is all here - all of it, or
        // down to what is kept. A folder whose history is complete is not
        // asked again: old mail does not appear in a folder later.
        uint32_t lowest = store.MinUid(folder.Id);
        if (options.BackfillBatch > 0 && mailbox.Exists > 0 && lowest > 1 &&
            !store.HistoryComplete(folder.Id, options.KeepSince))
        {
            std::string criteria = "UID 1:" + std::to_string(lowest - 1);
            if (options.KeepSince > 0) criteria += " SINCE " + Imap::ImapDate(options.KeepSince);
            auto older = session.SearchUids(criteria);
            std::erase_if(older, [lowest](uint32_t uid) { return uid >= lowest; });

            bool last = older.size() <= options.BackfillBatch;
            if (!last)
                older.erase(older.begin(), older.end() - options.BackfillBatch); // the newest of them

            std::vector<Store::MessageRecord> backfill;
            if (!older.empty())
            {
                for (auto const& m : session.FetchHeaders(Imap::UidSet(older), true))
                    if (m.Uid != 0 && m.Uid < lowest) backfill.push_back(FromHeaders(m));
                store.AddMessages(folder.Id, backfill);
                result.Backfilled = static_cast<int>(backfill.size());
            }

            // Complete only when the last batch all came: Outlook.com finds
            // imported items it has yet to convert, but returns nothing for
            // them the first time they are fetched. They are asked for again
            // next time.
            if (last && backfill.size() == older.size())
                store.SetHistoryComplete(folder.Id, options.KeepSince);
        }
        else if (lowest <= 1 && mailbox.Exists > 0)
        {
            store.SetHistoryComplete(folder.Id, options.KeepSince);
        }

        result.Pruned = store.Prune(folder.Id, options.KeepSince);
        result.Addressed = CollectAddresses(session, store, folder, options.AddressBatch);
        CollectBrands(session, store, folder, options.AddressBatch);

        int bodies = folder.Role == "inbox" ? options.BodiesPerRun : options.OtherBodiesPerRun;
        for (auto const& message : store.MessagesWithoutBody(folder.Id, bodies, options.MaxBodySize))
            if (FetchBody(session, store, message)) ++result.Bodies;

        return result;
    }

    Result SyncAccount(Imap::Session& session, Store::MailStore& store, int64_t accountId, Options const& options)
    {
        // The folder list is read with the full sync; an Inbox-only sync
        // after IDLE news has no need of it.
        bool foldersChanged = false;
        if (options.AllFolders || store.Folders(accountId).empty())
        {
            std::vector<Store::FolderRecord> folders;
            for (auto const& f : session.ListFolders())
            {
                Store::FolderRecord record;
                record.RawName = f.RawName;
                record.Name = f.Name;
                record.Role = f.Role;
                record.Delimiter = static_cast<wchar_t>(static_cast<unsigned char>(f.Delimiter));
                record.Selectable = f.Selectable();
                folders.push_back(std::move(record));
            }
            foldersChanged = store.ReplaceFolders(accountId, folders);
        }

        // Changes made here go first, so the refresh that follows reads
        // them back from the server instead of undoing them.
        // Mail stored before search existed, a batch per sync.
        IndexBacklog(store);

        Result result;
        result.FoldersChanged = foldersChanged;
        std::set<int64_t> touched;
        // A folder the server would not delete comes back to the list.
        auto listed = store.Folders(accountId).size();
        result.Applied = ApplyOperations(session, store, accountId, &touched);
        result.Applied += ApplyUploads(session, store, accountId, &touched);
        if (store.Folders(accountId).size() != listed) result.FoldersChanged = true;
        // The Inbox first: it is what the user is waiting for.
        auto folders = store.Folders(accountId);
        std::stable_partition(folders.begin(), folders.end(), [](auto const& f) { return f.Role == "inbox"; });
        for (auto const& folder : folders)
        {
            if (!folder.Selectable) continue;
            // Only the Inbox after IDLE news - and any folder something was
            // just moved into, so it shows there at once.
            if (folder.Role != "inbox" && !options.AllFolders && !touched.contains(folder.Id)) continue;
            // Gmail's All Mail and Starred hold every message a second time.
            if (folder.Role == "all" || folder.Role == "flagged") continue;

            auto r = SyncFolder(session, store, folder, options);
            ++result.Folders;
            result.NewMessages += r.NewMessages;
            result.Bodies += r.Bodies;
            result.FlagChanges += r.FlagChanges;
            result.Removed += r.Removed;
            result.Backfilled += r.Backfilled;
            result.Pruned += r.Pruned;
            result.Addressed += r.Addressed;
        }

        // Promotions told apart - and, where the user wants it, moved out of
        // the Inbox on the server.
        result.Classified = ClassifyPromotions(session, store, accountId, options.PromotionChecks);
        if (options.ReadPromotions) result.PromotionsRead = ReadPromotions(session, store, accountId);
        if (options.ReadSpam) result.SpamRead = ReadSpam(session, store, accountId);
        // What the user sent is read: written by them, never news - whatever
        // put it in Sent unread (another program, a server's own copy).
        result.SentRead = ReadFolder(session, store, accountId, "sent");
        if (options.MovePromotions)
        {
            auto find = [&]() -> std::optional<Store::FolderRecord>
            {
                for (auto const& f : store.Folders(accountId))
                    if (f.RawName == Store::MailStore::PromotionsFolder) return f;
                return std::nullopt;
            };
            auto target = find();
            if (!target)
            {
                try
                {
                    session.CreateFolder(Store::MailStore::PromotionsFolder);
                }
                catch (Imap::ImapError const&)
                {
                    // There already, say - the listing tells.
                }
                std::vector<Store::FolderRecord> listed;
                for (auto const& f : session.ListFolders())
                {
                    Store::FolderRecord record;
                    record.RawName = f.RawName;
                    record.Name = f.Name;
                    record.Role = f.Role;
                    record.Delimiter = static_cast<wchar_t>(static_cast<unsigned char>(f.Delimiter));
                    record.Selectable = f.Selectable();
                    listed.push_back(std::move(record));
                }
                if (store.ReplaceFolders(accountId, listed)) result.FoldersChanged = true;
                target = find();
            }
            if (target)
            {
                result.PromotionsMoved = store.QueuePromotionMoves(accountId, target->Id, options.PromotionMoves);
                if (result.PromotionsMoved) result.Applied += ApplyOperations(session, store, accountId);
            }
        }

        // Addresses that may be the user's, looked at once the mail is in -
        // with the full sync, not after each piece of IDLE news.
        if (options.AllFolders) result.SuggestionsChecked = CheckSuggestions(session, store, accountId, options.SuggestionChecks);
        return result;
    }
}
