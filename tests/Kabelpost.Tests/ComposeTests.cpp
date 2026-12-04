#include <algorithm>
#include "Test.h"
#include "Mime/Compose.h"
#include "Mime/Mime.h"

using namespace Kabelpost::Core;

namespace
{
    Mime::Outgoing Sample()
    {
        Mime::Outgoing mail;
        mail.From = { L"Anna Berg", L"anna@example.se" };
        mail.To = { { L"Bo Ek", L"bo@example.se" } };
        mail.Cc = { { L"", L"cia@example.se" } };
        mail.Bcc = { { L"", L"dold@example.se" } };
        mail.Subject = L"Styrelsemöte på tisdag";
        mail.Html = L"<p>Hej Bo!</p><p>Vi ses <b>tisdag</b>.</p>";
        mail.Date = 1794229500; // 2026-11-09 13:05 UTC
        mail.UtcOffsetMinutes = 60;
        return mail;
    }
}

TEST(Compose_RoundTripsThroughTheParser)
{
    auto raw = Mime::Compose(Sample());
    auto message = Mime::Parse(raw);
    CHECK_EQ(std::wstring(L"Styrelsemöte på tisdag"), message.Subject());
    CHECK_EQ(std::wstring(L"Anna Berg"), message.From()[0].Name);
    CHECK_EQ(std::wstring(L"bo@example.se"), message.To()[0].Address);
    CHECK_EQ(std::wstring(L"cia@example.se"), message.Cc()[0].Address);
    CHECK(message.Root.Find("bcc") == nullptr);
    CHECK_EQ(std::string("multipart/alternative"), message.Root.ContentType);
    CHECK(message.HtmlBody() != nullptr);
    CHECK(message.HtmlBody()->Text().find(L"<b>tisdag</b>") != std::wstring::npos);
    auto text = message.TextBody()->Text();
    std::erase(text, L'\r');
    CHECK_EQ(std::wstring(L"Hej Bo!\n\nVi ses tisdag."), text);
    CHECK_EQ(1794229500LL, message.Date().value());
    CHECK(message.MessageId().ends_with("@example.se"));
}

TEST(Compose_SevenBitAndShortLines)
{
    auto mail = Sample();
    mail.Html = L"<p>" + std::wstring(300, L'å') + L"</p>";
    auto raw = Mime::Compose(mail);
    size_t start = 0;
    while (start < raw.size())
    {
        auto end = raw.find("\r\n", start);
        CHECK(end != std::string::npos);
        CHECK(end - start <= 78);
        start = end + 2;
    }
    CHECK(std::all_of(raw.begin(), raw.end(), [](char c) { return static_cast<unsigned char>(c) < 128; }));
    CHECK(raw.find("\n") == raw.find("\r\n") + 1);
}

TEST(Compose_BccOnlyInTheSentCopy)
{
    auto mail = Sample();
    CHECK(Mime::Parse(Mime::Compose(mail, true)).Root.Find("bcc") != nullptr);
    auto recipients = Mime::Recipients(mail);
    CHECK_EQ(size_t{ 3 }, recipients.size());
    CHECK_EQ(std::string("dold@example.se"), recipients[2]);
}

TEST(Compose_AttachmentsAndPastedPictures)
{
    auto mail = Sample();
    // A one-pixel PNG pasted into the text, and a file with a Swedish name.
    mail.Html = L"<p>Se bild:</p><img src=\"data:image/png;base64,iVBORw0KGgo=\">";
    mail.Attachments.push_back({ L"Protokoll åtta.pdf", "", std::string("%PDF-1.7\0binary", 15) });
    auto message = Mime::Parse(Mime::Compose(mail));

    CHECK_EQ(std::string("multipart/mixed"), message.Root.ContentType);
    auto attachments = message.Attachments();
    CHECK_EQ(size_t{ 1 }, attachments.size());
    CHECK_EQ(std::wstring(L"Protokoll åtta.pdf"), attachments[0]->FileName());
    CHECK_EQ(std::string("application/pdf"), attachments[0]->ContentType);
    CHECK_EQ(std::string("%PDF-1.7\0binary", 15), attachments[0]->Decoded());

    auto const& related = message.Root.Children[0];
    CHECK_EQ(std::string("multipart/related"), related.ContentType);
    auto const& image = related.Children[1];
    CHECK_EQ(std::string("image/png"), image.ContentType);
    auto cid = std::string(*image.Find("content-id"));
    auto html = message.HtmlBody()->Text();
    CHECK(html.find(L"cid:" + Mime::ToText(cid.substr(1, cid.size() - 2), "utf-8")) != std::wstring::npos);
    CHECK(html.find(L"data:") == std::wstring::npos);
}

