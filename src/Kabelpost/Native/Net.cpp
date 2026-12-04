#include "pch.h"
#include "Native/Net.h"
#include "Native/Shell.h"

#include <winhttp.h>
#include <windns.h>
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "dnsapi.lib")

namespace Kabelpost::Native::Net
{
    namespace
    {
        /// Closes a WinHTTP handle when it goes out of scope.
        struct Handle
        {
            HINTERNET Value{};
            ~Handle() { if (Value) WinHttpCloseHandle(Value); }
            operator HINTERNET() const { return Value; }
        };
    }

    std::optional<std::string> HttpsGet(std::wstring const& url, int timeoutMs)
    {
        auto response = Https(L"GET", url, {}, timeoutMs);
        if (!response || response->Status != 200) return std::nullopt;
        return std::move(response->Body);
    }

    std::optional<Response> HttpsPostForm(std::wstring const& url, std::string const& form, int timeoutMs)
    {
        return Https(L"POST", url, form, timeoutMs);
    }

    std::optional<Response> HttpsImage(std::wstring const& url, int timeoutMs)
    {
        return Https(L"GET", url, {}, timeoutMs, 8 * 1024 * 1024);
    }

    std::optional<Response> HttpsApi(std::wstring const& url, std::string const& bearer, int timeoutMs,
                                     std::wstring const& extraHeaders)
    {
        std::wstring headers = L"Accept: application/json, text/calendar;q=0.9, */*;q=0.5\r\n" + extraHeaders;
        if (!bearer.empty()) headers += L"Authorization: Bearer " + std::wstring(bearer.begin(), bearer.end()) + L"\r\n";
        auto response = Https(L"GET", url, {}, timeoutMs, 16 * 1024 * 1024, headers);
        SecureZeroMemory(headers.data(), headers.size() * sizeof(wchar_t));
        return response;
    }

    std::optional<Response> HttpsJson(wchar_t const* method, std::wstring const& url, std::string const& bearer,
                                      std::string const& json, int timeoutMs)
    {
        std::wstring headers = L"Accept: application/json\r\n";
        if (!json.empty()) headers += L"Content-Type: application/json; charset=utf-8\r\n";
        headers += L"Authorization: Bearer " + std::wstring(bearer.begin(), bearer.end()) + L"\r\n";
        auto response = Https(method, url, json, timeoutMs, 4 * 1024 * 1024, headers);
        SecureZeroMemory(headers.data(), headers.size() * sizeof(wchar_t));
        return response;
    }

    std::optional<Response> Https(wchar_t const* method, std::wstring const& url, std::string const& form, int timeoutMs,
                                  size_t maxBody, std::wstring const& extraHeaders)
    {
        size_t const MaxBody = maxBody;

        URL_COMPONENTS parts{ sizeof(parts) };
        wchar_t host[256]{}, path[2048]{};
        parts.lpszHostName = host;
        parts.dwHostNameLength = static_cast<DWORD>(std::size(host));
        parts.lpszUrlPath = path;
        parts.dwUrlPathLength = static_cast<DWORD>(std::size(path));
        parts.dwExtraInfoLength = 1; // keep the query string with the path
        if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS)
            return std::nullopt;
        std::wstring target = std::wstring(path, parts.dwUrlPathLength) +
                              (parts.lpszExtraInfo ? std::wstring(parts.lpszExtraInfo, parts.dwExtraInfoLength) : L"");

        // A plain agent name: no address, no machine, nothing about the user.
        Handle session{ WinHttpOpen((L"Kabelpost/" + Shell::Version()).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0) };
        if (!session) return std::nullopt;
        WinHttpSetTimeouts(session, timeoutMs, timeoutMs, timeoutMs, timeoutMs);

        Handle connection{ WinHttpConnect(session, host, parts.nPort, 0) };
        if (!connection) return std::nullopt;
        Handle request{ WinHttpOpenRequest(connection, method, target.c_str(), nullptr, WINHTTP_NO_REFERER,
                                           WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) };
        if (!request) return std::nullopt;

