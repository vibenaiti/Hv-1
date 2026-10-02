param([ValidateRange(1,1000000)][int]$Iterations=1000, [switch]$DefineOnly)
$ErrorActionPreference='Stop'
$ProgressPreference='SilentlyContinue'
Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Threading.Tasks;
using Microsoft.Win32.SafeHandles;
public static class NsControlProbe {
    static SafeFileHandle Held;
    const uint Ping = (0x22u << 16) | (0x921u << 2);
    const uint Magic = 0xCAFEBABE;
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    static extern SafeFileHandle CreateFile(string name, uint access, uint share, IntPtr sa, uint disposition, uint flags, IntPtr template);
    [DllImport("kernel32.dll", SetLastError=true)]
    static extern bool DeviceIoControl(SafeFileHandle h, uint code, byte[] input, uint inputLength, byte[] output, uint outputLength, out uint returned, IntPtr ov);
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    static extern uint QueryDosDevice(string name, [Out] char[] target, uint max);
    static void Check(bool ok, string message) { if (!ok) throw new Exception(message); }
    static SafeFileHandle Open() {
        var h=CreateFile(@"\\.\NetSpoof",0xC0000000,3,IntPtr.Zero,3,0,IntPtr.Zero);
        if (h.IsInvalid) { int e=Marshal.GetLastWin32Error(); h.Dispose(); throw new Win32Exception(e,"CreateFile NetSpoof failed"); }
        return h;
    }
    static void Valid(SafeFileHandle h) {
        byte[] output=new byte[4]; uint count;
        bool ok=DeviceIoControl(h,Ping,null,0,output,4,out count,IntPtr.Zero);
        int error=Marshal.GetLastWin32Error();
        Check(ok && count==4 && BitConverter.ToUInt32(output,0)==Magic,
              "PING failed: ok="+ok+" error="+error+" returned="+count);
    }
    static void Reject(SafeFileHandle h,uint code,byte[] input,uint outputLength,int expected) {
        uint returned; byte[] output=new byte[16];
        for(int i=0;i<output.Length;i++) output[i]=0xA5;
        bool ok=DeviceIoControl(h,code,input,input==null?0u:(uint)input.Length,output,outputLength,out returned,IntPtr.Zero);
        int error=Marshal.GetLastWin32Error();
        Check(!ok && error==expected && returned==0,
              "Invalid-buffer/IOCTL test failed: ok="+ok+" error="+error+" expected="+expected+" returned="+returned);
        foreach(byte value in output) Check(value==0xA5,"Output changed on rejected request");
    }
    public static void BeginHold() { Held=Open(); Valid(Held); }
    public static void HeldPing() { Valid(Held); }
    public static void EndHold() { if(Held!=null) Held.Dispose(); Held=null; }
    public static uint[] Status() {
        using(var h=Open()) {
            byte[] data=new byte[32]; uint written;
            uint code=(0x22u<<16)|(1u<<14)|(0x922u<<2);
            Check(DeviceIoControl(h,code,null,0,data,32,out written,IntPtr.Zero) && written==32,"Status IOCTL failed");
            uint[] result=new uint[8]; Buffer.BlockCopy(data,0,result,0,32);
            Check(result[0]==32 && result[1]==1,"Status ABI mismatch");
            for(int i=5;i<8;i++) Check(result[i]==0,"Reserved field leaked data");
            return result;
        }
    }
    public static void Run(int iterations) {
        char[] target=new char[1024];
        uint n=QueryDosDevice("NetSpoof",target,(uint)target.Length);
        if(n==0) throw new Win32Exception(Marshal.GetLastWin32Error(),"QueryDosDevice NetSpoof failed");
        string path=new string(target).Split('\0')[0];
        Check(path==@"\Device\NetSpoof","Unexpected target: "+path);
        using(var h=Open()) {
            Valid(h);
            for(uint size=0;size<4;size++) Reject(h,Ping,null,size,122);
            Reject(h,Ping,new byte[]{1},4,87);
            Reject(h,(0x22u<<16)|(0x9FFu<<2),null,4,1);
            Reject(h,Ping|3u,null,4,1); // METHOD_NEITHER must never reach buffered handler
            byte[] large=new byte[16]; for(int i=0;i<large.Length;i++) large[i]=0xA5;
            uint written;
            Check(DeviceIoControl(h,Ping,null,0,large,16,out written,IntPtr.Zero) && written==4,"Oversized output failed");
            Check(BitConverter.ToUInt32(large,0)==Magic,"Bad oversized magic");
            for(int i=4;i<large.Length;i++) Check(large[i]==0xA5,"Wrote beyond response");
        }
        var state=Status();
        Console.WriteLine("STATUS version={0} attached={1} attaches={2} detaches={3}",state[1],state[2],state[3],state[4]);
        Parallel.For(0,8,worker=> { using(var h=Open()) { for(int i=0;i<iterations;i++) Valid(h); } });
        Console.WriteLine("PASS target={0} magic=0x{1:X8} bytes=4 negative=7 workers=8 pings={2}",path,Magic,8L*iterations);
    }
}
'@
if(-not $DefineOnly) { [NsControlProbe]::Run($Iterations) }
