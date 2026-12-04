# Turns the crash lines in Kabelpost's trace into functions and source lines.
#
#   .\tools\symbolize.ps1                        # the trace beside the debug build
#   .\tools\symbolize.ps1 -Trace path\trace.old.txt -Exe path\Kabelpost.exe
#
# The trace's crash lines give each frame as module+offset (Native/Crash.cpp);
# Kabelpost.exe's are looked up in its PDB, which must be the one built with
# that exe. Other modules (Windows, the app SDK) are shown as they are.
param(
    [string] $Trace = "",
    [string] $Exe = "$PSScriptRoot\..\build\x64\Debug\Kabelpost\Kabelpost.exe"
)
$Exe = (Resolve-Path $Exe).Path
if (-not $Trace) {
    $dir = Split-Path $Exe
    $Trace = @("$dir\trace.txt", "$dir\trace.old.txt") | Where-Object { Test-Path $_ } |
        Where-Object { Select-String -Path $_ -Pattern "crash \(" -Quiet } | Select-Object -First 1
    if (-not $Trace) { "No crash in the trace."; return }
}

Add-Type @"
using System; using System.Runtime.InteropServices;
public static class KabelpostSymbols {
  [DllImport("dbghelp.dll", CharSet=CharSet.Unicode)] static extern bool SymInitializeW(IntPtr p, string path, bool invade);
  [DllImport("dbghelp.dll")] static extern uint SymSetOptions(uint o);
  [DllImport("dbghelp.dll", CharSet=CharSet.Unicode)] static extern ulong SymLoadModuleExW(IntPtr p, IntPtr f, string image, string module, ulong b, uint size, IntPtr data, uint flags);
  [DllImport("dbghelp.dll", CharSet=CharSet.Unicode)] static extern bool SymFromAddrW(IntPtr p, ulong a, out ulong disp, IntPtr info);
  [DllImport("dbghelp.dll", CharSet=CharSet.Unicode)] static extern bool SymGetLineFromAddrW64(IntPtr p, ulong a, out uint disp, ref Line line);
  [StructLayout(LayoutKind.Sequential)] struct Line { public uint Size; public IntPtr Key; public uint Number; public IntPtr File; public ulong Address; }
  static readonly IntPtr Process = new IntPtr(0x4b50);
  const ulong Base = 0x140000000;
  public static void Load(string exe) {
    SymSetOptions(0x2 | 0x10 | 0x200);
    SymInitializeW(Process, System.IO.Path.GetDirectoryName(exe), false);
    SymLoadModuleExW(Process, IntPtr.Zero, exe, null, Base, 0, IntPtr.Zero, 0);
  }
  public static string At(ulong offset) {
    int size = 88 + 2000;
    IntPtr info = Marshal.AllocHGlobal(size);
    try {
      for (int i = 0; i < size; i++) Marshal.WriteByte(info, i, 0);
      Marshal.WriteInt32(info, 0, 88); Marshal.WriteInt32(info, 80, 1000);
      ulong disp; string name = "?";
      if (SymFromAddrW(Process, Base + offset, out disp, info)) name = Marshal.PtrToStringUni(info + 84) + "+0x" + disp.ToString("x");
      Line line = new Line(); line.Size = (uint)Marshal.SizeOf(typeof(Line)); uint d;
      if (SymGetLineFromAddrW64(Process, Base + offset, out d, ref line))
        name += "  " + System.IO.Path.GetFileName(Marshal.PtrToStringUni(line.File)) + ":" + line.Number;
      return name;
    } finally { Marshal.FreeHGlobal(info); }
  }
}
"@
[KabelpostSymbols]::Load($Exe)
"From $Trace"
foreach ($line in Get-Content $Trace | Where-Object { $_ -match "crash \(" }) {
    if ($line -match "Kabelpost\.exe\+0x([0-9a-f]+)") {
        $line + "   " + [KabelpostSymbols]::At([Convert]::ToUInt64($Matches[1], 16))
    } else { $line }
}
