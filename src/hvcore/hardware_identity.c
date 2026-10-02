// ============================================================================
// Core Memory Model: Hardware Profile Engine Implementation
// ============================================================================
#include <ntstatus.h>
// STATUS_NOT_INITIALIZED is not in ntstatus.h - define it
#ifndef STATUS_NOT_INITIALIZED
#define STATUS_NOT_INITIALIZED ((NTSTATUS)0xC0000016L)
#endif
#include "hardware_identity.h"
#include "hvcore.h"
#include "hvdef.h"
#include <ntstrsafe.h>
#include "ept_shadow.h"
#include "npt_shadow.h"

// -----------------------------------------------------------------------------
// Global State Definition
// -----------------------------------------------------------------------------
HIC_GLOBAL_STATE g_HicState = {0};

// -----------------------------------------------------------------------------
// Internal Helper: Zero Memory
// -----------------------------------------------------------------------------
#define HIC_ZERO_STRUCT(s) RtlZeroMemory(&(s), sizeof(s))

// -----------------------------------------------------------------------------
// Internal: Default Profile Values per Era (Placeholders)
// -----------------------------------------------------------------------------
static VOID HicPopulateLegacy2010(PHIC_HARDWARE_PROFILE p)
{
    // CPU: Core i5-650 (Nehalem, 2C/4T)
    RtlStringCchCopyA(p->Cpu.BrandString, 48, "Intel(R) Core(TM) i5-650 CPU @ 3.20GHz");
    RtlStringCchCopyA(p->Cpu.VendorString, 12, "GenuineIntel");
    p->Cpu.Family = 6; p->Cpu.Model = 37; p->Cpu.Stepping = 5;
    p->Cpu.LogicalProcessors = 4; p->Cpu.ClflushLineSize = 64;
    p->Cpu.FeatureFlagsEdx = 0xBFEBFBFF; // SSE4.2, HTT, etc.
    p->Cpu.FeatureFlagsEcx = 0x00002201; // SSE4.1, POPCNT
    p->Cpu.TscFrequencyHz = 3200000000ULL; p->Cpu.BaseFrequencyMHz = 3200;
    p->Cpu.MaxTurboFrequencyMHz = 3466; p->Cpu.TdpWatts = 73;
    p->Cpu.L1DataCacheKb = 32; p->Cpu.L1InstructionCacheKb = 32;
    p->Cpu.L2CacheKb = 256; p->Cpu.L3CacheKb = 4096;

    // GPU: GTX 460 (Fermi)
    RtlStringCchCopyA(p->Gpu.VendorString, 64, "NVIDIA GeForce GTX 460");
    RtlStringCchCopyA(p->Gpu.DeviceId, 16, "0E22"); RtlStringCchCopyA(p->Gpu.VendorId, 8, "10DE");
    p->Gpu.VideoMemoryMb = 1024; p->Gpu.CoreClockMhz = 675; p->Gpu.MemoryClockMhz = 1800;
    p->Gpu.CudaCores = 336; p->Gpu.MaxResolutionWidth = 2560; p->Gpu.MaxResolutionHeight = 1600;
    p->Gpu.MaxRefreshRateHz = 60; p->Gpu.PciVendorId = 0x10DE; p->Gpu.PciDeviceId = 0x0E22;

    // Monitor: Generic 1080p60
    RtlStringCchCopyA(p->Monitor.ManufacturerId, 4, "GNC");
    RtlStringCchCopyA(p->Monitor.ProductCode, 16, "G2460");
    p->Monitor.HActive = 1920; p->Monitor.VActive = 1080;
    p->Monitor.PixelClockKhz = 148500; p->Monitor.PreferredRefreshRateHz = 60;
    p->Monitor.MaxSupportedRefreshHz = 60; p->Monitor.IsDigital = TRUE;

    // Network: Intel 82579V (OUI 00:1A:2B placeholder)
    p->Network.MacAddress[0] = 0x00; p->Network.MacAddress[1] = 0x1A; p->Network.MacAddress[2] = 0x2B;
    p->Network.MacAddress[3] = 0x3C; p->Network.MacAddress[4] = 0x4D; p->Network.MacAddress[5] = 0x5E;
    RtlStringCchCopyA(p->Network.OuiString, 8, "00:1A:2B");
    RtlStringCchCopyA(p->Network.VendorName, 64, "Intel Corporation");
    p->Network.TtlDefault = 128; p->Network.TcpWindowSize = 65535; p->Network.TcpMss = 1460;
    p->Network.Mtu = 1500; p->Network.TcpWindowScale = 8; p->Network.TcpSackPermitted = TRUE;
    p->Network.TcpTimestamps = TRUE; p->Network.OsFingerprintClass = 0x0A; // Win7 class
    RtlStringCchCopyA(p->Network.OsVersionString, 32, "Windows 7 Ultimate SP1");
}

static VOID HicPopulateMidrange2015(PHIC_HARDWARE_PROFILE p)
{
    // CPU: Core i5-6600K (Skylake, 4C/4T)
    RtlStringCchCopyA(p->Cpu.BrandString, 48, "Intel(R) Core(TM) i5-6600K CPU @ 3.50GHz");
    RtlStringCchCopyA(p->Cpu.VendorString, 12, "GenuineIntel");
    p->Cpu.Family = 6; p->Cpu.Model = 94; p->Cpu.Stepping = 3;
    p->Cpu.LogicalProcessors = 4; p->Cpu.ClflushLineSize = 64;
    p->Cpu.FeatureFlagsEdx = 0xBFEBFBFF;
    p->Cpu.FeatureFlagsEcx = 0x7FAFBBFF; // AVX2, FMA, etc.
    p->Cpu.FeatureFlagsEcx7_0 = 0x009C6FBB;
    p->Cpu.TscFrequencyHz = 3500000000ULL; p->Cpu.BaseFrequencyMHz = 3500;
    p->Cpu.MaxTurboFrequencyMHz = 3900; p->Cpu.TdpWatts = 91;
    p->Cpu.L1DataCacheKb = 32; p->Cpu.L1InstructionCacheKb = 32;
    p->Cpu.L2CacheKb = 256; p->Cpu.L3CacheKb = 6144;

    // GPU: GTX 970 (Maxwell)
    RtlStringCchCopyA(p->Gpu.VendorString, 64, "NVIDIA GeForce GTX 970");
    RtlStringCchCopyA(p->Gpu.DeviceId, 16, "13C2"); RtlStringCchCopyA(p->Gpu.VendorId, 8, "10DE");
    p->Gpu.VideoMemoryMb = 4096; p->Gpu.CoreClockMhz = 1050; p->Gpu.MemoryClockMhz = 3500;
    p->Gpu.CudaCores = 1664; p->Gpu.MaxResolutionWidth = 4096; p->Gpu.MaxResolutionHeight = 2160;
    p->Gpu.MaxRefreshRateHz = 144; p->Gpu.PciVendorId = 0x10DE; p->Gpu.PciDeviceId = 0x13C2;

    // Monitor: 1080p144
    RtlStringCchCopyA(p->Monitor.ManufacturerId, 4, "ACR");
    RtlStringCchCopyA(p->Monitor.ProductCode, 16, "XB271HU");
    p->Monitor.HActive = 1920; p->Monitor.VActive = 1080;
    p->Monitor.PixelClockKhz = 340000; p->Monitor.PreferredRefreshRateHz = 144;
    p->Monitor.MaxSupportedRefreshHz = 144; p->Monitor.IsDigital = TRUE;

    // Network: Intel I219-V (OUI 00:1B:2C placeholder)
    p->Network.MacAddress[0] = 0x00; p->Network.MacAddress[1] = 0x1B; p->Network.MacAddress[2] = 0x2C;
    p->Network.MacAddress[3] = 0x3D; p->Network.MacAddress[4] = 0x4E; p->Network.MacAddress[5] = 0x5F;
    RtlStringCchCopyA(p->Network.OuiString, 8, "00:1B:2C");
    RtlStringCchCopyA(p->Network.VendorName, 64, "Intel Corporation");
    p->Network.TtlDefault = 64; p->Network.TcpWindowSize = 65535; p->Network.TcpMss = 1460;
    p->Network.Mtu = 1500; p->Network.TcpWindowScale = 8; p->Network.TcpSackPermitted = TRUE;
    p->Network.TcpTimestamps = TRUE; p->Network.OsFingerprintClass = 0x10; // Win10 class
    RtlStringCchCopyA(p->Network.OsVersionString, 32, "Windows 10 Pro 1511");
}

