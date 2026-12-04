#include "Test.h"
#include "ScriptedTransport.h"
#include "Store/MailStore.h"
#include "Search/Query.h"
#include "Sync/Sync.h"
#include "Mime/Draft.h"

using namespace Kabelpost::Core;
using Testing::ScriptedTransport;

namespace
{
    int64_t AddAccount(Store::MailStore& store)
    {
        Store::AccountRecord account;
        account.Address = L"alex@example.com";
        account.DisplayName = L"Alex";
        account.ImapHost = "imap.example.com";
        account.UserName = "alex@example.com";
        return store.SaveAccount(account);
    }

    std::string Headers(std::string const& from, std::string const& subject)
    {
        return "Date: Mon, 9 Nov 2026 11:05:21 +0000\r\nFrom: " + from + "\r\nTo: alex@example.com\r\nSubject: " +
               subject + "\r\nContent-Type: text/plain\r\n\r\n";
    }

    std::string Literal(std::string const& text)
    {
        return "{" + std::to_string(text.size()) + "}\r\n" + text;
    }
}

TEST(Store_AccountsFoldersMessages)
{
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);
    CHECK_EQ(accountId, AddAccount(store)); // same address: the same account

    Store::FolderRecord inbox, sent;
    inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
    sent.RawName = "Skickat"; sent.Name = L"Skickat"; sent.Role = "sent";
    CHECK(store.ReplaceFolders(accountId, { inbox, sent }));
    auto folders = store.Folders(accountId);
    CHECK_EQ(size_t{ 2 }, folders.size());

    // The same list again changes nothing the left side shows; a role given
    // or taken does.
    CHECK(!store.ReplaceFolders(accountId, { inbox, sent }));
    auto label = sent;
    label.Role.clear();
    CHECK(store.ReplaceFolders(accountId, { inbox, label }));
    CHECK(store.ReplaceFolders(accountId, { inbox, sent }));

    Store::MessageRecord a, b;
    a.Uid = 1; a.Subject = L"Första"; a.Received = 100; a.Seen = true;
    b.Uid = 2; b.Subject = L"Andra"; b.Received = 200;
    store.AddMessages(folders[0].Id, { a, b });
    CHECK_EQ(uint32_t{ 2 }, store.MaxUid(folders[0].Id));

    auto list = store.Messages(folders[0].Id, 10);
    CHECK_EQ(std::wstring(L"Andra"), list[0].Subject); // newest first
    CHECK_EQ(1, store.Folder(folders[0].Id, true)->Unread);

    // A flag change from the server updates; the preview is not lost.
    store.SaveBody(list[1].Id, "raw", L"preview text", false);
    a.Seen = false;
    store.AddMessages(folders[0].Id, { a });
    auto again = store.Message(list[1].Id).value();
    CHECK(!again.Seen);
    CHECK_EQ(std::wstring(L"preview text"), again.Preview);
    CHECK(again.HasBody);
    CHECK_EQ(std::string("raw"), store.Body(again.Id).value());

    // A folder gone from the server goes from the store, messages and all.
    store.ReplaceFolders(accountId, { sent });
    CHECK_EQ(size_t{ 1 }, store.Folders(accountId).size());
    CHECK(!store.Message(again.Id).has_value());
}

TEST(Store_SummaryForTheUi)
{
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);
    Store::FolderRecord inbox;
    inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
    Store::FolderRecord project;
    project.RawName = "Projekt/Kabelpost"; project.Name = L"Projekt/Kabelpost";
    store.ReplaceFolders(accountId, { inbox, project });

    Store::MessageRecord m;
    m.Uid = 7; m.FromName = L"Anna Lind"; m.Subject = L"Hej"; m.Received = 500;
    store.AddMessages(store.Folders(accountId)[0].Id, { m });

    auto summary = store.Summary(10);
    CHECK_EQ(size_t{ 1 }, summary.Identities.size());
    CHECK_EQ(std::wstring(L"alex@example.com"), summary.Identities[0].Address);
    CHECK_EQ(std::wstring(L"inbox"), summary.Identities[0].Folders[0].Key);
    CHECK_EQ(1, summary.Identities[0].Folders[0].Unread);
    CHECK_EQ(std::wstring(L"Kabelpost"), summary.Identities[0].Folders[1].Name); // the path's last part
    CHECK_EQ(size_t{ 1 }, summary.Latest.size());
    CHECK_EQ(std::wstring(L"Anna Lind"), summary.Latest[0].From);
    CHECK(summary.Latest[0].Unread);

    CHECK(store.FindFolder(L"ALEX@example.com", "inbox").has_value()); // addresses ignore case
    CHECK(store.FindFolder(L"alex@example.com", "Projekt/Kabelpost").has_value());
}

TEST(Sync_FirstRunThenOnlyNewMail)
{
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);

    std::string h1 = Headers("Anna Lind <anna@example.se>", "=?utf-8?q?M=C3=B6te?=");
    std::string h2 = Headers("GitHub <noreply@example.com>", "Issue");
    std::string body2 = "From: GitHub <noreply@example.com>\r\nSubject: Issue\r\n"
                        "Content-Type: text/html; charset=utf-8\r\n\r\n<p>New &amp; <b>shiny</b></p>\r\n";

    ScriptedTransport first(
        "* OK [CAPABILITY IMAP4rev1] ready\r\n"
        "* LIST (\\HasNoChildren) \"/\" INBOX\r\n"
        "k1 OK\r\n"
        "* 2 EXISTS\r\n"
        "* OK [UIDVALIDITY 9] x\r\n"
        "* OK [UIDNEXT 12] x\r\n"
        "k2 OK\r\n"
        "* 1 FETCH (UID 10 FLAGS (\\Seen) INTERNALDATE \"09-Nov-2026 11:05:21 +0000\" RFC822.SIZE 100 "
        "BODY[HEADER.FIELDS (DATE)] " + Literal(h1) + ")\r\n"
        "* 2 FETCH (UID 11 FLAGS () INTERNALDATE \"09-Nov-2026 12:05:21 +0000\" RFC822.SIZE 200 "
        "BODY[HEADER.FIELDS (DATE)] " + Literal(h2) + ")\r\n"
        "k3 OK\r\n"
        "* 2 FETCH (UID 11 BODY[] " + Literal(body2) + ")\r\n"
        "k4 OK\r\n"
        "* 1 FETCH (UID 10 BODY[] " + Literal(h1 + "Hej!\r\n> gammalt citat\r\n") + ")\r\n"
        "k5 OK\r\n");
    Imap::Session session(first);
    session.ReadGreeting();

    Sync::Options options;
    options.InitialMessages = 50;
    options.BackfillBatch = 0;
    auto result = Sync::SyncAccount(session, store, accountId, options);
    CHECK_EQ(2, result.NewMessages);
    CHECK_EQ(2, result.Bodies);
    CHECK(first.Written.find("FETCH 1:* (UID FLAGS") != std::string::npos);

    auto inbox = store.FindFolder(L"alex@example.com", "inbox").value();
    CHECK_EQ(uint32_t{ 9 }, inbox.UidValidity);
    auto messages = store.Messages(inbox.Id, 10);
    CHECK_EQ(size_t{ 2 }, messages.size());
    CHECK_EQ(std::wstring(L"Issue"), messages[0].Subject);
    CHECK_EQ(std::wstring(L"New & shiny"), messages[0].Preview);
    CHECK_EQ(std::wstring(L"Möte"), messages[1].Subject);
    CHECK_EQ(std::wstring(L"Anna Lind"), messages[1].FromName);
    CHECK(messages[1].Seen);
    CHECK_EQ(std::wstring(L"Hej!"), messages[1].Preview); // the quote is left out

    // Second run: only UIDs above 11 are asked for; the server's "12:*"
    // also returns 11 (the last message), which is ignored.
    std::string h3 = Headers("Kommunen <info@example.se>", "Sophämtning");
    ScriptedTransport second(
        "* OK [CAPABILITY IMAP4rev1] ready\r\n"
        "* LIST (\\HasNoChildren) \"/\" INBOX\r\n"
        "k1 OK\r\n"
        "* 3 EXISTS\r\n"
        "* OK [UIDVALIDITY 9] x\r\n"
        "* OK [UIDNEXT 13] x\r\n"
        "k2 OK\r\n"
        "* 2 FETCH (UID 11 FLAGS () INTERNALDATE \"09-Nov-2026 12:05:21 +0000\" RFC822.SIZE 200 "
        "BODY[HEADER.FIELDS (DATE)] " + Literal(h2) + ")\r\n"
        "* 3 FETCH (UID 12 FLAGS () INTERNALDATE \"09-Nov-2026 13:05:21 +0000\" RFC822.SIZE 300 "
        "BODY[HEADER.FIELDS (DATE)] " + Literal(h3) + ")\r\n"
        "k3 OK\r\n"
        // Meanwhile, elsewhere: 10 was marked unread and 11 read.
        "* 1 FETCH (UID 10 FLAGS ())\r\n"
        "* 2 FETCH (UID 11 FLAGS (\\Seen))\r\n"
        "k4 OK\r\n"
        "* 3 FETCH (UID 12 BODY[] " + Literal(h3 + "Tisdag.\r\n") + ")\r\n"
        "k5 OK\r\n");
    Imap::Session session2(second);
    session2.ReadGreeting();
    result = Sync::SyncAccount(session2, store, accountId, options);
    CHECK_EQ(1, result.NewMessages);
    CHECK(second.Written.find("UID FETCH 12:* (UID FLAGS") != std::string::npos);
    CHECK(second.Written.find("UID FETCH 10:11 (UID FLAGS)") != std::string::npos);
    CHECK_EQ(2, result.FlagChanges);
    messages = store.Messages(inbox.Id, 10);
    CHECK_EQ(size_t{ 3 }, messages.size());
    CHECK(!messages[2].Seen); // UID 10, oldest
    CHECK(messages[1].Seen);  // UID 11
}

