#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/// Internet mail as it arrives: RFC 5322 messages and MIME (RFC 2045-2049),
/// with encoded words in headers (RFC 2047) and parameter continuations
/// (RFC 2231). Written for what real mail looks like rather than what the
/// RFCs promise: lone LFs, missing closing boundaries, undeclared charsets
/// and 8-bit bytes in headers are all taken in their stride.
///
/// Bytes stay bytes (std::string) until they are text; text is UTF-16
/// (std::wstring), converted with Windows' own code pages.
namespace Kabelpost::Core::Mime
{
    struct Header
    {
        std::string Name;  // as written
        std::string Value; // unfolded, still encoded
    };

    struct Address
    {
        std::wstring Name;    // display name, decoded; may be empty
        std::wstring Address; // addr-spec
    };

    struct Part
    {
        std::vector<Header> Headers;

        /// Lower case, "text/plain" when the part does not say.
        std::string ContentType{ "text/plain" };

        /// Content-Type parameters, names in lower case, values decoded.
        std::map<std::string, std::wstring> Parameters;

        /// Lower case: "7bit", "quoted-printable", "base64", ...
        std::string TransferEncoding;

        /// Lower case: "inline", "attachment" or empty.
        std::string Disposition;
        std::map<std::string, std::wstring> DispositionParameters;

        /// The body exactly as it came, still transfer-encoded. Empty for
        /// a multipart, whose content is in Children.
        std::string Body;
        std::vector<Part> Children;

        /// The first header of that name (case-insensitive), still encoded.
        std::string const* Find(std::string_view name) const;

        bool IsMultipart() const { return ContentType.starts_with("multipart/"); }

        /// The body with the transfer encoding undone.
        std::string Decoded() const;

        /// The body as text, in the part's charset.
        std::wstring Text() const;

        /// The file name, from Content-Disposition or Content-Type.
        std::wstring FileName() const;

        /// A part meant to be saved rather than read: one that says so, or
        /// one with a file name that is not text or an inline image.
        bool IsAttachment() const;
    };

    struct Message
    {
        Part Root;

        std::wstring Subject() const;
        std::vector<Address> From() const;
        std::vector<Address> To() const;
        std::vector<Address> Cc() const;
        std::string MessageId() const;
        /// From the Date header, in Unix seconds.
        std::optional<long long> Date() const;

        /// The text/plain and text/html a reader shows: in a multipart/
        /// alternative the last of each kind, otherwise the first that is
        /// not an attachment. Null when there is none.
        Part const* TextBody() const;
        Part const* HtmlBody() const;

        std::vector<Part const*> Attachments() const;
    };

    Message Parse(std::string_view raw);

    /// Headers only - for what IMAP hands over with BODY[HEADER.FIELDS].
    std::vector<Header> ParseHeaders(std::string_view raw);

    /// A header value with its RFC 2047 encoded words decoded.
    std::wstring DecodeHeader(std::string_view value);

    std::vector<Address> ParseAddresses(std::string_view value);

    /// RFC 5322 date-time, tolerant of the obsolete forms; Unix seconds.
    std::optional<long long> ParseDate(std::string_view value);

    std::string DecodeBase64(std::string_view text);
    std::string EncodeBase64(std::string_view bytes);
    std::string DecodeQuotedPrintable(std::string_view text, bool header = false);

    /// Bytes in a MIME charset to UTF-16. Unknown charsets, and UTF-8 that
    /// is not valid UTF-8, are read as Windows-1252 - what mail clients and
    /// browsers have always done - so nothing is ever dropped.
    std::wstring ToText(std::string_view bytes, std::string_view charset);
}
