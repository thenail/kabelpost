#include "pch.h"
#include "AddAccountPage.xaml.h"
#if __has_include("AddAccountPage.g.cpp")
#include "AddAccountPage.g.cpp"
#endif
#include "Controls/SettingsCard.h"
#include "Native/BrowserSignIn.h"
#include "Native/MicrosoftSignIn.h"
#include "Providers/Providers.h"
#include "Services.h"
#include "Strings.h"
#include "Trace.h"

#include <winrt/Microsoft.UI.Content.h>

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
namespace Json = ::Kabelpost::Core::Json;
using ::Kabelpost::Services;
namespace Strings = ::Kabelpost::Strings;

namespace winrt::Kabelpost::implementation
{
    namespace
    {
        std::wstring Text(Json::Value const& object, wchar_t const* name)
        {
            auto value = object.Find(name);
            return value ? value->AsString().value_or(L"") : L"";
        }

        std::wstring Trimmed(hstring const& text)
        {
            std::wstring s{ text };
            while (!s.empty() && iswspace(s.back())) s.pop_back();
            while (!s.empty() && iswspace(s.front())) s.erase(0, 1);
            return s;
        }

        bool LooksLikeAddress(std::wstring const& address)
        {
            auto at = address.find(L'@');
            return at != std::wstring::npos && at > 0 && address.find(L'.', at) != std::wstring::npos &&
                   address.back() != L'.' && address.find(L' ') == std::wstring::npos;
        }
    }

    AddAccountPage::AddAccountPage()
    {
        InitializeComponent();

        ImapSecurity().Items().Append(box_value(L"SSL/TLS"));
        ImapSecurity().Items().Append(box_value(L"STARTTLS"));
        SmtpSecurity().Items().Append(box_value(L"SSL/TLS"));
        SmtpSecurity().Items().Append(box_value(L"STARTTLS"));

        ContinueButton().Click([this](auto&&, auto&&) { Continue(); });
        Address().KeyDown([this](auto&&, Input::KeyRoutedEventArgs const& e)
        {
            if (e.Key() == Windows::System::VirtualKey::Enter) Continue();
        });
        BackStep().Click([this](auto&&, auto&&) { Reset(); });
        BrowserCancel().Click([this](auto&&, auto&&)
        {
            CancelBrowser();
            Show(Step::Form);
        });
        SignInButton().Click([this](auto&&, auto&&) { SignIn(); });
        AuthSwitch().Click([this](auto&&, auto&&)
        {
            m_usePassword = !m_usePassword;
            ErrorBar().IsOpen(false);
            UpdateAuth();
        });
        Password().KeyDown([this](auto&&, Input::KeyRoutedEventArgs const& e)
        {
            if (e.Key() == Windows::System::VirtualKey::Enter) SignIn();
        });

        // Answers from the host - only while the page is on screen.
        Loaded([this](auto&&, auto&&)
        {
            auto& services = Services::Get();
            m_detectedToken = services.SettingsDetected.Add([this](Json::Value const& m) { OnSettingsDetected(m); });
            m_resultToken = services.AccountResult.Add([this](Json::Value const& m) { OnAccountResult(m); });
            m_problemsToken = services.ProblemsChanged.Add([this] { OnProblemsChanged(); });
            if (StartStep().Visibility() == Visibility::Visible) BuildWindowsAccounts();
            // Begun before the page was there to hear the answer.
            if (std::exchange(m_continueWhenLoaded, false)) Continue();
        });
        Unloaded([this](auto&&, auto&&)
        {
            auto& services = Services::Get();
            services.SettingsDetected.Remove(m_detectedToken);
            services.AccountResult.Remove(m_resultToken);
            services.ProblemsChanged.Remove(m_problemsToken);
            CancelBrowser();
        });

        Reset();
    }

    void AddAccountPage::Reset()
    {
        CancelBrowser();
        m_continueWhenLoaded = false;
        m_waitingFor.clear();
        m_address.clear();
        m_microsoftAccount.clear();
        m_auth.clear();
        Address().Text(L"");
        Password().Password(L"");
        StartError().IsOpen(false);
        ErrorBar().IsOpen(false);
        Show(Step::Start);
        BuildWindowsAccounts();
    }