TEST(Sync_LocalChangesGoFirstAndSurviveTheRefresh)
{
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);
    Store::FolderRecord inbox;
    inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
    store.ReplaceFolders(accountId, { inbox });
    auto folder = store.Folders(accountId)[0];
    store.SetFolderState(folder.Id, 9, 13);

    Store::MessageRecord a, b, c;
    a.Uid = 10; a.Received = 1;
    b.Uid = 11; b.Received = 2;
    c.Uid = 12; c.Received = 3;
    store.AddMessages(folder.Id, { a, b, c });
    auto byUid = [&](uint32_t uid)
    {
        for (auto const& m : store.Messages(folder.Id, 10))
            if (m.Uid == uid) return m;
        return Store::MessageRecord{};
    };

    // Read here; flagged and unflagged again, which leaves one change.
    store.SetFlag(byUid(10).Id, "seen", true);
    store.SetFlag(byUid(11).Id, "flagged", true);
    store.SetFlag(byUid(11).Id, "flagged", false);
    CHECK(byUid(10).Seen);
    CHECK_EQ(size_t{ 2 }, store.PendingOperations(accountId).size());

    // A refresh before the changes are sent must not undo them.
    CHECK_EQ(0, store.ApplyServerFlags(folder.Id, { { 10, false, false, false } }));
    CHECK(byUid(10).Seen);

    // Sent first, then the refresh: 12 is gone from the server.
    ScriptedTransport t("* OK [CAPABILITY IMAP4rev1] ready\r\n"
                        "* LIST (\\HasNoChildren) \"/\" INBOX\r\n"
                        "k1 OK\r\n"
                        "* 3 EXISTS\r\n"
                        "* OK [UIDVALIDITY 9] x\r\n"
                        "k2 OK\r\n"
                        "k3 OK\r\n"
                        "k4 OK\r\n"
                        "* 2 EXISTS\r\n"
                        "* OK [UIDVALIDITY 9] x\r\n"
                        "* OK [UIDNEXT 13] x\r\n"
                        "k5 OK\r\n"
                        "* 1 FETCH (UID 10 FLAGS (\\Seen))\r\n"
                        "* 2 FETCH (UID 11 FLAGS ())\r\n"
                        "k6 OK\r\n");
    Imap::Session session(t);
    session.ReadGreeting();
    Sync::Options options;
    options.BodiesPerRun = 0;
    options.BackfillBatch = 0;
    auto result = Sync::SyncAccount(session, store, accountId, options);

    CHECK_EQ(2, result.Applied);
    CHECK(t.Written.find("k3 UID STORE 10 +FLAGS.SILENT (\\Seen)") != std::string::npos);
    CHECK(t.Written.find("k4 UID STORE 11 -FLAGS.SILENT (\\Flagged)") != std::string::npos);
    CHECK(store.PendingOperations(accountId).empty());
    CHECK_EQ(1, result.Removed);
    CHECK_EQ(size_t{ 2 }, store.Messages(folder.Id, 10).size());
    CHECK(byUid(10).Seen);
}

TEST(Sync_NewUidValidityStartsOver)
{
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);
    Store::FolderRecord inbox;
    inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
    store.ReplaceFolders(accountId, { inbox });
    auto stored = store.Folders(accountId)[0];
    store.SetFolderState(stored.Id, 1, 6);
    Store::MessageRecord old;
    old.Uid = 5; old.Subject = L"Old numbering";
    store.AddMessages(stored.Id, { old });

    ScriptedTransport t("* 0 EXISTS\r\n"
                        "* OK [UIDVALIDITY 2] renumbered\r\n"
                        "k1 OK\r\n");
    Imap::Session session(t);
    Sync::SyncFolder(session, store, store.Folder(stored.Id).value());
    CHECK(store.Messages(stored.Id, 10).empty());
    CHECK_EQ(uint32_t{ 2 }, store.Folder(stored.Id)->UidValidity);
}

TEST(Sync_HtmlToText)
{
    CHECK_EQ(std::wstring(L"Hej Anna! Välkommen"),
             Sync::HtmlToText(L"<html><head><style>p{color:red}</style><title>x</title></head>"
                              L"<body><!-- hidden --><p>Hej&nbsp;Anna!</p><p>V&auml;lkommen</p></body></html>"));
    CHECK_EQ(std::wstring(L"a b"), Sync::HtmlToText(L"<td>a</td><td>b</td>"));
    // Inline tags are inside a line: no space where they open or close.
    CHECK_EQ(std::wstring(L"Ember, smoky; x y"),
             Sync::HtmlToText(L"<b>Ember</b>, <span style=\"c\">smoky</span>;<br>x<blockquote>y</blockquote>"));
    CHECK_EQ(std::wstring(L"😀"), Sync::HtmlToText(L"&#x1F600;"));
}

TEST(Sync_AllFoldersOrJustTheInbox)
{
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);

    // Full: the list, the Inbox first, then the rest - not Gmail's All Mail.
    ScriptedTransport full("* OK [CAPABILITY IMAP4rev1] ready\r\n"
                           "* LIST (\\HasNoChildren \\Sent) \"/\" \"Skickat\"\r\n"
                           "* LIST (\\HasNoChildren \\All) \"/\" \"[Gmail]/All Mail\"\r\n"
                           "* LIST (\\HasNoChildren) \"/\" INBOX\r\n"
                           "k1 OK\r\n"
                           "* 0 EXISTS\r\n* OK [UIDVALIDITY 1] x\r\nk2 OK\r\n"
                           "* 0 EXISTS\r\n* OK [UIDVALIDITY 2] x\r\nk3 OK\r\n");
    Imap::Session session(full);
    session.ReadGreeting();
    auto result = Sync::SyncAccount(session, store, accountId);
    CHECK_EQ(2, result.Folders);
    auto inboxAt = full.Written.find("SELECT \"INBOX\"");
    auto sentAt = full.Written.find("SELECT \"Skickat\"");
    CHECK(inboxAt != std::string::npos && sentAt != std::string::npos && inboxAt < sentAt);
    CHECK(full.Written.find("All Mail") == std::string::npos);

    // After IDLE news: no list, the Inbox alone.
    ScriptedTransport quick("* OK [CAPABILITY IMAP4rev1] ready\r\n"
                            "* 0 EXISTS\r\n* OK [UIDVALIDITY 1] x\r\nk1 OK\r\n");
    Imap::Session session2(quick);
    session2.ReadGreeting();
    Sync::Options inboxOnly;
    inboxOnly.AllFolders = false;
    result = Sync::SyncAccount(session2, store, accountId, inboxOnly);
    CHECK_EQ(1, result.Folders);
    CHECK(quick.Written.find("LIST") == std::string::npos);
    CHECK_EQ(std::string("k1 SELECT \"INBOX\"\r\n"), quick.Written);
}

TEST(Store_MoveAndDeleteHideAtOnce)
{
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);
    Store::FolderRecord inbox, trash, archive;
    inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
    trash.RawName = "Papperskorg"; trash.Name = L"Papperskorg"; trash.Role = "trash";
    archive.RawName = "Arkiv"; archive.Name = L"Arkiv"; archive.Role = "archive";
    store.ReplaceFolders(accountId, { inbox, trash, archive });
    auto in = store.FolderWithRole(accountId, "inbox")->Id;
    auto bin = store.FolderWithRole(accountId, "trash")->Id;
    auto arc = store.FolderWithRole(accountId, "archive")->Id;

    Store::MessageRecord a, b;
    a.Uid = 5; a.Received = 1;
    b.Uid = 6; b.Received = 2;
    store.AddMessages(in, { a, b });
    auto list = store.Messages(in, 10);

    store.MoveMessage(list[0].Id, arc);  // UID 6 to the archive
    store.DeleteMessage(list[1].Id);     // UID 5 to the trash
    CHECK(store.Messages(in, 10).empty());
    CHECK_EQ(0, store.Folder(in, true)->Total);
    CHECK_EQ(uint32_t{ 6 }, store.MaxUid(in)); // still known: not fetched again

    auto ops = store.PendingOperations(accountId);
    CHECK_EQ(size_t{ 2 }, ops.size());
    CHECK_EQ(std::string("move"), ops[0].Kind);
    CHECK_EQ(arc, ops[0].TargetFolderId);
    CHECK_EQ(bin, ops[1].TargetFolderId);

    // Deleting what is already in the trash deletes it for good.
    Store::MessageRecord c;
    c.Uid = 9;
    store.AddMessages(bin, { c });
    store.DeleteMessage(store.Messages(bin, 10)[0].Id);
    CHECK_EQ(std::string("expunge"), store.PendingOperations(accountId)[2].Kind);
}

