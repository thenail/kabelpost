# Takes the Store's screenshots in every language: Kabelpost on made-up mail
# (--demo, src\Kabelpost.Core\Demo.cpp), never anyone's real mail.
#
#   .\tools\store-screenshots.ps1                     all 19 languages, light and dark
#   .\tools\store-screenshots.ps1 -Languages sv,de    some of them
#
# For each language and theme it starts the Release build on a fresh demo
# folder - its own host, beside a Kabelpost already running - sizes the
# window, brings it to the front for a moment and copies what is on screen
# there to packaging\store\Screenshots\<language>\inbox-<theme>.png, then
# tells that host to quit. Nothing is clicked or typed. The screen is busy for
# about ten seconds a picture: leave the mouse out of the middle of it.
param(
    [string[]] $Languages = @('en-US', 'sv', 'da', 'nb', 'fi', 'de', 'fr', 'es', 'it', 'nl', 'pl', 'pt-BR', 'pt-PT',
                              'tr', 'ru', 'ja', 'ko', 'zh-Hans', 'zh-Hant'),
    [string[]] $Themes = @('light', 'dark'),
    # The size of the picture, in pixels: 16:9, within the Store's 3840x2160.
    [int] $Width = 2400,
    [int] $Height = 1350,
    # How long the mail is given to be drawn, after the window shows.
    [int] $SettleSeconds = 6
)
$ErrorActionPreference = 'Stop'

$root = Split-Path $PSScriptRoot -Parent
$exe = Join-Path $root 'build\x64\Release\Kabelpost\Kabelpost.exe'
if (-not (Test-Path $exe)) { throw "Build Release first: $exe" }
$out = Join-Path $root 'packaging\store\Screenshots'
$work = Join-Path $root 'build\store\demo'

Add-Type -AssemblyName System.Drawing
Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public static class Shots
{
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [StructLayout(LayoutKind.Sequential)] struct CDS { public IntPtr dwData; public int cbData; public IntPtr lpData; }
    delegate bool EnumProc(IntPtr hwnd, IntPtr lParam);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc proc, IntPtr lParam);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr hwnd);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr hwnd, StringBuilder name, int max);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string cls, string title);
    [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr hwnd, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr hwnd, out RECT rect);
    [DllImport("user32.dll")] static extern bool SetProcessDpiAwarenessContext(IntPtr value);
    [DllImport("user32.dll")] static extern IntPtr SendMessageTimeout(IntPtr h, uint m, IntPtr w, ref CDS l, uint f, uint t, out IntPtr r);
    [DllImport("dwmapi.dll")] static extern int DwmGetWindowAttribute(IntPtr hwnd, int attr, out RECT rect, int size);
    [DllImport("dwmapi.dll")] static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int value, int size);

    public static void PerMonitorAware() { SetProcessDpiAwarenessContext(new IntPtr(-4)); }

    // The main window of a process started by the host: a WinUI window.
    public static IntPtr WindowOf(HashSet<uint> pids)
    {
        IntPtr found = IntPtr.Zero;
        EnumWindows((h, l) =>
        {
            uint pid; GetWindowThreadProcessId(h, out pid);
            if (!pids.Contains(pid) || !IsWindowVisible(h)) return true;
            var name = new StringBuilder(256); GetClassName(h, name, 256);
            if (name.ToString() == "WinUIDesktopWin32WindowClass") { found = h; return false; }
            return true;
        }, IntPtr.Zero);
        return found;
    }

    public static RECT Frame(IntPtr hwnd)
    {
        RECT r; DwmGetWindowAttribute(hwnd, 9 /* DWMWA_EXTENDED_FRAME_BOUNDS */, out r, Marshal.SizeOf(typeof(RECT)));
        return r;
    }

    // On top, at x,y, its visible frame width by height - the window rect
    // has invisible borders around that - and square: no desktop in the
    // corners of the picture.
    public static void Place(IntPtr hwnd, int x, int y, int width, int height)
    {
        int square = 1; // DWMWCP_DONOTROUND
        DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, ref square, 4);
        IntPtr top = new IntPtr(-1);
        SetWindowPos(hwnd, top, x, y, width, height, 0x0040 /* SHOWWINDOW */);
        RECT w; GetWindowRect(hwnd, out w);
        RECT f = Frame(hwnd);
        int left = f.Left - w.Left, right = w.Right - f.Right, upper = f.Top - w.Top, lower = w.Bottom - f.Bottom;
        SetWindowPos(hwnd, top, x - left, y - upper, width + left + right, height + upper + lower, 0x0040);
    }

    public static void NotOnTop(IntPtr hwnd) { SetWindowPos(hwnd, new IntPtr(-2), 0, 0, 0, 0, 0x0001 | 0x0002 | 0x0010); }

    // Asks the demo's host - not the user's - to quit, as the tray menu does.
    public static bool Quit(uint hostPid)
    {
        IntPtr h = IntPtr.Zero;
        while ((h = FindWindowEx(new IntPtr(-3), h, "Kabelpost.Host", null)) != IntPtr.Zero)
        {
            uint pid; GetWindowThreadProcessId(h, out pid);
            if (pid != hostPid) continue;
            byte[] b = Encoding.UTF8.GetBytes("{\"type\":\"quit\"}");
            IntPtr p = Marshal.AllocHGlobal(b.Length); Marshal.Copy(b, 0, p, b.Length);
            var c = new CDS { dwData = new IntPtr(0x4B504C4B), cbData = b.Length, lpData = p };
            IntPtr r; SendMessageTimeout(h, 0x4A, IntPtr.Zero, ref c, 2, 5000, out r);
            Marshal.FreeHGlobal(p);
            return true;
        }
        return false;
    }
}
'@
[Shots]::PerMonitorAware()

