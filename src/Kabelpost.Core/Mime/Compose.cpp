#include "pch.h"
#include "Mime/Compose.h"
#include "Json.h"
#include "Render/ReadingHtml.h"

#include <ctime>
#include <random>

namespace Kabelpost::Core::Mime
{
    namespace
    {
        using Json::ToUtf8;

        constexpr size_t MaxLine = 76;

        std::string RandomHex(size_t bytes)
        {
            // std::random_device is the CRT's rand_s: the system's own
            // random numbers, so ids and boundaries cannot be guessed.
            static constexpr char Digits[] = "0123456789abcdef";
            std::random_device random;
            std::string out;
            for (size_t i = 0; i < bytes; ++i)
            {
                auto b = random() & 0xFF;
                out.push_back(Digits[b >> 4]);
                out.push_back(Digits[b & 15]);
            }
            return out;
        }

        bool IsAsciiPrintable(std::string_view s)
        {
            return std::all_of(s.begin(), s.end(), [](char c) { return c >= 32 && c < 127; });
        }

        bool IsAscii(std::wstring_view s)
        {
            return std::all_of(s.begin(), s.end(), [](wchar_t c) { return c < 128; });
        }

        std::wstring Lower(std::wstring_view s)
        {
            std::wstring out(s);
            for (auto& c : out) c = static_cast<wchar_t>(towlower(c));
            return out;
        }

        bool StartsWithNoCase(std::wstring_view text, size_t at, std::wstring_view word)
        {
            return at + word.size() <= text.size() && _wcsnicmp(text.data() + at, word.data(), word.size()) == 0;
        }

        /// "Name: value", folded at spaces to keep lines short (RFC 5322
        /// 2.2.3). Encoded words are separated by spaces, so they fold too.
        std::string HeaderLine(std::string_view name, std::string_view value)
        {
            std::string out(name);
            out += ": ";
            size_t lineLength = out.size();
            size_t at = 0;
            while (at < value.size())
            {
                auto space = value.find(' ', at + 1);
                auto word = value.substr(at, space == std::string_view::npos ? std::string_view::npos : space - at);
                if (lineLength + word.size() > 78 && lineLength > name.size() + 2 && word.starts_with(' '))
                {
                    out += "\r\n";
                    lineLength = 0;
                }
                out += word;
                lineLength += word.size();
                at += word.size();
            }
            return out + "\r\n";
        }

        std::string Base64Lines(std::string_view bytes)
        {
            auto encoded = EncodeBase64(bytes);
            std::string out;
            out.reserve(encoded.size() + encoded.size() / MaxLine * 2 + 2);
            for (size_t i = 0; i < encoded.size(); i += MaxLine)
            {
                out.append(encoded, i, MaxLine);
                out += "\r\n";
            }
            return out;
        }

        /// A MIME parameter: quoted ASCII, or RFC 2231's charset form.
        std::string Parameter(std::string_view name, std::wstring_view value)
        {
            auto utf8 = ToUtf8(value);
            if (IsAscii(value) && IsAsciiPrintable(utf8))
            {
                std::string quoted;
                for (char c : utf8)
                {
                    if (c == '"' || c == '\\') quoted.push_back('\\');
                    quoted.push_back(c);
                }
                return std::string(name) + "=\"" + quoted + "\"";
            }
            static constexpr char Digits[] = "0123456789ABCDEF";
            std::string encoded = std::string(name) + "*=utf-8''";
            for (unsigned char c : utf8)
            {
                if (isalnum(c) || strchr("!#$&+-.^_`|~", c)) encoded.push_back(static_cast<char>(c));
                else
                {
                    encoded.push_back('%');
                    encoded.push_back(Digits[c >> 4]);
                    encoded.push_back(Digits[c & 15]);
                }
            }
            return encoded;
        }

        std::string Boundary()
        {
            // "=_" cannot occur in quoted-printable or base64 content.
            return "=_kp_" + RandomHex(12);
        }

        struct Built
        {
            /// Content-Type and the rest of the part's own headers.
            std::string Headers;
            std::string Body;
        };

        std::string Serialize(Built const& part)
        {
            return part.Headers + "\r\n" + part.Body;
        }

        Built Multipart(std::string const& subtype, std::vector<Built> const& parts)
        {
            auto boundary = Boundary();
            Built built;
            built.Headers = "Content-Type: multipart/" + subtype + "; boundary=\"" + boundary + "\"\r\n";
            for (auto const& part : parts)
                built.Body += "--" + boundary + "\r\n" + Serialize(part) + (part.Body.ends_with("\r\n") ? "" : "\r\n");
            built.Body += "--" + boundary + "--\r\n";
            return built;
        }

        Built TextPart(std::string const& subtype, std::wstring_view text)
        {
            Built built;
            built.Headers = "Content-Type: text/" + subtype + "; charset=utf-8\r\n"
                            "Content-Transfer-Encoding: quoted-printable\r\n";
            built.Body = EncodeQuotedPrintable(ToUtf8(text));
            if (!built.Body.ends_with("\r\n")) built.Body += "\r\n";
            return built;
        }

