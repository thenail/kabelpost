#include "Test.h"
#include "ScriptedTransport.h"
#include "Store/MailStore.h"
#include "Sync/Sync.h"
#include "Ui/MainModel.h"

using namespace Kabelpost::Core;
using Testing::ScriptedTransport;

namespace
{
    struct Mailbox
    {
        Store::MailStore Store{ L":memory:", false };
        int64_t AccountId{ 0 };
        Store::FolderRecord Inbox, Archive, Trash, Junk;
        uint32_t NextUid{ 1 };

        Mailbox()
        {
            Store::AccountRecord account;
            account.Address = L"alex@example.com";
            account.ImapHost = "imap.example.com";
            account.UserName = "alex@example.com";
            AccountId = Store.SaveAccount(account);
            Store::FolderRecord inbox, archive, trash, junk;
            inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
            archive.RawName = "Archive"; archive.Name = L"Archive"; archive.Role = "archive";
            trash.RawName = "Trash"; trash.Name = L"Trash"; trash.Role = "trash";
            junk.RawName = "Junk"; junk.Name = L"Junk"; junk.Role = "junk";
            Store.ReplaceFolders(AccountId, { inbox, archive, trash, junk });
            for (auto const& f : Store.Folders(AccountId))
            {
                if (f.Role == "inbox") Inbox = f;
                if (f.Role == "archive") Archive = f;
                if (f.Role == "trash") Trash = f;
                if (f.Role == "junk") Junk = f;
            }
        }

        /// Stores a message as the sync would; its id.
        int64_t Add(Store::FolderRecord const& folder, std::string const& subject, std::string const& messageId,
                    bool seen = false)
        {
            Imap::FetchedMessage fetched;
            fetched.Uid = NextUid++;
            fetched.Content = "From: Bo <bo@example.se>\r\nSubject: " + subject + "\r\nMessage-ID: <" + messageId + ">\r\n\r\n";
            if (seen) fetched.Flags.push_back("\\Seen");
            fetched.InternalDate = 1794229500 + fetched.Uid;
            Store.AddMessages(folder.Id, { Sync::FromHeaders(fetched) });
            for (auto const& m : Store.Messages(folder.Id, 100))
                if (m.Uid == fetched.Uid) return m.Id;
            return 0;
        }

        bool Listed(Store::FolderRecord const& folder, int64_t id)
        {
            for (auto const& m : Store.Messages(folder.Id, 100))
                if (m.Id == id) return true;
            return false;
        }

        /// The server has had the queued changes.
        void Applied()
        {
            std::vector<int64_t> ids;
            for (auto const& op : Store.PendingOperations(AccountId)) ids.push_back(op.Id);
            Store.CompleteOperations(ids);
        }
    };
}

TEST(History_UndoCallsOffAMoveNotOnTheServerYet)
{
    Mailbox box;
    auto id = box.Add(box.Inbox, "Hej", "m1@example.com");
    CHECK(box.Store.NoteHistory("move", { id }, box.Archive.Id) != 0);
    box.Store.MoveMessage(id, box.Archive.Id);
    CHECK(!box.Listed(box.Inbox, id));

    auto history = box.Store.History();
    CHECK_EQ(size_t{ 1 }, history.size());
    CHECK_EQ(std::string("move"), history[0].Kind);
    CHECK_EQ(std::string("archive"), history[0].TargetRole);
    CHECK_EQ(std::wstring(L"Hej"), history[0].Subject);
    CHECK_EQ(std::wstring(L"Bo"), history[0].Who);
    CHECK(history[0].CanUndo);

    CHECK_EQ(1, box.Store.UndoHistory(history[0].Id));
    CHECK(box.Listed(box.Inbox, id));
    CHECK(box.Store.PendingOperations(box.AccountId).empty());
    history = box.Store.History();
    CHECK(history[0].Undone);
    CHECK(!history[0].CanUndo);
    // Once is all.
    CHECK_EQ(0, box.Store.UndoHistory(history[0].Id));
}

