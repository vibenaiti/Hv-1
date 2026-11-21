// hvlab_apc2.c -- D2 diagnostic: same user-mode-APC-from-kernel primitive, but instrumented.
//   * per-thread KTHREAD probes: State@0x184, WaitMode@0x187, Alertable bit (MiscFlags@0x74 b4),
//     ApcState.UserApcPending@0xC2  -- before insert and again after the wait.
//   * CONTROL: run the identical primitive against a plain live GUI app to prove the primitive.
// Log: C:\hv\lab\hvlab_apc2.log

#include <ntifs.h>
#include <ntimage.h>

NTSYSAPI NTSTATUS NTAPI ZwQuerySystemInformation(ULONG Class, PVOID Buffer, ULONG Length, PULONG ReturnLength);
NTKERNELAPI NTSTATUS PsLookupThreadByThreadId(HANDLE ThreadId, PETHREAD *Thread);

typedef enum _KAPC_ENVIRONMENT {
    OriginalApcEnvironment, AttachedApcEnvironment, CurrentApcEnvironment, InsertApcEnvironment
} KAPC_ENVIRONMENT;
typedef VOID (*PKNORMAL_ROUTINE)(PVOID, PVOID, PVOID);
typedef VOID (*PKKERNEL_ROUTINE)(PKAPC, PKNORMAL_ROUTINE *, PVOID *, PVOID *, PVOID *);
typedef VOID (*PKRUNDOWN_ROUTINE)(PKAPC);
NTKERNELAPI VOID KeInitializeApc(PKAPC, PKTHREAD, KAPC_ENVIRONMENT, PKKERNEL_ROUTINE,
                                 PKRUNDOWN_ROUTINE, PKNORMAL_ROUTINE, KPROCESSOR_MODE, PVOID);
NTKERNELAPI BOOLEAN KeInsertQueueApc(PKAPC, PVOID, PVOID, KPRIORITY);

#define HVLAB_TAG      'EALH'
#define HVLAB_APC_TAG  'cpAH'
#define HVLAB_LOG      L"\\??\\C:\\hv\\lab\\hvlab_apc2.log"

#define KSTATE_OFF 0x184
#define KWAITMODE  0x187
#define KMISC      0x74
#define KUSRPEND   0xC2

static const UCHAR g_Stub[] = {
    0xC7, 0x05, 0x16, 0x00, 0x00, 0x00, 0x48, 0x56, 0x43, 0x30,
    0xB8, 0x34, 0x12, 0x00, 0x00,
    0x89, 0x05, 0x0F, 0x00, 0x00, 0x00,
    0xC3
};

#define MAXT 512
static ULONG g_tids[MAXT];

// ---- log ----
static VOID Lg(PCSTR t)
{
    UNICODE_STRING p; OBJECT_ATTRIBUTES oa; IO_STATUS_BLOCK io; HANDLE h = NULL; SIZE_T n = 0;
    while (t[n]) n++;
    RtlInitUnicodeString(&p, HVLAB_LOG);
    InitializeObjectAttributes(&oa, &p, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateFile(&h, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &io, NULL,
                                 FILE_ATTRIBUTE_NORMAL, 0, FILE_OPEN_IF, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0))) return;
    ZwWriteFile(h, NULL, NULL, NULL, &io, (PVOID)t, (ULONG)n, NULL, NULL);
    ZwClose(h);
}
static VOID Lgh(PCSTR pre, ULONG64 v)
{
    CHAR b[128]; ULONG i = 0;
    while (pre[i] && i < 100) { b[i] = pre[i]; i++; }
    b[i++] = '0'; b[i++] = 'x';
    for (INT s = 60; s >= 0; s -= 4) { ULONG x = (ULONG)((v >> s) & 0xF); b[i++] = (CHAR)(x < 10 ? '0' + x : 'A' + x - 10); }
    b[i++] = '\r'; b[i++] = '\n'; b[i] = 0; Lg(b);
}
static VOID Lgu(PCSTR pre, ULONG v)
{
    CHAR b[128]; ULONG i = 0;
    while (pre[i] && i < 100) { b[i] = pre[i]; i++; }
    CHAR d[16]; ULONG n = 0; if (!v) d[n++] = '0';
    while (v) { d[n++] = (CHAR)('0' + v % 10); v /= 10; }
    while (n) b[i++] = d[--n];
    b[i++] = '\r'; b[i++] = '\n'; b[i] = 0; Lg(b);
}

