#pragma once

#include "AddAccountPage.g.h"
#include "Json.h"

namespace winrt::Kabelpost::implementation
{
    struct AddAccountPage : AddAccountPageT<AddAccountPage>
    {
        AddAccountPage();

        void Reset();
        void Begin(hstring const& address);

    private:
        enum class Step { Start, Busy, Form };

        void Show(Step step);
        fire_and_forget BuildWindowsAccounts();
        void Continue();
        /// A Microsoft account on this PC, by name: Outlook.com settings,
        /// signed in through Windows, its address editable.
        void StartMicrosoft(std::wstring const& accountName);
        void OnSettingsDetected(::Kabelpost::Core::Json::Value const& message);
        void ShowForm(::Kabelpost::Core::Json::Value const& settings, std::string const& source);
        /// The form for signing in on the service's page, or with a password.
        void UpdateAuth();
        /// Signing in on the service's page, not with a password.
        bool InBrowser() const { return !m_signIn.empty() && !m_usePassword; }
        fire_and_forget SignIn();
        /// Hands the account to the host to try and keep.
        void Finish(::Kabelpost::Core::Json::Value const& account, std::wstring const& password);
        /// Stops waiting for the browser - the page left, or started over.
        void CancelBrowser();
        void OnAccountResult(::Kabelpost::Core::Json::Value const& message);
        void ShowError(std::wstring const& text);
        HWND OwnerWindow();

        /// The address being added, its settings' name and auth.
        std::wstring m_address;
        std::wstring m_providerName;
        std::string m_auth;
        /// The service whose page signs the address in - "microsoft",
        /// "google", "yahoo" - or empty; and the user's choice of an app
        /// password instead, where the service has those too.
        std::string m_signIn;
        bool m_usePassword{ false };
        /// The provider's instructions, for a password.
        std::wstring m_note;
        /// The server keeps sent mail in Sent itself (from the settings found).
        bool m_savesSent{ false };
        /// For a Microsoft account picked from this PC: its name, which the
        /// mailbox's address may differ from.
        std::wstring m_microsoftAccount;
        /// Set to give up a sign-in in the browser still waited for.
        std::shared_ptr<std::atomic<bool>> m_cancelBrowser;

        /// Begin came before the page was loaded: it goes on then.
        bool m_continueWhenLoaded{ false };

        int m_detectedToken{};
        int m_resultToken{};
        int m_problemsToken{};
        /// Added, its folders not listed yet: the window goes to its Inbox
        /// as it appears (and resets this page); a first sync that fails
        /// says why here.
        std::wstring m_waitingFor;
        void OnProblemsChanged();
    };
}

namespace winrt::Kabelpost::factory_implementation
{
    struct AddAccountPage : AddAccountPageT<AddAccountPage, implementation::AddAccountPage>
    {
    };
}
