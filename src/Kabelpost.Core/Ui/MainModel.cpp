#include "pch.h"
#include "Ui/MainModel.h"
#include "Json.h"
#include "Imap/Imap.h"
#include "Mime/Draft.h"
#include "Render/ReadingHtml.h"

namespace Kabelpost::Core::Ui
{
    // ------------------------------------------------------------- tags

    std::wstring TagOfAddress(std::wstring const& address)
    {
        return IdentityTag + address;
    }

    std::wstring TagOfFolder(std::wstring const& address, std::wstring const& key)
    {
        return FolderTag + address + L"|" + key;
    }

    std::optional<std::pair<std::wstring, std::wstring>> FolderOfTag(std::wstring const& tag)
    {
        std::wstring_view prefix = FolderTag;
        if (!tag.starts_with(prefix)) return std::nullopt;
        auto rest = tag.substr(prefix.size());
        auto bar = rest.rfind(L'|');
        if (bar == std::wstring::npos) return std::nullopt;
        return std::pair{ rest.substr(0, bar), rest.substr(bar + 1) };
    }

    std::wstring AddressOfTag(std::wstring const& tag)
    {
        std::wstring_view identity = IdentityTag;
        if (tag.starts_with(identity)) return tag.substr(identity.size());
        if (auto folder = FolderOfTag(tag)) return folder->first;
        return {};
    }

    std::wstring TagOfGroup(std::wstring const& id)
    {
        return GroupTag + id;
    }

    std::wstring GroupOfTag(std::wstring const& tag)
    {
        std::wstring_view prefix = GroupTag;
        return tag.starts_with(prefix) ? tag.substr(prefix.size()) : std::wstring();
    }

    // ------------------------------------------------------- navigation

    std::vector<NavFolder> NestFolders(std::vector<NavFolder> flat, std::vector<std::wstring> const& parents,
                                       std::set<std::wstring> const& expanded, std::wstring const& selected)
    {
        // Where each goes: inside its parent where that is listed - and not
        // for Gmail's own, nor into itself.
        std::map<std::wstring, size_t> byKey;
        for (size_t i = 0; i < flat.size(); ++i) byKey.emplace(flat[i].Key, i);
        std::vector<size_t> under(flat.size(), SIZE_MAX);
        for (size_t i = 0; i < flat.size(); ++i)
        {
            if (i >= parents.size() || parents[i].empty() || IsGmailOwn(flat[i].Key)) continue;
            auto found = byKey.find(parents[i]);
            if (found != byKey.end() && found->second != i) under[i] = found->second;
        }
        // Built from the deepest up, each keeping the server's order.
        std::function<NavFolder(size_t, int)> build = [&](size_t i, int depth) -> NavFolder
        {
            NavFolder folder = flat[i];
            if (depth < 32)
                for (size_t j = 0; j < flat.size(); ++j)
                    if (under[j] == i) folder.Folders.push_back(build(j, depth + 1));
            bool holdsSelected = false;
            std::function<void(NavFolder const&)> look = [&](NavFolder const& f)
            {
                for (auto const& child : f.Folders)
                {
                    if (child.Tag == selected) holdsSelected = true;
                    look(child);
                }
            };
            look(folder);
            folder.Expanded = !folder.Folders.empty() && (expanded.contains(folder.Tag) || holdsSelected);
            return folder;
        };
        std::vector<NavFolder> top;
        for (size_t i = 0; i < flat.size(); ++i)
            if (under[i] == SIZE_MAX) top.push_back(build(i, 0));
        return top;
    }

    void OrderFolders(std::vector<NavFolder>& folders, std::vector<std::wstring> const& order)
    {
        // Those the user put in order by their place; one not named (new
        // since, or Promotions) right after the folder before it in the
        // server's order - at the top if none is.
        std::vector<double> rank;
        double last = -1;
        for (auto const& f : folders)
        {
            auto at = std::find(order.begin(), order.end(), f.Key);
            if (at != order.end()) last = static_cast<double>(at - order.begin());
            else last += 0.001;
            rank.push_back(last);
        }
        std::vector<size_t> place(folders.size());
        for (size_t i = 0; i < place.size(); ++i) place[i] = i;
        std::stable_sort(place.begin(), place.end(), [&](size_t a, size_t b) { return rank[a] < rank[b]; });
        std::vector<NavFolder> sorted;
        for (auto i : place) sorted.push_back(std::move(folders[i]));
        folders = std::move(sorted);
        for (auto& f : folders) OrderFolders(f.Folders, order);
    }

    namespace
    {
        std::vector<NavFolder> const* LevelOf(std::vector<NavFolder> const& level, std::wstring const& key)
        {
            for (auto const& f : level)
                if (f.Key == key) return &level;
            for (auto const& f : level)
                if (auto found = LevelOf(f.Folders, key)) return found;
            return nullptr;
        }

        void Flatten(std::vector<NavFolder> const& level, std::vector<std::wstring>& out)
        {
            for (auto const& f : level)
            {
                out.push_back(f.Key);
                Flatten(f.Folders, out);
            }
        }
    }

    NavFolder const* FindFolder(NavAddress const& address, std::wstring const& key)
    {
        if (auto level = LevelOf(address.Folders, key))
            for (auto const& f : *level)
                if (f.Key == key) return &f;
        return nullptr;
    }

    std::vector<std::wstring> FoldersBeside(NavAddress const& address, std::wstring const& key)
    {
        std::vector<std::wstring> keys;
        if (auto level = LevelOf(address.Folders, key))
            for (auto const& f : *level) keys.push_back(f.Key);
        return keys;
    }

