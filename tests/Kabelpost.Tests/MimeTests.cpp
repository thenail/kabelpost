#include "Test.h"
#include "Mime/Mime.h"

using namespace Kabelpost::Core;

namespace
{
    std::wstring Body(Mime::Part const* part) { return part ? part->Text() : L"<none>"; }
}

TEST(Mime_PlainTextUtf8)
{
    auto m = Mime::Parse("From: Anna Lind <anna@example.se>\r\n"
                         "To: alex@example.com\r\n"
                         "Subject: Hej\r\n"
                         "Date: Mon, 9 Nov 2026 12:05:21 +0100\r\n"
                         "Message-ID: <abc@example.se>\r\n"
                         "Content-Type: text/plain; charset=utf-8\r\n"
                         "\r\n"
                         "Hej d\xC3\xA5!\r\n");
    CHECK_EQ(std::wstring(L"Hej"), m.Subject());
    CHECK_EQ(std::wstring(L"Anna Lind"), m.From()[0].Name);
    CHECK_EQ(std::wstring(L"anna@example.se"), m.From()[0].Address);
    CHECK_EQ(std::string("abc@example.se"), m.MessageId());
    CHECK_EQ(std::wstring(L"Hej då!\r\n"), Body(m.TextBody()));
    CHECK(m.HtmlBody() == nullptr);
    // 2026-11-09 11:05:21 UTC
    CHECK_EQ(1794222321LL, m.Date().value());
}

TEST(Mime_QuotedPrintableLatin1)
{
    auto m = Mime::Parse("Subject: =?ISO-8859-1?Q?R=E4kna_med_=E5?=\n"
                         "Content-Type: text/plain; charset=\"iso-8859-1\"\n"
                         "Content-Transfer-Encoding: quoted-printable\n"
                         "\n"
                         "S=E5 h=E4r g=F6r man, en l=E5ng rad som bryts h=\n"
                         "=E4r.\n");
    CHECK_EQ(std::wstring(L"Räkna med å"), m.Subject());
    CHECK_EQ(std::wstring(L"Så här gör man, en lång rad som bryts här.\n"), Body(m.TextBody()));
}

TEST(Mime_EncodedWordsJoinAcrossFolding)
{
    // Whitespace between two encoded words is folding, not content.
    CHECK_EQ(std::wstring(L"Möte på torsdag"),
             Mime::DecodeHeader("=?UTF-8?B?TcO2dGUg?=\r\n =?UTF-8?Q?p=C3=A5_torsdag?="));
    // Between an encoded word and plain text, it is content.
    CHECK_EQ(std::wstring(L"Re: Möte"), Mime::DecodeHeader("Re: =?utf-8?q?M=C3=B6te?="));
    // Not an encoded word: left alone.
    CHECK_EQ(std::wstring(L"a =? b"), Mime::DecodeHeader("a =? b"));
}

TEST(Mime_RawUtf8HeaderIsRead)
{
    CHECK_EQ(std::wstring(L"Smörgåsbord"), Mime::DecodeHeader("Sm\xC3\xB6rg\xC3\xA5sbord"));
    // And Latin-1 bytes that are not UTF-8 fall back to Windows-1252.
    CHECK_EQ(std::wstring(L"Smörgås"), Mime::DecodeHeader("Sm\xF6rg\xE5s"));
}

TEST(Mime_MultipartAlternativePrefersHtmlAndKeepsText)
{
    auto m = Mime::Parse("Content-Type: multipart/alternative; boundary=\"b1\"\r\n"
                         "\r\n"
                         "This is a multi-part message.\r\n"
                         "--b1\r\n"
                         "Content-Type: text/plain; charset=utf-8\r\n"
                         "\r\n"
                         "Plain\r\n"
                         "--b1\r\n"
                         "Content-Type: text/html; charset=utf-8\r\n"
                         "Content-Transfer-Encoding: base64\r\n"
                         "\r\n"
                         "PHA+SFRNTDwvcD4=\r\n"
                         "--b1--\r\n"
                         "epilogue\r\n");
    CHECK_EQ(size_t{ 2 }, m.Root.Children.size());
    CHECK_EQ(std::wstring(L"Plain"), Body(m.TextBody()));
    CHECK_EQ(std::wstring(L"<p>HTML</p>"), Body(m.HtmlBody()));
    CHECK(m.Attachments().empty());
}

