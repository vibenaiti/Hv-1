#include <ntddk.h>
#include <ntstrsafe.h>
#include <stdarg.h>

// ============================================================================
// t_mem_canary.c — Fase 6.5: canario de memoria do GUEST sob residencia.
//
// Aloca N paginas non-paged, preenche cada uma com um padrao derivado do
// indice da pagina + GPA (deterministico), e re-verifica a cada 2s num work
// item PASSIVE. No PRIMEIRO mismatch loga: VA, GPA, offset, esperado, lido,
// TSC — e opcionalmente bugchecka (T_CANARY_BUGCHECK=1) para congelar a cena
// com dump. Responde a pergunta decisiva: a corrupcao e' WRITE-side (conteudo
// muda sem escritor) ou READ-side (leitura retorna lixo sem o dado mudar —
// detectavel re-lendo 2x: leitura estavel errada = alias, flapping = walk).
//
// Log: C:\hvstack_v2\logs\t_mem_canary.log
// ============================================================================

#define T_CANARY_PAGES      512     // 2MB de canario (512 x 4KB)
#define T_CANARY_PERIOD_MS  2000
#define T_CANARY_BUGCHECK   1       // 1 = bugcheck com dump no 1o mismatch
#define T_CANARY_TAG        'cane'

typedef struct _T_CANARY_CTX {
    PVOID   Pages[T_CANARY_PAGES];
    UINT64  Gpa[T_CANARY_PAGES];
    KTIMER  Timer;
    KDPC    Dpc;
    PIO_WORKITEM WorkItem;
    PDEVICE_OBJECT Device;
    LONG    Stop;
    LONG    Busy;
    LONG    Mismatches;
    LONG    ScanCount;
} T_CANARY_CTX;

static T_CANARY_CTX g_Canary;
static UNICODE_STRING g_LogPath =
    RTL_CONSTANT_STRING(L"\\DosDevices\\C:\\hvstack_v2\\logs\\t_mem_canary.log");

static VOID TCanaryLog(PCSTR fmt, ...)
{
    CHAR buf[400];
    va_list ap;
    va_start(ap, fmt);
    RtlStringCchVPrintfA(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    LARGE_INTEGER istr;
    IO_STATUS_BLOCK st;
    OBJECT_ATTRIBUTES oa;
    HANDLE h = NULL;
    InitializeObjectAttributes(&oa, &g_LogPath, OBJ_CASE_INSENSITIVE |
                               OBJ_KERNEL_HANDLE, NULL, NULL);
    istr.QuadPart = 0;
    if (NT_SUCCESS(ZwCreateFile(&h, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &st,
                                NULL, FILE_ATTRIBUTE_NORMAL, 0,
                                FILE_OPEN_IF, FILE_SYNCHRONOUS_IO_NONALERT |
                                FILE_NON_DIRECTORY_FILE, NULL, 0))) {
        ZwWriteFile(h, NULL, NULL, NULL, &st, buf, (ULONG)strlen(buf),
                    NULL, NULL);
        ZwClose(h);
    }
}

static UINT64 TCanaryExpected(ULONG page, UINT64 gpa, ULONG off8)
{
    // padrao deterministico: index ^ gpa ^ offset, misturado
    UINT64 v = 0xC0FFEE0000000000ULL ^ ((UINT64)page << 32) ^ (gpa >> 12) ^
               (UINT64)off8 * 0x0101010101010101ULL;
    return v;
}

static VOID TCanaryFill(VOID)
{
    for (ULONG p = 0; p < T_CANARY_PAGES; p++) {
        UINT64* pg = (UINT64*)g_Canary.Pages[p];
        for (ULONG i = 0; i < PAGE_SIZE / 8; i++)
            pg[i] = TCanaryExpected(p, g_Canary.Gpa[p], i);
    }
}

// PASSIVE worker: scan completo; no mismatch, loga tudo e (opcional) bugcheck.
static VOID TCanaryWorker(PDEVICE_OBJECT dev, PVOID ctx)
{
    UNREFERENCED_PARAMETER(dev); UNREFERENCED_PARAMETER(ctx);
    if (InterlockedCompareExchange(&g_Canary.Stop, 0, 0) != 0) {
        InterlockedExchange(&g_Canary.Busy, 0);
        return;
    }

    InterlockedIncrement(&g_Canary.ScanCount);
    // heartbeat via DbgPrint: com KD anexado prova que o canario estava vivo
    // e escaneando ate o ultimo segundo antes de um freeze mudo.
    if ((g_Canary.ScanCount & 0xF) == 1)
        DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL, "CANARY-SCAN %ld ok\n", g_Canary.ScanCount);
    for (ULONG p = 0; p < T_CANARY_PAGES; p++) {
        UINT64* pg = (UINT64*)g_Canary.Pages[p];
        for (ULONG i = 0; i < PAGE_SIZE / 8; i++) {
            UINT64 exp = TCanaryExpected(p, g_Canary.Gpa[p], i);
            UINT64 got = pg[i];
            if (got != exp) {
                UINT64 got2 = pg[i];  // re-leitura: estavel ou flapping?
                InterlockedIncrement(&g_Canary.Mismatches);
                TCanaryLog("CANARY-MISMATCH scan=%ld page=%lu va=%p gpa=%llx "
                           "off=%x exp=%llx got=%llx got2=%llx tsc=%llx\n",
                           g_Canary.ScanCount, p, pg, g_Canary.Gpa[p],
                           i * 8, exp, got, got2, __rdtsc());
                           InterlockedExchange(&g_Canary.Busy, 0);
#if T_CANARY_BUGCHECK
                if (KdDebuggerEnabled) {
                    // KD anexado: break com a cena INTACTA (todos os CPUs
                    // congelam agora, antes de qualquer cascata). Inspecionar
                    // com ~*k / r / dps. Params legiveis no log acima.
                    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL, "CANARY-BREAK gpa=%llx off=%x exp=%llx got=%llx\n",
                             g_Canary.Gpa[p], i * 8, exp, got);
                    DbgBreakPointWithStatus(0xCAA1);
                } else {
                    KeBugCheckEx(0x43414E52,
                                 (ULONG_PTR)g_Canary.Gpa[p],
                                 (ULONG_PTR)exp,
                                 (ULONG_PTR)got,
                                 (ULONG_PTR)got2);
                }
#endif
                return;
            }
        }
    }
    InterlockedExchange(&g_Canary.Busy, 0);
}

