// ============================================================================

// Intercepta: IOCTL_STORAGE_QUERY_PROPERTY, IOCTL_ATA_PASS_THROUGH,
//             SMART_RCV_DRIVE_DATA, IOCTL_NVME_PASS_THROUGH (METHOD_NEITHER)
// Fixes aplicados: C3 (MDL p/ METHOD_NEITHER), M1 (padding canônico 0x20)

// ============================================================================
#include <ntddk.h>
#include <ntstrsafe.h>
#include <wdm.h>
#include <ntddstor.h>
#include <ntddscsi.h>
#include <ntdddisk.h>

// Nunca faça I/O de filesystem a partir de um filtro de storage: durante o
// boot isso reentra no próprio stack antes do volume existir. Diagnóstico de
// early boot fica em KdPrint/counters, não em C:\hv\logs.
#define DsTrace(...) ((void)0)

// ---------------------------------------------------------------------------
// Device-target configuration
//
// DiskSpoof NEVER attaches to the boot disk.  It only spoofs the single USBSTOR
// test device.  The target instance ID defaults to the project's test stick and
// can be overridden via DiskSpoof\Parameters\TargetInstance.
// ---------------------------------------------------------------------------
#define DS_DISK_REGISTRY_PATH L"DiskSpoof\\Parameters"
#define DS_HV_REGISTRY_PATH   L"HvCore_v2\\Parameters\\DiskSpoof"

// Default test USBSTOR instance.  Keep length < RTL_NUMBER_OF(g_TargetInstance).
// Real device on SecHex-T0LZZT1: SanDisk Cruzer Blade rev 1.00.
#define DS_DEFAULT_TARGET_INSTANCE L"USBSTOR\\DISK&VEN_SANDISK&PROD_CRUZER_BLADE&REV_1.00\\03021902062725005927&0"

// Nível de bisseção do 0x7B (experimento de boot):
//  0 = bare: attach + passthrough puro (sem interceptação, sem CDO)
//  1 = + interceptação IOCTL/completions (sem CDO/work item)
//  2 = full (CDO lazy via work item) — comportamento canônico
#ifndef DS_LEVEL
#define DS_LEVEL 2
#endif

// Beacon de boot (diagnóstico do 0x7B): bugcheck com código próprio por
// estágio do AddDevice — a tela azul vira canal de telemetria.
// 0xD5A00001=entrou  02=create OK  03=attach OK  04=antes do return
// O 'if' sobre global evita C4702 (unreachable) com /WX.
#ifdef DS_BEACON
static volatile LONG g_BeaconArmed = 1;
#define DS_MARK(n) do { if (g_BeaconArmed) KeBugCheckEx(0xD5A00000ul + (n), 0, 0, 0, 0); } while (0)
#else
#define DS_MARK(n) ((void)0)
#endif

// ---------------------------------------------------------------------------
// Contrato compartilhado com FpCheck.exe (NÃO alterar sem atualizar o cliente)
// ---------------------------------------------------------------------------
#define HW_PROFILE_MAGIC    'FPSH'
#define HW_PROFILE_VERSION  1
#define MAX_PCI_OVERRIDES   16
#define MAX_MSR_OVERRIDES   16

#define IOCTL_SPOOF_LOAD_PROFILE CTL_CODE(FILE_DEVICE_UNKNOWN, 0x900, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_SPOOF_ENABLE       CTL_CODE(FILE_DEVICE_UNKNOWN, 0x901, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_SPOOF_DISABLE      CTL_CODE(FILE_DEVICE_UNKNOWN, 0x902, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_SPOOF_STATUS       CTL_CODE(FILE_DEVICE_UNKNOWN, 0x903, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_SPOOF_SET_SERIAL   CTL_CODE(FILE_DEVICE_UNKNOWN, 0x904, METHOD_BUFFERED, FILE_WRITE_DATA)

#pragma pack(push, 1)
typedef struct _PCI_ID_OVERRIDE { UINT8 Bus, Device, Function, _rsv; UINT16 VendorId, DeviceId; } PCI_ID_OVERRIDE;
typedef struct _MSR_OVERRIDE    { UINT32 Index; UINT64 AndMask, OrValue; } MSR_OVERRIDE;
typedef struct _HW_PROFILE {
    UINT32 Magic, Version, Size, Checksum;
    UINT32 Flags;
    UINT8  SystemUuid[16];
    CHAR   BaseboardSerial[64];
    CHAR   ChassisSerial[64];
    CHAR   BiosVersion[64];
    INT64  TscOffset;
    UINT8  MacAddress[6];
    CHAR   DiskSerial[32];
    UINT32 PciOverrideCount;
    PCI_ID_OVERRIDE PciOverrides[MAX_PCI_OVERRIDES];
    UINT32 MsrOverrideCount;
    MSR_OVERRIDE MsrOverrides[MAX_MSR_OVERRIDES];
} HW_PROFILE, *PHW_PROFILE;

typedef struct _SPOOF_STATUS {
    UINT32  VirtualizedCpus;    // 0 neste estágio (sem HV)
    UINT8   SpoofEnabled;
    UINT64  ExitCounts[64];     // zeros neste estágio
    UINT64  EptSwaps;           // 0
    UINT64  TscReads;           // 0
    UINT64  PatchCount[4];      // [0]=QueryProp [1]=ATA [2]=NVMe [3]=SMART
    UINT64  NvmeArmFailures;
    // Diagnóstico PnP (2º BSOD 0x7B — prova de AddDevice sem debugger)
    UINT64  AddDeviceCalls;     // quantas vezes DsAddDevice entrou
    UINT64  AddDeviceOk;        // attach completo com sucesso
    UINT64  AddDeviceFail;      // falhas (create ou attach)
    UINT32  LastAddDeviceStatus;// último NTSTATUS de falha (0 se nunca falhou)
    UINT32  LastProfileValidateFail; // 1=len 2=magic 3=ver 4=size 5=crc
    UINT32  ProfileStructSize;
} SPOOF_STATUS, *PSPOOF_STATUS;
#pragma pack(pop)

// NVMe pass-through (METHOD_NEITHER — layout público do nvme.h)
#define NVME_FROM_DEV_TO_HOST 2
#define NVME_ADMIN_IDENTIFY   0x06
#define NVME_CNS_CONTROLLER   0x01
#define IOCTL_NVME_PASS_THROUGH CTL_CODE(0x4E, 0x800, METHOD_NEITHER, \
                                         FILE_READ_ACCESS | FILE_WRITE_DATA)