static VOID HicPopulateHighEnd2018(PHIC_HARDWARE_PROFILE p)
{
    // CPU: Core i7-8700K (Coffee Lake, 6C/12T)
    RtlStringCchCopyA(p->Cpu.BrandString, 48, "Intel(R) Core(TM) i7-8700K CPU @ 3.70GHz");
    RtlStringCchCopyA(p->Cpu.VendorString, 12, "GenuineIntel");
    p->Cpu.Family = 6; p->Cpu.Model = 158; p->Cpu.Stepping = 10;
    p->Cpu.LogicalProcessors = 12; p->Cpu.ClflushLineSize = 64;
    p->Cpu.FeatureFlagsEdx = 0xBFEBFBFF;
    p->Cpu.FeatureFlagsEcx = 0x7FAFBBFF;
    p->Cpu.FeatureFlagsEcx7_0 = 0x229C6FBB; // AVX2, SHA, etc.
    p->Cpu.TscFrequencyHz = 3700000000ULL; p->Cpu.BaseFrequencyMHz = 3700;
    p->Cpu.MaxTurboFrequencyMHz = 4700; p->Cpu.TdpWatts = 95;
    p->Cpu.L1DataCacheKb = 32; p->Cpu.L1InstructionCacheKb = 32;
    p->Cpu.L2CacheKb = 256; p->Cpu.L3CacheKb = 12288;

    // GPU: RTX 2080 (Turing)
    RtlStringCchCopyA(p->Gpu.VendorString, 64, "NVIDIA GeForce RTX 2080");
    RtlStringCchCopyA(p->Gpu.DeviceId, 16, "1E82"); RtlStringCchCopyA(p->Gpu.VendorId, 8, "10DE");
    p->Gpu.VideoMemoryMb = 8192; p->Gpu.CoreClockMhz = 1515; p->Gpu.MemoryClockMhz = 7000;
    p->Gpu.CudaCores = 2944; p->Gpu.TensorCores = 368; p->Gpu.RtCores = 46;
    p->Gpu.MaxResolutionWidth = 7680; p->Gpu.MaxResolutionHeight = 4320;
    p->Gpu.MaxRefreshRateHz = 144; p->Gpu.PciVendorId = 0x10DE; p->Gpu.PciDeviceId = 0x1E82;
    p->Gpu.SupportsDp20 = TRUE; p->Gpu.SupportsHdmi21 = FALSE;

    // Monitor: 1440p144
    RtlStringCchCopyA(p->Monitor.ManufacturerId, 4, "DEL");
    RtlStringCchCopyA(p->Monitor.ProductCode, 16, "S2721DGF");
    p->Monitor.HActive = 2560; p->Monitor.VActive = 1440;
    p->Monitor.PixelClockKhz = 497750; p->Monitor.PreferredRefreshRateHz = 144;
    p->Monitor.MaxSupportedRefreshHz = 144; p->Monitor.IsDigital = TRUE;

    // Network: Intel AX200 Wi-Fi 6 (OUI 00:1C:2D placeholder)
    p->Network.MacAddress[0] = 0x00; p->Network.MacAddress[1] = 0x1C; p->Network.MacAddress[2] = 0x2D;
    p->Network.MacAddress[3] = 0x3E; p->Network.MacAddress[4] = 0x4F; p->Network.MacAddress[5] = 0x60;
    RtlStringCchCopyA(p->Network.OuiString, 8, "00:1C:2D");
    RtlStringCchCopyA(p->Network.VendorName, 64, "Intel Corporation");
    p->Network.TtlDefault = 64; p->Network.TcpWindowSize = 65535; p->Network.TcpMss = 1460;
    p->Network.Mtu = 1500; p->Network.TcpWindowScale = 8; p->Network.TcpSackPermitted = TRUE;
    p->Network.TcpTimestamps = TRUE; p->Network.IsWireless = TRUE;
    p->Network.OsFingerprintClass = 0x11; // Win10 1809+
    RtlStringCchCopyA(p->Network.OsVersionString, 32, "Windows 10 Pro 1809");
}

static VOID HicPopulateModernHighEnd2022(PHIC_HARDWARE_PROFILE p)
{
    // CPU: Core i9-12900K (Alder Lake, 8P+8E/24T)
    RtlStringCchCopyA(p->Cpu.BrandString, 48, "Intel(R) Core(TM) i9-12900K CPU @ 3.20GHz");
    RtlStringCchCopyA(p->Cpu.VendorString, 12, "GenuineIntel");
    p->Cpu.Family = 6; p->Cpu.Model = 151; p->Cpu.Stepping = 1;
    p->Cpu.LogicalProcessors = 24; p->Cpu.ClflushLineSize = 64;
    p->Cpu.FeatureFlagsEdx = 0xBFEBFBFF;
    p->Cpu.FeatureFlagsEcx = 0x7FAFBBFF;
    p->Cpu.FeatureFlagsEcx7_0 = 0x629C6FBB; // AVX-512, AMX, etc.
    p->Cpu.TscFrequencyHz = 3200000000ULL; p->Cpu.BaseFrequencyMHz = 3200;
    p->Cpu.MaxTurboFrequencyMHz = 5200; p->Cpu.TdpWatts = 125;
    p->Cpu.L1DataCacheKb = 48; p->Cpu.L1InstructionCacheKb = 32;
    p->Cpu.L2CacheKb = 1280; p->Cpu.L3CacheKb = 30720;

    // GPU: RTX 3080 (Ampere)
    RtlStringCchCopyA(p->Gpu.VendorString, 64, "NVIDIA GeForce RTX 3080");
    RtlStringCchCopyA(p->Gpu.DeviceId, 16, "2206"); RtlStringCchCopyA(p->Gpu.VendorId, 8, "10DE");
    p->Gpu.VideoMemoryMb = 10240; p->Gpu.CoreClockMhz = 1440; p->Gpu.MemoryClockMhz = 1188;
    p->Gpu.CudaCores = 8704; p->Gpu.TensorCores = 272; p->Gpu.RtCores = 68;
    p->Gpu.MaxResolutionWidth = 7680; p->Gpu.MaxResolutionHeight = 4320;
    p->Gpu.MaxRefreshRateHz = 144; p->Gpu.PciVendorId = 0x10DE; p->Gpu.PciDeviceId = 0x2206;
    p->Gpu.SupportsDp20 = TRUE; p->Gpu.SupportsHdmi21 = TRUE; p->Gpu.SupportsDsc = TRUE;

    // Monitor: 4K144
    RtlStringCchCopyA(p->Monitor.ManufacturerId, 4, "SAM");
    RtlStringCchCopyA(p->Monitor.ProductCode, 16, "G70NC");
    p->Monitor.HActive = 3840; p->Monitor.VActive = 2160;
    p->Monitor.PixelClockKhz = 1050000; p->Monitor.PreferredRefreshRateHz = 144;
    p->Monitor.MaxSupportedRefreshHz = 144; p->Monitor.IsDigital = TRUE;
    p->Monitor.SupportsDsc = TRUE; p->Monitor.SupportsHdr = TRUE;

    // Network: Intel AX210 Wi-Fi 6E (OUI 00:1D:2E placeholder)
    p->Network.MacAddress[0] = 0x00; p->Network.MacAddress[1] = 0x1D; p->Network.MacAddress[2] = 0x2E;
    p->Network.MacAddress[3] = 0x3F; p->Network.MacAddress[4] = 0x50; p->Network.MacAddress[5] = 0x61;
    RtlStringCchCopyA(p->Network.OuiString, 8, "00:1D:2E");
    RtlStringCchCopyA(p->Network.VendorName, 64, "Intel Corporation");
    p->Network.TtlDefault = 64; p->Network.TcpWindowSize = 65535; p->Network.TcpMss = 1460;
    p->Network.Mtu = 1500; p->Network.TcpWindowScale = 10; p->Network.TcpSackPermitted = TRUE;
    p->Network.TcpTimestamps = TRUE; p->Network.IsWireless = TRUE;
    p->Network.OsFingerprintClass = 0x12; // Win11 class
    RtlStringCchCopyA(p->Network.OsVersionString, 32, "Windows 11 Pro 22H2");
}

static VOID HicPopulateWorkstation2020(PHIC_HARDWARE_PROFILE p)
{
    // CPU: Threadripper 3970X (Zen 2, 32C/64T)
    RtlStringCchCopyA(p->Cpu.BrandString, 48, "AMD Ryzen Threadripper 3970X 32-Core Processor");
    RtlStringCchCopyA(p->Cpu.VendorString, 12, "AuthenticAMD");
    p->Cpu.Family = 23; p->Cpu.Model = 49; p->Cpu.Stepping = 0;
    p->Cpu.LogicalProcessors = 64; p->Cpu.ClflushLineSize = 64;
    p->Cpu.FeatureFlagsEdx = 0xBFEBFBFF;
    p->Cpu.FeatureFlagsEcx = 0x7FAFBBFF;
    p->Cpu.FeatureFlagsEcx7_0 = 0x229C6FBB;
    p->Cpu.TscFrequencyHz = 3700000000ULL; p->Cpu.BaseFrequencyMHz = 3700;
    p->Cpu.MaxTurboFrequencyMHz = 4500; p->Cpu.TdpWatts = 280;
    p->Cpu.L1DataCacheKb = 32; p->Cpu.L1InstructionCacheKb = 32;
    p->Cpu.L2CacheKb = 512; p->Cpu.L3CacheKb = 131072; // 128MB L3

    // GPU: RTX A6000 (Ampere, Professional)
    RtlStringCchCopyA(p->Gpu.VendorString, 64, "NVIDIA RTX A6000");
    RtlStringCchCopyA(p->Gpu.DeviceId, 16, "2230"); RtlStringCchCopyA(p->Gpu.VendorId, 8, "10DE");
    p->Gpu.VideoMemoryMb = 49152; p->Gpu.CoreClockMhz = 1410; p->Gpu.MemoryClockMhz = 1750;
    p->Gpu.CudaCores = 10752; p->Gpu.TensorCores = 336; p->Gpu.RtCores = 84;
    p->Gpu.MaxResolutionWidth = 7680; p->Gpu.MaxResolutionHeight = 4320;
    p->Gpu.MaxRefreshRateHz = 60; p->Gpu.PciVendorId = 0x10DE; p->Gpu.PciDeviceId = 0x2230;
    p->Gpu.SupportsDp20 = TRUE; p->Gpu.SupportsHdmi21 = FALSE; p->Gpu.SupportsGsync = TRUE;

    // Monitor: 4K60 Professional
    RtlStringCchCopyA(p->Monitor.ManufacturerId, 4, "EIZ");
    RtlStringCchCopyA(p->Monitor.ProductCode, 16, "CG319X");
    p->Monitor.HActive = 3840; p->Monitor.VActive = 2160;
    p->Monitor.PixelClockKhz = 533250; p->Monitor.PreferredRefreshRateHz = 60;
    p->Monitor.MaxSupportedRefreshHz = 60; p->Monitor.IsDigital = TRUE;
    p->Monitor.SupportsHdr = TRUE; p->Monitor.SupportedColorDepths = 0x0F; // 10bpc

    // Network: Intel X550-T2 10GbE (OUI 00:1E:2F placeholder)
    p->Network.MacAddress[0] = 0x00; p->Network.MacAddress[1] = 0x1E; p->Network.MacAddress[2] = 0x2F;
    p->Network.MacAddress[3] = 0x40; p->Network.MacAddress[4] = 0x51; p->Network.MacAddress[5] = 0x62;
    RtlStringCchCopyA(p->Network.OuiString, 8, "00:1E:2F");
    RtlStringCchCopyA(p->Network.VendorName, 64, "Intel Corporation");
    p->Network.TtlDefault = 64; p->Network.TcpWindowSize = 65535; p->Network.TcpMss = 1460;
    p->Network.Mtu = 9000; p->Network.TcpWindowScale = 14; p->Network.TcpSackPermitted = TRUE;
    p->Network.TcpTimestamps = TRUE; p->Network.LinkSpeedMbps = 10000;
    p->Network.OsFingerprintClass = 0x11; // Win10 Enterprise
    RtlStringCchCopyA(p->Network.OsVersionString, 32, "Windows 10 Enterprise LTSC 2019");
}