static VOID TCanaryDpc(PKDPC dpc, PVOID ctx, PVOID a1, PVOID a2)
{
    UNREFERENCED_PARAMETER(dpc); UNREFERENCED_PARAMETER(a1); UNREFERENCED_PARAMETER(a2);
    T_CANARY_CTX* c = (T_CANARY_CTX*)ctx;
    if (InterlockedCompareExchange(&c->Stop, 0, 0) != 0) return;
    if (InterlockedCompareExchange(&c->Busy, 1, 0) != 0) return;
    // Busy so' e' liberado no FIM do worker — work item NUNCA pode ser
    // enfileirado duas vezes (double-queue = corrupcao da work queue).
    IoQueueWorkItem(c->WorkItem, TCanaryWorker, DelayedWorkQueue, NULL);
}

DRIVER_UNLOAD TCanaryUnload;
VOID TCanaryUnload(PDRIVER_OBJECT drv)
{
    UNREFERENCED_PARAMETER(drv);
    InterlockedExchange(&g_Canary.Stop, 1);
    KeCancelTimer(&g_Canary.Timer);
    KeFlushQueuedDpcs();
    if (g_Canary.WorkItem) IoFreeWorkItem(g_Canary.WorkItem);
    if (g_Canary.Device) IoDeleteDevice(g_Canary.Device);
    for (ULONG p = 0; p < T_CANARY_PAGES; p++)
        if (g_Canary.Pages[p]) ExFreePoolWithTag(g_Canary.Pages[p], T_CANARY_TAG);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING path)
{
    UNREFERENCED_PARAMETER(path);
    drv->DriverUnload = TCanaryUnload;

    RtlZeroMemory(&g_Canary, sizeof(g_Canary));
    ULONG allocated = 0;
    for (ULONG p = 0; p < T_CANARY_PAGES; p++) {
        g_Canary.Pages[p] = ExAllocatePool2(POOL_FLAG_NON_PAGED, PAGE_SIZE,
                                            T_CANARY_TAG);
        if (!g_Canary.Pages[p]) break;
        PHYSICAL_ADDRESS pa = MmGetPhysicalAddress(g_Canary.Pages[p]);
        g_Canary.Gpa[p] = (UINT64)pa.QuadPart;
        allocated++;
    }
    TCanaryFill();
    TCanaryLog("CANARY-INIT pages=%lu tsc=%llx\n", allocated, __rdtsc());

    KeInitializeTimer(&g_Canary.Timer);
    KeInitializeDpc(&g_Canary.Dpc, TCanaryDpc, &g_Canary);

    // IoAllocateWorkItem EXIGE um device object valido (NULL -> o prolog do
    // queue derefa o device e 0xA). Criar o device ANTES de alocar.
    PDEVICE_OBJECT dev = NULL;
    UNICODE_STRING dn = RTL_CONSTANT_STRING(L"\\Device\\TMemCanary");
    NTSTATUS stDev = IoCreateDevice(drv, 0, &dn, FILE_DEVICE_UNKNOWN, 0,
                                    FALSE, &dev);
    if (!NT_SUCCESS(stDev) || !dev) {
        TCanaryLog("CANARY-FAIL device 0x%08X\n", stDev);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    g_Canary.WorkItem = IoAllocateWorkItem(dev);
    g_Canary.Device = dev;
    if (!g_Canary.WorkItem) {
        TCanaryLog("CANARY-FAIL no workitem\n");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    LARGE_INTEGER due;
    due.QuadPart = -(LONGLONG)T_CANARY_PERIOD_MS * 10000LL;
    KeSetTimerEx(&g_Canary.Timer, due, T_CANARY_PERIOD_MS, &g_Canary.Dpc);
    return STATUS_SUCCESS;
}
