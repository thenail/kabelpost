#include "Test.h"
#include "Imap/Imap.h"
#include "Mime/Mime.h"

#include "ScriptedTransport.h"

using namespace Kabelpost::Core;
using Testing::ScriptedTransport;

TEST(Imap_ParsesStatusWithCode)
{
    auto r = Imap::ParseResponse("* OK [UIDVALIDITY 3857529045] UIDs \"valid", {});
    CHECK_EQ(std::string("*"), r.Tag);
    CHECK_EQ(std::string("OK"), r.Status());
    CHECK(r.Code() != nullptr);
    CHECK(r.Code()->Items[0].Is("UIDVALIDITY"));
    CHECK_EQ(uint64_t{ 3857529045 }, r.Code()->Items[1].Number().value());
    // The free text is kept whole, unbalanced quote and all.
    CHECK_EQ(std::string("UIDs \"valid"), r.Text);
}

TEST(Imap_ParsesFetchWithSectionAndLiteral)
{
    auto r = Imap::ParseResponse(
        "* 12 FETCH (UID 345 FLAGS (\\Seen $Forwarded) INTERNALDATE \"17-Jul-1996 02:44:25 -0700\" "
        "RFC822.SIZE 4286 BODY[HEADER.FIELDS (DATE FROM)] \x01" "0\x02)",
        { "From: a@example.se\r\n\r\n" });
    CHECK(r.Items[1].Is("FETCH"));
    auto const& items = r.Items[2].Items;
    CHECK_EQ(size_t{ 10 }, items.size());
    CHECK(items[0].Is("UID"));
    CHECK_EQ(uint64_t{ 345 }, items[1].Number().value());
    CHECK_EQ(size_t{ 2 }, items[3].Items.size());
    CHECK_EQ(std::string("\\Seen"), items[3].Items[0].Text);
    CHECK_EQ(std::string("BODY[HEADER.FIELDS (DATE FROM)]"), items[8].Text);
    CHECK_EQ(std::string("From: a@example.se\r\n\r\n"), items[9].Text);
}

TEST(Imap_NilIsNil)
{
    auto r = Imap::ParseResponse("* LIST (\\Noselect) NIL \"\"", {});
    CHECK(r.Items[2].Type == Imap::Value::Kind::Nil);
}

TEST(Imap_FolderNamesInModifiedUtf7)
{
    CHECK_EQ(std::wstring(L"Skräppost"), Imap::DecodeFolderName("Skr&AOQ-ppost"));
    CHECK_EQ(std::wstring(L"Borttagna objekt"), Imap::DecodeFolderName("Borttagna objekt"));
    CHECK_EQ(std::wstring(L"R&D"), Imap::DecodeFolderName("R&-D"));
    CHECK_EQ(std::wstring(L"日本語"), Imap::DecodeFolderName("&ZeVnLIqe-"));
    CHECK_EQ(std::string("Skr&AOQ-ppost"), Imap::EncodeFolderName(L"Skräppost"));
    CHECK_EQ(std::string("&ZeVnLIqe-"), Imap::EncodeFolderName(L"日本語"));
    CHECK_EQ(std::string("R&-D"), Imap::EncodeFolderName(L"R&D"));
}

TEST(Imap_InternalDate)
{
    CHECK_EQ(837596665LL, Imap::ParseInternalDate("17-Jul-1996 02:44:25 -0700").value());
}

