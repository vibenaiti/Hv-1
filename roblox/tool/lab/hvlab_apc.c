// hvlab_apc.c -- one-shot bench module (loaded by map/KDU): DriverEntry IS the payload.
//
// PRIMITIVE (D2): user-mode APC queued FROM THE KERNEL into an EXISTING target thread.
//   KeInitializeApc(ApcMode=UserMode, NormalRoutine = stub in target VA) + KeInsertQueueApc.
//   KernelRoutine/RundownRoutine free the KAPC (ExFreePoolWithTag).
//
// Reason (measured before): CreateRemoteThread (user) -> STATUS_INVALID_THREAD 0xC000071C;
//   RtlCreateUserThread from kernel -> status 0, wait 0, marker 0, canary INTACT (thread never ran).
//   3 failures of the same class -> new primitive: deliver code to a thread that ALREADY runs.
//
// Steps: find pid -> PsLookupProcessByProcessId -> attach -> alloc RWX in target + write stub
//        -> detach -> enumerate threads (PsGetNextProcessThread) -> queue a UserMode APC to each
//        -> delay 5s -> read marker from target -> log raw numbers to file.
//
// Log: C:\hv\lab\hvlab_apc.log

#include <ntifs.h>
#include <ntimage.h>

// --- not present in this WDK's km headers: declare them ourselves ---
NTSYSAPI NTSTATUS NTAPI ZwQuerySystemInformation(ULONG Class, PVOID Buffer, ULONG Length, PULONG ReturnLength);

typedef enum _KAPC_ENVIRONMENT {
    OriginalApcEnvironment,
    AttachedApcEnvironment,
    CurrentApcEnvironment,
    InsertApcEnvironment
} KAPC_ENVIRONMENT;

typedef VOID (*PKNORMAL_ROUTINE)(PVOID NormalContext, PVOID SystemArgument1, PVOID SystemArgument2);
typedef VOID (*PKKERNEL_ROUTINE)(PKAPC Apc, PKNORMAL_ROUTINE *NormalRoutine, PVOID *NormalContext,
                                 PVOID *SystemArgument1, PVOID *SystemArgument2);
typedef VOID (*PKRUNDOWN_ROUTINE)(PKAPC Apc);

NTKERNELAPI VOID KeInitializeApc(PKAPC Apc, PKTHREAD Thread, KAPC_ENVIRONMENT Environment,
                                 PKKERNEL_ROUTINE KernelRoutine, PKRUNDOWN_ROUTINE RundownRoutine,
                                 PKNORMAL_ROUTINE NormalRoutine, KPROCESSOR_MODE ApcMode, PVOID NormalContext);
NTKERNELAPI BOOLEAN KeInsertQueueApc(PKAPC Apc, PVOID SystemArgument1, PVOID SystemArgument2, KPRIORITY Increment);
NTKERNELAPI PETHREAD PsGetNextProcessThread(PEPROCESS Process, PETHREAD Thread);

#define HVLAB_TAG      'EALH'
#define HVLAB_APC_TAG  'cpAH'
#define HVLAB_LOG      L"\\??\\C:\\hv\\lab\\hvlab_apc.log"

// stub 22 B: writes 'HVC0' (0x30435648) at RVA 0x20 and 0x1234 at RVA 0x24, then ret.
//    0: C7 05 16 00 00 00 48 56 43 30   mov dword [rip+0x16], 0x30435648
//    A: B8 34 12 00 00                  mov eax, 0x1234
//    F: 89 05 0F 00 00 00               mov [rip+0x0F], eax      (-> +0x24)
//   15: C3                              ret                      (returns into KiUserApcDispatcher)
static const UCHAR g_Stub[] = {
    0xC7, 0x05, 0x16, 0x00, 0x00, 0x00, 0x48, 0x56, 0x43, 0x30,
    0xB8, 0x34, 0x12, 0x00, 0x00,
    0x89, 0x05, 0x0F, 0x00, 0x00, 0x00,
    0xC3
};
#define STUB_MARKER_OFF  0x20
#define STUB_VALUE_OFF   0x24
#define CANARY_OFF       0x28