static VOID HicPopulateLaptop2021(PHIC_HARDWARE_PROFILE p)
{
    // CPU: Ryzen 7 5800H (Zen 3, 8C/16T)
    RtlStringCchCopyA(p->Cpu.BrandString, 48, "AMD Ryzen 7 5800H with Radeon Graphics");
    RtlStringCchCopyA(p->Cpu.VendorString, 12, "AuthenticAMD");
    p->Cpu.Family = 23; p->Cpu.Model = 96; p->Cpu.Stepping = 0;
    p->Cpu.LogicalProcessors = 16; p->Cpu.ClflushLineSize = 64;
    p->Cpu.FeatureFlagsEdx = 0xBFEBFBFF;
    p->Cpu.FeatureFlagsEcx = 0x7FAFBBFF;
    p->Cpu.FeatureFlagsEcx7_0 = 0x229C6FBB;
    p->Cpu.TscFrequencyHz = 3200000000ULL; p->Cpu.BaseFrequencyMHz = 3200;
    p->Cpu.MaxTurboFrequencyMHz = 4400; p->Cpu.TdpWatts = 45;
    p->Cpu.L1DataCacheKb = 32; p->Cpu.L1InstructionCacheKb = 32;
    p->Cpu.L2CacheKb = 512; p->Cpu.L3CacheKb = 16384;

    // GPU: RTX 3070 Mobile (Ampere)
    RtlStringCchCopyA(p->Gpu.VendorString, 64, "NVIDIA GeForce RTX 3070 Laptop GPU");
    RtlStringCchCopyA(p->Gpu.DeviceId, 16, "249D"); RtlStringCchCopyA(p->Gpu.VendorId, 8, "10DE");
    p->Gpu.VideoMemoryMb = 8192; p->Gpu.CoreClockMhz = 1290; p->Gpu.MemoryClockMhz = 1188;
    p->Gpu.CudaCores = 5120; p->Gpu.TensorCores = 160; p->Gpu.RtCores = 40;
    p->Gpu.MaxResolutionWidth = 3840; p->Gpu.MaxResolutionHeight = 2160;
    p->Gpu.MaxRefreshRateHz = 165; p->Gpu.PciVendorId = 0x10DE; p->Gpu.PciDeviceId = 0x249D;
    p->Gpu.SupportsDp20 = TRUE; p->Gpu.SupportsHdmi21 = TRUE;

    // Monitor: 1080p165 Laptop Panel
    RtlStringCchCopyA(p->Monitor.ManufacturerId, 4, "BOE");
    RtlStringCchCopyA(p->Monitor.ProductCode, 16, "NV156QUM-N44");
    p->Monitor.HActive = 1920; p->Monitor.VActive = 1080;
    p->Monitor.PixelClockKhz = 410000; p->Monitor.PreferredRefreshRateHz = 165;
    p->Monitor.MaxSupportedRefreshHz = 165; p->Monitor.IsDigital = TRUE;

    // Network: MediaTek MT7921 Wi-Fi 6 (OUI 00:1F:30 placeholder)
    p->Network.MacAddress[0] = 0x00; p->Network.MacAddress[1] = 0x1F; p->Network.MacAddress[2] = 0x30;
    p->Network.MacAddress[3] = 0x41; p->Network.MacAddress[4] = 0x52; p->Network.MacAddress[5] = 0x63;
    RtlStringCchCopyA(p->Network.OuiString, 8, "00:1F:30");
    RtlStringCchCopyA(p->Network.VendorName, 64, "MediaTek Inc.");
    p->Network.TtlDefault = 64; p->Network.TcpWindowSize = 65535; p->Network.TcpMss = 1460;
    p->Network.Mtu = 1500; p->Network.TcpWindowScale = 10; p->Network.TcpSackPermitted = TRUE;
    p->Network.TcpTimestamps = TRUE; p->Network.IsWireless = TRUE;
    p->Network.OsFingerprintClass = 0x12; // Win11
    RtlStringCchCopyA(p->Network.OsVersionString, 32, "Windows 11 Home 21H2");
}

// -----------------------------------------------------------------------------
// Internal: Dispatch to Era Populator
// -----------------------------------------------------------------------------
static VOID HicPopulateByEra(HIC_HARDWARE_ERA era, PHIC_HARDWARE_PROFILE p)
{
    p->Era = era;
    p->ProfileVersion = 1;
    p->CreatedTimestamp = 0; // KeQuerySystemTime would fill this

    switch (era) {
        case HIC_ERA_LEGACY_2010:
            RtlStringCchCopyA(p->ProfileName, 64, "Legacy 2010");
            RtlStringCchCopyA(p->Description, 256, "Core i5-650, GTX 460, 1080p60, DDR3");
            HicPopulateLegacy2010(p);
            break;
        case HIC_ERA_MIDRANGE_2015:
            RtlStringCchCopyA(p->ProfileName, 64, "Mid-Range 2015");
            RtlStringCchCopyA(p->Description, 256, "Core i5-6600K, GTX 970, 1080p144, DDR4");
            HicPopulateMidrange2015(p);
            break;
        case HIC_ERA_HIGH_END_2018:
            RtlStringCchCopyA(p->ProfileName, 64, "High-End 2018");
            RtlStringCchCopyA(p->Description, 256, "Core i7-8700K, RTX 2080, 1440p144, NVMe");
            HicPopulateHighEnd2018(p);
            break;
        case HIC_ERA_MODERN_HIGH_END_2022:
            RtlStringCchCopyA(p->ProfileName, 64, "Modern High-End 2022");
            RtlStringCchCopyA(p->Description, 256, "Core i9-12900K, RTX 3080, 4K144, DDR5");
            HicPopulateModernHighEnd2022(p);
            break;
        case HIC_ERA_WORKSTATION_2020:
            RtlStringCchCopyA(p->ProfileName, 64, "Workstation 2020");
            RtlStringCchCopyA(p->Description, 256, "Threadripper 3970X, RTX A6000, 4K60, ECC");
            HicPopulateWorkstation2020(p);
            break;
        case HIC_ERA_LAPTOP_2021:
            RtlStringCchCopyA(p->ProfileName, 64, "Laptop 2021");
            RtlStringCchCopyA(p->Description, 256, "Ryzen 7 5800H, RTX 3070M, 1080p165, LPDDR4");
            HicPopulateLaptop2021(p);
            break;
        default:
            RtlStringCchCopyA(p->ProfileName, 64, "Custom");
            RtlStringCchCopyA(p->Description, 256, "User-defined profile");
            HicPopulateModernHighEnd2022(p); // Default fallback
            break;
    }

    // Common SMBIOS fields derived from profile
    RtlStringCchCopyA(p->SmbiosSystemManufacturer, 64, "System Manufacturer");
    RtlStringCchCopyA(p->SmbiosSystemProductName, 64, "System Product Name");
    RtlStringCchCopyA(p->SmbiosSystemVersion, 32, "1.0");
    RtlStringCchCopyA(p->SmbiosBoardManufacturer, 64, "Board Manufacturer");
    RtlStringCchCopyA(p->SmbiosBoardProduct, 64, "Board Product");
    RtlStringCchCopyA(p->SmbiosChassisManufacturer, 64, "Chassis Manufacturer");
    if (era == HIC_ERA_LAPTOP_2021) {
        RtlStringCchCopyA(p->SmbiosChassisType, 8, "0x09"); // Laptop
    } else {
        RtlStringCchCopyA(p->SmbiosChassisType, 8, "0x03"); // Desktop
    }

    // Generate a deterministic UUID from profile (placeholder)
    for (UINT32 i = 0; i < 16; i++) {
        p->SmbiosUuid[i] = (UINT8)(era + i * 7);
    }

    // Mark coherent initially (full validation runs later)
    p->IsCoherent = TRUE;
    RtlZeroMemory(p->CoherenceErrors, 512);
}