        // Redirects are followed only to HTTPS (WinHTTP's default policy).
        bool post = form.size() > 0 || std::wstring_view(method) == L"POST";
        std::wstring headerText = extraHeaders;
        if (post && headerText.find(L"Content-Type:") == std::wstring::npos)
            headerText += L"Content-Type: application/x-www-form-urlencoded\r\n";
        wchar_t const* headers = headerText.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headerText.c_str();
        if (!WinHttpSendRequest(request, headers, headerText.empty() ? 0 : static_cast<DWORD>(-1L),
                                post ? const_cast<char*>(form.data()) : WINHTTP_NO_REQUEST_DATA,
                                static_cast<DWORD>(form.size()), static_cast<DWORD>(form.size()), 0) ||
            !WinHttpReceiveResponse(request, nullptr))
            return std::nullopt;

        Response response;
        DWORD size = sizeof(response.Status);
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &response.Status, &size, WINHTTP_NO_HEADER_INDEX);
        wchar_t type[256]{};
        DWORD typeSize = sizeof(type);
        if (WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_TYPE, WINHTTP_HEADER_NAME_BY_INDEX, type, &typeSize,
                                WINHTTP_NO_HEADER_INDEX))
            response.ContentType = type;

        auto& body = response.Body;
        for (;;)
        {
            DWORD available = 0;
            if (!WinHttpQueryDataAvailable(request, &available)) return std::nullopt;
            if (available == 0) break;
            if (body.size() + available > MaxBody) return std::nullopt;
            std::string chunk(available, '\0');
            DWORD read = 0;
            if (!WinHttpReadData(request, chunk.data(), available, &read)) return std::nullopt;
            body.append(chunk.data(), read);
        }
        return response;
    }

    std::vector<std::wstring> MailExchangers(std::wstring const& domain)
    {
        std::vector<std::pair<WORD, std::wstring>> found;
        PDNS_RECORD records = nullptr;
        if (DnsQuery_W(domain.c_str(), DNS_TYPE_MX, DNS_QUERY_STANDARD, nullptr, &records, nullptr) == ERROR_SUCCESS)
        {
            for (auto r = records; r; r = r->pNext)
                if (r->wType == DNS_TYPE_MX && r->Data.MX.pNameExchange)
                    found.emplace_back(r->Data.MX.wPreference, r->Data.MX.pNameExchange);
            DnsRecordListFree(records, DnsFreeRecordList);
        }
        std::sort(found.begin(), found.end());
        std::vector<std::wstring> hosts;
        for (auto& [preference, host] : found) hosts.push_back(std::move(host));
        return hosts;
    }

    std::vector<std::string> TextRecords(std::wstring const& name)
    {
        std::vector<std::string> found;
        PDNS_RECORD records = nullptr;
        if (DnsQuery_W(name.c_str(), DNS_TYPE_TEXT, DNS_QUERY_STANDARD, nullptr, &records, nullptr) != ERROR_SUCCESS)
            return found;
        for (auto r = records; r; r = r->pNext)
        {
            if (r->wType != DNS_TYPE_TEXT) continue;
            std::string joined;
            for (DWORD i = 0; i < r->Data.TXT.dwStringCount; ++i)
                if (auto text = r->Data.TXT.pStringArray[i])
                    for (auto c = text; *c; ++c) joined.push_back(*c < 0x80 ? static_cast<char>(*c) : '?');
            found.push_back(std::move(joined));
        }
        DnsRecordListFree(records, DnsFreeRecordList);
        return found;
    }

    std::optional<Service> ImapService(std::wstring const& domain)
    {
        for (auto [prefix, tls] : { std::pair{ L"_imaps._tcp.", true }, std::pair{ L"_imap._tcp.", false } })
        {
            PDNS_RECORD records = nullptr;
            auto name = std::wstring(prefix) + domain;
            if (DnsQuery_W(name.c_str(), DNS_TYPE_SRV, DNS_QUERY_STANDARD, nullptr, &records, nullptr) != ERROR_SUCCESS)
                continue;
            std::optional<Service> service;
            for (auto r = records; r && !service; r = r->pNext)
            {
                // "." as the target means: no such service here.
                if (r->wType == DNS_TYPE_SRV && r->Data.SRV.pNameTarget && wcscmp(r->Data.SRV.pNameTarget, L".") != 0)
                    service = Service{ r->Data.SRV.pNameTarget, r->Data.SRV.wPort, tls };
            }
            DnsRecordListFree(records, DnsFreeRecordList);
            if (service) return service;
        }
        return std::nullopt;
    }
}