    std::vector<std::wstring> MoveFolder(NavAddress const& address, std::wstring const& key, std::wstring const& target,
                                         bool after)
    {
        auto folders = address.Folders;
        std::vector<std::wstring> shown;
        Flatten(folders, shown);
        auto level = const_cast<std::vector<NavFolder>*>(LevelOf(folders, key));
        if (!level || key == target || LevelOf(folders, target) != level) return shown;
        auto from = std::find_if(level->begin(), level->end(), [&](auto const& f) { return f.Key == key; });
        auto moving = std::move(*from);
        level->erase(from);
        auto to = std::find_if(level->begin(), level->end(), [&](auto const& f) { return f.Key == target; });
        level->insert(after ? to + 1 : to, std::move(moving));
        std::vector<std::wstring> order;
        Flatten(folders, order);
        return order;
    }

    Navigation BuildNavigation(NavigationInput const& in)
    {
        Navigation nav;
        if (!in.Mail) return nav;
        auto const& mail = *in.Mail;

        std::set<std::wstring> withLabels;
        for (auto const& identity : mail.Identities)
            if (identity.Kind != IdentityKind::Forwarded &&
                std::any_of(identity.Folders.begin(), identity.Folders.end(), [](auto const& f) { return f.Key == L"all"; }))
                withLabels.insert(identity.Address);

        std::wstring again, firstInbox, addedInbox;
        size_t added = SIZE_MAX;
        nav.Flagged = in.ShowFlagged && !mail.Identities.empty();
        nav.FlaggedCount = mail.Flagged;
        if (nav.Flagged && in.Selected == FlaggedTag) again = FlaggedTag;

        // The addresses as arranged: grouped ones in their group's place.
        auto entries = ArrangeAddresses(mail, in.Order, in.Groups);
        std::vector<std::pair<size_t, std::wstring>> arranged; // identity, group
        for (auto const& entry : entries)
            for (auto const& shown : entry.Addresses)
                for (size_t i = 0; i < mail.Identities.size(); ++i)
                    if (mail.Identities[i].Address == shown)
                    {
                        arranged.emplace_back(i, entry.Group);
                        break;
                    }
        for (auto const& [at, group] : arranged)
        {
            auto const& identity = mail.Identities[at];
            NavAddress address;
            address.Group = group;
            address.Tag = TagOfAddress(identity.Address);
            address.Address = identity.Address;
            address.Forwarded = identity.Kind == IdentityKind::Forwarded;
            address.Labels = withLabels.contains(address.Forwarded ? identity.Via : identity.Address);
            address.Via = identity.Via;
            address.Colour = at;
            address.Unread = identity.Unread();
            // One whose first sync failed has no spinner: its state is in
            // Settings > Accounts.
            auto account = address.Forwarded ? identity.Via : identity.Address;
            address.Loading = identity.Folders.empty() && !in.Problems.contains(account);
            address.Marking = in.Marking.contains(address.Tag);

            std::vector<std::wstring> parents;
            for (auto const& folder : identity.Folders)
            {
                parents.push_back(folder.Parent);
                NavFolder f{ TagOfFolder(identity.Address, folder.Key), folder.Key, folder.Name, folder.Unread };
                f.Count = folder.Key == L"drafts" ? folder.Total : folder.Unread;
                f.Marking = in.Marking.contains(f.Tag);
                if (f.Tag == in.Selected) again = f.Tag;
                if (firstInbox.empty() && folder.Key == L"inbox") firstInbox = f.Tag;
                // An account just added - not a forwarded address shown
                // apart, which appears as suddenly but is no place to go.
                if (folder.Key == L"inbox" && in.Known && !in.Known->contains(identity.Address) && !address.Forwarded)
                {
                    addedInbox = f.Tag;
                    added = nav.Addresses.size();
                }
                address.Folders.push_back(std::move(f));
            }
            address.Folders = NestFolders(std::move(address.Folders), parents, in.Expanded, in.Selected);
            if (auto order = in.FolderOrder.find(identity.Address); order != in.FolderOrder.end())
                OrderFolders(address.Folders, order->second);
            if (address.Tag == in.Selected) again = address.Tag;
            address.Expanded = in.Expanded.contains(address.Tag) && !address.Folders.empty();
            // Known once its folders are listed: an account appears at once,
            // a spinner, and its Inbox only seconds later - still new then,
            // to be opened.
            if (!address.Loading) nav.Known.insert(identity.Address);
            nav.Addresses.push_back(std::move(address));
        }

        // The top level: addresses on their own, and groups holding theirs.
        size_t next = 0;
        for (auto const& entry : entries)
        {
            if (entry.Group.empty())
            {
                nav.Slots.push_back({ false, next++ });
                continue;
            }
            NavGroup group;
            group.Id = entry.Group;
            for (size_t i = 0; i < entry.Addresses.size(); ++i) group.Members.push_back(next++);
            nav.Slots.push_back({ true, nav.Groups.size() });
            nav.Groups.push_back(std::move(group));
        }

        // From the Add account page - where it was added, waiting for it -
        // the new address's Inbox opens. Anywhere else the user has gone on
        // to something, and stays there.
        if (!addedInbox.empty() && in.Current == AddTag)
        {
            nav.Addresses[added].Expanded = true;
            nav.Select = Selection::Added;
            nav.SelectTag = addedInbox;
        }
        else if (in.Selected == SettingsTag || in.Selected == HistoryTag || in.Selected == CalendarTag || in.Searching)
        {
            nav.Select = Selection::Keep;
        }
        else if (!again.empty())
        {
            nav.Select = Selection::Again;
            nav.SelectTag = again;
        }
        else if (!firstInbox.empty())
        {
            // The first address opens on its Inbox, opened out so the
            // folders are in view.
            nav.Addresses.front().Expanded = true;
            nav.Select = Selection::First;
            nav.SelectTag = firstInbox;
        }
        else
        {
            nav.Select = Selection::Welcome;
        }
        return nav;
    }

