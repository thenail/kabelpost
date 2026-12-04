#include "pch.h"
#include "Render/ReadingHtml.h"

namespace Kabelpost::Core::Render
{
    namespace
    {
        /// Images embedded larger than this are left out rather than inlined
        /// as data: URIs - the document has to fit NavigateToString's limit.
        constexpr size_t MaxInlineImage = 1024 * 1024;

        constexpr wchar_t Policy[] =
            L"default-src 'none'; img-src data:; style-src 'unsafe-inline'; font-src data:; "
            L"form-action 'none'; base-uri 'none'";
        /// The same, with pictures from the internet - over https only.
        constexpr wchar_t PolicyWithImages[] =
            L"default-src 'none'; img-src data: https:; style-src 'unsafe-inline'; font-src data:; "
            L"form-action 'none'; base-uri 'none'";

        /// Light, as mail is designed for; the pane frames it as a card.
        constexpr wchar_t Style[] =
            L"html{color-scheme:light}"
            L"body{margin:0;font:14px/1.5 'Segoe UI Variable Text','Segoe UI',sans-serif;"
            L"color:#1b1b1b;background:#fff;overflow-wrap:anywhere}"
            L"img{max-width:100%;height:auto}"
            L"pre.kp-text{white-space:pre-wrap;font:inherit;margin:0}"
            L"blockquote{margin:0 0 0 .5em;padding-left:.75em;border-left:3px solid #ccc;color:#555}"
            L"a{color:#005fb8}"
            // Dark: hidden until the reading pane has turned it dark
            // (DarkMailScript), so its white does not flash first.
            L"@media (prefers-color-scheme:dark){body{visibility:hidden}}";

        /// The reading page around the mail: one column - the subject, the
        /// sender beside their picture, the mail - all from the same left
        /// edge, the picture's, and room round the mail so a newsletter's own
        /// colour is a block on the page, not a band across it. Narrow, the
        /// margins shrink. Light or dark with the view.
        constexpr wchar_t PageStyle[] =
            L"html{color-scheme:light dark}"
            L"body{margin:0;font:14px/1.4 'Segoe UI Variable Text','Segoe UI',sans-serif;color:#1b1b1b;background:#fff}"
            L".kp-head{padding:20px 24px 0}"
            L"h1{margin:0 0 18px;font:400 22px/28px 'Segoe UI Variable Display','Segoe UI',sans-serif;overflow-wrap:anywhere}"
            L".kp-from{display:flex;align-items:center;gap:12px}"
            L".kp-avatar{flex:none;box-sizing:border-box;width:40px;height:40px;border-radius:10px;"
            L"display:flex;align-items:center;justify-content:center;color:#fff;"
            L"font:600 17px 'Segoe UI Variable Display','Segoe UI',sans-serif}"
            L"img.kp-avatar{object-fit:contain;background:#fff}"
            L".kp-who{flex:1;min-width:0}"
            // One line each, as Gmail has them: short of room, the address
            // gives way first, then the name - cut with an ellipsis, whole on
            // hover - and a long To line is cut the same way.
            L".kp-line{display:flex;align-items:baseline;gap:5px;min-width:0}"
            L".kp-name,.kp-addr,.kp-to{min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}"
            // The name never shrinks for the address: shrinking at all - a
            // fraction of a pixel of its share - would cut it. Only alone
            // too long for the line is it cut.
            L".kp-name{flex:0 0 auto;max-width:100%;font-weight:600}"
            L".kp-addr{flex:0 1000 auto}"
            L".kp-addr,.kp-to,.kp-date,.kp-status{color:#5c5c5c;font-size:12px}"
            L".kp-date{flex:none;align-self:flex-start;margin-top:3px;white-space:nowrap}"
            L"iframe{display:block;box-sizing:border-box;width:calc(100% - 48px);height:100vh;margin:20px 24px 24px;border:0}"
            L".kp-status{margin:20px 24px 24px;font-size:14px}"
            L"@media (max-width:440px){.kp-head{padding-left:20px;padding-right:20px}"
            L"iframe{width:calc(100% - 40px);margin-left:20px;margin-right:20px}.kp-status{margin-left:20px;margin-right:20px}}"
            L"@media (prefers-color-scheme:dark){body{color:#fff;background:#2b2b2b}"
            L".kp-addr,.kp-to,.kp-date,.kp-status{color:#ffffffa6}}";