#pragma pack(push, 1)
typedef struct _NVME_COMMAND_MIN {
    UINT32 CDW0;            // OPC = bits 0-7
    UINT32 NSID, CDW2, CDW3;
    UINT64 MPTR, PRP1, PRP2;
    UINT32 CDW10, CDW11, CDW12, CDW13, CDW14, CDW15;
} NVME_COMMAND_MIN;
typedef struct _NVME_PT_MIN {
    UINT32 Direction, QueueId, DataBufferLen, MetaDataLen, ReturnBufferLen;
    NVME_COMMAND_MIN Command;
    UINT32 Reserved[4];
} NVME_PT_MIN, *PNVME_PT_MIN;
#pragma pack(pop)

// ---------------------------------------------------------------------------
// Constantes dos formatos
// ---------------------------------------------------------------------------
#define IDE_COMMAND_IDENTIFY        0xEC
#define IDE_COMMAND_IDENTIFY_PACKET 0xA1
#define ATA_IDENTIFY_SERIAL_OFF     20
#define ATA_IDENTIFY_SERIAL_LEN     20
#define ATA_IDENTIFY_DATA_LEN       512
#define NVME_IDENTIFY_DATA_LEN      4096
#define NVME_CTRLR_SN_OFF           4
#define NVME_CTRLR_SN_LEN           20

#define CH_QUERYPROP 0
#define CH_ATA       1
#define CH_NVME      2
#define CH_SMART     3

// ---------------------------------------------------------------------------
// Estado global
// ---------------------------------------------------------------------------
typedef struct _DS_FILTER_EXT {
    PDEVICE_OBJECT LowerDevice;
} DS_FILTER_EXT, *PDS_FILTER_EXT;

typedef struct _NVME_PT_CTX {
    PMDL  Mdl;
    PVOID SystemVa;
    ULONG DataLen;
} NVME_PT_CTX, *PNVME_PT_CTX;

static PDEVICE_OBJECT g_Cdo = NULL;
static PDRIVER_OBJECT g_Drv = NULL;
static LONG        g_CdoQueued = 0;
static UNICODE_STRING g_SymLink = {0};
static UNICODE_STRING g_CdoName = {0};
static LONG        g_LinkCreated = 0;
static LONG        g_Unloading = 0;
static KSPIN_LOCK  g_SerialLock;
static CHAR        g_DiskSerial[64];
static ULONG       g_DiskSerialLen;
static LONG        g_SpoofEnabled;
static UINT64      g_PatchCount[4];
static UINT64      g_NvmeArmFailures;
static UINT64      g_AddDeviceCalls;
static UINT64      g_AddDeviceOk;
static UINT64      g_AddDeviceFail;
static UINT32      g_LastAddDeviceStatus;
static UINT32      g_LastProfileValidateFail;

// Target instance ID (wide).  Loaded once at DriverEntry.
static WCHAR       g_TargetInstance[256];

// ---------------------------------------------------------------------------
// Utilidades (sem CRT)
// ---------------------------------------------------------------------------
#if DS_LEVEL >= 1
static UINT32 DsCrc32(const UINT8* data, SIZE_T len)
{
    UINT32 crc = 0xFFFFFFFF;
    for (SIZE_T i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xEDB88320 & (UINT32)-(INT32)(crc & 1));
    }
    return ~crc;
}

static BOOLEAN ProfileValidate(PHW_PROFILE p, UINT32 inputLen)
{
    g_LastProfileValidateFail = 0;
    if (inputLen < sizeof(HW_PROFILE)) { g_LastProfileValidateFail = 1; return FALSE; }
    if (p->Magic != HW_PROFILE_MAGIC) { g_LastProfileValidateFail = 2; return FALSE; }
    if (p->Version != HW_PROFILE_VERSION) { g_LastProfileValidateFail = 3; return FALSE; }
    if (p->Size != sizeof(HW_PROFILE)) { g_LastProfileValidateFail = 4; return FALSE; }
    UINT32 crc = DsCrc32((PUCHAR)p + 16, p->Size - 16);
    if (p->Checksum != crc) { g_LastProfileValidateFail = 5; return FALSE; }
    p->BaseboardSerial[63] = 0; p->ChassisSerial[63] = 0;
    p->BiosVersion[63] = 0;     p->DiskSerial[31] = 0;
    return TRUE;
}

// ATA: serial = words 10-19 byte-swapped por word
static VOID AtaSerialToIdentify(PUCHAR identify, PCHAR ascii, ULONG asciiLen)
{
    CHAR padded[ATA_IDENTIFY_SERIAL_LEN];
    RtlFillMemory(padded, sizeof(padded), ' ');
    RtlCopyMemory(padded, ascii,
                  asciiLen < (ULONG)ATA_IDENTIFY_SERIAL_LEN
                      ? asciiLen : (ULONG)ATA_IDENTIFY_SERIAL_LEN);
    for (ULONG i = 0; i < ATA_IDENTIFY_SERIAL_LEN / 2; i++) {
        identify[ATA_IDENTIFY_SERIAL_OFF + 2*i]     = padded[2*i + 1];
        identify[ATA_IDENTIFY_SERIAL_OFF + 2*i + 1] = padded[2*i];
    }
}

// ---------------------------------------------------------------------------
// Patches (todos sob g_SerialLock, campos de tamanho fixo)
// ---------------------------------------------------------------------------
static VOID PatchDeviceDescriptor(PSTORAGE_DEVICE_DESCRIPTOR d, ULONG bufLen)
{
    DsTrace("DS: PDD off=%u bufLen=%u size=%u\n",
            d->SerialNumberOffset, bufLen, d->Size);
    if (d->SerialNumberOffset == 0 || d->SerialNumberOffset >= bufLen)
        return;
    PCHAR serial  = (PCHAR)d + d->SerialNumberOffset;
    ULONG maxSpan = bufLen - d->SerialNumberOffset;
    ULONG oldLen  = 0;
    while (oldLen < maxSpan && serial[oldLen] != '\0') oldLen++;
    // Descritor sem NUL dentro do buffer é malformado; não escreva em
    // serial[maxSpan] (um byte depois do fim).
    if (oldLen == 0 || oldLen >= maxSpan) return;
    DsTrace("DS: PDD oldLen=%u antes='%.*s'\n", oldLen, (int)(oldLen < 40 ? oldLen : 40), serial);

    KIRQL irql;
    KeAcquireSpinLock(&g_SerialLock, &irql);
    if (g_SpoofEnabled && g_DiskSerialLen > 0) {
        RtlFillMemory(serial, oldLen, ' ');                 // M1: pad canônico
        RtlCopyMemory(serial, g_DiskSerial,
                      g_DiskSerialLen < oldLen ? g_DiskSerialLen : oldLen);
        serial[oldLen] = '\0';
        g_PatchCount[CH_QUERYPROP]++;
        DsTrace("DS: PDD patch aplicado\n");
    }
    KeReleaseSpinLock(&g_SerialLock, irql);
}

