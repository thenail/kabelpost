#pragma once

#include <atomic>
#include <string>

/// Signing in on the mail service's own page in the user's browser - a
/// Microsoft account (Outlook.com, Hotmail, Microsoft 365), Google (Gmail,
/// Google Workspace) or Yahoo (Yahoo, AOL) - so Kabelpost never sees the
/// password (DESIGN.md section 13). For Microsoft, Windows' account broker
/// signs in the accounts Windows itself has; this is the way for every other
/// one, as other desktop mail programs do it.
///
/// OAuth 2.0 for native apps (RFC 8252): the authorization code flow with
/// PKCE, the code coming back to Kabelpost on a loopback address only this
/// PC can reach. The refresh token is kept by Credential Manager
/// (Credentials::SignInTarget); the access tokens it buys last an hour. No
/// token is ever written to a log.
///
/// A service is named as an account's auth is: "microsoft", "google" or
/// "yahoo".
namespace Kabelpost::Native::BrowserSignIn
{
    struct Tokens
    {
        bool Ok{ false };
        std::wstring Error;
        /// The account signed in, as the service names it: its address.
        std::wstring UserName;
        std::string AccessToken;
        /// Empty when a refresh does not hand out a new one.
        std::string RefreshToken;
        /// Unix seconds.
        long long ExpiresAt{ 0 };
        /// Signed in, but the user did not let Kabelpost at the mail - a box
        /// left unticked on Google's page.
        bool NoMailAccess{ false };
        /// What the service says the token allows, when it says.
        std::string Granted;
        /// A calendar token not given: the user has not let Kabelpost read
        /// the calendar - signed in before it asked, or the box left unticked.
        bool NoCalendarAccess{ false };
    };

    /// Kabelpost is registered with the service, so it can sign in there.
    bool Available(std::string const& service);

    /// "Microsoft", "Google", "Yahoo".
    std::wstring ServiceName(std::string const& service);

    /// Opens the browser at the service's sign-in page, the address filled
    /// in, and waits - up to ten minutes, or until cancel is set - for it to
    /// come back. donePage is the HTML the browser shows then. Blocking: call
    /// it off the UI thread.
    Tokens SignIn(std::string const& service, std::wstring const& loginHint, std::string const& donePage,
                  std::atomic<bool> const& cancel);

    /// A fresh access token for a refresh token. Blocking.
    Tokens Refresh(std::string const& service, std::string const& refreshToken);

    /// An access token for the account's calendar (Microsoft Graph, Google
    /// Calendar), from the same refresh token. The sign-in page asks for the
    /// calendar with the mail; an account signed in before it did must sign
    /// in once more (NoCalendarAccess). Blocking.
    Tokens RefreshCalendar(std::string const& service, std::string const& refreshToken);
}