    void AddAccountPage::Begin(hstring const& address)
    {
        Reset();
        Address().Text(address);
        if (IsLoaded()) Continue();
        else m_continueWhenLoaded = true;
    }

    void AddAccountPage::Show(Step step)
    {
        auto show = [](bool v) { return v ? Visibility::Visible : Visibility::Collapsed; };
        StartStep().Visibility(show(step == Step::Start));
        BusyStep().Visibility(show(step == Step::Busy));
        FormStep().Visibility(show(step == Step::Form));
        BusyRing().IsActive(step == Step::Busy);
        BrowserCancel().Visibility(Visibility::Collapsed);
    }

    HWND AddAccountPage::OwnerWindow()
    {
        if (auto root = XamlRoot())
            return Microsoft::UI::GetWindowFromWindowId(root.ContentIslandEnvironment().AppWindowId());
        return nullptr;
    }

    fire_and_forget AddAccountPage::BuildWindowsAccounts()
    {
        auto strong = get_strong();
        std::vector<std::wstring> names;
        co_await ::Kabelpost::Native::MicrosoftSignIn::AccountsOnThisPcAsync(names);

        // The Microsoft accounts on this PC not already in Kabelpost - by
        // address, or by the account name a mailbox signs in with.
        std::vector<std::wstring> known;
        for (auto const& identity : Services::Get().Mail.Identities) known.push_back(identity.Address);
        if (auto store = Services::Get().Store())
        {
            try
            {
                for (auto const& account : store->Accounts()) known.push_back(Json::FromUtf8(account.UserName));
            }
            catch (::Kabelpost::Core::Store::StoreError const&)
            {
            }
        }

        WindowsAccounts().Children().Clear();
        for (auto const& name : names)
        {
            bool added = std::any_of(known.begin(), known.end(),
                                     [&](auto const& k) { return _wcsicmp(k.c_str(), name.c_str()) == 0; });
            if (added) continue;

            auto card = make<SettingsCard>();
            card.Header(name);
            card.Description(Strings::Get(L"WindowsAccountDescription"));
            card.Glyph(L"");
            Button add;
            add.Content(box_value(Strings::Get(L"AddThisAccount")));
            add.Click([this, name](auto&&, auto&&) { StartMicrosoft(name); });
            Automation::AutomationProperties::SetName(add, hstring{ Strings::Get(L"AddThisAccount") + L" " + name });
            card.Content(add);
            WindowsAccounts().Children().Append(card);
        }
        WindowsAccountsSection().Visibility(WindowsAccounts().Children().Size() ? Visibility::Visible : Visibility::Collapsed);
    }

    void AddAccountPage::Continue()
    {
        auto address = Trimmed(Address().Text());
        if (!LooksLikeAddress(address))
        {
            StartError().Message(Strings::Get(L"InvalidAddress"));
            StartError().IsOpen(true);
            return;
        }
        for (auto const& identity : Services::Get().Mail.Identities)
        {
            if (_wcsicmp(identity.Address.c_str(), address.c_str()) == 0)
            {
                StartError().Message(Strings::Format(L"AlreadyAdded", { address }));
                StartError().IsOpen(true);
                return;
            }
        }

        StartError().IsOpen(false);
        m_address = address;
        m_microsoftAccount.clear();
        BusyText().Text(Strings::Format(L"LookingUp", { ::Kabelpost::Core::Providers::DomainOf(address) }));
        Show(Step::Busy);
        if (auto& detect = Services::Get().DetectSettings) detect(address);
    }

