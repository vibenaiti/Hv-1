// ============================================================================
// smbios.c — SMBIOS discovery + shadow-table spoofing
//
// Discovery: passive scan of 0xE0000-0xFFFFF for _SM3_/_SM_ anchors,
// validation by EPS checksum, walk of the DMI table emitting items.
//
// Spoofing: builds a shadow SMBIOS table with profile strings and registers
// the region with the AMD NPT shadow engine (EPT shadow is also called if
// the EPT module is present, but the current build only links NPT shadow).
// ============================================================================
#include <ntddk.h>
#include <ntstrsafe.h>
#include <stdarg.h>
#include <aux_klib.h>

#ifndef FILE_SYNCHRONIZE_IO_NONALERT
#define FILE_SYNCHRONIZE_IO_NONALERT 0x00000020
#endif
#include "hardware_identity.h"
#include "smbios.h"
#include "npt_shadow.h"

static VOID SmbiosRemoveIntercept(VOID);
static VOID SmbiosLogAppend(const char* fmt, ...);
static ULONG SmbiosPatchRawTableWorker(PUCHAR table, ULONG tableLen);
static ULONG SmbiosPatchRawTableInPlace(PUCHAR table, ULONG tableLen);

// ============================================================================
// SystemFirmwareTableInformation spoofing via mssmbios.sys data object
// ============================================================================

#define MSSMBIOS_GUID_SMBIOS 0xBC5C008F, 0x1E3A, 0x44D7, 0x98, 0x8D, 0x86, 0xF6, 0x88, 0x4C, 0x67, 0x58

#ifndef SystemFirmwareTableInformation
#define SystemFirmwareTableInformation 76
#endif

typedef struct _MSSMBIOS_DATA_OBJECT {
    ULONG Signature;            // +0x00  'RSMB' / 'ACPI' / etc.
    ULONG Flags;                // +0x04
    UNICODE_STRING Name;        // +0x08
    GUID Guid;                  // +0x18
    ULONG DataLength;           // +0x28
    ULONG BufferSize;           // +0x2C
    KSPIN_LOCK Lock;            // +0x30
    PVOID DataBuffer;           // +0x38
} MSSMBIOS_DATA_OBJECT, *PMSSMBIOS_DATA_OBJECT;

C_ASSERT(FIELD_OFFSET(MSSMBIOS_DATA_OBJECT, Signature)   == 0x00);
C_ASSERT(FIELD_OFFSET(MSSMBIOS_DATA_OBJECT, Name)        == 0x08);
C_ASSERT(FIELD_OFFSET(MSSMBIOS_DATA_OBJECT, Guid)        == 0x18);
C_ASSERT(FIELD_OFFSET(MSSMBIOS_DATA_OBJECT, DataLength)  == 0x28);
C_ASSERT(FIELD_OFFSET(MSSMBIOS_DATA_OBJECT, BufferSize)  == 0x2C);
C_ASSERT(FIELD_OFFSET(MSSMBIOS_DATA_OBJECT, Lock)        == 0x30);
C_ASSERT(FIELD_OFFSET(MSSMBIOS_DATA_OBJECT, DataBuffer)  == 0x38);

static const GUID g_MssmbiosGuidSmbios = { MSSMBIOS_GUID_SMBIOS };

// State for SystemFirmwareTableInformation object patching.
static PMSSMBIOS_DATA_OBJECT g_FirmwareTableObject = NULL;

// GPA of the currently registered NPT shadow region; used for granular
// unregister instead of NptShadowUnregisterAll(), which would also remove
// regions owned by other modules (e.g., PCI ECAM shadow).
static UINT64 g_SmbiosShadowGpa = 0;
static PVOID                 g_FirmwareTableOriginalBuffer = NULL;
static ULONG                 g_FirmwareTableOriginalLength = 0;
static ULONG                 g_FirmwareTableOriginalBufferSize = 0;
static NTSTATUS              g_FirmwareTablePatchStatus = STATUS_UNSUCCESSFUL;
static ULONG                 g_FirmwareTableShadowLength = 0;
static ULONG                 g_FirmwareTableBufferSize = 0;
static PVOID                 g_FirmwareTableOriginalBufferCopy = NULL;
static ULONG                 g_FirmwareTableOriginalCopyLength = 0;

// Windows 10 19041+ keeps the raw SMBIOS table at a dynamically allocated
// physical address referenced by nt!WmipSMBiosTablePhysicalAddress.  The
// provider-handler hook is blocked by kernel CFG (guard_dispatch_icall), so we
// spoof this path by patching the physical table contents in place.  We map
// the OS physical page, save the original bytes, copy the shadow table over it,
// and restore on remove.  This is fully reversible and does not patch code.
static PVOID                 g_WmipGetSMBiosTableData = NULL;
static PHYSICAL_ADDRESS*     g_WmipSMBiosTablePhysicalAddressVar = NULL;
static ULONG*                g_WmipSMBiosTableLengthVar = NULL;
static PHYSICAL_ADDRESS      g_WmipSMBiosTablePhysicalAddress = { 0 };
static ULONG                 g_WmipSMBiosTableLength = 0;
static SIZE_T                g_SmbiosPhysicalTableMapSize = 0;
static PVOID                 g_SmbiosPhysicalTableMapping = NULL;
static PUINT8                g_SmbiosPhysicalTableOriginal = NULL;

// NOTE: the earlier inline NtQuerySystemInformation hook and the
// CR0/MmMapIoSpace code-patching were removed -- under HvCore they caused
// 0x3B (CR0 write intercepted by the hypervisor) and 0x50 (physical write and
// remove/install races).  SystemFirmwareTableInformation is now spoofed via
// the firmware-table provider handler (ExpFirmwareTableProviderListHead) and
// the mssmbios data object, both plain data writes.


// Copied spoof fields from the active profile (safe to use at dispatch level;
// we never hold the HIC profile pointer across returns).
static UINT8                 g_SpoofUuid[16] = { 0 };
// TRUE only when the active profile supplied a non-zero UUID; otherwise the
// real UUID must be left untouched (spoofing it to zeros would be a giveaway).
static volatile BOOLEAN      g_SpoofUuidValid = FALSE;
static CHAR                  g_SpoofSysManufacturer[64] = { 0 };
static CHAR                  g_SpoofSysProductName[64] = { 0 };
static CHAR                  g_SpoofSysVersion[32] = { 0 };
static CHAR                  g_SpoofBoardManufacturer[64] = { 0 };
static CHAR                  g_SpoofBoardProduct[64] = { 0 };
static CHAR                  g_SpoofChassisManufacturer[64] = { 0 };
// Spoof state flag: written with InterlockedExchange, read with
// InterlockedCompareExchange(&x, 1, 1) so concurrent install/remove and a
// query in flight on another CPU never observe a torn or stale decision.
static volatile LONG         g_FirmwareTableSpoofActive = 0;
#define SMBIOS_SPOOF_SET_ACTIVE(v)   InterlockedExchange((PLONG)&g_FirmwareTableSpoofActive, (v))
#define SMBIOS_SPOOF_IS_ACTIVE()     (InterlockedCompareExchange((PLONG)&g_FirmwareTableSpoofActive, 1, 1) != 0)


// Diagnostics from last discovery scan.
static ULONG                 g_FirmwareTableScanGuidMatches = 0;
static ULONG                 g_FirmwareTableScanSignatureHits = 0;
static UINT64                g_FirmwareTableScanFirstCandidate = 0;
static NTSTATUS              g_FirmwareTableScanStatus = STATUS_UNSUCCESSFUL;
static PVOID                 g_FirmwareTableScanModuleBase = NULL;
static ULONG                 g_FirmwareTableScanModuleSize = 0;
static NTSTATUS              g_FirmwareTableScanQueryStatus = STATUS_UNSUCCESSFUL;
static ULONG                 g_FirmwareTableScanModuleCount = 0;
static CHAR                  g_FirmwareTableScanFirstName[32] = { 0 };
static CHAR                  g_FirmwareTableScanFoundName[32] = { 0 };
static PVOID                 g_FirmwareTableScanRdataBase = NULL;
static ULONG                 g_FirmwareTableScanRdataSize = 0;
static ULONG                 g_FirmwareTableScanGuidRdataOffset = 0;
static PVOID                 g_FirmwareTableScanDataBase = NULL;
static ULONG                 g_FirmwareTableScanDataSize = 0;
static UINT8                 g_FirmwareTableScanObjectSnapshot[64] = { 0 };

// Use ZwQuerySystemInformation from kernel mode; Nt* does not perform the
// kernel-mode parameter probing that Zw* provides and can AV on some builds.
extern NTKERNELAPI NTSTATUS ZwQuerySystemInformation(
    _In_  ULONG SystemInformationClass,
    _Inout_ PVOID SystemInformation,
    _In_  ULONG SystemInformationLength,
    _Out_opt_ PULONG ReturnLength
);

// Fail-closed HVCI gate for the firmware-table provider hook.  With HVCI/KMCI
// enforced the kernel dispatches the provider handler through
// guard_dispatch_icall, which validates the target against the kernel
// CFGBitmap -- a handler outside the bitmap is a fail-fast bugcheck.  Never
// install the hook unless we can prove HVCI is off.
#ifndef SystemCodeIntegrityInformation
#define SystemCodeIntegrityInformation 103
#endif
#ifndef CODEINTEGRITY_OPTION_HVCI_KMCI_ENABLED
#define CODEINTEGRITY_OPTION_HVCI_KMCI_ENABLED 0x400
#endif

typedef struct _HVLAB_CODEINTEGRITY_INFO {
    ULONG Length;
    ULONG CodeIntegrityOptions;
} HVLAB_CODEINTEGRITY_INFO, *PHVLAB_CODEINTEGRITY_INFO;

static BOOLEAN SmbiosIsHvciEnforced(VOID)
{
    HVLAB_CODEINTEGRITY_INFO ci;
    RtlZeroMemory(&ci, sizeof(ci));
    ci.Length = sizeof(ci);
    NTSTATUS status = ZwQuerySystemInformation(SystemCodeIntegrityInformation,
                                               &ci, sizeof(ci), NULL);
    if (!NT_SUCCESS(status)) {
        // Cannot prove the hook is safe -> assume enforced (fail closed).
        SmbiosLogAppend("HvCore/SMBIOS: code integrity query failed 0x%08X, assuming HVCI enforced\n",
                        status);
        return TRUE;
    }
    SmbiosLogAppend("HvCore/SMBIOS: CodeIntegrityOptions=0x%08lX\n",
                    ci.CodeIntegrityOptions);
    return (ci.CodeIntegrityOptions & CODEINTEGRITY_OPTION_HVCI_KMCI_ENABLED) != 0;
}

#define SYSTEM_MODULE_INFORMATION 11

typedef struct _SYSTEM_MODULE_ENTRY {
    HANDLE Section;
    PVOID MappedBase;
    PVOID ImageBase;
    ULONG ImageSize;
    ULONG Flags;
    USHORT LoadOrderIndex;
    USHORT InitOrderIndex;
    USHORT LoadCount;
    USHORT OffsetToFileName;
    UCHAR FullPathName[256];
} SYSTEM_MODULE_ENTRY, *PSYSTEM_MODULE_ENTRY;

typedef struct _SYSTEM_MODULE_INFORMATION_BUFFER {
    ULONG Count;
    SYSTEM_MODULE_ENTRY Module[1];
} SYSTEM_MODULE_INFORMATION_BUFFER, *PSYSTEM_MODULE_INFORMATION_BUFFER;

