# Microsoft Store

The Store package is an MSIX of the same build the installer and the zip take.
`build.ps1 -Store` copies the files into `build\store\layout\<platform>`, adds
[Package.appxmanifest](Package.appxmanifest) (as `AppxManifest.xml`) and the
logos in [Images](Images) (drawn from the app's icon by
`tools\store-images.ps1`), and packs them:

```powershell
.\build.ps1 -Platform x64 -Store
.\build.ps1 -Platform ARM64 -Store
```

They are unsigned: the Store signs what it publishes.

Packaged, the app does some things differently, all decided at run time
(`Native\Shell.cpp`):

- **Start with Windows** is the manifest's `StartupTask`, which starts it in
  the tray (as the installer's `--background` does).
- **`kabelpost-mcp`** is an app execution alias for MCP clients; Settings >
  AI assistants shows it in the config to copy.
- **Email links** arrive by protocol activation (`mailto`), which Windows
  offers once the user picks Kabelpost as the mail app.
- **Notifications** use the package's own identity.
- **Mail, settings and models** live in the package's LocalState; logs go
  beside the settings, as the install folder is read-only.

## First submission

1. The name **Kabelpost** is reserved in
   [Partner Center](https://partner.microsoft.com/dashboard/apps-and-games/overview)
   (Store ID `9N7J0WP9VJRK`, package family `10870thenail.Kabelpost_5xp0vwj4530d0`,
   <https://apps.microsoft.com/detail/9N7J0WP9VJRK>), and its identity from
   **Product management > Product identity** is in
   [Package.appxmanifest](Package.appxmanifest).
2. Build both packages.
3. Start a submission:
   - **Pricing and availability**: Free.
   - **Properties**: category *Productivity*. Privacy policy:
     `https://thenail.github.io/kabelpost/#privacy`. Website:
     `https://thenail.github.io/kabelpost/`. Support:
     `https://thenail.github.io/kabelpost/#support`. The page is
     `docs/index.html`, served by GitHub Pages from github.com/thenail/kabelpost.
   - **Generative AI** (Store policy 11.16): none. The assistant is off in
     this build (`Ai::Enabled` in `src/Kabelpost/Ai/Engine.h`); when it comes
     back, declare that the app generates content with AI, on the device, and
     that answers carry *Report it*, which writes a report to
     kabelpost@nagel.se for the user to send.
   - **Age ratings**: the questionnaire. Email reaches people outside the
     app (user-to-user communication); there are no purchases.
   - **Packages**: both `.msix` files.
   - **Submission options**: `runFullTrust` needs a reason, for example:
     *Kabelpost is a desktop mail client built with WinUI 3 and Win32. It keeps
     a tray process that syncs mail over IMAP with its own TLS connections and
     serves MCP clients over stdio, which need a full-trust process.*
   - **Store listings**: the text below, and screenshots.
4. Submit.

## Uploading

[tools/store.py](../../tools/store.py) talks to the Store's submission API with
the Entra app that Partner Center trusts (credentials in the file
`KABELPOST_STORE_ENV` names; never printed):

```powershell
python -I tools\store.py status
python -I tools\store.py draft           # first submission: fills the draft from listing.json, uploads; no commit
python -I tools\store.py update notes.txt  # later versions: packages replaced, release notes, committed
```

The age ratings, the generative-AI declaration and the `runFullTrust` reason
are set in Partner Center only, so the first submission is finished and
submitted there. The listing text below is in [listing.json](listing.json).
The Store refuses a package whose version is not higher than the last.

## Listing

The listing is in [listing.json](listing.json), in all 19 languages the app
speaks: what every language shares (title, links, copyright, the screenshots'
names) at the top, and under `listings` each language's short description,
description (a paragraph an entry), features, search terms, release notes and
screenshot captions. `store.py draft` sends every language there, each with
its own screenshots, and drops from the submission any language no longer
listed. The English text, for reading here:

**Short description**

> A minimal email client for Windows: every account in one place, and the latest mail on the taskbar.

**Features**

- Looks like Windows Settings, light and dark
- Every account in one place; Outlook.com without a password
- Forwarded addresses as addresses of their own
- Search across all mailboxes, and older mail on the server
- The latest mail on the taskbar; optional notifications
- MCP server for AI apps, with permissions you set
- Undo send, and a history of what was done with Undo

## Screenshots

Kabelpost on made-up mail, never anyone's real mail, in
`Screenshots\<language>\inbox-light.png` and `inbox-dark.png`; a language
without its own gets the English ones. Taken by
[tools/store-screenshots.ps1](../../tools/store-screenshots.ps1), from a
Release build:

```powershell
.\tools\store-screenshots.ps1                    # all 19 languages, light and dark
.\tools\store-screenshots.ps1 -Languages sv,de   # some of them
```

For each it starts `Kabelpost.exe --demo=<folder> --lang=<language>
--theme=<theme>`: invented accounts and messages
(`src/Kabelpost.Core/Demo.cpp`) in a store of their own, without syncing, and a
host of their own beside a Kabelpost already running. It sizes the window to
2400x1350, brings it to the front for a moment and copies the screen there.
Nothing is clicked or typed; the screen is busy for about ten seconds a
picture. The mail itself is in English in every language.