        bool StartsWithNoCase(std::wstring_view text, size_t at, std::wstring_view word)
        {
            return at + word.size() <= text.size() && _wcsnicmp(text.data() + at, word.data(), word.size()) == 0;
        }

        size_t FindNoCase(std::wstring_view text, std::wstring_view word, size_t from = 0)
        {
            for (size_t i = from; i + word.size() <= text.size(); ++i)
                if (StartsWithNoCase(text, i, word)) return i;
            return std::wstring_view::npos;
        }

        void CollectImages(Mime::Part const& part, std::vector<std::pair<std::wstring, std::wstring>>& out)
        {
            if (part.IsMultipart())
            {
                for (auto const& child : part.Children) CollectImages(child, out);
                return;
            }
            auto id = part.Find("content-id");
            if (!id || !part.ContentType.starts_with("image/")) return;

            std::wstring cid = Mime::DecodeHeader(*id);
            if (cid.size() >= 2 && cid.front() == L'<' && cid.back() == L'>') cid = cid.substr(1, cid.size() - 2);

            auto bytes = part.Decoded();
            if (bytes.empty() || bytes.size() > MaxInlineImage) return;
            auto type = Mime::ToText(part.ContentType, "utf-8");
            out.emplace_back(cid, L"data:" + type + L";base64," + Mime::ToText(Mime::EncodeBase64(bytes), "utf-8"));
        }

        void ReplaceAll(std::wstring& text, std::wstring const& from, std::wstring const& to)
        {
            for (size_t at = text.find(from); at != std::wstring::npos; at = text.find(from, at + to.size()))
                text.replace(at, from.size(), to);
        }

        bool IsUrlChar(wchar_t c)
        {
            return !iswspace(c) && c != L'<' && c != L'>' && c != L'"' && c != L'\'' && c != L')' && c != L']';
        }
    }

    std::wstring WatchWidthScript()
    {
        // Once per page: the frame marked as watched. The observer reports
        // the frame's size once laid out - fitted then too, as a fit asked for
        // just before may have met the old width - and again for every height
        // FrameHeightScript sets: only a new width is fitted again.
        return L"(() => { const frame = document.getElementById('kp-mail');"
               L" if (!frame || frame.kpWatched || typeof ResizeObserver !== 'function') return;"
               L" frame.kpWatched = true; let width = -1;"
               L" new ResizeObserver(() => { if (frame.clientWidth === width) return; width = frame.clientWidth; " +
               InMailFrame(FitWidthScript) + L"; " + std::wstring(FrameHeightScript) + L"; }).observe(frame); })()";
    }

    std::wstring InMailFrame(std::wstring_view script)
    {
        // An expression: without a statement's closing semicolon.
        while (!script.empty() && (script.back() == L';' || iswspace(script.back()))) script.remove_suffix(1);
        return L"(() => { const frame = document.getElementById('kp-mail'); const w = frame && frame.contentWindow; "
               L"if (!w || !frame.contentDocument) return null; "
               L"return ((document, window, getComputedStyle, matchMedia) => (" +
               std::wstring(script) +
               L"))(frame.contentDocument, w, (...a) => w.getComputedStyle(...a), q => w.matchMedia(q)); })()";
    }

    std::wstring Initial(std::wstring_view name)
    {
        for (wchar_t c : name)
            // Any script's letters, as Windows knows them - not only the C locale's.
            if (IsCharAlphaNumericW(c))
            {
                std::wstring letter(1, c);
                CharUpperBuffW(letter.data(), 1);
                return letter;
            }
        return L"?";
    }

    std::wstring AvatarColour(std::wstring_view address)
    {
        // Windows' own accent colours, deep enough for white on each.
        static constexpr wchar_t const* Colours[] = { L"#0f6cbd", L"#8764b8", L"#c239b3", L"#d13438", L"#ca5010",
                                                      L"#498205", L"#038387", L"#4f6bed", L"#881798", L"#986f0b",
                                                      L"#005b70", L"#e3008c" };
        uint32_t hash = 2166136261u;
        for (wchar_t c : address)
        {
            hash ^= static_cast<uint32_t>(towlower(c));
            hash *= 16777619u;
        }
        return Colours[hash % std::size(Colours)];
    }

