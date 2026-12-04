#include <algorithm>
#include "Test.h"
#include "ScriptedTransport.h"
#include "Identities/Identities.h"
#include "Store/MailStore.h"
#include "Sync/Sync.h"

using namespace Kabelpost::Core;
using Testing::ScriptedTransport;

namespace
{
    struct Mailbox
    {
        Store::MailStore Store{ L":memory:", false };
        int64_t AccountId{ 0 };
        Store::FolderRecord Inbox;
        Store::FolderRecord Sent;
        Store::FolderRecord Drafts;
        uint32_t NextUid{ 1 };

        Mailbox()
        {
            Store::AccountRecord account;
            account.Address = L"you@outlook.com";
            account.ImapHost = "imap.example.com";
            account.UserName = "you@outlook.com";
            AccountId = Store.SaveAccount(account);
            Store::FolderRecord inbox, sent, drafts;
            inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
            sent.RawName = "Sent"; sent.Name = L"Sent"; sent.Role = "sent";
            drafts.RawName = "Drafts"; drafts.Name = L"Drafts"; drafts.Role = "drafts";
            Store.ReplaceFolders(AccountId, { inbox, sent, drafts });
            for (auto const& f : Store.Folders(AccountId))
            {
                if (f.Role == "inbox") Inbox = f;
                if (f.Role == "sent") Sent = f;
                if (f.Role == "drafts") Drafts = f;
            }
        }

        /// Stores a message as the sync would, from its headers.
        void Add(Store::FolderRecord const& folder, std::string const& headers, bool seen = false)
        {
            Imap::FetchedMessage fetched;
            fetched.Uid = NextUid++;
            fetched.Content = headers + "\r\n";
            if (seen) fetched.Flags.push_back("\\Seen");
            fetched.InternalDate = 1794229500 + fetched.Uid;
            Store.AddMessages(folder.Id, { Sync::FromHeaders(fetched) });
        }

        int64_t AddAlias(std::wstring const& address, bool hide = true)
        {
            Store::IdentityRecord identity;
            identity.AccountId = AccountId;
            identity.Address = address;
            identity.HideInPrimary = hide;
            return Store.SaveIdentity(identity);
        }

        /// What is suggested, each address's mail shown on the server to
        /// have come in through it - for the rules before that look.
        std::vector<std::pair<std::wstring, int>> Suggested(int minMessages = 1, int limit = 50)
        {
            for (auto const& c : Store.SuggestionsToCheck(AccountId, 100))
                Store.SaveSuggestionCheck(AccountId, c.Address, c.Count, 1, 1);
            return Store.SuggestedIdentities(AccountId, minMessages, limit);
        }

        std::vector<std::wstring> Subjects(std::wstring const& address, Store::FolderRecord const& folder)
        {
            auto filter = Store.FilterFor(address, folder);
            std::vector<std::wstring> subjects;
            for (auto const& m : Store.Messages(folder.Id, 50, 0, &filter)) subjects.push_back(m.Subject);
            std::sort(subjects.begin(), subjects.end());
            return subjects;
        }
    };
}

TEST(Identities_AddressesFromHeaders)
{
    auto headers = Mime::Parse(
        "Delivered-To: you@outlook.com\r\n"
        "X-Original-To: Watt@Nagel.se\r\n"
        "From: Bo <bo@example.se>\r\n"
        "Reply-To: lista@example.se\r\n"
        "To: watt@nagel.se, Cia <cia@example.se>\r\n"
        "Cc: dan@example.se\r\n\r\n");
    auto addresses = Identities::AddressesOf(headers);
    auto has = [&](std::wstring const& a, char kind)
    {
        return std::any_of(addresses.begin(), addresses.end(), [&](auto const& x) { return x.Address == a && x.Kind == kind; });
    };
    CHECK(has(L"you@outlook.com", 'd'));
    CHECK(has(L"watt@nagel.se", 'd')); // lower case
    CHECK(has(L"watt@nagel.se", 't'));
    CHECK(has(L"cia@example.se", 't'));
    CHECK(has(L"dan@example.se", 't'));
    CHECK(has(L"bo@example.se", 'f'));
    CHECK(has(L"lista@example.se", 'f'));
    CHECK_EQ(size_t{ 7 }, addresses.size());

    // A list's own address, kind 'l'.
    auto list = Identities::AddressesOf(Mime::Parse(
        "List-Post: <mailto:Alla@Example.se>, <https://groups.example/alla>\r\n\r\n"));
    CHECK_EQ(size_t{ 1 }, list.size());
    CHECK(list[0].Address == L"alla@example.se" && list[0].Kind == 'l');
    CHECK(Identities::AddressesOf(Mime::Parse("List-Post: NO\r\n\r\n")).empty());

    CHECK(Identities::IsList(Mime::Parse("List-Id: <x.example.se>\r\n\r\n")));
    CHECK(Identities::IsList(Mime::Parse("Precedence: bulk\r\n\r\n")));
    CHECK(!Identities::IsList(headers));
}