    namespace
    {
        NavFolder* FolderWithTag(std::vector<NavFolder>& folders, std::wstring const& tag)
        {
            for (auto& folder : folders)
            {
                if (folder.Tag == tag) return &folder;
                if (auto inner = FolderWithTag(folder.Folders, tag)) return inner;
            }
            return nullptr;
        }
    }

    void Uncount(Navigation& nav, std::vector<Uncounted> const& gone)
    {
        auto less = [](int& count) { count = std::max(0, count - 1); };
        for (auto const& u : gone)
        {
            if (u.Flagged) less(nav.FlaggedCount);
            for (auto& address : nav.Addresses)
            {
                auto folder = FolderWithTag(address.Folders, u.Tag);
                if (!folder) continue;
                if (folder->Key == L"drafts") less(folder->Count);
                if (!u.Unread) break;
                less(folder->Unread);
                if (folder->Key != L"drafts") less(folder->Count);
                // Its address's count: the folders that count there.
                static constexpr wchar_t const* Apart[] = { L"junk", L"trash", L"sent", L"drafts", L"all", L"flagged" };
                if (std::none_of(std::begin(Apart), std::end(Apart), [&](auto key) { return folder->Key == key; }))
                    less(address.Unread);
                break;
            }
        }
    }

    std::vector<std::wstring> MoveAddress(std::vector<std::wstring> order, std::wstring const& address,
                                          std::wstring const& target, bool after)
    {
        if (address == target || std::find(order.begin(), order.end(), target) == order.end()) return order;
        std::erase(order, address);
        auto at = std::find(order.begin(), order.end(), target);
        order.insert(after ? at + 1 : at, address);
        return order;
    }

    std::vector<std::wstring> AddressesInOrder(MailSummary const& mail, std::vector<std::wstring> const& order)
    {
        std::vector<std::wstring> addresses;
        for (size_t at : mail.InOrder(order)) addresses.push_back(mail.Identities[at].Address);
        return addresses;
    }

    // ------------------------------------------------- groups of addresses

    std::vector<LeftEntry> ArrangeAddresses(MailSummary const& mail, std::vector<std::wstring> const& order,
                                            std::vector<AddressGroup> const& groups)
    {
        auto shown = AddressesInOrder(mail, order);
        std::set<std::wstring> present(shown.begin(), shown.end());
        // Each address in one group at most: the first that names it.
        std::map<std::wstring, std::wstring> groupOf;
        std::set<std::wstring> ids;
        for (auto const& group : groups)
        {
            if (!ids.insert(group.Id).second) continue;
            for (auto const& member : group.Members)
                if (present.contains(member)) groupOf.emplace(member, group.Id);
        }

        std::vector<LeftEntry> entries;
        std::map<std::wstring, size_t> placed;
        auto place = [&](std::wstring const& id) -> size_t
        {
            if (auto at = placed.find(id); at != placed.end()) return at->second;
            entries.push_back({ id, {} });
            return placed[id] = entries.size() - 1;
        };
        // The user's order, groups' places in it, then the addresses it
        // does not name yet.
        std::vector<std::wstring> sequence;
        std::set<std::wstring> named;
        for (auto const& entry : order)
            if (entry.starts_with(GroupTag) || (present.contains(entry) && named.insert(entry).second))
                sequence.push_back(entry);
        for (auto const& address : shown)
            if (!named.contains(address)) sequence.push_back(address);
        for (auto const& entry : sequence)
        {
            if (auto id = GroupOfTag(entry); !id.empty())
            {
                if (ids.contains(id)) place(id);
                continue;
            }
            if (auto group = groupOf.find(entry); group != groupOf.end())
                entries[place(group->second)].Addresses.push_back(entry);
            else
                entries.push_back({ {}, { entry } });
        }
        // A group the order does not place, with nothing in it: at the end.
        for (auto const& group : groups) place(group.Id);
        return entries;
    }

    std::vector<LeftEntry> ArrangeAddresses(MailSummary const& mail, AppSettings const& settings)
    {
        return ArrangeAddresses(mail, settings.AddressOrder, settings.AddressGroups);
    }

    void SaveArrangement(AppSettings& settings, std::vector<LeftEntry> const& entries)
    {
        settings.AddressOrder.clear();
        std::set<std::wstring> kept;
        for (auto const& entry : entries)
        {
            if (!entry.Group.empty() && entry.Addresses.empty()) continue;
            if (!entry.Group.empty()) kept.insert(entry.Group);
            if (!entry.Group.empty()) settings.AddressOrder.push_back(TagOfGroup(entry.Group));
            for (auto const& address : entry.Addresses) settings.AddressOrder.push_back(address);
        }
        std::erase_if(settings.AddressGroups, [&](auto const& group) { return !kept.contains(group.Id); });
        for (auto& group : settings.AddressGroups)
            for (auto const& entry : entries)
                if (entry.Group == group.Id) group.Members = entry.Addresses;
    }