TEST(Compose_HeaderEncoding)
{
    CHECK_EQ(std::string("Plain subject"), Mime::EncodeHeaderText(L"Plain subject"));
    auto encoded = Mime::EncodeHeaderText(L"Smörgåsbord");
    CHECK(encoded.starts_with("=?utf-8?B?"));
    CHECK_EQ(std::wstring(L"Smörgåsbord"), Mime::DecodeHeader(encoded));
    // A long subject in many words, each short enough.
    std::wstring longText(100, L'ö');
    auto words = Mime::EncodeHeaderText(longText);
    CHECK_EQ(longText, Mime::DecodeHeader(words));
    CHECK_EQ(std::string("\"Berg, Anna\" <anna@example.se>"), Mime::FormatAddress({ L"Berg, Anna", L"anna@example.se" }));
    CHECK_EQ(std::string("bo@example.se"), Mime::FormatAddress({ L"", L"bo@example.se" }));
}

TEST(Compose_NoHeaderInjection)
{
    auto mail = Sample();
    mail.Subject = L"Hi\r\nBcc: victim@example.com";
    auto raw = Mime::Compose(mail);
    CHECK(raw.find("\r\nBcc:") == std::string::npos);
    CHECK_EQ(std::wstring(L"Hi\r\nBcc: victim@example.com"), Mime::Parse(raw).Subject());
}

TEST(Compose_QuotedPrintable)
{
    CHECK_EQ(std::string("a=3Db=C3=A5"), Mime::EncodeQuotedPrintable("a=b\xC3\xA5"));
    // Trailing space is encoded; a dot at a line's start too.
    CHECK_EQ(std::string("end=20\r\n=2E"), Mime::EncodeQuotedPrintable("end \n."));
    auto longLine = Mime::EncodeQuotedPrintable(std::string(200, 'x'));
    CHECK(longLine.find("=\r\n") != std::string::npos);
    CHECK_EQ(std::string(200, 'x'), Mime::DecodeQuotedPrintable(longLine));
}

TEST(Compose_DateFormat)
{
    CHECK_EQ(std::string("Mon, 9 Nov 2026 14:05:00 +0100"), Mime::FormatDate(1794229500, 60));
    CHECK_EQ(std::string("Mon, 9 Nov 2026 08:05:00 -0500"), Mime::FormatDate(1794229500, -300));
}

TEST(Compose_HtmlToPlainText)
{
    CHECK_EQ(std::wstring(L"Hej!\n\nRad ett\nRad två"), Mime::HtmlToPlainText(L"<p>Hej!</p><p>Rad ett<br>Rad två</p>"));
    CHECK_EQ(std::wstring(L"- ett\n- två"), Mime::HtmlToPlainText(L"<ul><li>ett</li><li>två</li></ul>"));
    CHECK_EQ(std::wstring(L"1. ett\n2. två"), Mime::HtmlToPlainText(L"<ol><li>ett<li>två</ol>"));
    CHECK_EQ(std::wstring(L"Svar\n\n> citat\n> rad"), Mime::HtmlToPlainText(L"Svar<blockquote>citat<br>rad</blockquote>"));
    CHECK_EQ(std::wstring(L"Läs här <https://example.se/a>"),
             Mime::HtmlToPlainText(L"Läs <a href=\"https://example.se/a\">här</a>"));
    CHECK_EQ(std::wstring(L"https://example.se"),
             Mime::HtmlToPlainText(L"<a href=\"https://example.se\">https://example.se</a>"));
    CHECK_EQ(std::wstring(L"a & b"), Mime::HtmlToPlainText(L"<style>p{}</style>a &amp;   b"));
}

TEST(Compose_ReplySubjects)
{
    CHECK_EQ(std::wstring(L"Re: Möte"), Mime::ReplySubject(L"Möte"));
    CHECK_EQ(std::wstring(L"SV: Möte"), Mime::ReplySubject(L"SV: Möte"));
    CHECK_EQ(std::wstring(L"Fwd: Möte"), Mime::ForwardSubject(L"Möte"));
    CHECK_EQ(std::wstring(L"VB: Möte"), Mime::ForwardSubject(L"VB: Möte"));
}