TEST(Identities_ForwardedMailHasItsOwnFolders)
{
    Mailbox box;
    box.Add(box.Inbox, "From: bo@example.se\r\nTo: you@outlook.com\r\nSubject: Own");
    box.Add(box.Inbox, "From: bo@example.se\r\nTo: watt@nagel.se\r\nSubject: Forwarded", false);
    box.Add(box.Inbox, "From: cia@example.se\r\nTo: watt@nagel.se, you@outlook.com\r\nSubject: Both");
    box.Add(box.Sent, "From: you@outlook.com\r\nReply-To: watt@nagel.se\r\nTo: bo@example.se\r\nSubject: As alias", true);
    box.Add(box.Sent, "From: you@outlook.com\r\nTo: bo@example.se\r\nSubject: As self", true);

    // Before the alias is an identity, everything is the account's.
    CHECK_EQ(size_t{ 3 }, box.Subjects(L"you@outlook.com", box.Inbox).size());

    box.AddAlias(L"Watt@nagel.se");
    CHECK((std::vector<std::wstring>{ L"Both", L"Own" }) == box.Subjects(L"you@outlook.com", box.Inbox));
    CHECK((std::vector<std::wstring>{ L"Both", L"Forwarded" }) == box.Subjects(L"watt@nagel.se", box.Inbox));
    CHECK((std::vector<std::wstring>{ L"As self" }) == box.Subjects(L"you@outlook.com", box.Sent));
    CHECK((std::vector<std::wstring>{ L"As alias" }) == box.Subjects(L"watt@nagel.se", box.Sent));

    // Drafts go by who writes them, as Sent: one to the forwarded address
    // is still the account's own draft.
    box.Add(box.Drafts, "From: you@outlook.com\r\nTo: watt@nagel.se\r\nSubject: Draft to alias", true);
    box.Add(box.Drafts, "From: watt@nagel.se\r\nTo: bo@example.se\r\nSubject: Draft as alias", true);
    CHECK((std::vector<std::wstring>{ L"Draft to alias" }) == box.Subjects(L"you@outlook.com", box.Drafts));
    CHECK((std::vector<std::wstring>{ L"Draft as alias" }) == box.Subjects(L"watt@nagel.se", box.Drafts));
    auto filter = box.Store.FilterFor(L"you@outlook.com", box.Drafts);
    CHECK_EQ(1, box.Store.Count(box.Drafts.Id, filter).first);

    // The left side: the account, then its forwarded address with its own
    // unread counts.
    auto summary = box.Store.Summary(10);
    CHECK_EQ(size_t{ 2 }, summary.Identities.size());
    auto const& alias = summary.Identities[1];
    CHECK(alias.Kind == IdentityKind::Forwarded);
    CHECK_EQ(std::wstring(L"you@outlook.com"), alias.Via);
    CHECK_EQ(2, alias.Unread());
    CHECK_EQ(2, summary.Identities[0].Unread()); // Own and Both
    // The panel's latest mail says which address it came to.
    int forwarded = 0;
    for (auto const& m : summary.Latest) forwarded += m.Identity == L"watt@nagel.se";
    CHECK(forwarded >= 1);

    // Kept together, if the user prefers.
    box.AddAlias(L"watt@nagel.se", false);
    CHECK_EQ(size_t{ 3 }, box.Subjects(L"you@outlook.com", box.Inbox).size());
}