function Get-Children([int] $parent) {
    $set = [System.Collections.Generic.HashSet[uint32]]::new()
    Get-CimInstance Win32_Process -Filter "ParentProcessId = $parent" | ForEach-Object { [void]$set.Add([uint32]$_.ProcessId) }
    return , $set
}

Add-Type -AssemblyName System.Windows.Forms
$screen = [System.Windows.Forms.Screen]::PrimaryScreen.WorkingArea
if ($screen.Width -lt $Width -or $screen.Height -lt $Height) { throw "The screen is smaller than ${Width}x$Height" }
$x = $screen.Left + [int](($screen.Width - $Width) / 2)
$y = $screen.Top + [int](($screen.Height - $Height) / 2)

foreach ($language in $Languages) {
    $folder = Join-Path $out $language.ToLowerInvariant()
    New-Item -ItemType Directory -Force $folder | Out-Null
    foreach ($theme in $Themes) {
        $data = Join-Path $work "$language-$theme"
        if (Test-Path $data) { Remove-Item -Recurse -Force $data }
        $host_ = Start-Process $exe -ArgumentList "--demo=`"$data`"", "--lang=$language", "--theme=$theme" -PassThru
        try {
            $window = [IntPtr]::Zero
            $deadline = (Get-Date).AddSeconds(30)
            while ($window -eq [IntPtr]::Zero -and (Get-Date) -lt $deadline) {
                Start-Sleep -Milliseconds 300
                $window = [Shots]::WindowOf((Get-Children $host_.Id))
            }
            if ($window -eq [IntPtr]::Zero) { throw "no window for $language $theme" }
            # The frame's top edge lets what is behind the window show
            # through: the window is that much taller, and the picture starts
            # below it.
            $edge = 2
            [Shots]::Place($window, $x, $y - $edge, $Width, $Height + $edge)
            Start-Sleep -Seconds $SettleSeconds
            [Shots]::Place($window, $x, $y - $edge, $Width, $Height + $edge)
            Start-Sleep -Milliseconds 700
            $f = [Shots]::Frame($window)
            $f.Top += $edge
            $bitmap = New-Object System.Drawing.Bitmap ($f.Right - $f.Left), ($f.Bottom - $f.Top)
            $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
            $graphics.CopyFromScreen($f.Left, $f.Top, 0, 0, $bitmap.Size)
            $graphics.Dispose()
            $file = Join-Path $folder "inbox-$theme.png"
            $bitmap.Save($file, [System.Drawing.Imaging.ImageFormat]::Png)
            $bitmap.Dispose()
            [Shots]::NotOnTop($window)
            Write-Host "$language $theme -> $file ($($f.Right - $f.Left)x$($f.Bottom - $f.Top))"
        }
        finally {
            if (-not [Shots]::Quit([uint32]$host_.Id)) { Write-Warning "no host to quit for $language $theme" }
            if (-not $host_.WaitForExit(20000)) { Stop-Process -Id $host_.Id -Force }
            Start-Sleep -Milliseconds 500
            Remove-Item -Recurse -Force $data -ErrorAction SilentlyContinue
        }
    }
}
