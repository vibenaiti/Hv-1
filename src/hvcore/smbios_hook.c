// ============================================================================
// smbios_hook.c — Hook ExGetSystemFirmwareTable to spoof RSMB/SMBIOS reads
// ============================================================================
#include <ntddk.h>
#include "inc/hv_types.h"
#include "inc/hv_types_defs.h"
#include "inc/hardware_identity.h"
#include "inc/smbios.h"
#include "inc/smbios_hook.h"

// Exported by ntoskrnl.exe
typedef NTSTATUS (NTAPI *PFN_EX_GET_SYSTEM_FIRMWARE_TABLE)(
    ULONG  FirmwareTableProviderSignature,
    ULONG  FirmwareTableID,
    PVOID  pFirmwareTableBuffer,
    ULONG  BufferLength,
    PULONG ReturnLength
);

#define SMBIOS_HOOK_TAG       'kHBS'
#define SMBIOS_SIGNATURE_RSMB ((ULONG)'RSMB')
#define SMBIOS_HOOK_SIZE      15       // bytes overwritten at target entry

// Expected 15-byte prologue of ntoskrnl!ExGetSystemFirmwareTable (x64, 24H2).
// mov rax, rsp                ; 48 8b c4
// mov [rax+8], rbx            ; 48 89 58 08
// mov [rax+10h], rbp          ; 48 89 68 10
// mov [rax+20h], rsi          ; 48 89 70 20
static const UCHAR g_ExpectedOriginalBytes[SMBIOS_HOOK_SIZE] = {
    0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x08,
    0x48, 0x89, 0x68, 0x10, 0x48, 0x89, 0x70, 0x20
};

static PFN_EX_GET_SYSTEM_FIRMWARE_TABLE g_OriginalExGetSystemFirmwareTable = NULL;
static PVOID g_HookTarget = NULL;
static PVOID g_HookTrampoline = NULL;
static UCHAR g_OriginalBytes[SMBIOS_HOOK_SIZE] = { 0 };
static volatile LONG g_HookInstalled = 0;

// Naked entry stub defined in smbios_hook_asm.asm
EXTERN_C VOID SmbiosHookEntry(VOID);

// Forward declaration: builds a spoofed raw SMBIOS table from the active profile.
// Declared in smbios.c and exported via smbios.h.
NTSTATUS SmbiosBuildRawTable(PHIC_HARDWARE_PROFILE profile, PUINT8* outTable, PUINT32 outLength);
VOID SmbiosFreeRawTable(PUINT8 table);

// ----------------------------------------------------------------------------
// Inline-hook helpers
// ----------------------------------------------------------------------------
static VOID SmbiosHookDisableWriteProtect(PKIRQL oldIrql)
{
    *oldIrql = KeRaiseIrqlToDpcLevel();
    UINT64 cr0 = __readcr0();
    cr0 &= ~0x10000ULL;  // Clear WP
    __writecr0(cr0);
    _mm_mfence();
}

static VOID SmbiosHookEnableWriteProtect(KIRQL oldIrql)
{
    UINT64 cr0 = __readcr0();
    cr0 |= 0x10000ULL;   // Set WP
    __writecr0(cr0);
    _mm_mfence();
    KeLowerIrql(oldIrql);
}

static VOID SmbiosHookWriteJump(PVOID target, PVOID destination)
{
    // mov rax, imm64  (48 B8 ...)
    // jmp rax         (FF E0)
    // nop nop nop     (90 90 90) -> 15 bytes total
    UCHAR patch[SMBIOS_HOOK_SIZE] = { 0x48, 0xB8 };
    RtlCopyMemory(patch + 2, &destination, sizeof(PVOID));
    patch[10] = 0xFF;
    patch[11] = 0xE0;
    patch[12] = 0x90;
    patch[13] = 0x90;
    patch[14] = 0x90;
    RtlCopyMemory(target, patch, sizeof(patch));
}

// ----------------------------------------------------------------------------
// Hook handler (C)
// ----------------------------------------------------------------------------
NTSTATUS NTAPI SmbiosHookHandler(
    ULONG  FirmwareTableProviderSignature,
    ULONG  FirmwareTableID,
    PVOID  pFirmwareTableBuffer,
    ULONG  BufferLength,
    PULONG ReturnLength)
{
    // PASS-THROUGH: validate the trampoline pointer and forward everything
    // to the original routine.  This lets us prove the hook mechanism is
    // sound before enabling the spoofing logic.
    if (g_OriginalExGetSystemFirmwareTable) {
        return g_OriginalExGetSystemFirmwareTable(
            FirmwareTableProviderSignature,
            FirmwareTableID,
            pFirmwareTableBuffer,
            BufferLength,
            ReturnLength);
    }
    return STATUS_NOT_FOUND;
}

