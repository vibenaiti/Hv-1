param(
    [Parameter(Mandatory=$true)][string]$DiskSerial,
    [switch]$Enable
)
<#
Carrega perfil no CDO DiskSpoofCtl e opcionalmente habilita spoofing.
#>
$code = @'
using System;
using System.Runtime.InteropServices;

public class DsProfileLoader {
    [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)]
    static extern IntPtr CreateFileW(string lpFileName, uint dwDesiredAccess, uint dwShareMode, IntPtr lpSecurityAttributes, uint dwCreationDisposition, uint dwFlagsAndAttributes, IntPtr hTemplateFile);
    [DllImport("kernel32", SetLastError=true)]
    static extern bool DeviceIoControl(IntPtr hDevice, uint dwIoControlCode, byte[] lpInBuffer, uint nInBufferSize, byte[] lpOutBuffer, uint nOutBufferSize, out uint lpBytesReturned, IntPtr lpOverlapped);
    [DllImport("kernel32", SetLastError=true)] static extern bool CloseHandle(IntPtr h);

    const uint R=0x80000000,W=0x40000000,OPEN=3;
    static IntPtr INV = (IntPtr)(-1);
    const uint IOCTL_LOAD = 0x0022A400; // CTL_CODE(0x22,0x900,BUFFERED,WRITE)
    const uint IOCTL_ENABLE = 0x0022A404;

    [StructLayout(LayoutKind.Sequential, Pack=1)]
    struct HW_PROFILE {
        public uint Magic;
        public uint Version;
        public uint Size;
        public uint Checksum;
        public uint Flags;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst=16)] public byte[] SystemUuid;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst=64)] public byte[] BaseboardSerial;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst=64)] public byte[] ChassisSerial;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst=64)] public byte[] BiosVersion;
        public long TscOffset;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst=6)] public byte[] MacAddress;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst=32)] public byte[] DiskSerial;
        public uint PciOverrideCount;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst=16*8)] public byte[] PciOverrides;
        public uint MsrOverrideCount;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst=16*20)] public byte[] MsrOverrides;
    }

    static uint Crc32(byte[] data, int offset, int len) {
        uint[] table = new uint[256];
        for (uint i=0;i<256;i++) { uint c=i; for (int j=0;j<8;j++) c=(c&1)!=0 ? 0xEDB88320^(c>>1) : c>>1; table[i]=c; }
        uint crc=0xFFFFFFFF;
        for (int i=offset;i<offset+len;i++) crc = table[(crc^data[i])&0xFF] ^ (crc>>8);
        return ~crc;
    }

    static byte[] StructToBytes(object s) {
        int size = Marshal.SizeOf(s);
        byte[] arr = new byte[size];
        IntPtr ptr = Marshal.AllocHGlobal(size);
        Marshal.StructureToPtr(s, ptr, false);
        Marshal.Copy(ptr, arr, 0, size);
        Marshal.FreeHGlobal(ptr);
        return arr;
    }

    public static int Load(string serial, bool enable) {
        IntPtr h = CreateFileW("\\\\.\\DiskSpoofCtl", R|W, 0, IntPtr.Zero, OPEN, 0, IntPtr.Zero);
        if (h==INV) return Marshal.GetLastWin32Error();
        try {
            var ascii = System.Text.Encoding.ASCII;
            HW_PROFILE p = new HW_PROFILE();
            p.Magic = 0x46505348; // 'FPSH'
            p.Version = 1;
            p.Size = (uint)Marshal.SizeOf(typeof(HW_PROFILE));
            p.Flags = 0;
            p.SystemUuid = new byte[16];
            p.BaseboardSerial = new byte[64];
            p.ChassisSerial = new byte[64];
            p.BiosVersion = new byte[64];
            p.TscOffset = 0;
            p.MacAddress = new byte[6];
            byte[] sbuf = ascii.GetBytes(serial);
            p.DiskSerial = new byte[32];
            Buffer.BlockCopy(sbuf, 0, p.DiskSerial, 0, Math.Min(sbuf.Length, 32));
            p.PciOverrideCount = 0;
            p.PciOverrides = new byte[16*8];
            p.MsrOverrideCount = 0;
            p.MsrOverrides = new byte[16*24];
            byte[] raw = StructToBytes(p);
            // checksum over bytes after checksum field (offset 16)
            uint crc = Crc32(raw, 16, raw.Length-16);
            BitConverter.GetBytes(crc).CopyTo(raw, 12); // checksum at offset 12
            uint returned;
            if (!DeviceIoControl(h, IOCTL_LOAD, raw, (uint)raw.Length, null, 0, out returned, IntPtr.Zero))
                return Marshal.GetLastWin32Error();
            if (enable) {
                if (!DeviceIoControl(h, IOCTL_ENABLE, new byte[1], 1, null, 0, out returned, IntPtr.Zero))
                    return Marshal.GetLastWin32Error();
            }
            return 0;
        } finally { CloseHandle(h); }
    }
}
'@
Add-Type -TypeDefinition $code
$gle = [DsProfileLoader]::Load($DiskSerial, $Enable)
if ($gle -eq 0) { Write-Host "Profile loaded (serial='$DiskSerial', enable=$Enable)" } else { Write-Host "FAIL gle=$gle" }
