// mo_ac_killer.c — Modulo M: anti-cheat killer
// Foco: Riot Vanguard (vgk.sys / vgc.exe / VGTray.exe)
//
// v0.32: resolucao dinamica (build-agnostica) dos arrays Psp*NotifyRoutine.
// - Sem offsets hardcoded: localiza os setters exportados
//   (PsSetLoadImageNotifyRoutine / PsSetCreateThreadNotifyRoutine /
//    PsSetCreateProcessNotifyRoutine) via MmGetSystemRoutineAddress e varre os
//   primeiros ~256 bytes decodificando referencias RIP-relative (REX.W + MOV/LEA
//   com ModRM mod=00 rm=101). Cada candidato recebe SCORE: todos os 64 slots
//   devem ser zero ou decodificar como EX_FAST_REF valido apontando para modulo
//   kernel conhecido; exige score minimo e ao menos 1 slot ativo.
// - Fail-closed: qualquer falha de resolucao/validacao = modulo inerte
//   (STATUS_NOT_SUPPORTED), zero escrita.
// - Dry-run padrao: sem MO_KILLER_NEUTRALIZE_FLAG_ARM so resolve e conta;
//   remocao real somente com ARM explicito.
//
// v0.34: auto-neutralize ARMADO no boot com acao retardada.
// - O image-load notify dispara no MAPPING do vgk.sys, ANTES do DriverEntry
//   registrar os callbacks (no notify, detected=0). MoKillerAutoNeutralize
//   agora apenas agenda um ciclo de poll: KTIMER 500ms -> DPC (DISPATCH, so
//   enfileira work item) -> worker PASSIVE.
// - O worker faz dry-run count a cada tick e so age quando detected>0 E a
//   contagem esta estavel por 2 polls consecutivos (registro do DriverEntry
//   completo). Giveup apos 40 polls (~20s).
// - Gate de registry: HKLM\SYSTEM\CurrentControlSet\Services\HvCoreR15\
//   Parameters!MoAutoNeutralizeArm (DWORD). Ausente/0 = dry-run (default,
//   comportamento v0.32/v0.33); 1 = ARM automatico (callbacks + shield).
// - Toda alocacao (work item, ref de device) acontece no init, em PASSIVE.
//   Nada de alloc fora de PASSIVE. Unload-safe: cleanup cancela o timer,
//   faz flush dos DPCs e espera o worker antes de liberar o work item.

#include <ntddk.h>
#include <ntstrsafe.h>
#include "mo_vanguard_internal.h"
#include "mo_pe_tools.h"

// Forward decl: referenciada pelo alloc_text(INIT) abaixo (C2157).
static VOID MoKillerReadArmConfig(VOID);

#ifdef ALLOC_PRAGMA
#pragma alloc_text(INIT, MoKillerInitialize)
#pragma alloc_text(INIT, MoKillerReadArmConfig)
#pragma alloc_text(PAGE, MoKillerCleanup)
#pragma alloc_text(PAGE, MoHandleKillerStatus)
#pragma alloc_text(PAGE, MoHandleKillerNeutralize)
#endif

// Declaracoes de APIs nao exportadas como macro no WDK usado
extern NTKERNELAPI NTSTATUS ZwQuerySystemInformation(
    _In_ ULONG SystemInformationClass,
    _Inout_ PVOID SystemInformation,
    _In_ ULONG SystemInformationLength,
    _Out_opt_ PULONG ReturnLength);

extern NTKERNELAPI BOOLEAN MmIsAddressValid(_In_ PVOID VirtualAddress);

#define SYSTEM_MODULE_INFORMATION      11UL
#define SYSTEM_PROCESS_INFORMATION     5UL
#define MO_CALLBACK_ARRAY_SLOTS        64UL
#define MO_SETTER_SCAN_BYTES           256UL
// Score minimo: slots bons (zero ou EX_FAST_REF valido) dentro de 64.
#define MO_ARRAY_MIN_SCORE             60UL
// Ao menos 1 slot ativo valido (evita aceitar regiao de .data toda zerada).
#define MO_ARRAY_MIN_USED              1UL
// Limite anti-loop no walk da OBJECT_TYPE.CallbackList.
#define MO_OB_WALK_MAX                 256UL
#define MO_OBJECT_TYPE_CALLBACKLIST_OFFSET 0xC8

typedef struct _SYSTEM_MODULE_ENTRY {
    HANDLE Section;
    PVOID  MappedBase;
    PVOID  ImageBase;
    ULONG  ImageSize;
    ULONG  Flags;
    USHORT LoadOrderIndex;
    USHORT InitOrderIndex;
    USHORT LoadCount;
    USHORT NameOffset;
    UCHAR  Name[256];
} SYSTEM_MODULE_ENTRY, *PSYSTEM_MODULE_ENTRY;

typedef struct _SYSTEM_MODULE_INFORMATION_BUFFER {
    ULONG Count;
    SYSTEM_MODULE_ENTRY Module[1];
} SYSTEM_MODULE_INFORMATION_BUFFER, *PSYSTEM_MODULE_INFORMATION_BUFFER;

typedef struct _SYSTEM_PROCESS_INFO {
    ULONG NextEntryOffset;
    ULONG NumberOfThreads;
    LARGE_INTEGER WorkingSetPrivateSize;
    ULONG HardFaultCount;
    ULONG NumberOfThreadsHighWatermark;
    ULONGLONG CycleTime;
    LARGE_INTEGER CreateTime;
    LARGE_INTEGER UserTime;
    LARGE_INTEGER KernelTime;
    UNICODE_STRING ImageName;
    KPRIORITY BasePriority;
    HANDLE UniqueProcessId;
    HANDLE InheritedFromUniqueProcessId;
    ULONG HandleCount;
    ULONG SessionId;
    ULONG_PTR PageDirectoryBase;
    SIZE_T PeakVirtualSize;
    SIZE_T VirtualSize;
    ULONG PageFaultCount;
    SIZE_T PeakWorkingSetSize;
    SIZE_T WorkingSetSize;
    SIZE_T QuotaPeakPagedPoolUsage;
    SIZE_T QuotaPagedPoolUsage;
    SIZE_T QuotaPeakNonPagedPoolUsage;
    SIZE_T QuotaNonPagedPoolUsage;
    SIZE_T PagefileUsage;
    SIZE_T PeakPagefileUsage;
    SIZE_T PrivatePageCount;
    LARGE_INTEGER ReadOperationCount;
    LARGE_INTEGER WriteOperationCount;
    LARGE_INTEGER OtherOperationCount;
    LARGE_INTEGER ReadTransferCount;
    LARGE_INTEGER WriteTransferCount;
    LARGE_INTEGER OtherTransferCount;
} SYSTEM_PROCESS_INFO, *PSYSTEM_PROCESS_INFO;

// Bloco de callback apontado pelas entradas EX_FAST_REF dos arrays Psp*.
typedef struct _EX_CALLBACK_ROUTINE_BLOCK {
    EX_RUNDOWN_REF RundownProtect;
    PEX_CALLBACK_FUNCTION Function;
    PVOID Context;
} EX_CALLBACK_ROUTINE_BLOCK, *PEX_CALLBACK_ROUTINE_BLOCK;

// Resultado da resolucao dinamica dos 3 arrays de notify routines.
typedef struct _MO_CALLBACK_ARRAYS {
    UINT64     NtosBase;
    UINT64     NtosSize;
    PULONG_PTR LoadImageArray;
    PULONG_PTR ThreadArray;
    PULONG_PTR ProcessArray;
    ULONG      LoadImageScore;
    ULONG      ThreadScore;
    ULONG      ProcessScore;
} MO_CALLBACK_ARRAYS, *PMO_CALLBACK_ARRAYS;

static VOID MoLogArrays(_In_ PCSTR Tag, _In_ PMO_CALLBACK_ARRAYS Arrays,
                        _In_ ULONG Detected, _In_ BOOLEAN Arm);
static VOID MoLogString(_In_ PCSTR line);
static VOID MoLogAuto(_In_ PCSTR msg, _In_ NTSTATUS status);
NTKERNELAPI PCHAR PsGetProcessImageFileName(_In_ PEPROCESS Process);

// Layout verificado por LUNE 2026-10-20 (angut nt_internals.hpp + EDRBlind,
// concordantes): ListEntry +0x00, Operations +0x10, Enabled +0x14,
// CallbackInfo +0x18, ObjectType +0x20, Pre +0x28, Post +0x30.
// NUNCA unlinkar entradas (EDRBlind: o kernel libera entries por conta
// propria; unlink perde referencia = corrupcao). Desabilitar via Enabled=0.
typedef struct _MO_OB_CALLBACK_ENTRY {
    LIST_ENTRY CallbackList;   // +0x00
    ULONG      Operations;     // +0x10
    ULONG      Enabled;        // +0x14
    PVOID      CallbackInfo;   // +0x18
    PVOID      ObjectType;     // +0x20
    PVOID      PreOperation;   // +0x28
    PVOID      PostOperation;  // +0x30
} MO_OB_CALLBACK_ENTRY, *PMO_OB_CALLBACK_ENTRY;

static BOOLEAN g_KillerInitialized = FALSE;

// ---------------------------------------------------------------------------
// Infra de auto-neutralize retardado (v0.34)
// KTIMER 500ms -> DPC (DISPATCH, so enfileira work item) -> worker PASSIVE.
// Toda alocacao acontece no init (PASSIVE); nada de alloc em DISPATCH.
// ---------------------------------------------------------------------------
#define MO_AUTO_POLL_PERIOD_MS   500L
#define MO_AUTO_GIVEUP_POLLS     40L

static KTIMER        g_KillerTimer;
static KDPC          g_KillerDpc;
// Auto-reset; sinalizado pelo worker como ultima acao (sync de unload).
static KEVENT        g_KillerWorkerDone;
static PIO_WORKITEM  g_KillerWorkItem = NULL;
// Referencia (ObReferenceObject) sobre o device principal do HvCore
// (necessaria para IoAllocateWorkItem). Liberada no cleanup.
static PDEVICE_OBJECT g_KillerDeviceRef = NULL;
static LONG          g_KillerBusy = 0;         // single-shot: 1 = ciclo em curso
static LONG          g_KillerWorkerActive = 0; // 1 = work item enfileirado/rodando
static LONG          g_KillerAttempts = 0;
static LONG          g_KillerLastDetected = -1;
static LONG          g_KillerArmed = 0;        // gate registry MoAutoNeutralizeArm

// ---------------------------------------------------------------------------
// Utilitarios de string / enumeracao
// ---------------------------------------------------------------------------

static BOOLEAN MoStringEndsWithA(_In_ const UCHAR* str, _In_ const UCHAR* suffix)
{
    SIZE_T sl, xl;
    if (!str || !suffix)
        return FALSE;
    sl = strlen((const char*)str);
    xl = strlen((const char*)suffix);
    if (xl > sl)
        return FALSE;
    return _stricmp((const char*)str + sl - xl, (const char*)suffix) == 0;
}

