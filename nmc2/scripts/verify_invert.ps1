Add-Type @"
using System; using System.Text; using System.Runtime.InteropServices;
public class T3 {
  public delegate bool EP(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EP cb, IntPtr l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] public static extern bool GetWindowDisplayAffinity(IntPtr h, out uint a);
  [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
  [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint f);
  public static IntPtr Find(string cls, uint pid) {
    IntPtr f = IntPtr.Zero;
    EnumWindows((h,l) => { var c=new StringBuilder(256); GetClassName(h,c,256);
      if (c.ToString()!=cls) return true; uint p; GetWindowThreadProcessId(h,out p);
      if (pid!=0 && p!=pid) return true; f=h; return false; }, IntPtr.Zero);
    return f;
  }
}
"@
$dir = Split-Path $PSScriptRoot -Parent
$pass=0; $fail=0
function Check($n,$c){ if($c){$script:pass++; "PASS  $n"} else {$script:fail++; "FAIL  $n"} }

$psi = New-Object System.Diagnostics.ProcessStartInfo
$psi.FileName = "$dir\bin\NoMoreCapture2.exe"
$psi.UseShellExecute = $false
$psi.EnvironmentVariables['NMC2_NOCLOAK'] = '1'
$app = [System.Diagnostics.Process]::Start($psi)
$demo = Start-Process "$dir\bin\NoMoreCapture2.exe" -ArgumentList '--demo' -PassThru
$hd=[IntPtr]::Zero
for($i=0;$i -lt 40;$i++){ Start-Sleep -Milliseconds 250; $hd=[T3]::Find('NoMoreCapture2Demo',[uint32]$demo.Id); if($hd -ne [IntPtr]::Zero){break} }
$hg=[IntPtr]::Zero
for($i=0;$i -lt 40;$i++){ Start-Sleep -Milliseconds 250; $hg=[T3]::Find('NoMoreCapture2Class',[uint32]$app.Id); if($hg -ne [IntPtr]::Zero){break} }
Check "demo + GUI windows up" ($hd -ne [IntPtr]::Zero -and $hg -ne [IntPtr]::Zero)

$a=0; [void][T3]::GetWindowDisplayAffinity($hd,[ref]$a)
Check "demo starts visible (0x0)" ($a -eq 0)

$list = [T3]::GetDlgItem($hg, 1001)
[void][T3]::SendMessage($hg, 0x0111, [IntPtr]1002, [IntPtr]::Zero)   # IDC_REFRESH
Start-Sleep -Milliseconds 400

$chk = [T3]::GetDlgItem($hg, 1008)
[void][T3]::SendMessage($chk, 0x00F5, [IntPtr]::Zero, [IntPtr]::Zero)  # BM_CLICK -> 进入反转模式
Start-Sleep -Milliseconds 1200
[void][T3]::GetWindowDisplayAffinity($hd,[ref]$a)
Check "invert mode auto-hides the demo window (0x11)" ($a -eq 0x11)

# 双击列表行，找到 demo 那一行并让它可见
$restored = $false
for ($row = 0; $row -lt 12 -and -not $restored; $row++) {
  $y = $row * 71 + 31
  [void][T3]::PostMessage($list, 0x0203, [IntPtr]1, [IntPtr]([int](200 -bor ($y -shl 16))))
  Start-Sleep -Milliseconds 900
  [void][T3]::GetWindowDisplayAffinity($hd,[ref]$a)
  if ($a -eq 0) { $restored = $true; "      -> exempted at row $row" }
}
Check "double-click makes one process visible again" $restored

[void][T3]::SendMessage($chk, 0x00F5, [IntPtr]::Zero, [IntPtr]::Zero)  # 关闭反转模式
Start-Sleep -Milliseconds 1000
[void][T3]::GetWindowDisplayAffinity($hd,[ref]$a)
Check "leaving invert mode restores everything (0x0)" ($a -eq 0)

Stop-Process -Id $demo.Id -Force -EA SilentlyContinue
Stop-Process -Id $app.Id -Force -EA SilentlyContinue
""
"RESULT: $pass passed, $fail failed"