TEST(Mime_MixedWithAttachmentAndRfc2231Name)
{
    auto m = Mime::Parse("Content-Type: multipart/mixed; boundary=outer\n"
                         "\n"
                         "--outer\n"
                         "Content-Type: multipart/alternative; boundary=inner\n"
                         "\n"
                         "--inner\n"
                         "Content-Type: text/plain\n"
                         "\n"
                         "See attached.\n"
                         "--inner\n"
                         "Content-Type: text/html\n"
                         "\n"
                         "<b>See attached.</b>\n"
                         "--inner--\n"
                         "--outer\n"
                         "Content-Type: application/pdf; name=\"fallback.pdf\"\n"
                         "Content-Disposition: attachment;\n"
                         " filename*0*=utf-8''Protokoll%20fr%C3%A5n%20;\n"
                         " filename*1=m%C3%B6tet.pdf\n"
                         "Content-Transfer-Encoding: base64\n"
                         "\n"
                         "JVBERi0=\n"
                         "--outer--\n");
    CHECK_EQ(std::wstring(L"See attached."), Body(m.TextBody()));
    CHECK_EQ(std::wstring(L"<b>See attached.</b>"), Body(m.HtmlBody()));

    auto attachments = m.Attachments();
    CHECK_EQ(size_t{ 1 }, attachments.size());
    // The second segment is not extended, so its %XX stays as written.
    CHECK_EQ(std::wstring(L"Protokoll från m%C3%B6tet.pdf"), attachments[0]->FileName());
    CHECK_EQ(std::string("%PDF-"), attachments[0]->Decoded());
}

TEST(Mime_Rfc2231ExtendedSingleValue)
{
    auto m = Mime::Parse("Content-Type: application/octet-stream\n"
                         "Content-Disposition: attachment; filename*=UTF-8''%C3%A5%C3%A4%C3%B6.txt\n"
                         "\n"
                         "x");
    CHECK_EQ(std::wstring(L"åäö.txt"), m.Root.FileName());
}

TEST(Mime_EncodedWordInFileName)
{
    auto m = Mime::Parse("Content-Type: image/png; name=\"=?UTF-8?B?w6XDpMO2LnBuZw==?=\"\n"
                         "Content-Disposition: attachment\n"
                         "\n"
                         "x");
    CHECK_EQ(std::wstring(L"åäö.png"), m.Root.FileName());
}

TEST(Mime_InlineImageByContentIdIsNotAnAttachment)
{
    auto m = Mime::Parse("Content-Type: multipart/related; boundary=r\n"
                         "\n"
                         "--r\n"
                         "Content-Type: text/html\n"
                         "\n"
                         "<img src=\"cid:logo\">\n"
                         "--r\n"
                         "Content-Type: image/png\n"
                         "Content-ID: <logo>\n"
                         "Content-Transfer-Encoding: base64\n"
                         "\n"
                         "iVBORw0K\n"
                         "--r--\n");
    CHECK(m.HtmlBody() != nullptr);
    CHECK(m.Attachments().empty());
}

