Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public class DsStatus {
  [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)]
  static extern IntPtr CreateFileW(string n, uint a, uint s, IntPtr sa, uint cd, uint f, IntPtr t);
  [DllImport("kernel32", SetLastError=true)]
  static extern bool DeviceIoControl(IntPtr h, uint c, byte[] ib, uint ibs, byte[] ob, uint obs, out uint r, IntPtr o);
  [DllImport("kernel32", SetLastError=true)] static extern bool CloseHandle(IntPtr h);
  const uint R=0x80000000,W=0x40000000,OPEN=3; static IntPtr INV=(IntPtr)(-1);
  const uint IOCTL_STATUS = 0x0022640C;
  [StructLayout(LayoutKind.Sequential, Pack=1)]
  public struct SPOOF_STATUS {
    public uint VirtualizedCpus;
    public byte SpoofEnabled;
    [MarshalAs(UnmanagedType.ByValArray, SizeConst=64)] public ulong[] ExitCounts;
    public ulong EptSwaps;
    public ulong TscReads;
    [MarshalAs(UnmanagedType.ByValArray, SizeConst=4)] public ulong[] PatchCount;
    public ulong NvmeArmFailures;
    public ulong AddDeviceCalls;
    public ulong AddDeviceOk;
    public ulong AddDeviceFail;
    public uint LastAddDeviceStatus;
    public uint LastProfileValidateFail;
    public uint ProfileStructSize;
  }
  public static int Query() {
    IntPtr h = CreateFileW("\\\\.\\DiskSpoofCtl", R|W, 0, IntPtr.Zero, OPEN, 0, IntPtr.Zero);
    if (h==INV) return Marshal.GetLastWin32Error();
    try {
      byte[] ob = new byte[Marshal.SizeOf(typeof(SPOOF_STATUS))];
      uint r;
      if (!DeviceIoControl(h, IOCTL_STATUS, null, 0, ob, (uint)ob.Length, out r, IntPtr.Zero))
        return Marshal.GetLastWin32Error();
      GCHandle g = GCHandle.Alloc(ob, GCHandleType.Pinned);
      SPOOF_STATUS s = (SPOOF_STATUS)Marshal.PtrToStructure(g.AddrOfPinnedObject(), typeof(SPOOF_STATUS));
      g.Free();
      Console.WriteLine("SpoofEnabled=" + s.SpoofEnabled);
      Console.WriteLine("AddDeviceCalls=" + s.AddDeviceCalls + " Ok=" + s.AddDeviceOk + " Fail=" + s.AddDeviceFail + " LastSt=" + s.LastAddDeviceStatus);
      Console.WriteLine("PatchCount Q=" + s.PatchCount[0] + " A=" + s.PatchCount[1] + " N=" + s.PatchCount[2] + " S=" + s.PatchCount[3]);
      Console.WriteLine("LastProfileValidateFail=" + s.LastProfileValidateFail + " ProfileStructSize=" + s.ProfileStructSize);
      return 0;
    } finally { CloseHandle(h); }
  }
}
'@
$gle = [DsStatus]::Query()
if ($gle -ne 0) { Write-Host "STATUS FAIL gle=$gle" }