TEST(Identities_SuggestsAddressesMailIsForwardedFrom)
{
    Mailbox box;
    box.Add(box.Inbox, "From: a@shop.example\r\nTo: watt@nagel.se\r\nSubject: 1");
    box.Add(box.Inbox, "From: b@bank.example\r\nTo: watt@nagel.se\r\nSubject: 2");
    box.Add(box.Inbox, "From: c@club.example\r\nTo: watt@nagel.se\r\nSubject: 3");
    // A list's To says nothing; nor does one sender writing to itself.
    for (int i = 0; i < 4; ++i)
        box.Add(box.Inbox, "From: news@list.example\r\nTo: members@list.example\r\nList-Id: <l.example>\r\nSubject: n");
    for (int i = 0; i < 4; ++i)
        box.Add(box.Inbox, "From: promo@one.example\r\nTo: promo@one.example\r\nSubject: p");
    // Mail to the account's own address with others in To is no sign.
    for (int i = 0; i < 4; ++i)
        box.Add(box.Inbox, "From: x" + std::to_string(i) + "@ex.example\r\nTo: you@outlook.com, team@ex.example\r\nSubject: t");

    auto found = box.Suggested();
    CHECK_EQ(size_t{ 1 }, found.size());
    CHECK_EQ(std::wstring(L"watt@nagel.se"), found[0].first);
    CHECK_EQ(3, found[0].second);

    box.Store.DismissIdentity(box.AccountId, L"WATT@nagel.se");
    CHECK(box.Suggested().empty());

    // Said no to: listed to be looked over, and taken back, suggested again.
    auto dismissed = box.Store.DismissedIdentities(box.AccountId);
    CHECK_EQ(size_t{ 1 }, dismissed.size());
    CHECK(dismissed[0] == L"watt@nagel.se");
    box.Store.UndismissIdentity(box.AccountId, L"Watt@Nagel.se");
    CHECK(box.Store.DismissedIdentities(box.AccountId).empty());
    CHECK_EQ(size_t{ 1 }, box.Suggested().size());
}

TEST(Identities_EveryoneOnABigMailIsNotSuggested)
{
    // Mail to a crowd the user got by Bcc or through a group: each of them
    // is one of many, not an address of the user's.
    Mailbox box;
    std::string crowd = "To: ";
    for (int p = 0; p < 40; ++p) crowd += (p ? ", p" : "p") + std::to_string(p) + "@gmail.example";
    for (int i = 0; i < 3; ++i)
        box.Add(box.Inbox, "From: s" + std::to_string(i) + "@school.example\r\n" + crowd + "\r\nSubject: everyone");
    CHECK(box.Suggested().empty());

    // A few on To is still mail to them; so is one naming the address in
    // a delivery header however many it was written to.
    for (int i = 0; i < 3; ++i)
        box.Add(box.Inbox, "From: s" + std::to_string(i) + "@shop.example\r\nTo: watt@nagel.se, bo@nagel.se, eva@nagel.se\r\nSubject: few");
    for (int i = 0; i < 3; ++i)
        box.Add(box.Inbox, "From: s" + std::to_string(i) + "@club.example\r\nX-Original-To: kim@nagel.se\r\n" + crowd +
                               "\r\nSubject: delivered");
    auto found = box.Suggested();
    CHECK_EQ(size_t{ 4 }, found.size());
    CHECK(std::none_of(found.begin(), found.end(), [](auto const& f) { return f.first.ends_with(L"@gmail.example"); }));
    CHECK(std::any_of(found.begin(), found.end(), [](auto const& f) { return f.first == L"kim@nagel.se"; }));
}

TEST(Identities_SomeoneTheUserWritesToIsNotSuggested)
{
    Mailbox box;
    for (int i = 0; i < 3; ++i)
        box.Add(box.Inbox, "From: s" + std::to_string(i) + "@example.se\r\nTo: friend@gmail.example\r\nSubject: copied");
    CHECK_EQ(size_t{ 1 }, box.Suggested().size());
    box.Add(box.Sent, "From: you@outlook.com\r\nTo: friend@gmail.example\r\nSubject: hi", true);
    CHECK_EQ(size_t{ 1 }, box.Suggested().size()); // once could be a test
    box.Add(box.Sent, "From: you@outlook.com\r\nTo: Friend <FRIEND@gmail.example>\r\nSubject: hi again", true);
    CHECK(box.Suggested().empty());
}

