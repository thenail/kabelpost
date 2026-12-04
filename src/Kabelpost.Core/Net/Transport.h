#pragma once

#include <string>
#include <string_view>

namespace Kabelpost::Core
{
    /// A connection to a mail server, as the protocol code sees it: lines
    /// and counted bytes. The app's is SChannel over TCP (Native/TlsSocket);
    /// the tests' is a script. Implementations throw TransportError.
    class Transport
    {
    public:
        virtual ~Transport() = default;

        virtual void Write(std::string_view data) = 0;

        /// One line, without its CRLF.
        virtual std::string ReadLine() = 0;

        /// Exactly count bytes - an IMAP literal.
        virtual std::string ReadExact(size_t count) = 0;

        /// Switches to TLS where the protocol says so (STARTTLS).
        virtual void StartTls() = 0;

        /// Waits up to timeoutMs for something to read; false if nothing
        /// came. For IMAP IDLE, which waits on the server for minutes.
        virtual bool WaitForData(int timeoutMs) = 0;

        virtual bool IsSecure() const = 0;
    };

    struct TransportError
    {
        std::wstring Message;
    };
}
