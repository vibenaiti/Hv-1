// hvlab_exec.c — D1 one-shot: modulo de bancada carregado por map (KDU) que executa codigo NOSSO
// dentro do cliente real, de dentro do kernel. Sem IOCTL, sem device: o proprio DriverEntry e o payload.
//
// Medido antes (relatorio D0/D1): CreateRemoteThread no cliente devolve OK mas o thread morre com
// 0xC000071C (STATUS_INVALID_THREAD) sem executar. Por isso o thread e' criado PELO KERNEL
// (RtlCreateUserThread com handle kernel-mode obtido por ObOpenObjectByPointer).
//
// Fluxo: acha o pid por nome (ZwQuerySystemInformation) -> KeStackAttachProcess -> ZwAllocateVirtualMemory
//        RWX -> escreve o stub -> desatacha -> RtlCreateUserThread -> espera o thread -> le o marcador
//        de dentro do alvo -> grava tudo em log (arquivo) e para.
//
// Log: C:\hv\lab\hvlab_exec.log  (cria o diretorio antes; o driver nao cria diretorio)

#include <ntifs.h>
#include <ntimage.h>

// ntifs/ntddk nao declaram ZwQuerySystemInformation para drivers: declaramos aqui.
NTSYSAPI NTSTATUS NTAPI ZwQuerySystemInformation(ULONG Class, PVOID Buffer, ULONG Length, PULONG ReturnLength);

#define HVLAB_TAG  'EALH'
#define HVLAB_LOG  L"\\??\\C:\\hv\\lab\\hvlab_exec.log"

// ---------------------------------------------------------------------------
// stub 22 B: escreve 'HVC0' na RVA 0x20 e o proprio valor de retorno (0x1234) na RVA 0x24, e retorna
//   0: C7 05 16 00 00 00 48 56 43 30   mov dword [rip+0x16], 0x30435648
//   A: B8 34 12 00 00                  mov eax, 0x1234
//   F: 89 05 0F 00 00 00               mov [rip+0x0F], eax      (-> +0x24)
//  15: C3                              ret
// ---------------------------------------------------------------------------
static const UCHAR g_Stub[] = {
    0xC7, 0x05, 0x16, 0x00, 0x00, 0x00, 0x48, 0x56, 0x43, 0x30,
    0xB8, 0x34, 0x12, 0x00, 0x00,
    0x89, 0x05, 0x0F, 0x00, 0x00, 0x00,
    0xC3
};
#define STUB_MARKER_OFF  0x20
#define STUB_VALUE_OFF   0x24

typedef NTSTATUS (NTAPI *PFN_RTL_CREATE_USER_THREAD)(
    HANDLE ProcessHandle, PSECURITY_DESCRIPTOR SecurityDescriptor, BOOLEAN CreateSuspended,
    ULONG StackZeroBits, SIZE_T StackReserve, SIZE_T StackCommit,
    PVOID StartAddress, PVOID StartParameter, PHANDLE ThreadHandle, PCLIENT_ID ClientId);

// ---------------------------------------------------------------------------
// log minimo em arquivo (cria/anexa via kernel handle)
// ---------------------------------------------------------------------------
static VOID HvlabLogWrite(_In_ PCSTR Text)
{
    UNICODE_STRING  path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE  h = NULL;
    NTSTATUS st;
    SIZE_T  len = 0;

    while (Text[len]) len++;
    RtlInitUnicodeString(&path, HVLAB_LOG);
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);

    st = ZwCreateFile(&h, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb, NULL,
                      FILE_ATTRIBUTE_NORMAL, 0, FILE_OPEN_IF, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (!NT_SUCCESS(st)) return;
    ZwWriteFile(h, NULL, NULL, NULL, &iosb, (PVOID)Text, (ULONG)len, NULL, NULL);
    ZwClose(h);
}

