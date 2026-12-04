#include "Test.h"
#include "ScriptedTransport.h"
#include "Store/MailStore.h"
#include "Sync/Sync.h"
#include "Mime/Draft.h"

using namespace Kabelpost::Core;
using Testing::ScriptedTransport;

namespace
{
    struct Fixture
    {
        Store::MailStore Store{ L":memory:", false };
        int64_t AccountId{ 0 };
        int64_t InboxId{ 0 };
        int64_t SentId{ 0 };
        int64_t DraftsId{ 0 };

        explicit Fixture(bool serverSavesSent = false)
        {
            Store::AccountRecord account;
            account.Address = L"alex@example.com";
            account.ImapHost = "imap.example.com";
            account.UserName = "alex@example.com";
            account.SmtpHost = "smtp.example.com";
            account.SmtpPort = 587;
            account.SmtpSecurity = "starttls";
            account.ServerSavesSent = serverSavesSent;
            AccountId = Store.SaveAccount(account);

            Store::FolderRecord inbox, sent, drafts;
            inbox.RawName = "INBOX"; inbox.Name = L"INBOX"; inbox.Role = "inbox";
            sent.RawName = "Sent"; sent.Name = L"Sent"; sent.Role = "sent";
            drafts.RawName = "Drafts"; drafts.Name = L"Drafts"; drafts.Role = "drafts";
            Store.ReplaceFolders(AccountId, { inbox, sent, drafts });
            for (auto const& f : Store.Folders(AccountId))
            {
                if (f.Role == "inbox") InboxId = f.Id;
                if (f.Role == "sent") SentId = f.Id;
                if (f.Role == "drafts") DraftsId = f.Id;
            }
        }

        int64_t Draft(long long updated = 100)
        {
            Store::DraftRecord d;
            d.AccountId = AccountId;
            d.Updated = updated;
            d.Content = "{\"subject\":\"Hej\"}";
            d.MessageId = "<d1@example.com>";
            return Store.SaveDraft(d);
        }

        Store::OutgoingRecord Message(int64_t draftId)
        {
            Store::OutgoingRecord o;
            o.AccountId = AccountId;
            o.DraftId = draftId;
            o.SendAt = 1000;
            o.Raw = "Subject: Hej\r\n\r\nx\r\n";
            o.SentCopy = "Bcc: c@example.com\r\nSubject: Hej\r\n\r\nx\r\n";
            o.From = "alex@example.com";
            o.Recipients = { "bo@example.com", "c@example.com" };
            o.Subject = L"Hej";
            return o;
        }
    };
}

TEST(Store_AccountKeepsItsSmtpSettings)
{
    Fixture f(true);
    auto account = f.Store.Account(f.AccountId);
    CHECK_EQ(std::string("smtp.example.com"), account->SmtpHost);
    CHECK_EQ(587, account->SmtpPort);
    CHECK_EQ(std::string("starttls"), account->SmtpSecurity);
    CHECK(account->ServerSavesSent);
}

TEST(Outbox_WaitsOutTheUndoDelayAndCanBeTakenBack)
{
    Fixture f;
    auto draftId = f.Draft();
    auto id = f.Store.QueueOutgoing(f.Message(draftId));
    CHECK(f.Store.Draft(draftId)->Sending);
    CHECK(f.Store.Drafts().empty());
    CHECK_EQ(1000LL, f.Store.NextOutgoingAt());
    CHECK(f.Store.DueOutgoing(999).empty());
    CHECK_EQ(size_t{ 1 }, f.Store.DueOutgoing(1000).size());
    CHECK_EQ(size_t{ 2 }, f.Store.DueOutgoing(1000)[0].Recipients.size());

    // Undo: the draft is back, editable.
    CHECK_EQ(draftId, f.Store.CancelOutgoing(id));
    CHECK(!f.Store.Draft(draftId)->Sending);
    CHECK(f.Store.Outbox().empty());

    // Once taken for sending, it can no longer be taken back.
    id = f.Store.QueueOutgoing(f.Message(draftId));
    CHECK(f.Store.ClaimOutgoing(id));
    CHECK(!f.Store.ClaimOutgoing(id));
    CHECK_EQ(int64_t{ 0 }, f.Store.CancelOutgoing(id));
}