        struct InlineImage
        {
            std::string ContentType;
            std::string ContentId;
            std::string Bytes;
        };

        /// data: URIs in src attributes become cid: references to parts.
        std::wstring ExtractImages(std::wstring html, std::string const& domain, std::vector<InlineImage>& images)
        {
            size_t at = 0;
            while ((at = html.find(L"data:image/", at)) != std::wstring::npos)
            {
                auto comma = html.find(L',', at);
                auto meta = comma == std::wstring::npos ? std::wstring() : html.substr(at + 5, comma - at - 5);
                auto semicolon = meta.find(L';');
                if (comma == std::wstring::npos || semicolon == std::wstring::npos || meta.substr(semicolon) != L";base64")
                {
                    at += 11;
                    continue;
                }
                size_t end = comma + 1;
                while (end < html.size() && (iswalnum(html[end]) || html[end] == L'+' || html[end] == L'/' ||
                                             html[end] == L'=' || iswspace(html[end])))
                    ++end;
                InlineImage image;
                image.ContentType = ToUtf8(meta.substr(0, semicolon));
                image.Bytes = DecodeBase64(ToUtf8(html.substr(comma + 1, end - comma - 1)));
                image.ContentId = "img" + std::to_string(images.size() + 1) + "." + RandomHex(8) + "@" + domain;
                auto reference = L"cid:" + Json::FromUtf8(image.ContentId);
                html.replace(at, end - at, reference);
                at += reference.size();
                images.push_back(std::move(image));
            }
            return html;
        }

        std::wstring AsDocument(std::wstring const& html)
        {
            auto start = html.find_first_not_of(L" \t\r\n");
            if (start != std::wstring::npos &&
                (StartsWithNoCase(html, start, L"<!doctype") || StartsWithNoCase(html, start, L"<html")))
                return html;
            return L"<!DOCTYPE html><html><head><meta charset=\"utf-8\"></head><body>" + html + L"</body></html>";
        }

        std::string DomainOf(std::wstring_view address)
        {
            auto at = address.rfind(L'@');
            auto domain = at == std::wstring_view::npos ? std::wstring(L"kabelpost.invalid") : std::wstring(address.substr(at + 1));
            return ToUtf8(domain);
        }

        /// Nothing that could end a header line early.
        std::string Clean(std::string text)
        {
            text.erase(std::remove_if(text.begin(), text.end(), [](char c) { return c == '\r' || c == '\n' || c == '\0'; }),
                       text.end());
            return text;
        }

        std::string AddressList(std::vector<Address> const& addresses)
        {
            std::string out;
            for (auto const& a : addresses)
            {
                if (!out.empty()) out += ", ";
                out += FormatAddress(a);
            }
            return out;
        }

        // ------------------------------------------------------------ HTML

        /// One tag: its name in lower case, whether it closes, its
        /// attributes' text, and where it ends.
        struct Tag
        {
            std::wstring Name;
            bool Closing{ false };
            std::wstring Attributes;
            size_t End{ 0 };
        };

        std::optional<Tag> ReadTag(std::wstring_view html, size_t at)
        {
            // at is on '<'. Quotes in attributes may hold '>'.
            Tag tag;
            size_t i = at + 1;
            if (i < html.size() && html[i] == L'/')
            {
                tag.Closing = true;
                ++i;
            }
            size_t nameStart = i;
            while (i < html.size() && (iswalnum(html[i]) || html[i] == L'-' || html[i] == L':')) ++i;
            if (i == nameStart) return std::nullopt;
            tag.Name = Lower(html.substr(nameStart, i - nameStart));
            size_t attrStart = i;
            wchar_t quote = 0;
            while (i < html.size())
            {
                wchar_t c = html[i];
                if (quote)
                {
                    if (c == quote) quote = 0;
                }
                else if (c == L'"' || c == L'\'')
                {
                    quote = c;
                }
                else if (c == L'>')
                {
                    break;
                }
                ++i;
            }
            tag.Attributes = std::wstring(html.substr(attrStart, i - attrStart));
            tag.End = i < html.size() ? i + 1 : html.size();
            return tag;
        }

        struct Attribute
        {
            std::wstring Name;
            std::wstring Text; // the whole "name=value", as written
            std::wstring Value;
        };

        std::vector<Attribute> ParseAttributes(std::wstring_view text)
        {
            std::vector<Attribute> out;
            size_t i = 0;
            while (i < text.size())
            {
                while (i < text.size() && (iswspace(text[i]) || text[i] == L'/')) ++i;
                size_t start = i;
                while (i < text.size() && !iswspace(text[i]) && text[i] != L'=' && text[i] != L'/') ++i;
                if (i == start) break;
                Attribute a;
                a.Name = Lower(text.substr(start, i - start));
                size_t j = i;
                while (j < text.size() && iswspace(text[j])) ++j;
                if (j < text.size() && text[j] == L'=')
                {
                    ++j;
                    while (j < text.size() && iswspace(text[j])) ++j;
                    if (j < text.size() && (text[j] == L'"' || text[j] == L'\''))
                    {
                        wchar_t q = text[j];
                        auto close = text.find(q, j + 1);
                        if (close == std::wstring_view::npos) close = text.size();
                        a.Value = std::wstring(text.substr(j + 1, close - j - 1));
                        i = std::min(close + 1, text.size());
                    }
                    else
                    {
                        size_t v = j;
                        while (j < text.size() && !iswspace(text[j])) ++j;
                        a.Value = std::wstring(text.substr(v, j - v));
                        i = j;
                    }
                }
                a.Text = std::wstring(text.substr(start, i - start));
                out.push_back(std::move(a));
            }
            return out;
        }

