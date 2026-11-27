# HvLabProbe.ps1 - mede (1) abertura dos nomes de dispositivo do canal e (2) nivel de protecao (PPL) do pid
# Uso: powershell -NoProfile -File C:\hv\HvLabProbe.ps1 <pid>
param([int]$Pid20060 = 20060)

$cs = @"
using System;
using System.Runtime.InteropServices;
public class K32 {
  [DllImport("kernel32.dll", SetLastError=true, CharSet=CharSet.Unicode)]
  public static extern IntPtr CreateFileW(string name, uint access, uint share, IntPtr sa, uint disp, uint flags, IntPtr templ);
  [DllImport("kernel32.dll", SetLastError=true)]
  public static extern bool DeviceIoControl(IntPtr h, uint code, IntPtr inb, uint inl, IntPtr outb, uint outl, out uint ret, IntPtr ov);
  [DllImport("kernel32.dll", SetLastError=true)]
  public static extern bool CloseHandle(IntPtr h);
  [DllImport("ntdll.dll")]
  public static extern int NtQueryInformationProcess(IntPtr h, int cls, IntPtr buf, int len, out int ret);
}
public class Devs {
  public static string Try(string name) {
    IntPtr h = K32.CreateFileW(name, 0x80000000 | 0x40000000, 0, IntPtr.Zero, 3, 0, IntPtr.Zero);
    if (h == new IntPtr(-1)) { int e = Marshal.GetLastWin32Error(); return "OPEN_FAIL err=" + e; }
    string s = "OPEN_OK handle=0x" + h.ToInt64().ToString("X");
    K32.CloseHandle(h);
    return s;
  }
}
"@
Add-Type -TypeDefinition $cs -ErrorAction Stop

foreach ($d in @('\\.\MoVanguard','\\.\NUL','\\.\HvCoreCtl','\\.\HvCorePhaseC')) {
  "{0,-18} {1}" -f $d, [Devs]::Try($d)
}

# Protecao (PS_PROTECTION): NtQueryInformationProcess ProcessProtectionInformation = 0x3D
$ph = $null
try { $ph = [System.Diagnostics.Process]::GetProcessById($Pid20060).Handle } catch { $ph = $null }
if ($ph -eq $null -or $ph -eq [IntPtr]::Zero) {
  "pid $Pid20060 : nao foi possivel obter o handle (GetProcessById/Handle)"
} else {
  $buf = [Runtime.InteropServices.Marshal]::AllocHGlobal(64)
  $ret = 0
  $rc = [K32]::NtQueryInformationProcess($ph, 0x3D, $buf, 64, [ref]$ret)
  $type = [Runtime.InteropServices.Marshal]::ReadByte($buf, 0)
  $audit = [Runtime.InteropServices.Marshal]::ReadByte($buf, 1)
  "pid $Pid20060 protection: rc=0x{0:X8} returned={1} Type={2} Audit={3}" -f $rc, $ret, $type, $audit
  [Runtime.InteropServices.Marshal]::FreeHGlobal($buf)
}