TEST(Sync_MovesGoToTheServerAndRefusalsComeBack)
{
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);
    Store::FolderRecord inbox, archive;
    inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
    archive.RawName = "Arkiv"; archive.Name = L"Arkiv"; archive.Role = "archive";
    store.ReplaceFolders(accountId, { inbox, archive });
    auto in = store.FolderWithRole(accountId, "inbox")->Id;
    auto arc = store.FolderWithRole(accountId, "archive")->Id;
    store.SetFolderState(in, 1, 8);

    Store::MessageRecord a, b;
    a.Uid = 5; a.Received = 1;
    b.Uid = 7; b.Received = 2;
    store.AddMessages(in, { a, b });
    auto list = store.Messages(in, 10);
    store.MoveMessage(list[1].Id, arc); // 5: the server refuses (queued first)
    store.MoveMessage(list[0].Id, arc); // 7: moves

    // No MOVE: COPY, \Deleted, UID EXPUNGE of that message alone.
    ScriptedTransport t("* OK [CAPABILITY IMAP4rev1 UIDPLUS] ready\r\n"
                        "* 2 EXISTS\r\n* OK [UIDVALIDITY 1] x\r\nk1 OK\r\n"   // SELECT INBOX for the queue
                        "k2 OK\r\n"                                          // UID COPY 5
                        "k3 NO [NONEXISTENT] No such message\r\n"            // UID STORE 5
                        "k4 OK\r\n"                                          // UID COPY 7
                        "k5 OK\r\n"                                          // UID STORE 7
                        "k6 OK\r\n"                                          // UID EXPUNGE 7
                        "* 1 EXISTS\r\n* OK [UIDVALIDITY 1] x\r\n* OK [UIDNEXT 8] x\r\nk7 OK\r\n" // SELECT INBOX
                        "* 1 FETCH (UID 5 FLAGS ())\r\nk8 OK\r\n"            // flags 5:7
                        "* 1 EXISTS\r\n* OK [UIDVALIDITY 3] x\r\nk9 OK\r\n"   // SELECT Arkiv (touched)
                        "* 1 FETCH (UID 1 FLAGS () INTERNALDATE \"09-Nov-2026 11:05:21 +0000\" RFC822.SIZE 9 "
                        "BODY[HEADER.FIELDS (DATE)] {13}\r\nSubject: x\r\n\r\n)\r\nk10 OK\r\n");
    Imap::Session session(t);
    session.ReadGreeting();
    Sync::Options options;
    options.AllFolders = false;
    options.BodiesPerRun = options.OtherBodiesPerRun = 0;
    options.BackfillBatch = 0;
    auto result = Sync::SyncAccount(session, store, accountId, options);

    CHECK_EQ(2, result.Applied);
    CHECK(t.Written.find("UID COPY 7 \"Arkiv\"") != std::string::npos);
    CHECK(t.Written.find("UID EXPUNGE 7") != std::string::npos);
    CHECK(t.Written.find("UID EXPUNGE 5") == std::string::npos);
    // 5 was refused and is back; 7 is gone from the Inbox and in the archive.
    auto left = store.Messages(in, 10);
    CHECK_EQ(size_t{ 1 }, left.size());
    CHECK_EQ(uint32_t{ 5 }, left[0].Uid);
    CHECK_EQ(size_t{ 1 }, store.Messages(arc, 10).size());
}

TEST(Search_QueryLanguage)
{
    auto q = Search::Parse(L"möte from:\"Anna Lind\" has:attachment is:unread in:inkorg after:2026-10-01 kl:15");
    CHECK_EQ(size_t{ 2 }, q.Words.size()); // "möte" and "kl:15", which is not a filter
    CHECK_EQ(std::wstring(L"Anna Lind"), q.From[0]);
    CHECK(q.HasAttachment);
    CHECK(q.Unread.value());
    CHECK_EQ(std::string("inbox"), q.In);
    CHECK(q.After.has_value());

    auto match = Search::MatchExpression(q);
    CHECK_EQ(std::wstring(L"\"möte\"* AND \"kl\"* AND \"15\"* AND sender : (\"Anna\"* \"Lind\"*)"), match);

    // Nothing that is FTS5 syntax gets through as syntax.
    CHECK_EQ(std::wstring(L"\"NEAR\"* AND \"a\"*"), Search::MatchExpression(Search::Parse(L"NEAR( a\"")));
    CHECK(Search::Parse(L"from:").Empty());
}

TEST(Search_FindsAcrossFoldersAndText)
{
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);
    Store::FolderRecord inbox, archive;
    inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
    archive.RawName = "Arkiv/2026"; archive.Name = L"Arkiv/2026"; archive.Role = "archive";
    store.ReplaceFolders(accountId, { inbox, archive });
    auto in = store.FolderWithRole(accountId, "inbox")->Id;
    auto arc = store.FolderWithRole(accountId, "archive")->Id;

    Store::MessageRecord a, b, c;
    a.Uid = 1; a.Subject = L"Styrelsemöte på torsdag"; a.FromName = L"Anna Lind"; a.FromAddress = L"anna@example.se"; a.Received = 100;
    b.Uid = 2; b.Subject = L"Faktura"; b.FromName = L"Erik"; b.FromAddress = L"erik@example.se"; b.Received = 200; b.Seen = true;
    c.Uid = 3; c.Subject = L"Mote i Paris"; c.FromAddress = L"x@example.com"; c.Received = 300;
    store.AddMessages(in, { a, b });
    store.AddMessages(arc, { c });

    auto subjects = [&](std::wstring const& text)
    {
        std::wstring out;
        for (auto const& hit : store.Search(Search::Parse(text), 50))
            out += (out.empty() ? L"" : L"|") + hit.Message.Subject;
        return out;
    };

    CHECK_EQ(std::wstring(L"Styrelsemöte på torsdag"), subjects(L"styrelse"));   // a word's start, any case
    CHECK_EQ(std::wstring(L"Mote i Paris"), subjects(L"mote"));                   // å/ä/ö kept apart
    CHECK_EQ(std::wstring(L"Styrelsemöte på torsdag"), subjects(L"from:anna"));
    CHECK_EQ(std::wstring(L"Faktura"), subjects(L"from:erik@example.se"));
    CHECK_EQ(std::wstring(L"Mote i Paris|Styrelsemöte på torsdag"), subjects(L"is:unread"));
    CHECK_EQ(std::wstring(L"Mote i Paris"), subjects(L"in:archive"));
    CHECK_EQ(std::wstring(L""), subjects(L"in:archive styrelse"));

    // The text of a message, once it is here, and its attachments' names.
    auto inboxList = store.Messages(in, 10);
    store.SaveBody(inboxList[0].Id, "raw", L"Bifogar fakturan", true, L"Hej, här kommer fakturan för oktober.", L"faktura-oktober.pdf");
    CHECK_EQ(std::wstring(L"Faktura"), subjects(L"oktober"));
    CHECK_EQ(std::wstring(L"Faktura"), subjects(L"has:attachment"));
    CHECK_EQ(std::wstring(L"Faktura"), subjects(L"faktura-oktober.pdf"));

    // Hidden (being moved) and deleted messages are not found.
    store.DeleteMessage(inboxList[0].Id);
    CHECK_EQ(std::wstring(L""), subjects(L"oktober"));
    auto hit = store.Search(Search::Parse(L"paris"), 5)[0];
    CHECK_EQ(std::wstring(L"2026"), hit.FolderName);
    CHECK_EQ(std::string("archive"), hit.FolderRole);
}

TEST(Imap_UidSetAndDate)
{
    CHECK_EQ(std::string("1:3,7,9:10"), Imap::UidSet({ 9, 1, 2, 3, 7, 10, 2 }));
    CHECK_EQ(std::string("9-Nov-2026"), Imap::ImapDate(1794222321));
    CHECK_EQ(std::string("1-Jan-1970"), Imap::ImapDate(0));
}

