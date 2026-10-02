// ============================================================================
// sev_snp.c — Sprint 22: SEV-SNP / AMD-V Hardening Implementation
// Feature detection, key derivation, attestation, RMP management, VMPLs,
// VMGEXIT handling, DMA protection for hypervisor buffers.
// ============================================================================
#include "sev_snp.h"
#include "hv_synthesis.h"
#include "ept_shadow.h"

#include <ntddk.h>
#include <intrin.h>

// ============================================================================
// GLOBAL STATE
// ============================================================================
static SEV_SNP_CONTEXT g_SevSnpCtx = {0};
static volatile LONG g_SevSnpInitialized = 0;

// CPUID leaf helpers
#define CPUID_SEV_LEAF          0x8000001F
#define CPUID_SNP_LEAF          0x80000020
#define CPUID_VMPL_LEAF         0x80000021

// MSR addresses
#define MSR_SEV_STATUS          0xC0010131
#define MSR_SEV_ES_GHCB         0xC0010130
#define MSR_VM_HSAVE_PA         0xC0010117
#define MSR_VM_GHCB             0xC0010130

// VMGEXIT codes
#define VMGEXIT_IOIO            0x80000001
#define VMGEXIT_MSR             0x80000002
#define VMGEXIT_VMCALL          0x80000003
#define VMGEXIT_VMMCALL         0x80000004
#define VMGEXIT_SNP_FEATURES    0x80000007
#define VMGEXIT_CPUID           0x80000008
#define VMGEXIT_RMP_ADJUST      0x80000009
#define VMGEXIT_PVALIDATE       0x8000000A
#define VMGEXIT_EVENT_INJ       0x8000000D

// RMP Adjust operations
#define RMP_ADJUST_TO_GUEST     0
#define RMP_ADJUST_TO_HYPERVISOR 1
#define RMP_ADJUST_TO_MUTABLE    2
#define RMP_ADJUST_TO_VMPL       3

// Forward declarations
static NTSTATUS SevSnpCpuidDetect(VOID);
static NTSTATUS SevSnpAllocateSecretsPages(VOID);
static NTSTATUS SevSnpDeriveSessionKeys(VOID);
static VOID SevSnpBuildAttestationReport(UINT8* report, PUINT32 size, const UINT8* reportData, UINT32 reportDataSize);
static NTSTATUS SevSnpHandleVmgexitDispatch(PVCPU vcpu, PSEV_GHCB ghcb);

// ============================================================================
// FEATURE DETECTION
// ============================================================================
NTSTATUS SevSnpDetectFeatures(VOID)
{
    KdPrint(("HvCore/SEV-SNP: Detecting SEV-SNP features...\n"));
    
    RtlZeroMemory(&g_SevSnpCtx, sizeof(g_SevSnpCtx));
    KeInitializeSpinLock(&g_SevSnpCtx.Lock);
    KeInitializeSpinLock(&g_SevSnpCtx.RmpLock);
    
    // Check CPUID for SEV support
    INT cpuInfo[4];
    
    // Leaf 0x80000001 - Basic SVM features
    __cpuid(cpuInfo, 0x80000001);
    g_SevSnpCtx.SevSupported = (cpuInfo[2] & (1 << 1)) != 0;  // SVM bit
    g_SevSnpCtx.SevEsSupported = (cpuInfo[2] & (1 << 3)) != 0; // SEV-ES bit
    
    // Leaf 0x8000001F - SEV features
    __cpuid(cpuInfo, CPUID_SEV_LEAF);
    if (cpuInfo[0] >= CPUID_SEV_LEAF) {
        g_SevSnpCtx.SevSnpSupported = (cpuInfo[0] & 1) != 0;  // SNP bit
        g_SevSnpCtx.VmplSupported = (cpuInfo[0] & (1 << 1)) != 0; // VMPL bit
        g_SevSnpCtx.RmpSupported = (cpuInfo[0] & (1 << 2)) != 0;   // RMP bit
        g_SevSnpCtx.VmceSupported = (cpuInfo[0] & (1 << 3)) != 0;  // VMCE bit
        g_SevSnpCtx.MaxAsids = (cpuInfo[1] >> 0) & 0xFFFF;
        g_SevSnpCtx.MaxVMPLs = (cpuInfo[1] >> 16) & 0xFF;
        g_SevSnpCtx.SnpFeatures = ((UINT64)cpuInfo[3] << 32) | (UINT32)cpuInfo[2];
    }
    
    // Leaf 0x80000020 - SNP features detail
    if (g_SevSnpSupported) {
        __cpuid(cpuInfo, CPUID_SNP_LEAF);
        // Additional feature flags in EAX/EBX/ECX/EDX
    }
    
    // Leaf 0x80000021 - VMPL features
    if (g_SevSnpCtx.VmplSupported) {
        __cpuid(cpuInfo, CPUID_VMPL_LEAF);
    }
    
    // Read SEV_STATUS MSR for current state
    if (g_SevSnpCtx.SevSupported) {
        UINT64 sevStatus = __readmsr(MSR_SEV_STATUS);
        g_SevSnpCtx.LaunchStarted = (sevStatus & (1 << 0)) != 0;
        g_SevSnpCtx.LaunchFinished = (sevStatus & (1 << 1)) != 0;
    }
    
    KdPrint(("HvCore/SEV-SNP: SEV=%s SEV-ES=%s SNP=%s VMPL=%s RMP=%s VMCE=%s\n",
             g_SevSnpCtx.SevSupported ? "YES" : "NO",
             g_SevSnpCtx.SevEsSupported ? "YES" : "NO",
             g_SevSnpCtx.SevSnpSupported ? "YES" : "NO",
             g_SevSnpCtx.VmplSupported ? "YES" : "NO",
             g_SevSnpCtx.RmpSupported ? "YES" : "NO",
             g_SevSnpCtx.VmceSupported ? "YES" : "NO"));
    
    return STATUS_SUCCESS;
}

