# kabelpost.nagel.se

Kabelpost's website: a start page, the privacy statement and the terms of use,
in English and Swedish. Static HTML built from `content/<lang>/*.html` by
`build.mjs`, served by a Cloudflare Worker (`src/worker.js`) on
kabelpost.nagel.se, the same way nagel.se itself is served.

- **Edit a page:** change `content/en/<page>.html` and `content/sv/<page>.html`
  together. The first line of each is its title and description as JSON.
- **Preview:** `npm run dev` (builds, then serves on http://localhost:8787).
- **Deploy:** `npm run deploy`. It reads `CLOUDFLARE_API_TOKEN` and
  `CLOUDFLARE_ACCOUNT_ID` from `C:\Dev\nagel.se\deploy.env`, so the token is
  never in this repository.

The privacy statement must describe what the app actually does: update it, and
its date, whenever Kabelpost's handling of data changes (DESIGN.md section 14).
The fonts are nagel.se's (Inter and Instrument Serif, SIL Open Font License,
`static/fonts/OFL-*.txt`).

**Downloads** are served from `static/download/` as `/download/<file>`: put
the release's setup exes there (`build.ps1 -Installer`) before deploying. They
are not committed - Workers static assets take files up to 25 MB each.