static PVOID SmbiosFindModuleBaseNt(const char* name, PULONG outSize)
{
    if (outSize)
        *outSize = 0;

    ULONG need = 0;
    ULONG returned = 0;
    NTSTATUS status = ZwQuerySystemInformation(SYSTEM_MODULE_INFORMATION, &need, sizeof(need), &returned);
    g_FirmwareTableScanQueryStatus = status;
    if (status != STATUS_INFO_LENGTH_MISMATCH && status != STATUS_BUFFER_TOO_SMALL)
        return NULL;
    if (need == 0)
        need = returned;
    if (need == 0)
        return NULL;

    PSYSTEM_MODULE_INFORMATION_BUFFER info = NULL;
    for (int retry = 0; retry < 4; retry++) {
        if (info)
            ExFreePoolWithTag(info, 'MBS ');
        info = (PSYSTEM_MODULE_INFORMATION_BUFFER)ExAllocatePool2(POOL_FLAG_NON_PAGED, need, 'MBS ');
        if (!info) {
            g_FirmwareTableScanQueryStatus = STATUS_NO_MEMORY;
            return NULL;
        }
        RtlZeroMemory(info, need);
        status = ZwQuerySystemInformation(SYSTEM_MODULE_INFORMATION, info, need, &returned);
        g_FirmwareTableScanQueryStatus = status;
        if (NT_SUCCESS(status))
            break;
        if ((status == STATUS_INFO_LENGTH_MISMATCH || status == STATUS_BUFFER_TOO_SMALL) && returned > need) {
            need = returned;
            continue;
        }
        ExFreePoolWithTag(info, 'MBS ');
        return NULL;
    }

    PVOID base = NULL;
    ULONG size = 0;
    ULONG count = info->Count;
    g_FirmwareTableScanModuleCount = count;

    if (count > 0) {
        const char* firstName = (const char*)info->Module[0].FullPathName + info->Module[0].OffsetToFileName;
        SIZE_T firstLen = strlen(firstName);
        if (firstLen >= sizeof(g_FirmwareTableScanFirstName))
            firstLen = sizeof(g_FirmwareTableScanFirstName) - 1;
        RtlCopyMemory(g_FirmwareTableScanFirstName, firstName, firstLen);
        g_FirmwareTableScanFirstName[firstLen] = '\0';

        for (ULONG i = 0; i < count; i++) {
            const char* fileName = (const char*)info->Module[i].FullPathName + info->Module[i].OffsetToFileName;
            if (_stricmp(fileName, name) == 0) {
                base = info->Module[i].ImageBase;
                size = info->Module[i].ImageSize;
                SIZE_T foundLen = strlen(fileName);
                if (foundLen >= sizeof(g_FirmwareTableScanFoundName))
                    foundLen = sizeof(g_FirmwareTableScanFoundName) - 1;
                RtlCopyMemory(g_FirmwareTableScanFoundName, fileName, foundLen);
                g_FirmwareTableScanFoundName[foundLen] = '\0';
                break;
            }
        }
    }
    ExFreePoolWithTag(info, 'MBS ');
    if (outSize)
        *outSize = size;
    return base;
}

static PVOID SmbiosFindModuleBase(const char* name, PULONG outSize)
{
    if (outSize)
        *outSize = 0;

    // Try AuxKlib first (documented), but fall back to NtQuerySystemInformation
    // if AuxKlib returns an unexpected failure.
    ULONG need = 0;
    NTSTATUS status = AuxKlibQueryModuleInformation(&need, sizeof(AUX_MODULE_EXTENDED_INFO), NULL);
    g_FirmwareTableScanQueryStatus = status;
    if (status == STATUS_INFO_LENGTH_MISMATCH && need != 0) {
        PAUX_MODULE_EXTENDED_INFO modules =
            (PAUX_MODULE_EXTENDED_INFO)ExAllocatePool2(POOL_FLAG_NON_PAGED, need, 'MBS ');
        if (!modules) {
            g_FirmwareTableScanQueryStatus = STATUS_NO_MEMORY;
            return NULL;
        }
        RtlZeroMemory(modules, need);
        status = AuxKlibQueryModuleInformation(&need, sizeof(AUX_MODULE_EXTENDED_INFO), modules);
        g_FirmwareTableScanQueryStatus = status;

        PVOID base = NULL;
        ULONG size = 0;
        ULONG count = need / sizeof(AUX_MODULE_EXTENDED_INFO);
        g_FirmwareTableScanModuleCount = count;
        if (NT_SUCCESS(status) && count > 0) {
            const char* firstName = (const char*)modules[0].FullPathName + modules[0].FileNameOffset;
            SIZE_T firstLen = strlen(firstName);
            if (firstLen >= sizeof(g_FirmwareTableScanFirstName))
                firstLen = sizeof(g_FirmwareTableScanFirstName) - 1;
            RtlCopyMemory(g_FirmwareTableScanFirstName, firstName, firstLen);
            g_FirmwareTableScanFirstName[firstLen] = '\0';

            for (ULONG i = 0; i < count; i++) {
                const char* fileName = (const char*)modules[i].FullPathName + modules[i].FileNameOffset;
                if (_stricmp(fileName, name) == 0) {
                    base = modules[i].BasicInfo.ImageBase;
                    size = modules[i].ImageSize;
                    SIZE_T foundLen = strlen(fileName);
                    if (foundLen >= sizeof(g_FirmwareTableScanFoundName))
                        foundLen = sizeof(g_FirmwareTableScanFoundName) - 1;
                    RtlCopyMemory(g_FirmwareTableScanFoundName, fileName, foundLen);
                    g_FirmwareTableScanFoundName[foundLen] = '\0';
                    break;
                }
            }
        }
        ExFreePoolWithTag(modules, 'MBS ');
        if (outSize)
            *outSize = size;
        if (base)
            return base;
    }

    return SmbiosFindModuleBaseNt(name, outSize);
}

