#pragma once

#include <memory>
#include <optional>
#include <string>
#include "Imap/Imap.h"
#include "Native/TlsSocket.h"
#include "Store/MailStore.h"

namespace Kabelpost::Mail
{
    /// A signed-in IMAP session and the connection under it.
    struct ImapConnection
    {
        std::unique_ptr<Native::TlsSocket> Socket;
        std::unique_ptr<Core::Imap::Session> Session;
    };

    /// What signs an account in: its saved password, or for a Microsoft
    /// account an access token - bought with the refresh token of a sign-in
    /// in the browser, or handed out silently by Windows. Error says why not.
    struct Secret
    {
        std::optional<std::string> Value;
        std::wstring Error;
    };

    /// Must run on a thread with a (multi-threaded) COM apartment.
    Secret SecretFor(Core::Store::AccountRecord const& account);

    /// Drops the access token kept for an address - when its account is
    /// removed, or signed in to again.
    void ForgetSecret(std::wstring const& address);

    /// Connects, secures (TLS from the start, or STARTTLS), and signs in.
    /// Throws Core::TransportError or Core::Imap::ImapError.
    ImapConnection Connect(Core::Store::AccountRecord const& account, std::string const& secret);
}