TEST(Sync_BackfillsOlderMailInBatches)
{
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);
    Store::FolderRecord inbox;
    inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
    store.ReplaceFolders(accountId, { inbox });
    auto folder = store.Folders(accountId)[0];
    store.SetFolderState(folder.Id, 1, 21);
    Store::MessageRecord newest;
    newest.Uid = 20; newest.Received = 2000;
    store.AddMessages(folder.Id, { newest });

    auto headers = [](uint32_t uid)
    {
        std::string h = "Subject: m" + std::to_string(uid) + "\r\n\r\n";
        return "* " + std::to_string(uid) + " FETCH (UID " + std::to_string(uid) + " FLAGS () INTERNALDATE \"09-Nov-2026 11:05:21 +0000\" "
               "RFC822.SIZE 9 BODY[HEADER.FIELDS (DATE)] {" + std::to_string(h.size()) + "}\r\n" + h + ")\r\n";
    };

    // Older UIDs 4, 9, 15; a batch of two takes the newest two, 9 and 15.
    ScriptedTransport t("* 3 EXISTS\r\n* OK [UIDVALIDITY 1] x\r\n* OK [UIDNEXT 21] x\r\nk1 OK\r\n"
                        "* 3 FETCH (UID 20 FLAGS ())\r\nk2 OK\r\n"
                        "* SEARCH 4 9 15\r\nk3 OK\r\n" + headers(9) + headers(15) + "k4 OK\r\n");
    Imap::Session session(t);
    Sync::Options options;
    options.BackfillBatch = 2;
    options.BodiesPerRun = 0;
    auto result = Sync::SyncFolder(session, store, store.Folder(folder.Id).value(), options);
    CHECK_EQ(2, result.Backfilled);
    CHECK(t.Written.find("UID SEARCH UID 1:19") != std::string::npos);
    CHECK(t.Written.find("UID FETCH 9,15 (UID FLAGS") != std::string::npos);
    CHECK(!store.HistoryComplete(folder.Id, 0));

    // Next time: 1:8 holds only 4 - the last of it; the history is complete.
    ScriptedTransport t2("* 3 EXISTS\r\n* OK [UIDVALIDITY 1] x\r\n* OK [UIDNEXT 21] x\r\nk1 OK\r\n"
                         "* 1 FETCH (UID 9 FLAGS ())\r\n* 2 FETCH (UID 15 FLAGS ())\r\n* 3 FETCH (UID 20 FLAGS ())\r\n"
                         "k2 OK\r\n"
                         "* SEARCH 4\r\nk3 OK\r\n" + headers(4) + "k4 OK\r\n");
    Imap::Session session2(t2);
    result = Sync::SyncFolder(session2, store, store.Folder(folder.Id).value(), options);
    CHECK_EQ(1, result.Backfilled);
    CHECK(t2.Written.find("UID SEARCH UID 1:8") != std::string::npos);
    CHECK(store.HistoryComplete(folder.Id, 0));
    CHECK_EQ(size_t{ 4 }, store.Messages(folder.Id, 10).size());
}

TEST(Sync_BackfillThatComesBackShortIsAskedAgain)
{
    // Outlook.com finds imported items it has yet to convert, but the first
    // fetch of them returns nothing.
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);
    Store::FolderRecord trash;
    trash.RawName = "Deleted"; trash.Name = L"Deleted"; trash.Role = "trash";
    store.ReplaceFolders(accountId, { trash });
    auto folder = store.Folders(accountId)[0];
    store.SetFolderState(folder.Id, 1, 21);
    Store::MessageRecord newest;
    newest.Uid = 20; newest.Received = 2000;
    store.AddMessages(folder.Id, { newest });

    ScriptedTransport t("* 3 EXISTS\r\n* OK [UIDVALIDITY 1] x\r\n* OK [UIDNEXT 21] x\r\nk1 OK\r\n"
                        "* 3 FETCH (UID 20 FLAGS ())\r\nk2 OK\r\n"
                        "* SEARCH 4 9\r\nk3 OK\r\n"
                        "k4 OK\r\n");
    Imap::Session session(t);
    Sync::Options options;
    options.BodiesPerRun = 0;
    options.OtherBodiesPerRun = 0;
    auto result = Sync::SyncFolder(session, store, store.Folder(folder.Id).value(), options);
    CHECK_EQ(0, result.Backfilled);
    CHECK(!store.HistoryComplete(folder.Id, 0));

    // Next time they come - without a Date header, so dated by arrival.
    std::string h = "Subject: imported\r\n\r\n";
    auto item = [&](uint32_t uid)
    {
        return "* " + std::to_string(uid) + " FETCH (UID " + std::to_string(uid) +
               " FLAGS () INTERNALDATE \"23-Nov-2015 22:55:45 +0000\" RFC822.SIZE 9 BODY[HEADER.FIELDS (DATE)] {" +
               std::to_string(h.size()) + "}\r\n" + h + ")\r\n";
    };
    ScriptedTransport t2("* 3 EXISTS\r\n* OK [UIDVALIDITY 1] x\r\n* OK [UIDNEXT 21] x\r\nk1 OK\r\n"
                         "* 3 FETCH (UID 20 FLAGS ())\r\nk2 OK\r\n"
                         "* SEARCH 4 9\r\nk3 OK\r\n" + item(4) + item(9) + "k4 OK\r\n");
    Imap::Session session2(t2);
    result = Sync::SyncFolder(session2, store, store.Folder(folder.Id).value(), options);
    CHECK_EQ(2, result.Backfilled);
    CHECK(store.HistoryComplete(folder.Id, 0));
    auto messages = store.Messages(folder.Id, 10);
    CHECK_EQ(size_t{ 3 }, messages.size());
    for (auto const& m : messages)
        if (m.Uid != 20) CHECK_EQ(1448319345LL, static_cast<long long>(m.Date));
}

TEST(Sync_KeepsOnlyRecentMailWhenAsked)
{
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);
    Store::FolderRecord inbox;
    inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
    store.ReplaceFolders(accountId, { inbox });
    auto folder = store.Folders(accountId)[0];
    store.SetFolderState(folder.Id, 1, 11);
    long long now = time(nullptr);
    Store::MessageRecord old, recent, found;
    old.Uid = 1; old.Received = now - 400 * 86400;
    found.Uid = 2; found.Received = now - 390 * 86400; found.KeepUntil = now + 3600; // from a server search
    recent.Uid = 10; recent.Received = now - 86400;
    store.AddMessages(folder.Id, { old, found, recent });

    ScriptedTransport t("* 3 EXISTS\r\n* OK [UIDVALIDITY 1] x\r\n* OK [UIDNEXT 11] x\r\nk1 OK\r\n"
                        "* 1 FETCH (UID 1 FLAGS ())\r\n* 2 FETCH (UID 2 FLAGS ())\r\n* 3 FETCH (UID 10 FLAGS ())\r\nk2 OK\r\n");
    Imap::Session session(t);
    Sync::Options options;
    options.KeepSince = now - 365 * 86400; // a year
    options.BodiesPerRun = 0;
    auto result = Sync::SyncFolder(session, store, store.Folder(folder.Id).value(), options);
    CHECK_EQ(1, result.Pruned); // the old one; the searched-for one stays its day
    CHECK_EQ(size_t{ 2 }, store.Messages(folder.Id, 10).size());
    CHECK(store.HistoryComplete(folder.Id, options.KeepSince)); // UID 1 is here: nothing older exists
}

TEST(Sync_ServerSearchCriteria)
{
    auto q = Search::Parse(L"faktura from:erik is:unread");
    auto criteria = Sync::ServerCriteria(q, 1794222321);
    CHECK_EQ(std::string("TEXT \"faktura\" FROM \"erik\" UNSEEN BEFORE 9-Nov-2026"), criteria);
}

TEST(Store_RemoveAccountTakesEverything)
{
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);
    Store::FolderRecord inbox;
    inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
    store.ReplaceFolders(accountId, { inbox });
    auto folder = store.Folders(accountId)[0].Id;
    Store::MessageRecord m;
    m.Uid = 1; m.Subject = L"Hemligt";
    store.AddMessages(folder, { m });
    auto id = store.Messages(folder, 1)[0].Id;
    store.SaveBody(id, "raw", L"p", false, L"text", L"");
    store.SetFlag(id, "seen", true);

    store.RemoveAccount(accountId);
    CHECK(store.Accounts().empty());
    CHECK(!store.Message(id).has_value());
    CHECK(!store.Body(id).has_value());
    CHECK(store.PendingOperations(accountId).empty());
    CHECK(store.Search(Search::Parse(L"hemligt"), 5).empty());
}

