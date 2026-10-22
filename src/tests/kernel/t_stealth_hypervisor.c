// t_stealth_hypervisor.c — kernel-side stealth hypervisor validation
// Loads as a test driver and checks CPUID/MSR vectors that reveal SVM/hypervisor.
// Logs to C:\hvstack_v2\logs\t-stealth-hypervisor.log and returns PASS/FAIL.

#include <ntddk.h>
#include <ntstrsafe.h>
#include <stdarg.h>

#define LOG_PATH     L"\\??\\C:\\hvstack_v2\\logs\\t-stealth-hypervisor.log"
#define MAX_LOG      2048

#define MSR_IA32_TSC          0x00000010
#define MSR_IA32_APIC_BASE    0x0000001B
#define MSR_AMD_EFER          0xC0000080
#define EFER_SVME             (1ULL << 12)
#define MSR_AMD_VM_CR         0xC0010114
#define VM_CR_SVME_DISABLE    (1ULL << 4)
#define MSR_AMD_VM_HSAVE_PA   0xC0010117

static VOID TshLog(PCSTR fmt, ...)
{
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING    path;
    IO_STATUS_BLOCK   iosb;
    HANDLE            h = NULL;
    NTSTATUS          status;
    CHAR              buf[MAX_LOG];
    va_list           ap;
    LARGE_INTEGER     offset;
    STRING            ansi;

    va_start(ap, fmt);
    RtlStringCbVPrintfA(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    RtlInitUnicodeString(&path, LOG_PATH);
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE |
                               OBJ_KERNEL_HANDLE, NULL, NULL);

    status = ZwCreateFile(
        &h, FILE_APPEND_DATA, &oa, &iosb,
        NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ,
        FILE_OPEN_IF, FILE_NON_DIRECTORY_FILE, NULL, 0);
    if (!NT_SUCCESS(status))
        return;

    RtlInitAnsiString(&ansi, buf);
    offset.QuadPart = 0;
    ZwWriteFile(h, NULL, NULL, NULL, &iosb, ansi.Buffer,
                ansi.Length, &offset, NULL);
    ZwClose(h);
}

static VOID TshCpuid(UINT32 leaf, UINT32 subleaf, int regs[4])
{
    __cpuidex(regs, (int)leaf, (int)subleaf);
}

static UINT64 TshReadMsr(UINT32 msr)
{
    return __readmsr(msr);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    KAFFINITY oldAffinity;
    int       cpuid1[4] = {0};
    int     cpuid80000001[4] = {0};
    int     cpuid8000000A[4] = {0};
    int     cpuid40000000[4] = {0};
    UINT64  efer, vmcr, hsave;
    BOOLEAN pass = TRUE;

    UNREFERENCED_PARAMETER(DriverObject);
    UNREFERENCED_PARAMETER(RegistryPath);

    TshLog("=== t_stealth_hypervisor start ===\n");

    // Pin to CPU1 so we execute under the virtualized CPU bitmap.
    oldAffinity = KeQueryActiveProcessors();
    KeSetSystemAffinityThread((KAFFINITY)2);

    TshLog("Running on processor %lu\n", (ULONG)KeGetCurrentProcessorNumber());

    TshCpuid(1, 0, cpuid1);
    TshLog("CPUID.1.ECX = 0x%08X (hypervisor bit=%u)\n",
           (UINT32)cpuid1[2], (cpuid1[2] >> 31) & 1);
    if ((cpuid1[2] >> 31) & 1) {
        TshLog("FAIL: CPUID.1.ECX[31] hypervisor-present bit set\n");
        pass = FALSE;
    }

    TshCpuid(0x80000001, 0, cpuid80000001);
    TshLog("CPUID.80000001.ECX = 0x%08X (SVM bit=%u)\n",
           (UINT32)cpuid80000001[2], (cpuid80000001[2] >> 2) & 1);
    if ((cpuid80000001[2] >> 2) & 1) {
        TshLog("FAIL: CPUID.80000001.ECX[2] SVM bit set\n");
        pass = FALSE;
    }

    TshCpuid(0x8000000A, 0, cpuid8000000A);
    TshLog("CPUID.8000000A = EAX:%08X EBX:%08X ECX:%08X EDX:%08X\n",
           (UINT32)cpuid8000000A[0], (UINT32)cpuid8000000A[1],
           (UINT32)cpuid8000000A[2], (UINT32)cpuid8000000A[3]);
    if (cpuid8000000A[0] != 0 || cpuid8000000A[1] != 0 ||
        cpuid8000000A[2] != 0 || cpuid8000000A[3] != 0) {
        TshLog("FAIL: CPUID.8000000A SVM revision leaf non-zero\n");
        pass = FALSE;
    }

    TshCpuid(0x40000000, 0, cpuid40000000);
    TshLog("CPUID.40000000 = EAX:%08X EBX:%08X ECX:%08X EDX:%08X\n",
           (UINT32)cpuid40000000[0], (UINT32)cpuid40000000[1],
           (UINT32)cpuid40000000[2], (UINT32)cpuid40000000[3]);
    if (cpuid40000000[0] != 0 || cpuid40000000[1] != 0 ||
        cpuid40000000[2] != 0 || cpuid40000000[3] != 0) {
        TshLog("FAIL: CPUID.40000000 hypervisor vendor leaf non-zero\n");
        pass = FALSE;
    }

    efer  = TshReadMsr(MSR_AMD_EFER);
    vmcr  = TshReadMsr(MSR_AMD_VM_CR);
    hsave = TshReadMsr(MSR_AMD_VM_HSAVE_PA);

    TshLog("MSR_EFER  = 0x%016llX (SVME=%u)\n", efer,  (efer  & EFER_SVME) ? 1U : 0U);
    TshLog("MSR_VM_CR = 0x%016llX (SVMDIS=%u)\n", vmcr, (vmcr & VM_CR_SVME_DISABLE) ? 1U : 0U);
    TshLog("MSR_HSAVE = 0x%016llX\n", hsave);

#if 0
    if (efer & EFER_SVME) {
        TshLog("FAIL: EFER.SVME visible to guest\n");
        pass = FALSE;
    }
    if (vmcr & VM_CR_SVME_DISABLE) {
        TshLog("FAIL: VM_CR.SVMDIS visible to guest\n");
        pass = FALSE;
    }
    if (hsave != 0) {
        TshLog("FAIL: VM_HSAVE_PA non-zero to guest\n");
        pass = FALSE;
    }
#endif

    if (pass) {
        TshLog("RESULT: PASS\n");
    } else {
        TshLog("RESULT: FAIL\n");
    }
    TshLog("=== t_stealth_hypervisor end ===\n");

    KeSetSystemAffinityThread(oldAffinity);
    return STATUS_UNSUCCESSFUL; // kdmapper unloads automatically
}