    namespace
    {
        /// The top-level entry an address or group (by tag) is in.
        std::optional<size_t> EntryOf(std::vector<LeftEntry> const& entries, std::wstring const& key)
        {
            auto id = GroupOfTag(key);
            for (size_t i = 0; i < entries.size(); ++i)
                if (id.empty() ? std::find(entries[i].Addresses.begin(), entries[i].Addresses.end(), key) !=
                                     entries[i].Addresses.end()
                               : entries[i].Group == id)
                    return i;
            return std::nullopt;
        }

        std::wstring KeyOf(LeftEntry const& entry)
        {
            return entry.Group.empty() ? entry.Addresses.front() : TagOfGroup(entry.Group);
        }
    }

    std::vector<LeftEntry> MoveEntry(std::vector<LeftEntry> entries, std::wstring const& moving,
                                     std::wstring const& target, Place place)
    {
        auto unchanged = entries;
        if (moving == target) return unchanged;
        bool group = !GroupOfTag(moving).empty();

        // Taken out: a group whole; an address from its group, or its own
        // entry.
        auto from = EntryOf(entries, moving);
        if (!from) return unchanged;
        LeftEntry taken;
        if (group || entries[*from].Group.empty())
        {
            taken = std::move(entries[*from]);
            entries.erase(entries.begin() + *from);
        }
        else
        {
            std::erase(entries[*from].Addresses, moving);
            taken = { {}, { moving } };
        }

        auto to = EntryOf(entries, target);
        if (!to) return unchanged;
        if (!group && place == Place::Into && !GroupOfTag(target).empty())
        {
            entries[*to].Addresses.push_back(moving);
        }
        else if (!group && GroupOfTag(target).empty() && !entries[*to].Group.empty())
        {
            // Beside an address in a group: into the group, there.
            auto& list = entries[*to].Addresses;
            auto at = std::find(list.begin(), list.end(), target);
            list.insert(place == Place::Before ? at : at + 1, moving);
        }
        else
        {
            entries.insert(entries.begin() + *to + (place == Place::Before ? 0 : 1), std::move(taken));
        }
        return entries;
    }

    DropSpot DropOnAddress(std::wstring const& address, std::wstring const& group, bool first, bool last, double y,
                           double height)
    {
        double row = std::min(height, 40.0), edge = row / 4;
        if (!group.empty() && first && y < edge) return { TagOfGroup(group), Place::Before, true };
        if (!group.empty() && last && y > height - edge) return { TagOfGroup(group), Place::After, true };
        return { address, y > row / 2 ? Place::After : Place::Before, false };
    }

    std::vector<std::wstring> EntriesBeside(std::vector<LeftEntry> const& entries, std::wstring const& key)
    {
        std::vector<std::wstring> beside;
        auto at = EntryOf(entries, key);
        if (!at) return beside;
        if (GroupOfTag(key).empty() && !entries[*at].Group.empty()) return entries[*at].Addresses;
        for (auto const& entry : entries)
            if (!entry.Addresses.empty() || !entry.Group.empty()) beside.push_back(KeyOf(entry));
        return beside;
    }

    std::wstring GroupOf(std::vector<LeftEntry> const& entries, std::wstring const& address)
    {
        if (auto at = EntryOf(entries, address)) return entries[*at].Group;
        return {};
    }

    std::wstring NewGroup(AppSettings& settings, MailSummary const& mail, std::wstring const& address)
    {
        auto entries = ArrangeAddresses(mail, settings);
        auto at = EntryOf(entries, address);
        if (!at) return {};
        // The next number not in use.
        long long last = 0;
        for (auto const& group : settings.AddressGroups)
            if (!group.Id.empty() && std::all_of(group.Id.begin(), group.Id.end(), iswdigit))
                last = std::max(last, std::stoll(group.Id));
        auto id = std::to_wstring(last + 1);
        settings.AddressGroups.push_back({ id, {} });

        if (entries[*at].Group.empty())
        {
            entries[*at].Group = id;
        }
        else
        {
            std::erase(entries[*at].Addresses, address);
            entries.insert(entries.begin() + *at + 1, LeftEntry{ id, { address } });
        }
        SaveArrangement(settings, entries);
        return id;
    }

    void RemoveGroup(AppSettings& settings, MailSummary const& mail, std::wstring const& id)
    {
        auto entries = ArrangeAddresses(mail, settings);
        if (auto at = EntryOf(entries, TagOfGroup(id)))
        {
            auto addresses = entries[*at].Addresses;
            entries.erase(entries.begin() + *at);
            for (size_t i = 0; i < addresses.size(); ++i)
                entries.insert(entries.begin() + *at + i, LeftEntry{ {}, { addresses[i] } });
        }
        std::erase_if(settings.AddressGroups, [&](auto const& group) { return group.Id == id; });
        SaveArrangement(settings, entries);
    }

    void LeaveGroup(AppSettings& settings, MailSummary const& mail, std::wstring const& address)
    {
        auto entries = ArrangeAddresses(mail, settings);
        auto group = GroupOf(entries, address);
        if (group.empty()) return;
        SaveArrangement(settings, MoveEntry(entries, address, TagOfGroup(group), Place::After));
    }

    // ------------------------------------------------------- local drafts