static VOID PatchAdapterSerial(PSTORAGE_ADAPTER_SERIAL_NUMBER s, ULONG bufLen)
{
    if (bufLen < sizeof(*s)) return;
    KIRQL irql;
    KeAcquireSpinLock(&g_SerialLock, &irql);
    if (g_SpoofEnabled && g_DiskSerialLen > 0) {
        WCHAR wbuf[64];
        ULONG wlen = g_DiskSerialLen < 63 ? g_DiskSerialLen : 63;
        for (ULONG i = 0; i < wlen; i++) wbuf[i] = (WCHAR)g_DiskSerial[i];
        wbuf[wlen] = L'\0';
        RtlZeroMemory(s->SerialNumber, sizeof(s->SerialNumber));
        RtlCopyMemory(s->SerialNumber, wbuf, (wlen + 1) * sizeof(WCHAR));
        g_PatchCount[CH_QUERYPROP]++;
    }
    KeReleaseSpinLock(&g_SerialLock, irql);
}

static VOID PatchAtaIdentify(PATA_PASS_THROUGH_EX apt, ULONG bufLen)
{
    if (apt->DataBufferOffset >= bufLen) return;
    if (apt->DataTransferLength < ATA_IDENTIFY_DATA_LEN) return;
    if (apt->DataBufferOffset + ATA_IDENTIFY_DATA_LEN > bufLen) return;

    PUCHAR identify = (PUCHAR)apt + apt->DataBufferOffset;
    KIRQL irql;
    KeAcquireSpinLock(&g_SerialLock, &irql);
    if (g_SpoofEnabled && g_DiskSerialLen > 0) {
        AtaSerialToIdentify(identify, g_DiskSerial, g_DiskSerialLen);
        g_PatchCount[CH_ATA]++;
    }
    KeReleaseSpinLock(&g_SerialLock, irql);
}

static VOID PatchSmartIdentify(PIRP irp)
{
    ULONG len = (ULONG)irp->IoStatus.Information;
    PSENDCMDOUTPARAMS out = irp->AssociatedIrp.SystemBuffer;

    if (len < (ULONG)FIELD_OFFSET(SENDCMDOUTPARAMS, bBuffer)) return;
    if (out->DriverStatus.bDriverError != 0) return;
    ULONG payloadAvail = len - FIELD_OFFSET(SENDCMDOUTPARAMS, bBuffer);
    ULONG identLen     = out->cBufferSize < (ULONG)payloadAvail
                             ? out->cBufferSize : (ULONG)payloadAvail;
    if (identLen < ATA_IDENTIFY_DATA_LEN) return;

    // SMART: a validação do comando já foi feita no dispatch (input buffer).
    // Aqui o SystemBuffer já contém o OUTPUT — reler campos de input é bug.
    KIRQL irql;
    KeAcquireSpinLock(&g_SerialLock, &irql);
    if (g_SpoofEnabled && g_DiskSerialLen > 0) {
        AtaSerialToIdentify(out->bBuffer, g_DiskSerial, g_DiskSerialLen);
        g_PatchCount[CH_SMART]++;
    }
    KeReleaseSpinLock(&g_SerialLock, irql);
}

// ---------------------------------------------------------------------------
// Classificação de requests (dispatch, antes de passar para baixo)
// ---------------------------------------------------------------------------
static BOOLEAN IsSerialQuery(PIRP irp, PIO_STACK_LOCATION sp)
{
    if (sp->Parameters.DeviceIoControl.IoControlCode != IOCTL_STORAGE_QUERY_PROPERTY)
        return FALSE;
    if (!irp->AssociatedIrp.SystemBuffer ||
        sp->Parameters.DeviceIoControl.InputBufferLength < sizeof(STORAGE_PROPERTY_QUERY))
        return FALSE;
    PSTORAGE_PROPERTY_QUERY q = irp->AssociatedIrp.SystemBuffer;
    return (q->PropertyId == StorageDeviceProperty ||
            q->PropertyId == StorageAdapterSerialNumberProperty) &&
           q->QueryType == PropertyStandardQuery;
}

static BOOLEAN IsAtaIdentifyQuery(PIRP irp, PIO_STACK_LOCATION sp)
{
    if (sp->Parameters.DeviceIoControl.IoControlCode != IOCTL_ATA_PASS_THROUGH)
        return FALSE;
    if (sp->Parameters.DeviceIoControl.InputBufferLength < sizeof(ATA_PASS_THROUGH_EX))
        return FALSE;
    PATA_PASS_THROUGH_EX apt = irp->AssociatedIrp.SystemBuffer;
    UCHAR cmd = apt->CurrentTaskFile[6];
    if (cmd != IDE_COMMAND_IDENTIFY && cmd != IDE_COMMAND_IDENTIFY_PACKET)
        return FALSE;
    return (apt->AtaFlags & ATA_FLAGS_DATA_IN) != 0;
}

static BOOLEAN IsSmartIdentifyQuery(PIRP irp, PIO_STACK_LOCATION sp)
{
    if (sp->Parameters.DeviceIoControl.IoControlCode != SMART_RCV_DRIVE_DATA)
        return FALSE;
    if (sp->Parameters.DeviceIoControl.InputBufferLength <
        (ULONG)FIELD_OFFSET(SENDCMDINPARAMS, bBuffer))
        return FALSE;
    PSENDCMDINPARAMS in = irp->AssociatedIrp.SystemBuffer;
    UCHAR cmd = in->irDriveRegs.bCommandReg;
    return (cmd == ID_CMD || cmd == IDE_COMMAND_IDENTIFY_PACKET);
}

// NVMe (METHOD_NEITHER): header em Type3InputBuffer, VA de usuário —
// leitura segura apenas aqui, no contexto do emissor, sob try/except.
static BOOLEAN IsNvmeIdentifyControllerQuery(PIRP irp, PIO_STACK_LOCATION sp)
{
    UNREFERENCED_PARAMETER(irp);
    if (sp->Parameters.DeviceIoControl.IoControlCode != IOCTL_NVME_PASS_THROUGH)
        return FALSE;
    if (sp->Parameters.DeviceIoControl.InputBufferLength < sizeof(NVME_PT_MIN))
        return FALSE;
    __try {
        PNVME_PT_MIN npt = (PNVME_PT_MIN)
            sp->Parameters.DeviceIoControl.Type3InputBuffer;
        ProbeForRead(npt, sizeof(NVME_PT_MIN), sizeof(ULONG));
        if ((npt->Command.CDW0 & 0xFF) != NVME_ADMIN_IDENTIFY) return FALSE;
        if ((npt->Command.CDW10 & 0xFF) != NVME_CNS_CONTROLLER) return FALSE;
        if (npt->ReturnBufferLen < NVME_IDENTIFY_DATA_LEN) return FALSE;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return FALSE;
    }
    return TRUE;
}