    std::wstring ReadingPage(Heading const& heading, std::wstring const& mail, std::wstring const& status, bool remoteImages)
    {
        std::wstring page = std::wstring(L"<!doctype html><html><head><meta charset=\"utf-8\">") +
                            L"<meta http-equiv=\"Content-Security-Policy\" content=\"" +
                            (remoteImages ? PolicyWithImages : Policy) + L"\">" + L"<style>" + PageStyle +
                            L"</style></head><body><header class=\"kp-head\"><h1>" + Escape(heading.Subject) +
                            L"</h1><div class=\"kp-from\">";
        if (heading.Logo.starts_with(L"data:image/"))
            page += L"<img id=\"kp-avatar\" class=\"kp-avatar\" alt=\"\" src=\"" + Escape(heading.Logo) + L"\">";
        else
            page += L"<div id=\"kp-avatar\" class=\"kp-avatar\" style=\"background:" +
                    AvatarColour(heading.Address.empty() ? heading.Name : heading.Address) + L"\">" +
                    Escape(Initial(heading.Name)) + L"</div>";
        auto sender = heading.Address.empty() ? heading.Name : heading.Name + L" <" + heading.Address + L">";
        page += L"<div class=\"kp-who\"><div class=\"kp-line\" title=\"" + Escape(sender) + L"\"><span class=\"kp-name\">" +
                Escape(heading.Name) + L"</span>";
        if (!heading.Address.empty()) page += L"<span class=\"kp-addr\">&lt;" + Escape(heading.Address) + L"&gt;</span>";
        page += L"</div>";
        if (!heading.To.empty())
            page += L"<div class=\"kp-to\" title=\"" + Escape(heading.To) + L"\">" + Escape(heading.To) + L"</div>";
        page += L"</div>";
        if (!heading.Date.empty())
            page += L"<div class=\"kp-date\" title=\"" + Escape(heading.FullDate) + L"\">" + Escape(heading.Date) + L"</div>";
        page += L"</div></header>";
        if (!mail.empty())
            page += L"<iframe id=\"kp-mail\" name=\"kp-mail\" scrolling=\"no\" srcdoc=\"" + Escape(mail) + L"\"></iframe>";
        else
            page += L"<p class=\"kp-status\">" + Escape(status) + L"</p>";
        return page + L"</body></html>";
    }

    std::wstring Escape(std::wstring_view text)
    {
        std::wstring out;
        out.reserve(text.size());
        for (wchar_t c : text)
        {
            switch (c)
            {
            case L'&': out += L"&amp;"; break;
            case L'<': out += L"&lt;"; break;
            case L'>': out += L"&gt;"; break;
            case L'"': out += L"&quot;"; break;
            default: out.push_back(c);
            }
        }
        return out;
    }

    std::wstring TextToHtml(std::wstring_view text)
    {
        std::wstring out = L"<pre class=\"kp-text\">";
        size_t i = 0;
        while (i < text.size())
        {
            bool http = StartsWithNoCase(text, i, L"http://") || StartsWithNoCase(text, i, L"https://");
            bool www = !http && StartsWithNoCase(text, i, L"www.") && (i == 0 || !iswalnum(text[i - 1]));
            if (http || www)
            {
                size_t end = i;
                while (end < text.size() && IsUrlChar(text[end])) ++end;
                // Trailing punctuation belongs to the sentence, not the link.
                while (end > i && wcschr(L".,;:!?", text[end - 1])) --end;
                auto url = text.substr(i, end - i);
                std::wstring target = www ? L"https://" + std::wstring(url) : std::wstring(url);
                out += L"<a href=\"" + Escape(target) + L"\">" + Escape(url) + L"</a>";
                i = end;
                continue;
            }
            out += Escape(text.substr(i, 1));
            ++i;
        }
        return out + L"</pre>";
    }

    std::wstring InlineImages(Mime::Message const& message, std::wstring html)
    {
        std::vector<std::pair<std::wstring, std::wstring>> images;
        CollectImages(message.Root, images);
        for (auto const& [cid, uri] : images)
            ReplaceAll(html, L"cid:" + cid, uri);
        return html;
    }