static BOOLEAN MoWideStringMatches(_In_ const UNICODE_STRING* u, _In_ const WCHAR* name)
{
    SIZE_T len;
    if (!u || !u->Buffer || !name)
        return FALSE;
    len = wcslen(name) * sizeof(WCHAR);
    if (u->Length != (USHORT)len)
        return FALSE;
    return RtlCompareMemory(u->Buffer, name, len) == len;
}

static NTSTATUS MoEnumKernelModules(
    _Out_ PSYSTEM_MODULE_INFORMATION_BUFFER* Buffer,
    _Out_ PULONG BufferSize)
{
    NTSTATUS status;
    ULONG need = 0;
    PSYSTEM_MODULE_INFORMATION_BUFFER info = NULL;

    PAGED_CODE();

    *Buffer = NULL;
    *BufferSize = 0;

    status = ZwQuerySystemInformation(SYSTEM_MODULE_INFORMATION, &need, sizeof(need), &need);
    if (status != STATUS_INFO_LENGTH_MISMATCH || need == 0)
        return STATUS_UNSUCCESSFUL;

    info = (PSYSTEM_MODULE_INFORMATION_BUFFER)ExAllocatePool2(
        POOL_FLAG_NON_PAGED, need, 'MOMK');
    if (!info)
        return STATUS_INSUFFICIENT_RESOURCES;

    status = ZwQuerySystemInformation(SYSTEM_MODULE_INFORMATION, info, need, &need);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(info, 'MOMK');
        return status;
    }

    *Buffer = info;
    *BufferSize = need;
    return STATUS_SUCCESS;
}

static VOID MoFreeKernelModules(_In_ PSYSTEM_MODULE_INFORMATION_BUFFER Buffer)
{
    if (Buffer)
        ExFreePoolWithTag(Buffer, 'MOMK');
}

static NTSTATUS MoEnumProcesses(
    _Out_ PSYSTEM_PROCESS_INFO* Buffer,
    _Out_ PULONG BufferSize)
{
    NTSTATUS status;
    ULONG need = 0;
    PSYSTEM_PROCESS_INFO info = NULL;

    PAGED_CODE();

    *Buffer = NULL;
    *BufferSize = 0;

    status = ZwQuerySystemInformation(SYSTEM_PROCESS_INFORMATION, &need, sizeof(need), &need);
    if (status != STATUS_INFO_LENGTH_MISMATCH || need == 0)
        return STATUS_UNSUCCESSFUL;

    info = (PSYSTEM_PROCESS_INFO)ExAllocatePool2(
        POOL_FLAG_NON_PAGED, need, 'MOPR');
    if (!info)
        return STATUS_INSUFFICIENT_RESOURCES;

    status = ZwQuerySystemInformation(SYSTEM_PROCESS_INFORMATION, info, need, &need);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(info, 'MOPR');
        return status;
    }

    *Buffer = info;
    *BufferSize = need;
    return STATUS_SUCCESS;
}

static VOID MoFreeProcesses(_In_ PSYSTEM_PROCESS_INFO Buffer)
{
    if (Buffer)
        ExFreePoolWithTag(Buffer, 'MOPR');
}

// ---------------------------------------------------------------------------
// Validacao de ponteiros / EX_FAST_REF
// ---------------------------------------------------------------------------

static BOOLEAN MoPointerInModule(
    _In_ UINT64 Address,
    _In_ UINT64 ModBase,
    _In_ UINT64 ModSize)
{
    return (Address >= ModBase && Address < ModBase + ModSize);
}

// Ponteiro dentro de QUALQUER modulo kernel enumerado (nao so ntoskrnl):
// callbacks registrados por outros drivers sao legitimos nos arrays.
static BOOLEAN MoPointerInModuleList(
    _In_ UINT64 Address,
    _In_ PSYSTEM_MODULE_INFORMATION_BUFFER Mods)
{
    ULONG i;
    if (!Mods)
        return FALSE;
    for (i = 0; i < Mods->Count; i++) {
        UINT64 base = (UINT64)Mods->Module[i].ImageBase;
        UINT64 size = (UINT64)Mods->Module[i].ImageSize;
        if (size != 0 && MoPointerInModule(Address, base, size))
            return TRUE;
    }
    return FALSE;
}

// Alvo explicito (FLAG_EXPLICIT_TARGET): so aceita se (Base,Size) corresponder
// EXATAMENTE a um modulo kernel carregado — impede alvo arbitrario forjado.
static BOOLEAN MoIsLoadedModule(_In_ UINT64 Base, _In_ UINT64 Size)
{
    PSYSTEM_MODULE_INFORMATION_BUFFER mods = NULL;
    ULONG modsLen = 0;
    ULONG i;
    BOOLEAN found = FALSE;
    char line[256];

    PAGED_CODE();

    if (Base == 0 || Size == 0) {
        MoLogString("MoIsLoadedModule: base/size zero\n");
        return FALSE;
    }
    if (!NT_SUCCESS(MoEnumKernelModules(&mods, &modsLen)) || !mods) {
        MoLogString("MoIsLoadedModule: enum falhou\n");
        return FALSE;
    }
    for (i = 0; i < mods->Count; i++) {
        UINT64 mBase = (UINT64)mods->Module[i].ImageBase;
        UINT64 mSize = (UINT64)mods->Module[i].ImageSize;
        const UCHAR* nm = (const UCHAR*)mods->Module[i].Name;
        // diag: loga qualquer modulo dummy* e matches exatos
        if (strstr((const char*)nm, "dummy") || mBase == Base) {
            RtlStringCbPrintfA(line, sizeof(line),
                "MoIsLoadedModule: mod base=0x%llX size=0x%llX name=%s (req base=0x%llX size=0x%llX)\n",
                mBase, mSize, nm, Base, Size);
            MoLogString(line);
        }
        if (mBase == Base && mSize >= Size) {
            found = TRUE;
            break;
        }
    }
    if (!found) {
        RtlStringCbPrintfA(line, sizeof(line),
            "MoIsLoadedModule: REJEITOU base=0x%llX size=0x%llX (mods=%lu)\n",
            Base, Size, mods->Count);
        MoLogString(line);
    }
    MoFreeKernelModules(mods);
    return found;
}

// Decodifica uma entrada EX_FAST_REF do array: low nibble = refcount.
// Valida o bloco e a funcao com MmIsAddressValid.
static BOOLEAN MoDecodeCallbackEntry(
    _In_ ULONG_PTR Entry,
    _Out_ PULONG_PTR Function)
{
    PEX_CALLBACK_ROUTINE_BLOCK block;
    PVOID function;

    *Function = 0;
    if (Entry == 0)
        return FALSE;

    block = (PEX_CALLBACK_ROUTINE_BLOCK)(Entry & ~(ULONG_PTR)0xF);
    if (!MmIsAddressValid(block))
        return FALSE;

    function = (PVOID)(ULONG_PTR)block->Function;
    if (!function || !MmIsAddressValid(function))
        return FALSE;

    *Function = (ULONG_PTR)function;
    return TRUE;
}

// Array de 64 slots integralmente dentro de [NtosBase, NtosBase+NtosSize).
static BOOLEAN MoArrayWithinNtos(
    _In_ PULONG_PTR Array,
    _In_ UINT64 NtosBase,
    _In_ UINT64 NtosSize)
{
    UINT64 va = (UINT64)(ULONG_PTR)Array;
    UINT64 bytes = MO_CALLBACK_ARRAY_SLOTS * sizeof(ULONG_PTR);
    if (va < NtosBase)
        return FALSE;
    if ((va - NtosBase) + bytes > NtosSize)
        return FALSE;
    return TRUE;
}

// ---------------------------------------------------------------------------
// Resolucao dinamica dos arrays Psp*NotifyRoutine (v0.32)
// ---------------------------------------------------------------------------

// Score de um candidato a array: conta slots que sao zero ou decodificam como
// EX_FAST_REF valido apontando para modulo kernel conhecido. Retorna 0 se o
// candidato esta fora do ntoskrnl, desalinhado ou com memoria invalida.
static ULONG MoScoreArrayCandidate(
    _In_ UINT64 CandidateVa,
    _In_ PSYSTEM_MODULE_INFORMATION_BUFFER Mods,
    _In_ UINT64 NtosBase,
    _In_ UINT64 NtosSize,
    _Out_ PULONG UsedValid)
{
    PULONG_PTR arr;
    ULONG good = 0;
    ULONG used = 0;
    ULONG i;

    *UsedValid = 0;

    if ((CandidateVa & 0x7) != 0)
        return 0;
    if (CandidateVa < NtosBase)
        return 0;
    if ((CandidateVa - NtosBase) + (MO_CALLBACK_ARRAY_SLOTS * sizeof(ULONG_PTR)) > NtosSize)
        return 0;

    arr = (PULONG_PTR)(ULONG_PTR)CandidateVa;

    for (i = 0; i < MO_CALLBACK_ARRAY_SLOTS; i++) {
        ULONG_PTR entry;
        ULONG_PTR function;

        if (!MmIsAddressValid(&arr[i]))
            return 0;

        entry = arr[i];
        if (entry == 0) {
            good++;
            continue;
        }
        if (!MoDecodeCallbackEntry(entry, &function))
            continue;
        if (!MoPointerInModuleList((UINT64)function, Mods))
            continue;
        good++;
        used++;
    }

    *UsedValid = used;
    return good;
}

// ---------------------------------------------------------------------------
// Resolucao dinamica dos arrays Psp*NotifyRoutine (v0.32c, ground-truth 19045)
//
// Os exports PsSet*NotifyRoutine sao stubs finos (sub rsp,28 / xor / call
// <internal>). A referencia ao array (LEA RIP-relative p/ .data) vive na
// funcao INTERNA. Verificado por disasm do ntoskrnl 10.0.19041.7181:
//   LoadImage  : internal(PsSetLoadImageNotifyRoutine)+0x41   -> RVA 0xCEC360
//   Thread     : internal(PsSetCreateThreadNotifyRoutine)+0x26 -> RVA 0xCEC560
//   Process(Ex): internal(PsSetCreateProcessNotifyRoutineEx)+0x62 -> RVA 0xCEC760
// Algoritmo build-agnostico: seguir o call rel32 do stub; na funcao interna,
// o PRIMEIRO LEA (REX.W + 8D, ModRM RIP-rel) cujo alvo cai na secao .data do
// ntos E valida como array EX_FAST_REF (score>=min; used pode ser 0 — array
// vazio e' legitimo) e' o array. Sem RVA fixo. Falha = inerte (fail-closed).
// ---------------------------------------------------------------------------

#define MO_STUB_SCAN_BYTES          48
#define MO_INTERNAL_SCAN_BYTES      384
#define MO_OBJECT_TYPE_NAME_OFFSET  0x10