// ---------------------------------------------------------------------------
// Completions
// ---------------------------------------------------------------------------
static NTSTATUS DsCompletion(PDEVICE_OBJECT dev, PIRP irp, PVOID ctx)
{
    UNREFERENCED_PARAMETER(dev);
    ULONG code = (ULONG)(ULONG_PTR)ctx;
    ULONG propId = (ULONG)((ULONG_PTR)ctx >> 32); // válido p/ QPROP (ver dispatch)

    if (irp->PendingReturned) IoMarkIrpPending(irp);
    if (!NT_SUCCESS(irp->IoStatus.Status) || !irp->AssociatedIrp.SystemBuffer)
        return STATUS_CONTINUE_COMPLETION;

    ULONG len = (ULONG)irp->IoStatus.Information;
    PVOID buf = irp->AssociatedIrp.SystemBuffer;

    switch (code) {
    case IOCTL_STORAGE_QUERY_PROPERTY: {
        // NÃO reler PropertyId do SystemBuffer: METHOD_BUFFERED já sobrescreveu
        // o input com o STORAGE_DEVICE_DESCRIPTOR de saída.
        DsTrace("DS: QPROP completion propId=%u len=%u\n", propId, len);
        if (propId == StorageDeviceProperty && len >= sizeof(STORAGE_DEVICE_DESCRIPTOR))
            PatchDeviceDescriptor(buf, len);
        else if (propId == StorageAdapterSerialNumberProperty)
            PatchAdapterSerial(buf, len);
        break;
    }
    case IOCTL_ATA_PASS_THROUGH:
        PatchAtaIdentify(buf, len);
        break;
    case SMART_RCV_DRIVE_DATA:
        PatchSmartIdentify(irp);
        break;
    }
    return STATUS_CONTINUE_COMPLETION;
}

static NTSTATUS DsNvmeCompletion(PDEVICE_OBJECT dev, PIRP irp, PVOID context)
{
    UNREFERENCED_PARAMETER(dev);
    PNVME_PT_CTX ctx = (PNVME_PT_CTX)context;

    if (irp->PendingReturned) IoMarkIrpPending(irp);

    if (NT_SUCCESS(irp->IoStatus.Status) && ctx->SystemVa &&
        ctx->DataLen >= NVME_IDENTIFY_DATA_LEN) {
        KIRQL irql;
        KeAcquireSpinLock(&g_SerialLock, &irql);
        if (g_SpoofEnabled && g_DiskSerialLen > 0) {
            PCHAR sn = (PCHAR)ctx->SystemVa + NVME_CTRLR_SN_OFF;
            RtlFillMemory(sn, NVME_CTRLR_SN_LEN, ' ');
            RtlCopyMemory(sn, g_DiskSerial,
                          g_DiskSerialLen < NVME_CTRLR_SN_LEN
                              ? g_DiskSerialLen : NVME_CTRLR_SN_LEN);
            g_PatchCount[CH_NVME]++;
        }
        KeReleaseSpinLock(&g_SerialLock, irql);
    }

    MmUnlockPages(ctx->Mdl);
    IoFreeMdl(ctx->Mdl);
    ExFreePoolWithTag(ctx, 'XTVN');
    return STATUS_CONTINUE_COMPLETION;
}

// Arma o caminho NVMe: probe+lock das páginas do output AQUI (contexto do
// caller). FALSE => IRP segue em passthrough (nunca com contexto inválido).
static BOOLEAN DsArmNvmeCompletion(PIRP irp, PIO_STACK_LOCATION sp)
{
    PNVME_PT_MIN npt = (PNVME_PT_MIN)
        sp->Parameters.DeviceIoControl.Type3InputBuffer;

    PNVME_PT_CTX ctx = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*ctx), 'XTVN');
    if (!ctx) { g_NvmeArmFailures++; return FALSE; }

    __try { ctx->DataLen = npt->ReturnBufferLen; }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        ExFreePoolWithTag(ctx, 'XTVN'); g_NvmeArmFailures++; return FALSE;
    }

    ctx->Mdl = IoAllocateMdl(irp->UserBuffer, ctx->DataLen, FALSE, FALSE, NULL);
    if (!ctx->Mdl) { ExFreePoolWithTag(ctx, 'XTVN'); g_NvmeArmFailures++; return FALSE; }

    __try {
        MmProbeAndLockPages(ctx->Mdl, UserMode, IoWriteAccess);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        IoFreeMdl(ctx->Mdl); ExFreePoolWithTag(ctx, 'XTVN');
        g_NvmeArmFailures++; return FALSE;
    }

    ctx->SystemVa = MmGetSystemAddressForMdlSafe(ctx->Mdl, NormalPagePriority);
    if (!ctx->SystemVa) {
        MmUnlockPages(ctx->Mdl); IoFreeMdl(ctx->Mdl);
        ExFreePoolWithTag(ctx, 'XTVN'); g_NvmeArmFailures++; return FALSE;
    }

    IoCopyCurrentIrpStackLocationToNext(irp);
    IoSetCompletionRoutine(irp, DsNvmeCompletion, ctx, TRUE, TRUE, TRUE);
    return TRUE;
}
#endif // DS_LEVEL >= 1

// ---------------------------------------------------------------------------
// Dispatches
// ---------------------------------------------------------------------------
static NTSTATUS DsComplete(PIRP irp, NTSTATUS st, ULONG info)
{
    irp->IoStatus.Status = st;
    irp->IoStatus.Information = info;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return st;
}

#if DS_LEVEL >= 1
static NTSTATUS DsCreateClose(PDEVICE_OBJECT dev, PIRP irp)
{
    if (dev == g_Cdo)
        return DsComplete(irp, STATUS_SUCCESS, 0);
    // Filtro de storage NUNCA completa CREATE/CLOSE localmente: o partmgr
    // enumera partições no IRP_MJ_CREATE — engolir o CREATE do disco de
    // boot = sem volume de boot = 0x7B (causa raiz dos BSODs 2/3/4;
    // per-device no KINGSTON "funcionava" mas as partições dele estavam
    // mortas — disk Started sem volumes).
    PDS_FILTER_EXT ext = dev->DeviceExtension;
    IoSkipCurrentIrpStackLocation(irp);
    return IoCallDriver(ext->LowerDevice, irp);
}
#endif // DS_LEVEL >= 1 (DsCreateClose)

