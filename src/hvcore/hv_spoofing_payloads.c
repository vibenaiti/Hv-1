// ============================================================================


// ============================================================================
#include "hv_spoofing_payloads.h"
#include "hv_spoofing_engine.h"
#include "ept_shadow.h"
#include "hv_interceptor.h"
#include "hw_discovery.h"

#include <ntstrsafe.h>

// ============================================================================
// Global State Instances
// ============================================================================
SMBIOS_SPOOF_STATE g_SmbiosSpoofState = {0};
STORAGE_SPOOF_STATE g_StorageSpoofState = {0};
NIC_SPOOF_STATE g_NicSpoofState = {0};
CPU_DEEP_SPOOF_STATE g_CpuDeepSpoofState = {0};

// ============================================================================

// ============================================================================
NTSTATUS SmbiosSpoofInit(VOID)
{
    if (g_SmbiosSpoofState.Initialized) return STATUS_SUCCESS;
    
    KeInitializeSpinLock(&g_SmbiosSpoofState.Lock);
    g_SmbiosSpoofState.Initialized = TRUE;
    g_SmbiosSpoofState.Enabled = TRUE;
    
    // Default SMBIOS table location (can be overridden by discovery)
    g_SmbiosSpoofState.SmbiosTableGpa = 0x77862000ULL;  // Default from hardware_identity.c
    g_SmbiosSpoofState.SmbiosTablePages = 1;
    
    // Allocate shadow page
    g_SmbiosSpoofState.ShadowVa = ExAllocatePool2(POOL_FLAG_NON_PAGED, PAGE_SIZE, HV_TAG_SHADOW);
    if (!g_SmbiosSpoofState.ShadowVa) {
        g_SmbiosSpoofState.Initialized = FALSE;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(g_SmbiosSpoofState.ShadowVa, PAGE_SIZE);
    
    // Map original SMBIOS table
    g_SmbiosSpoofState.OriginalVa = MmMapIoSpace(
        (PHYSICAL_ADDRESS){.QuadPart = g_SmbiosSpoofState.SmbiosTableGpa},
        PAGE_SIZE,
        MmNonCached
    );
    
    if (!g_SmbiosSpoofState.OriginalVa) {
        ExFreePoolWithTag(g_SmbiosSpoofState.ShadowVa, HV_TAG_SHADOW);
        g_SmbiosSpoofState.Initialized = FALSE;
        return STATUS_UNSUCCESSFUL;
    }
    
    // Copy original to shadow
    RtlCopyMemory(g_SmbiosSpoofState.ShadowVa, g_SmbiosSpoofState.OriginalVa, PAGE_SIZE);
    
    // Setup EPT shadow for the SMBIOS region
    EptShadowSetRegion(g_SmbiosSpoofState.SmbiosTableGpa, g_SmbiosSpoofState.SmbiosTablePages, 
                       g_SmbiosSpoofState.ShadowVa, TRUE);
    
    KdPrint(("HvCore: SMBIOS Spoofing initialized at GPA 0x%llx\n", g_SmbiosSpoofState.SmbiosTableGpa));
    return STATUS_SUCCESS;
}

VOID SmbiosSpoofCleanup(VOID)
{
    if (!g_SmbiosSpoofState.Initialized) return;
    
    KIRQL irql;
    KeAcquireSpinLock(&g_SmbiosSpoofState.Lock, &irql);
    
    if (g_SmbiosSpoofState.OriginalVa) {
        MmUnmapIoSpace(g_SmbiosSpoofState.OriginalVa, PAGE_SIZE);
        g_SmbiosSpoofState.OriginalVa = NULL;
    }
    
    if (g_SmbiosSpoofState.ShadowVa) {
        ExFreePoolWithTag(g_SmbiosSpoofState.ShadowVa, HV_TAG_SHADOW);
        g_SmbiosSpoofState.ShadowVa = NULL;
    }
    
    EptShadowClearRegion(g_SmbiosSpoofState.SmbiosTableGpa);
    
    g_SmbiosSpoofState.Enabled = FALSE;
    g_SmbiosSpoofState.Initialized = FALSE;
    g_SmbiosSpoofState.EntryCount = 0;
    RtlZeroMemory(g_SmbiosSpoofState.Entries, sizeof(g_SmbiosSpoofState.Entries));
    RtlZeroMemory(g_SmbiosSpoofState.StringBuffer, sizeof(g_SmbiosSpoofState.StringBuffer));
    g_SmbiosSpoofState.StringBufferUsed = 0;
    
    KeReleaseSpinLock(&g_SmbiosSpoofState.Lock, irql);
    
    KdPrint(("HvCore: SMBIOS Spoofing cleaned up\n"));
}

static PUCHAR SmbiosAddString(PUCHAR strTable, PUCHAR strTableEnd, PCSTR str)
{
    if (!str || *str == '\0') {
        *strTable = 0;
        return strTable + 1;
    }
    
    SIZE_T len = strlen(str);
    if (strTable + len + 1 >= strTableEnd) return NULL;
    
    RtlCopyMemory(strTable, str, len);
    strTable[len] = 0;
    return strTable + len + 1;
}

VOID SmbiosSpoofGenerateTables(PVOID buffer, UINT32* size)
{
    if (!buffer || !size) return;
    
    KIRQL irql;
    KeAcquireSpinLock(&g_SmbiosSpoofState.Lock, &irql);
    
    if (!g_SmbiosSpoofState.Enabled || g_SmbiosSpoofState.EntryCount == 0) {
        // Return original tables
        RtlCopyMemory(buffer, g_SmbiosSpoofState.OriginalVa, *size);
        KeReleaseSpinLock(&g_SmbiosSpoofState.Lock, irql);
        return;
    }
    
    PUCHAR dst = (PUCHAR)buffer;
    PUCHAR dstEnd = dst + *size;
    PUCHAR strTable = dst + 0x1000;  // String table after structure area
    PUCHAR strTableEnd = dstEnd;
    

    for (UINT32 i = 0; i < g_SmbiosSpoofState.EntryCount; i++) {
        PSMBIOS_SPOOF_ENTRY entry = &g_SmbiosSpoofState.Entries[i];
        if (!entry->Active) continue;
        
        // Check space
        if (dst + 4 >= strTable) break;
        
        // SMBIOS header (4 bytes: Type, Length, Handle)
        *dst++ = entry->TableType;
        *dst++ = 0; // Length placeholder, will fix up
        *(PUSHORT)dst = entry->Handle;
        dst += 2;
        
        PUCHAR structStart = dst - 4;
        
        switch (entry->TableType) {
            case HIC_SMBIOS_TYPE_SYSTEM_INFO: {
                // Type 1: System Information (27h bytes + strings)
                *dst++ = 0x1B; // Length (fixed part)
                *dst++ = entry->SystemInfo.WakeUpType;
                
                // Strings (indices into string table)
                PUCHAR strPtr;
                
                strPtr = SmbiosAddString(strTable, strTableEnd, entry->SystemInfo.Manufacturer);
                if (!strPtr) break;
                *dst++ = (UINT8)(strPtr - strTable);
                strTable = strPtr;
                
                strPtr = SmbiosAddString(strTable, strTableEnd, entry->SystemInfo.ProductName);
                if (!strPtr) break;
                *dst++ = (UINT8)(strPtr - strTable);
                strTable = strPtr;
                
                strPtr = SmbiosAddString(strTable, strTableEnd, entry->SystemInfo.Version);
                if (!strPtr) break;
                *dst++ = (UINT8)(strPtr - strTable);
                strTable = strPtr;
                
                strPtr = SmbiosAddString(strTable, strTableEnd, entry->SystemInfo.SerialNumber);
                if (!strPtr) break;
                *dst++ = (UINT8)(strPtr - strTable);
                strTable = strPtr;
                
                // UUID (16 bytes)
                if (dst + 16 >= strTable) break;
                RtlCopyMemory(dst, entry->SystemInfo.Uuid, 16);
                dst += 16;
                
                strPtr = SmbiosAddString(strTable, strTableEnd, entry->SystemInfo.SKUNumber);
                if (!strPtr) break;
                *dst++ = (UINT8)(strPtr - strTable);
                strTable = strPtr;
                
                strPtr = SmbiosAddString(strTable, strTableEnd, entry->SystemInfo.Family);
                if (!strPtr) break;
                *dst++ = (UINT8)(strPtr - strTable);
                strTable = strPtr;
                
                // Double-null termination
                *strTable++ = 0;
                break;
            }
            case HIC_SMBIOS_TYPE_BASEBOARD_INFO: {
                // Type 2: Baseboard Information
                *dst++ = 0x0F; // Length
                
                PUCHAR strPtr;
                strPtr = SmbiosAddString(strTable, strTableEnd, entry->BaseboardInfo.Manufacturer);
                if (!strPtr) break;
                *dst++ = (UINT8)(strPtr - strTable);
                strTable = strPtr;
                
                strPtr = SmbiosAddString(strTable, strTableEnd, entry->BaseboardInfo.ProductName);
                if (!strPtr) break;
                *dst++ = (UINT8)(strPtr - strTable);
                strTable = strPtr;
                
                strPtr = SmbiosAddString(strTable, strTableEnd, entry->BaseboardInfo.Version);
                if (!strPtr) break;
                *dst++ = (UINT8)(strPtr - strTable);
                strTable = strPtr;
                
                strPtr = SmbiosAddString(strTable, strTableEnd, entry->BaseboardInfo.SerialNumber);
                if (!strPtr) break;
                *dst++ = (UINT8)(strPtr - strTable);
                strTable = strPtr;
                
                strPtr = SmbiosAddString(strTable, strTableEnd, entry->BaseboardInfo.AssetTag);
                if (!strPtr) break;
                *dst++ = (UINT8)(strPtr - strTable);
                strTable = strPtr;
                
                *dst++ = entry->BaseboardInfo.FeatureFlags;
                
                strPtr = SmbiosAddString(strTable, strTableEnd, entry->BaseboardInfo.LocationInChassis);
                if (!strPtr) break;
                *dst++ = (UINT8)(strPtr - strTable);
                strTable = strPtr;
                
                *(PUSHORT)dst = entry->BaseboardInfo.ChassisHandle;
                dst += 2;
                *dst++ = entry->BaseboardInfo.BoardType;
                *(PUSHORT)dst = entry->BaseboardInfo.NumberOfContainedHandles;
                dst += 2;
                
                *strTable++ = 0;
                break;
            }
            case HIC_SMBIOS_TYPE_PROCESSOR_INFO: {
                // Type 4: Processor Information
                *dst++ = 0x2A; // Length (varies)
                
                PUCHAR strPtr;
                strPtr = SmbiosAddString(strTable, strTableEnd, entry->ProcessorInfo.SocketDesignation);
                if (!strPtr) break;
                *dst++ = (UINT8)(strPtr - strTable);
                strTable = strPtr;
                
                *dst++ = entry->ProcessorInfo.ProcessorType;
                *dst++ = entry->ProcessorInfo.ProcessorFamily;
                
                strPtr = SmbiosAddString(strTable, strTableEnd, entry->ProcessorInfo.Manufacturer);
                if (!strPtr) break;
                *dst++ = (UINT8)(strPtr - strTable);
                strTable = strPtr;
                
                *(PUINT64)dst = entry->ProcessorInfo.ProcessorId;
                dst += 8;
                
                strPtr = SmbiosAddString(strTable, strTableEnd, entry->ProcessorInfo.Version);
                if (!strPtr) break;
                *dst++ = (UINT8)(strPtr - strTable);
                strTable = strPtr;
                
                *dst++ = entry->ProcessorInfo.Voltage;
                *(PUSHORT)dst = entry->ProcessorInfo.ExternalClock;
                dst += 2;
                *(PUSHORT)dst = entry->ProcessorInfo.MaxSpeed;
                dst += 2;
                *(PUSHORT)dst = entry->ProcessorInfo.CurrentSpeed;
                dst += 2;
                *dst++ = entry->ProcessorInfo.Status;
                *dst++ = entry->ProcessorInfo.ProcessorUpgrade;
                *(PUSHORT)dst = entry->ProcessorInfo.L1CacheHandle; dst += 2;
                *(PUSHORT)dst = entry->ProcessorInfo.L2CacheHandle; dst += 2;
                *(PUSHORT)dst = entry->ProcessorInfo.L3CacheHandle; dst += 2;
                
                strPtr = SmbiosAddString(strTable, strTableEnd, entry->ProcessorInfo.SerialNumber);
                if (!strPtr) break;
                *dst++ = (UINT8)(strPtr - strTable);
                strTable = strPtr;
                
                strPtr = SmbiosAddString(strTable, strTableEnd, entry->ProcessorInfo.AssetTag);
                if (!strPtr) break;
                *dst++ = (UINT8)(strPtr - strTable);
                strTable = strPtr;
                
                strPtr = SmbiosAddString(strTable, strTableEnd, entry->ProcessorInfo.PartNumber);
                if (!strPtr) break;
                *dst++ = (UINT8)(strPtr - strTable);
                strTable = strPtr;
                
                *dst++ = entry->ProcessorInfo.CoreCount;
                *dst++ = entry->ProcessorInfo.CoreEnabled;
                *dst++ = entry->ProcessorInfo.ThreadCount;
                *(PUSHORT)dst = entry->ProcessorInfo.ProcessorCharacteristics; dst += 2;
                *(PUSHORT)dst = entry->ProcessorInfo.ProcessorFamily2; dst += 2;
                *(PUSHORT)dst = entry->ProcessorInfo.CoreCount2; dst += 2;
                *(PUSHORT)dst = entry->ProcessorInfo.CoreEnabled2; dst += 2;
                *(PUSHORT)dst = entry->ProcessorInfo.ThreadCount2; dst += 2;
                
                *strTable++ = 0;
                break;
            }
            default:
                // Copy from original for unsupported types
                break;
        }
        
        // Fix up length
        UINT8 length = (UINT8)(dst - structStart - 2);
        structStart[1] = length;
    }
    
    // String table already built
    // Double-null at end
    *strTable++ = 0;
    
    *size = (UINT32)(strTable - (PUCHAR)buffer);
    
    KeReleaseSpinLock(&g_SmbiosSpoofState.Lock, irql);
}

BOOLEAN SmbiosSpoofHandleEptViolation(PVCPU vcpu, PGUEST_REGS regs, UINT64 gpa, UINT64 qual)
{
    if (!g_SmbiosSpoofState.Enabled || !g_SmbiosSpoofState.Initialized) return FALSE;
    
    UINT64 relGpa = gpa - g_SmbiosSpoofState.SmbiosTableGpa;
    if (relGpa >= (g_SmbiosSpoofState.SmbiosTablePages * PAGE_SIZE)) return FALSE;
    
    InterlockedIncrement64(&g_SmbiosSpoofState.EptViolations);
    
    // Redirect to shadow page
    PUCHAR shadowPtr = (PUCHAR)g_SmbiosSpoofState.ShadowVa + relGpa;
    
    // For reads: serve from shadow
    // For writes: trap and ignore (or log)
    BOOLEAN isWrite = (qual & (1ULL << 1)) != 0;
    
    if (!isWrite) {
        InterlockedIncrement64(&g_SmbiosSpoofState.ReadIntercepts);
        // The EPT shadow mechanism handles the read redirection automatically
        return TRUE; // Handled by EPT shadow
    } else {
        InterlockedIncrement64(&g_SmbiosSpoofState.WriteIntercepts);
        // Write to SMBIOS - ignore silently (read-only)
        return TRUE; // Consumed
    }
}

NTSTATUS SmbiosSpoofAddEntry(UINT32 profileIndex, PSMBIOS_SPOOF_ENTRY entry)
{
    UNREFERENCED_PARAMETER(profileIndex);
    
    if (!g_SmbiosSpoofState.Initialized) return STATUS_UNSUCCESSFUL;
    if (g_SmbiosSpoofState.EntryCount >= 64) return STATUS_BUFFER_TOO_SMALL;
    
    KIRQL irql;
    KeAcquireSpinLock(&g_SmbiosSpoofState.Lock, &irql);
    
    RtlCopyMemory(&g_SmbiosSpoofState.Entries[g_SmbiosSpoofState.EntryCount], entry, sizeof(SMBIOS_SPOOF_ENTRY));
    g_SmbiosSpoofState.Entries[g_SmbiosSpoofState.EntryCount].Active = TRUE;
    g_SmbiosSpoofState.EntryCount++;
    
    KeReleaseSpinLock(&g_SmbiosSpoofState.Lock, irql);
    return STATUS_SUCCESS;
}

// ============================================================================

// ============================================================================
NTSTATUS StorageSpoofInit(VOID)
{
    if (g_StorageSpoofState.Initialized) return STATUS_SUCCESS;
    
    KeInitializeSpinLock(&g_StorageSpoofState.Lock);
    g_StorageSpoofState.Initialized = TRUE;
    g_StorageSpoofState.Enabled = TRUE;
    g_StorageSpoofState.PciConfigInterceptEnabled = TRUE;
    
    // Allocate data buffer for identify commands
    g_StorageSpoofState.Entries[0].ShadowVa = ExAllocatePool2(POOL_FLAG_NON_PAGED, NVME_IDENTIFY_SIZE * 2, HV_TAG_SHADOW);
    if (!g_StorageSpoofState.Entries[0].ShadowVa) {
        g_StorageSpoofState.Initialized = FALSE;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(g_StorageSpoofState.Entries[0].ShadowVa, NVME_IDENTIFY_SIZE * 2);
    
    KdPrint(("HvCore: Storage Spoofing (NVMe/SATA) initialized\n"));
    return STATUS_SUCCESS;
}

VOID StorageSpoofCleanup(VOID)
{
    if (!g_StorageSpoofState.Initialized) return;
    
    KIRQL irql;
    KeAcquireSpinLock(&g_StorageSpoofState.Lock, &irql);
    
    for (UINT32 i = 0; i < g_StorageSpoofState.EntryCount; i++) {
        if (g_StorageSpoofState.Entries[i].ShadowVa) {
            ExFreePoolWithTag(g_StorageSpoofState.Entries[i].ShadowVa, HV_TAG_SHADOW);
            g_StorageSpoofState.Entries[i].ShadowVa = NULL;
        }
    }
    
    g_StorageSpoofState.Enabled = FALSE;
    g_StorageSpoofState.Initialized = FALSE;
    g_StorageSpoofState.EntryCount = 0;
    RtlZeroMemory(g_StorageSpoofState.Entries, sizeof(g_StorageSpoofState.Entries));
    
    KeReleaseSpinLock(&g_StorageSpoofState.Lock, irql);
    
    KdPrint(("HvCore: Storage Spoofing cleaned up\n"));
}

VOID StorageSpoofGenerateNvmeIdentify(PVOID buffer, BOOLEAN isController, UINT32 nsid)
{
    if (!buffer) return;
    
    KIRQL irql;
    KeAcquireSpinLock(&g_StorageSpoofState.Lock, &irql);
    
    if (!g_StorageSpoofState.Enabled || g_StorageSpoofState.EntryCount == 0) {
        KeReleaseSpinLock(&g_StorageSpoofState.Lock, irql);
        return;
    }
    
    PSTORAGE_SPOOF_ENTRY entry = &g_StorageSpoofState.Entries[0]; // First active entry
    
    if (isController && entry->NvmeControllerValid) {
        RtlCopyMemory(buffer, &entry->NvmeController, NVME_IDENTIFY_SIZE);
        InterlockedIncrement64(&g_StorageSpoofState.IdentifyIntercepts);
    } else if (!isController && nsid < entry->NamespaceCount && entry->Namespaces[nsid].Nsze != 0) {
        RtlCopyMemory(buffer, &entry->Namespaces[nsid], NVME_IDENTIFY_SIZE);
        InterlockedIncrement64(&g_StorageSpoofState.IdentifyIntercepts);
    }
    
    KeReleaseSpinLock(&g_StorageSpoofState.Lock, irql);
}

BOOLEAN StorageSpoofHandlePciConfigRead(PVCPU vcpu, UINT8 bus, UINT8 device, UINT8 function, UINT8 offset, UINT32* outValue, UINT32 width)
{
    UNREFERENCED_PARAMETER(vcpu);
    
    if (!g_StorageSpoofState.Enabled || !g_StorageSpoofState.PciConfigInterceptEnabled) return FALSE;
    
    // Only intercept our target controller
    // In real implementation, we'd check bus/device/function against discovered target
    
    KIRQL irql;
    KeAcquireSpinLock(&g_StorageSpoofState.Lock, &irql);
    
    if (g_StorageSpoofState.EntryCount > 0) {
        PSTORAGE_SPOOF_ENTRY entry = &g_StorageSpoofState.Entries[0];
        
        switch (offset) {
            case 0x00: // Vendor ID + Device ID
                if (width == 4) {
                    *outValue = (entry->NvmeController.Ssvid << 16) | entry->NvmeController.Vid;
                } else if (width == 2) {
                    *outValue = entry->NvmeController.Vid;
                }
                InterlockedIncrement64(&g_StorageSpoofState.IdentifyIntercepts);
                KeReleaseSpinLock(&g_StorageSpoofState.Lock, irql);
                return TRUE;
            case 0x02: // Device ID (if 16-bit read)
                if (width == 2) {
                    *outValue = (entry->NvmeController.Ssvid << 16) | entry->NvmeController.Vid;
                }
                break;
            case 0x2C: // Subsystem Vendor ID + Subsystem ID
                if (width == 4) {
                    // Would need subsystem IDs in the entry
                }
                break;
        }
    }
    
    KeReleaseSpinLock(&g_StorageSpoofState.Lock, irql);
    return FALSE;
}

BOOLEAN StorageSpoofHandleIoCommand(PVCPU vcpu, UINT64 gpa, UINT64 qual)
{
    UNREFERENCED_PARAMETER(vcpu);
    UNREFERENCED_PARAMETER(gpa);
    UNREFERENCED_PARAMETER(qual);
    
    // Handle NVMe admin commands (Identify, SMART, Firmware)
    // This would hook into the NVMe command processing
    return FALSE;
}

BOOLEAN StorageSpoofHandleEptViolation(PVCPU vcpu, PGUEST_REGS regs, UINT64 gpa, UINT64 qual)
{
    UNREFERENCED_PARAMETER(vcpu);
    UNREFERENCED_PARAMETER(regs);
    UNREFERENCED_PARAMETER(gpa);
    UNREFERENCED_PARAMETER(qual);
    
    // Handle EPT violations on data buffers for identify commands
    if (!g_StorageSpoofState.Enabled) return FALSE;
    
    InterlockedIncrement64(&g_StorageSpoofState.EptViolations);
    return FALSE; // Not handled by default
}

// ============================================================================

// ============================================================================
NTSTATUS NicSpoofInit(VOID)
{
    if (g_NicSpoofState.Initialized) return STATUS_SUCCESS;
    
    KeInitializeSpinLock(&g_NicSpoofState.Lock);
    g_NicSpoofState.Initialized = TRUE;
    g_NicSpoofState.Enabled = TRUE;
    g_NicSpoofState.NdisInterceptEnabled = TRUE;
    
    KdPrint(("HvCore: NIC Spoofing (MAC/PCI/NDIS) initialized\n"));
    return STATUS_SUCCESS;
}

VOID NicSpoofCleanup(VOID)
{
    if (!g_NicSpoofState.Initialized) return;
    
    KIRQL irql;
    KeAcquireSpinLock(&g_NicSpoofState.Lock, &irql);
    
    g_NicSpoofState.Enabled = FALSE;
    g_NicSpoofState.Initialized = FALSE;
    g_NicSpoofState.EntryCount = 0;
    RtlZeroMemory(g_NicSpoofState.Entries, sizeof(g_NicSpoofState.Entries));
    
    KeReleaseSpinLock(&g_NicSpoofState.Lock, irql);
    
    KdPrint(("HvCore: NIC Spoofing cleaned up\n"));
}

BOOLEAN NicSpoofHandlePciConfigRead(PVCPU vcpu, UINT8 bus, UINT8 device, UINT8 function, UINT8 offset, UINT32* outValue, UINT32 width)
{
    UNREFERENCED_PARAMETER(vcpu);
    UNREFERENCED_PARAMETER(bus);
    UNREFERENCED_PARAMETER(device);
    UNREFERENCED_PARAMETER(function);
    
    if (!g_NicSpoofState.Enabled) return FALSE;
    
    KIRQL irql;
    KeAcquireSpinLock(&g_NicSpoofState.Lock, &irql);
    
    if (g_NicSpoofState.EntryCount > 0) {
        PNIC_SPOOF_ENTRY entry = &g_NicSpoofState.Entries[0];
        
        switch (offset) {
            case 0x00: // Vendor ID + Device ID
                if (width == 4) {
                    *outValue = (entry->SubVendorId << 16) | entry->VendorId;
                } else if (width == 2) {
                    *outValue = entry->VendorId;
                }
                InterlockedIncrement64(&entry->PciConfigIntercepts);
                KeReleaseSpinLock(&g_NicSpoofState.Lock, irql);
                return TRUE;
            case 0x2C: // Subsystem Vendor ID + Subsystem ID
                if (width == 4) {
                    *outValue = (entry->SubSystemId << 16) | entry->SubVendorId;
                }
                InterlockedIncrement64(&entry->PciConfigIntercepts);
                KeReleaseSpinLock(&g_NicSpoofState.Lock, irql);
                return TRUE;
            case 0x08: // Revision ID + Class Code
                if (width == 4) {
                    *outValue = (entry->ClassCode[2] << 24) | (entry->ClassCode[1] << 16) | (entry->ClassCode[0] << 8) | entry->RevisionId;
                }
                InterlockedIncrement64(&entry->PciConfigIntercepts);
                KeReleaseSpinLock(&g_NicSpoofState.Lock, irql);
                return TRUE;
        }
    }
    
    KeReleaseSpinLock(&g_NicSpoofState.Lock, irql);
    return FALSE;
}

BOOLEAN NicSpoofHandleMacRead(PVCPU vcpu, PUINT8 macBuffer, UINT32 bufferSize)
{
    UNREFERENCED_PARAMETER(vcpu);
    
    if (!g_NicSpoofState.Enabled || bufferSize < 6) return FALSE;
    
    KIRQL irql;
    KeAcquireSpinLock(&g_NicSpoofState.Lock, &irql);
    
    if (g_NicSpoofState.EntryCount > 0) {
        PNIC_SPOOF_ENTRY entry = &g_NicSpoofState.Entries[0];
        if (entry->MacCount > 0) {
            RtlCopyMemory(macBuffer, entry->CurrentMac, 6);
            InterlockedIncrement64(&entry->MacIntercepts);
            KeReleaseSpinLock(&g_NicSpoofState.Lock, irql);
            return TRUE;
        }
    }
    
    KeReleaseSpinLock(&g_NicSpoofState.Lock, irql);
    return FALSE;
}

BOOLEAN NicSpoofHandleOidQuery(PVCPU vcpu, UINT32 oid, PVOID buffer, UINT32* bufferSize)
{
    UNREFERENCED_PARAMETER(vcpu);
    
    if (!g_NicSpoofState.Enabled) return FALSE;
    
    KIRQL irql;
    KeAcquireSpinLock(&g_NicSpoofState.Lock, &irql);
    
    if (g_NicSpoofState.EntryCount > 0) {
        PNIC_SPOOF_ENTRY entry = &g_NicSpoofState.Entries[0];
        
        switch (oid) {
            case 0x01010101: // OID_802_3_CURRENT_ADDRESS
            case 0x01010102: // OID_802_3_PERMANENT_ADDRESS
                if (*bufferSize >= 6) {
                    RtlCopyMemory(buffer, entry->CurrentMac, 6);
                    *bufferSize = 6;
                    InterlockedIncrement64(&entry->OidQueryIntercepts);
                    KeReleaseSpinLock(&g_NicSpoofState.Lock, irql);
                    return TRUE;
                }
                break;
            case 0x00010106: // OID_GEN_LINK_SPEED
                if (*bufferSize >= 4) {
                    *(PUINT32)buffer = 1000000000; // 1 Gbps
                    *bufferSize = 4;
                    InterlockedIncrement64(&entry->OidQueryIntercepts);
                    KeReleaseSpinLock(&g_NicSpoofState.Lock, irql);
                    return TRUE;
                }
                break;
            case 0x00010107: // OID_GEN_VENDOR_DESCRIPTION
                if (*bufferSize >= strlen(entry->DriverName) + 1) {
                    strcpy((PSTR)buffer, entry->DriverName);
                    *bufferSize = (UINT32)strlen(entry->DriverName) + 1;
                    InterlockedIncrement64(&entry->OidQueryIntercepts);
                    KeReleaseSpinLock(&g_NicSpoofState.Lock, irql);
                    return TRUE;
                }
                break;
        }
    }
    
    KeReleaseSpinLock(&g_NicSpoofState.Lock, irql);
    return FALSE;
}

// ============================================================================

// ============================================================================
NTSTATUS CpuDeepSpoofInit(VOID)
{
    if (g_CpuDeepSpoofState.Initialized) return STATUS_SUCCESS;
    
    KeInitializeSpinLock(&g_CpuDeepSpoofState.Lock);
    g_CpuDeepSpoofState.Initialized = TRUE;
    g_CpuDeepSpoofState.Enabled = TRUE;
    
    KdPrint(("HvCore: CPU Deep Spoofing initialized\n"));
    return STATUS_SUCCESS;
}

VOID CpuDeepSpoofCleanup(VOID)
{
    if (!g_CpuDeepSpoofState.Initialized) return;
    
    KIRQL irql;
    KeAcquireSpinLock(&g_CpuDeepSpoofState.Lock, &irql);
    
    g_CpuDeepSpoofState.Enabled = FALSE;
    g_CpuDeepSpoofState.Initialized = FALSE;
    g_CpuDeepSpoofState.EntryCount = 0;
    RtlZeroMemory(g_CpuDeepSpoofState.Entries, sizeof(g_CpuDeepSpoofState.Entries));
    RtlZeroMemory(&g_CpuDeepSpoofState.CpuidDeep, sizeof(g_CpuDeepSpoofState.CpuidDeep));
    
    KeReleaseSpinLock(&g_CpuDeepSpoofState.Lock, irql);
    
    KdPrint(("HvCore: CPU Deep Spoofing cleaned up\n"));
}

BOOLEAN CpuDeepSpoofHandleMsrRead(PVCPU vcpu, UINT32 msrIndex, UINT64* outValue)
{
    UNREFERENCED_PARAMETER(vcpu);
    
    if (!g_CpuDeepSpoofState.Enabled) return FALSE;
    
    KIRQL irql;
    KeAcquireSpinLock(&g_CpuDeepSpoofState.Lock, &irql);
    
    for (UINT32 i = 0; i < g_CpuDeepSpoofState.EntryCount; i++) {
        PCPU_DEEP_SPOOF_ENTRY entry = &g_CpuDeepSpoofState.Entries[i];
        if (!entry->Active || !entry->InterceptRead || entry->MsrIndex != msrIndex) continue;
        
        *outValue = entry->SpoofValue;
        
        // Apply validation constraints
        if (entry->ValidMask) {
            *outValue &= entry->ValidMask;
        }
        
        InterlockedIncrement64(&g_CpuDeepSpoofState.MsrReadIntercepts);
        KeReleaseSpinLock(&g_CpuDeepSpoofState.Lock, irql);
        return TRUE;
    }
    
    KeReleaseSpinLock(&g_CpuDeepSpoofState.Lock, irql);
    return FALSE;
}

BOOLEAN CpuDeepSpoofHandleMsrWrite(PVCPU vcpu, UINT32 msrIndex, UINT64 value)
{
    UNREFERENCED_PARAMETER(vcpu);
    
    if (!g_CpuDeepSpoofState.Enabled) return FALSE;
    
    KIRQL irql;
    KeAcquireSpinLock(&g_CpuDeepSpoofState.Lock, &irql);
    
    for (UINT32 i = 0; i < g_CpuDeepSpoofState.EntryCount; i++) {
        PCPU_DEEP_SPOOF_ENTRY entry = &g_CpuDeepSpoofState.Entries[i];
        if (!entry->Active || !entry->InterceptWrite || entry->MsrIndex != msrIndex) continue;
        
        // Validate write
        if (entry->ValidMask && (value & ~entry->ValidMask)) {
            KeReleaseSpinLock(&g_CpuDeepSpoofState.Lock, irql);
            return FALSE; // Invalid bits set
        }
        
        if (value < entry->MinValidValue || value > entry->MaxValidValue) {
            KeReleaseSpinLock(&g_CpuDeepSpoofState.Lock, irql);
            return FALSE; // Out of range
        }
        
        entry->OriginalValue = value; // Track what guest tried to write
        InterlockedIncrement64(&g_CpuDeepSpoofState.MsrWriteIntercepts);
        KeReleaseSpinLock(&g_CpuDeepSpoofState.Lock, irql);
        return TRUE; // Consumed (we don't actually write to real MSR)
    }
    
    KeReleaseSpinLock(&g_CpuDeepSpoofState.Lock, irql);
    return FALSE;
}

VOID CpuDeepSpoofHandleCpuid(PVCPU vcpu, PGUEST_REGS regs)
{
    UNREFERENCED_PARAMETER(vcpu);
    
    if (!g_CpuDeepSpoofState.Enabled) return;
    
    UINT32 leaf = (UINT32)regs->Rax;
    UINT32 subleaf = (UINT32)regs->Rcx;
    
    KIRQL irql;
    KeAcquireSpinLock(&g_CpuDeepSpoofState.Lock, &irql);
    
    UINT32 out[4] = { regs->Rax, regs->Rbx, regs->Rcx, regs->Rdx };
    
    switch (leaf) {
        case 0x16: // Processor Frequency Information
            if (g_CpuDeepSpoofState.CpuidDeep.Leaf16Active) {
                out[0] = g_CpuDeepSpoofState.CpuidDeep.BaseFrequencyMHz;
                out[1] = g_CpuDeepSpoofState.CpuidDeep.MaxFrequencyMHz;
                out[2] = g_CpuDeepSpoofState.CpuidDeep.BusFrequencyMHz;
                out[3] = 0;
                InterlockedIncrement64(&g_CpuDeepSpoofState.CpuidIntercepts);
            }
            break;
            
        case 0x17: // Processor SoC Vendor Information
            if (g_CpuDeepSpoofState.CpuidDeep.Leaf17Active) {
                // Vendor ID in EBX, ECX, EDX (12 chars)
                CHAR* vendor = g_CpuDeepSpoofState.CpuidDeep.SocVendor;
                out[1] = *(PUINT32)vendor;
                out[2] = *(PUINT32)(vendor + 4);
                out[3] = *(PUINT32)(vendor + 8);
                out[0] = (g_CpuDeepSpoofState.CpuidDeep.SocStepping << 16) | 
                         *(PUSHORT)g_CpuDeepSpoofState.CpuidDeep.SocType;
                InterlockedIncrement64(&g_CpuDeepSpoofState.CpuidIntercepts);
            }
            break;
            
        case 0x40000000: // Hypervisor CPUID leaf
            if (g_CpuDeepSpoofState.CpuidDeep.HypervisorLeavesActive) {

                CHAR* hvVendor = g_CpuDeepSpoofState.CpuidDeep.HypervisorVendor;
                out[1] = *(PUINT32)hvVendor;
                out[2] = *(PUINT32)(hvVendor + 4);
                out[3] = *(PUINT32)(hvVendor + 8);
                out[0] = g_CpuDeepSpoofState.CpuidDeep.HypervisorInterface;
                InterlockedIncrement64(&g_CpuDeepSpoofState.CpuidIntercepts);
            }
            break;
    }
    
    regs->Rax = out[0];
    regs->Rbx = out[1];
    regs->Rcx = out[2];
    regs->Rdx = out[3];
    
    KeReleaseSpinLock(&g_CpuDeepSpoofState.Lock, irql);
}

VOID CpuDeepSpoofSetCpuidLeaf16(UINT16 base, UINT16 max, UINT16 bus)
{
    KIRQL irql;
    KeAcquireSpinLock(&g_CpuDeepSpoofState.Lock, &irql);
    
    g_CpuDeepSpoofState.CpuidDeep.Leaf16Active = TRUE;
    g_CpuDeepSpoofState.CpuidDeep.BaseFrequencyMHz = base;
    g_CpuDeepSpoofState.CpuidDeep.MaxFrequencyMHz = max;
    g_CpuDeepSpoofState.CpuidDeep.BusFrequencyMHz = bus;
    
    KeReleaseSpinLock(&g_CpuDeepSpoofState.Lock, irql);
}

VOID CpuDeepSpoofSetCpuidLeaf17(const CHAR* vendor, const CHAR* type, UINT16 stepping)
{
    KIRQL irql;
    KeAcquireSpinLock(&g_CpuDeepSpoofState.Lock, &irql);
    
    g_CpuDeepSpoofState.CpuidDeep.Leaf17Active = TRUE;
    if (vendor) strncpy_s(g_CpuDeepSpoofState.CpuidDeep.SocVendor, sizeof(g_CpuDeepSpoofState.CpuidDeep.SocVendor), vendor, _TRUNCATE);
    if (type) strncpy_s(g_CpuDeepSpoofState.CpuidDeep.SocType, sizeof(g_CpuDeepSpoofState.CpuidDeep.SocType), type, _TRUNCATE);
    g_CpuDeepSpoofState.CpuidDeep.SocStepping = stepping;
    
    KeReleaseSpinLock(&g_CpuDeepSpoofState.Lock, irql);
}

VOID CpuDeepSpoofSetHypervisorId(const CHAR* vendor, UINT32 interface)
{
    KIRQL irql;
    KeAcquireSpinLock(&g_CpuDeepSpoofState.Lock, &irql);
    
    g_CpuDeepSpoofState.CpuidDeep.HypervisorLeavesActive = TRUE;
    if (vendor) strncpy_s(g_CpuDeepSpoofState.CpuidDeep.HypervisorVendor, sizeof(g_CpuDeepSpoofState.CpuidDeep.HypervisorVendor), vendor, _TRUNCATE);
    else strcpy_s(g_CpuDeepSpoofState.CpuidDeep.HypervisorVendor, sizeof(g_CpuDeepSpoofState.CpuidDeep.HypervisorVendor), "GenuineIntel");
    g_CpuDeepSpoofState.CpuidDeep.HypervisorInterface = interface;
    
    KeReleaseSpinLock(&g_CpuDeepSpoofState.Lock, irql);
}

// ============================================================================
// Unified Payload Dispatcher
// ============================================================================
ULONG PayloadDispatchMsrExit(PVCPU vcpu, PGUEST_REGS regs, BOOLEAN isWrite)
{
    UINT32 msrIndex = (UINT32)regs->Rcx;
    
    if (isWrite) {
        UINT64 value = ((UINT64)regs->Rdx << 32) | (UINT64)regs->Rax;
        if (CpuDeepSpoofHandleMsrWrite(vcpu, msrIndex, value)) {
            HvAdvanceRip();
            return HV_ACTION_RESUME;
        }
        

        if (SpoofingHandleMsrWrite(msrIndex, value)) {
            HvAdvanceRip();
            return HV_ACTION_RESUME;
        }
    } else {
        UINT64 value = 0;
        if (CpuDeepSpoofHandleMsrRead(vcpu, msrIndex, &value)) {
            regs->Rax = (UINT32)value;
            regs->Rdx = (UINT32)(value >> 32);
            HvAdvanceRip();
            return HV_ACTION_RESUME;
        }
        
        if (SpoofingHandleMsrRead(msrIndex, &value)) {
            regs->Rax = (UINT32)value;
            regs->Rdx = (UINT32)(value >> 32);
            HvAdvanceRip();
            return HV_ACTION_RESUME;
        }
    }
    
    return HV_ACTION_CONTINUE; // Not handled
}

ULONG PayloadDispatchCpuidExit(PVCPU vcpu, PGUEST_REGS regs)
{

    CpuDeepSpoofHandleCpuid(vcpu, regs);
    

    SpoofingHandleCpuid(regs);
    
    HvAdvanceRip();
    return HV_ACTION_RESUME;
}

ULONG PayloadDispatchEptViolation(PVCPU vcpu, PGUEST_REGS regs, UINT64 gpa, UINT64 qual)
{

    if (SmbiosSpoofHandleEptViolation(vcpu, regs, gpa, qual)) {
        return HV_ACTION_RESUME;
    }
    

    if (StorageSpoofHandleEptViolation(vcpu, regs, gpa, qual)) {
        return HV_ACTION_RESUME;
    }
    
    return HV_ACTION_CONTINUE;
}

ULONG PayloadDispatchIoExit(PVCPU vcpu, PGUEST_REGS regs, UINT16 port, BOOLEAN isWrite, UINT32 width)
{
    UNREFERENCED_PARAMETER(vcpu);
    UNREFERENCED_PARAMETER(regs);
    UNREFERENCED_PARAMETER(port);
    UNREFERENCED_PARAMETER(isWrite);
    UNREFERENCED_PARAMETER(width);
    

    return HV_ACTION_CONTINUE;
}

ULONG PayloadDispatchPciConfig(PVCPU vcpu, PGUEST_REGS regs, UINT8 bus, UINT8 device, UINT8 function, UINT8 offset, BOOLEAN isWrite, UINT32 width, UINT32* value)
{
    UNREFERENCED_PARAMETER(vcpu);
    UNREFERENCED_PARAMETER(regs);
    
    if (isWrite) {

        return HV_ACTION_CONTINUE;
    } else {
        // PCI config reads - try storage then NIC
        if (StorageSpoofHandlePciConfigRead(vcpu, bus, device, function, offset, value, width)) {
            return HV_ACTION_RESUME;
        }
        if (NicSpoofHandlePciConfigRead(vcpu, bus, device, function, offset, value, width)) {
            return HV_ACTION_RESUME;
        }
    }
    
    return HV_ACTION_CONTINUE;
}

// ============================================================================
// Profile Builders (High-Fidelity Predefined Hardware Profiles)
// ============================================================================
NTSTATUS BuildProfile_DellLatitude5420(UINT32* outProfileIndex)
{
    if (!outProfileIndex) return STATUS_INVALID_PARAMETER;
    
    // This would create a complete hardware profile matching Dell Latitude 5420
    // Including: SMBIOS tables, NVMe controller, NIC, CPU MSRs, etc.
    
    *outProfileIndex = 0; // Placeholder
    return STATUS_SUCCESS;
}

NTSTATUS BuildProfile_ThinkPadX1Carbon9(UINT32* outProfileIndex)
{
    UNREFERENCED_PARAMETER(outProfileIndex);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS BuildProfile_MacBookPro16_2021(UINT32* outProfileIndex)
{
    UNREFERENCED_PARAMETER(outProfileIndex);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS BuildProfile_CustomWorkstation(UINT32* outProfileIndex)
{
    UNREFERENCED_PARAMETER(outProfileIndex);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS BuildProfile_GenericGamingLaptop(UINT32* outProfileIndex)
{
    UNREFERENCED_PARAMETER(outProfileIndex);
    return STATUS_NOT_IMPLEMENTED;
}

// ============================================================================
// Profile Application Helpers
// ============================================================================
VOID SmbiosSpoofApplyToProfile(UINT32 profileIndex, PHIC_HARDWARE_PROFILE hwProfile)
{
    UNREFERENCED_PARAMETER(profileIndex);
    UNREFERENCED_PARAMETER(hwProfile);
    // Would apply SMBIOS entries to a hardware profile
}

VOID StorageSpoofApplyToProfile(UINT32 profileIndex, PHIC_HARDWARE_PROFILE hwProfile)
{
    UNREFERENCED_PARAMETER(profileIndex);
    UNREFERENCED_PARAMETER(hwProfile);
}

VOID NicSpoofApplyToProfile(UINT32 profileIndex, PHIC_HARDWARE_PROFILE hwProfile)
{
    UNREFERENCED_PARAMETER(profileIndex);
    UNREFERENCED_PARAMETER(hwProfile);
}

VOID CpuDeepSpoofApplyToProfile(UINT32 profileIndex, PHIC_HARDWARE_PROFILE hwProfile)
{
    UNREFERENCED_PARAMETER(profileIndex);
    UNREFERENCED_PARAMETER(hwProfile);
}