// Parse do cabecalho PE do ntoskrnl em memoria: retorna a faixa da secao
// ".data" (onde os arrays Psp* moram). FALSE = fail-closed.
static BOOLEAN MoGetNtosDataRange(
    _In_ UINT64 NtosBase,
    _Out_ PUINT64 DataStart,
    _Out_ PUINT64 DataEnd)
{
    PIMAGE_DOS_HEADER dos;
    PIMAGE_NT_HEADERS64 nt;
    PIMAGE_SECTION_HEADER sec;
    ULONG i;

    *DataStart = 0;
    *DataEnd = 0;

    dos = (PIMAGE_DOS_HEADER)(ULONG_PTR)NtosBase;
    if (!MmIsAddressValid(dos) || dos->e_magic != IMAGE_DOS_SIGNATURE)
        return FALSE;
    if (!MmIsAddressValid((PUCHAR)dos + dos->e_lfanew) ||
        !MmIsAddressValid((PUCHAR)dos + dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64)))
        return FALSE;
    nt = (PIMAGE_NT_HEADERS64)((PUCHAR)dos + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return FALSE;

    sec = IMAGE_FIRST_SECTION(nt);
    for (i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        if (!MmIsAddressValid(&sec[i]))
            return FALSE;
        if (sec[i].Name[0] == '.' && sec[i].Name[1] == 'd' &&
            sec[i].Name[2] == 'a' && sec[i].Name[3] == 't' &&
            sec[i].Name[4] == 'a') {
            *DataStart = NtosBase + sec[i].VirtualAddress;
            *DataEnd = *DataStart + sec[i].Misc.VirtualSize;
            return TRUE;
        }
    }
    return FALSE;
}

// Segue o call rel32 do stub exportado (se houver) e retorna o primeiro LEA
// RIP-relative da funcao interna cuja target cai na .data e valida como
// array de 64 slots EX_FAST_REF. NULL = nao resolvido (fail-closed).
static PULONG_PTR MoFindArrayViaSetter(
    _In_ PCWSTR SetterName,
    _In_ PSYSTEM_MODULE_INFORMATION_BUFFER Mods,
    _In_ UINT64 NtosBase,
    _In_ UINT64 NtosSize,
    _In_ UINT64 DataStart,
    _In_ UINT64 DataEnd,
    _Out_ PULONG ScoreOut,
    _Out_ PULONG UsedOut)
{
    UNICODE_STRING name;
    PUCHAR exportAddr;
    PUCHAR internal;
    PUCHAR p;

    *ScoreOut = 0;
    *UsedOut = 0;

    RtlInitUnicodeString(&name, SetterName);
    exportAddr = (PUCHAR)MmGetSystemRoutineAddress(&name);
    if (!exportAddr || !MmIsAddressValid(exportAddr))
        return NULL;

    // Stub: procura "E8 <rel32>" (call near) antes do primeiro ret.
    internal = exportAddr;
    for (p = exportAddr; p + 5 <= exportAddr + MO_STUB_SCAN_BYTES; p++) {
        if (!MmIsAddressValid(p) || !MmIsAddressValid(p + 4))
            break;
        if (p[0] == 0xC3)
            break; // ret do stub: sem call -> a exportada ja e' o corpo
        if (p[0] == 0xE8) {
            LONG rel = *(PLONG)(p + 1);
            PUCHAR target = p + 5 + rel;
            if ((UINT64)(ULONG_PTR)target >= NtosBase &&
                (UINT64)(ULONG_PTR)target < NtosBase + NtosSize) {
                internal = target;
            }
            break; // primeiro call do stub = corpo real
        }
    }

    for (p = internal; p + 7 <= internal + MO_INTERNAL_SCAN_BYTES; p++) {
        LONG disp;
        UINT64 target;
        ULONG score;
        ULONG used;

        if (!MmIsAddressValid(p) || !MmIsAddressValid(p + 6))
            break;
        // REX.W (48/4C) + LEA (8D) + ModRM RIP-relative (mod=00 rm=101)
        if (p[0] != 0x48 && p[0] != 0x4C)
            continue;
        if (p[1] != 0x8D)
            continue;
        if ((p[2] & 0xC7) != 0x05)
            continue;

        disp = *(PLONG)(p + 3);
        target = (UINT64)(ULONG_PTR)(p + 7) + (LONG64)disp;
        if (target < DataStart || target >= DataEnd)
            continue;

        score = MoScoreArrayCandidate(target, Mods, NtosBase, NtosSize, &used);
        if (score < MO_ARRAY_MIN_SCORE)
            continue;

        *ScoreOut = score;
        *UsedOut = used;
        return (PULONG_PTR)(ULONG_PTR)target;
    }
    return NULL;
}

// Resolve os 3 arrays Psp*NotifyRoutine de forma build-agnostica.
// All-or-nothing: se qualquer um falhar, retorna STATUS_NOT_SUPPORTED e
// zero a estrutura (fail-closed, modulo inerte).
static NTSTATUS MoResolveCallbackArrays(_Out_ PMO_CALLBACK_ARRAYS Resolved)
{
    static const PCWSTR kSetterNames[3] = {
        L"PsSetLoadImageNotifyRoutine",
        L"PsSetCreateThreadNotifyRoutine",
        L"PsSetCreateProcessNotifyRoutineEx"
    };
    NTSTATUS status;
    PSYSTEM_MODULE_INFORMATION_BUFFER mods = NULL;
    ULONG modsLen = 0;
    UINT64 ntosBase = 0;
    UINT64 ntosSize = 0;
    UINT64 dataStart = 0;
    UINT64 dataEnd = 0;
    PULONG_PTR arrays[3];
    ULONG scores[3];
    ULONG i;

    PAGED_CODE();

    RtlZeroMemory(Resolved, sizeof(*Resolved));
    arrays[0] = NULL;
    arrays[1] = NULL;
    arrays[2] = NULL;
    scores[0] = 0;
    scores[1] = 0;
    scores[2] = 0;

    status = MoEnumKernelModules(&mods, &modsLen);
    if (!NT_SUCCESS(status) || !mods || mods->Count == 0) {
        if (mods)
            MoFreeKernelModules(mods);
        return STATUS_NOT_SUPPORTED;
    }

    ntosBase = (UINT64)mods->Module[0].ImageBase;
    ntosSize = (UINT64)mods->Module[0].ImageSize;
    if (ntosBase == 0 || ntosSize < MO_CALLBACK_ARRAY_SLOTS * sizeof(ULONG_PTR)) {
        MoFreeKernelModules(mods);
        return STATUS_NOT_SUPPORTED;
    }

    if (!MoGetNtosDataRange(ntosBase, &dataStart, &dataEnd)) {
        KdPrint(("MO: resolve: secao .data do ntoskrnl nao localizada\n"));
        MoFreeKernelModules(mods);
        return STATUS_NOT_SUPPORTED;
    }

    for (i = 0; i < 3; i++) {
        ULONG used = 0;
        ULONG j;

        arrays[i] = MoFindArrayViaSetter(kSetterNames[i], mods, ntosBase, ntosSize,
                                         dataStart, dataEnd, &scores[i], &used);
        if (arrays[i]) {
            // arrays sao distintos por construcao logica; colisao = erro.
            for (j = 0; j < i; j++) {
                if (arrays[j] == arrays[i]) {
                    KdPrint(("MO: resolve: %ws colidiu com array anterior\n",
                             kSetterNames[i]));
                    arrays[i] = NULL;
                    break;
                }
            }
        }
        if (!arrays[i]) {
            KdPrint(("MO: resolve: %ws falhou (fail-closed)\n", kSetterNames[i]));
            break;
        }
        if (!MoArrayWithinNtos(arrays[i], ntosBase, ntosSize)) {
            KdPrint(("MO: resolve: %ws candidato fora do ntoskrnl\n", kSetterNames[i]));
            arrays[i] = NULL;
            break;
        }

        KdPrint(("MO: resolve: %ws -> array=%p score=%lu used=%lu\n",
                 kSetterNames[i], arrays[i], scores[i], used));
    }

    MoFreeKernelModules(mods);

    if (!arrays[0] || !arrays[1] || !arrays[2]) {
        RtlZeroMemory(Resolved, sizeof(*Resolved));
        return STATUS_NOT_SUPPORTED;
    }

    Resolved->NtosBase = ntosBase;
    Resolved->NtosSize = ntosSize;
    Resolved->LoadImageArray = arrays[0];
    Resolved->ThreadArray = arrays[1];
    Resolved->ProcessArray = arrays[2];
    Resolved->LoadImageScore = scores[0];
    Resolved->ThreadScore = scores[1];
    Resolved->ProcessScore = scores[2];
    return STATUS_SUCCESS;
}

// ---------------------------------------------------------------------------
// Contagem / remocao de notify routines do alvo
// ---------------------------------------------------------------------------

static ULONG MoCountCallbacksInArray(
    _In_ PULONG_PTR Array,
    _In_ UINT64 TargetBase,
    _In_ UINT64 TargetSize)
{
    ULONG count = 0;
    ULONG i;

    if (!Array || !MmIsAddressValid(Array))
        return 0;

    for (i = 0; i < MO_CALLBACK_ARRAY_SLOTS; i++) {
        ULONG_PTR entry;
        ULONG_PTR function;

        if (!MmIsAddressValid(&Array[i]))
            break;

        entry = Array[i];
        if (entry == 0)
            continue;
        if (!MoDecodeCallbackEntry(entry, &function))
            continue;
        if (MoPointerInModule((UINT64)function, TargetBase, TargetSize))
            count++;
    }
    return count;
}

static ULONG MoDisableCallbacksInArray(
    _In_ PULONG_PTR Array,
    _In_ UINT64 TargetBase,
    _In_ UINT64 TargetSize)
{
    ULONG removed = 0;
    ULONG i;

    if (!Array || !MmIsAddressValid(Array))
        return 0;

    for (i = 0; i < MO_CALLBACK_ARRAY_SLOTS; i++) {
        ULONG_PTR entry;
        ULONG_PTR function;

        if (!MmIsAddressValid(&Array[i]))
            break;

        entry = Array[i];
        if (entry == 0)
            continue;
        if (!MoDecodeCallbackEntry(entry, &function))
            continue;
        if (MoPointerInModule((UINT64)function, TargetBase, TargetSize)) {
            InterlockedExchangePointer((PVOID*)&Array[i], NULL);
            removed++;
        }
    }
    return removed;
}