// Passthrough genérico — obrigatório para TODOS os MJ não especializados.
// Sem isso, READ/WRITE/SRB(SCSI)/FLUSH/SHUTDOWN/WMI recebem
// STATUS_INVALID_DEVICE_REQUEST do I/O manager → stack de disco morre → 0x7B.
static NTSTATUS DsPassThrough(PDEVICE_OBJECT dev, PIRP irp)
{
    if (dev == g_Cdo) {
        // CDO só fala CREATE/CLOSE/DEVICE_CONTROL
        return DsComplete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
    }
    PDS_FILTER_EXT ext = dev->DeviceExtension;
    IoSkipCurrentIrpStackLocation(irp);
    return IoCallDriver(ext->LowerDevice, irp);
}

#if DS_LEVEL >= 1
static VOID DsPersistSerialToRegistry(VOID);

static NTSTATUS DsControlIoctl(PDEVICE_OBJECT dev, PIRP irp)
{
    UNREFERENCED_PARAMETER(dev);
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
    NTSTATUS st = STATUS_SUCCESS;
    ULONG info = 0;

    switch (sp->Parameters.DeviceIoControl.IoControlCode) {
    case IOCTL_SPOOF_LOAD_PROFILE: {
        ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
        PHW_PROFILE p = irp->AssociatedIrp.SystemBuffer;
        if (inL != sizeof(HW_PROFILE) || !p || !ProfileValidate(p, inL)) {
            st = STATUS_INVALID_PARAMETER; break;
        }
        KIRQL irql;
        KeAcquireSpinLock(&g_SerialLock, &irql);
        ULONG len = 0;
        while (len < 63 && p->DiskSerial[len]) {
            g_DiskSerial[len] = p->DiskSerial[len]; len++;
        }
        g_DiskSerialLen = len;
        KeReleaseSpinLock(&g_SerialLock, irql);
        DsPersistSerialToRegistry();
        break;
    }
    case IOCTL_SPOOF_ENABLE:
        InterlockedExchange(&g_SpoofEnabled, 1); break;
    case IOCTL_SPOOF_DISABLE:
        InterlockedExchange(&g_SpoofEnabled, 0); break;
    case IOCTL_SPOOF_SET_SERIAL: {
        ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
        PCHAR input = irp->AssociatedIrp.SystemBuffer;
        KIRQL irql;
        if (inL == 0 || !input) { st = STATUS_INVALID_PARAMETER; break; }
        KeAcquireSpinLock(&g_SerialLock, &irql);
        ULONG len = 0;
        while (len < inL && len < (RTL_NUMBER_OF(g_DiskSerial) - 1) &&
               input[len] >= 0x20 && input[len] <= 0x7E) {
            g_DiskSerial[len] = input[len];
            len++;
        }
        g_DiskSerialLen = len;
        KeReleaseSpinLock(&g_SerialLock, irql);
        DsPersistSerialToRegistry();
        break;
    }
    case IOCTL_SPOOF_STATUS: {
        ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
        if (outL < sizeof(SPOOF_STATUS)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        PSPOOF_STATUS s = irp->AssociatedIrp.SystemBuffer;
        RtlZeroMemory(s, sizeof(*s));
        s->SpoofEnabled   = (UINT8)g_SpoofEnabled;
        KIRQL irql;
        KeAcquireSpinLock(&g_SerialLock, &irql);
        RtlCopyMemory(s->PatchCount, g_PatchCount, sizeof(g_PatchCount));
        s->NvmeArmFailures     = g_NvmeArmFailures;
        s->AddDeviceCalls      = g_AddDeviceCalls;
        s->AddDeviceOk         = g_AddDeviceOk;
        s->AddDeviceFail       = g_AddDeviceFail;
        s->LastAddDeviceStatus = g_LastAddDeviceStatus;
        s->LastProfileValidateFail = g_LastProfileValidateFail;
        s->ProfileStructSize = sizeof(HW_PROFILE);
        KeReleaseSpinLock(&g_SerialLock, irql);
        info = sizeof(SPOOF_STATUS);
        break;
    }
    default:
        st = STATUS_INVALID_DEVICE_REQUEST;
    }
    return DsComplete(irp, st, info);
}

static NTSTATUS DsDispatchDeviceControl(PDEVICE_OBJECT dev, PIRP irp)
{
    if (dev == g_Cdo)
        return DsControlIoctl(dev, irp);

    PDS_FILTER_EXT ext = dev->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
    ULONG code = sp->Parameters.DeviceIoControl.IoControlCode;

    if (IsSerialQuery(irp, sp)) {
        // Empacota PropertyId nos 32 bits altos do contexto — no completion o
        // SystemBuffer já é output e não dá para reler a query.
        PSTORAGE_PROPERTY_QUERY q = irp->AssociatedIrp.SystemBuffer;
        ULONG_PTR cctx = (ULONG_PTR)code | ((ULONG_PTR)q->PropertyId << 32);
        IoCopyCurrentIrpStackLocationToNext(irp);
        IoSetCompletionRoutine(irp, DsCompletion, (PVOID)cctx, TRUE, TRUE, TRUE);
        return IoCallDriver(ext->LowerDevice, irp);
    }

    BOOLEAN buffered = IsAtaIdentifyQuery(irp, sp) || IsSmartIdentifyQuery(irp, sp);
    if (buffered) {
        IoCopyCurrentIrpStackLocationToNext(irp);
        IoSetCompletionRoutine(irp, DsCompletion,
                               (PVOID)(ULONG_PTR)code, TRUE, TRUE, TRUE);
        return IoCallDriver(ext->LowerDevice, irp);
    }

    if (IsNvmeIdentifyControllerQuery(irp, sp)) {
        if (DsArmNvmeCompletion(irp, sp))
            return IoCallDriver(ext->LowerDevice, irp);
        // falha no arm => cai no passthrough abaixo
    }

    IoSkipCurrentIrpStackLocation(irp);
    return IoCallDriver(ext->LowerDevice, irp);
}
#endif // DS_LEVEL >= 1 (DsControlIoctl + DsDispatchDeviceControl)

static NTSTATUS DsDispatchPnp(PDEVICE_OBJECT dev, PIRP irp)
{
    PDS_FILTER_EXT ext = dev->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);

    if (sp->MinorFunction == IRP_MN_REMOVE_DEVICE) {
        IoSkipCurrentIrpStackLocation(irp);
        NTSTATUS st = IoCallDriver(ext->LowerDevice, irp);
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(dev);
        return st;
    }
    IoSkipCurrentIrpStackLocation(irp);
    return IoCallDriver(ext->LowerDevice, irp);
}

static NTSTATUS DsDispatchPower(PDEVICE_OBJECT dev, PIRP irp)
{
    PDS_FILTER_EXT ext = dev->DeviceExtension;
    PoStartNextPowerIrp(irp);
    IoSkipCurrentIrpStackLocation(irp);
    return PoCallDriver(ext->LowerDevice, irp);
}