// ---------------------------------------------------------------------------
// file log
// ---------------------------------------------------------------------------
static VOID HvlabLogWrite(_In_ PCSTR Text)
{
    UNICODE_STRING   path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK   iosb;
    HANDLE  h = NULL;
    SIZE_T  len = 0;

    while (Text[len]) len++;
    RtlInitUnicodeString(&path, HVLAB_LOG);
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateFile(&h, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb, NULL,
                                 FILE_ATTRIBUTE_NORMAL, 0, FILE_OPEN_IF,
                                 FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0))) return;
    ZwWriteFile(h, NULL, NULL, NULL, &iosb, (PVOID)Text, (ULONG)len, NULL, NULL);
    ZwClose(h);
}

static VOID HvlabLogHex(_In_ PCSTR Prefix, _In_ ULONG64 Value)
{
    CHAR buf[128]; ULONG i = 0;
    while (Prefix[i] && i < 100) { buf[i] = Prefix[i]; i++; }
    buf[i++] = '0'; buf[i++] = 'x';
    for (INT shift = 60; shift >= 0; shift -= 4) {
        ULONG nib = (ULONG)((Value >> shift) & 0xF);
        buf[i++] = (CHAR)(nib < 10 ? ('0' + nib) : ('A' + nib - 10));
    }
    buf[i++] = '\r'; buf[i++] = '\n'; buf[i] = 0;
    HvlabLogWrite(buf);
}

static VOID HvlabLogU(_In_ PCSTR Prefix, _In_ ULONG Value)
{
    CHAR buf[128]; ULONG i = 0;
    while (Prefix[i] && i < 100) { buf[i] = Prefix[i]; i++; }
    CHAR d[24]; ULONG n = 0;
    if (Value == 0) d[n++] = '0';
    while (Value) { d[n++] = (CHAR)('0' + (Value % 10)); Value /= 10; }
    while (n) buf[i++] = d[--n];
    buf[i++] = '\r'; buf[i++] = '\n'; buf[i] = 0;
    HvlabLogWrite(buf);
}

// ---------------------------------------------------------------------------
// SYSTEM_PROCESS_INFORMATION (not in this WDK's km headers) -- canonical layout
// ---------------------------------------------------------------------------
#define SystemProcessInformation 5
typedef struct _SYSTEM_PROCESS_INFORMATION {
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
    ULONG_PTR UniqueProcessKey;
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
} SYSTEM_PROCESS_INFORMATION, *PSYSTEM_PROCESS_INFORMATION;

#define SYS_PI_THREADS_OFF 0x100   // x64: Threads[] begins after the fixed SYSTEM_PROCESS_INFORMATION
typedef struct _SYSTEM_THREAD_INFORMATION {
    LARGE_INTEGER KernelTime;
    LARGE_INTEGER UserTime;
    LARGE_INTEGER CreateTime;
    ULONG WaitTime;
    PVOID StartAddress;
    CLIENT_ID ClientId;
    KPRIORITY Priority;
    LONG BasePriority;
    ULONG ContextSwitches;
    ULONG ThreadState;
    KWAIT_REASON WaitReason;
} SYSTEM_THREAD_INFORMATION, *PSYSTEM_THREAD_INFORMATION;

#define HVLAB_TARGET L"RobloxPlayerBeta.exe"

static ULONG HvlabFindPidByName(VOID)
{
    NTSTATUS st;
    ULONG need = 0, size = 1 << 20;
    PVOID buf = NULL;
    PSYSTEM_PROCESS_INFORMATION p;
    ULONG found = 0;
    UNICODE_STRING want;
    RtlInitUnicodeString(&want, HVLAB_TARGET);

    for (int attempt = 0; attempt < 3 && !found; attempt++) {
        buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, HVLAB_TAG);
        if (!buf) return 0;
        st = ZwQuerySystemInformation(SystemProcessInformation, buf, size, &need);
        if (st == STATUS_INFO_LENGTH_MISMATCH) {
            ExFreePoolWithTag(buf, HVLAB_TAG);
            buf = NULL; size = need + 0x1000; continue;
        }
        if (!NT_SUCCESS(st)) { ExFreePoolWithTag(buf, HVLAB_TAG); return 0; }
        p = (PSYSTEM_PROCESS_INFORMATION)buf;
        for (;;) {
            if (p->ImageName.Buffer && p->ImageName.Length == want.Length &&
                RtlEqualUnicodeString(&p->ImageName, &want, TRUE)) {
                found = (ULONG)(ULONG_PTR)p->UniqueProcessId;
                break;
            }
            if (p->NextEntryOffset == 0) break;
            p = (PSYSTEM_PROCESS_INFORMATION)((PUCHAR)p + p->NextEntryOffset);
        }
        ExFreePoolWithTag(buf, HVLAB_TAG);
        buf = NULL;
    }
    return found;
}

