#include "pch.h"
#include "Smtp/Smtp.h"
#include "Mime/Mime.h"

namespace Kabelpost::Core::Smtp
{
    namespace
    {
        std::wstring Widen(std::string_view s)
        {
            return Mime::ToText(s, "utf-8");
        }

        std::string Upper(std::string_view s)
        {
            std::string out(s);
            for (auto& c : out) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
            return out;
        }

        bool Ascii(std::string_view s)
        {
            return std::all_of(s.begin(), s.end(), [](char c) { return static_cast<unsigned char>(c) < 128; });
        }

        /// Addresses go between angle brackets; nothing in them may break
        /// the command line.
        std::string Path(std::string const& address)
        {
            for (char c : address)
                if (c == '\r' || c == '\n' || c == '<' || c == '>')
                    throw SmtpError{ L"Not a valid address: " + Widen(address) };
            return "<" + address + ">";
        }
    }

    std::string Reply::Text() const
    {
        std::string text;
        for (auto const& line : Lines)
        {
            if (!text.empty()) text += ' ';
            text += line;
        }
        return text;
    }

    Reply Session::ReadReply()
    {
        // "250-first", "250-second", "250 last": the space ends it.
        Reply reply;
        for (;;)
        {
            auto line = m_transport.ReadLine();
            if (line.size() < 3 || !isdigit(static_cast<unsigned char>(line[0])) ||
                !isdigit(static_cast<unsigned char>(line[1])) || !isdigit(static_cast<unsigned char>(line[2])))
                throw SmtpError{ L"The server's reply made no sense: " + Widen(line.substr(0, 80)) };
            reply.Code = std::stoi(line.substr(0, 3));
            reply.Lines.push_back(line.size() > 4 ? line.substr(4) : std::string());
            if (line.size() == 3 || line[3] != '-') return reply;
        }
    }

    void Session::Expect(Reply const& reply, int expected)
    {
        bool ok = expected < 10 ? reply.Code / 100 == expected : reply.Code == expected;
        if (ok) return;
        // 535 (RFC 4954): the credentials were refused; 534 and 530 ask for
        // something stronger or another way of signing in.
        bool auth = reply.Code == 535 || reply.Code == 534;
        throw SmtpError{ Widen(std::to_string(reply.Code) + " " + reply.Text()), reply.Code, auth };
    }

    Reply Session::Command(std::string const& line, int expected)
    {
        m_transport.Write(line + "\r\n");
        auto reply = ReadReply();
        Expect(reply, expected);
        return reply;
    }

    void Session::ReadGreeting()
    {
        Expect(ReadReply(), 220);
    }

    void Session::ReadExtensions(Reply const& reply)
    {
        m_extensions.clear();
        m_auth.clear();
        m_maxSize = 0;
        // The first line greets; each other line is a keyword and its
        // parameters.
        for (size_t i = 1; i < reply.Lines.size(); ++i)
        {
            auto line = Upper(reply.Lines[i]);
            auto space = line.find(' ');
            auto keyword = line.substr(0, space);
            m_extensions.insert(keyword);
            if (space == std::string::npos) continue;
            auto rest = line.substr(space + 1);
            if (keyword == "AUTH")
            {
                size_t at = 0;
                while (at < rest.size())
                {
                    auto end = rest.find(' ', at);
                    if (end == std::string::npos) end = rest.size();
                    if (end > at) m_auth.insert(rest.substr(at, end - at));
                    at = end + 1;
                }
            }
            else if (keyword == "SIZE")
            {
                m_maxSize = std::strtoull(rest.c_str(), nullptr, 10);
            }
        }
    }

    void Session::Hello(std::string const& clientName)
    {
        m_transport.Write("EHLO " + clientName + "\r\n");
        auto reply = ReadReply();
        if (reply.Code == 250)
        {
            ReadExtensions(reply);
            return;
        }
        Command("HELO " + clientName, 250);
        m_extensions.clear();
        m_auth.clear();
    }

    bool Session::Has(std::string_view extension) const
    {
        return m_extensions.contains(Upper(extension));
    }

    void Session::StartTls(std::string const& clientName)
    {
        if (!Has("STARTTLS"))
            throw SmtpError{ L"The server does not offer encryption (STARTTLS)" };
        Command("STARTTLS", 220);
        m_transport.StartTls();
        // RFC 3207: what was said before encryption no longer counts.
        Hello(clientName);
    }