#if DS_LEVEL >= 2
// Work item do CDO lazy (definido junto ao DriverEntry)
static VOID DsCdoWorkItem(PDEVICE_OBJECT dev, PVOID ctx);
#endif

static BOOLEAN DsIsTargetDevice(PDEVICE_OBJECT pdo);

static NTSTATUS DsAddDevice(PDRIVER_OBJECT drv, PDEVICE_OBJECT pdo)
{
    PDEVICE_OBJECT fdo;

    InterlockedIncrement64((LONG64*)&g_AddDeviceCalls);
    DsTrace("DS: AddDevice pdo=%p\n", (void*)pdo);

    // Device-target rule: never attach to a device that is not the configured
    // USBSTOR test instance.  This keeps the boot disk untouched.
    if (!DsIsTargetDevice(pdo)) {
        KdPrint(("DiskSpoof: AddDevice pdo=%p skipped (not target)\n", pdo));
        return STATUS_SUCCESS;
    }

    KdPrint(("DiskSpoof: AddDevice pdo=%p matched target\n", pdo));
    DS_MARK(1);
    NTSTATUS st = IoCreateDevice(drv, sizeof(DS_FILTER_EXT), NULL,
                                 FILE_DEVICE_DISK, 0, FALSE, &fdo);
    if (!NT_SUCCESS(st)) {
        InterlockedIncrement64((LONG64*)&g_AddDeviceFail);
        g_LastAddDeviceStatus = (UINT32)st;
        DsTrace("DS: AddDevice IoCreateDevice FALHOU st=0x%08X\n", st);
        KdPrint(("DiskSpoof: AddDevice IoCreateDevice falhou st=0x%08X\n", st));
        return st;
    }
    DS_MARK(2);

    PDS_FILTER_EXT ext = fdo->DeviceExtension;
    ext->LowerDevice = IoAttachDeviceToDeviceStack(fdo, pdo);
    if (!ext->LowerDevice) {
        InterlockedIncrement64((LONG64*)&g_AddDeviceFail);
        g_LastAddDeviceStatus = (UINT32)STATUS_NO_SUCH_DEVICE;
        DsTrace("DS: AddDevice attach FALHOU\n");
        KdPrint(("DiskSpoof: AddDevice IoAttachDeviceToDeviceStack falhou\n"));
        IoDeleteDevice(fdo);
        return STATUS_NO_SUCH_DEVICE;
    }
    DS_MARK(3);

    fdo->DeviceType      = ext->LowerDevice->DeviceType;
    fdo->Characteristics = ext->LowerDevice->Characteristics;
    fdo->Flags |= (ext->LowerDevice->Flags &
                   (DO_BUFFERED_IO | DO_DIRECT_IO | DO_POWER_PAGABLE));
    fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    DS_MARK(4);

    InterlockedIncrement64((LONG64*)&g_AddDeviceOk);
    DsTrace("DS: AddDevice OK pdo=%p lower=%p\n", (void*)pdo, (void*)ext->LowerDevice);
    KdPrint(("DiskSpoof: AddDevice OK (pdo=%p lower=%p)\n",
             pdo, ext->LowerDevice));

    // CDO lazy: na 1ª attach bem-sucedida, agenda a criação (nunca no boot path).
#if DS_LEVEL >= 2
    if (InterlockedCompareExchange(&g_CdoQueued, 1, 0) == 0) {
        PIO_WORKITEM wi = IoAllocateWorkItem(fdo);
        if (wi)
            IoQueueWorkItem(wi, DsCdoWorkItem, DelayedWorkQueue, wi);
        else
            DsTrace("DS: work item FALHOU — CDO não será criado\n");
    }
#endif
    return STATUS_SUCCESS;
}

static VOID DsRegLogStatusDword(LPCWSTR name, ULONG value)
{
    UNICODE_STRING keyPath, valueName;
    OBJECT_ATTRIBUTES oa;
    HANDLE key = NULL;
    RtlInitUnicodeString(&keyPath, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\DiskSpoof\\Parameters");
    InitializeObjectAttributes(&oa, &keyPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateKey(&key, KEY_WRITE, &oa, 0, NULL, 0, NULL)))
        return;
    RtlInitUnicodeString(&valueName, name);
    ZwSetValueKey(key, &valueName, 0, REG_DWORD, &value, sizeof(value));
    ZwClose(key);
}

static VOID DsPersistSerialToRegistry(VOID)
{
    UNICODE_STRING keyPath, valueName;
    OBJECT_ATTRIBUTES oa;
    HANDLE key = NULL;
    RtlInitUnicodeString(&keyPath, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\DiskSpoof\\Parameters");
    InitializeObjectAttributes(&oa, &keyPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateKey(&key, KEY_WRITE, &oa, 0, NULL, 0, NULL)))
        return;

    WCHAR wbuf[64] = {0};
    ULONG chars = g_DiskSerialLen;
    if (chars > RTL_NUMBER_OF(wbuf) - 1)
        chars = RTL_NUMBER_OF(wbuf) - 1;
    for (ULONG i = 0; i < chars; i++)
        wbuf[i] = (WCHAR)g_DiskSerial[i];

    RtlInitUnicodeString(&valueName, L"DiskSerial");
    ZwSetValueKey(key, &valueName, 0, REG_SZ, wbuf, (chars + 1) * sizeof(WCHAR));
    ZwClose(key);
}

static VOID DsUnload(PDRIVER_OBJECT drv)
{
    UNREFERENCED_PARAMETER(drv);
    InterlockedExchange(&g_Unloading, 1);
    if (g_SymLink.Buffer) {
        if (g_LinkCreated)
            IoDeleteSymbolicLink(&g_SymLink);
        ExFreePoolWithTag(g_SymLink.Buffer, 'LMYS');
    }
    if (g_Cdo) IoDeleteDevice(g_Cdo);
    g_Cdo = NULL;
    g_SymLink.Buffer = NULL;
    g_SymLink.Length = 0;
    g_SymLink.MaximumLength = 0;
    g_LinkCreated = 0;
    g_CdoQueued = 0;
}