TEST(Imap_ARoleIsOneFoldersOnly)
{
    // Gmail as it lists itself, with labels other mail programs made under
    // the names of special folders.
    ScriptedTransport t(
        "* OK [CAPABILITY IMAP4rev1 SPECIAL-USE] ready\r\n"
        "* LIST (\\HasNoChildren) \"/\" \"INBOX\"\r\n"
        "* LIST (\\HasNoChildren) \"/\" \"Drafts\"\r\n"
        "* LIST (\\HasNoChildren) \"/\" \"Sent\"\r\n"
        "* LIST (\\HasNoChildren) \"/\" \"Sent Items\"\r\n"
        "* LIST (\\HasNoChildren) \"/\" \"Junk E-mail\"\r\n"
        "* LIST (\\HasNoChildren) \"/\" \"Utkast\"\r\n"
        "* LIST (\\HasNoChildren) \"/\" \"Arkiv\"\r\n"
        "* LIST (\\HasNoChildren) \"/\" \"Archive\"\r\n"
        "* LIST (\\HasNoChildren \\Drafts) \"/\" \"[Gmail]/Drafts\"\r\n"
        "* LIST (\\HasNoChildren \\Sent) \"/\" \"[Gmail]/Sent Mail\"\r\n"
        "* LIST (\\HasNoChildren \\Junk) \"/\" \"[Gmail]/Spam\"\r\n"
        "k1 OK LIST completed\r\n");
    Imap::Session session(t);
    session.ReadGreeting();
    auto folders = session.ListFolders();
    auto roleOf = [&](std::wstring const& name)
    {
        for (auto const& f : folders)
            if (f.Name == name) return f.Role;
        return std::string("?");
    };
    CHECK_EQ(std::string("drafts"), roleOf(L"[Gmail]/Drafts"));
    CHECK_EQ(std::string("sent"), roleOf(L"[Gmail]/Sent Mail"));
    CHECK_EQ(std::string("junk"), roleOf(L"[Gmail]/Spam"));
    // The labels are just labels.
    CHECK(roleOf(L"Drafts").empty());
    CHECK(roleOf(L"Sent").empty());
    CHECK(roleOf(L"Sent Items").empty());
    CHECK(roleOf(L"Junk E-mail").empty());
    CHECK(roleOf(L"Utkast").empty());
    // No folder the server marks archive: the first by name is it, once.
    CHECK_EQ(std::string("archive"), roleOf(L"Arkiv"));
    CHECK(roleOf(L"Archive").empty());
    CHECK_EQ(std::string("inbox"), roleOf(L"INBOX"));
}

TEST(Imap_GreetingLoginListSelectFetch)
{
    std::string literal = "Date: Mon, 9 Nov 2026 11:05:21 +0000\r\nFrom: Anna <anna@example.se>\r\n"
                          "Subject: =?utf-8?q?M=C3=B6te?=\r\n\r\n";
    std::string body = "Subject: Hej\r\n\r\nHej!\r\n";

    ScriptedTransport t(
        "* OK [CAPABILITY IMAP4rev1 SASL-IR AUTH=PLAIN SPECIAL-USE] ready\r\n"
        "k1 OK [CAPABILITY IMAP4rev1 IDLE MOVE SPECIAL-USE] Logged in\r\n"
        "* CAPABILITY IMAP4rev1 IDLE MOVE SPECIAL-USE\r\n"
        "k2 OK done\r\n"
        "* LIST (\\HasNoChildren) \"/\" INBOX\r\n"
        "* LIST (\\HasNoChildren \\Sent) \"/\" \"Skickat\"\r\n"
        "* LIST (\\HasNoChildren) \"/\" \"Skr&AOQ-ppost\"\r\n"
        "* LIST (\\Noselect \\HasChildren) \"/\" \"[Gmail]\"\r\n"
        "* LIST (\\HasNoChildren) \"/\" \"Projekt/Kabelpost\"\r\n"
        "k3 OK LIST completed\r\n"
        "* 2 EXISTS\r\n"
        "* 0 RECENT\r\n"
        "* OK [UIDVALIDITY 42] UIDs valid\r\n"
        "* OK [UIDNEXT 101] Predicted next UID\r\n"
        "* FLAGS (\\Answered \\Flagged \\Deleted \\Seen \\Draft)\r\n"
        "k4 OK [READ-WRITE] SELECT completed\r\n"
        "* 2 FETCH (UID 100 FLAGS () INTERNALDATE \"09-Nov-2026 12:05:21 +0100\" RFC822.SIZE 2048 "
        "BODY[HEADER.FIELDS (DATE FROM)] {" + std::to_string(literal.size()) + "}\r\n" + literal + ")\r\n"
        "k5 OK FETCH completed\r\n"
        "* 2 FETCH (UID 100 BODY[] {" + std::to_string(body.size()) + "}\r\n" + body + ")\r\n"
        "k6 OK FETCH completed\r\n"
        "* BYE logging out\r\n"
        "k7 OK LOGOUT completed\r\n");

    Imap::Session session(t);
    session.ReadGreeting();
    CHECK(session.Has("AUTH=PLAIN"));

    session.Login("alex@example.com", "hemligt");
    // SASL-IR: the credentials ride on the command itself.
    CHECK(t.Written.find("k1 AUTHENTICATE PLAIN AGFsZXhAZXhhbXBsZS5jb20AaGVtbGlndA==\r\n") != std::string::npos);

    auto folders = session.ListFolders();
    CHECK(t.Written.find("LIST \"\" \"*\" RETURN (SPECIAL-USE)") != std::string::npos);
    CHECK_EQ(size_t{ 5 }, folders.size());
    CHECK_EQ(std::string("inbox"), folders[0].Role);
    CHECK_EQ(std::string("sent"), folders[1].Role);
    CHECK_EQ(std::wstring(L"Skickat"), folders[1].Name);
    CHECK_EQ(std::string("junk"), folders[2].Role); // by its Swedish name
    CHECK_EQ(std::wstring(L"Skräppost"), folders[2].Name);
    CHECK(!folders[3].Selectable() || folders[4].Selectable());

    auto mailbox = session.Select("INBOX");
    CHECK_EQ(uint32_t{ 2 }, mailbox.Exists);
    CHECK_EQ(uint32_t{ 42 }, mailbox.UidValidity);
    CHECK_EQ(uint32_t{ 101 }, mailbox.UidNext);

    auto messages = session.FetchHeaders("1:*", false);
    CHECK_EQ(size_t{ 1 }, messages.size());
    CHECK_EQ(uint32_t{ 100 }, messages[0].Uid);
    CHECK_EQ(uint64_t{ 2048 }, messages[0].Size);
    CHECK_EQ(1794222321LL, messages[0].InternalDate);
    CHECK(!messages[0].HasFlag("\\Seen"));
    auto headers = Mime::Parse(messages[0].Content);
    CHECK_EQ(std::wstring(L"Möte"), headers.Subject());

    auto whole = session.FetchMessage(100);
    CHECK(whole.has_value());
    CHECK_EQ(body, *whole);
    CHECK(t.Written.find("UID FETCH 100 (UID BODY.PEEK[])") != std::string::npos);

    session.Logout();
}