TEST(History_UndoMovesBackWhatTheServerHasMoved)
{
    Mailbox box;
    auto a = box.Add(box.Inbox, "A", "a@example.com");
    auto b = box.Add(box.Inbox, "B", "b@example.com");
    box.Store.NoteHistory("delete", { a, b });
    box.Store.DeleteMessage(a);
    box.Store.DeleteMessage(b);
    box.Applied();
    // The Trash has A already; B is not fetched yet.
    auto copy = box.Add(box.Trash, "A", "a@example.com");

    auto history = box.Store.History();
    CHECK_EQ(std::string("delete"), history[0].Kind);
    CHECK_EQ(box.Trash.Id, history[0].Target);
    CHECK_EQ(2, history[0].Count);
    CHECK(history[0].CanUndo);

    CHECK_EQ(2, box.Store.UndoHistory(history[0].Id));
    auto ops = box.Store.PendingOperations(box.AccountId);
    CHECK_EQ(size_t{ 2 }, ops.size());
    bool moved = false, foundBack = false;
    for (auto const& op : ops)
    {
        // A: moved back as any message is.
        if (op.Kind == "move" && op.MessageId == copy && op.FolderId == box.Trash.Id && op.TargetFolderId == box.Inbox.Id)
            moved = true;
        // B: looked for on the server by its Message-ID.
        if (op.Kind == "moveBack" && op.Header == "b@example.com" && op.FolderId == box.Trash.Id &&
            op.TargetFolderId == box.Inbox.Id)
            foundBack = true;
    }
    CHECK(moved);
    CHECK(foundBack);
    CHECK(!box.Listed(box.Trash, copy));
}

TEST(History_DeletedForGoodCannotBeUndone)
{
    Mailbox box;
    auto id = box.Add(box.Trash, "Old", "o@example.com");
    box.Store.NoteHistory("delete", { id });
    box.Store.DeleteMessage(id);
    auto history = box.Store.History();
    CHECK_EQ(std::string("expunge"), history[0].Kind);
    CHECK(!history[0].CanUndo);
    CHECK_EQ(0, box.Store.UndoHistory(history[0].Id));
    CHECK(!box.Store.History()[0].Undone);
}

TEST(History_UndoPutsFlagsAsTheyWere)
{
    Mailbox box;
    auto a = box.Add(box.Inbox, "A", "a@example.com");
    auto b = box.Add(box.Inbox, "B", "b@example.com");
    box.Store.NoteHistory("flag", { a, b });
    box.Store.SetFlag(a, "flagged", true);
    box.Store.SetFlag(b, "flagged", true);
    box.Applied();
    CHECK_EQ(2, box.Store.UndoHistory(box.Store.History()[0].Id));
    CHECK(!box.Store.Message(a)->Flagged);
    CHECK(!box.Store.Message(b)->Flagged);
    // And queued for the server.
    CHECK_EQ(size_t{ 2 }, box.Store.PendingOperations(box.AccountId).size());

    // Mark all as read, taken back: those it marked unread again, and only those.
    auto c = box.Add(box.Inbox, "C", "c@example.com");
    auto d = box.Add(box.Inbox, "D", "d@example.com", true);
    std::vector<int64_t> marked;
    CHECK_EQ(3, box.Store.MarkAllRead(box.Inbox.Id, nullptr, false, &marked));
    box.Store.NoteHistory("markAllRead", marked, 0, L"INBOX");
    auto entry = box.Store.History()[0];
    CHECK_EQ(std::string("markAllRead"), entry.Kind);
    CHECK_EQ(std::string("inbox"), entry.FromRole);
    CHECK_EQ(3, box.Store.UndoHistory(entry.Id));
    CHECK(!box.Store.Message(a)->Seen);
    CHECK(!box.Store.Message(c)->Seen);
    CHECK(box.Store.Message(d)->Seen);
}

TEST(History_SentIsNoted)
{
    Mailbox box;
    Store::OutgoingRecord o;
    o.AccountId = box.AccountId;
    o.SendAt = 1000;
    o.Raw = "Subject: Hej\r\n\r\nx\r\n";
    o.SentCopy = o.Raw;
    o.From = "alex@example.com";
    o.Recipients = { "bo@example.com", "c@example.com" };
    o.Subject = L"Hej";
    auto id = box.Store.QueueOutgoing(o);
    CHECK(box.Store.ClaimOutgoing(id));
    box.Store.OutgoingSent(id);
    auto history = box.Store.History();
    CHECK_EQ(size_t{ 1 }, history.size());
    CHECK_EQ(std::string("send"), history[0].Kind);
    CHECK_EQ(std::wstring(L"bo@example.com, c@example.com"), history[0].Who);
    CHECK(!history[0].CanUndo);
}

