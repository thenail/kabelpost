#include "pch.h"
#include "Mail/ImapConnection.h"
#include "Json.h"
#include "Native/Credentials.h"
#include "Native/BrowserSignIn.h"
#include "Native/MicrosoftSignIn.h"
#include "Providers/Providers.h"

namespace Kabelpost::Mail
{
    namespace
    {
        // Access tokens bought with a browser sign-in's refresh token, by
        // address, until shortly before they run out - in memory only.
        struct Cached
        {
            std::string Token;
            long long ExpiresAt{ 0 };
        };
        std::mutex CacheLock;
        std::map<std::wstring, Cached> Cache;

        Secret FromRefreshToken(Core::Store::AccountRecord const& account, std::string const& refreshToken)
        {
            Secret secret;
            {
                std::lock_guard lock(CacheLock);
                auto it = Cache.find(account.Address);
                if (it != Cache.end() && it->second.ExpiresAt - 120 > time(nullptr))
                {
                    secret.Value = it->second.Token;
                    return secret;
                }
            }

            auto tokens = Native::BrowserSignIn::Refresh(account.Auth, refreshToken);
            if (!tokens.Ok)
            {
                secret.Error = Native::BrowserSignIn::ServiceName(account.Auth) + L" sign-in: " + tokens.Error;
                return secret;
            }
            // Microsoft hands out a new refresh token with each one; the old
            // one stays good a while, but the newest is kept.
            if (!tokens.RefreshToken.empty() && tokens.RefreshToken != refreshToken)
                Native::Credentials::Save(Native::Credentials::SignInTarget(account.Auth, account.Address),
                                          Core::Json::FromUtf8(account.UserName), tokens.RefreshToken);
            {
                std::lock_guard lock(CacheLock);
                Cache[account.Address] = { tokens.AccessToken, tokens.ExpiresAt };
            }
            secret.Value = std::move(tokens.AccessToken);
            return secret;
        }
    }

    void ForgetSecret(std::wstring const& address)
    {
        std::lock_guard lock(CacheLock);
        Cache.erase(address);
    }

    Secret SecretFor(Core::Store::AccountRecord const& account)
    {
        Secret secret;
        if (Core::Providers::IsSignIn(account.Auth))
        {
            // Signed in in the browser: its refresh token. Otherwise, for a
            // Microsoft account, Windows.
            if (auto refreshToken = Native::Credentials::Read(Native::Credentials::SignInTarget(account.Auth, account.Address)))
            {
                secret = FromRefreshToken(account, *refreshToken);
                SecureZeroMemory(refreshToken->data(), refreshToken->size());
                return secret;
            }
            if (account.Auth != "microsoft")
            {
                secret.Error = Native::BrowserSignIn::ServiceName(account.Auth) + L" sign-in: no sign-in kept for " + account.Address;
                return secret;
            }

            namespace SignIn = Native::MicrosoftSignIn;
            SignIn::TokenResult token;
            // The Microsoft account's own name, which can differ from the
            // mailbox's address (AddAccount.cpp).
            SignIn::GetMailTokenSilentlyAsync(SignIn::AuthorityFor(account.Address),
                                              Core::Json::FromUtf8(account.UserName), token).get();
            if (token.Ok) secret.Value = Core::Json::ToUtf8(token.Token);
            else secret.Error = L"Microsoft sign-in: " + token.Error;
            return secret;
        }

        secret.Value = Native::Credentials::Read(Native::Credentials::ImapTarget(account.Address));
        if (!secret.Value)
            secret.Error = L"No saved password for " + account.Address;
        return secret;
    }

    ImapConnection Connect(Core::Store::AccountRecord const& account, std::string const& secret)
    {
        ImapConnection connection;
        connection.Socket = std::make_unique<Native::TlsSocket>();
        connection.Socket->Connect(account.ImapHost, static_cast<unsigned short>(account.ImapPort));

        bool implicitTls = account.ImapSecurity != "starttls";
        if (implicitTls)
            connection.Socket->StartTls(account.ImapHost);

        connection.Session = std::make_unique<Core::Imap::Session>(*connection.Socket);
        connection.Session->ReadGreeting();
        if (!implicitTls)
            connection.Session->StartTls();

        if (Core::Providers::IsSignIn(account.Auth))
            connection.Session->LoginXOAuth2(account.UserName, secret);
        else
            connection.Session->Login(account.UserName, secret);
        return connection;
    }
}
