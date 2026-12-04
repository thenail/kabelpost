#include "pch.h"
#include "Mail/AccountSetup.h"
#include "Json.h"
#include "Mail/ImapConnection.h"
#include "Native/Credentials.h"
#include "Native/Net.h"
#include "Providers/Autoconfig.h"
#include "Strings.h"
#include "Trace.h"

namespace Kabelpost::Mail::AccountSetup
{
    namespace
    {
        using Core::Providers::Provider;

        std::optional<Provider> Autoconfig(std::wstring const& url, std::wstring const& address)
        {
            auto xml = Native::Net::HttpsGet(url);
            return xml ? Core::Providers::ParseAutoconfig(*xml, address) : std::nullopt;
        }

        Outcome Describe(std::exception_ptr error)
        {
            Outcome outcome;
            try { std::rethrow_exception(error); }
            catch (WrongAccount const& e) { outcome.Error = e.Message; }
            catch (Core::TransportError const& e) { outcome.Error = e.Message; }
            catch (Core::Imap::ImapError const& e)
            {
                outcome.Error = e.Message;
                outcome.AuthenticationFailed = e.AuthenticationFailed;
            }
            catch (Core::Store::StoreError const& e) { outcome.Error = e.Message; }
            catch (winrt::hresult_error const& e) { outcome.Error = std::wstring(e.message()); }
            catch (...) { outcome.Error = L"unknown error"; }
            return outcome;
        }

        /// Signs in and lists the folders: the settings work.
        void Try(Core::Store::AccountRecord const& account, std::string const& secret)
        {
            auto connection = Connect(account, secret);
            connection.Session->ListFolders();
            connection.Session->Logout();
        }
    }

    Detected Detect(std::wstring const& address)
    {
        Detected result;
        auto domain = Core::Providers::DomainOf(address);
        auto found = [&](std::optional<Provider> provider, char const* source)
        {
            if (!provider) return false;
            result.Settings = std::move(*provider);
            result.Found = true;
            result.Source = source;
            Trace::Log(L"setup: settings for " + domain + L" from " + Core::Json::FromUtf8(source));
            return true;
        };

        if (found(Core::Providers::Find(address), "table")) return result;

        // Who handles the domain's mail. Google and Microsoft are known
        // whatever the domain; anyone else may be in Thunderbird's database.
        auto exchangers = Native::Net::MailExchangers(domain);
        if (!exchangers.empty() && found(Core::Providers::FromMailExchanger(exchangers.front()), "mx")) return result;

        // Only the domain goes in these addresses, never the user's address.
        if (found(Autoconfig(L"https://autoconfig." + domain + L"/mail/config-v1.1.xml", address), "autoconfig")) return result;
        if (found(Autoconfig(L"https://" + domain + L"/.well-known/autoconfig/mail/config-v1.1.xml", address), "autoconfig")) return result;
        if (found(Autoconfig(L"https://autoconfig.thunderbird.net/v1.1/" + domain, address), "ispdb")) return result;
        if (!exchangers.empty())
        {
            auto host = Core::Providers::BaseDomain(exchangers.front());
            if (host != domain && found(Autoconfig(L"https://autoconfig.thunderbird.net/v1.1/" + host, address), "ispdb"))
                return result;
        }

        if (auto service = Native::Net::ImapService(domain))
        {
            Provider p = Core::Providers::Guess(address);
            p.ImapHost = Core::Json::ToUtf8(service->Host);
            p.ImapPort = service->Port;
            p.ImapSecurity = service->Tls ? "tls" : "starttls";
            if (found(p, "dns")) return result;
        }

        result.Settings = Core::Providers::Guess(address);
        result.Source = "guess";
        return result;
    }

