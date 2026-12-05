# Runs inside Windows Sandbox: Kabelpost copied off the read-only mapping
# (it writes trace.txt beside itself) and started in English, for Google's
# demo video. Nothing here signs in; that is done by hand on camera.
$ErrorActionPreference = 'Stop'
Copy-Item 'C:\App' 'C:\Kabelpost' -Recurse -Force
Start-Process 'C:\Kabelpost\Kabelpost.exe' -ArgumentList '--lang=en-US'
