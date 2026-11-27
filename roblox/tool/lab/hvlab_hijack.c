// hvlab_hijack.c -- primitive: THREAD CONTEXT HIJACK via KTRAP_FRAME (no APC, no new thread).
//   For each thread of the target: KeSuspendThread -> locate its KTRAP_FRAME (KTHREAD->TrapFrame@0x90,
//   else scan the kernel stack [StackLimit..StackBase] top-down for a user-mode frame:
//   Rip<user, SegCs==0x33, EFlags sane, Rsp<user, SegSs==0x2B]) -> save original Rip into OUR RWX page
//   (per-thread slot) -> rewrite the frame Rip to our stub -> KeResumeThread. On IRETQ the thread runs
//   OUR stub in user mode, which writes the marker (0x30435648) + value (0x1234) and JMPs back to the
//   saved original Rip (thread is NOT lost).
//
// Stub (30 B, per-thread slot at base+i*0x40):
//   C7 05 16 00 00 00 48 56 43 30  mov dword [rip+0x16], 0x30435648   ; -> slot+0x20
//   B8 34 12 00 00                 mov eax, 0x1234
//   89 05 0F 00 00 00              mov [rip+0xF], eax                 ; -> slot+0x24
//   48 8B 05 14 00 00 00           mov rax, [rip+0x14]                ; <- saved orig Rip at slot+0x30
//   FF E0                          jmp rax
//
// Control runs FIRST (RobloxStudioBeta.exe), then the target (RobloxPlayerBeta.exe).
// Log: C:\\hv\\lab\\hvlab_hijack.log

#include <ntifs.h>
#include <ntimage.h>

NTSYSAPI NTSTATUS NTAPI ZwQuerySystemInformation(ULONG Class, PVOID Buffer, ULONG Length, PULONG ReturnLength);
NTKERNELAPI PVOID   PsGetProcessSectionBaseAddress(PEPROCESS Process);

// NOTE (measured): KeSuspendThread/KeResumeThread are NOT exported by ntoskrnl on this build
// (19045.7184) -- verified via dumpbin -exports, name + import lib both absent. The exported kernel
// suspend/resume primitive here is the process-level PsSuspendProcess/PsResumeProcess, which
// suspend/resume every thread of the process through the same underlying (KeSuspendThread) mechanism.
typedef NTSTATUS (*PFN_PsSuspendProcess)(PEPROCESS);
typedef NTSTATUS (*PFN_PsResumeProcess)(PEPROCESS);
static PFN_PsSuspendProcess g_pSuspendProcess = NULL;
static PFN_PsResumeProcess  g_pResumeProcess  = NULL;

#define HVLAB_TAG  'EALH'
#define HVLAB_LOG  L"\\??\\C:\\hv\\lab\\hvlab_hijack.log"

#define MAXT 512
#define SLOT 0x40
#define STUB_MARKER_OFF 0x20
#define STUB_VALUE_OFF  0x24
#define STUB_CANARY_OFF 0x28
#define STUB_SAVE_OFF   0x30
#define STUB_LEN        30
#define ALLOC_SIZE      0x10000

// KTHREAD offsets (Win10 x64)
#define KT_STACKLIMIT  0x30
#define KT_STACKBASE   0x38
#define KT_KERNELSTK   0x88
#define KT_TRAPFRAME   0x90
// KTRAP_FRAME offsets (x64)
#define TF_RIP    0x168
#define TF_SEGCS  0x170
#define TF_EFLAGS 0x178
#define TF_RSP    0x180
#define TF_SEGSS  0x188
#define TF_SIZE   0x190

static const UCHAR g_Stub[STUB_LEN] = {
    0xC7, 0x05, 0x16, 0x00, 0x00, 0x00, 0x48, 0x56, 0x43, 0x30,   // mov dword [rip+0x16], 0x30435648
    0xB8, 0x34, 0x12, 0x00, 0x00,                                 // mov eax, 0x1234
    0x89, 0x05, 0x0F, 0x00, 0x00, 0x00,                           // mov [rip+0xF], eax
    0x48, 0x8B, 0x05, 0x14, 0x00, 0x00, 0x00,                     // mov rax, [rip+0x14]
    0xFF, 0xE0                                                    // jmp rax
};

static ULONG g_tids[MAXT];

