#include "pch.h"
#include "Native/TlsSocket.h"

#include <ws2tcpip.h>
#include <wincrypt.h>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "secur32.lib")
#pragma comment(lib, "crypt32.lib")

namespace Kabelpost::Native
{
    namespace
    {
        constexpr DWORD ContextFlags = ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT | ISC_REQ_CONFIDENTIALITY |
                                       ISC_REQ_EXTENDED_ERROR | ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_STREAM;

        std::wstring Widen(std::string const& text)
        {
            return std::wstring(text.begin(), text.end());
        }

        std::wstring Hex(long value)
        {
            wchar_t buffer[16];
            swprintf_s(buffer, L"0x%08lX", static_cast<unsigned long>(value));
            return buffer;
        }

        [[noreturn]] void Fail(std::wstring const& what, long code)
        {
            throw TlsError{ what + L" (" + Hex(code) + L")" };
        }

        void EnsureWinsock()
        {
            static bool const started = []
            {
                WSADATA data{};
                return WSAStartup(MAKEWORD(2, 2), &data) == 0;
            }();
            if (!started) throw TlsError{ L"Winsock could not start" };
        }
    }

    TlsSocket::~TlsSocket()
    {
        Close();
    }

    void TlsSocket::Connect(std::string const& host, unsigned short port, int timeoutMs)
    {
        EnsureWinsock();
        m_host = host;

        addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;

        addrinfo* found = nullptr;
        if (int error = getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &found); error != 0)
            Fail(L"Could not find " + Widen(host), error);

        // Every address the name has, IPv6 and IPv4, until one answers.
        int lastError = 0;
        for (auto address = found; address && m_socket == INVALID_SOCKET; address = address->ai_next)
        {
            SOCKET s = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
            if (s == INVALID_SOCKET) continue;

            if (connect(s, address->ai_addr, static_cast<int>(address->ai_addrlen)) == 0)
            {
                m_socket = s;
                break;
            }
            lastError = WSAGetLastError();
            closesocket(s);
        }
        freeaddrinfo(found);

        if (m_socket == INVALID_SOCKET)
            Fail(L"Could not connect to " + Widen(host) + L":" + std::to_wstring(port), lastError);