TEST(Outbox_SentGoesToSentAndRemembersRecipients)
{
    Fixture f;
    auto draftId = f.Draft();
    // The draft had a copy on the server.
    f.Store.SetDraftUploaded(draftId, 100);
    auto id = f.Store.QueueOutgoing(f.Message(draftId));
    CHECK(f.Store.ClaimOutgoing(id));
    f.Store.OutgoingSent(id);

    CHECK(f.Store.Outbox().empty());
    CHECK(!f.Store.Draft(draftId));
    auto uploads = f.Store.PendingUploads(f.AccountId);
    CHECK_EQ(size_t{ 2 }, uploads.size());
    CHECK_EQ(std::string("remove-draft"), uploads[0].Kind);
    CHECK_EQ(std::string("<d1@example.com>"), uploads[0].MessageId);
    CHECK_EQ(std::string("sent"), uploads[1].Kind);
    CHECK(uploads[1].Raw.starts_with("Bcc:"));

    auto contacts = f.Store.Contacts(L"bo", 5);
    CHECK_EQ(size_t{ 1 }, contacts.size());
    CHECK_EQ(std::wstring(L"bo@example.com"), contacts[0].Address);
}

TEST(Outbox_ServerThatSavesSentGetsNoCopy)
{
    Fixture f(true);
    auto message = f.Message(0);
    message.SaveCopy = false; // as the host queues it for such an account
    auto id = f.Store.QueueOutgoing(message);
    f.Store.ClaimOutgoing(id);
    f.Store.OutgoingSent(id);
    CHECK(f.Store.PendingUploads(f.AccountId).empty());
}

TEST(Outbox_FailuresRetryOrComeBackAsDrafts)
{
    Fixture f;
    auto draftId = f.Draft();
    auto id = f.Store.QueueOutgoing(f.Message(draftId));
    f.Store.ClaimOutgoing(id);
    f.Store.OutgoingFailed(id, L"no network", false, 5000);
    auto outbox = f.Store.Outbox();
    CHECK_EQ(size_t{ 1 }, outbox.size());
    CHECK_EQ(1, outbox[0].Attempts);
    CHECK_EQ(5000LL, f.Store.NextOutgoingAt());
    CHECK(f.Store.Draft(draftId)->Sending);

    f.Store.ClaimOutgoing(id);
    f.Store.OutgoingFailed(id, L"550 no such user", true, 0);
    CHECK(f.Store.Outbox().empty());
    CHECK(!f.Store.Draft(draftId)->Sending);
}

TEST(Drafts_UploadWhenTypingPauses)
{
    Fixture f;
    auto draftId = f.Draft(100);
    CHECK(f.Store.DraftsToUpload(100).empty()); // still being typed
    CHECK_EQ(size_t{ 1 }, f.Store.DraftsToUpload(101).size());
    f.Store.SetDraftUploaded(draftId, 100);
    CHECK(f.Store.DraftsToUpload(200).empty());

    // A newer copy replaces the waiting one.
    f.Store.QueueUpload({ 0, f.AccountId, "draft", "v1", "<d1@example.com>" });
    f.Store.QueueUpload({ 0, f.AccountId, "draft", "v2", "<d1@example.com>" });
    auto uploads = f.Store.PendingUploads(f.AccountId);
    CHECK_EQ(size_t{ 1 }, uploads.size());
    CHECK_EQ(std::string("v2"), uploads[0].Raw);

    // Discarded: the waiting copy goes, and the one on the server.
    f.Store.DeleteDraft(draftId);
    uploads = f.Store.PendingUploads(f.AccountId);
    CHECK_EQ(size_t{ 1 }, uploads.size());
    CHECK_EQ(std::string("remove-draft"), uploads[0].Kind);
}

