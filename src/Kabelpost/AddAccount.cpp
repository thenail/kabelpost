#include "pch.h"
#include "AddAccount.h"
#include "CommandLine.h"
#include "Json.h"
#include "Link.h"
#include "Mail/AccountSetup.h"
#include "Mail/ImapConnection.h"
#include "Native/Credentials.h"
#include "Native/BrowserSignIn.h"
#include "Native/MicrosoftSignIn.h"
#include "Providers/Providers.h"
#include "Store/MailStore.h"
#include "Trace.h"

#include <wincred.h>
#pragma comment(lib, "credui.lib")

namespace Kabelpost::AddAccount
{
    namespace
    {
        /// Output to the console when started from one; otherwise failures
        /// in a message box, since the UI started this.
        class Output
        {
        public:
            Output()
            {
                if (AttachConsole(ATTACH_PARENT_PROCESS))
                    m_console = GetStdHandle(STD_OUTPUT_HANDLE);
            }

            void Line(std::wstring const& text)
            {
                Trace::Log(L"add-account: " + text);
                if (!m_console || m_console == INVALID_HANDLE_VALUE) return;
                auto utf8 = Core::Json::ToUtf8(text + L"\r\n");
                DWORD written = 0;
                WriteFile(m_console, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
            }

            void Fail(HWND owner, std::wstring const& text)
            {
                Line(L"FAILED: " + text);
                if (!m_console)
                    MessageBoxW(owner, text.c_str(), L"Kabelpost", MB_OK | MB_ICONWARNING);
            }

        private:
            HANDLE m_console{};
        };

        struct Prompted
        {
            std::wstring UserName;
            std::wstring Password;
            bool Cancelled{ false };
        };

        /// Windows' own credential window, with the address filled in.
        Prompted AskForPassword(HWND owner, std::wstring const& address, std::wstring const& message)
        {
            Prompted result;

            DWORD packedSize = 0;
            CredPackAuthenticationBufferW(0, const_cast<wchar_t*>(address.c_str()), const_cast<wchar_t*>(L""), nullptr,
                                          &packedSize);
            std::vector<BYTE> packed(packedSize);
            CredPackAuthenticationBufferW(0, const_cast<wchar_t*>(address.c_str()), const_cast<wchar_t*>(L""),
                                          packed.data(), &packedSize);

            CREDUI_INFOW info{ sizeof(info) };
            info.hwndParent = owner;
            info.pszCaptionText = L"Kabelpost";
            info.pszMessageText = message.c_str();

            ULONG package = 0;
            void* out = nullptr;
            ULONG outSize = 0;
            BOOL save = FALSE;
            DWORD rc = CredUIPromptForWindowsCredentialsW(&info, 0, &package, packed.data(), packedSize, &out, &outSize,
                                                          &save, CREDUIWIN_GENERIC);
            if (rc != ERROR_SUCCESS)
            {
                result.Cancelled = true;
                return result;
            }

            wchar_t user[CREDUI_MAX_USERNAME_LENGTH + 1]{};
            wchar_t domain[CREDUI_MAX_DOMAIN_TARGET_LENGTH + 1]{};
            wchar_t password[CREDUI_MAX_PASSWORD_LENGTH + 1]{};
            DWORD userLength = static_cast<DWORD>(std::size(user));
            DWORD domainLength = static_cast<DWORD>(std::size(domain));
            DWORD passwordLength = static_cast<DWORD>(std::size(password));
            if (CredUnPackAuthenticationBufferW(0, out, outSize, user, &userLength, domain, &domainLength, password,
                                                &passwordLength))
            {
                result.UserName = user;
                result.Password = password;
            }
            SecureZeroMemory(out, outSize);
            CoTaskMemFree(out);
            SecureZeroMemory(password, sizeof(password));
            return result;
        }

        void TellRunningHost()
        {
            if (HWND host = FindWindowExW(HWND_MESSAGE, nullptr, Link::HostClass, nullptr))
            {
                Link::Endpoint sender(L"Kabelpost.AccountAdder", nullptr);
                sender.Send(host, Link::Make(Link::Type::AccountsChanged));
            }
        }

        struct Job
        {
            std::wstring Address;
            HWND Owner{};
            Output* Out{};
            int ExitCode{ 1 };
        };