    void AddAccountPage::StartMicrosoft(std::wstring const& accountName)
    {
        // A Microsoft account is an Outlook.com mailbox, whatever its name.
        auto outlook = ::Kabelpost::Core::Providers::Find(L"someone@outlook.com");
        if (!outlook) return;
        m_address = accountName;
        m_microsoftAccount = accountName;

        auto settings = Json::Value::MakeObject();
        settings.Set(L"name", outlook->Name);
        settings.Set(L"imapHost", Json::FromUtf8(outlook->ImapHost));
        settings.Set(L"imapPort", outlook->ImapPort);
        settings.Set(L"imapSecurity", Json::FromUtf8(outlook->ImapSecurity));
        settings.Set(L"userName", accountName);
        settings.Set(L"auth", L"microsoft");
        settings.Set(L"smtpHost", Json::FromUtf8(outlook->SmtpHost));
        settings.Set(L"smtpPort", outlook->SmtpPort);
        settings.Set(L"smtpSecurity", Json::FromUtf8(outlook->SmtpSecurity));
        settings.Set(L"savesSent", outlook->SavesSent);
        ShowForm(settings, "windows");
    }

    void AddAccountPage::OnSettingsDetected(Json::Value const& message)
    {
        if (Text(message, L"address") != m_address || BusyStep().Visibility() != Visibility::Visible) return;
        auto settings = message.Find(L"settings");
        if (!settings) return;
        ShowForm(*settings, Json::ToUtf8(Text(message, L"source")));
    }

    void AddAccountPage::ShowForm(Json::Value const& settings, std::string const& source)
    {
        m_providerName = Text(settings, L"name");
        m_auth = Json::ToUtf8(Text(settings, L"auth"));
        auto domain = ::Kabelpost::Core::Providers::DomainOf(m_address);
        auto who = m_providerName.empty() ? domain : m_providerName;

        FormAddress().Text(m_address);
        std::wstring sourceText = source == "table"      ? Strings::Format(L"SourceTable", { who })
                                : source == "mx"         ? Strings::Format(L"SourceMx", { who })
                                : source == "autoconfig" ? Strings::Format(L"SourceAutoconfig", { who })
                                : source == "ispdb"      ? Strings::Get(L"SourceIspdb")
                                : source == "dns"        ? Strings::Get(L"SourceDns")
                                : source == "windows"    ? Strings::Get(L"SourceWindows")
                                                         : Strings::Format(L"SourceGuess", { domain });
        FormSource().Text(sourceText);

        // The provider's own instructions - an app password to make, IMAP to
        // switch on - or a warning when it signs in in a way Kabelpost can't.
        m_note = Text(settings, L"note");
        if (m_auth == "oauth") m_note = Strings::Get(L"OAuthUnsupported");
        // A Microsoft account signs in on Microsoft's page, or Windows'; Gmail
        // and Yahoo on theirs when Kabelpost can, an app password otherwise.
        m_signIn = m_auth == "microsoft" ? "microsoft" : Json::ToUtf8(Text(settings, L"signIn"));
        m_usePassword = false;
        ErrorBar().IsOpen(false);

        // An account picked from this PC may be named by another address
        // than its mailbox's: the address shown can be changed.
        DisplayAddressCard().Visibility(!m_microsoftAccount.empty() ? Visibility::Visible : Visibility::Collapsed);
        DisplayAddress().Text(m_address);

        ImapHost().Text(Text(settings, L"imapHost"));
        auto port = settings.Find(L"imapPort");
        ImapPort().Value(port ? port->AsInt().value_or(993) : 993);
        ImapSecurity().SelectedIndex(Text(settings, L"imapSecurity") == L"starttls" ? 1 : 0);
        SmtpHost().Text(Text(settings, L"smtpHost"));
        auto smtpPort = settings.Find(L"smtpPort");
        SmtpPort().Value(smtpPort ? smtpPort->AsInt().value_or(465) : 465);
        SmtpSecurity().SelectedIndex(Text(settings, L"smtpSecurity") == L"starttls" ? 1 : 0);
        auto saves = settings.Find(L"savesSent");
        m_savesSent = saves && saves->AsBool().value_or(false);
        auto user = Text(settings, L"userName");
        UserName().Text(user.empty() ? m_address : user);
        ManualExpander().IsExpanded(source == "guess");

        Password().Password(L"");
        UpdateAuth();
        Show(Step::Form);
        if (!InBrowser()) Password().Focus(FocusState::Programmatic);
    }

