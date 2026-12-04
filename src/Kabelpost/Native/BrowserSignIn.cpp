#include "pch.h"
#include "Native/BrowserSignIn.h"
#include "Json.h"
#include "Mime/Mime.h"
#include "Native/MicrosoftSignIn.h"
#include "Native/Net.h"
#include "Native/SignInClients.h"
#include "Trace.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <bcrypt.h>
#include <shellapi.h>
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "bcrypt.lib")

namespace Kabelpost::Native::BrowserSignIn
{
    namespace
    {
        constexpr int WaitSeconds = 600;

        /// Where a service signs in, and what Kabelpost asks it for: IMAP and
        /// SMTP, and the account's name (openid) to check it is the one meant.
        struct Service
        {
            wchar_t const* Name;
            wchar_t const* AuthorizeUrl;
            wchar_t const* TokenUrl;
            char const* Scopes;
            std::string ClientId;
            std::string ClientSecret;
            /// The loopback address the browser comes back to, as registered.
            char const* RedirectHost;
            /// More for the sign-in page's address.
            char const* Extra;
            /// The scopes asked again with each refresh.
            bool ScopesOnRefresh;
            /// What the token must allow for IMAP, as the service lists what
            /// it granted; empty when it does not list it.
            char const* MailScope;
            /// Asked for on the sign-in page besides Scopes, not when the code
            /// is turned into tokens: another service's (Microsoft Graph's
            /// calendar), which a token for the mail cannot be for too.
            char const* ConsentExtra;
            /// What a refresh asks for to read the calendar; empty when the
            /// mail's token reads it too (Google).
            char const* CalendarScopes;
            /// What the token must allow for the calendar, as listed granted.
            char const* CalendarScope;
        };

        std::optional<Service> Find(std::string const& service)
        {
            if (service == "microsoft")
                // "common": personal and work or school accounts alike - the
                // page tells them apart.
                return Service{ L"Microsoft",
                                L"https://login.microsoftonline.com/common/oauth2/v2.0/authorize",
                                L"https://login.microsoftonline.com/common/oauth2/v2.0/token",
                                "openid profile offline_access "
                                "https://outlook.office.com/IMAP.AccessAsUser.All "
                                "https://outlook.office.com/SMTP.Send",
                                Core::Json::ToUtf8(MicrosoftSignIn::ClientId), "", "localhost",
                                "&response_mode=query&prompt=select_account", true, "IMAP.AccessAsUser.All",
                                "https://graph.microsoft.com/Calendars.ReadWrite",
                                "offline_access https://graph.microsoft.com/Calendars.ReadWrite", "Calendars.ReadWrite" };
            if (service == "google")
                // mail.google.com is the one scope Gmail's IMAP and SMTP take;
                // the calendar comes with it: events to read, add, change and
                // delete, and the list of calendars, read only.
                // access_type=offline and consent: a refresh token each time.
                return Service{ L"Google",
                                L"https://accounts.google.com/o/oauth2/v2/auth",
                                L"https://oauth2.googleapis.com/token",
                                "openid email https://mail.google.com/ https://www.googleapis.com/auth/calendar.events "
                                "https://www.googleapis.com/auth/calendar.calendarlist.readonly",
                                SignInClients::GoogleClientId, SignInClients::GoogleClientSecret, "127.0.0.1",
                                "&access_type=offline&prompt=select_account%20consent", false,
                                "https://mail.google.com/", "", "", "https://www.googleapis.com/auth/calendar.events" };
            if (service == "yahoo")
                // Yahoo and AOL. Not yet tried against Yahoo: the redirect and
                // scopes are to be confirmed once Yahoo grants the Mail
                // permission (docs/yahoo-sign-in.md).
                return Service{ L"Yahoo",
                                L"https://api.login.yahoo.com/oauth2/request_auth",
                                L"https://api.login.yahoo.com/oauth2/get_token",
                                "openid email mail-w",
                                SignInClients::YahooClientId, SignInClients::YahooClientSecret, "localhost",
                                "", false, "", "", "", "" };
            return std::nullopt;
        }

