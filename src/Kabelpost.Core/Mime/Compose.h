#pragma once

#include <string>
#include <string_view>
#include <vector>
#include "Mime/Mime.h"

/// Internet mail as it leaves (DESIGN.md section 10): a message built from
/// what the compose window holds - multipart/alternative with a text/plain
/// part made from the HTML, pictures pasted into the text as cid: parts,
/// attachments - and the helpers that start a reply or a forward.
///
/// Everything is 7-bit on the wire: text is quoted-printable UTF-8, headers
/// use encoded words (RFC 2047), file names RFC 2231. No header says which
/// program or PC wrote the message.
namespace Kabelpost::Core::Mime
{
    struct OutgoingAttachment
    {
        std::wstring FileName;
        /// "application/pdf"; empty: worked out from the file name.
        std::string ContentType;
        std::string Bytes;
    };

    struct Outgoing
    {
        Address From;
        /// For a forwarded address sent through its host account (§5).
        std::vector<Address> ReplyTo;
        std::vector<Address> To;
        std::vector<Address> Cc;
        /// Recipients no one else sees. Written into the message only for
        /// the copy kept in Sent.
        std::vector<Address> Bcc;
        std::wstring Subject;
        /// The text as the editor made it: a fragment or a document. Images
        /// in it as data: URIs travel as parts of the message.
        std::wstring Html;
        /// Without HTML, the message is this text alone.
        std::wstring Text;
        /// Message-IDs with their angle brackets.
        std::string InReplyTo;
        std::string References;
        std::vector<OutgoingAttachment> Attachments;

        /// Unix seconds, and the sender's offset from UTC in minutes.
        long long Date{ 0 };
        int UtcOffsetMinutes{ 0 };
        /// Made from the sender's domain when empty.
        std::string MessageId;
    };

    /// The message, CRLF line ends. withBcc for the copy kept in Sent.
    std::string Compose(Outgoing const& mail, bool withBcc = false);

    /// Every address the message goes to: To, Cc and Bcc, each once.
    std::vector<std::string> Recipients(Outgoing const& mail);

    /// "<random@domain>" for a sender's address.
    std::string MakeMessageId(std::wstring_view fromAddress);

    /// RFC 5322 date: "Mon, 9 Nov 2026 14:05:00 +0100".
    std::string FormatDate(long long unixSeconds, int utcOffsetMinutes);

    /// A header's text, as encoded words where it is not plain ASCII.
    std::string EncodeHeaderText(std::wstring_view text);

    /// "Name <address>", the name quoted or encoded as it needs.
    std::string FormatAddress(Address const& address);

    std::string EncodeQuotedPrintable(std::string_view bytes);

    /// The text/plain alternative of HTML: paragraphs and line breaks kept,
    /// lists as "- ", quotes as "> ", links as "text <url>".
    std::wstring HtmlToPlainText(std::wstring_view html);

    /// "image/png" for "x.png"; application/octet-stream when not known.
    std::string GuessContentType(std::wstring_view fileName);

    // -- replies and forwards

    /// "Re: Subject", unless it already says so (Re:, RE:, Sv:, Aw:).
    std::wstring ReplySubject(std::wstring_view subject);
    /// "Fwd: Subject", unless it already says so (Fwd:, Fw:, Vb:, Wg:).
    std::wstring ForwardSubject(std::wstring_view subject);

    struct ReplyAddresses
    {
        std::vector<Address> To;
        std::vector<Address> Cc;
    };

    /// Who a reply goes to: the Reply-To, or the sender - or, replying to
    /// one's own message, its recipients. Reply all adds everyone else the
    /// message went to, without the user's own addresses and without
    /// anyone twice.
    ReplyAddresses ReplyRecipients(Message const& original, std::vector<std::wstring> const& ownAddresses, bool all);

    /// References for a reply: the original's, then its own Message-ID -
    /// the newest few, as RFC 5322 suggests trimming a long thread.
    std::string ReplyReferences(Message const& original);

    /// The original's content to quote in a reply or forward: its HTML body
    /// - only what was inside <body>, no scripts, styles or event handlers,
    /// pictures carried along as data: URIs - or its text, escaped.
    std::wstring QuotableHtml(Message const& original);

    /// The addresses as a header line shows them: "Anna <anna@example.se>, ..."
    std::wstring DisplayAddresses(std::vector<Address> const& addresses);

    /// Parses what the user typed into To, Cc or Bcc: addresses separated
    /// by commas or semicolons, with or without names.
    std::vector<Address> ParseTypedAddresses(std::wstring_view text);

    /// Looks like an address: something@domain.tld.
    bool IsValidAddress(std::wstring_view address);

    /// A mailto: link (RFC 6068), as Windows hands an email link over.
    struct MailtoLink
    {
        std::wstring To;
        std::wstring Cc;
        std::wstring Bcc;
        std::wstring Subject;
        std::wstring Body;
    };
    std::optional<MailtoLink> ParseMailto(std::wstring_view url);
}