TEST(Identities_AllSuggestionsAreListed)
{
    // More than the bar asks about at once: all of them, most mail first.
    Mailbox box;
    for (int a = 0; a < 7; ++a)
        for (int i = 0; i < 3 + a; ++i)
            box.Add(box.Inbox, "From: s" + std::to_string(i) + "@shop.example\r\nTo: alias" + std::to_string(a) +
                                   "@nagel.se\r\nSubject: s");
    auto found = box.Suggested();
    CHECK_EQ(size_t{ 7 }, found.size());
    CHECK(found[0].first == L"alias6@nagel.se");
    CHECK_EQ(9, found[0].second);
    CHECK_EQ(size_t{ 2 }, box.Suggested(3, 2).size());
}

TEST(Identities_SomeoneWhoWritesIsNotSuggested)
{
    // Mail to a friend the user was copied in on (Bcc) looks forwarded -
    // but the friend writes to the user too: a person, not an address.
    Mailbox box;
    for (int i = 0; i < 3; ++i)
        box.Add(box.Inbox, "From: s" + std::to_string(i) + "@example.se\r\nTo: friend@gmail.example\r\nSubject: copied");
    CHECK_EQ(size_t{ 1 }, box.Suggested().size());
    box.Add(box.Inbox, "From: Friend <friend@gmail.example>\r\nTo: you@outlook.com\r\nMessage-ID: <a@gmail.example>\r\nSubject: hi");
    CHECK_EQ(size_t{ 1 }, box.Suggested().size()); // once could be anything
    // Sent is not where mail from others is kept: it does not count.
    box.Add(box.Sent, "From: Friend <friend@gmail.example>\r\nTo: you@outlook.com\r\nSubject: in Sent");
    CHECK_EQ(size_t{ 1 }, box.Suggested().size());
    // The same message in two folders (a label, Gmail's All Mail) is once.
    box.Add(box.Inbox, "From: Friend <friend@gmail.example>\r\nTo: you@outlook.com\r\nMessage-ID: <a@gmail.example>\r\nSubject: hi");
    CHECK_EQ(size_t{ 1 }, box.Suggested().size());
    box.Add(box.Inbox, "From: Friend <FRIEND@gmail.example>\r\nTo: you@outlook.com\r\nSubject: hi again");
    CHECK(box.Suggested().empty());
}

TEST(Identities_AGroupIsNotSuggested)
{
    // A group the user is in: most of its mail comes with the list's
    // headers, some without - which alone would look forwarded.
    Mailbox box;
    for (int i = 0; i < 4; ++i)
        box.Add(box.Inbox, "From: p" + std::to_string(i) + "@parents.example\r\nTo: alla@school.example\r\nSubject: plain");
    CHECK_EQ(size_t{ 1 }, box.Suggested().size());

    box.Add(box.Inbox, "From: q@parents.example\r\nTo: alla@school.example\r\nList-Id: <alla.school.example>\r\n"
                       "List-Post: <mailto:alla@school.example>\r\nSubject: via the group");
    CHECK(box.Suggested().empty());

    // A newsletter to a forwarded address of the user's names no List-Post
    // of that address: it is still suggested.
    for (int i = 0; i < 3; ++i)
        box.Add(box.Inbox, "From: s" + std::to_string(i) + "@shop.example\r\nTo: watt@nagel.se\r\nSubject: s");
    box.Add(box.Inbox, "From: news@shop.example\r\nTo: watt@nagel.se\r\nList-Unsubscribe: <mailto:u@shop.example>\r\nSubject: n");
    auto found = box.Suggested();
    CHECK_EQ(size_t{ 1 }, found.size());
    CHECK(found[0].first == L"watt@nagel.se");
}