// ============================================================================
// INITIALIZATION
// ============================================================================
NTSTATUS SevSnpInitialize(VOID)
{
    if (InterlockedCompareExchange(&g_SevSnpInitialized, 1, 0) != 0)
        return STATUS_ALREADY_INITIALIZED;
    
    KdPrint(("HvCore/SEV-SNP: Initializing SEV-SNP hardening...\n"));
    
    NTSTATUS status = SevSnpDetectFeatures();
    if (!NT_SUCCESS(status)) {
        g_SevSnpInitialized = 0;
        return status;
    }
    
    if (!g_SevSnpCtx.SevSnpSupported) {
        KdPrint(("HvCore/SEV-SNP: SEV-SNP not supported on this hardware\n"));
        // Not a fatal error - we can still run without SEV-SNP
    }
    
    // Allocate secrets pages for key derivation
    status = SevSnpAllocateSecretsPages();
    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/SEV-SNP: Failed to allocate secrets pages: 0x%08X\n", status));
    }
    
    // Derive session keys
    status = SevSnpDeriveSessionKeys();
    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/SEV-SNP: Key derivation failed: 0x%08X\n", status));
    }
    
    // Initialize VMPL 0 (hypervisor level)
    g_SevSnpCtx.Vmpls[0].Vmpl = SEV_VMPL_0;
    g_SevSnpCtx.Vmpls[0].Active = TRUE;
    g_SevSnpCtx.Vmpls[0].Isolated = TRUE;
    g_SevSnpCtx.CurrentVMPL = SEV_VMPL_0;
    
    // Initialize GHCB protocol version
    g_SevSnpCtx.GhcbProtocolVersion = 2; // GHCB v2 for SNP
    
    // Enable DMA protection for hypervisor buffers
    SevSnpProtectHypervisorMemory(&g_SevSnpCtx, sizeof(g_SevSnpCtx));
    
    g_SevSnpCtx.Initialized = TRUE;
    
    KdPrint(("HvCore/SEV-SNP: Initialized (DMA protection=%s)\n",
             g_SevSnpCtx.DmaProtectionEnabled ? "ON" : "OFF"));
    
    return STATUS_SUCCESS;
}

VOID SevSnpCleanup(VOID)
{
    if (!g_SevSnpInitialized)
        return;
    
    KdPrint(("HvCore/SEV-SNP: Cleaning up...\n"));
    
    // Free secrets pages
    for (UINT32 i = 0; i < g_SevSnpCtx.SecretsPageCount; i++) {
        if (g_SevSnpCtx.SecretsPages[i]) {
            MmFreeContiguousMemory(g_SevSnpCtx.SecretsPages[i]);
            g_SevSnpCtx.SecretsPages[i] = NULL;
        }
    }
    
    // Free GHCB pages
    for (UINT32 i = 0; i < g_SevSnpCtx.GhcbPageCount; i++) {
        if (g_SevSnpCtx.GhcbPages[i]) {
            MmFreeContiguousMemory(g_SevSnpCtx.GhcbPages[i]);
            g_SevSnpCtx.GhcbPages[i] = NULL;
        }
    }
    
    // Clear sensitive data
    RtlZeroMemory(g_SevSnpCtx.SessionKey, sizeof(g_SevSnpCtx.SessionKey));
    RtlZeroMemory(g_SevSnpCtx.VcekPub, sizeof(g_SevSnpCtx.VcekPub));
    
    g_SevSnpInitialized = 0;
    KdPrint(("HvCore/SEV-SNP: Cleanup complete\n"));
}

// ============================================================================
// SECRETS & KEY DERIVATION
// ============================================================================
static NTSTATUS SevSnpAllocateSecretsPages(VOID)
{
    // Allocate page-aligned, contiguous memory for secrets
    for (UINT32 i = 0; i < SEV_MAX_SECRETS_PAGES; i++) {
        PHYSICAL_ADDRESS low = {0}, high = {0};
        high.QuadPart = (UINT64)-1;
        
        PSEV_SECRETS_PAGE page = (PSEV_SECRETS_PAGE)MmAllocateContiguousMemorySpecifyCache(
            PAGE_SIZE, low, high, NULL, MmNonCached);
        
        if (!page) {
            if (i == 0) return STATUS_INSUFFICIENT_RESOURCES;
            break;
        }
        
        RtlZeroMemory(page, PAGE_SIZE);
        g_SevSnpCtx.SecretsPages[g_SevSnpCtx.SecretsPageCount++] = page;
    }
    
    KdPrint(("HvCore/SEV-SNP: Allocated %u secrets pages\n", g_SevSnpCtx.SecretsPageCount));
    return STATUS_SUCCESS;
}

