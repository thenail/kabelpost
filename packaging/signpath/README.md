# Code signing (SignPath)

Kabelpost's releases are signed through [SignPath Foundation](https://signpath.org)'s free
signing for open-source projects; the policy is on the website:
<https://thenail.github.io/kabelpost/#code-signing>.

The workflow (`.github/workflows/build.yml`) signs only for a `v*` tag, and only once the
repository is set up for it; until then every build, tagged or not, is unsigned. It sends
two signing requests, each waiting for an approval in SignPath:

1. **app** ([app.xml](app.xml)): `Kabelpost.exe` for x64 and ARM64. The installers, zips and Store
   packages are then made from the signed files.
2. **installers** ([installers.xml](installers.xml)): the two setup exes.

## Setting it up, once

1. Apply at <https://signpath.org/apply.html>. Once accepted, SignPath makes a project for
   Kabelpost with a release signing policy.
2. In the SignPath project, add two artifact configurations with the slugs `app` and
   `installers`, pasting in the two XML files here.
3. In SignPath, make a CI user with submitter rights on the project's release signing policy,
   and an API token for it.
4. In the GitHub repository's settings (*Secrets and variables > Actions*):
   - secret `SIGNPATH_API_TOKEN`: that API token
   - variable `SIGNPATH_ORGANIZATION_ID`: the organization ID SignPath shows
   - only if SignPath's slugs differ from these defaults: variables `SIGNPATH_PROJECT_SLUG`
     (default `kabelpost`) and `SIGNPATH_POLICY_SLUG` (default `release-signing`)

Then push a `v*` tag, and approve the two requests in SignPath when they come.

The signed files must carry the product name "Kabelpost" and the release's version, which
`app.xml` checks: bump the version in every `.rc` file together.
