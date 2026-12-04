#include "pch.h"
#include "Imap/Imap.h"
#include "Mime/Mime.h"

namespace Kabelpost::Core::Imap
{
    namespace
    {
        /// Larger than any message Kabelpost will fetch whole; a literal
        /// bigger than this is a broken or hostile server.
        constexpr size_t MaxLiteral = 256u * 1024 * 1024;

        char Lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c; }

        std::string Lowered(std::string_view s)
        {
            std::string out(s);
            for (auto& c : out) c = Lower(c);
            return out;
        }

        std::string Upper(std::string_view s)
        {
            std::string out(s);
            for (auto& c : out) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
            return out;
        }

        std::wstring Widen(std::string_view s)
        {
            return Mime::ToText(s, "utf-8");
        }

        /// The tokenizer: one pass over the response text.
        class Reader
        {
        public:
            Reader(std::string_view text, std::vector<std::string> const& literals)
                : m_text(text), m_literals(literals) {}

            bool AtEnd()
            {
                SkipSpaces();
                return m_at >= m_text.size();
            }

            std::string_view Rest()
            {
                SkipSpaces();
                return m_text.substr(m_at);
            }

            bool Peek(char c)
            {
                SkipSpaces();
                return m_at < m_text.size() && m_text[m_at] == c;
            }

            Value Next()
            {
                SkipSpaces();
                Value value;
                if (m_at >= m_text.size()) return value;

                char c = m_text[m_at];
                if (c == '(' || c == '[')
                {
                    char close = c == '(' ? ')' : ']';
                    value.Type = c == '(' ? Value::Kind::List : Value::Kind::Code;
                    ++m_at;
                    while (!AtEnd() && m_text[m_at] != close)
                        value.Items.push_back(Next());
                    if (m_at < m_text.size()) ++m_at;
                    return value;
                }
                if (c == '"')
                {
                    value.Type = Value::Kind::String;
                    ++m_at;
                    while (m_at < m_text.size() && m_text[m_at] != '"')
                    {
                        if (m_text[m_at] == '\\' && m_at + 1 < m_text.size()) ++m_at;
                        value.Text.push_back(m_text[m_at++]);
                    }
                    if (m_at < m_text.size()) ++m_at;
                    return value;
                }
                if (c == '\x01')
                {
                    // A literal, read off the wire before parsing.
                    auto end = m_text.find('\x02', m_at);
                    size_t index = static_cast<size_t>(std::atoi(std::string(m_text.substr(m_at + 1, end - m_at - 1)).c_str()));
                    value.Type = Value::Kind::String;
                    if (index < m_literals.size()) value.Text = m_literals[index];
                    m_at = end == std::string_view::npos ? m_text.size() : end + 1;
                    return value;
                }

                // An atom: up to a space or a closing bracket. A section in
                // brackets - BODY[HEADER.FIELDS (DATE FROM)] - belongs to it,
                // spaces and all, as does a <partial> after it.
                size_t start = m_at;
                while (m_at < m_text.size())
                {
                    char a = m_text[m_at];
                    if (a == '[')
                    {
                        auto end = m_text.find(']', m_at);
                        m_at = end == std::string_view::npos ? m_text.size() : end + 1;
                        continue;
                    }
                    if (a == ' ' || a == '(' || a == ')' || a == ']' || a == '\x01') break;
                    ++m_at;
                }
                if (m_at == start) ++m_at; // a stray closing bracket: skip it
                value.Text = std::string(m_text.substr(start, m_at - start));
                if (value.Is("NIL"))
                {
                    value.Type = Value::Kind::Nil;
                    value.Text.clear();
                }
                return value;
            }

        private:
            void SkipSpaces()
            {
                while (m_at < m_text.size() && m_text[m_at] == ' ') ++m_at;
            }

            std::string_view m_text;
            std::vector<std::string> const& m_literals;
            size_t m_at{ 0 };
        };

