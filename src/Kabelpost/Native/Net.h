#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

/// The lookups account setup makes (DESIGN.md section 13): a small file over
/// HTTPS, and a domain's mail records in DNS - and the form posts of a
/// Microsoft sign-in in the browser. Windows' own WinHTTP and
/// DNS client - the system's proxy settings and resolver apply. Blocking:
/// callers run them off the UI thread.
namespace Kabelpost::Native::Net
{
    /// The body of an HTTPS GET answered with 200, up to 512 KB; nothing on
    /// any failure, a timeout included. Plain HTTP is not fetched.
    std::optional<std::string> HttpsGet(std::wstring const& url, int timeoutMs = 8000);

    struct Response
    {
        unsigned long Status{ 0 };
        std::string Body;
        std::wstring ContentType;
    };

    /// Any answer - an error status with its body too - to an HTTPS request,
    /// up to 512 KB; nothing when there is no answer at all.
    std::optional<Response> Https(wchar_t const* method, std::wstring const& url, std::string const& form, int timeoutMs,
                                  size_t maxBody = 512 * 1024, std::wstring const& headers = {});

    /// A GET for a web service's JSON, or a calendar feed - up to 16 MB -
    /// with a bearer token when one is given, and any more headers (each
    /// ending "\r\n"). Any answer, as Https.
    std::optional<Response> HttpsApi(std::wstring const& url, std::string const& bearer, int timeoutMs = 30000,
                                     std::wstring const& extraHeaders = {});

    /// A web service's JSON written: method (POST, PATCH, DELETE), with a
    /// bearer token and the JSON to send, if any. Any answer, as Https.
    std::optional<Response> HttpsJson(wchar_t const* method, std::wstring const& url, std::string const& bearer,
                                      std::string const& json, int timeoutMs = 30000);

    /// A picture for the reading pane, fetched by Kabelpost itself: no
    /// cookies, no referrer, nothing of the browser - up to 8 MB.
    std::optional<Response> HttpsImage(std::wstring const& url, int timeoutMs = 10000);

    /// A form (application/x-www-form-urlencoded) posted over HTTPS.
    std::optional<Response> HttpsPostForm(std::wstring const& url, std::string const& form, int timeoutMs = 15000);

    /// A domain's mail exchangers, most preferred first.
    std::vector<std::wstring> MailExchangers(std::wstring const& domain);

    /// RFC 6186: the IMAP server a domain names in DNS (_imaps._tcp, then
    /// _imap._tcp), with its port - and whether it is the TLS one.
    struct Service
    {
        std::wstring Host;
        int Port{ 0 };
        bool Tls{ true };
    };
    std::optional<Service> ImapService(std::wstring const& domain);

    /// A name's TXT records, each one's strings joined (a BIMI record,
    /// "v=BIMI1; l=..."); none when there are none.
    std::vector<std::string> TextRecords(std::wstring const& name);
}
