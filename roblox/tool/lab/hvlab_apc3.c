// hvlab_apc3.c -- D2 final: same user-mode-APC-from-kernel primitive, paired with a companion
//   NORMAL KERNEL APC to each target thread. Kernel APC runs in kernel (APC_LEVEL) in the target
//   thread's context and bumps a counter. This localizes WHERE the block is:
//     kernelAPCs>0 & marker==0  -> the thread processes KeInsertQueueApc work, but the USER-mode
//                                  delivery/routine invocation is blocked (in-process interference).
//     kernelAPCs==0 & marker==0 -> the threads never process APCs at all.
// Log: C:\hv\lab\hvlab_apc3.log

#include <ntifs.h>
#include <ntimage.h>

NTSYSAPI NTSTATUS NTAPI ZwQuerySystemInformation(ULONG Class, PVOID Buffer, ULONG Length, PULONG ReturnLength);
NTKERNELAPI NTSTATUS PsLookupThreadByThreadId(HANDLE ThreadId, PETHREAD *Thread);

typedef enum _KAPC_ENVIRONMENT { OriginalApcEnvironment, AttachedApcEnvironment, CurrentApcEnvironment, InsertApcEnvironment } KAPC_ENVIRONMENT;
typedef VOID (*PKNORMAL_ROUTINE)(PVOID, PVOID, PVOID);
typedef VOID (*PKKERNEL_ROUTINE)(PKAPC, PKNORMAL_ROUTINE *, PVOID *, PVOID *, PVOID *);
typedef VOID (*PKRUNDOWN_ROUTINE)(PKAPC);
NTKERNELAPI VOID KeInitializeApc(PKAPC, PKTHREAD, KAPC_ENVIRONMENT, PKKERNEL_ROUTINE, PKRUNDOWN_ROUTINE, PKNORMAL_ROUTINE, KPROCESSOR_MODE, PVOID);
NTKERNELAPI BOOLEAN KeInsertQueueApc(PKAPC, PVOID, PVOID, KPRIORITY);

#define HVLAB_TAG 'EALH'
#define HVLAB_APC_TAG 'cpAH'
#define HVLAB_LOG L"\\??\\C:\\hv\\lab\\hvlab_apc3.log"
#define KSTATE_OFF 0x184
#define KWAITMODE  0x187
#define MAXT 512
static ULONG g_tids[MAXT];
static volatile LONG g_kapcRuns = 0;

static const UCHAR g_Stub[] = {
    0xC7, 0x05, 0x16, 0x00, 0x00, 0x00, 0x48, 0x56, 0x43, 0x30,
    0xB8, 0x34, 0x12, 0x00, 0x00,
    0x89, 0x05, 0x0F, 0x00, 0x00, 0x00,
    0xC3
};

static VOID Lg(PCSTR t)
{
    UNICODE_STRING p; OBJECT_ATTRIBUTES oa; IO_STATUS_BLOCK io; HANDLE h = NULL; SIZE_T n = 0;
    while (t[n]) n++;
    RtlInitUnicodeString(&p, HVLAB_LOG);
    InitializeObjectAttributes(&oa, &p, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateFile(&h, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &io, NULL, FILE_ATTRIBUTE_NORMAL, 0, FILE_OPEN_IF, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0))) return;
    ZwWriteFile(h, NULL, NULL, NULL, &io, (PVOID)t, (ULONG)n, NULL, NULL); ZwClose(h);
}
static VOID Lgh(PCSTR pre, ULONG64 v)
{
    CHAR b[128]; ULONG i = 0; while (pre[i] && i < 96) { b[i] = pre[i]; i++; }
    b[i++] = '0'; b[i++] = 'x';
    for (INT s = 60; s >= 0; s -= 4) { ULONG x = (ULONG)((v >> s) & 0xF); b[i++] = (CHAR)(x < 10 ? '0' + x : 'A' + x - 10); }
    b[i++] = '\r'; b[i++] = '\n'; b[i] = 0; Lg(b);
}
static VOID Lgu(PCSTR pre, ULONG v)
{
    CHAR b[128]; ULONG i = 0; while (pre[i] && i < 100) { b[i] = pre[i]; i++; }
    CHAR d[16]; ULONG n = 0; if (!v) d[n++] = '0'; while (v) { d[n++] = (CHAR)('0' + v % 10); v /= 10; }
    while (n) b[i++] = d[--n]; b[i++] = '\r'; b[i++] = '\n'; b[i] = 0; Lg(b);
}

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
    CLIENT_ID ClientId; KPRIORITY Priority; LONG BasePriority; ULONG ContextSwitches, ThreadState; KWAIT_REASON WaitReason;
} SYSTEM_THREAD_INFORMATION, *PSYSTEM_THREAD_INFORMATION;

