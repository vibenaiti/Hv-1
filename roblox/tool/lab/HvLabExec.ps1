# HvLabExec.ps1 - assistencia user-mode para o D1: aloca/executa na VM do cliente
# modos: alloc | thread | read | alive
param(
  [string]$Mode = "alloc",
  [int]$ProcId = 20060,
  [string]$Addr = "0",
  [int]$Size = 0x1000,
  [int]$Protect = 0x40
)

$cs = @"
using System;
using System.Runtime.InteropServices;
public class N {
  [DllImport("kernel32.dll", SetLastError=true)] public static extern IntPtr OpenProcess(uint acc, bool inh, int pid);
  [DllImport("kernel32.dll", SetLastError=true)] public static extern bool CloseHandle(IntPtr h);
  [DllImport("kernel32.dll", SetLastError=true)] public static extern IntPtr VirtualAllocEx(IntPtr h, IntPtr addr, IntPtr sz, uint type, uint prot);
  [DllImport("ntdll.dll")] public static extern int NtAllocateVirtualMemory(IntPtr h, ref IntPtr baseAddr, IntPtr zeroBits, ref IntPtr regionSize, uint allocType, uint prot);
  [DllImport("kernel32.dll", SetLastError=true)] public static extern IntPtr CreateRemoteThread(IntPtr h, IntPtr sa, IntPtr stack, IntPtr start, IntPtr param, uint flags, out uint tid);
  [DllImport("kernel32.dll", SetLastError=true)] public static extern uint WaitForSingleObject(IntPtr h, uint ms);
  [DllImport("kernel32.dll", SetLastError=true)] public static extern bool GetExitCodeThread(IntPtr h, out uint code);
  [DllImport("kernel32.dll", SetLastError=true)] public static extern bool ReadProcessMemory(IntPtr h, IntPtr addr, byte[] buf, IntPtr sz, out IntPtr read);
  [DllImport("kernel32.dll")] public static extern int GetLastError();
}
"@
Add-Type -TypeDefinition $cs -ErrorAction Stop

if ($Mode -eq "alive") {
  $p = Get-Process -Id $ProcId -ErrorAction SilentlyContinue
  if ($p) { "ALIVE pid={0} nome={1} threads={2} ws={3:N0}" -f $ProcId, $p.ProcessName, $p.Threads.Count, $p.WorkingSet64 }
  else { "DEAD pid={0}" -f $ProcId }
  exit 0
}

$h = [IntPtr]::Zero
foreach ($a in @([uint32]0x1F0FFF, [uint32]0x1F03FF, [uint32](0x0002 -bor 0x0008 -bor 0x0010 -bor 0x0020 -bor 0x0400))) {
  $t = [N]::OpenProcess($a, $false, $ProcId)
  if ($t -ne [IntPtr]::Zero) { $h = $t; "OpenProcess acc=0x{0:X} handle=0x{1:X}" -f $a, $h.ToInt64(); break }
  "OpenProcess acc=0x{0:X} FAIL err={1}" -f $a, [N]::GetLastError()
}
if ($h -eq [IntPtr]::Zero) { "FATAL: sem handle para pid $ProcId"; exit 1 }
$va = [IntPtr]::new([int64]$Addr)

switch ($Mode) {
  "alloc" {
    $sz = [IntPtr]::new([int64]$Size)
    $p1 = [N]::VirtualAllocEx($h, $va, $sz, 0x3000, [uint32]$Protect)
    "VirtualAllocEx  rc=0x{0:X} err={1}" -f $p1.ToInt64(), [N]::GetLastError()
    $base = [IntPtr]::Zero; $rs = [IntPtr]::new([int64]$Size)
    $rc = [N]::NtAllocateVirtualMemory($h, [ref]$base, [IntPtr]::Zero, [ref]$rs, 0x3000, [uint32]$Protect)
    "NtAllocateVirtualMemory rc=0x{0:X8} base=0x{1:X} size=0x{2:X}" -f $rc, $base.ToInt64(), $rs.ToInt64()
    if ($p1 -ne [IntPtr]::Zero) { "BASE=0x{0:X}" -f $p1.ToInt64() } elseif ($base -ne [IntPtr]::Zero) { "BASE=0x{0:X}" -f $base.ToInt64() }
  }
  "thread" {
    $tid = 0
    $t = [N]::CreateRemoteThread($h, [IntPtr]::Zero, [IntPtr]::Zero, $va, [IntPtr]::Zero, 0, [ref]$tid)
    if ($t -eq [IntPtr]::Zero) {
      "CreateRemoteThread FAIL err={0} (0x{0:X8})" -f [N]::GetLastError()
    } else {
      "CreateRemoteThread OK tid={0} handle=0x{1:X}" -f $tid, $t.ToInt64()
      $w = [N]::WaitForSingleObject($t, 5000)
      $code = 0
      [void][N]::GetExitCodeThread($t, [ref]$code)
      "wait={0} exitCode=0x{1:X8} ({1})" -f $w, $code
      [void][N]::CloseHandle($t)
    }
  }
  "read" {
    $buf = New-Object byte[] $Size
    $rd = [IntPtr]::Zero
    $ok = [N]::ReadProcessMemory($h, $va, $buf, [IntPtr]::new([int64]$Size), [ref]$rd)
    "ReadProcessMemory ok={0} read={1} err={2}" -f $ok, $rd.ToInt64(), [N]::GetLastError()
    "bytes: " + (($buf | ForEach-Object { $_.ToString("X2") }) -join " ")
  }
  "alive" {
    $p = Get-Process -Id $ProcId -ErrorAction SilentlyContinue
    if ($p) { "pid {0} VIVO nome={1} threads={2} ws={3:N0}" -f $ProcId, $p.ProcessName, $p.Threads.Count, $p.WorkingSet64 } else { "pid {0} MORTO" -f $ProcId }
  }
}
[void][N]::CloseHandle($h)