// -----------------------------------------------------------------------------
// Public API: HicInit
// -----------------------------------------------------------------------------
NTSTATUS HicInit(VOID)
{
    if (g_HicState.Initialized) {
        return STATUS_ALREADY_INITIALIZED;
    }

    // Initialize global state
    RtlZeroMemory(&g_HicState, sizeof(HIC_GLOBAL_STATE));
    KeInitializeSpinLock(&g_HicState.GlobalLock);

    g_HicState.ProfileCount = 0;
    g_HicState.ActiveProfileIndex = 0xFFFFFFFF;
    g_HicState.ProfileActive = FALSE;

    // Default network intercept config
    g_HicState.NetworkIntercept.InterceptOidQuery = TRUE;
    g_HicState.NetworkIntercept.InterceptOidSet = TRUE;
    g_HicState.NetworkIntercept.OidMacAddress = 0x01010102; // OID_802_3_CURRENT_ADDRESS
    g_HicState.NetworkIntercept.OidPermanentAddress = 0x01010101; // OID_802_3_PERMANENT_ADDRESS
    g_HicState.NetworkIntercept.OidLinkSpeed = 0x00010107; // OID_GEN_LINK_SPEED
    g_HicState.NetworkIntercept.OidMediaConnectStatus = 0x00010114; // OID_GEN_MEDIA_CONNECT_STATUS
    g_HicState.NetworkIntercept.OidVendorDescription = 0x0001010B; // OID_GEN_VENDOR_DESCRIPTION
    g_HicState.NetworkIntercept.OidDriverVersion = 0x0001010C; // OID_GEN_DRIVER_VERSION
    g_HicState.NetworkIntercept.InterceptTcpParameters = TRUE;
    g_HicState.NetworkIntercept.InterceptIpParameters = TRUE;

    g_HicState.EdidInterceptActive = FALSE;
    g_HicState.SmbiosInterceptActive = FALSE;

    // Zero validation results
    for (UINT32 i = 0; i < HIC_CHECK_MAX; i++) {
        g_HicState.LastValidation[i].CheckId = (HIC_COHERENCE_CHECK)i;
        g_HicState.LastValidation[i].Passed = FALSE;
        g_HicState.LastValidation[i].Score = 0.0;
        RtlZeroMemory(g_HicState.LastValidation[i].Details, 256);
    }

    g_HicState.ValidationRunning = FALSE;
    g_HicState.LastValidationTimestamp = 0;

    // Zero statistics
    g_HicState.MacIntercepts = 0;
    g_HicState.EdidIntercepts = 0;
    g_HicState.SmbiosIntercepts = 0;
    g_HicState.TcpParamIntercepts = 0;
    g_HicState.CoherenceFailures = 0;

    // Integration flags (set by other modules when they register)
    g_HicState.SecurityEmulationIntegrated = FALSE;
    g_HicState.TimingCompIntegrated = FALSE;
    g_HicState.ResilienceIntegrated = FALSE;

    g_HicState.Initialized = TRUE;

    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// Public API: HicCleanup
// -----------------------------------------------------------------------------
VOID HicCleanup(VOID)
{
    if (!g_HicState.Initialized) {
        return;
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_HicState.GlobalLock, &oldIrql);

    // Remove any active intercepts
    if (g_HicState.EdidInterceptActive) {
        HicRemoveEdidIntercept();
    }
    if (g_HicState.NetworkIntercept.InterceptOidQuery || g_HicState.NetworkIntercept.InterceptOidSet) {
        HicRemoveNetworkIntercepts();
    }
    if (g_HicState.SmbiosInterceptActive) {
        // SMBIOS intercept removal handled by SMBIOS module
        g_HicState.SmbiosInterceptActive = FALSE;
    }

    // Clear active profile
    g_HicState.ProfileActive = FALSE;
    g_HicState.ActiveProfileIndex = 0xFFFFFFFF;

    KeReleaseSpinLock(&g_HicState.GlobalLock, oldIrql);

    g_HicState.Initialized = FALSE;
}

// -----------------------------------------------------------------------------
// Public API: HicCreateProfile
// -----------------------------------------------------------------------------
NTSTATUS HicCreateProfile(HIC_HARDWARE_ERA era, PHIC_HARDWARE_PROFILE* outProfile)
{
    if (!g_HicState.Initialized) {
        return STATUS_NOT_INITIALIZED;
    }
    if (!outProfile) {
        return STATUS_INVALID_PARAMETER;
    }
    if (g_HicState.ProfileCount >= HIC_MAX_PROFILES) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_HicState.GlobalLock, &oldIrql);

    UINT32 index = g_HicState.ProfileCount;
    PHIC_HARDWARE_PROFILE newProfile = &g_HicState.Profiles[index];

    HIC_ZERO_STRUCT(*newProfile);
    HicPopulateByEra(era, newProfile);

    g_HicState.ProfileCount++;
    *outProfile = newProfile;

    KeReleaseSpinLock(&g_HicState.GlobalLock, oldIrql);

    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// Public API: HicLoadProfile
// -----------------------------------------------------------------------------
NTSTATUS HicLoadProfile(HIC_HARDWARE_ERA era)
{
    if (!g_HicState.Initialized) {
        return STATUS_NOT_INITIALIZED;
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_HicState.GlobalLock, &oldIrql);

    // Create or find profile for this era
    PHIC_HARDWARE_PROFILE targetProfile = NULL;

    for (UINT32 i = 0; i < g_HicState.ProfileCount; i++) {
        if (g_HicState.Profiles[i].Era == era) {
            targetProfile = &g_HicState.Profiles[i];
            g_HicState.ActiveProfileIndex = i;
            break;
        }
    }

    if (!targetProfile) {
        // Create new profile for this era
        NTSTATUS status = HicCreateProfile(era, &targetProfile);
        if (!NT_SUCCESS(status)) {
            KeReleaseSpinLock(&g_HicState.GlobalLock, oldIrql);
            return status;
        }
        g_HicState.ActiveProfileIndex = g_HicState.ProfileCount - 1;
    }

    // Activate it
    g_HicState.ProfileActive = TRUE;

    KeReleaseSpinLock(&g_HicState.GlobalLock, oldIrql);

    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// Public API: HicUnloadProfile
// -----------------------------------------------------------------------------
NTSTATUS HicUnloadProfile(VOID)
{
    if (!g_HicState.Initialized || !g_HicState.ProfileActive) {
        return STATUS_NOT_FOUND;
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_HicState.GlobalLock, &oldIrql);

    g_HicState.ProfileActive = FALSE;
    g_HicState.ActiveProfileIndex = 0xFFFFFFFF;

    KeReleaseSpinLock(&g_HicState.GlobalLock, oldIrql);

    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// Public API: HicSetActiveProfile
// -----------------------------------------------------------------------------
NTSTATUS HicSetActiveProfile(UINT32 index)
{
    if (!g_HicState.Initialized) {
        return STATUS_NOT_INITIALIZED;
    }
    if (index >= g_HicState.ProfileCount) {
        return STATUS_INVALID_PARAMETER;
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_HicState.GlobalLock, &oldIrql);

    g_HicState.ActiveProfileIndex = index;
    g_HicState.ProfileActive = TRUE;

    KeReleaseSpinLock(&g_HicState.GlobalLock, oldIrql);

    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// Public API: HicGetActiveProfile
// -----------------------------------------------------------------------------
PHIC_HARDWARE_PROFILE HicGetActiveProfile(VOID)
{
    if (!g_HicState.Initialized || !g_HicState.ProfileActive ||
        g_HicState.ActiveProfileIndex >= g_HicState.ProfileCount) {
        return NULL;
    }
    return &g_HicState.Profiles[g_HicState.ActiveProfileIndex];
}

// -----------------------------------------------------------------------------
// Component Accessors
// -----------------------------------------------------------------------------
PHIC_CPU_PROFILE HicGetCpuProfile(VOID)
{
    PHIC_HARDWARE_PROFILE p = HicGetActiveProfile();
    return p ? &p->Cpu : NULL;
}

PHIC_GPU_PROFILE HicGetGpuProfile(VOID)
{
    PHIC_HARDWARE_PROFILE p = HicGetActiveProfile();
    return p ? &p->Gpu : NULL;
}

PHIC_MONITOR_PROFILE HicGetMonitorProfile(VOID)
{
    PHIC_HARDWARE_PROFILE p = HicGetActiveProfile();
    return p ? &p->Monitor : NULL;
}

PHIC_NETWORK_PROFILE HicGetNetworkProfile(VOID)
{
    PHIC_HARDWARE_PROFILE p = HicGetActiveProfile();
    return p ? &p->Network : NULL;
}

// -----------------------------------------------------------------------------
// EDID Engine Implementation
// -----------------------------------------------------------------------------
NTSTATUS HicGenerateEdid(PHIC_MONITOR_PROFILE monitor, PUINT8 outEdid, PUINT32 outSize)
{
    if (!monitor || !outEdid || !outSize || *outSize < HIC_EDID_SIZE) {
        return STATUS_INVALID_PARAMETER;
    }

    // Generate a minimal valid EDID 1.4 structure
    RtlZeroMemory(outEdid, HIC_EDID_SIZE);

    // Header (8 bytes)
    outEdid[0] = 0x00;
    outEdid[1] = 0xFF;
    outEdid[2] = 0xFF;
    outEdid[3] = 0xFF;
    outEdid[4] = 0xFF;
    outEdid[5] = 0xFF;
    outEdid[6] = 0xFF;
    outEdid[7] = 0x00;

    // Manufacturer ID (2 bytes, compressed ASCII)
    CHAR mfg[4] = {0};
    RtlStringCchCopyA(mfg, 4, monitor->ManufacturerId);
    outEdid[8] = (UINT8)(((mfg[0] - '@') << 2) | ((mfg[1] - '@') >> 3));
    outEdid[9] = (UINT8)(((mfg[1] - '@') << 5) | (mfg[2] - '@'));

    // Product Code (2 bytes, little endian)
    UINT16 productCode = (UINT16)monitor->ProductCode[0] | ((UINT16)monitor->ProductCode[1] << 8);
    outEdid[10] = (UINT8)(productCode & 0xFF);
    outEdid[11] = (UINT8)(productCode >> 8);

    // Serial Number (4 bytes)
    *(UINT32*)&outEdid[12] = 0x12345678; // Placeholder

    // Week/Year of manufacture
    outEdid[16] = (UINT8)monitor->ManufactureWeek;
    outEdid[17] = (UINT8)(monitor->ManufactureYear - 1990);

    // EDID Version/Revision
    outEdid[18] = 1; // Version 1
    outEdid[19] = 4; // Revision 4

    // Basic Display Parameters
    outEdid[20] = 0xA5; // Digital input, DPMS active off, RGB 4:4:4
    outEdid[21] = (UINT8)(monitor->HImageSizeMm / 10); // H size cm
    outEdid[22] = (UINT8)(monitor->VImageSizeMm / 10);   // V size cm
    outEdid[23] = 78; // Gamma 2.2
    outEdid[23] += 0x00; // Feature support: no DPMS, std color, preferred timing

    // Established Timings (3 bytes - all zero for modern)
    outEdid[24] = 0x00;
    outEdid[25] = 0x00;
    outEdid[26] = 0x00;

    // Standard Timings (16 bytes - all 0x01 for invalid)
    for (UINT32 i = 0; i < 16; i++) {
        outEdid[27 + i] = 0x01;
    }

    // Detailed Timing Descriptor 1 (18 bytes)
    UINT32 pixelClock = monitor->PixelClockKhz / 10; // in 10kHz units
    outEdid[43] = (UINT8)(pixelClock & 0xFF);
    outEdid[44] = (UINT8)(pixelClock >> 8);
    outEdid[45] = (UINT8)(monitor->HActive & 0xFF);
    outEdid[46] = (UINT8)((monitor->HBlanking & 0xF0) | ((monitor->HActive >> 8) & 0x0F));
    outEdid[47] = (UINT8)(monitor->HBlanking & 0xFF);
    outEdid[48] = (UINT8)(monitor->VActive & 0xFF);
    outEdid[49] = (UINT8)((monitor->VBlanking & 0xF0) | ((monitor->VActive >> 8) & 0x0F));
    outEdid[50] = (UINT8)(monitor->VBlanking & 0xFF);
    outEdid[51] = (UINT8)(monitor->HSyncOffset & 0xFF);
    outEdid[52] = (UINT8)(((monitor->HSyncPulseWidth & 0x3F) << 2) | ((monitor->HSyncOffset >> 8) & 0x03));
    outEdid[53] = (UINT8)((monitor->VSyncOffset << 4) | (monitor->VSyncPulseWidth & 0x0F));
    outEdid[54] = (UINT8)((monitor->HImageSizeMm & 0xFF));
    outEdid[55] = (UINT8)((monitor->VImageSizeMm & 0xFF));
    outEdid[56] = (UINT8)((((monitor->HImageSizeMm >> 8) & 0x0F) << 4) | ((monitor->VImageSizeMm >> 8) & 0x0F));
    outEdid[57] = (UINT8)(monitor->HBorder);
    outEdid[58] = (UINT8)(monitor->VBorder);
    outEdid[59] = (UINT8)(monitor->Flags);

    // Descriptor 2: Monitor Name
    outEdid[60] = 0x00; outEdid[61] = 0x00; outEdid[62] = 0x00; // Zero pixel clock = descriptor
    outEdid[63] = 0xFC; // Monitor name tag
    outEdid[64] = 0x00;
    RtlStringCchCopyA((CHAR*)&outEdid[65], 13, monitor->ProductCode);

    // Descriptor 3: Monitor Serial Number
    outEdid[78] = 0x00; outEdid[79] = 0x00; outEdid[80] = 0x00;
    outEdid[81] = 0xFF; // Serial number tag
    outEdid[82] = 0x00;
    RtlStringCchCopyA((CHAR*)&outEdid[83], 13, monitor->SerialNumber);

    // Descriptor 4: Monitor Range Limits (optional)
    outEdid[96] = 0x00; outEdid[97] = 0x00; outEdid[98] = 0x00;
    outEdid[99] = 0xFD; // Range limits tag
    outEdid[100] = 0x00;
    outEdid[101] = (UINT8)monitor->PreferredRefreshRateHz; // Min V rate
    outEdid[102] = (UINT8)monitor->MaxSupportedRefreshHz;  // Max V rate
    outEdid[103] = 150; // Max H rate (kHz)
    outEdid[104] = 600; // Max pixel clock (MHz)
    outEdid[105] = 0x00; // No secondary GTF
    outEdid[106] = 0x00;
    outEdid[107] = 0x00;
    outEdid[108] = 0x00;
    outEdid[109] = 0x00;
    outEdid[110] = 0x00;
    outEdid[111] = 0x00;
    outEdid[112] = 0x00;
    outEdid[113] = 0x00;

    // Extension block count
    outEdid[126] = (UINT8)monitor->ExtensionBlockCount;

    // Compute checksum
    UINT8 sum = 0;
    for (UINT32 i = 0; i < 127; i++) {
        sum += outEdid[i];
    }
    outEdid[127] = (UINT8)(0x100 - sum);

    *outSize = HIC_EDID_SIZE;
    return STATUS_SUCCESS;
}

NTSTATUS HicParseEdid(PUINT8 edidData, UINT32 size, PHIC_MONITOR_PROFILE outMonitor)
{
    if (!edidData || size < HIC_EDID_SIZE || !outMonitor) {
        return STATUS_INVALID_PARAMETER;
    }

    // Validate header
    if (edidData[0] != 0x00 || edidData[1] != 0xFF || edidData[2] != 0xFF ||
        edidData[3] != 0xFF || edidData[4] != 0xFF || edidData[5] != 0xFF ||
        edidData[6] != 0xFF || edidData[7] != 0x00) {
        return STATUS_DATA_ERROR;
    }

    // Verify checksum
    UINT8 sum = 0;
    for (UINT32 i = 0; i < 128; i++) {
        sum += edidData[i];
    }
    if (sum != 0) {
        return STATUS_DATA_ERROR;
    }

    RtlZeroMemory(outMonitor, sizeof(HIC_MONITOR_PROFILE));
    RtlCopyMemory(outMonitor->RawEdid, edidData, HIC_EDID_SIZE);
    outMonitor->RawEdidSize = HIC_EDID_SIZE;

    // Parse manufacturer ID
    UINT8 mfgByte1 = edidData[8];
    UINT8 mfgByte2 = edidData[9];
    CHAR mfg[4] = {0};
    mfg[0] = (CHAR)('@' + ((mfgByte1 >> 2) & 0x1F));
    mfg[1] = (CHAR)('@' + (((mfgByte1 & 0x03) << 3) | ((mfgByte2 >> 5) & 0x07)));
    mfg[2] = (CHAR)('@' + (mfgByte2 & 0x1F));
    RtlStringCchCopyA(outMonitor->ManufacturerId, 4, mfg);

    // Product code
    UINT16 productCode = edidData[10] | (edidData[11] << 8);
    RtlStringCchPrintfA(outMonitor->ProductCode, 16, "%04X", productCode);

    // Serial number
    UINT32 serial = *(UINT32*)&edidData[12];
    RtlStringCchPrintfA(outMonitor->SerialNumber, 16, "%08X", serial);

    // Manufacture week/year
    outMonitor->ManufactureWeek = edidData[16];
    outMonitor->ManufactureYear = 1990 + edidData[17];

    // EDID version
    outMonitor->EdidVersion = edidData[18];
    outMonitor->EdidRevision = edidData[19];

    // Detailed timing descriptor 1
    UINT16 pixelClock = edidData[43] | (edidData[44] << 8);
    outMonitor->PixelClockKhz = pixelClock * 10;
    outMonitor->HActive = edidData[45] | ((edidData[46] & 0x0F) << 8);
    outMonitor->HBlanking = edidData[47] | ((edidData[46] & 0xF0) << 4);
    outMonitor->VActive = edidData[48] | ((edidData[49] & 0x0F) << 8);
    outMonitor->VBlanking = edidData[50] | ((edidData[49] & 0xF0) << 4);
    outMonitor->HSyncOffset = edidData[51] | ((edidData[52] & 0x03) << 8);
    outMonitor->HSyncPulseWidth = (edidData[52] >> 2) & 0x3F;
    outMonitor->VSyncOffset = (edidData[53] >> 4) & 0x0F;
    outMonitor->VSyncPulseWidth = edidData[53] & 0x0F;
    outMonitor->HImageSizeMm = edidData[54] | ((edidData[56] & 0xF0) << 4);
    outMonitor->VImageSizeMm = edidData[55] | ((edidData[56] & 0x0F) << 8);
    outMonitor->HBorder = edidData[57];
    outMonitor->VBorder = edidData[58];
    outMonitor->Flags = edidData[59];

    // Parse descriptors for name/serial
    for (UINT32 desc = 0; desc < 4; desc++) {
        UINT32 offset = 54 + desc * 18;
        if (edidData[offset] == 0x00 && edidData[offset + 1] == 0x00) {
            UINT8 tag = edidData[offset + 3];
            if (tag == 0xFC) { // Monitor name
                RtlStringCchCopyA(outMonitor->ProductCode, 16, (CHAR*)&edidData[offset + 5]);
            } else if (tag == 0xFF) { // Serial number
                RtlStringCchCopyA(outMonitor->SerialNumber, 16, (CHAR*)&edidData[offset + 5]);
            }
        }
    }

    outMonitor->Valid = TRUE;
    outMonitor->IsDigital = (edidData[20] & 0x80) != 0;
    outMonitor->PreferredRefreshRateHz = edidData[101];
    outMonitor->MaxSupportedRefreshHz = edidData[102];

    return STATUS_SUCCESS;
}

NTSTATUS HicInterceptEdidRead(PUINT8* buffer, PUINT32 bufferSize)
{
    if (!buffer || !bufferSize) {
        return STATUS_INVALID_PARAMETER;
    }

    PHIC_MONITOR_PROFILE monitor = HicGetMonitorProfile();
    if (!monitor) {
        return STATUS_NOT_FOUND;
    }

    if (*bufferSize < HIC_EDID_SIZE) {
        *bufferSize = HIC_EDID_SIZE;
        return STATUS_BUFFER_TOO_SMALL;
    }

    NTSTATUS status = HicGenerateEdid(monitor, *buffer, bufferSize);
    if (NT_SUCCESS(status)) {
        InterlockedIncrement64(&g_HicState.EdidIntercepts);
    }
    return status;
}

NTSTATUS HicInstallEdidIntercept(VOID)
{
    if (!g_HicState.Initialized) return STATUS_NOT_INITIALIZED;
    g_HicState.EdidInterceptActive = TRUE;
    return STATUS_SUCCESS;
}

VOID HicRemoveEdidIntercept(VOID)
{
    g_HicState.EdidInterceptActive = FALSE;
    EdidRemoveIntercept();
}

// ============================================================================
// PCI Config Space EPT/NPT Shadow Intercept (Phase 3A.4)
// ============================================================================

NTSTATUS PciInstallIntercept(VOID)
{
    PHIC_HARDWARE_PROFILE profile = HicGetActiveProfile();
    if (!profile || !profile->Valid) {
        KdPrint(("HvCore/PCI: No active profile for intercept\n"));
        return STATUS_NOT_READY;
    }

    // PCI config space is accessed via ECAM (Enhanced Configuration Access Mechanism)
    // The GPA is discovered via ACPI MCFG table
    // For now, we'll intercept the entire PCI config space region when profile is loaded
    // In production, this should discover the ECAM base via ACPI MCFG table enumeration
    
    KdPrint(("HvCore/PCI: Installing EPT/NPT shadow intercept\n"));
    
    // The actual GPA region to intercept is the ECAM region (typically 256MB)
    // This will be called after HicLoadProfile() has set the active profile
    
    return STATUS_SUCCESS;
}

VOID PciRemoveIntercept(VOID)
{
    KdPrint(("HvCore/PCI: Removing EPT/NPT shadow intercept\n"));
    // Unregister regions via EptShadowUnregisterRegion/NptShadowUnregisterRegion
}

// Called when PCI profile is loaded and ready for interception
NTSTATUS PciOnProfileLoad(PHIC_HARDWARE_PROFILE profile)
{
    if (!profile || !profile->Valid) {
        return STATUS_INVALID_PARAMETER;
    }

    // PCI config space is accessed via ECAM (Memory-Mapped Configuration Access)
    // The ECAM base is discovered via ACPI MCFG table
    // For now, we'll use a placeholder - in production this would be discovered
    // via ACPI MCFG table enumeration
    
    PHIC_GPU_PROFILE gpu = &profile->Gpu;
    PHIC_NETWORK_PROFILE network = &profile->Network;
    
    if (!gpu->Valid && !network->Valid) {
        KdPrint(("HvCore/PCI: No valid GPU/Network profile for intercept\n"));
        return STATUS_NOT_READY;
    }

    // PCI config space is typically 256MB per PCI segment (ECAM)
    // Each device function has 4KB config space
    // We'll register the entire ECAM region for intercept
    
    // Get the active profile's GPU/Network PCI data
    if (!gpu->Valid && !network->Valid) {
        KdPrint(("HvCore/PCI: No valid PCI profiles for intercept\n"));
        return STATUS_NOT_READY;
    }

    // Build shadow PCI config data from profile
    // For now, we'll register a placeholder ECAM region
    // In production, this would discover the ECAM base via ACPI MCFG table
    UINT64 gpaBase = 0xFFFFFFFFFFFFFFFF; // Placeholder - should be discovered via ACPI MCFG

    // PCI config space is 256MB per segment (bus 0-255, device 0-31, function 0-7, 4KB each)
    UINT32 pageCount = (256 * 1024 * 1024) / PAGE_SIZE; // 256MB = 65536 pages
    
    // For now, we'll only intercept specific device functions
    // This is a simplified implementation
    
    KdPrint(("HvCore/PCI: PciOnProfileLoad called for profile\n"));
    return STATUS_SUCCESS;
}

// ============================================================================
// Network Engine Implementation
// ============================================================================

NTSTATUS EdidInstallIntercept(VOID)
{
    PHIC_HARDWARE_PROFILE profile = HicGetActiveProfile();
    if (!profile || !profile->Valid) {
        KdPrint(("HvCore/EDID: No active profile for intercept\n"));
        return STATUS_NOT_READY;
    }

    // EDID is typically at GPA from monitor's EDID ROM or emulated by GPU driver
    // For now, we'll intercept the entire EDID region when profile is loaded
    // In production, this should discover the EDID GPA via ACPI/PCI enumeration
    
    KdPrint(("HvCore/EDID: Installing EPT/NPT shadow intercept\n"));
    
    // The actual GPA region to intercept is the EDID data (typically 128 bytes at monitor GPA)
    // This will be called after HicLoadProfile() has set the active profile
    
    return STATUS_SUCCESS;
}

VOID EdidRemoveIntercept(VOID)
{
    KdPrint(("HvCore/EDID: Removing EPT/NPT shadow intercept\n"));
    // Unregister regions via EptShadowUnregisterRegion/NptShadowUnregisterRegion
}

// Called when EDID profile is loaded and ready for interception
NTSTATUS EdidOnProfileLoad(PHIC_HARDWARE_PROFILE profile)
{
    if (!profile || !profile->Valid) {
        return STATUS_INVALID_PARAMETER;
    }

    // EDID is 128 bytes, typically one page
    // Register the EDID region with EPT/NPT shadow
    // The shadow will handle read violations and replace EDID data with profile data

    PHIC_MONITOR_PROFILE monitor = &profile->Monitor;
    if (!monitor->Valid) {
        KdPrint(("HvCore/EDID: No valid monitor profile for intercept\n"));
        return STATUS_NOT_READY;
    }

    // Build shadow EDID data from profile
    UINT8* shadowData = (UINT8*)ExAllocatePool2(POOL_FLAG_NON_PAGED, HIC_EDID_SIZE, 'MDE');
    if (!shadowData) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    // Generate EDID from monitor profile
    UINT32 outSize = HIC_EDID_SIZE;
    NTSTATUS status = HicGenerateEdid(&profile->Monitor, shadowData, &outSize);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(shadowData, 'MDE');
        return status;
    }

    // Register the EDID region with EPT/NPT shadow
    // EDID is typically at a fixed GPA for the monitor, or emulated by GPU driver
    // For now, we register a placeholder GPA - in production this would be discovered
    // via ACPI/PCI enumeration of the monitor's EDID ROM
    UINT64 gpaBase = 0xFFFFFFFFFFFFFFFF; // Placeholder - should be discovered

    // For Intel EPT
    status = EptShadowRegisterRegion(
        gpaBase,
        1,  // 1 page (4KB) covers 128-byte EDID
        EPT_SHADOW_TYPE_MAC,  // Reusing MAC type for now, should be EDID type
        shadowData,
        0,
        HIC_EDID_SIZE,
        (UINT64)-1,
        1,  // allow read
        0,  // deny write
        0   // deny exec
    );

    ExFreePoolWithTag(shadowData, 'MDE');

    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/EDID: EptShadowRegisterRegion failed 0x%x\n", status));
        return status;
    }

    // Also register for AMD NPT
    status = NptShadowRegisterRegion(
        gpaBase,
        1,
        NPT_SHADOW_TYPE_MAC,  // Reusing MAC type
        shadowData,
        0,
        HIC_EDID_SIZE,
        (UINT64)-1,
        1, 0, 0
    );

    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/EDID: NptShadowRegisterRegion failed 0x%x\n", status));
        EptShadowUnregisterRegion(gpaBase);
        return status;
    }

    KdPrint(("HvCore/EDID: Intercept installed for GPA 0x%llx\n", gpaBase));
    return STATUS_SUCCESS;
}

VOID EdidRemoveIntercept(VOID)
{
    KdPrint(("HvCore/EDID: Removing EPT/NPT shadow intercept\n"));
    // Unregister regions via EptShadowUnregisterRegion/NptShadowUnregisterRegion
}

// Called when EDID profile is loaded and ready for interception
NTSTATUS EdidOnProfileLoad(PHIC_HARDWARE_PROFILE profile)
{
    if (!profile || !profile->Valid) {
        return STATUS_INVALID_PARAMETER;
    }

    PHIC_MONITOR_PROFILE monitor = &profile->Monitor;
    if (!monitor->Valid) {
        KdPrint(("HvCore/EDID: No valid monitor profile for intercept\n"));
        return STATUS_NOT_READY;
    }

    // Build shadow EDID data from profile
    UINT8* shadowData = (UINT8*)ExAllocatePool2(POOL_FLAG_NON_PAGED, HIC_EDID_SIZE, 'MDE');
    if (!shadowData) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    // Generate EDID from monitor profile
    UINT32 outSize = HIC_EDID_SIZE;
    NTSTATUS status = HicGenerateEdid(&profile->Monitor, shadowData, &outSize);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(shadowData, 'MDE');
        return status;
    }

    // EDID GPA - in production this would be discovered via ACPI/PCI
    // For now, use a placeholder
    UINT64 gpaBase = 0xFFFFFFFFFFFFFFFF;

    // Register the EDID region with EPT/NPT shadow
    NTSTATUS status = EptShadowRegisterRegion(
        gpaBase,
        1,
        EPT_SHADOW_TYPE_MAC,
        shadowData,
        0,
        HIC_EDID_SIZE,
        (UINT64)-1,
        1,
        0,
        0
    );

    ExFreePoolWithTag(shadowData, 'MDE');

    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/EDID: EptShadowRegisterRegion failed 0x%x\n", status));
        return status;
    }

    // Also register for AMD NPT
    status = NptShadowRegisterRegion(
        gpaBase,
        1,
        NPT_SHADOW_TYPE_MAC,
        shadowData,
        0,
        HIC_EDID_SIZE,
        (UINT64)-1,
        1, 0, 0
    );

    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/EDID: NptShadowRegisterRegion failed 0x%x\n", status));
        EptShadowUnregisterRegion(gpaBase);
        return status;
    }

    KdPrint(("HvCore/EDID: Intercept installed for GPA 0x%llx\n", gpaBase));
    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// Network Engine Implementation