TEST(Compose_ReplyRecipients)
{
    auto original = Mime::Parse(
        "From: Bo <bo@example.se>\r\n"
        "To: Anna <anna@example.se>, Cia <cia@example.se>\r\n"
        "Cc: dan@example.se, ANNA@example.se\r\n"
        "Message-ID: <3@example.se>\r\n"
        "References: <1@example.se> <2@example.se>\r\n\r\nx");
    auto one = Mime::ReplyRecipients(original, { L"anna@example.se" }, false);
    CHECK_EQ(size_t{ 1 }, one.To.size());
    CHECK_EQ(std::wstring(L"bo@example.se"), one.To[0].Address);
    CHECK(one.Cc.empty());

    auto all = Mime::ReplyRecipients(original, { L"anna@example.se" }, true);
    CHECK_EQ(size_t{ 2 }, all.Cc.size());
    CHECK_EQ(std::wstring(L"cia@example.se"), all.Cc[0].Address);
    CHECK_EQ(std::wstring(L"dan@example.se"), all.Cc[1].Address);

    CHECK_EQ(std::string("<1@example.se> <2@example.se> <3@example.se>"), Mime::ReplyReferences(original));

    // Replying to one's own message goes to its recipients again.
    auto sent = Mime::Parse("From: anna@example.se\r\nTo: bo@example.se\r\n\r\nx");
    auto again = Mime::ReplyRecipients(sent, { L"anna@example.se" }, false);
    CHECK_EQ(std::wstring(L"bo@example.se"), again.To[0].Address);

    // Reply-To wins over From.
    auto list = Mime::Parse("From: bo@example.se\r\nReply-To: lista@example.se\r\nTo: anna@example.se\r\n\r\nx");
    CHECK_EQ(std::wstring(L"lista@example.se"), Mime::ReplyRecipients(list, { L"anna@example.se" }, false).To[0].Address);
}

TEST(Compose_QuotableHtmlIsDefused)
{
    auto original = Mime::Parse(
        "Content-Type: text/html; charset=utf-8\r\n\r\n"
        "<html><head><style>body{color:red}</style></head>"
        "<body onload=\"evil()\"><p onclick='x()' class=a>Hej</p><script>evil()</script>"
        "<a href=\"javascript:evil()\">länk</a><img src=x onerror=evil()></body></html>");
    auto html = Mime::QuotableHtml(original);
    CHECK_EQ(std::wstring(L"<p class=\"a\">Hej</p><a>länk</a><img src=\"x\">"), html);

    auto text = Mime::Parse("Content-Type: text/plain\r\n\r\n1 < 2");
    CHECK(Mime::QuotableHtml(text).find(L"1 &lt; 2") != std::wstring::npos);
}

TEST(Compose_TypedAddresses)
{
    auto list = Mime::ParseTypedAddresses(L"Bo Ek <bo@example.se>; cia@example.se, \"Ek; Dan\" <dan@example.se>");
    CHECK_EQ(size_t{ 3 }, list.size());
    CHECK_EQ(std::wstring(L"Bo Ek"), list[0].Name);
    CHECK_EQ(std::wstring(L"cia@example.se"), list[1].Address);
    CHECK_EQ(std::wstring(L"Ek; Dan"), list[2].Name);
    CHECK(Mime::IsValidAddress(L"a@b.se"));
    CHECK(!Mime::IsValidAddress(L"a@b"));
    CHECK(!Mime::IsValidAddress(L"ab.se"));
}

TEST(Compose_MailtoLinks)
{
    auto link = Mime::ParseMailto(L"mailto:anna@example.se,bo@example.se?cc=cia%40example.se&subject=Hej%20d%C3%A5&body=Rad%201%0D%0ARad+2");
    CHECK(link.has_value());
    CHECK_EQ(std::wstring(L"anna@example.se,bo@example.se"), link->To);
    CHECK_EQ(std::wstring(L"cia@example.se"), link->Cc);
    CHECK_EQ(std::wstring(L"Hej då"), link->Subject);
    CHECK_EQ(std::wstring(L"Rad 1\r\nRad+2"), link->Body);
    CHECK_EQ(std::wstring(L"x@example.se"), Mime::ParseMailto(L"MAILTO:?to=x@example.se")->To);
    CHECK(!Mime::ParseMailto(L"https://example.se").has_value());
}