// ----------------------------- log -----------------------------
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
    CHAR b[160]; ULONG i = 0;
    while (pre[i] && i < 120) { b[i] = pre[i]; i++; }
    b[i++] = '0'; b[i++] = 'x';
    for (INT s = 60; s >= 0; s -= 4) { ULONG x = (ULONG)((v >> s) & 0xF); b[i++] = (CHAR)(x < 10 ? '0' + x : 'A' + x - 10); }
    b[i++] = '\r'; b[i++] = '\n'; b[i] = 0; Lg(b);
}
static VOID Lgu(PCSTR pre, ULONG v)
{
    CHAR b[160]; ULONG i = 0;
    while (pre[i] && i < 120) { b[i] = pre[i]; i++; }
    CHAR d[16]; ULONG n = 0; if (!v) d[n++] = '0';
    while (v) { d[n++] = (CHAR)('0' + v % 10); v /= 10; }
    while (n) b[i++] = d[--n];
    b[i++] = '\r'; b[i++] = '\n'; b[i] = 0; Lg(b);
}

// --------------------- structures (SystemProcessInformation) ---------------------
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

#define ISKERN(addr)  ((ULONG64)(addr) >= 0xFFFF800000000000ULL)
#define ISUSER(addr)  ((ULONG64)(addr) != 0 && (ULONG64)(addr) < 0x800000000000ULL)

// locate the user-mode KTRAP_FRAME of a suspended thread; returns frame base, fills origRip and how.
static ULONG64 FindTrapFrame(PKTHREAD kt, PULONG64 pOrigRip, PULONG pHow)
{
    PUCHAR b = (PUCHAR)kt;

    // 1) documented pointer
    ULONG64 tf = *(volatile ULONG64 *)(b + KT_TRAPFRAME);
    if (ISKERN(tf)) {
        ULONG64 segcs = *(volatile ULONG64 *)((PUCHAR)tf + TF_SEGCS);
        ULONG64 rip = *(volatile ULONG64 *)((PUCHAR)tf + TF_RIP);
        if ((segcs & 0xFFFF) == 0x33 && ISUSER(rip)) { *pOrigRip = rip; *pHow = 1; return tf; }
    }

    // 2) scan the kernel stack top-down
    ULONG64 stackBase = *(volatile ULONG64 *)(b + KT_STACKBASE);
    ULONG64 stackLimit = *(volatile ULONG64 *)(b + KT_STACKLIMIT);
    if (!ISKERN(stackBase) || !ISKERN(stackLimit) || stackBase <= stackLimit + 0x3000) return 0;

    ULONG64 hi = (stackBase - 0x100) & ~(ULONG64)7;
    ULONG64 lo = stackLimit + 0x2000;
    for (ULONG64 c = hi; c > lo; c -= 8) {
        if (*(volatile ULONG64 *)c != 0x33) continue;
        ULONG64 rip = *(volatile ULONG64 *)(c - 8);
        ULONG64 eflags = *(volatile ULONG64 *)(c + 8);
        ULONG64 rsp = *(volatile ULONG64 *)(c + 0x10);
        ULONG64 segss = *(volatile ULONG64 *)(c + 0x18);
        if (!ISUSER(rip)) continue;
        if (!ISUSER(rsp)) continue;
        if ((eflags & 0x2) == 0 || eflags > 0x100000000ULL) continue;
        if ((segss & 0xFFFF) != 0x2B) continue;
        *pOrigRip = rip; *pHow = 2;
        return c - TF_SEGCS;   // frame base
    }
    return 0;
}

// ---------------- CDC copy in/out of target VA (attach-based) ----------------
static VOID Twr(PEPROCESS proc, PVOID va, const VOID *src, SIZE_T len)
{
    KAPC_STATE apc; KeStackAttachProcess(proc, &apc); RtlCopyMemory(va, src, len); KeUnstackDetachProcess(&apc);
}
static VOID Trd(PEPROCESS proc, PVOID dst, PVOID va, SIZE_T len)
{
    KAPC_STATE apc; KeStackAttachProcess(proc, &apc); RtlCopyMemory(dst, va, len); KeUnstackDetachProcess(&apc);
}

