#pragma once

/// Kabelpost's registrations with the services it signs in to in the browser
/// (BrowserSignIn.h). Microsoft's is in MicrosoftSignIn.h, shared with
/// Windows' account broker.
///
/// An installed app cannot keep a secret: Google and Yahoo hand a desktop
/// client a "client secret" all the same and ask for it with each token, but
/// it protects nothing and is not treated as confidential (RFC 8252, section
/// 8.5). PKCE is what keeps a sign-in Kabelpost's own. They are kept out of
/// git all the same: build.ps1 writes them from env.local (GOOGLE_CLIENT_ID,
/// GOOGLE_CLIENT_SECRET, YAHOO_CLIENT_ID, YAHOO_CLIENT_SECRET) into
/// SignInClients.local.h.
///
/// Empty: not registered, and the service's accounts use an app password
/// instead. Google: a "Desktop app" OAuth client in Google Cloud Console,
/// docs/google-sign-in.md. Yahoo: an app with the Mail permission, which
/// Yahoo grants on application, docs/yahoo-sign-in.md.
#if __has_include("SignInClients.local.h")
#include "SignInClients.local.h"
#else
namespace Kabelpost::Native::SignInClients
{
    inline constexpr char GoogleClientId[] = "";
    inline constexpr char GoogleClientSecret[] = "";

    inline constexpr char YahooClientId[] = "";
    inline constexpr char YahooClientSecret[] = "";
}
#endif
