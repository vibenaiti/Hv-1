// ============================================================================
// hw_discovery.c — P5d: Hardware Target Discovery Engine Implementation
// Non-intrusive async scanner for MAC/PCI/SMBIOS/ACPI targets.
// Integrates with existing physcan/phyread + EptShadowRegisterRegion.
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "hvcore.h"
#include "ept_shadow.h"
#include "hw_discovery.h"

// -----------------------------------------------------------------------------
// Global Engine Instance
// -----------------------------------------------------------------------------
static HW_DISCOVERY_ENGINE g_HwDiscovery = {0};
static PEPT_STATE g_DiscoveryEpt = NULL;

// -----------------------------------------------------------------------------
// Pattern Definitions
// -----------------------------------------------------------------------------

// Common OUI prefixes (first 3 bytes of MAC) for major vendors
// These are used as scan patterns to find MAC addresses in memory
const UINT8 g_MacOuiPatterns[][3] = {
    // Intel
    {0x00, 0x1B, 0x21}, {0x00, 0x1C, 0xC0}, {0x00, 0x1D, 0xE0}, {0x00, 0x1E, 0x67},
    {0x00, 0x21, 0x5A}, {0x00, 0x22, 0x4D}, {0x00, 0x23, 0x14}, {0x00, 0x24, 0xE8},
    {0x00, 0x25, 0x90}, {0x00, 0x26, 0x2D}, {0x00, 0x27, 0x10}, {0x00, 0x15, 0x17},
    {0x00, 0x16, 0x76}, {0x00, 0x17, 0xE8}, {0x00, 0x18, 0xDE}, {0x00, 0x19, 0xB9},
    {0x00, 0x1A, 0x4D}, {0x00, 0x1B, 0x38}, {0x00, 0x1C, 0x23}, {0x00, 0x1D, 0x09},
    // Realtek
    {0x00, 0xE0, 0x4C}, {0x00, 0xE0, 0x52}, {0x00, 0xE0, 0x6D}, {0x00, 0xE0, 0x7E},
    {0x52, 0x54, 0x00}, {0x00, 0x0C, 0x29}, {0x00, 0x1C, 0x42}, {0x00, 0x50, 0x56},
    // Broadcom
    {0x00, 0x10, 0x18}, {0x00, 0x11, 0x43}, {0x00, 0x12, 0x3F}, {0x00, 0x13, 0x72},
    {0x00, 0x14, 0xBF}, {0x00, 0x15, 0xE9}, {0x00, 0x16, 0xCF}, {0x00, 0x17, 0xA4},
    // Qualcomm/Atheros
    {0x00, 0x03, 0x7F}, {0x00, 0x0C, 0xCF}, {0x00, 0x11, 0xF5}, {0x00, 0x13, 0xCE},
    {0x00, 0x15, 0xAF}, {0x00, 0x16, 0xB6}, {0x00, 0x17, 0xC4}, {0x00, 0x18, 0xD3},
    // Generic VMware/VirtualBox/QEMU (for detection)
    {0x00, 0x05, 0x69}, {0x00, 0x0C, 0x29}, {0x00, 0x1C, 0x14}, {0x00, 0x50, 0x56},
    {0x08, 0x00, 0x27}, {0x0A, 0x00, 0x27}, {0x52, 0x54, 0x00},
};
const ULONG g_MacOuiPatternCount = sizeof(g_MacOuiPatterns) / sizeof(g_MacOuiPatterns[0]);

// PCI Config Space common VendorIDs (for correlation)
static const UINT16 g_PciVendorIds[] = {
    0x8086, // Intel
    0x10EC, // Realtek
    0x14E4, // Broadcom
    0x10DE, // NVIDIA
    0x1002, // AMD/ATI
    0x1022, // AMD
    0x1AF4, // VirtIO
    0x15B3, // Mellanox
    0x1D0F, // Amazon
    0x8086, // Intel (duplicate for emphasis)
};
static const ULONG g_PciVendorIdCount = sizeof(g_PciVendorIds) / sizeof(g_PciVendorIds[0]);

// TPM 2.0 specific PCI Vendor/Device IDs
static const struct {
    UINT16 VendorID;
    UINT16 DeviceID;
    const CHAR* Name;
} g_TpmPciIds[] = {
    {0x15D1, 0x9670, "Infineon SLB9670"},
    {0x15D1, 0x9660, "Infineon SLB9660"},
    {0x15D1, 0x9672, "Infineon SLB9672"},
    {0x1050, 0x0050, "STMicroelectronics ST33TPHF2ESPI"},
    {0x1050, 0x0051, "STMicroelectronics ST33TPHF2ESPI"},
    {0x1131, 0x0001, "Nuvoton NCT610xD"},
    {0x1131, 0x0002, "Nuvoton NCT710xD"},
    {0x1014, 0x0001, "IBM TPM 2.0"},
    {0x1014, 0x0002, "IBM TPM 2.0"},
    {0x1317, 0x0001, "Broadcom BCM57xx TPM"},
    {0x17F2, 0x0001, "AMD fTPM (Firmware TPM)"},
    {0x8086, 0x0001, "Intel PTT (Platform Trust Technology)"},
    {0x1002, 0x0001, "AMD fTPM"},
    {0x1022, 0x1420, "AMD fTPM (via PSP)"},
    {0x1022, 0x1421, "AMD fTPM (via PSP)"},
};
static const ULONG g_TpmPciIdCount = sizeof(g_TpmPciIds) / sizeof(g_TpmPciIds[0]);

// -----------------------------------------------------------------------------
// Helper: Cycle Counter
// -----------------------------------------------------------------------------
static FORCEINLINE UINT64 HwDisGetCycles(VOID) {
    return __rdtsc();
}

