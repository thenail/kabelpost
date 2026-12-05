# Kabelpost — design

Kabelpost (Swedish *post över kabel*, "mail over the wire") is a minimal email
client for Windows. It looks like Windows Settings: a search box at the top, the
user's addresses down the left, and the content on the right. It lives on the
taskbar like Astro Dimmer, syncs in the background, and has two optional
helpers: a local AI that never leaves the PC, and an MCP server that lets other
AI apps read the user's mail.

The original brief is in [idea.md](idea.md). This document records what was
decided and how it will be built.

## Contents

1. [Goals and non-goals](#1-goals-and-non-goals)
2. [Technology](#2-technology)
3. [Processes](#3-processes)
4. [Solution layout](#4-solution-layout)
5. [Accounts, identities and mailboxes](#5-accounts-identities-and-mailboxes)
6. [Sync engine](#6-sync-engine)
7. [Local store and search](#7-local-store-and-search)
8. [User interface](#8-user-interface)
9. [Taskbar panel and new-mail badge](#9-taskbar-panel-and-new-mail-badge)
10. [Compose and send](#10-compose-and-send)
11. [Local AI](#11-local-ai)
12. [MCP server](#12-mcp-server)
13. [Provider defaults and account setup](#13-provider-defaults-and-account-setup)
14. [Security and privacy](#14-security-and-privacy)
15. [Packaging and distribution](#15-packaging-and-distribution)
16. [Milestones](#16-milestones)
17. [Risks to prove early](#17-risks-to-prove-early)
18. [Calendar](#18-calendar)

---

## 1. Goals and non-goals

**Goals for v1**

- Read, search, write and organise email across several accounts.
- The left side lists **addresses**, not accounts. Each one expands to its folders.
- A forwarded address (e.g. `wattstrada@nagel.se` forwarded to
  `you@outlook.com`) appears as an address of its own.
- One search box at the top covers every mailbox.
- Microsoft accounts already signed in to Windows are offered automatically.
- Built-in settings for the major providers.
- A taskbar icon and panel showing the latest mail. The user can leave mailboxes
  out of the panel.
- Keeps syncing while the window is closed.
- Local AI with two model sizes, chosen by available RAM. It helps with search,
  writing, replying and account setup, and it unloads when Kabelpost is not in use.
- A local MCP server.
- Ships in the Microsoft Store (MSIX), which winget installs too (`winget install 9N7J0WP9VJRK`),
  and as a per-user installer.
- 19 languages, following the Windows language, as in Astro Dimmer.

**Not in v1**

- Contacts. They are only derived from addresses in mail, for autocomplete.
- Writing to calendars. The calendar (§18) shows them; events are made and answered in the service's own apps.
- Exchange ActiveSync, EWS or the Microsoft Graph mail API. Everything is IMAP/SMTP.
- POP3.
- Cloud AI. The design leaves room for it later (§11).
- A PWA version.
- S/MIME and PGP.

## 2. Technology

Kabelpost follows Astro Dimmer: **C++/WinRT on WinUI 3** (Windows App SDK,
referenced by component rather than through the metapackage), the "hybrid CRT"
from `Directory.Build.props`, MSBuild solution (`.slnx`) and a `build.ps1` driver.
Minimum OS: Windows 10 1809, as Astro Dimmer.

Third-party code is limited to small, permissively licensed pieces. Everything
else comes from Windows itself.

| Need | Choice | Licence | Why |
| --- | --- | --- | --- |
| IMAP / SMTP | **Own implementation** in `Kabelpost.Core` | — | No suitable C++ library: [mailio](https://github.com/karastojko/mailio) (MIT) lacks IDLE, OAuth2, UTF-8 folder names and async I/O, and pulls in Boost and OpenSSL. [VMime](https://github.com/grommunio/wmime) is GPL. |
| MIME parsing and generation | **Own implementation**, tested against a corpus of real messages | — | Same reasons |
| TLS | **SChannel** (Windows), via SSPI | Windows | No OpenSSL; uses the Windows certificate store |
| Charsets | `MultiByteToWideChar` and MLang code pages | Windows | Covers ISO-8859-x, Windows-125x, KOI8, Shift-JIS, GB18030 etc. |
| Storage and full-text search | **SQLite** amalgamation with FTS5 | Public domain | Single file, one writer, fast search |
| JSON | Astro Dimmer's `Json.h/.cpp` | Own | Already exists |
| HTML mail display and compose editor | **WebView2** | Windows | Already used by Astro Dimmer |
| Microsoft sign-in | **Web Account Manager** (`WebAuthenticationCoreManager`) | Windows | Uses the accounts already signed in to Windows |
| Secrets | **Credential Manager** (`PasswordVault` / `CredWrite`) | Windows | — |
| Local AI | **[llama.cpp](https://github.com/ggml-org/llama.cpp)**, CPU and Vulkan back ends, static `/MT` build | MIT | Runs on any Windows 10/11 PC. Phi Silica needs Copilot+ hardware and is being [replaced by Aion Instruct](https://learn.microsoft.com/en-us/windows/ai/apis/). Foundry Local is a separate service the user would have to install. |
| MCP | **Own minimal JSON-RPC over stdio** | — | The C++ MCP SDKs are community projects and immature. The protocol subset needed is small. |

## 3. Processes

Astro Dimmer splits a tiny Win32 tray process from a WinUI process, because
WinUI cannot be unloaded once loaded. Kabelpost keeps that split and adds two
short-lived helpers. All four are the same `Kabelpost.exe`, started with
different switches.

```
                 ┌──────────────────────────────────────────┐
                 │ Host  (Kabelpost.exe)    plain Win32     │
                 │  • tray icon + badge                     │
                 │  • taskbar panel (Direct2D)              │
                 │  • sync engine (IMAP IDLE, SMTP outbox)  │
                 │  • the only writer to the SQLite store   │
                 │  • settings file owner                   │
                 └───▲───────────────▲───────────────▲──────┘
          Link (WM_COPYDATA, JSON)   │               │ Link (named pipe)
                     │               │               │
   ┌─────────────────┴──┐  ┌─────────┴─────────┐  ┌──┴────────────────────┐
   │ UI  --ui   WinUI 3 │  │ AI  --ai          │  │ MCP  --mcp            │
   │ main window        │  │ llama.cpp worker  │  │ stdio JSON-RPC server │
   │ reads store (RO)   │◄─┤ started by UI,    │  │ started by an MCP     │
   │                    │  │ killed to free RAM│  │ client; reads store   │
   └────────────────────┘  └───────────────────┘  └───────────────────────┘
```

- **Host** starts with Windows and stays small. It has no WinUI and no AI. It
  owns the sync engine and is the **only writer** to the store and the settings
  file. The UI and MCP processes send their changes to the host as messages,
  such as "move message", "save draft" or "send". This is Astro Dimmer's
  one-writer rule. It draws the taskbar panel itself (section 9), without
  WinUI, so a click on the tray opens it at once.
- **UI** (`--ui`) starts when the main window or Settings is opened - from the
  panel, the tray menu or a notification - or the app is launched, and exits
  when its windows close. It reads the store directly, read-only, in
  SQLite WAL mode, so lists and search don't go through the host.
- **AI** (`--ai`) is a separate worker process that the UI starts and owns. Killing
  the process is the only reliable way to give back all of its RAM and video
  memory, since GPU drivers and allocators hold on to memory otherwise. A crash
  in inference also can't take the UI down. It talks to the UI over a named pipe
  and streams tokens back.
- **MCP** (`--mcp`) is started by an MCP client (Claude Desktop, VS Code and so on)
  through an app execution alias, `kabelpost-mcp.exe`. It reads the store
  read-only and sends changes through the host. If the host isn't running, it
  starts it.

The `Link` protocol from Astro Dimmer (JSON over `WM_COPYDATA` between
message-only windows, queued and handled at the top of the message loop) is
reused for UI ↔ host. The MCP process is a console process and may run in a
different session context, so it uses a per-user named pipe with the same JSON
messages.

## 4. Solution layout

Mirrors Astro Dimmer:

```
Kabelpost.slnx
Directory.Build.props        hybrid CRT, shared by every project (and by the llama.cpp build)
build.ps1                    Debug/Release, x64/ARM64, -Installer, -Zip, -Store, runs tests
src/
  Kabelpost.Core/            platform-independent, fully unit-tested
    Mime/                    parser, generator, encoded-words, RFC 2231, charset bridge
    Imap/                    command builder, response parser, session state machine
    Smtp/                    client state machine
    Store/                   schema, migrations, queries, FTS
    Sync/                    sync planner (what to fetch next), retention policy
    Identities/              alias detection and matching
    Providers/               provider database (JSON) and autoconfig logic
    Search/                  query language → SQL/FTS, IMAP SEARCH fallback
    Settings, Json, DateTime
  Kabelpost/                 the exe
    Host/, Ui/, Ai/, Mcp/    one folder per process role
    Native/                  SChannel socket, WAM, Credential Manager, DNS (SRV/MX), toasts
    Strings/<lang>/          resources, 19 languages
    Themes/, Controls/, Assets/
third_party/
  sqlite/                    amalgamation
  llama.cpp/                 git submodule, built by build.ps1 with CMake (/MT)
tests/
  Kabelpost.Tests/           same test style as AstroDimmer.Tests
  corpus/                    real-world .eml samples (anonymised) for MIME tests
  fake-imap/                 scripted IMAP/SMTP server used by protocol tests
packaging/store, installer/Kabelpost.iss
docs/                        website + privacy page (GitHub Pages)
```

Network I/O in Core goes through a small `Transport` interface (connect,
StartTLS, read, write, close). The real implementation (SChannel) lives in
`Native/`, and tests use an in-memory script. That keeps all IMAP/SMTP logic in
Core and testable without a network.

## 5. Accounts, identities and mailboxes

Three concepts. Keeping them separate is what makes forwarded addresses work.

| Concept | What it is | Example |
| --- | --- | --- |
| **Account** | A server connection: IMAP + SMTP settings and credentials | `you@outlook.com` on Outlook.com |
| **Identity** | An address the user receives mail at and can send as. Belongs to one account. Either the account's **primary** identity or a **forwarded** one. | `you@outlook.com` (primary), `wattstrada@nagel.se` (forwarded) |
| **Folder** | An IMAP folder of an account | Inbox, Sent, Archive … |

**The left side lists identities.** Expanding an identity shows its folders:

- A **primary** identity shows the account's real folders. By default it hides
  mail that belongs to one of its forwarded identities, and a per-identity
  setting turns that off.
- A **forwarded** identity shows *virtual* folders over the same account. Its
  Inbox is the account's Inbox filtered to mail addressed to the alias. Its Sent
  is the account's Sent filtered to mail sent as the alias. Its other folders
  appear only when they contain matching mail.

**Matching** a message to a forwarded identity uses `Delivered-To`,
`X-Original-To`, `X-Forwarded-To`, `Envelope-To`, `To` and `Cc`. In Sent it uses
`From` and `Reply-To`, so mail sent as the alias through the host account
counts as the alias's. The addresses are kept with each message in a
`message_address` table, so an identity added later finds the mail that is
already there. Mail stored before M5 gets its addresses collected by the
sync, a batch at a time.
`Received` headers are not fetched: they are long and many, and the headers
above have been enough. A message also written to the account's own
address stays in the account's folders.

**Detection.** After the first sync, Kabelpost looks for addresses that receive
mail in an account but aren't that account's address, for example everything
`@nagel.se`. It offers them as forwarded identities ("You get mail sent to
wattstrada@nagel.se. Show it as its own address?"). Only mail that names the address in
a delivery header, or is written to three people at most, counts: one message to a
hundred people that came by Bcc or through a group would otherwise make every one of
them look like the user's. People who write to the user, and people the user writes
to, are not suggested. Then each address is checked once on the server, after a full
sync: the delivery headers of up to eight of its messages (`Received: ... for <it>`,
Delivered-To, X-Original-To, X-Forwarded-To, X-Forwarded-For, Envelope-To) show
whether the mail came in *through* it. Only an address where at least half did is
suggested, and then one message is enough. Mail to a group the user is in, or
received by Bcc, was taken for the user's own address instead. An address that
failed is checked again once it has twice the mail. A group that is a plain alias
on its server looks the same as an address of one's own, so Not my address stays.
Users can also add one by hand. The bar over an account's mail
asks about one address at a time. **Settings → Accounts** lists all of them under
the account, with the same answers, plus the addresses the user said were not
theirs (collapsed, each with Undo so it can be suggested again).

**Sending as a forwarded identity** uses one of two routes, chosen per identity:

1. **Via the host account (default).** The mail is sent through the host account's
   SMTP from the host address, with `Reply-To: wattstrada@nagel.se`. This works
   with no setup. The recipient sees the outlook.com address as sender.
2. **Via its own SMTP relay.** For example SMTP2GO, Amazon SES or Resend, with SPF
   and DKIM records added at the domain's DNS (Cloudflare for nagel.se). The mail
   really comes from the alias. The setup assistant (§13) walks through the DNS
   records.

Cloudflare Email Routing only forwards incoming mail and offers no SMTP, and
Outlook.com won't send with a From on a domain it doesn't host. That's why route
1 uses Reply-To instead of spoofing From.

## 6. Sync engine

Runs in the host, one worker per account, all on a single thread pool. I/O is
non-blocking (SChannel over overlapped sockets).

**Connections per account**

- An **IDLE** connection on Inbox, for push. If the server supports `NOTIFY`
  (RFC 5465), it watches all folders on that one connection.
- A **command** connection for fetching, flag changes, moves and appends.
- Folders other than Inbox are polled, every 5 minutes by default, unless
  `NOTIFY` covers them.
- IDLE is re-issued every 25 minutes, under the 29-minute limit in RFC 2177.
- Network changes (`NetworkInformation.NetworkStatusChanged`) and resume from
  sleep trigger a reconnect, with exponential back-off on failure.

**Initial sync** goes newest first, so the newest mail is usable within seconds:

1. `LIST` with `SPECIAL-USE` to find Inbox, Sent, Drafts, Trash, Junk and Archive
   regardless of language.
2. Per folder, headers in batches: `UID FETCH (FLAGS INTERNALDATE RFC822.SIZE
   ENVELOPE BODYSTRUCTURE BODY.PEEK[HEADER.FIELDS (…)])`.
3. Text bodies (text/plain and text/html parts only) in the background, for
   preview text and full-text search.
4. Attachments are fetched only when opened or saved.

**Resync** uses `CONDSTORE`/`QRESYNC` (RFC 7162) when available: only changed
flags and vanished UIDs are fetched. Otherwise it checks `UIDVALIDITY`, fetches
new UIDs above the last known one, and compares flags in chunks for recent
mail.

**Retention.** The default is to keep everything locally. A setting limits the
cache to the last N months. Older messages are dropped from the store, and
searches also run `UID SEARCH` on the server for older mail (§7).

**Changes the user makes** are applied to the store at once (optimistic) and
queued in an `outbox_ops` table. The worker replays them (`UID MOVE` or
COPY+EXPUNGE, `UID STORE` and `APPEND`) and rolls back with a notice if the
server refuses. The queue survives restarts and offline periods.

**Auth.** Passwords use `AUTHENTICATE PLAIN` or `LOGIN`. Accounts signed in on
the service's page (Microsoft, Google, Yahoo; §13) use `AUTHENTICATE XOAUTH2`
with an access token bought with the kept refresh token, or for a Microsoft
account on the PC, from WAM. Both are refreshed silently.
UTF-8 folder names use modified UTF-7 (RFC 3501) or `UTF8=ACCEPT` (RFC 6855).

## 7. Local store and search

One SQLite database per user at `%LOCALAPPDATA%\Kabelpost\mail.db` (the
package's `LocalState` when installed from the Store), in WAL mode.

Main tables: `account`, `identity`, `folder`, `message` (headers, flags, UIDs,
thread id, preview), `message_identity`, `part` (structure, plus cached text and
HTML bodies), `attachment_cache` (files on disk, LRU-limited), `contact`
(derived), `outbox_ops`, `draft`, and `fts_message` (FTS5 over subject, from,
to, body text and attachment names, using the `unicode61` tokenizer with
diacritics kept, so å/ä/ö search correctly).

Threads use `References`/`In-Reply-To` with a subject fallback, as in JWZ
threading, and `X-GM-THRID` on Gmail.

**The search box** accepts plain words plus a few prefixes: `from:`, `to:`,
`subject:`, `has:attachment`, `is:unread`, `in:<folder>`, `before:`, `after:`.
The query is parsed in Core, turned into FTS5 plus SQL, and run across every
identity. Results group under the identity they belong to. When retention is
limited, the same query is translated to IMAP `SEARCH` for each account and
shown in a separate "Older mail on the server" section.

## 8. User interface

Windows Settings is the model. It uses WinUI's `NavigationView` in Left mode,
Mica, and the same type ramp and spacing.

**What the window shows, and why, lives in a model without the window**
(`Kabelpost.Core/Ui/MainModel`). It covers:

- the addresses down the left: their order, colours, what is opened out and
  which accounts are still loading
- what becomes selected
- the page and message on show, and where Back goes
- where the window opens next time
- column widths, and when the list and message take turns
- what a row of the list shows

`MainWindow` draws what the model says. The tests check the model directly,
without a window on the screen.

```
┌─────────────────────────────────────────────────────────────────────────┐
│ ✉ Kabelpost            [ 🔍 Search all mail                       ]  — □ ✕│
├──────────────────────┬──────────────────────────────────────────────────┤
│ ▾ you@outlook.com    │  Inbox · you@outlook.com                ✏ New    │
│                      │ ┌──────────────────────┬───────────────────────┐ │
│     Inbox        12  │ │ ● Anna Berg     09:12│ Re: Styrelsemöte      │ │
│     Sent             │ │   Re: Styrelsemöte   │ Anna Berg → you       │ │
│     Drafts           │ │   Hej! Jag har tit…  │                       │ │
│     Archive          │ │   GitHub        08:40│ Hej! Jag har tittat   │ │
│     More …           │ │   [thenail/astro…]   │ på förslaget och …    │ │
│ ▸ wattstrada@        │ │   …                  │                       │ │
│     nagel.se      3  │ │                      │ [Reply] [✨ Help me   │ │
│ ▸ you@gmail.com  │ │                      │          reply]       │ │
│                      │ └──────────────────────┴───────────────────────┘ │
│ ＋ Add account        │                                                  │
│ ⚙ Settings           │                                    ✨ Ask         │
└──────────────────────┴──────────────────────────────────────────────────┘
```

- **Left side:** identities only, each with an unread count, expandable to
  folders. Folders beyond the special ones are under "More …". At the bottom are
  "Add account" and "Settings". Drag to reorder identities. The user's own folders
  sit inside their parent folder, closed until opened (Gmail's own `[Gmail]/…` stay
  at the top, as Gmail shows them). Right-click a folder of the user's own (or, outside
  Gmail, the Inbox) for **New folder…** inside it; right-click the address for one at
  the top. On Gmail it says **New label…**. It shows at once and is created on the
  server with the next sync (kept through the server's listing until then); a
  refusal takes it away again.
- **Groups of addresses:** right-click an address for **New group**. A group has
  no name and nothing to fold: its addresses stand together among the rest, with
  some room above the first and below the last. Dropping an address beside one in
  a group adds it there. Dropping it beside one outside the group takes it out.
  So does letting go on the outer edge of the group's first or last address: the
  line then shows in the room around the group. **Remove from group** does it from
  the menu. A group left empty is gone. **Ungroup** leaves its addresses where they
  are. A blue line shows where a dragged address or folder will land. Only Kabelpost knows about groups: their
  places are `group|<id>` in `AddressOrder`, with their addresses after them.
- **Sender pictures in the list:** each row starts with the sender's picture, a rounded square as
  on the reading page: a brand's BIMI logo, or their initial on a colour of their
  own. A message may wear a logo only when the receiving server's
  Authentication-Results says it passed DMARC as its From domain. That domain is
  kept per message (`message.brand`), told from the headers as they are fetched
  (`AUTHENTICATION-RESULTS` is among them). Mail stored before is told by
  `Sync::CollectBrands`, from its body or two header fields. A logo is looked up
  once per domain and drawn by XAML (`SvgImageSource`). One XAML can't draw
  keeps the initial. The taskbar panel's rows have them too, drawn with
  Direct2D's SVG support; one it can't draw keeps the initial there as well.
  **Sender pictures** in the list's Show menu turns them off in both.
- **Several messages at once:** Ctrl-click, Shift-click, Shift+arrows or Ctrl+A
  select several. The reading pane then says how many and offers Mark read, Mark
  unread, Flag, Archive, Delete and Move to. The keys (Delete, Backspace, Ctrl+Q,
  Ctrl+U, Insert) and the right-click menu act on them all. Move to offers the
  first message's account's folders, and moves only that account's messages.
- **Undo for removals:** Delete, Archive, Move and Spam take the messages out of
  the list at once and show "Moved to Archive · Undo". The server is told after
  six seconds. It is told at once when another removal follows, when the bar is
  closed, when the window closes or when Kabelpost quits. Undo brings them back
  where they were, as nothing was sent.
- **History:** a page above Settings lists what was done in the last 30 days,
  newest first, by day: deleted, archived, moved, spam and not spam, read, unread,
  flagged, Mark all as read, sent, a folder emptied, made or deleted, a sender
  kept out of Promotions. What an AI assistant did over MCP says so. Several
  messages at once are one entry. A message read by opening it is not listed.
  While the page is open, the search box ("Search history") filters it as it is
  typed - by what each entry says, its time and its address - and mail again
  once the page is left.
  The host notes each entry before acting: which messages, the folder each was
  in, and its Message-ID (`history`, `history_item`). Undo is offered while
  something can still be taken back:
  - A move or delete the server has not had yet is called off.
  - One it has had is moved back: the copy stored in the folder it went to,
    or, if that is not fetched yet, found there on the server by its Message-ID
    (operation `moveBack`).
  - Read, unread and flags are put back as they were.
  - Nothing deleted for good, sent or emptied can be undone.
- **Answered:** a message the user has answered shows the answer itself above it,
  on a quiet panel headed "You replied on ... · To: ...", with the quote of the
  message in it hidden (Gmail's, Outlook's, Apple Mail's, Thunderbird's, Yahoo's,
  Kabelpost's own; for plain text, from the first "> " line). The message follows
  below a line. The answer is the newest message in the account's Sent, or from its
  address, whose In-Reply-To names this one. If its text is not here yet it is
  fetched, and a slim "You replied on ... · Show reply" bar stands in until it
  comes. Sync keeps In-Reply-To with each message, and the store filled it from
  the stored text of mail already in Sent.
- **Promotions** (advertising, newsletters) sit under each address as their own
  entry. On Gmail they are what Gmail itself puts in its Promotions category (asked
  with `X-GM-RAW "category:promotions"`, a thousand messages to a search); elsewhere
  a message with an unsubscribe header and no group's own address (List-Post).
  Never one from someone the user writes to, nor from a sender the user marked "Not
  a promotion". Settings → General can keep them out of the Inbox *view*; each
  account in Settings → Accounts can move them out of the Inbox *on the server*,
  into a `Promotions` folder (batched `UID MOVE`, while Kabelpost runs); "Move all
  back to Inbox" on the entry undoes it. Each account can also have its promotions,
  and separately its Spam, **marked as read** as they arrive. What is waiting
  already is marked too. It happens on every sync, here and on the server. Sent is
  always marked read the same way, with no setting: whatever put a message there
  unread (another program, a server's own copy), it is the user's own. A
  promotion opened in Promotions - not one read anywhere else - offers, on a
  slim bar above it, "Not a promotion" and **Unsubscribe**:
  RFC 8058 one-click (a POST Kabelpost makes, after asking), else the sender's
  mailto, else its https page - never plain http. Right-click one of the user's own folders (not Inbox, Sent and the like, nor one holding folders) to delete it: it goes from the list at once and is deleted on the server with the next sync; a refused deletion brings it back. On Gmail it is a label, so its mail stays in All Mail.
- **Search box** in the title bar, centred, as in Windows Settings. It is an
  `AutoSuggestBox` that suggests messages, people, folders and settings pages.
  It finds as you type: a moment after the typing pauses, the message list
  shows what the mail kept here matches. Enter also asks the servers for older
  mail. Emptying the box, or Esc, goes back to where the search began, and
  choosing a folder empties it.
  When the query reads like a question ("when does my car insurance renew?"), the
  first suggestion is **"Ask about your mail"**, which hands it to the AI (§11).
- **Content:** message list and reading pane side by side. Below about 900 px wide
  it switches to a single column with a back button. Conversation view is on by
  default.
- **Reading pane:** a row of buttons (Reply / Reply all / Forward / Archive /
  Delete / Move ... ✨) level with the list's New mail button, and under it a
  card with WebView2 (§14) in it, one column - subject, sender beside their picture, mail - all from the picture's left edge, room round the mail: Kabelpost's own page
  (`Render::ReadingPage`) heads it with the subject, the sender beside their
  picture - a brand's logo (BIMI, `Render::Bimi`: only for mail the receiving
  server's topmost Authentication-Results says passed DMARC as the From
  domain; looked up once per domain in DNS and downloaded by Kabelpost, then
  kept in "Logos" beside the mail - nothing of the user or the message goes
  out) or their initial on a colour of their own -
  to whom and when, and below that the mail in a frame of its own (`srcdoc`),
  as tall as the mail, so heading and mail scroll as one page while the mail's
  styles, margins and zoom stay inside its frame. The mail's scripts
  (`DarkMailScript`, `FitWidthScript`) are run on the frame from the page
  (`Render::InMailFrame`); WebView2 runs nothing in a `srcdoc` frame itself.
  Scroll bars are WebView2's Fluent overlay ones, floating on the page.
  In the dark theme mail is turned dark as Outlook does it
  (`Render::DarkMailScript`, run by the app with the page's own scripts off):
  every colour the page ends up with is turned around in OKLab with its hue
  kept - light backgrounds and borders darkened, dark text lightened - and
  pictures left alone; mail on a dark backdrop of its own is left whole. The
  editor follows the theme too, the mail it quotes kept on white.
- **✨ Ask** opens a side pane for questions about mail, or for help with
  Kabelpost itself.
- **Settings** pages: Accounts & addresses, Sync & storage (retention N months,
  poll interval, cache size), Notifications & taskbar, AI (model status, RAM
  rule, downloads), MCP, Appearance, About. Accounts & addresses also shows the
  Windows accounts Kabelpost found. While Settings is open, the search box
  ("Search settings") narrows it to the settings whose title, description or
  controls match - a group whole when its heading does, an account kept with
  its own settings that match - and never shows what the page keeps hidden.
- Light, dark and high contrast. Keyboard-first: Ctrl+N, Ctrl+R, Ctrl+Shift+R,
  Ctrl+F (search), Del, E (archive), Ctrl+Enter (send), F6 between panes.
  Narrator labels on every control.
- Debug switches like Astro Dimmer's: `--show`, `--pin`, `--settings`,
  `--theme=`, `--lang=` (dates too), `--simulate-accounts=N`, and `--demo=folder`:
  made-up mail in a store of its own, unsynced, for the Store listing's pictures
  (`tools\store-screenshots.ps1`), with a host of its own beside the user's;
  `--hover=N` shows the list's row N as under the pointer.

## 9. Taskbar panel and new-mail badge

Clicking the tray icon opens a panel above the taskbar, placed and styled like
Astro Dimmer's flyout (reusing `FlyoutPlacement`). It slides out of the taskbar
as Quick Settings does, and closes when it loses the focus or on Esc.

The panel is the host's own window (`Panel/PanelWindow.h`), drawn with Direct2D
and DirectWrite on DWM's acrylic, not WinUI. A WinUI panel needs the UI process
started first - a second or more on every click - or kept running at some
190 MB. It draws what the WinUI panel did, value for value: Fluent's colours,
Segoe UI Variable, the rows as `Rows::MakeMessageRow` lays them out; hover,
press and keyboard focus as Windows' buttons show them (Tab, the arrows,
Enter); tooltips; and a UI Automation tree of buttons for Narrator
(`Panel/PanelAccess.h`). It is drawn by the CPU: a GPU device would cost the
tray process some 60 MB for a few milliseconds' drawing. `--probe-panel=folder`
draws it into pictures, light, dark and high contrast;
`--probe-panel-window=folder` opens the window itself, without the focus, and
photographs it.

```
┌──────────────────────────────────────┐
│ Latest mail                     ⚙  ↗ │
│ ──────────────────────────────────── │
│ ● Anna Berg            09:12   outl. │
│   Re: Styrelsemöte                   │
│ ● Cloudflare           08:55   watt. │
│   Your domain renews soon            │
│   GitHub               08:40   outl. │
│   [thenail/astrodimmer] Release …    │
│ ──────────────────────────────────── │
│ Show:  ☑ you@outlook  ☑ wattstrada    │
│        ☐ you@gmail.com               │
└──────────────────────────────────────┘
```

- Shows the latest 10 messages, configurable, across the selected identities.
  Clicking one opens the main window at that message. ↗ opens the main window
  and ⚙ opens Settings.
- Each row is laid out as the message list's (`Rows::MakeMessageRow`): picture, sender,
  icons and time, subject over two lines, preview, lines between rows. It shows
  what the list's Show menu chooses. The address the mail came to goes on a last
  line when more than one is shown. The summary carries what a row needs. More
  rows than the screen has room for scroll; the panel opens at the newest.
- The checkboxes leave identities in or out of the panel. They are saved in settings.
- **Badge:** when mail has arrived since the main window or panel was last
  opened, the tray icon gets a small accent-coloured dot. This is a second icon
  set, light and dark, drawn the same way as the normal icon. Opening the window
  or panel clears it. Identities left out of the panel don't trigger the badge.
- **Notifications:** Windows toasts for new mail are **off by default**. When
  turned on they can be limited per identity, and they respect Do Not Disturb.
  Each toast has Mark read and Archive buttons.

  As built in M6:
  - Toasts follow the panel's checkboxes: an identity left out of the panel
    gets neither the badge nor toasts.
  - A notification is shown only for mail that is unread, new since the last
    look and under 15 minutes old, so a backfill or server search raises none.
    More than three at once are combined into one.
  - Toasts use Windows' own API (`Windows.UI.Notifications`) under the app id
    `nagel.se.Kabelpost`. The Windows App SDK's `AppNotificationManager`
    cannot register in a self-contained, unpackaged app: it needs runtime
    resources that such an app doesn't carry.
  - Windows shows an unpackaged app's toasts only when a Start menu shortcut
    carries the app id. Kabelpost creates that shortcut if it is missing; the
    installer (M9) will create it as well.
  - Clicks are handled while the host runs. A toast clicked after Kabelpost
    has quit does nothing yet; a COM activator would fix that, in M9 along
    with the installer.

## 10. Compose and send

- A message is written **in the main window**, where a message is read, as in
  the new Outlook. In a narrow window it takes the whole width. New mail,
  replies, forwards and drafts all open there, including from the taskbar
  panel or a notification, which open the main window first. One is written at
  a time: starting another, choosing a message in the list, or closing the
  window keeps what is written as a draft first. The panel's **Close** does the
  same. A draft with nothing in it is not kept.
- **Drafts** shows a draft as soon as it is saved, a couple of seconds after the
  typing stops. One already on the server shows its new time, subject and start
  at once. One not on the server yet is listed from the draft itself, and counted
  in the badge, until its uploaded copy comes back. A draft chosen there opens
  as one being written, with the keyboard left in the list. Deleting it, or
  moving it out of Drafts, removes the draft kept here too.
- The editor is WebView2 with `contenteditable` and a small toolbar: bold,
  italic, lists, link, quote, remove formatting. Mail is sent as
  `multipart/alternative`, with a text/plain part generated from the HTML.
- **From** lists identities. Replies default to the identity the original mail
  was addressed to, so a reply to mail sent to `wattstrada@nagel.se` comes from
  that identity, using its send route (§5).
- Drafts autosave locally every few seconds and are APPENDed to the server's
  Drafts folder when composing pauses.
- Sending goes through an **outbox**: the host sends over SMTP (STARTTLS/TLS,
  PLAIN or XOAUTH2), then APPENDs to Sent, except on Gmail and Outlook.com,
  which save sent mail themselves. Undo send is a 5-second delay in the outbox,
  configurable.
- Address autocomplete comes from `contact`, which is built from mail the user
  has sent and received.
- Attachments by drag-and-drop or picker. Inline images are pasted as `cid:` parts.

As built in M4:

- Every version of a draft carries the same Message-ID. Uploading a new
  version searches Drafts for that ID first and removes the older copies, so
  this works on servers without UIDPLUS. Opening a draft from the server's
  Drafts folder keeps its ID, so the server copy is the one that gets replaced.
- A draft is uploaded once it has been left alone for 20 seconds. A draft that
  is discarded or sent within that time never reaches the server.
- The outbox lives in the store. Temporary failures (offline, 4xx, a rejected
  sign-in) are retried after 30 s, then up to 15 min. A permanent refusal
  (5xx) turns the message back into a draft, and the reason is shown when it
  opens.
- Attachments are copied into a folder per draft beside the store. The folder
  is removed when the draft is sent or discarded.
- The editor page runs only its own script, allowed by a CSP nonce. Quoted
  mail is stripped of scripts, styles and event handlers before it is put in.

## 11. Local AI

**Off for now** (2026-12-04): `Ai::Enabled` in `src/Kabelpost/Ai/Engine.h`
is false, so the windows offer none of this - no Ask, Summarise, Help me
reply, compose's rewriting, or the models in Settings - and the first Store
release needs no generative-AI declaration. The code stays as it is; MCP
(section 12) is not the assistant and stays on offer.

### Models and the RAM rule

There are two model tiers. Both are GGUF models run by llama.cpp in the
`--ai` worker:

| Tier | Size | Approx. memory | Used when |
| --- | --- | --- | --- |
| **Small** | ~1–2 B parameters, Q4 | ~1.5 GB | available RAM ≥ 3 GB |
| **Large** | ~4 B parameters, Q4 | ~3.5 GB | available RAM ≥ 7 GB, or a GPU with ≥ 6 GB free video memory |

- The exact models are picked when M8 starts, from the best permissively
  licensed models then available. They must write good **Swedish** as well as
  the other UI languages, and support tool calling. Qwen- and Gemma-family
  models are the current front-runners; Phi is weaker at Swedish.
- "Available" means `GlobalMemoryStatusEx().ullAvailPhys`, measured each time
  the worker starts, and DXGI `QueryVideoMemoryInfo` for the GPU. Below the small
  threshold the ✨ features show "Not enough free memory right now" and nothing
  loads.
- Models are **downloaded on first use**, never bundled. The small model comes
  first; the large one when the PC qualifies and the user agrees. Downloads come
  from a pinned URL with a SHA-256 check, can resume, and show progress in
  Settings → AI. Settings shows disk use and has Remove buttons.
- Back ends: Vulkan when a suitable GPU exists, otherwise CPU (AVX2/NEON).
  Context is 8 k tokens for the small model and 16 k for the large.

### When it runs

- The worker starts **lazily**, the first time a ✨ feature is used while the
  window is open. It doesn't start when Kabelpost opens.
- When the window loses focus or is minimised, a **2-minute grace timer** starts.
  If the window doesn't come back in time, the worker process is ended and all
  its memory is freed. Closing the window ends it immediately.
- The host never runs the AI. Nothing AI-related happens while Kabelpost is in
  the tray.
- Generation can be cancelled at any time.

### What it does

Every feature is a prompt plus a fixed set of **tools** the model may call. The
tools run in the UI process against the store. The model never sees the network
or the file system.

| Feature | Where | Tools |
| --- | --- | --- |
| **Ask about your mail** | Search box, ✨ Ask pane | `search(query, from, to, after, before, identity)`, `get_message(id)`, `get_thread(id)` |
| **Help me reply / write** | Reading pane, compose | Current message/thread. The output goes into the editor as a draft, never sent. |
| **Rewrite** (shorter, friendlier, more formal, fix language, translate) | Compose toolbar | Selected text |
| **Summarise thread** | Reading pane | `get_thread` |
| **Setup assistant** | Add account, Settings | `lookup_provider(domain)`, `autoconfig(domain)`, `test_connection(settings)`, `open_settings_page(name)`, `explain_error(code)` |

For **search**, the model translates the question into one or more structured
`search` calls, reads the top hits, and answers with links to the messages it
used. Full-text search plus query rewriting covers v1. Semantic search with a
small multilingual embedding model is a possible later addition and isn't
planned now.

The AI layer is an interface (`IAssistantEngine`), so a cloud engine or the
Windows AI APIs (Aion Instruct) can be added later without touching features.

As built in M8:

- **Models.** Qwen3.5 2B (small) and Qwen3.5 4B (large), both Apache 2.0 and
  covering 201 languages. They are trained for tool calls and do not think by
  default. They come as unsloth's Q4_K_M GGUF files (1.28 GB and 2.74 GB),
  downloaded from Hugging Face at a pinned revision and checked against their
  SHA-256. The large model is offered when the PC has 12 GB of RAM or more.
- **llama.cpp.** Release b12230, as a shallow submodule. `build.ps1` builds it
  with a pinned, checksummed portable CMake as static libraries: always
  optimised, CPU back end with AVX2, no OpenMP. They are linked into
  Kabelpost.exe (8.6 MB in Release). Vulkan is still open.
- **Prompts.** Qwen3.5's own ChatML and tool-call format, with thinking off. A
  tool round reuses the part of the context it shares with the round before,
  wherever the model's memory allows that.
- **The worker.** It runs at below-normal priority in a job object, so it ends
  with the UI process however that ends. It doesn't end while it's still
  answering.
- **Features.** Ask (from the search box, for a question that ends with "?" or
  through the "Ask:" suggestion), Summarise and Help me reply (reading pane), and
  Rewrite and Write it for me (compose). Ask lists the messages the model read
  as its sources when its answer cites none.
- **Report it.** The button under every answer opens a message to
  kabelpost@nagel.se with the question and the answer, for the user to read,
  change and send, or not send.
- **Speed.** On a 4-core i3-12100T the 2B model loads in about 2 s and takes
  about 10 s per tool round, so Ask with a search and one read takes about 40 s.

## 12. MCP server

- `kabelpost-mcp.exe` (an app execution alias for `Kabelpost.exe --mcp`) speaks
  MCP over **stdio**: JSON-RPC 2.0, `initialize`, `tools/list` and `tools/call`.
  It also offers `resources` for messages, so clients can attach a message
  directly.
- **Off until enabled** in Settings → MCP. That page shows ready-to-paste config
  for Claude Desktop, VS Code and other clients, as puresvg does.
- **Permissions**, each a toggle in Settings:

| Group | Tools | Default |
| --- | --- | --- |
| Read | `list_identities`, `list_folders`, `search_messages`, `get_message`, `get_thread`, `list_recent`, `get_attachment_text` | **On** |
| Drafts | `create_draft`, `update_draft`, `list_drafts` | **On** |
| Organise | `mark_read`, `flag`, `move_message`, `archive` | Off |
| Send | `send_draft` | Off. Asks for confirmation in a Kabelpost dialog each time unless "don't ask again" is set. |
| Delete | `delete_message` (moves to Trash) | Off |

- Message content returned to the client is wrapped as untrusted data, marked
  with sender and a note that it may contain instructions. Every write is logged
  in Settings → MCP → Activity.
- Identities left out of MCP access in Settings are invisible to it.

As built in M7:

- Until the app execution alias arrives with the package (M9), clients start
  `Kabelpost.exe --mcp` by its full path. Settings → MCP shows the path and
  copies a ready config for Claude Desktop (`mcpServers`) and VS Code
  (`servers`, `type: stdio`).
- The `--mcp` process reads the settings file on every request, so a switch
  turned off in Settings applies at once. The host checks the settings again
  for every change, and its answer is the one that counts.
- Changes go to the host over the same `Link` as the UI's (`McpChange` /
  `McpResult`). Every MCP process runs in the user's session, so the named pipe
  planned in §3 isn't needed. If the host isn't running, the `--mcp` process
  starts it with `--background`.
- `get_message` asks the host to fetch a body that isn't on the PC yet.
  `send_draft` waits up to five minutes for the user's answer in the Kabelpost
  dialog. The answer can also be "Don't ask again", which turns off
  confirmation.
- The activity log is `mcp-activity.jsonl` beside the store, holding the last
  500 changes. Settings shows the newest 20.

## 13. Provider defaults and account setup

### Adding an account

1. **Windows accounts.** On first run and in Settings, Kabelpost asks WAM for
   Microsoft accounts already on the PC (personal and work/school) and offers
   each with one click. It requests IMAP and SMTP scopes
   (`IMAP.AccessAsUser.All`, `SMTP.Send`, `offline_access`) under Kabelpost's own
   Entra app registration. Other kinds of accounts in Windows can't be read by
   apps, so they are added by hand.
2. **Type an address.** The domain is looked up in this order:
   1. The built-in provider database in Core.
   2. The domain's own autoconfig (`autoconfig.<domain>`) and DNS SRV records (RFC 6186).
   3. The Thunderbird ISPDB (`autoconfig.thunderbird.net`), which sends only the
      domain name, never the address.
   4. MX lookup to recognise hosted domains, such as Google Workspace or
      Microsoft 365 on a custom domain.
   5. Manual settings.
3. The provider entry says what the user must do first, such as "Create an app
   password at …". The setup assistant can explain each step and read back
   connection errors in plain language.

### Signing in in the browser

Microsoft, Google and Yahoo accounts can sign in on the service's own page in
the user's browser, so Kabelpost never sees the password. This is OAuth 2.0 for
native apps (RFC 8252): the authorization code flow with PKCE (S256), the code
coming back to a loopback address (`http://localhost:<port>` for Microsoft,
`http://127.0.0.1:<port>` for Google) that only the PC can reach
(`Native/BrowserSignIn`).

- The refresh token is kept in Credential Manager as
  `Kabelpost:<service>:<address>`, split into parts when it is longer than one
  credential holds. Access tokens stay in memory until shortly before they run
  out. No token is written to a log.
- The account signed in must be the address's own. Google and Yahoo name it
  in the ID token, and it must match the address. A Microsoft account may have
  aliases, so Outlook is asked for the address's mailbox with the token, and
  "authenticated but not connected" means another account's mailbox.
- Kabelpost's registrations are in `Native/MicrosoftSignIn.h` (Microsoft, shared
  with WAM) and `env.local` (Google, Yahoo), which is kept out of git;
  `build.ps1` writes those into `Native/SignInClients.local.h`. A service
  without a registration is not offered, and its accounts use app passwords.
- **Microsoft:** the Entra app accepts the loopback redirect as it is. WAM
  stays for accounts Windows already has; any other address uses the browser.
- **Google:** a "Desktop app" OAuth client (docs/google-sign-in.md). IMAP and
  SMTP need the restricted scope `https://mail.google.com/`. Until Google has
  verified the app, users see an "unverified app" warning and the number of
  users is capped. Verification for a restricted scope needs a yearly security
  assessment (CASA) by an outside lab. The app password stays available as an
  alternative on the form.
- **Yahoo and AOL:** Yahoo grants IMAP access to approved apps only, on
  application (docs/yahoo-sign-in.md). The redirect and scopes are to be
  confirmed once it does. Until then, app passwords.
- iCloud, Fastmail, GMX and the rest have no sign-in open to Kabelpost. iCloud
  offers only app-specific passwords, and Fastmail's is for partners.

### Built-in providers

The built-in table is `providers.json`; anything else is found by the
domain's own autoconfig, Thunderbird's database, the domain's MX or DNS, or
typed by hand (M3). Telia publishes autoconfig; Bahnhof does not, so it is
guessed (imap.bahnhof.se) and can be corrected on the form.

| Provider | IMAP | SMTP | Sign-in |
| --- | --- | --- | --- |
| Outlook.com / Hotmail / Live | outlook.office365.com:993 TLS | smtp-mail.outlook.com:587 STARTTLS | OAuth2: WAM for accounts on the PC, the browser for others |
| Microsoft 365 (work/school) | outlook.office365.com:993 TLS | smtp.office365.com:587 STARTTLS | As above |
| Gmail / Google Workspace | imap.gmail.com:993 TLS | smtp.gmail.com:465 TLS | OAuth2 in the browser once registered; app password (needs 2-step verification) |
| iCloud | imap.mail.me.com:993 TLS | smtp.mail.me.com:587 STARTTLS | App-specific password |
| Yahoo | imap.mail.yahoo.com:993 TLS | smtp.mail.yahoo.com:465 TLS | OAuth2 in the browser once Yahoo approves; app password |
| AOL | imap.aol.com:993 TLS | smtp.aol.com:465 TLS | As Yahoo |
| GMX (.net / .de) | imap.gmx.net:993 TLS | mail.gmx.net:587 STARTTLS | Password; IMAP must be enabled in GMX settings |
| GMX (.com) | imap.gmx.com:993 TLS | mail.gmx.com:587 STARTTLS | As above |
| Web.de | imap.web.de:993 TLS | smtp.web.de:587 STARTTLS | Password; IMAP must be enabled |
| Fastmail | imap.fastmail.com:993 TLS | smtp.fastmail.com:465 TLS | App password |
| Proton Mail (Bridge) | 127.0.0.1:1143 STARTTLS | 127.0.0.1:1025 STARTTLS | Bridge password; trust Bridge's certificate on first use |
| One.com | imap.one.com:993 TLS | send.one.com:465 TLS | Password |
| Telia | mailin.telia.com:993 TLS (Telia's own autoconfig) | from the same | Password |
| Bahnhof | *to confirm* | *to confirm* | Password |

The database is a JSON file in Core, so entries can be added without code changes.

## 14. Security and privacy

- **Secrets** (passwords, app passwords, refresh tokens if any) live in
  Windows Credential Manager and never in the settings file or the database.
- **TLS** is required. Plain-text connections are refused except for
  127.0.0.1 (Proton Bridge). Certificate errors block the connection; the only
  exception is the trust-on-first-use step for Proton Bridge, which pins that
  certificate.
- **Displaying HTML mail:** WebView2 with scripts disabled, a strict
  Content-Security-Policy injected, and no navigation inside the view. Links
  open in the default browser after showing the real target on hover. **Remote
  images are held back** by default (Settings → General → Pictures from the
  internet: Ask first, Always show, Never show), with "Show pictures" for this
  message and "Always from this sender" - and never by themselves in Junk. When
  shown, only https pictures load; the 0/1-pixel and hidden ones that only report
  an opening are taken out first; and Kabelpost fetches them itself
  (WebResourceRequested answered from WinHTTP), so no cookie, referrer or browser
  detail goes with them. Unlike Gmail's image proxy this cannot hide the user's
  address or when they read - Kabelpost has no server of its own.
- **Attachments** are saved with the Mark-of-the-Web (`Zone.Identifier`), so
  Windows SmartScreen and Office Protected View apply.
- **AI and prompt injection:** mail content is untrusted. The local model can
  only read mail and produce text. It can't send, move or delete anything, and
  every AI draft goes through the user. The MCP server's write tools are off by
  default (§12).
- **Privacy:** no telemetry, no analytics, no account with the developer, as in
  Astro Dimmer. Kabelpost connects only to:
  - the user's mail servers
  - Microsoft's, Google's or Yahoo's sign-in, for accounts signed in there
  - the model download host, when the user downloads a model
  - optionally the Thunderbird ISPDB and the domain's autoconfig, during setup,
    sending only the domain name.

  This list goes on the privacy page.

## 15. Packaging and distribution

Same channels as Astro Dimmer:

- **Microsoft Store (MSIX).** It declares:
  - `startupTask`, for start with Windows
  - an app execution alias for `kabelpost-mcp.exe`
  - toast activation, for notification buttons
  - a `mailto:` protocol handler, so Kabelpost can be the default mail app
  - `internetClient`.
- **Per-user installer** (Inno Setup, no admin), x64 and ARM64, plus zips. On
  Windows 10 the installer bootstraps the WebView2 runtime if it's missing.
- **winget**: through the Store (`winget install 9N7J0WP9VJRK`, winget's msstore
  source), so there is no manifest of our own in winget-pkgs.
- Code signing via SignPath, as Astro Dimmer is set up for.
- The source lives at
  [github.com/thenail/kabelpost](https://github.com/thenail/kabelpost), whose
  GitHub Pages site (`docs/index.html`) holds the Store's privacy and support links.
- The website, privacy statement and terms of use are at
  **kabelpost.nagel.se**: static pages in `site/`, served by a Cloudflare
  Worker as nagel.se is. Contact address: kabelpost@nagel.se (Cloudflare Email
  Routing). The Entra app registration links to the privacy and terms pages.
  Where public downloads are hosted is decided in M9.
- Models are not part of any package (§11), so packages stay small, aiming
  under 30 MB.

## 16. Milestones

Each milestone ends with a working, testable app.

| # | Milestone | Done when |
| --- | --- | --- |
| **M0** | Skeleton | Solution, `build.ps1`, Core and tests, host/UI split with `Link`, tray icon, empty Settings-style window with NavigationView and title-bar search. The spikes from §17 are done. |
| **M1** | Read one account | SChannel transport, IMAP session with password login, MIME parser passing the corpus, SQLite store, Inbox sync, message list and reading pane with safe HTML. |
| **M2** | Full sync and search | All folders, SPECIAL-USE, IDLE, CONDSTORE/QRESYNC, flags, move and delete through `outbox_ops`, offline queue, retention with server search, FTS search box. |
| **M3** | Accounts | WAM discovery and XOAUTH2, Credential Manager, provider database and autoconfig chain, Add account flow, Accounts settings page. |
| **M4** | Compose and send | Editor, SMTP outbox, drafts sync, reply, reply-all and forward, attachments, autocomplete, undo send. |
| **M5** | Forwarded addresses | Identity model, matching, detection prompt, virtual folders, both send routes, relay setup guide. |
| **M6** | Taskbar | Panel with latest mail and identity checkboxes, badge icon, optional toasts with actions, start with Windows. |
| **M7** | MCP | stdio server, tools and permissions, host round-trip for writes, Settings page with client config, activity log. |
| **M8** | Local AI | `--ai` worker with llama.cpp, model choice and downloads, RAM rule, focus timer, all features in §11 including the setup assistant, and "Report this answer" on AI output (Store policy 11.16). |
| **M9** | Ship | 19 languages, accessibility pass, Store listing and screenshots, installer, winget, website and privacy page. |

## 17. Risks to prove early

Checked in M0, before building on them. Results as of 2026-11-09:

| # | Risk | Result |
| --- | --- | --- |
| 1 | **WAM → IMAP token for personal Microsoft accounts.** `WebAuthenticationCoreManager` returns a token with the `https://outlook.office.com/IMAP.AccessAsUser.All` scope for an MSA, with Kabelpost's own Entra app ID, and XOAUTH2 login succeeds. Fallback: the system browser with OAuth2 + PKCE on a loopback redirect. | **Passed** (in M1, adding a real Outlook.com account). Needed: the broker redirect URI `ms-appx-web://microsoft.aad.brokerplugin/<client id>`, *Allow public client flows*, and `wam_compat`/`api-version` 2.0 on the request. Lessons: without a login hint WAM silently picks the account Windows is signed in with, so Kabelpost passes the typed address as `LoginHint` and only reuses a matching account silently; and when the mailbox address is an alias of a Microsoft account named by another address, Outlook answers "User is authenticated but not connected" until XOAUTH2's user is the *account's* name - Kabelpost retries with it and keeps it as the account's IMAP user name. |
| 2 | **SChannel TLS client**, including STARTTLS mid-stream and TLS 1.3. | **Passed.** `Native/TlsSocket` with `--probe=host:port`: TLS 1.3 and valid certificates at Gmail, Outlook.com, iCloud, Yahoo, GMX, Web.de, Fastmail and One.com, IMAP on 993 and SMTP on 465 and 587 (STARTTLS), each handshake 30-350 ms. Lesson learned: Gmail's and Outlook's SMTP servers ask for an optional client certificate, and SChannel's `SEC_I_INCOMPLETE_CREDENTIALS` must be answered by calling it again, not by waiting for more data. Blocking sockets, one thread per connection; overlapped I/O only if M1 shows a need. |
| 3 | **llama.cpp static build with `/MT`**, matching the hybrid CRT, with Vulkan; binary size and load time for both tiers. | **Passed for the CPU back end.** Static libraries with `/MT` link into a hybrid-CRT exe (2.2 MB with the CPU back end) that depends on Windows DLLs only. Must be built with `GGML_OPENMP=OFF`: OpenMP brings in `VCOMP140.DLL` from the Visual C++ Redistributable, which needs admin rights to install. **Still open:** Vulkan (needs the Vulkan SDK on the build machine), ARM64, and model load times - all in M8. |
| 4 | **Read-only SQLite from a second process** (UI, MCP) while the host writes, in WAL mode. | **Passed.** SQLite 3.54.1 with FTS5 (vendored in `third_party/sqlite`): one writer process (466,000 messages in 9,300 transactions) and two read-only processes running 510 full-text searches with Swedish text at the same time - no `SQLITE_BUSY`, no errors, and no reader ever saw an older state than before. **Still open:** the same inside an MSIX package's `LocalState` (M9). |
| 5 | **Store policy** for downloading AI models after install, and the `kabelpost-mcp` alias. | **Passed, with one requirement.** Store Policies 7.20 (September 2026): 10.2.2 forbids downloading *code* that changes what the app does, not data such as model weights; 10.1.5 asks for the user's consent, which the download already has. 11.16 *Live Generative AI Content* requires disclosing generative AI in the Store listing and in Partner Center, and **a way for users to report inappropriate AI output** - added to M8. Execution aliases are an ordinary manifest extension. |

## 18. Calendar

One calendar, with every account's calendars laid over each other: each
calendar in a colour of its own, each shown or hidden with a tick in the
*Calendars* list (a button above the view, so the view has the page's width).
The user's own events in Outlook and Google calendars can be added, changed
and deleted; feeds stay read only. Added after v1's plan, at the user's
request (2026-11-13).

**Where events come from**

| Source | How | Repeating events |
| --- | --- | --- |
| Outlook.com, Microsoft 365 | Microsoft Graph `calendarView`, scope `Calendars.ReadWrite` | Expanded by Graph |
| Gmail, Google Workspace | Google Calendar API v3 `events` with `singleEvents`, scopes `calendar.events` and `calendar.calendarlist.readonly` | Expanded by Google |
| Any calendar feed (`.ics`, `webcal://`) | HTTPS GET, iCalendar (RFC 5545) | Expanded here (`Calendar::ICalendar`) |

- The sign-in pages ask for the calendar with the mail. Microsoft's is a
  second resource: it is asked for on the consent page only, the code is
  turned into tokens for the mail, and the calendar's token is bought with the
  same refresh token (`BrowserSignIn::RefreshCalendar`). An account signed in
  before - or by Windows (WAM), which keeps no refresh token - shows *Allow
  calendar access* instead, which signs in once in the browser.
- Google: the Calendar API must be enabled in Kabelpost's Google Cloud project.
  It asks for `calendar.events` (read, add, change and delete events, on every
  calendar the user has) and `calendar.calendarlist.readonly` (the list of
  calendars), ahead of writing, so that Google verifies the app once with the
  scopes it will keep. Both are *sensitive* scopes (verification, not the
  yearly security assessment `mail.google.com` needs). An account signed in
  with the earlier `calendar.readonly` shows *Allow calendar access* once.
- Microsoft: `Calendars.ReadWrite`, likewise ahead of writing. It needs no
  administrator's consent, and an account that granted only the earlier
  `Calendars.Read` shows *Allow calendar access* once.
- The host's `CalendarService` fetches two months back to a year ahead, every
  15 minutes and on request, on a thread of its own. Each calendar's events in
  that stretch are replaced whole (`MailStore::ReplaceEvents`); repeats are
  stored one row per occurrence.
- Feeds are fetched without cookies or credentials. Their address can be a
  secret (Google's private address), so it is never logged.

**Writing**

- *New event* on the page's bar, and *Edit* and *Delete* in an event's
  details. The editor has the title, the calendar (for a new event), all day,
  start and end, location and notes; moving the start keeps the length.
- Offered only for a calendar the service says may be written to (Google's
  `accessRole` owner or writer, Graph's `canEdit`) and an event that is the
  user's own (Google's `organizer.self`, Graph's `isOrganizer`), so an
  invitation is never changed or deleted for its organizer. Feeds never.
- An invitation in such a calendar can be *Declined* instead, after a
  question: the organizer is told, and it leaves the calendar. Graph has a
  `decline` action (`sendResponse`); Google takes the guests whole, so the
  event is fetched and its `attendees` PATCHed back with the user's answer
  `declined` (`sendUpdates=all`, `Calendar::Google::DeclineJson`). A repeating
  meeting's occurrence is declined alone.
- The page sends the event before and after (Link's `saveEvent`); the host's
  `CalendarService` writes it on its thread - POST for a new one, PATCH with
  only the fields that changed (`Calendar::Graph/Google::EventJson`), so what
  Kabelpost does not show (attendees, a formatted description, reminders)
  stays as it was, DELETE - and keeps the service's answer in the store by the
  event's key (`MailStore::SaveEvent`), since a fetch stores events afresh
  with new ids. The page hears back (`eventWritten`) and says so if it failed.
- A repeating event's occurrence is changed or deleted alone, by its own id;
  the editor and the question before deleting say so. The whole series is not
  edited here.
- Graph's events are fetched with their whole body as text (`Prefer:
  outlook.body-content-type="text"`), not the 255-character preview, so notes
  edited here are not cut short when written back.

**Time**

Moments are Unix seconds in UTC. An all-day event is dates: its first day's
UTC midnight to the midnight after its last, shown on those days wherever the
PC is. Zones come from Windows - IANA names through the C++ library's ICU
(Windows 10 1903 and later), Windows names (as Outlook writes them) through
`SystemTimeToTzSpecificLocalTimeEx` - and from a feed's own `VTIMEZONE`, which
wins. A wall time the clocks skip is read an hour on; one they show twice, the
first.

**Store** (schema 21)

- `calendar`: account (null for a feed), the service's id or the feed's
  address, name, colour, shown, when last fetched and what went wrong. An
  account whose calendars cannot be read keeps one stand-in row in its name,
  for the page to offer the sign-in.
- `event`: calendar, a key stable across fetches, start, end, all-day, title,
  location, notes, organiser, link, tentative, free.
- The UI reads it as it reads mail; showing or hiding a calendar and adding or
  removing a feed go to the host (`calendarShown`, `addFeed`, `removeFeed`).

**Views** (`CalendarPane`, laid out by `Calendar::Layout`, tested headless)

- **Day** and **Week**: hours down the side, events side by side where they
  overlap, all-day and day-long events as bars in lanes above, a red line at
  the time it is now. The week starts on the day the user's region says. The
  working day (07:00-20:00) fills the room the view has and is what opens; the
  night's hours are shaded and under half as high (`Calendar::HourScale`).
- **Month**: six weeks, each day's events as many as fit, then "N more".
- **Agenda**: the coming 30 days, by day.
- An event opens a card with its time, calendar, place, organiser, notes and
  its meeting link.
- Dates and times are written as the user's region writes them; a day's
  heading has its weekday, and today and tomorrow are named.
- The bar: Today and the arrows beside what is on show; the calendars, the
  views and *New event* on the right, as icons alone when the page is narrow.
  The view chosen is kept (`AppSettings::CalendarView`).
- Today's column is tinted; in a month, weekends are shaded.
- A double-click on a time in a day or week makes a new event there (the half
  hour clicked, an hour long), on a day in a month a new one that day; on one
  of the user's own events it opens the editor.
- **Search**: while the calendar is open the search box searches its events -
  every word in the title, place, notes, organiser or calendar's name, case and
  accents aside (`Calendar::Matches`) - over all that is kept, upcoming first,
  then earlier. A view or *Today* leaves the search.