// ---------------------------------------------------------------------------
// APC routines
// ---------------------------------------------------------------------------
static VOID HvlabApcKernelRoutine(PKAPC Apc, PKNORMAL_ROUTINE *NormalRoutine, PVOID *NormalContext,
                                  PVOID *SystemArgument1, PVOID *SystemArgument2)
{
    UNREFERENCED_PARAMETER(NormalRoutine);
    UNREFERENCED_PARAMETER(NormalContext);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);
    ExFreePoolWithTag(Apc, HVLAB_APC_TAG);
}

static VOID HvlabApcRundownRoutine(PKAPC Apc)
{
    ExFreePoolWithTag(Apc, HVLAB_APC_TAG);
}

static ULONG64 g_Base = 0;
static volatile LONG g_ApcRan = 0;   // not used across threads; kept for parity

// ---------------------------------------------------------------------------
// payload
// ---------------------------------------------------------------------------
static VOID HvlabRun(VOID)
{
    ULONG pid;
    PEPROCESS proc = NULL;
    NTSTATUS st;
    KAPC_STATE apc;
    PVOID base = NULL;
    SIZE_T size = 0x1000;
    UCHAR readback[32];
    ULONG64 marker = 0, value = 0, canary = 0;

    HvlabLogWrite("== hvlab_apc (D2: kernel-queued user APC) ==\r\n");

    pid = HvlabFindPidByName();
    HvlabLogHex("pid alvo           = ", pid);
    if (!pid) { HvlabLogWrite("FALHA: alvo nao encontrado\r\n"); return; }

    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    HvlabLogHex("PsLookupProcess    = ", (ULONG64)st);
    if (!NT_SUCCESS(st)) return;

    // 1) alloc RWX inside target + write stub
    KeStackAttachProcess(proc, &apc);
    size = 0x1000;
    st = ZwAllocateVirtualMemory(ZwCurrentProcess(), &base, 0, &size,
                                 MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    HvlabLogHex("ZwAllocateVirtual  = ", (ULONG64)st);
    if (NT_SUCCESS(st) && base) {
        RtlCopyMemory(base, (PVOID)g_Stub, sizeof(g_Stub));
        RtlZeroMemory((PUCHAR)base + STUB_MARKER_OFF, 16);
        *(volatile ULONG *)((PUCHAR)base + CANARY_OFF) = 0xCAFEBABE;
        g_Base = (ULONG64)base;
        RtlZeroMemory(readback, sizeof(readback));
        RtlCopyMemory(readback, base, sizeof(g_Stub));
    }
    KeUnstackDetachProcess(&apc);
    if (!NT_SUCCESS(st) || !base) { ObDereferenceObject(proc); return; }

    HvlabLogHex("base no alvo       = ", g_Base);
    {
        CHAR hex[200]; ULONG i = 0; PCSTR pre = "readback do stub   = ";
        while (pre[i]) { hex[i] = pre[i]; i++; }
        for (ULONG k = 0; k < sizeof(g_Stub) && i < 190; k++) {
            ULONG hi = readback[k] >> 4, lo = readback[k] & 0xF;
            hex[i++] = (CHAR)(hi < 10 ? '0' + hi : 'A' + hi - 10);
            hex[i++] = (CHAR)(lo < 10 ? '0' + lo : 'A' + lo - 10);
            hex[i++] = ' ';
        }
        hex[i++] = '\r'; hex[i++] = '\n'; hex[i] = 0;
        HvlabLogWrite(hex);
    }

    // 2) enumerate target threads via SystemProcessInformation(Threads[]) + PsLookupThreadByThreadId,
    //    then queue a UserMode APC into each (KmodelTask: prefer an existing, running thread).
    {
        ULONG total = 0, inserted = 0;
        ULONG need = 0, size = 1 << 22;   // 4 MB, grown on INFO_LENGTH_MISMATCH
        PVOID buf = NULL;
        PSYSTEM_PROCESS_INFORMATION p = NULL;
        UNICODE_STRING want;
        RtlInitUnicodeString(&want, HVLAB_TARGET);

        for (int attempt = 0; attempt < 4; attempt++) {
            buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, HVLAB_TAG);
            if (!buf) break;
            NTSTATUS qst = ZwQuerySystemInformation(SystemProcessInformation, buf, size, &need);
            if (qst == STATUS_INFO_LENGTH_MISMATCH) {
                ExFreePoolWithTag(buf, HVLAB_TAG); buf = NULL; size = need + 0x1000; continue;
            }
            if (!NT_SUCCESS(qst)) { ExFreePoolWithTag(buf, HVLAB_TAG); buf = NULL; break; }
            break;
        }
        if (buf) {
            p = (PSYSTEM_PROCESS_INFORMATION)buf;
            for (;;) {
                if (p->ImageName.Buffer && p->ImageName.Length == want.Length &&
                    RtlEqualUnicodeString(&p->ImageName, &want, TRUE)) break;
                if (p->NextEntryOffset == 0) { p = NULL; break; }
                p = (PSYSTEM_PROCESS_INFORMATION)((PUCHAR)p + p->NextEntryOffset);
            }
            if (p) {
                PSYSTEM_THREAD_INFORMATION sti = (PSYSTEM_THREAD_INFORMATION)((PUCHAR)p + SYS_PI_THREADS_OFF);
                ULONG nt = p->NumberOfThreads;
                HvlabLogU("owner threads (n)  = ", nt);
                for (ULONG i = 0; i < nt && i < 512; i++) {
                    HANDLE tid = sti[i].ClientId.UniqueThread;
                    if (!tid) continue;
                    PETHREAD t = NULL;
                    if (NT_SUCCESS(PsLookupThreadByThreadId(tid, &t)) && t) {
                        PKAPC kapc = (PKAPC)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(KAPC), HVLAB_APC_TAG);
                        if (kapc) {
                            KeInitializeApc(kapc, (PKTHREAD)t, OriginalApcEnvironment,
                                            HvlabApcKernelRoutine, HvlabApcRundownRoutine,
                                            (PKNORMAL_ROUTINE)g_Base, UserMode, NULL);
                            if (KeInsertQueueApc(kapc, NULL, NULL, 0)) inserted++;
                            else ExFreePoolWithTag(kapc, HVLAB_APC_TAG);
                        }
                        ObDereferenceObject(t);
                    }
                    total++;
                }
            } else {
                HvlabLogWrite("FALHA: entrada do processo ausente no buffer\r\n");
            }
            ExFreePoolWithTag(buf, HVLAB_TAG);
        }
        HvlabLogU("threads enumerados = ", total);
        HvlabLogU("APCs inseridas     = ", inserted);
    }

    // 3) let the target run and deliver the APCs
    {
        LARGE_INTEGER to; to.QuadPart = -5 * 1000 * 1000; /* 5 s */
        KeDelayExecutionThread(KernelMode, FALSE, &to);
    }

    // 4) read the marker back from inside the target
    RtlZeroMemory(readback, sizeof(readback));
    KeStackAttachProcess(proc, &apc);
    RtlCopyMemory(readback, (PUCHAR)g_Base + STUB_MARKER_OFF, 12);
    KeUnstackDetachProcess(&apc);
    RtlCopyMemory(&marker, readback, 4);
    RtlCopyMemory(&value, readback + 4, 4);
    RtlCopyMemory(&canary, readback + 8, 4);

    HvlabLogHex("marker @+0x20      = ", marker);
    HvlabLogHex("valor  @+0x24      = ", value);
    HvlabLogHex("canario @+0x28     = ", canary);
    if (marker == 0x30435648)
        HvlabLogWrite("VEREDITO: EXECUTOU DENTRO (APC de usuario entregue)\r\n");
    else if (canary == 0xCAFEBABE)
        HvlabLogWrite("VEREDITO: NAO EXECUTOU (pagina INTACTA -> APC nunca entregue)\r\n");
    else
        HvlabLogWrite("VEREDITO: NAO EXECUTOU (pagina APAGADA -> memoria invalidada)\r\n");

    ObDereferenceObject(proc);
}

NTSTATUS DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);
    HvlabLogHex("DriverObject       = ", (ULONG64)(ULONG_PTR)DriverObject);
    HvlabRun();
    HvlabLogWrite("== fim ==\r\n");
    return STATUS_SUCCESS;
}

VOID DriverUnload(_In_ PDRIVER_OBJECT DriverObject) { UNREFERENCED_PARAMETER(DriverObject); }