// -----------------------------------------------------------------------------
// Helper: Check if GPA is within RAM (not MMIO)
// -----------------------------------------------------------------------------
static BOOLEAN HwDisIsGpaInRam(PHW_DISCOVERY_ENGINE engine, UINT64 gpa) {
    if (!g_DiscoveryEpt) return FALSE;
    
    // Walk EPT to check memtype
    UINT64* pte = EptGetPte(g_DiscoveryEpt, gpa);
    if (!pte) return FALSE;  // Not split, check PDE
    
    UINT64* pml4 = (UINT64*)g_DiscoveryEpt->Pml4;
    if (!(pml4[((gpa) >> 39) & 0x1FF] & 1)) return FALSE;
    UINT64* pdpt = (UINT64*)EptPaToVa(g_DiscoveryEpt, pml4[((gpa) >> 39) & 0x1FF] & ~0xFFFULL);
    if (!pdpt || !(pdpt[((gpa) >> 30) & 0x1FF] & 1)) return FALSE;
    UINT64* pd = (UINT64*)EptPaToVa(g_DiscoveryEpt, pdpt[((gpa) >> 30) & 0x1FF] & ~0xFFFULL);
    if (!pd) return FALSE;
    
    UINT64 pde = pd[((gpa) >> 21) & 0x1FF];
    if (pde & (1ULL << 7)) { // Large page
        // Check memtype bits (3:5)
        UINT64 mt = (pde >> 3) & 7;
        return mt == 0; // WB = RAM
    }
    if (pte) {
        UINT64 mt = (*pte >> 3) & 7;
        return mt == 0; // WB = RAM
    }
    return FALSE;
}

// -----------------------------------------------------------------------------
// Helper: Verify target by reading physical memory (phyread equivalent)
// -----------------------------------------------------------------------------
static BOOLEAN HwDisVerifyTarget(PHW_DISCOVERY_ENGINE engine, PHW_TARGET target) {
    // Map physical page and read target data
    PHYSICAL_ADDRESS pa = { .QuadPart = (LONG64)target->Gpa };
    PVOID va = MmMapIoSpace(pa, target->PageCount * PAGE_SIZE, MmNonCached);
    if (!va) return FALSE;
    
    UINT8* base = (UINT8*)va + target->OffsetInPage;
    
    // Verify based on type
    BOOLEAN verified = FALSE;
    switch (target->Type) {
        case HW_DISCOVERY_MAC_ADDRESS: {
            // Check if it looks like a MAC (non-zero, non-broadcast, valid OUI)
            BOOLEAN allZero = TRUE, allFF = TRUE;
            for (int i = 0; i < 6; i++) {
                if (base[i] != 0) allZero = FALSE;
                if (base[i] != 0xFF) allFF = FALSE;
            }
            if (!allZero && !allFF) {
                // Check OUI against known patterns
                for (ULONG i = 0; i < g_MacOuiPatternCount; i++) {
                    if (base[0] == g_MacOuiPatterns[i][0] &&
                        base[1] == g_MacOuiPatterns[i][1] &&
                        base[2] == g_MacOuiPatterns[i][2]) {
                        verified = TRUE;
                        break;
                    }
                }
                // Even if OUI unknown, accept if not all zero/FF
                if (!verified) {
                    verified = TRUE;  // Accept unknown OUI
                }
            }
            break;
        }
        case HW_DISCOVERY_PCI_CONFIG: {
            // Check VendorID at offset 0 (not 0xFFFF = invalid, not 0x0000 = invalid)
            UINT16 vendorId = *(UINT16*)base;
            UINT16 deviceId = *(UINT16*)(base + 2);
            if (vendorId != 0xFFFF && vendorId != 0x0000 && deviceId != 0xFFFF) {
                // Cross-reference with known vendors
                for (ULONG i = 0; i < g_PciVendorIdCount; i++) {
                    if (vendorId == g_PciVendorIds[i]) {
                        verified = TRUE;
                        break;
                    }
                }
                // Accept unknown but valid-looking vendor
                if (!verified) verified = TRUE;
            }
            break;
        }
        case HW_DISCOVERY_SMBIOS_TABLE: {
            // Check SMBIOS structure header (type, length, handle)
            UINT8 type = base[0];
            UINT8 length = base[1];
            if (type <= 41 && length >= 4) {  // Valid SMBIOS types
                verified = TRUE;
            }
            break;
        }
        case HW_DISCOVERY_ACPI_TABLE: {
            // Check ACPI signature (4 chars)
            if (base[0] >= 'A' && base[0] <= 'Z' &&
                base[1] >= 'A' && base[1] <= 'Z' &&
                base[2] >= 'A' && base[2] <= 'Z' &&
                base[3] >= 'A' && base[3] <= 'Z') {
                verified = TRUE;
            }
            break;
        }
    }
    
    MmUnmapIoSpace(va, target->PageCount * PAGE_SIZE);
    return verified;
}