// Neutralizacao data-only dos arrays de notify routines do kernel.
// Arm=FALSE: dry-run — resolve + conta, zero escrita (default seguro).
// Arm=TRUE : remove as entradas do alvo (MO_KILLER_NEUTRALIZE_FLAG_ARM).
static NTSTATUS MoKillerDisableCallbacks(
    _In_ UINT64 DriverBase,
    _In_ UINT64 DriverSize,
    _In_ BOOLEAN Arm,
    _Out_opt_ PULONG DetectedCount,
    _Out_opt_ PULONG RemovedCount)
{
    MO_CALLBACK_ARRAYS arrays;
    NTSTATUS status;
    ULONG detected = 0;
    ULONG removed = 0;

    PAGED_CODE();

    if (DetectedCount)
        *DetectedCount = 0;
    if (RemovedCount)
        *RemovedCount = 0;

    // Resolucao roda ANTES do gate de alvo: dry-run sem alvo (vgk ausente)
    // continua sendo self-test valido do resolver. ARM sem alvo = invalido.
    status = MoResolveCallbackArrays(&arrays);
    if (!NT_SUCCESS(status))
        return status; // fail-closed: inerte, zero escrita

    // Bounds check explicito contra o ntoskrnl antes de qualquer acesso.
    if (!MoArrayWithinNtos(arrays.LoadImageArray, arrays.NtosBase, arrays.NtosSize) ||
        !MoArrayWithinNtos(arrays.ThreadArray, arrays.NtosBase, arrays.NtosSize) ||
        !MoArrayWithinNtos(arrays.ProcessArray, arrays.NtosBase, arrays.NtosSize)) {
        return STATUS_NOT_SUPPORTED;
    }

    if (DriverBase != 0 && DriverSize != 0) {
        detected += MoCountCallbacksInArray(arrays.LoadImageArray, DriverBase, DriverSize);
        detected += MoCountCallbacksInArray(arrays.ThreadArray, DriverBase, DriverSize);
        detected += MoCountCallbacksInArray(arrays.ProcessArray, DriverBase, DriverSize);
    } else if (Arm) {
        return STATUS_INVALID_PARAMETER;
    }

    if (DetectedCount)
        *DetectedCount = detected;

    KdPrint(("MO: killer %s: img=%p(s%lu) thr=%p(s%lu) prc=%p(s%lu) detected=%lu\n",
             Arm ? "ARM" : "dry-run",
             arrays.LoadImageArray, arrays.LoadImageScore,
             arrays.ThreadArray, arrays.ThreadScore,
             arrays.ProcessArray, arrays.ProcessScore,
             detected));
    MoLogArrays("MO killer", &arrays, detected, Arm);

    if (!Arm)
        return STATUS_SUCCESS; // dry-run: resolvido e contado, zero escrita

    removed += MoDisableCallbacksInArray(arrays.LoadImageArray, DriverBase, DriverSize);
    removed += MoDisableCallbacksInArray(arrays.ThreadArray, DriverBase, DriverSize);
    removed += MoDisableCallbacksInArray(arrays.ProcessArray, DriverBase, DriverSize);

    if (RemovedCount)
        *RemovedCount = removed;

    return (removed > 0) ? STATUS_SUCCESS : STATUS_NOT_FOUND;
}

// ---------------------------------------------------------------------------
// OB callbacks (OBJECT_TYPE.CallbackList)
// ---------------------------------------------------------------------------

// Valida variavel exportada POBJECT_TYPE (PsProcessType/PsThreadType).
// Em Win10 19045 os OBJECT_TYPEs sao alocados de pool (NAO vivem no ntoskrnl
// — verificado em bancada: PsProcessType=0xFFFF9905..., ntos=0xFFFFF806...).
// A validacao correta e' por identidade: OBJECT_TYPE.Name (+0x10) deve ser
// UNICODE_STRING == ExpectedName ("Process"/"Thread").
static PVOID MoGetValidatedObjectType(
    _In_ PCWSTR ExportName,
    _In_ PCWSTR ExpectedName)
{
    UNICODE_STRING name;
    PVOID varAddr;
    PVOID objectType;
    PUNICODE_STRING typeName;
    SIZE_T expectedBytes;
    char line[160];

    RtlInitUnicodeString(&name, ExportName);
    varAddr = MmGetSystemRoutineAddress(&name);
    if (!varAddr || !MmIsAddressValid(varAddr)) {
        RtlStringCbPrintfA(line, sizeof(line), "MO objtype %ws: export ausente\n", ExportName);
        MoLogString(line);
        return NULL;
    }

    objectType = *(PVOID*)varAddr;
    if (!objectType || !MmIsAddressValid(objectType)) {
        RtlStringCbPrintfA(line, sizeof(line), "MO objtype %ws: deref nulo/invalido (var=%p)\n",
                           ExportName, varAddr);
        MoLogString(line);
        return NULL;
    }

    typeName = (PUNICODE_STRING)((PUCHAR)objectType + MO_OBJECT_TYPE_NAME_OFFSET);
    if (!MmIsAddressValid(typeName) || !MmIsAddressValid(typeName->Buffer)) {
        RtlStringCbPrintfA(line, sizeof(line), "MO objtype %ws: Name ilegivel (%p)\n",
                           ExportName, objectType);
        MoLogString(line);
        return NULL;
    }

    expectedBytes = wcslen(ExpectedName) * sizeof(WCHAR);
    if (typeName->Length != (USHORT)expectedBytes ||
        RtlCompareMemory(typeName->Buffer, ExpectedName, expectedBytes) != expectedBytes) {
        RtlStringCbPrintfA(line, sizeof(line),
                           "MO objtype %ws: Name mismatch (len=%u esperado %ws)\n",
                           ExportName, typeName->Length, ExpectedName);
        MoLogString(line);
        return NULL;
    }

    RtlStringCbPrintfA(line, sizeof(line), "MO objtype %ws: OK %p\n", ExportName, objectType);
    MoLogString(line);
    return objectType;
}

static ULONG MoCountObCallbacksForModule(
    _In_ PVOID ObjectType,
    _In_ UINT64 TargetBase,
    _In_ UINT64 TargetSize)
{
    PLIST_ENTRY listHead;
    PLIST_ENTRY entry;
    ULONG count = 0;
    ULONG iter = 0;

    if (!ObjectType)
        return 0;

    listHead = (PLIST_ENTRY)((PUCHAR)ObjectType + MO_OBJECT_TYPE_CALLBACKLIST_OFFSET);
    if (!MmIsAddressValid(listHead))
        return 0;

    for (entry = listHead->Flink;
         entry != listHead && iter < MO_OB_WALK_MAX;
         entry = entry->Flink, iter++) {
        PMO_OB_CALLBACK_ENTRY cb;
        if (!MmIsAddressValid(entry))
            break;
        if (!MmIsAddressValid(entry->Flink))
            break;
        cb = CONTAINING_RECORD(entry, MO_OB_CALLBACK_ENTRY, CallbackList);
        if ((cb->PreOperation && MoPointerInModule((UINT64)cb->PreOperation, TargetBase, TargetSize)) ||
            (cb->PostOperation && MoPointerInModule((UINT64)cb->PostOperation, TargetBase, TargetSize))) {
            count++;
        }
    }
    return count;
}

static ULONG MoDisableObCallbacksForModule(
    _In_ PVOID ObjectType,
    _In_ UINT64 TargetBase,
    _In_ UINT64 TargetSize)
{
    PLIST_ENTRY listHead;
    PLIST_ENTRY entry;
    ULONG removed = 0;
    ULONG iter = 0;
    KIRQL oldIrql;

    if (!ObjectType)
        return 0;

    listHead = (PLIST_ENTRY)((PUCHAR)ObjectType + MO_OBJECT_TYPE_CALLBACKLIST_OFFSET);
    if (!MmIsAddressValid(listHead))
        return 0;

    KeRaiseIrql(APC_LEVEL, &oldIrql);
    entry = listHead->Flink;
    while (entry != listHead && iter < MO_OB_WALK_MAX) {
        PLIST_ENTRY next;
        PMO_OB_CALLBACK_ENTRY cb;

        if (!MmIsAddressValid(entry))
            break;
        next = entry->Flink;
        if (!MmIsAddressValid(next))
            break;

        cb = CONTAINING_RECORD(entry, MO_OB_CALLBACK_ENTRY, CallbackList);
        if ((cb->PreOperation && MoPointerInModule((UINT64)cb->PreOperation, TargetBase, TargetSize)) ||
            (cb->PostOperation && MoPointerInModule((UINT64)cb->PostOperation, TargetBase, TargetSize))) {
            // Sem unlink (RemoveEntryList corrompe quando o kernel libera a
            // entry por conta propria — advertencia EDRBlind verificada por
            // LUNE). Enabled=0 desliga a entrega mantendo a lista coerente;
            // Pre/Post intactos => count/detect continuam enxergando a entry.
            cb->Enabled = 0;
            removed++;
        }
        entry = next;
        iter++;
    }
    KeLowerIrql(oldIrql);
    return removed;
}

// Shield de handles (OB callbacks) do alvo.
// Arm=FALSE: dry-run — valida object types + conta, zero escrita.
// Arm=TRUE : desliga as entradas do alvo da CallbackList.
static NTSTATUS MoKillerShieldHandles(
    _In_ UINT64 DriverBase,
    _In_ UINT64 DriverSize,
    _In_ BOOLEAN Arm,
    _Out_opt_ PULONG DetectedCount,
    _Out_opt_ PULONG RemovedCount)
{
    PVOID procType = NULL;
    PVOID threadType = NULL;
    ULONG detected = 0;
    ULONG removed = 0;

    PAGED_CODE();

    if (DetectedCount)
        *DetectedCount = 0;
    if (RemovedCount)
        *RemovedCount = 0;

    // Dry-run sem alvo e' valido (valida objtypes); ARM exige alvo (gate abaixo).
    procType = MoGetValidatedObjectType(L"PsProcessType", L"Process");
    threadType = MoGetValidatedObjectType(L"PsThreadType", L"Thread");
    if (!procType && !threadType) {
        KdPrint(("MO: shield: PsProcessType/PsThreadType invalidos (fail-closed)\n"));
        return STATUS_NOT_SUPPORTED;
    }

    if (DriverBase != 0 && DriverSize != 0) {
        if (procType)
            detected += MoCountObCallbacksForModule(procType, DriverBase, DriverSize);
        if (threadType)
            detected += MoCountObCallbacksForModule(threadType, DriverBase, DriverSize);
    } else if (Arm) {
        return STATUS_INVALID_PARAMETER; // ARM exige alvo concreto
    }

    if (DetectedCount)
        *DetectedCount = detected;

    KdPrint(("MO: shield %s: procType=%p threadType=%p detected=%lu\n",
             Arm ? "ARM" : "dry-run", procType, threadType, detected));

    if (!Arm)
        return STATUS_SUCCESS; // dry-run: zero escrita

    if (procType)
        removed += MoDisableObCallbacksForModule(procType, DriverBase, DriverSize);
    if (threadType)
        removed += MoDisableObCallbacksForModule(threadType, DriverBase, DriverSize);

    if (RemovedCount)
        *RemovedCount = removed;

    KdPrint(("MO: disabled %lu Vanguard OB callbacks\n", removed));
    return (removed > 0) ? STATUS_SUCCESS : STATUS_NOT_FOUND;
}

