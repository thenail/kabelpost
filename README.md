# Kabelpost

A minimal email client for Windows that looks like Windows Settings, lives on
the taskbar, and has a local AI and an MCP server. *Post över kabel*: mail over
the wire.

- [idea.md](idea.md): the original brief
- [DESIGN.md](DESIGN.md): what is being built and how, with the milestones
- [thenail.github.io/kabelpost](https://thenail.github.io/kabelpost/): the
  website, with the privacy statement and support (`docs/index.html`)

Install it from the [Microsoft Store](https://apps.microsoft.com/detail/9N7J0WP9VJRK),
or with `winget install 9N7J0WP9VJRK`.

Problems and ideas: [open an issue](https://github.com/thenail/kabelpost/issues).
MIT licensed, see [LICENSE](LICENSE).
[Code signing policy](https://thenail.github.io/kabelpost/#code-signing).

## Building

Needs Visual Studio 2026 with the *Desktop development with C++* workload and
the *Windows App SDK C++* component, as Astro Dimmer does.

```powershell
.\build.ps1                               # Debug x64, runs the tests
.\build.ps1 -Configuration Release -Platform ARM64
.\build.ps1 -Zip                          # Release build plus a zip
```

Output: `build\<Platform>\<Configuration>\Kabelpost\Kabelpost.exe`.

GitHub Actions ([.github/workflows/build.yml](.github/workflows/build.yml)) builds both
platforms, runs the tests and makes the installers, zips and Store packages on
every push; a `v*` tag also publishes the installers and zips as a release.

Strings are kept in one table, `src\Kabelpost\Strings\strings.csv`;
`tools\strings.ps1` (run by the build) generates the `.resw` files from it.

## Switches for working on the UI

| Switch | Effect |
| --- | --- |
| `--simulate-accounts=N` | Made-up addresses and mail (example.* domains), N from 1 to 4 |
| `--show` | Opens the taskbar panel at startup |
| `--pin` | Keeps the panel open when it loses focus |
| `--settings` | Opens the main window on Settings |
| `--background` | Starts with only the tray icon, as at sign-in |
| `--theme=dark\|light` | Overrides the app theme |
| `--lang=sv` | Overrides the display language |
| `--probe-calendar-write` | Adds a test event to the first writable calendar of a Google account, moves it an hour, deletes it, and checks each step against Google; statuses in `probe.txt` beside the exe |
| `--probe-panel=folder` | Draws the taskbar panel into pictures there (light, dark, high contrast), then exits |
| `--probe-panel-window=folder` | Opens the panel's window without the focus, photographs it, then exits |

A log of what the processes did is written to `trace.txt` beside the exe.