    bool HasRemoteImages(Mime::Message const& message)
    {
        auto html = message.HtmlBody();
        if (!html) return false;
        auto body = html->Text();
        for (std::wstring_view mark : { L"src=\"http", L"src='http", L"src=http", L"url(http", L"url('http", L"url(\"http",
                                         L"background=\"http", L"url(&quot;http" })
            if (FindNoCase(body, mark) != std::wstring_view::npos) return true;
        return false;
    }

    std::wstring RemoveTrackers(std::wstring html)
    {
        // An attribute's value inside a tag, without quotes; empty if none.
        auto attribute = [](std::wstring_view tag, std::wstring_view name) -> std::wstring
        {
            for (size_t at = FindNoCase(tag, name); at != std::wstring_view::npos; at = FindNoCase(tag, name, at + 1))
            {
                // A whole attribute name, not the end of another one.
                if (at > 0 && !iswspace(tag[at - 1])) continue;
                size_t i = at + name.size();
                while (i < tag.size() && iswspace(tag[i])) ++i;
                if (i >= tag.size() || tag[i] != L'=') continue;
                ++i;
                while (i < tag.size() && iswspace(tag[i])) ++i;
                wchar_t quote = i < tag.size() && (tag[i] == L'"' || tag[i] == L'\'') ? tag[i++] : 0;
                size_t end = i;
                while (end < tag.size() && (quote ? tag[end] != quote : !iswspace(tag[end]) && tag[end] != L'>')) ++end;
                std::wstring value(tag.substr(i, end - i));
                for (auto& c : value) c = static_cast<wchar_t>(towlower(c));
                return value;
            }
            return {};
        };
        auto tiny = [](std::wstring const& value) { return value == L"0" || value == L"1" || value == L"0px" || value == L"1px"; };
        auto styled = [](std::wstring style, wchar_t const* property)
        {
            style.erase(std::remove_if(style.begin(), style.end(), iswspace), style.end());
            for (auto v : { L":0px", L":1px", L":0;", L":1;" })
                if (style.find(std::wstring(property) + v) != std::wstring::npos) return true;
            return style.ends_with(std::wstring(property) + L":0") || style.ends_with(std::wstring(property) + L":1");
        };

        std::wstring out;
        size_t from = 0;
        for (size_t at = FindNoCase(html, L"<img"); at != std::wstring::npos; at = FindNoCase(html, L"<img", at + 4))
        {
            auto end = html.find(L'>', at);
            if (end == std::wstring::npos) break;
            std::wstring_view tag(html.data() + at, end - at + 1);
            auto style = attribute(tag, L"style");
            bool hidden = style.find(L"display:none") != std::wstring::npos || style.find(L"display: none") != std::wstring::npos ||
                          style.find(L"visibility:hidden") != std::wstring::npos;
            bool pixel = (tiny(attribute(tag, L"width")) && tiny(attribute(tag, L"height"))) ||
                         (styled(style, L"width") && styled(style, L"height"));
            if (!hidden && !pixel) continue;
            out.append(html, from, at - from);
            from = end + 1;
            at = end - 3; // the next search starts right after this tag
        }
        out.append(html, from, std::wstring::npos);
        return out;
    }

    namespace
    {
        /// The answer's panel; and the quote of the message answered, as the
        /// common mail programs mark it, out of sight - it follows in full.
        constexpr wchar_t ReplyStyle[] =
            L".kp-reply{margin:0 0 18px;padding:10px 16px 12px;border-left:3px solid #c8c6c4;background:#f7f7f7;"
            L"border-radius:4px}"
            L".kp-reply-head{font-size:12px;color:#5c5c5c;margin-bottom:6px}"
            L".kp-reply .gmail_quote,.kp-reply .gmail_attr,.kp-reply .kp-quote,.kp-reply blockquote[type=cite],"
            L".kp-reply .moz-cite-prefix,.kp-reply .yahoo_quoted,.kp-reply #divRplyFwdMsg,.kp-reply #divRplyFwdMsg~*,"
            L".kp-reply hr:has(+#divRplyFwdMsg),.kp-reply #appendonsend~*{display:none}"
            L"hr.kp-reply-sep{border:0;border-top:1px solid #e1e1e1;margin:0 0 18px}";