TEST(Sync_DeletingAFolder)
{
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);
    Store::FolderRecord inbox, old, kept;
    inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
    old.RawName = "Sent Items"; old.Name = L"Sent Items";
    kept.RawName = "Kvitton"; kept.Name = L"Kvitton";
    store.ReplaceFolders(accountId, { inbox, old, kept });
    auto find = [&](std::string const& raw)
    {
        for (auto const& f : store.Folders(accountId))
            if (f.RawName == raw) return f.Id;
        return int64_t{ 0 };
    };
    auto oldId = find("Sent Items");
    auto keptId = find("Kvitton");
    Store::MessageRecord m;
    m.Uid = 3;
    store.AddMessages(oldId, { m });

    // Gone from the list at once - and from the server's next listing it
    // stays gone while the deletion waits.
    store.DeleteFolder(oldId);
    store.DeleteFolder(keptId);
    CHECK_EQ(size_t{ 1 }, store.Folders(accountId).size());
    store.ReplaceFolders(accountId, { inbox, old, kept });
    CHECK_EQ(size_t{ 1 }, store.Folders(accountId).size());
    CHECK(store.Summary(10).Identities[0].Folders.size() == 1);

    // The server deletes one and refuses the other: that one is back.
    ScriptedTransport t("* 1 EXISTS\r\nk1 OK [READ-WRITE] SELECT done\r\n"
                        "k2 OK DELETE done\r\n"
                        "* 1 EXISTS\r\nk3 OK [READ-WRITE] SELECT done\r\n"
                        "k4 NO [CANNOT] Not this one\r\n");
    Imap::Session session(t);
    CHECK_EQ(2, Sync::ApplyOperations(session, store, accountId));
    CHECK(t.Written.find("k2 DELETE \"Sent Items\"") != std::string::npos);
    CHECK(t.Written.find("k4 DELETE \"Kvitton\"") != std::string::npos);
    CHECK(!store.Folder(oldId));
    CHECK_EQ(size_t{ 2 }, store.Folders(accountId).size());
    CHECK(store.PendingOperations(accountId).empty());
}

TEST(Store_SummaryKnowsWhichFolderIsInWhich)
{
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);
    Store::FolderRecord inbox, sent, parent, child, lost;
    inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
    sent.RawName = "[Gmail]/Sent Mail"; sent.Name = L"[Gmail]/Sent Mail"; sent.Role = "sent";
    parent.RawName = "[Mailbox]"; parent.Name = L"[Mailbox]";
    child.RawName = "[Mailbox]/Later"; child.Name = L"[Mailbox]/Later";
    lost.RawName = "Gone/Kept"; lost.Name = L"Gone/Kept";
    store.ReplaceFolders(accountId, { inbox, sent, parent, child, lost });
    auto summary = store.Summary(10);
    std::map<std::wstring, std::wstring> parents;
    for (auto const& f : summary.Identities[0].Folders) parents[f.Key] = f.Parent;
    CHECK(parents[L"[Mailbox]/Later"] == L"[Mailbox]");
    CHECK(parents[L"[Mailbox]"].empty());
    CHECK(parents[L"sent"].empty());      // a special folder stays where it is
    CHECK(parents[L"Gone/Kept"].empty()); // its parent is not listed

    // And across the link to the window.
    auto again = MailSummary::FromJson(summary.ToJson());
    CHECK(again.Identities[0].Folders[3].Parent == L"[Mailbox]");
}

TEST(Store_UnreadTotalCountsEachMessageOnce)
{
    // Gmail: the same message in the Inbox and under Important.
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);
    Store::FolderRecord inbox, important, spam;
    inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
    important.RawName = "[Gmail]/Important"; important.Name = L"[Gmail]/Important";
    spam.RawName = "[Gmail]/Spam"; spam.Name = L"[Gmail]/Spam"; spam.Role = "junk";
    store.ReplaceFolders(accountId, { inbox, important, spam });
    auto id = [&](std::string const& raw)
    {
        for (auto const& f : store.Folders(accountId))
            if (f.RawName == raw) return f.Id;
        return int64_t{ 0 };
    };
    auto message = [](uint32_t uid, std::string messageId)
    {
        Store::MessageRecord m;
        m.Uid = uid;
        m.MessageId = messageId;
        return m;
    };
    store.AddMessages(id("INBOX"), { message(1, "<a@x>"), message(2, "<b@x>"), message(3, "") });
    store.AddMessages(id("[Gmail]/Important"), { message(7, "<a@x>"), message(8, "") });
    store.AddMessages(id("[Gmail]/Spam"), { message(4, "<s@x>") });

    auto summary = store.Summary(10);
    auto const& gmail = summary.Identities[0];
    // a, b and the two without a Message-ID; not the one in Spam.
    CHECK_EQ(4, gmail.Unread());
    int folders = 0;
    for (auto const& f : gmail.Folders) folders += f.Unread;
    CHECK_EQ(6, folders); // each folder still shows its own
    CHECK_EQ(4, MailSummary::FromJson(summary.ToJson()).Identities[0].Unread());
}

TEST(Sync_MakingAFolder)
{
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);
    Store::FolderRecord inbox, parent;
    inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
    parent.RawName = "[Mailbox]"; parent.Name = L"[Mailbox]";
    store.ReplaceFolders(accountId, { inbox, parent });

    // Listed at once, inside its parent - and still there when the server's
    // list, which does not have it yet, comes first.
    auto made = store.CreateFolder(accountId, "[Mailbox]/Resor", L"[Mailbox]/Resor", L'/');
    auto refused = store.CreateFolder(accountId, "Nope", L"Nope", L'/');
    CHECK(made && refused);
    CHECK_EQ(int64_t{ 0 }, store.CreateFolder(accountId, "[Mailbox]/Resor", L"[Mailbox]/Resor", L'/'));
    store.ReplaceFolders(accountId, { inbox, parent });
    CHECK_EQ(size_t{ 4 }, store.Folders(accountId).size());
    bool nested = false;
    auto summary = store.Summary(10);
    for (auto const& f : summary.Identities[0].Folders)
        if (f.Key == L"[Mailbox]/Resor") nested = f.Parent == L"[Mailbox]";
    CHECK(nested);

    // The server creates one and refuses the other: that one goes.
    ScriptedTransport t("k1 OK CREATE done\r\nk2 NO [CANNOT] Not that name\r\n");
    Imap::Session session(t);
    CHECK_EQ(2, Sync::ApplyOperations(session, store, accountId));
    CHECK(t.Written.find("k1 CREATE \"[Mailbox]/Resor\"") != std::string::npos);
    CHECK(store.Folder(made) && !store.Folder(refused));
    // Created: from now on as the server lists it - gone when it is.
    store.ReplaceFolders(accountId, { inbox, parent });
    CHECK(!store.Folder(made));
}

TEST(Sync_MarkAllReadGoesUpInFewCommands)
{
    // Gmail: the Inbox, and the same message under Important.
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);
    Store::FolderRecord inbox, important;
    inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
    important.RawName = "[Gmail]/Important"; important.Name = L"[Gmail]/Important";
    store.ReplaceFolders(accountId, { inbox, important });
    auto in = store.FolderWithRole(accountId, "inbox")->Id;
    int64_t imp = 0;
    for (auto const& f : store.Folders(accountId))
        if (f.RawName == "[Gmail]/Important") imp = f.Id;
    std::vector<Store::MessageRecord> mail;
    for (uint32_t uid = 1; uid <= 600; ++uid)
    {
        Store::MessageRecord m;
        m.Uid = uid == 600 ? 900 : uid; // a gap at the end
        m.MessageId = "<" + std::to_string(uid) + "@x>";
        m.Seen = uid == 7;
        mail.push_back(m);
    }
    store.AddMessages(in, mail);
    Store::MessageRecord copy;
    copy.Uid = 3;
    copy.MessageId = "<1@x>";
    store.AddMessages(imp, { copy });

    CHECK_EQ(599, store.MarkAllRead(in, nullptr, true));
    CHECK_EQ(0, store.Folder(in, true)->Unread);
    CHECK_EQ(0, store.Folder(imp, true)->Unread); // the copy reads as read too
    CHECK_EQ(0, store.MarkAllRead(in, nullptr, true));

    // 599 changes: two commands, not 599.
    ScriptedTransport t("* 1 EXISTS\r\nk1 OK [READ-WRITE] SELECT done\r\nk2 OK STORE done\r\nk3 OK STORE done\r\n");
    Imap::Session session(t);
    CHECK_EQ(599, Sync::ApplyOperations(session, store, accountId));
    CHECK(t.Written.find("k2 UID STORE 1:6,8:501 +FLAGS") != std::string::npos);
    CHECK(t.Written.find("k3 UID STORE 502:599,900 +FLAGS") != std::string::npos);
    CHECK(store.PendingOperations(accountId).empty());
}

