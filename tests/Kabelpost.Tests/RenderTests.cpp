#include "Test.h"
#include "Render/ReadingHtml.h"
#include "Render/Bimi.h"

using namespace Kabelpost::Core;

namespace
{
    bool Contains(std::wstring const& text, std::wstring const& part) { return text.find(part) != std::wstring::npos; }
}

TEST(Render_PlainTextIsEscapedAndLinked)
{
    auto html = Render::TextToHtml(L"Se <b>www.example.se</b> och https://example.com/a?b=1&c=2.\nHej");
    CHECK(Contains(html, L"&lt;b&gt;"));
    CHECK(Contains(html, L"<a href=\"https://www.example.se\">www.example.se</a>"));
    // The full stop after the link is not part of it; & is escaped in both places.
    CHECK(Contains(html, L"<a href=\"https://example.com/a?b=1&amp;c=2\">https://example.com/a?b=1&amp;c=2</a>."));
    CHECK(Contains(html, L"\nHej"));
}

TEST(Render_PolicyGoesFirstInTheMessagesHead)
{
    auto m = Mime::Parse("Content-Type: text/html\r\n\r\n"
                         "<html><head><meta http-equiv=\"refresh\" content=\"0;url=https://evil.example\">"
                         "</head><body><img src=\"https://tracker.example/p.gif\"></body></html>");
    auto html = Render::ReadingHtml(m);
    auto policy = html.find(L"Content-Security-Policy");
    auto theirs = html.find(L"refresh");
    CHECK(policy != std::wstring::npos);
    CHECK(policy < theirs);
    CHECK(Contains(html, L"img-src data:;"));
    CHECK(Contains(html, L"default-src 'none'"));
}

TEST(Render_FragmentGetsAWholeDocument)
{
    auto m = Mime::Parse("Content-Type: text/html\r\n\r\n<p>Hej</p>");
    auto html = Render::ReadingHtml(m);
    CHECK(html.starts_with(L"<!doctype html><html><head>"));
    CHECK(Contains(html, L"<body><p>Hej</p></body>"));
}

TEST(Render_CidImagesBecomeDataUris)
{
    auto m = Mime::Parse("Content-Type: multipart/related; boundary=r\r\n\r\n"
                         "--r\r\nContent-Type: text/html\r\n\r\n<img src=\"cid:logo@x\">\r\n"
                         "--r\r\nContent-Type: image/png\r\nContent-ID: <logo@x>\r\n"
                         "Content-Transfer-Encoding: base64\r\n\r\niVBORw0K\r\n--r--\r\n");
    auto html = Render::ReadingHtml(m);
    CHECK(Contains(html, L"<img src=\"data:image/png;base64,iVBORw0K\">"));
    CHECK(!Contains(html, L"cid:"));
}

TEST(Render_PlainMessageIsWrapped)
{
    auto m = Mime::Parse("Content-Type: text/plain; charset=utf-8\r\n\r\nHej d\xC3\xA5 <3");
    auto html = Render::ReadingHtml(m);
    CHECK(Contains(html, L"<pre class=\"kp-text\">Hej då &lt;3</pre>"));
}

TEST(Render_PicturesFromTheInternetWhenAskedFor)
{
    auto m = Mime::Parse("Content-Type: text/html\r\n\r\n"
                         "<p>Sale<img src=\"https://shop.example/hero.jpg\" width=\"600\">"
                         "<img src=\"https://track.example/o.gif\" width=\"1\" height=\"1\">"
                         "<img style=\"display:none\" src=\"https://track.example/p.gif\">"
                         "<img src=\"https://track.example/q.gif\" style=\"width: 1px; height: 1px\"></p>");
    CHECK(Render::HasRemoteImages(m));
    // Held back: only the message's own.
    auto held = Render::ReadingHtml(m);
    CHECK(Contains(held, L"img-src data:;"));
    CHECK(Contains(held, L"img[src^=\"http\" i]{visibility:hidden}")); // blank, not a broken sign
    // Shown: https pictures - and not the three that only report it opened.
    auto shown = Render::ReadingHtml(m, true);
    CHECK(Contains(shown, L"img-src data: https:;"));
    CHECK(!Contains(shown, L"img[src^=\"http\" i]{visibility:hidden}"));
    CHECK(Contains(shown, L"hero.jpg"));
    CHECK(!Contains(shown, L"o.gif"));
    CHECK(!Contains(shown, L"p.gif"));
    CHECK(!Contains(shown, L"q.gif"));

    CHECK(!Render::HasRemoteImages(Mime::Parse("Content-Type: text/html\r\n\r\n<p>Hej<img src=\"cid:logo\"></p>")));
    CHECK(!Render::HasRemoteImages(Mime::Parse("Content-Type: text/plain\r\n\r\nhttps://example.com/a.jpg")));
    // A picture whose width merely starts with 1 is no pixel.
    CHECK(Contains(Render::RemoveTrackers(L"<img width=\"100\" height=\"1\" src=\"https://x/a.png\">"), L"a.png"));
}

