#include "pch.h"
#include "Native/MicrosoftSignIn.h"

#include <webauthenticationcoremanagerinterop.h>
#include <winrt/Windows.Security.Authentication.Web.Core.h>
#include <winrt/Windows.Security.Credentials.h>

namespace Kabelpost::Native::MicrosoftSignIn
{
    namespace
    {
        using namespace winrt::Windows::Security::Authentication::Web::Core;
        using namespace winrt::Windows::Security::Credentials;

        wchar_t const* AuthorityName(Authority authority)
        {
            return authority == Authority::Consumers ? L"consumers" : L"organizations";
        }

        winrt::Windows::Foundation::IAsyncOperation<WebAccountProvider> ProviderAsync(Authority authority)
        {
            return WebAuthenticationCoreManager::FindAccountProviderAsync(L"https://login.microsoft.com",
                                                                          AuthorityName(authority));
        }

        std::wstring Describe(WebTokenRequestResult const& result)
        {
            std::wstring text;
            switch (result.ResponseStatus())
            {
            case WebTokenRequestStatus::UserCancel: text = L"cancelled by the user"; break;
            case WebTokenRequestStatus::AccountSwitch: text = L"the account was switched"; break;
            case WebTokenRequestStatus::UserInteractionRequired: text = L"needs the user"; break;
            case WebTokenRequestStatus::AccountProviderNotAvailable: text = L"the provider is not available"; break;
            case WebTokenRequestStatus::ProviderError: text = L"the provider refused"; break;
            default: text = L"status " + std::to_wstring(static_cast<int>(result.ResponseStatus())); break;
            }

            if (auto error = result.ResponseError())
            {
                wchar_t code[16];
                swprintf_s(code, L"0x%08X", error.ErrorCode());
                text += std::wstring(L": ") + code + L" " + std::wstring(error.ErrorMessage());
            }
            return text;
        }

        void Take(WebTokenRequestResult const& response, TokenResult& result)
        {
            if (response.ResponseStatus() != WebTokenRequestStatus::Success || response.ResponseData().Size() == 0)
            {
                result.Error = Describe(response);
                return;
            }

            auto data = response.ResponseData().GetAt(0);
            result.Ok = true;
            result.Token = data.Token();
            if (auto account = data.WebAccount())
                result.UserName = account.UserName();
        }
    }

    winrt::Windows::Foundation::IAsyncAction FindAccountsAsync(Authority authority, std::vector<Account>& accounts)
    {
        auto provider = co_await ProviderAsync(authority);
        if (!provider) co_return;

        auto found = co_await WebAuthenticationCoreManager::FindAllAccountsAsync(provider, ClientId);
        if (found.Status() != FindAllWebAccountsStatus::Success) co_return;

        for (auto const& account : found.Accounts())
            accounts.push_back({ std::wstring(account.UserName()), std::wstring(account.Id()) });
    }

    winrt::Windows::Foundation::IAsyncAction GetMailTokenAsync(Authority authority, HWND owner, TokenResult& result,
                                                             std::wstring loginHint)
    {
        auto provider = co_await ProviderAsync(authority);
        if (!provider)
        {
            result.Error = L"Windows has no Microsoft account provider";
            co_return;
        }

        WebTokenRequest request(provider, MailScopes, ClientId);

        // Scopes as full URLs are the v2 identity platform's; without these
        // the broker reads them the old way.
        request.Properties().Insert(L"wam_compat", L"2.0");
        request.Properties().Insert(L"api-version", L"2.0");

        // Quietly first: an account Windows already has, consented before -
        // the one asked for, when there is a hint, rather than Windows' own.
        WebTokenRequestResult silent{ nullptr };
        if (loginHint.empty())
        {
            silent = co_await WebAuthenticationCoreManager::GetTokenSilentlyAsync(request);
        }
        else
        {
            auto found = co_await WebAuthenticationCoreManager::FindAllAccountsAsync(provider, ClientId);
            if (found.Status() == FindAllWebAccountsStatus::Success)
                for (auto const& account : found.Accounts())
                    if (_wcsicmp(account.UserName().c_str(), loginHint.c_str()) == 0)
                        silent = co_await WebAuthenticationCoreManager::GetTokenSilentlyAsync(request, account);
            request.AppProperties().Insert(L"LoginHint", loginHint);
        }
        if (silent && silent.ResponseStatus() == WebTokenRequestStatus::Success)
        {
            Take(silent, result);
            co_return;
        }

        // Otherwise Windows' own window: pick the account, consent once.
        // Desktop apps have no CoreWindow, so it is parented by HWND.
        auto interop = winrt::get_activation_factory<WebAuthenticationCoreManager, IWebAuthenticationCoreManagerInterop>();
        winrt::Windows::Foundation::IAsyncOperation<WebTokenRequestResult> operation{ nullptr };
        winrt::check_hresult(interop->RequestTokenForWindowAsync(
            owner, reinterpret_cast<::IInspectable*>(winrt::get_abi(request)),
            winrt::guid_of<winrt::Windows::Foundation::IAsyncOperation<WebTokenRequestResult>>(),
            winrt::put_abi(operation)));

        Take(co_await operation, result);
        if (!result.Ok && silent)
            result.Error = L"silently: " + Describe(silent) + L"; with the window: " + result.Error;
    }