// ---- structures ----
#define SystemProcessInformation 5
typedef struct _SYSTEM_PROCESS_INFORMATION {
    ULONG NextEntryOffset; ULONG NumberOfThreads; LARGE_INTEGER WorkingSetPrivateSize;
    ULONG HardFaultCount; ULONG NumberOfThreadsHighWatermark; ULONGLONG CycleTime;
    LARGE_INTEGER CreateTime, UserTime, KernelTime; UNICODE_STRING ImageName; KPRIORITY BasePriority;
    HANDLE UniqueProcessId, InheritedFromUniqueProcessId; ULONG HandleCount, SessionId;
    ULONG_PTR UniqueProcessKey; SIZE_T PeakVirtualSize, VirtualSize; ULONG PageFaultCount;
    SIZE_T PeakWorkingSetSize, WorkingSetSize, QuotaPeakPagedPoolUsage, QuotaPagedPoolUsage,
           QuotaPeakNonPagedPoolUsage, QuotaNonPagedPoolUsage, PagefileUsage, PeakPagefileUsage, PrivatePageCount;
    LARGE_INTEGER ReadOperationCount, WriteOperationCount, OtherOperationCount, ReadTransferCount, WriteTransferCount, OtherTransferCount;
} SYSTEM_PROCESS_INFORMATION, *PSYSTEM_PROCESS_INFORMATION;
#define SYS_PI_THREADS_OFF 0x100
typedef struct _SYSTEM_THREAD_INFORMATION {
    LARGE_INTEGER KernelTime, UserTime, CreateTime; ULONG WaitTime; PVOID StartAddress;
    CLIENT_ID ClientId; KPRIORITY Priority; LONG BasePriority; ULONG ContextSwitches, ThreadState;
    KWAIT_REASON WaitReason;
} SYSTEM_THREAD_INFORMATION, *PSYSTEM_THREAD_INFORMATION;

static ULONG FindPid(PCWSTR name)
{
    UNICODE_STRING want; RtlInitUnicodeString(&want, name);
    ULONG need = 0, size = 1 << 22; PVOID buf = NULL; ULONG found = 0;
    for (int a = 0; a < 4 && !found; a++) {
        buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, HVLAB_TAG);
        if (!buf) return 0;
        NTSTATUS st = ZwQuerySystemInformation(SystemProcessInformation, buf, size, &need);
        if (st == STATUS_INFO_LENGTH_MISMATCH) { ExFreePoolWithTag(buf, HVLAB_TAG); buf = NULL; size = need + 0x1000; continue; }
        if (!NT_SUCCESS(st)) { ExFreePoolWithTag(buf, HVLAB_TAG); return 0; }
        PSYSTEM_PROCESS_INFORMATION p = (PSYSTEM_PROCESS_INFORMATION)buf;
        for (;;) {
            if (p->ImageName.Buffer && p->ImageName.Length == want.Length &&
                RtlEqualUnicodeString(&p->ImageName, &want, TRUE)) { found = (ULONG)(ULONG_PTR)p->UniqueProcessId; break; }
            if (!p->NextEntryOffset) break;
            p = (PSYSTEM_PROCESS_INFORMATION)((PUCHAR)p + p->NextEntryOffset);
        }
        ExFreePoolWithTag(buf, HVLAB_TAG); buf = NULL;
    }
    return found;
}