static VOID HvlabLogHex(_In_ PCSTR Prefix, _In_ ULONG64 Value)
{
    CHAR buf[128];
    ULONG i = 0;
    while (Prefix[i] && i < 100) { buf[i] = Prefix[i]; i++; }
    buf[i++] = '0'; buf[i++] = 'x';
    for (INT shift = 60; shift >= 0; shift -= 4) {
        ULONG nib = (ULONG)((Value >> shift) & 0xF);
        buf[i++] = (CHAR)(nib < 10 ? ('0' + nib) : ('A' + nib - 10));
    }
    buf[i++] = '\r'; buf[i++] = '\n'; buf[i] = 0;
    HvlabLogWrite(buf);
}


#ifndef _HVLAB_SPI_DEFINED
#define _HVLAB_SPI_DEFINED
// SYSTEM_PROCESS_INFORMATION nao vem nos headers km deste WDK: definimos o layout canonico.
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
#endif

// ---------------------------------------------------------------------------
// achador de PID por nome de imagem (SystemProcessInformation)
// ---------------------------------------------------------------------------
#define HVLAB_TARGET L"RobloxPlayerBeta.exe"

static ULONG HvlabFindPidByName(VOID)
{
    NTSTATUS st;
    ULONG    need = 0, size = 1 << 20;
    PVOID    buf = NULL;
    PSYSTEM_PROCESS_INFORMATION p;
    ULONG    found = 0;
    UNICODE_STRING want;

    RtlInitUnicodeString(&want, HVLAB_TARGET);
    (VOID)st;

    for (int attempt = 0; attempt < 3 && !found; attempt++) {
        buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, HVLAB_TAG);
        if (!buf) return 0;
        st = ZwQuerySystemInformation(SystemProcessInformation, buf, size, &need);
        if (st == STATUS_INFO_LENGTH_MISMATCH) {
            ExFreePoolWithTag(buf, HVLAB_TAG);
            buf = NULL;
            size = need + 0x1000;
            continue;
        }
        if (!NT_SUCCESS(st)) { ExFreePoolWithTag(buf, HVLAB_TAG); return 0; }

        p = (PSYSTEM_PROCESS_INFORMATION)buf;
        for (;;) {
            if (p->ImageName.Buffer && p->ImageName.Length == want.Length &&
                RtlEqualUnicodeString(&p->ImageName, &want, TRUE)) { /* keep */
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
// payload
// ---------------------------------------------------------------------------
typedef struct _HVLAB_TARGET_ADDR { ULONG64 Base; } HVLAB_TARGET_ADDR;
static HVLAB_TARGET_ADDR g_Base = { 0 };

static VOID HvlabRun(VOID)
{
    ULONG pid;
    PEPROCESS proc = NULL;
    NTSTATUS st;
    KAPC_STATE apc;
    PVOID base = NULL;
    SIZE_T size = 0x1000;
    HANDLE hProc = NULL, hThread = NULL;
    PFN_RTL_CREATE_USER_THREAD pCreate;
    UCHAR readback[32];
    ULONG64 marker = 0, value = 0, canary = 0, exitWait = 0;

    HvlabLogWrite("== hvlab_exec (D1 one-shot, carga por map) ==\r\n");

    pid = HvlabFindPidByName();
    HvlabLogHex("pid alvo           = ", pid);
    if (!pid) { HvlabLogWrite("FALHA: alvo nao encontrado\r\n"); return; }

    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    HvlabLogHex("PsLookupProcess    = ", (ULONG64)st);
    if (!NT_SUCCESS(st)) return;

    // 1) alocar RWX DENTRO do alvo + escrever o stub
    KeStackAttachProcess(proc, &apc);
    size = 0x1000;
    st = ZwAllocateVirtualMemory(ZwCurrentProcess(), &base, 0, &size, MEM_COMMIT | MEM_RESERVE,
                                 PAGE_EXECUTE_READWRITE);
    HvlabLogHex("ZwAllocateVirtual  = ", (ULONG64)st);
    if (NT_SUCCESS(st) && base) {
        RtlCopyMemory(base, (PVOID)g_Stub, sizeof(g_Stub));
        RtlZeroMemory((PUCHAR)base + 0x20, 16);
        *(volatile ULONG *)((PUCHAR)base + 0x28) = 0xCAFEBABE; // canario pos-thread
        g_Base.Base = (ULONG64)base;
        RtlZeroMemory(readback, sizeof(readback));
        RtlCopyMemory(readback, base, sizeof(g_Stub));
    }
    KeUnstackDetachProcess(&apc);
    if (!NT_SUCCESS(st) || !base) { ObDereferenceObject(proc); return; }

    HvlabLogHex("base no alvo       = ", g_Base.Base);
    {
        CHAR hex[200]; ULONG i = 0;
        PCSTR pre = "readback do stub   = ";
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

    // 2) handle kernel-mode para o processo alvo (bypassa o gate de acesso)
    {
        st = ObOpenObjectByPointer(proc, OBJ_KERNEL_HANDLE, NULL, PROCESS_ALL_ACCESS,
                                  *PsProcessType, KernelMode, &hProc);
        HvlabLogHex("ObOpenObjectByPtr  = ", (ULONG64)st);
        if (!NT_SUCCESS(st) || !hProc) { ObDereferenceObject(proc); return; }
    }

    // 3) thread de USUARIO criado de dentro do kernel
    pCreate = (PFN_RTL_CREATE_USER_THREAD)MmGetSystemRoutineAddress(&(UNICODE_STRING)RTL_CONSTANT_STRING(L"RtlCreateUserThread"));
    HvlabLogHex("RtlCreateUserThread= ", (ULONG64)(ULONG_PTR)pCreate);
    if (!pCreate) { ZwClose(hProc); ObDereferenceObject(proc); return; }

    st = pCreate(hProc, NULL, FALSE, 0, 0, 0, base, NULL, &hThread, NULL);
    HvlabLogHex("create thread      = ", (ULONG64)st);
    if (NT_SUCCESS(st) && hThread) {
        PKTHREAD kt = NULL;
        st = ObReferenceObjectByHandle(hThread, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID*)&kt, NULL);
        if (NT_SUCCESS(st)) {
            LARGE_INTEGER to; to.QuadPart = -50 * 1000 * 1000; /* 5 s */
            exitWait = (ULONG64)KeWaitForSingleObject(kt, Executive, KernelMode, FALSE, &to);
            HvlabLogHex("wait ntstatus      = ", exitWait);
            ObDereferenceObject(kt);
        }
        ZwClose(hThread);
    }
    ZwClose(hProc);

    // 4) ler o marcador de DENTRO do alvo (thread do cliente executou o stub)
    RtlZeroMemory(readback, sizeof(readback));
    KeStackAttachProcess(proc, &apc);
    RtlCopyMemory(readback, (PUCHAR)g_Base.Base + STUB_MARKER_OFF, 12);
    KeUnstackDetachProcess(&apc);
    RtlCopyMemory(&marker, readback, 4);
    RtlCopyMemory(&value, readback + 4, 4);
    RtlCopyMemory(&canary, readback + 8, 4);
    HvlabLogHex("marker @+0x20      = ", marker);
    HvlabLogHex("valor  @+0x24      = ", value);
    HvlabLogHex("canario @+0x28     = ", canary);
    if (marker == 0x30435648)
        HvlabLogWrite("VEREDITO: EXECUTOU DENTRO\r\n");
    else if (canary == 0xCAFEBABE)
        HvlabLogWrite("VEREDITO: NAO EXECUTOU (pagina INTACTA -> thread nunca rodou)\r\n");
    else
        HvlabLogWrite("VEREDITO: NAO EXECUTOU (pagina APAGADA -> cliente invalidou a memoria)\r\n");

    ObDereferenceObject(proc);
}

NTSTATUS DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);
    // Caminho de map (KDU): DriverObject invalido -> sem device, o payload roda aqui.
    HvlabLogHex("DriverObject       = ", (ULONG64)(ULONG_PTR)DriverObject);
    HvlabRun();
    HvlabLogWrite("== fim ==\r\n");
    return STATUS_SUCCESS;
}

VOID DriverUnload(_In_ PDRIVER_OBJECT DriverObject) { UNREFERENCED_PARAMETER(DriverObject); }
