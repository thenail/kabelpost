# Registering Kabelpost with Yahoo (Yahoo and AOL)

Yahoo lets only apps it has approved sign in to Yahoo and AOL mail over IMAP.
Until Kabelpost is approved, Yahoo and AOL addresses use app passwords. The
code for Yahoo sign-in is in place (`src/Kabelpost/Native/BrowserSignIn.cpp`),
but nothing is offered until `YAHOO_CLIENT_ID` is set in `env.local`
(`src/Kabelpost/Native/SignInClients.h` explains how).

## 1. Apply for access

Use the form on Yahoo's [Developer Access](https://senders.yahooinc.com/developer/developer-access)
page. A draft of the answers is below. Check the company name before you send
it: the application is in Kabelpost's name and nagel.se's, not yours.

> **Product:** Kabelpost, an email app for Windows 11 (desktop, Microsoft Store
> and direct download), at https://kabelpost.nagel.se.
>
> **Publisher:** nagel.se, Sweden. Contact: kabelpost@nagel.se.
>
> **What we need:** IMAP and SMTP access with OAuth 2.0 (XOAUTH2) for Yahoo and
> AOL users who add their account to Kabelpost, with read/write mail permission
> (mail-w) and OpenID Connect for the user's email address.
>
> **How the data is handled:** Kabelpost is a desktop mail client. It connects
> directly from the user's PC to Yahoo's IMAP and SMTP servers. There is no
> Kabelpost server: mail is stored only on the user's own PC, and nothing is
> sent to the developer. The refresh token is kept in Windows Credential
> Manager. Kabelpost has no advertising, analytics or telemetry, and no mail
> data is sold or shared. The privacy policy is at
> https://kabelpost.nagel.se/privacy.
>
> **Sign-in:** OAuth 2.0 authorization code flow with PKCE in the user's
> default browser, with a loopback redirect (RFC 8252). Kabelpost never sees
> the user's Yahoo password.
>
> **Expected users:** a new product, starting with a few hundred users.

## 2. Once approved

1. Create the app at [developer.yahoo.com/apps](https://developer.yahoo.com/apps/),
   named **Kabelpost**, as an installed or desktop application.
2. For the redirect URI, give `http://localhost`. Kabelpost listens on a
   loopback port that changes each time (`http://localhost:<port>`). If
   Yahoo's registration only accepts an exact address, Kabelpost needs a fixed
   port instead. That's a small change in `BrowserSignIn.cpp`.
3. Under API permissions, choose **OpenID Connect (Email)** and **Mail
   (Read/Write)**.
4. Put the client ID and secret in `env.local` as `YAHOO_CLIENT_ID=…` and
   `YAHOO_CLIENT_SECRET=…`, then build with `build.ps1`.
5. Try both a Yahoo address and an AOL address. Check these, which have not yet
   been tried against Yahoo:
   - The scopes `openid email mail-w`.
   - That the ID token carries the address. Kabelpost checks that the account
     signed in is the address typed.
