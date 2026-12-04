# winget

[manifests](manifests) holds the manifests for `NagelSe.Kabelpost`, as they go to
[microsoft/winget-pkgs](https://github.com/microsoft/winget-pkgs) - published
as nagel.se, as everything about Kabelpost is.

For a release:

1. `.\build.ps1 -Installer` (and `-Platform ARM64`), then put the setup exes
   where the manifest's `InstallerUrl` points:
   `https://kabelpost.nagel.se/download/` (`site/static/download`, deployed
   with the site).
2. Copy the version folder to the new version, and update `PackageVersion`
   in all three files, the `InstallerUrl`s, and the `InstallerSha256`s
   (`(Get-FileHash <exe>).Hash`). Add an ARM64 entry when there is an ARM64
   installer.
3. Check with `winget validate --manifest <folder>` and try
   `winget install --manifest <folder>`.
4. Open a pull request to microsoft/winget-pkgs with the folder under
   `manifests/n/NagelSe/Kabelpost/<version>`, from a GitHub account that does
   not carry a personal name.
