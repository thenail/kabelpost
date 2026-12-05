# Restores NuGet packages, builds everything and runs the tests.
#
#   .\build.ps1                      Debug, x64
#   .\build.ps1 -Configuration Release -Platform ARM64
#   .\build.ps1 -Installer           Release, plus the per-user setup exe
#   .\build.ps1 -Zip                 Release, plus a zip of the app to run without installing
#   .\build.ps1 -Store               Release, plus an MSIX package for the Microsoft Store
#
# Output: build\<Platform>\<Configuration>\Kabelpost\Kabelpost.exe
#         build\installer\Kabelpost-setup-<version>.exe (x64), Kabelpost-setup-ARM64-<version>.exe
#         build\zip\Kabelpost-zip-<version>.zip (x64), Kabelpost-zip-ARM64-<version>.zip
#         build\store\Kabelpost-store-<version>.msix (x64), Kabelpost-store-ARM64-<version>.msix
#
# As Astro Dimmer's build.ps1 makes them (DESIGN.md section 15).
#
# Needs Visual Studio 2026 with the C++ desktop workload and the Windows App
# SDK C++ component (Microsoft.VisualStudio.Component.WindowsAppSdkSupport.Cpp).
param(
    [ValidateSet('Debug', 'Release')] [string] $Configuration = 'Debug',
    [ValidateSet('x64', 'ARM64')] [string] $Platform = 'x64',
    [switch] $SkipTests,
    [switch] $Installer,
    [switch] $Zip,
    [switch] $Store,
    [switch] $SkipBuild
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot

# A Debug build needs the debug CRT, which only developer machines have.
if ($Installer -or $Zip -or $Store) { $Configuration = 'Release' }

if (-not $SkipBuild) {
    # C++ projects restore packages.config with nuget.exe; fetch it on first use.
    $nuget = Join-Path $root 'tools\nuget.exe'
    if (-not (Test-Path $nuget)) {
        New-Item -ItemType Directory -Force (Split-Path $nuget) | Out-Null
        Invoke-WebRequest 'https://dist.nuget.org/win-x86-commandline/latest/nuget.exe' -OutFile $nuget
    }
    & $nuget restore (Join-Path $root 'src\Kabelpost\packages.config') `
        -PackagesDirectory (Join-Path $root 'packages') -NonInteractive -Verbosity quiet

    # The translations are generated from one table (tools\strings.ps1).
    & (Join-Path $root 'tools\strings.ps1')

    # llama.cpp (DESIGN.md section 11), as static libraries linked into the
    # exe: built with CMake - a pinned portable copy, fetched on first use -
    # and only again when its commit or these options change. Always
    # optimised: a Debug build gets the debug CRT it must match, not slow
    # inference. CPU back end with AVX2; Vulkan is still open (section 17).
    $llamaSource = Join-Path $root 'third_party\llama.cpp'
    if (-not (Test-Path (Join-Path $llamaSource 'CMakeLists.txt'))) {
        git -C $root submodule update --init --depth 1 third_party/llama.cpp
    }
    $cmakeVersion = '4.4.5'
    $cmakeDir = Join-Path $root "tools\cmake-$cmakeVersion-windows-x86_64"
    $cmake = Join-Path $cmakeDir 'bin\cmake.exe'
    if (-not (Test-Path $cmake)) {
        $cmakeZip = Join-Path $root "tools\cmake-$cmakeVersion.zip"
        Invoke-WebRequest "https://github.com/Kitware/CMake/releases/download/v$cmakeVersion/cmake-$cmakeVersion-windows-x86_64.zip" -OutFile $cmakeZip
        $hash = (Get-FileHash $cmakeZip -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($hash -ne '326c826486d46a23cf9d5a1c9ee3a567d427bdd02c4a34071937a2a675cff004') {
            Remove-Item $cmakeZip
            throw "CMake download does not match its checksum"
        }
        Expand-Archive $cmakeZip -DestinationPath (Join-Path $root 'tools') -Force
        Remove-Item $cmakeZip
    }
    $llamaBuild = Join-Path $root "build\llama\$Platform\$Configuration"
    $runtime = if ($Configuration -eq 'Debug') { 'MultiThreadedDebug' } else { 'MultiThreaded' }
    $llamaOptions = @(
        '-DBUILD_SHARED_LIBS=OFF', "-DCMAKE_MSVC_RUNTIME_LIBRARY=$runtime",
        '-DLLAMA_CURL=OFF', '-DLLAMA_BUILD_TESTS=OFF', '-DLLAMA_BUILD_EXAMPLES=OFF', '-DLLAMA_BUILD_TOOLS=OFF',
        '-DLLAMA_BUILD_SERVER=OFF', '-DLLAMA_BUILD_COMMON=OFF', '-DGGML_OPENMP=OFF')
    if ($Platform -eq 'x64') { $llamaOptions += '-DGGML_NATIVE=OFF', '-DGGML_AVX=ON', '-DGGML_AVX2=ON', '-DGGML_FMA=ON', '-DGGML_F16C=ON' }
    # MSVC on ARM64 has no -march, so llama.cpp only takes it with
    # GGML_NATIVE: it probes the build machine's CPU. Built on x64 the probes
    # cannot run, which leaves plain ARMv8 NEON - every ARM64 PC has it.
    else { $llamaOptions += '-DGGML_NATIVE=ON' }
    $llamaStamp = Join-Path $llamaBuild 'kabelpost.stamp'
    $llamaWanted = (git -C $llamaSource rev-parse HEAD) + ' ' + ($llamaOptions -join ' ')
    if (-not (Test-Path $llamaStamp) -or (Get-Content $llamaStamp -Raw).Trim() -ne $llamaWanted) {
        Write-Host "Building llama.cpp ($Platform, $runtime)"
        # The repo's Directory.Build.props (the hybrid CRT) is for our own
        # projects; CMake's checks fail under it. An empty one here stops
        # MSBuild's search upwards. The libraries join the hybrid CRT when
        # the exe links them.
        New-Item -ItemType Directory -Force (Join-Path $root 'build\llama') | Out-Null
        Set-Content (Join-Path $root 'build\llama\Directory.Build.props') '<Project />'
        # The same Visual Studio the rest of the build takes: 2026 here, and
        # 2022 too (CI runners), as the projects build with either.
        $vsMajor = (& "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -prerelease `
            -requires Microsoft.Component.MSBuild -property installationVersion | Select-Object -First 1).Split('.')[0]
        $generator = @{ '17' = 'Visual Studio 17 2022'; '18' = 'Visual Studio 18 2026' }[$vsMajor]
        if (-not $generator) { throw "llama.cpp: no CMake generator for Visual Studio $vsMajor" }
        # A pinned MSVC (VCToolsVersion, as CI sets it) applies to llama.cpp
        # too, so the libraries and the exe come from one compiler.
        [string[]] $toolset = if ($env:VCToolsVersion -like '14.4*') { '-T', "v143,version=$env:VCToolsVersion" }
            elseif ($env:VCToolsVersion) { '-T', "version=$env:VCToolsVersion" } else { @() }
        & $cmake -S $llamaSource -B $llamaBuild -G $generator -A $Platform @toolset @llamaOptions | Out-Null
        if ($LASTEXITCODE -ne 0) { throw 'llama.cpp: CMake configure failed' }
        & $cmake --build $llamaBuild --config Release --target llama ggml ggml-base ggml-cpu -j 8 '--' '-v:quiet' '-nologo' | Out-Null
        if ($LASTEXITCODE -ne 0) { throw 'llama.cpp: build failed' }
        Set-Content $llamaStamp $llamaWanted
    }

    # Kabelpost's registrations with Google and Yahoo, from env.local (not in
    # git) into a header that is not in git either (Native/SignInClients.h).
    # Without env.local, those services keep app passwords.
    $clientsHeader = Join-Path $root 'src\Kabelpost\Native\SignInClients.local.h'
    $envLocal = Join-Path $root 'env.local'
    if (Test-Path $envLocal) {
        $values = @{}
        foreach ($line in Get-Content $envLocal) {
            if ($line -match '^\s*([A-Z_]+)\s*=\s*(.*?)\s*$') { $values[$Matches[1]] = $Matches[2].Trim('"') }
        }
        $quote = { param($name) '"' + ($values[$name] -replace '[\\"]', '') + '"' }
        $header = @(
            '// Made by build.ps1 from env.local; not in git.',
            '#pragma once',
            'namespace Kabelpost::Native::SignInClients',
            '{',
            "    inline constexpr char GoogleClientId[] = $(& $quote 'GOOGLE_CLIENT_ID');",
            "    inline constexpr char GoogleClientSecret[] = $(& $quote 'GOOGLE_CLIENT_SECRET');",
            "    inline constexpr char YahooClientId[] = $(& $quote 'YAHOO_CLIENT_ID');",
            "    inline constexpr char YahooClientSecret[] = $(& $quote 'YAHOO_CLIENT_SECRET');",
            '}'
        ) -join "`r`n"
        # Written only when it changes, so a build does not recompile for it.
        $current = if (Test-Path $clientsHeader) { Get-Content $clientsHeader -Raw } else { '' }
        if ($current -ne $header) { Set-Content $clientsHeader $header -NoNewline }
    }
    elseif (Test-Path $clientsHeader) {
        Remove-Item $clientsHeader
    }

    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $msbuild = & $vswhere -latest -prerelease -requires Microsoft.Component.MSBuild `
        -find 'MSBuild\**\Bin\amd64\MSBuild.exe' | Select-Object -First 1

    # MSVC 14.4x is the v143 toolset; the projects pick v145 on Visual
    # Studio 2026, so a pinned 14.4x (CI) names its toolset too.
    [string[]] $toolset = if ($env:VCToolsVersion -like '14.4*') { '-p:PlatformToolset=v143' } else { @() }
    & $msbuild (Join-Path $root 'Kabelpost.slnx') `
        -p:Configuration=$Configuration -p:Platform=$Platform -nologo -v:minimal -m @toolset
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    # The tests exercise the Core library, which is the same on every platform;
    # they can only run where the build's platform matches the machine's.
    if (-not $SkipTests -and $Platform -eq 'x64') {
        & (Join-Path $root "build\$Platform\$Configuration\Kabelpost.Tests.exe")
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }
}