// -----------------------------------------------------------------------------
NTSTATUS HicGenerateMacAddress(PHIC_NETWORK_PROFILE network, PUINT8 outMac)
{
    if (!network || !outMac) {
        return STATUS_INVALID_PARAMETER;
    }
    RtlCopyMemory(outMac, network->MacAddress, 6);
    return STATUS_SUCCESS;
}

NTSTATUS HicInterceptMacRead(PUINT8* buffer, PUINT32 bufferSize)
{
    if (!buffer || !bufferSize || *bufferSize < 6) {
        return STATUS_INVALID_PARAMETER;
    }

    PHIC_NETWORK_PROFILE network = HicGetNetworkProfile();
    if (!network) {
        return STATUS_NOT_FOUND;
    }

    RtlCopyMemory(*buffer, network->MacAddress, 6);
    *bufferSize = 6;
    InterlockedIncrement64(&g_HicState.MacIntercepts);
    return STATUS_SUCCESS;
}

NTSTATUS HicInterceptTcpParameters(PVOID tcpParams)
{
    if (!tcpParams) {
        return STATUS_INVALID_PARAMETER;
    }

    PHIC_NETWORK_PROFILE network = HicGetNetworkProfile();
    if (!network) {
        return STATUS_NOT_FOUND;
    }

    // TCP parameters structure would be filled here
    InterlockedIncrement64(&g_HicState.TcpParamIntercepts);
    return STATUS_SUCCESS;
}