    void AddAccountPage::UpdateAuth()
    {
        bool browser = InBrowser();
        auto service = ::Kabelpost::Native::BrowserSignIn::ServiceName(m_signIn);
        auto signInWith = Strings::Format(L"SignInWith", { service });

        NoteBar().Message(m_note);
        NoteBar().Severity(m_auth == "oauth" ? InfoBarSeverity::Warning : InfoBarSeverity::Informational);
        NoteBar().IsOpen(!browser && !m_note.empty());

        PasswordCard().Visibility(browser ? Visibility::Collapsed : Visibility::Visible);
        PasswordCard().Header(Strings::Get(m_auth == "app-password" ? L"AppPasswordHeader" : L"PasswordHeader"));
        SignInText().Visibility(browser ? Visibility::Visible : Visibility::Collapsed);
        SignInText().Text(Strings::Format(L"SignInCardDescription", { service }));

        // Outlook.com has no app passwords any more; Gmail and Yahoo have.
        bool both = !m_signIn.empty() && m_signIn != "microsoft";
        AuthSwitch().Visibility(both ? Visibility::Visible : Visibility::Collapsed);
        AuthSwitch().Content(box_value(browser ? Strings::Get(L"UseAppPassword") : signInWith));

        // The service's page knows its servers.
        ManualExpander().Visibility(browser ? Visibility::Collapsed : Visibility::Visible);
        SignInButton().Content(box_value(browser ? signInWith : Strings::Get(L"SignIn")));
    }

    fire_and_forget AddAccountPage::SignIn()
    {
        auto strong = get_strong();
        if (FormStep().Visibility() != Visibility::Visible) co_return;
        ErrorBar().IsOpen(false);

        auto address = m_microsoftAccount.empty() ? m_address : Trimmed(DisplayAddress().Text());
        if (!LooksLikeAddress(address))
        {
            ShowError(Strings::Get(L"InvalidAddress"));
            co_return;
        }

        auto account = Json::Value::MakeObject();
        account.Set(L"address", address);
        account.Set(L"imapHost", Trimmed(ImapHost().Text()));
        account.Set(L"imapPort", static_cast<int>(ImapPort().Value()));
        account.Set(L"imapSecurity", ImapSecurity().SelectedIndex() == 1 ? L"starttls" : L"tls");
        account.Set(L"userName", Trimmed(UserName().Text()));
        account.Set(L"smtpHost", Trimmed(SmtpHost().Text()));
        account.Set(L"smtpPort", static_cast<int>(SmtpPort().Value()));
        account.Set(L"smtpSecurity", SmtpSecurity().SelectedIndex() == 1 ? L"starttls" : L"tls");
        account.Set(L"savesSent", m_savesSent);
        std::wstring password;

        if (InBrowser() && m_microsoftAccount.empty())
        {
            // A typed address: the service's own page in the browser, where
            // any account signs in - for Microsoft, not only the ones Windows
            // has.
            auto service = m_signIn;
            account.Set(L"auth", Json::FromUtf8(service));
            m_address = address;
            BusyText().Text(Strings::Format(L"BrowserSignIn", { address, ::Kabelpost::Native::BrowserSignIn::ServiceName(service) }));
            Show(Step::Busy);
            BrowserCancel().Visibility(Visibility::Visible);

            auto cancel = std::make_shared<std::atomic<bool>>(false);
            m_cancelBrowser = cancel;
            std::string done = "<!doctype html><html><head><meta charset=\"utf-8\"><title>Kabelpost</title></head>"
                               "<body style=\"font-family:'Segoe UI',sans-serif;margin:48px;color:#1b1b1b\"><p>" +
                               Json::ToUtf8(Strings::Get(L"BrowserSignedIn")) + "</p></body></html>";
            std::thread([weak = get_weak(), dispatcher = DispatcherQueue(), cancel, done, address, account, service]() mutable
            {
                auto tokens = ::Kabelpost::Native::BrowserSignIn::SignIn(service, address, done, *cancel);
                dispatcher.TryEnqueue([weak, cancel, tokens = std::move(tokens), account = std::move(account), service]() mutable
                {
                    auto self = weak.get();
                    if (!self || cancel->load()) return;
                    self->m_cancelBrowser.reset();
                    if (!tokens.Ok)
                    {
                        self->Show(Step::Form);
                        self->ShowError(tokens.NoMailAccess
                                            ? Strings::Format(L"SignInNoMailAccess",
                                                              { ::Kabelpost::Native::BrowserSignIn::ServiceName(service) })
                                            : Strings::Format(L"CouldNotConnect", { tokens.Error }));
                        return;
                    }
                    // The account signed in; Kabelpost checks it is the address's.
                    if (!tokens.UserName.empty()) account.Set(L"userName", tokens.UserName);
                    self->Finish(account, Json::FromUtf8(tokens.RefreshToken));
                    SecureZeroMemory(tokens.RefreshToken.data(), tokens.RefreshToken.size());
                });
            }).detach();
            co_return;
        }
        else if (m_auth == "microsoft")
        {
            // An account picked from this PC: Windows signs it in - its own
            // window, once, for consent. The name the token comes back for is
            // the one IMAP signs in with.
            namespace SignIn = ::Kabelpost::Native::MicrosoftSignIn;
            SignIn::TokenResult token;
            co_await SignIn::GetMailTokenAsync(SignIn::Authority::Consumers, OwnerWindow(), token, m_microsoftAccount);
            if (!token.Ok)
            {
                ShowError(Strings::Format(L"CouldNotConnect", { token.Error }));
                co_return;
            }
            account.Set(L"auth", L"microsoft");
            account.Set(L"userName", token.UserName);
        }
        else
        {
            password = std::wstring(Password().Password());
            if (password.empty())
            {
                ShowError(Strings::Get(L"PasswordMissing"));
                co_return;
            }
            account.Set(L"auth", L"password");
        }

        m_address = address;
        Finish(account, password);
    }

