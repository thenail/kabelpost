#pragma once

#include <string>
#include "Net/Transport.h"

namespace Testing
{
    /// Plays a server: what it will send, and a record of what the client
    /// wrote, so a test can check both sides of the conversation.
    class ScriptedTransport : public Kabelpost::Core::Transport
    {
    public:
        explicit ScriptedTransport(std::string serverOutput, bool secure = true)
            : m_input(std::move(serverOutput)), m_secure(secure) {}

        void Write(std::string_view data) override { Written += data; }

        std::string ReadLine() override
        {
            auto end = m_input.find("\r\n", m_at);
            if (end == std::string::npos) throw Kabelpost::Core::TransportError{ L"script ran out" };
            auto line = m_input.substr(m_at, end - m_at);
            m_at = end + 2;
            return line;
        }

        std::string ReadExact(size_t count) override
        {
            if (m_at + count > m_input.size()) throw Kabelpost::Core::TransportError{ L"script ran out" };
            auto bytes = m_input.substr(m_at, count);
            m_at += count;
            return bytes;
        }

        void StartTls() override { m_secure = true; StartedTls = true; }
        bool WaitForData(int) override { return m_at < m_input.size(); }
        bool IsSecure() const override { return m_secure; }

        std::string Written;
        bool StartedTls{ false };

    private:
        std::string m_input;
        size_t m_at{ 0 };
        bool m_secure;
    };
}