// collect thread TIDs of the process into g_tids; returns count
static ULONG CollectTids(PCWSTR name)
{
    UNICODE_STRING want; RtlInitUnicodeString(&want, name);
    ULONG need = 0, size = 1 << 22; PVOID buf = NULL; ULONG n = 0;
    for (int a = 0; a < 4; a++) {
        buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, HVLAB_TAG);
        if (!buf) return 0;
        NTSTATUS st = ZwQuerySystemInformation(SystemProcessInformation, buf, size, &need);
        if (st == STATUS_INFO_LENGTH_MISMATCH) { ExFreePoolWithTag(buf, HVLAB_TAG); buf = NULL; size = need + 0x1000; continue; }
        if (!NT_SUCCESS(st)) { ExFreePoolWithTag(buf, HVLAB_TAG); return 0; }
        break;
    }
    if (!buf) return 0;
    PSYSTEM_PROCESS_INFORMATION p = (PSYSTEM_PROCESS_INFORMATION)buf;
    for (;;) {
        if (p->ImageName.Buffer && p->ImageName.Length == want.Length && RtlEqualUnicodeString(&p->ImageName, &want, TRUE)) {
            PSYSTEM_THREAD_INFORMATION t = (PSYSTEM_THREAD_INFORMATION)((PUCHAR)p + SYS_PI_THREADS_OFF);
            ULONG nt = p->NumberOfThreads; if (nt > MAXT) nt = MAXT;
            for (ULONG i = 0; i < nt; i++) { HANDLE h = t[i].ClientId.UniqueThread; if (h) g_tids[n++] = (ULONG)(ULONG_PTR)h; }
            break;
        }
        if (!p->NextEntryOffset) break;
        p = (PSYSTEM_PROCESS_INFORMATION)((PUCHAR)p + p->NextEntryOffset);
    }
    ExFreePoolWithTag(buf, HVLAB_TAG);
    return n;
}

static VOID ApcKernel(PKAPC Apc, PKNORMAL_ROUTINE *Nr, PVOID *Nc, PVOID *A1, PVOID *A2)
{ UNREFERENCED_PARAMETER(Nr); UNREFERENCED_PARAMETER(Nc); UNREFERENCED_PARAMETER(A1); UNREFERENCED_PARAMETER(A2); ExFreePoolWithTag(Apc, HVLAB_APC_TAG); }
static VOID ApcRundown(PKAPC Apc) { ExFreePoolWithTag(Apc, HVLAB_APC_TAG); }

// probe the target's threads: count by State, alertable, userapcpending
static VOID ProbeThreads(ULONG n, PCSTR tag, PULONG pAlert, PULONG pPend, PULONG pWait)
{
    ULONG stc[8] = {0}, alert = 0, pend = 0, waiting = 0;
    for (ULONG i = 0; i < n; i++) {
        PETHREAD t = NULL;
        if (!NT_SUCCESS(PsLookupThreadByThreadId((HANDLE)(ULONG_PTR)g_tids[i], &t)) || !t) continue;
        PUCHAR b = (PUCHAR)t;
        UCHAR s = b[KSTATE_OFF]; if (s < 8) stc[s]++;
        if (s == 5) waiting++;
        if ((b[KMISC] >> 4) & 1) alert++;
        if (b[KUSRPEND] & 0x01) pend++;
        ObDereferenceObject(t);
    }
    Lg(tag);
    Lgu("  state Ready(1)     = ", stc[1]);
    Lgu("  state Running(2)   = ", stc[2]);
    Lgu("  state Waiting(5)   = ", stc[5]);
    Lgu("  state other        = ", stc[0] + stc[3] + stc[4] + stc[6] + stc[7]);
    Lgu("  Alertable          = ", alert);
    Lgu("  UserApcPending     = ", pend);
    if (pAlert) *pAlert = alert; if (pPend) *pPend = pend; if (pWait) *pWait = waiting;
}