        std::wstring DecodeEntity(std::wstring_view entity)
        {
            static const std::pair<std::wstring_view, std::wstring_view> Named[] = {
                { L"nbsp", L" " }, { L"amp", L"&" }, { L"lt", L"<" }, { L"gt", L">" }, { L"quot", L"\"" },
                { L"apos", L"'" }, { L"copy", L"©" }, { L"reg", L"®" }, { L"hellip", L"…" },
                { L"mdash", L"—" }, { L"ndash", L"–" }, { L"lsquo", L"‘" }, { L"rsquo", L"’" },
                { L"ldquo", L"“" }, { L"rdquo", L"”" }, { L"euro", L"€" }, { L"bull", L"•" },
            };
            if (!entity.empty() && entity[0] == L'#')
            {
                bool hex = entity.size() > 1 && (entity[1] == L'x' || entity[1] == L'X');
                unsigned long code = std::wcstoul(std::wstring(entity.substr(hex ? 2 : 1)).c_str(), nullptr, hex ? 16 : 10);
                if (code == 0 || code > 0x10FFFF) return L"";
                if (code < 0x10000) return std::wstring(1, static_cast<wchar_t>(code));
                code -= 0x10000;
                return { static_cast<wchar_t>(0xD800 + (code >> 10)), static_cast<wchar_t>(0xDC00 + (code & 0x3FF)) };
            }
            for (auto const& [name, value] : Named)
                if (entity == name) return std::wstring(value);
            return std::wstring(L"&") + std::wstring(entity) + L";";
        }

        /// Writes plain text line by line, with "> " before each line of a
        /// quote.
        class PlainWriter
        {
        public:
            int Quote{ 0 };

            void Put(wchar_t c)
            {
                if (c == L'\n')
                {
                    if (m_lineEmpty && Quote > 0) m_out += std::wstring(Quote, L'>');
                    m_out.push_back(L'\n');
                    m_lineEmpty = true;
                    ++m_newlines;
                    m_space = false;
                    return;
                }
                if (m_lineEmpty && Quote > 0) m_out += std::wstring(Quote, L'>') + L" ";
                m_lineEmpty = false;
                m_newlines = 0;
                m_out.push_back(c);
            }

            void Text(std::wstring_view text, bool pre)
            {
                for (wchar_t c : text)
                {
                    if (pre)
                    {
                        if (c != L'\r') Put(c);
                        continue;
                    }
                    if (iswspace(c) && c != L' ')
                    {
                        m_space = !m_lineEmpty;
                        continue;
                    }
                    if (m_space)
                    {
                        Put(L' ');
                        m_space = false;
                    }
                    Put(c == L' ' ? L' ' : c);
                }
            }

            /// At least this many line ends here: 1 for a new line, 2 for a
            /// blank line between paragraphs. Nothing at the very start.
            void Break(int lines)
            {
                m_space = false;
                if (m_out.empty()) return;
                if (!m_lineEmpty) m_newlines = 0;
                while (m_newlines < lines) Put(L'\n');
            }

            std::wstring Finish()
            {
                // Trailing spaces off each line, no more than one blank line
                // in a row, nothing blank at either end.
                std::wstring out;
                size_t blank = 0;
                size_t start = 0;
                while (start <= m_out.size())
                {
                    auto end = m_out.find(L'\n', start);
                    if (end == std::wstring::npos) end = m_out.size();
                    auto line = m_out.substr(start, end - start);
                    while (!line.empty() && line.back() == L' ') line.pop_back();
                    bool isBlank = line.find_first_not_of(L'>') == std::wstring::npos;
                    if (isBlank) ++blank;
                    else blank = 0;
                    if (!(isBlank && (blank > 1 || out.empty())))
                    {
                        out += line;
                        out += L'\n';
                    }
                    start = end + 1;
                }
                // Blank lines at the end, quoted ones too.
                for (;;)
                {
                    while (!out.empty() && out.back() == L'\n') out.pop_back();
                    auto lineStart = out.rfind(L'\n');
                    lineStart = lineStart == std::wstring::npos ? 0 : lineStart + 1;
                    if (lineStart == out.size() || out.find_first_not_of(L'>', lineStart) != std::wstring::npos) break;
                    out.erase(lineStart);
                }
                return out;
            }

        private:
            std::wstring m_out;
            bool m_lineEmpty{ true };
            bool m_space{ false };
            int m_newlines{ 0 };
        };

        bool OneOf(std::wstring const& name, std::initializer_list<wchar_t const*> names)
        {
            for (auto n : names)
                if (name == n) return true;
            return false;
        }