TEST(Store_MarkAddressReadAsItsCountIs)
{
    // An address's unread: the Inbox and a label count; Trash and Sent not.
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);
    Store::FolderRecord inbox, label, trash, sent;
    inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
    label.RawName = "Kvitton"; label.Name = L"Kvitton";
    trash.RawName = "Trash"; trash.Name = L"Trash"; trash.Role = "trash";
    sent.RawName = "Sent"; sent.Name = L"Sent"; sent.Role = "sent";
    store.ReplaceFolders(accountId, { inbox, label, trash, sent });
    auto id = [&](std::string const& raw)
    {
        for (auto const& f : store.Folders(accountId))
            if (f.RawName == raw) return f.Id;
        return int64_t{ 0 };
    };
    auto unread = [](uint32_t uid)
    {
        Store::MessageRecord m;
        m.Uid = uid;
        m.MessageId = "<" + std::to_string(uid) + "@x>";
        return m;
    };
    store.AddMessages(id("INBOX"), { unread(1), unread(2), unread(3) });
    store.AddMessages(id("Kvitton"), { unread(4), unread(5) });
    store.AddMessages(id("Trash"), { unread(6) });
    store.AddMessages(id("Sent"), { unread(7) });
    CHECK_EQ(5, store.Summary(10).Identities[0].Unread());

    CHECK_EQ(5, store.MarkAddressRead(accountId, L"alex@example.com", false));
    CHECK_EQ(0, store.Summary(10).Identities[0].Unread());
    CHECK_EQ(1, store.Folder(id("Trash"), true)->Unread);
    CHECK_EQ(1, store.Folder(id("Sent"), true)->Unread);
    CHECK_EQ(0, store.MarkAddressRead(accountId, L"alex@example.com", false));
}

TEST(Store_TheUsersReplyToAMessage)
{
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);
    Store::FolderRecord inbox, sent;
    inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
    sent.RawName = "Sent"; sent.Name = L"Sent"; sent.Role = "sent";
    store.ReplaceFolders(accountId, { inbox, sent });
    auto in = store.FolderWithRole(accountId, "inbox")->Id;
    auto out = store.FolderWithRole(accountId, "sent")->Id;
    auto message = [](uint32_t uid, std::string id, std::string answers, long long date, std::wstring from)
    {
        Store::MessageRecord m;
        m.Uid = uid;
        m.MessageId = id;
        m.InReplyTo = answers;
        m.Date = m.Received = date;
        m.FromAddress = from;
        return m;
    };
    store.AddMessages(in, { message(1, "q@x", "", 100, L"anna@example.se"),
                            message(2, "other@x", "", 110, L"bo@example.se"),
                            // Someone else's answer in the Inbox: not the user's.
                            message(3, "theirs@x", "q@x", 120, L"bo@example.se") });
    auto question = store.Messages(in, 10);
    int64_t asked = 0, unanswered = 0;
    for (auto const& m : question)
    {
        if (m.MessageId == "q@x") asked = m.Id;
        if (m.MessageId == "other@x") unanswered = m.Id;
    }
    CHECK(!store.ReplyTo(asked));

    // The user's answers in Sent: the newest is the one shown.
    store.AddMessages(out, { message(7, "a1@x", "q@x", 200, L"alex@example.com"),
                             message(8, "a2@x", "q@x", 300, L"alex@example.com") });
    auto reply = store.ReplyTo(asked);
    CHECK(reply && reply->MessageId == "a2@x" && reply->Date == 300);
    CHECK(!store.ReplyTo(unanswered));
}

TEST(Store_DraftsNotOnTheServerYet)
{
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);
    Store::FolderRecord drafts;
    drafts.RawName = "Drafts"; drafts.Name = L"Drafts"; drafts.Role = "drafts";
    store.ReplaceFolders(accountId, { drafts });
    auto inDrafts = store.FolderWithRole(accountId, "drafts")->Id;
    auto draft = [&](std::string id, long long updated)
    {
        Store::DraftRecord d;
        d.AccountId = accountId;
        d.MessageId = id;
        d.Updated = updated;
        Drafts::Content c;
        c.Subject = L"Hej";
        d.Content = c.ToText();
        return store.SaveDraft(d);
    };
    auto onServer = draft("<up@x>", 10);
    auto older = draft("<old@x>", 20);
    auto newer = draft("<new@x>", 30);
    // The first is in Drafts on the server - kept there without brackets.
    Store::MessageRecord copy;
    copy.Uid = 1;
    copy.MessageId = "up@x";
    store.AddMessages(inDrafts, { copy });

    auto local = store.DraftsNotOnServer(accountId);
    CHECK_EQ(size_t{ 2 }, local.size());
    CHECK(local[0].Id == newer && local[1].Id == older);
    CHECK_EQ(2, store.CountDraftsNotOnServer(accountId));
    (void)onServer;
    // Drafts' badge: the copy on the server and the two not there yet.
    for (auto const& f : store.Summary(10).Identities[0].Folders)
        if (f.Key == L"drafts") CHECK_EQ(3, f.Total);
}

TEST(Store_DraftCopyShowsTheChangeAtOnce)
{
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);
    Store::FolderRecord inbox, drafts;
    inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
    drafts.RawName = "Drafts"; drafts.Name = L"Drafts"; drafts.Role = "drafts";
    store.ReplaceFolders(accountId, { inbox, drafts });
    auto copy = [](uint32_t uid)
    {
        Store::MessageRecord m;
        m.Uid = uid;
        m.MessageId = "d1@x"; // as a sync stores it: without the brackets
        m.Subject = L"Old";
        m.Received = 100;
        return m;
    };
    auto inDrafts = store.FolderWithRole(accountId, "drafts")->Id;
    auto inInbox = store.FolderWithRole(accountId, "inbox")->Id;
    store.AddMessages(inDrafts, { copy(1) });
    store.AddMessages(inInbox, { copy(2) });

    CHECK_EQ(1, store.TouchDraftCopy(accountId, "<d1@x>", L"New", L"anna@example.se", L"Hej Anna", 500));
    auto drafted = store.Messages(inDrafts, 10);
    CHECK(drafted.size() == 1 && drafted[0].Subject == L"New" && drafted[0].Received == 500 &&
          drafted[0].Preview == L"Hej Anna");
    // Only the one in Drafts: the same Message-ID elsewhere stays.
    CHECK(store.Messages(inInbox, 10)[0].Subject == L"Old");
    CHECK_EQ(0, store.TouchDraftCopy(accountId, "<none@x>", L"New", L"", L"", 500));
}

TEST(Store_SummaryCountsFlaggedOnce)
{
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);
    Store::FolderRecord inbox, label, trash;
    inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
    label.RawName = "Kvitton"; label.Name = L"Kvitton";
    trash.RawName = "Trash"; trash.Name = L"Trash"; trash.Role = "trash";
    store.ReplaceFolders(accountId, { inbox, label, trash });
    auto id = [&](std::string const& raw)
    {
        for (auto const& f : store.Folders(accountId))
            if (f.RawName == raw) return f.Id;
        return int64_t{ 0 };
    };
    auto flagged = [](uint32_t uid, std::string messageId, bool on = true)
    {
        Store::MessageRecord m;
        m.Uid = uid;
        m.MessageId = messageId;
        m.Flagged = on;
        return m;
    };
    store.AddMessages(id("INBOX"), { flagged(1, "<a@x>"), flagged(2, ""), flagged(3, "<n@x>", false) });
    store.AddMessages(id("Kvitton"), { flagged(1, "<a@x>") });
    store.AddMessages(id("Trash"), { flagged(1, "<t@x>") });
    auto summary = store.Summary(10);
    CHECK_EQ(2, summary.Flagged);
    CHECK_EQ(2, MailSummary::FromJson(summary.ToJson()).Flagged);
}

namespace
{
    /// An Inbox with newsletters, a group's mail and a person's - the
    /// headers as the sync keeps them.
    struct PromoBox
    {
        Store::MailStore Store{ L":memory:", false };
        int64_t AccountId{ 0 };
        int64_t Inbox{ 0 };
        int64_t Sent{ 0 };
        uint32_t Next{ 1 };

        PromoBox(bool gmail)
        {
            AccountId = AddAccount(Store);
            Store::FolderRecord inbox, sent, all;
            inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
            sent.RawName = "Sent"; sent.Name = L"Sent"; sent.Role = "sent";
            all.RawName = "[Gmail]/All Mail"; all.Name = L"[Gmail]/All Mail"; all.Role = "all";
            std::vector<Store::FolderRecord> folders{ inbox, sent };
            if (gmail) folders.push_back(all);
            Store.ReplaceFolders(AccountId, folders);
            Inbox = Store.FolderWithRole(AccountId, "inbox")->Id;
            Sent = Store.FolderWithRole(AccountId, "sent")->Id;
        }

        int64_t Add(int64_t folder, std::string const& headers)
        {
            Imap::FetchedMessage fetched;
            fetched.Uid = Next++;
            fetched.Content = headers + "\r\n";
            fetched.InternalDate = 1794229500 + fetched.Uid;
            Store.AddMessages(folder, { Sync::FromHeaders(fetched) });
            for (auto const& m : Store.Messages(folder, 500))
                if (m.Uid == fetched.Uid) return m.Id;
            return 0;
        }
    };
}