        /// What is inside a document's body - all of it, without one.
        std::wstring InsideBody(std::wstring const& html)
        {
            auto open = FindNoCase(html, L"<body");
            if (open == std::wstring::npos) return html;
            auto start = html.find(L'>', open);
            if (start == std::wstring::npos) return html;
            auto end = FindNoCase(html, L"</body", start);
            return html.substr(start + 1, end == std::wstring::npos ? std::wstring::npos : end - start - 1);
        }

        /// A plain-text answer up to its quote: the first line that starts
        /// with ">", and the "... wrote:" line before it.
        std::wstring OwnText(std::wstring text)
        {
            size_t at = 0;
            while (at < text.size())
            {
                auto end = text.find(L'\n', at);
                auto line = text.substr(at, end == std::wstring::npos ? std::wstring::npos : end - at);
                if (line.starts_with(L">"))
                {
                    text.resize(at);
                    // "On ..., ... wrote:" before it goes too.
                    while (!text.empty() && (text.back() == L'\n' || text.back() == L'\r')) text.pop_back();
                    auto last = text.rfind(L'\n');
                    auto previous = text.substr(last == std::wstring::npos ? 0 : last + 1);
                    while (!previous.empty() && iswspace(previous.back())) previous.pop_back();
                    if (previous.ends_with(L":")) text.resize(last == std::wstring::npos ? 0 : last);
                    break;
                }
                if (end == std::wstring::npos) break;
                at = end + 1;
            }
            return text;
        }
    }

    std::wstring WithReply(std::wstring page, Mime::Message const& reply, std::wstring const& heading, bool remoteImages)
    {
        std::wstring body;
        if (auto html = reply.HtmlBody())
        {
            body = InlineImages(reply, InsideBody(html->Text()));
            if (remoteImages) body = RemoveTrackers(std::move(body));
        }
        else if (auto plain = reply.TextBody())
        {
            body = TextToHtml(OwnText(plain->Text()));
        }
        std::wstring block = std::wstring(L"<style>") + ReplyStyle + L"</style><div class=\"kp-reply\"><div class=\"kp-reply-head\">" +
                             Escape(heading) + L"</div>" + body + L"</div><hr class=\"kp-reply-sep\">";

        // At the start of the page's body - or of the page, without one.
        auto open = FindNoCase(page, L"<body");
        size_t at = open == std::wstring::npos ? std::wstring::npos : page.find(L'>', open);
        if (at == std::wstring::npos)
        {
            auto head = FindNoCase(page, L"</head>");
            at = head == std::wstring::npos ? std::wstring::npos : head + 6;
        }
        if (at == std::wstring::npos) return block + page;
        page.insert(at + 1, block);
        return page;
    }

    std::wstring ReadingHtml(Mime::Message const& message, bool remoteImages)
    {
        // Held back, a picture from the internet leaves its room empty -
        // not the browser's broken-picture sign.
        std::wstring style = Style;
        if (!remoteImages) style += L"img[src^=\"http\" i]{visibility:hidden}";
        std::wstring head = std::wstring(L"<meta charset=\"utf-8\">") +
                            L"<meta http-equiv=\"Content-Security-Policy\" content=\"" +
                            (remoteImages ? PolicyWithImages : Policy) + L"\">" +
                            L"<base target=\"_blank\"><style>" + style + L"</style>";

        if (auto html = message.HtmlBody())
        {
            std::wstring body = html->Text();

            // Pictures that travel in the message, referred to by Content-ID.
            body = InlineImages(message, std::move(body));
            // Those from the internet, when shown: without the ones that only
            // tell the sender it was opened.
            if (remoteImages) body = RemoveTrackers(std::move(body));

            // The policy goes first in the head, before anything of the
            // message's own; a document without a head gets one.
            auto headAt = FindNoCase(body, L"<head");
            if (headAt != std::wstring::npos && (headAt + 5 >= body.size() || body[headAt + 5] == L'>' || iswspace(body[headAt + 5])))
            {
                auto close = body.find(L'>', headAt);
                if (close != std::wstring::npos)
                {
                    body.insert(close + 1, head);
                    return body;
                }
            }
            return L"<!doctype html><html><head>" + head + L"</head><body>" + body + L"</body></html>";
        }

        std::wstring text;
        if (auto plain = message.TextBody())
            text = plain->Text();
        return L"<!doctype html><html><head>" + head + L"</head><body>" + TextToHtml(text) + L"</body></html>";
    }
}