static VOID HvlabHijack(PCWSTR name)
{
    Lg("--------------------------------------------------\r\n");
    {
        CHAR nm[80]; ULONG j = 0; PCSTR pre = "PROC: ";
        while (pre[j]) { nm[j] = pre[j]; j++; }
        for (ULONG i = 0; name[i] && j < 70; i++) nm[j++] = (CHAR)(name[i] < 128 ? name[i] : '?');
        nm[j++] = '\r'; nm[j++] = '\n'; nm[j] = 0; Lg(nm);
    }

    ULONG pid = FindPid(name);
    Lgh("pid                = ", pid);
    if (!pid) { Lg("FALHA: processo ausente\r\n"); return; }

    PEPROCESS proc = NULL;
    NTSTATUS st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    Lgh("PsLookupProcess    = ", (ULONG64)st);
    if (!NT_SUCCESS(st) || !proc) return;

    PVOID imgBase = PsGetProcessSectionBaseAddress(proc);
    ULONG imgSize = 0;
    if (imgBase) {
        ULONG lfanew = 0;
        Trd(proc, &lfanew, (PUCHAR)imgBase + 0x3C, 4);
        ULONG64 nt = (ULONG64)imgBase + lfanew;
        if (lfanew && lfanew < 0x1000) Trd(proc, &imgSize, (PVOID)(nt + 0x50), 4);
    }
    Lgh("img base           = ", (ULONG64)imgBase);
    Lgh("img size           = ", imgSize);

    // allocate RWX inside target
    KAPC_STATE apc; PVOID base = NULL; SIZE_T size = ALLOC_SIZE;
    KeStackAttachProcess(proc, &apc);
    st = ZwAllocateVirtualMemory(ZwCurrentProcess(), &base, 0, &size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (NT_SUCCESS(st) && base) {
        for (ULONG i = 0; i < MAXT; i++) {
            PUCHAR s = (PUCHAR)base + (SIZE_T)i * SLOT;
            RtlCopyMemory(s, (PVOID)g_Stub, STUB_LEN);
            RtlZeroMemory(s + STUB_MARKER_OFF, 0x10);
            *(volatile ULONG *)(s + STUB_CANARY_OFF) = 0xCAFEBABE;
        }
    }
    KeUnstackDetachProcess(&apc);
    Lgh("ZwAllocateVirtual  = ", (ULONG64)st);
    if (!NT_SUCCESS(st) || !base) { ObDereferenceObject(proc); return; }
    Lgh("base no alvo       = ", (ULONG64)base);

    ULONG n = CollectTids(name);
    Lgu("threads            = ", n);

    NTSTATUS sp = g_pSuspendProcess(proc);
    Lgh("PsSuspendProcess   = ", (ULONG64)sp);

    ULONG hijacked = 0, noframe = 0, how1 = 0, how2 = 0;
    for (ULONG i = 0; i < n; i++) {
        PETHREAD t = NULL;
        if (!NT_SUCCESS(PsLookupThreadByThreadId((HANDLE)(ULONG_PTR)g_tids[i], &t)) || !t) continue;
        PKTHREAD kt = (PKTHREAD)t;
        ULONG64 origRip = 0; ULONG how = 0;
        ULONG64 frame = FindTrapFrame(kt, &origRip, &how);
        if (frame) {
            if (how == 1) how1++; else how2++;
            ULONG64 slot = (ULONG64)base + (ULONG64)i * SLOT;
            // save original Rip into slot+0x30 (target VA)
            Twr(proc, (PVOID)(slot + STUB_SAVE_OFF), &origRip, 8);
            // rewrite the trap frame Rip (kernel VA)
            *(volatile ULONG64 *)((PUCHAR)frame + TF_RIP) = slot;
            hijacked++;
            if (hijacked <= 12) {
                CHAR lb[64]; ULONG p = 0; PCSTR pre = "  hijack tid=";
                while (pre[p]) { lb[p] = pre[p]; p++; }
                { CHAR d[12]; ULONG dn = 0, v = g_tids[i]; if (!v) d[dn++]='0'; while (v) { d[dn++]=(CHAR)('0'+v%10); v/=10; } while (dn) lb[p++]=d[--dn]; }
                lb[p++]=' '; lb[p++]='i'; lb[p++]='='; { CHAR d[12]; ULONG dn=0, v=i; if(!v) d[dn++]='0'; while(v){d[dn++]=(CHAR)('0'+v%10);v/=10;} while(dn) lb[p++]=d[--dn]; }
                lb[p++]=' '; lb[p++]='h'; lb[p++]='='; { CHAR d[4]; d[0]=(CHAR)('0'+how); lb[p++]=d[0]; }
                lb[p++]='\r'; lb[p++]='\n'; lb[p]=0; Lg(lb);
                Lgh("    origRip        = ", origRip);
                Lgh("    frame          = ", frame);
                Lgh("    slot           = ", slot);
            }
        } else {
            noframe++;
        }
        ObDereferenceObject(t);
    }
    Lgu("hijacked           = ", hijacked);
    Lgu("sem frame (skip)   = ", noframe);
    Lgu("  via TF ptr (how=1) = ", how1);
    Lgu("  via stack scan (2) = ", how2);

    NTSTATUS rp = g_pResumeProcess(proc);
    Lgh("PsResumeProcess    = ", (ULONG64)rp);

    // read slots at several instants
    for (int pass = 1; pass <= 3; pass++) {
        LARGE_INTEGER to; to.QuadPart = -3 * 1000 * 1000;   // 3 s
        KeDelayExecutionThread(KernelMode, FALSE, &to);

        ULONG withMarker = 0, withCanary = 0, firstIdx = (ULONG)-1;
        ULONG64 firstMarker = 0, firstValue = 0;
        for (ULONG i = 0; i < n; i++) {
            PUCHAR slot = (PUCHAR)base + (SIZE_T)i * SLOT;
            UCHAR rb[0x10]; RtlZeroMemory(rb, sizeof(rb));
            Trd(proc, rb, slot + STUB_MARKER_OFF, 0xC);
            ULONG marker, value, canary;
            RtlCopyMemory(&marker, rb, 4); RtlCopyMemory(&value, rb + 4, 4); RtlCopyMemory(&canary, rb + 8, 4);
            if (marker == 0x30435648) { withMarker++; if (firstIdx == (ULONG)-1) { firstIdx = i; firstMarker = marker; firstValue = (ULONG64)value; } }
            if (canary == 0xCAFEBABE) withCanary++;
        }
        Lgu("pass              = ", (ULONG)pass);
        Lgu("  slots marker    = ", withMarker);
        Lgu("  slots canary    = ", withCanary);
        if (withMarker) {
            Lgh("  first idx       = ", firstIdx);
            Lgh("  marker          = ", firstMarker);
            Lgh("  valor           = ", firstValue);
        }
    }

    // verdict: re-read one representative slot fully
    {
        ULONG withMarker = 0, firstIdx = (ULONG)-1;
        for (ULONG i = 0; i < n; i++) {
            PUCHAR slot = (PUCHAR)base + (SIZE_T)i * SLOT;
            ULONG marker = 0; Trd(proc, &marker, slot + STUB_MARKER_OFF, 4);
            if (marker == 0x30435648) { withMarker++; if (firstIdx == (ULONG)-1) firstIdx = i; }
        }
        if (withMarker) {
            Lgu("RESULT: EXECUTOU (threads com marker) = ", withMarker);
            if (firstIdx != (ULONG)-1) {
                UCHAR rb[0x10]; RtlZeroMemory(rb, sizeof(rb));
                Trd(proc, rb, (PUCHAR)base + (SIZE_T)firstIdx * SLOT + STUB_MARKER_OFF, 0xC);
                ULONG marker, value, canary;
                RtlCopyMemory(&marker, rb, 4); RtlCopyMemory(&value, rb + 4, 4); RtlCopyMemory(&canary, rb + 8, 4);
                Lgh("  marker          = ", marker);
                Lgh("  valor           = ", value);
                Lgh("  canario         = ", canary);
            }
        } else {
            Lgu("RESULT: NAO EXECUTOU (slots com marker) = ", withMarker);
        }
    }

    ObDereferenceObject(proc);
}

NTSTATUS DriverEntry(_In_ PDRIVER_OBJECT o, _In_ PUNICODE_STRING r)
{
    UNREFERENCED_PARAMETER(o); UNREFERENCED_PARAMETER(r);
    Lg("== hvlab_hijack (KTRAP_FRAME context hijack) ==\r\n");

    g_pSuspendProcess = (PFN_PsSuspendProcess)MmGetSystemRoutineAddress(&(UNICODE_STRING)RTL_CONSTANT_STRING(L"PsSuspendProcess"));
    g_pResumeProcess  = (PFN_PsResumeProcess) MmGetSystemRoutineAddress(&(UNICODE_STRING)RTL_CONSTANT_STRING(L"PsResumeProcess"));
    Lgh("PsSuspendProcess   = ", (ULONG64)(ULONG_PTR)g_pSuspendProcess);
    Lgh("PsResumeProcess    = ", (ULONG64)(ULONG_PTR)g_pResumeProcess);
    if (!g_pSuspendProcess || !g_pResumeProcess) { Lg("FALHA: rotinas de suspend/resume nao resolvidas\r\n"); return STATUS_SUCCESS; }

    // offset self-test against the CURRENT thread (our own stack)
    {
        PKTHREAD cur = KeGetCurrentThread();
        ULONG64 myLocal = (ULONG64)&cur;
        Lgh("selftest StackLimit = ", *(volatile ULONG64 *)((PUCHAR)cur + KT_STACKLIMIT));
        Lgh("selftest StackBase  = ", *(volatile ULONG64 *)((PUCHAR)cur + KT_STACKBASE));
        Lgh("selftest KernelStk  = ", *(volatile ULONG64 *)((PUCHAR)cur + KT_KERNELSTK));
        Lgh("selftest TrapFrame  = ", *(volatile ULONG64 *)((PUCHAR)cur + KT_TRAPFRAME));
        Lgh("selftest my local   = ", myLocal);
    }

    HvlabHijack(L"notepad.exe");            // CONTROL A (plain Win32, no protector)
    HvlabHijack(L"RobloxStudioBeta.exe");   // CONTROL B (proved to deliver user APC in this bench)
    HvlabHijack(L"RobloxPlayerBeta.exe");   // TARGET (deliverable)

    Lg("== fim ==\r\n");
    return STATUS_SUCCESS;
}
VOID DriverUnload(_In_ PDRIVER_OBJECT o) { UNREFERENCED_PARAMETER(o); }