        std::wstring AddressKey(std::wstring_view address)
        {
            return Lower(address);
        }
    }

    // ---------------------------------------------------------------- encoding

    std::string EncodeQuotedPrintable(std::string_view bytes)
    {
        static constexpr char Digits[] = "0123456789ABCDEF";
        std::string out;
        out.reserve(bytes.size() * 11 / 10 + 16);
        size_t lineLength = 0;

        auto emit = [&](std::string_view token)
        {
            // A soft line break keeps lines within 76 characters.
            if (lineLength + token.size() > MaxLine - 1)
            {
                out += "=\r\n";
                lineLength = 0;
            }
            out += token;
            lineLength += token.size();
        };

        for (size_t i = 0; i < bytes.size(); ++i)
        {
            unsigned char c = static_cast<unsigned char>(bytes[i]);
            if (c == '\r' && i + 1 < bytes.size() && bytes[i + 1] == '\n') continue;
            if (c == '\n')
            {
                out += "\r\n";
                lineLength = 0;
                continue;
            }
            bool atLineEnd = i + 1 == bytes.size() || bytes[i + 1] == '\n' || bytes[i + 1] == '\r';
            bool literal = (c >= 33 && c <= 126 && c != '=') || ((c == ' ' || c == '\t') && !atLineEnd);
            // A dot alone at a line's start reads as the end of SMTP's DATA
            // to anything that forgets to stuff it.
            if (c == '.' && lineLength == 0) literal = false;
            if (literal)
            {
                char text[2] = { static_cast<char>(c), 0 };
                emit(text);
            }
            else
            {
                char text[4] = { '=', Digits[c >> 4], Digits[c & 15], 0 };
                emit(text);
            }
        }
        return out;
    }

    std::string EncodeHeaderText(std::wstring_view text)
    {
        auto utf8 = ToUtf8(text);
        if (IsAsciiPrintable(utf8) && utf8.find("=?") == std::string::npos)
        {
            bool longWord = false;
            size_t run = 0;
            for (char c : utf8)
            {
                run = c == ' ' ? 0 : run + 1;
                if (run > 70) longWord = true;
            }
            if (!longWord) return utf8;
        }

        // Base64 encoded words of at most 75 characters, never splitting
        // a character's bytes between two words.
        std::string out;
        size_t at = 0;
        while (at < utf8.size())
        {
            size_t end = std::min(at + 45, utf8.size());
            while (end > at + 1 && end < utf8.size() && (static_cast<unsigned char>(utf8[end]) & 0xC0) == 0x80) --end;
            if (!out.empty()) out += ' ';
            out += "=?utf-8?B?" + EncodeBase64(std::string_view(utf8).substr(at, end - at)) + "?=";
            at = end;
        }
        return out;
    }

    std::string FormatAddress(Address const& address)
    {
        auto addr = ToUtf8(address.Address);
        addr.erase(std::remove_if(addr.begin(), addr.end(), [](char c) { return c >= 0 && c < 32; }), addr.end());
        if (address.Name.empty()) return addr;
        std::string name;
        if (!IsAscii(address.Name))
        {
            name = EncodeHeaderText(address.Name);
        }
        else
        {
            auto ascii = ToUtf8(address.Name);
            bool special = ascii.find_first_of("()<>[]:;@\\,.\"") != std::string::npos ||
                           ascii.find("=?") != std::string::npos;
            if (special)
            {
                name = "\"";
                for (char c : ascii)
                {
                    if (c == '"' || c == '\\') name.push_back('\\');
                    name.push_back(c);
                }
                name += "\"";
            }
            else
            {
                name = ascii;
            }
        }
        return name + " <" + addr + ">";
    }