TEST(Contacts_PeopleWrittenToComeFirst)
{
    Fixture f;
    f.Store.AddContacts({ { L"Bo Berg", L"bo@example.com" }, { L"", L"noreply@bank.example" },
                          { L"Bodil", L"bodil@example.com" }, { L"Bodil", L"bodil@example.com" } },
                        false, 100);
    f.Store.AddContacts({ { L"", L"bo@example.com" } }, true, 200);

    auto found = f.Store.Contacts(L"bo", 10);
    CHECK_EQ(size_t{ 2 }, found.size());
    CHECK_EQ(std::wstring(L"bo@example.com"), found[0].Address);
    CHECK_EQ(std::wstring(L"Bo Berg"), found[0].Name); // the name is kept
    CHECK_EQ(std::wstring(L"bodil@example.com"), found[1].Address);
    CHECK_EQ(size_t{ 1 }, f.Store.Contacts(L"berg", 10).size()); // by a later word of the name
    CHECK(f.Store.Contacts(L"noreply", 10).empty());             // automated senders left out
    CHECK(f.Store.Contacts(L"%", 10).empty());
}

TEST(Sync_UploadsReplaceOlderDraftsAndFillSent)
{
    Fixture f;
    f.Store.QueueUpload({ 0, f.AccountId, "draft", "Subject: v2\r\n\r\nx\r\n", "<d1@example.com>" });
    f.Store.QueueUpload({ 0, f.AccountId, "sent", "Subject: s\r\n\r\ny\r\n", "" });

    ScriptedTransport t(
        "* 1 EXISTS\r\nk1 OK [READ-WRITE] SELECT done\r\n"
        "* SEARCH 7\r\nk2 OK SEARCH done\r\n"
        "+ go\r\nk3 OK [APPENDUID 1 8] APPEND done\r\n"
        "* 2 EXISTS\r\nk4 OK [READ-WRITE] SELECT done\r\n"
        "k5 OK STORE done\r\nk6 OK EXPUNGE done\r\n"
        "+ go\r\nk7 OK APPEND done\r\n");
    Imap::Session session(t);
    std::set<int64_t> touched;
    CHECK_EQ(2, Sync::ApplyUploads(session, f.Store, f.AccountId, &touched));
    CHECK(f.Store.PendingUploads(f.AccountId).empty());
    CHECK(touched.contains(f.DraftsId));
    CHECK(touched.contains(f.SentId));
    CHECK(t.Written.find("k2 UID SEARCH HEADER Message-ID \"<d1@example.com>\"") != std::string::npos);
    CHECK(t.Written.find("k3 APPEND \"Drafts\" (\\Seen \\Draft) {18}") != std::string::npos);
    CHECK(t.Written.find("k5 UID STORE 7 +FLAGS.SILENT (\\Deleted)") != std::string::npos);
    CHECK(t.Written.find("k7 APPEND \"Sent\" (\\Seen) {17}") != std::string::npos);
}

TEST(Drafts_ParagraphsSentAsWritten)
{
    // The editor shows paragraphs with no room between; sent, they say so.
    auto html = Drafts::ParagraphsAsWritten(
        L"<p>Hej!</p><p><br></p><P class=\"x\">A</P><p style=\"color:red\">B</p><pre>x</pre><param name=\"y\">");
    CHECK(html.find(L"<p style=\"margin:0\">Hej!</p>") != std::wstring::npos);
    CHECK(html.find(L"<p style=\"margin:0\"><br></p>") != std::wstring::npos);
    CHECK(html.find(L"<P style=\"margin:0\" class=\"x\">A</P>") != std::wstring::npos);
    CHECK(html.find(L"<p style=\"color:red\">B</p>") != std::wstring::npos); // its own style kept
    CHECK(html.find(L"<pre>x</pre>") != std::wstring::npos);
    CHECK(html.find(L"<param name=\"y\">") != std::wstring::npos);
}
