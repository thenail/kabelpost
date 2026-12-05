# Opens Kabelpost in Windows Sandbox for recording Google's demo video
# (docs/google-verification.md, section 3): a clean PC with none of your
# mail or accounts, erased when the sandbox closes.
#
#   .\build.ps1 -Configuration Release
#   .\tools\demo-video\Start-DemoSandbox.ps1
#
# InSandbox.ps1 runs inside: it copies the Release build to C:\Kabelpost (the
# app writes its log beside itself) and starts it in English. Sign in to the
# test Google account in the sandbox's Edge; record the sandbox's window from
# this PC with Snipping Tool (Win+Shift+R).
$ErrorActionPreference = 'Stop'
$root = Resolve-Path (Join-Path $PSScriptRoot '..\..')
$app = Join-Path $root 'build\x64\Release\Kabelpost'
if (-not (Test-Path (Join-Path $app 'Kabelpost.exe'))) { throw 'Build x64 Release first: .\build.ps1 -Configuration Release' }

# The script is mapped as a folder of its own, read-only.
$scripts = Join-Path $env:TEMP 'KabelpostDemo'
New-Item -ItemType Directory -Force $scripts | Out-Null
Copy-Item (Join-Path $PSScriptRoot 'InSandbox.ps1') (Join-Path $scripts 'setup.ps1') -Force

$wsb = Join-Path $scripts 'demo.wsb'
@"
<Configuration>
  <Networking>Enable</Networking>
  <MemoryInMB>8192</MemoryInMB>
  <ClipboardRedirection>Disable</ClipboardRedirection>
  <MappedFolders>
    <MappedFolder><HostFolder>$app</HostFolder><SandboxFolder>C:\App</SandboxFolder><ReadOnly>true</ReadOnly></MappedFolder>
    <MappedFolder><HostFolder>$scripts</HostFolder><SandboxFolder>C:\Script</SandboxFolder><ReadOnly>true</ReadOnly></MappedFolder>
  </MappedFolders>
  <LogonCommand><Command>powershell.exe -ExecutionPolicy Bypass -WindowStyle Hidden -File C:\Script\setup.ps1</Command></LogonCommand>
</Configuration>
"@ | Set-Content $wsb -Encoding UTF8
Start-Process $wsb
'Sandbox starting; Kabelpost opens in it in a minute or so.'
