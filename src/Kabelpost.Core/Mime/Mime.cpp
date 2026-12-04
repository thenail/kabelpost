#include "pch.h"
#include "Mime/Mime.h"

namespace Kabelpost::Core::Mime
{
    namespace
    {
        /// Deeper than any real mail nests; deeper still is an attack.
        constexpr int MaxDepth = 32;

        char Lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c; }

        std::string Lowered(std::string_view s)
        {
            std::string out(s);
            for (auto& c : out) c = Lower(c);
            return out;
        }

        bool EqualsNoCase(std::string_view a, std::string_view b)
        {
            if (a.size() != b.size()) return false;
            for (size_t i = 0; i < a.size(); ++i)
                if (Lower(a[i]) != Lower(b[i])) return false;
            return true;
        }

        bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

        std::string_view Trim(std::string_view s)
        {
            while (!s.empty() && IsSpace(s.front())) s.remove_prefix(1);
            while (!s.empty() && IsSpace(s.back())) s.remove_suffix(1);
            return s;
        }

        int HexValue(char c)
        {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            return -1;
        }

        /// The next line, without its line ending; lone LFs count too.
        bool NextLine(std::string_view& rest, std::string_view& line)
        {
            if (rest.empty()) return false;
            auto end = rest.find('\n');
            if (end == std::string_view::npos)
            {
                line = rest;
                rest = {};
            }
            else
            {
                line = rest.substr(0, end);
                rest.remove_prefix(end + 1);
            }
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            return true;
        }

        /// Splits a message or part into its header block and its body, at
        /// the first empty line.
        std::pair<std::string_view, std::string_view> SplitHeaderBody(std::string_view raw)
        {
            size_t at = 0;
            while (at < raw.size())
            {
                auto end = raw.find('\n', at);
                if (end == std::string_view::npos) return { raw, {} };
                auto line = raw.substr(at, end - at);
                if (line.empty() || line == "\r")
                    return { raw.substr(0, at), raw.substr(end + 1) };
                at = end + 1;
            }
            return { raw, {} };
        }

        unsigned CodePage(std::string_view charset)
        {
            auto c = Lowered(Trim(charset));
            if (c.empty() || c == "utf-8" || c == "utf8") return CP_UTF8;
            if (c == "us-ascii" || c == "ascii" || c == "ansi_x3.4-1968") return CP_UTF8; // a subset
            // Latin-1 as Windows-1252, as browsers do: mail labelled 8859-1
            // is very often 1252 in practice (curly quotes, euro sign).
            if (c == "iso-8859-1" || c == "latin1" || c == "l1" || c == "iso8859-1") return 1252;
            if (c.starts_with("iso-8859-") || c.starts_with("iso8859-"))
            {
                int n = std::atoi(c.c_str() + (c[3] == '-' ? 9 : 8));
                if (n == 15) return 28605;
                if (n >= 2 && n <= 13) return 28590 + n;
            }
            if (c.starts_with("windows-")) return static_cast<unsigned>(std::atoi(c.c_str() + 8));
            if (c.starts_with("cp") && c.size() <= 6) return static_cast<unsigned>(std::atoi(c.c_str() + 2));
            if (c == "koi8-r") return 20866;
            if (c == "koi8-u") return 21866;
            if (c == "shift_jis" || c == "shift-jis" || c == "sjis" || c == "x-sjis") return 932;
            if (c == "euc-jp") return 20932;
            if (c == "iso-2022-jp") return 50220;
            if (c == "gb2312" || c == "gbk" || c == "x-gbk") return 936;
            if (c == "gb18030") return 54936;
            if (c == "big5" || c == "big5-hkscs") return 950;
            if (c == "euc-kr" || c == "ks_c_5601-1987") return 949;
            if (c == "utf-16" || c == "utf-16le") return 1200;
            if (c == "utf-16be") return 1201;
            if (c == "utf-7") return CP_UTF7;
            if (c == "macintosh" || c == "mac") return 10000;
            return 0;
        }