    void AddAccountPage::Finish(Json::Value const& account, std::wstring const& password)
    {
        // The host tries it, and keeps it only if it works.
        BusyText().Text(Strings::Format(L"SigningIn", { m_address }));
        Show(Step::Busy);
        if (auto& add = Services::Get().AddAccount) add(account, password);
    }

    void AddAccountPage::CancelBrowser()
    {
        if (m_cancelBrowser) m_cancelBrowser->store(true);
        m_cancelBrowser.reset();
    }

    void AddAccountPage::OnAccountResult(Json::Value const& message)
    {
        if (Text(message, L"address") != m_address) return;
        auto ok = message.Find(L"ok");
        if (ok && ok->AsBool().value_or(false))
        {
            // Added: its folders are being listed. The window goes to its
            // Inbox as it appears; until then, that is what is said here -
            // not the empty page, as if nothing had happened.
            m_waitingFor = m_address;
            BusyText().Text(Strings::Get(L"LoadingFolders"));
            Show(Step::Busy);
            return;
        }
        auto auth = message.Find(L"authFailed");
        auto error = Text(message, L"error");
        Show(Step::Form);
        ShowError(Strings::Format(auth && auth->AsBool().value_or(false) ? L"PasswordRejected" : L"CouldNotConnect", { error }));
    }

    void AddAccountPage::OnProblemsChanged()
    {
        // Its first sync failed: no Inbox is coming. Why, and the page to
        // start again from; its card in Settings says the same.
        if (m_waitingFor.empty()) return;
        auto const& problems = Services::Get().Problems;
        auto problem = problems.find(m_waitingFor);
        if (problem == problems.end()) return;
        auto text = problem->second.Text;
        Reset();
        StartError().Message(text);
        StartError().IsOpen(true);
    }

    void AddAccountPage::ShowError(std::wstring const& text)
    {
        ErrorBar().Message(text);
        ErrorBar().IsOpen(true);
    }
}
