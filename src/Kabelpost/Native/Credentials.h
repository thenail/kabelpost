#pragma once

#include <optional>
#include <string>

/// Passwords, app passwords and sign-ins, kept by Windows Credential Manager under
/// the user's Windows account (DESIGN.md section 14) - never in Kabelpost's
/// own files. Visible to the user in Control Panel > Credential Manager >
/// Windows Credentials, as "Kabelpost:imap:<address>".
namespace Kabelpost::Native::Credentials
{
    std::wstring ImapTarget(std::wstring const& address);
    /// A forwarded address's own SMTP relay (DESIGN.md section 5).
    std::wstring RelayTarget(std::wstring const& address);
    /// An account signed in in the browser - service "microsoft", "google"
    /// or "yahoo", as its auth - its refresh token: "Kabelpost:google:<address>".
    std::wstring SignInTarget(std::string const& service, std::wstring const& address);

    /// False if Windows would not store it. A secret longer than one
    /// credential holds is kept in parts, "<target>#1", "#2", ...
    bool Save(std::wstring const& target, std::wstring const& userName, std::string const& secret);

    std::optional<std::string> Read(std::wstring const& target);

    void Remove(std::wstring const& target);
}