$app = Join-Path $root "build\$Platform\$Configuration\Kabelpost"

# The files a release takes: the build folder, less the linker's by-products
# and the logs a run leaves beside the exe.
function Get-AppFiles {
    $skip = 'trace.txt', 'probe.txt'
    Get-ChildItem $app -Recurse -File |
        Where-Object { $_.Extension -notin '.pdb', '.lib', '.exp', '.ilk' } |
        Where-Object { -not ($_.DirectoryName -eq $app -and $_.Name -in $skip) }
}

if ($Zip) {
    $version = (Get-Item (Join-Path $app 'Kabelpost.exe')).VersionInfo.FileVersion
    $name = if ($Platform -eq 'ARM64') { "Kabelpost-zip-ARM64-$version.zip" } else { "Kabelpost-zip-$version.zip" }
    $outDir = Join-Path $root 'build\zip'
    New-Item -ItemType Directory -Force $outDir | Out-Null
    $zipPath = Join-Path $outDir $name
    Remove-Item $zipPath -ErrorAction SilentlyContinue

    Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
    $archive = [System.IO.Compression.ZipFile]::Open($zipPath, 'Create')
    try {
        Get-AppFiles | ForEach-Object {
            $entry = 'Kabelpost/' + $_.FullName.Substring($app.Length + 1).Replace('\', '/')
            [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
                $archive, $_.FullName, $entry, 'Optimal')
        }
    }
    finally { $archive.Dispose() }
}

if ($Installer) {
    # Inno Setup, pinned, installed portably into tools\ on first use: no admin,
    # nothing registered on the machine.
    $innoVersion = '7.1.0'
    $inno = Join-Path $root 'tools\InnoSetup'
    $iscc = Join-Path $inno 'ISCC.exe'
    if (-not (Test-Path $iscc) -or (Get-Item $iscc).VersionInfo.ProductVersion -notlike "$innoVersion*") {
        $setup = Join-Path $env:TEMP "innosetup-$innoVersion-x64.exe"
        Invoke-WebRequest ("https://github.com/jrsoftware/issrc/releases/download/is-$($innoVersion -replace '\.', '_')/" +
            "innosetup-$innoVersion-x64.exe") -OutFile $setup
        $process = Start-Process $setup -Wait -PassThru -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES',
            '/NORESTART', '/CURRENTUSER', '/PORTABLE=1', "/DIR=`"$inno`""
        Remove-Item $setup
        if ($process.ExitCode -ne 0) { throw "Inno Setup install failed ($($process.ExitCode))" }
    }

    & $iscc /Q "/DPlatform=$Platform" `
        "/DSourceDir=$app" `
        "/DOutputDir=$(Join-Path $root 'build\installer')" `
        (Join-Path $root 'installer\Kabelpost.iss')
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

if ($Store) {
    # The same files again, with the package manifest and its logos, packed as
    # an MSIX (see packaging\store\README.md). It is the very build the
    # installer takes: the app finds out when it runs that it is packaged.
    $version = (Get-Item (Join-Path $app 'Kabelpost.exe')).VersionInfo.FileVersion
    $name = if ($Platform -eq 'ARM64') { "Kabelpost-store-ARM64-$version.msix" } else { "Kabelpost-store-$version.msix" }
    $outDir = Join-Path $root 'build\store'
    $layout = Join-Path $outDir "layout\$Platform"
    Remove-Item $layout -Recurse -Force -ErrorAction SilentlyContinue
    New-Item -ItemType Directory -Force $layout | Out-Null

    Get-AppFiles | ForEach-Object {
        $target = Join-Path $layout $_.FullName.Substring($app.Length + 1)
        New-Item -ItemType Directory -Force (Split-Path $target) | Out-Null
        Copy-Item $_.FullName $target
    }
    Copy-Item (Join-Path $root 'packaging\store\Images') $layout -Recurse

    (Get-Content (Join-Path $root 'packaging\store\Package.appxmanifest') -Raw).
        Replace('$Version$', $version).Replace('$Architecture$', $Platform.ToLowerInvariant()) |
        Set-Content (Join-Path $layout 'AppxManifest.xml') -Encoding utf8 -NoNewline

    $makeappx = Get-ChildItem (Join-Path $root 'packages') -Recurse -Filter makeappx.exe |
        Where-Object { $_.Directory.Name -eq 'x64' } | Select-Object -First 1 -ExpandProperty FullName
    $output = & $makeappx pack /o /d $layout /p (Join-Path $outDir $name)
    if ($LASTEXITCODE -ne 0) { $output; exit $LASTEXITCODE }
}
