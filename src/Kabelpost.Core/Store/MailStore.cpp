#include "pch.h"
#include "Store/MailStore.h"
#include "Json.h"
#include "Settings.h"
#include "sqlite3.h"

#include <ShlObj.h>
#include <appmodel.h>

namespace Kabelpost::Core::Store
{
    namespace
    {
        // The verdict as stored: the exceptions (a sender kept, or written
        // to) are taken in when it is told and when the user keeps a sender,
        // so the lists and counts need look no further. IS 1, not = 1: one
        // not told yet (NULL) is no promotion - "not a promotion" must hold
        // for it too, and NOT (NULL) would not.
        constexpr char PromotionSql[] = " AND message.promo IS 1";
        // A sender the user keeps, or has written to (the account's Sent).
        constexpr char ExceptedSql[] = R"((EXISTS (SELECT 1 FROM promo_kept k
                            WHERE k.account_id = (SELECT account_id FROM folder WHERE id = message.folder_id)
                              AND k.address = message.from_address)
            OR EXISTS (SELECT 1 FROM message_address sa
                            JOIN message sm ON sm.id = sa.message_id
                            JOIN folder sf ON sf.id = sm.folder_id
                            WHERE sa.address = message.from_address AND sa.kind = 't' AND sf.role = 'sent'
                              AND sf.account_id = (SELECT account_id FROM folder WHERE id = message.folder_id))))";
    }

    namespace
    {
        std::string Utf8(std::wstring_view text) { return Json::ToUtf8(text); }

        std::wstring Wide(unsigned char const* text)
        {
            return text ? Json::FromUtf8(reinterpret_cast<char const*>(text)) : L"";
        }

        /// A prepared statement, finalized when it goes out of scope.
        class Statement
        {
        public:
            Statement(sqlite3* db, char const* sql) : m_db(db)
            {
                if (sqlite3_prepare_v2(db, sql, -1, &m_statement, nullptr) != SQLITE_OK)
                    throw StoreError{ L"Could not prepare: " + Json::FromUtf8(sqlite3_errmsg(db)) };
            }
            ~Statement() { sqlite3_finalize(m_statement); }

            Statement(Statement const&) = delete;
            Statement& operator=(Statement const&) = delete;

            Statement& Bind(int index, int64_t value) { sqlite3_bind_int64(m_statement, index, value); return *this; }
            Statement& Bind(int index, std::string const& value)
            {
                sqlite3_bind_text(m_statement, index, value.c_str(), static_cast<int>(value.size()), SQLITE_TRANSIENT);
                return *this;
            }
            Statement& Bind(int index, std::wstring const& value) { return Bind(index, Utf8(value)); }
            Statement& BindNull(int index) { sqlite3_bind_null(m_statement, index); return *this; }
            Statement& BindBlob(int index, std::string const& value)
            {
                sqlite3_bind_blob(m_statement, index, value.data(), static_cast<int>(value.size()), SQLITE_TRANSIENT);
                return *this;
            }

            /// True while there is a row.
            bool Step()
            {
                int rc = sqlite3_step(m_statement);
                if (rc == SQLITE_ROW) return true;
                if (rc == SQLITE_DONE) return false;
                throw StoreError{ L"Database error: " + Json::FromUtf8(sqlite3_errmsg(m_db)) };
            }

            void Run()
            {
                Step();
                Reset();
            }

            /// Ready to be run again, after its rows were stepped through.
            void Reset()
            {
                sqlite3_reset(m_statement);
                sqlite3_clear_bindings(m_statement);
            }

            int64_t Int(int column) { return sqlite3_column_int64(m_statement, column); }
            bool Null(int column) { return sqlite3_column_type(m_statement, column) == SQLITE_NULL; }
            std::wstring Text(int column) { return Wide(sqlite3_column_text(m_statement, column)); }
            std::string Utf8Text(int column)
            {
                auto text = reinterpret_cast<char const*>(sqlite3_column_text(m_statement, column));
                return text ? text : "";
            }
            std::string Blob(int column)
            {
                auto data = static_cast<char const*>(sqlite3_column_blob(m_statement, column));
                return data ? std::string(data, static_cast<size_t>(sqlite3_column_bytes(m_statement, column))) : std::string();
            }

        private:
            sqlite3* m_db;
            sqlite3_stmt* m_statement{};
        };

        /// BEGIN IMMEDIATE ... COMMIT, rolled back if anything throws.
        class Transaction
        {
        public:
            explicit Transaction(sqlite3* db) : m_db(db)
            {
                if (sqlite3_exec(db, "BEGIN IMMEDIATE", nullptr, nullptr, nullptr) != SQLITE_OK)
                    throw StoreError{ L"Could not begin: " + Json::FromUtf8(sqlite3_errmsg(db)) };
            }
            ~Transaction()
            {
                if (!m_done) sqlite3_exec(m_db, "ROLLBACK", nullptr, nullptr, nullptr);
            }
            void Commit()
            {
                if (sqlite3_exec(m_db, "COMMIT", nullptr, nullptr, nullptr) != SQLITE_OK)
                    throw StoreError{ L"Could not commit: " + Json::FromUtf8(sqlite3_errmsg(m_db)) };
                m_done = true;
            }

        private:
            sqlite3* m_db;
            bool m_done{ false };
        };

        constexpr char MessageColumns[] =
            "id, folder_id, uid, seen, flagged, answered, received, date, from_name, from_address, to_text, "
            "subject, message_id, size, preview, has_attachments, "
            "EXISTS(SELECT 1 FROM body WHERE body.message_id = message.id), brand";

        MessageRecord ReadMessage(Statement& s)
        {
            MessageRecord m;
            m.Id = s.Int(0);
            m.FolderId = s.Int(1);
            m.Uid = static_cast<uint32_t>(s.Int(2));
            m.Seen = s.Int(3) != 0;
            m.Flagged = s.Int(4) != 0;
            m.Answered = s.Int(5) != 0;
            m.Received = s.Int(6);
            m.Date = s.Int(7);
            m.FromName = s.Text(8);
            m.FromAddress = s.Text(9);
            m.To = s.Text(10);
            m.Subject = s.Text(11);
            m.MessageId = s.Utf8Text(12);
            m.Size = static_cast<uint64_t>(s.Int(13));
            m.Preview = s.Text(14);
            m.HasAttachments = s.Int(15) != 0;
            m.HasBody = s.Int(16) != 0;
            if (!s.Null(17)) m.Brand = s.Utf8Text(17);
            return m;
        }

        constexpr char FolderColumns[] =
            "id, account_id, raw_name, name, role, delimiter, selectable, uid_validity, uid_next, "
            "(SELECT COUNT(*) FROM message WHERE message.folder_id = folder.id AND hidden = 0), "
            "(SELECT COUNT(*) FROM message WHERE message.folder_id = folder.id AND seen = 0 AND hidden = 0)";

        FolderRecord ReadFolder(Statement& s)
        {
            FolderRecord f;
            f.Id = s.Int(0);
            f.AccountId = s.Int(1);
            f.RawName = s.Utf8Text(2);
            f.Name = s.Text(3);
            f.Role = s.Utf8Text(4);
            auto delimiter = s.Text(5);
            f.Delimiter = delimiter.empty() ? L'/' : delimiter[0];
            f.Selectable = s.Int(6) != 0;
            f.UidValidity = static_cast<uint32_t>(s.Int(7));
            f.UidNext = static_cast<uint32_t>(s.Int(8));
            f.Total = static_cast<int>(s.Int(9));
            f.Unread = static_cast<int>(s.Int(10));
            return f;
        }

        constexpr char AccountColumns[] =
            "id, address, display_name, imap_host, imap_port, imap_security, user_name, auth, "
            "smtp_host, smtp_port, smtp_security, server_saves_sent";

        AccountRecord ReadAccount(Statement& s)
        {
            AccountRecord a;
            a.Id = s.Int(0);
            a.Address = s.Text(1);
            a.DisplayName = s.Text(2);
            a.ImapHost = s.Utf8Text(3);
            a.ImapPort = static_cast<int>(s.Int(4));
            a.ImapSecurity = s.Utf8Text(5);
            a.UserName = s.Utf8Text(6);
            a.Auth = s.Utf8Text(7);
            a.SmtpHost = s.Utf8Text(8);
            a.SmtpPort = static_cast<int>(s.Int(9));
            a.SmtpSecurity = s.Utf8Text(10);
            a.ServerSavesSent = s.Int(11) != 0;
            return a;
        }

        constexpr char DraftColumns[] = "id, account_id, updated, content, message_id, uploaded_version, sending";

        DraftRecord ReadDraft(Statement& s)
        {
            DraftRecord d;
            d.Id = s.Int(0);
            d.AccountId = s.Int(1);
            d.Updated = s.Int(2);
            d.Content = s.Utf8Text(3);
            d.MessageId = s.Utf8Text(4);
            d.UploadedVersion = s.Int(5);
            d.Sending = s.Int(6) != 0;
            return d;
        }

        constexpr char OutboxColumns[] =
            "id, account_id, COALESCE(draft_id, 0), send_at, raw, sent_copy, envelope_from, recipients, subject, "
            "attempts, error, failed, COALESCE(answers, 0), COALESCE(identity_id, 0), save_copy";

        OutgoingRecord ReadOutgoing(Statement& s)
        {
            OutgoingRecord o;
            o.Id = s.Int(0);
            o.AccountId = s.Int(1);
            o.DraftId = s.Int(2);
            o.SendAt = s.Int(3);
            o.Raw = s.Blob(4);
            o.SentCopy = s.Blob(5);
            o.From = s.Utf8Text(6);
            auto recipients = s.Utf8Text(7);
            for (size_t at = 0; at < recipients.size();)
            {
                auto end = recipients.find('\n', at);
                if (end == std::string::npos) end = recipients.size();
                if (end > at) o.Recipients.push_back(recipients.substr(at, end - at));
                at = end + 1;
            }
            o.Subject = s.Text(8);
            o.Attempts = static_cast<int>(s.Int(9));
            o.Error = s.Text(10);
            o.Failed = s.Int(11) != 0;
            o.Answers = s.Int(12);
            o.IdentityId = s.Int(13);
            o.SaveCopy = s.Int(14) != 0;
            return o;
        }
    }

    std::wstring FolderRecord::Leaf() const
    {
        auto at = Name.find_last_of(Delimiter);
        return at == std::wstring::npos ? Name : Name.substr(at + 1);
    }

    std::wstring MailStore::DefaultPath()
    {
        // Packaged, the package's own LocalState; otherwise LocalAppData.
        // The mail is machine-local on purpose: it is a cache of the server,
        // and a roaming profile would copy gigabytes about.
        auto path = DataOverride();
        if (path.empty()) path = PackageLocalState();
        if (path.empty())
        {
            PWSTR folder = nullptr;
            if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &folder)))
                path = std::wstring(folder) + L"\\Kabelpost";
            CoTaskMemFree(folder);
        }
        SHCreateDirectoryExW(nullptr, path.c_str(), nullptr);
        return path + L"\\mail.db";
    }

    MailStore::MailStore(std::wstring const& path, bool readOnly) : m_readOnly(readOnly)
    {
        int flags = readOnly ? SQLITE_OPEN_READONLY : (SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE);
        if (sqlite3_open_v2(Utf8(path).c_str(), &m_db, flags | SQLITE_OPEN_NOMUTEX, nullptr) != SQLITE_OK)
        {
            std::wstring message = m_db ? Json::FromUtf8(sqlite3_errmsg(m_db)) : L"out of memory";
            sqlite3_close(m_db);
            m_db = nullptr;
            throw StoreError{ L"Could not open the mail store: " + message };
        }

        // The writer may hold the lock briefly while committing a batch.
        sqlite3_busy_timeout(m_db, 5000);

        if (!readOnly)
        {
            Execute("PRAGMA journal_mode = WAL");
            Execute("PRAGMA synchronous = NORMAL");
            Migrate();
        }
        Execute("PRAGMA foreign_keys = ON");
    }

    MailStore::~MailStore()
    {
        sqlite3_close(m_db);
    }

    void MailStore::Execute(char const* sql)
    {
        char* error = nullptr;
        if (sqlite3_exec(m_db, sql, nullptr, nullptr, &error) != SQLITE_OK)
        {
            std::wstring message = error ? Json::FromUtf8(error) : L"";
            sqlite3_free(error);
            throw StoreError{ L"Database error: " + message };
        }
    }

    void MailStore::Migrate()
    {
        Execute("CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value TEXT NOT NULL)");

        int version = 0;
        {
            Statement s(m_db, "SELECT value FROM meta WHERE key = 'schema'");
            if (s.Step()) version = std::atoi(s.Utf8Text(0).c_str());
        }

        if (version < 1)
        {
            Transaction t(m_db);
            Execute(R"(
                CREATE TABLE account (
                    id INTEGER PRIMARY KEY,
                    address TEXT NOT NULL UNIQUE COLLATE NOCASE,
                    display_name TEXT NOT NULL DEFAULT '',
                    imap_host TEXT NOT NULL,
                    imap_port INTEGER NOT NULL,
                    imap_security TEXT NOT NULL,
                    user_name TEXT NOT NULL,
                    auth TEXT NOT NULL);
                CREATE TABLE folder (
                    id INTEGER PRIMARY KEY,
                    account_id INTEGER NOT NULL REFERENCES account(id) ON DELETE CASCADE,
                    raw_name TEXT NOT NULL,
                    name TEXT NOT NULL,
                    role TEXT NOT NULL DEFAULT '',
                    delimiter TEXT NOT NULL DEFAULT '/',
                    selectable INTEGER NOT NULL DEFAULT 1,
                    uid_validity INTEGER NOT NULL DEFAULT 0,
                    uid_next INTEGER NOT NULL DEFAULT 0,
                    sort INTEGER NOT NULL DEFAULT 0,
                    UNIQUE (account_id, raw_name));
                CREATE TABLE message (
                    id INTEGER PRIMARY KEY,
                    folder_id INTEGER NOT NULL REFERENCES folder(id) ON DELETE CASCADE,
                    uid INTEGER NOT NULL,
                    seen INTEGER NOT NULL DEFAULT 0,
                    flagged INTEGER NOT NULL DEFAULT 0,
                    answered INTEGER NOT NULL DEFAULT 0,
                    received INTEGER NOT NULL DEFAULT 0,
                    date INTEGER NOT NULL DEFAULT 0,
                    from_name TEXT NOT NULL DEFAULT '',
                    from_address TEXT NOT NULL DEFAULT '',
                    to_text TEXT NOT NULL DEFAULT '',
                    subject TEXT NOT NULL DEFAULT '',
                    message_id TEXT NOT NULL DEFAULT '',
                    size INTEGER NOT NULL DEFAULT 0,
                    preview TEXT NOT NULL DEFAULT '',
                    has_attachments INTEGER NOT NULL DEFAULT 0,
                    UNIQUE (folder_id, uid));
                CREATE INDEX message_by_received ON message (folder_id, received DESC);
                CREATE TABLE body (
                    message_id INTEGER PRIMARY KEY REFERENCES message(id) ON DELETE CASCADE,
                    raw BLOB NOT NULL);
                INSERT OR REPLACE INTO meta (key, value) VALUES ('schema', '1');
            )");
            t.Commit();
            version = 1;
        }

        if (version < 2)
        {
            Transaction t(m_db);
            Execute(R"(
                CREATE TABLE operation (
                    id INTEGER PRIMARY KEY,
                    account_id INTEGER NOT NULL REFERENCES account(id) ON DELETE CASCADE,
                    folder_id INTEGER NOT NULL REFERENCES folder(id) ON DELETE CASCADE,
                    message_id INTEGER,
                    uid INTEGER NOT NULL,
                    kind TEXT NOT NULL,
                    value INTEGER NOT NULL,
                    created INTEGER NOT NULL);
                CREATE INDEX operation_by_account ON operation (account_id, id);
                INSERT OR REPLACE INTO meta (key, value) VALUES ('schema', '2');
            )");
            t.Commit();
            version = 2;
        }

        if (version < 3)
        {
            Transaction t(m_db);
            Execute(R"(
                ALTER TABLE message ADD COLUMN hidden INTEGER NOT NULL DEFAULT 0;
                ALTER TABLE operation ADD COLUMN target INTEGER;
                INSERT OR REPLACE INTO meta (key, value) VALUES ('schema', '3');
            )");
            t.Commit();
            version = 3;
        }

        if (version < 4)
        {
            // Search (DESIGN.md section 7): who, what and the text, by the
            // message's id. Diacritics kept - "möte" is not "mote" - and
            // the tokenizer's case folding does the rest.
            Transaction t(m_db);
            Execute(R"(
                CREATE VIRTUAL TABLE search USING fts5(
                    subject, sender, recipients, body, attachments,
                    tokenize = 'unicode61 remove_diacritics 0');
                CREATE TRIGGER message_gone AFTER DELETE ON message
                    BEGIN DELETE FROM search WHERE rowid = old.id; END;
                INSERT INTO search (rowid, subject, sender, recipients)
                    SELECT id, subject, from_name || ' ' || from_address, to_text FROM message;
                ALTER TABLE body ADD COLUMN indexed INTEGER NOT NULL DEFAULT 0;
                INSERT OR REPLACE INTO meta (key, value) VALUES ('schema', '4');
            )");
            t.Commit();
            version = 4;
        }

        if (version < 5)
        {
            // How far back each folder's mail is here (-1: not all yet;
            // 0: everything; else down to that date), and messages kept
            // for a while because a server search found them.
            Transaction t(m_db);
            Execute(R"(
                ALTER TABLE folder ADD COLUMN history_since INTEGER NOT NULL DEFAULT -1;
                ALTER TABLE message ADD COLUMN keep_until INTEGER NOT NULL DEFAULT 0;
                INSERT OR REPLACE INTO meta (key, value) VALUES ('schema', '5');
            )");
            t.Commit();
            version = 5;
        }

        if (version < 6)
        {
            // Sending (DESIGN.md section 10): where each account sends, the
            // drafts being written, the outbox, what is still to be put on
            // the server, and the people mail goes to and comes from - the
            // senders of mail already here to start with.
            Transaction t(m_db);
            Execute(R"(
                ALTER TABLE account ADD COLUMN smtp_host TEXT NOT NULL DEFAULT '';
                ALTER TABLE account ADD COLUMN smtp_port INTEGER NOT NULL DEFAULT 465;
                ALTER TABLE account ADD COLUMN smtp_security TEXT NOT NULL DEFAULT 'tls';
                ALTER TABLE account ADD COLUMN server_saves_sent INTEGER NOT NULL DEFAULT 0;
                ALTER TABLE folder ADD COLUMN contacts_collected INTEGER NOT NULL DEFAULT 0;
                CREATE TABLE draft (
                    id INTEGER PRIMARY KEY,
                    account_id INTEGER NOT NULL REFERENCES account(id) ON DELETE CASCADE,
                    updated INTEGER NOT NULL,
                    content TEXT NOT NULL,
                    message_id TEXT NOT NULL,
                    uploaded_version INTEGER NOT NULL DEFAULT 0,
                    sending INTEGER NOT NULL DEFAULT 0);
                CREATE TABLE outbox (
                    id INTEGER PRIMARY KEY,
                    account_id INTEGER NOT NULL REFERENCES account(id) ON DELETE CASCADE,
                    draft_id INTEGER REFERENCES draft(id) ON DELETE SET NULL,
                    created INTEGER NOT NULL,
                    send_at INTEGER NOT NULL,
                    raw BLOB NOT NULL,
                    sent_copy BLOB NOT NULL,
                    envelope_from TEXT NOT NULL,
                    recipients TEXT NOT NULL,
                    subject TEXT NOT NULL DEFAULT '',
                    attempts INTEGER NOT NULL DEFAULT 0,
                    error TEXT NOT NULL DEFAULT '',
                    failed INTEGER NOT NULL DEFAULT 0,
                    sending INTEGER NOT NULL DEFAULT 0,
                    answers INTEGER);
                CREATE TABLE upload (
                    id INTEGER PRIMARY KEY,
                    account_id INTEGER NOT NULL REFERENCES account(id) ON DELETE CASCADE,
                    kind TEXT NOT NULL,
                    raw BLOB NOT NULL,
                    message_id TEXT NOT NULL DEFAULT '',
                    created INTEGER NOT NULL);
                CREATE TABLE contact (
                    address TEXT PRIMARY KEY COLLATE NOCASE,
                    name TEXT NOT NULL DEFAULT '',
                    sent INTEGER NOT NULL DEFAULT 0,
                    received INTEGER NOT NULL DEFAULT 0,
                    last INTEGER NOT NULL DEFAULT 0);
                INSERT INTO contact (address, name, received, last)
                    SELECT from_address, MAX(from_name), COUNT(*), MAX(received) FROM message
                    JOIN folder ON folder.id = message.folder_id
                    WHERE from_address <> '' AND folder.role NOT IN ('sent', 'drafts', 'junk', 'trash')
                    GROUP BY from_address COLLATE NOCASE;
                INSERT OR REPLACE INTO meta (key, value) VALUES ('schema', '6');
            )");
            t.Commit();
            version = 6;
        }

        if (version < 7)
        {
            // Forwarded addresses (DESIGN.md section 5): the identities, the
            // ones the user said no to, and each message's addresses - those
            // stored before are collected again by the sync, a batch at a
            // time. Messages sent as an identity through its own server.
            Transaction t(m_db);
            Execute(R"(
                CREATE TABLE identity (
                    id INTEGER PRIMARY KEY,
                    account_id INTEGER NOT NULL REFERENCES account(id) ON DELETE CASCADE,
                    address TEXT NOT NULL UNIQUE COLLATE NOCASE,
                    display_name TEXT NOT NULL DEFAULT '',
                    hide_in_primary INTEGER NOT NULL DEFAULT 1,
                    send_route TEXT NOT NULL DEFAULT 'host',
                    relay_host TEXT NOT NULL DEFAULT '',
                    relay_port INTEGER NOT NULL DEFAULT 587,
                    relay_security TEXT NOT NULL DEFAULT 'starttls',
                    relay_user TEXT NOT NULL DEFAULT '');
                CREATE TABLE identity_dismissed (
                    account_id INTEGER NOT NULL REFERENCES account(id) ON DELETE CASCADE,
                    address TEXT NOT NULL COLLATE NOCASE,
                    PRIMARY KEY (account_id, address));
                CREATE TABLE message_address (
                    message_id INTEGER NOT NULL REFERENCES message(id) ON DELETE CASCADE,
                    address TEXT NOT NULL COLLATE NOCASE,
                    kind TEXT NOT NULL);
                CREATE INDEX message_address_by_message ON message_address (message_id, kind);
                CREATE INDEX message_address_by_address ON message_address (address, kind);
                ALTER TABLE message ADD COLUMN list INTEGER NOT NULL DEFAULT 0;
                ALTER TABLE message ADD COLUMN addressed INTEGER NOT NULL DEFAULT 1;
                UPDATE message SET addressed = 0;
                ALTER TABLE outbox ADD COLUMN identity_id INTEGER;
                ALTER TABLE outbox ADD COLUMN save_copy INTEGER NOT NULL DEFAULT 1;
                INSERT OR REPLACE INTO meta (key, value) VALUES ('schema', '7');
            )");
            t.Commit();
            version = 7;
        }

        if (version < 8)
        {
            // Mail without a Date header takes the server's arrival time, as
            // the sync now stores it. And every folder's history is looked
            // over once more: a backfill whose fetch came back short - as
            // Outlook.com's does for imported items it has yet to convert -
            // was taken as complete.
            Transaction t(m_db);
            Execute(R"(
                UPDATE message SET date = received WHERE date = 0 AND received > 0;
                UPDATE folder SET history_since = -1;
                INSERT OR REPLACE INTO meta (key, value) VALUES ('schema', '8');
            )");
            t.Commit();
            version = 8;
        }

        if (version < 9)
        {
            // A list's own address (List-Post) is kept now, so that a group
            // is not taken for an address of the user's: the list mail
            // already here has its headers read again.
            Transaction t(m_db);
            Execute(R"(
                UPDATE message SET addressed = 0 WHERE list = 1;
                INSERT OR REPLACE INTO meta (key, value) VALUES ('schema', '9');
            )");
            t.Commit();
            version = 9;
        }

        if (version < 10)
        {
            // Mail from an address, looked up for each address suggested as
            // the user's own (SuggestedIdentities).
            Transaction t(m_db);
            Execute(R"(
                CREATE INDEX IF NOT EXISTS message_by_from ON message (from_address COLLATE NOCASE);
                INSERT OR REPLACE INTO meta (key, value) VALUES ('schema', '10');
            )");
            t.Commit();
            version = 10;
        }

        if (version < 11)
        {
            // What the server's copies of an address's mail showed: whether
            // it came in through that address (SuggestionsToCheck).
            Transaction t(m_db);
            Execute(R"(
                CREATE TABLE IF NOT EXISTS identity_evidence (
                    account_id INTEGER NOT NULL REFERENCES account(id) ON DELETE CASCADE,
                    address TEXT NOT NULL COLLATE NOCASE,
                    messages INTEGER NOT NULL DEFAULT 0,
                    checked INTEGER NOT NULL DEFAULT 0,
                    traced INTEGER NOT NULL DEFAULT 0,
                    PRIMARY KEY (account_id, address));
                INSERT OR REPLACE INTO meta (key, value) VALUES ('schema', '11');
            )");
            t.Commit();
            version = 11;
        }

        if (version < 12)
        {
            // A folder the user deleted, gone from the list at once while
            // the server is told (MailStore::DeleteFolder).
            Transaction t(m_db);
            Execute(R"(
                ALTER TABLE folder ADD COLUMN deleting INTEGER NOT NULL DEFAULT 0;
                INSERT OR REPLACE INTO meta (key, value) VALUES ('schema', '12');
            )");
            t.Commit();
            version = 12;
        }

        if (version < 13)
        {
            // A folder the user made, listed at once while the server is
            // told - and kept while the server's list does not have it yet.
            Transaction t(m_db);
            Execute(R"(
                ALTER TABLE folder ADD COLUMN creating INTEGER NOT NULL DEFAULT 0;
                INSERT OR REPLACE INTO meta (key, value) VALUES ('schema', '13');
            )");
            t.Commit();
            version = 13;
        }

        if (version < 14)
        {
            // Promotions: whether a message is one (NULL: not told yet), and
            // the senders the user says are not.
            Transaction t(m_db);
            Execute(R"(
                ALTER TABLE message ADD COLUMN promo INTEGER;
                CREATE INDEX IF NOT EXISTS message_by_promo ON message (folder_id, promo);
                CREATE TABLE IF NOT EXISTS promo_kept (
                    account_id INTEGER NOT NULL REFERENCES account(id) ON DELETE CASCADE,
                    address TEXT NOT NULL COLLATE NOCASE,
                    PRIMARY KEY (account_id, address));
                INSERT OR REPLACE INTO meta (key, value) VALUES ('schema', '14');
            )");
            t.Commit();
            version = 14;
        }

        if (version < 15)
        {
            // Verdicts now take in the exceptions when told: those told
            // before, once.
            Transaction t(m_db);
            Execute((std::string("UPDATE message SET promo = 0 WHERE promo = 1 AND ") + ExceptedSql + ";"
                     "INSERT OR REPLACE INTO meta (key, value) VALUES ('schema', '15');").c_str());
            t.Commit();
            version = 15;
        }

        if (version < 16)
        {
            // A folder's messages and unread counted from an index alone -
            // the summary counts them on every change.
            Transaction t(m_db);
            Execute(R"(
                CREATE INDEX IF NOT EXISTS message_by_state ON message (folder_id, hidden, seen);
                INSERT OR REPLACE INTO meta (key, value) VALUES ('schema', '16');
            )");
            t.Commit();
            version = 16;
        }

        if (version < 17)
        {
            // Promotions counted from an index alone, too.
            Transaction t(m_db);
            Execute(R"(
                DROP INDEX IF EXISTS message_by_promo;
                CREATE INDEX IF NOT EXISTS message_by_promo_state ON message (folder_id, promo, hidden, seen);
                INSERT OR REPLACE INTO meta (key, value) VALUES ('schema', '17');
            )");
            t.Commit();
        }

        if (version < 18)
        {
            // What a message answers, to show it was answered - and how.
            Transaction t(m_db);
            Execute(R"(
                ALTER TABLE message ADD COLUMN in_reply_to TEXT NOT NULL DEFAULT '';
                CREATE INDEX IF NOT EXISTS message_by_in_reply_to ON message (in_reply_to) WHERE in_reply_to <> '';
                INSERT OR REPLACE INTO meta (key, value) VALUES ('schema', '18');
            )");
            t.Commit();
            FillInReplyTo();
        }

        if (version < 19)
        {
            // The History page: what was done, to which messages - where each
            // was, and its Message-ID to find it again for Undo.
            Transaction t(m_db);
            Execute(R"(
                CREATE TABLE IF NOT EXISTS history (
                    id INTEGER PRIMARY KEY,
                    at INTEGER NOT NULL,
                    account_id INTEGER NOT NULL REFERENCES account(id) ON DELETE CASCADE,
                    kind TEXT NOT NULL,
                    target INTEGER NOT NULL DEFAULT 0,
                    target_role TEXT NOT NULL DEFAULT '',
                    from_role TEXT NOT NULL DEFAULT '',
                    place TEXT NOT NULL DEFAULT '',
                    subject TEXT NOT NULL DEFAULT '',
                    who TEXT NOT NULL DEFAULT '',
                    count INTEGER NOT NULL DEFAULT 0,
                    actor TEXT NOT NULL DEFAULT '',
                    undone INTEGER NOT NULL DEFAULT 0);
                CREATE INDEX IF NOT EXISTS history_by_at ON history (at DESC);
                CREATE TABLE IF NOT EXISTS history_item (
                    history_id INTEGER NOT NULL REFERENCES history(id) ON DELETE CASCADE,
                    message_row INTEGER NOT NULL,
                    header TEXT NOT NULL DEFAULT '',
                    folder_id INTEGER NOT NULL);
                CREATE INDEX IF NOT EXISTS history_item_by_history ON history_item (history_id);
                ALTER TABLE operation ADD COLUMN header TEXT NOT NULL DEFAULT '';
                INSERT OR REPLACE INTO meta (key, value) VALUES ('schema', '19');
            )");
            t.Commit();
        }

        if (version < 20)
        {
            // The domain a message may wear the logo of (MessageRecord::Brand):
            // mail stored from now on comes with it, or "" for none; mail
            // stored before is NULL, looked at by Sync::CollectBrands.
            Transaction t(m_db);
            Execute(R"(
                ALTER TABLE message ADD COLUMN brand TEXT;
                INSERT OR REPLACE INTO meta (key, value) VALUES ('schema', '20');
            )");
            t.Commit();
        }

        if (version < 21)
        {
            // The calendar: an account's calendars (going with the account)
            // and feeds (no account), and the events fetched of each.
            Transaction t(m_db);
            Execute(R"(
                CREATE TABLE IF NOT EXISTS calendar (
                    id INTEGER PRIMARY KEY,
                    account_id INTEGER REFERENCES account(id) ON DELETE CASCADE,
                    remote_id TEXT NOT NULL,
                    name TEXT NOT NULL DEFAULT '',
                    colour TEXT NOT NULL DEFAULT '',
                    shown INTEGER NOT NULL DEFAULT 1,
                    synced INTEGER NOT NULL DEFAULT 0,
                    problem TEXT NOT NULL DEFAULT '');
                CREATE TABLE IF NOT EXISTS event (
                    id INTEGER PRIMARY KEY,
                    calendar_id INTEGER NOT NULL REFERENCES calendar(id) ON DELETE CASCADE,
                    key TEXT NOT NULL,
                    start INTEGER NOT NULL,
                    end INTEGER NOT NULL,
                    all_day INTEGER NOT NULL DEFAULT 0,
                    title TEXT NOT NULL DEFAULT '',
                    location TEXT NOT NULL DEFAULT '',
                    notes TEXT NOT NULL DEFAULT '',
                    organizer TEXT NOT NULL DEFAULT '',
                    url TEXT NOT NULL DEFAULT '',
                    tentative INTEGER NOT NULL DEFAULT 0,
                    free INTEGER NOT NULL DEFAULT 0);
                CREATE INDEX IF NOT EXISTS event_by_start ON event (start);
                CREATE INDEX IF NOT EXISTS event_by_calendar ON event (calendar_id, start);
                INSERT OR REPLACE INTO meta (key, value) VALUES ('schema', '21');
            )");
            t.Commit();
        }
        if (version < 22)
        {
            // Writing to the calendar: which calendars may be written to,
            // and which events are the user's own and which repeat. Known
            // from the next fetch on.
            Transaction t(m_db);
            Execute(R"(
                ALTER TABLE calendar ADD COLUMN writable INTEGER NOT NULL DEFAULT 0;
                ALTER TABLE event ADD COLUMN own INTEGER NOT NULL DEFAULT 0;
                ALTER TABLE event ADD COLUMN repeats INTEGER NOT NULL DEFAULT 0;
                INSERT OR REPLACE INTO meta (key, value) VALUES ('schema', '22');
            )");
            t.Commit();
        }
        if (version < 23)
        {
            // The flagged mail, apart: counting it for the tray's summary
            // walked every message - a third of a second on 100,000 - for
            // the few there are.
            Transaction t(m_db);
            Execute(R"(
                CREATE INDEX IF NOT EXISTS message_flagged ON message (folder_id) WHERE flagged = 1;
                INSERT OR REPLACE INTO meta (key, value) VALUES ('schema', '23');
            )");
            t.Commit();
        }
    }

    // ---------------------------------------------------------------- accounts

    int64_t MailStore::SaveAccount(AccountRecord const& a)
    {
        Statement s(m_db, R"(
            INSERT INTO account (address, display_name, imap_host, imap_port, imap_security, user_name, auth,
                                 smtp_host, smtp_port, smtp_security, server_saves_sent)
            VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11)
            ON CONFLICT (address) DO UPDATE SET
                display_name = excluded.display_name, imap_host = excluded.imap_host,
                imap_port = excluded.imap_port, imap_security = excluded.imap_security,
                user_name = excluded.user_name, auth = excluded.auth, smtp_host = excluded.smtp_host,
                smtp_port = excluded.smtp_port, smtp_security = excluded.smtp_security,
                server_saves_sent = excluded.server_saves_sent
            RETURNING id)");
        s.Bind(1, a.Address).Bind(2, a.DisplayName).Bind(3, a.ImapHost).Bind(4, a.ImapPort)
            .Bind(5, a.ImapSecurity).Bind(6, a.UserName).Bind(7, a.Auth).Bind(8, a.SmtpHost).Bind(9, a.SmtpPort)
            .Bind(10, a.SmtpSecurity).Bind(11, a.ServerSavesSent ? 1 : 0);
        if (!s.Step()) throw StoreError{ L"The account was not saved" };
        return s.Int(0);
    }

    std::vector<AccountRecord> MailStore::Accounts()
    {
        std::vector<AccountRecord> accounts;
        Statement s(m_db, (std::string("SELECT ") + AccountColumns + " FROM account ORDER BY id").c_str());
        while (s.Step()) accounts.push_back(ReadAccount(s));
        return accounts;
    }

    std::optional<AccountRecord> MailStore::Account(int64_t id)
    {
        Statement s(m_db, (std::string("SELECT ") + AccountColumns + " FROM account WHERE id = ?1").c_str());
        s.Bind(1, id);
        if (!s.Step()) return std::nullopt;
        return ReadAccount(s);
    }

    void MailStore::RemoveAccount(int64_t id)
    {
        // Foreign keys cascade to folders, messages, bodies and operations;
        // the message trigger takes the search entries with them.
        Statement s(m_db, "DELETE FROM account WHERE id = ?1");
        s.Bind(1, id);
        s.Run();
    }

    // ---------------------------------------------------------------- folders

    bool MailStore::ReplaceFolders(int64_t accountId, std::vector<FolderRecord> const& folders)
    {
        Transaction t(m_db);

        // As it was, to tell whether the list on the left changes.
        auto shown = [&]
        {
            std::vector<std::tuple<std::string, std::wstring, std::string, bool>> list;
            Statement s(m_db, "SELECT raw_name, name, role, selectable FROM folder WHERE account_id = ?1 ORDER BY sort");
            s.Bind(1, accountId);
            while (s.Step()) list.emplace_back(s.Utf8Text(0), s.Text(1), s.Utf8Text(2), s.Int(3) != 0);
            return list;
        };
        auto before = shown();

        Statement upsert(m_db, R"(
            INSERT INTO folder (account_id, raw_name, name, role, delimiter, selectable, sort)
            VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7)
            ON CONFLICT (account_id, raw_name) DO UPDATE SET
                name = excluded.name, role = excluded.role, delimiter = excluded.delimiter,
                selectable = excluded.selectable, sort = excluded.sort)");
        int sort = 0;
        std::set<std::string> present;
        for (auto const& f : folders)
        {
            upsert.Bind(1, accountId).Bind(2, f.RawName).Bind(3, f.Name).Bind(4, f.Role)
                .Bind(5, std::wstring(1, f.Delimiter)).Bind(6, f.Selectable ? 1 : 0).Bind(7, sort++);
            upsert.Run();
            present.insert(f.RawName);
        }

        // Folders deleted on the server go, with their messages.
        std::vector<int64_t> gone;
        {
            Statement all(m_db, "SELECT id, raw_name FROM folder WHERE account_id = ?1 AND creating = 0");
            all.Bind(1, accountId);
            while (all.Step())
                if (!present.contains(all.Utf8Text(1))) gone.push_back(all.Int(0));
        }
        Statement remove(m_db, "DELETE FROM folder WHERE id = ?1");
        for (auto id : gone)
        {
            remove.Bind(1, id);
            remove.Run();
        }

        bool changed = shown() != before;
        t.Commit();
        return changed;
    }

    std::vector<FolderRecord> MailStore::Folders(int64_t accountId, bool counted)
    {
        std::vector<FolderRecord> folders;
        // Uncounted: the same columns, the counts left at 0.
        Statement s(m_db, (std::string("SELECT ") +
                           (counted ? std::string(FolderColumns)
                                    : "id, account_id, raw_name, name, role, delimiter, selectable, uid_validity, uid_next, 0, 0") +
                           " FROM folder WHERE account_id = ?1 AND deleting = 0 ORDER BY sort").c_str());
        s.Bind(1, accountId);
        while (s.Step()) folders.push_back(ReadFolder(s));
        return folders;
    }

    std::optional<FolderRecord> MailStore::Folder(int64_t id, bool counted)
    {
        Statement s(m_db, (std::string("SELECT ") +
                           (counted ? std::string(FolderColumns)
                                    : "id, account_id, raw_name, name, role, delimiter, selectable, uid_validity, uid_next, 0, 0") +
                           " FROM folder WHERE id = ?1").c_str());
        s.Bind(1, id);
        if (!s.Step()) return std::nullopt;
        return ReadFolder(s);
    }

    std::optional<FolderRecord> MailStore::FindFolder(std::wstring const& address, std::string const& key)
    {
        // Uncounted: callers want which folder.
        Statement s(m_db, (std::string("SELECT ") + "id, account_id, raw_name, name, role, delimiter, selectable, uid_validity, uid_next, 0, 0" + R"(
            FROM folder WHERE account_id = (SELECT id FROM account WHERE address = ?1)
            AND deleting = 0 AND (role = ?2 OR (role = '' AND raw_name = ?2)) ORDER BY sort LIMIT 1)").c_str());
        s.Bind(1, address).Bind(2, key);
        if (!s.Step()) return std::nullopt;
        return ReadFolder(s);
    }

    void MailStore::SetFolderState(int64_t folderId, uint32_t uidValidity, uint32_t uidNext)
    {
        Statement s(m_db, "UPDATE folder SET uid_validity = ?2, uid_next = ?3 WHERE id = ?1");
        s.Bind(1, folderId).Bind(2, uidValidity).Bind(3, uidNext);
        s.Run();
    }

    void MailStore::ClearFolder(int64_t folderId)
    {
        Statement s(m_db, "DELETE FROM message WHERE folder_id = ?1");
        s.Bind(1, folderId);
        s.Run();
    }

    // ---------------------------------------------------------------- messages

    void MailStore::AddMessages(int64_t folderId, std::vector<MessageRecord> const& messages)
    {
        if (messages.empty()) return;
        Transaction t(m_db);
        Statement s(m_db, R"(
            INSERT INTO message (folder_id, uid, seen, flagged, answered, received, date, from_name,
                                 from_address, to_text, subject, message_id, size, preview, has_attachments, keep_until,
                                 in_reply_to, brand)
            VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13, ?14, ?15, ?16, ?17, COALESCE(?18, ''))
            ON CONFLICT (folder_id, uid) DO UPDATE SET
                seen = excluded.seen, flagged = excluded.flagged, answered = excluded.answered,
                brand = CASE WHEN brand IS NULL OR excluded.brand <> '' THEN excluded.brand ELSE brand END,
                preview = CASE WHEN excluded.preview <> '' THEN excluded.preview ELSE preview END,
                keep_until = MAX(keep_until, excluded.keep_until))");
        // New messages into the index; for one already there only the flags
        // changed, and its entry stands.
        Statement index(m_db, R"(
            INSERT INTO search (rowid, subject, sender, recipients)
            SELECT id, ?2, ?3, ?4 FROM message WHERE folder_id = ?5 AND uid = ?1
            AND NOT EXISTS (SELECT 1 FROM search WHERE rowid = message.id))");
        for (auto const& m : messages)
        {
            s.Bind(1, folderId).Bind(2, m.Uid).Bind(3, m.Seen ? 1 : 0).Bind(4, m.Flagged ? 1 : 0)
                .Bind(5, m.Answered ? 1 : 0).Bind(6, m.Received).Bind(7, m.Date).Bind(8, m.FromName)
                .Bind(9, m.FromAddress).Bind(10, m.To).Bind(11, m.Subject).Bind(12, m.MessageId)
                .Bind(13, static_cast<int64_t>(m.Size)).Bind(14, m.Preview).Bind(15, m.HasAttachments ? 1 : 0)
                .Bind(16, m.KeepUntil).Bind(17, m.InReplyTo);
            if (m.Brand) s.Bind(18, *m.Brand);
            else s.BindNull(18);
            s.Run();
            index.Bind(1, m.Uid).Bind(2, m.Subject).Bind(3, m.FromName + L" " + m.FromAddress).Bind(4, m.To).Bind(5, folderId);
            index.Run();
            if (m.Addressed)
            {
                Statement id(m_db, "SELECT id FROM message WHERE folder_id = ?1 AND uid = ?2");
                id.Bind(1, folderId).Bind(2, m.Uid);
                if (id.Step()) SetAddresses(id.Int(0), m.Addresses, m.List);
            }
        }
        t.Commit();
    }

    uint32_t MailStore::MaxUid(int64_t folderId)
    {
        Statement s(m_db, "SELECT COALESCE(MAX(uid), 0) FROM message WHERE folder_id = ?1");
        s.Bind(1, folderId);
        return s.Step() ? static_cast<uint32_t>(s.Int(0)) : 0;
    }

    namespace
    {
        /// The conditions a filter adds to a query of messages, and the
        /// values they take, numbered on from first.
        std::string FilterSql(IdentityFilter const& filter, int first, std::vector<std::wstring>& values)
        {
            auto next = [&](std::wstring const& value)
            {
                values.push_back(value);
                return "?" + std::to_string(first + static_cast<int>(values.size()) - 1);
            };
            std::string kinds = filter.Sent ? "('f')" : "('d','t')";
            std::string sql;
            // As sets of messages, gathered by address (its index), not a
            // look per message: on a 100,000-message Inbox the difference
            // is 10 ms against 300.
            if (!filter.Only.empty())
                sql += " AND message.id IN (SELECT a.message_id FROM message_address a WHERE a.kind IN " + kinds +
                       " AND a.address = " + next(filter.Only) + ")";
            if (!filter.Hide.empty())
            {
                std::string list;
                for (auto const& address : filter.Hide) list += (list.empty() ? "" : ",") + next(address);
                sql += " AND NOT (message.id IN (SELECT a.message_id FROM message_address a WHERE a.kind IN " + kinds +
                       " AND a.address IN (" + list + "))";
                // Written to the account's own address as well: it stays.
                if (!filter.Sent && !filter.Own.empty())
                    // Looked at only for the few sent to a hidden address -
                    // as a set it would gather all the account's mail.
                    sql += " AND NOT EXISTS (SELECT 1 FROM message_address a WHERE a.message_id = message.id AND a.kind = 't'"
                           " AND a.address = " + next(filter.Own) + ")";
                sql += ")";
            }
            return sql;
        }
    }

    namespace
    {
        // A promotion, as the user would have it: told one, and not from a
        // sender the user keeps or has written to (in that account's Sent).

        std::string NotPromotionSql()
        {
            return std::string(" AND NOT (1") + PromotionSql + ")";
        }

        std::wstring LowerText(std::wstring text); // below
    }

    std::vector<MessageRecord> MailStore::Messages(int64_t folderId, int limit, int offset, IdentityFilter const* filter,
                                                   bool withoutPromotions)
    {
        std::vector<MessageRecord> messages;
        std::vector<std::wstring> values;
        std::string where = filter ? FilterSql(*filter, 4, values) : "";
        if (withoutPromotions) where += NotPromotionSql();
        Statement s(m_db, (std::string("SELECT ") + MessageColumns + " FROM message WHERE folder_id = ?1 AND hidden = 0" + where +
                           " ORDER BY received DESC, uid DESC LIMIT ?2 OFFSET ?3").c_str());
        s.Bind(1, folderId).Bind(2, limit).Bind(3, offset);
        for (size_t i = 0; i < values.size(); ++i) s.Bind(static_cast<int>(4 + i), values[i]);
        while (s.Step()) messages.push_back(ReadMessage(s));
        return messages;
    }

    std::vector<std::pair<int64_t, uint32_t>> MailStore::UnclassifiedPromotions(int64_t folderId, int limit)
    {
        std::vector<std::pair<int64_t, uint32_t>> found;
        Statement s(m_db, "SELECT id, uid FROM message WHERE folder_id = ?1 AND promo IS NULL ORDER BY uid DESC LIMIT ?2");
        s.Bind(1, folderId).Bind(2, limit);
        while (s.Step()) found.emplace_back(s.Int(0), static_cast<uint32_t>(s.Int(1)));
        return found;
    }

    void MailStore::SetPromotions(std::vector<std::pair<int64_t, bool>> const& verdicts)
    {
        Transaction t(m_db);
        Statement s(m_db, (std::string("UPDATE message SET promo = ?2 AND NOT ") + ExceptedSql + " WHERE id = ?1").c_str());
        for (auto const& [id, promo] : verdicts)
        {
            s.Bind(1, id).Bind(2, promo ? 1 : 0);
            s.Run();
        }
        t.Commit();
    }

    int MailStore::ClassifyPromotionsByHeaders(int64_t folderId)
    {
        Statement s(m_db, (std::string(R"(
            UPDATE message SET promo = (list = 1 AND NOT EXISTS (SELECT 1 FROM message_address l
                                                                  WHERE l.message_id = message.id AND l.kind = 'l')
                                        AND NOT )") + ExceptedSql + R"()
            WHERE folder_id = ?1 AND promo IS NULL)").c_str());
        s.Bind(1, folderId);
        s.Run();
        return sqlite3_changes(m_db);
    }

    bool MailStore::IsPromotion(int64_t messageId)
    {
        Statement s(m_db, (std::string("SELECT 1 FROM message WHERE id = ?1 AND ((1") + PromotionSql +
                           ") OR folder_id IN (SELECT id FROM folder WHERE raw_name = ?2))").c_str());
        s.Bind(1, messageId).Bind(2, std::string(PromotionsFolder));
        return s.Step();
    }

    std::vector<MessageRecord> MailStore::Promotions(int64_t accountId, int limit, IdentityFilter const* filter)
    {
        std::vector<MessageRecord> messages;
        auto inbox = FolderWithRole(accountId, "inbox");
        std::vector<std::wstring> values;
        std::string where = filter ? FilterSql(*filter, 5, values) : "";
        // The Inbox's and the folder's apart, each on its index, then joined.
        Statement s(m_db, (std::string("SELECT ") + MessageColumns + " FROM message WHERE hidden = 0 AND folder_id = ?1" +
                           PromotionSql + where + " UNION ALL SELECT " + MessageColumns +
                           " FROM message WHERE hidden = 0 AND folder_id = (SELECT id FROM folder WHERE account_id = ?2 AND raw_name = ?3)" +
                           where + " ORDER BY received DESC, uid DESC LIMIT ?4").c_str());
        s.Bind(1, inbox ? inbox->Id : int64_t{ -1 }).Bind(2, accountId).Bind(3, std::string(PromotionsFolder)).Bind(4, limit);
        for (size_t i = 0; i < values.size(); ++i) s.Bind(static_cast<int>(5 + i), values[i]);
        while (s.Step()) messages.push_back(ReadMessage(s));
        return messages;
    }

    void MailStore::KeepSender(int64_t accountId, std::wstring const& address)
    {
        Transaction t(m_db);
        {
            Statement s(m_db, "INSERT OR IGNORE INTO promo_kept (account_id, address) VALUES (?1, ?2)");
            s.Bind(1, accountId).Bind(2, LowerText(address));
            s.Run();
        }
        Statement s(m_db, R"(
            UPDATE message SET promo = 0 WHERE promo = 1 AND from_address = ?2 COLLATE NOCASE
              AND folder_id IN (SELECT id FROM folder WHERE account_id = ?1))");
        s.Bind(1, accountId).Bind(2, address);
        s.Run();
        t.Commit();
    }

    namespace
    {
        // Hidden here, and queued to move many to a command.
        int HideAndQueueMany(sqlite3* db, int64_t accountId, int64_t fromFolderId, int64_t toFolderId,
                             std::vector<std::pair<int64_t, uint32_t>> const& messages)
        {
            Statement hide(db, "UPDATE message SET hidden = 1 WHERE id = ?1");
            Statement drop(db, "DELETE FROM operation WHERE message_id = ?1");
            Statement queue(db, R"(
                INSERT INTO operation (account_id, folder_id, message_id, uid, kind, value, target, created)
                VALUES (?1, ?2, ?3, ?4, 'moveMany', 1, ?5, strftime('%s','now')))");
            for (auto const& [id, uid] : messages)
            {
                hide.Bind(1, id);
                hide.Run();
                drop.Bind(1, id);
                drop.Run();
                queue.Bind(1, accountId).Bind(2, fromFolderId).Bind(3, id).Bind(4, uid).Bind(5, toFolderId);
                queue.Run();
            }
            return static_cast<int>(messages.size());
        }
    }

    int MailStore::QueuePromotionMoves(int64_t accountId, int64_t targetFolderId, int limit)
    {
        auto inbox = FolderWithRole(accountId, "inbox");
        if (!inbox) return 0;
        Transaction t(m_db);
        std::vector<std::pair<int64_t, uint32_t>> moving;
        {
            // Who the user has written to since it was told stays all the same.
            Statement s(m_db, (std::string("SELECT id, uid FROM message WHERE folder_id = ?1 AND hidden = 0") + PromotionSql +
                               " AND NOT " + ExceptedSql + " ORDER BY uid LIMIT ?2").c_str());
            s.Bind(1, inbox->Id).Bind(2, limit);
            while (s.Step()) moving.emplace_back(s.Int(0), static_cast<uint32_t>(s.Int(1)));
        }
        int count = HideAndQueueMany(m_db, accountId, inbox->Id, targetFolderId, moving);
        t.Commit();
        return count;
    }

    int MailStore::QueueEmptyFolder(int64_t folderId)
    {
        auto folder = Folder(folderId);
        if (!folder) return 0;
        Transaction t(m_db);
        std::vector<std::pair<int64_t, uint32_t>> going;
        {
            Statement s(m_db, "SELECT id, uid FROM message WHERE folder_id = ?1 AND hidden = 0 ORDER BY uid");
            s.Bind(1, folderId);
            while (s.Step()) going.emplace_back(s.Int(0), static_cast<uint32_t>(s.Int(1)));
        }
        Statement hide(m_db, "UPDATE message SET hidden = 1 WHERE id = ?1");
        Statement drop(m_db, "DELETE FROM operation WHERE message_id = ?1");
        Statement queue(m_db, R"(
            INSERT INTO operation (account_id, folder_id, message_id, uid, kind, value, target, created)
            VALUES (?1, ?2, ?3, ?4, 'expungeMany', 1, 0, strftime('%s','now')))");
        for (auto const& [id, uid] : going)
        {
            hide.Bind(1, id);
            hide.Run();
            drop.Bind(1, id);
            drop.Run();
            queue.Bind(1, folder->AccountId).Bind(2, folderId).Bind(3, id).Bind(4, uid);
            queue.Run();
        }
        t.Commit();
        return static_cast<int>(going.size());
    }

    int MailStore::QueueMoveAll(int64_t fromFolderId, int64_t toFolderId)
    {
        auto from = Folder(fromFolderId);
        if (!from) return 0;
        Transaction t(m_db);
        std::vector<std::pair<int64_t, uint32_t>> moving;
        {
            Statement s(m_db, "SELECT id, uid FROM message WHERE folder_id = ?1 AND hidden = 0 ORDER BY uid");
            s.Bind(1, fromFolderId);
            while (s.Step()) moving.emplace_back(s.Int(0), static_cast<uint32_t>(s.Int(1)));
        }
        int count = HideAndQueueMany(m_db, from->AccountId, fromFolderId, toFolderId, moving);
        t.Commit();
        return count;
    }

    void MailStore::UnreadKeys(int64_t folderId, IdentityFilter const& filter, std::set<std::string>& keys)
    {
        // The Message-ID where there is one: the same message under two of
        // Gmail's labels is one message.
        std::vector<std::wstring> values;
        std::string where = FilterSql(filter, 2, values);
        Statement s(m_db, ("SELECT CASE WHEN message_id <> '' THEN message_id ELSE '#' || id END FROM message "
                           "WHERE folder_id = ?1 AND hidden = 0 AND seen = 0" + where).c_str());
        s.Bind(1, folderId);
        for (size_t i = 0; i < values.size(); ++i) s.Bind(static_cast<int>(2 + i), values[i]);
        while (s.Step()) keys.insert(s.Utf8Text(0));
    }

    std::pair<int, int> MailStore::Count(int64_t folderId, IdentityFilter const& filter)
    {
        // An account's folder without its forwarded addresses' mail: all of
        // it (the state index counts that) less the few kept apart - rather
        // than every message looked at.
        if (filter.Only.empty() && !filter.Hide.empty())
        {
            IdentityFilter apart = filter;
            apart.Hide.clear();
            std::vector<std::wstring> values;
            std::string kinds = filter.Sent ? "('f')" : "('d','t')";
            std::string list;
            for (auto const& address : filter.Hide)
            {
                values.push_back(address);
                list += (list.empty() ? "?" : ",?") + std::to_string(1 + values.size());
            }
            std::string own;
            if (!filter.Sent && !filter.Own.empty())
            {
                values.push_back(filter.Own);
                own = " AND NOT EXISTS (SELECT 1 FROM message_address a WHERE a.message_id = message.id AND a.kind = 't'"
                      " AND a.address = ?" + std::to_string(1 + values.size()) + ")";
            }
            Statement s(m_db, ("SELECT (SELECT COUNT(*) FROM message WHERE folder_id = ?1 AND hidden = 0),"
                               " (SELECT COUNT(*) FROM message WHERE folder_id = ?1 AND hidden = 0 AND seen = 0),"
                               " (SELECT COUNT(*) FROM message WHERE folder_id = ?1 AND hidden = 0 AND message.id IN"
                               "   (SELECT a.message_id FROM message_address a WHERE a.kind IN " + kinds + " AND a.address IN (" + list + "))" + own + "),"
                               " (SELECT COUNT(*) FROM message WHERE folder_id = ?1 AND hidden = 0 AND seen = 0 AND message.id IN"
                               "   (SELECT a.message_id FROM message_address a WHERE a.kind IN " + kinds + " AND a.address IN (" + list + "))" + own + ")").c_str());
            s.Bind(1, folderId);
            for (size_t i = 0; i < values.size(); ++i) s.Bind(static_cast<int>(2 + i), values[i]);
            if (!s.Step()) return { 0, 0 };
            return { static_cast<int>(s.Int(0) - s.Int(2)), static_cast<int>(s.Int(1) - s.Int(3)) };
        }
        std::vector<std::wstring> values;
        std::string where = FilterSql(filter, 2, values);
        Statement s(m_db, ("SELECT COUNT(*), COALESCE(SUM(seen = 0), 0) FROM message WHERE folder_id = ?1 AND hidden = 0" + where).c_str());
        s.Bind(1, folderId);
        for (size_t i = 0; i < values.size(); ++i) s.Bind(static_cast<int>(2 + i), values[i]);
        if (!s.Step()) return { 0, 0 };
        return { static_cast<int>(s.Int(0)), static_cast<int>(s.Int(1)) };
    }

    std::optional<MessageRecord> MailStore::Message(int64_t id)
    {
        Statement s(m_db, (std::string("SELECT ") + MessageColumns + " FROM message WHERE id = ?1").c_str());
        s.Bind(1, id);
        if (!s.Step()) return std::nullopt;
        return ReadMessage(s);
    }

    std::vector<MessageRecord> MailStore::MessagesWithoutBody(int64_t folderId, int limit, uint64_t maxSize)
    {
        std::vector<MessageRecord> messages;
        Statement s(m_db, (std::string("SELECT ") + MessageColumns + R"(
            FROM message WHERE folder_id = ?1 AND size <= ?2 AND hidden = 0
            AND NOT EXISTS (SELECT 1 FROM body WHERE body.message_id = message.id)
            ORDER BY received DESC LIMIT ?3)").c_str());
        s.Bind(1, folderId).Bind(2, static_cast<int64_t>(maxSize)).Bind(3, limit);
        while (s.Step()) messages.push_back(ReadMessage(s));
        return messages;
    }

    uint32_t MailStore::MinUid(int64_t folderId)
    {
        Statement s(m_db, "SELECT COALESCE(MIN(uid), 0) FROM message WHERE folder_id = ?1");
        s.Bind(1, folderId);
        return s.Step() ? static_cast<uint32_t>(s.Int(0)) : 0;
    }

    uint32_t MailStore::RecentUidFloor(int64_t folderId, int count)
    {
        Statement s(m_db, "SELECT uid FROM message WHERE folder_id = ?1 ORDER BY uid DESC LIMIT 1 OFFSET ?2");
        s.Bind(1, folderId).Bind(2, count - 1);
        return s.Step() ? static_cast<uint32_t>(s.Int(0)) : MinUid(folderId);
    }

    bool MailStore::HistoryComplete(int64_t folderId, long long keepSince)
    {
        Statement s(m_db, "SELECT history_since FROM folder WHERE id = ?1");
        s.Bind(1, folderId);
        if (!s.Step()) return true;
        long long since = s.Int(0);
        // Complete for everything covers any limit; complete down to a date
        // covers any later one.
        return since == 0 || (since > 0 && keepSince > 0 && since <= keepSince);
    }

    void MailStore::SetHistoryComplete(int64_t folderId, long long keepSince)
    {
        Statement s(m_db, "UPDATE folder SET history_since = ?2 WHERE id = ?1");
        s.Bind(1, folderId).Bind(2, keepSince);
        s.Run();
    }

    int MailStore::Prune(int64_t folderId, long long keepSince)
    {
        if (keepSince <= 0) return 0;
        Statement s(m_db, R"(
            DELETE FROM message WHERE folder_id = ?1 AND received < ?2 AND hidden = 0
            AND keep_until < strftime('%s','now')
            AND NOT EXISTS (SELECT 1 FROM operation WHERE operation.message_id = message.id))");
        s.Bind(1, folderId).Bind(2, keepSince);
        s.Run();
        return sqlite3_changes(m_db);
    }

    namespace
    {
        // SetFlag's change, in the caller's transaction.
        void SetFlagIn(sqlite3* db, int64_t messageId, std::string const& kind, bool value)
        {
            char const* column = kind == "seen" ? "seen" : kind == "flagged" ? "flagged" : kind == "answered" ? "answered" : nullptr;
            if (!column) throw StoreError{ L"Unknown flag" };
            int64_t folderId = 0, accountId = 0;
            uint32_t uid = 0;
            {
                Statement s(db, R"(
                    SELECT message.folder_id, folder.account_id, message.uid FROM message
                    JOIN folder ON folder.id = message.folder_id WHERE message.id = ?1)");
                s.Bind(1, messageId);
                if (!s.Step()) return; // gone meanwhile
                folderId = s.Int(0);
                accountId = s.Int(1);
                uid = static_cast<uint32_t>(s.Int(2));
            }
            {
                Statement s(db, (std::string("UPDATE message SET ") + column + " = ?2 WHERE id = ?1").c_str());
                s.Bind(1, messageId).Bind(2, value ? 1 : 0);
                s.Run();
            }
            {
                Statement s(db, "DELETE FROM operation WHERE message_id = ?1 AND kind = ?2");
                s.Bind(1, messageId).Bind(2, kind);
                s.Run();
            }
            {
                Statement s(db, R"(
                    INSERT INTO operation (account_id, folder_id, message_id, uid, kind, value, created)
                    VALUES (?1, ?2, ?3, ?4, ?5, ?6, strftime('%s','now')))");
                s.Bind(1, accountId).Bind(2, folderId).Bind(3, messageId).Bind(4, uid).Bind(5, kind).Bind(6, value ? 1 : 0);
                s.Run();
            }
        }
    }

    void MailStore::SetFlag(int64_t messageId, std::string const& kind, bool value)
    {
        Transaction t(m_db);
        SetFlagIn(m_db, messageId, kind, value);
        t.Commit();
    }

    namespace
    {
        struct UnreadRow
        {
            int64_t Id;
            int64_t FolderId;
            uint32_t Uid;
            std::string MessageId;
        };

        // Read here at once, each queued for the server ("seen", sent up
        // many to a command); with copiesToo (Gmail) the same message under
        // the account's other labels too. In the caller's transaction.
        void MarkRowsRead(sqlite3* db, int64_t accountId, std::vector<UnreadRow> const& rows, bool copiesToo)
        {
            Statement seen(db, "UPDATE message SET seen = 1 WHERE id = ?1");
            Statement drop(db, "DELETE FROM operation WHERE message_id = ?1 AND kind = 'seen'");
            Statement queue(db, R"(
                INSERT INTO operation (account_id, folder_id, message_id, uid, kind, value, created)
                VALUES (?1, ?2, ?3, ?4, 'seen', 1, strftime('%s','now')))");
            Statement copies(db, R"(
                UPDATE message SET seen = 1 WHERE seen = 0 AND message_id = ?1
                  AND folder_id IN (SELECT id FROM folder WHERE account_id = ?2))");
            for (auto const& m : rows)
            {
                seen.Bind(1, m.Id);
                seen.Run();
                drop.Bind(1, m.Id);
                drop.Run();
                queue.Bind(1, accountId).Bind(2, m.FolderId).Bind(3, m.Id).Bind(4, m.Uid);
                queue.Run();
                if (copiesToo && !m.MessageId.empty())
                {
                    copies.Bind(1, m.MessageId).Bind(2, accountId);
                    copies.Run();
                }
            }
        }
    }

    bool MailStore::CountsAsUnread(FolderRecord const& folder)
    {
        return folder.Role != "junk" && folder.Role != "trash" && folder.Role != "sent" && folder.Role != "drafts" &&
               folder.Role != "all" && folder.Role != "flagged";
    }

    int MailStore::MarkAddressRead(int64_t accountId, std::wstring const& address, bool copiesToo,
                                   std::vector<int64_t>* marked)
    {
        int count = 0;
        for (auto const& folder : Folders(accountId, false))
        {
            if (!folder.Selectable || !CountsAsUnread(folder)) continue;
            auto filter = FilterFor(address, folder);
            count += MarkAllRead(folder.Id, filter.Empty() ? nullptr : &filter, copiesToo, marked);
        }
        return count;
    }

    int MailStore::MarkAllRead(int64_t folderId, IdentityFilter const* filter, bool copiesToo, std::vector<int64_t>* marked)
    {
        auto folder = Folder(folderId);
        if (!folder) return 0;
        Transaction t(m_db);
        std::vector<UnreadRow> unread;
        {
            std::vector<std::wstring> values;
            std::string where = filter ? FilterSql(*filter, 2, values) : std::string();
            Statement s(m_db, ("SELECT id, uid, message_id FROM message WHERE folder_id = ?1 AND hidden = 0 AND seen = 0" + where).c_str());
            s.Bind(1, folderId);
            for (size_t i = 0; i < values.size(); ++i) s.Bind(static_cast<int>(2 + i), values[i]);
            while (s.Step()) unread.push_back({ s.Int(0), folderId, static_cast<uint32_t>(s.Int(1)), s.Utf8Text(2) });
        }
        MarkRowsRead(m_db, folder->AccountId, unread, copiesToo);
        t.Commit();
        if (marked)
            for (auto const& m : unread) marked->push_back(m.Id);
        return static_cast<int>(unread.size());
    }

    int MailStore::MarkPromotionsRead(int64_t accountId, bool copiesToo, std::vector<int64_t>* marked, IdentityFilter const* filter)
    {
        // The Promotions entry's: the Inbox's promotions and the Promotions
        // folder's mail - as the entry lists them, an address's only.
        auto inbox = FolderWithRole(accountId, "inbox");
        Transaction t(m_db);
        std::vector<UnreadRow> unread;
        {
            std::vector<std::wstring> values;
            std::string where = filter ? FilterSql(*filter, 4, values) : "";
            Statement s(m_db, (std::string("SELECT id, folder_id, uid, message_id FROM message WHERE hidden = 0 AND seen = 0 AND "
                                           "((folder_id = ?1") + PromotionSql +
                               ") OR folder_id = (SELECT id FROM folder WHERE account_id = ?2 AND raw_name = ?3))" + where).c_str());
            s.Bind(1, inbox ? inbox->Id : int64_t{ -1 }).Bind(2, accountId).Bind(3, std::string(PromotionsFolder));
            for (size_t i = 0; i < values.size(); ++i) s.Bind(static_cast<int>(4 + i), values[i]);
            while (s.Step()) unread.push_back({ s.Int(0), s.Int(1), static_cast<uint32_t>(s.Int(2)), s.Utf8Text(3) });
        }
        // Folder by folder, so the server gets them a folder at a time.
        std::stable_sort(unread.begin(), unread.end(), [](auto const& a, auto const& b) { return a.FolderId < b.FolderId; });
        MarkRowsRead(m_db, accountId, unread, copiesToo);
        t.Commit();
        if (marked)
            for (auto const& m : unread) marked->push_back(m.Id);
        return static_cast<int>(unread.size());
    }

    std::vector<Operation> MailStore::PendingOperations(int64_t accountId)
    {
        std::vector<Operation> operations;
        Statement s(m_db, R"(
            SELECT id, folder_id, uid, kind, value, COALESCE(message_id, 0), COALESCE(target, 0), header
            FROM operation WHERE account_id = ?1 ORDER BY folder_id, id)");
        s.Bind(1, accountId);
        while (s.Step())
            operations.push_back({ s.Int(0), s.Int(1), static_cast<uint32_t>(s.Int(2)), s.Utf8Text(3), s.Int(4) != 0,
                                   s.Int(5), s.Int(6), s.Utf8Text(7) });
        return operations;
    }

    void MailStore::CompleteOperations(std::vector<int64_t> const& ids)
    {
        if (ids.empty()) return;
        Transaction t(m_db);
        Statement s(m_db, "DELETE FROM operation WHERE id = ?1");
        for (auto id : ids)
        {
            s.Bind(1, id);
            s.Run();
        }
        t.Commit();
    }

    int MailStore::ApplyServerFlags(int64_t folderId, std::vector<FlagState> const& flags)
    {
        if (flags.empty()) return 0;
        Transaction t(m_db);
        Statement s(m_db, R"(
            UPDATE message SET seen = ?3, flagged = ?4, answered = ?5
            WHERE folder_id = ?1 AND uid = ?2
            AND (seen <> ?3 OR flagged <> ?4 OR answered <> ?5)
            AND NOT EXISTS (SELECT 1 FROM operation WHERE operation.message_id = message.id))");
        int changed = 0;
        for (auto const& f : flags)
        {
            s.Bind(1, folderId).Bind(2, f.Uid).Bind(3, f.Seen ? 1 : 0).Bind(4, f.Flagged ? 1 : 0).Bind(5, f.Answered ? 1 : 0);
            s.Run();
            changed += sqlite3_changes(m_db);
        }
        t.Commit();
        return changed;
    }

    int MailStore::RemoveMissing(int64_t folderId, uint32_t fromUid, std::set<uint32_t> const& present)
    {
        std::vector<int64_t> gone;
        {
            Statement s(m_db, "SELECT id, uid FROM message WHERE folder_id = ?1 AND uid >= ?2");
            s.Bind(1, folderId).Bind(2, fromUid);
            while (s.Step())
                if (!present.contains(static_cast<uint32_t>(s.Int(1)))) gone.push_back(s.Int(0));
        }
        if (gone.empty()) return 0;

        Transaction t(m_db);
        Statement s(m_db, "DELETE FROM message WHERE id = ?1");
        for (auto id : gone)
        {
            s.Bind(1, id);
            s.Run();
        }
        t.Commit();
        return static_cast<int>(gone.size());
    }

    std::optional<FolderRecord> MailStore::FolderWithRole(int64_t accountId, std::string const& role)
    {
        Statement s(m_db, (std::string("SELECT ") + FolderColumns +
                           " FROM folder WHERE account_id = ?1 AND role = ?2 AND selectable = 1 ORDER BY sort LIMIT 1").c_str());
        s.Bind(1, accountId).Bind(2, role);
        if (!s.Step()) return std::nullopt;
        return ReadFolder(s);
    }

    namespace
    {
        struct Located
        {
            int64_t FolderId;
            int64_t AccountId;
            uint32_t Uid;
            std::string Role;
        };

        std::optional<Located> Locate(sqlite3* db, int64_t messageId)
        {
            Statement s(db, R"(
                SELECT message.folder_id, folder.account_id, message.uid, folder.role FROM message
                JOIN folder ON folder.id = message.folder_id WHERE message.id = ?1 AND message.hidden = 0)");
            s.Bind(1, messageId);
            if (!s.Step()) return std::nullopt;
            return Located{ s.Int(0), s.Int(1), static_cast<uint32_t>(s.Int(2)), s.Utf8Text(3) };
        }

        void HideAndQueue(sqlite3* db, Located const& at, int64_t messageId, char const* kind, int64_t target)
        {
            {
                Statement s(db, "UPDATE message SET hidden = 1 WHERE id = ?1");
                s.Bind(1, messageId);
                s.Run();
            }
            {
                // Flag changes queued for it would only fail once it moves.
                Statement s(db, "DELETE FROM operation WHERE message_id = ?1");
                s.Bind(1, messageId);
                s.Run();
            }
            Statement s(db, R"(
                INSERT INTO operation (account_id, folder_id, message_id, uid, kind, value, target, created)
                VALUES (?1, ?2, ?3, ?4, ?5, 1, ?6, strftime('%s','now')))");
            s.Bind(1, at.AccountId).Bind(2, at.FolderId).Bind(3, messageId).Bind(4, at.Uid).Bind(5, std::string(kind))
                .Bind(6, target);
            s.Run();
        }
    }

    void MailStore::MoveMessage(int64_t messageId, int64_t targetFolderId)
    {
        Transaction t(m_db);
        auto at = Locate(m_db, messageId);
        auto target = Folder(targetFolderId);
        if (!at || !target || target->AccountId != at->AccountId || target->Id == at->FolderId) return;
        HideAndQueue(m_db, *at, messageId, "move", targetFolderId);
        t.Commit();
    }

    void MailStore::DeleteMessage(int64_t messageId)
    {
        Transaction t(m_db);
        auto at = Locate(m_db, messageId);
        if (!at) return;
        auto trash = FolderWithRole(at->AccountId, "trash");
        if (trash && trash->Id != at->FolderId)
            HideAndQueue(m_db, *at, messageId, "move", trash->Id);
        else
            HideAndQueue(m_db, *at, messageId, "expunge", 0);
        t.Commit();
    }

    void MailStore::DeleteFolder(int64_t folderId)
    {
        Transaction t(m_db);
        auto folder = Folder(folderId);
        if (!folder) return;
        {
            Statement s(m_db, "UPDATE folder SET deleting = 1 WHERE id = ?1");
            s.Bind(1, folderId);
            s.Run();
        }
        Statement s(m_db, R"(
            INSERT INTO operation (account_id, folder_id, message_id, uid, kind, value, target, created)
            VALUES (?1, ?2, NULL, 0, 'deleteFolder', 1, 0, strftime('%s','now')))");
        s.Bind(1, folder->AccountId).Bind(2, folderId);
        s.Run();
        t.Commit();
    }

    int64_t MailStore::CreateFolder(int64_t accountId, std::string const& rawName, std::wstring const& name, wchar_t delimiter)
    {
        Transaction t(m_db);
        auto find = [&]
        {
            Statement s(m_db, "SELECT id FROM folder WHERE account_id = ?1 AND raw_name = ?2");
            s.Bind(1, accountId).Bind(2, rawName);
            return s.Step() ? s.Int(0) : int64_t{ 0 };
        };
        if (find()) return 0; // there already, or on its way
        {
            Statement s(m_db, R"(
                INSERT INTO folder (account_id, raw_name, name, role, delimiter, selectable, sort, creating)
                VALUES (?1, ?2, ?3, '', ?4, 1, (SELECT COALESCE(MAX(sort), 0) + 1 FROM folder WHERE account_id = ?1), 1))");
            s.Bind(1, accountId).Bind(2, rawName).Bind(3, name).Bind(4, std::wstring(1, delimiter));
            s.Run();
        }
        auto id = find();
        Statement s(m_db, R"(
            INSERT INTO operation (account_id, folder_id, message_id, uid, kind, value, target, created)
            VALUES (?1, ?2, NULL, 0, 'createFolder', 1, 0, strftime('%s','now')))");
        s.Bind(1, accountId).Bind(2, id);
        s.Run();
        t.Commit();
        return id;
    }

    void MailStore::FolderCreated(int64_t folderId)
    {
        Statement s(m_db, "UPDATE folder SET creating = 0 WHERE id = ?1");
        s.Bind(1, folderId);
        s.Run();
    }

    void MailStore::RemoveFolder(int64_t folderId)
    {
        Statement s(m_db, "DELETE FROM folder WHERE id = ?1");
        s.Bind(1, folderId);
        s.Run();
    }

    void MailStore::KeepFolder(int64_t folderId)
    {
        Statement s(m_db, "UPDATE folder SET deleting = 0 WHERE id = ?1");
        s.Bind(1, folderId);
        s.Run();
    }

    void MailStore::Unhide(int64_t messageId)
    {
        Statement s(m_db, "UPDATE message SET hidden = 0 WHERE id = ?1");
        s.Bind(1, messageId);
        s.Run();
    }

    // ---------------------------------------------------------------- history

    namespace
    {
        constexpr char HistoryColumns[] =
            "id, at, account_id, kind, target, target_role, from_role, place, subject, who, count, actor, undone";

        HistoryRecord ReadHistory(Statement& s)
        {
            HistoryRecord h;
            h.Id = s.Int(0);
            h.At = s.Int(1);
            h.AccountId = s.Int(2);
            h.Kind = s.Utf8Text(3);
            h.Target = s.Int(4);
            h.TargetRole = s.Utf8Text(5);
            h.FromRole = s.Utf8Text(6);
            h.Place = s.Text(7);
            h.Subject = s.Text(8);
            h.Who = s.Text(9);
            h.Count = static_cast<int>(s.Int(10));
            h.By = s.Utf8Text(11);
            h.Undone = s.Int(12) != 0;
            return h;
        }

        struct HistoryItem
        {
            int64_t Row;
            std::string Header;
            int64_t FolderId;
        };

        std::vector<HistoryItem> HistoryItems(sqlite3* db, int64_t historyId)
        {
            std::vector<HistoryItem> items;
            Statement s(db, "SELECT message_row, header, folder_id FROM history_item WHERE history_id = ?1");
            s.Bind(1, historyId);
            while (s.Step()) items.push_back({ s.Int(0), s.Utf8Text(1), s.Int(2) });
            return items;
        }

        bool Moves(std::string const& kind) { return kind == "move" || kind == "delete"; }
        bool Flags(std::string const& kind)
        {
            return kind == "seen" || kind == "unseen" || kind == "flag" || kind == "unflag" || kind == "markAllRead";
        }
    }

    int64_t MailStore::NoteHistory(std::string const& kind, std::vector<int64_t> const& messageIds, int64_t target,
                                   std::wstring const& place, std::string const& by)
    {
        HistoryRecord record;
        record.Kind = kind;
        record.Target = target;
        record.Place = place;
        record.By = by;
        std::vector<HistoryItem> items;
        {
            Statement s(m_db, R"(
                SELECT message.id, message.message_id, message.folder_id, folder.account_id, folder.role,
                       message.subject, message.from_name, message.from_address
                FROM message JOIN folder ON folder.id = message.folder_id WHERE message.id = ?1)");
            for (auto id : messageIds)
            {
                s.Bind(1, id);
                if (s.Step())
                {
                    if (items.empty())
                    {
                        record.AccountId = s.Int(3);
                        record.FromRole = s.Utf8Text(4);
                        record.Subject = s.Text(5);
                        record.Who = s.Text(6).empty() ? s.Text(7) : s.Text(6);
                    }
                    items.push_back({ s.Int(0), s.Utf8Text(1), s.Int(2) });
                }
                s.Reset();
            }
        }
        if (items.empty()) return 0;
        record.Count = static_cast<int>(items.size());

        // Deleted: to the trash, or for good from it - or with none.
        if (kind == "delete")
        {
            auto trash = FolderWithRole(record.AccountId, "trash");
            if (trash && trash->Id != items.front().FolderId) record.Target = trash->Id;
            else record.Kind = "expunge";
        }
        if (record.Target)
            if (auto folder = Folder(record.Target))
            {
                record.TargetRole = folder->Role;
                if (record.Place.empty()) record.Place = folder->Leaf();
            }

        auto id = NoteHistory(record);
        Transaction t(m_db);
        Statement s(m_db, "INSERT INTO history_item (history_id, message_row, header, folder_id) VALUES (?1, ?2, ?3, ?4)");
        for (auto const& item : items)
        {
            s.Bind(1, id).Bind(2, item.Row).Bind(3, item.Header).Bind(4, item.FolderId);
            s.Run();
        }
        t.Commit();
        return id;
    }

    int64_t MailStore::NoteHistory(HistoryRecord const& h)
    {
        Transaction t(m_db);
        {
            // What is older than the page shows goes.
            Statement s(m_db, "DELETE FROM history WHERE at < strftime('%s','now') - ?1");
            s.Bind(1, static_cast<int64_t>(HistoryDays) * 86400);
            s.Run();
        }
        Statement s(m_db, R"(
            INSERT INTO history (at, account_id, kind, target, target_role, from_role, place, subject, who, count, actor)
            VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11) RETURNING id)");
        s.Bind(1, h.At ? static_cast<int64_t>(h.At) : static_cast<int64_t>(time(nullptr)))
            .Bind(2, h.AccountId).Bind(3, h.Kind).Bind(4, h.Target).Bind(5, h.TargetRole).Bind(6, h.FromRole)
            .Bind(7, h.Place).Bind(8, h.Subject).Bind(9, h.Who).Bind(10, static_cast<int64_t>(h.Count)).Bind(11, h.By);
        if (!s.Step()) throw StoreError{ L"The history was not noted" };
        auto id = s.Int(0);
        s.Reset();
        t.Commit();
        return id;
    }

    std::vector<HistoryRecord> MailStore::History(int limit)
    {
        std::vector<HistoryRecord> entries;
        {
            Statement s(m_db, (std::string("SELECT ") + HistoryColumns +
                               " FROM history WHERE at >= strftime('%s','now') - ?2 ORDER BY at DESC, id DESC LIMIT ?1").c_str());
            s.Bind(1, limit).Bind(2, static_cast<int64_t>(HistoryDays) * 86400);
            while (s.Step()) entries.push_back(ReadHistory(s));
        }
        // Whether there is still something to take back: a moved message
        // with a Message-ID to find it by, or whose move has not gone yet,
        // to a folder still there; a message still here, or findable.
        Statement moved(m_db, R"(
            SELECT 1 FROM history_item i JOIN folder f ON f.id = i.folder_id
            WHERE i.history_id = ?1 AND i.folder_id <> ?2
              AND (i.header <> '' OR EXISTS (SELECT 1 FROM operation o WHERE o.message_id = i.message_row
                                                                         AND o.kind IN ('move', 'moveMany')))
            LIMIT 1)");
        Statement flagged(m_db, R"(
            SELECT 1 FROM history_item i
            WHERE i.history_id = ?1 AND (i.header <> '' OR EXISTS (SELECT 1 FROM message m WHERE m.id = i.message_row))
            LIMIT 1)");
        for (auto& entry : entries)
        {
            if (entry.Undone) continue;
            auto& s = Moves(entry.Kind) ? moved : flagged;
            if (!Moves(entry.Kind) && !Flags(entry.Kind)) continue;
            s.Bind(1, entry.Id);
            if (Moves(entry.Kind)) s.Bind(2, entry.Target);
            entry.CanUndo = s.Step();
            s.Reset();
        }
        return entries;
    }

    int MailStore::UndoHistory(int64_t id)
    {
        std::optional<HistoryRecord> entry;
        {
            Statement s(m_db, (std::string("SELECT ") + HistoryColumns + " FROM history WHERE id = ?1").c_str());
            s.Bind(1, id);
            if (s.Step()) entry = ReadHistory(s);
        }
        if (!entry || entry->Undone || (!Moves(entry->Kind) && !Flags(entry->Kind))) return 0;
        auto items = HistoryItems(m_db, id);

        int count = 0;
        Transaction t(m_db);
        if (Moves(entry->Kind))
        {
            auto target = Folder(entry->Target);
            Statement pending(m_db, "SELECT id FROM operation WHERE message_id = ?1 AND kind IN ('move', 'moveMany')");
            Statement drop(m_db, "DELETE FROM operation WHERE id = ?1");
            Statement show(m_db, "UPDATE message SET hidden = 0 WHERE id = ?1");
            Statement there(m_db, "SELECT id, uid FROM message WHERE folder_id = ?1 AND message_id = ?2 AND hidden = 0 LIMIT 1");
            Statement back(m_db, R"(
                INSERT INTO operation (account_id, folder_id, message_id, uid, kind, value, target, header, created)
                VALUES (?1, ?2, NULL, 0, 'moveBack', 1, ?3, ?4, strftime('%s','now')))");
            for (auto const& item : items)
            {
                if (item.FolderId == entry->Target || !Folder(item.FolderId)) continue;
                // Not on the server yet: the move called off.
                pending.Bind(1, item.Row);
                if (pending.Step())
                {
                    auto op = pending.Int(0);
                    pending.Reset();
                    drop.Bind(1, op);
                    drop.Run();
                    show.Bind(1, item.Row);
                    show.Run();
                    ++count;
                    continue;
                }
                pending.Reset();
                if (item.Header.empty() || !target) continue;
                // Here in the folder it went to: moved back as any message is.
                there.Bind(1, target->Id).Bind(2, item.Header);
                if (there.Step())
                {
                    auto row = there.Int(0);
                    auto uid = static_cast<uint32_t>(there.Int(1));
                    there.Reset();
                    HideAndQueue(m_db, Located{ target->Id, entry->AccountId, uid, target->Role }, row, "move", item.FolderId);
                    ++count;
                    continue;
                }
                there.Reset();
                // Not fetched here yet: found on the server by its Message-ID.
                back.Bind(1, entry->AccountId).Bind(2, target->Id).Bind(3, item.FolderId).Bind(4, item.Header);
                back.Run();
                ++count;
            }
        }
        else
        {
            // As it was: read again unread, unread read, a flag back off or on.
            std::string flag = entry->Kind == "flag" || entry->Kind == "unflag" ? "flagged" : "seen";
            bool value = entry->Kind == "unseen" || entry->Kind == "unflag";
            Statement still(m_db, "SELECT 1 FROM message WHERE id = ?1 AND hidden = 0");
            Statement found(m_db, R"(
                SELECT message.id FROM message JOIN folder ON folder.id = message.folder_id
                WHERE folder.account_id = ?1 AND message.message_id = ?2 AND message.hidden = 0
                ORDER BY message.folder_id = ?3 DESC LIMIT 1)");
            for (auto const& item : items)
            {
                int64_t row = 0;
                still.Bind(1, item.Row);
                if (still.Step()) row = item.Row;
                still.Reset();
                if (!row && !item.Header.empty())
                {
                    // Moved since: where it is now.
                    found.Bind(1, entry->AccountId).Bind(2, item.Header).Bind(3, item.FolderId);
                    if (found.Step()) row = found.Int(0);
                    found.Reset();
                }
                if (!row) continue;
                SetFlagIn(m_db, row, flag, value);
                ++count;
            }
        }
        {
            Statement s(m_db, "UPDATE history SET undone = 1 WHERE id = ?1");
            s.Bind(1, id);
            s.Run();
        }
        t.Commit();
        return count;
    }

    void MailStore::SaveBody(int64_t messageId, std::string const& raw, std::wstring const& preview, bool hasAttachments,
                             std::wstring const& text, std::wstring const& attachmentNames)
    {
        Transaction t(m_db);
        {
            Statement s(m_db, "INSERT OR REPLACE INTO body (message_id, raw, indexed) VALUES (?1, ?2, 1)");
            s.Bind(1, messageId).BindBlob(2, raw);
            s.Run();
        }
        {
            Statement s(m_db, "UPDATE search SET body = ?2, attachments = ?3 WHERE rowid = ?1");
            s.Bind(1, messageId).Bind(2, text).Bind(3, attachmentNames);
            s.Run();
        }
        {
            Statement s(m_db, "UPDATE message SET preview = ?2, has_attachments = ?3 WHERE id = ?1");
            s.Bind(1, messageId).Bind(2, preview).Bind(3, hasAttachments ? 1 : 0);
            s.Run();
        }
        t.Commit();
    }

    std::vector<Unindexed> MailStore::UnindexedBodies(int limit)
    {
        std::vector<Unindexed> bodies;
        Statement s(m_db, "SELECT message_id, raw FROM body WHERE indexed = 0 LIMIT ?1");
        s.Bind(1, limit);
        while (s.Step()) bodies.push_back({ s.Int(0), s.Blob(1) });
        return bodies;
    }

    void MailStore::IndexBody(int64_t messageId, std::wstring const& text, std::wstring const& attachmentNames)
    {
        Transaction t(m_db);
        {
            Statement s(m_db, "UPDATE search SET body = ?2, attachments = ?3 WHERE rowid = ?1");
            s.Bind(1, messageId).Bind(2, text).Bind(3, attachmentNames);
            s.Run();
        }
        {
            Statement s(m_db, "UPDATE body SET indexed = 1 WHERE message_id = ?1");
            s.Bind(1, messageId);
            s.Run();
        }
        t.Commit();
    }

    std::vector<SearchHit> MailStore::Search(Search::Query const& query, int limit)
    {
        std::vector<SearchHit> hits;
        if (query.Empty()) return hits;

        // The words go to the index; the rest are plain conditions.
        std::string sql = R"(
            SELECT m.id, m.folder_id, m.uid, m.seen, m.flagged, m.answered, m.received, m.date, m.from_name,
                   m.from_address, m.to_text, m.subject, m.message_id, m.size, m.preview, m.has_attachments,
                   EXISTS(SELECT 1 FROM body WHERE body.message_id = m.id), m.brand,
                   a.address, f.role, f.name, f.delimiter
            FROM message m
            JOIN folder f ON f.id = m.folder_id
            JOIN account a ON a.id = f.account_id
            WHERE m.hidden = 0)";

        auto match = Search::MatchExpression(query);
        if (!match.empty()) sql += " AND m.id IN (SELECT rowid FROM search WHERE search MATCH ?1)";
        if (query.HasAttachment) sql += " AND m.has_attachments = 1";
        if (query.Unread) sql += *query.Unread ? " AND m.seen = 0" : " AND m.seen = 1";
        if (query.Flagged) sql += " AND m.flagged = 1";
        if (!query.In.empty()) sql += " AND f.role = ?2";
        if (query.Before) sql += " AND m.received < ?3";
        if (query.After) sql += " AND m.received >= ?4";
        sql += " ORDER BY m.received DESC LIMIT ?5";

        Statement s(m_db, sql.c_str());
        if (!match.empty()) s.Bind(1, match);
        if (!query.In.empty()) s.Bind(2, query.In);
        if (query.Before) s.Bind(3, *query.Before);
        if (query.After) s.Bind(4, *query.After);
        s.Bind(5, limit);
        while (s.Step())
        {
            SearchHit hit;
            hit.Message = ReadMessage(s);
            hit.Address = s.Text(18);
            hit.FolderRole = s.Utf8Text(19);
            auto name = s.Text(20);
            auto delimiter = s.Text(21);
            auto at = delimiter.empty() ? std::wstring::npos : name.find_last_of(delimiter[0]);
            hit.FolderName = at == std::wstring::npos ? name : name.substr(at + 1);
            hits.push_back(std::move(hit));
        }
        return hits;
    }

    std::vector<MessageRecord> MailStore::MessagesWithIds(std::vector<std::string> const& messageIds)
    {
        std::vector<MessageRecord> messages;
        std::set<int64_t> seen;
        for (auto const& id : messageIds)
        {
            Statement s(m_db, (std::string("SELECT ") + MessageColumns +
                               " FROM message WHERE message_id = ?1 AND message_id <> '' AND hidden = 0").c_str());
            s.Bind(1, id);
            while (s.Step())
            {
                auto m = ReadMessage(s);
                if (seen.insert(m.Id).second) messages.push_back(std::move(m));
            }
        }
        std::sort(messages.begin(), messages.end(), [](auto const& a, auto const& b) { return a.Received > b.Received; });
        return messages;
    }

    std::vector<MessageRecord> MailStore::MessagesWithSubjects(std::vector<std::wstring> const& subjects, int limit)
    {
        std::vector<MessageRecord> messages;
        std::set<int64_t> seen;
        for (auto const& subject : subjects)
        {
            Statement s(m_db, (std::string("SELECT ") + MessageColumns +
                               " FROM message WHERE subject = ?1 AND hidden = 0 ORDER BY received DESC LIMIT ?2").c_str());
            s.Bind(1, subject).Bind(2, limit);
            while (s.Step())
            {
                auto m = ReadMessage(s);
                if (seen.insert(m.Id).second) messages.push_back(std::move(m));
            }
        }
        std::sort(messages.begin(), messages.end(), [](auto const& a, auto const& b) { return a.Received > b.Received; });
        if (messages.size() > static_cast<size_t>(limit)) messages.resize(limit);
        return messages;
    }

    std::optional<std::string> MailStore::Body(int64_t messageId)
    {
        Statement s(m_db, "SELECT raw FROM body WHERE message_id = ?1");
        s.Bind(1, messageId);
        if (!s.Step()) return std::nullopt;
        return s.Blob(0);
    }

    // ---------------------------------------------------------------- forwarded addresses

    namespace
    {
        constexpr char IdentityColumns[] =
            "id, account_id, address, display_name, hide_in_primary, send_route, relay_host, relay_port, relay_security, relay_user";

        IdentityRecord ReadIdentity(Statement& s)
        {
            IdentityRecord i;
            i.Id = s.Int(0);
            i.AccountId = s.Int(1);
            i.Address = s.Text(2);
            i.DisplayName = s.Text(3);
            i.HideInPrimary = s.Int(4) != 0;
            i.SendRoute = s.Utf8Text(5);
            i.RelayHost = s.Utf8Text(6);
            i.RelayPort = static_cast<int>(s.Int(7));
            i.RelaySecurity = s.Utf8Text(8);
            i.RelayUser = s.Utf8Text(9);
            return i;
        }

        std::wstring LowerText(std::wstring text)
        {
            for (auto& c : text) c = static_cast<wchar_t>(towlower(c));
            return text;
        }
    }

    int64_t MailStore::SaveIdentity(IdentityRecord const& i)
    {
        Statement s(m_db, R"(
            INSERT INTO identity (account_id, address, display_name, hide_in_primary, send_route, relay_host, relay_port,
                                  relay_security, relay_user)
            VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9)
            ON CONFLICT (address) DO UPDATE SET
                account_id = excluded.account_id, display_name = excluded.display_name,
                hide_in_primary = excluded.hide_in_primary, send_route = excluded.send_route,
                relay_host = excluded.relay_host, relay_port = excluded.relay_port,
                relay_security = excluded.relay_security, relay_user = excluded.relay_user
            RETURNING id)");
        s.Bind(1, i.AccountId).Bind(2, LowerText(i.Address)).Bind(3, i.DisplayName).Bind(4, i.HideInPrimary ? 1 : 0)
            .Bind(5, i.SendRoute).Bind(6, i.RelayHost).Bind(7, i.RelayPort).Bind(8, i.RelaySecurity).Bind(9, i.RelayUser);
        if (!s.Step()) throw StoreError{ L"The address was not saved" };
        return s.Int(0);
    }

    std::vector<IdentityRecord> MailStore::Identities(int64_t accountId)
    {
        std::vector<IdentityRecord> identities;
        Statement s(m_db, (std::string("SELECT ") + IdentityColumns +
                           " FROM identity WHERE ?1 = 0 OR account_id = ?1 ORDER BY account_id, id").c_str());
        s.Bind(1, accountId);
        while (s.Step()) identities.push_back(ReadIdentity(s));
        return identities;
    }

    std::optional<IdentityRecord> MailStore::Identity(int64_t id)
    {
        Statement s(m_db, (std::string("SELECT ") + IdentityColumns + " FROM identity WHERE id = ?1").c_str());
        s.Bind(1, id);
        if (!s.Step()) return std::nullopt;
        return ReadIdentity(s);
    }

    std::optional<IdentityRecord> MailStore::IdentityWithAddress(std::wstring const& address)
    {
        Statement s(m_db, (std::string("SELECT ") + IdentityColumns + " FROM identity WHERE address = ?1").c_str());
        s.Bind(1, address);
        if (!s.Step()) return std::nullopt;
        return ReadIdentity(s);
    }

    void MailStore::RemoveIdentity(int64_t id)
    {
        Statement s(m_db, "DELETE FROM identity WHERE id = ?1");
        s.Bind(1, id);
        s.Run();
    }

    IdentityFilter MailStore::FilterFor(std::wstring const& address, FolderRecord const& folder)
    {
        IdentityFilter filter;
        // Drafts are the user's own writing too: by who they are from, not
        // to - one to a forwarded address is still the account's draft.
        filter.Sent = folder.Role == "sent" || folder.Role == "drafts";
        if (auto identity = IdentityWithAddress(address))
        {
            filter.Only = LowerText(identity->Address);
            return filter;
        }
        auto account = Account(folder.AccountId);
        if (!account) return filter;
        filter.Own = LowerText(account->Address);
        for (auto const& identity : Identities(folder.AccountId))
            if (identity.HideInPrimary) filter.Hide.push_back(LowerText(identity.Address));
        return filter;
    }

    namespace
    {
        // The addresses mail came in through, other than the account's own
        // (?1 the account, ?2 its address, ?3 the fewest messages, ?5 the
        // most people a message counting for one may be written to), with
        // how many messages: not written to the account's address, not from
        // a list - and not an address any list names as its own (List-Post),
        // a group the user is in, even where some of its mail came without
        // the list's headers; not someone who writes to the user (two
        // messages or more from it, in any folder the user keeps mail in,
        // each counted once however many folders hold it), whom the user was
        // copied in with; nor someone the user writes to (twice or more, in
        // Sent); nor one already the user's, or said not to be.
        //
        // A message counts for an address only where it names it in a
        // delivery header (Delivered-To, X-Original-To ...) or is written to
        // a few people at most: mail to a forwarded address is written to
        // it, while one to a hundred people the user got by Bcc or through a
        // group would make each of them look like the user's.
        //
        // The addresses mail came to are grouped first - a handful - and only
        // then is each looked into; looking into every row before grouping
        // took minutes on a large mailbox.
        constexpr char Candidates[] = R"(
            SELECT c.address AS address, c.n AS n FROM (
                SELECT a.address AS address, COUNT(DISTINCT a.message_id) AS n
                FROM message_address a
                JOIN message m ON m.id = a.message_id
                JOIN folder f ON f.id = m.folder_id
                WHERE f.account_id = ?1 AND f.role IN ('inbox', 'archive') AND a.kind IN ('d', 't') AND m.list = 0
                  AND a.address <> ?2
                  AND m.from_address <> a.address
                  AND NOT EXISTS (SELECT 1 FROM message_address o
                                  WHERE o.message_id = a.message_id AND o.kind = 't' AND o.address = ?2)
                  AND (a.kind = 'd' OR (SELECT COUNT(*) FROM message_address r
                                        WHERE r.message_id = a.message_id AND r.kind = 't') <= ?5)
                GROUP BY a.address COLLATE NOCASE
                HAVING n >= ?3) c
            WHERE NOT EXISTS (SELECT 1 FROM identity i WHERE i.address = c.address)
              AND NOT EXISTS (SELECT 1 FROM identity_dismissed d WHERE d.account_id = ?1 AND d.address = c.address)
              AND NOT EXISTS (SELECT 1 FROM account x WHERE x.address = c.address)
              AND NOT EXISTS (SELECT 1 FROM message_address g
                              JOIN message gm ON gm.id = g.message_id
                              JOIN folder gf ON gf.id = gm.folder_id
                              WHERE gf.account_id = ?1 AND g.kind = 'l' AND g.address = c.address)
              AND (SELECT COUNT(DISTINCT CASE WHEN pm.message_id <> '' THEN pm.message_id ELSE pm.id END)
                   FROM message pm
                   JOIN folder pf ON pf.id = pm.folder_id
                   WHERE pf.account_id = ?1 AND pf.role NOT IN ('sent', 'drafts', 'junk', 'trash')
                     AND pm.from_address = c.address COLLATE NOCASE) < 2
              AND (SELECT COUNT(DISTINCT sa.message_id)
                   FROM message_address sa
                   JOIN message sm ON sm.id = sa.message_id
                   JOIN folder sf ON sf.id = sm.folder_id
                   WHERE sf.account_id = ?1 AND sf.role = 'sent' AND sa.kind = 't' AND sa.address = c.address) < 2)";
    }

    std::vector<std::pair<std::wstring, int>> MailStore::SuggestedIdentities(int64_t accountId, int minMessages, int limit)
    {
        std::vector<std::pair<std::wstring, int>> found;
        auto account = Account(accountId);
        if (!account) return found;
        // Of those, the ones whose mail - looked at on the server - shows
        // it came through them, at least half the time (CheckSuggestions).
        Statement s(m_db, (std::string("WITH c AS (") + Candidates + R"()
            SELECT c.address, c.n FROM c
            JOIN identity_evidence e ON e.account_id = ?1 AND e.address = c.address
            WHERE e.checked > 0 AND e.traced * 2 >= e.checked
            ORDER BY c.n DESC, c.address LIMIT ?4)").c_str());
        s.Bind(1, accountId).Bind(2, LowerText(account->Address)).Bind(3, minMessages).Bind(4, limit).Bind(5, MaxForwardedRecipients);
        while (s.Step()) found.emplace_back(s.Text(0), static_cast<int>(s.Int(1)));
        return found;
    }

    std::vector<SuggestionToCheck> MailStore::SuggestionsToCheck(int64_t accountId, int limit, int samples)
    {
        std::vector<SuggestionToCheck> found;
        auto account = Account(accountId);
        if (!account) return found;
        auto own = LowerText(account->Address);
        {
            // Not looked at yet - or looked at when it had half the mail it
            // has now, and fewer messages than are looked at.
            Statement s(m_db, (std::string("WITH c AS (") + Candidates + R"()
                SELECT c.address, c.n FROM c
                LEFT JOIN identity_evidence e ON e.account_id = ?1 AND e.address = c.address
                WHERE e.address IS NULL OR (e.messages * 2 <= c.n AND e.checked < ?6)
                ORDER BY c.n DESC, c.address LIMIT ?4)").c_str());
            s.Bind(1, accountId).Bind(2, own).Bind(3, 1).Bind(4, limit).Bind(5, MaxForwardedRecipients).Bind(6, samples);
            while (s.Step()) found.push_back({ s.Text(0), static_cast<int>(s.Int(1)), {} });
        }
        // The newest of the messages that count for each.
        for (auto& candidate : found)
        {
            Statement s(m_db, R"(
                SELECT DISTINCT m.id, m.folder_id, m.uid, m.received FROM message_address a
                JOIN message m ON m.id = a.message_id
                JOIN folder f ON f.id = m.folder_id
                WHERE f.account_id = ?1 AND f.role IN ('inbox', 'archive') AND a.kind IN ('d', 't') AND m.list = 0
                  AND a.address = ?2
                  AND NOT EXISTS (SELECT 1 FROM message_address o
                                  WHERE o.message_id = a.message_id AND o.kind = 't' AND o.address = ?3)
                  AND (a.kind = 'd' OR (SELECT COUNT(*) FROM message_address r
                                        WHERE r.message_id = a.message_id AND r.kind = 't') <= ?4)
                ORDER BY m.received DESC LIMIT ?5)");
            s.Bind(1, accountId).Bind(2, LowerText(candidate.Address)).Bind(3, own).Bind(4, MaxForwardedRecipients).Bind(5, samples);
            while (s.Step()) candidate.Messages.push_back({ s.Int(0), s.Int(1), static_cast<uint32_t>(s.Int(2)) });
        }
        return found;
    }

    void MailStore::SaveSuggestionCheck(int64_t accountId, std::wstring const& address, int messages, int checked, int traced)
    {
        Statement s(m_db, R"(
            INSERT INTO identity_evidence (account_id, address, messages, checked, traced) VALUES (?1, ?2, ?3, ?4, ?5)
            ON CONFLICT (account_id, address) DO UPDATE SET messages = ?3, checked = ?4, traced = ?5)");
        s.Bind(1, accountId).Bind(2, LowerText(address)).Bind(3, messages).Bind(4, checked).Bind(5, traced);
        s.Run();
    }

    void MailStore::DismissIdentity(int64_t accountId, std::wstring const& address)
    {
        Statement s(m_db, "INSERT OR IGNORE INTO identity_dismissed (account_id, address) VALUES (?1, ?2)");
        s.Bind(1, accountId).Bind(2, LowerText(address));
        s.Run();
    }

    std::vector<std::wstring> MailStore::DismissedIdentities(int64_t accountId)
    {
        std::vector<std::wstring> found;
        Statement s(m_db, "SELECT address FROM identity_dismissed WHERE account_id = ?1 ORDER BY address");
        s.Bind(1, accountId);
        while (s.Step()) found.push_back(s.Text(0));
        return found;
    }

    void MailStore::UndismissIdentity(int64_t accountId, std::wstring const& address)
    {
        Statement s(m_db, "DELETE FROM identity_dismissed WHERE account_id = ?1 AND address = ?2");
        s.Bind(1, accountId).Bind(2, address);
        s.Run();
    }

    void MailStore::SetAddresses(int64_t messageId, std::vector<MessageAddress> const& addresses, bool list)
    {
        {
            Statement s(m_db, "DELETE FROM message_address WHERE message_id = ?1");
            s.Bind(1, messageId);
            s.Run();
        }
        {
            Statement s(m_db, "INSERT INTO message_address (message_id, address, kind) VALUES (?1, ?2, ?3)");
            for (auto const& a : addresses)
            {
                s.Bind(1, messageId).Bind(2, LowerText(a.Address)).Bind(3, std::string(1, a.Kind));
                s.Run();
            }
        }
        Statement s(m_db, "UPDATE message SET addressed = 1, list = ?2 WHERE id = ?1");
        s.Bind(1, messageId).Bind(2, list ? 1 : 0);
        s.Run();
    }

    void MailStore::MarkUnaddressed(int64_t folderId)
    {
        Statement s(m_db, "UPDATE message SET addressed = 0 WHERE folder_id = ?1");
        s.Bind(1, folderId);
        s.Run();
    }

    std::vector<MessageRecord> MailStore::Unaddressed(int64_t folderId, int limit)
    {
        std::vector<MessageRecord> messages;
        Statement s(m_db, (std::string("SELECT ") + MessageColumns +
                           " FROM message WHERE folder_id = ?1 AND addressed = 0 ORDER BY received DESC LIMIT ?2").c_str());
        s.Bind(1, folderId).Bind(2, limit);
        while (s.Step()) messages.push_back(ReadMessage(s));
        return messages;
    }

    void MailStore::SetBrand(int64_t messageId, std::string const& domain)
    {
        Statement s(m_db, "UPDATE message SET brand = ?2 WHERE id = ?1");
        s.Bind(1, messageId).Bind(2, domain);
        s.Run();
    }

    void MailStore::MarkUnbranded(int64_t folderId)
    {
        Statement s(m_db, "UPDATE message SET brand = NULL WHERE folder_id = ?1");
        s.Bind(1, folderId);
        s.Run();
    }

    std::vector<MessageRecord> MailStore::Unbranded(int64_t folderId, int limit)
    {
        std::vector<MessageRecord> messages;
        Statement s(m_db, (std::string("SELECT ") + MessageColumns +
                           " FROM message WHERE folder_id = ?1 AND brand IS NULL ORDER BY received DESC LIMIT ?2").c_str());
        s.Bind(1, folderId).Bind(2, limit);
        while (s.Step()) messages.push_back(ReadMessage(s));
        return messages;
    }

    std::vector<MessageAddress> MailStore::Addresses(int64_t messageId)
    {
        std::vector<MessageAddress> addresses;
        Statement s(m_db, "SELECT address, kind FROM message_address WHERE message_id = ?1");
        s.Bind(1, messageId);
        while (s.Step())
        {
            auto kind = s.Utf8Text(1);
            addresses.push_back({ s.Text(0), kind.empty() ? 't' : kind[0] });
        }
        return addresses;
    }

    std::optional<IdentityRecord> MailStore::IdentityOf(int64_t messageId)
    {
        // Delivered to it first, then written to it.
        Statement s(m_db, (std::string("SELECT ") + IdentityColumns + R"(
            FROM identity WHERE id = (
                SELECT i.id FROM identity i JOIN message_address a ON a.address = i.address
                WHERE a.message_id = ?1 AND a.kind IN ('d', 't', 'f')
                ORDER BY CASE a.kind WHEN 'd' THEN 0 WHEN 't' THEN 1 ELSE 2 END LIMIT 1))").c_str());
        s.Bind(1, messageId);
        if (!s.Step()) return std::nullopt;
        return ReadIdentity(s);
    }

    // ---------------------------------------------------------------- contacts

    void MailStore::AddContacts(std::vector<Contact> const& contacts, bool sent, long long when)
    {
        if (contacts.empty()) return;
        Transaction t(m_db);
        Statement s(m_db, sent ? R"(
            INSERT INTO contact (address, name, sent, last) VALUES (?1, ?2, 1, ?3)
            ON CONFLICT (address) DO UPDATE SET sent = sent + 1, last = MAX(last, excluded.last),
                name = CASE WHEN excluded.name <> '' THEN excluded.name ELSE name END)"
                               : R"(
            INSERT INTO contact (address, name, received, last) VALUES (?1, ?2, 1, ?3)
            ON CONFLICT (address) DO UPDATE SET received = received + 1, last = MAX(last, excluded.last),
                name = CASE WHEN name = '' THEN excluded.name ELSE name END)");
        for (auto const& c : contacts)
        {
            if (c.Address.empty() || c.Address.find(L'@') == std::wstring::npos) continue;
            s.Bind(1, c.Address).Bind(2, c.Name).Bind(3, when);
            s.Run();
        }
        t.Commit();
    }

    std::vector<Contact> MailStore::Contacts(std::wstring const& prefix, int limit)
    {
        // LIKE is case-insensitive for ASCII only; good enough for names
        // typed into an address field, and the index's NOCASE does the rest.
        std::vector<Contact> contacts;
        if (prefix.empty()) return contacts;
        std::wstring escaped;
        for (wchar_t c : prefix)
        {
            if (c == L'%' || c == L'_' || c == L'\\') escaped.push_back(L'\\');
            escaped.push_back(c);
        }
        // Automated senders only once the user has written to them.
        Statement s(m_db, R"(
            SELECT name, address FROM contact
            WHERE (address LIKE ?1 || '%' ESCAPE '\' OR name LIKE ?1 || '%' ESCAPE '\'
                   OR name LIKE '% ' || ?1 || '%' ESCAPE '\')
              AND (sent > 0 OR (address NOT LIKE '%noreply%' AND address NOT LIKE '%no-reply%'
                                AND address NOT LIKE '%donotreply%' AND address NOT LIKE '%notification%'))
            ORDER BY sent > 0 DESC, sent * 4 + received DESC, last DESC
            LIMIT ?2)");
        s.Bind(1, escaped).Bind(2, limit);
        while (s.Step()) contacts.push_back({ s.Text(0), s.Text(1) });
        return contacts;
    }

    bool MailStore::ContactsCollected(int64_t folderId)
    {
        Statement s(m_db, "SELECT contacts_collected FROM folder WHERE id = ?1");
        s.Bind(1, folderId);
        return !s.Step() || s.Int(0) != 0;
    }

    void MailStore::SetContactsCollected(int64_t folderId)
    {
        Statement s(m_db, "UPDATE folder SET contacts_collected = 1 WHERE id = ?1");
        s.Bind(1, folderId);
        s.Run();
    }

    // ---------------------------------------------------------------- drafts and the outbox

    int64_t MailStore::SaveDraft(DraftRecord const& d)
    {
        if (d.Id == 0)
        {
            Statement s(m_db, R"(
                INSERT INTO draft (account_id, updated, content, message_id) VALUES (?1, ?2, ?3, ?4) RETURNING id)");
            s.Bind(1, d.AccountId).Bind(2, d.Updated).Bind(3, d.Content).Bind(4, d.MessageId);
            if (!s.Step()) throw StoreError{ L"The draft was not saved" };
            return s.Int(0);
        }
        // A draft moved to another account (From changed) starts again on
        // that account's server.
        Statement s(m_db, R"(
            UPDATE draft SET account_id = ?2, updated = ?3, content = ?4,
                uploaded_version = CASE WHEN account_id = ?2 THEN uploaded_version ELSE 0 END
            WHERE id = ?1 AND sending = 0)");
        s.Bind(1, d.Id).Bind(2, d.AccountId).Bind(3, d.Updated).Bind(4, d.Content);
        s.Run();
        return d.Id;
    }

    std::optional<DraftRecord> MailStore::Draft(int64_t id)
    {
        Statement s(m_db, (std::string("SELECT ") + DraftColumns + " FROM draft WHERE id = ?1").c_str());
        s.Bind(1, id);
        if (!s.Step()) return std::nullopt;
        return ReadDraft(s);
    }

    std::optional<DraftRecord> MailStore::DraftWithMessageId(std::string const& messageId)
    {
        Statement s(m_db, (std::string("SELECT ") + DraftColumns + " FROM draft WHERE message_id = ?1").c_str());
        s.Bind(1, messageId);
        if (!s.Step()) return std::nullopt;
        return ReadDraft(s);
    }

    std::vector<DraftRecord> MailStore::Drafts()
    {
        std::vector<DraftRecord> drafts;
        Statement s(m_db, (std::string("SELECT ") + DraftColumns + " FROM draft WHERE sending = 0 ORDER BY updated DESC").c_str());
        while (s.Step()) drafts.push_back(ReadDraft(s));
        return drafts;
    }

    namespace
    {
        /// The first message id an In-Reply-To header names, without its
        /// brackets; from a message's stored text (its headers only).
        std::string InReplyToOf(std::string const& raw)
        {
            auto end = raw.find("\r\n\r\n");
            std::string headers = raw.substr(0, end == std::string::npos ? std::min<size_t>(raw.size(), 65536) : end);
            std::string lower = headers;
            for (auto& c : lower) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
            size_t at = lower.starts_with("in-reply-to:") ? 0 : lower.find("\nin-reply-to:");
            if (at == std::string::npos) return {};
            at = headers.find(':', at) + 1;
            // The value, folded lines and all.
            std::string value;
            for (size_t i = at; i < headers.size(); ++i)
            {
                if (headers[i] == '\r' || headers[i] == '\n')
                {
                    size_t next = i + 1;
                    if (headers[i] == '\r' && next < headers.size() && headers[next] == '\n') ++next;
                    if (next < headers.size() && (headers[next] == ' ' || headers[next] == '\t'))
                    {
                        i = next;
                        value.push_back(' ');
                        continue;
                    }
                    break;
                }
                value.push_back(headers[i]);
            }
            auto open = value.find('<');
            auto close = open == std::string::npos ? std::string::npos : value.find('>', open);
            if (open != std::string::npos && close != std::string::npos) return value.substr(open + 1, close - open - 1);
            auto first = value.find_first_not_of(" \t");
            if (first == std::string::npos) return {};
            auto last = value.find_first_of(" \t", first);
            return value.substr(first, last == std::string::npos ? std::string::npos : last - first);
        }
    }

    std::optional<MessageRecord> MailStore::ReplyTo(int64_t messageId)
    {
        auto original = Message(messageId);
        if (!original || original->MessageId.empty()) return std::nullopt;
        // "<> ''" says nothing new - the id is not empty - but it lets SQLite
        // take message_by_in_reply_to, which holds only the non-empty: without
        // it every message of the account was walked, 150 ms and more on a
        // large store, three times for each message opened.
        Statement s(m_db, (std::string("SELECT ") + MessageColumns + R"(
            FROM message
            WHERE in_reply_to = ?1 AND in_reply_to <> '' AND hidden = 0 AND id <> ?2
              AND folder_id IN (SELECT f.id FROM folder f WHERE f.account_id =
                                (SELECT f2.account_id FROM message m JOIN folder f2 ON f2.id = m.folder_id WHERE m.id = ?2))
              AND (folder_id IN (SELECT f.id FROM folder f WHERE f.role = 'sent') OR from_address =
                   (SELECT a.address FROM message m JOIN folder f ON f.id = m.folder_id JOIN account a ON a.id = f.account_id
                    WHERE m.id = ?2) COLLATE NOCASE)
            ORDER BY date DESC LIMIT 1)").c_str());
        s.Bind(1, original->MessageId).Bind(2, messageId);
        if (!s.Step()) return std::nullopt;
        return ReadMessage(s);
    }

    int MailStore::FillInReplyTo(int limit)
    {
        std::vector<int64_t> ids;
        {
            Statement s(m_db, R"(
                SELECT message.id FROM message JOIN folder ON folder.id = message.folder_id
                WHERE folder.role = 'sent' AND message.in_reply_to = ''
                  AND EXISTS (SELECT 1 FROM body WHERE body.message_id = message.id)
                ORDER BY message.date DESC LIMIT ?1)");
            s.Bind(1, static_cast<int64_t>(limit));
            while (s.Step()) ids.push_back(s.Int(0));
        }
        int filled = 0;
        Transaction t(m_db);
        Statement update(m_db, "UPDATE message SET in_reply_to = ?2 WHERE id = ?1");
        for (auto id : ids)
        {
            auto raw = Body(id);
            if (!raw) continue;
            auto answers = InReplyToOf(*raw);
            if (answers.empty()) continue;
            update.Bind(1, id).Bind(2, answers);
            update.Run();
            ++filled;
        }
        t.Commit();
        return filled;
    }

    namespace
    {
        /// An account's drafts with no copy in its Drafts folder; the copy
        /// keeps the Message-ID without the brackets the draft has.
        constexpr char NotOnServerSql[] = R"(
            FROM draft WHERE account_id = ?1 AND sending = 0 AND NOT EXISTS (
                SELECT 1 FROM message JOIN folder ON folder.id = message.folder_id
                WHERE folder.account_id = ?1 AND folder.role = 'drafts'
                  AND (message.message_id = draft.message_id OR '<' || message.message_id || '>' = draft.message_id)))";
    }

    std::vector<DraftRecord> MailStore::DraftsNotOnServer(int64_t accountId)
    {
        std::vector<DraftRecord> drafts;
        Statement s(m_db, (std::string("SELECT ") + DraftColumns + NotOnServerSql + " ORDER BY updated DESC").c_str());
        s.Bind(1, accountId);
        while (s.Step()) drafts.push_back(ReadDraft(s));
        return drafts;
    }

    int MailStore::CountDraftsNotOnServer(int64_t accountId)
    {
        Statement s(m_db, (std::string("SELECT COUNT(*)") + NotOnServerSql).c_str());
        s.Bind(1, accountId);
        return s.Step() ? static_cast<int>(s.Int(0)) : 0;
    }

    int MailStore::TouchDraftCopy(int64_t accountId, std::string const& messageId, std::wstring const& subject,
                                  std::wstring const& to, std::wstring const& preview, long long when)
    {
        // A draft keeps its Message-ID as the header has it, <id>; a stored
        // message without the brackets (Mime::Message::MessageId).
        std::string bare = messageId;
        if (bare.size() > 2 && bare.front() == '<' && bare.back() == '>') bare = bare.substr(1, bare.size() - 2);
        if (bare.empty()) return 0;
        Statement s(m_db, R"(
            UPDATE message SET received = ?1, date = ?1, subject = ?2, to_text = ?3, preview = ?4
            WHERE message_id IN (?5, ?7)
              AND folder_id IN (SELECT id FROM folder WHERE account_id = ?6 AND role = 'drafts'))");
        s.Bind(1, static_cast<int64_t>(when)).Bind(2, subject).Bind(3, to).Bind(4, preview).Bind(5, bare).Bind(6, accountId)
            .Bind(7, "<" + bare + ">");
        s.Run();
        return sqlite3_changes(m_db);
    }

    void MailStore::DeleteDraft(int64_t id)
    {
        Transaction t(m_db);
        auto draft = Draft(id);
        if (!draft)
            return;
        if (draft->UploadedVersion != 0)
        {
            Statement s(m_db, R"(
                INSERT INTO upload (account_id, kind, raw, message_id, created)
                VALUES (?1, 'remove-draft', '', ?2, strftime('%s','now')))");
            s.Bind(1, draft->AccountId).Bind(2, draft->MessageId);
            s.Run();
        }
        // A newer copy still waiting to go up never needs to.
        {
            Statement s(m_db, "DELETE FROM upload WHERE kind = 'draft' AND message_id = ?1");
            s.Bind(1, draft->MessageId);
            s.Run();
        }
        {
            Statement s(m_db, "DELETE FROM draft WHERE id = ?1");
            s.Bind(1, id);
            s.Run();
        }
        t.Commit();
    }

    std::vector<DraftRecord> MailStore::DraftsToUpload(long long quietSince)
    {
        std::vector<DraftRecord> drafts;
        Statement s(m_db, (std::string("SELECT ") + DraftColumns +
                           " FROM draft WHERE sending = 0 AND updated <> uploaded_version AND updated < ?1").c_str());
        s.Bind(1, quietSince);
        while (s.Step()) drafts.push_back(ReadDraft(s));
        return drafts;
    }

    void MailStore::SetDraftUploaded(int64_t id, long long version)
    {
        Statement s(m_db, "UPDATE draft SET uploaded_version = ?2 WHERE id = ?1");
        s.Bind(1, id).Bind(2, version);
        s.Run();
    }

    int64_t MailStore::QueueOutgoing(OutgoingRecord const& o)
    {
        Transaction t(m_db);
        std::string recipients;
        for (auto const& r : o.Recipients)
        {
            if (!recipients.empty()) recipients += '\n';
            recipients += r;
        }
        int64_t id = 0;
        {
            Statement s(m_db, R"(
                INSERT INTO outbox (account_id, draft_id, created, send_at, raw, sent_copy, envelope_from,
                                    recipients, subject, answers, identity_id, save_copy)
                VALUES (?1, NULLIF(?2, 0), strftime('%s','now'), ?3, ?4, ?5, ?6, ?7, ?8, NULLIF(?9, 0), NULLIF(?10, 0), ?11)
                RETURNING id)");
            s.Bind(1, o.AccountId).Bind(2, o.DraftId).Bind(3, o.SendAt).BindBlob(4, o.Raw).BindBlob(5, o.SentCopy)
                .Bind(6, o.From).Bind(7, recipients).Bind(8, o.Subject).Bind(9, o.Answers).Bind(10, o.IdentityId)
                .Bind(11, o.SaveCopy ? 1 : 0);
            if (!s.Step()) throw StoreError{ L"The message was not queued" };
            id = s.Int(0);
        }
        if (o.DraftId)
        {
            Statement s(m_db, "UPDATE draft SET sending = 1 WHERE id = ?1");
            s.Bind(1, o.DraftId);
            s.Run();
        }
        t.Commit();
        return id;
    }

    std::vector<OutgoingRecord> MailStore::Outbox()
    {
        std::vector<OutgoingRecord> out;
        Statement s(m_db, (std::string("SELECT ") + OutboxColumns + " FROM outbox ORDER BY id").c_str());
        while (s.Step()) out.push_back(ReadOutgoing(s));
        return out;
    }

    std::vector<OutgoingRecord> MailStore::DueOutgoing(long long now)
    {
        std::vector<OutgoingRecord> out;
        Statement s(m_db, (std::string("SELECT ") + OutboxColumns +
                           " FROM outbox WHERE failed = 0 AND sending = 0 AND send_at <= ?1 ORDER BY send_at").c_str());
        s.Bind(1, now);
        while (s.Step()) out.push_back(ReadOutgoing(s));
        return out;
    }

    long long MailStore::NextOutgoingAt()
    {
        Statement s(m_db, "SELECT COALESCE(MIN(send_at), 0) FROM outbox WHERE failed = 0 AND sending = 0");
        return s.Step() ? s.Int(0) : 0;
    }

    bool MailStore::ClaimOutgoing(int64_t id)
    {
        Statement s(m_db, "UPDATE outbox SET sending = 1 WHERE id = ?1 AND sending = 0 AND failed = 0");
        s.Bind(1, id);
        s.Run();
        return sqlite3_changes(m_db) > 0;
    }

    int64_t MailStore::CancelOutgoing(int64_t id)
    {
        Transaction t(m_db);
        int64_t draftId = 0;
        {
            Statement s(m_db, "DELETE FROM outbox WHERE id = ?1 AND sending = 0 RETURNING COALESCE(draft_id, 0)");
            s.Bind(1, id);
            if (!s.Step()) return 0;
            draftId = s.Int(0);
        }
        {
            Statement s(m_db, "UPDATE draft SET sending = 0 WHERE id = ?1");
            s.Bind(1, draftId);
            s.Run();
        }
        t.Commit();
        return draftId;
    }

    void MailStore::OutgoingSent(int64_t id)
    {
        std::optional<OutgoingRecord> sent;
        {
            Statement s(m_db, (std::string("SELECT ") + OutboxColumns + " FROM outbox WHERE id = ?1").c_str());
            s.Bind(1, id);
            if (s.Step()) sent = ReadOutgoing(s);
        }
        if (!sent) return;

        if (sent->DraftId)
        {
            // Its draft goes, and the draft's copies on the server.
            {
                Statement s(m_db, "UPDATE draft SET sending = 0 WHERE id = ?1");
                s.Bind(1, sent->DraftId);
                s.Run();
            }
            DeleteDraft(sent->DraftId);
        }

        Transaction t(m_db);
        if (sent->SaveCopy)
        {
            Statement s(m_db, R"(
                INSERT INTO upload (account_id, kind, raw, created) VALUES (?1, 'sent', ?2, strftime('%s','now')))");
            s.Bind(1, sent->AccountId).BindBlob(2, sent->SentCopy);
            s.Run();
        }
        {
            Statement s(m_db, "DELETE FROM outbox WHERE id = ?1");
            s.Bind(1, id);
            s.Run();
        }
        t.Commit();

        {
            // On the History page: sent, to whom.
            HistoryRecord h;
            h.AccountId = sent->AccountId;
            h.Kind = "send";
            h.Subject = sent->Subject;
            for (auto const& r : sent->Recipients) h.Who += (h.Who.empty() ? L"" : L", ") + Json::FromUtf8(r);
            h.Count = 1;
            NoteHistory(h);
        }

        std::vector<Contact> recipients;
        for (auto const& r : sent->Recipients) recipients.push_back({ L"", Json::FromUtf8(r) });
        AddContacts(recipients, true, static_cast<long long>(time(nullptr)));
        if (sent->Answers)
        {
            try { SetFlag(sent->Answers, "answered", true); }
            catch (StoreError const&) {}
        }
    }

    void MailStore::OutgoingFailed(int64_t id, std::wstring const& error, bool permanent, long long retryAt)
    {
        Transaction t(m_db);
        int64_t draftId = 0;
        {
            Statement s(m_db, R"(
                UPDATE outbox SET sending = 0, attempts = attempts + 1, error = ?2, failed = ?3,
                    send_at = CASE WHEN ?3 THEN send_at ELSE ?4 END
                WHERE id = ?1 RETURNING COALESCE(draft_id, 0))");
            s.Bind(1, id).Bind(2, error).Bind(3, permanent ? 1 : 0).Bind(4, retryAt);
            if (s.Step()) draftId = s.Int(0);
        }
        if (permanent && draftId)
        {
            // The message goes back to being a draft, to be put right; the
            // host tells the user why.
            Statement s(m_db, "UPDATE draft SET sending = 0 WHERE id = ?1");
            s.Bind(1, draftId);
            s.Run();
        }
        if (permanent)
        {
            Statement s(m_db, "DELETE FROM outbox WHERE id = ?1 AND draft_id IS NOT NULL");
            s.Bind(1, id);
            s.Run();
        }
        t.Commit();
    }

    void MailStore::QueueUpload(UploadRecord const& u)
    {
        Transaction t(m_db);
        if (u.Kind == "draft")
        {
            // Only the newest version of a draft is worth sending up.
            Statement s(m_db, "DELETE FROM upload WHERE kind = 'draft' AND message_id = ?1");
            s.Bind(1, u.MessageId);
            s.Run();
        }
        Statement s(m_db, R"(
            INSERT INTO upload (account_id, kind, raw, message_id, created) VALUES (?1, ?2, ?3, ?4, strftime('%s','now')))");
        s.Bind(1, u.AccountId).Bind(2, u.Kind).BindBlob(3, u.Raw).Bind(4, u.MessageId);
        s.Run();
        t.Commit();
    }

    std::vector<UploadRecord> MailStore::PendingUploads(int64_t accountId)
    {
        std::vector<UploadRecord> uploads;
        Statement s(m_db, "SELECT id, account_id, kind, raw, message_id FROM upload WHERE account_id = ?1 ORDER BY id");
        s.Bind(1, accountId);
        while (s.Step()) uploads.push_back({ s.Int(0), s.Int(1), s.Utf8Text(2), s.Blob(3), s.Utf8Text(4) });
        return uploads;
    }

    void MailStore::CompleteUpload(int64_t id)
    {
        Statement s(m_db, "DELETE FROM upload WHERE id = ?1");
        s.Bind(1, id);
        s.Run();
    }

    // ---------------------------------------------------------------- summary

    void MailStore::ReportSlowStatements(double ms, std::function<void(std::string const& sql, double ms)> report)
    {
        m_slowMs = ms;
        m_slowReport = std::move(report);
        sqlite3_trace_v2(m_db, m_slowReport ? SQLITE_TRACE_PROFILE : 0, [](unsigned, void* context, void* statement, void* nanoseconds) -> int
        {
            auto self = static_cast<MailStore*>(context);
            double ms = static_cast<double>(*static_cast<sqlite3_int64*>(nanoseconds)) / 1e6;
            if (ms >= self->m_slowMs && self->m_slowReport)
                self->m_slowReport(sqlite3_sql(static_cast<sqlite3_stmt*>(statement)), ms);
            return 0;
        }, this);
    }

    MailSummary MailStore::Summary(size_t latest, bool hidePromotions,
                                   std::function<std::vector<std::wstring>(std::wstring const&)> const& panelFolders)
    {
        // Where the time goes, for --probe-summary.
        auto clock = []
        {
            LARGE_INTEGER now, frequency;
            QueryPerformanceCounter(&now);
            QueryPerformanceFrequency(&frequency);
            return 1000.0 * static_cast<double>(now.QuadPart) / static_cast<double>(frequency.QuadPart);
        };
        double mark = clock();
        m_summaryTimings.clear();
        auto lap = [&](wchar_t const* what)
        {
            double now = clock();
            m_summaryTimings += std::wstring(what) + L" " + std::to_wstring(std::lround(now - mark)) + L" ms; ";
            mark = now;
        };
        MailSummary summary;
        auto identities = Identities();
        for (auto const& account : Accounts())
        {
            auto folders = Folders(account.Id, true);
            // A folder of the user's own inside another one listed: the
            // other's key ("Projects" for "Projects/2026").
            auto parentOf = [&](FolderRecord const& folder)
            {
                if (!folder.Role.empty()) return std::wstring();
                auto at = folder.RawName.rfind(static_cast<char>(folder.Delimiter));
                if (at == std::string::npos || at == 0) return std::wstring();
                auto parentRaw = folder.RawName.substr(0, at);
                for (auto const& other : folders)
                    if (other.RawName == parentRaw && other.Selectable) return Json::FromUtf8(other.Key());
                return std::wstring();
            };
            // Unread mail the address's total counts: each message once,
            // and not what waits in Junk or Trash, nor Sent and Drafts.
            auto counts = [](FolderRecord const& folder) { return CountsAsUnread(folder); };
            IdentitySummary identity;
            identity.Address = account.Address;
            identity.DisplayName = account.DisplayName;
            std::set<std::string> unreadKeys;
            // An address's Promotions entry: its Inbox's promotions and its
            // mail in the Promotions folder - the account's own without its
            // forwarded addresses' mail, a forwarded address's only its own.
            bool promoFolder = false;
            for (auto const& folder : folders) promoFolder = promoFolder || folder.RawName == PromotionsFolder;
            struct Promo
            {
                int Total{ 0 };
                int Unread{ 0 };
            };
            auto promotionsOf = [&](std::wstring const& address, std::set<std::string>& keys)
            {
                Promo promo;
                for (auto const& folder : folders)
                {
                    bool inbox = folder.Role == "inbox";
                    if (folder.RawName != PromotionsFolder && !inbox) continue;
                    auto filter = FilterFor(address, folder);
                    std::vector<std::wstring> values;
                    std::string where = FilterSql(filter, 2, values) + (inbox ? PromotionSql : "");
                    Statement c(m_db, ("SELECT COUNT(*), COALESCE(SUM(seen = 0), 0) FROM message WHERE folder_id = ?1 AND hidden = 0" +
                                       where).c_str());
                    c.Bind(1, folder.Id);
                    for (size_t i = 0; i < values.size(); ++i) c.Bind(static_cast<int>(2 + i), values[i]);
                    if (!c.Step()) continue;
                    promo.Total += static_cast<int>(c.Int(0));
                    promo.Unread += static_cast<int>(c.Int(1));
                    // In the address's total unless shown apart; the Inbox's
                    // are counted with the Inbox then.
                    if (!hidePromotions && !inbox && c.Int(1) > 0) UnreadKeys(folder.Id, filter, keys);
                }
                return promo;
            };
            auto [promoTotal, promoUnread] = promotionsOf(account.Address, unreadKeys);
            for (auto const& folder : folders)
            {
                if (!folder.Selectable || folder.RawName == PromotionsFolder) continue;
                // The account's own folders, without mail kept apart for its
                // forwarded addresses.
                auto filter = FilterFor(account.Address, folder);
                auto [total, unread] = filter.Empty() ? std::pair{ folder.Total, folder.Unread } : Count(folder.Id, filter);
                bool inbox = folder.Role == "inbox";
                if (inbox && hidePromotions)
                {
                    // Its promotions are under Promotions, not here.
                    std::vector<std::wstring> values;
                    std::string where = FilterSql(filter, 2, values) + NotPromotionSql();
                    Statement c(m_db, ("SELECT COUNT(*) FROM message WHERE folder_id = ?1 AND hidden = 0 AND seen = 0" + where).c_str());
                    c.Bind(1, folder.Id);
                    for (size_t i = 0; i < values.size(); ++i) c.Bind(static_cast<int>(2 + i), values[i]);
                    unread = c.Step() ? static_cast<int>(c.Int(0)) : unread;
                }
                if (unread > 0 && counts(folder))
                {
                    if (inbox && hidePromotions)
                    {
                        std::vector<std::wstring> values;
                        std::string where = FilterSql(filter, 2, values) + NotPromotionSql();
                        Statement k(m_db, ("SELECT CASE WHEN message_id <> '' THEN message_id ELSE '#' || id END FROM message "
                                           "WHERE folder_id = ?1 AND hidden = 0 AND seen = 0" + where).c_str());
                        k.Bind(1, folder.Id);
                        for (size_t i = 0; i < values.size(); ++i) k.Bind(static_cast<int>(2 + i), values[i]);
                        while (k.Step()) unreadKeys.insert(k.Utf8Text(0));
                    }
                    else
                    {
                        UnreadKeys(folder.Id, filter, unreadKeys);
                    }
                }
                // Drafts: those written here and not on the server yet too.
                if (folder.Role == "drafts") total += CountDraftsNotOnServer(account.Id);
                identity.Folders.push_back({ Json::FromUtf8(folder.Key()), folder.Leaf(), unread, parentOf(folder), total });
                if (inbox && (promoTotal > 0 || promoFolder))
                    identity.Folders.push_back({ PromotionsKey, L"Promotions", promoUnread, L"", promoTotal });
            }
            identity.UnreadTotal = static_cast<int>(unreadKeys.size());
            summary.Identities.push_back(std::move(identity));

            // Its forwarded addresses, each with the folders that hold its
            // mail - the Inbox and Sent always.
            lap((L"account " + std::to_wstring(account.Id)).c_str());
            for (auto const& forwarded : identities)
            {
                if (forwarded.AccountId != account.Id) continue;
                IdentitySummary item;
                item.Address = forwarded.Address;
                item.DisplayName = forwarded.DisplayName;
                item.Kind = IdentityKind::Forwarded;
                item.Via = account.Address;
                std::set<std::string> forwardedKeys;
                auto promo = promotionsOf(forwarded.Address, forwardedKeys);
                for (auto const& folder : folders)
                {
                    if (!folder.Selectable || folder.Role == "all" || folder.Role == "flagged" || folder.RawName == PromotionsFolder)
                        continue;
                    auto filter = FilterFor(forwarded.Address, folder);
                    auto [total, unread] = Count(folder.Id, filter);
                    bool inbox = folder.Role == "inbox";
                    if (inbox && hidePromotions)
                    {
                        // As the account's: its promotions under Promotions.
                        std::vector<std::wstring> values;
                        std::string where = FilterSql(filter, 2, values) + NotPromotionSql();
                        Statement c(m_db, ("SELECT CASE WHEN message_id <> '' THEN message_id ELSE '#' || id END FROM message "
                                           "WHERE folder_id = ?1 AND hidden = 0 AND seen = 0" + where).c_str());
                        c.Bind(1, folder.Id);
                        for (size_t i = 0; i < values.size(); ++i) c.Bind(static_cast<int>(2 + i), values[i]);
                        unread = 0;
                        while (c.Step())
                        {
                            ++unread;
                            forwardedKeys.insert(c.Utf8Text(0));
                        }
                    }
                    else if (unread > 0 && counts(folder))
                        UnreadKeys(folder.Id, filter, forwardedKeys);
                    if (total == 0 && !inbox && folder.Role != "sent") continue;
                    item.Folders.push_back({ Json::FromUtf8(folder.Key()), folder.Leaf(), unread, parentOf(folder), total });
                    if (inbox && (promo.Total > 0 || promoFolder))
                        item.Folders.push_back({ PromotionsKey, L"Promotions", promo.Unread, L"", promo.Total });
                }
                item.UnreadTotal = static_cast<int>(forwardedKeys.size());
                summary.Identities.push_back(std::move(item));
            }
        }

        {
            lap(L"forwarded");
            // Flagged, each message once (Gmail keeps it under every label)
            // and not in Junk or Trash - as the flagged list shows them.
            Statement f(m_db, R"(
                SELECT COUNT(DISTINCT folder.account_id || '|' ||
                             CASE WHEN message.message_id <> '' THEN message.message_id ELSE '#' || message.id END)
                FROM message JOIN folder ON folder.id = message.folder_id
                WHERE message.flagged = 1 AND message.hidden = 0 AND folder.deleting = 0
                  AND folder.role NOT IN ('junk', 'trash', 'all', 'flagged'))");
            if (f.Step()) summary.Flagged = static_cast<int>(f.Int(0));
        }

        lap(L"flagged");
        // The panel's: each address's newest in the folders chosen for it -
        // its Inbox unless said otherwise, and that without promotions
        // unless Promotions is chosen too - each on its own index, then the
        // newest of all; the same message under two Gmail labels once.
        std::vector<MessageSummary> latestAll;
        auto accounts = Accounts();
        for (auto const& identity : summary.Identities)
        {
            auto keys = panelFolders ? panelFolders(identity.Address) : std::vector<std::wstring>{ L"inbox" };
            if (keys.empty()) continue;
            auto accountAddress = identity.Kind == IdentityKind::Forwarded ? identity.Via : identity.Address;
            auto account = std::find_if(accounts.begin(), accounts.end(), [&](auto const& a) { return a.Address == accountAddress; });
            if (account == accounts.end()) continue;
            bool promotions = std::find(keys.begin(), keys.end(), PromotionsKey) != keys.end();
            std::vector<MessageRecord> found;
            for (auto const& key : keys)
            {
                if (key == PromotionsKey)
                {
                    auto inbox = FolderWithRole(account->Id, "inbox");
                    if (!inbox) continue;
                    auto filter = FilterFor(identity.Address, *inbox);
                    auto list = Promotions(account->Id, static_cast<int>(latest), filter.Empty() ? nullptr : &filter);
                    found.insert(found.end(), list.begin(), list.end());
                    continue;
                }
                auto folder = FindFolder(accountAddress, Json::ToUtf8(key));
                if (!folder) continue;
                auto filter = FilterFor(identity.Address, *folder);
                auto list = Messages(folder->Id, static_cast<int>(latest), 0, filter.Empty() ? nullptr : &filter,
                                     folder->Role == "inbox" && !promotions);
                found.insert(found.end(), list.begin(), list.end());
            }
            std::set<std::string> seenIds;
            std::set<int64_t> seenRows;
            for (auto const& m : found)
            {
                if (!seenRows.insert(m.Id).second) continue;
                if (!m.MessageId.empty() && !seenIds.insert(m.MessageId).second) continue;
                MessageSummary message{ identity.Address, m.FromName.empty() ? m.FromAddress : m.FromName, m.Subject,
                                        m.Received, !m.Seen, m.Id, m.FromAddress, m.Brand.value_or("") };
                message.Preview = m.Preview;
                message.To = m.To;
                message.Flagged = m.Flagged;
                message.HasAttachments = m.HasAttachments;
                message.Size = m.Size;
                latestAll.push_back(std::move(message));
            }
        }
        std::stable_sort(latestAll.begin(), latestAll.end(), [](auto const& a, auto const& b) { return a.Received > b.Received; });
        if (latestAll.size() > latest) latestAll.resize(latest);
        summary.Latest = std::move(latestAll);
        lap(L"latest");
        return summary;
    }

    int64_t MailStore::ChangeCount()
    {
        // Changes when another connection - the host's - commits.
        Statement s(m_db, "PRAGMA data_version");
        return s.Step() ? s.Int(0) : 0;
    }

    // ---------------------------------------------------------------- calendar

    namespace
    {
        constexpr char CalendarColumns[] =
            "id, COALESCE(account_id, 0), remote_id, name, colour, shown, synced, problem, writable";

        CalendarRecord ReadCalendar(Statement& s)
        {
            CalendarRecord c;
            c.Id = s.Int(0);
            c.AccountId = s.Int(1);
            c.RemoteId = s.Utf8Text(2);
            c.Name = s.Text(3);
            c.Colour = s.Text(4);
            c.Shown = s.Int(5) != 0;
            c.Synced = s.Int(6);
            c.Problem = s.Text(7);
            c.Writable = s.Int(8) != 0;
            return c;
        }

        constexpr char EventColumns[] = "e.id, e.calendar_id, e.key, e.start, e.end, e.all_day, e.title, e.location, "
                                        "e.notes, e.organizer, e.url, e.tentative, e.free, e.own, e.repeats";

        EventRecord ReadEvent(Statement& s)
        {
            EventRecord e;
            e.Id = s.Int(0);
            e.CalendarId = s.Int(1);
            e.Key = s.Utf8Text(2);
            e.Start = s.Int(3);
            e.End = s.Int(4);
            e.AllDay = s.Int(5) != 0;
            e.Title = s.Text(6);
            e.Location = s.Text(7);
            e.Notes = s.Text(8);
            e.Organizer = s.Text(9);
            e.Url = s.Text(10);
            e.Tentative = s.Int(11) != 0;
            e.Free = s.Int(12) != 0;
            e.Own = s.Int(13) != 0;
            e.Repeats = s.Int(14) != 0;
            return e;
        }

        int64_t InsertEvent(sqlite3* db, int64_t calendarId, Calendar::Event const& e)
        {
            Statement insert(db, R"(
                INSERT INTO event (calendar_id, key, start, end, all_day, title, location, notes, organizer, url, tentative,
                                   free, own, repeats)
                VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13, ?14) RETURNING id)");
            insert.Bind(1, calendarId).Bind(2, e.Key).Bind(3, e.Start).Bind(4, e.End).Bind(5, int64_t{ e.AllDay ? 1 : 0 })
                .Bind(6, e.Title).Bind(7, e.Location).Bind(8, e.Notes).Bind(9, e.Organizer).Bind(10, e.Url)
                .Bind(11, int64_t{ e.Tentative ? 1 : 0 }).Bind(12, int64_t{ e.Free ? 1 : 0 })
                .Bind(13, int64_t{ e.Own ? 1 : 0 }).Bind(14, int64_t{ e.Repeats ? 1 : 0 });
            if (!insert.Step()) throw StoreError{ L"The event was not saved" };
            return insert.Int(0);
        }
    }

    std::vector<CalendarRecord> MailStore::Calendars()
    {
        std::vector<CalendarRecord> calendars;
        Statement s(m_db, (std::string("SELECT ") + CalendarColumns +
                           " FROM calendar ORDER BY account_id IS NULL, account_id, id").c_str());
        while (s.Step()) calendars.push_back(ReadCalendar(s));
        return calendars;
    }

    std::optional<CalendarRecord> MailStore::Calendar(int64_t id)
    {
        Statement s(m_db, (std::string("SELECT ") + CalendarColumns + " FROM calendar WHERE id = ?1").c_str());
        s.Bind(1, id);
        if (!s.Step()) return std::nullopt;
        return ReadCalendar(s);
    }

    int64_t MailStore::SaveCalendar(CalendarRecord const& c)
    {
        // By account and the service's id (feeds: no account, the address).
        Statement find(m_db, "SELECT id FROM calendar WHERE COALESCE(account_id, 0) = ?1 AND remote_id = ?2");
        find.Bind(1, c.AccountId).Bind(2, c.RemoteId);
        if (find.Step())
        {
            int64_t id = find.Int(0);
            Statement update(m_db, "UPDATE calendar SET name = ?2, colour = ?3, writable = ?4 WHERE id = ?1");
            update.Bind(1, id).Bind(2, c.Name).Bind(3, c.Colour).Bind(4, int64_t{ c.Writable ? 1 : 0 });
            update.Run();
            return id;
        }
        Statement insert(m_db, R"(
            INSERT INTO calendar (account_id, remote_id, name, colour, shown, writable)
            VALUES (?1, ?2, ?3, ?4, ?5, ?6) RETURNING id)");
        if (c.AccountId) insert.Bind(1, c.AccountId);
        else insert.BindNull(1);
        insert.Bind(2, c.RemoteId).Bind(3, c.Name).Bind(4, c.Colour).Bind(5, int64_t{ c.Shown ? 1 : 0 })
            .Bind(6, int64_t{ c.Writable ? 1 : 0 });
        if (!insert.Step()) throw StoreError{ L"The calendar was not saved" };
        return insert.Int(0);
    }

    void MailStore::RemoveCalendarsExcept(int64_t accountId, std::vector<std::string> const& remoteIds)
    {
        Transaction t(m_db);
        Statement list(m_db, "SELECT id, remote_id FROM calendar WHERE account_id = ?1");
        list.Bind(1, accountId);
        std::vector<int64_t> gone;
        while (list.Step())
            if (std::find(remoteIds.begin(), remoteIds.end(), list.Utf8Text(1)) == remoteIds.end()) gone.push_back(list.Int(0));
        Statement remove(m_db, "DELETE FROM calendar WHERE id = ?1");
        for (auto id : gone)
        {
            remove.Bind(1, id);
            remove.Run();
        }
        t.Commit();
    }

    void MailStore::RemoveCalendar(int64_t id)
    {
        Statement s(m_db, "DELETE FROM calendar WHERE id = ?1");
        s.Bind(1, id);
        s.Run();
    }

    void MailStore::SetCalendarShown(int64_t id, bool shown)
    {
        Statement s(m_db, "UPDATE calendar SET shown = ?2 WHERE id = ?1");
        s.Bind(1, id).Bind(2, int64_t{ shown ? 1 : 0 });
        s.Run();
    }

    void MailStore::SetCalendarSynced(int64_t id, int64_t at, std::wstring const& problem)
    {
        Statement s(m_db, "UPDATE calendar SET synced = ?2, problem = ?3 WHERE id = ?1");
        s.Bind(1, id).Bind(2, at).Bind(3, problem);
        s.Run();
    }

    void MailStore::ReplaceEvents(int64_t calendarId, std::vector<Calendar::Event> const& events, int64_t from, int64_t to)
    {
        Transaction t(m_db);
        // Those on in the stretch fetched go; what was fetched comes in.
        Statement remove(m_db, "DELETE FROM event WHERE calendar_id = ?1 AND start < ?3 AND (end > ?2 OR start >= ?2)");
        remove.Bind(1, calendarId).Bind(2, from).Bind(3, to);
        remove.Run();
        for (auto const& e : events) InsertEvent(m_db, calendarId, e);
        t.Commit();
    }

    std::vector<EventRecord> MailStore::Events(int64_t from, int64_t to, bool shownOnly)
    {
        std::vector<EventRecord> events;
        std::string sql = std::string("SELECT ") + EventColumns + R"(
            FROM event e JOIN calendar c ON c.id = e.calendar_id
            WHERE e.start < ?2 AND (e.end > ?1 OR e.start >= ?1))";
        if (shownOnly) sql += " AND c.shown = 1";
        sql += " ORDER BY e.start, e.id";
        Statement s(m_db, sql.c_str());
        s.Bind(1, from).Bind(2, to);
        while (s.Step()) events.push_back(ReadEvent(s));
        return events;
    }

    int64_t MailStore::SaveEvent(int64_t calendarId, std::string const& key, Calendar::Event const& event)
    {
        Transaction t(m_db);
        RemoveEvent(calendarId, key);
        auto id = InsertEvent(m_db, calendarId, event);
        t.Commit();
        return id;
    }

    void MailStore::RemoveEvent(int64_t calendarId, std::string const& key)
    {
        if (key.empty()) return;
        Statement s(m_db, "DELETE FROM event WHERE calendar_id = ?1 AND key = ?2");
        s.Bind(1, calendarId).Bind(2, key);
        s.Run();
    }
}