static VOID RunTarget(PCWSTR name)
{
    ULONG64 base = 0; PEPROCESS proc = NULL; KAPC_STATE apc; NTSTATUS st; SIZE_T size = 0x1000;
    UCHAR rb[32]; ULONG64 marker = 0, value = 0, canary = 0;

    Lg("----------------------------\r\n");
    {
        CHAR nm[64]; ULONG j = 0;
        PCSTR pre = "TEST: ";
        while (pre[j]) { nm[j] = pre[j]; j++; }
        for (ULONG i = 0; name[i] && j < 60; i++) nm[j++] = (CHAR)(name[i] < 128 ? name[i] : '?');
        nm[j++] = '\r'; nm[j++] = '\n'; nm[j] = 0;
        Lg(nm);
    }

    ULONG pid = FindPid(name);
    Lgh("pid                = ", pid);
    if (!pid) { Lg("FALHA: processo ausente\r\n"); return; }

    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    Lgh("PsLookupProcess    = ", (ULONG64)st);
    if (!NT_SUCCESS(st)) return;

    KeStackAttachProcess(proc, &apc);
    size = 0x1000;
    st = ZwAllocateVirtualMemory(ZwCurrentProcess(), (PVOID *)&base, 0, &size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    Lgh("ZwAllocateVirtual  = ", (ULONG64)st);
    if (NT_SUCCESS(st) && base) {
        RtlCopyMemory((PVOID)base, (PVOID)g_Stub, sizeof(g_Stub));
        RtlZeroMemory((PUCHAR)base + 0x20, 16);
        *(volatile ULONG *)((PUCHAR)base + 0x28) = 0xCAFEBABE;
    }
    KeUnstackDetachProcess(&apc);
    if (!NT_SUCCESS(st) || !base) { ObDereferenceObject(proc); return; }
    Lgh("base               = ", base);

    ULONG n = CollectTids(name);
    Lgu("threads            = ", n);

    ULONG a0 = 0, p0 = 0;
    ProbeThreads(n, "BEFORE insert:", &a0, &p0, NULL);

    ULONG ins = 0;
    for (ULONG i = 0; i < n; i++) {
        PETHREAD t = NULL;
        if (!NT_SUCCESS(PsLookupThreadByThreadId((HANDLE)(ULONG_PTR)g_tids[i], &t)) || !t) continue;
        PKAPC k = (PKAPC)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(KAPC), HVLAB_APC_TAG);
        if (k) {
            KeInitializeApc(k, (PKTHREAD)t, OriginalApcEnvironment, ApcKernel, ApcRundown, (PKNORMAL_ROUTINE)base, UserMode, NULL);
            if (KeInsertQueueApc(k, NULL, NULL, 0)) ins++; else ExFreePoolWithTag(k, HVLAB_APC_TAG);
        }
        ObDereferenceObject(t);
    }
    Lgu("inserted           = ", ins);

    ULONG a1 = 0, p1 = 0;
    ProbeThreads(n, "AFTER insert:", &a1, &p1, NULL);

    { LARGE_INTEGER to; to.QuadPart = -10 * 1000 * 1000; KeDelayExecutionThread(KernelMode, FALSE, &to); }

    ULONG a2 = 0, p2 = 0;
    ProbeThreads(n, "AFTER 10s:", &a2, &p2, NULL);

    RtlZeroMemory(rb, sizeof(rb));
    KeStackAttachProcess(proc, &apc);
    RtlCopyMemory(rb, (PUCHAR)base + 0x20, 12);
    KeUnstackDetachProcess(&apc);
    RtlCopyMemory(&marker, rb, 4); RtlCopyMemory(&value, rb + 4, 4); RtlCopyMemory(&canary, rb + 8, 4);
    Lgh("marker             = ", marker);
    Lgh("valor              = ", value);
    Lgh("canario            = ", canary);
    Lg(marker == 0x30435648 ? "RESULT: EXECUTOU\r\n" : "RESULT: NAO EXECUTOU\r\n");
    ObDereferenceObject(proc);
}

NTSTATUS DriverEntry(_In_ PDRIVER_OBJECT o, _In_ PUNICODE_STRING r)
{
    UNREFERENCED_PARAMETER(o); UNREFERENCED_PARAMETER(r);
    Lg("== hvlab_apc2 (diagnostic) ==\r\n");
    RunTarget(L"RobloxPlayerBeta.exe");   // the deliverable target
    RunTarget(L"RobloxStudioBeta.exe");   // control: plain live GUI app (unchained)
    RunTarget(L"notepad.exe");            // control: spawn-starved; may be absent
    Lg("== fim ==\r\n");
    return STATUS_SUCCESS;
}
VOID DriverUnload(_In_ PDRIVER_OBJECT o) { UNREFERENCED_PARAMETER(o); }