// ---------------------------------------------------------------------------
// v0.44: sniffer do canal vgc<->vgk (aprendizado do protocolo — fase 1 do
// INTERCEPT_COMM). Hook pass-through de IRP_MJ_DEVICE_CONTROL em
// \Driver\vgk (device \Device\vgk_PLZNOHACK, enumerado 10/24 via objenum).
// Loga cada IOCTL (code, lens, pid, processo) em mo-vgk-sniff.log.
// PG: hook em driver object de terceiro — mesma classe do hook de \Null
// (que sobreviveu); observar 0x109/0x1c. NAO modifica nada: pass-through
// total. O modo spoof (fase 2) vem depois do protocolo mapeado.
// ---------------------------------------------------------------------------
static PDRIVER_DISPATCH g_VgkOrigDeviceControl = NULL;
static volatile LONG g_VgkSniffActive = 0;
static PVOID g_VgkSlotVa = NULL;          // T-M4: slot MajorFunction[14] do vgk
static PHYSICAL_ADDRESS g_VgkSlotPa = { 0 };

static VOID MoLogSniff(_In_ ULONG Code, _In_ ULONG InLen, _In_ ULONG OutLen)
{
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\??\\C:\\hvstack_v2\\logs\\mo-vgk-sniff.log");
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE hFile;
    LARGE_INTEGER offset;
    char line[192];
    SIZE_T len;
    const char* proc;

    offset.QuadPart = -1;
    proc = PsGetProcessImageFileName(PsGetCurrentProcess());
    if (!NT_SUCCESS(RtlStringCchPrintfA(line, sizeof(line),
            "io=0x%08X in=%lu out=%lu pid=%I64u proc=%s\n",
            Code, InLen, OutLen,
            (UINT64)(UINT_PTR)PsGetCurrentProcessId(),
            proc ? proc : "?")))
        return;
    if (!NT_SUCCESS(RtlStringCbLengthA(line, sizeof(line), &len)))
        return;
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwCreateFile(&hFile, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb,
                                 NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ,
                                 FILE_OPEN_IF, FILE_NON_DIRECTORY_FILE, NULL, 0))) {
        ZwWriteFile(hFile, NULL, NULL, NULL, &iosb, (PVOID)line, (ULONG)len, &offset, NULL);
        ZwClose(hFile);
    }
}

// v0.46: loga conteudo (hex) das respostas do vgk p/ os codigos quentes.
static VOID MoLogSniffContent(_In_ ULONG Code, _In_reads_bytes_(Len) const UCHAR* Data,
                              _In_ ULONG Len)
{
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\??\\C:\\hvstack_v2\\logs\\mo-vgk-sniff-content.log");
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE hFile;
    LARGE_INTEGER offset;
    char line[8 + 32 * 3 + 8];
    SIZE_T len;
    ULONG i;
    char* w;

    offset.QuadPart = -1;
    if (!NT_SUCCESS(RtlStringCchPrintfA(line, sizeof(line), "io=0x%08X out=", Code)))
        return;
    w = line + strlen(line);
    for (i = 0; i < Len && i < 32; i++) {
        if (!NT_SUCCESS(RtlStringCchPrintfA(w, (SIZE_T)(line + sizeof(line) - w),
                                            "%02X", Data[i])))
            break;
        w += 2;
    }
    (VOID)RtlStringCchPrintfA(w, (SIZE_T)(line + sizeof(line) - w), "\n");
    if (!NT_SUCCESS(RtlStringCbLengthA(line, sizeof(line), &len)))
        return;
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwCreateFile(&hFile, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb,
                                 NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ,
                                 FILE_OPEN_IF, FILE_NON_DIRECTORY_FILE, NULL, 0))) {
        ZwWriteFile(hFile, NULL, NULL, NULL, &iosb, (PVOID)line, (ULONG)len, &offset, NULL);
        ZwClose(hFile);
    }
}

// v0.46b: ring de conteudo (a completion do IRP pode vir em DISPATCH —
// sem file I/O la; o watchdog thread drena em PASSIVE).
// v0.49: ring 64 -> 256 + contador de drops (G-M2S: perda de amostra vira
// sinal visivel no log em vez de silencio).
#define MO_SNIFF_RING_CAP 256
typedef struct _MO_SNIFF_RING_ENTRY {
    ULONG Code;
    ULONG Len;
    UCHAR Data[32];
} MO_SNIFF_RING_ENTRY;
static MO_SNIFF_RING_ENTRY g_SniffRing[MO_SNIFF_RING_CAP];
static volatile LONG g_SniffRingHead = 0;
static volatile LONG g_SniffRingTail = 0;
static volatile LONG g_SniffRingDrops = 0; // push com ring cheio

// v0.49 (G-M2S, preparo M2-shadow): contadores por janela (reset a cada
// drain/ciclo do watchdog) dos codigos quentes nao-heartbeat + heartbeat.
// Mudanca de padrao pos-neutralize = risco R3 do review do plano M.
#define MO_WIN_CODE_COUNT 4
static const ULONG g_WinCodes[MO_WIN_CODE_COUNT] = {
    0x22C00C, 0x22C098, 0x22C014, 0x22C034
};
static volatile LONG g_WinCounts[MO_WIN_CODE_COUNT] = { 0, 0, 0, 0 };
static volatile LONG g_WinHeartbeat = 0; // 0x22C038 (tem de seguir > 0)

static VOID MoSniffRingPush(_In_ ULONG Code, _In_reads_bytes_(Len) const UCHAR* Data,
                            _In_ ULONG Len)
{
    LONG head = g_SniffRingHead;
    LONG next = (head + 1) % MO_SNIFF_RING_CAP;
    MO_SNIFF_RING_ENTRY* e;
    if (next == g_SniffRingTail) {
        // cheio: dropa (melhor que travar o dispatch do vgk), mas conta.
        InterlockedIncrement(&g_SniffRingDrops);
        return;
    }
    e = &g_SniffRing[head];
    e->Code = Code;
    e->Len = Len > 32 ? 32 : Len;
    RtlCopyMemory(e->Data, Data, e->Len);
    MemoryBarrier();
    g_SniffRingHead = next;
}

// v0.49: logger de texto livre p/ o log de metadata (drops, janela G-M2S).
static VOID MoSniffLogText(_In_z_ const char* fmt, ...)
{
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\??\\C:\\hvstack_v2\\logs\\mo-vgk-sniff.log");
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE hFile;
    LARGE_INTEGER offset;
    char line[200];
    va_list ap;
    SIZE_T len;

    va_start(ap, fmt);
    if (!NT_SUCCESS(RtlStringCchVPrintfA(line, sizeof(line), fmt, ap))) {
        va_end(ap);
        return;
    }
    va_end(ap);
    if (!NT_SUCCESS(RtlStringCbLengthA(line, sizeof(line), &len)))
        return;
    offset.QuadPart = -1;
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwCreateFile(&hFile, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb,
                                 NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ,
                                 FILE_OPEN_IF, FILE_NON_DIRECTORY_FILE, NULL, 0))) {
        ZwWriteFile(hFile, NULL, NULL, NULL, &iosb, (PVOID)line, (ULONG)len, &offset, NULL);
        ZwClose(hFile);
    }
}

// Chamado pelo watchdog thread (mo_vanguard.c) em PASSIVE a cada ciclo.
VOID MoSniffDrainPending(VOID)
{
    LONG drops = InterlockedExchange(&g_SniffRingDrops, 0);
    LONG hb = InterlockedExchange(&g_WinHeartbeat, 0);
    LONG w0 = InterlockedExchange(&g_WinCounts[0], 0);
    LONG w1 = InterlockedExchange(&g_WinCounts[1], 0);
    LONG w2 = InterlockedExchange(&g_WinCounts[2], 0);
    LONG w3 = InterlockedExchange(&g_WinCounts[3], 0);

    if (drops > 0)
        MoSniffLogText("[SNIFF] ring drops=%ld\n", drops);
    if (hb > 0 || w0 || w1 || w2 || w3)
        MoSniffLogText("[WIN] hb=%ld c00C=%ld c098=%ld c014=%ld c034=%ld\n",
                       hb, w0, w1, w2, w3);
    while (g_SniffRingTail != g_SniffRingHead) {
        MO_SNIFF_RING_ENTRY* e = &g_SniffRing[g_SniffRingTail];
        MO_SNIFF_RING_ENTRY snap;
        RtlCopyMemory(&snap, e, sizeof(snap));
        g_SniffRingTail = (g_SniffRingTail + 1) % MO_SNIFF_RING_CAP;
        MoLogSniffContent(snap.Code, snap.Data, snap.Len);
    }
}

// Completion no MESMO stack location (hook de dispatch, nao filtro):
// IoCompleteRequest chama a completion do slot corrente ao completar.
// Guardamos a completion original e encadeamos.
typedef struct _MO_SNIFF_CTX {
    ULONG Code;
    PIO_COMPLETION_ROUTINE OldRoutine;
    PVOID OldContext;
    UCHAR OldControl;
} MO_SNIFF_CTX;

static NTSTATUS MoVgkSniffCompletion(_In_ PDEVICE_OBJECT DeviceObject,
                                     _In_ PIRP Irp, _In_reads_bytes_opt_(_Inexpressible_(0)) PVOID Ctx)
{
    MO_SNIFF_CTX* ctx = (MO_SNIFF_CTX*)Ctx;
    UNREFERENCED_PARAMETER(DeviceObject);
    if (ctx && NT_SUCCESS(Irp->IoStatus.Status)) {
        PVOID sb = Irp->AssociatedIrp.SystemBuffer;
        ULONG outLen = (ULONG)Irp->IoStatus.Information;
        ULONG code = ctx->Code;
        if (sb && outLen > 0) {
            // G-M2S (v0.49): contadores por janela ANTES do filtro FNV —
            // o drain reseta a cada ciclo e loga o padrao (R3 review plano M).
            ULONG wi;
            if (code == 0x22C038) InterlockedIncrement(&g_WinHeartbeat);
            for (wi = 0; wi < MO_WIN_CODE_COUNT; wi++) {
                if (g_WinCodes[wi] == code) {
                    InterlockedIncrement(&g_WinCounts[wi]);
                    break;
                }
            }
            // FNV por codigo: so' empurra se o conteudo mudou ou 1/256
            // (heartbeat a 80/s inundaria o ring).
            static UINT64 s_LastHash[8];
            static ULONG s_Ctr[8];
            ULONG slot = (code == 0x22C038) ? 0 : (code == 0x22C00C) ? 1 :
                         (code == 0x22C098) ? 2 : (code == 0x22C014) ? 3 :
                         (code == 0x22C034) ? 4 : 5;
            ULONG n = outLen > 32 ? 32 : outLen;
            const UCHAR* p = (const UCHAR*)sb;
            UINT64 h = 1469598103934665603ULL;
            ULONG i;
            for (i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ULL; }
            if (h != s_LastHash[slot] || (++s_Ctr[slot] & 0xFF) == 0) {
                s_LastHash[slot] = h;
                MoSniffRingPush(code, p, n);
            }
        }
    }
    if (ctx) {
        PIO_COMPLETION_ROUTINE oldR = ctx->OldRoutine;
        PVOID oldC = ctx->OldContext;
        UCHAR oldCtrl = ctx->OldControl;
        ExFreePoolWithTag(ctx, 'coMS');
        if (oldR) {
            BOOLEAN invoke =
                (NT_SUCCESS(Irp->IoStatus.Status) && (oldCtrl & SL_INVOKE_ON_SUCCESS)) ||
                (Irp->IoStatus.Status == STATUS_CANCELLED && (oldCtrl & SL_INVOKE_ON_CANCEL)) ||
                (!NT_SUCCESS(Irp->IoStatus.Status) && Irp->IoStatus.Status != STATUS_CANCELLED &&
                 (oldCtrl & SL_INVOKE_ON_ERROR));
            if (invoke)
                return oldR(DeviceObject, Irp, oldC);
            if (Irp->PendingReturned)
                IoMarkIrpPending(Irp);
            return STATUS_SUCCESS;
        }
    }
    if (Irp->PendingReturned)
        IoMarkIrpPending(Irp);
    return STATUS_SUCCESS;
}