// -----------------------------------------------------------------------------
// MAC Address Discovery: Scan for known OUI patterns in RAM
// -----------------------------------------------------------------------------
static NTSTATUS HwDisScanMacAddresses(PHW_DISCOVERY_ENGINE engine) {
    if (!g_DiscoveryEpt) return STATUS_UNSUCCESSFUL;
    
    PHYSICAL_MEMORY_RANGE* ranges = MmGetPhysicalMemoryRanges();
    if (!ranges) return STATUS_INSUFFICIENT_RESOURCES;
    
    ULONG rangeCount = 0;
    while (ranges[rangeCount].NumberOfBytes.QuadPart != 0) rangeCount++;
    
    // For each OUI pattern, scan RAM
    for (ULONG patternIdx = 0; patternIdx < g_MacOuiPatternCount; patternIdx++) {
        if (engine->ScanPaused) break;
        
        UINT8 pattern[3] = { g_MacOuiPatterns[patternIdx][0],
                             g_MacOuiPatterns[patternIdx][1],
                             g_MacOuiPatterns[patternIdx][2] };
        
        // Scan each RAM range in chunks
        for (ULONG r = 0; r < rangeCount; r++) {
            UINT64 base = (UINT64)ranges[r].BaseAddress.QuadPart;
            UINT64 end = base + (UINT64)ranges[r].NumberOfBytes.QuadPart;
            
            // Scan in chunks (async, yield periodically)
            for (UINT64 offset = 0; offset + 6 <= (end - base); offset += engine->ChunkSizeKB * 1024) {
                UINT64 chunkCycles = HwDisGetCycles();
                UINT64 scanLimit = chunkCycles + engine->MaxCyclesPerChunk;
                
                // Map chunk
                PHYSICAL_ADDRESS pa = { .QuadPart = (LONG64)(base + offset) };
                SIZE_T mapSize = min((ULONG64)(engine->ChunkSizeKB * 1024), end - base - offset);
                PVOID va = MmMapIoSpace(pa, mapSize, MmNonCached);
                if (!va) continue;
                
                UINT8* data = (UINT8*)va;
                for (UINT64 i = 0; i + 5 < mapSize; i++) {
                    // Check for OUI match
                    if (data[i] == pattern[0] && data[i+1] == pattern[1] && data[i+2] == pattern[2]) {
                        UINT64 hitGpa = base + offset + i;
                        UINT64 pageBase = hitGpa & ~0xFFFULL;
                        
                        // Check if already registered
                        BOOLEAN exists = FALSE;
                        KIRQL oldIrql;
                        KeAcquireSpinLock(&engine->TargetLock, &oldIrql);
                        for (ULONG t = 0; t < engine->TargetCount; t++) {
                            if (engine->Targets[t].Gpa == pageBase && 
                                engine->Targets[t].Type == HW_DISCOVERY_MAC_ADDRESS) {
                                exists = TRUE;
                                break;
                            }
                        }
                        KeReleaseSpinLock(&engine->TargetLock, oldIrql);
                        
                        if (exists) continue;
                        
                        // Create target
                        HW_TARGET target = {0};
                        target.Gpa = pageBase;
                        target.PageCount = 1;
                        target.Type = HW_DISCOVERY_MAC_ADDRESS;
                        target.OffsetInPage = hitGpa & 0xFFF;
                        target.TargetSize = 6;
                        target.ScanCycles = HwDisGetCycles() - chunkCycles;
                        
                        // Copy current MAC as baseline
                        RtlCopyMemory(target.SpoofData, data + i, 6);
                        target.SpoofDataLen = 6;
                        
                        // Verify
                        if (HwDisVerifyTarget(engine, &target)) {
                            target.Confirmed = TRUE;
                            
                            // Register for shadowing
                            NTSTATUS status = HwDiscoveryRegisterTarget(engine, &target);
                            if (NT_SUCCESS(status)) {
                                KIRQL oldIrql2;
                                KeAcquireSpinLock(&engine->TargetLock, &oldIrql2);
                                if (engine->TargetCount < 128) {
                                    engine->Targets[engine->TargetCount++] = target;
                                    engine->MacHits++;
                                }
                                KeReleaseSpinLock(&engine->TargetLock, oldIrql2);
                            }
                        }
                    }
                    
                    // Yield check
                    if (HwDisGetCycles() > scanLimit) break;
                }
                
                MmUnmapIoSpace(va, mapSize);
                
                if (HwDisGetCycles() > scanLimit) {
                    KeDelayExecutionThread(KernelMode, FALSE, &(LARGE_INTEGER){.QuadPart = -10000}); // 1ms yield
                }
            }
        }
    }
    
    ExFreePool(ranges);
    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// PCI Config Space Discovery: Scan for PCI config space signatures in MMIO
// -----------------------------------------------------------------------------
static NTSTATUS HwDisScanPciConfig(PHW_DISCOVERY_ENGINE engine) {
    if (!g_DiscoveryEpt) return STATUS_UNSUCCESSFUL;
    
    // PCI Config Space typically at MMIO regions above 4GB
    // We scan known BAR regions for PCI header signatures
    
    PHYSICAL_MEMORY_RANGE* ranges = MmGetPhysicalMemoryRanges();
    if (!ranges) return STATUS_INSUFFICIENT_RESOURCES;
    
    ULONG rangeCount = 0;
    while (ranges[rangeCount].NumberOfBytes.QuadPart != 0) rangeCount++;
    
    // Scan MMIO regions (UC memtype in EPT)
    for (ULONG r = 0; r < rangeCount; r++) {
        if (engine->ScanPaused) break;
        
        UINT64 base = (UINT64)ranges[r].BaseAddress.QuadPart;
        UINT64 end = base + (UINT64)ranges[r].NumberOfBytes.QuadPart;
        
        // Skip low RAM (< 4GB typically), focus on MMIO space
        if (end <= 0x100000000ULL) continue; // Below 4GB
        
        // Scan in chunks
        for (UINT64 offset = 0; offset < (end - base); offset += engine->ChunkSizeKB * 1024) {
            UINT64 chunkCycles = HwDisGetCycles();
            UINT64 scanLimit = chunkCycles + engine->MaxCyclesPerChunk;
            
            PHYSICAL_ADDRESS pa = { .QuadPart = (LONG64)(base + offset) };
            SIZE_T mapSize = min((ULONG64)(engine->ChunkSizeKB * 1024), end - base - offset);
            PVOID va = MmMapIoSpace(pa, mapSize, MmNonCached);
            if (!va) continue;
            
            UINT8* data = (UINT8*)va;
            for (UINT64 i = 0; i + 63 < mapSize; i += 64) { // PCI config space aligned
                // Check for valid PCI header (VendorID != 0xFFFF/0x0000)
                UINT16 vendorId = *(UINT16*)(data + i);
                UINT16 deviceId = *(UINT16*)(data + i + 2);
                UINT8 headerType = data[i + 0x0E];
                
                if (vendorId != 0xFFFF && vendorId != 0x0000 && deviceId != 0xFFFF &&
                    (headerType & 0x7F) <= 1) { // Type 0 (device) or 1 (bridge)
                    
                    UINT64 hitGpa = base + offset + i;
                    UINT64 pageBase = hitGpa & ~0xFFFULL;
                    
                    // Check duplicate
                    BOOLEAN exists = FALSE;
                    KIRQL oldIrql;
                    KeAcquireSpinLock(&engine->TargetLock, &oldIrql);
                    for (ULONG t = 0; t < engine->TargetCount; t++) {
                        if (engine->Targets[t].Gpa == pageBase && 
                            engine->Targets[t].Type == HW_DISCOVERY_PCI_CONFIG) {
                            exists = TRUE;
                            break;
                        }
                    }
                    KeReleaseSpinLock(&engine->TargetLock, oldIrql);
                    if (exists) continue;
                    
                    HW_TARGET target = {0};
                    target.Gpa = pageBase;
                    target.PageCount = 1; // PCI config fits in one page typically
                    target.Type = HW_DISCOVERY_PCI_CONFIG;
                    target.OffsetInPage = hitGpa & 0xFFF;
                    target.TargetSize = 64; // Full 64-byte config header
                    target.ScanCycles = HwDisGetCycles() - chunkCycles;
                    
                    // Copy current PCI config as baseline
                    RtlCopyMemory(target.SpoofData, data + i, min(64, (ULONG)mapSize - i));
                    target.SpoofDataLen = 64;
                    


                    
                    if (HwDisVerifyTarget(engine, &target)) {
                        target.Confirmed = TRUE;
                        NTSTATUS status = HwDiscoveryRegisterTarget(engine, &target);
                        if (NT_SUCCESS(status)) {
                            KIRQL oldIrql2;
                            KeAcquireSpinLock(&engine->TargetLock, &oldIrql2);
                            if (engine->TargetCount < 128) {
                                engine->Targets[engine->TargetCount++] = target;
                                engine->PciHits++;
                            }
                            KeReleaseSpinLock(&engine->TargetLock, oldIrql2);
                        }
                    }
                }
                
                if (HwDisGetCycles() > scanLimit) break;
            }
            
            MmUnmapIoSpace(va, mapSize);
            
            if (HwDisGetCycles() > scanLimit) {
                KeDelayExecutionThread(KernelMode, FALSE, &(LARGE_INTEGER){.QuadPart = -10000});
            }
        }
    }
    
    ExFreePool(ranges);
    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// TPM Device Discovery: Scan PCI config space for known TPM vendor/device IDs
// -----------------------------------------------------------------------------
static NTSTATUS HwDisScanTpmDevices(PHW_DISCOVERY_ENGINE engine) {
    if (!g_DiscoveryEpt) return STATUS_UNSUCCESSFUL;

    // Reuse the PCI config scan results - TPM devices appear as PCI devices
    // with specific VendorID/DeviceID combinations
    // We already scan all PCI config space, so we can just check our targets
    // for TPM-specific IDs and promote them

    KIRQL oldIrql;
    KeAcquireSpinLock(&engine->TargetLock, &oldIrql);

    for (ULONG t = 0; t < engine->TargetCount; t++) {
        if (engine->Targets[t].Type == HW_DISCOVERY_PCI_CONFIG) {
            // Check if this PCI device matches a known TPM
            UINT16 vendorId = *(UINT16*)&engine->Targets[t].SpoofData[0];
            UINT16 deviceId = *(UINT16*)&engine->Targets[t].SpoofData[2];

            for (ULONG i = 0; i < g_TpmPciIdCount; i++) {
                if (vendorId == g_TpmPciIds[i].VendorID && deviceId == g_TpmPciIds[i].DeviceID) {
                    // Found a TPM device! Promote to TPM type
                    engine->Targets[t].Type = HW_DISCOVERY_TPM_DEVICE;
                    engine->Targets[t].TargetSize = 4096; // Full MMIO region (5 localities * 4KB)
                    engine->Targets[t].SpoofDataLen = 64; // Keep PCI config + TPM-specific data
                    engine->TpmHits++;
                    KdPrint(("HwDiscovery: Found TPM device at GPA 0x%llX: %s (VID=0x%04X DID=0x%04X)\n",
                             engine->Targets[t].Gpa, g_TpmPciIds[i].Name, vendorId, deviceId));
                    break;
                }
            }
        }
    }

    KeReleaseSpinLock(&engine->TargetLock, oldIrql);
    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// SMBIOS Discovery: Scan for _SM_/_SM3_ entry points and table structures
// -----------------------------------------------------------------------------
static NTSTATUS HwDisScanSmbios(PHW_DISCOVERY_ENGINE engine) {
    if (!g_DiscoveryEpt) return STATUS_UNSUCCESSFUL;
    
    // SMBIOS tables typically in F-segment (0xF0000-0xFFFFF) or high memory (EFI)
    // Scan known regions
    static const UINT64 SmbiosSearchRegions[] = {
        0xF0000,    // Legacy F-segment
        0xE0000,    // E-segment
        0x100000,   // 1MB boundary (EFI)
        0x1000000,  // 16MB
    };
    
    // Also scan all RAM for _SM3_ (64-bit entry point)
    PHYSICAL_MEMORY_RANGE* ranges = MmGetPhysicalMemoryRanges();
    if (!ranges) return STATUS_INSUFFICIENT_RESOURCES;
    
    ULONG rangeCount = 0;
    while (ranges[rangeCount].NumberOfBytes.QuadPart != 0) rangeCount++;
    
    // Scan for entry points
    for (ULONG r = 0; r < rangeCount; r++) {
        if (engine->ScanPaused) break;
        
        UINT64 base = (UINT64)ranges[r].BaseAddress.QuadPart;
        UINT64 end = base + (UINT64)ranges[r].NumberOfBytes.QuadPart;
        
        // Only search below 4GB for 32-bit entry, full range for 64-bit
        UINT64 searchEnd = min(end, 0x100000000ULL);
        
        for (UINT64 offset = 0; offset < (searchEnd - base); offset += engine->ChunkSizeKB * 1024) {
            UINT64 chunkCycles = HwDisGetCycles();
            UINT64 scanLimit = chunkCycles + engine->MaxCyclesPerChunk;
            
            PHYSICAL_ADDRESS pa = { .QuadPart = (LONG64)(base + offset) };
            SIZE_T mapSize = min((ULONG64)(engine->ChunkSizeKB * 1024), searchEnd - base - offset);
            PVOID va = MmMapIoSpace(pa, mapSize, MmNonCached);
            if (!va) continue;
            
            UINT8* data = (UINT8*)va;
            for (UINT64 i = 0; i + 16 < mapSize; i += 16) { // 16-byte aligned entry points
                // Check _SM_ (32-bit)
                if (data[i] == '_' && data[i+1] == 'S' && data[i+2] == 'M' && data[i+3] == '_') {
                    // Validate checksum (byte 5)
                    UINT8 checksum = 0;
                    for (int c = 0; c < 20; c++) checksum += data[i + c];
                    if (checksum == 0) {
                        UINT64 hitGpa = base + offset + i;
                        UINT64 pageBase = hitGpa & ~0xFFFULL;
                        
                        BOOLEAN exists = FALSE;
                        KIRQL oldIrql;
                        KeAcquireSpinLock(&engine->TargetLock, &oldIrql);
                        for (ULONG t = 0; t < engine->TargetCount; t++) {
                            if (engine->Targets[t].Gpa == pageBase && 
                                engine->Targets[t].Type == HW_DISCOVERY_SMBIOS_TABLE) {
                                exists = TRUE; break;
                            }
                        }
                        KeReleaseSpinLock(&engine->TargetLock, oldIrql);
                        if (exists) continue;
                        
                        HW_TARGET target = {0};
                        target.Gpa = pageBase;
                        target.PageCount = 1;
                        target.Type = HW_DISCOVERY_SMBIOS_TABLE;
                        target.OffsetInPage = hitGpa & 0xFFF;
                        target.TargetSize = 20; // Entry point size
                        target.ScanCycles = HwDisGetCycles() - chunkCycles;
                        RtlCopyMemory(target.SpoofData, data + i, 20);
                        target.SpoofDataLen = 20;
                        
                        if (HwDisVerifyTarget(engine, &target)) {
                            target.Confirmed = TRUE;
                            NTSTATUS status = HwDiscoveryRegisterTarget(engine, &target);
                            if (NT_SUCCESS(status)) {
                                KIRQL oldIrql2;
                                KeAcquireSpinLock(&engine->TargetLock, &oldIrql2);
                                if (engine->TargetCount < 128) {
                                    engine->Targets[engine->TargetCount++] = target;
                                    engine->SmbiosHits++;
                                }
                                KeReleaseSpinLock(&engine->TargetLock, oldIrql2);
                            }
                        }
                    }
                }
                
                // Check _SM3_ (64-bit)
                if (data[i] == '_' && data[i+1] == 'S' && data[i+2] == 'M' && 
                    data[i+3] == '3' && data[i+4] == '_') {
                    UINT8 checksum = 0;
                    for (int c = 0; c < 24; c++) checksum += data[i + c];
                    if (checksum == 0) {
                        UINT64 hitGpa = base + offset + i;
                        UINT64 pageBase = hitGpa & ~0xFFFULL;
                        
                        BOOLEAN exists = FALSE;
                        KIRQL oldIrql;
                        KeAcquireSpinLock(&engine->TargetLock, &oldIrql);
                        for (ULONG t = 0; t < engine->TargetCount; t++) {
                            if (engine->Targets[t].Gpa == pageBase && 
                                engine->Targets[t].Type == HW_DISCOVERY_SMBIOS_TABLE) {
                                exists = TRUE; break;
                            }
                        }
                        KeReleaseSpinLock(&engine->TargetLock, oldIrql);
                        if (exists) continue;
                        
                        HW_TARGET target = {0};
                        target.Gpa = pageBase;
                        target.PageCount = 1;
                        target.Type = HW_DISCOVERY_SMBIOS_TABLE;
                        target.OffsetInPage = hitGpa & 0xFFF;
                        target.TargetSize = 24;
                        target.ScanCycles = HwDisGetCycles() - chunkCycles;
                        RtlCopyMemory(target.SpoofData, data + i, 24);
                        target.SpoofDataLen = 24;
                        
                        if (HwDisVerifyTarget(engine, &target)) {
                            target.Confirmed = TRUE;
                            NTSTATUS status = HwDiscoveryRegisterTarget(engine, &target);
                            if (NT_SUCCESS(status)) {
                                KIRQL oldIrql2;
                                KeAcquireSpinLock(&engine->TargetLock, &oldIrql2);
                                if (engine->TargetCount < 128) {
                                    engine->Targets[engine->TargetCount++] = target;
                                    engine->SmbiosHits++;
                                }
                                KeReleaseSpinLock(&engine->TargetLock, oldIrql2);
                            }
                        }
                    }
                }
                
                if (HwDisGetCycles() > scanLimit) break;
            }
            
            MmUnmapIoSpace(va, mapSize);
            if (HwDisGetCycles() > scanLimit) {
                KeDelayExecutionThread(KernelMode, FALSE, &(LARGE_INTEGER){.QuadPart = -10000});
            }
        }
    }
    
    ExFreePool(ranges);
    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// ACPI Discovery: Scan for RSDP/XSDT/FADT signatures
// -----------------------------------------------------------------------------
static NTSTATUS HwDisScanAcpi(PHW_DISCOVERY_ENGINE engine) {
    if (!g_DiscoveryEpt) return STATUS_UNSUCCESSFUL;
    
    PHYSICAL_MEMORY_RANGE* ranges = MmGetPhysicalMemoryRanges();
    if (!ranges) return STATUS_INSUFFICIENT_RESOURCES;
    
    ULONG rangeCount = 0;
    while (ranges[rangeCount].NumberOfBytes.QuadPart != 0) rangeCount++;
    
    // ACPI RSDP in EBDA (0x400-0x500) or high memory (EFI)
    // XSDT/FADT/etc referenced from RSDP
    
    for (ULONG r = 0; r < rangeCount; r++) {
        if (engine->ScanPaused) break;
        
        UINT64 base = (UINT64)ranges[r].BaseAddress.QuadPart;
        UINT64 end = base + (UINT64)ranges[r].NumberOfBytes.QuadPart;
        
        // Search below 1MB (EBDA) and full range for EFI RSDP
        UINT64 searchEnd = (base < 0x100000) ? min(end, 0x100000ULL) : end;
        
        for (UINT64 offset = 0; offset < (searchEnd - base); offset += engine->ChunkSizeKB * 1024) {
            UINT64 chunkCycles = HwDisGetCycles();
            UINT64 scanLimit = chunkCycles + engine->MaxCyclesPerChunk;
            
            PHYSICAL_ADDRESS pa = { .QuadPart = (LONG64)(base + offset) };
            SIZE_T mapSize = min((ULONG64)(engine->ChunkSizeKB * 1024), searchEnd - base - offset);
            PVOID va = MmMapIoSpace(pa, mapSize, MmNonCached);
            if (!va) continue;
            
            UINT8* data = (UINT8*)va;
            for (UINT64 i = 0; i + 8 < mapSize; i += 16) { // 16-byte aligned
                // RSDP "RSD PTR "
                if (data[i] == 'R' && data[i+1] == 'S' && data[i+2] == 'D' && 
                    data[i+3] == ' ' && data[i+4] == 'P' && data[i+5] == 'T' &&
                    data[i+6] == 'R' && data[i+7] == ' ') {
                    
                    // Validate checksum (first 20 bytes for v1, 36 for v2)
                    UINT8 checksum = 0;
                    UINT8 len = (data[i+15] == 0) ? 20 : 36; // Revision byte at offset 15
                    for (int c = 0; c < len; c++) checksum += data[i + c];
                    if (checksum == 0) {
                        UINT64 hitGpa = base + offset + i;
                        UINT64 pageBase = hitGpa & ~0xFFFULL;
                        
                        BOOLEAN exists = FALSE;
                        KIRQL oldIrql;
                        KeAcquireSpinLock(&engine->TargetLock, &oldIrql);
                        for (ULONG t = 0; t < engine->TargetCount; t++) {
                            if (engine->Targets[t].Gpa == pageBase && 
                                engine->Targets[t].Type == HW_DISCOVERY_ACPI_TABLE) {
                                exists = TRUE; break;
                            }
                        }
                        KeReleaseSpinLock(&engine->TargetLock, oldIrql);
                        if (exists) continue;
                        
                        HW_TARGET target = {0};
                        target.Gpa = pageBase;
                        target.PageCount = 1;
                        target.Type = HW_DISCOVERY_ACPI_TABLE;
                        target.OffsetInPage = hitGpa & 0xFFF;
                        target.TargetSize = len;
                        target.ScanCycles = HwDisGetCycles() - chunkCycles;
                        RtlCopyMemory(target.SpoofData, data + i, len);
                        target.SpoofDataLen = len;
                        
                        if (HwDisVerifyTarget(engine, &target)) {
                            target.Confirmed = TRUE;
                            NTSTATUS status = HwDiscoveryRegisterTarget(engine, &target);
                            if (NT_SUCCESS(status)) {
                                KIRQL oldIrql2;
                                KeAcquireSpinLock(&engine->TargetLock, &oldIrql2);
                                if (engine->TargetCount < 128) {
                                    engine->Targets[engine->TargetCount++] = target;
                                    engine->AcpiHits++;
                                }
                                KeReleaseSpinLock(&engine->TargetLock, oldIrql2);
                            }
                        }
                    }
                }
                
                if (HwDisGetCycles() > scanLimit) break;
            }
            
            MmUnmapIoSpace(va, mapSize);
            if (HwDisGetCycles() > scanLimit) {
                KeDelayExecutionThread(KernelMode, FALSE, &(LARGE_INTEGER){.QuadPart = -10000});
            }
        }
    }
    
    ExFreePool(ranges);
    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// Worker Thread: Async Scan Loop
// -----------------------------------------------------------------------------
static VOID HwDiscoveryScannerThread(PVOID context) {
    PHW_DISCOVERY_ENGINE engine = (PHW_DISCOVERY_ENGINE)context;
    
    while (engine->ScanActive) {
        if (engine->ScanPaused) {
            KeDelayExecutionThread(KernelMode, FALSE, &(LARGE_INTEGER){.QuadPart = -10000000}); // 1s
            continue;
        }
        
        NTSTATUS status = STATUS_SUCCESS;
        
        // Phase 1: MAC Address
        engine->ScanPhase = 1;
        status = HwDisScanMacAddresses(engine);
        if (!NT_SUCCESS(status) || engine->ScanPaused) break;
        
        // Phase 2: PCI Config
        engine->ScanPhase = 2;
        status = HwDisScanPciConfig(engine);
        if (!NT_SUCCESS(status) || engine->ScanPaused) break;
        
        // Phase 3: SMBIOS
        engine->ScanPhase = 3;
        status = HwDisScanSmbios(engine);
        if (!NT_SUCCESS(status) || engine->ScanPaused) break;
        
        // Phase 4: ACPI
                engine->ScanPhase = 4;
                status = HwDisScanAcpi(engine);
                if (!NT_SUCCESS(status) || engine->ScanPaused) break;

                // Phase 5: TPM Device (PCI-based)
                engine->ScanPhase = 5;
                status = HwDisScanTpmDevices(engine);
                if (!NT_SUCCESS(status) || engine->ScanPaused) break;

                // Scan complete
                engine->ScanPhase = 6;
        KeSetEvent(&engine->ScanCompleteEvent, 0, FALSE);
        
        // Wait for re-scan interval or stop signal
        LARGE_INTEGER dueTime;
        dueTime.QuadPart = -(LONG64)engine->RescanIntervalMs * 10000; // 100ns units
        KeWaitForSingleObject(&engine->ScanCompleteEvent, Executive, KernelMode, FALSE, &dueTime);
        KeClearEvent(&engine->ScanCompleteEvent);
    }
    
    engine->ScanActive = FALSE;
    PsTerminateSystemThread(STATUS_SUCCESS);
}

// -----------------------------------------------------------------------------
// Public API Implementation
// -----------------------------------------------------------------------------

NTSTATUS HwDiscoveryInitInternal(PHW_DISCOVERY_ENGINE engine, PEPT_STATE ept) {
    if (!engine || !ept) return STATUS_INVALID_PARAMETER;
    
    RtlZeroMemory(engine, sizeof(*engine));
    g_DiscoveryEpt = ept;
    
    // Initialize sync primitives
    KeInitializeSpinLock(&engine->TargetLock);
    KeInitializeEvent(&engine->ScanCompleteEvent, NotificationEvent, FALSE);
    KeInitializeTimer(&engine->ScanTimer);
    KeInitializeDpc(&engine->ScanDpc, NULL, NULL);
    
    // Default scan parameters
    engine->ChunkSizeKB = 64;          // 64KB per chunk
    engine->MaxCyclesPerChunk = 50000; // ~50K cycles per chunk
    engine->RescanIntervalMs = 300000; // 5 minutes
    
    // Pre-populate patterns
    for (ULONG i = 0; i < HW_DISCOVERY_MAX; i++) {
        engine->Patterns[i].MaxHits = 32;
    }
    
    // Create scanner thread
    HANDLE threadHandle;
    NTSTATUS status = PsCreateSystemThread(&threadHandle, THREAD_ALL_ACCESS, NULL, NULL, NULL, 
                                            HwDiscoveryScannerThread, engine);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    
    status = ObReferenceObjectByHandle(threadHandle, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, 
                                        (PVOID*)&engine->ScannerThread, NULL);
    ZwClose(threadHandle);
    
    if (!NT_SUCCESS(status)) return status;
    
    engine->ScanActive = TRUE;
    return STATUS_SUCCESS;
}

NTSTATUS HwDiscoveryStartScan(PHW_DISCOVERY_ENGINE engine) {
    if (!engine || engine->ScanActive) return STATUS_INVALID_PARAMETER;
    
    engine->ScanPaused = FALSE;
    engine->ScanPhase = 1;
    KeClearEvent(&engine->ScanCompleteEvent);
    return STATUS_SUCCESS;
}

VOID HwDiscoveryStopScan(PHW_DISCOVERY_ENGINE engine) {
    if (!engine) return;
    engine->ScanPaused = TRUE;
    engine->ScanActive = FALSE;
    
    if (engine->ScannerThread) {
        KeWaitForSingleObject(engine->ScannerThread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(engine->ScannerThread);
        engine->ScannerThread = NULL;
    }
}

NTSTATUS HwDiscoveryRegisterTarget(PHW_DISCOVERY_ENGINE engine, PHW_TARGET target) {
    if (!engine || !target || !target->Confirmed) return STATUS_INVALID_PARAMETER;
    if (target->Registered) return STATUS_ALREADY_REGISTERED;
    
    // Special handling for TPM devices - register MMIO with TPM Mask module
    if (target->Type == HW_DISCOVERY_TPM_DEVICE) {
        // The TPM target GPA is the PCI config space, we need to find the MMIO BAR
        // For now, register with EPT Shadow Manager for the PCI config space
        // The MMIO region registration happens separately via IOCTL when user provides it
    }
    
    // Register with EPT Shadow Manager
    NTSTATUS status = EptShadowRegisterRegion(
        target->Gpa,
        target->PageCount,
        (EPT_SHADOW_TYPE)target->Type,
        target->SpoofData,
        target->OffsetInPage,
        target->SpoofDataLen,
        0,  // maxHits = 0 (unlimited)
        1,  // allowRead = 1 (intercept reads)
        0,  // allowWrite = 0
        0   // allowExec = 0
    );
    if (!NT_SUCCESS(status)) {
        KdPrint(("HwDiscovery: EptShadowRegisterRegion failed 0x%X for GPA 0x%llX\n", status, target->Gpa));
        return status;
    }
    
    // Region registered successfully - the region ID is not returned by EptShadowRegisterRegion
    // We'll track it internally if needed, for now just mark as registered
    target->Registered = TRUE;
    
    KdPrint(("HwDiscovery: Registered target type=%d GPA=0x%llX\n", 
             target->Type, target->Gpa));
    
    return STATUS_SUCCESS;
}

ULONG HwDiscoveryGetTargets(PHW_DISCOVERY_ENGINE engine, HW_DISCOVERY_TYPE type, 
                            PHW_TARGET outTargets, ULONG maxTargets) {
    if (!engine || !outTargets || maxTargets == 0) return 0;
    
    ULONG count = 0;
    KIRQL oldIrql;
    KeAcquireSpinLock(&engine->TargetLock, &oldIrql);
    
    for (ULONG i = 0; i < engine->TargetCount && count < maxTargets; i++) {
        if (engine->Targets[i].Type == type && engine->Targets[i].Confirmed) {
            outTargets[count++] = engine->Targets[i];
        }
    }
    
    KeReleaseSpinLock(&engine->TargetLock, oldIrql);
    return count;
}

VOID HwDiscoverySetChunkSize(PHW_DISCOVERY_ENGINE engine, UINT32 kb) {
    if (engine && kb >= 4 && kb <= 1024) engine->ChunkSizeKB = kb;
}

VOID HwDiscoverySetMaxCycles(PHW_DISCOVERY_ENGINE engine, UINT32 cycles) {
    if (engine && cycles >= 1000 && cycles <= 1000000) engine->MaxCyclesPerChunk = cycles;
}

VOID HwDiscoverySetRescanInterval(PHW_DISCOVERY_ENGINE engine, UINT32 ms) {
    if (engine && ms >= 10000) engine->RescanIntervalMs = ms; // Min 10s
}

NTSTATUS HwDiscoveryRescanType(PHW_DISCOVERY_ENGINE engine, HW_DISCOVERY_TYPE type) {
    if (!engine) return STATUS_INVALID_PARAMETER;
    
    // For now, trigger full re-scan (could be optimized to single type)
    engine->ScanPhase = (LONG)type + 1;
    KeSetEvent(&engine->ScanCompleteEvent, 0, FALSE);
    return STATUS_SUCCESS;
}

VOID HwDiscoveryDumpTargets(PHW_DISCOVERY_ENGINE engine) {
    if (!engine) return;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&engine->TargetLock, &oldIrql);
    
    KdPrint(("=== HW Discovery Targets (%lu total) ===\n", engine->TargetCount));
    for (ULONG i = 0; i < engine->TargetCount; i++) {
        PHW_TARGET t = &engine->Targets[i];
        KdPrint(("  [%lu] Type=%d GPA=0x%llX Pages=%u Off=0x%X Size=%u Confirmed=%d Reg=%d Id=%u\n",
                 i, t->Type, t->Gpa, t->PageCount, t->OffsetInPage, t->TargetSize,
                 t->Confirmed, t->Registered, t->ShadowRegionId));
    }
    
    KdPrint(("Stats: MAC=%u PCI=%u SMBIOS=%u ACPI=%u TPM=%u Scanned=%llu MB Cycles=%llu\n",
             engine->MacHits, engine->PciHits, engine->SmbiosHits, engine->AcpiHits, engine->TpmHits,
             engine->TotalScannedBytes / (1024*1024), engine->TotalScanCycles));
    
    KeReleaseSpinLock(&engine->TargetLock, oldIrql);
}

// -----------------------------------------------------------------------------
// IOCTL Interface (for user-mode control via hvctl)
// -----------------------------------------------------------------------------

// IOCTL codes (add to hvcore.h)
// #define IOCTL_HV_HW_DISCOVERY_START      CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA20, METHOD_BUFFERED, FILE_WRITE_DATA)
// #define IOCTL_HV_HW_DISCOVERY_STOP       CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA21, METHOD_BUFFERED, FILE_WRITE_DATA)
// #define IOCTL_HV_HW_DISCOVERY_GET_TARGETS CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA22, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_HW_DISCOVERY_CONFIG     CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA23, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_HW_DISCOVERY_RESCAN     CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA24, METHOD_BUFFERED, FILE_WRITE_DATA)

// Forward declaration for driver.c integration
NTSTATUS HwDiscoveryIoctl(PHW_DISCOVERY_ENGINE engine, ULONG code, PVOID inBuf, ULONG inLen, PVOID outBuf, ULONG outLen, PULONG retLen);

// ============================================================================
// Legacy API Wrappers (for backward compatibility with driver.c)
// ============================================================================

NTSTATUS HwDiscoveryInit(PVOID* engineOut, PEPT_STATE ept)
{
    return HwDiscoveryInitInternal((PHW_DISCOVERY_ENGINE*)&g_HwDiscovery, ept);
}

VOID HwDiscoveryCleanup(PVOID engine)
{
    // Engine is static, just stop scanning
    HwDiscoveryStopScan(&g_HwDiscovery);
}

NTSTATUS HwDiscoveryStartScan(PVOID engine)
{
    return HwDiscoveryStartScan(&g_HwDiscovery);
}

VOID HwDiscoveryStopScan(PVOID engine)
{
    HwDiscoveryStopScan(&g_HwDiscovery);
}

NTSTATUS HwDiscoveryGetTargets(PVOID engine, HV_HW_DISCOVERY_TYPE type, PHV_HW_TARGET out, ULONG max, PULONG count)
{
    if (!engine || !out || !count || max == 0)
        return STATUS_INVALID_PARAMETER;
    
    // Convert internal type to public type
    HW_DISCOVERY_TYPE internalType = (HW_DISCOVERY_TYPE)type;
    
    // Convert internal targets to public format
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_HwDiscovery.TargetLock, &oldIrql);
    
    ULONG found = 0;
    for (ULONG i = 0; i < g_HwDiscovery.TargetCount && found < max; i++) {
        if (g_HwDiscovery.Targets[i].Type == internalType && g_HwDiscovery.Targets[i].Confirmed) {
            PHW_TARGET src = &g_HwDiscovery.Targets[i];
            PHV_HW_TARGET dst = &out[found];
            
            dst->Gpa = src->Gpa;
            dst->PageCount = src->PageCount;
            dst->Type = (HV_HW_DISCOVERY_TYPE)src->Type;
            RtlCopyMemory(dst->SpoofData, src->SpoofData, min(src->SpoofDataLen, 64));
            dst->SpoofDataLen = src->SpoofDataLen;
            dst->OffsetInPage = src->OffsetInPage;
            dst->TargetSize = src->TargetSize;
            dst->Confirmed = src->Confirmed;
            dst->Registered = src->Registered;
            dst->ShadowRegionId = src->ShadowRegionId;
            
            found++;
        }
    }
    
    *count = found;
    KeReleaseSpinLock(&g_HwDiscovery.TargetLock, oldIrql);
    
    return STATUS_SUCCESS;
}

NTSTATUS HwDiscoveryConfigure(PVOID engine, PHV_HW_DISCOVERY_CONFIG cfg)
{
    if (!engine || !cfg)
        return STATUS_INVALID_PARAMETER;
    
    if (cfg->ChunkSizeKB)
        HwDiscoverySetChunkSize(&g_HwDiscovery, cfg->ChunkSizeKB);
    if (cfg->MaxCyclesPerChunk)
        HwDiscoverySetMaxCycles(&g_HwDiscovery, cfg->MaxCyclesPerChunk);
    if (cfg->RescanIntervalMs)
        HwDiscoverySetRescanInterval(&g_HwDiscovery, cfg->RescanIntervalMs);
    
    return STATUS_SUCCESS;
}

NTSTATUS HwDiscoveryRescanType(PVOID engine, HV_HW_DISCOVERY_TYPE type)
{
    return HwDiscoveryRescanType(&g_HwDiscovery, (HW_DISCOVERY_TYPE)type);
}

VOID HwDiscoveryDumpTargets(PVOID engine)
{
    HwDiscoveryDumpTargets(&g_HwDiscovery);
}

#endif // HW_DISCOVERY_C