TEST(Identities_CameThrough)
{
    auto headers = [](std::string text) { return Identities::HeadersOf(text + "\r\n\r\n"); };
    // Forwarded by Outlook.com, by a forwarding service, by a mail server.
    CHECK(Identities::CameThrough(headers("X-Forwarded-For: me@rabattrappan.example you@outlook.com"),
                                  L"me@rabattrappan.example"));
    CHECK(Identities::CameThrough(headers("Received: from mx.example by fwd.example with ESMTPS id 1\r\n"
                                          "\tfor <Watt@Nagel.se>; Mon, 9 Nov 2026 10:00:00 +0000"),
                                  L"watt@nagel.se"));
    CHECK(Identities::CameThrough(headers("X-Original-To: watt@nagel.se"), L"watt@nagel.se"));
    CHECK(Identities::CameThrough(headers("Delivered-To: <watt@nagel.se>"), L"watt@nagel.se"));
    // By Bcc or as a group's member: taken for the user's own address.
    CHECK(!Identities::CameThrough(headers("To: alla@school.example\r\nDelivered-To: you@gmail.example\r\n"
                                           "Received: by mx.google.example for <you@gmail.example>; date"),
                                   L"alla@school.example"));
    // Only the whole address.
    CHECK(!Identities::CameThrough(headers("X-Original-To: watt@nagel.se.example"), L"watt@nagel.se"));
    CHECK(!Identities::CameThrough(headers("Received: from watt@nagel.se by x for <you@x.example>"), L"watt@nagel.se"));
}

TEST(Identities_OnlyAddressesMailCameThroughAreSuggested)
{
    Mailbox box;
    for (int i = 0; i < 3; ++i)
        box.Add(box.Inbox, "From: s" + std::to_string(i) + "@shop.example\r\nTo: watt@nagel.se\r\nSubject: s");
    box.Add(box.Inbox, "From: a@shop.example\r\nTo: me@rabattrappan.example\r\nSubject: one");

    // Not looked at yet: not suggested, but to be looked at - the newest
    // first, at most as many as asked.
    CHECK(box.Store.SuggestedIdentities(box.AccountId).empty());
    auto toCheck = box.Store.SuggestionsToCheck(box.AccountId, 20, 2);
    CHECK_EQ(size_t{ 2 }, toCheck.size());
    CHECK(toCheck[0].Address == L"watt@nagel.se" && toCheck[0].Count == 3);
    CHECK_EQ(size_t{ 2 }, toCheck[0].Messages.size());
    CHECK_EQ(uint32_t{ 3 }, toCheck[0].Messages[0].Uid);
    CHECK_EQ(box.Inbox.Id, toCheck[0].Messages[0].FolderId);

    // Its mail did not come through it (a group, Bcc): not suggested, and
    // not looked at again until it has twice the mail.
    box.Store.SaveSuggestionCheck(box.AccountId, L"watt@nagel.se", 3, 3, 1);
    // One message, which did: suggested - one is enough when it shows.
    box.Store.SaveSuggestionCheck(box.AccountId, L"me@rabattrappan.example", 1, 1, 1);
    auto found = box.Store.SuggestedIdentities(box.AccountId);
    CHECK_EQ(size_t{ 1 }, found.size());
    CHECK(found[0].first == L"me@rabattrappan.example");
    CHECK(box.Store.SuggestionsToCheck(box.AccountId).empty());
    for (int i = 0; i < 3; ++i)
        box.Add(box.Inbox, "From: t" + std::to_string(i) + "@shop.example\r\nTo: watt@nagel.se\r\nSubject: t");
    toCheck = box.Store.SuggestionsToCheck(box.AccountId);
    CHECK_EQ(size_t{ 1 }, toCheck.size());
    CHECK(toCheck[0].Address == L"watt@nagel.se" && toCheck[0].Count == 6);

    // Half of it did: suggested.
    box.Store.SaveSuggestionCheck(box.AccountId, L"watt@nagel.se", 6, 6, 3);
    CHECK_EQ(size_t{ 2 }, box.Store.SuggestedIdentities(box.AccountId).size());
}