// ----------------------------------------------------------------------------
// Public API
// ----------------------------------------------------------------------------
NTSTATUS SmbiosHookInit(VOID)
{
    // Inline hooks on kernel code are only safe from PASSIVE_LEVEL.
    KIRQL currentIrql = KeGetCurrentIrql();
    if (currentIrql != PASSIVE_LEVEL) {
        KdPrint(("HvCore/SMBIOS-HOOK: IRQL %u, expected PASSIVE_LEVEL\n", currentIrql));
        return STATUS_INVALID_DEVICE_STATE;
    }

    // One-shot installation.
    if (InterlockedCompareExchange(&g_HookInstalled, 1, 0) != 0) {
        return STATUS_ALREADY_INITIALIZED;
    }

    UNICODE_STRING routineName;
    RtlInitUnicodeString(&routineName, L"ExGetSystemFirmwareTable");
    PVOID target = MmGetSystemRoutineAddress(&routineName);
    if (!target) {
        InterlockedExchange(&g_HookInstalled, 0);
        KdPrint(("HvCore/SMBIOS-HOOK: ExGetSystemFirmwareTable not found\n"));
        return STATUS_NOT_FOUND;
    }

    // Refuse to hook if the prologue does not match the expected pattern.
    if (RtlCompareMemory(target, g_ExpectedOriginalBytes, SMBIOS_HOOK_SIZE) != SMBIOS_HOOK_SIZE) {
        InterlockedExchange(&g_HookInstalled, 0);
        KdPrint(("HvCore/SMBIOS-HOOK: unexpected prologue at %p, refusing hook\n", target));
        return STATUS_NOT_SUPPORTED;
    }

    // Save original bytes and target for cleanup.
    RtlCopyMemory(g_OriginalBytes, target, SMBIOS_HOOK_SIZE);
    g_HookTarget = target;

    // Build trampoline: original 15 bytes + jump back to original+15
    g_HookTrampoline = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                       SMBIOS_HOOK_SIZE + 14,
                                       SMBIOS_HOOK_TAG);
    if (!g_HookTrampoline) {
        g_HookTarget = NULL;
        InterlockedExchange(&g_HookInstalled, 0);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlCopyMemory(g_HookTrampoline, g_OriginalBytes, SMBIOS_HOOK_SIZE);
    SmbiosHookWriteJump((PUINT8)g_HookTrampoline + SMBIOS_HOOK_SIZE,
                        (PUINT8)target + SMBIOS_HOOK_SIZE);

    // Make the trampoline visible BEFORE patching the target, so any concurrent
    // entry into the hook can safely fall through to the original routine.
    g_OriginalExGetSystemFirmwareTable = (PFN_EX_GET_SYSTEM_FIRMWARE_TABLE)g_HookTrampoline;
    _mm_mfence();

    // Install hook
    KIRQL oldIrql;
    SmbiosHookDisableWriteProtect(&oldIrql);
    SmbiosHookWriteJump(target, (PVOID)SmbiosHookEntry);
    SmbiosHookEnableWriteProtect(oldIrql);

    KdPrint(("HvCore/SMBIOS-HOOK: installed at %p\n", target));
    return STATUS_SUCCESS;
}

VOID SmbiosHookCleanup(VOID)
{
    // Only one cleanup path; mark uninstalled first so concurrent hook entries
    // go straight to the original trampoline while we restore bytes.
    if (InterlockedExchange(&g_HookInstalled, 0) == 0) {
        return;
    }

    _mm_mfence();

    // Restore using the address captured during init; MmGetSystemRoutineAddress
    // can still be used as a sanity check, but the saved target is authoritative.
    PVOID target = g_HookTarget;
    if (!target) {
        UNICODE_STRING routineName;
        RtlInitUnicodeString(&routineName, L"ExGetSystemFirmwareTable");
        target = MmGetSystemRoutineAddress(&routineName);
    }

    if (target) {
        KIRQL oldIrql;
        SmbiosHookDisableWriteProtect(&oldIrql);
        RtlCopyMemory(target, g_OriginalBytes, SMBIOS_HOOK_SIZE);
        SmbiosHookEnableWriteProtect(oldIrql);
    }

    // Leave the trampoline pointer valid until after the bytes are restored,
    // then tear it down.
    if (g_HookTrampoline) {
        ExFreePoolWithTag(g_HookTrampoline, SMBIOS_HOOK_TAG);
        g_HookTrampoline = NULL;
    }

    g_OriginalExGetSystemFirmwareTable = NULL;
    g_HookTarget = NULL;

    KdPrint(("HvCore/SMBIOS-HOOK: removed\n"));
}