    std::vector<Store::MessageRecord> LocalDraftRows(std::vector<Store::DraftRecord> const& drafts, int64_t folderId,
                                                     Store::AccountRecord const& account,
                                                     std::wstring const& forwardedAddress)
    {
        std::vector<Store::MessageRecord> rows;
        for (auto const& draft : drafts)
        {
            auto content = Drafts::Content::FromText(draft.Content);
            if (!forwardedAddress.empty() && _wcsicmp(content.Identity.c_str(), forwardedAddress.c_str()) != 0) continue;
            Store::MessageRecord m;
            m.Id = -draft.Id;
            m.FolderId = folderId;
            m.Seen = true;
            m.FromName = account.DisplayName;
            m.FromAddress = content.Identity.empty() ? account.Address : content.Identity;
            m.Subject = content.Subject;
            m.To = content.To;
            m.Preview = content.Preview();
            m.Received = m.Date = draft.Updated;
            m.HasAttachments = !content.Attachments.empty();
            m.MessageId = draft.MessageId;
            rows.push_back(std::move(m));
        }
        return rows;
    }

    // ---------------------------------------------------------- history

    HistoryLine DescribeHistory(Store::HistoryRecord const& entry, std::wstring const& noSubject,
                                std::function<std::wstring(std::string const& role, std::wstring const& name)> const& folderName)
    {
        HistoryLine line;
        auto const& kind = entry.Kind;
        bool one = entry.Count <= 1;
        auto what = [&](wchar_t const* single, wchar_t const* many, wchar_t const* glyph)
        {
            line.Key = one ? single : many;
            line.Args = { one ? (entry.Subject.empty() ? noSubject : entry.Subject) : std::to_wstring(entry.Count) };
            line.Glyph = glyph;
        };
        if (kind == "move")
        {
            if (entry.FromRole == "junk" && entry.TargetRole == "inbox") what(L"HistoryNotSpam", L"HistoryNotSpamMany", L"");
            else if (entry.TargetRole == "junk") what(L"HistorySpam", L"HistorySpamMany", L"");
            else if (entry.TargetRole == "archive") what(L"HistoryArchived", L"HistoryArchivedMany", L"");
            else
            {
                what(L"HistoryMoved", L"HistoryMovedMany", L"");
                line.Args.push_back(folderName(entry.TargetRole, entry.Place));
            }
        }
        else if (kind == "delete") what(L"HistoryDeleted", L"HistoryDeletedMany", L"");
        else if (kind == "expunge") what(L"HistoryDeletedForGood", L"HistoryDeletedForGoodMany", L"");
        else if (kind == "seen") what(L"HistoryRead", L"HistoryReadMany", L"");
        else if (kind == "unseen") what(L"HistoryUnread", L"HistoryUnreadMany", L"");
        else if (kind == "flag") what(L"HistoryFlagged", L"HistoryFlaggedMany", L"");
        else if (kind == "unflag") what(L"HistoryUnflagged", L"HistoryUnflaggedMany", L"");
        else if (kind == "keepSender") line = { L"HistoryKeptSender", { entry.Who }, L"" };
        else if (kind == "send")
            line = { L"HistorySent", { entry.Subject.empty() ? noSubject : entry.Subject, entry.Who }, L"" };
        else if (kind == "markAllRead")
        {
            // An address's mail, the Promotions entry's, or a folder's.
            std::wstring place = entry.Place.find(L'@') != std::wstring::npos ? entry.Place
                               : entry.Place == Json::FromUtf8(Store::MailStore::PromotionsFolder)
                                   ? folderName("*promotions", entry.Place)
                                   : folderName(entry.FromRole, entry.Place);
            line = { L"HistoryAllRead", { std::to_wstring(entry.Count), place }, L"" };
        }
        else if (kind == "empty")
            line = { L"HistoryEmptied", { folderName(entry.TargetRole, entry.Place), std::to_wstring(entry.Count) }, L"" };
        else if (kind == "deleteFolder") line = { L"HistoryFolderDeleted", { entry.Place }, L"" };
        else if (kind == "createFolder") line = { L"HistoryFolderCreated", { entry.Place }, L"" };
        else line = { L"HistoryOther", {}, L"" };
        return line;
    }

    // ------------------------------------------------------- view state

    void ViewState::Navigate(std::wstring const& tag)
    {
        if (!m_current.empty() && m_current != tag && m_current != AddTag) m_history.push_back(m_current);
        m_current = tag;
        m_open = 0;
    }

    void ViewState::NavigateToAdd()
    {
        if (!m_current.empty() && m_current != AddTag) m_history.push_back(m_current);
        m_current = AddTag;
    }

    void ViewState::NavigateToSettings()
    {
        if (m_current == AddTag) m_current = SettingsTag;
    }

    void ViewState::NavigateAway()
    {
        if (!m_current.empty()) m_history.push_back(m_current);
        m_current.clear();
        m_open = 0;
    }

    std::optional<std::wstring> ViewState::Back(std::function<bool(std::wstring const&)> const& exists)
    {
        while (!m_history.empty())
        {
            auto tag = m_history.back();
            m_history.pop_back();
            if (exists(tag))
            {
                m_current = tag;
                m_open = 0;
                return tag;
            }
        }
        return std::nullopt;
    }

    bool ViewState::Remember(AppSettings& settings) const
    {
        if (!m_restored) return false;
        if (settings.LastMessage == m_open && settings.LastView == m_current) return false;
        settings.LastMessage = m_open;
        settings.LastView = m_current;
        return true;
    }

    RestorePlan PlanRestore(AppSettings const& settings, std::function<bool(int64_t)> const& messageExists)
    {
        RestorePlan plan;
        if (settings.LastMessage > 0 && messageExists(settings.LastMessage)) plan.Message = settings.LastMessage;
        else plan.Tag = settings.LastView;
        return plan;
    }

