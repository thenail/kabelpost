#pragma once

#include <string>
#include "Providers/Providers.h"
#include "Store/MailStore.h"

/// Adding, changing and removing accounts (DESIGN.md section 13), as the
/// host does it for the Add account page and Settings. Blocking - network
/// and server - so the host runs these on a thread of their own.
namespace Kabelpost::Mail::AccountSetup
{
    struct Detected
    {
        /// Settings to start from: found, or guessed when Found is false.
        Core::Providers::Provider Settings;
        bool Found{ false };
        /// Where they came from: "table", "mx", "autoconfig", "ispdb", "dns"
        /// or "guess" - the page says so in words.
        std::string Source;
    };

    /// The built-in table; then the domain's mail exchangers (Google,
    /// Microsoft 365); the domain's own autoconfig; Thunderbird's database
    /// for the domain, then for its mail exchanger's; the domain's DNS
    /// (RFC 6186); and a guess. Only the domain name leaves the PC.
    Detected Detect(std::wstring const& address);

    struct Outcome
    {
        bool Ok{ false };
        std::wstring Error;
        /// The server rejected the password - as against being unreachable.
        bool AuthenticationFailed{ false };
        int64_t AccountId{ 0 };
    };

    /// Signs in with these settings; only if that works is the account
    /// saved, and its password with it (Credential Manager). For a Microsoft
    /// account, password is the refresh token of a sign-in in the browser -
    /// or empty, when Windows signs the account in.
    Outcome Add(Core::Store::AccountRecord account, std::string const& password);

    /// A Microsoft account signed in to an address that is not its own.
    struct WrongAccount
    {
        std::wstring Message;
    };

    /// A Microsoft account opens only its own mailbox, but Outlook's IMAP
    /// lets the account's name in whatever address the user typed. When the
    /// account Windows signed in (UserName) is not the address, Outlook is
    /// asked for the address's mailbox with the token: an alias of the
    /// account opens, another account's mailbox does not - and that throws
    /// WrongAccount, so one account's mail never shows under another's
    /// address. Google and Yahoo open the mailbox of the account signed in,
    /// so there it must be the address itself.
    void CheckOwnMailbox(Core::Store::AccountRecord const& account, std::string const& token);

    /// Where an account sends, when it does not say: its provider's server,
    /// Microsoft 365's for a Microsoft account, or a guess from the domain.
    void FillSmtp(Core::Store::AccountRecord& account);

    /// A new password, tried before it replaces the old one.
    Outcome ChangePassword(int64_t accountId, std::string const& password);

    /// The account, its mail on this PC, and its saved password - gone. The
    /// mail on the server is not touched.
    void Remove(int64_t accountId);
}