TEST(Sync_LooksAtHowSuggestedMailCame)
{
    Mailbox box;
    box.Add(box.Inbox, "From: a@shop.example\r\nTo: me@rabattrappan.example\r\nSubject: one");
    box.Add(box.Inbox, "From: b@shop.example\r\nTo: alla@school.example\r\nSubject: group");

    std::string forwarded = "Received: from mx.example by fwd.example\r\n\tfor <me@rabattrappan.example>; date\r\n\r\n";
    std::string group = "Received: by mx.example for <you@outlook.com>; date\r\n\r\n";
    std::string fields = "BODY[HEADER.FIELDS (" + std::string(Identities::TraceFields) + ")] ";
    ScriptedTransport t("* 2 EXISTS\r\nk1 OK [READ-WRITE] SELECT done\r\n"
                        "* 1 FETCH (UID 1 " + fields + "{" + std::to_string(forwarded.size()) + "}\r\n" + forwarded + ")\r\n"
                        "* 2 FETCH (UID 2 " + fields + "{" + std::to_string(group.size()) + "}\r\n" + group + ")\r\n"
                        "k2 OK FETCH done\r\n");
    Imap::Session session(t);
    CHECK_EQ(2, Sync::CheckSuggestions(session, box.Store, box.AccountId, 20));
    CHECK(t.Written.find("k2 UID FETCH 1:2 (UID BODY.PEEK[HEADER.FIELDS (RECEIVED ") != std::string::npos);

    auto found = box.Store.SuggestedIdentities(box.AccountId);
    CHECK_EQ(size_t{ 1 }, found.size());
    CHECK(found[0].first == L"me@rabattrappan.example");
    // Both looked at: nothing more to fetch.
    CHECK_EQ(0, Sync::CheckSuggestions(session, box.Store, box.AccountId, 20));
}

TEST(Identities_RepliesComeFromTheAddressMailCameTo)
{
    Mailbox box;
    box.Add(box.Inbox, "Delivered-To: you@outlook.com\r\nX-Original-To: watt@nagel.se\r\nFrom: bo@example.se\r\nTo: Watt <watt@nagel.se>\r\nSubject: x");
    auto id = box.AddAlias(L"watt@nagel.se");
    auto message = box.Store.Messages(box.Inbox.Id, 1)[0];
    auto identity = box.Store.IdentityOf(message.Id);
    CHECK(identity.has_value());
    CHECK_EQ(id, identity->Id);
}

TEST(Sync_CollectsAddressesOfOlderMail)
{
    Mailbox box;
    // Three messages from before addresses were kept: one with its body
    // here, one only on the server, one gone from the server meanwhile.
    Store::MessageRecord a, b, c;
    a.Uid = 1; a.Subject = L"Body here"; a.Received = 3;
    b.Uid = 2; b.Subject = L"Headers only"; b.Received = 2;
    c.Uid = 3; c.Subject = L"Gone"; c.Received = 1;
    box.Store.AddMessages(box.Inbox.Id, { a, b, c });
    for (auto const& m : box.Store.Messages(box.Inbox.Id, 5))
        if (m.Uid == 1) box.Store.SaveBody(m.Id, "To: watt@nagel.se\r\nFrom: q@example.se\r\n\r\nbody", L"", false);
    box.Store.MarkUnaddressed(box.Inbox.Id);
    CHECK_EQ(size_t{ 3 }, box.Store.Unaddressed(box.Inbox.Id, 10).size());

    std::string headers = "To: watt@nagel.se\r\nFrom: r@example.se\r\n\r\n";
    ScriptedTransport t("* 1 FETCH (UID 2 FLAGS () INTERNALDATE \"9-Nov-2026 10:00:00 +0000\" RFC822.SIZE 100 "
                        "BODY[HEADER.FIELDS (TO FROM)] {" + std::to_string(headers.size()) + "}\r\n" + headers + ")\r\n"
                        "k1 OK FETCH done\r\n");
    Imap::Session session(t);
    CHECK_EQ(3, Sync::CollectAddresses(session, box.Store, box.Inbox, 10));
    CHECK(t.Written.starts_with("k1 UID FETCH 2:3 "));
    CHECK(box.Store.Unaddressed(box.Inbox.Id, 10).empty());

    box.AddAlias(L"watt@nagel.se");
    CHECK((std::vector<std::wstring>{ L"Body here", L"Headers only" }) == box.Subjects(L"watt@nagel.se", box.Inbox));
}