TEST(Render_TheAnswerAboveTheMessage)
{
    // The message, and the user's answer quoting it.
    auto original = Mime::Parse("Content-Type: text/html; charset=utf-8\r\n\r\n<html><body><p>Can you come?</p></body></html>");
    auto page = Render::ReadingHtml(original);
    auto reply = Mime::Parse("Content-Type: text/html; charset=utf-8\r\n\r\n<html><head><style>p{}</style></head><body>"
                             "<div>Yes &amp; gladly</div><div class=\"gmail_quote\">On Tue wrote: Can you come?</div></body></html>");
    auto both = Render::WithReply(page, reply, L"You replied on <today>");
    auto answer = both.find(L"Yes &amp; gladly");
    auto question = both.find(L"<p>Can you come?</p>");
    CHECK(answer != std::wstring::npos && question != std::wstring::npos && answer < question);
    // The heading escaped; the answer's own head left out; its quote hidden.
    CHECK(both.find(L"You replied on &lt;today&gt;") != std::wstring::npos);
    CHECK(both.find(L"<style>p{}</style>") == std::wstring::npos);
    CHECK(both.find(L".kp-reply .gmail_quote") != std::wstring::npos);
    CHECK(both.find(L"Content-Security-Policy") < answer);

    // Plain text: up to its quote, the "wrote:" line too.
    auto text = Mime::Parse("Content-Type: text/plain; charset=utf-8\r\n\r\nSure.\r\n\r\nOn Tue, Anna wrote:\r\n> Can you come?\r\n");
    auto plain = Render::WithReply(page, text, L"You replied");
    CHECK(plain.find(L"Sure.") != std::wstring::npos);
    CHECK(plain.find(L"wrote:") == std::wstring::npos);
    CHECK(plain.find(L"&gt; Can you come?") == std::wstring::npos);
}

TEST(Render_TheReadingPageHeadsTheMailInItsOwnFrame)
{
    Render::Heading heading;
    heading.Subject = L"Price <drop> & more";
    heading.Name = L"\"Fourth\" Coffee";
    heading.Address = L"news@fourthcoffee.com";
    heading.To = L"To: Alex";
    heading.Date = L"Sun 22:10";
    heading.FullDate = L"Sunday 8 November 2026 22:10";
    auto mail = Render::ReadingHtml(Mime::Parse("Content-Type: text/html\r\n\r\n<p class=\"a\">Hi & bye</p>"));
    auto page = Render::ReadingPage(heading, mail, L"", false);

    // The heading escaped, under the page's own policy.
    CHECK(Contains(page, L"<h1>Price &lt;drop&gt; &amp; more</h1>"));
    CHECK(Contains(page, L"&lt;news@fourthcoffee.com&gt;"));
    CHECK(Contains(page, L"title=\"Sunday 8 November 2026 22:10\""));
    CHECK(page.find(L"Content-Security-Policy") < page.find(L"<h1>"));
    // The mail whole in its frame, escaped as an attribute: nothing of it
    // loose on the page.
    CHECK(Contains(page, L"srcdoc=\""));
    CHECK(Contains(page, L"&lt;p class=&quot;a&quot;&gt;Hi &amp; bye&lt;/p&gt;"));
    CHECK(!Contains(page, L"<p class=\"a\">"));
    // No picture: the initial, on the sender's colour - the same each time.
    CHECK(Contains(page, L">F</div>"));
    CHECK(Render::Initial(L"\"Fourth\" Coffee") == L"F");
    CHECK(Render::Initial(L"åsa") == L"Å");
    CHECK(Render::Initial(L"--") == L"?");
    CHECK(Render::AvatarColour(L"news@fourthcoffee.com") == Render::AvatarColour(L"NEWS@fourthcoffee.com"));
    // A logo only as a picture of its own (data:), never an address.
    heading.Logo = L"https://tracker.example/logo.svg";
    CHECK(!Contains(Render::ReadingPage(heading, mail, L""), L"tracker.example"));
    heading.Logo = L"data:image/svg+xml;base64,PHN2Zy8+";
    CHECK(Contains(Render::ReadingPage(heading, mail, L""), L"<img id=\"kp-avatar\""));

    // No mail yet: what is happening in its place, and no frame.
    auto waiting = Render::ReadingPage(heading, L"", L"Loading <message>");
    CHECK(Contains(waiting, L"Loading &lt;message&gt;"));
    CHECK(!Contains(waiting, L"<iframe"));
}