static ULONG FindPid(PCWSTR name)
{
    UNICODE_STRING want; RtlInitUnicodeString(&want, name);
    ULONG need = 0, size = 1 << 22; PVOID buf = NULL; ULONG found = 0;
    for (int a = 0; a < 4 && !found; a++) {
        buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, HVLAB_TAG); if (!buf) return 0;
        NTSTATUS st = ZwQuerySystemInformation(SystemProcessInformation, buf, size, &need);
        if (st == STATUS_INFO_LENGTH_MISMATCH) { ExFreePoolWithTag(buf, HVLAB_TAG); buf = NULL; size = need + 0x1000; continue; }
        if (!NT_SUCCESS(st)) { ExFreePoolWithTag(buf, HVLAB_TAG); return 0; }
        PSYSTEM_PROCESS_INFORMATION p = (PSYSTEM_PROCESS_INFORMATION)buf;
        for (;;) {
            if (p->ImageName.Buffer && p->ImageName.Length == want.Length && RtlEqualUnicodeString(&p->ImageName, &want, TRUE)) { found = (ULONG)(ULONG_PTR)p->UniqueProcessId; break; }
            if (!p->NextEntryOffset) break; p = (PSYSTEM_PROCESS_INFORMATION)((PUCHAR)p + p->NextEntryOffset);
        }
        ExFreePoolWithTag(buf, HVLAB_TAG); buf = NULL;
    }
    return found;
}
static ULONG CollectTids(PCWSTR name)
{
    UNICODE_STRING want; RtlInitUnicodeString(&want, name);
    ULONG need = 0, size = 1 << 22; PVOID buf = NULL; ULONG n = 0;
    for (int a = 0; a < 4; a++) {
        buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, HVLAB_TAG); if (!buf) return 0;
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
        if (!p->NextEntryOffset) break; p = (PSYSTEM_PROCESS_INFORMATION)((PUCHAR)p + p->NextEntryOffset);
    }
    ExFreePoolWithTag(buf, HVLAB_TAG); return n;
}

static VOID UserKernelRoutine(PKAPC Apc, PKNORMAL_ROUTINE *Nr, PVOID *Nc, PVOID *A1, PVOID *A2)
{ UNREFERENCED_PARAMETER(Nr); UNREFERENCED_PARAMETER(Nc); UNREFERENCED_PARAMETER(A1); UNREFERENCED_PARAMETER(A2); ExFreePoolWithTag(Apc, HVLAB_APC_TAG); }
static VOID KapcKernelRoutine(PKAPC Apc, PKNORMAL_ROUTINE *Nr, PVOID *Nc, PVOID *A1, PVOID *A2)
{ UNREFERENCED_PARAMETER(Nr); UNREFERENCED_PARAMETER(Nc); UNREFERENCED_PARAMETER(A1); UNREFERENCED_PARAMETER(A2); InterlockedIncrement(&g_kapcRuns); ExFreePoolWithTag(Apc, HVLAB_APC_TAG); }
static VOID ApcRundown(PKAPC Apc) { ExFreePoolWithTag(Apc, HVLAB_APC_TAG); }