        bool IsStatus(Value const& v)
        {
            return v.Type == Value::Kind::Atom &&
                   (v.Is("OK") || v.Is("NO") || v.Is("BAD") || v.Is("BYE") || v.Is("PREAUTH"));
        }

        /// The role the server gives a folder (its SPECIAL-USE attribute);
        /// empty if it gives none.
        std::string RoleFromServer(Folder const& folder)
        {
            static const std::pair<char const*, char const*> Attributes[] = {
                { "\\sent", "sent" }, { "\\drafts", "drafts" }, { "\\trash", "trash" }, { "\\junk", "junk" },
                { "\\archive", "archive" }, { "\\all", "all" }, { "\\flagged", "flagged" } };
            for (auto const& [attribute, role] : Attributes)
                if (folder.Attributes.contains(attribute)) return role;
            return {};
        }

        /// The role of a folder from its SPECIAL-USE attribute, or failing
        /// that from the names providers give these folders - including the
        /// Swedish ones.
        std::string RoleOf(Folder const& folder)
        {
            if (auto role = RoleFromServer(folder); !role.empty()) return role;

            if (_wcsicmp(folder.Name.c_str(), L"INBOX") == 0) return "inbox";

            // The last path element, in lower case.
            auto leaf = folder.Name.substr(folder.Name.find_last_of(folder.Delimiter) + 1);
            for (auto& c : leaf) c = static_cast<wchar_t>(towlower(c));

            static const std::pair<wchar_t const*, char const*> Names[] = {
                { L"sent", "sent" }, { L"sent items", "sent" }, { L"sent messages", "sent" }, { L"sent mail", "sent" },
                { L"skickat", "sent" }, { L"skickade objekt", "sent" }, { L"skickade", "sent" },
                { L"drafts", "drafts" }, { L"draft", "drafts" }, { L"utkast", "drafts" },
                { L"trash", "trash" }, { L"deleted items", "trash" }, { L"deleted messages", "trash" },
                { L"papperskorg", "trash" }, { L"papperskorgen", "trash" }, { L"borttagna objekt", "trash" },
                { L"junk", "junk" }, { L"spam", "junk" }, { L"junk e-mail", "junk" }, { L"junk email", "junk" },
                { L"skräppost", "junk" },
                { L"archive", "archive" }, { L"archives", "archive" }, { L"arkiv", "archive" } };
            for (auto const& [name, role] : Names)
                if (leaf == name) return role;
            return {};
        }
    }

    // ---------------------------------------------------------------- values

    bool Value::Is(std::string_view atom) const
    {
        if (Type != Kind::Atom || Text.size() != atom.size()) return false;
        for (size_t i = 0; i < atom.size(); ++i)
            if (Lower(Text[i]) != Lower(atom[i])) return false;
        return true;
    }

    std::optional<uint64_t> Value::Number() const
    {
        if (Type != Kind::Atom || Text.empty()) return std::nullopt;
        uint64_t n = 0;
        for (char c : Text)
        {
            if (c < '0' || c > '9') return std::nullopt;
            n = n * 10 + static_cast<uint64_t>(c - '0');
        }
        return n;
    }

    std::string Response::Status() const
    {
        // "* OK ...", "tag NO ...", and "* 3 EXISTS" is not one.
        if (!Items.empty() && IsStatus(Items[0])) return Upper(Items[0].Text);
        return {};
    }

    Value const* Response::Code() const
    {
        if (Items.size() > 1 && IsStatus(Items[0]) && Items[1].Type == Value::Kind::Code) return &Items[1];
        return nullptr;
    }

    Response ParseResponse(std::string_view text, std::vector<std::string> const& literals)
    {
        Response response;
        auto space = text.find(' ');
        response.Tag = std::string(text.substr(0, space));
        if (space == std::string_view::npos) return response;

        Reader reader(text.substr(space + 1), literals);

        if (response.Tag == "+")
        {
            response.Text = std::string(reader.Rest());
            return response;
        }

        while (!reader.AtEnd())
        {
            response.Items.push_back(reader.Next());

            // A status response: an optional [code], then free text that is
            // not to be tokenized (it can hold anything, unbalanced quotes
            // included).
            if (response.Items.size() == 1 && IsStatus(response.Items[0]))
            {
                if (reader.Peek('['))
                    response.Items.push_back(reader.Next());
                response.Text = std::string(reader.Rest());
                break;
            }
        }
        return response;
    }

    // ---------------------------------------------------------------- names

    std::wstring DecodeFolderName(std::string_view name)
    {
        std::wstring out;
        for (size_t i = 0; i < name.size(); ++i)
        {
            if (name[i] != '&')
            {
                out.push_back(static_cast<unsigned char>(name[i]));
                continue;
            }
            auto end = name.find('-', i + 1);
            if (end == std::string_view::npos) end = name.size();
            if (end == i + 1)
            {
                out.push_back(L'&'); // "&-"
                i = end;
                continue;
            }

            // Modified base64 (',' for '/') of UTF-16 big-endian.
            std::string b64(name.substr(i + 1, end - i - 1));
            for (auto& c : b64) if (c == ',') c = '/';
            auto bytes = Mime::DecodeBase64(b64);
            for (size_t b = 0; b + 1 < bytes.size(); b += 2)
                out.push_back(static_cast<wchar_t>((static_cast<unsigned char>(bytes[b]) << 8) |
                                                   static_cast<unsigned char>(bytes[b + 1])));
            i = end;
        }
        return out;
    }

    std::string EncodeFolderName(std::wstring_view name)
    {
        std::string out;
        size_t i = 0;
        while (i < name.size())
        {
            wchar_t c = name[i];
            if (c == L'&')
            {
                out += "&-";
                ++i;
                continue;
            }
            if (c >= 0x20 && c < 0x7F)
            {
                out.push_back(static_cast<char>(c));
                ++i;
                continue;
            }

            std::string bytes;
            while (i < name.size() && !(name[i] >= 0x20 && name[i] < 0x7F))
            {
                bytes.push_back(static_cast<char>(name[i] >> 8));
                bytes.push_back(static_cast<char>(name[i] & 0xFF));
                ++i;
            }
            auto b64 = Mime::EncodeBase64(bytes);
            while (!b64.empty() && b64.back() == '=') b64.pop_back();
            for (auto& ch : b64) if (ch == '/') ch = ',';
            out += "&" + b64 + "-";
        }
        return out;
    }

    std::optional<long long> ParseInternalDate(std::string_view value)
    {
        // "17-Jul-1996 02:44:25 -0700": the date's dashes become spaces and
        // it is an ordinary RFC 5322 date.
        std::string text(value);
        auto space = text.find(' ');
        for (size_t i = 0; i < std::min(space, text.size()); ++i)
            if (text[i] == '-') text[i] = ' ';
        return Mime::ParseDate(text);
    }

    std::string Quote(std::string_view text)
    {
        std::string out = "\"";
        for (char c : text)
        {
            if (c == '"' || c == '\\') out.push_back('\\');
            out.push_back(c);
        }
        out.push_back('"');
        return out;
    }

    std::string UidSet(std::vector<uint32_t> uids)
    {
        std::sort(uids.begin(), uids.end());
        uids.erase(std::unique(uids.begin(), uids.end()), uids.end());
        std::string set;
        for (size_t i = 0; i < uids.size();)
        {
            size_t j = i;
            while (j + 1 < uids.size() && uids[j + 1] == uids[j] + 1) ++j;
            if (!set.empty()) set += ',';
            set += std::to_string(uids[i]);
            if (j > i) set += ':' + std::to_string(uids[j]);
            i = j + 1;
        }
        return set;
    }

    std::string ImapDate(long long unixSeconds)
    {
        static constexpr char const* Months[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                                  "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
        // Days since 1970 to a civil date (Howard Hinnant's algorithm).
        long long z = unixSeconds / 86400 + 719468;
        long long era = (z >= 0 ? z : z - 146096) / 146097;
        unsigned doe = static_cast<unsigned>(z - era * 146097);
        unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
        long long y = static_cast<long long>(yoe) + era * 400;
        unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
        unsigned mp = (5 * doy + 2) / 153;
        unsigned d = doy - (153 * mp + 2) / 5 + 1;
        unsigned m = mp < 10 ? mp + 3 : mp - 9;
        if (m <= 2) ++y;
        return std::to_string(d) + "-" + Months[m - 1] + "-" + std::to_string(y);
    }

    bool Folder::Selectable() const
    {
        return !Attributes.contains("\\noselect") && !Attributes.contains("\\nonexistent");
    }

    bool FetchedMessage::HasFlag(std::string_view flag) const
    {
        for (auto const& f : Flags)
            if (f.size() == flag.size() && Lowered(f) == Lowered(flag)) return true;
        return false;
    }

    // ---------------------------------------------------------------- session

    Response Session::ReadResponse()
    {
        // A response is one line, unless it carries literals: "{123}" at a
        // line's end means 123 bytes follow, then the response goes on.
        std::string assembled;
        std::vector<std::string> literals;
        std::string line = m_transport.ReadLine();

        for (;;)
        {
            size_t size = 0;
            size_t open = line.size() >= 3 && line.back() == '}' ? line.rfind('{') : std::string::npos;
            bool literal = open != std::string::npos;
            if (literal)
            {
                auto digits = std::string_view(line).substr(open + 1, line.size() - open - 2);
                if (!digits.empty() && digits.back() == '+') digits.remove_suffix(1);
                literal = !digits.empty() && digits.size() < 12 &&
                          std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '9'; });
                if (literal) size = static_cast<size_t>(std::stoull(std::string(digits)));
            }
            if (!literal)
            {
                assembled += line;
                break;
            }
            if (size > MaxLiteral)
                throw ImapError{ L"The server sent more than Kabelpost will read at once" };

            assembled += line.substr(0, open);
            assembled += '\x01' + std::to_string(literals.size()) + '\x02';
            literals.push_back(m_transport.ReadExact(size));
            line = m_transport.ReadLine();
        }

        return ParseResponse(assembled, literals);
    }

    void Session::Remember(Response const& response)
    {
        // Capabilities arrive in their own response or in a status code.
        auto take = [this](std::vector<Value> const& items, size_t from)
        {
            m_capabilities.clear();
            for (size_t i = from; i < items.size(); ++i)
                m_capabilities.insert(Upper(items[i].Text));
            m_haveCapabilities = true;
        };

        if (!response.Items.empty() && response.Items[0].Is("CAPABILITY"))
            take(response.Items, 1);
        else if (auto code = response.Code(); code && !code->Items.empty() && code->Items[0].Is("CAPABILITY"))
            take(code->Items, 1);
    }

    Response Session::Command(std::string const& text, std::function<void(Response const&)> const& untagged)
    {
        std::string tag = "k" + std::to_string(m_nextTag++);
        m_transport.Write(tag + " " + text + "\r\n");

        for (;;)
        {
            auto response = ReadResponse();
            Remember(response);

            if (response.Tag == tag)
            {
                auto status = response.Status();
                if (status == "OK") return response;

                bool authFailed = false;
                if (auto code = response.Code(); code && !code->Items.empty())
                    authFailed = code->Items[0].Is("AUTHENTICATIONFAILED") || code->Items[0].Is("AUTHORIZATIONFAILED");
                throw ImapError{ Widen(response.Text.empty() ? status : response.Text), authFailed };
            }

            if (response.Tag == "*" && response.Status() == "BYE")
                throw ImapError{ L"The server closed the session: " + Widen(response.Text) };

            if (response.Tag == "+")
            {
                // A continuation this client did not ask for (a failed
                // AUTHENTICATE's explanation): answer with an empty line.
                m_transport.Write("\r\n");
                continue;
            }

            if (untagged) untagged(response);
        }
    }

    void Session::ReadGreeting()
    {
        auto greeting = ReadResponse();
        Remember(greeting);
        auto status = greeting.Status();
        if (greeting.Tag != "*" || (status != "OK" && status != "PREAUTH"))
            throw ImapError{ L"The server did not greet as an IMAP server: " + Widen(greeting.Text) };
    }

    std::set<std::string> const& Session::Capabilities()
    {
        if (!m_haveCapabilities)
            Command("CAPABILITY");
        return m_capabilities;
    }

    bool Session::Has(std::string_view capability)
    {
        return Capabilities().contains(Upper(capability));
    }

    void Session::StartTls()
    {
        Command("STARTTLS");
        m_transport.StartTls();
        // What the server offered in the clear means nothing now.
        m_haveCapabilities = false;
        m_capabilities.clear();
    }

    void Session::Login(std::string const& user, std::string const& password)
    {
        if (!m_transport.IsSecure())
            throw ImapError{ L"Kabelpost does not send passwords over an unencrypted connection" };

        if (Has("AUTH=PLAIN"))
        {
            std::string credentials;
            credentials.push_back('\0');
            credentials += user;
            credentials.push_back('\0');
            credentials += password;
            auto encoded = Mime::EncodeBase64(credentials);

            if (Has("SASL-IR"))
            {
                Command("AUTHENTICATE PLAIN " + encoded);
            }
            else
            {
                // The credentials go after the server's "+" continuation.
                std::string tag = "k" + std::to_string(m_nextTag++);
                m_transport.Write(tag + " AUTHENTICATE PLAIN\r\n");
                for (;;)
                {
                    auto response = ReadResponse();
                    if (response.Tag == "+")
                    {
                        m_transport.Write(encoded + "\r\n");
                        continue;
                    }
                    Remember(response);
                    if (response.Tag != tag) continue;
                    if (response.Status() == "OK") break;
                    auto code = response.Code();
                    throw ImapError{ Widen(response.Text), code && !code->Items.empty() &&
                                                               code->Items[0].Is("AUTHENTICATIONFAILED") };
                }
            }
        }
        else
        {
            if (Has("LOGINDISABLED"))
                throw ImapError{ L"The server does not take passwords; it needs a sign-in with the provider" };
            Command("LOGIN " + Quote(user) + " " + Quote(password));
        }

        // Servers often send new capabilities after login.
        m_haveCapabilities = false;
    }

    void Session::LoginXOAuth2(std::string const& user, std::string const& accessToken)
    {
        if (!m_transport.IsSecure())
            throw ImapError{ L"Kabelpost does not send sign-in tokens over an unencrypted connection" };

        std::string payload = "user=" + user + "\x01" + "auth=Bearer " + accessToken + "\x01\x01";
        Command("AUTHENTICATE XOAUTH2 " + Mime::EncodeBase64(payload));
        m_haveCapabilities = false;
    }

    std::vector<Folder> Session::ListFolders()
    {
        std::vector<Folder> folders;
        auto command = Has("SPECIAL-USE") ? "LIST \"\" \"*\" RETURN (SPECIAL-USE)" : "LIST \"\" \"*\"";

        Command(command, [&](Response const& r)
        {
            // * LIST (\HasNoChildren \Sent) "/" "Sent"
            if (r.Items.size() < 4 || !(r.Items[0].Is("LIST") || r.Items[0].Is("XLIST"))) return;

            Folder folder;
            for (auto const& attribute : r.Items[1].Items)
                folder.Attributes.insert(Lowered(attribute.Text));
            if (!r.Items[2].Text.empty()) folder.Delimiter = r.Items[2].Text[0];
            folder.RawName = r.Items[3].Text;
            folder.Name = DecodeFolderName(folder.RawName);
            folder.Role = RoleOf(folder);
            folders.push_back(std::move(folder));
        });

        // A role the server gives a folder is that folder's alone; a name
        // stands in only where the server gives no folder that role, and
        // then for one folder. Gmail marks [Gmail]/Sent Mail \Sent - a label
        // "Sent" that another mail program made is just a label.
        std::set<std::string> fromServer, taken;
        for (auto const& f : folders)
            if (auto role = RoleFromServer(f); !role.empty()) fromServer.insert(role);
        for (auto& f : folders)
        {
            if (f.Role.empty() || f.Role == "inbox" || !RoleFromServer(f).empty()) continue;
            if (fromServer.contains(f.Role) || taken.contains(f.Role)) f.Role.clear();
            else taken.insert(f.Role);
        }

        // Inbox first, then the special folders, then the rest by name.
        auto rank = [](Folder const& f)
        {
            static char const* Order[] = { "inbox", "drafts", "sent", "archive", "junk", "trash" };
            for (int i = 0; i < 6; ++i)
                if (f.Role == Order[i]) return i;
            return 10;
        };
        std::stable_sort(folders.begin(), folders.end(), [&](Folder const& a, Folder const& b)
        {
            int ra = rank(a), rb = rank(b);
            if (ra != rb) return ra < rb;
            return _wcsicmp(a.Name.c_str(), b.Name.c_str()) < 0;
        });
        return folders;
    }

    Mailbox Session::Select(std::string const& rawName)
    {
        Mailbox mailbox;
        auto readCode = [&](Value const* code)
        {
            if (!code || code->Items.size() < 2) return;
            auto n = code->Items[1].Number();
            if (!n) return;
            if (code->Items[0].Is("UIDVALIDITY")) mailbox.UidValidity = static_cast<uint32_t>(*n);
            if (code->Items[0].Is("UIDNEXT")) mailbox.UidNext = static_cast<uint32_t>(*n);
        };

        Command("SELECT " + Quote(rawName), [&](Response const& r)
        {
            if (r.Items.size() >= 2 && r.Items[1].Is("EXISTS"))
                if (auto n = r.Items[0].Number()) mailbox.Exists = static_cast<uint32_t>(*n);
            readCode(r.Code());
        });
        return mailbox;
    }

    namespace
    {
        FetchedMessage ReadFetch(Response const& r)
        {
            // * 12 FETCH (UID 345 FLAGS (\Seen) INTERNALDATE "..." ...)
            FetchedMessage message;
            message.Sequence = static_cast<uint32_t>(r.Items[0].Number().value_or(0));
            auto const& items = r.Items[2].Items;
            for (size_t i = 0; i + 1 < items.size(); i += 2)
            {
                auto const& name = items[i];
                auto const& value = items[i + 1];
                if (name.Is("UID")) message.Uid = static_cast<uint32_t>(value.Number().value_or(0));
                else if (name.Is("FLAGS"))
                    for (auto const& flag : value.Items) message.Flags.push_back(flag.Text);
                else if (name.Is("INTERNALDATE")) message.InternalDate = ParseInternalDate(value.Text).value_or(0);
                else if (name.Is("RFC822.SIZE")) message.Size = value.Number().value_or(0);
                else if (name.Type == Value::Kind::Atom && Upper(name.Text).starts_with("BODY[")) message.Content = value.Text;
            }
            return message;
        }

        bool IsFetch(Response const& r)
        {
            return r.Tag == "*" && r.Items.size() >= 3 && r.Items[1].Is("FETCH") && r.Items[2].Type == Value::Kind::List;
        }
    }

    std::vector<FetchedMessage> Session::FetchHeaders(std::string const& set, bool byUid)
    {
        std::vector<FetchedMessage> messages;
        std::string command = std::string(byUid ? "UID " : "") + "FETCH " + set +
                              " (UID FLAGS INTERNALDATE RFC822.SIZE BODY.PEEK[HEADER.FIELDS (" + HeaderFields + ")])";
        Command(command, [&](Response const& r)
        {
            if (IsFetch(r)) messages.push_back(ReadFetch(r));
        });
        return messages;
    }

    std::optional<std::string> Session::FetchMessage(uint32_t uid)
    {
        std::optional<std::string> content;
        Command("UID FETCH " + std::to_string(uid) + " (UID BODY.PEEK[])", [&](Response const& r)
        {
            if (!IsFetch(r)) return;
            auto message = ReadFetch(r);
            // A flag change for another message can arrive in between.
            if (message.Uid == uid) content = std::move(message.Content);
        });
        return content;
    }

    std::vector<FetchedMessage> Session::FetchHeaderFields(std::string const& uidSet, std::string const& fields)
    {
        std::vector<FetchedMessage> messages;
        std::string part = fields.empty() ? "HEADER" : "HEADER.FIELDS (" + fields + ")";
        Command("UID FETCH " + uidSet + " (UID BODY.PEEK[" + part + "])", [&](Response const& r)
        {
            if (IsFetch(r)) messages.push_back(ReadFetch(r));
        });
        return messages;
    }

    std::vector<FetchedMessage> Session::FetchFlags(std::string const& uidSet)
    {
        std::vector<FetchedMessage> messages;
        Command("UID FETCH " + uidSet + " (UID FLAGS)", [&](Response const& r)
        {
            if (IsFetch(r)) messages.push_back(ReadFetch(r));
        });
        return messages;
    }

    void Session::StoreFlags(std::string const& uidSet, bool add, std::string const& flags)
    {
        // .SILENT: the server need not echo the new flags back.
        Command("UID STORE " + uidSet + (add ? " +FLAGS.SILENT (" : " -FLAGS.SILENT (") + flags + ")");
    }

    void Session::Move(uint32_t uid, std::string const& targetRawName)
    {
        auto id = std::to_string(uid);
        if (Has("MOVE"))
        {
            Command("UID MOVE " + id + " " + Quote(targetRawName));
            return;
        }
        Command("UID COPY " + id + " " + Quote(targetRawName));
        Expunge(uid);
    }

    void Session::MoveUids(std::string const& uidSet, std::string const& targetRawName)
    {
        if (Has("MOVE"))
        {
            Command("UID MOVE " + uidSet + " " + Quote(targetRawName));
            return;
        }
        // As Expunge: only these go, and only with UIDPLUS.
        Command("UID COPY " + uidSet + " " + Quote(targetRawName));
        Command("UID STORE " + uidSet + " +FLAGS.SILENT (\\Deleted)");
        if (Has("UIDPLUS")) Command("UID EXPUNGE " + uidSet);
    }

    uint32_t Session::Append(std::string const& rawName, std::string const& flags, std::string_view message)
    {
        // The literal is sent after the server's "+": it may refuse first
        // (too big, no such folder), and then nothing more is sent.
        std::string tag = "k" + std::to_string(m_nextTag++);
        std::string command = tag + " APPEND " + Quote(rawName);
        if (!flags.empty()) command += " (" + flags + ")";
        command += " {" + std::to_string(message.size()) + "}\r\n";
        m_transport.Write(command);

        bool sent = false;
        for (;;)
        {
            auto response = ReadResponse();
            if (response.Tag == "+" && !sent)
            {
                m_transport.Write(message);
                m_transport.Write("\r\n");
                sent = true;
                continue;
            }
            Remember(response);
            if (response.Tag != tag) continue;
            if (response.Status() != "OK")
                throw ImapError{ Widen(response.Text.empty() ? response.Status() : response.Text) };
            // [APPENDUID uidvalidity uid]
            if (auto code = response.Code(); code && code->Items.size() >= 3 && code->Items[0].Is("APPENDUID"))
                return static_cast<uint32_t>(code->Items[2].Number().value_or(0));
            return 0;
        }
    }

    void Session::DeleteFolder(std::string const& rawName)
    {
        Command("DELETE " + Quote(rawName));
    }

    void Session::CreateFolder(std::string const& rawName)
    {
        Command("CREATE " + Quote(rawName));
    }

    void Session::ExpungeUids(std::string const& uidSet)
    {
        Command("UID STORE " + uidSet + " +FLAGS.SILENT (\\Deleted)");
        Command(Has("UIDPLUS") ? "UID EXPUNGE " + uidSet : std::string("EXPUNGE"));
    }

    void Session::Expunge(uint32_t uid)
    {
        auto id = std::to_string(uid);
        Command("UID STORE " + id + " +FLAGS.SILENT (\\Deleted)");
        // UID EXPUNGE (UIDPLUS) removes this message only. A plain EXPUNGE
        // would also take any other message someone marked \\Deleted in
        // this folder and meant to keep a while - so without UIDPLUS the
        // message stays marked, and is expunged when the server or another
        // client does so.
        if (Has("UIDPLUS"))
            Command("UID EXPUNGE " + id);
    }

    std::vector<uint32_t> Session::SearchUids(std::string const& criteria, bool utf8)
    {
        std::vector<uint32_t> uids;
        auto collect = [&](Response const& r)
        {
            if (r.Items.empty() || !r.Items[0].Is("SEARCH")) return;
            for (size_t i = 1; i < r.Items.size(); ++i)
                if (auto n = r.Items[i].Number()) uids.push_back(static_cast<uint32_t>(*n));
        };
        Command(std::string("UID SEARCH ") + (utf8 ? "CHARSET UTF-8 " : "") + criteria, collect);
        std::sort(uids.begin(), uids.end());
        return uids;
    }

    void Session::IdleStart()
    {
        m_idleTag = "k" + std::to_string(m_nextTag++);
        m_transport.Write(m_idleTag + " IDLE\r\n");

        // The server agrees with "+"; anything before it is ordinary news.
        for (;;)
        {
            auto response = ReadResponse();
            Remember(response);
            if (response.Tag == "+") return;
            if (response.Tag == m_idleTag)
            {
                m_idleTag.clear();
                throw ImapError{ L"The server refused IDLE: " + Widen(response.Text) };
            }
            if (response.Tag == "*" && response.Status() == "BYE")
            {
                m_idleTag.clear();
                throw ImapError{ L"The server closed the session: " + Widen(response.Text) };
            }
        }
    }

    bool Session::IdleWait(int timeoutMs)
    {
        if (!m_transport.WaitForData(timeoutMs)) return false;

        auto response = ReadResponse();
        if (response.Tag == "*" && response.Status() == "BYE")
        {
            m_idleTag.clear();
            throw ImapError{ L"The server closed the session: " + Widen(response.Text) };
        }

        // "* 23 EXISTS", "* 5 EXPUNGE", "* 7 FETCH (FLAGS ...)"; "* OK Still
        // here" and the like are only keeping the line open.
        return response.Tag == "*" && response.Items.size() >= 2 &&
               (response.Items[1].Is("EXISTS") || response.Items[1].Is("EXPUNGE") || response.Items[1].Is("FETCH"));
    }

    void Session::IdleDone()
    {
        if (m_idleTag.empty()) return;
        auto tag = std::exchange(m_idleTag, {});
        m_transport.Write("DONE\r\n");
        for (;;)
        {
            auto response = ReadResponse();
            Remember(response);
            if (response.Tag != tag) continue;
            if (response.Status() != "OK")
                throw ImapError{ L"IDLE ended badly: " + Widen(response.Text) };
            return;
        }
    }

    void Session::Logout()
    {
        try
        {
            Command("LOGOUT");
        }
        catch (ImapError const&)
        {
            // Leaving anyway.
        }
    }
}
