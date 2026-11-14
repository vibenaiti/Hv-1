# console-watch.ps1 — grava toda janela de console VISIVEL que aparecer (classe ConsoleWindowClass)
# Uso: powershell -File console-watch.ps1 <segundos> <arquivo-saida>
param([int]$Seconds = 10, [string]$Out = "C:\hv\hv2mcp\test\console-watch.log")
Add-Type @"
using System;
using System.Text;
using System.Runtime.InteropServices;
public class W {
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr p);
  [DllImport("user32.dll")] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  public delegate bool EnumProc(IntPtr h, IntPtr p);
}
"@
$seen = @{}
$end = (Get-Date).AddSeconds($Seconds)
$sb = New-Object System.Text.StringBuilder 256
while ((Get-Date) -lt $end) {
  $cb = [W+EnumProc]{
    param($h, $p)
    if ([W]::IsWindowVisible($h)) {
      [void]$sb.Clear()
      [void][W]::GetClassName($h, $sb, 256)
      if ($sb.ToString() -eq 'ConsoleWindowClass') {
        $pid2 = 0
        [void][W]::GetWindowThreadProcessId($h, [ref]$pid2)
        $key = "$h"
        if (-not $seen.ContainsKey($key)) {
          $seen[$key] = 1
          $name = try { (Get-Process -Id $pid2 -ErrorAction Stop).ProcessName } catch { '?' }
          "$((Get-Date).ToString('HH:mm:ss.fff')) hwnd=$key pid=$pid2 proc=$name" | Add-Content -Path $Out
        }
      }
    }
    return $true
  }
  [void][W]::EnumWindows($cb, [IntPtr]::Zero)
  Start-Sleep -Milliseconds 5
}
"FIM total_janelas=$($seen.Count)" | Add-Content -Path $Out