Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Text;
using System.Runtime.InteropServices;
public class T {
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] public static extern bool GetWindowDisplayAffinity(IntPtr h, out uint a);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
    [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowText(IntPtr h, System.Text.StringBuilder s, int n);
    public struct RECT { public int Left, Top, Right, Bottom; }
    public static IntPtr Find(string cls, uint pid) {
        IntPtr found = IntPtr.Zero;
        EnumWindows((h,l) => {
            var c = new StringBuilder(256); GetClassName(h, c, 256);
            if (c.ToString() != cls) return true;
            uint p; GetWindowThreadProcessId(h, out p);
            if (pid != 0 && p != pid) return true;
            found = h; return false;
        }, IntPtr.Zero);
        return found;
    }
}
"@
function Pixel([int]$x,[int]$y){
    $b=New-Object System.Drawing.Bitmap 1,1
    $g=[System.Drawing.Graphics]::FromImage($b)
    $g.CopyFromScreen($x,$y,0,0,(New-Object System.Drawing.Size 1,1))
    $c=$b.GetPixel(0,0); $g.Dispose(); $b.Dispose(); $c
}
$dir = Split-Path $PSScriptRoot -Parent
$exe="$dir\bin\NoMoreCapture2.exe"
$exe32="$dir\bin\NoMoreCapture2_32.exe"
$pass=0; $failn=0
function Check($name,$cond){ if($cond){ $script:pass++; "PASS  $name" } else { $script:failn++; "FAIL  $name" } }

# --- x64 demo ---
$p = Start-Process $exe -ArgumentList '--demo' -PassThru
$h=[IntPtr]::Zero; for($i=0;$i -lt 40;$i++){Start-Sleep -Milliseconds 250; $h=[T]::Find('NoMoreCapture2Demo',[uint32]$p.Id); if($h -ne [IntPtr]::Zero){break}}
Check "demo window created" ($h -ne [IntPtr]::Zero)
$r=New-Object T+RECT; [void][T]::GetWindowRect($h,[ref]$r)
$cx=[int](($r.Left+$r.Right)/2); $cy=[int](($r.Top+$r.Bottom)/2)
$a=0; [void][T]::GetWindowDisplayAffinity($h,[ref]$a)
Check "affinity starts at 0" ($a -eq 0)
Start-Sleep -Milliseconds 1200
$c=Pixel $cx $cy
Check "screen pixel is magenta before hide (R255 G0 B255)" ($c.R -eq 255 -and $c.G -eq 0 -and $c.B -eq 255)

& $exe --hide $p.Id | Out-Null
Start-Sleep -Milliseconds 900
[void][T]::GetWindowDisplayAffinity($h,[ref]$a)
Check "affinity becomes 0x11 after hide" ($a -eq 0x11)
Start-Sleep -Milliseconds 600
$c2=Pixel $cx $cy
Check "screen pixel no longer magenta after hide" (-not ($c2.R -eq 255 -and $c2.G -eq 0 -and $c2.B -eq 255))

& $exe --show $p.Id | Out-Null
Start-Sleep -Milliseconds 900
[void][T]::GetWindowDisplayAffinity($h,[ref]$a)
Check "affinity back to 0 after show" ($a -eq 0)
Stop-Process -Id $p.Id -Force -EA SilentlyContinue
Start-Sleep -Milliseconds 400

# --- 32-bit target handled by _32 helper ---
$p32 = Start-Process $exe32 -ArgumentList '--demo' -PassThru
$h32=[IntPtr]::Zero; for($i=0;$i -lt 40;$i++){Start-Sleep -Milliseconds 250; $h32=[T]::Find('NoMoreCapture2Demo',[uint32]$p32.Id); if($h32 -ne [IntPtr]::Zero){break}}
$out = (& $exe --hide $p32.Id) -join ' '
Start-Sleep -Milliseconds 600
[void][T]::GetWindowDisplayAffinity($h32,[ref]$a)
Check "32-bit target cloaked via helper (affinity 0x11)" ($a -eq 0x11)
$out | ForEach-Object { "      -> $_" }
& $exe --show $p32.Id | Out-Null
Stop-Process -Id $p32.Id -Force -EA SilentlyContinue
Start-Sleep -Milliseconds 400

# --- 32-bit tool hiding a 64-bit target (should delegate to the 64-bit exe) ---
$p64 = Start-Process $exe -ArgumentList '--demo' -PassThru
$h64=[IntPtr]::Zero; for($i=0;$i -lt 40;$i++){Start-Sleep -Milliseconds 250; $h64=[T]::Find('NoMoreCapture2Demo',[uint32]$p64.Id); if($h64 -ne [IntPtr]::Zero){break}}
$null = & $exe32 --hide $p64.Id
Start-Sleep -Milliseconds 600
[void][T]::GetWindowDisplayAffinity($h64,[ref]$a)
Check "32-bit tool cloaks 64-bit target (delegates to x64)" ($a -eq 0x11)
$null = & $exe32 --show $p64.Id
Stop-Process -Id $p64.Id -Force -EA SilentlyContinue
Start-Sleep -Milliseconds 400

# --- GUI self cloak ---
$g = Start-Process $exe -PassThru
$hg=[IntPtr]::Zero; for($i=0;$i -lt 40;$i++){Start-Sleep -Milliseconds 250; $hg=[T]::Find('NoMoreCapture2Class',[uint32]$g.Id); if($hg -ne [IntPtr]::Zero){break}}
Check "GUI window created" ($hg -ne [IntPtr]::Zero)
[void][T]::GetWindowDisplayAffinity($hg,[ref]$a)
Check "GUI self-cloaked (affinity 0x11)" ($a -eq 0x11)
$lst=[T]::GetDlgItem($hg,1001)
$stat=[T]::GetDlgItem($hg,1007)
$sb=New-Object System.Text.StringBuilder 512
[void][T]::GetWindowText($stat,$sb,512)
$txt=$sb.ToString()
Check "GUI list control + status text" ($lst -ne [IntPtr]::Zero -and $txt -match '共 [1-9]')
"      -> $txt"
Stop-Process -Id $g.Id -Force -EA SilentlyContinue

""
"RESULT: $pass passed, $failn failed"
