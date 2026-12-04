#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

/// Settings for the major mail providers (DESIGN.md section 13), so adding
/// an account takes an address and a password and nothing else. The table is
/// a data file, providers.json beside the exe, so a provider can be added
/// without a new build. Everything else is found by Autoconfig.h.
namespace Kabelpost::Core::Providers
{
    struct Provider
    {
        std::wstring Name;
        std::string ImapHost;
        int ImapPort{ 993 };
        std::string ImapSecurity{ "tls" };
        std::string SmtpHost;
        int SmtpPort{ 465 };
        std::string SmtpSecurity{ "tls" };
        /// "password", "app-password" (2-step verification and an app
        /// password required), "microsoft" (sign-in through Windows or the
        /// browser), or "oauth" (a sign-in Kabelpost cannot do yet).
        std::string Auth{ "password" };
        /// What the user must do first, if anything, in English.
        std::wstring Note;
        /// The IMAP user name; empty means the address itself.
        std::string UserName;
        /// The server puts what is sent through it in Sent by itself.
        bool SavesSent{ false };
        /// The service whose page in the browser signs the account in instead
        /// of a password - "google", "yahoo" - when Kabelpost is registered
        /// with it; empty for none.
        std::string SignIn;
    };

    /// Loads the table from providers.json's text; false if it is not
    /// valid. Until loaded, Find finds nothing.
    bool LoadTable(std::string_view json);

    /// Loads the table from a file; false if it cannot be read.
    bool LoadTableFile(std::wstring const& path);

    /// The provider for an address's domain, if the table knows it.
    std::optional<Provider> Find(std::wstring_view address);

    /// An account's auth that signs in on the service's page and logs in
    /// to IMAP and SMTP with a token (XOAUTH2): "microsoft", "google",
    /// "yahoo".
    inline bool IsSignIn(std::string_view auth)
    {
        return auth == "microsoft" || auth == "google" || auth == "yahoo";
    }

    /// The part after the @, in lower case.
    std::wstring DomainOf(std::wstring_view address);
}