    void CheckOwnMailbox(Core::Store::AccountRecord const& account, std::string const& token)
    {
        auto name = Core::Json::FromUtf8(account.UserName);
        if (!Core::Providers::IsSignIn(account.Auth) || _wcsicmp(name.c_str(), account.Address.c_str()) == 0) return;

        // Google and Yahoo: the account signed in is the mailbox, so it must
        // be the address's own account.
        if (account.Auth != "microsoft")
        {
            Trace::Log(L"setup: " + account.Address + L" is not the account signed in");
            throw WrongAccount{ Strings::Format(L"WrongMicrosoftAccount", { name, account.Address }) };
        }

        auto asAddress = account;
        asAddress.UserName = Core::Json::ToUtf8(account.Address);
        try
        {
            auto connection = Connect(asAddress, token);
            connection.Session->Logout();
        }
        catch (Core::Imap::ImapError const& e)
        {
            // "User is authenticated but not connected": the token is good,
            // the mailbox is someone else's.
            if (!e.AuthenticationFailed && e.Message.find(L"not connected") == std::wstring::npos) throw;
            Trace::Log(L"setup: " + account.Address + L" is not the mailbox of the Microsoft account signed in");
            throw WrongAccount{ Strings::Format(L"WrongMicrosoftAccount", { name, account.Address }) };
        }
    }

    void FillSmtp(Core::Store::AccountRecord& account)
    {
        if (!account.SmtpHost.empty()) return;
        auto provider = Core::Providers::Find(account.Address);
        if (!provider && account.Auth == "microsoft")
            provider = Core::Providers::FromMailExchanger(L"x.mail.protection.outlook.com");
        if (!provider) provider = Core::Providers::Guess(account.Address);
        account.SmtpHost = provider->SmtpHost;
        account.SmtpPort = provider->SmtpPort;
        account.SmtpSecurity = provider->SmtpSecurity;
        account.ServerSavesSent = provider->SavesSent;
    }

    Outcome Add(Core::Store::AccountRecord account, std::string const& password)
    {
        FillSmtp(account);
        try
        {
            // Signed in in the browser, password is the refresh token, kept
            // from now on; a Microsoft account signed in by Windows has none,
            // and Windows hands out the token for the account now.
            std::string secret = password;
            bool browser = Core::Providers::IsSignIn(account.Auth) && !password.empty();
            if (Core::Providers::IsSignIn(account.Auth))
            {
                ForgetSecret(account.Address);
                auto target = Native::Credentials::SignInTarget(account.Auth, account.Address);
                if (browser && !Native::Credentials::Save(target, Core::Json::FromUtf8(account.UserName), password))
                    throw Core::TransportError{ L"Windows would not store the sign-in" };
                try
                {
                    auto token = SecretFor(account);
                    if (!token.Value) throw Core::TransportError{ token.Error };
                    secret = *token.Value;
                    CheckOwnMailbox(account, secret);
                    Try(account, secret);
                }
                catch (...)
                {
                    if (browser) Native::Credentials::Remove(target);
                    ForgetSecret(account.Address);
                    throw;
                }
            }
            else
            {
                Try(account, secret);
            }

            if (account.Auth == "password" &&
                !Native::Credentials::Save(Native::Credentials::ImapTarget(account.Address), account.Address, password))
                throw Core::TransportError{ L"Windows would not store the password" };

            Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
            Outcome outcome;
            outcome.Ok = true;
            outcome.AccountId = store.SaveAccount(account);
            Trace::Log(L"setup: added " + account.Address);
            return outcome;
        }
        catch (...)
        {
            auto outcome = Describe(std::current_exception());
            Trace::Log(L"setup: could not add " + account.Address + L": " + outcome.Error);
            return outcome;
        }
    }

    Outcome ChangePassword(int64_t accountId, std::string const& password)
    {
        try
        {
            Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
            auto account = store.Account(accountId);
            if (!account) throw Core::Store::StoreError{ L"The account is gone" };
            Try(*account, password);
            if (!Native::Credentials::Save(Native::Credentials::ImapTarget(account->Address), account->Address, password))
                throw Core::TransportError{ L"Windows would not store the password" };
            Outcome outcome;
            outcome.Ok = true;
            outcome.AccountId = accountId;
            return outcome;
        }
        catch (...)
        {
            return Describe(std::current_exception());
        }
    }

    void Remove(int64_t accountId)
    {
        try
        {
            Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
            if (auto account = store.Account(accountId))
            {
                Native::Credentials::Remove(Native::Credentials::ImapTarget(account->Address));
                for (auto service : { "microsoft", "google", "yahoo" })
                    Native::Credentials::Remove(Native::Credentials::SignInTarget(service, account->Address));
                ForgetSecret(account->Address);
                store.RemoveAccount(accountId);
                Trace::Log(L"setup: removed " + account->Address);
            }
        }
        catch (Core::Store::StoreError const& e)
        {
            Trace::Log(L"setup: could not remove: " + e.Message);
        }
    }
}
