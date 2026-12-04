#pragma once

#include <set>
#include <string>
#include <string_view>
#include <vector>
#include "Net/Transport.h"

/// SMTP submission (RFC 5321, RFC 6409) - what a mail client needs to hand
/// a message to its server: EHLO, STARTTLS, AUTH (PLAIN, LOGIN, XOAUTH2),
/// and one message's envelope and content. Over any Transport, like IMAP.
namespace Kabelpost::Core::Smtp
{
    struct SmtpError
    {
        std::wstring Message;
        /// The server's reply code; 0 when the error is Kabelpost's own.
        int Code{ 0 };
        /// The server rejected the user name, password or token.
        bool AuthenticationFailed{ false };

        /// 5xx: trying again will not help. 4xx and connection failures
        /// are worth another try later.
        bool Permanent() const { return Code >= 500 && Code < 600; }
    };

    struct Reply
    {
        int Code{ 0 };
        /// The text of each line, without the code.
        std::vector<std::string> Lines;
        std::string Text() const;
    };

    class Session
    {
    public:
        explicit Session(Transport& transport) : m_transport(transport) {}

        /// The server's 220. Throws SmtpError otherwise.
        void ReadGreeting();

        /// EHLO, and what the server offers; HELO for a server too old for
        /// EHLO. The name is the client's - Kabelpost does not give the PC's.
        void Hello(std::string const& clientName = "kabelpost");

        /// An extension the server announced, upper case ("STARTTLS", "SIZE").
        bool Has(std::string_view extension) const;
        /// The mechanisms after AUTH, upper case.
        std::set<std::string> const& AuthMechanisms() const { return m_auth; }

        /// STARTTLS, then EHLO again - for a server on port 587.
        void StartTls(std::string const& clientName = "kabelpost");

        /// AUTH PLAIN where offered, LOGIN otherwise. Never over a connection
        /// that is not encrypted.
        void Login(std::string const& user, std::string const& password);
        void LoginXOAuth2(std::string const& user, std::string const& accessToken);

        /// MAIL FROM, RCPT TO for each recipient, DATA. The message is as
        /// Mime::Compose makes it; line ends are made CRLF and lines that
        /// begin with a dot doubled here.
        void Send(std::string const& from, std::vector<std::string> const& recipients, std::string_view message);

        void Quit();

    private:
        Reply ReadReply();
        /// Sends a line and reads the reply; throws unless its code is one of
        /// the expected ones (by first digit when expected is 2 or 3).
        Reply Command(std::string const& line, int expected);
        void Expect(Reply const& reply, int expected);
        void ReadExtensions(Reply const& reply);

        Transport& m_transport;
        std::set<std::string> m_extensions;
        std::set<std::string> m_auth;
        unsigned long long m_maxSize{ 0 };
    };

    /// The message as DATA carries it: CRLF line ends, leading dots doubled,
    /// and the closing "." line.
    std::string DotStuff(std::string_view message);
}