        // A server that stops answering must not hold a thread for ever.
        DWORD timeout = static_cast<DWORD>(timeoutMs);
        setsockopt(m_socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char const*>(&timeout), sizeof(timeout));
        setsockopt(m_socket, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<char const*>(&timeout), sizeof(timeout));
    }

    void TlsSocket::StartTls(std::string const& host)
    {
        // SCH_CREDENTIALS is what offers TLS 1.3, from Windows 11 and Server
        // 2022. Older Windows refuses it, and gets SCHANNEL_CRED instead -
        // TLS 1.2, which every mail provider still takes. Either way TLS 1.0
        // and 1.1 are off, and Windows checks the certificate and its name.
        DWORD flags = SCH_USE_STRONG_CRYPTO | SCH_CRED_AUTO_CRED_VALIDATION | SCH_CRED_NO_DEFAULT_CREDS |
                      SCH_CRED_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT | SCH_CRED_IGNORE_REVOCATION_OFFLINE;

        TLS_PARAMETERS parameters{};
        parameters.grbitDisabledProtocols = SP_PROT_SSL3_CLIENT | SP_PROT_TLS1_0_CLIENT | SP_PROT_TLS1_1_CLIENT;

        SCH_CREDENTIALS modern{};
        modern.dwVersion = SCH_CREDENTIALS_VERSION;
        modern.dwFlags = flags;
        modern.cTlsParameters = 1;
        modern.pTlsParameters = &parameters;

        SECURITY_STATUS status = AcquireCredentialsHandleW(nullptr, const_cast<wchar_t*>(UNISP_NAME_W),
                                                           SECPKG_CRED_OUTBOUND, nullptr, &modern, nullptr,
                                                           nullptr, &m_credentials, nullptr);
        if (status != SEC_E_OK)
        {
            SCHANNEL_CRED legacy{};
            legacy.dwVersion = SCHANNEL_CRED_VERSION;
            legacy.dwFlags = flags;
            legacy.grbitEnabledProtocols = SP_PROT_TLS1_2_CLIENT;
            status = AcquireCredentialsHandleW(nullptr, const_cast<wchar_t*>(UNISP_NAME_W), SECPKG_CRED_OUTBOUND,
                                               nullptr, &legacy, nullptr, nullptr, &m_credentials, nullptr);
        }
        if (status != SEC_E_OK)
            Fail(L"TLS is not available", status);
        m_haveCredentials = true;

        Handshake(host, true);

        status = QueryContextAttributesW(&m_context, SECPKG_ATTR_STREAM_SIZES, &m_sizes);
        if (status != SEC_E_OK)
            Fail(L"TLS stream sizes unavailable", status);

        m_secure = true;

        // Whatever arrived in the clear before the handshake is not to be
        // trusted, and a server has no business sending any.
        m_plain.clear();
    }

    void TlsSocket::Handshake(std::string const& host, bool initial)
    {
        auto target = Widen(host);
        DWORD attributes = 0;

        auto sendToken = [this](SecBuffer& token)
        {
            if (token.cbBuffer && token.pvBuffer)
            {
                SendRaw(static_cast<char const*>(token.pvBuffer), token.cbBuffer);
                FreeContextBuffer(token.pvBuffer);
                token.pvBuffer = nullptr;
            }
        };

        if (initial)
        {
            SecBuffer out{ 0, SECBUFFER_TOKEN, nullptr };
            SecBufferDesc outDesc{ SECBUFFER_VERSION, 1, &out };
            SECURITY_STATUS status = InitializeSecurityContextW(&m_credentials, nullptr, target.data(), ContextFlags,
                                                                0, 0, nullptr, 0, &m_context, &outDesc,
                                                                &attributes, nullptr);
            if (status != SEC_I_CONTINUE_NEEDED)
                Fail(L"TLS could not begin", status);
            m_haveContext = true;
            sendToken(out);
        }

        for (bool needMore = initial && m_raw.empty();;)
        {
            if (needMore && !ReceiveRaw())
                throw TlsError{ L"The server closed the connection during the TLS handshake" };

            SecBuffer in[2]{ { static_cast<unsigned long>(m_raw.size()), SECBUFFER_TOKEN, m_raw.data() },
                             { 0, SECBUFFER_EMPTY, nullptr } };
            SecBufferDesc inDesc{ SECBUFFER_VERSION, 2, in };
            SecBuffer out[1]{ { 0, SECBUFFER_TOKEN, nullptr } };
            SecBufferDesc outDesc{ SECBUFFER_VERSION, 1, out };

            SECURITY_STATUS status = InitializeSecurityContextW(&m_credentials, &m_context, target.data(),
                                                                ContextFlags, 0, 0, &inDesc, 0, nullptr,
                                                                &outDesc, &attributes, nullptr);

            if (status == SEC_E_INCOMPLETE_MESSAGE)
            {
                needMore = true;
                continue;
            }

            // The server asked for a client certificate, as Gmail's and
            // Outlook's SMTP servers do. Asked again with the same input,
            // SChannel goes on without one (SCH_CRED_NO_DEFAULT_CREDS) -
            // waiting for more instead leaves both sides waiting.
            if (status == SEC_I_INCOMPLETE_CREDENTIALS)
            {
                needMore = false;
                continue;
            }

            // A token can come with an error too: the alert that says why.
            sendToken(out[0]);

            if (FAILED(status))
            {
                // The common ones in words; the rest by number.
                switch (status)
                {
                case SEC_E_UNTRUSTED_ROOT: throw TlsError{ L"The server's certificate is not trusted" };
                case SEC_E_WRONG_PRINCIPAL: throw TlsError{ L"The server's certificate is for another name" };
                case SEC_E_CERT_EXPIRED: throw TlsError{ L"The server's certificate has expired" };
                default: Fail(L"The TLS handshake failed", status);
                }
            }

            // What the server sent beyond this handshake message.
            if (in[1].BufferType == SECBUFFER_EXTRA && in[1].cbBuffer)
                m_raw = m_raw.substr(m_raw.size() - in[1].cbBuffer);
            else
                m_raw.clear();

            if (status == SEC_E_OK)
                return;

            needMore = m_raw.empty();
        }
    }

    void TlsSocket::SendRaw(char const* data, size_t size)
    {
        while (size > 0)
        {
            int sent = send(m_socket, data, static_cast<int>(std::min<size_t>(size, 1 << 20)), 0);
            if (sent == SOCKET_ERROR)
                Fail(L"Could not send", WSAGetLastError());
            data += sent;
            size -= sent;
        }
    }

    bool TlsSocket::ReceiveRaw()
    {
        char buffer[16 * 1024];
        int received = recv(m_socket, buffer, sizeof(buffer), 0);
        if (received == SOCKET_ERROR)
        {
            int error = WSAGetLastError();
            if (error == WSAETIMEDOUT) throw TlsError{ L"The server stopped answering" };
            Fail(L"Could not receive", error);
        }
        if (received == 0) return false;
        m_raw.append(buffer, received);
        return true;
    }

    bool TlsSocket::DecryptAvailable()
    {
        if (m_raw.empty()) return false;

        SecBuffer buffers[4]{ { static_cast<unsigned long>(m_raw.size()), SECBUFFER_DATA, m_raw.data() },
                              { 0, SECBUFFER_EMPTY, nullptr },
                              { 0, SECBUFFER_EMPTY, nullptr },
                              { 0, SECBUFFER_EMPTY, nullptr } };
        SecBufferDesc desc{ SECBUFFER_VERSION, 4, buffers };

        SECURITY_STATUS status = DecryptMessage(&m_context, &desc, 0, nullptr);
        if (status == SEC_E_INCOMPLETE_MESSAGE) return false;
        if (status == SEC_I_CONTEXT_EXPIRED) throw TlsError{ L"The server ended the TLS session" };
        if (status != SEC_E_OK && status != SEC_I_RENEGOTIATE)
            Fail(L"Could not decrypt", status);

        // Decrypted in place, inside m_raw: copied out before m_raw moves on.
        std::string extra;
        for (auto const& b : buffers)
        {
            if (b.BufferType == SECBUFFER_DATA && b.cbBuffer)
                m_plain.append(static_cast<char const*>(b.pvBuffer), b.cbBuffer);
            else if (b.BufferType == SECBUFFER_EXTRA && b.cbBuffer)
                extra.assign(static_cast<char const*>(b.pvBuffer), b.cbBuffer);
        }
        m_raw = std::move(extra);

        // TLS 1.3 sends handshake messages after the handshake - session
        // tickets, key updates - which SChannel hands back to be processed.
        if (status == SEC_I_RENEGOTIATE)
            Handshake(m_host, false);

        return true;
    }

    void TlsSocket::Write(std::string_view data)
    {
        if (!m_secure)
        {
            SendRaw(data.data(), data.size());
            return;
        }

        while (!data.empty())
        {
            size_t chunk = std::min<size_t>(data.size(), m_sizes.cbMaximumMessage);
            std::string packet(m_sizes.cbHeader + chunk + m_sizes.cbTrailer, '\0');
            memcpy(packet.data() + m_sizes.cbHeader, data.data(), chunk);

            SecBuffer buffers[4]{
                { m_sizes.cbHeader, SECBUFFER_STREAM_HEADER, packet.data() },
                { static_cast<unsigned long>(chunk), SECBUFFER_DATA, packet.data() + m_sizes.cbHeader },
                { m_sizes.cbTrailer, SECBUFFER_STREAM_TRAILER, packet.data() + m_sizes.cbHeader + chunk },
                { 0, SECBUFFER_EMPTY, nullptr } };
            SecBufferDesc desc{ SECBUFFER_VERSION, 4, buffers };

            SECURITY_STATUS status = EncryptMessage(&m_context, 0, &desc, 0);
            if (status != SEC_E_OK)
                Fail(L"Could not encrypt", status);

            SendRaw(packet.data(), buffers[0].cbBuffer + buffers[1].cbBuffer + buffers[2].cbBuffer);
            data.remove_prefix(chunk);
        }
    }

    void TlsSocket::Fill()
    {
        if (m_secure)
        {
            if (DecryptAvailable()) return;
            if (!ReceiveRaw()) throw TlsError{ L"The server closed the connection" };
        }
        else
        {
            if (!ReceiveRaw()) throw TlsError{ L"The server closed the connection" };
            m_plain += m_raw;
            m_raw.clear();
        }
    }

    std::string TlsSocket::ReadLine()
    {
        constexpr size_t MaxLine = 1 << 20;
        size_t searched = 0;
        for (;;)
        {
            if (auto end = m_plain.find("\r\n", searched); end != std::string::npos)
            {
                std::string line = m_plain.substr(0, end);
                m_plain.erase(0, end + 2);
                return line;
            }
            searched = m_plain.empty() ? 0 : m_plain.size() - 1;
            if (m_plain.size() > MaxLine)
                throw TlsError{ L"The server sent a line too long to be real" };
            Fill();
        }
    }

    std::string TlsSocket::ReadExact(size_t count)
    {
        while (m_plain.size() < count)
            Fill();
        std::string bytes = m_plain.substr(0, count);
        m_plain.erase(0, count);
        return bytes;
    }

    bool TlsSocket::WaitForData(int timeoutMs)
    {
        // Already here, decrypted or not.
        if (!m_plain.empty()) return true;
        if (m_secure && !m_raw.empty() && DecryptAvailable() && !m_plain.empty()) return true;

        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(m_socket, &readable);
        timeval timeout{ timeoutMs / 1000, (timeoutMs % 1000) * 1000 };
        int ready = select(0, &readable, nullptr, nullptr, &timeout);
        if (ready == SOCKET_ERROR)
            Fail(L"The connection failed", WSAGetLastError());
        return ready > 0;
    }

    void TlsSocket::Close()
    {
        if (m_haveContext)
        {
            DeleteSecurityContext(&m_context);
            m_haveContext = false;
        }
        if (m_haveCredentials)
        {
            FreeCredentialsHandle(&m_credentials);
            m_haveCredentials = false;
        }
        if (m_socket != INVALID_SOCKET)
        {
            closesocket(m_socket);
            m_socket = INVALID_SOCKET;
        }
        m_secure = false;
    }

    std::wstring TlsSocket::Describe() const
    {
        if (!m_secure) return L"not encrypted";

        std::wstring text;
        SecPkgContext_ConnectionInfo info{};
        if (QueryContextAttributesW(const_cast<CtxtHandle*>(&m_context), SECPKG_ATTR_CONNECTION_INFO, &info) == SEC_E_OK)
        {
            if (info.dwProtocol & SP_PROT_TLS1_3_CLIENT) text = L"TLS 1.3";
            else if (info.dwProtocol & SP_PROT_TLS1_2_CLIENT) text = L"TLS 1.2";
            else text = L"TLS (" + Hex(static_cast<long>(info.dwProtocol)) + L")";
        }

        SecPkgContext_CipherInfo cipher{};
        if (QueryContextAttributesW(const_cast<CtxtHandle*>(&m_context), SECPKG_ATTR_CIPHER_INFO, &cipher) == SEC_E_OK)
            text += std::wstring(L", ") + cipher.szCipherSuite;

        return text;
    }

    std::wstring TlsSocket::PeerSubject() const
    {
        PCCERT_CONTEXT certificate = nullptr;
        if (QueryContextAttributesW(const_cast<CtxtHandle*>(&m_context), SECPKG_ATTR_REMOTE_CERT_CONTEXT,
                                    &certificate) != SEC_E_OK || !certificate)
            return {};

        wchar_t name[256]{};
        CertGetNameStringW(certificate, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, 256);
        wchar_t issuer[256]{};
        CertGetNameStringW(certificate, CERT_NAME_SIMPLE_DISPLAY_TYPE, CERT_NAME_ISSUER_FLAG, nullptr, issuer, 256);
        CertFreeCertificateContext(certificate);
        return std::wstring(name) + L" (issued by " + issuer + L")";
    }
}