TEST(Store_PromotionsByHeadersAndKeptApart)
{
    PromoBox box(false);
    auto shop = box.Add(box.Inbox, "From: news@shop.example\r\nTo: alex@example.com\r\nList-Unsubscribe: <https://shop.example/u>\r\nSubject: Sale");
    auto group = box.Add(box.Inbox, "From: p@parents.example\r\nTo: alla@school.example\r\nList-Id: <alla.school.example>\r\n"
                                    "List-Unsubscribe: <mailto:u@school.example>\r\nList-Post: <mailto:alla@school.example>\r\nSubject: Group");
    auto person = box.Add(box.Inbox, "From: anna@example.se\r\nTo: alex@example.com\r\nSubject: Hej");
    auto writes = box.Add(box.Inbox, "From: club@club.example\r\nTo: alex@example.com\r\nList-Unsubscribe: <https://club.example/u>\r\nSubject: News");
    box.Add(box.Sent, "From: alex@example.com\r\nTo: club@club.example\r\nSubject: Question");

    // Not told yet: none is a promotion, and the Inbox shows them all.
    CHECK_EQ(size_t{ 4 }, box.Store.Messages(box.Inbox, 50, 0, nullptr, true).size());
    CHECK(!box.Store.IsPromotion(shop));

    ScriptedTransport none("");
    Imap::Session session(none);
    CHECK_EQ(4, Sync::ClassifyPromotions(session, box.Store, box.AccountId, 100));
    CHECK_EQ(0, Sync::ClassifyPromotions(session, box.Store, box.AccountId, 100));
    // A newsletter is one; a group the user is in, a person, and a sender
    // the user writes to are not.
    CHECK(box.Store.IsPromotion(shop));
    CHECK(!box.Store.IsPromotion(group) && !box.Store.IsPromotion(person) && !box.Store.IsPromotion(writes));

    // The Inbox without them, and the Promotions entry with them.
    auto inbox = box.Store.Messages(box.Inbox, 50, 0, nullptr, true);
    CHECK_EQ(size_t{ 3 }, inbox.size());
    auto promos = box.Store.Promotions(box.AccountId, 50);
    CHECK(promos.size() == 1 && promos[0].Id == shop);
    auto summary = box.Store.Summary(10, true);
    bool entry = false;
    for (auto const& f : summary.Identities[0].Folders)
        if (f.Key == Store::MailStore::PromotionsKey) entry = f.Unread == 1;
    CHECK(entry);
    CHECK_EQ(3, summary.Identities[0].Unread()); // the newsletter not counted

    // "Not a promotion": the sender is kept from then on.
    box.Store.KeepSender(box.AccountId, L"NEWS@shop.example");
    CHECK(!box.Store.IsPromotion(shop));
    CHECK(box.Store.Promotions(box.AccountId, 50).empty());
}

TEST(Store_ForwardedAddressesHavePromotionsOfTheirOwn)
{
    PromoBox box(false);
    Store::IdentityRecord elliot;
    elliot.AccountId = box.AccountId;
    elliot.Address = L"elliot@example.com";
    box.Store.SaveIdentity(elliot);
    auto mine = box.Add(box.Inbox, "From: news@shop.example\r\nTo: alex@example.com\r\nList-Unsubscribe: <https://shop.example/u>\r\nSubject: Sale");
    auto theirs = box.Add(box.Inbox, "From: news@toys.example\r\nTo: elliot@example.com\r\nList-Unsubscribe: <https://toys.example/u>\r\nSubject: Toys");
    box.Add(box.Inbox, "From: anna@example.se\r\nTo: elliot@example.com\r\nSubject: Hej");
    ScriptedTransport none("");
    Imap::Session session(none);
    Sync::ClassifyPromotions(session, box.Store, box.AccountId, 100);
    // One moved out to the Promotions folder already.
    box.Store.CreateFolder(box.AccountId, "Promotions", L"Promotions", L'/');
    int64_t promotions = 0;
    for (auto const& f : box.Store.Folders(box.AccountId))
        if (f.RawName == "Promotions") promotions = f.Id;
    box.Store.FolderCreated(promotions);
    for (auto const& op : box.Store.PendingOperations(box.AccountId)) box.Store.CompleteOperations({ op.Id });
    auto moved = box.Add(promotions, "From: deals@travel.example\r\nTo: elliot@example.com\r\nSubject: Fly");

    // Each address its own Promotions, after its Inbox; the forwarded
    // address's Inbox without them, and no Promotions folder of its own.
    auto summary = box.Store.Summary(10, true);
    CHECK_EQ(size_t{ 2 }, summary.Identities.size());
    auto entry = [](IdentitySummary const& identity, std::wstring const& key) -> FolderSummary const*
    {
        for (auto const& f : identity.Folders)
            if (f.Key == key) return &f;
        return nullptr;
    };
    auto const& account = summary.Identities[0];
    auto const& forwarded = summary.Identities[1];
    CHECK(forwarded.Kind == IdentityKind::Forwarded);
    CHECK(entry(account, Store::MailStore::PromotionsKey) && entry(account, Store::MailStore::PromotionsKey)->Unread == 1);
    auto promo = entry(forwarded, Store::MailStore::PromotionsKey);
    CHECK(promo && promo->Unread == 2);
    CHECK(forwarded.Folders.size() >= 2 && forwarded.Folders[0].Key == L"inbox" &&
          forwarded.Folders[1].Key == Store::MailStore::PromotionsKey);
    CHECK(entry(forwarded, L"inbox")->Unread == 1);
    CHECK(!entry(forwarded, L"Promotions"));
    CHECK_EQ(1, forwarded.Unread()); // the promotions shown apart, not counted

    // The lists: each address's own.
    auto inbox = *box.Store.FolderWithRole(box.AccountId, "inbox");
    auto forElliot = box.Store.FilterFor(L"elliot@example.com", inbox);
    auto forAlex = box.Store.FilterFor(L"alex@example.com", inbox);
    auto list = box.Store.Promotions(box.AccountId, 50, &forElliot);
    CHECK_EQ(size_t{ 2 }, list.size());
    list = box.Store.Promotions(box.AccountId, 50, &forAlex);
    CHECK(list.size() == 1 && list[0].Id == mine);

    // All read: the forwarded address's, and not the account's own.
    CHECK_EQ(2, box.Store.MarkPromotionsRead(box.AccountId, false, nullptr, &forElliot));
    CHECK(box.Store.Message(theirs)->Seen && box.Store.Message(moved)->Seen);
    CHECK(!box.Store.Message(mine)->Seen);
}

TEST(Sync_GmailSaysWhatIsAPromotionAndTheyMove)
{
    PromoBox box(true);
    auto a = box.Add(box.Inbox, "From: news@shop.example\r\nTo: alex@example.com\r\nSubject: Sale");
    auto b = box.Add(box.Inbox, "From: anna@example.se\r\nTo: alex@example.com\r\nSubject: Hej");
    auto c = box.Add(box.Inbox, "From: deals@travel.example\r\nTo: alex@example.com\r\nSubject: Fly");

    // Gmail's own Promotions category: 1 and 3. Then, moving: the folder is
    // made, listed, and both go in one command.
    ScriptedTransport t("* CAPABILITY IMAP4rev1 X-GM-EXT-1 MOVE\r\nk1 OK\r\n"
                        "* 3 EXISTS\r\nk2 OK [READ-WRITE] SELECT done\r\n"
                        "* SEARCH 1 3\r\nk3 OK SEARCH done\r\n");
    Imap::Session session(t);
    CHECK_EQ(3, Sync::ClassifyPromotions(session, box.Store, box.AccountId, 100));
    CHECK(t.Written.find("k3 UID SEARCH UID 1:3 X-GM-RAW \"category:promotions\"") != std::string::npos);
    CHECK(box.Store.IsPromotion(a) && !box.Store.IsPromotion(b) && box.Store.IsPromotion(c));

    Store::FolderRecord promotions;
    promotions.RawName = "Promotions"; promotions.Name = L"Promotions";
    box.Store.CreateFolder(box.AccountId, "Promotions", L"Promotions", L'/');
    int64_t target = 0;
    for (auto const& f : box.Store.Folders(box.AccountId))
        if (f.RawName == "Promotions") target = f.Id;
    box.Store.FolderCreated(target);
    box.Store.PendingOperations(box.AccountId); // the createFolder one, done already below
    for (auto const& op : box.Store.PendingOperations(box.AccountId)) box.Store.CompleteOperations({ op.Id });
    CHECK_EQ(2, box.Store.QueuePromotionMoves(box.AccountId, target, 100));
    CHECK_EQ(size_t{ 1 }, box.Store.Messages(box.Inbox, 50).size()); // gone from the Inbox at once
    ScriptedTransport m("* 3 EXISTS\r\nk1 OK [READ-WRITE] SELECT done\r\n"
                        "* CAPABILITY IMAP4rev1 MOVE\r\nk2 OK\r\n"
                        "k3 OK MOVE done\r\n");
    Imap::Session moving(m);
    CHECK_EQ(2, Sync::ApplyOperations(moving, box.Store, box.AccountId));
    CHECK(m.Written.find("UID MOVE 1,3 \"Promotions\"") != std::string::npos);
    // In the Promotions folder, they are still under Promotions.
    CHECK(box.Store.IsPromotion(a));
}