        std::wstring Convert(std::string_view bytes, unsigned codePage, bool strict)
        {
            if (bytes.empty()) return {};
            int size = static_cast<int>(bytes.size());

            if (codePage == 1200 || codePage == 1201)
            {
                std::wstring text(bytes.size() / 2, L'\0');
                for (size_t i = 0; i < text.size(); ++i)
                {
                    auto lo = static_cast<unsigned char>(bytes[2 * i + (codePage == 1200 ? 0 : 1)]);
                    auto hi = static_cast<unsigned char>(bytes[2 * i + (codePage == 1200 ? 1 : 0)]);
                    text[i] = static_cast<wchar_t>(lo | (hi << 8));
                }
                return text;
            }

            DWORD flags = strict ? MB_ERR_INVALID_CHARS : 0;
            int length = MultiByteToWideChar(codePage, flags, bytes.data(), size, nullptr, 0);
            if (length <= 0) return {};
            std::wstring text(length, L'\0');
            MultiByteToWideChar(codePage, flags, bytes.data(), size, text.data(), length);
            return text;
        }

        std::string Narrow(std::wstring const& text)
        {
            std::string out;
            for (wchar_t c : text) out.push_back(c < 128 ? static_cast<char>(c) : '?');
            return out;
        }

        /// RFC 2231's charset'language'%XX value.
        std::wstring DecodeExtended(std::string_view value, std::string& charset)
        {
            auto first = value.find('\'');
            auto second = first == std::string_view::npos ? std::string_view::npos : value.find('\'', first + 1);
            if (second != std::string_view::npos)
            {
                if (charset.empty()) charset = Lowered(value.substr(0, first));
                value.remove_prefix(second + 1);
            }

            std::string bytes;
            for (size_t i = 0; i < value.size(); ++i)
            {
                if (value[i] == '%' && i + 2 < value.size())
                {
                    int hi = HexValue(value[i + 1]);
                    int lo = HexValue(value[i + 2]);
                    if (hi >= 0 && lo >= 0)
                    {
                        bytes.push_back(static_cast<char>(hi * 16 + lo));
                        i += 2;
                        continue;
                    }
                }
                bytes.push_back(value[i]);
            }
            return ToText(bytes, charset.empty() ? "utf-8" : charset);
        }

        /// "text/plain; charset=utf-8; name*0*=..." into its parts.
        void ParseParameters(std::string_view text, std::map<std::string, std::wstring>& out)
        {
            struct Segment { int Index; bool Extended; std::string Value; };
            std::map<std::string, std::vector<Segment>> pieces;

            size_t i = 0;
            while (i < text.size())
            {
                while (i < text.size() && (IsSpace(text[i]) || text[i] == ';')) ++i;
                size_t nameStart = i;
                while (i < text.size() && text[i] != '=' && text[i] != ';') ++i;
                if (i >= text.size() || text[i] != '=')
                    continue;
                auto name = Lowered(Trim(text.substr(nameStart, i - nameStart)));
                ++i;
                while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) ++i;

                std::string value;
                if (i < text.size() && text[i] == '"')
                {
                    ++i;
                    while (i < text.size() && text[i] != '"')
                    {
                        if (text[i] == '\\' && i + 1 < text.size()) ++i;
                        value.push_back(text[i++]);
                    }
                    if (i < text.size()) ++i;
                }
                else
                {
                    size_t start = i;
                    while (i < text.size() && text[i] != ';') ++i;
                    value = std::string(Trim(text.substr(start, i - start)));
                }

                // name*1*, name*0, name*: RFC 2231 continuations and charsets.
                int index = 0;
                bool extended = false;
                if (auto star = name.find('*'); star != std::string::npos)
                {
                    auto suffix = name.substr(star + 1);
                    name.resize(star);
                    extended = !suffix.empty() && suffix.back() == '*';
                    if (extended) suffix.pop_back();
                    if (suffix.empty()) extended = true; // "name*=" is "name*0*="
                    else index = std::atoi(suffix.c_str());
                }
                if (!name.empty())
                    pieces[name].push_back({ index, extended, std::move(value) });
            }