TEST(Imap_FailedLoginSaysSo)
{
    ScriptedTransport t("* OK [CAPABILITY IMAP4rev1 AUTH=PLAIN SASL-IR] ready\r\n"
                        "k1 NO [AUTHENTICATIONFAILED] Invalid credentials\r\n");
    Imap::Session session(t);
    session.ReadGreeting();
    bool threw = false;
    try
    {
        session.Login("alex@example.com", "wrong");
    }
    catch (Imap::ImapError const& e)
    {
        threw = true;
        CHECK(e.AuthenticationFailed);
        CHECK_EQ(std::wstring(L"Invalid credentials"), e.Message);
    }
    CHECK(threw);
}

TEST(Imap_NoPasswordsInTheClear)
{
    ScriptedTransport t("* OK [CAPABILITY IMAP4rev1 AUTH=PLAIN] ready\r\n", false);
    Imap::Session session(t);
    session.ReadGreeting();
    bool threw = false;
    try { session.Login("a", "b"); } catch (Imap::ImapError const&) { threw = true; }
    CHECK(threw);
    CHECK(t.Written.empty());
}

TEST(Imap_StartTlsForgetsCapabilities)
{
    ScriptedTransport t("* OK [CAPABILITY IMAP4rev1 STARTTLS LOGINDISABLED] ready\r\n"
                        "k1 OK Begin TLS\r\n"
                        "* CAPABILITY IMAP4rev1 AUTH=PLAIN\r\n"
                        "k2 OK done\r\n"
                        "+ \r\n"
                        "k3 OK Logged in\r\n",
                        false);
    Imap::Session session(t);
    session.ReadGreeting();
    session.StartTls();
    CHECK(t.StartedTls);
    CHECK(!session.Has("LOGINDISABLED"));
    // No SASL-IR: the credentials follow the server's "+".
    session.Login("a", "b");
    CHECK(t.Written.find("k3 AUTHENTICATE PLAIN\r\nAGEAYg==\r\n") != std::string::npos);
}

TEST(Imap_IdleReportsNewsAndEndsCleanly)
{
    ScriptedTransport t("* OK [CAPABILITY IMAP4rev1 IDLE] ready\r\n"
                        "+ idling\r\n"
                        "* OK Still here\r\n"
                        "* 4 EXISTS\r\n"
                        "k1 OK IDLE terminated\r\n");
    Imap::Session session(t);
    session.ReadGreeting();
    CHECK(session.Has("IDLE"));

    session.IdleStart();
    CHECK(session.Idling());
    CHECK(!session.IdleWait(10)); // a keep-alive is not news
    CHECK(session.IdleWait(10));  // new mail is
    session.IdleDone();
    CHECK(!session.Idling());
    CHECK_EQ(std::string("k1 IDLE\r\nDONE\r\n"), t.Written);
}

TEST(Imap_IdleByeThrows)
{
    ScriptedTransport t("* OK ready\r\n"
                        "+ idling\r\n"
                        "* BYE Autologout; idle for too long\r\n");
    Imap::Session session(t);
    session.ReadGreeting();
    session.IdleStart();
    bool threw = false;
    try { session.IdleWait(10); } catch (Imap::ImapError const&) { threw = true; }
    CHECK(threw);
    CHECK(!session.Idling());
}