// ---------------------------------------------------------------------------
// CDO LAZY — criado por work item na PRIMEIRA AddDevice, NUNCA no DriverEntry.
// Contexto de boot (filtro do disco de sistema): DriverEntry roda na fase
// IoInitSystem — IoCreateDeviceSecure/PsCreateSystemThread/Zw* nesse ponto
// são suspeitos diretos de 0x7B. Aqui, o work item roda depois (PASSIVE,
// sistema já de pé), cria CDO + tenta o symlink com retry (até 120s).
// DriverEntry fica mínimo: spinlock + MJ table + AddDevice + Unload.
// ---------------------------------------------------------------------------
#if DS_LEVEL >= 2
static NTSTATUS DsCreateCdoAndLink(VOID)
{
    if (g_Cdo) return STATUS_SUCCESS;
    RtlInitUnicodeString(&g_CdoName, L"\\Device\\DiskSpoofCtl");
    UNICODE_STRING link;
    RtlInitUnicodeString(&link, L"\\GLOBAL??\\DiskSpoofCtl");

    // Use IoCreateDevice (not Secure): this is a private control device.
    NTSTATUS st = IoCreateDevice(g_Drv, 0, &g_CdoName, FILE_DEVICE_UNKNOWN,
                                 0, FALSE, &g_Cdo);
    DsRegLogStatusDword(L"CdoCreateStatus", (ULONG)st);
    if (!NT_SUCCESS(st)) { DsTrace("DS: CDO FALHOU st=0x%08X\n", st); return st; }
    g_Cdo->Flags &= ~DO_DEVICE_INITIALIZING;

    g_SymLink.MaximumLength = link.Length + sizeof(WCHAR);
    g_SymLink.Buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                       g_SymLink.MaximumLength, 'LMYS');
    if (!g_SymLink.Buffer) {
        DsRegLogStatusDword(L"SymlinkAllocStatus", (ULONG)STATUS_NO_MEMORY);
        DsTrace("DS: sem pool p/ symlink — CDO sem canal user-mode\n");
        return STATUS_NO_MEMORY;
    }
    RtlCopyUnicodeString(&g_SymLink, &link);

    // If a stale symlink exists from a previous load, remove it first.
    IoDeleteSymbolicLink(&g_SymLink);

    st = IoCreateSymbolicLink(&g_SymLink, &g_CdoName);
    DsRegLogStatusDword(L"SymlinkCreateStatus", (ULONG)st);
    if (!NT_SUCCESS(st)) {
        DsTrace("DS: symlink FALHOU st=0x%08X\n", st);
        ExFreePoolWithTag(g_SymLink.Buffer, 'LMYS');
        g_SymLink.Buffer = NULL;
        IoDeleteDevice(g_Cdo);
        g_Cdo = NULL;
        return st;
    }
    InterlockedExchange(&g_LinkCreated, 1);
    DsTrace("DS: symlink OK (worker)\n");
    return STATUS_SUCCESS;
}

static VOID DsCdoWorkItem(PDEVICE_OBJECT dev, PVOID ctx)
{
    UNREFERENCED_PARAMETER(dev);
    PIO_WORKITEM wi = (PIO_WORKITEM)ctx;
    LARGE_INTEGER delay;
    delay.QuadPart = -10 * 1000 * 1000;   // 1s

    for (int i = 0; i < 120; i++) {
        if (InterlockedCompareExchange(&g_Unloading, 0, 0))
            break;
        NTSTATUS st = DsCreateCdoAndLink();
        if (NT_SUCCESS(st) && InterlockedCompareExchange(&g_LinkCreated, 0, 0))
            break;                          // CDO + link prontos
        if (NT_SUCCESS(st) && !g_SymLink.Buffer)
            break;                          // CDO sem link (sem pool) — fim
        KeDelayExecutionThread(KernelMode, FALSE, &delay);
    }
    DsTrace("DS: CDO worker fim (cdo=%p link=%ld)\n",
            (void*)g_Cdo, g_LinkCreated);
    IoFreeWorkItem(wi);
}
#endif // DS_LEVEL >= 2

// ---------------------------------------------------------------------------


// (API segura p/ boot — sem Zw*/arquivo). Armado DESDE O BOOT: qualquer cache
// do OS (StorSvc/WMI) que capture o serial no boot já pega o valor mascarado.
// ---------------------------------------------------------------------------
static VOID DsLoadTargetInstance(VOID)
{
    WCHAR wbuf[RTL_NUMBER_OF(g_TargetInstance)] = {0};
    UNICODE_STRING us;
    us.Buffer = wbuf;
    us.MaximumLength = sizeof(wbuf);
    us.Length = 0;
    RTL_QUERY_REGISTRY_TABLE tbl[2];
    RtlZeroMemory(tbl, sizeof(tbl));
    tbl[0].Flags        = RTL_QUERY_REGISTRY_DIRECT;
    tbl[0].Name         = (PWSTR)L"TargetInstance";
    tbl[0].EntryContext = &us;
    NTSTATUS st = RtlQueryRegistryValues(RTL_REGISTRY_SERVICES,
                                         L"DiskSpoof\\Parameters", tbl, NULL, NULL);
    if (NT_SUCCESS(st) && us.Length >= sizeof(WCHAR) && us.Length < sizeof(wbuf)) {
        RtlStringCchCopyW(g_TargetInstance, RTL_NUMBER_OF(g_TargetInstance), wbuf);
        KdPrint(("DiskSpoof: target instance loaded from registry\n"));
    } else {
        RtlStringCchCopyW(g_TargetInstance, RTL_NUMBER_OF(g_TargetInstance),
                          DS_DEFAULT_TARGET_INSTANCE);
        KdPrint(("DiskSpoof: using default target instance\n"));
    }
}

static VOID DsLogSeenInstanceId(PWCHAR id, BOOLEAN match)
{
    UNICODE_STRING keyPath, valueName;
    OBJECT_ATTRIBUTES oa;
    HANDLE key = NULL;
    NTSTATUS st;
    WCHAR path[] = L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\DiskSpoof\\Parameters";

    RtlInitUnicodeString(&keyPath, path);
    InitializeObjectAttributes(&oa, &keyPath,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE,
                               NULL, NULL);
    st = ZwCreateKey(&key, KEY_SET_VALUE, &oa, 0, NULL,
                     REG_OPTION_NON_VOLATILE, NULL);
    if (!NT_SUCCESS(st))
        return;

    RtlInitUnicodeString(&valueName, L"LastSeenInstanceId");
    ZwSetValueKey(key, &valueName, 0, REG_SZ, id,
                  (ULONG)((wcslen(id) + 1) * sizeof(WCHAR)));

    ULONG umatch = match ? 1 : 0;
    RtlInitUnicodeString(&valueName, L"LastMatch");
    ZwSetValueKey(key, &valueName, 0, REG_DWORD, &umatch, sizeof(umatch));

    ZwClose(key);
}