            for (auto& [name, segments] : pieces)
            {
                std::sort(segments.begin(), segments.end(), [](auto const& a, auto const& b) { return a.Index < b.Index; });

                bool anyExtended = std::any_of(segments.begin(), segments.end(), [](auto const& s) { return s.Extended; });
                if (anyExtended)
                {
                    std::string charset;
                    std::wstring value;
                    for (auto const& s : segments)
                        value += s.Extended ? DecodeExtended(s.Value, charset) : ToText(s.Value, charset);
                    out[name] = value;
                }
                else
                {
                    std::string joined;
                    for (auto const& s : segments) joined += s.Value;
                    // Not standard, but common: encoded words in a quoted
                    // file name, and raw UTF-8 in it.
                    out[name] = DecodeHeader(joined);
                }
            }
        }

        void ReadContentHeaders(Part& part)
        {
            if (auto type = part.Find("content-type"))
            {
                std::string_view value = *type;
                auto semicolon = value.find(';');
                auto mediaType = Lowered(Trim(value.substr(0, semicolon)));
                // Some senders write just "text"; anything without a slash
                // is not a type that can be trusted.
                if (mediaType.find('/') != std::string::npos)
                    part.ContentType = mediaType;
                if (semicolon != std::string_view::npos)
                    ParseParameters(value.substr(semicolon + 1), part.Parameters);
            }

            if (auto encoding = part.Find("content-transfer-encoding"))
                part.TransferEncoding = Lowered(Trim(*encoding));

            if (auto disposition = part.Find("content-disposition"))
            {
                std::string_view value = *disposition;
                auto semicolon = value.find(';');
                part.Disposition = Lowered(Trim(value.substr(0, semicolon)));
                if (semicolon != std::string_view::npos)
                    ParseParameters(value.substr(semicolon + 1), part.DispositionParameters);
            }
        }

        Part ParsePart(std::string_view raw, int depth, bool digest);

        void SplitMultipart(Part& part, std::string_view body, int depth)
        {
            auto boundaryParameter = part.Parameters.find("boundary");
            if (boundaryParameter == part.Parameters.end() || boundaryParameter->second.empty() || depth >= MaxDepth)
            {
                // A multipart that cannot be split is shown as what it is.
                part.ContentType = "text/plain";
                part.Body = std::string(body);
                return;
            }

            std::string delimiter = "--" + Narrow(boundaryParameter->second);
            bool digest = part.ContentType == "multipart/digest";

            std::string_view rest = body;
            std::string_view line;
            size_t partStart = std::string_view::npos;
            bool closed = false;

            while (!closed)
            {
                size_t lineStart = static_cast<size_t>(rest.data() - body.data());
                if (!NextLine(rest, line)) break;

                if (!line.starts_with(delimiter)) continue;
                auto after = line.substr(delimiter.size());
                bool isClose = after.starts_with("--");
                if (!Trim(isClose ? after.substr(2) : after).empty()) continue;

                if (partStart != std::string_view::npos)
                {
                    // The line break before a delimiter belongs to it.
                    size_t end = lineStart;
                    if (end > partStart && body[end - 1] == '\n') --end;
                    if (end > partStart && body[end - 1] == '\r') --end;
                    part.Children.push_back(ParsePart(body.substr(partStart, end - partStart), depth + 1, digest));
                }

                closed = isClose;
                partStart = static_cast<size_t>(rest.data() - body.data());
                if (rest.empty()) partStart = body.size();
            }

            // No closing delimiter: the last part runs to the end.
            if (!closed && partStart != std::string_view::npos && partStart < body.size())
                part.Children.push_back(ParsePart(body.substr(partStart), depth + 1, digest));
        }

        Part ParsePart(std::string_view raw, int depth, bool digest)
        {
            auto [headers, body] = SplitHeaderBody(raw);

            Part part;
            part.Headers = ParseHeaders(headers);
            if (digest && !part.Find("content-type"))
                part.ContentType = "message/rfc822";
            ReadContentHeaders(part);

            if (part.IsMultipart())
                SplitMultipart(part, body, depth);
            else
                part.Body = std::string(body);
            return part;
        }

        Part const* FindBody(Part const& part, std::string_view type)
        {
            if (!part.IsMultipart())
                return part.ContentType == type && !part.IsAttachment() ? &part : nullptr;

            if (part.ContentType == "multipart/alternative")
            {
                // Senders list alternatives plainest first; the last that
                // matches is the one meant to be shown.
                for (auto child = part.Children.rbegin(); child != part.Children.rend(); ++child)
                    if (auto found = FindBody(*child, type)) return found;
                return nullptr;
            }

            for (auto const& child : part.Children)
                if (auto found = FindBody(child, type)) return found;
            return nullptr;
        }

        void CollectAttachments(Part const& part, std::vector<Part const*>& out)
        {
            if (part.IsMultipart())
            {
                for (auto const& child : part.Children)
                    CollectAttachments(child, out);
                return;
            }
            if (part.IsAttachment())
                out.push_back(&part);
        }

        std::vector<Address> AddressesOf(Part const& root, std::string_view name)
        {
            auto value = root.Find(name);
            return value ? ParseAddresses(*value) : std::vector<Address>{};
        }

        /// Days from 1970-01-01 to a civil date (Howard Hinnant's algorithm).
        long long DaysFromCivil(long long y, unsigned m, unsigned d)
        {
            y -= m <= 2;
            long long era = (y >= 0 ? y : y - 399) / 400;
            unsigned yoe = static_cast<unsigned>(y - era * 400);
            unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
            unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
            return era * 146097 + static_cast<long long>(doe) - 719468;
        }
    }

    // ---------------------------------------------------------------- parts

    std::string const* Part::Find(std::string_view name) const
    {
        for (auto const& header : Headers)
            if (EqualsNoCase(header.Name, name)) return &header.Value;
        return nullptr;
    }

    std::string Part::Decoded() const
    {
        if (TransferEncoding == "base64") return DecodeBase64(Body);
        if (TransferEncoding == "quoted-printable") return DecodeQuotedPrintable(Body);
        return Body;
    }

    std::wstring Part::Text() const
    {
        auto charset = Parameters.find("charset");
        return ToText(Decoded(), charset == Parameters.end() ? "" : Narrow(charset->second));
    }

    std::wstring Part::FileName() const
    {
        if (auto name = DispositionParameters.find("filename"); name != DispositionParameters.end() && !name->second.empty())
            return name->second;
        if (auto name = Parameters.find("name"); name != Parameters.end())
            return name->second;
        return {};
    }

    bool Part::IsAttachment() const
    {
        if (IsMultipart()) return false;
        if (Disposition == "attachment") return true;
        if (ContentType == "message/rfc822") return true;
        if (ContentType.starts_with("text/"))
            return Disposition != "inline" && !FileName().empty() && ContentType != "text/html";
        // An image shown in the HTML, by Content-ID, is part of the message.
        if (ContentType.starts_with("image/"))
            return Disposition != "inline" && !Find("content-id");
        return true;
    }

    // ---------------------------------------------------------------- message

    std::wstring Message::Subject() const
    {
        auto value = Root.Find("subject");
        return value ? DecodeHeader(*value) : L"";
    }

    std::vector<Address> Message::From() const { return AddressesOf(Root, "from"); }
    std::vector<Address> Message::To() const { return AddressesOf(Root, "to"); }
    std::vector<Address> Message::Cc() const { return AddressesOf(Root, "cc"); }

    std::string Message::MessageId() const
    {
        auto value = Root.Find("message-id");
        if (!value) return {};
        auto id = Trim(*value);
        if (id.starts_with('<') && id.ends_with('>')) id = id.substr(1, id.size() - 2);
        return std::string(id);
    }

    std::optional<long long> Message::Date() const
    {
        auto value = Root.Find("date");
        return value ? ParseDate(*value) : std::nullopt;
    }

    Part const* Message::TextBody() const { return FindBody(Root, "text/plain"); }
    Part const* Message::HtmlBody() const { return FindBody(Root, "text/html"); }

    std::vector<Part const*> Message::Attachments() const
    {
        std::vector<Part const*> out;
        CollectAttachments(Root, out);
        return out;
    }

    Message Parse(std::string_view raw)
    {
        return Message{ ParsePart(raw, 0, false) };
    }

    // ---------------------------------------------------------------- headers

    std::vector<Header> ParseHeaders(std::string_view raw)
    {
        std::vector<Header> headers;
        std::string_view line;
        while (NextLine(raw, line))
        {
            if (line.empty()) break;

            // Folded: a continuation of the header before.
            if ((line.front() == ' ' || line.front() == '\t') && !headers.empty())
            {
                headers.back().Value += line;
                continue;
            }

            auto colon = line.find(':');
            if (colon == std::string_view::npos || colon == 0) continue; // mbox "From " lines, junk
            auto name = Trim(line.substr(0, colon));
            if (name.find(' ') != std::string_view::npos) continue;
            headers.push_back({ std::string(name), std::string(Trim(line.substr(colon + 1))) });
        }
        for (auto& header : headers)
            header.Value = std::string(Trim(header.Value));
        return headers;
    }

    std::wstring DecodeHeader(std::string_view value)
    {
        std::wstring out;
        std::string pendingSpace; // between two encoded words, it is dropped
        bool lastWasEncoded = false;

        size_t i = 0;
        while (i < value.size())
        {
            auto start = value.find("=?", i);
            if (start == std::string_view::npos)
            {
                out += ToText(std::string(pendingSpace) + std::string(value.substr(i)), "utf-8");
                pendingSpace.clear();
                break;
            }

            // =?charset?B|Q?text?=
            auto q1 = value.find('?', start + 2);
            auto q2 = q1 == std::string_view::npos ? q1 : value.find('?', q1 + 1);
            auto end = q2 == std::string_view::npos ? q2 : value.find("?=", q2 + 1);
            if (end == std::string_view::npos || q2 != q1 + 2)
            {
                // Not an encoded word after all.
                out += ToText(std::string(pendingSpace) + std::string(value.substr(i, start + 2 - i)), "utf-8");
                pendingSpace.clear();
                lastWasEncoded = false;
                i = start + 2;
                continue;
            }

            auto between = value.substr(i, start - i);
            if (lastWasEncoded && Trim(between).empty())
            {
                // Whitespace between encoded words is only folding.
            }
            else
            {
                out += ToText(std::string(between), "utf-8");
            }

            auto charset = value.substr(start + 2, q1 - start - 2);
            if (auto star = charset.find('*'); star != std::string_view::npos) charset = charset.substr(0, star);
            char encoding = Lower(value[q1 + 1]);
            auto text = value.substr(q2 + 1, end - q2 - 1);

            std::string bytes = encoding == 'b' ? DecodeBase64(text) : DecodeQuotedPrintable(text, true);
            out += ToText(bytes, charset);

            lastWasEncoded = true;
            i = end + 2;
        }
        return out;
    }

    std::vector<Address> ParseAddresses(std::string_view value)
    {
        std::vector<Address> result;

        // Split at top-level commas and semicolons, minding quotes, angle
        // brackets and comments; drop group names ("Team: a, b;").
        std::vector<std::string> mailboxes;
        std::string current;
        int comment = 0;
        bool quoted = false, angle = false;
        for (size_t i = 0; i < value.size(); ++i)
        {
            char c = value[i];
            if (quoted)
            {
                if (c == '\\' && i + 1 < value.size()) { current += c; current += value[++i]; continue; }
                if (c == '"') quoted = false;
                current += c;
                continue;
            }
            if (comment > 0)
            {
                if (c == '(') ++comment;
                else if (c == ')') --comment;
                current += c;
                continue;
            }
            if (c == '"') quoted = true;
            else if (c == '(') comment = 1;
            else if (c == '<') angle = true;
            else if (c == '>') angle = false;
            else if (!angle && (c == ',' || c == ';'))
            {
                mailboxes.push_back(current);
                current.clear();
                continue;
            }
            else if (!angle && c == ':' && current.find('@') == std::string::npos)
            {
                current.clear(); // a group's name
                continue;
            }
            current += c;
        }
        mailboxes.push_back(current);

        for (auto const& raw : mailboxes)
        {
            std::string_view box = Trim(raw);
            if (box.empty()) continue;

            Address address;
            auto open = box.rfind('<');
            auto close = open == std::string_view::npos ? open : box.find('>', open);
            std::string nameBytes;

            // Comments: "(Name)" after a bare address is its display name.
            auto stripComments = [](std::string_view s, std::string& comments)
            {
                std::string out;
                int depth = 0;
                bool inQuote = false;
                for (char c : s)
                {
                    if (!depth && c == '"') inQuote = !inQuote;
                    if (!inQuote && c == '(') { if (depth++ == 0) continue; }
                    if (!inQuote && c == ')' && depth > 0) { if (--depth == 0) continue; }
                    (depth ? comments : out) += c;
                }
                return out;
            };

            std::string comments;
            if (open != std::string_view::npos && close != std::string_view::npos)
            {
                address.Address = ToText(Trim(box.substr(open + 1, close - open - 1)), "utf-8");
                nameBytes = stripComments(box.substr(0, open), comments);
            }
            else
            {
                auto bare = stripComments(box, comments);
                address.Address = ToText(Trim(bare), "utf-8");
                nameBytes = comments;
            }

            // Unquote, unescape, decode.
            std::string_view name = Trim(nameBytes);
            std::string unquoted;
            for (size_t i = 0; i < name.size(); ++i)
            {
                if (name[i] == '"') continue;
                if (name[i] == '\\' && i + 1 < name.size()) ++i;
                unquoted += name[i];
            }
            address.Name = DecodeHeader(Trim(unquoted));
            if (address.Name.empty() && !comments.empty() && open != std::string_view::npos)
                address.Name = DecodeHeader(Trim(comments));

            if (!address.Address.empty() || !address.Name.empty())
                result.push_back(std::move(address));
        }
        return result;
    }

    std::optional<long long> ParseDate(std::string_view value)
    {
        static constexpr char const* Months[] = { "jan", "feb", "mar", "apr", "may", "jun",
                                                  "jul", "aug", "sep", "oct", "nov", "dec" };

        // Tokens: words, numbers, and the time with its colons.
        std::vector<std::string> tokens;
        std::string current;
        int comment = 0;
        for (char c : value)
        {
            if (c == '(') { ++comment; continue; }
            if (c == ')') { if (comment) --comment; continue; }
            if (comment) continue;
            if (IsSpace(c) || c == ',')
            {
                if (!current.empty()) tokens.push_back(std::exchange(current, {}));
                continue;
            }
            // "+0100" and "-0500" start a token of their own.
            if ((c == '+' || c == '-') && !current.empty() && current.find(':') != std::string::npos)
                tokens.push_back(std::exchange(current, {}));
            current += c;
        }
        if (!current.empty()) tokens.push_back(current);

        int day = -1, month = -1, hour = 0, minute = 0, second = 0;
        long long year = -1;
        long long offsetMinutes = 0;
        bool haveTime = false;

        for (auto const& token : tokens)
        {
            auto t = Lowered(token);
            if (month < 0 && t.size() >= 3)
            {
                bool matched = false;
                for (int m = 0; m < 12; ++m)
                    if (t.compare(0, 3, Months[m]) == 0) { month = m + 1; matched = true; break; }
                if (matched) continue;
            }
            if (!haveTime && t.find(':') != std::string::npos)
            {
                haveTime = sscanf_s(t.c_str(), "%d:%d:%d", &hour, &minute, &second) >= 2;
                continue;
            }
            if ((t[0] == '+' || t[0] == '-') && t.size() == 5 && std::isdigit(static_cast<unsigned char>(t[1])))
            {
                int n = std::atoi(t.c_str() + 1);
                offsetMinutes = (n / 100) * 60 + n % 100;
                if (t[0] == '-') offsetMinutes = -offsetMinutes;
                continue;
            }
            if (std::isdigit(static_cast<unsigned char>(t[0])))
            {
                long long n = std::atoll(t.c_str());
                if (day < 0 && t.size() <= 2 && month < 0) day = static_cast<int>(n);
                else if (day < 0 && t.size() <= 2 && year >= 0) day = static_cast<int>(n);
                else if (year < 0 && day >= 0) year = t.size() <= 2 ? (n < 50 ? 2000 + n : 1900 + n) : t.size() == 3 ? 1900 + n : n;
                else if (day < 0) day = static_cast<int>(n);
                continue;
            }
            static const std::pair<char const*, int> Zones[] = {
                { "ut", 0 }, { "gmt", 0 }, { "utc", 0 }, { "z", 0 }, { "est", -300 }, { "edt", -240 },
                { "cst", -360 }, { "cdt", -300 }, { "mst", -420 }, { "mdt", -360 }, { "pst", -480 }, { "pdt", -420 } };
            for (auto const& [name, minutes] : Zones)
                if (t == name) offsetMinutes = minutes;
        }

        if (day < 1 || day > 31 || month < 1 || year < 1900 || !haveTime) return std::nullopt;
        long long days = DaysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day));
        return days * 86400 + hour * 3600 + minute * 60 + second - offsetMinutes * 60;
    }

    // ---------------------------------------------------------------- encodings

    std::string DecodeBase64(std::string_view text)
    {
        auto value = [](char c) -> int
        {
            if (c >= 'A' && c <= 'Z') return c - 'A';
            if (c >= 'a' && c <= 'z') return c - 'a' + 26;
            if (c >= '0' && c <= '9') return c - '0' + 52;
            if (c == '+' || c == '-') return 62;
            if (c == '/' || c == '_') return 63;
            return -1;
        };

        std::string out;
        out.reserve(text.size() * 3 / 4);
        unsigned buffer = 0;
        int bits = 0;
        for (char c : text)
        {
            if (c == '=') break;
            int v = value(c);
            if (v < 0) continue; // line breaks, spaces, junk
            buffer = (buffer << 6) | static_cast<unsigned>(v);
            bits += 6;
            if (bits >= 8)
            {
                bits -= 8;
                out.push_back(static_cast<char>((buffer >> bits) & 0xFF));
            }
        }
        return out;
    }

    std::string EncodeBase64(std::string_view bytes)
    {
        static constexpr char Alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string out;
        out.reserve((bytes.size() + 2) / 3 * 4);
        for (size_t i = 0; i < bytes.size(); i += 3)
        {
            unsigned n = static_cast<unsigned char>(bytes[i]) << 16;
            if (i + 1 < bytes.size()) n |= static_cast<unsigned char>(bytes[i + 1]) << 8;
            if (i + 2 < bytes.size()) n |= static_cast<unsigned char>(bytes[i + 2]);
            out.push_back(Alphabet[(n >> 18) & 63]);
            out.push_back(Alphabet[(n >> 12) & 63]);
            out.push_back(i + 1 < bytes.size() ? Alphabet[(n >> 6) & 63] : '=');
            out.push_back(i + 2 < bytes.size() ? Alphabet[n & 63] : '=');
        }
        return out;
    }

    std::string DecodeQuotedPrintable(std::string_view text, bool header)
    {
        std::string out;
        out.reserve(text.size());
        for (size_t i = 0; i < text.size(); ++i)
        {
            char c = text[i];
            if (header && c == '_')
            {
                out.push_back(' ');
                continue;
            }
            if (c != '=')
            {
                out.push_back(c);
                continue;
            }

            // Soft line break: "=" at the end of a line, with or without CR,
            // and with any whitespace a mail server added before it.
            size_t j = i + 1;
            while (j < text.size() && (text[j] == ' ' || text[j] == '\t')) ++j;
            if (j < text.size() && (text[j] == '\r' || text[j] == '\n'))
            {
                if (text[j] == '\r' && j + 1 < text.size() && text[j + 1] == '\n') ++j;
                i = j;
                continue;
            }
            if (j >= text.size())
            {
                i = j;
                continue;
            }

            int hi = i + 1 < text.size() ? HexValue(text[i + 1]) : -1;
            int lo = i + 2 < text.size() ? HexValue(text[i + 2]) : -1;
            if (hi >= 0 && lo >= 0)
            {
                out.push_back(static_cast<char>(hi * 16 + lo));
                i += 2;
            }
            else
            {
                out.push_back('='); // not an escape: kept as it was
            }
        }
        return out;
    }

    std::wstring ToText(std::string_view bytes, std::string_view charset)
    {
        if (bytes.empty()) return {};

        // A byte-order mark says more than the label.
        if (bytes.starts_with("\xEF\xBB\xBF")) return ToText(bytes.substr(3), "utf-8");

        unsigned codePage = CodePage(charset);
        if (codePage == CP_UTF8)
        {
            auto text = Convert(bytes, CP_UTF8, true);
            return text.empty() ? Convert(bytes, 1252, false) : text;
        }
        if (codePage != 0)
        {
            auto text = Convert(bytes, codePage, false);
            if (!text.empty()) return text;
        }

        // Unknown or unsupported: UTF-8 if it is valid, Windows-1252 if not.
        auto text = Convert(bytes, CP_UTF8, true);
        return text.empty() ? Convert(bytes, 1252, false) : text;
    }
}
