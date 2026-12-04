#pragma once

#include <string>
#include <vector>

#include <winrt/Windows.Foundation.h>

/// Signing in to Microsoft accounts through Windows itself - Web Account
/// Manager (DESIGN.md section 13) - so an account already on the PC needs no
/// password typed into Kabelpost, and the token is refreshed by Windows.
///
/// M0 spike: enough to prove that Windows hands out a token Outlook's IMAP
/// server accepts. The account model around it comes in M3.
namespace Kabelpost::Native::MicrosoftSignIn
{
    /// Kabelpost's app registration in Microsoft Entra: a public client, so
    /// the ID is not a secret.
    inline constexpr wchar_t ClientId[] = L"95b9b792-ee54-4fc4-a094-925e44aacaa3";

    /// IMAP and SMTP on Outlook.com and Microsoft 365, and a refresh token.
    inline constexpr wchar_t MailScopes[] =
        L"https://outlook.office.com/IMAP.AccessAsUser.All https://outlook.office.com/SMTP.Send offline_access";

    /// "consumers" (Outlook.com, Hotmail) or "organizations" (work, school).
    enum class Authority { Consumers, Organizations };

    struct Account
    {
        std::wstring UserName;
        std::wstring Id;
    };

    struct TokenResult
    {
        bool Ok{ false };
        std::wstring Token;
        /// The account the token is for: its address is the IMAP user name.
        std::wstring UserName;
        /// What went wrong, in Windows' or the provider's words.
        std::wstring Error;
    };

    /// The accounts of this kind that Windows knows and has let Kabelpost
    /// use. The caller keeps accounts alive until the action completes.
    winrt::Windows::Foundation::IAsyncAction FindAccountsAsync(Authority authority, std::vector<Account>& accounts);

    /// A token for the mail scopes: silently when Windows can, otherwise with
    /// Windows' own sign-in and consent window, parented to owner. The caller
    /// keeps result alive until the action completes.
    ///
    /// With a login hint, only an account of that name is used silently -
    /// not whichever account Windows itself is signed in with - and the
    /// window starts at that name.
    winrt::Windows::Foundation::IAsyncAction GetMailTokenAsync(Authority authority, HWND owner, TokenResult& result,
                                                             std::wstring loginHint = {});

    /// A token for the mail scopes for this account, without any window -
    /// for the sync threads. Fails with "needs the user" when Windows wants
    /// the user to sign in or consent again; the account then shows that.
    winrt::Windows::Foundation::IAsyncAction GetMailTokenSilentlyAsync(Authority authority, std::wstring userName,
                                                                     TokenResult& result);

    /// The Microsoft accounts on this PC: those Windows itself is signed in
    /// with (as Settings > Accounts lists them) and those Kabelpost has been
    /// given before. Names only; nothing is signed in to. Asynchronous: the
    /// UI thread must never wait on Windows' account broker.
    winrt::Windows::Foundation::IAsyncAction AccountsOnThisPcAsync(std::vector<std::wstring>& names);

    /// Outlook.com and its siblings are personal accounts; a Microsoft 365
    /// address on its own domain is a work or school one.
    Authority AuthorityFor(std::wstring const& address);
}