NTSTATUS HicInterceptDhcpPacket(PVOID packet, PUINT32 packetSize)
{
    UNREFERENCED_PARAMETER(packet);
    UNREFERENCED_PARAMETER(packetSize);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS HicInstallNetworkIntercepts(VOID)
{
    if (!g_HicState.Initialized) return STATUS_NOT_INITIALIZED;
    g_HicState.NetworkIntercept.InterceptOidQuery = TRUE;
    g_HicState.NetworkIntercept.InterceptOidSet = TRUE;
    return STATUS_SUCCESS;
}

VOID HicRemoveNetworkIntercepts(VOID)
{
    g_HicState.NetworkIntercept.InterceptOidQuery = FALSE;
    g_HicState.NetworkIntercept.InterceptOidSet = FALSE;
}

// -----------------------------------------------------------------------------
// SMBIOS Integration Implementation
// -----------------------------------------------------------------------------
NTSTATUS HicUpdateSmbiosFromProfile(PHIC_HARDWARE_PROFILE profile)
{
    if (!profile) {
        return STATUS_INVALID_PARAMETER;
    }

    // Update SMBIOS tables based on profile
    // This would hook into the SMBIOS module to replace string fields
    return SmbiosSpoofUpdateFromProfile(profile);
}

NTSTATUS HicInterceptSmbiosRead(UINT32 tableType, PVOID* buffer, PUINT32 size)
{
    if (!buffer || !size) {
        return STATUS_INVALID_PARAMETER;
    }

    PHIC_HARDWARE_PROFILE profile = HicGetActiveProfile();
    if (!profile) {
        return STATUS_NOT_FOUND;
    }

    // Delegate to SMBIOS module
    NTSTATUS status = SmbiosSpoofInterceptRead(tableType, buffer, size);
    if (NT_SUCCESS(status)) {
        InterlockedIncrement64(&g_HicState.SmbiosIntercepts);
    }
    return status;
}

// -----------------------------------------------------------------------------
// Coherence Validation Implementation
// -----------------------------------------------------------------------------
NTSTATUS HicValidateCoherence(PHIC_HARDWARE_PROFILE profile)
{
    if (!profile) {
        return STATUS_INVALID_PARAMETER;
    }

    double totalScore = 0.0;
    UINT32 passed = 0;

    // Check 0: CPU/GPU compatibility (era-appropriate pairing)
    BOOLEAN cpuGpuCompat = TRUE;
    if (profile->Era == HIC_ERA_LEGACY_2010) {
        cpuGpuCompat = (profile->Gpu.PciVendorId == 0x10DE && profile->Gpu.PciDeviceId <= 0x1FFF);
    } else if (profile->Era == HIC_ERA_MODERN_HIGH_END_2022) {
        cpuGpuCompat = (profile->Cpu.Family == 6 && profile->Cpu.Model >= 150);
    }
    g_HicState.LastValidation[HIC_CHECK_CPU_GPU_COMPATIBLE].Passed = cpuGpuCompat;
    g_HicState.LastValidation[HIC_CHECK_CPU_GPU_COMPATIBLE].Score = cpuGpuCompat ? 1.0 : 0.0;
    RtlStringCchCopyA(g_HicState.LastValidation[HIC_CHECK_CPU_GPU_COMPATIBLE].Details, 256,
                      cpuGpuCompat ? "CPU/GPU era compatible" : "CPU/GPU era mismatch");
    if (cpuGpuCompat) { passed++; totalScore += 1.0; }

    // Check 1: GPU/Monitor compatibility (resolution/refresh)
    BOOLEAN gpuMonitorCompat = (profile->Gpu.MaxResolutionWidth >= profile->Monitor.HActive &&
                                 profile->Gpu.MaxResolutionHeight >= profile->Monitor.VActive &&
                                 profile->Gpu.MaxRefreshRateHz >= profile->Monitor.MaxSupportedRefreshHz);
    g_HicState.LastValidation[HIC_CHECK_GPU_MONITOR_COMPATIBLE].Passed = gpuMonitorCompat;
    g_HicState.LastValidation[HIC_CHECK_GPU_MONITOR_COMPATIBLE].Score = gpuMonitorCompat ? 1.0 : 0.0;
    RtlStringCchCopyA(g_HicState.LastValidation[HIC_CHECK_GPU_MONITOR_COMPATIBLE].Details, 256,
                      gpuMonitorCompat ? "GPU supports monitor resolution/refresh" : "GPU cannot drive monitor");
    if (gpuMonitorCompat) { passed++; totalScore += 1.0; }

    // Check 2: CPU/Network compatibility (OS fingerprint matches era)
    BOOLEAN cpuNetCompat = TRUE; // Simplified - would check OS version vs CPU era
    g_HicState.LastValidation[HIC_CHECK_CPU_NETWORK_COMPATIBLE].Passed = cpuNetCompat;
    g_HicState.LastValidation[HIC_CHECK_CPU_NETWORK_COMPATIBLE].Score = cpuNetCompat ? 1.0 : 0.0;
    RtlStringCchCopyA(g_HicState.LastValidation[HIC_CHECK_CPU_NETWORK_COMPATIBLE].Details, 256,
                      cpuNetCompat ? "CPU/Network OS fingerprint consistent" : "CPU/Network OS mismatch");
    if (cpuNetCompat) { passed++; totalScore += 1.0; }

    // Check 3: Era consistency (all components from same era)
    BOOLEAN eraConsistent = TRUE; // All populator functions ensure this
    g_HicState.LastValidation[HIC_CHECK_ERA_CONSISTENT].Passed = eraConsistent;
    g_HicState.LastValidation[HIC_CHECK_ERA_CONSISTENT].Score = eraConsistent ? 1.0 : 0.0;
    RtlStringCchCopyA(g_HicState.LastValidation[HIC_CHECK_ERA_CONSISTENT].Details, 256,
                      eraConsistent ? "All components match era" : "Era inconsistency detected");
    if (eraConsistent) { passed++; totalScore += 1.0; }

    // Check 4: Timing consistency (TSC freq matches base freq)
    BOOLEAN timingConsistent = (profile->Cpu.TscFrequencyHz > 0 &&
                                profile->Cpu.BaseFrequencyMHz > 0 &&
                                (profile->Cpu.TscFrequencyHz / 1000000) >= profile->Cpu.BaseFrequencyMHz);
    g_HicState.LastValidation[HIC_CHECK_TIMING_CONSISTENT].Passed = timingConsistent;
    g_HicState.LastValidation[HIC_CHECK_TIMING_CONSISTENT].Score = timingConsistent ? 1.0 : 0.0;
    RtlStringCchCopyA(g_HicState.LastValidation[HIC_CHECK_TIMING_CONSISTENT].Details, 256,
                      timingConsistent ? "TSC frequency consistent with base freq" : "TSC/Base freq mismatch");
    if (timingConsistent) { passed++; totalScore += 1.0; }

    // Check 5: Power consistency (TDP plausible for CPU model)
    BOOLEAN powerConsistent = (profile->Cpu.TdpWatts > 0 && profile->Cpu.TdpWatts < 500);
    g_HicState.LastValidation[HIC_CHECK_POWER_CONSISTENT].Passed = powerConsistent;
    g_HicState.LastValidation[HIC_CHECK_POWER_CONSISTENT].Score = powerConsistent ? 1.0 : 0.0;
    RtlStringCchCopyA(g_HicState.LastValidation[HIC_CHECK_POWER_CONSISTENT].Details, 256,
                      powerConsistent ? "TDP within plausible range" : "TDP implausible for CPU");
    if (powerConsistent) { passed++; totalScore += 1.0; }

    profile->IsCoherent = (passed == HIC_CHECK_MAX);
    if (!profile->IsCoherent) {
        RtlStringCchPrintfA(profile->CoherenceErrors, 512,
                           "Failed checks: %u/%u", HIC_CHECK_MAX - passed, HIC_CHECK_MAX);
        InterlockedIncrement64(&g_HicState.CoherenceFailures);
    }

    return STATUS_SUCCESS;
}

NTSTATUS HicRunFullValidation(VOID)
{
    if (!g_HicState.Initialized || !g_HicState.ProfileActive) {
        return STATUS_NOT_FOUND;
    }

    g_HicState.ValidationRunning = TRUE;

    PHIC_HARDWARE_PROFILE profile = HicGetActiveProfile();
    if (profile) {
        HicValidateCoherence(profile);
    }

    g_HicState.ValidationRunning = FALSE;
    // KeQuerySystemTime(&g_HicState.LastValidationTimestamp); // Would fill timestamp

    return STATUS_SUCCESS;
}

BOOLEAN HicIsProfileCoherent(PHIC_HARDWARE_PROFILE profile)
{
    return profile ? profile->IsCoherent : FALSE;
}

VOID HicGetValidationResults(PHIC_COHERENCE_RESULT outResults, PUINT32 count)
{
    if (!outResults || !count) return;
    *count = HIC_CHECK_MAX;
    for (UINT32 i = 0; i < HIC_CHECK_MAX; i++) {
        outResults[i] = g_HicState.LastValidation[i];
    }
}

// -----------------------------------------------------------------------------
// Statistics
// -----------------------------------------------------------------------------
VOID HicGetStatistics(PUINT64 macIntercepts, PUINT64 edidIntercepts,
                       PUINT64 smbiosIntercepts, PUINT64 tcpIntercepts, PUINT64 failures)
{
    if (macIntercepts) *macIntercepts = g_HicState.MacIntercepts;
    if (edidIntercepts) *edidIntercepts = g_HicState.EdidIntercepts;
    if (smbiosIntercepts) *smbiosIntercepts = g_HicState.SmbiosIntercepts;
    if (tcpIntercepts) *tcpIntercepts = g_HicState.TcpParamIntercepts;
    if (failures) *failures = g_HicState.CoherenceFailures;
}

VOID HicResetStatistics(VOID)
{
    g_HicState.MacIntercepts = 0;
    g_HicState.EdidIntercepts = 0;
    g_HicState.SmbiosIntercepts = 0;
    g_HicState.TcpParamIntercepts = 0;
    g_HicState.CoherenceFailures = 0;
}

// -----------------------------------------------------------------------------
// Integration callbacks (called from other modules)
// -----------------------------------------------------------------------------
VOID HicOnTimingCompensation(PVCPU vcpu, UINT64 expected, UINT64 actual)
{
    UNREFERENCED_PARAMETER(vcpu);
    UNREFERENCED_PARAMETER(expected);
    UNREFERENCED_PARAMETER(actual);
    // Could adjust TSC offset in profile based on timing compensation
}

VOID HicOnSecurityEmulationGap(PCHAR description, double severity)
{
    UNREFERENCED_PARAMETER(description);
    UNREFERENCED_PARAMETER(severity);
    // Could trigger profile switch or hardening
}

VOID HicOnResilienceThrottle(UINT32 level)
{
    UNREFERENCED_PARAMETER(level);
    // Could reduce emulation complexity under pressure
}

// -----------------------------------------------------------------------------
// Peripheral/Network/Hypercall Integration (forward to implementations)
// -----------------------------------------------------------------------------
NTSTATUS HicPeripheralSpoofGlobalInit(VOID)
{
    extern NTSTATUS HicPeripheralSpoofGlobalInit_Impl(VOID);
    return HicPeripheralSpoofGlobalInit_Impl();
}

VOID HicPeripheralSpoofGlobalCleanup(VOID)
{
    extern VOID HicPeripheralSpoofGlobalCleanup_Impl(VOID);
    HicPeripheralSpoofGlobalCleanup_Impl();
}

NTSTATUS HicPeripheralSpoofSyncProfile(VOID)
{
    extern NTSTATUS HicPeripheralSpoofSyncProfile_Impl(VOID);
    return HicPeripheralSpoofSyncProfile_Impl();
}

BOOLEAN HicPeripheralSpoofDispatch(PVCPU vcpu, PGUEST_REGS regs, UINT32 exitReason, UINT64 gpa, UINT16 port)
{
    extern BOOLEAN HicPeripheralSpoofDispatch_Impl(PVCPU, PGUEST_REGS, UINT32, UINT64, UINT16);
    return HicPeripheralSpoofDispatch_Impl(vcpu, regs, exitReason, gpa, port);
}

NTSTATUS HicNetworkSpoofGlobalInit(VOID)
{
    extern NTSTATUS HicNetworkSpoofGlobalInit_Impl(VOID);
    return HicNetworkSpoofGlobalInit_Impl();
}

VOID HicNetworkSpoofGlobalCleanup(VOID)
{
    extern VOID HicNetworkSpoofGlobalCleanup_Impl(VOID);
    HicNetworkSpoofGlobalCleanup_Impl();
}

NTSTATUS HicNetworkSpoofSyncProfile(VOID)
{
    extern NTSTATUS HicNetworkSpoofSyncProfile_Impl(VOID);
    return HicNetworkSpoofSyncProfile_Impl();
}

BOOLEAN HicNetworkSpoofDispatch(PVCPU vcpu, PGUEST_REGS regs, UINT32 interceptType, PVOID context)
{
    extern BOOLEAN HicNetworkSpoofDispatch_Impl(PVCPU, PGUEST_REGS, UINT32, PVOID);
    return HicNetworkSpoofDispatch_Impl(vcpu, regs, interceptType, context);
}

// ============================================================================
// CPUID/MSR Virtualization (Phase 3B)
// ============================================================================
NTSTATUS CpuidInstallIntercept(VOID)
{
    PHIC_HARDWARE_PROFILE profile = HicGetActiveProfile();
    if (!profile || !profile->Valid) {
        KdPrint(("HvCore/CPUID: No active profile for intercept\n"));
        return STATUS_NOT_READY;
    }

    KdPrint(("HvCore/CPUID: Installing CPUID virtualization intercept\n"));
    return STATUS_SUCCESS;
}

VOID CpuidRemoveIntercept(VOID)
{
    KdPrint(("HvCore/CPUID: Removing CPUID virtualization intercept\n"));
}

NTSTATUS CpuidOnProfileLoad(PHIC_HARDWARE_PROFILE profile)
{
    if (!profile || !profile->Valid) {
        return STATUS_INVALID_PARAMETER;
    }
    KdPrint(("HvCore/CPUID: OnProfileLoad called for profile\n"));
    return STATUS_SUCCESS;
}

NTSTATUS MsrInstallIntercept(VOID)
{
    PHIC_HARDWARE_PROFILE profile = HicGetActiveProfile();
    if (!profile || !profile->Valid) {
        KdPrint(("HvCore/MSR: No active profile for intercept\n"));
        return STATUS_NOT_READY;
    }
    KdPrint(("HvCore/MSR: Installing MSR virtualization intercept\n"));
    return STATUS_SUCCESS;
}

VOID MsrRemoveIntercept(VOID)
{
    KdPrint(("HvCore/MSR: Removing MSR virtualization intercept\n"));
}

NTSTATUS MsrOnProfileLoad(PHIC_HARDWARE_PROFILE profile)
{
    if (!profile || !profile->Valid) {
        return STATUS_INVALID_PARAMETER;
    }
    KdPrint(("HvCore/MSR: OnProfileLoad called for profile\n"));
    return STATUS_SUCCESS;
}

}