static BOOLEAN MoSniffIsHotCode(_In_ ULONG code)
{
    return code == 0x0022C038 || code == 0x0022C00C ||
           code == 0x0022C098 || code == 0x0022C014 ||
           code == 0x0022C034;   // liveness do vgc (LUNE)
}

static NTSTATUS MoVgkHookDeviceControl(_In_ PDEVICE_OBJECT DeviceObject,
                                       _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    ULONG code = sp->Parameters.DeviceIoControl.IoControlCode;
    BOOLEAN isPassive = (KeGetCurrentIrql() == PASSIVE_LEVEL);
    BOOLEAN hot = MoSniffIsHotCode(code) && (code & 3) == METHOD_BUFFERED;

    // PASSIVE apenas (IRP_MJ_DEVICE_CONTROL chega em PASSIVE; belt & suspenders
    // porque SEH nao existe em imagem mapeada — v0.42).
    if (isPassive) {
        MoLogSniff(code,
                   sp->Parameters.DeviceIoControl.InputBufferLength,
                   sp->Parameters.DeviceIoControl.OutputBufferLength);
    }

    // v0.46c: hook de dispatch NAO e' filtro de stack — completion so' funciona
    // no slot CORRENTE (save/chain da original). IoSetCompletionRoutine em
    // "next" nunca era chamado (estava abaixo do completer — por isso a
    // captura de conteudo da v0.46/b ficou muda).
    if (hot) {
        MO_SNIFF_CTX* ctx = (MO_SNIFF_CTX*)ExAllocatePoolWithTag(
            NonPagedPoolNx, sizeof(MO_SNIFF_CTX), 'coMS');
        if (ctx) {
            ctx->Code = code;
            ctx->OldRoutine = sp->CompletionRoutine;
            ctx->OldContext = sp->Context;
            ctx->OldControl = sp->Control;
            sp->CompletionRoutine = MoVgkSniffCompletion;
            sp->Context = ctx;
            sp->Control = SL_INVOKE_ON_SUCCESS;
        }
    }
    return g_VgkOrigDeviceControl(DeviceObject, Irp);
}

static NTSTATUS MoKillerInterceptDriverComm(_In_ UINT64 DriverBase)
{
    NTSTATUS status;
    UNICODE_STRING devName;
    PFILE_OBJECT fileObj = NULL;
    PDEVICE_OBJECT vgkDev = NULL;

    UNREFERENCED_PARAMETER(DriverBase);
    PAGED_CODE();

    if (g_VgkOrigDeviceControl != NULL)
        return STATUS_SUCCESS; // idempotente

    RtlInitUnicodeString(&devName, L"\\Device\\vgk_PLZNOHACK");
    status = IoGetDeviceObjectPointer(&devName, FILE_READ_DATA, &fileObj, &vgkDev);
    if (!NT_SUCCESS(status)) {
        MoLogAuto("INTERCEPT_COMM: open \\Device\\vgk_PLZNOHACK", status);
        return status;
    }

    // fileObj fica referenciado de proposito (nao desinstalamos).
    g_VgkOrigDeviceControl = (PDRIVER_DISPATCH)InterlockedExchangePointer(
        (PVOID*)&vgkDev->DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL],
        (PVOID)MoVgkHookDeviceControl);
    // T-M4 (v0.49): guardar slot p/ o watchdog (self-heal + classificacao).
    g_VgkSlotVa = &vgkDev->DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL];
    g_VgkSlotPa = MmGetPhysicalAddress(g_VgkSlotVa);
    InterlockedExchange(&g_VgkSniffActive, 1);
    MoSniffLogText("[SNIFF] vgk slot VA=0x%p PA=0x%I64x orig=0x%p\n",
                   g_VgkSlotVa, g_VgkSlotPa.QuadPart, g_VgkOrigDeviceControl);
    MoLogAuto("INTERCEPT_COMM: sniff armado em \\Driver\\vgk", STATUS_SUCCESS);
    return STATUS_SUCCESS;
}

// T-M4 (v0.49): chamado pelo watchdog thread (PASSIVE, 5s). Classifica o
// estado do slot do vgk e re-arma se o hook foi removido. Retorna:
// 0 = ok/ausente, 1 = RESTORE (voltou ao orig), 2 = SOBRESCRITA (desconhecido).
ULONG MoVgkSniffWatchdogCheck(VOID)
{
    PDRIVER_DISPATCH cur;
    if (!g_VgkSniffActive || !g_VgkSlotVa)
        return 0;
    cur = *(PDRIVER_DISPATCH*)g_VgkSlotVa;
    if (cur == (PDRIVER_DISPATCH)MoVgkHookDeviceControl)
        return 0;
    if (cur == g_VgkOrigDeviceControl) {
        MoSniffLogText("[SNIFF-WD] RESTORE (slot voltou ao orig) ts=%I64x\n",
                       (UINT64)__rdtsc());
        InterlockedExchangePointer(g_VgkSlotVa, (PVOID)MoVgkHookDeviceControl);
        MoSniffLogText("[SNIFF-WD] re-armado\n");
        return 1;
    }
    MoSniffLogText("[SNIFF-WD] SOBRESCRITA cur=0x%p ts=%I64x\n", cur,
                   (UINT64)__rdtsc());
    InterlockedExchangePointer(g_VgkSlotVa, (PVOID)MoVgkHookDeviceControl);
    MoSniffLogText("[SNIFF-WD] re-armado (apos sobrescrita)\n");
    return 2;
}

// ---------------------------------------------------------------------------
// Deteccao do Vanguard
// ---------------------------------------------------------------------------

NTSTATUS MoKillerDetectVanguard(
    _Out_ PMO_KILLER_STATUS_RESPONSE Res)
{
    NTSTATUS status;
    PSYSTEM_MODULE_INFORMATION_BUFFER mods = NULL;
    PSYSTEM_PROCESS_INFO procs = NULL;
    ULONG modsLen = 0, procsLen = 0;
    ULONG i;

    PAGED_CODE();

    Res->Detected = 0;
    Res->DriverLoaded = 0;
    Res->ServiceRunning = 0;
    Res->DriverBase = 0;
    Res->DriverSize = 0;
    Res->CallbackCount = 0;
    Res->HookCount = 0;
    Res->DetectionFlagsSnapshot = 0;
    Res->DriverEntryPoint = 0;
    Res->TextSectionVa = 0;
    Res->TextSectionSize = 0;
    Res->DataSectionVa = 0;
    Res->DataSectionSize = 0;

    status = MoEnumKernelModules(&mods, &modsLen);
    if (NT_SUCCESS(status) && mods) {
        for (i = 0; i < mods->Count; i++) {
            PSYSTEM_MODULE_ENTRY e = &mods->Module[i];
            if (MoStringEndsWithA(e->Name, (const UCHAR*)"vgk.sys") ||
                MoStringEndsWithA(e->Name, (const UCHAR*)"\\vgk.sys")) {
                Res->DriverLoaded = 1;
                Res->Detected = 1;
                Res->DriverBase = (UINT64)e->ImageBase;
                Res->DriverSize = (UINT64)e->ImageSize;

                // Inspecionar headers PE do vgk para expor entry point e bounds
                // das secoes .text/.data. Leitura apenas; nao modifica o driver.
                {
                    PIMAGE_NT_HEADERS64 nt = MoPeImageNtHeader(Res->DriverBase);
                    if (nt) {
                        Res->DriverEntryPoint = Res->DriverBase +
                            nt->OptionalHeader.AddressOfEntryPoint;
                    }
                    MoPeGetSectionBounds(Res->DriverBase, ".text",
                        &Res->TextSectionVa, &Res->TextSectionSize);
                    MoPeGetSectionBounds(Res->DriverBase, ".data",
                        &Res->DataSectionVa, &Res->DataSectionSize);
                }
                break;
            }
        }
        MoFreeKernelModules(mods);
        mods = NULL;
    }

    status = MoEnumProcesses(&procs, &procsLen);
    if (NT_SUCCESS(status) && procs) {
        PSYSTEM_PROCESS_INFO cur = procs;
        for (;;) {
            if (MoWideStringMatches(&cur->ImageName, L"vgc.exe") ||
                MoWideStringMatches(&cur->ImageName, L"VGTray.exe") ||
                MoWideStringMatches(&cur->ImageName, L"Riot Games\\VGtray.exe") ||
                MoWideStringMatches(&cur->ImageName, L"VALORANT-Win64-Shipping.exe")) {
                Res->ServiceRunning = 1;
                Res->Detected = 1;
            }
            if (cur->NextEntryOffset == 0)
                break;
            cur = (PSYSTEM_PROCESS_INFO)((PUCHAR)cur + cur->NextEntryOffset);
        }
        MoFreeProcesses(procs);
    }

    // Contagem real de callbacks: resolucao dinamica v0.32 (sem offsets fixos).
    // Falha de resolucao = contagens permanecem 0 (fail-closed, so leitura).
    if (Res->DriverBase != 0) {
        MO_CALLBACK_ARRAYS arrays;
        if (NT_SUCCESS(MoResolveCallbackArrays(&arrays))) {
            PVOID procType;
            PVOID threadType;

            Res->CallbackCount =
                MoCountCallbacksInArray(arrays.LoadImageArray, Res->DriverBase, Res->DriverSize) +
                MoCountCallbacksInArray(arrays.ThreadArray, Res->DriverBase, Res->DriverSize) +
                MoCountCallbacksInArray(arrays.ProcessArray, Res->DriverBase, Res->DriverSize);

            procType = MoGetValidatedObjectType(L"PsProcessType", L"Process");
            threadType = MoGetValidatedObjectType(L"PsThreadType", L"Thread");
            if (procType)
                Res->ObCallbackCount += MoCountObCallbacksForModule(
                    procType, Res->DriverBase, Res->DriverSize);
            if (threadType)
                Res->ObCallbackCount += MoCountObCallbacksForModule(
                    threadType, Res->DriverBase, Res->DriverSize);
        } else {
            KdPrint(("MO: detect: resolucao dinamica falhou (fail-closed)\n"));
        }
    }

    Res->HookCount = 0;

    return STATUS_SUCCESS;
}