static NTSTATUS DsQueryIdCompletion(PDEVICE_OBJECT dev, PIRP irp, PVOID ctx)
{
    PKEVENT event = (PKEVENT)ctx;
    UNREFERENCED_PARAMETER(dev);
    if (irp->PendingReturned)
        IoMarkIrpPending(irp);
    KeSetEvent(event, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS DsGetInstanceId(PDEVICE_OBJECT pdo, PWCHAR out, SIZE_T outChars)
{
    KEVENT event;
    PIRP irp;
    IO_STATUS_BLOCK iosb;
    NTSTATUS st;

    KeInitializeEvent(&event, NotificationEvent, FALSE);
    RtlZeroMemory(&iosb, sizeof(iosb));

    irp = IoAllocateIrp(pdo->StackSize, FALSE);
    if (!irp)
        return STATUS_INSUFFICIENT_RESOURCES;

    PIO_STACK_LOCATION sp = IoGetNextIrpStackLocation(irp);
    sp->MajorFunction = IRP_MJ_PNP;
    sp->MinorFunction = IRP_MN_QUERY_ID;
    sp->Parameters.QueryId.IdType = BusQueryInstanceID;

    IoSetCompletionRoutine(irp, DsQueryIdCompletion, &event, TRUE, TRUE, TRUE);

    st = IoCallDriver(pdo, irp);
    if (st == STATUS_PENDING) {
        KeWaitForSingleObject(&event, Executive, KernelMode, FALSE, NULL);
        st = irp->IoStatus.Status;
    }

    if (NT_SUCCESS(st)) {
        PWCHAR id = (PWCHAR)(ULONG_PTR)irp->IoStatus.Information;
        if (id) {
            RtlStringCchCopyW(out, outChars, id);
            ExFreePool(id);
        } else {
            st = STATUS_UNSUCCESSFUL;
        }
    }

    IoFreeIrp(irp);
    return st;
}

static BOOLEAN DsIsTargetDevice(PDEVICE_OBJECT pdo)
{
    WCHAR id[256] = { 0 };
    WCHAR targetInstance[RTL_NUMBER_OF(g_TargetInstance)] = { 0 };
    PWCHAR targetId = NULL;
    NTSTATUS st;
    BOOLEAN match = FALSE;

    st = DsGetInstanceId(pdo, id, RTL_NUMBER_OF(id));
    if (!NT_SUCCESS(st))
        return FALSE;

    // IRP_MN_QUERY_ID / BusQueryInstanceID returns only the instance suffix
    // (e.g. "03021902062725005927&0").  The registry target is a full device
    // instance path, so we compare the suffix after the last backslash.
    RtlStringCchCopyW(targetInstance, RTL_NUMBER_OF(targetInstance), g_TargetInstance);
    targetId = wcsrchr(targetInstance, L'\\');
    if (targetId)
        targetId++;
    else
        targetId = targetInstance;

    UNICODE_STRING usId, usTarget;
    RtlInitUnicodeString(&usId, id);
    RtlInitUnicodeString(&usTarget, targetId);
    match = RtlEqualUnicodeString(&usId, &usTarget, TRUE);
    DsLogSeenInstanceId(id, match);
    if (!match) {
        KdPrint(("DiskSpoof: skip non-target device '%wZ' (targetId '%wZ')\n",
                 &usId, &usTarget));
    }
    return match;
}

static NTSTATUS DsLoadPersistedSerialFromPath(PWSTR path)
{
    WCHAR wbuf[64] = {0};
    UNICODE_STRING us;
    us.Buffer = wbuf;
    us.MaximumLength = sizeof(wbuf);
    us.Length = 0;
    RTL_QUERY_REGISTRY_TABLE tbl[2];
    RtlZeroMemory(tbl, sizeof(tbl));
    tbl[0].Flags        = RTL_QUERY_REGISTRY_DIRECT;
    tbl[0].Name         = (PWSTR)L"DiskSerial";
    tbl[0].EntryContext = &us;
    NTSTATUS st = RtlQueryRegistryValues(RTL_REGISTRY_SERVICES,
                                         path, tbl, NULL, NULL);
    if (!NT_SUCCESS(st) || us.Length < sizeof(WCHAR))
        return STATUS_NOT_FOUND;

    ULONG chars = us.Length / sizeof(WCHAR);
    ULONG len = 0;
    for (; len < chars && len < (RTL_NUMBER_OF(g_DiskSerial) - 1); len++) {
        WCHAR c = wbuf[len];
        if (c < 0x20 || c > 0x7E) break;       // só ASCII imprimível
        g_DiskSerial[len] = (CHAR)c;
    }
    g_DiskSerialLen = len;
    if (len) {
        InterlockedExchange(&g_SpoofEnabled, 1);
        KdPrint(("DiskSpoof: serial persistido armado (%lu chars) '%.*s'\n",
                 len, (int)len, g_DiskSerial));
        return STATUS_SUCCESS;
    }
    return STATUS_NOT_FOUND;
}

static NTSTATUS DsLoadPersistedSerial(VOID)
{
    NTSTATUS st;

    // Prefer HvCore_v2-published serial (HIC era source-of-truth).
    st = DsLoadPersistedSerialFromPath(DS_HV_REGISTRY_PATH);
    if (NT_SUCCESS(st))
        return st;

    // Fallback to legacy DiskSpoof local configuration.
    st = DsLoadPersistedSerialFromPath(DS_DISK_REGISTRY_PATH);
    return st;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING reg)
{
    UNREFERENCED_PARAMETER(reg);
    DS_MARK(9); // beacon: prova que o driver foi inicializado no boot armado
    KeInitializeSpinLock(&g_SerialLock);
    g_Drv = drv;
    DsLoadTargetInstance();
    (VOID)DsLoadPersistedSerial();
    DsTrace("DS: DriverEntry drv=%p\n", (void*)drv);

    drv->DriverExtension->AddDevice          = DsAddDevice;
    // TODOS os major functions começam como passthrough; especializamos abaixo.
    for (ULONG i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++)
        drv->MajorFunction[i] = DsPassThrough;
#if DS_LEVEL >= 1
    drv->MajorFunction[IRP_MJ_CREATE]        = DsCreateClose;
    drv->MajorFunction[IRP_MJ_CLOSE]         = DsCreateClose;
    drv->MajorFunction[IRP_MJ_CLEANUP]       = DsCreateClose;
    drv->MajorFunction[IRP_MJ_DEVICE_CONTROL]= DsDispatchDeviceControl;
#endif
    drv->MajorFunction[IRP_MJ_PNP]           = DsDispatchPnp;
    drv->MajorFunction[IRP_MJ_POWER]         = DsDispatchPower;
    drv->DriverUnload                        = DsUnload;

    // CDO: create immediately.  With device-target filtering we never attach
    // to the boot disk, so DriverEntry is a safe place for IoCreateDevice.
    // The previous lazy scheme is kept as a fallback in case an early-boot
    // attach happens before this point.
    (VOID)DsCreateCdoAndLink();

    DsTrace("DS: DriverEntry OK (MJs passthrough; CDO=%p link=%ld)\n",
            (void*)g_Cdo, g_LinkCreated);
    return STATUS_SUCCESS;
}