    // ------------------------------------------------------------ layout

    double ListWidth(int kept, double mailWidth)
    {
        // At least as wide as a row needs, and leaving the message room.
        double room = mailWidth - 360;
        return std::max(260.0, std::min<double>(kept, room));
    }

    double PaneWidth(double wanted, double rootWidth)
    {
        // Leaving the mail room - once the window has a width to judge by.
        double room = rootWidth > 0 ? rootWidth - 640 : 600.0;
        return std::max(200.0, std::min({ wanted, 600.0, std::max(200.0, room) }));
    }

    Columns LayOut(bool narrow, bool reading, double listWidth)
    {
        Columns c;
        c.ListVisible = !narrow || !reading;
        c.ReadingVisible = !narrow || reading;
        c.List = narrow ? (reading ? ColumnWidth{ 0, false } : ColumnWidth{ 1, true }) : ColumnWidth{ listWidth, false };
        c.Reading = narrow && !reading ? ColumnWidth{ 0, false } : ColumnWidth{ 1, true };
        c.Splitter = !narrow;
        c.BackButton = narrow && reading;
        return c;
    }

    // --------------------------------------------------------- list rows

    std::wstring GroupDigits(long long count, std::wstring_view separator)
    {
        auto digits = std::to_wstring(count < 0 ? -count : count);
        std::wstring out;
        for (size_t i = 0; i < digits.size(); ++i)
        {
            if (i > 0 && (digits.size() - i) % 3 == 0) out += separator;
            out += digits[i];
        }
        return count < 0 ? L"-" + out : out;
    }

    int ListLimit(int limit, size_t shown, bool nearEnd)
    {
        bool full = shown + ListPage / 6 >= static_cast<size_t>(limit);
        return nearEnd && full ? limit + ListPage : limit;
    }

    std::optional<ListEdit> PlanListEdit(std::vector<int64_t> const& shown, std::vector<int64_t> const& wanted)
    {
        std::set<int64_t> before(shown.begin(), shown.end()), after(wanted.begin(), wanted.end());
        // What stays must stay in its order.
        std::vector<int64_t> staying, stayingAfter;
        for (auto id : shown)
            if (after.contains(id)) staying.push_back(id);
        for (auto id : wanted)
            if (before.contains(id)) stayingAfter.push_back(id);
        if (staying != stayingAfter) return std::nullopt;

        ListEdit edit;
        for (size_t i = shown.size(); i-- > 0;)
            if (!after.contains(shown[i])) edit.Remove.push_back(i);
        for (size_t i = 0; i < wanted.size(); ++i)
            if (!before.contains(wanted[i])) edit.Insert.push_back(i);
        return edit;
    }

    RowParts RowOf(Store::MessageRecord const& m, AppSettings const& settings)
    {
        RowParts row;
        row.Sender = m.FromName.empty() ? m.FromAddress : m.FromName;
        if (settings.ListSenderAddress && !m.FromName.empty() && !m.FromAddress.empty()) row.SenderAddress = m.FromAddress;
        if (settings.ListRecipients) row.To = m.To;
        row.Preview = settings.ListPreview && !m.Preview.empty();
        row.Date = settings.ListDate;
        row.Size = settings.ListSize && m.Size > 0;
        row.Picture = settings.ListPictures;
        if (row.Picture)
        {
            row.Initial = Render::Initial(row.Sender);
            row.Colour = Render::AvatarColour(m.FromAddress.empty() ? row.Sender : m.FromAddress);
            row.Brand = m.Brand.value_or("");
        }
        return row;
    }

    bool UsesLabels(std::vector<Store::FolderRecord> const& folders)
    {
        return std::any_of(folders.begin(), folders.end(), [](auto const& f) { return f.Role == "all"; });
    }

    bool IsGmailOwn(std::wstring const& key)
    {
        for (std::wstring_view root : { L"[Gmail]", L"[Google Mail]" })
            if (key == root || (key.starts_with(root) && key.size() > root.size() && key[root.size()] == L'/')) return true;
        return false;
    }

    wchar_t const* FolderGlyph(std::wstring const& key, bool labels)
    {
        if (key == L"inbox") return L"\uE715";   // Mail
        if (key == L"sent") return L"\uE724";    // Send
        if (key == L"drafts") return L"\uE70F";  // Edit
        if (key == L"archive") return L"\uE7B8"; // Package
        if (key == L"trash") return L"\uE74D";   // Delete: a bin
        if (key == L"junk") return L"\uE730";    // a shield with a warning
        if (key == Store::MailStore::PromotionsKey) return L"\uE719"; // a shopping bag
        if (labels && !IsGmailOwn(key) && key != L"all" && key != L"flagged")
            return L"\uE8EC";                    // Tag: a label
        return L"\uE8B7";                        // Folder
    }

    // ------------------------------------------------------ promotions