        std::string Random(size_t bytes)
        {
            std::string data(bytes, '\0');
            if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(data.data()), static_cast<ULONG>(bytes),
                                BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
                throw std::runtime_error("no random numbers");
            return data;
        }

        std::string Sha256(std::string const& text)
        {
            std::string hash(32, '\0');
            if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, reinterpret_cast<PUCHAR>(const_cast<char*>(text.data())),
                           static_cast<ULONG>(text.size()), reinterpret_cast<PUCHAR>(hash.data()), 32) != 0)
                throw std::runtime_error("no SHA-256");
            return hash;
        }

        std::string Base64Url(std::string const& bytes)
        {
            auto text = Core::Mime::EncodeBase64(bytes);
            std::string out;
            for (char c : text)
            {
                if (c == '+') out += '-';
                else if (c == '/') out += '_';
                else if (c == '=' || c == '\r' || c == '\n') continue;
                else out += c;
            }
            return out;
        }

        std::string FromBase64Url(std::string_view text)
        {
            std::string s(text);
            for (auto& c : s)
            {
                if (c == '-') c = '+';
                else if (c == '_') c = '/';
            }
            while (s.size() % 4) s += '=';
            return Core::Mime::DecodeBase64(s);
        }

        std::string Encode(std::string_view text)
        {
            static constexpr char Hex[] = "0123456789ABCDEF";
            std::string out;
            for (unsigned char c : text)
            {
                if (isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~') out += static_cast<char>(c);
                else
                {
                    out += '%';
                    out += Hex[c >> 4];
                    out += Hex[c & 15];
                }
            }
            return out;
        }

        std::string Decode(std::string_view text)
        {
            std::string out;
            for (size_t i = 0; i < text.size(); ++i)
            {
                if (text[i] == '+') out += ' ';
                else if (text[i] == '%' && i + 2 < text.size() && isxdigit(static_cast<unsigned char>(text[i + 1])) &&
                         isxdigit(static_cast<unsigned char>(text[i + 2])))
                {
                    out += static_cast<char>(std::stoi(std::string(text.substr(i + 1, 2)), nullptr, 16));
                    i += 2;
                }
                else out += text[i];
            }
            return out;
        }

        /// A query string's parameters.
        std::map<std::string, std::string> ParseQuery(std::string_view query)
        {
            std::map<std::string, std::string> values;
            while (!query.empty())
            {
                auto amp = query.find('&');
                auto pair = query.substr(0, amp);
                auto eq = pair.find('=');
                if (eq != std::string_view::npos) values[Decode(pair.substr(0, eq))] = Decode(pair.substr(eq + 1));
                query = amp == std::string_view::npos ? std::string_view{} : query.substr(amp + 1);
            }
            return values;
        }

        std::wstring Text(Core::Json::Value const& object, wchar_t const* name)
        {
            auto value = object.Find(name);
            return value ? value->AsString().value_or(L"") : L"";
        }

        /// The client's part of a token request.
        std::string Client(Service const& service)
        {
            auto form = "client_id=" + Encode(service.ClientId);
            if (!service.ClientSecret.empty()) form += "&client_secret=" + Encode(service.ClientSecret);
            return form;
        }

        /// The token endpoint's answer: tokens, or why not.
        Tokens TokenRequest(Service const& service, std::string const& form, bool forMail = true)
        {
            Tokens tokens;
            auto server = std::wstring(service.Name) + L"'s sign-in server";
            auto response = Net::HttpsPostForm(service.TokenUrl, form);
            if (!response)
            {
                tokens.Error = server + L" did not answer";
                return tokens;
            }
            auto json = Core::Json::Parse(Core::Json::FromUtf8(response->Body));
            if (!json)
            {
                tokens.Error = server + L" answered " + std::to_wstring(response->Status);
                return tokens;
            }
            if (response->Status != 200)
            {
                auto description = Text(*json, L"error_description");
                tokens.Error = Text(*json, L"error") + (description.empty() ? L"" : L": " + description.substr(0, description.find(L"\r")));
                return tokens;
            }

            tokens.AccessToken = Core::Json::ToUtf8(Text(*json, L"access_token"));
            tokens.RefreshToken = Core::Json::ToUtf8(Text(*json, L"refresh_token"));
            auto expires = json->Find(L"expires_in");
            tokens.ExpiresAt = static_cast<long long>(time(nullptr)) +
                               static_cast<long long>(expires ? expires->AsNumber().value_or(3600) : 3600);

            // The account's name, from the ID token's claims. It came straight
            // from the service over TLS, so its signature need not be checked.
            auto id = Core::Json::ToUtf8(Text(*json, L"id_token"));
            auto first = id.find('.'), second = id.find('.', first + 1);
            if (first != std::string::npos && second != std::string::npos)
                if (auto claims = Core::Json::Parse(Core::Json::FromUtf8(FromBase64Url(std::string_view(id).substr(first + 1, second - first - 1)))))
                {
                    tokens.UserName = Text(*claims, L"preferred_username");
                    if (tokens.UserName.empty()) tokens.UserName = Text(*claims, L"email");
                }

            tokens.Ok = !tokens.AccessToken.empty();
            if (!tokens.Ok) tokens.Error = server + L" gave no token";

            // Google lets the user untick the mail on its page: the sign-in
            // works, the token does not open the mailbox.
            auto granted = Core::Json::ToUtf8(Text(*json, L"scope"));
            tokens.Granted = granted;
            // Google lets the calendar's boxes be left unticked too: signed in,
            // the calendar is refused (CalendarService says so on its page).
            if (tokens.Ok && forMail && *service.CalendarScope && !granted.empty() &&
                granted.find(service.CalendarScope) == std::string::npos && !*service.ConsentExtra)
                Trace::Log(L"sign-in: " + std::wstring(service.Name) + L" signed in without access to the calendar");
            if (tokens.Ok && forMail && *service.MailScope && !granted.empty() && granted.find(service.MailScope) == std::string::npos)
            {
                Trace::Log(L"sign-in: " + std::wstring(service.Name) + L" signed in without access to the mail");
                tokens.Ok = false;
                tokens.NoMailAccess = true;
                tokens.Error = std::wstring(service.Name) + L" did not give Kabelpost access to the mail";
                SecureZeroMemory(tokens.AccessToken.data(), tokens.AccessToken.size());
                SecureZeroMemory(tokens.RefreshToken.data(), tokens.RefreshToken.size());
                tokens.AccessToken.clear();
                tokens.RefreshToken.clear();
            }
            return tokens;
        }

        struct Socket
        {
            SOCKET Value{ INVALID_SOCKET };
            Socket() = default;
            explicit Socket(SOCKET s) : Value(s) {}
            Socket(Socket&& other) noexcept : Value(std::exchange(other.Value, INVALID_SOCKET)) {}
            Socket(Socket const&) = delete;
            ~Socket() { if (Value != INVALID_SOCKET) closesocket(Value); }
        };

        /// Listens on the loopback address - IPv4, and IPv6 on the same port
        /// when it can - for the browser to come back.
        struct Listener
        {
            std::vector<Socket> Sockets;
            unsigned short Port{ 0 };

            bool Open()
            {
                Socket v4{ socket(AF_INET, SOCK_STREAM, IPPROTO_TCP) };
                sockaddr_in a4{};
                a4.sin_family = AF_INET;
                a4.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                if (v4.Value == INVALID_SOCKET || bind(v4.Value, reinterpret_cast<sockaddr*>(&a4), sizeof(a4)) != 0 ||
                    listen(v4.Value, 4) != 0)
                    return false;
                int length = sizeof(a4);
                getsockname(v4.Value, reinterpret_cast<sockaddr*>(&a4), &length);
                Port = ntohs(a4.sin_port);
                Sockets.push_back(std::move(v4));

                Socket v6{ socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP) };
                sockaddr_in6 a6{};
                a6.sin6_family = AF_INET6;
                a6.sin6_addr = in6addr_loopback;
                a6.sin6_port = htons(Port);
                if (v6.Value != INVALID_SOCKET && bind(v6.Value, reinterpret_cast<sockaddr*>(&a6), sizeof(a6)) == 0 &&
                    listen(v6.Value, 4) == 0)
                    Sockets.push_back(std::move(v6));
                return true;
            }

            /// A connection, or nothing after timeoutMs.
            std::optional<Socket> Accept(int timeoutMs)
            {
                fd_set ready;
                FD_ZERO(&ready);
                for (auto const& s : Sockets) FD_SET(s.Value, &ready);
                timeval wait{ timeoutMs / 1000, (timeoutMs % 1000) * 1000 };
                if (select(0, &ready, nullptr, nullptr, &wait) <= 0) return std::nullopt;
                for (auto const& s : Sockets)
                    if (FD_ISSET(s.Value, &ready))
                    {
                        SOCKET c = accept(s.Value, nullptr, nullptr);
                        if (c != INVALID_SOCKET) return Socket{ c };
                    }
                return std::nullopt;
            }
        };

        /// The request line's target: "/?code=...&state=...".
        std::string ReadTarget(Socket const& client)
        {
            DWORD timeout = 5000;
            setsockopt(client.Value, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char const*>(&timeout), sizeof(timeout));
            std::string request;
            char buffer[2048];
            while (request.find("\r\n\r\n") == std::string::npos && request.size() < 16384)
            {
                int got = recv(client.Value, buffer, sizeof(buffer), 0);
                if (got <= 0) break;
                request.append(buffer, got);
            }
            if (request.rfind("GET ", 0) != 0) return {};
            auto end = request.find(' ', 4);
            return end == std::string::npos ? std::string{} : request.substr(4, end - 4);
        }

        void Answer(Socket const& client, int status, std::string const& html)
        {
            std::string response = "HTTP/1.1 " + std::to_string(status) + (status == 200 ? " OK" : " Not Found") +
                                   "\r\nContent-Type: text/html; charset=utf-8\r\nCache-Control: no-store\r\n"
                                   "Connection: close\r\nContent-Length: " + std::to_string(html.size()) + "\r\n\r\n" + html;
            send(client.Value, response.data(), static_cast<int>(response.size()), 0);
            shutdown(client.Value, SD_SEND);
        }
    }

    bool Available(std::string const& service)
    {
        auto found = Find(service);
        return found && !found->ClientId.empty();
    }

    std::wstring ServiceName(std::string const& service)
    {
        auto found = Find(service);
        return found ? found->Name : Core::Json::FromUtf8(service);
    }

    Tokens SignIn(std::string const& serviceName, std::wstring const& loginHint, std::string const& donePage,
                  std::atomic<bool> const& cancel)
    {
        Tokens tokens;
        auto service = Find(serviceName);
        if (!service || service->ClientId.empty())
        {
            tokens.Error = L"Kabelpost cannot sign in to " + ServiceName(serviceName) + L" yet";
            return tokens;
        }
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
        {
            tokens.Error = L"Windows networking is not available";
            return tokens;
        }
        struct Cleanup { ~Cleanup() { WSACleanup(); } } cleanup;

        Listener listener;
        if (!listener.Open())
        {
            tokens.Error = L"Kabelpost could not listen on this PC's loopback address";
            return tokens;
        }

        auto verifier = Base64Url(Random(32));
        auto state = Base64Url(Random(16));
        auto redirect = std::string("http://") + service->RedirectHost + ":" + std::to_string(listener.Port);
        std::string url = Core::Json::ToUtf8(service->AuthorizeUrl) + "?client_id=" + Encode(service->ClientId) +
                          "&response_type=code&redirect_uri=" + Encode(redirect) +
                          "&scope=" + Encode(std::string(service->Scopes) + (*service->ConsentExtra ? " " : "") +
                                             service->ConsentExtra) +
                          "&state=" + state +
                          "&code_challenge=" + Base64Url(Sha256(verifier)) + "&code_challenge_method=S256" +
                          service->Extra;
        if (!loginHint.empty()) url += "&login_hint=" + Encode(Core::Json::ToUtf8(loginHint));

        auto opened = ShellExecuteW(nullptr, L"open", Core::Json::FromUtf8(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(opened) <= 32)
        {
            tokens.Error = L"Windows could not open the browser";
            return tokens;
        }

        auto deadline = GetTickCount64() + WaitSeconds * 1000ull;
        while (!cancel.load() && GetTickCount64() < deadline)
        {
            auto client = listener.Accept(500);
            if (!client) continue;

            auto target = ReadTarget(*client);
            auto question = target.find('?');
            auto query = ParseQuery(question == std::string::npos ? std::string_view{} : std::string_view(target).substr(question + 1));
            if (query.count("state") == 0 || query["state"] != state)
            {
                // Not the answer - the browser asking for an icon, say.
                Answer(*client, 404, "");
                continue;
            }
            Answer(*client, 200, donePage);

            if (query.count("error"))
            {
                auto description = query.count("error_description") ? query["error_description"] : query["error"];
                tokens.Error = Core::Json::FromUtf8(description);
                return tokens;
            }
            auto code = query["code"];
            if (code.empty())
            {
                tokens.Error = std::wstring(service->Name) + L" sent no sign-in code back";
                return tokens;
            }

            auto result = TokenRequest(*service, Client(*service) + "&grant_type=authorization_code&code=" + Encode(code) +
                                                     "&redirect_uri=" + Encode(redirect) + "&code_verifier=" + verifier +
                                                     "&scope=" + Encode(service->Scopes));
            SecureZeroMemory(code.data(), code.size());
            SecureZeroMemory(verifier.data(), verifier.size());
            return result;
        }

        tokens.Error = cancel.load() ? L"cancelled" : L"the sign-in in the browser was not finished";
        return tokens;
    }

    Tokens Refresh(std::string const& serviceName, std::string const& refreshToken)
    {
        auto service = Find(serviceName);
        if (!service || service->ClientId.empty())
        {
            Tokens tokens;
            tokens.Error = L"Kabelpost cannot sign in to " + ServiceName(serviceName) + L" yet";
            return tokens;
        }
        auto form = Client(*service) + "&grant_type=refresh_token&refresh_token=" + Encode(refreshToken);
        if (service->ScopesOnRefresh) form += "&scope=" + Encode(service->Scopes);
        return TokenRequest(*service, form);
    }

    Tokens RefreshCalendar(std::string const& serviceName, std::string const& refreshToken)
    {
        Tokens tokens;
        auto service = Find(serviceName);
        if (!service || service->ClientId.empty() || !*service->CalendarScope)
        {
            tokens.Error = L"Kabelpost cannot read " + ServiceName(serviceName) + L" calendars";
            return tokens;
        }
        auto form = Client(*service) + "&grant_type=refresh_token&refresh_token=" + Encode(refreshToken);
        if (*service->CalendarScopes) form += "&scope=" + Encode(service->CalendarScopes);
        tokens = TokenRequest(*service, form, false);
        // Whether the calendar was given is the calendar's to say: the scopes
        // a refresh lists are not always all those granted, and a token
        // without it is refused there (CalendarService: "access").
        // Microsoft says so in its error.
        if (!tokens.Ok && (tokens.Error.find(L"consent_required") != std::wstring::npos ||
                           tokens.Error.find(L"AADSTS65001") != std::wstring::npos ||
                           tokens.Error.find(L"invalid_grant") != std::wstring::npos ||
                           tokens.Error.find(L"invalid_scope") != std::wstring::npos))
            tokens.NoCalendarAccess = true;
        return tokens;
    }
}