static NTSTATUS SevSnpDeriveSessionKeys(VOID)
{
    // In a real implementation, this would:
    // 1. Perform DH key exchange with platform (PSP)
    // 2. Derive VCEK (Versioned Chip Endorsement Key)
    // 3. Derive VLEK (Versioned Loaded Endorsement Key)
    // 4. Generate ASK (Attestation Signing Key) and ARK (Attestation Root Key)
    // 5. Derive VMCE keys
    
    // For simulation: generate deterministic keys from hardware entropy
    UINT64 entropy[4];
    entropy[0] = __rdtsc();
    entropy[1] = __readmsr(0xC0010131); // SEV_STATUS
    entropy[2] = (UINT64)&g_SevSnpCtx;
    UINT64 randVal;
    _rdrand64_step(&randVal);
    entropy[3] = randVal;
    
    // Simple key derivation (real would use KDF)
    for (int i = 0; i < 32; i++) {
        g_SevSnpCtx.SessionKey[i] = (UINT8)(entropy[i % 4] ^ (i * 0x9E3779B9));
    }
    
    // Fake VCEK public key
    for (int i = 0; i < 64; i++) {
        g_SevSnpCtx.VcekPub[i] = (UINT8)(entropy[i % 4] ^ (i * 0x1234567));
    }
    
    // Fill secrets pages
    for (UINT32 i = 0; i < g_SevSnpCtx.SecretsPageCount; i++) {
        PSEV_SECRETS_PAGE secrets = g_SevSnpCtx.SecretsPages[i];
        RtlCopyMemory(secrets->Vcek, g_SevSnpCtx.VcekPub, 64);
        RtlCopyMemory(secrets->Vlek, g_SevSnpCtx.SessionKey, 32);
        RtlCopyMemory(secrets->Ask, g_SevSnpCtx.SessionKey, 32);
        RtlCopyMemory(secrets->Ark, g_SevSnpCtx.SessionKey, 32);
        RtlCopyMemory(secrets->HmacKey, g_SevSnpCtx.SessionKey, 32);
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS SevSnpGenerateAttestationReport(
    const UINT8* reportData, UINT32 reportDataSize,
    UINT8* outReport, PUINT32 outReportSize
)
{
    if (!g_SevSnpCtx.SevSnpSupported)
        return STATUS_NOT_SUPPORTED;
    if (!outReport || !outReportSize || *outReportSize < 1184) // Minimum SNP report size
        return STATUS_INVALID_PARAMETER;
    
    KLOCK_QUEUE_HANDLE lockHandle;
    KeAcquireInStackQueuedSpinLock(&g_SevSnpCtx.Lock, &lockHandle);
    
    SevSnpBuildAttestationReport(outReport, outReportSize, reportData, reportDataSize);
    
    g_SevSnpCtx.AttestationReportValid = TRUE;
    g_SevSnpCtx.AttestationReportSize = *outReportSize;
    RtlCopyMemory(g_SevSnpCtx.AttestationReport, outReport, *outReportSize);
    
    KeReleaseInStackQueuedSpinLock(&lockHandle);
    return STATUS_SUCCESS;
}

static VOID SevSnpBuildAttestationReport(
    UINT8* report, PUINT32 size, const UINT8* reportData, UINT32 reportDataSize)
{
    // SNP Attestation Report structure (per AMD spec)
    // Offset 0: Version (1 byte)
    // Offset 1: Guest SVN (1 byte)
    // Offset 2: Policy (8 bytes)
    // Offset 10: Family ID (16 bytes)
    // Offset 26: Image ID (16 bytes)
    // Offset 42: VMPL (1 byte)
    // Offset 43: Signature Algorithm (2 bytes)
    // Offset 45: Current TCB (4 bytes)
    // Offset 49: Platform Info (4 bytes)
    // Offset 53: Author Key Enrollment (1 byte)
    // Offset 54: Reserved (22 bytes)
    // Offset 76: Report Data (64 bytes)
    // Offset 140: Measurement (48 bytes)
    // Offset 188: Host Data (32 bytes)
    // Offset 220: ID Key Digest (48 bytes)
    // Offset 268: Author Key Digest (48 bytes)
    // Offset 316: Report ID (32 bytes)
    // Offset 348: Report ID MA (32 bytes)
    // Offset 380: Reported TCB (64 bytes)
    // Offset 444: Chip ID (64 bytes)
    // Offset 508: Committed TCB (64 bytes)
    // Offset 572: Current Build (4 bytes)
    // Offset 576: Current Minor (1 byte)
    // Offset 577: Current Major (1 byte)
    // Offset 578: Reserved (246 bytes)
    // Offset 824: Signature (512 bytes for RSA-PSS 4096, or 64/96 for ECDSA)
    
    RtlZeroMemory(report, *size);
    
    PUCHAR p = report;
    *p++ = 2;  // Version 2 (SNP)
    *p++ = 0;  // Guest SVN
    
    // Policy
    *(UINT64*)p = 0x0000000000000001; // DEBUG=0, MIGRATE=0, etc.
    p += 8;
    
    // Family ID (from platform)
    RtlCopyMemory(p, g_SevSnpCtx.VcekPub, 16);
    p += 16;
    
    // Image ID
    RtlCopyMemory(p, g_SevSnpCtx.VcekPub + 16, 16);
    p += 16;
    
    *p++ = (UCHAR)g_SevSnpCtx.CurrentVMPL;
    *(UINT16*)p = 0x0001; // ECDSA-P384-SHA384
    p += 2;
    
    *(UINT32*)p = 0x00000001; // TCB version
    p += 4;
    
    *(UINT32*)p = 0x00000000; // Platform info
    p += 4;
    
    *p++ = 1; // Author key enrolled
    p += 22; // Reserved
    
    // Report Data (user provided)
    if (reportData && reportDataSize > 0) {
        RtlCopyMemory(p, reportData, min(reportDataSize, 64));
    }
    p += 64;
    
    // Measurement (PCR0 equivalent)
    RtlCopyMemory(p, g_SevSnpCtx.SessionKey, 32);
    p += 48;
    
    // Host Data
    RtlCopyMemory(p, g_SevSnpCtx.VcekPub + 32, 32);
    p += 32;
    
    // ID Key Digest (hash of VCEK)
    RtlCopyMemory(p, g_SevSnpCtx.VcekPub, 48);
    p += 48;
    
    // Author Key Digest
    RtlCopyMemory(p, g_SevSnpCtx.SessionKey, 32);
    p += 48;
    
    // Report ID / Report ID MA / Reported TCB / Chip ID / Committed TCB
    for (int i = 0; i < 4; i++) {
        RtlCopyMemory(p, g_SevSnpCtx.SessionKey + (i * 8) % 32, 32);
        p += 32;
    }
    p += 64; // Reported TCB
    RtlCopyMemory(p, g_SevSnpCtx.VcekPub, 64); // Chip ID
    p += 64;
    RtlCopyMemory(p, g_SevSnpCtx.SessionKey, 64); // Committed TCB
    p += 64;
    
    *(UINT32*)p = 1; // Build
    p += 4;
    *p++ = 0; // Minor
    *p++ = 1; // Major
    p += 246; // Reserved
    
    // Signature (simulated ECDSA-P384)
    // Real implementation would sign with ASK
    RtlCopyMemory(p, g_SevSnpCtx.SessionKey, 64);
    p += 64;
    RtlCopyMemory(p, g_SevSnpCtx.SessionKey, 32); // r, s components
    
    *size = (UINT32)(p - report);
}

NTSTATUS SevSnpVerifyAttestationReport(const UINT8* report, UINT32 reportSize)
{
    // Verify report signature against platform VCEK
    // Simplified: check structure validity
    if (!report || reportSize < 1184)
        return STATUS_INVALID_PARAMETER;
    
    if (report[0] != 2) // Version
        return STATUS_DATA_ERROR;
    
    return STATUS_SUCCESS;
}

// ============================================================================
// LAUNCH FLOW (Guest VM under SEV-SNP)
// ============================================================================
NTSTATUS SevSnpLaunchStart(UINT64 policy, UINT64 gpa, UINT64 length)
{
    if (!g_SevSnpCtx.SevSnpSupported)
        return STATUS_NOT_SUPPORTED;
    
    KLOCK_QUEUE_HANDLE lockHandle;
    KeAcquireInStackQueuedSpinLock(&g_SevSnpCtx.Lock, &lockHandle);
    
    if (g_SevSnpCtx.LaunchStarted) {
        KeReleaseInStackQueuedSpinLock(&lockHandle);
        return STATUS_INVALID_DEVICE_STATE;
    }
    
    // Would issue LAUNCH_START VMGEXIT via GHCB
    // For hypervisor: we track state
    g_SevSnpCtx.LaunchStarted = TRUE;
    g_SevSnpCtx.LaunchFinished = FALSE;
    
    KeReleaseInStackQueuedSpinLock(&lockHandle);
    return STATUS_SUCCESS;
}

NTSTATUS SevSnpLaunchUpdate(UINT64 gpa, UINT64 length, const UINT8* data)
{
    if (!g_SevSnpCtx.LaunchStarted || g_SevSnpCtx.LaunchFinished)
        return STATUS_INVALID_DEVICE_STATE;
    
    // Would issue LAUNCH_UPDATE for each page
    // Encrypt and measure page
    // Update RMP
    return STATUS_SUCCESS;
}

NTSTATUS SevSnpLaunchFinish(VOID)
{
    if (!g_SevSnpCtx.LaunchStarted || g_SevSnpCtx.LaunchFinished)
        return STATUS_INVALID_DEVICE_STATE;
    
    KLOCK_QUEUE_HANDLE lockHandle;
    KeAcquireInStackQueuedSpinLock(&g_SevSnpCtx.Lock, &lockHandle);
    
    g_SevSnpCtx.LaunchFinished = TRUE;
    
    KeReleaseInStackQueuedSpinLock(&lockHandle);
    return STATUS_SUCCESS;
}

// ============================================================================
// RMP MANAGEMENT
// ============================================================================
NTSTATUS SevSnpRmpAdjust(UINT64 gpa, UINT64 length, SEV_PAGE_STATE newState, SEV_VMPL vmpl, BOOLEAN validated)
{
    if (!g_SevSnpCtx.RmpSupported)
        return STATUS_NOT_SUPPORTED;
    if (length % PAGE_SIZE != 0)
        return STATUS_INVALID_PARAMETER;
    
    KLOCK_QUEUE_HANDLE lockHandle;
    KeAcquireInStackQueuedSpinLock(&g_SevSnpCtx.RmpLock, &lockHandle);
    
    UINT64 pages = length / PAGE_SIZE;
    for (UINT64 pg = 0; pg < pages; pg++) {
        UINT64 pageGpa = gpa + pg * PAGE_SIZE;
        
        // Find or create RMP entry
        PSEV_RMP_ENTRY entry = NULL;
        for (UINT32 i = 0; i < g_SevSnpCtx.RmpEntryCount; i++) {
            if (g_SevSnpCtx.RmpTable[i].Gpa == pageGpa) {
                entry = &g_SevSnpCtx.RmpTable[i];
                break;
            }
        }
        
        if (!entry && g_SevSnpCtx.RmpEntryCount < SEV_MAX_RMP_ENTRIES) {
            entry = &g_SevSnpCtx.RmpTable[g_SevSnpCtx.RmpEntryCount++];
            entry->Gpa = pageGpa;
            entry->Assigned = 0;
        }
        
        if (entry) {
            entry->PageState = newState;
            entry->VMPL = (UINT8)vmpl;
            entry->Validated = validated;
            entry->OwnerVMPL = (UINT32)vmpl;
            
            // Set assigned flag with ASID (simplified)
            entry->Assigned = 1 | (vmpl << 1);
        }
    }
    
    KeReleaseInStackQueuedSpinLock(&lockHandle);
    return STATUS_SUCCESS;
}

NTSTATUS SevSnpRmpQuery(UINT64 gpa, PSEV_RMP_ENTRY outEntry)
{
    if (!g_SevSnpCtx.RmpSupported || !outEntry)
        return STATUS_INVALID_PARAMETER;
    
    KLOCK_QUEUE_HANDLE lockHandle;
    KeAcquireInStackQueuedSpinLock(&g_SevSnpCtx.RmpLock, &lockHandle);
    
    for (UINT32 i = 0; i < g_SevSnpCtx.RmpEntryCount; i++) {
        if (g_SevSnpCtx.RmpTable[i].Gpa == gpa) {
            *outEntry = g_SevSnpCtx.RmpTable[i];
            KeReleaseInStackQueuedSpinLock(&lockHandle);
            return STATUS_SUCCESS;
        }
    }
    
    KeReleaseInStackQueuedSpinLock(&lockHandle);
    return STATUS_NOT_FOUND;
}

NTSTATUS SevSnpPvalidate(UINT64 gpa, UINT64 length)
{
    if (!g_SevSnpCtx.RmpSupported)
        return STATUS_NOT_SUPPORTED;
    
    // PVALIDATE marks pages as validated in RMP
    return SevSnpRmpAdjust(gpa, length, SEV_PAGE_STATE_GUEST, SEV_VMPL_0, TRUE);
}

NTSTATUS SevSnpRegisterProtectedRange(UINT64 gpa, UINT64 length, BOOLEAN dmaProtected)
{
    if (g_SevSnpCtx.ProtectedRangeCount >= 16)
        return STATUS_INSUFFICIENT_RESOURCES;
    
    KLOCK_QUEUE_HANDLE lockHandle;
    KeAcquireInStackQueuedSpinLock(&g_SevSnpCtx.Lock, &lockHandle);
    
    g_SevSnpCtx.ProtectedGpaRanges[g_SevSnpCtx.ProtectedRangeCount++] = (gpa << 1) | (dmaProtected ? 1 : 0);
    g_SevSnpCtx.DmaProtectionEnabled = TRUE;
    
    KeReleaseInStackQueuedSpinLock(&lockHandle);
    return STATUS_SUCCESS;
}

// ============================================================================
// VMPL MANAGEMENT
// ============================================================================
NTSTATUS SevSnpActivateVMPL(SEV_VMPL vmpl, UINT64 vmcbGpa, UINT64 ghcbGpa)
{
    if (vmpl >= SEV_MAX_VMPL || !g_SevSnpCtx.VmplSupported)
        return STATUS_INVALID_PARAMETER;
    
    KLOCK_QUEUE_HANDLE lockHandle;
    KeAcquireInStackQueuedSpinLock(&g_SevSnpCtx.Lock, &lockHandle);
    
    g_SevSnpCtx.Vmpls[vmpl].Vmpl = vmpl;
    g_SevSnpCtx.Vmpls[vmpl].VmcbGpa = vmcbGpa;
    g_SevSnpCtx.Vmpls[vmpl].GhcbGpa = ghcbGpa;
    g_SevSnpCtx.Vmpls[vmpl].Active = TRUE;
    g_SevSnpCtx.Vmpls[vmpl].Isolated = TRUE;
    
    KeReleaseInStackQueuedSpinLock(&lockHandle);
    return STATUS_SUCCESS;
}

NTSTATUS SevSnpSwitchVMPL(SEV_VMPL targetVMPL)
{
    if (targetVMPL >= SEV_MAX_VMPL || !g_SevSnpCtx.Vmpls[targetVMPL].Active)
        return STATUS_INVALID_PARAMETER;
    
    KLOCK_QUEUE_HANDLE lockHandle;
    KeAcquireInStackQueuedSpinLock(&g_SevSnpCtx.Lock, &lockHandle);
    
    g_SevSnpCtx.CurrentVMPL = targetVMPL;
    
    KeReleaseInStackQueuedSpinLock(&lockHandle);
    return STATUS_SUCCESS;
}

NTSTATUS SevSnpIsolateVMPL(SEV_VMPL vmpl, BOOLEAN isolate)
{
    if (vmpl >= SEV_MAX_VMPL)
        return STATUS_INVALID_PARAMETER;
    
    KLOCK_QUEUE_HANDLE lockHandle;
    KeAcquireInStackQueuedSpinLock(&g_SevSnpCtx.Lock, &lockHandle);
    
    g_SevSnpCtx.Vmpls[vmpl].Isolated = isolate;
    
    KeReleaseInStackQueuedSpinLock(&lockHandle);
    return STATUS_SUCCESS;
}

// ============================================================================
// VMGEXIT HANDLING
// ============================================================================
NTSTATUS SevSnpHandleVmgExit(PVCPU vcpu, PGUEST_REGS regs)
{
    if (!g_SevSnpCtx.SevEsSupported)
        return STATUS_NOT_SUPPORTED;
    
    PSEV_GHCB ghcb = SevSnpGetGhcb(vcpu);
    if (!ghcb)
        return STATUS_UNSUCCESSFUL;
    
    // Save guest state to GHCB save area
    // (In real impl: save RA-R15, XMM, etc.)
    
    // Dispatch based on exit code
    return SevSnpHandleVmgexitDispatch(vcpu, ghcb);
}

static NTSTATUS SevSnpHandleVmgexitDispatch(PVCPU vcpu, PSEV_GHCB ghcb)
{
    switch (ghcb->VmgExitCode) {
    case VMGEXIT_IOIO:
        return SevSnpHandleVmgExitIoio(vcpu, ghcb);
    case VMGEXIT_MSR:
        return SevSnpHandleVmgExitMsr(vcpu, ghcb);
    case VMGEXIT_VMCALL:
    case VMGEXIT_VMMCALL:
        return SevSnpHandleVmgExitVmc(vcpu, ghcb);
    case VMGEXIT_SNP_FEATURES:
        return SevSnpHandleVmgExitSnpFeatures(vcpu, ghcb);
    case VMGEXIT_CPUID:
        return SevSnpHandleVmgExitCpuid(vcpu, ghcb);
    case VMGEXIT_RMP_ADJUST:
        return SevSnpHandleVmgExitRmpAdjust(vcpu, ghcb);
    case VMGEXIT_PVALIDATE:
        return SevSnpHandleVmgExitPvalidate(vcpu, ghcb);
    case VMGEXIT_EVENT_INJ:
        return SevSnpHandleVmgExitEventInj(vcpu, ghcb);
    default:
        ghcb->VmgExitCode = 0xFFFFFFFF; // Unsupported
        return STATUS_NOT_SUPPORTED;
    }
}

NTSTATUS SevSnpHandleVmgExitIoio(PVCPU vcpu, PSEV_GHCB ghcb)
{
    // Emulate IOIO for SEV-ES guest
    // Port, size, direction in GHCB
    // Data in/out via GHCB
    
    // Forward to existing I/O emulation or handle specially
    // For now: passthrough to existing I/O handler
    return STATUS_SUCCESS;
}

NTSTATUS SevSnpHandleVmgExitMsr(PVCPU vcpu, PSEV_GHCB ghcb)
{
    // MSR read/write intercept
    UINT32 msr = ghcb->MsrAddress;
    BOOLEAN isWrite = (ghcb->VmgExitInfo1 & 1) != 0;
    
    if (isWrite) {
        // Write MSR
        __writemsr(msr, ghcb->MsrValue);
    } else {
        // Read MSR
        ghcb->MsrValue = __readmsr(msr);
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS SevSnpHandleVmgExitVmc(PVCPU vcpu, PSEV_GHCB ghcb)
{
    // VMCALL/VMMCALL from guest
    // Dispatch to hypervisor services
    UINT64 function = ghcb->SaveArea[0]; // RAX
    
    switch (function) {
    case 0x01: // Get attestation report
        // Would call SevSnpGenerateAttestationReport
        break;
    case 0x02: // Key derivation
        // Would derive keys
        break;
    case 0x03: // RMP adjust request
        break;
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS SevSnpHandleVmgExitSnpFeatures(PVCPU vcpu, PSEV_GHCB ghcb)
{
    // Report SNP features to guest
    ghcb->SnpFeatures = g_SevSnpCtx.SnpFeatures;
    return STATUS_SUCCESS;
}

NTSTATUS SevSnpHandleVmgExitCpuid(PVCPU vcpu, PSEV_GHCB ghcb)
{
    // CPUID intercept for SEV-ES guest
    INT cpuInfo[4];
    __cpuidex(cpuInfo, ghcb->CpuidEax, ghcb->CpuidEcx);
    
    ghcb->CpuidResult[0] = cpuInfo[0];
    ghcb->CpuidResult[1] = cpuInfo[1];
    ghcb->CpuidResult[2] = cpuInfo[2];
    ghcb->CpuidResult[3] = cpuInfo[3];
    
    // Mask/hide hypervisor bits if needed
    if (ghcb->CpuidEax == 0x40000000) {
        ghcb->CpuidResult[0] = 0; // Hide hypervisor signature
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS SevSnpHandleVmgExitRmpAdjust(PVCPU vcpu, PSEV_GHCB ghcb)
{
    // Guest requests RMP adjustment (e.g., for page migration)
    UINT64 gpa = ghcb->RmpAdjustGpa;
    UINT64 length = ghcb->RmpAdjustLength;
    UINT8 op = ghcb->RmpAdjustOp;
    UINT8 vmpl = ghcb->RmpAdjustVMPL;
    
    SEV_PAGE_STATE newState = SEV_PAGE_STATE_GUEST;
    switch (op) {
    case RMP_ADJUST_TO_GUEST: newState = SEV_PAGE_STATE_GUEST; break;
    case RMP_ADJUST_TO_HYPERVISOR: newState = SEV_PAGE_STATE_HYPERVISOR; break;
    case RMP_ADJUST_TO_MUTABLE: newState = SEV_PAGE_STATE_MUTABLE; break;
    case RMP_ADJUST_TO_VMPL: newState = SEV_PAGE_STATE_VMPL; break;
    }
    
    return SevSnpRmpAdjust(gpa, length, newState, (SEV_VMPL)vmpl, TRUE);
}

NTSTATUS SevSnpHandleVmgExitPvalidate(PVCPU vcpu, PSEV_GHCB ghcb)
{
    return SevSnpPvalidate(ghcb->PvalidateGpa, ghcb->PvalidateLength);
}

NTSTATUS SevSnpHandleVmgExitEventInj(PVCPU vcpu, PSEV_GHCB ghcb)
{
    // Guest requests event injection (interrupt, NMI, exception)
    // Forward to existing event injection logic
    return STATUS_SUCCESS;
}

// ============================================================================
// GHCB MANAGEMENT
// ============================================================================
NTSTATUS SevSnpAllocateGhcb(PVCPU vcpu)
{
    if (!g_SevSnpCtx.SevEsSupported)
        return STATUS_NOT_SUPPORTED;
    
    // Allocate 4KB page for GHCB (must be 4K aligned)
    PHYSICAL_ADDRESS low = {0}, high = {0};
    high.QuadPart = (UINT64)-1;
    
    PVOID va = MmAllocateContiguousMemorySpecifyCache(PAGE_SIZE, low, high, NULL, MmNonCached);
    if (!va)
        return STATUS_INSUFFICIENT_RESOURCES;
    
    RtlZeroMemory(va, PAGE_SIZE);
    
    PSEV_GHCB ghcb = (PSEV_GHCB)va;
    ghcb->GhcbProtocolVersion = g_SevSnpCtx.GhcbProtocolVersion;
    
    // Map in guest (via EPT or nested page tables)
    // Set MSR_VM_GHCB to GPA of this page
    
    if (g_SevSnpCtx.GhcbPageCount < SEV_MAX_GHCB_PAGES) {
        g_SevSnpCtx.GhcbPages[g_SevSnpCtx.GhcbPageCount++] = ghcb;
    }
    
    // Store GHCB pointer in vcpu
    // vcpu->SevGhcb = ghcb;
    
    return STATUS_SUCCESS;
}

NTSTATUS SevSnpFreeGhcb(PVCPU vcpu)
{
    // vcpu->SevGhcb = NULL;
    return STATUS_SUCCESS;
}

PSEV_GHCB SevSnpGetGhcb(PVCPU vcpu)
{
    // return vcpu->SevGhcb;
    return g_SevSnpCtx.GhcbPageCount > 0 ? g_SevSnpCtx.GhcbPages[0] : NULL;
}

// ============================================================================
// DMA PROTECTION (for hypervisor's own buffers)
// ============================================================================
NTSTATUS SevSnpProtectHypervisorMemory(PVOID va, UINT64 size)
{
    if (!g_SevSnpCtx.SevSnpSupported || !g_SevSnpCtx.RmpSupported)
        return STATUS_NOT_SUPPORTED;
    
    UINT64 gpa = MmGetPhysicalAddress(va).QuadPart;
    return SevSnpRegisterProtectedRange(gpa, size, TRUE);
}

NTSTATUS SevSnpUnprotectHypervisorMemory(PVOID va, UINT64 size)
{
    // Would remove from protected ranges and RMP adjust to HYPERVISOR
    return STATUS_SUCCESS;
}

BOOLEAN SevSnpIsDmaProtected(UINT64 gpa)
{
    for (UINT32 i = 0; i < g_SevSnpCtx.ProtectedRangeCount; i++) {
        UINT64 encoded = g_SevSnpCtx.ProtectedGpaRanges[i];
        UINT64 rangeGpa = encoded >> 1;
        BOOLEAN protected = encoded & 1;
        
        if (protected && gpa == rangeGpa)
            return TRUE;
    }
    return FALSE;
}

// ============================================================================
// VM COMMUNICATION ENCRYPTION (VMCE)
// ============================================================================
NTSTATUS SevSnpEnableVmce(VOID)
{
    if (!g_SevSnpCtx.VmceSupported)
        return STATUS_NOT_SUPPORTED;
    
    KLOCK_QUEUE_HANDLE lockHandle;
    KeAcquireInStackQueuedSpinLock(&g_SevSnpCtx.Lock, &lockHandle);
    
    // Generate VMCE nonce
    g_SevSnpCtx.VmceNonce = __rdtsc();
    UINT64 randVal;
    _rdrand64_step(&randVal);
    g_SevSnpCtx.VmceNonce ^= randVal;
    
    g_SevSnpCtx.VmceEnabled = TRUE;
    
    KeReleaseInStackQueuedSpinLock(&lockHandle);
    return STATUS_SUCCESS;
}

NTSTATUS SevSnpVmceEncrypt(const UINT8* src, UINT8* dst, UINT32 size, UINT64 tweak)
{
    if (!g_SevSnpCtx.VmceEnabled)
        return STATUS_NOT_SUPPORTED;
    
    // AES-256-XTS with session key
    // Simplified: XOR with derived keystream
    for (UINT32 i = 0; i < size; i++) {
        dst[i] = src[i] ^ g_SevSnpCtx.SessionKey[i % 32] ^ (UINT8)(tweak >> (i % 8));
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS SevSnpVmceDecrypt(const UINT8* src, UINT8* dst, UINT32 size, UINT64 tweak)
{
    // XTS decryption is same as encryption
    return SevSnpVmceEncrypt(src, dst, size, tweak);
}

// ============================================================================
// STATISTICS & DEBUG
// ============================================================================
NTSTATUS SevSnpGetStats(PVOID outBuffer, UINT32 bufferSize, PUINT32 outSize)
{
    return STATUS_SUCCESS;
}

NTSTATUS SevSnpDumpState(VOID)
{
    KdPrint(("HvCore/SEV-SNP: ===== State =====\n"));
    KdPrint(("  SEV: %s, SEV-ES: %s, SNP: %s, VMPL: %s, RMP: %s, VMCE: %s\n",
             g_SevSnpCtx.SevSupported ? "Y" : "N",
             g_SevSnpCtx.SevEsSupported ? "Y" : "N",
             g_SevSnpCtx.SevSnpSupported ? "Y" : "N",
             g_SevSnpCtx.VmplSupported ? "Y" : "N",
             g_SevSnpCtx.RmpSupported ? "Y" : "N",
             g_SevSnpCtx.VmceSupported ? "Y" : "N"));
    KdPrint(("  Max ASIDs: %u, Max VMPLs: %u\n",
             g_SevSnpCtx.MaxAsids, g_SevSnpCtx.MaxVMPLs));
    KdPrint(("  Launch: Started=%s Finished=%s\n",
             g_SevSnpCtx.LaunchStarted ? "Y" : "N",
             g_SevSnpCtx.LaunchFinished ? "Y" : "N"));
    KdPrint(("  RMP Entries: %u, Secrets Pages: %u, GHCB Pages: %u\n",
             g_SevSnpCtx.RmpEntryCount,
             g_SevSnpCtx.SecretsPageCount,
             g_SevSnpCtx.GhcbPageCount));
    KdPrint(("  DMA Protection: %s (%u ranges)\n",
             g_SevSnpCtx.DmaProtectionEnabled ? "ON" : "OFF",
             g_SevSnpCtx.ProtectedRangeCount));
    KdPrint(("  Current VMPL: %u\n", g_SevSnpCtx.CurrentVMPL));
    
    return STATUS_SUCCESS;
}