TEST(Mime_MissingClosingBoundaryKeepsLastPart)
{
    auto m = Mime::Parse("Content-Type: multipart/mixed; boundary=x\n"
                         "\n"
                         "--x\n"
                         "Content-Type: text/plain\n"
                         "\n"
                         "first\n"
                         "--x\n"
                         "Content-Type: text/plain\n"
                         "Content-Disposition: attachment; filename=notes.txt\n"
                         "\n"
                         "second, cut off");
    CHECK_EQ(size_t{ 2 }, m.Root.Children.size());
    CHECK_EQ(std::wstring(L"first"), Body(m.TextBody()));
    CHECK_EQ(size_t{ 1 }, m.Attachments().size());
}

TEST(Mime_MultipartWithoutBoundaryShownAsText)
{
    auto m = Mime::Parse("Content-Type: multipart/mixed\n\nbody");
    CHECK_EQ(std::wstring(L"body"), Body(m.TextBody()));
}

TEST(Mime_AddressForms)
{
    auto a = Mime::ParseAddresses("\"Lind, Anna\" <anna@example.se>, erik@example.se (Erik Ström),"
                                  " =?utf-8?q?J=C3=B6rgen?= <j@example.se>, Team: x@example.se, y@example.se;");
    CHECK_EQ(size_t{ 5 }, a.size());
    CHECK_EQ(std::wstring(L"Lind, Anna"), a[0].Name);
    CHECK_EQ(std::wstring(L"anna@example.se"), a[0].Address);
    CHECK_EQ(std::wstring(L"Erik Ström"), a[1].Name);
    CHECK_EQ(std::wstring(L"erik@example.se"), a[1].Address);
    CHECK_EQ(std::wstring(L"Jörgen"), a[2].Name);
    CHECK_EQ(std::wstring(L"x@example.se"), a[3].Address);
    CHECK_EQ(std::wstring(L"y@example.se"), a[4].Address);
}

TEST(Mime_UndisclosedRecipientsIsEmpty)
{
    CHECK(Mime::ParseAddresses("undisclosed-recipients:;").empty());
}

TEST(Mime_DateForms)
{
    CHECK_EQ(1794222321LL, Mime::ParseDate("Mon, 9 Nov 2026 11:05:21 +0000").value());
    CHECK_EQ(1794222321LL, Mime::ParseDate("9 Nov 2026 06:05:21 EST").value());
    CHECK_EQ(1794222321LL, Mime::ParseDate("Mon,  9 Nov 2026 12:05:21 +0100 (CET)").value());
    CHECK_EQ(1794222300LL, Mime::ParseDate("Mon, 9 Nov 26 11:05 GMT").value());
    CHECK(!Mime::ParseDate("yesterday").has_value());
}

TEST(Mime_Base64RoundTrip)
{
    std::string bytes = "\0\x01\xFFhej d\xC3\xA5";
    bytes.push_back('\0');
    CHECK(Mime::DecodeBase64(Mime::EncodeBase64(bytes)) == bytes);
    CHECK_EQ(std::string("Man"), Mime::DecodeBase64("TWFu"));
    CHECK_EQ(std::string("Ma"), Mime::DecodeBase64("TWE"));   // padding missing
    CHECK_EQ(std::string("Ma"), Mime::DecodeBase64("TW\r\nE=")); // broken lines
}

TEST(Mime_QuotedPrintableOddities)
{
    CHECK_EQ(std::string("a=b"), Mime::DecodeQuotedPrintable("a=b"));     // not an escape
    CHECK_EQ(std::string("ab"), Mime::DecodeQuotedPrintable("a= \r\nb"));  // soft break with trailing space
    CHECK_EQ(std::string("a b"), Mime::DecodeQuotedPrintable("a_b", true)); // header form
}

TEST(Mime_CharsetsByName)
{
    CHECK_EQ(std::wstring(L"€"), Mime::ToText("\x80", "iso-8859-1")); // read as 1252
    CHECK_EQ(std::wstring(L"Привет"), Mime::ToText("\xF0\xD2\xC9\xD7\xC5\xD4", "koi8-r"));
    CHECK_EQ(std::wstring(L"å"), Mime::ToText("\xE5", "x-unknown-charset"));
}