    Unsubscribe PlanUnsubscribe(std::string const& listUnsubscribe, std::string const& listUnsubscribePost)
    {
        // "<https://...>, <mailto:...>": each between angle brackets.
        std::vector<std::string> links;
        for (size_t at = listUnsubscribe.find('<'); at != std::string::npos; at = listUnsubscribe.find('<', at + 1))
        {
            auto end = listUnsubscribe.find('>', at);
            if (end == std::string::npos) break;
            auto link = listUnsubscribe.substr(at + 1, end - at - 1);
            link.erase(std::remove_if(link.begin(), link.end(), [](unsigned char c) { return std::isspace(c); }), link.end());
            links.push_back(link);
        }
        auto lower = [](std::string text)
        {
            for (auto& c : text) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
            return text;
        };
        auto find = [&](char const* scheme) -> std::optional<std::string>
        {
            for (auto const& link : links)
                if (lower(link).starts_with(scheme)) return link;
            return std::nullopt;
        };
        Unsubscribe plan;
        auto https = find("https://");
        bool oneClick = lower(listUnsubscribePost).find("list-unsubscribe=one-click") != std::string::npos;
        if (https && oneClick) plan = { Unsubscribe::Kind::OneClick, Json::FromUtf8(*https) };
        else if (auto mail = find("mailto:")) plan = { Unsubscribe::Kind::Mail, Json::FromUtf8(*mail) };
        else if (https) plan = { Unsubscribe::Kind::Web, Json::FromUtf8(*https) };
        return plan;
    }

    // -------------------------------------------- pictures from the internet

    ImageChoice ChooseImages(AppSettings const& settings, std::wstring const& sender, bool hasRemoteImages, bool inJunk,
                             bool shownForThisMessage)
    {
        ImageChoice choice;
        if (!hasRemoteImages) return choice;
        std::wstring lower = sender;
        for (auto& c : lower) c = static_cast<wchar_t>(towlower(c));
        if (shownForThisMessage) choice.Show = true;
        else if (!inJunk && settings.RemoteImages == 2) choice.Show = true;
        else if (!inJunk && settings.RemoteImages == 1 && settings.ImageSenders.contains(lower)) choice.Show = true;
        // Never: no bar either - but Junk asks whatever the setting.
        choice.Offer = !choice.Show && (settings.RemoteImages != 0 || inJunk);
        choice.OfferAlways = choice.Offer && !inJunk && !sender.empty();
        return choice;
    }

    // ------------------------------------------------- the taskbar panel

    std::vector<std::wstring> PanelFoldersOf(AppSettings const& settings, std::wstring const& address)
    {
        if (settings.PanelHiddenIdentities.contains(address)) return {};
        if (auto chosen = settings.PanelFolders.find(address); chosen != settings.PanelFolders.end()) return chosen->second;
        return { L"inbox" };
    }

    void SetPanelFolder(AppSettings& settings, std::wstring const& address, std::wstring const& key, bool on)
    {
        auto keys = PanelFoldersOf(settings, address);
        std::erase(keys, key);
        if (on) keys.push_back(key);
        settings.PanelFolders[address] = keys;
        if (keys.empty()) settings.PanelHiddenIdentities.insert(address);
        else settings.PanelHiddenIdentities.erase(address);
    }

    // ---------------------------------------------------- flagged mail

    std::vector<Store::SearchHit> FlaggedList(std::vector<Store::SearchHit> hits)
    {
        std::erase_if(hits, [](auto const& h) { return h.FolderRole == "junk" || h.FolderRole == "trash"; });
        std::vector<Store::SearchHit> list;
        std::map<std::pair<std::wstring, std::string>, size_t> at; // (address, Message-ID) -> place in the list
        for (auto& hit : hits)
        {
            auto const& id = hit.Message.MessageId;
            if (id.empty())
            {
                list.push_back(std::move(hit));
                continue;
            }
            auto key = std::pair{ hit.Address, id };
            auto found = at.find(key);
            if (found == at.end())
            {
                at.emplace(key, list.size());
                list.push_back(std::move(hit));
            }
            else if (hit.FolderRole == "inbox" && list[found->second].FolderRole != "inbox")
            {
                list[found->second] = std::move(hit);
            }
        }
        return list;
    }

    // ------------------------------------------------------- junk mail

    JunkAction PlanJunk(Store::FolderRecord const& current, std::vector<Store::FolderRecord> const& folders)
    {
        auto withRole = [&](char const* role) -> Store::FolderRecord const*
        {
            for (auto const& f : folders)
                if (f.Role == role && f.Selectable && f.AccountId == current.AccountId) return &f;
            return nullptr;
        };
        JunkAction action;
        if (current.Role == "junk")
        {
            if (auto inbox = withRole("inbox")) action = { JunkAction::Kind::NotJunk, inbox->Id };
        }
        // What the user wrote is not junk.
        else if (current.Role != "sent" && current.Role != "drafts")
        {
            if (auto junk = withRole("junk")) action = { JunkAction::Kind::MarkJunk, junk->Id };
        }
        return action;
    }

    // ---------------------------------------------------- making a folder

    bool CanHoldNewFolder(std::wstring const& parentKey, std::vector<Store::FolderRecord> const& folders)
    {
        if (parentKey.empty()) return true;
        if (IsGmailOwn(parentKey)) return false;
        auto it = std::find_if(folders.begin(), folders.end(), [&](auto const& f) { return Json::FromUtf8(f.Key()) == parentKey; });
        if (it == folders.end() || !it->Selectable) return false;
        if (it->Role.empty()) return true;
        return it->Role == "inbox" && !UsesLabels(folders);
    }