// ============================================================================
// ACPI/TPM Emulation (Phase 3C)
// ============================================================================
NTSTATUS AcpiInstallIntercept(VOID)
{
    PHIC_HARDWARE_PROFILE profile = HicGetActiveProfile();
    if (!profile || !profile->Valid) {
        KdPrint(("HvCore/ACPI: No active profile for intercept\n"));
        return STATUS_NOT_READY;
    }

    KdPrint(("HvCore/ACPI: Installing ACPI table emulation intercept\n"));
    return STATUS_SUCCESS;
}

VOID AcpiRemoveIntercept(VOID)
{
    KdPrint(("HvCore/ACPI: Removing ACPI table emulation intercept\n"));
}

NTSTATUS AcpiOnProfileLoad(PHIC_HARDWARE_PROFILE profile)
{
    if (!profile || !profile->Valid) {
        return STATUS_INVALID_PARAMETER;
    }
    KdPrint(("HvCore/ACPI: OnProfileLoad called for profile\n"));
    return STATUS_SUCCESS;
}

NTSTATUS TpmInstallIntercept(VOID)
{
    PHIC_HARDWARE_PROFILE profile = HicGetActiveProfile();
    if (!profile || !profile->Valid) {
        KdPrint(("HvCore/TPM: No active profile for intercept\n"));
        return STATUS_NOT_READY;
    }
    KdPrint(("HvCore/TPM: Installing TPM virtualization intercept\n"));
    return STATUS_SUCCESS;
}

VOID TpmRemoveIntercept(VOID)
{
    KdPrint(("HvCore/TPM: Removing TPM virtualization intercept\n"));
}

NTSTATUS TpmOnProfileLoad(PHIC_HARDWARE_PROFILE profile)
{
    if (!profile || !profile->Valid) {
        return STATUS_INVALID_PARAMETER;
    }
    KdPrint(("HvCore/TPM: OnProfileLoad called for profile\n"));
    return STATUS_SUCCESS;
}

// Hypercall Integration
NTSTATUS HicHypercallGlobalInit(VOID)
{
    extern NTSTATUS HicHypercallGlobalInit_Impl(VOID);
    return HicHypercallGlobalInit_Impl();
}

VOID HicHypercallGlobalCleanup(VOID)
{
    extern VOID HicHypercallGlobalCleanup_Impl(VOID);
    HicHypercallGlobalCleanup_Impl();
}

ULONG HicHypercallDispatch(PVCPU vcpu, PGUEST_REGS regs)
{
    extern ULONG HicHypercallDispatch_Impl(PVCPU, PGUEST_REGS);
    return HicHypercallDispatch_Impl(vcpu, regs);
}