TEST(Render_MailScriptsRunInTheFrame)
{
    // As an expression, whatever the script ends with.
    auto wrapped = Render::InMailFrame(L"(() => 1)();\r\n");
    CHECK(Contains(wrapped, L"((() => 1)())"));
    CHECK(Contains(wrapped, L"frame.contentDocument"));

    // A new width of the frame fits the mail again from within the page:
    // the fit run in the frame, then the frame made as tall as the mail.
    auto watch = Render::WatchWidthScript();
    CHECK(Contains(watch, L"ResizeObserver"));
    CHECK(Contains(watch, Render::InMailFrame(Render::FitWidthScript)));
    CHECK(Contains(watch, Render::FrameHeightScript));
}

TEST(Render_BimiOnlyForMailThatPassedDmarcAsItsSender)
{
    namespace Bimi = Render::Bimi;
    auto headersOf = [](char const* text) { return Mime::Parse(text).Root.Headers; };

    // Gmail's verdict, comments and all: passed, as linkedin.com.
    auto gmail = headersOf("Delivered-To: me@gmail.com\r\n"
                           "Authentication-Results: mx.google.com;\r\n"
                           "       dkim=pass header.i=@linkedin.com header.s=d2048-201806 header.b=abc;\r\n"
                           "       spf=pass (google.com: domain of x@bounce.linkedin.com designates 1.2.3.4) smtp.mailfrom=x@bounce.linkedin.com;\r\n"
                           "       dmarc=pass (p=REJECT sp=REJECT dis=NONE) header.from=linkedin.com\r\n"
                           "From: LinkedIn <jobalerts-noreply@linkedin.com>\r\n\r\n");
    CHECK(Bimi::VerifiedDomain(gmail, L"jobalerts-noreply@LinkedIn.com") == std::optional<std::string>("linkedin.com"));
    // Another From than the one that passed: nothing.
    CHECK(!Bimi::VerifiedDomain(gmail, L"security@linkedin.com.evil.example"));
    // Outlook's, without a server name first.
    auto outlook = headersOf("Authentication-Results: spf=pass (sender IP is 1.2.3.4) smtp.mailfrom=bank.se; dkim=pass "
                             "header.d=bank.se;dmarc=pass action=none header.from=bank.se;compauth=pass reason=100\r\n\r\n");
    CHECK(Bimi::VerifiedDomain(outlook, L"info@bank.se") == std::optional<std::string>("bank.se"));
    // Failed, or none at all.
    CHECK(!Bimi::VerifiedDomain(headersOf("Authentication-Results: mx.example; dmarc=fail header.from=bank.se\r\n\r\n"), L"info@bank.se"));
    CHECK(!Bimi::VerifiedDomain(headersOf("Authentication-Results: mx.example; dmarc=passive header.from=bank.se\r\n\r\n"), L"info@bank.se"));
    CHECK(!Bimi::VerifiedDomain(headersOf("Subject: hi\r\n\r\n"), L"info@bank.se"));
    // Only the topmost counts: a "pass" further down came with the mail.
    auto forged = headersOf("Authentication-Results: mx.example; dmarc=fail header.from=bank.se\r\n"
                            "Received: from somewhere\r\n"
                            "Authentication-Results: mx.example; dmarc=pass header.from=bank.se\r\n\r\n");
    CHECK(!Bimi::VerifiedDomain(forged, L"info@bank.se"));

    // Where to ask: the domain, then its organisation's.
    auto names = Bimi::LookupNames("Mailer.HumbleBundle.com");
    CHECK(names.size() == 2 && names[0] == "default._bimi.mailer.humblebundle.com" && names[1] == "default._bimi.humblebundle.com");
    CHECK(Bimi::LookupNames("linkedin.com").size() == 1);
    CHECK(Bimi::LookupNames("news.bbc.co.uk").back() == "default._bimi.bbc.co.uk");
    CHECK(Bimi::LookupNames("bad domain").empty());

    // The record: its logo, https only, of version 1.
    CHECK(Bimi::LogoAddress("v=BIMI1; l=https://static.example.com/bimi/logo.svg; a=https://x/vmc.pem") ==
          std::optional<std::wstring>(L"https://static.example.com/bimi/logo.svg"));
    CHECK(!Bimi::LogoAddress("v=BIMI1; l=http://static.example.com/logo.svg"));
    CHECK(!Bimi::LogoAddress("v=BIMI1; l=;"));
    CHECK(!Bimi::LogoAddress("v=spf1 include:_spf.example.com ~all"));

    // An SVG becomes a picture for the page; anything else, nothing.
    auto logo = Bimi::LogoData("<?xml version=\"1.0\"?><svg xmlns=\"http://www.w3.org/2000/svg\" version=\"1.2\" baseProfile=\"tiny-ps\"/>");
    CHECK(logo.starts_with(L"data:image/svg+xml;base64,"));
    CHECK(Bimi::LogoData("<html><script>x</script></html>").empty());
    CHECK(Contains(Bimi::LogoScript(logo), logo));
    CHECK(Bimi::LogoScript(L"data:image/svg+xml;base64,abc');alert(1);//").empty());
}