static BOOLEAN __declspec(noinline) SmbiosGetSectionBounds(
    _In_ PVOID moduleBase,
    _In_ ULONG moduleSize,
    _In_ const CHAR* sectionName,
    _Out_ UINT8** sectionStart,
    _Out_ ULONG* sectionSize)
{
    *sectionStart = NULL;
    *sectionSize = 0;

    if (!moduleBase || moduleSize < 0x1000)
        return FALSE;

    __try {
        PIMAGE_DOS_HEADER dos = (PIMAGE_DOS_HEADER)moduleBase;
        if (dos->e_magic != IMAGE_DOS_SIGNATURE)
            return FALSE;
        if ((ULONG)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64) > moduleSize)
            return FALSE;
        PIMAGE_NT_HEADERS64 nt = (PIMAGE_NT_HEADERS64)((UINT8*)moduleBase + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE)
            return FALSE;
        if (nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64)
            return FALSE;

        PIMAGE_SECTION_HEADER sec = IMAGE_FIRST_SECTION(nt);
        USHORT numSections = nt->FileHeader.NumberOfSections;
        for (USHORT i = 0; i < numSections; i++) {
            if (strncmp((const CHAR*)sec[i].Name, sectionName, IMAGE_SIZEOF_SHORT_NAME) == 0) {
                ULONG va = sec[i].VirtualAddress;
                ULONG vs = sec[i].Misc.VirtualSize;
                if (va == 0 || vs == 0)
                    return FALSE;
                if ((ULONG64)va + vs > moduleSize)
                    return FALSE;
                *sectionStart = (UINT8*)moduleBase + va;
                *sectionSize = vs;
                return TRUE;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return FALSE;
    }
    return FALSE;
}

static BOOLEAN SmbiosSignatureMatches(ULONG sig)
{
    // Compare the little-endian ULONG signature against known tag strings.
    return sig == 0x424D5352UL ||  // 'RSMB'
           sig == 0x49504341UL ||  // 'ACPI'
           sig == 0x49474552UL ||  // 'REGI'
           sig == 0x44535248UL ||  // 'HRSD'
           sig == 0x69424D53UL ||  // 'SMBi'
           sig == 0x49424D53UL;    // 'SMBI'
}

static BOOLEAN SmbiosObjectLooksValid(_In_ PMSSMBIOS_DATA_OBJECT obj)
{
    if (!obj)
        return FALSE;
    if (!SmbiosSignatureMatches(obj->Signature))
        return FALSE;
    if (obj->DataLength == 0 || obj->DataLength > SMBIOS_MAX_TABLE)
        return FALSE;
    if (obj->BufferSize == 0 || obj->BufferSize < obj->DataLength)
        return FALSE;
    return TRUE;
}

static PMSSMBIOS_DATA_OBJECT __declspec(noinline) SmbiosFindDataObject(PVOID moduleBase, ULONG moduleSize, const GUID* guid)
{
    g_FirmwareTableScanGuidMatches = 0;
    g_FirmwareTableScanSignatureHits = 0;
    g_FirmwareTableScanFirstCandidate = 0;

    if (!moduleBase || !moduleSize || !guid)
        return NULL;

    // The live MSSMBIOS_DATA_OBJECT resides in .data and contains the GUID at
    // offset 0x18.  Scan only .data (resident, not paged) and validate the
    // candidate object entirely within that section.
    UINT8* dataBase = NULL;
    ULONG dataSize = 0;
    if (!SmbiosGetSectionBounds(moduleBase, moduleSize, ".data", &dataBase, &dataSize)) {
        g_FirmwareTableScanStatus = STATUS_DATA_ERROR;
        return NULL;
    }
    g_FirmwareTableScanDataBase = dataBase;
    g_FirmwareTableScanDataSize = dataSize;

    DbgPrint(
               "HvCore/SMBIOS: scan moduleBase=%p size=0x%X data=[%p..0x%X]\n",
               moduleBase, moduleSize, dataBase, dataSize);

    PMSSMBIOS_DATA_OBJECT found = NULL;
    ULONG i = 0;
    while (i + sizeof(GUID) <= dataSize) {
        const GUID* g = (const GUID*)(dataBase + i);

        // Ensure every page touched by the 16-byte GUID comparison is resident.
        BOOLEAN guidPagesValid = TRUE;
        for (ULONG p = 0; p < sizeof(GUID); p += PAGE_SIZE) {
            if (!MmIsAddressValid((PVOID)((UINT8*)g + p))) {
                guidPagesValid = FALSE;
                break;
            }
        }
        if (!guidPagesValid) {
            i = ((i + PAGE_SIZE) & ~(PAGE_SIZE - 1));
            continue;
        }

        if (RtlCompareMemory(g, guid, sizeof(GUID)) != sizeof(GUID)) {
            i++;
            continue;
        }

        g_FirmwareTableScanGuidMatches++;

        PMSSMBIOS_DATA_OBJECT obj = (PMSSMBIOS_DATA_OBJECT)((UINT8*)g - FIELD_OFFSET(MSSMBIOS_DATA_OBJECT, Guid));
        DbgPrint(
                   "HvCore/SMBIOS: GUID match at %p -> candidate obj=%p\n",
                   g, obj);
        if ((UINT8*)obj < dataBase ||
            (UINT8*)obj + sizeof(MSSMBIOS_DATA_OBJECT) > dataBase + dataSize) {
            i++;
            continue;
        }
        if (((UINT_PTR)obj & (__alignof(MSSMBIOS_DATA_OBJECT) - 1)) != 0) {
            i++;
            continue;
        }

        // Ensure the whole candidate object is resident before touching fields.
        BOOLEAN objPagesValid = TRUE;
        for (ULONG p = 0; p < sizeof(MSSMBIOS_DATA_OBJECT); p += PAGE_SIZE) {
            if (!MmIsAddressValid((PVOID)((UINT8*)obj + p))) {
                objPagesValid = FALSE;
                break;
            }
        }
        if (!objPagesValid) {
            i++;
            continue;
        }

        if (g_FirmwareTableScanFirstCandidate == 0) {
            g_FirmwareTableScanFirstCandidate = (UINT64)(UINT_PTR)obj;
            __try {
                RtlCopyMemory(g_FirmwareTableScanObjectSnapshot,
                              (UINT8*)obj,
                              sizeof(g_FirmwareTableScanObjectSnapshot));
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                RtlZeroMemory(g_FirmwareTableScanObjectSnapshot,
                              sizeof(g_FirmwareTableScanObjectSnapshot));
            }
        }

        __try {
            if (SmbiosObjectLooksValid(obj)) {
                g_FirmwareTableScanSignatureHits++;
                DbgPrint(
                           "HvCore/SMBIOS: valid object sig=%08X len=%u bufsize=%u\n",
                           obj->Signature, obj->DataLength, obj->BufferSize);
                if (!found)
                    found = obj;
            } else {
                DbgPrint(
                           "HvCore/SMBIOS: candidate %p rejected sig=%08X len=%u bufsize=%u\n",
                           obj, obj->Signature, obj->DataLength, obj->BufferSize);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            DbgPrint("HvCore/SMBIOS: candidate %p raised on validation\n", obj);
        }
        i++;
    }
    return found;
}

static VOID SmbiosFirmwareTableLogObject(PMSSMBIOS_DATA_OBJECT obj)
{
    if (!obj)
        return;
    CHAR sig[5];
    RtlCopyMemory(sig, &obj->Signature, 4);
    sig[4] = '\0';
    DbgPrint(
               "HvCore/SMBIOS: obj=%p sig=%s len=%u bufsize=%u buf=%p\n",
               obj, sig, obj->DataLength, obj->BufferSize, obj->DataBuffer);
    if (obj->DataBuffer && obj->DataLength) {
        UINT8* b = (UINT8*)obj->DataBuffer;
        DbgPrint("HvCore/SMBIOS: buf[0..31] = %02X %02X %02X %02X %02X %02X %02X %02X ...\n",
                 b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
    }
}

NTSTATUS SmbiosDiscoverFirmwareTableObject(_Out_ PMSSMBIOS_DATA_OBJECT* outObj)
{
    if (!outObj)
        return STATUS_INVALID_PARAMETER;
    *outObj = NULL;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
        DbgPrint(
                   "HvCore/SMBIOS: SmbiosDiscoverFirmwareTableObject called at IRQL %d\n",
                   (ULONG)KeGetCurrentIrql());
        g_FirmwareTableScanStatus = STATUS_INVALID_DEVICE_STATE;
        return STATUS_INVALID_DEVICE_STATE;
    }

    ULONG imageSize = 0;
    PVOID base = SmbiosFindModuleBase("mssmbios.sys", &imageSize);
    g_FirmwareTableScanModuleBase = base;
    g_FirmwareTableScanModuleSize = imageSize;
    if (!base || !imageSize) {
        DbgPrint(
                   "HvCore/SMBIOS: mssmbios.sys base not found\n");
        g_FirmwareTableScanStatus = STATUS_NOT_FOUND;
        return STATUS_NOT_FOUND;
    }
    DbgPrint(
               "HvCore/SMBIOS: mssmbios.sys base = %p size = 0x%X\n", base, imageSize);

    // Snapshot the first 32 bytes of .rdata and the 32 bytes around the known
    // GUID file offset (0x4038 -> RVA 0x238 inside .rdata) so we can diagnose
    // section parsing without relying on debug output capture.
    {
        UINT8* rdataBase = NULL;
        ULONG  rdataSize = 0;
        if (SmbiosGetSectionBounds(base, imageSize, ".rdata", &rdataBase, &rdataSize)) {
            g_FirmwareTableScanRdataBase = rdataBase;
            g_FirmwareTableScanRdataSize = rdataSize;
            const ULONG snapLen = sizeof(g_FirmwareTableScanFirstName);

            // Find the actual offset of the GUID inside .rdata by brute-force
            // comparison (resident section, so this is safe).
            g_FirmwareTableScanGuidRdataOffset = 0;
            ULONG guidOff = 0;
            while (guidOff + sizeof(GUID) <= rdataSize) {
                if (RtlCompareMemory(rdataBase + guidOff, &g_MssmbiosGuidSmbios, sizeof(GUID)) == sizeof(GUID)) {
                    g_FirmwareTableScanGuidRdataOffset = guidOff;
                    break;
                }
                guidOff++;
            }

            // Snapshot 32 bytes before the GUID (likely object header) and 32
            // bytes at the GUID for layout diagnosis.
            RtlZeroMemory(g_FirmwareTableScanFirstName, snapLen);
            if (g_FirmwareTableScanGuidRdataOffset >= snapLen)
                RtlCopyMemory(g_FirmwareTableScanFirstName,
                              rdataBase + g_FirmwareTableScanGuidRdataOffset - snapLen,
                              snapLen);

            RtlZeroMemory(g_FirmwareTableScanFoundName, snapLen);
            if (g_FirmwareTableScanGuidRdataOffset != 0 &&
                rdataSize >= g_FirmwareTableScanGuidRdataOffset + snapLen) {
                RtlCopyMemory(g_FirmwareTableScanFoundName,
                              rdataBase + g_FirmwareTableScanGuidRdataOffset,
                              snapLen);
            }
        }
    }

    PMSSMBIOS_DATA_OBJECT obj = SmbiosFindDataObject(base, imageSize, &g_MssmbiosGuidSmbios);
    if (!obj) {
        DbgPrint(
                   "HvCore/SMBIOS: SMBiosDriverSMBiosObject not found by GUID (matches=%u sigHits=%u firstCandidate=%p)\n",
                   g_FirmwareTableScanGuidMatches, g_FirmwareTableScanSignatureHits,
                   (PVOID)(UINT_PTR)g_FirmwareTableScanFirstCandidate);
        g_FirmwareTableScanStatus = STATUS_NOT_FOUND;
        return STATUS_NOT_FOUND;
    }

    SmbiosFirmwareTableLogObject(obj);
    g_FirmwareTableScanStatus = STATUS_SUCCESS;
    *outObj = obj;
    return STATUS_SUCCESS;
}

#define SMBIOS_SCAN_BASE    0xE0000
#define SMBIOS_SCAN_SIZE    0x20000     // 0xE0000..0xFFFFF (128KB)
#define SMBIOS_MAX_STRUCTS  512         // defensive walk cap
#define SMBIOS_MAX_TABLE    0x10000     // DMI table > 64KB = suspicious EPS
#ifndef ALIGN_UP
#define ALIGN_UP(x, a)      (((x) + (a) - 1) & ~((a) - 1))
#endif

static UINT64 SmbiosFnv1a(_In_ const UINT8* data, _In_ ULONG len)
{
    UINT64 h = 14695981039346656037ULL;
    for (ULONG i = 0; i < len; i++) {
        h ^= data[i];
        h *= 1099511628211ULL;
    }
    return h;
}

// Temporary persistent log on disk because kernel debug output capture is not
// reliable on this test machine.
static BOOLEAN g_LogTruncatedThisBoot = FALSE;

static VOID SmbiosLogAppendRaw(const char* msg, SIZE_T len)
{
    if (!msg || !len)
        return;
    __try {
        UNICODE_STRING path;
        RtlInitUnicodeString(&path, L"\\??\\C:\\Windows\\Temp\\hvsmbios.log");
        OBJECT_ATTRIBUTES oa;
        InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
        IO_STATUS_BLOCK iosb;
        HANDLE h = NULL;
        // Truncate on the first write of each boot so the log always reflects
        // the current session (the previous boot may still hold the handle
        // when userspace tries to delete the file, making 'del' unreliable).
        ACCESS_MASK access = FILE_APPEND_DATA | SYNCHRONIZE;
        ULONG disposition = FILE_OPEN_IF;
        if (!g_LogTruncatedThisBoot) {
            access |= FILE_WRITE_DATA;
            disposition = FILE_OVERWRITE_IF;
        }
        NTSTATUS status = ZwCreateFile(&h,
                                       access,
                                       &oa,
                                       &iosb,
                                       NULL,
                                       FILE_ATTRIBUTE_NORMAL,
                                       FILE_SHARE_READ,
                                       disposition,
                                       FILE_SYNCHRONIZE_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                                       NULL,
                                       0);
        if (NT_SUCCESS(status) && h) {
            g_LogTruncatedThisBoot = TRUE;
            ZwWriteFile(h, NULL, NULL, NULL, &iosb, (PVOID)msg, (ULONG)len, NULL, NULL);
            ZwClose(h);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static VOID SmbiosLogAppend(const char* fmt, ...)
{
    __try {
        char buf[512];
        va_list args;
        va_start(args, fmt);
        RtlStringCbVPrintfA(buf, sizeof(buf), fmt, args);
        va_end(args);
        SmbiosLogAppendRaw(buf, strlen(buf));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static BOOLEAN SmbiosChecksumOk(const UINT8* p, UINT32 len)
{
    UINT8 sum = 0;
    for (UINT32 i = 0; i < len; i++)
        sum += p[i];
    return sum == 0;
}

static VOID SmbiosEmit(PHV_SMBIOS_INFO info, UINT32 type, UINT32 field,
                       UINT32 instance, UINT64 gpa, const UINT8* val,
                       UINT32 len)
{
    if (info->ItemCount >= HV_SMBIOS_MAX_ITEMS || !len)
        return;
    if (len > HV_SMBIOS_ITEM_VALUE_MAX)
        len = HV_SMBIOS_ITEM_VALUE_MAX;
    PHV_SMBIOS_ITEM it = &info->Items[info->ItemCount++];
    it->StructType = type;
    it->Field      = field;
    it->Instance   = instance;
    it->Gpa        = gpa;
    it->Length     = len;
    RtlCopyMemory(it->Value, val, len);
}

static VOID SmbiosEmitStrField(PHV_SMBIOS_INFO info, UINT32 type, UINT32 field,
                               UINT32 instance, const UINT8* st, UINT32 hlen,
                               UINT32 fieldOff, UINT64 structGpa, UINT32 rem)
{
    if (fieldOff >= hlen)
        return;
    UINT8 idx = st[fieldOff];
    if (!idx)
        return;

    const UINT8* strBase = st + hlen;
    UINT32 strMax = (hlen < rem) ? rem - hlen : 0;
    UINT32 p = 0;
    UINT8  cur = 1;
    while (p < strMax) {
        UINT32 slen = 0;
        while (p + slen < strMax && strBase[p + slen])
            slen++;
        if (!slen)
            return;
        if (p + slen >= strMax)
            return;
        if (cur == idx) {
            SmbiosEmit(info, type, field, instance,
                       structGpa + hlen + p, strBase + p, slen);
            return;
        }
        p += slen + 1;
        cur++;
    }
}

static VOID SmbiosParseTable(const UINT8* tb, UINT32 len, UINT64 tableGpa,
                             UINT32 maxStructs, PHV_SMBIOS_INFO info)
{
    UINT32 pos = 0, n = 0;
    UINT32 inst[256];
    RtlZeroMemory(inst, sizeof(inst));

    while (pos + 4 <= len && n < maxStructs && n < SMBIOS_MAX_STRUCTS) {
        UINT32 type = tb[pos];
        UINT32 hlen = tb[pos + 1];
        if (hlen < 4 || pos + hlen > len)
            break;

        UINT32 p = pos + hlen, end = 0;
        for (;;) {
            if (p >= len) break;
            if (tb[p] == 0) { end = p + 1; break; }
            while (p < len && tb[p]) p++;
            if (p >= len) break;
            p++;
        }
        if (!end || end > len)
            break;

        if (type == 127) {
            n++;
            break;
        }

        UINT32 in = inst[type & 0xFF]++;
        UINT64 structGpa = tableGpa + pos;
        const UINT8* st = tb + pos;
        UINT32 rem = len - pos;

        switch (type) {
        case 0:  // BIOS Information
            SmbiosEmitStrField(info, 0, HV_SMBIOS_FIELD_VENDOR,  in, st, hlen, 0x04, structGpa, rem);
            SmbiosEmitStrField(info, 0, HV_SMBIOS_FIELD_VERSION, in, st, hlen, 0x05, structGpa, rem);
            break;
        case 1:  // System Information
            SmbiosEmitStrField(info, 1, HV_SMBIOS_FIELD_MANUF,   in, st, hlen, 0x04, structGpa, rem);
            SmbiosEmitStrField(info, 1, HV_SMBIOS_FIELD_PRODUCT, in, st, hlen, 0x05, structGpa, rem);
            SmbiosEmitStrField(info, 1, HV_SMBIOS_FIELD_SERIAL,  in, st, hlen, 0x07, structGpa, rem);
            if (hlen >= 0x18)
                SmbiosEmit(info, 1, HV_SMBIOS_FIELD_UUID, in,
                           structGpa + 0x08, st + 0x08, 16);
            if (hlen > 0x19)
                SmbiosEmitStrField(info, 1, HV_SMBIOS_FIELD_SKU, in, st, hlen, 0x19, structGpa, rem);
            if (hlen > 0x1A)
                SmbiosEmitStrField(info, 1, HV_SMBIOS_FIELD_FAMILY, in, st, hlen, 0x1A, structGpa, rem);
            break;
        case 2:  // Baseboard Information
            SmbiosEmitStrField(info, 2, HV_SMBIOS_FIELD_MANUF,   in, st, hlen, 0x04, structGpa, rem);
            SmbiosEmitStrField(info, 2, HV_SMBIOS_FIELD_PRODUCT, in, st, hlen, 0x05, structGpa, rem);
            SmbiosEmitStrField(info, 2, HV_SMBIOS_FIELD_SERIAL,  in, st, hlen, 0x07, structGpa, rem);
            if (hlen > 0x08)
                SmbiosEmitStrField(info, 2, HV_SMBIOS_FIELD_ASSETTAG, in, st, hlen, 0x08, structGpa, rem);
            break;
        case 3:  // Chassis Information
            SmbiosEmitStrField(info, 3, HV_SMBIOS_FIELD_MANUF,   in, st, hlen, 0x04, structGpa, rem);
            SmbiosEmitStrField(info, 3, HV_SMBIOS_FIELD_SERIAL,  in, st, hlen, 0x06, structGpa, rem);
            if (hlen > 0x07)
                SmbiosEmitStrField(info, 3, HV_SMBIOS_FIELD_ASSETTAG, in, st, hlen, 0x07, structGpa, rem);
            break;
        }
        n++;
        pos = end;
    }
    info->StructCount = n;
}

NTSTATUS HicSmbiosDiscover(PHV_SMBIOS_INFO out)
{
    if (!out)
        return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(out, sizeof(*out));

    PHYSICAL_ADDRESS base;
    base.QuadPart = SMBIOS_SCAN_BASE;
    UINT8* rom = (UINT8*)MmMapIoSpace(base, SMBIOS_SCAN_SIZE, MmNonCached);
    if (!rom)
        return STATUS_INSUFFICIENT_RESOURCES;

    // Some firmware images contain multiple SMBIOS anchors (e.g. a stale v2
    // EPS and the live v3 EPS).  Pick the valid anchor with the largest
    // reported table length so we shadow the same table the OS exposes via
    // GetSystemFirmwareTable / SystemFirmwareTableInformation.
    typedef struct _CANDIDATE {
        UINT32 Version;
        UINT32 AnchorGpa;
        UINT32 TableLength;
        UINT64 TableGpa;
        UINT32 StructCount;
    } CANDIDATE;
    CANDIDATE best = { 0 };
    BOOLEAN found = FALSE;

    for (UINT32 off = 0; off + 0x20 <= SMBIOS_SCAN_SIZE; off += 16) {
        const UINT8* eps = rom + off;

        if (eps[0] == '_' && eps[1] == 'S' && eps[2] == 'M' &&
            eps[3] == '3' && eps[4] == '_') {
            UINT32 elen = eps[6];
            if (elen >= 0x18 && off + elen <= SMBIOS_SCAN_SIZE &&
                SmbiosChecksumOk(eps, elen)) {
                UINT32 len = *(const UINT32*)(eps + 0x0C);
                UINT64 gpa = *(const UINT64*)(eps + 0x10);
                if (!found || len > best.TableLength) {
                    best.Version     = 3;
                    best.AnchorGpa   = SMBIOS_SCAN_BASE + off;
                    best.TableLength = len;
                    best.TableGpa    = gpa;
                    best.StructCount = 0;
                    found = TRUE;
                }
            }
        }

        if (eps[0] == '_' && eps[1] == 'S' && eps[2] == 'M' && eps[3] == '_') {
            UINT32 elen = eps[5];
            if (elen >= 0x1F && off + elen <= SMBIOS_SCAN_SIZE &&
                SmbiosChecksumOk(eps, elen) &&
                eps[0x10] == '_' && eps[0x11] == 'D' && eps[0x12] == 'M' &&
                eps[0x13] == 'I' && eps[0x14] == '_') {
                UINT32 len = *(const UINT16*)(eps + 0x16);
                UINT64 gpa = *(const UINT32*)(eps + 0x18);
                UINT32 structs = *(const UINT16*)(eps + 0x1C);
                if (!found || len > best.TableLength) {
                    best.Version     = 2;
                    best.AnchorGpa   = SMBIOS_SCAN_BASE + off;
                    best.TableLength = len;
                    best.TableGpa    = gpa;
                    best.StructCount = structs;
                    found = TRUE;
                }
            }
        }
    }
    MmUnmapIoSpace(rom, SMBIOS_SCAN_SIZE);
    if (!found)
        return STATUS_NOT_FOUND;

    out->Version     = best.Version;
    out->AnchorGpa   = best.AnchorGpa;
    out->TableLength = best.TableLength;
    out->TableGpa    = best.TableGpa;
    out->StructCount = best.StructCount;

    if (!out->TableLength || out->TableLength > SMBIOS_MAX_TABLE ||
        out->TableGpa < 0x1000 || out->TableGpa > (64ULL << 30))
        return STATUS_NOT_FOUND;

    PHYSICAL_ADDRESS tpa;
    tpa.QuadPart = out->TableGpa;
    UINT8* tb = (UINT8*)MmMapIoSpace(tpa, out->TableLength, MmNonCached);
    if (!tb)
        return STATUS_INSUFFICIENT_RESOURCES;

    UINT32 epsStructs = out->StructCount;
    UINT32 maxS = (out->Version == 2 && epsStructs)
                ? epsStructs : SMBIOS_MAX_STRUCTS;
    SmbiosParseTable(tb, out->TableLength, out->TableGpa, maxS, out);
    if (out->Version == 2)
        out->StructCount = epsStructs;

    MmUnmapIoSpace(tb, out->TableLength);
    return STATUS_SUCCESS;
}

// ============================================================================
// Shadow table construction helpers
// ============================================================================

// Return a pointer to string number 'idx' (1-based) inside the string-set,
// or NULL if the index is out of range.  '*outLen' receives the byte length
// of the string slot (number of bytes until the next NUL).
static UINT8* SmbiosGetStringPtr(UINT8* shadow, UINT32 tableLen,
                                  const UINT8* st, UINT32 hlen,
                                  UINT8 idx, UINT32* outLen)
{
    if (!idx || !outLen)
        return NULL;

    UINT32 offset = (UINT32)(st - shadow);
    if (offset + hlen > tableLen)
        return NULL;

    UINT8* s = (UINT8*)st + hlen;
    UINT8 cur = 1;
    while ((UINT32)(s - shadow) < tableLen) {
        if (*s == 0)
            return NULL; // double-NUL terminator reached before idx
        if (cur == idx) {
            UINT32 slen = 0;
            while ((UINT32)(s + slen - shadow) < tableLen && s[slen])
                slen++;
            *outLen = slen;
            return s;
        }
        while ((UINT32)(s - shadow) < tableLen && *s)
            s++;
        if ((UINT32)(s - shadow) >= tableLen)
            return NULL;
        s++; // skip NUL between strings
        cur++;
    }
    return NULL;
}

static UINT32 SmbiosStrLenA(const CHAR* s)
{
    UINT32 n = 0;
    while (s && s[n])
        n++;
    return n;
}

// Replace string number 'idx' (1-based) inside the string-set with 'replacement'.
// The replacement is truncated or zero-padded to fit the original string length.
static VOID SmbiosPatchStringInPlace(UINT8* shadow, UINT32 tableLen,
                                      const UINT8* st, UINT32 hlen,
                                      UINT32 fieldOff, const CHAR* replacement)
{
    if (fieldOff >= hlen || !replacement)
        return;
    UINT8 idx = st[fieldOff];
    if (!idx)
        return;

    UINT32 slen = 0;
    UINT8* s = SmbiosGetStringPtr(shadow, tableLen, st, hlen, idx, &slen);
    if (!s || !slen)
        return;

    UINT32 replLen = SmbiosStrLenA(replacement);
    if (replLen > slen)
        replLen = slen;
    RtlCopyMemory(s, replacement, replLen);
    for (UINT32 i = replLen; i < slen; i++)
        s[i] = 0;
}

static VOID SmbiosPatchType1(UINT8* shadow, UINT32 tableLen,
                              const UINT8* st, UINT32 hlen,
                              PHIC_HARDWARE_PROFILE profile)
{
    SmbiosPatchStringInPlace(shadow, tableLen, st, hlen, 0x04, profile->SmbiosSystemManufacturer);
    SmbiosPatchStringInPlace(shadow, tableLen, st, hlen, 0x05, profile->SmbiosSystemProductName);
    SmbiosPatchStringInPlace(shadow, tableLen, st, hlen, 0x07, "To be filled by O.E.M.");
    if (hlen > 0x19)
        SmbiosPatchStringInPlace(shadow, tableLen, st, hlen, 0x19, "To be filled by O.E.M.");
    if (hlen > 0x1A)
        SmbiosPatchStringInPlace(shadow, tableLen, st, hlen, 0x1A, profile->SmbiosSystemProductName);
    // UUID patch (optional): keep original for now to avoid breaking boot checks
    UNREFERENCED_PARAMETER(profile);
}

static VOID SmbiosPatchType2(UINT8* shadow, UINT32 tableLen,
                              const UINT8* st, UINT32 hlen,
                              PHIC_HARDWARE_PROFILE profile)
{
    SmbiosPatchStringInPlace(shadow, tableLen, st, hlen, 0x04, profile->SmbiosBoardManufacturer);
    SmbiosPatchStringInPlace(shadow, tableLen, st, hlen, 0x05, profile->SmbiosBoardProduct);
    SmbiosPatchStringInPlace(shadow, tableLen, st, hlen, 0x07, "To be filled by O.E.M.");
    if (hlen > 0x08)
        SmbiosPatchStringInPlace(shadow, tableLen, st, hlen, 0x08, "To be filled by O.E.M.");
}

static VOID SmbiosPatchType3(UINT8* shadow, UINT32 tableLen,
                              const UINT8* st, UINT32 hlen,
                              PHIC_HARDWARE_PROFILE profile)
{
    SmbiosPatchStringInPlace(shadow, tableLen, st, hlen, 0x04, profile->SmbiosChassisManufacturer);
    SmbiosPatchStringInPlace(shadow, tableLen, st, hlen, 0x06, "To be filled by O.E.M.");
    if (hlen > 0x07)
        SmbiosPatchStringInPlace(shadow, tableLen, st, hlen, 0x07, "To be filled by O.E.M.");
}

// Build a raw (headerless) spoofed SMBIOS table using the supplied profile.
// Caller must free *outTable with SmbiosFreeRawTable().
NTSTATUS SmbiosBuildRawTable(PHIC_HARDWARE_PROFILE profile,
                              PUINT8* outTable,
                              PUINT32 outLength)
{
    if (!profile || !outTable || !outLength)
        return STATUS_INVALID_PARAMETER;

    HV_SMBIOS_INFO info;
    NTSTATUS status = HicSmbiosDiscover(&info);
    if (!NT_SUCCESS(status))
        return status;
    if (!info.TableLength || !info.TableGpa)
        return STATUS_NOT_FOUND;

    PHYSICAL_ADDRESS tpa;
    tpa.QuadPart = info.TableGpa;
    UINT8* original = (UINT8*)MmMapIoSpace(tpa, info.TableLength, MmNonCached);
    if (!original)
        return STATUS_INSUFFICIENT_RESOURCES;

    UINT8* table = (UINT8*)ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                           info.TableLength,
                                           'MBS ');
    if (!table) {
        MmUnmapIoSpace(original, info.TableLength);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlCopyMemory(table, original, info.TableLength);
    MmUnmapIoSpace(original, info.TableLength);

    // Walk table and patch Type 1/2/3 string fields
    UINT32 pos = 0;
    UINT32 patchedTypes = 0;
    while (pos + 4 <= info.TableLength) {
        UINT32 type = table[pos];
        UINT32 hlen = table[pos + 1];
        if (hlen < 4 || pos + hlen > info.TableLength)
            break;

        UINT32 p = pos + hlen;
        UINT32 end = 0;
        while (p + 1 < info.TableLength) {
            if (table[p] == 0) {
                if (table[p + 1] == 0) {
                    end = p + 2;
                    break;
                }
                // empty string slot: skip the 0x00 and look at the next char
                p++;
                continue;
            }
            while (p < info.TableLength && table[p] != 0)
                p++;
            // loop top will inspect this NUL (terminator or empty slot)
        }
        if (end == 0 || end > info.TableLength)
            break;

        UINT8* st = table + pos;
        switch (type) {
        case 1: SmbiosPatchType1(table, info.TableLength, st, hlen, profile); patchedTypes |= 1; break;
        case 2: SmbiosPatchType2(table, info.TableLength, st, hlen, profile); patchedTypes |= 2; break;
        case 3: SmbiosPatchType3(table, info.TableLength, st, hlen, profile); patchedTypes |= 4; break;
        }

        if (type == 127)
            break;
        pos = end;
    }

    {
        UINT64 h = 14695981039346656037ULL;
        for (UINT32 i = 0; i < info.TableLength; i++) {
            h ^= table[i];
            h *= 1099511628211ULL;
        }
        SmbiosLogAppend("HvCore/SMBIOS: raw table patchedTypes=%u hash=%016llX\n",
                        patchedTypes, h);
    }

    *outTable = table;
    *outLength = info.TableLength;
    return STATUS_SUCCESS;
}

VOID SmbiosFreeRawTable(PUINT8 table)
{
    if (table)
        ExFreePoolWithTag(table, 'MBS ');
}

static NTSTATUS SmbiosBuildShadowTable(PHV_SMBIOS_INFO info,
                                        PHIC_HARDWARE_PROFILE profile,
                                        PUINT8* outShadow,
                                        PUINT32 outPages)
{
    if (!info || !profile || !outShadow || !outPages)
        return STATUS_INVALID_PARAMETER;
    if (!info->TableLength || !info->TableGpa)
        return STATUS_NOT_FOUND;

    PUINT8 raw = NULL;
    UINT32 rawLen = 0;
    NTSTATUS status = SmbiosBuildRawTable(profile, &raw, &rawLen);
    if (!NT_SUCCESS(status))
        return status;
    if (rawLen != info->TableLength) {
        SmbiosFreeRawTable(raw);
        return STATUS_DATA_ERROR;
    }

    UINT32 pages = (info->TableLength + PAGE_SIZE - 1) / PAGE_SIZE;
    UINT32 allocSize = pages * PAGE_SIZE;
    UINT8* shadow = (UINT8*)ExAllocatePool2(POOL_FLAG_NON_PAGED, allocSize, 'MBS ');
    if (!shadow) {
        SmbiosFreeRawTable(raw);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlZeroMemory(shadow, allocSize);
    RtlCopyMemory(shadow, raw, info->TableLength);
    SmbiosFreeRawTable(raw);

    *outShadow = shadow;
    *outPages  = pages;
    return STATUS_SUCCESS;
}

// ============================================================================
// SystemFirmwareTableInformation object patch / restore
// ============================================================================

static NTSTATUS SmbiosPatchFirmwareTableObject(
    _In_ PMSSMBIOS_DATA_OBJECT obj)
{
    g_FirmwareTablePatchStatus = STATUS_UNSUCCESSFUL;

    if (!obj)
        return STATUS_INVALID_PARAMETER;

    // Validate the object fields are readable and look sane before touching
    // anything.  A wrong offset or stale object must not propagate.
    PVOID origBuffer = NULL;
    ULONG origLength = 0;
    ULONG origBufSize = 0;
    __try {
        origBuffer  = obj->DataBuffer;
        origLength  = obj->DataLength;
        origBufSize = obj->BufferSize;
        g_FirmwareTableOriginalLength    = origLength;
        g_FirmwareTableBufferSize        = origBufSize;
        if (origLength == 0 || origLength > SMBIOS_MAX_TABLE ||
            origBufSize == 0 || origBufSize < origLength ||
            origBufSize > SMBIOS_MAX_TABLE * 16) {
            SmbiosLogAppend("HvCore/SMBIOS: patch rejected obj=%p origLen=%u origBufSize=%u\n",
                            obj, origLength, origBufSize);
            g_FirmwareTablePatchStatus = STATUS_DATA_ERROR;
            return STATUS_DATA_ERROR;
        }
        // Touch the first and last byte of the original buffer to make sure it
        // is mapped; if this raises we picked the wrong object.
        volatile UINT8 probeFirst = ((UINT8*)origBuffer)[0];
        volatile UINT8 probeLast  = ((UINT8*)origBuffer)[origLength - 1];
        UNREFERENCED_PARAMETER(probeFirst);
        UNREFERENCED_PARAMETER(probeLast);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_FirmwareTablePatchStatus = STATUS_ACCESS_VIOLATION;
        return STATUS_ACCESS_VIOLATION;
    }

    // Save a copy of the original table once so we can restore byte-for-byte.
    if (!g_FirmwareTableOriginalBufferCopy) {
        g_FirmwareTableOriginalBufferCopy =
            ExAllocatePool2(POOL_FLAG_NON_PAGED, origLength, 'MBS ');
        if (!g_FirmwareTableOriginalBufferCopy) {
            g_FirmwareTablePatchStatus = STATUS_NO_MEMORY;
            return STATUS_NO_MEMORY;
        }
        __try {
            RtlCopyMemory(g_FirmwareTableOriginalBufferCopy, origBuffer, origLength);
            g_FirmwareTableOriginalCopyLength = origLength;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ExFreePoolWithTag(g_FirmwareTableOriginalBufferCopy, 'MBS ');
            g_FirmwareTableOriginalBufferCopy = NULL;
            g_FirmwareTablePatchStatus = STATUS_ACCESS_VIOLATION;
            return STATUS_ACCESS_VIOLATION;
        }
    }

    // Build the patched table on a private working copy at PASSIVE_LEVEL (the
    // parse must never run under the object's spin lock).  Then swap the bytes
    // under the lock in one short copy so the WMI QueryWmiDataBlock callback
    // always sees a consistent table.
    {
        PUCHAR work = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, origLength, 'MBS ');
        if (!work) {
            g_FirmwareTablePatchStatus = STATUS_NO_MEMORY;
            return STATUS_NO_MEMORY;
        }
        __try {
            RtlCopyMemory(work, origBuffer, origLength);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ExFreePoolWithTag(work, 'MBS ');
            g_FirmwareTablePatchStatus = STATUS_ACCESS_VIOLATION;
            return STATUS_ACCESS_VIOLATION;
        }

        // work is already a private copy -> patch it directly (avoid
        // allocating a second copy inside SmbiosPatchRawTableInPlace).
        ULONG patched = SmbiosPatchRawTableWorker(work, origLength);
        SmbiosLogAppend("HvCore/SMBIOS: surgical patch modified %u structures\n", patched);

        KIRQL oldIrql;
        KeAcquireSpinLock(&obj->Lock, &oldIrql);
        __try {
            RtlCopyMemory(origBuffer, work, origLength);
        } __finally {
            KeReleaseSpinLock(&obj->Lock, oldIrql);
        }
        ExFreePoolWithTag(work, 'MBS ');
    }

    g_FirmwareTableObject             = obj;
    g_FirmwareTableOriginalBuffer     = origBuffer;
    g_FirmwareTableOriginalLength     = origLength;
    g_FirmwareTableOriginalBufferSize = origBufSize;
    g_FirmwareTablePatchStatus        = STATUS_SUCCESS;

    SmbiosLogAppend("HvCore/SMBIOS: patched firmware-table object in-place (surgical) obj=%p DataBuffer=%p len=%u\n",
                    obj, origBuffer, origLength);
    return STATUS_SUCCESS;
}

static VOID SmbiosRestoreFirmwareTableObject(VOID)
{
    if (!g_FirmwareTableObject)
        return;

    // Restore the original bytes under the same lock.
    if (g_FirmwareTableOriginalBuffer && g_FirmwareTableOriginalBufferCopy &&
        g_FirmwareTableOriginalCopyLength) {
        KIRQL oldIrql;
        KeAcquireSpinLock(&g_FirmwareTableObject->Lock, &oldIrql);
        __try {
            RtlCopyMemory(g_FirmwareTableOriginalBuffer,
                          g_FirmwareTableOriginalBufferCopy,
                          g_FirmwareTableOriginalCopyLength);
        } __finally {
            KeReleaseSpinLock(&g_FirmwareTableObject->Lock, oldIrql);
        }
    }

    if (g_FirmwareTableOriginalBufferCopy) {
        ExFreePoolWithTag(g_FirmwareTableOriginalBufferCopy, 'MBS ');
        g_FirmwareTableOriginalBufferCopy = NULL;
        g_FirmwareTableOriginalCopyLength = 0;
    }

    DbgPrint("HvCore/SMBIOS: restored firmware-table object, DataBuffer=%p, DataLength=%u\n",
             g_FirmwareTableOriginalBuffer, g_FirmwareTableOriginalLength);

    g_FirmwareTableObject             = NULL;
    g_FirmwareTableOriginalBuffer     = NULL;
    g_FirmwareTableOriginalLength     = 0;
    g_FirmwareTableOriginalBufferSize = 0;
    g_FirmwareTableShadowLength       = 0;
}

// ============================================================================
// In-place SMBIOS raw-table patch (same size: UUID + length-preserving strings)
// ============================================================================

// Bounded strlen: never reads past 'end'.
static ULONG SmbiosBoundedStringLength(PUCHAR s, PUCHAR end)
{
    ULONG len = 0;
    while (s + len < end && s[len] != 0)
        len++;
    return len;
}

// Replace a NUL-terminated SMBIOS string with the profile value, preserving
// the exact byte length of the original slot (pad with spaces / truncate) so
// structure offsets and the total table length never change.
static VOID SmbiosOverwriteStringSlot(PUCHAR slot, ULONG slotLen, const CHAR* value)
{
    if (!slot || !slotLen || !value)
        return;

    ULONG i = 0;
    ULONG valueLen = (ULONG)strlen(value);
    ULONG copyLen = (valueLen < (slotLen - 1)) ? valueLen : (slotLen - 1);
    for (; i < copyLen; i++)
        slot[i] = (UCHAR)value[i];
    // Pad the remainder with spaces so the following strings keep their
    // offsets, then terminate.
    for (; i < slotLen - 1; i++)
        slot[i] = ' ';
    slot[slotLen - 1] = 0;
}

// Patch a string by its 1-based index inside the structure's string set.
static VOID SmbiosPatchIndexedString(PUCHAR structBase, PUCHAR stringsArea,
                                     PUCHAR tableEnd, UCHAR index, const CHAR* value)
{
    UNREFERENCED_PARAMETER(structBase);
    if (!index || !value || !value[0])
        return;

    PUCHAR s = stringsArea;
    UCHAR current = 1;
    while (s < tableEnd && *s) {
        ULONG slotLen = SmbiosBoundedStringLength(s, tableEnd) + 1;
        if (current == index) {
            SmbiosOverwriteStringSlot(s, slotLen, value);
            return;
        }
        s += slotLen;
        current++;
    }
}

// Worker: walk the raw DMI table and overwrite the spoofable fields in place.
// This is called either on a buffer the caller already copied, or by
// SmbiosPatchRawTableInPlace on its own private copy, so any unexpected fault
// during parsing never touches the original caller's buffer.
static ULONG SmbiosPatchRawTableWorker(PUCHAR table, ULONG tableLen)
{
    if (!table || !tableLen)
        return 0;

    ULONG patched = 0;
    PUCHAR p = table;
    PUCHAR end = table + tableLen;

    // The mssmbios data-object buffer carries an 8-byte header before the DMI
    // table: [+0]=version/revision packed, [+4]=DMI table size.  If the bytes
    // at offset 0 do not parse as a valid structure (length < 4) but offset 8
    // does, skip the header.
    __try {
        if (tableLen >= 8 && (table[1] < 4) &&
            (table[8 + 1] >= 4) && (*(ULONG*)(table + 4) == tableLen - 8)) {
            p = table + 8;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }

    __try {
        while (p + 4 <= end) {
            UCHAR type   = p[0];
            UCHAR length = p[1];
            if (length < 4 || p + length > end)
                break;

            PUCHAR stringsArea = p + length;
            // Locate the terminating double-NUL to find the next structure.
            PUCHAR s = stringsArea;
            while (s + 1 < end && !(s[0] == 0 && s[1] == 0))
                s++;
            if (s + 1 >= end)
                break;
            PUCHAR next = s + 2;
            // Guarantee forward progress: a malformed structure must never
            // spin the loop (a hang here would hang the caller).
            if (next <= p)
                break;

            if (type == 1 && length >= 0x1B) {
                // System Information (Type 1): UUID is binary at offset 0x08.
                // Only overwrite it when the profile actually supplied one.
                if (g_SpoofUuidValid)
                    RtlCopyMemory(p + 0x08, g_SpoofUuid, 16);
                patched++;
                SmbiosPatchIndexedString(p, stringsArea, end, p[0x04],
                                         g_SpoofSysManufacturer);
                SmbiosPatchIndexedString(p, stringsArea, end, p[0x05],
                                         g_SpoofSysProductName);
                SmbiosPatchIndexedString(p, stringsArea, end, p[0x06],
                                         g_SpoofSysVersion);
            } else if (type == 2 && length >= 0x08) {
                SmbiosPatchIndexedString(p, stringsArea, end, p[0x04],
                                         g_SpoofBoardManufacturer);
                SmbiosPatchIndexedString(p, stringsArea, end, p[0x05],
                                         g_SpoofBoardProduct);
                patched++;
            } else if (type == 3 && length >= 0x09) {
                SmbiosPatchIndexedString(p, stringsArea, end, p[0x04],
                                         g_SpoofChassisManufacturer);
                patched++;
            }

            if (type == 127) // End-of-table
                break;
            p = next;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        // Leave the table untouched on any parse error.
        SmbiosLogAppend("HvCore/SMBIOS: rawtable parse exception\n");
    }

    return patched;
}

// Public entry point for the provider-hook path: patch on a private copy and
// write back only after the parse succeeds.  This hardens the path against
// malformed tables and unexpected faults without leaving the caller's buffer
// in a half-modified state.
static ULONG SmbiosPatchRawTableInPlace(PUCHAR table, ULONG tableLen)
{
    if (!table || !tableLen)
        return 0;

    PUCHAR work = (PUCHAR)ExAllocatePoolWithTag(NonPagedPoolNx, tableLen, 'MBS ');
    if (!work) {
        SmbiosLogAppend("HvCore/SMBIOS: failed to allocate patch copy (%u bytes)\n",
                        tableLen);
        return 0;
    }

    __try {
        RtlCopyMemory(work, table, tableLen);
        ULONG patched = SmbiosPatchRawTableWorker(work, tableLen);
        // Only publish the modified table after a successful parse.
        RtlCopyMemory(table, work, tableLen);
        ExFreePoolWithTag(work, 'MBS ');
        return patched;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        SmbiosLogAppend("HvCore/SMBIOS: exception while patching table copy\n");
        ExFreePoolWithTag(work, 'MBS ');
        return 0;
    }
}

// ============================================================================
// Firmware-table provider hook (ExpFirmwareTableProviderListHead).
//
// NtQuerySystemInformation(SystemFirmwareTableInformation) and
// GetSystemFirmwareTable do NOT go through WMI on Win10; the kernel walks
// ExpFirmwareTableProviderListHead and calls the provider's handler
// (WmipRawSMBiosTableHandler for 'RSMB') via guard_dispatch_icall.  We swap
// the handler pointer in the provider entry (a data write via
// InterlockedExchangePointer -- no code patching, no CR0), call the original,
// then patch the returned RawSMBIOSData in place.
// ============================================================================
typedef NTSTATUS (NTAPI *PFIRMWARE_TABLE_HANDLER)(PVOID TableInfo);

static PVOID                 g_FirmwareTableProviderListHead = NULL;
static PFIRMWARE_TABLE_HANDLER g_OrigSmbiosProviderHandler = NULL;
static PVOID*                g_SmbiosProviderHandlerSlot = NULL;
static BOOLEAN               g_ProviderHookInstalled = FALSE;
static volatile LONG         g_ProviderHookCallCount = 0;

// Locate ExpFirmwareTableProviderListHead inside ntoskrnl by matching the
// instruction that loads it in ExpGetSystemFirmwareTableInformation:
//   48 8B 0D <disp32> 48 8D 41 18   mov rcx,[list]; lea rax,[rcx+0x18] (19041)
//   48 8B 05 <disp32> 48 83 C0 E8   mov rax,[list]; sub rax,0xE8        (older)
static PVOID SmbiosFindFirmwareTableProviderListHead(VOID)
{
    ULONG ntSize = 0;
    PUCHAR ntBase = (PUCHAR)SmbiosFindModuleBaseNt("ntoskrnl.exe", &ntSize);
    if (!ntBase || !ntSize)
        return NULL;

    __try {
        PIMAGE_DOS_HEADER dos = (PIMAGE_DOS_HEADER)ntBase;
        if (dos->e_magic != IMAGE_DOS_SIGNATURE)
            return NULL;
        PIMAGE_NT_HEADERS64 nth = (PIMAGE_NT_HEADERS64)(ntBase + dos->e_lfanew);
        PIMAGE_SECTION_HEADER sec = IMAGE_FIRST_SECTION(nth);
        for (USHORT i = 0; i < nth->FileHeader.NumberOfSections; i++, sec++) {
            if (!(sec->Characteristics & IMAGE_SCN_MEM_EXECUTE))
                continue;
            PUCHAR base = ntBase + sec->VirtualAddress;
            ULONG  size = sec->Misc.VirtualSize;

            // Pattern A (19041): mov reg,[list] ; lea rax,[rcx+0x18]
            for (PUCHAR p = base; p + 11 <= base + size; p++) {
                if (p[0]==0x48 && p[1]==0x8B && (p[2]==0x0D || p[2]==0x05) &&
                    p[7]==0x48 && p[8]==0x8D && p[9]==0x41 && p[10]==0x18) {
                    LONG disp = *(LONG*)(p + 3);
                    return (PVOID)(p + 7 + disp);
                }
            }
            // Pattern B: mov reg,[list] ; sub reg,0xE8
            for (PUCHAR p = base; p + 10 <= base + size; p++) {
                if (p[0]==0x48 && p[1]==0x8B && (p[2]==0x0D || p[2]==0x05) &&
                    p[7]==0x48 && p[8]==0x83 && (p[9]&0xF8)==0xC0 && p[10]==0xE8) {
                    LONG disp = *(LONG*)(p + 3);
                    return (PVOID)(p + 7 + disp);
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return NULL;
    }
    return NULL;
}

// Provider-handler hook: the original fills TableInfo->TableBuffer with
// RawSMBIOSData; we then patch the DMI table in place.
// SystemFirmwareTableInformation actions: 0=Enumerate (buffer holds TableIDs),
// 1=Get (buffer holds the table).  Only patch Get.
#define SYSTEM_FIRMWARE_TABLE_ACTION_ENUMERATE 0
#define SYSTEM_FIRMWARE_TABLE_ACTION_GET       1
static NTSTATUS NTAPI SmbiosFirmwareTableHandlerHook(PVOID TableInfo)
{
    InterlockedIncrement(&g_ProviderHookCallCount);
    SmbiosLogAppend("HvCore/SMBIOS: provider hook called count=%lu irql=%u\n",
                    (ULONG)g_ProviderHookCallCount, (ULONG)KeGetCurrentIrql());

    NTSTATUS result = g_OrigSmbiosProviderHandler(TableInfo);

    // Never touch paging/locks above APC_LEVEL (the parse can log via mutex).
    if (KeGetCurrentIrql() > APC_LEVEL)
        return result;

    if (NT_SUCCESS(result) && SMBIOS_SPOOF_IS_ACTIVE() && TableInfo) {
        __try {
            PSYSTEM_FIRMWARE_TABLE_INFORMATION sfti =
                (PSYSTEM_FIRMWARE_TABLE_INFORMATION)TableInfo;
            if (sfti->ProviderSignature == 0x52534D42UL /* 'RSMB' */ &&
                sfti->Action == SYSTEM_FIRMWARE_TABLE_ACTION_GET &&
                sfti->TableBuffer != NULL &&
                sfti->TableBufferLength >= 8) {
                SmbiosPatchRawTableInPlace((PUCHAR)sfti->TableBuffer,
                                           sfti->TableBufferLength);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            // Never propagate from a provider handler.
        }
    }
    return result;
}

// -----------------------------------------------------------------------------
// Kernel CFG-safe spoof of NtQuerySystemInformation(SystemFirmwareTableInformation)
// -----------------------------------------------------------------------------
// On Windows 10 19041+ the RSMB provider handler is nt!WmipRawSMBiosTableHandler,
// which calls nt!WmipGetSMBiosTableData.  That function copies the raw table from
// the physical address stored in nt!WmipSMBiosTablePhysicalAddress.  The provider
// list slot is dispatched through guard_dispatch_icall, so replacing it with a
// handler in our driver is a CFG fail-fast.  Instead we leave the handler alone
// and patch the original physical page in-place: map it once, save the original
// bytes, copy the shadow table over them, and restore on remove.
// -----------------------------------------------------------------------------


static PVOID SmbiosFindWmipGetSMBiosTableData(PVOID handler)
{
    // Walk the first 256 bytes of WmipRawSMBiosTableHandler looking for the
    // first near call (E8 rel32).  The target is WmipGetSMBiosTableData.
    PUCHAR base = (PUCHAR)handler;
    for (ULONG i = 0; i + 5 <= 256; i++) {
        if (base[i] == 0xE8) {
            INT32 rel = *(INT32*)(base + i + 1);
            PVOID target = (PVOID)((UINT_PTR)(base + i + 5) + (INT32)rel);
            if ((UINT_PTR)target >= 0xFFFF800000000000ULL)
                return target;
        }
    }
    return NULL;
}

static BOOLEAN SmbiosFindWmipSMBiosVariables(
    _In_ PVOID wmipGetData,
    _Out_ PHYSICAL_ADDRESS** physAddrVar,
    _Out_ ULONG** lengthVar)
{
    if (!wmipGetData || !physAddrVar || !lengthVar)
        return FALSE;

    *physAddrVar = NULL;
    *lengthVar = NULL;

    PUCHAR base = (PUCHAR)wmipGetData;
    BOOLEAN gotPhys = FALSE, gotLen = FALSE;

    // Scan the first ~300 bytes for the two RIP-relative loads:
    //   mov eax, dword ptr [nt!WmipSMBiosTableLength]   -> 8b05 XXXXXXXX
    //   mov rcx, qword ptr [nt!WmipSMBiosTablePhysicalAddress] -> 48 8b 0d XXXXXXXX
    for (ULONG i = 0; i + 7 <= 400; i++) {
        if (!gotLen && base[i] == 0x8B && base[i + 1] == 0x05) {
            INT32 disp = *(INT32*)(base + i + 2);
            ULONG* addr = (ULONG*)((UINT_PTR)(base + i + 6) + (INT32)disp);
            *lengthVar = addr;
            gotLen = TRUE;
        }
        if (!gotPhys && base[i] == 0x48 && base[i + 1] == 0x8B && base[i + 2] == 0x0D) {
            INT32 disp = *(INT32*)(base + i + 3);
            PHYSICAL_ADDRESS* addr = (PHYSICAL_ADDRESS*)((UINT_PTR)(base + i + 7) + (INT32)disp);
            *physAddrVar = addr;
            gotPhys = TRUE;
        }
        if (gotLen && gotPhys)
            return TRUE;
    }
    return FALSE;
}

static NTSTATUS SmbiosPatchPhysicalTable(
    _In_ PVOID shadow,
    _In_ ULONG tableLength,
    _In_ PVOID handler)
{
    if (!shadow || !tableLength || !handler)
        return STATUS_INVALID_PARAMETER;

    // Already patched?  Fail closed to avoid leaks.
    if (g_SmbiosPhysicalTableMapping)
        return STATUS_ALREADY_REGISTERED;

    PVOID wmipGetData = SmbiosFindWmipGetSMBiosTableData(handler);
    if (!wmipGetData) {
        SmbiosLogAppend("HvCore/SMBIOS: WmipGetSMBiosTableData not found\n");
        return STATUS_NOT_FOUND;
    }
    g_WmipGetSMBiosTableData = wmipGetData;

    PHYSICAL_ADDRESS* physAddrVar = NULL;
    ULONG* lengthVar = NULL;
    if (!SmbiosFindWmipSMBiosVariables(wmipGetData, &physAddrVar, &lengthVar)) {
        SmbiosLogAppend("HvCore/SMBIOS: WmipSMBios variables not found\n");
        return STATUS_NOT_FOUND;
    }

    g_WmipSMBiosTablePhysicalAddressVar = physAddrVar;
    g_WmipSMBiosTableLengthVar = lengthVar;

    PHYSICAL_ADDRESS pa = *physAddrVar;
    ULONG len = *lengthVar;
    if (pa.QuadPart == 0 || len == 0 || len > SMBIOS_MAX_TABLE)
        return STATUS_NOT_FOUND;

    g_WmipSMBiosTablePhysicalAddress = pa;
    g_WmipSMBiosTableLength = len;

    // Map the OS physical page in the kernel so we can patch it in place.
    // WmipGetSMBiosTableData uses MmMapIoSpaceEx(cacheType=4,
    // MmNonCachedUnordered) and a page-aligned size; mirror that exactly so the
    // mapping succeeds for the firmware table region.
    SIZE_T mapSize = (SIZE_T)ALIGN_UP(len, PAGE_SIZE);
    g_SmbiosPhysicalTableMapSize = mapSize;
    PVOID mapping = MmMapIoSpaceEx(pa, mapSize, MmNonCachedUnordered);
    if (!mapping) {
        SmbiosLogAppend("HvCore/SMBIOS: physical table mapping failed PA=%llx len=%u\n",
                        pa.QuadPart, len);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    PUINT8 original = (PUINT8)ExAllocatePool2(POOL_FLAG_NON_PAGED, len, 'MBS ');
    if (!original) {
        MmUnmapIoSpace(mapping, mapSize);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    __try {
        RtlCopyMemory(original, mapping, len);

        // Diagnostic hashes: original page, shadow, and page after copy.
        UINT64 hashOrig = SmbiosFnv1a(original, len);
        UINT64 hashShadow = SmbiosFnv1a(shadow, tableLength);

        RtlCopyMemory(mapping, shadow, tableLength);
        if (tableLength < len)
            RtlZeroMemory((PUINT8)mapping + tableLength, len - tableLength);

        UINT64 hashAfter = SmbiosFnv1a(mapping, len);

        g_SmbiosPhysicalTableMapping = mapping;
        g_SmbiosPhysicalTableOriginal = original;

        SmbiosLogAppend("HvCore/SMBIOS: physical table patched in place PA=%llx len=%u origHash=%016llX shadowHash=%016llX afterHash=%016llX\n",
                        pa.QuadPart, len, hashOrig, hashShadow, hashAfter);
        return STATUS_SUCCESS;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ExFreePoolWithTag(original, 'MBS ');
        MmUnmapIoSpace(mapping, len);
        return STATUS_ACCESS_VIOLATION;
    }
}

static VOID SmbiosRestorePhysicalTable(VOID)
{
    if (!g_SmbiosPhysicalTableMapping)
        return;

    __try {
        if (g_SmbiosPhysicalTableOriginal && g_WmipSMBiosTableLength) {
            RtlCopyMemory(g_SmbiosPhysicalTableMapping,
                          g_SmbiosPhysicalTableOriginal,
                          g_WmipSMBiosTableLength);
            SmbiosLogAppend("HvCore/SMBIOS: physical table restored PA=%llx len=%u\n",
                            g_WmipSMBiosTablePhysicalAddress.QuadPart,
                            g_WmipSMBiosTableLength);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }

    if (g_SmbiosPhysicalTableOriginal) {
        ExFreePoolWithTag(g_SmbiosPhysicalTableOriginal, 'MBS ');
        g_SmbiosPhysicalTableOriginal = NULL;
    }
    if (g_SmbiosPhysicalTableMapping) {
        MmUnmapIoSpace(g_SmbiosPhysicalTableMapping, g_SmbiosPhysicalTableMapSize);
        g_SmbiosPhysicalTableMapping = NULL;
    }
    g_SmbiosPhysicalTableMapSize = 0;
    g_WmipSMBiosTablePhysicalAddress.QuadPart = 0;
    g_WmipSMBiosTableLength = 0;
    g_WmipGetSMBiosTableData = NULL;
    g_WmipSMBiosTablePhysicalAddressVar = NULL;
    g_WmipSMBiosTableLengthVar = NULL;
}


static PVOID SmbiosFindRsmbProviderHandler(VOID)
{
    if (!g_FirmwareTableProviderListHead)
        g_FirmwareTableProviderListHead = SmbiosFindFirmwareTableProviderListHead();
    if (!g_FirmwareTableProviderListHead) {
        SmbiosLogAppend("HvCore/SMBIOS: provider list head not found\n");
        return NULL;
    }

    SmbiosLogAppend("HvCore/SMBIOS: provider list head=%p\n", g_FirmwareTableProviderListHead);

    PVOID rsmbHandler = NULL;
    __try {
        PLIST_ENTRY head = (PLIST_ENTRY)g_FirmwareTableProviderListHead;
        SmbiosLogAppend("HvCore/SMBIOS: head->Flink=%p head->Blink=%p empty=%u\n",
                        head->Flink, head->Blink, IsListEmpty(head) ? 1 : 0);
        if (!IsListEmpty(head)) {
            for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
                PUCHAR entryBase = (PUCHAR)e - 0x18;
                ULONG sig = *(ULONG*)entryBase;
                PVOID* funcPtr = (PVOID*)(entryBase + 0x8);
                SmbiosLogAppend("HvCore/SMBIOS: entry=%p sig=%08X handler=%p next=%p\n",
                                entryBase, sig, *funcPtr, e->Flink);
                if (sig == 0x52534D42UL /* 'RSMB' */) {
                    rsmbHandler = *funcPtr;
                    SmbiosLogAppend("HvCore/SMBIOS: RSMB provider handler=%p\n", rsmbHandler);
                    break;
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        SmbiosLogAppend("HvCore/SMBIOS: RSMB provider handler lookup AV\n");
    }
    return rsmbHandler;
}

static VOID SmbiosProviderHookRemove(VOID)
{
    if (g_ProviderHookInstalled && g_SmbiosProviderHandlerSlot) {
        InterlockedExchangePointer(g_SmbiosProviderHandlerSlot,
                                   (PVOID)g_OrigSmbiosProviderHandler);
    }
    g_ProviderHookInstalled = FALSE;
    // Do NOT clear g_OrigSmbiosProviderHandler / g_SmbiosProviderHandlerSlot
    // here: a query already dispatched to our hook (the kernel read the slot
    // before this restore) may still be inside SmbiosFirmwareTableHandlerHook
    // about to read/call g_OrigSmbiosProviderHandler.  Zeroing it would be a
    // NULL-deref race.  The globals are static-initialised on every DriverEntry
    // and the image is discarded on unload, so stale values are harmless.
}

// ============================================================================
// Public spoofing API
// ============================================================================
NTSTATUS SmbiosInstallInterceptFromProfile(PHIC_HARDWARE_PROFILE profile)
{
    DbgPrint("HvCore/SMBIOS: SmbiosInstallInterceptFromProfile entered\n");

    if (!profile)
        return STATUS_INVALID_PARAMETER;

    // This path allocates pool, touches the mssmbios.sys image, and may read
    // discardable sections.  It must run at PASSIVE_LEVEL; a page fault at
    // DISPATCH_LEVEL or higher is fatal.
    KIRQL currentIrql = KeGetCurrentIrql();
    if (currentIrql != PASSIVE_LEVEL) {
        DbgPrint("HvCore/SMBIOS: SmbiosInstallInterceptFromProfile called at IRQL %u, aborting\n",
                 (ULONG)currentIrql);
        return STATUS_INVALID_DEVICE_STATE;
    }

    HV_SMBIOS_INFO info;
    NTSTATUS status = HicSmbiosDiscover(&info);
    SmbiosLogAppend("HvCore/SMBIOS: discovery tableLen=%u status=%08X\n",
                    info.TableLength, status);
    if (!NT_SUCCESS(status)) {
        DbgPrint("HvCore/SMBIOS: discovery failed 0x%08X\n", status);
        return status;
    }

    UINT8* shadow = NULL;
    UINT32 pages = 0;
    status = SmbiosBuildShadowTable(&info, profile, &shadow, &pages);
    SmbiosLogAppend("HvCore/SMBIOS: shadow status=%08X tableLen=%u pages=%u\n",
                    status, info.TableLength, pages);
    if (!NT_SUCCESS(status)) {
        DbgPrint("HvCore/SMBIOS: shadow build failed 0x%08X\n", status);
        return status;
    }

    // Copy the spoofable fields from the profile so the hook can use them
    // without holding the HIC profile pointer.  A field stays untouched when
    // the profile leaves it empty (all-zero), so uninstalling a partial
    // profile never zeroes real identifiers.
    BOOLEAN uuidValid = FALSE;
    for (ULONG u = 0; u < 16; u++) {
        if (profile->SmbiosUuid[u]) { uuidValid = TRUE; break; }
    }
    RtlZeroMemory(g_SpoofUuid, sizeof(g_SpoofUuid));
    if (uuidValid)
        RtlCopyMemory(g_SpoofUuid, profile->SmbiosUuid, 16);
    g_SpoofUuidValid = uuidValid;
    RtlCopyMemory(g_SpoofSysManufacturer, profile->SmbiosSystemManufacturer,
                  sizeof(g_SpoofSysManufacturer));
    RtlCopyMemory(g_SpoofSysProductName, profile->SmbiosSystemProductName,
                  sizeof(g_SpoofSysProductName));
    RtlCopyMemory(g_SpoofSysVersion, profile->SmbiosSystemVersion,
                  sizeof(g_SpoofSysVersion));
    RtlCopyMemory(g_SpoofBoardManufacturer, profile->SmbiosBoardManufacturer,
                  sizeof(g_SpoofBoardManufacturer));
    RtlCopyMemory(g_SpoofBoardProduct, profile->SmbiosBoardProduct,
                  sizeof(g_SpoofBoardProduct));
    RtlCopyMemory(g_SpoofChassisManufacturer, profile->SmbiosChassisManufacturer,
                  sizeof(g_SpoofChassisManufacturer));
    SMBIOS_SPOOF_SET_ACTIVE(1);

    // Full reinstall on every profile switch: restore native bytes, then
    // install fresh patches.  This also invalidates any kernel-side cache of
    // the SMBIOS firmware table.
    SmbiosRemoveIntercept();

    // Patch the mssmbios data object in place (surgical, length-preserving).
    // This covers the WMI query path (tools reading MSSmBios_RawSMBiosTables).
    {
        PMSSMBIOS_DATA_OBJECT ftObj = NULL;
        NTSTATUS ftStatus = SmbiosDiscoverFirmwareTableObject(&ftObj);
        if (NT_SUCCESS(ftStatus) && ftObj) {
            NTSTATUS ptStatus = SmbiosPatchFirmwareTableObject(ftObj);
            SmbiosLogAppend("HvCore/SMBIOS: object surgical patch status=%08X\n", ptStatus);
            if (!NT_SUCCESS(ptStatus)) {
                SmbiosLogAppend("HvCore/SMBIOS: object patch failed, continuing with provider hook only\n");
            }
        } else {
            SmbiosLogAppend("HvCore/SMBIOS: object discovery failed 0x%08X, continuing with provider hook only\n", ftStatus);
        }
    }

    // Spoof the NtQuerySystemInformation(SystemFirmwareTableInformation) path.
    // The provider-handler slot itself is dispatched via guard_dispatch_icall,
    // so replacing it with our driver function is a CFG fail-fast.  We also
    // tried redirecting nt!WmipSMBiosTablePhysicalAddress to our own physical
    // page, but on 19041 GetSystemFirmwareTable still reads the original page.
    // The working approach is to patch the original physical table in place:
    // map nt!WmipSMBiosTablePhysicalAddress, save the original bytes, copy the
    // shadow table over it, and restore on remove.  The original handler (and
    // therefore the original syscall) keeps running, but reads our data.
    {
        PVOID rsmbHandler = SmbiosFindRsmbProviderHandler();
        SmbiosLogAppend("HvCore/SMBIOS: provider handler=%p\n", rsmbHandler);
        if (rsmbHandler) {
            NTSTATUS redirStatus = SmbiosPatchPhysicalTable(shadow, info.TableLength, rsmbHandler);
            SmbiosLogAppend("HvCore/SMBIOS: physical redirect status=%08X\n", redirStatus);
            if (!NT_SUCCESS(redirStatus)) {
                SmbiosLogAppend("HvCore/SMBIOS: physical redirect unavailable, NtQuery(76) path stays native\n");
            }
        } else {
            SmbiosLogAppend("HvCore/SMBIOS: provider handler not found, NtQuery(76) path stays native\n");
        }
    }

    // Register with NPT shadow (AMD).  Use the full allocation size as the data
    // length so the engine copies the entire spoofed table into the shadow page
    // instead of trying to inject a small decoy payload.
    // PCI-HARDEN: unregister only our own GPA so the PCI ECAM shadow survives.
    if (g_SmbiosShadowGpa != 0) {
        NptShadowUnregisterRegion(g_SmbiosShadowGpa);
        g_SmbiosShadowGpa = 0;
    }
    UINT32 shadowDataLength = pages * PAGE_SIZE;
    status = NptShadowRegisterRegion(
        info.TableGpa,
        pages,
        NPT_SHADOW_TYPE_SMBIOS,
        shadow,
        0,
        shadowDataLength,
        (UINT64)-1,
        1,  // allow read
        0,  // deny write
        0   // deny exec
    );

    if (!NT_SUCCESS(status)) {
        DbgPrint("HvCore/SMBIOS: NptShadowRegisterRegion failed 0x%08X\n", status);
        SmbiosProviderHookRemove();
        SmbiosRestorePhysicalTable();
        SmbiosRestoreFirmwareTableObject();
        SMBIOS_SPOOF_SET_ACTIVE(0);
        ExFreePoolWithTag(shadow, 'MBS ');
        return status;
    }

    g_SmbiosShadowGpa = info.TableGpa;
    DbgPrint("HvCore/SMBIOS: intercept installed for GPA 0x%llx (%u pages)\n",
             info.TableGpa, pages);

    ExFreePoolWithTag(shadow, 'MBS ');
    return STATUS_SUCCESS;
}

VOID SmbiosRemoveIntercept(VOID)
{
    // Unhook the provider handler first, then restore the mssmbios data object
    // to its original bytes.
    SMBIOS_SPOOF_SET_ACTIVE(0);
    g_SpoofUuidValid = FALSE;
    SmbiosProviderHookRemove();
    SmbiosRestorePhysicalTable();
    SmbiosRestoreFirmwareTableObject();

    // PCI-HARDEN: remove only the SMBIOS region so PCI ECAM shadow stays alive.
    if (g_SmbiosShadowGpa != 0) {
        NptShadowUnregisterRegion(g_SmbiosShadowGpa);
        g_SmbiosShadowGpa = 0;
    }
}

NTSTATUS SmbiosSpoofUpdateFromProfile(_In_ const void* profile)
{
    return SmbiosInstallInterceptFromProfile((PHIC_HARDWARE_PROFILE)profile);
}

NTSTATUS SmbiosSpoofInterceptRead(_In_ UINT32 tableType, _Outptr_ void** buffer, _Out_ UINT32* size)
{
    UNREFERENCED_PARAMETER(tableType);
    UNREFERENCED_PARAMETER(buffer);
    UNREFERENCED_PARAMETER(size);
    return STATUS_NOT_IMPLEMENTED;
}

// Initialize aux_klib for module enumeration used by the firmware-table patch.
NTSTATUS HicSmbiosGlobalInit(VOID)
{
    return AuxKlibInitialize();
}

VOID HicSmbiosGlobalCleanup(VOID)
{
    SmbiosRemoveIntercept();
}

NTSTATUS HicSmbiosInstallIntercept(VOID)
{
    PHIC_HARDWARE_PROFILE p = HicGetActiveProfile();
    if (!p)
        return STATUS_NOT_FOUND;
    return SmbiosInstallInterceptFromProfile(p);
}

VOID HicSmbiosRemoveIntercept(VOID)
{
    SmbiosRemoveIntercept();
}

NTSTATUS HicSmbiosValidateChecksum(PVOID table, UINT32 length)
{
    if (!table || !length)
        return STATUS_INVALID_PARAMETER;
    return SmbiosChecksumOk((const UINT8*)table, length)
        ? STATUS_SUCCESS : STATUS_DATA_ERROR;
}

NTSTATUS HicSmbiosValidateStructure(PHV_SMBIOS_INFO info)
{
    if (!info || !info->TableLength)
        return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
}

VOID HicSmbiosGetStatistics(PUINT64 intercepts, PUINT64 failures)
{
    if (intercepts) *intercepts = 0;
    if (failures)   *failures   = 0;
}

BOOLEAN HicSmbiosIsFirmwareTablePatched(VOID)
{
    // In-place patches leave SpoofBuffer NULL; any non-null object means active.
    return (g_FirmwareTableObject != NULL);
}

NTSTATUS HicSmbiosGetFirmwareTablePatchStatus(VOID)
{
    return g_FirmwareTablePatchStatus;
}

UINT32 HicSmbiosGetFirmwareTableOriginalLength(VOID)
{
    return g_FirmwareTableOriginalLength;
}

UINT32 HicSmbiosGetFirmwareTableShadowLength(VOID)
{
    return g_FirmwareTableShadowLength;
}

UINT32 HicSmbiosGetFirmwareTableBufferSize(VOID)
{
    return g_FirmwareTableBufferSize;
}

UINT32 HicSmbiosHookIsInstalled(VOID)
{
    // Reports whether the firmware-table object is currently patched.
    return (g_FirmwareTableObject != NULL) ? 1 : 0;
}

UINT32 HicSmbiosHookGetCallCount(VOID)
{
    return (UINT32)g_ProviderHookCallCount;
}

UINT64 HicSmbiosHookGetTarget(VOID)
{
    return (UINT64)(UINT_PTR)g_FirmwareTableObject;
}

const UINT8* HicSmbiosHookGetPrologue(VOID)
{
    // Diagnostic slot: first 16 bytes of the patched data object.
    static UINT8 diag[16];
    RtlZeroMemory(diag, sizeof(diag));
    if (g_FirmwareTableObject) {
        __try {
            RtlCopyMemory(diag, g_FirmwareTableObject, sizeof(diag));
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            RtlZeroMemory(diag, sizeof(diag));
        }
    }
    return diag;
}

UINT64 HicSmbiosGetFirmwareTableObjectAddress(VOID)
{
    return (UINT64)(UINT_PTR)g_FirmwareTableObject;
}

NTSTATUS HicSmbiosGetFirmwareTableScanStatus(VOID)
{
    return g_FirmwareTableScanStatus;
}

UINT64 HicSmbiosGetFirmwareTableScanModuleBase(VOID)
{
    return (UINT64)(UINT_PTR)g_FirmwareTableScanModuleBase;
}

UINT32 HicSmbiosGetFirmwareTableScanModuleSize(VOID)
{
    return g_FirmwareTableScanModuleSize;
}

UINT64 HicSmbiosGetFirmwareTableScanRdataBase(VOID)
{
    return (UINT64)(UINT_PTR)g_FirmwareTableScanRdataBase;
}

UINT32 HicSmbiosGetFirmwareTableScanRdataSize(VOID)
{
    return g_FirmwareTableScanRdataSize;
}

UINT32 HicSmbiosGetFirmwareTableScanGuidRdataOffset(VOID)
{
    return g_FirmwareTableScanGuidRdataOffset;
}

UINT64 HicSmbiosGetFirmwareTableScanDataBase(VOID)
{
    return (UINT64)(UINT_PTR)g_FirmwareTableScanDataBase;
}

UINT32 HicSmbiosGetFirmwareTableScanDataSize(VOID)
{
    return g_FirmwareTableScanDataSize;
}

const UINT8* HicSmbiosGetFirmwareTableScanObjectSnapshot(VOID)
{
    return g_FirmwareTableScanObjectSnapshot;
}

UINT32 HicSmbiosGetFirmwareTableScanGuidMatches(VOID)
{
    return g_FirmwareTableScanGuidMatches;
}

UINT32 HicSmbiosGetFirmwareTableScanSignatureHits(VOID)
{
    return g_FirmwareTableScanSignatureHits;
}

UINT64 HicSmbiosGetFirmwareTableScanFirstCandidate(VOID)
{
    return g_FirmwareTableScanFirstCandidate;
}

NTSTATUS HicSmbiosGetFirmwareTableScanQueryStatus(VOID)
{
    return g_FirmwareTableScanQueryStatus;
}

UINT32 HicSmbiosGetFirmwareTableScanModuleCount(VOID)
{
    return g_FirmwareTableScanModuleCount;
}

const CHAR* HicSmbiosGetFirmwareTableScanFirstName(VOID)
{
    return g_FirmwareTableScanFirstName;
}

const CHAR* HicSmbiosGetFirmwareTableScanFoundName(VOID)
{
    return g_FirmwareTableScanFoundName;
}