TEST(Store_APromotionFromSomeoneWrittenToSinceIsNotMoved)
{
    PromoBox box(false);
    box.Add(box.Inbox, "From: news@shop.example\r\nTo: alex@example.com\r\nList-Unsubscribe: <https://shop.example/u>\r\nSubject: Sale");
    ScriptedTransport none("");
    Imap::Session session(none);
    Sync::ClassifyPromotions(session, box.Store, box.AccountId, 100);
    // Written to after it was told a promotion: still listed as one, but
    // never moved off on the server.
    box.Add(box.Sent, "From: alex@example.com\r\nTo: news@shop.example\r\nSubject: Order 123?");
    box.Store.CreateFolder(box.AccountId, "Promotions", L"Promotions", L'/');
    int64_t target = 0;
    for (auto const& f : box.Store.Folders(box.AccountId))
        if (f.RawName == "Promotions") target = f.Id;
    CHECK_EQ(0, box.Store.QueuePromotionMoves(box.AccountId, target, 100));
}

TEST(Store_FoldersWithoutCountsForMenus)
{
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);
    Store::FolderRecord inbox, label;
    inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
    label.RawName = "Kvitton"; label.Name = L"Kvitton";
    store.ReplaceFolders(accountId, { inbox, label });
    Store::MessageRecord m;
    m.Uid = 1;
    store.AddMessages(store.FolderWithRole(accountId, "inbox")->Id, { m });
    auto counted = store.Folders(accountId, true);
    auto bare = store.Folders(accountId);
    CHECK_EQ(counted.size(), bare.size());
    CHECK(counted[0].Total == 1 && counted[0].Unread == 1);
    CHECK(bare[0].Id == counted[0].Id && bare[0].Role == "inbox" && bare[1].RawName == "Kvitton");
    CHECK(bare[0].Total == 0 && bare[0].Unread == 0); // not counted
}

TEST(Store_PromotionsAllRead)
{
    PromoBox box(false);
    auto shop = box.Add(box.Inbox, "From: news@shop.example\r\nTo: alex@example.com\r\nList-Unsubscribe: <https://shop.example/u>\r\nSubject: Sale");
    auto person = box.Add(box.Inbox, "From: anna@example.se\r\nTo: alex@example.com\r\nSubject: Hej");
    ScriptedTransport none("");
    Imap::Session session(none);
    Sync::ClassifyPromotions(session, box.Store, box.AccountId, 100);
    box.Store.CreateFolder(box.AccountId, "Promotions", L"Promotions", L'/');
    int64_t promotions = 0;
    for (auto const& f : box.Store.Folders(box.AccountId))
        if (f.RawName == "Promotions") promotions = f.Id;
    box.Store.FolderCreated(promotions);
    for (auto const& op : box.Store.PendingOperations(box.AccountId)) box.Store.CompleteOperations({ op.Id });
    auto moved = box.Add(promotions, "From: deals@travel.example\r\nTo: alex@example.com\r\nSubject: Fly");

    // The Inbox's promotion and the Promotions folder's mail - not the
    // person's - read, and queued for the server.
    CHECK_EQ(2, box.Store.MarkPromotionsRead(box.AccountId, false));
    CHECK(box.Store.Message(shop)->Seen && box.Store.Message(moved)->Seen);
    CHECK(!box.Store.Message(person)->Seen);
    CHECK_EQ(size_t{ 2 }, box.Store.PendingOperations(box.AccountId).size());
    CHECK_EQ(0, box.Store.MarkPromotionsRead(box.AccountId, false));
}

TEST(Sync_EmptyingSpam)
{
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);
    Store::FolderRecord inbox, spam;
    inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
    spam.RawName = "[Gmail]/Spam"; spam.Name = L"[Gmail]/Spam"; spam.Role = "junk";
    store.ReplaceFolders(accountId, { inbox, spam });
    auto junk = store.FolderWithRole(accountId, "junk")->Id;
    std::vector<Store::MessageRecord> mail;
    for (uint32_t uid : { 4u, 5u, 6u, 9u })
    {
        Store::MessageRecord m;
        m.Uid = uid;
        mail.push_back(m);
    }
    store.AddMessages(junk, mail);
    Store::MessageRecord keep;
    keep.Uid = 1;
    store.AddMessages(store.FolderWithRole(accountId, "inbox")->Id, { keep });

    // Gone here at once; the Inbox untouched.
    CHECK_EQ(4, store.QueueEmptyFolder(junk));
    CHECK(store.Messages(junk, 10).empty());
    CHECK_EQ(size_t{ 1 }, store.Messages(store.FolderWithRole(accountId, "inbox")->Id, 10).size());

    // On the server: one STORE and one UID EXPUNGE for all four.
    ScriptedTransport t("* 4 EXISTS\r\nk1 OK [READ-WRITE] SELECT done\r\n"
                        "k2 OK STORE done\r\n"
                        "* CAPABILITY IMAP4rev1 UIDPLUS\r\nk3 OK\r\n"
                        "k4 OK EXPUNGE done\r\n");
    Imap::Session session(t);
    CHECK_EQ(4, Sync::ApplyOperations(session, store, accountId));
    CHECK(t.Written.find("k2 UID STORE 4:6,9 +FLAGS.SILENT (\\Deleted)") != std::string::npos);
    CHECK(t.Written.find("k4 UID EXPUNGE 4:6,9") != std::string::npos);
    CHECK(store.PendingOperations(accountId).empty());
}

TEST(Sync_SpamReadAsItComes)
{
    Store::MailStore store(L":memory:", false);
    auto accountId = AddAccount(store);
    Store::FolderRecord inbox, junk;
    inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
    junk.RawName = "Junk"; junk.Name = L"Junk"; junk.Role = "junk";
    store.ReplaceFolders(accountId, { inbox, junk });
    auto unread = [](uint32_t uid)
    {
        Store::MessageRecord m;
        m.Uid = uid;
        m.MessageId = "<" + std::to_string(uid) + "@x>";
        return m;
    };
    auto in = store.FolderWithRole(accountId, "inbox")->Id;
    auto spam = store.FolderWithRole(accountId, "junk")->Id;
    store.AddMessages(in, { unread(1) });
    store.AddMessages(spam, { unread(5), unread(6) });

    // Spam read, here and on the server; the Inbox not.
    ScriptedTransport t("* 2 EXISTS\r\nk1 OK [READ-WRITE] SELECT done\r\nk2 OK STORE done\r\n");
    Imap::Session session(t);
    CHECK_EQ(2, Sync::ReadSpam(session, store, accountId));
    CHECK_EQ(0, store.Folder(spam, true)->Unread);
    CHECK_EQ(1, store.Folder(in, true)->Unread);
    CHECK(t.Written.find("k1 SELECT \"Junk\"") != std::string::npos);
    CHECK(t.Written.find("k2 UID STORE 5:6 +FLAGS") != std::string::npos);
    CHECK(store.PendingOperations(accountId).empty());
    // Nothing new: nothing to do.
    CHECK_EQ(0, Sync::ReadSpam(session, store, accountId));
}

TEST(Sync_PromotionsReadAsTheyCome)
{
    PromoBox box(false);
    auto shop = box.Add(box.Inbox, "From: news@shop.example\r\nTo: alex@example.com\r\nList-Unsubscribe: <https://shop.example/u>\r\nSubject: Sale");
    auto person = box.Add(box.Inbox, "From: anna@example.se\r\nTo: alex@example.com\r\nSubject: Hej");
    ScriptedTransport none("");
    Imap::Session classify(none);
    Sync::ClassifyPromotions(classify, box.Store, box.AccountId, 100);

    // The promotion read, here and on the server; the person's mail not.
    ScriptedTransport t("* 2 EXISTS\r\nk1 OK [READ-WRITE] SELECT done\r\nk2 OK STORE done\r\n");
    Imap::Session session(t);
    CHECK_EQ(1, Sync::ReadPromotions(session, box.Store, box.AccountId));
    CHECK(box.Store.Message(shop)->Seen && !box.Store.Message(person)->Seen);
    CHECK(t.Written.find("k2 UID STORE 1 +FLAGS.SILENT (\\Seen)") != std::string::npos);
    CHECK(box.Store.PendingOperations(box.AccountId).empty());
    // Nothing new: nothing to do.
    CHECK_EQ(0, Sync::ReadPromotions(session, box.Store, box.AccountId));
}
