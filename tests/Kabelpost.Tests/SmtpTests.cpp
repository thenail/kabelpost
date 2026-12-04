#include "Test.h"
#include "Imap/Imap.h"
#include "Mime/Mime.h"
#include "Smtp/Smtp.h"

#include "ScriptedTransport.h"

using namespace Kabelpost::Core;
using Testing::ScriptedTransport;

namespace
{
    constexpr char Ehlo[] =
        "250-smtp.example.se Hello\r\n"
        "250-SIZE 1000\r\n"
        "250-8BITMIME\r\n"
        "250-AUTH LOGIN PLAIN XOAUTH2\r\n"
        "250 STARTTLS\r\n";
}

TEST(Smtp_StartTlsAndPlainLogin)
{
    ScriptedTransport t(std::string("220 smtp.example.se ESMTP\r\n") + Ehlo + "220 Go ahead\r\n" + Ehlo +
                            "235 2.7.0 Accepted\r\n",
                        false);
    Smtp::Session s(t);
    s.ReadGreeting();
    s.Hello();
    CHECK(s.Has("starttls"));
    CHECK(s.AuthMechanisms().contains("XOAUTH2"));
    s.StartTls();
    CHECK(t.StartedTls);
    s.Login("anna@example.se", "secret");
    CHECK_EQ(std::string("EHLO kabelpost\r\nSTARTTLS\r\nEHLO kabelpost\r\nAUTH PLAIN ") +
                 Mime::EncodeBase64(std::string("\0anna@example.se\0secret", 23)) + "\r\n",
             t.Written);
}

TEST(Smtp_RefusesPasswordsInTheClear)
{
    ScriptedTransport t(std::string("220 hi\r\n") + Ehlo, false);
    Smtp::Session s(t);
    s.ReadGreeting();
    s.Hello();
    bool refused = false;
    try { s.Login("a", "b"); }
    catch (Smtp::SmtpError const&) { refused = true; }
    CHECK(refused);
    CHECK(t.Written.find("AUTH") == std::string::npos);
}

TEST(Smtp_RejectedPasswordIsAnAuthenticationFailure)
{
    ScriptedTransport t(std::string("220 hi\r\n") + Ehlo + "535 5.7.8 Authentication credentials invalid\r\n");
    Smtp::Session s(t);
    s.ReadGreeting();
    s.Hello();
    bool auth = false;
    try { s.Login("a", "b"); }
    catch (Smtp::SmtpError const& e) { auth = e.AuthenticationFailed && e.Permanent(); }
    CHECK(auth);
}

TEST(Smtp_XOAuth2FailureIsAcknowledged)
{
    // The refusal comes as a 334 challenge with the details; the client
    // answers with an empty line and gets the final 535.
    ScriptedTransport t(std::string("220 hi\r\n") + Ehlo + "334 " + Mime::EncodeBase64("{\"status\":\"401\"}") +
                        "\r\n535 5.7.3 Authentication unsuccessful\r\n");
    Smtp::Session s(t);
    s.ReadGreeting();
    s.Hello();
    bool auth = false;
    try { s.LoginXOAuth2("anna@outlook.com", "token"); }
    catch (Smtp::SmtpError const& e) { auth = e.AuthenticationFailed; }
    CHECK(auth);
    CHECK(t.Written.ends_with("\r\n\r\n"));
}

TEST(Smtp_SendsEnvelopeAndStuffedData)
{
    ScriptedTransport t(std::string("220 hi\r\n") + Ehlo +
                        "250 OK\r\n250 OK\r\n250 OK\r\n354 Go on\r\n250 Queued\r\n");
    Smtp::Session s(t);
    s.ReadGreeting();
    s.Hello();
    t.Written.clear();
    s.Send("anna@example.se", { "bo@example.se", "cia@example.se" }, "Subject: x\r\n\r\n.hidden\nline\r\n");
    CHECK_EQ(std::string("MAIL FROM:<anna@example.se> SIZE=28\r\n"
                         "RCPT TO:<bo@example.se>\r\n"
                         "RCPT TO:<cia@example.se>\r\n"
                         "DATA\r\n"
                         "Subject: x\r\n\r\n..hidden\r\nline\r\n.\r\n"),
             t.Written);
}

TEST(Smtp_RefusedRecipientStopsTheMessage)
{
    ScriptedTransport t(std::string("220 hi\r\n") + Ehlo + "250 OK\r\n550 5.1.1 No such user\r\n250 Reset\r\n");
    Smtp::Session s(t);
    s.ReadGreeting();
    s.Hello();
    int code = 0;
    try { s.Send("a@example.se", { "nobody@example.se" }, "x\r\n"); }
    catch (Smtp::SmtpError const& e) { code = e.Code; }
    CHECK_EQ(550, code);
    CHECK(t.Written.find("DATA") == std::string::npos);
    CHECK(t.Written.ends_with("RSET\r\n"));
}

TEST(Smtp_TooLargeIsRefusedBeforeSending)
{
    ScriptedTransport t(std::string("220 hi\r\n") + Ehlo);
    Smtp::Session s(t);
    s.ReadGreeting();
    s.Hello();
    t.Written.clear();
    bool refused = false;
    try { s.Send("a@example.se", { "b@example.se" }, std::string(2000, 'x')); }
    catch (Smtp::SmtpError const& e) { refused = e.Permanent(); }
    CHECK(refused);
    CHECK(t.Written.empty());
}

TEST(Smtp_DotStuffing)
{
    CHECK_EQ(std::string("a\r\n..b\r\n.\r\n"), Smtp::DotStuff("a\n.b"));
    CHECK_EQ(std::string("..\r\n.\r\n"), Smtp::DotStuff(".\r\n"));
}

TEST(Imap_AppendWaitsForContinuation)
{
    ScriptedTransport t("+ Ready for literal data\r\n"
                        "k1 OK [APPENDUID 38505 3955] APPEND completed\r\n");
    Imap::Session s(t);
    auto uid = s.Append("Sent", "\\Seen", "Subject: hi\r\n\r\nbody\r\n");
    CHECK_EQ(uint32_t{ 3955 }, uid);
    CHECK_EQ(std::string("k1 APPEND \"Sent\" (\\Seen) {21}\r\nSubject: hi\r\n\r\nbody\r\n\r\n"), t.Written);
}

TEST(Imap_AppendRefusedSendsNothingMore)
{
    ScriptedTransport t("k1 NO [TRYCREATE] No such mailbox\r\n");
    Imap::Session s(t);
    bool refused = false;
    try { s.Append("Nowhere", "", "x"); }
    catch (Imap::ImapError const&) { refused = true; }
    CHECK(refused);
    CHECK_EQ(std::string("k1 APPEND \"Nowhere\" {1}\r\n"), t.Written);
}
