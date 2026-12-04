# Registering Kabelpost with Google

Once Kabelpost has a Google OAuth client, Gmail and Google Workspace addresses
get **Sign in with Google** on the Add account form. An app password stays
available as an alternative. Without a client, Gmail uses app passwords only.
The code is in `src/Kabelpost/Native/BrowserSignIn.cpp`. The client ID and
secret go in `env.local` at the repository root, which git ignores. `build.ps1`
writes them into `Native/SignInClients.local.h`, which git also ignores.

## Before you start

- **Use a Google account that shows nagel.se, not your own name.** The consent
  screen shows the *user support email*, and Google accepts only the email of
  the account that owns the project, or a Google Group that account manages.
  Create a Google account for `kabelpost@nagel.se` at
  [accounts.google.com/signup](https://accounts.google.com/signup) using
  *Use your existing email*, and create the project while signed in as it.
- **Deploy the privacy page first.** The consent screen links to it, and it now
  has the Google section that Google's policy asks for
  (`site/content/en/privacy.html`).

## Steps

1. Go to [console.cloud.google.com](https://console.cloud.google.com) and create
   a project named **Kabelpost**.
2. Open **APIs & Services → Library**, find **Gmail API** and click **Enable**.
   Kabelpost uses IMAP, not this API, but its scopes are listed only once the
   API is enabled. Enable **Google Calendar API** too: Kabelpost reads and
   writes the calendar through it.
3. Open **Google Auth Platform → Branding** and fill in:
   - App name: **Kabelpost**
   - User support email: **kabelpost@nagel.se**
   - App logo: leave it empty. A logo makes Google review the branding before
     the app can be published.
   - App home page: `https://kabelpost.nagel.se`
   - Privacy policy: `https://kabelpost.nagel.se/privacy`
   - Terms of service: `https://kabelpost.nagel.se/terms`
   - Authorized domain: `nagel.se`
   - Developer contact: `kabelpost@nagel.se`
4. Open **Audience**, choose **External**, then click **Publish app**, so the
   status is *In production*. Don't leave it in *Testing*: there, only listed
   test users can sign in, and Google lets sign-ins lapse after seven days.
5. Open **Data Access → Add or remove scopes** and add:
   - `openid`
   - `.../auth/userinfo.email`
   - `https://mail.google.com/` (add it by hand under *Manually add scopes*)
   - `https://www.googleapis.com/auth/calendar.events`
   - `https://www.googleapis.com/auth/calendar.calendarlist.readonly`

   Save. Don't submit for verification yet.
6. Open **Clients → Create client**, set the application type to **Desktop app**
   and the name to *Kabelpost for Windows*, then click **Create**. Copy the
   **Client ID** and **Client secret**. A desktop client accepts the loopback
   address Kabelpost listens on (`http://127.0.0.1:<port>`) without any
   configuration.
7. Put both values in `env.local` as `GOOGLE_CLIENT_ID=…` and
   `GOOGLE_CLIENT_SECRET=…`, then build with `build.ps1`. For a desktop app the
   secret is not truly confidential (RFC 8252, section 8.5), but it stays out
   of git all the same.

## Trying it

In **Settings → Accounts → Add account**, type a Gmail address and click
**Sign in with Google**. Until the app is verified, Google shows *Google hasn't
verified this app*: click **Advanced → Go to Kabelpost (unsafe)**, then allow
access. The browser says you can close the tab, and the account appears in
Kabelpost. The account you sign in with must be the address you typed.

## Unverified, and what verification takes

As long as the app is unverified, every user sees that warning, and Google
caps how many users can sign in (100, as far as I know). That is enough for
your own use and a few testers.

To remove the warning, open **Verification Center** and submit the app.
Google checks the branding first, then the scopes.

### Branding

The home page and privacy policy must be on the authorized domain, and you must
prove you own that domain. `kabelpost.nagel.se` is a subdomain of `nagel.se`,
so both pages already count. The home page must be public, describe Kabelpost,
and link to the privacy policy. It does.

To prove you own `nagel.se`:

1. Sign in to [Google Search Console](https://search.google.com/search-console)
   as `kabelpost@nagel.se`, the account that owns the Cloud project. Google
   accepts the verification only from an owner of the project.
2. Click **Add property**, choose **Domain**, enter `nagel.se` and click
   **Continue**.
3. Copy the TXT record Google shows (`google-site-verification=…`).
4. At the DNS host for `nagel.se`, add a TXT record on the root (`@`) with that
   value. Leave any existing TXT records, such as SPF, in place.
5. Back in Search Console, click **Verify**. DNS changes can take a while to
   spread. If Google can't find the record yet, try again later.

Keep the TXT record afterwards. Google checks it again from time to time.

### Scopes

The two calendar scopes are *sensitive*: Google asks for a justification and
for the demo video to show them in use, so add, change and delete an event in
it. Writing to the calendar must therefore be in the app before you submit.

For `https://mail.google.com/`, which is a restricted scope, Google asks for:

- a demo video and a justification of the scope: IMAP and SMTP accept no
  narrower one
- a **CASA security assessment** by an authorized lab, renewed every year,
  which takes weeks and costs money

Two features will draw questions in the review:

- The **MCP server** can hand mail to an AI app the user connects. That is a
  transfer the user starts, which the Limited Use rules allow when it is the
  user's choice and visible in the app. The privacy page says so.
- The **assistant** runs on the PC and doesn't train on mail, which also
  follows the Limited Use rules.