    FolderCreation PlanFolderCreation(std::wstring const& parentKey, std::wstring const& name,
                                      std::vector<Store::FolderRecord> const& folders)
    {
        using Problem = FolderCreation::Problem;
        FolderCreation plan;
        // The server's separator, as its other folders have it.
        for (auto const& f : folders)
            if (f.Delimiter)
            {
                plan.Delimiter = f.Delimiter;
                break;
            }

        auto first = name.find_first_not_of(L" \t");
        auto last = name.find_last_not_of(L" \t");
        std::wstring trimmed = first == std::wstring::npos ? std::wstring() : name.substr(first, last - first + 1);
        if (!CanHoldNewFolder(parentKey, folders)) plan.Why = Problem::NotHere;
        else if (trimmed.empty()) plan.Why = Problem::Empty;
        else if (trimmed.find(plan.Delimiter) != std::wstring::npos) plan.Why = Problem::Delimiter;
        if (plan.Why != Problem::None) return plan;

        std::string parentRaw;
        std::wstring parentName;
        if (!parentKey.empty())
        {
            auto it = std::find_if(folders.begin(), folders.end(), [&](auto const& f) { return Json::FromUtf8(f.Key()) == parentKey; });
            parentRaw = it->RawName + static_cast<char>(plan.Delimiter);
            parentName = it->Name + plan.Delimiter;
        }
        plan.RawName = parentRaw + Imap::EncodeFolderName(trimmed);
        plan.Name = parentName + trimmed;
        // One by that name there already - as the server compares, any case.
        auto lower = [](std::wstring text)
        {
            for (auto& c : text) c = static_cast<wchar_t>(towlower(c));
            return text;
        };
        for (auto const& f : folders)
            if (lower(Imap::DecodeFolderName(f.RawName)) == lower(Imap::DecodeFolderName(plan.RawName))) plan.Why = Problem::Exists;
        return plan;
    }

    // ---------------------------------------------------- deleting a folder

    std::optional<FolderDeletion> PlanFolderDeletion(std::wstring const& key, std::vector<Store::FolderRecord> const& folders)
    {
        auto it = std::find_if(folders.begin(), folders.end(), [&](auto const& f) { return Json::FromUtf8(f.Key()) == key; });
        if (it == folders.end() || !it->Role.empty() || !it->Selectable || IsGmailOwn(key)) return std::nullopt;
        auto prefix = it->RawName + static_cast<char>(it->Delimiter);
        for (auto const& f : folders)
            if (f.RawName.starts_with(prefix)) return std::nullopt;
        FolderDeletion plan;
        plan.FolderId = it->Id;
        plan.Name = it->Leaf();
        plan.Messages = it->Total;
        plan.KeptInAllMail = UsesLabels(folders);
        return plan;
    }

    // ------------------------------------------- suggested addresses

    AddressReview ReviewAddresses(std::vector<std::pair<std::wstring, int>> const& suggested,
                                  std::vector<std::wstring> const& dismissed)
    {
        auto lower = [](std::wstring text)
        {
            for (auto& c : text) c = static_cast<wchar_t>(towlower(c));
            return text;
        };
        AddressReview review;
        std::set<std::wstring> seen;
        for (auto const& address : dismissed)
            if (seen.insert(lower(address)).second) review.Dismissed.push_back(address);
        std::sort(review.Dismissed.begin(), review.Dismissed.end(),
                  [&](auto const& a, auto const& b) { return lower(a) < lower(b); });

        // One said no to is not waiting, whatever the count says.
        for (auto const& [address, messages] : suggested)
            if (seen.insert(lower(address)).second) review.Waiting.push_back({ address, messages });
        std::stable_sort(review.Waiting.begin(), review.Waiting.end(),
                         [](auto const& a, auto const& b) { return a.Messages > b.Messages; });
        if (!review.Waiting.empty()) review.Bar = review.Waiting.front();
        return review;
    }

    namespace
    {
        std::wstring Lower(std::wstring text)
        {
            for (auto& c : text) c = static_cast<wchar_t>(towlower(c));
            return text;
        }
    }

    void AddressAnswers::Give(int64_t accountId, std::wstring const& address, Answer answer)
    {
        m_pending[{ accountId, Lower(address) }] = answer;
    }

    void AddressAnswers::Forget(std::wstring const& address)
    {
        std::erase_if(m_pending, [&](auto const& entry) { return entry.first.second == Lower(address); });
    }

    AddressReview AddressAnswers::Review(int64_t accountId, std::vector<std::pair<std::wstring, int>> const& suggested,
                                         std::vector<std::wstring> const& dismissed)
    {
        auto has = [](auto const& list, std::wstring const& address, auto key)
        {
            return std::any_of(list.begin(), list.end(), [&](auto const& item) { return Lower(key(item)) == address; });
        };
        auto first = [](auto const& item) -> std::wstring const& { return item.first; };
        auto self = [](auto const& item) -> std::wstring const& { return item; };

        auto waiting = suggested;
        auto said = dismissed;
        for (auto it = m_pending.begin(); it != m_pending.end();)
        {
            auto const& [account, address] = it->first;
            if (account != accountId)
            {
                ++it;
                continue;
            }
            bool taken = false;
            switch (it->second)
            {
            case Answer::ShowApart:
                // Taken once it is an identity, no longer suggested.
                taken = !has(suggested, address, first);
                std::erase_if(waiting, [&](auto const& s) { return Lower(s.first) == address; });
                break;
            case Answer::NotMine:
                taken = has(dismissed, address, self);
                std::erase_if(waiting, [&](auto const& s) { return Lower(s.first) == address; });
                if (!taken) said.push_back(address);
                break;
            case Answer::Undo:
                taken = !has(dismissed, address, self);
                std::erase_if(said, [&](auto const& d) { return Lower(d) == address; });
                break;
            }
            it = taken ? m_pending.erase(it) : std::next(it);
        }
        return ReviewAddresses(waiting, said);
    }
}