TEST(Sync_MoveBackFindsTheMessageByItsMessageId)
{
    Mailbox box;
    auto id = box.Add(box.Inbox, "A", "a@example.com");
    box.Store.NoteHistory("move", { id }, box.Archive.Id);
    box.Store.MoveMessage(id, box.Archive.Id);
    box.Applied();
    box.Store.UndoHistory(box.Store.History()[0].Id);

    ScriptedTransport t(
        "* 1 EXISTS\r\nk1 OK [READ-WRITE] SELECT done\r\n"
        "* SEARCH 9\r\nk2 OK SEARCH done\r\n"
        "* CAPABILITY IMAP4rev1 MOVE\r\nk3 OK CAPABILITY done\r\n"
        "k4 OK MOVE done\r\n");
    Imap::Session session(t);
    std::set<int64_t> touched;
    CHECK_EQ(1, Sync::ApplyOperations(session, box.Store, box.AccountId, &touched));
    CHECK(t.Written.find("k1 SELECT \"Archive\"") != std::string::npos);
    CHECK(t.Written.find("k2 UID SEARCH HEADER Message-ID \"<a@example.com>\"") != std::string::npos);
    CHECK(t.Written.find("k4 UID MOVE 9 \"INBOX\"") != std::string::npos);
    CHECK(touched.contains(box.Inbox.Id));
    CHECK(box.Store.PendingOperations(box.AccountId).empty());
}

TEST(Sync_SentMailIsRead)
{
    Mailbox box;
    Store::FolderRecord inbox, archive, trash, junk, sent;
    for (auto const& f : box.Store.Folders(box.AccountId))
    {
        if (f.Role == "inbox") inbox = f;
        if (f.Role == "archive") archive = f;
        if (f.Role == "trash") trash = f;
        if (f.Role == "junk") junk = f;
    }
    sent.RawName = "Sent"; sent.Name = L"Sent"; sent.Role = "sent";
    box.Store.ReplaceFolders(box.AccountId, { inbox, archive, trash, junk, sent });
    for (auto const& f : box.Store.Folders(box.AccountId))
        if (f.Role == "sent") sent = f;

    // Put in Sent unread - by another program, say - and the Inbox's own.
    auto mine = box.Add(sent, "Hej", "s1@example.com");
    auto theirs = box.Add(box.Inbox, "Svar", "r1@example.com");
    ScriptedTransport t("* 1 EXISTS\r\nk1 OK [READ-WRITE] SELECT done\r\nk2 OK STORE done\r\n");
    Imap::Session session(t);
    CHECK_EQ(1, Sync::ReadFolder(session, box.Store, box.AccountId, "sent"));
    CHECK(box.Store.Message(mine)->Seen);
    CHECK(!box.Store.Message(theirs)->Seen);
    CHECK(t.Written.find("k1 SELECT \"Sent\"") != std::string::npos);
    CHECK(t.Written.find("+FLAGS.SILENT (\\Seen)") != std::string::npos);
    // Nothing new: nothing to do.
    CHECK_EQ(0, Sync::ReadFolder(session, box.Store, box.AccountId, "sent"));
}

TEST(Ui_HistoryLines)
{
    auto folder = [](std::string const& role, std::wstring const& name) { return role == "inbox" ? L"Inbox" : name; };
    Store::HistoryRecord e;
    e.Kind = "move";
    e.TargetRole = "archive";
    e.Count = 1;
    e.Subject = L"Hej";
    auto line = Ui::DescribeHistory(e, L"(none)", folder);
    CHECK(line.Key == L"HistoryArchived" && line.Args == std::vector<std::wstring>{ L"Hej" });

    e.Count = 3;
    e.TargetRole = "";
    e.Place = L"Kvitton";
    line = Ui::DescribeHistory(e, L"(none)", folder);
    CHECK(line.Key == L"HistoryMovedMany" && (line.Args == std::vector<std::wstring>{ L"3", L"Kvitton" }));

    // Out of Spam into the Inbox: not spam.
    e.FromRole = "junk";
    e.TargetRole = "inbox";
    CHECK(Ui::DescribeHistory(e, L"", folder).Key == L"HistoryNotSpamMany");

    e = {};
    e.Kind = "seen";
    e.Count = 1;
    line = Ui::DescribeHistory(e, L"(none)", folder);
    CHECK(line.Key == L"HistoryRead" && line.Args == std::vector<std::wstring>{ L"(none)" });

    e = {};
    e.Kind = "markAllRead";
    e.Count = 12;
    e.FromRole = "inbox";
    e.Place = L"INBOX";
    line = Ui::DescribeHistory(e, L"", folder);
    CHECK(line.Key == L"HistoryAllRead" && (line.Args == std::vector<std::wstring>{ L"12", L"Inbox" }));
    e.Place = L"bo@example.com";
    CHECK(Ui::DescribeHistory(e, L"", folder).Args[1] == L"bo@example.com");
}