NTSTATUS DriverEntry(_In_ PDRIVER_OBJECT o, _In_ PUNICODE_STRING r)
{
    UNREFERENCED_PARAMETER(o); UNREFERENCED_PARAMETER(r);
    Lg("== hvlab_apc3 (user APC + kernel APC companion) ==\r\n");

    ULONG64 base = 0; PEPROCESS proc = NULL; KAPC_STATE apc; NTSTATUS st; SIZE_T size = 0x1000;

    ULONG pid = FindPid(L"RobloxPlayerBeta.exe");
    Lgh("pid                = ", pid);
    if (!pid) { Lg("FALHA: alvo ausente\r\n"); return STATUS_SUCCESS; }
    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    Lgh("PsLookupProcess    = ", (ULONG64)st);
    if (!NT_SUCCESS(st)) return STATUS_SUCCESS;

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
    if (!NT_SUCCESS(st) || !base) { ObDereferenceObject(proc); return STATUS_SUCCESS; }
    Lgh("base               = ", base);

    ULONG n = CollectTids(L"RobloxPlayerBeta.exe");
    Lgu("threads            = ", n);

    ULONG insU = 0, insK = 0;
    for (ULONG i = 0; i < n; i++) {
        PETHREAD t = NULL;
        if (!NT_SUCCESS(PsLookupThreadByThreadId((HANDLE)(ULONG_PTR)g_tids[i], &t)) || !t) continue;
        PKAPC ku = (PKAPC)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(KAPC), HVLAB_APC_TAG);
        if (ku) {
            KeInitializeApc(ku, (PKTHREAD)t, OriginalApcEnvironment, UserKernelRoutine, ApcRundown, (PKNORMAL_ROUTINE)base, UserMode, NULL);
            if (KeInsertQueueApc(ku, NULL, NULL, 0)) insU++; else ExFreePoolWithTag(ku, HVLAB_APC_TAG);
        }
        PKAPC kk = (PKAPC)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(KAPC), HVLAB_APC_TAG);
        if (kk) {
            KeInitializeApc(kk, (PKTHREAD)t, OriginalApcEnvironment, KapcKernelRoutine, ApcRundown, NULL, KernelMode, NULL);
            if (KeInsertQueueApc(kk, NULL, NULL, 0)) insK++; else ExFreePoolWithTag(kk, HVLAB_APC_TAG);
        }
        ObDereferenceObject(t);
    }
    Lgu("user APCs inserted = ", insU);
    Lgu("kern APCs inserted = ", insK);

    { LARGE_INTEGER to; to.QuadPart = -20 * 1000 * 1000; KeDelayExecutionThread(KernelMode, FALSE, &to); }

    Lgu("kernel APCs RAN    = ", (ULONG)g_kapcRuns);

    UCHAR rb[16]; ULONG64 marker = 0, value = 0, canary = 0;
    RtlZeroMemory(rb, sizeof(rb));
    KeStackAttachProcess(proc, &apc);
    RtlCopyMemory(rb, (PUCHAR)base + 0x20, 12);
    KeUnstackDetachProcess(&apc);
    RtlCopyMemory(&marker, rb, 4); RtlCopyMemory(&value, rb + 4, 4); RtlCopyMemory(&canary, rb + 8, 4);
    Lgh("marker             = ", marker);
    Lgh("valor              = ", value);
    Lgh("canario            = ", canary);
    Lg(marker == 0x30435648 ? "RESULT: EXECUTOU\r\n" : "RESULT: NAO EXECUTOU\r\n");
    Lg("== fim ==\r\n");
    ObDereferenceObject(proc);
    return STATUS_SUCCESS;
}
VOID DriverUnload(_In_ PDRIVER_OBJECT o) { UNREFERENCED_PARAMETER(o); }