    std::string FormatDate(long long unixSeconds, int utcOffsetMinutes)
    {
        static constexpr char const* Days[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
        static constexpr char const* Months[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                                  "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
        __time64_t local = unixSeconds + utcOffsetMinutes * 60LL;
        tm t{};
        _gmtime64_s(&t, &local);
        int offset = std::abs(utcOffsetMinutes);
        char text[64];
        sprintf_s(text, "%s, %d %s %d %02d:%02d:%02d %c%02d%02d", Days[t.tm_wday], t.tm_mday, Months[t.tm_mon],
                  t.tm_year + 1900, t.tm_hour, t.tm_min, t.tm_sec, utcOffsetMinutes < 0 ? '-' : '+', offset / 60,
                  offset % 60);
        return text;
    }

    std::string MakeMessageId(std::wstring_view fromAddress)
    {
        return "<" + RandomHex(16) + "@" + DomainOf(fromAddress) + ">";
    }

    std::string GuessContentType(std::wstring_view fileName)
    {
        static const std::pair<std::wstring_view, char const*> Types[] = {
            { L".pdf", "application/pdf" }, { L".png", "image/png" }, { L".jpg", "image/jpeg" },
            { L".jpeg", "image/jpeg" }, { L".gif", "image/gif" }, { L".webp", "image/webp" },
            { L".heic", "image/heic" }, { L".svg", "image/svg+xml" }, { L".txt", "text/plain" },
            { L".csv", "text/csv" }, { L".htm", "text/html" }, { L".html", "text/html" },
            { L".ics", "text/calendar" }, { L".vcf", "text/vcard" }, { L".zip", "application/zip" },
            { L".7z", "application/x-7z-compressed" }, { L".json", "application/json" },
            { L".xml", "application/xml" }, { L".doc", "application/msword" },
            { L".docx", "application/vnd.openxmlformats-officedocument.wordprocessingml.document" },
            { L".xls", "application/vnd.ms-excel" },
            { L".xlsx", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet" },
            { L".ppt", "application/vnd.ms-powerpoint" },
            { L".pptx", "application/vnd.openxmlformats-officedocument.presentationml.presentation" },
            { L".odt", "application/vnd.oasis.opendocument.text" }, { L".mp3", "audio/mpeg" },
            { L".mp4", "video/mp4" }, { L".mov", "video/quicktime" }, { L".eml", "message/rfc822" },
        };
        auto dot = fileName.rfind(L'.');
        if (dot != std::wstring_view::npos)
        {
            auto extension = Lower(fileName.substr(dot));
            for (auto const& [ext, type] : Types)
                if (extension == ext) return type;
        }
        return "application/octet-stream";
    }

    // ---------------------------------------------------------------- the message

    std::vector<std::string> Recipients(Outgoing const& mail)
    {
        std::vector<std::string> out;
        std::set<std::wstring> seen;
        for (auto const* list : { &mail.To, &mail.Cc, &mail.Bcc })
            for (auto const& a : *list)
                if (!a.Address.empty() && seen.insert(AddressKey(a.Address)).second)
                    out.push_back(ToUtf8(a.Address));
        return out;
    }

    std::string Compose(Outgoing const& mail, bool withBcc)
    {
        std::string headers;
        headers += HeaderLine("Date", FormatDate(mail.Date ? mail.Date : static_cast<long long>(time(nullptr)), mail.UtcOffsetMinutes));
        headers += HeaderLine("From", FormatAddress(mail.From));
        if (!mail.ReplyTo.empty()) headers += HeaderLine("Reply-To", AddressList(mail.ReplyTo));
        if (!mail.To.empty()) headers += HeaderLine("To", AddressList(mail.To));
        if (!mail.Cc.empty()) headers += HeaderLine("Cc", AddressList(mail.Cc));
        if (withBcc && !mail.Bcc.empty()) headers += HeaderLine("Bcc", AddressList(mail.Bcc));
        if (mail.To.empty() && mail.Cc.empty()) headers += "To: undisclosed-recipients:;\r\n";
        headers += HeaderLine("Subject", EncodeHeaderText(mail.Subject));
        headers += HeaderLine("Message-ID", mail.MessageId.empty() ? MakeMessageId(mail.From.Address) : Clean(mail.MessageId));
        if (!mail.InReplyTo.empty()) headers += HeaderLine("In-Reply-To", Clean(mail.InReplyTo));
        if (!mail.References.empty()) headers += HeaderLine("References", Clean(mail.References));
        headers += "MIME-Version: 1.0\r\n";

        // Text, or text and HTML side by side; the HTML's pictures beside
        // it (related); the attachments around both (mixed).
        Built body;
        if (mail.Html.empty())
        {
            body = TextPart("plain", mail.Text);
        }
        else
        {
            std::vector<InlineImage> images;
            auto html = ExtractImages(mail.Html, DomainOf(mail.From.Address), images);
            auto text = mail.Text.empty() ? HtmlToPlainText(html) : mail.Text;
            body = Multipart("alternative", { TextPart("plain", text), TextPart("html", AsDocument(html)) });
            if (!images.empty())
            {
                std::vector<Built> related{ body };
                for (auto const& image : images)
                {
                    Built part;
                    part.Headers = "Content-Type: " + image.ContentType + "\r\n" +
                                   "Content-Transfer-Encoding: base64\r\n" +
                                   "Content-ID: <" + image.ContentId + ">\r\n" +
                                   "Content-Disposition: inline\r\n";
                    part.Body = Base64Lines(image.Bytes);
                    related.push_back(std::move(part));
                }
                body = Multipart("related", related);
            }
        }

        if (!mail.Attachments.empty())
        {
            std::vector<Built> mixed{ body };
            for (auto const& attachment : mail.Attachments)
            {
                auto type = attachment.ContentType.empty() ? GuessContentType(attachment.FileName) : attachment.ContentType;
                Built part;
                // The name in both places and both forms: RFC 2231 for those
                // who read it, an encoded word for those who do not.
                auto name = IsAscii(attachment.FileName) ? Parameter("name", attachment.FileName)
                                                         : "name=\"" + EncodeHeaderText(attachment.FileName) + "\"";
                part.Headers = "Content-Type: " + type + ";\r\n " + name + "\r\n" +
                               "Content-Transfer-Encoding: base64\r\n" +
                               "Content-Disposition: attachment;\r\n " + Parameter("filename", attachment.FileName) + "\r\n";
                part.Body = Base64Lines(attachment.Bytes);
                mixed.push_back(std::move(part));
            }
            body = Multipart("mixed", mixed);
        }

        return headers + Serialize(body);
    }

    // ---------------------------------------------------------------- HTML to text

    std::wstring HtmlToPlainText(std::wstring_view html)
    {
        PlainWriter out;
        std::vector<int> lists; // 0 for a bulleted list, else the next number
        std::wstring href;
        size_t linkTextStart = 0;
        std::wstring linkText;
        bool inLink = false;
        int pre = 0;

        size_t i = 0;
        while (i < html.size())
        {
            wchar_t c = html[i];
            if (c == L'<')
            {
                if (StartsWithNoCase(html, i, L"<!--"))
                {
                    auto end = html.find(L"-->", i);
                    i = end == std::wstring_view::npos ? html.size() : end + 3;
                    continue;
                }
                auto tag = ReadTag(html, i);
                if (!tag)
                {
                    out.Text(L"<", pre > 0);
                    ++i;
                    continue;
                }
                i = tag->End;
                auto const& name = tag->Name;

                // Elements whose content is not text.
                if (!tag->Closing && OneOf(name, { L"style", L"script", L"head", L"title" }))
                {
                    std::wstring close = L"</" + name;
                    size_t at = i;
                    while (at < html.size() && !StartsWithNoCase(html, at, close)) ++at;
                    auto end = html.find(L'>', at);
                    i = end == std::wstring_view::npos ? html.size() : end + 1;
                    continue;
                }

                if (name == L"br")
                {
                    out.Break(0);
                    out.Put(L'\n');
                }
                else if (OneOf(name, { L"p", L"h1", L"h2", L"h3", L"h4", L"h5", L"h6", L"table" }))
                {
                    out.Break(2);
                }
                else if (name == L"blockquote")
                {
                    // A blank line on either side, outside the quote.
                    out.Break(tag->Closing ? 1 : 2);
                    out.Quote += tag->Closing ? -1 : 1;
                    out.Quote = std::max(out.Quote, 0);
                    if (tag->Closing) out.Break(2);
                }
                else if (name == L"pre")
                {
                    out.Break(1);
                    pre += tag->Closing ? -1 : 1;
                    pre = std::max(pre, 0);
                }
                else if (name == L"ul" || name == L"ol")
                {
                    out.Break(1);
                    if (tag->Closing)
                    {
                        if (!lists.empty()) lists.pop_back();
                    }
                    else
                    {
                        lists.push_back(name == L"ol" ? 1 : 0);
                    }
                }
                else if (name == L"li")
                {
                    out.Break(1);
                    if (!tag->Closing)
                    {
                        auto depth = lists.empty() ? 0 : lists.size() - 1;
                        out.Text(std::wstring(depth * 2, L' '), false);
                        if (!lists.empty() && lists.back() > 0) out.Text(std::to_wstring(lists.back()++) + L". ", true);
                        else out.Text(L"- ", true);
                    }
                }
                else if (name == L"hr")
                {
                    out.Break(1);
                    out.Text(L"----------", true);
                    out.Break(1);
                }
                else if (OneOf(name, { L"div", L"tr", L"section", L"article", L"header", L"footer", L"dt", L"dd" }))
                {
                    out.Break(1);
                }
                else if (name == L"td" || name == L"th")
                {
                    if (!tag->Closing) out.Text(L" ", false);
                }
                else if (name == L"a")
                {
                    if (!tag->Closing)
                    {
                        href.clear();
                        for (auto const& a : ParseAttributes(tag->Attributes))
                            if (a.Name == L"href") href = a.Value;
                        inLink = true;
                        linkText.clear();
                        linkTextStart = i;
                    }
                    else if (inLink)
                    {
                        inLink = false;
                        // The address after the words, unless the words are
                        // the address.
                        auto text = linkText;
                        text.erase(std::remove_if(text.begin(), text.end(), iswspace), text.end());
                        bool web = StartsWithNoCase(href, 0, L"http://") || StartsWithNoCase(href, 0, L"https://");
                        if (web && !text.empty() && text != href && L"https://" + text != href &&
                            L"http://" + text != href && text + L"/" != href)
                            out.Text(L" <" + href + L">", true);
                    }
                }
                (void)linkTextStart;
                continue;
            }

            std::wstring piece;
            if (c == L'&')
            {
                auto end = html.find(L';', i);
                if (end != std::wstring_view::npos && end - i <= 10)
                {
                    piece = DecodeEntity(html.substr(i + 1, end - i - 1));
                    i = end + 1;
                }
                else
                {
                    piece = L"&";
                    ++i;
                }
            }
            else
            {
                auto next = html.find_first_of(L"<&", i);
                if (next == std::wstring_view::npos) next = html.size();
                piece = std::wstring(html.substr(i, next - i));
                i = next;
            }
            if (inLink) linkText += piece;
            out.Text(piece, pre > 0);
        }
        return out.Finish();
    }

    // ---------------------------------------------------------------- replies

    std::wstring ReplySubject(std::wstring_view subject)
    {
        auto trimmed = std::wstring(subject);
        auto start = trimmed.find_first_not_of(L" \t");
        trimmed = start == std::wstring::npos ? L"" : trimmed.substr(start);
        for (auto prefix : { L"re:", L"sv:", L"aw:", L"vs:", L"antw:" })
            if (StartsWithNoCase(trimmed, 0, prefix)) return trimmed;
        return L"Re: " + trimmed;
    }

    std::wstring ForwardSubject(std::wstring_view subject)
    {
        auto trimmed = std::wstring(subject);
        auto start = trimmed.find_first_not_of(L" \t");
        trimmed = start == std::wstring::npos ? L"" : trimmed.substr(start);
        for (auto prefix : { L"fwd:", L"fw:", L"vb:", L"wg:", L"tr:", L"vs:" })
            if (StartsWithNoCase(trimmed, 0, prefix)) return trimmed;
        return L"Fwd: " + trimmed;
    }

    ReplyAddresses ReplyRecipients(Message const& original, std::vector<std::wstring> const& ownAddresses, bool all)
    {
        std::set<std::wstring> own;
        for (auto const& a : ownAddresses) own.insert(AddressKey(a));
        auto isOwn = [&](Address const& a) { return own.contains(AddressKey(a.Address)); };

        ReplyAddresses result;
        std::set<std::wstring> taken;
        auto add = [&](std::vector<Address>& list, Address const& a, bool allowOwn)
        {
            if (a.Address.empty() || (!allowOwn && isOwn(a))) return;
            if (taken.insert(AddressKey(a.Address)).second) list.push_back(a);
        };

        auto from = original.From();
        bool fromMe = !from.empty() && isOwn(from.front());
        if (fromMe)
        {
            // A reply to one's own message goes on to the same people.
            for (auto const& a : original.To()) add(result.To, a, false);
        }
        else
        {
            std::vector<Address> replyTo;
            if (auto header = original.Root.Find("reply-to")) replyTo = ParseAddresses(*header);
            for (auto const& a : replyTo.empty() ? from : replyTo) add(result.To, a, true);
        }

        if (all)
        {
            for (auto const& a : original.To()) add(result.Cc, a, false);
            for (auto const& a : original.Cc()) add(result.Cc, a, false);
        }

        // Writing to oneself: then the only recipient is oneself.
        if (result.To.empty() && result.Cc.empty() && !from.empty()) result.To.push_back(from.front());
        if (result.To.empty() && !result.Cc.empty())
        {
            result.To.push_back(result.Cc.front());
            result.Cc.erase(result.Cc.begin());
        }
        return result;
    }

    std::string ReplyReferences(Message const& original)
    {
        std::vector<std::string> ids;
        if (auto references = original.Root.Find("references"))
        {
            std::string_view text = *references;
            size_t at = 0;
            while ((at = text.find('<', at)) != std::string_view::npos)
            {
                auto end = text.find('>', at);
                if (end == std::string_view::npos) break;
                ids.emplace_back(text.substr(at, end - at + 1));
                at = end + 1;
            }
        }
        if (auto id = original.MessageId(); !id.empty()) ids.push_back("<" + id + ">");

        // The thread's first message, and its latest few.
        constexpr size_t Keep = 10;
        if (ids.size() > Keep) ids.erase(ids.begin() + 1, ids.end() - (Keep - 1));
        std::string out;
        for (auto const& id : ids)
        {
            if (!out.empty()) out += ' ';
            out += id;
        }
        return out;
    }

    std::wstring QuotableHtml(Message const& original)
    {
        auto htmlPart = original.HtmlBody();
        if (!htmlPart)
        {
            auto text = original.TextBody();
            return Render::TextToHtml(text ? text->Text() : L"");
        }

        auto html = Render::InlineImages(original, htmlPart->Text());

        // What was inside <body>, if it says.
        size_t from = 0, to = html.size();
        for (size_t at = 0; (at = html.find(L'<', at)) != std::wstring::npos; ++at)
        {
            if (StartsWithNoCase(html, at, L"<body") && (at + 5 >= html.size() || !iswalnum(html[at + 5])))
            {
                if (auto tag = ReadTag(html, at)) from = tag->End;
                break;
            }
        }
        for (size_t at = html.size(); at-- > from;)
        {
            if (html[at] == L'<' && StartsWithNoCase(html, at, L"</body"))
            {
                to = at;
                break;
            }
        }
        std::wstring_view body(html.data() + from, to - from);

        // Rebuilt tag by tag: no scripts, styles or anything that loads or
        // runs; no event handlers or javascript: links.
        std::wstring out;
        size_t i = 0;
        while (i < body.size())
        {
            if (body[i] != L'<')
            {
                auto next = body.find(L'<', i);
                if (next == std::wstring_view::npos) next = body.size();
                out.append(body.substr(i, next - i));
                i = next;
                continue;
            }
            if (StartsWithNoCase(body, i, L"<!--"))
            {
                auto end = body.find(L"-->", i);
                i = end == std::wstring_view::npos ? body.size() : end + 3;
                continue;
            }
            auto tag = ReadTag(body, i);
            if (!tag)
            {
                out += L"&lt;";
                ++i;
                continue;
            }
            i = tag->End;
            if (OneOf(tag->Name, { L"script", L"style", L"head", L"title", L"iframe", L"object", L"embed",
                                   L"noscript", L"template", L"svg", L"math" }))
            {
                if (tag->Closing) continue;
                std::wstring close = L"</" + tag->Name;
                size_t at = i;
                while (at < body.size() && !StartsWithNoCase(body, at, close)) ++at;
                auto end = body.find(L'>', at);
                i = end == std::wstring_view::npos ? body.size() : end + 1;
                continue;
            }
            if (OneOf(tag->Name, { L"meta", L"link", L"base", L"html", L"body", L"form", L"input", L"button",
                                   L"textarea", L"select" }))
                continue;

            out += tag->Closing ? L"</" : L"<";
            out += tag->Name;
            if (!tag->Closing)
            {
                for (auto const& a : ParseAttributes(tag->Attributes))
                {
                    if (a.Name.starts_with(L"on") || a.Name == L"srcdoc" || a.Name == L"formaction") continue;
                    auto value = Lower(a.Value);
                    value.erase(std::remove_if(value.begin(), value.end(), iswspace), value.end());
                    if (value.starts_with(L"javascript:") || value.starts_with(L"vbscript:")) continue;
                    out += L' ';
                    out += a.Name;
                    if (a.Text.find(L'=') != std::wstring::npos)
                        out += L"=\"" + Render::Escape(a.Value) + L"\"";
                }
                if (tag->Attributes.ends_with(L"/")) out += L" /";
            }
            out += L'>';
        }
        return out;
    }

    std::wstring DisplayAddresses(std::vector<Address> const& addresses)
    {
        std::wstring out;
        for (auto const& a : addresses)
        {
            if (!out.empty()) out += L", ";
            out += a.Name.empty() ? a.Address : a.Name + L" <" + a.Address + L">";
        }
        return out;
    }

    std::vector<Address> ParseTypedAddresses(std::wstring_view text)
    {
        // Semicolons, as Outlook separates them, are commas here - except
        // inside a quoted name.
        std::wstring normalized;
        bool quoted = false;
        for (wchar_t c : text)
        {
            if (c == L'"') quoted = !quoted;
            normalized.push_back(c == L';' && !quoted ? L',' : c);
        }
        auto parsed = ParseAddresses(ToUtf8(normalized));
        std::vector<Address> out;
        for (auto& a : parsed)
        {
            // ParseAddresses decodes UTF-8 as the charset of the header.
            if (!a.Address.empty()) out.push_back(std::move(a));
        }
        return out;
    }

    std::optional<MailtoLink> ParseMailto(std::wstring_view url)
    {
        if (url.size() < 7 || _wcsnicmp(url.data(), L"mailto:", 7) != 0) return std::nullopt;
        url.remove_prefix(7);

        // %XX are UTF-8 bytes; '+' is a plus in mailto, not a space.
        auto decode = [](std::wstring_view text)
        {
            std::string bytes;
            for (size_t i = 0; i < text.size(); ++i)
            {
                if (text[i] == L'%' && i + 2 < text.size() && iswxdigit(text[i + 1]) && iswxdigit(text[i + 2]))
                {
                    bytes.push_back(static_cast<char>(std::stoi(std::string{ static_cast<char>(text[i + 1]), static_cast<char>(text[i + 2]) }, nullptr, 16)));
                    i += 2;
                }
                else
                {
                    bytes += ToUtf8(std::wstring_view(&text[i], 1));
                }
            }
            return Json::FromUtf8(bytes);
        };
        auto join = [](std::wstring& field, std::wstring const& more)
        {
            if (more.empty()) return;
            field += (field.empty() ? L"" : L", ") + more;
        };

        MailtoLink link;
        auto question = url.find(L'?');
        join(link.To, decode(url.substr(0, question)));
        if (question != std::wstring_view::npos)
        {
            auto query = url.substr(question + 1);
            size_t at = 0;
            while (at <= query.size())
            {
                auto end = query.find(L'&', at);
                if (end == std::wstring_view::npos) end = query.size();
                auto pair = query.substr(at, end - at);
                auto equals = pair.find(L'=');
                if (equals != std::wstring_view::npos)
                {
                    auto name = Lower(pair.substr(0, equals));
                    auto value = decode(pair.substr(equals + 1));
                    if (name == L"to") join(link.To, value);
                    else if (name == L"cc") join(link.Cc, value);
                    else if (name == L"bcc") join(link.Bcc, value);
                    else if (name == L"subject") link.Subject = value;
                    else if (name == L"body") link.Body = value;
                }
                at = end + 1;
            }
        }
        return link;
    }

    bool IsValidAddress(std::wstring_view address)
    {
        auto at = address.find(L'@');
        if (at == 0 || at == std::wstring_view::npos || address.find(L'@', at + 1) != std::wstring_view::npos) return false;
        auto domain = address.substr(at + 1);
        auto dot = domain.find(L'.');
        if (dot == 0 || dot == std::wstring_view::npos || domain.back() == L'.') return false;
        return std::none_of(address.begin(), address.end(), [](wchar_t c) { return iswspace(c) || c == L'<' || c == L'>' || c == L','; });
    }
}