    winrt::Windows::Foundation::IAsyncAction GetMailTokenSilentlyAsync(Authority authority, std::wstring userName,
                                                                     TokenResult& result)
    {
        auto provider = co_await ProviderAsync(authority);
        if (!provider)
        {
            result.Error = L"Windows has no Microsoft account provider";
            co_return;
        }

        WebTokenRequest request(provider, MailScopes, ClientId);
        request.Properties().Insert(L"wam_compat", L"2.0");
        request.Properties().Insert(L"api-version", L"2.0");

        // The account by its name, among those Windows has let Kabelpost use.
        WebAccount account{ nullptr };
        auto found = co_await WebAuthenticationCoreManager::FindAllAccountsAsync(provider, ClientId);
        if (found.Status() == FindAllWebAccountsStatus::Success)
            for (auto const& candidate : found.Accounts())
                if (_wcsicmp(candidate.UserName().c_str(), userName.c_str()) == 0)
                    account = candidate;

        auto response = account ? co_await WebAuthenticationCoreManager::GetTokenSilentlyAsync(request, account)
                                : co_await WebAuthenticationCoreManager::GetTokenSilentlyAsync(request);
        Take(response, result);
    }

    Authority AuthorityFor(std::wstring const& address)
    {
        static constexpr wchar_t const* Personal[] = { L"outlook.com", L"hotmail.com", L"live.com", L"msn.com",
                                                       L"outlook.se", L"hotmail.se", L"live.se" };
        auto at = address.rfind(L'@');
        auto domain = at == std::wstring::npos ? std::wstring() : address.substr(at + 1);
        for (auto p : Personal)
            if (_wcsicmp(domain.c_str(), p) == 0) return Authority::Consumers;
        return Authority::Organizations;
    }

    winrt::Windows::Foundation::IAsyncAction AccountsOnThisPcAsync(std::vector<std::wstring>& names)
    {
        auto add = [&](std::wstring const& name)
        {
            if (name.find(L'@') == std::wstring::npos) return;
            for (auto const& n : names)
                if (_wcsicmp(n.c_str(), name.c_str()) == 0) return;
            names.push_back(name);
        };

        // Windows keeps one key per Microsoft account signed in to it - the
        // one Windows itself uses, and those added for apps.
        HKEY key{};
        if (RegOpenKeyExW(HKEY_CURRENT_USER, LR"(Software\Microsoft\IdentityCRL\UserExtendedProperties)", 0,
                          KEY_ENUMERATE_SUB_KEYS, &key) == ERROR_SUCCESS)
        {
            wchar_t name[256];
            for (DWORD i = 0;; ++i)
            {
                DWORD length = static_cast<DWORD>(std::size(name));
                if (RegEnumKeyExW(key, i, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
                add(name);
            }
            RegCloseKey(key);
        }

        // And any Kabelpost has been given, personal or work.
        for (auto authority : { Authority::Consumers, Authority::Organizations })
        {
            try
            {
                std::vector<Account> accounts;
                co_await FindAccountsAsync(authority, accounts);
                for (auto const& a : accounts) add(a.UserName);
            }
            catch (winrt::hresult_error const&)
            {
            }
        }
    }
}