    void Session::Login(std::string const& user, std::string const& password)
    {
        if (!m_transport.IsSecure())
            throw SmtpError{ L"Kabelpost does not send passwords over an unencrypted connection" };

        if (m_auth.contains("PLAIN") || !m_auth.contains("LOGIN"))
        {
            std::string credentials;
            credentials.push_back('\0');
            credentials += user;
            credentials.push_back('\0');
            credentials += password;
            Command("AUTH PLAIN " + Mime::EncodeBase64(credentials), 235);
            return;
        }

        // LOGIN: the server asks for each in turn ("334 VXNlcm5hbWU6").
        Command("AUTH LOGIN", 334);
        Command(Mime::EncodeBase64(user), 334);
        Command(Mime::EncodeBase64(password), 235);
    }

    void Session::LoginXOAuth2(std::string const& user, std::string const& accessToken)
    {
        if (!m_transport.IsSecure())
            throw SmtpError{ L"Kabelpost does not send sign-in tokens over an unencrypted connection" };

        std::string payload = "user=" + user + "\x01" + "auth=Bearer " + accessToken + "\x01\x01";
        m_transport.Write("AUTH XOAUTH2 " + Mime::EncodeBase64(payload) + "\r\n");
        auto reply = ReadReply();
        if (reply.Code == 334)
        {
            // A refusal comes as a challenge carrying the error, which the
            // client acknowledges with an empty line before the final 535.
            auto detail = Mime::DecodeBase64(reply.Text());
            m_transport.Write("\r\n");
            auto final = ReadReply();
            if (final.Code / 100 == 2) return;
            throw SmtpError{ Widen(std::to_string(final.Code) + " " + final.Text() + (detail.empty() ? "" : " " + detail)),
                             final.Code, true };
        }
        Expect(reply, 235);
    }

    void Session::Send(std::string const& from, std::vector<std::string> const& recipients, std::string_view message)
    {
        if (recipients.empty())
            throw SmtpError{ L"The message has no recipients" };
        if (m_maxSize > 0 && message.size() > m_maxSize)
            throw SmtpError{ L"The message is larger than the server accepts (" +
                                 std::to_wstring(m_maxSize / (1024 * 1024)) + L" MB)",
                             552 };

        // Addresses that are not ASCII need the server's SMTPUTF8 (RFC 6531).
        bool utf8 = !Ascii(from) ||
                    std::any_of(recipients.begin(), recipients.end(), [](auto const& r) { return !Ascii(r); });
        if (utf8 && !Has("SMTPUTF8"))
            throw SmtpError{ L"The server cannot send to or from addresses with letters outside English", 553 };

        std::string mail = "MAIL FROM:" + Path(from);
        if (m_maxSize > 0) mail += " SIZE=" + std::to_string(message.size());
        if (utf8) mail += " SMTPUTF8";
        Command(mail, 250);

        for (auto const& recipient : recipients)
        {
            m_transport.Write("RCPT TO:" + Path(recipient) + "\r\n");
            auto reply = ReadReply();
            if (reply.Code / 100 != 2)
            {
                // One refused recipient stops the message: half a delivery
                // the user did not ask for is worse than none. RSET tidies.
                m_transport.Write("RSET\r\n");
                ReadReply();
                throw SmtpError{ Widen(recipient) + L": " + Widen(std::to_string(reply.Code) + " " + reply.Text()),
                                 reply.Code };
            }
        }

        Command("DATA", 354);
        m_transport.Write(DotStuff(message));
        Expect(ReadReply(), 250);
    }

    void Session::Quit()
    {
        try
        {
            Command("QUIT", 2);
        }
        catch (...)
        {
            // The message is sent; how the server says goodbye does not matter.
        }
    }

    std::string DotStuff(std::string_view message)
    {
        std::string out;
        out.reserve(message.size() + message.size() / 50 + 8);
        bool lineStart = true;
        for (size_t i = 0; i < message.size(); ++i)
        {
            char c = message[i];
            if (lineStart && c == '.') out.push_back('.');
            lineStart = false;
            if (c == '\r')
            {
                if (i + 1 < message.size() && message[i + 1] == '\n') ++i;
                out += "\r\n";
                lineStart = true;
            }
            else if (c == '\n')
            {
                out += "\r\n";
                lineStart = true;
            }
            else
            {
                out.push_back(c);
            }
        }
        if (!lineStart) out += "\r\n";
        out += ".\r\n";
        return out;
    }
}
