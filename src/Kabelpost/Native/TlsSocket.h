#pragma once

#include <string>
#include <string_view>
#include "Net/Transport.h"

#define SECURITY_WIN32
// SCH_CREDENTIALS, which brings TLS 1.3, is declared only with this.
#define SCHANNEL_USE_BLACKLISTS
#include <winsock2.h>
#include <sspi.h>
#include <subauth.h>
#include <schannel.h>

namespace Kabelpost::Native
{
    /// A TCP connection that can become TLS - from the start (IMAP on 993,
    /// SMTP on 465) or part-way through (STARTTLS) - using SChannel, Windows'
    /// own TLS (DESIGN.md section 2). No OpenSSL: certificates are checked
    /// against the Windows certificate store, with Windows' own policy, and
    /// TLS 1.3 is used where Windows and the server both have it.
    ///
    /// Blocking, one connection per call site: the sync engine gives each
    /// connection a thread of its own. Throws TlsError on failure.
    class TlsSocket : public Core::Transport
    {
    public:
        TlsSocket() = default;
        ~TlsSocket();

        TlsSocket(TlsSocket const&) = delete;
        TlsSocket& operator=(TlsSocket const&) = delete;

        /// Connects in the clear; call StartTls before anything secret.
        void Connect(std::string const& host, unsigned short port, int timeoutMs = 20000);

        /// The TLS handshake, checking the server's certificate for host.
        void StartTls(std::string const& host);

        // Core::Transport
        void StartTls() override { StartTls(m_host); }
        bool IsSecure() const override { return m_secure; }
        void Write(std::string_view data) override;
        /// One line, without its CRLF. Mail protocols are line-based; a line
        /// longer than a megabyte is a broken or hostile server.
        std::string ReadLine() override;
        std::string ReadExact(size_t count) override;
        bool WaitForData(int timeoutMs) override;

        void Close();

        /// "TLS 1.3, AES-256" - what was negotiated, for the logs.
        std::wstring Describe() const;

        /// The server certificate's subject, for the logs.
        std::wstring PeerSubject() const;

    private:
        void SendRaw(char const* data, size_t size);
        /// Reads more from the socket; false at end of stream.
        bool ReceiveRaw();
        /// Decrypts what has arrived into m_plain; false when it needs more.
        bool DecryptAvailable();
        /// Gets more into m_plain; throws at the end of the stream.
        void Fill();
        void Handshake(std::string const& host, bool initial);

        SOCKET m_socket{ INVALID_SOCKET };
        CredHandle m_credentials{};
        CtxtHandle m_context{};
        bool m_haveCredentials{ false };
        bool m_haveContext{ false };
        bool m_secure{ false };
        SecPkgContext_StreamSizes m_sizes{};
        std::string m_host;

        /// Bytes from the socket not yet decrypted, and decrypted bytes not
        /// yet read.
        std::string m_raw;
        std::string m_plain;
    };

    /// What a failed connection throws: Core's transport error.
    using TlsError = Core::TransportError;
}