NTSTATUS MoHandleKillerStatus(
    _Inout_ PVOID Buffer,
    _In_ ULONG InLen,
    _In_ ULONG OutLen,
    _Out_ PULONG_PTR Info)
{
    PMO_KILLER_STATUS_REQUEST req;
    PMO_KILLER_STATUS_RESPONSE res;
    ULONG target;

    PAGED_CODE();

    *Info = 0;
    if (InLen < sizeof(MO_KILLER_STATUS_REQUEST) ||
        OutLen < sizeof(MO_KILLER_STATUS_RESPONSE)) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    req = (PMO_KILLER_STATUS_REQUEST)Buffer;
    res = (PMO_KILLER_STATUS_RESPONSE)Buffer;

    if (req->Magic != MO_REQUEST_MAGIC)
        return STATUS_INVALID_PARAMETER;

    target = req->Target;
    RtlZeroMemory(res, sizeof(*res));

    if (target != MoAcVanguard) {
        // Por enquanto so Vanguard esta implementado
        res->Status = MoErrorNotImplemented;
        *Info = sizeof(MO_KILLER_STATUS_RESPONSE);
        return STATUS_SUCCESS;
    }

    res->Status = MoSuccess;
    MoKillerDetectVanguard(res);

    *Info = sizeof(MO_KILLER_STATUS_RESPONSE);
    return STATUS_SUCCESS;
}

// ---------------------------------------------------------------------------
// Log em arquivo (auto-neutralize path)
// ---------------------------------------------------------------------------

static VOID MoLogString(_In_ PCSTR line)
{
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\??\\C:\\hvstack_v2\\logs\\mo-auto-neutralize.log");
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE hFile;
    SIZE_T len;
    LARGE_INTEGER offset;
    offset.QuadPart = -1;
    if (!NT_SUCCESS(RtlStringCbLengthA(line, 512, &len)))
        return;
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwCreateFile(&hFile, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb,
                                 NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ,
                                 FILE_OPEN_IF, FILE_NON_DIRECTORY_FILE, NULL, 0))) {
        ZwWriteFile(hFile, NULL, NULL, NULL, &iosb, (PVOID)line, (ULONG)len, &offset, NULL);
        ZwClose(hFile);
    }
}

static VOID MoLogAuto(_In_ PCSTR msg, _In_ NTSTATUS status)
{
    char line[256];
    if (!NT_SUCCESS(RtlStringCbPrintfA(line, sizeof(line), "%s: 0x%08X\n", msg, status)))
        return;
    MoLogString(line);
}

static VOID MoLogArrays(_In_ PCSTR Tag, _In_ PMO_CALLBACK_ARRAYS Arrays,
                        _In_ ULONG Detected, _In_ BOOLEAN Arm)
{
    char line[512];
    if (!NT_SUCCESS(RtlStringCbPrintfA(line, sizeof(line),
        "%s %s: ntos=0x%llX-0x%llX img=%p(s%u) thr=%p(s%u) prc=%p(s%u) detected=%u\n",
        Tag, Arm ? "ARM" : "dry-run",
        Arrays->NtosBase, Arrays->NtosBase + Arrays->NtosSize,
        (PVOID)Arrays->LoadImageArray, Arrays->LoadImageScore,
        (PVOID)Arrays->ThreadArray, Arrays->ThreadScore,
        (PVOID)Arrays->ProcessArray, Arrays->ProcessScore,
        Detected)))
        return;
    MoLogString(line);
}

// ---------------------------------------------------------------------------
// Auto-neutralize retardado (v0.34): gate de registry + timer/DPC/worker
// ---------------------------------------------------------------------------

// Forward: rotina do work item (definida abaixo, usada pelo DPC e pelo init).
static VOID MoKillerNeutralizeWorker(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_opt_ PVOID Context);

// Gate de registry: HKLM\SYSTEM\CurrentControlSet\Services\HvCoreR15\
// Parameters!MoAutoNeutralizeArm (DWORD). Ausente/0 => dry-run (default);
// 1 => ARM automatico quando a contagem estabilizar. Lido no init (PASSIVE).
static VOID MoKillerReadArmConfig(VOID)
{
    RTL_QUERY_REGISTRY_TABLE table[2];
    ULONG arm = 0;
    NTSTATUS status;
    char line[160];

    PAGED_CODE();

    RtlZeroMemory(table, sizeof(table));
    table[0].QueryRoutine = NULL;
    table[0].Flags = RTL_QUERY_REGISTRY_DIRECT;
    table[0].Name = L"MoAutoNeutralizeArm";
    table[0].EntryContext = &arm;
    table[0].DefaultType = REG_DWORD;
    table[0].DefaultData = &arm;
    table[0].DefaultLength = sizeof(arm);

    // Caminho absoluto na hive Machine (RTL_REGISTRY_ABSOLUTE).
    status = RtlQueryRegistryValues(
        RTL_REGISTRY_ABSOLUTE,
        L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\HvCoreR15\\Parameters",
        table, NULL, NULL);
    if (!NT_SUCCESS(status)) {
        // Chave/valor ausente: default 0 (dry-run). Nao e' erro funcional.
        arm = 0;
    }

    InterlockedExchange(&g_KillerArmed, arm ? 1 : 0);
    if (NT_SUCCESS(RtlStringCbPrintfA(line, sizeof(line),
            "MoKiller arm gate: MoAutoNeutralizeArm=%lu (status=0x%08X)\n",
            arm, status))) {
        MoLogString(line);
    }
}

// DPC (DISPATCH): apenas enfileira o work item. O guard interlocked evita
// enfileirar duas vezes o mesmo PIO_WORKITEM (o contrato do IO manager
// exige um item enfileirado por vez); o tick seguinte tenta de novo.
static VOID MoKillerTimerDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID DeferredContext,
    _In_opt_ PVOID SystemArgument1,
    _In_opt_ PVOID SystemArgument2)
{
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(DeferredContext);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    if (!g_KillerInitialized)
        return;
    if (g_KillerWorkItem == NULL)
        return;
    if (InterlockedCompareExchange(&g_KillerWorkerActive, 1, 0) != 0)
        return;
    IoQueueWorkItem(g_KillerWorkItem, MoKillerNeutralizeWorker,
                    DelayedWorkQueue, NULL);
}

// Worker (PASSIVE, system work queue): poll do estado do vgk.
// - vgk ausente: ate MO_AUTO_GIVEUP_POLLS polls, depois giveup.
// - vgk presente: dry-run count; age so quando detected>0 E a contagem esta
//   estavel por 2 polls consecutivos (registro do DriverEntry completo).
// - armedFlag=1: ARM real (callbacks + shield) + 1 poll de verificacao.
// - armedFlag=0: dry-run final (comportamento v0.32/v0.33 preservado).
static VOID MoKillerNeutralizeWorker(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_opt_ PVOID Context)
{
    MO_KILLER_STATUS_RESPONSE status;
    UINT64 base;
    UINT64 size;
    ULONG det = 0;
    ULONG detOb = 0;
    ULONG total;
    ULONG remA = 0;
    ULONG remB = 0;
    ULONG postA = 0;
    ULONG postB = 0;
    LONG attempts;
    LONG last;
    NTSTATUS stCb;
    NTSTATUS stOb;
    char line[256];

    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Context);

    // Ciclo cancelado/encerrado (busy=0) ou unload em curso: sai sem agir.
    if (!g_KillerInitialized ||
        InterlockedCompareExchange(&g_KillerBusy, 0, 0) == 0) {
        goto Done;
    }

    RtlZeroMemory(&status, sizeof(status));
    MoKillerDetectVanguard(&status);
    if (!status.DriverLoaded || status.DriverBase == 0 || status.DriverSize == 0) {
        attempts = InterlockedIncrement(&g_KillerAttempts);
        if (attempts >= MO_AUTO_GIVEUP_POLLS) {
            MoLogString("MoKiller worker: giveup (vgk ausente apos 40 polls)\n");
            KeCancelTimer(&g_KillerTimer);
            InterlockedExchange(&g_KillerBusy, 0);
        }
        goto Done;
    }

    base = status.DriverBase;
    size = status.DriverSize;

    // Dry-run dos dois vetores: conta callbacks do alvo, zero escrita.
    stCb = MoKillerDisableCallbacks(base, size, FALSE, &det, NULL);
    stOb = MoKillerShieldHandles(base, size, FALSE, &detOb, NULL);
    total = det + detOb;

    if (NT_SUCCESS(RtlStringCbPrintfA(line, sizeof(line),
            "MoKiller worker: poll attempt=%ld detected=%lu (cb=%lu ob=%lu st=0x%08X/0x%08X)\n",
            InterlockedCompareExchange(&g_KillerAttempts, 0, 0), total,
            det, detOb, stCb, stOb))) {
        MoLogString(line);
    }

    last = InterlockedCompareExchange(&g_KillerLastDetected, 0, 0);
    if (total > 0 && total == (ULONG)last) {
        // Estavel por 2 polls consecutivos: registro completo, hora de agir.
        if (InterlockedCompareExchange(&g_KillerArmed, 0, 0) != 0) {
            MoKillerDisableCallbacks(base, size, TRUE, NULL, &remA);
            MoKillerShieldHandles(base, size, TRUE, NULL, &remB);
            // 1 poll final de verificacao (dry-run, loga post detected).
            MoKillerDisableCallbacks(base, size, FALSE, &postA, NULL);
            MoKillerShieldHandles(base, size, FALSE, &postB, NULL);
            if (NT_SUCCESS(RtlStringCbPrintfA(line, sizeof(line),
                    "MoKiller worker: ARM done removed=%lu+%lu post detected=%lu\n",
                    remA, remB, postA + postB))) {
                MoLogString(line);
            }
        } else {
            if (NT_SUCCESS(RtlStringCbPrintfA(line, sizeof(line),
                    "MoKiller worker: dry-run final detected=%lu (arm gate off)\n",
                    total))) {
                MoLogString(line);
            }
        }
        KeCancelTimer(&g_KillerTimer);
        InterlockedExchange(&g_KillerBusy, 0);
        goto Done;
    }

    InterlockedExchange(&g_KillerLastDetected, (LONG)total);
    attempts = InterlockedIncrement(&g_KillerAttempts);
    if (attempts >= MO_AUTO_GIVEUP_POLLS) {
        MoLogString("MoKiller worker: giveup (detected instavel/zero apos 40 polls)\n");
        KeCancelTimer(&g_KillerTimer);
        InterlockedExchange(&g_KillerBusy, 0);
    }

Done:
    InterlockedExchange(&g_KillerWorkerActive, 0);
    KeSetEvent(&g_KillerWorkerDone, IO_NO_INCREMENT, FALSE);
}

