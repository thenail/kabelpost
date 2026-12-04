#include "Test.h"
#include "Providers/Autoconfig.h"
#include "Providers/Providers.h"

#include <string>

using namespace Kabelpost::Core;

namespace
{
    /// The real data file, from the source tree beside this test.
    void LoadRealTable()
    {
        std::string here = __FILE__;
        auto root = here.substr(0, here.find_last_of("\\/"));
        root = root.substr(0, root.find_last_of("\\/"));
        root = root.substr(0, root.find_last_of("\\/"));
        auto path = root + "\\src\\Kabelpost.Core\\Providers\\providers.json";
        CHECK(Providers::LoadTableFile(std::wstring(path.begin(), path.end())));
    }
}

TEST(Providers_TableFromTheDataFile)
{
    LoadRealTable();
    auto gmail = Providers::Find(L"Someone@GMAIL.com");
    CHECK(gmail.has_value());
    CHECK_EQ(std::string("imap.gmail.com"), gmail->ImapHost);
    CHECK_EQ(std::string("app-password"), gmail->Auth);
    CHECK(!gmail->Note.empty());
    CHECK_EQ(std::string("google"), gmail->SignIn);

    // Yahoo signs in AOL too; both keep app passwords until it can.
    auto aol = Providers::Find(L"x@aol.com");
    CHECK(aol.has_value());
    CHECK_EQ(std::string("yahoo"), aol->SignIn);
    CHECK_EQ(std::string("app-password"), aol->Auth);
    CHECK_EQ(std::string("yahoo"), Providers::Find(L"x@yahoo.se")->SignIn);
    CHECK(Providers::Find(L"x@icloud.com")->SignIn.empty());

    auto outlook = Providers::Find(L"you@hotmail.se");
    CHECK_EQ(std::string("microsoft"), outlook->Auth);
    CHECK_EQ(std::string("starttls"), outlook->SmtpSecurity);

    auto proton = Providers::Find(L"x@pm.me");
    CHECK_EQ(1143, proton->ImapPort);

    CHECK(!Providers::Find(L"you@nagel.se").has_value());
    CHECK(!Providers::LoadTable("{ not json"));
    CHECK(Providers::Find(L"a@gmail.com").has_value()); // a bad file leaves the table as it was
}

TEST(Providers_Autoconfig)
{
    // As Thunderbird's database serves it.
    std::string xml = R"(<?xml version="1.0" encoding="UTF-8"?>
<clientConfig version="1.1">
  <emailProvider id="one.com">
    <domain>one.com</domain>
    <displayName>One.com</displayName>
    <incomingServer type="pop3">
      <hostname>pop.one.com</hostname><port>995</port><socketType>SSL</socketType>
    </incomingServer>
    <incomingServer type="imap">
      <hostname>imap.one.com</hostname>
      <port>993</port>
      <socketType>SSL</socketType>
      <username>%EMAILADDRESS%</username>
      <authentication>password-cleartext</authentication>
    </incomingServer>
    <outgoingServer type="smtp">
      <hostname>send.one.com</hostname>
      <port>465</port>
      <socketType>SSL</socketType>
      <username>%EMAILADDRESS%</username>
    </outgoingServer>
  </emailProvider>
</clientConfig>)";
    auto p = Providers::ParseAutoconfig(xml, L"kontakt@exempel.se");
    CHECK(p.has_value());
    CHECK_EQ(std::wstring(L"One.com"), p->Name);
    CHECK_EQ(std::string("imap.one.com"), p->ImapHost); // the IMAP server, not POP
    CHECK_EQ(993, p->ImapPort);
    CHECK_EQ(std::string("tls"), p->ImapSecurity);
    CHECK_EQ(std::string("kontakt@exempel.se"), p->UserName);
    CHECK_EQ(std::string("send.one.com"), p->SmtpHost);
    CHECK_EQ(std::string("password"), p->Auth);

    // The local part only, STARTTLS, a port left out.
    auto q = Providers::ParseAutoconfig(
        "<clientConfig><emailProvider><incomingServer type='imap'><hostname>mail.%EMAILDOMAIN%</hostname>"
        "<socketType>STARTTLS</socketType><username>%EMAILLOCALPART%</username></incomingServer></emailProvider></clientConfig>",
        L"anna@example.se");
    CHECK_EQ(std::string("mail.example.se"), q->ImapHost);
    CHECK_EQ(143, q->ImapPort);
    CHECK_EQ(std::string("anna"), q->UserName);

    // No IMAP, or IMAP only in the clear: nothing Kabelpost will use.
    CHECK(!Providers::ParseAutoconfig("<clientConfig><incomingServer type=\"pop3\"><hostname>p</hostname></incomingServer></clientConfig>", L"a@b.c"));
    CHECK(!Providers::ParseAutoconfig("<clientConfig><incomingServer type=\"imap\"><hostname>i</hostname><socketType>plain</socketType></incomingServer></clientConfig>", L"a@b.c"));
}

TEST(Providers_MailExchangers)
{
    CHECK_EQ(std::wstring(L"google.com"), Providers::BaseDomain(L"ASPMX.L.Google.com."));
    CHECK_EQ(std::wstring(L"example.co.uk"), Providers::BaseDomain(L"mx1.example.co.uk"));
    CHECK_EQ(std::wstring(L"nagel.se"), Providers::BaseDomain(L"nagel.se"));

    CHECK_EQ(std::string("imap.gmail.com"), Providers::FromMailExchanger(L"aspmx.l.google.com")->ImapHost);
    CHECK_EQ(std::string("google"), Providers::FromMailExchanger(L"aspmx.l.google.com")->SignIn);
    CHECK(Providers::IsSignIn("google") && Providers::IsSignIn("microsoft") && Providers::IsSignIn("yahoo"));
    CHECK(!Providers::IsSignIn("password") && !Providers::IsSignIn("app-password") && !Providers::IsSignIn("oauth"));
    auto m365 = Providers::FromMailExchanger(L"nagel-se.mail.protection.outlook.com");
    CHECK_EQ(std::string("microsoft"), m365->Auth);
    CHECK(!Providers::FromMailExchanger(L"route1.mx.cloudflare.net").has_value());

    auto guess = Providers::Guess(L"anna@example.se");
    CHECK_EQ(std::string("imap.example.se"), guess.ImapHost);
    CHECK_EQ(std::string("anna@example.se"), guess.UserName);
}