TEST(Sync_KeepsTheBrandOfMailThatPassedDmarc)
{
    Mailbox box;
    // As it comes: the receiving server's verdict among its headers.
    box.Add(box.Inbox, "Authentication-Results: mx.google.com; dmarc=pass (p=REJECT) header.from=linkedin.com\r\n"
                       "From: LinkedIn <jobs-noreply@linkedin.com>\r\nSubject: Jobs\r\n");
    box.Add(box.Inbox, "Authentication-Results: mx.google.com; dmarc=fail header.from=bank.example\r\n"
                       "From: Bank <info@bank.example>\r\nSubject: Forged\r\n");
    box.Add(box.Inbox, "From: Anna <anna@example.se>\r\nSubject: Hej\r\n");
    std::map<std::wstring, std::optional<std::string>> brands;
    for (auto const& m : box.Store.Messages(box.Inbox.Id, 10)) brands[m.Subject] = m.Brand;
    CHECK(brands[L"Jobs"] == std::optional<std::string>("linkedin.com"));
    CHECK(brands[L"Forged"] == std::optional<std::string>(""));
    CHECK(brands[L"Hej"] == std::optional<std::string>(""));
    CHECK(box.Store.Unbranded(box.Inbox.Id, 10).empty());

    // Stored before brands were kept: told from the body where it is here,
    // otherwise from the server's headers; one gone from the server has none.
    Store::MessageRecord a, b, c;
    a.Uid = 11; a.Subject = L"Body here"; a.Received = 3; a.FromAddress = L"news@shop.example";
    b.Uid = 12; b.Subject = L"Headers only"; b.Received = 2; b.FromAddress = L"jobs@linkedin.com";
    c.Uid = 13; c.Subject = L"Gone"; c.Received = 1; c.FromAddress = L"x@example.se";
    box.Store.AddMessages(box.Inbox.Id, { a, b, c });
    // A record stored without a brand has none; the upgrade leaves those
    // stored before not looked at, as MarkUnbranded does.
    CHECK(box.Store.Unbranded(box.Inbox.Id, 10).empty());
    box.Store.MarkUnbranded(box.Inbox.Id);
    CHECK_EQ(size_t{ 6 }, box.Store.Unbranded(box.Inbox.Id, 10).size());
    for (auto const& m : box.Store.Messages(box.Inbox.Id, 10))
    {
        if (m.Uid < 11) box.Store.SetBrand(m.Id, m.Subject == L"Jobs" ? "linkedin.com" : "");
        if (m.Uid == 11)
            box.Store.SaveBody(m.Id, "Authentication-Results: mx.example; dmarc=pass header.from=shop.example\r\n"
                                     "From: news@shop.example\r\n\r\nbody", L"", false);
    }
    CHECK_EQ(size_t{ 3 }, box.Store.Unbranded(box.Inbox.Id, 10).size());

    std::string headers = "Authentication-Results: mx.google.com; dmarc=pass header.from=linkedin.com\r\n"
                          "From: jobs@linkedin.com\r\n\r\n";
    ScriptedTransport t("* 1 FETCH (UID 12 BODY[HEADER.FIELDS (FROM AUTHENTICATION-RESULTS)] {" +
                        std::to_string(headers.size()) + "}\r\n" + headers + ")\r\n"
                        "k1 OK FETCH done\r\n");
    Imap::Session session(t);
    CHECK_EQ(3, Sync::CollectBrands(session, box.Store, box.Inbox, 10));
    CHECK(t.Written.starts_with("k1 UID FETCH 12:13 (UID BODY.PEEK[HEADER.FIELDS (FROM AUTHENTICATION-RESULTS)])"));
    CHECK(box.Store.Unbranded(box.Inbox.Id, 10).empty());
    for (auto const& m : box.Store.Messages(box.Inbox.Id, 10)) brands[m.Subject] = m.Brand;
    CHECK(brands[L"Body here"] == std::optional<std::string>("shop.example"));
    CHECK(brands[L"Headers only"] == std::optional<std::string>("linkedin.com"));
    CHECK(brands[L"Gone"] == std::optional<std::string>(""));
}