// Agenda o ciclo de auto-neutralize retardado. Idempotente: a busy flag faz
// single-shot (re-arm enquanto um ciclo esta em curso e' ignorado).
// Chamado a PASSIVE pelo image-notify e pelo caminho "ja carregado".
static VOID MoKillerScheduleDelayedNeutralize(VOID)
{
    LARGE_INTEGER due;

    if (InterlockedCompareExchange(&g_KillerBusy, 1, 0) != 0)
        return; // ciclo ja em curso

    if (!g_KillerInitialized || g_KillerWorkItem == NULL) {
        MoLogString("MoKiller schedule: infra indisponivel (init/workitem)\n");
        InterlockedExchange(&g_KillerBusy, 0);
        return;
    }

    InterlockedExchange(&g_KillerAttempts, 0);
    InterlockedExchange(&g_KillerLastDetected, -1);

    // 500ms relativo (unidades de 100ns, negativo = relativo).
    due.QuadPart = -(LONGLONG)MO_AUTO_POLL_PERIOD_MS * 10000LL;
    KeSetTimerEx(&g_KillerTimer, due, MO_AUTO_POLL_PERIOD_MS, &g_KillerDpc);
    MoLogString("MoKiller schedule: timer armado (500ms, periodico)\n");
}

// ---------------------------------------------------------------------------
// Ciclo de vida do modulo
// ---------------------------------------------------------------------------

NTSTATUS MoKillerInitialize(_In_ PDEVICE_OBJECT HvDeviceObject)
{
    PIO_WORKITEM workItem = NULL;

    PAGED_CODE();

    if (g_KillerInitialized)
        return STATUS_SUCCESS;

    KeInitializeTimer(&g_KillerTimer);
    KeInitializeDpc(&g_KillerDpc, MoKillerTimerDpc, NULL);
    KeInitializeEvent(&g_KillerWorkerDone, SynchronizationEvent, FALSE);
    InterlockedExchange(&g_KillerBusy, 0);
    InterlockedExchange(&g_KillerWorkerActive, 0);
    InterlockedExchange(&g_KillerAttempts, 0);
    InterlockedExchange(&g_KillerLastDetected, -1);

    MoKillerReadArmConfig();

    // IoAllocateWorkItem exige um device object: usa o device principal do
    // HvCore passado pelo caller (MoVanguardInitialize ja recebe de
    // HvCoreDriverEntry). Referencia extra para o cleanup poder liberar.
    if (HvDeviceObject == NULL) {
        MoLogString("MoKiller init: HvDeviceObject NULL (workitem indisponivel)\n");
    } else {
        workItem = IoAllocateWorkItem(HvDeviceObject);
        if (workItem == NULL) {
            MoLogString("MoKiller init: IoAllocateWorkItem falhou\n");
        } else {
            g_KillerWorkItem = workItem;
            ObReferenceObject(HvDeviceObject);
            g_KillerDeviceRef = HvDeviceObject;
        }
    }

    g_KillerInitialized = TRUE;
    KdPrint(("MO: killer initialized (v0.34, armed=%ld)\n",
             InterlockedCompareExchange(&g_KillerArmed, 0, 0)));
    return STATUS_SUCCESS;
}

VOID MoKillerCleanup(VOID)
{
    PAGED_CODE();

    // 1) Derruba o gate primeiro: worker em voo sai sem agir.
    g_KillerInitialized = FALSE;

    // 2) Cancela o timer e espera DPCs ja enfileirados terminarem. Apos o
    //    flush, nenhum work item novo pode ser enfileirado.
    KeCancelTimer(&g_KillerTimer);
    KeFlushQueuedDpcs();

    // 3) Espera work item enfileirado/rodando terminar. O worker sinaliza
    //    g_KillerWorkerDone (auto-reset) como ultima acao de cada execucao.
    while (InterlockedCompareExchange(&g_KillerWorkerActive, 0, 0) != 0) {
        KeWaitForSingleObject(&g_KillerWorkerDone, Executive, KernelMode,
                              FALSE, NULL);
    }

    // 4) Libera o work item e a referencia do device (PASSIVE).
    if (g_KillerWorkItem != NULL) {
        IoFreeWorkItem(g_KillerWorkItem);
        g_KillerWorkItem = NULL;
    }
    if (g_KillerDeviceRef != NULL) {
        ObDereferenceObject(g_KillerDeviceRef);
        g_KillerDeviceRef = NULL;
    }

    InterlockedExchange(&g_KillerBusy, 0);
    KdPrint(("MO: killer cleanup\n"));
}

// ---------------------------------------------------------------------------
// Auto-neutralize Vanguard as soon as vgk.sys is mapped.
// Called from the PsSetLoadImageNotifyRoutine callback installed by the
// stealth (kdmapper) load path.
// v0.34: ACAO RETARDADA — o notify dispara no MAPPING do vgk.sys, ANTES do
// DriverEntry registrar os callbacks (detected=0 neste ponto). Esta funcao
// apenas agenda o ciclo de poll (KTIMER 500ms -> DPC -> worker PASSIVE),
// que espera a contagem estabilizar por 2 ticks antes de agir. O caminho
// "ja carregado" (NULL,NULL,NULL) tambem agenda: o poll resolve no 1o tick.
// O gate de registry decide entre dry-run (default) e ARM automatico.
// ---------------------------------------------------------------------------
VOID MoKillerAutoNeutralize(
    _In_opt_ PUNICODE_STRING FullImageName,
    _In_ HANDLE ProcessId,
    _In_ PIMAGE_INFO ImageInfo)
{
    UNREFERENCED_PARAMETER(FullImageName);
    UNREFERENCED_PARAMETER(ProcessId);
    UNREFERENCED_PARAMETER(ImageInfo);

    PAGED_CODE();

    MoLogString("MoKillerAutoNeutralize enter (v0.34 delayed schedule)\n");

    if (!g_KillerInitialized) {
        MoLogString("MoKillerAutoNeutralize: killer not initialized\n");
        return;
    }

    MoKillerScheduleDelayedNeutralize();

    MoLogString("MoKillerAutoNeutralize done\n");
}

NTSTATUS MoHandleKillerNeutralize(
    _Inout_ PVOID Buffer,
    _In_ ULONG InLen,
    _In_ ULONG OutLen,
    _Out_ PULONG_PTR Info)
{
    PMO_KILLER_NEUTRALIZE_REQUEST req;
    PMO_KILLER_NEUTRALIZE_RESPONSE res;
    MO_KILLER_STATUS_RESPONSE status;
    ULONG target;
    ULONG flags;
    UINT64 reqBase;
    UINT64 reqSize;
    BOOLEAN arm;
    BOOLEAN explicitTarget;
    UINT64 targetBase = 0;
    UINT64 targetSize = 0;
    ULONG detectedTotal = 0;
    ULONG detected = 0;

    PAGED_CODE();

    *Info = 0;
    if (InLen < sizeof(MO_KILLER_NEUTRALIZE_REQUEST) ||
        OutLen < sizeof(MO_KILLER_NEUTRALIZE_RESPONSE)) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    req = (PMO_KILLER_NEUTRALIZE_REQUEST)Buffer;
    res = (PMO_KILLER_NEUTRALIZE_RESPONSE)Buffer;

    if (req->Magic != MO_REQUEST_MAGIC)
        return STATUS_INVALID_PARAMETER;

    // METHOD_BUFFERED: req e res ALIAM o mesmo SystemBuffer. Ler TODOS os
    // campos do request ANTES de zerar a response (16 bytes): TargetBase mora
    // no offset 8 e seria apagado pelo zero (mesma classe do bug v0.26).
    target = req->Target;
    flags = req->Flags;
    reqBase = req->TargetBase;
    reqSize = req->TargetSize;
    RtlZeroMemory(res, sizeof(*res));

    {
        char line[192];
        if (NT_SUCCESS(RtlStringCbPrintfA(line, sizeof(line),
                "MO neutralize enter: flags=0x%X target=%lu base=0x%llX size=0x%llX inLen=%lu\n",
                flags, target, reqBase, reqSize, InLen)))
            MoLogString(line);
    }

    // Sem flag ARM: dry-run — resolve + conta, zero escrita (v0.32).
    arm = (flags & MO_KILLER_NEUTRALIZE_FLAG_ARM) != 0;
    explicitTarget = (flags & MO_KILLER_NEUTRALIZE_FLAG_EXPLICIT_TARGET) != 0;

    if (explicitTarget) {
        // Alvo explicito (teste ARM sem Vanguard): precisa ser modulo carregado.
        if (!MoIsLoadedModule(reqBase, reqSize)) {
            res->Status = MoErrorInvalidParameter;
            res->ActionsFailed = MO_KILLER_NEUTRALIZE_FLAG_DISABLE_CALLBACKS |
                                 MO_KILLER_NEUTRALIZE_FLAG_SHIELD_HANDLES |
                                 MO_KILLER_NEUTRALIZE_FLAG_INTERCEPT_COMM;
            *Info = sizeof(MO_KILLER_NEUTRALIZE_RESPONSE);
            return STATUS_SUCCESS;
        }
        targetBase = reqBase;
        targetSize = reqSize;
    } else {
        if (target != MoAcVanguard) {
            res->Status = MoErrorNotImplemented;
            *Info = sizeof(MO_KILLER_NEUTRALIZE_RESPONSE);
            return STATUS_SUCCESS;
        }
        RtlZeroMemory(&status, sizeof(status));
        MoKillerDetectVanguard(&status);
        targetBase = status.DriverBase;
        targetSize = status.DriverSize;
    }

    if ((flags & MO_KILLER_NEUTRALIZE_FLAG_DISABLE_CALLBACKS) != 0) {
        detected = 0;
        if (NT_SUCCESS(MoKillerDisableCallbacks(targetBase, targetSize,
                                                arm, &detected, NULL))) {
            res->ActionsTaken |= MO_KILLER_NEUTRALIZE_FLAG_DISABLE_CALLBACKS;
        } else {
            res->ActionsFailed |= MO_KILLER_NEUTRALIZE_FLAG_DISABLE_CALLBACKS;
        }
        detectedTotal += detected;
    }
    if ((flags & MO_KILLER_NEUTRALIZE_FLAG_SHIELD_HANDLES) != 0) {
        detected = 0;
        if (NT_SUCCESS(MoKillerShieldHandles(targetBase, targetSize,
                                             arm, &detected, NULL))) {
            res->ActionsTaken |= MO_KILLER_NEUTRALIZE_FLAG_SHIELD_HANDLES;
        } else {
            res->ActionsFailed |= MO_KILLER_NEUTRALIZE_FLAG_SHIELD_HANDLES;
        }
        detectedTotal += detected;
    }
    if ((flags & MO_KILLER_NEUTRALIZE_FLAG_INTERCEPT_COMM) != 0) {
        if (NT_SUCCESS(MoKillerInterceptDriverComm(targetBase))) {
            res->ActionsTaken |= MO_KILLER_NEUTRALIZE_FLAG_INTERCEPT_COMM;
        } else {
            res->ActionsFailed |= MO_KILLER_NEUTRALIZE_FLAG_INTERCEPT_COMM;
        }
    }

    res->DetectedCount = detectedTotal;
    res->Status = MoSuccess;

    *Info = sizeof(MO_KILLER_NEUTRALIZE_RESPONSE);
    return STATUS_SUCCESS;
}