        winrt::fire_and_forget Add(Job* job)
        {
            auto& out = *job->Out;
            auto& address = job->Address;

            try
            {
                // Where the mail is: the built-in table, or --imap=host:port[:starttls].
                Core::Store::AccountRecord account;
                account.Address = address;
                account.UserName = Core::Json::ToUtf8(address);

                if (auto imap = CommandLine::Value(L"--imap"))
                {
                    auto spec = Core::Json::ToUtf8(*imap);
                    auto first = spec.find(':');
                    auto second = first == std::string::npos ? first : spec.find(':', first + 1);
                    account.ImapHost = spec.substr(0, first);
                    account.ImapPort = first == std::string::npos ? 993 : std::atoi(spec.c_str() + first + 1);
                    account.ImapSecurity = second != std::string::npos && spec.substr(second + 1) == "starttls" ? "starttls" : "tls";
                }
                else if (auto provider = Core::Providers::Find(address))
                {
                    out.Line(L"Provider: " + provider->Name);
                    account.ImapHost = provider->ImapHost;
                    account.ImapPort = provider->ImapPort;
                    account.ImapSecurity = provider->ImapSecurity;
                    account.Auth = provider->Auth == "microsoft"                         ? "microsoft"
                                   : Native::BrowserSignIn::Available(provider->SignIn) ? provider->SignIn
                                                                                        : "password";
                    if (!provider->Note.empty()) out.Line(L"Note: " + provider->Note);
                }
                else
                {
                    out.Fail(job->Owner, L"Kabelpost does not know the settings for " + Core::Providers::DomainOf(address) +
                                         L" yet. Start it with --imap=host:port to give them.");
                    PostQuitMessage(0);
                    co_return;
                }

                std::string secret;
                std::wstring password;
                std::wstring signedInAs;
                std::string refreshToken;
                if (Core::Providers::IsSignIn(account.Auth))
                {
                    // The service's page in the browser: for Microsoft, any
                    // account, not only the ones Windows has.
                    // Waited for right here: this command-line tool has no
                    // window of its own to keep answering meanwhile.
                    out.Line(L"Sign in to " + address + L" in the browser that opens...");
                    std::atomic<bool> cancel{ false };
                    auto service = Native::BrowserSignIn::ServiceName(account.Auth);
                    auto tokens = Native::BrowserSignIn::SignIn(
                        account.Auth, address, "<!doctype html><meta charset=\"utf-8\"><p>Kabelpost: signed in. This tab can be closed.</p>",
                        cancel);
                    if (!tokens.Ok)
                    {
                        out.Fail(job->Owner, service + L" sign-in did not complete: " + tokens.Error);
                        PostQuitMessage(0);
                        co_return;
                    }
                    signedInAs = tokens.UserName.empty() ? address : tokens.UserName;
                    out.Line(L"Signed in to " + service + L" as " + signedInAs);
                    secret = std::move(tokens.AccessToken);
                    refreshToken = std::move(tokens.RefreshToken);
                }
                else
                {
                    auto prompted = AskForPassword(job->Owner, address,
                                                   L"The password for " + address +
                                                       L". Gmail, iCloud, Yahoo and Fastmail need an app password.");
                    if (prompted.Cancelled || prompted.Password.empty())
                    {
                        out.Line(L"Cancelled");
                        job->ExitCode = 2;
                        PostQuitMessage(0);
                        co_return;
                    }
                    password = prompted.Password;
                    secret = Core::Json::ToUtf8(password);
                }

                // Tried before it is kept.
                out.Line(L"Connecting to " + Core::Json::FromUtf8(account.ImapHost) + L"...");
                if (Core::Providers::IsSignIn(account.Auth))
                {
                    // The account signed in names the IMAP user; its mailbox
                    // must be the address's own.
                    account.UserName = Core::Json::ToUtf8(signedInAs);
                    Mail::AccountSetup::CheckOwnMailbox(account, secret);
                }
                auto connection = Mail::Connect(account, secret);
                auto folders = connection.Session->ListFolders();
                connection.Session->Logout();
                out.Line(L"Signed in; " + std::to_wstring(folders.size()) + L" folders");

                bool kept = account.Auth == "password"
                                ? Native::Credentials::Save(Native::Credentials::ImapTarget(address), address, secret)
                                : Native::Credentials::Save(Native::Credentials::SignInTarget(account.Auth, address), signedInAs,
                                                            refreshToken);
                SecureZeroMemory(refreshToken.data(), refreshToken.size());
                if (!kept)
                {
                    out.Fail(job->Owner, L"Windows would not store the sign-in");
                    PostQuitMessage(0);
                    co_return;
                }
                SecureZeroMemory(secret.data(), secret.size());
                SecureZeroMemory(password.data(), password.size() * sizeof(wchar_t));

                Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
                store.SaveAccount(account);
                TellRunningHost();
                out.Line(L"OK: " + address + L" added");
                job->ExitCode = 0;
            }
            catch (Mail::AccountSetup::WrongAccount const& e)
            {
                out.Fail(job->Owner, e.Message);
            }
            catch (Core::TransportError const& e)
            {
                out.Fail(job->Owner, L"Could not reach the mail server: " + e.Message);
            }
            catch (Core::Imap::ImapError const& e)
            {
                out.Fail(job->Owner, e.AuthenticationFailed ? L"The server did not accept the password: " + e.Message
                                                            : L"The server refused: " + e.Message);
            }
            catch (Core::Store::StoreError const& e)
            {
                out.Fail(job->Owner, e.Message);
            }
            catch (winrt::hresult_error const& e)
            {
                out.Fail(job->Owner, std::wstring(e.message()));
            }

            PostQuitMessage(0);
        }
    }

    int Run(std::wstring const& address)
    {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        Output out;

        if (address.find(L'@') == std::wstring::npos)
        {
            out.Fail(nullptr, L"Give an email address: --add-account=you@example.com");
            return 1;
        }

        // Windows' sign-in and credential windows need a window of ours.
        HWND owner = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"Kabelpost", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                                     GetModuleHandleW(nullptr), nullptr);

        Job job{ address, owner, &out };
        Add(&job);

        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        DestroyWindow(owner);
        return job.ExitCode;
    }
}
