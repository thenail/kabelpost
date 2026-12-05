# Google verification: what to submit

What Kabelpost's OAuth app needs in Google Cloud's **Verification Center**, ready to paste.
How the app was registered is in [google-sign-in.md](google-sign-in.md); the domain,
`nagel.se`, is already verified in Search Console.

Do it signed in as `kabelpost@nagel.se`, the project's owner.

## 1. Before submitting

1. **Try calendar writing live.** In Kabelpost, in one of your Google calendars: add an
   event, change it, then delete it. Check each step in Google Calendar on the web.
   `trace.txt` logs each one as `calendar: an event added` / `changed` / `deleted`.
2. **Branding** (*Google Auth Platform → Branding*): check these, then save.

   | Field | Value |
   | --- | --- |
   | App name | Kabelpost |
   | User support email | kabelpost@nagel.se |
   | App logo | `packaging/store/Images/StoreLogo.png`, scaled to 120 × 120 |
   | Application home page | https://kabelpost.nagel.se/ |
   | Application privacy policy link | https://kabelpost.nagel.se/privacy |
   | Application terms of service link | https://kabelpost.nagel.se/terms |
   | Authorized domains | nagel.se |
   | Developer contact information | kabelpost@nagel.se |

3. **Scopes** (*Data Access*): exactly these, nothing more.
   - `openid`, `.../auth/userinfo.email` (non-sensitive)
   - `https://www.googleapis.com/auth/calendar.events` (sensitive)
   - `https://www.googleapis.com/auth/calendar.calendarlist.readonly` (sensitive)
   - `https://mail.google.com/` (restricted)

## 2. Scope justifications

Paste each into the field for its scope.

**`https://mail.google.com/`**

> Kabelpost is a desktop email client for Windows. It reads, searches, organizes and sends
> the user's Gmail through IMAP and SMTP, the standard mail protocols, using OAuth 2.0
> (XOAUTH2) instead of the user's password. Gmail's IMAP and SMTP servers accept only this
> scope; the narrower Gmail API scopes do not work with IMAP or SMTP, so no narrower scope
> can provide the features. Kabelpost has no server: the mail is downloaded to, stored on and
> processed on the user's own PC, and is never sent to the developer or any other party.
> The user can let AI apps on the same PC work with their mail through Kabelpost's local
> MCP server. That is off until the user turns it on and chooses the addresses, and the
> privacy policy describes it.

**`https://www.googleapis.com/auth/calendar.events`**

> Kabelpost shows the user's Google calendars beside their mail, and lets the user add,
> change and delete their own events, and answer invitations. It needs to read and write
> events; it does not change calendar settings or sharing. Events are stored only on the
> user's PC and are never sent to the developer, to AI apps or to anyone else.

**`https://www.googleapis.com/auth/calendar.calendarlist.readonly`**

> Kabelpost lists the user's calendars so the user can choose which to show, with each
> calendar's name and color, and shows whether it can be written to. It only reads the list
> and never changes it.

## 3. The demo video

One unlisted YouTube video, in English, about 3–5 minutes. Google wants to see the
consent screen and every scope in use. Record the screen with the browser's address bar
visible.

1. **Start:** Kabelpost's window, then *Add account → Sign in with Google*.
2. **Consent:** the browser opens Google's sign-in. Show the address bar: it contains
   `client_id=…`, Kabelpost's client ID. Choose the account and show the consent screen
   listing the scopes. Allow.
3. **Mail (`mail.google.com`):** back in Kabelpost the Gmail account appears and its mail
   syncs. Open a message, search, move a message to a folder, delete one, and send one.
4. **Calendar list (`calendarlist.readonly`):** open the calendar and show the user's
   calendars listed, choosing which to show.
5. **Events (`calendar.events`):** add an event, change its time, then delete it. Show
   each change in Google Calendar on the web as well.
6. **End:** Settings, showing that the MCP server is off by default.

Use a test account or the `--demo` data where possible, so no private mail is in the video.

**Recording it in Windows Sandbox** keeps your own mail, accounts and desktop out of
the picture, and everything is erased when the sandbox closes:

1. `.\build.ps1 -Configuration Release`, then `.\tools\demo-video\Start-DemoSandbox.ps1`.
   The sandbox opens with Kabelpost in English, whatever the language of Windows is.
2. Sign in with a Google account made for the video. If the OAuth app is still in
   *Testing*, add that account under *Audience → Test users* first.
3. Maximize the sandbox window. Record it with Snipping Tool on your own PC
   (Win+Shift+R, drag over the sandbox window, Start). Say nothing, or narrate in English.
4. Save the MP4 and upload it to YouTube as **Unlisted**. Paste its link into the
   verification form.

## 4. The security assessment (CASA)

The restricted scope normally needs a yearly CASA assessment, but Google's rule applies it
to apps that store or transmit restricted data on servers. Kabelpost has no server. If the
review asks for an assessment, answer:

> Kabelpost is a client-only desktop application. It has no backend server: Gmail data
> goes directly between Google's IMAP/SMTP servers and the user's PC, is stored only in a
> local database in the user's Windows profile, and is never transmitted to the developer
> or any server we operate. OAuth tokens are kept in Windows Credential Manager. As we do
> not store or transmit restricted scope data on servers, we understand that the third-party
> security assessment does not apply, and ask you to confirm this. The source code is
> public at https://github.com/thenail/kabelpost (MIT).

## 5. Questions to expect

- **AI apps through MCP:** they get mail only after the user turns the server on and
  chooses which addresses they may see; this is a transfer the user starts, which the
  Limited Use rules allow. The calendar is never offered to them.
- **The assistant:** the privacy policy describes a local language model. It is off in the
  current release; when it returns, it runs on the PC and does not train on mail.
- **Users so far:** Kabelpost is in the Microsoft Store since December 2026.
